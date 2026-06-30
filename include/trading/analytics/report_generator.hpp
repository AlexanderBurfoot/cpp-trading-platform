#pragma once

/**
 * @file report_generator.hpp
 * @brief Report generation for backtest results
 */

#ifndef TRADING_ANALYTICS_REPORT_GENERATOR_HPP
#define TRADING_ANALYTICS_REPORT_GENERATOR_HPP

#include "../types.hpp"
#include "../backtest/backtest_result.hpp"
#include "returns.hpp"
#include "risk_metrics.hpp"
#include "trade_analysis.hpp"
#include <string>
#include <sstream>
#include <iomanip>
#include <fstream>
#include <map>

namespace trading::analytics {

using namespace trading::backtest;

//=============================================================================
// Report Format
//=============================================================================

enum class ReportFormat {
    TEXT,
    CSV,
    HTML,
    JSON,
};

//=============================================================================
// Report Sections
//=============================================================================

enum class ReportSection : uint32_t {
    NONE = 0,
    SUMMARY = 1 << 0,
    RETURNS = 1 << 1,
    RISK = 1 << 2,
    DRAWDOWN = 1 << 3,
    TRADES = 1 << 4,
    MONTHLY = 1 << 5,
    POSITIONS = 1 << 6,
    ALL = 0xFFFFFFFF,
};

inline ReportSection operator|(ReportSection a, ReportSection b) {
    return static_cast<ReportSection>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}

inline bool has_section(ReportSection flags, ReportSection section) {
    return (static_cast<uint32_t>(flags) & static_cast<uint32_t>(section)) != 0;
}

//=============================================================================
// Text Report Generator
//=============================================================================

class TextReportGenerator {
public:
    explicit TextReportGenerator(int width = 60) : width_(width) {}

    std::string generate(const BacktestResult& result,
                         ReportSection sections = ReportSection::ALL) {
        std::ostringstream os;
        os << std::fixed << std::setprecision(2);

        // Calculate metrics
        auto equity = extract_equity(result);
        auto metrics = RiskMetricsSummary::calculate(equity);
        auto trade_stats = TradeStatistics::calculate(result.trades());

        if (has_section(sections, ReportSection::SUMMARY)) {
            generate_summary(os, result, metrics);
        }

        if (has_section(sections, ReportSection::RETURNS)) {
            generate_returns(os, metrics);
        }

        if (has_section(sections, ReportSection::RISK)) {
            generate_risk(os, metrics);
        }

        if (has_section(sections, ReportSection::DRAWDOWN)) {
            generate_drawdown(os, equity);
        }

        if (has_section(sections, ReportSection::TRADES)) {
            generate_trades(os, trade_stats);
        }

        if (has_section(sections, ReportSection::MONTHLY)) {
            generate_monthly(os, result);
        }

        return os.str();
    }

private:
    void generate_summary(std::ostringstream& os, const BacktestResult& result,
                          const RiskMetricsSummary& metrics) {
        os << header("PERFORMANCE SUMMARY");

        os << row("Initial Capital", format_currency(result.initial_capital()));
        os << row("Final Capital", format_currency(result.final_capital()));
        os << row("Net Profit", format_currency(result.total_return()));
        os << row("Total Return", format_pct(result.total_return_pct()));
        os << row("CAGR", format_pct(metrics.cagr * 100));
        os << separator();
        os << row("Sharpe Ratio", format_decimal(metrics.sharpe_ratio));
        os << row("Sortino Ratio", format_decimal(metrics.sortino_ratio));
        os << row("Calmar Ratio", format_decimal(metrics.calmar_ratio));
        os << separator();
        os << row("Max Drawdown", format_pct(metrics.max_drawdown * 100));
        os << row("Volatility (Ann.)", format_pct(metrics.annualized_volatility * 100));
        os << "\n";
    }

    void generate_returns(std::ostringstream& os, const RiskMetricsSummary& metrics) {
        os << header("RETURN ANALYSIS");

        os << row("Total Return", format_pct(metrics.total_return * 100));
        os << row("Annualized Return", format_pct(metrics.annualized_return * 100));
        os << row("CAGR", format_pct(metrics.cagr * 100));
        os << separator();
        os << row("Daily Volatility", format_pct(metrics.volatility * 100));
        os << row("Annualized Vol.", format_pct(metrics.annualized_volatility * 100));
        os << row("Downside Vol.", format_pct(metrics.downside_volatility * 100));
        os << separator();
        os << row("Skewness", format_decimal(metrics.skewness));
        os << row("Kurtosis", format_decimal(metrics.kurtosis));
        os << "\n";
    }

    void generate_risk(std::ostringstream& os, const RiskMetricsSummary& metrics) {
        os << header("RISK METRICS");

        os << row("VaR (95%)", format_pct(metrics.var_95 * 100));
        os << row("VaR (99%)", format_pct(metrics.var_99 * 100));
        os << row("CVaR (95%)", format_pct(metrics.cvar_95 * 100));
        os << separator();
        os << row("Max Drawdown", format_pct(metrics.max_drawdown * 100));
        os << row("Avg Drawdown", format_pct(metrics.avg_drawdown * 100));
        os << row("Ulcer Index", format_decimal(metrics.ulcer_index));
        os << separator();
        os << row("Beta", format_decimal(metrics.beta));
        os << row("Alpha", format_pct(metrics.alpha * 100));
        os << row("R-Squared", format_pct(metrics.r_squared * 100));
        os << "\n";
    }

    void generate_drawdown(std::ostringstream& os, const std::vector<double>& equity) {
        os << header("DRAWDOWN ANALYSIS");

        auto dd_info = analyze_drawdowns(equity);

        os << row("Max Drawdown", format_pct(dd_info.max_drawdown * 100));
        os << row("Max DD Duration",
                  std::to_string(static_cast<int>(dd_info.max_drawdown_duration)) + " bars");
        os << row("Avg Drawdown", format_pct(dd_info.avg_drawdown * 100));
        os << row("Avg DD Duration", format_decimal(dd_info.avg_drawdown_duration) + " bars");
        os << row("Drawdown Count", std::to_string(dd_info.drawdown_count));
        os << "\n";
    }

    void generate_trades(std::ostringstream& os, const TradeStatistics& stats) {
        os << header("TRADE STATISTICS");

        os << row("Total Trades", std::to_string(stats.total_trades));
        os << row("Winning Trades", std::to_string(stats.winning_trades));
        os << row("Losing Trades", std::to_string(stats.losing_trades));
        os << row("Win Rate", format_pct(stats.win_rate * 100));
        os << separator();
        os << row("Gross Profit", format_currency(stats.gross_profit));
        os << row("Gross Loss", format_currency(stats.gross_loss));
        os << row("Net Profit", format_currency(stats.net_profit));
        os << row("Profit Factor", format_decimal(stats.profit_factor));
        os << separator();
        os << row("Avg Trade", format_currency(stats.avg_trade_pnl));
        os << row("Avg Winner", format_currency(stats.avg_winning_trade));
        os << row("Avg Loser", format_currency(stats.avg_losing_trade));
        os << row("Payoff Ratio", format_decimal(stats.payoff_ratio));
        os << separator();
        os << row("Largest Win", format_currency(stats.largest_win));
        os << row("Largest Loss", format_currency(stats.largest_loss));
        os << row("Expectancy", format_currency(stats.expectancy));
        os << separator();
        os << row("Max Consec. Wins", std::to_string(static_cast<int>(stats.max_consecutive_wins)));
        os << row("Max Consec. Losses",
                  std::to_string(static_cast<int>(stats.max_consecutive_losses)));
        os << "\n";
    }

    void generate_monthly(std::ostringstream& os, const BacktestResult& result) {
        os << header("MONTHLY RETURNS");

        // Group equity by month
        std::map<std::pair<int, int>, std::pair<double, double>>
            monthly; // (year, month) -> (start, end)

        for (const auto& pt : result.equity_curve()) {
            auto time_point = std::chrono::system_clock::time_point(
                std::chrono::duration_cast<std::chrono::system_clock::duration>(pt.timestamp));
            std::time_t t = std::chrono::system_clock::to_time_t(time_point);
            std::tm* tm = std::gmtime(&t);

            if (tm) {
                auto key = std::make_pair(tm->tm_year + 1900, tm->tm_mon + 1);
                if (monthly.find(key) == monthly.end()) {
                    monthly[key] = {pt.equity, pt.equity};
                } else {
                    monthly[key].second = pt.equity;
                }
            }
        }

        // Print monthly returns
        int current_year = 0;
        for (const auto& [ym, values] : monthly) {
            if (ym.first != current_year) {
                if (current_year != 0) os << "\n";
                os << "  " << ym.first << ":\n";
                current_year = ym.first;
            }

            double ret = (values.second / values.first - 1.0) * 100;
            os << "    " << std::setw(2) << ym.second << ": " << std::setw(8) << format_pct(ret)
               << "\n";
        }
        os << "\n";
    }

    // Formatting helpers
    std::string header(const std::string& title) {
        std::ostringstream os;
        os << std::string(width_, '=') << "\n";
        int pad = (width_ - title.length()) / 2;
        os << std::string(pad, ' ') << title << "\n";
        os << std::string(width_, '=') << "\n";
        return os.str();
    }

    std::string separator() { return std::string(width_, '-') + "\n"; }

    std::string row(const std::string& label, const std::string& value) {
        std::ostringstream os;
        int dots = width_ - label.length() - value.length() - 4;
        os << "  " << label << " " << std::string(std::max(1, dots), '.') << " " << value << "\n";
        return os.str();
    }

    std::string format_currency(double value) {
        std::ostringstream os;
        os << "$" << std::fixed << std::setprecision(2) << value;
        return os.str();
    }

    std::string format_pct(double value) {
        std::ostringstream os;
        os << std::fixed << std::setprecision(2) << value << "%";
        return os.str();
    }

    std::string format_decimal(double value) {
        std::ostringstream os;
        os << std::fixed << std::setprecision(3) << value;
        return os.str();
    }

    std::vector<double> extract_equity(const BacktestResult& result) {
        std::vector<double> equity;
        for (const auto& pt : result.equity_curve()) {
            equity.push_back(pt.equity);
        }
        return equity;
    }

private:
    int width_;
};

//=============================================================================
// CSV Report Generator
//=============================================================================

class CSVReportGenerator {
public:
    std::string generate_equity_curve(const BacktestResult& result) {
        std::ostringstream os;
        os << "timestamp,equity,cash,positions_value,drawdown\n";

        for (const auto& pt : result.equity_curve()) {
            os << pt.timestamp.count() << "," << pt.equity << "," << pt.cash << ","
               << pt.positions_value << "," << pt.drawdown << "\n";
        }
        return os.str();
    }

    std::string generate_trades(const BacktestResult& result) {
        std::ostringstream os;
        os << "trade_id,instrument,entry_time,entry_price,exit_time,exit_price,"
           << "quantity,pnl,pnl_pct,holding_bars\n";

        for (const auto& trade : result.trades()) {
            os << trade.trade_id << "," << trade.instrument.value << "," << trade.entry_time.count()
               << "," << trade.entry_price << "," << trade.exit_time.count() << ","
               << trade.exit_price << "," << trade.quantity << "," << trade.pnl << ","
               << trade.pnl_pct << "," << trade.holding_bars << "\n";
        }
        return os.str();
    }

    std::string generate_returns(const BacktestResult& result) {
        std::ostringstream os;
        os << "timestamp,return\n";

        auto equity = extract_equity(result);
        auto returns = simple_returns(equity);

        for (size_t i = 0; i < returns.size(); ++i) {
            os << result.equity_curve()[i + 1].timestamp.count() << "," << returns[i] << "\n";
        }
        return os.str();
    }

private:
    std::vector<double> extract_equity(const BacktestResult& result) {
        std::vector<double> equity;
        for (const auto& pt : result.equity_curve()) {
            equity.push_back(pt.equity);
        }
        return equity;
    }
};

//=============================================================================
// HTML Report Generator
//=============================================================================

class HTMLReportGenerator {
public:
    std::string generate(const BacktestResult& result,
                         const std::string& title = "Backtest Report") {
        std::ostringstream os;

        auto equity = extract_equity(result);
        auto metrics = RiskMetricsSummary::calculate(equity);
        auto trade_stats = TradeStatistics::calculate(result.trades());

        os << "<!DOCTYPE html>\n<html>\n<head>\n";
        os << "<title>" << title << "</title>\n";
        os << "<style>\n" << css() << "</style>\n";
        os << "</head>\n<body>\n";

        os << "<h1>" << title << "</h1>\n";

        // Summary cards
        os << "<div class='cards'>\n";
        os << card("Total Return", format_pct(result.total_return_pct()),
                   result.total_return() >= 0 ? "positive" : "negative");
        os << card("Sharpe Ratio", format_decimal(metrics.sharpe_ratio),
                   metrics.sharpe_ratio >= 1 ? "positive" : "neutral");
        os << card("Max Drawdown", format_pct(metrics.max_drawdown * 100), "negative");
        os << card("Win Rate", format_pct(trade_stats.win_rate * 100),
                   trade_stats.win_rate >= 0.5 ? "positive" : "negative");
        os << "</div>\n";

        // Performance table
        os << "<h2>Performance Metrics</h2>\n";
        os << "<table>\n";
        os << table_row("Initial Capital", format_currency(result.initial_capital()));
        os << table_row("Final Capital", format_currency(result.final_capital()));
        os << table_row("Net Profit", format_currency(result.total_return()));
        os << table_row("CAGR", format_pct(metrics.cagr * 100));
        os << table_row("Volatility", format_pct(metrics.annualized_volatility * 100));
        os << table_row("Sortino Ratio", format_decimal(metrics.sortino_ratio));
        os << table_row("Calmar Ratio", format_decimal(metrics.calmar_ratio));
        os << "</table>\n";

        // Trade statistics table
        os << "<h2>Trade Statistics</h2>\n";
        os << "<table>\n";
        os << table_row("Total Trades", std::to_string(trade_stats.total_trades));
        os << table_row("Win Rate", format_pct(trade_stats.win_rate * 100));
        os << table_row("Profit Factor", format_decimal(trade_stats.profit_factor));
        os << table_row("Avg Trade", format_currency(trade_stats.avg_trade_pnl));
        os << table_row("Expectancy", format_currency(trade_stats.expectancy));
        os << table_row("Largest Win", format_currency(trade_stats.largest_win));
        os << table_row("Largest Loss", format_currency(trade_stats.largest_loss));
        os << "</table>\n";

        os << "</body>\n</html>\n";
        return os.str();
    }

private:
    std::string css() {
        return R"(
body { font-family: Arial, sans-serif; margin: 20px; background: #f5f5f5; }
h1 { color: #333; }
h2 { color: #555; margin-top: 30px; }
.cards { display: flex; gap: 20px; margin: 20px 0; }
.card { background: white; padding: 20px; border-radius: 8px; box-shadow: 0 2px 4px rgba(0,0,0,0.1); min-width: 150px; }
.card h3 { margin: 0; color: #666; font-size: 14px; }
.card .value { font-size: 24px; font-weight: bold; margin-top: 10px; }
.card.positive .value { color: #28a745; }
.card.negative .value { color: #dc3545; }
.card.neutral .value { color: #6c757d; }
table { background: white; border-collapse: collapse; width: 100%; max-width: 600px; box-shadow: 0 2px 4px rgba(0,0,0,0.1); }
td { padding: 12px 15px; border-bottom: 1px solid #eee; }
td:first-child { color: #666; }
td:last-child { text-align: right; font-weight: bold; }
)";
    }

    std::string card(const std::string& title, const std::string& value,
                     const std::string& style = "neutral") {
        std::ostringstream os;
        os << "<div class='card " << style << "'>\n";
        os << "<h3>" << title << "</h3>\n";
        os << "<div class='value'>" << value << "</div>\n";
        os << "</div>\n";
        return os.str();
    }

    std::string table_row(const std::string& label, const std::string& value) {
        return "<tr><td>" + label + "</td><td>" + value + "</td></tr>\n";
    }

    std::string format_currency(double value) {
        std::ostringstream os;
        os << "$" << std::fixed << std::setprecision(2) << value;
        return os.str();
    }

    std::string format_pct(double value) {
        std::ostringstream os;
        os << std::fixed << std::setprecision(2) << value << "%";
        return os.str();
    }

    std::string format_decimal(double value) {
        std::ostringstream os;
        os << std::fixed << std::setprecision(3) << value;
        return os.str();
    }

    std::vector<double> extract_equity(const BacktestResult& result) {
        std::vector<double> equity;
        for (const auto& pt : result.equity_curve()) {
            equity.push_back(pt.equity);
        }
        return equity;
    }
};

//=============================================================================
// Report Writer
//=============================================================================

class ReportWriter {
public:
    static bool write_text_report(const BacktestResult& result, const std::string& filename) {
        TextReportGenerator gen;
        std::ofstream file(filename);
        if (!file) return false;
        file << gen.generate(result);
        return true;
    }

    static bool write_html_report(const BacktestResult& result, const std::string& filename,
                                  const std::string& title = "Backtest Report") {
        HTMLReportGenerator gen;
        std::ofstream file(filename);
        if (!file) return false;
        file << gen.generate(result, title);
        return true;
    }

    static bool write_equity_csv(const BacktestResult& result, const std::string& filename) {
        CSVReportGenerator gen;
        std::ofstream file(filename);
        if (!file) return false;
        file << gen.generate_equity_curve(result);
        return true;
    }

    static bool write_trades_csv(const BacktestResult& result, const std::string& filename) {
        CSVReportGenerator gen;
        std::ofstream file(filename);
        if (!file) return false;
        file << gen.generate_trades(result);
        return true;
    }
};

} // namespace trading::analytics

#endif // TRADING_ANALYTICS_REPORT_GENERATOR_HPP
