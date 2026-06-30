/**
 * @file test_pricing.cpp
 * @brief Unit tests for pricing engine and models
 */

#include <trading/pricing/pricing_engine.hpp>
#include <iostream>
#include <cassert>
#include <cmath>

using namespace trading;
using namespace trading::pricing;

void test_greeks_black_scholes() {
    std::cout << "Testing Black-Scholes Greeks..." << std::endl;

    // Test case: Call option
    BSParams params;
    params.S = 100.0;    // Spot
    params.K = 100.0;    // ATM strike
    params.T = 0.25;     // 3 months
    params.r = 0.05;     // 5% rate
    params.q = 0.01;     // 1% dividend
    params.sigma = 0.20; // 20% vol
    params.type = OptionType::CALL;

    Greeks greeks = calculate_bs_greeks(params);

    // Check expected ranges for ATM call
    assert(greeks.price > 0);
    assert(greeks.delta > 0.4 && greeks.delta < 0.6); // ATM delta ~0.5
    assert(greeks.gamma > 0);
    assert(greeks.theta < 0); // Time decay is negative
    assert(greeks.vega > 0);
    assert(greeks.rho > 0); // Call has positive rho

    std::cout << "  Call price: " << greeks.price << std::endl;
    std::cout << "  Delta: " << greeks.delta << std::endl;
    std::cout << "  Gamma: " << greeks.gamma << std::endl;
    std::cout << "  Theta (daily): " << greeks.theta << std::endl;
    std::cout << "  Vega (per 1%): " << greeks.vega << std::endl;

    // Test put option
    params.type = OptionType::PUT;
    Greeks put_greeks = calculate_bs_greeks(params);

    assert(put_greeks.price > 0);
    assert(put_greeks.delta < 0); // Put has negative delta
    assert(put_greeks.gamma > 0); // Gamma same for call/put
    assert(put_greeks.rho < 0);   // Put has negative rho

    // Put-call parity check (approximately)
    double parity_diff = greeks.price - put_greeks.price -
                         params.S * std::exp(-params.q * params.T) +
                         params.K * std::exp(-params.r * params.T);
    assert(std::abs(parity_diff) < 0.01);

    // Zero volatility but time remaining: the payoff is deterministic, so the
    // value is the discounted forward intrinsic, not the raw spot intrinsic.
    BSParams zero_vol;
    zero_vol.S = 105.0;
    zero_vol.K = 100.0;
    zero_vol.T = 0.25;
    zero_vol.r = 0.05;
    zero_vol.q = 0.01;
    zero_vol.sigma = 0.0;
    zero_vol.type = OptionType::CALL;
    Greeks zv = calculate_bs_greeks(zero_vol);
    double zv_expected = 105.0 * std::exp(-0.01 * 0.25) - 100.0 * std::exp(-0.05 * 0.25);
    assert(std::abs(zv.price - zv_expected) < 1e-6); // ~5.98, not the raw intrinsic 5.00
    assert(zv.price > 5.5);

    std::cout << "  Black-Scholes tests passed!" << std::endl;
}

void test_implied_vol() {
    std::cout << "Testing Implied Volatility..." << std::endl;

    // Calculate price at known vol
    double known_vol = 0.25;
    BSParams params{100, 105, 0.5, 0.05, 0.01, known_vol, OptionType::CALL};
    Greeks greeks = calculate_bs_greeks(params);

    // Now back out the IV
    double iv = calculate_implied_vol(greeks.price, params.S, params.K, params.T, params.r,
                                      params.q, params.type);

    assert(!std::isnan(iv));
    assert(std::abs(iv - known_vol) < 0.0001);

    std::cout << "  Original vol: " << known_vol << std::endl;
    std::cout << "  Implied vol: " << iv << std::endl;
    std::cout << "  Implied vol tests passed!" << std::endl;
}

void test_mid_price_model() {
    std::cout << "Testing Mid Price Model..." << std::endl;

    MidPriceModel model;

    // Create a book snapshot
    OrderBookSnapshot book;
    book.instrument = InstrumentId{1};
    book.bid_count = 3;
    book.ask_count = 3;

    // Bids: 99.90, 99.80, 99.70
    book.bids[0] = BookLevel(Price::from_double(99.90), 1000, 5);
    book.bids[1] = BookLevel(Price::from_double(99.80), 2000, 10);
    book.bids[2] = BookLevel(Price::from_double(99.70), 3000, 15);

    // Asks: 100.10, 100.20, 100.30
    book.asks[0] = BookLevel(Price::from_double(100.10), 1000, 5);
    book.asks[1] = BookLevel(Price::from_double(100.20), 2000, 10);
    book.asks[2] = BookLevel(Price::from_double(100.30), 3000, 15);

    book.receive_time = now();

    // This book is quoted on a 10-cent grid, so price it on a 0.10 tick.
    auto result = model.calculate(book, Price::from_double(0.10));

    assert(result.is_valid());
    assert(result.confidence > 0.9);

    // Mid should be around 100.0
    double mid = result.value.to_double();
    assert(mid > 99.90 && mid < 100.10);

    std::cout << "  Theo: " << mid << std::endl;
    std::cout << "  Raw mid: " << result.raw_mid.to_double() << std::endl;
    std::cout << "  Imbalance: " << result.imbalance << std::endl;
    std::cout << "  Spread ticks: " << result.spread_ticks << std::endl;
    std::cout << "  Mid price model tests passed!" << std::endl;
}

void test_etf_model() {
    std::cout << "Testing ETF Model..." << std::endl;

    ETFPricingModel model;

    // Register an ETF with 3 components
    ETFDefinition def;
    def.etf_instrument = InstrumentId{100};
    def.symbol = "TEST_ETF";
    def.divisor = 10.0;
    def.add_component(InstrumentId{1}, 5.0, "COMP1"); // 5 shares
    def.add_component(InstrumentId{2}, 3.0, "COMP2"); // 3 shares
    def.add_component(InstrumentId{3}, 2.0, "COMP3"); // 2 shares

    model.register_etf(def);

    // Update component prices
    OrderBookSnapshot book1;
    book1.instrument = InstrumentId{1};
    book1.bid_count = book1.ask_count = 1;
    book1.bids[0] = BookLevel(Price::from_double(50.0), 1000, 1);
    book1.asks[0] = BookLevel(Price::from_double(50.10), 1000, 1);
    book1.receive_time = now();
    model.update_component(InstrumentId{1}, book1);

    OrderBookSnapshot book2;
    book2.instrument = InstrumentId{2};
    book2.bid_count = book2.ask_count = 1;
    book2.bids[0] = BookLevel(Price::from_double(30.0), 1000, 1);
    book2.asks[0] = BookLevel(Price::from_double(30.10), 1000, 1);
    book2.receive_time = now();
    model.update_component(InstrumentId{2}, book2);

    OrderBookSnapshot book3;
    book3.instrument = InstrumentId{3};
    book3.bid_count = book3.ask_count = 1;
    book3.bids[0] = BookLevel(Price::from_double(20.0), 1000, 1);
    book3.asks[0] = BookLevel(Price::from_double(20.10), 1000, 1);
    book3.receive_time = now();
    model.update_component(InstrumentId{3}, book3);

    // Calculate NAV
    auto nav = model.calculate_nav(InstrumentId{100});

    assert(nav.is_valid());
    assert(nav.components_priced == 3);
    assert(nav.coverage > 0.99);

    double expected_nav = (5 * 50.05 + 3 * 30.05 + 2 * 20.05) / 10.0;
    assert(std::abs(nav.nav.to_double() - expected_nav) < 0.01);

    std::cout << "  NAV: " << nav.nav.to_double() << std::endl;
    std::cout << "  Expected: " << expected_nav << std::endl;
    std::cout << "  Components priced: " << nav.components_priced << std::endl;
    std::cout << "  ETF model tests passed!" << std::endl;
}

void test_options_pricing_model() {
    std::cout << "Testing Options Pricing Model..." << std::endl;

    OptionsPricingModel model;

    // Register an option
    OptionContract contract;
    contract.option_id = InstrumentId{1000};
    contract.underlying_id = InstrumentId{1};
    contract.type = OptionType::CALL;
    contract.strike = 100.0;
    contract.expiry_years = 0.25;
    contract.multiplier = 100.0;
    contract.symbol = "TEST_C100";

    model.register_option(contract);

    // Set underlying price
    model.update_underlying(InstrumentId{1}, Price::from_double(100.0));

    // Set vol surface
    auto& surface = model.get_surface(InstrumentId{1});
    surface.set_atm_reference(100.0, 0.20);

    // Price the option
    auto result = model.price_option(InstrumentId{1000});

    assert(result.is_valid);
    assert(result.theo.to_double() > 0);
    assert(result.implied_vol > 0);

    std::cout << "  Theo: " << result.theo.to_double() << std::endl;
    std::cout << "  IV: " << result.implied_vol << std::endl;
    std::cout << "  Delta: " << result.greeks.delta << std::endl;
    std::cout << "  Options pricing model tests passed!" << std::endl;
}

void test_pricing_engine_integration() {
    std::cout << "Testing Pricing Engine Integration..." << std::endl;

    PricingEngine engine;

    // Register an equity
    InstrumentInfo equity_info;
    equity_info.id = InstrumentId{1};
    equity_info.type = InstrumentType::EQUITY;
    equity_info.symbol = "AAPL";
    equity_info.tick_size = Price::from_double(0.01);
    engine.register_instrument(equity_info);

    // Track theo updates
    int update_count = 0;
    TheoreticalValue last_theo;

    engine.subscribe([&](const TheoreticalValue& theo) {
        update_count++;
        last_theo = theo;
    });

    // Send book update
    OrderBookSnapshot book;
    book.instrument = InstrumentId{1};
    book.bid_count = book.ask_count = 1;
    book.bids[0] = BookLevel(Price::from_double(149.95), 1000, 10);
    book.asks[0] = BookLevel(Price::from_double(150.05), 1000, 10);
    book.receive_time = now();

    engine.on_book_update(InstrumentId{1}, book);

    assert(update_count == 1);
    assert(last_theo.is_valid());
    assert(last_theo.instrument == InstrumentId{1});

    double theo = last_theo.value.to_double();
    assert(theo > 149.95 && theo < 150.05);

    // Check we can retrieve the theo
    auto cached = engine.get_theo(InstrumentId{1});
    assert(cached.has_value());
    assert(cached->value == last_theo.value);

    std::cout << "  Theo: " << theo << std::endl;
    std::cout << "  Updates received: " << update_count << std::endl;
    std::cout << "  Pricing engine integration tests passed!" << std::endl;
}

void test_portfolio_greeks() {
    std::cout << "Testing Portfolio Greeks..." << std::endl;

    PortfolioGreeks portfolio;

    // Add some positions
    BSParams call_params{100, 100, 0.25, 0.05, 0.01, 0.20, OptionType::CALL};
    Greeks call_greeks = calculate_bs_greeks(call_params);

    BSParams put_params{100, 95, 0.25, 0.05, 0.01, 0.22, OptionType::PUT};
    Greeks put_greeks = calculate_bs_greeks(put_params);

    // Long 10 calls, short 5 puts
    portfolio.add_position(call_greeks, 10);
    portfolio.add_position(put_greeks, -5);

    std::cout << "  Portfolio Delta: " << portfolio.delta() << std::endl;
    std::cout << "  Portfolio Gamma: " << portfolio.gamma() << std::endl;
    std::cout << "  Portfolio Vega: " << portfolio.vega() << std::endl;
    std::cout << "  Portfolio Theta: " << portfolio.theta() << std::endl;

    // Estimate P&L for $1 move
    double pnl_1_dollar = portfolio.estimate_pnl_spot_move(1.0);
    std::cout << "  Est P&L for $1 up: " << pnl_1_dollar << std::endl;

    std::cout << "  Portfolio Greeks tests passed!" << std::endl;
}

int main() {
    std::cout << "=== Pricing Engine Tests ===" << std::endl << std::endl;

    test_greeks_black_scholes();
    test_implied_vol();
    test_mid_price_model();
    test_etf_model();
    test_options_pricing_model();
    test_pricing_engine_integration();
    test_portfolio_greeks();

    std::cout << std::endl << "All pricing tests passed!" << std::endl;
    return 0;
}
