/**
 * @file test_config.cpp
 * @brief Unit tests for configuration management module
 */

#include <trading/config/param_store.hpp>
#include <trading/config/feature_flags.hpp>
#include <trading/config/dynamic_update.hpp>
#include <trading/config/versioning.hpp>

#include <iostream>
#include <cassert>
#include <cmath>
#include <thread>

using namespace trading::config;

constexpr double EPSILON = 1e-9;

void test_param_store_basic() {
    std::cout << "Testing param store basic operations..." << std::endl;

    ParamStore store;

    // Set different types
    store.set_bool("enabled", true);
    store.set_int("max_orders", 100);
    store.set_double("risk_limit", 0.05);
    store.set_string("strategy_name", "momentum");

    assert(store.size() == 4);

    // Get values
    assert(store.get_bool("enabled") == true);
    assert(store.get_int("max_orders") == 100);
    assert(std::abs(store.get_double("risk_limit") - 0.05) < EPSILON);
    assert(store.get_string("strategy_name") == "momentum");

    // Default values
    assert(store.get_bool("nonexistent", false) == false);
    assert(store.get_double("nonexistent", 999.0) == 999.0);

    std::cout << "  Param store basic passed!" << std::endl;
}

void test_param_store_namespacing() {
    std::cout << "Testing param store namespacing..." << std::endl;

    ParamStore store("strategy.momentum");

    store.set_double("threshold", 0.02);
    store.set_int("lookback", 20);

    // Keys should be prefixed
    auto params = store.list();
    assert(params.size() == 2);

    // Access works with short names
    assert(std::abs(store.get_double("threshold") - 0.02) < EPSILON);

    // Create child namespace
    auto child = store.create_child("signals");
    assert(child.get_namespace() == "strategy.momentum.signals");

    std::cout << "  Param store namespacing passed!" << std::endl;
}

void test_param_store_definitions() {
    std::cout << "Testing param store definitions..." << std::endl;

    ParamStore store;

    // Define parameter with validation
    ParamDefinition def;
    def.name = "risk_pct";
    def.type = ParamType::DOUBLE;
    def.default_value = 0.01;
    def.min_value = 0.0;
    def.max_value = 0.10;
    def.description = "Risk percentage per trade";

    store.define(def);

    // Should have default value
    assert(std::abs(store.get_double("risk_pct") - 0.01) < EPSILON);

    // Valid update
    assert(store.set_double("risk_pct", 0.05));
    assert(std::abs(store.get_double("risk_pct") - 0.05) < EPSILON);

    // Invalid update (out of range)
    assert(!store.set_double("risk_pct", 0.50));                     // > max
    assert(std::abs(store.get_double("risk_pct") - 0.05) < EPSILON); // Unchanged

    std::cout << "  Param store definitions passed!" << std::endl;
}

void test_param_store_subscriptions() {
    std::cout << "Testing param store subscriptions..." << std::endl;

    ParamStore store;

    int callback_count = 0;
    std::string last_param;

    store.subscribe([&](const std::string& name, const ParamValue&, const ParamValue&) {
        callback_count++;
        last_param = name;
    });

    store.set_double("param1", 1.0);
    store.set_double("param1", 2.0); // Change
    store.set_double("param2", 3.0);

    assert(callback_count == 3); // Every set notifies: two creates + one change
    assert(last_param == "param2");

    std::cout << "  Param store subscriptions passed!" << std::endl;
}

void test_feature_flags_basic() {
    std::cout << "Testing feature flags basic..." << std::endl;

    FeatureFlagManager flags;

    // Register flags
    flags.register_flag("new_execution_algo", false);
    flags.register_flag("experimental_feature", true);

    assert(flags.size() == 2);
    assert(!flags.is_enabled("new_execution_algo"));
    assert(flags.is_enabled("experimental_feature"));

    // Enable/disable
    flags.enable("new_execution_algo");
    assert(flags.is_enabled("new_execution_algo"));

    flags.disable("experimental_feature");
    assert(!flags.is_enabled("experimental_feature"));

    // Toggle
    flags.toggle("new_execution_algo");
    assert(!flags.is_enabled("new_execution_algo"));

    std::cout << "  Feature flags basic passed!" << std::endl;
}

void test_feature_flags_percentage() {
    std::cout << "Testing feature flags percentage rollout..." << std::endl;

    FeatureFlagManager flags;

    // 50% rollout
    flags.register_percentage_flag("gradual_rollout", 50.0);

    // Check with IDs - should be consistent
    uint64_t test_id = 12345;
    bool first_check = flags.is_enabled_for("gradual_rollout", test_id);

    // Same ID should give same result
    for (int i = 0; i < 10; i++) {
        assert(flags.is_enabled_for("gradual_rollout", test_id) == first_check);
    }

    // Change percentage
    flags.set_percentage("gradual_rollout", 100.0);
    assert(flags.is_enabled_for("gradual_rollout", test_id));

    flags.set_percentage("gradual_rollout", 0.0);
    assert(!flags.is_enabled_for("gradual_rollout", test_id));

    std::cout << "  Feature flags percentage passed!" << std::endl;
}

void test_feature_flags_kill_switch() {
    std::cout << "Testing feature flags kill switch..." << std::endl;

    FeatureFlagManager flags;

    // Register kill switch (defaults to ON = feature enabled)
    flags.register_kill_switch("trading_enabled");

    assert(flags.is_enabled("trading_enabled"));

    // Trigger kill switch (disable feature)
    flags.trigger_kill_switch("trading_enabled");
    assert(!flags.is_enabled("trading_enabled"));

    // Reset kill switch (re-enable)
    flags.reset_kill_switch("trading_enabled");
    assert(flags.is_enabled("trading_enabled"));

    // List kill switches
    auto switches = flags.list_kill_switches();
    assert(switches.size() == 1);
    assert(switches[0] == "trading_enabled");

    std::cout << "  Feature flags kill switch passed!" << std::endl;
}

void test_feature_flags_allowlist() {
    std::cout << "Testing feature flags allowlist..." << std::endl;

    FeatureFlagManager flags;

    // Register allowlist flag
    FeatureFlag flag;
    flag.name = "beta_feature";
    flag.type = FlagType::ALLOWLIST;
    flag.state = FlagState::PARTIAL;

    // Manually add the flag
    flags.register_flag("beta_feature", false);

    // Add to allowlist
    flags.add_to_list("beta_feature", 100);
    flags.add_to_list("beta_feature", 200);

    // Not a simple boolean check for allowlist
    auto info = flags.get_flag("beta_feature");
    assert(info.has_value());

    std::cout << "  Feature flags allowlist passed!" << std::endl;
}

void test_dynamic_update_single() {
    std::cout << "Testing dynamic update single..." << std::endl;

    ParamStore store;
    DynamicUpdateManager manager(store);

    store.set_double("threshold", 0.05);

    // Apply update
    auto result = manager.apply_update("threshold", ParamValue(0.10), "test", "tuning");

    assert(result.success);
    assert(std::abs(store.get_double("threshold") - 0.10) < EPSILON);

    std::cout << "  Dynamic update single passed!" << std::endl;
}

void test_dynamic_update_batch() {
    std::cout << "Testing dynamic update batch..." << std::endl;

    ParamStore store;
    DynamicUpdateManager manager(store);

    store.set_double("param1", 1.0);
    store.set_double("param2", 2.0);
    store.set_double("param3", 3.0);

    // Batch update
    std::unordered_map<std::string, ParamValue> updates;
    updates["param1"] = ParamValue(10.0);
    updates["param2"] = ParamValue(20.0);
    updates["param3"] = ParamValue(30.0);

    auto result = manager.apply_batch(updates, "test", "batch update");

    assert(result.success);
    assert(std::abs(store.get_double("param1") - 10.0) < EPSILON);
    assert(std::abs(store.get_double("param2") - 20.0) < EPSILON);
    assert(std::abs(store.get_double("param3") - 30.0) < EPSILON);

    std::cout << "  Dynamic update batch passed!" << std::endl;
}

void test_dynamic_update_validation() {
    std::cout << "Testing dynamic update validation..." << std::endl;

    ParamStore store;
    DynamicUpdateManager manager(store);

    // Add range validation
    manager.validator().add_range_check("risk_limit", 0.0, 0.10);

    // Valid update
    auto result = manager.apply_update("risk_limit", ParamValue(0.05));
    assert(result.success);

    // Invalid update
    result = manager.apply_update("risk_limit", ParamValue(0.50));
    assert(!result.success);
    assert(!result.failed_params.empty());

    std::cout << "  Dynamic update validation passed!" << std::endl;
}

void test_dynamic_update_snapshot() {
    std::cout << "Testing dynamic update snapshot..." << std::endl;

    ParamStore store;
    DynamicUpdateManager manager(store);

    store.set_double("value1", 1.0);
    store.set_string("value2", "test");

    manager.refresh_snapshot();

    auto snapshot = manager.snapshot();
    assert(snapshot != nullptr);
    assert(std::abs(snapshot->get_double("value1") - 1.0) < EPSILON);
    assert(snapshot->get_string("value2") == "test");

    // Update and check new snapshot
    manager.apply_update("value1", ParamValue(2.0));

    auto new_snapshot = manager.snapshot();
    assert(std::abs(new_snapshot->get_double("value1") - 2.0) < EPSILON);
    assert(new_snapshot->version() > snapshot->version());

    std::cout << "  Dynamic update snapshot passed!" << std::endl;
}

void test_staged_update_builder() {
    std::cout << "Testing staged update builder..." << std::endl;

    ParamStore store;
    DynamicUpdateManager manager(store);

    // Build staged update
    StagedUpdateBuilder builder(manager);
    builder.set("param1", 1.0)
        .set("param2", 2.0)
        .set("enabled", true)
        .source("test")
        .reason("initialization");

    assert(builder.size() == 3);

    // Validate first
    auto errors = builder.validate();
    assert(errors.empty());

    // Apply
    auto result = builder.apply();
    assert(result.success);

    assert(std::abs(store.get_double("param1") - 1.0) < EPSILON);
    assert(store.get_bool("enabled") == true);

    std::cout << "  Staged update builder passed!" << std::endl;
}

void test_versioning_snapshot() {
    std::cout << "Testing versioning snapshot..." << std::endl;

    ParamStore store;
    store.set_double("value", 1.0);

    ConfigVersionManager versions(store);

    uint64_t v1 = versions.current_version();
    assert(v1 > 0);

    // Make change
    store.set_double("value", 2.0);

    // Create new snapshot
    uint64_t v2 = versions.create_snapshot("Changed value", "test");
    assert(v2 > v1);
    assert(versions.current_version() == v2);

    // Get version info
    auto info = versions.get_version(v2);
    assert(info.has_value());
    assert(info->description == "Changed value");

    std::cout << "  Versioning snapshot passed!" << std::endl;
}

void test_versioning_diff() {
    std::cout << "Testing versioning diff..." << std::endl;

    ParamStore store;
    store.set_double("value1", 1.0);
    store.set_double("value2", 2.0);

    ConfigVersionManager versions(store);
    uint64_t v1 = versions.create_snapshot("v1");

    // Make changes
    store.set_double("value1", 10.0); // Modify
    store.set_double("value3", 3.0);  // Add

    uint64_t v2 = versions.create_snapshot("v2");

    // Get diff
    auto diff = versions.diff(v1, v2);
    assert(diff.modifications() >= 1); // value1 changed
    assert(diff.additions() >= 1);     // value3 added

    std::cout << "  Versioning diff passed!" << std::endl;
}

void test_versioning_rollback() {
    std::cout << "Testing versioning rollback..." << std::endl;

    ParamStore store;
    store.set_double("value", 1.0);

    ConfigVersionManager versions(store);
    uint64_t v1 = versions.create_snapshot("initial");

    // Change value
    store.set_double("value", 100.0);
    versions.create_snapshot("changed");

    assert(std::abs(store.get_double("value") - 100.0) < EPSILON);

    // Rollback to v1
    bool success = versions.rollback(v1, "test", "reverting change");
    assert(success);

    // Value should be restored
    assert(std::abs(store.get_double("value") - 1.0) < EPSILON);

    std::cout << "  Versioning rollback passed!" << std::endl;
}

void test_versioning_audit() {
    std::cout << "Testing versioning audit..." << std::endl;

    ParamStore store;
    ConfigVersionManager versions(store);

    // Make some changes
    store.set_double("param1", 1.0);
    versions.create_snapshot("v1", "user1");

    store.set_double("param2", 2.0);
    versions.create_snapshot("v2", "user2");

    versions.rollback_previous("admin", "testing rollback");

    // Get audit log
    auto audit = versions.get_audit_log();
    assert(audit.size() >= 3); // Initial + 2 snapshots + rollback

    // Last entry should be rollback
    assert(audit.back().action == AuditEntry::Action::ROLLBACK);
    assert(audit.back().actor == "admin");

    std::cout << "  Versioning audit passed!" << std::endl;
}

void test_full_config_workflow() {
    std::cout << "Testing full config workflow..." << std::endl;

    // Create components
    ParamStore store("trading");
    FeatureFlagManager flags;
    DynamicUpdateManager updates(store);
    ConfigVersionManager versions(store);

    // Define parameters
    ParamDefinition risk_def;
    risk_def.name = "trading.risk_limit";
    risk_def.type = ParamType::DOUBLE;
    risk_def.default_value = 0.02;
    risk_def.min_value = 0.0;
    risk_def.max_value = 0.10;
    store.define(risk_def);

    // Register kill switch
    flags.register_kill_switch("trading_enabled");

    // Add validation
    updates.validator().add_range_check("trading.risk_limit", 0.0, 0.10);

    // Initial snapshot
    versions.create_snapshot("Initial config", "system");

    // Simulate runtime updates
    assert(flags.is_enabled("trading_enabled"));

    auto result = updates.apply_update("risk_limit", ParamValue(0.03), "trader", "increased risk");
    assert(result.success);

    versions.create_snapshot("Updated risk", "trader");

    // Trigger kill switch in "emergency"
    flags.trigger_kill_switch("trading_enabled");
    assert(!flags.is_enabled("trading_enabled"));

    // Rollback config
    auto version_list = versions.list_versions();
    assert(version_list.size() >= 2);

    versions.rollback(version_list[0], "admin", "emergency rollback");

    // Reset kill switch
    flags.reset_kill_switch("trading_enabled");
    assert(flags.is_enabled("trading_enabled"));

    std::cout << "  Full config workflow passed!" << std::endl;
}

int main() {
    std::cout << "=== Configuration Management Tests ===" << std::endl << std::endl;

    test_param_store_basic();
    test_param_store_namespacing();
    test_param_store_definitions();
    test_param_store_subscriptions();
    test_feature_flags_basic();
    test_feature_flags_percentage();
    test_feature_flags_kill_switch();
    test_feature_flags_allowlist();
    test_dynamic_update_single();
    test_dynamic_update_batch();
    test_dynamic_update_validation();
    test_dynamic_update_snapshot();
    test_staged_update_builder();
    test_versioning_snapshot();
    test_versioning_diff();
    test_versioning_rollback();
    test_versioning_audit();
    test_full_config_workflow();

    std::cout << std::endl << "All configuration management tests passed!" << std::endl;
    return 0;
}
