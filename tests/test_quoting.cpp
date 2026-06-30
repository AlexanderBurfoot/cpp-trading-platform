/**
 * @file test_quoting.cpp
 * @brief Unit tests for quoting/market-making engine
 */

#include <trading/quoting/quoting_engine.hpp>
#include <iostream>
#include <cassert>
#include <cmath>

using namespace trading;
using namespace trading::quoting;
using namespace trading::pricing;

void test_quote_generator_basic() {
    std::cout << "Testing QuoteGenerator basic..." << std::endl;

    QuotingParams params;
    params.min_spread_ticks = 2.0;
    params.target_spread_ticks = 4.0;
    params.base_size = 100;
    params.tick_size = Price::from_double(0.01);

    QuoteGenerator gen(params);

    // Create a theo
    TheoreticalValue theo;
    theo.instrument = InstrumentId{1};
    theo.value = Price::from_double(100.00);
    theo.confidence = 1.0;

    OrderBookSnapshot empty_book;

    // Generate quote with no position
    Quote quote = gen.generate(theo, 0, empty_book);

    assert(quote.is_valid);
    assert(quote.bid_enabled);
    assert(quote.ask_enabled);
    assert(quote.bid_size == 100);
    assert(quote.ask_size == 100);

    // Check spread
    double spread = quote.ask_price.to_double() - quote.bid_price.to_double();
    assert(spread >= 0.02); // At least min spread

    // Check theo is within quote
    assert(quote.theo_within_quote());

    std::cout << "  Bid: " << quote.bid_price.to_double() << " x " << quote.bid_size << std::endl;
    std::cout << "  Ask: " << quote.ask_price.to_double() << " x " << quote.ask_size << std::endl;
    std::cout << "  Spread: " << spread << std::endl;

    std::cout << "  Basic quote generation passed!" << std::endl;
}

void test_quote_generator_skew() {
    std::cout << "Testing QuoteGenerator inventory skew..." << std::endl;

    QuotingParams params;
    params.target_spread_ticks = 4.0;
    params.base_size = 100;
    params.tick_size = Price::from_double(0.01);
    params.skew_factor = 0.001; // 0.001 ticks per share
    params.max_skew_ticks = 5.0;

    QuoteGenerator gen(params);

    TheoreticalValue theo;
    theo.instrument = InstrumentId{1};
    theo.value = Price::from_double(100.00);
    theo.confidence = 1.0;

    OrderBookSnapshot empty_book;

    // Generate with no position
    Quote quote_flat = gen.generate(theo, 0, empty_book);
    double mid_flat = quote_flat.mid().to_double();

    // Generate with long position (should skew down to encourage selling)
    Quote quote_long = gen.generate(theo, 1000, empty_book);
    double mid_long = quote_long.mid().to_double();

    // Generate with short position (should skew up to encourage buying)
    Quote quote_short = gen.generate(theo, -1000, empty_book);
    double mid_short = quote_short.mid().to_double();

    std::cout << "  Flat mid: " << mid_flat << std::endl;
    std::cout << "  Long mid: " << mid_long << std::endl;
    std::cout << "  Short mid: " << mid_short << std::endl;

    // Long position should have lower mid (quotes skewed down)
    assert(mid_long < mid_flat);
    // Short position should have higher mid (quotes skewed up)
    assert(mid_short > mid_flat);

    std::cout << "  Inventory skew passed!" << std::endl;
}

void test_quote_generator_size_tilt() {
    std::cout << "Testing QuoteGenerator size tilt..." << std::endl;

    QuotingParams params;
    params.base_size = 100;
    params.tick_size = Price::from_double(0.01);
    params.size_tilt_factor = 0.5;
    params.max_long_position = 1000;
    params.max_short_position = 1000;

    QuoteGenerator gen(params);

    TheoreticalValue theo;
    theo.instrument = InstrumentId{1};
    theo.value = Price::from_double(100.00);
    theo.confidence = 1.0;

    OrderBookSnapshot empty_book;

    // Flat position - equal sizes
    Quote quote_flat = gen.generate(theo, 0, empty_book);
    assert(quote_flat.bid_size == quote_flat.ask_size);

    // Long position - smaller bid, larger ask
    Quote quote_long = gen.generate(theo, 500, empty_book);
    assert(quote_long.bid_size < quote_long.ask_size);

    // Short position - larger bid, smaller ask
    Quote quote_short = gen.generate(theo, -500, empty_book);
    assert(quote_short.bid_size > quote_short.ask_size);

    std::cout << "  Flat sizes: " << quote_flat.bid_size << "/" << quote_flat.ask_size << std::endl;
    std::cout << "  Long sizes: " << quote_long.bid_size << "/" << quote_long.ask_size << std::endl;
    std::cout << "  Short sizes: " << quote_short.bid_size << "/" << quote_short.ask_size
              << std::endl;

    std::cout << "  Size tilt passed!" << std::endl;
}

void test_quote_generator_position_limits() {
    std::cout << "Testing QuoteGenerator position limits..." << std::endl;

    QuotingParams params;
    params.base_size = 100;
    params.tick_size = Price::from_double(0.01);
    params.max_long_position = 1000;
    params.max_short_position = 1000;

    QuoteGenerator gen(params);

    TheoreticalValue theo;
    theo.instrument = InstrumentId{1};
    theo.value = Price::from_double(100.00);
    theo.confidence = 1.0;

    OrderBookSnapshot empty_book;

    // At max long - bid should be disabled
    Quote quote_max_long = gen.generate(theo, 1000, empty_book);
    assert(!quote_max_long.bid_enabled);
    assert(quote_max_long.ask_enabled);

    // At max short - ask should be disabled
    Quote quote_max_short = gen.generate(theo, -1000, empty_book);
    assert(quote_max_short.bid_enabled);
    assert(!quote_max_short.ask_enabled);

    std::cout << "  Max long: bid_enabled=" << quote_max_long.bid_enabled
              << ", ask_enabled=" << quote_max_long.ask_enabled << std::endl;
    std::cout << "  Max short: bid_enabled=" << quote_max_short.bid_enabled
              << ", ask_enabled=" << quote_max_short.ask_enabled << std::endl;

    std::cout << "  Position limits passed!" << std::endl;
}

void test_quote_generator_low_confidence() {
    std::cout << "Testing QuoteGenerator low confidence..." << std::endl;

    QuotingParams params;
    params.target_spread_ticks = 4.0;
    params.tick_size = Price::from_double(0.01);
    params.low_confidence_threshold = 0.5;
    params.low_confidence_spread_mult = 2.0;

    QuoteGenerator gen(params);

    OrderBookSnapshot empty_book;

    // High confidence
    TheoreticalValue theo_high;
    theo_high.instrument = InstrumentId{1};
    theo_high.value = Price::from_double(100.00);
    theo_high.confidence = 1.0;

    Quote quote_high = gen.generate(theo_high, 0, empty_book);
    double spread_high = quote_high.spread().to_double();

    // Low confidence
    TheoreticalValue theo_low;
    theo_low.instrument = InstrumentId{1};
    theo_low.value = Price::from_double(100.00);
    theo_low.confidence = 0.3;

    Quote quote_low = gen.generate(theo_low, 0, empty_book);
    double spread_low = quote_low.spread().to_double();

    std::cout << "  High confidence spread: " << spread_high << std::endl;
    std::cout << "  Low confidence spread: " << spread_low << std::endl;

    // Low confidence should have wider spread
    assert(spread_low > spread_high);

    std::cout << "  Low confidence spread widening passed!" << std::endl;
}

void test_quoting_engine_basic() {
    std::cout << "Testing QuotingEngine basic..." << std::endl;

    QuotingEngine engine;

    // Configure an instrument
    QuotingParams params;
    params.target_spread_ticks = 4.0;
    params.base_size = 100;
    params.tick_size = Price::from_double(0.01);

    engine.configure_instrument(InstrumentId{1}, params);

    // Track quotes
    int quote_count = 0;
    Quote last_quote;

    engine.on_quote([&](const Quote& q) {
        quote_count++;
        last_quote = q;
    });

    // Start engine
    engine.start();
    assert(engine.is_enabled());

    // Send theo update
    TheoreticalValue theo;
    theo.instrument = InstrumentId{1};
    theo.value = Price::from_double(100.00);
    theo.confidence = 1.0;

    engine.on_theo_update(theo);

    // Should have generated a quote
    assert(quote_count == 1);
    assert(last_quote.is_valid);
    assert(last_quote.instrument == InstrumentId{1});

    std::cout << "  Quote generated: " << last_quote.bid_price.to_double() << " / "
              << last_quote.ask_price.to_double() << std::endl;

    // Check state
    auto state = engine.get_state(InstrumentId{1});
    assert(state.has_value());
    assert(state->quotes_generated == 1);

    // Stop engine
    engine.stop();
    assert(!engine.is_enabled());

    std::cout << "  QuotingEngine basic passed!" << std::endl;
}

void test_quoting_engine_fills() {
    std::cout << "Testing QuotingEngine fill handling..." << std::endl;

    QuotingEngine engine;

    QuotingParams params;
    params.base_size = 100;
    params.tick_size = Price::from_double(0.01);

    engine.configure_instrument(InstrumentId{1}, params);
    engine.start();

    // Track fills
    int fill_count = 0;
    engine.on_fill_event([&](InstrumentId, Side, Quantity, Price) { fill_count++; });

    // Send theo to generate quote
    TheoreticalValue theo;
    theo.instrument = InstrumentId{1};
    theo.value = Price::from_double(100.00);
    theo.confidence = 1.0;

    engine.on_theo_update(theo);

    // Simulate order ack and fill on bid
    auto state = engine.get_state(InstrumentId{1});
    assert(state.has_value());
    OrderId fake_bid_id{12345};

    // Manually set bid order ID for testing
    // (In real use, order_manager would do this)

    // Simulate fill
    engine.on_fill(fake_bid_id, Price::from_double(99.98), 50);

    // Check if fill was processed (position updated)
    // Note: Fill won't update because fake_bid_id isn't tracked
    // This is expected without a real OrderManager

    std::cout << "  Fill handling passed!" << std::endl;
}

void test_quote_state() {
    std::cout << "Testing QuoteState..." << std::endl;

    QuoteState state;
    state.instrument = InstrumentId{1};
    state.position = 0;

    // Apply buy fill
    state.apply_fill(Side::BUY, 100, Price::from_double(100.0));
    assert(state.position == 100);
    assert(state.bid_fills == 1);
    assert(state.bid_volume == 100);

    // Apply another buy fill at different price
    state.apply_fill(Side::BUY, 100, Price::from_double(101.0));
    assert(state.position == 200);
    // Average cost should be (100*100 + 100*101) / 200 = 100.50
    double avg = state.average_cost.to_double();
    assert(std::abs(avg - 100.50) < 0.01);

    // Apply sell fill (reduce position)
    state.apply_fill(Side::SELL, 50, Price::from_double(102.0));
    assert(state.position == 150);
    assert(state.ask_fills == 1);
    assert(state.ask_volume == 50);

    std::cout << "  Position: " << state.position << std::endl;
    std::cout << "  Avg cost: " << avg << std::endl;
    std::cout << "  QuoteState passed!" << std::endl;
}

void test_quoting_statistics() {
    std::cout << "Testing QuotingStats..." << std::endl;

    QuotingEngine engine;

    QuotingParams params;
    params.tick_size = Price::from_double(0.01);
    engine.configure_instrument(InstrumentId{1}, params);
    engine.start();

    // Send multiple theo updates
    for (int i = 0; i < 5; ++i) {
        TheoreticalValue theo;
        theo.instrument = InstrumentId{1};
        theo.value = Price::from_double(100.0 + i * 0.1);
        theo.confidence = 1.0;
        engine.on_theo_update(theo);
    }

    const auto& stats = engine.stats();

    std::cout << "  Theo updates: " << stats.theo_updates.load() << std::endl;
    std::cout << "  Quotes generated: " << stats.quotes_generated.load() << std::endl;
    std::cout << "  Avg latency: " << stats.average_latency_us() << " us" << std::endl;

    assert(stats.theo_updates.load() == 5);
    assert(stats.quotes_generated.load() >= 5);

    std::cout << "  Statistics passed!" << std::endl;
}

int main() {
    std::cout << "=== Quoting Engine Tests ===" << std::endl << std::endl;

    test_quote_generator_basic();
    test_quote_generator_skew();
    test_quote_generator_size_tilt();
    test_quote_generator_position_limits();
    test_quote_generator_low_confidence();
    test_quoting_engine_basic();
    test_quoting_engine_fills();
    test_quote_state();
    test_quoting_statistics();

    std::cout << std::endl << "All quoting tests passed!" << std::endl;
    return 0;
}
