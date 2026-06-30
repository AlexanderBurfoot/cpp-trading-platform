#pragma once

/**
 * @file risk_metrics.hpp
 * @brief Risk metrics and performance ratios
 */

#ifndef TRADING_ANALYTICS_RISK_METRICS_HPP
#define TRADING_ANALYTICS_RISK_METRICS_HPP

#include "returns.hpp"
#include <vector>
#include <cmath>
#include <algorithm>
#include <numeric>

namespace trading::analytics {

//=============================================================================
// Drawdown Analysis
//=============================================================================

struct DrawdownInfo {
    double max_drawdown = 0.0;
    double max_drawdown_duration = 0; // In periods
    double avg_drawdown = 0.0;
    double avg_drawdown_duration = 0.0;
    int drawdown_count = 0;

    std::vector<double> drawdown_series;
    size_t max_drawdown_start = 0;
    size_t max_drawdown_end = 0;
    size_t max_drawdown_recovery = 0; // When recovered (0 if not)
};

/**
 * @brief Calculate drawdown series from equity curve
 */
inline std::vector<double> drawdown_series(const std::vector<double>& equity) {
    std::vector<double> dd;
    dd.reserve(equity.size());

    double peak = 0;
    for (double e : equity) {
        peak = std::max(peak, e);
        dd.push_back(peak > 0 ? (peak - e) / peak : 0);
    }
    return dd;
}

/**
 * @brief Comprehensive drawdown analysis
 */
inline DrawdownInfo analyze_drawdowns(const std::vector<double>& equity) {
    DrawdownInfo info;
    if (equity.empty()) return info;

    info.drawdown_series = drawdown_series(equity);

    double peak = equity[0];
    double sum_dd = 0;
    size_t current_dd_start = 0;
    bool in_drawdown = false;
    size_t total_dd_duration = 0;

    for (size_t i = 0; i < equity.size(); ++i) {
        if (equity[i] > peak) {
            // New high
            if (in_drawdown) {
                // Recovered from drawdown
                total_dd_duration += i - current_dd_start;
                in_drawdown = false;

                if (info.max_drawdown_recovery == 0 &&
                    current_dd_start == info.max_drawdown_start) {
                    info.max_drawdown_recovery = i;
                }
            }
            peak = equity[i];
        } else {
            // In drawdown
            if (!in_drawdown) {
                current_dd_start = i > 0 ? i - 1 : 0;
                in_drawdown = true;
                info.drawdown_count++;
            }

            double dd = (peak - equity[i]) / peak;
            sum_dd += dd;

            if (dd > info.max_drawdown) {
                info.max_drawdown = dd;
                info.max_drawdown_start = current_dd_start;
                info.max_drawdown_end = i;
            }
        }
    }

    // Handle ongoing drawdown
    if (in_drawdown) {
        total_dd_duration += equity.size() - current_dd_start;
        info.max_drawdown_duration = equity.size() - info.max_drawdown_start;
    } else if (info.max_drawdown_recovery > 0) {
        info.max_drawdown_duration = info.max_drawdown_recovery - info.max_drawdown_start;
    }

    // Averages
    size_t dd_periods = std::count_if(info.drawdown_series.begin(), info.drawdown_series.end(),
                                      [](double d) { return d > 0; });

    if (dd_periods > 0) {
        info.avg_drawdown = sum_dd / dd_periods;
    }
    if (info.drawdown_count > 0) {
        info.avg_drawdown_duration = static_cast<double>(total_dd_duration) / info.drawdown_count;
    }

    return info;
}

//=============================================================================
// Value at Risk (VaR)
//=============================================================================

/**
 * @brief Historical VaR at given confidence level
 */
inline double historical_var(const std::vector<double>& returns, double confidence = 0.95) {
    if (returns.empty()) return 0.0;
    return -percentile(returns, (1 - confidence) * 100);
}

/**
 * @brief Parametric VaR assuming normal distribution
 */
inline double parametric_var(const std::vector<double>& returns, double confidence = 0.95) {
    if (returns.empty()) return 0.0;

    double m = mean(returns);
    double s = std_dev(returns);

    // Z-scores for common confidence levels
    double z = 1.645; // 95%
    if (confidence >= 0.99)
        z = 2.326;
    else if (confidence >= 0.975)
        z = 1.96;
    else if (confidence >= 0.90)
        z = 1.282;

    return -(m - z * s);
}

/**
 * @brief Conditional VaR (Expected Shortfall / CVaR)
 */
inline double conditional_var(const std::vector<double>& returns, double confidence = 0.95) {
    if (returns.empty()) return 0.0;

    std::vector<double> sorted = returns;
    std::sort(sorted.begin(), sorted.end());

    size_t cutoff = static_cast<size_t>((1 - confidence) * sorted.size());
    if (cutoff == 0) cutoff = 1;

    double sum = 0;
    for (size_t i = 0; i < cutoff; ++i) {
        sum += sorted[i];
    }
    return -sum / cutoff;
}

//=============================================================================
// Performance Ratios
//=============================================================================

/**
 * @brief Sharpe Ratio
 */
inline double sharpe_ratio(const std::vector<double>& returns, double risk_free_rate = 0.0,
                           int periods_per_year = 252) {
    if (returns.empty()) return 0.0;

    double excess_return = mean(returns) - risk_free_rate / periods_per_year;
    double vol = std_dev(returns);

    if (vol == 0) return 0.0;
    return (excess_return / vol) * std::sqrt(periods_per_year);
}

/**
 * @brief Sortino Ratio (uses downside deviation)
 */
inline double sortino_ratio(const std::vector<double>& returns, double risk_free_rate = 0.0,
                            int periods_per_year = 252) {
    if (returns.empty()) return 0.0;

    double excess_return = mean(returns) - risk_free_rate / periods_per_year;
    double down_dev = downside_deviation(returns, 0);

    if (down_dev == 0) return 0.0;
    return (excess_return / down_dev) * std::sqrt(periods_per_year);
}

/**
 * @brief Calmar Ratio (return / max drawdown)
 */
inline double calmar_ratio(double annualized_return, double max_drawdown) {
    if (max_drawdown == 0) return 0.0;
    return annualized_return / max_drawdown;
}

/**
 * @brief Information Ratio
 */
inline double information_ratio(const std::vector<double>& returns,
                                const std::vector<double>& benchmark_returns,
                                int periods_per_year = 252) {
    if (returns.size() != benchmark_returns.size() || returns.empty()) return 0.0;

    std::vector<double> excess;
    excess.reserve(returns.size());
    for (size_t i = 0; i < returns.size(); ++i) {
        excess.push_back(returns[i] - benchmark_returns[i]);
    }

    double tracking_error = std_dev(excess);
    if (tracking_error == 0) return 0.0;

    return (mean(excess) / tracking_error) * std::sqrt(periods_per_year);
}

/**
 * @brief Treynor Ratio
 */
inline double treynor_ratio(double portfolio_return, double risk_free_rate, double beta) {
    if (beta == 0) return 0.0;
    return (portfolio_return - risk_free_rate) / beta;
}

/**
 * @brief Omega Ratio
 */
inline double omega_ratio(const std::vector<double>& returns, double threshold = 0.0) {
    if (returns.empty()) return 0.0;

    double gains = 0, losses = 0;
    for (double r : returns) {
        if (r > threshold) {
            gains += r - threshold;
        } else {
            losses += threshold - r;
        }
    }

    return losses > 0 ? gains / losses : (gains > 0 ? 1e10 : 0.0);
}

/**
 * @brief Gain-to-Pain Ratio
 */
inline double gain_to_pain_ratio(const std::vector<double>& returns) {
    if (returns.empty()) return 0.0;

    double sum_returns = std::accumulate(returns.begin(), returns.end(), 0.0);
    double sum_abs_losses = 0;

    for (double r : returns) {
        if (r < 0) sum_abs_losses += std::abs(r);
    }

    return sum_abs_losses > 0 ? sum_returns / sum_abs_losses : 0.0;
}

/**
 * @brief Ulcer Index (measures depth and duration of drawdowns)
 */
inline double ulcer_index(const std::vector<double>& equity) {
    if (equity.empty()) return 0.0;

    auto dd = drawdown_series(equity);
    double sum_sq = 0;
    for (double d : dd) {
        sum_sq += d * d;
    }

    return std::sqrt(sum_sq / dd.size()) * 100; // As percentage
}

/**
 * @brief Ulcer Performance Index (return / ulcer index)
 */
inline double ulcer_performance_index(double annualized_return, const std::vector<double>& equity) {
    double ui = ulcer_index(equity);
    return ui > 0 ? annualized_return / ui : 0.0;
}

//=============================================================================
// Beta and Correlation
//=============================================================================

/**
 * @brief Calculate covariance
 */
inline double covariance(const std::vector<double>& x, const std::vector<double>& y) {
    if (x.size() != y.size() || x.empty()) return 0.0;

    double mx = mean(x);
    double my = mean(y);

    double sum = 0;
    for (size_t i = 0; i < x.size(); ++i) {
        sum += (x[i] - mx) * (y[i] - my);
    }
    return sum / (x.size() - 1);
}

/**
 * @brief Calculate correlation
 */
inline double correlation(const std::vector<double>& x, const std::vector<double>& y) {
    double cov = covariance(x, y);
    double sx = std_dev(x);
    double sy = std_dev(y);

    if (sx == 0 || sy == 0) return 0.0;
    return cov / (sx * sy);
}

/**
 * @brief Calculate beta (systematic risk)
 */
inline double beta(const std::vector<double>& returns, const std::vector<double>& market_returns) {
    double market_var = variance(market_returns);
    if (market_var == 0) return 0.0;
    return covariance(returns, market_returns) / market_var;
}

/**
 * @brief Calculate alpha (excess return over CAPM)
 */
inline double alpha(double portfolio_return, double risk_free_rate, double market_return,
                    double portfolio_beta) {
    return portfolio_return - (risk_free_rate + portfolio_beta * (market_return - risk_free_rate));
}

/**
 * @brief R-squared (coefficient of determination)
 */
inline double r_squared(const std::vector<double>& returns,
                        const std::vector<double>& benchmark_returns) {
    double corr = correlation(returns, benchmark_returns);
    return corr * corr;
}

//=============================================================================
// Risk Metrics Summary
//=============================================================================

struct RiskMetricsSummary {
    // Returns
    double total_return = 0;
    double annualized_return = 0;
    double cagr = 0;

    // Volatility
    double volatility = 0;
    double downside_volatility = 0;
    double annualized_volatility = 0;

    // Drawdown
    double max_drawdown = 0;
    double avg_drawdown = 0;
    double max_drawdown_duration = 0;
    double ulcer_index = 0;

    // VaR
    double var_95 = 0;
    double var_99 = 0;
    double cvar_95 = 0;

    // Ratios
    double sharpe_ratio = 0;
    double sortino_ratio = 0;
    double calmar_ratio = 0;
    double omega_ratio = 0;
    double gain_to_pain = 0;

    // Market risk
    double beta = 0;
    double alpha = 0;
    double r_squared = 0;
    double information_ratio = 0;

    // Distribution
    double skewness = 0;
    double kurtosis = 0;

    static RiskMetricsSummary calculate(const std::vector<double>& equity,
                                        const std::vector<double>& benchmark = {},
                                        double risk_free_rate = 0.0, int periods_per_year = 252) {
        RiskMetricsSummary summary;
        if (equity.empty()) return summary;

        auto returns = simple_returns(equity);
        if (returns.empty()) return summary;

        // Returns
        summary.total_return = equity.back() / equity.front() - 1.0;
        double years = static_cast<double>(returns.size()) / periods_per_year;
        summary.cagr = analytics::cagr(equity.front(), equity.back(), years);
        summary.annualized_return = summary.cagr;

        // Volatility
        summary.volatility = std_dev(returns);
        summary.downside_volatility = downside_deviation(returns);
        summary.annualized_volatility = annualize_volatility(summary.volatility, periods_per_year);

        // Drawdown
        auto dd_info = analyze_drawdowns(equity);
        summary.max_drawdown = dd_info.max_drawdown;
        summary.avg_drawdown = dd_info.avg_drawdown;
        summary.max_drawdown_duration = dd_info.max_drawdown_duration;
        summary.ulcer_index = analytics::ulcer_index(equity);

        // VaR
        summary.var_95 = historical_var(returns, 0.95);
        summary.var_99 = historical_var(returns, 0.99);
        summary.cvar_95 = conditional_var(returns, 0.95);

        // Ratios
        summary.sharpe_ratio = analytics::sharpe_ratio(returns, risk_free_rate, periods_per_year);
        summary.sortino_ratio = analytics::sortino_ratio(returns, risk_free_rate, periods_per_year);
        summary.calmar_ratio =
            summary.max_drawdown > 0 ? summary.annualized_return / summary.max_drawdown : 0;
        summary.omega_ratio = analytics::omega_ratio(returns);
        summary.gain_to_pain = gain_to_pain_ratio(returns);

        // Distribution
        summary.skewness = analytics::skewness(returns);
        summary.kurtosis = analytics::kurtosis(returns);

        // Benchmark comparison
        if (!benchmark.empty() && benchmark.size() == equity.size()) {
            auto bench_returns = simple_returns(benchmark);
            if (bench_returns.size() == returns.size()) {
                summary.beta = analytics::beta(returns, bench_returns);
                double bench_total = benchmark.back() / benchmark.front() - 1.0;
                double bench_ann = annualize_return(bench_total, years);
                summary.alpha = analytics::alpha(summary.annualized_return, risk_free_rate,
                                                 bench_ann, summary.beta);
                summary.r_squared = analytics::r_squared(returns, bench_returns);
                summary.information_ratio =
                    analytics::information_ratio(returns, bench_returns, periods_per_year);
            }
        }

        return summary;
    }
};

} // namespace trading::analytics

#endif // TRADING_ANALYTICS_RISK_METRICS_HPP
