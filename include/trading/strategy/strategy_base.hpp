#pragma once

/**
 * @file strategy_base.hpp
 * @brief Base strategy interface and common implementations
 */

#ifndef TRADING_STRATEGY_STRATEGY_BASE_HPP
#define TRADING_STRATEGY_STRATEGY_BASE_HPP

#include "../types.hpp"
#include "../historical/bar.hpp"
#include "../historical/time_series.hpp"
#include "signal.hpp"
#include "indicator.hpp"
#include "allocation.hpp"

#include <string>
#include <vector>
#include <memory>
#include <unordered_map>
#include <functional>

namespace trading::strategy {

using namespace trading::historical;

//=============================================================================
// Strategy State
//=============================================================================

/**
 * @brief Current state of a strategy
 */
struct StrategyState {
    bool is_active = true;
    Timestamp last_update;

    // Position tracking (using signed int for positions)
    std::unordered_map<uint64_t, int64_t> positions;     // instrument -> quantity (signed)
    std::unordered_map<uint64_t, double> entry_prices;   // instrument -> avg price
    std::unordered_map<uint64_t, Timestamp> entry_times; // instrument -> entry time

    // Performance
    double realized_pnl = 0.0;
    double unrealized_pnl = 0.0;
    int total_trades = 0;
    int winning_trades = 0;

    int64_t position(InstrumentId inst) const {
        auto it = positions.find(inst.value);
        return it != positions.end() ? it->second : 0;
    }

    bool has_position(InstrumentId inst) const { return position(inst) != 0; }

    bool is_long(InstrumentId inst) const { return position(inst) > 0; }

    bool is_short(InstrumentId inst) const { return position(inst) < 0; }

    double win_rate() const {
        return total_trades > 0 ? static_cast<double>(winning_trades) / total_trades : 0.0;
    }
};

//=============================================================================
// Strategy Configuration
//=============================================================================

struct StrategyConfig {
    std::string name = "Unnamed";
    std::string description;

    // Universe
    std::vector<InstrumentId> instruments;

    // Risk limits
    double max_position_size = 0.10; // Max position as % of capital
    double max_total_exposure = 1.0; // Max total exposure
    int max_positions = 10;          // Max concurrent positions
    double max_drawdown = 0.20;      // Max drawdown before stopping

    // Execution
    bool allow_shorting = true;
    bool use_stops = true;
    double default_stop_pct = 0.02;
    double default_target_pct = 0.04;

    // Timing
    BarPeriod bar_period = BarPeriod::DAY_1;
    int warmup_bars = 50; // Bars needed before trading
};

//=============================================================================
// Strategy Interface
//=============================================================================

/**
 * @brief Base interface for all strategies
 */
class IStrategy {
public:
    virtual ~IStrategy() = default;

    //=========================================================================
    // Core methods
    //=========================================================================

    /**
     * @brief Initialize strategy with configuration
     */
    virtual void initialize(const StrategyConfig& config) = 0;

    /**
     * @brief Process a new bar and generate signals
     */
    virtual std::vector<Signal> on_bar(InstrumentId instrument, const Bar& bar) = 0;

    /**
     * @brief Process multiple bars (batch mode)
     */
    virtual std::vector<Signal> on_bars(const std::unordered_map<uint64_t, Bar>& bars) {
        std::vector<Signal> signals;
        for (const auto& [inst_id, bar] : bars) {
            auto s = on_bar(InstrumentId{inst_id}, bar);
            signals.insert(signals.end(), s.begin(), s.end());
        }
        return signals;
    }

    /**
     * @brief Handle a fill event
     */
    virtual void on_fill(InstrumentId instrument, int64_t qty, Price price) {
        auto& state = get_state();
        int64_t current = state.position(instrument);
        int64_t new_pos = current + qty;

        if (new_pos == 0) {
            // Position closed
            double entry = state.entry_prices[instrument.value];
            double exit = price.to_double();
            double pnl = (exit - entry) * current;

            state.realized_pnl += pnl;
            state.total_trades++;
            if (pnl > 0) state.winning_trades++;

            state.positions.erase(instrument.value);
            state.entry_prices.erase(instrument.value);
            state.entry_times.erase(instrument.value);
        } else {
            // Update position
            if (current == 0) {
                // New position
                state.entry_prices[instrument.value] = price.to_double();
                state.entry_times[instrument.value] = now();
            } else if ((current > 0 && qty > 0) || (current < 0 && qty < 0)) {
                // Adding to position - update average
                double old_value = state.entry_prices[instrument.value] * std::abs(current);
                double new_value = price.to_double() * std::abs(qty);
                state.entry_prices[instrument.value] = (old_value + new_value) / std::abs(new_pos);
            }
            state.positions[instrument.value] = new_pos;
        }
    }

    /**
     * @brief Called when strategy is started
     */
    virtual void on_start() {}

    /**
     * @brief Called when strategy is stopped
     */
    virtual void on_stop() {}

    //=========================================================================
    // State access
    //=========================================================================

    virtual StrategyState& get_state() = 0;
    virtual const StrategyState& get_state() const = 0;
    virtual const StrategyConfig& get_config() const = 0;
    virtual std::string name() const = 0;

    //=========================================================================
    // Helpers
    //=========================================================================

    bool can_trade() const { return get_state().is_active; }

    int position_count() const {
        int count = 0;
        for (const auto& [_, qty] : get_state().positions) {
            if (qty != 0) count++;
        }
        return count;
    }
};

//=============================================================================
// Base Strategy Implementation
//=============================================================================

/**
 * @brief Base class with common functionality
 */
class StrategyBase : public IStrategy {
public:
    void initialize(const StrategyConfig& config) override {
        config_ = config;
        state_ = StrategyState{};
        bar_count_ = 0;
        on_init();
    }

    StrategyState& get_state() override { return state_; }
    const StrategyState& get_state() const override { return state_; }
    const StrategyConfig& get_config() const override { return config_; }
    std::string name() const override { return config_.name; }

protected:
    /**
     * @brief Called during initialization (override for custom setup)
     */
    virtual void on_init() {}

    /**
     * @brief Check if warmup period is complete
     */
    bool is_warmed_up() const { return bar_count_ >= config_.warmup_bars; }

    /**
     * @brief Increment bar count
     */
    void increment_bar_count() { bar_count_++; }

    /**
     * @brief Check position limits
     */
    bool can_open_position() const { return position_count() < config_.max_positions; }

    /**
     * @brief Create entry signal with stops
     */
    Signal create_entry_signal(InstrumentId inst, const Bar& bar, SignalDirection dir,
                               double strength = 1.0) {
        Signal s = Signal::entry(inst, bar.timestamp, dir, strength);
        s.price = bar.close;
        s.strategy_id = name();

        double price = bar.close.to_double();
        if (config_.use_stops && dir != SignalDirection::FLAT) {
            double stop_dist = price * config_.default_stop_pct;
            double target_dist = price * config_.default_target_pct;

            if (dir == SignalDirection::LONG) {
                s.stop_loss = Price::from_double(price - stop_dist);
                s.take_profit = Price::from_double(price + target_dist);
            } else {
                s.stop_loss = Price::from_double(price + stop_dist);
                s.take_profit = Price::from_double(price - target_dist);
            }
        }

        return s;
    }

    /**
     * @brief Create exit signal
     */
    Signal create_exit_signal(InstrumentId inst, const Bar& bar, const std::string& reason = "") {
        Signal s = Signal::exit(inst, bar.timestamp, reason);
        s.price = bar.close;
        s.strategy_id = name();
        return s;
    }

protected:
    StrategyConfig config_;
    StrategyState state_;
    int bar_count_ = 0;
};

//=============================================================================
// Example Strategies
//=============================================================================

/**
 * @brief Simple moving average crossover strategy
 */
class SMACrossover : public StrategyBase {
public:
    SMACrossover(size_t fast_period = 10, size_t slow_period = 30)
        : fast_period_(fast_period), slow_period_(slow_period) {}

protected:
    void on_init() override {
        config_.name =
            "SMA_Crossover_" + std::to_string(fast_period_) + "_" + std::to_string(slow_period_);
        config_.warmup_bars = slow_period_ + 5;

        // Initialize indicators for each instrument
        for (const auto& inst : config_.instruments) {
            fast_sma_[inst.value] = std::make_unique<SMA>(fast_period_);
            slow_sma_[inst.value] = std::make_unique<SMA>(slow_period_);
        }
    }

public:
    std::vector<Signal> on_bar(InstrumentId instrument, const Bar& bar) override {
        std::vector<Signal> signals;
        increment_bar_count();

        auto fast_it = fast_sma_.find(instrument.value);
        auto slow_it = slow_sma_.find(instrument.value);

        if (fast_it == fast_sma_.end()) {
            fast_sma_[instrument.value] = std::make_unique<SMA>(fast_period_);
            slow_sma_[instrument.value] = std::make_unique<SMA>(slow_period_);
            fast_it = fast_sma_.find(instrument.value);
            slow_it = slow_sma_.find(instrument.value);
        }

        double close = bar.close.to_double();

        // Store previous values before update
        double prev_fast = fast_it->second->value();
        double prev_slow = slow_it->second->value();
        bool was_ready = fast_it->second->ready() && slow_it->second->ready();

        // Update indicators
        fast_it->second->update(close);
        slow_it->second->update(close);

        if (!is_warmed_up()) return signals;
        if (!fast_it->second->ready() || !slow_it->second->ready()) return signals;

        double curr_fast = fast_it->second->value();
        double curr_slow = slow_it->second->value();

        bool has_pos = state_.has_position(instrument);
        bool is_long = state_.is_long(instrument);

        // Crossover detection
        if (was_ready) {
            bool golden_cross = prev_fast <= prev_slow && curr_fast > curr_slow;
            bool death_cross = prev_fast >= prev_slow && curr_fast < curr_slow;

            if (golden_cross && !is_long) {
                if (has_pos) {
                    signals.push_back(create_exit_signal(instrument, bar, "SMA cross exit"));
                }
                if (can_open_position()) {
                    signals.push_back(
                        create_entry_signal(instrument, bar, SignalDirection::LONG, 1.0));
                    signals.back().reason = "Golden cross";
                }
            } else if (death_cross && (is_long || !has_pos)) {
                if (has_pos) {
                    signals.push_back(create_exit_signal(instrument, bar, "SMA cross exit"));
                }
                if (config_.allow_shorting && can_open_position()) {
                    signals.push_back(
                        create_entry_signal(instrument, bar, SignalDirection::SHORT, 1.0));
                    signals.back().reason = "Death cross";
                }
            }
        }

        return signals;
    }

private:
    size_t fast_period_;
    size_t slow_period_;
    std::unordered_map<uint64_t, std::unique_ptr<SMA>> fast_sma_;
    std::unordered_map<uint64_t, std::unique_ptr<SMA>> slow_sma_;
};

/**
 * @brief Mean reversion strategy using Bollinger Bands
 */
class BollingerMeanReversion : public StrategyBase {
public:
    BollingerMeanReversion(size_t period = 20, double num_std = 2.0)
        : period_(period), num_std_(num_std) {}

protected:
    void on_init() override {
        config_.name = "BB_MeanReversion_" + std::to_string(period_);
        config_.warmup_bars = period_ + 5;
    }

public:
    std::vector<Signal> on_bar(InstrumentId instrument, const Bar& bar) override {
        std::vector<Signal> signals;
        increment_bar_count();

        auto it = bb_.find(instrument.value);
        if (it == bb_.end()) {
            bb_[instrument.value] = std::make_unique<BollingerBands>(period_, num_std_);
            it = bb_.find(instrument.value);
        }

        double close = bar.close.to_double();
        it->second->update(close);

        if (!is_warmed_up() || !it->second->ready()) return signals;

        double upper = it->second->upper();
        double lower = it->second->lower();
        double middle = it->second->middle();

        bool has_pos = state_.has_position(instrument);
        bool is_long = state_.is_long(instrument);

        // Entry signals
        if (!has_pos) {
            if (close < lower && can_open_position()) {
                // Price below lower band - buy (expect reversion)
                auto s = create_entry_signal(instrument, bar, SignalDirection::LONG);
                s.reason = "Below lower BB";
                s.strength = (lower - close) / (upper - lower);
                signals.push_back(s);
            } else if (close > upper && config_.allow_shorting && can_open_position()) {
                // Price above upper band - sell (expect reversion)
                auto s = create_entry_signal(instrument, bar, SignalDirection::SHORT);
                s.reason = "Above upper BB";
                s.strength = (close - upper) / (upper - lower);
                signals.push_back(s);
            }
        }
        // Exit signals
        else {
            if (is_long && close >= middle) {
                signals.push_back(create_exit_signal(instrument, bar, "Reached middle band"));
            } else if (!is_long && close <= middle) {
                signals.push_back(create_exit_signal(instrument, bar, "Reached middle band"));
            }
        }

        return signals;
    }

private:
    size_t period_;
    double num_std_;
    std::unordered_map<uint64_t, std::unique_ptr<BollingerBands>> bb_;
};

/**
 * @brief RSI momentum strategy
 */
class RSIMomentum : public StrategyBase {
public:
    RSIMomentum(size_t period = 14, double oversold = 30.0, double overbought = 70.0)
        : period_(period), oversold_(oversold), overbought_(overbought) {}

protected:
    void on_init() override {
        config_.name = "RSI_Momentum_" + std::to_string(period_);
        config_.warmup_bars = period_ + 5;
    }

public:
    std::vector<Signal> on_bar(InstrumentId instrument, const Bar& bar) override {
        std::vector<Signal> signals;
        increment_bar_count();

        auto it = rsi_.find(instrument.value);
        if (it == rsi_.end()) {
            rsi_[instrument.value] = std::make_unique<RSI>(period_);
            it = rsi_.find(instrument.value);
        }

        it->second->update(bar.close.to_double());

        if (!is_warmed_up() || !it->second->ready()) return signals;

        double rsi_val = it->second->value();
        bool has_pos = state_.has_position(instrument);
        bool is_long = state_.is_long(instrument);

        // Entry on oversold/overbought
        if (!has_pos) {
            if (rsi_val < oversold_ && can_open_position()) {
                auto s = create_entry_signal(instrument, bar, SignalDirection::LONG);
                s.reason = "RSI oversold";
                s.strength = (oversold_ - rsi_val) / oversold_;
                signals.push_back(s);
            } else if (rsi_val > overbought_ && config_.allow_shorting && can_open_position()) {
                auto s = create_entry_signal(instrument, bar, SignalDirection::SHORT);
                s.reason = "RSI overbought";
                s.strength = (rsi_val - overbought_) / (100.0 - overbought_);
                signals.push_back(s);
            }
        }
        // Exit when RSI normalizes
        else {
            if (is_long && rsi_val > 50.0) {
                signals.push_back(create_exit_signal(instrument, bar, "RSI normalized"));
            } else if (!is_long && rsi_val < 50.0) {
                signals.push_back(create_exit_signal(instrument, bar, "RSI normalized"));
            }
        }

        return signals;
    }

private:
    size_t period_;
    double oversold_;
    double overbought_;
    std::unordered_map<uint64_t, std::unique_ptr<RSI>> rsi_;
};

} // namespace trading::strategy

#endif // TRADING_STRATEGY_STRATEGY_BASE_HPP
