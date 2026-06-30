/**
 * @file test_signals.cpp
 * @brief Unit tests for live signal engine
 */

#include <trading/signals/feature_hub.hpp>
#include <trading/signals/feature_pipeline.hpp>
#include <trading/signals/signal_combiner.hpp>
#include <trading/signals/signal_decay.hpp>
#include <trading/signals/signal_publisher.hpp>
#include <trading/signals/alpha_capture.hpp>

#include <iostream>
#include <cassert>
#include <cmath>
#include <thread>
#include <chrono>

using namespace trading::signals;

constexpr double EPSILON = 1e-9;

void test_feature_hub_basic() {
    std::cout << "Testing feature hub basic operations..." << std::endl;

    FeatureHub hub;

    // Store scalar features
    hub.put_scalar("momentum", 1, 0.5);
    hub.put_scalar("momentum", 2, -0.3);
    hub.put_scalar("volatility", 1, 0.2);

    assert(hub.size() == 3);

    // Retrieve features
    auto f = hub.get("momentum", 1);
    assert(f.has_value());
    assert(std::abs(f->as_scalar() - 0.5) < EPSILON);

    double val = hub.get_scalar("momentum", 2, 0.0);
    assert(std::abs(val - (-0.3)) < EPSILON);

    // Missing feature
    val = hub.get_scalar("nonexistent", 1, 999.0);
    assert(std::abs(val - 999.0) < EPSILON);

    std::cout << "  Feature hub basic passed!" << std::endl;
}

void test_feature_hub_subscriptions() {
    std::cout << "Testing feature hub subscriptions..." << std::endl;

    FeatureHub hub;

    int callback_count = 0;
    std::string last_feature;

    hub.subscribe([&](const FeatureKey& key, const Feature& f) {
        callback_count++;
        last_feature = key.feature_name;
    });

    hub.put_scalar("signal_a", 1, 1.0);
    hub.put_scalar("signal_b", 2, 2.0);
    hub.put_scalar("signal_a", 3, 3.0);

    assert(callback_count == 3);
    assert(last_feature == "signal_a");

    std::cout << "  Feature hub subscriptions passed!" << std::endl;
}

void test_feature_hub_cross_sectional() {
    std::cout << "Testing feature hub cross-sectional..." << std::endl;

    FeatureHub hub;

    // Same feature for multiple instruments
    hub.put_scalar("return_1", 100, 0.01);
    hub.put_scalar("return_1", 101, -0.02);
    hub.put_scalar("return_1", 102, 0.03);
    hub.put_scalar("return_1", 103, 0.00);

    auto cross = hub.get_cross_sectional("return_1");
    assert(cross.size() == 4);
    assert(std::abs(cross[102].as_scalar() - 0.03) < EPSILON);

    std::cout << "  Feature hub cross-sectional passed!" << std::endl;
}

void test_feature_pipeline() {
    std::cout << "Testing feature pipeline..." << std::endl;

    FeatureHub hub;
    FeaturePipeline pipeline(hub);

    // Register standard calculators
    pipeline.register_standard_calculators();

    auto calculators = pipeline.list_calculators();
    assert(calculators.size() >= 5); // At least mid, spread, return, momentum, vol

    // Create market data
    MarketDataSnapshot data;
    data.instrument_id = 1;
    data.timestamp = now();
    data.bid = 99.0;
    data.ask = 101.0;
    data.bid_size = 1000;
    data.ask_size = 500;

    // Compute features
    pipeline.compute(1, data);

    // Check computed features
    double mid = hub.get_scalar("mid_price", 1);
    assert(std::abs(mid - 100.0) < EPSILON);

    double spread = hub.get_scalar("spread_bps", 1);
    assert(spread > 0); // Spread should be positive

    double imbalance = hub.get_scalar("order_imbalance", 1);
    assert(imbalance > 0); // More bids than asks

    std::cout << "  Feature pipeline passed!" << std::endl;
}

void test_feature_pipeline_with_history() {
    std::cout << "Testing feature pipeline with history..." << std::endl;

    FeatureHub hub;
    FeaturePipeline pipeline(hub);
    pipeline.register_standard_calculators();

    // Create historical data
    std::vector<MarketDataSnapshot> history;
    for (int i = 0; i < 30; i++) {
        MarketDataSnapshot snap;
        snap.instrument_id = 1;
        snap.bid = 100.0 + i * 0.1; // Trending up
        snap.ask = snap.bid + 0.1;
        history.push_back(snap);
    }

    // Current data
    MarketDataSnapshot current;
    current.instrument_id = 1;
    current.bid = 103.0;
    current.ask = 103.1;
    current.bid_size = 1000;
    current.ask_size = 1000;

    // Compute with history
    pipeline.compute(1, current, history);

    // Should have momentum (positive trend)
    double momentum = hub.get_scalar("momentum_10", 1, 0.0);
    assert(momentum > 0); // Uptrend

    // Should have volatility
    double vol = hub.get_scalar("volatility_20", 1, 0.0);
    assert(vol > 0);

    std::cout << "  Feature pipeline with history passed!" << std::endl;
}

void test_signal_normalizer() {
    std::cout << "Testing signal normalizer..." << std::endl;

    SignalNormalizer normalizer(NormalizationMethod::Z_SCORE);

    // Train on data
    for (int i = 0; i < 100; i++) {
        normalizer.update("signal1", i * 0.1); // 0 to 10
    }

    // Test normalization
    double norm = normalizer.normalize("signal1", 5.0); // Should be ~0 (middle)
    assert(std::abs(norm) < 0.5);

    norm = normalizer.normalize("signal1", 10.0); // Should be positive (high)
    assert(norm > 0);

    norm = normalizer.normalize("signal1", 0.0); // Should be negative (low)
    assert(norm < 0);

    // Exact z-score check: data is {0, 0.1, ..., 9.9}, mean 4.95.
    // Sample std dev (n-1) of an arithmetic sequence is ~2.901, so the
    // z-score of the mean is 0 and of an endpoint is computable exactly.
    {
        SignalNormalizer z(NormalizationMethod::Z_SCORE);
        const std::vector<double> xs = {2, 4, 4, 4, 5, 5, 7, 9};
        for (double x : xs)
            z.update("s", x);
        double mean = 5.0;            // sum 40 / 8
        double sample_std = 2.138090; // sqrt(32/7)
        double expected = (9.0 - mean) / sample_std;
        double got = z.normalize("s", 9.0);
        assert(std::abs(got - expected) < 1e-4); // catches the old Welford bug
    }

    // MIN_MAX must actually track the observed range, not stay pinned at +/-1e18.
    {
        SignalNormalizer mm(NormalizationMethod::MIN_MAX);
        for (int i = 0; i <= 10; ++i)
            mm.update("s", static_cast<double>(i));               // [0, 10]
        assert(std::abs(mm.normalize("s", 0.0) - (-1.0)) < 1e-9); // min -> -1
        assert(std::abs(mm.normalize("s", 10.0) - (1.0)) < 1e-9); // max -> +1
        assert(std::abs(mm.normalize("s", 5.0)) < 1e-9);          // mid -> 0
    }

    // Test rank normalization
    std::vector<double> values = {10, 30, 20, 40, 50};
    auto ranks = SignalNormalizer::rank_normalize(values);
    assert(ranks.size() == 5);
    assert(ranks[0] < ranks[1]); // 10 < 30
    assert(ranks[4] > ranks[3]); // 50 > 40

    std::cout << "  Signal normalizer passed!" << std::endl;
}

void test_signal_combiner() {
    std::cout << "Testing signal combiner..." << std::endl;

    SignalCombiner combiner;
    combiner.set_method(CombinationMethod::WEIGHTED);
    combiner.set_normalization(NormalizationMethod::NONE); // Skip normalization for test

    // Register signals with weights
    combiner.register_signal("momentum", 2.0);
    combiner.register_signal("value", 1.0);
    combiner.register_signal("quality", 1.0);

    // Create raw signals
    std::unordered_map<std::string, double> signals;
    signals["momentum"] = 0.5;
    signals["value"] = -0.2;
    signals["quality"] = 0.3;

    auto combined = combiner.combine(1, signals);

    assert(combined.instrument_id == 1);
    assert(combined.components.size() == 3);

    // Check direction (momentum dominates with 2x weight)
    // Weighted: (0.5*2 + -0.2*1 + 0.3*1) / 4 = (1.0 - 0.2 + 0.3) / 4 = 0.275
    assert(combined.value > 0);

    std::cout << "  Signal combiner passed!" << std::endl;
}

void test_signal_combiner_equal_weight() {
    std::cout << "Testing signal combiner equal weight..." << std::endl;

    SignalCombiner combiner;
    combiner.set_method(CombinationMethod::EQUAL_WEIGHT);
    combiner.set_normalization(NormalizationMethod::NONE);

    combiner.register_signal("s1", 1.0);
    combiner.register_signal("s2", 1.0);
    combiner.register_signal("s3", 1.0);

    std::unordered_map<std::string, double> signals;
    signals["s1"] = 1.0;
    signals["s2"] = 1.0;
    signals["s3"] = -1.0;

    auto combined = combiner.combine(1, signals);

    // (1 + 1 - 1) / 3 = 0.333...
    assert(std::abs(combined.value - 1.0 / 3.0) < 0.01);
    assert(combined.direction == 1); // Positive

    std::cout << "  Signal combiner equal weight passed!" << std::endl;
}

void test_decay_config() {
    std::cout << "Testing decay configuration..." << std::endl;

    // Exponential decay
    auto exp_decay = DecayConfig::exponential(60.0); // 60s half-life

    assert(std::abs(exp_decay.weight(0) - 1.0) < EPSILON); // Full weight at t=0
    assert(std::abs(exp_decay.weight(60) - 0.5) < 0.01);   // Half weight at half-life
    assert(exp_decay.weight(300) < 0.1);                   // Low weight after 5x half-life

    // Linear decay
    auto lin_decay = DecayConfig::linear(100.0); // 100s max age

    assert(std::abs(lin_decay.weight(0) - 1.0) < EPSILON);
    assert(std::abs(lin_decay.weight(50) - 0.5) < EPSILON);
    assert(std::abs(lin_decay.weight(100) - 0.0) < EPSILON);

    // Step decay
    auto step_decay = DecayConfig::step(60.0);

    assert(std::abs(step_decay.weight(30) - 1.0) < EPSILON); // Full before max
    assert(std::abs(step_decay.weight(90) - 0.0) < EPSILON); // Zero after max

    std::cout << "  Decay configuration passed!" << std::endl;
}

void test_signal_decay_manager() {
    std::cout << "Testing signal decay manager..." << std::endl;

    SignalDecayManager manager;
    manager.set_default_config(DecayConfig::exponential(1.0)); // 1s half-life for testing

    // Record signal
    manager.record("test_signal", 1.0);

    // Should be ~1.0 immediately
    assert(manager.is_valid("test_signal"));
    double val = manager.get("test_signal");
    assert(std::abs(val - 1.0) < 0.1);

    // Wait and check decay
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    val = manager.get("test_signal");
    assert(val < 1.0); // Should have decayed
    assert(val > 0.0); // But not zero yet

    std::cout << "  Signal decay manager passed!" << std::endl;
}

void test_time_weighted_aggregator() {
    std::cout << "Testing time-weighted aggregator..." << std::endl;

    TimeWeightedAggregator agg(DecayConfig::exponential(10.0));

    agg.add(10.0);
    agg.add(20.0);
    agg.add(30.0);

    double avg = agg.weighted_average();
    // Most recent values should have highest weight
    assert(avg > 15.0); // Biased toward recent
    assert(avg < 30.0);

    assert(std::abs(agg.latest() - 30.0) < EPSILON);
    assert(agg.size() == 3);

    std::cout << "  Time-weighted aggregator passed!" << std::endl;
}

void test_signal_publisher() {
    std::cout << "Testing signal publisher..." << std::endl;

    SignalPublisher publisher;

    int received_count = 0;
    uint64_t last_instrument = 0;

    // Subscribe
    auto sub_id = publisher.subscribe("test_sub", [&](const SignalEvent& event) {
        received_count++;
        last_instrument = event.instrument_id;
    });

    assert(publisher.subscription_count() == 1);

    // Publish signals
    CombinedSignal sig1;
    sig1.instrument_id = 100;
    sig1.value = 0.5;
    publisher.publish(sig1);

    CombinedSignal sig2;
    sig2.instrument_id = 200;
    sig2.value = -0.3;
    publisher.publish(sig2);

    assert(received_count == 2);
    assert(last_instrument == 200);

    // Unsubscribe
    publisher.unsubscribe(sub_id);
    assert(publisher.subscription_count() == 0);

    std::cout << "  Signal publisher passed!" << std::endl;
}

void test_publisher_filtering() {
    std::cout << "Testing publisher filtering..." << std::endl;

    SignalPublisher publisher;

    int filtered_count = 0;

    // Subscribe with filter - only instrument 100
    SubscriptionFilter filter;
    filter.instruments.insert(100);

    publisher.subscribe(
        "filtered_sub", [&](const SignalEvent& event) { filtered_count++; }, filter);

    // Publish to multiple instruments
    for (uint64_t id : {100, 200, 100, 300}) {
        CombinedSignal sig;
        sig.instrument_id = id;
        publisher.publish(sig);
    }

    assert(filtered_count == 2); // Only instrument 100

    std::cout << "  Publisher filtering passed!" << std::endl;
}

void test_ic_calculator() {
    std::cout << "Testing IC calculator..." << std::endl;

    ICCalculator calc;

    // Perfect positive correlation
    for (int i = 0; i < 100; i++) {
        calc.add(i * 0.01, i * 0.001); // Signal and return perfectly correlated
    }

    double ic = calc.pearson_ic();
    assert(ic > 0.99); // Should be ~1.0

    double hit = calc.hit_rate();
    assert(hit > 0.99); // All positive signals lead to positive returns

    // Reset and test negative correlation
    calc.clear();
    for (int i = 0; i < 100; i++) {
        calc.add(i * 0.01, -i * 0.001);
    }

    ic = calc.pearson_ic();
    assert(ic < -0.99); // Should be ~-1.0

    std::cout << "  IC calculator passed!" << std::endl;
}

void test_alpha_capture_tracker() {
    std::cout << "Testing alpha capture tracker..." << std::endl;

    AlphaCaptureTracker tracker;

    // Record observations directly
    for (int i = 0; i < 50; i++) {
        SignalObservation obs;
        obs.signal_name = "momentum";
        obs.instrument_id = 1;
        obs.signal_value = (i % 2 == 0) ? 0.1 : -0.1;
        obs.forward_return = obs.signal_value * 0.01; // Perfect prediction

        tracker.add_observation(obs);
    }

    double ic = tracker.get_ic("momentum");
    assert(ic > 0.9); // High IC

    double hit_rate = tracker.get_hit_rate("momentum");
    assert(hit_rate > 0.9);

    auto perf = tracker.get_performance("momentum");
    assert(perf.observations == 50);
    assert(perf.spearman_ic > 0.9);

    std::cout << "  Alpha capture tracker passed!" << std::endl;
}

void test_signal_attributor() {
    std::cout << "Testing signal attributor..." << std::endl;

    SignalAttributor attributor;

    // Create combined signals with components
    for (int i = 0; i < 100; i++) {
        CombinedSignal sig;
        sig.value = i * 0.01;

        AlphaSignal comp1;
        comp1.name = "momentum";
        comp1.normalized = i * 0.015; // Stronger predictor
        sig.components.push_back(comp1);
        sig.contributions["momentum"] = 0.6;

        AlphaSignal comp2;
        comp2.name = "value";
        // Non-monotonic (sawtooth) so its rank correlation with the monotonic
        // forward return is low — a genuinely weaker predictor than momentum,
        // which tracks the return monotonically (IC ~ 1.0).
        comp2.normalized = (i % 10) * 0.05;
        sig.components.push_back(comp2);
        sig.contributions["value"] = 0.4;

        double forward_return = i * 0.001;
        attributor.record(sig, forward_return);
    }

    auto report = attributor.get_attribution();

    assert(report.combined_ic > 0.9);
    assert(report.component_ics.count("momentum") > 0);
    assert(report.component_ics.count("value") > 0);

    // Momentum should have higher IC (more correlated with returns)
    assert(report.component_ics["momentum"] > report.component_ics["value"]);

    std::cout << "  Signal attributor passed!" << std::endl;
}

void test_full_signal_flow() {
    std::cout << "Testing full signal flow..." << std::endl;

    // Create components
    FeatureHub hub;
    FeaturePipeline pipeline(hub);
    SignalCombiner combiner;
    SignalPublisher publisher;
    AlphaCaptureTracker tracker;

    // Setup
    pipeline.register_standard_calculators();
    combiner.set_method(CombinationMethod::EQUAL_WEIGHT);
    combiner.set_normalization(NormalizationMethod::NONE);
    combiner.register_signal("mid_price", 1.0);
    combiner.register_signal("spread_bps", 1.0);

    // Subscribe to signals
    std::vector<CombinedSignal> received_signals;
    publisher.subscribe(
        "tracker", [&](const SignalEvent& event) { received_signals.push_back(event.signal); });

    // Process multiple instruments
    for (uint64_t inst = 1; inst <= 5; inst++) {
        MarketDataSnapshot data;
        data.instrument_id = inst;
        data.bid = 100.0 + inst;
        data.ask = 100.5 + inst;
        data.bid_size = 1000;
        data.ask_size = 500;

        // Compute features
        pipeline.compute(inst, data);

        // Combine signals
        auto signal = combiner.combine_from_hub(inst, hub, {"mid_price", "spread_bps"});

        // Publish
        publisher.publish(signal, "combined");
    }

    assert(received_signals.size() == 5);
    assert(pipeline.stats().total_updates == 5);
    assert(publisher.stats().events_published == 5);

    std::cout << "  Full signal flow passed!" << std::endl;
}

int main() {
    std::cout << "=== Live Signal Engine Tests ===" << std::endl << std::endl;

    test_feature_hub_basic();
    test_feature_hub_subscriptions();
    test_feature_hub_cross_sectional();
    test_feature_pipeline();
    test_feature_pipeline_with_history();
    test_signal_normalizer();
    test_signal_combiner();
    test_signal_combiner_equal_weight();
    test_decay_config();
    test_signal_decay_manager();
    test_time_weighted_aggregator();
    test_signal_publisher();
    test_publisher_filtering();
    test_ic_calculator();
    test_alpha_capture_tracker();
    test_signal_attributor();
    test_full_signal_flow();

    std::cout << std::endl << "All live signal engine tests passed!" << std::endl;
    return 0;
}
