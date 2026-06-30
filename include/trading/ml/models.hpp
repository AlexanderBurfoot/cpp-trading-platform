#pragma once
#ifndef TRADING_ML_MODELS_HPP
#define TRADING_ML_MODELS_HPP

#include "features.hpp"
#include <vector>
#include <cmath>
#include <algorithm>
#include <random>
#include <memory>
#include <numeric>

namespace trading::ml {

class Model {
public:
    virtual ~Model() = default;
    virtual void fit(const std::vector<std::vector<double>>& X, const std::vector<double>& y) = 0;
    virtual double predict(const std::vector<double>& x) const = 0;
    virtual std::vector<double> predict_batch(const std::vector<std::vector<double>>& X) const {
        std::vector<double> p;
        for (const auto& x : X)
            p.push_back(predict(x));
        return p;
    }
    virtual std::string name() const = 0;
    virtual bool is_fitted() const = 0;
};

class LinearRegression : public Model {
public:
    explicit LinearRegression(double reg = 0.0) : lambda_(reg) {}
    void fit(const std::vector<std::vector<double>>& X, const std::vector<double>& y) override {
        if (X.empty() || y.empty()) return;
        size_t n = X.size(), p = X[0].size() + 1;
        std::vector<std::vector<double>> Xa = X;
        for (auto& r : Xa)
            r.insert(r.begin(), 1.0);
        std::vector<std::vector<double>> XtX(p, std::vector<double>(p, 0));
        for (size_t i = 0; i < p; ++i)
            for (size_t j = 0; j < p; ++j)
                for (size_t k = 0; k < n; ++k)
                    XtX[i][j] += Xa[k][i] * Xa[k][j];
        for (size_t i = 0; i < p; ++i)
            XtX[i][i] += lambda_;
        std::vector<double> Xty(p, 0);
        for (size_t i = 0; i < p; ++i)
            for (size_t k = 0; k < n; ++k)
                Xty[i] += Xa[k][i] * y[k];
        auto coef = solve(XtX, Xty);
        intercept_ = coef[0];
        coefficients_.assign(coef.begin() + 1, coef.end());
        fitted_ = true;
    }
    double predict(const std::vector<double>& x) const override {
        if (!fitted_) return 0;
        double p = intercept_;
        for (size_t i = 0; i < std::min(x.size(), coefficients_.size()); ++i)
            p += coefficients_[i] * x[i];
        return p;
    }
    std::string name() const override { return "LinearRegression"; }
    bool is_fitted() const override { return fitted_; }
    const std::vector<double>& coefficients() const { return coefficients_; }

private:
    std::vector<double> solve(std::vector<std::vector<double>> A, std::vector<double> b) {
        size_t n = A.size();
        for (size_t i = 0; i < n; ++i) {
            size_t mx = i;
            for (size_t k = i + 1; k < n; ++k)
                if (std::abs(A[k][i]) > std::abs(A[mx][i])) mx = k;
            std::swap(A[i], A[mx]);
            std::swap(b[i], b[mx]);
            if (std::abs(A[i][i]) < 1e-10) continue;
            for (size_t k = i + 1; k < n; ++k) {
                double f = A[k][i] / A[i][i];
                for (size_t j = i; j < n; ++j)
                    A[k][j] -= f * A[i][j];
                b[k] -= f * b[i];
            }
        }
        std::vector<double> x(n, 0);
        for (int i = n - 1; i >= 0; --i) {
            x[i] = b[i];
            for (size_t j = i + 1; j < n; ++j)
                x[i] -= A[i][j] * x[j];
            if (std::abs(A[i][i]) > 1e-10) x[i] /= A[i][i];
        }
        return x;
    }
    std::vector<double> coefficients_;
    double intercept_ = 0, lambda_;
    bool fitted_ = false;
};

class LogisticRegression : public Model {
public:
    explicit LogisticRegression(double lr = 0.01, int iter = 1000, double reg = 0.01)
        : lr_(lr), lambda_(reg), max_iter_(iter) {}
    void fit(const std::vector<std::vector<double>>& X, const std::vector<double>& y) override {
        if (X.empty()) return;
        size_t n = X.size(), p = X[0].size();
        coefficients_.assign(p, 0);
        intercept_ = 0;
        for (int it = 0; it < max_iter_; ++it) {
            std::vector<double> grad(p, 0);
            double gi = 0;
            for (size_t i = 0; i < n; ++i) {
                double z = intercept_;
                for (size_t j = 0; j < p; ++j)
                    z += coefficients_[j] * X[i][j];
                double err = sigmoid(z) - y[i];
                gi += err;
                for (size_t j = 0; j < p; ++j)
                    grad[j] += err * X[i][j] + lambda_ * coefficients_[j];
            }
            intercept_ -= lr_ * gi / n;
            for (size_t j = 0; j < p; ++j)
                coefficients_[j] -= lr_ * grad[j] / n;
        }
        fitted_ = true;
    }
    double predict(const std::vector<double>& x) const override { return predict_proba(x); }
    double predict_proba(const std::vector<double>& x) const {
        double z = intercept_;
        for (size_t i = 0; i < std::min(x.size(), coefficients_.size()); ++i)
            z += coefficients_[i] * x[i];
        return sigmoid(z);
    }
    std::string name() const override { return "LogisticRegression"; }
    bool is_fitted() const override { return fitted_; }

private:
    static double sigmoid(double z) {
        return 1.0 / (1.0 + std::exp(-std::clamp(z, -500.0, 500.0)));
    }
    std::vector<double> coefficients_;
    double intercept_ = 0, lr_, lambda_;
    int max_iter_;
    bool fitted_ = false;
};

struct TreeNode {
    int feat = -1;
    double thresh = 0, value = 0;
    bool leaf = false;
    std::unique_ptr<TreeNode> left, right;
};

class DecisionTreeRegressor : public Model {
public:
    explicit DecisionTreeRegressor(int depth = 5, int min_split = 2, int min_leaf = 1)
        : max_depth_(depth), min_split_(min_split), min_leaf_(min_leaf) {}
    void fit(const std::vector<std::vector<double>>& X, const std::vector<double>& y) override {
        if (X.empty()) return;
        std::vector<size_t> idx(X.size());
        std::iota(idx.begin(), idx.end(), 0);
        root_ = build(X, y, idx, 0);
        fitted_ = true;
    }
    double predict(const std::vector<double>& x) const override {
        return fitted_ && root_ ? pred(root_.get(), x) : 0;
    }
    std::string name() const override { return "DecisionTreeRegressor"; }
    bool is_fitted() const override { return fitted_; }

private:
    std::unique_ptr<TreeNode> build(const std::vector<std::vector<double>>& X,
                                    const std::vector<double>& y, const std::vector<size_t>& idx,
                                    int depth) {
        auto node = std::make_unique<TreeNode>();
        if (depth >= max_depth_ || int(idx.size()) < min_split_) {
            node->leaf = true;
            node->value = mean(y, idx);
            return node;
        }
        int bf = -1;
        double bt = 0, bm = 1e18;
        for (size_t f = 0; f < X[0].size(); ++f) {
            std::vector<double> vals;
            for (size_t i : idx)
                vals.push_back(X[i][f]);
            std::sort(vals.begin(), vals.end());
            vals.erase(std::unique(vals.begin(), vals.end()), vals.end());
            for (size_t i = 0; i + 1 < vals.size(); ++i) {
                double th = (vals[i] + vals[i + 1]) / 2;
                std::vector<size_t> li, ri;
                for (size_t j : idx) {
                    if (X[j][f] <= th)
                        li.push_back(j);
                    else
                        ri.push_back(j);
                }
                if (int(li.size()) < min_leaf_ || int(ri.size()) < min_leaf_) continue;
                double m = wmse(y, li, ri);
                if (m < bm) {
                    bm = m;
                    bf = f;
                    bt = th;
                }
            }
        }
        if (bf < 0) {
            node->leaf = true;
            node->value = mean(y, idx);
            return node;
        }
        node->feat = bf;
        node->thresh = bt;
        std::vector<size_t> li, ri;
        for (size_t i : idx) {
            if (X[i][bf] <= bt)
                li.push_back(i);
            else
                ri.push_back(i);
        }
        node->left = build(X, y, li, depth + 1);
        node->right = build(X, y, ri, depth + 1);
        return node;
    }
    double pred(const TreeNode* n, const std::vector<double>& x) const {
        if (n->leaf) return n->value;
        return x[n->feat] <= n->thresh ? pred(n->left.get(), x) : pred(n->right.get(), x);
    }
    double mean(const std::vector<double>& y, const std::vector<size_t>& idx) const {
        double s = 0;
        for (size_t i : idx)
            s += y[i];
        return idx.empty() ? 0 : s / idx.size();
    }
    double mse(const std::vector<double>& y, const std::vector<size_t>& idx) const {
        double m = mean(y, idx), s = 0;
        for (size_t i : idx) {
            double d = y[i] - m;
            s += d * d;
        }
        return idx.empty() ? 0 : s / idx.size();
    }
    double wmse(const std::vector<double>& y, const std::vector<size_t>& l,
                const std::vector<size_t>& r) const {
        double n = l.size() + r.size();
        return (l.size() * mse(y, l) + r.size() * mse(y, r)) / n;
    }
    std::unique_ptr<TreeNode> root_;
    int max_depth_, min_split_, min_leaf_;
    bool fitted_ = false;
};

class RandomForestRegressor : public Model {
public:
    explicit RandomForestRegressor(int n = 10, int depth = 5, double mf = 0.8, unsigned seed = 42)
        : n_est_(n), depth_(depth), max_feat_(mf), rng_(seed) {}
    void fit(const std::vector<std::vector<double>>& X, const std::vector<double>& y) override {
        if (X.empty()) return;
        trees_.clear();
        feat_idx_.clear();
        size_t n = X.size(), p = X[0].size(), nf = std::max(size_t(1), size_t(p * max_feat_));
        for (int t = 0; t < n_est_; ++t) {
            std::vector<std::vector<double>> Xb;
            std::vector<double> yb;
            std::uniform_int_distribution<size_t> dist(0, n - 1);
            for (size_t i = 0; i < n; ++i) {
                size_t idx = dist(rng_);
                Xb.push_back(X[idx]);
                yb.push_back(y[idx]);
            }
            std::vector<size_t> all(p);
            std::iota(all.begin(), all.end(), 0);
            std::shuffle(all.begin(), all.end(), rng_);
            std::vector<size_t> sel(all.begin(), all.begin() + nf);
            feat_idx_.push_back(sel);
            std::vector<std::vector<double>> Xp;
            for (const auto& r : Xb) {
                std::vector<double> pr;
                for (size_t f : sel)
                    pr.push_back(r[f]);
                Xp.push_back(pr);
            }
            auto tree = std::make_unique<DecisionTreeRegressor>(depth_);
            tree->fit(Xp, yb);
            trees_.push_back(std::move(tree));
        }
        fitted_ = true;
    }
    double predict(const std::vector<double>& x) const override {
        if (!fitted_) return 0;
        double s = 0;
        for (size_t t = 0; t < trees_.size(); ++t) {
            std::vector<double> xp;
            for (size_t f : feat_idx_[t])
                xp.push_back(x[f]);
            s += trees_[t]->predict(xp);
        }
        return s / trees_.size();
    }
    std::string name() const override { return "RandomForestRegressor"; }
    bool is_fitted() const override { return fitted_; }
    int n_estimators() const { return trees_.size(); }

private:
    std::vector<std::unique_ptr<DecisionTreeRegressor>> trees_;
    std::vector<std::vector<size_t>> feat_idx_;
    int n_est_, depth_;
    double max_feat_;
    std::mt19937 rng_;
    bool fitted_ = false;
};

class OnlineSGD : public Model {
public:
    explicit OnlineSGD(size_t n, double lr = 0.01, double reg = 0.001) : lr_(lr), lambda_(reg) {
        weights_.assign(n, 0);
    }
    void fit(const std::vector<std::vector<double>>& X, const std::vector<double>& y) override {
        for (size_t i = 0; i < X.size(); ++i)
            partial_fit(X[i], y[i]);
    }
    void partial_fit(const std::vector<double>& x, double y) {
        double p = predict(x), err = p - y;
        for (size_t i = 0; i < std::min(x.size(), weights_.size()); ++i)
            weights_[i] -= lr_ * (err * x[i] + lambda_ * weights_[i]);
        bias_ -= lr_ * err;
        fitted_ = true;
    }
    double predict(const std::vector<double>& x) const override {
        double p = bias_;
        for (size_t i = 0; i < std::min(x.size(), weights_.size()); ++i)
            p += weights_[i] * x[i];
        return p;
    }
    std::string name() const override { return "OnlineSGD"; }
    bool is_fitted() const override { return fitted_; }

private:
    std::vector<double> weights_;
    double bias_ = 0, lr_, lambda_;
    bool fitted_ = false;
};

} // namespace trading::ml
#endif
