#pragma once

/**
 * @file backtest_config.hpp
 * @brief Configuration for backtesting
 */

#ifndef TRADING_BACKTEST_CONFIG_HPP
#define TRADING_BACKTEST_CONFIG_HPP

#include "../types.hpp"
#include "../historical/bar.hpp"
#include <string>
#include <vector>
#include <chrono>

namespace trading::backtest {

using namespace trading::historical;

//=============================================================================
// Execution Model
//=============================================================================

enum class ExecutionModel : uint8_t {
    CLOSE_TO_CLOSE, ///< Execute at bar close price
    OPEN_TO_OPEN,   ///< Execute at next bar open
    INTRABAR,       ///< Simulate intrabar execution
    VWAP,           ///< Execute at bar VWAP
};

enum class FillModel : uint8_t {
    IMMEDIATE, ///< Fill entire order immediately
    PARTIAL,   ///< May have partial fills based on volume
    REALISTIC, ///< Volume participation + market impact
};

enum class SlippageModel : uint8_t {
    NONE,             ///< No slippage
    FIXED,            ///< Fixed amount per share
    PERCENTAGE,       ///< Percentage of price
    VOLATILITY_BASED, ///< Based on ATR/volatility
    SPREAD_BASED,     ///< Based on bid-ask spread
};

//=============================================================================
// Cost Configuration
//=============================================================================

struct CostConfig {
    // Commission
    double commission_per_share = 0.0;
    double commission_per_trade = 0.0;
    double commission_pct = 0.0;
    double min_commission = 0.0;
    double max_commission = 0.0;

    // Slippage
    SlippageModel slippage_model = SlippageModel::FIXED;
    double slippage_fixed = 0.01;   ///< Fixed slippage per share
    double slippage_pct = 0.001;    ///< 0.1% slippage
    double slippage_vol_mult = 0.5; ///< Multiplier for volatility-based

    // Spread
    double default_spread_bps = 10.0; ///< Default spread in basis points

    // Borrowing costs (for shorts)
    double borrow_rate_annual = 0.02; ///< 2% annual borrow rate

    // Financing costs
    double margin_rate_annual = 0.05; ///< 5% annual margin rate

    //=========================================================================
    // Presets
    //=========================================================================

    static CostConfig zero() { return CostConfig{}; }

    static CostConfig retail() {
        CostConfig c;
        c.commission_per_trade = 0.0; // Most brokers now free
        c.slippage_model = SlippageModel::FIXED;
        c.slippage_fixed = 0.01;
        c.default_spread_bps = 5.0;
        return c;
    }

    static CostConfig institutional() {
        CostConfig c;
        c.commission_per_share = 0.005;
        c.slippage_model = SlippageModel::VOLATILITY_BASED;
        c.slippage_vol_mult = 0.3;
        c.default_spread_bps = 2.0;
        return c;
    }

    static CostConfig conservative() {
        CostConfig c;
        c.commission_per_share = 0.01;
        c.commission_per_trade = 1.0;
        c.slippage_model = SlippageModel::PERCENTAGE;
        c.slippage_pct = 0.002; // 20 bps
        c.default_spread_bps = 10.0;
        return c;
    }
};

//=============================================================================
// Risk Limits
//=============================================================================

struct RiskLimits {
    double max_position_size = 0.20;         ///< Max single position as % of equity
    double max_sector_exposure = 0.40;       ///< Max sector exposure
    double max_gross_exposure = 2.0;         ///< Max gross leverage
    double max_net_exposure = 1.0;           ///< Max net exposure
    double max_drawdown = 0.25;              ///< Max drawdown before stopping
    int max_positions = 50;                  ///< Max concurrent positions
    int max_daily_trades = 100;              ///< Max trades per day
    double max_order_size_pct_volume = 0.10; ///< Max order as % of bar volume

    static RiskLimits relaxed() {
        RiskLimits r;
        r.max_position_size = 1.0;
        r.max_gross_exposure = 10.0;
        r.max_net_exposure = 5.0;
        r.max_drawdown = 1.0;
        r.max_positions = 1000;
        r.max_daily_trades = 10000;
        return r;
    }

    static RiskLimits conservative() {
        RiskLimits r;
        r.max_position_size = 0.05;
        r.max_gross_exposure = 1.0;
        r.max_net_exposure = 0.5;
        r.max_drawdown = 0.10;
        r.max_positions = 20;
        return r;
    }
};

//=============================================================================
// Backtest Configuration
//=============================================================================

struct BacktestConfig {
    // Identification
    std::string name = "Backtest";
    std::string description;

    // Time range
    Timestamp start_date;
    Timestamp end_date;

    // Capital
    double initial_capital = 100000.0;
    std::string base_currency = "USD";

    // Data
    BarPeriod bar_period = BarPeriod::DAY_1;
    std::vector<InstrumentId> universe;

    // Execution
    ExecutionModel execution_model = ExecutionModel::CLOSE_TO_CLOSE;
    FillModel fill_model = FillModel::IMMEDIATE;

    // Costs
    CostConfig costs = CostConfig::retail();

    // Risk
    RiskLimits risk_limits;

    // Warmup
    int warmup_bars = 50;

    // Options
    bool allow_shorting = true;
    bool reinvest_profits = true;
    bool fractional_shares = false;
    bool margin_trading = false;
    double margin_requirement = 0.5; ///< 50% margin requirement

    // Logging
    bool verbose = false;
    bool log_trades = true;
    bool log_daily_equity = true;

    //=========================================================================
    // Builders
    //=========================================================================

    BacktestConfig& set_dates(Timestamp start, Timestamp end) {
        start_date = start;
        end_date = end;
        return *this;
    }

    BacktestConfig& set_capital(double capital) {
        initial_capital = capital;
        return *this;
    }

    BacktestConfig& set_universe(std::vector<InstrumentId> instruments) {
        universe = std::move(instruments);
        return *this;
    }

    BacktestConfig& set_bar_period(BarPeriod period) {
        bar_period = period;
        return *this;
    }

    BacktestConfig& set_costs(const CostConfig& c) {
        costs = c;
        return *this;
    }

    BacktestConfig& set_risk_limits(const RiskLimits& r) {
        risk_limits = r;
        return *this;
    }

    //=========================================================================
    // Validation
    //=========================================================================

    bool is_valid() const {
        if (initial_capital <= 0) return false;
        if (start_date >= end_date) return false;
        if (universe.empty()) return false;
        return true;
    }

    std::string validation_error() const {
        if (initial_capital <= 0) return "Initial capital must be positive";
        if (start_date >= end_date) return "Start date must be before end date";
        if (universe.empty()) return "Universe must not be empty";
        return "";
    }
};

//=============================================================================
// Date helpers
//=============================================================================

inline Timestamp make_date(int year, int month, int day) {
    std::tm tm = {};
    tm.tm_year = year - 1900;
    tm.tm_mon = month - 1;
    tm.tm_mday = day;
    std::time_t t = std::mktime(&tm);
    return std::chrono::duration_cast<Timestamp>(std::chrono::seconds(t));
}

} // namespace trading::backtest

#endif // TRADING_BACKTEST_CONFIG_HPP
