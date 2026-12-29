// Expands definitions into a graph in which equal subexpressions are shared, then
// emits it as register code.
#pragma once
#include <compare>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "parser.h"
#include "program.h"

namespace desmic {

struct Definition {
    std::vector<std::string> params;
    std::vector<NodePtr> body;
    std::string error; // set if the body didn't parse, or the name is repeated
    std::string warning{}; // about a part that was left out
};
using Definitions = std::map<std::string, Definition>;

class Compiler {
public:
    // Without `simplify`, integrals and powers are calculated the way they're written.
    explicit Compiler(const Definitions& defs, bool degrees = false, bool simplify = true)
        : defs_(defs), degrees_(degrees), simplifies_(simplify) {}

    // What an expression stands for: a number, a point, or a list of either. Holds
    // the graph's nodes for them.
    struct Val {
        int x, y = -1;
        int list = -1;
        Val(int number) : x(number) {}
        Val(int px, int py) : x(px), y(py) {}
        bool isList() const { return list >= 0; }
        bool isPoint() const { return y >= 0; } // not for lists
        auto operator<=>(const Val&) const = default;
    };
    using Env = std::map<std::string, Val>;

    Val lower(const Node& n, const Env& env);
    // The value of a definition, given its arguments.
    Val expand(const std::string& name, const Definition& def, const std::vector<Val>& args);
    static int number(Val v); // fails if it isn't one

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

    int x() { return add(Op::X); }
    int y() { return add(Op::Y); }
    int constant(double v) { return add(Op::Const, -1, -1, v); }
    int undefined();
    int parameter() { return add(Op::Param, -1, -1, nextParameter_++); } // a new one
    int binary(Op op, int a, int b) { return op == Op::Pow ? power(a, b) : add(op, a, b); }
    int unary(Op op, int a) { return add(op, a); }
    int angle(int a); // in radians, whatever unit is in use

    // Conditions are 1 or 0.
    int always() { return constant(1); }
    int compare(const std::string& relation, int a, int b);
    int both(int a, int b);
    int either(int a, int b);
    int select(int condition, int a, int b);
    Val select(int condition, Val a, Val b);

    int derivative(int of, int parameter);
    int substitute(int in, int parameter, int value);

    // Makes x and y themselves unavailable, except through an environment.
    void forbidCoordinates(std::string message) { forbidden_ = std::move(message); }

    bool isConstant(int v) const { return nodes_[v].op == Op::Const; }
    bool isConstant(Val v) const;
    double constantValue(int v) const { return nodes_[v].imm; }

    Program emit(int root) { return emit(simplify(root), {}); }
    // A program that is positive where the condition holds and negative elsewhere.
    Program emitCondition(int condition) {
        return emit(add(Op::Sub, condition, constant(0.5)));
    }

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
    struct ValueHash {
        std::size_t operator()(const Value& v) const;
    };
    struct Loop {
        int body, parameter;
        std::vector<int> free; // inputs that the body uses, apart from its own parameter
        auto operator<=>(const Loop&) const = default;
    };

    class IntegralSolver; // in integrals.cpp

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
    Val pointOperation(Op op, Val a);
    Val pointOperation(Op op, Val a, Val b);
    Val operation(Op op, Val a, std::optional<Val> b);
    Val fold(Op op, Val list);

    std::vector<Val> lowerAll(const std::vector<NodePtr>& nodes, const Env& env);
    Val lowerName(const std::string& name, const Env& env);
    Val lowerCall(const Node& n, const Env& env);
    Val lowerPiecewise(const Node& n, const Env& env);
    Val lowerComparison(const Node& n, const Env& env);
    Val lowerList(const Node& n, const Env& env);
    Val lowerComprehension(const Node& n, const Env& env);
    Val lowerIndex(const Node& n, const Env& env);
    Val lowerListFunction(const Node& n, const Env& env);
    Val lowerLoop(const Node& n, const Env& env);
    Val lowerDerivative(const Node& n, const Env& env);
    // `count` times by a parameter, and then with `at` in its place.
    Val derivativeAt(Val of, int parameter, int count, Val at);
    std::vector<double> constants(Val list, const std::string& what) const;
    std::vector<int> range(int from, std::optional<int> second, int to);

    Program emit(int root, const std::vector<int>& parameters) const;
    // What a value depends on. For loops, that's either their body or just what it uses.
    template <class F> void eachKid(const Value& v, bool intoLoops, F f) const;
    // Element i is about node first + i; older ones are left out.
    std::vector<char> reachable(int root, bool intoLoops, int first = 0) const;

    const Definitions& defs_;
    bool degrees_, simplifies_;
    std::vector<Value> nodes_;
    std::unordered_map<Value, int, ValueHash> shared_;
    std::vector<std::vector<Val>> lists_;
    std::map<std::vector<Val>, int> sharedLists_;
    std::vector<Loop> loops_;
    std::map<Loop, int> sharedLoops_;
    std::map<std::pair<std::string, std::vector<Val>>, Val> expanded_;
    std::set<std::string> active_;
    std::string forbidden_;
    int depth_ = 0;
    int nextParameter_ = 0;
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

} // namespace desmic
