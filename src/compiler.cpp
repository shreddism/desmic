#include "compiler.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <memory>
#include <numbers>
#include <numeric>
#include <utility>

#include "ranges.h"

namespace desmic {
namespace {

constexpr std::size_t kMaxNodes = 400000, kMaxItems = 10000;

} // namespace

// ---------------------------------------------------------------- values

int Compiler::number(Val v) {
    if (v.isList()) failType("This needs a number, not a list");
    if (v.isPoint()) failType("This needs a number, not a point");
    return v.x;
}

void Compiler::forbidCoordinates(std::string message) {
    if (usedCoordinates_) fail(message);
    forbidden_ = std::move(message);
}

bool Compiler::isConstant(Val v) const {
    if (v.isList()) {
        const auto& list = lists_[v.list];
        return std::all_of(list.begin(), list.end(), [&](Val i) { return isConstant(i); });
    }
    return isConstant(v.x) && (!v.isPoint() || isConstant(v.y));
}

Compiler::Val Compiler::makeList(const std::vector<Val>& items) {
    if (items.size() > kMaxItems) fail("Lists can have at most 10000 items");
    for (const Val& v : items) {
        if (v.isList()) failType("Lists can't contain lists");
        if (v.isPoint() != items[0].isPoint()) failType("Can't mix points and numbers in a list");
        if (maybeLists_.empty()) continue;
        for (int part : {v.x, v.y})
            if (part >= 0)
                for (int i : nodesFor(part, true))
                    if (maybeLists_.contains(i)) fail("This depends on what's in a list");
    }
    const auto [it, isNew] = sharedLists_.try_emplace(items, int(lists_.size()));
    if (isNew) lists_.push_back(items);
    Val v(-1);
    v.list = it->second;
    return v;
}

bool Compiler::holdsPoints(Val v) const {
    return v.isList() ? length(v) > 0 && lists_[v.list][0].isPoint() : v.isPoint();
}

int Compiler::undefined() { return constant(kNaN); }

int Compiler::angle(int a) { return degrees_ ? add(Op::Mul, a, degree()) : a; }

int Compiler::compare(const std::string& relation, int a, int b) {
    if (relation == "=") return add(Op::Equal, a, b);
    if (relation[0] == '>') std::swap(a, b);
    return add(relation.size() == 2 ? Op::LessEqual : Op::Less, a, b);
}
int Compiler::both(int a, int b) {
    if (isConstant(a)) return constantValue(a) != 0 ? b : a;
    if (isConstant(b)) return constantValue(b) != 0 ? a : b;
    return add(Op::Min, a, b);
}
int Compiler::either(int a, int b) {
    if (isConstant(a)) return constantValue(a) != 0 ? a : b;
    if (isConstant(b)) return constantValue(b) != 0 ? b : a;
    return add(Op::Max, a, b);
}
int Compiler::select(int condition, int a, int b) {
    if (isConstant(condition)) return constantValue(condition) != 0 ? a : b;
    return a == b ? a : add(Op::Select, condition, a, 0, b);
}
Compiler::Val Compiler::select(int condition, Val a, Val b) {
    if (a.isPoint() != b.isPoint()) failType("Can't mix points and numbers in one {...}");
    if (!a.isPoint()) return select(condition, a.x, b.x);
    return {select(condition, a.x, b.x), select(condition, a.y, b.y)};
}

// ---------------------------------------------------------------- names

Compiler::Env Compiler::keep(Keep keep, const std::set<std::string>& locals) {
    keep_ = keep;
    locals_ = locals;
    Env env;
    for (const std::string& name : locals) env.insert_or_assign(name, symbol(name, true));
    return env;
}

int Compiler::symbol(const std::string& name, bool maybeList) {
    const auto [it, isNew] = symbols_.try_emplace(name, -1);
    if (isNew) it->second = parameter();
    if (maybeList) maybeLists_.insert(it->second);
    return it->second;
}

bool Compiler::isSymbol(int v, const std::string& name) const {
    const auto it = symbols_.find(name);
    return it != symbols_.end() && it->second == v;
}

// ---------------------------------------------------------------- the graph

bool Compiler::Value::operator==(const Value& v) const {
    // Bits, so that undefined values are equal too.
    return op == v.op && a == v.a && b == v.b && c == v.c &&
           std::bit_cast<std::uint64_t>(imm) == std::bit_cast<std::uint64_t>(v.imm);
}

std::size_t Compiler::hash(const Value& v) {
    std::size_t h = std::size_t(v.op);
    for (std::uint64_t part : {std::uint64_t(std::uint32_t(v.a)), std::uint64_t(std::uint32_t(v.b)),
                               std::uint64_t(std::uint32_t(v.c)), std::bit_cast<std::uint64_t>(v.imm)})
        h = (h ^ part) * 0x9E3779B97F4A7C15u, h ^= h >> 29;
    return h;
}

int& Compiler::placeOf(const Value& v) {
    const std::size_t mask = shared_.size() - 1;
    std::size_t i = hash(v) & mask;
    while (shared_[i] >= 0 && !(nodes_[shared_[i]] == v)) i = (i + 1) & mask;
    return shared_[i];
}

int Compiler::add(Op op, int a, int b, double imm, int c) {
    if (!isInput(op) && !isLoop(op) && isConstant(a) && (b < 0 || isConstant(b)) && c < 0) {
        const double v = applyOp(op, constantValue(a), b < 0 ? 0 : constantValue(b), 0, imm);
        // To write it out again, 1/3 and sqrt(2) are better than their decimals.
        const bool plain = v == std::floor(v) && !(std::fabs(v) > 1e15 && std::isfinite(v));
        if (keep_ == Keep::Nothing || plain || std::isnan(v)) return constant(v);
    }
    const Value v{op, a, b, c, imm};
    if (2 * nodes_.size() >= shared_.size()) {
        shared_.assign(std::max<std::size_t>(256, 4 * nodes_.size()), -1); // a power of two
        for (std::size_t i = 0; i < nodes_.size(); ++i) placeOf(nodes_[i]) = int(i);
    }
    int& place = placeOf(v);
    if (place >= 0) return place;
    if (nodes_.size() >= kMaxNodes) fail("Too complex");
    nodes_.push_back(v);
    return place = int(nodes_.size()) - 1;
}

int Compiler::power(int a, int b) {
    if (keep_ != Keep::Nothing) {
        if (isSymbol(a, "e")) return add(Op::Exp, b);
        return isValue(b, 1) ? a : add(Op::Pow, a, b);
    }
    if (simplifies_ && isValue(a, std::numbers::e)) return add(Op::Exp, b);
    if (!isConstant(b) || (isConstant(a) && constantValue(a) >= 0)) return add(Op::Pow, a, b);
    const double e = constantValue(b);
    if (e == std::floor(e)) {
        if (e < (simplifies_ ? -4 : 1) || e == 0 || e > 16) return add(Op::Pow, a, b);
        int result = -1;
        for (int n = std::abs(int(e)), square = a;; square = add(Op::Mul, square, square)) {
            if (n & 1) result = result < 0 ? square : add(Op::Mul, result, square);
            if (!(n >>= 1)) return e < 0 ? add(Op::Div, constant(1), result) : result;
        }
    }
    if (simplifies_ && e == 0.5) return add(Op::Sqrt, a);
    // x^(1/3) is real for negative x: look for a fraction with an odd denominator.
    for (int q = 3; q < 100 && std::fabs(e) < 1e6; q += 2) {
        const double p = std::round(e * q);
        if (std::fabs(p / q - e) > 1e-15 * std::fabs(e)) continue;
        return add(std::fmod(p, 2) != 0 ? Op::PowOdd : Op::PowEven, a, -1, e);
    }
    return add(Op::Pow, a, b);
}

int Compiler::plus(int a, int b) { return isValue(a, 0) ? b : isValue(b, 0) ? a : add(Op::Add, a, b); }
int Compiler::minus(int a, int b) {
    return isValue(b, 0) ? a : isValue(a, 0) ? add(Op::Neg, b) : add(Op::Sub, a, b);
}
int Compiler::times(int a, int b) {
    if (isValue(a, 0) || isValue(b, 0)) return constant(0);
    return isValue(a, 1) ? b : isValue(b, 1) ? a : add(Op::Mul, a, b);
}
int Compiler::over(int a, int b) {
    return isValue(a, 0) ? constant(0) : isValue(b, 1) ? a : add(Op::Div, a, b);
}

std::vector<int> Compiler::nodesFor(int root, bool intoLoops, int first) const {
    seen_.resize(nodes_.size());
    seen_[root] = ++time_;
    std::vector<int> found{root};
    for (std::size_t i = 0; i < found.size(); ++i)
        eachKid(nodes_[found[i]], intoLoops, [&](int kid) {
            if (kid >= first && std::exchange(seen_[kid], time_) != time_) found.push_back(kid);
        });
    // Nodes always come after those that they need. If these are most of the graph, going through
    // all of it is faster than sorting.
    if (std::size_t(root - first) > 8 * found.size()) {
        std::sort(found.begin(), found.end());
    } else {
        found.clear();
        for (int i = first; i <= root; ++i)
            if (seen_[i] == time_) found.push_back(i);
    }
    return found;
}

bool Compiler::uses(int root, int input) {
    const auto used = nodesFor(simplify(root), false);
    return std::binary_search(used.begin(), used.end(), input);
}

int Compiler::loop(Op op, int from, int to, int body, int parameter) {
    Loop l{body, parameter, {}};
    for (int i : nodesFor(body, false))
        if (i != parameter && isInput(nodes_[i].op) && nodes_[i].op != Op::Const)
            l.free.push_back(i);
    if (keep_ < Keep::Loops && l.free.empty() && isConstant(from) && isConstant(to)) {
        body = simplify(body);
        if (simplifies_)
            if (const auto solved = solve(op, from, to, body, parameter)) return *solved;
        const double none[2] = {0, 0};
        return constant(runLoop(op, emit(body, {parameter}), none, constantValue(from),
                                constantValue(to)));
    }
    const auto [it, isNew] = sharedLoops_.try_emplace(l, int(loops_.size()));
    if (isNew) loops_.push_back(l);
    return add(op, from, to, 0, it->second);
}

int Compiler::rebuild(int root, int parameter, int value, bool solving) {
    // Nodes older than the parameter can't depend on it.
    const int first = std::max(parameter, 0);
    const auto results = std::make_unique_for_overwrite<int[]>(root - first + 1);
    auto now = [&](int node) { return node < first ? node : results[node - first]; };
    for (int i : nodesFor(root, true, first)) {
        const Value v = nodes_[i]; // a copy, as the vector grows
        int& result = results[i - first];
        result = i;
        if (i == parameter) {
            result = value;
        } else if (isLoop(v.op)) {
            const Loop l = loops_[v.c];
            const int a = now(v.a), b = now(v.b), body = now(l.body);
            const auto solved =
                solving ? solve(v.op, a, b, body, l.parameter) : std::optional<int>();
            if (solved) result = *solved;
            else if (a != v.a || b != v.b || body != l.body)
                result = loop(v.op, a, b, body, l.parameter);
        } else if (!isInput(v.op)) {
            const int a = now(v.a), b = now(v.b), c = now(v.c);
            if (a == v.a && b == v.b && c == v.c) continue;
            if (v.op == Op::Select) result = select(a, b, c);
            else result = add(v.op, a, b, v.imm, c);
        }
    }
    return now(root);
}

int Compiler::substitute(int in, int parameter, int value) {
    return parameter > in ? in : rebuild(in, parameter, value, false);
}

int Compiler::simplify(int root) {
    if (!simplifies_ || loops_.empty()) return root;
    const auto used = nodesFor(root, true);
    const bool any = std::any_of(used.begin(), used.end(), [&](int i) { return isLoop(nodes_[i].op); });
    return any ? rebuild(root, -1, -1, true) : root;
}

int Compiler::derivative(int of, int parameter) {
    const int zero = constant(0), one = constant(1);
    if (parameter > of) return zero;
    // Nodes older than the parameter can't depend on it.
    const auto used = nodesFor(of, true, parameter);
    if (used[0] != parameter) return zero;
    const auto results = std::make_unique_for_overwrite<int[]>(of - parameter + 1);
    auto derived = [&](int node) { return node < parameter ? zero : results[node - parameter]; };

    auto square = [&](int a) { return add(Op::Mul, a, a); };

    for (int i : used) {
        const Value v = nodes_[i];
        results[i - parameter] = i == parameter ? one : zero;
        if (isInput(v.op)) continue;
        const int a = v.a, b = v.b, da = derived(a), db = derived(b);
        int& d = results[i - parameter];
        if (isLoop(v.op)) {
            const Loop l = loops_[v.c];
            const int inner = derived(l.body);
            if (v.op == Op::Product) {
                // (f g h)' = f g h (f'/f + g'/g + h'/h)
                if (inner != zero)
                    d = times(i, loop(Op::Sum, a, b, over(inner, l.body), l.parameter));
                continue;
            }
            if (inner != zero) d = loop(v.op, a, b, inner, l.parameter);
            if (v.op == Op::Integral) {
                if (db != zero) d = plus(d, times(substitute(l.body, l.parameter, b), db));
                if (da != zero) d = minus(d, times(substitute(l.body, l.parameter, a), da));
            }
            continue;
        }
        if (da == zero && db == zero && derived(v.c) == zero) continue;
        // Where a branch is undefined, so is its derivative.
        auto branch = [&](int c) { return isConstant(c) && std::isnan(constantValue(c)) ? c : derived(c); };
        switch (v.op) {
        case Op::Add: d = plus(da, db); break;
        case Op::Sub: d = minus(da, db); break;
        case Op::Mul: d = plus(times(da, b), times(a, db)); break;
        case Op::Div:
            d = db == zero ? over(da, b)
                           : over(minus(times(da, b), times(a, db)), square(b));
            break;
        case Op::Pow: {
            // b a^(b-1) a' + a^b ln(a) b'
            const int first =
                da == zero ? zero : times(times(b, power(a, add(Op::Sub, b, one))), da);
            const int second = db == zero ? zero : times(times(i, add(Op::Ln, a)), db);
            d = plus(first, second);
            break;
        }
        case Op::PowOdd:
        case Op::PowEven: d = times(times(constant(v.imm), power(a, constant(v.imm - 1))), da); break;
        case Op::Mod: d = minus(da, times(db, add(Op::Floor, add(Op::Div, a, b)))); break;
        case Op::Min: d = select(add(Op::Less, a, b), da, db); break;
        case Op::Max: d = select(add(Op::Less, a, b), db, da); break;
        case Op::Atan2:
            d = over(minus(times(b, da), times(a, db)), add(Op::Add, square(a), square(b)));
            break;
        case Op::Select: d = select(a, branch(b), branch(v.c)); break;
        case Op::Neg: d = add(Op::Neg, da); break;
        case Op::Abs: d = times(add(Op::Sign, a), da); break;
        case Op::Sqrt: d = over(da, add(Op::Mul, constant(2), i)); break;
        case Op::Cbrt: d = over(da, add(Op::Mul, constant(3), square(i))); break;
        case Op::Exp: d = times(i, da); break;
        case Op::Ln: d = over(da, a); break;
        case Op::Log10: d = over(da, add(Op::Mul, a, add(Op::Ln, constant(10)))); break;
        case Op::Sin: d = times(add(Op::Cos, a), da); break;
        case Op::Cos: d = add(Op::Neg, times(add(Op::Sin, a), da)); break;
        case Op::Tan: d = over(da, square(add(Op::Cos, a))); break;
        case Op::Asin:
            d = over(da, add(Op::Sqrt, add(Op::Sub, one, square(a))));
            break;
        case Op::Acos:
            d = add(Op::Neg, over(da, add(Op::Sqrt, add(Op::Sub, one, square(a)))));
            break;
        case Op::Atan: d = over(da, add(Op::Add, one, square(a))); break;
        case Op::Sinh: d = times(add(Op::Cosh, a), da); break;
        case Op::Cosh: d = times(add(Op::Sinh, a), da); break;
        case Op::Tanh: d = over(da, square(add(Op::Cosh, a))); break;
        case Op::Asinh: d = over(da, add(Op::Sqrt, add(Op::Add, square(a), one))); break;
        case Op::Acosh: d = over(da, add(Op::Sqrt, add(Op::Sub, square(a), one))); break;
        case Op::Atanh: d = over(da, add(Op::Sub, one, square(a))); break;
        case Op::Factorial:
            d = times(times(i, add(Op::Digamma, add(Op::Add, a, one))), da);
            break;
        case Op::Erf:
            d = times(times(over(constant(2), add(Op::Sqrt, pi())),
                            add(Op::Exp, add(Op::Neg, square(a)))), da);
            break;
        case Op::Digamma: fail("Can't differentiate a factorial twice");
        case Op::Gcd:
        case Op::Lcm:
        case Op::Choose:
        case Op::Permute: fail("Can't differentiate functions of whole numbers");
        default: break; // steps: zero wherever it's defined
        }
    }
    return derived(of);
}

// ---------------------------------------------------------------- lowering

namespace {

bool takesAngle(Op op) { return op == Op::Sin || op == Op::Cos || op == Op::Tan; }
bool givesAngle(Op op) {
    return op == Op::Asin || op == Op::Acos || op == Op::Atan || op == Op::Atan2;
}

} // namespace

// Points add up, and scale by numbers; |P| is the distance from the origin.
Compiler::Val Compiler::pointOperation(Op op, Val a) {
    if (op == Op::Neg) return {add(op, a.x), add(op, a.y)};
    if (op == Op::Abs)
        return add(Op::Sqrt, add(Op::Add, add(Op::Mul, a.x, a.x), add(Op::Mul, a.y, a.y)));
    return number(a); // reports the error
}

Compiler::Val Compiler::pointOperation(Op op, Val a, Val b) {
    if (op == Op::Add || op == Op::Sub) {
        if (!a.isPoint() || !b.isPoint())
            failType(op == Op::Add ? "Can't add a point and a number"
                                   : "Can't subtract a point and a number");
        return {add(op, a.x, b.x), add(op, a.y, b.y)};
    }
    if (op == Op::Mul) {
        if (a.isPoint() && b.isPoint()) failType("Can't multiply two points");
        if (!a.isPoint()) std::swap(a, b);
        return {add(op, a.x, b.x), add(op, a.y, b.x)};
    }
    if (op == Op::Div) {
        if (b.isPoint()) failType("Can't divide by a point");
        return {add(op, a.x, b.x), add(op, a.y, b.x)};
    }
    return number(a.isPoint() ? a : b); // reports the error
}

Compiler::Val Compiler::operation(Op op, Val a, std::optional<Val> b) {
    if (!b) {
        return broadcast({a}, [&](const std::vector<Val>& v) -> Val {
            if (v[0].isPoint()) return pointOperation(op, v[0]);
            const int result = add(op, takesAngle(op) ? angle(v[0].x) : v[0].x);
            return degrees_ && givesAngle(op) ? add(Op::Div, result, degree()) : result;
        });
    }
    return broadcast({a, *b}, [&](const std::vector<Val>& v) -> Val {
        if (v[0].isPoint() || v[1].isPoint()) return pointOperation(op, v[0], v[1]);
        const int result = binary(op, v[0].x, v[1].x);
        return degrees_ && givesAngle(op) ? add(Op::Div, result, degree()) : result;
    });
}

// The items combined with a binary operation.
Compiler::Val Compiler::fold(Op op, Val list) {
    if (length(list) == 0) return op == Op::Add ? constant(0) : undefined();
    Val result = item(list, 0);
    for (std::size_t i = 1; i < length(list); ++i) result = operation(op, result, item(list, i));
    return result;
}

Compiler::Val Compiler::lower(const Node& n, const Env& env) {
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
    case Node::Tuple:
        return broadcast(lowerAll(n.kids, env), [&](const std::vector<Val>& v) -> Val {
            if (v[0].isPoint() || v[1].isPoint()) failType("A point's coordinates must be numbers");
            return {v[0].x, v[1].x};
        });
    case Node::Member:
        return broadcast({lower(*n.kids[0], env)}, [&](const std::vector<Val>& v) -> Val {
            for (const std::string& name : locals_) // which can be points
                if (isSymbol(v[0].x, name)) return symbol(name + "." + n.name, true);
            if (!v[0].isPoint()) failType("Only points have ." + n.name);
            return n.name == "x" ? v[0].x : v[0].y;
        });
    case Node::Comparison: return lowerComparison(n, env);
    case Node::Piecewise: return lowerPiecewise(n, env);
    case Node::Operation: {
        const Val a = lower(*n.kids[0], env);
        if (n.kids.size() == 1) return operation(n.op, a, std::nullopt);
        return operation(n.op, a, lower(*n.kids[1], env));
    }
    case Node::List: return lowerList(n, env);
    case Node::Comprehension: return lowerComprehension(n, env);
    case Node::Index: return lowerIndex(n, env);
    case Node::ListFunction: return lowerListFunction(n, env);
    case Node::Loop: return lowerLoop(n, env);
    case Node::Derivative: return lowerDerivative(n, env);
    case Node::With: {
        Env inner = env;
        for (std::size_t i = 0; i < n.names.size(); ++i)
            inner.insert_or_assign(n.names[i], lower(*n.kids[i + 1], env));
        return lower(*n.kids[0], inner);
    }
    case Node::Ellipsis: break;
    }
    fail("Can't evaluate this expression");
}

std::vector<Compiler::Val> Compiler::lowerAll(const std::vector<NodePtr>& nodes, const Env& env) {
    std::vector<Val> values;
    for (const NodePtr& node : nodes) values.push_back(lower(*node, env));
    return values;
}

Compiler::Val Compiler::lowerComparison(const Node& n, const Env& env) {
    return broadcast(lowerAll(n.kids, env), [&](const std::vector<Val>& v) -> Val {
        int result = always();
        for (std::size_t i = 0; i < n.relations.size(); ++i)
            result = both(result, compare(n.relations[i], number(v[i]), number(v[i + 1])));
        return result;
    });
}

Compiler::Val Compiler::lowerPiecewise(const Node& n, const Env& env) {
    return broadcast(lowerAll(n.kids, env), [&](const std::vector<Val>& v) -> Val {
        const bool otherwise = v.size() % 2 != 0;
        std::optional<Val> result;
        if (otherwise) result = v.back();
        for (std::size_t i = v.size() - otherwise; i > 0; i -= 2) {
            const Val& value = v[i - 1];
            if (!result) result = value.isPoint() ? Val(undefined(), undefined()) : undefined();
            result = select(number(v[i - 2]), value, *result);
        }
        return *result;
    });
}

Compiler::Val Compiler::lowerName(const std::string& name, const Env& env) {
    if (const auto it = env.find(name); it != env.end()) return it->second;
    // Locals are in `env`, except within the definitions of something else, where a name that
    // they have as well is a different thing.
    auto checkName = [&] {
        if (locals_.contains(name)) fail("'" + name + "' stands for two different things here");
    };
    if (name == "x" || name == "y") {
        if (!forbidden_.empty()) fail(forbidden_);
        checkName();
        usedCoordinates_ = true;
        return name == "x" ? x() : y();
    }
    if (keep_ >= Keep::Constants && isConstantName(name)) return symbol(name);
    if (name == "e") return constant(std::numbers::e);
    if (name == "pi") return constant(std::numbers::pi);
    if (name == "tau") return constant(2 * std::numbers::pi);
    if (name == "infty") return constant(std::numeric_limits<double>::infinity());
    const auto def = defs_.find(name);
    if (def == defs_.end()) {
        // Such as the t of a curve, or what a regression finds
        if (keep_ != Keep::Nothing) return checkName(), symbol(name);
        throw Failure{"'" + (name == "theta" ? "θ" : name) + "' isn't defined", name};
    }
    const Val v = expand(name, def->second, {});
    if (keep_ < (v.isList() ? Keep::Lists : Keep::Variables)) return v;
    checkName();
    // Two lists are combined up to the end of the shorter, even if just one of them is left in
    // what's written.
    if (v.isList() && !symbols_.contains(name) && !symbols_.contains(name + ".x") && ++keptLists_ > 1)
        fail("This depends on what's in a list");
    if (holdsPoints(v)) return {symbol(name + ".x", v.isList()), symbol(name + ".y", v.isList())};
    return symbol(name, v.isList());
}

Compiler::Val Compiler::lowerCall(const Node& n, const Env& env) {
    const Definition& def = defs_.at(n.name);
    if (!def.error.empty()) fail("'" + n.name + "' has an error");
    checkCount(n.name, n.kids.size(), def.params.size());
    std::vector<Val> args = lowerAll(n.kids, env);
    if (n.count == 0) return expand(n.name, def, args);
    if (args.size() != 1) fail("' only works for functions of one variable");
    const auto key = std::pair(&def, n.count);
    auto known = derived_.find(key);
    if (known == derived_.end()) {
        const int p = parameter();
        const Val value = derivatives(expand(n.name, def, {p}), p, n.count);
        known = derived_.emplace(key, Derived{p, value}).first;
    }
    return substitute(known->second.value, known->second.parameter, args[0]);
}

Compiler::Val Compiler::expand(const std::string& name, const Definition& def,
                               const std::vector<Val>& args) {
    // Without this memo, chains like f(x)=g(x)+g(x) would take exponential time.
    const auto key = std::pair(&def, args);
    if (const auto it = expanded_.find(key); it != expanded_.end()) return it->second;
    if (!def.error.empty()) fail("'" + name + "' has an error");
    if (def.body.size() != 1) fail("'" + name + "' isn't a single value");
    if (!active_.insert(&def).second) fail("'" + name + "' is defined in terms of itself");
    Env env;
    for (std::size_t i = 0; i < args.size(); ++i) env.insert_or_assign(def.params[i], args[i]);
    const Val result = lower(*def.body[0], env);
    active_.erase(&def);
    expanded_.emplace(key, result);
    return result;
}

Compiler::Val Compiler::lowerDerivative(const Node& n, const Env& env) {
    const int p = parameter();
    Env inner = env;
    inner.insert_or_assign(n.name, p);
    const Val value = lower(*n.kids[0], inner);
    return substitute(derivatives(value, p, n.count), p, lowerName(n.name, env));
}

Compiler::Val Compiler::derivatives(Val of, int p, int count) {
    return broadcast({of}, [&](const std::vector<Val>& v) -> Val {
        auto derived = [&](int node) {
            for (int i = 0; i < count; ++i) node = derivative(node, p);
            return node;
        };
        if (v[0].isPoint()) return {derived(v[0].x), derived(v[0].y)};
        return derived(v[0].x);
    });
}

Compiler::Val Compiler::substitute(Val in, int p, Val value) {
    return broadcast({in, value}, [&](const std::vector<Val>& v) -> Val {
        const int by = number(v[1]);
        if (v[0].isPoint()) return {substitute(v[0].x, p, by), substitute(v[0].y, p, by)};
        return substitute(v[0].x, p, by);
    });
}

Compiler::Val Compiler::lowerLoop(const Node& n, const Env& env) {
    const int from = number(lower(*n.kids[0], env)), to = number(lower(*n.kids[1], env));
    Env inner = env;
    if (keep_ < Keep::Loops && n.op != Op::Integral && isConstant(from) && isConstant(to)) {
        // Writing out short ones is faster, and works for points too.
        const double first = constantValue(from), count = constantValue(to) - first + 1;
        if (count >= 1 && count < 41) {
            std::optional<Val> result;
            for (double i = 0; i < std::floor(count + 1e-9); ++i) {
                inner.insert_or_assign(n.name, constant(first + i));
                const Val term = lower(*n.kids[2], inner);
                result = result ? operation(n.op == Op::Sum ? Op::Add : Op::Mul, *result, term)
                                : term;
            }
            return *result;
        }
    }
    const int p = parameter();
    if (keep_ != Keep::Nothing) loopNames_.emplace(p, n.name);
    inner.insert_or_assign(n.name, p);
    return broadcast({lower(*n.kids[2], inner)}, [&](const std::vector<Val>& v) -> Val {
        if (v[0].isPoint() && n.op != Op::Product)
            return {loop(n.op, from, to, v[0].x, p), loop(n.op, from, to, v[0].y, p)};
        return loop(n.op, from, to, number(v[0]), p);
    });
}

// ---------------------------------------------------------------- lists

std::vector<int> Compiler::range(int from, std::optional<int> second, int to) {
    if (!isConstant(from) || !isConstant(to) || (second && !isConstant(*second)))
        fail("The size of a list can't depend on x or y");
    const double a = constantValue(from), b = constantValue(to);
    const double step = second ? constantValue(*second) - a : b < a ? -1 : 1;
    if (!std::isfinite(a) || !std::isfinite(b) || step == 0 || !std::isfinite(step))
        fail("This range never ends");
    const double count = std::floor((b - a) / step + 1e-9) + 1;
    if (count > double(kMaxItems)) fail("Lists can have at most 10000 items");
    std::vector<int> items;
    for (double i = 0; i < count; ++i) items.push_back(constant(a + i * step));
    return items;
}

Compiler::Val Compiler::lowerList(const Node& n, const Env& env) {
    std::vector<Val> items;
    for (std::size_t i = 0; i < n.kids.size(); ++i) {
        if (n.kids[i]->type != Node::Ellipsis) {
            items.push_back(lower(*n.kids[i], env));
            continue;
        }
        if (i + 1 >= n.kids.size()) fail("This range needs an end");
        // [1, 3...9]: the last two items before the dots give the step.
        const int last = number(items.back());
        std::optional<int> second;
        int from = last;
        items.pop_back();
        const bool step = i >= 2 && n.kids[i - 2]->type != Node::Ellipsis;
        if (step) {
            from = number(items.back());
            second = last;
            items.pop_back();
        }
        for (int v : range(from, second, number(lower(*n.kids[++i], env)))) items.push_back(v);
    }
    return makeList(items);
}

Compiler::Val Compiler::lowerComprehension(const Node& n, const Env& env) {
    std::vector<Val> sources;
    std::size_t total = 1;
    for (std::size_t i = 0; i < n.names.size(); ++i) {
        sources.push_back(lower(*n.kids[i + 1], env));
        if (!sources.back().isList()) failType("'" + n.names[i] + "' needs a list to go through");
        total *= length(sources.back());
        if (total > kMaxItems) fail("Lists can have at most 10000 items");
    }
    std::vector<Val> items;
    Env inner = env;
    for (std::size_t k = 0; k < total; ++k) {
        // The first variable changes fastest.
        std::size_t rest = k;
        for (std::size_t i = 0; i < sources.size(); ++i) {
            inner.insert_or_assign(n.names[i], item(sources[i], rest % length(sources[i])));
            rest /= length(sources[i]);
        }
        items.push_back(lower(*n.kids[0], inner));
    }
    return makeList(items);
}

Compiler::Val Compiler::lowerIndex(const Node& n, const Env& env) {
    const Val list = lower(*n.kids[0], env);
    if (!list.isList()) failType("Only lists can be indexed with [ ]");
    const std::size_t size = length(list);
    const Val nothing =
        holdsPoints(list) ? Val(undefined(), undefined()) : Val(undefined());
    const Node& by = *n.kids[1];
    std::vector<Val> items;

    if (by.type == Node::Comparison) { // L[L > 2]
        const Val keep = lower(by, env);
        for (std::size_t i = 0; i < size && (!keep.isList() || i < length(keep)); ++i) {
            const int k = item(keep, i).x;
            if (!isConstant(k)) fail("The size of a list can't depend on x or y");
            if (constantValue(k) != 0) items.push_back(item(list, i));
        }
        return makeList(items);
    }

    Val index(-1);
    if (by.type == Node::List && by.kids.size() >= 2 && by.kids.back()->type == Node::Ellipsis) {
        // L[3...]
        if (by.kids.size() != 2) fail("Expected something like L[3...]");
        for (int v : range(number(lower(*by.kids[0], env)), std::nullopt, constant(double(size))))
            if (constantValue(v) <= double(size)) items.push_back(v);
        index = makeList(items);
    } else {
        index = lower(by, env);
    }
    return broadcast({index}, [&](const std::vector<Val>& v) -> Val {
        const int at = number(v[0]);
        if (isConstant(at)) {
            const double k = std::floor(constantValue(at) + 1e-9);
            return k >= 1 && k <= double(size) ? item(list, std::size_t(k) - 1) : nothing;
        }
        if (keep_ > Keep::Constants) fail("This depends on what's in a list");
        const int whole = add(Op::Floor, at);
        Val result = nothing;
        for (std::size_t i = size; i-- > 0;)
            result = select(add(Op::Equal, whole, constant(double(i + 1))), item(list, i), result);
        return result;
    });
}

std::vector<double> Compiler::constants(Val list, const std::string& what) const {
    std::vector<double> values;
    for (const Val& i : items(list)) {
        const int v = number(i);
        if (!isConstant(v)) fail("'" + what + "' can't depend on x or y");
        values.push_back(constantValue(v));
    }
    return values;
}

Compiler::Val Compiler::lowerListFunction(const Node& n, const Env& env) {
    const std::string& name = n.name;
    std::vector<Val> args = lowerAll(n.kids, env);
    auto wants = [&](std::size_t count) { checkCount(name, args.size(), count); };

    if (name == "join") {
        std::vector<Val> joined;
        for (const Val& arg : args)
            for (const Val& v : items(arg)) joined.push_back(v);
        return makeList(joined);
    }
    if (name == "repeat") {
        wants(2);
        const int times = number(args[1]);
        if (!isConstant(times) || !(constantValue(times) <= double(kMaxItems)))
            fail("'repeat' needs a number of times");
        std::vector<Val> repeated;
        for (int k = 0; k < int(constantValue(times)); ++k)
            for (const Val& v : items(args[0])) {
                repeated.push_back(v);
                if (repeated.size() > kMaxItems) fail("Lists can have at most 10000 items");
            }
        return makeList(repeated);
    }

    const bool pairs = name == "cov" || name == "covp" || name == "corr";
    // mean(1, 2, 3) works like mean([1, 2, 3]).
    if (!args[0].isList() && !pairs && name != "sort" && name != "quantile") args = {makeList(args)};
    if (!args[0].isList()) failType("'" + name + "' needs a list");
    const Val list = args[0];
    const std::size_t size = length(list);
    const int count = constant(double(size));

    if (name == "length" || name == "count") return wants(1), count;
    if (name == "total") return wants(1), fold(Op::Add, list);
    if (name == "min") return wants(1), fold(Op::Min, list);
    if (name == "max") return wants(1), fold(Op::Max, list);
    if (name == "gcd") return wants(1), fold(Op::Gcd, list);
    if (name == "lcm") return wants(1), fold(Op::Lcm, list);

    auto mean = [&](Val of) { return operation(Op::Div, fold(Op::Add, of), Val(count)); };
    if (name == "mean") return wants(1), size == 0 ? Val(undefined()) : mean(list);

    if (name == "sort") {
        if (args.size() > 2) wants(2);
        const auto keys = constants(args.back(), name);
        std::vector<std::size_t> order(std::min(size, keys.size()));
        std::iota(order.begin(), order.end(), 0);
        // Undefined values go last, so that the order is consistent.
        std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            return std::isnan(keys[b]) ? !std::isnan(keys[a]) : keys[a] < keys[b];
        });
        std::vector<Val> sorted;
        for (std::size_t i : order) sorted.push_back(item(list, i));
        return makeList(sorted);
    }
    if (name == "unique") {
        wants(1);
        std::vector<Val> different;
        std::set<Val> seen;
        for (const Val& v : items(list))
            if (seen.insert(v).second) different.push_back(v);
        return makeList(different);
    }
    if (name == "median" || name == "quantile") {
        wants(name == "median" ? 1 : 2);
        auto values = constants(list, name);
        std::sort(values.begin(), values.end());
        return broadcast({name == "median" ? Val(constant(0.5)) : args[1]},
                         [&](const std::vector<Val>& v) -> Val {
            const int p = number(v[0]);
            if (!isConstant(p)) fail("'quantile' can't depend on x or y");
            if (values.empty() || !(constantValue(p) >= 0 && constantValue(p) <= 1)) return undefined();
            const double at = constantValue(p) * double(values.size() - 1);
            const std::size_t k = std::min(std::size_t(at), values.size() - 1);
            const double next = values[std::min(k + 1, values.size() - 1)];
            return constant(values[k] + (at - double(k)) * (next - values[k]));
        });
    }
    if (holdsPoints(list)) failType("'" + name + "' needs a list of numbers");

    // The rest are averages of products of differences from the mean.
    auto deviations = [&](Val of) { return operation(Op::Sub, of, mean(of)); };
    auto average = [&](Val a, Val b, bool sample) -> int {
        const Val products = operation(Op::Mul, deviations(a), deviations(b));
        const std::size_t items = length(products);
        if (items < (sample ? 2u : 1u)) return undefined();
        return add(Op::Div, number(fold(Op::Add, products)),
                   constant(double(items) - (sample ? 1 : 0)));
    };
    if (pairs) {
        wants(2);
        if (!args[1].isList()) failType("'" + name + "' needs two lists");
        const std::size_t shorter = std::min(size, length(args[1]));
        if (size != shorter || length(args[1]) != shorter)
            fail("'" + name + "' needs lists of the same length");
        if (name != "corr") return average(args[0], args[1], name == "cov");
        return add(Op::Div, average(args[0], args[1], false),
                   add(Op::Sqrt, add(Op::Mul, average(args[0], args[0], false),
                                     average(args[1], args[1], false))));
    }
    wants(1);
    if (size == 0) return undefined();
    if (name == "mad") return mean(operation(Op::Abs, deviations(list), std::nullopt));
    const int variance = average(list, list, name == "var" || name == "stdev");
    return name.starts_with("var") ? variance : add(Op::Sqrt, variance);
}

// ---------------------------------------------------------------- output

Program Compiler::emit(int root, const std::vector<int>& parameters) const {
    const auto used = nodesFor(root, false);
    // By node, and only set for those
    const auto lastUse = std::make_unique_for_overwrite<int[]>(root + 1);
    const auto reg = std::make_unique_for_overwrite<std::uint16_t[]>(root + 1);
    for (int i : used) {
        lastUse[i] = root + 1;
        eachKid(nodes_[i], false, [&](int kid) { lastUse[kid] = i; });
    }
    Program p;
    p.hasRange = simplifies_;
    p.inputs = std::uint16_t(2 + parameters.size());
    p.registers = p.inputs;
    std::vector<std::uint16_t> available;
    auto newRegister = [&] {
        if (p.registers >= 20000) fail("Too complex");
        return p.registers++;
    };
    for (int i : used) {
        const Value& v = nodes_[i];
        if (v.op == Op::X) {
            p.usesX = true;
            reg[i] = 0;
        } else if (v.op == Op::Y) {
            p.usesY = true;
            reg[i] = 1;
        } else if (v.op == Op::Param) {
            const auto at = std::find(parameters.begin(), parameters.end(), i);
            if (at == parameters.end()) fail("Can't evaluate this expression");
            reg[i] = std::uint16_t(2 + (at - parameters.begin()));
        } else if (v.op == Op::Const) {
            reg[i] = newRegister();
            p.constants.push_back({reg[i], v.imm});
        } else {
            const std::uint16_t a = reg[v.a], b = v.b >= 0 ? reg[v.b] : a;
            std::uint16_t c = v.c >= 0 && !isLoop(v.op) ? reg[v.c] : a;
            if (isLoop(v.op)) {
                const Loop& l = loops_[v.c];
                Program::Loop loop;
                loop.continues = simplifies_;
                std::vector<int> inner;
                for (int input : l.free) {
                    if (nodes_[input].op != Op::Param) continue;
                    inner.push_back(input);
                    loop.outer.push_back(reg[input]);
                }
                inner.push_back(l.parameter);
                loop.body = emit(l.body, inner);
                c = std::uint16_t(p.loops.size());
                p.loops.push_back(std::move(loop));
                // Loops write their results one at a time, so they need a register of
                // their own.
                reg[i] = newRegister();
            }
            // Other ops work elementwise, so a result may reuse an operand's register.
            eachKid(v, false, [&](int kid) {
                if (lastUse[kid] != i || isInput(nodes_[kid].op)) return;
                available.push_back(reg[kid]);
                lastUse[kid] = -1; // only once, for a a
            });
            if (!isLoop(v.op)) {
                if (available.empty()) {
                    reg[i] = newRegister();
                } else {
                    reg[i] = available.back();
                    available.pop_back();
                }
            }
            p.code.push_back({v.op, reg[i], a, b, c, v.imm});
            p.hasRange &= hasRange(v.op);
        }
    }
    p.result = reg[root];
    return p;
}

Waves Compiler::waves(int root) {
    if (!simplifies_) return {};
    root = simplify(root);
    const auto used = nodesFor(root, true);
    if (std::none_of(used.begin(), used.end(),
                     [&](int i) { return nodes_[i].op == Op::Sin || nodes_[i].op == Op::Cos; }))
        return {};
    struct Traits {
        bool wave = false;  // contains a sine or cosine
        bool step = false;  // a condition, which is 1 or 0
        bool varies = false; // depends on x or y
        bool inner = false; // depends on the variable of a loop
    };
    std::vector<Traits> traits(root + 1);
    std::vector<int> phases, divisors;
    auto note = [](std::vector<int>& list, int node) {
        if (std::find(list.begin(), list.end(), node) == list.end()) list.push_back(node);
    };
    for (int i : used) {
        const Value& v = nodes_[i];
        Traits& t = traits[i];
        t.varies = v.op == Op::X || v.op == Op::Y;
        t.inner = v.op == Op::Param;
        bool steps = false;
        eachKid(v, true, [&](int kid) {
            t.wave |= traits[kid].wave, t.varies |= traits[kid].varies;
            t.inner |= traits[kid].inner, steps |= traits[kid].step;
        });
        // It has a pole where this is 0, and may come back from the other end.
        auto dividesBy = [&](int node) {
            const Traits& d = traits[node];
            if (d.varies && !d.wave && !d.inner) note(divisors, node);
            return !d.varies || (!d.wave && !d.inner);
        };
        switch (v.op) {
        case Op::Const: case Op::X: case Op::Y: case Op::Param: break;
        case Op::Sin: case Op::Cos:
            if (steps) return {};
            // Those in loops make the loop a wave, which ends it below.
            if (t.varies && !t.inner) note(phases, v.a);
            t.wave = t.varies;
            break;
        case Op::Less: case Op::LessEqual: case Op::Equal:
            if (t.wave || steps) return {};
            t.step = true;
            break;
        case Op::Min: case Op::Max:
            if (traits[v.a].step != traits[v.b].step) return {};
            t.step = steps;
            break;
        case Op::Select: // only where a restriction ends the curve
            if (traits[v.a].wave || traits[v.b].step || !isConstant(v.c) ||
                !std::isnan(constantValue(v.c)))
                return {};
            break;
        case Op::Pow:
            if (steps) return {};
            if (isConstant(v.a) || (isConstant(v.b) && constantValue(v.b) >= 0)) break;
            if (!dividesBy(v.a)) return {};
            break;
        case Op::PowOdd:
            if (steps || (v.imm < 0 && !dividesBy(v.a))) return {};
            break;
        case Op::Div:
            if (steps || !dividesBy(v.b)) return {};
            break;
        // These are continuous wherever they're defined.
        case Op::Add: case Op::Sub: case Op::Mul: case Op::Neg: case Op::Abs: case Op::PowEven:
        case Op::Sqrt: case Op::Cbrt: case Op::Exp: case Op::Ln: case Op::Log10: case Op::Asin:
        case Op::Acos: case Op::Atan: case Op::Sinh: case Op::Cosh: case Op::Tanh: case Op::Asinh:
        case Op::Acosh: case Op::Atanh: case Op::Erf:
            if (steps) return {};
            break;
        default:
            if (t.varies) return {};
        }
    }
    if (phases.empty() || phases.size() > 8 || divisors.size() > 8) return {};
    Waves result;
    for (const int node : phases) result.phases.push_back(emit(node, {}));
    for (const int node : divisors) result.divisors.push_back(emit(node, {}));
    return result;
}

Compiler::Evaluator::Evaluator(Compiler& c, std::vector<int> roots, std::vector<int> parameters)
    : c_(c), roots_(std::move(roots)), parameters_(std::move(parameters)) {
    for (int& r : roots_) r = c.simplify(r);
    const int last = roots_.empty() ? -1 : *std::max_element(roots_.begin(), roots_.end());
    std::vector<char> used(last + 1);
    for (int r : roots_) used[r] = true;
    for (int i = last; i >= 0; --i) {
        if (!used[i]) continue;
        const Value& v = c.nodes_[i];
        c.eachKid(v, false, [&](int kid) { used[kid] = true; });
        if (!isLoop(v.op)) continue;
        const Loop& l = c.loops_[v.c];
        std::vector<int> inputs = l.free;
        inputs.push_back(l.parameter);
        loops_.emplace(i, c.emit(l.body, inputs));
    }
    values_.resize(last + 1);
    for (int i = 0; i <= last; ++i) {
        if (!used[i]) continue;
        if (c.nodes_[i].op == Op::Const) values_[i] = c.nodes_[i].imm;
        else if (!isInput(c.nodes_[i].op)) order_.push_back(i);
    }
}

void Compiler::Evaluator::run(const std::vector<double>& parameters, std::vector<double>& out) {
    for (std::size_t i = 0; i < parameters_.size(); ++i)
        if (parameters_[i] < int(values_.size())) values_[parameters_[i]] = parameters[i];
    std::vector<double> inputs;
    for (int i : order_) {
        const Value& v = c_.nodes_[i];
        if (isLoop(v.op)) {
            inputs.assign(2, 0);
            for (int input : c_.loops_[v.c].free) inputs.push_back(values_[input]);
            values_[i] = runLoop(v.op, loops_.at(i), inputs.data(), values_[v.a], values_[v.b]);
        } else {
            values_[i] = applyOp(v.op, values_[v.a], v.b < 0 ? 0 : values_[v.b],
                                 v.c < 0 ? 0 : values_[v.c], v.imm);
        }
    }
    out.resize(roots_.size());
    for (std::size_t i = 0; i < roots_.size(); ++i) out[i] = values_[roots_[i]];
}

namespace {

void addProgram(const Program& p, std::vector<double>& key) {
    for (const auto& c : p.constants) key.push_back(c.reg), key.push_back(c.value);
    for (const Instr& i : p.code)
        for (double part : {double(i.op), double(i.dst), double(i.a), double(i.b), double(i.c), i.imm})
            key.push_back(part);
    for (const Program::Loop& l : p.loops) key.push_back(l.continues), addProgram(l.body, key);
}

} // namespace

std::vector<double> Compiler::Evaluator::key() const {
    std::vector<double> key;
    std::map<int, int> position; // so that unrelated nodes don't matter
    auto put = [&](int node) {
        key.push_back(node < 0 ? -1 : position.try_emplace(node, int(position.size())).first->second);
        if (node >= 0 && c_.nodes_[node].op == Op::Const) key.push_back(c_.nodes_[node].imm);
    };
    for (int p : parameters_) put(p);
    for (int i : order_) {
        const Value& v = c_.nodes_[i];
        key.push_back(double(v.op));
        key.push_back(v.imm);
        put(v.a), put(v.b);
        if (isLoop(v.op)) addProgram(loops_.at(i), key);
        else put(v.c);
        put(i);
    }
    for (int r : roots_) put(r);
    return key;
}

} // namespace desmic
