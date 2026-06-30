#pragma once

/**
 * @file hedge_calculator.hpp
 * @brief Calculates required hedges based on exposure
 * 
 * The HedgeCalculator is a stateless component that:
 * 1. Takes current exposure and target
 * 2. Determines what hedges are needed
 * 3. Selects optimal hedge instruments
 * 4. Returns hedge orders to execute
 */

#ifndef TRADING_HEDGING_HEDGE_CALCULATOR_HPP
#define TRADING_HEDGING_HEDGE_CALCULATOR_HPP

#include "hedging_types.hpp"
#include <vector>
#include <algorithm>
#include <cmath>

namespace trading::hedging {

/**
 * @brief Calculates hedge orders from exposure
 */
class HedgeCalculator {
public:
    /**
     * @brief Calculator configuration
     */
    struct Config {
        // Minimum hedge size (don't bother with tiny hedges)
        Quantity min_hedge_size;

        // Price adjustment for urgency
        double low_urgency_price_offset;  ///< Ticks from mid for passive
        double high_urgency_price_offset; ///< Ticks aggressive

        // Cost thresholds
        double max_spread_cost_bps; ///< Don't hedge if spread too wide

        Config()
            : min_hedge_size(10), low_urgency_price_offset(2.0),
              high_urgency_price_offset(-1.0) // Cross spread
              ,
              max_spread_cost_bps(10.0) {}
    };

    explicit HedgeCalculator(const Config& config = Config{}) : config_(config) {}

    /**
     * @brief Add a hedge instrument
     */
    void add_hedge_instrument(const HedgeInstrument& instrument) {
        instruments_.push_back(instrument);
        // Sort by priority
        std::sort(instruments_.begin(), instruments_.end(),
                  [](const HedgeInstrument& a, const HedgeInstrument& b) {
                      return a.priority < b.priority;
                  });
    }

    /**
     * @brief Remove a hedge instrument
     */
    void remove_hedge_instrument(InstrumentId id) {
        instruments_.erase(std::remove_if(instruments_.begin(), instruments_.end(),
                                          [id](const HedgeInstrument& h) { return h.id == id; }),
                           instruments_.end());
    }

    /**
     * @brief Calculate hedge decision
     * 
     * @param state Current hedge state (exposure, target)
     * @param underlying_book Order book for underlying (for pricing)
     * @return Hedge decision with orders
     */
    HedgeDecision calculate(const HedgeState& state,
                            const OrderBookSnapshot& underlying_book) const {
        // Check if hedging is needed
        if (!state.hedging_enabled || state.mode == HedgeMode::NONE) {
            return HedgeDecision::none("Hedging disabled");
        }

        if (!state.needs_hedge()) {
            return HedgeDecision::none("Within tolerance");
        }

        // Determine the residual exposure to offset (current minus target).
        // units_for_delta() expects the exposure to neutralize: a positive
        // value means we are net long and must sell to bring it back to target.
        double delta_to_hedge = state.current_exposure.delta - state.target.target_delta;
        double gamma_to_hedge = state.current_exposure.gamma - state.target.target_gamma;
        double vega_to_hedge = state.current_exposure.vega - state.target.target_vega;

        HedgeUrgency urgency = state.get_urgency();

        std::vector<HedgeOrder> orders;
        double expected_delta_change = 0.0;
        double expected_cost = 0.0;

        // Select instruments and calculate orders based on mode
        switch (state.mode) {
        case HedgeMode::DELTA_ONLY:
        case HedgeMode::POSITION:
            orders = calculate_delta_hedge(delta_to_hedge, urgency, underlying_book,
                                           expected_delta_change, expected_cost);
            break;

        case HedgeMode::DELTA_GAMMA:
            // First hedge gamma (usually with options), then delta
            orders =
                calculate_delta_gamma_hedge(delta_to_hedge, gamma_to_hedge, urgency,
                                            underlying_book, expected_delta_change, expected_cost);
            break;

        case HedgeMode::FULL_GREEKS:
            orders = calculate_full_hedge(delta_to_hedge, gamma_to_hedge, vega_to_hedge, urgency,
                                          underlying_book, expected_delta_change, expected_cost);
            break;

        default:
            return HedgeDecision::none("Unknown hedge mode");
        }

        if (orders.empty()) {
            return HedgeDecision::none("No valid hedge orders");
        }

        HedgeDecision decision;
        decision.should_hedge = true;
        decision.orders = std::move(orders);
        decision.urgency = urgency;
        decision.expected_delta_change = expected_delta_change;
        decision.expected_cost = expected_cost;
        decision.reason = "Delta hedge: " + std::to_string(delta_to_hedge);

        return decision;
    }

    const Config& config() const { return config_; }
    void set_config(const Config& config) { config_ = config; }

    const std::vector<HedgeInstrument>& instruments() const { return instruments_; }

private:
    /**
     * @brief Calculate delta-only hedge orders
     */
    std::vector<HedgeOrder> calculate_delta_hedge(double delta_to_hedge, HedgeUrgency urgency,
                                                  const OrderBookSnapshot& book,
                                                  double& expected_delta_change,
                                                  double& expected_cost) const {
        std::vector<HedgeOrder> orders;

        // Find best delta hedging instrument
        const HedgeInstrument* best = nullptr;
        for (const auto& inst : instruments_) {
            if (inst.hedges_delta && std::abs(inst.delta_per_unit) > 1e-9) {
                if (!best || inst.priority < best->priority) {
                    best = &inst;
                }
            }
        }

        if (!best) {
            return orders; // No suitable instrument
        }

        // Calculate quantity needed
        SignedQuantity qty = best->units_for_delta(delta_to_hedge);

        if (static_cast<Quantity>(std::abs(qty)) < config_.min_hedge_size) {
            return orders; // Too small
        }

        // Determine side and price
        Side side = (qty > 0) ? Side::BUY : Side::SELL;
        Quantity abs_qty = static_cast<Quantity>(std::abs(qty));

        Price price = calculate_hedge_price(book, side, urgency, best->tick_size);

        HedgeOrder order;
        order.instrument = best->id;
        order.side = side;
        order.quantity = abs_qty;
        order.price = price;
        order.urgency = urgency;
        order.reason = "Delta hedge";
        order.created_at = now();

        orders.push_back(order);

        // Calculate expected impact
        expected_delta_change = order.delta_impact(best->delta_per_unit);
        expected_cost = estimate_cost(*best, abs_qty, book);

        return orders;
    }

    /**
     * @brief Calculate delta + gamma hedge orders
     * 
     * For gamma hedging, we'd typically use options. This is a simplified
     * version that focuses on delta hedging with a placeholder for gamma.
     */
    std::vector<HedgeOrder> calculate_delta_gamma_hedge(double delta_to_hedge,
                                                        double gamma_to_hedge, HedgeUrgency urgency,
                                                        const OrderBookSnapshot& book,
                                                        double& expected_delta_change,
                                                        double& expected_cost) const {
        // For now, just do delta hedge
        // Full gamma hedging requires options selection which is more complex

        // TODO: Add gamma hedging with options:
        // 1. Find options that provide gamma
        // 2. Calculate quantity for gamma target
        // 3. Calculate resulting delta from options
        // 4. Hedge remaining delta with underlying

        return calculate_delta_hedge(delta_to_hedge, urgency, book, expected_delta_change,
                                     expected_cost);
    }

    /**
     * @brief Calculate full Greeks hedge orders
     */
    std::vector<HedgeOrder> calculate_full_hedge(double delta_to_hedge, double gamma_to_hedge,
                                                 double vega_to_hedge, HedgeUrgency urgency,
                                                 const OrderBookSnapshot& book,
                                                 double& expected_delta_change,
                                                 double& expected_cost) const {
        // For full Greeks hedging, we'd need to solve a multi-objective problem:
        // 1. Select options/instruments that provide gamma and vega
        // 2. Balance cost vs effectiveness
        // 3. Handle correlation between Greeks

        // Simplified: just hedge delta for now
        return calculate_delta_hedge(delta_to_hedge, urgency, book, expected_delta_change,
                                     expected_cost);
    }

    /**
     * @brief Calculate price for hedge order based on urgency
     */
    Price calculate_hedge_price(const OrderBookSnapshot& book, Side side, HedgeUrgency urgency,
                                Price tick_size) const {
        if (!book.is_valid()) {
            return Price{}; // Market order (price = 0)
        }

        double tick = tick_size.to_double();
        double offset = 0.0;

        switch (urgency) {
        case HedgeUrgency::LOW:
            offset = config_.low_urgency_price_offset * tick;
            break;
        case HedgeUrgency::MEDIUM:
            offset = 0.0; // Mid market
            break;
        case HedgeUrgency::HIGH:
            offset = config_.high_urgency_price_offset * tick;
            break;
        case HedgeUrgency::CRITICAL:
            offset = config_.high_urgency_price_offset * 2 * tick;
            break;
        }

        double mid = book.mid_price().to_double();

        if (side == Side::BUY) {
            // For buying: higher offset = more passive (lower price)
            return Price::from_double(mid - offset);
        } else {
            // For selling: higher offset = more passive (higher price)
            return Price::from_double(mid + offset);
        }
    }

    /**
     * @brief Estimate cost of hedge
     */
    double estimate_cost(const HedgeInstrument& inst, Quantity qty,
                         const OrderBookSnapshot& book) const {
        double spread_cost = 0.0;

        if (book.is_valid()) {
            double spread_pct = book.spread().to_double() / book.mid_price().to_double() * 10000;
            spread_cost = spread_pct * qty * book.mid_price().to_double() / 10000;
        } else {
            // Estimate from instrument
            spread_cost = inst.spread_cost_bps * qty * 100.0 / 10000; // Assume $100 price
        }

        double commission = inst.commission_per_unit * qty;

        return spread_cost + commission;
    }

private:
    Config config_;
    std::vector<HedgeInstrument> instruments_;
};

} // namespace trading::hedging

#endif // TRADING_HEDGING_HEDGE_CALCULATOR_HPP
