#pragma once

/**
 * @file options_model.hpp
 * @brief Options pricing model with volatility surface
 * 
 * This model provides:
 * 1. Black-Scholes pricing with Greeks
 * 2. Volatility surface management (strike/expiry grid)
 * 3. Implied volatility calculation
 * 4. Vol surface interpolation
 * 
 * Used by:
 * - Options market makers
 * - Volatility traders
 * - Hedging systems
 */

#ifndef TRADING_PRICING_OPTIONS_MODEL_HPP
#define TRADING_PRICING_OPTIONS_MODEL_HPP

#include "../../types.hpp"
#include "../../order_book.hpp"
#include "../greeks.hpp"

#include <unordered_map>
#include <vector>
#include <map>
#include <cmath>
#include <optional>
#include <algorithm>

namespace trading::pricing {

//=============================================================================
// Option Contract Definition
//=============================================================================

/**
 * @brief Definition of an option contract
 */
struct OptionContract {
    InstrumentId option_id;     ///< Option instrument ID
    InstrumentId underlying_id; ///< Underlying instrument ID
    OptionType type;            ///< Call or put
    double strike;              ///< Strike price
    double expiry_years;        ///< Time to expiry in years
    Timestamp expiry_date;      ///< Actual expiry timestamp
    double multiplier = 100.0;  ///< Contract multiplier (typically 100)
    std::string symbol;         ///< Human-readable symbol

    /**
     * @brief Calculate moneyness (S/K for calls, K/S for puts)
     */
    double moneyness(double spot) const {
        if (type == OptionType::CALL) {
            return spot / strike;
        } else {
            return strike / spot;
        }
    }

    /**
     * @brief Log-moneyness ln(K/S)
     */
    double log_moneyness(double spot) const { return std::log(strike / spot); }
};

//=============================================================================
// Volatility Surface
//=============================================================================

/**
 * @brief Single point on the volatility surface
 */
struct VolPoint {
    double strike;
    double expiry;  ///< Time to expiry in years
    double vol;     ///< Implied volatility
    double bid_vol; ///< Bid implied vol (optional)
    double ask_vol; ///< Ask implied vol (optional)
    Timestamp updated;
    bool is_stale = true;
};

/**
 * @brief Volatility surface for an underlying
 * 
 * Stores implied vols by (strike, expiry) and provides interpolation.
 */
class VolatilitySurface {
public:
    explicit VolatilitySurface(InstrumentId underlying)
        : underlying_(underlying), atm_vol_(0.20) // Default 20% vol
          ,
          skew_slope_(-0.10) // Typical equity skew
          ,
          term_slope_(0.0) {}

    /**
     * @brief Update a single vol point
     */
    void update_vol(double strike, double expiry, double vol, double bid_vol = 0.0,
                    double ask_vol = 0.0) {
        VolKey key{strike, expiry};
        VolPoint& point = surface_[key];
        point.strike = strike;
        point.expiry = expiry;
        point.vol = vol;
        point.bid_vol = (bid_vol > 0) ? bid_vol : vol;
        point.ask_vol = (ask_vol > 0) ? ask_vol : vol;
        point.updated = now();
        point.is_stale = false;

        // Update ATM vol if this is near-ATM
        if (std::abs(strike - atm_strike_) < 0.01 * atm_strike_ && expiry < 0.1) { // Short-dated
            atm_vol_ = vol;
        }
    }

    /**
     * @brief Get interpolated vol for any (strike, expiry)
     * 
     * Uses simple linear interpolation. Production systems use
     * more sophisticated methods (SABR, SVI, etc.)
     */
    double get_vol(double strike, double expiry, double spot) const {
        // First try exact match
        VolKey key{strike, expiry};
        auto it = surface_.find(key);
        if (it != surface_.end() && !it->second.is_stale) {
            return it->second.vol;
        }

        // Fall back to parametric model
        return parametric_vol(strike, expiry, spot);
    }

    /**
     * @brief Get bid vol for a strike/expiry
     */
    double get_bid_vol(double strike, double expiry, double spot) const {
        VolKey key{strike, expiry};
        auto it = surface_.find(key);
        if (it != surface_.end() && !it->second.is_stale) {
            return it->second.bid_vol;
        }
        return parametric_vol(strike, expiry, spot) - 0.005; // 0.5% vol bid/ask
    }

    /**
     * @brief Get ask vol for a strike/expiry
     */
    double get_ask_vol(double strike, double expiry, double spot) const {
        VolKey key{strike, expiry};
        auto it = surface_.find(key);
        if (it != surface_.end() && !it->second.is_stale) {
            return it->second.ask_vol;
        }
        return parametric_vol(strike, expiry, spot) + 0.005; // 0.5% vol bid/ask
    }

    /**
     * @brief Set ATM reference for parametric model
     */
    void set_atm_reference(double spot, double atm_vol) {
        atm_strike_ = spot;
        atm_vol_ = atm_vol;
    }

    /**
     * @brief Set skew parameters
     */
    void set_skew(double slope) { skew_slope_ = slope; }

    /**
     * @brief Set term structure slope
     */
    void set_term_slope(double slope) { term_slope_ = slope; }

    /**
     * @brief Mark all points as stale
     */
    void mark_stale() {
        for (auto& [_, point] : surface_) {
            point.is_stale = true;
        }
    }

    /**
     * @brief Get all vol points (for display/debugging)
     */
    std::vector<VolPoint> get_all_points() const {
        std::vector<VolPoint> result;
        for (const auto& [_, point] : surface_) {
            result.push_back(point);
        }
        return result;
    }

    InstrumentId underlying() const { return underlying_; }
    double atm_vol() const { return atm_vol_; }

private:
    /**
     * @brief Simple parametric vol model
     * 
     * Vol(K,T) = ATM_vol + skew * ln(K/S) / sqrt(T) + term * sqrt(T)
     */
    double parametric_vol(double strike, double expiry, double spot) const {
        double log_money = std::log(strike / spot);
        double sqrt_t = std::sqrt(std::max(expiry, 0.001));

        double vol = atm_vol_;
        vol += skew_slope_ * log_money / sqrt_t; // Skew (steeper for short expiry)
        vol += term_slope_ * sqrt_t;             // Term structure

        // Floor at 1%, cap at 200%
        return std::max(0.01, std::min(2.0, vol));
    }

    struct VolKey {
        double strike;
        double expiry;

        bool operator==(const VolKey& other) const {
            return std::abs(strike - other.strike) < 0.01 &&
                   std::abs(expiry - other.expiry) < 0.001;
        }
    };

    struct VolKeyHash {
        size_t operator()(const VolKey& k) const {
            // Quantize to grid for hashing
            int64_t s = static_cast<int64_t>(k.strike * 100);
            int64_t e = static_cast<int64_t>(k.expiry * 1000);
            return std::hash<int64_t>()(s) ^ (std::hash<int64_t>()(e) << 16);
        }
    };

    InstrumentId underlying_;
    std::unordered_map<VolKey, VolPoint, VolKeyHash> surface_;

    // Parametric model parameters
    double atm_strike_ = 100.0;
    double atm_vol_;
    double skew_slope_;
    double term_slope_;
};

//=============================================================================
// Options Pricing Result
//=============================================================================

/**
 * @brief Result of option pricing calculation
 */
struct OptionPriceResult {
    Price theo;     ///< Theoretical price
    Price theo_bid; ///< Theo using bid vol
    Price theo_ask; ///< Theo using ask vol
    Greeks greeks;  ///< All Greeks

    double implied_vol; ///< Vol used for pricing
    double underlying_price;
    double strike;
    double time_to_expiry;
    OptionType type;

    Timestamp computed_at;
    bool is_valid = false;

    /**
     * @brief Calculate edge (market price - theo)
     */
    Price edge(Price market_price) const { return Price(market_price.ticks() - theo.ticks()); }

    /**
     * @brief Check if market price is within theo bid/ask
     */
    bool is_fair(Price market_price) const {
        return market_price >= theo_bid && market_price <= theo_ask;
    }
};

//=============================================================================
// Options Pricing Model Configuration
//=============================================================================

struct OptionsPricingParams {
    double risk_free_rate = 0.05; ///< Default risk-free rate
    double dividend_yield = 0.01; ///< Default dividend yield
    double vol_spread = 0.01;     ///< Vol bid/ask spread for theo
    bool use_vol_surface = true;  ///< Use surface vs flat vol
    double default_vol = 0.20;    ///< Default if no surface
};

//=============================================================================
// Options Pricing Model
//=============================================================================

/**
 * @brief Comprehensive options pricing engine
 */
class OptionsPricingModel {
public:
    using Params = OptionsPricingParams;

    explicit OptionsPricingModel(const Params& params = Params{}) : params_(params) {}

    /**
     * @brief Register an option contract
     */
    void register_option(const OptionContract& contract) {
        options_[contract.option_id] = contract;
        option_by_underlying_[contract.underlying_id].push_back(contract.option_id);
    }

    /**
     * @brief Get or create volatility surface for underlying
     */
    VolatilitySurface& get_surface(InstrumentId underlying) {
        auto it = surfaces_.find(underlying);
        if (it == surfaces_.end()) {
            surfaces_.emplace(underlying, VolatilitySurface(underlying));
            return surfaces_.at(underlying);
        }
        return it->second;
    }

    /**
     * @brief Update underlying price
     */
    void update_underlying(InstrumentId underlying, Price price) {
        underlying_prices_[underlying] = price;
    }

    /**
     * @brief Calculate option theoretical value
     */
    OptionPriceResult price_option(InstrumentId option_id) {
        OptionPriceResult result;
        result.computed_at = now();

        // Find option contract
        auto opt_it = options_.find(option_id);
        if (opt_it == options_.end()) {
            return result;
        }
        const auto& contract = opt_it->second;

        // Get underlying price
        auto price_it = underlying_prices_.find(contract.underlying_id);
        if (price_it == underlying_prices_.end() || !price_it->second.is_valid()) {
            return result;
        }
        double spot = price_it->second.to_double();

        // Get volatility
        double vol = params_.default_vol;
        double bid_vol = vol - params_.vol_spread / 2;
        double ask_vol = vol + params_.vol_spread / 2;

        if (params_.use_vol_surface) {
            auto surf_it = surfaces_.find(contract.underlying_id);
            if (surf_it != surfaces_.end()) {
                vol = surf_it->second.get_vol(contract.strike, contract.expiry_years, spot);
                bid_vol = surf_it->second.get_bid_vol(contract.strike, contract.expiry_years, spot);
                ask_vol = surf_it->second.get_ask_vol(contract.strike, contract.expiry_years, spot);
            }
        }

        // Price with mid vol
        BSParams bs_params{spot,
                           contract.strike,
                           contract.expiry_years,
                           params_.risk_free_rate,
                           params_.dividend_yield,
                           vol,
                           contract.type};

        result.greeks = calculate_bs_greeks(bs_params);
        result.theo = Price::from_double(result.greeks.price * contract.multiplier);
        result.implied_vol = vol;

        // Price with bid vol
        bs_params.sigma = bid_vol;
        auto bid_greeks = calculate_bs_greeks(bs_params);
        result.theo_bid = Price::from_double(bid_greeks.price * contract.multiplier);

        // Price with ask vol
        bs_params.sigma = ask_vol;
        auto ask_greeks = calculate_bs_greeks(bs_params);
        result.theo_ask = Price::from_double(ask_greeks.price * contract.multiplier);

        // Scale Greeks to contract multiplier
        result.greeks = result.greeks.scaled(contract.multiplier);

        // Fill in result metadata
        result.underlying_price = spot;
        result.strike = contract.strike;
        result.time_to_expiry = contract.expiry_years;
        result.type = contract.type;
        result.is_valid = true;

        return result;
    }

    /**
     * @brief Price all options on an underlying
     */
    std::vector<OptionPriceResult> price_chain(InstrumentId underlying) {
        std::vector<OptionPriceResult> results;

        auto it = option_by_underlying_.find(underlying);
        if (it == option_by_underlying_.end()) {
            return results;
        }

        for (const auto& opt_id : it->second) {
            results.push_back(price_option(opt_id));
        }

        return results;
    }

    /**
     * @brief Calculate implied vol from market price
     */
    std::optional<double> calculate_iv(InstrumentId option_id, Price market_price) {
        auto opt_it = options_.find(option_id);
        if (opt_it == options_.end()) {
            return std::nullopt;
        }
        const auto& contract = opt_it->second;

        auto price_it = underlying_prices_.find(contract.underlying_id);
        if (price_it == underlying_prices_.end()) {
            return std::nullopt;
        }
        double spot = price_it->second.to_double();

        double option_price = market_price.to_double() / contract.multiplier;

        double iv =
            calculate_implied_vol(option_price, spot, contract.strike, contract.expiry_years,
                                  params_.risk_free_rate, params_.dividend_yield, contract.type);

        if (std::isnan(iv)) {
            return std::nullopt;
        }

        return iv;
    }

    /**
     * @brief Update vol surface from market price
     */
    void fit_iv(InstrumentId option_id, Price market_price) {
        auto iv = calculate_iv(option_id, market_price);
        if (!iv) return;

        auto opt_it = options_.find(option_id);
        if (opt_it == options_.end()) return;
        const auto& contract = opt_it->second;

        auto& surface = get_surface(contract.underlying_id);
        surface.update_vol(contract.strike, contract.expiry_years, *iv);
    }

    /**
     * @brief Get portfolio Greeks across all options
     */
    PortfolioGreeks
    calculate_portfolio_greeks(const std::unordered_map<InstrumentId, SignedQuantity>& positions) {
        PortfolioGreeks portfolio;

        for (const auto& [opt_id, qty] : positions) {
            if (qty == 0) continue;

            auto result = price_option(opt_id);
            if (result.is_valid) {
                portfolio.add_position(result.greeks, static_cast<double>(qty));
            }
        }

        return portfolio;
    }

    /**
     * @brief Get option contract definition
     */
    const OptionContract* get_option(InstrumentId option_id) const {
        auto it = options_.find(option_id);
        return (it != options_.end()) ? &it->second : nullptr;
    }

    const Params& params() const { return params_; }
    void set_params(const Params& p) { params_ = p; }

private:
    Params params_;
    std::unordered_map<InstrumentId, OptionContract> options_;
    std::unordered_map<InstrumentId, std::vector<InstrumentId>> option_by_underlying_;
    std::unordered_map<InstrumentId, VolatilitySurface> surfaces_;
    std::unordered_map<InstrumentId, Price> underlying_prices_;
};

} // namespace trading::pricing

#endif // TRADING_PRICING_OPTIONS_MODEL_HPP
