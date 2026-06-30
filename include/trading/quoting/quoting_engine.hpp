#pragma once

/**
 * @file quoting_engine.hpp
 * @brief Main Quoting/Market-Making Engine
 * 
 * The Quoting Engine is responsible for:
 * 1. Receiving theoretical values from the Pricing Engine
 * 2. Generating quotes using the QuoteGenerator
 * 3. Managing quote state per instrument
 * 4. Sending orders through the Order Manager
 * 5. Handling fills and updating positions
 */

#ifndef TRADING_QUOTING_ENGINE_HPP
#define TRADING_QUOTING_ENGINE_HPP

#include "quoting_types.hpp"
#include "quote_generator.hpp"
#include "../order_manager.hpp"
#include "../pricing/pricing_engine.hpp"

#include <unordered_map>
#include <mutex>
#include <shared_mutex>
#include <functional>
#include <atomic>
#include <optional>

namespace trading::quoting {

/**
 * @brief Main Quoting Engine
 */
class QuotingEngine {
public:
    using QuoteCallback = std::function<void(const Quote&)>;
    using FillCallback = std::function<void(InstrumentId, Side, Quantity, Price)>;

    struct Config {
        bool auto_quote;
        double stale_quote_ms;

        Config() : auto_quote(true), stale_quote_ms(5000.0) {}
    };

    explicit QuotingEngine(OrderManager* order_manager = nullptr)
        : order_manager_(order_manager), config_(), enabled_(false), sequence_(0) {}

    QuotingEngine(OrderManager* order_manager, const Config& config)
        : order_manager_(order_manager), config_(config), enabled_(false), sequence_(0) {}

    //=========================================================================
    // Instrument Configuration
    //=========================================================================

    void configure_instrument(InstrumentId instrument, const QuotingParams& params) {
        std::unique_lock lock(mutex_);
        auto& state = states_[instrument];
        state.instrument = instrument;
        generators_[instrument] = QuoteGenerator(params);
        params_[instrument] = params;
    }

    std::optional<QuotingParams> get_params(InstrumentId instrument) const {
        std::shared_lock lock(mutex_);
        auto it = params_.find(instrument);
        if (it == params_.end()) return std::nullopt;
        return it->second;
    }

    void update_params(InstrumentId instrument, const QuotingParams& params) {
        std::unique_lock lock(mutex_);
        auto gen_it = generators_.find(instrument);
        if (gen_it != generators_.end()) {
            gen_it->second.set_params(params);
        }
        params_[instrument] = params;
    }

    //=========================================================================
    // Engine Control
    //=========================================================================

    void start() { enabled_.store(true); }

    void stop() {
        enabled_.store(false);
        cancel_all_quotes();
    }

    bool is_enabled() const { return enabled_.load(); }

    void set_instrument_enabled(InstrumentId instrument, bool enabled) {
        std::unique_lock lock(mutex_);
        auto it = states_.find(instrument);
        if (it != states_.end()) {
            it->second.quoting_enabled = enabled;
            if (!enabled) {
                cancel_quotes_for_instrument(instrument);
            }
        }
    }

    //=========================================================================
    // Theoretical Value Input
    //=========================================================================

    void on_theo_update(const pricing::TheoreticalValue& theo) {
        if (!enabled_.load()) return;

        Timestamp start = now();
        stats_.theo_updates.fetch_add(1);

        std::unique_lock lock(mutex_);

        auto state_it = states_.find(theo.instrument);
        if (state_it == states_.end()) return;

        auto& state = state_it->second;
        if (!state.quoting_enabled) return;

        auto gen_it = generators_.find(theo.instrument);
        if (gen_it == generators_.end()) return;

        OrderBookSnapshot empty_book;
        Quote new_quote = gen_it->second.generate(theo, state.position, empty_book);
        new_quote.sequence = ++sequence_;

        stats_.quotes_generated.fetch_add(1);

        QuoteDecision decision = decide_action(state, new_quote);

        if (decision.action != QuoteAction::NONE) {
            execute_decision(state, decision);
        }

        int64_t latency = (now() - start).count();
        stats_.record_latency(latency);
    }

    //=========================================================================
    // Order Events
    //=========================================================================

    void on_order_ack(OrderId order_id, ExchangeOrderId exchange_id) {
        std::unique_lock lock(mutex_);
        for (auto& [inst, state] : states_) {
            if (state.bid_order_id == order_id) {
                state.bid_order_status = OrderStatus::NEW;
                state.is_quoting = true;
                return;
            }
            if (state.ask_order_id == order_id) {
                state.ask_order_status = OrderStatus::NEW;
                state.is_quoting = true;
                return;
            }
        }
    }

    void on_fill(OrderId order_id, Price fill_price, Quantity fill_qty) {
        std::unique_lock lock(mutex_);
        for (auto& [inst, state] : states_) {
            if (state.bid_order_id == order_id) {
                state.apply_fill(Side::BUY, fill_qty, fill_price);
                stats_.fills_received.fetch_add(1);
                for (auto& cb : fill_callbacks_) {
                    cb(inst, Side::BUY, fill_qty, fill_price);
                }
                return;
            }
            if (state.ask_order_id == order_id) {
                state.apply_fill(Side::SELL, fill_qty, fill_price);
                stats_.fills_received.fetch_add(1);
                for (auto& cb : fill_callbacks_) {
                    cb(inst, Side::SELL, fill_qty, fill_price);
                }
                return;
            }
        }
    }

    void on_cancel(OrderId order_id) {
        std::unique_lock lock(mutex_);
        for (auto& [inst, state] : states_) {
            if (state.bid_order_id == order_id) {
                state.bid_order_id = OrderId{};
                state.bid_order_status = OrderStatus::CANCELLED;
                update_quoting_flag(state);
                return;
            }
            if (state.ask_order_id == order_id) {
                state.ask_order_id = OrderId{};
                state.ask_order_status = OrderStatus::CANCELLED;
                update_quoting_flag(state);
                return;
            }
        }
    }

    //=========================================================================
    // State Access
    //=========================================================================

    std::optional<QuoteState> get_state(InstrumentId instrument) const {
        std::shared_lock lock(mutex_);
        auto it = states_.find(instrument);
        if (it == states_.end()) return std::nullopt;
        return it->second;
    }

    std::optional<Quote> get_quote(InstrumentId instrument) const {
        std::shared_lock lock(mutex_);
        auto it = states_.find(instrument);
        if (it == states_.end()) return std::nullopt;
        return it->second.current_quote;
    }

    SignedQuantity get_position(InstrumentId instrument) const {
        std::shared_lock lock(mutex_);
        auto it = states_.find(instrument);
        if (it == states_.end()) return 0;
        return it->second.position;
    }

    std::vector<QuoteState> get_all_states() const {
        std::shared_lock lock(mutex_);
        std::vector<QuoteState> result;
        for (const auto& [_, state] : states_) {
            result.push_back(state);
        }
        return result;
    }

    //=========================================================================
    // Subscriptions
    //=========================================================================

    void on_quote(QuoteCallback callback) {
        std::unique_lock lock(mutex_);
        quote_callbacks_.push_back(std::move(callback));
    }

    void on_fill_event(FillCallback callback) {
        std::unique_lock lock(mutex_);
        fill_callbacks_.push_back(std::move(callback));
    }

    const QuotingStats& stats() const { return stats_; }
    const Config& config() const { return config_; }

private:
    QuoteDecision decide_action(const QuoteState& state, const Quote& new_quote) {
        if (!new_quote.is_valid) {
            if (state.is_quoting) {
                return QuoteDecision::cancel("Invalid quote");
            }
            return QuoteDecision::none("No valid quote");
        }

        if (!state.is_quoting) {
            return QuoteDecision::send(new_quote, "New quote");
        }

        auto params_it = params_.find(state.instrument);
        double min_interval =
            (params_it != params_.end()) ? params_it->second.min_update_interval_ms : 10.0;

        if (state.needs_update(new_quote, min_interval)) {
            return QuoteDecision::update(new_quote, "Quote changed");
        }

        return QuoteDecision::none("No change needed");
    }

    void execute_decision(QuoteState& state, const QuoteDecision& decision) {
        switch (decision.action) {
        case QuoteAction::SEND_NEW:
        case QuoteAction::UPDATE:
            send_quote(state, decision.quote);
            break;
        case QuoteAction::CANCEL:
            cancel_quotes_for_instrument(state.instrument);
            break;
        default:
            break;
        }
    }

    void send_quote(QuoteState& state, const Quote& quote) {
        if (!order_manager_) {
            state.current_quote = quote;
            state.last_quote_time = now();
            state.quotes_generated++;
            for (auto& cb : quote_callbacks_) {
                cb(quote);
            }
            return;
        }

        if (state.bid_order_id.is_valid()) {
            order_manager_->cancel_order({state.bid_order_id});
            state.bid_order_id = OrderId{};
        }
        if (state.ask_order_id.is_valid()) {
            order_manager_->cancel_order({state.ask_order_id});
            state.ask_order_id = OrderId{};
        }

        if (quote.bid_enabled && quote.bid_size > 0) {
            NewOrderRequest bid_req;
            bid_req.instrument = quote.instrument;
            bid_req.side = Side::BUY;
            bid_req.type = OrderType::LIMIT;
            bid_req.tif = TimeInForce::DAY;
            bid_req.price = quote.bid_price;
            bid_req.quantity = quote.bid_size;

            auto result = order_manager_->submit_order(bid_req);
            if (result.success) {
                state.bid_order_id = result.order_id;
                state.bid_order_status = OrderStatus::PENDING_NEW;
            }
        }

        if (quote.ask_enabled && quote.ask_size > 0) {
            NewOrderRequest ask_req;
            ask_req.instrument = quote.instrument;
            ask_req.side = Side::SELL;
            ask_req.type = OrderType::LIMIT;
            ask_req.tif = TimeInForce::DAY;
            ask_req.price = quote.ask_price;
            ask_req.quantity = quote.ask_size;

            auto result = order_manager_->submit_order(ask_req);
            if (result.success) {
                state.ask_order_id = result.order_id;
                state.ask_order_status = OrderStatus::PENDING_NEW;
            }
        }

        state.current_quote = quote;
        state.last_quote_time = now();
        state.quotes_generated++;
        state.quotes_sent++;
        stats_.quotes_sent.fetch_add(1);

        for (auto& cb : quote_callbacks_) {
            cb(quote);
        }
    }

    void cancel_quotes_for_instrument(InstrumentId instrument) {
        auto it = states_.find(instrument);
        if (it == states_.end()) return;

        auto& state = it->second;
        if (order_manager_) {
            if (state.bid_order_id.is_valid()) {
                order_manager_->cancel_order({state.bid_order_id});
            }
            if (state.ask_order_id.is_valid()) {
                order_manager_->cancel_order({state.ask_order_id});
            }
        }

        state.bid_order_id = OrderId{};
        state.ask_order_id = OrderId{};
        state.is_quoting = false;
        stats_.quotes_cancelled.fetch_add(1);
    }

    void cancel_all_quotes() {
        std::unique_lock lock(mutex_);
        for (auto& [inst, _] : states_) {
            cancel_quotes_for_instrument(inst);
        }
    }

    void update_quoting_flag(QuoteState& state) {
        state.is_quoting = state.bid_order_id.is_valid() || state.ask_order_id.is_valid();
    }

private:
    OrderManager* order_manager_;
    Config config_;

    mutable std::shared_mutex mutex_;

    std::unordered_map<InstrumentId, QuoteState> states_;
    std::unordered_map<InstrumentId, QuoteGenerator> generators_;
    std::unordered_map<InstrumentId, QuotingParams> params_;

    std::vector<QuoteCallback> quote_callbacks_;
    std::vector<FillCallback> fill_callbacks_;

    std::atomic<bool> enabled_;
    std::atomic<uint64_t> sequence_;

    QuotingStats stats_;
};

} // namespace trading::quoting

#endif // TRADING_QUOTING_ENGINE_HPP
