#pragma once

/**
 * @file tca.hpp
 * @brief Transaction Cost Analysis (TCA)
 * 
 * Implements:
 * - Implementation shortfall analysis
 * - Slippage decomposition
 * - Benchmark comparison (VWAP, TWAP, arrival)
 * - Market impact estimation
 */

#ifndef TRADING_ATTRIBUTION_TCA_HPP
#define TRADING_ATTRIBUTION_TCA_HPP

#include "../types.hpp"
#include <vector>
#include <string>
#include <cmath>
#include <algorithm>
#include <numeric>
#include <unordered_map>

namespace trading::attribution {

//=============================================================================
// Execution Record
//=============================================================================

struct ExecutionRecord {
    uint64_t order_id = 0;
    uint64_t exec_id = 0;
    InstrumentId instrument;
    Timestamp timestamp;

    // Order details
    Quantity ordered_qty = 0;
    Quantity filled_qty = 0;
    double limit_price = 0.0;
    bool is_buy = true;

    // Prices
    double arrival_price = 0.0;  // Price at order submission
    double decision_price = 0.0; // Price at trading decision
    double exec_price = 0.0;     // Actual execution price
    double close_price = 0.0;    // End of day price

    // Benchmarks
    double vwap = 0.0;          // Volume-weighted average price
    double twap = 0.0;          // Time-weighted average price
    double interval_vwap = 0.0; // VWAP during execution window

    // Market data at execution
    double bid = 0.0;
    double ask = 0.0;
    double mid = 0.0;
    double spread = 0.0;
    double volatility = 0.0;
    double adv = 0.0; // Average daily volume

    // Costs
    double commission = 0.0;
    double fees = 0.0;

    // Derived (set by TCA)
    double participation_rate = 0.0; // % of volume
    double market_volume = 0.0;      // Volume during execution
};

//=============================================================================
// Cost Components
//=============================================================================

struct CostBreakdown {
    // In basis points
    double total_cost_bps = 0.0;

    // Explicit costs
    double commission_bps = 0.0;
    double fees_bps = 0.0;
    double explicit_total_bps = 0.0;

    // Implicit costs (slippage)
    double spread_cost_bps = 0.0;   // Half spread
    double market_impact_bps = 0.0; // Price movement due to trade
    double timing_cost_bps = 0.0;   // Delay/opportunity cost
    double implicit_total_bps = 0.0;

    // Implementation shortfall components
    double delay_cost_bps = 0.0;       // Decision to arrival
    double trading_cost_bps = 0.0;     // Arrival to execution
    double opportunity_cost_bps = 0.0; // Unfilled portion

    // In dollars
    double total_cost_dollars = 0.0;
    double explicit_dollars = 0.0;
    double implicit_dollars = 0.0;
};

//=============================================================================
// Benchmark Results
//=============================================================================

struct BenchmarkResult {
    std::string benchmark_name;
    double benchmark_price = 0.0;
    double exec_price = 0.0;
    double slippage_bps = 0.0; // Positive = underperformance
    double slippage_dollars = 0.0;
    bool beat_benchmark = false;
};

//=============================================================================
// TCA Summary
//=============================================================================

struct TCASummary {
    // Execution quality
    int total_orders = 0;
    int total_fills = 0;
    Quantity total_volume = 0;
    double total_notional = 0.0;
    double fill_rate = 0.0;

    // Cost summary
    CostBreakdown costs;

    // Benchmark performance
    std::vector<BenchmarkResult> benchmarks;

    // Statistics
    double avg_slippage_bps = 0.0;
    double median_slippage_bps = 0.0;
    double slippage_std_bps = 0.0;
    double best_execution_pct = 0.0; // % that beat arrival

    // By side
    double buy_slippage_bps = 0.0;
    double sell_slippage_bps = 0.0;

    // By size bucket
    std::map<std::string, double> slippage_by_size;
};

//=============================================================================
// TCA Analyzer
//=============================================================================

class TCAAnalyzer {
public:
    //=========================================================================
    // Data Input
    //=========================================================================

    void add_execution(const ExecutionRecord& exec) { executions_.push_back(exec); }

    void clear() { executions_.clear(); }

    //=========================================================================
    // Single Execution Analysis
    //=========================================================================

    /**
     * @brief Analyze a single execution
     */
    CostBreakdown analyze_execution(const ExecutionRecord& exec) const {
        CostBreakdown costs;

        double notional = exec.filled_qty * exec.exec_price;
        if (notional <= 0) return costs;

        // Explicit costs
        costs.commission_bps = (exec.commission / notional) * 10000;
        costs.fees_bps = (exec.fees / notional) * 10000;
        costs.explicit_total_bps = costs.commission_bps + costs.fees_bps;
        costs.explicit_dollars = exec.commission + exec.fees;

        // Spread cost (half spread)
        if (exec.spread > 0 && exec.mid > 0) {
            costs.spread_cost_bps = (exec.spread / 2 / exec.mid) * 10000;
        }

        // Implementation shortfall vs arrival
        if (exec.arrival_price > 0) {
            double price_diff = exec.is_buy ? (exec.exec_price - exec.arrival_price)
                                            : (exec.arrival_price - exec.exec_price);

            costs.trading_cost_bps = (price_diff / exec.arrival_price) * 10000;
        }

        // Delay cost (decision to arrival)
        if (exec.decision_price > 0) {
            double delay_diff = exec.is_buy ? (exec.arrival_price - exec.decision_price)
                                            : (exec.decision_price - exec.arrival_price);
            costs.delay_cost_bps = (delay_diff / exec.decision_price) * 10000;
        }

        // Opportunity cost (unfilled)
        if (exec.ordered_qty > exec.filled_qty && exec.close_price > 0 && exec.arrival_price > 0) {
            Quantity unfilled = exec.ordered_qty - exec.filled_qty;
            double opp_diff = exec.is_buy ? (exec.close_price - exec.arrival_price)
                                          : (exec.arrival_price - exec.close_price);
            costs.opportunity_cost_bps = (opp_diff / exec.arrival_price) * 10000 *
                                         (static_cast<double>(unfilled) / exec.ordered_qty);
        }

        // Market impact estimate (simplified square-root model)
        if (exec.adv > 0 && exec.volatility > 0) {
            double participation = static_cast<double>(exec.filled_qty) / exec.adv;
            costs.market_impact_bps = exec.volatility * std::sqrt(participation) * 10000;
        }

        // Timing cost (residual)
        costs.timing_cost_bps =
            costs.trading_cost_bps - costs.spread_cost_bps - costs.market_impact_bps;
        costs.timing_cost_bps = std::max(0.0, costs.timing_cost_bps);

        // Totals
        costs.implicit_total_bps =
            costs.spread_cost_bps + costs.market_impact_bps + costs.timing_cost_bps;
        costs.implicit_dollars = notional * costs.implicit_total_bps / 10000;

        costs.total_cost_bps = costs.explicit_total_bps + costs.implicit_total_bps;
        costs.total_cost_dollars = costs.explicit_dollars + costs.implicit_dollars;

        return costs;
    }

    /**
     * @brief Compare execution to benchmarks
     */
    std::vector<BenchmarkResult> compare_benchmarks(const ExecutionRecord& exec) const {
        std::vector<BenchmarkResult> results;

        double notional = exec.filled_qty * exec.exec_price;

        // Arrival price benchmark
        if (exec.arrival_price > 0) {
            BenchmarkResult arr;
            arr.benchmark_name = "Arrival";
            arr.benchmark_price = exec.arrival_price;
            arr.exec_price = exec.exec_price;
            arr.slippage_bps =
                calculate_slippage_bps(exec.exec_price, exec.arrival_price, exec.is_buy);
            arr.slippage_dollars = notional * arr.slippage_bps / 10000;
            arr.beat_benchmark = arr.slippage_bps < 0;
            results.push_back(arr);
        }

        // VWAP benchmark
        if (exec.vwap > 0) {
            BenchmarkResult vwap;
            vwap.benchmark_name = "VWAP";
            vwap.benchmark_price = exec.vwap;
            vwap.exec_price = exec.exec_price;
            vwap.slippage_bps = calculate_slippage_bps(exec.exec_price, exec.vwap, exec.is_buy);
            vwap.slippage_dollars = notional * vwap.slippage_bps / 10000;
            vwap.beat_benchmark = vwap.slippage_bps < 0;
            results.push_back(vwap);
        }

        // TWAP benchmark
        if (exec.twap > 0) {
            BenchmarkResult twap;
            twap.benchmark_name = "TWAP";
            twap.benchmark_price = exec.twap;
            twap.exec_price = exec.exec_price;
            twap.slippage_bps = calculate_slippage_bps(exec.exec_price, exec.twap, exec.is_buy);
            twap.slippage_dollars = notional * twap.slippage_bps / 10000;
            twap.beat_benchmark = twap.slippage_bps < 0;
            results.push_back(twap);
        }

        // Interval VWAP
        if (exec.interval_vwap > 0) {
            BenchmarkResult ivwap;
            ivwap.benchmark_name = "Interval VWAP";
            ivwap.benchmark_price = exec.interval_vwap;
            ivwap.exec_price = exec.exec_price;
            ivwap.slippage_bps =
                calculate_slippage_bps(exec.exec_price, exec.interval_vwap, exec.is_buy);
            ivwap.slippage_dollars = notional * ivwap.slippage_bps / 10000;
            ivwap.beat_benchmark = ivwap.slippage_bps < 0;
            results.push_back(ivwap);
        }

        // Close price
        if (exec.close_price > 0) {
            BenchmarkResult close;
            close.benchmark_name = "Close";
            close.benchmark_price = exec.close_price;
            close.exec_price = exec.exec_price;
            close.slippage_bps =
                calculate_slippage_bps(exec.exec_price, exec.close_price, exec.is_buy);
            close.slippage_dollars = notional * close.slippage_bps / 10000;
            close.beat_benchmark = close.slippage_bps < 0;
            results.push_back(close);
        }

        return results;
    }

    //=========================================================================
    // Portfolio Analysis
    //=========================================================================

    /**
     * @brief Generate full TCA summary
     */
    TCASummary generate_summary() const {
        TCASummary summary;

        if (executions_.empty()) return summary;

        std::vector<double> slippages;
        std::vector<double> buy_slippages, sell_slippages;

        CostBreakdown total_costs;
        std::map<std::string, std::vector<double>> size_buckets;

        int beat_arrival = 0;

        for (const auto& exec : executions_) {
            summary.total_orders++;
            if (exec.filled_qty > 0) summary.total_fills++;

            summary.total_volume += exec.filled_qty;
            double notional = exec.filled_qty * exec.exec_price;
            summary.total_notional += notional;

            // Analyze this execution
            auto costs = analyze_execution(exec);

            // Accumulate costs (weighted by notional)
            total_costs.commission_bps += costs.commission_bps * notional;
            total_costs.fees_bps += costs.fees_bps * notional;
            total_costs.spread_cost_bps += costs.spread_cost_bps * notional;
            total_costs.market_impact_bps += costs.market_impact_bps * notional;
            total_costs.timing_cost_bps += costs.timing_cost_bps * notional;
            total_costs.delay_cost_bps += costs.delay_cost_bps * notional;
            total_costs.trading_cost_bps += costs.trading_cost_bps * notional;
            total_costs.opportunity_cost_bps += costs.opportunity_cost_bps * notional;
            total_costs.explicit_dollars += costs.explicit_dollars;
            total_costs.implicit_dollars += costs.implicit_dollars;

            // Slippage vs arrival
            if (exec.arrival_price > 0) {
                double slip =
                    calculate_slippage_bps(exec.exec_price, exec.arrival_price, exec.is_buy);
                slippages.push_back(slip);

                if (exec.is_buy)
                    buy_slippages.push_back(slip);
                else
                    sell_slippages.push_back(slip);

                if (slip < 0) beat_arrival++;

                // Size bucket
                std::string bucket = get_size_bucket(exec.filled_qty, exec.adv);
                size_buckets[bucket].push_back(slip);
            }
        }

        // Normalize costs by total notional
        if (summary.total_notional > 0) {
            summary.costs.commission_bps = total_costs.commission_bps / summary.total_notional;
            summary.costs.fees_bps = total_costs.fees_bps / summary.total_notional;
            summary.costs.spread_cost_bps = total_costs.spread_cost_bps / summary.total_notional;
            summary.costs.market_impact_bps =
                total_costs.market_impact_bps / summary.total_notional;
            summary.costs.timing_cost_bps = total_costs.timing_cost_bps / summary.total_notional;
            summary.costs.delay_cost_bps = total_costs.delay_cost_bps / summary.total_notional;
            summary.costs.trading_cost_bps = total_costs.trading_cost_bps / summary.total_notional;
            summary.costs.opportunity_cost_bps =
                total_costs.opportunity_cost_bps / summary.total_notional;
        }

        summary.costs.explicit_total_bps = summary.costs.commission_bps + summary.costs.fees_bps;
        summary.costs.implicit_total_bps = summary.costs.spread_cost_bps +
                                           summary.costs.market_impact_bps +
                                           summary.costs.timing_cost_bps;
        summary.costs.total_cost_bps =
            summary.costs.explicit_total_bps + summary.costs.implicit_total_bps;
        summary.costs.explicit_dollars = total_costs.explicit_dollars;
        summary.costs.implicit_dollars = total_costs.implicit_dollars;
        summary.costs.total_cost_dollars =
            total_costs.explicit_dollars + total_costs.implicit_dollars;

        // Fill rate
        Quantity total_ordered = 0;
        for (const auto& exec : executions_)
            total_ordered += exec.ordered_qty;
        summary.fill_rate = total_ordered > 0
                                ? (static_cast<double>(summary.total_volume) / total_ordered) * 100
                                : 100;

        // Slippage statistics
        if (!slippages.empty()) {
            summary.avg_slippage_bps =
                std::accumulate(slippages.begin(), slippages.end(), 0.0) / slippages.size();

            std::vector<double> sorted = slippages;
            std::sort(sorted.begin(), sorted.end());
            summary.median_slippage_bps = sorted[sorted.size() / 2];

            double var = 0;
            for (double s : slippages)
                var += (s - summary.avg_slippage_bps) * (s - summary.avg_slippage_bps);
            summary.slippage_std_bps = std::sqrt(var / slippages.size());

            summary.best_execution_pct =
                (static_cast<double>(beat_arrival) / slippages.size()) * 100;
        }

        // By side
        if (!buy_slippages.empty()) {
            summary.buy_slippage_bps =
                std::accumulate(buy_slippages.begin(), buy_slippages.end(), 0.0) /
                buy_slippages.size();
        }
        if (!sell_slippages.empty()) {
            summary.sell_slippage_bps =
                std::accumulate(sell_slippages.begin(), sell_slippages.end(), 0.0) /
                sell_slippages.size();
        }

        // By size
        for (const auto& [bucket, slips] : size_buckets) {
            summary.slippage_by_size[bucket] =
                std::accumulate(slips.begin(), slips.end(), 0.0) / slips.size();
        }

        // Aggregate benchmark results
        std::map<std::string, std::vector<double>> benchmark_slips;
        for (const auto& exec : executions_) {
            auto benchmarks = compare_benchmarks(exec);
            for (const auto& b : benchmarks) {
                benchmark_slips[b.benchmark_name].push_back(b.slippage_bps);
            }
        }

        for (const auto& [name, slips] : benchmark_slips) {
            BenchmarkResult agg;
            agg.benchmark_name = name;
            agg.slippage_bps = std::accumulate(slips.begin(), slips.end(), 0.0) / slips.size();
            agg.slippage_dollars = summary.total_notional * agg.slippage_bps / 10000;
            agg.beat_benchmark = agg.slippage_bps < 0;
            summary.benchmarks.push_back(agg);
        }

        return summary;
    }

    const std::vector<ExecutionRecord>& executions() const { return executions_; }

private:
    double calculate_slippage_bps(double exec_price, double benchmark, bool is_buy) const {
        // Positive slippage = worse than benchmark
        if (is_buy) {
            return ((exec_price - benchmark) / benchmark) * 10000;
        } else {
            return ((benchmark - exec_price) / benchmark) * 10000;
        }
    }

    std::string get_size_bucket(Quantity qty, double adv) const {
        if (adv <= 0) return "Unknown";
        double pct = (static_cast<double>(qty) / adv) * 100;
        if (pct < 0.5) return "<0.5%";
        if (pct < 1.0) return "0.5-1%";
        if (pct < 2.5) return "1-2.5%";
        if (pct < 5.0) return "2.5-5%";
        return ">5%";
    }

private:
    std::vector<ExecutionRecord> executions_;
};

//=============================================================================
// TCA Report Formatter
//=============================================================================

class TCAFormatter {
public:
    static std::string format_summary(const TCASummary& summary) {
        std::ostringstream ss;
        ss << std::fixed << std::setprecision(2);

        ss << "═══════════════════════════════════════════════════════════════\n";
        ss << "                 TRANSACTION COST ANALYSIS\n";
        ss << "═══════════════════════════════════════════════════════════════\n\n";

        ss << "EXECUTION SUMMARY\n";
        ss << "───────────────────────────────────────────────────────────────\n";
        ss << "  Orders:           " << summary.total_orders << "\n";
        ss << "  Fills:            " << summary.total_fills << "\n";
        ss << "  Volume:           " << summary.total_volume << " shares\n";
        ss << "  Notional:         $" << summary.total_notional << "\n";
        ss << "  Fill Rate:        " << summary.fill_rate << "%\n\n";

        ss << "COST BREAKDOWN (bps)\n";
        ss << "───────────────────────────────────────────────────────────────\n";
        ss << "  Explicit Costs:\n";
        ss << "    Commission:     " << summary.costs.commission_bps << "\n";
        ss << "    Fees:           " << summary.costs.fees_bps << "\n";
        ss << "    Subtotal:       " << summary.costs.explicit_total_bps << "\n\n";
        ss << "  Implicit Costs:\n";
        ss << "    Spread:         " << summary.costs.spread_cost_bps << "\n";
        ss << "    Market Impact:  " << summary.costs.market_impact_bps << "\n";
        ss << "    Timing:         " << summary.costs.timing_cost_bps << "\n";
        ss << "    Subtotal:       " << summary.costs.implicit_total_bps << "\n\n";
        ss << "  TOTAL COST:       " << summary.costs.total_cost_bps << " bps";
        ss << " ($" << summary.costs.total_cost_dollars << ")\n\n";

        ss << "SLIPPAGE ANALYSIS\n";
        ss << "───────────────────────────────────────────────────────────────\n";
        ss << "  Average:          " << summary.avg_slippage_bps << " bps\n";
        ss << "  Median:           " << summary.median_slippage_bps << " bps\n";
        ss << "  Std Dev:          " << summary.slippage_std_bps << " bps\n";
        ss << "  Best Exec %:      " << summary.best_execution_pct << "%\n";
        ss << "  Buy Side:         " << summary.buy_slippage_bps << " bps\n";
        ss << "  Sell Side:        " << summary.sell_slippage_bps << " bps\n\n";

        if (!summary.benchmarks.empty()) {
            ss << "BENCHMARK COMPARISON\n";
            ss << "───────────────────────────────────────────────────────────────\n";
            for (const auto& b : summary.benchmarks) {
                ss << "  vs " << std::setw(12) << std::left << b.benchmark_name << ": "
                   << std::setw(8) << std::right << b.slippage_bps << " bps"
                   << " ($" << b.slippage_dollars << ")" << (b.beat_benchmark ? " ✓" : "") << "\n";
            }
            ss << "\n";
        }

        if (!summary.slippage_by_size.empty()) {
            ss << "SLIPPAGE BY SIZE BUCKET\n";
            ss << "───────────────────────────────────────────────────────────────\n";
            for (const auto& [bucket, slip] : summary.slippage_by_size) {
                ss << "  " << std::setw(10) << bucket << ": " << slip << " bps\n";
            }
        }

        return ss.str();
    }

    static std::string format_execution(const ExecutionRecord& exec, const CostBreakdown& costs) {
        std::ostringstream ss;
        ss << std::fixed << std::setprecision(4);

        ss << "Order " << exec.order_id << " | " << (exec.is_buy ? "BUY" : "SELL");
        ss << " " << exec.filled_qty << "/" << exec.ordered_qty << " @ $" << exec.exec_price;
        ss << " | Arrival: $" << exec.arrival_price;
        ss << " | Cost: " << std::setprecision(2) << costs.total_cost_bps << " bps";

        return ss.str();
    }
};

} // namespace trading::attribution

#endif // TRADING_ATTRIBUTION_TCA_HPP
