// Bytecode for one real-valued function of x and y, evaluated in blocks so the
// interpreter overhead is shared by many points and simple ops vectorize.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace desmic {

enum class Op : std::uint8_t {
    Const, X, Y,
    // binary
    Add, Sub, Mul, Div, Pow, Mod, Min, Max, Atan2,
    Less, LessEqual, Equal, // 1 or 0; comparisons with an undefined value are 0
    // ternary
    Select, // a ? b : c
    // unary; the Pow variants keep a constant exponent in `imm`
    PowOdd, PowEven, // real p/q powers with odd q: defined for negative bases
    Neg, Abs, Sign, Floor, Ceil, Round, Sqrt, Cbrt, Exp, Ln, Log10,
    Sin, Cos, Tan, Asin, Acos, Atan, Sinh, Cosh, Tanh, Asinh, Acosh, Atanh, Factorial,
};

// Reference scalar semantics; also used for constant folding.
double applyOp(Op op, double a, double b, double c, double imm);

struct Instr {
    Op op;
    std::uint16_t dst, a, b, c;
    double imm;
    bool operator==(const Instr&) const = default;
};

class Program {
public:
    struct Constant {
        std::uint16_t reg;
        double value;
        bool operator==(const Constant&) const = default;
    };

    // xs or ys may be null when the program doesn't use that variable.
    void eval(const double* xs, const double* ys, double* out, std::size_t n) const;
    double operator()(double x, double y) const {
        double r;
        eval(&x, &y, &r, 1);
        return r;
    }
    bool operator==(const Program&) const = default;

    // Registers 0 and 1 are the x and y inputs.
    std::vector<Constant> constants;
    std::vector<Instr> code;
    std::uint16_t registers = 2;
    std::uint16_t result = 0;
    bool usesX = false, usesY = false;
};

} // namespace desmic
