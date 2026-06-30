#pragma once

/**
 * @file tick.hpp
 * @brief Tick-level market data structures
 */

#ifndef TRADING_HISTORICAL_TICK_HPP
#define TRADING_HISTORICAL_TICK_HPP

#include "../types.hpp"
#include <cstdint>
#include <ostream>

namespace trading::historical {

enum class TickType : uint8_t { TRADE = 0, QUOTE = 1, BID = 2, ASK = 3 };

enum class TradeCondition : uint8_t {
    REGULAR = 0,
    ODD_LOT = 1,
    FORM_T = 2,
    OPENING = 3,
    CLOSING = 4
};

enum class QuoteCondition : uint8_t { REGULAR = 0, SLOW = 1, CLOSING = 2, FAST_TRADING = 3 };

/**
 * @brief Single executed trade
 */
struct Trade {
    InstrumentId instrument;
    Timestamp timestamp;
    Price price;
    Quantity size;
    TradeCondition condition = TradeCondition::REGULAR;
    char exchange = ' ';
    uint64_t sequence = 0;

    Trade() = default;
    Trade(InstrumentId inst, Timestamp ts, Price p, Quantity s)
        : instrument(inst), timestamp(ts), price(p), size(s) {}
    Trade(InstrumentId inst, Timestamp ts, double p, Quantity s)
        : instrument(inst), timestamp(ts), price(Price::from_double(p)), size(s) {}

    bool is_valid() const { return instrument.value != 0 && price.is_valid() && size > 0; }
    double notional() const { return price.to_double() * size; }
    bool operator<(const Trade& o) const {
        return timestamp != o.timestamp ? timestamp < o.timestamp : sequence < o.sequence;
    }
};

/**
 * @brief Bid/Ask quote update
 */
struct Quote {
    InstrumentId instrument;
    Timestamp timestamp;
    Price bid_price;
    Price ask_price;
    Quantity bid_size = 0;
    Quantity ask_size = 0;
    QuoteCondition condition = QuoteCondition::REGULAR;
    uint64_t sequence = 0;

    Quote() = default;
    Quote(InstrumentId inst, Timestamp ts, Price bid, Price ask, Quantity bid_sz = 0,
          Quantity ask_sz = 0)
        : instrument(inst), timestamp(ts), bid_price(bid), ask_price(ask), bid_size(bid_sz),
          ask_size(ask_sz) {}
    Quote(InstrumentId inst, Timestamp ts, double bid, double ask, Quantity bid_sz = 0,
          Quantity ask_sz = 0)
        : instrument(inst), timestamp(ts), bid_price(Price::from_double(bid)),
          ask_price(Price::from_double(ask)), bid_size(bid_sz), ask_size(ask_sz) {}

    bool is_valid() const {
        return instrument.value != 0 && bid_price.is_valid() && ask_price.is_valid() &&
               bid_price < ask_price;
    }
    bool is_crossed() const {
        return bid_price.is_valid() && ask_price.is_valid() && bid_price >= ask_price;
    }
    Price mid() const {
        return is_valid() ? Price((bid_price.ticks() + ask_price.ticks()) / 2) : Price{};
    }
    Price spread() const { return is_valid() ? ask_price - bid_price : Price{}; }
    double spread_bps() const {
        Price m = mid();
        return m.is_valid() ? spread().to_double() / m.to_double() * 10000.0 : 0.0;
    }
    bool operator<(const Quote& o) const {
        return timestamp != o.timestamp ? timestamp < o.timestamp : sequence < o.sequence;
    }
};

/**
 * @brief Generic tick (trade or quote)
 */
struct Tick {
    TickType type = TickType::TRADE;
    InstrumentId instrument;
    Timestamp timestamp;
    Price price;
    Quantity size = 0;
    Price bid_price, ask_price;
    Quantity bid_size = 0, ask_size = 0;
    uint64_t sequence = 0;

    Tick() = default;
    explicit Tick(const Trade& t)
        : type(TickType::TRADE), instrument(t.instrument), timestamp(t.timestamp), price(t.price),
          size(t.size), sequence(t.sequence) {}
    explicit Tick(const Quote& q)
        : type(TickType::QUOTE), instrument(q.instrument), timestamp(q.timestamp), price(q.mid()),
          size(q.bid_size + q.ask_size), bid_price(q.bid_price), ask_price(q.ask_price),
          bid_size(q.bid_size), ask_size(q.ask_size), sequence(q.sequence) {}

    bool is_trade() const { return type == TickType::TRADE; }
    bool is_quote() const { return type == TickType::QUOTE; }
    bool is_valid() const { return instrument.value != 0 && price.is_valid(); }
    bool operator<(const Tick& o) const {
        return timestamp != o.timestamp ? timestamp < o.timestamp : sequence < o.sequence;
    }
};

inline std::ostream& operator<<(std::ostream& os, const Trade& t) {
    return os << "Trade{" << t.instrument.value << " @ " << t.price.to_double() << " x " << t.size
              << "}";
}
inline std::ostream& operator<<(std::ostream& os, const Quote& q) {
    return os << "Quote{" << q.instrument.value << " " << q.bid_price.to_double() << "/"
              << q.ask_price.to_double() << "}";
}

} // namespace trading::historical

#endif // TRADING_HISTORICAL_TICK_HPP
