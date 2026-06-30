#pragma once

#ifndef TRADING_SIMULATION_MARKET_IMPACT_HPP
#define TRADING_SIMULATION_MARKET_IMPACT_HPP

#include "../types.hpp"
#include <cmath>
#include <vector>
#include <memory>
#include <algorithm>
#include <numeric>

namespace trading::simulation {

struct ImpactResult {
    double temporary_impact = 0;
    double permanent_impact = 0;
    double total_impact = 0;
    double execution_cost = 0;
    double vwap_slippage = 0;
};

class IMarketImpactModel {
public:
    virtual ~IMarketImpactModel() = default;
    virtual ImpactResult calculate(Quantity order_size, double price, double daily_volume,
                                   double volatility, double spread = 0.01) const = 0;
    virtual std::string name() const = 0;
};

class SquareRootImpact : public IMarketImpactModel {
public:
    SquareRootImpact(double eta = 0.3, double temp_frac = 0.7) : eta_(eta), temp_frac_(temp_frac) {}

    ImpactResult calculate(Quantity order_size, double price, double daily_volume,
                           double volatility, double spread) const override {
        ImpactResult result;
        if (daily_volume <= 0 || order_size == 0) return result;
        double participation = static_cast<double>(order_size) / daily_volume;
        result.total_impact = eta_ * volatility * std::sqrt(participation) * price;
        result.temporary_impact = result.total_impact * temp_frac_;
        result.permanent_impact = result.total_impact * (1 - temp_frac_);
        result.execution_cost = (result.total_impact / price + spread / 2) * 10000;
        result.vwap_slippage = result.total_impact + spread * price / 2;
        return result;
    }
    std::string name() const override { return "SquareRoot"; }

private:
    double eta_, temp_frac_;
};

class AlmgrenChrissImpact : public IMarketImpactModel {
public:
    AlmgrenChrissImpact(double epsilon = 0.0625, double eta = 2.5e-6, double gamma = 2.5e-7)
        : epsilon_(epsilon), eta_(eta), gamma_(gamma) {}

    ImpactResult calculate(Quantity order_size, double price, double /*daily_volume*/,
                           double /*volatility*/, double spread) const override {
        ImpactResult result;
        if (order_size == 0) return result;
        double Q = static_cast<double>(order_size);
        double v = Q; // Assume 1-day execution
        result.temporary_impact = (epsilon_ + eta_ * std::abs(v)) * Q;
        result.permanent_impact = gamma_ * Q * price;
        result.total_impact = result.temporary_impact + result.permanent_impact;
        double spread_cost = spread * Q / 2;
        result.execution_cost = ((result.total_impact + spread_cost) / (price * Q)) * 10000;
        result.vwap_slippage = result.total_impact / Q;
        return result;
    }

    std::vector<Quantity> optimal_trajectory(Quantity total_shares, int num_intervals,
                                             double risk_aversion, double volatility) const {
        std::vector<Quantity> trajectory(num_intervals);
        double X = static_cast<double>(total_shares);
        double tau = 1.0 / num_intervals;
        double kappa = std::sqrt(risk_aversion * volatility * volatility / eta_);
        double kappa_T = kappa * 1.0;
        double remaining = X;
        for (int j = 0; j < num_intervals; ++j) {
            double t_j = j * tau, t_next = (j + 1) * tau;
            auto x_star = [&](double t) {
                return X * std::sinh(kappa * (1.0 - t)) / std::sinh(kappa_T);
            };
            double trade = x_star(t_j) - x_star(t_next);
            trade = std::clamp(trade, 0.0, remaining);
            trajectory[j] = static_cast<Quantity>(trade);
            // Decrement by the integer actually assigned so the leftover from
            // truncation accumulates and is conserved in the final interval.
            remaining -= static_cast<double>(trajectory[j]);
        }
        if (remaining > 0 && num_intervals > 0)
            trajectory[num_intervals - 1] += static_cast<Quantity>(remaining);
        return trajectory;
    }
    std::string name() const override { return "AlmgrenChriss"; }

private:
    double epsilon_, eta_, gamma_;
};

class ImpactCalculator {
public:
    ImpactCalculator() : model_(std::make_shared<SquareRootImpact>()) {}
    explicit ImpactCalculator(std::shared_ptr<IMarketImpactModel> model)
        : model_(std::move(model)) {}
    void set_model(std::shared_ptr<IMarketImpactModel> model) { model_ = std::move(model); }
    ImpactResult calculate(Quantity order_size, double price, double daily_volume,
                           double volatility, double spread = 0.01) const {
        return model_->calculate(order_size, price, daily_volume, volatility, spread);
    }

private:
    std::shared_ptr<IMarketImpactModel> model_;
};

} // namespace trading::simulation
#endif
