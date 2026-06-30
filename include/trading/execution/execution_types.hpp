#pragma once

/**
 * @file execution_types.hpp
 * @brief Core types for execution algorithms
 * 
 * Defines structures for:
 * - AlgoOrder: Parent order to be executed algorithmically
 * - AlgoSlice: Child order slice
 * - ExecutionSchedule: Time-based execution plan
 * - ExecutionState: Real-time algo state
 */

#ifndef TRADING_EXECUTION_TYPES_HPP
#define TRADING_EXECUTION_TYPES_HPP

#include "../types.hpp"
#include <vector>
#include <string>
#include <chrono>
#include <cmath>

namespace trading::execution {

//=============================================================================
// Algorithm Type
//=============================================================================

enum class AlgoType : uint8_t {
    TWAP = 0,    ///< Time-Weighted Average Price
    VWAP = 1,    ///< Volume-Weighted Average Price
    POV = 2,     ///< Percentage of Volume
    IS = 3,      ///< Implementation Shortfall
    ICEBERG = 4, ///< Iceberg / Reserve
    SNIPER = 5,  ///< Liquidity seeking
};

enum class AlgoUrgency : uint8_t {
    PASSIVE = 0,
    LOW = 1,
    MEDIUM = 2,
    HIGH = 3,
    AGGRESSIVE = 4,
};

enum class AlgoState : uint8_t {
    PENDING = 0,
    ACTIVE = 1,
    PAUSED = 2,
    COMPLETED = 3,
    CANCELLED = 4,
    EXPIRED = 5,
    FAILED = 6,
};

//=============================================================================
// Algo Order ID
//=============================================================================

struct AlgoOrderId {
    uint64_t value = 0;

    constexpr AlgoOrderId() = default;
    constexpr explicit AlgoOrderId(uint64_t v) : value(v) {}

    constexpr bool is_valid() const { return value != 0; }
    constexpr bool operator==(const AlgoOrderId& other) const { return value == other.value; }
    constexpr bool operator!=(const AlgoOrderId& other) const { return value != other.value; }
};

} // namespace trading::execution

template<> struct std::hash<trading::execution::AlgoOrderId> {
    size_t operator()(const trading::execution::AlgoOrderId& id) const {
        return std::hash<uint64_t>()(id.value);
    }
};

namespace trading::execution {

//=============================================================================
// Algo Parameters
//=============================================================================

struct AlgoParams {
    Timestamp start_time{}; ///< Defaults to 0 (unset); duration_ms() treats 0 as no window
    Timestamp end_time{};   ///< Defaults to 0 (unset)
    Price limit_price;
    AlgoUrgency urgency = AlgoUrgency::MEDIUM;
    double participation_rate = 0.10; ///< For POV: target % of volume
    Quantity min_slice_size = 1;
    Quantity max_slice_size = 0;
    double max_spread_bps = 0.0;
    Quantity display_size = 0; ///< For iceberg
    double slice_interval_ms = 1000.0;

    double duration_ms() const {
        if (!start_time.count() || !end_time.count()) return 0.0;
        return to_millis(end_time - start_time);
    }

    bool in_window() const {
        Timestamp current = now();
        bool after_start = !start_time.count() || current >= start_time;
        bool before_end = !end_time.count() || current <= end_time;
        return after_start && before_end;
    }

    double window_progress() const {
        if (!start_time.count() || !end_time.count()) return 0.0;
        Timestamp current = now();
        if (current <= start_time) return 0.0;
        if (current >= end_time) return 1.0;
        return to_millis(current - start_time) / to_millis(end_time - start_time);
    }
};

//=============================================================================
// Algo Order (Parent)
//=============================================================================

struct AlgoOrder {
    AlgoOrderId id;
    AlgoType type;
    AlgoParams params;
    InstrumentId instrument;
    Side side;
    Quantity total_quantity;

    AlgoState state = AlgoState::PENDING;
    Quantity filled_quantity = 0;
    Quantity open_quantity = 0;
    double avg_fill_price = 0.0;
    double total_value = 0.0;

    Price arrival_price;
    Price decision_price;

    Timestamp created_at;
    Timestamp started_at;
    Timestamp completed_at;

    uint64_t slices_sent = 0;
    uint64_t slices_filled = 0;

    Quantity remaining_quantity() const { return total_quantity - filled_quantity; }
    bool is_complete() const {
        return state == AlgoState::COMPLETED || state == AlgoState::CANCELLED ||
               state == AlgoState::EXPIRED || state == AlgoState::FAILED;
    }
    bool is_active() const { return state == AlgoState::ACTIVE; }
    double fill_rate() const {
        return total_quantity ? static_cast<double>(filled_quantity) / total_quantity : 0.0;
    }
    double vwap() const { return filled_quantity ? total_value / filled_quantity : 0.0; }

    double slippage_bps() const {
        if (!arrival_price.is_valid() || !filled_quantity) return 0.0;
        double arrival = arrival_price.to_double();
        double executed = vwap();
        if (side == Side::BUY) return (executed - arrival) / arrival * 10000.0;
        return (arrival - executed) / arrival * 10000.0;
    }

    void record_fill(Quantity qty, Price price) {
        total_value += price.to_double() * qty;
        filled_quantity += qty;
        avg_fill_price = vwap();
        if (filled_quantity >= total_quantity) {
            state = AlgoState::COMPLETED;
            completed_at = now();
        }
    }
};

//=============================================================================
// Algo Slice (Child Order)
//=============================================================================

struct AlgoSlice {
    AlgoOrderId parent_id;
    OrderId order_id;
    Quantity quantity;
    Price price;
    OrderType type = OrderType::LIMIT;
    TimeInForce tif = TimeInForce::IOC;

    bool is_sent = false;
    bool is_filled = false;
    bool is_cancelled = false;
    Quantity filled_qty = 0;
    Price fill_price;

    Timestamp created_at;
    Timestamp sent_at;

    bool is_complete() const { return is_filled || is_cancelled; }
    Quantity remaining() const { return quantity - filled_qty; }
};

//=============================================================================
// Execution Schedule
//=============================================================================

struct ScheduledSlice {
    Timestamp target_time;
    Quantity target_quantity;
    double target_participation = 0.0;
    bool is_executed = false;
};

struct ExecutionSchedule {
    std::vector<ScheduledSlice> slices;
    Quantity total_scheduled = 0;

    ScheduledSlice* next_pending() {
        for (auto& slice : slices) {
            if (!slice.is_executed && now() >= slice.target_time) return &slice;
        }
        return nullptr;
    }

    Quantity target_filled_by_now() const {
        Quantity target = 0;
        Timestamp current = now();
        for (const auto& slice : slices) {
            if (current >= slice.target_time) target += slice.target_quantity;
        }
        return target;
    }

    bool is_behind(Quantity filled) const { return filled < target_filled_by_now(); }
};

//=============================================================================
// Market Snapshot
//=============================================================================

struct MarketSnapshot {
    Price bid;
    Price ask;
    Quantity bid_size;
    Quantity ask_size;
    Price last_trade;
    Quantity volume_interval = 0;
    Timestamp timestamp;

    Price mid() const {
        if (!bid.is_valid() || !ask.is_valid()) return Price{};
        return Price((bid.ticks() + ask.ticks()) / 2);
    }
    Price spread() const {
        if (!bid.is_valid() || !ask.is_valid()) return Price{};
        return ask - bid;
    }
    double spread_bps() const {
        Price m = mid();
        if (!m.is_valid()) return 0.0;
        return spread().to_double() / m.to_double() * 10000.0;
    }
    bool is_valid() const { return bid.is_valid() && ask.is_valid() && bid < ask; }
};

//=============================================================================
// Statistics
//=============================================================================

struct ExecutionStats {
    std::atomic<uint64_t> algos_started{0};
    std::atomic<uint64_t> algos_completed{0};
    std::atomic<uint64_t> algos_cancelled{0};
    std::atomic<uint64_t> slices_sent{0};
    std::atomic<uint64_t> slices_filled{0};
    std::atomic<int64_t> total_slippage_bps_x100{0};
    std::atomic<uint64_t> slippage_samples{0};

    void record_slippage(double bps) {
        total_slippage_bps_x100.fetch_add(static_cast<int64_t>(bps * 100));
        slippage_samples.fetch_add(1);
    }
    double avg_slippage_bps() const {
        uint64_t n = slippage_samples.load();
        return n ? static_cast<double>(total_slippage_bps_x100.load()) / n / 100.0 : 0.0;
    }
};

//=============================================================================
// Algo Request
//=============================================================================

struct AlgoRequest {
    AlgoType type;
    InstrumentId instrument;
    Side side;
    Quantity quantity;
    AlgoParams params;
    std::string client_order_id;
};

} // namespace trading::execution

#endif // TRADING_EXECUTION_TYPES_HPP
