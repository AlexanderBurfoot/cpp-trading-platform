#pragma once
/**
 * @file param_store.hpp
 * @brief Type-safe parameter storage with namespacing
 * 
 * Provides strongly-typed parameter storage:
 * - Type-safe get/set operations
 * - Hierarchical namespacing (strategy.momentum.threshold)
 * - Default values and validation
 * - Change notifications
 */

#ifndef TRADING_CONFIG_PARAM_STORE_HPP
#define TRADING_CONFIG_PARAM_STORE_HPP

#include <string>
#include <variant>
#include <unordered_map>
#include <vector>
#include <optional>
#include <functional>
#include <mutex>
#include <chrono>
#include <stdexcept>
#include <sstream>

namespace trading::config {

//=============================================================================
// Parameter Types
//=============================================================================

/// Supported parameter value types
using ParamValue =
    std::variant<bool, int64_t, double, std::string, std::vector<double>, std::vector<std::string>>;

/// Parameter type enum
enum class ParamType : uint8_t {
    BOOL = 0,
    INT = 1,
    DOUBLE = 2,
    STRING = 3,
    DOUBLE_ARRAY = 4,
    STRING_ARRAY = 5,
};

/// Get type enum from variant
inline ParamType get_param_type(const ParamValue& v) {
    return static_cast<ParamType>(v.index());
}

/// Convert type to string
inline std::string param_type_name(ParamType t) {
    switch (t) {
    case ParamType::BOOL:
        return "bool";
    case ParamType::INT:
        return "int";
    case ParamType::DOUBLE:
        return "double";
    case ParamType::STRING:
        return "string";
    case ParamType::DOUBLE_ARRAY:
        return "double[]";
    case ParamType::STRING_ARRAY:
        return "string[]";
    default:
        return "unknown";
    }
}

//=============================================================================
// Parameter Metadata
//=============================================================================

/// Parameter definition with metadata
struct ParamDefinition {
    std::string name;
    std::string description;
    ParamType type = ParamType::DOUBLE;
    ParamValue default_value;

    // Validation
    std::optional<double> min_value;
    std::optional<double> max_value;
    std::vector<std::string> allowed_values; // For enums

    // Metadata
    std::string unit;          // e.g., "bps", "seconds", "USD"
    std::string category;      // e.g., "risk", "execution", "strategy"
    bool is_sensitive = false; // Don't log value
    bool requires_restart = false;

    /// Validate a value
    bool validate(const ParamValue& value) const {
        // Type check
        if (get_param_type(value) != type) return false;

        // Range check for numeric types
        if (type == ParamType::DOUBLE) {
            double v = std::get<double>(value);
            if (min_value && v < *min_value) return false;
            if (max_value && v > *max_value) return false;
        }

        if (type == ParamType::INT) {
            int64_t v = std::get<int64_t>(value);
            if (min_value && v < static_cast<int64_t>(*min_value)) return false;
            if (max_value && v > static_cast<int64_t>(*max_value)) return false;
        }

        // Enum check for strings
        if (type == ParamType::STRING && !allowed_values.empty()) {
            const auto& v = std::get<std::string>(value);
            bool found = false;
            for (const auto& allowed : allowed_values) {
                if (v == allowed) {
                    found = true;
                    break;
                }
            }
            if (!found) return false;
        }

        return true;
    }
};

//=============================================================================
// Parameter Entry
//=============================================================================

/// Stored parameter with history
struct ParamEntry {
    std::string name;
    ParamValue value;
    ParamValue previous_value;
    std::chrono::system_clock::time_point updated_at;
    std::chrono::system_clock::time_point created_at;
    std::string updated_by; // Who made the change
    uint64_t version = 0;
    bool has_previous = false;
};

//=============================================================================
// Parameter Store
//=============================================================================

class ParamStore {
public:
    using ChangeCallback =
        std::function<void(const std::string&, const ParamValue&, const ParamValue&)>;

    ParamStore() = default;
    explicit ParamStore(const std::string& namespace_prefix) : namespace_(namespace_prefix) {}

    //=========================================================================
    // Definition Registration
    //=========================================================================

    /// Register parameter definition
    void define(const ParamDefinition& def) {
        std::lock_guard<std::mutex> lock(mutex_);
        definitions_[def.name] = def;

        // Set default if not already set
        if (params_.find(def.name) == params_.end()) {
            ParamEntry entry;
            entry.name = def.name;
            entry.value = def.default_value;
            entry.created_at = std::chrono::system_clock::now();
            entry.updated_at = entry.created_at;
            params_[def.name] = entry;
        }
    }

    /// Get definition
    std::optional<ParamDefinition> get_definition(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = definitions_.find(name);
        if (it != definitions_.end()) return it->second;
        return std::nullopt;
    }

    //=========================================================================
    // Type-Safe Getters
    //=========================================================================

    /// Get bool parameter
    bool get_bool(const std::string& name, bool default_val = false) const {
        auto val = get(name);
        if (val && std::holds_alternative<bool>(*val)) {
            return std::get<bool>(*val);
        }
        return default_val;
    }

    /// Get int parameter
    int64_t get_int(const std::string& name, int64_t default_val = 0) const {
        auto val = get(name);
        if (val && std::holds_alternative<int64_t>(*val)) {
            return std::get<int64_t>(*val);
        }
        return default_val;
    }

    /// Get double parameter
    double get_double(const std::string& name, double default_val = 0.0) const {
        auto val = get(name);
        if (val && std::holds_alternative<double>(*val)) {
            return std::get<double>(*val);
        }
        return default_val;
    }

    /// Get string parameter
    std::string get_string(const std::string& name, const std::string& default_val = "") const {
        auto val = get(name);
        if (val && std::holds_alternative<std::string>(*val)) {
            return std::get<std::string>(*val);
        }
        return default_val;
    }

    /// Get double array parameter
    std::vector<double> get_double_array(const std::string& name) const {
        auto val = get(name);
        if (val && std::holds_alternative<std::vector<double>>(*val)) {
            return std::get<std::vector<double>>(*val);
        }
        return {};
    }

    /// Get string array parameter
    std::vector<std::string> get_string_array(const std::string& name) const {
        auto val = get(name);
        if (val && std::holds_alternative<std::vector<std::string>>(*val)) {
            return std::get<std::vector<std::string>>(*val);
        }
        return {};
    }

    /// Get raw value
    std::optional<ParamValue> get(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::string full_name = make_key(name);
        auto it = params_.find(full_name);
        if (it != params_.end()) {
            return it->second.value;
        }
        return std::nullopt;
    }

    //=========================================================================
    // Type-Safe Setters
    //=========================================================================

    /// Set bool parameter
    bool set_bool(const std::string& name, bool value, const std::string& updated_by = "") {
        return set(name, ParamValue(value), updated_by);
    }

    /// Set int parameter
    bool set_int(const std::string& name, int64_t value, const std::string& updated_by = "") {
        return set(name, ParamValue(value), updated_by);
    }

    /// Set double parameter
    bool set_double(const std::string& name, double value, const std::string& updated_by = "") {
        return set(name, ParamValue(value), updated_by);
    }

    /// Set string parameter
    bool set_string(const std::string& name, const std::string& value,
                    const std::string& updated_by = "") {
        return set(name, ParamValue(value), updated_by);
    }

    /// Set raw value with validation
    bool set(const std::string& name, ParamValue value, const std::string& updated_by = "") {
        std::string full_name = make_key(name);
        ParamValue old_value;
        bool had_old = false;

        {
            std::lock_guard<std::mutex> lock(mutex_);

            // Validate against definition if exists
            auto def_it = definitions_.find(full_name);
            if (def_it != definitions_.end()) {
                if (!def_it->second.validate(value)) {
                    return false;
                }
            }

            // Get old value
            auto it = params_.find(full_name);
            if (it != params_.end()) {
                old_value = it->second.value;
                had_old = true;

                it->second.previous_value = it->second.value;
                it->second.has_previous = true;
                it->second.value = value;
                it->second.updated_at = std::chrono::system_clock::now();
                it->second.updated_by = updated_by;
                it->second.version++;
            } else {
                ParamEntry entry;
                entry.name = full_name;
                entry.value = value;
                entry.created_at = std::chrono::system_clock::now();
                entry.updated_at = entry.created_at;
                entry.updated_by = updated_by;
                params_[full_name] = entry;
            }
        }

        // Notify subscribers of every set — whether the parameter was newly
        // created or its value changed. For a new parameter old_value is the
        // default-constructed ParamValue. (had_old is retained for callers/logs.)
        (void)had_old;
        notify_change(full_name, old_value, value);

        return true;
    }

    //=========================================================================
    // Batch Operations
    //=========================================================================

    /// Set multiple parameters atomically
    bool set_batch(const std::unordered_map<std::string, ParamValue>& values,
                   const std::string& updated_by = "") {
        std::lock_guard<std::mutex> lock(mutex_);

        // Validate all first
        for (const auto& [name, value] : values) {
            std::string full_name = make_key(name);
            auto def_it = definitions_.find(full_name);
            if (def_it != definitions_.end()) {
                if (!def_it->second.validate(value)) {
                    return false;
                }
            }
        }

        // Apply all
        auto now = std::chrono::system_clock::now();
        for (const auto& [name, value] : values) {
            std::string full_name = make_key(name);
            auto it = params_.find(full_name);
            if (it != params_.end()) {
                it->second.previous_value = it->second.value;
                it->second.has_previous = true;
                it->second.value = value;
                it->second.updated_at = now;
                it->second.updated_by = updated_by;
                it->second.version++;
            } else {
                ParamEntry entry;
                entry.name = full_name;
                entry.value = value;
                entry.created_at = now;
                entry.updated_at = now;
                entry.updated_by = updated_by;
                params_[full_name] = entry;
            }
        }

        return true;
    }

    //=========================================================================
    // Query & Enumeration
    //=========================================================================

    /// Check if parameter exists
    bool exists(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return params_.find(make_key(name)) != params_.end();
    }

    /// Get all parameter names
    std::vector<std::string> list() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::string> result;
        result.reserve(params_.size());
        for (const auto& [name, _] : params_) {
            result.push_back(name);
        }
        return result;
    }

    /// Get parameters by prefix
    std::vector<std::string> list_by_prefix(const std::string& prefix) const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::string> result;
        std::string full_prefix = make_key(prefix);
        for (const auto& [name, _] : params_) {
            if (name.substr(0, full_prefix.length()) == full_prefix) {
                result.push_back(name);
            }
        }
        return result;
    }

    /// Get full entry
    std::optional<ParamEntry> get_entry(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = params_.find(make_key(name));
        if (it != params_.end()) return it->second;
        return std::nullopt;
    }

    //=========================================================================
    // Subscriptions
    //=========================================================================

    /// Subscribe to all changes
    void subscribe(ChangeCallback callback) {
        std::lock_guard<std::mutex> lock(mutex_);
        callbacks_.push_back(std::move(callback));
    }

    /// Subscribe to specific parameter
    void subscribe(const std::string& name, ChangeCallback callback) {
        std::lock_guard<std::mutex> lock(mutex_);
        param_callbacks_[make_key(name)].push_back(std::move(callback));
    }

    //=========================================================================
    // Utilities
    //=========================================================================

    /// Get namespace
    const std::string& get_namespace() const { return namespace_; }

    /// Create child namespace
    ParamStore create_child(const std::string& child_namespace) const {
        std::string new_ns =
            namespace_.empty() ? child_namespace : namespace_ + "." + child_namespace;
        return ParamStore(new_ns);
    }

    size_t size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return params_.size();
    }

    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        params_.clear();
        definitions_.clear();
    }

private:
    std::string make_key(const std::string& name) const {
        if (namespace_.empty()) return name;
        return namespace_ + "." + name;
    }

    void notify_change(const std::string& name, const ParamValue& old_val,
                       const ParamValue& new_val) {
        std::vector<ChangeCallback> to_call;

        {
            std::lock_guard<std::mutex> lock(mutex_);
            to_call = callbacks_;
            auto it = param_callbacks_.find(name);
            if (it != param_callbacks_.end()) {
                to_call.insert(to_call.end(), it->second.begin(), it->second.end());
            }
        }

        for (const auto& cb : to_call) {
            cb(name, old_val, new_val);
        }
    }

    std::string namespace_;
    mutable std::mutex mutex_;
    std::unordered_map<std::string, ParamEntry> params_;
    std::unordered_map<std::string, ParamDefinition> definitions_;
    std::vector<ChangeCallback> callbacks_;
    std::unordered_map<std::string, std::vector<ChangeCallback>> param_callbacks_;
};

} // namespace trading::config

#endif // TRADING_CONFIG_PARAM_STORE_HPP
