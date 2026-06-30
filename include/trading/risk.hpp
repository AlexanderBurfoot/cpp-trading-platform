#pragma once

/**
 * @file risk.hpp
 * @brief Pre-trade and real-time risk management
 */

#ifndef TRADING_RISK_HPP
#define TRADING_RISK_HPP

#include "types.hpp"

#include <unordered_map>
#include <mutex>
#include <shared_mutex>
#include <atomic>
#include <functional>
#include <optional>
#include <cmath>

namespace trading {

//=============================================================================
// Risk Rejection Codes
//=============================================================================

enum class RiskRejectCode : uint32_t {
    NONE = 0,
    POSITION_LIMIT = 1,
    ORDER_SIZE_LIMIT = 2,
    ORDER_VALUE_LIMIT = 3,
    RATE_LIMIT = 4,
    LOSS_LIMIT = 5,
    PRICE_BAND = 6,
    INSTRUMENT_DISABLED = 7,
    GLOBAL_HALT = 9,
};

constexpr const char* to_string(RiskRejectCode code) {
    switch (code) {
    case RiskRejectCode::NONE:
        return "NONE";
    case RiskRejectCode::POSITION_LIMIT:
        return "POSITION_LIMIT";
    case RiskRejectCode::ORDER_SIZE_LIMIT:
        return "ORDER_SIZE_LIMIT";
    case RiskRejectCode::ORDER_VALUE_LIMIT:
        return "ORDER_VALUE_LIMIT";
    case RiskRejectCode::RATE_LIMIT:
        return "RATE_LIMIT";
    case RiskRejectCode::LOSS_LIMIT:
        return "LOSS_LIMIT";
    case RiskRejectCode::PRICE_BAND:
        return "PRICE_BAND";
    case RiskRejectCode::INSTRUMENT_DISABLED:
        return "INSTRUMENT_DISABLED";
    case RiskRejectCode::GLOBAL_HALT:
        return "GLOBAL_HALT";
    default:
        return "UNKNOWN";
    }
}

//=============================================================================
// Risk Check Result
//=============================================================================

struct RiskCheckResult {
    bool passed;
    RiskRejectCode code;
    std::string message;

    static RiskCheckResult pass() { return {true, RiskRejectCode::NONE, ""}; }
    static RiskCheckResult fail(RiskRejectCode code, const std::string& msg = "") {
        return {false, code, msg.empty() ? to_string(code) : msg};
    }
    operator bool() const { return passed; }
};

//=============================================================================
// Risk Limits
//=============================================================================

struct InstrumentRiskLimits {
    InstrumentId instrument;
    Quantity max_long_position = 10000;
    Quantity max_short_position = 10000;
    Quantity max_order_size = 1000;
    Price max_order_value = Price::from_double(1000000);
    double max_price_deviation = 0.10;
    Price reference_price;
    bool enabled = true;
};

struct GlobalRiskLimits {
    Price max_loss = Price::from_double(100000);
    Price warning_loss = Price::from_double(50000);
    uint32_t max_orders_per_second = 100;
    Price max_gross_notional = Price::from_double(10000000);
    bool trading_enabled = true;
};

//=============================================================================
// Risk Statistics
//=============================================================================

struct RiskStats {
    std::atomic<uint64_t> checks_passed{0};
    std::atomic<uint64_t> checks_failed{0};
    std::atomic<uint64_t> position_breaches{0};
    std::atomic<uint64_t> size_breaches{0};
    std::atomic<uint64_t> loss_breaches{0};
    std::atomic<uint64_t> kill_switch_activations{0};

    void reset() {
        checks_passed = checks_failed = position_breaches = 0;
        size_breaches = loss_breaches = kill_switch_activations = 0;
    }
};

//=============================================================================
// Risk Manager
//=============================================================================

class RiskManager {
public:
    using KillSwitchCallback = std::function<void(RiskRejectCode, const std::string&)>;

    void set_global_limits(const GlobalRiskLimits& limits) {
        std::unique_lock lock(mutex_);
        global_limits_ = limits;
    }

    void set_instrument_limits(InstrumentId instrument, const InstrumentRiskLimits& limits) {
        std::unique_lock lock(mutex_);
        instrument_limits_[instrument] = limits;
    }

    RiskCheckResult check_order(const Order& order, SignedQuantity current_position) {
        std::shared_lock lock(mutex_);

        if (!global_limits_.trading_enabled) {
            stats_.checks_failed.fetch_add(1);
            return RiskCheckResult::fail(RiskRejectCode::GLOBAL_HALT);
        }

        auto it = instrument_limits_.find(order.instrument);
        if (it != instrument_limits_.end()) {
            const auto& limits = it->second;

            if (!limits.enabled) {
                stats_.checks_failed.fetch_add(1);
                return RiskCheckResult::fail(RiskRejectCode::INSTRUMENT_DISABLED);
            }

            if (order.quantity > limits.max_order_size) {
                stats_.checks_failed.fetch_add(1);
                stats_.size_breaches.fetch_add(1);
                return RiskCheckResult::fail(RiskRejectCode::ORDER_SIZE_LIMIT);
            }

            SignedQuantity new_position = current_position;
            new_position +=
                (order.side == Side::BUY ? 1 : -1) * static_cast<SignedQuantity>(order.quantity);

            if (new_position > static_cast<SignedQuantity>(limits.max_long_position) ||
                new_position < -static_cast<SignedQuantity>(limits.max_short_position)) {
                stats_.checks_failed.fetch_add(1);
                stats_.position_breaches.fetch_add(1);
                return RiskCheckResult::fail(RiskRejectCode::POSITION_LIMIT);
            }
        }

        stats_.checks_passed.fetch_add(1);
        return RiskCheckResult::pass();
    }

    void update_pnl(Price realized_pnl, Price unrealized_pnl) {
        std::shared_lock lock(mutex_);
        Price total = realized_pnl + unrealized_pnl;

        if (total < Price::zero() && Price::zero() - total > global_limits_.max_loss) {
            stats_.loss_breaches.fetch_add(1);
            trigger_kill_switch(RiskRejectCode::LOSS_LIMIT, "Max loss exceeded");
        }
    }

    void trigger_kill_switch(RiskRejectCode reason, const std::string& msg) {
        {
            std::unique_lock lock(mutex_);
            if (!global_limits_.trading_enabled) return;
            global_limits_.trading_enabled = false;
        }
        stats_.kill_switch_activations.fetch_add(1);
        for (auto& cb : kill_switch_callbacks_)
            cb(reason, msg);
    }

    void reset_kill_switch() {
        std::unique_lock lock(mutex_);
        global_limits_.trading_enabled = true;
    }

    bool is_trading_enabled() const {
        std::shared_lock lock(mutex_);
        return global_limits_.trading_enabled;
    }

    void on_kill_switch(KillSwitchCallback cb) { kill_switch_callbacks_.push_back(std::move(cb)); }
    const RiskStats& stats() const { return stats_; }

private:
    mutable std::shared_mutex mutex_;
    GlobalRiskLimits global_limits_;
    std::unordered_map<InstrumentId, InstrumentRiskLimits> instrument_limits_;
    RiskStats stats_;
    std::vector<KillSwitchCallback> kill_switch_callbacks_;
};

} // namespace trading

#endif // TRADING_RISK_HPP
