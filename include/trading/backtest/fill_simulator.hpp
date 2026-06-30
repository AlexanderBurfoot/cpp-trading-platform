#pragma once

/**
 * @file fill_simulator.hpp
 * @brief Simulates order fills with realistic execution
 */

#ifndef TRADING_BACKTEST_FILL_SIMULATOR_HPP
#define TRADING_BACKTEST_FILL_SIMULATOR_HPP

#include "../types.hpp"
#include "../historical/bar.hpp"
#include "backtest_config.hpp"
#include "cost_model.hpp"
#include <memory>
#include <vector>
#include <random>
#include <cmath>

namespace trading::backtest {

using namespace trading::historical;

//=============================================================================
// Fill Result
//=============================================================================

struct Fill {
    InstrumentId instrument;
    Timestamp timestamp;
    int64_t quantity; ///< Signed: positive = bought, negative = sold
    double price;     ///< Execution price
    double commission = 0.0;
    double slippage = 0.0;
    CostBreakdown costs;

    std::string order_id;
    std::string strategy_id;

    Fill() = default;

    Fill(InstrumentId inst, Timestamp ts, int64_t qty, double px)
        : instrument(inst), timestamp(ts), quantity(qty), price(px) {}

    double notional() const { return std::abs(quantity) * price; }
    double total_cost() const { return costs.total(); }
    double net_amount() const {
        // price is the all-in execution price (cost_model_->execution_price already
        // folds costs into it), so the cash impact is just quantity * price.
        // Positive = cash outflow (buy), negative = cash inflow (sell).
        return quantity * price;
    }

    bool is_buy() const { return quantity > 0; }
    bool is_sell() const { return quantity < 0; }
};

//=============================================================================
// Order for simulation
//=============================================================================

struct SimOrder {
    InstrumentId instrument;
    int64_t quantity;         ///< Signed quantity
    double limit_price = 0.0; ///< 0 = market order
    double stop_price = 0.0;  ///< For stop orders

    std::string order_id;
    std::string strategy_id;

    enum class Type { MARKET, LIMIT, STOP, STOP_LIMIT } type = Type::MARKET;

    SimOrder() = default;

    static SimOrder market(InstrumentId inst, int64_t qty) {
        SimOrder o;
        o.instrument = inst;
        o.quantity = qty;
        o.type = Type::MARKET;
        return o;
    }

    static SimOrder limit(InstrumentId inst, int64_t qty, double price) {
        SimOrder o;
        o.instrument = inst;
        o.quantity = qty;
        o.limit_price = price;
        o.type = Type::LIMIT;
        return o;
    }

    static SimOrder stop(InstrumentId inst, int64_t qty, double stop_px) {
        SimOrder o;
        o.instrument = inst;
        o.quantity = qty;
        o.stop_price = stop_px;
        o.type = Type::STOP;
        return o;
    }

    bool is_buy() const { return quantity > 0; }
    bool is_sell() const { return quantity < 0; }
};

//=============================================================================
// Fill Simulator Interface
//=============================================================================

class IFillSimulator {
public:
    virtual ~IFillSimulator() = default;

    /**
     * @brief Simulate fills for an order
     * @return Vector of fills (may be partial fills)
     */
    virtual std::vector<Fill> simulate(const SimOrder& order, const Bar& bar) = 0;

    /**
     * @brief Check if a stop order would be triggered
     */
    virtual bool is_stop_triggered(const SimOrder& order, const Bar& bar) const {
        if (order.type != SimOrder::Type::STOP && order.type != SimOrder::Type::STOP_LIMIT) {
            return false;
        }

        if (order.is_buy()) {
            // Buy stop triggers when price rises above stop
            return bar.high.to_double() >= order.stop_price;
        } else {
            // Sell stop triggers when price falls below stop
            return bar.low.to_double() <= order.stop_price;
        }
    }

    /**
     * @brief Check if a limit order would be filled
     */
    virtual bool is_limit_fillable(const SimOrder& order, const Bar& bar) const {
        if (order.type != SimOrder::Type::LIMIT) return false;

        if (order.is_buy()) {
            // Buy limit fills when price drops to limit
            return bar.low.to_double() <= order.limit_price;
        } else {
            // Sell limit fills when price rises to limit
            return bar.high.to_double() >= order.limit_price;
        }
    }
};

//=============================================================================
// Simple Fill Simulator
//=============================================================================

class SimpleFillSimulator : public IFillSimulator {
public:
    explicit SimpleFillSimulator(std::shared_ptr<ICostModel> cost_model = nullptr,
                                 ExecutionModel exec_model = ExecutionModel::CLOSE_TO_CLOSE)
        : cost_model_(cost_model ? cost_model : std::make_shared<ZeroCostModel>()),
          exec_model_(exec_model) {}

    std::vector<Fill> simulate(const SimOrder& order, const Bar& bar) override {
        std::vector<Fill> fills;

        if (order.quantity == 0) return fills;

        // Determine base execution price
        double exec_price = get_base_price(order, bar);

        // Apply cost model
        exec_price = cost_model_->execution_price(exec_price, order.quantity, bar);

        // Create fill
        Fill fill(order.instrument, bar.timestamp, order.quantity, exec_price);
        fill.order_id = order.order_id;
        fill.strategy_id = order.strategy_id;
        fill.costs = cost_model_->calculate_costs(exec_price, order.quantity, bar);
        fill.commission = fill.costs.commission;
        fill.slippage = fill.costs.slippage;

        fills.push_back(fill);
        return fills;
    }

private:
    double get_base_price(const SimOrder& order, const Bar& bar) const {
        switch (order.type) {
        case SimOrder::Type::MARKET:
            return get_market_price(bar);

        case SimOrder::Type::LIMIT:
            if (is_limit_fillable(order, bar)) {
                return order.limit_price;
            }
            return get_market_price(bar);

        case SimOrder::Type::STOP:
            if (is_stop_triggered(order, bar)) {
                return order.stop_price;
            }
            return get_market_price(bar);

        case SimOrder::Type::STOP_LIMIT:
            if (is_stop_triggered(order, bar)) {
                return order.limit_price;
            }
            return get_market_price(bar);
        }
        return bar.close.to_double();
    }

    double get_market_price(const Bar& bar) const {
        switch (exec_model_) {
        case ExecutionModel::CLOSE_TO_CLOSE:
            return bar.close.to_double();
        case ExecutionModel::OPEN_TO_OPEN:
            return bar.open.to_double();
        case ExecutionModel::VWAP:
            return bar.vwap > 0 ? bar.vwap : bar.typical_price().to_double();
        case ExecutionModel::INTRABAR:
            return bar.typical_price().to_double();
        }
        return bar.close.to_double();
    }

private:
    std::shared_ptr<ICostModel> cost_model_;
    ExecutionModel exec_model_;
};

//=============================================================================
// Realistic Fill Simulator (with partial fills and volume constraints)
//=============================================================================

class RealisticFillSimulator : public IFillSimulator {
public:
    RealisticFillSimulator(std::shared_ptr<ICostModel> cost_model, double max_participation = 0.10,
                           unsigned seed = 42)
        : cost_model_(cost_model ? cost_model : std::make_shared<StandardCostModel>()),
          max_participation_(max_participation), rng_(seed) {}

    std::vector<Fill> simulate(const SimOrder& order, const Bar& bar) override {
        std::vector<Fill> fills;

        if (order.quantity == 0 || bar.volume == 0) return fills;

        // Calculate maximum fillable quantity based on volume
        int64_t max_fill = static_cast<int64_t>(bar.volume * max_participation_);
        int64_t abs_qty = std::abs(order.quantity);
        int64_t fill_qty = std::min(abs_qty, max_fill);

        if (fill_qty == 0) return fills;

        // Determine fill quantity (may be partial)
        int64_t signed_fill = order.quantity > 0 ? fill_qty : -fill_qty;

        // Get base price and add realistic noise
        double base_price = get_execution_price(order, bar);
        double price_noise = get_price_noise(bar);
        double exec_price = base_price + (order.quantity > 0 ? price_noise : -price_noise);

        // Apply cost model
        exec_price = cost_model_->execution_price(exec_price, signed_fill, bar);

        // Create fill
        Fill fill(order.instrument, bar.timestamp, signed_fill, exec_price);
        fill.order_id = order.order_id;
        fill.strategy_id = order.strategy_id;
        fill.costs = cost_model_->calculate_costs(exec_price, signed_fill, bar);
        fill.commission = fill.costs.commission;
        fill.slippage = fill.costs.slippage;

        fills.push_back(fill);

        // If partial fill, may need multiple fills
        // (simplified: just one fill with reduced quantity)

        return fills;
    }

    void set_max_participation(double pct) { max_participation_ = pct; }

private:
    double get_execution_price(const SimOrder& order, const Bar& bar) const {
        switch (order.type) {
        case SimOrder::Type::MARKET:
            return bar.vwap > 0 ? bar.vwap : bar.typical_price().to_double();

        case SimOrder::Type::LIMIT:
            if (is_limit_fillable(order, bar)) {
                // Fill at limit or better
                if (order.is_buy()) {
                    return std::min(order.limit_price, bar.typical_price().to_double());
                } else {
                    return std::max(order.limit_price, bar.typical_price().to_double());
                }
            }
            return bar.close.to_double();

        case SimOrder::Type::STOP:
        case SimOrder::Type::STOP_LIMIT:
            if (is_stop_triggered(order, bar)) {
                // Stop orders may have significant slippage
                return order.stop_price;
            }
            return bar.close.to_double();
        }
        return bar.close.to_double();
    }

    double get_price_noise(const Bar& bar) {
        // Add small random noise within the bar's range
        double range = bar.high.to_double() - bar.low.to_double();
        std::uniform_real_distribution<double> dist(-range * 0.1, range * 0.1);
        return dist(rng_);
    }

private:
    std::shared_ptr<ICostModel> cost_model_;
    double max_participation_;
    std::mt19937 rng_;
};

//=============================================================================
// Fill Manager (manages pending orders)
//=============================================================================

class FillManager {
public:
    explicit FillManager(std::shared_ptr<IFillSimulator> simulator)
        : simulator_(std::move(simulator)) {}

    void submit_order(const SimOrder& order) { pending_orders_.push_back(order); }

    std::vector<Fill> process_bar(const Bar& bar) {
        std::vector<Fill> all_fills;
        std::vector<SimOrder> remaining;

        for (auto& order : pending_orders_) {
            if (order.instrument != bar.instrument) {
                remaining.push_back(order);
                continue;
            }

            // Check if order can be executed
            bool can_execute = false;

            switch (order.type) {
            case SimOrder::Type::MARKET:
                can_execute = true;
                break;
            case SimOrder::Type::LIMIT:
                can_execute = simulator_->is_limit_fillable(order, bar);
                break;
            case SimOrder::Type::STOP:
            case SimOrder::Type::STOP_LIMIT:
                can_execute = simulator_->is_stop_triggered(order, bar);
                break;
            }

            if (can_execute) {
                auto fills = simulator_->simulate(order, bar);
                all_fills.insert(all_fills.end(), fills.begin(), fills.end());
            } else {
                remaining.push_back(order);
            }
        }

        pending_orders_ = std::move(remaining);
        return all_fills;
    }

    void cancel_order(const std::string& order_id) {
        pending_orders_.erase(
            std::remove_if(pending_orders_.begin(), pending_orders_.end(),
                           [&](const SimOrder& o) { return o.order_id == order_id; }),
            pending_orders_.end());
    }

    void cancel_all() { pending_orders_.clear(); }

    size_t pending_count() const { return pending_orders_.size(); }
    const std::vector<SimOrder>& pending_orders() const { return pending_orders_; }

private:
    std::shared_ptr<IFillSimulator> simulator_;
    std::vector<SimOrder> pending_orders_;
};

} // namespace trading::backtest

#endif // TRADING_BACKTEST_FILL_SIMULATOR_HPP
