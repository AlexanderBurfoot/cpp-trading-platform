/**
 * @file test_observability.cpp
 * @brief Unit tests for observability platform
 */

#include <trading/observability/metrics.hpp>
#include <trading/observability/alerting.hpp>
#include <trading/observability/health_check.hpp>
#include <trading/observability/anomaly_detection.hpp>

#include <iostream>
#include <cassert>
#include <cmath>
#include <thread>
#include <chrono>

using namespace trading::observability;

constexpr double EPSILON = 1e-6;

void test_counter() {
    std::cout << "Testing counter..." << std::endl;

    Counter counter("requests_total", "Total requests");

    assert(counter.value() == 0.0);

    counter.inc();
    assert(counter.value() == 1.0);

    counter.inc(5.0);
    assert(counter.value() == 6.0);

    counter.reset();
    assert(counter.value() == 0.0);

    assert(counter.name() == "requests_total");
    assert(counter.type() == MetricType::COUNTER);

    std::cout << "  Counter passed!" << std::endl;
}

void test_gauge() {
    std::cout << "Testing gauge..." << std::endl;

    Gauge gauge("cpu_usage", "CPU usage percentage");

    gauge.set(50.0);
    assert(std::abs(gauge.value() - 50.0) < EPSILON);

    gauge.inc(10.0);
    assert(std::abs(gauge.value() - 60.0) < EPSILON);

    gauge.dec(20.0);
    assert(std::abs(gauge.value() - 40.0) < EPSILON);

    assert(gauge.name() == "cpu_usage");
    assert(gauge.type() == MetricType::GAUGE);

    std::cout << "  Gauge passed!" << std::endl;
}

void test_histogram() {
    std::cout << "Testing histogram..." << std::endl;

    Histogram hist("request_duration", {0.01, 0.05, 0.1, 0.5, 1.0});

    // Add values
    for (int i = 0; i < 100; i++) {
        hist.observe(0.001 * i); // 0 to 0.099
    }

    assert(hist.count() == 100);
    assert(hist.sum() > 0);
    assert(hist.mean() > 0);
    assert(hist.min() < hist.max());

    // Check percentiles
    double p50 = hist.p50();
    double p95 = hist.p95();
    double p99 = hist.p99();

    assert(p50 < p95);
    assert(p95 < p99);

    // Check buckets
    auto buckets = hist.buckets();
    assert(buckets.size() == 6); // 5 bounds + infinity

    std::cout << "  Histogram passed!" << std::endl;
}

void test_timer() {
    std::cout << "Testing timer..." << std::endl;

    Timer timer("operation_duration", "Duration of operations");

    // Manual observation
    timer.observe(0.001); // 1ms
    timer.observe(0.002);
    timer.observe(0.003);

    assert(timer.count() == 3);
    assert(timer.mean() > 0);

    // Scoped timing
    {
        auto scope = timer.time();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    assert(timer.count() == 4);
    assert(timer.max() >= 0.01); // At least 10ms

    std::cout << "  Timer passed!" << std::endl;
}

void test_rate() {
    std::cout << "Testing rate..." << std::endl;

    Rate rate("events_per_second", 1.0); // 1 second window

    // Mark events
    rate.mark(10);
    rate.mark(10);

    assert(rate.total() == 20);

    // Rate should be > 0 immediately after marking
    double r = rate.rate();
    assert(r > 0);

    std::cout << "  Rate passed!" << std::endl;
}

void test_metric_registry() {
    std::cout << "Testing metric registry..." << std::endl;

    auto& registry = MetricRegistry::instance();
    registry.clear();

    auto& counter = registry.counter("test_counter");
    counter.inc();

    auto& gauge = registry.gauge("test_gauge");
    gauge.set(42.0);

    auto& hist = registry.histogram("test_hist");
    hist.observe(1.0);

    auto& timer = registry.timer("test_timer");
    timer.observe(0.1);

    // Verify retrieval returns same instances
    assert(registry.counter("test_counter").value() == 1.0);
    assert(std::abs(registry.gauge("test_gauge").value() - 42.0) < EPSILON);

    // List metrics
    auto counters = registry.list_counters();
    assert(counters.size() >= 1);

    registry.clear();

    std::cout << "  Metric registry passed!" << std::endl;
}

void test_alert_rule() {
    std::cout << "Testing alert rule..." << std::endl;

    // Threshold above
    auto rule = AlertRule::threshold_above("high_cpu", "cpu_usage", 90.0);

    assert(rule.condition.type == ConditionType::ABOVE);
    assert(rule.condition.threshold == 90.0);

    // Evaluate condition
    assert(rule.condition.evaluate(95.0) == true);
    assert(rule.condition.evaluate(85.0) == false);

    // Range condition
    auto range_rule = AlertRule::range("latency_range", "latency_ms", 0.0, 100.0);

    assert(range_rule.condition.evaluate(50.0) == false); // Inside range
    assert(range_rule.condition.evaluate(150.0) == true); // Outside range
    assert(range_rule.condition.evaluate(-10.0) == true); // Outside range

    std::cout << "  Alert rule passed!" << std::endl;
}

void test_alert_manager() {
    std::cout << "Testing alert manager..." << std::endl;

    AlertManager manager;

    // Add rule
    auto rule = AlertRule::threshold_above("high_cpu", "cpu_usage", 90.0, AlertSeverity::CRITICAL);
    rule.for_duration = std::chrono::seconds(0); // Immediate
    manager.add_rule(rule);

    // Track alerts
    std::vector<Alert> received_alerts;
    manager.on_alert([&](const Alert& alert) { received_alerts.push_back(alert); });

    // Below threshold - no alert
    manager.evaluate("high_cpu", 80.0);
    assert(manager.get_state("high_cpu") == AlertState::OK);

    // Above threshold - should fire
    manager.evaluate("high_cpu", 95.0);
    assert(manager.get_state("high_cpu") == AlertState::FIRING);

    // Check firing alerts
    auto firing = manager.get_firing_alerts();
    assert(firing.size() == 1);
    assert(firing[0].rule_name == "high_cpu");

    // Resolve
    manager.evaluate("high_cpu", 50.0);
    assert(manager.get_state("high_cpu") == AlertState::OK);

    std::cout << "  Alert manager passed!" << std::endl;
}

void test_alert_suppression() {
    std::cout << "Testing alert suppression..." << std::endl;

    AlertManager manager;

    auto rule = AlertRule::threshold_above("test_alert", "metric", 10.0);
    rule.for_duration = std::chrono::seconds(0);
    manager.add_rule(rule);

    // Suppress
    manager.suppress("test_alert", std::chrono::seconds(60));
    assert(manager.is_suppressed("test_alert"));

    // Clear suppression
    manager.clear_suppression("test_alert");
    assert(!manager.is_suppressed("test_alert"));

    std::cout << "  Alert suppression passed!" << std::endl;
}

void test_health_check_basic() {
    std::cout << "Testing health check basic..." << std::endl;

    HealthCheckManager manager;

    // Register simple check
    manager.register_check("database",
                           []() { return HealthCheckResult::healthy("database", "Connected"); });

    manager.register_check("cache",
                           []() { return HealthCheckResult::degraded("cache", "High latency"); });

    // Run checks
    auto result1 = manager.run_check("database");
    assert(result1.is_healthy());

    auto result2 = manager.run_check("cache");
    assert(result2.is_degraded());

    std::cout << "  Health check basic passed!" << std::endl;
}

void test_health_check_aggregation() {
    std::cout << "Testing health check aggregation..." << std::endl;

    HealthCheckManager manager;

    // All healthy
    manager.register_check("service1", []() { return HealthCheckResult::healthy("service1"); });

    manager.register_check("service2", []() { return HealthCheckResult::healthy("service2"); });

    auto report = manager.run_all_checks();
    assert(report.overall_status == HealthStatus::HEALTHY);
    assert(report.healthy_count() == 2);

    // Add unhealthy
    manager.register_check(
        "service3", []() { return HealthCheckResult::unhealthy("service3", "Connection failed"); },
        false); // Not critical

    report = manager.run_all_checks();
    assert(report.overall_status == HealthStatus::DEGRADED); // Non-critical unhealthy = degraded

    std::cout << "  Health check aggregation passed!" << std::endl;
}

void test_health_check_liveness_readiness() {
    std::cout << "Testing liveness and readiness..." << std::endl;

    HealthCheckManager manager;

    // Liveness check
    manager.register_check("heartbeat", []() { return HealthCheckResult::healthy("heartbeat"); });
    manager.configure("heartbeat", std::chrono::seconds(5), std::chrono::seconds(10), false,
                      true); // Affects liveness only

    // Readiness check
    manager.register_check("dependencies",
                           []() { return HealthCheckResult::healthy("dependencies"); });
    manager.configure("dependencies", std::chrono::seconds(5), std::chrono::seconds(10), true,
                      false); // Affects readiness only

    // Run checks first
    manager.run_all_checks();

    assert(manager.is_alive());
    assert(manager.is_ready());

    std::cout << "  Liveness and readiness passed!" << std::endl;
}

void test_rolling_stats() {
    std::cout << "Testing rolling stats..." << std::endl;

    RollingStats stats(100);

    // Add values 0-99
    for (int i = 0; i < 100; i++) {
        stats.add(static_cast<double>(i));
    }

    assert(stats.count() == 100);
    assert(std::abs(stats.mean() - 49.5) < 0.1);
    assert(stats.min() == 0.0);
    assert(stats.max() == 99.0);
    assert(stats.std_dev() > 0);

    // Z-score test
    double z_mean = stats.z_score(49.5);
    assert(std::abs(z_mean) < 0.1); // Mean has z-score ~0

    double z_high = stats.z_score(100.0);
    assert(z_high > 1.0); // Above mean

    // Trend (should be positive for increasing values)
    double trend = stats.trend();
    assert(trend > 0);

    std::cout << "  Rolling stats passed!" << std::endl;
}

void test_exponential_moving_average() {
    std::cout << "Testing EMA..." << std::endl;

    ExponentialMovingAverage ema(0.2); // Alpha = 0.2

    // Add constant value
    for (int i = 0; i < 50; i++) {
        ema.add(100.0);
    }

    assert(ema.is_ready());
    assert(std::abs(ema.value() - 100.0) < 1.0);

    // Deviation from EMA
    double dev = ema.deviation(110.0);
    assert(std::abs(dev - 10.0) < 1.0);

    std::cout << "  EMA passed!" << std::endl;
}

void test_anomaly_detection() {
    std::cout << "Testing anomaly detection..." << std::endl;

    AnomalyDetectorConfig config;
    config.stats_window = 50;
    config.min_observations = 30;
    config.critical_z_score = 3.0;

    AnomalyDetector detector(config);

    // Build baseline (values around 100 with small variation)
    for (int i = 0; i < 50; i++) {
        detector.record("test_metric", 100.0 + (i % 5) - 2);
    }

    // Now inject a spike
    auto anomaly = detector.record("test_metric", 200.0);

    // Should detect as spike
    assert(anomaly.has_value());
    assert(anomaly->type == AnomalyType::SPIKE);
    assert(anomaly->metric_name == "test_metric");
    assert(anomaly->severity > 0);

    std::cout << "  Anomaly detection passed!" << std::endl;
}

void test_anomaly_callback() {
    std::cout << "Testing anomaly callback..." << std::endl;

    AnomalyDetector detector;

    std::vector<Anomaly> detected;
    detector.on_anomaly([&](const Anomaly& a) { detected.push_back(a); });

    // Build baseline
    for (int i = 0; i < 50; i++) {
        detector.record("metric1", 50.0);
    }

    // Inject anomaly
    detector.record("metric1", 150.0); // 3x normal value

    // Callback should have been called
    assert(detected.size() >= 1);

    std::cout << "  Anomaly callback passed!" << std::endl;
}

void test_metric_monitor() {
    std::cout << "Testing metric monitor..." << std::endl;

    MetricMonitor monitor;

    // Record values
    for (int i = 0; i < 100; i++) {
        monitor.record("latency", 10.0 + (i % 3));
    }

    // Get current value
    double current = monitor.get("latency");
    assert(current > 0);

    // Get statistics
    auto stats = monitor.get_stats("latency");
    assert(stats.has_value());
    assert(stats->count() > 0);

    std::cout << "  Metric monitor passed!" << std::endl;
}

void test_full_observability_flow() {
    std::cout << "Testing full observability flow..." << std::endl;

    // Create components
    MetricRegistry& metrics = MetricRegistry::instance();
    metrics.clear();

    AlertManager alerts;
    HealthCheckManager health;
    AnomalyDetector anomaly_detector;

    // Setup metrics
    auto& request_counter = metrics.counter("http_requests_total");
    auto& latency_hist =
        metrics.histogram("http_request_duration_seconds", Histogram::latency_buckets_ms());
    auto& active_connections = metrics.gauge("active_connections");

    // Setup alerts
    auto latency_alert = AlertRule::threshold_above("high_latency", "http_request_duration_seconds",
                                                    0.5, AlertSeverity::WARNING);
    latency_alert.for_duration = std::chrono::seconds(0);
    alerts.add_rule(latency_alert);

    // Setup health checks
    health.register_check("self", []() { return HealthCheckResult::healthy("self"); });

    // Connect alert manager to metrics
    alerts.set_metric_provider([&](const std::string& name) -> std::optional<double> {
        if (name == "http_request_duration_seconds") {
            return latency_hist.mean();
        }
        return std::nullopt;
    });

    // Simulate activity
    for (int i = 0; i < 100; i++) {
        request_counter.inc();

        double latency = 0.01 + (i % 10) * 0.01;
        latency_hist.observe(latency);

        active_connections.set(10 + (i % 5));

        anomaly_detector.record("connections", active_connections.value());
    }

    // Evaluate alerts
    alerts.evaluate_all();

    // Check health
    auto health_report = health.run_all_checks();
    assert(health_report.is_ready());

    // Verify metrics collected
    assert(request_counter.value() == 100);
    assert(latency_hist.count() == 100);

    std::cout << "  Full observability flow passed!" << std::endl;
}

int main() {
    std::cout << "=== Observability Platform Tests ===" << std::endl << std::endl;

    // Metrics tests
    test_counter();
    test_gauge();
    test_histogram();
    test_timer();
    test_rate();
    test_metric_registry();

    // Alerting tests
    test_alert_rule();
    test_alert_manager();
    test_alert_suppression();

    // Health check tests
    test_health_check_basic();
    test_health_check_aggregation();
    test_health_check_liveness_readiness();

    // Anomaly detection tests
    test_rolling_stats();
    test_exponential_moving_average();
    test_anomaly_detection();
    test_anomaly_callback();
    test_metric_monitor();

    // Integration test
    test_full_observability_flow();

    std::cout << std::endl << "All observability platform tests passed!" << std::endl;
    return 0;
}
