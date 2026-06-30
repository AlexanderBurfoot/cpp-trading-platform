#pragma once

#ifndef TRADING_SIMULATION_EXCHANGE_SIMULATOR_HPP
#define TRADING_SIMULATION_EXCHANGE_SIMULATOR_HPP

#include "../types.hpp"
#include "price_process.hpp"
#include "order_book_simulator.hpp"
#include "market_impact.hpp"
#include <unordered_map>
#include <functional>
#include <vector>

namespace trading::simulation {

struct SimulatedOrder {
    uint64_t order_id = 0;
    InstrumentId instrument;
    enum class Side : uint8_t { BUY, SELL } side = Side::BUY;
    enum class Type : uint8_t { MARKET, LIMIT } type = Type::MARKET;
    Quantity quantity = 0;
    Quantity filled_quantity = 0;
    Price limit_price{0};
    Timestamp submit_time;
    enum class Status : uint8_t {
        PENDING,
        ACKNOWLEDGED,
        PARTIALLY_FILLED,
        FILLED,
        CANCELLED,
        REJECTED
    } status = Status::PENDING;

    Quantity remaining() const { return quantity - filled_quantity; }
    bool is_buy() const { return side == Side::BUY; }
    bool is_complete() const {
        return status == Status::FILLED || status == Status::CANCELLED ||
               status == Status::REJECTED;
    }
};

struct ExecutionReport {
    uint64_t exec_id = 0;
    uint64_t order_id = 0;
    InstrumentId instrument;
    enum class Type : uint8_t { NEW, PARTIAL_FILL, FILL, CANCELLED, REJECTED } type = Type::NEW;
    Quantity filled_qty = 0;
    Quantity cumulative_qty = 0;
    Quantity leaves_qty = 0;
    Price fill_price{0};
    Timestamp timestamp;
    std::string text;
};

class ExchangeSimulator {
public:
    using ExecutionCallback = std::function<void(const ExecutionReport&)>;
    using MarketDataCallback = std::function<void(const SimulatedBook&)>;

    struct Config {
        OrderBookConfig book_config;
        double partial_fill_probability = 0.3;
        double reject_probability = 0.001;
        bool enable_market_impact = true;
        double daily_volume = 1000000;
        ProcessType price_process = ProcessType::GBM;
        double drift = 0.0;
        double volatility = 0.20;
    };

    explicit ExchangeSimulator(const Config& config, unsigned seed = 42)
        : config_(config), book_sim_(config.book_config, seed),
          impact_calc_(std::make_shared<SquareRootImpact>()),
          price_process_(
              create_process(config.price_process, config.drift, config.volatility, seed)),
          rng_(seed) {
        price_state_.price = 100.0;
        price_state_.log_price = std::log(100.0);
        price_state_.volatility = config.volatility;
        current_book_ = book_sim_.initialize(price_state_.price, config.volatility);
    }

    uint64_t submit_order(SimulatedOrder order) {
        order.order_id = ++next_order_id_;
        order.submit_time = current_time_;
        order.status = SimulatedOrder::Status::ACKNOWLEDGED;
        orders_[order.order_id] = order;

        ExecutionReport ack;
        ack.exec_id = ++next_exec_id_;
        ack.order_id = order.order_id;
        ack.instrument = order.instrument;
        ack.type = ExecutionReport::Type::NEW;
        ack.leaves_qty = order.quantity;
        ack.timestamp = current_time_;
        if (exec_callback_) exec_callback_(ack);

        // Try immediate match for market orders
        if (order.type == SimulatedOrder::Type::MARKET) {
            match_order(orders_[order.order_id]);
        }
        return order.order_id;
    }

    void step(double dt_seconds = 1.0) {
        auto dt = std::chrono::microseconds(static_cast<int64_t>(dt_seconds * 1e6));
        current_time_ += dt;
        double dt_years = dt_seconds / (252.0 * 6.5 * 3600);
        price_process_->step(price_state_, dt_years);
        current_book_ = book_sim_.update(price_state_.price, price_state_.volatility);
        if (md_callback_) md_callback_(current_book_);
    }

    void run(double duration_seconds, double step_size = 1.0) {
        for (double elapsed = 0; elapsed < duration_seconds; elapsed += step_size)
            step(step_size);
    }

    void set_execution_callback(ExecutionCallback cb) { exec_callback_ = std::move(cb); }
    void set_market_data_callback(MarketDataCallback cb) { md_callback_ = std::move(cb); }

    const SimulatedBook& order_book() const { return current_book_; }
    double current_price() const { return price_state_.price; }
    Timestamp current_time() const { return current_time_; }

private:
    void match_order(SimulatedOrder& order) {
        Quantity fill_qty = order.remaining();
        if (rng_.uniform() < config_.partial_fill_probability && fill_qty > 100) {
            fill_qty = static_cast<Quantity>(fill_qty * (0.3 + rng_.uniform() * 0.5));
        }

        double fill_price = order.is_buy() ? book_sim_.estimate_fill_price(fill_qty, true)
                                           : book_sim_.estimate_fill_price(fill_qty, false);
        if (config_.enable_market_impact) {
            auto impact = impact_calc_.calculate(fill_qty, fill_price, config_.daily_volume,
                                                 price_state_.volatility, current_book_.spread());
            fill_price += order.is_buy() ? impact.temporary_impact / fill_qty
                                         : -impact.temporary_impact / fill_qty;
        }

        order.filled_quantity += fill_qty;
        order.status = order.filled_quantity >= order.quantity
                           ? SimulatedOrder::Status::FILLED
                           : SimulatedOrder::Status::PARTIALLY_FILLED;
        orders_[order.order_id] = order;

        book_sim_.execute_market_order(fill_qty, order.is_buy());

        ExecutionReport report;
        report.exec_id = ++next_exec_id_;
        report.order_id = order.order_id;
        report.instrument = order.instrument;
        report.type = order.status == SimulatedOrder::Status::FILLED
                          ? ExecutionReport::Type::FILL
                          : ExecutionReport::Type::PARTIAL_FILL;
        report.filled_qty = fill_qty;
        report.cumulative_qty = order.filled_quantity;
        report.leaves_qty = order.remaining();
        report.fill_price = Price::from_double(fill_price);
        report.timestamp = current_time_;
        if (exec_callback_) exec_callback_(report);
    }

    Config config_;
    OrderBookSimulator book_sim_;
    ImpactCalculator impact_calc_;
    std::unique_ptr<IPriceProcess> price_process_;
    RandomGenerator rng_;
    PriceState price_state_;
    SimulatedBook current_book_;
    Timestamp current_time_{std::chrono::seconds(0)};
    uint64_t next_order_id_ = 0, next_exec_id_ = 0;
    std::unordered_map<uint64_t, SimulatedOrder> orders_;
    ExecutionCallback exec_callback_;
    MarketDataCallback md_callback_;
};

} // namespace trading::simulation
#endif
