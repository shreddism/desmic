#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <string>
#include <tuple>
#include <vector>

#include "document.h"
#include "history.h"
#include "plot.h"

using namespace desmic;

static int failures = 0;
#define CHECK(condition, ...)                                                                  \
    do {                                                                                       \
        if (!(condition)) {                                                                    \
            ++failures;                                                                        \
            std::printf("FAIL line %d: ", __LINE__);                                           \
            std::printf(__VA_ARGS__);                                                          \
            std::puts("");                                                                     \
        }                                                                                      \
    } while (0)

static Analysis one(const std::string& s) { return analyze(std::vector{s})[0]; }
static Analysis withBounds(const std::string& s, const char* from, const char* to) {
    const Input in[] = {{s, {from, to}}};
    return analyze(in)[0];
}
// The program of a plain y = f(x), x = f(y) or f(x, y) = 0.
static const Program* programOf(const Analysis& a) {
    return a.curve && a.curve->boundaries.size() == 1 ? &a.curve->boundaries[0].function : nullptr;
}
static std::string describe(const Analysis& a) {
    if (a.kind == Kind::Curve) {
        if (a.curve->parametric) return a.parameter == "θ" ? "polar" : "parametric";
        std::string s = a.curve->region ? "region" : "";
        for (const Boundary& b : a.curve->boundaries) {
            s += b.type == Boundary::YofX ? " y(x)" : b.type == Boundary::XofY ? " x(y)" : " implicit";
            if (b.strict) s += "!";
        }
        return s.substr(s.starts_with(" "));
    }
    const char* names[] = {"empty", "error", "definition", "variable", "value", "curve", "points"};
    return names[int(a.kind)];
}
static bool near(double a, double b) { return std::fabs(a - b) <= 1e-9 * std::max(1.0, std::fabs(b)); }

static void value(const char* s, double expected) {
    const Analysis a = one(s);
    CHECK(a.kind == Kind::Value && near(a.value, expected), "%s = %.17g, expected %.17g %s", s,
          a.value, expected, a.error.c_str());
}
static void at(const char* s, double x, double expected) {
    const Analysis a = one(s);
    const Program* p = programOf(a);
    CHECK(p, "%s: %s", s, a.error.c_str());
    if (!p) return;
    const double v = (*p)(x, x);
    CHECK(std::isnan(expected) ? std::isnan(v) : near(v, expected), "%s at %g = %.17g, expected %g",
          s, x, v, expected);
}
static void kind(const char* s, const char* expected) {
    const Analysis a = one(s);
    CHECK(describe(a) == expected, "%s is '%s', expected '%s' %s", s, describe(a).c_str(), expected,
          a.error.c_str());
}
static void error(const char* s) {
    const Analysis a = one(s);
    CHECK(a.kind == Kind::Error && !a.error.empty(), "%s should be an error", s);
}

static void testExpressions() {
    const double pi = std::numbers::pi;
    value("1+2*3", 7);
    value("-2^2", -4);
    value("2^3^2", 512);
    value("2^-1", 0.5);
    value("8/2/2", 2);
    value("1/2pi", 1 / (2 * pi));
    value("2(3)(4)", 24);
    value("|3-5|", 2);
    value("2|-3|+|1-|2-5||", 8);
    value("sin(pi/2)", 1);
    value("sin pi/2", 0); // sin(pi)/2
    value("sin^2(1)+cos^2(1)", 1);
    value("sin^-1(1)", pi / 2);
    value("5!", 120);
    value("log(1000)", 3);
    value("log_2(8)", 3);
    value("log_{3}(81)", 4);
    value("ln e", 1);
    value("max(1,5,3)", 5);
    value("mod(-1,3)", 2);
    value("(-8)^(1/3)", -2);
    value("sec(0)+cot(pi/4)", 2);
    value("arctan(1,-1)", 3 * pi / 4);
    value("2π−τ", 0);
    value(".5+1.", 1.5);

    at("2x", 3, 6);
    at("y=x^2-1", 3, 8);
    at("x sin x", 2, 2 * std::sin(2.0));
    at("sin 2x", 1, std::sin(2.0));
    at("sin(x)cos(x)", 1, std::sin(1.0) * std::cos(1.0));
    at("x^(1/3)", -27, -3);
    at("x^(2/3)", -27, 9);
    at("x^0.5", -1, NAN);
    at("e^x", 1, std::numbers::e);
    at("min(x,sqrt(x))", -1, NAN);
    at("min(sqrt(x),x)", -1, NAN);

    kind("", "empty");
    kind("   ", "empty");
    kind("y=x", "y(x)");
    kind("x^2=y", "y(x)");
    kind("x=y^2", "x(y)");
    kind("x=3", "x(y)");
    kind("y=3", "y(x)");
    kind("x^2+y^2=1", "implicit");
    kind("y=xy", "implicit");
    kind("a=3", "variable");
    kind("f(x)=x^2", "y(x)");
    kind("f(t)=t^2", "y(x)");
    kind("f(a,b)=a+b", "definition");
    kind("(1,2)", "points");
    kind("(1,2),(3,4)", "points");

    for (const char* s : {"1+", "(1", "1)", "=3", "y=", "y=x=2", "sin", "sin()", "2..3", "1.2.3",
                          "b", "g(x)", "a=a+1", "f(x)=f(x-1)", "a=x", "3=3", "(1,2,3)",
                          "(1,x)", "1+(1,2)", "[1,2]", "x<", "<x", "1<2", "1<x>2", "x=y<2", "x^2 {3}", "{x}", "{x>0", "x}", "x>0}", "(t,x)", "(t,t),(1,t)", "r=theta x", "y=theta", "y<x {x>q}", "#", "|x", "f(x,x)=x", "x+y", "a_", "é"})
        error(s);
    error(std::string(100000, '(').c_str());
    error(("1" + std::string(100000, '+')).c_str());
    one("0" + [] { std::string s; for (int i = 0; i < 20000; ++i) s += "+x"; return s; }());

    CHECK(one("a=-2.5").slider && one("a=-2.5").value == -2.5, "negative slider");
    CHECK(!one("a=1+1").slider, "computed value isn't a slider");
    CHECK(formatNumber(1e-7) == "0.0000001" && formatNumber(-2.5) == "-2.5", "formatNumber");

    // Piecewise values and restrictions
    at("{x<0:-x,x>=0:2x}", -3, 3);
    at("{x<0:-x,x>=0:2x}", 3, 6);
    at("{x<0:1,x<1:2,3}", 5, 3);
    at("{x=2:7,1}", 2, 7);
    at("y=x^2{x>0}", 2, 4);
    at("y=x^2{x>0}", -2, NAN);
    at("y=x^2{y<4}", 1, 1);
    at("y=x^2{y<4}", 3, NAN);
    at("x=y^2{x<4}", 3, NAN);
    at("x^2{0<x<=2}{x≥1}", 2, 4);
    at("x^2{0<x<=2}{x≥1}", 0.5, NAN);
    at("x^2{x<0,x>1}", 2, 4);
    at("x^2{x<0,x>1}", 0.5, NAN);
    at("1+{x>0:x,0}", -1, 1);
    at("f(x)=x{x>0}", -1, NAN);
    at("sqrt(x){x<1}", -1, NAN);
    value("5{1<2}", 5);
    value("{2<1:3,4}", 4);
    value("log_{2}(8)", 3);

    kind("y<x", "region y(x)!");
    kind("y>=x^2", "region y(x)");
    kind("x≤3", "region x(y)");
    kind("x^2+y^2<4", "region implicit!");
    kind("0<y<=sin(x)", "region y(x)! y(x)");
    kind("x^2+y^2=4{x>0}", "implicit");
    kind("y=x{1>2}", "y(x)");
    kind("r=2{x>0}", "error");
    kind("(cos(t),sin(t))", "parametric");
    kind("(1,2){t<0.5}", "parametric");
    kind("(1,2){1<2}", "points");
    kind("r=1+cos(theta)", "polar");
    kind("r=2{θ<1}", "polar");
    kind("r=2", "variable");
    CHECK(one("(1,2){2<1}").points.empty(), "hidden point");
    CHECK(withBounds("(t,t)", "", "").curve->parametric->to == 1, "default range");
    CHECK(near(withBounds("r=theta", "-pi", "").curve->parametric->from, -std::numbers::pi), "typed range");
    CHECK(near(one("r=theta").curve->parametric->to, 12 * std::numbers::pi), "polar range");
    for (const char* bad : {"x", "q", "2", "1/0", "(1,2)", "1+"}) {
        const Analysis b = withBounds("(t,t)", bad, "");
        CHECK(b.kind == Kind::Error && b.parameter == "t", "range from %s", bad);
    }
    const Input ranged[] = {{"(t,b)", {"", "2b"}}, {"b=3", {}}, {"t_1=1", {}}};
    CHECK(analyze(ranged)[0].curve && analyze(ranged)[0].curve->parametric->to == 6, "range from variable");
    CHECK(describe(analyze(std::vector<std::string>{"(t,1)", "t=2"})[0]) == "points", "t defined");

    // Definitions work in any order and combine.
    const std::vector<std::string> lines{"y=f(a_1)+g(x,2)", "f(x)=x^2", "g(u,v)=u v+x", "a_1=3", "(a_1,f(2))"};
    const auto r = analyze(lines);
    CHECK(programOf(r[0]) && near((*programOf(r[0]))(5, 0), 24), "definitions: %s", r[0].error.c_str());
    CHECK(r[4].points.size() == 1 && r[4].points[0].x.value == 3 && r[4].points[0].y.value == 4, "point from definitions");

    const auto twice = analyze(std::vector<std::string>{"a=1", "a=2", "y=a"});
    for (const auto& a : twice) CHECK(a.kind == Kind::Error, "duplicate definitions");

    // Points know which text or variable to change when they're moved.
    const std::string text = " ( -1.5 , a),(2+1,(4)), (-(3), pi)";
    const auto moved = analyze(std::vector<std::string>{text, "a=2"})[0].points;
    CHECK(moved.size() == 3, "movable points");
    if (moved.size() == 3) {
        auto literal = [&](const Coordinate& c) { return text.substr(c.begin, c.end - c.begin); };
        CHECK(literal(moved[0].x) == "-1.5", "literal '%s'", literal(moved[0].x).c_str());
        CHECK(moved[0].y.variable == "a" && !moved[0].y.isLiteral(), "variable coordinate");
        CHECK(!moved[1].x.isLiteral() && literal(moved[1].y) == "4", "computed coordinate");
        CHECK(!moved[2].x.isLiteral() && moved[2].y.variable.empty(), "fixed coordinates");
    }
    CHECK(one("y=b x").missing == "b" && one("y=1+").missing.empty(), "missing variable");

    // Would take 2^25 steps without sharing.
    std::vector<std::string> chain{"f_0(x)=x"};
    for (int i = 1; i <= 25; ++i) {
        const std::string prev = "f_" + std::to_string(i - 1) + "(x)";
        chain.push_back("f_" + std::to_string(i) + "(x)=" + prev + "+" + prev);
    }
    const auto c = analyze(chain).back();
    CHECK(programOf(c) && (*programOf(c))(1, 0) == std::exp2(25), "shared expansion");

    // Blocks agree with single evaluation.
    const Analysis block = one("x^3-2y x+sin(x y)={x<0:-x,x}/3");
    const Program* p = programOf(block);
    std::vector<double> xs(1000), ys(1000), out(1000);
    for (int i = 0; i < 1000; ++i) xs[i] = i * 0.01 - 5, ys[i] = 3 - i * 0.007;
    p->eval(xs.data(), ys.data(), out.data(), 1000);
    bool same = true;
    for (int i = 0; i < 1000; ++i) same &= out[i] == (*p)(xs[i], ys[i]);
    CHECK(same, "block evaluation");
}

// Points as values: arithmetic, functions, and curves made from them.
static void testPoints() {
    const std::string defs[] = {"A=(1,2)", "B=(4,-2)", "C=(5,5)", "k=3", "f(t)=A+t(B-A)",
                                "g(P)=P.x^2+P.y", "m(P,Q)=(P+Q)/2", "s(P,n)=n P"};
    auto with = [&](const std::string& line) {
        std::vector<std::string> lines{line};
        lines.insert(lines.end(), std::begin(defs), std::end(defs));
        return analyze(lines);
    };
    for (const auto& a : with("1")) CHECK(a.kind != Kind::Error, "%s", a.error.c_str());
    auto number = [&](const char* s, double expected) {
        const Analysis a = with(s)[0];
        CHECK(a.kind == Kind::Value && near(a.value, expected), "%s = %g, expected %g %s", s,
              a.value, expected, a.error.c_str());
    };
    number("A.x", 1);
    number("2A.y^2", 8);
    number("(A+B).x", 5);
    number("A.x B.x", 4);
    number("(3,4).y", 4);
    number("distance(A,B)", 5);
    number("|A-B|", 5);
    number("distance(A,B)^2", 25);
    number("g(A)", 3);
    number("g((2,1))+k", 8);
    number("m(A,B).x", 2.5);
    number("f(1/2).y", 0);
    number("{A.x<2:A,B}.y", 2);

    auto point = [&](const char* s, double x, double y) {
        const Analysis a = with(s)[0];
        const bool one = a.kind == Kind::Points && a.points.size() == 1;
        CHECK(one && near(a.points[0].x.value, x) && near(a.points[0].y.value, y),
              "%s isn't (%g, %g) %s", s, x, y, a.error.c_str());
    };
    point("A", 1, 2);
    point("-A", -1, -2);
    point("A+B", 5, 0);
    point("A-B/2", -1, 3);
    point("2A+k B", 14, -2);
    point("(1,2)*3", 3, 6);
    point("D=midpoint(A,B)", 2.5, 0);
    point("D=A{k>1}", 1, 2);
    point("(A.x,B.y)", 1, -2);
    point("f(k)", 10, -10);
    point("m(A,C)", 3, 3.5);
    point("s(A,2)", 2, 4);
    point("{k>5:A,k>2:B}", 4, -2);
    CHECK(with("A,B,A+B{x>4}")[0].points.size() == 1, "a restriction covers the whole list");
    CHECK(with("A,B,A+B")[0].points.size() == 3, "list of named points");
    CHECK(std::isnan(with("D=(1,2){k<1}")[0].points[0].x.value), "hidden definition");

    for (const char* s : {"A+1", "1-A", "A B", "A/B", "1/A", "A^2", "sin(A)", "A!", "k.x", "A.z", "A.", ".x",
                          "(A,1)", "A<B", "y=A", "y<A", "x=A.z", "max(A,B)", "r=A theta", "A,1", "D=D+A",
                          "D=(x,1)", "D=(t,1)", "distance(A)", "midpoint(A)", "{k>1:A,2}", "g(3)", "f(A)", "h(P)=P.x+q",
                          "h(P)=P.x+(1,2)", "h(P)=P+1+A", "(1,2,3)", "A+(x,0)"})
        CHECK(with(s)[0].kind == Kind::Error && !with(s)[0].error.empty(), "%s should be an error", s);
    CHECK(with("h(P)=P.x+q")[0].missing == "q", "missing variable in a point function");
    CHECK(with("(1-t)D+t A")[0].missing == "D", "missing point");
    CHECK(with("t+1")[0].missing == "t", "t is only a parameter in points");

    // Curves
    auto is = [&](const char* s, const char* expected) {
        const Analysis a = with(s)[0];
        CHECK(describe(a) == expected, "%s is '%s', expected '%s' %s", s, describe(a).c_str(),
              expected, a.error.c_str());
    };
    is("(1-t)A+t B", "parametric");
    is("f(t)", "parametric");
    is("h(t)=(t,t^2)", "parametric");
    is("h(u)=(1-u)A+u B", "parametric");
    is("h(P)=2P.x", "definition");
    is("h(P)=P+A", "definition");
    is("h(a)=a+x", "definition");
    is("h(a)=(a,x)", "definition");
    is("h(a,b)=(a,b)", "definition");
    is("y=A.x x+A.y", "y(x)");
    is("|(x,y)-A|<k", "region implicit!");
    is("distance((x,y),A)=distance((x,y),B)", "implicit");
    is("r=A.x+theta", "polar");
    auto trace = [&](const char* s, double t, double x, double y) {
        const Analysis a = with(s)[0];
        const bool ok = a.curve && a.curve->parametric;
        CHECK(ok && near(a.curve->parametric->x(t, 0), x) && near(a.curve->parametric->y(t, 0), y),
              "%s at %g isn't (%g, %g) %s", s, t, x, y, a.error.c_str());
    };
    trace("(1-t)A+tB", 0.5, 2.5, 0);
    trace("f(t)", 0.5, 2.5, 0);
    trace("A+k(cos(t),sin(t))", 0, 4, 2);
    trace("(1-t)^2A+2t(1-t)B+t^2C", 0.5, 3.5, 0.75);
    trace("m(f(t),C)", 1, 4.5, 1.5);
    trace("h(u)=(1-u)A+u B", 1, 4, -2);
    trace("(1-t)A+tB{x>2}", 0.5, 2.5, 0);
    CHECK(std::isnan(with("(1-t)A+tB{x>2}")[0].curve->parametric->x(0.2, 0)), "restricted segment");
    const Input ranged[] = {{"h(u)=(u,u)", {"", "A.x+1"}}, {"A=(4,0)", {}}};
    const Analysis r = analyze(ranged)[0];
    CHECK(r.parameter == "u" && r.curve && r.curve->parametric->to == 5, "range from a point");

    // t as a variable moves a point along the curve instead.
    const auto moving = analyze(std::vector<std::string>{"P=(1-t)A+t B", "A=(0,0)", "B=(2,4)", "t=0.5"});
    CHECK(moving[0].kind == Kind::Points && moving[0].points[0].y.value == 2, "moving point");

    // Named points can be dragged like others.
    const std::string text = "D = ( -1.5, a_1) {a_1>0}";
    const Analysis d = analyze(std::vector<std::string>{text, "a_1=2"})[0];
    CHECK(d.name == "D" && d.points.size() == 1 && d.points[0].y.variable == "a_1" &&
              text.substr(d.points[0].x.begin, d.points[0].x.end - d.points[0].x.begin) == "-1.5",
          "movable definition");
    const Point sum = with("A+B")[0].points[0];
    CHECK(!sum.x.isLiteral() && sum.x.variable.empty(), "computed points don't move");

    // Would take 2^40 steps without sharing.
    std::vector<std::string> chain{"P_0=(1,2)"};
    for (int i = 1; i <= 40; ++i) {
        const std::string prev = "P_{" + std::to_string(i - 1) + "}";
        chain.push_back("P_{" + std::to_string(i) + "}=(" + prev + "+" + prev + ")/2");
    }
    const Analysis last = analyze(chain).back();
    CHECK(last.points.size() == 1 && last.points[0].y.value == 2, "chain of points");
}

static Geometry plotOf(const char* s, const View& v) {
    const Analysis a = one(s);
    CHECK(a.curve, "%s: %s", s, a.error.c_str());
    if (!a.curve) return {};
    return plot(*a.curve, v);
}

static void testPlots() {
    const View v{0, 0, 0.02, 0.02, 1000, 800};
    auto world = [](const Geometry& g, float x, float y) {
        return std::pair(g.originX + x * g.unitsX, g.originY + y * g.unitsY);
    };

    const Geometry circle = plotOf("x^2+y^2=25", v);
    double worst = 0, length = 0;
    for (const Segment& s : circle.segments) {
        const auto [x, y] = world(circle, s.ax, s.ay);
        worst = std::max(worst, std::fabs(std::hypot(x, y) - 5) / 0.02);
        length += std::hypot(s.bx - s.ax, s.by - s.ay) * 0.02;
    }
    CHECK(worst < 0.05, "circle is off by %g px", worst);
    CHECK(std::fabs(length - 10 * std::numbers::pi) < 0.05, "circle length %g", length);

    // Different scales per axis: the same circle, still accurate in pixels.
    const Geometry stretched = plotOf("x^2+y^2=25", {0, 0, 0.02, 0.05, 1000, 800});
    worst = 0;
    for (const Segment& s : stretched.segments) {
        const auto [x, y] = world(stretched, s.ax, s.ay);
        worst = std::max(worst, std::fabs(std::hypot(x, y) - 5) / 0.02);
    }
    CHECK(!stretched.segments.empty() && worst < 0.05, "stretched circle is off by %g px", worst);
    const Geometry parabola = plotOf("x^2", {0, 0, 0.01, 0.5, 1000, 800});
    worst = 0;
    for (const Segment& s : parabola.segments) {
        const auto [x, y] = world(parabola, s.bx, s.by);
        worst = std::max(worst, std::fabs(y - x * x) / 0.5);
    }
    CHECK(!parabola.segments.empty() && worst < 0.05, "stretched parabola is off by %g px", worst);

    // Dashes need curves in order: one unbroken run each for these.
    for (const char* s : {"x^2+y^2=25", "x^2", "x=y^2"}) {
        int runs = 0;
        for (const Segment& e : plotOf(s, v).segments) runs += e.start == 0;
        CHECK(runs == 1, "%s is in %d pieces", s, runs);
    }

    // No vertical connections across poles and jumps.
    for (const char* s : {"tan(x)", "floor(x)", "1/x", "sign(x)", "y(x-0.013)=1", "tan(x)=y+0y", "floor(x)=y+0y"}) {
        int crossing = 0;
        const Geometry g = plotOf(s, v);
        CHECK(!g.segments.empty(), "%s is empty", s);
        for (const Segment& e : g.segments) crossing += std::fabs(e.by - e.ay) > 200;
        CHECK(crossing == 0, "%s has %d false connections", s, crossing);
    }

    // Steep but continuous curves stay connected; sqrt reaches its endpoint.
    double lo = 1e9, hi = -1e9;
    for (const Segment& s : plotOf("arctan(1000000x)", v).segments)
        if (std::fabs(s.bx - s.ax) < 1) lo = std::min({lo, double(s.ay), double(s.by)}), hi = std::max({hi, double(s.ay), double(s.by)});
    CHECK(hi - lo > 100, "steep curve is broken (%g..%g)", lo, hi);
    const Geometry root = plotOf("sqrt(x-0.0137)", v);
    double lowest = 1e9;
    for (const Segment& s : root.segments) lowest = std::min({lowest, double(s.ay), double(s.by)});
    CHECK(lowest < 0.05, "sqrt starts %g px above the axis", lowest);

    // Deep zoom keeps precision.
    const View deep{1, 1, 1e-11, 1e-11, 1000, 800};
    const Geometry d = plotOf("x^2", deep);
    worst = 0;
    for (const Segment& s : d.segments) {
        const double x = d.originX - 1 + s.ax * d.unitsX;
        const double y = d.originY - 1 + s.ay * d.unitsY;
        worst = std::max(worst, std::fabs(y - (2 * x + x * x)) / 1e-11);
    }
    CHECK(!d.segments.empty() && worst < 0.1, "deep zoom is off by %g px", worst);
}

// Area in world units, and the triangles' largest distance outside `inside`.
static double area(const Geometry& g) {
    double sum = 0;
    for (std::size_t i = 0; i + 2 < g.triangles.size(); i += 3) {
        const Vertex a = g.triangles[i], b = g.triangles[i + 1], c = g.triangles[i + 2];
        const double twice = double(b.x - a.x) * (c.y - a.y) - double(c.x - a.x) * (b.y - a.y);
        CHECK(twice >= -1e-2, "triangle is backwards (%g)", twice);
        sum += twice / 2;
    }
    return sum * g.unitsX * g.unitsY;
}

static void testRegions() {
    const double pi = std::numbers::pi;
    const View v{0.3, -0.2, 0.02, 0.02, 1000, 800};
    auto covers = [&](const char* s, double expected) {
        const double a = area(plotOf(s, v));
        CHECK(std::fabs(a - expected) < 0.02, "%s covers %.4f, expected %.4f", s, a, expected);
    };
    covers("x^2+y^2<=25", 25 * pi);
    covers("1<x^2+y^2<4", 3 * pi);
    covers("x^2+y^2<25{x>0}", 12.5 * pi);
    covers("x^2+y^2<25{x>0}{y>0}", 6.25 * pi);
    covers("x^2<y<4", 32.0 / 3);
    covers("|x|+|y|<3", 18);
    covers("0<y<sqrt(x){x<4}", 16.0 / 3);
    covers("x y>1{0<x<3}{0<y<3}", 9 - 1 - std::log(9.0));

    // Edges only appear where the other conditions hold.
    auto extent = [&](const Geometry& g) {
        Segment e{1e9f, 1e9f, -1e9f, -1e9f};
        for (const Segment& s : g.segments) {
            e.ax = std::min({e.ax, s.ax, s.bx}), e.bx = std::max({e.bx, s.ax, s.bx});
            e.ay = std::min({e.ay, s.ay, s.by}), e.by = std::max({e.by, s.ay, s.by});
        }
        return std::array{g.originX + e.ax * g.unitsX, g.originX + e.bx * g.unitsX,
                          g.originY + e.ay * g.unitsY, g.originY + e.by * g.unitsY};
    };
    auto spans = [&](const char* s, std::array<double, 4> expected) {
        const auto e = extent(plotOf(s, v));
        bool ok = true;
        for (int i = 0; i < 4; ++i) ok &= std::fabs(e[i] - expected[i]) < 0.005;
        CHECK(ok, "%s spans x %.4f..%.4f, y %.4f..%.4f", s, e[0], e[1], e[2], e[3]);
    };
    spans("x^2<y<4", {-2, 2, 0, 4});
    spans("x^2+y^2=25{x>3}", {3, 5, -4, 4});
    spans("x^2+y^2=25{x>3}{y>0}", {3, 5, 0, 4});
    spans("y=x^2{y<4}", {-2, 2, 0, 4});
    spans("y=x{1<x<2.5}", {1, 2.5, 1, 2.5});
    spans("(3cos(2pi t),2sin(2pi t))", {-3, 3, -2, 2});
    spans("(t,t^2){t>0.5}", {0.5, 1, 0.25, 1});
    spans("r=2+0theta", {-2, 2, -2, 2});
    spans("r=2{0<θ<pi}", {-2, 2, 0, 2});
    spans("r=2+0theta{x>0}", {0, 2, -2, 2});
    spans("(floor(3t),t)", {0, 3, 0, 1});

    const Geometry mixed = plotOf("x^2<y<=4", v);
    bool any[2] = {};
    for (const Segment& s : mixed.segments) any[s.dashed != 0] = true;
    CHECK(any[0] && any[1], "strict and inclusive edges");

    // Each curve is traced once, however long the range.
    auto length = [&](const char* s) {
        double sum = 0;
        for (const Segment& e : plotOf(s, v).segments) sum += std::hypot(e.bx - e.ax, e.by - e.ay) * 0.02;
        return sum;
    };
    CHECK(std::fabs(length("r=2+0theta") - 4 * pi) < 0.01, "circle length %g", length("r=2+0theta"));
    CHECK(std::fabs(length("r=2(1+cos(theta))") - 16) < 0.01, "cardioid length %g", length("r=2(1+cos(theta))"));
    CHECK(std::fabs(length("r=4cos(theta)") - 4 * pi) < 0.01, "offset circle length %g", length("r=4cos(theta)"));
    CHECK(length("r=0.1theta") > 60, "spiral isn't shortened (%g)", length("r=0.1theta"));
    for (const Segment& s : plotOf("(floor(3t),t)", v).segments)
        CHECK(std::fabs(s.bx - s.ax) < 1, "parametric jump is connected");

    const Geometry circle = plotOf("x^2+y^2=25", v);
    const auto hit = nearestOnLine(circle, 3.05, 4.05, 12);
    CHECK(hit && std::fabs(std::hypot(hit->x, hit->y) - 5) < 0.001, "nearest point");
    CHECK(!nearestOnLine(circle, 0, 0, 12), "nothing near the center");

    // Parametric curves also tell the parameter, including where they're cut off.
    CHECK(circle.parameters.empty(), "implicit curves have no parameter");
    for (const auto& [s, x, y, t] : {std::tuple("(5t,20t^2)", 2.5, 5.0, 0.5),
                                     std::tuple("(3cos(2pi t),3sin(2pi t))", 0.0, 3.0, 0.25),
                                     std::tuple("(5t,20t^2){t>0.3}", 2.0, 3.2, 0.4)}) {
        const Geometry g = plotOf(s, v);
        const auto p = nearestOnLine(g, x, y, 12);
        CHECK(g.parameters.size() == g.segments.size(), "%s: a parameter for each segment", s);
        CHECK(p && std::fabs(p->t - t) < 1e-3 && p->tUnits > 0 && p->tUnits < 0.01, "%s: t = %g", s,
              p ? p->t : NAN);
    }
}

static void testHistory() {
    auto row = [](int id, const char* text) {
        History::Entry e{id, {}};
        e.data.input.text = text;
        return e;
    };
    auto text = [](const History::State& s) {
        std::string all;
        for (const auto& e : s) all += std::to_string(e.id) + e.data.input.text + " ";
        return all;
    };
    History h;
    h.reset({row(0, "x")});
    CHECK(!h.canUndo() && !h.canRedo(), "new history");
    h.record({row(0, "x")}, 1);
    CHECK(!h.canUndo(), "nothing changed");
    h.record({row(0, "x"), row(1, "")}, 1);  // added
    h.record({row(0, "x"), row(1, "a")}, 1); // typing is separate from adding
    h.record({row(0, "x"), row(1, "ab")}, 1);
    h.record({row(0, "x"), row(1, "abc")}, 2);
    h.record({row(1, "abc")}, 2); // deleted
    CHECK(text(h.undo()) == "0x 1abc ", "undo deleting");
    CHECK(text(h.undo()) == "0x 1ab ", "undo typing");
    CHECK(text(h.undo()) == "0x 1 ", "typing together is one step");
    CHECK(text(h.redo()) == "0x 1ab ", "redo");
    CHECK(text(h.undo()) == "0x 1 " && text(h.undo()) == "0x " && !h.canUndo(), "undo adding");
    for (int i = 0; i < 4; ++i) h.redo();
    CHECK(!h.canRedo(), "redo everything");
    h.undo();
    h.record({row(0, "y"), row(1, "abc")}, 2);
    CHECK(!h.canRedo() && text(h.undo()) == "0x 1abc ", "a change replaces what was undone");
    h.record({row(0, "xx"), row(1, "abc")}, 5);
    h.record({row(0, "x"), row(1, "abc")}, 5);
    CHECK(text(h.undo()) == "0x 1ab ", "changing back isn't a step");

    h.reset({row(0, "a = 1")});
    h.record({row(0, "a = 1"), row(1, "")}, 1);
    h.amend(0, "a = 1", "a = 2");
    h.record({row(0, "a = 2"), row(1, "")}, 1);
    CHECK(text(h.undo()) == "0a = 2 " && !h.canUndo(), "playing sliders aren't undone");
    for (int i = 0; i < 1000; ++i) h.record({row(0, std::to_string(i).c_str())}, 10 + i);
    int steps = 0;
    for (; h.canUndo(); h.undo()) ++steps;
    CHECK(steps == 200, "%d steps kept", steps);
}

static void testDocuments() {
    Document d;
    d.view = Document::View{1.0 / 3, -2e-9, 0.02, 1e5};
    d.showMinorGrid = false;
    d.file = "/tmp/a b\\c\nd.desmic";
    RowData r;
    r.input = {" y = \\x {x<1} ", {"-pi", "2 pi"}};
    r.style = {{0.1f, 0.2f, 1 / 3.f}, 0.5f, 7, LineStyle::Dotted, 0.75f, 20, PointStyle::Cross, true, "p  q"};
    r.visible = false;
    d.rows.push_back(r);
    d.rows.emplace_back();
    d.rows.emplace_back().input.text = "a = 2";
    Slider& slider = d.rows.back().slider;
    slider.text[0] = "0", slider.text[1] = "2 pi", slider.text[2] = "";
    CHECK(!slider.applyText() && near(slider.max, 2 * std::numbers::pi), "slider bounds");

    std::string error;
    const std::string text = writeDocument(d);
    const auto back = readDocument(text, error);
    CHECK(back && writeDocument(*back) == text, "document changed:\n%s", text.c_str());
    if (!back) return;
    CHECK(back->file == d.file && back->view->cx == 1.0 / 3 && back->view->unitsY == 1e5, "document settings");
    CHECK(back->rows.size() == 3 && back->rows[0].input.text == r.input.text, "row text");
    CHECK(back->rows[0].style.color == r.style.color && back->rows[0].style.labelText == "p  q", "row style");
    CHECK(back->rows[2].slider.max == slider.max && back->rows[2].slider.custom, "saved slider");

    for (const char* bad : {"", "\n", "hello", "desmic", "desmic x", "PNG\r\n", "desmic 2\nrow x"}) {
        error.clear();
        CHECK(!readDocument(bad, error) && !error.empty(), "should reject '%s'", bad);
    }
    const auto odd = readDocument("desmic 1\r\nview 0 0 -1 nan\r\nwhat 3\r\nrow x\r\n color 5 x\r\n width 999\r\n"
                                  " slider-min 5\r\n slider-max 1\r\n line zigzag\r\n color 2 0 0", error);
    CHECK(odd && !odd->view && odd->rows.size() == 1, "tolerant reading");
    if (odd && odd->rows.size() == 1) {
        const RowData& o = odd->rows[0];
        CHECK(o.input.text == "x" && o.style.lineWidth == 12 && o.style.color[0] == 1, "damaged row");
        CHECK(!o.slider.custom && o.slider.max == 10, "impossible slider");
    }
}

static void benchmark() {
    const View v{0, 0, 0.01, 0.01, 2560, 1440};
    std::puts("Plot times at 2560x1440 (one thread):");
    for (const char* s : {"x^2", "sin(x)", "tan(x)", "sin(1/x)", "sin(1000x)", "x^2+y^2=25",
                          "sin(x)+cos(y)=0.5", "sin(x y)=cos(x)+y/3",
                          "y<sin(x)", "x^2+y^2<25", "sin(x y)>0.2", "(cos(20t),sin(31t))", "r=5sin(7theta/3)",
                          "r=theta"}) {
        const Analysis a = one(s);
        double best = 1e9;
        std::size_t n = 0;
        for (int i = 0; i < 10; ++i) {
            const auto t = std::chrono::steady_clock::now();
            { const Geometry g = plot(*a.curve, v); n = g.segments.size() + g.triangles.size() / 3; }
            best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count());
        }
        std::printf("  %-22s %7.2f ms  %zu primitives\n", s, best, n);
    }
}

int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "--bench") return benchmark(), 0;
    testExpressions();
    testPoints();
    testPlots();
    testRegions();
    testDocuments();
    testHistory();
    std::printf(failures ? "%d checks failed\n" : "All checks passed\n", failures);
    return failures != 0;
}
