#pragma once

/**
 * @file allocation.hpp
 * @brief Asset Allocation Models and Strategies
 * 
 * Implements:
 * - Strategic asset allocation
 * - Tactical asset allocation
 * - Factor-based allocation
 * - Dynamic allocation strategies
 */

#ifndef TRADING_PORTFOLIO_ALLOCATION_HPP
#define TRADING_PORTFOLIO_ALLOCATION_HPP

#include "../types.hpp"
#include "optimizer.hpp"
#include <vector>
#include <string>
#include <map>
#include <cmath>
#include <algorithm>

namespace trading::portfolio {

//=============================================================================
// Asset Class Definition
//=============================================================================

enum class AssetClass {
    EQUITY_US,
    EQUITY_INTL_DEV,
    EQUITY_EM,
    FIXED_INCOME_GOVT,
    FIXED_INCOME_CORP,
    FIXED_INCOME_EM,
    REAL_ESTATE,
    COMMODITIES,
    ALTERNATIVES,
    CASH
};

struct AssetClassInfo {
    AssetClass asset_class;
    std::string name;
    double expected_return;
    double volatility;
    std::vector<std::string> etfs; // Representative ETFs
};

//=============================================================================
// Allocation Model
//=============================================================================

struct AllocationModel {
    std::string name;
    std::string description;
    std::map<AssetClass, double> weights;

    double get_weight(AssetClass ac) const {
        auto it = weights.find(ac);
        return it != weights.end() ? it->second : 0;
    }

    void normalize() {
        double sum = 0;
        for (const auto& [ac, w] : weights)
            sum += w;
        if (sum > 0) {
            for (auto& [ac, w] : weights)
                w /= sum;
        }
    }
};

//=============================================================================
// Strategic Allocation Models
//=============================================================================

class StrategicAllocation {
public:
    /**
     * @brief Conservative allocation (70/30 bonds/stocks)
     */
    static AllocationModel conservative() {
        AllocationModel model;
        model.name = "Conservative";
        model.description = "70% fixed income, 30% equity";
        model.weights = {
            {AssetClass::EQUITY_US, 0.20},         {AssetClass::EQUITY_INTL_DEV, 0.08},
            {AssetClass::EQUITY_EM, 0.02},         {AssetClass::FIXED_INCOME_GOVT, 0.40},
            {AssetClass::FIXED_INCOME_CORP, 0.25}, {AssetClass::CASH, 0.05}};
        return model;
    }

    /**
     * @brief Moderate allocation (40/60 bonds/stocks)
     */
    static AllocationModel moderate() {
        AllocationModel model;
        model.name = "Moderate";
        model.description = "40% fixed income, 60% equity";
        model.weights = {{AssetClass::EQUITY_US, 0.40},
                         {AssetClass::EQUITY_INTL_DEV, 0.15},
                         {AssetClass::EQUITY_EM, 0.05},
                         {AssetClass::FIXED_INCOME_GOVT, 0.20},
                         {AssetClass::FIXED_INCOME_CORP, 0.15},
                         {AssetClass::REAL_ESTATE, 0.03},
                         {AssetClass::CASH, 0.02}};
        return model;
    }

    /**
     * @brief Aggressive allocation (20/80 bonds/stocks)
     */
    static AllocationModel aggressive() {
        AllocationModel model;
        model.name = "Aggressive";
        model.description = "20% fixed income, 80% equity";
        model.weights = {
            {AssetClass::EQUITY_US, 0.50},         {AssetClass::EQUITY_INTL_DEV, 0.20},
            {AssetClass::EQUITY_EM, 0.10},         {AssetClass::FIXED_INCOME_GOVT, 0.05},
            {AssetClass::FIXED_INCOME_CORP, 0.10}, {AssetClass::REAL_ESTATE, 0.03},
            {AssetClass::COMMODITIES, 0.02}};
        return model;
    }

    /**
     * @brief All-weather portfolio (Ray Dalio inspired)
     */
    static AllocationModel all_weather() {
        AllocationModel model;
        model.name = "All Weather";
        model.description = "Balanced for all economic environments";
        model.weights = {{AssetClass::EQUITY_US, 0.30},
                         {AssetClass::FIXED_INCOME_GOVT, 0.40},
                         {AssetClass::FIXED_INCOME_CORP, 0.15},
                         {AssetClass::COMMODITIES, 0.075},
                         {AssetClass::REAL_ESTATE, 0.075}};
        return model;
    }

    /**
     * @brief Target date allocation based on years to retirement
     */
    static AllocationModel target_date(int years_to_retirement) {
        AllocationModel model;
        model.name = "Target Date " + std::to_string(2024 + years_to_retirement);

        // Glide path: more equity when young, more bonds when near retirement
        double equity_pct = std::clamp(0.90 - 0.015 * (30 - years_to_retirement), 0.30, 0.90);
        double bond_pct = 1.0 - equity_pct - 0.02;

        model.weights = {{AssetClass::EQUITY_US, equity_pct * 0.60},
                         {AssetClass::EQUITY_INTL_DEV, equity_pct * 0.30},
                         {AssetClass::EQUITY_EM, equity_pct * 0.10},
                         {AssetClass::FIXED_INCOME_GOVT, bond_pct * 0.50},
                         {AssetClass::FIXED_INCOME_CORP, bond_pct * 0.50},
                         {AssetClass::CASH, 0.02}};

        model.description = "Equity: " + std::to_string(int(equity_pct * 100)) + "%";
        return model;
    }

    /**
     * @brief Custom allocation based on risk tolerance (1-10 scale)
     */
    static AllocationModel by_risk_tolerance(int risk_level) {
        risk_level = std::clamp(risk_level, 1, 10);

        AllocationModel model;
        model.name = "Risk Level " + std::to_string(risk_level);

        double equity = 0.10 + risk_level * 0.08; // 18% to 90%
        double bonds = 0.85 - risk_level * 0.08;  // 77% to 5%
        double alt = risk_level > 5 ? 0.05 : 0;
        double cash = 1.0 - equity - bonds - alt;

        model.weights = {{AssetClass::EQUITY_US, equity * 0.55},
                         {AssetClass::EQUITY_INTL_DEV, equity * 0.30},
                         {AssetClass::EQUITY_EM, equity * 0.15},
                         {AssetClass::FIXED_INCOME_GOVT, bonds * 0.60},
                         {AssetClass::FIXED_INCOME_CORP, bonds * 0.40},
                         {AssetClass::ALTERNATIVES, alt},
                         {AssetClass::CASH, cash}};

        return model;
    }
};

//=============================================================================
// Tactical Allocation
//=============================================================================

struct MarketSignals {
    double momentum_score = 0;        // -1 to 1
    double value_score = 0;           // -1 to 1
    double volatility_regime = 0;     // 0 = low, 1 = high
    double yield_curve_slope = 0;     // Positive = normal
    double credit_spread = 0;         // bps
    double economic_growth = 0;       // -1 to 1
    double inflation_expectation = 0; // Annual %
};

class TacticalAllocation {
public:
    /**
     * @brief Adjust strategic allocation based on market signals
     */
    AllocationModel adjust_allocation(const AllocationModel& strategic,
                                      const MarketSignals& signals, double max_deviation = 0.10) {
        AllocationModel tactical = strategic;
        tactical.name = strategic.name + " (Tactical)";

        // Momentum overlay
        if (signals.momentum_score > 0.3) {
            // Overweight equity
            adjust_weight(tactical, AssetClass::EQUITY_US, max_deviation * signals.momentum_score);
            adjust_weight(tactical, AssetClass::FIXED_INCOME_GOVT,
                          -max_deviation * signals.momentum_score * 0.5);
        } else if (signals.momentum_score < -0.3) {
            // Underweight equity
            adjust_weight(tactical, AssetClass::EQUITY_US, max_deviation * signals.momentum_score);
            adjust_weight(tactical, AssetClass::FIXED_INCOME_GOVT,
                          -max_deviation * signals.momentum_score * 0.5);
        }

        // Volatility regime
        if (signals.volatility_regime > 0.7) {
            // High vol: reduce risk
            double risk_reduction = (signals.volatility_regime - 0.5) * max_deviation;
            adjust_weight(tactical, AssetClass::EQUITY_US, -risk_reduction);
            adjust_weight(tactical, AssetClass::EQUITY_EM, -risk_reduction);
            adjust_weight(tactical, AssetClass::CASH, risk_reduction * 2);
        }

        // Yield curve signal
        if (signals.yield_curve_slope < 0) {
            // Inverted: recession signal
            adjust_weight(tactical, AssetClass::EQUITY_US, -max_deviation * 0.5);
            adjust_weight(tactical, AssetClass::FIXED_INCOME_GOVT, max_deviation * 0.5);
        }

        // Credit spread signal
        if (signals.credit_spread > 300) {
            // Wide spreads: reduce credit risk
            adjust_weight(tactical, AssetClass::FIXED_INCOME_CORP, -max_deviation * 0.5);
            adjust_weight(tactical, AssetClass::FIXED_INCOME_GOVT, max_deviation * 0.5);
        }

        // Normalize
        tactical.normalize();

        return tactical;
    }

    /**
     * @brief Risk-on / Risk-off allocation
     */
    AllocationModel risk_on_off(const AllocationModel& base, bool risk_on) {
        AllocationModel adjusted = base;
        adjusted.name = base.name + (risk_on ? " (Risk-On)" : " (Risk-Off)");

        double shift = risk_on ? 0.15 : -0.15;

        adjust_weight(adjusted, AssetClass::EQUITY_US, shift);
        adjust_weight(adjusted, AssetClass::EQUITY_EM, shift * 0.5);
        adjust_weight(adjusted, AssetClass::FIXED_INCOME_GOVT, -shift);
        adjust_weight(adjusted, AssetClass::CASH, risk_on ? -0.05 : 0.10);

        adjusted.normalize();
        return adjusted;
    }

private:
    void adjust_weight(AllocationModel& model, AssetClass ac, double delta) {
        auto it = model.weights.find(ac);
        if (it != model.weights.end()) {
            it->second = std::clamp(it->second + delta, 0.0, 1.0);
        } else if (delta > 0) {
            model.weights[ac] = delta;
        }
    }
};

//=============================================================================
// Factor Allocation
//=============================================================================

enum class Factor {
    MARKET,
    SIZE,  // Small vs Large
    VALUE, // Value vs Growth
    MOMENTUM,
    QUALITY,
    LOW_VOLATILITY,
    DIVIDEND_YIELD
};

struct FactorExposure {
    Factor factor;
    double target_exposure; // Target beta/loading
    double current_exposure;
    std::vector<std::string> etfs; // ETFs to implement
};

class FactorAllocation {
public:
    /**
     * @brief Create multi-factor portfolio
     */
    std::map<std::string, double>
    multi_factor_portfolio(const std::vector<FactorExposure>& target_exposures,
                           const std::map<std::string, std::map<Factor, double>>& etf_exposures) {

        std::map<std::string, double> weights;

        // Simple approach: proportional allocation to factor ETFs
        double total_target = 0;
        for (const auto& exp : target_exposures) {
            total_target += std::abs(exp.target_exposure);
        }

        for (const auto& exp : target_exposures) {
            if (exp.etfs.empty()) continue;

            double factor_weight = std::abs(exp.target_exposure) / total_target;
            double per_etf = factor_weight / exp.etfs.size();

            for (const auto& etf : exp.etfs) {
                weights[etf] += per_etf;
            }
        }

        // Normalize
        double sum = 0;
        for (const auto& [etf, w] : weights)
            sum += w;
        if (sum > 0) {
            for (auto& [etf, w] : weights)
                w /= sum;
        }

        return weights;
    }

    /**
     * @brief Value-weighted factor tilt
     */
    std::map<std::string, double> factor_tilt(const std::map<std::string, double>& base_weights,
                                              Factor factor, double tilt_strength,
                                              const std::map<std::string, double>& factor_scores) {

        std::map<std::string, double> tilted;

        // Tilt weights based on factor scores
        double total = 0;
        for (const auto& [symbol, base_w] : base_weights) {
            double score = factor_scores.count(symbol) ? factor_scores.at(symbol) : 0;
            double tilted_w = base_w * (1 + tilt_strength * score);
            tilted[symbol] = std::max(tilted_w, 0.0);
            total += tilted[symbol];
        }

        // Normalize
        if (total > 0) {
            for (auto& [symbol, w] : tilted)
                w /= total;
        }

        return tilted;
    }
};

//=============================================================================
// Dynamic Allocation Strategies
//=============================================================================

class DynamicAllocation {
public:
    /**
     * @brief Constant proportion portfolio insurance (CPPI)
     */
    struct CPPIResult {
        double risky_allocation;
        double safe_allocation;
        double cushion;
        double floor;
    };

    CPPIResult cppi(double portfolio_value, double floor_pct = 0.80, double multiplier = 3.0) {
        CPPIResult result;
        result.floor = portfolio_value * floor_pct;
        result.cushion = portfolio_value - result.floor;
        result.risky_allocation = std::min(multiplier * result.cushion / portfolio_value, 1.0);
        result.safe_allocation = 1.0 - result.risky_allocation;
        return result;
    }

    /**
     * @brief Volatility targeting
     */
    double volatility_target_allocation(double current_volatility, double target_volatility,
                                        double max_leverage = 1.5) {
        if (current_volatility <= 0) return 1.0;
        double raw_alloc = target_volatility / current_volatility;
        return std::clamp(raw_alloc, 0.0, max_leverage);
    }

    /**
     * @brief Trend following allocation
     */
    double trend_following_allocation(const std::vector<double>& prices, int short_window = 50,
                                      int long_window = 200) {
        if (prices.size() < static_cast<size_t>(long_window)) return 0.5;

        // Calculate moving averages
        double short_ma = 0, long_ma = 0;
        int n = prices.size();

        for (int i = n - short_window; i < n; ++i)
            short_ma += prices[i];
        short_ma /= short_window;

        for (int i = n - long_window; i < n; ++i)
            long_ma += prices[i];
        long_ma /= long_window;

        // Allocation based on trend
        if (short_ma > long_ma * 1.02)
            return 1.0; // Strong uptrend
        else if (short_ma > long_ma)
            return 0.75; // Weak uptrend
        else if (short_ma > long_ma * 0.98)
            return 0.5; // Sideways
        else if (short_ma > long_ma * 0.95)
            return 0.25; // Weak downtrend
        else
            return 0.0; // Strong downtrend
    }

    /**
     * @brief Risk parity across asset classes
     */
    std::map<AssetClass, double>
    risk_parity_allocation(const std::map<AssetClass, double>& volatilities) {

        std::map<AssetClass, double> weights;
        double total_inv_vol = 0;

        for (const auto& [ac, vol] : volatilities) {
            if (vol > 0) {
                double inv_vol = 1.0 / vol;
                weights[ac] = inv_vol;
                total_inv_vol += inv_vol;
            }
        }

        // Normalize
        if (total_inv_vol > 0) {
            for (auto& [ac, w] : weights)
                w /= total_inv_vol;
        }

        return weights;
    }
};

} // namespace trading::portfolio

#endif // TRADING_PORTFOLIO_ALLOCATION_HPP
