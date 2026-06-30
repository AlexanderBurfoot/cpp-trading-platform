#pragma once

/**
 * @file mid_price_model.hpp
 * @brief Mid-price based theoretical value calculation
 * 
 * The simplest pricing model: theoretical value = mid price.
 * 
 * This can be enhanced with:
 * - Microstructure adjustments (book imbalance, spread)
 * - Recent trade direction signals
 * - Inventory skew
 * 
 * Used for:
 * - Liquid instruments with tight spreads
 * - As a baseline for more sophisticated models
 */

#ifndef TRADING_PRICING_MID_PRICE_MODEL_HPP
#define TRADING_PRICING_MID_PRICE_MODEL_HPP

#include "../../types.hpp"
#include "../../order_book.hpp"
#include <optional>
#include <cmath>

namespace trading::pricing {

//=============================================================================
// Microstructure Adjustments
//=============================================================================

/**
 * @brief Parameters for microstructure-based adjustments
 */
struct MicrostructureParams {
    // Imbalance adjustment
    bool use_imbalance = true;
    double imbalance_weight = 0.3; ///< How much imbalance affects theo (0-1)
    int imbalance_levels = 3;      ///< Number of levels for imbalance calc

    // Spread adjustment
    bool use_spread_adj = true;
    double wide_spread_threshold = 5.0; ///< Ticks - above this, adjust theo
    double spread_penalty = 0.1;        ///< Move theo toward side with more qty

    // Trade flow adjustment
    bool use_trade_flow = true;
    double trade_flow_decay = 0.95; ///< Exponential decay per update
    double trade_flow_weight = 0.2; ///< Weight of trade flow signal
};

/**
 * @brief Trade flow tracker for directional signal
 */
class TradeFlowTracker {
public:
    explicit TradeFlowTracker(double decay = 0.95) : decay_(decay), signal_(0.0) {}

    /**
     * @brief Update with a new trade
     * @param side Aggressor side
     * @param quantity Trade quantity
     */
    void on_trade(Side side, Quantity quantity) {
        double signed_qty =
            (side == Side::BUY) ? static_cast<double>(quantity) : -static_cast<double>(quantity);
        signal_ = signal_ * decay_ + signed_qty;
    }

    /**
     * @brief Decay signal without new trade
     */
    void decay() { signal_ *= decay_; }

    /**
     * @brief Get normalized signal (-1 to +1)
     */
    double normalized_signal(double typical_size = 1000.0) const {
        return std::tanh(signal_ / typical_size);
    }

    void reset() { signal_ = 0.0; }

private:
    double decay_;
    double signal_;
};

//=============================================================================
// Mid Price Model
//=============================================================================

/**
 * @brief Theoretical value based on mid price with microstructure adjustments
 */
class MidPriceModel {
public:
    /**
     * @brief Theoretical value output
     */
    struct TheoreticalValue {
        Price value;           ///< The theoretical price
        Price raw_mid;         ///< Unadjusted mid price
        double confidence;     ///< 0-1, how confident we are
        double imbalance;      ///< Order book imbalance
        double spread_ticks;   ///< Current spread in ticks
        Timestamp computed_at; ///< When this was calculated

        bool is_valid() const { return value.is_valid() && confidence > 0; }
    };

    explicit MidPriceModel(const MicrostructureParams& params = {})
        : params_(params), trade_flow_(params.trade_flow_decay) {}

    /**
     * @brief Calculate theoretical value from order book
     * 
     * @param book Current order book snapshot
     * @param tick_size Minimum price increment (for spread calculation)
     * @return Theoretical value with metadata
     */
    TheoreticalValue calculate(const OrderBookSnapshot& book,
                               Price tick_size = Price::from_double(0.01)) {
        TheoreticalValue result;
        result.computed_at = now();

        // Need valid two-sided market
        if (!book.is_valid()) {
            result.confidence = 0.0;
            return result;
        }

        // Raw mid price
        result.raw_mid = book.mid_price();
        double mid = result.raw_mid.to_double();

        // Calculate spread
        result.spread_ticks =
            static_cast<double>(book.spread().ticks()) / static_cast<double>(tick_size.ticks());

        // Start with mid as base
        double theo = mid;
        double confidence = 1.0;

        // Imbalance adjustment
        result.imbalance = calculate_imbalance(book);

        if (params_.use_imbalance) {
            // Positive imbalance = more bids = price should be higher
            double half_spread = (book.best_ask().to_double() - book.best_bid().to_double()) / 2.0;
            theo += result.imbalance * half_spread * params_.imbalance_weight;
        }

        // Spread adjustment (for wide spreads)
        if (params_.use_spread_adj && result.spread_ticks > params_.wide_spread_threshold) {
            // Wide spread - less confident, adjust toward heavier side
            confidence *= std::exp(-0.1 * (result.spread_ticks - params_.wide_spread_threshold));

            double spread_adj = result.imbalance * params_.spread_penalty *
                                (result.spread_ticks - params_.wide_spread_threshold) *
                                tick_size.to_double();
            theo += spread_adj;
        }

        // Trade flow adjustment
        if (params_.use_trade_flow) {
            double flow_signal = trade_flow_.normalized_signal();
            double half_spread = (book.best_ask().to_double() - book.best_bid().to_double()) / 2.0;
            theo += flow_signal * half_spread * params_.trade_flow_weight;
        }

        // Ensure theo is within the spread (sanity check)
        double best_bid = book.best_bid().to_double();
        double best_ask = book.best_ask().to_double();
        theo = std::max(best_bid, std::min(best_ask, theo));

        result.value = Price::from_double(theo);
        result.confidence = confidence;

        return result;
    }

    /**
     * @brief Update trade flow tracker
     */
    void on_trade(Side aggressor_side, Quantity quantity) {
        trade_flow_.on_trade(aggressor_side, quantity);
    }

    /**
     * @brief Decay trade flow signal (call periodically)
     */
    void decay_signals() { trade_flow_.decay(); }

    /**
     * @brief Update parameters
     */
    void set_params(const MicrostructureParams& params) {
        params_ = params;
        trade_flow_ = TradeFlowTracker(params.trade_flow_decay);
    }

    const MicrostructureParams& params() const { return params_; }

private:
    double calculate_imbalance(const OrderBookSnapshot& book) const {
        Quantity bid_qty = 0;
        Quantity ask_qty = 0;

        int levels = std::min(params_.imbalance_levels,
                              static_cast<int>(std::min(book.bid_count, book.ask_count)));

        for (int i = 0; i < levels; ++i) {
            bid_qty += book.bids[i].quantity;
            ask_qty += book.asks[i].quantity;
        }

        if (bid_qty + ask_qty == 0) return 0.0;

        return static_cast<double>(static_cast<int64_t>(bid_qty) - static_cast<int64_t>(ask_qty)) /
               static_cast<double>(bid_qty + ask_qty);
    }

private:
    MicrostructureParams params_;
    TradeFlowTracker trade_flow_;
};

} // namespace trading::pricing

#endif // TRADING_PRICING_MID_PRICE_MODEL_HPP
