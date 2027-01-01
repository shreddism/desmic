// Finds formulas for integrals and sums. Evaluating one takes a few operations, where adding
// up the integrand takes hundreds. What isn't recognized here is left to runLoop.
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <utility>

#include "compiler.h"

namespace desmic {
namespace {

constexpr int kNotPolynomial = -1;
constexpr int kMaxDegree = 31;      // for integrals of polynomials
constexpr int kMaxMomentDegree = 8; // for polynomials times something else
constexpr int kMaxCopies = 3000;    // nodes that one polynomial may turn into

// Positions between 0 and 1, and weights that add up to 1. With n of them, the weighted
// average of a polynomial is exact up to degree 2n - 1.
struct GaussRule {
    std::vector<std::pair<double, double>> points;
    explicit GaussRule(int n) {
        for (int i = 0; i < n; ++i) {
            double x = std::cos(std::numbers::pi * (i + 0.75) / (n + 0.5)), slope = 1;
            for (int pass = 0; pass < 10; ++pass) { // Newton's method on a Legendre polynomial
                double previous = 1, value = x;
                for (int k = 2; k <= n; ++k)
                    previous = std::exchange(value, ((2 * k - 1) * x * value - (k - 1) * previous) / k);
                slope = n * (x * value - previous) / (x * x - 1);
                if (n % 2 && i == n / 2) x = 0;
                else x -= value / slope;
            }
            points.emplace_back(0.5 * (1 - x), 1 / ((1 - x * x) * slope * slope));
        }
    }
};

const GaussRule& gaussRule(int n) {
    static const auto rules = [] {
        std::vector<GaussRule> all;
        for (int i = 1; i <= kMaxDegree / 2 + 1; ++i) all.emplace_back(i);
        return all;
    }();
    return rules[std::size_t(n) - 1];
}

} // namespace

// Works on one loop. "Fixed" means not depending on its variable.
class Compiler::IntegralSolver {
public:
    IntegralSolver(Compiler& c, Op op, int from, int to, int parameter)
        : c_(c), op_(op), from_(from), to_(to), t_(parameter),
          constantLimits_(c.isConstant(from) && c.isConstant(to)),
          openStart_(c.isConstant(from) && std::isinf(c.constantValue(from))),
          openEnd_(c.isConstant(to) && std::isinf(c.constantValue(to))) {}

    std::optional<int> run(int body) {
        if (op_ == Op::Product || (op_ == Op::Sum && !constantLimits_)) return {};
        if (op_ == Op::Integral && from_ == to_) return nothing();
        isNumber_ = constantLimits_ && !hasInputs(body);
        // Without a formula for all of it, a single number is best left in one piece.
        if (isNumber_ && op_ == Op::Sum) return {};
        return solve(body);
    }

private:
    struct Factor {
        int node;
        bool inverse;
    };
    // A power of an expression that's linear in t
    struct Power {
        int base = -1;
        double exponent = 0;
        bool odd = false, positiveOnly = false;
    };

    // The degree of a node as a polynomial in t, 0 if it's fixed.
    int degree(int node) {
        if (node < t_) return 0; // nothing can depend on something newer
        for (int i = t_ + int(degrees_.size()); i <= node; ++i) degrees_.push_back(findDegree(i));
        return degrees_[std::size_t(node - t_)];
    }
    int findDegree(int i) {
        if (i == t_) return 1;
        const Value& v = c_.nodes_[i];
        bool fixed = true;
        auto of = [&](int kid) { return kid < t_ ? 0 : degrees_[std::size_t(kid - t_)]; };
        c_.eachKid(v, true, [&](int kid) { fixed = fixed && of(kid) == 0; });
        if (fixed) return 0;
        const int a = of(v.a), b = v.b < 0 ? 0 : of(v.b);
        if (a == kNotPolynomial || b == kNotPolynomial) return kNotPolynomial;
        int result = kNotPolynomial;
        if (v.op == Op::Add || v.op == Op::Sub) result = std::max(a, b);
        else if (v.op == Op::Mul) result = a + b;
        else if (v.op == Op::Neg || (v.op == Op::Div && b == 0)) result = a;
        return result > kMaxDegree ? kNotPolynomial : result;
    }
    bool isFixed(int node) { return degree(node) == 0; }

    int at(int node, int t) { return c_.substitute(node, t_, t); }
    // Whether it depends on something other than t.
    bool hasInputs(int node) {
        const auto used = c_.nodesFor(node, false);
        return std::any_of(used.begin(), used.end(), [&](int i) {
            return i != t_ && isInput(c_.nodes_[i].op) && !c_.isConstant(i);
        });
    }
    int width() { return c_.minus(to_, from_); }
    // 0, but only where there are limits: ∫ 0 dt up to ln(x) is undefined for a negative x.
    int nothing() {
        auto isDefined = [&](int limit) { return c_.add(Op::Equal, limit, limit); };
        return c_.select(c_.both(isDefined(from_), isDefined(to_)), c_.constant(0), c_.undefined());
    }

    std::optional<int> solve(int body) {
        // Sums and products of sums could otherwise go on for very long.
        if (--budget_ < 0) return {};
        if (isFixed(body)) return ofConstant(body);
        if (op_ == Op::Integral && degree(body) > 0)
            if (const auto result = ofPolynomial(body)) return result;
        if (const auto result = byItself(body)) return result;
        const Value v = c_.nodes_[body];
        if (v.op == Op::Add || v.op == Op::Sub) {
            const auto a = solve(v.a), b = a ? solve(v.b) : a;
            if (!b) return {};
            return v.op == Op::Add ? c_.plus(*a, *b) : c_.minus(*a, *b);
        }
        return ofProduct(body);
    }

    std::optional<int> ofConstant(int body) {
        if (op_ == Op::Integral) {
            if (c_.isValue(body, 0)) return nothing();
            if (c_.isConstant(body) && std::isinf(c_.constantValue(body))) return {};
            // Anything else than 0 is too much for an infinite range.
            if (openStart_ || openEnd_)
                return c_.select(c_.add(Op::Equal, body, c_.constant(0)), nothing(), c_.undefined());
            return c_.times(body, width());
        }
        const double count = std::floor(c_.constantValue(to_) - c_.constantValue(from_) + 1e-9) + 1;
        if (!(count <= 1e6)) return {};
        return c_.times(body, c_.constant(std::max(count, 0.0)));
    }

    // A weighted sum of a few values is exact, and unlike the antiderivative doesn't need
    // the coefficients, nor lose precision when the limits are close together.
    std::optional<int> ofPolynomial(int body) {
        if (openStart_ || openEnd_) return {};
        if (isNumber_ && degree(body) <= kMaxMomentDegree) return aroundMiddle(body);
        const int count = degree(body) / 2 + 1;
        if (count * (body - t_ + 1) > kMaxCopies) return {};
        int sum = c_.constant(0);
        for (const auto& [position, weight] : gaussRule(count).points) {
            const int t = c_.plus(from_, c_.times(width(), c_.constant(position)));
            sum = c_.plus(sum, c_.times(at(body, t), c_.constant(weight)));
        }
        return c_.times(sum, width());
    }

    // The positions above are rounded, so that ∫ t^2 dt from 0 to 3 would be slightly less than 9, and
    // floor of it 8. With the derivatives in the middle, there's nothing to round in numbers like these.
    int aroundMiddle(int polynomial) {
        const int half = c_.times(width(), c_.constant(0.5)), middle = c_.plus(from_, half);
        const int last = degree(polynomial);
        int sum = c_.constant(0), power = half;
        double divisor = 0.5;
        for (int j = 0; j <= last; j += 2) { // the others cancel out
            if (j > 0) {
                polynomial = c_.derivative(c_.derivative(polynomial, t_), t_);
                power = c_.times(power, c_.times(half, half));
                divisor *= j * (j + 1);
            }
            sum = c_.plus(sum, c_.over(c_.times(at(polynomial, middle), power), c_.constant(divisor)));
        }
        return sum;
    }

    // Part of a larger expression that is just a number, like the integral in
    // ∫ x sin(t^2) dt = x ∫ sin(t^2) dt.
    std::optional<int> byItself(int body) {
        if (isNumber_ || !constantLimits_ || hasInputs(body)) return {};
        const double none[2] = {0, 0};
        const double value = runLoop(op_, c_.emit(body, {t_}), none, c_.constantValue(from_),
                                     c_.constantValue(to_));
        // The parts of a convergent integral can be divergent.
        if (!std::isfinite(value)) return {};
        return c_.constant(value);
    }

    // Collects what a product consists of, with everything fixed in the coefficient.
    bool addFactors(int node, bool inverse, int& coefficient, std::vector<Factor>& factors) {
        if (isFixed(node)) {
            coefficient = inverse ? c_.over(coefficient, node) : c_.times(coefficient, node);
            return true;
        }
        const Value v = c_.nodes_[node];
        const bool splits = (v.op == Op::Mul && (degree(node) < 0 || isFixed(v.a) || isFixed(v.b))) ||
                            v.op == Op::Div;
        if (splits)
            return addFactors(v.a, inverse, coefficient, factors) &&
                   addFactors(v.b, inverse != (v.op == Op::Div), coefficient, factors);
        if (v.op == Op::Neg) {
            coefficient = c_.add(Op::Neg, coefficient);
            return addFactors(v.a, inverse, coefficient, factors);
        }
        factors.push_back({node, inverse});
        return factors.size() <= 24;
    }

    // The product of all factors but some.
    int product(const std::vector<Factor>& factors, std::size_t skip1 = SIZE_MAX,
                std::size_t skip2 = SIZE_MAX) {
        int above = c_.constant(1), below = c_.constant(1);
        for (std::size_t i = 0; i < factors.size(); ++i) {
            if (i == skip1 || i == skip2) continue;
            int& side = factors[i].inverse ? below : above;
            side = c_.times(side, factors[i].node);
        }
        return c_.over(above, below);
    }

    std::optional<int> ofProduct(int body) {
        int coefficient = c_.constant(1);
        std::vector<Factor> factors;
        if (!addFactors(body, false, coefficient, factors)) return {};
        if (!c_.isValue(coefficient, 1)) {
            const auto rest = solve(product(factors));
            return rest ? std::optional(c_.times(coefficient, *rest)) : rest;
        }
        // The rest needs a formula, which only integrals have.
        if (op_ != Op::Integral) return {};

        int polynomial = c_.constant(1), exponent = c_.constant(0);
        std::vector<std::size_t> waves;
        bool isExponential = false, isKnown = true;
        for (std::size_t i = 0; i < factors.size(); ++i) {
            const auto [node, inverse] = factors[i];
            const Value v = c_.nodes_[node];
            if (v.op == Op::Exp || (v.op == Op::Pow && isFixed(v.a))) {
                const int power = v.op == Op::Exp ? v.a : c_.times(v.b, c_.add(Op::Ln, v.a));
                exponent = inverse ? c_.minus(exponent, power) : c_.plus(exponent, power);
                isExponential = true;
            } else if ((v.op == Op::Sin || v.op == Op::Cos) && !inverse) {
                waves.push_back(i);
            } else if (degree(node) > 0 && !inverse) {
                polynomial = c_.times(polynomial, node);
            } else if ((v.op == Op::Add || v.op == Op::Sub) && !inverse && factors.size() > 1) {
                // Multiply it out.
                const int others = product(factors, i);
                const auto a = solve(c_.times(others, v.a));
                const auto b = a ? solve(c_.times(others, v.b)) : a;
                if (!b) return {};
                return v.op == Op::Add ? c_.plus(*a, *b) : c_.minus(*a, *b);
            } else {
                isKnown = false;
            }
        }
        if (!isKnown) return ofPowers(factors);
        if (degree(polynomial) < 0 || degree(polynomial) > kMaxMomentDegree) return {};
        if (isExponential) {
            if (!waves.empty() || degree(exponent) != 1) return {};
            return openStart_ || openEnd_ ? ofOpenExponential(polynomial, exponent)
                                          : ofExponential(polynomial, exponent);
        }
        if (openStart_ || openEnd_ || waves.empty()) return {};
        if (waves.size() > 1) return ofWaves(factors, waves[0], waves[1]);
        const Value wave = c_.nodes_[factors[waves[0]].node];
        return degree(wave.a) == 1 ? ofWave(polynomial, wave) : std::optional<int>();
    }

    // Two sines or cosines multiplied are a sum of two others.
    std::optional<int> ofWaves(const std::vector<Factor>& factors, std::size_t i, std::size_t j) {
        Value a = c_.nodes_[factors[i].node], b = c_.nodes_[factors[j].node];
        if (a.op == Op::Cos && b.op == Op::Sin) std::swap(a, b);
        const Op kind = a.op == b.op ? Op::Cos : Op::Sin;
        const int others = product(factors, i, j);
        const int difference = a.a == b.a ? c_.constant(0) : c_.minus(a.a, b.a);
        const auto first = solve(c_.times(others, c_.add(kind, difference)));
        const auto second =
            first ? solve(c_.times(others, c_.add(kind, c_.plus(a.a, b.a)))) : first;
        if (!second) return {};
        const bool bothSines = b.op == Op::Sin;
        return c_.times(c_.constant(0.5),
                        bothSines ? c_.minus(*first, *second) : c_.plus(*first, *second));
    }

    // Calls f(j, c) with the coefficients of p(start + scale s) as a polynomial in s.
    template <class F> void eachCoefficient(int polynomial, int start, int scale, F f) {
        const int last = degree(polynomial);
        int power = c_.constant(1);
        double factorial = 1;
        for (int j = 0; j <= last; ++j) {
            if (j > 0) {
                polynomial = c_.derivative(polynomial, t_);
                power = c_.times(power, scale);
                factorial *= j;
            }
            const int value = c_.times(at(polynomial, start), c_.constant(1 / factorial));
            f(j, c_.times(value, power));
        }
    }

    int ofExponential(int polynomial, int exponent) {
        // Going from the end where the exponential is larger, it can only get smaller, so
        // there's no overflow unless the result is that large.
        const int slope = c_.derivative(exponent, t_);
        int start = from_, scale = width();
        if (!c_.isValue(at(exponent, from_), 0)) {
            const int grows = c_.add(Op::Less, c_.constant(0), c_.times(slope, width()));
            start = c_.select(grows, to_, from_);
            scale = c_.select(grows, c_.minus(from_, to_), width());
        }
        const int z = c_.times(slope, scale);
        int sum = c_.constant(0);
        eachCoefficient(polynomial, start, scale, [&](int j, int coefficient) {
            sum = c_.plus(sum, c_.times(coefficient, c_.add(Op::ExpMoment, z, -1, j)));
        });
        const int largest = c_.add(Op::Exp, at(exponent, start));
        return c_.times(c_.times(largest, sum), width());
    }

    // With one limit at infinity, where the exponential has to vanish.
    std::optional<int> ofOpenExponential(int polynomial, int exponent) {
        const double end = c_.constantValue(openEnd_ ? to_ : from_);
        if ((openStart_ && openEnd_) || (end > 0) != openEnd_) return {};
        const int slope = c_.derivative(exponent, t_), start = openEnd_ ? from_ : to_;
        const int decay = openEnd_ ? c_.minus(c_.constant(0), slope) : slope;
        const int last = degree(polynomial);
        int sum = c_.constant(0), power = decay;
        for (int j = 0; j <= last; ++j) {
            const int term = c_.over(at(polynomial, start), power);
            sum = openEnd_ || j % 2 == 0 ? c_.plus(sum, term) : c_.minus(sum, term);
            polynomial = c_.derivative(polynomial, t_);
            power = c_.times(power, decay);
        }
        const int result = c_.times(c_.add(Op::Exp, at(exponent, start)), sum);
        return c_.select(c_.add(Op::Less, c_.constant(0), decay), result, c_.undefined());
    }

    int ofWave(int polynomial, const Value& wave) {
        // Around the middle, where every other term cancels out.
        const int half = c_.times(width(), c_.constant(0.5)), middle = c_.plus(from_, half);
        const int z = c_.times(c_.derivative(wave.a, t_), half), angle = at(wave.a, middle);
        const Op other = wave.op == Op::Sin ? Op::Cos : Op::Sin;
        int sum = c_.constant(0);
        eachCoefficient(polynomial, middle, half, [&](int j, int coefficient) {
            const int term = c_.times(c_.times(coefficient, c_.add(j % 2 ? other : wave.op, angle)),
                                      c_.add(Op::TrigMoment, z, -1, j));
            const bool negative = j % 2 != 0 && wave.op == Op::Cos;
            sum = negative ? c_.minus(sum, term) : c_.plus(sum, term);
        });
        return c_.times(sum, width());
    }

    // Combines a factor into a power, if it's one of the same expression.
    bool addPower(int node, double sign, Power& p) {
        const Value v = c_.nodes_[node];
        int base = node;
        double exponent = 1;
        bool odd = true, positiveOnly = false;
        if (degree(node) > 1) {
            return v.op == Op::Mul && addPower(v.a, sign, p) && addPower(v.b, sign, p);
        } else if (degree(node) != 1) {
            base = v.a;
            switch (v.op) {
            case Op::Sqrt: exponent = 0.5, positiveOnly = true; break;
            case Op::Cbrt: exponent = 1.0 / 3; break;
            case Op::PowOdd: exponent = v.imm; break;
            case Op::PowEven: exponent = v.imm, odd = false; break;
            case Op::Pow:
                if (!c_.isConstant(v.b)) return false;
                exponent = c_.constantValue(v.b);
                positiveOnly = exponent != std::floor(exponent);
                odd = std::fmod(exponent, 2) != 0;
                break;
            default: return false;
            }
            if (degree(base) != 1) return false;
        }
        if (p.base >= 0 && p.base != base) return false;
        p.base = base;
        p.exponent += sign * exponent;
        p.odd = p.odd != odd;
        p.positiveOnly = p.positiveOnly || positiveOnly;
        return true;
    }

    std::optional<int> ofPowers(const std::vector<Factor>& factors) {
        if (openStart_ || openEnd_) return {};
        Power p;
        for (const Factor& f : factors)
            if (!addPower(f.node, f.inverse ? -1 : 1, p)) return {};
        const Op mean = p.positiveOnly ? Op::MeanPow : p.odd ? Op::MeanPowOdd : Op::MeanPowEven;
        const int result =
            c_.times(c_.add(mean, at(p.base, from_), at(p.base, to_), p.exponent), width());
        // Nothing is still nothing next to a pole, as in ∫ 1/sqrt(t) dt from 0 to 0.
        return c_.select(c_.add(Op::Equal, from_, to_), c_.constant(0), result);
    }

    Compiler& c_;
    Op op_;
    int from_, to_, t_;
    bool constantLimits_, openStart_, openEnd_; // open: at infinity
    bool isNumber_ = false;
    int budget_ = 100;
    std::vector<int> degrees_; // of the nodes from t_ on
};

std::optional<int> Compiler::solve(Op op, int from, int to, int body, int parameter) {
    // With a new variable, everything that depends on it is at the end of the graph. That
    // saves going through all of it for every step.
    const int t = this->parameter();
    const auto solved = IntegralSolver(*this, op, from, to, t).run(substitute(body, parameter, t));
    // Too large for a number, or not an integral at all, which is for the quadrature to say
    if (op == Op::Integral && solved && isConstant(*solved) && std::isinf(constantValue(*solved))) return {};
    return solved;
}

} // namespace desmic
