/**
 * @file test_historical.cpp
 * @brief Unit tests for historical data platform
 */

#include <trading/historical/tick.hpp>
#include <trading/historical/bar.hpp>
#include <trading/historical/time_series.hpp>
#include <trading/historical/bar_aggregator.hpp>
#include <trading/historical/adjustments.hpp>
#include <trading/historical/universe.hpp>
#include <trading/historical/data_store.hpp>
#include <trading/historical/csv_reader.hpp>

#include <iostream>
#include <cassert>
#include <cmath>
#include <sstream>

using namespace trading;
using namespace trading::historical;

void test_trade_basic() {
    std::cout << "Testing Trade basic..." << std::endl;

    historical::Trade t(InstrumentId{1}, Timestamp{std::chrono::seconds(1000)}, 100.50, 500);

    assert(t.is_valid());
    assert(t.instrument.value == 1);
    assert(std::abs(t.price.to_double() - 100.50) < 0.01);
    assert(t.size == 500);
    assert(std::abs(t.notional() - 50250.0) < 1.0);

    std::cout << "  " << t << std::endl;
    std::cout << "  Trade basic passed!" << std::endl;
}

void test_quote_basic() {
    std::cout << "Testing Quote basic..." << std::endl;

    Quote q(InstrumentId{1}, Timestamp{std::chrono::seconds(1000)}, 99.95, 100.05, 1000, 500);

    assert(q.is_valid());
    assert(std::abs(q.mid().to_double() - 100.00) < 0.01);
    assert(std::abs(q.spread().to_double() - 0.10) < 0.01);
    assert(std::abs(q.spread_bps() - 10.0) < 0.1);
    assert(!q.is_crossed());

    std::cout << "  " << q << std::endl;
    std::cout << "  Mid: " << q.mid().to_double() << std::endl;
    std::cout << "  Spread: " << q.spread_bps() << " bps" << std::endl;
    std::cout << "  Quote basic passed!" << std::endl;
}

void test_bar_basic() {
    std::cout << "Testing Bar basic..." << std::endl;

    Bar b(InstrumentId{1}, Timestamp{std::chrono::seconds(1000)}, 100.0, 105.0, 98.0, 103.0, 10000,
          BarPeriod::DAY_1);

    assert(b.is_valid());
    assert(std::abs(b.open.to_double() - 100.0) < 0.01);
    assert(std::abs(b.high.to_double() - 105.0) < 0.01);
    assert(std::abs(b.low.to_double() - 98.0) < 0.01);
    assert(std::abs(b.close.to_double() - 103.0) < 0.01);
    assert(b.volume == 10000);

    assert(b.is_green()); // Close > Open
    assert(std::abs(b.body() - 3.0) < 0.01);
    assert(std::abs(b.return_pct() - 3.0) < 0.01);

    std::cout << "  " << b << std::endl;
    std::cout << "  Return: " << b.return_pct() << "%" << std::endl;
    std::cout << "  Bar basic passed!" << std::endl;
}

void test_bar_update() {
    std::cout << "Testing Bar update..." << std::endl;

    Bar b(InstrumentId{1}, Timestamp{}, BarPeriod::MINUTE_1);

    b.update(100.0, 100); // First update sets all prices
    assert(std::abs(b.open.to_double() - 100.0) < 0.01);
    assert(std::abs(b.close.to_double() - 100.0) < 0.01);

    b.update(102.0, 200); // New high
    assert(std::abs(b.high.to_double() - 102.0) < 0.01);

    b.update(98.0, 150); // New low
    assert(std::abs(b.low.to_double() - 98.0) < 0.01);

    b.update(101.0, 50); // Final close
    assert(std::abs(b.close.to_double() - 101.0) < 0.01);

    assert(b.volume == 500);
    assert(b.trade_count == 4);

    std::cout << "  VWAP: " << b.vwap << std::endl;
    std::cout << "  Bar update passed!" << std::endl;
}

void test_time_series_basic() {
    std::cout << "Testing TimeSeries basic..." << std::endl;

    BarSeries series;

    // Add bars out of order
    series.push_back(Bar(InstrumentId{1}, Timestamp{std::chrono::seconds(3000)}, 102.0, 103.0,
                         101.0, 102.5, 1000));
    series.push_back(Bar(InstrumentId{1}, Timestamp{std::chrono::seconds(1000)}, 100.0, 101.0, 99.0,
                         100.5, 1000));
    series.push_back(Bar(InstrumentId{1}, Timestamp{std::chrono::seconds(2000)}, 101.0, 102.0,
                         100.0, 101.5, 1000));

    assert(series.size() == 3);

    // Should be sorted
    assert(series[0].timestamp < series[1].timestamp);
    assert(series[1].timestamp < series[2].timestamp);

    std::cout << "  Size: " << series.size() << std::endl;
    std::cout << "  First close: " << series.front().close.to_double() << std::endl;
    std::cout << "  Last close: " << series.back().close.to_double() << std::endl;
    std::cout << "  TimeSeries basic passed!" << std::endl;
}

void test_time_series_slice() {
    std::cout << "Testing TimeSeries slice..." << std::endl;

    BarSeries series;
    for (int i = 0; i < 10; ++i) {
        series.push_back(Bar(InstrumentId{1}, Timestamp{std::chrono::seconds(i * 1000)}, 100.0 + i,
                             101.0 + i, 99.0 + i, 100.5 + i, 1000));
    }

    // Slice middle
    auto middle =
        series.slice(Timestamp{std::chrono::seconds(3000)}, Timestamp{std::chrono::seconds(6000)});
    assert(middle.size() == 4); // indices 3, 4, 5, 6

    // Head and tail
    auto head = series.head(3);
    auto tail = series.tail(3);
    assert(head.size() == 3);
    assert(tail.size() == 3);

    std::cout << "  Original size: " << series.size() << std::endl;
    std::cout << "  Slice size: " << middle.size() << std::endl;
    std::cout << "  TimeSeries slice passed!" << std::endl;
}

void test_time_series_lookup() {
    std::cout << "Testing TimeSeries lookup..." << std::endl;

    BarSeries series;
    for (int i = 0; i < 5; ++i) {
        series.push_back(Bar(InstrumentId{1}, Timestamp{std::chrono::seconds(i * 1000)}, 100.0 + i,
                             101.0 + i, 99.0 + i, 100.5 + i, 1000));
    }

    // at_or_before
    auto before = series.at_or_before(Timestamp{std::chrono::seconds(2500)});
    assert(before.has_value());
    assert(before->timestamp == Timestamp{std::chrono::seconds(2000)});

    // at_time (exact match)
    auto exact = series.at_time(Timestamp{std::chrono::seconds(2000)});
    assert(exact.has_value());

    // at_time (no match)
    auto no_match = series.at_time(Timestamp{std::chrono::seconds(2500)});
    assert(!no_match.has_value());

    std::cout << "  TimeSeries lookup passed!" << std::endl;
}

void test_bar_aggregator() {
    std::cout << "Testing BarAggregator..." << std::endl;

    TradeSeries trades;
    Timestamp base{std::chrono::seconds(0)};

    // Create trades within same minute
    for (int i = 0; i < 10; ++i) {
        trades.push_back(historical::Trade(
            InstrumentId{1}, base + std::chrono::milliseconds(i * 100), 100.0 + i * 0.1, 100));
    }

    BarSeries bars = BarAggregator::aggregate(trades, BarPeriod::MINUTE_1);

    assert(!bars.empty());
    assert(bars[0].trade_count == 10);
    assert(bars[0].volume == 1000);
    assert(std::abs(bars[0].open.to_double() - 100.0) < 0.01);
    assert(std::abs(bars[0].close.to_double() - 100.9) < 0.01);

    std::cout << "  Aggregated " << trades.size() << " trades into " << bars.size() << " bars"
              << std::endl;
    std::cout << "  Bar: " << bars[0] << std::endl;
    std::cout << "  BarAggregator passed!" << std::endl;
}

void test_bar_resample() {
    std::cout << "Testing bar resampling..." << std::endl;

    BarSeries minute_bars;
    Timestamp base{std::chrono::seconds(0)};

    // Create 10 one-minute bars
    for (int i = 0; i < 10; ++i) {
        minute_bars.push_back(Bar(InstrumentId{1}, base + std::chrono::minutes(i), 100.0 + i,
                                  101.0 + i, 99.0 + i, 100.5 + i, 1000, BarPeriod::MINUTE_1));
    }

    // Resample to 5-minute bars
    BarSeries five_min = resample_bars(minute_bars, BarPeriod::MINUTE_5);

    assert(five_min.size() == 2);
    assert(five_min[0].volume == 5000); // 5 bars combined

    std::cout << "  Resampled " << minute_bars.size() << " 1M bars to " << five_min.size()
              << " 5M bars" << std::endl;
    std::cout << "  Bar resampling passed!" << std::endl;
}

void test_adjustments() {
    std::cout << "Testing Adjustments..." << std::endl;

    AdjustmentSchedule schedule(InstrumentId{1});

    // Add a 2:1 split
    schedule.add_split(Timestamp{std::chrono::seconds(5000)}, 2.0);

    // Price before split should be halved
    double factor = schedule.factor_at(Timestamp{std::chrono::seconds(1000)});
    assert(std::abs(factor - 0.5) < 0.01);

    // Price after split should be unchanged
    factor = schedule.factor_at(Timestamp{std::chrono::seconds(10000)});
    assert(std::abs(factor - 1.0) < 0.01);

    // Adjust a price
    double adjusted = schedule.adjust_price(100.0, Timestamp{std::chrono::seconds(1000)});
    assert(std::abs(adjusted - 50.0) < 0.01);

    std::cout << "  Split factor (before): "
              << schedule.factor_at(Timestamp{std::chrono::seconds(1000)}) << std::endl;
    std::cout << "  Adjusted price: $100 -> $" << adjusted << std::endl;
    std::cout << "  Adjustments passed!" << std::endl;
}

void test_universe() {
    std::cout << "Testing Universe..." << std::endl;

    Universe universe("Test Universe");

    // Add instruments
    InstrumentMetadata aapl;
    aapl.id = InstrumentId{1};
    aapl.symbol = "AAPL";
    aapl.name = "Apple Inc.";
    aapl.asset_class = AssetClass::EQUITY;
    aapl.exchange = "NASDAQ";
    aapl.sector = "Technology";
    universe.add(aapl);

    InstrumentMetadata msft;
    msft.id = InstrumentId{2};
    msft.symbol = "MSFT";
    msft.name = "Microsoft Corporation";
    msft.asset_class = AssetClass::EQUITY;
    msft.exchange = "NASDAQ";
    msft.sector = "Technology";
    universe.add(msft);

    InstrumentMetadata spy;
    spy.id = InstrumentId{3};
    spy.symbol = "SPY";
    spy.name = "SPDR S&P 500 ETF";
    spy.asset_class = AssetClass::ETF;
    spy.exchange = "NYSE";
    universe.add(spy);

    // Lookup
    auto found = universe.get("AAPL");
    assert(found.has_value());
    assert(found->id.value == 1);

    auto id = universe.get_id("MSFT");
    assert(id.has_value());
    assert(id->value == 2);

    // Filter by asset class
    auto equities = universe.by_asset_class(AssetClass::EQUITY);
    assert(equities.size() == 2);

    auto etfs = universe.by_asset_class(AssetClass::ETF);
    assert(etfs.size() == 1);

    // Filter by exchange
    auto nasdaq = universe.by_exchange("NASDAQ");
    assert(nasdaq.size() == 2);

    std::cout << "  Universe size: " << universe.size() << std::endl;
    std::cout << "  Equities: " << equities.size() << std::endl;
    std::cout << "  ETFs: " << etfs.size() << std::endl;
    std::cout << "  Universe passed!" << std::endl;
}

void test_data_store() {
    std::cout << "Testing DataStore..." << std::endl;

    MemoryDataStore store;

    // Create some bars
    BarSeries bars;
    for (int i = 0; i < 5; ++i) {
        bars.push_back(Bar(InstrumentId{1}, Timestamp{std::chrono::seconds(i * 86400)}, 100.0 + i,
                           101.0 + i, 99.0 + i, 100.5 + i, 1000, BarPeriod::DAY_1));
    }

    // Store
    store.store_bars(InstrumentId{1}, BarPeriod::DAY_1, bars);

    assert(store.has_bars(InstrumentId{1}, BarPeriod::DAY_1));
    assert(!store.has_bars(InstrumentId{2}, BarPeriod::DAY_1));

    // Load
    auto loaded = store.load_bars(InstrumentId{1}, BarPeriod::DAY_1);
    assert(loaded.size() == 5);

    // Load with date range
    auto sliced =
        store.load_bars(InstrumentId{1}, BarPeriod::DAY_1, Timestamp{std::chrono::seconds(86400)},
                        Timestamp{std::chrono::seconds(259200)});
    assert(sliced.size() == 3);

    // Instruments list
    auto instruments = store.instruments();
    assert(instruments.size() == 1);

    std::cout << "  Stored " << bars.size() << " bars" << std::endl;
    std::cout << "  Loaded " << loaded.size() << " bars" << std::endl;
    std::cout << "  DataStore passed!" << std::endl;
}

void test_csv_reader() {
    std::cout << "Testing CSVReader..." << std::endl;

    // Create test CSV data
    std::string csv_data = "Date,Open,High,Low,Close,Volume\n"
                           "2024-01-01,100.0,102.0,99.0,101.0,10000\n"
                           "2024-01-02,101.0,103.0,100.0,102.0,12000\n"
                           "2024-01-03,102.0,104.0,101.0,103.0,11000\n";

    CSVReader reader(CSVConfig::generic_ohlcv());
    BarSeries bars = reader.read_bars_from_string(csv_data, InstrumentId{1});

    assert(bars.size() == 3);
    assert(std::abs(bars[0].open.to_double() - 100.0) < 0.01);
    assert(std::abs(bars[1].close.to_double() - 102.0) < 0.01);
    assert(bars[2].volume == 11000);

    std::cout << "  Parsed " << bars.size() << " bars from CSV" << std::endl;
    for (const auto& bar : bars) {
        std::cout << "    " << bar << std::endl;
    }
    std::cout << "  CSVReader passed!" << std::endl;
}

void test_data_manager() {
    std::cout << "Testing DataManager..." << std::endl;

    DataManager dm;

    // Add instruments
    dm.add_instrument(InstrumentId{1}, "AAPL");
    dm.add_instrument(InstrumentId{2}, "MSFT");

    // Create and store bars
    BarSeries aapl_bars;
    for (int i = 0; i < 5; ++i) {
        aapl_bars.push_back(Bar(InstrumentId{1}, Timestamp{std::chrono::seconds(i * 86400)},
                                150.0 + i, 152.0 + i, 149.0 + i, 151.0 + i, 1000000));
    }
    dm.store_daily_bars(InstrumentId{1}, aapl_bars);

    // Retrieve by symbol
    auto loaded = dm.get_daily_bars("AAPL");
    assert(loaded.size() == 5);

    // Universe check
    assert(dm.universe().contains("AAPL"));
    assert(dm.universe().contains("MSFT"));

    std::cout << "  Universe size: " << dm.universe().size() << std::endl;
    std::cout << "  AAPL bars: " << loaded.size() << std::endl;
    std::cout << "  DataManager passed!" << std::endl;
}

void test_tick_conversion() {
    std::cout << "Testing Tick conversion..." << std::endl;

    historical::Trade trade(InstrumentId{1}, Timestamp{std::chrono::seconds(1000)}, 100.50, 500);
    Quote quote(InstrumentId{1}, Timestamp{std::chrono::seconds(1000)}, 100.45, 100.55, 1000, 500);

    Tick trade_tick(trade);
    assert(trade_tick.is_trade());
    assert(std::abs(trade_tick.price.to_double() - 100.50) < 0.01);

    Tick quote_tick(quote);
    assert(quote_tick.is_quote());
    assert(std::abs(quote_tick.price.to_double() - 100.50) < 0.01); // Mid
    assert(std::abs(quote_tick.bid_price.to_double() - 100.45) < 0.01);
    assert(std::abs(quote_tick.ask_price.to_double() - 100.55) < 0.01);

    std::cout << "  Tick conversion passed!" << std::endl;
}

void test_bar_period() {
    std::cout << "Testing BarPeriod..." << std::endl;

    assert(bar_period_ms(BarPeriod::MINUTE_1) == 60000);
    assert(bar_period_ms(BarPeriod::MINUTE_5) == 300000);
    assert(bar_period_ms(BarPeriod::HOUR_1) == 3600000);
    assert(bar_period_ms(BarPeriod::DAY_1) == 86400000);

    assert(std::string(bar_period_name(BarPeriod::MINUTE_1)) == "1M");
    assert(std::string(bar_period_name(BarPeriod::DAY_1)) == "1D");

    std::cout << "  1M = " << bar_period_ms(BarPeriod::MINUTE_1) << " ms" << std::endl;
    std::cout << "  1D = " << bar_period_ms(BarPeriod::DAY_1) << " ms" << std::endl;
    std::cout << "  BarPeriod passed!" << std::endl;
}

int main() {
    std::cout << "=== Historical Data Platform Tests ===" << std::endl << std::endl;

    test_trade_basic();
    test_quote_basic();
    test_bar_basic();
    test_bar_update();
    test_bar_period();
    test_tick_conversion();
    test_time_series_basic();
    test_time_series_slice();
    test_time_series_lookup();
    test_bar_aggregator();
    test_bar_resample();
    test_adjustments();
    test_universe();
    test_data_store();
    test_csv_reader();
    test_data_manager();

    std::cout << std::endl << "All historical data tests passed!" << std::endl;
    return 0;
}
