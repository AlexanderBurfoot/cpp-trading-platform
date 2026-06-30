#pragma once

/**
 * @file routing_types.hpp
 * @brief Core types for the Smart Order Router
 * 
 * Defines structures for:
 * - Venue: Trading venue/exchange configuration
 * - VenueState: Real-time venue status and book
 * - RoutingDecision: Where and how to route an order
 * - RoutingStrategy: Logic for venue selection
 */

#ifndef TRADING_ROUTING_TYPES_HPP
#define TRADING_ROUTING_TYPES_HPP

#include "../types.hpp"
#include <string>
#include <vector>
#include <unordered_map>
#include <cmath>

namespace trading::routing {

//=============================================================================
// Venue Identifier
//=============================================================================

/**
 * @brief Unique identifier for a trading venue in routing
 * 
 * Note: This is distinct from trading::RoutingVenueId which is an enum.
 * This struct-based ID allows for dynamic venue registration.
 */
struct RoutingVenueId {
    uint16_t value = 0;

    constexpr RoutingVenueId() = default;
    constexpr explicit RoutingVenueId(uint16_t v) : value(v) {}

    constexpr bool is_valid() const { return value != 0; }
    constexpr bool operator==(const RoutingVenueId& other) const { return value == other.value; }
    constexpr bool operator!=(const RoutingVenueId& other) const { return value != other.value; }
    constexpr bool operator<(const RoutingVenueId& other) const { return value < other.value; }
};

} // namespace trading::routing

// Hash for RoutingVenueId
template<> struct std::hash<trading::routing::RoutingVenueId> {
    size_t operator()(const trading::routing::RoutingVenueId& id) const {
        return std::hash<uint16_t>()(id.value);
    }
};

namespace trading::routing {

//=============================================================================
// Venue Type
//=============================================================================

/**
 * @brief Type of trading venue
 */
enum class VenueType : uint8_t {
    EXCHANGE = 0,     ///< Lit exchange (NYSE, NASDAQ, etc.)
    ATS = 1,          ///< Alternative Trading System / Dark pool
    ECN = 2,          ///< Electronic Communication Network
    MARKET_MAKER = 3, ///< Internalizer / Market maker
    SDP = 4,          ///< Single Dealer Platform
};

/**
 * @brief Venue features/capabilities
 */
struct VenueFeatures {
    bool supports_limit = true;
    bool supports_market = true;
    bool supports_ioc = true;
    bool supports_fok = false;
    bool supports_hidden = false;
    bool supports_peg = false;
    bool supports_midpoint = false;
    bool is_dark = false;               ///< Dark pool (no pre-trade transparency)
    bool has_price_improvement = false; ///< Can get better than NBBO
    bool is_inverted = false;           ///< Pays rebate to take liquidity
};

//=============================================================================
// Venue Fee Structure
//=============================================================================

/**
 * @brief Fee structure for a venue (per share for equities)
 */
struct VenueFees {
    double take_fee = 0.0030;    ///< Fee for taking liquidity ($/share)
    double make_rebate = 0.0020; ///< Rebate for providing liquidity ($/share)
    double routing_fee = 0.0000; ///< Additional routing fee

    // For different order types
    double hidden_fee = 0.0030;   ///< Fee for hidden orders
    double midpoint_fee = 0.0005; ///< Fee for midpoint orders

    /**
     * @brief Calculate total cost for taking liquidity
     */
    double take_cost(Quantity qty) const { return (take_fee + routing_fee) * qty; }

    /**
     * @brief Calculate total rebate for providing liquidity
     */
    double make_rebate_total(Quantity qty) const { return make_rebate * qty; }

    /**
     * @brief Net cost per share (positive = cost, negative = rebate)
     */
    double net_cost_per_share(bool taking) const {
        if (taking) {
            return take_fee + routing_fee;
        } else {
            return -make_rebate + routing_fee;
        }
    }
};

//=============================================================================
// Venue Configuration
//=============================================================================

/**
 * @brief Static configuration for a trading venue
 */
struct VenueConfig {
    RoutingVenueId id;
    std::string name; ///< Human-readable name
    std::string mic;  ///< Market Identifier Code
    VenueType type = VenueType::EXCHANGE;
    VenueFeatures features;
    VenueFees fees;

    // Performance characteristics
    double avg_latency_us = 100.0;      ///< Average round-trip latency
    double fill_rate = 0.80;            ///< Historical fill rate for IOC orders
    double price_improvement_bps = 0.0; ///< Average price improvement

    // Trading limits
    Quantity min_order_size = 1;
    Quantity max_order_size = 1000000;

    // Priority for routing (lower = prefer)
    int priority = 100;

    // Status
    bool is_enabled = true;
};

//=============================================================================
// Venue State (Real-time)
//=============================================================================

/**
 * @brief Real-time state of a venue
 */
struct VenueState {
    RoutingVenueId venue;
    InstrumentId instrument;

    // Best prices at this venue
    Price bid_price;
    Quantity bid_size;
    Price ask_price;
    Quantity ask_size;

    // Full book (top N levels)
    static constexpr size_t MAX_LEVELS = 5;
    std::array<BookLevel, MAX_LEVELS> bids;
    std::array<BookLevel, MAX_LEVELS> asks;
    uint8_t bid_levels = 0;
    uint8_t ask_levels = 0;

    // Venue status
    bool is_connected = false;
    bool is_trading = false; ///< Accepting orders
    bool is_halted = false;  ///< Trading halted

    // Performance metrics (recent)
    double recent_fill_rate = 0.0;
    double recent_latency_us = 0.0;
    uint64_t orders_sent = 0;
    uint64_t orders_filled = 0;

    Timestamp last_update;

    /**
     * @brief Check if venue has valid quotes
     */
    bool has_quotes() const {
        return is_trading && !is_halted && bid_price.is_valid() && ask_price.is_valid();
    }

    /**
     * @brief Get available liquidity at a price
     */
    Quantity liquidity_at_price(Side side, Price price) const {
        Quantity total = 0;

        if (side == Side::BUY) {
            // We're buying - look at asks
            for (size_t i = 0; i < ask_levels; ++i) {
                if (asks[i].price <= price) {
                    total += asks[i].quantity;
                }
            }
        } else {
            // We're selling - look at bids
            for (size_t i = 0; i < bid_levels; ++i) {
                if (bids[i].price >= price) {
                    total += bids[i].quantity;
                }
            }
        }

        return total;
    }

    /**
     * @brief Get spread at this venue
     */
    Price spread() const {
        if (!bid_price.is_valid() || !ask_price.is_valid()) return Price{};
        return ask_price - bid_price;
    }

    /**
     * @brief Get midpoint
     */
    Price midpoint() const {
        if (!bid_price.is_valid() || !ask_price.is_valid()) return Price{};
        return Price((bid_price.ticks() + ask_price.ticks()) / 2);
    }
};

//=============================================================================
// NBBO (National Best Bid/Offer)
//=============================================================================

/**
 * @brief Consolidated best bid and offer across all venues
 */
struct NBBO {
    Price bid_price;
    Quantity bid_size;
    RoutingVenueId bid_venue; ///< Venue with best bid

    Price ask_price;
    Quantity ask_size;
    RoutingVenueId ask_venue; ///< Venue with best ask

    Timestamp timestamp;

    bool is_valid() const {
        return bid_price.is_valid() && ask_price.is_valid() && bid_price < ask_price;
    }

    Price spread() const {
        if (!is_valid()) return Price{};
        return ask_price - bid_price;
    }

    Price midpoint() const {
        if (!is_valid()) return Price{};
        return Price((bid_price.ticks() + ask_price.ticks()) / 2);
    }
};

//=============================================================================
// Routing Strategy
//=============================================================================

/**
 * @brief Strategy for routing orders
 */
enum class RoutingStrategy : uint8_t {
    BEST_PRICE = 0,     ///< Route to venue with best price
    BEST_LIQUIDITY = 1, ///< Route to venue with most liquidity
    LOWEST_COST = 2,    ///< Minimize total cost (price + fees)
    LOWEST_LATENCY = 3, ///< Route to fastest venue
    SPLIT_PRO_RATA = 4, ///< Split across venues proportionally
    SPRAY = 5,          ///< Send to all venues simultaneously
    DARK_FIRST = 6,     ///< Try dark pools first, then lit
    INTERNALIZE = 7,    ///< Try to internalize first
};

//=============================================================================
// Route (Single Venue Allocation)
//=============================================================================

/**
 * @brief Single route to a venue
 */
struct Route {
    RoutingVenueId venue;
    Quantity quantity;
    Price price; ///< Limit price to use
    OrderType order_type = OrderType::LIMIT;
    TimeInForce tif = TimeInForce::DAY;

    // Expected outcomes
    double expected_fill_rate = 0.0;
    double expected_cost = 0.0; ///< Fees/rebates
    double expected_latency_us = 0.0;

    // Priority (for sequencing)
    int sequence = 0; ///< Order to send (0 = first)

    bool is_valid() const { return venue.is_valid() && quantity > 0; }

    /**
     * @brief Calculate effective price including fees
     */
    double effective_price(const VenueFees& fees, Side side) const {
        double base = price.to_double();
        double fee_per_share = fees.net_cost_per_share(true); // Assume taking

        if (side == Side::BUY) {
            return base + fee_per_share; // Higher effective price
        } else {
            return base - fee_per_share; // Lower effective price
        }
    }
};

//=============================================================================
// Routing Decision
//=============================================================================

/**
 * @brief Complete routing decision for an order
 */
struct RoutingDecision {
    bool should_route = false;
    std::vector<Route> routes;
    RoutingStrategy strategy_used;
    std::string reason;

    // Aggregate expected outcomes
    Quantity total_quantity = 0;
    double expected_fill_rate = 0.0;
    double expected_total_cost = 0.0;
    double expected_avg_price = 0.0;

    Timestamp decided_at;

    static RoutingDecision reject(const std::string& reason) {
        RoutingDecision d;
        d.should_route = false;
        d.reason = reason;
        d.decided_at = now();
        return d;
    }

    /**
     * @brief Calculate aggregate metrics from routes
     */
    void compute_aggregates() {
        total_quantity = 0;
        expected_fill_rate = 0.0;
        expected_total_cost = 0.0;
        double price_x_qty = 0.0;

        for (const auto& route : routes) {
            total_quantity += route.quantity;
            expected_fill_rate += route.expected_fill_rate * route.quantity;
            expected_total_cost += route.expected_cost;
            price_x_qty += route.price.to_double() * route.quantity;
        }

        if (total_quantity > 0) {
            expected_fill_rate /= total_quantity;
            expected_avg_price = price_x_qty / total_quantity;
        }
    }
};

//=============================================================================
// Routing Request
//=============================================================================

/**
 * @brief Request for routing decision
 */
struct RoutingRequest {
    InstrumentId instrument;
    Side side;
    Quantity quantity;
    Price limit_price; ///< Max buy / Min sell (0 = market)

    RoutingStrategy preferred_strategy = RoutingStrategy::BEST_PRICE;
    TimeInForce tif = TimeInForce::DAY;

    // Constraints
    bool allow_dark = true;
    bool allow_internalization = true;
    Quantity min_fill_qty = 0;      ///< Minimum acceptable fill
    double max_participation = 1.0; ///< Max % of venue liquidity

    // Urgency
    bool is_urgent = false; ///< Prefer speed over cost

    /**
     * @brief Check if a price is acceptable
     */
    bool is_price_acceptable(Price price) const {
        if (!limit_price.is_valid()) return true; // Market order

        if (side == Side::BUY) {
            return price <= limit_price;
        } else {
            return price >= limit_price;
        }
    }
};

//=============================================================================
// Routing Statistics
//=============================================================================

struct RoutingStats {
    std::atomic<uint64_t> requests_received{0};
    std::atomic<uint64_t> orders_routed{0};
    std::atomic<uint64_t> orders_rejected{0};
    std::atomic<uint64_t> splits_created{0};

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
        requests_received = orders_routed = orders_rejected = splits_created = 0;
        total_latency_ns = latency_samples = 0;
    }
};

} // namespace trading::routing

#endif // TRADING_ROUTING_TYPES_HPP
