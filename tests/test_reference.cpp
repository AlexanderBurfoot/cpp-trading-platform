/**
 * @file test_reference.cpp
 * @brief Unit tests for reference data module
 */

#include <trading/reference/instrument.hpp>
#include <trading/reference/contract_spec.hpp>
#include <trading/reference/symbology.hpp>
#include <trading/reference/calendar.hpp>
#include <trading/reference/corporate_actions.hpp>
#include <trading/reference/universe.hpp>

#include <iostream>
#include <cassert>
#include <cmath>

using namespace trading::reference;

void test_instrument_creation() {
    std::cout << "Testing instrument creation..." << std::endl;

    auto inst = InstrumentBuilder()
                    .id(1)
                    .symbol("AAPL")
                    .name("Apple Inc.")
                    .asset_class(AssetClass::EQUITY)
                    .type(InstrumentType::COMMON_STOCK)
                    .currency(Currency::USD)
                    .exchange(exchanges::NASDAQ())
                    .tick_size(0.01)
                    .lot_size(1.0)
                    .sector("Technology")
                    .industry("Consumer Electronics")
                    .country("US")
                    .tradeable(true)
                    .add_id(IdentifierType::ISIN, "US0378331005")
                    .add_id(IdentifierType::CUSIP, "037833100")
                    .build();

    assert(inst.is_valid());
    assert(inst.id == 1);
    assert(inst.symbol == "AAPL");
    assert(inst.asset_class == AssetClass::EQUITY);
    assert(inst.type == InstrumentType::COMMON_STOCK);
    assert(inst.is_equity());
    assert(!inst.is_derivative());
    assert(inst.get_identifier(IdentifierType::ISIN) == "US0378331005");

    std::cout << "  Instrument creation passed!" << std::endl;
}

void test_instrument_repository() {
    std::cout << "Testing instrument repository..." << std::endl;

    InstrumentRepository repo;

    auto aapl = InstrumentBuilder()
                    .id(1)
                    .symbol("AAPL")
                    .name("Apple Inc.")
                    .asset_class(AssetClass::EQUITY)
                    .type(InstrumentType::COMMON_STOCK)
                    .add_id(IdentifierType::ISIN, "US0378331005")
                    .build();

    auto msft = InstrumentBuilder()
                    .id(2)
                    .symbol("MSFT")
                    .name("Microsoft Corp")
                    .asset_class(AssetClass::EQUITY)
                    .type(InstrumentType::COMMON_STOCK)
                    .build();

    auto spy = InstrumentBuilder()
                   .id(3)
                   .symbol("SPY")
                   .name("SPDR S&P 500 ETF")
                   .asset_class(AssetClass::EQUITY)
                   .type(InstrumentType::ETF)
                   .build();

    repo.upsert(aapl);
    repo.upsert(msft);
    repo.upsert(spy);

    assert(repo.size() == 3);

    auto found = repo.get(1);
    assert(found && found->symbol == "AAPL");

    found = repo.get_by_symbol("MSFT");
    assert(found && found->id == 2);

    found = repo.get_by_identifier(IdentifierType::ISIN, "US0378331005");
    assert(found && found->symbol == "AAPL");

    auto etfs = repo.get_by_type(InstrumentType::ETF);
    assert(etfs.size() == 1);
    assert(etfs[0]->symbol == "SPY");

    std::cout << "  Instrument repository passed!" << std::endl;
}

void test_contract_spec() {
    std::cout << "Testing contract specifications..." << std::endl;

    // Test tick schedule
    TickSchedule schedule;
    schedule.add_rule(0, 1, 0.0001);
    schedule.add_rule(1, 100, 0.01);
    schedule.add_rule(100, 1e18, 0.05);

    assert(std::abs(schedule.get_tick_size(0.5) - 0.0001) < 1e-9);
    assert(std::abs(schedule.get_tick_size(50.0) - 0.01) < 1e-9);
    assert(std::abs(schedule.get_tick_size(150.0) - 0.05) < 1e-9);

    assert(schedule.is_valid_price(50.01));
    assert(!schedule.is_valid_price(50.015));

    // Test US equity spec
    auto spec = templates::us_equity(1, "AAPL");
    assert(spec.tick_schedule.get_tick_size(150.0) == 0.01);
    assert(spec.is_valid_price(150.01));
    assert(spec.is_valid_quantity(100));
    assert(!spec.is_valid_quantity(0));

    // Test futures spec
    auto es_spec = templates::es_future(2, "ESH24");
    assert(es_spec.point_value == 50.0);
    assert(es_spec.tick_schedule.get_tick_size(5000) == 0.25);

    std::cout << "  Contract specifications passed!" << std::endl;
}

void test_symbology() {
    std::cout << "Testing symbology..." << std::endl;

    // Test RIC parsing
    auto ric = RICComponents::parse("AAPL.OQ");
    assert(ric.is_valid);
    assert(ric.root == "AAPL");
    assert(ric.exchange_code == ".OQ");

    ric = RICComponents::parse("VOD.L");
    assert(ric.root == "VOD");
    assert(ric.exchange_code == ".L");

    // Test Bloomberg parsing
    auto bbg = BloombergComponents::parse("AAPL US Equity");
    assert(bbg.is_valid);
    assert(bbg.ticker == "AAPL");
    assert(bbg.exchange == "US");
    assert(bbg.security_type == "Equity");

    // Test symbol mapper
    SymbolMapper mapper;

    auto mapping = SymbolMappingBuilder()
                       .instrument(1)
                       .internal("AAPL")
                       .exchange("AAPL")
                       .ric("AAPL.OQ")
                       .bloomberg("AAPL US Equity")
                       .isin("US0378331005")
                       .build();

    mapper.register_mapping(mapping);

    auto translated =
        mapper.translate("AAPL.OQ", SymbolConvention::REUTERS_RIC, SymbolConvention::BLOOMBERG);
    assert(translated == "AAPL US Equity");

    auto id = mapper.lookup("US0378331005", SymbolConvention::ISIN);
    assert(id && *id == 1);

    auto internal = mapper.normalize("AAPL.OQ", SymbolConvention::REUTERS_RIC);
    assert(internal == "AAPL");

    // Test ISIN validation
    assert(ISINValidator::validate("US0378331005"));  // Apple ISIN
    assert(!ISINValidator::validate("US0378331006")); // Invalid checksum
    assert(ISINValidator::get_country("US0378331005") == "US");

    std::cout << "  Symbology passed!" << std::endl;
}

void test_occ_option_symbol() {
    std::cout << "Testing OCC option symbol..." << std::endl;

    auto occ = OCCOptionSymbol::parse("AAPL230120C00150000");
    assert(occ.is_valid);
    assert(occ.underlying == "AAPL");
    assert(occ.year == 23);
    assert(occ.month == 1);
    assert(occ.day == 20);
    assert(occ.call_put == 'C');
    assert(std::abs(occ.strike - 150.0) < 0.001);

    // Generate OCC symbol
    OCCOptionSymbol sym;
    sym.underlying = "SPY";
    sym.year = 24;
    sym.month = 3;
    sym.day = 15;
    sym.call_put = 'P';
    sym.strike = 450.5;
    sym.is_valid = true;

    std::string generated = sym.to_string();
    assert(generated == "SPY240315P00450500");

    std::cout << "  OCC option symbol passed!" << std::endl;
}

void test_futures_symbol() {
    std::cout << "Testing futures symbol..." << std::endl;

    auto fut = FuturesSymbol::parse("ESH24");
    assert(fut.is_valid);
    assert(fut.root == "ES");
    assert(fut.month_code == 'H');
    assert(fut.month == 3); // March
    assert(fut.year == 2024);

    fut = FuturesSymbol::parse("CLZ2024");
    assert(fut.is_valid);
    assert(fut.root == "CL");
    assert(fut.month_code == 'Z');
    assert(fut.month == 12); // December

    // Test month code conversion
    assert(futures_months::month_from_code('F') == 1);
    assert(futures_months::month_from_code('Z') == 12);
    assert(futures_months::code_from_month(3) == 'H');

    std::cout << "  Futures symbol passed!" << std::endl;
}

void test_calendar() {
    std::cout << "Testing trading calendar..." << std::endl;

    auto cal = calendars::nyse();

    // Test regular session
    auto session = cal.regular_session();
    assert(session.has_value());
    assert(session->start.hour == 9);
    assert(session->start.minute == 30);
    assert(session->end.hour == 16);

    // Test trading day
    Date weekday{2024, 1, 8}; // Monday
    Date weekend{2024, 1, 6}; // Saturday
    Date holiday{2024, 1, 1}; // New Year's

    assert(cal.is_trading_day(weekday));
    assert(!cal.is_trading_day(weekend));
    assert(!cal.is_trading_day(holiday));

    // Test is_open
    assert(cal.is_open(weekday, {10, 0, 0}));
    assert(!cal.is_open(weekday, {8, 0, 0}));
    assert(!cal.is_open(weekend, {10, 0, 0}));

    // Test next/prev trading day
    Date next = cal.next_trading_day(weekend); // Saturday
    assert(next.day == 8);                     // Should be Monday

    // Test add trading days
    Date future = cal.add_trading_days(weekday, 5);
    assert(future > weekday);

    std::cout << "  Trading calendar passed!" << std::endl;
}

void test_date_time() {
    std::cout << "Testing date/time utilities..." << std::endl;

    Date d{2024, 3, 15};
    assert(d.is_valid());
    assert(d.to_string() == "2024-03-15");

    Date parsed = Date::parse("2024-03-15");
    assert(parsed == d);

    // Test day of week (March 15, 2024 is Friday)
    assert(d.day_of_week() == 5); // Friday
    assert(!d.is_weekend());

    Date saturday{2024, 3, 16};
    assert(saturday.is_weekend());

    // Test comparison
    Date d2{2024, 3, 16};
    assert(d < d2);
    assert(d <= d2);
    assert(d2 > d);

    // Test time of day
    TimeOfDay t{14, 30, 45};
    assert(t.to_string() == "14:30:45");
    assert(t.total_seconds() == 14 * 3600 + 30 * 60 + 45);

    std::cout << "  Date/time utilities passed!" << std::endl;
}

void test_corporate_actions() {
    std::cout << "Testing corporate actions..." << std::endl;

    // Test stock split
    auto split = CorporateActionBuilder()
                     .id(1)
                     .instrument(100)
                     .symbol("AAPL")
                     .stock_split(1, 4) // 4-for-1 split
                     .ex_date({2020, 8, 31})
                     .description("4-for-1 stock split")
                     .build();

    assert(split.type == CorporateActionType::STOCK_SPLIT);
    assert(std::abs(split.split_factor() - 4.0) < 1e-9);
    assert(std::abs(split.price_adjustment_factor() - 0.25) < 1e-9);

    // Test position adjustment for split
    auto adj = PositionAdjustmentCalculator::calculate(split, 100, 10000);
    assert(std::abs(adj.adjusted_quantity - 400) < 1e-9); // 100 * 4

    // Test dividend
    auto div = CorporateActionBuilder()
                   .id(2)
                   .instrument(100)
                   .symbol("AAPL")
                   .cash_dividend(0.24)
                   .ex_date({2024, 2, 9})
                   .build();

    assert(div.is_cash_event());

    adj = PositionAdjustmentCalculator::calculate(div, 100, 10000);
    assert(std::abs(adj.cash_received - 24.0) < 1e-9); // 100 * $0.24

    // Test price adjuster
    std::vector<CorporateAction> actions = {split};
    double adjusted = PriceAdjuster::adjust_price(400, actions, {2020, 8, 1}, {2020, 9, 1});
    assert(std::abs(adjusted - 100) < 1e-9); // Pre-split price adjusted down

    std::cout << "  Corporate actions passed!" << std::endl;
}

void test_corporate_actions_repository() {
    std::cout << "Testing corporate actions repository..." << std::endl;

    CorporateActionsRepository repo;

    auto div1 = CorporateActionBuilder()
                    .id(1)
                    .instrument(100)
                    .symbol("AAPL")
                    .cash_dividend(0.24)
                    .ex_date({2024, 2, 9})
                    .build();

    auto div2 = CorporateActionBuilder()
                    .id(2)
                    .instrument(100)
                    .symbol("AAPL")
                    .cash_dividend(0.24)
                    .ex_date({2024, 5, 10})
                    .build();

    auto split = CorporateActionBuilder()
                     .id(3)
                     .instrument(200)
                     .symbol("NVDA")
                     .stock_split(1, 10)
                     .ex_date({2024, 6, 10})
                     .build();

    repo.add(div1);
    repo.add(div2);
    repo.add(split);

    assert(repo.size() == 3);

    auto aapl_actions = repo.get_for_instrument(100);
    assert(aapl_actions.size() == 2);

    auto feb_actions = repo.get_for_date({2024, 2, 9});
    assert(feb_actions.size() == 1);

    auto range_actions = repo.get_in_range({2024, 1, 1}, {2024, 12, 31});
    assert(range_actions.size() == 3);

    std::cout << "  Corporate actions repository passed!" << std::endl;
}

void test_universe() {
    std::cout << "Testing universe..." << std::endl;

    auto universe = UniverseBuilder()
                        .name("Tech Leaders")
                        .type(UniverseType::CUSTOM)
                        .description("Top tech stocks")
                        .add(1, "AAPL", 0.3)
                        .add(2, "MSFT", 0.3)
                        .add(3, "GOOGL", 0.2)
                        .add(4, "AMZN", 0.2)
                        .build();

    assert(universe->name() == "Tech Leaders");
    assert(universe->size() == 4);
    assert(universe->contains(1));
    assert(!universe->contains(999));

    auto member = universe->get_member(1);
    assert(member.has_value());
    assert(member->symbol == "AAPL");
    assert(std::abs(member->weight - 0.3) < 1e-9);

    assert(std::abs(universe->total_weight() - 1.0) < 1e-9);

    // Test weight update
    universe->update_weight(1, 0.4);
    assert(std::abs(universe->get_weight(1) - 0.4) < 1e-9);

    // Test removal
    universe->remove_member(4);
    assert(universe->size() == 3);
    assert(!universe->contains(4));

    // Test history
    auto history = universe->history();
    assert(history.size() >= 5); // 4 adds + 1 weight change + 1 removal

    std::cout << "  Universe passed!" << std::endl;
}

void test_universe_filter() {
    std::cout << "Testing universe filter..." << std::endl;

    UniverseFilter filter;
    filter.asset_classes = {AssetClass::EQUITY};
    filter.instrument_types = {InstrumentType::COMMON_STOCK};
    filter.countries = {"US"};
    filter.tradeable_only = true;

    Instrument stock;
    stock.asset_class = AssetClass::EQUITY;
    stock.type = InstrumentType::COMMON_STOCK;
    stock.country = "US";
    stock.is_tradeable = true;

    assert(filter.passes(stock));

    stock.country = "GB";
    assert(!filter.passes(stock));

    stock.country = "US";
    stock.type = InstrumentType::ETF;
    assert(!filter.passes(stock));

    std::cout << "  Universe filter passed!" << std::endl;
}

int main() {
    std::cout << "=== Reference Data Tests ===" << std::endl << std::endl;

    test_instrument_creation();
    test_instrument_repository();
    test_contract_spec();
    test_symbology();
    test_occ_option_symbol();
    test_futures_symbol();
    test_calendar();
    test_date_time();
    test_corporate_actions();
    test_corporate_actions_repository();
    test_universe();
    test_universe_filter();

    std::cout << std::endl << "All reference data tests passed!" << std::endl;
    return 0;
}
