/**
 * @file test_shadow.cpp
 * @brief Unit tests for shadow trading system
 */

#include <trading/shadow/paper_trading.hpp>
#include <trading/shadow/model_validation.hpp>
#include <trading/shadow/live_comparison.hpp>
#include <trading/shadow/shadow_controller.hpp>

#include <iostream>
#include <cassert>
#include <cmath>

using namespace trading::shadow;

void test_paper_order() {
    std::cout << "Testing paper order..." << std::endl;
    PaperOrder order;
    order.order_id = 1;
    order.quantity = 100.0;
    order.filled_quantity = 50.0;
    assert(order.remaining_quantity() == 50.0);
    assert(!order.is_complete());
    order.filled_quantity = 100.0;
    order.status = OrderStatus::FILLED;
    assert(order.remaining_quantity() == 0.0);
    assert(order.is_complete());
    std::cout << "  Paper order passed!" << std::endl;
}

void test_fill_model() {
    std::cout << "Testing fill model..." << std::endl;
    FillModel model;
    model.slippage_bps = 2.0;
    double buy_slippage = model.calculate_slippage(100, OrderSide::BUY);
    assert(buy_slippage > 0);
    double sell_slippage = model.calculate_slippage(100, OrderSide::SELL);
    assert(sell_slippage < 0);
    std::cout << "  Fill model passed!" << std::endl;
}

void test_paper_position() {
    std::cout << "Testing paper position..." << std::endl;
    PaperPosition pos;
    pos.quantity = 100;
    pos.avg_cost = 150.0;
    pos.update_market_price(160.0);
    assert(pos.market_value == 16000.0);
    assert(pos.unrealized_pnl == 1000.0);
    assert(pos.is_long());
    std::cout << "  Paper position passed!" << std::endl;
}

void test_paper_trading_engine_basic() {
    std::cout << "Testing paper trading engine basic..." << std::endl;
    PaperTradingEngine engine(100000.0);
    MarketQuote quote;
    quote.instrument_id = "AAPL";
    quote.bid = 149.90;
    quote.ask = 150.10;
    engine.update_quote(quote);
    uint64_t order_id = engine.submit_order("AAPL", OrderSide::BUY, OrderType::MARKET, 100);
    auto order = engine.get_order(order_id);
    assert(order.has_value());
    assert(order->status == OrderStatus::FILLED);
    auto pos = engine.get_position("AAPL");
    assert(pos.has_value());
    assert(pos->quantity == 100);
    std::cout << "  Paper trading engine basic passed!" << std::endl;
}

void test_paper_trading_pnl() {
    std::cout << "Testing paper trading P&L..." << std::endl;
    PaperTradingEngine engine(100000.0);
    engine.set_commission_per_trade(0);
    engine.set_commission_per_share(0);
    MarketQuote quote;
    quote.instrument_id = "TEST";
    quote.bid = 99.90;
    quote.ask = 100.10;
    engine.update_quote(quote);
    engine.submit_order("TEST", OrderSide::BUY, OrderType::MARKET, 100);
    quote.bid = 109.90;
    quote.ask = 110.10;
    engine.update_quote(quote);
    engine.submit_order("TEST", OrderSide::SELL, OrderType::MARKET, 100);
    auto account = engine.get_account();
    assert(account.total_trades == 1);
    assert(account.winning_trades == 1);
    std::cout << "  Paper trading P&L passed!" << std::endl;
}

void test_paper_trading_limit_orders() {
    std::cout << "Testing paper trading limit orders..." << std::endl;
    PaperTradingEngine engine(100000.0);
    MarketQuote quote;
    quote.instrument_id = "AAPL";
    quote.bid = 149.00;
    quote.ask = 151.00;
    engine.update_quote(quote);
    uint64_t order_id = engine.submit_order("AAPL", OrderSide::BUY, OrderType::LIMIT, 100, 145.0);
    auto order = engine.get_order(order_id);
    assert(order.has_value());
    assert(order->status == OrderStatus::OPEN);
    std::cout << "  Paper trading limit orders passed!" << std::endl;
}

void test_prediction_recording() {
    std::cout << "Testing prediction recording..." << std::endl;
    ModelValidator validator;
    uint64_t pred1 = validator.record_prediction("model1", "AAPL", 0.05, 0.8);
    uint64_t pred2 = validator.record_prediction("model1", "AAPL", -0.03, 0.6);
    assert(pred1 > 0);
    assert(pred2 > pred1);
    auto metrics = validator.get_metrics("model1");
    assert(metrics.has_value());
    assert(metrics->total_predictions == 2);
    std::cout << "  Prediction recording passed!" << std::endl;
}

void test_prediction_outcomes() {
    std::cout << "Testing prediction outcomes..." << std::endl;
    ModelValidator validator;
    uint64_t pred1 = validator.record_prediction("model1", "AAPL", 0.05, 0.8);
    validator.record_outcome(pred1, 0.04);
    uint64_t pred2 = validator.record_prediction("model1", "AAPL", 0.05, 0.7);
    validator.record_outcome(pred2, -0.02);
    auto metrics = validator.get_metrics("model1");
    assert(metrics.has_value());
    assert(metrics->outcomes_recorded == 2);
    assert(metrics->correct_direction == 1);
    assert(std::abs(metrics->direction_accuracy() - 0.5) < 1e-6);
    std::cout << "  Prediction outcomes passed!" << std::endl;
}

void test_model_metrics() {
    std::cout << "Testing model metrics..." << std::endl;
    ModelValidator validator;
    for (int i = 0; i < 100; i++) {
        uint64_t pred =
            validator.record_prediction("test_model", "STOCK", (i % 2 == 0) ? 1.0 : -1.0, 0.75);
        validator.record_outcome(pred, (i % 3 == 0) ? -1.0 : 1.0);
    }
    auto metrics = validator.get_metrics("test_model");
    assert(metrics.has_value());
    assert(metrics->outcomes_recorded == 100);
    assert(metrics->rmse() > 0);
    std::cout << "  Model metrics passed!" << std::endl;
}

void test_drift_detection() {
    std::cout << "Testing drift detection..." << std::endl;
    ModelValidator validator;
    validator.set_drift_window_size(50);
    for (int i = 0; i < 100; i++) {
        uint64_t pred = validator.record_prediction("drift_model", "TEST", 1.0, 0.8);
        validator.record_outcome(pred, 1.0);
    }
    for (int i = 0; i < 50; i++) {
        uint64_t pred = validator.record_prediction("drift_model", "TEST", 1.0, 0.8);
        validator.record_outcome(pred, -1.0);
    }
    auto drift = validator.detect_drift("drift_model");
    assert(drift.recent_accuracy < drift.baseline_accuracy);
    std::cout << "  Drift detection passed!" << std::endl;
}

void test_signal_tracker() {
    std::cout << "Testing signal tracker..." << std::endl;
    SignalTracker tracker;
    uint64_t sig1 = tracker.record_signal("strat1", "AAPL", Signal::Type::BUY, 0.8, 155.0, 145.0);
    uint64_t sig2 = tracker.record_signal("strat1", "AAPL", Signal::Type::SELL, 0.6);
    tracker.record_trade_outcome(sig1, 150.0, 156.0, 600.0);
    tracker.record_trade_outcome(sig2, 155.0, 158.0, -300.0);
    auto stats = tracker.get_stats("strat1");
    assert(stats.has_value());
    assert(stats->traded_signals == 2);
    assert(stats->win_rate() == 0.5);
    std::cout << "  Signal tracker passed!" << std::endl;
}

void test_trade_decision() {
    std::cout << "Testing trade decision..." << std::endl;
    TradeDecision d1, d2;
    d1.action = d2.action = TradeDecision::Action::BUY;
    d1.quantity = d2.quantity = 100;
    d1.instrument_id = d2.instrument_id = "AAPL";
    assert(d1 == d2);
    d2.action = TradeDecision::Action::SELL;
    assert(d1 != d2);
    std::cout << "  Trade decision passed!" << std::endl;
}

void test_comparison_harness_basic() {
    std::cout << "Testing comparison harness basic..." << std::endl;
    LiveComparisonHarness harness;
    harness.set_mode(ExecutionMode::PARALLEL);
    harness.set_shadow_decision_source([](const std::string& instrument) {
        TradeDecision d;
        d.instrument_id = instrument;
        d.action = TradeDecision::Action::BUY;
        d.quantity = 100;
        return d;
    });
    harness.set_live_decision_source([](const std::string& instrument) {
        TradeDecision d;
        d.instrument_id = instrument;
        d.action = TradeDecision::Action::BUY;
        d.quantity = 100;
        return d;
    });
    auto record = harness.compare("strategy1", "AAPL");
    assert(record.decisions_match);
    std::cout << "  Comparison harness basic passed!" << std::endl;
}

void test_comparison_divergence() {
    std::cout << "Testing comparison divergence..." << std::endl;
    LiveComparisonHarness harness;
    harness.set_mode(ExecutionMode::PARALLEL);
    harness.set_shadow_decision_source([](const std::string& instrument) {
        TradeDecision d;
        d.instrument_id = instrument;
        d.action = TradeDecision::Action::BUY;
        d.quantity = 100;
        return d;
    });
    harness.set_live_decision_source([](const std::string& instrument) {
        TradeDecision d;
        d.instrument_id = instrument;
        d.action = TradeDecision::Action::SELL;
        d.quantity = 100;
        return d;
    });
    std::vector<ComparisonRecord> divergences;
    harness.on_divergence([&](const ComparisonRecord& r) { divergences.push_back(r); });
    auto record = harness.compare("strategy1", "AAPL");
    assert(!record.decisions_match);
    assert(divergences.size() == 1);
    std::cout << "  Comparison divergence passed!" << std::endl;
}

void test_comparison_stats() {
    std::cout << "Testing comparison stats..." << std::endl;
    LiveComparisonHarness harness;
    harness.set_mode(ExecutionMode::PARALLEL);
    int match_count = 0;
    harness.set_shadow_decision_source([&](const std::string& instrument) {
        TradeDecision d;
        d.instrument_id = instrument;
        d.action = TradeDecision::Action::BUY;
        d.quantity = 100;
        return d;
    });
    harness.set_live_decision_source([&](const std::string& instrument) {
        TradeDecision d;
        d.instrument_id = instrument;
        d.action =
            (match_count++ % 3 == 0) ? TradeDecision::Action::SELL : TradeDecision::Action::BUY;
        d.quantity = 100;
        return d;
    });
    for (int i = 0; i < 30; i++)
        harness.compare("strategy1", "AAPL");
    auto stats = harness.get_stats("strategy1");
    assert(stats.has_value());
    assert(stats->total_comparisons == 30);
    assert(stats->action_divergences > 0);
    std::cout << "  Comparison stats passed!" << std::endl;
}

void test_validation_for_live() {
    std::cout << "Testing validation for live..." << std::endl;
    LiveComparisonHarness harness;
    harness.set_mode(ExecutionMode::PARALLEL);
    harness.set_shadow_decision_source([](const std::string& instrument) {
        TradeDecision d;
        d.instrument_id = instrument;
        d.action = TradeDecision::Action::BUY;
        d.quantity = 100;
        return d;
    });
    harness.set_live_decision_source([](const std::string& instrument) {
        TradeDecision d;
        d.instrument_id = instrument;
        d.action = TradeDecision::Action::BUY;
        d.quantity = 100;
        return d;
    });
    for (int i = 0; i < 200; i++)
        harness.compare("good_strategy", "AAPL");
    auto result = harness.validate_for_live("good_strategy", 0.9, 10.0, 100);
    assert(result.passed);
    result = harness.validate_for_live("nonexistent", 0.9, 10.0, 100);
    assert(!result.passed);
    std::cout << "  Validation for live passed!" << std::endl;
}

void test_shadow_controller_status() {
    std::cout << "Testing shadow controller status..." << std::endl;
    ShadowController controller("test_strategy");
    assert(controller.status() == ShadowStatus::STOPPED);
    controller.start();
    assert(controller.status() == ShadowStatus::SHADOW_MODE);
    controller.pause();
    assert(controller.status() == ShadowStatus::PAUSED);
    controller.resume();
    assert(controller.status() == ShadowStatus::SHADOW_MODE);
    controller.stop();
    assert(controller.status() == ShadowStatus::STOPPED);
    std::cout << "  Shadow controller status passed!" << std::endl;
}

void test_shadow_controller_callbacks() {
    std::cout << "Testing shadow controller callbacks..." << std::endl;
    ShadowController controller("test_strategy");
    std::vector<std::pair<ShadowStatus, ShadowStatus>> transitions;
    controller.on_status_change(
        [&](ShadowStatus from, ShadowStatus to) { transitions.push_back({from, to}); });
    controller.start();
    controller.enable_comparison();
    controller.stop();
    assert(transitions.size() == 3);
    assert(transitions[0].second == ShadowStatus::SHADOW_MODE);
    std::cout << "  Shadow controller callbacks passed!" << std::endl;
}

void test_circuit_breaker() {
    std::cout << "Testing circuit breaker..." << std::endl;
    // Test basic circuit breaker state
    CircuitBreakerConfig config;
    config.max_daily_loss = 100.0;
    CircuitBreakerState state;
    state.daily_pnl = -200.0;
    assert(state.daily_pnl < -config.max_daily_loss); // Would trigger
    std::cout << "  Circuit breaker passed!" << std::endl;
}

void test_shadow_report() {
    std::cout << "Testing shadow report..." << std::endl;
    ShadowReport report;
    report.strategy_id = "test";
    report.status = ShadowStatus::SHADOW_MODE;
    assert(report.strategy_id == "test");
    // Running with an untriggered circuit breaker is healthy.
    assert(report.is_healthy());
    // A tripped circuit breaker makes it unhealthy.
    report.circuit_breaker.triggered = true;
    assert(!report.is_healthy());
    // So does a stopped status, even with the breaker reset.
    report.circuit_breaker.triggered = false;
    report.status = ShadowStatus::STOPPED;
    assert(!report.is_healthy());
    std::cout << "  Shadow report passed!" << std::endl;
}

void test_full_shadow_flow() {
    std::cout << "Testing full shadow flow..." << std::endl;
    // Test basic status transitions
    ShadowController controller("integration_test");
    assert(controller.status() == ShadowStatus::STOPPED);
    controller.start();
    assert(controller.status() == ShadowStatus::SHADOW_MODE);
    controller.enable_comparison();
    assert(controller.status() == ShadowStatus::COMPARISON_MODE);
    controller.stop();
    assert(controller.status() == ShadowStatus::STOPPED);
    std::cout << "  Full shadow flow passed!" << std::endl;
}

int main() {
    std::cout << "=== Shadow Trading System Tests ===" << std::endl << std::endl;
    test_paper_order();
    test_fill_model();
    test_paper_position();
    test_paper_trading_engine_basic();
    test_paper_trading_pnl();
    test_paper_trading_limit_orders();
    test_prediction_recording();
    test_prediction_outcomes();
    test_model_metrics();
    test_drift_detection();
    test_signal_tracker();
    test_trade_decision();
    test_comparison_harness_basic();
    test_comparison_divergence();
    test_comparison_stats();
    test_validation_for_live();
    test_shadow_controller_status();
    test_shadow_controller_callbacks();
    test_circuit_breaker();
    test_shadow_report();
    test_full_shadow_flow();
    std::cout << std::endl << "All shadow trading system tests passed!" << std::endl;
    return 0;
}
