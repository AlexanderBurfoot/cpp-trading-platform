#pragma once

/**
 * @file pnl_calculator.hpp
 * @brief Real-time and end-of-day P&L calculation
 * 
 * Implements:
 * - Realized vs unrealized P&L
 * - Mark-to-market valuation
 * - Position-level and portfolio-level P&L
 * - Intraday P&L tracking
 */

#ifndef TRADING_ATTRIBUTION_PNL_CALCULATOR_HPP
#define TRADING_ATTRIBUTION_PNL_CALCULATOR_HPP

#include "../types.hpp"
#include <unordered_map>
#include <vector>
#include <string>
#include <cmath>
#include <algorithm>
#include <numeric>

namespace trading::attribution {

//=============================================================================
// Position Record
//=============================================================================

struct PositionRecord {
    InstrumentId instrument;
    int64_t quantity = 0;      // Current position (negative for short)
    double avg_cost = 0.0;     // Average cost basis
    double total_cost = 0.0;   // Total cost of position
    double market_value = 0.0; // Current market value
    double last_price = 0.0;   // Last mark price

    // P&L components
    double realized_pnl = 0.0;   // Closed P&L
    double unrealized_pnl = 0.0; // Open P&L (MTM)
    double total_pnl = 0.0;      // Realized + Unrealized

    // Trading activity
    Quantity total_bought = 0;
    Quantity total_sold = 0;
    double total_buy_value = 0.0;
    double total_sell_value = 0.0;
    int trade_count = 0;

    // Fees and costs
    double commission = 0.0;
    double fees = 0.0;

    bool is_long() const { return quantity > 0; }
    bool is_short() const { return quantity < 0; }
    bool is_flat() const { return quantity == 0; }

    double net_pnl() const { return total_pnl - commission - fees; }
};

//=============================================================================
// Trade Record for P&L
//=============================================================================

struct PnLTrade {
    uint64_t trade_id = 0;
    InstrumentId instrument;
    Timestamp timestamp;

    int64_t quantity = 0; // Positive for buy, negative for sell
    double price = 0.0;
    double value = 0.0; // quantity * price

    double commission = 0.0;
    double fees = 0.0;

    // P&L impact
    double realized_pnl = 0.0;   // P&L realized by this trade
    double position_after = 0.0; // Position after trade
    double avg_cost_after = 0.0; // Avg cost after trade

    bool is_buy() const { return quantity > 0; }
    bool is_sell() const { return quantity < 0; }
};

//=============================================================================
// P&L Snapshot
//=============================================================================

struct PnLSnapshot {
    Timestamp timestamp;

    double total_realized = 0.0;
    double total_unrealized = 0.0;
    double total_pnl = 0.0;
    double total_commission = 0.0;
    double total_fees = 0.0;
    double net_pnl = 0.0;

    double portfolio_value = 0.0; // Cash + positions MTM
    double cash = 0.0;
    double positions_value = 0.0;

    int num_positions = 0;
    int num_trades = 0;
};

//=============================================================================
// P&L Calculator
//=============================================================================

class PnLCalculator {
public:
    enum class CostMethod {
        FIFO,   // First in, first out
        LIFO,   // Last in, first out
        AVERAGE // Average cost
    };

    explicit PnLCalculator(CostMethod method = CostMethod::AVERAGE, double initial_cash = 0.0)
        : cost_method_(method), cash_(initial_cash), initial_cash_(initial_cash) {}

    //=========================================================================
    // Trade Processing
    //=========================================================================

    /**
     * @brief Process a trade and update P&L
     */
    void process_trade(const PnLTrade& trade) {
        auto& pos = positions_[trade.instrument.value];
        pos.instrument = trade.instrument;

        PnLTrade processed = trade;
        processed.trade_id = ++next_trade_id_;

        double trade_value = static_cast<double>(std::abs(trade.quantity)) * trade.price;

        if (trade.is_buy()) {
            // Buying
            processed.realized_pnl = process_buy(pos, trade.quantity, trade.price);
            cash_ -= trade_value;
            pos.total_bought += trade.quantity;
            pos.total_buy_value += trade_value;
        } else {
            // Selling
            processed.realized_pnl = process_sell(pos, -trade.quantity, trade.price);
            cash_ += trade_value;
            pos.total_sold += (-trade.quantity);
            pos.total_sell_value += trade_value;
        }

        // Apply costs
        pos.commission += trade.commission;
        pos.fees += trade.fees;
        cash_ -= (trade.commission + trade.fees);

        processed.position_after = pos.quantity;
        processed.avg_cost_after = pos.avg_cost;

        pos.trade_count++;
        pos.last_price = trade.price;

        // Update MTM
        update_position_mtm(pos);

        trades_.push_back(processed);
    }

    /**
     * @brief Mark positions to market
     */
    void mark_to_market(InstrumentId instrument, double price) {
        auto it = positions_.find(instrument.value);
        if (it != positions_.end()) {
            it->second.last_price = price;
            update_position_mtm(it->second);
        }
    }

    /**
     * @brief Mark all positions to market
     */
    void mark_all_to_market(const std::unordered_map<uint64_t, double>& prices) {
        for (auto& [inst_id, pos] : positions_) {
            auto it = prices.find(inst_id);
            if (it != prices.end()) {
                pos.last_price = it->second;
                update_position_mtm(pos);
            }
        }
    }

    //=========================================================================
    // P&L Queries
    //=========================================================================

    /**
     * @brief Get current P&L snapshot
     */
    PnLSnapshot get_snapshot(Timestamp ts = Timestamp{}) const {
        PnLSnapshot snap;
        snap.timestamp = ts;
        snap.cash = cash_;

        for (const auto& [_, pos] : positions_) {
            snap.total_realized += pos.realized_pnl;
            snap.total_unrealized += pos.unrealized_pnl;
            snap.total_commission += pos.commission;
            snap.total_fees += pos.fees;
            snap.positions_value += pos.market_value;

            if (!pos.is_flat()) {
                snap.num_positions++;
            }
        }

        snap.total_pnl = snap.total_realized + snap.total_unrealized;
        snap.net_pnl = snap.total_pnl - snap.total_commission - snap.total_fees;
        snap.portfolio_value = snap.cash + snap.positions_value;
        snap.num_trades = trades_.size();

        return snap;
    }

    /**
     * @brief Get position record
     */
    const PositionRecord* get_position(InstrumentId instrument) const {
        auto it = positions_.find(instrument.value);
        return it != positions_.end() ? &it->second : nullptr;
    }

    /**
     * @brief Get all positions
     */
    std::vector<PositionRecord> get_all_positions() const {
        std::vector<PositionRecord> result;
        for (const auto& [_, pos] : positions_) {
            result.push_back(pos);
        }
        return result;
    }

    /**
     * @brief Get all trades
     */
    const std::vector<PnLTrade>& get_trades() const { return trades_; }

    /**
     * @brief Get trades for instrument
     */
    std::vector<PnLTrade> get_trades(InstrumentId instrument) const {
        std::vector<PnLTrade> result;
        for (const auto& trade : trades_) {
            if (trade.instrument.value == instrument.value) {
                result.push_back(trade);
            }
        }
        return result;
    }

    //=========================================================================
    // Portfolio Metrics
    //=========================================================================

    double total_realized_pnl() const {
        double total = 0;
        for (const auto& [_, pos] : positions_)
            total += pos.realized_pnl;
        return total;
    }

    double total_unrealized_pnl() const {
        double total = 0;
        for (const auto& [_, pos] : positions_)
            total += pos.unrealized_pnl;
        return total;
    }

    double total_pnl() const { return total_realized_pnl() + total_unrealized_pnl(); }

    double total_commission() const {
        double total = 0;
        for (const auto& [_, pos] : positions_)
            total += pos.commission;
        return total;
    }

    double net_pnl() const { return total_pnl() - total_commission(); }

    double portfolio_value() const { return cash_ + positions_value(); }

    double positions_value() const {
        double total = 0;
        for (const auto& [_, pos] : positions_)
            total += pos.market_value;
        return total;
    }

    double cash() const { return cash_; }

    double return_pct() const {
        return initial_cash_ > 0 ? (portfolio_value() - initial_cash_) / initial_cash_ * 100 : 0;
    }

    //=========================================================================
    // Reset
    //=========================================================================

    void reset() {
        positions_.clear();
        trades_.clear();
        cash_ = initial_cash_;
        next_trade_id_ = 0;
    }

private:
    double process_buy(PositionRecord& pos, int64_t qty, double price) {
        double realized = 0;

        if (pos.is_short()) {
            // Covering short position
            int64_t cover_qty = std::min(qty, static_cast<int64_t>(-pos.quantity));
            realized = cover_qty * (pos.avg_cost - price); // Profit if price dropped

            pos.quantity += cover_qty;
            qty -= cover_qty;

            if (pos.is_flat()) {
                pos.avg_cost = 0;
                pos.total_cost = 0;
            }
        }

        if (qty > 0) {
            // Opening/adding to long
            double new_cost = qty * price;
            pos.total_cost += new_cost;
            pos.quantity += qty;
            pos.avg_cost = pos.total_cost / pos.quantity;
        }

        pos.realized_pnl += realized;
        return realized;
    }

    double process_sell(PositionRecord& pos, int64_t qty, double price) {
        double realized = 0;

        if (pos.is_long()) {
            // Closing long position
            int64_t close_qty = std::min(qty, pos.quantity);
            realized = close_qty * (price - pos.avg_cost); // Profit if price rose

            pos.quantity -= close_qty;
            qty -= close_qty;

            if (pos.is_flat()) {
                pos.avg_cost = 0;
                pos.total_cost = 0;
            } else {
                pos.total_cost = pos.quantity * pos.avg_cost;
            }
        }

        if (qty > 0) {
            // Opening/adding to short
            double new_cost = qty * price;
            if (pos.is_flat()) {
                pos.avg_cost = price;
                pos.total_cost = new_cost;
            } else {
                pos.total_cost += new_cost;
                pos.avg_cost = pos.total_cost / (-pos.quantity + qty);
            }
            pos.quantity -= qty;
        }

        pos.realized_pnl += realized;
        return realized;
    }

    void update_position_mtm(PositionRecord& pos) {
        pos.market_value = pos.quantity * pos.last_price;

        if (pos.is_long()) {
            pos.unrealized_pnl = pos.quantity * (pos.last_price - pos.avg_cost);
        } else if (pos.is_short()) {
            pos.unrealized_pnl = (-pos.quantity) * (pos.avg_cost - pos.last_price);
        } else {
            pos.unrealized_pnl = 0;
        }

        pos.total_pnl = pos.realized_pnl + pos.unrealized_pnl;
    }

private:
    [[maybe_unused]] CostMethod cost_method_;
    double cash_;
    double initial_cash_;

    std::unordered_map<uint64_t, PositionRecord> positions_;
    std::vector<PnLTrade> trades_;
    uint64_t next_trade_id_ = 0;
};

//=============================================================================
// Intraday P&L Tracker
//=============================================================================

class IntradayPnLTracker {
public:
    struct TimeSlice {
        Timestamp timestamp;
        double pnl;
        double realized;
        double unrealized;
        double portfolio_value;
    };

    explicit IntradayPnLTracker(PnLCalculator& calculator) : calculator_(calculator) {}

    void record_snapshot(Timestamp ts) {
        auto snap = calculator_.get_snapshot(ts);
        TimeSlice slice;
        slice.timestamp = ts;
        slice.pnl = snap.net_pnl;
        slice.realized = snap.total_realized;
        slice.unrealized = snap.total_unrealized;
        slice.portfolio_value = snap.portfolio_value;

        history_.push_back(slice);
    }

    const std::vector<TimeSlice>& history() const { return history_; }

    double high_water_mark() const {
        if (history_.empty()) return 0;
        return std::max_element(
                   history_.begin(), history_.end(),
                   [](const TimeSlice& a, const TimeSlice& b) { return a.pnl < b.pnl; })
            ->pnl;
    }

    double low_water_mark() const {
        if (history_.empty()) return 0;
        return std::min_element(
                   history_.begin(), history_.end(),
                   [](const TimeSlice& a, const TimeSlice& b) { return a.pnl < b.pnl; })
            ->pnl;
    }

    double max_drawdown() const {
        if (history_.empty()) return 0;
        double hwm = history_[0].portfolio_value;
        double max_dd = 0;
        for (const auto& slice : history_) {
            hwm = std::max(hwm, slice.portfolio_value);
            double dd = (hwm - slice.portfolio_value) / hwm;
            max_dd = std::max(max_dd, dd);
        }
        return max_dd;
    }

    void clear() { history_.clear(); }

private:
    PnLCalculator& calculator_;
    std::vector<TimeSlice> history_;
};

} // namespace trading::attribution

#endif // TRADING_ATTRIBUTION_PNL_CALCULATOR_HPP
