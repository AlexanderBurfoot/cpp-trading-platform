#pragma once

#ifndef TRADING_SIMULATION_ORDER_BOOK_SIMULATOR_HPP
#define TRADING_SIMULATION_ORDER_BOOK_SIMULATOR_HPP

#include "../types.hpp"
#include "price_process.hpp"
#include <vector>
#include <algorithm>
#include <cmath>

namespace trading::simulation {

struct SimulatedLevel {
    Price price;
    Quantity quantity;
    SimulatedLevel() = default;
    SimulatedLevel(Price p, Quantity q) : price(p), quantity(q) {}
};

struct SimulatedBook {
    std::vector<SimulatedLevel> bids;
    std::vector<SimulatedLevel> asks;

    Price mid_price() const {
        if (bids.empty() || asks.empty()) return Price{0};
        return Price::from_double((bids[0].price.to_double() + asks[0].price.to_double()) / 2);
    }
    double spread() const {
        if (bids.empty() || asks.empty()) return 0;
        return asks[0].price.to_double() - bids[0].price.to_double();
    }
    double spread_bps() const {
        double mid = mid_price().to_double();
        return mid > 0 ? (spread() / mid) * 10000 : 0;
    }
    Price best_bid() const { return bids.empty() ? Price{0} : bids[0].price; }
    Price best_ask() const { return asks.empty() ? Price{0} : asks[0].price; }
    double imbalance() const {
        Quantity bd = 0, ad = 0;
        for (size_t i = 0; i < std::min(size_t(5), bids.size()); ++i)
            bd += bids[i].quantity;
        for (size_t i = 0; i < std::min(size_t(5), asks.size()); ++i)
            ad += asks[i].quantity;
        return (bd + ad) > 0 ? double(bd - ad) / (bd + ad) : 0;
    }
};

struct OrderBookConfig {
    double base_spread_bps = 5.0;
    double spread_vol_sensitivity = 2.0;
    int num_levels = 10;
    Quantity base_level_size = 1000;
    double depth_decay = 0.8;
    double tick_size = 0.01;
    double size_noise = 0.3;
};

class OrderBookSimulator {
public:
    explicit OrderBookSimulator(const OrderBookConfig& config = OrderBookConfig(),
                                unsigned seed = 42)
        : config_(config), rng_(seed) {}

    SimulatedBook initialize(double mid_price, double volatility = 0.20) {
        SimulatedBook book;
        double spread = calculate_spread(volatility);
        // Keep at least one tick on each side so bid/ask stay off the mid after
        // rounding to the tick grid (a sub-tick spread would collapse onto mid).
        spread = std::max(spread, 2.0 * config_.tick_size);
        double half_spread = spread / 2;

        double bid_price = mid_price - half_spread;
        for (int i = 0; i < config_.num_levels; ++i) {
            Quantity size = generate_level_size(i);
            book.bids.push_back(SimulatedLevel(Price::from_double(round_to_tick(bid_price)), size));
            bid_price -= config_.tick_size;
        }

        double ask_price = mid_price + half_spread;
        for (int i = 0; i < config_.num_levels; ++i) {
            Quantity size = generate_level_size(i);
            book.asks.push_back(SimulatedLevel(Price::from_double(round_to_tick(ask_price)), size));
            ask_price += config_.tick_size;
        }
        current_book_ = book;
        return book;
    }

    SimulatedBook update(double new_mid_price, double volatility = 0.20) {
        return initialize(new_mid_price, volatility); // Simplified: rebuild
    }

    double execute_market_order(Quantity quantity, bool is_buy) {
        if (quantity == 0) return 0;
        auto& levels = is_buy ? current_book_.asks : current_book_.bids;
        Quantity remaining = quantity;
        double total_cost = 0, total_filled = 0;
        for (auto& level : levels) {
            if (remaining == 0) break;
            Quantity fill = std::min(remaining, level.quantity);
            total_cost += fill * level.price.to_double();
            total_filled += fill;
            remaining -= fill;
            level.quantity -= fill;
        }
        levels.erase(std::remove_if(levels.begin(), levels.end(),
                                    [](const SimulatedLevel& l) { return l.quantity == 0; }),
                     levels.end());
        return total_filled > 0 ? total_cost / total_filled : 0;
    }

    double estimate_fill_price(Quantity quantity, bool is_buy) const {
        const auto& levels = is_buy ? current_book_.asks : current_book_.bids;
        Quantity remaining = quantity;
        double total_cost = 0, total_qty = 0;
        for (const auto& level : levels) {
            if (remaining == 0) break;
            Quantity fill = std::min(remaining, level.quantity);
            total_cost += fill * level.price.to_double();
            total_qty += fill;
            remaining -= fill;
        }
        return total_qty > 0 ? total_cost / total_qty : 0;
    }

    const SimulatedBook& current_book() const { return current_book_; }

private:
    double calculate_spread(double volatility) const {
        double vol_adjusted =
            config_.base_spread_bps * (1 + config_.spread_vol_sensitivity * volatility);
        return std::clamp(vol_adjusted, 1.0, 50.0) / 10000.0;
    }
    Quantity generate_level_size(int level_idx) {
        double base = config_.base_level_size * std::pow(config_.depth_decay, level_idx);
        double noise = 1.0 + (rng_.uniform() - 0.5) * 2 * config_.size_noise;
        return static_cast<Quantity>(std::max(100.0, base * noise));
    }
    double round_to_tick(double price) const {
        return std::round(price / config_.tick_size) * config_.tick_size;
    }

    OrderBookConfig config_;
    RandomGenerator rng_;
    SimulatedBook current_book_;
};

} // namespace trading::simulation
#endif
