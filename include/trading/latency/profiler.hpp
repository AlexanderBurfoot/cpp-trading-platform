#pragma once
/**
 * @file profiler.hpp
 * @brief Code profiling and hotspot detection
 * 
 * Provides profiling infrastructure:
 * - Function-level timing
 * - Call counting
 * - Hierarchical profiling (call trees)
 * - Hotspot identification
 * - Overhead minimization
 */

#ifndef TRADING_LATENCY_PROFILER_HPP
#define TRADING_LATENCY_PROFILER_HPP

#include "hdr_histogram.hpp"
#include <string>
#include <unordered_map>
#include <vector>
#include <chrono>
#include <mutex>
#include <atomic>
#include <thread>
#include <stack>
#include <algorithm>
#include <sstream>
#include <iomanip>

namespace trading::latency {

//=============================================================================
// Profile Entry
//=============================================================================

struct ProfileEntry {
    std::string name;
    std::string file;
    int line = 0;

    uint64_t call_count = 0;
    int64_t total_time_ns = 0;
    int64_t self_time_ns = 0;
    int64_t min_time_ns = std::numeric_limits<int64_t>::max();
    int64_t max_time_ns = 0;

    // For hierarchical profiling
    std::string parent;
    std::unordered_map<std::string, uint64_t> children_time;

    void record(int64_t duration_ns) {
        call_count++;
        total_time_ns += duration_ns;

        if (duration_ns < min_time_ns) min_time_ns = duration_ns;
        if (duration_ns > max_time_ns) max_time_ns = duration_ns;
    }

    double avg_time_us() const {
        if (call_count == 0) return 0.0;
        return static_cast<double>(total_time_ns) / call_count / 1000.0;
    }

    double total_time_ms() const { return static_cast<double>(total_time_ns) / 1e6; }

    double self_time_ms() const { return static_cast<double>(self_time_ns) / 1e6; }
};

//=============================================================================
// Thread-local Profile Stack
//=============================================================================

struct ProfileFrame {
    std::string name;
    std::chrono::steady_clock::time_point start;
    int64_t children_time_ns = 0;
};

class ProfileStack {
public:
    void push(const std::string& name) {
        ProfileFrame frame;
        frame.name = name;
        frame.start = std::chrono::steady_clock::now();
        stack_.push(frame);
    }

    std::pair<std::string, int64_t> pop() {
        if (stack_.empty()) return {"", 0};

        auto frame = stack_.top();
        stack_.pop();

        auto end = std::chrono::steady_clock::now();
        int64_t total_ns =
            std::chrono::duration_cast<std::chrono::nanoseconds>(end - frame.start).count();
        int64_t self_ns = total_ns - frame.children_time_ns;

        // Add to parent's children time
        if (!stack_.empty()) {
            stack_.top().children_time_ns += total_ns;
        }

        return {frame.name, self_ns};
    }

    std::string current() const { return stack_.empty() ? "" : stack_.top().name; }

    bool empty() const { return stack_.empty(); }
    size_t depth() const { return stack_.size(); }

private:
    std::stack<ProfileFrame> stack_;
};

//=============================================================================
// Profiler
//=============================================================================

class Profiler {
public:
    static Profiler& instance() {
        static Profiler profiler;
        return profiler;
    }

    //=========================================================================
    // Recording
    //=========================================================================

    /// Enter a profiled section
    void enter(const std::string& name, const std::string& file = "", int line = 0) {
        if (!enabled_) return;

        get_stack().push(name);

        // Ensure entry exists
        std::lock_guard<std::mutex> lock(mutex_);
        if (entries_.find(name) == entries_.end()) {
            auto& entry = entries_[name];
            entry.name = name;
            entry.file = file;
            entry.line = line;
        }
    }

    /// Exit a profiled section
    void exit(const std::string& name) {
        if (!enabled_) return;

        auto& stack = get_stack();
        auto [popped_name, self_ns] = stack.pop();

        if (popped_name != name) {
            // Mismatched enter/exit - log error
            return;
        }

        // Record timing
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = entries_.find(name);
        if (it != entries_.end()) {
            int64_t total_ns = self_ns; // Already calculated
            it->second.record(total_ns);
            it->second.self_time_ns += self_ns;
        }
    }

    /// Record a complete measurement directly
    void record(const std::string& name, int64_t duration_ns) {
        if (!enabled_) return;

        std::lock_guard<std::mutex> lock(mutex_);
        auto& entry = entries_[name];
        if (entry.name.empty()) entry.name = name;
        entry.record(duration_ns);
        entry.self_time_ns += duration_ns;
    }

    //=========================================================================
    // Queries
    //=========================================================================

    /// Get entry for a function
    std::optional<ProfileEntry> get_entry(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = entries_.find(name);
        if (it != entries_.end()) {
            return it->second;
        }
        return std::nullopt;
    }

    /// Get all entries
    std::vector<ProfileEntry> get_all_entries() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<ProfileEntry> result;
        result.reserve(entries_.size());

        for (const auto& [name, entry] : entries_) {
            result.push_back(entry);
        }

        return result;
    }

    /// Get hotspots (sorted by total time)
    std::vector<ProfileEntry> get_hotspots(size_t limit = 10) const {
        auto entries = get_all_entries();

        std::sort(entries.begin(), entries.end(), [](const ProfileEntry& a, const ProfileEntry& b) {
            return a.total_time_ns > b.total_time_ns;
        });

        if (entries.size() > limit) {
            entries.resize(limit);
        }

        return entries;
    }

    /// Get hotspots by self time
    std::vector<ProfileEntry> get_hotspots_by_self_time(size_t limit = 10) const {
        auto entries = get_all_entries();

        std::sort(entries.begin(), entries.end(), [](const ProfileEntry& a, const ProfileEntry& b) {
            return a.self_time_ns > b.self_time_ns;
        });

        if (entries.size() > limit) {
            entries.resize(limit);
        }

        return entries;
    }

    /// Get hotspots by call count
    std::vector<ProfileEntry> get_most_called(size_t limit = 10) const {
        auto entries = get_all_entries();

        std::sort(entries.begin(), entries.end(), [](const ProfileEntry& a, const ProfileEntry& b) {
            return a.call_count > b.call_count;
        });

        if (entries.size() > limit) {
            entries.resize(limit);
        }

        return entries;
    }

    //=========================================================================
    // Report Generation
    //=========================================================================

    std::string generate_report() const {
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(3);

        oss << "=== Profile Report ===\n\n";

        auto entries = get_all_entries();

        // Calculate totals
        int64_t total_time_ns = 0;
        uint64_t total_calls = 0;
        for (const auto& e : entries) {
            total_time_ns += e.total_time_ns;
            total_calls += e.call_count;
        }

        oss << "Total profiled time: " << total_time_ns / 1e6 << " ms\n";
        oss << "Total function calls: " << total_calls << "\n\n";

        // Sort by total time
        std::sort(entries.begin(), entries.end(), [](const ProfileEntry& a, const ProfileEntry& b) {
            return a.total_time_ns > b.total_time_ns;
        });

        oss << "Top functions by total time:\n";
        oss << std::setw(40) << std::left << "Function" << std::setw(12) << std::right << "Calls"
            << std::setw(12) << "Total(ms)" << std::setw(12) << "Self(ms)" << std::setw(12)
            << "Avg(us)" << std::setw(10) << "%" << "\n";
        oss << std::string(98, '-') << "\n";

        for (size_t i = 0; i < std::min(entries.size(), size_t(20)); i++) {
            const auto& e = entries[i];
            double pct = total_time_ns > 0 ? 100.0 * e.total_time_ns / total_time_ns : 0.0;

            oss << std::setw(40) << std::left << e.name.substr(0, 39) << std::setw(12) << std::right
                << e.call_count << std::setw(12) << e.total_time_ms() << std::setw(12)
                << e.self_time_ms() << std::setw(12) << e.avg_time_us() << std::setw(9) << pct
                << "%\n";
        }

        return oss.str();
    }

    //=========================================================================
    // Control
    //=========================================================================

    void enable() { enabled_ = true; }
    void disable() { enabled_ = false; }
    bool is_enabled() const { return enabled_; }

    void reset() {
        std::lock_guard<std::mutex> lock(mutex_);
        entries_.clear();
    }

    size_t entry_count() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return entries_.size();
    }

private:
    Profiler() = default;

    ProfileStack& get_stack() {
        thread_local ProfileStack stack;
        return stack;
    }

    mutable std::mutex mutex_;
    std::unordered_map<std::string, ProfileEntry> entries_;
    std::atomic<bool> enabled_{true};
};

//=============================================================================
// RAII Profile Scope
//=============================================================================

class ProfileScope {
public:
    explicit ProfileScope(const std::string& name, const std::string& file = "", int line = 0)
        : name_(name), start_(std::chrono::steady_clock::now()) {
        Profiler::instance().enter(name_, file, line);
    }

    ~ProfileScope() { Profiler::instance().exit(name_); }

    // Prevent copy
    ProfileScope(const ProfileScope&) = delete;
    ProfileScope& operator=(const ProfileScope&) = delete;

private:
    std::string name_;
    std::chrono::steady_clock::time_point start_;
};

//=============================================================================
// Lightweight Timer (no profiler overhead)
//=============================================================================

class LightweightTimer {
public:
    LightweightTimer() : start_(std::chrono::steady_clock::now()) {}

    void reset() { start_ = std::chrono::steady_clock::now(); }

    int64_t elapsed_ns() const {
        auto end = std::chrono::steady_clock::now();
        return std::chrono::duration_cast<std::chrono::nanoseconds>(end - start_).count();
    }

    double elapsed_us() const { return elapsed_ns() / 1000.0; }

    double elapsed_ms() const { return elapsed_ns() / 1e6; }

    double elapsed_s() const { return elapsed_ns() / 1e9; }

private:
    std::chrono::steady_clock::time_point start_;
};

//=============================================================================
// Profile Macros
//=============================================================================

#ifdef ENABLE_PROFILING
#define PROFILE_FUNCTION()                                                                         \
    trading::latency::ProfileScope _profile_scope_(__func__, __FILE__, __LINE__)

#define PROFILE_SCOPE(name)                                                                        \
    trading::latency::ProfileScope _profile_scope_##__LINE__(name, __FILE__, __LINE__)

#define PROFILE_RECORD(name, duration_ns)                                                          \
    trading::latency::Profiler::instance().record(name, duration_ns)
#else
#define PROFILE_FUNCTION() ((void)0)
#define PROFILE_SCOPE(name) ((void)0)
#define PROFILE_RECORD(name, duration_ns) ((void)0)
#endif

} // namespace trading::latency

#endif // TRADING_LATENCY_PROFILER_HPP
