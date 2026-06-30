/**
 * @file test_hedging.cpp
 * @brief Unit tests for hedging engine
 */

#include <trading/hedging/hedging_engine.hpp>
#include <iostream>
#include <cassert>
#include <cmath>

using namespace trading;
using namespace trading::hedging;

void test_exposure_basic() {
    std::cout << "Testing Exposure basic operations..." << std::endl;

    Exposure exp1;
    exp1.delta = 100.0;
    exp1.gamma = 5.0;
    exp1.vega = 50.0;
    exp1.net_position = 100;

    Exposure exp2;
    exp2.delta = 50.0;
    exp2.gamma = 2.5;
    exp2.vega = 25.0;
    exp2.net_position = 50;

    // Test addition
    Exposure combined = exp1 + exp2;
    assert(combined.delta == 150.0);
    assert(combined.gamma == 7.5);
    assert(combined.vega == 75.0);
    assert(combined.net_position == 150);

    // Test negation
    Exposure neg = -exp1;
    assert(neg.delta == -100.0);
    assert(neg.net_position == -100);

    std::cout << "  Combined delta: " << combined.delta << std::endl;
    std::cout << "  Exposure operations passed!" << std::endl;
}

void test_exposure_dollar_greeks() {
    std::cout << "Testing Exposure dollar Greeks..." << std::endl;

    Exposure exp;
    exp.delta = 100.0; // 100 delta
    exp.gamma = 5.0;   // 5 gamma
    exp.underlying_price = Price::from_double(50.0);

    exp.compute_dollar_greeks();

    // Dollar delta = delta * price = 100 * 50 = 5000
    assert(std::abs(exp.dollar_delta - 5000.0) < 0.01);

    std::cout << "  Dollar delta: " << exp.dollar_delta << std::endl;
    std::cout << "  Dollar gamma: " << exp.dollar_gamma << std::endl;
    std::cout << "  Dollar Greeks passed!" << std::endl;
}

void test_hedge_target() {
    std::cout << "Testing HedgeTarget..." << std::endl;

    HedgeTarget target;
    target.target_delta = 0.0;
    target.delta_tolerance = 100.0;
    target.max_delta = 500.0;

    // Within tolerance
    assert(target.delta_in_tolerance(50.0));
    assert(target.delta_in_tolerance(-50.0));

    // Outside tolerance
    assert(!target.delta_in_tolerance(150.0));

    // Within limit
    assert(!target.delta_exceeds_limit(400.0));

    // Exceeds limit
    assert(target.delta_exceeds_limit(600.0));

    std::cout << "  HedgeTarget tests passed!" << std::endl;
}

void test_hedge_instrument() {
    std::cout << "Testing HedgeInstrument..." << std::endl;

    HedgeInstrument inst;
    inst.id = InstrumentId{1};
    inst.delta_per_unit = 1.0; // Stock
    inst.round_lot = 100;
    inst.max_size = 10000;

    // Need to hedge 500 delta (sell 500 shares)
    SignedQuantity qty = inst.units_for_delta(500.0);
    assert(qty == -500);

    // Need to hedge -300 delta (buy 300 shares)
    qty = inst.units_for_delta(-300.0);
    assert(qty == 300);

    // Test rounding
    qty = inst.units_for_delta(250.0);
    assert(qty == -300 || qty == -200); // Should round to lot size

    std::cout << "  Qty for 500 delta hedge: " << inst.units_for_delta(500.0) << std::endl;
    std::cout << "  HedgeInstrument tests passed!" << std::endl;
}

void test_hedge_state() {
    std::cout << "Testing HedgeState..." << std::endl;

    HedgeState state;
    state.underlying = InstrumentId{1};
    state.mode = HedgeMode::DELTA_ONLY;
    state.hedging_enabled = true;

    state.target.target_delta = 0.0;
    state.target.delta_tolerance = 100.0;
    state.target.max_delta = 500.0;

    // Within tolerance - no hedge needed
    state.current_exposure.delta = 50.0;
    assert(!state.needs_hedge());

    // Outside tolerance - needs hedge
    state.current_exposure.delta = 200.0;
    assert(state.needs_hedge());

    // Check urgency
    state.current_exposure.delta = 100.0;
    assert(state.get_urgency() == HedgeUrgency::LOW);

    state.current_exposure.delta = 400.0;
    assert(state.get_urgency() == HedgeUrgency::MEDIUM ||
           state.get_urgency() == HedgeUrgency::HIGH);

    state.current_exposure.delta = 600.0; // Exceeds limit
    assert(state.get_urgency() == HedgeUrgency::CRITICAL);

    std::cout << "  HedgeState tests passed!" << std::endl;
}

void test_hedge_calculator_basic() {
    std::cout << "Testing HedgeCalculator basic..." << std::endl;

    HedgeCalculator calc;

    // Add a hedge instrument (stock)
    HedgeInstrument stock;
    stock.id = InstrumentId{1};
    stock.symbol = "AAPL";
    stock.hedges_delta = true;
    stock.delta_per_unit = 1.0;
    stock.min_size = 1;
    stock.max_size = 10000;
    stock.round_lot = 1;
    stock.tick_size = Price::from_double(0.01);
    stock.priority = 0;

    calc.add_hedge_instrument(stock);

    // Create state with long delta exposure
    HedgeState state;
    state.underlying = InstrumentId{1};
    state.mode = HedgeMode::DELTA_ONLY;
    state.hedging_enabled = true;
    state.target.target_delta = 0.0;
    state.target.delta_tolerance = 50.0;
    state.target.max_delta = 1000.0;

    state.current_exposure.delta = 300.0; // Long 300 delta
    state.current_exposure.underlying_price = Price::from_double(150.0);

    // Create a book for pricing
    OrderBookSnapshot book;
    book.instrument = InstrumentId{1};
    book.bid_count = book.ask_count = 1;
    book.bids[0] = BookLevel(Price::from_double(149.95), 1000, 5);
    book.asks[0] = BookLevel(Price::from_double(150.05), 1000, 5);

    // Calculate hedge
    HedgeDecision decision = calc.calculate(state, book);

    assert(decision.should_hedge);
    assert(!decision.orders.empty());

    // Should be selling to reduce delta
    assert(decision.orders[0].side == Side::SELL);
    assert(decision.orders[0].quantity > 0);

    std::cout << "  Decision: " << (decision.should_hedge ? "HEDGE" : "NO HEDGE") << std::endl;
    std::cout << "  Orders: " << decision.orders.size() << std::endl;
    if (!decision.orders.empty()) {
        std::cout << "  First order: " << (decision.orders[0].side == Side::BUY ? "BUY" : "SELL")
                  << " " << decision.orders[0].quantity << " @ "
                  << decision.orders[0].price.to_double() << std::endl;
    }

    std::cout << "  HedgeCalculator basic tests passed!" << std::endl;
}

void test_hedge_calculator_no_hedge_needed() {
    std::cout << "Testing HedgeCalculator no hedge needed..." << std::endl;

    HedgeCalculator calc;

    HedgeInstrument stock;
    stock.id = InstrumentId{1};
    stock.hedges_delta = true;
    stock.delta_per_unit = 1.0;
    calc.add_hedge_instrument(stock);

    HedgeState state;
    state.underlying = InstrumentId{1};
    state.mode = HedgeMode::DELTA_ONLY;
    state.hedging_enabled = true;
    state.target.target_delta = 0.0;
    state.target.delta_tolerance = 100.0;

    // Within tolerance
    state.current_exposure.delta = 50.0;

    OrderBookSnapshot book;
    HedgeDecision decision = calc.calculate(state, book);

    assert(!decision.should_hedge);
    assert(decision.orders.empty());

    std::cout << "  No hedge needed (within tolerance) passed!" << std::endl;
}

void test_hedging_engine_basic() {
    std::cout << "Testing HedgingEngine basic..." << std::endl;

    HedgingEngine engine;

    // Configure an underlying
    HedgeTarget target;
    target.target_delta = 0.0;
    target.delta_tolerance = 50.0;
    target.max_delta = 500.0;

    engine.configure_underlying(InstrumentId{1}, target, HedgeMode::DELTA_ONLY);

    // Add hedge instrument
    HedgeInstrument stock;
    stock.id = InstrumentId{1};
    stock.hedges_delta = true;
    stock.delta_per_unit = 1.0;
    stock.min_size = 1;
    stock.round_lot = 1;

    engine.add_hedge_instrument(stock);

    // Track hedges
    int hedge_count = 0;
    HedgeDecision last_decision;

    engine.on_hedge([&](const HedgeDecision& d) {
        hedge_count++;
        last_decision = d;
    });

    engine.start();
    assert(engine.is_enabled());

    // Update position - within tolerance (no hedge)
    engine.update_position(InstrumentId{1}, InstrumentId{1}, 30, Price::from_double(150.0));

    // Check exposure
    auto exposure = engine.get_exposure(InstrumentId{1});
    assert(exposure.has_value());
    assert(exposure->delta == 30.0);

    std::cout << "  Exposure delta: " << exposure->delta << std::endl;
    std::cout << "  Hedge callbacks: " << hedge_count << std::endl;

    engine.stop();

    std::cout << "  HedgingEngine basic passed!" << std::endl;
}

void test_hedging_engine_triggers_hedge() {
    std::cout << "Testing HedgingEngine triggers hedge..." << std::endl;

    HedgingEngine::Config config;
    config.auto_hedge = true;
    config.min_hedge_interval_ms = 0; // No delay for testing

    HedgingEngine engine(nullptr, config);

    HedgeTarget target;
    target.target_delta = 0.0;
    target.delta_tolerance = 50.0;
    target.max_delta = 500.0;

    engine.configure_underlying(InstrumentId{1}, target, HedgeMode::DELTA_ONLY);

    HedgeInstrument stock;
    stock.id = InstrumentId{1};
    stock.hedges_delta = true;
    stock.delta_per_unit = 1.0;
    stock.min_size = 1;
    stock.round_lot = 1;

    engine.add_hedge_instrument(stock);

    int hedge_count = 0;
    HedgeDecision captured;
    engine.on_hedge([&](const HedgeDecision& d) {
        hedge_count++;
        captured = d;
        std::cout << "  Hedge triggered: " << d.reason << std::endl;
    });

    engine.start();

    // Update position - outside tolerance (should trigger hedge)
    engine.update_position(InstrumentId{1}, InstrumentId{1}, 200, Price::from_double(150.0));

    // Should have triggered a hedge
    assert(hedge_count > 0);
    // The engine must price the hedge off the underlying price it was given
    // (regression: an empty book produced price-0 market orders).
    assert(!captured.orders.empty());
    assert(captured.orders[0].side == Side::SELL); // long 200 delta -> sell to hedge
    assert(captured.orders[0].price.is_valid());   // real limit price, not 0

    std::cout << "  Hedges triggered: " << hedge_count << std::endl;
    std::cout << "  HedgingEngine triggers hedge passed!" << std::endl;
}

void test_hedging_engine_exposure_updates() {
    std::cout << "Testing HedgingEngine exposure updates..." << std::endl;

    HedgingEngine engine;

    HedgeTarget target;
    target.delta_tolerance = 100.0;
    engine.configure_underlying(InstrumentId{1}, target);

    engine.start();

    // Track exposure changes
    int exposure_updates = 0;
    Exposure last_exposure;

    engine.on_exposure_change([&](InstrumentId id, const Exposure& exp) {
        exposure_updates++;
        last_exposure = exp;
    });

    // Update multiple times
    engine.update_position(InstrumentId{1}, InstrumentId{1}, 100, Price::from_double(50.0));
    engine.update_position(InstrumentId{1}, InstrumentId{1}, 150, Price::from_double(51.0));
    engine.update_position(InstrumentId{1}, InstrumentId{1}, 200, Price::from_double(52.0));

    assert(exposure_updates == 3);
    assert(last_exposure.net_position == 200);
    assert(last_exposure.delta == 200.0);

    std::cout << "  Exposure updates: " << exposure_updates << std::endl;
    std::cout << "  Final position: " << last_exposure.net_position << std::endl;
    std::cout << "  Exposure updates passed!" << std::endl;
}

void test_hedging_engine_greeks_update() {
    std::cout << "Testing HedgingEngine Greeks update..." << std::endl;

    HedgingEngine engine;

    HedgeTarget target;
    target.delta_tolerance = 50.0;
    engine.configure_underlying(InstrumentId{1}, target, HedgeMode::FULL_GREEKS);

    engine.start();

    // Create portfolio Greeks
    pricing::PortfolioGreeks greeks;

    // Simulate some option positions
    pricing::BSParams params{100, 100, 0.25, 0.05, 0.01, 0.20, pricing::OptionType::CALL};
    auto call_greeks = pricing::calculate_bs_greeks(params);
    greeks.add_position(call_greeks, 10); // Long 10 calls

    // Update engine with Greeks
    engine.update_greeks(InstrumentId{1}, greeks, Price::from_double(100.0));

    auto exposure = engine.get_exposure(InstrumentId{1});
    assert(exposure.has_value());

    std::cout << "  Options delta: " << exposure->delta << std::endl;
    std::cout << "  Options gamma: " << exposure->gamma << std::endl;
    std::cout << "  Options vega: " << exposure->vega << std::endl;

    assert(exposure->delta > 0); // Calls have positive delta
    assert(exposure->gamma > 0); // Long options have positive gamma

    std::cout << "  Greeks update passed!" << std::endl;
}

void test_hedging_statistics() {
    std::cout << "Testing HedgingStats..." << std::endl;

    HedgingEngine::Config config;
    config.min_hedge_interval_ms = 0;
    HedgingEngine engine(nullptr, config);

    HedgeTarget target;
    target.delta_tolerance = 10.0; // Tight tolerance
    engine.configure_underlying(InstrumentId{1}, target);

    HedgeInstrument stock;
    stock.id = InstrumentId{1};
    stock.hedges_delta = true;
    stock.delta_per_unit = 1.0;
    stock.min_size = 1;
    engine.add_hedge_instrument(stock);

    engine.start();

    // Generate some activity
    for (int i = 0; i < 5; ++i) {
        engine.update_position(InstrumentId{1}, InstrumentId{1}, i * 50, Price::from_double(100.0));
    }

    const auto& stats = engine.stats();

    std::cout << "  Exposure updates: " << stats.exposure_updates.load() << std::endl;
    std::cout << "  Hedge checks: " << stats.hedge_checks.load() << std::endl;
    std::cout << "  Hedges triggered: " << stats.hedges_triggered.load() << std::endl;

    assert(stats.exposure_updates.load() == 5);
    assert(stats.hedge_checks.load() >= 5);

    std::cout << "  Statistics passed!" << std::endl;
}

void test_total_exposure() {
    std::cout << "Testing total exposure aggregation..." << std::endl;

    HedgingEngine engine;

    HedgeTarget target;
    target.delta_tolerance = 100.0;

    // Configure multiple underlyings
    engine.configure_underlying(InstrumentId{1}, target);
    engine.configure_underlying(InstrumentId{2}, target);
    engine.configure_underlying(InstrumentId{3}, target);

    engine.start();

    // Update positions
    engine.update_position(InstrumentId{1}, InstrumentId{1}, 100, Price::from_double(50.0));
    engine.update_position(InstrumentId{2}, InstrumentId{2}, 200, Price::from_double(75.0));
    engine.update_position(InstrumentId{3}, InstrumentId{3}, -50, Price::from_double(100.0));

    // Get total exposure
    Exposure total = engine.get_total_exposure();

    assert(total.net_position == 250); // 100 + 200 - 50
    assert(total.delta == 250.0);

    std::cout << "  Total position: " << total.net_position << std::endl;
    std::cout << "  Total delta: " << total.delta << std::endl;
    std::cout << "  Total notional: " << total.notional << std::endl;
    std::cout << "  Total exposure aggregation passed!" << std::endl;
}

int main() {
    std::cout << "=== Hedging Engine Tests ===" << std::endl << std::endl;

    test_exposure_basic();
    test_exposure_dollar_greeks();
    test_hedge_target();
    test_hedge_instrument();
    test_hedge_state();
    test_hedge_calculator_basic();
    test_hedge_calculator_no_hedge_needed();
    test_hedging_engine_basic();
    test_hedging_engine_triggers_hedge();
    test_hedging_engine_exposure_updates();
    test_hedging_engine_greeks_update();
    test_hedging_statistics();
    test_total_exposure();

    std::cout << std::endl << "All hedging tests passed!" << std::endl;
    return 0;
}
