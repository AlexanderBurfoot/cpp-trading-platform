#pragma once

/**
 * @file spread_calculator.hpp
 * @brief Calculates optimal quote prices based on theo, inventory, and market conditions
 * 
 * The spread calculator determines:
 * 1. Base spread (from params and market conditions)
 * 2. Inventory skew (shift quotes based on position)
 * 3. Final bid/ask prices
 * 
 * Key concepts:
 * - Symmetric spread: bid and ask equidistant from theo
 * - Inventory skew: shift both quotes to encourage position reduction
 * - Adverse selection adjustment: widen spread when uncertainty is high
 */

#ifndef TRADING_QUOTING_SPREAD_CALCULATOR_HPP
#define TRADING_QUOTING_SPREAD_CALCULATOR_HPP

#include "trading/types.hpp"
#include "trading/order_book.hpp"
#include "quote_types.hpp"
#include <cmath>
#include <algorithm>

namespace trading::quoting {

//=============================================================================
// Spread Calculation Result
//=============================================================================

/**
 * @brief Result of spread calculation
 */
struct SpreadResult {
    Price bid_price;
    Price ask_price;

    // Components (for analysis/debugging)
    double base_spread_ticks;    ///< Spread before adjustments
    double inventory_skew_ticks; ///< Skew from inventory
    double volatility_adj_ticks; ///< Adjustment for volatility
    double final_spread_ticks;   ///< Final spread

    bool is_valid() const {
        return bid_price.is_valid() && ask_price.is_valid() && bid_price < ask_price;
    }

    Price mid() const { return Price((bid_price.ticks() + ask_price.ticks()) / 2); }

    int64_t spread_ticks() const { return ask_price.ticks() - bid_price.ticks(); }
};

//=============================================================================
// Market Conditions
//=============================================================================

/**
 * @brief Current market conditions affecting spread
 */
struct MarketConditions {
    // From order book
    double book_imbalance = 0.0;    ///< -1 to +1, positive = more bids
    double book_spread_ticks = 0.0; ///< Current market spread
    Quantity book_depth_bid = 0;    ///< Depth at best bid
    Quantity book_depth_ask = 0;    ///< Depth at best ask

    // Volatility indicators
    double recent_volatility = 0.0; ///< Recent price volatility
    double theo_confidence = 1.0;   ///< Confidence in theoretical value

    // Trade flow
    double trade_flow_signal = 0.0; ///< Recent trade direction (-1 to +1)

    /**
     * @brief Extract conditions from order book
     */
    static MarketConditions from_book(const OrderBookSnapshot& book, Price tick_size) {
        MarketConditions cond;

        if (!book.is_valid()) {
            return cond;
        }

        // Spread
        cond.book_spread_ticks =
            static_cast<double>(book.spread().ticks()) / static_cast<double>(tick_size.ticks());

        // Depth
        cond.book_depth_bid = book.bids[0].quantity;
        cond.book_depth_ask = book.asks[0].quantity;

        // Imbalance (positive = more bids)
        Quantity total = cond.book_depth_bid + cond.book_depth_ask;
        if (total > 0) {
            cond.book_imbalance = static_cast<double>(static_cast<int64_t>(cond.book_depth_bid) -
                                                      static_cast<int64_t>(cond.book_depth_ask)) /
                                  static_cast<double>(total);
        }

        return cond;
    }
};

//=============================================================================
// Spread Calculator
//=============================================================================

/**
 * @brief Calculates optimal quote prices
 */
class SpreadCalculator {
public:
    /**
     * @brief Calculate quote prices
     * 
     * @param theo Theoretical fair value
     * @param position Current inventory position
     * @param params Quote parameters
     * @param conditions Current market conditions
     * @return SpreadResult with bid/ask prices
     */
    SpreadResult calculate(Price theo, SignedQuantity position, const QuoteParams& params,
                           const MarketConditions& conditions = MarketConditions{}) const {
        SpreadResult result;

        if (!theo.is_valid()) {
            return result;
        }

        double theo_val = theo.to_double();
        double tick = params.tick_size.to_double();

        // 1. Calculate base spread
        double base_spread = calculate_base_spread(params, conditions);
        result.base_spread_ticks = base_spread;

        // 2. Calculate inventory skew
        double skew = calculate_inventory_skew(position, params);
        result.inventory_skew_ticks = skew;

        // 3. Calculate volatility/uncertainty adjustment
        double vol_adj = calculate_volatility_adjustment(params, conditions);
        result.volatility_adj_ticks = vol_adj;

        // 4. Calculate final spread
        double final_spread = base_spread + vol_adj;
        final_spread =
            std::max(params.min_spread_ticks, std::min(params.max_spread_ticks, final_spread));
        result.final_spread_ticks = final_spread;

        // 5. Calculate bid/ask prices
        // Half spread on each side, then apply skew
        double half_spread = final_spread / 2.0;

        // Skew shifts both quotes in the same direction
        // Positive skew (long position) -> lower both bid and ask to encourage selling
        double bid_offset = -half_spread - skew;
        double ask_offset = half_spread - skew;

        // Calculate prices and round to tick
        double raw_bid = theo_val + bid_offset * tick;
        double raw_ask = theo_val + ask_offset * tick;

        result.bid_price = round_to_tick(raw_bid, tick, false); // Round down
        result.ask_price = round_to_tick(raw_ask, tick, true);  // Round up

        // Ensure minimum spread
        if (result.ask_price.ticks() - result.bid_price.ticks() <
            static_cast<int64_t>(params.min_spread_ticks)) {
            // Widen to minimum
            int64_t mid_ticks = (result.bid_price.ticks() + result.ask_price.ticks()) / 2;
            int64_t half_min = static_cast<int64_t>(std::ceil(params.min_spread_ticks / 2.0));
            result.bid_price = Price(mid_ticks - half_min);
            result.ask_price = Price(mid_ticks + half_min);
        }

        return result;
    }

    /**
     * @brief Calculate size adjustments based on position
     * 
     * Reduce size on the side that would increase position,
     * increase size on the side that would reduce position.
     */
    std::pair<Quantity, Quantity> calculate_sizes(SignedQuantity position,
                                                  const QuoteParams& params) const {
        Quantity bid_size = params.base_size;
        Quantity ask_size = params.base_size;

        // Calculate position as fraction of limit
        double long_utilization =
            static_cast<double>(position) / static_cast<double>(params.max_long_position);
        double short_utilization =
            static_cast<double>(-position) / static_cast<double>(params.max_short_position);

        // Reduce size as we approach limits
        if (long_utilization > 0.5) {
            // Long - reduce bid size
            double reduction = (long_utilization - 0.5) * 2.0; // 0 at 50%, 1 at 100%
            bid_size =
                static_cast<Quantity>(params.base_size * (1.0 - reduction * 0.8) // Reduce up to 80%
                );
        }

        if (short_utilization > 0.5) {
            // Short - reduce ask size
            double reduction = (short_utilization - 0.5) * 2.0;
            ask_size = static_cast<Quantity>(params.base_size * (1.0 - reduction * 0.8));
        }

        // Clamp to min/max
        bid_size = std::max(params.min_size, std::min(params.max_size, bid_size));
        ask_size = std::max(params.min_size, std::min(params.max_size, ask_size));

        return {bid_size, ask_size};
    }

    /**
     * @brief Check if we should quote on each side given position
     */
    std::pair<bool, bool> should_quote_sides(SignedQuantity position,
                                             const QuoteParams& params) const {
        bool quote_bid = position < params.max_long_position;
        bool quote_ask = position > -params.max_short_position;

        // If one-sided not OK, require both or neither
        if (!params.quote_on_one_side_ok && !(quote_bid && quote_ask)) {
            return {false, false};
        }

        return {quote_bid, quote_ask};
    }

private:
    double calculate_base_spread(const QuoteParams& params,
                                 const MarketConditions& conditions) const {
        double spread = params.target_spread_ticks;

        // Widen if market is wide
        if (conditions.book_spread_ticks > params.target_spread_ticks) {
            // Don't quote tighter than the market (would get picked off)
            spread = std::max(spread, conditions.book_spread_ticks * 0.9);
        }

        return spread;
    }

    double calculate_inventory_skew(SignedQuantity position, const QuoteParams& params) const {
        // Skew in ticks = position * skew_per_unit
        double raw_skew = static_cast<double>(position) * params.skew_per_unit;

        // Clamp to max skew
        return std::max(-params.max_skew_ticks, std::min(params.max_skew_ticks, raw_skew));
    }

    double calculate_volatility_adjustment(const QuoteParams& params,
                                           const MarketConditions& conditions) const {
        double adj = 0.0;

        // Widen for low confidence
        if (conditions.theo_confidence < 1.0) {
            adj += (1.0 - conditions.theo_confidence) * 2.0; // Up to 2 ticks
        }

        // Widen for high volatility (if tracked)
        if (conditions.recent_volatility > 0) {
            adj += conditions.recent_volatility * 0.5; // Scale factor
        }

        return adj;
    }

    Price round_to_tick(double price, double tick_size, bool round_up) const {
        double ticks = price / tick_size;
        int64_t rounded_ticks = round_up ? static_cast<int64_t>(std::ceil(ticks))
                                         : static_cast<int64_t>(std::floor(ticks));
        return Price::from_double(rounded_ticks * tick_size);
    }
};

} // namespace trading::quoting

#endif // TRADING_QUOTING_SPREAD_CALCULATOR_HPP
