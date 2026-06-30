/**
 * @file test_ml.cpp
 * @brief Unit tests for machine learning module
 */

#include <trading/ml/features.hpp>
#include <trading/ml/models.hpp>
#include <trading/ml/pipeline.hpp>
#include <iostream>
#include <cassert>
#include <cmath>
#include <random>

using namespace trading::ml;

void test_technical_features() {
    std::cout << "Testing technical features..." << std::endl;
    std::vector<double> p = {100, 102, 101, 103, 105, 104, 106, 108, 107, 109,
                             110, 108, 109, 111, 112, 110, 111, 113, 114, 115};
    assert(TechnicalFeatures::sma(p, 5) > 0);
    double rsi = TechnicalFeatures::rsi(p, 14);
    assert(rsi >= 0 && rsi <= 100);
    auto bb = TechnicalFeatures::bollinger(p, 20);
    assert(bb.upper >= bb.middle && bb.middle >= bb.lower);
    std::cout << "  Technical features passed!" << std::endl;
}

void test_normalizer() {
    std::cout << "Testing normalizer..." << std::endl;
    std::vector<std::vector<double>> data = {{1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}};
    FeatureNormalizer n;
    n.fit(data);
    assert(n.is_fitted());
    auto norm = n.transform({3, 30});
    assert(norm.size() == 2);
    std::cout << "  Normalizer passed!" << std::endl;
}

void test_linear_regression() {
    std::cout << "Testing linear regression..." << std::endl;
    std::mt19937 rng(42);
    std::normal_distribution<double> noise(0, 0.1);
    std::vector<std::vector<double>> X;
    std::vector<double> y;
    for (int i = 0; i < 100; ++i) {
        double x1 = i / 10.0, x2 = (i % 10) / 10.0;
        X.push_back({x1, x2});
        y.push_back(2 * x1 + 3 * x2 + 1 + noise(rng));
    }
    LinearRegression lr(0.01);
    lr.fit(X, y);
    assert(lr.is_fitted());
    assert(std::abs(lr.coefficients()[0] - 2) < 0.5);
    std::cout << "  Linear regression passed!" << std::endl;
}

void test_logistic_regression() {
    std::cout << "Testing logistic regression..." << std::endl;
    std::mt19937 rng(42);
    std::normal_distribution<double> noise(0, 0.5);
    std::vector<std::vector<double>> X;
    std::vector<double> y;
    for (int i = 0; i < 100; ++i) {
        double x1 = noise(rng), x2 = noise(rng);
        X.push_back({x1, x2});
        y.push_back(x1 + x2 > 0 ? 1.0 : 0.0);
    }
    LogisticRegression lr(0.1, 500);
    lr.fit(X, y);
    assert(lr.is_fitted());
    assert(lr.predict_proba({1, 1}) > 0.5);
    std::cout << "  Logistic regression passed!" << std::endl;
}

void test_decision_tree() {
    std::cout << "Testing decision tree..." << std::endl;
    std::vector<std::vector<double>> X;
    std::vector<double> y;
    for (int i = 0; i < 100; ++i) {
        double x1 = i / 100.0;
        X.push_back({x1, x1 * 2});
        y.push_back(x1 > 0.5 ? 1.0 : 0.0);
    }
    DecisionTreeRegressor tree(3);
    tree.fit(X, y);
    assert(tree.is_fitted());
    assert(tree.predict({0.7, 1.4}) > tree.predict({0.3, 0.6}));
    std::cout << "  Decision tree passed!" << std::endl;
}

void test_random_forest() {
    std::cout << "Testing random forest..." << std::endl;
    std::mt19937 rng(42);
    std::normal_distribution<double> noise(0, 0.1);
    std::vector<std::vector<double>> X;
    std::vector<double> y;
    for (int i = 0; i < 100; ++i) {
        double x1 = i / 25.0, x2 = (i % 10) / 10.0;
        X.push_back({x1, x2});
        y.push_back(x1 * x1 + x2 + noise(rng));
    }
    RandomForestRegressor rf(3, 3, 0.8, 42);
    rf.fit(X, y);
    assert(rf.is_fitted());
    assert(rf.n_estimators() == 3);
    std::cout << "  Random forest passed!" << std::endl;
}

void test_online_sgd() {
    std::cout << "Testing online SGD..." << std::endl;
    OnlineSGD sgd(2, 0.01);
    for (int i = 0; i < 500; ++i) {
        double x1 = (i % 50) / 50.0, x2 = (i % 10) / 10.0;
        sgd.partial_fit({x1, x2}, 2 * x1 + 3 * x2 + 1);
    }
    assert(sgd.is_fitted());
    std::cout << "  Online SGD passed!" << std::endl;
}

void test_metrics() {
    std::cout << "Testing metrics..." << std::endl;
    std::vector<double> yt = {1.0, 2.0, 3.0, 4.0, 5.0};
    std::vector<double> yp = {1.1, 2.1, 2.9, 4.2, 4.8};
    auto m = MetricsCalculator::regression(yt, yp);
    assert(m.mse < 0.1);
    assert(m.r_squared > 0.95);
    std::cout << "  Metrics passed!" << std::endl;
}

void test_data_splitter() {
    std::cout << "Testing data splitter..." << std::endl;
    auto split = DataSplitter::train_test_split(100, 0.2);
    assert(split.train_indices.size() == 80);
    auto cv = DataSplitter::time_series_cv(500, 5, 100);
    assert(cv.size() == 5);
    auto wf = DataSplitter::walk_forward(500, 200, 50);
    assert(wf.size() >= 5);
    std::cout << "  Data splitter passed!" << std::endl;
}

void test_pipeline() {
    std::cout << "Testing ML pipeline..." << std::endl;
    MLPipeline pipe;
    pipe.set_model(std::make_shared<LinearRegression>(0.01));
    std::mt19937 rng(42);
    std::normal_distribution<double> noise(0, 0.1);
    for (int i = 0; i < 200; ++i) {
        double x1 = i / 50.0, x2 = (i % 20) / 20.0;
        pipe.add_data({x1, x2}, 2 * x1 + 3 * x2 + 1 + noise(rng));
    }
    assert(pipe.train(0.2));
    std::cout << "  R-squared: " << pipe.train_metrics().r_squared << std::endl;
    std::cout << "  ML pipeline passed!" << std::endl;
}

void test_signal_generator() {
    std::cout << "Testing signal generator..." << std::endl;
    auto model = std::make_shared<LinearRegression>(0.01);
    std::vector<std::vector<double>> X;
    std::vector<double> y;
    for (int i = 0; i < 100; ++i) {
        X.push_back({i / 100.0, i / 50.0});
        y.push_back(i > 50 ? 1.0 : -1.0);
    }
    model->fit(X, y);
    SignalGenerator sg(model);
    sg.set_thresholds(0.5, -0.5);
    FeatureVector fv;
    fv.add("f1", 0.8);
    fv.add("f2", 1.5);
    auto sig = sg.generate(fv);
    std::cout << "  Signal: " << sig.value << std::endl;
    std::cout << "  Signal generator passed!" << std::endl;
}

void test_ensemble() {
    std::cout << "Testing ensemble..." << std::endl;
    EnsembleSignalCombiner comb;
    Signal s1;
    s1.value = 1.0;
    s1.direction = 1;
    Signal s2;
    s2.value = 0.5;
    s2.direction = 1;
    Signal s3;
    s3.value = -0.2;
    s3.direction = -1;
    comb.add_signal(s1);
    comb.add_signal(s2);
    comb.add_signal(s3);
    auto vote = comb.combine(EnsembleSignalCombiner::Method::MAJORITY_VOTE);
    assert(vote.direction == 1);
    std::cout << "  Ensemble passed!" << std::endl;
}

void test_walk_forward() {
    std::cout << "Testing walk-forward..." << std::endl;
    MLPipeline pipe;
    pipe.set_model(std::make_shared<LinearRegression>(0.01));
    std::mt19937 rng(42);
    std::normal_distribution<double> noise(0, 0.05);
    for (int i = 0; i < 500; ++i) {
        double x = i / 100.0;
        pipe.add_data({x, x * x}, std::sin(x) + noise(rng));
    }
    auto r = pipe.walk_forward(200, 50);
    assert(r.fold_metrics.size() >= 5);
    std::cout << "  WF folds: " << r.fold_metrics.size() << std::endl;
    std::cout << "  Walk-forward passed!" << std::endl;
}

int main() {
    std::cout << "=== Machine Learning Module Tests ===" << std::endl << std::endl;
    test_technical_features();
    test_normalizer();
    test_linear_regression();
    test_logistic_regression();
    test_decision_tree();
    test_random_forest();
    test_online_sgd();
    test_metrics();
    test_data_splitter();
    test_pipeline();
    test_signal_generator();
    test_ensemble();
    test_walk_forward();
    std::cout << std::endl << "All ML tests passed!" << std::endl;
    return 0;
}
