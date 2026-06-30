#pragma once
#ifndef TRADING_SHADOW_LIVE_COMPARISON_HPP
#define TRADING_SHADOW_LIVE_COMPARISON_HPP

#include <string>
#include <unordered_map>
#include <vector>
#include <chrono>
#include <mutex>
#include <functional>
#include <optional>
#include <deque>
#include <cmath>
#include <algorithm>
#include <atomic>

namespace trading::shadow {

enum class ExecutionMode : uint8_t { SHADOW_ONLY, LIVE_ONLY, PARALLEL, SHADOW_LEAD };
inline std::string mode_name(ExecutionMode mode) {
    switch (mode) {
    case ExecutionMode::SHADOW_ONLY:
        return "SHADOW_ONLY";
    case ExecutionMode::LIVE_ONLY:
        return "LIVE_ONLY";
    case ExecutionMode::PARALLEL:
        return "PARALLEL";
    case ExecutionMode::SHADOW_LEAD:
        return "SHADOW_LEAD";
    default:
        return "UNKNOWN";
    }
}

struct TradeDecision {
    uint64_t decision_id = 0;
    std::string strategy_id, instrument_id;
    enum class Action { BUY, SELL, HOLD, CLOSE } action = Action::HOLD;
    double quantity = 0.0, target_price = 0.0, signal_strength = 0.0;
    std::string reason;
    std::chrono::steady_clock::time_point timestamp;
    bool operator==(const TradeDecision& other) const {
        return action == other.action && std::abs(quantity - other.quantity) < 1e-6 &&
               instrument_id == other.instrument_id;
    }
    bool operator!=(const TradeDecision& other) const { return !(*this == other); }
};
inline std::string action_name(TradeDecision::Action action) {
    switch (action) {
    case TradeDecision::Action::BUY:
        return "BUY";
    case TradeDecision::Action::SELL:
        return "SELL";
    case TradeDecision::Action::HOLD:
        return "HOLD";
    case TradeDecision::Action::CLOSE:
        return "CLOSE";
    default:
        return "UNKNOWN";
    }
}

struct ExecutionRecord {
    uint64_t execution_id = 0, decision_id = 0;
    bool is_shadow = true;
    double executed_quantity = 0.0, executed_price = 0.0, slippage = 0.0, commission = 0.0;
    std::chrono::steady_clock::time_point executed_at;
    std::chrono::nanoseconds latency{0};
    double realized_pnl = 0.0, unrealized_pnl = 0.0;
    bool success = false;
    std::string failure_reason;
};

struct ComparisonRecord {
    uint64_t comparison_id = 0;
    std::string strategy_id, instrument_id;
    TradeDecision shadow_decision, live_decision;
    ExecutionRecord shadow_execution, live_execution;
    bool decisions_match = false, both_executed = false;
    std::chrono::steady_clock::time_point timestamp;
    double quantity_divergence() const {
        if (shadow_decision.quantity == 0) return 0.0;
        return std::abs(live_decision.quantity - shadow_decision.quantity) /
               shadow_decision.quantity;
    }
    double pnl_divergence() const {
        return live_execution.realized_pnl - shadow_execution.realized_pnl;
    }
    double slippage_divergence() const {
        return live_execution.slippage - shadow_execution.slippage;
    }
};

struct ComparisonStats {
    std::string strategy_id;
    uint64_t total_comparisons = 0, decisions_matched = 0, action_divergences = 0,
             quantity_divergences = 0;
    uint64_t shadow_executions = 0, live_executions = 0, both_executed = 0;
    double shadow_total_pnl = 0.0, live_total_pnl = 0.0, shadow_gross_profit = 0.0,
           live_gross_profit = 0.0, shadow_gross_loss = 0.0, live_gross_loss = 0.0;
    double shadow_total_slippage = 0.0, live_total_slippage = 0.0;
    double decision_match_rate() const {
        return total_comparisons > 0 ? static_cast<double>(decisions_matched) / total_comparisons
                                     : 0.0;
    }
    double pnl_difference() const { return live_total_pnl - shadow_total_pnl; }
    double shadow_profit_factor() const {
        return shadow_gross_loss > 0 ? shadow_gross_profit / shadow_gross_loss : 0.0;
    }
    double live_profit_factor() const {
        return live_gross_loss > 0 ? live_gross_profit / live_gross_loss : 0.0;
    }
    double slippage_difference() const { return live_total_slippage - shadow_total_slippage; }
};

class LiveComparisonHarness {
public:
    using DecisionCallback = std::function<TradeDecision(const std::string& instrument)>;
    using ExecutionCallback = std::function<ExecutionRecord(const TradeDecision&)>;
    using DivergenceCallback = std::function<void(const ComparisonRecord&)>;
    void set_mode(ExecutionMode mode) { mode_ = mode; }
    ExecutionMode mode() const { return mode_; }
    void set_quantity_tolerance(double t) { quantity_tolerance_ = t; }
    void set_price_tolerance(double t) { price_tolerance_ = t; }
    void set_shadow_decision_source(DecisionCallback cb) {
        shadow_decision_source_ = std::move(cb);
    }
    void set_live_decision_source(DecisionCallback cb) { live_decision_source_ = std::move(cb); }
    void set_shadow_executor(ExecutionCallback cb) { shadow_executor_ = std::move(cb); }
    void set_live_executor(ExecutionCallback cb) { live_executor_ = std::move(cb); }
    void on_divergence(DivergenceCallback cb) { divergence_callbacks_.push_back(std::move(cb)); }
    ComparisonRecord compare(const std::string& strategy_id, const std::string& instrument_id) {
        std::lock_guard<std::mutex> lock(mutex_);
        ComparisonRecord record;
        record.comparison_id = ++next_comparison_id_;
        record.strategy_id = strategy_id;
        record.instrument_id = instrument_id;
        record.timestamp = std::chrono::steady_clock::now();
        if (shadow_decision_source_) {
            record.shadow_decision = shadow_decision_source_(instrument_id);
            record.shadow_decision.strategy_id = strategy_id;
            record.shadow_decision.decision_id = next_decision_id_++;
        }
        if (live_decision_source_ &&
            (mode_ == ExecutionMode::LIVE_ONLY || mode_ == ExecutionMode::PARALLEL)) {
            record.live_decision = live_decision_source_(instrument_id);
            record.live_decision.strategy_id = strategy_id;
            record.live_decision.decision_id = next_decision_id_++;
        } else if (mode_ == ExecutionMode::SHADOW_LEAD)
            record.live_decision = record.shadow_decision;
        record.decisions_match = compare_decisions(record.shadow_decision, record.live_decision);
        if (mode_ == ExecutionMode::SHADOW_ONLY || mode_ == ExecutionMode::PARALLEL ||
            mode_ == ExecutionMode::SHADOW_LEAD) {
            if (shadow_executor_ && record.shadow_decision.action != TradeDecision::Action::HOLD) {
                record.shadow_execution = shadow_executor_(record.shadow_decision);
                record.shadow_execution.is_shadow = true;
            }
        }
        if (mode_ == ExecutionMode::LIVE_ONLY || mode_ == ExecutionMode::PARALLEL ||
            mode_ == ExecutionMode::SHADOW_LEAD) {
            if (live_executor_ && record.live_decision.action != TradeDecision::Action::HOLD) {
                record.live_execution = live_executor_(record.live_decision);
                record.live_execution.is_shadow = false;
            }
        }
        record.both_executed = record.shadow_execution.success && record.live_execution.success;
        update_stats(record);
        comparison_history_.push_back(record);
        while (comparison_history_.size() > max_history_)
            comparison_history_.pop_front();
        if (!record.decisions_match)
            for (const auto& cb : divergence_callbacks_)
                cb(record);
        return record;
    }
    void record_comparison(const TradeDecision& shadow_decision, const TradeDecision& live_decision,
                           const ExecutionRecord& shadow_exec, const ExecutionRecord& live_exec) {
        std::lock_guard<std::mutex> lock(mutex_);
        ComparisonRecord record;
        record.comparison_id = ++next_comparison_id_;
        record.strategy_id = shadow_decision.strategy_id;
        record.instrument_id = shadow_decision.instrument_id;
        record.timestamp = std::chrono::steady_clock::now();
        record.shadow_decision = shadow_decision;
        record.live_decision = live_decision;
        record.shadow_execution = shadow_exec;
        record.live_execution = live_exec;
        record.decisions_match = compare_decisions(shadow_decision, live_decision);
        record.both_executed = shadow_exec.success && live_exec.success;
        update_stats(record);
        comparison_history_.push_back(record);
    }
    std::optional<ComparisonStats> get_stats(const std::string& strategy_id) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = strategy_stats_.find(strategy_id);
        if (it != strategy_stats_.end()) {
            auto stats = it->second;
            stats.strategy_id = strategy_id;
            return stats;
        }
        return std::nullopt;
    }
    std::vector<ComparisonStats> get_all_stats() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<ComparisonStats> result;
        for (const auto& [id, stats] : strategy_stats_) {
            ComparisonStats s = stats;
            s.strategy_id = id;
            result.push_back(s);
        }
        return result;
    }
    std::vector<ComparisonRecord> get_recent_comparisons(size_t count = 100) const {
        std::lock_guard<std::mutex> lock(mutex_);
        size_t n = std::min(count, comparison_history_.size());
        return std::vector<ComparisonRecord>(comparison_history_.end() - n,
                                             comparison_history_.end());
    }
    std::vector<ComparisonRecord> get_divergent_comparisons(size_t count = 100) const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<ComparisonRecord> result;
        for (auto it = comparison_history_.rbegin();
             it != comparison_history_.rend() && result.size() < count; ++it)
            if (!it->decisions_match) result.push_back(*it);
        return result;
    }
    struct ValidationResult {
        bool passed = false;
        std::string reason;
        double decision_match_rate = 0.0, min_match_rate = 0.0, pnl_difference_pct = 0.0,
               max_pnl_diff_pct = 0.0;
        uint64_t sample_size = 0, min_sample_size = 0;
    };
    ValidationResult validate_for_live(const std::string& strategy_id, double min_match_rate = 0.9,
                                       double max_pnl_diff_pct = 5.0,
                                       uint64_t min_samples = 100) const {
        std::lock_guard<std::mutex> lock(mutex_);
        ValidationResult result;
        result.min_match_rate = min_match_rate;
        result.max_pnl_diff_pct = max_pnl_diff_pct;
        result.min_sample_size = min_samples;
        auto it = strategy_stats_.find(strategy_id);
        if (it == strategy_stats_.end()) {
            result.reason = "No comparison data for strategy";
            return result;
        }
        const auto& stats = it->second;
        result.sample_size = stats.total_comparisons;
        result.decision_match_rate = stats.decision_match_rate();
        if (stats.total_comparisons < min_samples) {
            result.reason = "Insufficient sample size";
            return result;
        }
        if (result.decision_match_rate < min_match_rate) {
            result.reason = "Decision match rate too low";
            return result;
        }
        if (stats.shadow_total_pnl != 0) {
            result.pnl_difference_pct =
                std::abs(stats.pnl_difference() / stats.shadow_total_pnl) * 100.0;
            if (result.pnl_difference_pct > max_pnl_diff_pct) {
                result.reason = "P&L difference too high";
                return result;
            }
        }
        result.passed = true;
        result.reason = "All validation criteria met";
        return result;
    }
    void reset() {
        std::lock_guard<std::mutex> lock(mutex_);
        comparison_history_.clear();
        strategy_stats_.clear();
        next_comparison_id_ = 0;
        next_decision_id_ = 0;
    }
    void reset_strategy(const std::string& strategy_id) {
        std::lock_guard<std::mutex> lock(mutex_);
        strategy_stats_.erase(strategy_id);
    }
    void set_max_history(size_t max) { max_history_ = max; }

private:
    bool compare_decisions(const TradeDecision& shadow, const TradeDecision& live) const {
        if (shadow.action != live.action) return false;
        if (shadow.action != TradeDecision::Action::HOLD) {
            if (shadow.quantity == 0) return live.quantity == 0;
            double qty_diff = std::abs(live.quantity - shadow.quantity) / shadow.quantity;
            if (qty_diff > quantity_tolerance_) return false;
        }
        return true;
    }
    void update_stats(const ComparisonRecord& record) {
        auto& stats = strategy_stats_[record.strategy_id];
        stats.total_comparisons++;
        if (record.decisions_match)
            stats.decisions_matched++;
        else {
            if (record.shadow_decision.action != record.live_decision.action)
                stats.action_divergences++;
            else
                stats.quantity_divergences++;
        }
        if (record.shadow_execution.success) {
            stats.shadow_executions++;
            stats.shadow_total_pnl += record.shadow_execution.realized_pnl;
            stats.shadow_total_slippage += record.shadow_execution.slippage;
            if (record.shadow_execution.realized_pnl > 0)
                stats.shadow_gross_profit += record.shadow_execution.realized_pnl;
            else
                stats.shadow_gross_loss += std::abs(record.shadow_execution.realized_pnl);
        }
        if (record.live_execution.success) {
            stats.live_executions++;
            stats.live_total_pnl += record.live_execution.realized_pnl;
            stats.live_total_slippage += record.live_execution.slippage;
            if (record.live_execution.realized_pnl > 0)
                stats.live_gross_profit += record.live_execution.realized_pnl;
            else
                stats.live_gross_loss += std::abs(record.live_execution.realized_pnl);
        }
        if (record.both_executed) stats.both_executed++;
    }
    mutable std::mutex mutex_;
    ExecutionMode mode_ = ExecutionMode::PARALLEL;
    double quantity_tolerance_ = 0.01, price_tolerance_ = 0.001;
    DecisionCallback shadow_decision_source_, live_decision_source_;
    ExecutionCallback shadow_executor_, live_executor_;
    std::vector<DivergenceCallback> divergence_callbacks_;
    std::deque<ComparisonRecord> comparison_history_;
    std::unordered_map<std::string, ComparisonStats> strategy_stats_;
    std::atomic<uint64_t> next_comparison_id_{0}, next_decision_id_{0};
    size_t max_history_ = 10000;
};

} // namespace trading::shadow
#endif
