#pragma once
/**
 * @file calendar.hpp
 * @brief Trading calendars, sessions, and holidays
 * 
 * Manages trading schedules for different exchanges:
 * - Regular trading hours
 * - Pre-market and after-hours sessions
 * - Holiday schedules
 * - Early close days
 * - Trading halts
 */

#ifndef TRADING_REFERENCE_CALENDAR_HPP
#define TRADING_REFERENCE_CALENDAR_HPP

#include <string>
#include <vector>
#include <set>
#include <map>
#include <unordered_map>
#include <chrono>
#include <optional>
#include <ctime>
#include <algorithm>

namespace trading::reference {

//=============================================================================
// Date/Time Utilities
//=============================================================================

/// Simple date representation (no time component)
struct Date {
    int year = 0;
    int month = 0; // 1-12
    int day = 0;   // 1-31

    bool operator==(const Date& other) const {
        return year == other.year && month == other.month && day == other.day;
    }

    bool operator<(const Date& other) const {
        if (year != other.year) return year < other.year;
        if (month != other.month) return month < other.month;
        return day < other.day;
    }

    bool operator<=(const Date& other) const { return *this < other || *this == other; }
    bool operator>(const Date& other) const { return other < *this; }
    bool operator>=(const Date& other) const { return other <= *this; }

    bool is_valid() const { return year > 0 && month >= 1 && month <= 12 && day >= 1 && day <= 31; }

    /// Day of week (0=Sunday, 1=Monday, ..., 6=Saturday)
    int day_of_week() const {
        // Zeller's formula (simplified for Gregorian)
        int y = year, m = month;
        if (m < 3) {
            m += 12;
            y--;
        }
        int q = day;
        int k = y % 100;
        int j = y / 100;
        int h = (q + (13 * (m + 1)) / 5 + k + k / 4 + j / 4 - 2 * j) % 7;
        return ((h + 6) % 7); // Convert to 0=Sunday
    }

    bool is_weekend() const {
        int dow = day_of_week();
        return dow == 0 || dow == 6;
    }

    /// Convert to string (YYYY-MM-DD)
    std::string to_string() const {
        char buf[16];
        snprintf(buf, sizeof(buf), "%04d-%02d-%02d", year, month, day);
        return buf;
    }

    /// Parse from string (YYYY-MM-DD)
    static Date parse(const std::string& s) {
        Date d;
        if (s.length() >= 10) {
            try {
                d.year = std::stoi(s.substr(0, 4));
                d.month = std::stoi(s.substr(5, 2));
                d.day = std::stoi(s.substr(8, 2));
            } catch (...) {
            }
        }
        return d;
    }

    /// Create from system time
    static Date from_time_point(std::chrono::system_clock::time_point tp) {
        auto time_t_val = std::chrono::system_clock::to_time_t(tp);
        std::tm tm = *std::gmtime(&time_t_val);
        return {tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday};
    }

    /// Today's date (UTC)
    static Date today() { return from_time_point(std::chrono::system_clock::now()); }

    /// Add days
    Date add_days(int days) const {
        // Simplified - doesn't handle all edge cases perfectly
        std::tm tm = {};
        tm.tm_year = year - 1900;
        tm.tm_mon = month - 1;
        tm.tm_mday = day + days;
        std::mktime(&tm);
        return {tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday};
    }
};

/// Time of day (no date component)
struct TimeOfDay {
    int hour = 0;   // 0-23
    int minute = 0; // 0-59
    int second = 0; // 0-59

    bool operator==(const TimeOfDay& other) const {
        return hour == other.hour && minute == other.minute && second == other.second;
    }

    bool operator<(const TimeOfDay& other) const {
        if (hour != other.hour) return hour < other.hour;
        if (minute != other.minute) return minute < other.minute;
        return second < other.second;
    }

    bool operator<=(const TimeOfDay& other) const { return *this < other || *this == other; }
    bool operator>(const TimeOfDay& other) const { return other < *this; }
    bool operator>=(const TimeOfDay& other) const { return other <= *this; }

    /// Total seconds since midnight
    int total_seconds() const { return hour * 3600 + minute * 60 + second; }

    std::string to_string() const {
        char buf[12];
        snprintf(buf, sizeof(buf), "%02d:%02d:%02d", hour, minute, second);
        return buf;
    }

    static TimeOfDay parse(const std::string& s) {
        TimeOfDay t;
        if (s.length() >= 5) {
            try {
                t.hour = std::stoi(s.substr(0, 2));
                t.minute = std::stoi(s.substr(3, 2));
                if (s.length() >= 8) {
                    t.second = std::stoi(s.substr(6, 2));
                }
            } catch (...) {
            }
        }
        return t;
    }
};

//=============================================================================
// Trading Session
//=============================================================================

/// Session type
enum class SessionType : uint8_t {
    CLOSED = 0,
    PRE_MARKET = 1,
    REGULAR = 2,
    POST_MARKET = 3,
    AUCTION_OPEN = 4,
    AUCTION_CLOSE = 5,
    EXTENDED = 6,
};

/// Trading session definition
struct TradingSession {
    SessionType type = SessionType::CLOSED;
    std::string name;
    TimeOfDay start;
    TimeOfDay end;
    bool allows_trading = true;
    bool allows_quotes = true;
    bool allows_orders = true;

    bool contains(const TimeOfDay& time) const {
        if (start <= end) {
            return time >= start && time < end;
        } else {
            // Overnight session (e.g., 18:00 - 05:00)
            return time >= start || time < end;
        }
    }

    int duration_minutes() const {
        int start_mins = start.hour * 60 + start.minute;
        int end_mins = end.hour * 60 + end.minute;
        if (end_mins > start_mins) {
            return end_mins - start_mins;
        } else {
            return (24 * 60 - start_mins) + end_mins;
        }
    }
};

//=============================================================================
// Holiday Definition
//=============================================================================

/// Holiday type
enum class HolidayType : uint8_t {
    FULL_CLOSE = 0,  // Market fully closed
    EARLY_CLOSE = 1, // Early close (e.g., 1pm)
    LATE_OPEN = 2,   // Late open
    PARTIAL = 3,     // Partial trading
};

/// Holiday definition
struct Holiday {
    Date date;
    std::string name;
    HolidayType type = HolidayType::FULL_CLOSE;
    TimeOfDay early_close_time{}; // If early close (defaulted when not applicable)
    TimeOfDay late_open_time{};   // If late open (defaulted when not applicable)

    bool is_full_close() const { return type == HolidayType::FULL_CLOSE; }
};

//=============================================================================
// Trading Calendar
//=============================================================================

/// Complete trading calendar for an exchange
class TradingCalendar {
public:
    explicit TradingCalendar(const std::string& exchange_mic = "") : exchange_mic_(exchange_mic) {}

    /// Set exchange
    void set_exchange(const std::string& mic) { exchange_mic_ = mic; }
    const std::string& exchange() const { return exchange_mic_; }

    /// Add trading session
    void add_session(const TradingSession& session) {
        sessions_.push_back(session);
        // Sort by start time
        std::sort(
            sessions_.begin(), sessions_.end(),
            [](const TradingSession& a, const TradingSession& b) { return a.start < b.start; });
    }

    /// Add holiday
    void add_holiday(const Holiday& holiday) { holidays_[holiday.date] = holiday; }

    /// Check if date is a trading day
    bool is_trading_day(const Date& date) const {
        // Check weekend
        if (date.is_weekend()) return false;

        // Check holidays
        auto it = holidays_.find(date);
        if (it != holidays_.end() && it->second.is_full_close()) {
            return false;
        }

        return true;
    }

    /// Check if date is a holiday
    bool is_holiday(const Date& date) const { return holidays_.find(date) != holidays_.end(); }

    /// Get holiday info
    std::optional<Holiday> get_holiday(const Date& date) const {
        auto it = holidays_.find(date);
        if (it != holidays_.end()) return it->second;
        return std::nullopt;
    }

    /// Get current session for time
    std::optional<TradingSession> get_session(const TimeOfDay& time) const {
        for (const auto& session : sessions_) {
            if (session.contains(time)) {
                return session;
            }
        }
        return std::nullopt;
    }

    /// Check if market is open at time
    bool is_open(const Date& date, const TimeOfDay& time) const {
        if (!is_trading_day(date)) return false;

        // Check for early close
        auto holiday = get_holiday(date);
        if (holiday && holiday->type == HolidayType::EARLY_CLOSE) {
            if (time >= holiday->early_close_time) return false;
        }

        auto session = get_session(time);
        return session.has_value() && session->type == SessionType::REGULAR;
    }

    /// Get next trading day
    Date next_trading_day(const Date& from) const {
        Date d = from.add_days(1);
        int max_iterations = 365; // Safety limit
        while (!is_trading_day(d) && max_iterations-- > 0) {
            d = d.add_days(1);
        }
        return d;
    }

    /// Get previous trading day
    Date prev_trading_day(const Date& from) const {
        Date d = from.add_days(-1);
        int max_iterations = 365;
        while (!is_trading_day(d) && max_iterations-- > 0) {
            d = d.add_days(-1);
        }
        return d;
    }

    /// Get N-th trading day from date
    Date add_trading_days(const Date& from, int days) const {
        Date d = from;
        int step = (days > 0) ? 1 : -1;
        int remaining = std::abs(days);

        while (remaining > 0) {
            d = d.add_days(step);
            if (is_trading_day(d)) {
                remaining--;
            }
        }
        return d;
    }

    /// Count trading days between dates
    int trading_days_between(const Date& from, const Date& to) const {
        if (from >= to) return 0;

        int count = 0;
        Date d = from.add_days(1);
        while (d <= to) {
            if (is_trading_day(d)) count++;
            d = d.add_days(1);
        }
        return count;
    }

    /// Get regular session times
    std::optional<TradingSession> regular_session() const {
        for (const auto& s : sessions_) {
            if (s.type == SessionType::REGULAR) return s;
        }
        return std::nullopt;
    }

    /// Get all sessions
    const std::vector<TradingSession>& sessions() const { return sessions_; }

    /// Get all holidays in range
    std::vector<Holiday> holidays_in_range(const Date& from, const Date& to) const {
        std::vector<Holiday> result;
        for (const auto& [date, holiday] : holidays_) {
            if (date >= from && date <= to) {
                result.push_back(holiday);
            }
        }
        std::sort(result.begin(), result.end(),
                  [](const Holiday& a, const Holiday& b) { return a.date < b.date; });
        return result;
    }

private:
    std::string exchange_mic_;
    std::vector<TradingSession> sessions_;
    std::map<Date, Holiday> holidays_;
};

//=============================================================================
// Standard Calendar Templates
//=============================================================================

namespace calendars {

/// NYSE trading calendar
inline TradingCalendar nyse() {
    TradingCalendar cal("XNYS");

    // Sessions
    TradingSession pre_market;
    pre_market.type = SessionType::PRE_MARKET;
    pre_market.name = "Pre-Market";
    pre_market.start = {4, 0, 0};
    pre_market.end = {9, 30, 0};
    cal.add_session(pre_market);

    TradingSession regular;
    regular.type = SessionType::REGULAR;
    regular.name = "Regular";
    regular.start = {9, 30, 0};
    regular.end = {16, 0, 0};
    cal.add_session(regular);

    TradingSession post_market;
    post_market.type = SessionType::POST_MARKET;
    post_market.name = "After Hours";
    post_market.start = {16, 0, 0};
    post_market.end = {20, 0, 0};
    cal.add_session(post_market);

    // 2024 US Market Holidays
    cal.add_holiday({{2024, 1, 1}, "New Year's Day", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2024, 1, 15}, "MLK Day", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2024, 2, 19}, "Presidents Day", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2024, 3, 29}, "Good Friday", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2024, 5, 27}, "Memorial Day", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2024, 6, 19}, "Juneteenth", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2024, 7, 4}, "Independence Day", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2024, 9, 2}, "Labor Day", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2024, 11, 28}, "Thanksgiving", HolidayType::FULL_CLOSE});
    cal.add_holiday(
        {{2024, 11, 29}, "Day After Thanksgiving", HolidayType::EARLY_CLOSE, {13, 0, 0}});
    cal.add_holiday({{2024, 12, 25}, "Christmas", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2024, 12, 24}, "Christmas Eve", HolidayType::EARLY_CLOSE, {13, 0, 0}});

    // 2025 holidays
    cal.add_holiday({{2025, 1, 1}, "New Year's Day", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2025, 1, 20}, "MLK Day", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2025, 2, 17}, "Presidents Day", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2025, 4, 18}, "Good Friday", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2025, 5, 26}, "Memorial Day", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2025, 6, 19}, "Juneteenth", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2025, 7, 4}, "Independence Day", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2025, 9, 1}, "Labor Day", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2025, 11, 27}, "Thanksgiving", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2025, 12, 25}, "Christmas", HolidayType::FULL_CLOSE});

    return cal;
}

/// CME trading calendar (E-mini futures)
inline TradingCalendar cme_emini() {
    TradingCalendar cal("XCME");

    // Nearly 24-hour trading with maintenance break
    TradingSession session1;
    session1.type = SessionType::REGULAR;
    session1.name = "Globex Session 1";
    session1.start = {18, 0, 0}; // Sunday 6pm
    session1.end = {17, 0, 0};   // Friday 5pm (next day)
    cal.add_session(session1);

    // Note: In reality CME has a daily maintenance break 5pm-6pm ET

    return cal;
}

/// LSE trading calendar
inline TradingCalendar lse() {
    TradingCalendar cal("XLON");

    TradingSession auction_open;
    auction_open.type = SessionType::AUCTION_OPEN;
    auction_open.name = "Opening Auction";
    auction_open.start = {7, 50, 0};
    auction_open.end = {8, 0, 0};
    cal.add_session(auction_open);

    TradingSession regular;
    regular.type = SessionType::REGULAR;
    regular.name = "Regular";
    regular.start = {8, 0, 0};
    regular.end = {16, 30, 0};
    cal.add_session(regular);

    TradingSession auction_close;
    auction_close.type = SessionType::AUCTION_CLOSE;
    auction_close.name = "Closing Auction";
    auction_close.start = {16, 30, 0};
    auction_close.end = {16, 35, 0};
    cal.add_session(auction_close);

    // UK Bank Holidays 2024
    cal.add_holiday({{2024, 1, 1}, "New Year's Day", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2024, 3, 29}, "Good Friday", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2024, 4, 1}, "Easter Monday", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2024, 5, 6}, "Early May Bank Holiday", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2024, 5, 27}, "Spring Bank Holiday", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2024, 8, 26}, "Summer Bank Holiday", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2024, 12, 25}, "Christmas Day", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2024, 12, 26}, "Boxing Day", HolidayType::FULL_CLOSE});

    return cal;
}

/// ASX trading calendar
inline TradingCalendar asx() {
    TradingCalendar cal("XASX");

    TradingSession pre_open;
    pre_open.type = SessionType::PRE_MARKET;
    pre_open.name = "Pre-Open";
    pre_open.start = {7, 0, 0};
    pre_open.end = {10, 0, 0};
    cal.add_session(pre_open);

    TradingSession regular;
    regular.type = SessionType::REGULAR;
    regular.name = "Regular";
    regular.start = {10, 0, 0};
    regular.end = {16, 0, 0};
    cal.add_session(regular);

    // Australian holidays 2024
    cal.add_holiday({{2024, 1, 1}, "New Year's Day", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2024, 1, 26}, "Australia Day", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2024, 3, 29}, "Good Friday", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2024, 4, 1}, "Easter Monday", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2024, 4, 25}, "ANZAC Day", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2024, 6, 10}, "Queen's Birthday", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2024, 12, 25}, "Christmas Day", HolidayType::FULL_CLOSE});
    cal.add_holiday({{2024, 12, 26}, "Boxing Day", HolidayType::FULL_CLOSE});

    return cal;
}

} // namespace calendars

//=============================================================================
// Calendar Repository
//=============================================================================

class CalendarRepository {
public:
    void add(const std::string& mic, TradingCalendar calendar) {
        calendars_[mic] = std::move(calendar);
    }

    TradingCalendar* get(const std::string& mic) {
        auto it = calendars_.find(mic);
        return it != calendars_.end() ? &it->second : nullptr;
    }

    const TradingCalendar* get(const std::string& mic) const {
        auto it = calendars_.find(mic);
        return it != calendars_.end() ? &it->second : nullptr;
    }

    /// Initialize with standard calendars
    void load_standard_calendars() {
        add("XNYS", calendars::nyse());
        add("XNAS", calendars::nyse()); // NASDAQ follows NYSE calendar
        add("XCME", calendars::cme_emini());
        add("XLON", calendars::lse());
        add("XASX", calendars::asx());
    }

    std::vector<std::string> list_exchanges() const {
        std::vector<std::string> result;
        for (const auto& [mic, _] : calendars_) {
            result.push_back(mic);
        }
        return result;
    }

    size_t size() const { return calendars_.size(); }

private:
    std::unordered_map<std::string, TradingCalendar> calendars_;
};

} // namespace trading::reference

#endif // TRADING_REFERENCE_CALENDAR_HPP
