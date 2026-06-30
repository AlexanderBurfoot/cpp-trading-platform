/**
 * @file test_order_manager.cpp
 * @brief Unit tests for order management
 */

#include <trading/order_manager.hpp>
#include <trading/risk.hpp>
#include <iostream>
#include <cassert>
#include <cmath>

using namespace trading;

void test_order_submission() {
    std::cout << "Testing order submission..." << std::endl;

    OrderManager om;

    NewOrderRequest req;
    req.instrument = InstrumentId{1};
    req.side = Side::BUY;
    req.type = OrderType::LIMIT;
    req.tif = TimeInForce::DAY;
    req.price = Price::from_double(100.0);
    req.quantity = 100;
    req.venue = VenueId::SIMULATOR;

    auto result = om.submit_order(req);

    assert(result.success);
    assert(result.order_id.is_valid());

    // Verify order in store
    auto order = om.get_order(result.order_id);
    assert(order.has_value());
    assert(order->instrument == req.instrument);
    assert(order->side == req.side);
    assert(order->quantity == req.quantity);
    assert(order->status == OrderStatus::PENDING_NEW);

    std::cout << "  Order submission passed!" << std::endl;
}

void test_order_validation() {
    std::cout << "Testing order validation..." << std::endl;

    OrderManager om;

    // Invalid instrument
    NewOrderRequest req;
    req.instrument = InstrumentId{0}; // Invalid
    req.side = Side::BUY;
    req.type = OrderType::LIMIT;
    req.price = Price::from_double(100.0);
    req.quantity = 100;

    auto result = om.submit_order(req);
    assert(!result.success);

    // Zero quantity
    req.instrument = InstrumentId{1};
    req.quantity = 0;
    result = om.submit_order(req);
    assert(!result.success);

    // Limit order without price
    req.quantity = 100;
    req.price = Price::zero();
    result = om.submit_order(req);
    assert(!result.success);

    std::cout << "  Order validation passed!" << std::endl;
}

void test_order_events() {
    std::cout << "Testing order events..." << std::endl;

    OrderManager om;

    int event_count = 0;
    OrderEvent::Type last_event_type;

    om.subscribe([&](const OrderEvent& event) {
        event_count++;
        last_event_type = event.type;
    });

    NewOrderRequest req;
    req.instrument = InstrumentId{1};
    req.side = Side::BUY;
    req.type = OrderType::LIMIT;
    req.price = Price::from_double(100.0);
    req.quantity = 100;
    req.venue = VenueId::SIMULATOR;

    auto result = om.submit_order(req);

    assert(event_count == 1);
    assert(last_event_type == OrderEvent::Type::NEW);

    // Simulate ack
    om.on_order_ack(result.order_id, ExchangeOrderId{1000});
    assert(event_count == 2);
    assert(last_event_type == OrderEvent::Type::ACKNOWLEDGED);

    // Verify order status updated
    auto order = om.get_order(result.order_id);
    assert(order->status == OrderStatus::NEW);
    assert(order->exchange_id.value == 1000);

    std::cout << "  Order events passed!" << std::endl;
}

void test_order_fills() {
    std::cout << "Testing order fills..." << std::endl;

    OrderManager om;

    NewOrderRequest req;
    req.instrument = InstrumentId{1};
    req.side = Side::BUY;
    req.type = OrderType::LIMIT;
    req.price = Price::from_double(100.0);
    req.quantity = 100;
    req.venue = VenueId::SIMULATOR;

    auto result = om.submit_order(req);
    om.on_order_ack(result.order_id, ExchangeOrderId{1});

    // Partial fill
    om.on_fill(result.order_id, Price::from_double(100.0), 30, 1001);

    auto order = om.get_order(result.order_id);
    assert(order->status == OrderStatus::PARTIALLY_FILLED);
    assert(order->filled_quantity == 30);
    assert(order->remaining() == 70);

    // Complete fill
    om.on_fill(result.order_id, Price::from_double(100.0), 70, 1002);

    order = om.get_order(result.order_id);
    assert(order->status == OrderStatus::FILLED);
    assert(order->filled_quantity == 100);
    assert(order->remaining() == 0);

    std::cout << "  Order fills passed!" << std::endl;
}

void test_order_cancel() {
    std::cout << "Testing order cancellation..." << std::endl;

    OrderManager om;

    NewOrderRequest req;
    req.instrument = InstrumentId{1};
    req.side = Side::BUY;
    req.type = OrderType::LIMIT;
    req.price = Price::from_double(100.0);
    req.quantity = 100;
    req.venue = VenueId::SIMULATOR;

    auto result = om.submit_order(req);
    om.on_order_ack(result.order_id, ExchangeOrderId{1});

    // Cancel
    auto cancel_result = om.cancel_order({result.order_id});
    assert(cancel_result.success);

    auto order = om.get_order(result.order_id);
    assert(order->status == OrderStatus::PENDING_CANCEL);

    // Simulate cancel confirmation
    om.on_cancel(result.order_id);

    order = om.get_order(result.order_id);
    assert(order->status == OrderStatus::CANCELLED);
    assert(!order->is_active());

    std::cout << "  Order cancellation passed!" << std::endl;
}

void test_position_tracking() {
    std::cout << "Testing position tracking..." << std::endl;

    OrderManager om;
    InstrumentId inst{1};

    // Initial position should be zero
    auto pos = om.get_position(inst);
    assert(pos.quantity == 0);

    // Buy order + fill
    NewOrderRequest buy_req;
    buy_req.instrument = inst;
    buy_req.side = Side::BUY;
    buy_req.type = OrderType::LIMIT;
    buy_req.price = Price::from_double(100.0);
    buy_req.quantity = 100;
    buy_req.venue = VenueId::SIMULATOR;

    auto result = om.submit_order(buy_req);
    om.on_order_ack(result.order_id, ExchangeOrderId{1});
    om.on_fill(result.order_id, Price::from_double(100.0), 100, 1);

    pos = om.get_position(inst);
    assert(pos.quantity == 100);
    assert(std::abs(pos.average_price.to_double() - 100.0) < 0.01);

    // Sell order + fill (reduce position)
    NewOrderRequest sell_req;
    sell_req.instrument = inst;
    sell_req.side = Side::SELL;
    sell_req.type = OrderType::LIMIT;
    sell_req.price = Price::from_double(102.0);
    sell_req.quantity = 50;
    sell_req.venue = VenueId::SIMULATOR;

    result = om.submit_order(sell_req);
    om.on_order_ack(result.order_id, ExchangeOrderId{2});
    om.on_fill(result.order_id, Price::from_double(102.0), 50, 2);

    pos = om.get_position(inst);
    assert(pos.quantity == 50);
    // Realized PnL: 50 * (102 - 100) = 100
    assert(pos.realized_pnl.to_double() > 0);

    std::cout << "  Position tracking passed!" << std::endl;
}

void test_order_store() {
    std::cout << "Testing order store..." << std::endl;

    OrderManager om;
    InstrumentId inst1{1};
    InstrumentId inst2{2};

    // Submit multiple orders
    for (int i = 0; i < 5; ++i) {
        NewOrderRequest req;
        req.instrument = inst1;
        req.side = Side::BUY;
        req.type = OrderType::LIMIT;
        req.price = Price::from_double(100.0 + i);
        req.quantity = 100;
        req.venue = VenueId::SIMULATOR;
        om.submit_order(req);
    }

    for (int i = 0; i < 3; ++i) {
        NewOrderRequest req;
        req.instrument = inst2;
        req.side = Side::SELL;
        req.type = OrderType::LIMIT;
        req.price = Price::from_double(200.0 + i);
        req.quantity = 50;
        req.venue = VenueId::SIMULATOR;
        om.submit_order(req);
    }

    // Check counts
    assert(om.order_store().total_count() == 8);
    assert(om.order_store().active_count() == 8);

    // Check by instrument
    auto orders1 = om.order_store().active_orders_for(inst1);
    assert(orders1.size() == 5);

    auto orders2 = om.order_store().active_orders_for(inst2);
    assert(orders2.size() == 3);

    std::cout << "  Order store passed!" << std::endl;
}

void test_cancel_all() {
    std::cout << "Testing cancel all..." << std::endl;

    OrderManager om;
    InstrumentId inst1{1};
    InstrumentId inst2{2};

    // Submit orders for two instruments
    std::vector<OrderId> order_ids;

    for (int i = 0; i < 3; ++i) {
        NewOrderRequest req;
        req.instrument = inst1;
        req.side = Side::BUY;
        req.type = OrderType::LIMIT;
        req.price = Price::from_double(100.0);
        req.quantity = 100;
        req.venue = VenueId::SIMULATOR;

        auto result = om.submit_order(req);
        om.on_order_ack(result.order_id, ExchangeOrderId{static_cast<uint64_t>(i + 1)});
        order_ids.push_back(result.order_id);
    }

    for (int i = 0; i < 2; ++i) {
        NewOrderRequest req;
        req.instrument = inst2;
        req.side = Side::SELL;
        req.type = OrderType::LIMIT;
        req.price = Price::from_double(200.0);
        req.quantity = 50;
        req.venue = VenueId::SIMULATOR;

        auto result = om.submit_order(req);
        om.on_order_ack(result.order_id, ExchangeOrderId{static_cast<uint64_t>(i + 10)});
        order_ids.push_back(result.order_id);
    }

    // Cancel all for inst1
    size_t cancelled = om.cancel_all(inst1);
    assert(cancelled == 3);

    // inst2 orders should still be active
    auto active = om.order_store().active_orders_for(inst2);
    assert(active.size() == 2);

    // Cancel all remaining
    cancelled = om.cancel_all();
    assert(cancelled == 2);

    std::cout << "  Cancel all passed!" << std::endl;
}

void test_statistics() {
    std::cout << "Testing statistics..." << std::endl;

    OrderManager om;

    NewOrderRequest req;
    req.instrument = InstrumentId{1};
    req.side = Side::BUY;
    req.type = OrderType::LIMIT;
    req.price = Price::from_double(100.0);
    req.quantity = 100;
    req.venue = VenueId::SIMULATOR;

    // Submit and fill some orders
    for (int i = 0; i < 5; ++i) {
        auto result = om.submit_order(req);
        om.on_order_ack(result.order_id, ExchangeOrderId{static_cast<uint64_t>(i)});
        om.on_fill(result.order_id, req.price, req.quantity, i);
    }

    // Submit and cancel some orders
    for (int i = 0; i < 3; ++i) {
        auto result = om.submit_order(req);
        om.on_order_ack(result.order_id, ExchangeOrderId{static_cast<uint64_t>(i + 100)});
        om.cancel_order({result.order_id});
        om.on_cancel(result.order_id);
    }

    const auto& stats = om.stats();
    assert(stats.orders_submitted.load() == 8);
    assert(stats.orders_acknowledged.load() == 8);
    assert(stats.orders_filled.load() == 5);
    assert(stats.orders_cancelled.load() == 3);

    std::cout << "  Statistics passed!" << std::endl;
}

int main() {
    std::cout << "=== Order Manager Tests ===" << std::endl << std::endl;

    test_order_submission();
    test_order_validation();
    test_order_events();
    test_order_fills();
    test_order_cancel();
    test_position_tracking();
    test_order_store();
    test_cancel_all();
    test_statistics();

    std::cout << std::endl << "All tests passed!" << std::endl;
    return 0;
}
