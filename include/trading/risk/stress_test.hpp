#pragma once

/**
 * @file stress_test.hpp
 * @brief Stress Testing Framework
 * 
 * Implements:
 * - Historical scenario replay (GFC, COVID, etc.)
 * - Hypothetical scenarios
 * - Factor shocks
 * - Sensitivity analysis
 * - Reverse stress testing
 */

#ifndef TRADING_RISK_STRESS_TEST_HPP
#define TRADING_RISK_STRESS_TEST_HPP

#include "../types.hpp"
#include <vector>
#include <string>
#include <map>
#include <functional>
#include <cmath>

namespace trading::risk {

//=============================================================================
// Scenario Definition
//=============================================================================

struct FactorShock {
    std::string factor_name;
    double shock_pct;         // % change (e.g., -20 for -20%)
    double current_value = 0; // Current factor value
    double shocked_value = 0; // Value after shock
};

struct Scenario {
    std::string name;
    std::string description;
    std::string category; // "historical", "hypothetical", "regulatory"

    std::vector<FactorShock> shocks;

    // Market-wide shocks
    double equity_shock_pct = 0;
    double rates_shock_bps = 0;
    double credit_spread_bps = 0;
    double fx_shock_pct = 0;
    double vol_shock_pct = 0;
    double commodity_shock_pct = 0;

    // Time period for historical scenarios
    std::string start_date;
    std::string end_date;
    int duration_days = 1;
};

//=============================================================================
// Stress Test Result
//=============================================================================

struct StressResult {
    std::string scenario_name;

    double portfolio_value_before = 0;
    double portfolio_value_after = 0;
    double pnl_impact = 0;
    double pnl_impact_pct = 0;

    // Breakdown by asset/factor
    std::map<std::string, double> impact_by_asset;
    std::map<std::string, double> impact_by_factor;

    // Risk metrics under stress
    double var_before = 0;
    double var_after = 0;
    double volatility_before = 0;
    double volatility_after = 0;

    bool breaches_limit = false;
    std::string breach_details;
};

//=============================================================================
// Historical Scenarios
//=============================================================================

class HistoricalScenarios {
public:
    static Scenario black_monday_1987() {
        Scenario s;
        s.name = "Black Monday 1987";
        s.description = "October 19, 1987 stock market crash";
        s.category = "historical";
        s.equity_shock_pct = -22.6;
        s.vol_shock_pct = 200;
        s.start_date = "1987-10-19";
        s.end_date = "1987-10-19";
        s.duration_days = 1;
        return s;
    }

    static Scenario asian_crisis_1997() {
        Scenario s;
        s.name = "Asian Financial Crisis";
        s.description = "1997-1998 Asian currency and market crisis";
        s.category = "historical";
        s.equity_shock_pct = -35;
        s.fx_shock_pct = -40;
        s.credit_spread_bps = 200;
        s.start_date = "1997-07-01";
        s.end_date = "1998-01-31";
        s.duration_days = 180;
        return s;
    }

    static Scenario dot_com_crash() {
        Scenario s;
        s.name = "Dot-Com Crash";
        s.description = "2000-2002 technology bubble burst";
        s.category = "historical";
        s.equity_shock_pct = -78; // NASDAQ peak to trough
        s.vol_shock_pct = 100;
        s.start_date = "2000-03-10";
        s.end_date = "2002-10-09";
        s.duration_days = 912;
        return s;
    }

    static Scenario gfc_2008() {
        Scenario s;
        s.name = "Global Financial Crisis";
        s.description = "2008 global financial crisis (Lehman collapse)";
        s.category = "historical";
        s.equity_shock_pct = -50;
        s.credit_spread_bps = 500;
        s.vol_shock_pct = 300;
        s.rates_shock_bps = -200;
        s.start_date = "2008-09-15";
        s.end_date = "2009-03-09";
        s.duration_days = 175;
        return s;
    }

    static Scenario flash_crash_2010() {
        Scenario s;
        s.name = "Flash Crash 2010";
        s.description = "May 6, 2010 flash crash";
        s.category = "historical";
        s.equity_shock_pct = -9.2;
        s.vol_shock_pct = 150;
        s.duration_days = 1;
        return s;
    }

    static Scenario covid_crash_2020() {
        Scenario s;
        s.name = "COVID-19 Crash";
        s.description = "March 2020 pandemic market crash";
        s.category = "historical";
        s.equity_shock_pct = -34;
        s.vol_shock_pct = 400; // VIX hit 82
        s.credit_spread_bps = 300;
        s.commodity_shock_pct = -65; // Oil went negative
        s.start_date = "2020-02-19";
        s.end_date = "2020-03-23";
        s.duration_days = 33;
        return s;
    }

    static Scenario rates_shock_2022() {
        Scenario s;
        s.name = "2022 Rate Shock";
        s.description = "2022 aggressive Fed tightening";
        s.category = "historical";
        s.equity_shock_pct = -25;
        s.rates_shock_bps = 400;
        s.credit_spread_bps = 150;
        s.start_date = "2022-01-01";
        s.end_date = "2022-10-12";
        s.duration_days = 285;
        return s;
    }

    static std::vector<Scenario> all() {
        return {black_monday_1987(), asian_crisis_1997(), dot_com_crash(),   gfc_2008(),
                flash_crash_2010(),  covid_crash_2020(),  rates_shock_2022()};
    }
};

//=============================================================================
// Hypothetical Scenarios
//=============================================================================

class HypotheticalScenarios {
public:
    static Scenario equity_crash(double shock_pct = -30) {
        Scenario s;
        s.name = "Equity Crash";
        s.description = "Hypothetical equity market crash";
        s.category = "hypothetical";
        s.equity_shock_pct = shock_pct;
        s.vol_shock_pct = 150;
        s.credit_spread_bps = 100;
        return s;
    }

    static Scenario rates_spike(int bps = 200) {
        Scenario s;
        s.name = "Rates Spike";
        s.description = "Sudden interest rate increase";
        s.category = "hypothetical";
        s.rates_shock_bps = bps;
        s.equity_shock_pct = -10;
        s.credit_spread_bps = 50;
        return s;
    }

    static Scenario rates_collapse(int bps = -150) {
        Scenario s;
        s.name = "Rates Collapse";
        s.description = "Flight to quality / rates drop";
        s.category = "hypothetical";
        s.rates_shock_bps = bps;
        s.equity_shock_pct = -20;
        s.credit_spread_bps = 200;
        return s;
    }

    static Scenario credit_crisis() {
        Scenario s;
        s.name = "Credit Crisis";
        s.description = "Corporate credit crisis";
        s.category = "hypothetical";
        s.credit_spread_bps = 400;
        s.equity_shock_pct = -25;
        s.vol_shock_pct = 100;
        return s;
    }

    static Scenario currency_crisis(double fx_shock = -30) {
        Scenario s;
        s.name = "Currency Crisis";
        s.description = "Major currency devaluation";
        s.category = "hypothetical";
        s.fx_shock_pct = fx_shock;
        s.rates_shock_bps = 300;
        s.equity_shock_pct = -20;
        return s;
    }

    static Scenario stagflation() {
        Scenario s;
        s.name = "Stagflation";
        s.description = "High inflation + economic slowdown";
        s.category = "hypothetical";
        s.rates_shock_bps = 300;
        s.equity_shock_pct = -30;
        s.commodity_shock_pct = 50;
        s.credit_spread_bps = 200;
        return s;
    }

    static Scenario deflation() {
        Scenario s;
        s.name = "Deflation";
        s.description = "Deflationary spiral";
        s.category = "hypothetical";
        s.rates_shock_bps = -200;
        s.equity_shock_pct = -40;
        s.commodity_shock_pct = -30;
        return s;
    }

    static Scenario vol_explosion() {
        Scenario s;
        s.name = "Volatility Explosion";
        s.description = "Extreme volatility spike";
        s.category = "hypothetical";
        s.vol_shock_pct = 500;
        s.equity_shock_pct = -15;
        return s;
    }
};

//=============================================================================
// Stress Test Engine
//=============================================================================

struct StressPosition {
    std::string asset_id;
    std::string asset_class; // "equity", "fixed_income", "fx", "commodity"
    double quantity = 0;
    double price = 0;
    double market_value = 0;

    // Sensitivities
    double beta = 1.0;             // Equity beta
    double duration = 0;           // Bond duration
    double dv01 = 0;               // Dollar value of 1bp
    double delta = 1.0;            // Option delta
    double vega = 0;               // Option vega
    double fx_exposure = 0;        // FX exposure
    double commodity_exposure = 0; // Commodity exposure
};

class StressTestEngine {
public:
    void add_position(const StressPosition& pos) {
        positions_.push_back(pos);
        recalculate_portfolio();
    }

    void set_positions(const std::vector<StressPosition>& positions) {
        positions_ = positions;
        recalculate_portfolio();
    }

    void clear_positions() {
        positions_.clear();
        portfolio_value_ = 0;
    }

    /**
     * @brief Run a single scenario stress test
     */
    StressResult run_scenario(const Scenario& scenario) const {
        StressResult result;
        result.scenario_name = scenario.name;
        result.portfolio_value_before = portfolio_value_;

        double total_impact = 0;

        for (const auto& pos : positions_) {
            double impact = calculate_position_impact(pos, scenario);
            total_impact += impact;
            result.impact_by_asset[pos.asset_id] = impact;
        }

        // Aggregate by factor
        result.impact_by_factor["Equity"] = calculate_equity_impact(scenario);
        result.impact_by_factor["Rates"] = calculate_rates_impact(scenario);
        result.impact_by_factor["Credit"] = calculate_credit_impact(scenario);
        result.impact_by_factor["FX"] = calculate_fx_impact(scenario);
        result.impact_by_factor["Volatility"] = calculate_vol_impact(scenario);
        result.impact_by_factor["Commodity"] = calculate_commodity_impact(scenario);

        result.pnl_impact = total_impact;
        result.portfolio_value_after = portfolio_value_ + total_impact;
        result.pnl_impact_pct = portfolio_value_ > 0 ? (total_impact / portfolio_value_) * 100 : 0;

        // Check against limits
        if (loss_limit_ > 0 && -total_impact > loss_limit_) {
            result.breaches_limit = true;
            result.breach_details = "Exceeds loss limit of " + std::to_string(loss_limit_);
        }

        return result;
    }

    /**
     * @brief Run multiple scenarios
     */
    std::vector<StressResult> run_scenarios(const std::vector<Scenario>& scenarios) const {
        std::vector<StressResult> results;
        results.reserve(scenarios.size());
        for (const auto& s : scenarios) {
            results.push_back(run_scenario(s));
        }
        return results;
    }

    /**
     * @brief Run all historical scenarios
     */
    std::vector<StressResult> run_historical_scenarios() const {
        return run_scenarios(HistoricalScenarios::all());
    }

    /**
     * @brief Sensitivity analysis - shock a single factor
     */
    std::vector<std::pair<double, double>> sensitivity_analysis(const std::string& factor,
                                                                double min_shock, double max_shock,
                                                                int num_points = 10) const {

        std::vector<std::pair<double, double>> results;
        double step = (max_shock - min_shock) / (num_points - 1);

        for (int i = 0; i < num_points; ++i) {
            double shock = min_shock + i * step;
            Scenario s;
            s.name = factor + " sensitivity";

            if (factor == "equity")
                s.equity_shock_pct = shock;
            else if (factor == "rates")
                s.rates_shock_bps = shock;
            else if (factor == "credit")
                s.credit_spread_bps = shock;
            else if (factor == "fx")
                s.fx_shock_pct = shock;
            else if (factor == "vol")
                s.vol_shock_pct = shock;
            else if (factor == "commodity")
                s.commodity_shock_pct = shock;

            auto result = run_scenario(s);
            results.emplace_back(shock, result.pnl_impact);
        }

        return results;
    }

    /**
     * @brief Reverse stress test - find shock level for target loss
     */
    double reverse_stress_test(const std::string& factor, double target_loss,
                               double tolerance = 0.01) const {
        // Binary search for shock level
        double low = -100, high = 100;

        for (int iter = 0; iter < 50; ++iter) {
            double mid = (low + high) / 2;

            Scenario s;
            if (factor == "equity")
                s.equity_shock_pct = mid;
            else if (factor == "rates")
                s.rates_shock_bps = mid;
            else if (factor == "credit")
                s.credit_spread_bps = mid;
            else if (factor == "fx")
                s.fx_shock_pct = mid;
            else if (factor == "commodity")
                s.commodity_shock_pct = mid;

            auto result = run_scenario(s);
            double loss = -result.pnl_impact;

            if (std::abs(loss - target_loss) < tolerance * target_loss) {
                return mid;
            }

            if (loss < target_loss) {
                low = mid;
            } else {
                high = mid;
            }
        }

        return (low + high) / 2;
    }

    void set_loss_limit(double limit) { loss_limit_ = limit; }
    double portfolio_value() const { return portfolio_value_; }
    const std::vector<StressPosition>& positions() const { return positions_; }

private:
    void recalculate_portfolio() {
        portfolio_value_ = 0;
        for (const auto& pos : positions_) {
            portfolio_value_ += pos.market_value;
        }
    }

    double calculate_position_impact(const StressPosition& pos, const Scenario& s) const {
        double impact = 0;

        if (pos.asset_class == "equity") {
            impact += pos.market_value * pos.beta * (s.equity_shock_pct / 100.0);
            impact += pos.vega * (s.vol_shock_pct / 100.0);
        } else if (pos.asset_class == "fixed_income") {
            // Duration-based impact
            impact -= pos.market_value * pos.duration * (s.rates_shock_bps / 10000.0);
            // Credit spread impact (assuming some credit sensitivity)
            impact -= pos.market_value * 0.5 * pos.duration * (s.credit_spread_bps / 10000.0);
        } else if (pos.asset_class == "fx") {
            impact += pos.fx_exposure * (s.fx_shock_pct / 100.0);
        } else if (pos.asset_class == "commodity") {
            impact += pos.commodity_exposure * (s.commodity_shock_pct / 100.0);
        }

        return impact;
    }

    double calculate_equity_impact(const Scenario& s) const {
        double impact = 0;
        for (const auto& pos : positions_) {
            if (pos.asset_class == "equity") {
                impact += pos.market_value * pos.beta * (s.equity_shock_pct / 100.0);
            }
        }
        return impact;
    }

    double calculate_rates_impact(const Scenario& s) const {
        double impact = 0;
        for (const auto& pos : positions_) {
            if (pos.asset_class == "fixed_income") {
                impact -= pos.market_value * pos.duration * (s.rates_shock_bps / 10000.0);
            }
        }
        return impact;
    }

    double calculate_credit_impact(const Scenario& s) const {
        double impact = 0;
        for (const auto& pos : positions_) {
            if (pos.asset_class == "fixed_income") {
                impact -= pos.market_value * 0.5 * pos.duration * (s.credit_spread_bps / 10000.0);
            }
        }
        return impact;
    }

    double calculate_fx_impact(const Scenario& s) const {
        double impact = 0;
        for (const auto& pos : positions_) {
            impact += pos.fx_exposure * (s.fx_shock_pct / 100.0);
        }
        return impact;
    }

    double calculate_vol_impact(const Scenario& s) const {
        double impact = 0;
        for (const auto& pos : positions_) {
            impact += pos.vega * (s.vol_shock_pct / 100.0);
        }
        return impact;
    }

    double calculate_commodity_impact(const Scenario& s) const {
        double impact = 0;
        for (const auto& pos : positions_) {
            impact += pos.commodity_exposure * (s.commodity_shock_pct / 100.0);
        }
        return impact;
    }

private:
    std::vector<StressPosition> positions_;
    double portfolio_value_ = 0;
    double loss_limit_ = 0;
};

} // namespace trading::risk

#endif // TRADING_RISK_STRESS_TEST_HPP
