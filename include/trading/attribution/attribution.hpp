#pragma once

/**
 * @file attribution.hpp
 * @brief Hierarchical P&L attribution analysis
 * 
 * Implements:
 * - Strategy-level attribution
 * - Instrument-level attribution
 * - Time-based attribution
 * - Factor attribution
 */

#ifndef TRADING_ATTRIBUTION_ATTRIBUTION_HPP
#define TRADING_ATTRIBUTION_ATTRIBUTION_HPP

#include "../types.hpp"
#include "pnl_calculator.hpp"
#include <unordered_map>
#include <map>
#include <vector>
#include <string>
#include <cmath>
#include <iomanip>
#include <sstream>

namespace trading::attribution {

//=============================================================================
// Attribution Categories
//=============================================================================

struct AttributionComponent {
    std::string name;
    double pnl = 0.0;
    double pnl_pct = 0.0;      // % of total P&L
    double contribution = 0.0; // Contribution to return
    int trade_count = 0;
    double win_rate = 0.0;
};

//=============================================================================
// Strategy Attribution
//=============================================================================

struct StrategyAttribution {
    std::string strategy_name;

    double total_pnl = 0.0;
    double realized_pnl = 0.0;
    double unrealized_pnl = 0.0;
    double commission = 0.0;
    double net_pnl = 0.0;

    double gross_profit = 0.0;
    double gross_loss = 0.0;
    double profit_factor = 0.0;

    int total_trades = 0;
    int winning_trades = 0;
    int losing_trades = 0;
    double win_rate = 0.0;

    double avg_win = 0.0;
    double avg_loss = 0.0;
    double expectancy = 0.0;

    double contribution_pct = 0.0; // % contribution to portfolio
};

//=============================================================================
// Instrument Attribution
//=============================================================================

struct InstrumentAttribution {
    InstrumentId instrument;
    std::string symbol;

    double total_pnl = 0.0;
    double realized_pnl = 0.0;
    double unrealized_pnl = 0.0;
    double commission = 0.0;

    Quantity total_volume = 0;
    double turnover = 0.0; // Total value traded
    int trade_count = 0;

    double avg_trade_pnl = 0.0;
    double pnl_per_share = 0.0;
    double contribution_pct = 0.0;

    double max_position = 0.0;
    double avg_position = 0.0;
};

//=============================================================================
// Time Attribution
//=============================================================================

struct TimeAttribution {
    int period_id = 0; // Hour, day, week, month index
    std::string period_label;

    double pnl = 0.0;
    double realized = 0.0;
    double unrealized = 0.0;
    int trade_count = 0;

    double contribution_pct = 0.0;
    double cumulative_pnl = 0.0;
};

//=============================================================================
// Factor Attribution
//=============================================================================

struct FactorAttribution {
    std::string factor_name;

    double exposure = 0.0;      // Factor exposure/beta
    double factor_return = 0.0; // Factor's return
    double contribution = 0.0;  // exposure * factor_return
    double contribution_pct = 0.0;

    double t_stat = 0.0;    // Statistical significance
    double r_squared = 0.0; // Explanatory power
};

//=============================================================================
// Attribution Report
//=============================================================================

struct AttributionReport {
    Timestamp start_time;
    Timestamp end_time;

    // Summary
    double total_pnl = 0.0;
    double total_return_pct = 0.0;
    double annualized_return = 0.0;

    // Breakdowns
    std::vector<StrategyAttribution> by_strategy;
    std::vector<InstrumentAttribution> by_instrument;
    std::vector<TimeAttribution> by_time;
    std::vector<FactorAttribution> by_factor;

    // Residual (unexplained)
    double residual_pnl = 0.0;
    double residual_pct = 0.0;
};

//=============================================================================
// Attribution Analyzer
//=============================================================================

class AttributionAnalyzer {
public:
    struct TradeWithMeta {
        PnLTrade trade;
        std::string strategy;
        std::string symbol;
        std::map<std::string, double> factors; // Factor exposures
    };

    void add_trade(const TradeWithMeta& trade) { trades_.push_back(trade); }

    void add_trade(const PnLTrade& trade, const std::string& strategy = "default",
                   const std::string& symbol = "") {
        TradeWithMeta meta;
        meta.trade = trade;
        meta.strategy = strategy;
        meta.symbol = symbol.empty() ? std::to_string(trade.instrument.value) : symbol;
        trades_.push_back(meta);
    }

    void set_factor_returns(const std::map<std::string, double>& returns) {
        factor_returns_ = returns;
    }

    //=========================================================================
    // Attribution Analysis
    //=========================================================================

    /**
     * @brief Generate full attribution report
     */
    AttributionReport generate_report(double initial_capital = 100000.0) const {
        AttributionReport report;

        if (trades_.empty()) return report;

        report.start_time = trades_.front().trade.timestamp;
        report.end_time = trades_.back().trade.timestamp;

        // Calculate total P&L
        for (const auto& t : trades_) {
            report.total_pnl += t.trade.realized_pnl - t.trade.commission - t.trade.fees;
        }

        report.total_return_pct = (report.total_pnl / initial_capital) * 100;

        // Generate breakdowns
        report.by_strategy = analyze_by_strategy(report.total_pnl);
        report.by_instrument = analyze_by_instrument(report.total_pnl);
        report.by_time = analyze_by_time(report.total_pnl);

        if (!factor_returns_.empty()) {
            report.by_factor = analyze_by_factor(report.total_pnl, initial_capital);

            // Calculate residual
            double explained = 0;
            for (const auto& f : report.by_factor)
                explained += f.contribution;
            report.residual_pnl = report.total_pnl - explained;
            report.residual_pct =
                report.total_pnl != 0 ? (report.residual_pnl / report.total_pnl) * 100 : 0;
        }

        return report;
    }

    /**
     * @brief Analyze P&L by strategy
     */
    std::vector<StrategyAttribution> analyze_by_strategy(double total_pnl) const {
        std::map<std::string, StrategyAttribution> by_strat;

        for (const auto& t : trades_) {
            auto& attr = by_strat[t.strategy];
            attr.strategy_name = t.strategy;

            double net = t.trade.realized_pnl - t.trade.commission - t.trade.fees;
            attr.total_pnl += t.trade.realized_pnl;
            attr.realized_pnl += t.trade.realized_pnl;
            attr.commission += t.trade.commission + t.trade.fees;
            attr.net_pnl += net;

            attr.total_trades++;
            if (t.trade.realized_pnl > 0) {
                attr.winning_trades++;
                attr.gross_profit += t.trade.realized_pnl;
            } else if (t.trade.realized_pnl < 0) {
                attr.losing_trades++;
                attr.gross_loss += std::abs(t.trade.realized_pnl);
            }
        }

        std::vector<StrategyAttribution> result;
        for (auto& [name, attr] : by_strat) {
            // Calculate derived metrics
            attr.win_rate =
                attr.total_trades > 0 ? (double)attr.winning_trades / attr.total_trades * 100 : 0;
            attr.profit_factor = attr.gross_loss > 0 ? attr.gross_profit / attr.gross_loss : 0;
            attr.avg_win = attr.winning_trades > 0 ? attr.gross_profit / attr.winning_trades : 0;
            attr.avg_loss = attr.losing_trades > 0 ? attr.gross_loss / attr.losing_trades : 0;
            attr.expectancy = attr.total_trades > 0 ? attr.net_pnl / attr.total_trades : 0;
            attr.contribution_pct = total_pnl != 0 ? (attr.net_pnl / total_pnl) * 100 : 0;

            result.push_back(attr);
        }

        // Sort by P&L contribution
        std::sort(result.begin(), result.end(),
                  [](const StrategyAttribution& a, const StrategyAttribution& b) {
                      return std::abs(a.net_pnl) > std::abs(b.net_pnl);
                  });

        return result;
    }

    /**
     * @brief Analyze P&L by instrument
     */
    std::vector<InstrumentAttribution> analyze_by_instrument(double total_pnl) const {
        std::map<uint64_t, InstrumentAttribution> by_inst;

        for (const auto& t : trades_) {
            auto& attr = by_inst[t.trade.instrument.value];
            attr.instrument = t.trade.instrument;
            attr.symbol = t.symbol;

            attr.total_pnl += t.trade.realized_pnl;
            attr.realized_pnl += t.trade.realized_pnl;
            attr.commission += t.trade.commission + t.trade.fees;
            attr.total_volume += static_cast<Quantity>(std::abs(t.trade.quantity));
            attr.turnover += t.trade.value;
            attr.trade_count++;
        }

        std::vector<InstrumentAttribution> result;
        for (auto& [id, attr] : by_inst) {
            attr.avg_trade_pnl = attr.trade_count > 0 ? attr.total_pnl / attr.trade_count : 0;
            attr.pnl_per_share = attr.total_volume > 0 ? attr.total_pnl / attr.total_volume : 0;
            attr.contribution_pct = total_pnl != 0 ? (attr.total_pnl / total_pnl) * 100 : 0;

            result.push_back(attr);
        }

        std::sort(result.begin(), result.end(),
                  [](const InstrumentAttribution& a, const InstrumentAttribution& b) {
                      return std::abs(a.total_pnl) > std::abs(b.total_pnl);
                  });

        return result;
    }

    /**
     * @brief Analyze P&L by time period (daily)
     */
    std::vector<TimeAttribution> analyze_by_time(double total_pnl) const {
        std::map<int, TimeAttribution> by_day;

        for (const auto& t : trades_) {
            // Convert timestamp to day index
            auto ts_sec =
                std::chrono::duration_cast<std::chrono::seconds>(t.trade.timestamp).count();
            int day_idx = ts_sec / (24 * 3600);

            auto& attr = by_day[day_idx];
            attr.period_id = day_idx;
            attr.pnl += t.trade.realized_pnl - t.trade.commission - t.trade.fees;
            attr.realized += t.trade.realized_pnl;
            attr.trade_count++;
        }

        std::vector<TimeAttribution> result;
        double cumulative = 0;

        for (auto& [day, attr] : by_day) {
            cumulative += attr.pnl;
            attr.cumulative_pnl = cumulative;
            attr.contribution_pct = total_pnl != 0 ? (attr.pnl / total_pnl) * 100 : 0;
            attr.period_label = "Day " + std::to_string(day);
            result.push_back(attr);
        }

        return result;
    }

    /**
     * @brief Analyze P&L by factor exposures
     */
    std::vector<FactorAttribution> analyze_by_factor(double total_pnl, double capital) const {
        std::vector<FactorAttribution> result;

        for (const auto& [factor_name, factor_return] : factor_returns_) {
            FactorAttribution attr;
            attr.factor_name = factor_name;
            attr.factor_return = factor_return;

            // Calculate average factor exposure across trades
            double total_exposure = 0;
            int count = 0;
            for (const auto& t : trades_) {
                auto it = t.factors.find(factor_name);
                if (it != t.factors.end()) {
                    total_exposure += it->second;
                    count++;
                }
            }

            attr.exposure = count > 0 ? total_exposure / count : 0;
            attr.contribution = attr.exposure * factor_return * capital;
            attr.contribution_pct = total_pnl != 0 ? (attr.contribution / total_pnl) * 100 : 0;

            result.push_back(attr);
        }

        return result;
    }

    void clear() {
        trades_.clear();
        factor_returns_.clear();
    }

private:
    std::vector<TradeWithMeta> trades_;
    std::map<std::string, double> factor_returns_;
};

//=============================================================================
// Attribution Formatter
//=============================================================================

class AttributionFormatter {
public:
    static std::string format_report(const AttributionReport& report) {
        std::ostringstream ss;
        ss << std::fixed << std::setprecision(2);

        ss << "═══════════════════════════════════════════════════════════════\n";
        ss << "                    P&L ATTRIBUTION REPORT\n";
        ss << "═══════════════════════════════════════════════════════════════\n\n";

        ss << "SUMMARY\n";
        ss << "───────────────────────────────────────────────────────────────\n";
        ss << "  Total P&L:        $" << report.total_pnl << "\n";
        ss << "  Total Return:     " << report.total_return_pct << "%\n\n";

        if (!report.by_strategy.empty()) {
            ss << "BY STRATEGY\n";
            ss << "───────────────────────────────────────────────────────────────\n";
            ss << std::setw(15) << "Strategy" << std::setw(12) << "Net P&L" << std::setw(10)
               << "Trades" << std::setw(10) << "Win%" << std::setw(12) << "Contrib%\n";

            for (const auto& s : report.by_strategy) {
                ss << std::setw(15) << s.strategy_name << std::setw(12) << s.net_pnl
                   << std::setw(10) << s.total_trades << std::setw(10) << s.win_rate
                   << std::setw(12) << s.contribution_pct << "\n";
            }
            ss << "\n";
        }

        if (!report.by_instrument.empty()) {
            ss << "BY INSTRUMENT (Top 10)\n";
            ss << "───────────────────────────────────────────────────────────────\n";
            ss << std::setw(12) << "Symbol" << std::setw(12) << "P&L" << std::setw(10) << "Trades"
               << std::setw(12) << "Volume" << std::setw(12) << "Contrib%\n";

            int count = 0;
            for (const auto& i : report.by_instrument) {
                if (++count > 10) break;
                ss << std::setw(12) << i.symbol << std::setw(12) << i.total_pnl << std::setw(10)
                   << i.trade_count << std::setw(12) << i.total_volume << std::setw(12)
                   << i.contribution_pct << "\n";
            }
            ss << "\n";
        }

        if (!report.by_factor.empty()) {
            ss << "BY FACTOR\n";
            ss << "───────────────────────────────────────────────────────────────\n";
            ss << std::setw(15) << "Factor" << std::setw(12) << "Exposure" << std::setw(12)
               << "Return" << std::setw(12) << "Contrib" << std::setw(10) << "Pct%\n";

            for (const auto& f : report.by_factor) {
                ss << std::setw(15) << f.factor_name << std::setw(12) << f.exposure << std::setw(12)
                   << f.factor_return * 100 << "%" << std::setw(12) << f.contribution
                   << std::setw(10) << f.contribution_pct << "\n";
            }
            ss << "\n  Residual: $" << report.residual_pnl << " (" << report.residual_pct << "%)\n";
        }

        return ss.str();
    }
};

} // namespace trading::attribution

#endif // TRADING_ATTRIBUTION_ATTRIBUTION_HPP
