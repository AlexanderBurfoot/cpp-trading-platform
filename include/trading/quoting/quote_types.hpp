#pragma once

/**
 * @file quote_types.hpp
 * @brief Types and structures for the quoting engine
 * 
 * Defines:
 * - Quote instructions (what the quoting engine outputs)
 * - Quote parameters (spread, size, skew settings)
 * - Quote state tracking
 */

#ifndef TRADING_QUOTING_QUOTE_TYPES_HPP
#define TRADING_QUOTING_QUOTE_TYPES_HPP

#include "trading/types.hpp"
#include <string>
#include <optional>

namespace trading::quoting {

//=============================================================================
// Quote Instruction
//=============================================================================

/**
 * @brief Action to take on a quote
 */
enum class QuoteAction : uint8_t {
    NONE = 0,   ///< No action needed
    NEW = 1,    ///< Send new quote
    UPDATE = 2, ///< Update existing quote (cancel/replace)
    CANCEL = 3, ///< Cancel quote
    HOLD = 4,   ///< Keep current quote, don't update
};

constexpr const char* to_string(QuoteAction action) {
    switch (action) {
    case QuoteAction::NONE:
        return "NONE";
    case QuoteAction::NEW:
        return "NEW";
    case QuoteAction::UPDATE:
        return "UPDATE";
    case QuoteAction::CANCEL:
        return "CANCEL";
    case QuoteAction::HOLD:
        return "HOLD";
    default:
        return "UNKNOWN";
    }
}

/**
 * @brief A single-sided quote instruction
 */
struct QuoteLeg {
    Side side;
    Price price;
    Quantity size;
    QuoteAction action = QuoteAction::NONE;

    // Reference to existing order (if updating/canceling)
    OrderId existing_order_id;

    bool is_valid() const { return price.is_valid() && size > 0; }
};

/**
 * @brief Two-sided quote instruction (bid + ask)
 */
struct QuoteInstruction {
    InstrumentId instrument;

    QuoteLeg bid;
    QuoteLeg ask;

    // Metadata
    Price theo;        ///< Theoretical value used
    double confidence; ///< Confidence in theo (0-1)
    Timestamp generated_at;
    uint64_t sequence; ///< For ordering/deduplication

    // Reason for quote state
    std::string reason; ///< Human-readable explanation

    bool has_bid() const {
        return bid.action != QuoteAction::NONE && bid.action != QuoteAction::CANCEL;
    }
    bool has_ask() const {
        return ask.action != QuoteAction::NONE && ask.action != QuoteAction::CANCEL;
    }
    bool is_two_sided() const { return has_bid() && has_ask(); }
};

//=============================================================================
// Quote Parameters
//=============================================================================

/**
 * @brief Parameters controlling quote generation for an instrument
 */
struct QuoteParams {
    InstrumentId instrument;

    // Spread parameters
    double min_spread_ticks = 2.0;    ///< Minimum spread in ticks
    double target_spread_ticks = 4.0; ///< Target spread in normal conditions
    double max_spread_ticks = 20.0;   ///< Maximum spread (wide markets)

    // Size parameters
    Quantity base_size = 100; ///< Base quote size
    Quantity min_size = 10;   ///< Minimum quote size
    Quantity max_size = 1000; ///< Maximum quote size

    // Inventory skew parameters
    double skew_per_unit = 0.01; ///< Ticks to skew per unit of inventory
    double max_skew_ticks = 5.0; ///< Maximum skew in either direction

    // Position limits for quoting
    SignedQuantity max_long_position = 10000;
    SignedQuantity max_short_position = 10000;

    // Quote update thresholds
    double reprice_threshold_ticks = 0.5; ///< Reprice if theo moves this much
    double cancel_threshold_ticks = 3.0;  ///< Cancel if quote is this far from theo

    // Timing
    uint32_t min_quote_life_ms = 100; ///< Don't update quotes faster than this
    uint32_t stale_theo_ms = 500;     ///< Cancel if theo is older than this

    // Risk controls
    bool quote_on_one_side_ok = true; ///< Allow one-sided quotes near limits
    double min_confidence = 0.5;      ///< Minimum theo confidence to quote

    // Tick size (for price rounding)
    Price tick_size = Price(1);
};

//=============================================================================
// Quote State
//=============================================================================

/**
 * @brief Current state of quotes for an instrument
 */
struct QuoteState {
    InstrumentId instrument;

    // Current working quotes
    struct WorkingQuote {
        OrderId order_id;
        Price price;
        Quantity size;
        Quantity filled = 0;
        Timestamp sent_at;
        bool is_active = false;

        Quantity remaining() const { return size - filled; }
    };

    WorkingQuote bid_quote;
    WorkingQuote ask_quote;

    // Last theo used for quoting
    Price last_theo;
    Timestamp last_theo_time;

    // Last quote update time
    Timestamp last_update_time;

    // Position
    SignedQuantity position = 0;

    // Statistics
    uint64_t quotes_sent = 0;
    uint64_t quotes_filled = 0;
    uint64_t quotes_canceled = 0;

    bool has_working_bid() const { return bid_quote.is_active; }
    bool has_working_ask() const { return ask_quote.is_active; }
    bool is_two_sided() const { return has_working_bid() && has_working_ask(); }
};

//=============================================================================
// Quote Events
//=============================================================================

/**
 * @brief Events from the quoting engine
 */
struct QuoteEvent {
    enum class Type : uint8_t {
        QUOTE_SENT,
        QUOTE_ACKNOWLEDGED,
        QUOTE_FILLED,
        QUOTE_CANCELED,
        QUOTE_REJECTED,
        QUOTING_STARTED,
        QUOTING_STOPPED,
        POSITION_LIMIT_REACHED,
    };

    Type type;
    InstrumentId instrument;
    Side side;
    Price price;
    Quantity quantity;
    OrderId order_id;
    Timestamp timestamp;
    std::string message;
};

constexpr const char* to_string(QuoteEvent::Type type) {
    switch (type) {
    case QuoteEvent::Type::QUOTE_SENT:
        return "QUOTE_SENT";
    case QuoteEvent::Type::QUOTE_ACKNOWLEDGED:
        return "QUOTE_ACKNOWLEDGED";
    case QuoteEvent::Type::QUOTE_FILLED:
        return "QUOTE_FILLED";
    case QuoteEvent::Type::QUOTE_CANCELED:
        return "QUOTE_CANCELED";
    case QuoteEvent::Type::QUOTE_REJECTED:
        return "QUOTE_REJECTED";
    case QuoteEvent::Type::QUOTING_STARTED:
        return "QUOTING_STARTED";
    case QuoteEvent::Type::QUOTING_STOPPED:
        return "QUOTING_STOPPED";
    case QuoteEvent::Type::POSITION_LIMIT_REACHED:
        return "POSITION_LIMIT_REACHED";
    default:
        return "UNKNOWN";
    }
}

//=============================================================================
// Quoting Mode
//=============================================================================

/**
 * @brief Operating mode for the quoter
 */
enum class QuotingMode : uint8_t {
    OFF = 0,        ///< Not quoting
    PASSIVE = 1,    ///< Quote but don't cross spread
    NORMAL = 2,     ///< Normal market making
    AGGRESSIVE = 3, ///< Tighter spreads, larger size
    UNWIND = 4,     ///< Reduce position, quote one-sided
};

constexpr const char* to_string(QuotingMode mode) {
    switch (mode) {
    case QuotingMode::OFF:
        return "OFF";
    case QuotingMode::PASSIVE:
        return "PASSIVE";
    case QuotingMode::NORMAL:
        return "NORMAL";
    case QuotingMode::AGGRESSIVE:
        return "AGGRESSIVE";
    case QuotingMode::UNWIND:
        return "UNWIND";
    default:
        return "UNKNOWN";
    }
}

} // namespace trading::quoting

#endif // TRADING_QUOTING_QUOTE_TYPES_HPP
