#include "program.h"
#include "parallel.h"
#include "statistics.h"
#include "vector_math.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <numbers>
#include <numeric>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace desmic {

namespace {

double gcd(double a, double b) {
    a = std::fabs(std::round(a)), b = std::fabs(std::round(b));
    if (!(a < 1e15 && b < 1e15)) return kNaN;
    return double(std::gcd(static_cast<long long>(a), static_cast<long long>(b)));
}

// n (n - 1) ... for k factors, divided by k! if `choose`
double falling(double n, double k, bool choose) {
    n = std::round(n), k = std::round(k);
    if (std::isnan(n) || std::isnan(k)) return kNaN;
    if (k < 0 || n < 0 || k > n) return 0;
    if (choose) k = std::min(k, n - k);
    double result = 1;
    for (double i = 1; i <= k && std::isfinite(result); ++i)
        result = choose ? std::round(result * (n - k + i) / i) : result * (n - i + 1);
    return result;
}

double digamma(double x) {
    if (x <= 0 && x == std::floor(x)) return kNaN;
    if (x < 0) return digamma(1 - x) - std::numbers::pi / std::tan(std::numbers::pi * x);
    double sum = 0;
    for (; x < 10; ++x) sum -= 1 / x;
    const double f = 1 / (x * x);
    return sum + std::log(x) - 0.5 / x -
           f * (1.0 / 12 - f * (1.0 / 120 - f * (1.0 / 252 - f * (1.0 / 240 - f / 132))));
}

// The usual recurrences for the moments lose precision where z is small compared to n.
bool needsSeries(double z, int n) { return n > 0 && std::fabs(z) < 1 + 0.5 * n; }

double expMoment(double z, int n) {
    if (z == 0) return 1.0 / (n + 1);
    if (needsSeries(z, n)) {
        // Two forms of the same series, so that the terms are always positive.
        double sum = 0, term = 1;
        if (z > 0) {
            for (int k = 0; k < 60 && term > 1e-18 * sum; term *= z / ++k) sum += term / (k + n + 1);
            return sum;
        }
        term = 1.0 / (n + 1);
        for (int k = 0; k < 60 && term > 1e-18 * sum; term *= -z / (n + 1 + ++k)) sum += term;
        return std::exp(z) * sum;
    }
    double result = std::expm1(z) / z;
    if (n == 0) return result;
    const double end = std::exp(z);
    for (int k = 1; k <= n; ++k) result = (end - k * result) / z;
    return result;
}

double trigMoment(double z, int n) {
    if (z == 0) return n % 2 ? 0 : 1.0 / (n + 1);
    if (needsSeries(z, n)) {
        double sum = 0, term = n % 2 ? z : 1;
        for (int k = n % 2; k < 60 && std::fabs(term) > 1e-18; k += 2) {
            sum += term / (k + n + 1);
            term *= -z * z / ((k + 1) * (k + 2));
        }
        return sum;
    }
    double result = std::sin(z) / z;
    if (n == 0) return result;
    const double sine = std::sin(z), cosine = std::cos(z);
    for (int k = 1; k <= n; ++k)
        result = (k % 2 ? k * result - cosine : sine - k * result) / z;
    return result;
}

double meanPower(double a, double b, double p, Op power) {
    const bool odd = power == Op::PowOdd;
    if (a != a || b != b || (power == Op::Pow && (a < 0 || b < 0))) return kNaN;
    if (a == b) return applyOp(power, a, p, 0, p);
    const double q = p + 1, ratio = (b - a) / a;
    // For limits close together, the difference of two powers would lose precision.
    if (std::fabs(ratio) < 0.5) {
        const double change = std::log1p(ratio);
        const double mean = std::pow(std::fabs(a), p) *
                            (q == 0 ? change : std::expm1(q * change) / q) / ratio;
        return odd && a < 0 ? -mean : mean;
    }
    // Areas next to a pole are infinite.
    if (q <= 0 && (a == 0 || b == 0 || (a < 0) != (b < 0))) return kNaN;
    if (q == 0) return std::log(b / a) / (b - a) * (!odd && a < 0 ? -1 : 1);
    auto integral = [&](double u) {
        const double v = std::pow(std::fabs(u), q) / q;
        return odd || u >= 0 ? v : -v;
    };
    return (integral(b) - integral(a)) / (b - a);
}

// Everything that is worth vectorizing exists twice, with and without AVX2, and the processor
// decides at startup. This isn't done with a second source file and other compiler options,
// because the linker could then use its copies of inline functions in the rest of the program,
// which would crash without AVX2. It's not needed if AVX2 can be used everywhere.
#if defined(__GNUC__) && defined(__x86_64__) && !defined(__AVX2__)
#define DESMIC_CHOOSE_AVX2
#define DESMIC_AVX2 [[gnu::target("avx2,fma,bmi,bmi2")]]
#endif

// Whether to use our own exp and ln. Those of glibc are faster than two values at a time, which
// is all there is without AVX2. Those of Windows aren't.
#if defined(__AVX2__) || defined(_WIN32)
constexpr bool kVectorExpLn = true;
#else
constexpr bool kVectorExpLn = false;
#endif

// Inlined even though it's long, because the loops below only vectorize if it is.
template <bool vectorExpLn>
DESMIC_INLINE double evaluate(Op op, double a, double b, double c, double imm) {
    switch (op) {
    case Op::Const: return imm;
    case Op::X: return a;
    case Op::Y: return b;
    case Op::Param: return a;
    case Op::Add: return a + b;
    case Op::Sub: return a - b;
    case Op::Mul: return a * b;
    case Op::Div: return a / b;
    case Op::Pow: return std::pow(a, b);
    case Op::Mod: return a - b * std::floor(a / b);
    // Unlike fmin/fmax, an undefined argument makes the result undefined.
    case Op::Min: return a != a || a < b ? a : b;
    case Op::Max: return a != a || a > b ? a : b;
    case Op::Atan2: return std::atan2(a, b);
    case Op::Gcd: return gcd(a, b);
    case Op::Lcm: {
        const double d = gcd(a, b);
        return d == 0 ? 0 : std::fabs(std::round(a) * std::round(b)) / d;
    }
    case Op::Choose: return falling(a, b, true);
    case Op::Permute: return falling(a, b, false);
    case Op::Less: return a < b;
    case Op::LessEqual: return a <= b;
    case Op::Equal: return a == b;
    case Op::Select: return a != 0 ? b : c;
    case Op::PowOdd: return a < 0 ? -std::pow(-a, imm) : std::pow(a, imm);
    case Op::PowEven: return std::pow(std::fabs(a), imm);
    case Op::Neg: return -a;
    case Op::Abs: return std::fabs(a);
    case Op::Sign: return a != a ? a : double((a > 0) - (a < 0));
    case Op::Floor: return std::floor(a);
    case Op::Ceil: return std::ceil(a);
    case Op::Round: return std::floor(a + 0.5);
    case Op::Sqrt: return std::sqrt(a);
    case Op::Cbrt: return std::cbrt(a);
    case Op::Exp: return vectorExpLn ? vec::exp(a) : std::exp(a);
    case Op::Ln: return vectorExpLn ? vec::ln(a) : std::log(a);
    case Op::Log10: return std::log10(a);
    case Op::Sin: return vec::sin(a);
    case Op::Cos: return vec::cos(a);
    case Op::Tan: return vec::tan(a);
    case Op::Asin: return std::asin(a);
    case Op::Acos: return std::acos(a);
    case Op::Atan: return std::atan(a);
    case Op::Sinh: return std::sinh(a);
    case Op::Cosh: return std::cosh(a);
    case Op::Tanh: return std::tanh(a);
    case Op::Asinh: return std::asinh(a);
    case Op::Acosh: return std::acosh(a);
    case Op::Atanh: return std::atanh(a);
    case Op::Factorial: return std::tgamma(a + 1);
    case Op::Digamma: return digamma(a);
    case Op::Erf: return std::erf(a);
    case Op::ExpMoment: return expMoment(a, int(imm));
    case Op::TrigMoment: return trigMoment(a, int(imm));
    case Op::MeanPow: return meanPower(a, b, imm, Op::Pow);
    case Op::MeanPowOdd: return meanPower(a, b, imm, Op::PowOdd);
    case Op::MeanPowEven: return meanPower(a, b, imm, Op::PowEven);
    case Op::Statistic: return statistic(Statistic(int(imm)), a, b, c);
    case Op::Sum:
    case Op::Product:
    case Op::Integral: break;
    }
    return kNaN;
}

constexpr std::size_t kBlock = 256;

// `op` is a template argument, so each loop contains a single known operation.
template <Op op, bool vectorExpLn>
DESMIC_INLINE void evaluateBlock(double* d, const double* a, const double* b, const double* c,
                                 double imm, std::size_t n) {
    if constexpr (op == Op::Sin) return vec::sin(d, a, n);
    if constexpr (op == Op::Cos) return vec::cos(d, a, n);
    if constexpr (op == Op::Tan) return vec::tan(d, a, n);
    if constexpr (op == Op::Exp && vectorExpLn) return vec::exp(d, a, n);
    if constexpr (op == Op::Ln && vectorExpLn) return vec::ln(d, a, n);
    for (std::size_t i = 0; i < n; ++i) d[i] = evaluate<vectorExpLn>(op, a[i], b[i], c[i], imm);
}

// The functions for one kind of processor
struct Evaluator {
    using One = double(Op op, double a, double b, double c, double imm);
    using Block = void(double* d, const double* a, const double* b, const double* c, double imm,
                       std::size_t n);
    One* one;
    std::array<Block*, std::size_t(Op::Sum)> blocks; // for each op that isn't a loop
};

double one(Op op, double a, double b, double c, double imm) {
    return evaluate<kVectorExpLn>(op, a, b, c, imm);
}
template <Op op>
void block(double* d, const double* a, const double* b, const double* c, double imm,
           std::size_t n) {
    evaluateBlock<op, kVectorExpLn>(d, a, b, c, imm, n);
}
constexpr Evaluator kBasic = []<std::size_t... I>(std::index_sequence<I...>) {
    return Evaluator{one, {block<Op(I)>...}};
}(std::make_index_sequence<std::size_t(Op::Sum)>{});

#ifdef DESMIC_CHOOSE_AVX2
DESMIC_AVX2 double oneAvx2(Op op, double a, double b, double c, double imm) {
    return evaluate<true>(op, a, b, c, imm);
}
template <Op op>
DESMIC_AVX2 void blockAvx2(double* d, const double* a, const double* b, const double* c,
                           double imm, std::size_t n) {
    evaluateBlock<op, true>(d, a, b, c, imm, n);
}
constexpr Evaluator kAvx2 = []<std::size_t... I>(std::index_sequence<I...>) {
    return Evaluator{oneAvx2, {blockAvx2<Op(I)>...}};
}(std::make_index_sequence<std::size_t(Op::Sum)>{});

bool hasAvx2() {
    __builtin_cpu_init();
    // These also check that the system saves the larger registers.
    return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma") &&
           __builtin_cpu_supports("bmi") && __builtin_cpu_supports("bmi2");
}
// Set from the start, in case something is evaluated before hasAvx2 has been called
constinit const Evaluator* evaluator = &kBasic;
[[maybe_unused]] const bool chosen = useAvx2(true);
#else
constexpr const Evaluator* evaluator = &kBasic;
#endif

// Memory for evaluations, which nest when there are loops.
struct Arena {
    std::vector<double> memory;
    std::vector<double*> regs;
    std::vector<double> loopInputs;
};
thread_local std::deque<Arena> arenas;
thread_local std::size_t arenaDepth = 0;

struct ArenaScope {
    Arena& arena;
    ArenaScope() : arena(arenaDepth < arenas.size() ? arenas[arenaDepth] : arenas.emplace_back()) {
        ++arenaDepth;
    }
    ~ArenaScope() { --arenaDepth; }
};

// Evaluates the body of a loop for many values of its variable.
class LoopBody {
public:
    // `size` is the most values that will be asked for at once.
    LoopBody(const Program& body, const double* inputs, std::size_t size) : body_(body) {
        const std::size_t outer = std::size_t(body.inputs) - 1;
        memory_.resize(outer * size);
        for (std::size_t i = 0; i < outer; ++i) {
            std::fill_n(&memory_[i * size], size, inputs[i]);
            pointers_.push_back(&memory_[i * size]);
        }
        pointers_.push_back(nullptr);
    }
    void operator()(const double* t, double* out, std::size_t n) {
        pointers_.back() = t;
        body_.evalInputs(pointers_.data(), out, n);
    }

private:
    const Program& body_;
    std::vector<double> memory_;
    std::vector<const double*> pointers_;
};

// Adaptive Gauss-Kronrod quadrature with 15 points per interval.
class Integrator {
public:
    Integrator(LoopBody& f, double from, double to) : f_(f), from_(from), to_(to) {}

    // `start` is how many intervals to begin with.
    double run(int start = 4) {
        double a = from_, b = to_;
        if (std::isinf(from_) || std::isinf(to_)) {
            a = std::isinf(from_) ? -1 : 0;
            b = std::isinf(to_) ? 1 : 0;
        }
        std::vector<Interval> done;
        std::vector<std::pair<double, double>> todo;
        for (int i = 0; i < start; ++i)
            todo.emplace_back(a + (b - a) * i / start, a + (b - a) * (i + 1) / start);
        for (int pass = 0;; ++pass) {
            if ((pass > 0 && stopped()) || !add(todo, done)) return kNaN;
            if (pass == 0 && flat_) return *flat_ * (b - a); // not rounded more than necessary
            double sum = 0, size = 0, error = 0;
            for (const Interval& i : done) sum += i.value, size += i.size, error += i.error;
            if (error <= 1e-10 * size) return sum;
            // With this many, the function is wild, and less precision has to do.
            if (done.size() > 1000 && error <= 1e-6 * size) return sum;
            if (done.size() > 4000 || pass > 400 || !std::isfinite(sum))
                return error < 1e-4 * size ? sum : kNaN; // otherwise it doesn't converge
            // Split those that have more than their share of the error.
            const double share = 0.5e-10 * size / double(done.size());
            todo.clear();
            std::erase_if(done, [&](const Interval& i) {
                if (i.error <= share) return false;
                const double middle = 0.5 * (i.a + i.b);
                todo.emplace_back(i.a, middle);
                todo.emplace_back(middle, i.b);
                return true;
            });
        }
    }

private:
    struct Interval {
        double a, b, value, size, error; // size is the integral of |f|
    };

    // Values of the integrand at u, where an infinite range is mapped to a finite one.
    void values(const double* u, double* out, std::size_t n) {
        if (!std::isinf(from_) && !std::isinf(to_)) return f_(u, out, n);
        double t[kBlock], weight[kBlock];
        for (std::size_t i = 0; i < n; ++i) {
            if (std::isinf(from_) && std::isinf(to_)) {
                const double d = 1 - u[i] * u[i];
                t[i] = u[i] / d;
                weight[i] = (1 + u[i] * u[i]) / (d * d);
            } else {
                const double d = 1 - std::fabs(u[i]);
                t[i] = (std::isinf(from_) ? to_ : from_) + u[i] / d;
                weight[i] = 1 / (d * d);
            }
        }
        f_(t, out, n);
        for (std::size_t i = 0; i < n; ++i) out[i] = out[i] == 0 ? 0 : out[i] * weight[i];
    }

    using Range = std::pair<double, double>;

    bool add(const std::vector<Range>& todo, std::vector<Interval>& done) {
        constexpr std::size_t kAtOnce = kBlock / 15;
        for (std::size_t i = 0; i < todo.size(); i += kAtOnce)
            if (!addSome(std::span(todo).subspan(i, std::min(kAtOnce, todo.size() - i)), done))
                return false;
        return true;
    }

    bool addSome(std::span<const Range> todo, std::vector<Interval>& done) {
        static constexpr double kNodes[8] = {
            0.991455371120812639206854697526329, 0.949107912342758524526189684047851,
            0.864864423359769072789712788640926, 0.741531185599394439863864773280788,
            0.586087235467691130294144691693013, 0.405845151377397166906606412076961,
            0.207784955007898467600689403773245, 0};
        static constexpr double kKronrod[8] = {
            0.022935322010529224963732008058970, 0.063092092629978553290700663189204,
            0.104790010322250183839876322541518, 0.140653259715525918745189590510238,
            0.169004726639267902826583426598550, 0.190350578064785409913256402421014,
            0.204432940075298892414161999234649, 0.209482141084727828012999174891714};
        static constexpr double kGauss[4] = {
            0.129484966168869693270611432679082, 0.279705391489276667901467771423780,
            0.381830050505118944950369775488975, 0.417959183673469387755102040816327};
        double u[kBlock], v[kBlock];
        std::size_t n = 0;
        for (const auto& [a, b] : todo)
            for (int k = 0; k < 15; ++k)
                u[n++] = 0.5 * (a + b) + 0.5 * (b - a) * (k < 8 ? -kNodes[k] : kNodes[14 - k]);
        values(u, v, n);
        // A single undefined value can be a hole, as in sin(x)/x.
        for (std::size_t i = 0; i < n; ++i) {
            if (std::isfinite(v[i])) continue;
            const auto& [a, b] = todo[i / 15];
            const double beside = u[i] + 1e-7 * (b - a);
            values(&beside, &v[i], 1);
            if (!std::isfinite(v[i])) return false;
        }
        if (done.empty() && std::all_of(v, v + n, [&](double other) { return other == v[0]; })) flat_ = v[0];
        for (std::size_t j = 0; j < todo.size(); ++j) {
            const double* f = v + 15 * j;
            const double half = 0.5 * (todo[j].second - todo[j].first);
            double kronrod = 0, gauss = 0, size = 0;
            for (int k = 0; k < 15; ++k) {
                const int m = k < 8 ? k : 14 - k;
                kronrod += kKronrod[m] * f[k];
                size += kKronrod[m] * std::fabs(f[k]);
                if (m % 2) gauss += kGauss[m / 2] * f[k];
            }
            // The difference is the error of the Gauss rule; Kronrod's is far smaller.
            const double scale = size * std::fabs(half);
            const double difference = std::fabs(kronrod - gauss) * std::fabs(half);
            const double ratio = 200 * difference / scale;
            const double error =
                scale == 0 ? 0 : scale * std::min(1.0, ratio * std::sqrt(ratio)); // ratio^1.5
            done.push_back({todo[j].first, todo[j].second, kronrod * half, scale, error});
        }
        return true;
    }

    LoopBody& f_;
    double from_, to_;
    std::optional<double> flat_; // the value, if it was the same everywhere at first
};

constexpr double kMostTerms = 1e6;

double integrate(LoopBody& f, double from, double to, int start = 4) {
    if (from == to) return 0;
    return from < to ? Integrator(f, from, to).run(start) : -Integrator(f, to, from).run(start);
}

double termCount(double from, double to) {
    return std::max(0.0, std::floor(to - from + 1e-9) + 1);
}

// Adds or multiplies the terms from number `at` up to `count` to the result so far.
double addTerms(Op op, LoopBody& f, double from, double at, double count, double result) {
    double t[kBlock], v[kBlock];
    for (const double first = at; at < count; at += double(kBlock)) {
        if (at > first && stopped()) return kNaN;
        const std::size_t n = std::size_t(std::min(double(kBlock), count - at));
        for (std::size_t i = 0; i < n; ++i) t[i] = from + at + double(i);
        f(t, v, n);
        for (std::size_t i = 0; i < n; ++i) op == Op::Sum ? result += v[i] : result *= v[i];
    }
    return result;
}

// Integrals from `anchor` to each of the ends, in the given order, which leads away from
// it. That way the total only gets larger, so its error stays as small as if each had been
// calculated on its own.
void integrateOutward(LoopBody& f, double anchor, const double* ends,
                      std::span<const std::size_t> order, double* out) {
    double at = anchor, total = 0;
    for (const std::size_t i : order) {
        const double end = ends[i];
        if (end != at && !std::isnan(total)) {
            // A short step beyond a longer way is already sampled more finely than usual.
            const bool isShort = std::fabs(end - at) < 0.125 * std::fabs(at - anchor);
            const double step = integrate(f, at, end, isShort && std::isfinite(end) ? 1 : 4);
            // Past something undefined, all the rest is undefined too.
            total = std::isfinite(step) ? total + step : integrate(f, anchor, end);
            at = end;
        }
        out[i] = total;
    }
}

} // namespace

double applyOp(Op op, double a, double b, double c, double imm) {
    return evaluator->one(op, a, b, c, imm);
}

void applyOp(Op op, const double* a, double imm, double* out, std::size_t n) {
    evaluator->blocks[std::size_t(op)](out, a, a, a, imm, n);
}

bool useAvx2([[maybe_unused]] bool use) {
#ifdef DESMIC_CHOOSE_AVX2
    const bool possible = !use || hasAvx2();
    if (possible) evaluator = use ? &kAvx2 : &kBasic;
    return possible;
#else
    return false;
#endif
}

double runLoop(Op op, const Program& body, const double* inputs, double from, double to) {
    if (std::isnan(from) || std::isnan(to)) return kNaN;
    if (op == Op::Integral) {
        if (from == to) return 0;
        LoopBody f(body, inputs, kBlock);
        return integrate(f, from, to);
    }
    const double count = termCount(from, to);
    if (count == 0) return op == Op::Sum ? 0 : 1;
    if (!(count <= kMostTerms)) return kNaN;
    LoopBody f(body, inputs, std::size_t(std::min(count, double(kBlock))));
    return addTerms(op, f, from, 0, count, op == Op::Sum ? 0 : 1);
}

void runLoops(Op op, const Program& body, const double* inputs, const double* from,
              const double* to, double* out, std::size_t n) {
    auto allEqual = [n](const double* v) {
        return std::all_of(v, v + n, [&](double other) { return other == v[0]; });
    };
    const bool sameFrom = allEqual(from), sameTo = op == Op::Integral && allEqual(to);
    if (n < 2 || (!sameFrom && !sameTo)) {
        for (std::size_t i = 0; i < n; ++i) out[i] = runLoop(op, body, inputs, from[i], to[i]);
        return;
    }
    const double anchor = sameFrom ? from[0] : to[0];
    const double* ends = sameFrom ? to : from;
    std::vector<std::size_t> order;
    for (std::size_t i = 0; i < n; ++i) {
        out[i] = kNaN;
        if (!std::isnan(ends[i])) order.push_back(i);
    }
    std::sort(order.begin(), order.end(),
              [&](std::size_t a, std::size_t b) { return ends[a] < ends[b]; });
    if (op == Op::Integral) {
        LoopBody f(body, inputs, kBlock);
        const auto after = std::partition_point(
            order.begin(), order.end(), [&](std::size_t i) { return ends[i] < anchor; });
        std::reverse(order.begin(), after);
        integrateOutward(f, anchor, ends, {order.begin(), after}, out);
        integrateOutward(f, anchor, ends, {after, order.end()}, out);
        if (!sameFrom)
            for (std::size_t i = 0; i < n; ++i) out[i] = -out[i];
        return;
    }
    LoopBody f(body, inputs, kBlock);
    double done = 0, result = op == Op::Sum ? 0 : 1;
    for (const std::size_t i : order) {
        const double count = termCount(anchor, ends[i]);
        if (!(count <= kMostTerms)) break;
        if (count > done) result = addTerms(op, f, anchor, done, count, result), done = count;
        out[i] = result;
    }
}

bool Program::operator==(const Program& o) const {
    return inputs == o.inputs && constants == o.constants && code == o.code && loops == o.loops &&
           registers == o.registers && result == o.result && usesX == o.usesX &&
           usesY == o.usesY && hasRange == o.hasRange;
}

bool Program::isLinear() const { return !usesY && inputs <= 2 && isLinearIn(1); }
bool Program::isLinearInSpace() const { return inputs == 3 && isLinearIn(3); }

bool Program::isLinearIn(std::size_t count) const {
    std::vector<char> varies(std::max<std::size_t>(registers, count));
    std::fill_n(varies.begin(), count, true);
    for (const Instr& i : code) {
        const bool a = varies[i.a], b = varies[i.b];
        switch (i.op) {
        case Op::Add: case Op::Sub: case Op::Neg: varies[i.dst] = a || b; break;
        case Op::Mul:
            if (a && b) return false;
            varies[i.dst] = a || b;
            break;
        case Op::Div:
            if (b) return false;
            varies[i.dst] = a;
            break;
        default: return false;
        }
    }
    return true;
}

void Program::eval(const double* xs, const double* ys, double* out, std::size_t n) const {
    const double* const in[2] = {xs, ys};
    evalInputs(in, out, n);
}

void Program::evalInputs(const double* const* in, double* out, std::size_t n) const {
    // Small evaluations use a small stride, keeping single points cheap. So do large
    // programs, to stay within the processor's cache.
    const std::size_t stride =
        std::min(n, std::clamp<std::size_t>(65536 / registers, 8, kBlock));
    ArenaScope scope;
    auto& [memory, regs, loopInputs] = scope.arena;
    if (memory.size() < registers * stride) memory.resize(registers * stride);
    regs.resize(registers);
    for (std::size_t r = 0; r < registers; ++r) regs[r] = memory.data() + r * stride;
    for (const Constant& c : constants) std::fill_n(regs[c.reg], stride, c.value);

    for (std::size_t at = 0; at < n; at += stride) {
        const std::size_t count = std::min(stride, n - at);
        // Inputs are only ever read, so they can be used in place.
        for (std::size_t i = 0; i < inputs; ++i)
            if (in[i]) regs[i] = const_cast<double*>(in[i] + at);
        for (const Instr& i : code) {
            if (!isLoop(i.op)) {
                evaluator->blocks[std::size_t(i.op)](regs[i.dst], regs[i.a], regs[i.b], regs[i.c],
                                                     i.imm, count);
                continue;
            }
            const Loop& loop = loops[i.c];
            loopInputs.resize(2 + loop.outer.size());
            auto setInputs = [&](std::size_t k) {
                loopInputs[0] = loop.body.usesX ? regs[0][k] : 0;
                loopInputs[1] = loop.body.usesY ? regs[1][k] : 0;
                for (std::size_t o = 0; o < loop.outer.size(); ++o)
                    loopInputs[2 + o] = regs[loop.outer[o]][k];
            };
            auto same = [&](const double* v) {
                return std::all_of(v, v + count, [&](double other) { return other == v[0]; });
            };
            const bool sameInputs =
                (!loop.body.usesX || same(regs[0])) && (!loop.body.usesY || same(regs[1])) &&
                std::all_of(loop.outer.begin(), loop.outer.end(),
                            [&](std::uint16_t r) { return same(regs[r]); });
            if (loop.continues && sameInputs) {
                setInputs(0);
                runLoops(i.op, loop.body, loopInputs.data(), regs[i.a], regs[i.b], regs[i.dst],
                         count);
                continue;
            }
            for (std::size_t k = 0; k < count; ++k) {
                setInputs(k);
                regs[i.dst][k] =
                    runLoop(i.op, loop.body, loopInputs.data(), regs[i.a][k], regs[i.b][k]);
            }
        }
        std::copy_n(regs[result], count, out + at);
    }
}

} // namespace desmic
