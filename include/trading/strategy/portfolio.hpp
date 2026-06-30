#pragma once

/**
 * @file portfolio.hpp
 * @brief Multi-strategy, multi-asset portfolio management
 */

#ifndef TRADING_STRATEGY_PORTFOLIO_HPP
#define TRADING_STRATEGY_PORTFOLIO_HPP

#include "../types.hpp"
#include "../historical/bar.hpp"
#include "signal.hpp"
#include "strategy_base.hpp"
#include "allocation.hpp"

#include <vector>
#include <memory>
#include <unordered_map>
#include <string>
#include <algorithm>
#include <numeric>

namespace trading::strategy {

using namespace trading::historical;

//=============================================================================
// Portfolio Position
//=============================================================================

struct PortfolioPosition {
    InstrumentId instrument;
    int64_t quantity = 0;
    double avg_cost = 0.0;
    double market_value = 0.0;
    double unrealized_pnl = 0.0;
    double realized_pnl = 0.0;
    Timestamp opened_at;
    std::string strategy_id;

    double cost_basis() const { return avg_cost * std::abs(quantity); }
    bool is_long() const { return quantity > 0; }
    bool is_short() const { return quantity < 0; }
    bool is_flat() const { return quantity == 0; }

    void update_market_value(double price) {
        market_value = price * quantity;
        unrealized_pnl = market_value - (quantity > 0 ? cost_basis() : -cost_basis());
    }
};

//=============================================================================
// Portfolio Statistics
//=============================================================================

struct PortfolioStats {
    double total_value = 0.0;
    double cash = 0.0;
    double positions_value = 0.0;
    double unrealized_pnl = 0.0;
    double realized_pnl = 0.0;
    double total_pnl = 0.0;

    int total_positions = 0;
    int long_positions = 0;
    int short_positions = 0;

    double gross_exposure = 0.0; // |long| + |short|
    double net_exposure = 0.0;   // long - |short|
    double long_exposure = 0.0;
    double short_exposure = 0.0;

    double leverage() const { return total_value > 0 ? gross_exposure / total_value : 0.0; }
};

//=============================================================================
// Portfolio Manager
//=============================================================================

/**
 * @brief Manages a portfolio of strategies and positions
 */
class Portfolio {
public:
    explicit Portfolio(double initial_capital = 100000.0)
        : initial_capital_(initial_capital), cash_(initial_capital) {}

    //=========================================================================
    // Strategy Management
    //=========================================================================

    void add_strategy(std::shared_ptr<IStrategy> strategy, double weight = 1.0) {
        strategies_.push_back({std::move(strategy), weight});
    }

    void remove_strategy(const std::string& name) {
        strategies_.erase(
            std::remove_if(strategies_.begin(), strategies_.end(),
                           [&name](const auto& entry) { return entry.strategy->name() == name; }),
            strategies_.end());
    }

    size_t strategy_count() const { return strategies_.size(); }

    //=========================================================================
    // Position Management
    //=========================================================================

    void update_position(InstrumentId instrument, int64_t delta_qty, double price,
                         const std::string& strategy_id = "") {
        auto& pos = positions_[instrument.value];

        if (pos.quantity == 0) {
            pos.instrument = instrument;
            pos.opened_at = now();
            pos.strategy_id = strategy_id;
        }

        int64_t old_qty = pos.quantity;
        int64_t new_qty = old_qty + delta_qty;

        if (new_qty == 0) {
            // Closing position
            double pnl = (price - pos.avg_cost) * old_qty;
            pos.realized_pnl += pnl;
            cash_ += pos.market_value + pnl;
            total_realized_pnl_ += pnl;
            pos.quantity = 0;
            pos.avg_cost = 0;
        } else if ((old_qty >= 0 && delta_qty > 0) || (old_qty <= 0 && delta_qty < 0)) {
            // Adding to position
            double old_cost = pos.avg_cost * std::abs(old_qty);
            double new_cost = price * std::abs(delta_qty);
            pos.avg_cost = (old_cost + new_cost) / std::abs(new_qty);
            pos.quantity = new_qty;
            cash_ -= price * std::abs(delta_qty);
        } else {
            // Reducing position
            double pnl = (price - pos.avg_cost) * std::abs(delta_qty);
            if (old_qty < 0) pnl = -pnl; // Short position
            pos.realized_pnl += pnl;
            total_realized_pnl_ += pnl;
            cash_ += price * std::abs(delta_qty) + pnl;
            pos.quantity = new_qty;
        }

        pos.update_market_value(price);
    }

    void update_prices(const std::unordered_map<uint64_t, double>& prices) {
        for (auto& [inst_id, pos] : positions_) {
            auto it = prices.find(inst_id);
            if (it != prices.end()) {
                pos.update_market_value(it->second);
            }
        }
    }

    const PortfolioPosition* get_position(InstrumentId instrument) const {
        auto it = positions_.find(instrument.value);
        return it != positions_.end() ? &it->second : nullptr;
    }

    int64_t position_quantity(InstrumentId instrument) const {
        auto* pos = get_position(instrument);
        return pos ? pos->quantity : 0;
    }

    //=========================================================================
    // Signal Processing
    //=========================================================================

    /**
     * @brief Process bars through all strategies
     */
    std::vector<Signal> process_bars(const std::unordered_map<uint64_t, Bar>& bars) {

        std::vector<Signal> all_signals;

        for (auto& [strategy, weight] : strategies_) {
            auto signals = strategy->on_bars(bars);

            // Adjust signal strength by strategy weight
            for (auto& s : signals) {
                s.strength *= weight;
                s.strategy_id = strategy->name();
            }

            all_signals.insert(all_signals.end(), signals.begin(), signals.end());
        }

        return aggregate_signals(all_signals);
    }

    /**
     * @brief Aggregate signals across strategies
     */
    std::vector<Signal> aggregate_signals(const std::vector<Signal>& signals) {
        // Group by instrument
        std::unordered_map<uint64_t, std::vector<Signal>> by_instrument;
        for (const auto& s : signals) {
            by_instrument[s.instrument.value].push_back(s);
        }

        std::vector<Signal> result;
        SignalAggregator aggregator(SignalAggregator::Method::WEIGHTED_AVG);

        for (auto& [inst_id, inst_signals] : by_instrument) {
            auto agg = aggregator.aggregate(inst_signals);
            if (agg) {
                result.push_back(*agg);
            }
        }

        return result;
    }

    //=========================================================================
    // Statistics
    //=========================================================================

    PortfolioStats calculate_stats() const {
        PortfolioStats stats;
        stats.cash = cash_;
        stats.realized_pnl = total_realized_pnl_;

        for (const auto& [_, pos] : positions_) {
            if (pos.quantity == 0) continue;

            stats.positions_value += pos.market_value;
            stats.unrealized_pnl += pos.unrealized_pnl;
            stats.total_positions++;

            if (pos.is_long()) {
                stats.long_positions++;
                stats.long_exposure += pos.market_value;
            } else {
                stats.short_positions++;
                stats.short_exposure += std::abs(pos.market_value);
            }
        }

        stats.gross_exposure = stats.long_exposure + stats.short_exposure;
        stats.net_exposure = stats.long_exposure - stats.short_exposure;
        stats.total_value = stats.cash + stats.positions_value;
        stats.total_pnl = stats.realized_pnl + stats.unrealized_pnl;

        return stats;
    }

    double total_value() const {
        auto stats = calculate_stats();
        return stats.total_value;
    }

    double cash() const { return cash_; }
    double initial_capital() const { return initial_capital_; }

    double return_pct() const {
        return (total_value() - initial_capital_) / initial_capital_ * 100.0;
    }

    //=========================================================================
    // Risk Management
    //=========================================================================

    bool check_exposure_limits(double max_gross = 2.0, double max_net = 1.0) const {
        auto stats = calculate_stats();
        double leverage = stats.leverage();
        double net = std::abs(stats.net_exposure) / stats.total_value;
        return leverage <= max_gross && net <= max_net;
    }

    /**
     * @brief Get positions that need to be reduced for risk limits
     */
    std::vector<InstrumentId> get_overlimit_positions(double max_position_pct = 0.20) const {
        std::vector<InstrumentId> overlimit;
        double total = total_value();

        for (const auto& [inst_id, pos] : positions_) {
            if (pos.quantity == 0) continue;
            double pct = std::abs(pos.market_value) / total;
            if (pct > max_position_pct) {
                overlimit.push_back(InstrumentId{inst_id});
            }
        }

        return overlimit;
    }

    //=========================================================================
    // Iteration
    //=========================================================================

    template<typename Func> void for_each_position(Func&& func) const {
        for (const auto& [_, pos] : positions_) {
            if (pos.quantity != 0) {
                func(pos);
            }
        }
    }

    std::vector<InstrumentId> get_instruments() const {
        std::vector<InstrumentId> result;
        for (const auto& [inst_id, pos] : positions_) {
            if (pos.quantity != 0) {
                result.push_back(InstrumentId{inst_id});
            }
        }
        return result;
    }

private:
    struct StrategyEntry {
        std::shared_ptr<IStrategy> strategy;
        double weight;
    };

    double initial_capital_;
    double cash_;
    double total_realized_pnl_ = 0.0;

    std::vector<StrategyEntry> strategies_;
    std::unordered_map<uint64_t, PortfolioPosition> positions_;
};

//=============================================================================
// Portfolio Builder
//=============================================================================

class PortfolioBuilder {
public:
    PortfolioBuilder& capital(double amount) {
        capital_ = amount;
        return *this;
    }

    PortfolioBuilder& add_strategy(std::shared_ptr<IStrategy> strategy, double weight = 1.0) {
        strategies_.push_back({std::move(strategy), weight});
        return *this;
    }

    template<typename T, typename... Args>
    PortfolioBuilder& add_strategy(double weight, Args&&... args) {
        strategies_.push_back({std::make_shared<T>(std::forward<Args>(args)...), weight});
        return *this;
    }

    std::unique_ptr<Portfolio> build() {
        auto portfolio = std::make_unique<Portfolio>(capital_);

        // Normalize weights
        double total_weight = 0.0;
        for (const auto& [_, w] : strategies_) {
            total_weight += w;
        }

        for (auto& [strategy, weight] : strategies_) {
            if (total_weight > 0) {
                weight /= total_weight;
            }
            portfolio->add_strategy(std::move(strategy), weight);
        }

        return portfolio;
    }

private:
    double capital_ = 100000.0;
    std::vector<std::pair<std::shared_ptr<IStrategy>, double>> strategies_;
};

} // namespace trading::strategy

#endif // TRADING_STRATEGY_PORTFOLIO_HPP
