#pragma once
#ifndef TRADING_SHADOW_PAPER_TRADING_HPP
#define TRADING_SHADOW_PAPER_TRADING_HPP

#include <string>
#include <unordered_map>
#include <vector>
#include <chrono>
#include <mutex>
#include <atomic>
#include <functional>
#include <optional>
#include <random>
#include <cmath>

namespace trading::shadow {

enum class OrderSide : uint8_t { BUY, SELL };
enum class OrderType : uint8_t { MARKET, LIMIT, STOP, STOP_LIMIT };
enum class OrderStatus : uint8_t { PENDING, OPEN, PARTIALLY_FILLED, FILLED, CANCELLED, REJECTED };
enum class TimeInForce : uint8_t { DAY, GTC, IOC, FOK };

inline std::string side_name(OrderSide side) {
    return side == OrderSide::BUY ? "BUY" : "SELL";
}
inline std::string status_name(OrderStatus status) {
    switch (status) {
    case OrderStatus::PENDING:
        return "PENDING";
    case OrderStatus::OPEN:
        return "OPEN";
    case OrderStatus::PARTIALLY_FILLED:
        return "PARTIALLY_FILLED";
    case OrderStatus::FILLED:
        return "FILLED";
    case OrderStatus::CANCELLED:
        return "CANCELLED";
    case OrderStatus::REJECTED:
        return "REJECTED";
    default:
        return "UNKNOWN";
    }
}

struct PaperOrder {
    uint64_t order_id = 0;
    std::string instrument_id;
    OrderSide side = OrderSide::BUY;
    OrderType type = OrderType::MARKET;
    OrderStatus status = OrderStatus::PENDING;
    TimeInForce tif = TimeInForce::DAY;
    double quantity = 0.0, filled_quantity = 0.0, limit_price = 0.0, stop_price = 0.0,
           avg_fill_price = 0.0;
    std::chrono::steady_clock::time_point created_at, updated_at;
    std::string reject_reason;
    double remaining_quantity() const { return quantity - filled_quantity; }
    bool is_complete() const {
        return status == OrderStatus::FILLED || status == OrderStatus::CANCELLED ||
               status == OrderStatus::REJECTED;
    }
};

struct FillModel {
    double slippage_bps = 1.0, slippage_per_lot_bps = 0.1, max_slippage_bps = 10.0;
    double fill_probability = 0.8, partial_fill_probability = 0.2, min_partial_fill_pct = 0.1;
    double mean_latency_ms = 1.0, latency_stddev_ms = 0.5;
    double market_impact_bps = 0.5, temporary_impact_bps = 2.0;
    double calculate_slippage(double quantity, OrderSide side) const {
        double slippage = slippage_bps + slippage_per_lot_bps * std::abs(quantity);
        slippage = std::min(slippage, max_slippage_bps);
        return (side == OrderSide::BUY ? 1.0 : -1.0) * slippage / 10000.0;
    }
    double calculate_impact(double quantity, double adv) const {
        if (adv <= 0) return 0.0;
        double participation = std::abs(quantity) / adv;
        return (market_impact_bps + temporary_impact_bps * std::sqrt(participation)) / 10000.0;
    }
};

struct PaperPosition {
    std::string instrument_id;
    double quantity = 0.0, avg_cost = 0.0, realized_pnl = 0.0, unrealized_pnl = 0.0,
           market_value = 0.0;
    void update_market_price(double price) {
        market_value = quantity * price;
        unrealized_pnl = market_value - (quantity * avg_cost);
    }
    double total_pnl() const { return realized_pnl + unrealized_pnl; }
    bool is_long() const { return quantity > 0; }
    bool is_short() const { return quantity < 0; }
    bool is_flat() const { return std::abs(quantity) < 1e-9; }
};

struct PaperAccount {
    double initial_cash = 1000000.0, cash = 1000000.0, total_equity = 1000000.0;
    double margin_used = 0.0, margin_available = 1000000.0;
    double total_commission = 0.0, total_slippage_cost = 0.0;
    uint64_t total_trades = 0, winning_trades = 0, losing_trades = 0;
    double gross_profit = 0.0, gross_loss = 0.0;
    double net_pnl() const { return total_equity - initial_cash; }
    double win_rate() const {
        return total_trades > 0 ? static_cast<double>(winning_trades) / total_trades : 0.0;
    }
    double profit_factor() const { return gross_loss > 0 ? gross_profit / gross_loss : 0.0; }
};

struct MarketQuote {
    std::string instrument_id;
    double bid = 0.0, ask = 0.0, last = 0.0, volume = 0.0;
    std::chrono::steady_clock::time_point timestamp;
    double mid() const { return (bid + ask) / 2.0; }
    double spread() const { return ask - bid; }
};

class PaperTradingEngine {
public:
    using FillCallback = std::function<void(const PaperOrder&)>;
    using PositionCallback = std::function<void(const PaperPosition&)>;
    PaperTradingEngine() : rng_(std::random_device{}()) {}
    explicit PaperTradingEngine(double initial_cash) : rng_(std::random_device{}()) {
        account_.initial_cash = initial_cash;
        account_.cash = initial_cash;
        account_.total_equity = initial_cash;
        account_.margin_available = initial_cash;
    }
    void set_fill_model(const FillModel& model) { fill_model_ = model; }
    const FillModel& fill_model() const { return fill_model_; }
    void set_commission_per_trade(double c) { commission_per_trade_ = c; }
    void set_commission_per_share(double c) { commission_per_share_ = c; }
    void update_quote(const MarketQuote& quote) {
        std::lock_guard<std::mutex> lock(mutex_);
        quotes_[quote.instrument_id] = quote;
        auto pos_it = positions_.find(quote.instrument_id);
        if (pos_it != positions_.end()) pos_it->second.update_market_price(quote.mid());
        check_stop_orders(quote);
        process_limit_orders(quote);
        update_account_equity();
    }
    std::optional<MarketQuote> get_quote(const std::string& id) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = quotes_.find(id);
        if (it != quotes_.end()) return it->second;
        return std::nullopt;
    }
    uint64_t submit_order(const std::string& instrument_id, OrderSide side, OrderType type,
                          double quantity, double limit_price = 0.0, double stop_price = 0.0,
                          TimeInForce tif = TimeInForce::DAY) {
        std::lock_guard<std::mutex> lock(mutex_);
        PaperOrder order;
        order.order_id = ++next_order_id_;
        order.instrument_id = instrument_id;
        order.side = side;
        order.type = type;
        order.quantity = quantity;
        order.limit_price = limit_price;
        order.stop_price = stop_price;
        order.tif = tif;
        order.created_at = std::chrono::steady_clock::now();
        order.updated_at = order.created_at;
        if (!validate_order(order)) {
            order.status = OrderStatus::REJECTED;
            orders_[order.order_id] = order;
            return order.order_id;
        }
        order.status = OrderStatus::OPEN;
        if (type == OrderType::MARKET)
            execute_market_order(order);
        else
            orders_[order.order_id] = order;
        return order.order_id;
    }
    bool cancel_order(uint64_t order_id) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = orders_.find(order_id);
        if (it == orders_.end() || it->second.is_complete()) return false;
        it->second.status = OrderStatus::CANCELLED;
        it->second.updated_at = std::chrono::steady_clock::now();
        return true;
    }
    std::optional<PaperOrder> get_order(uint64_t order_id) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = orders_.find(order_id);
        if (it != orders_.end()) return it->second;
        return std::nullopt;
    }
    std::vector<PaperOrder> get_open_orders() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<PaperOrder> result;
        for (const auto& [id, order] : orders_)
            if (!order.is_complete()) result.push_back(order);
        return result;
    }
    std::optional<PaperPosition> get_position(const std::string& id) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = positions_.find(id);
        if (it != positions_.end()) return it->second;
        return std::nullopt;
    }
    std::vector<PaperPosition> get_all_positions() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<PaperPosition> result;
        for (const auto& [id, pos] : positions_)
            if (!pos.is_flat()) result.push_back(pos);
        return result;
    }
    PaperAccount get_account() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return account_;
    }
    void on_fill(FillCallback cb) { fill_callbacks_.push_back(std::move(cb)); }
    void on_position_change(PositionCallback cb) { position_callbacks_.push_back(std::move(cb)); }
    void reset() {
        std::lock_guard<std::mutex> lock(mutex_);
        orders_.clear();
        positions_.clear();
        quotes_.clear();
        account_ = PaperAccount();
        account_.initial_cash = account_.cash;
        next_order_id_ = 0;
    }

private:
    bool validate_order(PaperOrder& order) {
        auto quote_it = quotes_.find(order.instrument_id);
        if (quote_it == quotes_.end()) {
            order.reject_reason = "No market data";
            return false;
        }
        if (order.quantity <= 0) {
            order.reject_reason = "Invalid quantity";
            return false;
        }
        if (order.side == OrderSide::BUY) {
            double required = order.quantity * quote_it->second.ask;
            if (required > account_.margin_available) {
                order.reject_reason = "Insufficient buying power";
                return false;
            }
        }
        return true;
    }
    void execute_market_order(PaperOrder& order) {
        auto quote_it = quotes_.find(order.instrument_id);
        if (quote_it == quotes_.end()) {
            order.status = OrderStatus::REJECTED;
            order.reject_reason = "No market data";
            orders_[order.order_id] = order;
            return;
        }
        const auto& quote = quote_it->second;
        double base_price = (order.side == OrderSide::BUY) ? quote.ask : quote.bid;
        double slippage = fill_model_.calculate_slippage(order.quantity, order.side);
        double fill_price = base_price * (1.0 + slippage);
        fill_order(order, order.quantity, fill_price);
    }
    void fill_order(PaperOrder& order, double fill_qty, double fill_price) {
        order.filled_quantity += fill_qty;
        order.avg_fill_price = fill_price;
        order.updated_at = std::chrono::steady_clock::now();
        order.status = (order.remaining_quantity() < 1e-9) ? OrderStatus::FILLED
                                                           : OrderStatus::PARTIALLY_FILLED;
        update_position(order.instrument_id, order.side, fill_qty, fill_price);
        double commission = commission_per_trade_ + commission_per_share_ * fill_qty;
        account_.total_commission += commission;
        account_.cash -= commission;
        auto quote_it = quotes_.find(order.instrument_id);
        if (quote_it != quotes_.end()) {
            double mid = quote_it->second.mid();
            double slippage_cost = std::abs(fill_price - mid) * fill_qty;
            account_.total_slippage_cost += slippage_cost;
        }
        orders_[order.order_id] = order;
        for (const auto& cb : fill_callbacks_)
            cb(order);
    }
    void update_position(const std::string& instrument_id, OrderSide side, double quantity,
                         double price) {
        auto& pos = positions_[instrument_id];
        pos.instrument_id = instrument_id;
        double signed_qty = (side == OrderSide::BUY) ? quantity : -quantity;
        double trade_value = quantity * price;
        if ((pos.quantity > 0 && side == OrderSide::SELL) ||
            (pos.quantity < 0 && side == OrderSide::BUY)) {
            double close_qty = std::min(std::abs(pos.quantity), quantity);
            double pnl = (price - pos.avg_cost) * close_qty;
            if (side == OrderSide::BUY) pnl = -pnl;
            pos.realized_pnl += pnl;
            account_.total_trades++;
            if (pnl > 0) {
                account_.winning_trades++;
                account_.gross_profit += pnl;
            } else {
                account_.losing_trades++;
                account_.gross_loss += std::abs(pnl);
            }
        }
        double new_qty = pos.quantity + signed_qty;
        if (std::abs(new_qty) < 1e-9) {
            pos.quantity = 0;
            pos.avg_cost = 0;
        } else if ((pos.quantity >= 0 && signed_qty > 0) || (pos.quantity <= 0 && signed_qty < 0)) {
            double total_cost = pos.quantity * pos.avg_cost + signed_qty * price;
            pos.quantity = new_qty;
            pos.avg_cost = total_cost / new_qty;
        } else {
            pos.quantity = new_qty;
        }
        if (side == OrderSide::BUY)
            account_.cash -= trade_value;
        else
            account_.cash += trade_value;
        for (const auto& cb : position_callbacks_)
            cb(pos);
    }
    void update_account_equity() {
        double position_value = 0.0;
        for (const auto& [id, pos] : positions_)
            position_value += pos.market_value;
        account_.total_equity = account_.cash + position_value;
        account_.margin_available = account_.total_equity - account_.margin_used;
    }
    void check_stop_orders(const MarketQuote& quote) {
        for (auto& [id, order] : orders_) {
            if (order.is_complete() || order.instrument_id != quote.instrument_id) continue;
            if (order.type == OrderType::STOP || order.type == OrderType::STOP_LIMIT) {
                bool triggered = (order.side == OrderSide::BUY && quote.ask >= order.stop_price) ||
                                 (order.side == OrderSide::SELL && quote.bid <= order.stop_price);
                if (triggered) {
                    if (order.type == OrderType::STOP)
                        execute_market_order(order);
                    else
                        order.type = OrderType::LIMIT;
                }
            }
        }
    }
    void process_limit_orders(const MarketQuote& quote) {
        std::uniform_real_distribution<double> dist(0.0, 1.0);
        for (auto& [id, order] : orders_) {
            if (order.is_complete() || order.instrument_id != quote.instrument_id ||
                order.type != OrderType::LIMIT)
                continue;
            bool can_fill = false;
            double fill_price = 0.0;
            if (order.side == OrderSide::BUY && quote.ask <= order.limit_price) {
                can_fill = true;
                fill_price = order.limit_price;
            } else if (order.side == OrderSide::SELL && quote.bid >= order.limit_price) {
                can_fill = true;
                fill_price = order.limit_price;
            }
            if (can_fill && dist(rng_) < fill_model_.fill_probability) {
                double fill_qty = order.remaining_quantity();
                if (dist(rng_) < fill_model_.partial_fill_probability) {
                    double pct = fill_model_.min_partial_fill_pct +
                                 dist(rng_) * (1.0 - fill_model_.min_partial_fill_pct);
                    fill_qty *= pct;
                }
                fill_order(order, fill_qty, fill_price);
            }
        }
    }
    mutable std::mutex mutex_;
    std::mt19937 rng_;
    std::unordered_map<uint64_t, PaperOrder> orders_;
    std::unordered_map<std::string, PaperPosition> positions_;
    std::unordered_map<std::string, MarketQuote> quotes_;
    PaperAccount account_;
    FillModel fill_model_;
    double commission_per_trade_ = 1.0, commission_per_share_ = 0.005;
    std::atomic<uint64_t> next_order_id_{0};
    std::vector<FillCallback> fill_callbacks_;
    std::vector<PositionCallback> position_callbacks_;
};

} // namespace trading::shadow
#endif
