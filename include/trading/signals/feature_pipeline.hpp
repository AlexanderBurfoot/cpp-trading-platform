#pragma once
/**
 * @file feature_pipeline.hpp
 * @brief Live feature computation with dependency management
 * 
 * Manages the computation graph for features:
 * - Dependency-aware execution order
 * - Incremental updates when inputs change
 * - Parallel computation where possible
 * - Computation statistics and monitoring
 */

#ifndef TRADING_SIGNALS_FEATURE_PIPELINE_HPP
#define TRADING_SIGNALS_FEATURE_PIPELINE_HPP

#include "feature_hub.hpp"
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <functional>
#include <memory>
#include <queue>
#include <algorithm>

namespace trading::signals {

//=============================================================================
// Market Data Input
//=============================================================================

/// Market data snapshot for feature computation
struct MarketDataSnapshot {
    uint64_t instrument_id = 0;
    Timestamp timestamp;

    // Price data
    double bid = 0.0;
    double ask = 0.0;
    double last = 0.0;
    double open = 0.0;
    double high = 0.0;
    double low = 0.0;
    double close = 0.0;
    double vwap = 0.0;

    // Volume
    double volume = 0.0;
    double bid_size = 0.0;
    double ask_size = 0.0;

    // Derived
    double mid() const { return (bid + ask) / 2.0; }
    double spread() const { return ask - bid; }
    double spread_bps() const {
        double m = mid();
        return m > 0 ? (spread() / m) * 10000.0 : 0.0;
    }

    bool is_valid() const { return bid > 0 && ask > 0 && ask >= bid; }
};

//=============================================================================
// Feature Computation Context
//=============================================================================

/// Context passed to feature computations
struct ComputationContext {
    uint64_t instrument_id = 0;
    Timestamp timestamp;

    // Current market data
    const MarketDataSnapshot* market_data = nullptr;

    // Access to computed features
    const FeatureHub* feature_hub = nullptr;

    // Historical data (if needed)
    std::vector<MarketDataSnapshot> history;

    /// Get a computed feature
    double get_feature(const std::string& name, double default_val = 0.0) const {
        if (!feature_hub) return default_val;
        return feature_hub->get_scalar(name, instrument_id, default_val);
    }

    /// Get feature for different instrument
    double get_feature(const std::string& name, uint64_t inst_id, double default_val = 0.0) const {
        if (!feature_hub) return default_val;
        return feature_hub->get_scalar(name, inst_id, default_val);
    }
};

//=============================================================================
// Feature Computation Result
//=============================================================================

struct ComputationResult {
    FeatureValue value;
    double quality = 1.0;
    bool success = true;
    std::string error_message;
    Duration computation_time{0};
};

//=============================================================================
// Feature Calculator Interface
//=============================================================================

/// Base class for feature calculations
class FeatureCalculator {
public:
    virtual ~FeatureCalculator() = default;

    /// Compute the feature
    virtual ComputationResult compute(const ComputationContext& ctx) = 0;

    /// Get feature name
    virtual const std::string& name() const = 0;

    /// Get dependencies (other features required)
    virtual std::vector<std::string> dependencies() const { return {}; }

    /// Get feature type
    virtual FeatureType type() const { return FeatureType::SCALAR; }

    /// Get feature category
    virtual FeatureCategory category() const { return FeatureCategory::CUSTOM; }

    /// Check if calculator requires historical data
    virtual bool requires_history() const { return false; }

    /// Get required history length
    virtual size_t history_length() const { return 0; }
};

using FeatureCalculatorPtr = std::shared_ptr<FeatureCalculator>;

//=============================================================================
// Built-in Feature Calculators
//=============================================================================

/// Mid price feature
class MidPriceCalculator : public FeatureCalculator {
public:
    ComputationResult compute(const ComputationContext& ctx) override {
        ComputationResult result;
        if (ctx.market_data && ctx.market_data->is_valid()) {
            result.value = ctx.market_data->mid();
            result.success = true;
        } else {
            result.success = false;
            result.error_message = "Invalid market data";
        }
        return result;
    }

    const std::string& name() const override {
        static std::string n = "mid_price";
        return n;
    }

    FeatureCategory category() const override { return FeatureCategory::PRICE; }
};

/// Spread feature (basis points)
class SpreadCalculator : public FeatureCalculator {
public:
    ComputationResult compute(const ComputationContext& ctx) override {
        ComputationResult result;
        if (ctx.market_data && ctx.market_data->is_valid()) {
            result.value = ctx.market_data->spread_bps();
            result.success = true;
        } else {
            result.success = false;
        }
        return result;
    }

    const std::string& name() const override {
        static std::string n = "spread_bps";
        return n;
    }

    FeatureCategory category() const override { return FeatureCategory::MICROSTRUCTURE; }
};

/// Return calculator (requires history)
class ReturnCalculator : public FeatureCalculator {
public:
    explicit ReturnCalculator(size_t periods = 1) : periods_(periods) {
        name_ = "return_" + std::to_string(periods);
    }

    ComputationResult compute(const ComputationContext& ctx) override {
        ComputationResult result;

        if (ctx.history.size() > periods_) {
            double current = ctx.market_data ? ctx.market_data->mid() : ctx.history.back().mid();
            double past = ctx.history[ctx.history.size() - 1 - periods_].mid();

            if (past > 0) {
                result.value = (current - past) / past;
                result.success = true;
            }
        } else {
            result.success = false;
            result.error_message = "Insufficient history";
            result.quality = 0.0;
        }

        return result;
    }

    const std::string& name() const override { return name_; }
    bool requires_history() const override { return true; }
    size_t history_length() const override { return periods_ + 1; }
    FeatureCategory category() const override { return FeatureCategory::PRICE; }

private:
    size_t periods_;
    std::string name_;
};

/// Volatility calculator (realized volatility)
class VolatilityCalculator : public FeatureCalculator {
public:
    explicit VolatilityCalculator(size_t window = 20) : window_(window) {
        name_ = "volatility_" + std::to_string(window);
    }

    ComputationResult compute(const ComputationContext& ctx) override {
        ComputationResult result;

        if (ctx.history.size() >= window_) {
            std::vector<double> returns;
            returns.reserve(window_ - 1);

            for (size_t i = ctx.history.size() - window_ + 1; i < ctx.history.size(); i++) {
                double prev = ctx.history[i - 1].mid();
                double curr = ctx.history[i].mid();
                if (prev > 0) {
                    returns.push_back(std::log(curr / prev));
                }
            }

            if (returns.size() >= 2) {
                double mean = 0;
                for (double r : returns)
                    mean += r;
                mean /= returns.size();

                double var = 0;
                for (double r : returns)
                    var += (r - mean) * (r - mean);
                var /= (returns.size() - 1);

                // Annualized (assuming daily data, 252 trading days)
                result.value = std::sqrt(var * 252);
                result.success = true;
            }
        } else {
            result.success = false;
            result.quality = static_cast<double>(ctx.history.size()) / window_;
        }

        return result;
    }

    const std::string& name() const override { return name_; }
    bool requires_history() const override { return true; }
    size_t history_length() const override { return window_; }
    FeatureCategory category() const override { return FeatureCategory::VOLATILITY; }

private:
    size_t window_;
    std::string name_;
};

/// Momentum calculator (price momentum)
class MomentumCalculator : public FeatureCalculator {
public:
    explicit MomentumCalculator(size_t periods = 10) : periods_(periods) {
        name_ = "momentum_" + std::to_string(periods);
    }

    ComputationResult compute(const ComputationContext& ctx) override {
        ComputationResult result;

        if (ctx.history.size() >= periods_) {
            double current = ctx.market_data ? ctx.market_data->mid() : ctx.history.back().mid();
            double past = ctx.history[ctx.history.size() - periods_].mid();

            result.value = current - past;
            result.success = true;
        } else {
            result.success = false;
        }

        return result;
    }

    const std::string& name() const override { return name_; }
    bool requires_history() const override { return true; }
    size_t history_length() const override { return periods_; }
    FeatureCategory category() const override { return FeatureCategory::TECHNICAL; }

private:
    size_t periods_;
    std::string name_;
};

/// Order imbalance calculator
class OrderImbalanceCalculator : public FeatureCalculator {
public:
    ComputationResult compute(const ComputationContext& ctx) override {
        ComputationResult result;

        if (ctx.market_data) {
            double bid_sz = ctx.market_data->bid_size;
            double ask_sz = ctx.market_data->ask_size;
            double total = bid_sz + ask_sz;

            if (total > 0) {
                result.value = (bid_sz - ask_sz) / total; // -1 to 1
                result.success = true;
            }
        }

        return result;
    }

    const std::string& name() const override {
        static std::string n = "order_imbalance";
        return n;
    }

    FeatureCategory category() const override { return FeatureCategory::MICROSTRUCTURE; }
};

/// RSI calculator
class RSICalculator : public FeatureCalculator {
public:
    explicit RSICalculator(size_t period = 14) : period_(period) {
        name_ = "rsi_" + std::to_string(period);
    }

    ComputationResult compute(const ComputationContext& ctx) override {
        ComputationResult result;

        if (ctx.history.size() >= period_ + 1) {
            double gains = 0, losses = 0;

            for (size_t i = ctx.history.size() - period_; i < ctx.history.size(); i++) {
                double change = ctx.history[i].mid() - ctx.history[i - 1].mid();
                if (change > 0)
                    gains += change;
                else
                    losses -= change;
            }

            double avg_gain = gains / period_;
            double avg_loss = losses / period_;

            if (avg_loss > 0) {
                double rs = avg_gain / avg_loss;
                result.value = 100.0 - (100.0 / (1.0 + rs));
            } else {
                result.value = 100.0;
            }
            result.success = true;
        }

        return result;
    }

    const std::string& name() const override { return name_; }
    bool requires_history() const override { return true; }
    size_t history_length() const override { return period_ + 1; }
    FeatureCategory category() const override { return FeatureCategory::TECHNICAL; }

private:
    size_t period_;
    std::string name_;
};

//=============================================================================
// Feature Pipeline
//=============================================================================

class FeaturePipeline {
public:
    explicit FeaturePipeline(FeatureHub& hub) : hub_(hub) {}

    /// Register a calculator
    void register_calculator(FeatureCalculatorPtr calculator) {
        const std::string& name = calculator->name();
        calculators_[name] = calculator;

        // Register definition in hub
        FeatureDefinition def;
        def.name = name;
        def.type = calculator->type();
        def.category = calculator->category();
        def.dependencies = calculator->dependencies();
        hub_.register_feature(def);

        // Invalidate execution order
        execution_order_.clear();
    }

    /// Register standard calculators
    void register_standard_calculators() {
        register_calculator(std::make_shared<MidPriceCalculator>());
        register_calculator(std::make_shared<SpreadCalculator>());
        register_calculator(std::make_shared<OrderImbalanceCalculator>());
        register_calculator(std::make_shared<ReturnCalculator>(1));
        register_calculator(std::make_shared<ReturnCalculator>(5));
        register_calculator(std::make_shared<ReturnCalculator>(20));
        register_calculator(std::make_shared<MomentumCalculator>(10));
        register_calculator(std::make_shared<VolatilityCalculator>(20));
        register_calculator(std::make_shared<RSICalculator>(14));
    }

    /// Compute all features for an instrument
    void compute(uint64_t instrument_id, const MarketDataSnapshot& data,
                 const std::vector<MarketDataSnapshot>& history = {}) {
        // Build execution order if needed
        if (execution_order_.empty()) {
            build_execution_order();
        }

        // Build context
        ComputationContext ctx;
        ctx.instrument_id = instrument_id;
        ctx.timestamp = now();
        ctx.market_data = &data;
        ctx.feature_hub = &hub_;
        ctx.history = history;

        // Execute in dependency order
        for (const auto& name : execution_order_) {
            auto it = calculators_.find(name);
            if (it == calculators_.end()) continue;

            auto& calc = it->second;

            // Skip if needs more history than available
            if (calc->requires_history() && history.size() < calc->history_length()) {
                continue;
            }

            auto start = now();
            auto result = calc->compute(ctx);
            auto end = now();

            if (result.success) {
                Feature f;
                f.name = name;
                f.value = result.value;
                f.type = calc->type();
                f.computed_at = end;
                f.data_as_of = data.timestamp;
                f.computation_time = end - start;
                f.quality = result.quality;
                f.is_valid = true;

                hub_.put({name, instrument_id, 1}, std::move(f));
                stats_.successful_computations++;
            } else {
                stats_.failed_computations++;
            }
        }

        stats_.total_updates++;
    }

    /// Compute specific features only
    void compute_features(uint64_t instrument_id, const std::vector<std::string>& feature_names,
                          const MarketDataSnapshot& data,
                          const std::vector<MarketDataSnapshot>& history = {}) {
        ComputationContext ctx;
        ctx.instrument_id = instrument_id;
        ctx.timestamp = now();
        ctx.market_data = &data;
        ctx.feature_hub = &hub_;
        ctx.history = history;

        for (const auto& name : feature_names) {
            auto it = calculators_.find(name);
            if (it == calculators_.end()) continue;

            auto result = it->second->compute(ctx);

            if (result.success) {
                Feature f;
                f.name = name;
                f.value = result.value;
                f.computed_at = now();
                f.quality = result.quality;
                f.is_valid = true;

                hub_.put({name, instrument_id, 1}, std::move(f));
            }
        }
    }

    /// Get list of all calculators
    std::vector<std::string> list_calculators() const {
        std::vector<std::string> result;
        result.reserve(calculators_.size());
        for (const auto& [name, _] : calculators_) {
            result.push_back(name);
        }
        return result;
    }

    /// Get required history length
    size_t max_history_required() const {
        size_t max_len = 0;
        for (const auto& [_, calc] : calculators_) {
            max_len = std::max(max_len, calc->history_length());
        }
        return max_len;
    }

    struct Stats {
        std::atomic<uint64_t> total_updates{0};
        std::atomic<uint64_t> successful_computations{0};
        std::atomic<uint64_t> failed_computations{0};
    };

    const Stats& stats() const { return stats_; }

private:
    void build_execution_order() {
        execution_order_.clear();
        std::unordered_set<std::string> visited;
        std::unordered_set<std::string> in_progress;

        for (const auto& [name, _] : calculators_) {
            if (visited.find(name) == visited.end()) {
                topological_sort(name, visited, in_progress);
            }
        }
    }

    void topological_sort(const std::string& name, std::unordered_set<std::string>& visited,
                          std::unordered_set<std::string>& in_progress) {
        if (in_progress.find(name) != in_progress.end()) {
            // Circular dependency - skip
            return;
        }
        if (visited.find(name) != visited.end()) {
            return;
        }

        in_progress.insert(name);

        auto it = calculators_.find(name);
        if (it != calculators_.end()) {
            for (const auto& dep : it->second->dependencies()) {
                topological_sort(dep, visited, in_progress);
            }
        }

        in_progress.erase(name);
        visited.insert(name);
        execution_order_.push_back(name);
    }

    FeatureHub& hub_;
    std::unordered_map<std::string, FeatureCalculatorPtr> calculators_;
    std::vector<std::string> execution_order_;
    Stats stats_;
};

} // namespace trading::signals

#endif // TRADING_SIGNALS_FEATURE_PIPELINE_HPP
