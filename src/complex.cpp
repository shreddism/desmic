// Complex numbers, as pairs of nodes for their real and imaginary parts. Everything else in the
// graph stays a calculation with real numbers.
#include "compiler.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace desmic {
namespace {

// What rounding may leave of an imaginary part that should be 0, relative to the real one
constexpr double kRounding = 1e-12;

} // namespace

class Compiler::ComplexMath {
public:
    struct Z {
        int re, im;
    };
    explicit ComplexMath(Compiler& c) : c_(c), zero_(c.constant(0)), one_{c.constant(1), zero_} {}

    Z from(Val v) const { return {v.x, v.y < 0 ? zero_ : v.y}; }
    bool isReal(Z a) const { return c_.isValue(a.im, 0); }

    Z negative(Z a) { return {negative(a.re), negative(a.im)}; }
    Z sum(Z a, Z b) { return {c_.plus(a.re, b.re), c_.plus(a.im, b.im)}; }
    Z difference(Z a, Z b) { return {c_.minus(a.re, b.re), c_.minus(a.im, b.im)}; }
    Z product(Z a, Z b) {
        // One at a time, as compilers differ in the order in which they evaluate arguments. That
        // would show in formulas for derivatives.
        const int xx = c_.times(a.re, b.re), yy = c_.times(a.im, b.im);
        const int xy = c_.times(a.re, b.im), yx = c_.times(a.im, b.re);
        return {c_.minus(xx, yy), c_.plus(xy, yx)};
    }
    Z quotient(Z a, Z b) {
        if (isReal(b)) return divided(a, b.re);
        return divided(product(a, {b.re, negative(b.im)}), squaredSize(b));
    }

    int size(Z a) {
        if (isReal(a)) return c_.add(Op::Abs, a.re);
        if (c_.isValue(a.re, 0)) return c_.add(Op::Abs, a.im);
        return c_.add(Op::Sqrt, squaredSize(a));
    }
    // From -π to π. Adding 0 turns -0 into 0, or else the angle of -1 could be -π.
    int angle(Z a) {
        return c_.add(Op::Atan2, c_.add(Op::Add, a.im, zero_), c_.add(Op::Add, a.re, zero_));
    }

    Z exp(Z a) { return polar(c_.add(Op::Exp, a.re), a.im); }
    Z ln(Z a) { return {c_.add(Op::Ln, size(a)), angle(a)}; }

    // The one to the right of the imaginary axis, or above 0
    Z sqrt(Z a) {
        const int isLeft = c_.compare("<", a.re, zero_);
        if (isReal(a))
            return {c_.select(isLeft, zero_, c_.add(Op::Sqrt, a.re)),
                    c_.select(isLeft, c_.add(Op::Sqrt, negative(a.re)), zero_)};
        // Without subtracting numbers that are almost the same
        const int large = c_.add(
            Op::Sqrt, c_.over(c_.plus(size(a), c_.add(Op::Abs, a.re)), c_.constant(2)));
        const int twice = c_.times(c_.constant(2), large);
        const int small = c_.select(c_.compare("=", twice, zero_), zero_, c_.over(a.im, twice));
        const int isBelow = c_.compare("<", a.im, zero_);
        // Not |small|, whose derivative would be 0 for negative numbers
        return {c_.select(isLeft, c_.select(isBelow, negative(small), small), large),
                c_.select(isLeft, c_.select(isBelow, negative(large), large), small)};
    }

    Z power(Z a, Z b) {
        if (isReal(b) && c_.isConstant(b.re)) {
            const double e = c_.constantValue(b.re);
            if (e == 0.5) return sqrt(a);
            if (e == std::floor(e) && std::fabs(e) <= 1024) { // without rounding, for i^2
                Z result = one_, square = a;
                for (int n = std::abs(int(e)); n; n >>= 1) {
                    if (n & 1) result = product(result, square);
                    if (n > 1) square = product(square, square);
                }
                return e < 0 ? quotient(one_, result) : result;
            }
        }
        if (isReal(a) && c_.isValue(a.re, std::numbers::e)) return exp(b);
        const int length = size(a), turned = angle(a);
        const int grown = c_.times(c_.add(Op::Pow, length, b.re),
                                   c_.add(Op::Exp, negative(c_.times(b.im, turned))));
        const int spun = isReal(b) ? zero_ : c_.times(b.im, c_.add(Op::Ln, length));
        return polar(grown, c_.plus(c_.times(b.re, turned), spun));
    }
    Z cbrt(Z a) {
        return polar(c_.add(Op::Cbrt, size(a)), c_.over(angle(a), c_.constant(3)));
    }

    Z sin(Z a) {
        return {c_.times(c_.add(Op::Sin, a.re), c_.add(Op::Cosh, a.im)),
                c_.times(c_.add(Op::Cos, a.re), c_.add(Op::Sinh, a.im))};
    }
    Z cos(Z a) {
        return {c_.times(c_.add(Op::Cos, a.re), c_.add(Op::Cosh, a.im)),
                negative(c_.times(c_.add(Op::Sin, a.re), c_.add(Op::Sinh, a.im)))};
    }
    Z tan(Z a) {
        const int two = c_.constant(2), x = c_.times(two, a.re), y = c_.times(two, a.im);
        return divided({c_.add(Op::Sin, x), c_.add(Op::Sinh, y)},
                       c_.add(Op::Add, c_.add(Op::Cos, x), c_.add(Op::Cosh, y)));
    }
    // sinh(z) = -i sin(iz), and the others likewise
    Z sinh(Z a) { return backward(sin(forward(a))); }
    Z cosh(Z a) { return cos(forward(a)); }
    Z tanh(Z a) { return backward(tan(forward(a))); }

    // Kahan's formulas, which stay accurate close to 1 and -1 and for large numbers
    Z asin(Z a) {
        const Z below = sqrt(difference(one_, a)), above = sqrt(sum(one_, a));
        return {c_.add(Op::Atan2, a.re, product(below, above).re),
                c_.add(Op::Asinh, product(conjugate(below), above).im)};
    }
    Z acos(Z a) {
        const Z below = sqrt(difference(one_, a)), above = sqrt(sum(one_, a));
        return {c_.times(c_.constant(2), c_.add(Op::Atan2, below.re, above.re)),
                c_.add(Op::Asinh, product(conjugate(above), below).im)};
    }
    Z acosh(Z a) {
        const Z below = sqrt(difference(a, one_)), above = sqrt(sum(a, one_));
        return {c_.add(Op::Asinh, product(conjugate(below), above).re),
                c_.times(c_.constant(2), c_.add(Op::Atan2, below.im, above.re))};
    }
    Z atanh(Z a) {
        return divided(difference(ln(sum(one_, a)), ln(difference(one_, a))), c_.constant(2));
    }
    Z asinh(Z a) { return backward(asin(forward(a))); }
    Z atan(Z a) { return backward(atanh(forward(a))); }

    Z apply(Op op, Z a) {
        switch (op) {
        case Op::Neg: return negative(a);
        case Op::Sqrt: return sqrt(a);
        case Op::Cbrt: return cbrt(a);
        case Op::Exp: return exp(a);
        case Op::Ln: return ln(a);
        case Op::Log10:
            return {c_.add(Op::Log10, size(a)),
                    c_.over(angle(a), c_.constant(std::numbers::ln10))};
        case Op::Sin: return sin(a);
        case Op::Cos: return cos(a);
        case Op::Tan: return tan(a);
        case Op::Asin: return asin(a);
        case Op::Acos: return acos(a);
        case Op::Atan: return atan(a);
        case Op::Sinh: return sinh(a);
        case Op::Cosh: return cosh(a);
        case Op::Tanh: return tanh(a);
        case Op::Asinh: return asinh(a);
        case Op::Acosh: return acosh(a);
        case Op::Atanh: return atanh(a);
        default: fail("This needs a real number");
        }
    }
    static bool knows(Op op) {
        switch (op) {
        case Op::Neg: case Op::Sqrt: case Op::Cbrt: case Op::Exp: case Op::Ln: case Op::Log10:
        case Op::Sin: case Op::Cos: case Op::Tan: case Op::Asin: case Op::Acos: case Op::Atan:
        case Op::Sinh: case Op::Cosh: case Op::Tanh: case Op::Asinh: case Op::Acosh:
        case Op::Atanh: return true;
        default: return false;
        }
    }

    Z polar(int length, int angle) {
        return {c_.times(length, c_.add(Op::Cos, angle)), c_.times(length, c_.add(Op::Sin, angle))};
    }

private:
    int negative(int a) { return c_.isValue(a, 0) ? zero_ : c_.add(Op::Neg, a); }
    Z conjugate(Z a) { return {a.re, negative(a.im)}; }
    int squaredSize(Z a) {
        const int x = c_.times(a.re, a.re), y = c_.times(a.im, a.im);
        return c_.plus(x, y);
    }
    Z divided(Z a, int by) { // 0/0 is undefined, in the real part
        return {c_.add(Op::Div, a.re, by), c_.over(a.im, by)};
    }
    Z forward(Z a) { return {negative(a.im), a.re}; }  // times i
    Z backward(Z a) { return {a.im, negative(a.re)}; } // times -i

    Compiler& c_;
    const int zero_;
    const Z one_;
};

// ---------------------------------------------------------------- values

Compiler::Val Compiler::complexVal(int re, int im, Val::Field field) {
    if (field == Val::Maybe && isConstant(re) && isConstant(im)) {
        const double size = std::fabs(constantValue(im));
        if (size == 0 || size <= kRounding * std::fabs(constantValue(re))) return re;
    }
    if (field != Val::Complex && isValue(im, 0)) return re;
    Val v(re, im);
    v.field = field;
    return v;
}

std::optional<int> Compiler::knownReal(Val v) const {
    if (!v.isComplex() || isValue(v.y, 0)) return v.x;
    const auto it = realParts_.find({v.x, v.y});
    return it == realParts_.end() ? std::nullopt : std::optional(it->second);
}

void Compiler::remember(Val v, std::optional<int> real) {
    if (real && v.isComplex()) realParts_.try_emplace({v.x, v.y}, *real);
}

int Compiler::realOf(Val v) {
    if (const auto known = knownReal(v)) return *known;
    if (isConstant(v.y) && isConstant(v.x)) {
        const double size = std::fabs(constantValue(v.y));
        if (size <= kRounding * std::fabs(constantValue(v.x))) return v.x;
    }
    if (isConstant(v.y)) {
        // Like sqrt(a), which is just undefined for some values of a slider
        if (v.field == Val::Maybe) return undefined();
        failType("This needs a real number");
    }
    // Where a curve crosses 0, there's still some rounding left of what was subtracted.
    const int part = add(Op::Mul, constant(kRounding), add(Op::Abs, v.x));
    const int most = add(Op::Add, part, constant(1e-14));
    return select(compare("<=", add(Op::Abs, v.y), most), v.x, undefined());
}

bool Compiler::holdsComplex(Val v) const {
    if (!v.isList()) return v.isComplex();
    const auto& list = lists_[std::size_t(v.list)];
    return std::any_of(list.begin(), list.end(), [](Val i) { return i.isComplex(); });
}

bool Compiler::isExplicit(Val v) const {
    if (!v.isList()) return v.field == Val::Complex;
    const auto& list = lists_[std::size_t(v.list)];
    return std::any_of(list.begin(), list.end(), [](Val i) { return i.field == Val::Complex; });
}

bool Compiler::standsForComplex(Val v) const {
    if (holdsComplex(v)) return true;
    if (complexSymbols_.empty()) return false;
    for (const Val& i : items(v))
        for (const int part : {i.x, i.y})
            if (part >= 0)
                for (const int node : nodesFor(part, true))
                    if (complexSymbols_.contains(node)) return true;
    return false;
}

Compiler::Val Compiler::asPoint(Val v) {
    if (v.isPoint()) return v;
    if (!v.isComplex()) return {number(v), constant(0)};
    return {v.x, v.y};
}

// ---------------------------------------------------------------- operations

// Whether the result can be complex for real numbers
bool Compiler::leavesReals(Op op, Val a, std::optional<Val> b) const {
    switch (op) {
    case Op::Sqrt: case Op::Cbrt: case Op::Ln: case Op::Log10: case Op::Asin: case Op::Acos:
    case Op::Acosh: case Op::Atanh: case Op::Pow: break;
    default: return false;
    }
    const double x = isConstant(a.x) ? constantValue(a.x) : kNaN;
    const double y = b && isConstant(b->x) ? constantValue(b->x) : kNaN;
    if (keep_ != Keep::Nothing) // To write out a derivative, sqrt(x) is right the way it is.
        return !std::isnan(x) && !(b && std::isnan(y)) && std::isnan(applyOp(op, x, y, 0, 0));
    return op != Op::Pow || !(x >= 0 || y == std::floor(y));
}

// Of real numbers. Where the usual function is defined, the result is the same.
Compiler::Val Compiler::beyondReals(Op op, int a, std::optional<int> b) {
    ComplexMath math(*this);
    const int zero = constant(0);
    int real;
    if (op == Op::Pow) {
        // x^(1/3) isn't the real root for negative numbers here.
        const bool root = isConstant(*b) && constantValue(*b) != 0.5;
        real = root ? add(Op::Pow, a, *b) : power(a, *b);
    } else if (op == Op::Cbrt) {
        real = select(compare("<", a, zero), undefined(), add(op, a));
    } else {
        real = add(op, a);
    }
    if (isConstant(real) && !std::isnan(constantValue(real))) return real;
    if (isConstant(a) && std::isnan(constantValue(a))) return real;
    const ComplexMath::Z z{a, zero};
    ComplexMath::Z result = op == Op::Pow ? math.power(z, {*b, zero}) : math.apply(op, z);
    if (op != Op::Sqrt) {
        const int defined = compare("=", real, real);
        result = {select(defined, real, result.re), select(defined, zero, result.im)};
    }
    const Val v = complexVal(result.re, result.im, Val::Maybe);
    remember(v, real);
    return v;
}

Compiler::Val Compiler::complexOperation(Op op, Val a, std::optional<Val> b) {
    if (!a.isComplex() && !(b && b->isComplex()))
        return beyondReals(op, a.x, b ? std::optional(b->x) : std::nullopt);
    ComplexMath math(*this);
    const auto field = std::max(a.field, b ? b->field : Val::Real);
    const ComplexMath::Z x = math.from(a), y = b ? math.from(*b) : x;
    const auto realA = knownReal(a), realB = b ? knownReal(*b) : std::nullopt;

    if (!b) {
        if (op == Op::Abs) return math.size(x);
        if (!ComplexMath::knows(op)) return operation(op, number(a), std::nullopt);
        if (math.isReal(x)) {
            const Val v = operation(op, x.re, std::nullopt);
            return complexVal(v.x, math.from(v).im, field);
        }
        const auto [re, im] = math.apply(op, x);
        const Val v = complexVal(re, im, field);
        if (op == Op::Neg && realA) remember(v, add(op, *realA));
        return v;
    }
    ComplexMath::Z result = x;
    switch (op) {
    case Op::Add: result = math.sum(x, y); break;
    case Op::Sub: result = math.difference(x, y); break;
    case Op::Mul: result = math.product(x, y); break;
    case Op::Div: result = math.quotient(x, y); break;
    case Op::Pow:
        if (math.isReal(x) && math.isReal(y)) {
            const Val v = operation(op, x.re, Val(y.re));
            return complexVal(v.x, math.from(v).im, field);
        }
        result = math.power(x, y);
        break;
    default: return operation(op, number(a), Val(number(*b)));
    }
    const Val v = complexVal(result.re, result.im, field);
    // sqrt(x) + 1 is real wherever sqrt(x) is, but the sum of two such things can be elsewhere too.
    if (op != Op::Pow && (!a.isComplex() || !b->isComplex()) && realA && realB)
        remember(v, add(op, *realA, *realB));
    return v;
}

Compiler::Val Compiler::complexPart(const std::string& name, Val v) {
    if (v.isPoint() || v.isObject()) failType("'" + name + "' needs a number");
    if (keep_ != Keep::Nothing && !isConstant(v)) fail("'" + name + "' can't be written out");
    ComplexMath math(*this);
    const ComplexMath::Z z = math.from(v);
    if (name == "real") return z.re;
    if (name == "imag") return z.im;
    if (name == "arg") return math.angle(z);
    if (!v.isComplex()) return v;
    const Val result = complexVal(z.re, isValue(z.im, 0) ? z.im : add(Op::Neg, z.im), v.field);
    remember(result, knownReal(v));
    return result;
}

int Compiler::complexEqual(Val a, Val b) {
    ComplexMath math(*this);
    const ComplexMath::Z x = math.from(a), y = math.from(b);
    return both(compare("=", x.re, y.re), compare("=", x.im, y.im));
}

// ---------------------------------------------------------------- loops and derivatives

Compiler::Val Compiler::complexLoop(Op op, int from, int to, Val body, int p) {
    std::optional<int> real;
    if (const auto known = knownReal(body)) {
        real = loop(op, from, to, *known, p);
        if (isConstant(*real) && !std::isnan(constantValue(*real)))
            return complexVal(*real, constant(0), body.field);
    }
    ComplexMath math(*this);
    ComplexMath::Z result = math.from(body);
    if (op == Op::Product)
        result = math.polar(loop(op, from, to, math.size(result), p),
                            loop(Op::Sum, from, to, math.angle(result), p));
    else
        result = {loop(op, from, to, result.re, p), loop(op, from, to, result.im, p)};
    if (real) {
        const int defined = compare("=", *real, *real);
        result = {select(defined, *real, result.re), select(defined, constant(0), result.im)};
    }
    const Val v = complexVal(result.re, result.im, body.field);
    remember(v, real);
    return v;
}

// The Wirtinger derivative of a function of p + iq, (∂/∂p - i ∂/∂q) / 2. For a function like z^2,
// that's the usual one.
Compiler::Val Compiler::complexDerivatives(Val of, int p, int q, int count) {
    return broadcast({of}, [&](const std::vector<Val>& v) -> Val {
        if (v[0].isObject() || v[0].isPoint()) failType("This has no derivative");
        ComplexMath math(*this);
        ComplexMath::Z z = math.from(v[0]);
        const int half = constant(0.5);
        for (int i = 0; i < count; ++i)
            z = {times(half, plus(derivative(z.re, p), derivative(z.im, q))),
                 times(half, minus(derivative(z.im, p), derivative(z.re, q)))};
        return complexVal(z.re, z.im, Val::Complex);
    });
}

Compiler::Val Compiler::substitute(Val in, int p, int q, Val value) {
    return broadcast({in, value}, [&](const std::vector<Val>& v) -> Val {
        ComplexMath math(*this);
        const ComplexMath::Z by = math.from(v[1]);
        auto put = [&](int node) { return substitute(substitute(node, p, by.re), q, by.im); };
        return complexVal(put(v[0].x), put(v[0].y), Val::Complex);
    });
}

} // namespace desmic
