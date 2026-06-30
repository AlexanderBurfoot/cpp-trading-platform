#pragma once

/**
 * @file var.hpp
 * @brief Value at Risk (VaR) and Expected Shortfall calculations
 * 
 * Implements:
 * - Historical VaR
 * - Parametric (Gaussian) VaR
 * - Monte Carlo VaR
 * - Expected Shortfall (CVaR)
 * - Marginal and Component VaR
 */

#ifndef TRADING_RISK_VAR_HPP
#define TRADING_RISK_VAR_HPP

#include "../types.hpp"
#include <vector>
#include <algorithm>
#include <cmath>
#include <numeric>
#include <random>
#include <stdexcept>

namespace trading::risk {

//=============================================================================
// VaR Result
//=============================================================================

struct VaRResult {
    double var = 0.0;                // Value at Risk (positive = loss)
    double expected_shortfall = 0.0; // CVaR / Expected Shortfall
    double confidence_level = 0.95;
    int horizon_days = 1;

    // Additional metrics
    double mean_return = 0.0;
    double volatility = 0.0;
    int sample_size = 0;

    std::string method;
};

//=============================================================================
// Statistical Utilities
//=============================================================================

class StatUtils {
public:
    static double mean(const std::vector<double>& data) {
        if (data.empty()) return 0;
        return std::accumulate(data.begin(), data.end(), 0.0) / data.size();
    }

    static double variance(const std::vector<double>& data, double mean_val) {
        if (data.size() < 2) return 0;
        double sum = 0;
        for (double x : data)
            sum += (x - mean_val) * (x - mean_val);
        return sum / (data.size() - 1);
    }

    static double std_dev(const std::vector<double>& data) {
        double m = mean(data);
        return std::sqrt(variance(data, m));
    }

    static double percentile(std::vector<double> data, double p) {
        if (data.empty()) return 0;
        std::sort(data.begin(), data.end());
        double idx = p * (data.size() - 1);
        size_t lower = static_cast<size_t>(idx);
        size_t upper = std::min(lower + 1, data.size() - 1);
        double frac = idx - lower;
        return data[lower] * (1 - frac) + data[upper] * frac;
    }

    static double quantile(std::vector<double> data, double q) { return percentile(data, q); }

    // Standard normal inverse (approximation)
    static double norm_inv(double p) {
        // Approximation using Abramowitz and Stegun formula 26.2.23
        if (p <= 0) return -1e10;
        if (p >= 1) return 1e10;

        double t;
        if (p < 0.5) {
            t = std::sqrt(-2.0 * std::log(p));
        } else {
            t = std::sqrt(-2.0 * std::log(1 - p));
        }

        // Coefficients
        double c0 = 2.515517, c1 = 0.802853, c2 = 0.010328;
        double d1 = 1.432788, d2 = 0.189269, d3 = 0.001308;

        double result = t - (c0 + c1 * t + c2 * t * t) / (1 + d1 * t + d2 * t * t + d3 * t * t * t);

        return (p < 0.5) ? -result : result;
    }

    // Covariance between two series
    static double covariance(const std::vector<double>& x, const std::vector<double>& y) {
        if (x.size() != y.size() || x.size() < 2) return 0;
        double mx = mean(x), my = mean(y);
        double sum = 0;
        for (size_t i = 0; i < x.size(); ++i) {
            sum += (x[i] - mx) * (y[i] - my);
        }
        return sum / (x.size() - 1);
    }

    // Correlation
    static double correlation(const std::vector<double>& x, const std::vector<double>& y) {
        double cov = covariance(x, y);
        double sx = std_dev(x), sy = std_dev(y);
        if (sx == 0 || sy == 0) return 0;
        return cov / (sx * sy);
    }
};

//=============================================================================
// Historical VaR Calculator
//=============================================================================

class HistoricalVaR {
public:
    /**
     * @brief Calculate Historical VaR from P&L series
     * @param pnl_series Vector of P&L values (positive = profit)
     * @param confidence Confidence level (e.g., 0.95, 0.99)
     * @param horizon_days Time horizon in days
     */
    VaRResult calculate(const std::vector<double>& pnl_series, double confidence = 0.95,
                        int horizon_days = 1) const {
        VaRResult result;
        result.method = "Historical";
        result.confidence_level = confidence;
        result.horizon_days = horizon_days;
        result.sample_size = pnl_series.size();

        if (pnl_series.size() < 10) {
            return result;
        }

        result.mean_return = StatUtils::mean(pnl_series);
        result.volatility = StatUtils::std_dev(pnl_series);

        // VaR is the negative of the (1-confidence) percentile
        double alpha = 1.0 - confidence;
        result.var = -StatUtils::percentile(pnl_series, alpha);

        // Scale for horizon (square root of time)
        if (horizon_days > 1) {
            result.var *= std::sqrt(horizon_days);
        }

        // Expected Shortfall: average of losses beyond VaR
        std::vector<double> sorted = pnl_series;
        std::sort(sorted.begin(), sorted.end());

        int cutoff = static_cast<int>(alpha * sorted.size());
        if (cutoff > 0) {
            double sum = 0;
            for (int i = 0; i < cutoff; ++i) {
                sum += sorted[i];
            }
            result.expected_shortfall = -sum / cutoff;

            if (horizon_days > 1) {
                result.expected_shortfall *= std::sqrt(horizon_days);
            }
        }

        return result;
    }

    /**
     * @brief Calculate VaR from returns and portfolio value
     */
    VaRResult calculate_from_returns(const std::vector<double>& returns, double portfolio_value,
                                     double confidence = 0.95, int horizon_days = 1) const {
        std::vector<double> pnl;
        pnl.reserve(returns.size());
        for (double r : returns) {
            pnl.push_back(r * portfolio_value);
        }
        return calculate(pnl, confidence, horizon_days);
    }
};

//=============================================================================
// Parametric (Gaussian) VaR Calculator
//=============================================================================

class ParametricVaR {
public:
    /**
     * @brief Calculate Parametric VaR assuming normal distribution
     */
    VaRResult calculate(const std::vector<double>& returns, double portfolio_value,
                        double confidence = 0.95, int horizon_days = 1) const {
        VaRResult result;
        result.method = "Parametric";
        result.confidence_level = confidence;
        result.horizon_days = horizon_days;
        result.sample_size = returns.size();

        if (returns.size() < 10) {
            return result;
        }

        result.mean_return = StatUtils::mean(returns);
        result.volatility = StatUtils::std_dev(returns);

        // Z-score for confidence level
        double z = StatUtils::norm_inv(confidence);

        // Daily VaR = portfolio_value * (z * volatility - mean)
        // For risk, we use negative z since VaR represents potential loss
        double daily_var = portfolio_value * (z * result.volatility - result.mean_return);

        // Scale for horizon
        result.var = daily_var * std::sqrt(horizon_days);

        // Expected Shortfall for normal distribution
        // ES = mu + sigma * phi(z) / (1 - confidence)
        // where phi is standard normal PDF
        double phi_z = std::exp(-0.5 * z * z) / std::sqrt(2 * M_PI);
        double es_factor = phi_z / (1 - confidence);
        result.expected_shortfall = portfolio_value *
                                    (result.volatility * es_factor - result.mean_return) *
                                    std::sqrt(horizon_days);

        return result;
    }

    /**
     * @brief Calculate VaR with given mean and volatility
     */
    VaRResult calculate_direct(double portfolio_value, double mean_return, double volatility,
                               double confidence = 0.95, int horizon_days = 1) const {
        VaRResult result;
        result.method = "Parametric";
        result.confidence_level = confidence;
        result.horizon_days = horizon_days;
        result.mean_return = mean_return;
        result.volatility = volatility;

        double z = StatUtils::norm_inv(confidence);
        result.var = portfolio_value * (z * volatility - mean_return) * std::sqrt(horizon_days);

        double phi_z = std::exp(-0.5 * z * z) / std::sqrt(2 * M_PI);
        result.expected_shortfall = portfolio_value *
                                    (volatility * phi_z / (1 - confidence) - mean_return) *
                                    std::sqrt(horizon_days);

        return result;
    }
};

//=============================================================================
// Monte Carlo VaR Calculator
//=============================================================================

class MonteCarloVaR {
public:
    explicit MonteCarloVaR(unsigned seed = 42) : rng_(seed), normal_(0.0, 1.0) {}

    /**
     * @brief Calculate VaR using Monte Carlo simulation
     */
    VaRResult calculate(double portfolio_value, double mean_return, double volatility,
                        double confidence = 0.95, int horizon_days = 1,
                        int num_simulations = 10000) {
        VaRResult result;
        result.method = "MonteCarlo";
        result.confidence_level = confidence;
        result.horizon_days = horizon_days;
        result.mean_return = mean_return;
        result.volatility = volatility;
        result.sample_size = num_simulations;

        std::vector<double> simulated_pnl(num_simulations);

        double dt = horizon_days / 252.0; // Assuming 252 trading days
        double drift = (mean_return - 0.5 * volatility * volatility) * dt;
        double diffusion = volatility * std::sqrt(dt);

        for (int i = 0; i < num_simulations; ++i) {
            double z = normal_(rng_);
            double return_sim = std::exp(drift + diffusion * z) - 1;
            simulated_pnl[i] = portfolio_value * return_sim;
        }

        // Calculate VaR from simulated distribution
        double alpha = 1.0 - confidence;
        result.var = -StatUtils::percentile(simulated_pnl, alpha);

        // Expected Shortfall
        std::sort(simulated_pnl.begin(), simulated_pnl.end());
        int cutoff = static_cast<int>(alpha * num_simulations);
        if (cutoff > 0) {
            double sum = 0;
            for (int i = 0; i < cutoff; ++i) {
                sum += simulated_pnl[i];
            }
            result.expected_shortfall = -sum / cutoff;
        }

        return result;
    }

    /**
     * @brief Calculate VaR with correlated assets
     */
    VaRResult calculate_portfolio(const std::vector<double>& weights,
                                  const std::vector<double>& mean_returns,
                                  const std::vector<std::vector<double>>& covariance,
                                  double portfolio_value, double confidence = 0.95,
                                  int horizon_days = 1, int num_simulations = 10000) {
        size_t n = weights.size();
        if (n == 0 || mean_returns.size() != n || covariance.size() != n) {
            return VaRResult{};
        }

        // Cholesky decomposition of covariance matrix
        auto cholesky = cholesky_decomposition(covariance);

        VaRResult result;
        result.method = "MonteCarlo-Portfolio";
        result.confidence_level = confidence;
        result.horizon_days = horizon_days;
        result.sample_size = num_simulations;

        std::vector<double> simulated_pnl(num_simulations);
        double dt = horizon_days / 252.0;

        for (int sim = 0; sim < num_simulations; ++sim) {
            // Generate correlated normals
            std::vector<double> z(n), corr_z(n, 0);
            for (size_t i = 0; i < n; ++i)
                z[i] = normal_(rng_);
            for (size_t i = 0; i < n; ++i) {
                for (size_t j = 0; j <= i; ++j) {
                    corr_z[i] += cholesky[i][j] * z[j];
                }
            }

            // Calculate portfolio return
            double portfolio_return = 0;
            for (size_t i = 0; i < n; ++i) {
                double vol = std::sqrt(covariance[i][i]);
                double drift = (mean_returns[i] - 0.5 * vol * vol) * dt;
                double asset_return = std::exp(drift + vol * std::sqrt(dt) * corr_z[i]) - 1;
                portfolio_return += weights[i] * asset_return;
            }

            simulated_pnl[sim] = portfolio_value * portfolio_return;
        }

        double alpha = 1.0 - confidence;
        result.var = -StatUtils::percentile(simulated_pnl, alpha);

        std::sort(simulated_pnl.begin(), simulated_pnl.end());
        int cutoff = static_cast<int>(alpha * num_simulations);
        if (cutoff > 0) {
            double sum = 0;
            for (int i = 0; i < cutoff; ++i)
                sum += simulated_pnl[i];
            result.expected_shortfall = -sum / cutoff;
        }

        return result;
    }

private:
    std::vector<std::vector<double>>
    cholesky_decomposition(const std::vector<std::vector<double>>& A) {
        size_t n = A.size();
        std::vector<std::vector<double>> L(n, std::vector<double>(n, 0));

        for (size_t i = 0; i < n; ++i) {
            for (size_t j = 0; j <= i; ++j) {
                double sum = 0;
                for (size_t k = 0; k < j; ++k)
                    sum += L[i][k] * L[j][k];
                if (i == j) {
                    L[i][j] = std::sqrt(std::max(A[i][i] - sum, 1e-10));
                } else {
                    L[i][j] = (A[i][j] - sum) / L[j][j];
                }
            }
        }
        return L;
    }

    std::mt19937_64 rng_;
    std::normal_distribution<double> normal_;
};

//=============================================================================
// Component and Marginal VaR
//=============================================================================

struct ComponentVaR {
    std::vector<double> marginal_var;         // dVaR/dw for each asset
    std::vector<double> component_var;        // w_i * marginal_var_i
    std::vector<double> percent_contribution; // % contribution to total VaR
    double total_var = 0;
};

class PortfolioVaR {
public:
    /**
     * @brief Calculate portfolio VaR and component contributions
     */
    ComponentVaR calculate_component_var(const std::vector<double>& weights,
                                         const std::vector<double>& volatilities,
                                         const std::vector<std::vector<double>>& correlation,
                                         double portfolio_value, double confidence = 0.95) {

        size_t n = weights.size();
        ComponentVaR result;
        result.marginal_var.resize(n);
        result.component_var.resize(n);
        result.percent_contribution.resize(n);

        // Calculate portfolio volatility
        double port_var = 0;
        for (size_t i = 0; i < n; ++i) {
            for (size_t j = 0; j < n; ++j) {
                port_var +=
                    weights[i] * weights[j] * volatilities[i] * volatilities[j] * correlation[i][j];
            }
        }
        double port_vol = std::sqrt(port_var);

        // Z-score
        double z = StatUtils::norm_inv(confidence);

        // Total VaR
        result.total_var = portfolio_value * z * port_vol;

        // Marginal VaR for each asset
        for (size_t i = 0; i < n; ++i) {
            double cov_with_port = 0;
            for (size_t j = 0; j < n; ++j) {
                cov_with_port += weights[j] * volatilities[i] * volatilities[j] * correlation[i][j];
            }

            // Marginal VaR = z * cov(asset_i, portfolio) / portfolio_vol
            result.marginal_var[i] =
                port_vol > 0 ? portfolio_value * z * cov_with_port / port_vol : 0.0;

            // Component VaR
            result.component_var[i] = weights[i] * result.marginal_var[i];

            // Percent contribution
            result.percent_contribution[i] =
                result.total_var > 0 ? (result.component_var[i] / result.total_var) * 100 : 0;
        }

        return result;
    }

    /**
     * @brief Calculate incremental VaR (VaR with vs without position)
     */
    double incremental_var(const std::vector<double>& current_weights,
                           const std::vector<double>& volatilities,
                           const std::vector<std::vector<double>>& correlation,
                           double portfolio_value, size_t asset_index, double confidence = 0.95) {
        // VaR with current weights
        auto var_with = calculate_component_var(current_weights, volatilities, correlation,
                                                portfolio_value, confidence);

        // Create weights without the asset
        std::vector<double> weights_without = current_weights;
        weights_without[asset_index] = 0;

        // Renormalize (optional - depends on interpretation)
        double sum = 0;
        for (double w : weights_without)
            sum += w;
        if (sum > 0) {
            for (double& w : weights_without)
                w /= sum;
        }

        auto var_without = calculate_component_var(weights_without, volatilities, correlation,
                                                   portfolio_value, confidence);

        return var_with.total_var - var_without.total_var;
    }
};

} // namespace trading::risk

#endif // TRADING_RISK_VAR_HPP
