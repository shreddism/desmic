// Bytecode for one real-valued function of x and y, evaluated in blocks so the
// interpreter overhead is shared by many points and simple ops vectorize.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace desmic {

enum class Op : std::uint8_t {
    // inputs; Param is the variable of a loop, or a placeholder while compiling
    Const, X, Y, Param,
    // binary
    Add, Sub, Mul, Div, Pow, Mod, Min, Max, Atan2, Gcd, Lcm, Choose, Permute,
    Less, LessEqual, Equal, // 1 or 0; comparisons with an undefined value are 0
    // ternary
    Select, // a ? b : c
    // unary; the Pow variants keep a constant exponent in `imm`
    PowOdd, PowEven, // real p/q powers with odd q: defined for negative bases
    Neg, Abs, Sign, Floor, Ceil, Round, Sqrt, Cbrt, Exp, Ln, Log10,
    Sin, Cos, Tan, Asin, Acos, Atan, Sinh, Cosh, Tanh, Asinh, Acosh, Atanh, Factorial, Digamma,
    Erf,
    // loops from a to b over another program
    Sum, Product, Integral,
};

inline bool isLoop(Op op) { return op >= Op::Sum; }
inline bool isInput(Op op) { return op <= Op::Param; }

// Reference scalar semantics; also used for constant folding. Not for loops.
double applyOp(Op op, double a, double b, double c, double imm);

struct Instr {
    Op op;
    std::uint16_t dst, a, b, c; // loops: c is the index of the loop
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
    struct Loop;

    // xs or ys may be null when the program doesn't use that variable.
    void eval(const double* xs, const double* ys, double* out, std::size_t n) const;
    double operator()(double x, double y) const {
        double r;
        eval(&x, &y, &r, 1);
        return r;
    }
    // With values for all input registers.
    void evalInputs(const double* const* inputs, double* out, std::size_t n) const;
    bool operator==(const Program& other) const;

    // Registers 0 and 1 are x and y. The body of a loop has more inputs: the variables
    // of the loops around it, and its own last.
    std::uint16_t inputs = 2;
    std::vector<Constant> constants;
    std::vector<Instr> code;
    std::vector<Loop> loops;
    std::uint16_t registers = 2;
    std::uint16_t result = 0;
    bool usesX = false, usesY = false;
};

struct Program::Loop {
    Program body;
    std::vector<std::uint16_t> outer; // registers with the values of its other variables
    bool operator==(const Loop&) const = default;
};

// `inputs` has the values of all the body's inputs but the last.
double runLoop(Op op, const Program& body, const double* inputs, double from, double to);

} // namespace desmic
