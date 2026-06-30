#pragma once

/**
 * @file order_book.hpp
 * @brief High-performance order book implementation
 * 
 * The order book is the core data structure in a trading system. It maintains
 * the current state of bids (buy orders) and asks (sell orders) for an instrument.
 * 
 * Design goals:
 * - O(1) access to best bid/ask (most common operation)
 * - O(log n) updates (less frequent)
 * - Cache-friendly memory layout
 * - Thread-safe reads without locking (using SeqLock)
 * 
 * This implementation uses a sorted map for simplicity. Production systems
 * might use custom data structures optimized for typical order book patterns.
 */

#ifndef TRADING_ORDER_BOOK_HPP
#define TRADING_ORDER_BOOK_HPP

#include "types.hpp"
#include "lockfree.hpp"

#include <map>
#include <vector>
#include <mutex>
#include <shared_mutex>
#include <algorithm>
#include <functional>
#include <optional>

namespace trading {

//=============================================================================
// Price Level
//=============================================================================

/**
 * @brief Aggregated orders at a single price
 */
struct PriceLevel {
    Price price;
    Quantity total_quantity;
    uint32_t order_count;
    Timestamp last_update;

    PriceLevel() noexcept : price(0), total_quantity(0), order_count(0), last_update(0) {}

    PriceLevel(Price p, Quantity q, uint32_t count = 1) noexcept
        : price(p), total_quantity(q), order_count(count), last_update(now()) {}

    bool is_empty() const noexcept { return total_quantity == 0; }
};

//=============================================================================
// Order Book (Full Depth)
//=============================================================================

/**
 * @brief Full-depth order book for a single instrument
 * 
 * Maintains all price levels, not just top-of-book.
 * Thread-safe for concurrent read access.
 */
class OrderBook {
public:
    /// Callback for book updates
    using UpdateCallback = std::function<void(const OrderBookSnapshot&)>;

    explicit OrderBook(InstrumentId instrument) noexcept
        : instrument_(instrument), sequence_(0), last_update_(Timestamp(0)) {}

    //=========================================================================
    // Update Operations (writer thread only)
    //=========================================================================

    /**
     * @brief Update or add a bid level
     * @param price Price level
     * @param quantity Total quantity at this price (0 to remove)
     * @param order_count Number of orders (optional)
     */
    void update_bid(Price price, Quantity quantity, uint32_t order_count = 1) {
        std::unique_lock lock(mutex_);

        if (quantity == 0) {
            bids_.erase(price);
        } else {
            bids_[price] = PriceLevel(price, quantity, order_count);
        }

        ++sequence_;
        last_update_ = now();

        // Update cached snapshot
        update_snapshot_unlocked();
    }

    /**
     * @brief Update or add an ask level
     */
    void update_ask(Price price, Quantity quantity, uint32_t order_count = 1) {
        std::unique_lock lock(mutex_);

        if (quantity == 0) {
            asks_.erase(price);
        } else {
            asks_[price] = PriceLevel(price, quantity, order_count);
        }

        ++sequence_;
        last_update_ = now();

        update_snapshot_unlocked();
    }

    /**
     * @brief Apply a batch of updates atomically
     */
    struct BookUpdate {
        Price price;
        Quantity quantity;
        uint32_t order_count;
        Side side;
    };

    void apply_updates(const std::vector<BookUpdate>& updates) {
        std::unique_lock lock(mutex_);

        for (const auto& update : updates) {
            auto& book = (update.side == Side::BUY) ? bids_ : asks_;

            if (update.quantity == 0) {
                book.erase(update.price);
            } else {
                book[update.price] = PriceLevel(update.price, update.quantity, update.order_count);
            }
        }

        ++sequence_;
        last_update_ = now();

        update_snapshot_unlocked();
    }

    /**
     * @brief Clear entire book (e.g., on trading halt)
     */
    void clear() {
        std::unique_lock lock(mutex_);
        bids_.clear();
        asks_.clear();
        ++sequence_;
        last_update_ = now();
        update_snapshot_unlocked();
    }

    /**
     * @brief Apply a trade (remove liquidity)
     * @param side Aggressor side
     * @param price Trade price
     * @param quantity Trade quantity
     */
    void apply_trade(Side side, Price price, Quantity quantity) {
        std::unique_lock lock(mutex_);

        // Trade removes liquidity from the opposite side
        auto& book = (side == Side::BUY) ? asks_ : bids_;

        auto it = book.find(price);
        if (it != book.end()) {
            if (it->second.total_quantity <= quantity) {
                book.erase(it);
            } else {
                it->second.total_quantity -= quantity;
                if (it->second.order_count > 0) {
                    // Estimate: reduce order count proportionally
                }
            }
        }

        ++sequence_;
        last_update_ = now();
        update_snapshot_unlocked();
    }

    //=========================================================================
    // Read Operations (thread-safe)
    //=========================================================================

    /**
     * @brief Get current snapshot (lock-free read)
     */
    OrderBookSnapshot snapshot() const { return cached_snapshot_.read(); }

    /**
     * @brief Get best bid
     */
    std::optional<PriceLevel> best_bid() const {
        std::shared_lock lock(mutex_);
        if (bids_.empty()) return std::nullopt;
        return bids_.rbegin()->second; // Highest price
    }

    /**
     * @brief Get best ask
     */
    std::optional<PriceLevel> best_ask() const {
        std::shared_lock lock(mutex_);
        if (asks_.empty()) return std::nullopt;
        return asks_.begin()->second; // Lowest price
    }

    /**
     * @brief Get mid price
     */
    std::optional<Price> mid_price() const {
        std::shared_lock lock(mutex_);
        if (bids_.empty() || asks_.empty()) return std::nullopt;

        int64_t bid = bids_.rbegin()->second.price.ticks();
        int64_t ask = asks_.begin()->second.price.ticks();
        return Price((bid + ask) / 2);
    }

    /**
     * @brief Get spread in ticks
     */
    std::optional<int64_t> spread_ticks() const {
        std::shared_lock lock(mutex_);
        if (bids_.empty() || asks_.empty()) return std::nullopt;

        int64_t bid = bids_.rbegin()->second.price.ticks();
        int64_t ask = asks_.begin()->second.price.ticks();
        return ask - bid;
    }

    /**
     * @brief Check if book is valid (not crossed)
     */
    bool is_valid() const {
        std::shared_lock lock(mutex_);
        if (bids_.empty() || asks_.empty()) return false;
        return bids_.rbegin()->second.price < asks_.begin()->second.price;
    }

    /**
     * @brief Check if book is crossed
     */
    bool is_crossed() const {
        std::shared_lock lock(mutex_);
        if (bids_.empty() || asks_.empty()) return false;
        return bids_.rbegin()->second.price >= asks_.begin()->second.price;
    }

    //=========================================================================
    // Analytics
    //=========================================================================

    /**
     * @brief Calculate order book imbalance
     * 
     * Imbalance = (bid_qty - ask_qty) / (bid_qty + ask_qty)
     * Range: -1 (all asks) to +1 (all bids)
     * 
     * @param levels Number of levels to consider
     */
    double imbalance(size_t levels = 5) const {
        std::shared_lock lock(mutex_);

        Quantity bid_qty = 0;
        Quantity ask_qty = 0;

        size_t count = 0;
        for (auto it = bids_.rbegin(); it != bids_.rend() && count < levels; ++it, ++count) {
            bid_qty += it->second.total_quantity;
        }

        count = 0;
        for (auto it = asks_.begin(); it != asks_.end() && count < levels; ++it, ++count) {
            ask_qty += it->second.total_quantity;
        }

        if (bid_qty + ask_qty == 0) return 0.0;

        return static_cast<double>(static_cast<int64_t>(bid_qty) - static_cast<int64_t>(ask_qty)) /
               static_cast<double>(bid_qty + ask_qty);
    }

    /**
     * @brief Calculate VWAP for a hypothetical buy
     * @param quantity Amount to buy
     * @return Weighted average price, or nullopt if not enough liquidity
     */
    std::optional<Price> vwap_buy(Quantity quantity) const {
        std::shared_lock lock(mutex_);

        if (asks_.empty()) return std::nullopt;

        Quantity remaining = quantity;
        int64_t total_value = 0;

        for (const auto& [price, level] : asks_) {
            Quantity take = std::min(remaining, level.total_quantity);
            total_value += price.ticks() * static_cast<int64_t>(take);
            remaining -= take;

            if (remaining == 0) {
                return Price(total_value / static_cast<int64_t>(quantity));
            }
        }

        return std::nullopt; // Not enough liquidity
    }

    /**
     * @brief Calculate VWAP for a hypothetical sell
     */
    std::optional<Price> vwap_sell(Quantity quantity) const {
        std::shared_lock lock(mutex_);

        if (bids_.empty()) return std::nullopt;

        Quantity remaining = quantity;
        int64_t total_value = 0;

        for (auto it = bids_.rbegin(); it != bids_.rend(); ++it) {
            Quantity take = std::min(remaining, it->second.total_quantity);
            total_value += it->second.price.ticks() * static_cast<int64_t>(take);
            remaining -= take;

            if (remaining == 0) {
                return Price(total_value / static_cast<int64_t>(quantity));
            }
        }

        return std::nullopt;
    }

    /**
     * @brief Get depth (total quantity) within price range
     */
    Quantity bid_depth(int64_t max_ticks_from_best) const {
        std::shared_lock lock(mutex_);

        if (bids_.empty()) return 0;

        Price best = bids_.rbegin()->second.price;
        Price threshold(best.ticks() - max_ticks_from_best);

        Quantity total = 0;
        for (auto it = bids_.rbegin(); it != bids_.rend(); ++it) {
            if (it->second.price < threshold) break;
            total += it->second.total_quantity;
        }

        return total;
    }

    Quantity ask_depth(int64_t max_ticks_from_best) const {
        std::shared_lock lock(mutex_);

        if (asks_.empty()) return 0;

        Price best = asks_.begin()->second.price;
        Price threshold(best.ticks() + max_ticks_from_best);

        Quantity total = 0;
        for (const auto& [price, level] : asks_) {
            if (price > threshold) break;
            total += level.total_quantity;
        }

        return total;
    }

    //=========================================================================
    // Metadata
    //=========================================================================

    InstrumentId instrument() const noexcept { return instrument_; }
    uint64_t sequence() const noexcept { return sequence_.load(std::memory_order_acquire); }
    Timestamp last_update() const noexcept { return last_update_.load(std::memory_order_acquire); }

    size_t bid_level_count() const {
        std::shared_lock lock(mutex_);
        return bids_.size();
    }

    size_t ask_level_count() const {
        std::shared_lock lock(mutex_);
        return asks_.size();
    }

private:
    void update_snapshot_unlocked() {
        OrderBookSnapshot snap;
        snap.instrument = instrument_;
        snap.exchange_time = last_update_;
        snap.receive_time = now();
        snap.sequence = sequence_;
        snap.bid_count = 0;
        snap.ask_count = 0;
        snap.flags = 0;

        // Copy top bid levels (highest first)
        size_t i = 0;
        for (auto it = bids_.rbegin(); it != bids_.rend() && i < MAX_BOOK_LEVELS; ++it, ++i) {
            snap.bids[i] =
                BookLevel(it->second.price, it->second.total_quantity, it->second.order_count);
            snap.bid_count++;
        }

        // Copy top ask levels (lowest first)
        i = 0;
        for (auto it = asks_.begin(); it != asks_.end() && i < MAX_BOOK_LEVELS; ++it, ++i) {
            snap.asks[i] =
                BookLevel(it->second.price, it->second.total_quantity, it->second.order_count);
            snap.ask_count++;
        }

        cached_snapshot_.write(snap);
    }

private:
    const InstrumentId instrument_;

    // Price -> Level maps (bids sorted ascending, asks sorted ascending)
    // Use rbegin() for best bid, begin() for best ask
    std::map<Price, PriceLevel> bids_;
    std::map<Price, PriceLevel> asks_;

    std::atomic<uint64_t> sequence_;
    std::atomic<Timestamp> last_update_;

    // For thread-safe reads
    mutable std::shared_mutex mutex_;
    SeqLock<OrderBookSnapshot> cached_snapshot_;
};

//=============================================================================
// Order Book Manager
//=============================================================================

/**
 * @brief Manages order books for multiple instruments
 */
class OrderBookManager {
public:
    /**
     * @brief Get or create order book for instrument
     */
    OrderBook& get_book(InstrumentId instrument) {
        std::unique_lock lock(mutex_);

        auto it = books_.find(instrument);
        if (it == books_.end()) {
            auto [new_it, _] =
                books_.emplace(std::piecewise_construct, std::forward_as_tuple(instrument),
                               std::forward_as_tuple(instrument));
            return new_it->second;
        }
        return it->second;
    }

    /**
     * @brief Get order book if it exists
     */
    OrderBook* try_get_book(InstrumentId instrument) {
        std::shared_lock lock(mutex_);

        auto it = books_.find(instrument);
        if (it == books_.end()) return nullptr;
        return &it->second;
    }

    /**
     * @brief Get all instrument IDs
     */
    std::vector<InstrumentId> instruments() const {
        std::shared_lock lock(mutex_);

        std::vector<InstrumentId> result;
        result.reserve(books_.size());
        for (const auto& [id, _] : books_) {
            result.push_back(id);
        }
        return result;
    }

    /**
     * @brief Get snapshots for all instruments
     */
    std::vector<OrderBookSnapshot> all_snapshots() const {
        std::shared_lock lock(mutex_);

        std::vector<OrderBookSnapshot> result;
        result.reserve(books_.size());
        for (const auto& [_, book] : books_) {
            result.push_back(book.snapshot());
        }
        return result;
    }

    size_t size() const {
        std::shared_lock lock(mutex_);
        return books_.size();
    }

private:
    mutable std::shared_mutex mutex_;
    std::unordered_map<InstrumentId, OrderBook> books_;
};

} // namespace trading

#endif // TRADING_ORDER_BOOK_HPP
