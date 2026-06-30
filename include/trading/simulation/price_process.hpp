#pragma once

#ifndef TRADING_SIMULATION_PRICE_PROCESS_HPP
#define TRADING_SIMULATION_PRICE_PROCESS_HPP

#include "../types.hpp"
#include <random>
#include <cmath>
#include <vector>
#include <memory>

namespace trading::simulation {

class RandomGenerator {
public:
    explicit RandomGenerator(unsigned seed = 42)
        : rng_(seed), normal_(0.0, 1.0), uniform_(0.0, 1.0) {}
    double normal() { return normal_(rng_); }
    double uniform() { return uniform_(rng_); }
    std::pair<double, double> correlated_normals(double rho) {
        double z1 = normal();
        double z2 = rho * z1 + std::sqrt(1 - rho * rho) * normal();
        return {z1, z2};
    }

private:
    std::mt19937_64 rng_;
    std::normal_distribution<double> normal_;
    std::uniform_real_distribution<double> uniform_;
};

struct PriceState {
    double price = 100.0;
    double volatility = 0.20;
    int regime = 0;
    double time = 0.0;
    double log_price = std::log(100.0);
    double variance = 0.04;
};

class IPriceProcess {
public:
    virtual ~IPriceProcess() = default;
    virtual void step(PriceState& state, double dt) = 0;
    virtual std::vector<double> generate_path(double initial_price, double dt, int steps) {
        std::vector<double> path;
        path.reserve(steps + 1);
        PriceState state;
        state.price = initial_price;
        state.log_price = std::log(initial_price);
        path.push_back(state.price);
        for (int i = 0; i < steps; ++i) {
            step(state, dt);
            path.push_back(state.price);
        }
        return path;
    }
    virtual std::string name() const = 0;
};

class GBMProcess : public IPriceProcess {
public:
    GBMProcess(double drift, double volatility, unsigned seed = 42)
        : drift_(drift), volatility_(volatility), rng_(seed) {}

    void step(PriceState& state, double dt) override {
        double dW = rng_.normal() * std::sqrt(dt);
        state.log_price += (drift_ - 0.5 * volatility_ * volatility_) * dt + volatility_ * dW;
        state.price = std::exp(state.log_price);
        state.time += dt;
        state.volatility = volatility_;
    }
    std::string name() const override { return "GBM"; }

private:
    double drift_, volatility_;
    RandomGenerator rng_;
};

class HestonProcess : public IPriceProcess {
public:
    struct Params {
        double drift = 0.05;
        double kappa = 2.0;
        double theta = 0.04;
        double xi = 0.3;
        double rho = -0.7;
        double initial_variance = 0.04;
    };

    explicit HestonProcess(const Params& params, unsigned seed = 42)
        : params_(params), rng_(seed) {}

    void step(PriceState& state, double dt) override {
        auto [z1, z2] = rng_.correlated_normals(params_.rho);
        double sqrt_v = std::sqrt(std::max(state.variance, 0.0));
        double sqrt_dt = std::sqrt(dt);
        state.log_price += (params_.drift - 0.5 * state.variance) * dt + sqrt_v * sqrt_dt * z1;
        state.price = std::exp(state.log_price);
        state.variance += params_.kappa * (params_.theta - state.variance) * dt +
                          params_.xi * sqrt_v * sqrt_dt * z2;
        state.variance = std::max(state.variance, 1e-8);
        state.volatility = std::sqrt(state.variance);
        state.time += dt;
    }

    std::vector<double> generate_path(double initial_price, double dt, int steps) override {
        std::vector<double> path;
        path.reserve(steps + 1);
        PriceState state;
        state.price = initial_price;
        state.log_price = std::log(initial_price);
        state.variance = params_.initial_variance;
        state.volatility = std::sqrt(params_.initial_variance);
        path.push_back(state.price);
        for (int i = 0; i < steps; ++i) {
            step(state, dt);
            path.push_back(state.price);
        }
        return path;
    }
    std::string name() const override { return "Heston"; }

private:
    Params params_;
    RandomGenerator rng_;
};

class JumpDiffusionProcess : public IPriceProcess {
public:
    struct Params {
        double drift = 0.05;
        double volatility = 0.15;
        double jump_intensity = 2.0;
        double jump_mean = -0.03;
        double jump_std = 0.05;
    };

    explicit JumpDiffusionProcess(const Params& params, unsigned seed = 42)
        : params_(params), rng_(seed) {}

    void step(PriceState& state, double dt) override {
        double sqrt_dt = std::sqrt(dt);
        double dW = rng_.normal() * sqrt_dt;
        double k = std::exp(params_.jump_mean + 0.5 * params_.jump_std * params_.jump_std) - 1;
        double comp_drift = params_.drift - params_.jump_intensity * k;
        state.log_price += (comp_drift - 0.5 * params_.volatility * params_.volatility) * dt +
                           params_.volatility * dW;
        if (rng_.uniform() < params_.jump_intensity * dt) {
            state.log_price += params_.jump_mean + params_.jump_std * rng_.normal();
        }
        state.price = std::exp(state.log_price);
        state.time += dt;
        state.volatility = params_.volatility;
    }
    std::string name() const override { return "JumpDiffusion"; }

private:
    Params params_;
    RandomGenerator rng_;
};

class RegimeSwitchingProcess : public IPriceProcess {
public:
    struct RegimeParams {
        double drift;
        double volatility;
    };

    RegimeSwitchingProcess(double drift_bull, double vol_bull, double drift_bear, double vol_bear,
                           double prob_stay_bull, double prob_stay_bear, unsigned seed = 42)
        : rng_(seed) {
        regimes_ = {{drift_bull, vol_bull}, {drift_bear, vol_bear}};
        transition_matrix_ = {{prob_stay_bull, 1 - prob_stay_bull},
                              {1 - prob_stay_bear, prob_stay_bear}};
    }

    void step(PriceState& state, double dt) override {
        double u = rng_.uniform();
        double cum_prob = 0;
        for (size_t j = 0; j < regimes_.size(); ++j) {
            cum_prob += transition_matrix_[state.regime][j];
            if (u < cum_prob) {
                state.regime = j;
                break;
            }
        }
        const auto& params = regimes_[state.regime];
        double dW = rng_.normal() * std::sqrt(dt);
        state.log_price += (params.drift - 0.5 * params.volatility * params.volatility) * dt +
                           params.volatility * dW;
        state.price = std::exp(state.log_price);
        state.volatility = params.volatility;
        state.time += dt;
    }
    std::string name() const override { return "RegimeSwitching"; }

private:
    std::vector<RegimeParams> regimes_;
    std::vector<std::vector<double>> transition_matrix_;
    RandomGenerator rng_;
};

class CorrelatedGBM {
public:
    CorrelatedGBM(const std::vector<double>& drifts, const std::vector<double>& volatilities,
                  const std::vector<std::vector<double>>& correlation, unsigned seed = 42)
        : drifts_(drifts), volatilities_(volatilities), rng_(seed), n_(drifts.size()) {
        cholesky_ = cholesky_decomposition(correlation);
    }

    std::vector<std::vector<double>> generate_paths(const std::vector<double>& initial_prices,
                                                    double dt, int steps) {
        std::vector<std::vector<double>> paths(n_);
        std::vector<double> log_prices(n_);
        for (size_t i = 0; i < n_; ++i) {
            paths[i].reserve(steps + 1);
            log_prices[i] = std::log(initial_prices[i]);
            paths[i].push_back(initial_prices[i]);
        }
        double sqrt_dt = std::sqrt(dt);
        for (int t = 0; t < steps; ++t) {
            std::vector<double> z(n_), corr_z(n_, 0);
            for (size_t i = 0; i < n_; ++i)
                z[i] = rng_.normal();
            for (size_t i = 0; i < n_; ++i)
                for (size_t j = 0; j <= i; ++j)
                    corr_z[i] += cholesky_[i][j] * z[j];
            for (size_t i = 0; i < n_; ++i) {
                log_prices[i] += (drifts_[i] - 0.5 * volatilities_[i] * volatilities_[i]) * dt +
                                 volatilities_[i] * sqrt_dt * corr_z[i];
                paths[i].push_back(std::exp(log_prices[i]));
            }
        }
        return paths;
    }

private:
    std::vector<std::vector<double>>
    cholesky_decomposition(const std::vector<std::vector<double>>& A) {
        size_t n = A.size();
        std::vector<std::vector<double>> L(n, std::vector<double>(n, 0));
        for (size_t i = 0; i < n; ++i) {
            for (size_t j = 0; j <= i; ++j) {
                double sum = 0;
                for (size_t k = 0; k < j; ++k)
                    sum += L[i][k] * L[j][k];
                if (i == j)
                    L[i][j] = std::sqrt(std::max(A[i][i] - sum, 1e-10));
                else
                    L[i][j] = (A[i][j] - sum) / L[j][j];
            }
        }
        return L;
    }
    std::vector<double> drifts_, volatilities_;
    std::vector<std::vector<double>> cholesky_;
    RandomGenerator rng_;
    size_t n_;
};

enum class ProcessType { GBM, HESTON, JUMP_DIFFUSION, REGIME_SWITCHING };

inline std::unique_ptr<IPriceProcess> create_process(ProcessType type, double drift = 0.05,
                                                     double volatility = 0.20, unsigned seed = 42) {
    switch (type) {
    case ProcessType::GBM:
        return std::make_unique<GBMProcess>(drift, volatility, seed);
    case ProcessType::HESTON: {
        HestonProcess::Params p;
        p.drift = drift;
        p.theta = volatility * volatility;
        return std::make_unique<HestonProcess>(p, seed);
    }
    case ProcessType::JUMP_DIFFUSION: {
        JumpDiffusionProcess::Params p;
        p.drift = drift;
        p.volatility = volatility;
        return std::make_unique<JumpDiffusionProcess>(p, seed);
    }
    case ProcessType::REGIME_SWITCHING:
        return std::make_unique<RegimeSwitchingProcess>(
            drift + 0.10, volatility * 0.8, drift - 0.10, volatility * 1.5, 0.98, 0.95, seed);
    }
    return nullptr;
}

} // namespace trading::simulation
#endif
