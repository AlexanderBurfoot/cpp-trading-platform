/**
 * @file test_portfolio.cpp
 * @brief Unit tests for portfolio construction and optimization
 */

#include <trading/portfolio/optimizer.hpp>
#include <trading/portfolio/rebalancer.hpp>
#include <trading/portfolio/allocation.hpp>

#include <iostream>
#include <cassert>
#include <cmath>
#include <iomanip>

using namespace trading;
using namespace trading::portfolio;

bool approx_equal(double a, double b, double tol = 0.01) {
    return std::abs(a - b) < tol;
}

bool weights_sum_to_one(const std::vector<double>& weights, double tol = 0.01) {
    double sum = 0;
    for (double w : weights)
        sum += w;
    return std::abs(sum - 1.0) < tol;
}

void test_matrix_operations() {
    std::cout << "Testing matrix operations..." << std::endl;

    MatrixOps::Matrix A = {{1, 2}, {3, 4}};
    MatrixOps::Vector x = {1, 2};
    auto Ax = MatrixOps::multiply(A, x);
    assert(approx_equal(Ax[0], 5));
    assert(approx_equal(Ax[1], 11));

    double dot = MatrixOps::dot({1, 2, 3}, {4, 5, 6});
    assert(approx_equal(dot, 32));

    MatrixOps::Matrix B = {{4, 2, 1}, {2, 5, 2}, {1, 2, 4}};
    auto Binv = MatrixOps::inverse(B);
    assert(Binv.size() == 3);

    std::cout << "  Matrix operations passed!" << std::endl;
}

void test_minimum_variance() {
    std::cout << "Testing minimum variance optimization..." << std::endl;

    MeanVarianceOptimizer optimizer;

    std::vector<double> returns = {0.10, 0.08, 0.06};
    std::vector<std::vector<double>> cov = {
        {0.04, 0.01, 0.005}, {0.01, 0.0225, 0.003}, {0.005, 0.003, 0.01}};

    optimizer.set_returns(returns);
    optimizer.set_covariance(cov);

    auto result = optimizer.minimum_variance();

    assert(result.success);
    assert(result.weights.size() == 3);
    assert(weights_sum_to_one(result.weights));

    std::cout << "  Weights: ";
    for (double w : result.weights)
        std::cout << std::fixed << std::setprecision(3) << w << " ";
    std::cout << "\n  Vol: " << result.volatility * 100 << "%" << std::endl;
    std::cout << "  Minimum variance passed!" << std::endl;
}

void test_maximum_sharpe() {
    std::cout << "Testing maximum Sharpe ratio..." << std::endl;

    MeanVarianceOptimizer optimizer;

    std::vector<double> returns = {0.12, 0.08, 0.05};
    std::vector<std::vector<double>> cov = {
        {0.0625, 0.015, 0.01}, {0.015, 0.04, 0.008}, {0.01, 0.008, 0.0225}};

    optimizer.set_returns(returns);
    optimizer.set_covariance(cov);
    optimizer.set_risk_free_rate(0.02);

    auto result = optimizer.maximum_sharpe();

    assert(result.success);
    assert(weights_sum_to_one(result.weights));
    assert(result.sharpe_ratio > 0);

    std::cout << "  Sharpe: " << result.sharpe_ratio << std::endl;
    std::cout << "  Maximum Sharpe passed!" << std::endl;
}

void test_efficient_frontier() {
    std::cout << "Testing efficient frontier..." << std::endl;

    MeanVarianceOptimizer optimizer;

    std::vector<double> returns = {0.12, 0.08, 0.05};
    std::vector<std::vector<double>> cov = {
        {0.0625, 0.015, 0.01}, {0.015, 0.04, 0.008}, {0.01, 0.008, 0.0225}};

    optimizer.set_returns(returns);
    optimizer.set_covariance(cov);

    auto frontier = optimizer.efficient_frontier(10);
    assert(frontier.size() >= 5);

    std::cout << "  Generated " << frontier.size() << " frontier points" << std::endl;
    std::cout << "  Efficient frontier passed!" << std::endl;
}

void test_constrained_optimization() {
    std::cout << "Testing constrained optimization..." << std::endl;

    MeanVarianceOptimizer optimizer;

    std::vector<double> returns = {0.15, 0.10, 0.08, 0.05};
    std::vector<std::vector<double>> cov = {{0.09, 0.02, 0.01, 0.005},
                                            {0.02, 0.04, 0.01, 0.003},
                                            {0.01, 0.01, 0.0225, 0.002},
                                            {0.005, 0.003, 0.002, 0.01}};

    optimizer.set_returns(returns);
    optimizer.set_covariance(cov);

    PortfolioConstraints constraints;
    constraints.min_weight = 0.05;
    constraints.max_weight = 0.40;

    auto result = optimizer.optimize_constrained(constraints);

    assert(result.success);
    assert(weights_sum_to_one(result.weights));

    for (double w : result.weights) {
        assert(w >= constraints.min_weight - 0.01);
        assert(w <= constraints.max_weight + 0.01);
    }

    std::cout << "  Constrained optimization passed!" << std::endl;
}

void test_risk_parity() {
    std::cout << "Testing risk parity..." << std::endl;

    RiskParityOptimizer optimizer;

    std::vector<std::vector<double>> cov = {
        {0.04, 0.01, 0.005}, {0.01, 0.0225, 0.003}, {0.005, 0.003, 0.01}};

    optimizer.set_covariance(cov);
    auto result = optimizer.optimize();

    assert(result.success);
    assert(weights_sum_to_one(result.weights));
    assert(result.risk_contributions.size() == 3);

    double avg_rc = 1.0 / 3.0;
    for (double rc : result.risk_contributions) {
        assert(std::abs(rc - avg_rc) < 0.05);
    }

    std::cout << "  Risk parity passed!" << std::endl;
}

void test_black_litterman() {
    std::cout << "Testing Black-Litterman..." << std::endl;

    BlackLittermanModel bl;

    std::vector<double> market_weights = {0.4, 0.35, 0.25};
    std::vector<std::vector<double>> cov = {
        {0.04, 0.01, 0.005}, {0.01, 0.0225, 0.003}, {0.005, 0.003, 0.01}};

    bl.set_market_weights(market_weights);
    bl.set_covariance(cov);

    auto eq_returns = bl.equilibrium_returns();
    assert(eq_returns.size() == 3);

    std::vector<double> view1 = {1, 0, 0};
    bl.add_view(view1, eq_returns[0] + 0.02, 0.5);

    auto post_returns = bl.posterior_returns();
    assert(post_returns[0] > eq_returns[0]);

    auto result = bl.optimize();
    assert(result.success);

    std::cout << "  Black-Litterman passed!" << std::endl;
}

void test_rebalancer() {
    std::cout << "Testing rebalancer..." << std::endl;

    Portfolio portfolio;
    portfolio.cash = 10000;

    Holding h1;
    h1.symbol = "SPY";
    h1.quantity = 100;
    h1.price = 450;
    Holding h2;
    h2.symbol = "TLT";
    h2.quantity = 150;
    h2.price = 100;
    Holding h3;
    h3.symbol = "GLD";
    h3.quantity = 50;
    h3.price = 180;

    portfolio.holdings = {h1, h2, h3};
    portfolio.recalculate();

    std::map<std::string, double> targets = {{"SPY", 0.50}, {"TLT", 0.30}, {"GLD", 0.18}};

    Rebalancer rebalancer;
    auto result = rebalancer.rebalance_to_targets(portfolio, targets);

    std::cout << "  Trades: " << result.trades.size() << std::endl;
    std::cout << "  Turnover: $" << result.total_turnover << std::endl;

    assert(result.trades.size() > 0);
    std::cout << "  Rebalancer passed!" << std::endl;
}

void test_strategic_allocations() {
    std::cout << "Testing strategic allocations..." << std::endl;

    auto conservative = StrategicAllocation::conservative();
    auto aggressive = StrategicAllocation::aggressive();

    double cons_eq = conservative.get_weight(AssetClass::EQUITY_US) +
                     conservative.get_weight(AssetClass::EQUITY_INTL_DEV);
    double agg_eq = aggressive.get_weight(AssetClass::EQUITY_US) +
                    aggressive.get_weight(AssetClass::EQUITY_INTL_DEV);

    assert(cons_eq < agg_eq);

    auto td_young = StrategicAllocation::target_date(35);
    auto td_old = StrategicAllocation::target_date(5);

    double young_eq = td_young.get_weight(AssetClass::EQUITY_US);
    double old_eq = td_old.get_weight(AssetClass::EQUITY_US);
    assert(young_eq > old_eq);

    std::cout << "  Strategic allocations passed!" << std::endl;
}

void test_tactical_allocation() {
    std::cout << "Testing tactical allocation..." << std::endl;

    TacticalAllocation tactical;
    auto base = StrategicAllocation::moderate();

    MarketSignals bullish;
    bullish.momentum_score = 0.7;
    bullish.volatility_regime = 0.3;

    auto adjusted = tactical.adjust_allocation(base, bullish, 0.10);

    double base_eq = base.get_weight(AssetClass::EQUITY_US);
    double adj_eq = adjusted.get_weight(AssetClass::EQUITY_US);
    assert(adj_eq >= base_eq);

    std::cout << "  Tactical allocation passed!" << std::endl;
}

void test_dynamic_allocation() {
    std::cout << "Testing dynamic allocation..." << std::endl;

    DynamicAllocation dynamic;

    auto cppi = dynamic.cppi(1000000, 0.80, 3.0);
    assert(cppi.floor == 800000);
    assert(cppi.risky_allocation > 0);

    [[maybe_unused]] double vol_alloc = dynamic.volatility_target_allocation(0.25, 0.15);
    assert(vol_alloc < 1.0);

    std::vector<double> uptrend(200);
    for (int i = 0; i < 200; ++i)
        uptrend[i] = 100 + i * 0.5;
    [[maybe_unused]] double trend_alloc = dynamic.trend_following_allocation(uptrend);
    assert(trend_alloc >= 0.75);

    std::map<AssetClass, double> vols = {{AssetClass::EQUITY_US, 0.16},
                                         {AssetClass::FIXED_INCOME_GOVT, 0.06}};
    auto rp = dynamic.risk_parity_allocation(vols);
    assert(rp[AssetClass::FIXED_INCOME_GOVT] > rp[AssetClass::EQUITY_US]);

    std::cout << "  Dynamic allocation passed!" << std::endl;
}

int main() {
    std::cout << "=== Portfolio Construction & Optimization Tests ===" << std::endl << std::endl;

    test_matrix_operations();
    test_minimum_variance();
    test_maximum_sharpe();
    test_efficient_frontier();
    test_constrained_optimization();
    test_risk_parity();
    test_black_litterman();
    test_rebalancer();
    test_strategic_allocations();
    test_tactical_allocation();
    test_dynamic_allocation();

    std::cout << std::endl << "All portfolio tests passed!" << std::endl;
    return 0;
}
