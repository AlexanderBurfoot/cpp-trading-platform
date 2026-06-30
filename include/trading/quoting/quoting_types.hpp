#pragma once

/**
 * @file quoting_types.hpp
 * @brief Core types for the quoting/market-making engine
 * 
 * This defines the fundamental data structures used by the quoting engine:
 * - Quote: A two-sided (bid/ask) price with sizes
 * - QuotingParameters: Configuration for quote generation
 * - QuoteRequest/QuoteResult: Input/output for quote calculation
 */

#ifndef TRADING_QUOTING_TYPES_HPP
#define TRADING_QUOTING_TYPES_HPP

#include "../types.hpp"
#include "../pricing/pricing_engine.hpp"

namespace trading::quoting {

//=============================================================================
// Quote Structure
//=============================================================================

/**
 * @brief A two-sided quote (bid and ask)
 */
struct Quote {
    InstrumentId instrument;

    // Bid side
    Price bid_price;
    Quantity bid_size;

    // Ask side
    Price ask_price;
    Quantity ask_size;

    // Metadata
    Timestamp generated_at;
    uint64_t sequence = 0;

    // Source information
    Price theo;              ///< Theoretical value this quote is based on
    double confidence = 0.0; ///< Confidence in the theo (0-1)

    // Flags
    bool is_valid = false;
    bool bid_enabled = true;
    bool ask_enabled = true;

    /**
     * @brief Check if quote is valid and has both sides
     */
    bool is_two_sided() const {
        return is_valid && bid_enabled && ask_enabled && bid_price.is_valid() &&
               ask_price.is_valid() && bid_size > 0 && ask_size > 0;
    }

    /**
     * @brief Get the spread in price terms
     */
    Price spread() const {
        if (!bid_price.is_valid() || !ask_price.is_valid()) return Price{};
        return ask_price - bid_price;
    }

    /**
     * @brief Get spread in ticks
     */
    int64_t spread_ticks(Price tick_size) const { return spread().ticks() / tick_size.ticks(); }

    /**
     * @brief Get mid of the quote
     */
    Price mid() const {
        if (!bid_price.is_valid() || !ask_price.is_valid()) return Price{};
        return Price((bid_price.ticks() + ask_price.ticks()) / 2);
    }

    /**
     * @brief Check if theo is within our quote
     */
    bool theo_within_quote() const { return theo >= bid_price && theo <= ask_price; }

    /**
     * @brief Calculate edge on bid side (theo - bid)
     */
    Price bid_edge() const { return theo - bid_price; }

    /**
     * @brief Calculate edge on ask side (ask - theo)
     */
    Price ask_edge() const { return ask_price - theo; }
};

//=============================================================================
// Quoting Parameters
//=============================================================================

/**
 * @brief Parameters controlling quote generation
 */
struct QuotingParams {
    // Spread parameters
    double min_spread_ticks = 2.0;    ///< Minimum spread (in ticks)
    double target_spread_ticks = 4.0; ///< Target spread when confident
    double max_spread_ticks = 20.0;   ///< Maximum spread (wider = less aggressive)

    // Size parameters
    Quantity base_size = 100; ///< Base quote size
    Quantity min_size = 10;   ///< Minimum quote size
    Quantity max_size = 1000; ///< Maximum quote size

    // Skew parameters (for inventory management)
    double skew_factor = 0.1;    ///< Ticks to skew per unit of inventory
    double max_skew_ticks = 5.0; ///< Maximum skew from theo

    // Size adjustment for inventory
    double size_tilt_factor = 0.5; ///< How much to reduce size on loaded side

    // Confidence adjustments
    double low_confidence_threshold = 0.5;
    double low_confidence_spread_mult = 2.0; ///< Widen spread when confidence low

    // Position limits
    SignedQuantity max_long_position = 10000;
    SignedQuantity max_short_position = 10000;

    // Timing
    double quote_lifetime_ms = 1000.0;    ///< How long before quote is stale
    double min_update_interval_ms = 10.0; ///< Minimum time between updates

    // Price constraints
    Price tick_size = Price(1);                    ///< Minimum price increment
    Price min_price = Price(1);                    ///< Minimum allowed price
    Price max_price = Price::from_double(1000000); ///< Maximum allowed price
};

//=============================================================================
// Quote State
//=============================================================================

/**
 * @brief Current state of quoting for an instrument
 */
struct QuoteState {
    InstrumentId instrument;

    // Current quote
    Quote current_quote;

    // Working orders
    OrderId bid_order_id;
    OrderId ask_order_id;

    // Order status
    OrderStatus bid_order_status = OrderStatus::CANCELLED;
    OrderStatus ask_order_status = OrderStatus::CANCELLED;

    // Position
    SignedQuantity position = 0;
    Price average_cost;

    // Statistics
    uint64_t quotes_generated = 0;
    uint64_t quotes_sent = 0;
    uint64_t bid_fills = 0;
    uint64_t ask_fills = 0;
    Quantity bid_volume = 0;
    Quantity ask_volume = 0;

    // Timing
    Timestamp last_quote_time;
    Timestamp last_fill_time;
    Timestamp last_update_time;

    // Flags
    bool quoting_enabled = true;
    bool is_quoting = false; ///< Currently have working orders

    /**
     * @brief Check if we need to update quotes
     */
    bool needs_update(const Quote& new_quote, double min_interval_ms) const {
        // Always update if not currently quoting
        if (!is_quoting) return true;

        // Check minimum interval
        double elapsed = to_millis(now() - last_quote_time);
        if (elapsed < min_interval_ms) return false;

        // Check if quote changed significantly
        if (new_quote.bid_price != current_quote.bid_price ||
            new_quote.ask_price != current_quote.ask_price ||
            new_quote.bid_size != current_quote.bid_size ||
            new_quote.ask_size != current_quote.ask_size) {
            return true;
        }

        return false;
    }

    /**
     * @brief Update position after a fill
     */
    void apply_fill(Side side, Quantity qty, Price price) {
        if (side == Side::BUY) {
            // Bought - position increases
            if (position >= 0) {
                // Adding to long or going long from flat
                int64_t old_value = position * average_cost.ticks();
                int64_t new_value = static_cast<int64_t>(qty) * price.ticks();
                position += static_cast<SignedQuantity>(qty);
                if (position > 0) {
                    average_cost = Price((old_value + new_value) / position);
                }
            } else {
                // Covering short
                position += static_cast<SignedQuantity>(qty);
                if (position >= 0) {
                    average_cost = price; // Reset if we flip
                }
            }
            bid_fills++;
            bid_volume += qty;
        } else {
            // Sold - position decreases
            if (position <= 0) {
                // Adding to short or going short from flat
                int64_t old_value = (-position) * average_cost.ticks();
                int64_t new_value = static_cast<int64_t>(qty) * price.ticks();
                position -= static_cast<SignedQuantity>(qty);
                if (position < 0) {
                    average_cost = Price((old_value + new_value) / (-position));
                }
            } else {
                // Selling long
                position -= static_cast<SignedQuantity>(qty);
                if (position <= 0) {
                    average_cost = price; // Reset if we flip
                }
            }
            ask_fills++;
            ask_volume += qty;
        }
        last_fill_time = now();
    }
};

//=============================================================================
// Quote Decision
//=============================================================================

/**
 * @brief The action to take with quotes
 */
enum class QuoteAction : uint8_t {
    NONE = 0,       ///< No action needed
    SEND_NEW = 1,   ///< Send new quotes
    UPDATE = 2,     ///< Update existing quotes
    CANCEL = 3,     ///< Cancel all quotes
    CANCEL_BID = 4, ///< Cancel bid only
    CANCEL_ASK = 5, ///< Cancel ask only
};

/**
 * @brief Result of quote generation
 */
struct QuoteDecision {
    QuoteAction action = QuoteAction::NONE;
    Quote quote;
    std::string reason;

    static QuoteDecision none(const std::string& reason = "") {
        return {QuoteAction::NONE, {}, reason};
    }

    static QuoteDecision send(const Quote& q, const std::string& reason = "") {
        return {QuoteAction::SEND_NEW, q, reason};
    }

    static QuoteDecision update(const Quote& q, const std::string& reason = "") {
        return {QuoteAction::UPDATE, q, reason};
    }

    static QuoteDecision cancel(const std::string& reason = "") {
        return {QuoteAction::CANCEL, {}, reason};
    }
};

//=============================================================================
// Quoting Statistics
//=============================================================================

/**
 * @brief Aggregate statistics across all instruments
 */
struct QuotingStats {
    std::atomic<uint64_t> quotes_generated{0};
    std::atomic<uint64_t> quotes_sent{0};
    std::atomic<uint64_t> quotes_cancelled{0};
    std::atomic<uint64_t> fills_received{0};
    std::atomic<uint64_t> theo_updates{0};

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
        quotes_generated = quotes_sent = quotes_cancelled = 0;
        fills_received = theo_updates = 0;
        total_latency_ns = latency_samples = 0;
    }
};

} // namespace trading::quoting

#endif // TRADING_QUOTING_TYPES_HPP
