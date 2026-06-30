#pragma once

/**
 * @file routing_strategies.hpp
 * @brief Routing strategy implementations
 * 
 * Implements different strategies for venue selection:
 * - BestPrice: Route to venue with best displayed price
 * - LowestCost: Consider fees in total cost
 * - BestLiquidity: Route to venue with most size
 * - Split: Distribute across multiple venues
 * - DarkFirst: Try dark pools before lit venues
 */

#ifndef TRADING_ROUTING_STRATEGIES_HPP
#define TRADING_ROUTING_STRATEGIES_HPP

#include "routing_types.hpp"
#include "venue_manager.hpp"
#include <algorithm>
#include <numeric>

namespace trading::routing {

/**
 * @brief Base interface for routing strategies
 */
class IRoutingStrategy {
public:
    virtual ~IRoutingStrategy() = default;

    /**
     * @brief Calculate routing decision
     */
    virtual RoutingDecision route(const RoutingRequest& request,
                                  const VenueManager& venues) const = 0;

    /**
     * @brief Get strategy type
     */
    virtual RoutingStrategy type() const = 0;
};

//=============================================================================
// Best Price Strategy
//=============================================================================

/**
 * @brief Routes to venue with best displayed price
 */
class BestPriceStrategy : public IRoutingStrategy {
public:
    RoutingDecision route(const RoutingRequest& request,
                          const VenueManager& venues) const override {
        auto venue_states = venues.get_quoting_venues(request.instrument);

        if (venue_states.empty()) {
            return RoutingDecision::reject("No venues with quotes");
        }

        // Find venue with best price
        const VenueState* best_venue = nullptr;
        Price best_price;

        for (const auto& state : venue_states) {
            Price venue_price = (request.side == Side::BUY) ? state.ask_price : state.bid_price;
            Quantity venue_size = (request.side == Side::BUY) ? state.ask_size : state.bid_size;

            if (venue_size == 0) continue;
            if (!request.is_price_acceptable(venue_price)) continue;

            bool is_better = !best_price.is_valid();
            if (!is_better) {
                if (request.side == Side::BUY) {
                    is_better = venue_price < best_price;
                } else {
                    is_better = venue_price > best_price;
                }
            }

            if (is_better) {
                best_price = venue_price;
                best_venue = &state;
            }
        }

        if (!best_venue) {
            return RoutingDecision::reject("No venue at acceptable price");
        }

        // Create route
        Route route;
        route.venue = best_venue->venue;
        route.quantity =
            std::min(request.quantity,
                     (request.side == Side::BUY) ? best_venue->ask_size : best_venue->bid_size);
        route.price = best_price;
        route.order_type = OrderType::LIMIT;
        route.tif = request.tif;
        route.expected_fill_rate = 0.9; // High since we're at best price

        // Get venue config for fees
        auto cfg = venues.get_venue(best_venue->venue);
        if (cfg) {
            route.expected_cost = cfg->fees.take_cost(route.quantity);
            route.expected_latency_us = cfg->avg_latency_us;
        }

        RoutingDecision decision;
        decision.should_route = true;
        decision.routes.push_back(route);
        decision.strategy_used = RoutingStrategy::BEST_PRICE;
        decision.reason = "Best price at " + (cfg ? cfg->name : "unknown");
        decision.decided_at = now();
        decision.compute_aggregates();

        return decision;
    }

    RoutingStrategy type() const override { return RoutingStrategy::BEST_PRICE; }
};

//=============================================================================
// Lowest Cost Strategy
//=============================================================================

/**
 * @brief Routes to minimize total cost (price + fees)
 */
class LowestCostStrategy : public IRoutingStrategy {
public:
    RoutingDecision route(const RoutingRequest& request,
                          const VenueManager& venues) const override {
        auto venue_states = venues.get_quoting_venues(request.instrument);

        if (venue_states.empty()) {
            return RoutingDecision::reject("No venues with quotes");
        }

        // Calculate effective price for each venue
        struct VenueScore {
            const VenueState* state;
            VenueConfig config;
            double effective_price;
            Quantity available;
        };

        std::vector<VenueScore> scores;

        for (const auto& state : venue_states) {
            auto cfg = venues.get_venue(state.venue);
            if (!cfg || !cfg->is_enabled) continue;

            Price venue_price = (request.side == Side::BUY) ? state.ask_price : state.bid_price;
            Quantity venue_size = (request.side == Side::BUY) ? state.ask_size : state.bid_size;

            if (venue_size == 0) continue;
            if (!request.is_price_acceptable(venue_price)) continue;

            // Calculate effective price including fees
            double fee = cfg->fees.net_cost_per_share(true); // Taking
            double eff_price;

            if (request.side == Side::BUY) {
                eff_price = venue_price.to_double() + fee;
            } else {
                eff_price = venue_price.to_double() - fee;
            }

            scores.push_back({&state, *cfg, eff_price, venue_size});
        }

        if (scores.empty()) {
            return RoutingDecision::reject("No venue at acceptable effective price");
        }

        // Sort by effective price (best first)
        if (request.side == Side::BUY) {
            std::sort(scores.begin(), scores.end(), [](const VenueScore& a, const VenueScore& b) {
                return a.effective_price < b.effective_price;
            });
        } else {
            std::sort(scores.begin(), scores.end(), [](const VenueScore& a, const VenueScore& b) {
                return a.effective_price > b.effective_price;
            });
        }

        // Take from best venue
        const auto& best = scores[0];

        Route route;
        route.venue = best.state->venue;
        route.quantity = std::min(request.quantity, best.available);
        route.price = (request.side == Side::BUY) ? best.state->ask_price : best.state->bid_price;
        route.order_type = OrderType::LIMIT;
        route.tif = request.tif;
        route.expected_fill_rate = 0.85;
        route.expected_cost = best.config.fees.take_cost(route.quantity);
        route.expected_latency_us = best.config.avg_latency_us;

        RoutingDecision decision;
        decision.should_route = true;
        decision.routes.push_back(route);
        decision.strategy_used = RoutingStrategy::LOWEST_COST;
        decision.reason = "Lowest effective cost at " + best.config.name;
        decision.decided_at = now();
        decision.compute_aggregates();

        return decision;
    }

    RoutingStrategy type() const override { return RoutingStrategy::LOWEST_COST; }
};

//=============================================================================
// Best Liquidity Strategy
//=============================================================================

/**
 * @brief Routes to venue with most available liquidity
 */
class BestLiquidityStrategy : public IRoutingStrategy {
public:
    RoutingDecision route(const RoutingRequest& request,
                          const VenueManager& venues) const override {
        auto venue_states = venues.get_quoting_venues(request.instrument);

        if (venue_states.empty()) {
            return RoutingDecision::reject("No venues with quotes");
        }

        // Find venue with most liquidity at acceptable price
        const VenueState* best_venue = nullptr;
        Quantity best_size = 0;
        Price best_price;

        for (const auto& state : venue_states) {
            Price venue_price = (request.side == Side::BUY) ? state.ask_price : state.bid_price;
            Quantity venue_size = (request.side == Side::BUY) ? state.ask_size : state.bid_size;

            if (!request.is_price_acceptable(venue_price)) continue;

            // Include depth if limit is wide enough
            Quantity total_liquidity = venue_size;
            if (request.limit_price.is_valid()) {
                total_liquidity = state.liquidity_at_price(request.side, request.limit_price);
            }

            if (total_liquidity > best_size) {
                best_size = total_liquidity;
                best_venue = &state;
                best_price = venue_price;
            }
        }

        if (!best_venue || best_size == 0) {
            return RoutingDecision::reject("No liquidity at acceptable price");
        }

        Route route;
        route.venue = best_venue->venue;
        route.quantity = std::min(request.quantity, best_size);
        route.price = best_price;
        route.order_type = OrderType::LIMIT;
        route.tif = request.tif;
        route.expected_fill_rate = std::min(1.0, static_cast<double>(best_size) / request.quantity);

        auto cfg = venues.get_venue(best_venue->venue);
        if (cfg) {
            route.expected_cost = cfg->fees.take_cost(route.quantity);
            route.expected_latency_us = cfg->avg_latency_us;
        }

        RoutingDecision decision;
        decision.should_route = true;
        decision.routes.push_back(route);
        decision.strategy_used = RoutingStrategy::BEST_LIQUIDITY;
        decision.reason = "Most liquidity (" + std::to_string(best_size) + " shares)";
        decision.decided_at = now();
        decision.compute_aggregates();

        return decision;
    }

    RoutingStrategy type() const override { return RoutingStrategy::BEST_LIQUIDITY; }
};

//=============================================================================
// Split Pro-Rata Strategy
//=============================================================================

/**
 * @brief Splits order across venues proportionally to liquidity
 */
class SplitProRataStrategy : public IRoutingStrategy {
public:
    explicit SplitProRataStrategy(double max_participation = 0.25)
        : max_participation_(max_participation) {}

    RoutingDecision route(const RoutingRequest& request,
                          const VenueManager& venues) const override {
        auto venue_states = venues.get_quoting_venues(request.instrument);

        if (venue_states.empty()) {
            return RoutingDecision::reject("No venues with quotes");
        }

        // Collect venues with acceptable prices
        struct VenueAlloc {
            RoutingVenueId venue;
            Price price;
            Quantity available;
            Quantity allocated;
        };

        std::vector<VenueAlloc> allocs;
        Quantity total_liquidity = 0;

        for (const auto& state : venue_states) {
            Price venue_price = (request.side == Side::BUY) ? state.ask_price : state.bid_price;
            Quantity venue_size = (request.side == Side::BUY) ? state.ask_size : state.bid_size;

            if (venue_size == 0) continue;
            if (!request.is_price_acceptable(venue_price)) continue;

            allocs.push_back({state.venue, venue_price, venue_size, 0});
            total_liquidity += venue_size;
        }

        if (allocs.empty() || total_liquidity == 0) {
            return RoutingDecision::reject("No liquidity at acceptable price");
        }

        // Allocate proportionally, respecting max participation
        Quantity remaining = request.quantity;

        for (auto& alloc : allocs) {
            // Pro-rata share
            double share = static_cast<double>(alloc.available) / total_liquidity;
            Quantity target = static_cast<Quantity>(request.quantity * share);

            // Cap at max participation
            Quantity max_at_venue = static_cast<Quantity>(alloc.available * max_participation_);
            target = std::min(target, max_at_venue);

            // Cap at remaining
            target = std::min(target, remaining);

            if (target > 0) {
                alloc.allocated = target;
                remaining -= target;
            }
        }

        // Build routes
        RoutingDecision decision;
        decision.should_route = true;
        decision.strategy_used = RoutingStrategy::SPLIT_PRO_RATA;
        decision.decided_at = now();

        int seq = 0;
        for (const auto& alloc : allocs) {
            if (alloc.allocated == 0) continue;

            Route route;
            route.venue = alloc.venue;
            route.quantity = alloc.allocated;
            route.price = alloc.price;
            route.order_type = OrderType::LIMIT;
            route.tif = request.tif;
            route.sequence = seq++;

            auto cfg = venues.get_venue(alloc.venue);
            if (cfg) {
                route.expected_cost = cfg->fees.take_cost(route.quantity);
                route.expected_latency_us = cfg->avg_latency_us;
            }
            route.expected_fill_rate = 0.7; // Lower since splitting

            decision.routes.push_back(route);
        }

        if (decision.routes.empty()) {
            return RoutingDecision::reject("Could not allocate to any venue");
        }

        decision.reason = "Split across " + std::to_string(decision.routes.size()) + " venues";
        decision.compute_aggregates();

        return decision;
    }

    RoutingStrategy type() const override { return RoutingStrategy::SPLIT_PRO_RATA; }

private:
    double max_participation_;
};

//=============================================================================
// Spray Strategy
//=============================================================================

/**
 * @brief Sends to all venues simultaneously
 */
class SprayStrategy : public IRoutingStrategy {
public:
    RoutingDecision route(const RoutingRequest& request,
                          const VenueManager& venues) const override {
        auto venue_states = venues.get_quoting_venues(request.instrument);

        if (venue_states.empty()) {
            return RoutingDecision::reject("No venues with quotes");
        }

        RoutingDecision decision;
        decision.should_route = true;
        decision.strategy_used = RoutingStrategy::SPRAY;
        decision.decided_at = now();

        // Send to all venues at once
        for (const auto& state : venue_states) {
            Price venue_price = (request.side == Side::BUY) ? state.ask_price : state.bid_price;
            Quantity venue_size = (request.side == Side::BUY) ? state.ask_size : state.bid_size;

            if (venue_size == 0) continue;
            if (!request.is_price_acceptable(venue_price)) continue;

            Route route;
            route.venue = state.venue;
            route.quantity = std::min(request.quantity, venue_size);
            route.price = venue_price;
            route.order_type = OrderType::LIMIT;
            route.tif = TimeInForce::IOC; // IOC to avoid multiple fills
            route.sequence = 0;           // All sent simultaneously

            auto cfg = venues.get_venue(state.venue);
            if (cfg) {
                route.expected_cost = cfg->fees.take_cost(route.quantity);
                route.expected_latency_us = cfg->avg_latency_us;
            }
            route.expected_fill_rate = 0.5; // Uncertain with spray

            decision.routes.push_back(route);
        }

        if (decision.routes.empty()) {
            return RoutingDecision::reject("No venues at acceptable price");
        }

        decision.reason = "Spray to " + std::to_string(decision.routes.size()) + " venues";
        decision.compute_aggregates();

        return decision;
    }

    RoutingStrategy type() const override { return RoutingStrategy::SPRAY; }
};

//=============================================================================
// Dark First Strategy
//=============================================================================

/**
 * @brief Tries dark pools first, then routes to lit venues
 */
class DarkFirstStrategy : public IRoutingStrategy {
public:
    RoutingDecision route(const RoutingRequest& request,
                          const VenueManager& venues) const override {
        if (!request.allow_dark) {
            // Fall back to best price
            BestPriceStrategy fallback;
            return fallback.route(request, venues);
        }

        auto venue_states = venues.get_quoting_venues(request.instrument);
        auto all_configs = venues.get_enabled_venues();

        // Separate dark and lit venues
        std::vector<const VenueState*> dark_venues;
        std::vector<const VenueState*> lit_venues;

        for (const auto& state : venue_states) {
            auto cfg = venues.get_venue(state.venue);
            if (!cfg) continue;

            if (cfg->features.is_dark) {
                dark_venues.push_back(&state);
            } else {
                lit_venues.push_back(&state);
            }
        }

        RoutingDecision decision;
        decision.should_route = true;
        decision.strategy_used = RoutingStrategy::DARK_FIRST;
        decision.decided_at = now();

        int seq = 0;

        // First, try dark pools at midpoint
        auto nbbo = venues.get_nbbo(request.instrument);
        if (nbbo && !dark_venues.empty()) {
            Price mid = nbbo->midpoint();

            for (const auto* state : dark_venues) {
                auto cfg = venues.get_venue(state->venue);
                if (!cfg) continue;

                Route route;
                route.venue = state->venue;
                route.quantity = request.quantity;
                route.price = mid; // Midpoint peg
                route.order_type = OrderType::LIMIT;
                route.tif = TimeInForce::IOC;
                route.sequence = seq++;
                route.expected_fill_rate = 0.3; // Dark pool fill rates lower
                route.expected_cost = cfg->fees.midpoint_fee * request.quantity;
                route.expected_latency_us = cfg->avg_latency_us;

                decision.routes.push_back(route);
            }
        }

        // Then, route remainder to lit venues
        if (!lit_venues.empty()) {
            const VenueState* best_lit = nullptr;
            Price best_price;

            for (const auto* state : lit_venues) {
                Price venue_price =
                    (request.side == Side::BUY) ? state->ask_price : state->bid_price;

                if (!request.is_price_acceptable(venue_price)) continue;

                bool is_better = !best_price.is_valid() ||
                                 ((request.side == Side::BUY && venue_price < best_price) ||
                                  (request.side == Side::SELL && venue_price > best_price));

                if (is_better) {
                    best_price = venue_price;
                    best_lit = state;
                }
            }

            if (best_lit) {
                auto cfg = venues.get_venue(best_lit->venue);

                Route route;
                route.venue = best_lit->venue;
                route.quantity = request.quantity;
                route.price = best_price;
                route.order_type = OrderType::LIMIT;
                route.tif = request.tif;
                route.sequence = seq++; // After dark
                route.expected_fill_rate = 0.9;
                if (cfg) {
                    route.expected_cost = cfg->fees.take_cost(request.quantity);
                    route.expected_latency_us = cfg->avg_latency_us;
                }

                decision.routes.push_back(route);
            }
        }

        if (decision.routes.empty()) {
            return RoutingDecision::reject("No venues available");
        }

        decision.reason = "Dark first (" + std::to_string(dark_venues.size()) + " dark, " +
                          std::to_string(lit_venues.size()) + " lit)";
        decision.compute_aggregates();

        return decision;
    }

    RoutingStrategy type() const override { return RoutingStrategy::DARK_FIRST; }
};

} // namespace trading::routing

#endif // TRADING_ROUTING_STRATEGIES_HPP
