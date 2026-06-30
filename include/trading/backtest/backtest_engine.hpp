#pragma once

/**
 * @file backtest_engine.hpp
 * @brief Main backtesting engine
 */

#ifndef TRADING_BACKTEST_ENGINE_HPP
#define TRADING_BACKTEST_ENGINE_HPP

#include "../types.hpp"
#include "../historical/bar.hpp"
#include "../historical/time_series.hpp"
#include "../historical/data_store.hpp"
#include "../strategy/strategy_base.hpp"
#include "../strategy/signal.hpp"
#include "../strategy/allocation.hpp"
#include "../strategy/portfolio.hpp"
#include "backtest_config.hpp"
#include "cost_model.hpp"
#include "fill_simulator.hpp"
#include "backtest_result.hpp"

#include <memory>
#include <unordered_map>
#include <set>
#include <functional>
#include <iostream>

namespace trading::backtest {

using namespace trading::historical;
using namespace trading::strategy;

//=============================================================================
// Backtest State
//=============================================================================

struct BacktestState {
    Timestamp current_time;
    int current_bar = 0;
    double cash;
    double equity;

    std::unordered_map<uint64_t, int64_t> positions;   // instrument -> quantity
    std::unordered_map<uint64_t, double> entry_prices; // instrument -> avg price
    std::unordered_map<uint64_t, double> last_prices;  // instrument -> last price

    // Tracking
    double high_water_mark;
    double peak_equity;
    double current_drawdown = 0;
    int bars_in_market = 0;

    BacktestState(double initial_capital)
        : cash(initial_capital), equity(initial_capital), high_water_mark(initial_capital),
          peak_equity(initial_capital) {}

    int64_t position(InstrumentId inst) const {
        auto it = positions.find(inst.value);
        return it != positions.end() ? it->second : 0;
    }

    double positions_value() const {
        double value = 0;
        for (const auto& [inst_id, qty] : positions) {
            auto price_it = last_prices.find(inst_id);
            if (price_it != last_prices.end()) {
                value += qty * price_it->second;
            }
        }
        return value;
    }

    void update_equity() {
        equity = cash + positions_value();
        if (equity > peak_equity) {
            peak_equity = equity;
            high_water_mark = equity;
        }
        current_drawdown = peak_equity > 0 ? (peak_equity - equity) / peak_equity : 0;
    }

    bool has_positions() const {
        for (const auto& [_, qty] : positions) {
            if (qty != 0) return true;
        }
        return false;
    }
};

//=============================================================================
// Backtest Engine
//=============================================================================

class BacktestEngine {
public:
    using ProgressCallback = std::function<void(int current_bar, int total_bars)>;
    using BarCallback =
        std::function<void(const BacktestState&, const std::unordered_map<uint64_t, Bar>&)>;

    BacktestEngine() = default;

    explicit BacktestEngine(const BacktestConfig& config) : config_(config) { initialize(); }

    //=========================================================================
    // Configuration
    //=========================================================================

    void set_config(const BacktestConfig& config) {
        config_ = config;
        initialize();
    }

    void set_strategy(std::shared_ptr<IStrategy> strategy) { strategy_ = std::move(strategy); }

    void set_position_sizer(std::shared_ptr<PositionSizer> sizer) {
        position_sizer_ = std::move(sizer);
    }

    void set_cost_model(std::shared_ptr<ICostModel> cost_model) {
        cost_model_ = std::move(cost_model);
    }

    void set_data_store(std::shared_ptr<IDataStore> store) { data_store_ = std::move(store); }

    void set_progress_callback(ProgressCallback cb) { progress_callback_ = std::move(cb); }

    void set_bar_callback(BarCallback cb) { bar_callback_ = std::move(cb); }

    //=========================================================================
    // Data loading
    //=========================================================================

    void load_data(const std::unordered_map<uint64_t, BarSeries>& data) {
        bar_data_ = data;
        prepare_bar_index();
    }

    void load_data_from_store() {
        if (!data_store_) return;

        for (const auto& inst : config_.universe) {
            auto bars = data_store_->load_bars(inst, config_.bar_period);
            if (!bars.empty()) {
                bar_data_[inst.value] = std::move(bars);
            }
        }
        prepare_bar_index();
    }

    //=========================================================================
    // Running
    //=========================================================================

    BacktestResult run() {
        if (!validate()) {
            throw std::runtime_error("Invalid backtest configuration");
        }

        // Initialize
        BacktestState state(config_.initial_capital);
        BacktestResult result(config_.initial_capital);

        // Initialize strategy
        if (strategy_) {
            StrategyConfig strat_config;
            strat_config.instruments = config_.universe;
            strat_config.warmup_bars = config_.warmup_bars;
            strat_config.allow_shorting = config_.allow_shorting;
            strategy_->initialize(strat_config);
        }

        // Create fill simulator
        auto fill_sim = std::make_shared<SimpleFillSimulator>(cost_model_, config_.execution_model);

        // Open trade tracking
        std::unordered_map<uint64_t, TradeRecord> open_trades;
        int trade_counter = 0;

        // Main loop
        int total_bars = bar_index_.size();
        int warmup_complete = config_.warmup_bars;

        for (int bar_idx = 0; bar_idx < total_bars; ++bar_idx) {
            Timestamp current_ts = bar_index_[bar_idx];
            state.current_time = current_ts;
            state.current_bar = bar_idx;

            // Get bars for this timestamp
            std::unordered_map<uint64_t, Bar> current_bars;
            for (const auto& [inst_id, bars] : bar_data_) {
                auto bar = bars.at_time(current_ts);
                if (bar) {
                    current_bars[inst_id] = *bar;
                    state.last_prices[inst_id] = bar->close.to_double();
                }
            }

            if (current_bars.empty()) continue;

            // Update state
            state.update_equity();

            // Record equity
            EquityPoint eq_point;
            eq_point.timestamp = current_ts;
            eq_point.equity = state.equity;
            eq_point.cash = state.cash;
            eq_point.positions_value = state.positions_value();
            eq_point.high_water_mark = state.high_water_mark;
            eq_point.drawdown = state.current_drawdown;
            result.record_equity(eq_point);

            // Check risk limits
            if (state.current_drawdown > config_.risk_limits.max_drawdown) {
                if (config_.verbose) {
                    std::cout << "Max drawdown exceeded, stopping backtest" << std::endl;
                }
                break;
            }

            // Skip strategy during warmup
            if (bar_idx < warmup_complete) continue;

            // Get strategy signals
            std::vector<Signal> signals;
            if (strategy_) {
                signals = strategy_->on_bars(current_bars);
            }

            // Process signals
            for (const auto& signal : signals) {
                process_signal(signal, state, current_bars, fill_sim, result, open_trades,
                               trade_counter);
            }

            // Track time in market
            if (state.has_positions()) {
                state.bars_in_market++;
            }

            // Callbacks
            if (progress_callback_ && bar_idx % 100 == 0) {
                progress_callback_(bar_idx, total_bars);
            }
            if (bar_callback_) {
                bar_callback_(state, current_bars);
            }
        }

        // Close any remaining positions at end
        close_all_positions(state, result, open_trades);

        return result;
    }

    //=========================================================================
    // Validation
    //=========================================================================

    bool validate() const {
        if (!config_.is_valid()) return false;
        if (!strategy_) return false;
        if (bar_data_.empty()) return false;
        return true;
    }

private:
    void initialize() {
        // Default cost model
        if (!cost_model_) {
            cost_model_ = std::make_shared<StandardCostModel>(config_.costs);
        }

        // Default position sizer
        if (!position_sizer_) {
            position_sizer_ = std::make_shared<FixedFractional>(0.02);
        }
    }

    void prepare_bar_index() {
        // Build sorted index of all timestamps
        std::set<Timestamp> all_times;

        for (const auto& [_, bars] : bar_data_) {
            for (const auto& bar : bars) {
                if (config_.start_date.count() == 0 || bar.timestamp >= config_.start_date) {
                    if (config_.end_date.count() == 0 || bar.timestamp <= config_.end_date) {
                        all_times.insert(bar.timestamp);
                    }
                }
            }
        }

        bar_index_.assign(all_times.begin(), all_times.end());
    }

    void process_signal(const Signal& signal, BacktestState& state,
                        const std::unordered_map<uint64_t, Bar>& bars,
                        std::shared_ptr<IFillSimulator> fill_sim, BacktestResult& result,
                        std::unordered_map<uint64_t, TradeRecord>& open_trades,
                        int& trade_counter) {

        if (!fill_sim) return;

        auto bar_it = bars.find(signal.instrument.value);
        if (bar_it == bars.end()) return;

        const Bar& bar = bar_it->second;
        double price = bar.close.to_double();

        if (price <= 0) return;

        int64_t current_pos = state.position(signal.instrument);

        if (signal.is_exit() || signal.is_flat()) {
            // Close position
            if (current_pos != 0) {
                execute_trade(signal.instrument, -current_pos, price, bar, state, fill_sim, result,
                              open_trades);
            }
        } else {
            // Entry signal
            if (current_pos != 0) {
                // Already have position - check if reversing
                bool is_reversal =
                    (current_pos > 0 && signal.is_short()) || (current_pos < 0 && signal.is_long());
                if (is_reversal) {
                    // Close existing position first
                    execute_trade(signal.instrument, -current_pos, price, bar, state, fill_sim,
                                  result, open_trades);
                }
            }

            // Size new position
            if (current_pos == 0 || signal.direction != SignalDirection::FLAT) {
                int64_t target_qty = calculate_position_size(signal, state, price);

                if (target_qty != 0) {
                    // Create new trade record
                    TradeRecord trade;
                    trade.trade_id = "T" + std::to_string(++trade_counter);
                    trade.instrument = signal.instrument;
                    trade.strategy_id = signal.strategy_id;
                    trade.entry_time = bar.timestamp;
                    trade.entry_price = price;
                    trade.quantity = target_qty;
                    open_trades[signal.instrument.value] = trade;

                    execute_trade(signal.instrument, target_qty, price, bar, state, fill_sim,
                                  result, open_trades);
                }
            }
        }
    }

    int64_t calculate_position_size(const Signal& signal, const BacktestState& state,
                                    double price) {
        if (!position_sizer_) return 0;

        double capital = state.equity;
        Quantity raw_size = position_sizer_->calculate(capital, price, signal);

        // Apply limits
        double max_pos_value = capital * config_.risk_limits.max_position_size;
        Quantity max_shares = static_cast<Quantity>(max_pos_value / price);
        raw_size = std::min(raw_size, max_shares);

        // Check if we have enough cash
        double required = price * raw_size;
        if (required >
            state.cash * (config_.margin_trading ? 1.0 / config_.margin_requirement : 1.0)) {
            raw_size = static_cast<Quantity>(state.cash / price);
        }

        int64_t signed_size = static_cast<int64_t>(raw_size);
        return signal.is_short() ? -signed_size : signed_size;
    }

    void execute_trade(InstrumentId instrument, int64_t quantity, double price, const Bar& bar,
                       BacktestState& state, std::shared_ptr<IFillSimulator> fill_sim,
                       BacktestResult& result,
                       std::unordered_map<uint64_t, TradeRecord>& open_trades) {

        if (quantity == 0) return;

        // Simulate fill
        SimOrder order = SimOrder::market(instrument, quantity);
        auto fills = fill_sim->simulate(order, bar);

        for (const auto& fill : fills) {
            // Update state
            int64_t old_pos = state.position(instrument);
            int64_t new_pos = old_pos + fill.quantity;

            // Update cash
            state.cash -= fill.net_amount();

            // Update position
            if (new_pos == 0) {
                state.positions.erase(instrument.value);
                state.entry_prices.erase(instrument.value);

                // Close trade record
                auto trade_it = open_trades.find(instrument.value);
                if (trade_it != open_trades.end()) {
                    auto& trade = trade_it->second;
                    trade.exit_time = fill.timestamp;
                    trade.exit_price = fill.price;
                    // Both entry_price and fill.price are all-in execution prices
                    // (costs folded in by the cost model), so costs are already
                    // reflected — subtracting total_cost again would double-count.
                    trade.pnl = (fill.price - trade.entry_price) * trade.quantity;
                    trade.pnl_pct =
                        trade.entry_price > 0
                            ? (trade.pnl / (trade.entry_price * std::abs(trade.quantity))) * 100
                            : 0;
                    trade.commission = fill.commission;
                    trade.slippage = fill.slippage;
                    trade.is_closed = true;

                    result.record_trade(trade);
                    open_trades.erase(trade_it);
                }
            } else {
                state.positions[instrument.value] = new_pos;

                // Update average price
                if (old_pos == 0) {
                    state.entry_prices[instrument.value] = fill.price;
                    // Record the actual (all-in) entry fill price on the open trade
                    // so exit PnL is measured against what we really paid.
                    auto ot = open_trades.find(instrument.value);
                    if (ot != open_trades.end()) {
                        ot->second.entry_price = fill.price;
                    }
                } else if ((old_pos > 0 && fill.quantity > 0) ||
                           (old_pos < 0 && fill.quantity < 0)) {
                    // Adding to position
                    double old_cost = state.entry_prices[instrument.value] * std::abs(old_pos);
                    double new_cost = fill.price * std::abs(fill.quantity);
                    state.entry_prices[instrument.value] =
                        (old_cost + new_cost) / std::abs(new_pos);
                }
            }

            // Record fill
            result.record_fill(fill);

            // Notify strategy
            if (strategy_) {
                strategy_->on_fill(instrument, fill.quantity, Price::from_double(fill.price));
            }
        }

        state.update_equity();
    }

    void close_all_positions(BacktestState& state, BacktestResult& result,
                             std::unordered_map<uint64_t, TradeRecord>& open_trades) {
        if (state.positions.empty()) return;

        auto fill_sim = std::make_shared<SimpleFillSimulator>(cost_model_, config_.execution_model);

        // Make a copy to iterate since execute_trade modifies state.positions
        auto positions_copy = state.positions;

        for (const auto& [inst_id, qty] : positions_copy) {
            if (qty == 0) continue;

            auto price_it = state.last_prices.find(inst_id);
            if (price_it == state.last_prices.end()) continue;

            double price = price_it->second;
            if (price <= 0) continue;

            Bar dummy_bar;
            dummy_bar.instrument = InstrumentId{inst_id};
            dummy_bar.timestamp = state.current_time;
            dummy_bar.close = Price::from_double(price);
            dummy_bar.open = dummy_bar.high = dummy_bar.low = dummy_bar.close;
            dummy_bar.volume = 1000000;

            execute_trade(InstrumentId{inst_id}, -qty, price, dummy_bar, state, fill_sim, result,
                          open_trades);
        }
    }

private:
    BacktestConfig config_;
    std::shared_ptr<IStrategy> strategy_;
    std::shared_ptr<PositionSizer> position_sizer_;
    std::shared_ptr<ICostModel> cost_model_;
    std::shared_ptr<IDataStore> data_store_;

    std::unordered_map<uint64_t, BarSeries> bar_data_;
    std::vector<Timestamp> bar_index_;

    ProgressCallback progress_callback_;
    BarCallback bar_callback_;
};

//=============================================================================
// Quick backtest helper
//=============================================================================

inline BacktestResult run_backtest(std::shared_ptr<IStrategy> strategy,
                                   const std::unordered_map<uint64_t, BarSeries>& data,
                                   double initial_capital = 100000.0,
                                   const CostConfig& costs = CostConfig::retail()) {

    BacktestConfig config;
    config.initial_capital = initial_capital;
    config.costs = costs;

    // Get universe from data
    for (const auto& [inst_id, _] : data) {
        config.universe.push_back(InstrumentId{inst_id});
    }

    // Get date range
    for (const auto& [_, bars] : data) {
        if (!bars.empty()) {
            if (config.start_date.count() == 0 || bars.start_time() < config.start_date) {
                config.start_date = bars.start_time();
            }
            if (config.end_date.count() == 0 || bars.end_time() > config.end_date) {
                config.end_date = bars.end_time();
            }
        }
    }

    BacktestEngine engine(config);
    engine.set_strategy(std::move(strategy));
    engine.load_data(data);

    return engine.run();
}

} // namespace trading::backtest

#endif // TRADING_BACKTEST_ENGINE_HPP
