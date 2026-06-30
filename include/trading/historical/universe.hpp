#pragma once

/**
 * @file universe.hpp
 * @brief Instrument universe management
 */

#ifndef TRADING_HISTORICAL_UNIVERSE_HPP
#define TRADING_HISTORICAL_UNIVERSE_HPP

#include "../types.hpp"
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <optional>
#include <functional>

namespace trading::historical {

/**
 * @brief Asset class classification
 */
enum class AssetClass : uint8_t {
    EQUITY = 0,
    ETF = 1,
    FUTURE = 2,
    OPTION = 3,
    FOREX = 4,
    CRYPTO = 5,
    BOND = 6,
    INDEX = 7,
};

/**
 * @brief Extended instrument information
 */
struct InstrumentMetadata {
    InstrumentId id;
    std::string symbol;
    std::string name;
    AssetClass asset_class = AssetClass::EQUITY;
    std::string exchange;
    std::string currency = "USD";

    // Trading characteristics
    double tick_size = 0.01;
    double lot_size = 1.0;
    double min_order_size = 1.0;

    // Dates
    Timestamp listing_date;
    Timestamp delisting_date; // 0 if still active

    // Classification
    std::string sector;
    std::string industry;
    std::string country = "US";

    // Reference data
    double market_cap = 0.0;
    double shares_outstanding = 0.0;

    InstrumentMetadata() = default;

    InstrumentMetadata(InstrumentId id_, const std::string& sym) : id(id_), symbol(sym) {}

    bool is_active() const { return delisting_date.count() == 0; }

    bool is_active_on(Timestamp date) const {
        if (listing_date.count() > 0 && date < listing_date) return false;
        if (delisting_date.count() > 0 && date > delisting_date) return false;
        return true;
    }
};

/**
 * @brief Universe of tradeable instruments
 */
class Universe {
public:
    Universe() = default;
    explicit Universe(const std::string& name) : name_(name) {}

    //=========================================================================
    // Adding instruments
    //=========================================================================

    void add(const InstrumentMetadata& meta) {
        instruments_[meta.id.value] = meta;
        symbol_to_id_[meta.symbol] = meta.id;

        // Index by asset class
        by_asset_class_[static_cast<uint8_t>(meta.asset_class)].insert(meta.id.value);

        // Index by exchange
        if (!meta.exchange.empty()) {
            by_exchange_[meta.exchange].insert(meta.id.value);
        }

        // Index by sector
        if (!meta.sector.empty()) {
            by_sector_[meta.sector].insert(meta.id.value);
        }
    }

    void add(InstrumentId id, const std::string& symbol) { add(InstrumentMetadata(id, symbol)); }

    //=========================================================================
    // Lookup
    //=========================================================================

    std::optional<InstrumentMetadata> get(InstrumentId id) const {
        auto it = instruments_.find(id.value);
        return it != instruments_.end() ? std::optional{it->second} : std::nullopt;
    }

    std::optional<InstrumentMetadata> get(const std::string& symbol) const {
        auto it = symbol_to_id_.find(symbol);
        if (it == symbol_to_id_.end()) return std::nullopt;
        return get(it->second);
    }

    std::optional<InstrumentId> get_id(const std::string& symbol) const {
        auto it = symbol_to_id_.find(symbol);
        return it != symbol_to_id_.end() ? std::optional{it->second} : std::nullopt;
    }

    std::string get_symbol(InstrumentId id) const {
        auto meta = get(id);
        return meta ? meta->symbol : "";
    }

    bool contains(InstrumentId id) const {
        return instruments_.find(id.value) != instruments_.end();
    }

    bool contains(const std::string& symbol) const {
        return symbol_to_id_.find(symbol) != symbol_to_id_.end();
    }

    //=========================================================================
    // Filtering
    //=========================================================================

    std::vector<InstrumentId> all() const {
        std::vector<InstrumentId> result;
        result.reserve(instruments_.size());
        for (const auto& [id, _] : instruments_) {
            result.push_back(InstrumentId{id});
        }
        return result;
    }

    std::vector<InstrumentId> by_asset_class(AssetClass ac) const {
        auto it = by_asset_class_.find(static_cast<uint8_t>(ac));
        if (it == by_asset_class_.end()) return {};

        std::vector<InstrumentId> result;
        for (uint64_t id : it->second) {
            result.push_back(InstrumentId{id});
        }
        return result;
    }

    std::vector<InstrumentId> by_exchange(const std::string& exchange) const {
        auto it = by_exchange_.find(exchange);
        if (it == by_exchange_.end()) return {};

        std::vector<InstrumentId> result;
        for (uint64_t id : it->second) {
            result.push_back(InstrumentId{id});
        }
        return result;
    }

    std::vector<InstrumentId> by_sector(const std::string& sector) const {
        auto it = by_sector_.find(sector);
        if (it == by_sector_.end()) return {};

        std::vector<InstrumentId> result;
        for (uint64_t id : it->second) {
            result.push_back(InstrumentId{id});
        }
        return result;
    }

    std::vector<InstrumentId> active_on(Timestamp date) const {
        std::vector<InstrumentId> result;
        for (const auto& [id, meta] : instruments_) {
            if (meta.is_active_on(date)) {
                result.push_back(InstrumentId{id});
            }
        }
        return result;
    }

    /**
     * @brief Filter with custom predicate
     */
    std::vector<InstrumentId>
    filter(std::function<bool(const InstrumentMetadata&)> predicate) const {
        std::vector<InstrumentId> result;
        for (const auto& [id, meta] : instruments_) {
            if (predicate(meta)) {
                result.push_back(InstrumentId{id});
            }
        }
        return result;
    }

    //=========================================================================
    // Iteration
    //=========================================================================

    template<typename Func> void for_each(Func&& func) const {
        for (const auto& [_, meta] : instruments_) {
            func(meta);
        }
    }

    //=========================================================================
    // Statistics
    //=========================================================================

    size_t size() const { return instruments_.size(); }
    bool empty() const { return instruments_.empty(); }

    std::vector<std::string> exchanges() const {
        std::vector<std::string> result;
        for (const auto& [ex, _] : by_exchange_) {
            result.push_back(ex);
        }
        return result;
    }

    std::vector<std::string> sectors() const {
        std::vector<std::string> result;
        for (const auto& [s, _] : by_sector_) {
            result.push_back(s);
        }
        return result;
    }

    //=========================================================================
    // Metadata
    //=========================================================================

    const std::string& name() const { return name_; }
    void set_name(const std::string& name) { name_ = name; }

private:
    std::string name_;
    std::unordered_map<uint64_t, InstrumentMetadata> instruments_;
    std::unordered_map<std::string, InstrumentId> symbol_to_id_;

    // Indexes
    std::unordered_map<uint8_t, std::unordered_set<uint64_t>> by_asset_class_;
    std::unordered_map<std::string, std::unordered_set<uint64_t>> by_exchange_;
    std::unordered_map<std::string, std::unordered_set<uint64_t>> by_sector_;
};

/**
 * @brief Pre-defined universe builders
 */
namespace universes {

inline Universe sp500_like() {
    Universe u("SP500-like");
    // Would be populated from reference data in production
    return u;
}

inline Universe us_equities() {
    Universe u("US Equities");
    return u;
}

} // namespace universes

} // namespace trading::historical

#endif // TRADING_HISTORICAL_UNIVERSE_HPP
