#include "expression.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <utility>

#include "compiler.h"
#include "parser.h"
#include "regression.h"

namespace desmic {
namespace {

using Val = Compiler::Val;
using Env = Compiler::Env;
using Tokens = std::span<const Token>;

constexpr std::size_t kMaxCurves = 500;

struct Relation {
    std::size_t index; // among the tokens
    std::string text;
};

struct Statement {
    std::vector<Token> tokens;
    std::vector<Relation> relations; // those outside parentheses of any kind
    std::string defines;             // name of the variable or function it defines
    std::vector<std::string> params;
    bool polar = false; // r = f(θ), or r = f(θ, z) in 3D
    bool spherical = false; // ρ = f(θ, φ)
    std::string error;
};

bool canDefine(const Token& t, bool space = false) {
    return t.type == Tok::Name && t.text != "x" && t.text != "y" && !(space && t.text == "z") &&
           !isConstantName(t.text);
}

Statement readStatement(const std::string& line, bool space = false) {
    Statement s;
    if (isNote(line)) return s;
    try {
        s.tokens = tokenize(line);
        const auto& t = s.tokens;
        int depth = 0;
        for (std::size_t i = 0; i < t.size(); ++i) {
            depth += nesting(t[i]);
            if (depth == 0 && (isRelation(t[i]) || t[i].text == "~"))
                s.relations.push_back({i, t[i].text});
        }
        if (s.relations.empty()) return s;
        if (s.relations[0].index == 0) fail("Nothing before '" + s.relations[0].text + "'");
        if (s.relations.size() > 1) {
            for (const Relation& r : s.relations) {
                if (r.text == "~") fail("'~' can't be combined with other relations");
                if (r.text == "=")
                    fail(s.relations[0].text == "=" && s.relations[1].text == "="
                             ? "More than one '='"
                             : "'=' can't be combined with an inequality");
            }
            return s;
        }
        if (s.relations[0].text != "=" || !canDefine(t[0], space)) return s;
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

bool isBlank(const std::string& text) { return text.find_first_not_of(' ') == std::string::npos; }

std::size_t usedRows(const Column& column) {
    std::size_t rows = column.cells.size();
    while (rows > 0 && isBlank(column.cells[rows - 1])) --rows;
    return rows;
}

// Names in an expression that could be parameters of a regression.
void collectNames(const Node& n, std::set<std::string> bound, std::set<std::string>& names) {
    if (n.type == Node::Name && !bound.contains(n.name) && !isConstantName(n.name))
        names.insert(n.name);
    std::set<std::string> inner = bound;
    for (const std::string& name : n.names) inner.insert(name);
    if (n.type == Node::Loop) inner.insert(n.name);
    for (const NodePtr& kid : n.kids) collectNames(*kid, inner, names);
}

NodePtr parseSingle(Tokens tokens, const std::set<std::string>& functions) {
    auto list = parseList(tokens, functions);
    if (list.size() != 1) fail("Unexpected ','");
    return std::move(list[0]);
}

struct Context {
    const Definitions& defs;
    const std::set<std::string>& functions;
    bool degrees, simplify;
    std::uint64_t seed = 0;
    bool complex = false, space = false;

    Compiler compiler() const { return Compiler(defs, degrees, simplify, seed, 0, complex, space); }
};

std::string valueText(double v) {
    if (std::isnan(v)) return "0/0";
    if (std::isinf(v)) return v < 0 ? "-infty" : "infty";
    return formatNumber(v);
}

// ---------------------------------------------------------------- colors

using Rgb = std::array<double, 3>;

Rgb fromOklab(double l, double a, double b) {
    const double p = l + 0.3963377774 * a + 0.2158037573 * b, q = l - 0.1055613458 * a - 0.0638541728 * b;
    const double r = l - 0.0894841775 * a - 1.2914855480 * b;
    const double x = p * p * p, y = q * q * q, z = r * r * r;
    auto encoded = [](double v) { return v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1 / 2.4) - 0.055; };
    return {encoded(4.0767416621 * x - 3.3077115913 * y + 0.2309699292 * z),
            encoded(-1.2684380046 * x + 2.6097574011 * y - 0.3413193965 * z),
            encoded(-0.0041960863 * x - 0.7034186147 * y + 1.7076147010 * z)};
}

std::array<float, 3> colorFrom(const std::string& function, double a, double b, double c) {
    Rgb color{a / 255, b / 255, c / 255};
    const double radians = 3.14159265358979323846 / 180;
    if (function == "oklab") color = fromOklab(a, b, c);
    if (function == "oklch") color = fromOklab(a, b * std::cos(c * radians), b * std::sin(c * radians));
    if (function == "hsv") {
        b = std::clamp(b, 0.0, 1.0);
        for (int i = 0; i < 3; ++i) {
            const double turn = std::fmod((i == 0 ? 5 : i == 1 ? 3 : 1) + std::fmod(a, 360) / 60 + 6, 6);
            color[std::size_t(i)] = c * (1 - b * std::clamp(std::min(turn, 4 - turn), 0.0, 1.0));
        }
    }
    std::array<float, 3> result{};
    for (std::size_t i = 0; i < 3; ++i)
        result[i] = std::isfinite(color[i]) ? float(std::clamp(color[i], 0.0, 1.0)) : 0;
    return result;
}

// ---------------------------------------------------------------- one line

class StatementAnalyzer {
public:
    // `copy` tells apart lines with the same text, which have different random numbers.
    StatementAnalyzer(const Statement& s, const Input& input, const Context& context,
                      Analysis& result, std::size_t copy = 0)
        : s_(s), input_(input), context_(context), defs_(context.defs), result_(result),
          c_(defs_, context.degrees, context.simplify, context.seed,
             mixed(mixed(context.seed, copy), hashOf(input.text)), context.complex, context.space) {}

    void run() {
        if (!input_.columns.empty()) return table();
        if (!s_.defines.empty()) return definition();
        Tokens body = Tokens(s_.tokens).first(s_.tokens.size() - 1); // without the End
        takeRestrictions(body);
        if (s_.polar) return polar(body.subspan(2));
        if (s_.spherical) return spherical(body.subspan(2));
        if (s_.relations.empty()) return plain(body);

        std::size_t start = 0;
        for (std::size_t i = 0; i <= s_.relations.size(); ++i) {
            const bool last = i == s_.relations.size();
            const std::size_t end = last ? body.size() : s_.relations[i].index;
            if (start == end) fail("Nothing after '" + s_.relations[i - 1].text + "'");
            sides_.push_back(single(body.subspan(start, end - start)));
            start = end + 1;
        }
        relation();
    }

    // For y_1 ~ f(x_1, a, b): finds a and b. The definitions don't include them yet.
    void regression() {
        const std::size_t at = s_.relations[0].index;
        const Tokens all = Tokens(s_.tokens).first(s_.tokens.size() - 1);
        if (at + 1 == all.size()) fail("Nothing after '~'");
        const NodePtr left = single(all.first(at)), right = single(all.subspan(at + 1));
        std::set<std::string> names;
        collectNames(*left, {}, names);
        collectNames(*right, {}, names);
        std::vector<std::string> unknown;
        for (const std::string& name : names) {
            if (name == "x" || name == "y" || (context_.space && name == "z"))
                fail("Regressions work with lists, like y_1 ~ m x_1 + b");
            if (!defs_.contains(name) && !(context_.complex && name == "i")) unknown.push_back(name);
        }
        if (left->type == Node::Name && !defs_.contains(left->name)) {
            throw Failure{"'" + left->name + "' isn't defined; it should be a list of values", ""};
        }
        if (unknown.empty()) fail("There's no undefined variable to find a value for");
        if (unknown.size() > 20) fail("Too many variables to find");

        Env env;
        std::vector<int> parameters;
        for (const std::string& name : unknown) {
            parameters.push_back(c_.parameter());
            env.insert_or_assign(name, parameters.back());
        }
        const Val a = c_.lower(*left, env), b = c_.lower(*right, env);
        std::vector<int> residuals;
        std::vector<double> targets;
        c_.broadcast({a, b}, [&](const std::vector<Val>& v) -> Val {
            const int l = c_.number(v[0]), r = c_.number(v[1]);
            const int residual = c_.binary(Op::Sub, l, r);
            // Leave out what's undefined, such as empty cells.
            const bool useless = c_.isConstant(residual) && std::isnan(c_.constantValue(residual));
            if (!useless) {
                residuals.push_back(residual);
                targets.push_back(c_.isConstant(l) ? c_.constantValue(l) : kNaN);
            }
            return 0;
        });
        if (residuals.empty()) fail("There's no data to fit");

        Compiler::Evaluator evaluator(c_, residuals, parameters);
        const Fit& found = remembered(evaluator, residuals.size(), unknown.size());
        if (!found.found) fail("Couldn't find values that fit");

        result_.kind = Kind::Regression;
        for (std::size_t i = 0; i < unknown.size(); ++i)
            result_.fitted.emplace_back(unknown[i], found.parameters[i]);
        double mean = 0, spread = 0;
        for (double t : targets) mean += t / double(targets.size());
        for (double t : targets) spread += (t - mean) * (t - mean);
        result_.rSquared = 1 - found.error / spread;
        fittedCurve(*left, *right, names, unknown);
    }

    // The line with its derivatives written out, or nothing if there are none.
    std::string written(std::string text, const std::string& newName) {
        const std::size_t size = s_.tokens.size() - 1;
        std::size_t end = size; // of what's in front of restrictions
        std::vector<NodePtr> parts;
        auto parse = [&](std::size_t from, std::size_t to) {
            for (NodePtr& n : parseList(Tokens(s_.tokens).subspan(from, to - from),
                                        context_.functions, s_.params))
                parts.push_back(std::move(n));
        };
        if (!s_.defines.empty()) {
            parse(s_.relations[0].index + 1, size);
        } else {
            Tokens body = Tokens(s_.tokens).first(size);
            takeRestrictions(body);
            end = body.size();
            std::size_t start = 0;
            for (const Relation& r : s_.relations) parse(std::exchange(start, r.index + 1), r.index);
            parse(start, end);
            for (auto& group : restrictions_)
                for (NodePtr& n : group) parts.push_back(std::move(n));
        }
        struct Found {
            const Node* node;
            std::set<std::string> locals;
        };
        std::vector<Found> found;
        auto look = [&](auto& self, const Node& n, std::set<std::string> locals) -> void {
            if (isDerivative(n)) return found.push_back({&n, std::move(locals)});
            locals.insert(n.names.begin(), n.names.end());
            if (n.type == Node::Loop) locals.insert(n.name);
            for (const NodePtr& kid : n.kids) self(self, *kid, locals);
        };
        for (const NodePtr& n : parts) look(look, *n, {s_.params.begin(), s_.params.end()});
        if (found.empty()) return {};

        // From the last to the first, so that positions in front of it stay the same.
        std::sort(found.begin(), found.end(),
                  [](const Found& a, const Found& b) { return a.node->begin > b.node->begin; });
        bool hasTheta = false;
        for (const Token& t : s_.tokens)
            hasTheta |= t.text == "theta" &&
                        std::none_of(found.begin(), found.end(), [&](const Found& f) {
                            return t.begin >= f.node->begin && t.end <= f.node->end;
                        });
        for (const Found& f : found) {
            std::string formula = formulaOf(*f.node, f.locals);
            hasTheta |= formula.find("theta") != formula.npos;
            // Without θ, it would turn from a curve into a variable.
            if (s_.polar && !hasTheta && &f == &found.back()) formula += "+0theta";
            const auto first = std::find_if(s_.tokens.begin(), s_.tokens.end(),
                                            [&](const Token& t) { return t.begin >= f.node->begin; });
            const auto after = std::find_if(first, s_.tokens.end(),
                                            [&](const Token& t) { return t.begin >= f.node->end; });
            const bool isLast = after - s_.tokens.begin() == std::ptrdiff_t(end);
            text.replace(f.node->begin, f.node->end - f.node->begin,
                         fitted(formula, first == s_.tokens.begin() ? nullptr : &first[-1],
                                isLast ? s_.tokens.back() : *after));
        }
        if (!s_.defines.empty()) text.replace(s_.tokens[0].begin, s_.tokens[0].end - s_.tokens[0].begin, newName);
        return text;
    }

private:
    std::string formulaOf(const Node& derivative, const std::set<std::string>& locals) const {
        using Keep = Compiler::Keep;
        // As much as possible keeps its name. Some things need values though, like the size of
        // a list.
        for (const Keep keep : {Keep::Lists, Keep::Loops, Keep::Variables, Keep::Constants}) {
            try {
                Compiler c(defs_, context_.degrees, true, 0, 0, context_.complex, context_.space);
                const Env env = c.keep(keep, locals);
                return c.write(c.lower(derivative, env));
            } catch (const Failure&) {
            }
        }
        Compiler c(defs_, context_.degrees, true, 0, 0, context_.complex, context_.space);
        const Env env = c.keep(Keep::Locals, locals);
        return c.write(c.lower(derivative, env));
    }

    // With parentheses if it needs them between these tokens.
    static std::string fitted(const std::string& formula, const Token* before, const Token& after) {
        auto isOneOf = [](const Token& t, std::initializer_list<const char*> symbols) {
            return t.type == Tok::Symbol && std::any_of(symbols.begin(), symbols.end(),
                                                        [&](const char* s) { return t.text == s; });
        };
        const auto tokens = tokenize(formula);
        const bool product = before && isOneOf(*before, {"*", "/"});
        const bool productAfter = isOneOf(after, {"*", "/"});
        bool isSum = false, isPoint = tokens[0].text == "(";
        int depth = 0;
        for (std::size_t i = 0; i + 1 < tokens.size(); ++i) {
            depth += nesting(tokens[i]);
            isSum |= depth == 0 && isOneOf(tokens[i], {"+", "-"});
            isPoint &= depth > 0 || i + 2 == tokens.size();
        }
        if (isPoint) return formula;
        const bool sign = before && isOneOf(*before, {"+", "-"});
        const bool open = !before || isRelation(*before) || sign || product ||
                          isOneOf(*before, {"(", "[", "{", ",", ":", "...", "with", "for"});
        const bool closed = after.type == Tok::End || isRelation(after) || productAfter ||
                            isOneOf(after, {")", "]", "}", ",", ":", "...", "+", "-", "with", "for"});
        const bool single = tokens.size() == 2; // and the end
        if (open && closed && (single || !(product || productAfter || (sign && isSum)))) return formula;
        // Something like sin f'(x)^2, where parentheses would end what the sine is of
        const bool argument = before && before->type == Tok::Function && !closed;
        return (argument ? "1(" : "(") + formula + ")";
    }

    NodePtr single(Tokens tokens) const { return parseSingle(tokens, context_.functions); }

    // Fitting takes a while, and most edits elsewhere don't change the outcome.
    static const Fit& remembered(Compiler::Evaluator& evaluator, std::size_t residuals,
                                 std::size_t unknown) {
        struct Entry {
            std::vector<double> key;
            Fit fit;
        };
        thread_local std::vector<Entry> memory;
        thread_local std::size_t oldest = 0;
        std::vector<double> key = evaluator.key();
        auto same = [](double a, double b) { return a == b || (a != a && b != b); };
        for (const Entry& e : memory)
            if (std::equal(e.key.begin(), e.key.end(), key.begin(), key.end(), same)) return e.fit;
        Entry entry{key, fit([&](const std::vector<double>& p, std::vector<double>& out) {
                                 evaluator.run(p, out);
                             }, unknown, residuals * 8)};
        if (memory.size() < 16) return memory.emplace_back(std::move(entry)).fit;
        oldest = (oldest + 1) % memory.size();
        return (memory[oldest] = std::move(entry)).fit;
    }

    // If a single list is on the right, the fit can be drawn with x in its place.
    void fittedCurve(const Node& left, const Node& right, const std::set<std::string>& names,
                     const std::vector<std::string>& unknown) {
        if (left.type != Node::Name) return;
        std::string input;
        Compiler c = context_.compiler();
        Env env;
        for (std::size_t i = 0; i < unknown.size(); ++i)
            env.insert_or_assign(unknown[i], c.constant(result_.fitted[i].second));
        try {
            for (const std::string& name : names) {
                if (name == left.name || env.contains(name)) continue;
                if (!c.expand(name, defs_.at(name), {}).isList()) continue;
                if (!input.empty()) return;
                input = name;
            }
            if (input.empty()) return;
            env.insert_or_assign(input, c.x());
            const Val v = c.lower(right, env);
            if (v.isList() || v.isPoint()) return;
            const int f = c.number(v);
            Curve curve;
            curve.boundaries.push_back({Boundary::YofX, c.emit(f), {}, false, c.waves(f)});
            result_.curve = std::make_shared<const Curve>(std::move(curve));
        } catch (const Failure&) {
            // It just isn't drawn.
        }
    }

    // ------------------------------------------------------------ restrictions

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
            if (!endsOperand(body[open - 1])) return; // part of an expression, e.g. 1 + {x > 0}
            restrictions_.push_back(parseConditions(
                body.subspan(open + 1, body.size() - open - 2), context_.functions));
            body = body.first(open);
        }
    }

    // As a condition for each member of a family. For lists of points, this is called for each one, and
    // mostly has the same result: `{L > 2}` doesn't depend on where a point is.
    Val restriction(const Env& env) {
        if (!restrictionNames_) {
            restrictionNames_.emplace();
            for (const auto& group : restrictions_)
                for (const NodePtr& condition : group) collectNames(*condition, {}, *restrictionNames_);
        }
        std::vector<std::optional<Val>> uses;
        for (const std::string& name : *restrictionNames_) {
            const auto found = env.find(name);
            uses.push_back(found == env.end() ? std::nullopt : std::optional(found->second));
        }
        if (lastRestriction_ && uses == lastUses_) return *lastRestriction_;
        const std::uint64_t drawn = c_.randomNumbers();
        const Val all = newRestriction(env);
        lastUses_ = std::move(uses);
        // Each point has its own random numbers.
        lastRestriction_ = c_.randomNumbers() == drawn ? std::optional(all) : std::nullopt;
        return all;
    }
    Val newRestriction(const Env& env) {
        Val all = c_.always();
        for (const auto& group : restrictions_) {
            std::optional<Val> any;
            for (const NodePtr& condition : group) {
                const Val holds = c_.lower(*condition, env);
                any = !any ? holds
                           : c_.broadcast({*any, holds}, [&](const std::vector<Val>& v) -> Val {
                                 return c_.either(v[0].x, v[1].x);
                             });
            }
            all = c_.broadcast({all, *any}, [&](const std::vector<Val>& v) -> Val {
                return c_.both(v[0].x, v[1].x);
            });
        }
        return all;
    }
    int restricted(int condition, int value) {
        return c_.select(condition, value, c_.undefined());
    }

    // How many curves there are, if any of these are lists.
    std::size_t familySize(const std::vector<Val>& values) const {
        std::optional<std::size_t> size;
        for (const Val& v : values)
            if (v.isList()) size = std::min(size.value_or(c_.length(v)), c_.length(v));
        if (size.value_or(1) > kMaxCurves) fail("At most 500 curves fit on one line");
        return size.value_or(1);
    }

    // ------------------------------------------------------------ equations

    // If one side is just y and the other doesn't involve it, returns the other. The
    // same for x.
    int solvedFor(int coordinate, int a, int b) {
        for (const auto& [lone, other] : {std::pair(a, b), std::pair(b, a)})
            if (lone == coordinate && !c_.uses(other, coordinate)) return other;
        return -1;
    }

    // The line where sides a and b are equal, drawn where `where` holds. Adds
    // nothing if they're equal everywhere or nowhere.
    template <class Where>
    void addBoundary(Curve& curve, int a, int b, bool strict, Where where) {
        for (const bool forY : {true, false}) {
            const int value = solvedFor(forY ? c_.y() : c_.x(), a, b);
            if (value < 0) continue;
            const int shown = restricted(where(Env{{forY ? "y" : "x", value}}), value);
            Program p = c_.emit(shown);
            if (forY ? p.usesY : p.usesX) continue;
            curve.boundaries.push_back(
                {forY ? Boundary::YofX : Boundary::XofY, std::move(p), {}, strict, c_.waves(shown)});
            return;
        }
        const int difference = c_.binary(Op::Sub, a, b), condition = where(Env{});
        if (c_.isConstant(difference)) return;
        if (!c_.isConstant(condition))
            curve.boundaries.push_back({Boundary::Implicit, c_.emit(difference),
                                        c_.emitCondition(condition), strict});
        else if (c_.constantValue(condition) != 0)
            curve.boundaries.push_back({Boundary::Implicit, c_.emit(difference), {}, strict});
    }

    // Equations and inequalities. Only the latter fill a region.
    void relation() {
        const auto& relations = s_.relations;
        const bool isEquation = relations[0].text == "=";
        for (const Relation& r : relations)
            if (r.text[0] != relations[0].text[0])
                fail("Chained inequalities must point the same way");
        std::vector<Val> sides;
        for (const NodePtr& side : sides_) sides.push_back(c_.withoutAngles(c_.lower(*side, {})));
        std::vector<Val> all = sides;
        all.push_back(restriction({}));
        const std::size_t size = familySize(all);
        for (const Val& side : sides)
            for (const Val& v : c_.items(side))
                if (isNeverReal(v)) fail("Both sides need real numbers; try real(...), imag(...) or |...|");

        Curve curve;
        const bool flat = isFlat(all);
        bool usesCoordinates = size == 0;
        for (std::size_t k = 0; k < size; ++k) {
            auto side = [&](std::size_t i, const Env& env) {
                return c_.number(
                    c_.item(env.empty() ? sides[i] : c_.lower(*sides_[i], env), k));
            };
            // Every comparison except `skip`, with strict ones including their edge.
            auto others = [&](std::size_t skip, const Env& env, bool restricted = true) {
                int holds = restricted ? c_.item(restriction(env), k).x : c_.always();
                for (std::size_t i = 0; i < relations.size(); ++i)
                    if (i != skip)
                        holds = c_.both(holds, c_.compare(relations[i].text.substr(0, 1) + "=",
                                                          side(i, env), side(i + 1, env)));
                return holds;
            };
            int region = c_.item(all.back(), k).x;
            for (std::size_t i = 0; i < relations.size(); ++i) {
                const std::string& relation = relations[i].text;
                const int a = side(i, {}), b = side(i + 1, {});
                region = c_.both(region, c_.compare(relation, a, b));
                if (c_.isConstant(a) && c_.isConstant(b)) continue;
                usesCoordinates = true;
                if (!flat) addSurface(curve.space, a, b, others(i, {}));
                else addBoundary(curve, a, b, !isEquation && relation.size() == 1,
                                 [&](const Env& env) { return others(i, env); });
            }
            if (!isEquation && flat) curve.regions.push_back(c_.emitCondition(region));
            else if (!isEquation) {
                curve.space.solids.push_back(emitCondition(region));
                // Where the restriction cuts it off
                const int kept = c_.item(all.back(), k).x;
                for (const auto& [a, b, rest] : c_.boundsOf(kept))
                    addSurface(curve.space, a, b, c_.both(others(relations.size(), {}, false), rest));
            }
        }
        if (!usesCoordinates) fail(context_.space ? "There's no x, y or z to graph" : "There's no x or y to graph");
        result_.canExtend = context_.space && (flat || input_.extended);
        setCurve(std::move(curve));
    }

    // ------------------------------------------------------------ surfaces

    // Whether it's a graph in the plane, also in 3D.
    bool isFlat(const std::vector<Val>& values) {
        if (!context_.space) return true;
        if (input_.extended) return false;
        for (const Val& value : values)
            for (const Val& v : c_.items(value))
                for (const int part : {v.x, v.y, v.z})
                    if (part >= 0 && c_.uses(part, c_.z())) return false;
        return true;
    }

    Program emitCondition(int condition) {
        return c_.emitSpace(c_.binary(Op::Sub, condition, c_.constant(0.5)));
    }

    // Where a and b are equal and the condition holds.
    void addSurface(Space& space, int a, int b, int condition) {
        const int coordinates[] = {c_.x(), c_.y(), c_.z()};
        for (const int axis : {2, 1, 0}) {
            const int value = solvedFor(coordinates[axis], a, b);
            if (value < 0) continue;
            addHeight(space, axis, value, c_.substitute(condition, coordinates[axis], value));
            return;
        }
        const int difference = c_.binary(Op::Sub, a, b);
        if (c_.isConstant(difference)) return;
        if (!c_.isConstant(condition))
            space.surfaces.push_back({Surface::Implicit, c_.emitSpace(difference), {}, {}, 2, emitCondition(condition)});
        else if (c_.constantValue(condition) != 0) {
            space.surfaces.push_back({Surface::Implicit, c_.emitSpace(difference)});
            space.surfaces.back().flat = isPlane(space.surfaces.back().x);
        }
    }

    void addHeight(Space& space, int axis, int value, int condition) {
        const int shown = restricted(condition, value);
        if (c_.isConstant(shown) && std::isnan(c_.constantValue(shown))) return;
        space.surfaces.push_back({Surface::Height, c_.emitSpace(shown), {}, {}, axis});
        space.surfaces.back().flat = isPlane(space.surfaces.back().x);
    }

    // As coordinates along an axis, for each of the other two.
    void drawHeights(Val values, int axis) {
        familySize({values});
        Curve curve;
        for (const Val& v : c_.items(values)) {
            addHeight(curve.space, axis, c_.number(v), c_.always());
        }
        setCurve(std::move(curve));
    }
    bool uses(const Val& values, int coordinate) {
        for (const Val& v : c_.items(values))
            if (c_.uses(c_.number(v), coordinate)) return true;
        return false;
    }

    // Points that depend on two parameters, which are the x and y inputs.
    void setSurface(const std::vector<Val>& members, bool endless = false) {
        result_.isSurface = true;
        Surface surface{Surface::Parametric, {}};
        surface.endless = endless;
        for (int i = 0; i < (endless ? 1 : 2); ++i) {
            const std::string& name = i ? result_.parameter2 : result_.parameter;
            surface.from[i] = bound(0, i), surface.to[i] = bound(1, i);
            if (surface.from[i] >= surface.to[i]) fail("The range of " + name + " must go from low to high");
        }
        if (members.size() > kMaxCurves) fail("At most 500 surfaces fit on one line");
        Curve curve;
        for (Val v : members) {
            if (!v.isSpatial()) v.z = c_.constant(0);
            surface.x = c_.emit(v.x), surface.y = c_.emit(v.y), surface.z = c_.emit(v.z);
            curve.space.surfaces.push_back(surface);
        }
        setCurve(std::move(curve));
    }

    bool isPlane(const Program& p) const { return context_.simplify && p.isLinearInSpace(); }

    void setCurve(Curve curve) {
        result_.kind = Kind::Curve;
        result_.curve = std::make_shared<const Curve>(std::move(curve));
    }

    // ------------------------------------------------------------ parametric and polar

    // The range of the parameter, which may use other definitions.
    double bound(int which, bool second = false) const {
        const std::string& typed = second ? input_.bounds2[std::size_t(which)] : input_.bounds[which];
        const std::string& name = second ? result_.parameter2 : result_.parameter;
        const std::string text =
            isBlank(typed) ? defaultBound(name, which, context_.degrees, result_.isSurface) : typed;
        Compiler c = context_.compiler();
        c.forbidCoordinates("The range of " + name + " can't depend on x or y");
        const auto tokens = tokenize(text);
        const int v = c.number(c.lower(*single(tokens), {}));
        if (!c.isConstant(v) || !std::isfinite(c.constantValue(v)))
            fail("The range of " + name + " needs numbers");
        return c.constantValue(v);
    }

    void setParametric(const std::vector<Val>& members) {
        const double from = bound(0), to = bound(1);
        if (from >= to) fail("The range of " + result_.parameter + " must go from low to high");
        if (members.size() > kMaxCurves) fail("At most 500 curves fit on one line");
        Curve curve;
        for (const Val& v : members) {
            Program x = c_.emit(v.x), y = c_.emit(v.y);
            if (v.isSpatial()) {
                curve.space.curves.push_back({std::move(x), std::move(y), c_.emit(v.z), from, to});
                continue;
            }
            const bool straight = context_.simplify && x.isLinear() && y.isLinear();
            curve.parametric.push_back({std::move(x), std::move(y), from, to,
                                        context_.degrees ? 180 : 3.14159265358979323846, straight});
        }
        setCurve(std::move(curve));
    }

    void polar(Tokens body) {
        result_.parameter = "θ";
        if (body.empty()) fail("Nothing after '='");
        c_.forbidCoordinates("A polar equation can't depend on x or y");
        const int theta = c_.x(), angle = c_.angle(theta);
        Env parameters{{"theta", theta}};
        // Only a surface needs z as its second parameter.
        if (context_.space) parameters.emplace("z", c_.y());
        const Val r = c_.lower(*single(body), parameters);
        std::vector<Val> members;
        for (std::size_t i = 0; i < c_.length(r); ++i) {
            const int radius = c_.number(c_.item(r, i));
            const int x = c_.binary(Op::Mul, radius, c_.unary(Op::Cos, angle));
            const int y = c_.binary(Op::Mul, radius, c_.unary(Op::Sin, angle));
            Env env{{"theta", theta}, {"r", radius}, {"x", x}, {"y", y}};
            if (context_.space) env.emplace("z", c_.y());
            const int condition = c_.item(restriction(env), i).x;
            members.push_back({restricted(condition, x), restricted(condition, y)});
        }
        if (!context_.space) return setParametric(members);
        bool flat = !input_.extended;
        for (const Val& v : members) flat &= !c_.uses(v.x, c_.y()) && !c_.uses(v.y, c_.y());
        if (flat) setParametric(members);
        else {
            for (Val& v : members) v.z = c_.y();
            setSurface(members, true);
        }
        result_.canExtend = flat || input_.extended;
    }

    void spherical(Tokens body) {
        result_.parameter = "θ";
        result_.parameter2 = "φ";
        if (body.empty()) fail("Nothing after '='");
        c_.forbidCoordinates("An equation for ρ can't depend on x, y or z");
        const int theta = c_.x(), phi = c_.y(), around = c_.angle(theta), down = c_.angle(phi);
        const Val rho = c_.lower(*single(body), {{"theta", theta}, {"phi", phi}});
        std::vector<Val> members;
        for (std::size_t i = 0; i < c_.length(rho); ++i) {
            const int radius = c_.number(c_.item(rho, i));
            const int r = c_.binary(Op::Mul, radius, c_.unary(Op::Sin, down));
            const Val p{c_.binary(Op::Mul, r, c_.unary(Op::Cos, around)),
                        c_.binary(Op::Mul, r, c_.unary(Op::Sin, around)),
                        c_.binary(Op::Mul, radius, c_.unary(Op::Cos, down))};
            const Env env{{"theta", theta}, {"phi", phi}, {"rho", radius}, {"r", r},
                          {"x", p.x}, {"y", p.y}, {"z", p.z}};
            members.push_back(restrictedPoint(c_.item(restriction(env), i).x, p));
        }
        setSurface(members);
    }

    Val restrictedPoint(int condition, Val p) {
        const int x = restricted(condition, p.x), y = restricted(condition, p.y);
        return {x, y, p.isSpatial() ? restricted(condition, p.z) : -1};
    }

    // ------------------------------------------------------------ expressions

    void setValue(Val value) {
        result_.isList = value.isList();
        for (const Val& v : c_.items(value)) result_.values.push_back(c_.constantValue(v.x));
        if (!result_.isList) result_.value = result_.values[0];
    }

    void plain(Tokens body) {
        const auto list = parseList(body, context_.functions);
        // A free t is the parameter of a curve, so it doesn't count as undefined here.
        Env parameter;
        if (!defs_.contains("t")) parameter.emplace("t", c_.x());
        if (context_.space) parameter = spaceParameters(list);
        if (list.size() > 1) {
            if (isAction(*list[0])) return actions(list);
            if (context_.complex && complexList(list, parameter)) return;
            return points(list, parameter);
        }
        try {
            Val v = c_.lower(*list[0], parameter);
            if (!c_.isConstant(v)) v = c_.withoutAngles(v); // as a function
            if (c_.holdsObjects(v)) {
                const Val holds = restriction({});
                if (!c_.isConstant(holds) || holds.isList()) fail("This condition can't depend on x or y");
                return objects(v, c_.constantValue(holds.x) != 0);
            }
            if (c_.holdsPoints(v)) return points(list, parameter, v);
            if (c_.holdsComplex(v) && (c_.isConstant(v) || (c_.isExplicit(v) && !c_.usedCoordinates())))
                return complexNumbers({list[0].get()}, {v});
        } catch (const Failure& f) {
            if (f.missing != "t" && f.missing != "u" && f.missing != "v") throw;
        }
        const Val v = c_.withoutAngles(c_.lower(*list[0], {}));
        for (const Val& i : c_.items(v))
            if (isNeverReal(i)) fail("This isn't a real number. To draw a curve of complex numbers, use t instead of x");
        // In 3D, a value for each x and y is a height. With just x, it's a y that can be for each z.
        bool isHeight = false, isSurface = input_.extended;
        if (context_.space) {
            if (uses(v, c_.z())) fail("Add '=' to make this an equation");
            isHeight = uses(v, c_.y());
            isSurface |= isHeight || uses(restriction({}), c_.z());
        }
        const Val condition = restriction({{isHeight ? "z" : "y", v}});
        const Val shown = c_.broadcast({v, condition}, [&](const std::vector<Val>& i) -> Val {
            return restricted(i[1].x, c_.number(i[0]));
        });
        if (c_.isConstant(shown)) {
            result_.kind = Kind::Value;
            return setValue(shown);
        }
        if (context_.space && isSurface) drawHeights(shown, isHeight ? 2 : 1);
        else drawFunctions(shown, "Add '=' to make this an equation");
        result_.canExtend = context_.space && !isHeight;
    }

    // Free ones of t, u and v: a curve has one, and a surface has u and v.
    Env spaceParameters(const std::vector<NodePtr>& list) {
        std::set<std::string> names;
        for (const NodePtr& n : list) collectNames(*n, {}, names);
        auto isFree = [&](const char* name) { return names.contains(name) && !defs_.contains(name); };
        const bool u = isFree("u"), v = isFree("v");
        if (u && v) {
            parameters_ = {"u", "v"};
            return {{"u", c_.x()}, {"v", c_.y()}};
        }
        parameters_ = {u ? "u" : v ? "v" : "t"};
        if (defs_.contains(parameters_[0])) return {};
        return {{parameters_[0], c_.x()}};
    }

    // ------------------------------------------------------------ objects

    bool isAction(const Node& n) {
        try {
            return c_.isAction(c_.lower(n, {}));
        } catch (const Failure&) {
            return n.type == Node::Assign;
        }
    }

    void actions(const std::vector<NodePtr>& list) {
        std::vector<Val> all;
        for (const NodePtr& n : list) {
            all.push_back(c_.lower(*n, {}));
            if (!c_.isAction(all.back())) fail("Expected actions like a -> 1, b -> 2");
        }
        const Val holds = restriction({});
        if (!c_.isConstant(holds) || holds.isList()) fail("This condition can't depend on x or y");
        objects(c_.joinActions(all), c_.constantValue(holds.x) != 0);
    }

    double constant(Val v) {
        const int node = c_.number(v);
        if (!c_.isConstant(node)) fail("This can't depend on x, y or a parameter");
        return c_.constantValue(node);
    }

    // `shown` is false if a restriction doesn't hold.
    void objects(Val value, bool shown = true) {
        using Object = Compiler::Object;
        const std::vector<Val> items = c_.items(value);
        const Object& first = c_.object(items[0]);
        if (first.kind == Object::Color) {
            result_.kind = Kind::Color;
            for (const Val& v : items) {
                const Object& o = c_.object(v);
                result_.colors.push_back(colorFrom(o.names[0], constant(o.parts[0]), constant(o.parts[1]),
                                                   constant(o.parts[2])));
            }
            return;
        }
        if (first.isDistribution() || first.isShape() || first.kind == Object::Histogram ||
            first.kind == Object::DotPlot || first.kind == Object::BoxPlot) {
            // All polygons are plotted at once.
            const bool isPolygon = first.kind == Object::Polygon || first.kind == Object::Segment || first.isAngle() ||
                                   (first.kind == Object::Arrow && !context_.space);
            if (!isPolygon && items.size() > kMaxCurves) fail("At most 500 curves fit on one line");
            Curve curve;
            for (const Val& v : items) {
                if (!shown) break;
                const Object& o = c_.object(v);
                if (o.isShape()) addShape(o, curve);
                else if (o.kind == Object::Histogram) addHistogram(o, curve);
                else if (o.kind == Object::DotPlot) addDots(o);
                else if (o.kind == Object::BoxPlot) addBox(o, curve);
                else if (o.isDiscrete()) addProbabilities(o, curve);
                else addDensity(o, curve);
            }
            result_.hasBins = first.kind == Object::Histogram;
            if (first.isAngle()) {
                result_.isAngle = true;
                setValue(c_.withoutAngles(value));
            }
            const bool points = first.isDiscrete() || first.kind == Object::DotPlot;
            if (!points || !curve.polygons.empty()) setCurve(std::move(curve));
            if (points) result_.kind = Kind::Points;
            return;
        }
        if (items.size() > 1) fail("Only one of these fits on a line");
        if (first.kind == Object::Action) {
            result_.kind = Kind::Action;
            for (std::size_t i = 0; shown && i < first.names.size(); ++i)
                result_.updates.emplace_back(first.names[i], updateText(first.parts[i]));
            return;
        }
        result_.kind = Kind::Summary;
        auto add = [&](const char* title, int node) { result_.summary.emplace_back(title, constant(node)); };
        if (first.kind == Object::Summary) {
            const char* const titles[] = {"min", "quartile 1", "median", "quartile 3", "max"};
            for (std::size_t i = 0; i < 5; ++i) add(titles[i], c_.number(first.parts[i]));
            return;
        }
        if (first.isTest()) {
            const bool chi = first.kind == Object::ChiSquaredTest;
            for (const char* name : {"p", "pleft", "pright", "score", "dof", "estimate", "stderr"}) {
                const std::string_view s = name;
                if (chi ? s != "p" && s != "score" && s != "dof" : s == "dof" && first.kind != Object::TTest)
                    continue;
                add(name, c_.statisticOf(first, name));
            }
            return;
        }
        add("lower", c_.statisticOf(first, "lower"));
        add("upper", c_.statisticOf(first, "upper"));
    }

    std::string updateText(Val v) {
        if (v.isList()) {
            std::string text = "[";
            for (const Val& i : c_.items(v)) text += (text.size() > 1 ? "," : "") + updateText(i);
            return text + "]";
        }
        if (v.isComplex()) {
            const double im = c_.constantValue(v.y);
            return valueText(c_.constantValue(v.x)) + (im < 0 ? "-" : "+") + valueText(std::fabs(im)) + "i";
        }
        if (v.isPoint())
            return "(" + valueText(constant(v.x)) + "," + valueText(constant(v.y)) +
                   (v.isSpatial() ? "," + valueText(constant(v.z)) : "") + ")";
        return valueText(constant(v));
    }

    static void addPolygon(std::vector<std::pair<double, double>> points, Curve& curve, bool isArrow = false) {
        std::erase_if(points, [](const auto& p) { return !std::isfinite(p.first) || !std::isfinite(p.second); });
        if (points.size() > 1) curve.polygons.push_back({std::move(points), isArrow});
    }
    std::pair<double, double> flatPoint(Val p) { return {constant(p.x), constant(p.y)}; }

    void addShape(const Compiler::Object& o, Curve& curve) {
        using Object = Compiler::Object;
        if (o.kind == Object::Arc) return addArc(o, curve);
        const bool isSpatial = !o.parts.empty() && o.parts[0].isSpatial();
        // An arrow in 3D has the same kind of head everywhere.
        if (isSpatial || o.kind == Object::Sphere || (o.kind == Object::Arrow && context_.space))
            return addSpaceShape(o, curve);
        std::vector<std::pair<double, double>> points;
        for (const Val& p : o.parts)
            if (p.isPoint()) points.push_back(flatPoint(p));
        if (o.kind == Object::Line || o.kind == Object::Ray) return addLine(points[0], points[1], o.kind == Object::Ray, curve);
        if (o.kind == Object::Circle) {
            const Val radius = c_.constant(std::fabs(constant(o.parts[1])));
            const int none = c_.constant(0);
            return addRound({o.parts[0], {radius.x, none}, {none, radius.x}, c_.constant(2 * std::numbers::pi)}, curve);
        }
        if (o.isAngle()) {
            const double sweep = constant(o.parts[3]);
            const auto [x, y] = points[1];
            const double from = std::atan2(points[0].second - y, points[0].first - x);
            if (std::isfinite(x + y + from + sweep))
                curve.angles.push_back({x, y, from, sweep, o.kind == Object::DirectedAngle});
            return;
        }
        addPolygon(std::move(points), curve, o.kind == Object::Arrow);
    }

    void addSpaceShape(const Compiler::Object& o, Curve& curve) {
        using Object = Compiler::Object;
        Shape shape{o.kind == Object::Sphere  ? Shape::Sphere
                    : o.kind == Object::Arrow ? Shape::Arrow
                    : o.kind == Object::Line  ? Shape::Line
                    : o.kind == Object::Ray   ? Shape::Ray
                    : o.isAngle()             ? Shape::Angle
                                              : Shape::Polygon,
                    {}};
        for (const Val& p : o.parts) {
            if (!p.isPoint()) {
                shape.size = constant(p);
                if (shape.type == Shape::Sphere) shape.size = std::fabs(shape.size);
                continue;
            }
            shape.points.push_back({constant(p.x), constant(p.y), p.isSpatial() ? constant(p.z) : 0});
            for (const double v : shape.points.back())
                if (!std::isfinite(v)) return;
        }
        if (std::isfinite(shape.size)) curve.space.shapes.push_back(std::move(shape));
    }

    // As a function of x or y, so that it has exact coordinates and doesn't end.
    void addLine(std::pair<double, double> a, std::pair<double, double> b, bool isRay, Curve& curve) {
        double dx = b.first - a.first, dy = b.second - a.second;
        if (!std::isfinite(dx) || !std::isfinite(dy) || (dx == 0 && dy == 0)) return;
        const bool isSteep = std::fabs(dy) > std::fabs(dx);
        if (isSteep) std::swap(dx, dy), std::swap(a.first, a.second);
        const int input = isSteep ? c_.y() : c_.x();
        const int from = c_.constant(a.first), way = c_.binary(Op::Sub, input, from);
        int value = c_.binary(Op::Add, c_.constant(a.second), c_.binary(Op::Mul, c_.constant(dy / dx), way));
        if (isRay) value = restricted(c_.compare(dx > 0 ? ">=" : "<=", input, from), value);
        curve.boundaries.push_back({isSteep ? Boundary::XofY : Boundary::YofX, c_.emit(value)});
    }

    void addArc(const Compiler::Object& o, Curve& curve) {
        const Compiler::ArcPath path = c_.pathOf(o);
        if (std::isfinite(constant(path.sweep)) && std::isfinite(constant(path.center.x))) return addRound(path, curve);
        // Three points on a line
        const auto place = [&](const Val& p) { return SpacePoint{constant(p.x), constant(p.y), p.isSpatial() ? constant(p.z) : 0}; };
        const SpacePoint a = place(o.parts[0]), b = place(o.parts[1]), c = place(o.parts[2]);
        double product = 0;
        for (std::size_t i = 0; i < 3; ++i) product += (a[i] - b[i]) * (c[i] - b[i]);
        if (product < 0) addShape({Compiler::Object::Segment, {o.parts[0], o.parts[2]}}, curve);
    }

    void addRound(const Compiler::ArcPath& path, Curve& curve) {
        const double sweep = constant(path.sweep);
        if (!(sweep > 0)) return;
        const int t = c_.x(), cosine = c_.unary(Op::Cos, t), sine = c_.unary(Op::Sin, t);
        auto coordinate = [&](int center, int u, int v) {
            if (!std::isfinite(constant(center) + constant(u) + constant(v))) return Program{};
            const int across = c_.binary(Op::Mul, u, cosine), up = c_.binary(Op::Mul, v, sine);
            return c_.emit(c_.binary(Op::Add, center, c_.binary(Op::Add, across, up)));
        };
        Program x = coordinate(path.center.x, path.u.x, path.v.x), y = coordinate(path.center.y, path.u.y, path.v.y);
        if (x.code.empty() || y.code.empty()) return;
        if (!path.center.isSpatial())
            return void(curve.parametric.push_back({std::move(x), std::move(y), 0, sweep, std::numbers::pi}));
        Program z = coordinate(path.center.z, path.u.z, path.v.z);
        if (!z.code.empty()) curve.space.curves.push_back({std::move(x), std::move(y), std::move(z), 0, sweep});
    }

    void addDensity(const Compiler::Object& o, Curve& curve) {
        const int f = c_.density(o, c_.x());
        if (c_.uses(f, c_.y())) fail("A distribution can't depend on y");
        if (context_.space && c_.uses(f, c_.z())) fail("A distribution can't depend on z");
        curve.boundaries.push_back({Boundary::YofX, c_.emit(f), {}, false, {}});
    }

    // A point for each number that isn't too unlikely, on a line from the axis
    void addProbabilities(const Compiler::Object& o, Curve& curve) {
        auto at = [&](double p) { return constant(c_.inverseCdf(o, c_.constant(p))); };
        const double middle = at(0.5);
        double from = std::max(at(1e-6), middle - 500), to = std::min(at(1 - 1e-6), middle + 500);
        for (double k = from; k <= to; ++k) {
            const double p = constant(c_.density(o, c_.constant(k)));
            result_.points.push_back({{k}, {p}});
            addPolygon({{k, 0}, {k, p}}, curve);
        }
    }

    std::map<double, std::vector<double>> binned(const Compiler::Object& o, bool left, double& width) {
        width = constant(o.parts[1]);
        if (!(width > 0) || !std::isfinite(width)) fail("The width of the bins must be positive");
        std::map<double, std::vector<double>> bins;
        for (const double v : c_.sortedConstants(o.parts[0], "This"))
            if (std::isfinite(v)) bins[std::floor(v / width + (left ? 0 : 0.5) + 1e-9)].push_back(v);
        return bins;
    }

    void addHistogram(const Compiler::Object& o, Curve& curve) {
        double width;
        const auto bins = binned(o, input_.binsLeft, width);
        double count = 0;
        for (const auto& [bin, values] : bins) count += double(values.size());
        for (const auto& [bin, values] : bins) {
            const double from = (input_.binsLeft ? bin : bin - 0.5) * width, to = from + width;
            const double height = double(values.size()) / (input_.barHeight == BarHeight::Count      ? 1
                                                           : input_.barHeight == BarHeight::Relative ? count
                                                                                                     : count * width);
            addPolygon({{from, 0}, {to, 0}, {to, height}, {from, height}}, curve);
        }
    }

    void addDots(const Compiler::Object& o) {
        double width;
        for (const auto& [bin, values] : binned(o, false, width))
            for (std::size_t i = 0; i < values.size(); ++i)
                result_.points.push_back({{bin * width}, {double(i + 1)}});
    }

    void addBox(const Compiler::Object& o, Curve& curve) {
        const auto values = c_.sortedConstants(o.parts[0], "'boxplot'");
        if (values.empty()) return;
        const double middle = constant(o.parts[1]), half = std::fabs(constant(o.parts[2])) / 2;
        double q[5];
        for (int i = 0; i < 5; ++i) q[i] = Compiler::quartile(values, i);
        const double low = middle - half, high = middle + half;
        addPolygon({{q[1], low}, {q[3], low}, {q[3], high}, {q[1], high}}, curve);
        addPolygon({{q[2], low}, {q[2], high}}, curve);
        addPolygon({{q[0], middle}, {q[1], middle}}, curve);
        addPolygon({{q[3], middle}, {q[4], middle}}, curve);
        for (const double end : {q[0], q[4]}) addPolygon({{end, middle - half / 2}, {end, middle + half / 2}}, curve);
    }

    void drawFunctions(Val functions, const char* errorIfY) {
        familySize({functions});
        Curve curve;
        const int y = c_.y();
        for (const Val& v : c_.items(functions)) {
            const int f = c_.number(v);
            if (c_.uses(f, y)) fail(errorIfY);
            curve.boundaries.push_back({Boundary::YofX, c_.emit(f), {}, false, c_.waves(f)});
        }
        setCurve(std::move(curve));
    }

    // `n` is the expression that gave the value. If it's written as (a, b), the
    // coordinates can be changed there.
    Point pointFrom(const Node* n, Val value) {
        auto coordinate = [&](std::size_t i, int v) {
            Coordinate c{c_.constantValue(v)};
            if (!n || n->type != Node::Tuple) return c;
            const Node& written = *n->kids[i];
            if (!isDerivative(written)) c.begin = written.begin, c.end = written.end;
            if (written.type == Node::Name && !isConstantName(written.name))
                c.variable = written.name;
            return c;
        };
        Point p{coordinate(0, value.x), coordinate(1, value.y)};
        p.isSpatial = value.isSpatial();
        if (p.isSpatial) p.z = coordinate(2, value.z);
        else if (n && n->type == Node::ListFunction && n->name == "glider") p.glide = glideOf(*n);
        return p;
    }

    // What moves it is the number in glider(circle(A, 2), 0.1), or a variable in its place.
    std::shared_ptr<const Glide> glideOf(const Node& n) {
        using Object = Compiler::Object;
        Glide glide;
        setSource(glide.at, *n.kids[1]);
        if (!glide.at.isLiteral() && glide.at.variable.empty()) return nullptr;
        const Object& o = c_.object(c_.lower(*n.kids[0], {}));
        if (o.kind == Object::Arc || o.kind == Object::Circle) {
            if (o.kind == Object::Arc) {
                const Compiler::ArcPath path = c_.pathOf(o);
                glide.round = {flatPoint(path.center), flatPoint(path.u), flatPoint(path.v)};
                glide.sweep = constant(path.sweep);
            } else {
                const double radius = std::fabs(constant(o.parts[1]));
                glide.round = {flatPoint(o.parts[0]), {radius, 0}, {0, radius}};
                glide.sweep = 2 * std::numbers::pi;
            }
            return glide.sweep > 0 ? std::make_shared<const Glide>(std::move(glide)) : nullptr;
        }
        for (const Val& p : o.parts) glide.corners.push_back(flatPoint(p));
        if (o.kind == Object::Polygon) glide.corners.push_back(glide.corners[0]);
        constexpr double kEndless = std::numeric_limits<double>::infinity();
        if (o.kind == Object::Line) glide.least = -kEndless;
        if (o.kind == Object::Line || o.kind == Object::Ray) glide.most = kEndless;
        return std::make_shared<const Glide>(std::move(glide));
    }

    void addPoints(const Node& n, Val value, std::vector<Point>& points) {
        if (!value.isList()) return points.push_back(pointFrom(&n, value));
        const std::size_t size = c_.length(value);
        const bool written = n.type == Node::List && n.kids.size() == size;
        for (std::size_t i = 0; i < size; ++i)
            points.push_back(pointFrom(written ? n.kids[i].get() : nullptr, c_.item(value, i)));
    }

    // If there's only one item, its value may be known already.
    void points(const std::vector<NodePtr>& list, const Env& parameter, std::optional<Val> known = {}) {
        c_.forbidCoordinates("Point coordinates can't depend on x or y");
        std::vector<Point> points;
        for (const NodePtr& item : list) {
            const Val value = known ? *known : c_.lower(*item, parameter);
            if (!c_.holdsPoints(value) && c_.length(value) > 0)
                fail("Expected a list of points like (1, 2), (3, 4)");
            std::vector<Val> shown;
            bool moves = false;
            std::vector<char> visible;
            for (std::size_t i = 0; i < c_.length(value); ++i) {
                const Val p = c_.item(value, i);
                Env env = parameter;
                env.insert_or_assign("x", p.x);
                env.insert_or_assign("y", p.y);
                if (context_.space) env.insert_or_assign("z", p.isSpatial() ? p.z : c_.constant(0));
                const int condition =
                    restrictions_.empty() ? c_.always() : c_.item(restriction(env), i).x;
                visible.push_back(!c_.isConstant(condition) || c_.constantValue(condition) != 0);
                shown.push_back(restrictedPoint(condition, p));
                moves |= !c_.isConstant(p) || !c_.isConstant(condition);
            }
            if (moves) {
                result_.parameter = parameters_[0];
                if (parameters_.size() > 1) result_.parameter2 = parameters_[1];
                if (list.size() > 1) fail("Put each parametric curve on its own line");
                if (parameters_.size() > 1) return setSurface(shown);
                return setParametric(shown);
            }
            std::vector<Point> all;
            addPoints(*item, value, all);
            for (std::size_t i = 0; i < all.size(); ++i)
                if (visible[i]) points.push_back(std::move(all[i]));
        }
        result_.kind = Kind::Points;
        result_.points = std::move(points);
    }

    // ------------------------------------------------------------ complex numbers

    // Tries some places, as there's no telling from the formula: e^(ix) + e^(-ix) is real.
    bool isNeverReal(Val v) {
        if (v.field != Val::Complex || c_.isConstant(v)) return false;
        int real;
        try {
            real = c_.number(v);
        } catch (const Failure&) {
            return true; // like x + i
        }
        const Program p = context_.space ? c_.emitSpace(real) : c_.emit(real);
        for (int i = 0; i < 40; ++i) {
            const double x = 10 * std::sin(1.7 * i + 0.3), y = 10 * std::sin(2.9 * i + 0.8);
            const double places[] = {x / (1 + i % 3), y / (1 + i % 4), x + y};
            const double* const inputs[] = {&places[0], &places[1], &places[2]};
            double value;
            p.evalInputs(inputs, &value, 1);
            if (!std::isnan(value)) return false;
        }
        return true;
    }

    // Something like 1 + 2i, -i. Returns false if there's no complex number.
    bool complexList(const std::vector<NodePtr>& list, const Env& parameter) {
        std::vector<Val> values;
        std::vector<const Node*> nodes;
        bool any = false;
        for (const NodePtr& n : list) {
            values.push_back(c_.lower(*n, parameter));
            nodes.push_back(n.get());
            if (c_.holdsPoints(values.back()) || c_.holdsObjects(values.back())) return false;
            any |= c_.holdsComplex(values.back());
        }
        if (any) complexNumbers(nodes, values);
        return any;
    }

    // As points, or as a curve if they depend on t.
    void complexNumbers(const std::vector<const Node*>& nodes, const std::vector<Val>& values) {
        std::vector<Val> shown;
        bool moves = false;
        for (std::size_t k = 0; k < values.size(); ++k) {
            const std::size_t size = c_.length(values[k]);
            const bool written = nodes[k]->type == Node::List && nodes[k]->kids.size() == size;
            for (std::size_t i = 0; i < size; ++i) {
                const Val p = c_.asPoint(c_.item(values[k], i));
                const int condition =
                    restrictions_.empty() ? c_.always() : c_.item(restriction({{"x", p.x}, {"y", p.y}}), i).x;
                shown.push_back({restricted(condition, p.x), restricted(condition, p.y)});
                if (!c_.isConstant(shown.back())) moves = true;
                if (moves) continue;
                const Node* node = values[k].isList() ? written ? nodes[k]->kids[i].get() : nullptr : nodes[k];
                result_.points.push_back(complexPoint(node, shown.back()));
                result_.values.push_back(c_.constantValue(shown.back().x));
                result_.imaginary.push_back(c_.constantValue(shown.back().y));
            }
        }
        if (moves) {
            if (values.size() > 1) fail("Put each parametric curve on its own line");
            result_.points.clear(), result_.values.clear(), result_.imaginary.clear();
            result_.parameter = parameters_[0];
            if (parameters_.size() > 1) fail("A surface needs points with three coordinates");
            return setParametric(shown);
        }
        result_.kind = Kind::Points;
        result_.isComplex = true;
        result_.isList = values.size() > 1 || values[0].isList();
        if (!result_.isList) result_.value = result_.values[0];
    }

    // If it's written like 1 + 2i, or a + b i with variables, the numbers can be changed there.
    Point complexPoint(const Node* n, Val value) const {
        Point p{{c_.constantValue(value.x)}, {c_.constantValue(value.y)}};
        if (!n || n->type != Node::Operation) return p;
        const Node* imaginary = n;
        if (n->op == Op::Add || n->op == Op::Sub) imaginary = n->kids[1].get();
        else if (n->op == Op::Neg) imaginary = n->kids[0].get();
        if (imaginary->type != Node::Operation || imaginary->op != Op::Mul) return p;
        const Node &factor = *imaginary->kids[0], &unit = *imaginary->kids[1];
        if (unit.type != Node::Name || unit.name != "i") return p;
        if (n->op == Op::Add || n->op == Op::Sub) setSource(p.x, *n->kids[0]);
        const bool isNegative = n->op == Op::Sub || n->op == Op::Neg;
        if (!isNegative || factor.type == Node::Number) setSource(p.y, factor);
        if (imaginary == n || !p.y.isLiteral()) return p;
        // The sign in front of it changes too.
        const auto number = std::find_if(s_.tokens.begin(), s_.tokens.end(),
                                         [&](const Token& t) { return t.begin >= factor.begin; });
        const Token& sign = number[-1];
        if (sign.end - sign.begin == 1 && (sign.text == "+" || sign.text == "-")) p.y.sign = int(sign.begin);
        else p.y.end = p.y.begin; // something else, like a long minus
        return p;
    }

    static void setSource(Coordinate& c, const Node& n) {
        if (n.type == Node::Name && !isConstantName(n.name) && n.name != "i") c.variable = n.name;
        if (!isDerivative(n)) c.begin = n.begin, c.end = n.end;
    }

    // ------------------------------------------------------------ definitions

    void definition() {
        const Definition& def = defs_.at(s_.defines);
        if (!def.error.empty()) fail(def.error);
        if (def.body.size() != 1 && !(s_.params.empty() && !def.body.empty() && isAction(*def.body[0])))
            fail("Expected a single expression");
        if (s_.params.empty()) return variable(def);

        result_.kind = Kind::Definition;
        checkArguments(def);
        if (s_.params.size() > (context_.space ? 2 : 1)) return;
        // Functions of one number are drawn, unless they also depend on x or y.
        c_.forbidCoordinates("not drawn");
        std::optional<Val> v;
        try {
            v = c_.expand(s_.defines, def,
                          s_.params.size() == 2 ? std::vector<Val>{c_.x(), c_.y()} : std::vector<Val>{c_.x()});
        } catch (const Failure&) {
            return;
        }
        v = c_.withoutAngles(*v);
        if (c_.holdsObjects(*v)) return;
        auto shown = [&](std::size_t i) {
            return s_.params[i] == "theta" ? "θ" : s_.params[i] == "phi" ? "φ" : s_.params[i];
        };
        if (s_.params.size() == 2) {
            const std::vector<Val> items = c_.items(*v);
            if (items.empty() || c_.holdsComplex(*v)) return;
            if (!c_.holdsPoints(*v)) return drawHeights(*v, 2);
            if (!items[0].isSpatial()) return;
            result_.parameter = shown(0), result_.parameter2 = shown(1);
            return setSurface(items);
        }
        if (c_.isExplicit(*v)) {
            const auto items = c_.items(*v);
            if (std::any_of(items.begin(), items.end(), [&](Val i) { return isNeverReal(i) || c_.isConstant(i); })) {
                // Others are meant for complex numbers, so there's nothing to draw.
                if (s_.params[0] != "t") return;
                v = c_.broadcast({*v}, [&](const std::vector<Val>& i) { return c_.asPoint(i[0]); });
            }
        }
        if (!c_.holdsPoints(*v)) {
            result_.canExtend = context_.space;
            return input_.extended && context_.space ? drawHeights(*v, 1) : drawFunctions(*v, "");
        }
        result_.parameter = shown(0);
        setParametric(c_.items(*v));
    }

    void variable(const Definition& def) {
        const std::string& name = s_.defines;
        const Val v = c_.lower(*makeNode(Node::Name, name), {});
        if (c_.holdsObjects(v)) {
            result_.name = name;
            return objects(v);
        }
        if (!c_.isConstant(v)) {
            if (name == "z" && !c_.holdsPoints(v))
                failWithoutSpace("z = ... is a surface, which needs 3D mode. It's in the settings");
            fail("'" + name + "' can't depend on x or y; try " + name +
                 (c_.holdsPoints(v) || c_.isExplicit(v) ? "(t) = ..." : "(x) = ..."));
        }
        result_.name = name;
        const Node* body = def.body[0].get();
        if (c_.holdsPoints(v) || c_.holdsComplex(v)) {
            // Look past restrictions, as in A = (1, 2) {a > 0}.
            while (body->type == Node::Operation && body->op == Op::Mul &&
                   body->kids[1]->type == Node::Piecewise)
                body = body->kids[0].get();
            if (c_.holdsComplex(v)) return complexNumbers({body}, {v});
            result_.kind = Kind::Points;
            addPoints(*body, v, result_.points);
            return;
        }
        result_.kind = Kind::Variable;
        setValue(v);
        if (body->type == Node::Operation && body->op == Op::Neg) body = body->kids[0].get();
        result_.slider = body->type == Node::Number;
    }

    // Reports errors in a function's body. Parameters can stand for numbers, points, shapes or
    // lists, so it's fine if any combination works.
    void checkArguments(const Definition& def) const {
        const std::size_t count = def.params.size();
        std::vector<std::size_t> kinds(count, 0);
        std::vector<std::size_t> needed; // the arguments that were, in that order, until it failed
        std::set<std::size_t> blamed;    // those that could be why
        std::optional<Failure> first;
        auto works = [&] {
            Compiler c = context_.compiler();
            std::vector<Val> args;
            for (const std::size_t kind : kinds) args.push_back(example(c, kind));
            Compiler::Watch watch;
            c.watch(&watch);
            try {
                c.expand(s_.defines, def, args);
                return true;
            } catch (const Failure& f) {
                if (!f.wrongType) throw;
                if (!first) first = f;
            }
            needed.clear(), blamed.clear();
            for (std::size_t k = 0; k < watch.names.size(); ++k) {
                const auto i = std::size_t(std::find(def.params.begin(), def.params.end(), watch.names[k]) - def.params.begin());
                if (i == count) continue;
                if (std::find(needed.begin(), needed.end(), i) == needed.end()) needed.push_back(i);
                if (k >= watch.failed) blamed.insert(i);
            }
            return false;
        };
        if (works()) return;
        const std::size_t examples = context_.space ? kExamples : kExamples - 1;
        if (count > 1) {
            // Most take points, or those and one other thing.
            kinds.assign(count, kPointExample);
            if (works()) return;
            const auto others = blamed;
            for (std::size_t kind = 0; kind < examples; ++kind) {
                for (const std::size_t i : others) {
                    if (kind == kPointExample) continue;
                    kinds[i] = kind;
                    if (works()) return;
                    kinds[i] = kPointExample;
                }
            }
            kinds.assign(count, 0);
            if (works()) return;
        }
        // All combinations, beginning with the argument that was needed last. Once one was everything, only
        // those matter that were to blame for any of its failures, so the ones between can be skipped.
        // There can still be too many. It's shown where the function is used then.
        std::vector<std::set<std::size_t>> reasons(count);
        for (int attempts = 0; attempts < 300; ++attempts) {
            while (true) {
                if (blamed.empty()) throw *first;
                for (; !blamed.contains(needed.back()); needed.pop_back()) kinds[needed.back()] = 0, reasons[needed.back()].clear();
                const std::size_t last = needed.back();
                blamed.erase(last);
                reasons[last].merge(blamed);
                if (++kinds[last] < examples) break;
                kinds[last] = 0, needed.pop_back();
                blamed = std::exchange(reasons[last], {});
            }
            if (works()) return;
        }
    }

    static constexpr std::size_t kPointExample = 1, kExamples = 14; // the last one only in 3D
    static Val example(Compiler& c, std::size_t kind) {
        const Val one = c.constant(1), point{one.x, one.x};
        auto shape = [&](const char* name, const std::vector<Val>& args) { return *c.makeShape(name, args); };
        const Val a{c.constant(0), one.x}, b{one.x, c.constant(0)};
        switch (kind) {
        case 0: return one;
        case 1: return point;
        case 2: return c.makeList({one, c.constant(2), c.constant(3)});
        case 3: return c.makeList({point, point, point});
        case 4: return distribution(c);
        case 5: return shape("triangle", {point, a, b});
        case 6: return shape("segment", {point, a});
        case 7: return shape("circle", {point, a});
        case 8: return shape("angle", {point, a, b});
        case 9: return shape("arc", {point, a, b});
        case 10: return c.makeList({shape("triangle", {point, a, b})});
        case 11: return c.makeList({shape("segment", {point, a})});
        case 12: return c.makeList({shape("circle", {point, a})});
        default: return {one.x, one.x, one.x};
        }
    }

    static Val distribution(Compiler& c) {
        Node n{Node::ListFunction};
        n.name = "normaldist";
        return c.lower(n, {});
    }

    // ------------------------------------------------------------ tables

    void table() {
        result_.kind = Kind::Points;
        const auto& columns = input_.columns;
        std::string error;
        for (const Column& column : columns) {
            auto& values = result_.columns.emplace_back();
            if (isBlank(column.header)) continue;
            try {
                const std::string name = columnName(column.header);
                Val v = c_.undefined();
                if (!name.empty()) {
                    const Definition& def = defs_.at(name);
                    if (!def.error.empty()) fail(def.error);
                    if (result_.error.empty()) result_.error = def.warning;
                    v = c_.expand(name, def, {});
                } else {
                    const auto tokens = tokenize(column.header);
                    v = c_.lower(*single(tokens), {});
                }
                if (!c_.isConstant(v)) fail("Values in a table can't depend on x or y");
                const std::size_t rows = v.isList() ? c_.length(v) : usedRows(columns[0]);
                for (std::size_t i = 0; i < rows; ++i)
                    values.push_back(c_.constantValue(c_.number(c_.item(v, i))));
            } catch (const Failure& f) {
                if (error.empty()) error = f.message, result_.missing = f.missing;
            }
        }
        if (!error.empty()) throw Failure{error, result_.missing};
        for (std::size_t k = 1; k < columns.size(); ++k) {
            const auto& xs = result_.columns[0];
            const auto& ys = result_.columns[k];
            for (std::size_t i = 0; i < std::min(xs.size(), ys.size()); ++i) {
                if (!std::isfinite(xs[i]) || !std::isfinite(ys[i])) continue;
                Point p{{xs[i]}, {ys[i]}, int(k)};
                if (isPlainNumber(columns[0], i)) p.x.column = 0, p.x.row = int(i);
                if (isPlainNumber(columns[k], i)) p.y.column = int(k), p.y.row = int(i);
                result_.points.push_back(p);
            }
        }
    }

    static bool isPlainNumber(const Column& column, std::size_t row) {
        if (isComputed(column) || row >= column.cells.size()) return false;
        try {
            const auto tokens = tokenize(column.cells[row]);
            return (tokens.size() == 2 && tokens[0].type == Tok::Number) ||
                   (tokens.size() == 3 && tokens[0].text == "-" && tokens[1].type == Tok::Number);
        } catch (const Failure&) {
            return false;
        }
    }

    const Statement& s_;
    const Input& input_;
    const Context& context_;
    const Definitions& defs_;
    Analysis& result_;
    Compiler c_;
    std::vector<NodePtr> sides_;
    std::vector<std::vector<NodePtr>> restrictions_;
    std::optional<std::set<std::string>> restrictionNames_; // that they mention
    std::vector<std::optional<Val>> lastUses_; // what those stood for the last time
    std::optional<Val> lastRestriction_;       // and the result
    std::vector<std::string> parameters_{"t"}; // of points on this line that move
};

Definition constantDefinition(double value) {
    Definition def;
    def.body.push_back(makeNumber(value));
    def.isColumn = true;
    return def;
}

// The values in a column. Empty cells are undefined.
Definition columnDefinition(const Column& column, const std::set<std::string>& functions) {
    Definition def;
    def.isColumn = true;
    NodePtr list = makeNode(Node::List);
    for (std::size_t i = 0; i < usedRows(column); ++i) {
        if (isBlank(column.cells[i])) {
            list->kids.push_back(makeNumber(kNaN));
            continue;
        }
        try {
            const auto tokens = tokenize(column.cells[i]);
            list->kids.push_back(parseSingle(tokens, functions));
        } catch (const Failure& f) {
            // Leave out just this one, which may still be being typed.
            list->kids.push_back(makeNumber(kNaN));
            if (def.warning.empty())
                def.warning = "Row " + std::to_string(i + 1) + " of " + column.header + ": " + f.message;
        }
    }
    def.body.push_back(std::move(list));
    return def;
}

} // namespace

std::string columnName(const std::string& header) {
    try {
        const auto tokens = tokenize(header);
        if (tokens.size() == 2 && canDefine(tokens[0])) return tokens[0].text;
    } catch (const Failure&) {
    }
    return {};
}

bool isComputed(const Column& column) {
    return !isBlank(column.header) && columnName(column.header).empty();
}

namespace {

// f'(x) or d/dx, in a line without errors. Regressions don't count, as a copy would look for the
// same variables.
bool mentionsDerivative(const Statement& s) {
    if (!s.relations.empty() && s.relations[0].text == "~") return false;
    const auto& t = s.tokens;
    for (std::size_t i = 0; i < t.size(); ++i)
        if (t[i].text == "'" || startsDerivative(Tokens(t).subspan(i))) return true;
    return false;
}

// All lines, and what they define for each other.
struct List {
    std::vector<Statement> statements;
    Definitions defs;
    std::set<std::string> functions;
    std::set<std::string> repeated; // names defined more than once
};

constexpr std::size_t kNew = std::size_t(-1);

// If given, `from` has the places that lines had in the list before, or kNew. That needs the same
// settings, and what's still valid moves from there.
List readList(std::span<const Input> lines, bool complex, bool space, List before = {},
              std::span<const std::size_t> from = {}) {
    List list;
    auto& [statements, defs, functions, repeated] = list;
    bool definesTheta = false;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const Input& line = lines[i];
        Statement& s = statements.emplace_back();
        if (!from.empty() && from[i] != kNew) {
            s = std::move(before.statements[from[i]]);
            // Whether it's one of these is up to the other lines.
            if (std::exchange(s.polar, false)) s.defines = "r";
            if (std::exchange(s.spherical, false)) s.defines = "rho";
        } else if (line.columns.empty() && !line.isFolder) {
            s = readStatement(line.text, space);
        }
        if (complex && s.defines == "i") {
            s.defines.clear();
            s.error = "'i' is the imaginary unit in complex mode, so this needs another name";
        }
        definesTheta |= s.defines == "theta";
    }

    auto define = [&](const std::string& name) {
        if (!defs.try_emplace(name).second) repeated.insert(name);
    };
    for (std::size_t i = 0; i < lines.size(); ++i) {
        Statement& s = statements[i];
        for (const Column& column : lines[i].columns)
            if (const std::string name = columnName(column.header); !name.empty()) define(name);
        if (s.defines == "r" && s.params.empty() && !definesTheta) {
            for (const Token& t : s.tokens)
                s.polar |= t.type == Tok::Name && (t.text == "theta" || (space && t.text == "z"));
            if (s.polar) s.defines.clear();
        }
        if (space && s.defines == "rho" && s.params.empty()) {
            s.spherical = true;
            s.defines.clear();
        }
        if (s.defines.empty()) continue;
        define(s.defines);
        if (!s.params.empty()) functions.insert(s.defines);
    }
    const bool sameFunctions = functions == before.functions;
    auto isKnown = [&](std::size_t i, const std::string& name) {
        if (from.empty() || from[i] == kNew || !sameFunctions) return false;
        if (repeated.contains(name) || before.repeated.contains(name)) return false;
        const auto def = before.defs.find(name);
        if (def == before.defs.end()) return false; // r = ... was a polar curve
        defs[name] = std::move(def->second);
        return true;
    };
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const Statement& s = statements[i];
        for (const Column& column : lines[i].columns)
            if (const std::string name = columnName(column.header); !name.empty() && !isKnown(i, name))
                defs[name] = columnDefinition(column, functions);
        if (s.defines.empty() || isKnown(i, s.defines)) continue;
        Definition& def = defs[s.defines];
        def.params = s.params;
        try {
            const auto rest = Tokens(s.tokens).subspan(s.relations[0].index + 1);
            if (rest[0].type == Tok::End) fail("Nothing after '='");
            def.body = parseList(rest, functions, def.params);
        } catch (const Failure& f) {
            def.error = f.message;
        }
    }
    for (const std::string& name : repeated)
        defs[name].error = "'" + name + "' is defined more than once";
    return list;
}

bool mentionsRandom(const Statement& s) {
    return std::any_of(s.tokens.begin(), s.tokens.end(), [](const Token& t) {
        return t.type == Tok::Function && (t.text == "random" || t.text == "shuffle");
    });
}

// Calls action(result), which may fail.
template <class Action>
void attempt(Analysis& a, const Context& context, Action action) {
    try {
        action(a);
    } catch (const Failure& f) {
        Analysis failed;
        failed.kind = Kind::Error;
        failed.error = f.message;
        failed.missing = f.missing;
        failed.needsComplex = f.needsComplex || (!context.complex && f.missing == "i");
        failed.needsSpace = f.needsSpace || (!context.space && f.missing == "z");
        failed.parameter = std::move(a.parameter);
        failed.parameter2 = std::move(a.parameter2);
        failed.isSurface = a.isSurface;
        failed.columns = std::move(a.columns);
        a = std::move(failed);
    }
}

// `copies` is how many lines above this one have the same text.
Analysis analyzeLine(const Statement& s, const Input& line, const Context& context, std::size_t copies) {
    Analysis result;
    attempt(result, context, [&](Analysis& a) {
        if (!s.error.empty()) fail(s.error);
        if (line.isFolder) a.kind = Kind::Folder;
        else if (line.columns.empty() && isNote(line.text)) a.kind = Kind::Note;
        else if (!line.columns.empty() || s.tokens.size() > 1)
            StatementAnalyzer(s, line, context, a, copies).run();
    });
    return result;
}

void addHints(Analysis& a, const Statement& s) {
    a.hasDerivative = a.kind != Kind::Error && mentionsDerivative(s);
    a.isRandom = a.kind != Kind::Error && mentionsRandom(s);
}

bool isRegression(const Statement& s) {
    return s.error.empty() && !s.relations.empty() && s.relations[0].text == "~";
}

void addNames(const std::vector<Token>& tokens, std::vector<std::string>& names) {
    for (const Token& t : tokens)
        if (t.type == Tok::Name) names.push_back(t.text);
}

// All names that a line may look up, some of them more than once.
std::vector<std::string> namesIn(const Input& line, const Statement& s) {
    std::vector<std::string> names;
    addNames(s.tokens, names);
    auto addFrom = [&](const std::string& text) {
        if (isBlank(text)) return;
        try {
            addNames(tokenize(text), names);
        } catch (const Failure&) {
        }
    };
    for (const auto& text : line.bounds) addFrom(text);
    for (const auto& text : line.bounds2) addFrom(text);
    for (const Column& column : line.columns) {
        addFrom(column.header);
        for (const std::string& cell : column.cells) addFrom(cell);
    }
    return names;
}

std::vector<std::string> definedIn(const Input& line, const Statement& s) {
    std::vector<std::string> names;
    if (!s.defines.empty()) names.push_back(s.defines);
    for (const Column& column : line.columns)
        if (std::string name = columnName(column.header); !name.empty()) names.push_back(std::move(name));
    return names;
}

} // namespace

struct Analyzer::Memory {
    struct Settings {
        bool degrees, simplify;
        std::uint64_t seed;
        bool complex, space;
        bool operator==(const Settings&) const = default;
    };
    std::optional<Settings> settings; // none if there's nothing yet
    std::vector<Input> lines;
    List list;
    std::vector<std::vector<std::string>> names, defined; // in each line, and by it
    std::vector<std::size_t> copies;
    std::vector<Analysis> results;
    std::uint64_t version = 0;

    Context context() const {
        return {list.defs, list.functions, settings->degrees, settings->simplify, settings->seed,
                settings->complex, settings->space};
    }
    void update(std::span<const Input> all, const Settings& with);
};

void Analyzer::Memory::update(std::span<const Input> all, const Settings& with) {
    const Memory before = std::move(*this);
    version = before.version;
    const bool same = before.settings == with;
    settings = std::nullopt; // in case that this doesn't get to its end

    // Mostly, there's a change in one place, and what's above and below it stays.
    const std::size_t count = all.size(), old = same ? before.lines.size() : 0;
    std::vector<std::size_t> from(count, kNew);
    std::vector<char> stays(before.lines.size(), false);
    std::size_t top = 0, bottom = 0;
    while (top < std::min(count, old) && all[top] == before.lines[top]) from[top] = top, ++top;
    while (bottom < std::min(count, old) - top && all[count - 1 - bottom] == before.lines[old - 1 - bottom])
        from[count - 1 - bottom] = old - 1 - bottom, ++bottom;
    for (const std::size_t i : from)
        if (i != kNew) stays[i] = true;

    // Lines can look for these without mentioning them.
    auto parameters = [](const List& l) {
        std::vector<bool> defined;
        for (const char* name : {"t", "u", "v", "theta", "phi"}) defined.push_back(l.defs.contains(name));
        return defined;
    };
    const auto parametersBefore = parameters(before.list);
    lines.assign(all.begin(), all.end());
    list = readList(lines, with.complex, with.space, std::move(const_cast<Memory&>(before).list), from);
    names.resize(count), defined.resize(count), copies.assign(count, 0), results.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        const Statement& s = list.statements[i];
        names[i] = from[i] == kNew ? namesIn(lines[i], s) : before.names[from[i]];
        defined[i] = definedIn(lines[i], s);
        if (s.defines.empty() && mentionsRandom(s))
            for (std::size_t k = 0; k < i; ++k) copies[i] += lines[k].text == lines[i].text;
    }
    const bool everything = !same || parameters(list) != parametersBefore;

    // Names that stand for something else now, or need one that does
    std::map<std::string_view, std::vector<std::string_view>> users;
    for (std::size_t i = 0; i < count; ++i)
        for (const std::string& name : defined[i])
            for (const std::string& needed : names[i]) users[needed].push_back(name);
    using Names = std::set<std::string, std::less<>>;
    auto forget = [&](std::string_view first, Names& done) {
        std::vector<std::string_view> next{first};
        while (!next.empty()) {
            const std::string_view name = next.back();
            next.pop_back();
            if (!done.emplace(name).second) continue;
            if (const auto def = list.defs.find(std::string(name)); def != list.defs.end()) def->second.forget();
            if (const auto found = users.find(name); found != users.end())
                next.insert(next.end(), found->second.begin(), found->second.end());
        }
    };
    Names affected;
    auto affect = [&](std::string_view name) { forget(name, affected); };
    if (everything) {
        for (const auto& [name, def] : list.defs) def.forget();
    } else {
        for (std::size_t i = 0; i < before.lines.size(); ++i) {
            if (stays[i]) continue;
            for (const std::string& name : before.defined[i]) affect(name);
            for (const auto& [name, value] : before.results[i].fitted) affect(name);
        }
        for (std::size_t i = 0; i < count; ++i)
            if (from[i] == kNew)
                for (const std::string& name : defined[i]) affect(name);
    }
    auto isSame = [&](std::size_t i) {
        return !everything && from[i] != kNew && copies[i] == before.copies[from[i]] &&
               std::none_of(names[i].begin(), names[i].end(), [&](const auto& name) { return affected.contains(name); });
    };
    auto finish = [&](std::size_t i) {
        addHints(results[i], list.statements[i]);
        results[i].version = ++version;
    };

    const Context context{list.defs, list.functions, with.degrees, with.simplify, with.seed, with.complex, with.space};
    // Regressions go first, because what they find can be used everywhere. But only after them, so what
    // needs that is different for the ones before.
    auto forgetFitted = [&](const Analysis& a) {
        Names done;
        for (const auto& [name, value] : a.fitted) forget(name, done);
    };
    bool refits = false;
    for (std::size_t i = 0; i < count; ++i) refits |= isRegression(list.statements[i]) && !isSame(i);
    for (std::size_t i = 0; refits && i < count; ++i)
        if (from[i] != kNew) forgetFitted(before.results[from[i]]);
    for (std::size_t i = 0; i < count; ++i) {
        const Statement& s = list.statements[i];
        if (!isRegression(s)) continue;
        static const std::vector<std::pair<std::string, double>> kNone;
        const auto& fitted = from[i] == kNew ? kNone : before.results[from[i]].fitted;
        if (isSame(i)) {
            results[i] = before.results[from[i]];
        } else {
            attempt(results[i], context, [&](Analysis& a) { StatementAnalyzer(s, lines[i], context, a).regression(); });
            finish(i);
            if (results[i].fitted != fitted) {
                for (const auto& [name, value] : fitted) affect(name);
                for (const auto& [name, value] : results[i].fitted) affect(name);
            }
        }
        for (const auto& [name, value] : results[i].fitted)
            list.defs.insert_or_assign(name, constantDefinition(value));
        if (refits) forgetFitted(results[i]);
    }
    for (std::size_t i = 0; i < count; ++i) {
        const Statement& s = list.statements[i];
        if (isRegression(s)) continue;
        if (isSame(i)) {
            results[i] = before.results[from[i]];
            continue;
        }
        results[i] = analyzeLine(s, lines[i], context, copies[i]);
        finish(i);
    }
    settings = with;
}

Analyzer::Analyzer() : memory_(std::make_unique<Memory>()) {}
Analyzer::~Analyzer() = default;

const std::vector<Analysis>& Analyzer::analyze(std::span<const Input> lines, bool degrees, bool simplify,
                                               std::uint64_t seed, bool complex, bool space) {
    memory_->update(lines, {degrees && !complex, simplify, seed, complex, space});
    return memory_->results;
}

Analysis Analyzer::also(const std::string& text) const {
    if (!memory_->settings) return desmic::analyze(std::vector{text})[0];
    const Memory& m = *memory_;
    const auto& [degrees, simplify, seed, complex, space] = *m.settings;
    const Statement s = readStatement(text, space);
    // It would change what the others mean.
    if (!s.defines.empty() || isRegression(s)) return analyzeAlso(m.lines, text, degrees, seed, complex, space);
    Input line;
    line.text = text;
    const std::size_t copies = std::size_t(std::count_if(m.lines.begin(), m.lines.end(),
                                                         [&](const Input& l) { return l.text == text; }));
    Analysis result = analyzeLine(s, line, m.context(), copies);
    addHints(result, s);
    return result;
}

std::vector<Analysis> analyze(std::span<const Input> lines, bool degrees, bool simplify,
                              std::uint64_t seed, bool complex, bool space) {
    Analyzer analyzer;
    analyzer.analyze(lines, degrees, simplify, seed, complex, space);
    return std::move(analyzer.memory_->results);
}

Analysis analyzeAlso(std::span<const Input> lines, const std::string& text, bool degrees,
                     std::uint64_t seed, bool complex, bool space) {
    std::vector<Input> all(lines.begin(), lines.end());
    all.emplace_back().text = text;
    return std::move(analyze(all, degrees, true, seed, complex, space).back());
}

std::string definedName(const std::string& line) { return readStatement(line).defines; }

std::string renamed(const std::string& line, const std::string& name) {
    const Statement s = readStatement(line);
    if (s.defines.empty()) return "";
    const std::size_t end = line.find_first_of(s.params.empty() ? "=" : "(");
    return name + (s.params.empty() ? " " : "") + line.substr(end);
}

Written writeDerivatives(std::span<const Input> lines, std::size_t index, bool degrees,
                         bool complex, bool space) {
    if (complex) degrees = false;
    const auto [statements, defs, functions, repeated] = readList(lines, complex, space);
    const Statement& s = statements[index];
    std::set<std::string> names;
    for (const Statement& other : statements)
        for (const Token& t : other.tokens)
            if (t.type == Tok::Name) names.insert(t.text);
    for (const auto& [name, definition] : defs) names.insert(name);
    std::string newName;
    int i = 1;
    do newName = s.defines.substr(0, s.defines.find('_')) + "_" + std::to_string(i++);
    while (names.contains(newName));
    try {
        Analysis unused;
        const Context context{defs, functions, degrees, true, 0, complex, space};
        return {StatementAnalyzer(s, lines[index], context, unused).written(lines[index].text, newName), {}};
    } catch (const Failure& f) {
        return {{}, f.message};
    }
}

std::vector<Analysis> analyze(const std::vector<std::string>& lines) {
    std::vector<Input> inputs;
    for (const std::string& line : lines) inputs.emplace_back().text = line;
    return analyze(inputs);
}

const char* defaultBound(const std::string& parameter, int which, bool degrees, bool surface) {
    if (which == 0) return "0";
    if (parameter == "φ") return degrees ? "180" : "pi";
    if (surface && parameter == "θ") return degrees ? "360" : "2pi";
    return parameter != "θ" ? "1" : degrees ? "2160" : "12pi"; // as in Desmos
}

std::optional<double> parseConstant(const std::string& text) {
    const Analysis a = analyze(std::vector{text})[0];
    if (a.kind != Kind::Value || a.isList || !std::isfinite(a.value)) return std::nullopt;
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
