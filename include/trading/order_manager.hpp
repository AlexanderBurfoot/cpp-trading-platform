#pragma once

/**
 * @file order_manager.hpp
 * @brief Order Management System (OMS)
 * 
 * The OMS is responsible for:
 * 1. Order lifecycle management (create, modify, cancel)
 * 2. Order state machine (tracking status transitions)
 * 3. Position tracking
 * 4. Integration with risk checks
 * 5. Routing orders to exchanges
 */

#ifndef TRADING_ORDER_MANAGER_HPP
#define TRADING_ORDER_MANAGER_HPP

#include "types.hpp"
#include "lockfree.hpp"

#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <mutex>
#include <shared_mutex>
#include <memory>
#include <functional>
#include <atomic>
#include <chrono>
#include <optional>
#include <cstring>

namespace trading {

// Forward declarations
class ExchangeGateway;
class RiskManager;

//=============================================================================
// Order ID Generator
//=============================================================================

class OrderIdGenerator {
public:
    OrderIdGenerator() : last_ms_(0), sequence_(0) {}

    OrderId generate() {
        auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count();

        uint64_t seq;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (now_ms != last_ms_) {
                last_ms_ = now_ms;
                sequence_ = 0;
            }
            seq = sequence_++;
        }

        uint64_t id = (static_cast<uint64_t>(now_ms) << 24) | (seq & 0xFFFFFF);
        return OrderId{id};
    }

private:
    std::mutex mutex_;
    int64_t last_ms_;
    uint64_t sequence_;
};

//=============================================================================
// Order Requests
//=============================================================================

struct NewOrderRequest {
    InstrumentId instrument;
    Side side;
    OrderType type;
    TimeInForce tif;
    Price price;
    Quantity quantity;
    VenueId venue;
    std::string client_order_id;
};

struct CancelOrderRequest {
    OrderId order_id;
};

struct ModifyOrderRequest {
    OrderId order_id;
    std::optional<Price> new_price;
    std::optional<Quantity> new_quantity;
};

struct OrderResult {
    bool success;
    OrderId order_id;
    std::string error_message;
    uint32_t error_code;

    static OrderResult ok(OrderId id) { return {true, id, "", 0}; }
    static OrderResult error(const std::string& msg, uint32_t code = 0) {
        return {false, OrderId{}, msg, code};
    }
};

//=============================================================================
// Position Manager
//=============================================================================

class PositionManager {
public:
    Position get_position(InstrumentId instrument) const {
        std::shared_lock lock(mutex_);
        auto it = positions_.find(instrument);
        if (it == positions_.end()) {
            Position empty;
            empty.instrument = instrument;
            empty.quantity = 0;
            empty.average_price = Price::zero();
            empty.realized_pnl = Price::zero();
            empty.unrealized_pnl = Price::zero();
            return empty;
        }
        return it->second;
    }

    std::vector<Position> all_positions() const {
        std::shared_lock lock(mutex_);
        std::vector<Position> result;
        result.reserve(positions_.size());
        for (const auto& [_, pos] : positions_) {
            result.push_back(pos);
        }
        return result;
    }

    void apply_fill(InstrumentId instrument, Side side, Quantity quantity, Price fill_price) {
        std::unique_lock lock(mutex_);

        auto& pos = positions_[instrument];
        pos.instrument = instrument;
        pos.last_update = now();

        SignedQuantity signed_qty = static_cast<SignedQuantity>(quantity);
        if (side == Side::SELL) signed_qty = -signed_qty;

        SignedQuantity old_qty = pos.quantity;
        SignedQuantity new_qty = old_qty + signed_qty;

        if (old_qty == 0) {
            pos.average_price = fill_price;
        } else if ((old_qty > 0 && signed_qty > 0) || (old_qty < 0 && signed_qty < 0)) {
            int64_t total_cost =
                pos.average_price.ticks() * std::abs(old_qty) + fill_price.ticks() * quantity;
            int64_t total_qty = std::abs(old_qty) + quantity;
            pos.average_price = Price(total_cost / total_qty);
        } else {
            Quantity closed_qty = std::min(static_cast<Quantity>(std::abs(old_qty)), quantity);
            int64_t pnl_per_unit = fill_price.ticks() - pos.average_price.ticks();
            if (old_qty < 0) pnl_per_unit = -pnl_per_unit;
            pos.realized_pnl += Price(pnl_per_unit * static_cast<int64_t>(closed_qty));
            if (std::abs(new_qty) > 0 && ((old_qty > 0) != (new_qty > 0))) {
                pos.average_price = fill_price;
            }
        }
        pos.quantity = new_qty;
    }

    void update_mark(InstrumentId instrument, Price current_price) {
        std::unique_lock lock(mutex_);
        auto it = positions_.find(instrument);
        if (it == positions_.end()) return;
        it->second.unrealized_pnl = it->second.calculate_unrealized(current_price);
        it->second.last_update = now();
    }

    Price total_realized_pnl() const {
        std::shared_lock lock(mutex_);
        Price total = Price::zero();
        for (const auto& [_, pos] : positions_)
            total += pos.realized_pnl;
        return total;
    }

    Price total_unrealized_pnl() const {
        std::shared_lock lock(mutex_);
        Price total = Price::zero();
        for (const auto& [_, pos] : positions_)
            total += pos.unrealized_pnl;
        return total;
    }

    void clear() {
        std::unique_lock lock(mutex_);
        positions_.clear();
    }

private:
    mutable std::shared_mutex mutex_;
    std::unordered_map<InstrumentId, Position> positions_;
};

//=============================================================================
// Order Store
//=============================================================================

class OrderStore {
public:
    void add(const Order& order) {
        std::unique_lock lock(mutex_);
        orders_[order.id] = order;
        orders_by_instrument_[order.instrument].push_back(order.id);
        if (order.is_active()) active_orders_.insert(order.id);
    }

    void update(const Order& order) {
        std::unique_lock lock(mutex_);
        auto it = orders_.find(order.id);
        if (it == orders_.end()) return;
        bool was_active = it->second.is_active();
        it->second = order;
        bool is_now_active = order.is_active();
        if (was_active && !is_now_active)
            active_orders_.erase(order.id);
        else if (!was_active && is_now_active)
            active_orders_.insert(order.id);
    }

    std::optional<Order> get(OrderId id) const {
        std::shared_lock lock(mutex_);
        auto it = orders_.find(id);
        if (it == orders_.end()) return std::nullopt;
        return it->second;
    }

    std::vector<Order> active_orders() const {
        std::shared_lock lock(mutex_);
        std::vector<Order> result;
        result.reserve(active_orders_.size());
        for (const auto& id : active_orders_) {
            auto it = orders_.find(id);
            if (it != orders_.end()) result.push_back(it->second);
        }
        return result;
    }

    std::vector<Order> active_orders_for(InstrumentId instrument) const {
        std::shared_lock lock(mutex_);
        std::vector<Order> result;
        auto it = orders_by_instrument_.find(instrument);
        if (it == orders_by_instrument_.end()) return result;
        for (const auto& id : it->second) {
            auto order_it = orders_.find(id);
            if (order_it != orders_.end() && order_it->second.is_active()) {
                result.push_back(order_it->second);
            }
        }
        return result;
    }

    size_t active_count() const {
        std::shared_lock lock(mutex_);
        return active_orders_.size();
    }

    size_t total_count() const {
        std::shared_lock lock(mutex_);
        return orders_.size();
    }

private:
    mutable std::shared_mutex mutex_;
    std::unordered_map<OrderId, Order> orders_;
    std::unordered_map<InstrumentId, std::vector<OrderId>> orders_by_instrument_;
    std::unordered_set<OrderId> active_orders_;
};

//=============================================================================
// Order Manager Statistics
//=============================================================================

struct OrderManagerStats {
    std::atomic<uint64_t> orders_submitted{0};
    std::atomic<uint64_t> orders_acknowledged{0};
    std::atomic<uint64_t> orders_filled{0};
    std::atomic<uint64_t> orders_partially_filled{0};
    std::atomic<uint64_t> orders_cancelled{0};
    std::atomic<uint64_t> orders_rejected{0};
    std::atomic<uint64_t> cancel_requests{0};
    std::atomic<uint64_t> modify_requests{0};
    std::atomic<uint64_t> risk_rejections{0};
    std::atomic<uint64_t> validation_errors{0};

    void reset() {
        orders_submitted = orders_acknowledged = orders_filled = 0;
        orders_partially_filled = orders_cancelled = orders_rejected = 0;
        cancel_requests = modify_requests = risk_rejections = validation_errors = 0;
    }
};

//=============================================================================
// Order Manager
//=============================================================================

class OrderManager {
public:
    using EventCallback = std::function<void(const OrderEvent&)>;

    explicit OrderManager(RiskManager* risk_manager = nullptr)
        : risk_manager_(risk_manager), gateway_(nullptr) {}

    void set_gateway(ExchangeGateway* gateway) { gateway_ = gateway; }

    OrderResult submit_order(const NewOrderRequest& request) {
        if (!request.instrument.is_valid()) {
            stats_.validation_errors.fetch_add(1);
            return OrderResult::error("Invalid instrument");
        }
        if (request.quantity == 0) {
            stats_.validation_errors.fetch_add(1);
            return OrderResult::error("Quantity must be positive");
        }
        if (request.type == OrderType::LIMIT && !request.price.is_valid()) {
            stats_.validation_errors.fetch_add(1);
            return OrderResult::error("Limit order requires valid price");
        }

        Order order{};
        order.id = id_generator_.generate();
        order.instrument = request.instrument;
        order.side = request.side;
        order.type = request.type;
        order.tif = request.tif;
        order.price = request.price;
        order.quantity = request.quantity;
        order.filled_quantity = 0;
        order.status = OrderStatus::PENDING_NEW;
        order.venue = request.venue;
        order.created_at = now();
        order.updated_at = order.created_at;

        order_store_.add(order);
        stats_.orders_submitted.fetch_add(1);
        publish_event(OrderEvent::Type::NEW, order);
        return OrderResult::ok(order.id);
    }

    OrderResult cancel_order(const CancelOrderRequest& request) {
        stats_.cancel_requests.fetch_add(1);
        auto order_opt = order_store_.get(request.order_id);
        if (!order_opt) return OrderResult::error("Order not found");

        Order order = *order_opt;
        if (!order.is_active()) return OrderResult::error("Order is not active");
        if (order.status == OrderStatus::PENDING_CANCEL) {
            return OrderResult::error("Order is already pending cancel");
        }

        order.status = OrderStatus::PENDING_CANCEL;
        order.updated_at = now();
        order_store_.update(order);
        return OrderResult::ok(order.id);
    }

    OrderResult modify_order(const ModifyOrderRequest& request) {
        stats_.modify_requests.fetch_add(1);
        auto order_opt = order_store_.get(request.order_id);
        if (!order_opt) return OrderResult::error("Order not found");

        Order order = *order_opt;
        if (!order.is_active()) return OrderResult::error("Order is not active");

        if (request.new_price) order.price = *request.new_price;
        if (request.new_quantity) {
            if (*request.new_quantity <= order.filled_quantity) {
                return OrderResult::error("New quantity must exceed filled quantity");
            }
            order.quantity = *request.new_quantity;
        }
        order.updated_at = now();
        order_store_.update(order);
        return OrderResult::ok(order.id);
    }

    size_t cancel_all(InstrumentId instrument) {
        auto orders = order_store_.active_orders_for(instrument);
        size_t count = 0;
        for (const auto& order : orders) {
            if (cancel_order({order.id}).success) count++;
        }
        return count;
    }

    size_t cancel_all() {
        auto orders = order_store_.active_orders();
        size_t count = 0;
        for (const auto& order : orders) {
            if (cancel_order({order.id}).success) count++;
        }
        return count;
    }

    // Exchange callbacks
    void on_order_ack(OrderId order_id, ExchangeOrderId exchange_id) {
        auto order_opt = order_store_.get(order_id);
        if (!order_opt) return;
        Order order = *order_opt;
        order.exchange_id = exchange_id;
        order.status = OrderStatus::NEW;
        order.updated_at = now();
        order_store_.update(order);
        stats_.orders_acknowledged.fetch_add(1);
        publish_event(OrderEvent::Type::ACKNOWLEDGED, order);
    }

    void on_fill(OrderId order_id, Price fill_price, Quantity fill_qty, uint64_t fill_id) {
        auto order_opt = order_store_.get(order_id);
        if (!order_opt) return;
        Order order = *order_opt;

        order.filled_quantity += fill_qty;
        order.updated_at = now();

        if (order.filled_quantity == fill_qty) {
            order.average_fill_price = fill_price;
        } else {
            int64_t total = order.average_fill_price.ticks() * (order.filled_quantity - fill_qty) +
                            fill_price.ticks() * fill_qty;
            order.average_fill_price = Price(total / order.filled_quantity);
        }

        if (order.filled_quantity >= order.quantity) {
            order.status = OrderStatus::FILLED;
            stats_.orders_filled.fetch_add(1);
        } else {
            order.status = OrderStatus::PARTIALLY_FILLED;
            stats_.orders_partially_filled.fetch_add(1);
        }

        order_store_.update(order);
        position_manager_.apply_fill(order.instrument, order.side, fill_qty, fill_price);

        OrderEvent event;
        event.type = OrderEvent::Type::FILL;
        event.order = order;
        event.fill_price = fill_price;
        event.fill_quantity = fill_qty;
        event.fill_id = fill_id;
        event.timestamp = now();
        for (auto& cb : event_callbacks_)
            cb(event);
    }

    void on_cancel(OrderId order_id) {
        auto order_opt = order_store_.get(order_id);
        if (!order_opt) return;
        Order order = *order_opt;
        order.status = OrderStatus::CANCELLED;
        order.updated_at = now();
        order_store_.update(order);
        stats_.orders_cancelled.fetch_add(1);
        publish_event(OrderEvent::Type::CANCELLED, order);
    }

    void on_reject(OrderId order_id, uint32_t code, const std::string& reason) {
        auto order_opt = order_store_.get(order_id);
        if (!order_opt) return;
        Order order = *order_opt;
        order.status = OrderStatus::REJECTED;
        order.updated_at = now();
        order_store_.update(order);
        stats_.orders_rejected.fetch_add(1);

        OrderEvent event;
        event.type = OrderEvent::Type::REJECTED;
        event.order = order;
        event.reject_code = code;
        std::strncpy(event.reject_reason, reason.c_str(), sizeof(event.reject_reason) - 1);
        event.timestamp = now();
        for (auto& cb : event_callbacks_)
            cb(event);
    }

    void subscribe(EventCallback callback) { event_callbacks_.push_back(std::move(callback)); }

    OrderStore& order_store() { return order_store_; }
    const OrderStore& order_store() const { return order_store_; }
    PositionManager& position_manager() { return position_manager_; }
    const PositionManager& position_manager() const { return position_manager_; }
    const OrderManagerStats& stats() const { return stats_; }

    std::optional<Order> get_order(OrderId id) const { return order_store_.get(id); }
    Position get_position(InstrumentId instrument) const {
        return position_manager_.get_position(instrument);
    }

private:
    void publish_event(OrderEvent::Type type, const Order& order) {
        OrderEvent event;
        event.type = type;
        event.order = order;
        event.timestamp = now();
        for (auto& cb : event_callbacks_)
            cb(event);
    }

    [[maybe_unused]] RiskManager* risk_manager_;
    ExchangeGateway* gateway_;
    OrderIdGenerator id_generator_;
    OrderStore order_store_;
    PositionManager position_manager_;
    std::vector<EventCallback> event_callbacks_;
    OrderManagerStats stats_;
};

} // namespace trading

#endif // TRADING_ORDER_MANAGER_HPP
