/**
 * @file test_simulation.cpp
 * @brief Unit tests for market simulation module
 */

#include <trading/simulation/price_process.hpp>
#include <trading/simulation/order_book_simulator.hpp>
#include <trading/simulation/market_impact.hpp>
#include <trading/simulation/exchange_simulator.hpp>
#include <trading/simulation/synthetic_data.hpp>

#include <iostream>
#include <cassert>
#include <cmath>
#include <iomanip>
#include <numeric>

using namespace trading;
using namespace trading::simulation;

bool approx_equal(double a, double b, double tol = 0.01) {
    return std::abs(a - b) < tol;
}

void test_gbm_process() {
    std::cout << "Testing GBM process..." << std::endl;

    GBMProcess gbm(0.10, 0.20, 42); // 10% drift, 20% vol

    auto path = gbm.generate_path(100.0, 1.0 / 252.0, 252); // 1 year daily

    assert(path.size() == 253); // Initial + 252 steps
    assert(path[0] == 100.0);

    // Check reasonable range
    double final_price = path.back();
    assert(final_price > 50 && final_price < 300);

    // Calculate realized volatility
    std::vector<double> log_returns;
    for (size_t i = 1; i < path.size(); ++i) {
        log_returns.push_back(std::log(path[i] / path[i - 1]));
    }
    double mean_ret =
        std::accumulate(log_returns.begin(), log_returns.end(), 0.0) / log_returns.size();
    double var = 0;
    for (double r : log_returns)
        var += (r - mean_ret) * (r - mean_ret);
    double realized_vol = std::sqrt(var / log_returns.size()) * std::sqrt(252);

    std::cout << "  Final price: $" << final_price << std::endl;
    std::cout << "  Realized vol: " << realized_vol * 100 << "%" << std::endl;
    std::cout << "  GBM process passed!" << std::endl;
}

void test_heston_process() {
    std::cout << "Testing Heston stochastic volatility..." << std::endl;

    HestonProcess::Params params;
    params.drift = 0.05;
    params.kappa = 2.0;
    params.theta = 0.04;
    params.xi = 0.3;
    params.rho = -0.7;

    HestonProcess heston(params, 42);
    auto path = heston.generate_path(100.0, 1.0 / 252.0, 252);

    assert(path.size() == 253);
    assert(path[0] == 100.0);

    std::cout << "  Final price: $" << path.back() << std::endl;
    std::cout << "  Heston process passed!" << std::endl;
}

void test_jump_diffusion() {
    std::cout << "Testing jump diffusion..." << std::endl;

    JumpDiffusionProcess::Params params;
    params.drift = 0.05;
    params.volatility = 0.15;
    params.jump_intensity = 2.0;
    params.jump_mean = -0.03;
    params.jump_std = 0.05;

    JumpDiffusionProcess jd(params, 42);
    auto path = jd.generate_path(100.0, 1.0 / 252.0, 252);

    assert(path.size() == 253);

    // Look for large moves (potential jumps)
    int large_moves = 0;
    for (size_t i = 1; i < path.size(); ++i) {
        double ret = std::abs(path[i] / path[i - 1] - 1);
        if (ret > 0.03) large_moves++;
    }

    std::cout << "  Final price: $" << path.back() << std::endl;
    std::cout << "  Large moves (>3%): " << large_moves << std::endl;
    std::cout << "  Jump diffusion passed!" << std::endl;
}

void test_regime_switching() {
    std::cout << "Testing regime switching..." << std::endl;

    RegimeSwitchingProcess rs(0.15, 0.10,  // Bull: 15% drift, 10% vol
                              -0.10, 0.30, // Bear: -10% drift, 30% vol
                              0.98, 0.95,  // Stay in bull 98%, bear 95%
                              42);

    auto path = rs.generate_path(100.0, 1.0 / 252.0, 504); // 2 years

    assert(path.size() == 505);

    std::cout << "  Final price: $" << path.back() << std::endl;
    std::cout << "  Regime switching passed!" << std::endl;
}

void test_correlated_gbm() {
    std::cout << "Testing correlated multi-asset GBM..." << std::endl;

    std::vector<double> drifts = {0.05, 0.08, 0.03};
    std::vector<double> vols = {0.20, 0.25, 0.15};
    std::vector<std::vector<double>> corr = {{1.0, 0.7, 0.3}, {0.7, 1.0, 0.5}, {0.3, 0.5, 1.0}};

    CorrelatedGBM cgbm(drifts, vols, corr, 42);
    std::vector<double> prices = {100.0, 50.0, 200.0};
    auto paths = cgbm.generate_paths(prices, 1.0 / 252.0, 252);

    assert(paths.size() == 3);
    assert(paths[0].size() == 253);

    // Verify correlation
    std::vector<double> rets1, rets2;
    for (size_t i = 1; i < paths[0].size(); ++i) {
        rets1.push_back(std::log(paths[0][i] / paths[0][i - 1]));
        rets2.push_back(std::log(paths[1][i] / paths[1][i - 1]));
    }

    double m1 = std::accumulate(rets1.begin(), rets1.end(), 0.0) / rets1.size();
    double m2 = std::accumulate(rets2.begin(), rets2.end(), 0.0) / rets2.size();
    double cov = 0, v1 = 0, v2 = 0;
    for (size_t i = 0; i < rets1.size(); ++i) {
        cov += (rets1[i] - m1) * (rets2[i] - m2);
        v1 += (rets1[i] - m1) * (rets1[i] - m1);
        v2 += (rets2[i] - m2) * (rets2[i] - m2);
    }
    double realized_corr = cov / std::sqrt(v1 * v2);

    std::cout << "  Target correlation: 0.7" << std::endl;
    std::cout << "  Realized correlation: " << realized_corr << std::endl;
    assert(std::abs(realized_corr - 0.7) < 0.15); // Within 15% of target
    std::cout << "  Correlated GBM passed!" << std::endl;
}

void test_order_book_simulator() {
    std::cout << "Testing order book simulator..." << std::endl;

    OrderBookConfig config;
    config.base_spread_bps = 10.0;
    config.num_levels = 5;

    OrderBookSimulator sim(config, 42);
    auto book = sim.initialize(100.0, 0.20);

    assert(book.bids.size() == 5);
    assert(book.asks.size() == 5);
    assert(book.best_bid().to_double() < 100.0);
    assert(book.best_ask().to_double() > 100.0);
    assert(book.spread() > 0);

    std::cout << "  Best bid: $" << book.best_bid().to_double() << std::endl;
    std::cout << "  Best ask: $" << book.best_ask().to_double() << std::endl;
    std::cout << "  Spread: " << book.spread_bps() << " bps" << std::endl;
    std::cout << "  Order book simulator passed!" << std::endl;
}

void test_market_order_execution() {
    std::cout << "Testing market order execution..." << std::endl;

    OrderBookSimulator sim(OrderBookConfig{}, 42);
    sim.initialize(100.0, 0.20);

    // Execute a buy order
    double fill_price = sim.execute_market_order(1000, true);
    assert(fill_price > 100.0); // Buy above mid

    // Execute a sell order
    fill_price = sim.execute_market_order(1000, false);
    assert(fill_price < 100.0); // Sell below mid

    std::cout << "  Market order execution passed!" << std::endl;
}

void test_square_root_impact() {
    std::cout << "Testing square root impact model..." << std::endl;

    SquareRootImpact impact;

    auto result = impact.calculate(10000,   // 10k shares
                                   100.0,   // $100 price
                                   1000000, // 1M daily volume (1% participation)
                                   0.20,    // 20% vol
                                   0.01     // 1 cent spread
    );

    assert(result.total_impact > 0);
    assert(result.temporary_impact > result.permanent_impact);
    assert(result.execution_cost > 0);

    std::cout << "  Total impact: $" << result.total_impact << std::endl;
    std::cout << "  Execution cost: " << result.execution_cost << " bps" << std::endl;
    std::cout << "  Square root impact passed!" << std::endl;
}

void test_almgren_chriss() {
    std::cout << "Testing Almgren-Chriss model..." << std::endl;

    AlmgrenChrissImpact ac;

    auto result = ac.calculate(50000, 100.0, 1000000, 0.20, 0.01);

    assert(result.total_impact > 0);

    // Test optimal trajectory
    auto trajectory = ac.optimal_trajectory(10000, 10, 0.001, 0.20);

    assert(trajectory.size() == 10);
    Quantity total = std::accumulate(trajectory.begin(), trajectory.end(), Quantity(0));
    assert(total == 10000);

    // Should trade more at beginning with risk aversion
    assert(trajectory[0] >= trajectory[9]);

    std::cout << "  Optimal trajectory (first 5): ";
    for (int i = 0; i < 5; ++i)
        std::cout << trajectory[i] << " ";
    std::cout << std::endl;
    std::cout << "  Almgren-Chriss passed!" << std::endl;
}

void test_exchange_simulator() {
    std::cout << "Testing exchange simulator..." << std::endl;

    ExchangeSimulator::Config config;
    config.volatility = 0.20;
    config.daily_volume = 1000000;

    ExchangeSimulator exchange(config, 42);

    int fills_received = 0;
    exchange.set_execution_callback([&](const ExecutionReport& report) {
        if (report.type == ExecutionReport::Type::FILL ||
            report.type == ExecutionReport::Type::PARTIAL_FILL) {
            fills_received++;
        }
    });

    // Submit a market order
    SimulatedOrder order;
    order.instrument = InstrumentId{1};
    order.side = SimulatedOrder::Side::BUY;
    order.type = SimulatedOrder::Type::MARKET;
    order.quantity = 1000;

    auto order_id = exchange.submit_order(order);
    assert(order_id > 0);

    // Run simulation
    exchange.run(1.0, 0.1);

    assert(fills_received > 0);

    std::cout << "  Fills received: " << fills_received << std::endl;
    std::cout << "  Current price: $" << exchange.current_price() << std::endl;
    std::cout << "  Exchange simulator passed!" << std::endl;
}

void test_synthetic_bar_generation() {
    std::cout << "Testing synthetic bar generation..." << std::endl;

    BarGenerationConfig config;
    config.volatility = 0.25;
    config.seed = 42;

    SyntheticBarGenerator gen(config);
    auto bars = gen.generate_daily_bars(InstrumentId{1}, 252, 100.0);

    assert(bars.size() == 252);

    // Verify OHLC relationships
    for (const auto& bar : bars) {
        assert(bar.high >= bar.open);
        assert(bar.high >= bar.close);
        assert(bar.low <= bar.open);
        assert(bar.low <= bar.close);
        assert(bar.volume > 0);
    }

    std::cout << "  Generated " << bars.size() << " daily bars" << std::endl;
    std::cout << "  Start price: $" << bars.front().close.to_double() << std::endl;
    std::cout << "  End price: $" << bars.back().close.to_double() << std::endl;
    std::cout << "  Synthetic bar generation passed!" << std::endl;
}

void test_intraday_bars() {
    std::cout << "Testing intraday bar generation..." << std::endl;

    SyntheticBarGenerator gen;
    auto bars = gen.generate_intraday_bars(InstrumentId{1}, 5, BarPeriod::MINUTE_5, 100.0);

    // 5 days * 78 5-minute bars per day = 390 bars
    assert(bars.size() == 5 * 78);

    std::cout << "  Generated " << bars.size() << " 5-minute bars" << std::endl;
    std::cout << "  Intraday bars passed!" << std::endl;
}

void test_scenario_generation() {
    std::cout << "Testing scenario generation..." << std::endl;

    SyntheticBarGenerator gen;

    // Test crash scenario
    ScenarioConfig crash;
    crash.scenario = MarketScenario::CRASH;
    crash.crash_day = 50;
    crash.intensity = 1.5;

    auto crash_bars = gen.generate_scenario(InstrumentId{1}, 100, crash, 100.0);

    assert(crash_bars.size() == 100);

    // Find the crash day
    double max_drop = 0;
    int drop_day = 0;
    for (size_t i = 1; i < crash_bars.size(); ++i) {
        double ret = crash_bars[i].close.to_double() / crash_bars[i - 1].close.to_double() - 1;
        if (ret < max_drop) {
            max_drop = ret;
            drop_day = i;
        }
    }

    std::cout << "  Crash day: " << drop_day << " (configured: 50)" << std::endl;
    std::cout << "  Max daily drop: " << max_drop * 100 << "%" << std::endl;
    std::cout << "  Scenario generation passed!" << std::endl;
}

void test_multi_asset_generation() {
    std::cout << "Testing multi-asset generation..." << std::endl;

    MultiAssetGenerator gen(42);
    auto data = gen.generate_sector_data(3, 2, 100, 0.8, 0.3);

    // 3 assets per sector * 2 sectors = 6 assets
    assert(data.size() == 6);

    for (const auto& [inst_id, bars] : data) {
        assert(bars.size() == 100);
    }

    std::cout << "  Generated " << data.size() << " correlated assets" << std::endl;
    std::cout << "  Multi-asset generation passed!" << std::endl;
}

void test_convenience_functions() {
    std::cout << "Testing convenience functions..." << std::endl;

    auto bars = generate_bars(InstrumentId{1}, 100, 100.0, 0.30, 42);
    assert(bars.size() == 100);

    auto crisis = generate_crisis(InstrumentId{2}, 100, 100.0, 42);
    assert(crisis.size() == 100);

    auto bull = generate_trend(InstrumentId{3}, 100, true, 100.0, 42);
    assert(bull.size() == 100);

    auto bear = generate_trend(InstrumentId{4}, 100, false, 100.0, 42);
    assert(bear.size() == 100);

    // Bull should end higher, bear should end lower
    assert(bull.back().close.to_double() > bull.front().close.to_double());
    assert(bear.back().close.to_double() < bear.front().close.to_double());

    std::cout << "  Convenience functions passed!" << std::endl;
}

int main() {
    std::cout << "=== Market Simulation Tests ===" << std::endl << std::endl;

    // Price process tests
    test_gbm_process();
    test_heston_process();
    test_jump_diffusion();
    test_regime_switching();
    test_correlated_gbm();

    // Order book tests
    test_order_book_simulator();
    test_market_order_execution();

    // Market impact tests
    test_square_root_impact();
    test_almgren_chriss();

    // Exchange simulator tests
    test_exchange_simulator();

    // Synthetic data tests
    test_synthetic_bar_generation();
    test_intraday_bars();
    test_scenario_generation();
    test_multi_asset_generation();
    test_convenience_functions();

    std::cout << std::endl << "All market simulation tests passed!" << std::endl;
    return 0;
}
