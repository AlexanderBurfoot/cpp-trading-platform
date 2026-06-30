#pragma once

/**
 * @file optimizer.hpp
 * @brief Portfolio Optimization Algorithms
 * 
 * Implements:
 * - Mean-variance optimization (Markowitz)
 * - Minimum variance portfolio
 * - Maximum Sharpe ratio
 * - Risk parity
 * - Black-Litterman model
 */

#ifndef TRADING_PORTFOLIO_OPTIMIZER_HPP
#define TRADING_PORTFOLIO_OPTIMIZER_HPP

#include "../types.hpp"
#include <vector>
#include <cmath>
#include <algorithm>
#include <numeric>
#include <stdexcept>
#include <limits>

namespace trading::portfolio {

//=============================================================================
// Optimization Result
//=============================================================================

struct OptimizationResult {
    std::vector<double> weights;
    double expected_return = 0;
    double volatility = 0;
    double sharpe_ratio = 0;

    bool success = false;
    std::string message;
    int iterations = 0;

    // Risk contributions (for risk parity)
    std::vector<double> risk_contributions;
    std::vector<double> marginal_risks;
};

//=============================================================================
// Constraints
//=============================================================================

struct PortfolioConstraints {
    double min_weight = 0.0;    // Minimum weight per asset (0 = no short)
    double max_weight = 1.0;    // Maximum weight per asset
    double target_return = -1;  // Target return (-1 = not specified)
    double max_volatility = -1; // Max volatility constraint
    bool long_only = true;      // No short selling
    bool fully_invested = true; // Weights sum to 1

    std::vector<double> min_weights; // Per-asset minimums
    std::vector<double> max_weights; // Per-asset maximums

    // Sector constraints
    std::vector<int> sector_ids;    // Sector for each asset
    std::vector<double> sector_max; // Max weight per sector
};

//=============================================================================
// Matrix Utilities
//=============================================================================

class MatrixOps {
public:
    using Matrix = std::vector<std::vector<double>>;
    using Vector = std::vector<double>;

    static Vector multiply(const Matrix& A, const Vector& x) {
        Vector result(A.size(), 0);
        for (size_t i = 0; i < A.size(); ++i) {
            for (size_t j = 0; j < x.size(); ++j) {
                result[i] += A[i][j] * x[j];
            }
        }
        return result;
    }

    static double dot(const Vector& a, const Vector& b) {
        double sum = 0;
        for (size_t i = 0; i < a.size(); ++i)
            sum += a[i] * b[i];
        return sum;
    }

    static double quadratic_form(const Vector& x, const Matrix& A) {
        // x' * A * x
        Vector Ax = multiply(A, x);
        return dot(x, Ax);
    }

    static Matrix inverse_2x2(const Matrix& A) {
        double det = A[0][0] * A[1][1] - A[0][1] * A[1][0];
        if (std::abs(det) < 1e-10) throw std::runtime_error("Matrix is singular");
        Matrix inv(2, Vector(2));
        inv[0][0] = A[1][1] / det;
        inv[0][1] = -A[0][1] / det;
        inv[1][0] = -A[1][0] / det;
        inv[1][1] = A[0][0] / det;
        return inv;
    }

    // Simple matrix inverse using Gauss-Jordan elimination
    static Matrix inverse(const Matrix& A) {
        size_t n = A.size();
        Matrix aug(n, Vector(2 * n));

        // Create augmented matrix [A | I]
        for (size_t i = 0; i < n; ++i) {
            for (size_t j = 0; j < n; ++j) {
                aug[i][j] = A[i][j];
            }
            aug[i][n + i] = 1.0;
        }

        // Forward elimination
        for (size_t i = 0; i < n; ++i) {
            // Find pivot
            size_t max_row = i;
            for (size_t k = i + 1; k < n; ++k) {
                if (std::abs(aug[k][i]) > std::abs(aug[max_row][i])) {
                    max_row = k;
                }
            }
            std::swap(aug[i], aug[max_row]);

            if (std::abs(aug[i][i]) < 1e-10) {
                throw std::runtime_error("Matrix is singular");
            }

            // Scale pivot row
            double pivot = aug[i][i];
            for (size_t j = 0; j < 2 * n; ++j) {
                aug[i][j] /= pivot;
            }

            // Eliminate column
            for (size_t k = 0; k < n; ++k) {
                if (k != i) {
                    double factor = aug[k][i];
                    for (size_t j = 0; j < 2 * n; ++j) {
                        aug[k][j] -= factor * aug[i][j];
                    }
                }
            }
        }

        // Extract inverse
        Matrix inv(n, Vector(n));
        for (size_t i = 0; i < n; ++i) {
            for (size_t j = 0; j < n; ++j) {
                inv[i][j] = aug[i][n + j];
            }
        }

        return inv;
    }

    static Vector solve(const Matrix& A, const Vector& b) {
        Matrix Ainv = inverse(A);
        return multiply(Ainv, b);
    }
};

//=============================================================================
// Mean-Variance Optimizer
//=============================================================================

class MeanVarianceOptimizer {
public:
    using Matrix = std::vector<std::vector<double>>;
    using Vector = std::vector<double>;

    /**
     * @brief Set expected returns
     */
    void set_returns(const Vector& returns) {
        expected_returns_ = returns;
        n_ = returns.size();
    }

    /**
     * @brief Set covariance matrix
     */
    void set_covariance(const Matrix& cov) {
        covariance_ = cov;
        if (n_ == 0) n_ = cov.size();
    }

    /**
     * @brief Set risk-free rate
     */
    void set_risk_free_rate(double rf) { risk_free_rate_ = rf; }

    /**
     * @brief Calculate minimum variance portfolio (analytical)
     */
    OptimizationResult minimum_variance() {
        OptimizationResult result;
        result.weights.resize(n_);

        try {
            Matrix cov_inv = MatrixOps::inverse(covariance_);
            Vector ones(n_, 1.0);

            Vector cov_inv_ones = MatrixOps::multiply(cov_inv, ones);
            double denom = MatrixOps::dot(ones, cov_inv_ones);

            for (size_t i = 0; i < n_; ++i) {
                result.weights[i] = cov_inv_ones[i] / denom;
            }

            result.expected_return = MatrixOps::dot(result.weights, expected_returns_);
            result.volatility = std::sqrt(MatrixOps::quadratic_form(result.weights, covariance_));
            result.sharpe_ratio = (result.expected_return - risk_free_rate_) / result.volatility;
            result.success = true;
            result.message = "Minimum variance portfolio found";

        } catch (const std::exception& e) {
            result.success = false;
            result.message = e.what();
        }

        return result;
    }

    /**
     * @brief Calculate maximum Sharpe ratio portfolio (analytical)
     */
    OptimizationResult maximum_sharpe() {
        OptimizationResult result;
        result.weights.resize(n_);

        try {
            Matrix cov_inv = MatrixOps::inverse(covariance_);

            // Excess returns
            Vector excess(n_);
            for (size_t i = 0; i < n_; ++i) {
                excess[i] = expected_returns_[i] - risk_free_rate_;
            }

            Vector cov_inv_excess = MatrixOps::multiply(cov_inv, excess);
            double sum = 0;
            for (double w : cov_inv_excess)
                sum += w;

            for (size_t i = 0; i < n_; ++i) {
                result.weights[i] = cov_inv_excess[i] / sum;
            }

            result.expected_return = MatrixOps::dot(result.weights, expected_returns_);
            result.volatility = std::sqrt(MatrixOps::quadratic_form(result.weights, covariance_));
            result.sharpe_ratio = (result.expected_return - risk_free_rate_) / result.volatility;
            result.success = true;
            result.message = "Maximum Sharpe ratio portfolio found";

        } catch (const std::exception& e) {
            result.success = false;
            result.message = e.what();
        }

        return result;
    }

    /**
     * @brief Find portfolio with target return (mean-variance efficient)
     */
    OptimizationResult target_return(double target) {
        OptimizationResult result;
        result.weights.resize(n_);

        try {
            Matrix cov_inv = MatrixOps::inverse(covariance_);
            Vector ones(n_, 1.0);

            Vector cov_inv_ones = MatrixOps::multiply(cov_inv, ones);
            Vector cov_inv_mu = MatrixOps::multiply(cov_inv, expected_returns_);

            double A = MatrixOps::dot(ones, cov_inv_ones);
            double B = MatrixOps::dot(ones, cov_inv_mu);
            double C = MatrixOps::dot(expected_returns_, cov_inv_mu);
            double D = A * C - B * B;

            double lambda1 = (C - B * target) / D;
            double lambda2 = (A * target - B) / D;

            for (size_t i = 0; i < n_; ++i) {
                result.weights[i] = lambda1 * cov_inv_ones[i] + lambda2 * cov_inv_mu[i];
            }

            result.expected_return = MatrixOps::dot(result.weights, expected_returns_);
            result.volatility = std::sqrt(MatrixOps::quadratic_form(result.weights, covariance_));
            result.sharpe_ratio = (result.expected_return - risk_free_rate_) / result.volatility;
            result.success = true;
            result.message = "Target return portfolio found";

        } catch (const std::exception& e) {
            result.success = false;
            result.message = e.what();
        }

        return result;
    }

    /**
     * @brief Generate efficient frontier
     */
    std::vector<OptimizationResult> efficient_frontier(int num_points = 20) {
        std::vector<OptimizationResult> frontier;

        auto min_var = minimum_variance();
        auto max_sharpe = maximum_sharpe();

        if (!min_var.success || !max_sharpe.success) {
            return frontier;
        }

        double min_ret = min_var.expected_return;
        double max_ret = max_sharpe.expected_return * 1.5; // Extend beyond max Sharpe

        for (int i = 0; i < num_points; ++i) {
            double target = min_ret + (max_ret - min_ret) * i / (num_points - 1);
            auto result = target_return(target);
            if (result.success) {
                frontier.push_back(result);
            }
        }

        return frontier;
    }

    /**
     * @brief Optimize with constraints using projected gradient
     */
    OptimizationResult optimize_constrained(const PortfolioConstraints& constraints,
                                            double target_return_val = -1, int max_iter = 1000,
                                            double tol = 1e-8) {
        OptimizationResult result;
        result.weights.resize(n_);

        // Initialize with equal weights
        double init_weight = 1.0 / n_;
        for (size_t i = 0; i < n_; ++i) {
            result.weights[i] = init_weight;
        }

        double step_size = 0.01;

        for (int iter = 0; iter < max_iter; ++iter) {
            // Gradient of variance: 2 * Sigma * w
            Vector grad = MatrixOps::multiply(covariance_, result.weights);
            for (double& g : grad)
                g *= 2;

            // If targeting return, add Lagrange term
            if (target_return_val > 0) {
                double current_ret = MatrixOps::dot(result.weights, expected_returns_);
                double lambda = (current_ret - target_return_val) * 100;
                for (size_t i = 0; i < n_; ++i) {
                    grad[i] -= lambda * expected_returns_[i];
                }
            }

            // Gradient step
            Vector new_weights(n_);
            for (size_t i = 0; i < n_; ++i) {
                new_weights[i] = result.weights[i] - step_size * grad[i];
            }

            // Project onto constraints
            project_constraints(new_weights, constraints);

            // Check convergence
            double diff = 0;
            for (size_t i = 0; i < n_; ++i) {
                diff += std::abs(new_weights[i] - result.weights[i]);
            }

            result.weights = new_weights;
            result.iterations = iter + 1;

            if (diff < tol) break;
        }

        result.expected_return = MatrixOps::dot(result.weights, expected_returns_);
        result.volatility = std::sqrt(MatrixOps::quadratic_form(result.weights, covariance_));
        result.sharpe_ratio = result.volatility > 0
                                  ? (result.expected_return - risk_free_rate_) / result.volatility
                                  : 0;
        result.success = true;
        result.message = "Constrained optimization completed";

        return result;
    }

private:
    void project_constraints(Vector& weights, const PortfolioConstraints& constraints) {
        // Apply box constraints
        for (size_t i = 0; i < weights.size(); ++i) {
            double min_w = constraints.min_weights.size() > i ? constraints.min_weights[i]
                                                              : constraints.min_weight;
            double max_w = constraints.max_weights.size() > i ? constraints.max_weights[i]
                                                              : constraints.max_weight;

            if (constraints.long_only) min_w = std::max(min_w, 0.0);

            weights[i] = std::clamp(weights[i], min_w, max_w);
        }

        // Normalize to sum to 1 if fully invested
        if (constraints.fully_invested) {
            double sum = 0;
            for (double w : weights)
                sum += w;
            if (sum > 0) {
                for (double& w : weights)
                    w /= sum;
            }
        }
    }

private:
    Vector expected_returns_;
    Matrix covariance_;
    double risk_free_rate_ = 0.02;
    size_t n_ = 0;
};

//=============================================================================
// Risk Parity Optimizer
//=============================================================================

class RiskParityOptimizer {
public:
    using Matrix = std::vector<std::vector<double>>;
    using Vector = std::vector<double>;

    void set_covariance(const Matrix& cov) {
        covariance_ = cov;
        n_ = cov.size();
    }

    void set_risk_budgets(const Vector& budgets) { risk_budgets_ = budgets; }

    /**
     * @brief Calculate equal risk contribution portfolio
     */
    OptimizationResult optimize(int max_iter = 500, double tol = 1e-8) {
        OptimizationResult result;
        result.weights.resize(n_);
        result.risk_contributions.resize(n_);
        result.marginal_risks.resize(n_);

        // Default to equal risk budgets
        if (risk_budgets_.empty()) {
            risk_budgets_.assign(n_, 1.0 / n_);
        }

        // Initialize with inverse volatility weights
        for (size_t i = 0; i < n_; ++i) {
            result.weights[i] = 1.0 / std::sqrt(covariance_[i][i]);
        }
        normalize(result.weights);

        // Newton-Raphson iteration
        for (int iter = 0; iter < max_iter; ++iter) {
            double port_var = MatrixOps::quadratic_form(result.weights, covariance_);
            double port_vol = std::sqrt(port_var);

            if (port_vol <= 0) {
                result.success = false;
                result.message = "Degenerate covariance (zero portfolio volatility)";
                return result;
            }

            // Calculate marginal risk contributions
            Vector sigma_w = MatrixOps::multiply(covariance_, result.weights);
            for (size_t i = 0; i < n_; ++i) {
                result.marginal_risks[i] = sigma_w[i] / port_vol;
                result.risk_contributions[i] = result.weights[i] * result.marginal_risks[i];
            }

            // Update weights
            Vector new_weights(n_);
            for (size_t i = 0; i < n_; ++i) {
                new_weights[i] =
                    result.risk_contributions[i] > 0
                        ? result.weights[i] * risk_budgets_[i] / result.risk_contributions[i]
                        : result.weights[i];
            }
            normalize(new_weights);

            // Check convergence
            double diff = 0;
            for (size_t i = 0; i < n_; ++i) {
                diff += std::abs(new_weights[i] - result.weights[i]);
            }

            result.weights = new_weights;
            result.iterations = iter + 1;

            if (diff < tol) break;
        }

        // Final risk calculation
        double port_var = MatrixOps::quadratic_form(result.weights, covariance_);
        result.volatility = std::sqrt(port_var);

        Vector sigma_w = MatrixOps::multiply(covariance_, result.weights);
        for (size_t i = 0; i < n_; ++i) {
            if (result.volatility > 0) {
                result.marginal_risks[i] = sigma_w[i] / result.volatility;
                result.risk_contributions[i] =
                    result.weights[i] * result.marginal_risks[i] / result.volatility;
            } else {
                result.marginal_risks[i] = 0.0;
                result.risk_contributions[i] = 0.0;
            }
        }

        result.success = true;
        result.message = "Risk parity portfolio found";

        return result;
    }

private:
    void normalize(Vector& weights) {
        double sum = 0;
        for (double w : weights)
            sum += w;
        if (sum > 0) {
            for (double& w : weights)
                w /= sum;
        }
    }

private:
    Matrix covariance_;
    Vector risk_budgets_;
    size_t n_ = 0;
};

//=============================================================================
// Black-Litterman Model
//=============================================================================

class BlackLittermanModel {
public:
    using Matrix = std::vector<std::vector<double>>;
    using Vector = std::vector<double>;

    /**
     * @brief Set market capitalization weights
     */
    void set_market_weights(const Vector& weights) {
        market_weights_ = weights;
        n_ = weights.size();
    }

    /**
     * @brief Set covariance matrix
     */
    void set_covariance(const Matrix& cov) { covariance_ = cov; }

    /**
     * @brief Set risk aversion parameter
     */
    void set_risk_aversion(double delta) { delta_ = delta; }

    /**
     * @brief Set uncertainty scaling factor
     */
    void set_tau(double tau) { tau_ = tau; }

    /**
     * @brief Add a view (absolute or relative)
     * @param P Pick matrix row (which assets)
     * @param Q Expected return of the view
     * @param confidence Confidence in the view (higher = more confident)
     */
    void add_view(const Vector& P, double Q, double confidence = 1.0) {
        P_.push_back(P);
        Q_.push_back(Q);

        // Omega diagonal entry (view uncertainty)
        double omega = 1.0 / confidence;
        omega_.push_back(omega);
    }

    /**
     * @brief Clear all views
     */
    void clear_views() {
        P_.clear();
        Q_.clear();
        omega_.clear();
    }

    /**
     * @brief Calculate equilibrium returns from market weights
     */
    Vector equilibrium_returns() const {
        Vector sigma_w = MatrixOps::multiply(covariance_, market_weights_);
        Vector pi(n_);
        for (size_t i = 0; i < n_; ++i) {
            pi[i] = delta_ * sigma_w[i];
        }
        return pi;
    }

    /**
     * @brief Calculate posterior returns incorporating views
     */
    Vector posterior_returns() const {
        Vector pi = equilibrium_returns();

        if (P_.empty()) return pi;

        size_t k = P_.size(); // Number of views

        // Build matrices
        // Omega = diagonal matrix of view uncertainties
        Matrix Omega(k, Vector(k, 0));
        for (size_t i = 0; i < k; ++i) {
            Omega[i][i] = omega_[i];
        }

        // tau * Sigma
        Matrix tau_sigma(n_, Vector(n_));
        for (size_t i = 0; i < n_; ++i) {
            for (size_t j = 0; j < n_; ++j) {
                tau_sigma[i][j] = tau_ * covariance_[i][j];
            }
        }

        // P * tau_sigma * P' + Omega
        Matrix P_tau_sigma_P(k, Vector(k, 0));
        for (size_t i = 0; i < k; ++i) {
            Vector tau_sigma_pi = MatrixOps::multiply(tau_sigma, P_[i]);
            for (size_t j = 0; j < k; ++j) {
                P_tau_sigma_P[i][j] = MatrixOps::dot(P_[i], tau_sigma_pi);
            }
        }

        // Add Omega
        for (size_t i = 0; i < k; ++i) {
            P_tau_sigma_P[i][i] += Omega[i][i];
        }

        // Inverse
        Matrix inv_P_tau_sigma_P_Omega;
        try {
            inv_P_tau_sigma_P_Omega = MatrixOps::inverse(P_tau_sigma_P);
        } catch (...) {
            return pi; // Return prior if inversion fails
        }

        // Q - P * pi
        Vector Q_minus_P_pi(k);
        for (size_t i = 0; i < k; ++i) {
            Q_minus_P_pi[i] = Q_[i] - MatrixOps::dot(P_[i], pi);
        }

        // inv * (Q - P*pi)
        Vector adjustment = MatrixOps::multiply(inv_P_tau_sigma_P_Omega, Q_minus_P_pi);

        // tau_sigma * P' * adjustment
        Vector posterior = pi;
        for (size_t i = 0; i < n_; ++i) {
            double sum = 0;
            for (size_t j = 0; j < k; ++j) {
                Vector tau_sigma_row(n_);
                for (size_t l = 0; l < n_; ++l)
                    tau_sigma_row[l] = tau_sigma[i][l];
                sum += MatrixOps::dot(tau_sigma_row, P_[j]) * adjustment[j];
            }
            posterior[i] += sum;
        }

        return posterior;
    }

    /**
     * @brief Get optimal weights using Black-Litterman returns
     */
    OptimizationResult optimize() {
        Vector mu = posterior_returns();

        MeanVarianceOptimizer mvo;
        mvo.set_returns(mu);
        mvo.set_covariance(covariance_);
        mvo.set_risk_free_rate(0);

        return mvo.maximum_sharpe();
    }

private:
    Vector market_weights_;
    Matrix covariance_;
    double delta_ = 2.5; // Risk aversion
    double tau_ = 0.05;  // Uncertainty scaling

    std::vector<Vector> P_; // Pick matrices
    Vector Q_;              // View returns
    Vector omega_;          // View uncertainties

    size_t n_ = 0;
};

} // namespace trading::portfolio

#endif // TRADING_PORTFOLIO_OPTIMIZER_HPP
