#pragma once
/**
 * @file universe.hpp
 * @brief Tradeable universe management and filtering
 * 
 * Manages collections of instruments that can be traded:
 * - Universe definitions (S&P 500, Russell 2000, custom)
 * - Membership rules and filtering
 * - Universe composition changes
 * - Subscription management
 */

#ifndef TRADING_REFERENCE_UNIVERSE_HPP
#define TRADING_REFERENCE_UNIVERSE_HPP

#include "instrument.hpp"
#include "calendar.hpp"
#include <string>
#include <vector>
#include <set>
#include <unordered_set>
#include <unordered_map>
#include <functional>
#include <optional>
#include <memory>

namespace trading::reference {

//=============================================================================
// Universe Types
//=============================================================================

/// Type of universe
enum class UniverseType : uint8_t {
    CUSTOM = 0,    // User-defined
    INDEX = 1,     // Index constituents (S&P 500, etc.)
    SECTOR = 2,    // Sector-based
    EXCHANGE = 3,  // Exchange-based
    ETF = 4,       // ETF holdings
    STRATEGY = 5,  // Strategy-specific
    WATCHLIST = 6, // User watchlist
};

//=============================================================================
// Universe Filter
//=============================================================================

/// Filter criteria for universe membership
struct UniverseFilter {
    // Asset class filters
    std::set<AssetClass> asset_classes;
    std::set<InstrumentType> instrument_types;

    // Exchange filters
    std::set<std::string> exchanges; // MIC codes
    std::set<std::string> countries;

    // Classification filters
    std::set<std::string> sectors;
    std::set<std::string> industries;

    // Liquidity filters
    double min_market_cap = 0.0;
    double max_market_cap = 1e18;
    double min_avg_volume = 0.0;
    double min_price = 0.0;
    double max_price = 1e12;

    // Status filters
    bool tradeable_only = true;
    bool shortable_only = false;
    bool marginable_only = false;

    // Currency filter
    std::set<Currency> currencies;

    /// Check if instrument passes filter
    bool passes(const Instrument& inst) const {
        // Asset class
        if (!asset_classes.empty() && asset_classes.find(inst.asset_class) == asset_classes.end()) {
            return false;
        }

        // Instrument type
        if (!instrument_types.empty() &&
            instrument_types.find(inst.type) == instrument_types.end()) {
            return false;
        }

        // Exchange
        if (!exchanges.empty() && exchanges.find(inst.primary_exchange.mic) == exchanges.end()) {
            return false;
        }

        // Country
        if (!countries.empty() && countries.find(inst.country) == countries.end()) {
            return false;
        }

        // Sector
        if (!sectors.empty() && sectors.find(inst.sector) == sectors.end()) {
            return false;
        }

        // Industry
        if (!industries.empty() && industries.find(inst.industry) == industries.end()) {
            return false;
        }

        // Currency
        if (!currencies.empty() && currencies.find(inst.currency) == currencies.end()) {
            return false;
        }

        // Status
        if (tradeable_only && !inst.is_tradeable) return false;
        if (shortable_only && !inst.is_shortable) return false;
        if (marginable_only && !inst.is_marginable) return false;

        return true;
    }
};

//=============================================================================
// Universe Membership Change
//=============================================================================

/// Type of membership change
enum class MembershipChangeType : uint8_t {
    ADDED = 0,
    REMOVED = 1,
    WEIGHT_CHANGED = 2,
};

/// Record of membership change
struct MembershipChange {
    InstrumentId instrument_id = INVALID_INSTRUMENT_ID;
    std::string symbol;
    MembershipChangeType change_type = MembershipChangeType::ADDED;
    Date effective_date;
    double old_weight = 0.0;
    double new_weight = 0.0;
    std::string reason;
};

//=============================================================================
// Universe Member
//=============================================================================

/// Member of a universe with optional weight
struct UniverseMember {
    InstrumentId instrument_id = INVALID_INSTRUMENT_ID;
    std::string symbol;
    double weight = 0.0; // For index universes (0-1)
    double shares = 0.0; // Number of shares (for ETF holdings)
    Date added_date;
    bool is_active = true;

    bool operator==(const UniverseMember& other) const {
        return instrument_id == other.instrument_id;
    }
};

//=============================================================================
// Universe Definition
//=============================================================================

/// Complete universe definition
class Universe {
public:
    using ChangeCallback = std::function<void(const MembershipChange&)>;

    Universe() = default;
    explicit Universe(const std::string& name, UniverseType type = UniverseType::CUSTOM)
        : name_(name), type_(type) {}

    // Basic properties
    const std::string& name() const { return name_; }
    void set_name(const std::string& name) { name_ = name; }

    UniverseType type() const { return type_; }
    void set_type(UniverseType type) { type_ = type; }

    const std::string& description() const { return description_; }
    void set_description(const std::string& desc) { description_ = desc; }

    // Membership management
    void add_member(const UniverseMember& member) {
        members_[member.instrument_id] = member;
        member_ids_.insert(member.instrument_id);

        MembershipChange change;
        change.instrument_id = member.instrument_id;
        change.symbol = member.symbol;
        change.change_type = MembershipChangeType::ADDED;
        change.new_weight = member.weight;
        notify_change(change);
    }

    void remove_member(InstrumentId id) {
        auto it = members_.find(id);
        if (it != members_.end()) {
            MembershipChange change;
            change.instrument_id = id;
            change.symbol = it->second.symbol;
            change.change_type = MembershipChangeType::REMOVED;
            change.old_weight = it->second.weight;

            members_.erase(it);
            member_ids_.erase(id);

            notify_change(change);
        }
    }

    void update_weight(InstrumentId id, double new_weight) {
        auto it = members_.find(id);
        if (it != members_.end()) {
            MembershipChange change;
            change.instrument_id = id;
            change.symbol = it->second.symbol;
            change.change_type = MembershipChangeType::WEIGHT_CHANGED;
            change.old_weight = it->second.weight;
            change.new_weight = new_weight;

            it->second.weight = new_weight;

            notify_change(change);
        }
    }

    // Query membership
    bool contains(InstrumentId id) const { return member_ids_.find(id) != member_ids_.end(); }

    std::optional<UniverseMember> get_member(InstrumentId id) const {
        auto it = members_.find(id);
        if (it != members_.end()) return it->second;
        return std::nullopt;
    }

    double get_weight(InstrumentId id) const {
        auto it = members_.find(id);
        return it != members_.end() ? it->second.weight : 0.0;
    }

    // Get all members
    std::vector<UniverseMember> members() const {
        std::vector<UniverseMember> result;
        result.reserve(members_.size());
        for (const auto& [_, member] : members_) {
            result.push_back(member);
        }
        return result;
    }

    std::vector<InstrumentId> instrument_ids() const {
        return std::vector<InstrumentId>(member_ids_.begin(), member_ids_.end());
    }

    // Size
    size_t size() const { return members_.size(); }
    bool empty() const { return members_.empty(); }

    // Weights
    double total_weight() const {
        double total = 0.0;
        for (const auto& [_, member] : members_) {
            total += member.weight;
        }
        return total;
    }

    void normalize_weights() {
        double total = total_weight();
        if (total > 0) {
            for (auto& [_, member] : members_) {
                member.weight /= total;
            }
        }
    }

    // Filter
    void set_filter(const UniverseFilter& filter) { filter_ = filter; }
    const UniverseFilter& filter() const { return filter_; }

    // Change history
    void add_history(const MembershipChange& change) { history_.push_back(change); }

    const std::vector<MembershipChange>& history() const { return history_; }

    std::vector<MembershipChange> changes_since(const Date& since) const {
        std::vector<MembershipChange> result;
        for (const auto& change : history_) {
            if (change.effective_date >= since) {
                result.push_back(change);
            }
        }
        return result;
    }

    // Subscriptions
    void subscribe(ChangeCallback callback) { callbacks_.push_back(std::move(callback)); }

    // Clear
    void clear() {
        members_.clear();
        member_ids_.clear();
    }

private:
    void notify_change(const MembershipChange& change) {
        history_.push_back(change);
        for (const auto& cb : callbacks_) {
            cb(change);
        }
    }

    std::string name_;
    UniverseType type_ = UniverseType::CUSTOM;
    std::string description_;

    std::unordered_map<InstrumentId, UniverseMember> members_;
    std::unordered_set<InstrumentId> member_ids_;

    UniverseFilter filter_;
    std::vector<MembershipChange> history_;
    std::vector<ChangeCallback> callbacks_;
};

//=============================================================================
// Universe Repository
//=============================================================================

class UniverseRepository {
public:
    void add(const std::string& name, std::shared_ptr<Universe> universe) {
        universes_[name] = std::move(universe);
    }

    std::shared_ptr<Universe> get(const std::string& name) const {
        auto it = universes_.find(name);
        return it != universes_.end() ? it->second : nullptr;
    }

    bool exists(const std::string& name) const { return universes_.find(name) != universes_.end(); }

    void remove(const std::string& name) { universes_.erase(name); }

    std::vector<std::string> list() const {
        std::vector<std::string> result;
        for (const auto& [name, _] : universes_) {
            result.push_back(name);
        }
        return result;
    }

    size_t size() const { return universes_.size(); }

private:
    std::unordered_map<std::string, std::shared_ptr<Universe>> universes_;
};

//=============================================================================
// Standard Universe Templates
//=============================================================================

namespace universes {

/// Create empty equity universe with standard filter
inline std::shared_ptr<Universe> us_equity(const std::string& name) {
    auto universe = std::make_shared<Universe>(name, UniverseType::CUSTOM);

    UniverseFilter filter;
    filter.asset_classes = {AssetClass::EQUITY};
    filter.instrument_types = {InstrumentType::COMMON_STOCK, InstrumentType::ADR};
    filter.exchanges = {"XNYS", "XNAS"};
    filter.countries = {"US"};
    filter.currencies = {Currency::USD};
    filter.tradeable_only = true;

    universe->set_filter(filter);
    return universe;
}

/// Create sector universe
inline std::shared_ptr<Universe> sector(const std::string& name, const std::string& sector_name) {
    auto universe = std::make_shared<Universe>(name, UniverseType::SECTOR);

    UniverseFilter filter;
    filter.asset_classes = {AssetClass::EQUITY};
    filter.sectors = {sector_name};
    filter.tradeable_only = true;

    universe->set_filter(filter);
    return universe;
}

/// Create ETF universe
inline std::shared_ptr<Universe> etf(const std::string& name) {
    auto universe = std::make_shared<Universe>(name, UniverseType::CUSTOM);

    UniverseFilter filter;
    filter.instrument_types = {InstrumentType::ETF};
    filter.tradeable_only = true;

    universe->set_filter(filter);
    return universe;
}

/// Create futures universe
inline std::shared_ptr<Universe> futures(const std::string& name) {
    auto universe = std::make_shared<Universe>(name, UniverseType::CUSTOM);

    UniverseFilter filter;
    filter.asset_classes = {AssetClass::DERIVATIVE};
    filter.instrument_types = {InstrumentType::FUTURE};

    universe->set_filter(filter);
    return universe;
}

} // namespace universes

//=============================================================================
// Universe Builder
//=============================================================================

class UniverseBuilder {
public:
    UniverseBuilder& name(const std::string& n) {
        universe_ = std::make_shared<Universe>(n);
        return *this;
    }

    UniverseBuilder& type(UniverseType t) {
        if (universe_) universe_->set_type(t);
        return *this;
    }

    UniverseBuilder& description(const std::string& d) {
        if (universe_) universe_->set_description(d);
        return *this;
    }

    UniverseBuilder& add(InstrumentId id, const std::string& symbol, double weight = 0.0) {
        if (universe_) {
            UniverseMember member;
            member.instrument_id = id;
            member.symbol = symbol;
            member.weight = weight;
            member.added_date = Date::today();
            universe_->add_member(member);
        }
        return *this;
    }

    UniverseBuilder& filter(const UniverseFilter& f) {
        if (universe_) universe_->set_filter(f);
        return *this;
    }

    std::shared_ptr<Universe> build() { return universe_; }

private:
    std::shared_ptr<Universe> universe_;
};

} // namespace trading::reference

#endif // TRADING_REFERENCE_UNIVERSE_HPP
