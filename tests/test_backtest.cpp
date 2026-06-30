/**
 * @file test_backtest.cpp
 * @brief Unit tests for backtesting engine
 */

#include <trading/backtest/backtest_config.hpp>
#include <trading/backtest/cost_model.hpp>
#include <trading/backtest/fill_simulator.hpp>
#include <trading/backtest/backtest_result.hpp>
#include <trading/backtest/backtest_engine.hpp>
#include <trading/strategy/strategy_base.hpp>

#include <iostream>
#include <cassert>
#include <cmath>
#include <iomanip>

using namespace trading;
using namespace trading::backtest;
using namespace trading::historical;
using namespace trading::strategy;

BarSeries create_trending_bars(InstrumentId inst, int count, double start_price,
                               double daily_return = 0.001) {
    BarSeries bars;
    Timestamp ts = make_date(2020, 1, 1);
    double price = start_price;

    for (int i = 0; i < count; ++i) {
        double open = price;
        double close = price * (1 + daily_return);
        double high = std::max(open, close) * 1.01;
        double low = std::min(open, close) * 0.99;
        bars.push_back(Bar(inst, ts, open, high, low, close, 1000000, BarPeriod::DAY_1));
        price = close;
        ts += std::chrono::hours(24);
    }
    return bars;
}

BarSeries create_oscillating_bars(InstrumentId inst, int count, double base_price,
                                  double amplitude = 0.05) {
    BarSeries bars;
    Timestamp ts = make_date(2020, 1, 1);

    for (int i = 0; i < count; ++i) {
        double cycle = std::sin(i * 0.2) * amplitude;
        double price = base_price * (1 + cycle);
        double range = base_price * 0.02;
        bars.push_back(Bar(inst, ts, price - range / 2, price + range, price - range,
                           price + range / 2, 1000000, BarPeriod::DAY_1));
        ts += std::chrono::hours(24);
    }
    return bars;
}

void test_cost_config() {
    std::cout << "Testing CostConfig..." << std::endl;

    auto retail = CostConfig::retail();
    assert(retail.commission_per_trade == 0);

    auto inst = CostConfig::institutional();
    assert(inst.commission_per_share > 0);

    std::cout << "  CostConfig passed!" << std::endl;
}

void test_cost_model() {
    std::cout << "Testing CostModel..." << std::endl;

    StandardCostModel model(CostConfig::retail());
    Bar bar(InstrumentId{1}, Timestamp{}, 100.0, 101.0, 99.0, 100.0, 1000000);

    double exec_price = model.execution_price(100.0, 100, bar);
    assert(exec_price > 100.0);

    auto costs = model.calculate_costs(100.0, 100, bar);
    assert(costs.total() > 0);

    // Regression: costs are folded into the all-in fill price, so a fill's cash
    // impact must be exactly quantity * price — adding costs again would
    // double-count them (and corrupt cash/PnL once a real cost model is used).
    SimpleFillSimulator sim(std::make_shared<StandardCostModel>(CostConfig::retail()));
    auto fills = sim.simulate(SimOrder::market(InstrumentId{1}, 100), bar);
    assert(fills.size() == 1);
    const Fill& f = fills[0];
    assert(f.costs.total() > 0);
    assert(std::abs(f.net_amount() - f.quantity * f.price) < 1e-9);

    std::cout << "  Buy exec price: $" << exec_price << std::endl;
    std::cout << "  CostModel passed!" << std::endl;
}

void test_zero_cost_model() {
    std::cout << "Testing ZeroCostModel..." << std::endl;

    ZeroCostModel model;
    Bar bar(InstrumentId{1}, Timestamp{}, 100.0, 101.0, 99.0, 100.0, 1000000);

    assert(std::abs(model.execution_price(100.0, 100, bar) - 100.0) < 0.001);
    assert(model.calculate_costs(100.0, 100, bar).total() == 0);

    std::cout << "  ZeroCostModel passed!" << std::endl;
}

void test_fill_simulator_basic() {
    std::cout << "Testing SimpleFillSimulator..." << std::endl;

    auto cost_model = std::make_shared<ZeroCostModel>();
    SimpleFillSimulator sim(cost_model, ExecutionModel::CLOSE_TO_CLOSE);

    Bar bar(InstrumentId{1}, Timestamp{std::chrono::seconds(1000)}, 100.0, 101.0, 99.0, 100.5,
            1000000);

    SimOrder order = SimOrder::market(InstrumentId{1}, 100);
    auto fills = sim.simulate(order, bar);

    assert(fills.size() == 1);
    assert(fills[0].quantity == 100);
    assert(std::abs(fills[0].price - 100.5) < 0.01);

    std::cout << "  SimpleFillSimulator passed!" << std::endl;
}

void test_limit_order_fill() {
    std::cout << "Testing limit order fills..." << std::endl;

    auto cost_model = std::make_shared<ZeroCostModel>();
    SimpleFillSimulator sim(cost_model);

    Bar bar(InstrumentId{1}, Timestamp{}, 100.0, 101.0, 99.0, 100.0, 1000000);

    SimOrder order = SimOrder::limit(InstrumentId{1}, 100, 99.5);
    assert(sim.is_limit_fillable(order, bar));

    order = SimOrder::limit(InstrumentId{1}, 100, 98.0);
    assert(!sim.is_limit_fillable(order, bar));

    std::cout << "  Limit order fills passed!" << std::endl;
}

void test_stop_order_trigger() {
    std::cout << "Testing stop order triggers..." << std::endl;

    auto cost_model = std::make_shared<ZeroCostModel>();
    SimpleFillSimulator sim(cost_model);

    Bar bar(InstrumentId{1}, Timestamp{}, 100.0, 101.0, 99.0, 100.0, 1000000);

    SimOrder order = SimOrder::stop(InstrumentId{1}, 100, 100.5);
    assert(sim.is_stop_triggered(order, bar));

    order = SimOrder::stop(InstrumentId{1}, -100, 99.5);
    assert(sim.is_stop_triggered(order, bar));

    std::cout << "  Stop order triggers passed!" << std::endl;
}

void test_realistic_fill_simulator() {
    std::cout << "Testing RealisticFillSimulator..." << std::endl;

    auto cost_model = std::make_shared<StandardCostModel>(CostConfig::institutional());
    RealisticFillSimulator sim(cost_model, 0.10);

    Bar bar(InstrumentId{1}, Timestamp{}, 100.0, 101.0, 99.0, 100.0, 1000000);

    SimOrder order = SimOrder::market(InstrumentId{1}, 500000);
    auto fills = sim.simulate(order, bar);

    assert(!fills.empty());
    assert(fills[0].quantity <= 100000);

    std::cout << "  RealisticFillSimulator passed!" << std::endl;
}

void test_fill_manager() {
    std::cout << "Testing FillManager..." << std::endl;

    auto cost_model = std::make_shared<ZeroCostModel>();
    auto simulator = std::make_shared<SimpleFillSimulator>(cost_model);
    FillManager manager(simulator);

    manager.submit_order(SimOrder::market(InstrumentId{1}, 100));
    manager.submit_order(SimOrder::limit(InstrumentId{2}, 50, 99.0));

    assert(manager.pending_count() == 2);

    Bar bar1(InstrumentId{1}, Timestamp{}, 100.0, 101.0, 99.0, 100.0, 1000000);
    auto fills = manager.process_bar(bar1);

    assert(fills.size() == 1);
    assert(manager.pending_count() == 1);

    std::cout << "  FillManager passed!" << std::endl;
}

void test_backtest_result() {
    std::cout << "Testing BacktestResult..." << std::endl;

    BacktestResult result(100000.0);

    for (int i = 0; i <= 10; ++i) {
        EquityPoint pt;
        pt.timestamp = Timestamp{std::chrono::seconds(i * 86400)};
        pt.equity = 100000.0 + i * 1000;
        pt.cash = pt.equity;
        result.record_equity(pt);
    }

    assert(result.initial_capital() == 100000.0);
    assert(std::abs(result.total_return_pct() - 10.0) < 0.01);

    std::cout << "  Total return: " << result.total_return_pct() << "%" << std::endl;
    std::cout << "  BacktestResult passed!" << std::endl;
}

void test_performance_summary() {
    std::cout << "Testing PerformanceSummary calculation..." << std::endl;

    BacktestResult result(100000.0);

    double equity = 100000.0;
    for (int i = 0; i <= 252; ++i) {
        double daily_return = 0.001 + std::sin(i * 0.1) * 0.005;
        equity *= (1 + daily_return);

        EquityPoint pt;
        pt.timestamp = Timestamp{std::chrono::seconds(i * 86400)};
        pt.equity = equity;
        result.record_equity(pt);
    }

    for (int i = 0; i < 20; ++i) {
        TradeRecord trade;
        trade.trade_id = "T" + std::to_string(i);
        trade.pnl = i % 3 == 0 ? -200.0 : 300.0;
        trade.is_closed = true;
        result.record_trade(trade);
    }

    auto perf = result.calculate_performance(252);

    assert(perf.total_trades == 20);
    assert(perf.win_rate > 0 && perf.win_rate < 100);

    std::cout << std::fixed << std::setprecision(2);
    std::cout << "  Sharpe: " << perf.sharpe_ratio << std::endl;
    std::cout << "  Win rate: " << perf.win_rate << "%" << std::endl;
    std::cout << "  PerformanceSummary passed!" << std::endl;
}

void test_backtest_engine_basic() {
    std::cout << "Testing BacktestEngine basic..." << std::endl;

    auto bars = create_trending_bars(InstrumentId{1}, 100, 100.0, 0.002);
    auto strategy = std::make_shared<SMACrossover>(5, 20);

    BacktestConfig config;
    config.initial_capital = 100000.0;
    config.universe = {InstrumentId{1}};
    config.warmup_bars = 25;
    config.costs = CostConfig::zero();
    config.start_date = bars.start_time();
    config.end_date = bars.end_time();

    BacktestEngine engine(config);
    engine.set_strategy(strategy);
    engine.load_data({{1, bars}});

    auto result = engine.run();

    assert(!result.equity_curve().empty());

    std::cout << "  Final equity: $" << result.final_capital() << std::endl;
    std::cout << "  BacktestEngine basic passed!" << std::endl;
}

void test_backtest_with_costs() {
    std::cout << "Testing BacktestEngine with costs..." << std::endl;

    auto bars = create_trending_bars(InstrumentId{1}, 100, 100.0, 0.005);

    BacktestConfig config;
    config.initial_capital = 100000.0;
    config.universe = {InstrumentId{1}};
    config.warmup_bars = 25;
    config.costs = CostConfig::zero();
    config.start_date = bars.start_time();
    config.end_date = bars.end_time();

    BacktestEngine engine1(config);
    engine1.set_strategy(std::make_shared<SMACrossover>(5, 20));
    engine1.load_data({{1, bars}});
    auto result_no_cost = engine1.run();

    config.costs = CostConfig::conservative();
    BacktestEngine engine2(config);
    engine2.set_strategy(std::make_shared<SMACrossover>(5, 20));
    engine2.load_data({{1, bars}});
    auto result_cost = engine2.run();

    std::cout << "  Return without costs: " << result_no_cost.total_return_pct() << "%"
              << std::endl;
    std::cout << "  Return with costs: " << result_cost.total_return_pct() << "%" << std::endl;
    std::cout << "  BacktestEngine with costs passed!" << std::endl;
}

void test_backtest_mean_reversion() {
    std::cout << "Testing mean reversion strategy backtest..." << std::endl;

    auto bars = create_oscillating_bars(InstrumentId{1}, 150, 100.0, 0.08);
    auto strategy = std::make_shared<BollingerMeanReversion>(20, 2.0);

    BacktestConfig config;
    config.initial_capital = 100000.0;
    config.universe = {InstrumentId{1}};
    config.warmup_bars = 25;
    config.costs = CostConfig::retail();
    config.start_date = bars.start_time();
    config.end_date = bars.end_time();

    BacktestEngine engine(config);
    engine.set_strategy(strategy);
    engine.load_data({{1, bars}});

    auto result = engine.run();

    std::cout << "  Return: " << result.total_return_pct() << "%" << std::endl;
    std::cout << "  Mean reversion backtest passed!" << std::endl;
}

void test_quick_backtest_helper() {
    std::cout << "Testing quick backtest helper..." << std::endl;

    auto bars = create_trending_bars(InstrumentId{1}, 100, 100.0, 0.003);
    std::unordered_map<uint64_t, BarSeries> data;
    data[1] = bars;

    auto strategy = std::make_shared<RSIMomentum>(14, 30.0, 70.0);
    auto result = run_backtest(strategy, data, 50000.0, CostConfig::retail());

    assert(!result.equity_curve().empty());

    std::cout << "  Quick backtest return: " << result.total_return_pct() << "%" << std::endl;
    std::cout << "  Quick backtest helper passed!" << std::endl;
}

void test_multi_instrument_backtest() {
    std::cout << "Testing multi-instrument backtest..." << std::endl;

    std::unordered_map<uint64_t, BarSeries> data;
    data[1] = create_trending_bars(InstrumentId{1}, 100, 100.0, 0.003);
    data[2] = create_trending_bars(InstrumentId{2}, 100, 50.0, -0.001);
    data[3] = create_oscillating_bars(InstrumentId{3}, 100, 75.0, 0.05);

    auto strategy = std::make_shared<SMACrossover>(10, 30);

    BacktestConfig config;
    config.initial_capital = 100000.0;
    config.universe = {InstrumentId{1}, InstrumentId{2}, InstrumentId{3}};
    config.warmup_bars = 35;
    config.costs = CostConfig::retail();
    config.start_date = data[1].start_time();
    config.end_date = data[1].end_time();

    BacktestEngine engine(config);
    engine.set_strategy(strategy);
    engine.load_data(data);

    auto result = engine.run();

    std::cout << "  Multi-instrument return: " << result.total_return_pct() << "%" << std::endl;
    std::cout << "  Multi-instrument backtest passed!" << std::endl;
}

int main() {
    std::cout << "=== Backtesting Engine Tests ===" << std::endl << std::endl;

    test_cost_config();
    test_cost_model();
    test_zero_cost_model();

    test_fill_simulator_basic();
    test_limit_order_fill();
    test_stop_order_trigger();
    test_realistic_fill_simulator();
    test_fill_manager();

    test_backtest_result();
    test_performance_summary();

    test_backtest_engine_basic();
    test_backtest_with_costs();
    test_backtest_mean_reversion();
    test_quick_backtest_helper();
    test_multi_instrument_backtest();

    std::cout << std::endl << "All backtesting engine tests passed!" << std::endl;
    return 0;
}
