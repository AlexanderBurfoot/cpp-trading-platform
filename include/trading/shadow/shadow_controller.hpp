#pragma once
#ifndef TRADING_SHADOW_SHADOW_CONTROLLER_HPP
#define TRADING_SHADOW_SHADOW_CONTROLLER_HPP

#include "paper_trading.hpp"
#include "model_validation.hpp"
#include "live_comparison.hpp"
#include <memory>
#include <functional>

namespace trading::shadow {

enum class ShadowStatus : uint8_t { STOPPED, SHADOW_MODE, COMPARISON_MODE, LIVE_MODE, PAUSED };
inline std::string status_name(ShadowStatus status) {
    switch (status) {
    case ShadowStatus::STOPPED:
        return "STOPPED";
    case ShadowStatus::SHADOW_MODE:
        return "SHADOW_MODE";
    case ShadowStatus::COMPARISON_MODE:
        return "COMPARISON_MODE";
    case ShadowStatus::LIVE_MODE:
        return "LIVE_MODE";
    case ShadowStatus::PAUSED:
        return "PAUSED";
    default:
        return "UNKNOWN";
    }
}

struct CircuitBreakerConfig {
    double max_daily_loss = 10000.0, max_position_loss = 5000.0, max_drawdown_pct = 5.0;
    uint64_t max_consecutive_losses = 5, max_rejected_orders = 10;
    double max_slippage_pct = 1.0, max_divergence_rate = 0.1, max_pnl_divergence = 1000.0;
};
struct CircuitBreakerState {
    bool triggered = false;
    std::string trigger_reason;
    std::chrono::steady_clock::time_point triggered_at;
    double daily_pnl = 0.0, max_drawdown = 0.0;
    uint64_t consecutive_losses = 0, rejected_orders = 0, divergence_count = 0, total_decisions = 0;
    double total_slippage = 0.0;
};

struct ShadowReport {
    std::string strategy_id;
    ShadowStatus status = ShadowStatus::STOPPED;
    PaperAccount paper_account;
    std::vector<PaperPosition> paper_positions;
    std::optional<ModelMetrics> model_metrics;
    std::optional<DriftMetrics> drift_metrics;
    std::optional<ComparisonStats> comparison_stats;
    std::optional<LiveComparisonHarness::ValidationResult> validation_result;
    CircuitBreakerState circuit_breaker;
    std::chrono::steady_clock::time_point report_time, last_activity;
    bool is_healthy() const {
        return !circuit_breaker.triggered && status != ShadowStatus::STOPPED &&
               status != ShadowStatus::PAUSED;
    }
    bool ready_for_live() const {
        return validation_result.has_value() && validation_result->passed;
    }
};

class ShadowController {
public:
    using StatusChangeCallback = std::function<void(ShadowStatus, ShadowStatus)>;
    using CircuitBreakerCallback = std::function<void(const CircuitBreakerState&)>;
    ShadowController(const std::string& strategy_id = "default")
        : strategy_id_(strategy_id), paper_engine_(std::make_shared<PaperTradingEngine>()),
          model_validator_(std::make_shared<ModelValidator>()),
          comparison_harness_(std::make_shared<LiveComparisonHarness>()) {
        setup_callbacks();
    }
    void start() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (status_ == ShadowStatus::STOPPED || status_ == ShadowStatus::PAUSED)
            change_status(ShadowStatus::SHADOW_MODE);
    }
    void stop() {
        std::lock_guard<std::mutex> lock(mutex_);
        change_status(ShadowStatus::STOPPED);
    }
    void pause() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (status_ != ShadowStatus::STOPPED) {
            previous_status_ = status_;
            change_status(ShadowStatus::PAUSED);
        }
    }
    void resume() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (status_ == ShadowStatus::PAUSED) change_status(previous_status_);
    }
    void enable_comparison() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (status_ == ShadowStatus::SHADOW_MODE) {
            change_status(ShadowStatus::COMPARISON_MODE);
            comparison_harness_->set_mode(ExecutionMode::PARALLEL);
        }
    }
    bool promote_to_live(bool force = false) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!force) {
            auto validation = comparison_harness_->validate_for_live(strategy_id_);
            if (!validation.passed) return false;
        }
        change_status(ShadowStatus::LIVE_MODE);
        comparison_harness_->set_mode(ExecutionMode::SHADOW_LEAD);
        return true;
    }
    ShadowStatus status() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return status_;
    }
    std::shared_ptr<PaperTradingEngine> paper_engine() { return paper_engine_; }
    std::shared_ptr<ModelValidator> model_validator() { return model_validator_; }
    std::shared_ptr<LiveComparisonHarness> comparison_harness() { return comparison_harness_; }
    void set_circuit_breaker_config(const CircuitBreakerConfig& config) {
        std::lock_guard<std::mutex> lock(mutex_);
        cb_config_ = config;
    }
    const CircuitBreakerConfig& circuit_breaker_config() const { return cb_config_; }
    void check_circuit_breaker() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (cb_state_.triggered) return;
        auto account = paper_engine_->get_account();
        cb_state_.daily_pnl = account.net_pnl();
        if (cb_state_.daily_pnl < -cb_config_.max_daily_loss) {
            trigger_circuit_breaker("Daily loss limit exceeded");
            return;
        }
        if (account.total_equity > 0 && account.initial_cash > 0) {
            double drawdown =
                (account.initial_cash - account.total_equity) / account.initial_cash * 100.0;
            cb_state_.max_drawdown = std::max(cb_state_.max_drawdown, drawdown);
            if (drawdown > cb_config_.max_drawdown_pct) {
                trigger_circuit_breaker("Max drawdown exceeded");
                return;
            }
        }
        if (cb_state_.consecutive_losses > cb_config_.max_consecutive_losses) {
            trigger_circuit_breaker("Max consecutive losses exceeded");
            return;
        }
        if (status_ == ShadowStatus::COMPARISON_MODE) {
            auto stats = comparison_harness_->get_stats(strategy_id_);
            if (stats) {
                double divergence_rate = 1.0 - stats->decision_match_rate();
                if (divergence_rate > cb_config_.max_divergence_rate) {
                    trigger_circuit_breaker("Divergence rate too high");
                    return;
                }
            }
        }
    }
    void reset_circuit_breaker() {
        std::lock_guard<std::mutex> lock(mutex_);
        cb_state_ = CircuitBreakerState();
    }
    bool is_circuit_breaker_triggered() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return cb_state_.triggered;
    }
    CircuitBreakerState circuit_breaker_state() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return cb_state_;
    }
    ShadowReport generate_report() const {
        std::lock_guard<std::mutex> lock(mutex_);
        ShadowReport report;
        report.strategy_id = strategy_id_;
        report.status = status_;
        report.report_time = std::chrono::steady_clock::now();
        report.last_activity = last_activity_;
        report.paper_account = paper_engine_->get_account();
        report.paper_positions = paper_engine_->get_all_positions();
        report.model_metrics = model_validator_->get_metrics(strategy_id_);
        report.drift_metrics = model_validator_->detect_drift(strategy_id_);
        report.comparison_stats = comparison_harness_->get_stats(strategy_id_);
        report.validation_result = comparison_harness_->validate_for_live(strategy_id_);
        report.circuit_breaker = cb_state_;
        return report;
    }
    void on_status_change(StatusChangeCallback cb) { status_callbacks_.push_back(std::move(cb)); }
    void on_circuit_breaker(CircuitBreakerCallback cb) { cb_callbacks_.push_back(std::move(cb)); }
    void process_signal(const std::string& instrument_id, double predicted_direction,
                        double confidence) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (status_ == ShadowStatus::STOPPED || status_ == ShadowStatus::PAUSED ||
            cb_state_.triggered)
            return;
        last_activity_ = std::chrono::steady_clock::now();
        model_validator_->record_prediction(strategy_id_, instrument_id, predicted_direction,
                                            confidence);
        TradeDecision decision;
        decision.strategy_id = strategy_id_;
        decision.instrument_id = instrument_id;
        decision.signal_strength = predicted_direction;
        decision.timestamp = last_activity_;
        if (predicted_direction > 0.5) {
            decision.action = TradeDecision::Action::BUY;
            decision.quantity = std::abs(predicted_direction) * 100;
        } else if (predicted_direction < -0.5) {
            decision.action = TradeDecision::Action::SELL;
            decision.quantity = std::abs(predicted_direction) * 100;
        } else {
            decision.action = TradeDecision::Action::HOLD;
        }
        if (decision.action != TradeDecision::Action::HOLD) {
            auto quote = paper_engine_->get_quote(instrument_id);
            if (quote) {
                OrderSide side = (decision.action == TradeDecision::Action::BUY) ? OrderSide::BUY
                                                                                 : OrderSide::SELL;
                paper_engine_->submit_order(instrument_id, side, OrderType::MARKET,
                                            decision.quantity);
            }
        }
    }
    void update_market_data(const MarketQuote& quote) { paper_engine_->update_quote(quote); }
    void reset() {
        std::lock_guard<std::mutex> lock(mutex_);
        paper_engine_->reset();
        model_validator_->reset();
        comparison_harness_->reset();
        cb_state_ = CircuitBreakerState();
        change_status(ShadowStatus::STOPPED);
    }

private:
    void setup_callbacks() {
        paper_engine_->on_fill([this](const PaperOrder& order) {
            auto pos = paper_engine_->get_position(order.instrument_id);
            if (pos) {
                if (pos->realized_pnl > 0)
                    cb_state_.consecutive_losses = 0;
                else if (pos->realized_pnl < 0)
                    cb_state_.consecutive_losses++;
            }
        });
        comparison_harness_->on_divergence([this](const ComparisonRecord& record) {
            cb_state_.divergence_count++;
            cb_state_.total_decisions++;
        });
    }
    void change_status(ShadowStatus new_status) {
        if (status_ != new_status) {
            ShadowStatus old_status = status_;
            status_ = new_status;
            for (const auto& cb : status_callbacks_)
                cb(old_status, new_status);
        }
    }
    void trigger_circuit_breaker(const std::string& reason) {
        cb_state_.triggered = true;
        cb_state_.trigger_reason = reason;
        cb_state_.triggered_at = std::chrono::steady_clock::now();
        if (status_ != ShadowStatus::STOPPED) {
            previous_status_ = status_;
            change_status(ShadowStatus::PAUSED);
        }
        for (const auto& cb : cb_callbacks_)
            cb(cb_state_);
    }
    mutable std::mutex mutex_;
    std::string strategy_id_;
    ShadowStatus status_ = ShadowStatus::STOPPED, previous_status_ = ShadowStatus::STOPPED;
    std::shared_ptr<PaperTradingEngine> paper_engine_;
    std::shared_ptr<ModelValidator> model_validator_;
    std::shared_ptr<LiveComparisonHarness> comparison_harness_;
    CircuitBreakerConfig cb_config_;
    CircuitBreakerState cb_state_;
    std::chrono::steady_clock::time_point last_activity_;
    std::vector<StatusChangeCallback> status_callbacks_;
    std::vector<CircuitBreakerCallback> cb_callbacks_;
};

} // namespace trading::shadow
#endif
