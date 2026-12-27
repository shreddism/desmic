#include "program.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace desmic {

double applyOp(Op op, double a, double b, double c, double imm) {
    switch (op) {
    case Op::Const: return imm;
    case Op::X: return a;
    case Op::Y: return b;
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
    }
    return std::numeric_limits<double>::quiet_NaN();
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
        DESMIC_OP(Const) DESMIC_OP(X) DESMIC_OP(Y)
        DESMIC_OP(Add) DESMIC_OP(Sub) DESMIC_OP(Mul) DESMIC_OP(Div) DESMIC_OP(Pow)
        DESMIC_OP(Mod) DESMIC_OP(Min) DESMIC_OP(Max) DESMIC_OP(Atan2)
        DESMIC_OP(Less) DESMIC_OP(LessEqual) DESMIC_OP(Equal) DESMIC_OP(Select)
        DESMIC_OP(PowOdd) DESMIC_OP(PowEven) DESMIC_OP(Neg) DESMIC_OP(Abs) DESMIC_OP(Sign)
        DESMIC_OP(Floor) DESMIC_OP(Ceil) DESMIC_OP(Round) DESMIC_OP(Sqrt) DESMIC_OP(Cbrt)
        DESMIC_OP(Exp) DESMIC_OP(Ln) DESMIC_OP(Log10) DESMIC_OP(Sin) DESMIC_OP(Cos)
        DESMIC_OP(Tan) DESMIC_OP(Asin) DESMIC_OP(Acos) DESMIC_OP(Atan) DESMIC_OP(Sinh)
        DESMIC_OP(Cosh) DESMIC_OP(Tanh) DESMIC_OP(Asinh) DESMIC_OP(Acosh) DESMIC_OP(Atanh)
        DESMIC_OP(Factorial)
#undef DESMIC_OP
    }
}

} // namespace

void Program::eval(const double* xs, const double* ys, double* out, std::size_t n) const {
    // Small evaluations use a small stride, keeping single points cheap.
    const std::size_t stride = std::min(n, kBlock);
    thread_local std::vector<double> memory;
    thread_local std::vector<double*> regs;
    if (memory.size() < registers * stride) memory.resize(registers * stride);
    regs.resize(registers);
    for (std::size_t r = 0; r < registers; ++r) regs[r] = memory.data() + r * stride;
    for (const Constant& c : constants) std::fill_n(regs[c.reg], stride, c.value);

    for (std::size_t at = 0; at < n; at += stride) {
        const std::size_t count = std::min(stride, n - at);
        // Inputs are only ever read, so they can be used in place.
        if (usesX) regs[0] = const_cast<double*>(xs + at);
        if (usesY) regs[1] = const_cast<double*>(ys + at);
        for (const Instr& in : code) 
            run(in, regs[in.dst], regs[in.a], regs[in.b], regs[in.c], count);
        std::copy_n(regs[result], count, out + at);
    }
}

} // namespace desmic
