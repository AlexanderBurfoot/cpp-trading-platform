#pragma once

/**
 * @file trade_analysis.hpp
 * @brief Trade-level analysis and statistics
 */

#ifndef TRADING_ANALYTICS_TRADE_ANALYSIS_HPP
#define TRADING_ANALYTICS_TRADE_ANALYSIS_HPP

#include "../types.hpp"
#include "../backtest/backtest_result.hpp"
#include "returns.hpp"
#include <vector>
#include <unordered_map>
#include <algorithm>
#include <numeric>
#include <cmath>

namespace trading::analytics {

using namespace trading::backtest;

//=============================================================================
// Trade Statistics
//=============================================================================

struct TradeStatistics {
    // Counts
    int total_trades = 0;
    int winning_trades = 0;
    int losing_trades = 0;
    int breakeven_trades = 0;

    // Win/Loss
    double win_rate = 0;
    double loss_rate = 0;

    // PnL
    double total_pnl = 0;
    double gross_profit = 0;
    double gross_loss = 0;
    double net_profit = 0;

    // Averages
    double avg_trade_pnl = 0;
    double avg_winning_trade = 0;
    double avg_losing_trade = 0;
    double avg_trade_duration = 0;

    // Extremes
    double largest_win = 0;
    double largest_loss = 0;
    double max_consecutive_wins = 0;
    double max_consecutive_losses = 0;

    // Ratios
    double profit_factor = 0;    // Gross profit / gross loss
    double payoff_ratio = 0;     // Avg win / avg loss
    double expectancy = 0;       // Expected value per trade
    double expectancy_ratio = 0; // Expectancy / avg losing trade

    // Risk
    double avg_mae = 0;    // Average max adverse excursion
    double avg_mfe = 0;    // Average max favorable excursion
    double edge_ratio = 0; // MFE / MAE

    static TradeStatistics calculate(const std::vector<TradeRecord>& trades) {
        TradeStatistics stats;
        if (trades.empty()) return stats;

        stats.total_trades = trades.size();

        double total_duration = 0;
        int consecutive_wins = 0, consecutive_losses = 0;
        int max_cons_wins = 0, max_cons_losses = 0;

        for (const auto& trade : trades) {
            stats.total_pnl += trade.pnl;

            if (trade.pnl > 0) {
                stats.winning_trades++;
                stats.gross_profit += trade.pnl;
                stats.largest_win = std::max(stats.largest_win, trade.pnl);

                consecutive_wins++;
                max_cons_wins = std::max(max_cons_wins, consecutive_wins);
                consecutive_losses = 0;
            } else if (trade.pnl < 0) {
                stats.losing_trades++;
                stats.gross_loss += std::abs(trade.pnl);
                stats.largest_loss = std::min(stats.largest_loss, trade.pnl);

                consecutive_losses++;
                max_cons_losses = std::max(max_cons_losses, consecutive_losses);
                consecutive_wins = 0;
            } else {
                stats.breakeven_trades++;
                consecutive_wins = 0;
                consecutive_losses = 0;
            }

            total_duration += trade.holding_bars;
        }

        stats.max_consecutive_wins = max_cons_wins;
        stats.max_consecutive_losses = max_cons_losses;

        // Rates
        stats.win_rate = static_cast<double>(stats.winning_trades) / stats.total_trades;
        stats.loss_rate = static_cast<double>(stats.losing_trades) / stats.total_trades;

        // Averages
        stats.avg_trade_pnl = stats.total_pnl / stats.total_trades;
        stats.avg_trade_duration = total_duration / stats.total_trades;

        if (stats.winning_trades > 0) {
            stats.avg_winning_trade = stats.gross_profit / stats.winning_trades;
        }
        if (stats.losing_trades > 0) {
            stats.avg_losing_trade = stats.gross_loss / stats.losing_trades;
        }

        // Ratios
        if (stats.gross_loss > 0) {
            stats.profit_factor = stats.gross_profit / stats.gross_loss;
        }
        if (stats.avg_losing_trade > 0) {
            stats.payoff_ratio = stats.avg_winning_trade / stats.avg_losing_trade;
        }

        // Expectancy: (Win% * Avg Win) - (Loss% * Avg Loss)
        stats.expectancy =
            stats.win_rate * stats.avg_winning_trade - stats.loss_rate * stats.avg_losing_trade;

        if (stats.avg_losing_trade > 0) {
            stats.expectancy_ratio = stats.expectancy / stats.avg_losing_trade;
        }

        stats.net_profit = stats.gross_profit - stats.gross_loss;

        return stats;
    }
};

//=============================================================================
// Trade Analysis by Time
//=============================================================================

struct TimeAnalysis {
    std::unordered_map<int, TradeStatistics> by_hour;  // Hour of day
    std::unordered_map<int, TradeStatistics> by_day;   // Day of week (0=Sun)
    std::unordered_map<int, TradeStatistics> by_month; // Month of year
    std::unordered_map<int, TradeStatistics> by_year;  // Year
};

/**
 * @brief Analyze trades by time period
 */
inline TimeAnalysis analyze_by_time(const std::vector<TradeRecord>& trades) {
    TimeAnalysis analysis;

    // Group trades
    std::unordered_map<int, std::vector<TradeRecord>> by_hour, by_day, by_month, by_year;

    for (const auto& trade : trades) {
        // Convert timestamp to time components
        auto time_point = std::chrono::system_clock::time_point(
            std::chrono::duration_cast<std::chrono::system_clock::duration>(trade.entry_time));
        std::time_t t = std::chrono::system_clock::to_time_t(time_point);
        std::tm* tm = std::gmtime(&t);

        if (tm) {
            by_hour[tm->tm_hour].push_back(trade);
            by_day[tm->tm_wday].push_back(trade);
            by_month[tm->tm_mon + 1].push_back(trade);
            by_year[tm->tm_year + 1900].push_back(trade);
        }
    }

    // Calculate statistics for each group
    for (auto& [hour, t] : by_hour) {
        analysis.by_hour[hour] = TradeStatistics::calculate(t);
    }
    for (auto& [day, t] : by_day) {
        analysis.by_day[day] = TradeStatistics::calculate(t);
    }
    for (auto& [month, t] : by_month) {
        analysis.by_month[month] = TradeStatistics::calculate(t);
    }
    for (auto& [year, t] : by_year) {
        analysis.by_year[year] = TradeStatistics::calculate(t);
    }

    return analysis;
}

//=============================================================================
// Trade Analysis by Instrument
//=============================================================================

struct InstrumentAnalysis {
    std::unordered_map<uint64_t, TradeStatistics> by_instrument;

    InstrumentId best_performer;
    InstrumentId worst_performer;

    static InstrumentAnalysis calculate(const std::vector<TradeRecord>& trades) {
        InstrumentAnalysis analysis;

        std::unordered_map<uint64_t, std::vector<TradeRecord>> grouped;
        for (const auto& trade : trades) {
            grouped[trade.instrument.value].push_back(trade);
        }

        double best_pnl = -1e18, worst_pnl = 1e18;

        for (auto& [inst_id, inst_trades] : grouped) {
            auto stats = TradeStatistics::calculate(inst_trades);
            analysis.by_instrument[inst_id] = stats;

            if (stats.total_pnl > best_pnl) {
                best_pnl = stats.total_pnl;
                analysis.best_performer = InstrumentId{inst_id};
            }
            if (stats.total_pnl < worst_pnl) {
                worst_pnl = stats.total_pnl;
                analysis.worst_performer = InstrumentId{inst_id};
            }
        }

        return analysis;
    }
};

//=============================================================================
// Win/Loss Streaks
//=============================================================================

struct StreakAnalysis {
    int current_streak = 0; // Positive = wins, negative = losses
    int max_win_streak = 0;
    int max_loss_streak = 0;
    double max_win_streak_pnl = 0;
    double max_loss_streak_pnl = 0;

    std::vector<int> all_win_streaks;
    std::vector<int> all_loss_streaks;

    double avg_win_streak = 0;
    double avg_loss_streak = 0;

    static StreakAnalysis calculate(const std::vector<TradeRecord>& trades) {
        StreakAnalysis analysis;
        if (trades.empty()) return analysis;

        int current_wins = 0, current_losses = 0;
        double current_win_pnl = 0, current_loss_pnl = 0;

        for (const auto& trade : trades) {
            if (trade.pnl > 0) {
                if (current_losses > 0) {
                    analysis.all_loss_streaks.push_back(current_losses);
                    if (current_losses > analysis.max_loss_streak) {
                        analysis.max_loss_streak = current_losses;
                        analysis.max_loss_streak_pnl = current_loss_pnl;
                    }
                    current_losses = 0;
                    current_loss_pnl = 0;
                }
                current_wins++;
                current_win_pnl += trade.pnl;
            } else if (trade.pnl < 0) {
                if (current_wins > 0) {
                    analysis.all_win_streaks.push_back(current_wins);
                    if (current_wins > analysis.max_win_streak) {
                        analysis.max_win_streak = current_wins;
                        analysis.max_win_streak_pnl = current_win_pnl;
                    }
                    current_wins = 0;
                    current_win_pnl = 0;
                }
                current_losses++;
                current_loss_pnl += trade.pnl;
            }
        }

        // Handle final streak
        if (current_wins > 0) {
            analysis.all_win_streaks.push_back(current_wins);
            if (current_wins > analysis.max_win_streak) {
                analysis.max_win_streak = current_wins;
                analysis.max_win_streak_pnl = current_win_pnl;
            }
            analysis.current_streak = current_wins;
        }
        if (current_losses > 0) {
            analysis.all_loss_streaks.push_back(current_losses);
            if (current_losses > analysis.max_loss_streak) {
                analysis.max_loss_streak = current_losses;
                analysis.max_loss_streak_pnl = current_loss_pnl;
            }
            analysis.current_streak = -current_losses;
        }

        // Averages
        if (!analysis.all_win_streaks.empty()) {
            analysis.avg_win_streak =
                static_cast<double>(std::accumulate(analysis.all_win_streaks.begin(),
                                                    analysis.all_win_streaks.end(), 0)) /
                analysis.all_win_streaks.size();
        }
        if (!analysis.all_loss_streaks.empty()) {
            analysis.avg_loss_streak =
                static_cast<double>(std::accumulate(analysis.all_loss_streaks.begin(),
                                                    analysis.all_loss_streaks.end(), 0)) /
                analysis.all_loss_streaks.size();
        }

        return analysis;
    }
};

//=============================================================================
// Trade Duration Analysis
//=============================================================================

struct DurationAnalysis {
    double min_duration = 0;
    double max_duration = 0;
    double avg_duration = 0;
    double median_duration = 0;

    double avg_winner_duration = 0;
    double avg_loser_duration = 0;

    // Duration buckets
    std::unordered_map<std::string, TradeStatistics> by_duration_bucket;

    static DurationAnalysis calculate(const std::vector<TradeRecord>& trades) {
        DurationAnalysis analysis;
        if (trades.empty()) return analysis;

        std::vector<double> durations;
        std::vector<double> winner_durations, loser_durations;

        // Buckets: intraday, 1-3 days, 4-7 days, 1-2 weeks, 2-4 weeks, 1+ month
        std::unordered_map<std::string, std::vector<TradeRecord>> buckets;

        for (const auto& trade : trades) {
            durations.push_back(trade.holding_bars);

            if (trade.pnl > 0) {
                winner_durations.push_back(trade.holding_bars);
            } else if (trade.pnl < 0) {
                loser_durations.push_back(trade.holding_bars);
            }

            // Bucket (assuming daily bars)
            std::string bucket;
            if (trade.holding_bars < 1)
                bucket = "intraday";
            else if (trade.holding_bars <= 3)
                bucket = "1-3_days";
            else if (trade.holding_bars <= 7)
                bucket = "4-7_days";
            else if (trade.holding_bars <= 14)
                bucket = "1-2_weeks";
            else if (trade.holding_bars <= 28)
                bucket = "2-4_weeks";
            else
                bucket = "1+_month";

            buckets[bucket].push_back(trade);
        }

        // Basic stats
        analysis.min_duration = *std::min_element(durations.begin(), durations.end());
        analysis.max_duration = *std::max_element(durations.begin(), durations.end());
        analysis.avg_duration = mean(durations);
        analysis.median_duration = median(durations);

        if (!winner_durations.empty()) {
            analysis.avg_winner_duration = mean(winner_durations);
        }
        if (!loser_durations.empty()) {
            analysis.avg_loser_duration = mean(loser_durations);
        }

        // Bucket stats
        for (auto& [bucket_name, bucket_trades] : buckets) {
            analysis.by_duration_bucket[bucket_name] = TradeStatistics::calculate(bucket_trades);
        }

        return analysis;
    }
};

//=============================================================================
// Comprehensive Trade Analysis
//=============================================================================

struct ComprehensiveTradeAnalysis {
    TradeStatistics overall;
    TimeAnalysis by_time;
    InstrumentAnalysis by_instrument;
    StreakAnalysis streaks;
    DurationAnalysis duration;

    // Long vs Short
    TradeStatistics long_trades;
    TradeStatistics short_trades;

    static ComprehensiveTradeAnalysis calculate(const std::vector<TradeRecord>& trades) {
        ComprehensiveTradeAnalysis analysis;

        analysis.overall = TradeStatistics::calculate(trades);
        analysis.by_time = analyze_by_time(trades);
        analysis.by_instrument = InstrumentAnalysis::calculate(trades);
        analysis.streaks = StreakAnalysis::calculate(trades);
        analysis.duration = DurationAnalysis::calculate(trades);

        // Separate long and short trades
        std::vector<TradeRecord> longs, shorts;
        for (const auto& trade : trades) {
            if (trade.quantity > 0) {
                longs.push_back(trade);
            } else if (trade.quantity < 0) {
                shorts.push_back(trade);
            }
        }

        analysis.long_trades = TradeStatistics::calculate(longs);
        analysis.short_trades = TradeStatistics::calculate(shorts);

        return analysis;
    }
};

} // namespace trading::analytics

#endif // TRADING_ANALYTICS_TRADE_ANALYSIS_HPP
