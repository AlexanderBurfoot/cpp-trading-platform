#pragma once
/**
 * @file metrics.hpp
 * @brief Core metrics collection for observability
 * 
 * Provides standard metric types:
 * - Counters: Monotonically increasing values
 * - Gauges: Point-in-time values
 * - Histograms: Distribution of values
 * - Timers: Duration measurements
 */

#ifndef TRADING_OBSERVABILITY_METRICS_HPP
#define TRADING_OBSERVABILITY_METRICS_HPP

#include <string>
#include <vector>
#include <unordered_map>
#include <atomic>
#include <mutex>
#include <chrono>
#include <cmath>
#include <algorithm>
#include <memory>
#include <functional>

namespace trading::observability {

//=============================================================================
// Time Utilities
//=============================================================================

using Clock = std::chrono::steady_clock;
using Timestamp = Clock::time_point;
using Duration = Clock::duration;

inline Timestamp now() {
    return Clock::now();
}

inline double to_seconds(Duration d) {
    return std::chrono::duration<double>(d).count();
}

inline double to_millis(Duration d) {
    return std::chrono::duration<double, std::milli>(d).count();
}

inline double to_micros(Duration d) {
    return std::chrono::duration<double, std::micro>(d).count();
}

//=============================================================================
// Metric Types
//=============================================================================

enum class MetricType : uint8_t {
    COUNTER = 0,
    GAUGE = 1,
    HISTOGRAM = 2,
    TIMER = 3,
    RATE = 4,
};

inline std::string metric_type_name(MetricType t) {
    switch (t) {
    case MetricType::COUNTER:
        return "counter";
    case MetricType::GAUGE:
        return "gauge";
    case MetricType::HISTOGRAM:
        return "histogram";
    case MetricType::TIMER:
        return "timer";
    case MetricType::RATE:
        return "rate";
    default:
        return "unknown";
    }
}

//=============================================================================
// Labels (Dimensions)
//=============================================================================

using Labels = std::unordered_map<std::string, std::string>;

inline std::string labels_to_string(const Labels& labels) {
    if (labels.empty()) return "";
    std::string result = "{";
    bool first = true;
    for (const auto& [k, v] : labels) {
        if (!first) result += ",";
        result += k + "=\"" + v + "\"";
        first = false;
    }
    result += "}";
    return result;
}

//=============================================================================
// Counter
//=============================================================================

class Counter {
public:
    Counter() = default;
    explicit Counter(const std::string& name, const std::string& help = "")
        : name_(name), help_(help) {}

    void inc(double delta = 1.0) { value_.fetch_add(delta, std::memory_order_relaxed); }

    double value() const { return value_.load(std::memory_order_relaxed); }

    void reset() { value_.store(0.0, std::memory_order_relaxed); }

    const std::string& name() const { return name_; }
    const std::string& help() const { return help_; }
    MetricType type() const { return MetricType::COUNTER; }

private:
    std::string name_;
    std::string help_;
    std::atomic<double> value_{0.0};
};

//=============================================================================
// Gauge
//=============================================================================

class Gauge {
public:
    Gauge() = default;
    explicit Gauge(const std::string& name, const std::string& help = "")
        : name_(name), help_(help) {}

    void set(double value) {
        value_.store(value, std::memory_order_relaxed);
        last_update_ = now();
    }

    void inc(double delta = 1.0) {
        double current = value_.load(std::memory_order_relaxed);
        value_.store(current + delta, std::memory_order_relaxed);
        last_update_ = now();
    }

    void dec(double delta = 1.0) { inc(-delta); }

    double value() const { return value_.load(std::memory_order_relaxed); }

    Timestamp last_update() const { return last_update_; }

    const std::string& name() const { return name_; }
    const std::string& help() const { return help_; }
    MetricType type() const { return MetricType::GAUGE; }

private:
    std::string name_;
    std::string help_;
    std::atomic<double> value_{0.0};
    Timestamp last_update_;
};

//=============================================================================
// Histogram
//=============================================================================

class Histogram {
public:
    Histogram() = default;

    explicit Histogram(const std::string& name,
                       const std::vector<double>& buckets = default_buckets(),
                       const std::string& help = "")
        : name_(name), help_(help), bucket_bounds_(buckets) {
        std::sort(bucket_bounds_.begin(), bucket_bounds_.end());
        bucket_counts_.resize(bucket_bounds_.size() + 1, 0);
    }

    void observe(double value) {
        std::lock_guard<std::mutex> lock(mutex_);

        count_++;
        sum_ += value;

        if (value < min_) min_ = value;
        if (value > max_) max_ = value;

        // Find bucket
        for (size_t i = 0; i < bucket_bounds_.size(); i++) {
            if (value <= bucket_bounds_[i]) {
                bucket_counts_[i]++;
                return;
            }
        }
        bucket_counts_.back()++; // +Inf bucket
    }

    // Statistics
    uint64_t count() const { return count_; }
    double sum() const { return sum_; }
    double min() const { return min_; }
    double max() const { return max_; }

    double mean() const { return count_ > 0 ? sum_ / count_ : 0.0; }

    // Get bucket counts
    std::vector<std::pair<double, uint64_t>> buckets() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::pair<double, uint64_t>> result;

        uint64_t cumulative = 0;
        for (size_t i = 0; i < bucket_bounds_.size(); i++) {
            cumulative += bucket_counts_[i];
            result.emplace_back(bucket_bounds_[i], cumulative);
        }
        cumulative += bucket_counts_.back();
        result.emplace_back(std::numeric_limits<double>::infinity(), cumulative);

        return result;
    }

    // Estimate percentile (linear interpolation)
    double percentile(double p) const {
        if (count_ == 0) return 0.0;

        std::lock_guard<std::mutex> lock(mutex_);

        uint64_t target = static_cast<uint64_t>(p * count_);
        uint64_t cumulative = 0;

        for (size_t i = 0; i < bucket_bounds_.size(); i++) {
            uint64_t prev_cumulative = cumulative;
            cumulative += bucket_counts_[i];

            if (cumulative >= target) {
                double lower = (i == 0) ? 0.0 : bucket_bounds_[i - 1];
                double upper = bucket_bounds_[i];

                if (bucket_counts_[i] == 0) return lower;

                double fraction = static_cast<double>(target - prev_cumulative) / bucket_counts_[i];
                return lower + fraction * (upper - lower);
            }
        }

        return bucket_bounds_.empty() ? 0.0 : bucket_bounds_.back();
    }

    double p50() const { return percentile(0.50); }
    double p90() const { return percentile(0.90); }
    double p95() const { return percentile(0.95); }
    double p99() const { return percentile(0.99); }

    void reset() {
        std::lock_guard<std::mutex> lock(mutex_);
        count_ = 0;
        sum_ = 0.0;
        min_ = std::numeric_limits<double>::max();
        max_ = std::numeric_limits<double>::lowest();
        std::fill(bucket_counts_.begin(), bucket_counts_.end(), 0);
    }

    const std::string& name() const { return name_; }
    const std::string& help() const { return help_; }
    MetricType type() const { return MetricType::HISTOGRAM; }

    static std::vector<double> default_buckets() {
        return {0.001, 0.005, 0.01, 0.025, 0.05, 0.1, 0.25, 0.5, 1.0, 2.5, 5.0, 10.0};
    }

    static std::vector<double> latency_buckets_ms() {
        return {0.1, 0.5, 1.0, 2.5, 5.0, 10.0, 25.0, 50.0, 100.0, 250.0, 500.0, 1000.0};
    }

    static std::vector<double> latency_buckets_us() {
        return {1, 5, 10, 25, 50, 100, 250, 500, 1000, 2500, 5000, 10000};
    }

private:
    std::string name_;
    std::string help_;
    std::vector<double> bucket_bounds_;
    mutable std::mutex mutex_;

    std::vector<uint64_t> bucket_counts_;
    uint64_t count_ = 0;
    double sum_ = 0.0;
    double min_ = std::numeric_limits<double>::max();
    double max_ = std::numeric_limits<double>::lowest();
};

//=============================================================================
// Timer (Histogram for durations)
//=============================================================================

class Timer {
public:
    Timer() = default;

    explicit Timer(const std::string& name, const std::string& help = "")
        : name_(name), help_(help),
          histogram_(name + "_seconds", Histogram::default_buckets(), help) {}

    /// RAII scope timer
    class Scope {
    public:
        explicit Scope(Timer& timer) : timer_(timer), start_(now()) {}
        ~Scope() { timer_.observe(to_seconds(now() - start_)); }

        // Prevent copy
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;

    private:
        Timer& timer_;
        Timestamp start_;
    };

    /// Start timing (returns RAII scope)
    Scope time() { return Scope(*this); }

    /// Record duration manually
    void observe(double seconds) { histogram_.observe(seconds); }

    void observe_ms(double milliseconds) { histogram_.observe(milliseconds / 1000.0); }

    void observe_us(double microseconds) { histogram_.observe(microseconds / 1000000.0); }

    // Statistics (in seconds)
    uint64_t count() const { return histogram_.count(); }
    double sum() const { return histogram_.sum(); }
    double mean() const { return histogram_.mean(); }
    double min() const { return histogram_.min(); }
    double max() const { return histogram_.max(); }
    double p50() const { return histogram_.p50(); }
    double p90() const { return histogram_.p90(); }
    double p95() const { return histogram_.p95(); }
    double p99() const { return histogram_.p99(); }

    void reset() { histogram_.reset(); }

    const std::string& name() const { return name_; }
    const std::string& help() const { return help_; }
    MetricType type() const { return MetricType::TIMER; }

    const Histogram& histogram() const { return histogram_; }

private:
    std::string name_;
    std::string help_;
    Histogram histogram_;
};

//=============================================================================
// Rate (events per second)
//=============================================================================

class Rate {
public:
    Rate() = default;

    explicit Rate(const std::string& name, double window_seconds = 60.0,
                  const std::string& help = "")
        : name_(name), help_(help), window_seconds_(window_seconds) {}

    void mark(uint64_t count = 1) {
        std::lock_guard<std::mutex> lock(mutex_);

        auto now_time = now();

        // Clean old samples
        while (!samples_.empty() &&
               to_seconds(now_time - samples_.front().first) > window_seconds_) {
            total_in_window_ -= samples_.front().second;
            samples_.erase(samples_.begin());
        }

        samples_.emplace_back(now_time, count);
        total_in_window_ += count;
        total_count_ += count;
    }

    double rate() const {
        std::lock_guard<std::mutex> lock(mutex_);

        if (samples_.empty()) return 0.0;

        auto now_time = now();
        double elapsed = to_seconds(now_time - samples_.front().first);

        // Floor the interval to avoid a divide-by-(near)-zero blow-up while still
        // reporting a positive rate immediately after the first marks.
        constexpr double MIN_ELAPSED_SECONDS = 0.001;
        double effective = std::min(std::max(elapsed, MIN_ELAPSED_SECONDS), window_seconds_);
        return total_in_window_ / effective;
    }

    uint64_t total() const { return total_count_; }

    const std::string& name() const { return name_; }
    const std::string& help() const { return help_; }
    MetricType type() const { return MetricType::RATE; }

private:
    std::string name_;
    std::string help_;
    double window_seconds_;

    mutable std::mutex mutex_;
    std::vector<std::pair<Timestamp, uint64_t>> samples_;
    uint64_t total_in_window_ = 0;
    uint64_t total_count_ = 0;
};

//=============================================================================
// Metric Registry
//=============================================================================

class MetricRegistry {
public:
    static MetricRegistry& instance() {
        static MetricRegistry registry;
        return registry;
    }

    // Counter
    Counter& counter(const std::string& name, const std::string& help = "") {
        std::lock_guard<std::mutex> lock(mutex_);
        auto& ptr = counters_[name];
        if (!ptr) {
            ptr = std::make_unique<Counter>(name, help);
        }
        return *ptr;
    }

    // Gauge
    Gauge& gauge(const std::string& name, const std::string& help = "") {
        std::lock_guard<std::mutex> lock(mutex_);
        auto& ptr = gauges_[name];
        if (!ptr) {
            ptr = std::make_unique<Gauge>(name, help);
        }
        return *ptr;
    }

    // Histogram
    Histogram& histogram(const std::string& name,
                         const std::vector<double>& buckets = Histogram::default_buckets(),
                         const std::string& help = "") {
        std::lock_guard<std::mutex> lock(mutex_);
        auto& ptr = histograms_[name];
        if (!ptr) {
            ptr = std::make_unique<Histogram>(name, buckets, help);
        }
        return *ptr;
    }

    // Timer
    Timer& timer(const std::string& name, const std::string& help = "") {
        std::lock_guard<std::mutex> lock(mutex_);
        auto& ptr = timers_[name];
        if (!ptr) {
            ptr = std::make_unique<Timer>(name, help);
        }
        return *ptr;
    }

    // Rate
    Rate& rate(const std::string& name, double window_seconds = 60.0,
               const std::string& help = "") {
        std::lock_guard<std::mutex> lock(mutex_);
        auto& ptr = rates_[name];
        if (!ptr) {
            ptr = std::make_unique<Rate>(name, window_seconds, help);
        }
        return *ptr;
    }

    // List metrics
    std::vector<std::string> list_counters() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::string> result;
        for (const auto& [name, _] : counters_)
            result.push_back(name);
        return result;
    }

    std::vector<std::string> list_gauges() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::string> result;
        for (const auto& [name, _] : gauges_)
            result.push_back(name);
        return result;
    }

    std::vector<std::string> list_histograms() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::string> result;
        for (const auto& [name, _] : histograms_)
            result.push_back(name);
        return result;
    }

    std::vector<std::string> list_timers() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::string> result;
        for (const auto& [name, _] : timers_)
            result.push_back(name);
        return result;
    }

    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        counters_.clear();
        gauges_.clear();
        histograms_.clear();
        timers_.clear();
        rates_.clear();
    }

private:
    MetricRegistry() = default;

    mutable std::mutex mutex_;
    std::unordered_map<std::string, std::unique_ptr<Counter>> counters_;
    std::unordered_map<std::string, std::unique_ptr<Gauge>> gauges_;
    std::unordered_map<std::string, std::unique_ptr<Histogram>> histograms_;
    std::unordered_map<std::string, std::unique_ptr<Timer>> timers_;
    std::unordered_map<std::string, std::unique_ptr<Rate>> rates_;
};

// Convenience macros
#define METRICS() trading::observability::MetricRegistry::instance()
#define COUNTER(name) METRICS().counter(name)
#define GAUGE(name) METRICS().gauge(name)
#define HISTOGRAM(name) METRICS().histogram(name)
#define TIMER(name) METRICS().timer(name)
#define RATE(name) METRICS().rate(name)

} // namespace trading::observability

#endif // TRADING_OBSERVABILITY_METRICS_HPP
