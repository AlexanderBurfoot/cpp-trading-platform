#pragma once
/**
 * @file feature_hub.hpp
 * @brief Central feature store with versioning and retrieval
 * 
 * The Feature Hub is the central repository for all computed features:
 * - Type-safe feature storage with metadata
 * - Feature versioning for A/B testing
 * - Timestamp tracking for staleness detection
 * - Subscription model for feature updates
 */

#ifndef TRADING_SIGNALS_FEATURE_HUB_HPP
#define TRADING_SIGNALS_FEATURE_HUB_HPP

#include <string>
#include <vector>
#include <unordered_map>
#include <chrono>
#include <optional>
#include <functional>
#include <memory>
#include <atomic>
#include <mutex>
#include <variant>
#include <cmath>
#include <set>

namespace trading::signals {

//=============================================================================
// Time Utilities
//=============================================================================

using Timestamp = std::chrono::steady_clock::time_point;
using Duration = std::chrono::steady_clock::duration;

inline Timestamp now() {
    return std::chrono::steady_clock::now();
}

inline double to_seconds(Duration d) {
    return std::chrono::duration<double>(d).count();
}

inline double to_millis(Duration d) {
    return std::chrono::duration<double, std::milli>(d).count();
}

//=============================================================================
// Feature Types
//=============================================================================

/// Feature data types
enum class FeatureType : uint8_t {
    SCALAR = 0,      // Single double value
    VECTOR = 1,      // Vector of doubles
    CATEGORICAL = 2, // Integer category
    BOOLEAN = 3,     // True/false
    STRING = 4,      // Text value
};

/// Feature value variant
using FeatureValue = std::variant<double,              // SCALAR
                                  std::vector<double>, // VECTOR
                                  int64_t,             // CATEGORICAL
                                  bool,                // BOOLEAN
                                  std::string          // STRING
                                  >;

/// Feature category/domain
enum class FeatureCategory : uint8_t {
    PRICE = 0,           // Price-derived (returns, momentum)
    VOLUME = 1,          // Volume-derived
    VOLATILITY = 2,      // Volatility measures
    MICROSTRUCTURE = 3,  // Order book, spread
    FUNDAMENTAL = 4,     // Fundamental ratios
    SENTIMENT = 5,       // News, social
    TECHNICAL = 6,       // Technical indicators
    CROSS_SECTIONAL = 7, // Relative to universe
    MACRO = 8,           // Macro factors
    CUSTOM = 9,          // User-defined
};

//=============================================================================
// Feature Metadata
//=============================================================================

/// Complete feature definition
struct FeatureDefinition {
    std::string name;
    std::string description;
    FeatureType type = FeatureType::SCALAR;
    FeatureCategory category = FeatureCategory::CUSTOM;

    // Computation metadata
    std::vector<std::string> dependencies; // Other features required
    Duration computation_window{0};        // Lookback period
    Duration update_frequency{0};          // Expected update rate

    // Normalization
    bool is_normalized = false;
    double min_value = -1e18;
    double max_value = 1e18;
    double default_value = 0.0;

    // Versioning
    uint32_t version = 1;
    std::string version_tag;

    // Quality
    double min_quality = 0.0; // Minimum quality threshold
    bool required = false;    // Is this feature required for trading
};

//=============================================================================
// Feature Instance
//=============================================================================

/// Single feature value with metadata
struct Feature {
    std::string name;
    FeatureValue value;
    FeatureType type = FeatureType::SCALAR;

    Timestamp computed_at;
    Timestamp data_as_of;         // Market data timestamp
    Duration computation_time{0}; // How long to compute

    double quality = 1.0; // 0-1 quality score
    bool is_valid = true;
    uint64_t sequence = 0;
    uint32_t version = 1;

    // Convenience accessors
    double as_scalar() const {
        if (auto* v = std::get_if<double>(&value)) return *v;
        return std::nan("");
    }

    const std::vector<double>& as_vector() const {
        static std::vector<double> empty;
        if (auto* v = std::get_if<std::vector<double>>(&value)) return *v;
        return empty;
    }

    int64_t as_categorical() const {
        if (auto* v = std::get_if<int64_t>(&value)) return *v;
        return -1;
    }

    bool as_boolean() const {
        if (auto* v = std::get_if<bool>(&value)) return *v;
        return false;
    }

    const std::string& as_string() const {
        static std::string empty;
        if (auto* v = std::get_if<std::string>(&value)) return *v;
        return empty;
    }

    // Staleness check
    bool is_stale(Duration max_age) const { return (now() - computed_at) > max_age; }

    double age_seconds() const { return to_seconds(now() - computed_at); }
};

//=============================================================================
// Feature Key
//=============================================================================

/// Unique feature identifier (name + instrument + version)
struct FeatureKey {
    std::string feature_name;
    uint64_t instrument_id = 0; // 0 = global/cross-sectional
    uint32_t version = 1;

    bool operator==(const FeatureKey& other) const {
        return feature_name == other.feature_name && instrument_id == other.instrument_id &&
               version == other.version;
    }

    std::string to_string() const {
        return feature_name + ":" + std::to_string(instrument_id) + ":v" + std::to_string(version);
    }
};

struct FeatureKeyHash {
    size_t operator()(const FeatureKey& k) const {
        size_t h1 = std::hash<std::string>{}(k.feature_name);
        size_t h2 = std::hash<uint64_t>{}(k.instrument_id);
        size_t h3 = std::hash<uint32_t>{}(k.version);
        return h1 ^ (h2 << 1) ^ (h3 << 2);
    }
};

//=============================================================================
// Feature Hub
//=============================================================================

class FeatureHub {
public:
    using UpdateCallback = std::function<void(const FeatureKey&, const Feature&)>;
    using FeatureFilter = std::function<bool(const Feature&)>;

    FeatureHub() = default;

    //=========================================================================
    // Feature Registration
    //=========================================================================

    /// Register a feature definition
    void register_feature(const FeatureDefinition& def) {
        std::lock_guard<std::mutex> lock(mutex_);
        definitions_[def.name] = def;
    }

    /// Get feature definition
    std::optional<FeatureDefinition> get_definition(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = definitions_.find(name);
        if (it != definitions_.end()) return it->second;
        return std::nullopt;
    }

    /// List all registered features
    std::vector<std::string> list_features() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::string> result;
        result.reserve(definitions_.size());
        for (const auto& [name, _] : definitions_) {
            result.push_back(name);
        }
        return result;
    }

    //=========================================================================
    // Feature Storage
    //=========================================================================

    /// Store a feature value
    void put(const FeatureKey& key, Feature feature) {
        feature.sequence = ++sequence_;

        {
            std::lock_guard<std::mutex> lock(mutex_);
            features_[key] = feature;

            // Update by-instrument index
            by_instrument_[key.instrument_id].insert(key.feature_name);

            // Update by-name index
            by_name_[key.feature_name].insert(key.instrument_id);
        }

        // Notify subscribers (outside lock)
        notify_update(key, feature);

        stats_.updates++;
    }

    /// Store scalar feature (convenience)
    void put_scalar(const std::string& name, uint64_t instrument_id, double value,
                    double quality = 1.0) {
        Feature f;
        f.name = name;
        f.value = value;
        f.type = FeatureType::SCALAR;
        f.computed_at = now();
        f.data_as_of = now();
        f.quality = quality;
        f.is_valid = !std::isnan(value);

        put({name, instrument_id, 1}, std::move(f));
    }

    /// Store vector feature
    void put_vector(const std::string& name, uint64_t instrument_id, std::vector<double> values,
                    double quality = 1.0) {
        Feature f;
        f.name = name;
        f.value = std::move(values);
        f.type = FeatureType::VECTOR;
        f.computed_at = now();
        f.data_as_of = now();
        f.quality = quality;
        f.is_valid = true;

        put({name, instrument_id, 1}, std::move(f));
    }

    //=========================================================================
    // Feature Retrieval
    //=========================================================================

    /// Get a specific feature
    std::optional<Feature> get(const FeatureKey& key) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = features_.find(key);
        if (it != features_.end()) {
            stats_.reads++;
            return it->second;
        }
        stats_.misses++;
        return std::nullopt;
    }

    /// Get feature with default version
    std::optional<Feature> get(const std::string& name, uint64_t instrument_id) const {
        return get({name, instrument_id, 1});
    }

    /// Get scalar value directly
    double get_scalar(const std::string& name, uint64_t instrument_id,
                      double default_val = std::nan("")) const {
        auto f = get(name, instrument_id);
        if (f && f->is_valid) return f->as_scalar();
        return default_val;
    }

    /// Get all features for an instrument
    std::vector<Feature> get_instrument_features(uint64_t instrument_id) const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<Feature> result;

        auto it = by_instrument_.find(instrument_id);
        if (it != by_instrument_.end()) {
            for (const auto& name : it->second) {
                FeatureKey key{name, instrument_id, 1};
                auto fit = features_.find(key);
                if (fit != features_.end()) {
                    result.push_back(fit->second);
                }
            }
        }
        return result;
    }

    /// Get feature across all instruments
    std::unordered_map<uint64_t, Feature> get_cross_sectional(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::unordered_map<uint64_t, Feature> result;

        auto it = by_name_.find(name);
        if (it != by_name_.end()) {
            for (uint64_t inst_id : it->second) {
                FeatureKey key{name, inst_id, 1};
                auto fit = features_.find(key);
                if (fit != features_.end()) {
                    result[inst_id] = fit->second;
                }
            }
        }
        return result;
    }

    /// Get multiple features for instrument
    std::unordered_map<std::string, Feature>
    get_features(uint64_t instrument_id, const std::vector<std::string>& names) const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::unordered_map<std::string, Feature> result;

        for (const auto& name : names) {
            FeatureKey key{name, instrument_id, 1};
            auto it = features_.find(key);
            if (it != features_.end()) {
                result[name] = it->second;
            }
        }
        return result;
    }

    //=========================================================================
    // Feature Filtering
    //=========================================================================

    /// Get features matching filter
    std::vector<Feature> filter(FeatureFilter predicate) const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<Feature> result;

        for (const auto& [_, feature] : features_) {
            if (predicate(feature)) {
                result.push_back(feature);
            }
        }
        return result;
    }

    /// Get non-stale features
    std::vector<Feature> get_fresh(Duration max_age) const {
        return filter([max_age](const Feature& f) { return !f.is_stale(max_age) && f.is_valid; });
    }

    /// Get high-quality features
    std::vector<Feature> get_high_quality(double min_quality) const {
        return filter(
            [min_quality](const Feature& f) { return f.quality >= min_quality && f.is_valid; });
    }

    //=========================================================================
    // Subscriptions
    //=========================================================================

    /// Subscribe to all feature updates
    void subscribe(UpdateCallback callback) {
        std::lock_guard<std::mutex> lock(mutex_);
        global_callbacks_.push_back(std::move(callback));
    }

    /// Subscribe to specific feature
    void subscribe(const std::string& feature_name, UpdateCallback callback) {
        std::lock_guard<std::mutex> lock(mutex_);
        feature_callbacks_[feature_name].push_back(std::move(callback));
    }

    /// Subscribe to instrument
    void subscribe_instrument(uint64_t instrument_id, UpdateCallback callback) {
        std::lock_guard<std::mutex> lock(mutex_);
        instrument_callbacks_[instrument_id].push_back(std::move(callback));
    }

    //=========================================================================
    // Staleness & Quality
    //=========================================================================

    /// Check if feature is stale
    bool is_stale(const FeatureKey& key, Duration max_age) const {
        auto f = get(key);
        return !f || f->is_stale(max_age);
    }

    /// Get stale features
    std::vector<FeatureKey> get_stale_keys(Duration max_age) const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<FeatureKey> result;

        for (const auto& [key, feature] : features_) {
            if (feature.is_stale(max_age)) {
                result.push_back(key);
            }
        }
        return result;
    }

    /// Invalidate a feature
    void invalidate(const FeatureKey& key) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = features_.find(key);
        if (it != features_.end()) {
            it->second.is_valid = false;
        }
    }

    /// Remove stale features
    size_t purge_stale(Duration max_age) {
        std::lock_guard<std::mutex> lock(mutex_);
        size_t removed = 0;

        for (auto it = features_.begin(); it != features_.end();) {
            if (it->second.is_stale(max_age)) {
                by_instrument_[it->first.instrument_id].erase(it->first.feature_name);
                by_name_[it->first.feature_name].erase(it->first.instrument_id);
                it = features_.erase(it);
                removed++;
            } else {
                ++it;
            }
        }
        return removed;
    }

    //=========================================================================
    // Statistics
    //=========================================================================

    struct Stats {
        mutable std::atomic<uint64_t> updates{0};
        mutable std::atomic<uint64_t> reads{0};
        mutable std::atomic<uint64_t> misses{0};

        double hit_rate() const {
            uint64_t total = reads + misses;
            return total > 0 ? static_cast<double>(reads) / total : 0.0;
        }
    };

    const Stats& stats() const { return stats_; }

    size_t size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return features_.size();
    }

    size_t num_instruments() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return by_instrument_.size();
    }

    size_t num_feature_types() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return definitions_.size();
    }

    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        features_.clear();
        by_instrument_.clear();
        by_name_.clear();
    }

private:
    void notify_update(const FeatureKey& key, const Feature& feature) {
        std::vector<UpdateCallback> callbacks_to_call;

        {
            std::lock_guard<std::mutex> lock(mutex_);

            // Global callbacks
            callbacks_to_call.insert(callbacks_to_call.end(), global_callbacks_.begin(),
                                     global_callbacks_.end());

            // Feature-specific
            auto fit = feature_callbacks_.find(key.feature_name);
            if (fit != feature_callbacks_.end()) {
                callbacks_to_call.insert(callbacks_to_call.end(), fit->second.begin(),
                                         fit->second.end());
            }

            // Instrument-specific
            auto iit = instrument_callbacks_.find(key.instrument_id);
            if (iit != instrument_callbacks_.end()) {
                callbacks_to_call.insert(callbacks_to_call.end(), iit->second.begin(),
                                         iit->second.end());
            }
        }

        for (const auto& cb : callbacks_to_call) {
            cb(key, feature);
        }
    }

    mutable std::mutex mutex_;

    // Feature definitions
    std::unordered_map<std::string, FeatureDefinition> definitions_;

    // Feature storage
    std::unordered_map<FeatureKey, Feature, FeatureKeyHash> features_;

    // Indices
    std::unordered_map<uint64_t, std::set<std::string>> by_instrument_;
    std::unordered_map<std::string, std::set<uint64_t>> by_name_;

    // Subscriptions
    std::vector<UpdateCallback> global_callbacks_;
    std::unordered_map<std::string, std::vector<UpdateCallback>> feature_callbacks_;
    std::unordered_map<uint64_t, std::vector<UpdateCallback>> instrument_callbacks_;

    std::atomic<uint64_t> sequence_{0};
    Stats stats_;
};

} // namespace trading::signals

#endif // TRADING_SIGNALS_FEATURE_HUB_HPP
