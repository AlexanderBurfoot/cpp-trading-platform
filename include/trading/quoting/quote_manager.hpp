#pragma once

/**
 * @file quote_manager.hpp
 * @brief Manages working quotes and determines when to update them
 * 
 * The quote manager:
 * 1. Tracks current working quotes per instrument
 * 2. Compares desired quotes to working quotes
 * 3. Decides when to update (based on thresholds)
 * 4. Handles order events (fills, cancels, rejects)
 */

#ifndef TRADING_QUOTING_QUOTE_MANAGER_HPP
#define TRADING_QUOTING_QUOTE_MANAGER_HPP

#include "trading/types.hpp"
#include "trading/order_manager.hpp"
#include "quote_types.hpp"
#include "spread_calculator.hpp"

#include <unordered_map>
#include <functional>
#include <mutex>
#include <atomic>

namespace trading::quoting {

//=============================================================================
// Quote Manager Statistics
//=============================================================================

struct QuoteManagerStats {
    std::atomic<uint64_t> quotes_generated{0};
    std::atomic<uint64_t> quotes_sent{0};
    std::atomic<uint64_t> quotes_updated{0};
    std::atomic<uint64_t> quotes_canceled{0};
    std::atomic<uint64_t> quotes_filled{0};
    std::atomic<uint64_t> quotes_rejected{0};
    std::atomic<uint64_t> updates_skipped{0};   ///< Skipped due to thresholds
    std::atomic<uint64_t> updates_throttled{0}; ///< Skipped due to timing

    void reset() {
        quotes_generated = quotes_sent = quotes_updated = 0;
        quotes_canceled = quotes_filled = quotes_rejected = 0;
        updates_skipped = updates_throttled = 0;
    }
};

//=============================================================================
// Quote Manager
//=============================================================================

/**
 * @brief Manages quote state and update decisions
 */
class QuoteManager {
public:
    using EventCallback = std::function<void(const QuoteEvent&)>;
    using InstructionCallback = std::function<void(const QuoteInstruction&)>;

    QuoteManager() = default;

    //=========================================================================
    // Configuration
    //=========================================================================

    /**
     * @brief Set parameters for an instrument
     */
    void set_params(InstrumentId instrument, const QuoteParams& params) {
        std::lock_guard<std::mutex> lock(mutex_);
        params_[instrument] = params;

        // Initialize state if needed
        if (states_.find(instrument) == states_.end()) {
            QuoteState state;
            state.instrument = instrument;
            states_[instrument] = state;
        }
    }

    /**
     * @brief Get parameters for an instrument
     */
    std::optional<QuoteParams> get_params(InstrumentId instrument) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = params_.find(instrument);
        if (it == params_.end()) return std::nullopt;
        return it->second;
    }

    /**
     * @brief Set quoting mode for an instrument
     */
    void set_mode(InstrumentId instrument, QuotingMode mode) {
        std::lock_guard<std::mutex> lock(mutex_);
        modes_[instrument] = mode;

        if (mode == QuotingMode::OFF) {
            // Generate cancel instructions
            cancel_quotes(instrument);
        }
    }

    /**
     * @brief Get quoting mode
     */
    QuotingMode get_mode(InstrumentId instrument) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = modes_.find(instrument);
        return (it != modes_.end()) ? it->second : QuotingMode::OFF;
    }

    //=========================================================================
    // Quote Generation
    //=========================================================================

    /**
     * @brief Generate quote instruction based on theo and current state
     * 
     * This is the main entry point - called when theo updates.
     */
    QuoteInstruction generate_quotes(InstrumentId instrument, Price theo, double confidence,
                                     SignedQuantity position,
                                     const MarketConditions& conditions = MarketConditions{}) {
        std::lock_guard<std::mutex> lock(mutex_);

        QuoteInstruction instruction;
        instruction.instrument = instrument;
        instruction.theo = theo;
        instruction.confidence = confidence;
        instruction.generated_at = now();
        instruction.sequence = ++sequence_;

        stats_.quotes_generated.fetch_add(1);

        // Check if quoting is enabled
        auto mode_it = modes_.find(instrument);
        QuotingMode mode = (mode_it != modes_.end()) ? mode_it->second : QuotingMode::OFF;

        if (mode == QuotingMode::OFF) {
            instruction.reason = "Quoting disabled";
            return instruction;
        }

        // Get params
        auto params_it = params_.find(instrument);
        if (params_it == params_.end()) {
            instruction.reason = "No params configured";
            return instruction;
        }
        const auto& params = params_it->second;

        // Get current state
        auto& state = states_[instrument];
        state.position = position;

        // Check confidence threshold
        if (confidence < params.min_confidence) {
            instruction.reason = "Low confidence";
            // Generate cancels if we have working quotes
            if (state.has_working_bid()) {
                instruction.bid.action = QuoteAction::CANCEL;
                instruction.bid.existing_order_id = state.bid_quote.order_id;
            }
            if (state.has_working_ask()) {
                instruction.ask.action = QuoteAction::CANCEL;
                instruction.ask.existing_order_id = state.ask_quote.order_id;
            }
            return instruction;
        }

        // Check theo staleness
        if (theo.is_valid()) {
            state.last_theo = theo;
            state.last_theo_time = now();
        }

        // Calculate desired quotes
        SpreadResult spread = calculator_.calculate(theo, position, params, conditions);

        if (!spread.is_valid()) {
            instruction.reason = "Invalid spread calculation";
            return instruction;
        }

        auto [bid_size, ask_size] = calculator_.calculate_sizes(position, params);
        auto [should_bid, should_ask] = calculator_.should_quote_sides(position, params);

        // Handle UNWIND mode
        if (mode == QuotingMode::UNWIND) {
            if (position > 0) {
                should_bid = false; // Only quote asks to reduce long
            } else if (position < 0) {
                should_ask = false; // Only quote bids to reduce short
            }
        }

        // Generate bid instruction
        instruction.bid =
            generate_leg_instruction(Side::BUY, spread.bid_price, bid_size, should_bid,
                                     state.bid_quote, params, state.last_update_time);

        // Generate ask instruction
        instruction.ask =
            generate_leg_instruction(Side::SELL, spread.ask_price, ask_size, should_ask,
                                     state.ask_quote, params, state.last_update_time);

        // Set reason
        if (instruction.has_bid() || instruction.has_ask()) {
            instruction.reason = "Normal quoting";
        } else if (instruction.bid.action == QuoteAction::HOLD &&
                   instruction.ask.action == QuoteAction::HOLD) {
            instruction.reason = "Quotes within threshold";
            stats_.updates_skipped.fetch_add(1);
        }

        return instruction;
    }

    /**
     * @brief Cancel all quotes for an instrument
     */
    QuoteInstruction cancel_quotes(InstrumentId instrument) {
        QuoteInstruction instruction;
        instruction.instrument = instrument;
        instruction.generated_at = now();
        instruction.sequence = ++sequence_;
        instruction.reason = "Cancel all";

        auto state_it = states_.find(instrument);
        if (state_it == states_.end()) {
            return instruction;
        }

        auto& state = state_it->second;

        if (state.has_working_bid()) {
            instruction.bid.side = Side::BUY;
            instruction.bid.action = QuoteAction::CANCEL;
            instruction.bid.existing_order_id = state.bid_quote.order_id;
        }

        if (state.has_working_ask()) {
            instruction.ask.side = Side::SELL;
            instruction.ask.action = QuoteAction::CANCEL;
            instruction.ask.existing_order_id = state.ask_quote.order_id;
        }

        return instruction;
    }

    //=========================================================================
    // Order Event Handling
    //=========================================================================

    /**
     * @brief Handle order acknowledgment
     */
    void on_order_ack(InstrumentId instrument, Side side, OrderId order_id, Price price,
                      Quantity size) {
        std::lock_guard<std::mutex> lock(mutex_);

        auto it = states_.find(instrument);
        if (it == states_.end()) return;

        auto& state = it->second;
        auto& quote = (side == Side::BUY) ? state.bid_quote : state.ask_quote;

        quote.order_id = order_id;
        quote.price = price;
        quote.size = size;
        quote.filled = 0;
        quote.sent_at = now();
        quote.is_active = true;

        state.last_update_time = now();
        state.quotes_sent++;
        stats_.quotes_sent.fetch_add(1);

        publish_event(QuoteEvent::Type::QUOTE_ACKNOWLEDGED, instrument, side, price, size,
                      order_id);
    }

    /**
     * @brief Handle order fill
     */
    void on_fill(InstrumentId instrument, Side side, OrderId order_id, Quantity fill_qty,
                 Price fill_price) {
        std::lock_guard<std::mutex> lock(mutex_);

        auto it = states_.find(instrument);
        if (it == states_.end()) return;

        auto& state = it->second;
        auto& quote = (side == Side::BUY) ? state.bid_quote : state.ask_quote;

        if (quote.order_id == order_id) {
            quote.filled += fill_qty;

            // Update position
            if (side == Side::BUY) {
                state.position += static_cast<SignedQuantity>(fill_qty);
            } else {
                state.position -= static_cast<SignedQuantity>(fill_qty);
            }

            // Check if fully filled
            if (quote.filled >= quote.size) {
                quote.is_active = false;
                state.quotes_filled++;
            }

            stats_.quotes_filled.fetch_add(1);
            publish_event(QuoteEvent::Type::QUOTE_FILLED, instrument, side, fill_price, fill_qty,
                          order_id);
        }
    }

    /**
     * @brief Handle order cancel
     */
    void on_cancel(InstrumentId instrument, Side side, OrderId order_id) {
        std::lock_guard<std::mutex> lock(mutex_);

        auto it = states_.find(instrument);
        if (it == states_.end()) return;

        auto& state = it->second;
        auto& quote = (side == Side::BUY) ? state.bid_quote : state.ask_quote;

        if (quote.order_id == order_id) {
            quote.is_active = false;
            state.quotes_canceled++;
            stats_.quotes_canceled.fetch_add(1);

            publish_event(QuoteEvent::Type::QUOTE_CANCELED, instrument, side, quote.price,
                          quote.remaining(), order_id);
        }
    }

    /**
     * @brief Handle order reject
     */
    void on_reject(InstrumentId instrument, Side side, OrderId order_id,
                   const std::string& reason) {
        std::lock_guard<std::mutex> lock(mutex_);

        auto it = states_.find(instrument);
        if (it == states_.end()) return;

        auto& state = it->second;
        auto& quote = (side == Side::BUY) ? state.bid_quote : state.ask_quote;

        if (quote.order_id == order_id || !quote.is_active) {
            quote.is_active = false;
            stats_.quotes_rejected.fetch_add(1);

            QuoteEvent event;
            event.type = QuoteEvent::Type::QUOTE_REJECTED;
            event.instrument = instrument;
            event.side = side;
            event.order_id = order_id;
            event.timestamp = now();
            event.message = reason;

            for (auto& cb : event_callbacks_) {
                cb(event);
            }
        }
    }

    //=========================================================================
    // State Access
    //=========================================================================

    /**
     * @brief Get current quote state for an instrument
     */
    std::optional<QuoteState> get_state(InstrumentId instrument) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = states_.find(instrument);
        if (it == states_.end()) return std::nullopt;
        return it->second;
    }

    /**
     * @brief Get all active instruments
     */
    std::vector<InstrumentId> active_instruments() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<InstrumentId> result;
        for (const auto& [inst, mode] : modes_) {
            if (mode != QuotingMode::OFF) {
                result.push_back(inst);
            }
        }
        return result;
    }

    //=========================================================================
    // Subscriptions
    //=========================================================================

    void subscribe_events(EventCallback callback) {
        std::lock_guard<std::mutex> lock(mutex_);
        event_callbacks_.push_back(std::move(callback));
    }

    //=========================================================================
    // Statistics
    //=========================================================================

    const QuoteManagerStats& stats() const { return stats_; }

private:
    QuoteLeg generate_leg_instruction(Side side, Price desired_price, Quantity desired_size,
                                      bool should_quote, const QuoteState::WorkingQuote& current,
                                      const QuoteParams& params, Timestamp last_update) {
        QuoteLeg leg;
        leg.side = side;
        leg.price = desired_price;
        leg.size = desired_size;
        leg.existing_order_id = current.order_id;

        // Don't quote this side
        if (!should_quote) {
            if (current.is_active) {
                leg.action = QuoteAction::CANCEL;
            } else {
                leg.action = QuoteAction::NONE;
            }
            return leg;
        }

        // No current quote - send new
        if (!current.is_active) {
            leg.action = QuoteAction::NEW;
            return leg;
        }

        // Check timing throttle
        double ms_since_update = to_millis(now() - last_update);
        if (ms_since_update < params.min_quote_life_ms) {
            leg.action = QuoteAction::HOLD;
            stats_.updates_throttled.fetch_add(1);
            return leg;
        }

        // Check if price change exceeds threshold
        double price_diff_ticks =
            std::abs(static_cast<double>(desired_price.ticks() - current.price.ticks()) /
                     static_cast<double>(params.tick_size.ticks()));

        if (price_diff_ticks < params.reprice_threshold_ticks) {
            // Price close enough - hold
            leg.action = QuoteAction::HOLD;
            return leg;
        }

        // Need to update
        leg.action = QuoteAction::UPDATE;
        stats_.quotes_updated.fetch_add(1);
        return leg;
    }

    void publish_event(QuoteEvent::Type type, InstrumentId instrument, Side side, Price price,
                       Quantity qty, OrderId order_id) {
        QuoteEvent event;
        event.type = type;
        event.instrument = instrument;
        event.side = side;
        event.price = price;
        event.quantity = qty;
        event.order_id = order_id;
        event.timestamp = now();

        for (auto& cb : event_callbacks_) {
            cb(event);
        }
    }

private:
    mutable std::mutex mutex_;

    std::unordered_map<InstrumentId, QuoteParams> params_;
    std::unordered_map<InstrumentId, QuoteState> states_;
    std::unordered_map<InstrumentId, QuotingMode> modes_;

    SpreadCalculator calculator_;

    std::vector<EventCallback> event_callbacks_;

    std::atomic<uint64_t> sequence_{0};
    QuoteManagerStats stats_;
};

} // namespace trading::quoting

#endif // TRADING_QUOTING_QUOTE_MANAGER_HPP
