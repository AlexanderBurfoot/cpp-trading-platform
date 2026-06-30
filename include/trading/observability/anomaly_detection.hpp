#pragma once
/**
 * @file anomaly_detection.hpp
 * @brief Statistical anomaly detection for metrics
 * 
 * Provides automatic anomaly detection:
 * - Z-score based detection
 * - Moving average deviation
 * - Seasonal pattern detection
 * - Trend change detection
 */

#ifndef TRADING_OBSERVABILITY_ANOMALY_DETECTION_HPP
#define TRADING_OBSERVABILITY_ANOMALY_DETECTION_HPP

#include "metrics.hpp"
#include <string>
#include <vector>
#include <deque>
#include <unordered_map>
#include <functional>
#include <mutex>
#include <cmath>
#include <algorithm>
#include <numeric>

namespace trading::observability {

//=============================================================================
// Anomaly Types
//=============================================================================

enum class AnomalyType : uint8_t {
    SPIKE = 0,           // Sudden increase
    DIP = 1,             // Sudden decrease
    TREND_CHANGE = 2,    // Change in trend direction
    LEVEL_SHIFT = 3,     // Sustained level change
    VARIANCE_CHANGE = 4, // Change in variability
    MISSING_DATA = 5,    // Expected data not received
};

inline std::string anomaly_type_name(AnomalyType t) {
    switch (t) {
    case AnomalyType::SPIKE:
        return "SPIKE";
    case AnomalyType::DIP:
        return "DIP";
    case AnomalyType::TREND_CHANGE:
        return "TREND_CHANGE";
    case AnomalyType::LEVEL_SHIFT:
        return "LEVEL_SHIFT";
    case AnomalyType::VARIANCE_CHANGE:
        return "VARIANCE_CHANGE";
    case AnomalyType::MISSING_DATA:
        return "MISSING_DATA";
    default:
        return "UNKNOWN";
    }
}

//=============================================================================
// Anomaly Event
//=============================================================================

struct Anomaly {
    std::string metric_name;
    AnomalyType type = AnomalyType::SPIKE;

    double value = 0.0;     // Current value
    double expected = 0.0;  // Expected value
    double deviation = 0.0; // How far from expected (z-score or %)
    double severity = 0.0;  // 0-1 severity score

    Timestamp detected_at;

    std::string description() const {
        return metric_name + " " + anomaly_type_name(type) + ": value=" + std::to_string(value) +
               ", expected=" + std::to_string(expected) +
               ", deviation=" + std::to_string(deviation);
    }
};

//=============================================================================
// Rolling Statistics
//=============================================================================

class RollingStats {
public:
    explicit RollingStats(size_t window_size = 100) : window_size_(window_size) {}

    void add(double value) {
        values_.push_back(value);

        // Maintain window
        while (values_.size() > window_size_) {
            values_.pop_front();
        }

        // Update running stats
        update_stats();
    }

    double mean() const { return mean_; }
    double std_dev() const { return std_dev_; }
    double variance() const { return std_dev_ * std_dev_; }
    double min() const { return min_; }
    double max() const { return max_; }
    size_t count() const { return values_.size(); }

    /// Z-score of a value
    double z_score(double value) const {
        // A zero-variance baseline shouldn't mask real deviations: report 0 only
        // when the value matches the mean, otherwise floor the denominator so a
        // genuine departure surfaces as a large (anomalous) z-score.
        if (std_dev_ < 1e-9) {
            return std::abs(value - mean_) < 1e-9 ? 0.0 : (value - mean_) / 1e-9;
        }
        return (value - mean_) / std_dev_;
    }

    /// Percentage deviation from mean
    double pct_deviation(double value) const {
        if (std::abs(mean_) < 1e-9) return 0.0;
        return (value - mean_) / mean_ * 100.0;
    }

    /// Get the last N values
    std::vector<double> last_n(size_t n) const {
        size_t count = std::min(n, values_.size());
        return std::vector<double>(values_.end() - count, values_.end());
    }

    /// Get trend (slope of linear regression)
    double trend() const {
        if (values_.size() < 2) return 0.0;

        size_t n = values_.size();
        double sum_x = 0, sum_y = 0, sum_xy = 0, sum_x2 = 0;

        for (size_t i = 0; i < n; i++) {
            double x = static_cast<double>(i);
            double y = values_[i];
            sum_x += x;
            sum_y += y;
            sum_xy += x * y;
            sum_x2 += x * x;
        }

        double denom = n * sum_x2 - sum_x * sum_x;
        if (std::abs(denom) < 1e-9) return 0.0;

        return (n * sum_xy - sum_x * sum_y) / denom;
    }

    void clear() {
        values_.clear();
        mean_ = 0.0;
        std_dev_ = 0.0;
        min_ = 0.0;
        max_ = 0.0;
    }

    bool has_enough_data() const { return values_.size() >= window_size_ / 2; }

private:
    void update_stats() {
        if (values_.empty()) {
            mean_ = std_dev_ = min_ = max_ = 0.0;
            return;
        }

        // Mean
        mean_ = std::accumulate(values_.begin(), values_.end(), 0.0) / values_.size();

        // Std dev
        double sq_sum = 0.0;
        min_ = max_ = values_.front();

        for (double v : values_) {
            sq_sum += (v - mean_) * (v - mean_);
            min_ = std::min(min_, v);
            max_ = std::max(max_, v);
        }

        std_dev_ = values_.size() > 1 ? std::sqrt(sq_sum / (values_.size() - 1)) : 0.0;
    }

    size_t window_size_;
    std::deque<double> values_;
    double mean_ = 0.0;
    double std_dev_ = 0.0;
    double min_ = 0.0;
    double max_ = 0.0;
};

//=============================================================================
// Exponential Moving Average
//=============================================================================

class ExponentialMovingAverage {
public:
    explicit ExponentialMovingAverage(double alpha = 0.1) : alpha_(alpha) {}

    void add(double value) {
        if (!initialized_) {
            ema_ = value;
            initialized_ = true;
        } else {
            ema_ = alpha_ * value + (1.0 - alpha_) * ema_;
        }
        count_++;
    }

    double value() const { return ema_; }

    double deviation(double current) const { return current - ema_; }

    void reset() {
        ema_ = 0.0;
        initialized_ = false;
        count_ = 0;
    }

    size_t count() const { return count_; }
    bool is_ready() const { return count_ >= 10; }

private:
    double alpha_;
    double ema_ = 0.0;
    bool initialized_ = false;
    size_t count_ = 0;
};

//=============================================================================
// Anomaly Detector Configuration
//=============================================================================

struct AnomalyDetectorConfig {
    // Z-score thresholds
    double warning_z_score = 2.0;
    double critical_z_score = 3.0;

    // Percentage change thresholds
    double warning_pct_change = 20.0;
    double critical_pct_change = 50.0;

    // Window sizes
    size_t stats_window = 100;
    double ema_alpha = 0.1;

    // Detection settings
    bool detect_spikes = true;
    bool detect_dips = true;
    bool detect_trend_changes = true;
    bool detect_level_shifts = true;

    // Minimum observations before alerting
    size_t min_observations = 20;

    // Cooldown between anomalies
    std::chrono::seconds cooldown{60};
};

//=============================================================================
// Anomaly Detector
//=============================================================================

class AnomalyDetector {
public:
    using AnomalyCallback = std::function<void(const Anomaly&)>;

    explicit AnomalyDetector(const AnomalyDetectorConfig& config = {}) : config_(config) {}

    /// Register a metric to monitor
    void monitor(const std::string& metric_name) {
        std::lock_guard<std::mutex> lock(mutex_);

        MetricState state;
        state.stats = RollingStats(config_.stats_window);
        state.ema = ExponentialMovingAverage(config_.ema_alpha);
        metrics_[metric_name] = state;
    }

    /// Record a value and check for anomalies
    std::optional<Anomaly> record(const std::string& metric_name, double value) {
        std::lock_guard<std::mutex> lock(mutex_);

        auto it = metrics_.find(metric_name);
        if (it == metrics_.end()) {
            // Auto-register
            MetricState state;
            state.stats = RollingStats(config_.stats_window);
            state.ema = ExponentialMovingAverage(config_.ema_alpha);
            metrics_[metric_name] = state;
            it = metrics_.find(metric_name);
        }

        auto& state = it->second;
        state.last_value = value;
        state.last_update = now();

        std::optional<Anomaly> anomaly;

        // Only detect if we have enough data
        if (state.stats.has_enough_data()) {
            anomaly = detect_anomaly(metric_name, value, state);
        }

        // Update stats after detection
        state.stats.add(value);
        state.ema.add(value);
        state.prev_trend = state.stats.trend();

        // Notify if anomaly found
        if (anomaly && can_notify(metric_name)) {
            notify(*anomaly);
            last_anomaly_time_[metric_name] = now();
        }

        return anomaly;
    }

    /// Check for missing data anomalies
    std::vector<Anomaly> check_missing_data(std::chrono::seconds max_age) {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<Anomaly> anomalies;

        auto current = now();

        for (auto& [name, state] : metrics_) {
            auto age =
                std::chrono::duration_cast<std::chrono::seconds>(current - state.last_update);

            if (age > max_age) {
                Anomaly a;
                a.metric_name = name;
                a.type = AnomalyType::MISSING_DATA;
                a.deviation = age.count();
                a.severity =
                    std::min(1.0, static_cast<double>(age.count()) / (max_age.count() * 2));
                a.detected_at = current;
                anomalies.push_back(a);
            }
        }

        return anomalies;
    }

    /// Get current statistics for a metric
    std::optional<RollingStats> get_stats(const std::string& metric_name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = metrics_.find(metric_name);
        if (it != metrics_.end()) {
            return it->second.stats;
        }
        return std::nullopt;
    }

    /// Register anomaly callback
    void on_anomaly(AnomalyCallback callback) {
        std::lock_guard<std::mutex> lock(mutex_);
        callbacks_.push_back(std::move(callback));
    }

    /// List monitored metrics
    std::vector<std::string> list_metrics() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::string> result;
        for (const auto& [name, _] : metrics_) {
            result.push_back(name);
        }
        return result;
    }

    /// Update configuration
    void set_config(const AnomalyDetectorConfig& config) {
        std::lock_guard<std::mutex> lock(mutex_);
        config_ = config;
    }

    /// Clear all state
    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        metrics_.clear();
        last_anomaly_time_.clear();
    }

private:
    struct MetricState {
        RollingStats stats;
        ExponentialMovingAverage ema;
        double last_value = 0.0;
        double prev_trend = 0.0;
        Timestamp last_update;
    };

    std::optional<Anomaly> detect_anomaly(const std::string& name, double value,
                                          const MetricState& state) {
        // Z-score detection
        double z = state.stats.z_score(value);

        if (config_.detect_spikes && z > config_.critical_z_score) {
            return make_anomaly(name, AnomalyType::SPIKE, value, state.stats.mean(), z,
                                severity_from_z(z));
        }

        if (config_.detect_dips && z < -config_.critical_z_score) {
            return make_anomaly(name, AnomalyType::DIP, value, state.stats.mean(), z,
                                severity_from_z(z));
        }

        // Trend change detection
        if (config_.detect_trend_changes && state.ema.is_ready()) {
            double current_trend = state.stats.trend();

            // Check for trend reversal
            if ((state.prev_trend > 0 && current_trend < -0.1) ||
                (state.prev_trend < 0 && current_trend > 0.1)) {
                double deviation = std::abs(current_trend - state.prev_trend);
                return make_anomaly(name, AnomalyType::TREND_CHANGE, value, state.ema.value(),
                                    deviation, std::min(1.0, deviation));
            }
        }

        // Level shift (sustained deviation from EMA)
        if (config_.detect_level_shifts && state.ema.is_ready()) {
            double ema_dev = std::abs(value - state.ema.value());
            double threshold = state.stats.std_dev() * 2;

            if (ema_dev > threshold && threshold > 0) {
                double severity = std::min(1.0, ema_dev / (threshold * 2));
                return make_anomaly(name, AnomalyType::LEVEL_SHIFT, value, state.ema.value(),
                                    ema_dev / state.stats.std_dev(), severity);
            }
        }

        return std::nullopt;
    }

    Anomaly make_anomaly(const std::string& name, AnomalyType type, double value, double expected,
                         double deviation, double severity) {
        Anomaly a;
        a.metric_name = name;
        a.type = type;
        a.value = value;
        a.expected = expected;
        a.deviation = deviation;
        a.severity = severity;
        a.detected_at = now();
        return a;
    }

    double severity_from_z(double z) {
        double abs_z = std::abs(z);
        if (abs_z >= 4.0) return 1.0;
        if (abs_z >= 3.0) return 0.8;
        if (abs_z >= 2.5) return 0.6;
        if (abs_z >= 2.0) return 0.4;
        return 0.2;
    }

    bool can_notify(const std::string& metric_name) {
        auto it = last_anomaly_time_.find(metric_name);
        if (it == last_anomaly_time_.end()) return true;

        auto since = std::chrono::duration_cast<std::chrono::seconds>(now() - it->second);
        return since >= config_.cooldown;
    }

    void notify(const Anomaly& anomaly) {
        for (const auto& cb : callbacks_) {
            cb(anomaly);
        }
    }

    mutable std::mutex mutex_;
    AnomalyDetectorConfig config_;
    std::unordered_map<std::string, MetricState> metrics_;
    std::unordered_map<std::string, Timestamp> last_anomaly_time_;
    std::vector<AnomalyCallback> callbacks_;
};

//=============================================================================
// Metric Monitor (combines metrics + anomaly detection)
//=============================================================================

class MetricMonitor {
public:
    MetricMonitor() = default;

    /// Record a metric value with automatic anomaly detection
    void record(const std::string& name, double value) {
        // Update gauge
        gauges_[name].set(value);

        // Check for anomaly
        auto anomaly = detector_.record(name, value);
        if (anomaly) {
            recent_anomalies_.push_back(*anomaly);
            while (recent_anomalies_.size() > max_anomalies_) {
                recent_anomalies_.pop_front();
            }
        }
    }

    /// Get current value
    double get(const std::string& name) const {
        auto it = gauges_.find(name);
        if (it != gauges_.end()) {
            return it->second.value();
        }
        return 0.0;
    }

    /// Get statistics
    std::optional<RollingStats> get_stats(const std::string& name) const {
        return detector_.get_stats(name);
    }

    /// Get recent anomalies
    std::vector<Anomaly> recent_anomalies() const {
        return std::vector<Anomaly>(recent_anomalies_.begin(), recent_anomalies_.end());
    }

    /// Set anomaly callback
    void on_anomaly(AnomalyDetector::AnomalyCallback callback) {
        detector_.on_anomaly(std::move(callback));
    }

    AnomalyDetector& detector() { return detector_; }

private:
    std::unordered_map<std::string, Gauge> gauges_;
    AnomalyDetector detector_;
    std::deque<Anomaly> recent_anomalies_;
    size_t max_anomalies_ = 100;
};

} // namespace trading::observability

#endif // TRADING_OBSERVABILITY_ANOMALY_DETECTION_HPP
