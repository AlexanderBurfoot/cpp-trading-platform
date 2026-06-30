#pragma once

#ifndef TRADING_EXECUTION_ENGINE_HPP
#define TRADING_EXECUTION_ENGINE_HPP

#include "execution_types.hpp"
#include "algo_strategies.hpp"
#include "../order_manager.hpp"

#include <unordered_map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <functional>
#include <atomic>

namespace trading::execution {

class ExecutionEngine {
public:
    using AlgoCallback = std::function<void(const AlgoOrder&)>;
    using SliceCallback = std::function<void(const AlgoSlice&)>;

    struct Config {
        double tick_interval_ms = 100.0;
        bool auto_start = true;
    };

    explicit ExecutionEngine(OrderManager* om = nullptr) : order_manager_(om) {}
    ExecutionEngine(OrderManager* om, const Config& c) : order_manager_(om), config_(c) {}

    void start() { enabled_ = true; }
    void stop() { enabled_ = false; }
    bool is_enabled() const { return enabled_.load(); }

    AlgoOrderId submit_algo(const AlgoRequest& request) {
        if (!enabled_.load()) return AlgoOrderId{};
        std::unique_lock lock(mutex_);

        AlgoOrder order;
        order.id = AlgoOrderId{next_algo_id_++};
        order.type = request.type;
        order.params = request.params;
        order.instrument = request.instrument;
        order.side = request.side;
        order.total_quantity = request.quantity;
        order.state = AlgoState::PENDING;
        order.created_at = now();

        orders_[order.id] = order;
        strategies_[order.id] = create_strategy(request.type);
        strategies_[order.id]->initialize(orders_[order.id]);
        stats_.algos_started.fetch_add(1);

        if (config_.auto_start) start_algo_internal(order.id);
        for (auto& cb : algo_callbacks_)
            cb(orders_[order.id]);
        return order.id;
    }

    bool start_algo(AlgoOrderId id) {
        std::unique_lock lock(mutex_);
        return start_algo_internal(id);
    }

    bool pause_algo(AlgoOrderId id) {
        std::unique_lock lock(mutex_);
        auto it = orders_.find(id);
        if (it == orders_.end() || it->second.state != AlgoState::ACTIVE) return false;
        it->second.state = AlgoState::PAUSED;
        for (auto& cb : algo_callbacks_)
            cb(it->second);
        return true;
    }

    bool resume_algo(AlgoOrderId id) {
        std::unique_lock lock(mutex_);
        auto it = orders_.find(id);
        if (it == orders_.end() || it->second.state != AlgoState::PAUSED) return false;
        it->second.state = AlgoState::ACTIVE;
        for (auto& cb : algo_callbacks_)
            cb(it->second);
        return true;
    }

    bool cancel_algo(AlgoOrderId id) {
        std::unique_lock lock(mutex_);
        auto it = orders_.find(id);
        if (it == orders_.end() || it->second.is_complete()) return false;
        it->second.state = AlgoState::CANCELLED;
        it->second.completed_at = now();
        cancel_working_slices(id);
        stats_.algos_cancelled.fetch_add(1);
        if (it->second.filled_quantity > 0) stats_.record_slippage(it->second.slippage_bps());
        for (auto& cb : algo_callbacks_)
            cb(it->second);
        return true;
    }

    void on_market_data(InstrumentId instrument, const MarketSnapshot& market) {
        if (!enabled_.load()) return;
        std::unique_lock lock(mutex_);

        for (auto& [id, order] : orders_) {
            if (order.instrument != instrument || !order.is_active()) continue;
            if (!order.params.in_window()) {
                if (order.params.end_time.count() && now() > order.params.end_time) {
                    order.state = AlgoState::EXPIRED;
                    order.completed_at = now();
                    if (order.filled_quantity > 0) stats_.record_slippage(order.slippage_bps());
                    for (auto& cb : algo_callbacks_)
                        cb(order);
                }
                continue;
            }
            if (!order.arrival_price.is_valid()) order.arrival_price = market.mid();

            auto strat_it = strategies_.find(id);
            if (strat_it == strategies_.end()) continue;
            AlgoSlice slice = strat_it->second->calculate_slice(order, market);
            if (slice.quantity > 0) send_slice(order, slice);
        }
    }

    void on_fill(OrderId order_id, Quantity qty, Price price) {
        std::unique_lock lock(mutex_);
        auto slice_it = working_slices_.find(order_id);
        if (slice_it == working_slices_.end()) return;

        AlgoOrderId algo_id = slice_it->second;
        auto order_it = orders_.find(algo_id);
        if (order_it == orders_.end()) return;

        order_it->second.record_fill(qty, price);
        order_it->second.slices_filled++;
        stats_.slices_filled.fetch_add(1);

        auto strat_it = strategies_.find(algo_id);
        if (strat_it != strategies_.end()) {
            if (auto* ice = dynamic_cast<IcebergStrategy*>(strat_it->second.get()))
                ice->on_fill(qty);
        }
        if (order_it->second.is_complete()) {
            stats_.algos_completed.fetch_add(1);
            stats_.record_slippage(order_it->second.slippage_bps());
            working_slices_.erase(order_id);
        }
        for (auto& cb : algo_callbacks_)
            cb(order_it->second);
    }

    void on_cancel(OrderId order_id) {
        std::unique_lock lock(mutex_);
        auto it = working_slices_.find(order_id);
        if (it == working_slices_.end()) return;
        auto order_it = orders_.find(it->second);
        if (order_it != orders_.end()) order_it->second.open_quantity = 0;
        working_slices_.erase(it);
    }

    std::optional<AlgoOrder> get_order(AlgoOrderId id) const {
        std::shared_lock lock(mutex_);
        auto it = orders_.find(id);
        return (it != orders_.end()) ? std::optional{it->second} : std::nullopt;
    }

    std::vector<AlgoOrder> get_active_orders() const {
        std::shared_lock lock(mutex_);
        std::vector<AlgoOrder> result;
        for (const auto& [_, o] : orders_)
            if (o.is_active()) result.push_back(o);
        return result;
    }

    void on_algo_update(AlgoCallback cb) {
        std::unique_lock lock(mutex_);
        algo_callbacks_.push_back(std::move(cb));
    }
    void on_slice_sent(SliceCallback cb) {
        std::unique_lock lock(mutex_);
        slice_callbacks_.push_back(std::move(cb));
    }

    const ExecutionStats& stats() const { return stats_; }

private:
    bool start_algo_internal(AlgoOrderId id) {
        auto it = orders_.find(id);
        if (it == orders_.end() || it->second.state != AlgoState::PENDING) return false;
        it->second.state = AlgoState::ACTIVE;
        it->second.started_at = now();
        for (auto& cb : algo_callbacks_)
            cb(it->second);
        return true;
    }

    std::unique_ptr<IAlgoStrategy> create_strategy(AlgoType type) {
        switch (type) {
        case AlgoType::TWAP:
            return std::make_unique<TWAPStrategy>();
        case AlgoType::VWAP:
            return std::make_unique<VWAPStrategy>();
        case AlgoType::POV:
            return std::make_unique<POVStrategy>();
        case AlgoType::IS:
            return std::make_unique<ISStrategy>();
        case AlgoType::ICEBERG:
            return std::make_unique<IcebergStrategy>();
        case AlgoType::SNIPER:
            return std::make_unique<SniperStrategy>();
        }
        return std::make_unique<TWAPStrategy>();
    }

    void send_slice(AlgoOrder& order, AlgoSlice& slice) {
        slice.sent_at = now();
        slice.is_sent = true;
        order.slices_sent++;
        stats_.slices_sent.fetch_add(1);
        for (auto& cb : slice_callbacks_)
            cb(slice);

        if (!order_manager_) {
            order.record_fill(slice.quantity, slice.price);
            stats_.slices_filled.fetch_add(1);
            return;
        }
        NewOrderRequest req;
        req.instrument = order.instrument;
        req.side = order.side;
        req.type = slice.type;
        req.tif = slice.tif;
        req.price = slice.price;
        req.quantity = slice.quantity;
        auto result = order_manager_->submit_order(req);
        if (result.success) {
            slice.order_id = result.order_id;
            working_slices_[result.order_id] = order.id;
            order.open_quantity += slice.quantity;
        }
    }

    void cancel_working_slices(AlgoOrderId algo_id) {
        if (!order_manager_) return;
        std::vector<OrderId> to_cancel;
        for (const auto& [oid, pid] : working_slices_)
            if (pid == algo_id) to_cancel.push_back(oid);
        for (OrderId id : to_cancel) {
            order_manager_->cancel_order({id});
            working_slices_.erase(id);
        }
    }

    OrderManager* order_manager_ = nullptr;
    Config config_;
    mutable std::shared_mutex mutex_;
    std::unordered_map<AlgoOrderId, AlgoOrder> orders_;
    std::unordered_map<AlgoOrderId, std::unique_ptr<IAlgoStrategy>> strategies_;
    std::unordered_map<OrderId, AlgoOrderId> working_slices_;
    std::vector<AlgoCallback> algo_callbacks_;
    std::vector<SliceCallback> slice_callbacks_;
    std::atomic<bool> enabled_{false};
    std::atomic<uint64_t> next_algo_id_{1};
    ExecutionStats stats_;
};

} // namespace trading::execution

#endif // TRADING_EXECUTION_ENGINE_HPP
