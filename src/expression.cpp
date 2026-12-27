#include "expression.h"

#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <numbers>
#include <set>
#include <tuple>
#include <utility>

namespace desmic {
namespace {

struct Failure {
    std::string message;
    std::string missing{};
    bool wrongType = false; // a point where a number is needed, or the reverse
};
[[noreturn]] void fail(std::string message) { throw Failure{std::move(message)}; }
[[noreturn]] void failType(std::string message) { throw Failure{std::move(message), {}, true}; }

// ---------------------------------------------------------------- builtins

struct Builtin {
    const char* name;
    Op op;
    const char* inverse = nullptr; // for sin^-1
};

constexpr Builtin kBuiltins[] = {
    {"sin", Op::Sin, "arcsin"}, {"cos", Op::Cos, "arccos"}, {"tan", Op::Tan, "arctan"},
    {"arcsin", Op::Asin}, {"arccos", Op::Acos}, {"arctan", Op::Atan},
    {"asin", Op::Asin}, {"acos", Op::Acos}, {"atan", Op::Atan},
    {"sinh", Op::Sinh, "arcsinh"}, {"cosh", Op::Cosh, "arccosh"}, {"tanh", Op::Tanh, "arctanh"},
    {"arcsinh", Op::Asinh}, {"arccosh", Op::Acosh}, {"arctanh", Op::Atanh},
    {"asinh", Op::Asinh}, {"acosh", Op::Acosh}, {"atanh", Op::Atanh},
    {"sqrt", Op::Sqrt}, {"cbrt", Op::Cbrt}, {"exp", Op::Exp},
    {"ln", Op::Ln}, {"log", Op::Log10}, {"abs", Op::Abs}, {"sign", Op::Sign}, {"sgn", Op::Sign},
    {"floor", Op::Floor}, {"ceil", Op::Ceil}, {"round", Op::Round},
    {"mod", Op::Mod}, {"min", Op::Min}, {"max", Op::Max},
    // Reciprocals: the op named here is applied first, then inverted.
    {"sec", Op::Cos}, {"csc", Op::Sin}, {"cot", Op::Tan},
    // Written out as |a - b| and (a + b) / 2.
    {"distance", Op::Abs}, {"midpoint", Op::Add},
};

const Builtin* findBuiltin(std::string_view name) {
    for (const Builtin& b : kBuiltins)
        if (name == b.name) return &b;
    return nullptr;
}

bool isConstantName(std::string_view s) { return s == "e" || s == "pi" || s == "tau"; }

// ---------------------------------------------------------------- lexer

enum class Tok { Number, Name, Function, Symbol, End };

struct Token {
    Tok type;
    std::string text;
    double number = 0;
    std::size_t begin = 0, end = 0; // position in the line
};

bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

std::vector<Token> tokenize(std::string_view s) {
    static constexpr std::pair<std::string_view, std::string_view> kUnicode[] = {
        {"π", "pi"}, {"τ", "tau"}, {"θ", "theta"}, {"·", "*"}, {"×", "*"}, {"÷", "/"}, {"−", "-"},
        {"≤", "<="}, {"≥", ">="}};
    std::vector<Token> out;
    std::size_t i = 0;

    auto name = [&](std::string base) {
        // Subscripts make longer names: a_1, x_{max}. log_ is a base instead.
        if (base != "log" && i < s.size() && s[i] == '_') {
            const bool braces = i + 1 < s.size() && s[i + 1] == '{';
            std::size_t j = i + 1 + braces;
            const std::size_t start = j;
            while (j < s.size() && (isAlpha(s[j]) || isDigit(s[j]))) ++j;
            if (j == start) fail("Expected a subscript after '_'");
            if (braces && (j >= s.size() || s[j] != '}')) fail("Missing '}'");
            base += "_" + std::string(s.substr(start, j - start));
            i = j + braces;
        }
        const bool function = findBuiltin(base) != nullptr;
        out.push_back({function ? Tok::Function : Tok::Name, std::move(base)});
    };

    while (i < s.size()) {
        const char c = s[i];
        const std::size_t tokenStart = i, tokenCount = out.size();
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            ++i;
        } else if (isDigit(c) || (c == '.' && i + 1 < s.size() && isDigit(s[i + 1]))) {
            const std::size_t start = i;
            while (i < s.size() && isDigit(s[i])) ++i;
            if (i < s.size() && s[i] == '.') ++i;
            while (i < s.size() && isDigit(s[i])) ++i;
            Token t{Tok::Number, std::string(s.substr(start, i - start))};
            const auto [end, ec] = std::from_chars(t.text.data(), t.text.data() + t.text.size(),
                                                   t.number, std::chars_format::fixed);
            if (ec != std::errc{}) fail("'" + t.text + "' is out of range");
            out.push_back(std::move(t));
        } else if (isAlpha(c)) {
            // Adjacent letters multiply, so only take several for a known word.
            std::size_t best = 1;
            auto consider = [&](std::string_view word) {
                if (word.size() > best && s.substr(i).starts_with(word)) best = word.size();
            };
            for (const Builtin& b : kBuiltins) consider(b.name);
            for (const char* word : {"pi", "tau", "theta"}) consider(word);
            i += best;
            name(std::string(s.substr(i - best, best)));
        } else if (std::strchr("+-*/^()=,|!_{}[]<>:.", c)) {
            const bool orEqual = (c == '<' || c == '>') && i + 1 < s.size() && s[i + 1] == '=';
            out.push_back({Tok::Symbol, std::string(s.substr(i, 1 + orEqual))});
            i += 1 + orEqual;
        } else {
            bool found = false;
            for (const auto& [symbol, meaning] : kUnicode) {
                if (!s.substr(i).starts_with(symbol)) continue;
                i += symbol.size();
                if (isAlpha(meaning[0])) name(std::string(meaning));
                else out.push_back({Tok::Symbol, std::string(meaning)});
                found = true;
                break;
            }
            if (!found) {
                std::size_t length = 1;
                while (i + length < s.size() && (s[i + length] & 0xC0) == 0x80) ++length;
                fail("Unexpected '" + std::string(s.substr(i, length)) + "'");
            }
        }
        if (out.size() > tokenCount) {
            out.back().begin = tokenStart;
            out.back().end = i;
        }
    }
    // Also bounds the depth of the syntax tree, which is walked recursively.
    if (out.size() > 5000) fail("Too long");
    out.push_back({Tok::End, ""});
    return out;
}

// ---------------------------------------------------------------- syntax tree

struct Node;
using NodePtr = std::unique_ptr<Node>;

struct Node {
    enum Type {
        Number,
        Name,
        Operation,
        Call,
        Tuple,      // a point
        Member,     // P.x or P.y; `name` is the coordinate
        Comparison, // kids related by `relations`, e.g. 0 < x <= 1
        Piecewise,  // condition, value, condition, value, ..., and maybe a final value
    } type;
    double number = 0;
    std::string name{};
    Op op = Op::Const;
    std::vector<NodePtr> kids{};
    std::vector<std::string> relations{};
    std::size_t begin = 0, end = 0; // where a literal number is in the line
};

NodePtr makeNumber(double v) {
    auto n = std::make_unique<Node>(Node{Node::Number});
    n->number = v;
    return n;
}
NodePtr makeOp(Op op, NodePtr a, NodePtr b = nullptr) {
    auto n = std::make_unique<Node>(Node{Node::Operation});
    n->op = op;
    n->kids.push_back(std::move(a));
    if (b) n->kids.push_back(std::move(b));
    return n;
}

bool isRelation(const Token& t) {
    return t.type == Tok::Symbol &&
           (t.text == "=" || t.text == "<" || t.text == ">" || t.text == "<=" || t.text == ">=");
}

class Parser {
public:
    Parser(std::span<const Token> tokens, const std::set<std::string>& functions,
           const std::vector<std::string>& params)
        : tokens_(tokens), functions_(functions), params_(params) {}

    // A whole side of an equation: one expression, or a comma-separated list.
    std::vector<NodePtr> parseList() {
        std::vector<NodePtr> list;
        do list.push_back(expression());
        while (accept(","));
        expectEnd();
        return list;
    }

    // The inside of a restriction: comparisons, of which any one is enough.
    std::vector<NodePtr> parseConditions() {
        std::vector<NodePtr> list;
        do {
            list.push_back(item());
            if (list.back()->type != Node::Comparison) fail("Expected a condition like {x > 0}");
        } while (accept(","));
        expectEnd();
        return list;
    }

private:
    struct DepthGuard {
        int& depth;
        explicit DepthGuard(int& d) : depth(d) {
            if (++depth > 200) fail("Too deeply nested");
        }
        ~DepthGuard() { --depth; }
    };

    const Token& peek() const {
        static const Token end{Tok::End, ""};
        return at_ < tokens_.size() ? tokens_[at_] : end;
    }
    bool isSymbol(const char* s) const { return peek().type == Tok::Symbol && peek().text == s; }
    bool accept(const char* s) {
        if (!isSymbol(s)) return false;
        ++at_;
        return true;
    }
    void expectEnd() const {
        if (peek().type == Tok::End) return;
        for (const char* closing : {")", "}"})
            if (isSymbol(closing)) fail(std::string("Unmatched '") + closing + "'");
        fail("Unexpected '" + peek().text + "'");
    }
    void expect(const char* s) {
        if (!accept(s)) fail(std::string("Missing '") + s + "'");
    }

    // |...| nests ambiguously; inside bars, a bar that could close them does.
    template <class F> auto withBars(bool inside, F parse) {
        const bool saved = std::exchange(insideBars_, inside);
        auto result = parse();
        insideBars_ = saved;
        return result;
    }

    // An expression, or a comparison of several.
    NodePtr item() {
        NodePtr first = expression();
        if (!isRelation(peek())) return first;
        auto n = std::make_unique<Node>(Node{Node::Comparison});
        n->kids.push_back(std::move(first));
        while (isRelation(peek())) {
            n->relations.push_back(peek().text);
            ++at_;
            n->kids.push_back(expression());
        }
        return n;
    }

    // After '{': branches like "x < 0: -x", with the value 1 if it's left out, and
    // possibly a plain value for all other cases.
    NodePtr piecewise() {
        return withBars(false, [&] {
            auto n = std::make_unique<Node>(Node{Node::Piecewise});
            do {
                NodePtr next = item();
                const bool condition = next->type == Node::Comparison;
                if (!condition && n->kids.empty()) fail("Expected a condition like {x > 0}");
                n->kids.push_back(std::move(next));
                if (!condition) break;
                n->kids.push_back(accept(":") ? expression() : makeNumber(1));
            } while (accept(","));
            expect("}");
            return n;
        });
    }

    NodePtr expression() {
        DepthGuard guard(depth_);
        NodePtr left = term();
        for (;;) {
            if (accept("+")) left = makeOp(Op::Add, std::move(left), term());
            else if (accept("-")) left = makeOp(Op::Sub, std::move(left), term());
            else return left;
        }
    }

    NodePtr term() {
        NodePtr left = unary();
        for (;;) {
            if (accept("*")) left = makeOp(Op::Mul, std::move(left), unary());
            else if (accept("/")) left = makeOp(Op::Div, std::move(left), unary());
            else return left;
        }
    }

    NodePtr unary() {
        DepthGuard guard(depth_);
        const std::size_t start = peek().begin;
        if (accept("-")) {
            NodePtr n = makeOp(Op::Neg, unary());
            // Not for -(3), where the literal's text would include just one parenthesis.
            if (n->kids[0]->type == Node::Number && tokens_[at_ - 1].type == Tok::Number) {
                n->begin = start;
                n->end = n->kids[0]->end;
            }
            return n;
        }
        if (accept("+")) return unary();
        return product(true);
    }

    bool startsFactor(bool allowFunctions) const {
        switch (peek().type) {
        case Tok::Number:
            return at_ == 0 || tokens_[at_ - 1].type != Tok::Number;
        case Tok::Name: return true;
        case Tok::Function: return allowFunctions;
        case Tok::Symbol: return isSymbol("(") || isSymbol("{") || (isSymbol("|") && !insideBars_);
        case Tok::End: return false;
        }
        return false;
    }

    // Juxtaposition binds tighter than '/', so 1/2x means 1/(2x).
    NodePtr product(bool allowFunctions) {
        NodePtr left = power();
        while (startsFactor(allowFunctions)) left = makeOp(Op::Mul, std::move(left), power());
        return left;
    }

    NodePtr power() {
        DepthGuard guard(depth_);
        NodePtr base = primary();
        for (;;) {
            if (accept("!")) {
                base = makeOp(Op::Factorial, std::move(base));
            } else if (accept(".")) {
                const std::string coordinate = peek().text;
                if (coordinate != "x" && coordinate != "y") fail("Expected .x or .y");
                ++at_;
                auto n = std::make_unique<Node>(Node{Node::Member});
                n->name = coordinate;
                n->kids.push_back(std::move(base));
                base = std::move(n);
            } else {
                break;
            }
        }
        if (accept("^")) return makeOp(Op::Pow, std::move(base), exponent());
        return base;
    }

    NodePtr exponent() {
        DepthGuard guard(depth_);
        if (accept("-")) return makeOp(Op::Neg, exponent());
        if (accept("+")) return exponent();
        return power();
    }

    NodePtr primary() {
        DepthGuard guard(depth_);
        const Token t = peek();
        if (t.type == Tok::End) fail("Expression is incomplete");
        ++at_;
        if (t.type == Tok::Number) {
            NodePtr n = makeNumber(t.number);
            n->begin = t.begin;
            n->end = t.end;
            return n;
        }
        if (t.type == Tok::Function) return builtin(t.text);
        if (t.type == Tok::Name) {
            bool isParam = false;
            for (const std::string& p : params_) isParam |= p == t.text;
            auto n = std::make_unique<Node>(Node{Node::Name});
            n->name = t.text;
            if (!isParam && functions_.contains(t.text)) {
                n->type = Node::Call;
                if (!accept("(")) fail("'" + t.text + "' is a function; write " + t.text + "(...)");
                n->kids = arguments();
            }
            return n;
        }
        if (t.text == "(") {
            auto items = arguments();
            if (items.size() == 1) return std::move(items[0]);
            auto n = std::make_unique<Node>(Node{Node::Tuple});
            if (items.size() != 2) fail("A point needs 2 coordinates");
            n->kids = std::move(items);
            return n;
        }
        if (t.text == "|") {
            NodePtr inner = withBars(true, [&] { return expression(); });
            expect("|");
            return makeOp(Op::Abs, std::move(inner));
        }
        if (t.text == "{") return piecewise();
        if (t.text == "[" || t.text == "]") fail("Lists aren't supported yet");
        fail("Unexpected '" + t.text + "'");
    }

    // After '(': comma-separated expressions and the closing ')'.
    std::vector<NodePtr> arguments() {
        return withBars(false, [&] {
            std::vector<NodePtr> args;
            do args.push_back(expression());
            while (accept(","));
            expect(")");
            return args;
        });
    }

    NodePtr builtin(std::string name) {
        NodePtr base, exp;
        if (name == "log" && accept("_")) {
            if (accept("{")) {
                base = withBars(false, [&] { return expression(); });
                expect("}");
            } else {
                base = primary();
            }
        }
        if (accept("^")) { // sin^2(x)
            exp = exponent();
            const bool minusOne = exp->type == Node::Operation && exp->op == Op::Neg &&
                                  exp->kids[0]->type == Node::Number && exp->kids[0]->number == 1;
            if (minusOne && findBuiltin(name)->inverse) {
                name = findBuiltin(name)->inverse;
                exp = nullptr;
            }
        }

        std::vector<NodePtr> args;
        if (accept("(")) {
            args = arguments();
        } else { // sin 2x
            int negations = 0;
            while (accept("-")) ++negations;
            args.push_back(product(false));
            if (negations % 2) args[0] = makeOp(Op::Neg, std::move(args[0]));
        }

        NodePtr result = apply(name, std::move(args), std::move(base));
        return exp ? makeOp(Op::Pow, std::move(result), std::move(exp)) : std::move(result);
    }

    static NodePtr apply(const std::string& name, std::vector<NodePtr> args, NodePtr base) {
        const Op op = findBuiltin(name)->op;
        if (op == Op::Min || op == Op::Max) {
            NodePtr acc = std::move(args[0]);
            for (std::size_t i = 1; i < args.size(); ++i)
                acc = makeOp(op, std::move(acc), std::move(args[i]));
            return acc;
        }
        if (name == "arctan" && args.size() == 2) // arctan(y, x), as in Desmos
            return makeOp(Op::Atan2, std::move(args[0]), std::move(args[1]));
        const bool distance = name == "distance", midpoint = name == "midpoint";
        const std::size_t wanted = op == Op::Mod || distance || midpoint ? 2 : 1;
        if (args.size() != wanted)
            fail("'" + name + "' takes " + (wanted == 1 ? "1 argument" : "2 arguments"));
        if (distance)
            return makeOp(Op::Abs, makeOp(Op::Sub, std::move(args[0]), std::move(args[1])));
        if (midpoint)
            return makeOp(Op::Div, makeOp(Op::Add, std::move(args[0]), std::move(args[1])),
                          makeNumber(2));
        if (wanted == 2) return makeOp(op, std::move(args[0]), std::move(args[1]));
        if (base)
            return makeOp(Op::Div, makeOp(Op::Ln, std::move(args[0])),
                          makeOp(Op::Ln, std::move(base)));
        NodePtr result = makeOp(op, std::move(args[0]));
        if (name == "sec" || name == "csc" || name == "cot")
            return makeOp(Op::Div, makeNumber(1), std::move(result));
        return result;
    }

    std::span<const Token> tokens_;
    std::size_t at_ = 0;
    const std::set<std::string>& functions_;
    const std::vector<std::string>& params_;
    int depth_ = 0;
    bool insideBars_ = false;
};

// ---------------------------------------------------------------- compiler

struct Definition {
    std::vector<std::string> params;
    std::vector<NodePtr> body;
    std::string error; // set if the body didn't parse, or the name is repeated
};
using Definitions = std::map<std::string, Definition>;

// Expands definitions into a graph in which equal subexpressions are shared,
// then emits it as register code.
class Compiler {
public:
    explicit Compiler(const Definitions& defs) : defs_(defs) {}

    // What an expression stands for: one node for a number, two for a point.
    struct Val {
        int x, y;
        Val(int number) : x(number), y(-1) {}
        Val(int px, int py) : x(px), y(py) {}
        bool isPoint() const { return y >= 0; }
        auto operator<=>(const Val&) const = default;
    };
    using Env = std::map<std::string, Val>;

    int lowerNumber(const Node& n, const Env& env) { return number(lower(n, env)); }

    Val lower(const Node& n, const Env& env) {
        struct Depth {
            int& d;
            explicit Depth(int& depth) : d(depth) {
                if (++d > 1000) fail("Too complex");
            }
            ~Depth() { --d; }
        } guard(depth_);
        switch (n.type) {
        case Node::Number: return constant(n.number);
        case Node::Name: return lowerName(n.name, env);
        case Node::Call: return lowerCall(n, env);
        case Node::Tuple: {
            const Val px = lower(*n.kids[0], env), py = lower(*n.kids[1], env);
            if (px.isPoint() || py.isPoint()) failType("A point's coordinates must be numbers");
            return {px.x, py.x};
        }
        case Node::Member: {
            const Val point = lower(*n.kids[0], env);
            if (!point.isPoint()) failType("Only points have ." + n.name);
            return n.name == "x" ? point.x : point.y;
        }
        case Node::Comparison: return lowerComparison(n, env);
        case Node::Piecewise: {
            const bool otherwise = n.kids.size() % 2 != 0;
            std::optional<Val> result;
            if (otherwise) result = lower(*n.kids.back(), env);
            for (std::size_t i = n.kids.size() - otherwise; i > 0; i -= 2) {
                const Val v = lower(*n.kids[i - 1], env);
                if (!result) result = v.isPoint() ? Val(undefined(), undefined()) : undefined();
                if (v.isPoint() != result->isPoint())
                    failType("Can't mix points and numbers in one {...}");
                result = select(lowerNumber(*n.kids[i - 2], env), v, *result);
            }
            return *result;
        }
        case Node::Operation: {
            const Val a = lower(*n.kids[0], env);
            if (n.kids.size() == 1) return a.isPoint() ? pointOperation(n.op, a) : add(n.op, a.x);
            const Val b = lower(*n.kids[1], env);
            if (a.isPoint() || b.isPoint()) return pointOperation(n.op, a, b);
            return n.op == Op::Pow ? power(a.x, b.x) : add(n.op, a.x, b.x);
        }
        }
        fail("Can't evaluate this expression");
    }

    // The value of a definition, given its arguments.
    Val expand(const std::string& name, const Definition& def, const std::vector<Val>& args) {
        // Without this memo, chains like f(x)=g(x)+g(x) would take exponential time.
        const auto key = std::make_pair(name, args);
        if (const auto it = expanded_.find(key); it != expanded_.end()) return it->second;
        if (!def.error.empty()) fail("'" + name + "' has an error");
        if (def.body.size() != 1) fail("'" + name + "' isn't a single value");
        if (!active_.insert(name).second) fail("'" + name + "' is defined in terms of itself");
        Env env;
        for (std::size_t i = 0; i < args.size(); ++i) env.insert_or_assign(def.params[i], args[i]);
        const Val result = lower(*def.body[0], env);
        active_.erase(name);
        expanded_.emplace(key, result);
        return result;
    }

    static int number(Val v) {
        if (v.isPoint()) failType("This needs a number, not a point");
        return v.x;
    }
    int x() { return add(Op::X); }
    int y() { return add(Op::Y); }
    int subtract(int a, int b) { return add(Op::Sub, a, b); }
    int multiply(int a, int b) { return add(Op::Mul, a, b); }
    int apply(Op op, int a) { return add(op, a); }
    int constant(double v) { return add(Op::Const, -1, -1, v); }
    int always() { return constant(1); }
    int undefined() { return constant(std::numeric_limits<double>::quiet_NaN()); }

    // Conditions are 1 or 0.
    int compare(const std::string& relation, int a, int b) {
        if (relation == "=") return add(Op::Equal, a, b);
        if (relation[0] == '>') std::swap(a, b);
        return add(relation.size() == 2 ? Op::LessEqual : Op::Less, a, b);
    }
    int both(int a, int b) {
        if (isConstant(a)) return constantValue(a) != 0 ? b : a;
        if (isConstant(b)) return constantValue(b) != 0 ? a : b;
        return add(Op::Min, a, b);
    }
    int either(int a, int b) {
        if (isConstant(a)) return constantValue(a) != 0 ? a : b;
        if (isConstant(b)) return constantValue(b) != 0 ? b : a;
        return add(Op::Max, a, b);
    }
    int select(int condition, int a, int b) {
        if (isConstant(condition)) return constantValue(condition) != 0 ? a : b;
        return add(Op::Select, condition, a, 0, b);
    }
    Val select(int condition, Val a, Val b) {
        if (!a.isPoint()) return select(condition, a.x, b.x);
        return {select(condition, a.x, b.x), select(condition, a.y, b.y)};
    }
    // A program that is positive where the condition holds and negative elsewhere.
    Program emitCondition(int condition) { return emit(add(Op::Sub, condition, constant(0.5))); }

    // Makes x and y themselves unavailable, except through an environment.
    void forbidCoordinates(std::string message) { forbidden_ = std::move(message); }
    bool isConstant(Val v) const {
        return isConstant(v.x) && (!v.isPoint() || isConstant(v.y));
    }
    bool isConstant(int v) const { return nodes_[v].op == Op::Const; }
    double constantValue(int v) const { return nodes_[v].imm; }

    Program emit(int root) const {
        std::vector<int> lastUse(root + 1, -1);
        lastUse[root] = root + 1;
        // Children always precede parents, so one backwards pass finds what's live.
        for (int i = root; i >= 0; --i) {
            if (lastUse[i] < 0) continue;
            for (int kid : {nodes_[i].a, nodes_[i].b, nodes_[i].c})
                if (kid >= 0 && lastUse[kid] < 0) lastUse[kid] = i;
        }
        Program p;
        std::vector<std::uint16_t> reg(root + 1), available;
        for (int i = 0; i <= root; ++i) {
            if (lastUse[i] < 0) continue;
            const Value& v = nodes_[i];
            if (v.op == Op::X) {
                p.usesX = true;
                reg[i] = 0;
            } else if (v.op == Op::Y) {
                p.usesY = true;
                reg[i] = 1;
            } else if (v.op == Op::Const) {
                reg[i] = p.registers++;
                p.constants.push_back({reg[i], v.imm});
            } else {
                const std::uint16_t a = reg[v.a], b = v.b >= 0 ? reg[v.b] : a,
                                    c = v.c >= 0 ? reg[v.c] : a;
                // Every op works elementwise, so a result may reuse an operand's register.
                for (int kid : {v.a, v.b == v.a ? -1 : v.b, v.c == v.a || v.c == v.b ? -1 : v.c}) {
                    if (kid < 0 || lastUse[kid] != i) continue;
                    const Op op = nodes_[kid].op;
                    if (op != Op::X && op != Op::Y && op != Op::Const) available.push_back(reg[kid]);
                }
                if (available.empty()) {
                    reg[i] = p.registers++;
                } else {
                    reg[i] = available.back();
                    available.pop_back();
                }
                p.code.push_back({v.op, reg[i], a, b, c, v.imm});
            }
        }
        p.result = reg[root];
        return p;
    }

private:
    struct Value {
        Op op;
        int a, b, c;
        double imm;
    };

    int add(Op op, int a = -1, int b = -1, double imm = 0, int c = -1) {
        const bool leaf = op == Op::X || op == Op::Y || op == Op::Const;
        if (!leaf && isConstant(a) && (b < 0 || isConstant(b)) && c < 0)
            return constant(applyOp(op, constantValue(a), b < 0 ? 0 : constantValue(b), 0, imm));
        std::uint64_t bits;
        std::memcpy(&bits, &imm, sizeof bits);
        const auto [it, isNew] =
            shared_.try_emplace({op, a, b, c, bits}, static_cast<int>(nodes_.size()));
        if (isNew) {
            if (nodes_.size() >= 20000) fail("Too complex");
            nodes_.push_back({op, a, b, c, imm});
        }
        return it->second;
    }

    // Points add up, and scale by numbers; |P| is the distance from the origin.
    Val pointOperation(Op op, Val a) {
        if (op == Op::Neg) return {add(op, a.x), add(op, a.y)};
        if (op == Op::Abs)
            return add(Op::Sqrt, add(Op::Add, multiply(a.x, a.x), multiply(a.y, a.y)));
        return number(a); // reports the error
    }
    Val pointOperation(Op op, Val a, Val b) {
        if (op == Op::Add || op == Op::Sub) {
            if (!a.isPoint() || !b.isPoint())
                failType(op == Op::Add ? "Can't add a point and a number"
                                       : "Can't subtract a point and a number");
            return {add(op, a.x, b.x), add(op, a.y, b.y)};
        }
        if (op == Op::Mul) {
            if (a.isPoint() && b.isPoint()) failType("Can't multiply two points");
            if (!a.isPoint()) std::swap(a, b);
            return {multiply(a.x, b.x), multiply(a.y, b.x)};
        }
        if (op == Op::Div) {
            if (b.isPoint()) failType("Can't divide by a point");
            return {add(op, a.x, b.x), add(op, a.y, b.x)};
        }
        return number(a.isPoint() ? a : b); // reports the error
    }

    int power(int a, int b) {
        if (!isConstant(b) || (isConstant(a) && constantValue(a) >= 0)) return add(Op::Pow, a, b);
        const double e = constantValue(b);
        if (e == std::floor(e)) {
            if (e < 1 || e > 16) return add(Op::Pow, a, b);
            int result = -1;
            for (int n = static_cast<int>(e), square = a;; square = add(Op::Mul, square, square)) {
                if (n & 1) result = result < 0 ? square : add(Op::Mul, result, square);
                if (!(n >>= 1)) return result;
            }
        }
        // x^(1/3) is real for negative x: look for a fraction with an odd denominator.
        for (int q = 3; q < 100 && std::fabs(e) < 1e6; q += 2) {
            const double p = std::round(e * q);
            if (std::fabs(p / q - e) > 1e-15 * std::fabs(e)) continue;
            return add(std::fmod(p, 2) != 0 ? Op::PowOdd : Op::PowEven, a, -1, e);
        }
        return add(Op::Pow, a, b);
    }

    int lowerComparison(const Node& n, const Env& env) {
        int result = always(), left = lowerNumber(*n.kids[0], env);
        for (std::size_t i = 0; i < n.relations.size(); ++i) {
            const int right = lowerNumber(*n.kids[i + 1], env);
            result = both(result, compare(n.relations[i], left, right));
            left = right;
        }
        return result;
    }

    Val lowerName(const std::string& name, const Env& env) {
        if (const auto it = env.find(name); it != env.end()) return it->second;
        if (!forbidden_.empty() && (name == "x" || name == "y")) fail(forbidden_);
        if (name == "x") return x();
        if (name == "y") return y();
        if (name == "e") return constant(std::numbers::e);
        if (name == "pi") return constant(std::numbers::pi);
        if (name == "tau") return constant(2 * std::numbers::pi);
        const auto def = defs_.find(name);
        if (def == defs_.end()) throw Failure{"'" + name + "' isn't defined", name};
        return expand(name, def->second, {});
    }

    Val lowerCall(const Node& n, const Env& env) {
        const Definition& def = defs_.at(n.name);
        if (!def.error.empty()) fail("'" + n.name + "' has an error");
        if (n.kids.size() != def.params.size())
            fail("'" + n.name + "' takes " + std::to_string(def.params.size()) + " argument" +
                 (def.params.size() == 1 ? "" : "s"));
        std::vector<Val> args;
        for (const NodePtr& kid : n.kids) args.push_back(lower(*kid, env));
        return expand(n.name, def, args);
    }

    const Definitions& defs_;
    std::vector<Value> nodes_;
    std::map<std::tuple<Op, int, int, int, std::uint64_t>, int> shared_;
    std::map<std::pair<std::string, std::vector<Val>>, Val> expanded_;
    std::set<std::string> active_;
    std::string forbidden_;
    int depth_ = 0;
};

// ---------------------------------------------------------------- statements

struct Relation {
    std::size_t index; // among the tokens
    std::string text;
};

struct Statement {
    std::vector<Token> tokens;
    std::vector<Relation> relations; // those outside braces
    std::string defines;             // name of the variable or function it defines
    std::vector<std::string> params;
    bool polar = false; // r = f(θ)
    std::string error;
};

bool canDefine(const Token& t) {
    return t.type == Tok::Name && t.text != "x" && t.text != "y" && !isConstantName(t.text);
}

Statement readStatement(const std::string& line) {
    Statement s;
    try {
        s.tokens = tokenize(line);
        const auto& t = s.tokens;
        int braces = 0;
        for (std::size_t i = 0; i < t.size(); ++i) {
            if (t[i].type != Tok::Symbol) continue;
            if (t[i].text == "{") ++braces;
            if (t[i].text == "}") --braces;
            if (braces == 0 && isRelation(t[i])) s.relations.push_back({i, t[i].text});
        }
        if (s.relations.empty()) return s;
        if (s.relations[0].index == 0) fail("Nothing before '" + s.relations[0].text + "'");
        if (s.relations.size() > 1) {
            for (const Relation& r : s.relations)
                if (r.text == "=")
                    fail(s.relations[0].text == "=" && s.relations[1].text == "="
                             ? "More than one '='"
                             : "'=' can't be combined with an inequality");
            return s;
        }
        if (s.relations[0].text != "=" || !canDefine(t[0])) return s;
        const std::size_t equals = s.relations[0].index;
        if (equals == 1) {
            s.defines = t[0].text;
        } else if (equals >= 4 && t[1].text == "(" && t[equals - 1].text == ")") {
            // f(a, b) = ...: names separated by commas
            std::vector<std::string> params;
            for (std::size_t i = 2; i < equals - 1; ++i) {
                const bool wantName = i % 2 == 0;
                if (wantName ? t[i].type != Tok::Name || isConstantName(t[i].text)
                             : t[i].text != ",")
                    return s;
                if (wantName) params.push_back(t[i].text);
            }
            if (equals % 2) return s; // trailing comma
            if (std::set(params.begin(), params.end()).size() != params.size())
                fail("Parameters must have different names");
            s.defines = t[0].text;
            s.params = std::move(params);
        }
    } catch (const Failure& f) {
        s.error = f.message;
    }
    return s;
}

void setCurve(Analysis& a, Curve curve) {
    a.kind = Kind::Curve;
    a.curve = std::make_shared<const Curve>(std::move(curve));
}

class StatementAnalyzer {
public:
    StatementAnalyzer(const Statement& s, const Input& input, const Definitions& defs,
                      const std::set<std::string>& functions, Analysis& result)
        : s_(s), input_(input), defs_(defs), functions_(functions), result_(result), c_(defs) {}

    void run() {
        if (!s_.defines.empty()) return definition();
        Tokens body = Tokens(s_.tokens).first(s_.tokens.size() - 1); // without the End
        takeRestrictions(body);
        if (s_.polar) return polar(body.subspan(2));
        if (s_.relations.empty()) return plain(body);

        std::size_t start = 0;
        for (std::size_t i = 0; i <= s_.relations.size(); ++i) {
            const bool last = i == s_.relations.size();
            const std::size_t end = last ? body.size() : s_.relations[i].index;
            if (start == end) fail("Nothing after '" + s_.relations[i - 1].text + "'");
            sides_.push_back(single(body.subspan(start, end - start)));
            start = end + 1;
        }
        if (s_.relations[0].text == "=") equation();
        else inequality();
    }

private:
    using Tokens = std::span<const Token>;
    using Env = Compiler::Env;
    using Val = Compiler::Val;

    NodePtr single(Tokens tokens) const {
        auto list = Parser(tokens, functions_, {}).parseList();
        if (list.size() != 1) fail("Unexpected ','");
        return std::move(list[0]);
    }

    // Splits off trailing {conditions}. They apply to the statement as a whole, which
    // lets them mention any coordinate, as in y = x^2 {y < 4}.
    void takeRestrictions(Tokens& body) {
        while (!body.empty() && body.back().text == "}") {
            std::size_t open = body.size();
            int depth = 0;
            bool branches = false;
            do {
                if (open-- == 0) return; // unbalanced; parsing will report it
                const std::string& t = body[open].text;
                if (t == "}") ++depth;
                if (t == "{") --depth;
                if (t == ":" && depth == 1) branches = true;
            } while (depth > 0);
            if (open == 0 || branches) return;
            const Token& before = body[open - 1];
            if (before.type == Tok::Function ||
                (before.type == Tok::Symbol && before.text != ")" && before.text != "}" &&
                 before.text != "|" && before.text != "!"))
                return; // part of an expression, e.g. 1 + {x > 0}
            restrictions_.push_back(
                Parser(body.subspan(open + 1, body.size() - open - 2), functions_, {})
                    .parseConditions());
            body = body.first(open);
        }
    }

    int restriction(Compiler& c, const Env& env) const {
        int all = c.always();
        for (const auto& group : restrictions_) {
            int any = -1;
            for (const NodePtr& condition : group) {
                const int holds = c.lowerNumber(*condition, env);
                any = any < 0 ? holds : c.either(any, holds);
            }
            all = c.both(all, any);
        }
        return all;
    }
    int restricted(Compiler& c, int value, const Env& env) const {
        return c.select(restriction(c, env), value, c.undefined());
    }

    // If one side is just y and the other doesn't involve it, returns the other. The
    // same for x.
    int solvedFor(int coordinate, int a, int b) {
        const bool forY = coordinate == c_.y();
        for (const auto& [lone, other] : {std::pair(a, b), std::pair(b, a)}) {
            if (lone != coordinate) continue;
            const Program p = c_.emit(other);
            if (!(forY ? p.usesY : p.usesX)) return other;
        }
        return -1;
    }

    // The line where sides a and b are equal, drawn where `where` holds. Returns
    // nothing if they're equal everywhere or nowhere.
    template <class Where>
    void addBoundary(Curve& curve, int a, int b, bool strict, Where where) {
        for (const bool forY : {true, false}) {
            const int value = solvedFor(forY ? c_.y() : c_.x(), a, b);
            if (value < 0) continue;
            const int condition = where(Env{{forY ? "y" : "x", value}});
            Program p = c_.emit(c_.select(condition, value, c_.undefined()));
            if (forY ? p.usesY : p.usesX) continue;
            curve.boundaries.push_back(
                {forY ? Boundary::YofX : Boundary::XofY, std::move(p), {}, strict});
            return;
        }
        const int difference = c_.subtract(a, b), condition = where(Env{});
        if (c_.isConstant(difference)) return;
        if (!c_.isConstant(condition))
            curve.boundaries.push_back({Boundary::Implicit, c_.emit(difference),
                                        c_.emitCondition(condition), strict});
        else if (c_.constantValue(condition) != 0)
            curve.boundaries.push_back({Boundary::Implicit, c_.emit(difference), {}, strict});
    }

    void equation() {
        const int a = c_.lowerNumber(*sides_[0], {}), b = c_.lowerNumber(*sides_[1], {});
        if (c_.isConstant(c_.subtract(a, b))) fail("There's no x or y to graph");
        Curve curve;
        addBoundary(curve, a, b, false, [&](const Env& env) { return restriction(c_, env); });
        setCurve(result_, std::move(curve));
    }

    void inequality() {
        for (const Relation& r : s_.relations)
            if (r.text[0] != s_.relations[0].text[0])
                fail("Chained inequalities must point the same way");
        // Every comparison except `skip`, with strict ones including their edge.
        auto others = [&](std::size_t skip, const Env& env) {
            int all = restriction(c_, env);
            for (std::size_t i = 0; i < s_.relations.size(); ++i)
                if (i != skip)
                    all = c_.both(all, c_.compare(s_.relations[i].text.substr(0, 1) + "=",
                                                  c_.lowerNumber(*sides_[i], env),
                                                  c_.lowerNumber(*sides_[i + 1], env)));
            return all;
        };
        Curve curve;
        int region = restriction(c_, {});
        bool usesCoordinates = false;
        for (std::size_t i = 0; i < s_.relations.size(); ++i) {
            const std::string& relation = s_.relations[i].text;
            const int a = c_.lowerNumber(*sides_[i], {}), b = c_.lowerNumber(*sides_[i + 1], {});
            usesCoordinates |= !c_.isConstant(a) || !c_.isConstant(b);
            region = c_.both(region, c_.compare(relation, a, b));
            if (!c_.isConstant(a) || !c_.isConstant(b))
                addBoundary(curve, a, b, relation.size() == 1,
                            [&](const Env& env) { return others(i, env); });
        }
        if (!usesCoordinates) fail("There's no x or y to graph");
        curve.region = c_.emitCondition(region);
        setCurve(result_, std::move(curve));
    }

    // The range of the parameter, which may use other definitions.
    double bound(int which) const {
        const std::string& typed = input_.bounds[which];
        const bool empty = typed.find_first_not_of(' ') == std::string::npos;
        const std::string text = empty ? defaultBound(result_.parameter, which) : typed;
        Compiler c(defs_);
        c.forbidCoordinates("The range of " + result_.parameter + " can't depend on x or y");
        const auto tokens = tokenize(text);
        const int v = c.lowerNumber(*single(tokens), {});
        if (!c.isConstant(v) || !std::isfinite(c.constantValue(v)))
            fail("The range of " + result_.parameter + " needs numbers");
        return c.constantValue(v);
    }

    void setParametric(Compiler& c, int x, int y) {
        const double from = bound(0), to = bound(1);
        if (from >= to) fail("The range of " + result_.parameter + " must go from low to high");
        Curve curve;
        curve.parametric = Parametric{c.emit(x), c.emit(y), from, to};
        setCurve(result_, std::move(curve));
    }

    void polar(Tokens body) {
        result_.parameter = "θ";
        if (body.empty()) fail("Nothing after '='");
        c_.forbidCoordinates("A polar equation can't depend on x or y");
        const int angle = c_.x();
        const int r = c_.lowerNumber(*single(body), {{"theta", angle}});
        const int x = c_.multiply(r, c_.apply(Op::Cos, angle));
        const int y = c_.multiply(r, c_.apply(Op::Sin, angle));
        const Env env{{"theta", angle}, {"r", r}, {"x", x}, {"y", y}};
        setParametric(c_, restricted(c_, x, env), restricted(c_, y, env));
    }

    void plain(Tokens body) {
        const auto list = Parser(body, functions_, {}).parseList();
        if (list.size() > 1 || isPoint(*list[0])) return points(list);
        const int v = c_.lowerNumber(*list[0], {});
        const int shown = restricted(c_, v, {{"y", v}});
        if (c_.isConstant(shown)) {
            result_.kind = Kind::Value;
            result_.value = c_.constantValue(shown);
            return;
        }
        Program p = c_.emit(shown);
        if (p.usesY) fail("Add '=' to make this an equation");
        setCurve(result_, {{{Boundary::YofX, std::move(p)}}});
    }

    // A free t is the parameter of a curve, so it doesn't count as undefined here.
    bool isPoint(const Node& n) const {
        Compiler c(defs_);
        Env env;
        if (!defs_.contains("t")) env.emplace("t", c.x());
        return c.lower(n, env).isPoint();
    }

    // `n` is the expression that gave the value. If it's written as (a, b), the
    // coordinates can be changed there.
    Point pointFrom(const Node& n, Val value) const {
        auto coordinate = [&](std::size_t i, int v) {
            Coordinate c{c_.constantValue(v)};
            if (n.type != Node::Tuple) return c;
            const Node& written = *n.kids[i];
            c.begin = written.begin;
            c.end = written.end;
            if (written.type == Node::Name && !isConstantName(written.name))
                c.variable = written.name;
            return c;
        };
        return {coordinate(0, value.x), coordinate(1, value.y)};
    }

    void points(const std::vector<NodePtr>& list) {
        c_.forbidCoordinates("Point coordinates can't depend on x or y");
        Env parameter;
        if (!defs_.contains("t")) parameter.emplace("t", c_.x());
        std::vector<Point> points;
        for (const NodePtr& item : list) {
            const Val p = c_.lower(*item, parameter);
            if (!p.isPoint()) fail("Expected a list of points like (1, 2), (3, 4)");
            Env env = parameter;
            env.insert_or_assign("x", p.x);
            env.insert_or_assign("y", p.y);
            const int shown = restriction(c_, env);
            if (!c_.isConstant(p) || !c_.isConstant(shown)) {
                result_.parameter = "t";
                if (list.size() > 1) fail("Put each parametric curve on its own line");
                return setParametric(c_, restricted(c_, p.x, env), restricted(c_, p.y, env));
            }
            if (c_.constantValue(shown) != 0) points.push_back(pointFrom(*item, p));
        }
        result_.kind = Kind::Points;
        result_.points = std::move(points);
    }

    void definition() {
        const Definition& def = defs_.at(s_.defines);
        if (!def.error.empty()) fail(def.error);
        if (def.body.size() != 1) fail("Expected a single expression");
        if (s_.params.empty()) return variable(def);

        result_.kind = Kind::Definition;
        checkArguments(def);
        if (s_.params.size() > 1) return;
        // Functions of one number are drawn, unless they also depend on x or y.
        c_.forbidCoordinates("not drawn");
        std::optional<Val> v;
        try {
            v = c_.expand(s_.defines, def, {c_.x()});
        } catch (const Failure&) {
            return;
        }
        if (!v->isPoint()) return setCurve(result_, {{{Boundary::YofX, c_.emit(v->x)}}});
        result_.parameter = s_.params[0] == "theta" ? "θ" : s_.params[0];
        setParametric(c_, v->x, v->y);
    }

    void variable(const Definition& def) {
        const std::string& name = s_.defines;
        const Val v = c_.expand(name, def, {});
        if (!c_.isConstant(v))
            fail("'" + name + "' can't depend on x or y; try " + name +
                 (v.isPoint() ? "(t) = ..." : "(x) = ..."));
        result_.name = name;
        const Node* body = def.body[0].get();
        if (v.isPoint()) {
            // Look past restrictions, as in A = (1, 2) {a > 0}.
            while (body->type == Node::Operation && body->op == Op::Mul &&
                   body->kids[1]->type == Node::Piecewise)
                body = body->kids[0].get();
            result_.kind = Kind::Points;
            result_.points = {pointFrom(*body, v)};
            return;
        }
        result_.kind = Kind::Variable;
        result_.value = c_.constantValue(v.x);
        if (body->type == Node::Operation && body->op == Op::Neg) body = body->kids[0].get();
        result_.slider = body->type == Node::Number;
    }

    // Reports errors in a function's body. Parameters can stand for numbers or points,
    // so it's fine if any combination of the two works.
    void checkArguments(const Definition& def) const {
        const std::size_t count = def.params.size();
        const unsigned all = count < 5 ? (1u << count) - 1 : 1;
        for (unsigned points = 0;; ++points) {
            Compiler c(defs_);
            std::vector<Val> args;
            for (std::size_t i = 0; i < count; ++i) {
                const bool isPoint = count < 5 ? points >> i & 1 : points;
                args.push_back(isPoint ? Val(c.x(), c.y()) : c.x());
            }
            try {
                c.expand(s_.defines, def, args);
                return;
            } catch (const Failure& f) {
                if (!f.wrongType || points == all) throw;
            }
        }
    }

    const Statement& s_;
    const Input& input_;
    const Definitions& defs_;
    const std::set<std::string>& functions_;
    Analysis& result_;
    Compiler c_;
    std::vector<NodePtr> sides_;
    std::vector<std::vector<NodePtr>> restrictions_;
};

} // namespace

std::vector<Analysis> analyze(std::span<const Input> lines) {
    std::vector<Statement> statements;
    bool definesTheta = false;
    for (const Input& line : lines) {
        const Statement& s = statements.emplace_back(readStatement(line.text));
        definesTheta |= s.defines == "theta";
    }

    std::set<std::string> functions, repeated;
    Definitions defs;
    for (Statement& s : statements) {
        if (s.defines == "r" && s.params.empty() && !definesTheta) {
            for (const Token& t : s.tokens) s.polar |= t.type == Tok::Name && t.text == "theta";
            if (s.polar) s.defines.clear();
        }
        if (s.defines.empty()) continue;
        if (!defs.try_emplace(s.defines).second) repeated.insert(s.defines);
        if (!s.params.empty()) functions.insert(s.defines);
    }
    for (const Statement& s : statements) {
        if (s.defines.empty()) continue;
        Definition& def = defs[s.defines];
        if (repeated.contains(s.defines)) {
            def.error = "'" + s.defines + "' is defined more than once";
            continue;
        }
        def.params = s.params;
        try {
            const auto rest = std::span(s.tokens).subspan(s.relations[0].index + 1);
            if (rest[0].type == Tok::End) fail("Nothing after '='");
            def.body = Parser(rest, functions, def.params).parseList();
        } catch (const Failure& f) {
            def.error = f.message;
        }
    }

    std::vector<Analysis> results(lines.size());
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const Statement& s = statements[i];
        Analysis& a = results[i];
        try {
            if (!s.error.empty()) fail(s.error);
            if (s.tokens.size() <= 1) continue;
            StatementAnalyzer(s, lines[i], defs, functions, a).run();
        } catch (const Failure& f) {
            Analysis failed;
            failed.kind = Kind::Error;
            failed.error = f.message;
            failed.missing = f.missing;
            failed.parameter = std::move(a.parameter);
            a = std::move(failed);
        }
    }
    return results;
}

std::vector<Analysis> analyze(const std::vector<std::string>& lines) {
    std::vector<Input> inputs;
    for (const std::string& line : lines) inputs.emplace_back().text = line;
    return analyze(inputs);
}

const char* defaultBound(const std::string& parameter, int which) {
    return which == 0 ? "0" : parameter == "θ" ? "12pi" : "1"; // as in Desmos
}

std::optional<double> parseConstant(const std::string& text) {
    const Analysis a = analyze(std::vector{text})[0];
    if (a.kind != Kind::Value || !std::isfinite(a.value)) return std::nullopt;
    return a.value;
}

std::string formatNumber(double value) {
    if (value == 0) return "0"; // also avoids "-0"
    char buffer[400];
    const auto [end, ec] =
        std::to_chars(buffer, buffer + sizeof buffer, value, std::chars_format::fixed);
    return ec == std::errc{} ? std::string(buffer, end) : "0";
}

} // namespace desmic
