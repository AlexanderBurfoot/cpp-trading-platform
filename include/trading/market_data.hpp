#pragma once

/**
 * @file market_data.hpp
 * @brief Market data feed handling and processing
 * 
 * This component is responsible for:
 * 1. Receiving raw market data from exchanges
 * 2. Parsing exchange-specific protocols
 * 3. Normalizing data to internal format
 * 4. Building and maintaining order books
 * 5. Publishing market data events
 * 
 * In production:
 * - Would use kernel bypass networking (DPDK, ef_vi)
 * - Would have hardware timestamps from NIC
 * - Would be the most latency-critical code
 */

#ifndef TRADING_MARKET_DATA_HPP
#define TRADING_MARKET_DATA_HPP

#include "types.hpp"
#include "lockfree.hpp"
#include "order_book.hpp"

#include <vector>
#include <memory>
#include <thread>
#include <atomic>
#include <cstring>
#include <functional>

namespace trading {

//=============================================================================
// Wire Protocol Definitions
//=============================================================================

namespace protocol {

/**
 * @brief Message type identifiers
 */
enum class MessageType : uint8_t {
    HEARTBEAT = 'H',
    QUOTE = 'Q',         // Best bid/ask
    BOOK_LEVEL = 'L',    // Single level update
    BOOK_SNAPSHOT = 'S', // Full book snapshot
    TRADE = 'T',
    STATUS = 'X',
    SEQUENCE_RESET = 'R',
};

/**
 * @brief Message header (common to all messages)
 */
#pragma pack(push, 1)
struct MessageHeader {
    MessageType type;
    uint8_t version;
    uint16_t length;       // Total message length including header
    uint64_t sequence;     // Sequence number for gap detection
    uint64_t timestamp_ns; // Exchange timestamp in nanoseconds
};

static_assert(sizeof(MessageHeader) == 20, "Header size must be 20 bytes");

/**
 * @brief Heartbeat message
 */
struct HeartbeatMessage {
    MessageHeader header;
};

/**
 * @brief Quote message (BBO update)
 */
struct QuoteMessage {
    MessageHeader header;
    uint64_t instrument_id;
    int64_t bid_price; // In price ticks
    uint64_t bid_quantity;
    int64_t ask_price;
    uint64_t ask_quantity;
    uint32_t bid_count; // Number of orders at bid
    uint32_t ask_count; // Number of orders at ask
};

static_assert(sizeof(QuoteMessage) == 68, "QuoteMessage size check");

/**
 * @brief Book level update message
 */
struct BookLevelMessage {
    MessageHeader header;
    uint64_t instrument_id;
    uint8_t side;   // 0 = bid, 1 = ask
    uint8_t level;  // 0 = best, 1 = second best, etc.
    uint8_t action; // 0 = add, 1 = update, 2 = delete
    uint8_t padding;
    int64_t price;
    uint64_t quantity;
    uint32_t order_count;
    uint32_t padding2;
};

/**
 * @brief Trade message
 */
struct TradeMessage {
    MessageHeader header;
    uint64_t instrument_id;
    uint64_t trade_id;
    int64_t price;
    uint64_t quantity;
    uint8_t aggressor_side; // 0 = buy, 1 = sell
    uint8_t flags;
    uint8_t padding[6];
};

/**
 * @brief Trading status message
 */
struct StatusMessage {
    MessageHeader header;
    uint64_t instrument_id;
    uint8_t trading_status; // 0 = halted, 1 = trading, 2 = auction
    uint8_t halt_reason;
    uint8_t padding[6];
};

#pragma pack(pop)

} // namespace protocol

//=============================================================================
// Feed Statistics
//=============================================================================

/**
 * @brief Statistics for feed monitoring
 */
struct FeedStatistics {
    // Counters
    std::atomic<uint64_t> messages_received{0};
    std::atomic<uint64_t> messages_processed{0};
    std::atomic<uint64_t> bytes_received{0};
    std::atomic<uint64_t> parse_errors{0};
    std::atomic<uint64_t> sequence_gaps{0};
    std::atomic<uint64_t> stale_messages{0};

    // Latency tracking (nanoseconds)
    std::atomic<int64_t> last_latency{0};
    std::atomic<int64_t> min_latency{INT64_MAX};
    std::atomic<int64_t> max_latency{0};
    std::atomic<int64_t> total_latency{0};
    std::atomic<uint64_t> latency_samples{0};

    void record_latency(int64_t latency_ns) {
        last_latency.store(latency_ns, std::memory_order_relaxed);
        total_latency.fetch_add(latency_ns, std::memory_order_relaxed);
        latency_samples.fetch_add(1, std::memory_order_relaxed);

        // Update min
        int64_t current_min = min_latency.load(std::memory_order_relaxed);
        while (latency_ns < current_min) {
            if (min_latency.compare_exchange_weak(current_min, latency_ns)) break;
        }

        // Update max
        int64_t current_max = max_latency.load(std::memory_order_relaxed);
        while (latency_ns > current_max) {
            if (max_latency.compare_exchange_weak(current_max, latency_ns)) break;
        }
    }

    double average_latency_us() const {
        uint64_t samples = latency_samples.load(std::memory_order_relaxed);
        if (samples == 0) return 0.0;
        return static_cast<double>(total_latency.load(std::memory_order_relaxed)) / samples /
               1000.0;
    }

    void reset() {
        messages_received = 0;
        messages_processed = 0;
        bytes_received = 0;
        parse_errors = 0;
        sequence_gaps = 0;
        stale_messages = 0;
        last_latency = 0;
        min_latency = INT64_MAX;
        max_latency = 0;
        total_latency = 0;
        latency_samples = 0;
    }
};

//=============================================================================
// Market Data Handler
//=============================================================================

/**
 * @brief Handles incoming market data from a single feed
 * 
 * Responsibilities:
 * - Parse incoming binary messages
 * - Detect and report sequence gaps
 * - Update order books
 * - Publish events to subscribers
 */
class MarketDataHandler {
public:
    /// Callback types
    using BookUpdateCallback = std::function<void(const OrderBookSnapshot&)>;
    using TradeCallback = std::function<void(const Trade&)>;
    using StatusCallback = std::function<void(InstrumentId, uint8_t)>;

    /**
     * @brief Constructor
     * @param book_manager Reference to order book manager
     * @param venue_id Venue identifier for this feed
     */
    explicit MarketDataHandler(OrderBookManager& book_manager,
                               VenueId venue_id = VenueId::SIMULATOR)
        : book_manager_(book_manager), venue_id_(venue_id), running_(false) {}

    ~MarketDataHandler() { stop(); }

    // Non-copyable
    MarketDataHandler(const MarketDataHandler&) = delete;
    MarketDataHandler& operator=(const MarketDataHandler&) = delete;

    //=========================================================================
    // Lifecycle
    //=========================================================================

    void start() {
        bool expected = false;
        if (!running_.compare_exchange_strong(expected, true)) {
            return; // Already running
        }

        // Initialize state
        last_sequence_.clear();
        stats_.reset();
    }

    void stop() { running_.store(false); }

    bool is_running() const { return running_.load(); }

    //=========================================================================
    // Message Processing
    //=========================================================================

    /**
     * @brief Process raw bytes from network
     * 
     * This is the main entry point called by the network layer.
     * Must be called from a single thread.
     * 
     * @param data Pointer to message data
     * @param length Length of data
     * @param receive_time Time message was received
     */
    void on_data(const uint8_t* data, size_t length, Timestamp receive_time) {
        stats_.messages_received.fetch_add(1, std::memory_order_relaxed);
        stats_.bytes_received.fetch_add(length, std::memory_order_relaxed);

        if (length < sizeof(protocol::MessageHeader)) {
            stats_.parse_errors.fetch_add(1, std::memory_order_relaxed);
            return;
        }

        const auto* header = reinterpret_cast<const protocol::MessageHeader*>(data);

        // Validate length
        if (header->length != length) {
            stats_.parse_errors.fetch_add(1, std::memory_order_relaxed);
            return;
        }

        // Calculate latency
        Timestamp exchange_time(header->timestamp_ns);
        int64_t latency = (receive_time - exchange_time).count();
        stats_.record_latency(latency);

        // Dispatch by message type
        switch (header->type) {
        case protocol::MessageType::HEARTBEAT:
            // Just update last-seen time
            break;

        case protocol::MessageType::QUOTE:
            process_quote(data, length, receive_time);
            break;

        case protocol::MessageType::BOOK_LEVEL:
            process_book_level(data, length, receive_time);
            break;

        case protocol::MessageType::TRADE:
            process_trade(data, length, receive_time);
            break;

        case protocol::MessageType::STATUS:
            process_status(data, length);
            break;

        case protocol::MessageType::SEQUENCE_RESET:
            // Reset sequence tracking for this feed
            last_sequence_.clear();
            break;

        default:
            stats_.parse_errors.fetch_add(1, std::memory_order_relaxed);
            return;
        }

        stats_.messages_processed.fetch_add(1, std::memory_order_relaxed);
    }

    //=========================================================================
    // Subscriptions
    //=========================================================================

    /**
     * @brief Subscribe to book updates (critical path)
     */
    void subscribe_book_updates(BookUpdateCallback callback) {
        book_callbacks_.push_back(std::move(callback));
    }

    /**
     * @brief Subscribe to trades
     */
    void subscribe_trades(TradeCallback callback) {
        trade_callbacks_.push_back(std::move(callback));
    }

    /**
     * @brief Subscribe to status changes
     */
    void subscribe_status(StatusCallback callback) {
        status_callbacks_.push_back(std::move(callback));
    }

    //=========================================================================
    // Statistics
    //=========================================================================

    const FeedStatistics& statistics() const { return stats_; }
    FeedStatistics& statistics() { return stats_; }

    VenueId venue() const { return venue_id_; }

private:
    //=========================================================================
    // Message Processors
    //=========================================================================

    void process_quote(const uint8_t* data, size_t length, Timestamp receive_time) {
        if (length < sizeof(protocol::QuoteMessage)) {
            stats_.parse_errors.fetch_add(1, std::memory_order_relaxed);
            return;
        }

        protocol::QuoteMessage msg;
        std::memcpy(&msg, data, sizeof(msg));

        // Check sequence
        InstrumentId instrument{msg.instrument_id};
        if (!check_sequence(instrument, msg.header.sequence)) {
            // Gap detected - might need recovery
            stats_.sequence_gaps.fetch_add(1, std::memory_order_relaxed);
        }

        // Update order book
        auto& book = book_manager_.get_book(instrument);
        book.update_bid(Price(msg.bid_price), msg.bid_quantity, msg.bid_count);
        book.update_ask(Price(msg.ask_price), msg.ask_quantity, msg.ask_count);

        // Notify subscribers
        auto snapshot = book.snapshot();
        snapshot.receive_time = receive_time;

        for (auto& callback : book_callbacks_) {
            callback(snapshot);
        }
    }

    void process_book_level(const uint8_t* data, size_t length, Timestamp receive_time) {
        if (length < sizeof(protocol::BookLevelMessage)) {
            stats_.parse_errors.fetch_add(1, std::memory_order_relaxed);
            return;
        }

        protocol::BookLevelMessage msg;
        std::memcpy(&msg, data, sizeof(msg));

        InstrumentId instrument{msg.instrument_id};
        check_sequence(instrument, msg.header.sequence);

        auto& book = book_manager_.get_book(instrument);

        Price price(msg.price);
        Quantity qty = (msg.action == 2) ? 0 : msg.quantity; // Delete = 0 qty

        if (msg.side == 0) {
            book.update_bid(price, qty, msg.order_count);
        } else {
            book.update_ask(price, qty, msg.order_count);
        }

        // Notify subscribers
        auto snapshot = book.snapshot();
        snapshot.receive_time = receive_time;

        for (auto& callback : book_callbacks_) {
            callback(snapshot);
        }
    }

    void process_trade(const uint8_t* data, size_t length, Timestamp receive_time) {
        if (length < sizeof(protocol::TradeMessage)) {
            stats_.parse_errors.fetch_add(1, std::memory_order_relaxed);
            return;
        }

        protocol::TradeMessage msg;
        std::memcpy(&msg, data, sizeof(msg));

        InstrumentId instrument{msg.instrument_id};
        check_sequence(instrument, msg.header.sequence);

        // Apply trade to book (remove liquidity)
        auto& book = book_manager_.get_book(instrument);
        Side aggressor = msg.aggressor_side == 0 ? Side::BUY : Side::SELL;
        book.apply_trade(aggressor, Price(msg.price), msg.quantity);

        // Create trade event
        Trade trade;
        trade.instrument = instrument;
        trade.trade_id = msg.trade_id;
        trade.price = Price(msg.price);
        trade.quantity = msg.quantity;
        trade.aggressor_side = aggressor;
        trade.exchange_time = Timestamp(msg.header.timestamp_ns);
        trade.receive_time = receive_time;

        // Notify subscribers
        for (auto& callback : trade_callbacks_) {
            callback(trade);
        }
    }

    void process_status(const uint8_t* data, size_t length) {
        if (length < sizeof(protocol::StatusMessage)) {
            stats_.parse_errors.fetch_add(1, std::memory_order_relaxed);
            return;
        }

        protocol::StatusMessage msg;
        std::memcpy(&msg, data, sizeof(msg));

        InstrumentId instrument{msg.instrument_id};

        // If trading halted, clear the book
        if (msg.trading_status == 0) {
            auto* book = book_manager_.try_get_book(instrument);
            if (book) {
                book->clear();
            }
        }

        // Notify subscribers
        for (auto& callback : status_callbacks_) {
            callback(instrument, msg.trading_status);
        }
    }

    //=========================================================================
    // Sequence Tracking
    //=========================================================================

    bool check_sequence(InstrumentId instrument, uint64_t sequence) {
        auto it = last_sequence_.find(instrument);
        if (it == last_sequence_.end()) {
            // First message for this instrument
            last_sequence_[instrument] = sequence;
            return true;
        }

        uint64_t expected = it->second + 1;
        if (sequence != expected) {
            // Gap detected
            it->second = sequence;
            return false;
        }

        it->second = sequence;
        return true;
    }

private:
    OrderBookManager& book_manager_;
    VenueId venue_id_;
    std::atomic<bool> running_;

    // Sequence tracking per instrument
    std::unordered_map<InstrumentId, uint64_t> last_sequence_;

    // Subscribers
    std::vector<BookUpdateCallback> book_callbacks_;
    std::vector<TradeCallback> trade_callbacks_;
    std::vector<StatusCallback> status_callbacks_;

    // Statistics
    FeedStatistics stats_;
};

//=============================================================================
// Market Data Aggregator
//=============================================================================

/**
 * @brief Aggregates market data from multiple feeds
 * 
 * In production, you might receive the same instrument from multiple
 * venues. The aggregator provides a unified view.
 */
class MarketDataAggregator {
public:
    explicit MarketDataAggregator(OrderBookManager& book_manager) : book_manager_(book_manager) {}

    /**
     * @brief Add a feed handler
     */
    void add_handler(std::unique_ptr<MarketDataHandler> handler) {
        handlers_.push_back(std::move(handler));
    }

    /**
     * @brief Start all handlers
     */
    void start() {
        for (auto& handler : handlers_) {
            handler->start();
        }
    }

    /**
     * @brief Stop all handlers
     */
    void stop() {
        for (auto& handler : handlers_) {
            handler->stop();
        }
    }

    /**
     * @brief Get aggregated statistics
     */
    void aggregated_stats(FeedStatistics& result) const {
        result.reset();

        for (const auto& handler : handlers_) {
            const auto& s = handler->statistics();
            result.messages_received += s.messages_received.load();
            result.messages_processed += s.messages_processed.load();
            result.bytes_received += s.bytes_received.load();
            result.parse_errors += s.parse_errors.load();
            result.sequence_gaps += s.sequence_gaps.load();
        }
    }

    size_t handler_count() const { return handlers_.size(); }

private:
    // Held for venue-aware aggregation that routes consolidated books back into
    // the shared manager; not yet exercised by the current handler set.
    [[maybe_unused]] OrderBookManager& book_manager_;
    std::vector<std::unique_ptr<MarketDataHandler>> handlers_;
};

} // namespace trading

#endif // TRADING_MARKET_DATA_HPP
