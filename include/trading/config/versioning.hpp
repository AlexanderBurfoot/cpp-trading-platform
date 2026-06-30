#pragma once
/**
 * @file versioning.hpp
 * @brief Configuration versioning, rollback, and audit trail
 * 
 * Provides version control for configuration:
 * - Full version history
 * - Rollback capability
 * - Diff between versions
 * - Audit trail with who/when/why
 */

#ifndef TRADING_CONFIG_VERSIONING_HPP
#define TRADING_CONFIG_VERSIONING_HPP

#include "param_store.hpp"
#include <string>
#include <vector>
#include <unordered_map>
#include <chrono>
#include <optional>
#include <deque>
#include <algorithm>

namespace trading::config {

//=============================================================================
// Configuration Version
//=============================================================================

/// Complete configuration state at a point in time
struct ConfigVersion {
    uint64_t version_id = 0;
    std::string label; // Optional label (e.g., "v1.2.0", "pre-deploy")
    std::string description;

    std::unordered_map<std::string, ParamValue> values;

    // Metadata
    std::string created_by;
    std::string reason;
    std::chrono::system_clock::time_point created_at;

    // Parent version (for tree structure)
    uint64_t parent_version = 0;

    size_t param_count() const { return values.size(); }
};

//=============================================================================
// Configuration Diff
//=============================================================================

/// Single parameter change
struct ParamDiff {
    std::string name;
    std::optional<ParamValue> old_value;
    std::optional<ParamValue> new_value;

    bool is_addition() const { return !old_value.has_value() && new_value.has_value(); }
    bool is_deletion() const { return old_value.has_value() && !new_value.has_value(); }
    bool is_modification() const { return old_value.has_value() && new_value.has_value(); }
};

/// Diff between two versions
struct ConfigDiff {
    uint64_t from_version = 0;
    uint64_t to_version = 0;

    std::vector<ParamDiff> changes;

    size_t additions() const {
        return std::count_if(changes.begin(), changes.end(),
                             [](const ParamDiff& d) { return d.is_addition(); });
    }

    size_t deletions() const {
        return std::count_if(changes.begin(), changes.end(),
                             [](const ParamDiff& d) { return d.is_deletion(); });
    }

    size_t modifications() const {
        return std::count_if(changes.begin(), changes.end(),
                             [](const ParamDiff& d) { return d.is_modification(); });
    }

    bool empty() const { return changes.empty(); }
};

//=============================================================================
// Audit Entry
//=============================================================================

/// Audit log entry
struct AuditEntry {
    uint64_t entry_id = 0;
    std::chrono::system_clock::time_point timestamp;

    enum class Action : uint8_t {
        CREATE = 0,
        UPDATE = 1,
        DELETE = 2,
        ROLLBACK = 3,
        SNAPSHOT = 4,
    };

    Action action = Action::UPDATE;
    std::string actor;  // Who performed the action
    std::string source; // Where (API, CLI, UI, etc.)
    std::string reason;

    std::vector<ParamDiff> changes;
    uint64_t from_version = 0;
    uint64_t to_version = 0;

    std::string action_name() const {
        switch (action) {
        case Action::CREATE:
            return "CREATE";
        case Action::UPDATE:
            return "UPDATE";
        case Action::DELETE:
            return "DELETE";
        case Action::ROLLBACK:
            return "ROLLBACK";
        case Action::SNAPSHOT:
            return "SNAPSHOT";
        default:
            return "UNKNOWN";
        }
    }
};

//=============================================================================
// Configuration Version Manager
//=============================================================================

class ConfigVersionManager {
public:
    explicit ConfigVersionManager(ParamStore& store, size_t max_versions = 100)
        : store_(store), max_versions_(max_versions) {
        // Create initial version
        create_snapshot("Initial configuration", "system");
    }

    //=========================================================================
    // Snapshot & Versioning
    //=========================================================================

    /// Create a new version snapshot
    uint64_t create_snapshot(const std::string& description = "",
                             const std::string& created_by = "", const std::string& label = "") {
        ConfigVersion version;
        version.version_id = ++next_version_id_;
        version.label = label;
        version.description = description;
        version.created_by = created_by;
        version.created_at = std::chrono::system_clock::now();
        version.parent_version = current_version_id_;

        // Capture current state
        for (const auto& name : store_.list()) {
            auto val = store_.get(name);
            if (val) {
                version.values[name] = *val;
            }
        }

        // Store version
        versions_[version.version_id] = version;
        version_order_.push_back(version.version_id);

        // Prune old versions if needed
        while (versions_.size() > max_versions_) {
            uint64_t oldest = version_order_.front();
            version_order_.pop_front();
            versions_.erase(oldest);
        }

        current_version_id_ = version.version_id;

        // Audit
        log_audit(AuditEntry::Action::SNAPSHOT, created_by, "", description);

        return version.version_id;
    }

    /// Get current version ID
    uint64_t current_version() const { return current_version_id_; }

    /// Get version info
    std::optional<ConfigVersion> get_version(uint64_t version_id) const {
        auto it = versions_.find(version_id);
        if (it != versions_.end()) return it->second;
        return std::nullopt;
    }

    /// List all versions
    std::vector<uint64_t> list_versions() const {
        return std::vector<uint64_t>(version_order_.begin(), version_order_.end());
    }

    /// Get version by label
    std::optional<ConfigVersion> get_by_label(const std::string& label) const {
        for (const auto& [id, version] : versions_) {
            if (version.label == label) return version;
        }
        return std::nullopt;
    }

    //=========================================================================
    // Diff
    //=========================================================================

    /// Compute diff between two versions
    ConfigDiff diff(uint64_t from_version, uint64_t to_version) const {
        ConfigDiff result;
        result.from_version = from_version;
        result.to_version = to_version;

        auto from_it = versions_.find(from_version);
        auto to_it = versions_.find(to_version);

        if (from_it == versions_.end() || to_it == versions_.end()) {
            return result;
        }

        const auto& from_values = from_it->second.values;
        const auto& to_values = to_it->second.values;

        // Find modifications and deletions
        for (const auto& [name, old_val] : from_values) {
            auto to_val_it = to_values.find(name);
            if (to_val_it == to_values.end()) {
                // Deletion
                ParamDiff d;
                d.name = name;
                d.old_value = old_val;
                result.changes.push_back(d);
            } else if (to_val_it->second != old_val) {
                // Modification
                ParamDiff d;
                d.name = name;
                d.old_value = old_val;
                d.new_value = to_val_it->second;
                result.changes.push_back(d);
            }
        }

        // Find additions
        for (const auto& [name, new_val] : to_values) {
            if (from_values.find(name) == from_values.end()) {
                ParamDiff d;
                d.name = name;
                d.new_value = new_val;
                result.changes.push_back(d);
            }
        }

        return result;
    }

    /// Diff current state vs a version
    ConfigDiff diff_from_version(uint64_t version_id) const {
        return diff(version_id, current_version_id_);
    }

    /// Diff current state vs previous version
    ConfigDiff diff_from_previous() const {
        if (version_order_.size() < 2) return {};
        return diff(version_order_[version_order_.size() - 2], current_version_id_);
    }

    //=========================================================================
    // Rollback
    //=========================================================================

    /// Rollback to a specific version
    bool rollback(uint64_t target_version, const std::string& actor = "",
                  const std::string& reason = "") {
        auto it = versions_.find(target_version);
        if (it == versions_.end()) return false;

        const auto& target = it->second;

        // Compute what we're changing
        ConfigDiff changes = diff(current_version_id_, target_version);

        // Apply target version values
        std::unordered_map<std::string, ParamValue> batch;
        for (const auto& [name, value] : target.values) {
            batch[name] = value;
        }

        if (!store_.set_batch(batch, actor)) {
            return false;
        }

        // Create new snapshot for the rollback
        ConfigVersion rollback_version;
        rollback_version.version_id = ++next_version_id_;
        rollback_version.description = "Rollback to version " + std::to_string(target_version);
        rollback_version.created_by = actor;
        rollback_version.reason = reason;
        rollback_version.created_at = std::chrono::system_clock::now();
        rollback_version.parent_version = current_version_id_;
        rollback_version.values = target.values;

        versions_[rollback_version.version_id] = rollback_version;
        version_order_.push_back(rollback_version.version_id);
        current_version_id_ = rollback_version.version_id;

        // Audit
        AuditEntry entry;
        entry.entry_id = ++next_audit_id_;
        entry.timestamp = std::chrono::system_clock::now();
        entry.action = AuditEntry::Action::ROLLBACK;
        entry.actor = actor;
        entry.reason = reason;
        entry.from_version = current_version_id_;
        entry.to_version = target_version;
        entry.changes = changes.changes;

        audit_log_.push_back(entry);

        return true;
    }

    /// Rollback to previous version
    bool rollback_previous(const std::string& actor = "", const std::string& reason = "") {
        if (version_order_.size() < 2) return false;
        return rollback(version_order_[version_order_.size() - 2], actor, reason);
    }

    /// Rollback single parameter to previous value
    bool rollback_param(const std::string& name, const std::string& actor = "") {
        auto entry = store_.get_entry(name);
        if (!entry || !entry->has_previous) return false;

        store_.set(name, entry->previous_value, actor);

        log_audit(AuditEntry::Action::ROLLBACK, actor, "", "Rollback parameter: " + name);

        return true;
    }

    //=========================================================================
    // Audit
    //=========================================================================

    /// Get audit log
    std::vector<AuditEntry> get_audit_log(size_t limit = 100) const {
        size_t count = std::min(limit, audit_log_.size());
        return std::vector<AuditEntry>(audit_log_.end() - count, audit_log_.end());
    }

    /// Get audit entries for specific parameter
    std::vector<AuditEntry> get_param_history(const std::string& name) const {
        std::vector<AuditEntry> result;

        for (const auto& entry : audit_log_) {
            for (const auto& change : entry.changes) {
                if (change.name == name) {
                    result.push_back(entry);
                    break;
                }
            }
        }

        return result;
    }

    /// Get audit entries by actor
    std::vector<AuditEntry> get_by_actor(const std::string& actor) const {
        std::vector<AuditEntry> result;

        for (const auto& entry : audit_log_) {
            if (entry.actor == actor) {
                result.push_back(entry);
            }
        }

        return result;
    }

    /// Get audit entries in time range
    std::vector<AuditEntry> get_in_range(std::chrono::system_clock::time_point from,
                                         std::chrono::system_clock::time_point to) const {
        std::vector<AuditEntry> result;

        for (const auto& entry : audit_log_) {
            if (entry.timestamp >= from && entry.timestamp <= to) {
                result.push_back(entry);
            }
        }

        return result;
    }

    //=========================================================================
    // Statistics
    //=========================================================================

    size_t version_count() const { return versions_.size(); }
    size_t audit_count() const { return audit_log_.size(); }

private:
    void log_audit(AuditEntry::Action action, const std::string& actor, const std::string& source,
                   const std::string& reason) {
        AuditEntry entry;
        entry.entry_id = ++next_audit_id_;
        entry.timestamp = std::chrono::system_clock::now();
        entry.action = action;
        entry.actor = actor;
        entry.source = source;
        entry.reason = reason;
        entry.from_version = current_version_id_;
        entry.to_version = current_version_id_;

        audit_log_.push_back(entry);

        // Prune old entries
        while (audit_log_.size() > max_audit_entries_) {
            audit_log_.pop_front();
        }
    }

    ParamStore& store_;

    std::unordered_map<uint64_t, ConfigVersion> versions_;
    std::deque<uint64_t> version_order_;
    uint64_t current_version_id_ = 0;
    uint64_t next_version_id_ = 0;

    std::deque<AuditEntry> audit_log_;
    uint64_t next_audit_id_ = 0;

    size_t max_versions_;
    size_t max_audit_entries_ = 10000;
};

} // namespace trading::config

#endif // TRADING_CONFIG_VERSIONING_HPP
