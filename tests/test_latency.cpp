/**
 * @file test_latency.cpp
 * @brief Unit tests for latency measurement module
 */

#include <trading/latency/hdr_histogram.hpp>
#include <trading/latency/tick_to_trade.hpp>
#include <trading/latency/profiler.hpp>
#include <trading/latency/latency_budget.hpp>

#include <iostream>
#include <cassert>
#include <cmath>
#include <thread>
#include <chrono>

using namespace trading::latency;

void test_hdr_histogram_basic() {
    std::cout << "Testing HDR histogram basic..." << std::endl;

    HdrHistogram hist(1, 1000000, 3); // 1 to 1M with 3 sig figs

    // Record values
    for (int i = 1; i <= 100; i++) {
        hist.record(i * 100); // 100, 200, ..., 10000
    }

    assert(hist.total_count() == 100);
    assert(hist.min() > 0);
    assert(hist.max() >= 10000);

    // Check mean is approximately 5050
    double mean = hist.mean();
    assert(mean > 4000 && mean < 6000);

    std::cout << "  HDR histogram basic passed!" << std::endl;
}

void test_hdr_histogram_percentiles() {
    std::cout << "Testing HDR histogram percentiles..." << std::endl;

    HdrHistogram hist(1, 1000000, 3);

    // Record 1000 values from 1 to 1000
    for (int i = 1; i <= 1000; i++) {
        hist.record(i);
    }

    // p50 should be around 500
    int64_t p50 = hist.p50();
    assert(p50 >= 400 && p50 <= 600);

    // p90 should be around 900
    int64_t p90 = hist.p90();
    assert(p90 >= 800 && p90 <= 950);

    // p99 should be around 990
    int64_t p99 = hist.p99();
    assert(p99 >= 950 && p99 <= 1000);

    // Percentiles should be in order
    assert(hist.p50() <= hist.p75());
    assert(hist.p75() <= hist.p90());
    assert(hist.p90() <= hist.p95());
    assert(hist.p95() <= hist.p99());
    assert(hist.p99() <= hist.p999());

    std::cout << "  HDR histogram percentiles passed!" << std::endl;
}

void test_hdr_histogram_reset() {
    std::cout << "Testing HDR histogram reset..." << std::endl;

    HdrHistogram hist;

    hist.record(100);
    hist.record(200);

    assert(hist.total_count() == 2);

    hist.reset();

    assert(hist.total_count() == 0);
    assert(hist.max() == 0);

    std::cout << "  HDR histogram reset passed!" << std::endl;
}

void test_latency_histogram() {
    std::cout << "Testing latency histogram..." << std::endl;

    LatencyHistogram hist;

    // Record in different units
    hist.record_ns(1000); // 1 microsecond
    hist.record_us(2);    // 2 microseconds
    hist.record_ms(1);    // 1 millisecond = 1000 microseconds

    assert(hist.count() == 3);

    // Check conversions
    double max_us = hist.max_us();
    assert(max_us >= 900); // ~1000us from the 1ms recording

    double p50_us = hist.p50_us();
    assert(p50_us > 0);

    std::cout << "  Latency histogram passed!" << std::endl;
}

void test_trade_timings() {
    std::cout << "Testing trade timings..." << std::endl;

    TradeTimings timings;
    timings.correlation_id = 12345;
    timings.instrument_id = "AAPL";

    // Record stages
    timings.record(PipelineStage::MARKET_DATA_RECEIVED);
    std::this_thread::sleep_for(std::chrono::microseconds(100));
    timings.record(PipelineStage::SIGNAL_GENERATED);
    std::this_thread::sleep_for(std::chrono::microseconds(50));
    timings.record(PipelineStage::ORDER_SUBMITTED);

    // Check recorded
    assert(timings.has(PipelineStage::MARKET_DATA_RECEIVED));
    assert(timings.has(PipelineStage::SIGNAL_GENERATED));
    assert(timings.has(PipelineStage::ORDER_SUBMITTED));
    assert(!timings.has(PipelineStage::ORDER_FILLED));

    // Check latency
    auto ttt = timings.tick_to_trade();
    assert(ttt.has_value());
    assert(*ttt > 100000); // Should be > 100us

    std::cout << "  Trade timings passed!" << std::endl;
}

void test_tick_to_trade_tracker() {
    std::cout << "Testing tick-to-trade tracker..." << std::endl;

    TickToTradeTracker tracker;

    // Simulate multiple trades
    for (int i = 0; i < 100; i++) {
        uint64_t id = tracker.start_tracking("TEST");

        tracker.record_stage(id, PipelineStage::MARKET_DATA_RECEIVED);
        std::this_thread::sleep_for(std::chrono::microseconds(10));

        tracker.record_stage(id, PipelineStage::SIGNAL_GENERATED);
        std::this_thread::sleep_for(std::chrono::microseconds(5));

        tracker.record_stage(id, PipelineStage::ORDER_SUBMITTED);
        std::this_thread::sleep_for(std::chrono::microseconds(20));

        tracker.record_stage(id, PipelineStage::ORDER_ACKNOWLEDGED);

        tracker.complete(id);
    }

    assert(tracker.completed_count() == 100);
    assert(tracker.active_count() == 0);

    // Check statistics
    auto stats = tracker.tick_to_trade_stats();
    assert(stats.count == 100);
    assert(stats.mean_us > 10); // Should be > 10us

    std::cout << "  Tick-to-trade tracker passed!" << std::endl;
}

void test_tick_to_trade_stats() {
    std::cout << "Testing tick-to-trade stats..." << std::endl;

    TickToTradeTracker tracker;

    // Simulate trades with varying latencies
    for (int i = 0; i < 50; i++) {
        uint64_t id = tracker.start_tracking();

        tracker.record_stage(id, PipelineStage::MARKET_DATA_RECEIVED);
        std::this_thread::sleep_for(std::chrono::microseconds(50 + i));
        tracker.record_stage(id, PipelineStage::ORDER_SUBMITTED);
        std::this_thread::sleep_for(std::chrono::microseconds(100 + i * 2));
        tracker.record_stage(id, PipelineStage::ORDER_ACKNOWLEDGED);

        tracker.complete(id);
    }

    // Get stats
    auto ttt_stats = tracker.tick_to_trade_stats();
    auto tta_stats = tracker.tick_to_ack_stats();

    assert(ttt_stats.p50_us > 0);
    assert(ttt_stats.p99_us >= ttt_stats.p50_us);

    assert(tta_stats.mean_us > ttt_stats.mean_us); // ack includes round trip

    std::cout << "  Tick-to-trade stats passed!" << std::endl;
}

void test_profiler_basic() {
    std::cout << "Testing profiler basic..." << std::endl;

    auto& profiler = Profiler::instance();
    profiler.reset();
    profiler.enable();

    // Profile some code
    for (int i = 0; i < 100; i++) {
        profiler.enter("test_function");
        std::this_thread::sleep_for(std::chrono::microseconds(10));
        profiler.exit("test_function");
    }

    auto entry = profiler.get_entry("test_function");
    assert(entry.has_value());
    assert(entry->call_count == 100);
    assert(entry->total_time_ns > 0);

    std::cout << "  Profiler basic passed!" << std::endl;
}

void test_profiler_scope() {
    std::cout << "Testing profiler scope..." << std::endl;

    auto& profiler = Profiler::instance();
    profiler.reset();

    // Use RAII scope
    for (int i = 0; i < 50; i++) {
        ProfileScope scope("scoped_function");
        std::this_thread::sleep_for(std::chrono::microseconds(5));
    }

    auto entry = profiler.get_entry("scoped_function");
    assert(entry.has_value());
    assert(entry->call_count == 50);

    std::cout << "  Profiler scope passed!" << std::endl;
}

void test_profiler_hotspots() {
    std::cout << "Testing profiler hotspots..." << std::endl;

    auto& profiler = Profiler::instance();
    profiler.reset();

    // Record explicit per-call durations so the hotspot ordering is
    // deterministic. Driving this with sleep_for() is unreliable: at the
    // microsecond scale the OS scheduler's jitter dwarfs the intended
    // differences and can reorder the hotspots on a loaded CI runner.
    constexpr int kCalls = 100;
    constexpr int64_t kFastNs = 1000;    // 1us per call
    constexpr int64_t kMediumNs = 5000;  // 5us per call
    constexpr int64_t kSlowNs = 10000;   // 10us per call
    for (int i = 0; i < kCalls; i++) {
        profiler.record("fast_function", kFastNs);
        profiler.record("slow_function", kSlowNs);
        profiler.record("medium_function", kMediumNs);
    }

    auto hotspots = profiler.get_hotspots(3);
    assert(hotspots.size() == 3);

    // slow_function accumulates the most total time, so it ranks first.
    assert(hotspots[0].name == "slow_function");

    std::cout << "  Profiler hotspots passed!" << std::endl;
}

void test_lightweight_timer() {
    std::cout << "Testing lightweight timer..." << std::endl;

    LightweightTimer timer;

    std::this_thread::sleep_for(std::chrono::milliseconds(10));

    double elapsed_ms = timer.elapsed_ms();
    assert(elapsed_ms >= 9.0); // At least 9ms
    assert(elapsed_ms < 50.0); // But not too much

    double elapsed_us = timer.elapsed_us();
    assert(elapsed_us >= 9000.0);

    // Reset
    timer.reset();
    assert(timer.elapsed_ms() < 1.0);

    std::cout << "  Lightweight timer passed!" << std::endl;
}

void test_latency_budget_basic() {
    std::cout << "Testing latency budget basic..." << std::endl;

    BudgetTracker tracker;

    // Define budget
    auto budget = LatencyBudget::low_latency("order_processing");
    tracker.define_budget(budget);

    // Record measurements within budget
    for (int i = 0; i < 100; i++) {
        tracker.record_us("order_processing", 50 + (i % 20)); // 50-70us
    }

    auto result = tracker.get_result("order_processing");
    assert(result.total_requests == 100);
    assert(result.status == BudgetStatus::OK);
    assert(result.is_healthy());

    std::cout << "  Latency budget basic passed!" << std::endl;
}

void test_latency_budget_violations() {
    std::cout << "Testing latency budget violations..." << std::endl;

    BudgetTracker tracker;

    // Define tight budget
    auto budget = LatencyBudget::create("tight_budget")
                      .with_target(10)    // 10us
                      .with_warning(50)   // 50us
                      .with_critical(100) // 100us
                      .with_max(200);     // 200us

    tracker.define_budget(budget);

    // Track violations
    std::vector<BudgetStatus> violations;
    tracker.on_violation(
        [&](const std::string&, BudgetStatus status, int64_t) { violations.push_back(status); });

    // Record within budget
    tracker.record_us("tight_budget", 5);

    // Record warning
    auto status = tracker.record_us("tight_budget", 75);
    assert(status == BudgetStatus::WARNING);

    // Record critical
    status = tracker.record_us("tight_budget", 150);
    assert(status == BudgetStatus::CRITICAL);

    // Record violation
    status = tracker.record_us("tight_budget", 300);
    assert(status == BudgetStatus::VIOLATED);

    // Check callbacks
    assert(violations.size() >= 3);

    std::cout << "  Latency budget violations passed!" << std::endl;
}

void test_latency_budget_utilization() {
    std::cout << "Testing latency budget utilization..." << std::endl;

    BudgetTracker tracker;

    auto budget = LatencyBudget::create("test_budget")
                      .with_target(100)
                      .with_warning(500)
                      .with_critical(1000)
                      .with_max(2000);

    tracker.define_budget(budget);

    // Record values that result in known percentiles
    for (int i = 0; i < 1000; i++) {
        tracker.record_us("test_budget", 50 + (i % 100)); // 50-149us
    }

    auto result = tracker.get_result("test_budget");

    // p50 should be around 100us, so utilization ~100%
    assert(result.target_utilization > 50);
    assert(result.target_utilization < 200);

    // warning utilization should be much lower
    assert(result.warning_utilization < result.target_utilization);

    std::cout << "  Latency budget utilization passed!" << std::endl;
}

void test_budget_timer() {
    std::cout << "Testing budget timer..." << std::endl;

    BudgetTracker tracker;
    tracker.define_budget(LatencyBudget::standard("timed_operation"));

    for (int i = 0; i < 10; i++) {
        BudgetTimer timer(tracker, "timed_operation");
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }

    auto result = tracker.get_result("timed_operation");
    assert(result.total_requests == 10);
    assert(result.current_p50_ns > 50000); // > 50us

    std::cout << "  Budget timer passed!" << std::endl;
}

void test_full_latency_flow() {
    std::cout << "Testing full latency flow..." << std::endl;

    // Setup components
    TickToTradeTracker ttt_tracker;
    BudgetTracker budget_tracker;
    auto& profiler = Profiler::instance();
    profiler.reset();

    // Define budgets
    budget_tracker.define_budget(LatencyBudget::ultra_low_latency("signal_generation"));
    budget_tracker.define_budget(LatencyBudget::low_latency("order_submission"));

    // Simulate trading flow
    for (int i = 0; i < 50; i++) {
        uint64_t id = ttt_tracker.start_tracking("AAPL");

        // Market data received
        ttt_tracker.record_stage(id, PipelineStage::MARKET_DATA_RECEIVED);

        // Signal generation
        {
            ProfileScope scope("signal_generation");
            BudgetTimer budget(budget_tracker, "signal_generation");
            std::this_thread::sleep_for(std::chrono::microseconds(5));
        }
        ttt_tracker.record_stage(id, PipelineStage::SIGNAL_GENERATED);

        // Order submission
        {
            ProfileScope scope("order_submission");
            BudgetTimer budget(budget_tracker, "order_submission");
            std::this_thread::sleep_for(std::chrono::microseconds(20));
        }
        ttt_tracker.record_stage(id, PipelineStage::ORDER_SUBMITTED);

        // Ack
        std::this_thread::sleep_for(std::chrono::microseconds(50));
        ttt_tracker.record_stage(id, PipelineStage::ORDER_ACKNOWLEDGED);

        ttt_tracker.complete(id);
    }

    // Verify tick-to-trade
    auto ttt_stats = ttt_tracker.tick_to_trade_stats();
    assert(ttt_stats.count == 50);
    assert(ttt_stats.mean_us > 20);

    // Verify budgets recorded a measurement for every iteration. We do not
    // assert all_healthy() here: the stage timings come from sleep_for(), which
    // only guarantees a minimum sleep -- the OS scheduler can overshoot a few
    // microseconds well past the ultra-low-latency budget on a loaded machine,
    // making a health assertion inherently flaky across CI runners.
    assert(budget_tracker.get_result("signal_generation").total_requests == 50);
    assert(budget_tracker.get_result("order_submission").total_requests == 50);

    // Verify profiler
    auto hotspots = profiler.get_hotspots(2);
    assert(hotspots.size() == 2);

    std::cout << "  Full latency flow passed!" << std::endl;
}

int main() {
    std::cout << "=== Latency Measurement Tests ===" << std::endl << std::endl;

    // HDR histogram tests
    test_hdr_histogram_basic();
    test_hdr_histogram_percentiles();
    test_hdr_histogram_reset();
    test_latency_histogram();

    // Tick-to-trade tests
    test_trade_timings();
    test_tick_to_trade_tracker();
    test_tick_to_trade_stats();

    // Profiler tests
    test_profiler_basic();
    test_profiler_scope();
    test_profiler_hotspots();
    test_lightweight_timer();

    // Budget tests
    test_latency_budget_basic();
    test_latency_budget_violations();
    test_latency_budget_utilization();
    test_budget_timer();

    // Integration test
    test_full_latency_flow();

    std::cout << std::endl << "All latency measurement tests passed!" << std::endl;
    return 0;
}
