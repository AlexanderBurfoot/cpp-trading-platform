#pragma once
/**
 * @file feature_flags.hpp
 * @brief Feature flag system for gradual rollout and kill switches
 * 
 * Provides feature toggles for:
 * - Kill switches for instant disable
 * - Gradual rollout (percentage-based)
 * - A/B testing support
 * - Instrument/strategy-level overrides
 */

#ifndef TRADING_CONFIG_FEATURE_FLAGS_HPP
#define TRADING_CONFIG_FEATURE_FLAGS_HPP

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <functional>
#include <mutex>
#include <chrono>
#include <random>
#include <optional>

namespace trading::config {

//=============================================================================
// Flag Types
//=============================================================================

/// Type of feature flag
enum class FlagType : uint8_t {
    BOOLEAN = 0,     // Simple on/off
    PERCENTAGE = 1,  // Gradual rollout (0-100%)
    ALLOWLIST = 2,   // Only enabled for specific IDs
    BLOCKLIST = 3,   // Disabled for specific IDs
    KILL_SWITCH = 4, // Emergency disable (highest priority)
};

/// Flag state
enum class FlagState : uint8_t {
    OFF = 0,
    ON = 1,
    PARTIAL = 2, // Percentage or list-based
};

//=============================================================================
// Feature Flag Definition
//=============================================================================

/// Complete feature flag definition
struct FeatureFlag {
    std::string name;
    std::string description;
    FlagType type = FlagType::BOOLEAN;
    FlagState state = FlagState::OFF;

    // For percentage rollout
    double percentage = 0.0; // 0-100

    // For allow/block lists
    std::unordered_set<uint64_t> id_list;
    std::unordered_set<std::string> string_list;

    // Metadata
    std::string owner;    // Who owns this flag
    std::string category; // e.g., "execution", "risk", "ui"
    std::chrono::system_clock::time_point created_at;
    std::chrono::system_clock::time_point updated_at;
    std::chrono::system_clock::time_point expires_at; // Optional expiry

    // Statistics
    uint64_t check_count = 0;
    uint64_t enabled_count = 0;

    /// Check if flag is globally enabled (ignoring ID)
    bool is_globally_enabled() const {
        if (type == FlagType::KILL_SWITCH) return state == FlagState::ON;
        if (type == FlagType::BOOLEAN) return state == FlagState::ON;
        return false;
    }

    /// Check if flag is globally disabled
    bool is_globally_disabled() const {
        if (type == FlagType::KILL_SWITCH) return state == FlagState::OFF;
        return state == FlagState::OFF && type == FlagType::BOOLEAN;
    }

    /// Check if expired
    bool is_expired() const {
        if (expires_at == std::chrono::system_clock::time_point{}) return false;
        return std::chrono::system_clock::now() > expires_at;
    }
};

//=============================================================================
// Feature Flag Manager
//=============================================================================

class FeatureFlagManager {
public:
    using ChangeCallback = std::function<void(const std::string&, bool, bool)>;

    FeatureFlagManager() : rng_(std::random_device{}()) {}

    //=========================================================================
    // Flag Registration
    //=========================================================================

    /// Register a boolean flag
    void register_flag(const std::string& name, bool default_enabled = false,
                       const std::string& description = "") {
        std::lock_guard<std::mutex> lock(mutex_);

        FeatureFlag flag;
        flag.name = name;
        flag.description = description;
        flag.type = FlagType::BOOLEAN;
        flag.state = default_enabled ? FlagState::ON : FlagState::OFF;
        flag.created_at = std::chrono::system_clock::now();
        flag.updated_at = flag.created_at;

        flags_[name] = flag;
    }

    /// Register a percentage rollout flag
    void register_percentage_flag(const std::string& name, double percentage,
                                  const std::string& description = "") {
        std::lock_guard<std::mutex> lock(mutex_);

        FeatureFlag flag;
        flag.name = name;
        flag.description = description;
        flag.type = FlagType::PERCENTAGE;
        flag.state = FlagState::PARTIAL;
        flag.percentage = percentage;
        flag.created_at = std::chrono::system_clock::now();
        flag.updated_at = flag.created_at;

        flags_[name] = flag;
    }

    /// Register a kill switch
    void register_kill_switch(const std::string& name, const std::string& description = "") {
        std::lock_guard<std::mutex> lock(mutex_);

        FeatureFlag flag;
        flag.name = name;
        flag.description = description;
        flag.type = FlagType::KILL_SWITCH;
        flag.state = FlagState::ON; // Kill switches default to ON (feature enabled)
        flag.created_at = std::chrono::system_clock::now();
        flag.updated_at = flag.created_at;

        flags_[name] = flag;
    }

    //=========================================================================
    // Flag Checking
    //=========================================================================

    /// Check if flag is enabled (simple check)
    bool is_enabled(const std::string& name) {
        std::lock_guard<std::mutex> lock(mutex_);

        auto it = flags_.find(name);
        if (it == flags_.end()) return false;

        auto& flag = it->second;
        flag.check_count++;

        // Check expiry
        if (flag.is_expired()) return false;

        bool enabled = false;
        switch (flag.type) {
        case FlagType::BOOLEAN:
        case FlagType::KILL_SWITCH:
            enabled = flag.state == FlagState::ON;
            break;
        case FlagType::PERCENTAGE:
            enabled = check_percentage(flag.percentage);
            break;
        default:
            enabled = false;
        }

        if (enabled) flag.enabled_count++;
        return enabled;
    }

    /// Check if flag is enabled for specific ID
    bool is_enabled_for(const std::string& name, uint64_t id) {
        std::lock_guard<std::mutex> lock(mutex_);

        auto it = flags_.find(name);
        if (it == flags_.end()) return false;

        auto& flag = it->second;
        flag.check_count++;

        if (flag.is_expired()) return false;

        bool enabled = false;
        switch (flag.type) {
        case FlagType::BOOLEAN:
        case FlagType::KILL_SWITCH:
            enabled = flag.state == FlagState::ON;
            break;
        case FlagType::PERCENTAGE:
            // Use ID for consistent hashing
            enabled = check_percentage_for_id(flag.percentage, name, id);
            break;
        case FlagType::ALLOWLIST:
            enabled = flag.id_list.count(id) > 0;
            break;
        case FlagType::BLOCKLIST:
            enabled = flag.id_list.count(id) == 0;
            break;
        }

        if (enabled) flag.enabled_count++;
        return enabled;
    }

    /// Check if flag is enabled for string key
    bool is_enabled_for(const std::string& name, const std::string& key) {
        std::lock_guard<std::mutex> lock(mutex_);

        auto it = flags_.find(name);
        if (it == flags_.end()) return false;

        auto& flag = it->second;
        flag.check_count++;

        if (flag.is_expired()) return false;

        bool enabled = false;
        switch (flag.type) {
        case FlagType::BOOLEAN:
        case FlagType::KILL_SWITCH:
            enabled = flag.state == FlagState::ON;
            break;
        case FlagType::ALLOWLIST:
            enabled = flag.string_list.count(key) > 0;
            break;
        case FlagType::BLOCKLIST:
            enabled = flag.string_list.count(key) == 0;
            break;
        default:
            enabled = flag.state == FlagState::ON;
        }

        if (enabled) flag.enabled_count++;
        return enabled;
    }

    //=========================================================================
    // Flag Control
    //=========================================================================

    /// Enable flag
    bool enable(const std::string& name) { return set_state(name, FlagState::ON); }

    /// Disable flag
    bool disable(const std::string& name) { return set_state(name, FlagState::OFF); }

    /// Toggle flag
    bool toggle(const std::string& name) {
        std::lock_guard<std::mutex> lock(mutex_);

        auto it = flags_.find(name);
        if (it == flags_.end()) return false;

        auto& flag = it->second;
        bool old_state = flag.state == FlagState::ON;
        flag.state = old_state ? FlagState::OFF : FlagState::ON;
        flag.updated_at = std::chrono::system_clock::now();

        notify_change(name, old_state, !old_state);
        return true;
    }

    /// Set percentage for rollout
    bool set_percentage(const std::string& name, double percentage) {
        std::lock_guard<std::mutex> lock(mutex_);

        auto it = flags_.find(name);
        if (it == flags_.end()) return false;

        it->second.percentage = std::clamp(percentage, 0.0, 100.0);
        it->second.state = FlagState::PARTIAL;
        it->second.updated_at = std::chrono::system_clock::now();
        return true;
    }

    /// Add ID to list
    bool add_to_list(const std::string& name, uint64_t id) {
        std::lock_guard<std::mutex> lock(mutex_);

        auto it = flags_.find(name);
        if (it == flags_.end()) return false;

        it->second.id_list.insert(id);
        it->second.updated_at = std::chrono::system_clock::now();
        return true;
    }

    /// Remove ID from list
    bool remove_from_list(const std::string& name, uint64_t id) {
        std::lock_guard<std::mutex> lock(mutex_);

        auto it = flags_.find(name);
        if (it == flags_.end()) return false;

        it->second.id_list.erase(id);
        it->second.updated_at = std::chrono::system_clock::now();
        return true;
    }

    /// Trigger kill switch (disable feature)
    bool trigger_kill_switch(const std::string& name) {
        std::lock_guard<std::mutex> lock(mutex_);

        auto it = flags_.find(name);
        if (it == flags_.end() || it->second.type != FlagType::KILL_SWITCH) {
            return false;
        }

        bool was_enabled = it->second.state == FlagState::ON;
        it->second.state = FlagState::OFF;
        it->second.updated_at = std::chrono::system_clock::now();

        if (was_enabled) {
            notify_change(name, true, false);
        }
        return true;
    }

    /// Reset kill switch (re-enable feature)
    bool reset_kill_switch(const std::string& name) {
        std::lock_guard<std::mutex> lock(mutex_);

        auto it = flags_.find(name);
        if (it == flags_.end() || it->second.type != FlagType::KILL_SWITCH) {
            return false;
        }

        bool was_disabled = it->second.state == FlagState::OFF;
        it->second.state = FlagState::ON;
        it->second.updated_at = std::chrono::system_clock::now();

        if (was_disabled) {
            notify_change(name, false, true);
        }
        return true;
    }

    //=========================================================================
    // Query
    //=========================================================================

    /// Get flag info
    std::optional<FeatureFlag> get_flag(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = flags_.find(name);
        if (it != flags_.end()) return it->second;
        return std::nullopt;
    }

    /// List all flags
    std::vector<std::string> list_flags() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::string> result;
        result.reserve(flags_.size());
        for (const auto& [name, _] : flags_) {
            result.push_back(name);
        }
        return result;
    }

    /// List enabled flags
    std::vector<std::string> list_enabled() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::string> result;
        for (const auto& [name, flag] : flags_) {
            if (flag.state == FlagState::ON) {
                result.push_back(name);
            }
        }
        return result;
    }

    /// List kill switches
    std::vector<std::string> list_kill_switches() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::string> result;
        for (const auto& [name, flag] : flags_) {
            if (flag.type == FlagType::KILL_SWITCH) {
                result.push_back(name);
            }
        }
        return result;
    }

    /// Check if flag exists
    bool exists(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return flags_.find(name) != flags_.end();
    }

    //=========================================================================
    // Subscriptions
    //=========================================================================

    /// Subscribe to flag changes
    void subscribe(ChangeCallback callback) {
        std::lock_guard<std::mutex> lock(mutex_);
        callbacks_.push_back(std::move(callback));
    }

    //=========================================================================
    // Statistics
    //=========================================================================

    struct FlagStats {
        std::string name;
        uint64_t check_count = 0;
        uint64_t enabled_count = 0;
        double enabled_ratio = 0.0;
    };

    FlagStats get_stats(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mutex_);

        FlagStats stats;
        auto it = flags_.find(name);
        if (it != flags_.end()) {
            stats.name = name;
            stats.check_count = it->second.check_count;
            stats.enabled_count = it->second.enabled_count;
            stats.enabled_ratio = stats.check_count > 0
                                      ? static_cast<double>(stats.enabled_count) / stats.check_count
                                      : 0.0;
        }
        return stats;
    }

    size_t size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return flags_.size();
    }

private:
    bool set_state(const std::string& name, FlagState state) {
        std::lock_guard<std::mutex> lock(mutex_);

        auto it = flags_.find(name);
        if (it == flags_.end()) return false;

        bool old_enabled = it->second.state == FlagState::ON;
        bool new_enabled = state == FlagState::ON;

        it->second.state = state;
        it->second.updated_at = std::chrono::system_clock::now();

        if (old_enabled != new_enabled) {
            notify_change(name, old_enabled, new_enabled);
        }
        return true;
    }

    bool check_percentage(double percentage) {
        std::uniform_real_distribution<double> dist(0.0, 100.0);
        return dist(rng_) < percentage;
    }

    bool check_percentage_for_id(double percentage, const std::string& name, uint64_t id) {
        // Consistent hashing based on flag name and ID
        size_t hash = std::hash<std::string>{}(name) ^ (id * 2654435761ULL);
        double bucket = static_cast<double>(hash % 10000) / 100.0;
        return bucket < percentage;
    }

    void notify_change(const std::string& name, bool old_state, bool new_state) {
        for (const auto& cb : callbacks_) {
            cb(name, old_state, new_state);
        }
    }

    mutable std::mutex mutex_;
    std::unordered_map<std::string, FeatureFlag> flags_;
    std::vector<ChangeCallback> callbacks_;
    std::mt19937 rng_;
};

} // namespace trading::config

#endif // TRADING_CONFIG_FEATURE_FLAGS_HPP
