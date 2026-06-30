#pragma once

/**
 * @file pricing_engine.hpp
 * @brief Main Pricing Engine - coordinates all pricing models
 */

#ifndef TRADING_PRICING_ENGINE_HPP
#define TRADING_PRICING_ENGINE_HPP

#include "../types.hpp"
#include "../order_book.hpp"
#include "greeks.hpp"
#include "models/mid_price_model.hpp"
#include "models/etf_model.hpp"
#include "models/options_model.hpp"

#include <unordered_map>
#include <vector>
#include <functional>
#include <mutex>
#include <shared_mutex>
#include <atomic>
#include <optional>

namespace trading::pricing {

//=============================================================================
// Instrument Classification
//=============================================================================

enum class InstrumentType : uint8_t {
    UNKNOWN = 0,
    EQUITY = 1,
    ETF = 2,
    FUTURE = 3,
    OPTION = 4,
    INDEX = 5,
};

struct InstrumentInfo {
    InstrumentId id;
    InstrumentType type = InstrumentType::UNKNOWN;
    std::string symbol;
    Price tick_size = Price(1);
    double multiplier = 1.0;
    InstrumentId underlying_id;
    bool is_tradeable = true;
    bool requires_underlying = false;
};

//=============================================================================
// Theoretical Value
//=============================================================================

struct TheoreticalValue {
    InstrumentId instrument;
    Price value;
    Price bid_theo;
    Price ask_theo;
    double confidence = 0.0;
    InstrumentType type = InstrumentType::UNKNOWN;
    std::string model_name;
    double implied_vol = 0.0;
    double delta = 0.0;
    double premium_discount = 0.0;
    Timestamp computed_at;
    uint64_t sequence = 0;

    bool is_valid() const { return value.is_valid() && confidence > 0; }
};

//=============================================================================
// Pricing Engine Statistics
//=============================================================================

struct PricingStats {
    std::atomic<uint64_t> updates_received{0};
    std::atomic<uint64_t> theos_computed{0};
    std::atomic<uint64_t> theos_published{0};
    std::atomic<int64_t> total_latency_ns{0};
    std::atomic<uint64_t> latency_samples{0};

    void record_latency(int64_t ns) {
        total_latency_ns.fetch_add(ns, std::memory_order_relaxed);
        latency_samples.fetch_add(1, std::memory_order_relaxed);
    }

    double average_latency_us() const {
        uint64_t samples = latency_samples.load();
        if (samples == 0) return 0.0;
        return static_cast<double>(total_latency_ns.load()) / samples / 1000.0;
    }

    void reset() {
        updates_received = theos_computed = theos_published = 0;
        total_latency_ns = latency_samples = 0;
    }
};

//=============================================================================
// Pricing Engine Configuration
//=============================================================================

struct PricingEngineConfig {
    double equity_stale_ms = 100;
    double etf_stale_ms = 200;
    double option_stale_ms = 500;
    MicrostructureParams mid_price_params;
    ETFPricingModel::Params etf_params;
    OptionsPricingModel::Params options_params;
    double theo_edge_ticks = 0.5;
};

//=============================================================================
// Pricing Engine
//=============================================================================

class PricingEngine {
public:
    using TheoCallback = std::function<void(const TheoreticalValue&)>;
    using Config = PricingEngineConfig;

    explicit PricingEngine(const Config& config = Config{})
        : config_(config), mid_price_model_(config.mid_price_params), etf_model_(config.etf_params),
          options_model_(config.options_params), sequence_(0) {}

    //=========================================================================
    // Instrument Registration
    //=========================================================================

    void register_instrument(const InstrumentInfo& info) {
        std::unique_lock lock(mutex_);
        instruments_[info.id] = info;
    }

    void register_etf(const ETFDefinition& def) {
        std::unique_lock lock(mutex_);
        etf_model_.register_etf(def);

        InstrumentInfo info;
        info.id = def.etf_instrument;
        info.type = InstrumentType::ETF;
        info.symbol = def.symbol;
        instruments_[info.id] = info;
    }

    void register_option(const OptionContract& contract) {
        std::unique_lock lock(mutex_);
        options_model_.register_option(contract);

        InstrumentInfo info;
        info.id = contract.option_id;
        info.type = InstrumentType::OPTION;
        info.symbol = contract.symbol;
        info.underlying_id = contract.underlying_id;
        info.requires_underlying = true;
        info.multiplier = contract.multiplier;
        instruments_[info.id] = info;
    }

    //=========================================================================
    // Market Data Input
    //=========================================================================

    void on_book_update(InstrumentId instrument, const OrderBookSnapshot& book) {
        Timestamp start = now();
        stats_.updates_received.fetch_add(1);

        std::shared_lock lock(mutex_);

        auto it = instruments_.find(instrument);
        if (it == instruments_.end()) return;

        const auto& info = it->second;
        TheoreticalValue theo;

        switch (info.type) {
        case InstrumentType::EQUITY:
        case InstrumentType::FUTURE:
            theo = price_equity(instrument, book, info);
            break;
        case InstrumentType::ETF:
            etf_model_.update_etf(instrument, book);
            theo = price_etf(instrument, book, info);
            break;
        case InstrumentType::OPTION:
            break;
        default:
            break;
        }

        update_etf_components(instrument, book);
        update_option_underlyings(instrument, book);

        if (theo.is_valid()) {
            cache_and_publish(theo);
        }

        int64_t latency = (now() - start).count();
        stats_.record_latency(latency);
    }

    void on_trade(InstrumentId instrument, const Trade& trade) {
        mid_price_model_.on_trade(trade.aggressor_side, trade.quantity);
    }

    //=========================================================================
    // Theo Access
    //=========================================================================

    std::optional<TheoreticalValue> get_theo(InstrumentId instrument) const {
        std::shared_lock lock(mutex_);
        auto it = theo_cache_.find(instrument);
        if (it == theo_cache_.end()) return std::nullopt;
        return it->second;
    }

    std::vector<TheoreticalValue> get_all_theos() const {
        std::shared_lock lock(mutex_);
        std::vector<TheoreticalValue> result;
        result.reserve(theo_cache_.size());
        for (const auto& [_, theo] : theo_cache_) {
            result.push_back(theo);
        }
        return result;
    }

    //=========================================================================
    // Subscriptions
    //=========================================================================

    void subscribe(TheoCallback callback) {
        std::unique_lock lock(mutex_);
        callbacks_.push_back(std::move(callback));
    }

    void subscribe(InstrumentId instrument, TheoCallback callback) {
        std::unique_lock lock(mutex_);
        instrument_callbacks_[instrument].push_back(std::move(callback));
    }

    //=========================================================================
    // Model Access
    //=========================================================================

    MidPriceModel& mid_price_model() { return mid_price_model_; }
    ETFPricingModel& etf_model() { return etf_model_; }
    OptionsPricingModel& options_model() { return options_model_; }

    const Config& config() const { return config_; }
    const PricingStats& stats() const { return stats_; }

private:
    //=========================================================================
    // Pricing Methods
    //=========================================================================

    TheoreticalValue price_equity(InstrumentId instrument, const OrderBookSnapshot& book,
                                  const InstrumentInfo& info) {
        TheoreticalValue result;
        result.instrument = instrument;
        result.type = info.type;
        result.model_name = "mid_price";
        result.computed_at = now();
        result.sequence = ++sequence_;

        auto mid_result = mid_price_model_.calculate(book, info.tick_size);

        if (!mid_result.is_valid()) {
            result.confidence = 0;
            return result;
        }

        result.value = mid_result.value;
        result.confidence = mid_result.confidence;

        double half_edge = config_.theo_edge_ticks * info.tick_size.to_double();
        result.bid_theo = Price::from_double(mid_result.value.to_double() - half_edge);
        result.ask_theo = Price::from_double(mid_result.value.to_double() + half_edge);

        stats_.theos_computed.fetch_add(1);
        return result;
    }

    TheoreticalValue price_etf(InstrumentId instrument, const OrderBookSnapshot& book,
                               const InstrumentInfo& info) {
        TheoreticalValue result;
        result.instrument = instrument;
        result.type = InstrumentType::ETF;
        result.model_name = "etf_nav";
        result.computed_at = now();
        result.sequence = ++sequence_;

        auto nav_result = etf_model_.calculate_nav(instrument);

        if (!nav_result.is_valid()) {
            return price_equity(instrument, book, info);
        }

        result.value = nav_result.nav;
        result.bid_theo = nav_result.nav_bid;
        result.ask_theo = nav_result.nav_ask;
        result.premium_discount = nav_result.premium_discount;
        result.confidence = nav_result.coverage;

        stats_.theos_computed.fetch_add(1);
        return result;
    }

    TheoreticalValue price_option(InstrumentId instrument) {
        TheoreticalValue result;
        result.instrument = instrument;
        result.type = InstrumentType::OPTION;
        result.model_name = "black_scholes";
        result.computed_at = now();
        result.sequence = ++sequence_;

        auto opt_result = options_model_.price_option(instrument);

        if (!opt_result.is_valid) {
            result.confidence = 0;
            return result;
        }

        result.value = opt_result.theo;
        result.bid_theo = opt_result.theo_bid;
        result.ask_theo = opt_result.theo_ask;
        result.implied_vol = opt_result.implied_vol;
        result.delta = opt_result.greeks.delta;
        result.confidence = 1.0;

        stats_.theos_computed.fetch_add(1);
        return result;
    }

    //=========================================================================
    // Dependent Instrument Updates
    //=========================================================================

    void update_etf_components(InstrumentId component, const OrderBookSnapshot& book) {
        auto etfs = etf_model_.get_etfs_for_component(component);

        for (const auto& etf_id : etfs) {
            etf_model_.update_component(component, book);

            auto it = instruments_.find(etf_id);
            if (it != instruments_.end()) {
                auto theo = price_etf(etf_id, OrderBookSnapshot{}, it->second);
                if (theo.is_valid()) {
                    cache_and_publish(theo);
                }
            }
        }
    }

    void update_option_underlyings(InstrumentId underlying, const OrderBookSnapshot& book) {
        options_model_.update_underlying(underlying, book.mid_price());

        auto& surface = options_model_.get_surface(underlying);
        surface.set_atm_reference(book.mid_price().to_double(), surface.atm_vol());

        for (const auto& [inst_id, info] : instruments_) {
            if (info.type == InstrumentType::OPTION && info.underlying_id == underlying) {
                auto theo = price_option(inst_id);
                if (theo.is_valid()) {
                    cache_and_publish(theo);
                }
            }
        }
    }

    //=========================================================================
    // Publishing
    //=========================================================================

    void cache_and_publish(const TheoreticalValue& theo) {
        theo_cache_[theo.instrument] = theo;

        for (auto& callback : callbacks_) {
            callback(theo);
        }

        auto it = instrument_callbacks_.find(theo.instrument);
        if (it != instrument_callbacks_.end()) {
            for (auto& callback : it->second) {
                callback(theo);
            }
        }

        stats_.theos_published.fetch_add(1);
    }

private:
    Config config_;
    mutable std::shared_mutex mutex_;

    std::unordered_map<InstrumentId, InstrumentInfo> instruments_;

    MidPriceModel mid_price_model_;
    ETFPricingModel etf_model_;
    OptionsPricingModel options_model_;

    std::unordered_map<InstrumentId, TheoreticalValue> theo_cache_;

    std::vector<TheoCallback> callbacks_;
    std::unordered_map<InstrumentId, std::vector<TheoCallback>> instrument_callbacks_;

    std::atomic<uint64_t> sequence_;
    mutable PricingStats stats_;
};

} // namespace trading::pricing

#endif // TRADING_PRICING_ENGINE_HPP
