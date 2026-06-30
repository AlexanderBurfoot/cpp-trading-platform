#pragma once
/**
 * @file contract_spec.hpp
 * @brief Contract specifications for tradeable instruments
 * 
 * Defines the trading rules and specifications for instruments:
 * - Tick sizes and price increments
 * - Lot sizes and quantity rules
 * - Trading limits and constraints
 * - Margin requirements
 * - Expiry and settlement rules
 */

#ifndef TRADING_REFERENCE_CONTRACT_SPEC_HPP
#define TRADING_REFERENCE_CONTRACT_SPEC_HPP

#include "instrument.hpp"
#include <string>
#include <vector>
#include <chrono>
#include <cmath>
#include <optional>
#include <unordered_map>

namespace trading::reference {

//=============================================================================
// Tick Size Rules
//=============================================================================

/// Price-dependent tick size rule
struct TickRule {
    double price_from = 0.0; // Lower bound (inclusive)
    double price_to = 1e18;  // Upper bound (exclusive)
    double tick_size = 0.01; // Tick size in this range

    bool applies(double price) const { return price >= price_from && price < price_to; }
};

/// Tick size schedule (price-dependent ticks)
class TickSchedule {
public:
    TickSchedule() = default;

    explicit TickSchedule(double uniform_tick) { rules_.push_back({0.0, 1e18, uniform_tick}); }

    /// Add a tick rule
    void add_rule(double from, double to, double tick) { rules_.push_back({from, to, tick}); }

    /// Get tick size for a given price
    double get_tick_size(double price) const {
        for (const auto& rule : rules_) {
            if (rule.applies(price)) {
                return rule.tick_size;
            }
        }
        return 0.01; // Default
    }

    /// Round price to valid tick
    double round_to_tick(double price) const {
        double tick = get_tick_size(price);
        return std::round(price / tick) * tick;
    }

    /// Round price down to valid tick
    double floor_to_tick(double price) const {
        double tick = get_tick_size(price);
        return std::floor(price / tick) * tick;
    }

    /// Round price up to valid tick
    double ceil_to_tick(double price) const {
        double tick = get_tick_size(price);
        return std::ceil(price / tick) * tick;
    }

    /// Check if price is on valid tick
    bool is_valid_price(double price) const {
        double tick = get_tick_size(price);
        double rounded = std::round(price / tick) * tick;
        return std::abs(price - rounded) < tick * 1e-9;
    }

    const std::vector<TickRule>& rules() const { return rules_; }

private:
    std::vector<TickRule> rules_;
};

//=============================================================================
// Lot Size Rules
//=============================================================================

/// Quantity rules
struct LotSizeRule {
    double lot_size = 1.0;        // Standard lot
    double min_quantity = 1.0;    // Minimum order size
    double max_quantity = 1e9;    // Maximum order size
    bool round_lots_only = false; // Only allow round lots

    /// Round quantity to valid lot
    double round_to_lot(double qty) const { return std::round(qty / lot_size) * lot_size; }

    /// Check if quantity is valid
    bool is_valid_quantity(double qty) const {
        if (qty < min_quantity || qty > max_quantity) return false;
        if (round_lots_only) {
            double rounded = round_to_lot(qty);
            return std::abs(qty - rounded) < lot_size * 1e-9;
        }
        return true;
    }

    /// Get minimum increment
    double get_increment() const { return round_lots_only ? lot_size : 1.0; }
};

//=============================================================================
// Trading Limits
//=============================================================================

/// Price limits (circuit breakers)
struct PriceLimits {
    bool enabled = false;
    double upper_limit = 0.0;     // Upper price limit
    double lower_limit = 0.0;     // Lower price limit
    double reference_price = 0.0; // Reference for limits
    double upper_pct = 0.0;       // Upper limit as % of reference
    double lower_pct = 0.0;       // Lower limit as % of reference

    void set_percentage_limits(double ref, double up_pct, double down_pct) {
        reference_price = ref;
        upper_pct = up_pct;
        lower_pct = down_pct;
        upper_limit = ref * (1.0 + up_pct);
        lower_limit = ref * (1.0 - down_pct);
        enabled = true;
    }

    bool is_within_limits(double price) const {
        if (!enabled) return true;
        return price >= lower_limit && price <= upper_limit;
    }
};

/// Position limits
struct PositionLimits {
    double max_long = 1e12;     // Max long position (shares/contracts)
    double max_short = 1e12;    // Max short position
    double max_notional = 1e15; // Max notional value
    bool hard_limit = true;     // Hard or soft limit

    bool check_long(double position, double price = 0) const {
        if (position > max_long) return false;
        if (price > 0 && position * price > max_notional) return false;
        return true;
    }

    bool check_short(double position) const { return std::abs(position) <= max_short; }
};

/// Order limits
struct OrderLimits {
    double max_order_quantity = 1e9;
    double max_order_value = 1e12;
    double max_orders_per_second = 100;
    double max_daily_orders = 100000;
    int max_open_orders = 10000;

    bool check_quantity(double qty) const { return qty <= max_order_quantity; }

    bool check_value(double qty, double price) const { return qty * price <= max_order_value; }
};

//=============================================================================
// Margin Requirements
//=============================================================================

/// Margin type
enum class MarginType : uint8_t {
    NONE = 0,
    REG_T = 1,     // Regulation T (US equities)
    PORTFOLIO = 2, // Portfolio margin
    SPAN = 3,      // SPAN (futures/options)
    FIXED = 4,     // Fixed percentage
};

/// Margin requirements
struct MarginRequirement {
    MarginType type = MarginType::NONE;
    double initial_margin = 0.0;     // Initial margin %
    double maintenance_margin = 0.0; // Maintenance margin %
    double day_trade_margin = 0.0;   // Day trade margin %
    double short_margin = 0.0;       // Additional short margin
    bool marginable = true;

    /// Calculate initial margin for position
    double calc_initial(double notional) const { return notional * initial_margin; }

    /// Calculate maintenance margin
    double calc_maintenance(double notional) const { return notional * maintenance_margin; }

    /// Standard Reg T margin
    static MarginRequirement reg_t() {
        MarginRequirement m;
        m.type = MarginType::REG_T;
        m.initial_margin = 0.50;
        m.maintenance_margin = 0.25;
        m.day_trade_margin = 0.25;
        m.short_margin = 0.50;
        return m;
    }

    /// Futures margin
    static MarginRequirement futures(double initial, double maint) {
        MarginRequirement m;
        m.type = MarginType::SPAN;
        m.initial_margin = initial;
        m.maintenance_margin = maint;
        return m;
    }
};

//=============================================================================
// Settlement & Delivery
//=============================================================================

/// Settlement cycle
enum class SettlementCycle : uint8_t {
    UNKNOWN = 0,
    T0 = 1,     // Same day
    T1 = 2,     // T+1
    T2 = 3,     // T+2 (US equities)
    T3 = 4,     // T+3
    EXPIRY = 5, // At expiry (derivatives)
};

/// Delivery specification
struct DeliverySpec {
    SettlementType type = SettlementType::CASH;
    SettlementCycle cycle = SettlementCycle::T2;
    std::string delivery_location;
    std::string delivery_grade; // For commodities
    double delivery_multiplier = 1.0;
};

//=============================================================================
// Expiry Specification
//=============================================================================

/// Expiry type
enum class ExpiryType : uint8_t {
    NONE = 0,
    STANDARD = 1,  // Standard monthly
    WEEKLY = 2,    // Weekly options
    QUARTERLY = 3, // Quarterly futures
    SERIAL = 4,    // Serial months
    FLEX = 5,      // Flexible expiry
};

/// Expiry specification
struct ExpirySpec {
    ExpiryType type = ExpiryType::NONE;
    std::chrono::system_clock::time_point expiry_date;
    std::chrono::system_clock::time_point last_trade_date;
    std::chrono::system_clock::time_point first_notice_date; // For futures
    std::chrono::system_clock::time_point settlement_date;
    int expiry_hour = 16; // Hour of expiry (exchange local)
    int expiry_minute = 0;

    bool is_expired(std::chrono::system_clock::time_point now) const { return now >= expiry_date; }

    double days_to_expiry(std::chrono::system_clock::time_point now) const {
        if (is_expired(now)) return 0.0;
        auto duration = expiry_date - now;
        return std::chrono::duration<double, std::ratio<86400>>(duration).count();
    }

    double years_to_expiry(std::chrono::system_clock::time_point now) const {
        return days_to_expiry(now) / 365.25;
    }
};

//=============================================================================
// Complete Contract Specification
//=============================================================================

/// Full contract specification
struct ContractSpec {
    InstrumentId instrument_id = INVALID_INSTRUMENT_ID;
    std::string symbol;

    // Pricing
    TickSchedule tick_schedule;
    int price_precision = 2;
    double point_value = 1.0; // Dollar value per point
    double contract_multiplier = 1.0;

    // Quantity
    LotSizeRule lot_rule;

    // Limits
    PriceLimits price_limits;
    PositionLimits position_limits;
    OrderLimits order_limits;

    // Margin
    MarginRequirement margin;

    // Settlement
    DeliverySpec delivery;

    // Expiry (for derivatives)
    ExpirySpec expiry;

    // Trading hours (simplified - see calendar.hpp for full)
    int regular_open_hour = 9;
    int regular_open_minute = 30;
    int regular_close_hour = 16;
    int regular_close_minute = 0;

    /// Calculate notional value
    double notional_value(double price, double quantity) const {
        return price * quantity * contract_multiplier;
    }

    /// Validate price
    bool is_valid_price(double price) const {
        if (!tick_schedule.is_valid_price(price)) return false;
        if (!price_limits.is_within_limits(price)) return false;
        return price > 0;
    }

    /// Validate quantity
    bool is_valid_quantity(double qty) const {
        if (!lot_rule.is_valid_quantity(qty)) return false;
        if (!order_limits.check_quantity(qty)) return false;
        return true;
    }

    /// Validate order
    bool is_valid_order(double price, double qty) const {
        return is_valid_price(price) && is_valid_quantity(qty) &&
               order_limits.check_value(qty, price);
    }
};

//=============================================================================
// Contract Specification Repository
//=============================================================================

class ContractSpecRepository {
public:
    /// Add or update spec
    void upsert(const ContractSpec& spec) {
        specs_[spec.instrument_id] = spec;
        by_symbol_[spec.symbol] = spec.instrument_id;
    }

    /// Get by instrument ID
    std::optional<ContractSpec> get(InstrumentId id) const {
        auto it = specs_.find(id);
        if (it != specs_.end()) return it->second;
        return std::nullopt;
    }

    /// Get by symbol
    std::optional<ContractSpec> get_by_symbol(const std::string& symbol) const {
        auto it = by_symbol_.find(symbol);
        if (it == by_symbol_.end()) return std::nullopt;
        return get(it->second);
    }

    /// Remove spec
    bool remove(InstrumentId id) {
        auto it = specs_.find(id);
        if (it == specs_.end()) return false;
        by_symbol_.erase(it->second.symbol);
        specs_.erase(it);
        return true;
    }

    size_t size() const { return specs_.size(); }
    void clear() {
        specs_.clear();
        by_symbol_.clear();
    }

private:
    std::unordered_map<InstrumentId, ContractSpec> specs_;
    std::unordered_map<std::string, InstrumentId> by_symbol_;
};

//=============================================================================
// Standard Contract Templates
//=============================================================================

namespace templates {

/// US Equity standard spec
inline ContractSpec us_equity(InstrumentId id, const std::string& symbol) {
    ContractSpec spec;
    spec.instrument_id = id;
    spec.symbol = symbol;
    spec.tick_schedule = TickSchedule(0.01);
    spec.price_precision = 2;
    spec.lot_rule = {1.0, 1.0, 1e9, false};
    spec.margin = MarginRequirement::reg_t();
    spec.delivery.cycle = SettlementCycle::T2;
    spec.regular_open_hour = 9;
    spec.regular_open_minute = 30;
    spec.regular_close_hour = 16;
    return spec;
}

/// E-mini S&P 500 futures spec
inline ContractSpec es_future(InstrumentId id, const std::string& symbol) {
    ContractSpec spec;
    spec.instrument_id = id;
    spec.symbol = symbol;
    spec.tick_schedule = TickSchedule(0.25);
    spec.price_precision = 2;
    spec.point_value = 50.0;
    spec.contract_multiplier = 50.0;
    spec.lot_rule = {1.0, 1.0, 5000, true};
    spec.margin = MarginRequirement::futures(0.05, 0.04);
    spec.delivery.type = SettlementType::CASH;
    return spec;
}

/// SPY options spec
inline ContractSpec equity_option(InstrumentId id, const std::string& symbol) {
    ContractSpec spec;
    spec.instrument_id = id;
    spec.symbol = symbol;
    spec.tick_schedule = TickSchedule(0.01);
    spec.price_precision = 2;
    spec.contract_multiplier = 100.0;
    spec.lot_rule = {1.0, 1.0, 10000, true};
    spec.margin = MarginRequirement::reg_t();
    spec.delivery.type = SettlementType::PHYSICAL;
    return spec;
}

} // namespace templates

} // namespace trading::reference

#endif // TRADING_REFERENCE_CONTRACT_SPEC_HPP
