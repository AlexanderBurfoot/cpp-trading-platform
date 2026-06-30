#pragma once
/**
 * @file hdr_histogram.hpp
 * @brief High Dynamic Range (HDR) Histogram for latency measurement
 * 
 * Provides accurate latency recording across wide ranges:
 * - Configurable precision (significant figures)
 * - Sub-microsecond to hour range
 * - Accurate percentiles without pre-defined buckets
 * - Memory efficient logarithmic bucketing
 */

#ifndef TRADING_LATENCY_HDR_HISTOGRAM_HPP
#define TRADING_LATENCY_HDR_HISTOGRAM_HPP

#include <vector>
#include <cstdint>
#include <cmath>
#include <limits>
#include <algorithm>
#include <mutex>
#include <atomic>
#include <string>
#include <sstream>
#include <iomanip>
#include <memory>

namespace trading::latency {

//=============================================================================
// HDR Histogram
//=============================================================================

/**
 * High Dynamic Range Histogram
 * 
 * Records values with configurable precision across a wide dynamic range.
 * Uses logarithmic bucketing to achieve constant relative error.
 */
class HdrHistogram {
public:
    /**
     * Create HDR histogram
     * @param lowest_trackable Minimum value to track (e.g., 1 for nanoseconds)
     * @param highest_trackable Maximum value to track
     * @param significant_figures Number of significant figures (1-5)
     */
    HdrHistogram(int64_t lowest_trackable = 1,
                 int64_t highest_trackable = 3600000000LL, // 1 hour in microseconds
                 int significant_figures = 3)
        : lowest_trackable_(lowest_trackable), highest_trackable_(highest_trackable),
          significant_figures_(std::min(5, std::max(1, significant_figures))) {

        // Calculate sub-bucket configuration
        int64_t largest_value_with_single_unit_resolution = 2 * std::pow(10, significant_figures_);

        sub_bucket_count_magnitude_ =
            static_cast<int>(std::ceil(std::log2(largest_value_with_single_unit_resolution)));
        sub_bucket_half_count_magnitude_ = sub_bucket_count_magnitude_ - 1;

        unit_magnitude_ = static_cast<int>(std::floor(std::log2(lowest_trackable_)));
        if (unit_magnitude_ < 0) unit_magnitude_ = 0;

        sub_bucket_count_ = 1 << sub_bucket_count_magnitude_;
        sub_bucket_half_count_ = sub_bucket_count_ >> 1;
        sub_bucket_mask_ = (sub_bucket_count_ - 1) << unit_magnitude_;

        // Calculate bucket count
        int64_t smallest_untrackable = static_cast<int64_t>(sub_bucket_count_) << unit_magnitude_;
        int buckets_needed = 1;
        while (smallest_untrackable <= highest_trackable_) {
            smallest_untrackable <<= 1;
            buckets_needed++;
        }
        bucket_count_ = buckets_needed;

        // Calculate total count array size
        counts_array_length_ = (bucket_count_ + 1) * (sub_bucket_half_count_ + 1);
        counts_.resize(counts_array_length_, 0);
    }

    //=========================================================================
    // Recording
    //=========================================================================

    /// Record a value
    bool record(int64_t value) {
        if (value < 0) return false;

        int counts_index = get_counts_index(value);
        if (counts_index < 0 || counts_index >= static_cast<int>(counts_array_length_)) {
            return false;
        }

        std::lock_guard<std::mutex> lock(*mutex_);
        counts_[counts_index]++;
        total_count_++;

        if (value > max_value_) max_value_ = value;
        if (value < min_value_) min_value_ = value;

        return true;
    }

    /// Record with expected interval (for coordinated omission correction)
    bool record_with_expected_interval(int64_t value, int64_t expected_interval) {
        if (!record(value)) return false;

        if (expected_interval > 0 && value > expected_interval) {
            int64_t missing_value = value - expected_interval;
            while (missing_value >= expected_interval) {
                record(missing_value);
                missing_value -= expected_interval;
            }
        }
        return true;
    }

    /// Record multiple occurrences
    bool record_count(int64_t value, int64_t count) {
        if (value < 0 || count <= 0) return false;

        int counts_index = get_counts_index(value);
        if (counts_index < 0 || counts_index >= static_cast<int>(counts_array_length_)) {
            return false;
        }

        std::lock_guard<std::mutex> lock(*mutex_);
        counts_[counts_index] += count;
        total_count_ += count;

        if (value > max_value_) max_value_ = value;
        if (value < min_value_) min_value_ = value;

        return true;
    }

    //=========================================================================
    // Queries
    //=========================================================================

    /// Get value at percentile (0-100)
    int64_t value_at_percentile(double percentile) const {
        std::lock_guard<std::mutex> lock(*mutex_);

        if (total_count_ == 0) return 0;

        double requested_percentile = std::min(percentile, 100.0);
        int64_t count_at_percentile =
            static_cast<int64_t>((requested_percentile / 100.0) * total_count_ + 0.5);
        count_at_percentile = std::max(count_at_percentile, int64_t(1));

        int64_t total = 0;
        for (int i = 0; i < bucket_count_; i++) {
            int j_start = (i == 0) ? 0 : (sub_bucket_half_count_);
            for (int j = j_start; j < sub_bucket_count_; j++) {
                int index = counts_index_for(i, j);
                if (index >= static_cast<int>(counts_array_length_)) break;

                total += counts_[index];
                if (total >= count_at_percentile) {
                    return value_from_index(i, j);
                }
            }
        }

        return max_value_;
    }

    /// Common percentiles
    int64_t p50() const { return value_at_percentile(50.0); }
    int64_t p75() const { return value_at_percentile(75.0); }
    int64_t p90() const { return value_at_percentile(90.0); }
    int64_t p95() const { return value_at_percentile(95.0); }
    int64_t p99() const { return value_at_percentile(99.0); }
    int64_t p999() const { return value_at_percentile(99.9); }
    int64_t p9999() const { return value_at_percentile(99.99); }

    /// Get mean value
    double mean() const {
        std::lock_guard<std::mutex> lock(*mutex_);

        if (total_count_ == 0) return 0.0;

        int64_t total_value = 0;
        for (int i = 0; i < bucket_count_; i++) {
            int j_start = (i == 0) ? 0 : sub_bucket_half_count_;
            for (int j = j_start; j < sub_bucket_count_; j++) {
                int index = counts_index_for(i, j);
                if (index >= static_cast<int>(counts_array_length_)) break;

                int64_t count = counts_[index];
                if (count > 0) {
                    int64_t value = value_from_index(i, j);
                    total_value += value * count;
                }
            }
        }

        return static_cast<double>(total_value) / total_count_;
    }

    /// Get standard deviation
    double std_dev() const {
        std::lock_guard<std::mutex> lock(*mutex_);

        if (total_count_ == 0) return 0.0;

        double m = mean();
        double geometric_deviation_total = 0.0;

        for (int i = 0; i < bucket_count_; i++) {
            int j_start = (i == 0) ? 0 : sub_bucket_half_count_;
            for (int j = j_start; j < sub_bucket_count_; j++) {
                int index = counts_index_for(i, j);
                if (index >= static_cast<int>(counts_array_length_)) break;

                int64_t count = counts_[index];
                if (count > 0) {
                    double value = static_cast<double>(value_from_index(i, j));
                    double dev = value - m;
                    geometric_deviation_total += dev * dev * count;
                }
            }
        }

        return std::sqrt(geometric_deviation_total / total_count_);
    }

    int64_t min() const {
        std::lock_guard<std::mutex> lock(*mutex_);
        return total_count_ > 0 ? min_value_ : 0;
    }

    int64_t max() const {
        std::lock_guard<std::mutex> lock(*mutex_);
        return max_value_;
    }

    int64_t total_count() const {
        std::lock_guard<std::mutex> lock(*mutex_);
        return total_count_;
    }

    //=========================================================================
    // Operations
    //=========================================================================

    /// Reset histogram
    void reset() {
        std::lock_guard<std::mutex> lock(*mutex_);
        std::fill(counts_.begin(), counts_.end(), 0);
        total_count_ = 0;
        max_value_ = 0;
        min_value_ = std::numeric_limits<int64_t>::max();
    }

    /// Add another histogram's values
    void add(const HdrHistogram& other) {
        std::lock_guard<std::mutex> lock(*mutex_);
        std::lock_guard<std::mutex> other_lock(*other.mutex_);

        for (size_t i = 0; i < std::min(counts_.size(), other.counts_.size()); i++) {
            counts_[i] += other.counts_[i];
        }

        total_count_ += other.total_count_;
        max_value_ = std::max(max_value_, other.max_value_);
        min_value_ = std::min(min_value_, other.min_value_);
    }

    /// Create a copy
    HdrHistogram copy() const {
        std::lock_guard<std::mutex> lock(*mutex_);

        HdrHistogram result(lowest_trackable_, highest_trackable_, significant_figures_);
        result.counts_ = counts_;
        result.total_count_ = total_count_;
        result.max_value_ = max_value_;
        result.min_value_ = min_value_;
        return result;
    }

    // Default move operations
    HdrHistogram(HdrHistogram&&) = default;
    HdrHistogram& operator=(HdrHistogram&&) = default;

    // Delete copy (use copy() method instead)
    HdrHistogram(const HdrHistogram&) = delete;
    HdrHistogram& operator=(const HdrHistogram&) = delete;

    //=========================================================================
    // Output
    //=========================================================================

    /// Get percentile distribution as string
    std::string percentile_distribution() const {
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(3);

        oss << "Percentile Distribution:\n";
        oss << "  p50:    " << p50() << "\n";
        oss << "  p75:    " << p75() << "\n";
        oss << "  p90:    " << p90() << "\n";
        oss << "  p95:    " << p95() << "\n";
        oss << "  p99:    " << p99() << "\n";
        oss << "  p99.9:  " << p999() << "\n";
        oss << "  p99.99: " << p9999() << "\n";
        oss << "  max:    " << max() << "\n";
        oss << "  mean:   " << mean() << "\n";
        oss << "  stddev: " << std_dev() << "\n";
        oss << "  count:  " << total_count() << "\n";

        return oss.str();
    }

private:
    int get_counts_index(int64_t value) const {
        int bucket_index = get_bucket_index(value);
        int sub_bucket_index = get_sub_bucket_index(value, bucket_index);
        return counts_index_for(bucket_index, sub_bucket_index);
    }

    int get_bucket_index(int64_t value) const {
        int pow2ceiling = 64 - count_leading_zeros(value | sub_bucket_mask_);
        // Must use the half-count magnitude here (matches counts_index_for and the
        // canonical HdrHistogram). Using the full count magnitude shifts the index
        // down by one, producing negative bucket indices for small values that then
        // get dropped by the bounds check in record().
        return pow2ceiling - unit_magnitude_ - (sub_bucket_half_count_magnitude_ + 1);
    }

    int get_sub_bucket_index(int64_t value, int bucket_index) const {
        return static_cast<int>(value >> (bucket_index + unit_magnitude_));
    }

    int counts_index_for(int bucket_index, int sub_bucket_index) const {
        int bucket_base_index = (bucket_index + 1) << sub_bucket_half_count_magnitude_;
        int offset_in_bucket = sub_bucket_index - sub_bucket_half_count_;
        return bucket_base_index + offset_in_bucket;
    }

    int64_t value_from_index(int bucket_index, int sub_bucket_index) const {
        return static_cast<int64_t>(sub_bucket_index) << (bucket_index + unit_magnitude_);
    }

    static int count_leading_zeros(int64_t value) {
        if (value == 0) return 64;
        int n = 0;
        if ((value & 0xFFFFFFFF00000000LL) == 0) {
            n += 32;
            value <<= 32;
        }
        if ((value & 0xFFFF000000000000LL) == 0) {
            n += 16;
            value <<= 16;
        }
        if ((value & 0xFF00000000000000LL) == 0) {
            n += 8;
            value <<= 8;
        }
        if ((value & 0xF000000000000000LL) == 0) {
            n += 4;
            value <<= 4;
        }
        if ((value & 0xC000000000000000LL) == 0) {
            n += 2;
            value <<= 2;
        }
        if ((value & 0x8000000000000000LL) == 0) {
            n += 1;
        }
        return n;
    }

    int64_t lowest_trackable_;
    int64_t highest_trackable_;
    int significant_figures_;

    int unit_magnitude_;
    int sub_bucket_count_magnitude_;
    int sub_bucket_half_count_magnitude_;
    int sub_bucket_count_;
    int sub_bucket_half_count_;
    int64_t sub_bucket_mask_;
    int bucket_count_;
    size_t counts_array_length_;

    std::vector<int64_t> counts_;
    std::unique_ptr<std::mutex> mutex_{std::make_unique<std::mutex>()};

    int64_t total_count_ = 0;
    int64_t max_value_ = 0;
    int64_t min_value_ = std::numeric_limits<int64_t>::max();
};

//=============================================================================
// Latency Histogram (nanosecond precision)
//=============================================================================

class LatencyHistogram {
public:
    /// Create histogram for latency in nanoseconds
    LatencyHistogram() : histogram_(1, 3600000000000LL, 3) {} // 1ns to 1 hour

    /// Record latency in nanoseconds
    void record_ns(int64_t nanos) { histogram_.record(nanos); }

    /// Record latency in microseconds
    void record_us(int64_t micros) { histogram_.record(micros * 1000); }

    /// Record latency in milliseconds
    void record_ms(int64_t millis) { histogram_.record(millis * 1000000); }

    /// Record latency in seconds
    void record_s(double seconds) { histogram_.record(static_cast<int64_t>(seconds * 1e9)); }

    // Percentiles in nanoseconds
    int64_t p50_ns() const { return histogram_.p50(); }
    int64_t p90_ns() const { return histogram_.p90(); }
    int64_t p95_ns() const { return histogram_.p95(); }
    int64_t p99_ns() const { return histogram_.p99(); }
    int64_t p999_ns() const { return histogram_.p999(); }
    int64_t max_ns() const { return histogram_.max(); }
    int64_t min_ns() const { return histogram_.min(); }

    // Percentiles in microseconds
    double p50_us() const { return histogram_.p50() / 1000.0; }
    double p90_us() const { return histogram_.p90() / 1000.0; }
    double p95_us() const { return histogram_.p95() / 1000.0; }
    double p99_us() const { return histogram_.p99() / 1000.0; }
    double p999_us() const { return histogram_.p999() / 1000.0; }
    double max_us() const { return histogram_.max() / 1000.0; }
    double min_us() const { return histogram_.min() / 1000.0; }

    // Percentiles in milliseconds
    double p50_ms() const { return histogram_.p50() / 1e6; }
    double p90_ms() const { return histogram_.p90() / 1e6; }
    double p95_ms() const { return histogram_.p95() / 1e6; }
    double p99_ms() const { return histogram_.p99() / 1e6; }
    double p999_ms() const { return histogram_.p999() / 1e6; }

    double mean_ns() const { return histogram_.mean(); }
    double mean_us() const { return histogram_.mean() / 1000.0; }
    double mean_ms() const { return histogram_.mean() / 1e6; }

    int64_t count() const { return histogram_.total_count(); }

    void reset() { histogram_.reset(); }

    std::string summary() const { return histogram_.percentile_distribution(); }

private:
    HdrHistogram histogram_;
};

} // namespace trading::latency

#endif // TRADING_LATENCY_HDR_HISTOGRAM_HPP
