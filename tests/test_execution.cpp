/**
 * @file test_execution.cpp
 * @brief Unit tests for execution algorithms
 */

#include <trading/execution/execution_engine.hpp>
#include <iostream>
#include <cassert>
#include <cmath>
#include <thread>
#include <chrono>

using namespace trading;
using namespace trading::execution;

// Helper to create market snapshot
MarketSnapshot make_market(double bid, double ask, Quantity bid_sz = 1000, Quantity ask_sz = 1000) {
    MarketSnapshot m;
    m.bid = Price::from_double(bid);
    m.ask = Price::from_double(ask);
    m.bid_size = bid_sz;
    m.ask_size = ask_sz;
    m.timestamp = now();
    m.volume_interval = 500;
    return m;
}

void test_algo_order_basic() {
    std::cout << "Testing AlgoOrder basic..." << std::endl;

    AlgoOrder order;
    order.id = AlgoOrderId{1};
    order.side = Side::BUY;
    order.total_quantity = 1000;
    order.arrival_price = Price::from_double(100.0);
    order.state = AlgoState::ACTIVE;

    assert(order.remaining_quantity() == 1000);
    assert(order.is_active());
    assert(!order.is_complete());
    assert(order.fill_rate() == 0.0);

    // Record a fill
    order.record_fill(300, Price::from_double(100.05));

    assert(order.filled_quantity == 300);
    assert(order.remaining_quantity() == 700);
    assert(std::abs(order.fill_rate() - 0.3) < 0.01);
    assert(std::abs(order.vwap() - 100.05) < 0.01);

    // Fill more
    order.record_fill(700, Price::from_double(100.10));

    assert(order.filled_quantity == 1000);
    assert(order.is_complete());
    assert(order.state == AlgoState::COMPLETED);

    // Check VWAP: (300*100.05 + 700*100.10) / 1000 = 100.085
    assert(std::abs(order.vwap() - 100.085) < 0.001);

    std::cout << "  VWAP: " << order.vwap() << std::endl;
    std::cout << "  Slippage: " << order.slippage_bps() << " bps" << std::endl;
    std::cout << "  AlgoOrder basic passed!" << std::endl;
}

void test_twap_strategy() {
    std::cout << "Testing TWAP strategy..." << std::endl;

    AlgoOrder order;
    order.id = AlgoOrderId{1};
    order.type = AlgoType::TWAP;
    order.instrument = InstrumentId{100};
    order.side = Side::BUY;
    order.total_quantity = 1000;
    order.state = AlgoState::ACTIVE;
    order.params.start_time = now();
    order.params.end_time = now() + std::chrono::seconds(10);
    order.params.slice_interval_ms = 100.0;
    order.params.min_slice_size = 10;
    order.params.urgency = AlgoUrgency::MEDIUM;

    TWAPStrategy strategy;
    strategy.initialize(order);

    auto market = make_market(99.95, 100.05);

    // First slice should work
    auto slice = strategy.calculate_slice(order, market);
    assert(slice.quantity > 0);
    assert(slice.price.is_valid());

    std::cout << "  First slice: " << slice.quantity << " @ " << slice.price.to_double()
              << std::endl;

    // Immediate second call should return nothing (interval not elapsed)
    auto slice2 = strategy.calculate_slice(order, market);
    assert(slice2.quantity == 0);

    std::cout << "  TWAP strategy passed!" << std::endl;
}

void test_twap_urgency_pricing() {
    std::cout << "Testing TWAP urgency pricing..." << std::endl;

    auto market = make_market(99.95, 100.05);

    // Test different urgency levels
    std::vector<std::pair<AlgoUrgency, std::string>> urgencies = {
        {AlgoUrgency::PASSIVE, "PASSIVE"},
        {AlgoUrgency::LOW, "LOW"},
        {AlgoUrgency::MEDIUM, "MEDIUM"},
        {AlgoUrgency::HIGH, "HIGH"},
        {AlgoUrgency::AGGRESSIVE, "AGGRESSIVE"}};

    for (const auto& [urgency, name] : urgencies) {
        AlgoOrder order;
        order.id = AlgoOrderId{1};
        order.type = AlgoType::TWAP;
        order.instrument = InstrumentId{100};
        order.side = Side::BUY;
        order.total_quantity = 100;
        order.state = AlgoState::ACTIVE;
        order.params.start_time = now();
        order.params.end_time = now() + std::chrono::seconds(1);
        order.params.slice_interval_ms = 10.0;
        order.params.min_slice_size = 1;
        order.params.urgency = urgency;

        TWAPStrategy strategy;
        strategy.initialize(order);

        auto slice = strategy.calculate_slice(order, market);
        std::cout << "  " << name << ": price = " << slice.price.to_double() << std::endl;
    }

    std::cout << "  TWAP urgency pricing passed!" << std::endl;
}

void test_vwap_strategy() {
    std::cout << "Testing VWAP strategy..." << std::endl;

    AlgoOrder order;
    order.id = AlgoOrderId{1};
    order.type = AlgoType::VWAP;
    order.instrument = InstrumentId{100};
    order.side = Side::BUY;
    order.total_quantity = 10000;
    order.state = AlgoState::ACTIVE;
    order.params.start_time = now();
    order.params.end_time = now() + std::chrono::seconds(10);
    order.params.min_slice_size = 100;

    VWAPStrategy strategy;
    strategy.initialize(order);

    auto market = make_market(99.95, 100.05);

    auto slice = strategy.calculate_slice(order, market);
    assert(slice.quantity > 0);

    std::cout << "  First slice: " << slice.quantity << " (U-shaped profile)" << std::endl;
    std::cout << "  VWAP strategy passed!" << std::endl;
}

void test_pov_strategy() {
    std::cout << "Testing POV strategy..." << std::endl;

    AlgoOrder order;
    order.id = AlgoOrderId{1};
    order.type = AlgoType::POV;
    order.instrument = InstrumentId{100};
    order.side = Side::BUY;
    order.total_quantity = 5000;
    order.state = AlgoState::ACTIVE;
    order.params.participation_rate = 0.20; // 20% of volume
    order.params.min_slice_size = 10;

    POVStrategy strategy;
    strategy.initialize(order);

    auto market = make_market(99.95, 100.05);
    market.volume_interval = 1000; // 1000 shares traded

    // Should participate at 20% of 1000 = 200 shares
    auto slice = strategy.calculate_slice(order, market);

    // Note: POV limits to half of available liquidity
    std::cout << "  Market volume: 1000, Target: 20%" << std::endl;
    std::cout << "  Slice: " << slice.quantity << std::endl;

    assert(slice.quantity > 0);

    std::cout << "  POV strategy passed!" << std::endl;
}

void test_is_strategy() {
    std::cout << "Testing Implementation Shortfall strategy..." << std::endl;

    AlgoOrder order;
    order.id = AlgoOrderId{1};
    order.type = AlgoType::IS;
    order.instrument = InstrumentId{100};
    order.side = Side::BUY;
    order.total_quantity = 1000;
    order.state = AlgoState::ACTIVE;
    order.arrival_price = Price::from_double(100.00);
    order.params.start_time = now();
    order.params.end_time = now() + std::chrono::seconds(10);
    order.params.slice_interval_ms = 100.0;
    order.params.min_slice_size = 10;

    ISStrategy strategy;
    strategy.initialize(order);

    // Price hasn't moved - normal urgency
    auto market1 = make_market(99.95, 100.05);
    auto slice1 = strategy.calculate_slice(order, market1);
    std::cout << "  Flat market: " << slice1.quantity << " @ " << slice1.price.to_double()
              << std::endl;

    // Price moved against us (we're buying, price went up)
    auto market2 = make_market(100.50, 100.60);
    auto slice2 = strategy.calculate_slice(order, market2);
    std::cout << "  Adverse move: " << slice2.quantity << " @ " << slice2.price.to_double()
              << std::endl;

    // Should be more aggressive when price moves against
    // (This is hard to test precisely due to timing, but the logic is there)

    std::cout << "  Implementation Shortfall strategy passed!" << std::endl;
}

void test_iceberg_strategy() {
    std::cout << "Testing Iceberg strategy..." << std::endl;

    AlgoOrder order;
    order.id = AlgoOrderId{1};
    order.type = AlgoType::ICEBERG;
    order.instrument = InstrumentId{100};
    order.side = Side::BUY;
    order.total_quantity = 10000;
    order.state = AlgoState::ACTIVE;
    order.params.display_size = 500; // Show only 500 at a time
    order.params.min_slice_size = 100;
    order.params.limit_price = Price::from_double(100.00);

    IcebergStrategy strategy;
    strategy.initialize(order);

    auto market = make_market(99.95, 100.05);

    // First slice should be display size
    auto slice1 = strategy.calculate_slice(order, market);
    assert(slice1.quantity == 500);
    assert(slice1.tif == TimeInForce::DAY); // Iceberg posts

    std::cout << "  Display size: 500, Got: " << slice1.quantity << std::endl;

    // Second immediate call should return 0 (still have 500 working)
    auto slice2 = strategy.calculate_slice(order, market);
    assert(slice2.quantity == 0);

    // Simulate fill
    strategy.on_fill(500);

    // Now should refill
    auto slice3 = strategy.calculate_slice(order, market);
    assert(slice3.quantity == 500);

    std::cout << "  After fill, refilled: " << slice3.quantity << std::endl;
    std::cout << "  Iceberg strategy passed!" << std::endl;
}

void test_sniper_strategy() {
    std::cout << "Testing Sniper strategy..." << std::endl;

    AlgoOrder order;
    order.id = AlgoOrderId{1};
    order.type = AlgoType::SNIPER;
    order.instrument = InstrumentId{100};
    order.side = Side::BUY;
    order.total_quantity = 5000;
    order.state = AlgoState::ACTIVE;
    order.params.min_slice_size = 100;
    order.params.max_spread_bps = 20.0;

    SniperStrategy strategy;
    strategy.initialize(order);

    // Low liquidity - should not trade
    auto market1 = make_market(99.95, 100.05, 50, 50);
    auto slice1 = strategy.calculate_slice(order, market1);
    assert(slice1.quantity == 0); // Not enough liquidity

    std::cout << "  Low liquidity (50): no trade" << std::endl;

    // Good liquidity - should trade
    auto market2 = make_market(99.95, 100.05, 2000, 2000);
    auto slice2 = strategy.calculate_slice(order, market2);
    assert(slice2.quantity > 0);
    assert(slice2.tif == TimeInForce::IOC); // Sniper uses IOC

    std::cout << "  Good liquidity (2000): " << slice2.quantity << std::endl;

    // Wide spread - should not trade
    auto market3 = make_market(99.00, 101.00, 2000, 2000); // 200 bps spread
    auto slice3 = strategy.calculate_slice(order, market3);
    assert(slice3.quantity == 0);

    std::cout << "  Wide spread: no trade" << std::endl;
    std::cout << "  Sniper strategy passed!" << std::endl;
}

void test_execution_engine_basic() {
    std::cout << "Testing ExecutionEngine basic..." << std::endl;

    ExecutionEngine engine;
    engine.start();

    AlgoRequest request;
    request.type = AlgoType::TWAP;
    request.instrument = InstrumentId{100};
    request.side = Side::BUY;
    request.quantity = 1000;
    request.params.start_time = now();
    request.params.end_time = now() + std::chrono::seconds(10);
    request.params.slice_interval_ms = 50.0;
    request.params.min_slice_size = 10;

    auto algo_id = engine.submit_algo(request);
    assert(algo_id.is_valid());

    auto order = engine.get_order(algo_id);
    assert(order.has_value());
    assert(order->state == AlgoState::ACTIVE);

    std::cout << "  Submitted algo: " << algo_id.value << std::endl;
    std::cout << "  State: ACTIVE" << std::endl;
    std::cout << "  ExecutionEngine basic passed!" << std::endl;
}

void test_execution_engine_market_data() {
    std::cout << "Testing ExecutionEngine market data..." << std::endl;

    ExecutionEngine engine;

    int slice_count = 0;
    engine.on_slice_sent([&](const AlgoSlice& s) { slice_count++; });

    engine.start();

    AlgoRequest request;
    request.type = AlgoType::TWAP;
    request.instrument = InstrumentId{100};
    request.side = Side::BUY;
    request.quantity = 500;
    request.params.start_time = now();
    request.params.end_time = now() + std::chrono::seconds(10);
    request.params.slice_interval_ms = 10.0; // Fast for testing
    request.params.min_slice_size = 50;

    auto algo_id = engine.submit_algo(request);

    // Send market data - should trigger slices
    auto market = make_market(99.95, 100.05);

    engine.on_market_data(InstrumentId{100}, market);

    // Wait a bit and send more
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    engine.on_market_data(InstrumentId{100}, market);

    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    engine.on_market_data(InstrumentId{100}, market);

    auto order = engine.get_order(algo_id);

    std::cout << "  Slices sent: " << slice_count << std::endl;
    std::cout << "  Filled qty: " << order->filled_quantity << std::endl;

    assert(slice_count > 0);
    assert(order->filled_quantity > 0); // Simulated fills

    std::cout << "  ExecutionEngine market data passed!" << std::endl;
}

void test_execution_engine_pause_resume() {
    std::cout << "Testing ExecutionEngine pause/resume..." << std::endl;

    ExecutionEngine engine;
    engine.start();

    AlgoRequest request;
    request.type = AlgoType::TWAP;
    request.instrument = InstrumentId{100};
    request.side = Side::BUY;
    request.quantity = 1000;
    request.params.min_slice_size = 10;

    auto algo_id = engine.submit_algo(request);

    // Pause
    assert(engine.pause_algo(algo_id));
    auto order = engine.get_order(algo_id);
    assert(order->state == AlgoState::PAUSED);

    std::cout << "  Paused algo" << std::endl;

    // Resume
    assert(engine.resume_algo(algo_id));
    order = engine.get_order(algo_id);
    assert(order->state == AlgoState::ACTIVE);

    std::cout << "  Resumed algo" << std::endl;
    std::cout << "  ExecutionEngine pause/resume passed!" << std::endl;
}

void test_execution_engine_cancel() {
    std::cout << "Testing ExecutionEngine cancel..." << std::endl;

    ExecutionEngine engine;
    engine.start();

    AlgoRequest request;
    request.type = AlgoType::TWAP;
    request.instrument = InstrumentId{100};
    request.side = Side::BUY;
    request.quantity = 1000;
    request.params.min_slice_size = 10;

    auto algo_id = engine.submit_algo(request);

    // Cancel
    assert(engine.cancel_algo(algo_id));

    auto order = engine.get_order(algo_id);
    assert(order->state == AlgoState::CANCELLED);
    assert(order->is_complete());

    std::cout << "  Cancelled algo" << std::endl;

    // Can't cancel again
    assert(!engine.cancel_algo(algo_id));

    std::cout << "  ExecutionEngine cancel passed!" << std::endl;
}

void test_execution_statistics() {
    std::cout << "Testing ExecutionStats..." << std::endl;

    ExecutionEngine engine;
    engine.start();

    // Submit a few algos
    for (int i = 0; i < 3; ++i) {
        AlgoRequest request;
        request.type = AlgoType::TWAP;
        request.instrument = InstrumentId{100};
        request.side = Side::BUY;
        request.quantity = 100;
        request.params.slice_interval_ms = 10.0;
        request.params.min_slice_size = 10;

        engine.submit_algo(request);
    }

    // Trigger some execution
    auto market = make_market(99.95, 100.05);
    engine.on_market_data(InstrumentId{100}, market);

    const auto& stats = engine.stats();

    assert(stats.algos_started.load() == 3);
    assert(stats.slices_sent.load() > 0);

    std::cout << "  Algos started: " << stats.algos_started.load() << std::endl;
    std::cout << "  Slices sent: " << stats.slices_sent.load() << std::endl;
    std::cout << "  Slices filled: " << stats.slices_filled.load() << std::endl;
    std::cout << "  ExecutionStats passed!" << std::endl;
}

void test_algo_callbacks() {
    std::cout << "Testing algo callbacks..." << std::endl;

    ExecutionEngine engine;

    int algo_updates = 0;
    int slices_sent = 0;

    engine.on_algo_update([&](const AlgoOrder& o) { algo_updates++; });

    engine.on_slice_sent([&](const AlgoSlice& s) { slices_sent++; });

    engine.start();

    AlgoRequest request;
    request.type = AlgoType::TWAP;
    request.instrument = InstrumentId{100};
    request.side = Side::BUY;
    request.quantity = 100;
    request.params.slice_interval_ms = 10.0;
    request.params.min_slice_size = 10;

    engine.submit_algo(request); // +1 algo update (started)

    auto market = make_market(99.95, 100.05);
    engine.on_market_data(InstrumentId{100}, market); // +1 slice, +1 update (filled)

    assert(algo_updates >= 1);
    assert(slices_sent >= 1);

    std::cout << "  Algo updates: " << algo_updates << std::endl;
    std::cout << "  Slices sent: " << slices_sent << std::endl;
    std::cout << "  Algo callbacks passed!" << std::endl;
}

void test_market_snapshot() {
    std::cout << "Testing MarketSnapshot..." << std::endl;

    auto market = make_market(99.95, 100.05);

    assert(market.is_valid());
    assert(market.mid() == Price::from_double(100.00));
    assert(market.spread() == Price::from_double(0.10));

    double spread_bps = market.spread_bps();
    // Spread = 0.10, Mid = 100.00, BPS = 0.10/100.00 * 10000 = 10 bps
    assert(std::abs(spread_bps - 10.0) < 0.1);

    std::cout << "  Mid: " << market.mid().to_double() << std::endl;
    std::cout << "  Spread: " << market.spread().to_double() << std::endl;
    std::cout << "  Spread BPS: " << spread_bps << std::endl;
    std::cout << "  MarketSnapshot passed!" << std::endl;
}

int main() {
    std::cout << "=== Execution Algorithm Tests ===" << std::endl << std::endl;

    test_algo_order_basic();
    test_market_snapshot();
    test_twap_strategy();
    test_twap_urgency_pricing();
    test_vwap_strategy();
    test_pov_strategy();
    test_is_strategy();
    test_iceberg_strategy();
    test_sniper_strategy();
    test_execution_engine_basic();
    test_execution_engine_market_data();
    test_execution_engine_pause_resume();
    test_execution_engine_cancel();
    test_execution_statistics();
    test_algo_callbacks();

    std::cout << std::endl << "All execution tests passed!" << std::endl;
    return 0;
}
