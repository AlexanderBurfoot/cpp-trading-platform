#pragma once

/**
 * @file rebalancer.hpp
 * @brief Portfolio Rebalancing and Trade Generation
 * 
 * Implements:
 * - Target weight rebalancing
 * - Threshold-based rebalancing
 * - Tax-aware rebalancing
 * - Transaction cost optimization
 * - Trade list generation
 */

#ifndef TRADING_PORTFOLIO_REBALANCER_HPP
#define TRADING_PORTFOLIO_REBALANCER_HPP

#include "../types.hpp"
#include <vector>
#include <string>
#include <cmath>
#include <algorithm>
#include <map>
#include <set>

namespace trading::portfolio {

//=============================================================================
// Portfolio Holdings
//=============================================================================

struct Holding {
    std::string symbol;
    InstrumentId instrument;
    double quantity = 0;
    double price = 0;
    double market_value = 0;
    double cost_basis = 0;
    double unrealized_pnl = 0;
    double weight = 0;

    // Tax lots (simplified)
    double short_term_gain = 0;
    double long_term_gain = 0;
};

struct Portfolio {
    std::vector<Holding> holdings;
    double total_value = 0;
    double cash = 0;

    void recalculate() {
        total_value = cash;
        for (auto& h : holdings) {
            h.market_value = h.quantity * h.price;
            h.unrealized_pnl = h.market_value - h.cost_basis;
            total_value += h.market_value;
        }
        for (auto& h : holdings) {
            h.weight = total_value > 0 ? h.market_value / total_value : 0;
        }
    }

    double get_weight(const std::string& symbol) const {
        for (const auto& h : holdings) {
            if (h.symbol == symbol) return h.weight;
        }
        return 0;
    }

    const Holding* get_holding(const std::string& symbol) const {
        for (const auto& h : holdings) {
            if (h.symbol == symbol) return &h;
        }
        return nullptr;
    }
};

//=============================================================================
// Rebalancing Trade
//=============================================================================

struct RebalanceTrade {
    std::string symbol;
    InstrumentId instrument;

    double current_weight = 0;
    double target_weight = 0;
    double weight_delta = 0;

    double current_value = 0;
    double target_value = 0;
    double trade_value = 0;

    double quantity = 0; // Positive = buy, negative = sell
    double price = 0;

    double estimated_cost = 0; // Transaction costs
    double tax_impact = 0;     // Estimated tax from sale

    bool is_buy() const { return quantity > 0; }
    bool is_sell() const { return quantity < 0; }
};

struct RebalanceResult {
    std::vector<RebalanceTrade> trades;

    double total_buy_value = 0;
    double total_sell_value = 0;
    double total_turnover = 0;
    double total_transaction_cost = 0;
    double total_tax_impact = 0;

    double tracking_error_before = 0;
    double tracking_error_after = 0;

    int num_buys = 0;
    int num_sells = 0;

    bool is_valid = true;
    std::string message;
};

//=============================================================================
// Rebalancing Configuration
//=============================================================================

struct RebalanceConfig {
    // Thresholds
    double absolute_threshold = 0.02; // 2% absolute deviation
    double relative_threshold = 0.25; // 25% relative deviation

    // Transaction costs
    double commission_per_trade = 0;
    double commission_rate = 0;   // As fraction of trade value
    double spread_cost = 0.001;   // 10 bps
    double market_impact = 0.001; // 10 bps

    // Tax settings
    double short_term_tax_rate = 0.35;
    double long_term_tax_rate = 0.15;
    bool tax_aware = false;

    // Constraints
    double min_trade_value = 100; // Minimum trade size
    double min_trade_pct = 0.001; // Minimum trade as % of portfolio
    bool round_lots = false;      // Round to 100 shares
    int lot_size = 100;

    // Cash management
    double target_cash_pct = 0.02; // Target cash buffer
    double max_cash_pct = 0.10;    // Max cash before investing
};

//=============================================================================
// Portfolio Rebalancer
//=============================================================================

class Rebalancer {
public:
    explicit Rebalancer(const RebalanceConfig& config = RebalanceConfig()) : config_(config) {}

    /**
     * @brief Calculate trades to rebalance to target weights
     */
    RebalanceResult rebalance_to_targets(const Portfolio& current,
                                         const std::map<std::string, double>& target_weights) {

        RebalanceResult result;

        // Calculate target values
        double investable = current.total_value * (1 - config_.target_cash_pct);

        // Build symbol set
        std::set<std::string> all_symbols;
        for (const auto& h : current.holdings) {
            all_symbols.insert(h.symbol);
        }
        for (const auto& [sym, w] : target_weights) {
            all_symbols.insert(sym);
        }

        // Calculate trades
        for (const std::string& symbol : all_symbols) {
            RebalanceTrade trade;
            trade.symbol = symbol;

            const Holding* holding = current.get_holding(symbol);
            auto target_it = target_weights.find(symbol);

            trade.current_weight = holding ? holding->weight : 0;
            trade.target_weight = target_it != target_weights.end() ? target_it->second : 0;
            trade.weight_delta = trade.target_weight - trade.current_weight;

            trade.current_value = holding ? holding->market_value : 0;
            trade.target_value = trade.target_weight * investable;
            trade.trade_value = trade.target_value - trade.current_value;

            trade.price = holding ? holding->price : 0;
            if (trade.price > 0) {
                trade.quantity = trade.trade_value / trade.price;

                if (config_.round_lots) {
                    trade.quantity =
                        std::round(trade.quantity / config_.lot_size) * config_.lot_size;
                    trade.trade_value = trade.quantity * trade.price;
                }
            }

            // Skip small trades
            if (std::abs(trade.trade_value) < config_.min_trade_value) {
                continue;
            }
            if (std::abs(trade.weight_delta) < config_.min_trade_pct) {
                continue;
            }

            // Calculate costs
            trade.estimated_cost = calculate_transaction_cost(std::abs(trade.trade_value));

            // Tax impact for sells
            if (trade.is_sell() && holding && config_.tax_aware) {
                trade.tax_impact = calculate_tax_impact(*holding, -trade.quantity);
            }

            // Update result
            if (trade.is_buy()) {
                result.total_buy_value += trade.trade_value;
                result.num_buys++;
            } else {
                result.total_sell_value += std::abs(trade.trade_value);
                result.num_sells++;
            }

            if (holding) trade.instrument = holding->instrument;
            result.trades.push_back(trade);
        }

        result.total_turnover = result.total_buy_value + result.total_sell_value;
        result.total_transaction_cost = calculate_total_cost(result.trades);
        result.total_tax_impact = calculate_total_tax(result.trades);

        result.tracking_error_before = calculate_tracking_error(current, target_weights);
        result.tracking_error_after =
            calculate_post_tracking_error(result, current, target_weights);

        result.message = "Rebalance trades generated";

        return result;
    }

    /**
     * @brief Check if rebalancing is needed based on thresholds
     */
    bool needs_rebalancing(const Portfolio& current,
                           const std::map<std::string, double>& target_weights) {
        for (const auto& h : current.holdings) {
            auto it = target_weights.find(h.symbol);
            double target = it != target_weights.end() ? it->second : 0;

            double abs_diff = std::abs(h.weight - target);
            double rel_diff = target > 0 ? abs_diff / target : abs_diff;

            if (abs_diff > config_.absolute_threshold || rel_diff > config_.relative_threshold) {
                return true;
            }
        }

        // Check for new positions
        for (const auto& [sym, target] : target_weights) {
            if (target > config_.absolute_threshold) {
                if (current.get_weight(sym) < 0.001) {
                    return true;
                }
            }
        }

        return false;
    }

    /**
     * @brief Generate trades with minimum turnover
     */
    RebalanceResult optimize_turnover(const Portfolio& current,
                                      const std::map<std::string, double>& target_weights,
                                      double max_tracking_error = 0.02) {

        // Start with full rebalance
        auto result = rebalance_to_targets(current, target_weights);

        if (result.tracking_error_after > max_tracking_error) {
            return result; // Need full rebalance
        }

        // Try to reduce turnover by eliminating small trades
        std::vector<RebalanceTrade> optimized;
        for (const auto& trade : result.trades) {
            // Keep trade if significant
            if (std::abs(trade.weight_delta) > config_.absolute_threshold * 0.5) {
                optimized.push_back(trade);
            }
        }

        // Recalculate result with optimized trades
        RebalanceResult opt_result;
        opt_result.trades = optimized;

        for (const auto& t : optimized) {
            if (t.is_buy()) {
                opt_result.total_buy_value += t.trade_value;
                opt_result.num_buys++;
            } else {
                opt_result.total_sell_value += std::abs(t.trade_value);
                opt_result.num_sells++;
            }
        }

        opt_result.total_turnover = opt_result.total_buy_value + opt_result.total_sell_value;
        opt_result.total_transaction_cost = calculate_total_cost(optimized);
        opt_result.total_tax_impact = calculate_total_tax(optimized);
        opt_result.tracking_error_after =
            calculate_tracking_error_after_trades(current, target_weights, optimized);

        if (opt_result.tracking_error_after <= max_tracking_error) {
            opt_result.message = "Turnover-optimized rebalance";
            return opt_result;
        }

        return result; // Return full rebalance if optimization fails
    }

    /**
     * @brief Tax-loss harvesting opportunities
     */
    std::vector<RebalanceTrade> find_tax_loss_harvest(const Portfolio& current,
                                                      double min_loss = 1000) {

        std::vector<RebalanceTrade> harvests;

        for (const auto& h : current.holdings) {
            if (h.unrealized_pnl < -min_loss) {
                RebalanceTrade trade;
                trade.symbol = h.symbol;
                trade.instrument = h.instrument;
                trade.quantity = -h.quantity; // Sell all
                trade.price = h.price;
                trade.trade_value = -h.market_value;
                trade.tax_impact = h.unrealized_pnl * config_.short_term_tax_rate; // Tax savings

                harvests.push_back(trade);
            }
        }

        // Sort by tax benefit
        std::sort(harvests.begin(), harvests.end(),
                  [](const RebalanceTrade& a, const RebalanceTrade& b) {
                      return a.tax_impact < b.tax_impact; // More negative = more benefit
                  });

        return harvests;
    }

    const RebalanceConfig& config() const { return config_; }
    void set_config(const RebalanceConfig& config) { config_ = config; }

private:
    double calculate_transaction_cost(double trade_value) const {
        return config_.commission_per_trade + trade_value * config_.commission_rate +
               trade_value * config_.spread_cost + trade_value * config_.market_impact;
    }

    double calculate_tax_impact(const Holding& holding, double sell_qty) const {
        double pct_sold = sell_qty / holding.quantity;
        double gain = holding.unrealized_pnl * pct_sold;

        if (gain <= 0) return 0; // No tax on losses

        // Simplified: assume proportional short/long term
        double st_pct = holding.short_term_gain / (holding.unrealized_pnl + 0.01);
        double lt_pct = 1 - st_pct;

        return gain * (st_pct * config_.short_term_tax_rate + lt_pct * config_.long_term_tax_rate);
    }

    double calculate_total_cost(const std::vector<RebalanceTrade>& trades) const {
        double total = 0;
        for (const auto& t : trades) {
            total += calculate_transaction_cost(std::abs(t.trade_value));
        }
        return total;
    }

    double calculate_total_tax(const std::vector<RebalanceTrade>& trades) const {
        double total = 0;
        for (const auto& t : trades) {
            if (t.tax_impact > 0) total += t.tax_impact;
        }
        return total;
    }

    double calculate_tracking_error(const Portfolio& current,
                                    const std::map<std::string, double>& targets) const {
        double sum_sq = 0;

        for (const auto& h : current.holdings) {
            auto it = targets.find(h.symbol);
            double target = it != targets.end() ? it->second : 0;
            double diff = h.weight - target;
            sum_sq += diff * diff;
        }

        for (const auto& [sym, target] : targets) {
            if (!current.get_holding(sym)) {
                sum_sq += target * target;
            }
        }

        return std::sqrt(sum_sq);
    }

    double calculate_post_tracking_error(const RebalanceResult& result, const Portfolio& current,
                                         const std::map<std::string, double>& targets) const {
        // After full rebalance, tracking error should be near zero
        double residual = 0;
        for (const auto& t : result.trades) {
            if (config_.round_lots && t.price > 0) {
                // Rounding causes some residual error
                double target_qty = t.target_value / t.price;
                double actual_qty = std::round(target_qty / config_.lot_size) * config_.lot_size;
                double diff = (actual_qty - target_qty) * t.price / current.total_value;
                residual += diff * diff;
            }
        }
        return std::sqrt(residual);
    }

    double calculate_tracking_error_after_trades(const Portfolio& current,
                                                 const std::map<std::string, double>& targets,
                                                 const std::vector<RebalanceTrade>& trades) const {
        // Build post-trade weights
        std::map<std::string, double> post_weights;
        double new_total = current.total_value;

        for (const auto& h : current.holdings) {
            post_weights[h.symbol] = h.market_value;
        }

        for (const auto& t : trades) {
            post_weights[t.symbol] += t.trade_value;
            // Assume transaction costs reduce total
        }

        for (auto& [sym, val] : post_weights) {
            val /= new_total;
        }

        double sum_sq = 0;
        for (const auto& [sym, target] : targets) {
            double actual = post_weights.count(sym) ? post_weights[sym] : 0;
            double diff = actual - target;
            sum_sq += diff * diff;
        }

        return std::sqrt(sum_sq);
    }

private:
    RebalanceConfig config_;
};

//=============================================================================
// Cash Flow Handler
//=============================================================================

class CashFlowHandler {
public:
    struct CashFlow {
        double amount = 0;
        bool is_inflow = true;
        std::string source;
    };

    /**
     * @brief Handle cash inflow (deposit, dividend, etc.)
     */
    RebalanceResult handle_inflow(Portfolio& portfolio, double amount,
                                  const std::map<std::string, double>& target_weights,
                                  const RebalanceConfig& config = RebalanceConfig()) {

        portfolio.cash += amount;
        portfolio.recalculate();

        Rebalancer rebalancer(config);

        // Only buy, don't sell
        RebalanceResult result;
        double investable = amount * (1 - config.target_cash_pct);

        for (const auto& [symbol, target] : target_weights) {
            double current_weight = portfolio.get_weight(symbol);

            // Only buy underweight positions
            if (current_weight < target) {
                double buy_value = (target - current_weight) * portfolio.total_value;
                buy_value = std::min(buy_value, investable);

                if (buy_value < config.min_trade_value) continue;

                const Holding* h = portfolio.get_holding(symbol);
                double price = h ? h->price : 0;

                if (price > 0) {
                    RebalanceTrade trade;
                    trade.symbol = symbol;
                    trade.current_weight = current_weight;
                    trade.target_weight = target;
                    trade.trade_value = buy_value;
                    trade.quantity = buy_value / price;
                    trade.price = price;

                    if (h) trade.instrument = h->instrument;

                    result.trades.push_back(trade);
                    result.total_buy_value += buy_value;
                    result.num_buys++;

                    investable -= buy_value;
                    if (investable <= 0) break;
                }
            }
        }

        result.message = "Cash inflow invested";
        return result;
    }

    /**
     * @brief Handle cash outflow (withdrawal)
     */
    RebalanceResult handle_outflow(Portfolio& portfolio, double amount,
                                   const std::map<std::string, double>& target_weights,
                                   const RebalanceConfig& config = RebalanceConfig()) {

        RebalanceResult result;

        // First use available cash
        double from_cash = std::min(portfolio.cash, amount);
        double from_positions = amount - from_cash;

        if (from_positions <= 0) {
            portfolio.cash -= amount;
            portfolio.recalculate();
            result.message = "Withdrawal from cash";
            return result;
        }

        // Need to sell positions - sell overweight first
        std::vector<std::pair<std::string, double>> overweight;
        for (const auto& h : portfolio.holdings) {
            auto it = target_weights.find(h.symbol);
            double target = it != target_weights.end() ? it->second : 0;
            double excess = h.weight - target;
            if (excess > 0) {
                overweight.emplace_back(h.symbol, excess);
            }
        }

        std::sort(overweight.begin(), overweight.end(),
                  [](const auto& a, const auto& b) { return a.second > b.second; });

        double remaining = from_positions;
        for (const auto& [symbol, excess] : overweight) {
            if (remaining <= 0) break;

            const Holding* h = portfolio.get_holding(symbol);
            if (!h) continue;

            double sell_value = std::min(excess * portfolio.total_value, remaining);

            RebalanceTrade trade;
            trade.symbol = symbol;
            trade.instrument = h->instrument;
            trade.trade_value = -sell_value;
            trade.quantity = -sell_value / h->price;
            trade.price = h->price;

            result.trades.push_back(trade);
            result.total_sell_value += sell_value;
            result.num_sells++;

            remaining -= sell_value;
        }

        result.message = "Withdrawal processed";
        return result;
    }
};

} // namespace trading::portfolio

#endif // TRADING_PORTFOLIO_REBALANCER_HPP
