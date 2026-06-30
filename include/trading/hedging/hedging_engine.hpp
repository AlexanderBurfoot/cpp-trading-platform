#pragma once

/**
 * @file hedging_engine.hpp
 * @brief Main Hedging Engine
 * 
 * The Hedging Engine is responsible for:
 * 1. Aggregating exposure across positions
 * 2. Monitoring exposure vs targets/limits
 * 3. Deciding when to hedge
 * 4. Executing hedge orders through Order Manager
 * 
 * Architecture:
 * 
 *   Quoting Engine ──► Position Updates ──► Hedging Engine
 *   Pricing Engine ──► Greeks Updates  ──►      │
 *                                               ▼
 *                                       Hedge Calculator
 *                                               │
 *                                               ▼
 *                                        Order Manager
 */

#ifndef TRADING_HEDGING_ENGINE_HPP
#define TRADING_HEDGING_ENGINE_HPP

#include "hedging_types.hpp"
#include "hedge_calculator.hpp"
#include "../order_manager.hpp"
#include "../pricing/pricing_engine.hpp"

#include <unordered_map>
#include <mutex>
#include <shared_mutex>
#include <functional>
#include <atomic>
#include <optional>

namespace trading::hedging {

/**
 * @brief Main Hedging Engine
 */
class HedgingEngine {
public:
    using HedgeCallback = std::function<void(const HedgeDecision&)>;
    using ExposureCallback = std::function<void(InstrumentId, const Exposure&)>;

    struct Config {
        double check_interval_ms;     ///< Minimum time between hedge checks
        double min_hedge_interval_ms; ///< Minimum time between hedges
        bool auto_hedge;              ///< Automatically execute hedges
        bool aggregate_by_underlying; ///< Aggregate options by underlying

        Config()
            : check_interval_ms(100.0), min_hedge_interval_ms(1000.0), auto_hedge(true),
              aggregate_by_underlying(true) {}
    };

    explicit HedgingEngine(OrderManager* order_manager = nullptr)
        : order_manager_(order_manager), config_(), enabled_(false) {}

    HedgingEngine(OrderManager* order_manager, const Config& config)
        : order_manager_(order_manager), config_(config), enabled_(false) {}

    //=========================================================================
    // Configuration
    //=========================================================================

    /**
     * @brief Configure hedging for an underlying
     */
    void configure_underlying(InstrumentId underlying, const HedgeTarget& target,
                              HedgeMode mode = HedgeMode::DELTA_ONLY) {
        std::unique_lock lock(mutex_);

        auto& state = states_[underlying];
        state.underlying = underlying;
        state.target = target;
        state.mode = mode;
    }

    /**
     * @brief Add a hedge instrument
     */
    void add_hedge_instrument(const HedgeInstrument& instrument) {
        std::unique_lock lock(mutex_);
        calculator_.add_hedge_instrument(instrument);
    }

    /**
     * @brief Update hedge target
     */
    void update_target(InstrumentId underlying, const HedgeTarget& target) {
        std::unique_lock lock(mutex_);
        auto it = states_.find(underlying);
        if (it != states_.end()) {
            it->second.target = target;
        }
    }

    /**
     * @brief Set hedge mode for underlying
     */
    void set_mode(InstrumentId underlying, HedgeMode mode) {
        std::unique_lock lock(mutex_);
        auto it = states_.find(underlying);
        if (it != states_.end()) {
            it->second.mode = mode;
        }
    }

    //=========================================================================
    // Engine Control
    //=========================================================================

    void start() { enabled_.store(true); }

    void stop() {
        enabled_.store(false);
        // Could cancel pending hedge orders here
    }

    bool is_enabled() const { return enabled_.load(); }

    void set_enabled(InstrumentId underlying, bool enabled) {
        std::unique_lock lock(mutex_);
        auto it = states_.find(underlying);
        if (it != states_.end()) {
            it->second.hedging_enabled = enabled;
        }
    }

    //=========================================================================
    // Position/Exposure Updates
    //=========================================================================

    /**
     * @brief Update position for a linear instrument (stock, future)
     */
    void update_position(InstrumentId instrument, InstrumentId underlying, SignedQuantity position,
                         Price price) {
        if (!enabled_.load()) return;

        std::unique_lock lock(mutex_);
        stats_.exposure_updates.fetch_add(1);

        auto it = states_.find(underlying);
        if (it == states_.end()) return;

        auto& state = it->second;

        // For linear products, delta = position
        state.current_exposure.net_position = position;
        state.current_exposure.delta = static_cast<double>(position);
        state.current_exposure.underlying_price = price;
        state.current_exposure.notional = std::abs(position) * price.to_double();
        state.current_exposure.compute_dollar_greeks();
        state.current_exposure.computed_at = now();
        state.last_exposure_update = now();

        // Check if hedge needed
        check_and_hedge(state);

        // Notify subscribers
        for (auto& cb : exposure_callbacks_) {
            cb(underlying, state.current_exposure);
        }
    }

    /**
     * @brief Update exposure from options Greeks
     */
    void update_greeks(InstrumentId underlying, const pricing::PortfolioGreeks& greeks,
                       Price underlying_price) {
        if (!enabled_.load()) return;

        std::unique_lock lock(mutex_);
        stats_.exposure_updates.fetch_add(1);

        auto it = states_.find(underlying);
        if (it == states_.end()) return;

        auto& state = it->second;

        // Update from portfolio Greeks
        state.current_exposure.delta = greeks.delta();
        state.current_exposure.gamma = greeks.gamma();
        state.current_exposure.vega = greeks.vega();
        state.current_exposure.theta = greeks.theta();
        state.current_exposure.underlying_price = underlying_price;
        state.current_exposure.compute_dollar_greeks();
        state.current_exposure.computed_at = now();
        state.last_exposure_update = now();

        // Check if hedge needed
        check_and_hedge(state);

        // Notify subscribers
        for (auto& cb : exposure_callbacks_) {
            cb(underlying, state.current_exposure);
        }
    }

    /**
     * @brief Directly set exposure (for testing or external calculation)
     */
    void set_exposure(InstrumentId underlying, const Exposure& exposure) {
        if (!enabled_.load()) return;

        std::unique_lock lock(mutex_);
        stats_.exposure_updates.fetch_add(1);

        auto it = states_.find(underlying);
        if (it == states_.end()) return;

        auto& state = it->second;
        state.current_exposure = exposure;
        state.last_exposure_update = now();

        check_and_hedge(state);
    }

    //=========================================================================
    // Manual Hedge Control
    //=========================================================================

    /**
     * @brief Force a hedge check (bypass timing restrictions)
     */
    void force_hedge_check(InstrumentId underlying) {
        std::unique_lock lock(mutex_);

        auto it = states_.find(underlying);
        if (it == states_.end()) return;

        check_and_hedge(it->second, true);
    }

    /**
     * @brief Execute a specific hedge decision
     */
    void execute_hedge(const HedgeDecision& decision) {
        if (!decision.should_hedge || decision.orders.empty()) return;

        std::unique_lock lock(mutex_);
        execute_hedge_orders(decision.orders);
    }

    /**
     * @brief Cancel all pending hedge orders for an underlying
     */
    void cancel_hedges(InstrumentId underlying) {
        std::unique_lock lock(mutex_);

        auto it = states_.find(underlying);
        if (it == states_.end()) return;

        auto& state = it->second;

        if (order_manager_) {
            for (const auto& order : state.pending_orders) {
                if (order.order_id.is_valid()) {
                    order_manager_->cancel_order({order.order_id});
                }
            }
        }

        state.pending_orders.clear();
    }

    //=========================================================================
    // Order Events
    //=========================================================================

    void on_order_fill(OrderId order_id, Quantity qty, Price price) {
        std::unique_lock lock(mutex_);

        // Find which state has this order
        for (auto& [underlying, state] : states_) {
            for (auto it = state.pending_orders.begin(); it != state.pending_orders.end(); ++it) {
                if (it->order_id == order_id) {
                    state.hedges_executed++;
                    state.total_hedge_quantity += qty;
                    state.pending_orders.erase(it);
                    stats_.hedges_executed.fetch_add(1);
                    return;
                }
            }
        }
    }

    void on_order_cancel(OrderId order_id) {
        std::unique_lock lock(mutex_);

        for (auto& [underlying, state] : states_) {
            for (auto it = state.pending_orders.begin(); it != state.pending_orders.end(); ++it) {
                if (it->order_id == order_id) {
                    state.pending_orders.erase(it);
                    return;
                }
            }
        }
    }

    //=========================================================================
    // State Access
    //=========================================================================

    std::optional<HedgeState> get_state(InstrumentId underlying) const {
        std::shared_lock lock(mutex_);
        auto it = states_.find(underlying);
        if (it == states_.end()) return std::nullopt;
        return it->second;
    }

    std::optional<Exposure> get_exposure(InstrumentId underlying) const {
        std::shared_lock lock(mutex_);
        auto it = states_.find(underlying);
        if (it == states_.end()) return std::nullopt;
        return it->second.current_exposure;
    }

    std::vector<HedgeState> get_all_states() const {
        std::shared_lock lock(mutex_);
        std::vector<HedgeState> result;
        for (const auto& [_, state] : states_) {
            result.push_back(state);
        }
        return result;
    }

    /**
     * @brief Get total exposure across all underlyings
     */
    Exposure get_total_exposure() const {
        std::shared_lock lock(mutex_);
        Exposure total;
        for (const auto& [_, state] : states_) {
            total += state.current_exposure;
        }
        return total;
    }

    //=========================================================================
    // Subscriptions
    //=========================================================================

    void on_hedge(HedgeCallback callback) {
        std::unique_lock lock(mutex_);
        hedge_callbacks_.push_back(std::move(callback));
    }

    void on_exposure_change(ExposureCallback callback) {
        std::unique_lock lock(mutex_);
        exposure_callbacks_.push_back(std::move(callback));
    }

    //=========================================================================
    // Statistics
    //=========================================================================

    const HedgingStats& stats() const { return stats_; }
    const Config& config() const { return config_; }
    HedgeCalculator& calculator() { return calculator_; }

private:
    void check_and_hedge(HedgeState& state, bool force = false) {
        stats_.hedge_checks.fetch_add(1);

        // Check timing (unless forced)
        if (!force) {
            double elapsed = to_millis(now() - state.last_hedge_time);
            if (elapsed < config_.min_hedge_interval_ms) {
                return;
            }
        }

        if (!state.needs_hedge()) {
            state.is_hedged = true;
            state.hedges_skipped++;
            stats_.hedges_skipped.fetch_add(1);
            return;
        }

        state.is_hedged = false;

        // The engine tracks the latest underlying price rather than a full L2
        // book, so synthesize a tight two-sided book around it for hedge pricing.
        // (An empty book makes calculate_hedge_price fall back to price-0 market
        // orders, losing the limit prices a hedge should quote.)
        OrderBookSnapshot book;
        const Price ref_price = state.current_exposure.underlying_price;
        if (ref_price.is_valid()) {
            int64_t half_ticks = ref_price.ticks() / 10000; // ~1bp half-spread
            if (half_ticks < 1) half_ticks = 1;
            book.instrument = state.underlying;
            book.bid_count = 1;
            book.ask_count = 1;
            book.bids[0] = BookLevel(Price(ref_price.ticks() - half_ticks), 1);
            book.asks[0] = BookLevel(Price(ref_price.ticks() + half_ticks), 1);
            book.receive_time = now();
        }
        HedgeDecision decision = calculator_.calculate(state, book);

        if (!decision.should_hedge) {
            state.hedges_skipped++;
            stats_.hedges_skipped.fetch_add(1);
            return;
        }

        stats_.hedges_triggered.fetch_add(1);

        // Notify subscribers
        for (auto& cb : hedge_callbacks_) {
            cb(decision);
        }

        // Execute if auto-hedge enabled
        if (config_.auto_hedge) {
            execute_hedge_orders(decision.orders);
            state.last_hedge_time = now();

            // Track pending orders
            for (auto& order : decision.orders) {
                state.pending_orders.push_back(order);
            }
        }
    }

    void execute_hedge_orders(const std::vector<HedgeOrder>& orders) {
        if (!order_manager_) {
            // No order manager - just count
            stats_.hedges_executed.fetch_add(orders.size());
            return;
        }

        for (const auto& hedge : orders) {
            if (!hedge.is_valid()) continue;

            NewOrderRequest req;
            req.instrument = hedge.instrument;
            req.side = hedge.side;
            req.quantity = hedge.quantity;
            req.price = hedge.price;
            req.type = hedge.price.is_valid() ? OrderType::LIMIT : OrderType::MARKET;
            req.tif = TimeInForce::IOC; // Immediate for hedges

            auto result = order_manager_->submit_order(req);

            if (result.success) {
                // Would update hedge.order_id but it's const
                stats_.hedges_executed.fetch_add(1);
            }
        }
    }

private:
    OrderManager* order_manager_;
    Config config_;
    HedgeCalculator calculator_;

    mutable std::shared_mutex mutex_;

    std::unordered_map<InstrumentId, HedgeState> states_;

    std::vector<HedgeCallback> hedge_callbacks_;
    std::vector<ExposureCallback> exposure_callbacks_;

    std::atomic<bool> enabled_;
    HedgingStats stats_;
};

} // namespace trading::hedging

#endif // TRADING_HEDGING_ENGINE_HPP
