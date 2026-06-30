/**
 * @file test_routing.cpp
 * @brief Unit tests for smart order router
 */

#include <trading/routing/smart_order_router.hpp>
#include <iostream>
#include <cassert>
#include <cmath>

using namespace trading;
using namespace trading::routing;

// Helper to create a test venue config
VenueConfig make_venue(uint16_t id, const std::string& name, double take_fee = 0.003,
                       double make_rebate = 0.002, bool is_dark = false) {
    VenueConfig cfg;
    cfg.id = RoutingVenueId{id};
    cfg.name = name;
    cfg.mic = name;
    cfg.type = is_dark ? VenueType::ATS : VenueType::EXCHANGE;
    cfg.features.is_dark = is_dark;
    cfg.fees.take_fee = take_fee;
    cfg.fees.make_rebate = make_rebate;
    cfg.avg_latency_us = 100.0;
    cfg.fill_rate = 0.8;
    cfg.is_enabled = true;
    cfg.priority = id;
    return cfg;
}

void test_venue_manager_basic() {
    std::cout << "Testing VenueManager basic..." << std::endl;

    VenueManager vm;

    // Add venues
    vm.add_venue(make_venue(1, "NYSE"));
    vm.add_venue(make_venue(2, "NASDAQ"));
    vm.add_venue(make_venue(3, "BATS"));

    // Check retrieval
    auto nyse = vm.get_venue(RoutingVenueId{1});
    assert(nyse.has_value());
    assert(nyse->name == "NYSE");

    auto all = vm.get_all_venues();
    assert(all.size() == 3);

    // Disable a venue
    vm.set_venue_enabled(RoutingVenueId{2}, false);
    auto enabled = vm.get_enabled_venues();
    assert(enabled.size() == 2);

    std::cout << "  Added 3 venues, 2 enabled" << std::endl;
    std::cout << "  VenueManager basic passed!" << std::endl;
}

void test_venue_manager_quotes() {
    std::cout << "Testing VenueManager quotes..." << std::endl;

    VenueManager vm;

    vm.add_venue(make_venue(1, "NYSE"));
    vm.add_venue(make_venue(2, "NASDAQ"));

    InstrumentId inst{100};

    // Update quotes
    vm.update_quotes(RoutingVenueId{1}, inst, Price::from_double(99.95), 500,
                     Price::from_double(100.05), 500);

    vm.update_quotes(RoutingVenueId{2}, inst, Price::from_double(99.97), 300, // Better bid
                     Price::from_double(100.03), 200);                        // Better ask

    // Check venue states
    auto nyse_state = vm.get_venue_state(RoutingVenueId{1}, inst);
    assert(nyse_state.has_value());
    assert(nyse_state->bid_price == Price::from_double(99.95));
    assert(nyse_state->has_quotes());

    // Check NBBO
    auto nbbo = vm.get_nbbo(inst);
    assert(nbbo.has_value());
    assert(nbbo->bid_price == Price::from_double(99.97));  // NASDAQ has better bid
    assert(nbbo->ask_price == Price::from_double(100.03)); // NASDAQ has better ask
    assert(nbbo->bid_venue == RoutingVenueId{2});
    assert(nbbo->ask_venue == RoutingVenueId{2});

    std::cout << "  NBBO: " << nbbo->bid_price.to_double() << " / " << nbbo->ask_price.to_double()
              << std::endl;
    std::cout << "  VenueManager quotes passed!" << std::endl;
}

void test_venue_fees() {
    std::cout << "Testing VenueFees..." << std::endl;

    VenueFees fees;
    fees.take_fee = 0.003;    // $0.003/share
    fees.make_rebate = 0.002; // $0.002/share rebate
    fees.routing_fee = 0.0001;

    // Cost for taking 1000 shares
    double take_cost = fees.take_cost(1000);
    assert(std::abs(take_cost - 3.10) < 0.01); // (0.003 + 0.0001) * 1000

    // Rebate for providing 1000 shares
    double rebate = fees.make_rebate_total(1000);
    assert(std::abs(rebate - 2.00) < 0.01); // 0.002 * 1000

    // Net cost per share
    assert(fees.net_cost_per_share(true) > 0);  // Taking costs money
    assert(fees.net_cost_per_share(false) < 0); // Making earns rebate

    std::cout << "  Take cost (1000 shares): $" << take_cost << std::endl;
    std::cout << "  Make rebate (1000 shares): $" << rebate << std::endl;
    std::cout << "  VenueFees passed!" << std::endl;
}

void test_best_price_strategy() {
    std::cout << "Testing BestPriceStrategy..." << std::endl;

    VenueManager vm;
    vm.add_venue(make_venue(1, "NYSE"));
    vm.add_venue(make_venue(2, "NASDAQ"));
    vm.add_venue(make_venue(3, "BATS"));

    InstrumentId inst{100};

    // NYSE has worst ask
    vm.update_quotes(RoutingVenueId{1}, inst, Price::from_double(99.90), 1000,
                     Price::from_double(100.10), 1000);

    // NASDAQ has best ask
    vm.update_quotes(RoutingVenueId{2}, inst, Price::from_double(99.95), 500,
                     Price::from_double(100.02), 500);

    // BATS in the middle
    vm.update_quotes(RoutingVenueId{3}, inst, Price::from_double(99.93), 800,
                     Price::from_double(100.05), 800);

    BestPriceStrategy strategy;

    RoutingRequest request;
    request.instrument = inst;
    request.side = Side::BUY;
    request.quantity = 200;
    request.limit_price = Price::from_double(100.10);

    auto decision = strategy.route(request, vm);

    assert(decision.should_route);
    assert(decision.routes.size() == 1);
    assert(decision.routes[0].venue == RoutingVenueId{2}); // NASDAQ has best ask
    assert(decision.routes[0].price == Price::from_double(100.02));

    std::cout << "  Routed to: NASDAQ @ " << decision.routes[0].price.to_double() << std::endl;
    std::cout << "  BestPriceStrategy passed!" << std::endl;
}

void test_lowest_cost_strategy() {
    std::cout << "Testing LowestCostStrategy..." << std::endl;

    VenueManager vm;

    // BATS is inverted (pays you to take)
    auto bats = make_venue(1, "BATS", -0.002, 0.003); // Negative take = rebate
    vm.add_venue(bats);

    // NYSE has normal fees
    vm.add_venue(make_venue(2, "NYSE", 0.003, 0.002));

    InstrumentId inst{100};

    // Same price at both venues
    vm.update_quotes(RoutingVenueId{1}, inst, Price::from_double(99.95), 500,
                     Price::from_double(100.05), 500);

    vm.update_quotes(RoutingVenueId{2}, inst, Price::from_double(99.95), 500,
                     Price::from_double(100.05), 500);

    LowestCostStrategy strategy;

    RoutingRequest request;
    request.instrument = inst;
    request.side = Side::BUY;
    request.quantity = 200;

    auto decision = strategy.route(request, vm);

    assert(decision.should_route);
    assert(decision.routes.size() == 1);
    // BATS should win because of inverted fees (effectively cheaper)
    assert(decision.routes[0].venue == RoutingVenueId{1});

    std::cout << "  Routed to: BATS (inverted venue)" << std::endl;
    std::cout << "  LowestCostStrategy passed!" << std::endl;
}

void test_best_liquidity_strategy() {
    std::cout << "Testing BestLiquidityStrategy..." << std::endl;

    VenueManager vm;
    vm.add_venue(make_venue(1, "NYSE"));
    vm.add_venue(make_venue(2, "NASDAQ"));

    InstrumentId inst{100};

    // NYSE has more liquidity
    vm.update_quotes(RoutingVenueId{1}, inst, Price::from_double(99.95), 5000,
                     Price::from_double(100.05), 5000);

    // NASDAQ has less
    vm.update_quotes(RoutingVenueId{2}, inst, Price::from_double(99.97), 500,
                     Price::from_double(100.03), 500);

    BestLiquidityStrategy strategy;

    RoutingRequest request;
    request.instrument = inst;
    request.side = Side::BUY;
    request.quantity = 2000;

    auto decision = strategy.route(request, vm);

    assert(decision.should_route);
    assert(decision.routes.size() == 1);
    assert(decision.routes[0].venue == RoutingVenueId{1}); // NYSE has more liquidity

    std::cout << "  Routed to: NYSE (5000 shares available)" << std::endl;
    std::cout << "  BestLiquidityStrategy passed!" << std::endl;
}

void test_split_strategy() {
    std::cout << "Testing SplitProRataStrategy..." << std::endl;

    VenueManager vm;
    vm.add_venue(make_venue(1, "NYSE"));
    vm.add_venue(make_venue(2, "NASDAQ"));
    vm.add_venue(make_venue(3, "BATS"));

    InstrumentId inst{100};

    // All at same price with varying liquidity
    vm.update_quotes(RoutingVenueId{1}, inst, Price::from_double(99.95), 1000,
                     Price::from_double(100.05), 1000);

    vm.update_quotes(RoutingVenueId{2}, inst, Price::from_double(99.95), 500,
                     Price::from_double(100.05), 500);

    vm.update_quotes(RoutingVenueId{3}, inst, Price::from_double(99.95), 500,
                     Price::from_double(100.05), 500);

    SplitProRataStrategy strategy(0.5); // 50% max participation

    RoutingRequest request;
    request.instrument = inst;
    request.side = Side::BUY;
    request.quantity = 600;

    auto decision = strategy.route(request, vm);

    assert(decision.should_route);
    assert(decision.routes.size() >= 2); // Should split

    Quantity total = 0;
    for (const auto& route : decision.routes) {
        total += route.quantity;
        std::cout << "  Route: " << route.quantity << " shares to venue " << route.venue.value
                  << std::endl;
    }

    std::cout << "  Total allocated: " << total << std::endl;
    std::cout << "  SplitProRataStrategy passed!" << std::endl;
}

void test_spray_strategy() {
    std::cout << "Testing SprayStrategy..." << std::endl;

    VenueManager vm;
    vm.add_venue(make_venue(1, "NYSE"));
    vm.add_venue(make_venue(2, "NASDAQ"));

    InstrumentId inst{100};

    vm.update_quotes(RoutingVenueId{1}, inst, Price::from_double(99.95), 500,
                     Price::from_double(100.05), 500);

    vm.update_quotes(RoutingVenueId{2}, inst, Price::from_double(99.97), 300,
                     Price::from_double(100.03), 300);

    SprayStrategy strategy;

    RoutingRequest request;
    request.instrument = inst;
    request.side = Side::BUY;
    request.quantity = 400;

    auto decision = strategy.route(request, vm);

    assert(decision.should_route);
    assert(decision.routes.size() == 2); // Should send to both

    // All routes should be sequence 0 (simultaneous)
    for (const auto& route : decision.routes) {
        assert(route.sequence == 0);
        assert(route.tif == TimeInForce::IOC);
    }

    std::cout << "  Sprayed to " << decision.routes.size() << " venues" << std::endl;
    std::cout << "  SprayStrategy passed!" << std::endl;
}

void test_dark_first_strategy() {
    std::cout << "Testing DarkFirstStrategy..." << std::endl;

    VenueManager vm;
    vm.add_venue(make_venue(1, "NYSE", 0.003, 0.002, false)); // Lit
    vm.add_venue(make_venue(2, "DARK1", 0.0005, 0.0, true));  // Dark

    InstrumentId inst{100};

    vm.update_quotes(RoutingVenueId{1}, inst, Price::from_double(99.95), 1000,
                     Price::from_double(100.05), 1000);

    vm.update_quotes(RoutingVenueId{2}, inst, Price::from_double(99.95), 500,
                     Price::from_double(100.05), 500);

    DarkFirstStrategy strategy;

    RoutingRequest request;
    request.instrument = inst;
    request.side = Side::BUY;
    request.quantity = 500;
    request.allow_dark = true;

    auto decision = strategy.route(request, vm);

    assert(decision.should_route);
    assert(decision.routes.size() >= 1);

    // First route should be dark pool
    bool found_dark = false;
    for (const auto& route : decision.routes) {
        if (route.venue == RoutingVenueId{2}) {
            found_dark = true;
            // Dark pool should use midpoint
            Price expected_mid = Price::from_double(100.00);
            assert(route.price == expected_mid);
        }
    }
    assert(found_dark);

    std::cout << "  Routes: " << decision.routes.size() << " (dark first)" << std::endl;
    std::cout << "  DarkFirstStrategy passed!" << std::endl;
}

void test_smart_order_router_basic() {
    std::cout << "Testing SmartOrderRouter basic..." << std::endl;

    SmartOrderRouter router;

    // Add venues
    router.add_venue(make_venue(1, "NYSE"));
    router.add_venue(make_venue(2, "NASDAQ"));

    InstrumentId inst{100};

    // Feed quotes
    router.on_quote(RoutingVenueId{1}, inst, Price::from_double(99.95), 1000,
                    Price::from_double(100.05), 1000);

    router.on_quote(RoutingVenueId{2}, inst, Price::from_double(99.97), 500,
                    Price::from_double(100.03), 500);

    router.start();

    // Route an order
    RoutingRequest request;
    request.instrument = inst;
    request.side = Side::BUY;
    request.quantity = 300;
    request.preferred_strategy = RoutingStrategy::BEST_PRICE;

    auto decision = router.route(request);

    assert(decision.should_route);
    assert(decision.routes[0].venue == RoutingVenueId{2}); // NASDAQ has best ask

    std::cout << "  Routed to NASDAQ @ " << decision.routes[0].price.to_double() << std::endl;
    std::cout << "  SmartOrderRouter basic passed!" << std::endl;
}

void test_smart_order_router_nbbo() {
    std::cout << "Testing SmartOrderRouter NBBO..." << std::endl;

    SmartOrderRouter router;

    router.add_venue(make_venue(1, "NYSE"));
    router.add_venue(make_venue(2, "NASDAQ"));
    router.add_venue(make_venue(3, "BATS"));

    InstrumentId inst{100};

    router.on_quote(RoutingVenueId{1}, inst, Price::from_double(99.90), 500,
                    Price::from_double(100.10), 500);

    router.on_quote(RoutingVenueId{2}, inst, Price::from_double(99.95), 300,
                    Price::from_double(100.08), 300);

    router.on_quote(RoutingVenueId{3}, inst, Price::from_double(99.93), 400,
                    Price::from_double(100.05), 400);

    auto nbbo = router.get_nbbo(inst);

    assert(nbbo.has_value());
    assert(nbbo->bid_price == Price::from_double(99.95));  // NASDAQ
    assert(nbbo->ask_price == Price::from_double(100.05)); // BATS

    std::cout << "  NBBO: " << nbbo->bid_price.to_double() << " / " << nbbo->ask_price.to_double()
              << std::endl;
    std::cout << "  Spread: " << nbbo->spread().to_double() << std::endl;
    std::cout << "  SmartOrderRouter NBBO passed!" << std::endl;
}

void test_routing_statistics() {
    std::cout << "Testing RoutingStats..." << std::endl;

    SmartOrderRouter router;

    router.add_venue(make_venue(1, "NYSE"));

    InstrumentId inst{100};

    router.on_quote(RoutingVenueId{1}, inst, Price::from_double(99.95), 1000,
                    Price::from_double(100.05), 1000);

    router.start();

    // Route several orders
    for (int i = 0; i < 5; ++i) {
        RoutingRequest request;
        request.instrument = inst;
        request.side = Side::BUY;
        request.quantity = 100;
        request.preferred_strategy = RoutingStrategy::BEST_PRICE;

        router.route(request);
    }

    const auto& stats = router.stats();

    assert(stats.requests_received.load() == 5);
    assert(stats.orders_routed.load() == 5);

    std::cout << "  Requests: " << stats.requests_received.load() << std::endl;
    std::cout << "  Routed: " << stats.orders_routed.load() << std::endl;
    std::cout << "  Avg latency: " << stats.average_latency_us() << " us" << std::endl;
    std::cout << "  RoutingStats passed!" << std::endl;
}

void test_routing_callbacks() {
    std::cout << "Testing routing callbacks..." << std::endl;

    SmartOrderRouter router;

    router.add_venue(make_venue(1, "NYSE"));

    InstrumentId inst{100};

    router.on_quote(RoutingVenueId{1}, inst, Price::from_double(99.95), 1000,
                    Price::from_double(100.05), 1000);

    int callback_count = 0;
    RoutingDecision last_decision;

    router.on_route([&](const RoutingDecision& d) {
        callback_count++;
        last_decision = d;
    });

    router.start();

    RoutingRequest request;
    request.instrument = inst;
    request.side = Side::BUY;
    request.quantity = 100;

    router.route(request);

    assert(callback_count == 1);
    assert(last_decision.should_route);

    std::cout << "  Callbacks received: " << callback_count << std::endl;
    std::cout << "  Routing callbacks passed!" << std::endl;
}

int main() {
    std::cout << "=== Smart Order Router Tests ===" << std::endl << std::endl;

    test_venue_manager_basic();
    test_venue_manager_quotes();
    test_venue_fees();
    test_best_price_strategy();
    test_lowest_cost_strategy();
    test_best_liquidity_strategy();
    test_split_strategy();
    test_spray_strategy();
    test_dark_first_strategy();
    test_smart_order_router_basic();
    test_smart_order_router_nbbo();
    test_routing_statistics();
    test_routing_callbacks();

    std::cout << std::endl << "All routing tests passed!" << std::endl;
    return 0;
}
