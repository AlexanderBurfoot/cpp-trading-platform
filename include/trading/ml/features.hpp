#pragma once
#ifndef TRADING_ML_FEATURES_HPP
#define TRADING_ML_FEATURES_HPP

#include <vector>
#include <string>
#include <cmath>
#include <algorithm>

namespace trading::ml {

struct Feature {
    std::string name;
    double value = 0;
    bool is_valid = true;
};

struct FeatureVector {
    std::vector<Feature> features;
    int64_t timestamp = 0;
    void add(const std::string& n, double v, bool valid = true) {
        features.push_back({n, v, valid});
    }
    double get(const std::string& n) const {
        for (const auto& f : features)
            if (f.name == n) return f.value;
        return 0;
    }
    std::vector<double> to_vector() const {
        std::vector<double> v;
        for (const auto& f : features)
            v.push_back(f.is_valid ? f.value : 0);
        return v;
    }
    size_t size() const { return features.size(); }
};

struct PriceBar {
    int64_t timestamp = 0;
    double open = 0, high = 0, low = 0, close = 0, volume = 0;
};

class TechnicalFeatures {
public:
    static double sma(const std::vector<double>& p, int n) {
        if (p.size() < size_t(n)) return 0;
        double s = 0;
        for (size_t i = p.size() - n; i < p.size(); ++i)
            s += p[i];
        return s / n;
    }
    static double ema(const std::vector<double>& p, int n) {
        if (p.empty()) return 0;
        double m = 2.0 / (n + 1), e = p[0];
        for (size_t i = 1; i < p.size(); ++i)
            e = (p[i] - e) * m + e;
        return e;
    }
    static double rsi(const std::vector<double>& p, int n = 14) {
        if (p.size() < size_t(n + 1)) return 50;
        double ag = 0, al = 0;
        for (int i = 1; i <= n; ++i) {
            double c = p[i] - p[i - 1];
            if (c > 0)
                ag += c;
            else
                al -= c;
        }
        ag /= n;
        al /= n;
        for (size_t i = n + 1; i < p.size(); ++i) {
            double c = p[i] - p[i - 1];
            if (c > 0) {
                ag = (ag * (n - 1) + c) / n;
                al = al * (n - 1) / n;
            } else {
                ag = ag * (n - 1) / n;
                al = (al * (n - 1) - c) / n;
            }
        }
        if (al == 0) return 100;
        return 100 - 100 / (1 + ag / al);
    }
    struct BollingerBands {
        double upper = 0, middle = 0, lower = 0, percent_b = 0, bandwidth = 0;
    };
    static BollingerBands bollinger(const std::vector<double>& p, int n = 20, double ns = 2.0) {
        BollingerBands r;
        if (p.size() < size_t(n)) return r;
        r.middle = sma(p, n);
        double sq = 0;
        for (size_t i = p.size() - n; i < p.size(); ++i) {
            double d = p[i] - r.middle;
            sq += d * d;
        }
        double s = std::sqrt(sq / n);
        r.upper = r.middle + ns * s;
        r.lower = r.middle - ns * s;
        r.percent_b = (r.upper != r.lower) ? (p.back() - r.lower) / (r.upper - r.lower) : 0.5;
        r.bandwidth = (r.middle > 0) ? (r.upper - r.lower) / r.middle : 0;
        return r;
    }
    static double atr(const std::vector<PriceBar>& b, int n = 14) {
        if (b.size() < size_t(n + 1)) return 0;
        std::vector<double> tr;
        for (size_t i = 1; i < b.size(); ++i) {
            double hl = b[i].high - b[i].low, hc = std::abs(b[i].high - b[i - 1].close),
                   lc = std::abs(b[i].low - b[i - 1].close);
            tr.push_back(std::max({hl, hc, lc}));
        }
        return ema(tr, n);
    }
    struct Stochastic {
        double k = 0, d = 0;
    };
    static Stochastic stochastic(const std::vector<PriceBar>& b, int k = 14, int d = 3) {
        Stochastic r;
        if (b.size() < size_t(k)) return r;
        double h = b[b.size() - k].high, l = b[b.size() - k].low;
        for (size_t i = b.size() - k; i < b.size(); ++i) {
            h = std::max(h, b[i].high);
            l = std::min(l, b[i].low);
        }
        r.k = (h != l) ? 100 * (b.back().close - l) / (h - l) : 50;
        std::vector<double> kv;
        for (size_t e = k; e <= b.size(); ++e) {
            double hh = b[e - k].high, ll = b[e - k].low;
            for (size_t i = e - k; i < e; ++i) {
                hh = std::max(hh, b[i].high);
                ll = std::min(ll, b[i].low);
            }
            kv.push_back((hh != ll) ? 100 * (b[e - 1].close - ll) / (hh - ll) : 50);
        }
        r.d = sma(kv, d);
        return r;
    }
    static double mfi(const std::vector<PriceBar>& b, int n = 14) {
        if (b.size() < size_t(n + 1)) return 50;
        double pos = 0, neg = 0;
        for (size_t i = b.size() - n; i < b.size(); ++i) {
            double t = (b[i].high + b[i].low + b[i].close) / 3,
                   pt = (b[i - 1].high + b[i - 1].low + b[i - 1].close) / 3, mf = t * b[i].volume;
            if (t > pt)
                pos += mf;
            else
                neg += mf;
        }
        if (neg == 0) return 100;
        return 100 - 100 / (1 + pos / neg);
    }
};

class StatisticalFeatures {
public:
    static std::vector<double> returns(const std::vector<double>& p, bool log = true) {
        std::vector<double> r;
        for (size_t i = 1; i < p.size(); ++i)
            r.push_back(log ? std::log(p[i] / p[i - 1]) : (p[i] - p[i - 1]) / p[i - 1]);
        return r;
    }
    static double rolling_mean(const std::vector<double>& d, int w) {
        if (d.size() < size_t(w)) return 0;
        double s = 0;
        for (size_t i = d.size() - w; i < d.size(); ++i)
            s += d[i];
        return s / w;
    }
    static double rolling_std(const std::vector<double>& d, int w) {
        if (d.size() < size_t(w)) return 0;
        double m = rolling_mean(d, w), sq = 0;
        for (size_t i = d.size() - w; i < d.size(); ++i) {
            double df = d[i] - m;
            sq += df * df;
        }
        return std::sqrt(sq / (w - 1));
    }
};

class FeatureGenerator {
public:
    FeatureVector generate(const std::vector<PriceBar>& bars) {
        FeatureVector fv;
        if (bars.empty()) return fv;
        fv.timestamp = bars.back().timestamp;
        std::vector<double> closes;
        for (const auto& b : bars)
            closes.push_back(b.close);
        fv.add("price", closes.back());
        fv.add("sma_5", TechnicalFeatures::sma(closes, 5));
        fv.add("sma_20", TechnicalFeatures::sma(closes, 20));
        fv.add("rsi_14", TechnicalFeatures::rsi(closes, 14));
        auto bb = TechnicalFeatures::bollinger(closes);
        fv.add("bb_pctb", bb.percent_b);
        fv.add("atr_14", TechnicalFeatures::atr(bars, 14));
        auto rets = StatisticalFeatures::returns(closes);
        if (!rets.empty()) {
            fv.add("return_1d", rets.back());
            fv.add("volatility_20", StatisticalFeatures::rolling_std(rets, 20));
        }
        return fv;
    }
};

class FeatureNormalizer {
public:
    enum class Method { ZSCORE, MINMAX };
    void fit(const std::vector<std::vector<double>>& data) {
        if (data.empty() || data[0].empty()) return;
        size_t n = data[0].size();
        means_.resize(n, 0);
        stds_.resize(n, 1);
        mins_.resize(n, 0);
        maxs_.resize(n, 1);
        for (size_t f = 0; f < n; ++f) {
            std::vector<double> vals;
            for (const auto& r : data)
                if (f < r.size()) vals.push_back(r[f]);
            if (vals.empty()) continue;
            double sum = 0;
            for (double v : vals)
                sum += v;
            means_[f] = sum / vals.size();
            double sq = 0;
            for (double v : vals)
                sq += (v - means_[f]) * (v - means_[f]);
            stds_[f] = std::sqrt(sq / vals.size());
            if (stds_[f] == 0) stds_[f] = 1;
            mins_[f] = *std::min_element(vals.begin(), vals.end());
            maxs_[f] = *std::max_element(vals.begin(), vals.end());
            if (maxs_[f] == mins_[f]) maxs_[f] = mins_[f] + 1;
        }
        fitted_ = true;
    }
    std::vector<double> transform(const std::vector<double>& f, Method m = Method::ZSCORE) const {
        if (!fitted_) return f;
        std::vector<double> norm(f.size());
        for (size_t i = 0; i < f.size(); ++i)
            norm[i] = (m == Method::ZSCORE) ? (f[i] - means_[i]) / stds_[i]
                                            : (f[i] - mins_[i]) / (maxs_[i] - mins_[i]);
        return norm;
    }
    bool is_fitted() const { return fitted_; }

private:
    std::vector<double> means_, stds_, mins_, maxs_;
    bool fitted_ = false;
};

} // namespace trading::ml
#endif
