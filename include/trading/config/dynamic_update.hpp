#pragma once
/**
 * @file dynamic_update.hpp
 * @brief Live parameter updates with atomic swaps
 * 
 * Provides safe runtime configuration updates:
 * - Atomic configuration swaps (no partial updates)
 * - Update validation before applying
 * - Staged updates (prepare, validate, apply)
 * - Transaction-like semantics
 */

#ifndef TRADING_CONFIG_DYNAMIC_UPDATE_HPP
#define TRADING_CONFIG_DYNAMIC_UPDATE_HPP

#include "param_store.hpp"
#include <string>
#include <unordered_map>
#include <vector>
#include <functional>
#include <mutex>
#include <memory>
#include <atomic>
#include <chrono>

namespace trading::config {

//=============================================================================
// Update Request
//=============================================================================

/// Single parameter update
struct ParamUpdate {
    std::string name;
    ParamValue old_value;
    ParamValue new_value;
    bool has_old = false;
};

/// Batch update request
struct UpdateRequest {
    uint64_t request_id = 0;
    std::string source; // Who initiated (user, system, etc.)
    std::string reason; // Why (deployment, tuning, etc.)
    std::vector<ParamUpdate> updates;
    std::chrono::system_clock::time_point created_at;

    size_t size() const { return updates.size(); }
    bool empty() const { return updates.empty(); }
};

/// Update result
struct UpdateResult {
    uint64_t request_id = 0;
    bool success = false;
    std::string error_message;
    std::vector<std::string> failed_params;
    std::chrono::system_clock::time_point applied_at;
    std::chrono::microseconds duration{0};
};

//=============================================================================
// Validation
//=============================================================================

/// Validation rule
using ValidationRule = std::function<bool(const std::string&, const ParamValue&, std::string&)>;

/// Validator collection
class UpdateValidator {
public:
    /// Add global validation rule
    void add_rule(ValidationRule rule) { global_rules_.push_back(std::move(rule)); }

    /// Add parameter-specific rule
    void add_rule(const std::string& param_name, ValidationRule rule) {
        param_rules_[param_name].push_back(std::move(rule));
    }

    /// Add range check for numeric parameter
    void add_range_check(const std::string& param_name, double min_val, double max_val) {
        add_rule(param_name,
                 [min_val, max_val](const std::string&, const ParamValue& v, std::string& err) {
                     if (auto* d = std::get_if<double>(&v)) {
                         if (*d < min_val || *d > max_val) {
                             err = "Value out of range [" + std::to_string(min_val) + ", " +
                                   std::to_string(max_val) + "]";
                             return false;
                         }
                     }
                     return true;
                 });
    }

    /// Validate a single update
    bool validate(const std::string& name, const ParamValue& value, std::string& error) const {
        // Global rules
        for (const auto& rule : global_rules_) {
            if (!rule(name, value, error)) return false;
        }

        // Parameter-specific rules
        auto it = param_rules_.find(name);
        if (it != param_rules_.end()) {
            for (const auto& rule : it->second) {
                if (!rule(name, value, error)) return false;
            }
        }

        return true;
    }

    /// Validate entire request
    bool validate(const UpdateRequest& request, std::vector<std::string>& failed) const {
        bool all_valid = true;
        std::string error;

        for (const auto& update : request.updates) {
            if (!validate(update.name, update.new_value, error)) {
                failed.push_back(update.name + ": " + error);
                all_valid = false;
            }
        }

        return all_valid;
    }

private:
    std::vector<ValidationRule> global_rules_;
    std::unordered_map<std::string, std::vector<ValidationRule>> param_rules_;
};

//=============================================================================
// Configuration Snapshot
//=============================================================================

/// Immutable configuration snapshot
class ConfigSnapshot {
public:
    ConfigSnapshot() = default;

    explicit ConfigSnapshot(const ParamStore& store) {
        for (const auto& name : store.list()) {
            auto val = store.get(name);
            if (val) {
                values_[name] = *val;
            }
        }
        created_at_ = std::chrono::system_clock::now();
        // Monotonic, process-wide version so a newer snapshot always compares
        // greater than an older one (a per-instance counter would always be 1).
        static std::atomic<uint64_t> version_counter{0};
        version_ = ++version_counter;
    }

    /// Get value
    std::optional<ParamValue> get(const std::string& name) const {
        auto it = values_.find(name);
        if (it != values_.end()) return it->second;
        return std::nullopt;
    }

    /// Get typed values
    double get_double(const std::string& name, double default_val = 0.0) const {
        auto val = get(name);
        if (val && std::holds_alternative<double>(*val)) {
            return std::get<double>(*val);
        }
        return default_val;
    }

    bool get_bool(const std::string& name, bool default_val = false) const {
        auto val = get(name);
        if (val && std::holds_alternative<bool>(*val)) {
            return std::get<bool>(*val);
        }
        return default_val;
    }

    std::string get_string(const std::string& name, const std::string& default_val = "") const {
        auto val = get(name);
        if (val && std::holds_alternative<std::string>(*val)) {
            return std::get<std::string>(*val);
        }
        return default_val;
    }

    /// Get all values
    const std::unordered_map<std::string, ParamValue>& values() const { return values_; }

    std::chrono::system_clock::time_point created_at() const { return created_at_; }
    uint64_t version() const { return version_; }
    size_t size() const { return values_.size(); }

private:
    std::unordered_map<std::string, ParamValue> values_;
    std::chrono::system_clock::time_point created_at_;
    uint64_t version_ = 0;
};

//=============================================================================
// Dynamic Update Manager
//=============================================================================

class DynamicUpdateManager {
public:
    using UpdateCallback = std::function<void(const UpdateRequest&, const UpdateResult&)>;
    using PreUpdateHook = std::function<bool(const UpdateRequest&)>;
    using PostUpdateHook = std::function<void(const UpdateRequest&)>;

    explicit DynamicUpdateManager(ParamStore& store) : store_(store) {}

    //=========================================================================
    // Update Operations
    //=========================================================================

    /// Apply a single update
    UpdateResult apply_update(const std::string& name, const ParamValue& value,
                              const std::string& source = "", const std::string& reason = "") {
        UpdateRequest request;
        request.request_id = ++next_request_id_;
        request.source = source;
        request.reason = reason;
        request.created_at = std::chrono::system_clock::now();

        ParamUpdate update;
        update.name = name;
        update.new_value = value;
        auto old = store_.get(name);
        if (old) {
            update.old_value = *old;
            update.has_old = true;
        }
        request.updates.push_back(update);

        return apply_request(request);
    }

    /// Apply batch update atomically
    UpdateResult apply_batch(const std::unordered_map<std::string, ParamValue>& updates,
                             const std::string& source = "", const std::string& reason = "") {
        UpdateRequest request;
        request.request_id = ++next_request_id_;
        request.source = source;
        request.reason = reason;
        request.created_at = std::chrono::system_clock::now();

        for (const auto& [name, value] : updates) {
            ParamUpdate update;
            update.name = name;
            update.new_value = value;
            auto old = store_.get(name);
            if (old) {
                update.old_value = *old;
                update.has_old = true;
            }
            request.updates.push_back(update);
        }

        return apply_request(request);
    }

    /// Apply update request
    UpdateResult apply_request(const UpdateRequest& request) {
        auto start = std::chrono::steady_clock::now();

        UpdateResult result;
        result.request_id = request.request_id;

        // Pre-update hooks
        for (const auto& hook : pre_hooks_) {
            if (!hook(request)) {
                result.success = false;
                result.error_message = "Pre-update hook rejected request";
                return result;
            }
        }

        // Validate
        std::vector<std::string> failed;
        if (!validator_.validate(request, failed)) {
            result.success = false;
            result.error_message = "Validation failed";
            result.failed_params = failed;
            return result;
        }

        // Apply atomically
        std::unordered_map<std::string, ParamValue> batch;
        for (const auto& update : request.updates) {
            batch[update.name] = update.new_value;
        }

        bool applied = store_.set_batch(batch, request.source);

        if (applied) {
            result.success = true;
            result.applied_at = std::chrono::system_clock::now();

            // Update snapshot
            {
                std::lock_guard<std::mutex> lock(snapshot_mutex_);
                current_snapshot_ = std::make_shared<ConfigSnapshot>(store_);
            }

            // Record in history
            history_.push_back(request);
            if (history_.size() > max_history_) {
                history_.erase(history_.begin());
            }

            // Post-update hooks
            for (const auto& hook : post_hooks_) {
                hook(request);
            }

            // Notify
            notify(request, result);
        } else {
            result.success = false;
            result.error_message = "Failed to apply updates";
        }

        auto end = std::chrono::steady_clock::now();
        result.duration = std::chrono::duration_cast<std::chrono::microseconds>(end - start);

        return result;
    }

    //=========================================================================
    // Snapshot Access
    //=========================================================================

    /// Get current snapshot (thread-safe)
    std::shared_ptr<const ConfigSnapshot> snapshot() const {
        std::lock_guard<std::mutex> lock(snapshot_mutex_);
        return current_snapshot_;
    }

    /// Create new snapshot
    void refresh_snapshot() {
        std::lock_guard<std::mutex> lock(snapshot_mutex_);
        current_snapshot_ = std::make_shared<ConfigSnapshot>(store_);
    }

    //=========================================================================
    // Validation
    //=========================================================================

    /// Get validator for customization
    UpdateValidator& validator() { return validator_; }

    //=========================================================================
    // Hooks
    //=========================================================================

    /// Add pre-update hook (return false to reject)
    void add_pre_hook(PreUpdateHook hook) { pre_hooks_.push_back(std::move(hook)); }

    /// Add post-update hook
    void add_post_hook(PostUpdateHook hook) { post_hooks_.push_back(std::move(hook)); }

    //=========================================================================
    // Subscriptions
    //=========================================================================

    /// Subscribe to update notifications
    void subscribe(UpdateCallback callback) { callbacks_.push_back(std::move(callback)); }

    //=========================================================================
    // History
    //=========================================================================

    /// Get update history
    std::vector<UpdateRequest> get_history(size_t limit = 100) const {
        size_t count = std::min(limit, history_.size());
        return std::vector<UpdateRequest>(history_.end() - count, history_.end());
    }

    /// Get last update
    std::optional<UpdateRequest> get_last_update() const {
        if (history_.empty()) return std::nullopt;
        return history_.back();
    }

    void set_max_history(size_t max) { max_history_ = max; }

private:
    void notify(const UpdateRequest& request, const UpdateResult& result) {
        for (const auto& cb : callbacks_) {
            cb(request, result);
        }
    }

    ParamStore& store_;
    UpdateValidator validator_;

    std::vector<PreUpdateHook> pre_hooks_;
    std::vector<PostUpdateHook> post_hooks_;
    std::vector<UpdateCallback> callbacks_;

    mutable std::mutex snapshot_mutex_;
    std::shared_ptr<ConfigSnapshot> current_snapshot_;

    std::vector<UpdateRequest> history_;
    size_t max_history_ = 1000;

    std::atomic<uint64_t> next_request_id_{0};
};

//=============================================================================
// Staged Update Builder
//=============================================================================

/// Builder for staged updates
class StagedUpdateBuilder {
public:
    explicit StagedUpdateBuilder(DynamicUpdateManager& manager) : manager_(manager) {}

    StagedUpdateBuilder& set(const std::string& name, bool value) {
        updates_[name] = ParamValue(value);
        return *this;
    }

    StagedUpdateBuilder& set(const std::string& name, int64_t value) {
        updates_[name] = ParamValue(value);
        return *this;
    }

    StagedUpdateBuilder& set(const std::string& name, double value) {
        updates_[name] = ParamValue(value);
        return *this;
    }

    StagedUpdateBuilder& set(const std::string& name, const std::string& value) {
        updates_[name] = ParamValue(value);
        return *this;
    }

    StagedUpdateBuilder& source(const std::string& s) {
        source_ = s;
        return *this;
    }

    StagedUpdateBuilder& reason(const std::string& r) {
        reason_ = r;
        return *this;
    }

    /// Validate without applying
    std::vector<std::string> validate() const {
        UpdateRequest request;
        for (const auto& [name, value] : updates_) {
            ParamUpdate update;
            update.name = name;
            update.new_value = value;
            request.updates.push_back(update);
        }

        std::vector<std::string> failed;
        manager_.validator().validate(request, failed);
        return failed;
    }

    /// Apply the staged updates
    UpdateResult apply() { return manager_.apply_batch(updates_, source_, reason_); }

    size_t size() const { return updates_.size(); }

private:
    DynamicUpdateManager& manager_;
    std::unordered_map<std::string, ParamValue> updates_;
    std::string source_;
    std::string reason_;
};

} // namespace trading::config

#endif // TRADING_CONFIG_DYNAMIC_UPDATE_HPP
