#pragma once

/**
 * @file venue_manager.hpp
 * @brief Manages venue configurations and real-time state
 * 
 * The VenueManager:
 * 1. Stores venue configurations
 * 2. Maintains real-time venue state (quotes, status)
 * 3. Calculates NBBO across venues
 * 4. Tracks venue performance metrics
 */

#ifndef TRADING_ROUTING_VENUE_MANAGER_HPP
#define TRADING_ROUTING_VENUE_MANAGER_HPP

#include "routing_types.hpp"
#include <unordered_map>
#include <vector>
#include <mutex>
#include <shared_mutex>
#include <algorithm>

namespace trading::routing {

/**
 * @brief Manages venues and their state
 */
class VenueManager {
public:
    VenueManager() = default;

    //=========================================================================
    // Venue Configuration
    //=========================================================================

    /**
     * @brief Add or update a venue configuration
     */
    void add_venue(const VenueConfig& config) {
        std::unique_lock lock(mutex_);
        venues_[config.id] = config;
    }

    /**
     * @brief Remove a venue
     */
    void remove_venue(RoutingVenueId id) {
        std::unique_lock lock(mutex_);
        venues_.erase(id);
        // Also clean up state
        for (auto& [inst, states] : venue_states_) {
            states.erase(id);
        }
    }

    /**
     * @brief Enable/disable a venue
     */
    void set_venue_enabled(RoutingVenueId id, bool enabled) {
        std::unique_lock lock(mutex_);
        auto it = venues_.find(id);
        if (it != venues_.end()) {
            it->second.is_enabled = enabled;
        }
    }

    /**
     * @brief Get venue configuration
     */
    std::optional<VenueConfig> get_venue(RoutingVenueId id) const {
        std::shared_lock lock(mutex_);
        auto it = venues_.find(id);
        if (it == venues_.end()) return std::nullopt;
        return it->second;
    }

    /**
     * @brief Get all venue configurations
     */
    std::vector<VenueConfig> get_all_venues() const {
        std::shared_lock lock(mutex_);
        std::vector<VenueConfig> result;
        for (const auto& [_, config] : venues_) {
            result.push_back(config);
        }
        return result;
    }

    /**
     * @brief Get enabled venues for an instrument
     */
    std::vector<VenueConfig> get_enabled_venues() const {
        std::shared_lock lock(mutex_);
        std::vector<VenueConfig> result;
        for (const auto& [_, config] : venues_) {
            if (config.is_enabled) {
                result.push_back(config);
            }
        }
        // Sort by priority
        std::sort(result.begin(), result.end(), [](const VenueConfig& a, const VenueConfig& b) {
            return a.priority < b.priority;
        });
        return result;
    }

    //=========================================================================
    // Real-time State Updates
    //=========================================================================

    /**
     * @brief Update venue state from market data
     */
    void update_venue_state(const VenueState& state) {
        std::unique_lock lock(mutex_);
        venue_states_[state.instrument][state.venue] = state;

        // Recalculate NBBO for this instrument
        recalculate_nbbo(state.instrument);
    }

    /**
     * @brief Update just the quotes for a venue
     */
    void update_quotes(RoutingVenueId venue, InstrumentId instrument, Price bid, Quantity bid_size,
                       Price ask, Quantity ask_size) {
        std::unique_lock lock(mutex_);

        auto& state = venue_states_[instrument][venue];
        state.venue = venue;
        state.instrument = instrument;
        state.bid_price = bid;
        state.bid_size = bid_size;
        state.ask_price = ask;
        state.ask_size = ask_size;
        state.last_update = now();

        // Mark as connected/trading if we got quotes
        if (bid.is_valid() && ask.is_valid()) {
            state.is_connected = true;
            state.is_trading = true;
        }

        recalculate_nbbo(instrument);
    }

    /**
     * @brief Update venue connection status
     */
    void set_venue_connected(RoutingVenueId venue, bool connected) {
        std::unique_lock lock(mutex_);
        for (auto& [inst, states] : venue_states_) {
            auto it = states.find(venue);
            if (it != states.end()) {
                it->second.is_connected = connected;
                if (!connected) {
                    it->second.is_trading = false;
                }
            }
        }
    }

    /**
     * @brief Set trading halted for venue/instrument
     */
    void set_halted(RoutingVenueId venue, InstrumentId instrument, bool halted) {
        std::unique_lock lock(mutex_);
        auto& state = venue_states_[instrument][venue];
        state.is_halted = halted;
        state.is_trading = !halted && state.is_connected;
    }

    //=========================================================================
    // State Access
    //=========================================================================

    /**
     * @brief Get venue state for an instrument
     */
    std::optional<VenueState> get_venue_state(RoutingVenueId venue, InstrumentId instrument) const {
        std::shared_lock lock(mutex_);

        auto inst_it = venue_states_.find(instrument);
        if (inst_it == venue_states_.end()) return std::nullopt;

        auto venue_it = inst_it->second.find(venue);
        if (venue_it == inst_it->second.end()) return std::nullopt;

        return venue_it->second;
    }

    /**
     * @brief Get all venue states for an instrument
     */
    std::vector<VenueState> get_all_venue_states(InstrumentId instrument) const {
        std::shared_lock lock(mutex_);

        std::vector<VenueState> result;

        auto inst_it = venue_states_.find(instrument);
        if (inst_it != venue_states_.end()) {
            for (const auto& [_, state] : inst_it->second) {
                result.push_back(state);
            }
        }

        return result;
    }

    /**
     * @brief Get venues with valid quotes for an instrument
     */
    std::vector<VenueState> get_quoting_venues(InstrumentId instrument) const {
        std::shared_lock lock(mutex_);

        std::vector<VenueState> result;

        auto inst_it = venue_states_.find(instrument);
        if (inst_it != venue_states_.end()) {
            for (const auto& [venue_id, state] : inst_it->second) {
                // Check venue is enabled
                auto cfg_it = venues_.find(venue_id);
                if (cfg_it != venues_.end() && cfg_it->second.is_enabled) {
                    if (state.has_quotes()) {
                        result.push_back(state);
                    }
                }
            }
        }

        return result;
    }

    //=========================================================================
    // NBBO
    //=========================================================================

    /**
     * @brief Get current NBBO for an instrument
     */
    std::optional<NBBO> get_nbbo(InstrumentId instrument) const {
        std::shared_lock lock(mutex_);

        auto it = nbbo_cache_.find(instrument);
        if (it == nbbo_cache_.end()) return std::nullopt;
        return it->second;
    }

    //=========================================================================
    // Performance Tracking
    //=========================================================================

    /**
     * @brief Record a fill for performance tracking
     */
    void record_fill(RoutingVenueId venue, InstrumentId instrument, Quantity qty,
                     int64_t latency_us) {
        std::unique_lock lock(mutex_);

        auto& state = venue_states_[instrument][venue];
        state.orders_filled++;

        // Update rolling metrics
        double alpha = 0.1; // Exponential moving average
        state.recent_fill_rate = state.recent_fill_rate * (1 - alpha) + 1.0 * alpha;
        state.recent_latency_us = state.recent_latency_us * (1 - alpha) + latency_us * alpha;
    }

    /**
     * @brief Record an order send (for fill rate calculation)
     */
    void record_order_sent(RoutingVenueId venue, InstrumentId instrument) {
        std::unique_lock lock(mutex_);

        auto& state = venue_states_[instrument][venue];
        state.orders_sent++;
    }

    /**
     * @brief Record a reject/cancel (miss for fill rate)
     */
    void record_miss(RoutingVenueId venue, InstrumentId instrument) {
        std::unique_lock lock(mutex_);

        auto& state = venue_states_[instrument][venue];
        double alpha = 0.1;
        state.recent_fill_rate = state.recent_fill_rate * (1 - alpha);
    }

private:
    /**
     * @brief Recalculate NBBO for an instrument
     */
    void recalculate_nbbo(InstrumentId instrument) {
        // Called with lock held

        NBBO nbbo;
        nbbo.timestamp = now();

        auto inst_it = venue_states_.find(instrument);
        if (inst_it == venue_states_.end()) {
            nbbo_cache_.erase(instrument);
            return;
        }

        for (const auto& [venue_id, state] : inst_it->second) {
            // Check venue is enabled
            auto cfg_it = venues_.find(venue_id);
            if (cfg_it == venues_.end() || !cfg_it->second.is_enabled) continue;

            if (!state.has_quotes()) continue;

            // Update best bid
            if (!nbbo.bid_price.is_valid() || state.bid_price > nbbo.bid_price) {
                nbbo.bid_price = state.bid_price;
                nbbo.bid_size = state.bid_size;
                nbbo.bid_venue = venue_id;
            } else if (state.bid_price == nbbo.bid_price) {
                nbbo.bid_size += state.bid_size; // Aggregate at same price
            }

            // Update best ask
            if (!nbbo.ask_price.is_valid() || state.ask_price < nbbo.ask_price) {
                nbbo.ask_price = state.ask_price;
                nbbo.ask_size = state.ask_size;
                nbbo.ask_venue = venue_id;
            } else if (state.ask_price == nbbo.ask_price) {
                nbbo.ask_size += state.ask_size; // Aggregate at same price
            }
        }

        if (nbbo.is_valid()) {
            nbbo_cache_[instrument] = nbbo;
        } else {
            nbbo_cache_.erase(instrument);
        }
    }

private:
    mutable std::shared_mutex mutex_;

    // Venue configurations
    std::unordered_map<RoutingVenueId, VenueConfig> venues_;

    // Real-time venue state per instrument
    // instrument -> (venue -> state)
    std::unordered_map<InstrumentId, std::unordered_map<RoutingVenueId, VenueState>> venue_states_;

    // Cached NBBO per instrument
    std::unordered_map<InstrumentId, NBBO> nbbo_cache_;
};

} // namespace trading::routing

#endif // TRADING_ROUTING_VENUE_MANAGER_HPP
