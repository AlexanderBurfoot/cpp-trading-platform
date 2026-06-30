#pragma once
/**
 * @file symbology.hpp
 * @brief Cross-venue symbol mapping and translation
 * 
 * Different venues use different symbol conventions:
 * - NYSE: AAPL
 * - Reuters: AAPL.N, AAPL.OQ
 * - Bloomberg: AAPL US Equity
 * - ISIN: US0378331005
 * 
 * This module provides bidirectional mapping between all conventions.
 */

#ifndef TRADING_REFERENCE_SYMBOLOGY_HPP
#define TRADING_REFERENCE_SYMBOLOGY_HPP

#include "instrument.hpp"
#include <string>
#include <unordered_map>
#include <iomanip>
#include <sstream>
#include <vector>
#include <optional>
#include <regex>
#include <sstream>

namespace trading::reference {

//=============================================================================
// Symbol Conventions
//=============================================================================

/// Symbol convention/format
enum class SymbolConvention : uint8_t {
    INTERNAL = 0,    // Internal system symbol
    EXCHANGE = 1,    // Exchange native (AAPL)
    REUTERS_RIC = 2, // Reuters (AAPL.N, AAPL.OQ)
    BLOOMBERG = 3,   // Bloomberg (AAPL US Equity)
    SEDOL = 4,       // SEDOL (2046251)
    ISIN = 5,        // ISIN (US0378331005)
    CUSIP = 6,       // CUSIP (037833100)
    FIGI = 7,        // FIGI (BBG000B9XRY4)
    CQG = 8,         // CQG symbol
    TT = 9,          // Trading Technologies
};

/// Symbol with convention
struct Symbol {
    std::string value;
    SymbolConvention convention = SymbolConvention::INTERNAL;
    std::string exchange; // Optional exchange qualifier
    std::string suffix;   // Optional suffix (e.g., ".N" for RIC)

    bool operator==(const Symbol& other) const {
        return value == other.value && convention == other.convention;
    }

    std::string full() const {
        if (suffix.empty()) return value;
        return value + suffix;
    }
};

//=============================================================================
// RIC (Reuters Instrument Code) Parser
//=============================================================================

/// RIC exchange suffixes
namespace ric_suffixes {
constexpr const char* NYSE = ".N";
constexpr const char* NASDAQ = ".OQ";
constexpr const char* AMEX = ".A";
constexpr const char* LSE = ".L";
constexpr const char* TSE = ".T";
constexpr const char* HKEX = ".HK";
constexpr const char* ASX = ".AX";
constexpr const char* TSX = ".TO";
constexpr const char* XETRA = ".DE";
constexpr const char* EURONEXT_PARIS = ".PA";
} // namespace ric_suffixes

/// Parse RIC into components
struct RICComponents {
    std::string root;          // Base symbol (AAPL)
    std::string exchange_code; // Exchange suffix (.N)
    std::string modifier;      // Any modifier (=, ^, etc.)
    bool is_valid = false;

    static RICComponents parse(const std::string& ric) {
        RICComponents result;
        if (ric.empty()) return result;

        // Find exchange suffix (starts with .)
        auto dot_pos = ric.find('.');
        if (dot_pos != std::string::npos) {
            result.root = ric.substr(0, dot_pos);

            // Check for modifier after exchange
            auto mod_pos = ric.find_first_of("=^", dot_pos);
            if (mod_pos != std::string::npos) {
                result.exchange_code = ric.substr(dot_pos, mod_pos - dot_pos);
                result.modifier = ric.substr(mod_pos);
            } else {
                result.exchange_code = ric.substr(dot_pos);
            }
        } else {
            result.root = ric;
        }

        result.is_valid = !result.root.empty();
        return result;
    }

    std::string to_string() const { return root + exchange_code + modifier; }
};

//=============================================================================
// Bloomberg Symbol Parser
//=============================================================================

/// Bloomberg security types
namespace bbg_types {
constexpr const char* EQUITY = "Equity";
constexpr const char* INDEX = "Index";
constexpr const char* COMDTY = "Comdty";
constexpr const char* CURNCY = "Curncy";
constexpr const char* GOVT = "Govt";
constexpr const char* CORP = "Corp";
} // namespace bbg_types

/// Parse Bloomberg symbol
struct BloombergComponents {
    std::string ticker;        // AAPL
    std::string exchange;      // US, LN, JP
    std::string security_type; // Equity, Index, etc.
    bool is_valid = false;

    static BloombergComponents parse(const std::string& bbg) {
        BloombergComponents result;

        std::istringstream iss(bbg);
        std::vector<std::string> parts;
        std::string part;
        while (iss >> part) {
            parts.push_back(part);
        }

        if (parts.size() >= 3) {
            result.ticker = parts[0];
            result.exchange = parts[1];
            result.security_type = parts[2];
            result.is_valid = true;
        } else if (parts.size() == 2) {
            result.ticker = parts[0];
            result.security_type = parts[1];
            result.is_valid = true;
        }

        return result;
    }

    std::string to_string() const {
        if (exchange.empty()) {
            return ticker + " " + security_type;
        }
        return ticker + " " + exchange + " " + security_type;
    }
};

//=============================================================================
// ISIN Validator
//=============================================================================

class ISINValidator {
public:
    /// Validate ISIN format and checksum
    static bool validate(const std::string& isin) {
        if (isin.length() != 12) return false;

        // First 2 chars: country code
        if (!std::isalpha(isin[0]) || !std::isalpha(isin[1])) return false;

        // Next 9 chars: alphanumeric
        for (int i = 2; i < 11; i++) {
            if (!std::isalnum(isin[i])) return false;
        }

        // Last char: check digit
        if (!std::isdigit(isin[11])) return false;

        // Verify Luhn checksum
        return verify_checksum(isin);
    }

    /// Extract country code
    static std::string get_country(const std::string& isin) {
        if (isin.length() >= 2) {
            return isin.substr(0, 2);
        }
        return "";
    }

private:
    static bool verify_checksum(const std::string& isin) {
        std::string digits;

        // Convert letters to numbers (A=10, B=11, etc.)
        for (char c : isin) {
            if (std::isdigit(c)) {
                digits += c;
            } else if (std::isalpha(c)) {
                int val = std::toupper(c) - 'A' + 10;
                digits += std::to_string(val);
            }
        }

        // Luhn algorithm
        int sum = 0;
        bool alternate = false;

        for (int i = digits.length() - 1; i >= 0; i--) {
            int n = digits[i] - '0';
            if (alternate) {
                n *= 2;
                if (n > 9) n -= 9;
            }
            sum += n;
            alternate = !alternate;
        }

        return (sum % 10) == 0;
    }
};

//=============================================================================
// Symbol Mapper
//=============================================================================

/// Bidirectional symbol mapping
class SymbolMapper {
public:
    /// Symbol mapping entry
    struct Mapping {
        InstrumentId instrument_id = INVALID_INSTRUMENT_ID;
        std::string internal_symbol;
        std::unordered_map<SymbolConvention, std::string> symbols;

        void add(SymbolConvention conv, const std::string& symbol) { symbols[conv] = symbol; }

        std::optional<std::string> get(SymbolConvention conv) const {
            auto it = symbols.find(conv);
            if (it != symbols.end()) return it->second;
            return std::nullopt;
        }
    };

    /// Register a complete mapping
    void register_mapping(const Mapping& mapping) {
        mappings_[mapping.instrument_id] = mapping;
        internal_to_id_[mapping.internal_symbol] = mapping.instrument_id;

        for (const auto& [conv, symbol] : mapping.symbols) {
            auto key = make_key(conv, symbol);
            symbol_to_id_[key] = mapping.instrument_id;
        }
    }

    /// Add symbol for existing instrument
    void add_symbol(InstrumentId id, SymbolConvention conv, const std::string& symbol) {
        auto it = mappings_.find(id);
        if (it != mappings_.end()) {
            it->second.add(conv, symbol);
            symbol_to_id_[make_key(conv, symbol)] = id;
        }
    }

    /// Translate symbol between conventions
    std::optional<std::string> translate(const std::string& symbol, SymbolConvention from,
                                         SymbolConvention to) const {
        auto id = lookup(symbol, from);
        if (!id) return std::nullopt;

        auto it = mappings_.find(*id);
        if (it == mappings_.end()) return std::nullopt;

        return it->second.get(to);
    }

    /// Lookup instrument ID by symbol
    std::optional<InstrumentId> lookup(const std::string& symbol, SymbolConvention conv) const {
        auto key = make_key(conv, symbol);
        auto it = symbol_to_id_.find(key);
        if (it != symbol_to_id_.end()) return it->second;
        return std::nullopt;
    }

    /// Lookup by internal symbol
    std::optional<InstrumentId> lookup_internal(const std::string& symbol) const {
        auto it = internal_to_id_.find(symbol);
        if (it != internal_to_id_.end()) return it->second;
        return std::nullopt;
    }

    /// Get all symbols for instrument
    std::optional<Mapping> get_mapping(InstrumentId id) const {
        auto it = mappings_.find(id);
        if (it != mappings_.end()) return it->second;
        return std::nullopt;
    }

    /// Normalize symbol to internal format
    std::optional<std::string> normalize(const std::string& symbol, SymbolConvention conv) const {
        auto id = lookup(symbol, conv);
        if (!id) return std::nullopt;

        auto it = mappings_.find(*id);
        if (it != mappings_.end()) return it->second.internal_symbol;
        return std::nullopt;
    }

    size_t size() const { return mappings_.size(); }
    void clear() {
        mappings_.clear();
        symbol_to_id_.clear();
        internal_to_id_.clear();
    }

private:
    std::string make_key(SymbolConvention conv, const std::string& symbol) const {
        return std::to_string(static_cast<int>(conv)) + ":" + symbol;
    }

    std::unordered_map<InstrumentId, Mapping> mappings_;
    std::unordered_map<std::string, InstrumentId> symbol_to_id_;
    std::unordered_map<std::string, InstrumentId> internal_to_id_;
};

//=============================================================================
// Symbol Builder
//=============================================================================

/// Fluent builder for symbol mappings
class SymbolMappingBuilder {
public:
    SymbolMappingBuilder& instrument(InstrumentId id) {
        mapping_.instrument_id = id;
        return *this;
    }

    SymbolMappingBuilder& internal(const std::string& symbol) {
        mapping_.internal_symbol = symbol;
        return *this;
    }

    SymbolMappingBuilder& exchange(const std::string& symbol) {
        mapping_.add(SymbolConvention::EXCHANGE, symbol);
        return *this;
    }

    SymbolMappingBuilder& ric(const std::string& symbol) {
        mapping_.add(SymbolConvention::REUTERS_RIC, symbol);
        return *this;
    }

    SymbolMappingBuilder& bloomberg(const std::string& symbol) {
        mapping_.add(SymbolConvention::BLOOMBERG, symbol);
        return *this;
    }

    SymbolMappingBuilder& isin(const std::string& symbol) {
        mapping_.add(SymbolConvention::ISIN, symbol);
        return *this;
    }

    SymbolMappingBuilder& cusip(const std::string& symbol) {
        mapping_.add(SymbolConvention::CUSIP, symbol);
        return *this;
    }

    SymbolMappingBuilder& sedol(const std::string& symbol) {
        mapping_.add(SymbolConvention::SEDOL, symbol);
        return *this;
    }

    SymbolMappingBuilder& figi(const std::string& symbol) {
        mapping_.add(SymbolConvention::FIGI, symbol);
        return *this;
    }

    SymbolMapper::Mapping build() { return mapping_; }

private:
    SymbolMapper::Mapping mapping_;
};

//=============================================================================
// Option Symbol Parser (OCC Format)
//=============================================================================

/// OCC option symbol components
struct OCCOptionSymbol {
    std::string underlying; // Root symbol (1-6 chars)
    int year = 0;           // 2-digit year
    int month = 0;          // Month (01-12)
    int day = 0;            // Day (01-31)
    char call_put = ' ';    // C or P
    double strike = 0.0;    // Strike price
    bool is_valid = false;

    /// Parse OCC symbol (e.g., "AAPL230120C00150000")
    static OCCOptionSymbol parse(const std::string& symbol) {
        OCCOptionSymbol result;

        // Format: SYMBOL + YYMMDD + C/P + 00000000 (8 digits for strike)
        // Minimum length: 1 + 6 + 1 + 8 = 16
        if (symbol.length() < 16) return result;

        // Find where the date starts (first digit after letters)
        size_t date_start = 0;
        for (size_t i = 0; i < symbol.length(); i++) {
            if (std::isdigit(symbol[i])) {
                date_start = i;
                break;
            }
        }

        if (date_start == 0 || date_start > 6) return result;
        if (symbol.length() < date_start + 15) return result;

        result.underlying = symbol.substr(0, date_start);

        try {
            result.year = std::stoi(symbol.substr(date_start, 2));
            result.month = std::stoi(symbol.substr(date_start + 2, 2));
            result.day = std::stoi(symbol.substr(date_start + 4, 2));
            result.call_put = symbol[date_start + 6];

            // Strike is in 1/1000 dollars
            int strike_int = std::stoi(symbol.substr(date_start + 7, 8));
            result.strike = strike_int / 1000.0;

            result.is_valid = (result.call_put == 'C' || result.call_put == 'P') &&
                              result.month >= 1 && result.month <= 12 && result.day >= 1 &&
                              result.day <= 31;
        } catch (...) {
            result.is_valid = false;
        }

        return result;
    }

    /// Generate OCC symbol
    std::string to_string() const {
        if (!is_valid) return "";

        std::ostringstream oss;
        oss << underlying;
        oss << std::setfill('0') << std::setw(2) << year;
        oss << std::setfill('0') << std::setw(2) << month;
        oss << std::setfill('0') << std::setw(2) << day;
        oss << call_put;
        oss << std::setfill('0') << std::setw(8) << static_cast<int>(strike * 1000);
        return oss.str();
    }
};

//=============================================================================
// Futures Symbol Parser
//=============================================================================

/// Futures month codes
namespace futures_months {
constexpr char JANUARY = 'F';
constexpr char FEBRUARY = 'G';
constexpr char MARCH = 'H';
constexpr char APRIL = 'J';
constexpr char MAY = 'K';
constexpr char JUNE = 'M';
constexpr char JULY = 'N';
constexpr char AUGUST = 'Q';
constexpr char SEPTEMBER = 'U';
constexpr char OCTOBER = 'V';
constexpr char NOVEMBER = 'X';
constexpr char DECEMBER = 'Z';

inline int month_from_code(char code) {
    switch (code) {
    case 'F':
        return 1;
    case 'G':
        return 2;
    case 'H':
        return 3;
    case 'J':
        return 4;
    case 'K':
        return 5;
    case 'M':
        return 6;
    case 'N':
        return 7;
    case 'Q':
        return 8;
    case 'U':
        return 9;
    case 'V':
        return 10;
    case 'X':
        return 11;
    case 'Z':
        return 12;
    default:
        return 0;
    }
}

inline char code_from_month(int month) {
    const char codes[] = {0, 'F', 'G', 'H', 'J', 'K', 'M', 'N', 'Q', 'U', 'V', 'X', 'Z'};
    if (month >= 1 && month <= 12) return codes[month];
    return 0;
}
} // namespace futures_months

/// Futures symbol components
struct FuturesSymbol {
    std::string root;    // ES, CL, GC, etc.
    char month_code = 0; // F, G, H, etc.
    int year = 0;        // 2 or 4 digit year
    int month = 0;       // Derived from month_code
    bool is_valid = false;

    /// Parse futures symbol (e.g., "ESH24", "CLZ2024")
    static FuturesSymbol parse(const std::string& symbol) {
        FuturesSymbol result;
        if (symbol.length() < 3) return result;

        // Find month code (first single letter that's a valid month)
        size_t month_pos = std::string::npos;
        for (size_t i = 1; i < symbol.length(); i++) {
            char c = std::toupper(symbol[i]);
            if (futures_months::month_from_code(c) > 0) {
                month_pos = i;
                break;
            }
        }

        if (month_pos == std::string::npos) return result;

        result.root = symbol.substr(0, month_pos);
        result.month_code = std::toupper(symbol[month_pos]);
        result.month = futures_months::month_from_code(result.month_code);

        // Parse year
        std::string year_str = symbol.substr(month_pos + 1);
        if (!year_str.empty()) {
            try {
                result.year = std::stoi(year_str);
                if (result.year < 100) {
                    result.year += 2000; // Assume 20xx for 2-digit years
                }
                result.is_valid = true;
            } catch (...) {
                result.is_valid = false;
            }
        }

        return result;
    }

    std::string to_string(bool short_year = true) const {
        if (!is_valid) return "";
        std::ostringstream oss;
        oss << root << month_code;
        if (short_year) {
            oss << (year % 100);
        } else {
            oss << year;
        }
        return oss.str();
    }
};

} // namespace trading::reference

#endif // TRADING_REFERENCE_SYMBOLOGY_HPP
