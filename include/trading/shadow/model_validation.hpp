#pragma once
#ifndef TRADING_SHADOW_MODEL_VALIDATION_HPP
#define TRADING_SHADOW_MODEL_VALIDATION_HPP

#include <string>
#include <unordered_map>
#include <vector>
#include <chrono>
#include <mutex>
#include <cmath>
#include <functional>
#include <optional>
#include <deque>
#include <algorithm>
#include <numeric>
#include <atomic>

namespace trading::shadow {

struct Prediction {
    uint64_t prediction_id = 0;
    std::string model_id, instrument_id;
    double predicted_value = 0.0, confidence = 0.0, horizon_seconds = 0.0, actual_value = 0.0;
    bool outcome_recorded = false;
    std::chrono::steady_clock::time_point created_at, outcome_at;
    double error() const { return actual_value - predicted_value; }
    double abs_error() const { return std::abs(error()); }
    double squared_error() const { return error() * error(); }
    double pct_error() const {
        return predicted_value != 0 ? error() / std::abs(predicted_value) * 100.0 : 0.0;
    }
    bool direction_correct() const {
        if (!outcome_recorded) return false;
        return (predicted_value > 0 && actual_value > 0) ||
               (predicted_value < 0 && actual_value < 0) ||
               (predicted_value == 0 && actual_value == 0);
    }
};

struct ModelMetrics {
    std::string model_id;
    uint64_t total_predictions = 0, correct_direction = 0, outcomes_recorded = 0;
    double sum_error = 0.0, sum_abs_error = 0.0, sum_squared_error = 0.0, sum_confidence = 0.0,
           sum_confidence_when_correct = 0.0;
    uint64_t high_confidence_predictions = 0, high_confidence_correct = 0;
    std::chrono::steady_clock::time_point first_prediction, last_prediction;
    double direction_accuracy() const {
        return outcomes_recorded > 0 ? static_cast<double>(correct_direction) / outcomes_recorded
                                     : 0.0;
    }
    double mean_error() const {
        return outcomes_recorded > 0 ? sum_error / outcomes_recorded : 0.0;
    }
    double mean_abs_error() const {
        return outcomes_recorded > 0 ? sum_abs_error / outcomes_recorded : 0.0;
    }
    double rmse() const {
        return outcomes_recorded > 0 ? std::sqrt(sum_squared_error / outcomes_recorded) : 0.0;
    }
    double avg_confidence() const {
        return total_predictions > 0 ? sum_confidence / total_predictions : 0.0;
    }
    double high_confidence_accuracy() const {
        return high_confidence_predictions > 0
                   ? static_cast<double>(high_confidence_correct) / high_confidence_predictions
                   : 0.0;
    }
    double calibration_score() const {
        if (outcomes_recorded == 0) return 0.0;
        return 1.0 - std::abs(direction_accuracy() - avg_confidence());
    }
};

struct DriftMetrics {
    double recent_accuracy = 0.0, baseline_accuracy = 0.0, drift_score = 0.0, z_score = 0.0;
    bool drift_detected = false;
    std::string description() const {
        if (!drift_detected) return "No drift detected";
        return "Drift detected: " + std::to_string(drift_score * 100) + "% degradation";
    }
};

class ModelValidator {
public:
    uint64_t record_prediction(const std::string& model_id, const std::string& instrument_id,
                               double predicted_value, double confidence = 0.5,
                               double horizon_seconds = 60.0) {
        std::lock_guard<std::mutex> lock(mutex_);
        Prediction pred;
        pred.prediction_id = ++next_prediction_id_;
        pred.model_id = model_id;
        pred.instrument_id = instrument_id;
        pred.predicted_value = predicted_value;
        pred.confidence = confidence;
        pred.horizon_seconds = horizon_seconds;
        pred.created_at = std::chrono::steady_clock::now();
        pending_predictions_[pred.prediction_id] = pred;
        auto& metrics = model_metrics_[model_id];
        metrics.model_id = model_id;
        metrics.total_predictions++;
        metrics.sum_confidence += confidence;
        if (confidence >= high_confidence_threshold_) metrics.high_confidence_predictions++;
        if (metrics.total_predictions == 1) metrics.first_prediction = pred.created_at;
        metrics.last_prediction = pred.created_at;
        return pred.prediction_id;
    }
    void record_outcome(uint64_t prediction_id, double actual_value) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = pending_predictions_.find(prediction_id);
        if (it == pending_predictions_.end()) return;
        auto& pred = it->second;
        pred.actual_value = actual_value;
        pred.outcome_recorded = true;
        pred.outcome_at = std::chrono::steady_clock::now();
        auto& metrics = model_metrics_[pred.model_id];
        metrics.outcomes_recorded++;
        metrics.sum_error += pred.error();
        metrics.sum_abs_error += pred.abs_error();
        metrics.sum_squared_error += pred.squared_error();
        if (pred.direction_correct()) {
            metrics.correct_direction++;
            metrics.sum_confidence_when_correct += pred.confidence;
            if (pred.confidence >= high_confidence_threshold_) metrics.high_confidence_correct++;
        }
        prediction_history_.push_back(pred);
        while (prediction_history_.size() > max_history_)
            prediction_history_.pop_front();
        auto& window = model_windows_[pred.model_id];
        window.push_back(pred.direction_correct() ? 1.0 : 0.0);
        while (window.size() > drift_window_size_)
            window.pop_front();
        pending_predictions_.erase(it);
    }
    std::optional<ModelMetrics> get_metrics(const std::string& model_id) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = model_metrics_.find(model_id);
        if (it != model_metrics_.end()) return it->second;
        return std::nullopt;
    }
    std::vector<ModelMetrics> get_all_metrics() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<ModelMetrics> result;
        for (const auto& [id, metrics] : model_metrics_)
            result.push_back(metrics);
        return result;
    }
    std::vector<Prediction> get_recent_predictions(size_t count = 100) const {
        std::lock_guard<std::mutex> lock(mutex_);
        size_t n = std::min(count, prediction_history_.size());
        return std::vector<Prediction>(prediction_history_.end() - n, prediction_history_.end());
    }
    std::vector<Prediction> get_predictions_for_model(const std::string& model_id,
                                                      size_t count = 100) const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<Prediction> result;
        for (auto it = prediction_history_.rbegin();
             it != prediction_history_.rend() && result.size() < count; ++it)
            if (it->model_id == model_id) result.push_back(*it);
        return result;
    }
    DriftMetrics detect_drift(const std::string& model_id) const {
        std::lock_guard<std::mutex> lock(mutex_);
        DriftMetrics result;
        auto metrics_it = model_metrics_.find(model_id);
        auto window_it = model_windows_.find(model_id);
        if (metrics_it == model_metrics_.end() || window_it == model_windows_.end()) return result;
        const auto& metrics = metrics_it->second;
        const auto& window = window_it->second;
        if (window.size() < drift_window_size_ / 2) return result;
        result.recent_accuracy = std::accumulate(window.begin(), window.end(), 0.0) / window.size();
        result.baseline_accuracy = metrics.direction_accuracy();
        if (result.baseline_accuracy > 0) {
            result.drift_score =
                (result.baseline_accuracy - result.recent_accuracy) / result.baseline_accuracy;
            result.drift_score = std::max(0.0, result.drift_score);
        }
        double p = result.baseline_accuracy, n = static_cast<double>(window.size()),
               std_error = std::sqrt(p * (1 - p) / n);
        if (std_error > 0)
            result.z_score = (result.baseline_accuracy - result.recent_accuracy) / std_error;
        result.drift_detected = result.drift_score > drift_threshold_ && result.z_score > 2.0;
        return result;
    }
    void set_high_confidence_threshold(double t) { high_confidence_threshold_ = t; }
    void set_drift_threshold(double t) { drift_threshold_ = t; }
    void set_drift_window_size(size_t s) { drift_window_size_ = s; }
    void set_max_history(size_t m) { max_history_ = m; }
    void reset() {
        std::lock_guard<std::mutex> lock(mutex_);
        pending_predictions_.clear();
        prediction_history_.clear();
        model_metrics_.clear();
        model_windows_.clear();
        next_prediction_id_ = 0;
    }
    void reset_model(const std::string& model_id) {
        std::lock_guard<std::mutex> lock(mutex_);
        model_metrics_.erase(model_id);
        model_windows_.erase(model_id);
        for (auto it = pending_predictions_.begin(); it != pending_predictions_.end();) {
            if (it->second.model_id == model_id)
                it = pending_predictions_.erase(it);
            else
                ++it;
        }
    }

private:
    mutable std::mutex mutex_;
    std::unordered_map<uint64_t, Prediction> pending_predictions_;
    std::deque<Prediction> prediction_history_;
    std::unordered_map<std::string, ModelMetrics> model_metrics_;
    std::unordered_map<std::string, std::deque<double>> model_windows_;
    std::atomic<uint64_t> next_prediction_id_{0};
    double high_confidence_threshold_ = 0.7, drift_threshold_ = 0.1;
    size_t drift_window_size_ = 100, max_history_ = 10000;
};

struct Signal {
    uint64_t signal_id = 0;
    std::string strategy_id, instrument_id;
    enum class Type { BUY, SELL, HOLD } type = Type::HOLD;
    double strength = 0.0, target_price = 0.0, stop_loss = 0.0;
    std::chrono::steady_clock::time_point generated_at;
    bool was_traded = false;
    double entry_price = 0.0, exit_price = 0.0, pnl = 0.0;
};

class SignalTracker {
public:
    uint64_t record_signal(const std::string& strategy_id, const std::string& instrument_id,
                           Signal::Type type, double strength, double target_price = 0.0,
                           double stop_loss = 0.0) {
        std::lock_guard<std::mutex> lock(mutex_);
        Signal sig;
        sig.signal_id = ++next_signal_id_;
        sig.strategy_id = strategy_id;
        sig.instrument_id = instrument_id;
        sig.type = type;
        sig.strength = strength;
        sig.target_price = target_price;
        sig.stop_loss = stop_loss;
        sig.generated_at = std::chrono::steady_clock::now();
        signals_[sig.signal_id] = sig;
        auto& stats = strategy_stats_[strategy_id];
        stats.total_signals++;
        if (type == Signal::Type::BUY)
            stats.buy_signals++;
        else if (type == Signal::Type::SELL)
            stats.sell_signals++;
        return sig.signal_id;
    }
    void record_trade_outcome(uint64_t signal_id, double entry_price, double exit_price,
                              double pnl) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = signals_.find(signal_id);
        if (it == signals_.end()) return;
        auto& sig = it->second;
        sig.was_traded = true;
        sig.entry_price = entry_price;
        sig.exit_price = exit_price;
        sig.pnl = pnl;
        auto& stats = strategy_stats_[sig.strategy_id];
        stats.traded_signals++;
        stats.total_pnl += pnl;
        if (pnl > 0) {
            stats.winning_signals++;
            stats.gross_profit += pnl;
        } else if (pnl < 0) {
            stats.losing_signals++;
            stats.gross_loss += std::abs(pnl);
        }
        if (sig.target_price > 0) {
            bool target_hit = (sig.type == Signal::Type::BUY && exit_price >= sig.target_price) ||
                              (sig.type == Signal::Type::SELL && exit_price <= sig.target_price);
            if (target_hit) stats.target_hit_count++;
        }
        if (sig.stop_loss > 0) {
            bool stop_hit = (sig.type == Signal::Type::BUY && exit_price <= sig.stop_loss) ||
                            (sig.type == Signal::Type::SELL && exit_price >= sig.stop_loss);
            if (stop_hit) stats.stop_hit_count++;
        }
    }
    struct StrategyStats {
        std::string strategy_id;
        uint64_t total_signals = 0, buy_signals = 0, sell_signals = 0, traded_signals = 0,
                 winning_signals = 0, losing_signals = 0, target_hit_count = 0, stop_hit_count = 0;
        double total_pnl = 0.0, gross_profit = 0.0, gross_loss = 0.0;
        double win_rate() const {
            return traded_signals > 0 ? static_cast<double>(winning_signals) / traded_signals : 0.0;
        }
        double profit_factor() const { return gross_loss > 0 ? gross_profit / gross_loss : 0.0; }
        double trade_rate() const {
            return total_signals > 0 ? static_cast<double>(traded_signals) / total_signals : 0.0;
        }
    };
    std::optional<StrategyStats> get_stats(const std::string& strategy_id) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = strategy_stats_.find(strategy_id);
        if (it != strategy_stats_.end()) {
            auto stats = it->second;
            stats.strategy_id = strategy_id;
            return stats;
        }
        return std::nullopt;
    }
    std::vector<StrategyStats> get_all_stats() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<StrategyStats> result;
        for (const auto& [id, stats] : strategy_stats_) {
            StrategyStats s = stats;
            s.strategy_id = id;
            result.push_back(s);
        }
        return result;
    }

private:
    mutable std::mutex mutex_;
    std::unordered_map<uint64_t, Signal> signals_;
    std::unordered_map<std::string, StrategyStats> strategy_stats_;
    std::atomic<uint64_t> next_signal_id_{0};
};

} // namespace trading::shadow
#endif
