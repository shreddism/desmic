// Bytecode for one real-valued function of x and y, evaluated in blocks so the
// interpreter overhead is shared by many points and simple ops vectorize.
#pragma once
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace desmic {

inline constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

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
    // Parts of solved integrals, accurate also where the textbook formulas become 0/0.
    // The moments are integrals of s^imm f(a s) for s from 0 to 1, where f is exp, or
    // cos for even imm and sin for odd. The means are averages of u^imm for u from a to b,
    // where the power is that of Pow, PowOdd or PowEven.
    ExpMoment, TrigMoment, MeanPow, MeanPowOdd, MeanPowEven,
    Statistic, // one of those in statistics.h, which `imm` tells. It has up to three arguments.
    // loops from a to b over another program
    Sum, Product, Integral,
};

inline bool isLoop(Op op) { return op >= Op::Sum; }
inline bool isInput(Op op) { return op <= Op::Param; }

// Reference scalar semantics; also used for constant folding. Not for loops.
double applyOp(Op op, double a, double b, double c, double imm);
// The same for many values, of an operation on a single one.
void applyOp(Op op, const double* a, double imm, double* out, std::size_t n);

// AVX2 is used by itself if the processor has it. This is for testing and comparing, and not for
// while something is being evaluated. Returns false, and changes nothing, if there is no choice.
bool useAvx2(bool use);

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
        bool operator==(const Constant& o) const { // undefined ones are equal too
            return reg == o.reg && (value == o.value || (value != value && o.value != o.value));
        }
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
    // Set if rangesOf knows all operations in it, and may be used.
    bool hasRange = false;

    bool isLinear() const; // a + b x, so its graph is straight
    bool isLinearInSpace() const; // a + b x + c y + d z

private:
    bool isLinearIn(std::size_t count) const; // that many of its inputs
};

struct Program::Loop {
    Program body;
    std::vector<std::uint16_t> outer; // registers with the values of its other variables
    bool continues = true; // results may continue from each other, see runLoops
    bool operator==(const Loop&) const = default;
};

// What's known about a function that goes up and down with sines and cosines. It's continuous
// wherever it's defined, except where a divisor is 0.
struct Waves {
    std::vector<Program> phases; // what the sines and cosines are taken of
    std::vector<Program> divisors;
    bool operator==(const Waves&) const = default;
};

// `inputs` has the values of all the body's inputs but the last.
double runLoop(Op op, const Program& body, const double* inputs, double from, double to);
// For many limits with the same inputs. If they have an end in common, each result
// continues from the one before instead of starting over.
void runLoops(Op op, const Program& body, const double* inputs, const double* from,
              const double* to, double* out, std::size_t n);

} // namespace desmic
