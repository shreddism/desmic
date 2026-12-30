// sin, cos, tan, exp and ln for many values at once. The standard library takes them one at a time,
// so loops over its functions don't vectorize. These have no branches and no tables.
// Results are nearly as accurate: at most 1.3 units in the last place from the exact ones.
// They never exceed 1 where they shouldn't, as in sqrt(1 - sin(x)^2).
#pragma once
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

// Results may be written over the operands, which compilers have to be told is harmless.
#if defined(__clang__)
#define DESMIC_ELEMENTWISE _Pragma("clang loop vectorize(assume_safety)")
#elif defined(__GNUC__)
#define DESMIC_ELEMENTWISE _Pragma("GCC ivdep")
#elif defined(_MSC_VER)
#define DESMIC_ELEMENTWISE __pragma(loop(ivdep))
#else
#define DESMIC_ELEMENTWISE
#endif

// A loop with a function call left in it isn't vectorized, and these are long enough that
// compilers would rather not inline them. Inlining also makes them use AVX2 in functions that do.
// Everything here has to be, or single values could be calculated without it and differ.
#if defined(__GNUC__)
#define DESMIC_INLINE [[gnu::always_inline]] inline
#elif defined(_MSC_VER)
#define DESMIC_INLINE __forceinline
#else
#define DESMIC_INLINE inline
#endif

namespace desmic::vec {

// Nothing in these functions adds one product to another. Compilers may combine either of them
// with the addition, and wouldn't always choose the same one for single values as in loops.

// Adding this to a number that isn't too large rounds it to a whole one, and leaves that in the
// last bits.
constexpr double kRound = 0x1.8p52;
// Up to here, a multiple of the first part of pi/2 below is exact.
constexpr double kLimit = 1.6e6;

// A value that is more precise than a double, as high - rest. Subtracting the rest instead of
// adding it keeps the sign of -0, which 1/sin(x) depends on.
struct Pair {
    double high, rest;
    DESMIC_INLINE double value() const { return high - rest; }
};

struct Reduced {
    Pair sine, cosine;      // of the distance to the nearest multiple of pi/2
    std::uint64_t quadrant; // which multiple; only the last two bits mean something
};

DESMIC_INLINE Reduced reduce(double x) {
    const double shifted = x * 0x1.45f306dc9c883p-1 + kRound;
    const double n = shifted - kRound;
    // pi/2 in three parts. What rounding loses is kept in `low`, as close to a multiple of
    // pi/2 it's all that is left.
    const double first = x - n * 0x1.921fb544p+0;
    const double second = n * 0x1.0b4611a6p-34;
    const double rest = first - second;
    const double third = n * 0x1.3198a2e037073p-69 - ((first - rest) - second);
    const double r = rest - third;
    const double low = (rest - r) - third;

    // The polynomials of fdlibm, for -pi/4 to pi/4
    const double z = r * r, cube = z * r, half = 0.5 * z;
    const double s =
        8.33333333332248946124e-03 +
        z * (-1.98412698298579493134e-04 +
             z * (2.75573137070700676789e-06 +
                  z * (-2.50507602534068634195e-08 + z * 1.58969099521155010221e-10)));
    const double c =
        z * (4.16666666666666019037e-02 +
             z * (-1.38888888888741095749e-03 +
                  z * (2.48015872894767294178e-05 +
                       z * (-2.75573143513906633035e-07 +
                            z * (2.08757232129817482790e-09 + z * -1.13596475577881948265e-11)))));
    const double top = 1.0 - half;
    return {{r, (half * (low - cube * (s + s)) - low) - cube * -1.66666666666666324348e-01},
            {top, ((half - (1.0 - top)) + r * low) - z * c},
            std::bit_cast<std::uint64_t>(shifted)};
}

// a where the mask is all ones, b where it's zero
DESMIC_INLINE double choose(std::uint64_t mask, double a, double b) {
    return std::bit_cast<double>((std::bit_cast<std::uint64_t>(a) & mask) |
                                 (std::bit_cast<std::uint64_t>(b) & ~mask));
}
// For choose: all ones if the last bit is 0. The other way around, as 0 - (bits & 1), GCC makes
// a bool of the bit and doesn't vectorize the loop.
DESMIC_INLINE std::uint64_t ifEven(std::uint64_t bits) { return (bits & 1) - 1; }
// Changes the sign if the first bit is set
DESMIC_INLINE double flipSign(double v, std::uint64_t bits) {
    constexpr std::uint64_t kFirst = std::uint64_t{1} << 63;
    return std::bit_cast<double>(std::bit_cast<std::uint64_t>(v) ^ (bits & kFirst));
}

// sin(x + shift pi/2)
template <int shift>
struct Sine {
    DESMIC_INLINE double operator()(double x) const {
        const Reduced r = reduce(x);
        const std::uint64_t quadrant = r.quadrant + shift;
        const double v = choose(ifEven(quadrant), r.sine.value(), r.cosine.value());
        return flipSign(v, quadrant << 62);
    }
};

struct Tangent {
    DESMIC_INLINE double operator()(double x) const {
        const Reduced r = reduce(x);
        const std::uint64_t even = ifEven(r.quadrant);
        const Pair above{choose(even, r.sine.high, r.cosine.high),
                         choose(even, r.sine.rest, r.cosine.rest)};
        const Pair below{choose(even, r.cosine.high, r.sine.high),
                         choose(even, r.cosine.rest, r.sine.rest)};
        // Divide, then correct the quotient by how far it is off. Halves of the digits multiply
        // without rounding, with or without the processor's combined multiply and add.
        constexpr std::uint64_t kUpper = ~std::uint64_t{0x7ffffff};
        const double b = below.high, q = above.high / b;
        const double qh = choose(kUpper, q, 0.0), ql = q - qh;
        const double bh = choose(kUpper, b, 0.0), bl = b - bh;
        const double excess =
            (((qh * bh - above.high) + qh * bl) + ql * b) + (above.rest - q * below.rest);
        return flipSign(q - excess / below.value(), r.quadrant << 63);
    }
};

constexpr double kLn2 = 0x1.62e42fefa3p-1, kLn2Rest = 0x1.3de6af278ece6p-42;

struct Exp {
    // Up to here, neither the result nor the power of 2 in it is out of range.
    static constexpr double kUsual = 708;

    struct Parts {
        double value;   // to be multiplied by 2^k
        double shifted; // kRound + k
    };
    DESMIC_INLINE static Parts parts(double x) {
        const double shifted = x * 0x1.71547652b82fep+0 + kRound;
        const double k = shifted - kRound;
        const double high = x - k * kLn2, r = high - k * kLn2Rest;
        // (e^r - 1 - r) / r^2 for r up to ln(2)/2, with the smallest possible relative error
        const double p =
            0.5000000000000011 +
            r * (0.16666666666666413 +
                 r * (0.04166666666653027 +
                      r * (0.00833333333349466 +
                           r * (0.0013888888943599492 +
                                r * (0.0001984126950593185 +
                                     r * (2.480149313051002e-05 +
                                          r * (2.7557587125367454e-06 +
                                               r * (2.763023725147973e-07 +
                                                    r * 2.4999776355517622e-08))))))));
        const double sum = 1 + high;
        const double lost = (high - (sum - 1)) - k * kLn2Rest;
        return {sum + (lost + r * r * p), shifted};
    }
    DESMIC_INLINE double operator()(double x) const {
        const Parts p = parts(x);
        return std::bit_cast<double>(std::bit_cast<std::uint64_t>(p.value) +
                                     (std::bit_cast<std::uint64_t>(p.shifted) << 52));
    }
};

// Also for results that are 0, infinite or have fewer digits. The others are the same.
struct ExpAnywhere {
    DESMIC_INLINE double operator()(double x) const {
        x = x < -800 ? -800 : x;
        x = x > 800 ? 800 : x;
        const Exp::Parts p = Exp::parts(x);
        // The power of 2 in two halves, made positive to divide it
        const std::uint64_t all = (std::bit_cast<std::uint64_t>(p.shifted) + 2048) & 0xfff;
        const std::uint64_t half = all >> 1;
        return p.value * std::bit_cast<double>((half - 1) << 52) *
               std::bit_cast<double>((all - half - 1) << 52);
    }
};

struct Ln {
    // Zero, infinity and the tiniest numbers aren't.
    DESMIC_INLINE static bool usual(double x) {
        return !(x >= 0) || (x >= std::numeric_limits<double>::min() &&
                             x <= std::numeric_limits<double>::max());
    }
    DESMIC_INLINE double operator()(double x) const {
        // x = 2^k (1 + f), with 1 + f between sqrt(1/2) and sqrt(2)
        constexpr std::uint64_t kLowest = 0x3fe6a09e667f3bcd, kBias = std::uint64_t{2048} << 52;
        const std::uint64_t bits = std::bit_cast<std::uint64_t>(x);
        const std::uint64_t biased = bits - kLowest + kBias;
        const double k = std::bit_cast<double>(biased >> 52 | 0x4330000000000000) - (0x1p52 + 2048);
        const double f =
            std::bit_cast<double>(bits - (biased & 0xfff0000000000000) + kBias) - 1;
        // With s = f/(2+f), ln(1+f) = ln((1+s)/(1-s)) = 2s + s^3 p(s^2), and 2s = f - s f.
        const double s = f / (2 + f), z = s * s;
        const double p =
            0.6666666666666735 +
            z * (0.39999999999413416 +
                 z * (0.2857142874269763 +
                      z * (0.22222198538543772 +
                           z * (0.18183566265977544 +
                                z * (0.15313997501376034 + z * 0.14796513506312994)))));
        const double sum = k * kLn2 + f;
        const double lost = (k * kLn2 - sum) + f;
        const double result = sum + ((lost + k * kLn2Rest) - s * (f - z * p));
        // Undefined for negative numbers, where all bits are set, and for undefined ones. As a
        // condition, GCC would branch and not vectorize the loop.
        const std::uint64_t negative = std::uint64_t(std::int64_t(bits) >> 63);
        return std::bit_cast<double>(std::bit_cast<std::uint64_t>(result + x * 0) | negative);
    }
};

// Single values are calculated in the same way, so that they match those in blocks exactly.
// The library has the ones that aren't usual.
template <class Usual, class Function>
DESMIC_INLINE double apply(double x, Usual usual, Function f, double (*library)(double)) {
    return usual(x) ? f(x) : library(x);
}

// d may be the same as a.
template <class Function>
DESMIC_INLINE void loop(double* d, const double* a, std::size_t n, Function f) {
    DESMIC_ELEMENTWISE
    for (std::size_t i = 0; i < n; ++i) d[i] = f(a[i]);
}
template <class Usual, class Function>
DESMIC_INLINE void apply(double* d, const double* a, std::size_t n, Usual usual, Function f,
                         double (*library)(double)) {
    bool unusual = n == 1; // which isn't worth starting the other loop for
    for (std::size_t i = 0; i < n; ++i) unusual |= !usual(a[i]);
    if (!unusual) return loop(d, a, n, f);
    for (std::size_t i = 0; i < n; ++i) d[i] = apply(a[i], usual, f, library);
}

DESMIC_INLINE bool isSmall(double x) { return !(std::fabs(x) > kLimit); }

DESMIC_INLINE double sin(double x) { return apply(x, isSmall, Sine<0>{}, std::sin); }
DESMIC_INLINE double cos(double x) { return apply(x, isSmall, Sine<1>{}, std::cos); }
DESMIC_INLINE double tan(double x) { return apply(x, isSmall, Tangent{}, std::tan); }
DESMIC_INLINE double ln(double x) { return apply(x, Ln::usual, Ln{}, std::log); }
DESMIC_INLINE double exp(double x) {
    return std::fabs(x) <= Exp::kUsual ? Exp{}(x) : ExpAnywhere{}(x);
}

DESMIC_INLINE void sin(double* d, const double* a, std::size_t n) {
    apply(d, a, n, isSmall, Sine<0>{}, std::sin);
}
DESMIC_INLINE void cos(double* d, const double* a, std::size_t n) {
    apply(d, a, n, isSmall, Sine<1>{}, std::cos);
}
DESMIC_INLINE void tan(double* d, const double* a, std::size_t n) {
    apply(d, a, n, isSmall, Tangent{}, std::tan);
}
DESMIC_INLINE void ln(double* d, const double* a, std::size_t n) {
    apply(d, a, n, Ln::usual, Ln{}, std::log);
}
DESMIC_INLINE void exp(double* d, const double* a, std::size_t n) {
    bool usual = true;
    for (std::size_t i = 0; i < n; ++i) usual &= std::fabs(a[i]) <= Exp::kUsual;
    if (usual) loop(d, a, n, Exp{});
    else loop(d, a, n, ExpAnywhere{});
}

} // namespace desmic::vec
