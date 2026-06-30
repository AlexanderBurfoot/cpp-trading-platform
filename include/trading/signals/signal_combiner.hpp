#pragma once
/**
 * @file signal_combiner.hpp
 * @brief Alpha signal combination, weighting, and normalization
 * 
 * Combines multiple alpha signals into a unified trading signal:
 * - Multiple combination methods (linear, rank, ML-based)
 * - Signal normalization and standardization
 * - Dynamic weight adjustment
 * - Signal correlation analysis
 */

#ifndef TRADING_SIGNALS_SIGNAL_COMBINER_HPP
#define TRADING_SIGNALS_SIGNAL_COMBINER_HPP

#include "feature_hub.hpp"
#include <string>
#include <vector>
#include <unordered_map>
#include <cmath>
#include <algorithm>
#include <numeric>
#include <limits>

namespace trading::signals {

//=============================================================================
// Alpha Signal
//=============================================================================

/// Individual alpha signal
struct AlphaSignal {
    std::string name;
    double value = 0.0;      // Raw signal value
    double normalized = 0.0; // Normalized (-1 to 1 or z-score)
    double weight = 1.0;     // Signal weight
    double confidence = 1.0; // Signal confidence (0-1)
    Timestamp generated_at;

    double weighted_value() const { return normalized * weight * confidence; }
};

/// Combined signal output
struct CombinedSignal {
    double value = 0.0;      // Combined signal (-1 to 1 typically)
    double strength = 0.0;   // Absolute strength (0 to 1)
    double confidence = 0.0; // Overall confidence
    int direction = 0;       // -1, 0, 1

    std::vector<AlphaSignal> components;
    std::unordered_map<std::string, double> contributions; // Signal attribution

    Timestamp generated_at;
    uint64_t instrument_id = 0;

    bool is_buy() const { return direction > 0; }
    bool is_sell() const { return direction < 0; }
    bool is_neutral() const { return direction == 0; }
};

//=============================================================================
// Normalization Methods
//=============================================================================

enum class NormalizationMethod : uint8_t {
    NONE = 0,
    MIN_MAX = 1,    // Scale to [0, 1] or [-1, 1]
    Z_SCORE = 2,    // Standardize to mean=0, std=1
    RANK = 3,       // Cross-sectional rank (0 to 1)
    PERCENTILE = 4, // Historical percentile
    WINSORIZE = 5,  // Cap extreme values then normalize
    SIGMOID = 6,    // Sigmoid transformation
};

/// Statistics for normalization
struct NormalizationStats {
    double mean = 0.0;
    double std_dev = 1.0;
    double min_val = std::numeric_limits<double>::max();
    double max_val = std::numeric_limits<double>::lowest();
    size_t sample_count = 0;

    /// Online update using Welford's algorithm.
    /// m2_ carries the running sum of squared deviations across calls so we
    /// never have to reconstruct it from std_dev (which is lossy and off-by-one).
    void update(double value) {
        sample_count++;
        double delta = value - mean;
        mean += delta / sample_count;
        double delta2 = value - mean;
        m2_ += delta * delta2;
        std_dev = (sample_count > 1) ? std::sqrt(m2_ / (sample_count - 1)) : 0.0;

        min_val = std::min(min_val, value);
        max_val = std::max(max_val, value);
    }

private:
    double m2_ = 0.0; ///< Running sum of squared deviations (Welford accumulator).
};

/// Signal normalizer
class SignalNormalizer {
public:
    explicit SignalNormalizer(NormalizationMethod method = NormalizationMethod::Z_SCORE)
        : method_(method) {}

    void set_method(NormalizationMethod method) { method_ = method; }

    /// Update stats with new observation
    void update(const std::string& signal_name, double value) { stats_[signal_name].update(value); }

    /// Normalize a signal value
    double normalize(const std::string& signal_name, double value) const {
        auto it = stats_.find(signal_name);
        if (it == stats_.end()) return value;

        const auto& s = it->second;

        switch (method_) {
        case NormalizationMethod::NONE:
            return value;

        case NormalizationMethod::MIN_MAX:
            if (s.max_val > s.min_val) {
                return 2.0 * (value - s.min_val) / (s.max_val - s.min_val) - 1.0;
            }
            return 0.0;

        case NormalizationMethod::Z_SCORE:
            if (s.std_dev > 0) {
                return (value - s.mean) / s.std_dev;
            }
            return 0.0;

        case NormalizationMethod::WINSORIZE: {
            // Winsorize at 3 std devs then z-score
            double winsorized = value;
            if (s.std_dev > 0) {
                double lower = s.mean - 3.0 * s.std_dev;
                double upper = s.mean + 3.0 * s.std_dev;
                winsorized = std::clamp(value, lower, upper);
                return (winsorized - s.mean) / s.std_dev;
            }
            return 0.0;
        }

        case NormalizationMethod::SIGMOID:
            return 2.0 / (1.0 + std::exp(-value)) - 1.0;

        default:
            return value;
        }
    }

    /// Cross-sectional rank normalization
    static std::vector<double> rank_normalize(const std::vector<double>& values) {
        size_t n = values.size();
        if (n == 0) return {};

        // Create indices sorted by value
        std::vector<size_t> indices(n);
        std::iota(indices.begin(), indices.end(), 0);
        std::sort(indices.begin(), indices.end(),
                  [&values](size_t i, size_t j) { return values[i] < values[j]; });

        // Assign ranks (0 to 1)
        std::vector<double> ranks(n);
        for (size_t i = 0; i < n; i++) {
            ranks[indices[i]] = static_cast<double>(i) / (n - 1);
        }

        // Center at 0 (-0.5 to 0.5)
        for (double& r : ranks) {
            r = 2.0 * r - 1.0;
        }

        return ranks;
    }

    void clear() { stats_.clear(); }

private:
    NormalizationMethod method_;
    std::unordered_map<std::string, NormalizationStats> stats_;
};

//=============================================================================
// Combination Methods
//=============================================================================

enum class CombinationMethod : uint8_t {
    EQUAL_WEIGHT = 0,  // Simple average
    WEIGHTED = 1,      // Weighted average
    RANK_WEIGHTED = 2, // Weight by rank
    IC_WEIGHTED = 3,   // Weight by information coefficient
    RIDGE = 4,         // Ridge regression weights
    MAX_SIGNAL = 5,    // Take strongest signal
    VOTE = 6,          // Voting (direction consensus)
};

//=============================================================================
// Signal Weight Configuration
//=============================================================================

struct SignalWeightConfig {
    std::string signal_name;
    double base_weight = 1.0;
    double min_weight = 0.0;
    double max_weight = 10.0;
    bool enabled = true;

    // Dynamic weight adjustment
    double decay_rate = 0.0; // Weight decay per period
    double ic_scaling = 0.0; // Scale weight by IC
};

//=============================================================================
// Signal Combiner
//=============================================================================

class SignalCombiner {
public:
    SignalCombiner() = default;

    /// Set combination method
    void set_method(CombinationMethod method) { method_ = method; }

    /// Set normalization method
    void set_normalization(NormalizationMethod method) { normalizer_.set_method(method); }

    /// Register a signal with weight
    void register_signal(const std::string& name, double weight = 1.0) {
        SignalWeightConfig config;
        config.signal_name = name;
        config.base_weight = weight;
        weights_[name] = config;
    }

    /// Set signal weight
    void set_weight(const std::string& name, double weight) {
        auto it = weights_.find(name);
        if (it != weights_.end()) {
            it->second.base_weight = weight;
        } else {
            register_signal(name, weight);
        }
    }

    /// Enable/disable signal
    void set_enabled(const std::string& name, bool enabled) {
        auto it = weights_.find(name);
        if (it != weights_.end()) {
            it->second.enabled = enabled;
        }
    }

    /// Combine signals
    CombinedSignal combine(uint64_t instrument_id,
                           const std::unordered_map<std::string, double>& raw_signals) {
        CombinedSignal result;
        result.instrument_id = instrument_id;
        result.generated_at = now();

        // Build normalized signals
        std::vector<AlphaSignal> signals;
        double total_weight = 0.0;

        for (const auto& [name, value] : raw_signals) {
            auto wit = weights_.find(name);
            if (wit == weights_.end() || !wit->second.enabled) continue;

            // Update normalizer
            normalizer_.update(name, value);

            AlphaSignal sig;
            sig.name = name;
            sig.value = value;
            sig.normalized = normalizer_.normalize(name, value);
            sig.weight = wit->second.base_weight;
            sig.confidence = 1.0;
            sig.generated_at = result.generated_at;

            signals.push_back(sig);
            total_weight += sig.weight;
        }

        if (signals.empty()) {
            return result;
        }

        // Combine based on method
        switch (method_) {
        case CombinationMethod::EQUAL_WEIGHT:
            result = combine_equal_weight(signals);
            break;
        case CombinationMethod::WEIGHTED:
            result = combine_weighted(signals, total_weight);
            break;
        case CombinationMethod::MAX_SIGNAL:
            result = combine_max_signal(signals);
            break;
        case CombinationMethod::VOTE:
            result = combine_vote(signals);
            break;
        default:
            result = combine_weighted(signals, total_weight);
            break;
        }

        result.instrument_id = instrument_id;
        result.generated_at = now();
        result.components = signals;

        // Calculate contributions
        for (const auto& sig : signals) {
            if (std::abs(result.value) > 1e-9) {
                result.contributions[sig.name] = sig.weighted_value() / result.value;
            }
        }

        return result;
    }

    /// Combine signals from FeatureHub
    CombinedSignal combine_from_hub(uint64_t instrument_id, const FeatureHub& hub,
                                    const std::vector<std::string>& signal_names) {
        std::unordered_map<std::string, double> raw_signals;

        for (const auto& name : signal_names) {
            auto feature = hub.get(name, instrument_id);
            if (feature && feature->is_valid) {
                raw_signals[name] = feature->as_scalar();
            }
        }

        return combine(instrument_id, raw_signals);
    }

    /// Cross-sectional combination (same signal, multiple instruments)
    std::unordered_map<uint64_t, double>
    cross_sectional_rank(const std::string& signal_name,
                         const std::unordered_map<uint64_t, double>& values) {
        std::vector<uint64_t> instruments;
        std::vector<double> raw_values;

        for (const auto& [inst_id, value] : values) {
            instruments.push_back(inst_id);
            raw_values.push_back(value);
        }

        auto ranked = SignalNormalizer::rank_normalize(raw_values);

        std::unordered_map<uint64_t, double> result;
        for (size_t i = 0; i < instruments.size(); i++) {
            result[instruments[i]] = ranked[i];
        }

        return result;
    }

    /// Get current weights
    std::unordered_map<std::string, double> get_weights() const {
        std::unordered_map<std::string, double> result;
        for (const auto& [name, config] : weights_) {
            if (config.enabled) {
                result[name] = config.base_weight;
            }
        }
        return result;
    }

    /// Update weights from IC (information coefficient)
    void update_weights_from_ic(const std::unordered_map<std::string, double>& ic_values,
                                double scaling = 1.0) {
        for (const auto& [name, ic] : ic_values) {
            auto it = weights_.find(name);
            if (it != weights_.end() && it->second.ic_scaling > 0) {
                double new_weight = it->second.base_weight * (1.0 + ic * scaling);
                new_weight = std::clamp(new_weight, it->second.min_weight, it->second.max_weight);
                it->second.base_weight = new_weight;
            }
        }
    }

private:
    CombinedSignal combine_equal_weight(const std::vector<AlphaSignal>& signals) {
        CombinedSignal result;
        double sum = 0.0;

        for (const auto& sig : signals) {
            sum += sig.normalized;
        }

        result.value = sum / signals.size();
        result.strength = std::abs(result.value);
        result.direction = (result.value > threshold_) ? 1 : (result.value < -threshold_) ? -1 : 0;
        result.confidence = 1.0;

        return result;
    }

    CombinedSignal combine_weighted(const std::vector<AlphaSignal>& signals, double total_weight) {
        CombinedSignal result;
        double weighted_sum = 0.0;
        double conf_sum = 0.0;

        for (const auto& sig : signals) {
            weighted_sum += sig.weighted_value();
            conf_sum += sig.confidence * sig.weight;
        }

        if (total_weight > 0) {
            result.value = weighted_sum / total_weight;
            result.confidence = conf_sum / total_weight;
        }

        result.strength = std::abs(result.value);
        result.direction = (result.value > threshold_) ? 1 : (result.value < -threshold_) ? -1 : 0;

        return result;
    }

    CombinedSignal combine_max_signal(const std::vector<AlphaSignal>& signals) {
        CombinedSignal result;
        double max_abs = 0.0;

        for (const auto& sig : signals) {
            if (std::abs(sig.normalized) > max_abs) {
                max_abs = std::abs(sig.normalized);
                result.value = sig.normalized;
                result.confidence = sig.confidence;
            }
        }

        result.strength = max_abs;
        result.direction = (result.value > threshold_) ? 1 : (result.value < -threshold_) ? -1 : 0;

        return result;
    }

    CombinedSignal combine_vote(const std::vector<AlphaSignal>& signals) {
        CombinedSignal result;
        int votes_up = 0, votes_down = 0;

        for (const auto& sig : signals) {
            if (sig.normalized > threshold_)
                votes_up++;
            else if (sig.normalized < -threshold_)
                votes_down++;
        }

        int total_votes = votes_up + votes_down;
        if (total_votes > 0) {
            result.value = static_cast<double>(votes_up - votes_down) / signals.size();
            result.confidence = static_cast<double>(total_votes) / signals.size();
        }

        result.strength = std::abs(result.value);
        result.direction = (votes_up > votes_down) ? 1 : (votes_down > votes_up) ? -1 : 0;

        return result;
    }

    CombinationMethod method_ = CombinationMethod::WEIGHTED;
    SignalNormalizer normalizer_;
    std::unordered_map<std::string, SignalWeightConfig> weights_;
    double threshold_ = 0.0; // Threshold for direction
};

} // namespace trading::signals

#endif // TRADING_SIGNALS_SIGNAL_COMBINER_HPP
