#include "regression.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>
#include <utility>

namespace desmic {
namespace {

constexpr double kInfinity = std::numeric_limits<double>::infinity();

double sumOfSquares(const std::vector<double>& r) {
    double sum = 0;
    for (double v : r) sum += v * v;
    return std::isfinite(sum) ? sum : kInfinity;
}

// Solves a x = b for a symmetric matrix. Returns false if it's singular.
bool solve(std::vector<std::vector<double>> a, std::vector<double> b, std::vector<double>& x) {
    const std::size_t n = b.size();
    for (std::size_t i = 0; i < n; ++i) {
        std::size_t pivot = i;
        for (std::size_t k = i + 1; k < n; ++k)
            if (std::fabs(a[k][i]) > std::fabs(a[pivot][i])) pivot = k;
        if (!(std::fabs(a[pivot][i]) > 0)) return false;
        std::swap(a[i], a[pivot]);
        std::swap(b[i], b[pivot]);
        for (std::size_t k = i + 1; k < n; ++k) {
            const double f = a[k][i] / a[i][i];
            for (std::size_t j = i; j < n; ++j) a[k][j] -= f * a[i][j];
            b[k] -= f * b[i];
        }
    }
    x.assign(n, 0);
    for (std::size_t i = n; i-- > 0;) {
        double sum = b[i];
        for (std::size_t j = i + 1; j < n; ++j) sum -= a[i][j] * x[j];
        x[i] = sum / a[i][i];
        if (!std::isfinite(x[i])) return false;
    }
    return true;
}

// Levenberg-Marquardt
Fit descend(const Residuals& residuals, std::vector<double> p, int iterations) {
    const std::size_t n = p.size();
    std::vector<double> r, high, low, step;
    residuals(p, r);
    double error = sumOfSquares(r), damping = 1e-3;
    if (error == kInfinity) return {p, error, false};
    std::vector<std::vector<double>> jacobian(n);
    for (int iteration = 0; iteration < iterations && error > 0; ++iteration) {
        for (std::size_t j = 0; j < n; ++j) {
            const double h = 1e-5 * std::max(std::fabs(p[j]), 1e-2);
            std::vector<double> moved = p;
            moved[j] = p[j] + h;
            residuals(moved, high);
            moved[j] = p[j] - h;
            residuals(moved, low);
            jacobian[j].resize(r.size());
            for (std::size_t i = 0; i < r.size(); ++i) {
                const double d = (high[i] - low[i]) / (2 * h);
                jacobian[j][i] = std::isfinite(d) ? d : 0;
            }
        }
        std::vector<std::vector<double>> normal(n, std::vector<double>(n));
        std::vector<double> gradient(n);
        for (std::size_t j = 0; j < n; ++j) {
            for (std::size_t k = 0; k <= j; ++k) {
                double sum = 0;
                for (std::size_t i = 0; i < r.size(); ++i) sum += jacobian[j][i] * jacobian[k][i];
                normal[j][k] = normal[k][j] = sum;
            }
            for (std::size_t i = 0; i < r.size(); ++i) gradient[j] -= jacobian[j][i] * r[i];
        }
        bool better = false;
        double change = 0;
        for (int attempt = 0; attempt < 12 && !better; ++attempt) {
            auto damped = normal;
            for (std::size_t j = 0; j < n; ++j)
                damped[j][j] += damping * normal[j][j] + (normal[j][j] == 0 ? 1 : 0);
            if (solve(std::move(damped), gradient, step)) {
                std::vector<double> next = p;
                for (std::size_t j = 0; j < n; ++j) next[j] += step[j];
                residuals(next, high);
                const double nextError = sumOfSquares(high);
                if (nextError < error) {
                    change = (error - nextError) / error;
                    p = next, r = high, error = nextError, better = true;
                    damping = std::max(damping * 0.1, 1e-15);
                    break;
                }
            }
            damping *= 10;
        }
        if (!better || change < 1e-15) break;
    }
    return {p, error, true};
}

// Whether the residuals change in proportion to the parameters. Then there's just one
// minimum, so there's no need to look for others.
bool isLinear(const Residuals& residuals, std::size_t n) {
    std::vector<double> a(n), b(n), m(n), ra, rb, rm;
    for (std::size_t i = 0; i < n; ++i) {
        a[i] = 0.7 + 0.9 * double(i % 3), b[i] = 2.9 - 1.3 * double(i % 4);
        m[i] = 0.5 * (a[i] + b[i]);
    }
    residuals(a, ra), residuals(b, rb), residuals(m, rm);
    for (std::size_t i = 0; i < rm.size(); ++i) {
        const double scale = std::fabs(ra[i]) + std::fabs(rb[i]) + std::fabs(rm[i]);
        if (!(std::fabs(ra[i] + rb[i] - 2 * rm[i]) <= 1e-9 * scale)) return false;
    }
    return true;
}

} // namespace

Fit fit(const Residuals& residuals, std::size_t parameters, std::size_t cost) {
    Fit best = descend(residuals, std::vector<double>(parameters, 1), 200);
    if (best.found && (best.error == 0 || isLinear(residuals, parameters))) return best;
    // Other minimums may be better, so start from many places, always the same ones.
    std::mt19937 random(1);
    std::uniform_real_distribution<double> exponent(-2.5, 2.5);
    const std::size_t starts = std::clamp<std::size_t>(
        20000000 / (cost * (parameters + 1) * 60 + 1), 4, 60);
    std::vector<Fit> candidates;
    for (std::size_t i = 0; i < starts; ++i) {
        std::vector<double> p(parameters);
        for (double& v : p) {
            v = std::exp(exponent(random));
            if (random() % 3 == 0) v = -v;
        }
        // A few steps show which ones are worth finishing.
        Fit next = descend(residuals, std::move(p), 12);
        if (next.found) candidates.push_back(std::move(next));
    }
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const Fit& a, const Fit& b) { return a.error < b.error; });
    // Many end up in the same place, so skip those that are no better than the last.
    double last = -1;
    int finished = 0;
    for (const Fit& candidate : candidates) {
        if (finished == 4) break;
        if (last >= 0 && candidate.error < last * (1 + 1e-6)) continue;
        last = candidate.error;
        ++finished;
        const Fit next = descend(residuals, candidate.parameters, 200);
        if (next.found && (!best.found || next.error < best.error * (1 - 1e-9))) best = next;
    }
    return best;
}

} // namespace desmic
