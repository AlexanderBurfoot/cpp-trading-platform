#pragma once

/**
 * @file etf_model.hpp
 * @brief ETF pricing model based on Net Asset Value (NAV)
 * 
 * ETFs (Exchange Traded Funds) track a basket of underlying securities.
 * The fair value of an ETF is approximately:
 *   NAV = Σ(weight_i × price_i) / divisor
 * 
 * This model:
 * 1. Maintains basket composition
 * 2. Calculates real-time NAV from underlying prices
 * 3. Identifies arbitrage opportunities (ETF vs NAV spread)
 * 
 * Used by:
 * - ETF market makers
 * - Statistical arbitrage strategies
 * - Index arbitrage desks
 */

#ifndef TRADING_PRICING_ETF_MODEL_HPP
#define TRADING_PRICING_ETF_MODEL_HPP

#include "../../types.hpp"
#include "../../order_book.hpp"
#include <unordered_map>
#include <vector>
#include <cmath>
#include <optional>
#include <algorithm>
#include <numeric>

namespace trading::pricing {

//=============================================================================
// Basket Component
//=============================================================================

/**
 * @brief Single component in an ETF basket
 */
struct BasketComponent {
    InstrumentId instrument; ///< Underlying instrument
    double shares;           ///< Number of shares per creation unit
    double weight;           ///< Portfolio weight (for display, not calculation)
    std::string symbol;      ///< Human-readable symbol

    // Market data state
    Price last_bid;
    Price last_ask;
    Price last_price; ///< Last trade or mid
    Timestamp last_update;
    bool is_stale = true; ///< True if data is too old

    Price mid() const {
        if (last_bid.is_valid() && last_ask.is_valid()) {
            return Price((last_bid.ticks() + last_ask.ticks()) / 2);
        }
        return last_price;
    }
};

//=============================================================================
// ETF Definition
//=============================================================================

/**
 * @brief ETF basket definition
 */
struct ETFDefinition {
    InstrumentId etf_instrument;  ///< The ETF instrument ID
    std::string symbol;           ///< ETF symbol (e.g., "SPY")
    double divisor = 1.0;         ///< NAV divisor
    double creation_unit = 50000; ///< Shares per creation unit
    double expense_ratio = 0.0;   ///< Annual expense ratio

    std::vector<BasketComponent> components;

    /**
     * @brief Add a component to the basket
     */
    void add_component(InstrumentId inst, double shares, const std::string& sym = "",
                       double weight = 0.0) {
        BasketComponent comp;
        comp.instrument = inst;
        comp.shares = shares;
        comp.symbol = sym;
        comp.weight = weight;
        components.push_back(comp);
    }

    /**
     * @brief Normalize weights to sum to 1
     */
    void normalize_weights() {
        double total =
            std::accumulate(components.begin(), components.end(), 0.0,
                            [](double sum, const BasketComponent& c) { return sum + c.weight; });

        if (total > 0) {
            for (auto& c : components) {
                c.weight /= total;
            }
        }
    }
};

//=============================================================================
// ETF NAV Result
//=============================================================================

/**
 * @brief Result of ETF NAV calculation
 */
struct ETFNavResult {
    Price nav;     ///< Calculated NAV per share
    Price nav_bid; ///< NAV using component bids (for selling ETF)
    Price nav_ask; ///< NAV using component asks (for buying ETF)

    Price etf_bid; ///< Current ETF bid
    Price etf_ask; ///< Current ETF ask
    Price etf_mid; ///< Current ETF mid

    // Arbitrage signals
    double premium_discount; ///< (ETF - NAV) / NAV as percentage
    Price bid_arb;           ///< Buy ETF, sell basket profit (negative = no arb)
    Price ask_arb;           ///< Sell ETF, buy basket profit (negative = no arb)

    // Quality metrics
    int components_priced; ///< Number of components with valid prices
    int components_total;  ///< Total number of components
    int stale_components;  ///< Number of stale components
    double coverage;       ///< Percentage of basket priced by value

    Timestamp computed_at;

    bool is_valid() const {
        return nav.is_valid() && coverage > 0.95; // Need 95% coverage
    }

    bool has_buy_arb() const { return bid_arb.ticks() > 0; }

    bool has_sell_arb() const { return ask_arb.ticks() > 0; }
};

//=============================================================================
// ETF Pricing Model Configuration
//=============================================================================

struct ETFPricingParams {
    double stale_threshold_ms = 1000;  ///< Data older than this is stale
    double min_coverage = 0.90;        ///< Minimum basket coverage for valid NAV
    bool use_bid_ask_nav = true;       ///< Calculate bid/ask NAV for arb
    double transaction_cost_bps = 1.0; ///< Assumed round-trip cost in bps
};

//=============================================================================
// ETF Pricing Model
//=============================================================================

/**
 * @brief Calculates ETF fair value from underlying basket
 */
class ETFPricingModel {
public:
    using Params = ETFPricingParams;

    explicit ETFPricingModel(const Params& params = Params{}) : params_(params) {}

    /**
     * @brief Register an ETF for pricing
     */
    void register_etf(const ETFDefinition& def) {
        etfs_[def.etf_instrument] = def;

        // Build reverse mapping: component -> ETFs that contain it
        for (const auto& comp : def.components) {
            component_to_etfs_[comp.instrument].push_back(def.etf_instrument);
        }
    }

    /**
     * @brief Update component price from market data
     */
    void update_component(InstrumentId instrument, const OrderBookSnapshot& book) {
        Timestamp now_ts = now();

        for (auto& [etf_id, etf] : etfs_) {
            for (auto& comp : etf.components) {
                if (comp.instrument == instrument) {
                    comp.last_bid = book.best_bid();
                    comp.last_ask = book.best_ask();
                    comp.last_price = book.mid_price();
                    comp.last_update = now_ts;
                    comp.is_stale = false;
                }
            }
        }
    }

    /**
     * @brief Update ETF market data
     */
    void update_etf(InstrumentId etf_id, const OrderBookSnapshot& book) {
        auto it = etfs_.find(etf_id);
        if (it == etfs_.end()) return;

        etf_bids_[etf_id] = book.best_bid();
        etf_asks_[etf_id] = book.best_ask();
    }

    /**
     * @brief Calculate NAV for an ETF
     */
    ETFNavResult calculate_nav(InstrumentId etf_id) {
        ETFNavResult result;
        result.computed_at = now();

        auto it = etfs_.find(etf_id);
        if (it == etfs_.end()) {
            return result; // Unknown ETF
        }

        const auto& etf = it->second;
        Timestamp now_ts = now();

        // Calculate NAV from components
        double nav_value = 0.0;
        double nav_bid_value = 0.0;
        double nav_ask_value = 0.0;
        double total_weight = 0.0;
        double priced_weight = 0.0;

        result.components_total = static_cast<int>(etf.components.size());
        result.components_priced = 0;
        result.stale_components = 0;

        for (const auto& comp : etf.components) {
            total_weight += std::abs(comp.shares);

            // Check staleness
            bool stale =
                comp.is_stale || to_millis(now_ts - comp.last_update) > params_.stale_threshold_ms;

            if (stale) {
                result.stale_components++;
            }

            // Use mid price for NAV
            if (comp.last_price.is_valid()) {
                double price = comp.last_price.to_double();
                nav_value += comp.shares * price;
                priced_weight += std::abs(comp.shares);
                result.components_priced++;

                if (params_.use_bid_ask_nav && comp.last_bid.is_valid() &&
                    comp.last_ask.is_valid()) {
                    // For selling ETF (redeeming): we sell components at bid
                    // For buying ETF (creating): we buy components at ask
                    if (comp.shares > 0) {
                        nav_bid_value += comp.shares * comp.last_bid.to_double();
                        nav_ask_value += comp.shares * comp.last_ask.to_double();
                    } else {
                        // Short position in basket (rare)
                        nav_bid_value += comp.shares * comp.last_ask.to_double();
                        nav_ask_value += comp.shares * comp.last_bid.to_double();
                    }
                } else {
                    nav_bid_value += comp.shares * price;
                    nav_ask_value += comp.shares * price;
                }
            }
        }

        // Calculate coverage
        result.coverage = (total_weight > 0) ? priced_weight / total_weight : 0.0;

        if (result.coverage < params_.min_coverage) {
            return result; // Not enough coverage
        }

        // Scale to full basket if partial coverage
        double scale = (priced_weight > 0) ? total_weight / priced_weight : 0.0;
        nav_value *= scale;
        nav_bid_value *= scale;
        nav_ask_value *= scale;

        // Apply divisor
        result.nav = Price::from_double(nav_value / etf.divisor);
        result.nav_bid = Price::from_double(nav_bid_value / etf.divisor);
        result.nav_ask = Price::from_double(nav_ask_value / etf.divisor);

        // Get ETF market data
        auto bid_it = etf_bids_.find(etf_id);
        auto ask_it = etf_asks_.find(etf_id);

        if (bid_it != etf_bids_.end()) {
            result.etf_bid = bid_it->second;
        }
        if (ask_it != etf_asks_.end()) {
            result.etf_ask = ask_it->second;
        }

        if (result.etf_bid.is_valid() && result.etf_ask.is_valid()) {
            result.etf_mid = Price((result.etf_bid.ticks() + result.etf_ask.ticks()) / 2);
        }

        // Calculate premium/discount
        if (result.nav.is_valid() && result.etf_mid.is_valid()) {
            result.premium_discount = (result.etf_mid.to_double() - result.nav.to_double()) /
                                      result.nav.to_double() * 100.0; // As percentage
        }

        // Calculate arbitrage opportunities
        // Buy ETF arb: Buy ETF at ask, sell basket at bid
        if (result.etf_ask.is_valid() && result.nav_bid.is_valid()) {
            double arb = result.nav_bid.to_double() - result.etf_ask.to_double();
            // Subtract transaction costs
            double cost = result.etf_ask.to_double() * params_.transaction_cost_bps / 10000.0;
            result.bid_arb = Price::from_double(arb - cost);
        }

        // Sell ETF arb: Sell ETF at bid, buy basket at ask
        if (result.etf_bid.is_valid() && result.nav_ask.is_valid()) {
            double arb = result.etf_bid.to_double() - result.nav_ask.to_double();
            double cost = result.etf_bid.to_double() * params_.transaction_cost_bps / 10000.0;
            result.ask_arb = Price::from_double(arb - cost);
        }

        return result;
    }

    /**
     * @brief Get all ETFs that contain a component
     */
    std::vector<InstrumentId> get_etfs_for_component(InstrumentId component) const {
        auto it = component_to_etfs_.find(component);
        if (it == component_to_etfs_.end()) {
            return {};
        }
        return it->second;
    }

    /**
     * @brief Get ETF definition
     */
    const ETFDefinition* get_etf(InstrumentId etf_id) const {
        auto it = etfs_.find(etf_id);
        return (it != etfs_.end()) ? &it->second : nullptr;
    }

    /**
     * @brief Mark all components as stale (e.g., market close)
     */
    void mark_all_stale() {
        for (auto& [_, etf] : etfs_) {
            for (auto& comp : etf.components) {
                comp.is_stale = true;
            }
        }
    }

    const Params& params() const { return params_; }
    void set_params(const Params& p) { params_ = p; }

private:
    Params params_;
    std::unordered_map<InstrumentId, ETFDefinition> etfs_;
    std::unordered_map<InstrumentId, std::vector<InstrumentId>> component_to_etfs_;

    // ETF market data cache
    std::unordered_map<InstrumentId, Price> etf_bids_;
    std::unordered_map<InstrumentId, Price> etf_asks_;
};

} // namespace trading::pricing

#endif // TRADING_PRICING_ETF_MODEL_HPP
