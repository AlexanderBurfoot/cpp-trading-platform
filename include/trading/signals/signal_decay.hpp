#pragma once
/**
 * @file signal_decay.hpp
 * @brief Signal staleness detection and decay modeling
 * 
 * Models how signal value decays over time:
 * - Exponential decay
 * - Linear decay
 * - Step decay
 * - Half-life modeling
 * - Staleness detection
 */

#ifndef TRADING_SIGNALS_SIGNAL_DECAY_HPP
#define TRADING_SIGNALS_SIGNAL_DECAY_HPP

#include "feature_hub.hpp"
#include <cmath>
#include <unordered_map>
#include <chrono>
#include <algorithm>

namespace trading::signals {

//=============================================================================
// Decay Models
//=============================================================================

/// Type of decay function
enum class DecayType : uint8_t {
    NONE = 0,        // No decay
    EXPONENTIAL = 1, // exp(-t/tau)
    LINEAR = 2,      // max(0, 1 - t/max_age)
    STEP = 3,        // 1 if t < max_age, else 0
    HYPERBOLIC = 4,  // 1 / (1 + t/tau)
    GAUSSIAN = 5,    // exp(-(t/tau)^2)
    POWER_LAW = 6,   // (1 + t/tau)^(-alpha)
};

//=============================================================================
// Decay Parameters
//=============================================================================

/// Configuration for decay behavior
struct DecayConfig {
    DecayType type = DecayType::EXPONENTIAL;

    // Time parameters (in seconds)
    double half_life = 60.0; // Time for signal to decay to 50%
    double max_age = 300.0;  // Maximum age before signal is stale
    double min_weight = 0.0; // Minimum weight (floor)

    // For power law decay
    double alpha = 1.0;

    /// Calculate decay weight for given age
    double weight(double age_seconds) const {
        if (age_seconds < 0) return 1.0;
        if (age_seconds > max_age && type != DecayType::NONE) return min_weight;

        double tau = half_life / std::log(2.0); // Convert half-life to tau

        switch (type) {
        case DecayType::NONE:
            return 1.0;

        case DecayType::EXPONENTIAL:
            return std::max(min_weight, std::exp(-age_seconds / tau));

        case DecayType::LINEAR:
            return std::max(min_weight, 1.0 - age_seconds / max_age);

        case DecayType::STEP:
            return (age_seconds < max_age) ? 1.0 : min_weight;

        case DecayType::HYPERBOLIC:
            return std::max(min_weight, 1.0 / (1.0 + age_seconds / tau));

        case DecayType::GAUSSIAN:
            return std::max(min_weight, std::exp(-std::pow(age_seconds / tau, 2)));

        case DecayType::POWER_LAW:
            return std::max(min_weight, std::pow(1.0 + age_seconds / tau, -alpha));

        default:
            return 1.0;
        }
    }

    /// Check if signal is stale
    bool is_stale(double age_seconds) const { return age_seconds > max_age; }

    /// Get age at which weight reaches threshold
    double age_at_weight(double target_weight) const {
        if (target_weight >= 1.0) return 0.0;
        if (target_weight <= min_weight) return max_age;

        double tau = half_life / std::log(2.0);

        switch (type) {
        case DecayType::EXPONENTIAL:
            return -tau * std::log(target_weight);

        case DecayType::LINEAR:
            return max_age * (1.0 - target_weight);

        case DecayType::STEP:
            return (target_weight > 0.5) ? 0.0 : max_age;

        case DecayType::HYPERBOLIC:
            return tau * (1.0 / target_weight - 1.0);

        default:
            return max_age;
        }
    }

    /// Create exponential decay config
    static DecayConfig exponential(double half_life_sec, double max_age_sec = 0) {
        DecayConfig config;
        config.type = DecayType::EXPONENTIAL;
        config.half_life = half_life_sec;
        config.max_age = max_age_sec > 0 ? max_age_sec : half_life_sec * 5;
        return config;
    }

    /// Create linear decay config
    static DecayConfig linear(double max_age_sec) {
        DecayConfig config;
        config.type = DecayType::LINEAR;
        config.max_age = max_age_sec;
        config.half_life = max_age_sec / 2;
        return config;
    }

    /// Create step decay config
    static DecayConfig step(double max_age_sec) {
        DecayConfig config;
        config.type = DecayType::STEP;
        config.max_age = max_age_sec;
        return config;
    }
};

//=============================================================================
// Signal with Decay
//=============================================================================

/// Signal value with decay tracking
struct DecayingSignal {
    std::string name;
    double raw_value = 0.0;     // Original signal value
    double decayed_value = 0.0; // Value after decay
    double decay_weight = 1.0;  // Current decay weight
    Timestamp generated_at;
    DecayConfig config;

    /// Update decayed value based on current time
    void update_decay() {
        double age = to_seconds(now() - generated_at);
        decay_weight = config.weight(age);
        decayed_value = raw_value * decay_weight;
    }

    /// Get current age in seconds
    double age_seconds() const { return to_seconds(now() - generated_at); }

    /// Check if stale
    bool is_stale() const { return config.is_stale(age_seconds()); }

    /// Get remaining useful life (seconds until stale)
    double remaining_life() const { return std::max(0.0, config.max_age - age_seconds()); }
};

//=============================================================================
// Decay Manager
//=============================================================================

/// Manages decay for multiple signals
class SignalDecayManager {
public:
    SignalDecayManager() = default;

    /// Set default decay config
    void set_default_config(const DecayConfig& config) { default_config_ = config; }

    /// Set decay config for specific signal
    void set_config(const std::string& signal_name, const DecayConfig& config) {
        configs_[signal_name] = config;
    }

    /// Get config for signal
    DecayConfig get_config(const std::string& signal_name) const {
        auto it = configs_.find(signal_name);
        if (it != configs_.end()) return it->second;
        return default_config_;
    }

    /// Record a new signal value
    void record(const std::string& signal_name, double value) {
        DecayingSignal sig;
        sig.name = signal_name;
        sig.raw_value = value;
        sig.generated_at = now();
        sig.config = get_config(signal_name);
        sig.decay_weight = 1.0;
        sig.decayed_value = value;

        signals_[signal_name] = sig;
    }

    /// Get current (decayed) signal value
    double get(const std::string& signal_name, double default_val = 0.0) {
        auto it = signals_.find(signal_name);
        if (it == signals_.end()) return default_val;

        it->second.update_decay();

        if (it->second.is_stale()) {
            return default_val;
        }

        return it->second.decayed_value;
    }

    /// Get raw (non-decayed) signal value
    double get_raw(const std::string& signal_name, double default_val = 0.0) const {
        auto it = signals_.find(signal_name);
        if (it == signals_.end()) return default_val;
        return it->second.raw_value;
    }

    /// Get decay weight for signal
    double get_weight(const std::string& signal_name) {
        auto it = signals_.find(signal_name);
        if (it == signals_.end()) return 0.0;

        it->second.update_decay();
        return it->second.decay_weight;
    }

    /// Get full signal info
    std::optional<DecayingSignal> get_signal(const std::string& signal_name) {
        auto it = signals_.find(signal_name);
        if (it == signals_.end()) return std::nullopt;

        it->second.update_decay();
        return it->second;
    }

    /// Check if signal exists and is not stale
    bool is_valid(const std::string& signal_name) {
        auto it = signals_.find(signal_name);
        if (it == signals_.end()) return false;

        it->second.update_decay();
        return !it->second.is_stale();
    }

    /// Get all non-stale signals
    std::vector<DecayingSignal> get_active_signals() {
        std::vector<DecayingSignal> result;

        for (auto& [name, sig] : signals_) {
            sig.update_decay();
            if (!sig.is_stale()) {
                result.push_back(sig);
            }
        }

        return result;
    }

    /// Get all signals with their current decay weights
    std::unordered_map<std::string, double> get_all_weights() {
        std::unordered_map<std::string, double> result;

        for (auto& [name, sig] : signals_) {
            sig.update_decay();
            result[name] = sig.decay_weight;
        }

        return result;
    }

    /// Remove stale signals
    size_t purge_stale() {
        size_t removed = 0;

        for (auto it = signals_.begin(); it != signals_.end();) {
            it->second.update_decay();
            if (it->second.is_stale()) {
                it = signals_.erase(it);
                removed++;
            } else {
                ++it;
            }
        }

        return removed;
    }

    /// Get statistics
    struct Stats {
        size_t total_signals = 0;
        size_t stale_signals = 0;
        double avg_decay_weight = 0.0;
        double avg_age_seconds = 0.0;
    };

    Stats get_stats() {
        Stats s;
        s.total_signals = signals_.size();

        double weight_sum = 0.0;
        double age_sum = 0.0;

        for (auto& [_, sig] : signals_) {
            sig.update_decay();

            if (sig.is_stale()) {
                s.stale_signals++;
            }

            weight_sum += sig.decay_weight;
            age_sum += sig.age_seconds();
        }

        if (s.total_signals > 0) {
            s.avg_decay_weight = weight_sum / s.total_signals;
            s.avg_age_seconds = age_sum / s.total_signals;
        }

        return s;
    }

    void clear() { signals_.clear(); }

private:
    DecayConfig default_config_;
    std::unordered_map<std::string, DecayConfig> configs_;
    std::unordered_map<std::string, DecayingSignal> signals_;
};

//=============================================================================
// Time-Weighted Signal Aggregator
//=============================================================================

/// Aggregates signal values over time with decay weighting
class TimeWeightedAggregator {
public:
    explicit TimeWeightedAggregator(const DecayConfig& config = DecayConfig::exponential(60))
        : config_(config) {}

    /// Add a new observation
    void add(double value) {
        Observation obs{value, now()};
        observations_.push_back(obs);

        // Remove very old observations
        clean_old();
    }

    /// Get time-weighted average
    double weighted_average() const {
        if (observations_.empty()) return 0.0;

        double weighted_sum = 0.0;
        double weight_sum = 0.0;

        Timestamp current = now();

        for (const auto& obs : observations_) {
            double age = to_seconds(current - obs.timestamp);
            double w = config_.weight(age);

            weighted_sum += obs.value * w;
            weight_sum += w;
        }

        return weight_sum > 0 ? weighted_sum / weight_sum : 0.0;
    }

    /// Get weighted sum
    double weighted_sum() const {
        double sum = 0.0;
        Timestamp current = now();

        for (const auto& obs : observations_) {
            double age = to_seconds(current - obs.timestamp);
            sum += obs.value * config_.weight(age);
        }

        return sum;
    }

    /// Get most recent value
    double latest() const {
        if (observations_.empty()) return 0.0;
        return observations_.back().value;
    }

    /// Get number of observations
    size_t size() const { return observations_.size(); }

    void clear() { observations_.clear(); }

private:
    struct Observation {
        double value;
        Timestamp timestamp;
    };

    void clean_old() {
        Timestamp current = now();

        observations_.erase(std::remove_if(observations_.begin(), observations_.end(),
                                           [this, current](const Observation& obs) {
                                               return config_.is_stale(
                                                   to_seconds(current - obs.timestamp));
                                           }),
                            observations_.end());
    }

    DecayConfig config_;
    std::vector<Observation> observations_;
};

} // namespace trading::signals

#endif // TRADING_SIGNALS_SIGNAL_DECAY_HPP
