/**
 * @file test_demo.cpp
 * @brief Unit tests for demo platform
 */

#include <trading/demo/platform.hpp>
#include <trading/demo/scenarios.hpp>
#include <iostream>
#include <cassert>

using namespace trading::demo;

void test_platform_init() {
    std::cout << "Testing platform initialization..." << std::endl;
    PlatformConfig config;
    config.num_symbols = 5;
    config.verbose = false;
    TradingPlatform platform(config);
    assert(platform.getSymbols().size() == 5);
    assert(!platform.isRunning());
    auto info = platform.getSymbolInfo("SYM0");
    assert(info.symbol == "SYM0");
    assert(info.last_price > 0);
    std::cout << "  Platform init passed!" << std::endl;
}

void test_start_stop() {
    std::cout << "Testing start/stop..." << std::endl;
    PlatformConfig config;
    config.num_symbols = 3;
    config.verbose = false;
    TradingPlatform platform(config);
    assert(!platform.isRunning());
    platform.start();
    assert(platform.isRunning());
    platform.stop();
    assert(!platform.isRunning());
    std::cout << "  Start/stop passed!" << std::endl;
}

void test_tick() {
    std::cout << "Testing tick..." << std::endl;
    PlatformConfig config;
    config.num_symbols = 3;
    config.verbose = false;
    TradingPlatform platform(config);
    platform.start();
    for (int i = 0; i < 10; i++)
        platform.tick();
    auto stats = platform.getStats();
    assert(stats.ticks_processed == 10);
    std::cout << "  Tick passed!" << std::endl;
}

void test_order() {
    std::cout << "Testing orders..." << std::endl;
    PlatformConfig config;
    config.num_symbols = 3;
    config.verbose = false;
    TradingPlatform platform(config);
    platform.start();
    auto id = platform.submitOrder("SYM0", DemoSide::BUY, 50);
    assert(id > 0);
    platform.tick();
    assert(platform.getPosition("SYM0") == 50);
    platform.submitOrder("SYM0", DemoSide::SELL, 30);
    platform.tick();
    assert(platform.getPosition("SYM0") == 20);
    std::cout << "  Orders passed!" << std::endl;
}

void test_risk_limits() {
    std::cout << "Testing risk limits..." << std::endl;
    PlatformConfig config;
    config.num_symbols = 3;
    config.max_position_size = 1000;
    config.verbose = false;
    TradingPlatform platform(config);
    platform.start();
    for (int i = 0; i < 20; i++)
        platform.submitOrder("SYM0", DemoSide::BUY, 50);
    auto stats = platform.getStats();
    assert(stats.orders_rejected > 0);
    std::cout << "  Risk limits passed!" << std::endl;
}

void test_simulation() {
    std::cout << "Testing simulation..." << std::endl;
    PlatformConfig config;
    config.num_symbols = 5;
    config.verbose = false;
    TradingPlatform platform(config);
    platform.runSimulation(100);
    auto stats = platform.getStats();
    assert(stats.ticks_processed == 100);
    assert(stats.orders_submitted > 0);
    std::cout << "  Simulation passed!" << std::endl;
}

void test_report() {
    std::cout << "Testing report..." << std::endl;
    PlatformConfig config;
    config.num_symbols = 3;
    config.verbose = false;
    TradingPlatform platform(config);
    platform.runSimulation(50);
    auto report = platform.generateReport();
    assert(!report.empty());
    assert(report.find("P&L") != std::string::npos);
    std::cout << "  Report passed!" << std::endl;
}

void test_callbacks() {
    std::cout << "Testing callbacks..." << std::endl;
    PlatformConfig config;
    config.num_symbols = 2;
    config.verbose = false;
    TradingPlatform platform(config);
    int tick_count = 0, trade_count = 0;
    platform.setTickCallback([&](const std::string&, double, double, double) { tick_count++; });
    platform.setTradeCallback([&](const std::string&, double, int, double) { trade_count++; });
    platform.start();
    platform.submitOrder("SYM0", DemoSide::BUY, 10);
    for (int i = 0; i < 5; i++)
        platform.tick();
    assert(tick_count > 0);
    assert(trade_count > 0);
    std::cout << "  Callbacks passed!" << std::endl;
}

void test_market_making() {
    std::cout << "Testing market making scenario..." << std::endl;
    MarketMakingScenario s;
    auto r = s.run();
    assert(r.success);
    assert(r.trades_executed > 0);
    std::cout << "  Market making passed!" << std::endl;
}

void test_momentum() {
    std::cout << "Testing momentum scenario..." << std::endl;
    MomentumScenario s;
    auto r = s.run();
    assert(r.success);
    assert(r.trades_executed > 0);
    std::cout << "  Momentum passed!" << std::endl;
}

void test_risk_scenario() {
    std::cout << "Testing risk management scenario..." << std::endl;
    RiskManagementScenario s;
    auto r = s.run();
    assert(r.success);
    std::cout << "  Risk management passed!" << std::endl;
}

void test_options() {
    std::cout << "Testing options pricing scenario..." << std::endl;
    OptionsPricingScenario s;
    auto r = s.run();
    assert(r.success);
    assert(r.win_rate > 0.9);
    std::cout << "  Options pricing passed!" << std::endl;
}

void test_integration() {
    std::cout << "Testing full integration..." << std::endl;
    FullIntegrationScenario s;
    auto r = s.run();
    assert(r.success);
    std::cout << "  Full integration passed!" << std::endl;
}

void test_runner() {
    std::cout << "Testing scenario runner..." << std::endl;
    ScenarioRunner runner;
    runner.addScenario(std::make_unique<MarketMakingScenario>());
    runner.addScenario(std::make_unique<MomentumScenario>());
    auto results = runner.runAll();
    assert(results.size() == 2);
    std::cout << "  Scenario runner passed!" << std::endl;
}

int main() {
    std::cout << "=== Demo Platform Tests ===" << std::endl << std::endl;

    test_platform_init();
    test_start_stop();
    test_tick();
    test_order();
    test_risk_limits();
    test_simulation();
    test_report();
    test_callbacks();
    test_market_making();
    test_momentum();
    test_risk_scenario();
    test_options();
    test_integration();
    test_runner();

    std::cout << std::endl << "All demo tests passed!" << std::endl;
    return 0;
}
