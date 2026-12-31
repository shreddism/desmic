#include "ranges.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>
#include <vector>

namespace desmic {
namespace {

constexpr std::size_t kBlock = 64;
constexpr Range kUnknown{kNaN, kNaN};

// The basic operations always round in the same direction for larger values, so the results for
// the ends are never too small or large. Other functions can be off in their last digits.
Range rounded(double low, double high) {
    return {low - 1e-13 * std::fabs(low), high + 1e-13 * std::fabs(high)};
}

// Of a function that only gets larger, or only smaller, away from 0 on both sides, given the
// values at the ends and at 0.
Range awayFromZero(Range a, double atLow, double atHigh, double atZero) {
    if (!(a.low <= a.high)) return kUnknown;
    if (a.low < 0 && a.high > 0)
        return rounded(std::min({atLow, atHigh, atZero}), std::max({atLow, atHigh, atZero}));
    return rounded(std::min(atLow, atHigh), std::max(atLow, atHigh));
}

// Whether `at` or a multiple of `period` away from it is in the range, or nearly.
bool reaches(Range a, double at, double period) {
    return std::floor((a.high - at) / period + 1e-9) > std::floor((a.low - at) / period - 1e-9);
}

// Beyond this, a position within a period isn't precise enough.
bool isLarge(Range a) { return !(a.low > -1e6 && a.high < 1e6); }

Range waveRange(Range a, double atLow, double atHigh, double peak) {
    constexpr double kTurn = 2 * std::numbers::pi;
    if (isLarge(a)) return a.low <= a.high ? Range{-1, 1} : kUnknown;
    const Range ends = rounded(std::min(atLow, atHigh), std::max(atLow, atHigh));
    return {reaches(a, peak + kTurn / 2, kTurn) ? -1 : std::max(ends.low, -1.0),
            reaches(a, peak, kTurn) ? 1 : std::min(ends.high, 1.0)};
}

bool isKnown(Range a) { return a.low <= a.high; }

Range hull(double p, double q, double r, double s) {
    return {std::min(std::min(p, q), std::min(r, s)), std::max(std::max(p, q), std::max(r, s))};
}

Range add(Range a, Range b) { return {a.low + b.low, a.high + b.high}; }
Range subtract(Range a, Range b) { return {a.low - b.high, a.high - b.low}; }
Range multiply(Range a, Range b) {
    return hull(a.low * b.low, a.low * b.high, a.high * b.low, a.high * b.high);
}
Range square(Range a) {
    const double p = a.low * a.low, q = a.high * a.high;
    return {a.low <= 0 && a.high >= 0 ? 0 : std::min(p, q), std::max(p, q)};
}
Range divide(Range a, Range b) {
    if (!(b.low > 0 || b.high < 0)) return kUnknown;
    return hull(a.low / b.low, a.low / b.high, a.high / b.low, a.high / b.high);
}
Range power(Range a, Range b) {
    if (!(a.low > 0 || (a.low == 0 && b.low > 0)) || !isKnown(b)) return kUnknown;
    const Range r = hull(std::pow(a.low, b.low), std::pow(a.low, b.high),
                         std::pow(a.high, b.low), std::pow(a.high, b.high));
    return rounded(r.low, r.high);
}
Range least(Range a, Range b) {
    if (!isKnown(a) || !isKnown(b)) return kUnknown;
    return {std::min(a.low, b.low), std::min(a.high, b.high)};
}
Range most(Range a, Range b) {
    if (!isKnown(a) || !isKnown(b)) return kUnknown;
    return {std::max(a.low, b.low), std::max(a.high, b.high)};
}
Range negative(Range a) { return {-a.high, -a.low}; }
Range absolute(Range a) {
    if (a.low < 0 && a.high > 0) return {0, std::max(-a.low, a.high)};
    return a.low >= 0 ? a : negative(a);
}

// Conditions have a result even for undefined values, so it's always 0 or 1.
Range less(Range a, Range b) { return {double(a.high < b.low), double(!(a.low >= b.high))}; }
Range lessEqual(Range a, Range b) { return {double(a.high <= b.low), double(!(a.low > b.high))}; }
Range equal(Range a, Range b) {
    const bool always = a.low == b.low && a.high == b.high && a.low == a.high;
    return {double(always), double(!(a.high < b.low || a.low > b.high))};
}
Range select(Range condition, Range a, Range b) {
    if (condition.low > 0 || condition.high < 0) return a;
    if (condition.low == 0 && condition.high == 0) return b;
    if (!isKnown(a) || !isKnown(b)) return kUnknown;
    return {std::min(a.low, b.low), std::max(a.high, b.high)};
}

} // namespace

bool hasRange(Op op) {
    switch (op) {
    case Op::Mod: case Op::Atan2: case Op::Gcd: case Op::Lcm: case Op::Choose: case Op::Permute:
    case Op::Factorial: case Op::Digamma: case Op::ExpMoment: case Op::TrigMoment: case Op::MeanPow:
    case Op::MeanPowOdd: case Op::MeanPowEven: case Op::Statistic:
        return false;
    default: return !isLoop(op);
    }
}

void rangesOf(const Program& program, const Range* x, const Range* y, Range* out, std::size_t n) {
    rangesOf(program, x, y, nullptr, out, n);
}

void rangesOf(const Program& program, const Range* x, const Range* y, const Range* z, Range* out,
              std::size_t total) {
    // For each register, those for the lower ends and then those for the upper ones
    const std::size_t block = std::clamp<std::size_t>(32768 / program.registers, 4, kBlock);
    thread_local std::vector<double> memory;
    if (memory.size() < 2 * block * program.registers) memory.resize(2 * block * program.registers);
    auto lows = [&](std::size_t reg) { return memory.data() + 2 * block * reg; };
    auto highs = [&](std::size_t reg) { return lows(reg) + block; };
    for (const Program::Constant& c : program.constants)
        std::fill_n(lows(c.reg), 2 * block, std::isfinite(c.value) ? c.value : kNaN);

    for (std::size_t at = 0; at < total; at += block) {
        const std::size_t n = std::min(block, total - at);
        for (std::size_t k = 0; k < n; ++k) {
            lows(0)[k] = x[at + k].low, highs(0)[k] = x[at + k].high;
            lows(1)[k] = y[at + k].low, highs(1)[k] = y[at + k].high;
            if (z) lows(2)[k] = z[at + k].low, highs(2)[k] = z[at + k].high;
        }
        for (const Instr& i : program.code) {
            const double *aLow = lows(i.a), *aHigh = highs(i.a);
            const double *bLow = lows(i.b), *bHigh = highs(i.b);
            const double *cLow = lows(i.c), *cHigh = highs(i.c);
            double *low = lows(i.dst), *high = highs(i.dst);
            // The result may take the place of an operand.
            auto put = [&](std::size_t k, Range r) {
                // Infinite values could become undefined later on.
                const bool known = r.low >= -1e300 && r.high <= 1e300;
                low[k] = known ? r.low : kNaN;
                high[k] = known ? r.high : kNaN;
            };
            auto unary = [&](auto f) {
                for (std::size_t k = 0; k < n; ++k) put(k, f(Range{aLow[k], aHigh[k]}));
            };
            auto binary = [&](auto f) {
                for (std::size_t k = 0; k < n; ++k)
                    put(k, f(Range{aLow[k], aHigh[k]}, Range{bLow[k], bHigh[k]}));
            };
            // With the function's values at both ends
            auto withEnds = [&](auto f) {
                double atLow[kBlock], atHigh[kBlock];
                applyOp(i.op, aLow, i.imm, atLow, n);
                applyOp(i.op, aHigh, i.imm, atHigh, n);
                for (std::size_t k = 0; k < n; ++k)
                    put(k, f(Range{aLow[k], aHigh[k]}, atLow[k], atHigh[k]));
            };
            switch (i.op) {
            case Op::Add: binary(add); break;
            case Op::Sub:
                if (i.a == i.b) unary([](Range a) { return Range{a.low - a.low, a.high - a.high}; });
                else binary(subtract);
                break;
            case Op::Mul:
                if (i.a == i.b) unary(square);
                else binary(multiply);
                break;
            case Op::Div: binary(divide); break;
            case Op::Pow: binary(power); break;
            case Op::Min: binary(least); break;
            case Op::Max: binary(most); break;
            case Op::Less: binary(less); break;
            case Op::LessEqual: binary(lessEqual); break;
            case Op::Equal: binary(equal); break;
            case Op::Select:
                for (std::size_t k = 0; k < n; ++k)
                    put(k, select({aLow[k], aHigh[k]}, {bLow[k], bHigh[k]}, {cLow[k], cHigh[k]}));
                break;
            case Op::Neg: unary(negative); break;
            case Op::Abs: unary(absolute); break;
            case Op::Sin:
                withEnds([](Range a, double p, double q) {
                    return waveRange(a, p, q, std::numbers::pi / 2);
                });
                break;
            case Op::Cos:
                withEnds([](Range a, double p, double q) { return waveRange(a, p, q, 0); });
                break;
            case Op::Tan:
                withEnds([](Range a, double p, double q) {
                    const bool pole = reaches(a, std::numbers::pi / 2, std::numbers::pi);
                    return isLarge(a) || pole ? kUnknown : rounded(p, q);
                });
                break;
            case Op::PowOdd:
                withEnds([&](Range a, double p, double q) {
                    if (i.imm >= 0) return rounded(p, q);
                    return a.low > 0 || a.high < 0 ? rounded(q, p) : kUnknown;
                });
                break;
            case Op::PowEven:
                withEnds([&](Range a, double p, double q) {
                    if (i.imm < 0 && a.low <= 0 && a.high >= 0) return kUnknown;
                    return awayFromZero(a, p, q, 0);
                });
                break;
            case Op::Cosh:
                withEnds([](Range a, double p, double q) { return awayFromZero(a, p, q, 1); });
                break;
            case Op::Acos:
                withEnds([](Range, double p, double q) { return rounded(q, p); });
                break;
            // The rest never decrease. Where the ends are undefined, so is this.
            case Op::Sign: case Op::Floor: case Op::Ceil: case Op::Round: case Op::Sqrt:
                withEnds([](Range, double p, double q) { return Range{p, q}; });
                break;
            case Op::Cbrt: case Op::Exp: case Op::Ln: case Op::Log10: case Op::Asin: case Op::Atan:
            case Op::Sinh: case Op::Tanh: case Op::Asinh: case Op::Acosh: case Op::Atanh:
            case Op::Erf:
                withEnds([](Range, double p, double q) { return rounded(p, q); });
                break;
            default:
                for (std::size_t k = 0; k < n; ++k) put(k, kUnknown);
            }
        }
        for (std::size_t k = 0; k < n; ++k)
            out[at + k] = {lows(program.result)[k], highs(program.result)[k]};
    }
}

} // namespace desmic
