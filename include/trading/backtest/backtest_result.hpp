#pragma once

/**
 * @file backtest_result.hpp
 * @brief Backtest results and trade log
 */

#ifndef TRADING_BACKTEST_RESULT_HPP
#define TRADING_BACKTEST_RESULT_HPP

#include "../types.hpp"
#include "../historical/bar.hpp"
#include "../historical/time_series.hpp"
#include "fill_simulator.hpp"
#include <vector>
#include <string>
#include <algorithm>
#include <numeric>
#include <cmath>
#include <iostream>
#include <iomanip>

namespace trading::backtest {

using namespace trading::historical;

//=============================================================================
// Equity Point
//=============================================================================

struct EquityPoint {
    Timestamp timestamp;
    double equity;
    double cash;
    double positions_value;
    double unrealized_pnl;
    double realized_pnl;
    double drawdown; ///< Current drawdown from peak
    double high_water_mark;

    EquityPoint() = default;

    EquityPoint(Timestamp ts, double eq)
        : timestamp(ts), equity(eq), cash(eq), positions_value(0), unrealized_pnl(0),
          realized_pnl(0), drawdown(0), high_water_mark(eq) {}
};

//=============================================================================
// Trade Record
//=============================================================================

struct TradeRecord {
    std::string trade_id;
    InstrumentId instrument;
    std::string strategy_id;

    // Entry
    Timestamp entry_time;
    double entry_price;
    int64_t quantity;

    // Exit
    Timestamp exit_time;
    double exit_price;

    // Results
    double pnl;
    double pnl_pct;
    double commission;
    double slippage;
    int holding_bars;

    // Status
    bool is_closed = false;

    TradeRecord() = default;

    double gross_pnl() const { return (exit_price - entry_price) * quantity; }

    double net_pnl() const { return pnl; }

    bool is_winner() const { return pnl > 0; }
    bool is_loser() const { return pnl < 0; }

    double mae() const { return 0; } // Max adverse excursion (would need bar data)
    double mfe() const { return 0; } // Max favorable excursion
};

//=============================================================================
// Performance Summary
//=============================================================================

struct PerformanceSummary {
    // Returns
    double total_return = 0;
    double total_return_pct = 0;
    double cagr = 0; ///< Compound annual growth rate
    double annualized_return = 0;

    // Risk
    double volatility = 0; ///< Annualized volatility
    double downside_volatility = 0;
    double max_drawdown = 0;
    double max_drawdown_duration = 0; ///< In days/bars
    double avg_drawdown = 0;

    // Risk-adjusted
    double sharpe_ratio = 0;
    double sortino_ratio = 0;
    double calmar_ratio = 0;
    double omega_ratio = 0;

    // Trade statistics
    int total_trades = 0;
    int winning_trades = 0;
    int losing_trades = 0;
    double win_rate = 0;
    double avg_win = 0;
    double avg_loss = 0;
    double largest_win = 0;
    double largest_loss = 0;
    double profit_factor = 0; ///< Gross profit / gross loss
    double expectancy = 0;    ///< Expected value per trade
    double avg_trade_pnl = 0;

    // Costs
    double total_commission = 0;
    double total_slippage = 0;
    double total_costs = 0;

    // Exposure
    double avg_exposure = 0;
    double max_exposure = 0;
    int max_concurrent_positions = 0;

    // Time
    int total_bars = 0;
    int bars_in_market = 0;
    double time_in_market = 0; ///< Percentage
};

//=============================================================================
// Backtest Result
//=============================================================================

class BacktestResult {
public:
    BacktestResult() = default;

    explicit BacktestResult(double initial_capital)
        : initial_capital_(initial_capital), final_capital_(initial_capital) {}

    //=========================================================================
    // Recording
    //=========================================================================

    void record_equity(const EquityPoint& point) {
        equity_curve_.push_back(point);

        // Update high water mark and drawdown
        if (point.equity > high_water_mark_) {
            high_water_mark_ = point.equity;
        }

        double dd = (high_water_mark_ - point.equity) / high_water_mark_;
        if (dd > max_drawdown_) {
            max_drawdown_ = dd;
        }

        final_capital_ = point.equity;
    }

    void record_fill(const Fill& fill) {
        fills_.push_back(fill);
        total_commission_ += fill.commission;
        total_slippage_ += fill.slippage;
    }

    void record_trade(const TradeRecord& trade) { trades_.push_back(trade); }

    //=========================================================================
    // Access
    //=========================================================================

    const std::vector<EquityPoint>& equity_curve() const { return equity_curve_; }
    const std::vector<Fill>& fills() const { return fills_; }
    const std::vector<TradeRecord>& trades() const { return trades_; }

    double initial_capital() const { return initial_capital_; }
    double final_capital() const { return final_capital_; }
    double total_return() const { return final_capital_ - initial_capital_; }
    double total_return_pct() const {
        return initial_capital_ > 0 ? (final_capital_ / initial_capital_ - 1) * 100 : 0;
    }
    double max_drawdown() const { return max_drawdown_; }

    //=========================================================================
    // Equity curve analysis
    //=========================================================================

    std::vector<double> returns() const {
        std::vector<double> ret;
        if (equity_curve_.size() < 2) return ret;

        ret.reserve(equity_curve_.size() - 1);
        for (size_t i = 1; i < equity_curve_.size(); ++i) {
            double prev = equity_curve_[i - 1].equity;
            double curr = equity_curve_[i].equity;
            ret.push_back(prev > 0 ? (curr / prev - 1) : 0);
        }
        return ret;
    }

    std::vector<double> log_returns() const {
        std::vector<double> ret;
        if (equity_curve_.size() < 2) return ret;

        ret.reserve(equity_curve_.size() - 1);
        for (size_t i = 1; i < equity_curve_.size(); ++i) {
            double prev = equity_curve_[i - 1].equity;
            double curr = equity_curve_[i].equity;
            if (prev > 0 && curr > 0) {
                ret.push_back(std::log(curr / prev));
            }
        }
        return ret;
    }

    std::vector<double> drawdown_series() const {
        std::vector<double> dd;
        double hwm = initial_capital_;

        for (const auto& pt : equity_curve_) {
            hwm = std::max(hwm, pt.equity);
            dd.push_back(hwm > 0 ? (hwm - pt.equity) / hwm : 0);
        }
        return dd;
    }

    //=========================================================================
    // Performance calculation
    //=========================================================================

    PerformanceSummary calculate_performance(int bars_per_year = 252) const {
        PerformanceSummary perf;

        // Basic returns
        perf.total_return = total_return();
        perf.total_return_pct = total_return_pct();
        perf.total_bars = equity_curve_.size();

        if (perf.total_bars < 2) return perf;

        auto rets = returns();

        // Annualized return
        double years = static_cast<double>(perf.total_bars) / bars_per_year;
        if (years > 0 && final_capital_ > 0 && initial_capital_ > 0) {
            perf.cagr = (std::pow(final_capital_ / initial_capital_, 1.0 / years) - 1) * 100;
            perf.annualized_return = perf.cagr;
        }

        // Volatility
        double mean_ret = std::accumulate(rets.begin(), rets.end(), 0.0) / rets.size();
        double sq_sum = 0;
        double down_sq_sum = 0;
        for (double r : rets) {
            sq_sum += (r - mean_ret) * (r - mean_ret);
            if (r < 0) down_sq_sum += r * r;
        }
        double variance = sq_sum / rets.size();
        perf.volatility = std::sqrt(variance) * std::sqrt(bars_per_year) * 100;
        perf.downside_volatility =
            std::sqrt(down_sq_sum / rets.size()) * std::sqrt(bars_per_year) * 100;

        // Drawdown
        perf.max_drawdown = max_drawdown_ * 100;
        auto dd = drawdown_series();
        perf.avg_drawdown =
            dd.empty() ? 0 : (std::accumulate(dd.begin(), dd.end(), 0.0) / dd.size()) * 100;

        // Risk-adjusted ratios
        double ann_vol = perf.volatility / 100;
        double ann_ret = perf.annualized_return / 100;
        double ann_down_vol = perf.downside_volatility / 100;

        if (ann_vol > 0) {
            perf.sharpe_ratio = ann_ret / ann_vol;
        }
        if (ann_down_vol > 0) {
            perf.sortino_ratio = ann_ret / ann_down_vol;
        }
        if (max_drawdown_ > 0) {
            perf.calmar_ratio = ann_ret / max_drawdown_;
        }

        // Trade statistics
        perf.total_trades = trades_.size();
        double gross_profit = 0, gross_loss = 0;

        for (const auto& trade : trades_) {
            if (trade.is_winner()) {
                perf.winning_trades++;
                gross_profit += trade.pnl;
                perf.largest_win = std::max(perf.largest_win, trade.pnl);
            } else if (trade.is_loser()) {
                perf.losing_trades++;
                gross_loss += std::abs(trade.pnl);
                perf.largest_loss = std::min(perf.largest_loss, trade.pnl);
            }
        }

        if (perf.total_trades > 0) {
            perf.win_rate = static_cast<double>(perf.winning_trades) / perf.total_trades * 100;
            perf.avg_trade_pnl = perf.total_return / perf.total_trades;
        }
        if (perf.winning_trades > 0) {
            perf.avg_win = gross_profit / perf.winning_trades;
        }
        if (perf.losing_trades > 0) {
            perf.avg_loss = gross_loss / perf.losing_trades;
        }
        if (gross_loss > 0) {
            perf.profit_factor = gross_profit / gross_loss;
        }

        // Expectancy
        if (perf.total_trades > 0) {
            double win_prob = perf.win_rate / 100;
            perf.expectancy = win_prob * perf.avg_win - (1 - win_prob) * perf.avg_loss;
        }

        // Costs
        perf.total_commission = total_commission_;
        perf.total_slippage = total_slippage_;
        perf.total_costs = total_commission_ + total_slippage_;

        return perf;
    }

    //=========================================================================
    // Filtering
    //=========================================================================

    std::vector<TradeRecord> winning_trades() const {
        std::vector<TradeRecord> result;
        std::copy_if(trades_.begin(), trades_.end(), std::back_inserter(result),
                     [](const TradeRecord& t) { return t.is_winner(); });
        return result;
    }

    std::vector<TradeRecord> losing_trades() const {
        std::vector<TradeRecord> result;
        std::copy_if(trades_.begin(), trades_.end(), std::back_inserter(result),
                     [](const TradeRecord& t) { return t.is_loser(); });
        return result;
    }

    std::vector<TradeRecord> trades_for_instrument(InstrumentId inst) const {
        std::vector<TradeRecord> result;
        std::copy_if(trades_.begin(), trades_.end(), std::back_inserter(result),
                     [inst](const TradeRecord& t) { return t.instrument == inst; });
        return result;
    }

private:
    double initial_capital_ = 0;
    double final_capital_ = 0;
    double high_water_mark_ = 0;
    double max_drawdown_ = 0;
    double total_commission_ = 0;
    double total_slippage_ = 0;

    std::vector<EquityPoint> equity_curve_;
    std::vector<Fill> fills_;
    std::vector<TradeRecord> trades_;
};

//=============================================================================
// Result printing
//=============================================================================

inline void print_performance(const PerformanceSummary& perf, std::ostream& os = std::cout) {
    os << "=== Performance Summary ===" << std::endl;
    os << std::fixed << std::setprecision(2);

    os << "\nReturns:" << std::endl;
    os << "  Total Return:      " << perf.total_return_pct << "%" << std::endl;
    os << "  CAGR:              " << perf.cagr << "%" << std::endl;

    os << "\nRisk:" << std::endl;
    os << "  Volatility:        " << perf.volatility << "%" << std::endl;
    os << "  Max Drawdown:      " << perf.max_drawdown << "%" << std::endl;

    os << "\nRisk-Adjusted:" << std::endl;
    os << "  Sharpe Ratio:      " << perf.sharpe_ratio << std::endl;
    os << "  Sortino Ratio:     " << perf.sortino_ratio << std::endl;
    os << "  Calmar Ratio:      " << perf.calmar_ratio << std::endl;

    os << "\nTrades:" << std::endl;
    os << "  Total Trades:      " << perf.total_trades << std::endl;
    os << "  Win Rate:          " << perf.win_rate << "%" << std::endl;
    os << "  Profit Factor:     " << perf.profit_factor << std::endl;
    os << "  Avg Win:           $" << perf.avg_win << std::endl;
    os << "  Avg Loss:          $" << perf.avg_loss << std::endl;
    os << "  Expectancy:        $" << perf.expectancy << std::endl;

    os << "\nCosts:" << std::endl;
    os << "  Commission:        $" << perf.total_commission << std::endl;
    os << "  Slippage:          $" << perf.total_slippage << std::endl;
    os << "  Total Costs:       $" << perf.total_costs << std::endl;
}

} // namespace trading::backtest

#endif // TRADING_BACKTEST_RESULT_HPP
