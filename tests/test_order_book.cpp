/**
 * @file test_order_book.cpp
 * @brief Unit tests for order book
 */

#include <trading/order_book.hpp>
#include <iostream>
#include <cassert>
#include <cmath>

using namespace trading;

void test_order_book_basic() {
    std::cout << "Testing OrderBook basic operations..." << std::endl;

    InstrumentId inst{1};
    OrderBook book(inst);

    // Initially empty
    assert(!book.best_bid().has_value());
    assert(!book.best_ask().has_value());
    assert(!book.is_valid());

    // Add bids
    book.update_bid(Price::from_double(99.0), 100);
    book.update_bid(Price::from_double(98.0), 200);
    book.update_bid(Price::from_double(97.0), 300);

    // Add asks
    book.update_ask(Price::from_double(101.0), 100);
    book.update_ask(Price::from_double(102.0), 200);
    book.update_ask(Price::from_double(103.0), 300);

    // Check best bid/ask
    assert(book.best_bid().has_value());
    assert(book.best_ask().has_value());
    assert(std::abs(book.best_bid()->price.to_double() - 99.0) < 0.01);
    assert(std::abs(book.best_ask()->price.to_double() - 101.0) < 0.01);

    // Check validity
    assert(book.is_valid());
    assert(!book.is_crossed());

    // Check mid price
    auto mid = book.mid_price();
    assert(mid.has_value());
    assert(std::abs(mid->to_double() - 100.0) < 0.01);

    // Check spread
    auto spread = book.spread_ticks();
    assert(spread.has_value());
    assert(*spread == Price::from_double(2.0).ticks());

    std::cout << "  Basic operations passed!" << std::endl;
}

void test_order_book_updates() {
    std::cout << "Testing OrderBook updates..." << std::endl;

    OrderBook book(InstrumentId{1});

    book.update_bid(Price::from_double(100.0), 1000);
    book.update_ask(Price::from_double(101.0), 1000);

    // Update existing level
    book.update_bid(Price::from_double(100.0), 2000);
    assert(book.best_bid()->total_quantity == 2000);

    // Remove level
    book.update_bid(Price::from_double(100.0), 0);
    assert(!book.best_bid().has_value());

    // Add new best
    book.update_bid(Price::from_double(100.5), 500);
    assert(std::abs(book.best_bid()->price.to_double() - 100.5) < 0.01);

    std::cout << "  Updates passed!" << std::endl;
}

void test_order_book_snapshot() {
    std::cout << "Testing OrderBook snapshot..." << std::endl;

    OrderBook book(InstrumentId{1});

    // Add multiple levels
    for (int i = 0; i < 15; ++i) {
        book.update_bid(Price::from_double(100.0 - i * 0.1), 100 + i * 10);
        book.update_ask(Price::from_double(100.1 + i * 0.1), 100 + i * 10);
    }

    auto snap = book.snapshot();

    assert(snap.instrument.value == 1);
    assert(snap.is_valid());
    assert(snap.bid_count == MAX_BOOK_LEVELS);
    assert(snap.ask_count == MAX_BOOK_LEVELS);

    // Best bid/ask should be correct
    assert(std::abs(snap.best_bid().to_double() - 100.0) < 0.01);
    assert(std::abs(snap.best_ask().to_double() - 100.1) < 0.01);

    // Levels should be sorted correctly
    for (int i = 1; i < snap.bid_count; ++i) {
        assert(snap.bids[i - 1].price > snap.bids[i].price); // Descending
    }
    for (int i = 1; i < snap.ask_count; ++i) {
        assert(snap.asks[i - 1].price < snap.asks[i].price); // Ascending
    }

    std::cout << "  Snapshot passed!" << std::endl;
}

void test_order_book_imbalance() {
    std::cout << "Testing OrderBook imbalance..." << std::endl;

    OrderBook book(InstrumentId{1});

    // Equal sides
    book.update_bid(Price::from_double(100.0), 1000);
    book.update_ask(Price::from_double(101.0), 1000);

    double imb = book.imbalance(1);
    assert(std::abs(imb) < 0.01);

    // More bids
    book.update_bid(Price::from_double(100.0), 2000);
    imb = book.imbalance(1);
    assert(imb > 0); // Positive = more bids

    // More asks
    book.update_bid(Price::from_double(100.0), 500);
    book.update_ask(Price::from_double(101.0), 1500);
    imb = book.imbalance(1);
    assert(imb < 0); // Negative = more asks

    std::cout << "  Imbalance passed!" << std::endl;
}

void test_order_book_vwap() {
    std::cout << "Testing OrderBook VWAP..." << std::endl;

    OrderBook book(InstrumentId{1});

    book.update_bid(Price::from_double(100.0), 100);
    book.update_bid(Price::from_double(99.0), 200);
    book.update_ask(Price::from_double(101.0), 100);
    book.update_ask(Price::from_double(102.0), 200);

    // VWAP for buying 150 shares
    auto vwap_buy = book.vwap_buy(150);
    assert(vwap_buy.has_value());
    // (100 * 101 + 50 * 102) / 150 = 101.33...
    assert(vwap_buy->to_double() > 101.0 && vwap_buy->to_double() < 102.0);

    // VWAP for selling 150 shares
    auto vwap_sell = book.vwap_sell(150);
    assert(vwap_sell.has_value());
    // (100 * 100 + 50 * 99) / 150 = 99.67...
    assert(vwap_sell->to_double() > 99.0 && vwap_sell->to_double() < 100.0);

    // Not enough liquidity
    auto vwap_too_much = book.vwap_buy(1000);
    assert(!vwap_too_much.has_value());

    std::cout << "  VWAP passed!" << std::endl;
}

void test_order_book_trade() {
    std::cout << "Testing OrderBook trade application..." << std::endl;

    OrderBook book(InstrumentId{1});

    book.update_bid(Price::from_double(100.0), 1000);
    book.update_ask(Price::from_double(101.0), 1000);

    // Buy aggressor takes from asks
    book.apply_trade(Side::BUY, Price::from_double(101.0), 300);
    assert(book.best_ask()->total_quantity == 700);

    // Sell aggressor takes from bids
    book.apply_trade(Side::SELL, Price::from_double(100.0), 500);
    assert(book.best_bid()->total_quantity == 500);

    // Take all remaining
    book.apply_trade(Side::BUY, Price::from_double(101.0), 700);
    assert(!book.best_ask().has_value() || book.best_ask()->price > Price::from_double(101.0));

    std::cout << "  Trade application passed!" << std::endl;
}

void test_order_book_manager() {
    std::cout << "Testing OrderBookManager..." << std::endl;

    OrderBookManager manager;

    InstrumentId inst1{1};
    InstrumentId inst2{2};

    // Get creates new book
    auto& book1 = manager.get_book(inst1);
    book1.update_bid(Price::from_double(100.0), 100);

    // Get same book
    auto& book1_again = manager.get_book(inst1);
    assert(book1_again.best_bid().has_value());

    // Get different book
    auto& book2 = manager.get_book(inst2);
    assert(!book2.best_bid().has_value());

    // try_get on non-existent
    auto* book3 = manager.try_get_book(InstrumentId{3});
    assert(book3 == nullptr);

    assert(manager.size() == 2);

    std::cout << "  Manager passed!" << std::endl;
}

int main() {
    std::cout << "=== Order Book Tests ===" << std::endl << std::endl;

    test_order_book_basic();
    test_order_book_updates();
    test_order_book_snapshot();
    test_order_book_imbalance();
    test_order_book_vwap();
    test_order_book_trade();
    test_order_book_manager();

    std::cout << std::endl << "All tests passed!" << std::endl;
    return 0;
}
