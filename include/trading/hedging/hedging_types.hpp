#pragma once

/**
 * @file hedging_types.hpp
 * @brief Core types for the hedging engine
 * 
 * Defines the fundamental data structures for hedging:
 * - HedgeTarget: Desired exposure levels
 * - HedgeState: Current exposure and hedge orders
 * - HedgeDecision: What hedging action to take
 */

#ifndef TRADING_HEDGING_TYPES_HPP
#define TRADING_HEDGING_TYPES_HPP

#include "../types.hpp"
#include "../pricing/greeks.hpp"

namespace trading::hedging {

//=============================================================================
// Hedge Mode
//=============================================================================

/**
 * @brief Type of hedging to perform
 */
enum class HedgeMode : uint8_t {
    NONE = 0,        ///< No hedging
    DELTA_ONLY = 1,  ///< Hedge delta exposure only
    DELTA_GAMMA = 2, ///< Hedge delta and gamma
    FULL_GREEKS = 3, ///< Hedge all Greeks (delta, gamma, vega)
    POSITION = 4,    ///< Simple position-based hedging (for linear products)
};

/**
 * @brief Urgency of hedge
 */
enum class HedgeUrgency : uint8_t {
    LOW = 0,      ///< Can wait, use passive orders
    MEDIUM = 1,   ///< Should hedge soon, use mid-market
    HIGH = 2,     ///< Hedge immediately, cross spread if needed
    CRITICAL = 3, ///< Emergency hedge, take any liquidity
};

//=============================================================================
// Exposure / Risk Metrics
//=============================================================================

/**
 * @brief Current exposure metrics for hedging decisions
 */
struct Exposure {
    // Position
    SignedQuantity net_position = 0; ///< Net position in shares/contracts
    double notional = 0.0;           ///< Notional value

    // Greeks (for options)
    double delta = 0.0; ///< Delta exposure (share-equivalent)
    double gamma = 0.0; ///< Gamma exposure
    double vega = 0.0;  ///< Vega exposure (per 1% vol)
    double theta = 0.0; ///< Theta (daily decay)

    // P&L sensitivity
    double dollar_delta = 0.0; ///< P&L per $1 move in underlying
    double dollar_gamma = 0.0; ///< Change in dollar_delta per $1 move

    // Reference prices
    Price underlying_price;
    Timestamp computed_at;

    /**
     * @brief Calculate dollar delta from delta and price
     */
    void compute_dollar_greeks(double multiplier = 1.0) {
        double price = underlying_price.to_double();
        dollar_delta = delta * price * multiplier;
        dollar_gamma = gamma * price * price * multiplier / 100.0;
    }

    /**
     * @brief Combine exposures
     */
    Exposure& operator+=(const Exposure& other) {
        net_position += other.net_position;
        notional += other.notional;
        delta += other.delta;
        gamma += other.gamma;
        vega += other.vega;
        theta += other.theta;
        dollar_delta += other.dollar_delta;
        dollar_gamma += other.dollar_gamma;
        return *this;
    }

    Exposure operator+(const Exposure& other) const {
        Exposure result = *this;
        result += other;
        return result;
    }

    /**
     * @brief Negate exposure (for short positions)
     */
    Exposure operator-() const {
        Exposure result;
        result.net_position = -net_position;
        result.notional = -notional;
        result.delta = -delta;
        result.gamma = -gamma;
        result.vega = -vega;
        result.theta = -theta;
        result.dollar_delta = -dollar_delta;
        result.dollar_gamma = -dollar_gamma;
        result.underlying_price = underlying_price;
        return result;
    }
};

//=============================================================================
// Hedge Target / Limits
//=============================================================================

/**
 * @brief Target exposure levels and limits
 */
struct HedgeTarget {
    // Target exposures (usually 0 for market-neutral)
    double target_delta = 0.0;
    double target_gamma = 0.0;
    double target_vega = 0.0;

    // Tolerances (don't hedge if within these bands)
    double delta_tolerance = 100.0; ///< Delta units
    double gamma_tolerance = 10.0;  ///< Gamma units
    double vega_tolerance = 50.0;   ///< Vega units

    // Hard limits (force immediate hedge if exceeded)
    double max_delta = 1000.0;
    double max_gamma = 100.0;
    double max_vega = 500.0;

    // Dollar limits
    double max_dollar_delta = 100000.0; ///< Max P&L exposure per $1 move
    double max_notional = 10000000.0;   ///< Max notional exposure

    /**
     * @brief Check if delta is within tolerance
     */
    bool delta_in_tolerance(double delta) const {
        return std::abs(delta - target_delta) <= delta_tolerance;
    }

    /**
     * @brief Check if delta exceeds hard limit
     */
    bool delta_exceeds_limit(double delta) const { return std::abs(delta) > max_delta; }

    /**
     * @brief Check if any limit is exceeded
     */
    bool any_limit_exceeded(const Exposure& exp) const {
        return std::abs(exp.delta) > max_delta || std::abs(exp.gamma) > max_gamma ||
               std::abs(exp.vega) > max_vega || std::abs(exp.dollar_delta) > max_dollar_delta;
    }
};

//=============================================================================
// Hedge Instrument
//=============================================================================

/**
 * @brief Configuration for an instrument used for hedging
 */
struct HedgeInstrument {
    InstrumentId id;
    std::string symbol;

    // What this instrument hedges
    bool hedges_delta = false;
    bool hedges_gamma = false;
    bool hedges_vega = false;

    // Greeks per unit
    double delta_per_unit = 1.0; ///< Delta per share/contract
    double gamma_per_unit = 0.0;
    double vega_per_unit = 0.0;

    // Trading constraints
    Quantity min_size = 1;
    Quantity max_size = 10000;
    Quantity round_lot = 1; ///< Round to this size
    Price tick_size = Price(1);

    // Cost estimates
    double spread_cost_bps = 1.0; ///< Estimated spread cost
    double commission_per_unit = 0.0;

    // Priority (lower = prefer)
    int priority = 0;

    /**
     * @brief Calculate units needed to hedge given delta
     */
    SignedQuantity units_for_delta(double delta_to_hedge) const {
        if (std::abs(delta_per_unit) < 1e-9) return 0;
        double raw = -delta_to_hedge / delta_per_unit;
        // Round to lot size
        SignedQuantity rounded =
            static_cast<SignedQuantity>(std::round(raw / round_lot) * round_lot);
        // Clamp to limits
        if (rounded > 0) {
            rounded = std::min(rounded, static_cast<SignedQuantity>(max_size));
        } else {
            rounded = std::max(rounded, -static_cast<SignedQuantity>(max_size));
        }
        return rounded;
    }
};

//=============================================================================
// Hedge Order
//=============================================================================

/**
 * @brief A hedge order to be executed
 */
struct HedgeOrder {
    InstrumentId instrument;
    Side side;
    Quantity quantity;
    Price price; ///< Limit price (0 for market)

    HedgeUrgency urgency = HedgeUrgency::MEDIUM;
    std::string reason;

    // Tracking
    OrderId order_id;
    Timestamp created_at;

    bool is_valid() const { return instrument.is_valid() && quantity > 0; }

    /**
     * @brief Calculate expected delta impact
     */
    double delta_impact(double delta_per_unit) const {
        double sign = (side == Side::BUY) ? 1.0 : -1.0;
        return sign * quantity * delta_per_unit;
    }
};

//=============================================================================
// Hedge State
//=============================================================================

/**
 * @brief Current state of hedging for an underlying
 */
struct HedgeState {
    InstrumentId underlying;

    // Current exposure
    Exposure current_exposure;

    // Target
    HedgeTarget target;

    // Mode
    HedgeMode mode = HedgeMode::DELTA_ONLY;

    // Pending hedge orders
    std::vector<HedgeOrder> pending_orders;

    // Statistics
    uint64_t hedges_executed = 0;
    uint64_t hedges_skipped = 0;
    double total_hedge_quantity = 0.0;
    double total_hedge_cost = 0.0;

    // Timing
    Timestamp last_hedge_time;
    Timestamp last_exposure_update;

    // Flags
    bool hedging_enabled = true;
    bool is_hedged = false; ///< Currently within tolerance

    /**
     * @brief Check if we need to hedge
     */
    bool needs_hedge() const {
        if (!hedging_enabled) return false;

        switch (mode) {
        case HedgeMode::NONE:
            return false;

        case HedgeMode::DELTA_ONLY:
        case HedgeMode::POSITION:
            return !target.delta_in_tolerance(current_exposure.delta);

        case HedgeMode::DELTA_GAMMA:
            return !target.delta_in_tolerance(current_exposure.delta) ||
                   std::abs(current_exposure.gamma - target.target_gamma) > target.gamma_tolerance;

        case HedgeMode::FULL_GREEKS:
            return !target.delta_in_tolerance(current_exposure.delta) ||
                   std::abs(current_exposure.gamma - target.target_gamma) >
                       target.gamma_tolerance ||
                   std::abs(current_exposure.vega - target.target_vega) > target.vega_tolerance;
        }
        return false;
    }

    /**
     * @brief Determine urgency based on exposure vs limits
     */
    HedgeUrgency get_urgency() const {
        if (target.any_limit_exceeded(current_exposure)) {
            return HedgeUrgency::CRITICAL;
        }

        double delta_ratio = std::abs(current_exposure.delta) / target.max_delta;

        if (delta_ratio > 0.9) return HedgeUrgency::HIGH;
        if (delta_ratio > 0.7) return HedgeUrgency::MEDIUM;
        return HedgeUrgency::LOW;
    }
};

//=============================================================================
// Hedge Decision
//=============================================================================

/**
 * @brief Result of hedge calculation
 */
struct HedgeDecision {
    bool should_hedge = false;
    HedgeUrgency urgency = HedgeUrgency::LOW;
    std::vector<HedgeOrder> orders;
    std::string reason;

    // Expected impact
    double expected_delta_change = 0.0;
    double expected_cost = 0.0;

    static HedgeDecision none(const std::string& reason = "") {
        HedgeDecision d;
        d.should_hedge = false;
        d.reason = reason;
        return d;
    }

    static HedgeDecision hedge(std::vector<HedgeOrder> orders, HedgeUrgency urgency,
                               const std::string& reason = "") {
        HedgeDecision d;
        d.should_hedge = true;
        d.orders = std::move(orders);
        d.urgency = urgency;
        d.reason = reason;
        return d;
    }
};

//=============================================================================
// Hedging Statistics
//=============================================================================

struct HedgingStats {
    std::atomic<uint64_t> exposure_updates{0};
    std::atomic<uint64_t> hedge_checks{0};
    std::atomic<uint64_t> hedges_triggered{0};
    std::atomic<uint64_t> hedges_executed{0};
    std::atomic<uint64_t> hedges_skipped{0};

    std::atomic<int64_t> total_latency_ns{0};
    std::atomic<uint64_t> latency_samples{0};

    void record_latency(int64_t ns) {
        total_latency_ns.fetch_add(ns, std::memory_order_relaxed);
        latency_samples.fetch_add(1, std::memory_order_relaxed);
    }

    double average_latency_us() const {
        uint64_t samples = latency_samples.load();
        if (samples == 0) return 0.0;
        return static_cast<double>(total_latency_ns.load()) / samples / 1000.0;
    }

    void reset() {
        exposure_updates = hedge_checks = hedges_triggered = 0;
        hedges_executed = hedges_skipped = 0;
        total_latency_ns = latency_samples = 0;
    }
};

} // namespace trading::hedging

#endif // TRADING_HEDGING_TYPES_HPP
