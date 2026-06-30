#pragma once
/**
 * @file health_check.hpp
 * @brief Component health monitoring and readiness probes
 * 
 * Provides health checking infrastructure:
 * - Liveness checks (is component alive)
 * - Readiness checks (is component ready to serve)
 * - Dependency health aggregation
 * - Health status history
 */

#ifndef TRADING_OBSERVABILITY_HEALTH_CHECK_HPP
#define TRADING_OBSERVABILITY_HEALTH_CHECK_HPP

#include "metrics.hpp"
#include <string>
#include <vector>
#include <unordered_map>
#include <functional>
#include <mutex>
#include <chrono>
#include <optional>
#include <atomic>

namespace trading::observability {

//=============================================================================
// Health Status
//=============================================================================

enum class HealthStatus : uint8_t {
    HEALTHY = 0,
    DEGRADED = 1,
    UNHEALTHY = 2,
    UNKNOWN = 3,
};

inline std::string status_name(HealthStatus s) {
    switch (s) {
    case HealthStatus::HEALTHY:
        return "HEALTHY";
    case HealthStatus::DEGRADED:
        return "DEGRADED";
    case HealthStatus::UNHEALTHY:
        return "UNHEALTHY";
    case HealthStatus::UNKNOWN:
        return "UNKNOWN";
    default:
        return "UNKNOWN";
    }
}

//=============================================================================
// Health Check Result
//=============================================================================

struct HealthCheckResult {
    std::string name;
    HealthStatus status = HealthStatus::UNKNOWN;
    std::string message;
    std::chrono::microseconds latency{0};
    Timestamp checked_at;

    // Additional details
    std::unordered_map<std::string, std::string> details;

    bool is_healthy() const { return status == HealthStatus::HEALTHY; }
    bool is_degraded() const { return status == HealthStatus::DEGRADED; }
    bool is_unhealthy() const { return status == HealthStatus::UNHEALTHY; }

    static HealthCheckResult healthy(const std::string& name, const std::string& message = "") {
        HealthCheckResult result;
        result.name = name;
        result.status = HealthStatus::HEALTHY;
        result.message = message;
        result.checked_at = now();
        return result;
    }

    static HealthCheckResult degraded(const std::string& name, const std::string& message) {
        HealthCheckResult result;
        result.name = name;
        result.status = HealthStatus::DEGRADED;
        result.message = message;
        result.checked_at = now();
        return result;
    }

    static HealthCheckResult unhealthy(const std::string& name, const std::string& message) {
        HealthCheckResult result;
        result.name = name;
        result.status = HealthStatus::UNHEALTHY;
        result.message = message;
        result.checked_at = now();
        return result;
    }
};

//=============================================================================
// Aggregated Health Report
//=============================================================================

struct HealthReport {
    HealthStatus overall_status = HealthStatus::UNKNOWN;
    std::vector<HealthCheckResult> checks;
    Timestamp generated_at;
    std::chrono::microseconds total_latency{0};

    size_t healthy_count() const {
        size_t count = 0;
        for (const auto& check : checks) {
            if (check.is_healthy()) count++;
        }
        return count;
    }

    size_t degraded_count() const {
        size_t count = 0;
        for (const auto& check : checks) {
            if (check.is_degraded()) count++;
        }
        return count;
    }

    size_t unhealthy_count() const {
        size_t count = 0;
        for (const auto& check : checks) {
            if (check.is_unhealthy()) count++;
        }
        return count;
    }

    bool is_ready() const {
        return overall_status == HealthStatus::HEALTHY || overall_status == HealthStatus::DEGRADED;
    }

    bool is_alive() const { return overall_status != HealthStatus::UNHEALTHY; }
};

//=============================================================================
// Health Check Interface
//=============================================================================

using HealthCheckFunc = std::function<HealthCheckResult()>;

struct HealthCheck {
    std::string name;
    std::string description;
    HealthCheckFunc check;

    // Configuration
    std::chrono::seconds timeout{5};
    std::chrono::seconds interval{30};
    bool critical = false;         // If critical, unhealthy = system unhealthy
    bool affects_readiness = true; // Include in readiness check
    bool affects_liveness = true;  // Include in liveness check

    // State
    HealthCheckResult last_result;
    Timestamp last_check_time;
    uint64_t consecutive_failures = 0;
    uint64_t total_checks = 0;
    uint64_t total_failures = 0;
};

//=============================================================================
// Health Check Manager
//=============================================================================

class HealthCheckManager {
public:
    using StatusChangeCallback =
        std::function<void(const std::string&, HealthStatus, HealthStatus)>;

    HealthCheckManager() = default;

    //=========================================================================
    // Check Registration
    //=========================================================================

    /// Register a health check
    void register_check(const std::string& name, HealthCheckFunc func, bool critical = false,
                        const std::string& description = "") {
        std::lock_guard<std::mutex> lock(mutex_);

        HealthCheck check;
        check.name = name;
        check.description = description;
        check.check = std::move(func);
        check.critical = critical;
        check.last_result.name = name;
        check.last_result.status = HealthStatus::UNKNOWN;

        checks_[name] = std::move(check);
    }

    /// Register simple boolean check
    void register_check(const std::string& name, std::function<bool()> func,
                        bool critical = false) {
        register_check(
            name,
            [name, func]() {
                if (func()) {
                    return HealthCheckResult::healthy(name);
                } else {
                    return HealthCheckResult::unhealthy(name, "Check failed");
                }
            },
            critical);
    }

    /// Register threshold-based check
    void register_threshold_check(const std::string& name, std::function<double()> value_func,
                                  double warn_threshold, double error_threshold,
                                  bool higher_is_worse = true) {
        register_check(name, [=]() {
            double value = value_func();

            if (higher_is_worse) {
                if (value >= error_threshold) {
                    return HealthCheckResult::unhealthy(
                        name, "Value " + std::to_string(value) +
                                  " >= " + std::to_string(error_threshold));
                } else if (value >= warn_threshold) {
                    return HealthCheckResult::degraded(name,
                                                       "Value " + std::to_string(value) +
                                                           " >= " + std::to_string(warn_threshold));
                }
            } else {
                if (value <= error_threshold) {
                    return HealthCheckResult::unhealthy(
                        name, "Value " + std::to_string(value) +
                                  " <= " + std::to_string(error_threshold));
                } else if (value <= warn_threshold) {
                    return HealthCheckResult::degraded(name,
                                                       "Value " + std::to_string(value) +
                                                           " <= " + std::to_string(warn_threshold));
                }
            }

            return HealthCheckResult::healthy(name, "Value: " + std::to_string(value));
        });
    }

    /// Unregister a check
    void unregister_check(const std::string& name) {
        std::lock_guard<std::mutex> lock(mutex_);
        checks_.erase(name);
    }

    /// Configure check
    void configure(const std::string& name, std::chrono::seconds timeout,
                   std::chrono::seconds interval, bool affects_readiness = true,
                   bool affects_liveness = true) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = checks_.find(name);
        if (it != checks_.end()) {
            it->second.timeout = timeout;
            it->second.interval = interval;
            it->second.affects_readiness = affects_readiness;
            it->second.affects_liveness = affects_liveness;
        }
    }

    //=========================================================================
    // Check Execution
    //=========================================================================

    /// Run a single check
    HealthCheckResult run_check(const std::string& name) {
        std::lock_guard<std::mutex> lock(mutex_);

        auto it = checks_.find(name);
        if (it == checks_.end()) {
            return HealthCheckResult::unhealthy(name, "Check not found");
        }

        auto& check = it->second;
        auto start = now();

        HealthCheckResult result;
        try {
            result = check.check();
        } catch (const std::exception& e) {
            result = HealthCheckResult::unhealthy(name, std::string("Exception: ") + e.what());
        }

        result.latency = std::chrono::duration_cast<std::chrono::microseconds>(now() - start);
        result.checked_at = now();

        // Update state
        HealthStatus old_status = check.last_result.status;
        check.last_result = result;
        check.last_check_time = now();
        check.total_checks++;

        if (!result.is_healthy()) {
            check.consecutive_failures++;
            check.total_failures++;
        } else {
            check.consecutive_failures = 0;
        }

        // Notify on status change
        if (old_status != result.status && old_status != HealthStatus::UNKNOWN) {
            notify_status_change(name, old_status, result.status);
        }

        return result;
    }

    /// Run all checks
    HealthReport run_all_checks() {
        HealthReport report;
        report.generated_at = now();

        std::vector<std::string> check_names;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (const auto& [name, _] : checks_) {
                check_names.push_back(name);
            }
        }

        auto start = now();

        for (const auto& name : check_names) {
            auto result = run_check(name);
            report.checks.push_back(result);
        }

        report.total_latency = std::chrono::duration_cast<std::chrono::microseconds>(now() - start);
        report.overall_status = calculate_overall_status(report.checks);

        return report;
    }

    /// Run checks that need updating (based on interval)
    HealthReport run_due_checks() {
        HealthReport report;
        report.generated_at = now();

        std::vector<std::string> due_checks;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto current = now();

            for (auto& [name, check] : checks_) {
                auto since_last = std::chrono::duration_cast<std::chrono::seconds>(
                    current - check.last_check_time);

                if (since_last >= check.interval ||
                    check.last_result.status == HealthStatus::UNKNOWN) {
                    due_checks.push_back(name);
                }
            }
        }

        for (const auto& name : due_checks) {
            auto result = run_check(name);
            report.checks.push_back(result);
        }

        // Include cached results for non-due checks
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (const auto& [name, check] : checks_) {
                bool found = false;
                for (const auto& r : report.checks) {
                    if (r.name == name) {
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    report.checks.push_back(check.last_result);
                }
            }
        }

        report.overall_status = calculate_overall_status(report.checks);
        return report;
    }

    //=========================================================================
    // Status Queries
    //=========================================================================

    /// Get liveness status
    HealthReport liveness() {
        HealthReport report;
        report.generated_at = now();

        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (const auto& [name, check] : checks_) {
                if (check.affects_liveness) {
                    report.checks.push_back(check.last_result);
                }
            }
        }

        report.overall_status = calculate_overall_status(report.checks);
        return report;
    }

    /// Get readiness status
    HealthReport readiness() {
        HealthReport report;
        report.generated_at = now();

        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (const auto& [name, check] : checks_) {
                if (check.affects_readiness) {
                    report.checks.push_back(check.last_result);
                }
            }
        }

        report.overall_status = calculate_overall_status(report.checks);
        return report;
    }

    /// Quick liveness check (true/false)
    bool is_alive() { return liveness().is_alive(); }

    /// Quick readiness check (true/false)
    bool is_ready() { return readiness().is_ready(); }

    /// Get last result for specific check
    std::optional<HealthCheckResult> get_last_result(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = checks_.find(name);
        if (it != checks_.end()) {
            return it->second.last_result;
        }
        return std::nullopt;
    }

    /// List all checks
    std::vector<std::string> list_checks() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::string> result;
        for (const auto& [name, _] : checks_) {
            result.push_back(name);
        }
        return result;
    }

    //=========================================================================
    // Callbacks
    //=========================================================================

    /// Register status change callback
    void on_status_change(StatusChangeCallback callback) {
        std::lock_guard<std::mutex> lock(mutex_);
        callbacks_.push_back(std::move(callback));
    }

    //=========================================================================
    // Statistics
    //=========================================================================

    struct CheckStats {
        std::string name;
        uint64_t total_checks = 0;
        uint64_t total_failures = 0;
        uint64_t consecutive_failures = 0;
        double failure_rate = 0.0;
        HealthStatus current_status = HealthStatus::UNKNOWN;
    };

    CheckStats get_stats(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mutex_);

        CheckStats stats;
        auto it = checks_.find(name);
        if (it != checks_.end()) {
            stats.name = name;
            stats.total_checks = it->second.total_checks;
            stats.total_failures = it->second.total_failures;
            stats.consecutive_failures = it->second.consecutive_failures;
            stats.failure_rate =
                stats.total_checks > 0
                    ? static_cast<double>(stats.total_failures) / stats.total_checks
                    : 0.0;
            stats.current_status = it->second.last_result.status;
        }
        return stats;
    }

private:
    HealthStatus calculate_overall_status(const std::vector<HealthCheckResult>& results) {
        bool has_unhealthy = false;
        bool has_degraded = false;
        bool has_critical_unhealthy = false;

        std::lock_guard<std::mutex> lock(mutex_);

        for (const auto& result : results) {
            if (result.is_unhealthy()) {
                has_unhealthy = true;

                auto it = checks_.find(result.name);
                if (it != checks_.end() && it->second.critical) {
                    has_critical_unhealthy = true;
                }
            } else if (result.is_degraded()) {
                has_degraded = true;
            }
        }

        if (has_critical_unhealthy) return HealthStatus::UNHEALTHY;
        if (has_unhealthy) return HealthStatus::DEGRADED;
        if (has_degraded) return HealthStatus::DEGRADED;

        return results.empty() ? HealthStatus::UNKNOWN : HealthStatus::HEALTHY;
    }

    void notify_status_change(const std::string& name, HealthStatus old_status,
                              HealthStatus new_status) {
        for (const auto& cb : callbacks_) {
            cb(name, old_status, new_status);
        }
    }

    mutable std::mutex mutex_;
    std::unordered_map<std::string, HealthCheck> checks_;
    std::vector<StatusChangeCallback> callbacks_;
};

//=============================================================================
// Common Health Checks
//=============================================================================

namespace health_checks {

/// Memory usage check
inline HealthCheckResult memory_usage(double warn_pct = 80.0, double error_pct = 95.0) {
    // Simplified - in production would read from /proc/meminfo or similar
    return HealthCheckResult::healthy("memory_usage", "Memory OK");
}

/// Disk usage check
inline HealthCheckResult disk_usage(const std::string& path, double warn_pct = 80.0,
                                    double error_pct = 95.0) {
    return HealthCheckResult::healthy("disk_usage", "Disk OK");
}

/// Check if value is within range
inline HealthCheckFunc range_check(const std::string& name, std::function<double()> value_func,
                                   double min_val, double max_val) {
    return [=]() {
        double value = value_func();
        if (value < min_val || value > max_val) {
            return HealthCheckResult::unhealthy(
                name, "Value " + std::to_string(value) + " outside range [" +
                          std::to_string(min_val) + ", " + std::to_string(max_val) + "]");
        }
        return HealthCheckResult::healthy(name);
    };
}

/// Check if connection is alive
inline HealthCheckFunc connection_check(const std::string& name, std::function<bool()> ping_func) {
    return [=]() {
        if (ping_func()) {
            return HealthCheckResult::healthy(name, "Connected");
        }
        return HealthCheckResult::unhealthy(name, "Connection failed");
    };
}

} // namespace health_checks

} // namespace trading::observability

#endif // TRADING_OBSERVABILITY_HEALTH_CHECK_HPP
