#pragma once

/**
 * @file quote_generator.hpp
 * @brief Quote generation logic
 * 
 * The QuoteGenerator takes theoretical values and converts them into
 * actionable quotes (bid/ask prices and sizes). It handles:
 * 
 * 1. Spread calculation based on confidence and market conditions
 * 2. Inventory skew to manage position risk
 * 3. Size adjustment based on position limits
 * 4. Price rounding to tick size
 */

#ifndef TRADING_QUOTING_QUOTE_GENERATOR_HPP
#define TRADING_QUOTING_QUOTE_GENERATOR_HPP

#include "quoting_types.hpp"
#include "../pricing/pricing_engine.hpp"
#include <cmath>
#include <algorithm>

namespace trading::quoting {

/**
 * @brief Generates quotes from theoretical values
 * 
 * This is a stateless calculator - it takes inputs and produces a quote.
 * The QuotingEngine manages state and decides when to use the generator.
 */
class QuoteGenerator {
public:
    explicit QuoteGenerator(const QuotingParams& params = {}) : params_(params) {}

    /**
     * @brief Generate a quote from a theoretical value
     * 
     * @param theo The theoretical value to quote around
     * @param position Current position (for skewing)
     * @param book Current order book (for market context)
     * @return Generated quote
     */
    Quote generate(const pricing::TheoreticalValue& theo, SignedQuantity position,
                   const OrderBookSnapshot& book) const {
        Quote quote;
        quote.instrument = theo.instrument;
        quote.generated_at = now();
        quote.theo = theo.value;
        quote.confidence = theo.confidence;

        if (!theo.is_valid()) {
            quote.is_valid = false;
            return quote;
        }

        // Calculate spread
        double spread_ticks = calculate_spread(theo.confidence, book);

        // Calculate skew based on position
        double skew_ticks = calculate_skew(position);

        // Calculate prices
        double theo_value = theo.value.to_double();
        double tick = params_.tick_size.to_double();
        double half_spread = spread_ticks * tick / 2.0;

        // Apply skew: positive position -> lower bid, higher ask (encourage selling)
        double bid_raw = theo_value - half_spread - skew_ticks * tick;
        double ask_raw = theo_value + half_spread - skew_ticks * tick;

        // Round to tick size
        quote.bid_price = round_down(bid_raw, tick);
        quote.ask_price = round_up(ask_raw, tick);

        // Ensure minimum spread
        int64_t actual_spread = quote.ask_price.ticks() - quote.bid_price.ticks();
        int64_t min_spread =
            static_cast<int64_t>(params_.min_spread_ticks * params_.tick_size.ticks());

        if (actual_spread < min_spread) {
            // Widen symmetrically
            int64_t widen_each = (min_spread - actual_spread + 1) / 2;
            quote.bid_price = Price(quote.bid_price.ticks() - widen_each);
            quote.ask_price = Price(quote.ask_price.ticks() + widen_each);
        }

        // Enforce price bounds
        if (quote.bid_price < params_.min_price) {
            quote.bid_price = params_.min_price;
        }
        if (quote.ask_price > params_.max_price) {
            quote.ask_price = params_.max_price;
        }

        // Calculate sizes
        auto [bid_size, ask_size] = calculate_sizes(position);
        quote.bid_size = bid_size;
        quote.ask_size = ask_size;

        // Check position limits - disable sides if at limit
        if (position >= params_.max_long_position) {
            quote.bid_enabled = false;
            quote.bid_size = 0;
        }
        if (position <= -params_.max_short_position) {
            quote.ask_enabled = false;
            quote.ask_size = 0;
        }

        quote.is_valid =
            (quote.bid_enabled && quote.bid_size > 0) || (quote.ask_enabled && quote.ask_size > 0);

        return quote;
    }

    /**
     * @brief Update parameters
     */
    void set_params(const QuotingParams& params) { params_ = params; }

    const QuotingParams& params() const { return params_; }

private:
    /**
     * @brief Calculate spread based on confidence and market conditions
     */
    double calculate_spread(double confidence, const OrderBookSnapshot& book) const {
        double spread = params_.target_spread_ticks;

        // Widen spread if confidence is low
        if (confidence < params_.low_confidence_threshold) {
            double scale = params_.low_confidence_spread_mult;
            spread *= (1.0 + (1.0 - confidence / params_.low_confidence_threshold) * (scale - 1.0));
        }

        // Consider market spread
        if (book.is_valid()) {
            double market_spread_ticks =
                static_cast<double>(book.spread().ticks()) / params_.tick_size.ticks();
            // Don't quote tighter than the market
            spread = std::max(spread, market_spread_ticks * 0.9);
        }

        // Enforce bounds
        spread = std::max(params_.min_spread_ticks, std::min(params_.max_spread_ticks, spread));

        return spread;
    }

    /**
     * @brief Calculate position skew in ticks
     * 
     * Positive position -> positive skew -> move quotes down (encourage selling)
     * Negative position -> negative skew -> move quotes up (encourage buying)
     */
    double calculate_skew(SignedQuantity position) const {
        double skew = position * params_.skew_factor;

        // Cap the skew
        skew = std::max(-params_.max_skew_ticks, std::min(params_.max_skew_ticks, skew));

        return skew;
    }

    /**
     * @brief Calculate quote sizes based on position
     * 
     * @return pair of (bid_size, ask_size)
     */
    std::pair<Quantity, Quantity> calculate_sizes(SignedQuantity position) const {
        Quantity bid_size = params_.base_size;
        Quantity ask_size = params_.base_size;

        // Tilt sizes based on position
        // Long position -> reduce bid size, increase ask size
        // Short position -> increase bid size, reduce ask size

        if (position > 0) {
            double tilt = std::min(1.0, static_cast<double>(position) / params_.max_long_position);
            bid_size =
                static_cast<Quantity>(params_.base_size * (1.0 - tilt * params_.size_tilt_factor));
            ask_size = static_cast<Quantity>(params_.base_size *
                                             (1.0 + tilt * params_.size_tilt_factor * 0.5));
        } else if (position < 0) {
            double tilt =
                std::min(1.0, static_cast<double>(-position) / params_.max_short_position);
            ask_size =
                static_cast<Quantity>(params_.base_size * (1.0 - tilt * params_.size_tilt_factor));
            bid_size = static_cast<Quantity>(params_.base_size *
                                             (1.0 + tilt * params_.size_tilt_factor * 0.5));
        }

        // Enforce size bounds
        bid_size = std::max(params_.min_size, std::min(params_.max_size, bid_size));
        ask_size = std::max(params_.min_size, std::min(params_.max_size, ask_size));

        return {bid_size, ask_size};
    }

    /**
     * @brief Round price down to nearest tick
     */
    static Price round_down(double price, double tick) {
        return Price::from_double(std::floor(price / tick) * tick);
    }

    /**
     * @brief Round price up to nearest tick
     */
    static Price round_up(double price, double tick) {
        return Price::from_double(std::ceil(price / tick) * tick);
    }

private:
    QuotingParams params_;
};

} // namespace trading::quoting

#endif // TRADING_QUOTING_QUOTE_GENERATOR_HPP
