#pragma once
/**
 * @file signal_publisher.hpp
 * @brief Signal distribution and subscription management
 * 
 * Manages the fan-out of signals to consumers:
 * - Multiple subscriber support
 * - Filtering by instrument/signal type
 * - Batching for efficiency
 * - Back-pressure handling
 */

#ifndef TRADING_SIGNALS_SIGNAL_PUBLISHER_HPP
#define TRADING_SIGNALS_SIGNAL_PUBLISHER_HPP

#include "signal_combiner.hpp"
#include "feature_hub.hpp"
#include <functional>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <queue>
#include <mutex>
#include <atomic>
#include <memory>

namespace trading::signals {

//=============================================================================
// Signal Event
//=============================================================================

/// Event type
enum class SignalEventType : uint8_t {
    SIGNAL_UPDATE = 0,  // Signal value changed
    SIGNAL_STALE = 1,   // Signal became stale
    FEATURE_UPDATE = 2, // Underlying feature changed
    BATCH_COMPLETE = 3, // Batch of signals complete
};

/// Signal event for publishing
struct SignalEvent {
    SignalEventType type = SignalEventType::SIGNAL_UPDATE;
    uint64_t instrument_id = 0;
    std::string signal_name;
    CombinedSignal signal;
    Timestamp timestamp;
    uint64_t sequence = 0;
};

//=============================================================================
// Subscription
//=============================================================================

/// Subscription filter
struct SubscriptionFilter {
    std::unordered_set<uint64_t> instruments;        // Empty = all
    std::unordered_set<std::string> signal_names;    // Empty = all
    std::unordered_set<SignalEventType> event_types; // Empty = all
    double min_strength = 0.0;                       // Minimum signal strength
    bool only_direction_changes = false;             // Only when direction changes

    bool matches(const SignalEvent& event) const {
        // Check instrument
        if (!instruments.empty() && instruments.find(event.instrument_id) == instruments.end()) {
            return false;
        }

        // Check signal name
        if (!signal_names.empty() && signal_names.find(event.signal_name) == signal_names.end()) {
            return false;
        }

        // Check event type
        if (!event_types.empty() && event_types.find(event.type) == event_types.end()) {
            return false;
        }

        // Check strength
        if (event.signal.strength < min_strength) {
            return false;
        }

        return true;
    }
};

/// Subscription handle
using SubscriptionId = uint64_t;

/// Subscription callback
using SignalCallback = std::function<void(const SignalEvent&)>;

/// Subscription info
struct Subscription {
    SubscriptionId id = 0;
    std::string name;
    SignalCallback callback;
    SubscriptionFilter filter;
    bool enabled = true;

    std::atomic<uint64_t> events_received{0};
    std::atomic<uint64_t> events_filtered{0};
};

//=============================================================================
// Signal Publisher
//=============================================================================

class SignalPublisher {
public:
    SignalPublisher() = default;

    /// Subscribe to signals
    SubscriptionId subscribe(const std::string& name, SignalCallback callback,
                             const SubscriptionFilter& filter = {}) {
        std::lock_guard<std::mutex> lock(mutex_);

        auto sub = std::make_shared<Subscription>();
        sub->id = ++next_sub_id_;
        sub->name = name;
        sub->callback = std::move(callback);
        sub->filter = filter;
        sub->enabled = true;

        subscriptions_[sub->id] = sub;
        return sub->id;
    }

    /// Subscribe to specific instruments
    SubscriptionId subscribe_instruments(const std::string& name,
                                         const std::vector<uint64_t>& instruments,
                                         SignalCallback callback) {
        SubscriptionFilter filter;
        filter.instruments.insert(instruments.begin(), instruments.end());
        return subscribe(name, std::move(callback), filter);
    }

    /// Subscribe to specific signal
    SubscriptionId subscribe_signal(const std::string& name, const std::string& signal_name,
                                    SignalCallback callback) {
        SubscriptionFilter filter;
        filter.signal_names.insert(signal_name);
        return subscribe(name, std::move(callback), filter);
    }

    /// Unsubscribe
    bool unsubscribe(SubscriptionId id) {
        std::lock_guard<std::mutex> lock(mutex_);
        return subscriptions_.erase(id) > 0;
    }

    /// Enable/disable subscription
    void set_enabled(SubscriptionId id, bool enabled) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = subscriptions_.find(id);
        if (it != subscriptions_.end()) {
            it->second->enabled = enabled;
        }
    }

    /// Publish a signal
    void publish(const CombinedSignal& signal, const std::string& signal_name = "combined") {
        SignalEvent event;
        event.type = SignalEventType::SIGNAL_UPDATE;
        event.instrument_id = signal.instrument_id;
        event.signal_name = signal_name;
        event.signal = signal;
        event.timestamp = now();
        event.sequence = ++sequence_;

        dispatch(event);
    }

    /// Publish multiple signals as batch
    void publish_batch(const std::vector<CombinedSignal>& signals,
                       const std::string& signal_name = "combined") {
        for (const auto& sig : signals) {
            publish(sig, signal_name);
        }

        // Send batch complete event
        SignalEvent batch_event;
        batch_event.type = SignalEventType::BATCH_COMPLETE;
        batch_event.timestamp = now();
        batch_event.sequence = ++sequence_;

        dispatch(batch_event);

        stats_.batches_published++;
    }

    /// Publish stale notification
    void publish_stale(uint64_t instrument_id, const std::string& signal_name) {
        SignalEvent event;
        event.type = SignalEventType::SIGNAL_STALE;
        event.instrument_id = instrument_id;
        event.signal_name = signal_name;
        event.timestamp = now();
        event.sequence = ++sequence_;

        dispatch(event);
    }

    /// Get subscription count
    size_t subscription_count() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return subscriptions_.size();
    }

    /// Get subscription info
    std::vector<std::pair<SubscriptionId, std::string>> list_subscriptions() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::pair<SubscriptionId, std::string>> result;
        for (const auto& [id, sub] : subscriptions_) {
            result.emplace_back(id, sub->name);
        }
        return result;
    }

    /// Statistics
    struct Stats {
        std::atomic<uint64_t> events_published{0};
        std::atomic<uint64_t> events_delivered{0};
        std::atomic<uint64_t> events_filtered{0};
        std::atomic<uint64_t> batches_published{0};
    };

    const Stats& stats() const { return stats_; }

private:
    void dispatch(const SignalEvent& event) {
        std::vector<std::shared_ptr<Subscription>> active_subs;

        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (const auto& [_, sub] : subscriptions_) {
                if (sub->enabled) {
                    active_subs.push_back(sub);
                }
            }
        }

        stats_.events_published++;

        for (const auto& sub : active_subs) {
            if (sub->filter.matches(event)) {
                sub->callback(event);
                sub->events_received++;
                stats_.events_delivered++;
            } else {
                sub->events_filtered++;
                stats_.events_filtered++;
            }
        }
    }

    mutable std::mutex mutex_;
    std::unordered_map<SubscriptionId, std::shared_ptr<Subscription>> subscriptions_;
    std::atomic<SubscriptionId> next_sub_id_{0};
    std::atomic<uint64_t> sequence_{0};
    Stats stats_;
};

//=============================================================================
// Signal Router
//=============================================================================

/// Routes signals to different publishers based on rules
class SignalRouter {
public:
    /// Add a route
    void add_route(const std::string& route_name, std::shared_ptr<SignalPublisher> publisher,
                   const SubscriptionFilter& filter = {}) {
        Route route;
        route.name = route_name;
        route.publisher = publisher;
        route.filter = filter;
        routes_.push_back(route);
    }

    /// Route a signal to appropriate publishers
    void route(const CombinedSignal& signal, const std::string& signal_name = "combined") {
        SignalEvent event;
        event.type = SignalEventType::SIGNAL_UPDATE;
        event.instrument_id = signal.instrument_id;
        event.signal_name = signal_name;
        event.signal = signal;
        event.timestamp = now();

        for (auto& route : routes_) {
            if (route.filter.matches(event)) {
                route.publisher->publish(signal, signal_name);
                route.events_routed++;
            }
        }
    }

    /// Get route statistics
    std::vector<std::pair<std::string, uint64_t>> get_route_stats() const {
        std::vector<std::pair<std::string, uint64_t>> result;
        for (const auto& route : routes_) {
            result.emplace_back(route.name, route.events_routed);
        }
        return result;
    }

private:
    struct Route {
        std::string name;
        std::shared_ptr<SignalPublisher> publisher;
        SubscriptionFilter filter;
        uint64_t events_routed = 0;
    };

    std::vector<Route> routes_;
};

//=============================================================================
// Buffered Publisher
//=============================================================================

/// Publisher with buffering for back-pressure handling
class BufferedPublisher {
public:
    explicit BufferedPublisher(std::shared_ptr<SignalPublisher> downstream,
                               size_t buffer_size = 10000)
        : downstream_(downstream), max_buffer_size_(buffer_size) {}

    /// Queue a signal for publishing
    bool enqueue(const CombinedSignal& signal, const std::string& name = "combined") {
        std::lock_guard<std::mutex> lock(mutex_);

        if (buffer_.size() >= max_buffer_size_) {
            stats_.dropped++;
            return false;
        }

        buffer_.push({signal, name});
        stats_.enqueued++;
        return true;
    }

    /// Flush buffer to downstream
    size_t flush() {
        std::vector<std::pair<CombinedSignal, std::string>> to_publish;

        {
            std::lock_guard<std::mutex> lock(mutex_);
            while (!buffer_.empty()) {
                to_publish.push_back(buffer_.front());
                buffer_.pop();
            }
        }

        for (const auto& [signal, name] : to_publish) {
            downstream_->publish(signal, name);
        }

        stats_.flushed += to_publish.size();
        return to_publish.size();
    }

    /// Get buffer size
    size_t buffer_size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return buffer_.size();
    }

    struct Stats {
        std::atomic<uint64_t> enqueued{0};
        std::atomic<uint64_t> flushed{0};
        std::atomic<uint64_t> dropped{0};
    };

    const Stats& stats() const { return stats_; }

private:
    std::shared_ptr<SignalPublisher> downstream_;
    mutable std::mutex mutex_;
    std::queue<std::pair<CombinedSignal, std::string>> buffer_;
    size_t max_buffer_size_;
    Stats stats_;
};

} // namespace trading::signals

#endif // TRADING_SIGNALS_SIGNAL_PUBLISHER_HPP
