#pragma once

/**
 * @file cost_model.hpp
 * @brief Transaction cost modeling
 */

#ifndef TRADING_BACKTEST_COST_MODEL_HPP
#define TRADING_BACKTEST_COST_MODEL_HPP

#include "../types.hpp"
#include "../historical/bar.hpp"
#include "backtest_config.hpp"
#include <cmath>
#include <algorithm>

namespace trading::backtest {

using namespace trading::historical;

//=============================================================================
// Cost Breakdown
//=============================================================================

struct CostBreakdown {
    double commission = 0.0;
    double slippage = 0.0;
    double spread_cost = 0.0;
    double market_impact = 0.0;
    double borrow_cost = 0.0;
    double financing_cost = 0.0;

    double total() const {
        return commission + slippage + spread_cost + market_impact + borrow_cost + financing_cost;
    }

    CostBreakdown& operator+=(const CostBreakdown& other) {
        commission += other.commission;
        slippage += other.slippage;
        spread_cost += other.spread_cost;
        market_impact += other.market_impact;
        borrow_cost += other.borrow_cost;
        financing_cost += other.financing_cost;
        return *this;
    }
};

//=============================================================================
// Cost Model Interface
//=============================================================================

class ICostModel {
public:
    virtual ~ICostModel() = default;

    /**
     * @brief Calculate execution price including costs
     * @param price Reference price
     * @param quantity Order quantity (positive = buy, negative = sell)
     * @param bar Current bar for volatility/volume info
     * @return Execution price after costs
     */
    virtual double execution_price(double price, int64_t quantity, const Bar& bar) const = 0;

    /**
     * @brief Get detailed cost breakdown
     */
    virtual CostBreakdown calculate_costs(double price, int64_t quantity, const Bar& bar) const = 0;
};

//=============================================================================
// Standard Cost Model
//=============================================================================

class StandardCostModel : public ICostModel {
public:
    explicit StandardCostModel(const CostConfig& config = CostConfig()) : config_(config) {}

    double execution_price(double price, int64_t quantity, const Bar& bar) const override {
        if (quantity == 0) return price;

        double costs = calculate_costs(price, quantity, bar).total();
        double cost_per_share = costs / std::abs(quantity);

        // Buy: pay more, Sell: receive less
        return quantity > 0 ? price + cost_per_share : price - cost_per_share;
    }

    CostBreakdown calculate_costs(double price, int64_t quantity, const Bar& bar) const override {
        CostBreakdown costs;
        int64_t abs_qty = std::abs(quantity);
        double notional = price * abs_qty;

        // Commission
        costs.commission = calculate_commission(notional, abs_qty);

        // Slippage
        costs.slippage = calculate_slippage(price, abs_qty, bar);

        // Spread (half spread for each side)
        costs.spread_cost = calculate_spread_cost(price, abs_qty);

        // Market impact (for large orders)
        costs.market_impact = calculate_market_impact(price, abs_qty, bar);

        return costs;
    }

    //=========================================================================
    // Borrow costs for shorts
    //=========================================================================

    double daily_borrow_cost(double position_value) const {
        return position_value * config_.borrow_rate_annual / 252.0;
    }

    //=========================================================================
    // Financing costs
    //=========================================================================

    double daily_financing_cost(double margin_used) const {
        return margin_used * config_.margin_rate_annual / 252.0;
    }

private:
    double calculate_commission(double notional, int64_t shares) const {
        double commission = 0.0;

        // Per share
        commission += shares * config_.commission_per_share;

        // Per trade
        commission += config_.commission_per_trade;

        // Percentage
        commission += notional * config_.commission_pct;

        // Apply min/max
        if (config_.min_commission > 0) {
            commission = std::max(commission, config_.min_commission);
        }
        if (config_.max_commission > 0) {
            commission = std::min(commission, config_.max_commission);
        }

        return commission;
    }

    double calculate_slippage(double price, int64_t shares, const Bar& bar) const {
        switch (config_.slippage_model) {
        case SlippageModel::NONE:
            return 0.0;

        case SlippageModel::FIXED:
            return shares * config_.slippage_fixed;

        case SlippageModel::PERCENTAGE:
            return price * shares * config_.slippage_pct;

        case SlippageModel::VOLATILITY_BASED: {
            double range = bar.high.to_double() - bar.low.to_double();
            double vol_slippage = range * config_.slippage_vol_mult;
            return shares * vol_slippage;
        }

        case SlippageModel::SPREAD_BASED: {
            double spread = price * config_.default_spread_bps / 10000.0;
            return shares * spread;
        }
        }
        return 0.0;
    }

    double calculate_spread_cost(double price, int64_t shares) const {
        double half_spread = price * config_.default_spread_bps / 20000.0;
        return shares * half_spread;
    }

    double calculate_market_impact(double price, int64_t shares, const Bar& bar) const {
        if (bar.volume == 0) return 0.0;

        // Simple square-root market impact model
        // Impact = sigma * sqrt(Q/V) where Q = shares, V = volume
        double participation = static_cast<double>(shares) / bar.volume;

        if (participation < 0.01) return 0.0; // Negligible for small orders

        double volatility = (bar.high.to_double() - bar.low.to_double()) / price;
        double impact = volatility * std::sqrt(participation) * price * shares;

        return impact;
    }

private:
    CostConfig config_;
};

//=============================================================================
// Zero Cost Model (for testing)
//=============================================================================

class ZeroCostModel : public ICostModel {
public:
    double execution_price(double price, int64_t /*quantity*/, const Bar& /*bar*/) const override {
        return price;
    }

    CostBreakdown calculate_costs(double /*price*/, int64_t /*quantity*/,
                                  const Bar& /*bar*/) const override {
        return CostBreakdown{};
    }
};

//=============================================================================
// Fixed Cost Model (simple fixed cost per trade)
//=============================================================================

class FixedCostModel : public ICostModel {
public:
    explicit FixedCostModel(double cost_per_trade = 10.0, double slippage_per_share = 0.01)
        : cost_per_trade_(cost_per_trade), slippage_per_share_(slippage_per_share) {}

    double execution_price(double price, int64_t quantity, const Bar& /*bar*/) const override {
        if (quantity == 0) return price;

        double slippage = slippage_per_share_;
        return quantity > 0 ? price + slippage : price - slippage;
    }

    CostBreakdown calculate_costs(double price, int64_t quantity,
                                  const Bar& /*bar*/) const override {
        CostBreakdown costs;
        costs.commission = cost_per_trade_;
        costs.slippage = std::abs(quantity) * slippage_per_share_;
        return costs;
    }

private:
    double cost_per_trade_;
    double slippage_per_share_;
};

} // namespace trading::backtest

#endif // TRADING_BACKTEST_COST_MODEL_HPP
