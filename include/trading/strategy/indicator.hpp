#pragma once

/**
 * @file indicator.hpp
 * @brief Technical indicators for strategy development
 */

#ifndef TRADING_STRATEGY_INDICATOR_HPP
#define TRADING_STRATEGY_INDICATOR_HPP

#include "../historical/bar.hpp"
#include "../historical/time_series.hpp"
#include <vector>
#include <deque>
#include <cmath>
#include <algorithm>
#include <numeric>
#include <optional>

namespace trading::strategy {

using namespace trading::historical;

//=============================================================================
// Indicator Result
//=============================================================================

struct IndicatorValue {
    double value = 0.0;
    bool valid = false;
    Timestamp timestamp;

    IndicatorValue() = default;
    IndicatorValue(double v, Timestamp ts) : value(v), valid(true), timestamp(ts) {}

    operator double() const { return value; }
    bool is_valid() const { return valid; }
};

//=============================================================================
// Base Indicator Interface
//=============================================================================

class IIndicator {
public:
    virtual ~IIndicator() = default;
    virtual void update(double value) = 0;
    virtual void update(const Bar& bar) { update(bar.close.to_double()); }
    virtual double value() const = 0;
    virtual bool ready() const = 0;
    virtual void reset() = 0;
    virtual std::string name() const = 0;
};

//=============================================================================
// Simple Moving Average (SMA)
//=============================================================================

class SMA : public IIndicator {
public:
    explicit SMA(size_t period) : period_(period) { values_.reserve(period); }

    void update(double value) override {
        values_.push_back(value);
        if (values_.size() > period_) {
            values_.erase(values_.begin());
        }
    }

    double value() const override {
        if (values_.empty()) return 0.0;
        return std::accumulate(values_.begin(), values_.end(), 0.0) / values_.size();
    }

    bool ready() const override { return values_.size() >= period_; }
    void reset() override { values_.clear(); }
    std::string name() const override { return "SMA(" + std::to_string(period_) + ")"; }
    size_t period() const { return period_; }

private:
    size_t period_;
    std::vector<double> values_;
};

//=============================================================================
// Exponential Moving Average (EMA)
//=============================================================================

class EMA : public IIndicator {
public:
    explicit EMA(size_t period) : period_(period), multiplier_(2.0 / (period + 1)) {}

    void update(double value) override {
        if (!initialized_) {
            ema_ = value;
            initialized_ = true;
            count_ = 1;
        } else {
            ema_ = (value - ema_) * multiplier_ + ema_;
            count_++;
        }
    }

    double value() const override { return ema_; }
    bool ready() const override { return count_ >= period_; }
    void reset() override {
        ema_ = 0.0;
        initialized_ = false;
        count_ = 0;
    }
    std::string name() const override { return "EMA(" + std::to_string(period_) + ")"; }
    size_t period() const { return period_; }

private:
    size_t period_;
    double multiplier_;
    double ema_ = 0.0;
    bool initialized_ = false;
    size_t count_ = 0;
};

//=============================================================================
// Relative Strength Index (RSI)
//=============================================================================

class RSI : public IIndicator {
public:
    explicit RSI(size_t period = 14) : period_(period) {}

    void update(double value) override {
        if (prev_value_ != 0.0) {
            double change = value - prev_value_;
            double gain = change > 0 ? change : 0;
            double loss = change < 0 ? -change : 0;

            gains_.push_back(gain);
            losses_.push_back(loss);

            if (gains_.size() > period_) {
                gains_.erase(gains_.begin());
                losses_.erase(losses_.begin());
            }
        }
        prev_value_ = value;
    }

    double value() const override {
        if (gains_.size() < period_) return 50.0;

        double avg_gain = std::accumulate(gains_.begin(), gains_.end(), 0.0) / period_;
        double avg_loss = std::accumulate(losses_.begin(), losses_.end(), 0.0) / period_;

        if (avg_loss == 0) return 100.0;
        double rs = avg_gain / avg_loss;
        return 100.0 - (100.0 / (1.0 + rs));
    }

    bool ready() const override { return gains_.size() >= period_; }
    void reset() override {
        gains_.clear();
        losses_.clear();
        prev_value_ = 0.0;
    }
    std::string name() const override { return "RSI(" + std::to_string(period_) + ")"; }

    bool is_overbought(double threshold = 70.0) const { return value() > threshold; }
    bool is_oversold(double threshold = 30.0) const { return value() < threshold; }

private:
    size_t period_;
    std::vector<double> gains_;
    std::vector<double> losses_;
    double prev_value_ = 0.0;
};

//=============================================================================
// MACD (Moving Average Convergence Divergence)
//=============================================================================

class MACD : public IIndicator {
public:
    MACD(size_t fast = 12, size_t slow = 26, size_t signal = 9)
        : fast_ema_(fast), slow_ema_(slow), signal_ema_(signal) {}

    void update(double value) override {
        fast_ema_.update(value);
        slow_ema_.update(value);

        if (fast_ema_.ready() && slow_ema_.ready()) {
            double macd_line = fast_ema_.value() - slow_ema_.value();
            signal_ema_.update(macd_line);
        }
    }

    double value() const override { return macd_line(); }
    double macd_line() const { return fast_ema_.value() - slow_ema_.value(); }
    double signal_line() const { return signal_ema_.value(); }
    double histogram() const { return macd_line() - signal_line(); }

    bool ready() const override { return slow_ema_.ready() && signal_ema_.ready(); }
    void reset() override {
        fast_ema_.reset();
        slow_ema_.reset();
        signal_ema_.reset();
    }
    std::string name() const override { return "MACD"; }

    bool is_bullish_crossover() const { return histogram() > 0 && macd_line() > 0; }
    bool is_bearish_crossover() const { return histogram() < 0 && macd_line() < 0; }

private:
    EMA fast_ema_;
    EMA slow_ema_;
    EMA signal_ema_;
};

//=============================================================================
// Bollinger Bands
//=============================================================================

class BollingerBands : public IIndicator {
public:
    BollingerBands(size_t period = 20, double num_std = 2.0)
        : period_(period), num_std_(num_std), sma_(period) {}

    void update(double value) override {
        values_.push_back(value);
        if (values_.size() > period_) {
            values_.erase(values_.begin());
        }
        sma_.update(value);
    }

    double value() const override { return middle(); }
    double middle() const { return sma_.value(); }

    double upper() const { return middle() + num_std_ * std_dev(); }

    double lower() const { return middle() - num_std_ * std_dev(); }

    double std_dev() const {
        if (values_.size() < 2) return 0.0;
        double mean = sma_.value();
        double sq_sum = 0.0;
        for (double v : values_) {
            sq_sum += (v - mean) * (v - mean);
        }
        return std::sqrt(sq_sum / values_.size());
    }

    double bandwidth() const {
        double m = middle();
        return m > 0 ? (upper() - lower()) / m : 0.0;
    }

    double percent_b(double price) const {
        double u = upper(), l = lower();
        return (u != l) ? (price - l) / (u - l) : 0.5;
    }

    bool ready() const override { return sma_.ready(); }
    void reset() override {
        sma_.reset();
        values_.clear();
    }
    std::string name() const override { return "BB(" + std::to_string(period_) + ")"; }

private:
    size_t period_;
    double num_std_;
    SMA sma_;
    std::vector<double> values_;
};

//=============================================================================
// Average True Range (ATR)
//=============================================================================

class ATR : public IIndicator {
public:
    explicit ATR(size_t period = 14) : period_(period) {}

    void update(double value) override {
        // ATR needs OHLC, this is a simplified version using close-to-close
        if (prev_close_ > 0) {
            double tr = std::abs(value - prev_close_);
            tr_values_.push_back(tr);
            if (tr_values_.size() > period_) {
                tr_values_.erase(tr_values_.begin());
            }
        }
        prev_close_ = value;
    }

    void update(const Bar& bar) override {
        double tr = true_range(bar);
        tr_values_.push_back(tr);
        if (tr_values_.size() > period_) {
            tr_values_.erase(tr_values_.begin());
        }
        prev_close_ = bar.close.to_double();
    }

    double true_range(const Bar& bar) const {
        double hl = bar.high.to_double() - bar.low.to_double();
        if (prev_close_ == 0) return hl;
        double hc = std::abs(bar.high.to_double() - prev_close_);
        double lc = std::abs(bar.low.to_double() - prev_close_);
        return std::max({hl, hc, lc});
    }

    double value() const override {
        if (tr_values_.empty()) return 0.0;
        return std::accumulate(tr_values_.begin(), tr_values_.end(), 0.0) / tr_values_.size();
    }

    bool ready() const override { return tr_values_.size() >= period_; }
    void reset() override {
        tr_values_.clear();
        prev_close_ = 0.0;
    }
    std::string name() const override { return "ATR(" + std::to_string(period_) + ")"; }

private:
    size_t period_;
    std::vector<double> tr_values_;
    double prev_close_ = 0.0;
};

//=============================================================================
// Stochastic Oscillator
//=============================================================================

class Stochastic : public IIndicator {
public:
    Stochastic(size_t k_period = 14, size_t d_period = 3) : k_period_(k_period), d_sma_(d_period) {}

    void update(double value) override {
        highs_.push_back(value);
        lows_.push_back(value);
        closes_.push_back(value);

        if (highs_.size() > k_period_) {
            highs_.erase(highs_.begin());
            lows_.erase(lows_.begin());
            closes_.erase(closes_.begin());
        }

        if (highs_.size() >= k_period_) {
            d_sma_.update(k());
        }
    }

    void update(const Bar& bar) override {
        highs_.push_back(bar.high.to_double());
        lows_.push_back(bar.low.to_double());
        closes_.push_back(bar.close.to_double());

        if (highs_.size() > k_period_) {
            highs_.erase(highs_.begin());
            lows_.erase(lows_.begin());
            closes_.erase(closes_.begin());
        }

        if (highs_.size() >= k_period_) {
            d_sma_.update(k());
        }
    }

    double k() const {
        if (highs_.size() < k_period_) return 50.0;
        double highest = *std::max_element(highs_.begin(), highs_.end());
        double lowest = *std::min_element(lows_.begin(), lows_.end());
        double close = closes_.back();

        if (highest == lowest) return 50.0;
        return 100.0 * (close - lowest) / (highest - lowest);
    }

    double d() const { return d_sma_.value(); }
    double value() const override { return k(); }

    bool ready() const override { return highs_.size() >= k_period_ && d_sma_.ready(); }
    void reset() override {
        highs_.clear();
        lows_.clear();
        closes_.clear();
        d_sma_.reset();
    }
    std::string name() const override { return "Stoch(" + std::to_string(k_period_) + ")"; }

    bool is_overbought(double threshold = 80.0) const { return k() > threshold; }
    bool is_oversold(double threshold = 20.0) const { return k() < threshold; }

private:
    size_t k_period_;
    SMA d_sma_;
    std::vector<double> highs_;
    std::vector<double> lows_;
    std::vector<double> closes_;
};

//=============================================================================
// Rate of Change (ROC) / Momentum
//=============================================================================

class ROC : public IIndicator {
public:
    explicit ROC(size_t period = 10) : period_(period) {}

    void update(double value) override {
        values_.push_back(value);
        if (values_.size() > period_ + 1) {
            values_.erase(values_.begin());
        }
    }

    double value() const override {
        if (values_.size() <= period_) return 0.0;
        double prev = values_.front();
        double curr = values_.back();
        return prev != 0 ? ((curr - prev) / prev) * 100.0 : 0.0;
    }

    bool ready() const override { return values_.size() > period_; }
    void reset() override { values_.clear(); }
    std::string name() const override { return "ROC(" + std::to_string(period_) + ")"; }

private:
    size_t period_;
    std::vector<double> values_;
};

//=============================================================================
// Utility Functions
//=============================================================================

/**
 * @brief Calculate indicator values for entire series
 */
template<typename Indicator>
std::vector<double> calculate_indicator(const BarSeries& bars, Indicator& ind) {
    std::vector<double> result;
    result.reserve(bars.size());

    ind.reset();
    for (const auto& bar : bars) {
        ind.update(bar.close.to_double());
        result.push_back(ind.ready() ? ind.value() : std::nan(""));
    }

    return result;
}

/**
 * @brief Calculate SMA for a series
 */
inline std::vector<double> sma(const BarSeries& bars, size_t period) {
    SMA ind(period);
    return calculate_indicator(bars, ind);
}

/**
 * @brief Calculate EMA for a series
 */
inline std::vector<double> ema(const BarSeries& bars, size_t period) {
    EMA ind(period);
    return calculate_indicator(bars, ind);
}

/**
 * @brief Calculate RSI for a series
 */
inline std::vector<double> rsi(const BarSeries& bars, size_t period = 14) {
    RSI ind(period);
    return calculate_indicator(bars, ind);
}

} // namespace trading::strategy

#endif // TRADING_STRATEGY_INDICATOR_HPP
