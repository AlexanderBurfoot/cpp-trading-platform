/**
 * @file main.cpp
 * @brief Example trading application
 * 
 * This example demonstrates how to use the trading platform:
 * 1. Initialize the platform
 * 2. Subscribe to market data
 * 3. Implement a simple market making strategy
 * 4. Manage orders and positions
 */

#include <trading/platform.hpp>

#include <iostream>
#include <iomanip>
#include <thread>
#include <chrono>
#include <csignal>
#include <atomic>
#include <random>

using namespace trading;

// Global flag for signal handling
std::atomic<bool> g_running{true};

void signal_handler(int signal) {
    std::cout << "\nReceived signal " << signal << ", shutting down..." << std::endl;
    g_running.store(false);
}

/**
 * @brief Simple market making strategy
 * 
 * This is a toy example - real strategies are much more sophisticated.
 */
class SimpleMarketMaker {
public:
    SimpleMarketMaker(TradingPlatform& platform, InstrumentId instrument)
        : platform_(platform), instrument_(instrument), spread_ticks_(20) // 20 tick spread
          ,
          quote_size_(100) // 100 shares per side
          ,
          max_position_(1000) {} // Max 1000 shares

    void on_book_update(const OrderBookSnapshot& book) {
        if (book.instrument != instrument_) return;
        if (!book.is_valid()) return;

        // Calculate our quote prices
        Price mid = book.mid_price();
        Price our_bid(mid.ticks() - spread_ticks_ / 2);
        Price our_ask(mid.ticks() + spread_ticks_ / 2);

        // Get current position
        auto position = platform_.get_position(instrument_);

        // Skew quotes based on position
        // If long, lower bid (less eager to buy), raise ask (more eager to sell)
        int64_t skew = position.quantity / 100; // 1 tick per 100 shares
        our_bid = Price(our_bid.ticks() - skew);
        our_ask = Price(our_ask.ticks() - skew);

        // Determine sizes (reduce if near position limit)
        Quantity bid_size = quote_size_;
        Quantity ask_size = quote_size_;

        if (position.quantity > max_position_ / 2) {
            bid_size = quote_size_ / 2; // Reduce bid size when long
        }
        if (position.quantity < -max_position_ / 2) {
            ask_size = quote_size_ / 2; // Reduce ask size when short
        }

        // Cancel existing quotes if prices changed significantly
        if (bid_order_.is_valid()) {
            auto order = platform_.get_order(bid_order_);
            if (order && std::abs(order->price.ticks() - our_bid.ticks()) > 2) {
                platform_.cancel_order(bid_order_);
                bid_order_ = OrderId{};
            }
        }

        if (ask_order_.is_valid()) {
            auto order = platform_.get_order(ask_order_);
            if (order && std::abs(order->price.ticks() - our_ask.ticks()) > 2) {
                platform_.cancel_order(ask_order_);
                ask_order_ = OrderId{};
            }
        }

        // Send new quotes if we don't have working orders
        if (!bid_order_.is_valid() && position.quantity < max_position_) {
            NewOrderRequest req;
            req.instrument = instrument_;
            req.side = Side::BUY;
            req.type = OrderType::LIMIT;
            req.tif = TimeInForce::DAY;
            req.price = our_bid;
            req.quantity = bid_size;
            req.venue = VenueId::SIMULATOR;

            auto result = platform_.submit_order(req);
            if (result.success) {
                bid_order_ = result.order_id;
            }
        }

        if (!ask_order_.is_valid() && position.quantity > -max_position_) {
            NewOrderRequest req;
            req.instrument = instrument_;
            req.side = Side::SELL;
            req.type = OrderType::LIMIT;
            req.tif = TimeInForce::DAY;
            req.price = our_ask;
            req.quantity = ask_size;
            req.venue = VenueId::SIMULATOR;

            auto result = platform_.submit_order(req);
            if (result.success) {
                ask_order_ = result.order_id;
            }
        }
    }

    void on_order_event(const OrderEvent& event) {
        if (event.order.instrument != instrument_) return;

        // Track our order IDs
        if (event.type == OrderEvent::Type::FILL || event.type == OrderEvent::Type::CANCELLED ||
            event.type == OrderEvent::Type::REJECTED) {

            if (event.order.id == bid_order_) {
                bid_order_ = OrderId{};
            } else if (event.order.id == ask_order_) {
                ask_order_ = OrderId{};
            }
        }

        // Log fills
        if (event.type == OrderEvent::Type::FILL) {
            std::cout << "[FILL] " << to_string(event.order.side) << " " << event.fill_quantity
                      << " @ " << std::fixed << std::setprecision(4) << event.fill_price.to_double()
                      << std::endl;
        }
    }

private:
    TradingPlatform& platform_;
    InstrumentId instrument_;

    int64_t spread_ticks_;
    Quantity quote_size_;
    SignedQuantity max_position_;

    OrderId bid_order_;
    OrderId ask_order_;
};

/**
 * @brief Generate simulated market data
 */
void generate_market_data(TradingPlatform& platform, InstrumentId instrument) {
    auto& book = platform.book_manager().get_book(instrument);

    // Initialize with some levels
    Price base_price = Price::from_double(100.0);

    for (int i = 0; i < 5; ++i) {
        book.update_bid(Price(base_price.ticks() - (i + 1) * 10), 1000 - i * 100);
        book.update_ask(Price(base_price.ticks() + (i + 1) * 10), 1000 - i * 100);
    }

    // Simulate price movement
    int64_t price_offset = 0;
    int direction = 1;

    std::mt19937 rng{std::random_device{}()};
    std::uniform_int_distribution<int> size_jitter(0, 999);

    while (g_running.load()) {
        // Random walk
        price_offset += direction;
        if (price_offset > 50 || price_offset < -50) {
            direction = -direction;
        }

        Price current_mid(base_price.ticks() + price_offset);

        // Update book
        book.update_bid(Price(current_mid.ticks() - 10), 500 + size_jitter(rng));
        book.update_ask(Price(current_mid.ticks() + 10), 500 + size_jitter(rng));

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

void print_stats(const TradingPlatform& platform) {
    auto stats = platform.get_stats();

    std::cout << "\n=== Platform Statistics ===" << std::endl;
    std::cout << "Market Data:" << std::endl;
    std::cout << "  Messages: " << stats.md_messages_processed << std::endl;
    std::cout << "  Avg Latency: " << std::fixed << std::setprecision(2) << stats.md_avg_latency_us
              << " us" << std::endl;

    std::cout << "Orders:" << std::endl;
    std::cout << "  Submitted: " << stats.orders_submitted << std::endl;
    std::cout << "  Filled: " << stats.orders_filled << std::endl;
    std::cout << "  Cancelled: " << stats.orders_cancelled << std::endl;
    std::cout << "  Rejected: " << stats.orders_rejected << std::endl;

    std::cout << "Risk:" << std::endl;
    std::cout << "  Checks Passed: " << stats.risk_checks_passed << std::endl;
    std::cout << "  Checks Failed: " << stats.risk_checks_failed << std::endl;

    std::cout << "P&L:" << std::endl;
    std::cout << "  Realized: $" << std::fixed << std::setprecision(2) << stats.realized_pnl
              << std::endl;
    std::cout << "  Unrealized: $" << stats.unrealized_pnl << std::endl;
    std::cout << "  Total: $" << (stats.realized_pnl + stats.unrealized_pnl) << std::endl;
}

int main(int argc, char* argv[]) {
    std::cout << "=== Core Real-Time Trading Platform ===" << std::endl;
    std::cout << "Educational Implementation" << std::endl << std::endl;

    // Set up signal handling
    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);

    // Configure platform
    PlatformConfig config;
    config.name = "demo-platform";
    config.verbose = true;

    // Add a simulated gateway
    GatewayConfig gw_config;
    gw_config.name = "simulator";
    gw_config.venue_id = VenueId::SIMULATOR;
    gw_config.host = "localhost";
    gw_config.port = 9000;
    gw_config.max_orders_per_second = 100;
    config.gateways.push_back(gw_config);

    // Set risk limits
    config.risk_limits.max_loss = Price::from_double(10000);
    config.risk_limits.max_orders_per_second = 50;

    // Create platform
    TradingPlatform platform(config);

    // Set instrument-specific limits
    InstrumentId test_instrument{1};
    InstrumentRiskLimits inst_limits;
    inst_limits.instrument = test_instrument;
    inst_limits.max_long_position = 5000;
    inst_limits.max_short_position = 5000;
    inst_limits.max_order_size = 500;
    platform.set_instrument_limits(test_instrument, inst_limits);

    // Create strategy
    SimpleMarketMaker strategy(platform, test_instrument);

    // Subscribe to events
    platform.on_book_update(
        [&strategy](const OrderBookSnapshot& book) { strategy.on_book_update(book); });

    platform.on_order_event(
        [&strategy](const OrderEvent& event) { strategy.on_order_event(event); });

    // Start platform
    platform.start();

    // Start market data simulation in background
    std::thread md_thread(generate_market_data, std::ref(platform), test_instrument);

    std::cout << "\nPlatform running. Press Ctrl+C to stop.\n" << std::endl;

    // Main loop - print stats periodically
    while (g_running.load()) {
        std::this_thread::sleep_for(std::chrono::seconds(5));
        if (g_running.load()) {
            print_stats(platform);

            // Print position
            auto pos = platform.get_position(test_instrument);
            std::cout << "\nPosition: " << pos.quantity << " shares" << std::endl;
            std::cout << "Active Orders: " << platform.active_orders().size() << std::endl;
        }
    }

    // Cleanup
    std::cout << "\nShutting down..." << std::endl;

    platform.stop();

    if (md_thread.joinable()) {
        md_thread.join();
    }

    // Final stats
    print_stats(platform);

    std::cout << "\nGoodbye!" << std::endl;
    return 0;
}
