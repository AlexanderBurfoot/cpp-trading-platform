#pragma once

/**
 * @file time_series.hpp
 * @brief Generic time-indexed container for historical data
 */

#ifndef TRADING_HISTORICAL_TIME_SERIES_HPP
#define TRADING_HISTORICAL_TIME_SERIES_HPP

#include "../types.hpp"
#include <vector>
#include <algorithm>
#include <optional>
#include <stdexcept>
#include <functional>

namespace trading::historical {

/**
 * @brief Generic time series container
 * 
 * Stores time-indexed data with efficient lookup and slicing.
 * Data is stored in chronological order.
 * 
 * @tparam T Data type (must have .timestamp member of type Timestamp)
 */
template<typename T> class TimeSeries {
public:
    using value_type = T;
    using iterator = typename std::vector<T>::iterator;
    using const_iterator = typename std::vector<T>::const_iterator;

    TimeSeries() = default;

    explicit TimeSeries(std::vector<T> data) : data_(std::move(data)) { sort(); }

    //=========================================================================
    // Size and capacity
    //=========================================================================

    size_t size() const { return data_.size(); }
    bool empty() const { return data_.empty(); }
    void reserve(size_t n) { data_.reserve(n); }
    void clear() { data_.clear(); }

    //=========================================================================
    // Element access
    //=========================================================================

    const T& operator[](size_t idx) const { return data_[idx]; }
    T& operator[](size_t idx) { return data_[idx]; }

    const T& at(size_t idx) const { return data_.at(idx); }
    T& at(size_t idx) { return data_.at(idx); }

    const T& front() const { return data_.front(); }
    const T& back() const { return data_.back(); }

    T& front() { return data_.front(); }
    T& back() { return data_.back(); }

    //=========================================================================
    // Iterators
    //=========================================================================

    iterator begin() { return data_.begin(); }
    iterator end() { return data_.end(); }
    const_iterator begin() const { return data_.begin(); }
    const_iterator end() const { return data_.end(); }
    const_iterator cbegin() const { return data_.cbegin(); }
    const_iterator cend() const { return data_.cend(); }

    //=========================================================================
    // Time range
    //=========================================================================

    Timestamp start_time() const { return empty() ? Timestamp{} : data_.front().timestamp; }

    Timestamp end_time() const { return empty() ? Timestamp{} : data_.back().timestamp; }

    bool contains_time(Timestamp ts) const {
        return !empty() && ts >= start_time() && ts <= end_time();
    }

    //=========================================================================
    // Modification
    //=========================================================================

    void push_back(const T& item) {
        if (!data_.empty() && item.timestamp < data_.back().timestamp) {
            // Out of order - need to insert in sorted position
            auto it =
                std::lower_bound(data_.begin(), data_.end(), item,
                                 [](const T& a, const T& b) { return a.timestamp < b.timestamp; });
            data_.insert(it, item);
        } else {
            data_.push_back(item);
        }
    }

    void push_back(T&& item) {
        Timestamp ts = item.timestamp;
        if (!data_.empty() && ts < data_.back().timestamp) {
            auto it =
                std::lower_bound(data_.begin(), data_.end(), item,
                                 [](const T& a, const T& b) { return a.timestamp < b.timestamp; });
            data_.insert(it, std::move(item));
        } else {
            data_.push_back(std::move(item));
        }
    }

    template<typename... Args> void emplace_back(Args&&... args) {
        data_.emplace_back(std::forward<Args>(args)...);
        // Check if we need to sort
        if (data_.size() > 1 && data_.back().timestamp < data_[data_.size() - 2].timestamp) {
            sort();
        }
    }

    void sort() {
        std::stable_sort(data_.begin(), data_.end(),
                         [](const T& a, const T& b) { return a.timestamp < b.timestamp; });
    }

    //=========================================================================
    // Lookup by time
    //=========================================================================

    /**
     * @brief Find index of first element at or after timestamp
     */
    size_t lower_bound_index(Timestamp ts) const {
        auto it = std::lower_bound(data_.begin(), data_.end(), ts,
                                   [](const T& item, Timestamp t) { return item.timestamp < t; });
        return std::distance(data_.begin(), it);
    }

    /**
     * @brief Find index of first element after timestamp
     */
    size_t upper_bound_index(Timestamp ts) const {
        auto it = std::upper_bound(data_.begin(), data_.end(), ts,
                                   [](Timestamp t, const T& item) { return t < item.timestamp; });
        return std::distance(data_.begin(), it);
    }

    /**
     * @brief Get element at or before timestamp (for point-in-time queries)
     */
    std::optional<T> at_or_before(Timestamp ts) const {
        if (empty()) return std::nullopt;

        auto it = std::upper_bound(data_.begin(), data_.end(), ts,
                                   [](Timestamp t, const T& item) { return t < item.timestamp; });

        if (it == data_.begin()) return std::nullopt;
        --it;
        return *it;
    }

    /**
     * @brief Get element at exact timestamp
     */
    std::optional<T> at_time(Timestamp ts) const {
        auto it = std::lower_bound(data_.begin(), data_.end(), ts,
                                   [](const T& item, Timestamp t) { return item.timestamp < t; });

        if (it != data_.end() && it->timestamp == ts) {
            return *it;
        }
        return std::nullopt;
    }

    /**
     * @brief Get element at or after timestamp
     */
    std::optional<T> at_or_after(Timestamp ts) const {
        if (empty()) return std::nullopt;

        auto it = std::lower_bound(data_.begin(), data_.end(), ts,
                                   [](const T& item, Timestamp t) { return item.timestamp < t; });

        if (it == data_.end()) return std::nullopt;
        return *it;
    }

    //=========================================================================
    // Slicing
    //=========================================================================

    /**
     * @brief Get slice between timestamps [start, end]
     */
    TimeSeries<T> slice(Timestamp start, Timestamp end) const {
        size_t start_idx = lower_bound_index(start);
        size_t end_idx = upper_bound_index(end);

        std::vector<T> result(data_.begin() + start_idx, data_.begin() + end_idx);
        return TimeSeries<T>(std::move(result));
    }

    /**
     * @brief Get last n elements
     */
    TimeSeries<T> tail(size_t n) const {
        if (n >= size()) return *this;
        std::vector<T> result(data_.end() - n, data_.end());
        return TimeSeries<T>(std::move(result));
    }

    /**
     * @brief Get first n elements
     */
    TimeSeries<T> head(size_t n) const {
        if (n >= size()) return *this;
        std::vector<T> result(data_.begin(), data_.begin() + n);
        return TimeSeries<T>(std::move(result));
    }

    //=========================================================================
    // Transformations
    //=========================================================================

    /**
     * @brief Apply function to each element
     */
    template<typename Func> void for_each(Func&& func) {
        for (auto& item : data_) {
            func(item);
        }
    }

    template<typename Func> void for_each(Func&& func) const {
        for (const auto& item : data_) {
            func(item);
        }
    }

    /**
     * @brief Map to new time series
     */
    template<typename U, typename Func> TimeSeries<U> map(Func&& func) const {
        std::vector<U> result;
        result.reserve(size());
        for (const auto& item : data_) {
            result.push_back(func(item));
        }
        return TimeSeries<U>(std::move(result));
    }

    /**
     * @brief Filter elements
     */
    template<typename Pred> TimeSeries<T> filter(Pred&& pred) const {
        std::vector<T> result;
        for (const auto& item : data_) {
            if (pred(item)) {
                result.push_back(item);
            }
        }
        return TimeSeries<T>(std::move(result));
    }

    //=========================================================================
    // Statistics (requires T to have numeric price/value)
    //=========================================================================

    /**
     * @brief Extract values using accessor function
     */
    template<typename Func> std::vector<double> extract(Func&& accessor) const {
        std::vector<double> result;
        result.reserve(size());
        for (const auto& item : data_) {
            result.push_back(accessor(item));
        }
        return result;
    }

    //=========================================================================
    // Raw access
    //=========================================================================

    const std::vector<T>& data() const { return data_; }
    std::vector<T>& data() { return data_; }

private:
    std::vector<T> data_;
};

//=============================================================================
// Type aliases for common time series
//=============================================================================

// Forward declarations (defined in other headers)
struct Bar;
struct Trade;
struct Quote;
struct Tick;

using BarSeries = TimeSeries<Bar>;
using TradeSeries = TimeSeries<Trade>;
using QuoteSeries = TimeSeries<Quote>;
using TickSeries = TimeSeries<Tick>;

} // namespace trading::historical

#endif // TRADING_HISTORICAL_TIME_SERIES_HPP
