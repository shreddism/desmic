#include "program.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>
#include <numeric>
#include <span>
#include <utility>
#include <vector>

namespace desmic {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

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
    if (x < 0) return digamma(1 - x) - M_PI / std::tan(M_PI * x);
    double sum = 0;
    for (; x < 10; ++x) sum -= 1 / x;
    const double f = 1 / (x * x);
    return sum + std::log(x) - 0.5 / x -
           f * (1.0 / 12 - f * (1.0 / 120 - f * (1.0 / 252 - f * (1.0 / 240 - f / 132))));
}

} // namespace

double applyOp(Op op, double a, double b, double c, double imm) {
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
    case Op::Exp: return std::exp(a);
    case Op::Ln: return std::log(a);
    case Op::Log10: return std::log10(a);
    case Op::Sin: return std::sin(a);
    case Op::Cos: return std::cos(a);
    case Op::Tan: return std::tan(a);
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
    case Op::Sum:
    case Op::Product:
    case Op::Integral: break;
    }
    return kNaN;
}

namespace {

constexpr std::size_t kBlock = 256;

// `op` is a template argument, so each loop contains a single known operation.
template <Op op>
void loop(double* d, const double* a, const double* b, const double* c, double imm,
          std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) d[i] = applyOp(op, a[i], b[i], c[i], imm);
}

void run(const Instr& in, double* d, const double* a, const double* b, const double* c,
         std::size_t n) {
    switch (in.op) {
#define DESMIC_OP(name) \
    case Op::name: loop<Op::name>(d, a, b, c, in.imm, n); break;
        DESMIC_OP(Gcd) DESMIC_OP(Lcm) DESMIC_OP(Choose) DESMIC_OP(Permute)
        DESMIC_OP(Add) DESMIC_OP(Sub) DESMIC_OP(Mul) DESMIC_OP(Div) DESMIC_OP(Pow)
        DESMIC_OP(Mod) DESMIC_OP(Min) DESMIC_OP(Max) DESMIC_OP(Atan2)
        DESMIC_OP(Less) DESMIC_OP(LessEqual) DESMIC_OP(Equal) DESMIC_OP(Select)
        DESMIC_OP(PowOdd) DESMIC_OP(PowEven) DESMIC_OP(Neg) DESMIC_OP(Abs) DESMIC_OP(Sign)
        DESMIC_OP(Floor) DESMIC_OP(Ceil) DESMIC_OP(Round) DESMIC_OP(Sqrt) DESMIC_OP(Cbrt)
        DESMIC_OP(Exp) DESMIC_OP(Ln) DESMIC_OP(Log10) DESMIC_OP(Sin) DESMIC_OP(Cos)
        DESMIC_OP(Tan) DESMIC_OP(Asin) DESMIC_OP(Acos) DESMIC_OP(Atan) DESMIC_OP(Sinh)
        DESMIC_OP(Cosh) DESMIC_OP(Tanh) DESMIC_OP(Asinh) DESMIC_OP(Acosh) DESMIC_OP(Atanh)
        DESMIC_OP(Factorial) DESMIC_OP(Digamma) DESMIC_OP(Erf)
#undef DESMIC_OP
        default: break; // inputs and loops
    }
}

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

    double run() {
        double a = from_, b = to_;
        if (std::isinf(from_) || std::isinf(to_)) {
            a = std::isinf(from_) ? -1 : 0;
            b = std::isinf(to_) ? 1 : 0;
        }
        std::vector<Interval> done;
        constexpr int kStart = 4;
        std::vector<std::pair<double, double>> todo;
        for (int i = 0; i < kStart; ++i)
            todo.emplace_back(a + (b - a) * i / kStart, a + (b - a) * (i + 1) / kStart);
        for (int pass = 0;; ++pass) {
            if (!add(todo, done)) return kNaN;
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
            const double error =
                scale == 0 ? 0 : scale * std::min(1.0, std::pow(200 * difference / scale, 1.5));
            done.push_back({todo[j].first, todo[j].second, kronrod * half, scale, error});
        }
        return true;
    }

    LoopBody& f_;
    double from_, to_;
};

} // namespace

double runLoop(Op op, const Program& body, const double* inputs, double from, double to) {
    if (std::isnan(from) || std::isnan(to)) return kNaN;
    if (op == Op::Integral) {
        if (from == to) return 0;
        LoopBody f(body, inputs, 120);
        return from < to ? Integrator(f, from, to).run() : -Integrator(f, to, from).run();
    }
    double result = op == Op::Sum ? 0 : 1;
    const double count = std::floor(to - from + 1e-9) + 1;
    if (count <= 0) return result;
    if (!(count <= 1e6)) return kNaN;
    LoopBody f(body, inputs, std::size_t(std::min(count, double(kBlock))));
    double t[kBlock], v[kBlock];
    for (double at = 0; at < count; at += double(kBlock)) {
        const std::size_t n = std::size_t(std::min(double(kBlock), count - at));
        for (std::size_t i = 0; i < n; ++i) t[i] = from + at + double(i);
        f(t, v, n);
        for (std::size_t i = 0; i < n; ++i) op == Op::Sum ? result += v[i] : result *= v[i];
    }
    return result;
}

bool Program::operator==(const Program& o) const {
    return inputs == o.inputs && constants == o.constants && code == o.code && loops == o.loops &&
           registers == o.registers && result == o.result && usesX == o.usesX && usesY == o.usesY;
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
                run(i, regs[i.dst], regs[i.a], regs[i.b], regs[i.c], count);
                continue;
            }
            const Loop& loop = loops[i.c];
            loopInputs.resize(2 + loop.outer.size());
            for (std::size_t k = 0; k < count; ++k) {
                loopInputs[0] = usesX ? regs[0][k] : 0;
                loopInputs[1] = usesY ? regs[1][k] : 0;
                for (std::size_t o = 0; o < loop.outer.size(); ++o)
                    loopInputs[2 + o] = regs[loop.outer[o]][k];
                regs[i.dst][k] =
                    runLoop(i.op, loop.body, loopInputs.data(), regs[i.a][k], regs[i.b][k]);
            }
        }
        std::copy_n(regs[result], count, out + at);
    }
}

} // namespace desmic
