#pragma once

/**
 * @file gateway.hpp
 * @brief Exchange Gateway - Network connectivity to exchanges
 */

#ifndef TRADING_GATEWAY_HPP
#define TRADING_GATEWAY_HPP

#include "types.hpp"
#include "lockfree.hpp"

#include <string>
#include <vector>
#include <memory>
#include <atomic>
#include <thread>
#include <chrono>
#include <queue>
#include <mutex>
#include <condition_variable>
#include <functional>
#include <unordered_map>

namespace trading {

//=============================================================================
// Gateway Configuration
//=============================================================================

struct GatewayConfig {
    std::string name;
    std::string host;
    uint16_t port;
    VenueId venue_id;

    uint32_t connect_timeout_ms = 5000;
    uint32_t heartbeat_interval_ms = 1000;
    uint32_t reconnect_delay_ms = 1000;
    uint32_t max_reconnect_attempts = 10;
    uint32_t max_messages_per_second = 100;
    uint32_t max_orders_per_second = 50;

    std::string username;
    std::string password;
};

//=============================================================================
// Gateway State
//=============================================================================

enum class GatewayState : uint8_t {
    DISCONNECTED = 0,
    CONNECTING = 1,
    CONNECTED = 2,
    LOGGING_IN = 3,
    LOGGED_IN = 4,
    DISCONNECTING = 5,
    ERROR = 6
};

constexpr const char* to_string(GatewayState state) {
    switch (state) {
    case GatewayState::DISCONNECTED:
        return "DISCONNECTED";
    case GatewayState::CONNECTING:
        return "CONNECTING";
    case GatewayState::CONNECTED:
        return "CONNECTED";
    case GatewayState::LOGGING_IN:
        return "LOGGING_IN";
    case GatewayState::LOGGED_IN:
        return "LOGGED_IN";
    case GatewayState::DISCONNECTING:
        return "DISCONNECTING";
    case GatewayState::ERROR:
        return "ERROR";
    default:
        return "UNKNOWN";
    }
}

//=============================================================================
// Gateway Statistics
//=============================================================================

struct GatewayStats {
    std::atomic<uint64_t> messages_sent{0};
    std::atomic<uint64_t> messages_received{0};
    std::atomic<uint64_t> bytes_sent{0};
    std::atomic<uint64_t> bytes_received{0};
    std::atomic<uint64_t> orders_sent{0};
    std::atomic<uint64_t> cancels_sent{0};
    std::atomic<uint64_t> heartbeats_sent{0};
    std::atomic<uint64_t> reconnect_count{0};
    std::atomic<uint64_t> throttle_count{0};
    std::atomic<int64_t> last_rtt_us{0};

    void reset() {
        messages_sent = messages_received = bytes_sent = bytes_received = 0;
        orders_sent = cancels_sent = heartbeats_sent = reconnect_count = throttle_count = 0;
        last_rtt_us = 0;
    }
};

//=============================================================================
// Rate Limiter
//=============================================================================

class RateLimiter {
public:
    explicit RateLimiter(uint32_t max_per_second)
        : max_per_second_(max_per_second), window_start_(std::chrono::steady_clock::now()),
          count_(0) {}

    bool try_acquire() {
        auto now_time = std::chrono::steady_clock::now();
        auto elapsed =
            std::chrono::duration_cast<std::chrono::seconds>(now_time - window_start_).count();

        if (elapsed >= 1) {
            window_start_ = now_time;
            count_ = 0;
        }

        if (count_ >= max_per_second_) return false;
        ++count_;
        return true;
    }

private:
    uint32_t max_per_second_;
    std::chrono::steady_clock::time_point window_start_;
    uint32_t count_;
};

//=============================================================================
// Outbound Message
//=============================================================================

struct OutboundMessage {
    enum class Type : uint8_t { NEW_ORDER, CANCEL_ORDER, MODIFY_ORDER, HEARTBEAT };

    Type type;
    Order order;
    OrderId cancel_id;
    Timestamp queued_at;
};

//=============================================================================
// Exchange Gateway
//=============================================================================

class ExchangeGateway {
public:
    using StateCallback = std::function<void(GatewayState, GatewayState)>;
    using OrderAckCallback = std::function<void(OrderId, ExchangeOrderId)>;
    using FillCallback = std::function<void(OrderId, Price, Quantity, uint64_t)>;
    using CancelCallback = std::function<void(OrderId)>;
    using RejectCallback = std::function<void(OrderId, uint32_t, const std::string&)>;

    explicit ExchangeGateway(const GatewayConfig& config)
        : config_(config), state_(GatewayState::DISCONNECTED),
          message_limiter_(config.max_messages_per_second),
          order_limiter_(config.max_orders_per_second), should_run_(false), next_sequence_(1) {}

    ~ExchangeGateway() { stop(); }

    void start() {
        if (should_run_.exchange(true)) return;
        send_thread_ = std::thread(&ExchangeGateway::send_loop, this);
        set_state(GatewayState::LOGGED_IN); // Simulated instant connect
    }

    void stop() {
        should_run_.store(false);
        send_cv_.notify_all();
        if (send_thread_.joinable()) send_thread_.join();
        set_state(GatewayState::DISCONNECTED);
    }

    bool send_order(const Order& order) {
        if (state_.load() != GatewayState::LOGGED_IN) return false;
        if (!order_limiter_.try_acquire()) {
            stats_.throttle_count.fetch_add(1);
            return false;
        }

        OutboundMessage msg;
        msg.type = OutboundMessage::Type::NEW_ORDER;
        msg.order = order;
        msg.queued_at = now();
        return enqueue_message(msg);
    }

    bool send_cancel(OrderId order_id) {
        if (state_.load() != GatewayState::LOGGED_IN) return false;
        if (!order_limiter_.try_acquire()) {
            stats_.throttle_count.fetch_add(1);
            return false;
        }

        OutboundMessage msg;
        msg.type = OutboundMessage::Type::CANCEL_ORDER;
        msg.cancel_id = order_id;
        msg.queued_at = now();
        return enqueue_message(msg);
    }

    // Callbacks
    void on_state_change(StateCallback cb) { state_callbacks_.push_back(std::move(cb)); }
    void on_order_ack(OrderAckCallback cb) { ack_callbacks_.push_back(std::move(cb)); }
    void on_fill(FillCallback cb) { fill_callbacks_.push_back(std::move(cb)); }
    void on_cancel(CancelCallback cb) { cancel_callbacks_.push_back(std::move(cb)); }
    void on_reject(RejectCallback cb) { reject_callbacks_.push_back(std::move(cb)); }

    // State
    GatewayState state() const { return state_.load(); }
    bool is_connected() const { return state_.load() == GatewayState::LOGGED_IN; }
    const GatewayConfig& config() const { return config_; }
    const GatewayStats& stats() const { return stats_; }
    VenueId venue_id() const { return config_.venue_id; }

    // Simulation helpers
    void simulate_ack(OrderId id, ExchangeOrderId eid) {
        for (auto& cb : ack_callbacks_)
            cb(id, eid);
    }
    void simulate_fill(OrderId id, Price p, Quantity q, uint64_t fid) {
        for (auto& cb : fill_callbacks_)
            cb(id, p, q, fid);
    }
    void simulate_cancel(OrderId id) {
        for (auto& cb : cancel_callbacks_)
            cb(id);
    }
    void simulate_reject(OrderId id, uint32_t code, const std::string& reason) {
        for (auto& cb : reject_callbacks_)
            cb(id, code, reason);
    }

private:
    bool enqueue_message(const OutboundMessage& msg) {
        std::lock_guard<std::mutex> lock(send_mutex_);
        if (send_queue_.size() >= 10000) return false;
        send_queue_.push(msg);
        send_cv_.notify_one();
        return true;
    }

    void send_loop() {
        while (should_run_.load()) {
            OutboundMessage msg;
            {
                std::unique_lock<std::mutex> lock(send_mutex_);
                send_cv_.wait_for(lock, std::chrono::milliseconds(100),
                                  [this] { return !send_queue_.empty() || !should_run_.load(); });
                if (!should_run_.load()) break;
                if (send_queue_.empty()) continue;
                msg = send_queue_.front();
                send_queue_.pop();
            }

            if (!message_limiter_.try_acquire()) {
                stats_.throttle_count.fetch_add(1);
                std::lock_guard<std::mutex> lock(send_mutex_);
                send_queue_.push(msg);
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }

            process_outbound(msg);
        }
    }

    void process_outbound(const OutboundMessage& msg) {
        switch (msg.type) {
        case OutboundMessage::Type::NEW_ORDER:
            stats_.orders_sent.fetch_add(1);
            simulate_ack(msg.order.id, ExchangeOrderId{next_sequence_++});
            break;
        case OutboundMessage::Type::CANCEL_ORDER:
            stats_.cancels_sent.fetch_add(1);
            simulate_cancel(msg.cancel_id);
            break;
        default:
            break;
        }
        stats_.messages_sent.fetch_add(1);
    }

    void set_state(GatewayState new_state) {
        GatewayState old = state_.exchange(new_state);
        if (old != new_state) {
            for (auto& cb : state_callbacks_)
                cb(old, new_state);
        }
    }

private:
    GatewayConfig config_;
    std::atomic<GatewayState> state_;
    RateLimiter message_limiter_;
    RateLimiter order_limiter_;

    std::atomic<bool> should_run_;
    std::thread send_thread_;

    std::mutex send_mutex_;
    std::condition_variable send_cv_;
    std::queue<OutboundMessage> send_queue_;

    std::atomic<uint64_t> next_sequence_;
    GatewayStats stats_;

    std::vector<StateCallback> state_callbacks_;
    std::vector<OrderAckCallback> ack_callbacks_;
    std::vector<FillCallback> fill_callbacks_;
    std::vector<CancelCallback> cancel_callbacks_;
    std::vector<RejectCallback> reject_callbacks_;
};

//=============================================================================
// Gateway Manager
//=============================================================================

class GatewayManager {
public:
    void add_gateway(std::unique_ptr<ExchangeGateway> gw) {
        auto venue = gw->venue_id();
        gateways_[venue] = std::move(gw);
    }

    ExchangeGateway* get_gateway(VenueId venue) {
        auto it = gateways_.find(venue);
        return it != gateways_.end() ? it->second.get() : nullptr;
    }

    void start_all() {
        for (auto& [_, gw] : gateways_)
            gw->start();
    }
    void stop_all() {
        for (auto& [_, gw] : gateways_)
            gw->stop();
    }
    size_t size() const { return gateways_.size(); }

private:
    std::unordered_map<VenueId, std::unique_ptr<ExchangeGateway>> gateways_;
};

} // namespace trading

#endif // TRADING_GATEWAY_HPP
