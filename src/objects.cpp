// What isn't a number, point or list: probability distributions, tests, colors, shapes and
// actions. Those that have numbers inside, like a test's p-value, give them as ordinary nodes.
#include "compiler.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <numbers>
#include <numeric>
#include <utility>

#include "statistics.h"

namespace desmic {
namespace {

constexpr std::size_t kMostRandom = 10000;

std::string listOf(std::initializer_list<const char*> examples) {
    std::string text;
    for (const char* e : examples) text += (text.empty() ? "" : " or ") + std::string(e);
    return text;
}

} // namespace

// For formulas that are written the way they're in a textbook
struct Compiler::Term {
    Compiler* c;
    int node;

    Term with(double v) const { return {c, c->constant(v)}; }
    Term apply(Op op) const { return {c, c->add(op, node)}; }
    Term apply(Op op, Term b) const { return {c, c->binary(op, node, b.node)}; }

    friend Term operator+(Term a, Term b) { return a.apply(Op::Add, b); }
    friend Term operator-(Term a, Term b) { return a.apply(Op::Sub, b); }
    friend Term operator*(Term a, Term b) { return a.apply(Op::Mul, b); }
    friend Term operator/(Term a, Term b) { return a.apply(Op::Div, b); }
    friend Term operator+(Term a, double b) { return a + a.with(b); }
    friend Term operator-(Term a, double b) { return a - a.with(b); }
    friend Term operator*(Term a, double b) { return a * a.with(b); }
    friend Term operator/(Term a, double b) { return a / a.with(b); }
    friend Term operator-(double a, Term b) { return b.with(a) - b; }
    friend Term operator/(double a, Term b) { return b.with(a) / b; }
    Term operator-() const { return apply(Op::Neg); }
    Term squared() const { return *this * *this; }
    // This where the condition holds, and undefined elsewhere
    Term where(int condition) const { return {c, c->select(condition, node, c->undefined())}; }
};

// ---------------------------------------------------------------- basics

std::uint64_t mixed(std::uint64_t a, std::uint64_t b) {
    std::uint64_t h = a + 0x9E3779B97F4A7C15u * (b + 1);
    h = (h ^ (h >> 30)) * 0xBF58476D1CE4E5B9u;
    h = (h ^ (h >> 27)) * 0x94D049BB133111EBu;
    return h ^ (h >> 31);
}

std::uint64_t hashOf(const std::string& text) {
    std::uint64_t h = 0xCBF29CE484222325u;
    for (const char c : text) h = (h ^ std::uint8_t(c)) * 0x100000001B3u;
    return h;
}

Compiler::PlaceScope::PlaceScope(Compiler& c, std::uint64_t outer, std::uint64_t within)
    : c_(c), before_(std::exchange(c.place_, mixed(outer, within))) {}
Compiler::PlaceScope::PlaceScope(Compiler& c, std::uint64_t outer, const std::string& name)
    : PlaceScope(c, outer, hashOf(name)) {}

Compiler::Val Compiler::makeObject(Object object) {
    const auto [it, isNew] = sharedObjects_.try_emplace(std::move(object), int(objects_.size()));
    if (isNew) objects_.push_back(it->first);
    Val v(-1);
    v.object = it->second;
    return v;
}

Compiler::Val Compiler::nothingLike(Val v) {
    if (isAction(v)) return makeObject({Object::Action, {}});
    const int none = undefined();
    return v.isPoint() ? Val(none, none, v.isSpatial() ? none : -1) : Val(none);
}

int Compiler::statistic(int which, int a, int b, int c) {
    return add(Op::Statistic, a, b, which, c);
}

// ---------------------------------------------------------------- distributions

int Compiler::normalDensity(int z) {
    const Term t{this, z};
    return ((-(t.squared() / 2)).apply(Op::Exp) / std::sqrt(2 * std::numbers::pi)).node;
}

// x^(shape-1) e^-x / Γ(shape), for x >= 0
int Compiler::gammaDensity(int shape, int x) {
    const Term s{this, shape}, at{this, x};
    const Term scale{this, statistic(int(Statistic::LnGamma), shape)};
    return (at.apply(Op::Pow, s - 1) * (-at - scale).apply(Op::Exp)).node;
}

int Compiler::tDensity(int t, int dof) {
    const Term n{this, dof}, at{this, t};
    const Term top{this, statistic(int(Statistic::LnGamma), ((n + 1) / 2).node)};
    const Term bottom{this, statistic(int(Statistic::LnGamma), (n / 2).node)};
    return ((top - bottom).apply(Op::Exp) / (n * std::numbers::pi).apply(Op::Sqrt) *
            (at.squared() / n + 1).apply(Op::Pow, -((n + 1) / 2)))
        .node;
}

int Compiler::statisticDerivative(int node, int da, int db, int dc) {
    const Value v = nodes_[node];
    const int zero = constant(0);
    auto onlyBy = [&](int first, int second) {
        if (first != zero || second != zero)
            fail("Can't differentiate with respect to a distribution's parameter");
    };
    switch (Statistic(int(v.imm))) {
    case Statistic::LnGamma: return times(add(Op::Digamma, v.a), da);
    case Statistic::NormalCdf: return times(normalDensity(v.a), da);
    case Statistic::NormalInverse: return over(da, normalDensity(node));
    case Statistic::GammaCdf: return onlyBy(da, dc), times(gammaDensity(v.a, v.b), db);
    case Statistic::GammaUpper:
        return onlyBy(da, dc), minus(zero, times(gammaDensity(v.a, v.b), db));
    case Statistic::GammaInverse: return onlyBy(da, dc), over(db, gammaDensity(v.a, node));
    case Statistic::TCdf: return onlyBy(db, dc), times(tDensity(v.a, v.b), da);
    case Statistic::TInverse: return onlyBy(db, dc), over(da, tDensity(node, v.b));
    default: fail("Can't differentiate functions of whole numbers");
    }
}

int Compiler::density(const Object& d, int at) {
    const Term x{this, at}, a{this, number(d.parts[0])};
    const Term b = d.parts.size() > 1 ? Term{this, number(d.parts[1])} : a;
    const int zero = constant(0);
    auto positive = [&](Term t) { return compare(">", t.node, zero); };
    switch (d.kind) {
    case Object::Normal:
        return (Term{this, normalDensity(((x - a) / b).node)} / b).where(positive(b)).node;
    case Object::T: return Term{this, tDensity(at, a.node)}.where(positive(a)).node;
    case Object::ChiSquared: {
        const Term inside = Term{this, gammaDensity((a / 2).node, (x / 2).node)} / 2;
        return Term{this, select(compare(">=", at, zero), inside.node, zero)}
            .where(positive(a))
            .node;
    }
    case Object::Uniform: {
        const int inside = both(compare("<=", a.node, at), compare("<=", at, b.node));
        const Term height = 1 / (b - a);
        return Term{this, select(inside, height.node, zero)}
            .where(compare("<", a.node, b.node))
            .node;
    }
    case Object::Binomial: return statistic(int(Statistic::BinomialPdf), at, a.node, b.node);
    case Object::Poisson: return statistic(int(Statistic::PoissonPdf), at, a.node);
    case Object::Geometric: {
        const int valid =
            both(compare(">=", at, constant(1)), compare("=", at, x.apply(Op::Floor).node));
        const Term chance = a * (1 - a).apply(Op::Pow, x - 1);
        return Term{this, select(valid, chance.node, zero)}
            .where(both(positive(a), compare("<=", a.node, constant(1))))
            .node;
    }
    default: failType("This needs a distribution");
    }
}

int Compiler::cumulative(const Object& d, int at, bool below) {
    // For whole numbers, everything less than 2.5 is everything up to 2.
    if (below && d.isDiscrete()) at = (Term{this, at}.apply(Op::Ceil) - 1).node;
    const Term x{this, at}, a{this, number(d.parts[0])};
    const Term b = d.parts.size() > 1 ? Term{this, number(d.parts[1])} : a;
    const int zero = constant(0), one = constant(1);
    auto positive = [&](Term t) { return compare(">", t.node, zero); };
    switch (d.kind) {
    case Object::Normal:
        return Term{this, statistic(int(Statistic::NormalCdf), ((x - a) / b).node)}
            .where(positive(b))
            .node;
    case Object::T: return statistic(int(Statistic::TCdf), at, a.node);
    case Object::ChiSquared: return statistic(int(Statistic::GammaCdf), (a / 2).node, (x / 2).node);
    case Object::Uniform: {
        const Term part = ((x - a) / (b - a));
        return Term{this, add(Op::Max, zero, add(Op::Min, one, part.node))}
            .where(compare("<", a.node, b.node))
            .node;
    }
    case Object::Binomial: return statistic(int(Statistic::BinomialCdf), at, a.node, b.node);
    case Object::Poisson: return statistic(int(Statistic::PoissonCdf), at, a.node);
    case Object::Geometric: {
        const Term sum = 1 - (1 - a).apply(Op::Pow, x.apply(Op::Floor));
        return Term{this, select(compare(">=", at, one), sum.node, zero)}
            .where(both(positive(a), compare("<=", a.node, one)))
            .node;
    }
    default: failType("This needs a distribution");
    }
}

int Compiler::inverseCdf(const Object& d, int probability) {
    const Term p{this, probability}, a{this, number(d.parts[0])};
    const Term b = d.parts.size() > 1 ? Term{this, number(d.parts[1])} : a;
    const int zero = constant(0), one = constant(1);
    const int valid = both(compare(">=", p.node, zero), compare("<=", p.node, one));
    switch (d.kind) {
    case Object::Normal: {
        const Term z{this, statistic(int(Statistic::NormalInverse), p.node)};
        return (z * b + a).where(compare(">", b.node, zero)).node;
    }
    case Object::T: return statistic(int(Statistic::TInverse), p.node, a.node);
    case Object::ChiSquared:
        return (Term{this, statistic(int(Statistic::GammaInverse), (a / 2).node, p.node)} * 2).node;
    case Object::Uniform:
        return (p * (b - a) + a).where(both(valid, compare("<", a.node, b.node))).node;
    case Object::Binomial:
        return statistic(int(Statistic::BinomialInverse), p.node, a.node, b.node);
    case Object::Poisson: return statistic(int(Statistic::PoissonInverse), p.node, a.node);
    case Object::Geometric: {
        // Without rounding errors making the result one too large
        const Term exact = (1 - p).apply(Op::Ln) / (1 - a).apply(Op::Ln);
        const Term whole{this, add(Op::Max, one, (exact - 1e-12).apply(Op::Ceil).node)};
        return whole
            .where(both(valid, both(compare(">", a.node, zero), compare("<=", a.node, one))))
            .node;
    }
    default: failType("This needs a distribution");
    }
}

int Compiler::moment(const Object& d, bool variance) {
    const Term a{this, number(d.parts[0])};
    const Term b = d.parts.size() > 1 ? Term{this, number(d.parts[1])} : a;
    switch (d.kind) {
    case Object::Normal: return variance ? b.squared().node : a.node;
    case Object::T:
        if (variance) return (a / (a - 2)).where(compare(">", a.node, constant(2))).node;
        return a.with(0).where(compare(">", a.node, constant(1))).node;
    case Object::ChiSquared: return variance ? (a * 2).node : a.node;
    case Object::Uniform: return variance ? ((b - a).squared() / 12).node : ((a + b) / 2).node;
    case Object::Binomial: return variance ? (a * b * (1 - b)).node : (a * b).node;
    case Object::Poisson: return a.node;
    case Object::Geometric: return variance ? ((1 - a) / a.squared()).node : (1 / a).node;
    default: failType("This needs a distribution");
    }
}

std::optional<Compiler::Val> Compiler::makeDistribution(const std::string& name,
                                                        const std::vector<Val>& given) {
    struct Form {
        const char* name;
        Object::Kind kind;
        std::size_t least;            // how many of the parameters are needed
        std::vector<double> defaults; // for all of them
        const char* example;
    };
    static const Form kForms[] = {
        {"normaldist", Object::Normal, 0, {0, 1}, "normaldist(mean, standard deviation)"},
        {"tdist", Object::T, 1, {1}, "tdist(degrees of freedom)"},
        {"chisqdist", Object::ChiSquared, 1, {1}, "chisqdist(degrees of freedom)"},
        {"uniformdist", Object::Uniform, 0, {0, 1}, "uniformdist(minimum, maximum)"},
        {"binomialdist", Object::Binomial, 1, {1, 0.5}, "binomialdist(trials, probability)"},
        {"poissondist", Object::Poisson, 1, {1}, "poissondist(mean)"},
        {"geodist", Object::Geometric, 1, {0.5}, "geodist(probability)"}};
    for (const Form& form : kForms) {
        if (name != form.name) continue;
        if (given.size() < form.least || given.size() > form.defaults.size())
            fail("Write it like " + std::string(form.example));
        std::vector<Val> args = given;
        while (args.size() < form.defaults.size())
            args.push_back(constant(form.defaults[args.size()]));
        return broadcast(args, [&](const std::vector<Val>& v) -> Val {
            for (const Val& part : v) number(part);
            return makeObject({form.kind, v});
        });
    }
    return std::nullopt;
}

// ---------------------------------------------------------------- tests

std::optional<Compiler::Val> Compiler::makeTest(const std::string& name,
                                                const std::vector<Val>& args) {
    if (name != "ztest" && name != "ttest" && name != "zproptest" && name != "chisqgof" &&
        name != "chisqtest")
        return std::nullopt;
    std::vector<Val> lists;
    std::vector<Term> numbers;
    for (const Val& v : args) {
        if (v.isList()) lists.push_back(v);
        else numbers.push_back({this, number(v)});
    }
    const std::size_t given = args.size();
    auto measure = [&](const char* what, Val list) {
        return Term{this, number(listFunction(what, {list}))};
    };
    auto size = [&](Val list) { return Term{this, constant(double(length(list)))}; };
    const int zero = constant(0);

    if (name == "ztest" || name == "ttest") {
        const bool isZ = name == "ztest";
        struct Sample {
            Term n, mean, deviation;
        };
        std::vector<Sample> samples;
        if (lists.empty() && (given == 3 || given == 6)) {
            for (std::size_t i = 0; i < given; i += 3)
                samples.push_back({numbers[i], numbers[i + 1], numbers[i + 2]});
        } else if (!lists.empty() && lists.size() <= 2 &&
                   numbers.size() == (isZ ? lists.size() : 0)) {
            for (std::size_t i = 0; i < lists.size(); ++i)
                samples.push_back({size(lists[i]), measure("mean", lists[i]),
                                   isZ ? numbers[i] : measure("stdev", lists[i])});
        } else {
            fail("Write it like " + (isZ ? listOf({"ztest(list, standard deviation)",
                                                   "ztest(size, mean, standard deviation)"})
                                         : listOf({"ttest(list)", "ttest(list, list)",
                                                   "ttest(size, mean, standard deviation)"})));
        }
        const Sample& a = samples[0];
        const Term shareA = a.deviation.squared() / a.n;
        if (samples.size() == 1) {
            const Val estimate = a.mean.node, error = shareA.apply(Op::Sqrt).node;
            if (isZ) return makeObject({Object::ZTest, {estimate, error, zero}});
            return makeObject({Object::TTest, {estimate, error, zero, (a.n - 1).node}});
        }
        const Sample& b = samples[1];
        const Term shareB = b.deviation.squared() / b.n, all = shareA + shareB;
        const Val estimate = (a.mean - b.mean).node, error = all.apply(Op::Sqrt).node;
        if (isZ) return makeObject({Object::ZTest, {estimate, error, zero}});
        // Welch's test, which doesn't assume that both have the same variance
        const Term dof =
            all.squared() / (shareA.squared() / (a.n - 1) + shareB.squared() / (b.n - 1));
        return makeObject({Object::TTest, {estimate, error, zero, dof.node}});
    }

    if (name == "zproptest") {
        if (!lists.empty() || (given != 2 && given != 4))
            fail("Write it like " + listOf({"zproptest(successes, trials)",
                                            "zproptest(successes, trials, successes, trials)"}));
        std::vector<Val> parts;
        for (const Term& t : numbers) parts.push_back(t.node);
        auto spread = [](Term p, Term n) { return p * (1 - p) / n; };
        const Term p = numbers[0] / numbers[1];
        if (given == 2) {
            parts.insert(parts.begin(),
                         {p.node, spread(p, numbers[1]).apply(Op::Sqrt).node, constant(0.5)});
        } else {
            const Term q = numbers[2] / numbers[3];
            parts.insert(
                parts.begin(),
                {(p - q).node, (spread(p, numbers[1]) + spread(q, numbers[3])).apply(Op::Sqrt).node,
                 zero});
        }
        return makeObject({Object::ProportionTest, std::move(parts)});
    }

    if (name == "chisqgof") {
        if (given != 2 || lists.size() != 2)
            fail("Write it like chisqgof(observed, expected) with two lists");
        if (length(lists[0]) != length(lists[1])) fail("'chisqgof' needs lists of the same length");
        if (length(lists[0]) < 2) fail("'chisqgof' needs at least two categories");
        Term sum{this, zero};
        for (std::size_t i = 0; i < length(lists[0]); ++i) {
            const Term o{this, number(item(lists[0], i))}, e{this, number(item(lists[1], i))};
            sum = sum + (o - e).squared() / e;
        }
        return makeObject(
            {Object::ChiSquaredTest, {sum.node, constant(double(length(lists[0])) - 1)}});
    }

    if (name == "chisqtest") {
        if (lists.size() < 2 || lists.size() != given)
            fail("Write it like chisqtest(list, list), with a list for each row of the table");
        const std::size_t columns = length(lists[0]);
        for (const Val& l : lists)
            if (length(l) != columns) fail("'chisqtest' needs lists of the same length");
        if (columns < 2) fail("'chisqtest' needs at least two columns");
        auto cell = [&](std::size_t r, std::size_t c) {
            return Term{this, number(item(lists[r], c))};
        };
        std::vector<Term> rowSums, columnSums;
        Term all{this, zero}, sum = all;
        for (std::size_t r = 0; r < lists.size(); ++r) {
            rowSums.push_back(measure("total", lists[r]));
            all = all + rowSums.back();
        }
        for (std::size_t c = 0; c < columns; ++c) {
            columnSums.push_back(cell(0, c));
            for (std::size_t r = 1; r < lists.size(); ++r)
                columnSums.back() = columnSums.back() + cell(r, c);
        }
        for (std::size_t r = 0; r < lists.size(); ++r)
            for (std::size_t c = 0; c < columns; ++c) {
                const Term expected = rowSums[r] * columnSums[c] / all;
                sum = sum + (cell(r, c) - expected).squared() / expected;
            }
        return makeObject({Object::ChiSquaredTest,
                           {sum.node, constant(double((lists.size() - 1) * (columns - 1)))}});
    }
    return std::nullopt;
}

int Compiler::statisticOf(const Object& o, const std::string& name) {
    auto part = [&](std::size_t i) { return Term{this, number(o.parts[i])}; };
    auto missing = [&]() -> int { failType("This doesn't have ." + name); };
    if (o.kind == Object::Interval) {
        if (name == "lower") return part(0).node;
        if (name == "upper") return part(1).node;
        if (name == "estimate") return ((part(0) + part(1)) / 2).node;
        return missing();
    }
    if (o.kind == Object::Summary) {
        const char* const names[] = {"min", "lower", "median", "upper", "max"};
        for (std::size_t i : {0, 2, 4})
            if (name == names[i]) return part(i).node;
        return missing();
    }
    if (!o.isTest()) failType("'" + name + "' needs a test, like ttest(L)");

    if (o.kind == Object::ChiSquaredTest) {
        const Term shape = part(1) / 2, at = part(0) / 2;
        if (name == "score") return part(0).node;
        if (name == "dof") return part(1).node;
        if (name == "p" || name == "pright")
            return statistic(int(Statistic::GammaUpper), shape.node, at.node);
        if (name == "pleft") return statistic(int(Statistic::GammaCdf), shape.node, at.node);
        return missing();
    }
    if (name == "estimate") return part(0).node;
    if (name == "stderr") return part(1).node;
    if (name == "dof") return o.kind == Object::TTest ? part(3).node : missing();
    const Term difference = part(0) - part(2);
    Term error = part(1);
    if (o.kind == Object::ProportionTest) {
        // A test assumes that the hypothesis is right, unlike a confidence interval.
        if (o.parts.size() == 5) {
            error = (part(2) * (1 - part(2)) / part(4)).apply(Op::Sqrt);
        } else if (isValue(part(2).node, 0)) {
            const Term pooled = (part(3) + part(5)) / (part(4) + part(6));
            error = (pooled * (1 - pooled) * (1 / part(4) + 1 / part(6))).apply(Op::Sqrt);
        }
    }
    const Term score = difference / error;
    if (name == "score") return score.node;
    // Always from the lower end, where small values are precise
    auto upTo = [&](Term z) {
        if (o.kind == Object::TTest)
            return Term{this, statistic(int(Statistic::TCdf), z.node, part(3).node)};
        return Term{this, statistic(int(Statistic::NormalCdf), z.node)};
    };
    if (name == "pleft") return upTo(score).node;
    if (name == "pright") return upTo(-score).node;
    if (name == "p") return (upTo(-score.apply(Op::Abs)) * 2).node;
    return missing();
}

Compiler::Val Compiler::confidence(const Object& test, int level) {
    if (!test.isTest() || test.kind == Object::ChiSquaredTest)
        failType("'conf' needs a test of means or proportions, like ttest(L)");
    const Term outside = (1 - Term{this, level}) / 2;
    const Term estimate{this, number(test.parts[0])}, error{this, number(test.parts[1])};
    const Term reach{this,
                     test.kind == Object::TTest
                         ? statistic(int(Statistic::TInverse), outside.node, number(test.parts[3]))
                         : statistic(int(Statistic::NormalInverse), outside.node)}; // negative
    return makeObject(
        {Object::Interval, {(estimate + reach * error).node, (estimate - reach * error).node}});
}

// ---------------------------------------------------------------- lists

std::vector<double> Compiler::sortedConstants(Val list, const std::string& what) {
    std::vector<double> values = constants(list, what);
    std::erase_if(values, [](double v) { return std::isnan(v); });
    std::sort(values.begin(), values.end());
    return values;
}

// The first and third are medians of what's on either side of the median, without it.
double Compiler::quartile(const std::vector<double>& sorted, int which) {
    const std::size_t n = sorted.size();
    if (n == 0) return kNaN;
    auto median = [&](std::size_t from, std::size_t to) {
        const std::size_t middle = (from + to) / 2;
        return (to - from) % 2 ? sorted[middle] : (sorted[middle - 1] + sorted[middle]) / 2;
    };
    if (n == 1 || which <= 0) return sorted[0];
    if (which == 1) return median(0, n / 2);
    if (which == 2) return median(0, n);
    return which == 3 ? median((n + 1) / 2, n) : sorted[n - 1];
}

namespace {

// From 0 to 1, without either
double uniform(std::uint64_t h) { return (double(h >> 11) + 0.5) * 0x1p-53; }

} // namespace

// random(), random(count), random(list or distribution, count), each with a seed after the count
Compiler::Val Compiler::randomValues(const Node& n, const std::vector<Val>& args) {
    ++drawn_;
    const bool hasSource = !args.empty() && (args[0].isList() || args[0].isObject());
    const std::vector<Val> rest(args.begin() + hasSource, args.end());
    if (rest.size() > 2) fail("Write it like random(L, count, seed)");
    if (hasSource && args[0].isObject() && !object(args[0]).isDistribution())
        failType("'random' needs a list or a distribution");
    std::size_t count = 1;
    if (!rest.empty()) {
        const int typed = number(rest[0]);
        if (!isConstant(typed) || !(constantValue(typed) >= 0))
            fail("'random' needs to know how many");
        if (constantValue(typed) > double(kMostRandom)) fail("Lists can have at most 10000 items");
        count = std::size_t(constantValue(typed));
    }
    std::uint64_t key = mixed(place_, std::uint64_t(n.count));
    if (rest.size() == 2) {
        const int typed = number(rest[1]);
        if (!isConstant(typed)) fail("A seed can't depend on x or y");
        key = mixed(1, std::bit_cast<std::uint64_t>(constantValue(typed)));
    }
    std::vector<Val> values;
    for (std::size_t i = 0; i < count; ++i) {
        const double u = uniform(mixed(key, i));
        if (!hasSource) values.push_back(constant(u));
        else if (args[0].isObject()) values.push_back(inverseCdf(object(args[0]), constant(u)));
        else if (length(args[0]) == 0) values.push_back(undefined());
        else
            values.push_back(item(
                args[0], std::min(std::size_t(u * double(length(args[0]))), length(args[0]) - 1)));
    }
    return rest.empty() ? values[0] : makeList(values);
}

Compiler::Val Compiler::shuffled(const Node& n, const std::vector<Val>& args) {
    if (args.empty() || args.size() > 2 || !args[0].isList()) fail("Write it like shuffle(L)");
    ++drawn_;
    std::uint64_t key = mixed(place_, std::uint64_t(n.count));
    if (args.size() == 2) {
        const int typed = number(args[1]);
        if (!isConstant(typed)) fail("A seed can't depend on x or y");
        key = mixed(2, std::bit_cast<std::uint64_t>(constantValue(typed)));
    }
    std::vector<Val> all = items(args[0]);
    for (std::size_t i = all.size(); i > 1; --i)
        std::swap(all[i - 1],
                  all[std::min(std::size_t(uniform(mixed(key, i)) * double(i)), i - 1)]);
    return makeList(all);
}

// ---------------------------------------------------------------- what's drawn

std::optional<Compiler::Val> Compiler::makePicture(const std::string& name,
                                                   const std::vector<Val>& args) {
    if (name == "polygon") {
        auto make = [&](std::vector<Val> corners) {
            if (std::any_of(corners.begin(), corners.end(), [](Val v) { return v.isComplex(); }))
                for (Val& v : corners) v = asPoint(v);
            for (const Val& p : corners)
                if (!p.isPoint())
                    failType("'polygon' needs points, like polygon((0, 0), (1, 0), (0, 1))");
            return makeObject({Object::Polygon, corners});
        };
        if (args.size() == 1 && args[0].isList()) return make(items(args[0]));
        return broadcast(args, make);
    }
    if (name == "segment" || name == "triangle" || name == "vector" || name == "sphere") {
        const bool needsSpace = name == "vector" || name == "sphere";
        if (needsSpace && !space_) failWithoutSpace("'" + name + "' needs 3D mode, which is in the settings");
        checkCount(name, args.size(), name == "triangle" ? 3 : 2);
        return broadcast(args, [&](const std::vector<Val>& v) -> Val {
            if (name == "sphere") {
                if (!v[0].isPoint()) failType("Write it like sphere((0, 0, 0), 1), with a center and a radius");
                return makeObject({Object::Sphere, {v[0], number(v[1])}});
            }
            for (const Val& p : v)
                if (!p.isPoint() || p.isSpatial() != v[0].isSpatial())
                    failType("'" + name + "' needs points, all with as many coordinates");
            return makeObject({name == "vector" ? Object::Arrow : Object::Polygon, v});
        });
    }
    if (name == "histogram" || name == "dotplot" || name == "boxplot") {
        const bool isBox = name == "boxplot";
        if (args.size() > (isBox ? 3u : 2u))
            fail("Write it like " + name + (isBox ? "(L)" : "(L, width)"));
        if (!args[0].isList() || holdsPoints(args[0]) || holdsObjects(args[0]))
            failType("'" + name + "' needs a list of numbers");
        std::vector<Val> parts = args;
        while (parts.size() < (isBox ? 3u : 2u)) parts.push_back(constant(1));
        for (std::size_t i = 1; i < parts.size(); ++i) number(parts[i]);
        return makeObject({isBox               ? Object::BoxPlot
                           : name == "dotplot" ? Object::DotPlot
                                               : Object::Histogram,
                           parts});
    }
    if (name == "rgb" || name == "hsv" || name == "oklab" || name == "oklch") {
        checkCount(name, args.size(), 3);
        return broadcast(args, [&](const std::vector<Val>& v) -> Val {
            for (const Val& part : v) number(part);
            return makeObject({Object::Color, v, {name}});
        });
    }
    return std::nullopt;
}

// ---------------------------------------------------------------- actions

Compiler::Val Compiler::lowerAssign(const Node& n, const Env& env) {
    if (complex_ && n.name == "i") fail("An action can't change i in complex mode");
    if (space_ && n.name == "z") fail("An action can't change z in 3D mode");
    const auto def = defs_.find(n.name);
    if (def == defs_.end()) throw Failure{"'" + n.name + "' isn't defined", n.name};
    if (!def->second.params.empty())
        fail("'" + n.name + "' is a function, so an action can't change it");
    if (def->second.isColumn)
        fail("An action can't change '" + n.name + "', as it isn't on a line of its own");
    const Val value = lower(*n.kids[0], env);
    if (holdsObjects(value))
        failType("An action can only give a variable numbers, points or lists");
    return makeObject({Object::Action, {value}, {n.name}});
}

Compiler::Val Compiler::joinActions(const std::vector<Val>& actions) {
    Object all{Object::Action, {}};
    for (const Val& v : actions) {
        const Object& one = object(v);
        all.parts.insert(all.parts.end(), one.parts.begin(), one.parts.end());
        for (const std::string& name : one.names) {
            if (std::find(all.names.begin(), all.names.end(), name) != all.names.end())
                fail("This changes '" + name + "' twice");
            all.names.push_back(name);
        }
    }
    return makeObject(std::move(all));
}

// ---------------------------------------------------------------- functions

std::optional<Compiler::Val> Compiler::specialFunction(const Node& n, std::vector<Val>& args) {
    const std::string& name = n.name;
    if (name == "random") return randomValues(n, args);
    if (name == "shuffle") return shuffled(n, args);
    if (auto v = makeDistribution(name, args)) return v;
    if (auto v = makeTest(name, args)) return v;
    if (auto v = makePicture(name, args)) return v;
    auto wants = [&](std::size_t count) { checkCount(name, args.size(), count); };

    if (name == "pdf" || name == "cdf" || name == "inversecdf") {
        const bool between = name == "cdf" && args.size() == 3;
        if (!holdsObjects(args[0]) || !object(item(args[0], 0)).isDistribution())
            failType("'" + name + "' needs a distribution, like normaldist(0, 1)." + name + "(1)");
        if (args.size() != 2 && !between)
            fail("Write it like normaldist(0, 1)." + name +
                 (name == "cdf" ? "(1) or .cdf(-1, 1)" : "(1)"));
        return broadcast(args, [&](const std::vector<Val>& v) -> Val {
            const Object& d = object(v[0]);
            const int a = number(v[1]);
            if (name == "pdf") return density(d, a);
            if (name == "inversecdf") return inverseCdf(d, a);
            if (!between) return cumulative(d, a);
            return minus(cumulative(d, number(v[2])), cumulative(d, a, true));
        });
    }
    if (name == "real" || name == "imag" || name == "conj" || name == "arg") {
        if (!complex_) throw Failure{"'" + name + "' needs complex mode, which is in the settings", {}, false, true};
        wants(1);
        return broadcast(args, [&](const std::vector<Val>& v) { return complexPart(name, v[0]); });
    }
    if (name == "cross") return broadcast(args, [&](const std::vector<Val>& v) { return cross(v[0], v[1]); });
    if (name == "null") {
        wants(2);
        return broadcast(args, [&](const std::vector<Val>& v) -> Val {
            if (!v[0].isObject() || !object(v[0]).isTest() ||
                object(v[0]).kind == Object::ChiSquaredTest)
                failType("'null' needs a test of means or proportions, like ttest(L).null(5)");
            Object test = object(v[0]);
            test.parts[2] = number(v[1]);
            return makeObject(std::move(test));
        });
    }
    if (name == "conf") {
        if (args.size() == 1) args.push_back(constant(0.95));
        wants(2);
        return broadcast(args, [&](const std::vector<Val>& v) -> Val {
            if (!v[0].isObject()) failType("'conf' needs a test, like ttest(L).conf(0.95)");
            return confidence(object(v[0]), number(v[1]));
        });
    }
    for (const char* part :
         {"p", "pleft", "pright", "score", "dof", "stderr", "estimate", "lower", "upper"}) {
        if (name != part) continue;
        wants(1);
        return broadcast(args, [&](const std::vector<Val>& v) -> Val {
            if (!v[0].isObject()) failType("'" + name + "' needs a test, like ttest(L)." + name);
            return statisticOf(object(v[0]), name);
        });
    }
    if (name == "stats") {
        wants(1);
        if (!args[0].isList() || holdsPoints(args[0]) || holdsObjects(args[0]))
            failType("'stats' needs a list of numbers");
        const auto values = sortedConstants(args[0], name);
        std::vector<Val> parts;
        for (int i = 0; i <= 4; ++i) parts.push_back(constant(quartile(values, i)));
        return makeObject({Object::Summary, std::move(parts)});
    }
    if (name == "quartile") {
        wants(2);
        const bool isSummary = args[0].isObject() && object(args[0]).kind == Object::Summary;
        if (!isSummary && !args[0].isList()) failType("'quartile' needs a list");
        const auto values = isSummary ? std::vector<double>() : sortedConstants(args[0], name);
        return broadcast({args[1]}, [&](const std::vector<Val>& v) -> Val {
            const int typed = number(v[0]);
            if (!isConstant(typed)) fail("'quartile' can't depend on x or y");
            const double q = constantValue(typed);
            if (!(q >= 0 && q <= 4 && q == std::floor(q))) return undefined();
            return isSummary ? object(args[0]).parts[std::size_t(q)]
                             : Val(constant(quartile(values, int(q))));
        });
    }
    if (name == "spearman") {
        wants(2);
        for (const Val& v : args)
            if (!v.isList() || holdsPoints(v) || holdsObjects(v))
                failType("'spearman' needs two lists of numbers");
        if (length(args[0]) != length(args[1])) fail("'spearman' needs lists of the same length");
        std::vector<Val> ranked;
        for (const Val& v : args) {
            const auto values = constants(v, name);
            std::vector<std::size_t> order(values.size());
            std::iota(order.begin(), order.end(), 0);
            if (std::any_of(values.begin(), values.end(), [](double d) { return std::isnan(d); }))
                return undefined();
            std::sort(order.begin(), order.end(),
                      [&](std::size_t a, std::size_t b) { return values[a] < values[b]; });
            std::vector<Val> ranks(values.size(), Val(-1));
            for (std::size_t from = 0, to; from < order.size(); from = to) {
                for (to = from; to < order.size() && values[order[to]] == values[order[from]];)
                    ++to;
                // Equal ones share the average of their places.
                for (std::size_t i = from; i < to; ++i)
                    ranks[order[i]] = constant(double(from + to + 1) / 2);
            }
            ranked.push_back(makeList(ranks));
        }
        return listFunction("corr", ranked);
    }

    // The usual statistics, of a distribution rather than a list
    if (args.empty() || !holdsObjects(args[0])) return std::nullopt;
    const Object& first = object(item(args[0], 0));
    if (first.kind == Object::Summary) {
        wants(1);
        return statisticOf(first, name);
    }
    if (!first.isDistribution()) return std::nullopt;
    const bool isQuantile = name == "quantile";
    for (const char* known : {"mean", "median", "stdev", "stdevp", "var", "varp", "quantile"}) {
        if (name != known) continue;
        wants(isQuantile ? 2 : 1);
        return broadcast(args, [&](const std::vector<Val>& v) -> Val {
            const Object& d = object(v[0]);
            if (isQuantile) return inverseCdf(d, number(v[1]));
            if (name == "median") return inverseCdf(d, constant(0.5));
            if (name == "mean") return moment(d, false);
            const int variance = moment(d, true);
            return name.starts_with("var") ? variance : add(Op::Sqrt, variance);
        });
    }
    return std::nullopt;
}

} // namespace desmic
