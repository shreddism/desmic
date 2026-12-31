#include "statistics.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace desmic {
namespace {

constexpr double kUndefined = std::numeric_limits<double>::quiet_NaN();
constexpr double kInfinity = std::numeric_limits<double>::infinity();
constexpr double kTiny = 1e-300;

// Not std::lgamma, which writes to a global variable, and there are several threads.
double lnGamma(double x) {
    if (!(x > 0)) return kUndefined;
    if (std::isinf(x)) return x;
    double product = 1;
    for (; x < 12; ++x) product *= x;
    const double f = 1 / (x * x);
    const double series =
        (1.0 / 12 -
         f * (1.0 / 360 -
              f * (1.0 / 1260 - f * (1.0 / 1680 - f * (1.0 / 1188 - f * 691 / 360360))))) /
        x;
    return (x - 0.5) * std::log(x) - x + 0.5 * std::log(2 * std::numbers::pi) + series -
           std::log(product);
}

// The part of the gamma function up to x, and the rest of it, both as fractions of the whole.
struct Parts {
    double lower, upper;
};
Parts gammaParts(double shape, double x) {
    if (!(shape > 0) || std::isnan(x)) return {kUndefined, kUndefined};
    if (x <= 0) return {0, 1};
    if (std::isinf(x)) return {1, 0};
    const double front = std::exp(shape * std::log(x) - x - lnGamma(shape));
    if (x < shape + 1) {
        double term = 1 / shape, sum = term;
        for (int n = 1; n < 100000 && term > 1e-17 * sum; ++n) sum += term *= x / (shape + n);
        return {front * sum, 1 - front * sum};
    }
    // Lentz's method for the continued fraction
    double b = x + 1 - shape, c = 1 / kTiny, d = 1 / b, h = d;
    for (int i = 1; i < 100000; ++i) {
        const double an = -i * (i - shape);
        b += 2;
        d = an * d + b;
        c = b + an / c;
        if (std::fabs(d) < kTiny) d = kTiny;
        if (std::fabs(c) < kTiny) c = kTiny;
        d = 1 / d;
        h *= d * c;
        if (std::fabs(d * c - 1) < 1e-16) break;
    }
    return {1 - front * h, front * h};
}

double betaFraction(double a, double b, double x) {
    double c = 1, d = 1 - (a + b) * x / (a + 1);
    if (std::fabs(d) < kTiny) d = kTiny;
    d = 1 / d;
    double h = d;
    for (int m = 1; m < 100000; ++m) {
        double change = 1;
        for (const double factor : {m * (b - m) * x / ((a + 2 * m - 1) * (a + 2 * m)),
                                    -(a + m) * (a + b + m) * x / ((a + 2 * m) * (a + 2 * m + 1))}) {
            d = 1 + factor * d;
            c = 1 + factor / c;
            if (std::fabs(d) < kTiny) d = kTiny;
            if (std::fabs(c) < kTiny) c = kTiny;
            d = 1 / d;
            h *= change = d * c;
        }
        if (std::fabs(change - 1) < 1e-16) break;
    }
    return h;
}

// The regularized incomplete beta function. `y` is 1 - x, which the caller knows more precisely.
double betaCdf(double a, double b, double x, double y) {
    if (x <= 0) return 0;
    if (y <= 0) return 1;
    const double front =
        std::exp(lnGamma(a + b) - lnGamma(a) - lnGamma(b) + a * std::log(x) + b * std::log(y));
    if (x < (a + 1) / (a + b + 2)) return front * betaFraction(a, b, x) / a;
    return 1 - front * betaFraction(b, a, y) / b;
}

double normalInverse(double p) {
    if (!(p >= 0 && p <= 1)) return kUndefined;
    if (p == 0 || p == 1) return p == 0 ? -kInfinity : kInfinity;
    // By symmetry, only the lower half, where small values are precise
    const double q = std::min(p, 1 - p), t = std::sqrt(-2 * std::log(q));
    double z = -(t - (2.515517 + 0.802853 * t + 0.010328 * t * t) /
                         (1 + 1.432788 * t + 0.189269 * t * t + 0.001308 * t * t * t));
    for (int i = 0; i < 4; ++i) { // Halley's method
        const double density = std::exp(-z * z / 2) / std::sqrt(2 * std::numbers::pi);
        if (density == 0) break;
        const double step = (0.5 * std::erfc(-z / std::numbers::sqrt2) - q) / density;
        z -= step / (1 + z * step / 2);
    }
    return p < 0.5 ? z : -z;
}

// Where a function that only gets larger reaches p, between two positions.
template <class F> double solve(F f, double p, double low, double high) {
    for (int i = 0; i < 200; ++i) {
        const double middle = low + (high - low) / 2;
        if (middle <= low || middle >= high) break;
        (f(middle) < p ? low : high) = middle;
    }
    return high;
}

double tCdf(double t, double dof) {
    if (std::isnan(t) || !(dof > 0)) return kUndefined;
    if (std::isinf(dof)) return 0.5 * std::erfc(-t / std::numbers::sqrt2);
    if (std::isinf(t)) return t < 0 ? 0 : 1;
    const double square = t * t, all = dof + square;
    const double tail = 0.5 * betaCdf(dof / 2, 0.5, dof / all, square / all);
    return t > 0 ? 1 - tail : tail;
}

double tInverse(double p, double dof) {
    if (!(p >= 0 && p <= 1) || !(dof > 0)) return kUndefined;
    if (p == 0 || p == 1) return p == 0 ? -kInfinity : kInfinity;
    if (p == 0.5) return 0;
    const double q = std::min(p, 1 - p);
    double low = -1;
    while (std::isfinite(low) && tCdf(low, dof) > q) low *= 2;
    const double t = solve([&](double v) { return tCdf(v, dof); }, q, low, 0);
    return p < 0.5 ? t : -t;
}

double gammaInverse(double shape, double p) {
    if (!(p >= 0 && p <= 1) || !(shape > 0)) return kUndefined;
    if (p == 0 || p == 1) return p == 0 ? 0 : kInfinity;
    double high = shape;
    while (std::isfinite(high) && gammaParts(shape, high).lower < p) high *= 2;
    return solve([&](double v) { return gammaParts(shape, v).lower; }, p, 0, high);
}

bool isCount(double n) { return n >= 0 && n == std::floor(n) && n < 1e15; }

// For whole numbers: the first where a cdf is at least p, apart from rounding errors
template <class F> double firstReaching(F cdf, double p, double low, double high) {
    if (cdf(low) >= p - 1e-14) return low;
    while (high - low > 1) {
        const double middle = std::floor(low + (high - low) / 2);
        (cdf(middle) >= p - 1e-14 ? high : low) = middle;
    }
    return high;
}

double binomialPdf(double k, double n, double p) {
    if (std::isnan(k) || !isCount(n) || !(p >= 0 && p <= 1)) return kUndefined;
    if (k != std::floor(k) || k < 0 || k > n) return 0;
    if (p == 0 || p == 1) return k == (p == 0 ? 0 : n);
    return std::exp(lnGamma(n + 1) - lnGamma(k + 1) - lnGamma(n - k + 1) + k * std::log(p) +
                    (n - k) * std::log1p(-p));
}
double binomialCdf(double k, double n, double p) {
    if (std::isnan(k) || !isCount(n) || !(p >= 0 && p <= 1)) return kUndefined;
    k = std::floor(k);
    if (k < 0) return 0;
    if (k >= n) return 1;
    return betaCdf(n - k, k + 1, 1 - p, p);
}
double binomialInverse(double q, double n, double p) {
    if (!(q >= 0 && q <= 1) || !isCount(n) || !(p >= 0 && p <= 1)) return kUndefined;
    return firstReaching([&](double k) { return binomialCdf(k, n, p); }, q, 0, n);
}

double poissonPdf(double k, double mean) {
    if (std::isnan(k) || !(mean >= 0) || std::isinf(mean)) return kUndefined;
    if (k != std::floor(k) || k < 0 || std::isinf(k)) return 0;
    if (mean == 0) return k == 0;
    return std::exp(k * std::log(mean) - mean - lnGamma(k + 1));
}
double poissonCdf(double k, double mean) {
    if (std::isnan(k) || !(mean >= 0) || std::isinf(mean)) return kUndefined;
    if (k < 0) return 0;
    return gammaParts(std::floor(k) + 1, mean).upper;
}
double poissonInverse(double q, double mean) {
    if (!(q >= 0 && q <= 1) || !(mean >= 0) || std::isinf(mean)) return kUndefined;
    if (q == 1) return mean == 0 ? 0 : kInfinity;
    double high = std::ceil(mean) + 1;
    while (poissonCdf(high, mean) < q - 1e-14) high *= 2;
    return firstReaching([&](double k) { return poissonCdf(k, mean); }, q, 0, high);
}

} // namespace

double statistic(Statistic which, double a, double b, double c) {
    switch (which) {
    case Statistic::LnGamma: return lnGamma(a);
    case Statistic::NormalCdf: return 0.5 * std::erfc(-a / std::numbers::sqrt2);
    case Statistic::NormalInverse: return normalInverse(a);
    case Statistic::GammaCdf: return gammaParts(a, b).lower;
    case Statistic::GammaUpper: return gammaParts(a, b).upper;
    case Statistic::GammaInverse: return gammaInverse(a, b);
    case Statistic::TCdf: return tCdf(a, b);
    case Statistic::TInverse: return tInverse(a, b);
    case Statistic::BinomialPdf: return binomialPdf(a, b, c);
    case Statistic::BinomialCdf: return binomialCdf(a, b, c);
    case Statistic::BinomialInverse: return binomialInverse(a, b, c);
    case Statistic::PoissonPdf: return poissonPdf(a, b);
    case Statistic::PoissonCdf: return poissonCdf(a, b);
    case Statistic::PoissonInverse: return poissonInverse(a, b);
    }
    return kUndefined;
}

} // namespace desmic
