/**
 * @file test_attribution.cpp
 * @brief Unit tests for P&L attribution and TCA module
 */

#include <trading/attribution/pnl_calculator.hpp>
#include <trading/attribution/attribution.hpp>
#include <trading/attribution/tca.hpp>

#include <iostream>
#include <cassert>
#include <cmath>
#include <iomanip>

using namespace trading;
using namespace trading::attribution;

bool approx_equal(double a, double b, double tol = 0.01) {
    return std::abs(a - b) < tol;
}

void test_pnl_basic() {
    std::cout << "Testing basic P&L calculation..." << std::endl;

    PnLCalculator calc(PnLCalculator::CostMethod::AVERAGE, 100000);

    // Buy 100 shares at $50
    PnLTrade buy1;
    buy1.instrument = InstrumentId{1};
    buy1.quantity = 100;
    buy1.price = 50.0;
    buy1.value = 5000.0;
    buy1.commission = 5.0;
    calc.process_trade(buy1);

    auto pos = calc.get_position(InstrumentId{1});
    assert(pos != nullptr);
    assert(pos->quantity == 100);
    assert(approx_equal(pos->avg_cost, 50.0));
    assert(approx_equal(calc.cash(), 100000 - 5000 - 5));

    // Mark to market at $55
    calc.mark_to_market(InstrumentId{1}, 55.0);
    pos = calc.get_position(InstrumentId{1});
    assert(approx_equal(pos->unrealized_pnl, 500.0)); // 100 * (55 - 50)

    std::cout << "  Position: " << pos->quantity << " @ $" << pos->avg_cost << std::endl;
    std::cout << "  Unrealized P&L: $" << pos->unrealized_pnl << std::endl;
    std::cout << "  Basic P&L calculation passed!" << std::endl;
}

void test_pnl_realized() {
    std::cout << "Testing realized P&L..." << std::endl;

    PnLCalculator calc(PnLCalculator::CostMethod::AVERAGE, 100000);

    // Buy 100 @ $50
    PnLTrade buy;
    buy.instrument = InstrumentId{1};
    buy.quantity = 100;
    buy.price = 50.0;
    buy.value = 5000.0;
    calc.process_trade(buy);

    // Sell 50 @ $60
    PnLTrade sell;
    sell.instrument = InstrumentId{1};
    sell.quantity = -50;
    sell.price = 60.0;
    sell.value = 3000.0;
    calc.process_trade(sell);

    auto pos = calc.get_position(InstrumentId{1});
    assert(pos->quantity == 50);
    assert(approx_equal(pos->realized_pnl, 500.0)); // 50 * (60 - 50)

    std::cout << "  Realized P&L: $" << pos->realized_pnl << std::endl;
    std::cout << "  Remaining position: " << pos->quantity << std::endl;
    std::cout << "  Realized P&L passed!" << std::endl;
}

void test_pnl_short() {
    std::cout << "Testing short position P&L..." << std::endl;

    PnLCalculator calc(PnLCalculator::CostMethod::AVERAGE, 100000);

    // Short sell 100 @ $50
    PnLTrade sell;
    sell.instrument = InstrumentId{1};
    sell.quantity = -100;
    sell.price = 50.0;
    sell.value = 5000.0;
    calc.process_trade(sell);

    auto pos = calc.get_position(InstrumentId{1});
    assert(pos->quantity == -100);
    assert(pos->is_short());

    // Mark to market at $45 (profit on short)
    calc.mark_to_market(InstrumentId{1}, 45.0);
    pos = calc.get_position(InstrumentId{1});
    assert(approx_equal(pos->unrealized_pnl, 500.0)); // 100 * (50 - 45)

    // Cover 50 @ $45
    PnLTrade cover;
    cover.instrument = InstrumentId{1};
    cover.quantity = 50;
    cover.price = 45.0;
    cover.value = 2250.0;
    calc.process_trade(cover);

    pos = calc.get_position(InstrumentId{1});
    assert(pos->quantity == -50);
    assert(approx_equal(pos->realized_pnl, 250.0)); // 50 * (50 - 45)

    std::cout << "  Short position P&L passed!" << std::endl;
}

void test_pnl_snapshot() {
    std::cout << "Testing P&L snapshot..." << std::endl;

    PnLCalculator calc(PnLCalculator::CostMethod::AVERAGE, 100000);

    // Multiple instruments
    PnLTrade t1;
    t1.instrument = InstrumentId{1};
    t1.quantity = 100;
    t1.price = 50.0;
    t1.commission = 5.0;
    calc.process_trade(t1);

    PnLTrade t2;
    t2.instrument = InstrumentId{2};
    t2.quantity = 200;
    t2.price = 25.0;
    t2.commission = 5.0;
    calc.process_trade(t2);

    calc.mark_to_market(InstrumentId{1}, 52.0);
    calc.mark_to_market(InstrumentId{2}, 24.0);

    auto snap = calc.get_snapshot();

    assert(snap.num_positions == 2);
    assert(snap.num_trades == 2);
    assert(approx_equal(snap.total_commission, 10.0));

    // Unrealized: 100*(52-50) + 200*(24-25) = 200 - 200 = 0
    std::cout << "  Total unrealized: $" << snap.total_unrealized << std::endl;
    std::cout << "  Portfolio value: $" << snap.portfolio_value << std::endl;
    std::cout << "  P&L snapshot passed!" << std::endl;
}

void test_intraday_tracker() {
    std::cout << "Testing intraday P&L tracker..." << std::endl;

    PnLCalculator calc(PnLCalculator::CostMethod::AVERAGE, 100000);
    IntradayPnLTracker tracker(calc);

    // Buy and track
    PnLTrade buy;
    buy.instrument = InstrumentId{1};
    buy.quantity = 100;
    buy.price = 50.0;
    calc.process_trade(buy);

    tracker.record_snapshot(Timestamp{std::chrono::seconds(1)});

    calc.mark_to_market(InstrumentId{1}, 55.0);
    tracker.record_snapshot(Timestamp{std::chrono::seconds(2)});

    calc.mark_to_market(InstrumentId{1}, 52.0);
    tracker.record_snapshot(Timestamp{std::chrono::seconds(3)});

    assert(tracker.history().size() == 3);

    double hwm = tracker.high_water_mark();
    double lwm = tracker.low_water_mark();

    std::cout << "  High water mark: $" << hwm << std::endl;
    std::cout << "  Low water mark: $" << lwm << std::endl;
    std::cout << "  Max drawdown: " << tracker.max_drawdown() * 100 << "%" << std::endl;
    std::cout << "  Intraday tracker passed!" << std::endl;
}

void test_attribution_by_strategy() {
    std::cout << "Testing attribution by strategy..." << std::endl;

    AttributionAnalyzer analyzer;

    // Strategy A trades
    PnLTrade t1;
    t1.instrument = InstrumentId{1};
    t1.realized_pnl = 500;
    t1.commission = 10;
    analyzer.add_trade(t1, "MomentumA", "AAPL");

    PnLTrade t2;
    t2.instrument = InstrumentId{1};
    t2.realized_pnl = -200;
    t2.commission = 10;
    analyzer.add_trade(t2, "MomentumA", "AAPL");

    // Strategy B trades
    PnLTrade t3;
    t3.instrument = InstrumentId{2};
    t3.realized_pnl = 300;
    t3.commission = 5;
    analyzer.add_trade(t3, "MeanRevB", "MSFT");

    auto report = analyzer.generate_report(100000);

    assert(report.by_strategy.size() == 2);

    // Find MomentumA
    auto it =
        std::find_if(report.by_strategy.begin(), report.by_strategy.end(),
                     [](const StrategyAttribution& s) { return s.strategy_name == "MomentumA"; });

    assert(it != report.by_strategy.end());
    assert(it->total_trades == 2);
    assert(it->winning_trades == 1);
    assert(it->losing_trades == 1);
    assert(approx_equal(it->win_rate, 50.0));

    std::cout << "  Strategy attribution:" << std::endl;
    for (const auto& s : report.by_strategy) {
        std::cout << "    " << s.strategy_name << ": $" << s.net_pnl << " (" << s.contribution_pct
                  << "%)" << std::endl;
    }
    std::cout << "  Attribution by strategy passed!" << std::endl;
}

void test_attribution_by_instrument() {
    std::cout << "Testing attribution by instrument..." << std::endl;

    AttributionAnalyzer analyzer;

    PnLTrade t1;
    t1.instrument = InstrumentId{1};
    t1.realized_pnl = 500;
    t1.quantity = 100;
    t1.value = 5000;
    analyzer.add_trade(t1, "default", "AAPL");

    PnLTrade t2;
    t2.instrument = InstrumentId{1};
    t2.realized_pnl = 200;
    t2.quantity = 50;
    t2.value = 2500;
    analyzer.add_trade(t2, "default", "AAPL");

    PnLTrade t3;
    t3.instrument = InstrumentId{2};
    t3.realized_pnl = -100;
    t3.quantity = 200;
    t3.value = 4000;
    analyzer.add_trade(t3, "default", "MSFT");

    auto report = analyzer.generate_report();

    assert(report.by_instrument.size() == 2);

    auto& aapl = report.by_instrument[0]; // Should be first (highest abs PnL)
    assert(aapl.symbol == "AAPL");
    assert(approx_equal(aapl.total_pnl, 700.0));
    assert(aapl.trade_count == 2);

    std::cout << "  Instrument attribution passed!" << std::endl;
}

void test_tca_basic() {
    std::cout << "Testing basic TCA..." << std::endl;

    TCAAnalyzer tca;

    ExecutionRecord exec;
    exec.order_id = 1;
    exec.instrument = InstrumentId{1};
    exec.ordered_qty = 1000;
    exec.filled_qty = 1000;
    exec.is_buy = true;
    exec.arrival_price = 100.0;
    exec.exec_price = 100.10;
    exec.vwap = 100.05;
    exec.twap = 100.03;
    exec.spread = 0.02;
    exec.mid = 100.0;
    exec.commission = 5.0;
    exec.adv = 1000000;
    exec.volatility = 0.02;

    tca.add_execution(exec);

    auto costs = tca.analyze_execution(exec);

    // Slippage vs arrival: (100.10 - 100.0) / 100.0 * 10000 = 10 bps
    assert(approx_equal(costs.trading_cost_bps, 10.0, 0.5));

    std::cout << "  Total cost: " << costs.total_cost_bps << " bps" << std::endl;
    std::cout << "  Commission: " << costs.commission_bps << " bps" << std::endl;
    std::cout << "  Trading cost: " << costs.trading_cost_bps << " bps" << std::endl;
    std::cout << "  Basic TCA passed!" << std::endl;
}

void test_tca_benchmarks() {
    std::cout << "Testing TCA benchmarks..." << std::endl;

    TCAAnalyzer tca;

    ExecutionRecord exec;
    exec.order_id = 1;
    exec.filled_qty = 1000;
    exec.is_buy = true;
    exec.exec_price = 100.10;
    exec.arrival_price = 100.0;
    exec.vwap = 100.08;
    exec.twap = 100.05;
    exec.close_price = 100.50;

    auto benchmarks = tca.compare_benchmarks(exec);

    assert(benchmarks.size() >= 4);

    for (const auto& b : benchmarks) {
        std::cout << "  vs " << b.benchmark_name << ": " << b.slippage_bps << " bps";
        if (b.beat_benchmark) std::cout << " (beat)";
        std::cout << std::endl;
    }

    std::cout << "  TCA benchmarks passed!" << std::endl;
}

void test_tca_summary() {
    std::cout << "Testing TCA summary..." << std::endl;

    TCAAnalyzer tca;

    // Add multiple executions
    for (int i = 0; i < 10; ++i) {
        ExecutionRecord exec;
        exec.order_id = i + 1;
        exec.instrument = InstrumentId{static_cast<uint64_t>(i % 3 + 1)};
        exec.ordered_qty = 1000;
        exec.filled_qty = 900 + i * 10;
        exec.is_buy = (i % 2 == 0);
        exec.arrival_price = 100.0;
        exec.exec_price = 100.0 + (i % 2 == 0 ? 0.05 : -0.03);
        exec.vwap = 100.02;
        exec.commission = 5.0;
        exec.adv = 1000000;

        tca.add_execution(exec);
    }

    auto summary = tca.generate_summary();

    assert(summary.total_orders == 10);
    assert(summary.total_fills == 10);
    assert(summary.total_volume > 0);
    assert(summary.fill_rate > 0);

    std::cout << "  Orders: " << summary.total_orders << std::endl;
    std::cout << "  Volume: " << summary.total_volume << std::endl;
    std::cout << "  Avg slippage: " << summary.avg_slippage_bps << " bps" << std::endl;
    std::cout << "  Best exec %: " << summary.best_execution_pct << "%" << std::endl;
    std::cout << "  TCA summary passed!" << std::endl;
}

void test_tca_cost_breakdown() {
    std::cout << "Testing TCA cost breakdown..." << std::endl;

    TCAAnalyzer tca;

    ExecutionRecord exec;
    exec.ordered_qty = 10000;
    exec.filled_qty = 10000;
    exec.is_buy = true;
    exec.arrival_price = 100.0;
    exec.decision_price = 99.90; // Decision was made when price was lower
    exec.exec_price = 100.15;
    exec.close_price = 100.50;
    exec.spread = 0.05;
    exec.mid = 100.0;
    exec.commission = 50.0;
    exec.fees = 10.0;
    exec.adv = 5000000;
    exec.volatility = 0.02;

    auto costs = tca.analyze_execution(exec);

    std::cout << "  Cost Breakdown:" << std::endl;
    std::cout << "    Commission:     " << costs.commission_bps << " bps" << std::endl;
    std::cout << "    Fees:           " << costs.fees_bps << " bps" << std::endl;
    std::cout << "    Spread:         " << costs.spread_cost_bps << " bps" << std::endl;
    std::cout << "    Market Impact:  " << costs.market_impact_bps << " bps" << std::endl;
    std::cout << "    Timing:         " << costs.timing_cost_bps << " bps" << std::endl;
    std::cout << "    Delay:          " << costs.delay_cost_bps << " bps" << std::endl;
    std::cout << "    Trading:        " << costs.trading_cost_bps << " bps" << std::endl;
    std::cout << "    Total:          " << costs.total_cost_bps << " bps" << std::endl;
    std::cout << "    Total ($):      $" << costs.total_cost_dollars << std::endl;

    assert(costs.explicit_total_bps > 0);
    assert(costs.implicit_total_bps >= 0);

    std::cout << "  TCA cost breakdown passed!" << std::endl;
}

void test_attribution_report() {
    std::cout << "Testing full attribution report..." << std::endl;

    AttributionAnalyzer analyzer;

    // Add trades for multiple strategies
    for (int i = 0; i < 20; ++i) {
        PnLTrade t;
        t.instrument = InstrumentId{static_cast<uint64_t>(i % 5 + 1)};
        t.timestamp = Timestamp{std::chrono::seconds(86400 * (i / 5))}; // Different days
        t.realized_pnl = (i % 3 == 0) ? -50 : 100;
        t.commission = 5;
        t.quantity = 100;
        t.value = 5000;

        std::string strategy = (i % 2 == 0) ? "Alpha" : "Beta";
        std::string symbol = "SYM" + std::to_string(i % 5);

        analyzer.add_trade(t, strategy, symbol);
    }

    auto report = analyzer.generate_report(100000);

    std::cout << "\n" << AttributionFormatter::format_report(report) << std::endl;

    assert(!report.by_strategy.empty());
    assert(!report.by_instrument.empty());
    assert(!report.by_time.empty());

    std::cout << "  Full attribution report passed!" << std::endl;
}

void test_tca_report() {
    std::cout << "Testing TCA report formatting..." << std::endl;

    TCAAnalyzer tca;

    for (int i = 0; i < 15; ++i) {
        ExecutionRecord exec;
        exec.order_id = i + 1;
        exec.instrument = InstrumentId{static_cast<uint64_t>(i % 3 + 1)};
        exec.ordered_qty = 1000 + i * 100;
        exec.filled_qty = exec.ordered_qty - i * 5;
        exec.is_buy = (i % 2 == 0);
        exec.arrival_price = 100.0;
        exec.exec_price = 100.0 + (i % 3 - 1) * 0.05;
        exec.vwap = 100.0 + 0.02;
        exec.twap = 100.0 + 0.01;
        exec.close_price = 100.0 + 0.50;
        exec.spread = 0.02;
        exec.mid = 100.0;
        exec.commission = 5.0;
        exec.adv = 1000000;
        exec.volatility = 0.02;

        tca.add_execution(exec);
    }

    auto summary = tca.generate_summary();
    std::cout << "\n" << TCAFormatter::format_summary(summary) << std::endl;

    std::cout << "  TCA report formatting passed!" << std::endl;
}

int main() {
    std::cout << "=== P&L Attribution & TCA Tests ===" << std::endl << std::endl;

    // P&L Calculator tests
    test_pnl_basic();
    test_pnl_realized();
    test_pnl_short();
    test_pnl_snapshot();
    test_intraday_tracker();

    // Attribution tests
    test_attribution_by_strategy();
    test_attribution_by_instrument();
    test_attribution_report();

    // TCA tests
    test_tca_basic();
    test_tca_benchmarks();
    test_tca_summary();
    test_tca_cost_breakdown();
    test_tca_report();

    std::cout << std::endl << "All P&L Attribution & TCA tests passed!" << std::endl;
    return 0;
}
