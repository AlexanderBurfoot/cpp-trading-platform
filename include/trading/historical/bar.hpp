#pragma once

/**
 * @file bar.hpp
 * @brief OHLCV bar structure for aggregated price data
 */

#ifndef TRADING_HISTORICAL_BAR_HPP
#define TRADING_HISTORICAL_BAR_HPP

#include "../types.hpp"
#include <cstdint>
#include <ostream>
#include <cmath>
#include <algorithm>

namespace trading::historical {

/**
 * @brief Bar period/timeframe
 */
enum class BarPeriod : uint8_t {
    TICK = 0, ///< Tick-by-tick (not time-based)
    SECOND_1 = 1,
    SECOND_5 = 2,
    SECOND_10 = 3,
    SECOND_30 = 4,
    MINUTE_1 = 5,
    MINUTE_5 = 6,
    MINUTE_15 = 7,
    MINUTE_30 = 8,
    HOUR_1 = 9,
    HOUR_4 = 10,
    DAY_1 = 11,
    WEEK_1 = 12,
    MONTH_1 = 13,
};

/**
 * @brief Get bar period duration in milliseconds
 */
inline int64_t bar_period_ms(BarPeriod period) {
    switch (period) {
    case BarPeriod::TICK:
        return 0;
    case BarPeriod::SECOND_1:
        return 1000;
    case BarPeriod::SECOND_5:
        return 5000;
    case BarPeriod::SECOND_10:
        return 10000;
    case BarPeriod::SECOND_30:
        return 30000;
    case BarPeriod::MINUTE_1:
        return 60000;
    case BarPeriod::MINUTE_5:
        return 300000;
    case BarPeriod::MINUTE_15:
        return 900000;
    case BarPeriod::MINUTE_30:
        return 1800000;
    case BarPeriod::HOUR_1:
        return 3600000;
    case BarPeriod::HOUR_4:
        return 14400000;
    case BarPeriod::DAY_1:
        return 86400000;
    case BarPeriod::WEEK_1:
        return 604800000;
    case BarPeriod::MONTH_1:
        return 2592000000; // 30 days approx
    }
    return 0;
}

inline const char* bar_period_name(BarPeriod period) {
    switch (period) {
    case BarPeriod::TICK:
        return "TICK";
    case BarPeriod::SECOND_1:
        return "1S";
    case BarPeriod::SECOND_5:
        return "5S";
    case BarPeriod::SECOND_10:
        return "10S";
    case BarPeriod::SECOND_30:
        return "30S";
    case BarPeriod::MINUTE_1:
        return "1M";
    case BarPeriod::MINUTE_5:
        return "5M";
    case BarPeriod::MINUTE_15:
        return "15M";
    case BarPeriod::MINUTE_30:
        return "30M";
    case BarPeriod::HOUR_1:
        return "1H";
    case BarPeriod::HOUR_4:
        return "4H";
    case BarPeriod::DAY_1:
        return "1D";
    case BarPeriod::WEEK_1:
        return "1W";
    case BarPeriod::MONTH_1:
        return "1MO";
    }
    return "?";
}

/**
 * @brief OHLCV bar structure
 */
struct Bar {
    InstrumentId instrument;
    Timestamp timestamp; ///< Bar open time
    BarPeriod period = BarPeriod::MINUTE_1;

    Price open;
    Price high;
    Price low;
    Price close;
    Quantity volume = 0;
    uint64_t trade_count = 0; ///< Number of trades in bar
    double vwap = 0.0;        ///< Volume-weighted average price
    double notional = 0.0;    ///< Total notional traded

    Bar() = default;

    Bar(InstrumentId inst, Timestamp ts, BarPeriod p = BarPeriod::MINUTE_1)
        : instrument(inst), timestamp(ts), period(p) {}

    Bar(InstrumentId inst, Timestamp ts, Price o, Price h, Price l, Price c, Quantity vol = 0,
        BarPeriod p = BarPeriod::DAY_1)
        : instrument(inst), timestamp(ts), period(p), open(o), high(h), low(l), close(c),
          volume(vol) {
        if (volume > 0) {
            vwap = (o.to_double() + h.to_double() + l.to_double() + c.to_double()) / 4.0;
            notional = vwap * volume;
        }
    }

    Bar(InstrumentId inst, Timestamp ts, double o, double h, double l, double c, Quantity vol = 0,
        BarPeriod p = BarPeriod::DAY_1)
        : Bar(inst, ts, Price::from_double(o), Price::from_double(h), Price::from_double(l),
              Price::from_double(c), vol, p) {}

    //=========================================================================
    // Validity
    //=========================================================================

    bool is_valid() const {
        return instrument.value != 0 && open.is_valid() && high.is_valid() && low.is_valid() &&
               close.is_valid() && high >= low && high >= open && high >= close && low <= open &&
               low <= close;
    }

    bool is_empty() const { return !open.is_valid(); }

    //=========================================================================
    // Price calculations
    //=========================================================================

    Price mid() const { return Price((high.ticks() + low.ticks()) / 2); }

    Price typical_price() const { return Price((high.ticks() + low.ticks() + close.ticks()) / 3); }

    Price range() const { return high - low; }

    double range_pct() const {
        if (!low.is_valid() || low.to_double() == 0) return 0.0;
        return (high.to_double() - low.to_double()) / low.to_double() * 100.0;
    }

    double body() const { return close.to_double() - open.to_double(); }

    double body_pct() const {
        if (!open.is_valid() || open.to_double() == 0) return 0.0;
        return (close.to_double() - open.to_double()) / open.to_double() * 100.0;
    }

    //=========================================================================
    // Return calculations
    //=========================================================================

    double return_pct() const { return body_pct(); }

    double log_return() const {
        if (!open.is_valid() || !close.is_valid()) return 0.0;
        double o = open.to_double();
        double c = close.to_double();
        if (o <= 0 || c <= 0) return 0.0;
        return std::log(c / o);
    }

    //=========================================================================
    // Direction
    //=========================================================================

    bool is_green() const { return close > open; }
    bool is_red() const { return close < open; }
    bool is_doji() const {
        double b = std::abs(body());
        double r = range().to_double();
        return r > 0 && b / r < 0.1; // Body < 10% of range
    }

    //=========================================================================
    // Update (for building bars)
    //=========================================================================

    void update(Price price, Quantity qty = 1) {
        if (!open.is_valid()) {
            open = high = low = close = price;
        } else {
            if (price > high) high = price;
            if (price < low) low = price;
            close = price;
        }
        volume += qty;
        trade_count++;
        notional += price.to_double() * qty;
        vwap = volume > 0 ? notional / volume : 0.0;
    }

    void update(double price, Quantity qty = 1) { update(Price::from_double(price), qty); }

    //=========================================================================
    // Merge bars
    //=========================================================================

    void merge(const Bar& other) {
        if (!other.is_valid()) return;

        if (!is_valid()) {
            *this = other;
            return;
        }

        if (other.high > high) high = other.high;
        if (other.low < low) low = other.low;
        close = other.close;
        volume += other.volume;
        trade_count += other.trade_count;
        notional += other.notional;
        vwap = volume > 0 ? notional / volume : 0.0;
    }

    //=========================================================================
    // Comparison
    //=========================================================================

    bool operator<(const Bar& other) const { return timestamp < other.timestamp; }

    bool operator==(const Bar& other) const {
        return instrument == other.instrument && timestamp == other.timestamp &&
               period == other.period;
    }
};

/**
 * @brief Adjusted bar with split/dividend adjustments applied
 */
struct AdjustedBar : public Bar {
    double adjustment_factor = 1.0;

    Price unadjusted_open;
    Price unadjusted_high;
    Price unadjusted_low;
    Price unadjusted_close;

    AdjustedBar() = default;

    AdjustedBar(const Bar& bar, double factor = 1.0)
        : Bar(bar), adjustment_factor(factor), unadjusted_open(bar.open), unadjusted_high(bar.high),
          unadjusted_low(bar.low), unadjusted_close(bar.close) {
        if (factor != 1.0) {
            open = Price::from_double(bar.open.to_double() * factor);
            high = Price::from_double(bar.high.to_double() * factor);
            low = Price::from_double(bar.low.to_double() * factor);
            close = Price::from_double(bar.close.to_double() * factor);
        }
    }
};

inline std::ostream& operator<<(std::ostream& os, const Bar& b) {
    os << "Bar{" << b.instrument.value << " " << bar_period_name(b.period)
       << " O:" << b.open.to_double() << " H:" << b.high.to_double() << " L:" << b.low.to_double()
       << " C:" << b.close.to_double() << " V:" << b.volume << "}";
    return os;
}

} // namespace trading::historical

#endif // TRADING_HISTORICAL_BAR_HPP
