#pragma once

/**
 * @file returns.hpp
 * @brief Return calculations and statistics
 */

#ifndef TRADING_ANALYTICS_RETURNS_HPP
#define TRADING_ANALYTICS_RETURNS_HPP

#include "../types.hpp"
#include <vector>
#include <cmath>
#include <algorithm>
#include <numeric>
#include <stdexcept>

namespace trading::analytics {

//=============================================================================
// Return Calculations
//=============================================================================

/**
 * @brief Calculate simple returns from prices
 */
inline std::vector<double> simple_returns(const std::vector<double>& prices) {
    if (prices.size() < 2) return {};

    std::vector<double> returns;
    returns.reserve(prices.size() - 1);

    for (size_t i = 1; i < prices.size(); ++i) {
        if (prices[i - 1] != 0) {
            returns.push_back(prices[i] / prices[i - 1] - 1.0);
        } else {
            returns.push_back(0.0);
        }
    }
    return returns;
}

/**
 * @brief Calculate log returns from prices
 */
inline std::vector<double> log_returns(const std::vector<double>& prices) {
    if (prices.size() < 2) return {};

    std::vector<double> returns;
    returns.reserve(prices.size() - 1);

    for (size_t i = 1; i < prices.size(); ++i) {
        if (prices[i - 1] > 0 && prices[i] > 0) {
            returns.push_back(std::log(prices[i] / prices[i - 1]));
        } else {
            returns.push_back(0.0);
        }
    }
    return returns;
}

/**
 * @brief Calculate cumulative returns
 */
inline std::vector<double> cumulative_returns(const std::vector<double>& returns) {
    std::vector<double> cum;
    cum.reserve(returns.size());

    double product = 1.0;
    for (double r : returns) {
        product *= (1.0 + r);
        cum.push_back(product - 1.0);
    }
    return cum;
}

/**
 * @brief Calculate rolling returns over window
 */
inline std::vector<double> rolling_returns(const std::vector<double>& prices, size_t window) {
    if (prices.size() <= window) return {};

    std::vector<double> rolling;
    rolling.reserve(prices.size() - window);

    for (size_t i = window; i < prices.size(); ++i) {
        if (prices[i - window] != 0) {
            rolling.push_back(prices[i] / prices[i - window] - 1.0);
        } else {
            rolling.push_back(0.0);
        }
    }
    return rolling;
}

//=============================================================================
// Basic Statistics
//=============================================================================

inline double mean(const std::vector<double>& data) {
    if (data.empty()) return 0.0;
    return std::accumulate(data.begin(), data.end(), 0.0) / data.size();
}

inline double variance(const std::vector<double>& data, bool sample = true) {
    if (data.size() < 2) return 0.0;

    double m = mean(data);
    double sum_sq = 0.0;
    for (double x : data) {
        sum_sq += (x - m) * (x - m);
    }
    return sum_sq / (sample ? data.size() - 1 : data.size());
}

inline double std_dev(const std::vector<double>& data, bool sample = true) {
    return std::sqrt(variance(data, sample));
}

inline double skewness(const std::vector<double>& data) {
    if (data.size() < 3) return 0.0;

    double m = mean(data);
    double s = std_dev(data, false);
    if (s == 0) return 0.0;

    double sum = 0.0;
    for (double x : data) {
        sum += std::pow((x - m) / s, 3);
    }
    return sum / data.size();
}

inline double kurtosis(const std::vector<double>& data) {
    if (data.size() < 4) return 0.0;

    double m = mean(data);
    double s = std_dev(data, false);
    if (s == 0) return 0.0;

    double sum = 0.0;
    for (double x : data) {
        sum += std::pow((x - m) / s, 4);
    }
    return sum / data.size() - 3.0; // Excess kurtosis
}

inline double median(std::vector<double> data) {
    if (data.empty()) return 0.0;

    std::sort(data.begin(), data.end());
    size_t n = data.size();

    if (n % 2 == 0) {
        return (data[n / 2 - 1] + data[n / 2]) / 2.0;
    }
    return data[n / 2];
}

inline double percentile(std::vector<double> data, double p) {
    if (data.empty() || p < 0 || p > 100) return 0.0;

    std::sort(data.begin(), data.end());
    double idx = (p / 100.0) * (data.size() - 1);
    size_t lower = static_cast<size_t>(idx);
    size_t upper = std::min(lower + 1, data.size() - 1);
    double frac = idx - lower;

    return data[lower] * (1 - frac) + data[upper] * frac;
}

//=============================================================================
// Downside Statistics
//=============================================================================

/**
 * @brief Calculate downside deviation (semi-deviation)
 */
inline double downside_deviation(const std::vector<double>& returns, double mar = 0.0) {
    if (returns.empty()) return 0.0;

    double sum_sq = 0.0;
    int count = 0;

    for (double r : returns) {
        if (r < mar) {
            sum_sq += (r - mar) * (r - mar);
            count++;
        }
    }

    return count > 0 ? std::sqrt(sum_sq / count) : 0.0;
}

/**
 * @brief Calculate downside returns only
 */
inline std::vector<double> downside_returns(const std::vector<double>& returns, double mar = 0.0) {
    std::vector<double> down;
    for (double r : returns) {
        if (r < mar) down.push_back(r);
    }
    return down;
}

/**
 * @brief Calculate upside returns only
 */
inline std::vector<double> upside_returns(const std::vector<double>& returns, double mar = 0.0) {
    std::vector<double> up;
    for (double r : returns) {
        if (r > mar) up.push_back(r);
    }
    return up;
}

//=============================================================================
// Annualization
//=============================================================================

/**
 * @brief Annualize returns
 */
inline double annualize_return(double total_return, double years) {
    if (years <= 0) return 0.0;
    return std::pow(1.0 + total_return, 1.0 / years) - 1.0;
}

/**
 * @brief Annualize volatility
 */
inline double annualize_volatility(double vol, int periods_per_year = 252) {
    return vol * std::sqrt(periods_per_year);
}

/**
 * @brief Calculate CAGR (Compound Annual Growth Rate)
 */
inline double cagr(double start_value, double end_value, double years) {
    if (start_value <= 0 || years <= 0) return 0.0;
    return std::pow(end_value / start_value, 1.0 / years) - 1.0;
}

//=============================================================================
// Return Distribution Analysis
//=============================================================================

struct ReturnDistribution {
    double mean = 0.0;
    double std_dev = 0.0;
    double skewness = 0.0;
    double kurtosis = 0.0;
    double min = 0.0;
    double max = 0.0;
    double median = 0.0;
    double percentile_5 = 0.0;
    double percentile_25 = 0.0;
    double percentile_75 = 0.0;
    double percentile_95 = 0.0;

    int positive_count = 0;
    int negative_count = 0;
    double positive_mean = 0.0;
    double negative_mean = 0.0;

    static ReturnDistribution calculate(const std::vector<double>& returns) {
        ReturnDistribution dist;
        if (returns.empty()) return dist;

        dist.mean = analytics::mean(returns);
        dist.std_dev = analytics::std_dev(returns);
        dist.skewness = analytics::skewness(returns);
        dist.kurtosis = analytics::kurtosis(returns);
        dist.median = analytics::median(returns);

        auto minmax = std::minmax_element(returns.begin(), returns.end());
        dist.min = *minmax.first;
        dist.max = *minmax.second;

        dist.percentile_5 = percentile(returns, 5);
        dist.percentile_25 = percentile(returns, 25);
        dist.percentile_75 = percentile(returns, 75);
        dist.percentile_95 = percentile(returns, 95);

        double pos_sum = 0, neg_sum = 0;
        for (double r : returns) {
            if (r > 0) {
                dist.positive_count++;
                pos_sum += r;
            } else if (r < 0) {
                dist.negative_count++;
                neg_sum += r;
            }
        }

        if (dist.positive_count > 0) dist.positive_mean = pos_sum / dist.positive_count;
        if (dist.negative_count > 0) dist.negative_mean = neg_sum / dist.negative_count;

        return dist;
    }
};

} // namespace trading::analytics

#endif // TRADING_ANALYTICS_RETURNS_HPP
