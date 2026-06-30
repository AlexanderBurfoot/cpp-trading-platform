#pragma once

/**
 * @file platform.hpp
 * @brief Main trading platform - integrates all components
 * 
 * This is the top-level class that:
 * 1. Initializes all components
 * 2. Wires them together
 * 3. Provides a unified interface for trading operations
 */

#ifndef TRADING_PLATFORM_HPP
#define TRADING_PLATFORM_HPP

#include "types.hpp"
#include "lockfree.hpp"
#include "order_book.hpp"
#include "market_data.hpp"
#include "order_manager.hpp"
#include "gateway.hpp"
#include "risk.hpp"
#include "pricing/pricing_engine.hpp"

#include <memory>
#include <string>
#include <atomic>
#include <thread>
#include <iostream>

namespace trading {

//=============================================================================
// Platform Configuration
//=============================================================================

struct PlatformConfig {
    std::string name = "trading-platform";

    // Component configurations
    std::vector<GatewayConfig> gateways;
    GlobalRiskLimits risk_limits;

    // Default instrument limits
    InstrumentRiskLimits default_instrument_limits;

    // Logging
    bool verbose = false;
};

//=============================================================================
// Platform Statistics
//=============================================================================

struct PlatformStats {
    // Market data stats
    uint64_t md_messages_received = 0;
    uint64_t md_messages_processed = 0;
    double md_avg_latency_us = 0.0;

    // Order stats
    uint64_t orders_submitted = 0;
    uint64_t orders_filled = 0;
    uint64_t orders_cancelled = 0;
    uint64_t orders_rejected = 0;

    // Risk stats
    uint64_t risk_checks_passed = 0;
    uint64_t risk_checks_failed = 0;

    // P&L
    double realized_pnl = 0.0;
    double unrealized_pnl = 0.0;
};

//=============================================================================
// Trading Platform
//=============================================================================

/**
 * @brief Main trading platform class
 * 
 * Usage:
 *   PlatformConfig config;
 *   // ... configure ...
 *   
 *   TradingPlatform platform(config);
 *   platform.start();
 *   
 *   // Subscribe to events
 *   platform.on_book_update([](const OrderBookSnapshot& book) {
 *       // Handle book update
 *   });
 *   
 *   // Submit orders
 *   auto result = platform.submit_order({...});
 *   
 *   // ... trading logic ...
 *   
 *   platform.stop();
 */
class TradingPlatform {
public:
    explicit TradingPlatform(const PlatformConfig& config = {})
        : config_(config), running_(false), order_manager_(&risk_manager_) {

        // Set up risk limits
        risk_manager_.set_global_limits(config.risk_limits);

        // Create gateways
        for (const auto& gw_config : config.gateways) {
            auto gateway = std::make_unique<ExchangeGateway>(gw_config);

            // Wire gateway callbacks to order manager
            gateway->on_order_ack(
                [this](OrderId id, ExchangeOrderId eid) { order_manager_.on_order_ack(id, eid); });
            gateway->on_fill([this](OrderId id, Price p, Quantity q, uint64_t fid) {
                order_manager_.on_fill(id, p, q, fid);
            });
            gateway->on_cancel([this](OrderId id) { order_manager_.on_cancel(id); });
            gateway->on_reject([this](OrderId id, uint32_t code, const std::string& reason) {
                order_manager_.on_reject(id, code, reason);
            });

            gateway_manager_.add_gateway(std::move(gateway));
        }

        // Set gateway on order manager (use first gateway as default)
        if (!config.gateways.empty()) {
            order_manager_.set_gateway(gateway_manager_.get_gateway(config.gateways[0].venue_id));
        }

        // Wire risk kill switch
        risk_manager_.on_kill_switch([this](RiskRejectCode code, const std::string& msg) {
            if (config_.verbose) {
                std::cerr << "[RISK] Kill switch triggered: " << msg << std::endl;
            }
            // Cancel all orders
            order_manager_.cancel_all();
        });
    }

    ~TradingPlatform() { stop(); }

    //=========================================================================
    // Lifecycle
    //=========================================================================

    void start() {
        if (running_.exchange(true)) return;

        if (config_.verbose) {
            std::cout << "[PLATFORM] Starting " << config_.name << std::endl;
        }

        // Start gateways
        gateway_manager_.start_all();

        // Start market data handler
        market_data_handler_.start();

        if (config_.verbose) {
            std::cout << "[PLATFORM] Started successfully" << std::endl;
        }
    }

    void stop() {
        if (!running_.exchange(false)) return;

        if (config_.verbose) {
            std::cout << "[PLATFORM] Stopping..." << std::endl;
        }

        // Cancel all orders
        order_manager_.cancel_all();

        // Stop components
        market_data_handler_.stop();
        gateway_manager_.stop_all();

        if (config_.verbose) {
            std::cout << "[PLATFORM] Stopped" << std::endl;
        }
    }

    bool is_running() const { return running_.load(); }

    //=========================================================================
    // Market Data
    //=========================================================================

    /**
     * @brief Subscribe to book updates
     */
    void on_book_update(MarketDataHandler::BookUpdateCallback callback) {
        market_data_handler_.subscribe_book_updates(std::move(callback));
    }

    /**
     * @brief Subscribe to trades
     */
    void on_trade(MarketDataHandler::TradeCallback callback) {
        market_data_handler_.subscribe_trades(std::move(callback));
    }

    /**
     * @brief Get order book for instrument
     */
    OrderBookSnapshot get_book(InstrumentId instrument) {
        auto* book = book_manager_.try_get_book(instrument);
        if (!book) return OrderBookSnapshot{};
        return book->snapshot();
    }

    /**
     * @brief Process incoming market data (called by network layer)
     */
    void on_market_data(const uint8_t* data, size_t length) {
        market_data_handler_.on_data(data, length, now());
    }

    //=========================================================================
    // Order Management
    //=========================================================================

    /**
     * @brief Submit a new order
     */
    OrderResult submit_order(const NewOrderRequest& request) {
        if (!running_.load()) {
            return OrderResult::error("Platform not running");
        }

        // Check risk
        auto position = order_manager_.get_position(request.instrument);
        Order temp_order{};
        temp_order.instrument = request.instrument;
        temp_order.side = request.side;
        temp_order.quantity = request.quantity;
        temp_order.price = request.price;

        auto risk_result = risk_manager_.check_order(temp_order, position.quantity);
        if (!risk_result) {
            return OrderResult::error(risk_result.message, static_cast<uint32_t>(risk_result.code));
        }

        return order_manager_.submit_order(request);
    }

    /**
     * @brief Cancel an order
     */
    OrderResult cancel_order(OrderId order_id) { return order_manager_.cancel_order({order_id}); }

    /**
     * @brief Modify an order
     */
    OrderResult modify_order(OrderId order_id, std::optional<Price> new_price = std::nullopt,
                             std::optional<Quantity> new_quantity = std::nullopt) {
        return order_manager_.modify_order({order_id, new_price, new_quantity});
    }

    /**
     * @brief Cancel all orders (optionally for specific instrument)
     */
    size_t cancel_all(std::optional<InstrumentId> instrument = std::nullopt) {
        if (instrument) {
            return order_manager_.cancel_all(*instrument);
        }
        return order_manager_.cancel_all();
    }

    /**
     * @brief Subscribe to order events
     */
    void on_order_event(OrderManager::EventCallback callback) {
        order_manager_.subscribe(std::move(callback));
    }

    /**
     * @brief Get order by ID
     */
    std::optional<Order> get_order(OrderId id) const { return order_manager_.get_order(id); }

    /**
     * @brief Get all active orders
     */
    std::vector<Order> active_orders() const {
        return order_manager_.order_store().active_orders();
    }

    //=========================================================================
    // Position Management
    //=========================================================================

    /**
     * @brief Get position for instrument
     */
    Position get_position(InstrumentId instrument) const {
        return order_manager_.get_position(instrument);
    }

    /**
     * @brief Get all positions
     */
    std::vector<Position> all_positions() const {
        return order_manager_.position_manager().all_positions();
    }

    /**
     * @brief Get total realized P&L
     */
    Price realized_pnl() const { return order_manager_.position_manager().total_realized_pnl(); }

    /**
     * @brief Get total unrealized P&L
     */
    Price unrealized_pnl() const {
        return order_manager_.position_manager().total_unrealized_pnl();
    }

    //=========================================================================
    // Risk Management
    //=========================================================================

    /**
     * @brief Set risk limits for an instrument
     */
    void set_instrument_limits(InstrumentId instrument, const InstrumentRiskLimits& limits) {
        risk_manager_.set_instrument_limits(instrument, limits);
    }

    /**
     * @brief Trigger emergency stop
     */
    void emergency_stop() {
        risk_manager_.trigger_kill_switch(RiskRejectCode::GLOBAL_HALT, "Manual emergency stop");
    }

    /**
     * @brief Check if trading is enabled
     */
    bool is_trading_enabled() const { return risk_manager_.is_trading_enabled(); }

    //=========================================================================
    // Statistics
    //=========================================================================

    PlatformStats get_stats() const {
        PlatformStats stats;

        // Market data stats
        const auto& md_stats = market_data_handler_.statistics();
        stats.md_messages_received = md_stats.messages_received.load();
        stats.md_messages_processed = md_stats.messages_processed.load();
        stats.md_avg_latency_us = md_stats.average_latency_us();

        // Order stats
        const auto& om_stats = order_manager_.stats();
        stats.orders_submitted = om_stats.orders_submitted.load();
        stats.orders_filled = om_stats.orders_filled.load();
        stats.orders_cancelled = om_stats.orders_cancelled.load();
        stats.orders_rejected = om_stats.orders_rejected.load();

        // Risk stats
        const auto& risk_stats = risk_manager_.stats();
        stats.risk_checks_passed = risk_stats.checks_passed.load();
        stats.risk_checks_failed = risk_stats.checks_failed.load();

        // P&L
        stats.realized_pnl = realized_pnl().to_double();
        stats.unrealized_pnl = unrealized_pnl().to_double();

        return stats;
    }

    //=========================================================================
    // Component Access (for advanced usage)
    //=========================================================================

    OrderBookManager& book_manager() { return book_manager_; }
    MarketDataHandler& market_data_handler() { return market_data_handler_; }
    OrderManager& order_manager() { return order_manager_; }
    RiskManager& risk_manager() { return risk_manager_; }
    GatewayManager& gateway_manager() { return gateway_manager_; }
    pricing::PricingEngine& pricing_engine() { return pricing_engine_; }

private:
    PlatformConfig config_;
    std::atomic<bool> running_;

    // Core components
    OrderBookManager book_manager_;
    MarketDataHandler market_data_handler_{book_manager_};
    RiskManager risk_manager_;
    OrderManager order_manager_;
    GatewayManager gateway_manager_;
    pricing::PricingEngine pricing_engine_;
};

} // namespace trading

#endif // TRADING_PLATFORM_HPP
