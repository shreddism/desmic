#include "expression.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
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

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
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
    bool polar = false; // r = f(θ)
    std::string error;
};

bool canDefine(const Token& t) {
    return t.type == Tok::Name && t.text != "x" && t.text != "y" && !isConstantName(t.text);
}

bool isNote(const std::string& line) {
    const std::size_t start = line.find_first_not_of(' ');
    return start != std::string::npos && line[start] == '"';
}

Statement readStatement(const std::string& line) {
    Statement s;
    if (isNote(line)) return s;
    try {
        s.tokens = tokenize(line);
        const auto& t = s.tokens;
        int depth = 0;
        for (std::size_t i = 0; i < t.size(); ++i) {
            if (t[i].type != Tok::Symbol) continue;
            if (t[i].text == "{" || t[i].text == "[" || t[i].text == "(") ++depth;
            if (t[i].text == "}" || t[i].text == "]" || t[i].text == ")") --depth;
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

bool isBlank(const std::string& text) { return text.find_first_not_of(' ') == std::string::npos; }

// The name that a table's column defines, if it's that kind of column.
std::string columnName(const std::string& header) {
    try {
        const auto tokens = tokenize(header);
        if (tokens.size() == 2 && canDefine(tokens[0])) return tokens[0].text;
    } catch (const Failure&) {
    }
    return {};
}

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

struct Context {
    const Definitions& defs;
    const std::set<std::string>& functions;
    bool degrees;
};

// ---------------------------------------------------------------- one line

class StatementAnalyzer {
public:
    StatementAnalyzer(const Statement& s, const Input& input, const Context& context,
                      Analysis& result)
        : s_(s), input_(input), context_(context), defs_(context.defs), result_(result),
          c_(defs_, context.degrees) {}

    void run() {
        if (!input_.columns.empty()) return table();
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
            if (name == "x" || name == "y") fail("Regressions work with lists, like y_1 ~ m x_1 + b");
            if (!defs_.contains(name)) unknown.push_back(name);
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
            const int l = Compiler::number(v[0]), r = Compiler::number(v[1]);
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

private:
    static NodePtr parseSingle(Tokens tokens, const Context& context) {
        auto list = parseList(tokens, context.functions);
        if (list.size() != 1) fail("Unexpected ','");
        return std::move(list[0]);
    }
    NodePtr single(Tokens tokens) const { return parseSingle(tokens, context_); }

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
        Compiler c(defs_, context_.degrees);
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
            Curve curve;
            curve.boundaries.push_back({Boundary::YofX, c.emit(v.x)});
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
            const Token& before = body[open - 1];
            const bool closes = before.text == ")" || before.text == "}" || before.text == "]" ||
                                before.text == "|" || before.text == "!";
            if (before.type == Tok::Function || (before.type == Tok::Symbol && !closes))
                return; // part of an expression, e.g. 1 + {x > 0}
            restrictions_.push_back(parseConditions(
                body.subspan(open + 1, body.size() - open - 2), context_.functions));
            body = body.first(open);
        }
    }

    // As a condition for each member of a family.
    Val restriction(const Env& env) {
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
        const bool forY = coordinate == c_.y();
        for (const auto& [lone, other] : {std::pair(a, b), std::pair(b, a)}) {
            if (lone != coordinate) continue;
            const Program p = c_.emit(other);
            if (!(forY ? p.usesY : p.usesX)) return other;
        }
        return -1;
    }

    // The line where sides a and b are equal, drawn where `where` holds. Adds
    // nothing if they're equal everywhere or nowhere.
    template <class Where>
    void addBoundary(Curve& curve, int a, int b, bool strict, Where where) {
        for (const bool forY : {true, false}) {
            const int value = solvedFor(forY ? c_.y() : c_.x(), a, b);
            if (value < 0) continue;
            Program p = c_.emit(restricted(where(Env{{forY ? "y" : "x", value}}), value));
            if (forY ? p.usesY : p.usesX) continue;
            curve.boundaries.push_back(
                {forY ? Boundary::YofX : Boundary::XofY, std::move(p), {}, strict});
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

    void equation() {
        const Val a = c_.lower(*sides_[0], {}), b = c_.lower(*sides_[1], {});
        const std::size_t size = familySize({a, b, restriction({})});
        Curve curve;
        bool usesCoordinates = size == 0;
        for (std::size_t i = 0; i < size; ++i) {
            const int left = Compiler::number(c_.item(a, i)), right = Compiler::number(c_.item(b, i));
            usesCoordinates |= !c_.isConstant(c_.binary(Op::Sub, left, right));
            addBoundary(curve, left, right, false,
                        [&](const Env& env) { return c_.item(restriction(env), i).x; });
        }
        if (!usesCoordinates) fail("There's no x or y to graph");
        setCurve(std::move(curve));
    }

    void inequality() {
        const auto& relations = s_.relations;
        for (const Relation& r : relations)
            if (r.text[0] != relations[0].text[0])
                fail("Chained inequalities must point the same way");
        std::vector<Val> sides;
        for (const NodePtr& side : sides_) sides.push_back(c_.lower(*side, {}));
        std::vector<Val> all = sides;
        all.push_back(restriction({}));
        const std::size_t size = familySize(all);

        Curve curve;
        bool usesCoordinates = size == 0;
        for (std::size_t k = 0; k < size; ++k) {
            auto side = [&](std::size_t i, const Env& env) {
                return Compiler::number(
                    c_.item(env.empty() ? sides[i] : c_.lower(*sides_[i], env), k));
            };
            // Every comparison except `skip`, with strict ones including their edge.
            auto others = [&](std::size_t skip, const Env& env) {
                int holds = c_.item(restriction(env), k).x;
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
                addBoundary(curve, a, b, relation.size() == 1,
                            [&](const Env& env) { return others(i, env); });
            }
            curve.regions.push_back(c_.emitCondition(region));
        }
        if (!usesCoordinates) fail("There's no x or y to graph");
        setCurve(std::move(curve));
    }

    void setCurve(Curve curve) {
        result_.kind = Kind::Curve;
        result_.curve = std::make_shared<const Curve>(std::move(curve));
    }

    // ------------------------------------------------------------ parametric and polar

    // The range of the parameter, which may use other definitions.
    double bound(int which) const {
        const std::string& typed = input_.bounds[which];
        const std::string text =
            isBlank(typed) ? defaultBound(result_.parameter, which, context_.degrees) : typed;
        Compiler c(defs_, context_.degrees);
        c.forbidCoordinates("The range of " + result_.parameter + " can't depend on x or y");
        const auto tokens = tokenize(text);
        const int v = Compiler::number(c.lower(*single(tokens), {}));
        if (!c.isConstant(v) || !std::isfinite(c.constantValue(v)))
            fail("The range of " + result_.parameter + " needs numbers");
        return c.constantValue(v);
    }

    void setParametric(const std::vector<Val>& members) {
        const double from = bound(0), to = bound(1);
        if (from >= to) fail("The range of " + result_.parameter + " must go from low to high");
        if (members.size() > kMaxCurves) fail("At most 500 curves fit on one line");
        Curve curve;
        for (const Val& v : members)
            curve.parametric.push_back({c_.emit(v.x), c_.emit(v.y), from, to,
                                        context_.degrees ? 180 : 3.14159265358979323846});
        setCurve(std::move(curve));
    }

    void polar(Tokens body) {
        result_.parameter = "θ";
        if (body.empty()) fail("Nothing after '='");
        c_.forbidCoordinates("A polar equation can't depend on x or y");
        const int theta = c_.x(), angle = c_.angle(theta);
        const Val r = c_.lower(*single(body), {{"theta", theta}});
        std::vector<Val> members;
        for (std::size_t i = 0; i < (r.isList() ? c_.length(r) : 1); ++i) {
            const int radius = Compiler::number(c_.item(r, i));
            const int x = c_.binary(Op::Mul, radius, c_.unary(Op::Cos, angle));
            const int y = c_.binary(Op::Mul, radius, c_.unary(Op::Sin, angle));
            const Env env{{"theta", theta}, {"r", radius}, {"x", x}, {"y", y}};
            const int condition = c_.item(restriction(env), i).x;
            members.push_back({restricted(condition, x), restricted(condition, y)});
        }
        setParametric(members);
    }

    // ------------------------------------------------------------ expressions

    void setValue(const std::vector<int>& values, bool isList) {
        result_.isList = isList;
        for (int v : values) result_.values.push_back(c_.constantValue(v));
        if (!isList) result_.value = result_.values[0];
    }

    void plain(Tokens body) {
        const auto list = parseList(body, context_.functions);
        if (list.size() > 1 || isPoint(*list[0])) return points(list);
        const Val v = c_.lower(*list[0], {});
        const Val condition = restriction({{"y", v}});
        const Val shown = c_.broadcast({v, condition}, [&](const std::vector<Val>& i) -> Val {
            return restricted(i[1].x, Compiler::number(i[0]));
        });
        std::vector<int> members;
        for (std::size_t i = 0; i < (shown.isList() ? c_.length(shown) : 1); ++i)
            members.push_back(c_.item(shown, i).x);
        if (c_.isConstant(shown)) {
            result_.kind = Kind::Value;
            return setValue(members, shown.isList());
        }
        drawFunctions(members, "Add '=' to make this an equation");
    }

    void drawFunctions(const std::vector<int>& members, const char* errorIfY) {
        if (members.size() > kMaxCurves) fail("At most 500 curves fit on one line");
        Curve curve;
        for (int v : members) {
            Program p = c_.emit(v);
            if (p.usesY) fail(errorIfY);
            curve.boundaries.push_back({Boundary::YofX, std::move(p)});
        }
        setCurve(std::move(curve));
    }

    // A free t is the parameter of a curve, so it doesn't count as undefined here.
    bool isPoint(const Node& n) const {
        Compiler c(defs_, context_.degrees);
        Env env;
        if (!defs_.contains("t")) env.emplace("t", c.x());
        try {
            return c.holdsPoints(c.lower(n, env));
        } catch (const Failure& f) {
            if (f.missing != "t") throw;
            return false;
        }
    }

    // `n` is the expression that gave the value. If it's written as (a, b), the
    // coordinates can be changed there.
    Point pointFrom(const Node* n, Val value) const {
        auto coordinate = [&](std::size_t i, int v) {
            Coordinate c{c_.constantValue(v)};
            if (!n || n->type != Node::Tuple) return c;
            const Node& written = *n->kids[i];
            c.begin = written.begin;
            c.end = written.end;
            if (written.type == Node::Name && !isConstantName(written.name))
                c.variable = written.name;
            return c;
        };
        return {coordinate(0, value.x), coordinate(1, value.y)};
    }

    void addPoints(const Node& n, Val value, std::vector<Point>& points) const {
        if (!value.isList()) return points.push_back(pointFrom(&n, value));
        const std::size_t size = c_.length(value);
        const bool written = n.type == Node::List && n.kids.size() == size;
        for (std::size_t i = 0; i < size; ++i)
            points.push_back(pointFrom(written ? n.kids[i].get() : nullptr, c_.item(value, i)));
    }

    void points(const std::vector<NodePtr>& list) {
        c_.forbidCoordinates("Point coordinates can't depend on x or y");
        Env parameter;
        if (!defs_.contains("t")) parameter.emplace("t", c_.x());
        std::vector<Point> points;
        std::vector<Val> curves;
        for (const NodePtr& item : list) {
            const Val value = c_.lower(*item, parameter);
            if (!c_.holdsPoints(value) && !(value.isList() && c_.length(value) == 0))
                fail("Expected a list of points like (1, 2), (3, 4)");
            std::vector<Val> shown;
            const std::size_t size = value.isList() ? c_.length(value) : 1;
            bool moves = false;
            std::vector<char> visible;
            for (std::size_t i = 0; i < size; ++i) {
                const Val p = c_.item(value, i);
                Env env = parameter;
                env.insert_or_assign("x", p.x);
                env.insert_or_assign("y", p.y);
                const int condition =
                    restrictions_.empty() ? c_.always() : c_.item(restriction(env), i).x;
                visible.push_back(!c_.isConstant(condition) || c_.constantValue(condition) != 0);
                shown.push_back({restricted(condition, p.x), restricted(condition, p.y)});
                moves |= !c_.isConstant(p) || !c_.isConstant(condition);
            }
            if (moves) {
                result_.parameter = "t";
                if (list.size() > 1) fail("Put each parametric curve on its own line");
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

    // ------------------------------------------------------------ definitions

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
        std::vector<Val> members;
        for (std::size_t i = 0; i < (v->isList() ? c_.length(*v) : 1); ++i)
            members.push_back(c_.item(*v, i));
        if (!c_.holdsPoints(*v)) {
            std::vector<int> numbers;
            for (const Val& m : members) numbers.push_back(m.x);
            return drawFunctions(numbers, "");
        }
        result_.parameter = s_.params[0] == "theta" ? "θ" : s_.params[0];
        setParametric(members);
    }

    void variable(const Definition& def) {
        const std::string& name = s_.defines;
        const Val v = c_.expand(name, def, {});
        if (!c_.isConstant(v))
            fail("'" + name + "' can't depend on x or y; try " + name +
                 (c_.holdsPoints(v) ? "(t) = ..." : "(x) = ..."));
        result_.name = name;
        const Node* body = def.body[0].get();
        if (c_.holdsPoints(v)) {
            // Look past restrictions, as in A = (1, 2) {a > 0}.
            while (body->type == Node::Operation && body->op == Op::Mul &&
                   body->kids[1]->type == Node::Piecewise)
                body = body->kids[0].get();
            result_.kind = Kind::Points;
            addPoints(*body, v, result_.points);
            return;
        }
        result_.kind = Kind::Variable;
        std::vector<int> members;
        for (std::size_t i = 0; i < (v.isList() ? c_.length(v) : 1); ++i)
            members.push_back(c_.item(v, i).x);
        setValue(members, v.isList());
        if (body->type == Node::Operation && body->op == Op::Neg) body = body->kids[0].get();
        result_.slider = body->type == Node::Number;
    }

    // Reports errors in a function's body. Parameters can stand for numbers, points or
    // lists, so it's fine if any combination works.
    void checkArguments(const Definition& def) const {
        const std::size_t count = def.params.size();
        const bool every = count <= 3; // otherwise, only the same kind for all of them
        std::size_t combinations = 4;
        for (std::size_t i = 1; every && i < count; ++i) combinations *= 4;
        for (std::size_t k = 0; k < combinations; ++k) {
            Compiler c(defs_, context_.degrees);
            const Val one = c.constant(1), point{one.x, one.x};
            const Val numbers = c.makeList({one, c.constant(2), c.constant(3)});
            const Val examples[] = {one, point, numbers, c.makeList({point, point, point})};
            std::vector<Val> args;
            for (std::size_t i = 0, rest = k; i < count; ++i, rest /= every ? 4 : 1)
                args.push_back(examples[rest % 4]);
            try {
                c.expand(s_.defines, def, args);
                return;
            } catch (const Failure& f) {
                if (!f.wrongType || k + 1 == combinations) throw;
            }
        }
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
                    v = c_.lower(*single(Tokens(tokens).first(tokens.size() - 1)), {});
                }
                if (!c_.isConstant(v)) fail("Values in a table can't depend on x or y");
                const std::size_t rows = v.isList() ? c_.length(v) : usedRows(columns[0]);
                for (std::size_t i = 0; i < rows; ++i)
                    values.push_back(c_.constantValue(Compiler::number(c_.item(v, i))));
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
};

Definition constantDefinition(double value) {
    Definition def;
    def.body.push_back(makeNumber(value));
    return def;
}

// The values in a column. Empty cells are undefined.
Definition columnDefinition(const Column& column, const std::set<std::string>& functions) {
    Definition def;
    NodePtr list = makeNode(Node::List);
    for (std::size_t i = 0; i < usedRows(column); ++i) {
        if (isBlank(column.cells[i])) {
            list->kids.push_back(makeNumber(kNaN));
            continue;
        }
        try {
            const auto tokens = tokenize(column.cells[i]);
            auto cell = parseList(Tokens(tokens).first(tokens.size() - 1), functions);
            if (cell.size() != 1) fail("Unexpected ','");
            list->kids.push_back(std::move(cell[0]));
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

bool isComputed(const Column& column) {
    return !isBlank(column.header) && columnName(column.header).empty();
}

std::vector<Analysis> analyze(std::span<const Input> lines, bool degrees) {
    std::vector<Statement> statements;
    bool definesTheta = false;
    for (const Input& line : lines) {
        const Statement& s = statements.emplace_back(
            line.columns.empty() ? readStatement(line.text) : Statement{});
        definesTheta |= s.defines == "theta";
    }

    std::set<std::string> functions, repeated;
    Definitions defs;
    auto define = [&](const std::string& name) {
        if (!defs.try_emplace(name).second) repeated.insert(name);
    };
    for (std::size_t i = 0; i < lines.size(); ++i) {
        Statement& s = statements[i];
        for (const Column& column : lines[i].columns)
            if (const std::string name = columnName(column.header); !name.empty()) define(name);
        if (s.defines == "r" && s.params.empty() && !definesTheta) {
            for (const Token& t : s.tokens) s.polar |= t.type == Tok::Name && t.text == "theta";
            if (s.polar) s.defines.clear();
        }
        if (s.defines.empty()) continue;
        define(s.defines);
        if (!s.params.empty()) functions.insert(s.defines);
    }
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const Statement& s = statements[i];
        for (const Column& column : lines[i].columns)
            if (const std::string name = columnName(column.header); !name.empty())
                defs[name] = columnDefinition(column, functions);
        if (s.defines.empty()) continue;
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

    std::vector<Analysis> results(lines.size());
    const Context context{defs, functions, degrees};
    auto attempt = [&](std::size_t i, auto action) {
        Analysis& a = results[i];
        try {
            action(a);
        } catch (const Failure& f) {
            Analysis failed;
            failed.kind = Kind::Error;
            failed.error = f.message;
            failed.missing = f.missing;
            failed.parameter = std::move(a.parameter);
            failed.columns = std::move(a.columns);
            a = std::move(failed);
        }
    };
    // Regressions go first, because what they find can be used everywhere.
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const Statement& s = statements[i];
        if (!s.error.empty() || s.relations.empty() || s.relations[0].text != "~") continue;
        attempt(i, [&](Analysis& a) { StatementAnalyzer(s, lines[i], context, a).regression(); });
        for (const auto& [name, value] : results[i].fitted)
            defs.insert_or_assign(name, constantDefinition(value));
    }
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const Statement& s = statements[i];
        attempt(i, [&](Analysis& a) {
            if (!s.error.empty()) fail(s.error);
            if (a.kind != Kind::Empty) return; // a regression
            if (lines[i].columns.empty() && isNote(lines[i].text)) a.kind = Kind::Note;
            else if (!lines[i].columns.empty() || s.tokens.size() > 1)
                StatementAnalyzer(s, lines[i], context, a).run();
        });
    }
    return results;
}

std::vector<Analysis> analyze(const std::vector<std::string>& lines) {
    std::vector<Input> inputs;
    for (const std::string& line : lines) inputs.emplace_back().text = line;
    return analyze(inputs);
}

const char* defaultBound(const std::string& parameter, int which, bool degrees) {
    if (which == 0) return "0";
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
