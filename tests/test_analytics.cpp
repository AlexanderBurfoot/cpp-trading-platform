/**
 * @file test_analytics.cpp
 * @brief Unit tests for analytics module
 */

#include <trading/analytics/returns.hpp>
#include <trading/analytics/risk_metrics.hpp>
#include <trading/analytics/trade_analysis.hpp>
#include <trading/analytics/report_generator.hpp>

#include <iostream>
#include <cassert>
#include <cmath>
#include <iomanip>

using namespace trading;
using namespace trading::analytics;
using namespace trading::backtest;

// Helper to check approximate equality
bool approx_equal(double a, double b, double tolerance = 0.001) {
    return std::abs(a - b) < tolerance;
}

void test_simple_returns() {
    std::cout << "Testing simple returns..." << std::endl;

    std::vector<double> prices = {100, 110, 105, 115, 120};
    auto returns = simple_returns(prices);

    assert(returns.size() == 4);
    assert(approx_equal(returns[0], 0.10));          // 100 -> 110 = 10%
    assert(approx_equal(returns[1], -0.0455, 0.01)); // 110 -> 105
    assert(approx_equal(returns[2], 0.0952, 0.01));  // 105 -> 115
    assert(approx_equal(returns[3], 0.0435, 0.01));  // 115 -> 120

    std::cout << "  Simple returns passed!" << std::endl;
}

void test_log_returns() {
    std::cout << "Testing log returns..." << std::endl;

    std::vector<double> prices = {100, 110, 105, 115};
    auto returns = log_returns(prices);

    assert(returns.size() == 3);
    assert(approx_equal(returns[0], std::log(1.10)));

    std::cout << "  Log returns passed!" << std::endl;
}

void test_cumulative_returns() {
    std::cout << "Testing cumulative returns..." << std::endl;

    std::vector<double> returns = {0.10, -0.05, 0.08};
    auto cum = cumulative_returns(returns);

    assert(cum.size() == 3);
    assert(approx_equal(cum[0], 0.10));
    assert(approx_equal(cum[1], 1.10 * 0.95 - 1));
    assert(approx_equal(cum[2], 1.10 * 0.95 * 1.08 - 1));

    std::cout << "  Cumulative returns passed!" << std::endl;
}

void test_basic_statistics() {
    std::cout << "Testing basic statistics..." << std::endl;

    std::vector<double> data = {1, 2, 3, 4, 5};

    assert(approx_equal(mean(data), 3.0));
    assert(approx_equal(variance(data), 2.5));
    assert(approx_equal(std_dev(data), std::sqrt(2.5)));
    assert(approx_equal(median(data), 3.0));

    // Percentiles
    assert(approx_equal(percentile(data, 0), 1.0));
    assert(approx_equal(percentile(data, 50), 3.0));
    assert(approx_equal(percentile(data, 100), 5.0));

    std::cout << "  Basic statistics passed!" << std::endl;
}

void test_downside_statistics() {
    std::cout << "Testing downside statistics..." << std::endl;

    std::vector<double> returns = {0.05, -0.03, 0.02, -0.04, 0.01, -0.02};

    auto down = downside_returns(returns, 0);
    assert(down.size() == 3); // Three negative returns

    auto up = upside_returns(returns, 0);
    assert(up.size() == 3); // Three positive returns

    double down_dev = downside_deviation(returns, 0);
    assert(down_dev > 0);

    std::cout << "  Downside deviation: " << down_dev << std::endl;
    std::cout << "  Downside statistics passed!" << std::endl;
}

void test_return_distribution() {
    std::cout << "Testing return distribution..." << std::endl;

    std::vector<double> returns = {0.01, -0.02, 0.03, -0.01, 0.02, -0.03, 0.01, 0.02, -0.01, 0.01};

    auto dist = ReturnDistribution::calculate(returns);

    assert(dist.positive_count == 6);
    assert(dist.negative_count == 4);
    assert(dist.min < 0);
    assert(dist.max > 0);

    std::cout << "  Mean: " << dist.mean << std::endl;
    std::cout << "  Std Dev: " << dist.std_dev << std::endl;
    std::cout << "  Skewness: " << dist.skewness << std::endl;
    std::cout << "  Return distribution passed!" << std::endl;
}

void test_drawdown_analysis() {
    std::cout << "Testing drawdown analysis..." << std::endl;

    // Equity curve with a 20% drawdown
    std::vector<double> equity = {100, 110, 120, 115, 100, 95, 100, 110, 115};

    auto dd_series = drawdown_series(equity);
    assert(dd_series.size() == equity.size());

    auto dd_info = analyze_drawdowns(equity);

    assert(dd_info.max_drawdown > 0);
    assert(dd_info.drawdown_count >= 1);

    std::cout << "  Max drawdown: " << dd_info.max_drawdown * 100 << "%" << std::endl;
    std::cout << "  Drawdown count: " << dd_info.drawdown_count << std::endl;
    std::cout << "  Drawdown analysis passed!" << std::endl;
}

void test_var_calculations() {
    std::cout << "Testing VaR calculations..." << std::endl;

    // Generate some returns
    std::vector<double> returns;
    for (int i = 0; i < 252; ++i) {
        returns.push_back(0.001 + std::sin(i * 0.1) * 0.02);
    }

    double hist_var = historical_var(returns, 0.95);
    double param_var = parametric_var(returns, 0.95);
    double cvar = conditional_var(returns, 0.95);

    assert(hist_var > 0);
    assert(cvar >= hist_var); // CVaR should be >= VaR

    std::cout << "  Historical VaR (95%): " << hist_var * 100 << "%" << std::endl;
    std::cout << "  Parametric VaR (95%): " << param_var * 100 << "%" << std::endl;
    std::cout << "  CVaR (95%): " << cvar * 100 << "%" << std::endl;
    std::cout << "  VaR calculations passed!" << std::endl;
}

void test_performance_ratios() {
    std::cout << "Testing performance ratios..." << std::endl;

    // Generate returns with positive drift
    std::vector<double> returns;
    for (int i = 0; i < 252; ++i) {
        returns.push_back(0.0004 + std::sin(i * 0.1) * 0.01); // ~10% annual return
    }

    double sharpe = sharpe_ratio(returns, 0.02); // 2% risk-free
    double sortino = sortino_ratio(returns, 0.02);
    double omega = omega_ratio(returns, 0);

    std::cout << "  Sharpe Ratio: " << sharpe << std::endl;
    std::cout << "  Sortino Ratio: " << sortino << std::endl;
    std::cout << "  Omega Ratio: " << omega << std::endl;

    assert(!std::isnan(sharpe));
    assert(!std::isnan(sortino));
    assert(omega > 0);

    std::cout << "  Performance ratios passed!" << std::endl;
}

void test_beta_alpha() {
    std::cout << "Testing beta and alpha..." << std::endl;

    // Portfolio returns (slightly better than market)
    std::vector<double> portfolio = {0.01, -0.02, 0.03, -0.01, 0.02};
    // Market returns
    std::vector<double> market = {0.008, -0.018, 0.025, -0.008, 0.018};

    double b = beta(portfolio, market);
    double corr = correlation(portfolio, market);
    double r2 = r_squared(portfolio, market);

    std::cout << "  Beta: " << b << std::endl;
    std::cout << "  Correlation: " << corr << std::endl;
    std::cout << "  R-squared: " << r2 << std::endl;

    assert(!std::isnan(b));
    assert(corr >= -1 && corr <= 1);
    assert(r2 >= 0 && r2 <= 1);

    std::cout << "  Beta and alpha passed!" << std::endl;
}

void test_risk_metrics_summary() {
    std::cout << "Testing RiskMetricsSummary..." << std::endl;

    // Generate equity curve
    std::vector<double> equity;
    double eq = 100000;
    for (int i = 0; i < 252; ++i) {
        eq *= (1 + 0.0004 + std::sin(i * 0.1) * 0.01);
        equity.push_back(eq);
    }

    auto summary = RiskMetricsSummary::calculate(equity);

    std::cout << "  Total Return: " << summary.total_return * 100 << "%" << std::endl;
    std::cout << "  CAGR: " << summary.cagr * 100 << "%" << std::endl;
    std::cout << "  Volatility: " << summary.annualized_volatility * 100 << "%" << std::endl;
    std::cout << "  Max Drawdown: " << summary.max_drawdown * 100 << "%" << std::endl;
    std::cout << "  Sharpe: " << summary.sharpe_ratio << std::endl;

    assert(summary.total_return != 0);
    assert(!std::isnan(summary.sharpe_ratio));

    std::cout << "  RiskMetricsSummary passed!" << std::endl;
}

void test_trade_statistics() {
    std::cout << "Testing TradeStatistics..." << std::endl;

    std::vector<TradeRecord> trades;

    // Create some test trades
    for (int i = 0; i < 100; ++i) {
        TradeRecord trade;
        trade.trade_id = "T" + std::to_string(i);
        trade.pnl = (i % 3 == 0) ? -100 : 150; // 2/3 winners
        trade.quantity = 100;
        trade.holding_bars = 5;
        trade.is_closed = true;
        trades.push_back(trade);
    }

    auto stats = TradeStatistics::calculate(trades);

    assert(stats.total_trades == 100);
    assert(stats.win_rate > 0.6); // Should be ~67%
    assert(stats.profit_factor > 1);

    std::cout << "  Total trades: " << stats.total_trades << std::endl;
    std::cout << "  Win rate: " << stats.win_rate * 100 << "%" << std::endl;
    std::cout << "  Profit factor: " << stats.profit_factor << std::endl;
    std::cout << "  Expectancy: $" << stats.expectancy << std::endl;
    std::cout << "  TradeStatistics passed!" << std::endl;
}

void test_streak_analysis() {
    std::cout << "Testing StreakAnalysis..." << std::endl;

    std::vector<TradeRecord> trades;
    double pnls[] = {100, 100, 100, -50, -50, 100, -50, 100, 100, 100, 100};

    for (double pnl : pnls) {
        TradeRecord trade;
        trade.pnl = pnl;
        trades.push_back(trade);
    }

    auto streaks = StreakAnalysis::calculate(trades);

    assert(streaks.max_win_streak == 4); // Last 4 wins
    assert(streaks.max_loss_streak == 2);

    std::cout << "  Max win streak: " << streaks.max_win_streak << std::endl;
    std::cout << "  Max loss streak: " << streaks.max_loss_streak << std::endl;
    std::cout << "  StreakAnalysis passed!" << std::endl;
}

void test_text_report_generator() {
    std::cout << "Testing TextReportGenerator..." << std::endl;

    // Create a mock backtest result
    BacktestResult result(100000);

    for (int i = 0; i <= 100; ++i) {
        EquityPoint pt;
        pt.timestamp = Timestamp{std::chrono::seconds(i * 86400)};
        pt.equity = 100000 + i * 100;
        pt.cash = pt.equity;
        result.record_equity(pt);
    }

    for (int i = 0; i < 20; ++i) {
        TradeRecord trade;
        trade.trade_id = "T" + std::to_string(i);
        trade.pnl = i % 3 == 0 ? -200 : 300;
        trade.is_closed = true;
        result.record_trade(trade);
    }

    TextReportGenerator gen;
    std::string report = gen.generate(result, ReportSection::SUMMARY | ReportSection::TRADES);

    assert(!report.empty());
    assert(report.find("PERFORMANCE SUMMARY") != std::string::npos);
    assert(report.find("TRADE STATISTICS") != std::string::npos);

    std::cout << "\n--- Sample Report ---\n" << report.substr(0, 1500) << "...\n";
    std::cout << "  TextReportGenerator passed!" << std::endl;
}

void test_csv_report_generator() {
    std::cout << "Testing CSVReportGenerator..." << std::endl;

    BacktestResult result(100000);

    for (int i = 0; i <= 10; ++i) {
        EquityPoint pt;
        pt.timestamp = Timestamp{std::chrono::seconds(i * 86400)};
        pt.equity = 100000 + i * 100;
        pt.cash = pt.equity - 1000;
        pt.positions_value = 1000;
        pt.drawdown = 0.01;
        result.record_equity(pt);
    }

    CSVReportGenerator gen;
    std::string csv = gen.generate_equity_curve(result);

    assert(!csv.empty());
    assert(csv.find("timestamp,equity,cash") != std::string::npos);

    std::cout << "  CSV output lines: " << std::count(csv.begin(), csv.end(), '\n') << std::endl;
    std::cout << "  CSVReportGenerator passed!" << std::endl;
}

void test_html_report_generator() {
    std::cout << "Testing HTMLReportGenerator..." << std::endl;

    BacktestResult result(100000);

    for (int i = 0; i <= 100; ++i) {
        EquityPoint pt;
        pt.timestamp = Timestamp{std::chrono::seconds(i * 86400)};
        pt.equity = 100000 + i * 100;
        result.record_equity(pt);
    }

    for (int i = 0; i < 10; ++i) {
        TradeRecord trade;
        trade.pnl = i % 2 == 0 ? 100 : -50;
        trade.is_closed = true;
        result.record_trade(trade);
    }

    HTMLReportGenerator gen;
    std::string html = gen.generate(result, "Test Backtest");

    assert(!html.empty());
    assert(html.find("<!DOCTYPE html>") != std::string::npos);
    assert(html.find("Test Backtest") != std::string::npos);
    assert(html.find("Total Return") != std::string::npos);

    std::cout << "  HTML output size: " << html.size() << " bytes" << std::endl;
    std::cout << "  HTMLReportGenerator passed!" << std::endl;
}

void test_annualization() {
    std::cout << "Testing annualization functions..." << std::endl;

    // Test CAGR
    double start = 100000;
    double end = 150000;
    double years = 3;
    double annual = cagr(start, end, years);

    // Verify: 100000 * (1 + cagr)^3 = 150000
    double reconstructed = start * std::pow(1 + annual, years);
    assert(approx_equal(reconstructed, end, 1));

    // Test volatility annualization
    double daily_vol = 0.01; // 1% daily
    double annual_vol = annualize_volatility(daily_vol, 252);
    assert(approx_equal(annual_vol, daily_vol * std::sqrt(252), 0.01));

    std::cout << "  CAGR: " << annual * 100 << "%" << std::endl;
    std::cout << "  Annualized vol: " << annual_vol * 100 << "%" << std::endl;
    std::cout << "  Annualization passed!" << std::endl;
}

int main() {
    std::cout << "=== Analytics Module Tests ===" << std::endl << std::endl;

    // Returns tests
    test_simple_returns();
    test_log_returns();
    test_cumulative_returns();
    test_basic_statistics();
    test_downside_statistics();
    test_return_distribution();
    test_annualization();

    // Risk metrics tests
    test_drawdown_analysis();
    test_var_calculations();
    test_performance_ratios();
    test_beta_alpha();
    test_risk_metrics_summary();

    // Trade analysis tests
    test_trade_statistics();
    test_streak_analysis();

    // Report generator tests
    test_text_report_generator();
    test_csv_report_generator();
    test_html_report_generator();

    std::cout << std::endl << "All analytics tests passed!" << std::endl;
    return 0;
}
