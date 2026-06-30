/**
 * @file test_strategy.cpp
 * @brief Unit tests for strategy framework
 */

#include <trading/strategy/indicator.hpp>
#include <trading/strategy/signal.hpp>
#include <trading/strategy/allocation.hpp>
#include <trading/strategy/strategy_base.hpp>
#include <trading/strategy/portfolio.hpp>

#include <iostream>
#include <cassert>
#include <cmath>
#include <vector>

using namespace trading;
using namespace trading::strategy;
using namespace trading::historical;

void test_sma() {
    std::cout << "Testing SMA indicator..." << std::endl;

    SMA sma(5);

    for (int i = 1; i <= 5; ++i) {
        sma.update(i);
    }

    assert(sma.ready());
    assert(std::abs(sma.value() - 3.0) < 0.01);

    sma.update(6);
    assert(std::abs(sma.value() - 4.0) < 0.01);

    std::cout << "  SMA(5) = " << sma.value() << std::endl;
    std::cout << "  SMA passed!" << std::endl;
}

void test_ema() {
    std::cout << "Testing EMA indicator..." << std::endl;

    EMA ema(10);

    for (int i = 0; i < 20; ++i) {
        ema.update(100.0);
    }

    assert(ema.ready());
    assert(std::abs(ema.value() - 100.0) < 0.01);

    ema.update(110.0);
    assert(ema.value() > 100.0 && ema.value() < 110.0);

    std::cout << "  EMA(10) = " << ema.value() << std::endl;
    std::cout << "  EMA passed!" << std::endl;
}

void test_rsi() {
    std::cout << "Testing RSI indicator..." << std::endl;

    RSI rsi(14);

    double price = 100.0;
    for (int i = 0; i < 20; ++i) {
        price += 1.0;
        rsi.update(price);
    }

    assert(rsi.ready());
    assert(rsi.value() > 70.0);

    std::cout << "  RSI(14) uptrend = " << rsi.value() << std::endl;
    std::cout << "  RSI passed!" << std::endl;
}

void test_macd() {
    std::cout << "Testing MACD indicator..." << std::endl;

    MACD macd(12, 26, 9);

    for (int i = 0; i < 50; ++i) {
        macd.update(100.0 + i * 0.5);
    }

    assert(macd.ready());
    assert(macd.macd_line() > 0);

    std::cout << "  MACD line = " << macd.macd_line() << std::endl;
    std::cout << "  Signal line = " << macd.signal_line() << std::endl;
    std::cout << "  MACD passed!" << std::endl;
}

void test_bollinger_bands() {
    std::cout << "Testing Bollinger Bands..." << std::endl;

    BollingerBands bb(20, 2.0);

    for (int i = 0; i < 25; ++i) {
        bb.update(100.0);
    }

    assert(bb.ready());
    assert(std::abs(bb.middle() - 100.0) < 0.01);

    bb.reset();
    for (int i = 0; i < 25; ++i) {
        bb.update(100.0 + (i % 2 == 0 ? 5.0 : -5.0));
    }

    assert(bb.upper() > bb.middle());
    assert(bb.lower() < bb.middle());

    std::cout << "  BB upper/middle/lower = " << bb.upper() << "/" << bb.middle() << "/"
              << bb.lower() << std::endl;
    std::cout << "  Bollinger Bands passed!" << std::endl;
}

void test_atr() {
    std::cout << "Testing ATR indicator..." << std::endl;

    ATR atr(14);

    for (int i = 0; i < 20; ++i) {
        Bar bar(InstrumentId{1}, Timestamp{}, 100.0, 102.0, 98.0, 101.0, 1000);
        atr.update(bar);
    }

    assert(atr.ready());
    assert(atr.value() > 0);

    std::cout << "  ATR(14) = " << atr.value() << std::endl;
    std::cout << "  ATR passed!" << std::endl;
}

void test_stochastic() {
    std::cout << "Testing Stochastic oscillator..." << std::endl;

    Stochastic stoch(14, 3);

    for (int i = 0; i < 20; ++i) {
        Bar bar(InstrumentId{1}, Timestamp{}, 100.0 + i, 102.0 + i, 99.0 + i, 101.0 + i, 1000);
        stoch.update(bar);
    }

    assert(stoch.ready());
    assert(stoch.k() > 50.0);

    std::cout << "  Stochastic %K/%D = " << stoch.k() << "/" << stoch.d() << std::endl;
    std::cout << "  Stochastic passed!" << std::endl;
}

void test_indicator_series() {
    std::cout << "Testing indicator on series..." << std::endl;

    BarSeries bars;
    Timestamp ts{};

    for (int i = 0; i < 50; ++i) {
        double price = 100.0 + std::sin(i * 0.3) * 10.0;
        bars.push_back(Bar(InstrumentId{1}, ts, price, price + 1, price - 1, price, 1000));
        ts += std::chrono::hours(24);
    }

    auto sma_values = sma(bars, 10);
    assert(sma_values.size() == bars.size());
    assert(std::isnan(sma_values[0]));
    assert(!std::isnan(sma_values[10]));

    std::cout << "  Calculated SMA for " << bars.size() << " bars" << std::endl;
    std::cout << "  Indicator series passed!" << std::endl;
}

void test_signal_basic() {
    std::cout << "Testing Signal basic..." << std::endl;

    Signal s = Signal::long_entry(InstrumentId{1}, now(), 0.8);
    assert(s.is_long());
    assert(s.is_entry());
    assert(std::abs(s.signed_strength() - 0.8) < 0.01);

    Signal short_s = Signal::short_entry(InstrumentId{1}, now(), 0.6);
    assert(short_s.is_short());
    assert(std::abs(short_s.signed_strength() - (-0.6)) < 0.01);

    std::cout << "  Signal basic passed!" << std::endl;
}

void test_signal_filter() {
    std::cout << "Testing SignalFilter..." << std::endl;

    std::vector<Signal> signals = {
        Signal::long_entry(InstrumentId{1}, now(), 0.9),
        Signal::short_entry(InstrumentId{2}, now(), 0.3),
        Signal::long_entry(InstrumentId{3}, now(), 0.7),
    };

    SignalFilter filter;
    filter.min_strength(0.5);

    auto filtered = filter.filter(signals);
    assert(filtered.size() == 2);

    std::cout << "  Filtered to " << filtered.size() << " signals" << std::endl;
    std::cout << "  SignalFilter passed!" << std::endl;
}

void test_signal_aggregator() {
    std::cout << "Testing SignalAggregator..." << std::endl;

    std::vector<Signal> signals = {
        Signal::long_entry(InstrumentId{1}, now(), 0.8),
        Signal::long_entry(InstrumentId{1}, now(), 0.6),
        Signal::short_entry(InstrumentId{1}, now(), 0.2),
    };
    signals[0].confidence = 1.0;
    signals[1].confidence = 0.8;
    signals[2].confidence = 0.5;

    SignalAggregator agg(SignalAggregator::Method::WEIGHTED_AVG);
    auto result = agg.aggregate(signals);

    assert(result.has_value());
    assert(result->is_long());

    std::cout << "  Aggregated: " << to_string(result->direction) << std::endl;
    std::cout << "  SignalAggregator passed!" << std::endl;
}

void test_position_sizer() {
    std::cout << "Testing PositionSizer..." << std::endl;

    double capital = 100000.0;
    double price = 50.0;
    Signal s;

    FixedFractional ff(0.02);
    assert(ff.calculate(capital, price, s) == 40);

    FixedDollar fd(5000.0);
    assert(fd.calculate(capital, price, s) == 100);

    RiskBased rb(0.01, 0.02);
    assert(rb.calculate(capital, price, s) == 1000);

    std::cout << "  PositionSizer passed!" << std::endl;
}

void test_equal_weight_allocator() {
    std::cout << "Testing EqualWeight allocator..." << std::endl;

    std::vector<Signal> signals = {
        Signal::long_entry(InstrumentId{1}, now(), 1.0),
        Signal::long_entry(InstrumentId{2}, now(), 1.0),
        Signal::short_entry(InstrumentId{3}, now(), 1.0),
    };

    EqualWeight ew(0.20);
    auto weights = ew.allocate(signals);

    assert(weights.size() == 3);
    assert(weights[1] > 0);
    assert(weights[3] < 0);

    std::cout << "  Allocated " << weights.size() << " positions" << std::endl;
    std::cout << "  EqualWeight passed!" << std::endl;
}

void test_kelly_criterion() {
    std::cout << "Testing Kelly Criterion..." << std::endl;

    KellyCriterion kelly(0.60, 2.0, 1.0, 0.5);

    double capital = 100000.0;
    double price = 50.0;
    Signal s;

    Quantity qty = kelly.calculate(capital, price, s);
    assert(qty > 0);

    std::cout << "  Kelly %: " << kelly.kelly_pct() * 100 << "%" << std::endl;
    std::cout << "  Kelly Criterion passed!" << std::endl;
}

void test_rebalance_calculation() {
    std::cout << "Testing rebalance calculation..." << std::endl;

    std::unordered_map<uint64_t, double> target_weights = {{1, 0.30}, {2, 0.20}};
    std::unordered_map<uint64_t, Quantity> current_positions = {{1, 50}, {4, 100}};
    std::unordered_map<uint64_t, double> prices = {{1, 100.0}, {2, 50.0}, {4, 10.0}};

    auto trades = calculate_rebalance(target_weights, current_positions, prices, 100000.0, 0.01);

    assert(trades.size() >= 2);

    std::cout << "  Rebalance trades: " << trades.size() << std::endl;
    std::cout << "  Rebalance calculation passed!" << std::endl;
}

void test_sma_crossover_strategy() {
    std::cout << "Testing SMACrossover strategy..." << std::endl;

    SMACrossover strategy(5, 10);

    StrategyConfig config;
    config.name = "Test SMA";
    config.instruments = {InstrumentId{1}};
    config.warmup_bars = 15;

    strategy.initialize(config);

    Timestamp ts{};
    int signal_count = 0;

    for (int i = 0; i < 30; ++i) {
        Bar bar(InstrumentId{1}, ts, 100.0 + i, 101.0 + i, 99.0 + i, 100.5 + i, 1000);
        ts += std::chrono::hours(24);

        auto signals = strategy.on_bar(InstrumentId{1}, bar);
        signal_count += signals.size();
    }

    std::cout << "  Generated " << signal_count << " signals" << std::endl;
    std::cout << "  SMACrossover strategy passed!" << std::endl;
}

void test_bollinger_mean_reversion_strategy() {
    std::cout << "Testing BollingerMeanReversion strategy..." << std::endl;

    BollingerMeanReversion strategy(20, 2.0);

    StrategyConfig config;
    config.instruments = {InstrumentId{1}};
    config.warmup_bars = 25;

    strategy.initialize(config);

    Timestamp ts{};
    for (int i = 0; i < 25; ++i) {
        Bar bar(InstrumentId{1}, ts, 100.0, 101.0, 99.0, 100.0, 1000);
        ts += std::chrono::hours(24);
        strategy.on_bar(InstrumentId{1}, bar);
    }

    Bar extreme_bar(InstrumentId{1}, ts, 90.0, 91.0, 89.0, 90.0, 1000);
    auto signals = strategy.on_bar(InstrumentId{1}, extreme_bar);

    std::cout << "  Signals on extreme move: " << signals.size() << std::endl;
    std::cout << "  BollingerMeanReversion strategy passed!" << std::endl;
}

void test_rsi_momentum_strategy() {
    std::cout << "Testing RSIMomentum strategy..." << std::endl;

    RSIMomentum strategy(14, 30.0, 70.0);

    StrategyConfig config;
    config.instruments = {InstrumentId{1}};
    config.warmup_bars = 20;

    strategy.initialize(config);

    Timestamp ts{};
    double price = 100.0;

    for (int i = 0; i < 25; ++i) {
        price -= 1.0;
        Bar bar(InstrumentId{1}, ts, price + 0.5, price + 1.0, price - 0.5, price, 1000);
        ts += std::chrono::hours(24);
        strategy.on_bar(InstrumentId{1}, bar);
    }

    std::cout << "  RSIMomentum strategy passed!" << std::endl;
}

void test_portfolio_basic() {
    std::cout << "Testing Portfolio basic..." << std::endl;

    Portfolio portfolio(100000.0);

    assert(std::abs(portfolio.cash() - 100000.0) < 0.01);

    portfolio.update_position(InstrumentId{1}, 100, 50.0, "test");
    assert(std::abs(portfolio.cash() - 95000.0) < 0.01);
    assert(portfolio.position_quantity(InstrumentId{1}) == 100);

    std::unordered_map<uint64_t, double> prices = {{1, 55.0}};
    portfolio.update_prices(prices);

    auto stats = portfolio.calculate_stats();
    assert(stats.unrealized_pnl > 0);

    portfolio.update_position(InstrumentId{1}, -100, 55.0, "test");
    assert(portfolio.cash() > 100000.0);

    std::cout << "  Final return: " << portfolio.return_pct() << "%" << std::endl;
    std::cout << "  Portfolio basic passed!" << std::endl;
}

void test_portfolio_stats() {
    std::cout << "Testing Portfolio statistics..." << std::endl;

    Portfolio portfolio(100000.0);

    portfolio.update_position(InstrumentId{1}, 100, 50.0, "long");
    portfolio.update_position(InstrumentId{2}, -50, 40.0, "short");

    std::unordered_map<uint64_t, double> prices = {{1, 50.0}, {2, 40.0}};
    portfolio.update_prices(prices);

    auto stats = portfolio.calculate_stats();

    assert(stats.total_positions == 2);
    assert(stats.long_positions == 1);
    assert(stats.short_positions == 1);

    std::cout << "  Gross exposure: $" << stats.gross_exposure << std::endl;
    std::cout << "  Portfolio stats passed!" << std::endl;
}

void test_portfolio_builder() {
    std::cout << "Testing PortfolioBuilder..." << std::endl;

    auto portfolio = PortfolioBuilder()
                         .capital(50000.0)
                         .add_strategy<SMACrossover>(0.5, 10, 20)
                         .add_strategy<RSIMomentum>(0.3, 14, 30.0, 70.0)
                         .build();

    assert(portfolio->strategy_count() == 2);
    assert(std::abs(portfolio->initial_capital() - 50000.0) < 0.01);

    std::cout << "  Built portfolio with " << portfolio->strategy_count() << " strategies"
              << std::endl;
    std::cout << "  PortfolioBuilder passed!" << std::endl;
}

int main() {
    std::cout << "=== Strategy Framework Tests ===" << std::endl << std::endl;

    test_sma();
    test_ema();
    test_rsi();
    test_macd();
    test_bollinger_bands();
    test_atr();
    test_stochastic();
    test_indicator_series();

    test_signal_basic();
    test_signal_filter();
    test_signal_aggregator();

    test_position_sizer();
    test_equal_weight_allocator();
    test_kelly_criterion();
    test_rebalance_calculation();

    test_sma_crossover_strategy();
    test_bollinger_mean_reversion_strategy();
    test_rsi_momentum_strategy();

    test_portfolio_basic();
    test_portfolio_stats();
    test_portfolio_builder();

    std::cout << std::endl << "All strategy framework tests passed!" << std::endl;
    return 0;
}
