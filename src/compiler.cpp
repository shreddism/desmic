#include "compiler.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <exception>
#include <limits>
#include <memory>
#include <numbers>
#include <numeric>
#include <utility>

#include "ranges.h"
#include "statistics.h"

namespace desmic {
namespace {

constexpr std::size_t kMaxNodes = 400000, kMaxItems = 10000;

} // namespace

// ---------------------------------------------------------------- values

int Compiler::number(Val v) {
    if (v.isList()) failType("This needs a number, not a list");
    if (v.isPoint()) failType("This needs a number, not a point");
    if (holdsAngles(v)) return withoutAngles(v).x;
    if (v.isObject()) failType("This needs a number");
    return v.isComplex() ? realOf(v) : v.x;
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
    if (v.isObject()) {
        const auto& parts = objects_[v.object].parts;
        return std::all_of(parts.begin(), parts.end(), [&](Val i) { return isConstant(i); });
    }
    return isConstant(v.x) && (v.y < 0 || isConstant(v.y)) && (v.z < 0 || isConstant(v.z));
}

Compiler::Val Compiler::makeList(const std::vector<Val>& items) {
    if (items.size() > kMaxItems) fail("Lists can have at most 10000 items");
    for (const Val& v : items) {
        if (v.isList()) failType("Lists can't contain lists");
        if (v.isPoint() != items[0].isPoint()) failType("Can't mix points and numbers in a list");
        if (v.isSpatial() != items[0].isSpatial())
            failType("Can't mix points with two and three coordinates in a list");
        if (v.isObject() != items[0].isObject() ||
            (v.isObject() && object(v).kind != object(items[0]).kind))
            failType("Can't mix different kinds of things in a list");
        if (maybeLists_.empty()) continue;
        for (int part : {v.x, v.y, v.z})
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
std::vector<Compiler::Bound> Compiler::boundsOf(int condition) {
    const Value v = nodes_[condition];
    if (v.op == Op::Less || v.op == Op::LessEqual) return {{v.a, v.b, always()}};
    if (v.op != Op::Min) return {};
    std::vector<Bound> all;
    for (const auto& [part, other] : {std::pair(v.a, v.b), {v.b, v.a}})
        for (const Bound& b : boundsOf(part)) all.push_back({b.a, b.b, both(b.rest, other)});
    return all;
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
    if (a.isObject() || b.isObject()) {
        if (isConstant(condition)) return constantValue(condition) != 0 ? a : b;
        a = withoutAngles(a), b = withoutAngles(b);
        if (a.isObject() || b.isObject()) fail("This condition can't depend on x or y");
    }
    if (a.isPoint() != b.isPoint()) failType("Can't mix points and numbers in one {...}");
    if (a.isSpatial() != b.isSpatial())
        failType("Can't mix points with two and three coordinates in one {...}");
    if (a.isComplex() || b.isComplex()) {
        const int zero = constant(0);
        const Val v = complexVal(select(condition, a.x, b.x),
                                 select(condition, a.y < 0 ? zero : a.y, b.y < 0 ? zero : b.y),
                                 std::max(a.field, b.field));
        const auto realA = knownReal(a), realB = knownReal(b);
        if (realA && realB) remember(v, select(condition, *realA, *realB));
        return v;
    }
    if (!a.isPoint()) return select(condition, a.x, b.x);
    const int x = select(condition, a.x, b.x), y = select(condition, a.y, b.y);
    return {x, y, a.isSpatial() ? select(condition, a.z, b.z) : -1};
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

Compiler::Shared& Compiler::placeOf(const Value& v, std::size_t hash) {
    const std::size_t mask = shared_.size() - 1;
    std::size_t i = hash & mask;
    while (shared_[i].node >= 0 && !(shared_[i].hash == std::uint32_t(hash >> 32) && nodes_[shared_[i].node] == v)) i = (i + 1) & mask;
    return shared_[i];
}

int Compiler::add(Op op, int a, int b, double imm, int c) {
    if (!isInput(op) && !isLoop(op) && isConstant(a) && (b < 0 || isConstant(b)) &&
        (c < 0 || (op == Op::Statistic && isConstant(c)))) {
        const double v = applyOp(op, constantValue(a), b < 0 ? 0 : constantValue(b),
                                 c < 0 ? 0 : constantValue(c), imm);
        // To write it out again, 1/3 and sqrt(2) are better than their decimals.
        const bool plain = v == std::floor(v) && !(std::fabs(v) > 1e15 && std::isfinite(v));
        if (keep_ == Keep::Nothing || plain || std::isnan(v)) return constant(v);
    }
    const Value v{op, a, b, c, imm};
    if (2 * nodes_.size() >= shared_.size()) {
        std::vector<Shared> smaller(std::max<std::size_t>(256, 4 * nodes_.size())); // a power of two
        std::swap(shared_, smaller);
        for (const Shared& s : smaller)
            if (s.node >= 0) placeOf(nodes_[s.node], hash(nodes_[s.node])) = s;
    }
    const std::size_t h = hash(v);
    Shared& place = placeOf(v, h);
    if (place.node >= 0) return place.node;
    if (nodes_.size() >= kMaxNodes) fail("Too complex");
    place = {int(nodes_.size()), std::uint32_t(h >> 32)};
    nodes_.push_back(v);
    return place.node;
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

bool Compiler::uses(int root, int input) const {
    const auto used = nodesFor(root, false);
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
        case Op::Statistic: d = statisticDerivative(i, da, db, derived(v.c)); break;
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

int Compiler::dot(Val a, Val b) {
    if (a.isSpatial() != b.isSpatial()) failType("Can't combine points with two and three coordinates");
    const int x = add(Op::Mul, a.x, b.x), y = add(Op::Mul, a.y, b.y);
    const int flat = add(Op::Add, x, y);
    return a.isSpatial() ? add(Op::Add, flat, add(Op::Mul, a.z, b.z)) : flat;
}

Compiler::Val Compiler::cross(Val a, Val b) {
    if (!a.isPoint() && !b.isPoint()) return operation(Op::Mul, a, b); // × is also for numbers
    if (!a.isPoint() || !b.isPoint()) failType("× needs two points, or two numbers");
    if (!a.isSpatial() || !b.isSpatial()) failType("The cross product needs points with three coordinates");
    auto part = [&](int p, int q, int r, int s) {
        const int first = add(Op::Mul, p, s);
        return add(Op::Sub, first, add(Op::Mul, q, r));
    };
    const int x = part(a.y, a.z, b.y, b.z), y = part(a.z, a.x, b.z, b.x);
    return {x, y, part(a.x, a.y, b.x, b.y)};
}

// Points add up, and scale by numbers; |P| is the distance from the origin.
Compiler::Val Compiler::pointOperation(Op op, Val a) {
    if (op == Op::Neg) return eachCoordinate(a, [&](int v) { return add(op, v); });
    if (op == Op::Abs) return add(Op::Sqrt, dot(a, a));
    return number(a); // reports the error
}

Compiler::Val Compiler::pointOperation(Op op, Val a, Val b) {
    if (op == Op::Add || op == Op::Sub) {
        if (!a.isPoint() || !b.isPoint())
            failType(op == Op::Add ? "Can't add a point and a number"
                                   : "Can't subtract a point and a number");
        if (a.isSpatial() != b.isSpatial())
            failType("Can't combine points with two and three coordinates");
        const int x = add(op, a.x, b.x), y = add(op, a.y, b.y);
        return {x, y, a.isSpatial() ? add(op, a.z, b.z) : -1};
    }
    if (op == Op::Mul) {
        if (a.isPoint() && b.isPoint()) {
            if (!space_) failType("Can't multiply two points");
            return dot(a, b);
        }
        if (!a.isPoint()) std::swap(a, b);
        const int by = number(b);
        return eachCoordinate(a, [&](int v) { return add(op, v, by); });
    }
    if (op == Op::Div) {
        if (b.isPoint()) failType("Can't divide by a point");
        const int by = number(b);
        return eachCoordinate(a, [&](int v) { return add(op, v, by); });
    }
    return number(a.isPoint() ? a : b); // reports the error
}

Compiler::Val Compiler::operation(Op op, Val a, std::optional<Val> b) {
    a = withoutAngles(a);
    if (b) b = withoutAngles(*b);
    if (holdsObjects(a) || (b && holdsObjects(*b))) failType("Can't calculate with this");
    if (!b) {
        return broadcast({a}, [&](const std::vector<Val>& v) -> Val {
            if (v[0].isPoint()) return pointOperation(op, v[0]);
            if (v[0].isComplex() || (complex_ && leavesReals(op, v[0], std::nullopt)))
                return complexOperation(op, v[0], std::nullopt);
            if (op == Op::Abs && standsForComplex(v[0])) fail("|...| of a complex number can't be written out");
            const int result = add(op, takesAngle(op) ? angle(v[0].x) : v[0].x);
            return degrees_ && givesAngle(op) ? add(Op::Div, result, degree()) : result;
        });
    }
    return broadcast({a, *b}, [&](const std::vector<Val>& v) -> Val {
        if (v[0].isPoint() || v[1].isPoint()) return pointOperation(op, v[0], v[1]);
        if (v[0].isComplex() || v[1].isComplex() || (complex_ && leavesReals(op, v[0], v[1])))
            return complexOperation(op, v[0], v[1]);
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
    // Only for the arguments themselves, as others can depend on what was looked up before.
    struct Blame {
        Watch* w;
        std::size_t outer;
        explicit Blame(Watch* watch) : w(watch), outer(w ? std::exchange(w->failed, w->names.size()) : 0) {}
        ~Blame() {
            if (w && !std::uncaught_exceptions()) w->failed = outer;
        }
    } blame(watch_ && watch_->env == &env ? watch_ : nullptr);
    switch (n.type) {
    case Node::Number: return constant(n.number);
    case Node::Name: return lowerName(n.name, env);
    case Node::Call: return lowerCall(n, env);
    case Node::Tuple:
        if (n.kids.size() == 3 && !space_)
            failWithoutSpace("Points with three coordinates need 3D mode, which is in the settings");
        return broadcast(lowerAll(n.kids, env), [&](const std::vector<Val>& v) -> Val {
            for (const Val& part : v)
                if (part.isPoint()) failType("A point's coordinates must be numbers");
            const int x = number(v[0]), y = number(v[1]);
            return {x, y, v.size() == 3 ? number(v[2]) : -1};
        });
    case Node::Member:
        return broadcast({lower(*n.kids[0], env)}, [&](const std::vector<Val>& v) -> Val {
            if (v[0].isObject() || v[0].isComplex()) failType("Only points have ." + n.name);
            for (const std::string& name : locals_) // which can be points
                if (isSymbol(v[0].x, name)) return symbol(name + "." + n.name, true);
            if (!v[0].isPoint()) failType("Only points have ." + n.name);
            if (n.name != "z") return n.name == "x" ? v[0].x : v[0].y;
            if (!v[0].isSpatial()) failType("Only points with three coordinates have .z");
            return v[0].z;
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
    case Node::Assign: return lowerAssign(n, env);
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
            if (n.relations[i] == "=" && (v[i].isComplex() || v[i + 1].isComplex()) &&
                !holdsPoints(v[i]) && !holdsPoints(v[i + 1]) && !v[i].isObject() && !v[i + 1].isObject())
                result = both(result, complexEqual(v[i], v[i + 1]));
            else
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
            if (!result) result = nothingLike(value);
            result = select(number(v[i - 2]), value, *result);
        }
        return *result;
    });
}

Compiler::Val Compiler::lowerName(const std::string& name, const Env& env) {
    if (const auto it = env.find(name); it != env.end()) {
        if (watch_) watch_->names.push_back(name);
        return it->second;
    }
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
    if (space_ && name == "z") {
        if (!forbidden_.empty()) fail(forbidden_);
        usedCoordinates_ = true;
        return keep_ == Keep::Nothing ? z() : symbol(name);
    }
    if (keep_ >= Keep::Constants && isConstantName(name)) return symbol(name);
    if (name == "e") return constant(std::numbers::e);
    if (name == "pi") return constant(std::numbers::pi);
    if (name == "tau") return constant(2 * std::numbers::pi);
    if (name == "infty") return constant(std::numeric_limits<double>::infinity());
    if (complex_ && name == "i") {
        checkName();
        if (keep_ < Keep::Constants) return complexVal(constant(0), constant(1), Val::Complex);
        const int symbolic = symbol(name);
        complexSymbols_.insert(symbolic);
        return symbolic;
    }
    const auto def = defs_.find(name);
    if (def == defs_.end()) {
        // Such as the t of a curve, or what a regression finds
        if (keep_ != Keep::Nothing) return checkName(), symbol(name);
        if (const auto v = spaceCoordinate(name)) return *v;
        const std::string shown = name == "theta" ? "θ" : name == "rho" ? "ρ" : name == "phi" ? "φ" : name;
        throw Failure{"'" + shown + "' isn't defined", name};
    }
    Val v = expand(name, def->second, {});
    if (v.field == Val::Maybe && isConstant(v)) v.field = Val::Complex; // has a value of its own
    if (holdsObjects(v) && !holdsAngles(v)) return v; // though what it's made of has names
    if (keep_ < (v.isList() ? Keep::Lists : Keep::Variables)) return v;
    checkName();
    // Two lists are combined up to the end of the shorter, even if just one of them is left in
    // what's written.
    if (v.isList() && !symbols_.contains(name) && !symbols_.contains(name + ".x") && ++keptLists_ > 1)
        fail("This depends on what's in a list");
    if (holdsPoints(v)) {
        const int x = symbol(name + ".x", v.isList()), y = symbol(name + ".y", v.isList());
        const bool spatial = length(v) > 0 && item(v, 0).isSpatial();
        return {x, y, spatial ? symbol(name + ".z", v.isList()) : -1};
    }
    if (standsForComplex(v)) complexSymbols_.insert(symbol(name, v.isList()));
    return symbol(name, v.isList());
}

// Cylindrical and spherical coordinates. φ is the angle from the z axis.
std::optional<int> Compiler::spaceCoordinate(const std::string& name) {
    if (!space_ || !forbidden_.empty()) return std::nullopt;
    if (name != "r" && name != "theta" && name != "rho" && name != "phi") return std::nullopt;
    usedCoordinates_ = true;
    auto inUnit = [&](int radians) { return degrees_ ? add(Op::Div, radians, degree()) : radians; };
    if (name == "theta") { // from 0 to 2 pi
        const int angle = add(Op::Atan2, y(), x());
        const int turn = add(Op::Add, angle, constant(2 * std::numbers::pi));
        return inUnit(select(add(Op::Less, angle, constant(0)), turn, angle));
    }
    const Val flat{x(), y()};
    if (name == "rho") return add(Op::Sqrt, dot({x(), y(), z()}, {x(), y(), z()}));
    const int r = add(Op::Sqrt, dot(flat, flat));
    return name == "r" ? r : inUnit(add(Op::Atan2, r, z()));
}

Compiler::Val Compiler::lowerCall(const Node& n, const Env& env) {
    const Definition& def = defs_.at(n.name);
    if (!def.error.empty()) fail("'" + n.name + "' has an error");
    checkCount(n.name, n.kids.size(), def.params.size());
    std::vector<Val> args = lowerAll(n.kids, env);
    if (n.count == 0) return expand(n.name, def, args);
    if (args.size() != 1) fail("' only works for functions of one variable");
    const auto key = std::pair(&def, n.count);
    if (holdsComplex(args[0])) {
        auto known = complexDerived_.find(key);
        if (known == complexDerived_.end()) {
            const int p = parameter(), q = parameter();
            const Val of = expand(n.name, def, {complexVal(p, q, Val::Complex)});
            const ComplexDerived derived{p, q, complexDerivatives(of, p, q, n.count)};
            known = complexDerived_.emplace(key, derived).first;
        }
        return substitute(known->second.value, known->second.p, known->second.q, args[0]);
    }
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
    if (args.empty() && findNumbers(name, def))
        return expanded_.emplace(key, rememberedValue(*def.known)).first->second;
    return expandHere(name, def, args);
}

Compiler::Val Compiler::expandHere(const std::string& name, const Definition& def,
                                   const std::vector<Val>& args) {
    if (!active_.insert(&def).second) fail("'" + name + "' is defined in terms of itself");
    Env env;
    for (std::size_t i = 0; i < args.size(); ++i) env.insert_or_assign(def.params[i], args[i]);
    if (watch_ && !watch_->env) watch_->env = &env;
    // Something random in a variable is the same wherever it's used, but not in a function.
    const bool isVariable = args.empty();
    const std::uint64_t drawn = isVariable ? std::exchange(drawn_, 0) : drawn_;
    const PlaceScope place(*this, isVariable ? seed_ : mixed(place_, drawn), name);
    std::vector<Val> values = lowerAll(def.body, env);
    if (values.size() != 1 && !std::all_of(values.begin(), values.end(), [&](Val v) { return isAction(v); }))
        fail("'" + name + "' isn't a single value");
    const Val result = values.size() == 1 ? values[0] : joinActions(values);
    active_.erase(&def);
    if (isVariable || drawn_ == drawn) expanded_.emplace(std::pair(&def, args), result);
    if (isVariable) drawn_ = drawn;
    return result;
}

// Calculates a variable on its own, if that's not known yet, rather than among the nodes of this line.
// Otherwise, those would be in another order in the first line that needs it, and so would its programs,
// which then don't compare equal later. Returns false if it's not just numbers.
bool Compiler::findNumbers(const std::string& name, const Definition& def) {
    if (keep_ != Keep::Nothing || !def.isNumbers) return false;
    if (def.known) return true;
    if (def.body.size() != 1 || def.body[0]->type == Node::Number || active_.contains(&def)) return false;
    Compiler c(defs_, degrees_, simplifies_, seed_, place_, complex_, space_);
    c.active_ = active_;
    c.forbidden_ = forbidden_;
    def.isNumbers = false;
    const Val value = c.expandHere(name, def, {});
    if (c.holdsObjects(value) || c.holdsComplex(value) || !c.isConstant(value) || c.usedCoordinates_) return false;
    def.isNumbers = true;
    def.known.emplace();
    def.known->isList = value.isList();
    for (const Val& v : c.items(value)) {
        def.known->coordinates = v.isSpatial() ? 3 : v.isPoint() ? 2 : 1;
        def.known->items.push_back({c.constantValue(v.x), v.isPoint() ? c.constantValue(v.y) : 0,
                                    v.isSpatial() ? c.constantValue(v.z) : 0});
    }
    return true;
}

Compiler::Val Compiler::rememberedValue(const Definition::Known& known) {
    std::vector<Val> values;
    values.reserve(known.items.size());
    for (const auto& [x, y, z] : known.items) {
        const int first = constant(x);
        if (known.coordinates == 1) values.push_back(first);
        else {
            const int second = constant(y);
            values.push_back({first, second, known.coordinates == 3 ? constant(z) : -1});
        }
    }
    return known.isList ? makeList(values) : values[0];
}

Compiler::Val Compiler::lowerDerivative(const Node& n, const Env& env) {
    const Val at = lowerName(n.name, env);
    const int p = parameter();
    Env inner = env;
    if (holdsComplex(at)) {
        const int q = parameter();
        inner.insert_or_assign(n.name, complexVal(p, q, Val::Complex));
        return substitute(complexDerivatives(lower(*n.kids[0], inner), p, q, n.count), p, q, at);
    }
    inner.insert_or_assign(n.name, p);
    const Val value = lower(*n.kids[0], inner);
    return substitute(derivatives(value, p, n.count), p, at);
}

Compiler::Val Compiler::derivatives(Val of, int p, int count) {
    return broadcast({withoutAngles(of)}, [&](const std::vector<Val>& v) -> Val {
        auto derived = [&](int node) {
            for (int i = 0; i < count; ++i) node = derivative(node, p);
            return node;
        };
        if (v[0].isObject()) failType("This has no derivative");
        if (v[0].isPoint()) return eachCoordinate(v[0], derived);
        if (v[0].isComplex()) {
            const Val d = complexVal(derived(v[0].x), derived(v[0].y), v[0].field);
            if (const auto real = knownReal(v[0])) remember(d, derived(*real));
            return d;
        }
        return derived(v[0].x);
    });
}

Compiler::Val Compiler::substitute(Val in, int p, Val value) {
    return broadcast({in, value}, [&](const std::vector<Val>& v) -> Val {
        const int by = number(v[1]);
        if (v[0].isObject()) failType("This has no derivative");
        if (v[0].isPoint()) return eachCoordinate(v[0], [&](int node) { return substitute(node, p, by); });
        if (v[0].isComplex()) {
            const Val s = complexVal(substitute(v[0].x, p, by), substitute(v[0].y, p, by), v[0].field);
            if (const auto real = knownReal(v[0])) remember(s, substitute(*real, p, by));
            return s;
        }
        return substitute(v[0].x, p, by);
    });
}

Compiler::Val Compiler::lowerLoop(const Node& n, const Env& env) {
    const int from = number(lower(*n.kids[0], env)), to = number(lower(*n.kids[1], env));
    Env inner = env;
    const bool hasTerms = n.op != Op::Integral && isConstant(from) && isConstant(to);
    const double first = hasTerms ? constantValue(from) : 0;
    const double count = hasTerms ? constantValue(to) - first + 1 : 0;
    auto writtenOut = [&] {
        std::optional<Val> result;
        for (double i = 0; i < std::floor(count + 1e-9); ++i) {
            const PlaceScope place(*this, place_, std::uint64_t(i) + 1);
            inner.insert_or_assign(n.name, constant(first + i));
            const Val term = lower(*n.kids[2], inner);
            result = result ? operation(n.op == Op::Sum ? Op::Add : Op::Mul, *result, term) : term;
        }
        return *result;
    };
    // For short ones, that's faster, and works for points too.
    if (keep_ < Keep::Loops && count >= 1 && count < 41) return writtenOut();
    const int p = parameter();
    if (keep_ != Keep::Nothing) loopNames_.emplace(p, n.name);
    inner.insert_or_assign(n.name, p);
    const std::uint64_t drawn = drawn_;
    const Val body = lower(*n.kids[2], inner);
    if (drawn_ != drawn && count >= 1) { // each term needs its own random numbers
        if (count > 1000) fail("With random numbers, this can have at most 1000 terms");
        return writtenOut();
    }
    return broadcast({body}, [&](const std::vector<Val>& v) -> Val {
        if (v[0].isPoint() && n.op != Op::Product)
            return eachCoordinate(v[0], [&](int body) { return loop(n.op, from, to, body, p); });
        if (v[0].isComplex()) return complexLoop(n.op, from, to, v[0], p);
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
        const PlaceScope place(*this, place_, k + 1);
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
    // i[1, 2] can only mean a product.
    if (list.isComplex() && n.kids[0]->type == Node::Name && n.kids[0]->name == "i")
        return operation(Op::Mul, list, lower(*n.kids[1], env));
    if (!list.isList()) failType("Only lists can be indexed with [ ]");
    const std::size_t size = length(list);
    const Val nothing = size > 0 ? nothingLike(item(list, 0)) : Val(undefined());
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
        if (holdsObjects(list)) fail("This index can't depend on x or y");
        if (keep_ > Keep::Constants) fail("This depends on what's in a list");
        const int whole = add(Op::Floor, at);
        Val result = nothing;
        for (std::size_t i = size; i-- > 0;)
            result = select(add(Op::Equal, whole, constant(double(i + 1))), item(list, i), result);
        return result;
    });
}

std::vector<double> Compiler::constants(Val list, const std::string& what) {
    std::vector<double> values;
    for (const Val& i : items(list)) {
        const int v = number(i);
        if (!isConstant(v)) fail("'" + what + "' can't depend on x or y");
        values.push_back(constantValue(v));
    }
    return values;
}

Compiler::Val Compiler::lowerListFunction(const Node& n, const Env& env) {
    std::vector<Val> args = lowerAll(n.kids, env);
    if (const auto result = specialFunction(n, args)) return *result;
    return listFunction(n.name, std::move(args));
}

Compiler::Val Compiler::listFunction(const std::string& name, std::vector<Val> args) {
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

    if ((name == "length" || name == "count") && args[0].isList()) return wants(1), constant(double(length(args[0])));
    for (Val& v : args) {
        v = withoutAngles(v);
        if (holdsObjects(v)) failType("'" + name + "' needs a list of numbers");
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
        // Complex numbers go by their real part first.
        std::vector<std::pair<double, double>> keys;
        for (const Val& v : items(args.back())) {
            const Val key = v.isComplex() ? v : Val(number(v));
            if (!isConstant(key)) fail("'sort' can't depend on x or y");
            keys.emplace_back(constantValue(key.x), key.isComplex() ? constantValue(key.y) : 0);
        }
        std::vector<std::size_t> order(std::min(size, keys.size()));
        std::iota(order.begin(), order.end(), 0);
        // Undefined values go last, so that the order is consistent.
        std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            return std::isnan(keys[b].first) ? !std::isnan(keys[a].first) : keys[a] < keys[b];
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
