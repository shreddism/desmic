#include "parser.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstring>
#include <iterator>
#include <optional>
#include <utility>

namespace desmic {

void fail(std::string message) { throw Failure{std::move(message)}; }
void failType(std::string message) { throw Failure{std::move(message), {}, true}; }
void failWithoutSpace(std::string message) { throw Failure{std::move(message), {}, false, false, true}; }
void checkCount(const std::string& function, std::size_t given, std::size_t wanted) {
    if (given != wanted)
        fail("'" + function + "' takes " + std::to_string(wanted) +
             (wanted == 1 ? " argument" : " arguments"));
}

// ---------------------------------------------------------------- builtins

namespace {

enum class Reciprocal { None, Result, Argument }; // sec(x) = 1/cos(x), arcsec(x) = arccos(1/x)

struct Builtin {
    const char* name;
    Op op;
    const char* inverse = nullptr; // for sin^-1
    Reciprocal reciprocal = Reciprocal::None;
};

constexpr Builtin kBuiltins[] = {
    {"sin", Op::Sin, "arcsin"}, {"cos", Op::Cos, "arccos"}, {"tan", Op::Tan, "arctan"},
    {"arcsin", Op::Asin}, {"arccos", Op::Acos}, {"arctan", Op::Atan},
    {"asin", Op::Asin}, {"acos", Op::Acos}, {"atan", Op::Atan},
    {"sinh", Op::Sinh, "arcsinh"}, {"cosh", Op::Cosh, "arccosh"}, {"tanh", Op::Tanh, "arctanh"},
    {"arcsinh", Op::Asinh}, {"arccosh", Op::Acosh}, {"arctanh", Op::Atanh},
    {"asinh", Op::Asinh}, {"acosh", Op::Acosh}, {"atanh", Op::Atanh},
    {"sec", Op::Cos, "arcsec", Reciprocal::Result}, {"csc", Op::Sin, "arccsc", Reciprocal::Result},
    {"cot", Op::Tan, "arccot", Reciprocal::Result}, {"sech", Op::Cosh, "arcsech", Reciprocal::Result},
    {"csch", Op::Sinh, "arccsch", Reciprocal::Result}, {"coth", Op::Tanh, "arccoth", Reciprocal::Result},
    {"arcsec", Op::Acos, nullptr, Reciprocal::Argument},
    {"arccsc", Op::Asin, nullptr, Reciprocal::Argument},
    {"arccot", Op::Atan, nullptr, Reciprocal::Argument},
    {"arcsech", Op::Acosh, nullptr, Reciprocal::Argument},
    {"arccsch", Op::Asinh, nullptr, Reciprocal::Argument},
    {"arccoth", Op::Atanh, nullptr, Reciprocal::Argument},
    {"sqrt", Op::Sqrt}, {"cbrt", Op::Cbrt}, {"root", Op::Pow}, {"exp", Op::Exp},
    {"ln", Op::Ln}, {"log", Op::Log10}, {"abs", Op::Abs}, {"sign", Op::Sign}, {"sgn", Op::Sign},
    {"floor", Op::Floor}, {"ceil", Op::Ceil}, {"round", Op::Round}, {"erf", Op::Erf},
    {"mod", Op::Mod}, {"min", Op::Min}, {"max", Op::Max}, {"gcd", Op::Gcd}, {"lcm", Op::Lcm},
    {"nCr", Op::Choose}, {"nPr", Op::Permute},
    // Written out as |a - b| and (a + b) / 2.
    {"distance", Op::Abs}, {"midpoint", Op::Add},
};

// Those that work on whole lists, or on something that isn't a number
constexpr const char* kListFunctions[] = {
    "length", "count", "total", "mean", "median", "stdev", "stdevp", "var", "varp", "mad",
    "quantile", "quartile", "sort", "shuffle", "unique", "join", "repeat", "cov", "covp", "corr",
    "spearman", "stats", "random",
    "normaldist", "tdist", "chisqdist", "uniformdist", "binomialdist", "poissondist", "geodist",
    "pdf", "cdf", "inversecdf",
    "ztest", "ttest", "zproptest", "chisqtest", "chisqgof",
    "null", "pleft", "pright", "score", "dof", "stderr", "estimate", "conf", "lower", "upper",
    "histogram", "dotplot", "boxplot", "rgb", "hsv", "oklab", "oklch",
    "polygon", "triangle", "segment", "line", "ray", "vector", "circle", "arc", "sphere", "polyhedron",
    "parallel", "perpendicular", "anglebisector", "intersection", "strictintersection", "glider",
    "angle", "directedangle", "angles", "directedangles", "coterminal", "supplement",
    "center", "radius", "start", "end", "vertices", "segments", "area", "perimeter",
    "translate", "rotate", "dilate", "reflect",
    "real", "imag", "conj", "arg"};
// Of these, the ones that can do without arguments
constexpr const char* kWithoutArguments[] = {"random", "normaldist", "uniformdist"};

const Builtin* findBuiltin(std::string_view name) {
    for (const Builtin& b : kBuiltins)
        if (name == b.name) return &b;
    return nullptr;
}

bool needsArguments(std::string_view name) {
    return std::none_of(std::begin(kWithoutArguments), std::end(kWithoutArguments),
                        [&](const char* other) { return name == other; });
}

bool isLoopName(std::string_view s) { return s == "sum" || s == "prod" || s == "int"; }

// Every word that's longer than a letter, by its first one. Each letter of a line is compared with
// them, on every edit.
struct Word {
    std::string_view text;
    bool isFunction;
};
const std::vector<Word>& wordsWith(char first) {
    static const auto kWords = [] {
        std::array<std::vector<Word>, 128> words;
        for (const std::string_view w : {"pi", "tau", "theta", "rho", "phi", "infty", "for", "with", "cross"})
            words[std::size_t(w[0])].push_back({w, false});
        for (const std::string_view w : {"sum", "prod", "int"}) words[std::size_t(w[0])].push_back({w, true});
        for (const Builtin& b : kBuiltins) words[std::size_t(b.name[0])].push_back({b.name, true});
        for (const char* w : kListFunctions) words[std::size_t(w[0])].push_back({w, true});
        for (auto& list : words) // longest first
            std::sort(list.begin(), list.end(),
                      [](const Word& a, const Word& b) { return a.text.size() > b.text.size(); });
        return words;
    }();
    return kWords[std::size_t(first) & 127];
}

bool isFunctionName(std::string_view s) {
    const auto& words = wordsWith(s[0]);
    return s.size() > 1 && std::any_of(words.begin(), words.end(), [&](const Word& w) {
               return w.isFunction && w.text == s;
           });
}

} // namespace

bool isConstantName(std::string_view s) {
    return s == "e" || s == "pi" || s == "tau" || s == "infty";
}

std::vector<std::string> functionNames() {
    std::vector<std::string> names{"sum", "prod", "int"};
    for (const Builtin& b : kBuiltins) names.push_back(b.name);
    names.insert(names.end(), std::begin(kListFunctions), std::end(kListFunctions));
    return names;
}

// ---------------------------------------------------------------- lexer

bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

bool isNote(std::string_view line) {
    const std::size_t start = line.find_first_not_of(' ');
    return start != line.npos && line[start] == '"';
}

int nesting(const Token& t) {
    if (t.type != Tok::Symbol) return 0;
    if (t.text == "(" || t.text == "[" || t.text == "{") return 1;
    return t.text == ")" || t.text == "]" || t.text == "}" ? -1 : 0;
}

bool endsOperand(const Token& t) {
    return t.type == Tok::Number || t.type == Tok::Name || nesting(t) < 0 || t.text == "|" ||
           t.text == "!" || t.text == "°";
}

std::vector<Token> tokenize(std::string_view s, bool tolerant) {
    static constexpr std::pair<std::string_view, std::string_view> kUnicode[] = {
        {"π", "pi"}, {"τ", "tau"}, {"θ", "theta"}, {"ρ", "rho"}, {"φ", "phi"}, {"ϕ", "phi"},
        {"·", "*"}, {"×", "cross"}, {"÷", "/"}, {"−", "-"},
        {"≤", "<="}, {"≥", ">="}, {"∞", "infty"}, {"√", "sqrt"}, {"∑", "sum"}, {"∏", "prod"},
        {"∫", "int"}, {"…", "..."}, {"′", "'"}, {"’", "'"}, {"→", "->"}, {"°", "°"}};
    std::vector<Token> out;
    std::size_t i = 0;

    auto name = [&](std::string base) {
        // Subscripts make longer names: a_1, x_{max}. Some functions use them differently.
        if (base != "log" && !isLoopName(base) && i < s.size() && s[i] == '_') {
            const bool braces = i + 1 < s.size() && s[i + 1] == '{';
            std::size_t j = i + 1 + braces;
            const std::size_t start = j;
            while (j < s.size() && (isAlpha(s[j]) || isDigit(s[j]))) ++j;
            const bool closed = !braces || (j < s.size() && s[j] == '}');
            if (!tolerant && j == start) fail("Expected a subscript after '_'");
            if (!tolerant && !closed) fail("Missing '}'");
            if (j > start && closed) {
                base += "_" + std::string(s.substr(start, j - start));
                i = j + braces;
            }
        }
        if (base == "for" || base == "with" || base == "cross") {
            out.push_back({Tok::Symbol, std::move(base)});
            return;
        }
        const bool function = isFunctionName(base);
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
            // Not in a range like 1...5
            if (i < s.size() && s[i] == '.' && s.substr(i, 3) != "...") ++i;
            while (i < s.size() && isDigit(s[i])) ++i;
            Token t{Tok::Number, std::string(s.substr(start, i - start))};
            const auto [end, ec] = std::from_chars(t.text.data(), t.text.data() + t.text.size(),
                                                   t.number, std::chars_format::fixed);
            if (ec != std::errc{} && !tolerant) fail("'" + t.text + "' is out of range");
            out.push_back(std::move(t));
        } else if (isAlpha(c)) {
            // Adjacent letters multiply, so only take several for a known word.
            std::size_t best = 1;
            for (const Word& word : wordsWith(c)) {
                if (!s.substr(i).starts_with(word.text)) continue;
                best = word.text.size();
                break;
            }
            i += best;
            name(std::string(s.substr(i - best, best)));
        } else if (s.substr(i, 3) == "...") {
            out.push_back({Tok::Symbol, "..."});
            i += 3;
        } else if (s.substr(i, 2) == "->") {
            out.push_back({Tok::Symbol, "->"});
            i += 2;
        } else if (c != 0 && std::strchr("+-*/^()=,|!_{}[]<>:.~'", c)) {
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
                if (!tolerant) fail("Unexpected '" + std::string(s.substr(i, length)) + "'");
                out.push_back({Tok::Symbol, std::string(s.substr(i, length))});
                i += length;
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
    out.back().begin = out.back().end = s.size();
    return out;
}

bool isRelation(const Token& t) {
    return t.type == Tok::Symbol &&
           (t.text == "=" || t.text == "<" || t.text == ">" || t.text == "<=" || t.text == ">=");
}

// ---------------------------------------------------------------- parser

NodePtr makeNumber(double v) {
    auto n = makeNode(Node::Number);
    n->number = v;
    return n;
}
NodePtr makeNode(Node::Type type, std::string name) {
    auto n = std::make_unique<Node>(Node{type});
    n->name = std::move(name);
    return n;
}

namespace {

NodePtr makeOp(Op op, NodePtr a, NodePtr b = nullptr) {
    auto n = makeNode(Node::Operation);
    n->op = op;
    n->kids.push_back(std::move(a));
    if (b) n->kids.push_back(std::move(b));
    return n;
}

struct DerivativeOperation {
    std::string variable;
    int count;
    std::size_t length; // in tokens
};

std::optional<DerivativeOperation> readDerivative(std::span<const Token> tokens) {
    std::size_t at = 0;
    auto is = [&](Tok type, const char* text) {
        return at < tokens.size() && tokens[at].type == type && tokens[at].text == text;
    };
    auto accept = [&](Tok type, const char* text) { return is(type, text) && ++at; };
    // 0 if it isn't a whole number up to 10
    auto order = [&]() -> int {
        if (!accept(Tok::Symbol, "^")) return 1;
        const bool braces = accept(Tok::Symbol, "{");
        const double v = at < tokens.size() && tokens[at].type == Tok::Number ? tokens[at].number : 0;
        ++at;
        if (braces && !accept(Tok::Symbol, "}")) return 0;
        return v == std::floor(v) && v >= 1 && v <= 10 ? int(v) : 0;
    };
    if (!accept(Tok::Name, "d")) return std::nullopt;
    const int count = order();
    if (count == 0 || !accept(Tok::Symbol, "/") || !accept(Tok::Name, "d")) return std::nullopt;
    if (at >= tokens.size() || tokens[at].type != Tok::Name || isConstantName(tokens[at].text))
        return std::nullopt;
    const std::string& variable = tokens[at++].text;
    if (order() != count) return std::nullopt;
    return DerivativeOperation{variable, count, at};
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
        for (const char* closing : {")", "}", "]"})
            if (isSymbol(closing)) fail(std::string("Unmatched '") + closing + "'");
        unexpected();
    }
    [[noreturn]] void unexpected() const {
        const std::string& s = peek().text;
        if (peek().type == Tok::Symbol && (s == "^" || s == "_")) {
            if (at_ == 0 || !endsOperand(tokens_[at_ - 1])) fail("Nothing before '" + s + "'");
            if (s == "^") fail("There's a superscript already. Use parentheses, as in (x^2)^3");
            fail("Only a name can have a subscript, and just one, before any superscript: x_1^2");
        }
        // The top of a fraction isn't there yet.
        if (s == "/" && (at_ == 0 || !endsOperand(tokens_[at_ - 1]))) fail("Expression is incomplete");
        fail("Unexpected '" + s + "'");
    }
    void expect(const char* s) {
        if (isSymbol("^") || isSymbol("_")) unexpected();
        if (!accept(s)) fail(std::string("Missing '") + s + "'");
    }

    // |...| nests ambiguously; inside bars, a bar that could close them does.
    template <class F> auto withBars(bool inside, F parse) {
        const bool saved = std::exchange(insideBars_, inside);
        auto result = parse();
        insideBars_ = saved;
        return result;
    }

    // Inside parentheses of any kind, `d` followed by a name isn't the end of an integral.
    template <class F> auto enclosed(F parse) {
        const int saved = std::exchange(integrals_, 0);
        auto result = withBars(false, parse);
        integrals_ = saved;
        return result;
    }

    // An expression, or a comparison of several.
    NodePtr item() {
        NodePtr first = expression();
        if (!isRelation(peek())) return first;
        auto n = makeNode(Node::Comparison);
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
        return enclosed([&] {
            auto n = makeNode(Node::Piecewise);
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

    // After ^ or _: braces that only group, as in x^{2 + 1}, or something short.
    template <class F> NodePtr script(F otherwise) {
        if (!isSymbol("{")) return otherwise();
        const std::size_t start = at_++;
        NodePtr inner = enclosed([&] { return item(); });
        if (inner->type != Node::Comparison) {
            expect("}");
            return inner;
        }
        at_ = start; // it's piecewise
        return otherwise();
    }
    NodePtr superscript() { return script([&] { return exponent(); }); }
    NodePtr subscript() {
        return script([&]() -> NodePtr {
            if (accept("-")) return makeOp(Op::Neg, primary());
            return primary();
        });
    }

    std::string variable() {
        if (peek().type != Tok::Name || isConstantName(peek().text)) fail("Expected a variable");
        return tokens_[at_++].text;
    }

    NodePtr expression() {
        DepthGuard guard(depth_);
        if (peek().type == Tok::Name && at_ + 1 < tokens_.size() && tokens_[at_ + 1].text == "->") {
            const std::string name = variable();
            if (name == "x" || name == "y") fail("An action can't change x or y");
            ++at_;
            auto n = makeNode(Node::Assign, name);
            n->kids.push_back(expression());
            return n;
        }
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
            else if (accept("cross")) {
                auto n = makeNode(Node::ListFunction, "cross");
                n->kids.push_back(std::move(left));
                n->kids.push_back(unary());
                left = std::move(n);
            } else return left;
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
        case Tok::Name: return !endsIntegral();
        case Tok::Function: return allowFunctions;
        case Tok::Symbol: return isSymbol("(") || isSymbol("{") || isSymbol("[") || (isSymbol("|") && !insideBars_);
        case Tok::End: return false;
        }
        return false;
    }

    // At the "dx" that closes an integral.
    bool endsIntegral() const {
        return integrals_ > 0 && peek().type == Tok::Name && peek().text == "d" &&
               at_ + 1 < tokens_.size() && tokens_[at_ + 1].type == Tok::Name;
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
            } else if (accept("°")) {
                base = makeOp(Op::Mul, std::move(base), makeNode(Node::ListFunction, "°"));
            } else if (accept(".")) {
                const Token member = peek();
                // A test's .p is only a function there, as anything else can be called p.
                if (member.type == Tok::Function || member.text == "p") { // L.total
                    const int place = int(at_++);
                    std::vector<NodePtr> args;
                    args.push_back(std::move(base));
                    if (accept("("))
                        for (NodePtr& arg : arguments()) args.push_back(std::move(arg));
                    base = apply(member.text, std::move(args), nullptr);
                    if (base->type == Node::ListFunction) base->count = place;
                    continue;
                }
                if (member.text != "x" && member.text != "y" && member.text != "z") fail("Expected .x, .y or .z");
                ++at_;
                auto n = makeNode(Node::Member, member.text);
                n->kids.push_back(std::move(base));
                base = std::move(n);
            } else if (isSymbol("[") && indexable(*base)) {
                ++at_;
                auto n = makeNode(Node::Index);
                n->kids.push_back(std::move(base));
                n->kids.push_back(brackets(true));
                base = std::move(n);
            } else {
                break;
            }
        }
        if (accept("^")) return makeOp(Op::Pow, std::move(base), superscript());
        return base;
    }

    // [ after anything but a number is an index; 2[1, 2, 3] multiplies.
    static bool indexable(const Node& n) { return n.type != Node::Number; }

    // After '[': items of a list. As an index, a single item stands for itself.
    NodePtr brackets(bool index) {
        return enclosed([&] {
            auto list = makeNode(Node::List);
            if (accept("]")) return list;
            for (;;) {
                if (accept("...")) {
                    if (list->kids.empty()) fail("Nothing before '...'");
                    list->kids.push_back(makeNode(Node::Ellipsis));
                    accept(","); // [1, 2, ..., 9] means the same as [1, 2...9]
                    // L[3...] goes to the end.
                    if (index && isSymbol("]")) break;
                    list->kids.push_back(expression());
                    if (!accept(",")) break;
                    continue;
                }
                list->kids.push_back(index ? item() : expression());
                if (isSymbol("...")) continue;
                if (!accept(",")) break;
            }
            if (!index && list->kids.size() == 1 && accept("for")) {
                list->type = Node::Comprehension;
                bindings(*list);
            }
            expect("]");
            if (index && list->kids.size() == 1) return std::move(list->kids[0]);
            return list;
        });
    }

    // a = ..., b = ...
    void bindings(Node& n) {
        do {
            n.names.push_back(variable());
            if (!accept("=")) fail("Expected '=' after '" + n.names.back() + "'");
            n.kids.push_back(expression());
        } while (accept(","));
    }

    // After "sum", "prod" or "int"
    NodePtr loop(const std::string& name) {
        auto n = makeNode(Node::Loop);
        if (name == "int") {
            n->op = Op::Integral;
            if (!accept("_")) fail("Write integrals like int_{0}^{1} x^2 dx");
            n->kids.push_back(subscript());
            if (!accept("^")) fail("The integral needs an upper limit, as in int_{0}^{1}");
            n->kids.push_back(superscript());
            ++integrals_;
            n->kids.push_back(expression());
            --integrals_;
            if (peek().text != "d") fail("The integral needs to end with dx or similar");
            ++at_;
            n->name = variable();
            return n;
        }
        n->op = name == "sum" ? Op::Sum : Op::Product;
        const std::string example = "Write it like " + name + "_{n=1}^{5} n^2";
        if (!accept("_") || !accept("{")) fail(example);
        n->name = variable();
        if (!accept("=")) fail(example);
        n->kids.push_back(enclosed([&] { return expression(); }));
        if (!accept("}") || !accept("^")) fail(example);
        n->kids.push_back(superscript());
        n->kids.push_back(term());
        return n;
    }

    // d/dx, or d^2/dx^2. Returns nothing if that isn't what follows.
    NodePtr derivative() {
        const auto operation = readDerivative(tokens_.subspan(at_));
        if (!operation) return nullptr;
        auto n = makeNode(Node::Derivative, operation->variable);
        n->count = operation->count;
        n->begin = peek().begin;
        at_ += operation->length;
        n->kids.push_back(term());
        n->end = tokens_[at_ - 1].end;
        return n;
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
        // Braces around an exponent don't show, so don't mention them.
        const bool opened = at_ > 0 && (tokens_[at_ - 1].text == "(" || tokens_[at_ - 1].text == ",");
        if (t.type == Tok::End || (at_ > 0 && isSymbol("}")) ||
            (opened && (isSymbol(")") || isSymbol(","))))
            fail("Expression is incomplete");
        if (t.type == Tok::Name && t.text == "d")
            if (NodePtr n = derivative()) return n;
        ++at_;
        if (t.type == Tok::Number) {
            NodePtr n = makeNumber(t.number);
            n->begin = t.begin;
            n->end = t.end;
            return n;
        }
        if (t.type == Tok::Function) return builtin(t.text);
        if (t.type == Tok::Name) {
            const bool isParam = std::find(params_.begin(), params_.end(), t.text) != params_.end();
            auto n = makeNode(Node::Name, t.text);
            if (!isParam && functions_.contains(t.text)) {
                n->type = Node::Call;
                while (accept("'")) ++n->count;
                if (!accept("(")) fail("'" + t.text + "' is a function; write " + t.text + "(...)");
                n->kids = arguments();
                if (n->count > 0) n->begin = t.begin, n->end = tokens_[at_ - 1].end;
            } else if (isSymbol("'")) {
                fail("'" + t.text + "' isn't a function, so it has no derivative");
            }
            return n;
        }
        if (t.text == "(") {
            auto items = arguments();
            if (items.empty()) fail("Nothing between '(' and ')'");
            if (items.size() == 1) return std::move(items[0]);
            if (items.size() > 3) fail("A point needs 2 or 3 coordinates");
            auto n = makeNode(Node::Tuple);
            n->kids = std::move(items);
            return n;
        }
        if (t.text == "|") {
            NodePtr inner = withBars(true, [&] { return expression(); });
            expect("|");
            return makeOp(Op::Abs, std::move(inner));
        }
        if (t.text == "{") return piecewise();
        if (t.text == "[") return brackets(false);
        --at_;
        unexpected();
    }

    // After '(': comma-separated expressions and the closing ')'.
    std::vector<NodePtr> arguments() {
        return enclosed([&] {
            std::vector<NodePtr> args;
            if (accept(")")) return args;
            do args.push_back(expression());
            while (accept(","));
            if (args.size() == 1 && accept("with")) {
                auto n = makeNode(Node::With);
                n->kids.push_back(std::move(args[0]));
                bindings(*n);
                args[0] = std::move(n);
            }
            expect(")");
            return args;
        });
    }

    NodePtr builtin(std::string name) {
        if (isLoopName(name)) return loop(name);
        const int place = int(at_);
        NodePtr base, exp;
        if (name == "log" && accept("_")) base = subscript();
        if (accept("^")) { // sin^2(x)
            exp = superscript();
            const bool minusOne = exp->type == Node::Operation && exp->op == Op::Neg &&
                                  exp->kids[0]->type == Node::Number && exp->kids[0]->number == 1;
            const Builtin* b = findBuiltin(name);
            if (minusOne && b && b->inverse) {
                name = b->inverse;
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
        if (result->type == Node::ListFunction) result->count = place;
        return exp ? makeOp(Op::Pow, std::move(result), std::move(exp)) : std::move(result);
    }

    static NodePtr apply(const std::string& name, std::vector<NodePtr> args, NodePtr base) {
        if (args.empty() && needsArguments(name)) fail("'" + name + "' needs an argument");
        auto wants = [&](std::size_t count) { checkCount(name, args.size(), count); };
        const Builtin* b = findBuiltin(name);
        const bool folds = b && (b->op == Op::Min || b->op == Op::Max || b->op == Op::Gcd ||
                                 b->op == Op::Lcm);
        const bool ofShape = name == "midpoint" && args.size() == 1;
        if (!b || ofShape || (folds && args.size() == 1)) {
            auto n = makeNode(Node::ListFunction, name);
            n->kids = std::move(args);
            return n;
        }
        const Op op = b->op;
        if (folds) {
            NodePtr acc = std::move(args[0]);
            for (std::size_t i = 1; i < args.size(); ++i)
                acc = makeOp(op, std::move(acc), std::move(args[i]));
            return acc;
        }
        if (name == "arctan" && args.size() == 2) // arctan(y, x), as in Desmos
            return makeOp(Op::Atan2, std::move(args[0]), std::move(args[1]));
        if (name == "log" && args.size() == 2) base = std::move(args[1]), args.pop_back();
        if (name == "distance") {
            wants(2);
            return makeOp(Op::Abs, makeOp(Op::Sub, std::move(args[0]), std::move(args[1])));
        }
        if (name == "root") { // root(3, x)
            if (args.size() != 2) fail("Write roots like root(3, x)");
            const double index = args[0]->type == Node::Number ? args[0]->number : 0;
            if (index == 2) return makeOp(Op::Sqrt, std::move(args[1]));
            if (index == 3) return makeOp(Op::Cbrt, std::move(args[1]));
            return makeOp(Op::Pow, std::move(args[1]),
                          makeOp(Op::Div, makeNumber(1), std::move(args[0])));
        }
        if (name == "midpoint") {
            wants(2);
            return makeOp(Op::Div, makeOp(Op::Add, std::move(args[0]), std::move(args[1])),
                          makeNumber(2));
        }
        if (op >= Op::Add && op <= Op::Permute) {
            wants(2);
            return makeOp(op, std::move(args[0]), std::move(args[1]));
        }
        wants(1);
        if (base)
            return makeOp(Op::Div, makeOp(Op::Ln, std::move(args[0])),
                          makeOp(Op::Ln, std::move(base)));
        if (b->reciprocal == Reciprocal::Argument)
            args[0] = makeOp(Op::Div, makeNumber(1), std::move(args[0]));
        NodePtr result = makeOp(op, std::move(args[0]));
        if (b->reciprocal == Reciprocal::Result)
            return makeOp(Op::Div, makeNumber(1), std::move(result));
        return result;
    }

    std::span<const Token> tokens_;
    std::size_t at_ = 0;
    const std::set<std::string>& functions_;
    const std::vector<std::string>& params_;
    int depth_ = 0;
    bool insideBars_ = false;
    int integrals_ = 0; // that the current position is directly inside of
};

} // namespace

bool startsDerivative(std::span<const Token> tokens) { return readDerivative(tokens).has_value(); }

std::vector<NodePtr> parseList(std::span<const Token> tokens, const std::set<std::string>& functions,
                               const std::vector<std::string>& params) {
    return Parser(tokens, functions, params).parseList();
}

std::vector<NodePtr> parseConditions(std::span<const Token> tokens,
                                     const std::set<std::string>& functions) {
    return Parser(tokens, functions, {}).parseConditions();
}

} // namespace desmic
