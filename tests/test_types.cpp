/**
 * @file test_types.cpp
 * @brief Unit tests for core types
 */

#include <trading/types.hpp>
#include <iostream>
#include <cassert>
#include <cmath>
#include <thread>

using namespace trading;

void test_price() {
    std::cout << "Testing Price..." << std::endl;

    // Construction
    Price p1;
    assert(p1.ticks() == 0);
    assert(p1.is_zero());

    Price p2(1000000);
    assert(p2.ticks() == 1000000);

    // From double
    Price p3 = Price::from_double(100.50);
    assert(std::abs(p3.to_double() - 100.50) < 0.0001);

    // Arithmetic
    Price p4 = Price::from_double(10.0);
    Price p5 = Price::from_double(5.0);

    assert((p4 + p5).to_double() == 15.0);
    assert((p4 - p5).to_double() == 5.0);
    assert((p4 * 2).to_double() == 20.0);
    assert((p4 / 2).to_double() == 5.0);

    // Comparison
    assert(p4 > p5);
    assert(p5 < p4);
    assert(p4 != p5);
    assert(Price::from_double(10.0) == p4);

    std::cout << "  Price tests passed!" << std::endl;
}

void test_identifiers() {
    std::cout << "Testing Identifiers..." << std::endl;

    // InstrumentId
    InstrumentId i1;
    assert(!i1.is_valid());

    InstrumentId i2(123);
    assert(i2.is_valid());
    assert(i2.value == 123);

    InstrumentId i3(123);
    assert(i2 == i3);

    // OrderId
    OrderId o1;
    assert(!o1.is_valid());

    OrderId o2(456);
    assert(o2.is_valid());

    std::cout << "  Identifier tests passed!" << std::endl;
}

void test_side() {
    std::cout << "Testing Side..." << std::endl;

    assert(opposite(Side::BUY) == Side::SELL);
    assert(opposite(Side::SELL) == Side::BUY);

    assert(std::string(to_string(Side::BUY)) == "BUY");
    assert(std::string(to_string(Side::SELL)) == "SELL");

    std::cout << "  Side tests passed!" << std::endl;
}

void test_order_status() {
    std::cout << "Testing OrderStatus..." << std::endl;

    assert(is_active(OrderStatus::PENDING_NEW));
    assert(is_active(OrderStatus::NEW));
    assert(is_active(OrderStatus::PARTIALLY_FILLED));
    assert(!is_active(OrderStatus::FILLED));
    assert(!is_active(OrderStatus::CANCELLED));

    assert(!is_terminal(OrderStatus::NEW));
    assert(is_terminal(OrderStatus::FILLED));
    assert(is_terminal(OrderStatus::CANCELLED));
    assert(is_terminal(OrderStatus::REJECTED));

    std::cout << "  OrderStatus tests passed!" << std::endl;
}

void test_book_level() {
    std::cout << "Testing BookLevel..." << std::endl;

    BookLevel bl1;
    assert(!bl1.is_valid());

    BookLevel bl2(Price::from_double(100.0), 1000, 5);
    assert(bl2.is_valid());
    assert(bl2.price.to_double() == 100.0);
    assert(bl2.quantity == 1000);
    assert(bl2.order_count == 5);

    std::cout << "  BookLevel tests passed!" << std::endl;
}

void test_order() {
    std::cout << "Testing Order..." << std::endl;

    Order order{};
    order.id = OrderId{1};
    order.instrument = InstrumentId{100};
    order.side = Side::BUY;
    order.type = OrderType::LIMIT;
    order.price = Price::from_double(50.0);
    order.quantity = 100;
    order.filled_quantity = 30;
    order.status = OrderStatus::PARTIALLY_FILLED;

    assert(order.remaining() == 70);
    assert(order.is_active());
    assert(!order.is_terminal());
    assert(order.is_buy());
    assert(!order.is_sell());

    // Check size constraint
    std::cout << "  Order size: " << sizeof(Order) << " bytes" << std::endl;
    assert(sizeof(Order) <= 2 * CACHE_LINE_SIZE);

    std::cout << "  Order tests passed!" << std::endl;
}

void test_timestamp() {
    std::cout << "Testing Timestamp..." << std::endl;

    Timestamp t1 = now();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    Timestamp t2 = now();

    assert(t2 > t1);

    auto diff_us = to_micros(t2 - t1);
    assert(diff_us >= 10000); // At least 10ms

    std::cout << "  Timestamp tests passed!" << std::endl;
}

int main() {
    std::cout << "=== Core Types Tests ===" << std::endl << std::endl;

    test_price();
    test_identifiers();
    test_side();
    test_order_status();
    test_book_level();
    test_order();
    test_timestamp();

    std::cout << std::endl << "All tests passed!" << std::endl;
    return 0;
}
