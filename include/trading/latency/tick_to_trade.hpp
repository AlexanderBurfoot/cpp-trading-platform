#pragma once
/**
 * @file tick_to_trade.hpp
 * @brief End-to-end latency tracking (tick-to-trade)
 * 
 * Tracks latency through the complete trading pipeline:
 * - Market data receipt → Signal generation
 * - Signal generation → Order creation
 * - Order creation → Order submission
 * - Order submission → Exchange acknowledgement
 * - Full tick-to-trade measurement
 */

#ifndef TRADING_LATENCY_TICK_TO_TRADE_HPP
#define TRADING_LATENCY_TICK_TO_TRADE_HPP

#include "hdr_histogram.hpp"
#include <string>
#include <unordered_map>
#include <vector>
#include <chrono>
#include <mutex>
#include <atomic>
#include <optional>

namespace trading::latency {

//=============================================================================
// Timestamps
//=============================================================================

using Clock = std::chrono::steady_clock;
using Timestamp = Clock::time_point;
using Nanoseconds = std::chrono::nanoseconds;

inline Timestamp now() {
    return Clock::now();
}

inline int64_t to_nanos(Timestamp ts) {
    return ts.time_since_epoch().count();
}

inline int64_t elapsed_nanos(Timestamp start, Timestamp end) {
    return std::chrono::duration_cast<Nanoseconds>(end - start).count();
}

//=============================================================================
// Pipeline Stages
//=============================================================================

enum class PipelineStage : uint8_t {
    MARKET_DATA_RECEIVED = 0, // Raw market data received from exchange
    MARKET_DATA_PARSED = 1,   // Market data parsed and normalized
    BOOK_UPDATED = 2,         // Order book updated
    SIGNAL_GENERATED = 3,     // Trading signal generated
    ORDER_CREATED = 4,        // Order object created
    RISK_CHECKED = 5,         // Risk checks completed
    ORDER_SUBMITTED = 6,      // Order sent to exchange
    ORDER_ACKNOWLEDGED = 7,   // Exchange acknowledgement received
    ORDER_FILLED = 8,         // Order filled (partial or complete)
};

inline std::string stage_name(PipelineStage stage) {
    switch (stage) {
    case PipelineStage::MARKET_DATA_RECEIVED:
        return "MARKET_DATA_RECEIVED";
    case PipelineStage::MARKET_DATA_PARSED:
        return "MARKET_DATA_PARSED";
    case PipelineStage::BOOK_UPDATED:
        return "BOOK_UPDATED";
    case PipelineStage::SIGNAL_GENERATED:
        return "SIGNAL_GENERATED";
    case PipelineStage::ORDER_CREATED:
        return "ORDER_CREATED";
    case PipelineStage::RISK_CHECKED:
        return "RISK_CHECKED";
    case PipelineStage::ORDER_SUBMITTED:
        return "ORDER_SUBMITTED";
    case PipelineStage::ORDER_ACKNOWLEDGED:
        return "ORDER_ACKNOWLEDGED";
    case PipelineStage::ORDER_FILLED:
        return "ORDER_FILLED";
    default:
        return "UNKNOWN";
    }
}

constexpr int STAGE_COUNT = 9;

//=============================================================================
// Trade Timing Record
//=============================================================================

struct TradeTimings {
    uint64_t correlation_id = 0;
    std::string instrument_id;

    // Timestamps for each stage
    std::array<Timestamp, STAGE_COUNT> timestamps{};
    std::array<bool, STAGE_COUNT> recorded{};

    /// Record timestamp for a stage
    void record(PipelineStage stage) {
        int idx = static_cast<int>(stage);
        timestamps[idx] = now();
        recorded[idx] = true;
    }

    /// Record with explicit timestamp
    void record(PipelineStage stage, Timestamp ts) {
        int idx = static_cast<int>(stage);
        timestamps[idx] = ts;
        recorded[idx] = true;
    }

    /// Check if stage was recorded
    bool has(PipelineStage stage) const { return recorded[static_cast<int>(stage)]; }

    /// Get timestamp for stage
    std::optional<Timestamp> get(PipelineStage stage) const {
        int idx = static_cast<int>(stage);
        if (recorded[idx]) return timestamps[idx];
        return std::nullopt;
    }

    /// Get latency between two stages (nanoseconds)
    std::optional<int64_t> latency_between(PipelineStage from, PipelineStage to) const {
        int from_idx = static_cast<int>(from);
        int to_idx = static_cast<int>(to);

        if (!recorded[from_idx] || !recorded[to_idx]) return std::nullopt;

        return elapsed_nanos(timestamps[from_idx], timestamps[to_idx]);
    }

    /// Total tick-to-trade latency
    std::optional<int64_t> tick_to_trade() const {
        return latency_between(PipelineStage::MARKET_DATA_RECEIVED, PipelineStage::ORDER_SUBMITTED);
    }

    /// Total tick-to-ack latency
    std::optional<int64_t> tick_to_ack() const {
        return latency_between(PipelineStage::MARKET_DATA_RECEIVED,
                               PipelineStage::ORDER_ACKNOWLEDGED);
    }

    /// Total tick-to-fill latency
    std::optional<int64_t> tick_to_fill() const {
        return latency_between(PipelineStage::MARKET_DATA_RECEIVED, PipelineStage::ORDER_FILLED);
    }
};

//=============================================================================
// Tick-to-Trade Tracker
//=============================================================================

class TickToTradeTracker {
public:
    TickToTradeTracker() {
        // Initialize histograms for each stage transition
        for (int i = 0; i < STAGE_COUNT - 1; i++) {
            stage_histograms_.emplace_back();
        }
    }

    //=========================================================================
    // Recording
    //=========================================================================

    /// Start tracking a new trade
    uint64_t start_tracking(const std::string& instrument_id = "") {
        std::lock_guard<std::mutex> lock(mutex_);

        uint64_t id = ++next_id_;

        TradeTimings timings;
        timings.correlation_id = id;
        timings.instrument_id = instrument_id;

        active_timings_[id] = timings;

        return id;
    }

    /// Record a stage timestamp
    void record_stage(uint64_t correlation_id, PipelineStage stage) {
        std::lock_guard<std::mutex> lock(mutex_);

        auto it = active_timings_.find(correlation_id);
        if (it != active_timings_.end()) {
            it->second.record(stage);
        }
    }

    /// Record a stage with explicit timestamp
    void record_stage(uint64_t correlation_id, PipelineStage stage, Timestamp ts) {
        std::lock_guard<std::mutex> lock(mutex_);

        auto it = active_timings_.find(correlation_id);
        if (it != active_timings_.end()) {
            it->second.record(stage, ts);
        }
    }

    /// Complete tracking and aggregate stats
    void complete(uint64_t correlation_id) {
        std::lock_guard<std::mutex> lock(mutex_);

        auto it = active_timings_.find(correlation_id);
        if (it == active_timings_.end()) return;

        const auto& timings = it->second;

        // Record latencies for each consecutive stage pair
        for (int i = 0; i < STAGE_COUNT - 1; i++) {
            PipelineStage from = static_cast<PipelineStage>(i);
            PipelineStage to = static_cast<PipelineStage>(i + 1);

            auto latency = timings.latency_between(from, to);
            if (latency) {
                stage_histograms_[i].record_ns(*latency);
            }
        }

        // Record tick-to-trade
        auto ttt = timings.tick_to_trade();
        if (ttt) {
            tick_to_trade_histogram_.record_ns(*ttt);
        }

        // Record tick-to-ack
        auto tta = timings.tick_to_ack();
        if (tta) {
            tick_to_ack_histogram_.record_ns(*tta);
        }

        // Keep in history
        completed_timings_.push_back(timings);
        while (completed_timings_.size() > max_history_) {
            completed_timings_.erase(completed_timings_.begin());
        }

        active_timings_.erase(it);
        completed_count_++;
    }

    /// Cancel tracking
    void cancel(uint64_t correlation_id) {
        std::lock_guard<std::mutex> lock(mutex_);
        active_timings_.erase(correlation_id);
    }

    //=========================================================================
    // Queries
    //=========================================================================

    /// Get tick-to-trade histogram
    const LatencyHistogram& tick_to_trade_latency() const { return tick_to_trade_histogram_; }

    /// Get tick-to-ack histogram
    const LatencyHistogram& tick_to_ack_latency() const { return tick_to_ack_histogram_; }

    /// Get latency histogram for stage transition
    const LatencyHistogram& stage_latency(PipelineStage from, PipelineStage to) const {
        int from_idx = static_cast<int>(from);
        int to_idx = static_cast<int>(to);

        if (to_idx == from_idx + 1 && from_idx < STAGE_COUNT - 1) {
            return stage_histograms_[from_idx];
        }

        // Return empty histogram for invalid transitions
        static LatencyHistogram empty;
        return empty;
    }

    /// Get recent timings
    std::vector<TradeTimings> recent_timings(size_t count = 100) const {
        std::lock_guard<std::mutex> lock(mutex_);

        size_t n = std::min(count, completed_timings_.size());
        return std::vector<TradeTimings>(completed_timings_.end() - n, completed_timings_.end());
    }

    /// Get active count
    size_t active_count() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return active_timings_.size();
    }

    /// Get completed count
    uint64_t completed_count() const { return completed_count_; }

    //=========================================================================
    // Statistics Summary
    //=========================================================================

    struct LatencyStats {
        double p50_us = 0;
        double p90_us = 0;
        double p99_us = 0;
        double p999_us = 0;
        double max_us = 0;
        double mean_us = 0;
        int64_t count = 0;
    };

    LatencyStats tick_to_trade_stats() const {
        LatencyStats stats;
        stats.p50_us = tick_to_trade_histogram_.p50_us();
        stats.p90_us = tick_to_trade_histogram_.p90_us();
        stats.p99_us = tick_to_trade_histogram_.p99_us();
        stats.p999_us = tick_to_trade_histogram_.p999_us();
        stats.max_us = tick_to_trade_histogram_.max_us();
        stats.mean_us = tick_to_trade_histogram_.mean_us();
        stats.count = tick_to_trade_histogram_.count();
        return stats;
    }

    LatencyStats tick_to_ack_stats() const {
        LatencyStats stats;
        stats.p50_us = tick_to_ack_histogram_.p50_us();
        stats.p90_us = tick_to_ack_histogram_.p90_us();
        stats.p99_us = tick_to_ack_histogram_.p99_us();
        stats.p999_us = tick_to_ack_histogram_.p999_us();
        stats.max_us = tick_to_ack_histogram_.max_us();
        stats.mean_us = tick_to_ack_histogram_.mean_us();
        stats.count = tick_to_ack_histogram_.count();
        return stats;
    }

    //=========================================================================
    // Reset
    //=========================================================================

    void reset() {
        std::lock_guard<std::mutex> lock(mutex_);

        active_timings_.clear();
        completed_timings_.clear();
        completed_count_ = 0;

        tick_to_trade_histogram_.reset();
        tick_to_ack_histogram_.reset();

        for (auto& h : stage_histograms_) {
            h.reset();
        }
    }

    void set_max_history(size_t max) { max_history_ = max; }

private:
    mutable std::mutex mutex_;

    std::unordered_map<uint64_t, TradeTimings> active_timings_;
    std::vector<TradeTimings> completed_timings_;

    std::atomic<uint64_t> next_id_{0};
    std::atomic<uint64_t> completed_count_{0};

    size_t max_history_ = 10000;

    LatencyHistogram tick_to_trade_histogram_;
    LatencyHistogram tick_to_ack_histogram_;
    std::vector<LatencyHistogram> stage_histograms_;
};

//=============================================================================
// RAII Stage Timer
//=============================================================================

class StageTimer {
public:
    StageTimer(TickToTradeTracker& tracker, uint64_t correlation_id, PipelineStage start_stage,
               PipelineStage end_stage)
        : tracker_(tracker), correlation_id_(correlation_id), start_stage_(start_stage),
          end_stage_(end_stage) {
        tracker_.record_stage(correlation_id_, start_stage_);
    }

    ~StageTimer() { tracker_.record_stage(correlation_id_, end_stage_); }

    // Prevent copy
    StageTimer(const StageTimer&) = delete;
    StageTimer& operator=(const StageTimer&) = delete;

private:
    TickToTradeTracker& tracker_;
    uint64_t correlation_id_;
    PipelineStage start_stage_;
    PipelineStage end_stage_;
};

} // namespace trading::latency

#endif // TRADING_LATENCY_TICK_TO_TRADE_HPP
