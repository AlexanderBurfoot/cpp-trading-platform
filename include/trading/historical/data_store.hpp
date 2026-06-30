#pragma once

/**
 * @file data_store.hpp
 * @brief Historical data storage interface and in-memory implementation
 */

#ifndef TRADING_HISTORICAL_DATA_STORE_HPP
#define TRADING_HISTORICAL_DATA_STORE_HPP

#include "tick.hpp"
#include "bar.hpp"
#include "time_series.hpp"
#include "universe.hpp"
#include <unordered_map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <optional>

namespace trading::historical {

/**
 * @brief Abstract interface for historical data storage
 */
class IDataStore {
public:
    virtual ~IDataStore() = default;

    //=========================================================================
    // Bar data
    //=========================================================================

    virtual void store_bars(InstrumentId instrument, BarPeriod period, const BarSeries& bars) = 0;

    virtual BarSeries load_bars(InstrumentId instrument, BarPeriod period, Timestamp start,
                                Timestamp end) = 0;

    virtual BarSeries load_bars(InstrumentId instrument, BarPeriod period) = 0;

    virtual bool has_bars(InstrumentId instrument, BarPeriod period) const = 0;

    //=========================================================================
    // Trade data
    //=========================================================================

    virtual void store_trades(InstrumentId instrument, const TradeSeries& trades) = 0;

    virtual TradeSeries load_trades(InstrumentId instrument, Timestamp start, Timestamp end) = 0;

    virtual bool has_trades(InstrumentId instrument) const = 0;

    //=========================================================================
    // Quote data
    //=========================================================================

    virtual void store_quotes(InstrumentId instrument, const QuoteSeries& quotes) = 0;

    virtual QuoteSeries load_quotes(InstrumentId instrument, Timestamp start, Timestamp end) = 0;

    virtual bool has_quotes(InstrumentId instrument) const = 0;

    //=========================================================================
    // Metadata
    //=========================================================================

    virtual std::vector<InstrumentId> instruments() const = 0;

    virtual std::pair<Timestamp, Timestamp>
    date_range(InstrumentId instrument, BarPeriod period = BarPeriod::DAY_1) const = 0;
};

/**
 * @brief In-memory data store implementation
 */
class MemoryDataStore : public IDataStore {
public:
    //=========================================================================
    // Bar data
    //=========================================================================

    void store_bars(InstrumentId instrument, BarPeriod period, const BarSeries& bars) override {
        std::unique_lock lock(mutex_);
        auto& storage = bar_data_[make_key(instrument, period)];

        // Merge with existing data
        for (const auto& bar : bars) {
            storage.push_back(bar);
        }
        storage.sort();

        instruments_.insert(instrument.value);
    }

    BarSeries load_bars(InstrumentId instrument, BarPeriod period, Timestamp start,
                        Timestamp end) override {
        std::shared_lock lock(mutex_);
        auto it = bar_data_.find(make_key(instrument, period));
        if (it == bar_data_.end()) return BarSeries();
        return it->second.slice(start, end);
    }

    BarSeries load_bars(InstrumentId instrument, BarPeriod period) override {
        std::shared_lock lock(mutex_);
        auto it = bar_data_.find(make_key(instrument, period));
        if (it == bar_data_.end()) return BarSeries();
        return it->second;
    }

    bool has_bars(InstrumentId instrument, BarPeriod period) const override {
        std::shared_lock lock(mutex_);
        auto it = bar_data_.find(make_key(instrument, period));
        return it != bar_data_.end() && !it->second.empty();
    }

    //=========================================================================
    // Trade data
    //=========================================================================

    void store_trades(InstrumentId instrument, const TradeSeries& trades) override {
        std::unique_lock lock(mutex_);
        auto& storage = trade_data_[instrument.value];

        for (const auto& trade : trades) {
            storage.push_back(trade);
        }
        storage.sort();

        instruments_.insert(instrument.value);
    }

    TradeSeries load_trades(InstrumentId instrument, Timestamp start, Timestamp end) override {
        std::shared_lock lock(mutex_);
        auto it = trade_data_.find(instrument.value);
        if (it == trade_data_.end()) return TradeSeries();
        return it->second.slice(start, end);
    }

    bool has_trades(InstrumentId instrument) const override {
        std::shared_lock lock(mutex_);
        auto it = trade_data_.find(instrument.value);
        return it != trade_data_.end() && !it->second.empty();
    }

    //=========================================================================
    // Quote data
    //=========================================================================

    void store_quotes(InstrumentId instrument, const QuoteSeries& quotes) override {
        std::unique_lock lock(mutex_);
        auto& storage = quote_data_[instrument.value];

        for (const auto& quote : quotes) {
            storage.push_back(quote);
        }
        storage.sort();

        instruments_.insert(instrument.value);
    }

    QuoteSeries load_quotes(InstrumentId instrument, Timestamp start, Timestamp end) override {
        std::shared_lock lock(mutex_);
        auto it = quote_data_.find(instrument.value);
        if (it == quote_data_.end()) return QuoteSeries();
        return it->second.slice(start, end);
    }

    bool has_quotes(InstrumentId instrument) const override {
        std::shared_lock lock(mutex_);
        auto it = quote_data_.find(instrument.value);
        return it != quote_data_.end() && !it->second.empty();
    }

    //=========================================================================
    // Metadata
    //=========================================================================

    std::vector<InstrumentId> instruments() const override {
        std::shared_lock lock(mutex_);
        std::vector<InstrumentId> result;
        result.reserve(instruments_.size());
        for (uint64_t id : instruments_) {
            result.push_back(InstrumentId{id});
        }
        return result;
    }

    std::pair<Timestamp, Timestamp> date_range(InstrumentId instrument,
                                               BarPeriod period) const override {
        std::shared_lock lock(mutex_);
        auto it = bar_data_.find(make_key(instrument, period));
        if (it == bar_data_.end() || it->second.empty()) {
            return {Timestamp{}, Timestamp{}};
        }
        return {it->second.start_time(), it->second.end_time()};
    }

    //=========================================================================
    // Additional methods
    //=========================================================================

    void clear() {
        std::unique_lock lock(mutex_);
        bar_data_.clear();
        trade_data_.clear();
        quote_data_.clear();
        instruments_.clear();
    }

    size_t bar_count(InstrumentId instrument, BarPeriod period) const {
        std::shared_lock lock(mutex_);
        auto it = bar_data_.find(make_key(instrument, period));
        return it != bar_data_.end() ? it->second.size() : 0;
    }

    size_t trade_count(InstrumentId instrument) const {
        std::shared_lock lock(mutex_);
        auto it = trade_data_.find(instrument.value);
        return it != trade_data_.end() ? it->second.size() : 0;
    }

private:
    static uint64_t make_key(InstrumentId instrument, BarPeriod period) {
        return (instrument.value << 8) | static_cast<uint8_t>(period);
    }

private:
    mutable std::shared_mutex mutex_;

    std::unordered_map<uint64_t, BarSeries> bar_data_;     // (instrument<<8|period) -> bars
    std::unordered_map<uint64_t, TradeSeries> trade_data_; // instrument -> trades
    std::unordered_map<uint64_t, QuoteSeries> quote_data_; // instrument -> quotes
    std::unordered_set<uint64_t> instruments_;
};

/**
 * @brief Convenience wrapper around data store
 */
class DataManager {
public:
    explicit DataManager(std::shared_ptr<IDataStore> store = nullptr)
        : store_(store ? store : std::make_shared<MemoryDataStore>()) {}

    IDataStore& store() { return *store_; }
    const IDataStore& store() const { return *store_; }

    Universe& universe() { return universe_; }
    const Universe& universe() const { return universe_; }

    //=========================================================================
    // Convenience methods
    //=========================================================================

    void add_instrument(InstrumentId id, const std::string& symbol) { universe_.add(id, symbol); }

    void store_daily_bars(InstrumentId instrument, const BarSeries& bars) {
        store_->store_bars(instrument, BarPeriod::DAY_1, bars);
    }

    BarSeries get_daily_bars(InstrumentId instrument) {
        return store_->load_bars(instrument, BarPeriod::DAY_1);
    }

    BarSeries get_daily_bars(const std::string& symbol) {
        auto id = universe_.get_id(symbol);
        if (!id) return BarSeries();
        return get_daily_bars(*id);
    }

private:
    std::shared_ptr<IDataStore> store_;
    Universe universe_;
};

} // namespace trading::historical

#endif // TRADING_HISTORICAL_DATA_STORE_HPP
