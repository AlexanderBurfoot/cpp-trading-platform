#pragma once

/**
 * @file allocation.hpp
 * @brief Position sizing and portfolio allocation
 */

#ifndef TRADING_STRATEGY_ALLOCATION_HPP
#define TRADING_STRATEGY_ALLOCATION_HPP

#include "../types.hpp"
#include "signal.hpp"
#include <unordered_map>
#include <vector>
#include <cmath>
#include <algorithm>
#include <numeric>

namespace trading::strategy {

//=============================================================================
// Position Sizing Methods
//=============================================================================

/**
 * @brief Position sizing calculator
 */
class PositionSizer {
public:
    virtual ~PositionSizer() = default;

    /**
     * @brief Calculate position size
     * @param capital Available capital
     * @param price Entry price
     * @param signal Trading signal
     * @return Position size (shares/contracts)
     */
    virtual Quantity calculate(double capital, double price, const Signal& signal) const = 0;
    virtual std::string name() const = 0;
};

/**
 * @brief Fixed fractional position sizing
 */
class FixedFractional : public PositionSizer {
public:
    explicit FixedFractional(double fraction = 0.02) : fraction_(fraction) {}

    Quantity calculate(double capital, double price, const Signal& /*signal*/) const override {
        if (price <= 0) return 0;
        double position_value = capital * fraction_;
        return static_cast<Quantity>(std::floor(position_value / price));
    }

    std::string name() const override {
        return "FixedFractional(" + std::to_string(fraction_) + ")";
    }

private:
    double fraction_;
};

/**
 * @brief Fixed dollar amount per trade
 */
class FixedDollar : public PositionSizer {
public:
    explicit FixedDollar(double amount = 10000.0) : amount_(amount) {}

    Quantity calculate(double /*capital*/, double price, const Signal& /*signal*/) const override {
        if (price <= 0) return 0;
        return static_cast<Quantity>(std::floor(amount_ / price));
    }

    std::string name() const override { return "FixedDollar(" + std::to_string(amount_) + ")"; }

private:
    double amount_;
};

/**
 * @brief Risk-based position sizing (% risk per trade)
 */
class RiskBased : public PositionSizer {
public:
    explicit RiskBased(double risk_pct = 0.01, double default_stop_pct = 0.02)
        : risk_pct_(risk_pct), default_stop_pct_(default_stop_pct) {}

    Quantity calculate(double capital, double price, const Signal& signal) const override {
        if (price <= 0) return 0;

        double risk_amount = capital * risk_pct_;
        double stop_distance;

        if (signal.has_stop_loss()) {
            stop_distance = std::abs(price - signal.stop_loss.to_double());
        } else {
            stop_distance = price * default_stop_pct_;
        }

        if (stop_distance <= 0) return 0;
        return static_cast<Quantity>(std::floor(risk_amount / stop_distance));
    }

    std::string name() const override { return "RiskBased(" + std::to_string(risk_pct_) + ")"; }

private:
    double risk_pct_;
    double default_stop_pct_;
};

/**
 * @brief Kelly Criterion position sizing
 */
class KellyCriterion : public PositionSizer {
public:
    KellyCriterion(double win_rate, double avg_win, double avg_loss, double fraction = 0.5)
        : win_rate_(win_rate), win_loss_ratio_(avg_loss > 0 ? avg_win / avg_loss : 1.0),
          kelly_fraction_(fraction) {
        // Kelly = W - (1-W)/R
        full_kelly_ = win_rate_ - (1.0 - win_rate_) / win_loss_ratio_;
        full_kelly_ = std::max(0.0, std::min(1.0, full_kelly_));
    }

    Quantity calculate(double capital, double price, const Signal& /*signal*/) const override {
        if (price <= 0) return 0;
        double position_value = capital * full_kelly_ * kelly_fraction_;
        return static_cast<Quantity>(std::floor(position_value / price));
    }

    double kelly_pct() const { return full_kelly_ * kelly_fraction_; }
    std::string name() const override { return "Kelly(" + std::to_string(kelly_pct()) + ")"; }

private:
    double win_rate_;
    double win_loss_ratio_;
    double kelly_fraction_;
    double full_kelly_;
};

/**
 * @brief Volatility-adjusted position sizing
 */
class VolatilityAdjusted : public PositionSizer {
public:
    VolatilityAdjusted(double target_volatility = 0.10, double lookback_vol = 0.20)
        : target_vol_(target_volatility), current_vol_(lookback_vol) {}

    void set_volatility(double vol) { current_vol_ = vol; }

    Quantity calculate(double capital, double price, const Signal& /*signal*/) const override {
        if (price <= 0 || current_vol_ <= 0) return 0;

        // Adjust position size inversely to volatility
        double vol_scalar = target_vol_ / current_vol_;
        vol_scalar = std::max(0.5, std::min(2.0, vol_scalar)); // Cap adjustment

        double position_value = capital * base_fraction_ * vol_scalar;
        return static_cast<Quantity>(std::floor(position_value / price));
    }

    std::string name() const override { return "VolAdjusted(" + std::to_string(target_vol_) + ")"; }

private:
    double target_vol_;
    double current_vol_;
    double base_fraction_ = 0.10;
};

//=============================================================================
// Portfolio Allocation
//=============================================================================

/**
 * @brief Target allocation for an instrument
 */
struct TargetAllocation {
    InstrumentId instrument;
    double weight = 0.0;         ///< Target weight [-1, 1]
    double current_weight = 0.0; ///< Current weight
    Quantity target_shares = 0;
    Quantity current_shares = 0;

    double deviation() const { return weight - current_weight; }
    bool needs_rebalance(double threshold = 0.01) const {
        return std::abs(deviation()) > threshold;
    }
};

/**
 * @brief Portfolio allocator
 */
class PortfolioAllocator {
public:
    virtual ~PortfolioAllocator() = default;

    /**
     * @brief Calculate target weights from signals
     */
    virtual std::unordered_map<uint64_t, double>
    allocate(const std::vector<Signal>& signals) const = 0;

    virtual std::string name() const = 0;
};

/**
 * @brief Equal weight allocation
 */
class EqualWeight : public PortfolioAllocator {
public:
    explicit EqualWeight(double max_weight = 0.10) : max_weight_(max_weight) {}

    std::unordered_map<uint64_t, double>
    allocate(const std::vector<Signal>& signals) const override {
        std::unordered_map<uint64_t, double> weights;

        // Count non-flat signals
        std::vector<const Signal*> active;
        for (const auto& s : signals) {
            if (!s.is_flat()) active.push_back(&s);
        }

        if (active.empty()) return weights;

        double weight = std::min(max_weight_, 1.0 / active.size());

        for (const auto* s : active) {
            weights[s->instrument.value] = s->is_long() ? weight : -weight;
        }

        return weights;
    }

    std::string name() const override { return "EqualWeight"; }

private:
    double max_weight_;
};

/**
 * @brief Signal strength weighted allocation
 */
class StrengthWeighted : public PortfolioAllocator {
public:
    explicit StrengthWeighted(double max_weight = 0.20) : max_weight_(max_weight) {}

    std::unordered_map<uint64_t, double>
    allocate(const std::vector<Signal>& signals) const override {
        std::unordered_map<uint64_t, double> weights;

        // Sum of absolute strengths
        double total_strength = 0.0;
        for (const auto& s : signals) {
            if (!s.is_flat()) {
                total_strength += std::abs(s.strength);
            }
        }

        if (total_strength == 0) return weights;

        for (const auto& s : signals) {
            if (!s.is_flat()) {
                double raw_weight = (s.strength / total_strength);
                double capped_weight = std::min(raw_weight, max_weight_);
                weights[s.instrument.value] = s.is_long() ? capped_weight : -capped_weight;
            }
        }

        return weights;
    }

    std::string name() const override { return "StrengthWeighted"; }

private:
    double max_weight_;
};

/**
 * @brief Risk parity allocation
 */
class RiskParity : public PortfolioAllocator {
public:
    void set_volatility(InstrumentId inst, double vol) { volatilities_[inst.value] = vol; }

    std::unordered_map<uint64_t, double>
    allocate(const std::vector<Signal>& signals) const override {
        std::unordered_map<uint64_t, double> weights;

        // Inverse volatility weighting
        double total_inv_vol = 0.0;
        for (const auto& s : signals) {
            if (!s.is_flat()) {
                auto it = volatilities_.find(s.instrument.value);
                double vol = (it != volatilities_.end()) ? it->second : default_vol_;
                if (vol > 0) total_inv_vol += 1.0 / vol;
            }
        }

        if (total_inv_vol == 0) return weights;

        for (const auto& s : signals) {
            if (!s.is_flat()) {
                auto it = volatilities_.find(s.instrument.value);
                double vol = (it != volatilities_.end()) ? it->second : default_vol_;
                if (vol > 0) {
                    double weight = (1.0 / vol) / total_inv_vol;
                    weights[s.instrument.value] = s.is_long() ? weight : -weight;
                }
            }
        }

        return weights;
    }

    std::string name() const override { return "RiskParity"; }

private:
    std::unordered_map<uint64_t, double> volatilities_;
    double default_vol_ = 0.20;
};

//=============================================================================
// Rebalancing
//=============================================================================

/**
 * @brief Calculate trades needed to rebalance
 */
struct RebalanceTrade {
    InstrumentId instrument;
    Quantity quantity; ///< Positive = buy, negative = sell
    double target_weight;
};

inline std::vector<RebalanceTrade>
calculate_rebalance(const std::unordered_map<uint64_t, double>& target_weights,
                    const std::unordered_map<uint64_t, Quantity>& current_positions,
                    const std::unordered_map<uint64_t, double>& prices, double portfolio_value,
                    double threshold = 0.01) {

    std::vector<RebalanceTrade> trades;

    // Process all target weights
    for (const auto& [inst_id, target_weight] : target_weights) {
        auto price_it = prices.find(inst_id);
        if (price_it == prices.end() || price_it->second <= 0) continue;

        double price = price_it->second;
        Quantity current_qty = 0;

        auto pos_it = current_positions.find(inst_id);
        if (pos_it != current_positions.end()) {
            current_qty = pos_it->second;
        }

        double current_weight = (current_qty * price) / portfolio_value;
        double weight_diff = target_weight - current_weight;

        if (std::abs(weight_diff) > threshold) {
            double target_value = portfolio_value * target_weight;
            Quantity target_qty = static_cast<Quantity>(target_value / price);
            Quantity trade_qty = target_qty - current_qty;

            if (trade_qty != 0) {
                trades.push_back({InstrumentId{inst_id}, trade_qty, target_weight});
            }
        }
    }

    // Close positions not in target
    for (const auto& [inst_id, current_qty] : current_positions) {
        if (current_qty != 0 && target_weights.find(inst_id) == target_weights.end()) {
            trades.push_back({InstrumentId{inst_id}, -current_qty, 0.0});
        }
    }

    return trades;
}

} // namespace trading::strategy

#endif // TRADING_STRATEGY_ALLOCATION_HPP
