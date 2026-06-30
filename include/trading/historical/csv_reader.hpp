#pragma once

/**
 * @file csv_reader.hpp
 * @brief CSV file parsing for historical data
 */

#ifndef TRADING_HISTORICAL_CSV_READER_HPP
#define TRADING_HISTORICAL_CSV_READER_HPP

#include "bar.hpp"
#include "tick.hpp"
#include "time_series.hpp"
#include <string>
#include <fstream>
#include <sstream>
#include <vector>
#include <stdexcept>
#include <iomanip>
#include <ctime>

namespace trading::historical {

/**
 * @brief CSV column mapping configuration
 */
struct CSVConfig {
    char delimiter = ',';
    bool has_header = true;

    int date_col = 0;
    int time_col = -1;
    int open_col = 1;
    int high_col = 2;
    int low_col = 3;
    int close_col = 4;
    int volume_col = 5;
    int adj_close_col = -1;

    std::string date_format = "%Y-%m-%d";
    std::string time_format = "%H:%M:%S";
    std::string datetime_format = "%Y-%m-%d %H:%M:%S";

    int price_col = 1;
    int size_col = 2;
    int bid_col = -1;
    int ask_col = -1;
    int bid_size_col = -1;
    int ask_size_col = -1;

    static CSVConfig yahoo_finance() {
        CSVConfig c;
        c.date_col = 0;
        c.open_col = 1;
        c.high_col = 2;
        c.low_col = 3;
        c.close_col = 4;
        c.adj_close_col = 5;
        c.volume_col = 6;
        return c;
    }

    static CSVConfig generic_ohlcv() {
        CSVConfig c;
        c.date_col = 0;
        c.open_col = 1;
        c.high_col = 2;
        c.low_col = 3;
        c.close_col = 4;
        c.volume_col = 5;
        return c;
    }
};

/**
 * @brief CSV file reader
 */
class CSVReader {
public:
    explicit CSVReader(const CSVConfig& config = CSVConfig()) : config_(config) {}

    BarSeries read_bars(const std::string& filename, InstrumentId instrument,
                        BarPeriod period = BarPeriod::DAY_1) {
        std::ifstream file(filename);
        if (!file.is_open()) {
            throw std::runtime_error("Cannot open file: " + filename);
        }
        return read_bars(file, instrument, period);
    }

    BarSeries read_bars(std::istream& input, InstrumentId instrument,
                        BarPeriod period = BarPeriod::DAY_1) {
        BarSeries result;
        std::string line;
        int line_num = 0;
        skipped_rows_ = 0;

        while (std::getline(input, line)) {
            line_num++;
            if (line_num == 1 && config_.has_header) continue;
            if (line.empty() || line[0] == '#') continue;

            try {
                auto fields = split_line(line);
                Bar bar = parse_bar(fields, instrument, period);
                if (bar.is_valid()) {
                    result.push_back(bar);
                } else {
                    skipped_rows_++;
                }
            } catch (...) {
                skipped_rows_++;
            }
        }

        result.sort();
        return result;
    }

    BarSeries read_bars_from_string(const std::string& content, InstrumentId instrument,
                                    BarPeriod period = BarPeriod::DAY_1) {
        std::istringstream stream(content);
        return read_bars(stream, instrument, period);
    }

    TradeSeries read_trades(const std::string& filename, InstrumentId instrument) {
        std::ifstream file(filename);
        if (!file.is_open()) {
            throw std::runtime_error("Cannot open file: " + filename);
        }
        return read_trades(file, instrument);
    }

    TradeSeries read_trades(std::istream& input, InstrumentId instrument) {
        TradeSeries result;
        std::string line;
        int line_num = 0;
        skipped_rows_ = 0;

        while (std::getline(input, line)) {
            line_num++;
            if (line_num == 1 && config_.has_header) continue;
            if (line.empty() || line[0] == '#') continue;

            try {
                auto fields = split_line(line);
                Trade trade = parse_trade(fields, instrument);
                if (trade.is_valid()) {
                    result.push_back(trade);
                } else {
                    skipped_rows_++;
                }
            } catch (...) {
                skipped_rows_++;
            }
        }

        result.sort();
        return result;
    }

    QuoteSeries read_quotes(std::istream& input, InstrumentId instrument) {
        QuoteSeries result;
        std::string line;
        int line_num = 0;
        skipped_rows_ = 0;

        while (std::getline(input, line)) {
            line_num++;
            if (line_num == 1 && config_.has_header) continue;
            if (line.empty() || line[0] == '#') continue;

            try {
                auto fields = split_line(line);
                Quote quote = parse_quote(fields, instrument);
                if (quote.is_valid()) {
                    result.push_back(quote);
                } else {
                    skipped_rows_++;
                }
            } catch (...) {
                skipped_rows_++;
            }
        }

        result.sort();
        return result;
    }

    /// Number of rows skipped during the most recent read_* call
    /// (malformed, invalid, or parse-throwing rows).
    size_t skipped_rows() const { return skipped_rows_; }

    CSVConfig& config() { return config_; }
    const CSVConfig& config() const { return config_; }

private:
    std::vector<std::string> split_line(const std::string& line) {
        std::vector<std::string> fields;
        std::string field;
        bool in_quotes = false;

        for (char c : line) {
            if (c == '"') {
                in_quotes = !in_quotes;
            } else if (c == config_.delimiter && !in_quotes) {
                fields.push_back(trim(field));
                field.clear();
            } else {
                field += c;
            }
        }
        fields.push_back(trim(field));
        return fields;
    }

    std::string trim(const std::string& s) {
        size_t start = s.find_first_not_of(" \t\r\n");
        size_t end = s.find_last_not_of(" \t\r\n");
        return (start == std::string::npos) ? "" : s.substr(start, end - start + 1);
    }

    Timestamp parse_datetime(const std::string& date_str, const std::string& time_str = "") {
        std::tm tm = {};
        std::istringstream ss(date_str);

        if (time_str.empty()) {
            if (date_str.length() > 10) {
                ss >> std::get_time(&tm, config_.datetime_format.c_str());
            } else {
                ss >> std::get_time(&tm, config_.date_format.c_str());
            }
        } else {
            ss >> std::get_time(&tm, config_.date_format.c_str());
            std::istringstream ts(time_str);
            ts >> std::get_time(&tm, config_.time_format.c_str());
        }

        std::time_t t = std::mktime(&tm);
        return std::chrono::duration_cast<Timestamp>(std::chrono::seconds(t));
    }

    double parse_double(const std::string& s) {
        if (s.empty() || s == "null" || s == "N/A") return 0.0;
        return std::stod(s);
    }

    Quantity parse_quantity(const std::string& s) {
        if (s.empty() || s == "null" || s == "N/A") return 0;
        return static_cast<Quantity>(std::stoll(s));
    }

    Bar parse_bar(const std::vector<std::string>& fields, InstrumentId instrument,
                  BarPeriod period) {
        Bar bar(instrument, Timestamp{}, period);

        if (config_.date_col >= 0 && config_.date_col < (int)fields.size()) {
            std::string time_str;
            if (config_.time_col >= 0 && config_.time_col < (int)fields.size()) {
                time_str = fields[config_.time_col];
            }
            bar.timestamp = parse_datetime(fields[config_.date_col], time_str);
        }

        if (config_.open_col >= 0 && config_.open_col < (int)fields.size())
            bar.open = Price::from_double(parse_double(fields[config_.open_col]));
        if (config_.high_col >= 0 && config_.high_col < (int)fields.size())
            bar.high = Price::from_double(parse_double(fields[config_.high_col]));
        if (config_.low_col >= 0 && config_.low_col < (int)fields.size())
            bar.low = Price::from_double(parse_double(fields[config_.low_col]));
        if (config_.close_col >= 0 && config_.close_col < (int)fields.size())
            bar.close = Price::from_double(parse_double(fields[config_.close_col]));
        if (config_.volume_col >= 0 && config_.volume_col < (int)fields.size())
            bar.volume = parse_quantity(fields[config_.volume_col]);

        if (config_.adj_close_col >= 0 && config_.adj_close_col < (int)fields.size()) {
            double adj = parse_double(fields[config_.adj_close_col]);
            if (adj > 0 && bar.close.to_double() > 0) {
                double factor = adj / bar.close.to_double();
                bar.open = Price::from_double(bar.open.to_double() * factor);
                bar.high = Price::from_double(bar.high.to_double() * factor);
                bar.low = Price::from_double(bar.low.to_double() * factor);
                bar.close = Price::from_double(adj);
            }
        }

        return bar;
    }

    Trade parse_trade(const std::vector<std::string>& fields, InstrumentId instrument) {
        Trade trade;
        trade.instrument = instrument;

        if (config_.date_col >= 0 && config_.date_col < (int)fields.size()) {
            std::string time_str;
            if (config_.time_col >= 0 && config_.time_col < (int)fields.size()) {
                time_str = fields[config_.time_col];
            }
            trade.timestamp = parse_datetime(fields[config_.date_col], time_str);
        }

        if (config_.price_col >= 0 && config_.price_col < (int)fields.size())
            trade.price = Price::from_double(parse_double(fields[config_.price_col]));
        if (config_.size_col >= 0 && config_.size_col < (int)fields.size())
            trade.size = parse_quantity(fields[config_.size_col]);

        return trade;
    }

    Quote parse_quote(const std::vector<std::string>& fields, InstrumentId instrument) {
        Quote quote;
        quote.instrument = instrument;

        if (config_.date_col >= 0 && config_.date_col < (int)fields.size()) {
            std::string time_str;
            if (config_.time_col >= 0 && config_.time_col < (int)fields.size()) {
                time_str = fields[config_.time_col];
            }
            quote.timestamp = parse_datetime(fields[config_.date_col], time_str);
        }

        if (config_.bid_col >= 0 && config_.bid_col < (int)fields.size())
            quote.bid_price = Price::from_double(parse_double(fields[config_.bid_col]));
        if (config_.ask_col >= 0 && config_.ask_col < (int)fields.size())
            quote.ask_price = Price::from_double(parse_double(fields[config_.ask_col]));
        if (config_.bid_size_col >= 0 && config_.bid_size_col < (int)fields.size())
            quote.bid_size = parse_quantity(fields[config_.bid_size_col]);
        if (config_.ask_size_col >= 0 && config_.ask_size_col < (int)fields.size())
            quote.ask_size = parse_quantity(fields[config_.ask_size_col]);

        return quote;
    }

    CSVConfig config_;
    size_t skipped_rows_ = 0;
};

inline BarSeries load_yahoo_csv(const std::string& filename, InstrumentId instrument) {
    CSVReader reader(CSVConfig::yahoo_finance());
    return reader.read_bars(filename, instrument, BarPeriod::DAY_1);
}

inline BarSeries load_ohlcv_csv(const std::string& filename, InstrumentId instrument,
                                BarPeriod period = BarPeriod::DAY_1) {
    CSVReader reader(CSVConfig::generic_ohlcv());
    return reader.read_bars(filename, instrument, period);
}

inline BarSeries bars_from_csv_string(const std::string& csv, InstrumentId instrument,
                                      BarPeriod period = BarPeriod::DAY_1) {
    CSVReader reader(CSVConfig::generic_ohlcv());
    return reader.read_bars_from_string(csv, instrument, period);
}

} // namespace trading::historical

#endif // TRADING_HISTORICAL_CSV_READER_HPP
