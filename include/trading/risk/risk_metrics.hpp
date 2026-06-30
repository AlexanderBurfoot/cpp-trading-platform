#pragma once

/**
 * @file risk_metrics.hpp
 * @brief Portfolio Risk Metrics and Analytics
 * 
 * Implements:
 * - Volatility measures (realized, implied, EWMA)
 * - Drawdown analysis
 * - Risk-adjusted returns (Sharpe, Sortino, Calmar)
 * - Beta, correlation, tracking error
 * - Concentration metrics
 */

#ifndef TRADING_RISK_RISK_METRICS_HPP
#define TRADING_RISK_RISK_METRICS_HPP

#include "../types.hpp"
#include "var.hpp"
#include <vector>
#include <cmath>
#include <algorithm>
#include <numeric>

namespace trading::risk {

//=============================================================================
// Drawdown Analysis
//=============================================================================

struct DrawdownResult {
    double max_drawdown = 0;           // Maximum peak-to-trough decline
    double max_drawdown_pct = 0;       // As percentage
    int max_drawdown_duration = 0;     // Days in max drawdown
    int current_drawdown_duration = 0; // Current drawdown length

    double current_drawdown = 0;
    double current_drawdown_pct = 0;

    double avg_drawdown = 0;
    double avg_drawdown_duration = 0;
    int num_drawdowns = 0;

    // Time indices
    int peak_index = 0;
    int trough_index = 0;
    int recovery_index = -1; // -1 if not recovered
};

class DrawdownAnalyzer {
public:
    /**
     * @brief Analyze drawdowns from equity curve
     */
    DrawdownResult analyze(const std::vector<double>& equity_curve) const {
        DrawdownResult result;

        if (equity_curve.size() < 2) return result;

        double peak = equity_curve[0];
        int peak_idx = 0;
        double max_dd = 0;
        int max_dd_peak = 0, max_dd_trough = 0;

        std::vector<double> drawdowns;
        std::vector<int> dd_durations;
        int current_dd_start = -1;

        for (size_t i = 0; i < equity_curve.size(); ++i) {
            double val = equity_curve[i];

            if (val > peak) {
                // New peak
                if (current_dd_start >= 0) {
                    // Record completed drawdown
                    dd_durations.push_back(i - current_dd_start);
                    current_dd_start = -1;
                }
                peak = val;
                peak_idx = i;
            } else {
                // In drawdown
                if (current_dd_start < 0) {
                    current_dd_start = i;
                }

                double dd = peak - val;
                drawdowns.push_back(dd);

                if (dd > max_dd) {
                    max_dd = dd;
                    max_dd_peak = peak_idx;
                    max_dd_trough = i;
                }
            }
        }

        result.max_drawdown = max_dd;
        result.max_drawdown_pct =
            equity_curve[max_dd_peak] > 0 ? (max_dd / equity_curve[max_dd_peak]) * 100 : 0;
        result.peak_index = max_dd_peak;
        result.trough_index = max_dd_trough;

        // Current drawdown
        result.current_drawdown = peak - equity_curve.back();
        result.current_drawdown_pct = peak > 0 ? (result.current_drawdown / peak) * 100 : 0;

        if (current_dd_start >= 0) {
            result.current_drawdown_duration = equity_curve.size() - current_dd_start;
        }

        // Find recovery
        for (size_t i = max_dd_trough; i < equity_curve.size(); ++i) {
            if (equity_curve[i] >= equity_curve[max_dd_peak]) {
                result.recovery_index = i;
                break;
            }
        }

        result.max_drawdown_duration = result.recovery_index >= 0
                                           ? result.recovery_index - max_dd_peak
                                           : equity_curve.size() - max_dd_peak;

        // Averages
        result.num_drawdowns = dd_durations.size();
        if (!drawdowns.empty()) {
            result.avg_drawdown = StatUtils::mean(drawdowns);
        }
        if (!dd_durations.empty()) {
            double sum = 0;
            for (int d : dd_durations)
                sum += d;
            result.avg_drawdown_duration = sum / dd_durations.size();
        }

        return result;
    }

    /**
     * @brief Calculate underwater equity (time series of drawdowns)
     */
    std::vector<double> underwater_equity(const std::vector<double>& equity_curve) const {
        std::vector<double> underwater;
        underwater.reserve(equity_curve.size());

        double peak = equity_curve[0];
        for (double val : equity_curve) {
            peak = std::max(peak, val);
            underwater.push_back((val - peak) / peak * 100); // % underwater
        }

        return underwater;
    }
};

//=============================================================================
// Volatility Measures
//=============================================================================

class VolatilityCalculator {
public:
    /**
     * @brief Calculate realized volatility (annualized)
     */
    double realized_volatility(const std::vector<double>& returns,
                               int annualization_factor = 252) const {
        if (returns.size() < 2) return 0;
        return StatUtils::std_dev(returns) * std::sqrt(annualization_factor);
    }

    /**
     * @brief Calculate EWMA volatility
     */
    double ewma_volatility(const std::vector<double>& returns, double lambda = 0.94,
                           int annualization_factor = 252) const {
        if (returns.empty()) return 0;

        double variance = returns[0] * returns[0];

        for (size_t i = 1; i < returns.size(); ++i) {
            variance = lambda * variance + (1 - lambda) * returns[i] * returns[i];
        }

        return std::sqrt(variance * annualization_factor);
    }

    /**
     * @brief Calculate rolling volatility
     */
    std::vector<double> rolling_volatility(const std::vector<double>& returns, int window = 20,
                                           int annualization_factor = 252) const {
        std::vector<double> result;
        if (returns.size() < static_cast<size_t>(window)) return result;

        for (size_t i = window; i <= returns.size(); ++i) {
            std::vector<double> window_returns(returns.begin() + i - window, returns.begin() + i);
            double vol = StatUtils::std_dev(window_returns) * std::sqrt(annualization_factor);
            result.push_back(vol);
        }

        return result;
    }

    /**
     * @brief Calculate downside volatility (for Sortino)
     */
    double downside_volatility(const std::vector<double>& returns, double threshold = 0,
                               int annualization_factor = 252) const {
        std::vector<double> downside;
        for (double r : returns) {
            if (r < threshold) {
                downside.push_back((r - threshold) * (r - threshold));
            }
        }

        if (downside.empty()) return 0;

        double mean_sq = std::accumulate(downside.begin(), downside.end(), 0.0) / downside.size();
        return std::sqrt(mean_sq * annualization_factor);
    }

    /**
     * @brief Calculate Parkinson volatility (using high/low)
     */
    double parkinson_volatility(const std::vector<double>& highs, const std::vector<double>& lows,
                                int annualization_factor = 252) const {
        if (highs.size() != lows.size() || highs.empty()) return 0;

        double sum = 0;
        for (size_t i = 0; i < highs.size(); ++i) {
            double hl_ratio = std::log(highs[i] / lows[i]);
            sum += hl_ratio * hl_ratio;
        }

        double factor = 1.0 / (4 * std::log(2));
        return std::sqrt(factor * sum / highs.size() * annualization_factor);
    }
};

//=============================================================================
// Risk-Adjusted Return Metrics
//=============================================================================

struct RiskMetrics {
    // Returns
    double total_return = 0;
    double annualized_return = 0;
    double avg_daily_return = 0;

    // Risk
    double volatility = 0;
    double downside_volatility = 0;
    double max_drawdown = 0;

    // Risk-adjusted
    double sharpe_ratio = 0;
    double sortino_ratio = 0;
    double calmar_ratio = 0;
    double information_ratio = 0;
    double treynor_ratio = 0;

    // Other
    double beta = 0;
    double alpha = 0;
    double tracking_error = 0;
    double r_squared = 0;

    // Distribution
    double skewness = 0;
    double kurtosis = 0;
    double var_95 = 0;
    double cvar_95 = 0;

    // Win/Loss
    double win_rate = 0;
    double profit_factor = 0;
    double avg_win = 0;
    double avg_loss = 0;
    double max_consecutive_wins = 0;
    double max_consecutive_losses = 0;
};

class RiskMetricsCalculator {
public:
    /**
     * @brief Calculate comprehensive risk metrics
     */
    RiskMetrics calculate(const std::vector<double>& returns, double risk_free_rate = 0.02,
                          int annualization_factor = 252) const {
        RiskMetrics metrics;

        if (returns.size() < 2) return metrics;

        // Basic returns
        double sum = std::accumulate(returns.begin(), returns.end(), 0.0);
        metrics.avg_daily_return = sum / returns.size();
        metrics.annualized_return = metrics.avg_daily_return * annualization_factor;

        // Cumulative return
        double cumulative = 1.0;
        for (double r : returns)
            cumulative *= (1 + r);
        metrics.total_return = (cumulative - 1) * 100;

        // Volatility
        VolatilityCalculator vol_calc;
        metrics.volatility = vol_calc.realized_volatility(returns, annualization_factor);
        metrics.downside_volatility =
            vol_calc.downside_volatility(returns, 0, annualization_factor);

        // Drawdown
        std::vector<double> equity;
        double eq = 1.0;
        for (double r : returns) {
            eq *= (1 + r);
            equity.push_back(eq);
        }
        DrawdownAnalyzer dd_analyzer;
        auto dd_result = dd_analyzer.analyze(equity);
        metrics.max_drawdown = dd_result.max_drawdown_pct;

        // Risk-adjusted ratios (annualized excess return over the risk-free rate)
        double excess_return = metrics.annualized_return - risk_free_rate;

        // Sharpe Ratio
        metrics.sharpe_ratio = metrics.volatility > 0 ? excess_return / metrics.volatility : 0;

        // Sortino Ratio
        metrics.sortino_ratio =
            metrics.downside_volatility > 0 ? excess_return / metrics.downside_volatility : 0;

        // Calmar Ratio
        metrics.calmar_ratio =
            metrics.max_drawdown > 0 ? metrics.annualized_return / metrics.max_drawdown : 0;

        // Distribution metrics
        metrics.skewness = calculate_skewness(returns);
        metrics.kurtosis = calculate_kurtosis(returns);

        // VaR/CVaR
        HistoricalVaR var_calc;
        auto var_result = var_calc.calculate_from_returns(returns, 1.0, 0.95);
        metrics.var_95 = var_result.var;
        metrics.cvar_95 = var_result.expected_shortfall;

        // Win/Loss analysis
        calculate_win_loss(returns, metrics);

        return metrics;
    }

    /**
     * @brief Calculate metrics relative to benchmark
     */
    RiskMetrics calculate_vs_benchmark(const std::vector<double>& returns,
                                       const std::vector<double>& benchmark_returns,
                                       double risk_free_rate = 0.02,
                                       int annualization_factor = 252) const {
        auto metrics = calculate(returns, risk_free_rate, annualization_factor);

        if (returns.size() != benchmark_returns.size() || returns.size() < 2) {
            return metrics;
        }

        // Beta and Alpha
        double cov = StatUtils::covariance(returns, benchmark_returns);
        double bench_var =
            StatUtils::variance(benchmark_returns, StatUtils::mean(benchmark_returns));

        metrics.beta = bench_var > 0 ? cov / bench_var : 1.0;

        double bench_return = StatUtils::mean(benchmark_returns) * annualization_factor;
        metrics.alpha = metrics.annualized_return -
                        (risk_free_rate + metrics.beta * (bench_return - risk_free_rate));

        // Tracking Error
        std::vector<double> tracking;
        for (size_t i = 0; i < returns.size(); ++i) {
            tracking.push_back(returns[i] - benchmark_returns[i]);
        }
        metrics.tracking_error = StatUtils::std_dev(tracking) * std::sqrt(annualization_factor);

        // Information Ratio
        double active_return = metrics.annualized_return - bench_return;
        metrics.information_ratio =
            metrics.tracking_error > 0 ? active_return / metrics.tracking_error : 0;

        // R-squared
        double corr = StatUtils::correlation(returns, benchmark_returns);
        metrics.r_squared = corr * corr;

        // Treynor Ratio
        metrics.treynor_ratio =
            metrics.beta != 0 ? (metrics.annualized_return - risk_free_rate) / metrics.beta : 0;

        return metrics;
    }

private:
    double calculate_skewness(const std::vector<double>& data) const {
        if (data.size() < 3) return 0;

        double m = StatUtils::mean(data);
        double s = StatUtils::std_dev(data);
        if (s == 0) return 0;

        double sum = 0;
        for (double x : data) {
            sum += std::pow((x - m) / s, 3);
        }

        double n = data.size();
        return sum * n / ((n - 1) * (n - 2));
    }

    double calculate_kurtosis(const std::vector<double>& data) const {
        if (data.size() < 4) return 0;

        double m = StatUtils::mean(data);
        double s = StatUtils::std_dev(data);
        if (s == 0) return 0;

        double sum = 0;
        for (double x : data) {
            sum += std::pow((x - m) / s, 4);
        }

        double n = data.size();
        return sum * n * (n + 1) / ((n - 1) * (n - 2) * (n - 3)) -
               3 * (n - 1) * (n - 1) / ((n - 2) * (n - 3));
    }

    void calculate_win_loss(const std::vector<double>& returns, RiskMetrics& metrics) const {
        int wins = 0, losses = 0;
        double total_wins = 0, total_losses = 0;
        int consec_wins = 0, consec_losses = 0;
        int max_consec_wins = 0, max_consec_losses = 0;

        for (double r : returns) {
            if (r > 0) {
                wins++;
                total_wins += r;
                consec_wins++;
                max_consec_wins = std::max(max_consec_wins, consec_wins);
                consec_losses = 0;
            } else if (r < 0) {
                losses++;
                total_losses += std::abs(r);
                consec_losses++;
                max_consec_losses = std::max(max_consec_losses, consec_losses);
                consec_wins = 0;
            }
        }

        int total = wins + losses;
        metrics.win_rate = total > 0 ? (double)wins / total * 100 : 0;
        metrics.avg_win = wins > 0 ? total_wins / wins : 0;
        metrics.avg_loss = losses > 0 ? total_losses / losses : 0;
        metrics.profit_factor = total_losses > 0 ? total_wins / total_losses : 0;
        metrics.max_consecutive_wins = max_consec_wins;
        metrics.max_consecutive_losses = max_consec_losses;
    }
};

//=============================================================================
// Concentration Metrics
//=============================================================================

struct ConcentrationMetrics {
    double herfindahl_index = 0;     // HHI (0-1, higher = more concentrated)
    double effective_n = 0;          // Effective number of positions
    double top_1_concentration = 0;  // % in largest position
    double top_5_concentration = 0;  // % in top 5 positions
    double top_10_concentration = 0; // % in top 10 positions
    double gini_coefficient = 0;     // Inequality measure (0-1)
};

class ConcentrationAnalyzer {
public:
    /**
     * @brief Calculate concentration metrics from portfolio weights
     */
    ConcentrationMetrics analyze(std::vector<double> weights) const {
        ConcentrationMetrics metrics;

        if (weights.empty()) return metrics;

        // Normalize weights
        double sum = 0;
        for (double w : weights)
            sum += std::abs(w);
        if (sum > 0) {
            for (double& w : weights)
                w = std::abs(w) / sum;
        }

        // Sort descending
        std::sort(weights.begin(), weights.end(), std::greater<double>());

        // HHI
        double hhi = 0;
        for (double w : weights)
            hhi += w * w;
        metrics.herfindahl_index = hhi;

        // Effective N
        metrics.effective_n = hhi > 0 ? 1.0 / hhi : weights.size();

        // Top concentrations
        metrics.top_1_concentration = weights.empty() ? 0 : weights[0] * 100;

        double top5 = 0;
        for (size_t i = 0; i < std::min(size_t(5), weights.size()); ++i) {
            top5 += weights[i];
        }
        metrics.top_5_concentration = top5 * 100;

        double top10 = 0;
        for (size_t i = 0; i < std::min(size_t(10), weights.size()); ++i) {
            top10 += weights[i];
        }
        metrics.top_10_concentration = top10 * 100;

        // Gini coefficient
        metrics.gini_coefficient = calculate_gini(weights);

        return metrics;
    }

private:
    double calculate_gini(const std::vector<double>& sorted_weights) const {
        if (sorted_weights.empty()) return 0;

        int n = sorted_weights.size();
        double sum_i_w = 0;
        double sum_w = 0;

        for (int i = 0; i < n; ++i) {
            sum_i_w += (i + 1) * sorted_weights[n - 1 - i]; // Reversed order
            sum_w += sorted_weights[i];
        }

        if (sum_w == 0) return 0;

        return (2.0 * sum_i_w / (n * sum_w)) - ((n + 1.0) / n);
    }
};

//=============================================================================
// Risk Report
//=============================================================================

struct RiskReport {
    // Portfolio summary
    double portfolio_value = 0;
    int num_positions = 0;

    // Risk metrics
    RiskMetrics risk_metrics;
    DrawdownResult drawdown;
    ConcentrationMetrics concentration;

    // VaR measures
    VaRResult var_historical;
    VaRResult var_parametric;
    VaRResult var_monte_carlo;

    // Component VaR
    ComponentVaR component_var;

    // Stress test summary
    std::vector<std::pair<std::string, double>> stress_results; // scenario -> P&L impact
};

} // namespace trading::risk

#endif // TRADING_RISK_RISK_METRICS_HPP
