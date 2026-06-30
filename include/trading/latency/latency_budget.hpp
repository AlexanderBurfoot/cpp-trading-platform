#pragma once
/**
 * @file latency_budget.hpp
 * @brief Latency budgeting and SLA tracking
 * 
 * Provides latency budget management:
 * - Define latency budgets per component
 * - Track budget utilization
 * - SLA violation detection
 * - Budget allocation optimization
 */

#ifndef TRADING_LATENCY_LATENCY_BUDGET_HPP
#define TRADING_LATENCY_LATENCY_BUDGET_HPP

#include "hdr_histogram.hpp"
#include <string>
#include <unordered_map>
#include <vector>
#include <chrono>
#include <mutex>
#include <atomic>
#include <functional>
#include <optional>

namespace trading::latency {

//=============================================================================
// Latency Budget Definition
//=============================================================================

struct LatencyBudget {
    std::string name;
    std::string description;

    // Budget limits (nanoseconds)
    int64_t target_ns = 0;   // Target latency (e.g., p50)
    int64_t warning_ns = 0;  // Warning threshold (e.g., p95)
    int64_t critical_ns = 0; // Critical threshold (e.g., p99)
    int64_t max_ns = 0;      // Hard maximum

    // SLA targets
    double target_percentile = 50.0; // What percentile should meet target
    double warning_percentile = 95.0;
    double critical_percentile = 99.0;

    // Acceptable violation rate
    double max_violation_rate = 0.01; // 1% violations acceptable

    // Builder pattern
    LatencyBudget& with_target(int64_t target_us) {
        target_ns = target_us * 1000;
        return *this;
    }

    LatencyBudget& with_warning(int64_t warning_us) {
        warning_ns = warning_us * 1000;
        return *this;
    }

    LatencyBudget& with_critical(int64_t critical_us) {
        critical_ns = critical_us * 1000;
        return *this;
    }

    LatencyBudget& with_max(int64_t max_us) {
        max_ns = max_us * 1000;
        return *this;
    }

    static LatencyBudget create(const std::string& name) {
        LatencyBudget budget;
        budget.name = name;
        return budget;
    }

    // Common presets
    static LatencyBudget ultra_low_latency(const std::string& name) {
        return create(name)
            .with_target(10)    // 10us target
            .with_warning(50)   // 50us warning
            .with_critical(100) // 100us critical
            .with_max(500);     // 500us max
    }

    static LatencyBudget low_latency(const std::string& name) {
        return create(name)
            .with_target(100)    // 100us target
            .with_warning(500)   // 500us warning
            .with_critical(1000) // 1ms critical
            .with_max(5000);     // 5ms max
    }

    static LatencyBudget standard(const std::string& name) {
        return create(name)
            .with_target(1000)    // 1ms target
            .with_warning(5000)   // 5ms warning
            .with_critical(10000) // 10ms critical
            .with_max(50000);     // 50ms max
    }
};

//=============================================================================
// Budget Status
//=============================================================================

enum class BudgetStatus : uint8_t {
    OK = 0,
    WARNING = 1,
    CRITICAL = 2,
    VIOLATED = 3,
};

inline std::string status_name(BudgetStatus s) {
    switch (s) {
    case BudgetStatus::OK:
        return "OK";
    case BudgetStatus::WARNING:
        return "WARNING";
    case BudgetStatus::CRITICAL:
        return "CRITICAL";
    case BudgetStatus::VIOLATED:
        return "VIOLATED";
    default:
        return "UNKNOWN";
    }
}

//=============================================================================
// Budget Tracking Result
//=============================================================================

struct BudgetTrackingResult {
    std::string budget_name;
    BudgetStatus status = BudgetStatus::OK;

    // Current metrics
    int64_t current_p50_ns = 0;
    int64_t current_p95_ns = 0;
    int64_t current_p99_ns = 0;
    int64_t current_max_ns = 0;

    // Budget utilization (percentage of budget used)
    double target_utilization = 0.0;   // p50 / target
    double warning_utilization = 0.0;  // p95 / warning
    double critical_utilization = 0.0; // p99 / critical

    // Violations
    uint64_t total_requests = 0;
    uint64_t target_violations = 0;
    uint64_t warning_violations = 0;
    uint64_t critical_violations = 0;
    uint64_t max_violations = 0;

    double violation_rate() const {
        return total_requests > 0 ? static_cast<double>(max_violations) / total_requests : 0.0;
    }

    bool is_healthy() const {
        return status == BudgetStatus::OK || status == BudgetStatus::WARNING;
    }
};

//=============================================================================
// Budget Tracker
//=============================================================================

class BudgetTracker {
public:
    using ViolationCallback = std::function<void(const std::string&, BudgetStatus, int64_t)>;

    BudgetTracker() = default;

    //=========================================================================
    // Budget Management
    //=========================================================================

    /// Define a budget
    void define_budget(const LatencyBudget& budget) {
        std::lock_guard<std::mutex> lock(mutex_);
        budgets_[budget.name] = budget;

        // Initialize tracking state
        auto& state = tracking_state_[budget.name];
        state.histogram = LatencyHistogram();
    }

    /// Get budget definition
    std::optional<LatencyBudget> get_budget(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = budgets_.find(name);
        if (it != budgets_.end()) return it->second;
        return std::nullopt;
    }

    /// List all budgets
    std::vector<std::string> list_budgets() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::string> result;
        for (const auto& [name, _] : budgets_) {
            result.push_back(name);
        }
        return result;
    }

    //=========================================================================
    // Recording
    //=========================================================================

    /// Record a latency measurement
    BudgetStatus record(const std::string& budget_name, int64_t latency_ns) {
        std::lock_guard<std::mutex> lock(mutex_);

        auto budget_it = budgets_.find(budget_name);
        if (budget_it == budgets_.end()) {
            return BudgetStatus::OK;
        }

        const auto& budget = budget_it->second;
        auto& state = tracking_state_[budget_name];

        // Record in histogram
        state.histogram.record_ns(latency_ns);
        state.total_requests++;

        // Check violations
        BudgetStatus status = BudgetStatus::OK;

        if (latency_ns > budget.max_ns && budget.max_ns > 0) {
            state.max_violations++;
            status = BudgetStatus::VIOLATED;
        } else if (latency_ns > budget.critical_ns && budget.critical_ns > 0) {
            state.critical_violations++;
            status = BudgetStatus::CRITICAL;
        } else if (latency_ns > budget.warning_ns && budget.warning_ns > 0) {
            state.warning_violations++;
            status = BudgetStatus::WARNING;
        } else if (latency_ns > budget.target_ns && budget.target_ns > 0) {
            state.target_violations++;
        }

        // Notify if violated
        if (status >= BudgetStatus::WARNING) {
            for (const auto& cb : violation_callbacks_) {
                cb(budget_name, status, latency_ns);
            }
        }

        return status;
    }

    /// Record in microseconds
    BudgetStatus record_us(const std::string& budget_name, int64_t latency_us) {
        return record(budget_name, latency_us * 1000);
    }

    /// Record in milliseconds
    BudgetStatus record_ms(const std::string& budget_name, double latency_ms) {
        return record(budget_name, static_cast<int64_t>(latency_ms * 1e6));
    }

    //=========================================================================
    // Queries
    //=========================================================================

    /// Get tracking result for a budget
    BudgetTrackingResult get_result(const std::string& budget_name) const {
        std::lock_guard<std::mutex> lock(mutex_);

        BudgetTrackingResult result;
        result.budget_name = budget_name;

        auto budget_it = budgets_.find(budget_name);
        auto state_it = tracking_state_.find(budget_name);

        if (budget_it == budgets_.end() || state_it == tracking_state_.end()) {
            return result;
        }

        const auto& budget = budget_it->second;
        const auto& state = state_it->second;

        // Current metrics
        result.current_p50_ns = state.histogram.p50_ns();
        result.current_p95_ns = state.histogram.p95_ns();
        result.current_p99_ns = state.histogram.p99_ns();
        result.current_max_ns = state.histogram.max_ns();

        // Utilization
        if (budget.target_ns > 0) {
            result.target_utilization = 100.0 * result.current_p50_ns / budget.target_ns;
        }
        if (budget.warning_ns > 0) {
            result.warning_utilization = 100.0 * result.current_p95_ns / budget.warning_ns;
        }
        if (budget.critical_ns > 0) {
            result.critical_utilization = 100.0 * result.current_p99_ns / budget.critical_ns;
        }

        // Violations
        result.total_requests = state.total_requests;
        result.target_violations = state.target_violations;
        result.warning_violations = state.warning_violations;
        result.critical_violations = state.critical_violations;
        result.max_violations = state.max_violations;

        // Determine status
        if (result.max_violations > 0) {
            double violation_rate = result.violation_rate();
            if (violation_rate > budget.max_violation_rate) {
                result.status = BudgetStatus::VIOLATED;
            } else {
                result.status = BudgetStatus::CRITICAL;
            }
        } else if (result.critical_utilization > 100.0) {
            result.status = BudgetStatus::CRITICAL;
        } else if (result.warning_utilization > 100.0) {
            result.status = BudgetStatus::WARNING;
        } else {
            result.status = BudgetStatus::OK;
        }

        return result;
    }

    /// Get all results
    std::vector<BudgetTrackingResult> get_all_results() const {
        std::vector<BudgetTrackingResult> results;

        for (const auto& name : list_budgets()) {
            results.push_back(get_result(name));
        }

        return results;
    }

    /// Check if all budgets are healthy
    bool all_healthy() const {
        for (const auto& result : get_all_results()) {
            if (!result.is_healthy()) return false;
        }
        return true;
    }

    /// Get unhealthy budgets
    std::vector<std::string> get_unhealthy_budgets() const {
        std::vector<std::string> result;

        for (const auto& r : get_all_results()) {
            if (!r.is_healthy()) {
                result.push_back(r.budget_name);
            }
        }

        return result;
    }

    //=========================================================================
    // Callbacks
    //=========================================================================

    /// Register violation callback
    void on_violation(ViolationCallback callback) {
        std::lock_guard<std::mutex> lock(mutex_);
        violation_callbacks_.push_back(std::move(callback));
    }

    //=========================================================================
    // Reset
    //=========================================================================

    void reset(const std::string& budget_name) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = tracking_state_.find(budget_name);
        if (it != tracking_state_.end()) {
            it->second = TrackingState();
        }
    }

    void reset_all() {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& [name, state] : tracking_state_) {
            state = TrackingState();
        }
    }

private:
    struct TrackingState {
        LatencyHistogram histogram;
        uint64_t total_requests = 0;
        uint64_t target_violations = 0;
        uint64_t warning_violations = 0;
        uint64_t critical_violations = 0;
        uint64_t max_violations = 0;
    };

    mutable std::mutex mutex_;
    std::unordered_map<std::string, LatencyBudget> budgets_;
    std::unordered_map<std::string, TrackingState> tracking_state_;
    std::vector<ViolationCallback> violation_callbacks_;
};

//=============================================================================
// RAII Budget Timer
//=============================================================================

class BudgetTimer {
public:
    BudgetTimer(BudgetTracker& tracker, const std::string& budget_name)
        : tracker_(tracker), budget_name_(budget_name), start_(std::chrono::steady_clock::now()) {}

    ~BudgetTimer() {
        auto end = std::chrono::steady_clock::now();
        int64_t duration_ns =
            std::chrono::duration_cast<std::chrono::nanoseconds>(end - start_).count();
        tracker_.record(budget_name_, duration_ns);
    }

    // Prevent copy
    BudgetTimer(const BudgetTimer&) = delete;
    BudgetTimer& operator=(const BudgetTimer&) = delete;

private:
    BudgetTracker& tracker_;
    std::string budget_name_;
    std::chrono::steady_clock::time_point start_;
};

} // namespace trading::latency

#endif // TRADING_LATENCY_LATENCY_BUDGET_HPP
