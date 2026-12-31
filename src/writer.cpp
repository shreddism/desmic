// Writes what the compiler has calculated as text again, such as the formula of a derivative.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <numbers>
#include <numeric>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "compiler.h"
#include "expression.h"

namespace desmic {
namespace {

constexpr std::size_t kMaxLength = 2000;

// Numbers stay the way they're best written: 1/3, but 0.3.
struct Fraction {
    double top = 0, bottom = 1; // the latter is a whole number above 0
    auto operator<=>(const Fraction&) const = default;

    double value() const { return top / bottom; }
    bool isWhole() const { return bottom == 1 && top == std::floor(top); }
    bool is(double v) const { return top == v && bottom == 1; }
};

bool isWhole(double v) { return v == std::floor(v); }

Fraction reduced(double top, double bottom) {
    if (bottom < 0) top = -top, bottom = -bottom;
    // 0.5/3 and 1/0.4 become fractions of whole numbers, if they aren't too long.
    if (bottom != 1)
        for (int i = 0; i < 6 && !(isWhole(top) && isWhole(bottom)); ++i) {
            const double scale = std::pow(10, i + 1), t = std::round(top * scale),
                         b = std::round(bottom * scale);
            if (t / scale == top && b / scale == bottom) top = t, bottom = b;
        }
    if (!isWhole(top) || !isWhole(bottom) || std::fabs(top) > 1e15 || bottom > 1e9)
        return {top / bottom, 1};
    const auto shared = double(std::gcd(std::int64_t(top), std::int64_t(bottom)));
    top /= shared, bottom /= shared;
    if (bottom == 10 || bottom == 100 || bottom == 1000) return {top / bottom, 1};
    return {top, bottom};
}
Fraction operator*(Fraction a, Fraction b) { return reduced(a.top * b.top, a.bottom * b.bottom); }
Fraction operator+(Fraction a, Fraction b) {
    return reduced(a.top * b.bottom + b.top * a.bottom, a.bottom * b.bottom);
}
Fraction operator-(Fraction a) { return {-a.top, a.bottom}; }

// Without leftovers like 0.30000000000000004.
std::string digits(double v) {
    char text[40];
    std::snprintf(text, sizeof text, "%.15g", v);
    return formatNumber(std::strtod(text, nullptr));
}

bool isWordCharacter(char c) { return isAlpha(c) || isDigit(c); }

const char* functionName(Op op) {
    switch (op) {
    case Op::Mod: return "mod";
    case Op::Min: return "min";
    case Op::Max: return "max";
    case Op::Atan2: return "arctan";
    case Op::Gcd: return "gcd";
    case Op::Lcm: return "lcm";
    case Op::Choose: return "nCr";
    case Op::Permute: return "nPr";
    case Op::Abs: return "abs";
    case Op::Sign: return "sign";
    case Op::Floor: return "floor";
    case Op::Ceil: return "ceil";
    case Op::Round: return "round";
    case Op::Ln: return "ln";
    case Op::Log10: return "log";
    case Op::Sin: return "sin";
    case Op::Cos: return "cos";
    case Op::Tan: return "tan";
    case Op::Asin: return "arcsin";
    case Op::Acos: return "arccos";
    case Op::Atan: return "arctan";
    case Op::Sinh: return "sinh";
    case Op::Cosh: return "cosh";
    case Op::Tanh: return "tanh";
    case Op::Asinh: return "arcsinh";
    case Op::Acosh: return "arccosh";
    case Op::Atanh: return "arctanh";
    case Op::Erf: return "erf";
    default: return nullptr;
    }
}

} // namespace

// Nodes become terms in a form where most of what's equal looks the same: sums and products of
// any length, in which equal parts are already combined. Then those are written out.
class Compiler::Writer {
public:
    explicit Writer(const Compiler& c) : c_(c), terms_(c.nodes_.size(), -1) {
        for (const auto& [name, node] : c.symbols_) taken_.insert(name);
        if (c.usedCoordinates_) taken_.insert({"x", "y"});
    }

    std::string write(Val v) {
        if (v.isList()) {
            out_ += "[";
            for (std::size_t i = 0; i < c_.length(v); ++i) {
                if (i > 0) out_ += ", ";
                writeItem(c_.item(v, i));
            }
            out_ += "]";
        } else {
            writeItem(v);
        }
        return std::move(out_);
    }

private:
    enum class Kind { Undefined, Number, Symbol, Sum, Product, Power, Function, Loop };
    struct Term {
        Kind kind;
        // A Number's value, what a Sum adds to the rest, or what a Product multiplies it by.
        Fraction number{};
        // Power: base and exponent. Loop: from, to, body and its variable.
        std::vector<int> kids{};
        Op op = Op::Const;  // Function, Loop
        std::string name{}; // Symbol
        int loop = -1;      // Symbol: the parameter, if it's the variable of a loop
        auto operator<=>(const Term&) const = default;
    };

    int add(Term t) {
        const auto [it, isNew] = known_.try_emplace(std::move(t), int(all_.size()));
        if (isNew) all_.push_back(&it->first);
        return it->second;
    }
    const Term& at(int t) const { return *all_[t]; }
    bool is(int t, Kind kind) const { return at(t).kind == kind; }
    bool isNumber(int t, double v) const { return is(t, Kind::Number) && at(t).number.is(v); }

    int undefined() { return add({Kind::Undefined}); }
    int number(Fraction v) { return add({Kind::Number, v}); }
    int number(double v) { return number(Fraction{v == 0 ? 0 : v}); }
    int symbol(const std::string& name) {
        Term t{Kind::Symbol};
        t.name = name;
        return add(std::move(t));
    }
    int function(Op op, std::vector<int> kids) {
        const bool compares = op == Op::Less || op == Op::LessEqual || op == Op::Equal;
        for (int kid : kids)
            if (is(kid, Kind::Undefined) && op != Op::Select)
                return compares ? number(0) : undefined();
        return add({Kind::Function, {}, std::move(kids), op});
    }

    // ------------------------------------------------------------ sums

    int sum(const std::vector<int>& terms) {
        Fraction rest;
        std::vector<int> cores; // without their factors
        std::map<int, Fraction> factors;
        bool isUndefined = false;
        auto addPart = [&](auto& self, int t, Fraction scale) -> void {
            const Term& term = at(t);
            if (term.kind == Kind::Undefined) {
                isUndefined = true;
            } else if (term.kind == Kind::Number) {
                rest = rest + scale * term.number;
            } else if (term.kind == Kind::Sum) {
                rest = rest + scale * term.number;
                for (int kid : term.kids) self(self, kid, scale);
            } else {
                int core = t;
                if (term.kind == Kind::Product) {
                    scale = scale * term.number;
                    core = term.kids.size() == 1 ? term.kids[0]
                                                 : add({Kind::Product, {1}, term.kids});
                    if (is(core, Kind::Sum)) return self(self, core, scale);
                }
                const auto [it, isNew] = factors.try_emplace(core, scale);
                if (isNew) cores.push_back(core);
                else it->second = it->second + scale;
            }
        };
        for (int t : terms) addPart(addPart, t, {1});
        if (isUndefined) return undefined();

        std::vector<int> kids;
        for (int core : cores)
            if (const Fraction factor = factors.at(core); factor.top != 0)
                kids.push_back(product({number(factor), core}));
        if (kids.empty()) return number(rest);
        if (rest.top == 0) {
            if (kids.size() == 1) return kids[0];
            if (const int t = commonDivisor(kids); t >= 0) return t;
            if (const int t = commonFactor(kids); t >= 0) return t;
        }
        std::sort(kids.begin(), kids.end());
        return add({Kind::Sum, rest, std::move(kids)});
    }

    std::vector<int> factorsOf(int t) const {
        return is(t, Kind::Product) ? at(t).kids : std::vector{t};
    }

    // 2x(x^2+1) - 2x(x^2-1) is 4x: if the terms are different sums times the same thing, adds
    // those up first. Returns -1 if they aren't.
    int commonFactor(const std::vector<int>& kids) {
        std::vector<int> common, sums;
        for (int t : kids) {
            std::vector<int> factors = factorsOf(t);
            const auto it = std::find_if(factors.begin(), factors.end(),
                                         [&](int f) { return is(f, Kind::Sum); });
            if (it == factors.end()) return -1;
            sums.push_back(is(t, Kind::Product) ? product({number(at(t).number), *it}) : *it);
            factors.erase(it);
            if (sums.size() == 1) common = factors;
            else if (common != factors) return -1;
        }
        common.push_back(sum(sums));
        return product(common);
    }

    // sqrt(1+x^2) - x^2/sqrt(1+x^2) is 1/sqrt(1+x^2): if all terms have a power of the same sum,
    // and are divided by it, puts them over one divisor. Returns -1 if there's nothing like that.
    int commonDivisor(const std::vector<int>& kids) {
        auto exponentOf = [&](int factor, int base) -> std::optional<Fraction> {
            if (factor == base) return Fraction{1};
            const Term& term = at(factor);
            if (term.kind != Kind::Power || term.kids[0] != base || !is(term.kids[1], Kind::Number))
                return std::nullopt;
            return at(term.kids[1]).number;
        };
        // Nothing if there are several, such as two square roots, which can't always be combined.
        auto powerIn = [&](int t, int base) {
            std::optional<Fraction> found;
            for (int f : factorsOf(t))
                if (const auto exponent = exponentOf(f, base)) {
                    if (found) return std::optional<Fraction>();
                    found = exponent;
                }
            return found;
        };
        for (int f : factorsOf(kids[0])) {
            const int base = is(f, Kind::Power) ? at(f).kids[0] : f;
            if (!is(base, Kind::Sum)) continue;
            Fraction least{1};
            bool all = true;
            for (int t : kids) {
                const auto power = powerIn(t, base);
                all &= power.has_value();
                if (power && power->value() < least.value()) least = *power;
            }
            if (!all || least.top >= 0) continue;
            for (int t : kids) all &= (*powerIn(t, base) + -least).isWhole();
            if (!all) continue;
            const int divisor = power(base, number(least));
            std::vector<int> multiplied;
            for (int t : kids) {
                // Without that power, so that none of the others change.
                std::vector<int> factors;
                for (int g : factorsOf(t))
                    if (!exponentOf(g, base)) factors.push_back(g);
                if (is(t, Kind::Product)) factors.push_back(number(at(t).number));
                factors.push_back(power(base, number(*powerIn(t, base) + -least)));
                multiplied.push_back(product(factors));
            }
            return product({sum(multiplied), divisor});
        }
        return -1;
    }

    // ------------------------------------------------------------ products and powers

    // Where a power with this exponent has a value: everywhere, or from 0 on.
    static bool needsPositive(Fraction exponent) {
        if (exponent.isWhole()) return false;
        exponent = reduced(exponent.top * 1e6, exponent.bottom * 1e6); // 0.2 is 1/5
        return !isWhole(exponent.top) || std::fmod(exponent.bottom, 2) == 0 || exponent.bottom >= 100;
    }

    bool isNonNegative(int t) {
        if (const auto it = nonNegative_.find(t); it != nonNegative_.end()) return it->second;
        const Term& term = at(t);
        auto all = [&] {
            return term.number.top >= 0 && std::all_of(term.kids.begin(), term.kids.end(),
                                                       [&](int kid) { return isNonNegative(kid); });
        };
        bool result = false;
        switch (term.kind) {
        case Kind::Number: result = term.number.top >= 0; break;
        case Kind::Symbol: result = isConstantName(term.name); break;
        case Kind::Sum:
        case Kind::Product: result = all(); break;
        case Kind::Power: {
            const Term& exponent = at(term.kids[1]);
            result = isNonNegative(term.kids[0]) ||
                     (exponent.kind == Kind::Number &&
                      (needsPositive(exponent.number) || std::fmod(exponent.number.top, 2) == 0));
            break;
        }
        case Kind::Function: result = term.op == Op::Abs || term.op == Op::Cosh; break;
        default: break;
        }
        return nonNegative_[t] = result;
    }

    // Whether b^m b^n is b^(m+n), and defined for the same b, other than 0.
    bool canCombine(int base, const std::vector<int>& exponents) {
        if (exponents.size() == 1) return true;
        // {x > 0}/{x > 0} still says where it's defined.
        if (is(base, Kind::Function) && at(base).op == Op::Select) return false;
        if (isNonNegative(base)) return true;
        Fraction total;
        bool positive = false;
        int unknown = 0;
        for (int e : exponents) {
            if (!is(e, Kind::Number)) {
                ++unknown;
                continue;
            }
            positive |= needsPositive(at(e).number);
            total = total + at(e).number;
        }
        if (unknown > 0) return unknown == 1 && total.isWhole() && !positive;
        return positive == needsPositive(total);
    }

    int product(const std::vector<int>& factors) {
        Fraction rest{1};
        std::vector<int> bases;
        std::map<int, std::vector<int>> exponents;
        bool isUndefined = false;
        auto addFactor = [&](auto& self, int t) -> void {
            const Term& term = at(t);
            isUndefined |= term.kind == Kind::Undefined;
            if (term.kind == Kind::Number || term.kind == Kind::Product) {
                rest = rest * term.number;
                for (int kid : term.kids) self(self, kid);
                return;
            }
            const bool isPower = term.kind == Kind::Power;
            const int base = isPower ? term.kids[0] : t;
            const auto [it, isNew] = exponents.try_emplace(base);
            if (isNew) bases.push_back(base);
            it->second.push_back(isPower ? term.kids[1] : number(1));
        };
        for (int t : factors) addFactor(addFactor, t);
        if (isUndefined) return undefined();
        if (rest.top == 0) return number(0);

        std::vector<int> kids;
        for (int base : bases) {
            auto& powers = exponents.at(base);
            if (canCombine(base, powers)) powers = {sum(powers)};
            for (int e : powers) {
                const int t = power(base, e);
                if (is(t, Kind::Number)) rest = rest * at(t).number;
                else kids.push_back(t);
            }
        }
        if (kids.empty()) return number(rest);
        if (kids.size() == 1 && rest.is(1)) return kids[0];
        if (kids.size() == 1 && is(kids[0], Kind::Sum) && rest.is(-1)) {
            const Term negated = at(kids[0]);
            std::vector<int> parts{number(-negated.number)};
            for (int kid : negated.kids) parts.push_back(product({number(-1), kid}));
            return sum(parts);
        }
        std::sort(kids.begin(), kids.end());
        return add({Kind::Product, rest, std::move(kids)});
    }

    int power(int base, int exponent) {
        if (is(base, Kind::Undefined) || is(exponent, Kind::Undefined)) return undefined();
        if (isNumber(exponent, 0) || isNumber(base, 1)) return number(1);
        if (isNumber(exponent, 1)) return base;
        const Term b = at(base), e = at(exponent);
        const bool whole = e.kind == Kind::Number && e.number.isWhole();
        if (b.kind == Kind::Number && whole && b.number.top != 0) {
            const double n = std::fabs(e.number.top);
            const double top = std::pow(b.number.top, n), bottom = std::pow(b.number.bottom, n);
            if (std::fabs(top) < 1e15 && bottom < 1e9)
                return number(e.number.top > 0 ? reduced(top, bottom) : reduced(bottom, top));
        }
        if (b.kind == Kind::Power) {
            const Term& inner = at(b.kids[1]);
            bool combine = isNonNegative(b.kids[0]) || isNumber(exponent, -1);
            if (whole && inner.kind == Kind::Number)
                combine |= needsPositive(inner.number) == needsPositive(inner.number * e.number);
            if (combine) return power(b.kids[0], product({b.kids[1], exponent}));
        }
        if (b.kind == Kind::Product && whole) {
            std::vector<int> factors{power(number(b.number), exponent)};
            for (int kid : b.kids) factors.push_back(power(kid, exponent));
            return product(factors);
        }
        return add({Kind::Power, {}, {base, exponent}});
    }

    // ------------------------------------------------------------ from the graph

    int term(int root) {
        for (int i : c_.nodesFor(root, true))
            if (terms_[i] < 0) terms_[i] = convert(i);
        return terms_[root];
    }

    int convert(int node) {
        const Value& v = c_.nodes_[node];
        auto kid = [&](int k) { return terms_[k]; };
        switch (v.op) {
        case Op::Const:
            if (std::isnan(v.imm)) return undefined();
            if (std::isinf(v.imm)) return product({number(v.imm < 0 ? -1 : 1), symbol("infty")});
            return v.imm == std::numbers::e ? symbol("e") : number(v.imm);
        case Op::X: return symbol("x");
        case Op::Y: return symbol("y");
        case Op::Param: {
            for (const auto& [name, symbolNode] : c_.symbols_)
                if (symbolNode == node) return symbol(name);
            Term t{Kind::Symbol};
            t.loop = node;
            return add(std::move(t));
        }
        case Op::Add: return sum({kid(v.a), kid(v.b)});
        case Op::Sub: return sum({kid(v.a), product({number(-1), kid(v.b)})});
        case Op::Neg: return product({number(-1), kid(v.a)});
        case Op::Mul: return product({kid(v.a), kid(v.b)});
        case Op::Div: return product({kid(v.a), power(kid(v.b), number(-1))});
        case Op::Pow: return power(kid(v.a), kid(v.b));
        case Op::PowOdd:
        case Op::PowEven: return power(kid(v.a), number(v.imm));
        case Op::Sqrt: return power(kid(v.a), number(Fraction{1, 2}));
        case Op::Cbrt: return power(kid(v.a), number(Fraction{1, 3}));
        case Op::Exp: return power(symbol("e"), kid(v.a));
        case Op::Ln: {
            const Term& of = at(kid(v.a));
            if (kid(v.a) == symbol("e")) return number(1);
            if (of.kind == Kind::Power && of.kids[0] == symbol("e")) return of.kids[1];
            break;
        }
        // What's written has to be in the unit that it'll be read in.
        case Op::Sin:
        case Op::Cos:
        case Op::Tan: return function(v.op, {c_.degrees_ ? inDegrees(kid(v.a)) : kid(v.a)});
        case Op::Asin:
        case Op::Acos:
        case Op::Atan:
            if (c_.degrees_) return inRadians(function(v.op, {kid(v.a)}));
            break;
        case Op::Atan2:
            if (c_.degrees_) return inRadians(function(v.op, {kid(v.a), kid(v.b)}));
            break;
        case Op::Select: {
            const int a = kid(v.b), b = kid(v.c);
            if (is(kid(v.a), Kind::Number)) return isNumber(kid(v.a), 0) ? b : a;
            return a == b ? a : function(v.op, {kid(v.a), a, b});
        }
        case Op::Digamma: fail("There's no way to write the derivative of a factorial");
        case Op::Sum:
        case Op::Product:
        case Op::Integral: {
            const Loop& l = c_.loops_[v.c];
            const int body = terms_[l.body];
            // The variable may not be used, but still needs a name.
            Term variable{Kind::Symbol};
            variable.loop = l.parameter;
            if (is(body, Kind::Undefined)) return undefined();
            if (isNumber(body, 0) && v.op != Op::Product) return body;
            return add({Kind::Loop, {}, {kid(v.a), kid(v.b), body, add(std::move(variable))}, v.op});
        }
        default: break;
        }
        std::vector<int> kids{kid(v.a)};
        if (v.b >= 0) kids.push_back(kid(v.b));
        return function(v.op, std::move(kids));
    }

    int inDegrees(int radians) {
        return product({radians, number(180), power(symbol("pi"), number(-1))});
    }
    int inRadians(int degrees) { return product({degrees, symbol("pi"), number({1, 180})}); }

    // ------------------------------------------------------------ text

    void put(const std::string& text) {
        out_ += text;
        if (out_.size() > kMaxLength) fail("The formula is too long to write out");
    }
    // Separates what would be read as one thing otherwise.
    void putNext(const std::string& text) {
        if (isDigit(text[0])) put("*");
        else if (isWordCharacter(out_.back()) && isWordCharacter(text[0])) put(" ");
        put(text);
    }

    void writeItem(Val v) {
        if (!v.isPoint()) return writeSum(term(v.x));
        put("(");
        writeSum(term(v.x));
        put(", ");
        writeSum(term(v.y));
        if (v.isSpatial()) put(", "), writeSum(term(v.z));
        put(")");
    }

    bool isNegative(int t) const {
        const Term& term = at(t);
        return (term.kind == Kind::Number || term.kind == Kind::Product) && term.number.top < 0;
    }

    // Polynomials start with the highest power.
    void sortPowers(std::vector<int>& parts) const {
        for (const char* variable : {"x", "y", "z", "theta", "t"}) {
            std::map<int, double> powers;
            bool isUsed = false;
            for (int t : parts)
                for (int f : factorsOf(t)) {
                    const bool isPower = is(f, Kind::Power);
                    const Term& base = at(isPower ? at(f).kids[0] : f);
                    if (base.kind != Kind::Symbol || (isPower && !is(at(f).kids[1], Kind::Number)))
                        return;
                    if (base.name != variable) continue;
                    powers[t] = isPower ? at(at(f).kids[1]).number.value() : 1;
                    isUsed = true;
                }
            if (!isUsed) continue;
            std::stable_sort(parts.begin(), parts.end(),
                             [&](int a, int b) { return powers[a] > powers[b]; });
            return;
        }
    }

    // Any expression
    void writeSum(int t) {
        if (!is(t, Kind::Sum)) return writeProduct(t, true);
        std::vector<int> parts = at(t).kids;
        sortPowers(parts);
        if (const Fraction rest = at(t).number; rest.top != 0) parts.push_back(number(rest));
        // 1 - x rather than -x + 1
        const auto first = std::find_if(parts.begin(), parts.end(), [&](int p) { return !isNegative(p); });
        if (first != parts.end()) std::rotate(parts.begin(), first, first + 1);
        for (std::size_t i = 0; i < parts.size(); ++i) {
            if (isNegative(parts[i])) put("-");
            else if (i > 0) put("+");
            writeProduct(parts[i], false);
        }
    }

    // Goes from numbers to variables, sums and functions.
    int rank(int t) const {
        const Term& term = at(t);
        const Term& base = term.kind == Kind::Power ? at(term.kids[0]) : term;
        switch (base.kind) {
        case Kind::Number: return 0;
        case Kind::Symbol:
            if (base.name == "e" && term.kind == Kind::Power) return 5;
            return isConstantName(base.name) ? 1 : base.name == "x" || base.name == "y" ? 3 : 2;
        case Kind::Function: return base.op == Op::Select ? 7 : 6;
        case Kind::Loop: return 8;
        default: return 4;
        }
    }

    // Anything but a sum, which gets parentheses. A fraction only where one can stand.
    void writeProduct(int t, bool sign) {
        const Term term = at(t);
        if (sign && isNegative(t)) put("-");
        if (term.kind == Kind::Number) {
            put(digits(std::fabs(term.number.top)));
            if (term.number.bottom != 1) put("/" + digits(term.number.bottom));
            return;
        }
        const bool isProduct = term.kind == Kind::Product;
        const Fraction number = isProduct ? term.number : Fraction{1};
        std::vector<int> factors = isProduct ? term.kids : std::vector{t}, top, bottom;
        std::stable_sort(factors.begin(), factors.end(), [&](int a, int b) {
            if (rank(a) != rank(b) || rank(a) != 2) return rank(a) < rank(b);
            auto name = [&](int f) { return at(is(f, Kind::Power) ? at(f).kids[0] : f).name; };
            return name(a) < name(b);
        });
        for (int f : factors) {
            const bool divides = is(f, Kind::Power) && is(at(f).kids[1], Kind::Number) &&
                                 at(at(f).kids[1]).number.top < 0;
            if (divides) bottom.push_back(power(at(f).kids[0], this->number(-at(at(f).kids[1]).number)));
            else top.push_back(f);
        }
        const bool isFraction = !bottom.empty() || number.bottom != 1;
        writeFactors(std::fabs(number.top), top, !isFraction);
        if (!isFraction) return;
        const bool several = bottom.size() + (number.bottom != 1) > 1;
        put(several ? "/(" : "/");
        writeFactors(number.bottom, bottom, false);
        if (several) put(")");
    }

    // `last` if nothing follows that a sum or integral at the end would include.
    void writeFactors(double number, const std::vector<int>& factors, bool last) {
        bool isFirst = number == 1 && !factors.empty();
        if (!isFirst) put(digits(number));
        const bool onlyNumber = !isFirst;
        for (std::size_t i = 0; i < factors.size(); ++i) {
            const std::string text = written([&] {
                const bool open = last && i + 1 == factors.size();
                if (open && is(factors[i], Kind::Loop)) writeLoop(factors[i]);
                else writeFactor(factors[i]);
            });
            if (isFirst || (i == 0 && onlyNumber && !isDigit(text[0]))) put(text); // as in 2x
            else putNext(text);
            isFirst = false;
        }
    }

    template <class F> std::string written(F write) {
        const std::string before = std::exchange(out_, {});
        write();
        return std::exchange(out_, before);
    }

    void writeInParentheses(int t) {
        put("(");
        writeSum(t);
        put(")");
    }

    void writeFactor(int t) {
        const Term term = at(t);
        switch (term.kind) {
        case Kind::Symbol: return put(nameOf(term));
        case Kind::Function: return writeFunction(term);
        case Kind::Power: return writePower(term.kids[0], term.kids[1]);
        case Kind::Undefined: return put("(0/0)");
        case Kind::Number:
            if (term.number.bottom == 1 && term.number.top >= 0) return put(digits(term.number.top));
            break;
        default: break;
        }
        writeInParentheses(t);
    }

    // In front of ^ or !
    void writeOperand(int t) {
        const Term& term = at(t);
        const bool simple = term.kind == Kind::Symbol || term.kind == Kind::Number ||
                            (term.kind == Kind::Function && functionName(term.op));
        if (simple) writeFactor(t);
        else writeInParentheses(t);
    }

    void writePower(int base, int exponent) {
        const Term e = at(exponent);
        for (const auto& [root, name] : {std::pair(2., "sqrt"), std::pair(3., "cbrt")})
            if (e.kind == Kind::Number && e.number == Fraction{1, root}) {
                put(name);
                return writeInParentheses(base);
            }
        writeOperand(base);
        const std::string text = written([&] { writeSum(exponent); });
        put(text.size() == 1 ? "^" + text : "^{" + text + "}");
    }

    void writeFunction(const Term& term) {
        if (term.op == Op::Select) return writePiecewise(term);
        if (term.op == Op::Factorial) {
            writeOperand(term.kids[0]);
            return put("!");
        }
        if (term.op == Op::Less || term.op == Op::LessEqual || term.op == Op::Equal) {
            put("{");
            writeCondition(term);
            return put(": 1, 0}");
        }
        const char* name = functionName(term.op);
        if (!name) fail("This can't be written out");
        put(name);
        put("(");
        for (std::size_t i = 0; i < term.kids.size(); ++i) {
            if (i > 0) put(", ");
            writeSum(term.kids[i]);
        }
        put(")");
    }

    void writePiecewise(Term term) {
        put("{");
        for (;;) {
            writeCondition(at(term.kids[0]));
            const int value = term.kids[1], otherwise = term.kids[2];
            // {x > 0} for what's 1 there
            if (!isNumber(value, 1) || !is(otherwise, Kind::Undefined)) {
                put(": ");
                writeSum(value);
            }
            if (is(otherwise, Kind::Undefined)) break;
            put(", ");
            const Term next = at(otherwise);
            if (next.kind != Kind::Function || next.op != Op::Select) {
                writeSum(otherwise);
                break;
            }
            term = next;
        }
        put("}");
    }

    // Comparisons, which all have to hold and have sides in common, as in 0 < x < 1.
    void writeCondition(const Term& condition) {
        std::vector<Term> comparisons;
        auto collect = [&](auto& self, const Term& t) -> void {
            if (t.kind == Kind::Function && t.op == Op::Min)
                for (int kid : t.kids) self(self, at(kid));
            else comparisons.push_back(t);
        };
        collect(collect, condition);
        std::vector<int> sides;
        std::vector<std::string> relations;
        for (const Term& t : comparisons) {
            const bool isEqual = t.op == Op::Equal;
            if (t.kind != Kind::Function || (t.op != Op::Less && t.op != Op::LessEqual && !isEqual))
                fail("This condition can't be written out");
            const int a = t.kids[0], b = t.kids[1];
            const std::string end = t.op == Op::LessEqual ? "=" : "";
            const std::string less = isEqual ? "=" : "<" + end, more = isEqual ? "=" : ">" + end;
            if (sides.empty()) sides = {a, b}, relations = {less};
            else if (sides.back() == a) sides.push_back(b), relations.push_back(less);
            else if (sides.back() == b) sides.push_back(a), relations.push_back(more);
            else if (sides[0] == b) sides.insert(sides.begin(), a), relations.insert(relations.begin(), less);
            else if (sides[0] == a) sides.insert(sides.begin(), b), relations.insert(relations.begin(), more);
            else fail("This condition can't be written out");
        }
        // x > 0 rather than 0 < x
        if (sides.size() == 2 && is(sides[0], Kind::Number) && relations[0][0] == '<') {
            std::swap(sides[0], sides[1]);
            relations[0][0] = '>';
        }
        for (std::size_t i = 0; i < sides.size(); ++i) {
            if (i > 0) put(relations[i - 1]);
            writeSum(sides[i]);
        }
    }

    // ------------------------------------------------------------ loops

    std::string nameOf(const Term& symbol) {
        if (symbol.loop < 0) {
            // v_max is written with braces, but not a_1.
            const std::size_t start = symbol.name.find('_') + 1;
            const std::size_t end = std::min(symbol.name.find('.'), symbol.name.size());
            if (start == 0 || end - start < 2) return symbol.name;
            return symbol.name.substr(0, start) + "{" + symbol.name.substr(start, end - start) + "}" +
                   symbol.name.substr(end);
        }
        const auto it = loopVariables_.find(symbol.loop);
        if (it == loopVariables_.end()) fail("This can't be written out");
        return it->second;
    }

    void writeLoop(int t) {
        const Term term = at(t);
        const int from = term.kids[0], to = term.kids[1], body = term.kids[2];
        const int parameter = at(term.kids[3]).loop;
        const std::string limits[] = {written([&] { writeSum(from); }), written([&] { writeSum(to); })};
        // Its own name, unless that already means something else.
        std::string name = c_.loopNames_.at(parameter);
        if (taken_.contains(name)) {
            const std::string letter = name.substr(0, name.find('_'));
            int i = 1;
            do name = letter + "_" + std::to_string(i++);
            while (taken_.contains(name) || c_.defs_.contains(name));
        }
        taken_.insert(name);
        loopVariables_[parameter] = name;
        if (term.op == Op::Integral) {
            put("int_{" + limits[0] + "}^{" + limits[1] + "}");
            // A variable called d would look like the end.
            if (is(body, Kind::Sum) || taken_.contains("d")) writeInParentheses(body);
            else writeProduct(body, true);
            put(" d" + name);
        } else {
            put((term.op == Op::Sum ? "sum_{" : "prod_{") + name + "=" + limits[0] + "}^{" + limits[1] + "}");
            if (is(body, Kind::Sum) || isNegative(body)) writeInParentheses(body);
            else writeProduct(body, true);
        }
        loopVariables_.erase(parameter);
        taken_.erase(name);
    }

    const Compiler& c_;
    std::map<Term, int> known_;
    std::vector<const Term*> all_;
    std::vector<int> terms_; // by node
    std::map<int, bool> nonNegative_;
    std::set<std::string> taken_;
    std::map<int, std::string> loopVariables_; // by parameter: what those around the current place are called
    std::string out_;
};

std::string Compiler::write(Val v) const {
    if (holdsComplex(v)) fail("This can't be written out in complex mode");
    return Writer(*this).write(v);
}

} // namespace desmic
