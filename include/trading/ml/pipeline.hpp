#pragma once
#ifndef TRADING_ML_PIPELINE_HPP
#define TRADING_ML_PIPELINE_HPP

#include "features.hpp"
#include "models.hpp"
#include <vector>
#include <memory>
#include <cmath>

namespace trading::ml {

struct RegressionMetrics {
    double mse = 0, rmse = 0, mae = 0, r_squared = 0;
    int n_samples = 0;
};

class MetricsCalculator {
public:
    static RegressionMetrics regression(const std::vector<double>& yt,
                                        const std::vector<double>& yp) {
        RegressionMetrics m;
        if (yt.size() != yp.size() || yt.empty()) return m;
        m.n_samples = yt.size();
        double ym = 0;
        for (double y : yt)
            ym += y;
        ym /= yt.size();
        double ss_res = 0, ss_tot = 0, ae = 0;
        for (size_t i = 0; i < yt.size(); ++i) {
            double e = yp[i] - yt[i];
            m.mse += e * e;
            ae += std::abs(e);
            ss_res += e * e;
            ss_tot += (yt[i] - ym) * (yt[i] - ym);
        }
        m.mse /= yt.size();
        m.rmse = std::sqrt(m.mse);
        m.mae = ae / yt.size();
        m.r_squared = ss_tot > 0 ? 1 - (ss_res / ss_tot) : 0;
        return m;
    }
};

class DataSplitter {
public:
    struct Split {
        std::vector<size_t> train_indices, test_indices;
    };
    static Split train_test_split(size_t n, double test_ratio = 0.2) {
        Split s;
        size_t tr = size_t(n * (1 - test_ratio));
        for (size_t i = 0; i < tr; ++i)
            s.train_indices.push_back(i);
        for (size_t i = tr; i < n; ++i)
            s.test_indices.push_back(i);
        return s;
    }
    static std::vector<Split> time_series_cv(size_t n, int k = 5, size_t min_train = 100) {
        std::vector<Split> splits;
        size_t step = (n - min_train) / k;
        for (int i = 0; i < k; ++i) {
            Split s;
            size_t te = min_train + i * step, te_end = std::min(te + step, n);
            for (size_t j = 0; j < te; ++j)
                s.train_indices.push_back(j);
            for (size_t j = te; j < te_end; ++j)
                s.test_indices.push_back(j);
            if (!s.test_indices.empty()) splits.push_back(s);
        }
        return splits;
    }
    static std::vector<Split> walk_forward(size_t n, size_t tw, size_t tsw, size_t step = 0) {
        std::vector<Split> splits;
        if (step == 0) step = tsw;
        for (size_t st = 0; st + tw + tsw <= n; st += step) {
            Split s;
            for (size_t i = st; i < st + tw; ++i)
                s.train_indices.push_back(i);
            for (size_t i = st + tw; i < st + tw + tsw; ++i)
                s.test_indices.push_back(i);
            splits.push_back(s);
        }
        return splits;
    }
};

struct Signal {
    int64_t timestamp = 0;
    double value = 0, confidence = 0, strength = 0;
    int direction = 0;
    std::string model_name;
};

class SignalGenerator {
public:
    explicit SignalGenerator(std::shared_ptr<Model> m) : model_(m) {}
    void set_normalizer(const FeatureNormalizer& n) { normalizer_ = n; }
    void set_thresholds(double lt, double st) {
        long_th_ = lt;
        short_th_ = st;
    }
    Signal generate(const FeatureVector& fv) {
        Signal s;
        s.timestamp = fv.timestamp;
        s.model_name = model_ ? model_->name() : "unknown";
        if (!model_ || !model_->is_fitted()) return s;
        auto v = fv.to_vector();
        if (normalizer_.is_fitted()) v = normalizer_.transform(v);
        s.value = model_->predict(v);
        s.strength = std::abs(s.value);
        if (s.value > long_th_) {
            s.direction = 1;
            s.confidence = std::min(1.0, (s.value - long_th_) / std::abs(long_th_ + 0.01));
        } else if (s.value < short_th_) {
            s.direction = -1;
            s.confidence = std::min(1.0, (short_th_ - s.value) / std::abs(short_th_ + 0.01));
        }
        return s;
    }

private:
    std::shared_ptr<Model> model_;
    FeatureNormalizer normalizer_;
    double long_th_ = 0, short_th_ = 0;
};

class MLPipeline {
public:
    void set_model(std::shared_ptr<Model> m) { model_ = m; }
    void add_data(const std::vector<double>& f, double t) {
        X_.push_back(f);
        y_.push_back(t);
    }
    void clear_data() {
        X_.clear();
        y_.clear();
    }
    bool train(double test_ratio = 0.2) {
        if (!model_ || X_.empty()) return false;
        auto split = DataSplitter::train_test_split(X_.size(), test_ratio);
        std::vector<std::vector<double>> Xtr, Xte;
        std::vector<double> ytr, yte;
        for (size_t i : split.train_indices) {
            Xtr.push_back(X_[i]);
            ytr.push_back(y_[i]);
        }
        for (size_t i : split.test_indices) {
            Xte.push_back(X_[i]);
            yte.push_back(y_[i]);
        }
        normalizer_.fit(Xtr);
        for (auto& x : Xtr)
            x = normalizer_.transform(x);
        for (auto& x : Xte)
            x = normalizer_.transform(x);
        model_->fit(Xtr, ytr);
        auto yp = model_->predict_batch(Xte);
        train_metrics_ = MetricsCalculator::regression(yte, yp);
        return model_->is_fitted();
    }
    struct WalkForwardResult {
        std::vector<RegressionMetrics> fold_metrics;
        RegressionMetrics combined_metrics;
    };
    WalkForwardResult walk_forward(size_t tw, size_t tsw) {
        WalkForwardResult r;
        if (!model_ || X_.size() < tw + tsw) return r;
        auto splits = DataSplitter::walk_forward(X_.size(), tw, tsw);
        std::vector<double> all_pred, all_act;
        for (const auto& sp : splits) {
            std::vector<std::vector<double>> Xtr, Xte;
            std::vector<double> ytr, yte;
            for (size_t i : sp.train_indices) {
                Xtr.push_back(X_[i]);
                ytr.push_back(y_[i]);
            }
            for (size_t i : sp.test_indices) {
                Xte.push_back(X_[i]);
                yte.push_back(y_[i]);
            }
            FeatureNormalizer fn;
            fn.fit(Xtr);
            for (auto& x : Xtr)
                x = fn.transform(x);
            for (auto& x : Xte)
                x = fn.transform(x);
            model_->fit(Xtr, ytr);
            auto yp = model_->predict_batch(Xte);
            for (double p : yp)
                all_pred.push_back(p);
            for (double a : yte)
                all_act.push_back(a);
            r.fold_metrics.push_back(MetricsCalculator::regression(yte, yp));
        }
        r.combined_metrics = MetricsCalculator::regression(all_act, all_pred);
        return r;
    }
    const RegressionMetrics& train_metrics() const { return train_metrics_; }

private:
    std::shared_ptr<Model> model_;
    std::vector<std::vector<double>> X_;
    std::vector<double> y_;
    FeatureNormalizer normalizer_;
    RegressionMetrics train_metrics_;
};

class EnsembleSignalCombiner {
public:
    enum class Method { AVERAGE, WEIGHTED_AVERAGE, MAJORITY_VOTE };
    void add_signal(const Signal& s, double w = 1.0) {
        signals_.push_back(s);
        weights_.push_back(w);
    }
    void clear() {
        signals_.clear();
        weights_.clear();
    }
    Signal combine(Method m = Method::WEIGHTED_AVERAGE) {
        Signal r;
        if (signals_.empty()) return r;
        r.timestamp = signals_[0].timestamp;
        r.model_name = "Ensemble";
        if (m == Method::AVERAGE) {
            double s = 0;
            for (const auto& sg : signals_)
                s += sg.value;
            r.value = s / signals_.size();
        } else if (m == Method::WEIGHTED_AVERAGE) {
            double s = 0, ws = 0;
            for (size_t i = 0; i < signals_.size(); ++i) {
                s += signals_[i].value * weights_[i];
                ws += weights_[i];
            }
            r.value = ws > 0 ? s / ws : 0;
        } else {
            int v = 0;
            for (const auto& sg : signals_)
                v += sg.direction;
            r.direction = v > 0 ? 1 : v < 0 ? -1 : 0;
            r.value = r.direction;
        }
        r.direction = r.value > 0 ? 1 : r.value < 0 ? -1 : 0;
        r.strength = std::abs(r.value);
        return r;
    }

private:
    std::vector<Signal> signals_;
    std::vector<double> weights_;
};

} // namespace trading::ml
#endif
