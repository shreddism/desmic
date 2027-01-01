// Constructions, as in Desmos's geometry tool: lines, circles, arcs and angles, where they meet, what
// can be measured about them, and transformations. Everything is calculated with nodes, so that an area
// or an angle can depend on x and has a derivative.
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <numbers>
#include <utility>

#include "compiler.h"
#include "expression.h"

namespace desmic {
namespace {

constexpr double kPi = std::numbers::pi;

// For rounding errors: how far something can be beyond its end, as a part of its size
constexpr double kSlack = 1e-9;

struct Form {
    const char* name;
    std::size_t least, most; // how many arguments
    const char* examples;
};
constexpr Form kForms[] = {
    {"triangle", 3, 3, "triangle(A, B, C)"},
    {"polyhedron", 1, std::numeric_limits<std::size_t>::max(), "polyhedron(A, B, C, D, A, B), with at least three points in space"},
    {"segment", 2, 2, "segment(A, B)"},
    {"line", 2, 2, "line(A, B)"},
    {"ray", 2, 2, "ray(A, B), from A through B"},
    {"vector", 2, 2, "vector(A, B)"},
    {"circle", 2, 2, "circle(A, B) with a center and a point on it, or circle(A, 2) with a radius"},
    {"sphere", 2, 2, "sphere((0, 0, 0), 1), with a center and a radius"},
    {"arc", 3, 3, "arc(A, B, C), from A through B to C"},
    {"parallel", 2, 2, "parallel(line(A, B), C)"},
    {"perpendicular", 2, 2, "perpendicular(line(A, B), C)"},
    {"anglebisector", 1, 3, "anglebisector(A, B, C), with the corner in the middle"},
    {"intersection", 2, 3, "intersection(line(A, B), circle(C, 2))"},
    {"strictintersection", 2, 3, "strictintersection(segment(A, B), circle(C, 2))"},
    {"glider", 2, 2, "glider(segment(A, B), 0.5)"},
    {"midpoint", 1, 1, "midpoint(A, B) or midpoint(segment(A, B))"},
    {"angle", 3, 3, "angle(A, B, C), with the corner in the middle"},
    {"directedangle", 3, 3, "directedangle(A, B, C), with the corner in the middle"},
    {"angles", 1, 1, "angles(polygon(A, B, C))"},
    {"directedangles", 1, 1, "directedangles(polygon(A, B, C))"},
    {"coterminal", 1, 1, "coterminal(angle(A, B, C))"},
    {"supplement", 1, 1, "supplement(angle(A, B, C))"},
    {"center", 1, 1, "center(circle(A, 2))"},
    {"radius", 1, 1, "radius(circle(A, B))"},
    {"start", 1, 1, "start(vector(A, B))"},
    {"end", 1, 1, "end(vector(A, B))"},
    {"vertices", 1, 1, "vertices(polygon(A, B, C))"},
    {"segments", 1, 1, "segments(polygon(A, B, C))"},
    {"area", 1, 1, "area(polygon(A, B, C))"},
    {"perimeter", 1, 1, "perimeter(polygon(A, B, C))"},
    {"length", 1, 1, "length(segment(A, B))"},
    {"translate", 2, 3, "translate(P, A, B) or translate(P, vector(A, B))"},
    {"rotate", 3, 3, "rotate(P, A, 90°)"},
    {"dilate", 3, 3, "dilate(P, A, 2)"},
    {"reflect", 2, 2, "reflect(P, line(A, B))"},
};

} // namespace

class Compiler::Geometer {
    using Kind = Object::Kind;

    // A point, or the way from one to another
    struct Vector {
        Compiler* c;
        Val at;

        bool isSpatial() const { return at.isSpatial(); }
        Vector with(Op op, Val b) const { return {c, c->pointOperation(op, at, b)}; }
        Term dot(const Vector& b) const { return {c, c->dot(at, b.at)}; }
        // In the plane: positive if b is to the left
        Term turnTo(const Vector& b) const {
            return Term{c, at.x} * Term{c, b.at.y} - Term{c, at.y} * Term{c, b.at.x};
        }
        Vector cross(const Vector& b) const { return {c, c->cross(at, b.at)}; }
        Vector left() const { return {c, Val{(-Term{c, at.y}).node, at.x}}; }
        Term squared() const { return dot(*this); }
        Term length() const { return squared().apply(Op::Sqrt); }
        Vector normalized() const { return *this / length(); }

        friend Vector operator+(const Vector& a, const Vector& b) { return a.with(Op::Add, b.at); }
        friend Vector operator-(const Vector& a, const Vector& b) { return a.with(Op::Sub, b.at); }
        friend Vector operator*(const Vector& a, Term b) { return a.with(Op::Mul, b.node); }
        friend Vector operator/(const Vector& a, Term b) { return a.with(Op::Div, b.node); }
    };
    struct Ends {
        Vector a, b;
        Vector along() const { return b - a; }
    };
    struct Arc {
        Vector center, u, v;
        Term sweep;
        Vector at(Term s) const { return center + u * s.apply(Op::Cos) + v * s.apply(Op::Sin); }
    };

public:
    explicit Geometer(Compiler& c) : c_(c) {}

    std::optional<Val> make(const std::string& name, const std::vector<Val>& args) {
        // That of a list is how many items it has.
        if (name == "length" && (args.size() != 1 || !args[0].isObject() || !c_.object(args[0]).isShape()))
            return std::nullopt;
        const Form* form = std::find_if(std::begin(kForms), std::end(kForms), [&](const Form& f) { return name == f.name; });
        if (form == std::end(kForms)) return std::nullopt;
        examples_ = form->examples;
        if (args.size() < form->least || args.size() > form->most) fail("Write it like " + examples_);
        if (name == "polyhedron") return polyhedron(args);
        return c_.broadcast(args, [&](const std::vector<Val>& v) { return makeOne(name, v); });
    }

    int valueOf(const Object& angle) {
        const Term sweep = term(angle.parts[3]);
        const Term size = angle.kind == Object::Angle ? sweep.apply(Op::Abs) : sweep;
        return c_.degrees_ ? (size / Term{&c_, c_.degree()}).node : size.node;
    }

    Arc arc(const Object& o) {
        const Vector a = corner(o, 0), p = corner(o, 1) - a, q = corner(o, 2) - a;
        // The center is where the perpendicular bisectors of p and q meet.
        const Vector w = q * p.squared() - p * q.squared();
        const Vector toStart = [&] {
            if (p.isSpatial()) {
                const Vector normal = p.cross(q);
                return normal.cross(w) / (normal.squared() * 2);
            }
            return w.left() / (p.turnTo(q) * 2);
        }();
        // Around it so that b comes before c
        const Vector v = p.isSpatial() ? p.cross(q).normalized().cross(toStart)
                                       : toStart.left() * p.turnTo(q).apply(Op::Sign);
        const Vector center = a - toStart;
        return {center, toStart, v, around(corner(o, 2) - center, toStart, v)};
    }

private:
    [[noreturn]] void wrong() const { failType("Write it like " + examples_); }

    Term term(Val v) { return {&c_, c_.number(v)}; }
    Term term(double v) { return {&c_, c_.constant(v)}; }
    Vector vector(Val v) { return {&c_, v}; }
    Vector corner(const Object& o, std::size_t i) { return vector(o.parts[i]); }

    Vector point(Val v) {
        if (c_.complex_ && !v.isPoint() && !v.isObject()) v = c_.asPoint(v);
        if (!v.isPoint()) wrong();
        return vector(v);
    }
    // All with as many coordinates
    std::vector<Val> points(const std::vector<Val>& args) {
        std::vector<Val> all;
        for (const Val& v : args) {
            all.push_back(point(v).at);
            if (all.back().isSpatial() != all[0].isSpatial())
                failType("Can't combine points with two and three coordinates");
        }
        return all;
    }
    const Object& shape(Val v) const {
        if (!v.isObject() || !c_.object(v).isShape()) wrong();
        return c_.object(v);
    }
    const Object& polygon(Val v) const {
        const Object& o = shape(v);
        if (o.kind != Object::Polygon || o.parts.size() < 3) wrong();
        return o;
    }
    static bool isRound(const Object& o) { return o.kind == Object::Circle || o.kind == Object::Sphere || o.kind == Object::Arc; }
    Ends straight(Val v) {
        const Object& o = shape(v);
        if (!o.isStraight()) wrong();
        return {corner(o, 0), corner(o, 1)};
    }
    void onlyInPlane(const Vector& v, const std::string& name) const {
        if (v.isSpatial()) failType("'" + name + "' needs points with two coordinates");
    }

    Term chosen(int condition, Term a, Term b) { return {&c_, c_.select(condition, a.node, b.node)}; }
    int less(Term a, Term b) { return c_.compare("<", a.node, b.node); }
    int atMost(Term a, Term b) { return c_.compare("<=", a.node, b.node); }
    Vector where(int condition, const Vector& v) {
        return vector(c_.select(condition, v.at, c_.nothingLike(v.at)));
    }

    Term positive(Term angle) { return chosen(less(angle, term(0)), angle + 2 * kPi, angle); }
    // From 0 up to a full turn: how far a direction is from u toward v, which have the same length
    Term around(const Vector& direction, const Vector& u, const Vector& v) {
        return positive(direction.dot(v).apply(Op::Atan2, direction.dot(u)));
    }
    // So that turning by 90° gives exact coordinates
    std::pair<Term, Term> cosineAndSine(Term angle) {
        if (c_.isConstant(angle.node)) {
            const double quarters = c_.constantValue(angle.node) / (kPi / 2), whole = std::round(quarters);
            if (std::fabs(quarters - whole) < 1e-14 * std::max(1.0, std::fabs(whole))) {
                const int k = int(whole - 4 * std::floor(whole / 4));
                return {term(k == 0 ? 1 : k == 2 ? -1 : 0), term(k == 1 ? 1 : k == 3 ? -1 : 0)};
            }
        }
        return {angle.apply(Op::Cos), angle.apply(Op::Sin)};
    }

    Val makeOne(const std::string& name, const std::vector<Val>& v) {
        if (name == "segment") return c_.makeObject({Object::Segment, points(v)});
        if (name == "line") return c_.makeObject({Object::Line, points(v)});
        if (name == "ray") return c_.makeObject({Object::Ray, points(v)});
        if (name == "vector") return c_.makeObject({Object::Arrow, points(v)});
        if (name == "triangle") return c_.makeObject({Object::Polygon, points(v)});
        if (name == "arc") return c_.makeObject({Object::Arc, points(v)});
        if (name == "circle" || name == "sphere") return makeRound(name, v);
        if (name == "parallel" || name == "perpendicular") return lineThrough(name == "parallel", straight(v[0]), point(v[1]));
        if (name == "intersection" || name == "strictintersection") return intersection(v, name[0] == 's');
        if (name == "glider") return glider(shape(v[0]), term(v[1])).at;
        if (name == "translate" || name == "rotate" || name == "dilate" || name == "reflect") return transformed(name, v);

        if (name == "angle" || name == "directedangle") return angle(points(v), name == "directedangle");
        if (name == "anglebisector") {
            if (v.size() == 3) return bisector(c_.object(angle(points(v), false)));
            if (v.size() != 1 || !shape(v[0]).isAngle()) wrong();
            return bisector(c_.object(v[0]));
        }
        if (name == "angles" || name == "directedangles") return corners(polygon(v[0]), name == "directedangles");
        if (name == "coterminal" || name == "supplement") return otherAngle(shape(v[0]), name == "supplement");
        return measured(name, shape(v[0]));
    }

    // A list of triangles: each point makes one with the two before it. Unlike a polygon, it doesn't go back
    // to the start by itself.
    Val polyhedron(const std::vector<Val>& args) {
        if (!c_.space_) failWithoutSpace("'polyhedron' needs 3D mode, which is in the settings");
        std::vector<Val> faces;
        auto add = [&](const std::vector<Val>& v) {
            const std::vector<Val> at = points(v);
            for (std::size_t i = 2; i < at.size(); ++i)
                faces.push_back(c_.makeObject({Object::Polygon, {at[i - 2], at[i - 1], at[i]}}));
        };
        // A list can have fewer, such as while a slider for its length moves.
        if (args.size() == 1 && args[0].isList()) add(c_.items(args[0]));
        else if (args.size() < 3) wrong();
        else // The faces of several are all in one list.
            c_.broadcast(args, [&](const std::vector<Val>& v) { return add(v), v[0]; });
        return c_.makeList(faces);
    }

    Val makeRound(const std::string& name, const std::vector<Val>& v) {
        const bool isSphere = name == "sphere";
        const Vector center = point(v[0]);
        if (isSphere && !c_.space_) failWithoutSpace("'sphere' needs 3D mode, which is in the settings");
        if (!isSphere && center.isSpatial())
            failType("A circle needs a center with two coordinates. In space, arc(A, B, C) goes through three points");
        const bool hasPoint = v[1].isPoint() || v[1].isComplex();
        const Term radius = hasPoint ? (point(v[1]) - center).length() : term(v[1]);
        return c_.makeObject({isSphere ? Object::Sphere : Object::Circle, {center.at, radius.node}});
    }

    Val lineThrough(bool parallel, const Ends& line, const Vector& p) {
        const Vector along = line.along();
        if (parallel) return c_.makeObject({Object::Line, {p.at, (p + along).at}});
        if (!along.isSpatial()) return c_.makeObject({Object::Line, {p.at, (p + along.left()).at}});
        // Toward the closest place on the line
        const Vector foot = line.a + along * ((p - line.a).dot(along) / along.squared());
        return c_.makeObject({Object::Line, {p.at, foot.at}});
    }

    // ------------------------------------------------------------ angles

    Val angle(const std::vector<Val>& at, bool directed) {
        const Vector corner = vector(at[1]), a = vector(at[0]) - corner, c = vector(at[2]) - corner;
        if (directed) onlyInPlane(a, "directedangle");
        // Adding 0 makes it π rather than -π in the opposite direction.
        const Term across = a.isSpatial() ? a.cross(c).length() : a.turnTo(c) + 0;
        const Term sweep = across.apply(Op::Atan2, a.dot(c));
        const Term zero = term(0);
        const Term valid = sweep.where(c_.both(less(zero, a.squared()), less(zero, c.squared())));
        return c_.makeObject({directed ? Object::DirectedAngle : Object::Angle, {at[0], at[1], at[2], valid.node}});
    }

    Val bisector(const Object& o) {
        const Vector at = corner(o, 1), a = corner(o, 0) - at;
        const Term half = term(o.parts[3]) / 2;
        Vector other = a;
        if (a.isSpatial()) { // across a, on the side of c
            const Vector c = corner(o, 2) - at;
            other = (c - a * (c.dot(a) / a.squared())).normalized() * a.length();
        } else {
            other = a.left();
        }
        const auto [cosine, sine] = cosineAndSine(half);
        return c_.makeObject({Object::Ray, {at.at, (at + a * cosine + other * sine).at}});
    }

    // The same sides, but the other way around, or what's left up to a straight line
    Val otherAngle(Object o, bool supplement) {
        if (!o.isAngle()) wrong();
        const Term sweep = term(o.parts[3]);
        const Term sign = chosen(less(sweep, term(0)), term(-1), term(1));
        if (!supplement) {
            o.parts[3] = (sweep - sign * (2 * kPi)).node;
            return c_.makeObject(std::move(o));
        }
        const Vector a = corner(o, 0), at = corner(o, 1);
        return c_.makeObject({o.kind, {o.parts[2], at.at, (at + at - a).at, (sign * kPi - sweep).node}});
    }

    // Twice the area. In space, it's the length of the second one, which the polygon faces.
    std::pair<std::optional<Term>, std::optional<Vector>> doubleArea(const Object& p) {
        std::pair<std::optional<Term>, std::optional<Vector>> sum;
        const Vector first = corner(p, 0);
        for (std::size_t i = 1; i + 1 < p.parts.size(); ++i) {
            const Vector a = corner(p, i) - first, b = corner(p, i + 1) - first;
            if (a.isSpatial()) sum.second = sum.second ? *sum.second + a.cross(b) : a.cross(b);
            else sum.first = sum.first ? *sum.first + a.turnTo(b) : a.turnTo(b);
        }
        return sum;
    }

    // All those on the inside of a polygon
    Val corners(const Object& p, bool directed) {
        if (directed) onlyInPlane(corner(p, 0), "directedangles");
        const auto [area, facing] = doubleArea(p);
        const Term side = area ? area->apply(Op::Sign) : term(1);
        std::vector<Val> all;
        const std::size_t n = p.parts.size();
        for (std::size_t i = 0; i < n; ++i) {
            const Val before = p.parts[(i + n - 1) % n], after = p.parts[(i + 1) % n];
            const Vector at = corner(p, i), a = vector(after) - at, b = vector(before) - at;
            const Term across = facing ? a.cross(b).dot(facing->normalized()) : a.turnTo(b) * side;
            const Term angle = across.apply(Op::Atan2, a.dot(b));
            const Term inside = positive(angle);
            if (directed) {
                all.push_back(c_.makeObject({Object::DirectedAngle, {before, at.at, after, (-(side * inside)).node}}));
                continue;
            }
            // In space, the first half turn is always toward b.
            const Term sweep = facing ? chosen(less(angle, term(0)), -inside, inside) : side * inside;
            all.push_back(c_.makeObject({Object::Angle, {after, at.at, before, sweep.node}}));
        }
        return c_.makeList(all);
    }

    // ------------------------------------------------------------ measurements

    Val measured(const std::string& name, const Object& o) {
        const Kind kind = o.kind;
        const bool isBetween = kind == Object::Segment || kind == Object::Arrow; // has two ends
        if (name == "midpoint" && isBetween) return ((corner(o, 0) + corner(o, 1)) / term(2)).at;
        if (name == "center" && isRound(o)) return kind == Object::Arc ? arc(o).center.at : o.parts[0];
        if (name == "radius" && isRound(o)) return radius(o).node;
        if (name == "start" && (isBetween || kind == Object::Ray || kind == Object::Arc)) return o.parts[0];
        if (name == "end" && (isBetween || kind == Object::Arc)) return o.parts.back();
        if (name == "length") {
            if (isBetween) return (corner(o, 1) - corner(o, 0)).length().node;
            if (kind == Object::Arc) return (radius(o) * arc(o).sweep).node;
        }
        if (kind == Object::Circle) {
            if (name == "area") return (radius(o).squared() * kPi).node;
            if (name == "perimeter") return (radius(o) * (2 * kPi)).node;
        }
        if (kind != Object::Polygon || o.parts.size() < 3) wrong();
        if (name == "vertices") return c_.makeList(o.parts);
        if (name == "segments") {
            std::vector<Val> sides;
            for (std::size_t i = 0; i < o.parts.size(); ++i)
                sides.push_back(c_.makeObject({Object::Segment, {o.parts[i], o.parts[(i + 1) % o.parts.size()]}}));
            return c_.makeList(sides);
        }
        if (name == "area") {
            const auto [area, facing] = doubleArea(o);
            return ((area ? area->apply(Op::Abs) : facing->length()) / 2).node;
        }
        if (name == "perimeter") {
            Term sum = term(0);
            for (std::size_t i = 0; i < o.parts.size(); ++i) sum = sum + side(o, i).length();
            return sum.node;
        }
        wrong();
    }

    Vector side(const Object& p, std::size_t i) { return corner(p, (i + 1) % p.parts.size()) - corner(p, i); }

    Term radius(const Object& o) {
        return o.kind == Object::Arc ? arc(o).u.length() : term(o.parts[1]).apply(Op::Abs);
    }

    // The place at a part t of the way
    Vector glider(const Object& o, Term t) {
        if (o.kind == Object::Arc) {
            const Arc path = arc(o);
            return path.at(path.sweep * between(t, 0, 1));
        }
        if (o.kind == Object::Circle) {
            const auto [cosine, sine] = cosineAndSine(t * (2 * kPi));
            return corner(o, 0) + vector({(radius(o) * cosine).node, (radius(o) * sine).node});
        }
        if (o.isStraight()) {
            if (o.kind == Object::Ray) t = t.apply(Op::Max, term(0));
            else if (o.kind != Object::Line) t = between(t, 0, 1);
            return corner(o, 0) + (corner(o, 1) - corner(o, 0)) * t;
        }
        if (o.kind != Object::Polygon || o.parts.size() < 3) wrong();
        std::vector<Term> ends; // of each side, from the first corner
        for (std::size_t i = 0; i < o.parts.size(); ++i)
            ends.push_back(i ? ends.back() + side(o, i).length() : side(o, i).length());
        const Term at = (t - t.apply(Op::Floor)) * ends.back();
        Vector place = corner(o, 0);
        for (std::size_t i = o.parts.size(); i-- > 0;) {
            const Term from = i ? ends[i - 1] : term(0);
            const Vector here = corner(o, i) + side(o, i) * ((at - from) / (ends[i] - from));
            place = vector(c_.select(atMost(at, ends[i]), here.at, place.at));
        }
        return place;
    }
    Term between(Term t, double low, double high) {
        return t.apply(Op::Max, term(low)).apply(Op::Min, term(high));
    }

    // ------------------------------------------------------------ where things meet

    // Two lines or circles meet in up to two places. The order of the arguments decides which is the
    // first one, as in Desmos, and a third argument can choose.
    Val intersection(const std::vector<Val>& v, bool strict) {
        const Object *a = &shape(v[0]), *b = &shape(v[1]);
        const bool swapped = !a->isStraight() && b->isStraight();
        if (swapped) std::swap(a, b);
        std::vector<Vector> found;
        if (a->isStraight() && b->isStraight()) found = {linesMeet(*a, *b)};
        else if (a->isStraight() && isRound(*b)) found = lineMeetsRound(*a, *b);
        else if (a->isStraight() && b->kind == Object::Polygon && b->parts.size() > 2 && b->parts[0].isSpatial())
            found = {lineMeetsPlane(*a, *b)};
        else if (isRound(*a) && isRound(*b) && !corner(*a, 0).isSpatial() && !corner(*b, 0).isSpatial())
            found = circlesMeet(*a, *b);
        else wrong();
        if (swapped) std::reverse(found.begin(), found.end());

        int which = 1;
        if (v.size() == 3) {
            const Term typed = term(v[2]);
            if (!c_.isConstant(typed.node)) fail("Which intersection it is can't depend on x or y");
            const double k = c_.constantValue(typed.node);
            which = k >= 1 && k <= 2 ? int(k) : 3;
        }
        const Val none = c_.nothingLike(found[0].at);
        if (!strict) return which <= int(found.size()) ? found[std::size_t(which) - 1].at : none;
        // The first or second of those that are on both
        std::vector<int> valid;
        for (const Vector& p : found) valid.push_back(c_.both(holds(*a, p), holds(*b, p)));
        if (which == 1) {
            Val result = none;
            for (std::size_t i = found.size(); i-- > 0;) result = c_.select(valid[i], found[i].at, result);
            return result;
        }
        if (which > int(found.size())) return none;
        return c_.select(c_.both(valid[0], valid[1]), found[1].at, none);
    }

    Vector linesMeet(const Object& a, const Object& b) {
        const Vector from = corner(a, 0), r = corner(a, 1) - from, s = corner(b, 1) - corner(b, 0), way = corner(b, 0) - from;
        if (!r.isSpatial()) {
            const Term turn = r.turnTo(s);
            return where(less(term(0), turn.apply(Op::Abs)), from + r * (way.turnTo(s) / turn));
        }
        // Where the first one is closest to the second, if they meet there
        const Vector normal = r.cross(s);
        const Term size = normal.squared(), apart = way.dot(normal);
        const int meet = atMost(apart.squared(), way.squared() * size * (kSlack * kSlack));
        return where(c_.both(less(term(0), size), meet), from + r * (way.cross(s).dot(normal) / size));
    }

    // First where the line goes in, and then where it comes out
    std::vector<Vector> lineMeetsRound(const Object& line, const Object& round) {
        const Vector from = corner(line, 0), r = corner(line, 1) - from;
        const Vector center = round.kind == Object::Arc ? arc(round).center : corner(round, 0);
        if (round.kind == Object::Arc && r.isSpatial()) failType("'intersection' doesn't work with arcs in space");
        const Term size = r.squared(), closest = (center - from).dot(r) / size;
        const Vector foot = from + r * closest;
        const Term square = radius(round).squared();
        const Term reach = halfChord(square - (foot - center).squared(), square) / size.apply(Op::Sqrt);
        return {foot - r * reach, foot + r * reach};
    }
    // A tangent can seem to miss the circle, because of rounding errors.
    Term halfChord(Term square, Term scale) {
        const Term rest = square.apply(Op::Max, term(0));
        return rest.where(atMost(-(scale * kSlack), square)).apply(Op::Sqrt);
    }

    // First on the left side, seen from the center of the first one to the other
    std::vector<Vector> circlesMeet(const Object& a, const Object& b) {
        const Vector from = a.kind == Object::Arc ? arc(a).center : corner(a, 0);
        const Vector way = (b.kind == Object::Arc ? arc(b).center : corner(b, 0)) - from;
        const Term size = way.squared(), square = radius(a).squared();
        const Term along = (size + square - radius(b).squared()) / (size * 2);
        const Term reach = halfChord(square - along.squared() * size, square) / size.apply(Op::Sqrt);
        const Vector middle = from + way * along, across = way.left() * reach;
        return {middle + across, middle - across};
    }

    Vector lineMeetsPlane(const Object& line, const Object& p) {
        const Vector from = corner(line, 0), r = corner(line, 1) - from, facing = *doubleArea(p).second;
        const Term speed = r.dot(facing);
        return where(less(term(0), speed.apply(Op::Abs)), from + r * ((corner(p, 0) - from).dot(facing) / speed));
    }

    // Whether a place on the line or circle that something is a part of is also on that part
    int holds(const Object& o, const Vector& p) {
        if (o.isStraight() && o.kind != Object::Line) {
            const Vector from = corner(o, 0), along = corner(o, 1) - from;
            const Term t = (p - from).dot(along) / along.squared();
            const int started = atMost(term(-kSlack), t);
            return o.kind == Object::Ray ? started : c_.both(started, atMost(t, term(1 + kSlack)));
        }
        if (o.kind == Object::Arc) {
            const Arc path = arc(o);
            const Term s = around(p - path.center, path.u, path.v);
            return c_.either(atMost(s, path.sweep + kSlack), atMost(term(2 * kPi - kSlack), s));
        }
        if (o.kind != Object::Polygon) return c_.always();
        // Its corners go around what's inside.
        const Vector facing = *doubleArea(o).second;
        Term turns = term(0);
        for (std::size_t i = 0; i < o.parts.size(); ++i) {
            const Vector a = corner(o, i) - p, b = corner(o, (i + 1) % o.parts.size()) - p;
            turns = turns + (a.cross(b).dot(facing) / facing.length()).apply(Op::Atan2, a.dot(b));
        }
        return less(term(1), turns.apply(Op::Abs));
    }

    // ------------------------------------------------------------ transformations

    Val transformed(const std::string& name, const std::vector<Val>& v) {
        if (name == "translate") {
            const Vector by = v.size() == 3     ? point(v[2]) - point(v[1])
                              : v[1].isObject() ? straight(v[1]).along()
                                                : point(v[1]);
            return moved(v[0], [&](const Vector& p) { return p + by; });
        }
        if (name == "dilate") {
            const Vector center = point(v[1]);
            const Term factor = term(v[2]);
            return moved(v[0], [&](const Vector& p) { return center + (p - center) * factor; }, factor.apply(Op::Abs));
        }
        if (name == "rotate") {
            const auto [cosine, sine] = cosineAndSine({&c_, c_.angle(c_.number(v[2]))});
            if (!v[1].isObject()) {
                const Vector center = point(v[1]);
                if (center.isSpatial()) failType("In space, 'rotate' needs a line to turn around, like rotate(P, line(A, B), 90°)");
                return moved(v[0], [&, cosine = cosine, sine = sine](const Vector& p) {
                    const Vector r = p - center;
                    return center + r * cosine + r.left() * sine;
                });
            }
            const Ends around = straight(v[1]);
            if (!around.a.isSpatial()) failType("In the plane, 'rotate' needs a point to turn around, like rotate(P, A, 90°)");
            const Vector axis = around.along().normalized();
            return moved(v[0], [&, cosine = cosine, sine = sine](const Vector& p) {
                const Vector r = p - around.a;
                return around.a + r * cosine + axis.cross(r) * sine + axis * (axis.dot(r) * (1 - cosine));
            });
        }
        // At a plane, or a line, which in space is the same as half a turn around it
        const Object& mirror = shape(v[1]);
        if (mirror.kind == Object::Polygon && mirror.parts.size() > 2 && mirror.parts[0].isSpatial()) {
            const Vector at = corner(mirror, 0), facing = *doubleArea(mirror).second;
            return moved(v[0], [&](const Vector& p) { return p - facing * ((p - at).dot(facing) * 2 / facing.squared()); });
        }
        const Ends line = straight(v[1]);
        const Vector along = line.along();
        return moved(v[0], [&](const Vector& p) {
            const Vector r = p - line.a;
            return line.a + along * (r.dot(along) * 2 / along.squared()) - r;
        }, std::nullopt, !along.isSpatial());
    }

    // `factor` is for sizes, and `mirrored` swaps left and right.
    template <class F> Val moved(Val v, F place, std::optional<Term> factor = {}, bool mirrored = false) {
        if (!v.isObject()) {
            const Vector p = place(point(v));
            return v.isPoint() ? p.at : c_.complexVal(p.at.x, p.at.y, Val::Complex);
        }
        Object o = shape(v);
        for (Val& part : o.parts)
            if (part.isPoint()) part = place(vector(part)).at;
        if ((o.kind == Object::Circle || o.kind == Object::Sphere) && factor) o.parts[1] = (term(o.parts[1]) * *factor).node;
        if (o.isAngle() && mirrored) o.parts[3] = (-term(o.parts[3])).node;
        return c_.makeObject(std::move(o));
    }

    Compiler& c_;
    std::string examples_; // of the function, for errors
};

std::optional<Compiler::Val> Compiler::makeShape(const std::string& name, const std::vector<Val>& args) {
    return Geometer(*this).make(name, args);
}

Compiler::ArcPath Compiler::pathOf(const Object& arc) {
    const auto path = Geometer(*this).arc(arc);
    return {path.center.at, path.u.at, path.v.at, path.sweep.node};
}

Compiler::Val Compiler::withoutAngles(Val v) {
    if (!holdsAngles(v)) return v;
    return broadcast({v}, [&](const std::vector<Val>& i) -> Val { return Geometer(*this).valueOf(object(i[0])); });
}

// ---------------------------------------------------------------- gliders

double Glide::length(double aspect) const {
    if (corners.empty()) return std::hypot(round[1].first, round[1].second) * std::fabs(sweep);
    double sum = 0;
    for (std::size_t i = 0; i + 1 < corners.size(); ++i)
        sum += std::hypot(corners[i + 1].first - corners[i].first, (corners[i + 1].second - corners[i].second) * aspect);
    return sum;
}

double Glide::closest(double x, double y, double aspect) const {
    if (corners.empty()) {
        const auto [cx, cy] = round[0];
        const auto [ux, uy] = round[1];
        const auto [vx, vy] = round[2];
        const double dx = x - cx, dy = y - cy;
        double s = std::atan2(dx * vx + dy * vy, dx * ux + dy * uy);
        if (s < 0) s += 2 * kPi;
        // Beyond an arc, it's at the closer end.
        if (s > sweep) s = s - sweep < 2 * kPi - s ? sweep : 0;
        return s / sweep;
    }
    const double all = length(aspect);
    double best = std::numeric_limits<double>::infinity(), result = 0, before = 0;
    for (std::size_t i = 0; i + 1 < corners.size(); ++i) {
        const auto [ax, ay] = corners[i];
        const double dx = corners[i + 1].first - ax, dy = (corners[i + 1].second - ay) * aspect;
        const double px = x - ax, py = (y - ay) * aspect, size = dx * dx + dy * dy;
        const double t = size > 0 ? std::clamp((px * dx + py * dy) / size, least, most) : 0;
        const double distance = std::hypot(px - t * dx, py - t * dy);
        if (distance < best) best = distance, result = (before + t * std::sqrt(size)) / all;
        before += std::sqrt(size);
    }
    return result;
}

} // namespace desmic
