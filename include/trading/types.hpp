#pragma once

/**
 * @file types.hpp
 * @brief Core type definitions for the trading platform
 * 
 * This file defines the fundamental types used throughout the trading system.
 * All components depend on these types, so changes here require careful consideration.
 * 
 * Design principles:
 * - Fixed-point arithmetic for prices (no floating point errors)
 * - Cache-line aligned structures for performance
 * - Minimal memory footprint for hot path objects
 * - Strong typing to prevent logical errors
 */

#ifndef TRADING_TYPES_HPP
#define TRADING_TYPES_HPP

#include <cstdint>
#include <chrono>
#include <string>
#include <array>
#include <atomic>
#include <optional>
#include <functional>
#include <limits>

namespace trading {

//=============================================================================
// Compile-time Configuration
//=============================================================================

/// Cache line size for alignment (64 bytes on x86-64)
constexpr size_t CACHE_LINE_SIZE = 64;

/// Maximum order book depth to track
constexpr size_t MAX_BOOK_LEVELS = 10;

/// Maximum symbol length
constexpr size_t MAX_SYMBOL_LENGTH = 16;

//=============================================================================
// Time Types
//=============================================================================

/// Nanosecond precision timestamp
using Timestamp = std::chrono::nanoseconds;

/// High-resolution clock for timing
using Clock = std::chrono::steady_clock;

/// Get current timestamp
inline Timestamp now() noexcept {
    return std::chrono::duration_cast<Timestamp>(Clock::now().time_since_epoch());
}

/// Convert timestamp to microseconds
inline int64_t to_micros(Timestamp ts) noexcept {
    return std::chrono::duration_cast<std::chrono::microseconds>(ts).count();
}

/// Convert timestamp to milliseconds
inline int64_t to_millis(Timestamp ts) noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(ts).count();
}

//=============================================================================
// Identifier Types
//=============================================================================

/**
 * @brief Instrument identifier
 * 
 * Uniquely identifies a tradeable instrument. Using a 64-bit integer
 * allows for fast comparison and hashing.
 */
struct InstrumentId {
    uint64_t value;

    constexpr InstrumentId() noexcept : value(0) {}
    constexpr explicit InstrumentId(uint64_t v) noexcept : value(v) {}

    constexpr bool operator==(const InstrumentId& other) const noexcept {
        return value == other.value;
    }
    constexpr bool operator!=(const InstrumentId& other) const noexcept {
        return value != other.value;
    }
    constexpr bool operator<(const InstrumentId& other) const noexcept {
        return value < other.value;
    }

    constexpr bool is_valid() const noexcept { return value != 0; }

    static constexpr InstrumentId invalid() noexcept { return InstrumentId(0); }
};

/**
 * @brief Order identifier (internal)
 * 
 * Unique identifier for orders within our system.
 * Format: [timestamp_ms:40][sequence:24]
 */
struct OrderId {
    uint64_t value;

    constexpr OrderId() noexcept : value(0) {}
    constexpr explicit OrderId(uint64_t v) noexcept : value(v) {}

    constexpr bool operator==(const OrderId& other) const noexcept { return value == other.value; }
    constexpr bool operator!=(const OrderId& other) const noexcept { return value != other.value; }
    constexpr bool operator<(const OrderId& other) const noexcept { return value < other.value; }

    constexpr bool is_valid() const noexcept { return value != 0; }

    static constexpr OrderId invalid() noexcept { return OrderId(0); }
};

/**
 * @brief Exchange order identifier
 * 
 * Identifier assigned by the exchange when order is acknowledged.
 */
struct ExchangeOrderId {
    uint64_t value;

    constexpr ExchangeOrderId() noexcept : value(0) {}
    constexpr explicit ExchangeOrderId(uint64_t v) noexcept : value(v) {}

    constexpr bool is_valid() const noexcept { return value != 0; }
};

/**
 * @brief Venue/Exchange identifier
 */
enum class VenueId : uint8_t {
    UNKNOWN = 0,
    SIMULATOR = 1,
    // Add real exchanges as needed
    // ASX = 2,
    // CHI_X = 3,
};

//=============================================================================
// Price Type (Fixed-Point)
//=============================================================================

/**
 * @brief Fixed-point price representation
 * 
 * Using fixed-point arithmetic avoids floating-point precision issues.
 * We use 8 decimal places of precision (1 tick = 0.00000001).
 * 
 * This allows representing prices from 0.00000001 to ~922,337,203.68
 * with perfect precision for comparison and arithmetic.
 * 
 * Example: $150.25 = 15025000000 ticks
 */
class Price {
public:
    /// Multiplier for conversion (10^8 = 100,000,000)
    static constexpr int64_t MULTIPLIER = 100'000'000LL;

    /// Number of decimal places
    static constexpr int DECIMALS = 8;

    constexpr Price() noexcept : ticks_(0) {}
    constexpr explicit Price(int64_t ticks) noexcept : ticks_(ticks) {}

    /// Create from double (use sparingly - only for I/O)
    static Price from_double(double d) noexcept {
        return Price(static_cast<int64_t>(d * MULTIPLIER + (d >= 0 ? 0.5 : -0.5)));
    }

    /// Convert to double (use sparingly - only for I/O)
    constexpr double to_double() const noexcept { return static_cast<double>(ticks_) / MULTIPLIER; }

    /// Get raw tick value
    constexpr int64_t ticks() const noexcept { return ticks_; }

    // Arithmetic operations
    constexpr Price operator+(const Price& other) const noexcept {
        return Price(ticks_ + other.ticks_);
    }
    constexpr Price operator-(const Price& other) const noexcept {
        return Price(ticks_ - other.ticks_);
    }
    constexpr Price operator*(int64_t mult) const noexcept { return Price(ticks_ * mult); }
    constexpr Price operator/(int64_t div) const noexcept { return Price(ticks_ / div); }
    constexpr Price operator-() const noexcept { return Price(-ticks_); }

    Price& operator+=(const Price& other) noexcept {
        ticks_ += other.ticks_;
        return *this;
    }
    Price& operator-=(const Price& other) noexcept {
        ticks_ -= other.ticks_;
        return *this;
    }

    // Comparison operations
    constexpr bool operator==(const Price& other) const noexcept { return ticks_ == other.ticks_; }
    constexpr bool operator!=(const Price& other) const noexcept { return ticks_ != other.ticks_; }
    constexpr bool operator<(const Price& other) const noexcept { return ticks_ < other.ticks_; }
    constexpr bool operator<=(const Price& other) const noexcept { return ticks_ <= other.ticks_; }
    constexpr bool operator>(const Price& other) const noexcept { return ticks_ > other.ticks_; }
    constexpr bool operator>=(const Price& other) const noexcept { return ticks_ >= other.ticks_; }

    constexpr bool is_valid() const noexcept { return ticks_ > 0; }
    constexpr bool is_zero() const noexcept { return ticks_ == 0; }

    static constexpr Price zero() noexcept { return Price(0); }
    static constexpr Price max() noexcept { return Price(std::numeric_limits<int64_t>::max()); }
    static constexpr Price min() noexcept { return Price(std::numeric_limits<int64_t>::min()); }

private:
    int64_t ticks_;
};

/// Quantity type (always positive)
using Quantity = uint64_t;

/// Signed quantity for positions
using SignedQuantity = int64_t;

//=============================================================================
// Order Enumerations
//=============================================================================

/**
 * @brief Order side (buy or sell)
 */
enum class Side : uint8_t { BUY = 0, SELL = 1 };

/// Get opposite side
constexpr Side opposite(Side s) noexcept {
    return s == Side::BUY ? Side::SELL : Side::BUY;
}

/// Convert side to string
constexpr const char* to_string(Side s) noexcept {
    return s == Side::BUY ? "BUY" : "SELL";
}

/**
 * @brief Order type
 */
enum class OrderType : uint8_t {
    LIMIT = 0,     ///< Limit order
    MARKET = 1,    ///< Market order
    LIMIT_IOC = 2, ///< Limit immediate-or-cancel
    LIMIT_FOK = 3, ///< Limit fill-or-kill
};

constexpr const char* to_string(OrderType t) noexcept {
    switch (t) {
    case OrderType::LIMIT:
        return "LIMIT";
    case OrderType::MARKET:
        return "MARKET";
    case OrderType::LIMIT_IOC:
        return "LIMIT_IOC";
    case OrderType::LIMIT_FOK:
        return "LIMIT_FOK";
    default:
        return "UNKNOWN";
    }
}

/**
 * @brief Time in force
 */
enum class TimeInForce : uint8_t {
    DAY = 0, ///< Good for day
    GTC = 1, ///< Good till cancelled
    IOC = 2, ///< Immediate or cancel
    FOK = 3, ///< Fill or kill
    GTD = 4, ///< Good till date
};

/**
 * @brief Order status
 */
enum class OrderStatus : uint8_t {
    PENDING_NEW = 0,      ///< Submitted, awaiting ack
    NEW = 1,              ///< Acknowledged by exchange
    PARTIALLY_FILLED = 2, ///< Some quantity filled
    FILLED = 3,           ///< Fully filled
    PENDING_CANCEL = 4,   ///< Cancel requested
    CANCELLED = 5,        ///< Cancelled
    REJECTED = 6,         ///< Rejected by exchange or risk
    EXPIRED = 7,          ///< Expired (time in force)
};

constexpr const char* to_string(OrderStatus s) noexcept {
    switch (s) {
    case OrderStatus::PENDING_NEW:
        return "PENDING_NEW";
    case OrderStatus::NEW:
        return "NEW";
    case OrderStatus::PARTIALLY_FILLED:
        return "PARTIALLY_FILLED";
    case OrderStatus::FILLED:
        return "FILLED";
    case OrderStatus::PENDING_CANCEL:
        return "PENDING_CANCEL";
    case OrderStatus::CANCELLED:
        return "CANCELLED";
    case OrderStatus::REJECTED:
        return "REJECTED";
    case OrderStatus::EXPIRED:
        return "EXPIRED";
    default:
        return "UNKNOWN";
    }
}

/// Is the order still active (can be filled or cancelled)?
constexpr bool is_active(OrderStatus s) noexcept {
    return s == OrderStatus::PENDING_NEW || s == OrderStatus::NEW ||
           s == OrderStatus::PARTIALLY_FILLED || s == OrderStatus::PENDING_CANCEL;
}

/// Is the order in a terminal state?
constexpr bool is_terminal(OrderStatus s) noexcept {
    return s == OrderStatus::FILLED || s == OrderStatus::CANCELLED || s == OrderStatus::REJECTED ||
           s == OrderStatus::EXPIRED;
}

//=============================================================================
// Order Structure
//=============================================================================

/**
 * @brief Order representation
 * 
 * Designed to fit in a single cache line (64 bytes) for the hot fields.
 * Less frequently accessed fields are placed after.
 */
struct alignas(CACHE_LINE_SIZE) Order {
    // Hot fields (frequently accessed) - 48 bytes
    OrderId id;               // 8 bytes
    InstrumentId instrument;  // 8 bytes
    Price price;              // 8 bytes
    Quantity quantity;        // 8 bytes
    Quantity filled_quantity; // 8 bytes
    OrderStatus status;       // 1 byte
    Side side;                // 1 byte
    OrderType type;           // 1 byte
    TimeInForce tif;          // 1 byte
    VenueId venue;            // 1 byte
    uint8_t padding1[3];      // 3 bytes padding

    // Cold fields (less frequently accessed)
    ExchangeOrderId exchange_id; // 8 bytes
    Timestamp created_at;        // 8 bytes
    Timestamp updated_at;        // 8 bytes
    Price average_fill_price;    // 8 bytes

    // Calculated fields
    constexpr Quantity remaining() const noexcept { return quantity - filled_quantity; }

    constexpr bool is_active() const noexcept { return trading::is_active(status); }

    constexpr bool is_terminal() const noexcept { return trading::is_terminal(status); }

    constexpr bool is_buy() const noexcept { return side == Side::BUY; }

    constexpr bool is_sell() const noexcept { return side == Side::SELL; }
};

static_assert(sizeof(Order) <= 2 * CACHE_LINE_SIZE, "Order should fit in 2 cache lines");

//=============================================================================
// Market Data Types
//=============================================================================

/**
 * @brief Single price level in the order book
 */
struct BookLevel {
    Price price;
    Quantity quantity;
    uint32_t order_count;
    uint32_t padding;

    constexpr BookLevel() noexcept : price(0), quantity(0), order_count(0), padding(0) {}

    constexpr BookLevel(Price p, Quantity q, uint32_t count = 1) noexcept
        : price(p), quantity(q), order_count(count), padding(0) {}

    constexpr bool is_valid() const noexcept { return price.is_valid() && quantity > 0; }
};

static_assert(sizeof(BookLevel) == 24, "BookLevel should be 24 bytes");

/**
 * @brief Order book snapshot (top N levels)
 * 
 * Fixed-size structure for predictable performance.
 * Bids are sorted highest first, asks lowest first.
 */
struct alignas(CACHE_LINE_SIZE) OrderBookSnapshot {
    InstrumentId instrument;
    Timestamp exchange_time;
    Timestamp receive_time;
    uint64_t sequence;

    std::array<BookLevel, MAX_BOOK_LEVELS> bids;
    std::array<BookLevel, MAX_BOOK_LEVELS> asks;

    uint8_t bid_count; // Number of valid bid levels
    uint8_t ask_count; // Number of valid ask levels
    uint8_t flags;     // Status flags
    uint8_t padding[5];

    // Convenience accessors
    constexpr Price best_bid() const noexcept {
        return bid_count > 0 ? bids[0].price : Price::zero();
    }

    constexpr Price best_ask() const noexcept {
        return ask_count > 0 ? asks[0].price : Price::zero();
    }

    constexpr Quantity best_bid_qty() const noexcept {
        return bid_count > 0 ? bids[0].quantity : 0;
    }

    constexpr Quantity best_ask_qty() const noexcept {
        return ask_count > 0 ? asks[0].quantity : 0;
    }

    constexpr Price mid_price() const noexcept {
        if (bid_count > 0 && ask_count > 0) {
            return Price((best_bid().ticks() + best_ask().ticks()) / 2);
        }
        return Price::zero();
    }

    constexpr Price spread() const noexcept {
        if (bid_count > 0 && ask_count > 0) {
            return best_ask() - best_bid();
        }
        return Price::zero();
    }

    constexpr bool is_valid() const noexcept {
        return bid_count > 0 && ask_count > 0 && best_bid() < best_ask();
    }

    constexpr bool is_crossed() const noexcept {
        return bid_count > 0 && ask_count > 0 && best_bid() >= best_ask();
    }
};

/**
 * @brief Trade (execution) record
 */
struct Trade {
    InstrumentId instrument;
    uint64_t trade_id;
    Price price;
    Quantity quantity;
    Timestamp exchange_time;
    Timestamp receive_time;
    Side aggressor_side;
    uint8_t padding[7];
};

static_assert(sizeof(Trade) == 56, "Trade should be 56 bytes");

//=============================================================================
// Event Types
//=============================================================================

/**
 * @brief Market data update event
 */
struct MarketDataEvent {
    enum class Type : uint8_t {
        BOOK_UPDATE = 0,
        TRADE = 1,
        STATUS_CHANGE = 2,
    };

    Type type;
    InstrumentId instrument;
    Timestamp timestamp;
    uint64_t sequence;

    // Union would be more memory efficient but less safe
    OrderBookSnapshot book;
    Trade trade;
};

/**
 * @brief Order event (from OMS)
 */
struct OrderEvent {
    enum class Type : uint8_t {
        NEW = 0,          ///< New order submitted
        ACKNOWLEDGED = 1, ///< Exchange acknowledged
        FILL = 2,         ///< Partial or complete fill
        CANCELLED = 3,    ///< Order cancelled
        REJECTED = 4,     ///< Order rejected
        REPLACED = 5,     ///< Order modified
        EXPIRED = 6,      ///< Order expired
    };

    Type type;
    Order order;

    // Fill details (for FILL events)
    Price fill_price;
    Quantity fill_quantity;
    uint64_t fill_id;

    // Rejection reason (for REJECTED events)
    uint32_t reject_code;
    char reject_reason[64];

    Timestamp timestamp;
};

//=============================================================================
// Callback Types
//=============================================================================

/// Callback for market data updates
using MarketDataCallback = std::function<void(const MarketDataEvent&)>;

/// Callback for order events
using OrderEventCallback = std::function<void(const OrderEvent&)>;

/// Callback for trade events
using TradeCallback = std::function<void(const Trade&)>;

//=============================================================================
// Risk Types
//=============================================================================

/**
 * @brief Risk limits configuration
 */
struct RiskLimits {
    Quantity max_position;          ///< Maximum absolute position
    Quantity max_order_size;        ///< Maximum single order size
    Price max_order_value;          ///< Maximum single order value
    Price max_loss;                 ///< Maximum loss before halt
    uint32_t max_orders_per_second; ///< Rate limit
    uint32_t max_open_orders;       ///< Maximum concurrent orders
};

/**
 * @brief Position record
 */
struct Position {
    InstrumentId instrument;
    SignedQuantity quantity; ///< Current position (+ long, - short)
    Price average_price;     ///< Volume-weighted average entry
    Price realized_pnl;      ///< Closed P&L
    Price unrealized_pnl;    ///< Open P&L (mark-to-market)
    Timestamp last_update;

    /// Calculate unrealized P&L given current price
    Price calculate_unrealized(Price current_price) const noexcept {
        int64_t pnl = (current_price.ticks() - average_price.ticks()) * quantity;
        return Price(pnl);
    }

    /// Total P&L (realized + unrealized)
    Price total_pnl() const noexcept { return realized_pnl + unrealized_pnl; }
};

//=============================================================================
// Hash Functions
//=============================================================================

} // namespace trading

// Standard library hash specializations
namespace std {

template<> struct hash<trading::InstrumentId> {
    size_t operator()(const trading::InstrumentId& id) const noexcept {
        return hash<uint64_t>()(id.value);
    }
};

template<> struct hash<trading::OrderId> {
    size_t operator()(const trading::OrderId& id) const noexcept {
        return hash<uint64_t>()(id.value);
    }
};

} // namespace std

#endif // TRADING_TYPES_HPP
