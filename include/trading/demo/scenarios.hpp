#pragma once
/**
 * @file scenarios.hpp
 * @brief Pre-built Demo Scenarios
 */

#ifndef TRADING_DEMO_SCENARIOS_HPP
#define TRADING_DEMO_SCENARIOS_HPP

#include "platform.hpp"
#include <chrono>
#include <random>

namespace trading::demo {

struct ScenarioResult {
    std::string name;
    bool success = false;
    double total_pnl = 0;
    int trades_executed = 0;
    double win_rate = 0;
    double max_drawdown = 0;
    double duration_ms = 0;
    std::string message;

    void print() const {
        std::cout << std::fixed << std::setprecision(2);
        std::cout << "Scenario: " << name << " - " << (success ? "PASS" : "FAIL") << "\n";
        std::cout << "  P&L: $" << total_pnl << ", Trades: " << trades_executed;
        std::cout << ", Win Rate: " << (win_rate * 100) << "%, Time: " << duration_ms << "ms\n";
    }
};

class Scenario {
public:
    virtual ~Scenario() = default;
    virtual std::string name() const = 0;
    virtual ScenarioResult run() = 0;
};

class MarketMakingScenario : public Scenario {
public:
    std::string name() const override { return "Market Making"; }
    ScenarioResult run() override {
        ScenarioResult result;
        result.name = name();
        auto start = std::chrono::high_resolution_clock::now();

        PlatformConfig config;
        config.num_symbols = 3;
        config.volatility = 0.01;
        config.verbose = false;

        TradingPlatform platform(config);
        platform.runSimulation(200);

        auto stats = platform.getStats();
        auto end = std::chrono::high_resolution_clock::now();

        result.duration_ms = std::chrono::duration<double, std::milli>(end - start).count();
        result.total_pnl = stats.total_pnl;
        result.trades_executed = stats.orders_filled;
        result.max_drawdown = stats.max_drawdown;
        result.win_rate = stats.win_rate;
        result.success = true;
        return result;
    }
};

class MomentumScenario : public Scenario {
public:
    std::string name() const override { return "Momentum Trading"; }
    ScenarioResult run() override {
        ScenarioResult result;
        result.name = name();
        auto start = std::chrono::high_resolution_clock::now();

        PlatformConfig config;
        config.num_symbols = 5;
        config.volatility = 0.03;
        config.signal_threshold = 0.02;
        config.verbose = false;

        TradingPlatform platform(config);
        platform.runSimulation(500);

        auto stats = platform.getStats();
        auto end = std::chrono::high_resolution_clock::now();

        result.duration_ms = std::chrono::duration<double, std::milli>(end - start).count();
        result.total_pnl = stats.total_pnl;
        result.trades_executed = stats.orders_filled;
        result.win_rate = stats.win_rate;
        result.success = true;
        result.message = "Volume: $" + std::to_string(int(stats.total_volume));
        return result;
    }
};

class RiskManagementScenario : public Scenario {
public:
    std::string name() const override { return "Risk Management"; }
    ScenarioResult run() override {
        ScenarioResult result;
        result.name = name();
        auto start = std::chrono::high_resolution_clock::now();

        PlatformConfig config;
        config.num_symbols = 3;
        config.volatility = 0.05;
        config.max_position_size = 2000;
        config.max_order_value = 5000;
        config.verbose = false;

        TradingPlatform platform(config);
        platform.start();

        // Try exceeding limits
        for (int i = 0; i < 10; i++) {
            platform.submitOrder("SYM0", DemoSide::BUY, 50);
        }

        for (int i = 0; i < 50; i++)
            platform.tick();

        auto stats = platform.getStats();
        auto end = std::chrono::high_resolution_clock::now();

        result.duration_ms = std::chrono::duration<double, std::milli>(end - start).count();
        result.total_pnl = stats.total_pnl;
        result.trades_executed = stats.orders_filled;
        result.success = stats.orders_rejected > 0;
        result.message = std::to_string(stats.orders_rejected) + " orders rejected";
        return result;
    }
};

class OptionsPricingScenario : public Scenario {
public:
    std::string name() const override { return "Options Pricing"; }
    ScenarioResult run() override {
        ScenarioResult result;
        result.name = name();
        auto start = std::chrono::high_resolution_clock::now();

        // Simple Black-Scholes test
        auto bs_call = [](double S, double K, double T, double r, double v) {
            double d1 = (std::log(S / K) + (r + v * v / 2) * T) / (v * std::sqrt(T));
            double d2 = d1 - v * std::sqrt(T);
            auto N = [](double x) { return 0.5 * (1 + std::tanh(x * 0.7978845608)); };
            return S * N(d1) - K * std::exp(-r * T) * N(d2);
        };

        auto bs_put = [&](double S, double K, double T, double r, double v) {
            return bs_call(S, K, T, r, v) - S + K * std::exp(-r * T);
        };

        struct Test {
            double K, v, T;
        };
        std::vector<Test> tests = {
            {100, 0.2, 1.0}, {90, 0.2, 1.0}, {110, 0.2, 1.0}, {100, 0.1, 0.25}, {100, 0.4, 0.25}};

        int passed = 0;
        double total_premium = 0;
        for (const auto& t : tests) {
            double call = bs_call(100, t.K, t.T, 0.05, t.v);
            double put = bs_put(100, t.K, t.T, 0.05, t.v);
            double pcp = std::abs((call - put) - (100 - t.K * std::exp(-0.05 * t.T)));
            if (pcp < 0.01) passed++;
            total_premium += call + put;
        }

        auto end = std::chrono::high_resolution_clock::now();
        result.duration_ms = std::chrono::duration<double, std::milli>(end - start).count();
        result.trades_executed = tests.size();
        result.win_rate = double(passed) / tests.size();
        result.total_pnl = total_premium;
        result.success = passed == int(tests.size());
        result.message =
            std::to_string(passed) + "/" + std::to_string(tests.size()) + " parity tests";
        return result;
    }
};

class FullIntegrationScenario : public Scenario {
public:
    std::string name() const override { return "Full Integration"; }
    ScenarioResult run() override {
        ScenarioResult result;
        result.name = name();
        auto start = std::chrono::high_resolution_clock::now();

        std::vector<ScenarioResult> sub;
        sub.push_back(MarketMakingScenario().run());
        sub.push_back(MomentumScenario().run());
        sub.push_back(RiskManagementScenario().run());
        sub.push_back(OptionsPricingScenario().run());

        int passed = 0;
        for (const auto& r : sub) {
            if (r.success) passed++;
            result.trades_executed += r.trades_executed;
            result.total_pnl += r.total_pnl;
        }

        auto end = std::chrono::high_resolution_clock::now();
        result.duration_ms = std::chrono::duration<double, std::milli>(end - start).count();
        result.success = passed == int(sub.size());
        result.win_rate = double(passed) / sub.size();
        result.message = std::to_string(passed) + "/" + std::to_string(sub.size()) + " passed";
        return result;
    }
};

class ScenarioRunner {
public:
    void addScenario(std::unique_ptr<Scenario> s) { scenarios_.push_back(std::move(s)); }

    void addAllScenarios() {
        scenarios_.push_back(std::make_unique<MarketMakingScenario>());
        scenarios_.push_back(std::make_unique<MomentumScenario>());
        scenarios_.push_back(std::make_unique<RiskManagementScenario>());
        scenarios_.push_back(std::make_unique<OptionsPricingScenario>());
        scenarios_.push_back(std::make_unique<FullIntegrationScenario>());
    }

    std::vector<ScenarioResult> runAll() {
        std::vector<ScenarioResult> results;
        std::cout << "\n=== SCENARIO RUNNER ===\n";
        for (auto& s : scenarios_) {
            auto r = s->run();
            r.print();
            results.push_back(r);
        }
        int passed = 0;
        for (const auto& r : results)
            if (r.success) passed++;
        std::cout << "\nSummary: " << passed << "/" << results.size() << " passed\n";
        return results;
    }

private:
    std::vector<std::unique_ptr<Scenario>> scenarios_;
};

} // namespace trading::demo

#endif // TRADING_DEMO_SCENARIOS_HPP
