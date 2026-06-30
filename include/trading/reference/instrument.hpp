#pragma once
/**
 * @file instrument.hpp
 * @brief Core instrument definitions, types, and attributes
 * 
 * Provides the foundational data structures for representing tradeable
 * instruments across asset classes. This is the central reference point
 * for instrument metadata used throughout the trading system.
 */

#ifndef TRADING_REFERENCE_INSTRUMENT_HPP
#define TRADING_REFERENCE_INSTRUMENT_HPP

#include <string>
#include <cstdint>
#include <chrono>
#include <optional>
#include <vector>
#include <unordered_map>
#include <memory>
#include <functional>

namespace trading::reference {

//=============================================================================
// Instrument Identifiers
//=============================================================================

/// Unique internal instrument identifier
using InstrumentId = uint64_t;

/// Invalid instrument sentinel
constexpr InstrumentId INVALID_INSTRUMENT_ID = 0;

/// Security Identifier types
enum class IdentifierType : uint8_t {
    INTERNAL = 0, // Internal system ID
    TICKER = 1,   // Exchange ticker symbol
    ISIN = 2,     // International Securities Identification Number
    CUSIP = 3,    // Committee on Uniform Securities Identification Procedures
    SEDOL = 4,    // Stock Exchange Daily Official List
    FIGI = 5,     // Financial Instrument Global Identifier
    RIC = 6,      // Reuters Instrument Code
    BBG = 7,      // Bloomberg identifier
    EXCHANGE = 8, // Exchange-specific identifier
};

/// Security identifier with type
struct SecurityIdentifier {
    IdentifierType type = IdentifierType::INTERNAL;
    std::string value;

    bool operator==(const SecurityIdentifier& other) const {
        return type == other.type && value == other.value;
    }
};

//=============================================================================
// Asset Classes & Instrument Types
//=============================================================================

/// Top-level asset class
enum class AssetClass : uint8_t {
    UNKNOWN = 0,
    EQUITY = 1,
    FIXED_INCOME = 2,
    CURRENCY = 3,
    COMMODITY = 4,
    DERIVATIVE = 5,
    CRYPTO = 6,
    INDEX = 7,
};

/// Specific instrument type within asset class
enum class InstrumentType : uint8_t {
    UNKNOWN = 0,

    // Equity
    COMMON_STOCK = 10,
    PREFERRED_STOCK = 11,
    ADR = 12, // American Depositary Receipt
    ETF = 13,
    ETN = 14, // Exchange Traded Note
    REIT = 15,
    WARRANT = 16,
    RIGHT = 17,

    // Fixed Income
    GOVERNMENT_BOND = 20,
    CORPORATE_BOND = 21,
    MUNICIPAL_BOND = 22,
    CONVERTIBLE_BOND = 23,

    // Derivatives
    FUTURE = 30,
    OPTION = 31,
    SWAP = 32,
    FORWARD = 33,
    CFD = 34, // Contract for Difference

    // Currency
    FX_SPOT = 40,
    FX_FORWARD = 41,

    // Crypto
    CRYPTO_SPOT = 50,
    CRYPTO_PERP = 51, // Perpetual future

    // Index
    EQUITY_INDEX = 60,
    VOLATILITY_INDEX = 61,
};

/// Option type for derivatives
enum class OptionStyle : uint8_t {
    NONE = 0,
    CALL = 1,
    PUT = 2,
};

/// Option exercise style
enum class ExerciseStyle : uint8_t {
    NONE = 0,
    AMERICAN = 1,
    EUROPEAN = 2,
    BERMUDAN = 3,
};

/// Settlement type
enum class SettlementType : uint8_t {
    UNKNOWN = 0,
    CASH = 1,
    PHYSICAL = 2,
};

//=============================================================================
// Currency
//=============================================================================

/// ISO 4217 currency codes (subset)
enum class Currency : uint16_t {
    UNKNOWN = 0,
    USD = 840,
    EUR = 978,
    GBP = 826,
    JPY = 392,
    CHF = 756,
    AUD = 36,
    CAD = 124,
    CNY = 156,
    HKD = 344,
    SGD = 702,
    KRW = 410,
    INR = 356,
    BRL = 986,
    MXN = 484,
    BTC = 1000, // Non-standard
    ETH = 1001, // Non-standard
};

inline std::string currency_to_string(Currency ccy) {
    switch (ccy) {
    case Currency::USD:
        return "USD";
    case Currency::EUR:
        return "EUR";
    case Currency::GBP:
        return "GBP";
    case Currency::JPY:
        return "JPY";
    case Currency::CHF:
        return "CHF";
    case Currency::AUD:
        return "AUD";
    case Currency::CAD:
        return "CAD";
    case Currency::CNY:
        return "CNY";
    case Currency::HKD:
        return "HKD";
    case Currency::SGD:
        return "SGD";
    case Currency::KRW:
        return "KRW";
    case Currency::INR:
        return "INR";
    case Currency::BRL:
        return "BRL";
    case Currency::MXN:
        return "MXN";
    case Currency::BTC:
        return "BTC";
    case Currency::ETH:
        return "ETH";
    default:
        return "UNKNOWN";
    }
}

//=============================================================================
// Exchange & Venue
//=============================================================================

/// Market Identifier Code (MIC)
struct Exchange {
    std::string mic; // ISO 10383 MIC
    std::string name;
    std::string country;
    std::string timezone;
    bool is_primary = false;

    bool operator==(const Exchange& other) const { return mic == other.mic; }
};

/// Common exchanges
namespace exchanges {
inline Exchange NYSE() {
    return {"XNYS", "New York Stock Exchange", "US", "America/New_York", true};
}
inline Exchange NASDAQ() {
    return {"XNAS", "NASDAQ", "US", "America/New_York", true};
}
inline Exchange LSE() {
    return {"XLON", "London Stock Exchange", "GB", "Europe/London", true};
}
inline Exchange TSE() {
    return {"XTKS", "Tokyo Stock Exchange", "JP", "Asia/Tokyo", true};
}
inline Exchange HKEX() {
    return {"XHKG", "Hong Kong Stock Exchange", "HK", "Asia/Hong_Kong", true};
}
inline Exchange ASX() {
    return {"XASX", "Australian Securities Exchange", "AU", "Australia/Sydney", true};
}
inline Exchange CME() {
    return {"XCME", "Chicago Mercantile Exchange", "US", "America/Chicago", true};
}
inline Exchange EUREX() {
    return {"XEUR", "Eurex", "DE", "Europe/Berlin", true};
}
} // namespace exchanges

//=============================================================================
// Instrument Status
//=============================================================================

/// Trading status
enum class TradingStatus : uint8_t {
    UNKNOWN = 0,
    ACTIVE = 1,     // Normal trading
    HALTED = 2,     // Trading halted
    SUSPENDED = 3,  // Trading suspended
    DELISTED = 4,   // No longer tradeable
    PRE_OPEN = 5,   // Pre-market
    AUCTION = 6,    // Auction period
    POST_CLOSE = 7, // After hours
};

/// Instrument lifecycle status
enum class LifecycleStatus : uint8_t {
    UNKNOWN = 0,
    PENDING = 1,  // Not yet active
    ACTIVE = 2,   // Currently tradeable
    EXPIRED = 3,  // Derivative has expired
    MATURED = 4,  // Bond has matured
    DELISTED = 5, // Removed from exchange
    MERGED = 6,   // Company merged
    ACQUIRED = 7, // Company acquired
};

//=============================================================================
// Core Instrument Definition
//=============================================================================

/// Complete instrument definition
struct Instrument {
    // Primary identification
    InstrumentId id = INVALID_INSTRUMENT_ID;
    std::string symbol; // Primary ticker
    std::string name;   // Full name
    std::string description;

    // Classification
    AssetClass asset_class = AssetClass::UNKNOWN;
    InstrumentType type = InstrumentType::UNKNOWN;
    std::string sector;
    std::string industry;
    std::string country; // ISO 3166-1 alpha-2

    // Identifiers
    std::vector<SecurityIdentifier> identifiers;

    // Trading attributes
    Currency currency = Currency::UNKNOWN;
    Exchange primary_exchange;
    std::vector<Exchange> listed_exchanges;

    // Contract specifications (see contract_spec.hpp for details)
    double tick_size = 0.01;
    double lot_size = 1.0;
    double min_order_size = 1.0;
    double max_order_size = 1e9;
    double contract_multiplier = 1.0;
    int price_precision = 2;
    int quantity_precision = 0;

    // Derivative-specific
    InstrumentId underlying_id = INVALID_INSTRUMENT_ID;
    OptionStyle option_type = OptionStyle::NONE;
    ExerciseStyle exercise_style = ExerciseStyle::NONE;
    double strike_price = 0.0;
    std::chrono::system_clock::time_point expiry;
    SettlementType settlement = SettlementType::UNKNOWN;

    // Status
    TradingStatus trading_status = TradingStatus::UNKNOWN;
    LifecycleStatus lifecycle_status = LifecycleStatus::UNKNOWN;
    bool is_tradeable = true;
    bool is_shortable = true;
    bool is_marginable = true;

    // Timestamps
    std::chrono::system_clock::time_point created_at;
    std::chrono::system_clock::time_point updated_at;
    uint64_t version = 0;

    // Helper methods
    bool is_valid() const { return id != INVALID_INSTRUMENT_ID && !symbol.empty(); }
    bool is_derivative() const { return asset_class == AssetClass::DERIVATIVE; }
    bool is_option() const { return type == InstrumentType::OPTION; }
    bool is_future() const { return type == InstrumentType::FUTURE; }
    bool is_equity() const { return asset_class == AssetClass::EQUITY; }
    bool is_etf() const { return type == InstrumentType::ETF; }
    bool has_expiry() const { return expiry != std::chrono::system_clock::time_point{}; }

    /// Get identifier by type
    std::optional<std::string> get_identifier(IdentifierType type) const {
        for (const auto& id : identifiers) {
            if (id.type == type) return id.value;
        }
        return std::nullopt;
    }

    /// Add identifier
    void add_identifier(IdentifierType type, const std::string& value) {
        identifiers.push_back({type, value});
    }
};

//=============================================================================
// Instrument Repository
//=============================================================================

/// Thread-safe instrument repository
class InstrumentRepository {
public:
    using InstrumentPtr = std::shared_ptr<const Instrument>;
    using UpdateCallback = std::function<void(const Instrument&)>;

    InstrumentRepository() = default;

    /// Add or update instrument
    void upsert(const Instrument& instrument) {
        auto ptr = std::make_shared<Instrument>(instrument);
        ptr->updated_at = std::chrono::system_clock::now();
        ptr->version++;

        by_id_[instrument.id] = ptr;
        by_symbol_[instrument.symbol] = ptr;

        for (const auto& id : instrument.identifiers) {
            by_identifier_[{id.type, id.value}] = ptr;
        }

        // Notify subscribers
        for (const auto& cb : callbacks_) {
            cb(*ptr);
        }
    }

    /// Get by internal ID
    InstrumentPtr get(InstrumentId id) const {
        auto it = by_id_.find(id);
        return it != by_id_.end() ? it->second : nullptr;
    }

    /// Get by symbol
    InstrumentPtr get_by_symbol(const std::string& symbol) const {
        auto it = by_symbol_.find(symbol);
        return it != by_symbol_.end() ? it->second : nullptr;
    }

    /// Get by any identifier
    InstrumentPtr get_by_identifier(IdentifierType type, const std::string& value) const {
        auto it = by_identifier_.find({type, value});
        return it != by_identifier_.end() ? it->second : nullptr;
    }

    /// Get all instruments
    std::vector<InstrumentPtr> get_all() const {
        std::vector<InstrumentPtr> result;
        result.reserve(by_id_.size());
        for (const auto& [_, ptr] : by_id_) {
            result.push_back(ptr);
        }
        return result;
    }

    /// Get instruments by type
    std::vector<InstrumentPtr> get_by_type(InstrumentType type) const {
        std::vector<InstrumentPtr> result;
        for (const auto& [_, ptr] : by_id_) {
            if (ptr->type == type) result.push_back(ptr);
        }
        return result;
    }

    /// Get instruments by asset class
    std::vector<InstrumentPtr> get_by_asset_class(AssetClass ac) const {
        std::vector<InstrumentPtr> result;
        for (const auto& [_, ptr] : by_id_) {
            if (ptr->asset_class == ac) result.push_back(ptr);
        }
        return result;
    }

    /// Get derivatives for underlying
    std::vector<InstrumentPtr> get_derivatives(InstrumentId underlying_id) const {
        std::vector<InstrumentPtr> result;
        for (const auto& [_, ptr] : by_id_) {
            if (ptr->underlying_id == underlying_id) result.push_back(ptr);
        }
        return result;
    }

    /// Remove instrument
    bool remove(InstrumentId id) {
        auto it = by_id_.find(id);
        if (it == by_id_.end()) return false;

        by_symbol_.erase(it->second->symbol);
        for (const auto& identifier : it->second->identifiers) {
            by_identifier_.erase({identifier.type, identifier.value});
        }
        by_id_.erase(it);
        return true;
    }

    /// Subscribe to updates
    void subscribe(UpdateCallback callback) { callbacks_.push_back(std::move(callback)); }

    /// Count instruments
    size_t size() const { return by_id_.size(); }

    /// Check if empty
    bool empty() const { return by_id_.empty(); }

    /// Clear all instruments
    void clear() {
        by_id_.clear();
        by_symbol_.clear();
        by_identifier_.clear();
    }

private:
    struct IdentifierKey {
        IdentifierType type;
        std::string value;

        bool operator==(const IdentifierKey& other) const {
            return type == other.type && value == other.value;
        }
    };

    struct IdentifierKeyHash {
        size_t operator()(const IdentifierKey& k) const {
            return std::hash<int>()(static_cast<int>(k.type)) ^
                   (std::hash<std::string>()(k.value) << 1);
        }
    };

    std::unordered_map<InstrumentId, InstrumentPtr> by_id_;
    std::unordered_map<std::string, InstrumentPtr> by_symbol_;
    std::unordered_map<IdentifierKey, InstrumentPtr, IdentifierKeyHash> by_identifier_;
    std::vector<UpdateCallback> callbacks_;
};

//=============================================================================
// Instrument Builder
//=============================================================================

/// Fluent builder for instruments
class InstrumentBuilder {
public:
    InstrumentBuilder& id(InstrumentId id) {
        inst_.id = id;
        return *this;
    }
    InstrumentBuilder& symbol(const std::string& s) {
        inst_.symbol = s;
        return *this;
    }
    InstrumentBuilder& name(const std::string& n) {
        inst_.name = n;
        return *this;
    }
    InstrumentBuilder& description(const std::string& d) {
        inst_.description = d;
        return *this;
    }

    InstrumentBuilder& asset_class(AssetClass ac) {
        inst_.asset_class = ac;
        return *this;
    }
    InstrumentBuilder& type(InstrumentType t) {
        inst_.type = t;
        return *this;
    }
    InstrumentBuilder& sector(const std::string& s) {
        inst_.sector = s;
        return *this;
    }
    InstrumentBuilder& industry(const std::string& i) {
        inst_.industry = i;
        return *this;
    }
    InstrumentBuilder& country(const std::string& c) {
        inst_.country = c;
        return *this;
    }

    InstrumentBuilder& currency(Currency c) {
        inst_.currency = c;
        return *this;
    }
    InstrumentBuilder& exchange(const Exchange& e) {
        inst_.primary_exchange = e;
        return *this;
    }

    InstrumentBuilder& tick_size(double t) {
        inst_.tick_size = t;
        return *this;
    }
    InstrumentBuilder& lot_size(double l) {
        inst_.lot_size = l;
        return *this;
    }
    InstrumentBuilder& multiplier(double m) {
        inst_.contract_multiplier = m;
        return *this;
    }
    InstrumentBuilder& price_precision(int p) {
        inst_.price_precision = p;
        return *this;
    }

    InstrumentBuilder& underlying(InstrumentId u) {
        inst_.underlying_id = u;
        return *this;
    }
    InstrumentBuilder& option_type(OptionStyle o) {
        inst_.option_type = o;
        return *this;
    }
    InstrumentBuilder& exercise(ExerciseStyle e) {
        inst_.exercise_style = e;
        return *this;
    }
    InstrumentBuilder& strike(double s) {
        inst_.strike_price = s;
        return *this;
    }
    InstrumentBuilder& expiry(std::chrono::system_clock::time_point e) {
        inst_.expiry = e;
        return *this;
    }
    InstrumentBuilder& settlement(SettlementType s) {
        inst_.settlement = s;
        return *this;
    }

    InstrumentBuilder& tradeable(bool t) {
        inst_.is_tradeable = t;
        return *this;
    }
    InstrumentBuilder& shortable(bool s) {
        inst_.is_shortable = s;
        return *this;
    }
    InstrumentBuilder& marginable(bool m) {
        inst_.is_marginable = m;
        return *this;
    }

    InstrumentBuilder& add_id(IdentifierType type, const std::string& value) {
        inst_.add_identifier(type, value);
        return *this;
    }

    Instrument build() {
        inst_.created_at = std::chrono::system_clock::now();
        inst_.updated_at = inst_.created_at;
        return inst_;
    }

private:
    Instrument inst_;
};

} // namespace trading::reference

#endif // TRADING_REFERENCE_INSTRUMENT_HPP
