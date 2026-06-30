#pragma once

/**
 * @file algo_strategies.hpp
 * @brief Execution algorithm implementations
 */

#ifndef TRADING_EXECUTION_ALGO_STRATEGIES_HPP
#define TRADING_EXECUTION_ALGO_STRATEGIES_HPP

#include "execution_types.hpp"
#include <algorithm>
#include <cmath>
#include <array>

namespace trading::execution {

//=============================================================================
// Base Strategy Interface
//=============================================================================

class IAlgoStrategy {
public:
    virtual ~IAlgoStrategy() = default;
    virtual void initialize(AlgoOrder& order) = 0;
    virtual AlgoSlice calculate_slice(const AlgoOrder& order, const MarketSnapshot& market) = 0;
    virtual AlgoType type() const = 0;
    virtual bool should_continue(const AlgoOrder& order) const {
        return order.is_active() && order.remaining_quantity() > 0;
    }
};

//=============================================================================
// TWAP Strategy
//=============================================================================

class TWAPStrategy : public IAlgoStrategy {
public:
    void initialize(AlgoOrder& order) override {
        double duration = order.params.duration_ms();
        double interval = order.params.slice_interval_ms;

        num_slices_ =
            (duration > 0 && interval > 0) ? std::max(1, static_cast<int>(duration / interval)) : 1;
        slice_qty_ = order.total_quantity / num_slices_;

        if (slice_qty_ < order.params.min_slice_size) {
            slice_qty_ = order.params.min_slice_size;
            num_slices_ = (order.total_quantity + slice_qty_ - 1) / slice_qty_;
        }
        // Backdate by one interval so the first slice is eligible immediately
        // rather than after an initial dead period.
        last_slice_time_ =
            order.params.start_time -
            std::chrono::duration_cast<Timestamp>(
                std::chrono::duration<double, std::milli>(order.params.slice_interval_ms));
    }

    AlgoSlice calculate_slice(const AlgoOrder& order, const MarketSnapshot& market) override {
        AlgoSlice slice;
        slice.parent_id = order.id;
        slice.quantity = 0;

        if (!should_continue(order) || !market.is_valid()) return slice;

        Timestamp current = now();
        if (to_millis(current - last_slice_time_) < order.params.slice_interval_ms) {
            return slice;
        }

        if (order.params.max_spread_bps > 0 && market.spread_bps() > order.params.max_spread_bps) {
            return slice;
        }

        Quantity remaining = order.remaining_quantity();
        Quantity target = std::min(slice_qty_, remaining);
        if (order.params.max_slice_size > 0) target = std::min(target, order.params.max_slice_size);
        target = std::max(target, order.params.min_slice_size);
        target = std::min(target, remaining);

        if (target == 0) return slice;

        slice.quantity = target;
        slice.price = calculate_price(order, market);
        slice.type = OrderType::LIMIT;
        slice.tif =
            (order.params.urgency >= AlgoUrgency::MEDIUM) ? TimeInForce::IOC : TimeInForce::DAY;
        slice.created_at = current;
        last_slice_time_ = current;

        return slice;
    }

    AlgoType type() const override { return AlgoType::TWAP; }

private:
    Price calculate_price(const AlgoOrder& order, const MarketSnapshot& market) {
        switch (order.params.urgency) {
        case AlgoUrgency::PASSIVE:
            return (order.side == Side::BUY) ? market.bid : market.ask;
        case AlgoUrgency::LOW:
            return (order.side == Side::BUY) ? Price(market.bid.ticks() + 1)
                                             : Price(market.ask.ticks() - 1);
        case AlgoUrgency::MEDIUM:
            return market.mid();
        case AlgoUrgency::HIGH:
            return (order.side == Side::BUY) ? Price(market.ask.ticks() - 1)
                                             : Price(market.bid.ticks() + 1);
        case AlgoUrgency::AGGRESSIVE:
            return (order.side == Side::BUY) ? market.ask : market.bid;
        }
        return market.mid();
    }

    int num_slices_ = 1;
    Quantity slice_qty_ = 0;
    Timestamp last_slice_time_;
};

//=============================================================================
// VWAP Strategy
//=============================================================================

class VWAPStrategy : public IAlgoStrategy {
public:
    void initialize(AlgoOrder& order) override {
        schedule_.slices.clear();
        double duration = order.params.duration_ms();

        if (duration <= 0) {
            ScheduledSlice s;
            s.target_time = now();
            s.target_quantity = order.total_quantity;
            schedule_.slices.push_back(s);
            schedule_.total_scheduled = order.total_quantity;
            return;
        }

        // U-shaped volume profile
        constexpr int BUCKETS = 10;
        std::array<double, BUCKETS> profile = {0.15, 0.10, 0.08, 0.07, 0.07,
                                               0.07, 0.08, 0.10, 0.12, 0.16};

        double bucket_ms = duration / BUCKETS;
        Timestamp base = order.params.start_time;
        Quantity allocated = 0;

        for (int i = 0; i < BUCKETS; ++i) {
            Quantity qty = static_cast<Quantity>(order.total_quantity * profile[i]);
            qty = std::min(qty, order.total_quantity - allocated);
            if (qty > 0) {
                ScheduledSlice s;
                s.target_time =
                    base + std::chrono::milliseconds(static_cast<int64_t>(bucket_ms * i));
                s.target_quantity = qty;
                schedule_.slices.push_back(s);
                allocated += qty;
            }
        }

        if (allocated < order.total_quantity && !schedule_.slices.empty()) {
            schedule_.slices.back().target_quantity += (order.total_quantity - allocated);
        }
        schedule_.total_scheduled = order.total_quantity;
    }

    AlgoSlice calculate_slice(const AlgoOrder& order, const MarketSnapshot& market) override {
        AlgoSlice slice;
        slice.parent_id = order.id;
        slice.quantity = 0;

        if (!should_continue(order) || !market.is_valid()) return slice;

        ScheduledSlice* pending = schedule_.next_pending();
        if (!pending) return slice;

        Quantity target = schedule_.target_filled_by_now();
        Quantity behind = (target > order.filled_quantity) ? (target - order.filled_quantity) : 0;
        Quantity qty = pending->target_quantity + behind / 2;

        Quantity remaining = order.remaining_quantity();
        qty = std::min(qty, remaining);
        if (order.params.max_slice_size > 0) qty = std::min(qty, order.params.max_slice_size);
        qty = std::max(qty, order.params.min_slice_size);

        if (qty == 0) return slice;

        pending->is_executed = true;
        slice.quantity = qty;
        slice.price = (order.side == Side::BUY) ? market.ask : market.bid;
        slice.type = OrderType::LIMIT;
        slice.tif = TimeInForce::IOC;
        slice.created_at = now();

        return slice;
    }

    AlgoType type() const override { return AlgoType::VWAP; }

private:
    ExecutionSchedule schedule_;
};

//=============================================================================
// POV Strategy
//=============================================================================

class POVStrategy : public IAlgoStrategy {
public:
    void initialize(AlgoOrder& order) override { cumulative_market_volume_ = 0; }

    AlgoSlice calculate_slice(const AlgoOrder& order, const MarketSnapshot& market) override {
        AlgoSlice slice;
        slice.parent_id = order.id;
        slice.quantity = 0;

        if (!should_continue(order) || !market.is_valid()) return slice;

        cumulative_market_volume_ += market.volume_interval;
        Quantity target =
            static_cast<Quantity>(cumulative_market_volume_ * order.params.participation_rate);

        if (order.filled_quantity >= target) return slice;

        Quantity shortfall = target - order.filled_quantity;
        Quantity remaining = order.remaining_quantity();
        Quantity available = (order.side == Side::BUY) ? market.ask_size : market.bid_size;

        Quantity qty = std::min({shortfall, remaining, available / 2});
        if (order.params.max_slice_size > 0) qty = std::min(qty, order.params.max_slice_size);
        if (qty < order.params.min_slice_size) return slice;

        slice.quantity = qty;
        slice.price = (order.side == Side::BUY) ? market.ask : market.bid;
        slice.type = OrderType::LIMIT;
        slice.tif = TimeInForce::IOC;
        slice.created_at = now();

        return slice;
    }

    AlgoType type() const override { return AlgoType::POV; }

private:
    Quantity cumulative_market_volume_ = 0;
};

//=============================================================================
// Implementation Shortfall Strategy
//=============================================================================

class ISStrategy : public IAlgoStrategy {
public:
    void initialize(AlgoOrder& order) override { initial_price_ = order.arrival_price; }

    AlgoSlice calculate_slice(const AlgoOrder& order, const MarketSnapshot& market) override {
        AlgoSlice slice;
        slice.parent_id = order.id;
        slice.quantity = 0;

        if (!should_continue(order) || !market.is_valid()) return slice;

        double arrival = initial_price_.to_double();
        double current = market.mid().to_double();
        double move_pct = (current - arrival) / arrival * 100.0;

        bool adverse =
            (order.side == Side::BUY && move_pct > 0) || (order.side == Side::SELL && move_pct < 0);
        double urgency = adverse ? std::min(3.0, 1.0 + std::abs(move_pct) * 0.5) : 1.0;

        double time_prog = order.params.window_progress();
        double fill_prog = order.fill_rate();
        if (time_prog > fill_prog + 0.1) urgency *= 1.0 + (time_prog - fill_prog);

        Quantity remaining = order.remaining_quantity();
        double remaining_time = std::max(0.01, 1.0 - time_prog);
        int slices_left = std::max(1, static_cast<int>(remaining_time * order.params.duration_ms() /
                                                       order.params.slice_interval_ms));

        Quantity qty = static_cast<Quantity>((remaining / slices_left) * urgency);
        if (order.params.max_slice_size > 0) qty = std::min(qty, order.params.max_slice_size);
        qty = std::max(qty, order.params.min_slice_size);
        qty = std::min(qty, remaining);

        if (qty == 0) return slice;

        Price price = (urgency > 2.0)   ? ((order.side == Side::BUY) ? market.ask : market.bid)
                      : (urgency > 1.5) ? market.mid()
                                        : ((order.side == Side::BUY) ? market.bid : market.ask);

        slice.quantity = qty;
        slice.price = price;
        slice.type = OrderType::LIMIT;
        slice.tif = (urgency > 1.5) ? TimeInForce::IOC : TimeInForce::DAY;
        slice.created_at = now();

        return slice;
    }

    AlgoType type() const override { return AlgoType::IS; }

private:
    Price initial_price_;
};

//=============================================================================
// Iceberg Strategy
//=============================================================================

class IcebergStrategy : public IAlgoStrategy {
public:
    void initialize(AlgoOrder& order) override {
        display_qty_ = order.params.display_size;
        if (display_qty_ == 0) display_qty_ = std::max(Quantity(1), order.total_quantity / 10);
        current_working_ = 0;
    }

    AlgoSlice calculate_slice(const AlgoOrder& order, const MarketSnapshot& market) override {
        AlgoSlice slice;
        slice.parent_id = order.id;
        slice.quantity = 0;

        if (!should_continue(order) || !market.is_valid()) return slice;
        if (current_working_ >= display_qty_) return slice;

        Quantity remaining = order.remaining_quantity();
        Quantity qty = std::min(display_qty_ - current_working_, remaining);
        if (qty < order.params.min_slice_size) return slice;

        Price price = order.params.limit_price.is_valid()
                          ? order.params.limit_price
                          : ((order.side == Side::BUY) ? market.bid : market.ask);

        slice.quantity = qty;
        slice.price = price;
        slice.type = OrderType::LIMIT;
        slice.tif = TimeInForce::DAY;
        slice.created_at = now();
        current_working_ += qty;

        return slice;
    }

    void on_fill(Quantity filled) {
        current_working_ = (filled <= current_working_) ? current_working_ - filled : 0;
    }

    AlgoType type() const override { return AlgoType::ICEBERG; }

private:
    Quantity display_qty_ = 0;
    Quantity current_working_ = 0;
};

//=============================================================================
// Sniper Strategy
//=============================================================================

class SniperStrategy : public IAlgoStrategy {
public:
    void initialize(AlgoOrder& /*order*/) override {}

    AlgoSlice calculate_slice(const AlgoOrder& order, const MarketSnapshot& market) override {
        AlgoSlice slice;
        slice.parent_id = order.id;
        slice.quantity = 0;

        if (!should_continue(order) || !market.is_valid()) return slice;

        Quantity available = (order.side == Side::BUY) ? market.ask_size : market.bid_size;
        Quantity min_target =
            std::max(order.params.min_slice_size, order.remaining_quantity() / 10);

        if (available < min_target) return slice;
        if (order.params.max_spread_bps > 0 && market.spread_bps() > order.params.max_spread_bps)
            return slice;

        Quantity qty = std::min(available, order.remaining_quantity());
        if (order.params.max_slice_size > 0) qty = std::min(qty, order.params.max_slice_size);
        if (qty < order.params.min_slice_size) return slice;

        slice.quantity = qty;
        slice.price = (order.side == Side::BUY) ? market.ask : market.bid;
        slice.type = OrderType::LIMIT;
        slice.tif = TimeInForce::IOC;
        slice.created_at = now();

        return slice;
    }

    AlgoType type() const override { return AlgoType::SNIPER; }
};

} // namespace trading::execution

#endif // TRADING_EXECUTION_ALGO_STRATEGIES_HPP
