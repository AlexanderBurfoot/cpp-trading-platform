#pragma once

/**
 * @file greeks.hpp
 * @brief Options Greeks calculations
 * 
 * Greeks measure the sensitivity of option prices to various factors:
 * - Delta: Sensitivity to underlying price
 * - Gamma: Rate of change of delta
 * - Theta: Time decay
 * - Vega: Sensitivity to volatility
 * - Rho: Sensitivity to interest rates
 * 
 * These are essential for:
 * 1. Hedging options positions
 * 2. Risk management
 * 3. Position sizing
 * 4. P&L attribution
 */

#ifndef TRADING_PRICING_GREEKS_HPP
#define TRADING_PRICING_GREEKS_HPP

#include <cmath>
#include <numbers>

namespace trading::pricing {

//=============================================================================
// Constants
//=============================================================================

constexpr double PI = std::numbers::pi;
constexpr double SQRT_2PI = 2.506628274631000502415765284811;

//=============================================================================
// Normal Distribution Functions
//=============================================================================

/**
 * @brief Standard normal probability density function
 */
inline double norm_pdf(double x) noexcept {
    return std::exp(-0.5 * x * x) / SQRT_2PI;
}

/**
 * @brief Standard normal cumulative distribution function
 * 
 * Uses Abramowitz and Stegun approximation (accuracy ~1e-7)
 */
inline double norm_cdf(double x) noexcept {
    // Constants for approximation
    constexpr double a1 = 0.254829592;
    constexpr double a2 = -0.284496736;
    constexpr double a3 = 1.421413741;
    constexpr double a4 = -1.453152027;
    constexpr double a5 = 1.061405429;
    constexpr double p = 0.3275911;

    int sign = (x >= 0) ? 1 : -1;
    x = std::abs(x);

    double t = 1.0 / (1.0 + p * x);
    double t2 = t * t;
    double t3 = t2 * t;
    double t4 = t3 * t;
    double t5 = t4 * t;

    double y = 1.0 - (a1 * t + a2 * t2 + a3 * t3 + a4 * t4 + a5 * t5) * std::exp(-x * x / 2.0);

    return 0.5 * (1.0 + sign * y);
}

//=============================================================================
// Greeks Structure
//=============================================================================

/**
 * @brief Container for all option Greeks
 */
struct Greeks {
    double delta = 0.0; ///< dV/dS - price sensitivity
    double gamma = 0.0; ///< d²V/dS² - delta sensitivity
    double theta = 0.0; ///< dV/dt - time decay (per day)
    double vega = 0.0;  ///< dV/dσ - volatility sensitivity (per 1% vol)
    double rho = 0.0;   ///< dV/dr - rate sensitivity (per 1% rate)

    // Second-order Greeks (optional, for advanced risk)
    double vanna = 0.0; ///< d²V/dSdσ - delta sensitivity to vol
    double volga = 0.0; ///< d²V/dσ² - vega sensitivity to vol (vomma)
    double charm = 0.0; ///< d²V/dSdt - delta decay

    // Computed values
    double price = 0.0; ///< Option price
    double iv = 0.0;    ///< Implied volatility used

    /**
     * @brief Scale Greeks to notional
     */
    Greeks scaled(double notional) const noexcept {
        Greeks result = *this;
        result.delta *= notional;
        result.gamma *= notional;
        result.theta *= notional;
        result.vega *= notional;
        result.rho *= notional;
        result.vanna *= notional;
        result.volga *= notional;
        result.charm *= notional;
        result.price *= notional;
        return result;
    }

    /**
     * @brief Add Greeks (for portfolio aggregation)
     */
    Greeks& operator+=(const Greeks& other) noexcept {
        delta += other.delta;
        gamma += other.gamma;
        theta += other.theta;
        vega += other.vega;
        rho += other.rho;
        vanna += other.vanna;
        volga += other.volga;
        charm += other.charm;
        price += other.price;
        return *this;
    }

    Greeks operator+(const Greeks& other) const noexcept {
        Greeks result = *this;
        result += other;
        return result;
    }

    /**
     * @brief Negate Greeks (for short positions)
     */
    Greeks operator-() const noexcept {
        Greeks result;
        result.delta = -delta;
        result.gamma = -gamma;
        result.theta = -theta;
        result.vega = -vega;
        result.rho = -rho;
        result.vanna = -vanna;
        result.volga = -volga;
        result.charm = -charm;
        result.price = -price;
        result.iv = iv;
        return result;
    }
};

//=============================================================================
// Black-Scholes Greeks Calculator
//=============================================================================

/**
 * @brief Option type
 */
enum class OptionType : uint8_t { CALL = 0, PUT = 1 };

/**
 * @brief Black-Scholes parameters
 */
struct BSParams {
    double S;     ///< Spot price
    double K;     ///< Strike price
    double T;     ///< Time to expiry (years)
    double r;     ///< Risk-free rate (annualized)
    double q;     ///< Dividend yield (annualized)
    double sigma; ///< Volatility (annualized)
    OptionType type;
};

/**
 * @brief Calculate Black-Scholes Greeks
 * 
 * Standard Black-Scholes with continuous dividend yield.
 * 
 * @param params Black-Scholes parameters
 * @return Greeks structure with all sensitivities
 */
inline Greeks calculate_bs_greeks(const BSParams& params) noexcept {
    Greeks greeks;
    greeks.iv = params.sigma;

    const double S = params.S;
    const double K = params.K;
    const double T = params.T;
    const double r = params.r;
    const double q = params.q;
    const double sigma = params.sigma;
    const bool is_call = (params.type == OptionType::CALL);

    // Handle edge cases
    if (T <= 0.0 || sigma <= 0.0 || S <= 0.0 || K <= 0.0) {
        if (T > 0.0 && S > 0.0 && K > 0.0) {
            // Zero volatility but time remains: the payoff is deterministic, so the
            // value is the discounted forward intrinsic, not the raw spot intrinsic.
            const double fwd = S * std::exp(-q * T);
            const double disc_k = K * std::exp(-r * T);
            if (is_call) {
                greeks.price = std::max(0.0, fwd - disc_k);
                greeks.delta = (fwd > disc_k) ? std::exp(-q * T) : 0.0;
            } else {
                greeks.price = std::max(0.0, disc_k - fwd);
                greeks.delta = (fwd < disc_k) ? -std::exp(-q * T) : 0.0;
            }
        } else if (is_call) {
            // At/after expiry: plain intrinsic.
            greeks.price = std::max(0.0, S - K);
            greeks.delta = (S > K) ? 1.0 : 0.0;
        } else {
            greeks.price = std::max(0.0, K - S);
            greeks.delta = (S < K) ? -1.0 : 0.0;
        }
        return greeks;
    }

    // Calculate d1 and d2
    const double sqrt_T = std::sqrt(T);
    const double sigma_sqrt_T = sigma * sqrt_T;

    const double d1 = (std::log(S / K) + (r - q + 0.5 * sigma * sigma) * T) / sigma_sqrt_T;
    const double d2 = d1 - sigma_sqrt_T;

    // Normal distribution values
    const double N_d1 = norm_cdf(d1);
    const double N_d2 = norm_cdf(d2);
    const double N_neg_d1 = norm_cdf(-d1);
    const double N_neg_d2 = norm_cdf(-d2);
    const double n_d1 = norm_pdf(d1);

    // Discount factors
    const double exp_neg_qT = std::exp(-q * T);
    const double exp_neg_rT = std::exp(-r * T);

    // Price
    if (is_call) {
        greeks.price = S * exp_neg_qT * N_d1 - K * exp_neg_rT * N_d2;
    } else {
        greeks.price = K * exp_neg_rT * N_neg_d2 - S * exp_neg_qT * N_neg_d1;
    }

    // Delta
    if (is_call) {
        greeks.delta = exp_neg_qT * N_d1;
    } else {
        greeks.delta = -exp_neg_qT * N_neg_d1;
    }

    // Gamma (same for call and put)
    greeks.gamma = exp_neg_qT * n_d1 / (S * sigma_sqrt_T);

    // Theta (per year, we'll convert to per day)
    double theta_year;
    if (is_call) {
        theta_year = -S * exp_neg_qT * n_d1 * sigma / (2.0 * sqrt_T) - r * K * exp_neg_rT * N_d2 +
                     q * S * exp_neg_qT * N_d1;
    } else {
        theta_year = -S * exp_neg_qT * n_d1 * sigma / (2.0 * sqrt_T) +
                     r * K * exp_neg_rT * N_neg_d2 - q * S * exp_neg_qT * N_neg_d1;
    }
    greeks.theta = theta_year / 365.0; // Per calendar day

    // Vega (same for call and put, per 1% vol move)
    greeks.vega = S * exp_neg_qT * n_d1 * sqrt_T / 100.0;

    // Rho (per 1% rate move)
    if (is_call) {
        greeks.rho = K * T * exp_neg_rT * N_d2 / 100.0;
    } else {
        greeks.rho = -K * T * exp_neg_rT * N_neg_d2 / 100.0;
    }

    // Second-order Greeks

    // Vanna: dDelta/dVol = dVega/dSpot
    greeks.vanna = -exp_neg_qT * n_d1 * d2 / sigma / 100.0;

    // Volga (Vomma): dVega/dVol
    greeks.volga = greeks.vega * d1 * d2 / sigma;

    // Charm: dDelta/dTime
    if (is_call) {
        greeks.charm =
            -exp_neg_qT * (n_d1 * (r - q - d2 * sigma / (2.0 * sqrt_T)) / (sigma_sqrt_T)-q * N_d1);
    } else {
        greeks.charm =
            -exp_neg_qT *
            (n_d1 * (r - q - d2 * sigma / (2.0 * sqrt_T)) / (sigma_sqrt_T) + q * N_neg_d1);
    }
    greeks.charm /= 365.0; // Per calendar day

    return greeks;
}

//=============================================================================
// Implied Volatility Calculation
//=============================================================================

/**
 * @brief Calculate implied volatility using Newton-Raphson
 * 
 * @param market_price Observed option price
 * @param S Spot price
 * @param K Strike price
 * @param T Time to expiry (years)
 * @param r Risk-free rate
 * @param q Dividend yield
 * @param type Option type (call/put)
 * @param initial_guess Starting point for iteration
 * @param tolerance Convergence tolerance
 * @param max_iterations Maximum iterations
 * @return Implied volatility, or NaN if failed to converge
 */
inline double calculate_implied_vol(double market_price, double S, double K, double T, double r,
                                    double q, OptionType type, double initial_guess = 0.20,
                                    double tolerance = 1e-8, int max_iterations = 100) noexcept {
    // Check for arbitrage violations
    double intrinsic = (type == OptionType::CALL)
                           ? std::max(0.0, S * std::exp(-q * T) - K * std::exp(-r * T))
                           : std::max(0.0, K * std::exp(-r * T) - S * std::exp(-q * T));

    if (market_price < intrinsic - tolerance) {
        return std::nan(""); // Arbitrage violation
    }

    double sigma = initial_guess;

    for (int i = 0; i < max_iterations; ++i) {
        BSParams params{S, K, T, r, q, sigma, type};
        Greeks greeks = calculate_bs_greeks(params);

        double diff = greeks.price - market_price;

        if (std::abs(diff) < tolerance) {
            return sigma;
        }

        // Vega is per 1% move, so multiply by 100 for derivative
        double vega = greeks.vega * 100.0;

        if (std::abs(vega) < 1e-12) {
            // Vega too small, can't converge
            break;
        }

        sigma -= diff / vega;

        // Keep sigma in reasonable bounds
        sigma = std::max(0.001, std::min(5.0, sigma));
    }

    return std::nan(""); // Failed to converge
}

//=============================================================================
// Portfolio Greeks Aggregation
//=============================================================================

/**
 * @brief Aggregate Greeks for a portfolio of options
 */
class PortfolioGreeks {
public:
    void add_position(const Greeks& greeks, double quantity) {
        if (quantity >= 0) {
            total_ += greeks.scaled(quantity);
        } else {
            total_ += (-greeks).scaled(-quantity);
        }
    }

    void clear() { total_ = Greeks{}; }

    const Greeks& total() const noexcept { return total_; }

    // Convenience accessors
    double delta() const noexcept { return total_.delta; }
    double gamma() const noexcept { return total_.gamma; }
    double theta() const noexcept { return total_.theta; }
    double vega() const noexcept { return total_.vega; }
    double rho() const noexcept { return total_.rho; }

    /**
     * @brief Calculate delta-equivalent position
     * 
     * How many shares would hedge the delta?
     */
    double delta_shares() const noexcept {
        return -total_.delta; // Negative because we hedge
    }

    /**
     * @brief Estimate P&L for a spot move
     * 
     * Uses Taylor expansion: dP ≈ Δ·dS + ½Γ·dS²
     */
    double estimate_pnl_spot_move(double dS) const noexcept {
        return total_.delta * dS + 0.5 * total_.gamma * dS * dS;
    }

    /**
     * @brief Estimate P&L for a volatility move
     * 
     * Uses Taylor expansion: dP ≈ V·dσ + ½Volga·dσ²
     * Note: dσ is in percentage points (1 = 1% vol move)
     */
    double estimate_pnl_vol_move(double d_sigma_pct) const noexcept {
        return total_.vega * d_sigma_pct + 0.5 * total_.volga * d_sigma_pct * d_sigma_pct;
    }

private:
    Greeks total_;
};

} // namespace trading::pricing

#endif // TRADING_PRICING_GREEKS_HPP
