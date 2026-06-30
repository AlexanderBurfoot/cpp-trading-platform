#pragma once

#ifndef TRADING_SIMULATION_SYNTHETIC_DATA_HPP
#define TRADING_SIMULATION_SYNTHETIC_DATA_HPP

#include "../types.hpp"
#include "../historical/bar.hpp"
#include "../historical/time_series.hpp"
#include "price_process.hpp"
#include <vector>
#include <ctime>

namespace trading::simulation {

using namespace trading::historical;

struct BarGenerationConfig {
    ProcessType process = ProcessType::GBM;
    double drift = 0.05;
    double volatility = 0.20;
    double base_volume = 1000000;
    double volume_volatility = 0.5;
    double typical_range_pct = 0.02;
    bool skip_weekends = true;
    unsigned seed = 42;
};

enum class MarketScenario {
    NORMAL,
    BULL_MARKET,
    BEAR_MARKET,
    HIGH_VOLATILITY,
    LOW_VOLATILITY,
    CRASH
};

struct ScenarioConfig {
    MarketScenario scenario = MarketScenario::NORMAL;
    double intensity = 1.0;
    int crash_day = -1;
};

class SyntheticBarGenerator {
public:
    explicit SyntheticBarGenerator(const BarGenerationConfig& config = BarGenerationConfig())
        : config_(config), rng_(config.seed) {
        process_ = create_process(config.process, config.drift, config.volatility, config.seed);
    }

    BarSeries generate_daily_bars(InstrumentId instrument, int num_days,
                                  double initial_price = 100.0) {
        BarSeries bars;
        PriceState state;
        state.price = initial_price;
        state.log_price = std::log(initial_price);
        state.volatility = config_.volatility;

        Timestamp ts = create_start_timestamp();
        double dt = 1.0 / 252.0;

        for (int day = 0; day < num_days; ++day) {
            if (config_.skip_weekends) ts = skip_weekend(ts);

            double open = state.price;
            double high = open, low = open;
            double intraday_vol = config_.volatility / std::sqrt(252.0);

            double current = open;
            for (int i = 0; i < 10; ++i) {
                current *= std::exp(rng_.normal() * intraday_vol / std::sqrt(10.0));
                high = std::max(high, current);
                low = std::min(low, current);
            }

            process_->step(state, dt);
            double close = state.price;
            high = std::max(high, std::max(open, close));
            low = std::min(low, std::min(open, close));

            double volume =
                config_.base_volume * (1.0 + (rng_.uniform() - 0.5) * config_.volume_volatility);
            bars.push_back(Bar(instrument, ts, open, high, low, close,
                               static_cast<uint64_t>(volume), BarPeriod::DAY_1));
            ts += std::chrono::hours(24);
        }
        return bars;
    }

    BarSeries generate_intraday_bars(InstrumentId instrument, int num_days,
                                     BarPeriod period = BarPeriod::MINUTE_5,
                                     double initial_price = 100.0) {
        BarSeries bars;
        int bars_per_day = get_bars_per_day(period);

        PriceState state;
        state.price = initial_price;
        state.log_price = std::log(initial_price);
        state.volatility = config_.volatility;

        Timestamp ts = create_start_timestamp();

        for (int day = 0; day < num_days; ++day) {
            if (config_.skip_weekends) ts = skip_weekend(ts);
            for (int bar = 0; bar < bars_per_day; ++bar) {
                double open = state.price;
                double bar_vol = config_.volatility / std::sqrt(252.0 * bars_per_day);
                double move = rng_.normal() * bar_vol;
                double close = open * std::exp(move);
                double range = open * config_.typical_range_pct / std::sqrt(bars_per_day);
                double high = std::max(open, close) + std::abs(rng_.normal()) * range * 0.5;
                double low = std::min(open, close) - std::abs(rng_.normal()) * range * 0.5;
                double volume = config_.base_volume / bars_per_day *
                                (1 + (rng_.uniform() - 0.5) * config_.volume_volatility);
                bars.push_back(Bar(instrument, ts, open, high, low, close,
                                   static_cast<uint64_t>(volume), period));
                state.price = close;
                state.log_price = std::log(close);
                ts += get_bar_duration(period);
            }
            ts += std::chrono::hours(24 - bars_per_day * get_bar_minutes(period) / 60);
        }
        return bars;
    }

    BarSeries generate_scenario(InstrumentId instrument, int num_days,
                                const ScenarioConfig& scenario, double initial_price = 100.0) {
        BarGenerationConfig adj_config = config_;
        switch (scenario.scenario) {
        case MarketScenario::NORMAL:
            break;
        // Trending regimes: drift dominates a moderated volatility so the
        // direction is reliable over typical horizons (not noise-swamped).
        case MarketScenario::BULL_MARKET:
            adj_config.drift = 0.30 * scenario.intensity;
            adj_config.volatility = 0.12;
            break;
        case MarketScenario::BEAR_MARKET:
            adj_config.drift = -0.30 * scenario.intensity;
            adj_config.volatility = 0.12;
            break;
        case MarketScenario::HIGH_VOLATILITY:
            adj_config.volatility = 0.50 * scenario.intensity;
            break;
        case MarketScenario::LOW_VOLATILITY:
            adj_config.volatility = 0.08 / scenario.intensity;
            break;
        case MarketScenario::CRASH:
            break;
        }
        config_ = adj_config;
        process_ = create_process(config_.process, config_.drift, config_.volatility, config_.seed);
        auto bars = generate_daily_bars(instrument, num_days, initial_price);
        if (scenario.scenario == MarketScenario::CRASH)
            apply_crash(bars, scenario.crash_day >= 0 ? scenario.crash_day : num_days / 2,
                        scenario.intensity);
        return bars;
    }

private:
    Timestamp create_start_timestamp() {
        std::tm tm = {};
        tm.tm_year = 2020 - 1900;
        tm.tm_mon = 0;
        tm.tm_mday = 2;
        tm.tm_hour = 9;
        tm.tm_min = 30;
        return std::chrono::duration_cast<Timestamp>(std::chrono::seconds(std::mktime(&tm)));
    }
    Timestamp skip_weekend(Timestamp ts) {
        auto tp = std::chrono::system_clock::time_point(
            std::chrono::duration_cast<std::chrono::system_clock::duration>(ts));
        std::time_t t = std::chrono::system_clock::to_time_t(tp);
        std::tm* tm = std::gmtime(&t);
        while (tm && (tm->tm_wday == 0 || tm->tm_wday == 6)) {
            ts += std::chrono::hours(24);
            tp = std::chrono::system_clock::time_point(
                std::chrono::duration_cast<std::chrono::system_clock::duration>(ts));
            t = std::chrono::system_clock::to_time_t(tp);
            tm = std::gmtime(&t);
        }
        return ts;
    }
    int get_bars_per_day(BarPeriod period) {
        switch (period) {
        case BarPeriod::MINUTE_1:
            return 390;
        case BarPeriod::MINUTE_5:
            return 78;
        case BarPeriod::MINUTE_15:
            return 26;
        case BarPeriod::MINUTE_30:
            return 13;
        case BarPeriod::HOUR_1:
            return 7;
        default:
            return 1;
        }
    }
    int get_bar_minutes(BarPeriod period) {
        switch (period) {
        case BarPeriod::MINUTE_1:
            return 1;
        case BarPeriod::MINUTE_5:
            return 5;
        case BarPeriod::MINUTE_15:
            return 15;
        case BarPeriod::MINUTE_30:
            return 30;
        case BarPeriod::HOUR_1:
            return 60;
        default:
            return 1440;
        }
    }
    std::chrono::nanoseconds get_bar_duration(BarPeriod period) {
        return std::chrono::minutes(get_bar_minutes(period));
    }
    void apply_crash(BarSeries& bars, int crash_day, double intensity) {
        if (crash_day < 0 || crash_day >= static_cast<int>(bars.size())) return;
        double multiplier = 1.0;
        for (size_t i = crash_day; i < bars.size(); ++i) {
            if (i == static_cast<size_t>(crash_day))
                multiplier = 1.0 - 0.15 * intensity;
            else if (i < static_cast<size_t>(crash_day) + 5)
                multiplier *= (0.97 + rng_.uniform() * 0.02);
            else
                multiplier *= (1.0 + rng_.uniform() * 0.01);
            bars[i].open = Price::from_double(bars[i].open.to_double() * multiplier);
            bars[i].high = Price::from_double(bars[i].high.to_double() * multiplier);
            bars[i].low = Price::from_double(bars[i].low.to_double() * multiplier);
            bars[i].close = Price::from_double(bars[i].close.to_double() * multiplier);
        }
    }

    BarGenerationConfig config_;
    RandomGenerator rng_;
    std::unique_ptr<IPriceProcess> process_;
};

class MultiAssetGenerator {
public:
    struct AssetSpec {
        InstrumentId instrument;
        double initial_price = 100.0;
        double drift = 0.05;
        double volatility = 0.20;
    };
    explicit MultiAssetGenerator(unsigned seed = 42) : seed_(seed) {}

    std::unordered_map<uint64_t, BarSeries>
    generate_correlated(const std::vector<AssetSpec>& assets,
                        const std::vector<std::vector<double>>& correlation, int num_days) {
        std::unordered_map<uint64_t, BarSeries> result;
        std::vector<double> drifts, vols, prices;
        for (const auto& asset : assets) {
            drifts.push_back(asset.drift);
            vols.push_back(asset.volatility);
            prices.push_back(asset.initial_price);
        }
        CorrelatedGBM gbm(drifts, vols, correlation, seed_);
        auto paths = gbm.generate_paths(prices, 1.0 / 252.0, num_days);
        RandomGenerator rng(seed_);
        Timestamp ts{std::chrono::seconds(1577952600)}; // Jan 2, 2020
        for (size_t i = 0; i < assets.size(); ++i) {
            BarSeries bars;
            for (int day = 0; day < num_days; ++day) {
                double close = paths[i][day + 1], open = paths[i][day];
                double range = std::abs(close - open) + vols[i] / std::sqrt(252.0) * open * 0.5;
                double high = std::max(open, close) + std::abs(rng.normal()) * range * 0.3;
                double low = std::min(open, close) - std::abs(rng.normal()) * range * 0.3;
                double volume = 1000000 * (1 + (rng.uniform() - 0.5) * 0.5);
                bars.push_back(Bar(assets[i].instrument, ts + std::chrono::hours(24 * day), open,
                                   high, low, close, static_cast<uint64_t>(volume),
                                   BarPeriod::DAY_1));
            }
            result[assets[i].instrument.value] = std::move(bars);
        }
        return result;
    }

    std::unordered_map<uint64_t, BarSeries> generate_sector_data(int num_assets_per_sector,
                                                                 int num_sectors, int num_days,
                                                                 double within_sector_corr = 0.7,
                                                                 double between_sector_corr = 0.3) {
        int total_assets = num_assets_per_sector * num_sectors;
        std::vector<std::vector<double>> corr(total_assets, std::vector<double>(total_assets, 0));
        for (int i = 0; i < total_assets; ++i) {
            for (int j = 0; j < total_assets; ++j) {
                if (i == j)
                    corr[i][j] = 1.0;
                else
                    corr[i][j] = (i / num_assets_per_sector == j / num_assets_per_sector)
                                     ? within_sector_corr
                                     : between_sector_corr;
            }
        }
        std::vector<AssetSpec> assets;
        RandomGenerator rng(seed_);
        for (int i = 0; i < total_assets; ++i) {
            AssetSpec spec;
            spec.instrument = InstrumentId{static_cast<uint64_t>(i + 1)};
            spec.initial_price = 50 + rng.uniform() * 100;
            spec.drift = 0.05 + rng.normal() * 0.05;
            spec.volatility = 0.15 + rng.uniform() * 0.20;
            assets.push_back(spec);
        }
        return generate_correlated(assets, corr, num_days);
    }

private:
    unsigned seed_;
};

inline BarSeries generate_bars(InstrumentId inst, int num_days, double initial_price = 100.0,
                               double volatility = 0.20, unsigned seed = 42) {
    BarGenerationConfig config;
    config.volatility = volatility;
    config.seed = seed;
    return SyntheticBarGenerator(config).generate_daily_bars(inst, num_days, initial_price);
}

inline BarSeries generate_crisis(InstrumentId inst, int num_days, double initial_price = 100.0,
                                 unsigned seed = 42) {
    BarGenerationConfig config;
    config.seed = seed;
    ScenarioConfig scenario;
    scenario.scenario = MarketScenario::CRASH;
    scenario.crash_day = num_days / 2;
    scenario.intensity = 1.5;
    return SyntheticBarGenerator(config).generate_scenario(inst, num_days, scenario, initial_price);
}

inline BarSeries generate_trend(InstrumentId inst, int num_days, bool bullish = true,
                                double initial_price = 100.0, unsigned seed = 42) {
    BarGenerationConfig config;
    config.seed = seed;
    ScenarioConfig scenario;
    scenario.scenario = bullish ? MarketScenario::BULL_MARKET : MarketScenario::BEAR_MARKET;
    scenario.intensity = 1.0;
    return SyntheticBarGenerator(config).generate_scenario(inst, num_days, scenario, initial_price);
}

} // namespace trading::simulation
#endif
