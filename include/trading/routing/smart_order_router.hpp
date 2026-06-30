#pragma once

/**
 * @file smart_order_router.hpp
 * @brief Main Smart Order Router
 * 
 * The Smart Order Router (SOR) is responsible for:
 * 1. Analyzing market data across multiple venues
 * 2. Selecting optimal venue(s) for order execution
 * 3. Splitting orders when beneficial
 * 4. Executing through the Order Manager
 * 5. Tracking execution quality
 */

#ifndef TRADING_ROUTING_SMART_ORDER_ROUTER_HPP
#define TRADING_ROUTING_SMART_ORDER_ROUTER_HPP

#include "routing_types.hpp"
#include "venue_manager.hpp"
#include "routing_strategies.hpp"
#include "../order_manager.hpp"

#include <memory>
#include <unordered_map>
#include <mutex>
#include <shared_mutex>
#include <functional>
#include <atomic>

namespace trading::routing {

/**
 * @brief Smart Order Router
 */
class SmartOrderRouter {
public:
    using RouteCallback = std::function<void(const RoutingDecision&)>;
    using FillCallback = std::function<void(RoutingVenueId, OrderId, Quantity, Price)>;

    struct Config {
        RoutingStrategy default_strategy;
        bool enable_splitting;    ///< Allow order splitting
        bool enable_dark_pools;   ///< Allow dark pool routing
        double max_participation; ///< Max % of displayed liquidity
        double stale_quote_ms;    ///< Consider quote stale after this

        Config()
            : default_strategy(RoutingStrategy::BEST_PRICE), enable_splitting(true),
              enable_dark_pools(true), max_participation(0.25), stale_quote_ms(100.0) {}
    };

    explicit SmartOrderRouter(OrderManager* order_manager = nullptr)
        : order_manager_(order_manager), config_(), enabled_(false) {
        initialize_strategies();
    }

    SmartOrderRouter(OrderManager* order_manager, const Config& config)
        : order_manager_(order_manager), config_(config), enabled_(false) {
        initialize_strategies();
    }

    //=========================================================================
    // Venue Management
    //=========================================================================

    /**
     * @brief Add a venue
     */
    void add_venue(const VenueConfig& config) { venue_manager_.add_venue(config); }

    /**
     * @brief Remove a venue
     */
    void remove_venue(RoutingVenueId id) { venue_manager_.remove_venue(id); }

    /**
     * @brief Enable/disable a venue
     */
    void set_venue_enabled(RoutingVenueId id, bool enabled) {
        venue_manager_.set_venue_enabled(id, enabled);
    }

    /**
     * @brief Get venue manager for direct access
     */
    VenueManager& venue_manager() { return venue_manager_; }
    const VenueManager& venue_manager() const { return venue_manager_; }

    //=========================================================================
    // Market Data Input
    //=========================================================================

    /**
     * @brief Update quotes for a venue
     */
    void on_quote(RoutingVenueId venue, InstrumentId instrument, Price bid, Quantity bid_size,
                  Price ask, Quantity ask_size) {
        venue_manager_.update_quotes(venue, instrument, bid, bid_size, ask, ask_size);
    }

    /**
     * @brief Update full venue state
     */
    void on_venue_state(const VenueState& state) { venue_manager_.update_venue_state(state); }

    /**
     * @brief Update venue connection status
     */
    void on_venue_status(RoutingVenueId venue, bool connected, bool trading) {
        venue_manager_.set_venue_connected(venue, connected);
    }

    //=========================================================================
    // Router Control
    //=========================================================================

    void start() { enabled_.store(true); }
    void stop() { enabled_.store(false); }
    bool is_enabled() const { return enabled_.load(); }

    //=========================================================================
    // Order Routing
    //=========================================================================

    /**
     * @brief Route an order
     * 
     * @param request Routing request
     * @return Routing decision (may contain multiple routes)
     */
    RoutingDecision route(const RoutingRequest& request) {
        Timestamp start = now();
        stats_.requests_received.fetch_add(1);

        if (!enabled_.load()) {
            return RoutingDecision::reject("Router disabled");
        }

        // Select strategy
        RoutingStrategy strategy = request.preferred_strategy;

        // Override based on config
        if (!config_.enable_splitting &&
            (strategy == RoutingStrategy::SPLIT_PRO_RATA || strategy == RoutingStrategy::SPRAY)) {
            strategy = RoutingStrategy::BEST_PRICE;
        }

        if (!config_.enable_dark_pools && strategy == RoutingStrategy::DARK_FIRST) {
            strategy = RoutingStrategy::BEST_PRICE;
        }

        // Get strategy implementation
        auto strat_it = strategies_.find(strategy);
        if (strat_it == strategies_.end()) {
            return RoutingDecision::reject("Unknown strategy");
        }

        // Execute strategy
        RoutingDecision decision = strat_it->second->route(request, venue_manager_);

        // Record latency
        int64_t latency = (now() - start).count();
        stats_.record_latency(latency);

        if (!decision.should_route) {
            stats_.orders_rejected.fetch_add(1);
            return decision;
        }

        stats_.orders_routed.fetch_add(1);
        if (decision.routes.size() > 1) {
            stats_.splits_created.fetch_add(1);
        }

        // Notify subscribers
        for (auto& cb : route_callbacks_) {
            cb(decision);
        }

        return decision;
    }

    /**
     * @brief Route and execute an order
     * 
     * @param request Routing request
     * @return Vector of order IDs (one per route)
     */
    std::vector<OrderId> route_and_execute(const RoutingRequest& request) {
        std::vector<OrderId> order_ids;

        RoutingDecision decision = route(request);

        if (!decision.should_route) {
            return order_ids;
        }

        // Execute each route
        for (const auto& route : decision.routes) {
            OrderId order_id = execute_route(route, request);
            if (order_id.is_valid()) {
                order_ids.push_back(order_id);
            }
        }

        return order_ids;
    }

    //=========================================================================
    // Order Events
    //=========================================================================

    /**
     * @brief Handle fill notification
     */
    void on_fill(RoutingVenueId venue, OrderId order_id, InstrumentId instrument, Quantity qty,
                 Price price, int64_t latency_us) {
        venue_manager_.record_fill(venue, instrument, qty, latency_us);

        // Notify subscribers
        for (auto& cb : fill_callbacks_) {
            cb(venue, order_id, qty, price);
        }
    }

    /**
     * @brief Handle order rejection
     */
    void on_reject(RoutingVenueId venue, OrderId order_id, InstrumentId instrument) {
        venue_manager_.record_miss(venue, instrument);
    }

    //=========================================================================
    // State Access
    //=========================================================================

    /**
     * @brief Get NBBO for an instrument
     */
    std::optional<NBBO> get_nbbo(InstrumentId instrument) const {
        return venue_manager_.get_nbbo(instrument);
    }

    /**
     * @brief Get all venue states for an instrument
     */
    std::vector<VenueState> get_venue_states(InstrumentId instrument) const {
        return venue_manager_.get_all_venue_states(instrument);
    }

    //=========================================================================
    // Subscriptions
    //=========================================================================

    void on_route(RouteCallback callback) {
        std::unique_lock lock(mutex_);
        route_callbacks_.push_back(std::move(callback));
    }

    void on_fill_event(FillCallback callback) {
        std::unique_lock lock(mutex_);
        fill_callbacks_.push_back(std::move(callback));
    }

    //=========================================================================
    // Statistics
    //=========================================================================

    const RoutingStats& stats() const { return stats_; }
    const Config& config() const { return config_; }

private:
    void initialize_strategies() {
        strategies_[RoutingStrategy::BEST_PRICE] = std::make_unique<BestPriceStrategy>();
        strategies_[RoutingStrategy::LOWEST_COST] = std::make_unique<LowestCostStrategy>();
        strategies_[RoutingStrategy::BEST_LIQUIDITY] = std::make_unique<BestLiquidityStrategy>();
        strategies_[RoutingStrategy::SPLIT_PRO_RATA] =
            std::make_unique<SplitProRataStrategy>(config_.max_participation);
        strategies_[RoutingStrategy::SPRAY] = std::make_unique<SprayStrategy>();
        strategies_[RoutingStrategy::DARK_FIRST] = std::make_unique<DarkFirstStrategy>();
    }

    OrderId execute_route(const Route& route, const RoutingRequest& request) {
        if (!order_manager_) {
            return OrderId{}; // No order manager
        }

        // Build order request
        NewOrderRequest order_req;
        order_req.instrument = request.instrument;
        order_req.side = request.side;
        order_req.type = route.order_type;
        order_req.price = route.price;
        order_req.quantity = route.quantity;
        order_req.tif = route.tif;
        // order_req.venue = route.venue;  // Would need to add venue to request

        auto result = order_manager_->submit_order(order_req);

        if (result.success) {
            venue_manager_.record_order_sent(route.venue, request.instrument);
            return result.order_id;
        }

        return OrderId{};
    }

private:
    OrderManager* order_manager_;
    Config config_;
    VenueManager venue_manager_;

    std::unordered_map<RoutingStrategy, std::unique_ptr<IRoutingStrategy>> strategies_;

    mutable std::shared_mutex mutex_;
    std::vector<RouteCallback> route_callbacks_;
    std::vector<FillCallback> fill_callbacks_;

    std::atomic<bool> enabled_;
    RoutingStats stats_;
};

} // namespace trading::routing

#endif // TRADING_ROUTING_SMART_ORDER_ROUTER_HPP
