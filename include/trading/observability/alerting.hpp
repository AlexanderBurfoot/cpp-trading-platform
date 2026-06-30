#pragma once
/**
 * @file alerting.hpp
 * @brief Alert rules, thresholds, and notification system
 * 
 * Provides alerting capabilities:
 * - Threshold-based alerts (above/below/range)
 * - Rate of change alerts
 * - Alert severity levels
 * - Notification callbacks
 * - Alert suppression and deduplication
 */

#ifndef TRADING_OBSERVABILITY_ALERTING_HPP
#define TRADING_OBSERVABILITY_ALERTING_HPP

#include "metrics.hpp"
#include <string>
#include <vector>
#include <unordered_map>
#include <functional>
#include <mutex>
#include <chrono>
#include <optional>
#include <deque>

namespace trading::observability {

//=============================================================================
// Alert Severity
//=============================================================================

enum class AlertSeverity : uint8_t {
    INFO = 0,
    WARNING = 1,
    ERROR = 2,
    CRITICAL = 3,
};

inline std::string severity_name(AlertSeverity s) {
    switch (s) {
    case AlertSeverity::INFO:
        return "INFO";
    case AlertSeverity::WARNING:
        return "WARNING";
    case AlertSeverity::ERROR:
        return "ERROR";
    case AlertSeverity::CRITICAL:
        return "CRITICAL";
    default:
        return "UNKNOWN";
    }
}

//=============================================================================
// Alert State
//=============================================================================

enum class AlertState : uint8_t {
    OK = 0,
    PENDING = 1,  // Condition met but not yet for required duration
    FIRING = 2,   // Alert is active
    RESOLVED = 3, // Was firing, now resolved
};

inline std::string state_name(AlertState s) {
    switch (s) {
    case AlertState::OK:
        return "OK";
    case AlertState::PENDING:
        return "PENDING";
    case AlertState::FIRING:
        return "FIRING";
    case AlertState::RESOLVED:
        return "RESOLVED";
    default:
        return "UNKNOWN";
    }
}

//=============================================================================
// Alert Condition Types
//=============================================================================

enum class ConditionType : uint8_t {
    ABOVE = 0,         // value > threshold
    BELOW = 1,         // value < threshold
    EQUAL = 2,         // value == threshold
    NOT_EQUAL = 3,     // value != threshold
    OUTSIDE_RANGE = 4, // value < min OR value > max
    INSIDE_RANGE = 5,  // min <= value <= max
    RATE_ABOVE = 6,    // rate of change > threshold
    RATE_BELOW = 7,    // rate of change < threshold
    ABSENT = 8,        // no data for duration
};

//=============================================================================
// Alert Definition
//=============================================================================

struct AlertCondition {
    ConditionType type = ConditionType::ABOVE;
    double threshold = 0.0;
    double min_value = 0.0; // For range conditions
    double max_value = 0.0;

    bool evaluate(double value) const {
        switch (type) {
        case ConditionType::ABOVE:
            return value > threshold;
        case ConditionType::BELOW:
            return value < threshold;
        case ConditionType::EQUAL:
            return std::abs(value - threshold) < 1e-9;
        case ConditionType::NOT_EQUAL:
            return std::abs(value - threshold) >= 1e-9;
        case ConditionType::OUTSIDE_RANGE:
            return value < min_value || value > max_value;
        case ConditionType::INSIDE_RANGE:
            return value >= min_value && value <= max_value;
        default:
            return false;
        }
    }
};

struct AlertRule {
    std::string name;
    std::string description;
    std::string metric_name;

    AlertCondition condition;
    AlertSeverity severity = AlertSeverity::WARNING;

    // Timing
    std::chrono::seconds for_duration{0}; // Must be true for this long
    std::chrono::seconds cooldown{300};   // Min time between alerts

    // Notification
    std::vector<std::string> notify_channels; // Where to send
    std::string runbook_url;                  // Documentation link

    // Metadata
    Labels labels;
    bool enabled = true;

    // Built-in rule templates
    static AlertRule threshold_above(const std::string& name, const std::string& metric,
                                     double threshold,
                                     AlertSeverity severity = AlertSeverity::WARNING) {
        AlertRule rule;
        rule.name = name;
        rule.metric_name = metric;
        rule.condition.type = ConditionType::ABOVE;
        rule.condition.threshold = threshold;
        rule.severity = severity;
        return rule;
    }

    static AlertRule threshold_below(const std::string& name, const std::string& metric,
                                     double threshold,
                                     AlertSeverity severity = AlertSeverity::WARNING) {
        AlertRule rule;
        rule.name = name;
        rule.metric_name = metric;
        rule.condition.type = ConditionType::BELOW;
        rule.condition.threshold = threshold;
        rule.severity = severity;
        return rule;
    }

    static AlertRule range(const std::string& name, const std::string& metric, double min_val,
                           double max_val, AlertSeverity severity = AlertSeverity::WARNING) {
        AlertRule rule;
        rule.name = name;
        rule.metric_name = metric;
        rule.condition.type = ConditionType::OUTSIDE_RANGE;
        rule.condition.min_value = min_val;
        rule.condition.max_value = max_val;
        rule.severity = severity;
        return rule;
    }
};

//=============================================================================
// Alert Instance
//=============================================================================

struct Alert {
    std::string rule_name;
    AlertState state = AlertState::OK;
    AlertSeverity severity = AlertSeverity::WARNING;

    std::string message;
    double current_value = 0.0;
    double threshold_value = 0.0;

    Timestamp started_at;
    Timestamp resolved_at;
    Timestamp last_notified;

    uint64_t fire_count = 0;
    Labels labels;

    bool is_firing() const { return state == AlertState::FIRING; }

    std::chrono::seconds duration() const {
        if (state == AlertState::FIRING) {
            return std::chrono::duration_cast<std::chrono::seconds>(now() - started_at);
        }
        return std::chrono::seconds(0);
    }
};

//=============================================================================
// Alert Manager
//=============================================================================

class AlertManager {
public:
    using NotificationCallback = std::function<void(const Alert&)>;
    using MetricProvider = std::function<std::optional<double>(const std::string&)>;

    AlertManager() = default;

    //=========================================================================
    // Rule Management
    //=========================================================================

    /// Add alert rule
    void add_rule(const AlertRule& rule) {
        std::lock_guard<std::mutex> lock(mutex_);
        rules_[rule.name] = rule;

        // Initialize state
        if (states_.find(rule.name) == states_.end()) {
            states_[rule.name] = AlertState::OK;
        }
    }

    /// Remove rule
    void remove_rule(const std::string& name) {
        std::lock_guard<std::mutex> lock(mutex_);
        rules_.erase(name);
        states_.erase(name);
        pending_since_.erase(name);
    }

    /// Enable/disable rule
    void set_enabled(const std::string& name, bool enabled) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = rules_.find(name);
        if (it != rules_.end()) {
            it->second.enabled = enabled;
        }
    }

    /// Get rule
    std::optional<AlertRule> get_rule(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = rules_.find(name);
        if (it != rules_.end()) return it->second;
        return std::nullopt;
    }

    /// List all rules
    std::vector<std::string> list_rules() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::string> result;
        for (const auto& [name, _] : rules_) {
            result.push_back(name);
        }
        return result;
    }

    //=========================================================================
    // Evaluation
    //=========================================================================

    /// Set metric provider function
    void set_metric_provider(MetricProvider provider) { metric_provider_ = std::move(provider); }

    /// Evaluate a single rule with given value
    void evaluate(const std::string& rule_name, double value) {
        std::lock_guard<std::mutex> lock(mutex_);

        auto rule_it = rules_.find(rule_name);
        if (rule_it == rules_.end() || !rule_it->second.enabled) return;

        const auto& rule = rule_it->second;
        bool condition_met = rule.condition.evaluate(value);

        auto& state = states_[rule_name];
        auto now_time = now();

        if (condition_met) {
            if (state == AlertState::OK) {
                // Start pending
                state = AlertState::PENDING;
                pending_since_[rule_name] = now_time;
            }
            // Fire as soon as the pending period is satisfied — including the
            // same evaluation when for_duration is zero (fire immediately).
            if (state == AlertState::PENDING) {
                auto pending_duration = std::chrono::duration_cast<std::chrono::seconds>(
                    now_time - pending_since_[rule_name]);

                if (pending_duration >= rule.for_duration) {
                    state = AlertState::FIRING;
                    fire_alert(rule, value);
                }
            }
            // If already FIRING, just update
        } else {
            if (state == AlertState::FIRING) {
                // Resolve: record the resolution and return the rule to OK so a
                // recovered metric is immediately healthy again.
                resolve_alert(rule_name);
                state = AlertState::OK;
            } else if (state == AlertState::PENDING) {
                // Cancel pending
                state = AlertState::OK;
                pending_since_.erase(rule_name);
            }
        }
    }

    /// Evaluate all rules using metric provider
    void evaluate_all() {
        if (!metric_provider_) return;

        std::vector<std::pair<std::string, std::string>> to_evaluate;

        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (const auto& [name, rule] : rules_) {
                if (rule.enabled) {
                    to_evaluate.emplace_back(name, rule.metric_name);
                }
            }
        }

        for (const auto& [rule_name, metric_name] : to_evaluate) {
            auto value = metric_provider_(metric_name);
            if (value) {
                evaluate(rule_name, *value);
            }
        }
    }

    //=========================================================================
    // Alert State
    //=========================================================================

    /// Get current state of a rule
    AlertState get_state(const std::string& rule_name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = states_.find(rule_name);
        if (it != states_.end()) return it->second;
        return AlertState::OK;
    }

    /// Get all firing alerts
    std::vector<Alert> get_firing_alerts() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<Alert> result;

        for (const auto& [name, state] : states_) {
            if (state == AlertState::FIRING) {
                auto it = active_alerts_.find(name);
                if (it != active_alerts_.end()) {
                    result.push_back(it->second);
                }
            }
        }

        return result;
    }

    /// Get alert history
    std::vector<Alert> get_history(size_t limit = 100) const {
        std::lock_guard<std::mutex> lock(mutex_);
        size_t count = std::min(limit, alert_history_.size());
        return std::vector<Alert>(alert_history_.end() - count, alert_history_.end());
    }

    /// Count firing alerts by severity
    std::unordered_map<AlertSeverity, size_t> count_by_severity() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::unordered_map<AlertSeverity, size_t> counts;

        for (const auto& [name, alert] : active_alerts_) {
            if (alert.is_firing()) {
                counts[alert.severity]++;
            }
        }

        return counts;
    }

    //=========================================================================
    // Notifications
    //=========================================================================

    /// Register notification callback
    void on_alert(NotificationCallback callback) {
        std::lock_guard<std::mutex> lock(mutex_);
        callbacks_.push_back(std::move(callback));
    }

    /// Register callback for specific severity
    void on_alert(AlertSeverity min_severity, NotificationCallback callback) {
        std::lock_guard<std::mutex> lock(mutex_);
        severity_callbacks_[min_severity].push_back(std::move(callback));
    }

    //=========================================================================
    // Suppression
    //=========================================================================

    /// Suppress alerts for a rule
    void suppress(const std::string& rule_name, std::chrono::seconds duration) {
        std::lock_guard<std::mutex> lock(mutex_);
        suppressed_until_[rule_name] = now() + duration;
    }

    /// Clear suppression
    void clear_suppression(const std::string& rule_name) {
        std::lock_guard<std::mutex> lock(mutex_);
        suppressed_until_.erase(rule_name);
    }

    /// Check if suppressed
    bool is_suppressed(const std::string& rule_name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return is_suppressed_locked(rule_name);
    }

private:
    /// Suppression check assuming mutex_ is already held (used from fire_alert,
    /// which runs inside evaluate()'s locked region — a plain is_suppressed()
    /// call there would re-lock the non-recursive mutex and deadlock).
    bool is_suppressed_locked(const std::string& rule_name) const {
        auto it = suppressed_until_.find(rule_name);
        if (it != suppressed_until_.end()) {
            return now() < it->second;
        }
        return false;
    }

    void fire_alert(const AlertRule& rule, double value) {
        Alert alert;
        alert.rule_name = rule.name;
        alert.state = AlertState::FIRING;
        alert.severity = rule.severity;
        alert.current_value = value;
        alert.threshold_value = rule.condition.threshold;
        alert.started_at = now();
        alert.labels = rule.labels;

        alert.message = rule.name + ": " + rule.metric_name + " = " + std::to_string(value);

        auto it = active_alerts_.find(rule.name);
        if (it != active_alerts_.end()) {
            alert.fire_count = it->second.fire_count + 1;
        } else {
            alert.fire_count = 1;
        }

        active_alerts_[rule.name] = alert;

        // Check suppression and cooldown
        if (!is_suppressed_locked(rule.name)) {
            auto last_it = last_notification_.find(rule.name);
            bool should_notify = true;

            if (last_it != last_notification_.end()) {
                auto since_last =
                    std::chrono::duration_cast<std::chrono::seconds>(now() - last_it->second);
                should_notify = since_last >= rule.cooldown;
            }

            if (should_notify) {
                notify(alert);
                last_notification_[rule.name] = now();
            }
        }
    }

    void resolve_alert(const std::string& rule_name) {
        auto it = active_alerts_.find(rule_name);
        if (it != active_alerts_.end()) {
            it->second.state = AlertState::RESOLVED;
            it->second.resolved_at = now();

            // Add to history
            alert_history_.push_back(it->second);
            while (alert_history_.size() > max_history_) {
                alert_history_.pop_front();
            }

            // Notify resolution
            notify(it->second);

            active_alerts_.erase(it);
        }

        states_[rule_name] = AlertState::OK;
    }

    void notify(const Alert& alert) {
        // Global callbacks
        for (const auto& cb : callbacks_) {
            cb(alert);
        }

        // Severity-specific callbacks
        for (const auto& [severity, cbs] : severity_callbacks_) {
            if (alert.severity >= severity) {
                for (const auto& cb : cbs) {
                    cb(alert);
                }
            }
        }
    }

    mutable std::mutex mutex_;

    std::unordered_map<std::string, AlertRule> rules_;
    std::unordered_map<std::string, AlertState> states_;
    std::unordered_map<std::string, Timestamp> pending_since_;
    std::unordered_map<std::string, Alert> active_alerts_;

    std::deque<Alert> alert_history_;
    size_t max_history_ = 1000;

    std::vector<NotificationCallback> callbacks_;
    std::unordered_map<AlertSeverity, std::vector<NotificationCallback>> severity_callbacks_;

    std::unordered_map<std::string, Timestamp> suppressed_until_;
    std::unordered_map<std::string, Timestamp> last_notification_;

    MetricProvider metric_provider_;
};

} // namespace trading::observability

#endif // TRADING_OBSERVABILITY_ALERTING_HPP
