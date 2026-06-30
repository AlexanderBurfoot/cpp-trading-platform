#pragma once
/**
 * @file platform.hpp
 * @brief Unified Trading Platform Demo
 */

#ifndef TRADING_DEMO_PLATFORM_HPP
#define TRADING_DEMO_PLATFORM_HPP

#include <vector>
#include <string>
#include <map>
#include <memory>
#include <functional>
#include <chrono>
#include <atomic>
#include <mutex>
#include <random>
#include <iostream>
#include <sstream>
#include <iomanip>
#include <cmath>
#include <algorithm>

namespace trading::demo {

// Simple enums for demo
enum class DemoSide { BUY, SELL };

struct DemoOrder {
    uint64_t id = 0;
    std::string symbol;
    DemoSide side = DemoSide::BUY;
    int quantity = 0;
    double price = 0;
    double filled_price = 0;
    bool is_filled = false;
    bool is_cancelled = false;
};

struct PlatformConfig {
    int num_symbols = 5;
    double initial_price = 100.0;
    double volatility = 0.02;
    double max_position_size = 10000;
    double max_order_value = 50000;
    double slippage_bps = 5.0;
    double commission_per_share = 0.005;
    bool verbose = false;
    double signal_threshold = 0.01;
};

struct PlatformStats {
    int ticks_processed = 0;
    int orders_submitted = 0;
    int orders_filled = 0;
    int orders_rejected = 0;
    double total_pnl = 0;
    double realized_pnl = 0;
    double unrealized_pnl = 0;
    double total_volume = 0;
    double total_commission = 0;
    double current_exposure = 0;
    double max_exposure = 0;
    double max_drawdown = 0;
    double peak_pnl = 0;
    int winning_trades = 0;
    int losing_trades = 0;
    double win_rate = 0;

    std::string to_string() const {
        std::ostringstream ss;
        ss << std::fixed << std::setprecision(2);
        ss << "Ticks: " << ticks_processed << ", Orders: " << orders_filled << "/"
           << orders_submitted;
        ss << ", P&L: $" << total_pnl << ", Win Rate: " << (win_rate * 100) << "%";
        return ss.str();
    }
};

struct SymbolInfo {
    std::string symbol;
    double last_price = 0;
    double bid = 0, ask = 0;
    double high = 0, low = 0, open = 0;
    int position = 0;
    double avg_cost = 0;
    double unrealized_pnl = 0;
};

using TickCallback = std::function<void(const std::string&, double, double, double)>;
using TradeCallback = std::function<void(const std::string&, double, int, double)>;

class TradingPlatform {
public:
    explicit TradingPlatform(const PlatformConfig& config = PlatformConfig())
        : config_(config), rng_(42) {
        initialize();
    }

    void initialize() {
        symbols_.clear();
        for (int i = 0; i < config_.num_symbols; ++i) {
            std::string sym = "SYM" + std::to_string(i);
            symbols_.push_back(sym);

            SymbolInfo info;
            info.symbol = sym;
            info.last_price =
                config_.initial_price * (0.8 + 0.4 * (i / double(config_.num_symbols)));
            info.open = info.high = info.low = info.last_price;
            info.bid = info.last_price - 0.01;
            info.ask = info.last_price + 0.01;
            symbol_info_[sym] = info;
            price_history_[sym] = std::vector<double>(50, info.last_price);
        }
        stats_ = PlatformStats();
    }

    void start() { running_ = true; }
    void stop() { running_ = false; }
    bool isRunning() const { return running_; }

    void tick() {
        if (!running_) return;
        std::lock_guard<std::mutex> lock(mutex_);
        stats_.ticks_processed++;

        std::normal_distribution<double> dist(0.0, config_.volatility);
        for (const auto& sym : symbols_) {
            auto& info = symbol_info_[sym];
            double ret = dist(rng_);
            info.last_price = std::round(info.last_price * (1 + ret) * 100) / 100;
            info.high = std::max(info.high, info.last_price);
            info.low = std::min(info.low, info.last_price);
            info.bid = info.last_price - 0.01;
            info.ask = info.last_price + 0.01;

            auto& history = price_history_[sym];
            history.push_back(info.last_price);
            if (history.size() > 100) history.erase(history.begin());

            if (info.position != 0) {
                info.unrealized_pnl = info.position * (info.last_price - info.avg_cost);
            }

            if (tick_callback_) tick_callback_(sym, info.bid, info.ask, info.last_price);
        }
        updateMetrics();
    }

    void runSimulation(int num_ticks) {
        start();
        for (int i = 0; i < num_ticks && running_; ++i) {
            tick();
            if (i % 10 == 0) generateSignals();
        }
    }

    uint64_t submitOrder(const std::string& symbol, DemoSide side, int quantity, double price = 0) {
        if (!running_) return 0;
        std::lock_guard<std::mutex> lock(mutex_);

        auto it = symbol_info_.find(symbol);
        if (it == symbol_info_.end()) {
            stats_.orders_rejected++;
            return 0;
        }

        double order_value = (price > 0 ? price : it->second.last_price) * quantity;
        if (order_value > config_.max_order_value) {
            stats_.orders_rejected++;
            return 0;
        }

        int new_pos = it->second.position + (side == DemoSide::BUY ? quantity : -quantity);
        if (std::abs(new_pos) * it->second.last_price > config_.max_position_size) {
            stats_.orders_rejected++;
            return 0;
        }

        DemoOrder order;
        order.id = next_order_id_++;
        order.symbol = symbol;
        order.side = side;
        order.quantity = quantity;
        order.price = price;
        orders_[order.id] = order;
        stats_.orders_submitted++;

        fillOrder(order.id, it->second.last_price);
        return order.id;
    }

    bool cancelOrder(uint64_t order_id) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = orders_.find(order_id);
        if (it == orders_.end() || it->second.is_filled) return false;
        it->second.is_cancelled = true;
        return true;
    }

    int getPosition(const std::string& symbol) const {
        auto it = symbol_info_.find(symbol);
        return it != symbol_info_.end() ? it->second.position : 0;
    }

    SymbolInfo getSymbolInfo(const std::string& symbol) const {
        auto it = symbol_info_.find(symbol);
        return it != symbol_info_.end() ? it->second : SymbolInfo{};
    }

    const std::vector<std::string>& getSymbols() const { return symbols_; }
    const PlatformStats& getStats() const { return stats_; }
    const PlatformConfig& getConfig() const { return config_; }

    void setTickCallback(TickCallback cb) { tick_callback_ = cb; }
    void setTradeCallback(TradeCallback cb) { trade_callback_ = cb; }

    std::string generateReport() const {
        std::ostringstream ss;
        ss << std::fixed << std::setprecision(2);
        ss << "\n=== TRADING PLATFORM REPORT ===\n";
        ss << "Ticks: " << stats_.ticks_processed << "\n";
        ss << "Orders: " << stats_.orders_filled << "/" << stats_.orders_submitted << " filled\n";
        ss << "P&L: $" << stats_.total_pnl << " (Realized: $" << stats_.realized_pnl << ")\n";
        ss << "Volume: $" << stats_.total_volume << "\n";
        ss << "Commission: $" << stats_.total_commission << "\n";
        ss << "Max Drawdown: " << (stats_.max_drawdown * 100) << "%\n";
        ss << "Win Rate: " << (stats_.win_rate * 100) << "%\n";
        return ss.str();
    }

private:
    void updateMetrics() {
        double total_exposure = 0, total_unrealized = 0;
        for (const auto& [sym, info] : symbol_info_) {
            total_exposure += std::abs(info.position * info.last_price);
            total_unrealized += info.unrealized_pnl;
        }
        stats_.current_exposure = total_exposure;
        stats_.max_exposure = std::max(stats_.max_exposure, total_exposure);
        stats_.unrealized_pnl = total_unrealized;
        stats_.total_pnl = stats_.realized_pnl + stats_.unrealized_pnl;
        stats_.peak_pnl = std::max(stats_.peak_pnl, stats_.total_pnl);
        if (stats_.peak_pnl > 0) {
            stats_.max_drawdown = std::max(stats_.max_drawdown,
                                           (stats_.peak_pnl - stats_.total_pnl) / stats_.peak_pnl);
        }
        int total = stats_.winning_trades + stats_.losing_trades;
        stats_.win_rate = total > 0 ? double(stats_.winning_trades) / total : 0;
    }

    void fillOrder(uint64_t order_id, double fill_price) {
        auto it = orders_.find(order_id);
        if (it == orders_.end()) return;

        auto& order = it->second;
        auto& info = symbol_info_[order.symbol];

        double slippage = fill_price * (config_.slippage_bps / 10000.0);
        fill_price += (order.side == DemoSide::BUY ? slippage : -slippage);

        double commission = order.quantity * config_.commission_per_share;
        stats_.total_commission += commission;

        if (order.side == DemoSide::BUY) {
            if (info.position >= 0) {
                double total_cost = info.position * info.avg_cost + order.quantity * fill_price;
                info.position += order.quantity;
                info.avg_cost = info.position > 0 ? total_cost / info.position : 0;
            } else {
                int covered = std::min(order.quantity, -info.position);
                double realized = covered * (info.avg_cost - fill_price);
                stats_.realized_pnl += realized;
                if (realized > 0)
                    stats_.winning_trades++;
                else
                    stats_.losing_trades++;
                info.position += order.quantity;
                if (info.position > 0) info.avg_cost = fill_price;
            }
        } else {
            if (info.position <= 0) {
                double total_cost = -info.position * info.avg_cost + order.quantity * fill_price;
                info.position -= order.quantity;
                info.avg_cost = info.position < 0 ? total_cost / (-info.position) : 0;
            } else {
                int sold = std::min(order.quantity, info.position);
                double realized = sold * (fill_price - info.avg_cost);
                stats_.realized_pnl += realized;
                if (realized > 0)
                    stats_.winning_trades++;
                else
                    stats_.losing_trades++;
                info.position -= order.quantity;
                if (info.position < 0) info.avg_cost = fill_price;
            }
        }

        order.filled_price = fill_price;
        order.is_filled = true;
        stats_.orders_filled++;
        stats_.total_volume += order.quantity * fill_price;

        if (trade_callback_) {
            trade_callback_(order.symbol, fill_price, order.quantity,
                            order.side == DemoSide::BUY ? 1 : -1);
        }
    }

    void generateSignals() {
        for (const auto& sym : symbols_) {
            const auto& history = price_history_[sym];
            if (history.size() < 20) continue;
            double momentum =
                (history.back() - history[history.size() - 10]) / history[history.size() - 10];
            auto& info = symbol_info_[sym];
            if (momentum > config_.signal_threshold && info.position <= 0) {
                int qty = std::min(100, int(config_.max_position_size / info.last_price));
                if (qty > 0) submitOrder(sym, DemoSide::BUY, qty);
            } else if (momentum < -config_.signal_threshold && info.position >= 0) {
                int qty = std::min(100, int(config_.max_position_size / info.last_price));
                if (qty > 0) submitOrder(sym, DemoSide::SELL, qty);
            }
        }
    }

private:
    PlatformConfig config_;
    PlatformStats stats_;
    std::vector<std::string> symbols_;
    std::map<std::string, SymbolInfo> symbol_info_;
    std::map<std::string, std::vector<double>> price_history_;
    std::map<uint64_t, DemoOrder> orders_;
    std::mt19937 rng_;
    std::atomic<bool> running_{false};
    std::mutex mutex_;
    uint64_t next_order_id_ = 1;
    TickCallback tick_callback_;
    TradeCallback trade_callback_;
};

} // namespace trading::demo

#endif // TRADING_DEMO_PLATFORM_HPP
