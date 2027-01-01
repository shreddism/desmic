// Expands definitions into a graph in which equal subexpressions are shared, then
// emits it as register code.
#pragma once
#include <compare>
#include <cstdint>
#include <deque>
#include <functional>
#include <array>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "parser.h"
#include "program.h"

namespace desmic {

struct Definition {
    std::vector<std::string> params;
    std::vector<NodePtr> body;
    std::string error; // set if the body didn't parse, or the name is repeated
    std::string warning{}; // about a part that was left out
    bool isColumn = false; // of a table, or otherwise not on a line that an action could change
    // The numbers that a variable stands for, once one of the lines has calculated them. They're the
    // same for all others, as long as nothing that this needs changes.
    struct Known {
        std::vector<std::array<double, 3>> items;
        int coordinates = 1;
        bool isList = false;
    };
    mutable std::optional<Known> known{};
    mutable bool isNumbers = true; // as far as anybody knows
    void forget() const { known.reset(), isNumbers = true; }
};
using Definitions = std::map<std::string, Definition>;

class Compiler {
public:
    // Without `simplify`, integrals and powers are calculated the way they're written.
    // Random numbers depend on `seed`, and on `place`: what the expression is called or where it is.
    // With `complex`, i is the imaginary unit, sqrt(-1) is i, and angles are in radians.
    // With `space`, there's a third coordinate z.
    explicit Compiler(const Definitions& defs, bool degrees = false, bool simplify = true,
                      std::uint64_t seed = 0, std::uint64_t place = 0, bool complex = false,
                      bool space = false)
        : defs_(defs), degrees_(degrees && !complex), simplifies_(simplify), complex_(complex),
          space_(space), seed_(seed), place_(place) {}

    // What an expression stands for: a number, a point, something else (see Object), or a list of
    // one of these. Holds the graph's nodes for them.
    struct Val {
        int x, y = -1; // of complex numbers, the real and imaginary part
        int list = -1;
        int object = -1;
        // Maybe: complex where a function like sqrt(x) leaves the real numbers, but meant to be real
        enum Field : signed char { Real, Maybe, Complex } field = Real;
        int z = -1; // of points with three coordinates
        Val(int number) : x(number) {}
        Val(int px, int py, int pz = -1) : x(px), y(py), z(pz) {}
        bool isList() const { return list >= 0; }
        bool isPoint() const { return y >= 0 && field == Real; } // not for lists
        bool isSpatial() const { return z >= 0; }
        bool isComplex() const { return field != Real; }
        bool isObject() const { return object >= 0; }
        auto operator<=>(const Val&) const = default;
    };
    // What has a value but can't be calculated with (objects.cpp)
    struct Object {
        enum Kind {
            Normal, T, ChiSquared, Uniform, Binomial, Poisson, Geometric, // with their parameters
            ZTest,          // estimate, its standard error, null hypothesis
            TTest,          // the same, and the degrees of freedom
            ProportionTest, // the same as a ZTest, and then successes and trials of each sample
            ChiSquaredTest, // statistic, degrees of freedom
            Interval,       // lower and upper end
            Summary,        // minimum, quartiles and maximum
            // Shapes (geometry.cpp). Their parts are points, unless it says something else.
            Polygon,
            Segment, Line, Ray, Arrow, // two of what they go through
            Circle, Sphere, // center, radius
            Arc,            // from one point through another to a third
            Angle, DirectedAngle, // one side, the corner, the other side, and how far it is from the first
                            // to the other in radians. Counterclockwise is positive.
            Histogram, DotPlot, // list, width of the bins
            BoxPlot,        // list, height of its middle, breadth
            Color,          // three numbers, and the function that makes a color of them
            Action,         // the new values of variables, and what those are called
        } kind;
        std::vector<Val> parts;
        std::vector<std::string> names{};
        auto operator<=>(const Object&) const = default;

        bool isDistribution() const { return kind <= Geometric; }
        bool isDiscrete() const { return kind >= Binomial && kind <= Geometric; }
        bool isTest() const { return kind >= ZTest && kind <= ChiSquaredTest; }
        bool isShape() const { return kind >= Polygon && kind <= DirectedAngle; }
        bool isStraight() const { return kind >= Segment && kind <= Arrow; }
        bool isAngle() const { return kind == Angle || kind == DirectedAngle; }
    };
    using Env = std::map<std::string, Val>;

    // For writing something out again instead of evaluating it: what stays the way it was
    // written, rather than turning into its value. Each includes those before it.
    enum class Keep {
        Nothing,
        Locals,    // what only has a meaning where the expression is, like a function's parameters
        Constants, // pi, e
        Variables, // sliders, points
        Loops,     // sums, even short ones
        Lists,     // variables with a list
    };
    // Has to come before everything else. Returns what the locals stand for.
    Env keep(Keep keep, const std::set<std::string>& locals);
    // Text for a value found that way, close to how one would write it by hand.
    std::string write(Val v) const;

    Val lower(const Node& n, const Env& env);
    // The value of a definition, given its arguments.
    Val expand(const std::string& name, const Definition& def, const std::vector<Val>& args);
    Val expandHere(const std::string& name, const Definition& def, const std::vector<Val>& args);
    // Fails if it isn't one. A complex number is undefined where it isn't real, and fails if it never is.
    int number(Val v);

    // Complex numbers (complex.cpp)
    bool isComplex() const { return complex_; } // the mode
    bool holdsComplex(Val v) const;
    bool isExplicit(Val v) const; // has complex numbers that aren't just what some function gives
    Val asPoint(Val v);           // for a number that isn't in a list

    // Lists. An item of something else is that thing itself.
    Val makeList(const std::vector<Val>& items);
    std::size_t length(Val v) const { return v.isList() ? lists_[v.list].size() : 1; }
    Val item(Val v, std::size_t i) const { return v.isList() ? lists_[v.list][i] : v; }
    std::vector<Val> items(Val v) const { return v.isList() ? lists_[v.list] : std::vector{v}; }
    bool holdsPoints(Val v) const;
    // Applies f to each item of the lists among the arguments, up to the shortest.
    template <class F> Val broadcast(const std::vector<Val>& args, F f) {
        std::optional<std::size_t> n;
        for (const Val& v : args)
            if (v.isList()) n = std::min(n.value_or(length(v)), length(v));
        if (!n) return f(args);
        std::vector<Val> items;
        for (std::size_t i = 0; i < *n; ++i) {
            std::vector<Val> single;
            for (const Val& v : args) single.push_back(item(v, i));
            items.push_back(f(single));
        }
        return makeList(items);
    }

    // Objects. These functions take one of the right kind.
    const Object& object(Val v) const { return objects_[std::size_t(v.object)]; }
    bool holdsObjects(Val v) const {
        return v.isList() ? length(v) > 0 && lists_[v.list][0].isObject() : v.isObject();
    }
    bool isAction(Val v) const { return v.isObject() && object(v).kind == Object::Action; }
    bool holdsAngles(Val v) const { return holdsObjects(v) && object(item(v, 0)).isAngle(); }
    // Angles can be calculated with. This makes them the numbers that they stand for.
    Val withoutAngles(Val v);
    // An arc is center + u cos(s) + v sin(s) for s from 0 to `sweep`.
    struct ArcPath {
        Val center, u, v;
        int sweep;
    };
    ArcPath pathOf(const Object& arc);
    // Or what can be measured about one. Nothing if that isn't the name of a function for it.
    std::optional<Val> makeShape(const std::string& name, const std::vector<Val>& args);
    Val joinActions(const std::vector<Val>& actions); // into one that does all of them
    int density(const Object& distribution, int at);  // or the probability of a whole number
    int inverseCdf(const Object& distribution, int probability);
    // One of the numbers that a test, an interval or a summary consists of
    int statisticOf(const Object& object, const std::string& name);
    Val confidence(const Object& test, int level);
    // 0 for the minimum up to 4 for the maximum. The list has to be constant and sorted.
    static double quartile(const std::vector<double>& sorted, int which);
    std::vector<double> sortedConstants(Val list, const std::string& what);

    int x() { return add(Op::X); }
    int y() { return add(Op::Y); }
    int z() { return z_ < 0 ? z_ = parameter() : z_; } // only with `space`
    int constant(double v) { return add(Op::Const, -1, -1, v); }
    int undefined();
    int parameter() { return add(Op::Param, -1, -1, nextParameter_++); } // a new one
    int binary(Op op, int a, int b) { return op == Op::Pow ? power(a, b) : add(op, a, b); }
    int unary(Op op, int a) { return add(op, a); }
    int angle(int a); // in radians, whatever unit is in use

    // Conditions are 1 or 0.
    bool findNumbers(const std::string& name, const Definition& def);
    Val rememberedValue(const Definition::Known& known);
    int always() { return constant(1); }
    std::uint64_t randomNumbers() const { return drawn_; } // how many there were so far
    int compare(const std::string& relation, int a, int b);
    int both(int a, int b);
    int either(int a, int b);
    int select(int condition, int a, int b);
    // The inequalities that all have to hold for a condition, each with what else has to.
    struct Bound {
        int a, b, rest;
    };
    std::vector<Bound> boundsOf(int condition);
    Val select(int condition, Val a, Val b);

    int derivative(int of, int parameter);
    int substitute(int in, int parameter, int value);

    // Makes x and y themselves unavailable, except through an environment. Fails if they've been
    // used already.
    void forbidCoordinates(std::string message);
    bool usedCoordinates() const { return usedCoordinates_; }
    // What a function needs its arguments for, until it fails
    struct Watch {
        const Env* env = nullptr;       // the arguments of the first one that's expanded
        std::vector<std::string> names; // that were looked up, in that order, also local ones
        std::size_t failed = 0;         // the first of those that matter for the part that failed
    };
    void watch(Watch* w) { watch_ = w; }

    bool isConstant(int v) const { return nodes_[v].op == Op::Const; }
    bool isConstant(Val v) const;
    double constantValue(int v) const { return nodes_[v].imm; }

    bool uses(int root, int input) const; // as it's written, even if the input makes no difference

    Program emit(int root) { return emit(simplify(root), {}); }
    // The same with z as the third input.
    Program emitSpace(int root) { return emit(simplify(root), {z()}); }
    // A program that is positive where the condition holds and negative elsewhere.
    Program emitCondition(int condition) {
        return emit(add(Op::Sub, condition, constant(0.5)));
    }

    // Empty if there are none, or if the function may jump in a way that isn't described there.
    Waves waves(int root);

    // Values of several nodes that depend only on the given parameters.
    class Evaluator {
    public:
        Evaluator(Compiler& c, std::vector<int> roots, std::vector<int> parameters);
        void run(const std::vector<double>& parameters, std::vector<double>& out);
        // Equal for equal calculations.
        std::vector<double> key() const;

    private:
        const Compiler& c_;
        std::vector<int> roots_, parameters_, order_;
        std::vector<double> values_;
        std::map<int, Program> loops_;
    };

private:
    struct Value {
        Op op;
        int a, b, c; // loops: c is an index into loops_
        double imm;
        bool operator==(const Value& v) const;
    };
    // Where a node is. With a part of its hash, others that are in the way can be skipped without a look at them.
    struct Shared {
        int node = -1; // or nothing
        std::uint32_t hash = 0;
    };
    static std::size_t hash(const Value& v);
    Shared& placeOf(const Value& v, std::size_t hash); // in shared_
    struct Loop {
        int body, parameter;
        std::vector<int> free; // inputs that the body uses, apart from its own parameter
        auto operator<=>(const Loop&) const = default;
    };

    class IntegralSolver; // in integrals.cpp
    class Writer;         // in writer.cpp
    class ComplexMath;    // in complex.cpp
    class Geometer;       // in geometry.cpp

    int add(Op op, int a = -1, int b = -1, double imm = 0, int c = -1);
    // These leave out zeros and ones, which keeps results small, and defined wherever they
    // should be.
    bool isValue(int v, double value) const { return isConstant(v) && constantValue(v) == value; }
    int plus(int a, int b);
    int minus(int a, int b);
    int times(int a, int b);
    int over(int a, int b);
    int power(int a, int b);
    int loop(Op op, int from, int to, int body, int parameter);
    // Replaces loops by formulas where possible. This comes last, because derivatives need
    // the original integrals, and don't know the operations that stand for solved ones.
    int simplify(int root);
    // A formula for a loop, if there's one that's faster to evaluate.
    std::optional<int> solve(Op op, int from, int to, int body, int parameter);
    int rebuild(int root, int parameter, int value, bool solving);
    // Applies f to each coordinate.
    template <class F> static Val eachCoordinate(Val p, F f) {
        const int px = f(p.x), py = f(p.y); // one at a time, so that nodes are always in the same order
        return {px, py, p.isSpatial() ? f(p.z) : -1};
    }
    int dot(Val a, Val b);
    Val cross(Val a, Val b);
    // For names like r and theta that aren't defined, their value for x, y and z.
    std::optional<int> spaceCoordinate(const std::string& name);
    Val pointOperation(Op op, Val a);
    Val pointOperation(Op op, Val a, Val b);
    Val operation(Op op, Val a, std::optional<Val> b);
    Val fold(Op op, Val list);

    // `Maybe` turns into a plain number if there's no imaginary part.
    Val complexVal(int re, int im, Val::Field field);
    bool standsForComplex(Val v) const; // with `keep`, also by a name
    // The value where it's real, and undefined elsewhere, if that's known without comparing. It keeps
    // graphs like y = sqrt(x) as simple as without complex numbers.
    std::optional<int> knownReal(Val v) const;
    void remember(Val v, std::optional<int> real);
    int realOf(Val v);
    bool leavesReals(Op op, Val a, std::optional<Val> b) const;
    Val beyondReals(Op op, int a, std::optional<int> b);
    Val complexOperation(Op op, Val a, std::optional<Val> b);
    Val complexPart(const std::string& name, Val v); // real, imag, conj, arg
    int complexEqual(Val a, Val b);
    Val complexLoop(Op op, int from, int to, Val body, int parameter);
    Val complexDerivatives(Val of, int p, int q, int count);
    Val substitute(Val in, int p, int q, Val value);

    // Stands for something by its name, with `keep`.
    int symbol(const std::string& name, bool maybeList = false);
    bool isSymbol(int v, const std::string& name) const;
    int pi() { return keep_ != Keep::Nothing ? symbol("pi") : constant(std::numbers::pi); }
    int degree() { return add(Op::Div, pi(), constant(180)); }

    std::vector<Val> lowerAll(const std::vector<NodePtr>& nodes, const Env& env);
    Val lowerName(const std::string& name, const Env& env);
    Val lowerCall(const Node& n, const Env& env);
    Val lowerPiecewise(const Node& n, const Env& env);
    Val lowerComparison(const Node& n, const Env& env);
    Val lowerList(const Node& n, const Env& env);
    Val lowerComprehension(const Node& n, const Env& env);
    Val lowerIndex(const Node& n, const Env& env);
    Val lowerListFunction(const Node& n, const Env& env);
    Val listFunction(const std::string& name, std::vector<Val> args);
    Val lowerAssign(const Node& n, const Env& env);
    // Functions that make objects or take them, and random ones. Nothing if it's none of them.
    std::optional<Val> specialFunction(const Node& n, std::vector<Val>& args);
    std::optional<Val> makeDistribution(const std::string& name, const std::vector<Val>& args);
    std::optional<Val> makeTest(const std::string& name, const std::vector<Val>& args);
    std::optional<Val> makePicture(const std::string& name, const std::vector<Val>& args);
    Val randomValues(const Node& n, const std::vector<Val>& args);
    Val shuffled(const Node& n, const std::vector<Val>& args);
    Val makeObject(Object object);
    Val nothingLike(Val v); // what's undefined, for the same kind of value
    int cumulative(const Object& distribution, int at, bool below = false); // `below`: without `at`
    int moment(const Object& distribution, bool variance);
    int statistic(int which, int a, int b = -1, int c = -1);
    int normalDensity(int z);
    int gammaDensity(int shape, int x);
    int tDensity(int t, int dof);
    int statisticDerivative(int node, int da, int db, int dc);
    struct Term; // a node that can be calculated with

    // Where random numbers are, for as long as this exists
    struct PlaceScope {
        PlaceScope(Compiler& c, std::uint64_t outer, std::uint64_t within);
        PlaceScope(Compiler& c, std::uint64_t outer, const std::string& name);
        ~PlaceScope() { c_.place_ = before_; }
        PlaceScope(const PlaceScope&) = delete;
        Compiler& c_;
        std::uint64_t before_;
    };
    Val lowerLoop(const Node& n, const Env& env);
    Val lowerDerivative(const Node& n, const Env& env);
    // `count` times by a parameter, whose place something else can take afterwards.
    Val derivatives(Val of, int parameter, int count);
    Val substitute(Val in, int parameter, Val value);
    std::vector<double> constants(Val list, const std::string& what);
    std::vector<int> range(int from, std::optional<int> second, int to);

    Program emit(int root, const std::vector<int>& parameters) const;
    // What a value depends on. For loops, that's either their body or just what it uses.
    template <class F> void eachKid(const Value& v, bool intoLoops, F f) const;
    // The nodes for a value, each after those that it needs, without those older than `first`.
    // Takes no longer if there's a lot else in the graph, as in a list with hundreds of curves.
    std::vector<int> nodesFor(int root, bool intoLoops, int first = 0) const;

    const Definitions& defs_;
    bool degrees_, simplifies_, complex_, space_;
    std::uint64_t seed_, place_;
    std::uint64_t drawn_ = 0; // how often there was something random so far
    std::vector<Value> nodes_;
    std::vector<Shared> shared_; // by hash
    mutable std::vector<int> seen_; // by nodesFor: the last time that it came across each node
    mutable int time_ = 0;
    std::vector<std::vector<Val>> lists_;
    std::map<std::vector<Val>, int> sharedLists_;
    std::deque<Object> objects_; // references to them stay valid
    std::map<Object, int> sharedObjects_;
    std::vector<Loop> loops_;
    std::map<Loop, int> sharedLoops_;
    std::map<std::pair<const Definition*, std::vector<Val>>, Val> expanded_;
    struct Derived {
        int parameter;
        Val value;
    };
    std::map<std::pair<const Definition*, int>, Derived> derived_; // f', f'' and so on
    struct ComplexDerived {
        int p, q; // the real and imaginary part of the argument
        Val value;
    };
    std::map<std::pair<const Definition*, int>, ComplexDerived> complexDerived_;
    std::map<std::pair<int, int>, int> realParts_; // see knownReal
    std::set<const Definition*> active_;
    std::string forbidden_;
    bool usedCoordinates_ = false; // while that was allowed
    Watch* watch_ = nullptr;
    int depth_ = 0;
    int nextParameter_ = 0;
    int z_ = -1;

    Keep keep_ = Keep::Nothing;
    std::set<std::string> locals_;
    std::map<std::string, int> symbols_;
    std::map<int, std::string> loopNames_; // by parameter
    std::set<int> maybeLists_;             // symbols
    std::set<int> complexSymbols_;         // names that stand for complex numbers
    int keptLists_ = 0;
};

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

template <class F> void Compiler::eachKid(const Value& v, bool intoLoops, F f) const {
    if (isInput(v.op)) return;
    f(v.a);
    if (v.b >= 0) f(v.b);
    if (!isLoop(v.op)) {
        if (v.c >= 0) f(v.c);
    } else if (intoLoops) {
        f(loops_[v.c].body);
    } else {
        for (int input : loops_[v.c].free) f(input);
    }
}

std::uint64_t mixed(std::uint64_t a, std::uint64_t b); // a number that looks random
std::uint64_t hashOf(const std::string& text);         // the same everywhere, unlike std::hash

} // namespace desmic
