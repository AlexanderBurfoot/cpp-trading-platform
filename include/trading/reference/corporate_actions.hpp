#pragma once
/**
 * @file corporate_actions.hpp
 * @brief Corporate actions processing (dividends, splits, mergers)
 * 
 * Handles corporate actions that affect:
 * - Price adjustments (splits, reverse splits)
 * - Cash flows (dividends, distributions)
 * - Symbol changes (mergers, acquisitions, spinoffs)
 * - Position adjustments
 */

#ifndef TRADING_REFERENCE_CORPORATE_ACTIONS_HPP
#define TRADING_REFERENCE_CORPORATE_ACTIONS_HPP

#include "instrument.hpp"
#include "calendar.hpp"
#include <string>
#include <vector>
#include <optional>
#include <functional>
#include <cmath>
#include <map>

namespace trading::reference {

//=============================================================================
// Corporate Action Types
//=============================================================================

enum class CorporateActionType : uint8_t {
    UNKNOWN = 0,
    CASH_DIVIDEND = 10,
    STOCK_DIVIDEND = 11,
    SPECIAL_DIVIDEND = 12,
    RETURN_OF_CAPITAL = 13,
    STOCK_SPLIT = 20,
    REVERSE_SPLIT = 21,
    MERGER = 30,
    ACQUISITION = 31,
    SPINOFF = 32,
    RIGHTS_ISSUE = 33,
    SYMBOL_CHANGE = 40,
    NAME_CHANGE = 41,
    DELISTING = 50,
    BANKRUPTCY = 51,
};

enum class CorporateActionStatus : uint8_t {
    ANNOUNCED = 0,
    PENDING = 1,
    EFFECTIVE = 2,
    COMPLETED = 3,
    CANCELLED = 4,
};

//=============================================================================
// Corporate Action Definition
//=============================================================================

struct CorporateAction {
    uint64_t action_id = 0;
    InstrumentId instrument_id = INVALID_INSTRUMENT_ID;
    std::string symbol;
    CorporateActionType type = CorporateActionType::UNKNOWN;
    CorporateActionStatus status = CorporateActionStatus::ANNOUNCED;

    // Dates
    Date announcement_date;
    Date record_date;
    Date ex_date;
    Date payment_date;
    Date effective_date;

    // Dividend details
    double cash_amount = 0.0;
    Currency cash_currency = Currency::USD;
    double stock_amount = 0.0;
    double tax_rate = 0.0;
    bool is_qualified = false;

    // Split details
    double split_from = 1.0;
    double split_to = 1.0;

    // Merger/Acquisition details
    InstrumentId acquiring_id = INVALID_INSTRUMENT_ID;
    std::string acquiring_symbol;
    double cash_consideration = 0.0;
    double stock_ratio = 0.0;

    // Spinoff details
    InstrumentId spinoff_id = INVALID_INSTRUMENT_ID;
    std::string spinoff_symbol;
    double spinoff_ratio = 0.0;

    // Symbol change
    std::string new_symbol;
    std::string new_name;

    std::string description;
    std::string source;

    double split_factor() const {
        if (type == CorporateActionType::STOCK_SPLIT ||
            type == CorporateActionType::REVERSE_SPLIT) {
            return split_to / split_from;
        }
        return 1.0;
    }

    double price_adjustment_factor() const {
        if (type == CorporateActionType::STOCK_SPLIT ||
            type == CorporateActionType::REVERSE_SPLIT) {
            return split_from / split_to;
        }
        if (type == CorporateActionType::STOCK_DIVIDEND) {
            return 1.0 / (1.0 + stock_amount);
        }
        return 1.0;
    }

    double volume_adjustment_factor() const { return split_factor(); }

    bool affects_price() const {
        return type == CorporateActionType::STOCK_SPLIT ||
               type == CorporateActionType::REVERSE_SPLIT ||
               type == CorporateActionType::STOCK_DIVIDEND;
    }

    bool is_cash_event() const {
        return type == CorporateActionType::CASH_DIVIDEND ||
               type == CorporateActionType::SPECIAL_DIVIDEND ||
               type == CorporateActionType::RETURN_OF_CAPITAL;
    }
};

//=============================================================================
// Price Adjustment Calculator
//=============================================================================

class PriceAdjuster {
public:
    static double adjust_price(double price, const std::vector<CorporateAction>& actions,
                               const Date& price_date, const Date& reference_date) {
        double adjusted = price;
        for (const auto& action : actions) {
            if (action.ex_date > price_date && action.ex_date <= reference_date) {
                adjusted *= action.price_adjustment_factor();
            }
        }
        return adjusted;
    }

    static double adjust_volume(double volume, const std::vector<CorporateAction>& actions,
                                const Date& volume_date, const Date& reference_date) {
        double adjusted = volume;
        for (const auto& action : actions) {
            if (action.ex_date > volume_date && action.ex_date <= reference_date) {
                adjusted *= action.volume_adjustment_factor();
            }
        }
        return adjusted;
    }

    static double cumulative_factor(const std::vector<CorporateAction>& actions,
                                    const Date& from_date, const Date& to_date) {
        double factor = 1.0;
        for (const auto& action : actions) {
            if (action.ex_date > from_date && action.ex_date <= to_date) {
                factor *= action.price_adjustment_factor();
            }
        }
        return factor;
    }
};

//=============================================================================
// Position Adjustment
//=============================================================================

struct PositionAdjustment {
    InstrumentId instrument_id = INVALID_INSTRUMENT_ID;
    double original_quantity = 0.0;
    double adjusted_quantity = 0.0;
    double original_cost_basis = 0.0;
    double adjusted_cost_basis = 0.0;
    double cash_received = 0.0;
    std::vector<std::pair<InstrumentId, double>> new_positions; // From spinoffs
    std::string description;

    double quantity_change() const { return adjusted_quantity - original_quantity; }
    double cost_basis_change() const { return adjusted_cost_basis - original_cost_basis; }
};

class PositionAdjustmentCalculator {
public:
    static PositionAdjustment calculate(const CorporateAction& action, double quantity,
                                        double cost_basis) {
        PositionAdjustment adj;
        adj.instrument_id = action.instrument_id;
        adj.original_quantity = quantity;
        adj.original_cost_basis = cost_basis;
        adj.adjusted_quantity = quantity;
        adj.adjusted_cost_basis = cost_basis;

        switch (action.type) {
        case CorporateActionType::STOCK_SPLIT:
        case CorporateActionType::REVERSE_SPLIT: {
            double factor = action.split_factor();
            adj.adjusted_quantity = quantity * factor;
            // Cost basis per share adjusts inversely
            adj.adjusted_cost_basis = cost_basis; // Total basis unchanged
            adj.description = "Split " + std::to_string(int(action.split_from)) + ":" +
                              std::to_string(int(action.split_to));
            break;
        }

        case CorporateActionType::CASH_DIVIDEND:
        case CorporateActionType::SPECIAL_DIVIDEND: {
            double gross = quantity * action.cash_amount;
            double tax = gross * action.tax_rate;
            adj.cash_received = gross - tax;
            adj.description = "Dividend $" + std::to_string(action.cash_amount) + "/share";
            break;
        }

        case CorporateActionType::STOCK_DIVIDEND: {
            adj.adjusted_quantity = quantity * (1.0 + action.stock_amount);
            adj.description = "Stock dividend " + std::to_string(action.stock_amount * 100) + "%";
            break;
        }

        case CorporateActionType::SPINOFF: {
            double spinoff_shares = quantity * action.spinoff_ratio;
            adj.new_positions.push_back({action.spinoff_id, spinoff_shares});
            // Cost basis allocation would depend on FMV ratio
            adj.description = "Spinoff " + action.spinoff_symbol;
            break;
        }

        case CorporateActionType::MERGER:
        case CorporateActionType::ACQUISITION: {
            if (action.stock_ratio > 0) {
                adj.adjusted_quantity = 0; // Original shares gone
                adj.new_positions.push_back({action.acquiring_id, quantity * action.stock_ratio});
            }
            if (action.cash_consideration > 0) {
                adj.cash_received = quantity * action.cash_consideration;
            }
            adj.description = "Merger into " + action.acquiring_symbol;
            break;
        }

        default:
            break;
        }

        return adj;
    }
};

//=============================================================================
// Dividend Schedule
//=============================================================================

struct DividendInfo {
    InstrumentId instrument_id = INVALID_INSTRUMENT_ID;
    std::string symbol;
    double annual_dividend = 0.0;
    double dividend_yield = 0.0;
    int payment_frequency = 4; // Quarterly
    Date last_ex_date;
    Date next_ex_date;
    double last_amount = 0.0;
    int consecutive_years = 0; // Years of consecutive payments
    bool is_dividend_aristocrat = false;

    double quarterly_dividend() const {
        return payment_frequency > 0 ? annual_dividend / payment_frequency : 0.0;
    }
};

class DividendTracker {
public:
    void update(InstrumentId id, const DividendInfo& info) { dividends_[id] = info; }

    std::optional<DividendInfo> get(InstrumentId id) const {
        auto it = dividends_.find(id);
        if (it != dividends_.end()) return it->second;
        return std::nullopt;
    }

    std::vector<DividendInfo> get_upcoming_ex_dates(const Date& from, const Date& to) const {
        std::vector<DividendInfo> result;
        for (const auto& [_, info] : dividends_) {
            if (info.next_ex_date >= from && info.next_ex_date <= to) {
                result.push_back(info);
            }
        }
        return result;
    }

    std::vector<DividendInfo> get_high_yield(double min_yield) const {
        std::vector<DividendInfo> result;
        for (const auto& [_, info] : dividends_) {
            if (info.dividend_yield >= min_yield) {
                result.push_back(info);
            }
        }
        return result;
    }

private:
    std::unordered_map<InstrumentId, DividendInfo> dividends_;
};

//=============================================================================
// Corporate Actions Repository
//=============================================================================

class CorporateActionsRepository {
public:
    using ActionCallback = std::function<void(const CorporateAction&)>;

    void add(const CorporateAction& action) {
        actions_[action.action_id] = action;
        by_instrument_[action.instrument_id].push_back(action.action_id);
        by_date_[action.ex_date].push_back(action.action_id);

        for (const auto& cb : callbacks_) {
            cb(action);
        }
    }

    std::optional<CorporateAction> get(uint64_t action_id) const {
        auto it = actions_.find(action_id);
        if (it != actions_.end()) return it->second;
        return std::nullopt;
    }

    std::vector<CorporateAction> get_for_instrument(InstrumentId id) const {
        std::vector<CorporateAction> result;
        auto it = by_instrument_.find(id);
        if (it != by_instrument_.end()) {
            for (uint64_t aid : it->second) {
                auto action_it = actions_.find(aid);
                if (action_it != actions_.end()) {
                    result.push_back(action_it->second);
                }
            }
        }
        return result;
    }

    std::vector<CorporateAction> get_for_date(const Date& date) const {
        std::vector<CorporateAction> result;
        auto it = by_date_.find(date);
        if (it != by_date_.end()) {
            for (uint64_t aid : it->second) {
                auto action_it = actions_.find(aid);
                if (action_it != actions_.end()) {
                    result.push_back(action_it->second);
                }
            }
        }
        return result;
    }

    std::vector<CorporateAction> get_in_range(const Date& from, const Date& to) const {
        std::vector<CorporateAction> result;
        for (const auto& [_, action] : actions_) {
            if (action.ex_date >= from && action.ex_date <= to) {
                result.push_back(action);
            }
        }
        std::sort(result.begin(), result.end(),
                  [](const CorporateAction& a, const CorporateAction& b) {
                      return a.ex_date < b.ex_date;
                  });
        return result;
    }

    std::vector<CorporateAction> get_by_type(CorporateActionType type) const {
        std::vector<CorporateAction> result;
        for (const auto& [_, action] : actions_) {
            if (action.type == type) {
                result.push_back(action);
            }
        }
        return result;
    }

    std::vector<CorporateAction> get_pending() const {
        std::vector<CorporateAction> result;
        for (const auto& [_, action] : actions_) {
            if (action.status == CorporateActionStatus::PENDING ||
                action.status == CorporateActionStatus::ANNOUNCED) {
                result.push_back(action);
            }
        }
        return result;
    }

    void subscribe(ActionCallback callback) { callbacks_.push_back(std::move(callback)); }

    size_t size() const { return actions_.size(); }

    void clear() {
        actions_.clear();
        by_instrument_.clear();
        by_date_.clear();
    }

private:
    std::unordered_map<uint64_t, CorporateAction> actions_;
    std::unordered_map<InstrumentId, std::vector<uint64_t>> by_instrument_;
    std::map<Date, std::vector<uint64_t>> by_date_;
    std::vector<ActionCallback> callbacks_;
};

//=============================================================================
// Corporate Action Builder
//=============================================================================

class CorporateActionBuilder {
public:
    CorporateActionBuilder& id(uint64_t id) {
        action_.action_id = id;
        return *this;
    }
    CorporateActionBuilder& instrument(InstrumentId id) {
        action_.instrument_id = id;
        return *this;
    }
    CorporateActionBuilder& symbol(const std::string& s) {
        action_.symbol = s;
        return *this;
    }
    CorporateActionBuilder& type(CorporateActionType t) {
        action_.type = t;
        return *this;
    }
    CorporateActionBuilder& status(CorporateActionStatus s) {
        action_.status = s;
        return *this;
    }

    CorporateActionBuilder& ex_date(const Date& d) {
        action_.ex_date = d;
        return *this;
    }
    CorporateActionBuilder& record_date(const Date& d) {
        action_.record_date = d;
        return *this;
    }
    CorporateActionBuilder& payment_date(const Date& d) {
        action_.payment_date = d;
        return *this;
    }

    CorporateActionBuilder& cash_dividend(double amount, Currency ccy = Currency::USD) {
        action_.type = CorporateActionType::CASH_DIVIDEND;
        action_.cash_amount = amount;
        action_.cash_currency = ccy;
        return *this;
    }

    CorporateActionBuilder& stock_split(double from, double to) {
        action_.type = CorporateActionType::STOCK_SPLIT;
        action_.split_from = from;
        action_.split_to = to;
        return *this;
    }

    CorporateActionBuilder& reverse_split(double from, double to) {
        action_.type = CorporateActionType::REVERSE_SPLIT;
        action_.split_from = from;
        action_.split_to = to;
        return *this;
    }

    CorporateActionBuilder& merger(InstrumentId acquiring, double cash, double stock_ratio) {
        action_.type = CorporateActionType::MERGER;
        action_.acquiring_id = acquiring;
        action_.cash_consideration = cash;
        action_.stock_ratio = stock_ratio;
        return *this;
    }

    CorporateActionBuilder& spinoff(InstrumentId spinoff_id, double ratio) {
        action_.type = CorporateActionType::SPINOFF;
        action_.spinoff_id = spinoff_id;
        action_.spinoff_ratio = ratio;
        return *this;
    }

    CorporateActionBuilder& description(const std::string& d) {
        action_.description = d;
        return *this;
    }

    CorporateAction build() { return action_; }

private:
    CorporateAction action_;
};

} // namespace trading::reference

#endif // TRADING_REFERENCE_CORPORATE_ACTIONS_HPP
