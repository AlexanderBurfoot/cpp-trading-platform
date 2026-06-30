#pragma once
/**
 * @file alpha_capture.hpp
 * @brief Signal performance tracking and attribution
 * 
 * Tracks how signals perform over time:
 * - Information coefficient (IC) calculation
 * - Signal-to-return correlation
 * - Hit rate and profitability
 * - Attribution analysis
 * - Performance decay analysis
 */

#ifndef TRADING_SIGNALS_ALPHA_CAPTURE_HPP
#define TRADING_SIGNALS_ALPHA_CAPTURE_HPP

#include "feature_hub.hpp"
#include "signal_combiner.hpp"
#include <string>
#include <vector>
#include <unordered_map>
#include <deque>
#include <cmath>
#include <algorithm>
#include <numeric>

namespace trading::signals {

//=============================================================================
// Signal Observation
//=============================================================================

struct SignalObservation {
    uint64_t instrument_id = 0;
    std::string signal_name;
    double signal_value = 0.0;
    double forward_return = 0.0;
    Timestamp signal_time;
    Timestamp return_time;
    int horizon_periods = 1;

    bool is_correct_direction() const {
        return (signal_value > 0 && forward_return > 0) || (signal_value < 0 && forward_return < 0);
    }

    double signal_return_product() const { return signal_value * forward_return; }
};

//=============================================================================
// Information Coefficient Calculator
//=============================================================================

class ICCalculator {
public:
    void add(double signal, double forward_return) {
        signals_.push_back(signal);
        returns_.push_back(forward_return);

        while (signals_.size() > max_observations_) {
            signals_.pop_front();
            returns_.pop_front();
        }
    }

    double pearson_ic() const {
        if (signals_.size() < 2) return 0.0;

        size_t n = signals_.size();
        double sig_mean = 0, ret_mean = 0;
        for (size_t i = 0; i < n; i++) {
            sig_mean += signals_[i];
            ret_mean += returns_[i];
        }
        sig_mean /= n;
        ret_mean /= n;

        double num = 0, sig_var = 0, ret_var = 0;
        for (size_t i = 0; i < n; i++) {
            double sig_dev = signals_[i] - sig_mean;
            double ret_dev = returns_[i] - ret_mean;
            num += sig_dev * ret_dev;
            sig_var += sig_dev * sig_dev;
            ret_var += ret_dev * ret_dev;
        }

        double denom = std::sqrt(sig_var * ret_var);
        return denom > 0 ? num / denom : 0.0;
    }

    double spearman_ic() const {
        if (signals_.size() < 2) return 0.0;

        auto sig_ranks = rank(std::vector<double>(signals_.begin(), signals_.end()));
        auto ret_ranks = rank(std::vector<double>(returns_.begin(), returns_.end()));

        size_t n = sig_ranks.size();
        double mean = (n + 1.0) / 2.0;

        double num = 0, var = 0;
        for (size_t i = 0; i < n; i++) {
            num += (sig_ranks[i] - mean) * (ret_ranks[i] - mean);
            var += (sig_ranks[i] - mean) * (sig_ranks[i] - mean);
        }

        return var > 0 ? num / var : 0.0;
    }

    double hit_rate() const {
        if (signals_.empty()) return 0.0;

        size_t hits = 0;
        for (size_t i = 0; i < signals_.size(); i++) {
            if ((signals_[i] > 0 && returns_[i] > 0) || (signals_[i] < 0 && returns_[i] < 0) ||
                (signals_[i] == 0 && returns_[i] == 0)) {
                hits++;
            }
        }

        return static_cast<double>(hits) / signals_.size();
    }

    std::pair<double, double> conditional_returns() const {
        double pos_sum = 0, neg_sum = 0;
        size_t pos_count = 0, neg_count = 0;

        for (size_t i = 0; i < signals_.size(); i++) {
            if (signals_[i] > 0) {
                pos_sum += returns_[i];
                pos_count++;
            } else if (signals_[i] < 0) {
                neg_sum += returns_[i];
                neg_count++;
            }
        }

        double pos_avg = pos_count > 0 ? pos_sum / pos_count : 0.0;
        double neg_avg = neg_count > 0 ? neg_sum / neg_count : 0.0;

        return {pos_avg, neg_avg};
    }

    size_t observation_count() const { return signals_.size(); }
    void set_max_observations(size_t max) { max_observations_ = max; }
    void clear() {
        signals_.clear();
        returns_.clear();
    }

private:
    static std::vector<double> rank(const std::vector<double>& values) {
        size_t n = values.size();
        std::vector<size_t> indices(n);
        std::iota(indices.begin(), indices.end(), 0);

        std::sort(indices.begin(), indices.end(),
                  [&values](size_t i, size_t j) { return values[i] < values[j]; });

        std::vector<double> ranks(n);
        for (size_t i = 0; i < n; i++) {
            ranks[indices[i]] = i + 1.0;
        }
        return ranks;
    }

    std::deque<double> signals_;
    std::deque<double> returns_;
    size_t max_observations_ = 1000;
};

//=============================================================================
// Signal Performance Stats
//=============================================================================

struct SignalPerformance {
    std::string signal_name;
    double pearson_ic = 0.0;
    double spearman_ic = 0.0;
    double ic_ir = 0.0;
    double hit_rate = 0.0;
    double long_hit_rate = 0.0;
    double short_hit_rate = 0.0;
    double avg_return = 0.0;
    double long_avg_return = 0.0;
    double short_avg_return = 0.0;
    double spread_return = 0.0;
    size_t observations = 0;
    double coverage = 0.0;
    double ic_stability = 0.0;
    double turnover = 0.0;
    Timestamp last_updated;
};

//=============================================================================
// Alpha Capture Tracker
//=============================================================================

class AlphaCaptureTracker {
public:
    void record_signal(const std::string& signal_name, uint64_t instrument_id, double value,
                       Timestamp time = now()) {
        SignalRecord rec;
        rec.value = value;
        rec.time = time;

        pending_signals_[signal_name][instrument_id].push_back(rec);

        auto& pending = pending_signals_[signal_name][instrument_id];
        while (pending.size() > max_pending_) {
            pending.pop_front();
        }
    }

    void record_return(uint64_t instrument_id, double return_value, Timestamp time = now(),
                       int horizon = 1) {
        for (auto& [signal_name, by_inst] : pending_signals_) {
            auto it = by_inst.find(instrument_id);
            if (it == by_inst.end()) continue;

            auto& pending = it->second;

            for (auto pit = pending.begin(); pit != pending.end();) {
                double age = to_seconds(time - pit->time);

                if (age > horizon * 0.8 && age < horizon * 1.2) {
                    SignalObservation obs;
                    obs.instrument_id = instrument_id;
                    obs.signal_name = signal_name;
                    obs.signal_value = pit->value;
                    obs.forward_return = return_value;
                    obs.signal_time = pit->time;
                    obs.return_time = time;
                    obs.horizon_periods = horizon;

                    add_observation(obs);
                    pit = pending.erase(pit);
                } else if (age > horizon * 2) {
                    pit = pending.erase(pit);
                } else {
                    ++pit;
                }
            }
        }
    }

    void add_observation(const SignalObservation& obs) {
        ic_calculators_[obs.signal_name].add(obs.signal_value, obs.forward_return);
        observations_[obs.signal_name].push_back(obs);

        auto& obs_list = observations_[obs.signal_name];
        while (obs_list.size() > max_observations_) {
            obs_list.pop_front();
        }
    }

    double get_ic(const std::string& signal_name, bool spearman = true) const {
        auto it = ic_calculators_.find(signal_name);
        if (it == ic_calculators_.end()) return 0.0;
        return spearman ? it->second.spearman_ic() : it->second.pearson_ic();
    }

    double get_hit_rate(const std::string& signal_name) const {
        auto it = ic_calculators_.find(signal_name);
        if (it == ic_calculators_.end()) return 0.0;
        return it->second.hit_rate();
    }

    SignalPerformance get_performance(const std::string& signal_name) const {
        SignalPerformance perf;
        perf.signal_name = signal_name;
        perf.last_updated = now();

        auto ic_it = ic_calculators_.find(signal_name);
        if (ic_it != ic_calculators_.end()) {
            perf.pearson_ic = ic_it->second.pearson_ic();
            perf.spearman_ic = ic_it->second.spearman_ic();
            perf.hit_rate = ic_it->second.hit_rate();
            perf.observations = ic_it->second.observation_count();

            auto [long_ret, short_ret] = ic_it->second.conditional_returns();
            perf.long_avg_return = long_ret;
            perf.short_avg_return = short_ret;
            perf.spread_return = long_ret - short_ret;
        }

        auto obs_it = observations_.find(signal_name);
        if (obs_it != observations_.end()) {
            size_t long_hits = 0, long_total = 0;
            size_t short_hits = 0, short_total = 0;
            double return_sum = 0;

            for (const auto& obs : obs_it->second) {
                return_sum += obs.signal_return_product();

                if (obs.signal_value > 0) {
                    long_total++;
                    if (obs.forward_return > 0) long_hits++;
                } else if (obs.signal_value < 0) {
                    short_total++;
                    if (obs.forward_return < 0) short_hits++;
                }
            }

            perf.long_hit_rate = long_total > 0 ? static_cast<double>(long_hits) / long_total : 0.0;
            perf.short_hit_rate =
                short_total > 0 ? static_cast<double>(short_hits) / short_total : 0.0;
            perf.avg_return = obs_it->second.empty() ? 0.0 : return_sum / obs_it->second.size();
        }

        return perf;
    }

    std::unordered_map<std::string, double> get_all_ics(bool spearman = true) const {
        std::unordered_map<std::string, double> result;
        for (const auto& [name, calc] : ic_calculators_) {
            result[name] = spearman ? calc.spearman_ic() : calc.pearson_ic();
        }
        return result;
    }

    std::vector<std::pair<std::string, double>> get_ranked_signals(bool descending = true) const {
        auto ics = get_all_ics();
        std::vector<std::pair<std::string, double>> ranked(ics.begin(), ics.end());

        std::sort(ranked.begin(), ranked.end(), [descending](const auto& a, const auto& b) {
            return descending ? a.second > b.second : a.second < b.second;
        });
        return ranked;
    }

    size_t observation_count(const std::string& signal_name) const {
        auto it = ic_calculators_.find(signal_name);
        return it != ic_calculators_.end() ? it->second.observation_count() : 0;
    }

    std::vector<std::string> list_signals() const {
        std::vector<std::string> result;
        for (const auto& [name, _] : ic_calculators_) {
            result.push_back(name);
        }
        return result;
    }

    void clear() {
        ic_calculators_.clear();
        observations_.clear();
        pending_signals_.clear();
    }

    void set_max_observations(size_t max) { max_observations_ = max; }

private:
    struct SignalRecord {
        double value;
        Timestamp time;
    };

    mutable std::unordered_map<std::string, ICCalculator> ic_calculators_;
    std::unordered_map<std::string, std::deque<SignalObservation>> observations_;
    std::unordered_map<std::string, std::unordered_map<uint64_t, std::deque<SignalRecord>>>
        pending_signals_;

    size_t max_observations_ = 10000;
    size_t max_pending_ = 100;
};

//=============================================================================
// Signal Attribution
//=============================================================================

class SignalAttributor {
public:
    void record(const CombinedSignal& signal, double forward_return) {
        combined_ic_.add(signal.value, forward_return);

        for (const auto& comp : signal.components) {
            component_ics_[comp.name].add(comp.normalized, forward_return);

            if (!signal.contributions.empty()) {
                auto cit = signal.contributions.find(comp.name);
                if (cit != signal.contributions.end()) {
                    marginal_contributions_[comp.name].push_back(cit->second * forward_return);
                }
            }
        }
    }

    struct AttributionReport {
        double combined_ic = 0.0;
        std::unordered_map<std::string, double> component_ics;
        std::unordered_map<std::string, double> marginal_contributions;
        std::unordered_map<std::string, double> contribution_ratios;
    };

    AttributionReport get_attribution() const {
        AttributionReport report;
        report.combined_ic = combined_ic_.spearman_ic();

        for (const auto& [name, calc] : component_ics_) {
            report.component_ics[name] = calc.spearman_ic();
        }

        for (const auto& [name, contributions] : marginal_contributions_) {
            if (!contributions.empty()) {
                double sum = std::accumulate(contributions.begin(), contributions.end(), 0.0);
                report.marginal_contributions[name] = sum / contributions.size();
            }
        }

        double total_marginal = 0.0;
        for (const auto& [_, mc] : report.marginal_contributions) {
            total_marginal += std::abs(mc);
        }

        if (total_marginal > 0) {
            for (const auto& [name, mc] : report.marginal_contributions) {
                report.contribution_ratios[name] = std::abs(mc) / total_marginal;
            }
        }

        return report;
    }

    void clear() {
        combined_ic_.clear();
        component_ics_.clear();
        marginal_contributions_.clear();
    }

private:
    ICCalculator combined_ic_;
    std::unordered_map<std::string, ICCalculator> component_ics_;
    std::unordered_map<std::string, std::vector<double>> marginal_contributions_;
};

} // namespace trading::signals

#endif // TRADING_SIGNALS_ALPHA_CAPTURE_HPP
