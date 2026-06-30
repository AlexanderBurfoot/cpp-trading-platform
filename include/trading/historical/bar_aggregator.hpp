#pragma once

/**
 * @file bar_aggregator.hpp
 * @brief Aggregates ticks/trades into OHLCV bars
 */

#ifndef TRADING_HISTORICAL_BAR_AGGREGATOR_HPP
#define TRADING_HISTORICAL_BAR_AGGREGATOR_HPP

#include "tick.hpp"
#include "bar.hpp"
#include "time_series.hpp"
#include <functional>
#include <unordered_map>
#include <cmath>

namespace trading::historical {

/**
 * @brief Aggregates ticks into bars of specified period
 */
class BarAggregator {
public:
    using BarCallback = std::function<void(const Bar&)>;

    explicit BarAggregator(BarPeriod period = BarPeriod::MINUTE_1)
        : period_(period), period_ms_(bar_period_ms(period)) {}

    BarAggregator(BarPeriod period, BarCallback callback)
        : period_(period), period_ms_(bar_period_ms(period)), callback_(std::move(callback)) {}

    //=========================================================================
    // Configuration
    //=========================================================================

    void set_period(BarPeriod period) {
        period_ = period;
        period_ms_ = bar_period_ms(period);
    }

    BarPeriod period() const { return period_; }

    void set_callback(BarCallback callback) { callback_ = std::move(callback); }

    //=========================================================================
    // Processing
    //=========================================================================

    /**
     * @brief Process a trade
     */
    void on_trade(const Trade& trade) {
        if (!trade.is_valid()) return;

        Timestamp bar_time = align_to_period(trade.timestamp);
        auto& bar = get_or_create_bar(trade.instrument, bar_time);
        bar.update(trade.price, trade.size);

        check_bar_complete(trade.instrument, trade.timestamp);
    }

    /**
     * @brief Process a tick
     */
    void on_tick(const Tick& tick) {
        if (!tick.is_valid()) return;

        if (tick.is_trade()) {
            Trade t;
            t.instrument = tick.instrument;
            t.timestamp = tick.timestamp;
            t.price = tick.price;
            t.size = tick.size;
            on_trade(t);
        }
        // Quotes don't directly contribute to OHLCV (trades only)
    }

    /**
     * @brief Process multiple trades
     */
    void process(const TradeSeries& trades) {
        for (const auto& trade : trades) {
            on_trade(trade);
        }
    }

    /**
     * @brief Process multiple ticks
     */
    void process(const TickSeries& ticks) {
        for (const auto& tick : ticks) {
            on_tick(tick);
        }
    }

    /**
     * @brief Force close all open bars
     */
    void flush() {
        for (auto& [key, bar] : current_bars_) {
            if (!bar.is_empty()) {
                emit_bar(bar);
            }
        }
        current_bars_.clear();
    }

    /**
     * @brief Close bars for specific instrument
     */
    void flush(InstrumentId instrument) {
        auto it = current_bars_.find(instrument.value);
        if (it != current_bars_.end() && !it->second.is_empty()) {
            emit_bar(it->second);
            current_bars_.erase(it);
        }
    }

    //=========================================================================
    // Batch conversion
    //=========================================================================

    /**
     * @brief Convert trades to bars
     */
    static BarSeries aggregate(const TradeSeries& trades, BarPeriod period) {
        BarSeries result;

        BarAggregator agg(period, [&result](const Bar& bar) { result.push_back(bar); });

        agg.process(trades);
        agg.flush();

        return result;
    }

    /**
     * @brief Convert ticks to bars
     */
    static BarSeries aggregate(const TickSeries& ticks, BarPeriod period) {
        BarSeries result;

        BarAggregator agg(period, [&result](const Bar& bar) { result.push_back(bar); });

        agg.process(ticks);
        agg.flush();

        return result;
    }

    //=========================================================================
    // State access
    //=========================================================================

    /**
     * @brief Get current (incomplete) bar for instrument
     */
    std::optional<Bar> current_bar(InstrumentId instrument) const {
        auto it = current_bars_.find(instrument.value);
        if (it != current_bars_.end() && !it->second.is_empty()) {
            return it->second;
        }
        return std::nullopt;
    }

    /**
     * @brief Get all completed bars
     */
    const BarSeries& completed_bars() const { return completed_bars_; }

    /**
     * @brief Clear all state
     */
    void reset() {
        current_bars_.clear();
        completed_bars_.clear();
    }

private:
    /**
     * @brief Align timestamp to bar period boundary
     */
    Timestamp align_to_period(Timestamp ts) const {
        if (period_ms_ == 0) return ts; // TICK period

        int64_t ts_ms = std::chrono::duration_cast<std::chrono::milliseconds>(ts).count();
        int64_t aligned_ms = (ts_ms / period_ms_) * period_ms_;
        return std::chrono::milliseconds(aligned_ms);
    }

    /**
     * @brief Get or create bar for instrument at time
     */
    Bar& get_or_create_bar(InstrumentId instrument, Timestamp bar_time) {
        auto& bar = current_bars_[instrument.value];

        if (bar.is_empty() || bar.timestamp != bar_time) {
            // New bar period - emit old bar if exists
            if (!bar.is_empty()) {
                emit_bar(bar);
            }
            bar = Bar(instrument, bar_time, period_);
        }

        return bar;
    }

    /**
     * @brief Check if current bar is complete based on time
     */
    void check_bar_complete(InstrumentId instrument, Timestamp current_time) {
        if (period_ms_ == 0) return; // TICK bars complete immediately

        auto it = current_bars_.find(instrument.value);
        if (it == current_bars_.end()) return;

        auto& bar = it->second;
        if (bar.is_empty()) return;

        Timestamp bar_end = bar.timestamp + std::chrono::milliseconds(period_ms_);
        if (current_time >= bar_end) {
            emit_bar(bar);
            bar = Bar(); // Reset
        }
    }

    /**
     * @brief Emit completed bar
     */
    void emit_bar(const Bar& bar) {
        completed_bars_.push_back(bar);
        if (callback_) {
            callback_(bar);
        }
    }

private:
    BarPeriod period_;
    int64_t period_ms_;
    BarCallback callback_;

    std::unordered_map<uint64_t, Bar> current_bars_; // instrument -> current bar
    BarSeries completed_bars_;
};

//=============================================================================
// Bar resampling (e.g., 1-minute to 5-minute)
//=============================================================================

/**
 * @brief Resample bars to larger timeframe
 */
inline BarSeries resample_bars(const BarSeries& source, BarPeriod target_period) {
    if (source.empty()) return BarSeries();

    int64_t target_ms = bar_period_ms(target_period);
    if (target_ms == 0) return source; // Can't resample to TICK

    BarSeries result;
    Bar current;
    Timestamp current_period_start;

    auto align = [target_ms](Timestamp ts) {
        int64_t ts_ms = std::chrono::duration_cast<std::chrono::milliseconds>(ts).count();
        return std::chrono::milliseconds((ts_ms / target_ms) * target_ms);
    };

    for (const auto& bar : source) {
        Timestamp period_start = align(bar.timestamp);

        if (current.is_empty() || period_start != current_period_start) {
            // New period
            if (!current.is_empty()) {
                result.push_back(current);
            }
            current = Bar(bar.instrument, period_start, target_period);
            current.open = bar.open;
            current.high = bar.high;
            current.low = bar.low;
            current.close = bar.close;
            current.volume = bar.volume;
            current.trade_count = bar.trade_count;
            current.notional = bar.notional;
            current_period_start = period_start;
        } else {
            // Same period - merge
            current.merge(bar);
        }
    }

    if (!current.is_empty()) {
        result.push_back(current);
    }

    return result;
}

} // namespace trading::historical

#endif // TRADING_HISTORICAL_BAR_AGGREGATOR_HPP
