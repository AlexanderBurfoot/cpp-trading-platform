#pragma once

/**
 * @file adjustments.hpp
 * @brief Corporate action adjustments (splits, dividends)
 */

#ifndef TRADING_HISTORICAL_ADJUSTMENTS_HPP
#define TRADING_HISTORICAL_ADJUSTMENTS_HPP

#include "../types.hpp"
#include "bar.hpp"
#include "time_series.hpp"
#include <vector>
#include <algorithm>
#include <cmath>

namespace trading::historical {

/**
 * @brief Type of corporate action
 */
enum class AdjustmentType : uint8_t {
    SPLIT = 0,         ///< Stock split (e.g., 2:1)
    REVERSE_SPLIT = 1, ///< Reverse split (e.g., 1:10)
    DIVIDEND = 2,      ///< Cash dividend
    SPECIAL_DIVIDEND = 3,
    SPINOFF = 4,
};

/**
 * @brief Single adjustment event
 */
struct AdjustmentEvent {
    InstrumentId instrument;
    Timestamp ex_date; ///< Ex-dividend/ex-split date
    AdjustmentType type;
    double factor = 1.0;          ///< Multiplicative factor for prices
    double dividend_amount = 0.0; ///< Dividend per share (for dividend types)

    AdjustmentEvent() = default;

    // Split constructor (e.g., 2-for-1 split: ratio = 2.0)
    static AdjustmentEvent split(InstrumentId inst, Timestamp date, double ratio) {
        AdjustmentEvent e;
        e.instrument = inst;
        e.ex_date = date;
        e.type = AdjustmentType::SPLIT;
        e.factor = 1.0 / ratio; // Prices before split are divided by ratio
        return e;
    }

    // Reverse split constructor (e.g., 1-for-10: ratio = 10.0)
    static AdjustmentEvent reverse_split(InstrumentId inst, Timestamp date, double ratio) {
        AdjustmentEvent e;
        e.instrument = inst;
        e.ex_date = date;
        e.type = AdjustmentType::REVERSE_SPLIT;
        e.factor = ratio; // Prices before reverse split are multiplied
        return e;
    }

    // Dividend constructor
    static AdjustmentEvent dividend(InstrumentId inst, Timestamp date, double amount,
                                    double price_at_ex) {
        AdjustmentEvent e;
        e.instrument = inst;
        e.ex_date = date;
        e.type = AdjustmentType::DIVIDEND;
        e.dividend_amount = amount;
        // Factor adjusts prices to remove dividend gap
        e.factor = (price_at_ex - amount) / price_at_ex;
        return e;
    }

    bool operator<(const AdjustmentEvent& other) const { return ex_date < other.ex_date; }
};

/**
 * @brief Manages adjustment factors for an instrument
 */
class AdjustmentSchedule {
public:
    AdjustmentSchedule() = default;

    explicit AdjustmentSchedule(InstrumentId instrument) : instrument_(instrument) {}

    //=========================================================================
    // Adding events
    //=========================================================================

    void add_event(const AdjustmentEvent& event) {
        events_.push_back(event);
        std::sort(events_.begin(), events_.end());
        cumulative_dirty_ = true;
    }

    void add_split(Timestamp date, double ratio) {
        add_event(AdjustmentEvent::split(instrument_, date, ratio));
    }

    void add_reverse_split(Timestamp date, double ratio) {
        add_event(AdjustmentEvent::reverse_split(instrument_, date, ratio));
    }

    void add_dividend(Timestamp date, double amount, double price_at_ex) {
        add_event(AdjustmentEvent::dividend(instrument_, date, amount, price_at_ex));
    }

    //=========================================================================
    // Factor calculation
    //=========================================================================

    /**
     * @brief Get cumulative adjustment factor for a date
     * 
     * Returns factor to multiply historical prices by to make them
     * comparable to current prices.
     */
    double factor_at(Timestamp date) const {
        ensure_cumulative();

        // Binary search for date
        auto it =
            std::upper_bound(events_.begin(), events_.end(), date,
                             [](Timestamp d, const AdjustmentEvent& e) { return d < e.ex_date; });

        if (it == events_.begin()) {
            // Before all events - need full adjustment
            return cumulative_factors_.empty() ? 1.0 : cumulative_factors_.back();
        }

        if (it == events_.end()) {
            // On/after the most recent event - prices are already current.
            return 1.0;
        }

        size_t idx = std::distance(events_.begin(), it) - 1;
        return idx < cumulative_factors_.size() ? cumulative_factors_[idx] : 1.0;
    }

    /**
     * @brief Adjust a price from historical date to current
     */
    double adjust_price(double price, Timestamp date) const { return price * factor_at(date); }

    /**
     * @brief Unadjust a price (from adjusted to original)
     */
    double unadjust_price(double adjusted_price, Timestamp date) const {
        double f = factor_at(date);
        return f != 0.0 ? adjusted_price / f : adjusted_price;
    }

    //=========================================================================
    // Applying to data
    //=========================================================================

    /**
     * @brief Adjust a bar
     */
    AdjustedBar adjust_bar(const Bar& bar) const {
        double f = factor_at(bar.timestamp);
        return AdjustedBar(bar, f);
    }

    /**
     * @brief Adjust a series of bars
     */
    TimeSeries<AdjustedBar> adjust_bars(const BarSeries& bars) const {
        std::vector<AdjustedBar> result;
        result.reserve(bars.size());

        for (const auto& bar : bars) {
            result.push_back(adjust_bar(bar));
        }

        return TimeSeries<AdjustedBar>(std::move(result));
    }

    /**
     * @brief Adjust bar series in place (modifies Price fields)
     */
    void adjust_bars_inplace(BarSeries& bars) const {
        for (auto& bar : bars) {
            double f = factor_at(bar.timestamp);
            if (f != 1.0) {
                bar.open = Price::from_double(bar.open.to_double() * f);
                bar.high = Price::from_double(bar.high.to_double() * f);
                bar.low = Price::from_double(bar.low.to_double() * f);
                bar.close = Price::from_double(bar.close.to_double() * f);
            }
        }
    }

    //=========================================================================
    // Access
    //=========================================================================

    const std::vector<AdjustmentEvent>& events() const { return events_; }
    InstrumentId instrument() const { return instrument_; }
    bool empty() const { return events_.empty(); }
    size_t size() const { return events_.size(); }

private:
    void ensure_cumulative() const {
        if (!cumulative_dirty_) return;

        cumulative_factors_.clear();
        cumulative_factors_.reserve(events_.size());

        // Calculate cumulative factors from most recent backward
        double cum = 1.0;
        for (auto it = events_.rbegin(); it != events_.rend(); ++it) {
            cum *= it->factor;
            cumulative_factors_.push_back(cum);
        }

        // Reverse to match events order
        std::reverse(cumulative_factors_.begin(), cumulative_factors_.end());
        cumulative_dirty_ = false;
    }

private:
    InstrumentId instrument_;
    std::vector<AdjustmentEvent> events_;
    mutable std::vector<double> cumulative_factors_;
    mutable bool cumulative_dirty_ = true;
};

/**
 * @brief Collection of adjustment schedules for multiple instruments
 */
class AdjustmentManager {
public:
    void add_schedule(const AdjustmentSchedule& schedule) {
        schedules_[schedule.instrument().value] = schedule;
    }

    AdjustmentSchedule& get_or_create(InstrumentId instrument) {
        auto it = schedules_.find(instrument.value);
        if (it == schedules_.end()) {
            schedules_[instrument.value] = AdjustmentSchedule(instrument);
        }
        return schedules_[instrument.value];
    }

    const AdjustmentSchedule* get(InstrumentId instrument) const {
        auto it = schedules_.find(instrument.value);
        return it != schedules_.end() ? &it->second : nullptr;
    }

    double factor_at(InstrumentId instrument, Timestamp date) const {
        auto schedule = get(instrument);
        return schedule ? schedule->factor_at(date) : 1.0;
    }

    void adjust_bars_inplace(BarSeries& bars) const {
        if (bars.empty()) return;
        auto schedule = get(bars.front().instrument);
        if (schedule) {
            schedule->adjust_bars_inplace(bars);
        }
    }

private:
    std::unordered_map<uint64_t, AdjustmentSchedule> schedules_;
};

} // namespace trading::historical

#endif // TRADING_HISTORICAL_ADJUSTMENTS_HPP
