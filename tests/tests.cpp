#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <numbers>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "camera.h"
#include "catalog.h"
#include "curve_parts.h"
#include "document.h"
#include "folders.h"
#include "formula_edit.h"
#include "graphs.h"
#include "history.h"
#include "intersections.h"
#include "plot.h"
#include "packed.h"
#include "parallel.h"
#include "parser.h"
#include "plot_cache.h"
#include "plotter.h"
#include "program.h"
#include "ranges.h"
#include "surface.h"
#include "trace.h"
#include "vector_math.h"

#if defined(__linux__)
#include <unistd.h>
#endif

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
// Without the shortcuts that the advanced settings can turn off.
static Analysis unsimplified(const std::string& s) {
    const Input in[] = {{s, {}, {}}};
    return analyze(in, false, false)[0];
}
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
        if (!a.curve->parametric.empty()) return a.parameter == "θ" ? "polar" : "parametric";
        std::string s = !a.curve->regions.empty() ? "region" : "";
        for (const Boundary& b : a.curve->boundaries) {
            s += b.type == Boundary::YofX ? " y(x)" : b.type == Boundary::XofY ? " x(y)" : " implicit";
            if (b.strict) s += "!";
        }
        return s.substr(s.starts_with(" "));
    }
    const char* names[] = {"empty", "error", "definition", "variable", "value", "curve", "points", "color",
                           "summary", "action", "folder", "regression", "note"};
    static_assert(std::size(names) == int(Kind::Note) + 1);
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
    value("root(3,-8)", -2);
    value("root(5,-32)", -2);
    value("root(2,9)", 3);
    value("root(4,81)", 3);
    value("root(-2,4)", 0.5);
    value("root(1/2,3)", 9);
    value("2root(1+2,27)^2", 18);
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
    at("root(3,x)", -27, -3);
    at("root(5,x)", -32, -2);
    at("root(4,x)", -1, NAN);
    at("root(x,16)", 4, 2);
    at("d/dx root(4,x)", 16, 1.0 / 32);
    at("d/dx root(3,x)", -8, 1.0 / 12);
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
                          "(1,x)", "1+(1,2)", "[1,2", "[1,2]]", "[1...]", "[[1],2]", "[1,(1,2)]", "2[", "[1,2][", "[x...3]", "[1...10^9]", "sum n", "sum_{n=1} n", "int_0^1 x", "int_0^1 t dt dt+", "d/dx", "f'(x)", "1~2", "y~2", "y_1~", "a~b~c", "[n for n=3]", "x<", "<x", "1<2", "1<x>2", "x=y<2", "x^2 {3}", "{x}", "{x>0", "x}", "x>0}", "(t,x)", "(t,t),(1,t)", "r=theta x", "y=theta", "y<x {x>q}", "#", "|x", "f(x,x)=x", "x+y", "a_", "é"})
        error(s);
    error(std::string(100000, '(').c_str());
    error(("1" + std::string(100000, '+')).c_str());
    one("0" + [] { std::string s; for (int i = 0; i < 20000; ++i) s += "+x"; return s; }());

    for (const char* s : {"root(,x)", "root(3,)", "root(,)", "1+sqrt(1+(x,))"})
        CHECK(one(s).error == "Expression is incomplete", "'%s' is incomplete: %s", s, one(s).error.c_str());
    for (const char* s : {"root(3)", "root 3", "root(1,2,3)"})
        CHECK(one(s).error == "Write roots like root(3, x)", "'%s' isn't a root: %s", s, one(s).error.c_str());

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
    CHECK(withBounds("(t,t)", "", "").curve->parametric[0].to == 1, "default range");
    CHECK(near(withBounds("r=theta", "-pi", "").curve->parametric[0].from, -std::numbers::pi), "typed range");
    CHECK(near(one("r=theta").curve->parametric[0].to, 12 * std::numbers::pi), "polar range");
    for (const char* bad : {"x", "q", "2", "1/0", "(1,2)", "1+"}) {
        const Analysis b = withBounds("(t,t)", bad, "");
        CHECK(b.kind == Kind::Error && b.parameter == "t", "range from %s", bad);
    }
    const Input ranged[] = {{"(t,b)", {"", "2b"}}, {"b=3", {}}, {"t_1=1", {}}};
    CHECK(analyze(ranged)[0].curve && analyze(ranged)[0].curve->parametric[0].to == 6, "range from variable");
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
        const bool ok = a.curve && !a.curve->parametric.empty();
        CHECK(ok && near(a.curve->parametric[0].x(t, 0), x) && near(a.curve->parametric[0].y(t, 0), y),
              "%s at %g isn't (%g, %g) %s", s, t, x, y, a.error.c_str());
    };
    trace("(1-t)A+tB", 0.5, 2.5, 0);
    trace("f(t)", 0.5, 2.5, 0);
    trace("A+k(cos(t),sin(t))", 0, 4, 2);
    trace("(1-t)^2A+2t(1-t)B+t^2C", 0.5, 3.5, 0.75);
    trace("m(f(t),C)", 1, 4.5, 1.5);
    trace("h(u)=(1-u)A+u B", 1, 4, -2);
    trace("(1-t)A+tB{x>2}", 0.5, 2.5, 0);
    CHECK(std::isnan(with("(1-t)A+tB{x>2}")[0].curve->parametric[0].x(0.2, 0)), "restricted segment");
    const Input ranged[] = {{"h(u)=(u,u)", {"", "A.x+1"}}, {"A=(4,0)", {}}};
    const Analysis r = analyze(ranged)[0];
    CHECK(r.parameter == "u" && r.curve && r.curve->parametric[0].to == 5, "range from a point");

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

// ------------------------------------------------------------ lists

static void list(const char* s, std::vector<double> expected) {
    const Analysis a = one(s);
    bool same = a.isList && a.values.size() == expected.size();
    for (std::size_t i = 0; same && i < expected.size(); ++i)
        same = std::isnan(expected[i]) ? std::isnan(a.values[i]) : near(a.values[i], expected[i]);
    std::string got;
    for (double v : a.values) got += " " + std::to_string(v);
    CHECK(same, "%s = [%s ] %s", s, got.c_str(), a.error.c_str());
}

static void testLists() {
    list("[1,2,3]", {1, 2, 3});
    list("[]", {});
    list("[1...5]", {1, 2, 3, 4, 5});
    list("[1,3...9]", {1, 3, 5, 7, 9});
    list("[1, 2, ..., 5]", {1, 2, 3, 4, 5});
    list("[0,0.1...0.3]", {0, 0.1, 0.2, 0.3});
    list("[5...2]", {5, 4, 3, 2});
    list("[1,2,3]^2+1", {2, 5, 10});
    list("[1,2,3]+[10,20]", {11, 22});
    list("2[1,2]", {2, 4});
    list("sqrt([4,9])", {2, 3});
    list("root([2,4],16)", {4, 2});
    list("{[1,2,3]>1:5,0}", {0, 5, 5});
    list("[5,6,7][[3,1]]", {7, 5});
    list("[5,6,7][2...]", {6, 7});
    list("[5,6,7][1...2]", {5, 6});
    list("[5,6,7,8][[5,6,7,8]>6]", {7, 8});
    list("[n^2 for n=[1...4]]", {1, 4, 9, 16});
    list("[a+10b for a=[1,2],b=[3,4]]", {31, 32, 41, 42});
    list("sort([3,1,2])", {1, 2, 3});
    list("sort([10,20,30],[3,1,2])", {20, 30, 10});
    list("unique([1,2,1,3])", {1, 2, 3});
    list("join([1,2],3,[4])", {1, 2, 3, 4});
    list("repeat([1,2],2)", {1, 2, 1, 2});
    list("[(1,2),(3,4)].x", {1, 3});
    list("max([1,5],3)", {3, 5});
    list("[2,4].sort", {2, 4});
    value("[5,6,7][2]", 6);
    value("length([5,6,7])", 3);
    value("[5,6,7].length", 3);
    value("total([1...100])", 5050);
    value("[1,2,3].total", 6);
    value("mean([1,2,6])", 3);
    value("mean(1,2,6)", 3);
    value("median([3,1,2])", 2);
    value("median([1,2,3,4])", 2.5);
    value("quantile([1,2,3,4,5],0.25)", 2);
    value("stdev([2,4,4,4,5,5,7,9])", std::sqrt(32.0 / 7));
    value("stdevp([2,4,4,4,5,5,7,9])", 2);
    value("var([1,2,3])", 1);
    value("mad([1,2,3,6])", 1.5);
    value("max([1,5,3])", 5);
    value("min([1,5,3])", 1);
    value("corr([1,2,3],[2,4,6])", 1);
    value("cov([1,2,3],[2,4,6])", 2);
    value("gcd(12,18)", 6);
    value("lcm(4,6)", 12);
    value("nCr(5,2)", 10);
    value("nCr(60,30)", 118264581564861424.0);
    value("nPr(5,2)", 20);
    value("|[(3,4),(0,0)]|.max", 5);
    value("(a^2 with a=3)", 9);
    value("length([])", 0);
    CHECK(std::isnan(one("[1,2][5]").value) && std::isnan(one("mean([])").value), "missing items");
    at("[1,2,3][x]", 2, 2);
    at("[1,2,3][x]", 2.7, 2);
    at("total([1,2]x)", 3, 9);
    at("mean([x,3])", 5, 4);

    auto lines = [](std::vector<std::string> l) { return analyze(l); };
    const auto r = lines({"y=L x", "L=[1,2,3]", "f(l)=l.total+l[1]", "f(L)", "(L,L^2)", "P=[(1,2),(3,4)]", "P+(1,0)",
                          "y<L", "r=L+0theta", "(L t,t)", "x^2+y^2=L^2", "y=x^2{x>L}", "g(v)=v^2", "g(L)", "h(n)=[1...n]", "h(3)"});
    for (std::size_t i = 0; i < r.size(); ++i) CHECK(r[i].kind != Kind::Error, "line %zu: %s", i, r[i].error.c_str());
    CHECK(r[0].curve && r[0].curve->boundaries.size() == 3 && r[0].curve->boundaries[2].function(2, 0) == 6, "family of lines");
    CHECK(r[1].isList && r[1].name == "L" && !r[1].slider, "list variable");
    CHECK(r[3].value == 7, "function of a list");
    CHECK(r[4].points.size() == 3 && r[4].points[2].y.value == 9, "points from lists");
    CHECK(r[5].points.size() == 2 && r[5].points[1].x.isLiteral(), "points in a list can be moved");
    CHECK(r[6].points.size() == 2 && r[6].points[0].x.value == 2 && !r[6].points[0].x.isLiteral(), "moved list");
    CHECK(r[7].curve && r[7].curve->regions.size() == 3, "family of regions");
    CHECK(r[8].curve && r[8].curve->parametric.size() == 3, "family of polar curves");
    CHECK(r[9].curve && r[9].curve->parametric.size() == 3, "family of parametric curves");
    CHECK(r[10].curve && r[10].curve->boundaries.size() == 3, "family of circles");
    CHECK(r[11].curve && std::isnan(r[11].curve->boundaries[2].function(2.5, 0)) && r[11].curve->boundaries[1].function(2.5, 0) == 6.25, "family of restrictions");
    CHECK(r[13].values == std::vector<double>({1, 4, 9}), "function of numbers takes lists");
    CHECK(r[14].kind == Kind::Definition && r[15].values.size() == 3, "list of variable size");
    const auto big = lines({"L=[1...10000]", "total(L^2)", "y=total(sin(x L[1...300]))"});
    CHECK(near(big[1].value, 333383335000.0) && big[2].curve, "big lists %s", big[2].error.c_str());
    CHECK(lines({"\"a note = [("})[0].kind == Kind::Note, "note");
}

// ------------------------------------------------------------ calculus

static void testCalculus() {
    const double pi = std::numbers::pi;
    value("sum_{n=1}^{10} n^2", 385);
    value("sum_{n=1}^10 n", 55);
    value("sum_{n=1}^{3} n+1", 7);
    value("sum_{n=1}^{100000} 1/n^2", 1.6449240668982262);
    value("sum_{n=5}^{4} n", 0);
    value("prod_{n=1}^{5} n", 120);
    value("prod_{k=1}^{100} (1+1/k)", 101);
    value("∑_{i=1}^{3} ∑_{j=1}^{i} j", 10);
    value("sum_{i=1}^{100} sum_{j=1}^{i} j", 171700);
    value("total([sum_{n=1}^{k} n for k=[1...3]])", 10);
    CHECK(one("sum_{n=1}^{3} (n,1)").points.size() == 1, "sum of points");
    at("sum_{n=1}^{x} n", 4, 10);
    at("sum_{n=1}^{x} n", 4.5, 10);
    at("sum_{n=0}^{60} x^n/n!", 1.5, std::exp(1.5));
    at("prod_{n=1}^{3} (x-n)", 5, 24);

    auto close = [](const char* s, double expected) {
        const Analysis a = one(s);
        CHECK(a.kind == Kind::Value && std::fabs(a.value - expected) <= 1e-8 * std::max(1.0, std::fabs(expected)),
              "%s = %.15g, expected %.15g %s", s, a.value, expected, a.error.c_str());
    };
    close("int_0^1 x^2 dx", 1.0 / 3);
    close("int_{0}^{pi} sin(t) dt", 2);
    close("int_1^0 x dx", -0.5);
    close("∫_0^1 x+1 dx", 1.5);
    close("2 int_0^1 x dx + 1", 2);
    close("int_{-infty}^{infty} e^(-x^2) dx", std::sqrt(pi));
    close("int_0^∞ e^(-x) dx", 1);
    close("int_{-∞}^0 e^x dx", 1);
    close("int_0^1 1/sqrt(x) dx", 2);
    close("int_{-1}^1 sin(x)/x dx", 1.8921661407343660);
    close("int_0^100 sin(x)^2 dx", 50 - std::sin(200.0) / 4);
    close("int_0^1 int_0^y x y dx dy", 0.125);
    close("int_0^10 |x-pi| dx", (pi * pi + (10 - pi) * (10 - pi)) / 2);
    close("int_{-1}^{1} e^(-1000x^2) dx", std::sqrt(pi / 1000));
    close("int_0^100 sin(t^2) dt", 0.6314179218669337); // from its asymptotic series
    close("int_0^1 x^(-0.9) dx", 10);
    close("int_0^1 ln(x) dx", -1);
    close("int_0^10 floor(x) dx", 45);
    CHECK(std::isnan(one("int_0^infty 1/(1+x) dx").value) && std::isnan(one("int_0^1 1/x^2 dx").value), "divergent integrals");
    CHECK(std::isnan(one("int_0^1 1/x dx").value), "integral that doesn't converge");
    CHECK(std::isnan(one("int_{-1}^1 sqrt(x) dx").value), "integral of something undefined");
    CHECK(std::fabs((*programOf(one("int_0^x cos(t) dt")))(1.2, 0) - std::sin(1.2)) < 1e-10, "integral with a variable limit");
    CHECK(std::fabs((*programOf(one("int_0^1 x t dt")))(3, 0) - 1.5) < 1e-10, "integral with x inside");

    // Integrals with a formula, against the antiderivatives written out
    auto graph = [](const char* s, double x, double y, double expected) {
        for (const Analysis& a : {one(s), unsimplified(s)}) {
            const Program* p = programOf(a);
            CHECK(p, "%s: %s", s, a.error.c_str());
            if (!p) return;
            const double v = (*p)(x, y);
            CHECK(std::isnan(expected) ? !std::isfinite(v) : near(v, expected), "%s at (%g, %g) = %.17g, expected %.17g", s, x, y, v, expected);
        }
    };
    const char* growth = "int_0^1 e^(t x y) dt=0";
    graph(growth, 2, 1.5, std::expm1(3.0) / 3);
    graph(growth, 0, 5, 1); // where the formula is 0/0
    graph(growth, 1e-9, 1, 1 + 0.5e-9);
    graph(growth, -100, 100, 1e-4);
    graph("int_{-1000}^x e^t dt", 1, 0, std::exp(1.0));
    graph("int_0^x t e^(-t) dt", 2, 0, 1 - 3 * std::exp(-2.0));
    graph("int_0^x t e^(-t) dt", 1e-4, 0, 0.5e-8 - 1e-12 / 3 + 1e-16 / 8);
    graph("int_0^1 2^(x t) dt", 3, 0, 7 / (3 * std::log(2.0)));
    graph("int_0^1 (e^(x t)+1)^2 dt", 1, 0, std::expm1(2.0) / 2 + 2 * std::expm1(1.0) + 1);
    graph("int_0^infty t^2 e^(-x t) dt", 2, 0, 0.25);
    graph("int_0^infty t^2 e^(-x t) dt", -2, 0, kNaN);
    graph("int_{-infty}^x e^(t/2) dt", 2, 0, 2 * std::exp(1.0));
    graph("int_0^1 cos(x t+y) dt=0", 3, 1, (std::sin(4.0) - std::sin(1.0)) / 3);
    graph("int_0^1 cos(x t+y) dt=0", 0, 1, std::cos(1.0));
    graph("int_0^1 t sin(x t) dt", 4, 0, std::sin(4.0) / 16 - std::cos(4.0) / 4);
    graph("int_0^1 t sin(x t) dt", 1e-3, 0, 1e-3 / 3 - 1e-9 / 30);
    graph("int_0^x sin(t)^2 dt", 5, 0, 2.5 - std::sin(10.0) / 4);
    graph("int_0^1 sin(2t) cos(x t) dt", 5, 0, (1 - std::cos(7.0)) / 14 - (1 - std::cos(3.0)) / 6);
    graph("int_x^y (t-1)^3 dt=0", 2, 4, 20);
    graph("int_0^1 (x t+1)^20 dt", 1, 0, (std::pow(2.0, 21) - 1) / 21);
    graph("int_x^y 1/t dt=0", -1, -4, std::log(4.0));
    graph("int_x^y 1/t dt=0", -1, 4, kNaN);
    graph("int_0^1 1/(x t+2) dt", 0, 0, 0.5);
    graph("int_x^y 1/t^2 dt=0", 2, 4, 0.25);
    graph("int_x^y 1/t^2 dt=0", -2, 4, kNaN);
    graph("int_0^1 sqrt(x t+y) dt=0", 0, 4, 2);
    graph("int_0^x t/sqrt(t) dt", 4, 0, 16.0 / 3);
    graph("int_0^x 1/sqrt(t) dt", 0, 0, 0);
    graph("int_x^y t^(-1/3) dt=0", -8, 1, -4.5);
    graph("int_0^x int_0^t s e^(-s) ds dt", 1, 0, 3 * std::exp(-1.0) - 1);
    graph("d/dx int_0^1 e^(-x t) dt", 0, 0, -0.5);
    graph("d^2/dx^2 int_0^1 e^(-x t) dt", 0, 0, 1.0 / 3);
    // Those without one, where a factor or term can still be taken out
    graph("int_0^infty x e^(-t^2) dt", 3, 0, 1.5 * std::sqrt(pi));
    graph("int_0^1 x t+y e^(-t^2) dt=0", 4, 2, 2 + std::sqrt(pi) * std::erf(1.0));
    graph("sum_{n=1}^{100} (x n+y)=0", 2, 3, 10400);
    // Refining these evaluates many places at once, which once mixed up x and y.
    for (double x : {30.0, 60.0, 200.0})
        graph("int_0^1 t cos(x t^2)+0y dt=0", x, 3, std::sin(x) / (2 * x));

    // Points evaluated together continue from each other, in whatever order they are.
    auto together = [](const char* s, auto expected) {
        std::vector<double> x, v(300);
        for (int i = 0; i < 300; ++i) x.push_back(i == 7 ? kNaN : i == 9 ? x[8] : (i * 137 % 300 - 100) * 0.031);
        for (const Analysis& a : {one(s), unsimplified(s)}) {
            const Program* p = programOf(a);
            CHECK(p, "%s: %s", s, a.error.c_str());
            if (!p) return;
            p->eval(x.data(), x.data(), v.data(), x.size());
            for (std::size_t i = 0; i < x.size(); ++i) {
                const double e = expected(x[i]);
                CHECK(std::isnan(e) ? std::isnan(v[i]) : near(v[i], e), "%s at %g = %.17g, expected %.17g", s, x[i], v[i], e);
            }
        }
    };
    const double root = std::sqrt(pi) / 2;
    together("int_0^x e^(-t^2) dt", [&](double x) { return root * std::erf(x); });
    together("int_{-infty}^x e^(-t^2) dt", [&](double x) { return root * std::erfc(-x); });
    together("int_x^infty e^(-t^2) dt", [&](double x) { return root * std::erfc(x); });
    together("int_0^x 2t e^(t^2) dt", [&](double x) { return std::expm1(x * x); });
    together("int_1^x ln(t) dt", [&](double x) { return x < 0 ? kNaN : x == 0 ? 1 : x * std::log(x) - x + 1; });
    together("sum_{n=1}^x n^3", [&](double x) {
        const double n = std::max(0.0, std::floor(x + 1e-9));
        return std::isnan(x) ? kNaN : n * n * (n + 1) * (n + 1) / 4;
    });

    // Undefined limits, and nothing to add up
    graph("int_0^{ln(x)} 0 dt", -1, 0, kNaN);
    graph("int_1^infty x dt", 2, 0, kNaN);
    graph("int_1^infty x dt", 0, 0, 0);
    graph("int_0^infty (x+e^(-t)) dt", 0, 0, 1);
    graph("int_{-infty}^infty (x-x e^(-t^2)+y e^(-t^2)) dt=0", 0, 1, std::sqrt(pi));
    graph("int_0^{ln(x)} 0 dt", 2, 0, 0);
    graph("int_{ln(x)}^{ln(x)} t dt", -1, 0, kNaN);
    graph("int_x^x infty dt", 2, 0, 0);
    graph("int_x^x ln(t) dt", -1, 0, 0);
    graph("sum_{n=1}^0 1/x", 0, 0, 0);
    graph("prod_{n=1}^0 x", 3, 0, 1);
    for (const auto way : {&one, &unsimplified}) {
        for (const char* s : {"int_0^{ln(-1)} 0 dt", "int_{ln(-1)}^{ln(-1)} 2 dt", "int_0^2 infty dt", "int_0^2 (t+infty) dt", "int_0^1000 e^t dt"})
            CHECK(way(s).kind == Kind::Value && std::isnan(way(s).value), "%s = %g", s, way(s).value);
        CHECK(way("normaldist(y,1)").error == "A distribution can't depend on y", "a distribution with y");
        for (const char* s : {"sum_{n=1}^0 y", "prod_{n=1}^0 y", "int_0^{cos(y)} 0 dt", "int_3^3 y dt", "0y"})
            CHECK(way(s).error == "Add '=' to make this an equation", "%s: '%s'", s, way(s).error.c_str());
        CHECK(way("floor(int_10^1.5 10 dt)").value == -85 && way("floor(int_{-3}^4 7 dt)").value == 49, "integral of a constant");
    }
    // With whole numbers, floor shows any error.
    for (int n = 0; n <= 8; ++n)
        for (int from = -4; from <= 4; ++from)
            for (int to = -4; to <= 6; ++to) {
                const std::string s = "int_{" + std::to_string(from) + "}^{" + std::to_string(to) + "} " + std::to_string(n + 1) + (n ? "t^" + std::to_string(n) : "") + " dt";
                const double expected = std::pow(to, n + 1) - std::pow(from, n + 1);
                CHECK(one(s).value == expected, "%s = %.17g, expected %g", s.c_str(), one(s).value, expected);
            }
    CHECK(analyze({"f(x)=int_0^x t^2 dt", "floor(f(3))"})[1].value == 9, "floor of an integral in a function");

    // Turning simplification off really does, and is noticed by the plotter.
    auto uses = [](const Analysis& a, Op op) {
        const Program* p = programOf(a);
        return p && std::ranges::any_of(p->code, [op](const Instr& i) { return i.op == op; });
    };
    CHECK(!uses(one(growth), Op::Integral) && uses(unsimplified(growth), Op::Integral), "unsolved integral");
    CHECK(!uses(one("x^(-2)"), Op::Pow) && uses(unsimplified("x^(-2)"), Op::Pow), "power as it's written");
    CHECK(uses(one("e^x"), Op::Exp) && uses(unsimplified("e^x"), Op::Pow) && uses(unsimplified("x^0.5"), Op::Pow), "e^x and x^0.5 as they're written");
    for (const char* s : {growth, "x^(-2)", "int_0^x sin(t^2) dt", "sum_{n=1}^x n^3"})
        CHECK(!(*one(s).curve == *unsimplified(s).curve), "%s is plotted again", s);
    CHECK(near(unsimplified("int_0^1 e^x dx").value, std::numbers::e - 1), "a number without simplification");

    at("x^(-1)", -4, -0.25);
    at("x^(-3)", -2, -0.125);
    at("x^0.5", 9, 3);
    at("x^0.5", -9, kNaN);

    // Derivatives against differences
    for (const char* f : {"x^2", "x^3-2x", "sin(x)", "cos(x)", "tan(x)", "arcsin(x/3)", "arccos(x/3)", "arctan(x)", "sinh(x)",
                          "cosh(x)", "tanh(x)", "arcsinh(x)", "arccosh(x+1)", "arctanh(x/3)", "e^x", "2^x", "x^x", "ln(x)",
                          "log(x)", "log_2(x)", "sqrt(x)", "cbrt(x)", "root(4,x)", "x^(1/3)", "x^(2/3)", "1/x", "x/(1+x^2)", "|x-3|",
                          "x!", "erf(x)", "max(x,x^2)", "min(x,x^2)", "mod(x,3)", "floor(x)", "{x<1:x^2,x^3}", "sec(x)", "coth(x)",
                          "arctan(x,x^2+1)", "sum_{n=1}^{5} x^n", "sum_{n=1}^{60} sin(n x)/n^2", "prod_{n=1}^{50} (1+x/n^2)",
                          "int_0^x sin(t^2) dt", "int_x^{x^2} cos(t x) dt", "int_0^1 t e^(x t) dt", "int_1^x 1/(t+x) dt", "x^(-2)", "d/dx x^4", "[1,2,3][2]x^2", "total([x,x^2])"}) {
        const Analysis a = one(f), d = one("d/dx (" + std::string(f) + ")");
        const Program *p = programOf(a), *q = programOf(d);
        CHECK(p && (q || d.kind == Kind::Value), "%s: %s", f, d.error.c_str());
        if (!p) continue;
        for (double x : {0.7, 1.3, 2.2}) {
            const double h = 1e-5, slope = ((*p)(x + h, 0) - (*p)(x - h, 0)) / (2 * h);
            const double got = q ? (*q)(x, 0) : d.value;
            CHECK(std::fabs(got - slope) < 2e-5 * std::max(1.0, std::fabs(slope)), "d/dx %s at %g = %.9g, expected %.9g", f, x, got, slope);
        }
    }
    at("d^2/dx^2 x^4", 2, 48);
    at("d/dx x^2+1", 3, 7);
    at("3 d/dx x^2", 3, 18);
    at("d/dx d/dx sin(x)", 1, -std::sin(1.0));
    // Undefined where the function is
    at("d/dx {x>0: x^2}", 3, 6);
    at("d/dx {x>0: x^2}", -3, kNaN);
    at("y=d/dx x^2/2", 3, 3);
    const auto r = analyze(std::vector<std::string>{"f(x)=x^3", "f'(2)", "f''(2)", "y=f'(x)", "f'([1,2])", "g(t)=(t^2,t^3)", "g'(2)",
                                                    "d/da a^2", "a=5", "c=f'(1)", "y=f(a)+f'(a)(x-a)", "F(x)=int_0^x f(t) dt", "F(2)", "F'(2)", "d/dy (x y)=y"});
    for (std::size_t i = 0; i < r.size(); ++i) CHECK(r[i].kind != Kind::Error, "line %zu: %s", i, r[i].error.c_str());
    CHECK(r[1].value == 12 && r[2].value == 12, "f'(2) = %g, f''(2) = %g", r[1].value, r[2].value);
    CHECK(programOf(r[3]) && (*programOf(r[3]))(2, 0) == 12, "graph of f'");
    CHECK(r[4].values == std::vector<double>({3, 12}), "f' of a list");
    CHECK(r[6].points.size() == 1 && r[6].points[0].x.value == 4 && r[6].points[0].y.value == 12, "derivative of a point");
    CHECK(r[7].value == 10, "derivative by a slider");
    CHECK(near(r[12].value, 4) && near(r[13].value, 8), "derivative of an integral: %g %g", r[12].value, r[13].value);

    const Input degrees[] = {{"sin(30)", {}, {}}, {"arctan(1)", {}, {}}, {"r=1+0theta", {}, {}}};
    const auto d = analyze(degrees, true);
    CHECK(near(d[0].value, 0.5) && near(d[1].value, 45), "degrees");
    CHECK(d[2].curve && d[2].curve->parametric[0].to == 2160 && near(d[2].curve->parametric[0].y(90, 0), 1), "polar in degrees");
}

// ------------------------------------------------------------ tables and regressions

static void testTables() {
    Input table;
    table.columns = {{"x_1", {"1", "2", "3", "4", ""}}, {"y_1", {"2.1", "-3.9", "k", "", " "}}, {"x_1^2", {}}, {"", {"5"}}};
    std::vector<Input> in{table, {"k=6", {}, {}}, {"mean(y_1[1...2])", {}, {}}, {"x_1", {}, {}}};
    auto r = analyze(in);
    CHECK(r[0].kind == Kind::Points && r[0].points.size() == 7, "table has %zu points %s", r[0].points.size(), r[0].error.c_str());
    if (r[0].points.size() == 7) {
        const Point& p = r[0].points[1];
        CHECK(p.y.value == -3.9 && p.y.column == 1 && p.y.row == 1 && p.x.row == 1, "point from cells");
        CHECK(!r[0].points[2].y.isLiteral() && r[0].points[2].y.value == 6, "cell with an expression");
        CHECK(r[0].points[6].column == 2 && r[0].points[6].y.value == 16 && !r[0].points[6].y.isLiteral(), "computed column");
    }
    CHECK(near(r[2].value, -0.9) && r[3].values.size() == 4, "column as a list");
    in[0].columns[1].cells[0] = "1+";
    CHECK(analyze(in)[0].points.size() == 6 && !analyze(in)[0].error.empty(), "a bad cell only hides its own point");
    in[0].columns[1] = {"x_1", {"1"}};
    CHECK(analyze(in)[0].kind == Kind::Error, "same name twice");

    auto fitting = [](const char* xs, const char* ys, const char* model) {
        return analyze(std::vector<std::string>{std::string("x_1=") + xs, std::string("y_1=") + ys, model, "y=m x+b"});
    };
    auto fitted = [](const Analysis& a, const char* name) {
        for (const auto& [n, v] : a.fitted)
            if (n == name) return v;
        return double(NAN);
    };
    r = fitting("[1,2,3,4]", "[3,5,7,9]", "y_1~m x_1+b");
    CHECK(near(fitted(r[2], "m"), 2) && near(fitted(r[2], "b"), 1) && near(r[2].rSquared, 1), "line: m = %.12g, b = %.12g, %s",
          fitted(r[2], "m"), fitted(r[2], "b"), r[2].error.c_str());
    CHECK(r[2].curve && near(r[2].curve->boundaries[0].function(10, 0), 21), "fitted line is drawn");
    CHECK(r[3].curve && near((*programOf(r[3]))(10, 0), 21), "results can be used elsewhere");
    r = fitting("[1,2,3,4,5]", "[2.2,2.8,3.6,4.5,5.1]", "y_1~m x_1+b");
    CHECK(near(fitted(r[2], "m"), 0.75) && std::fabs(fitted(r[2], "b") - 1.39) < 1e-9 && std::fabs(r[2].rSquared - 0.995222930) < 1e-6,
          "noisy line: %.12g %.12g %.12g", fitted(r[2], "m"), fitted(r[2], "b"), r[2].rSquared);
    r = fitting("[0...10]", "3e^(-0.7[0...10])+0.5", "y_1~a e^(-c x_1)+b");
    CHECK(std::fabs(fitted(r[2], "a") - 3) < 1e-5 && std::fabs(fitted(r[2], "c") - 0.7) < 1e-5, "exponential: %g %g", fitted(r[2], "a"), fitted(r[2], "c"));
    r = fitting("[0,0.25...10]", "2sin(3[0,0.25...10]+1)", "y_1~a sin(k x_1+c)");
    CHECK(near(r[2].rSquared, 1), "sine wave: R² = %g", r[2].rSquared);
    r = fitting("[1,2,3]", "[1,4,9]", "y_1~a x_1^2+m x_1+b");
    CHECK(std::fabs(fitted(r[2], "a") - 1) < 1e-8 && std::fabs(fitted(r[2], "b")) < 1e-7, "parabola");
    CHECK(fitting("[1]", "[1]", "y_1~x_1")[2].kind == Kind::Error, "nothing to fit");
    CHECK(analyze(std::vector<std::string>{"y_1~m x_1+b"})[0].kind == Kind::Error, "no data");
}

// ------------------------------------------------------------ formulas

static void testFormulas() {
    // Every character is half as wide as its size.
    const MeasureText measure = [](std::string_view t, float size) {
        return 0.5f * size * float(std::count_if(t.begin(), t.end(), [](char c) { return (c & 0xC0) != 0x80; }));
    };
    auto layout = [&](std::string_view s) { return layoutFormula(s, 20, measure); };
    auto shows = [](const Formula& f, std::string_view text) {
        return std::any_of(f.texts.begin(), f.texts.end(), [&](const auto& t) { return t.text == text; });
    };

    // Whatever is typed, every position needs a sensible place.
    const std::string samples[] = {
        "y = x^2 + 1/2x", "f(x)=(x+1)/(x^2-1)", "x^{2+1}_1 + a_{max}/b_1", "sum_{n=1}^{10} 1/n^2 + 3", "∑_{i=1}^3 i",
        "int_{0}^{x} sin(t)/t dt + 1", "int_0^1 int_0^y x y dx dy/2", "d/dx x^2", "d^2/dx^{2} sin(x)/x", "sqrt(1+sqrt(x))/cbrt x",
        "|x|/|x+1|", "y={x<0:-x/2, x>=1: x^2^2, 5}", "1/x{x>0}{x<5}", "L[1...3]+[1,2,...,9]", "[a/b for a=[1,2],b=L]",
        "(1/2,3/4)", "((1/((2))))", "sin^{-1}(x) log_{2}(8) log_2 x", "y_1~m x_1+b", "f\"(x)/f'(x)", "a/b/c/d", "2 / -x / 3",
        ")](}{)(", "/^_/^_", "x__^^!!", "((((", "sqrt", "sqrt(", "sqrt()", "x^()", "x^{ }", "1/( )", "#$ é π/θ", "  a  ", "",
        "x^", "x_", "x_{", "x_{a", "1/", "sum", "sum_", "sum_{", "sum_{n=1}^", "int_", "int^3", "d/d", "d/dx", "|", "||", "|a|b|c|",
        "(x+1 with x=3)", "\" a note 1/2", "nCr(5,2)/3!", "e^(-x^2/2)/sqrt(2pi)", "x<=3", "P.x/2", "a=-1/2", "1/x{x>0",
        "root(3,x)", "2root(n+1/2, x^2)/3", "root(,)", "root( , )", "root(|a|,|b|)+1", "root((1,2),3)", "root([,2),3)", "root(|2,3)",
        "root(root(2,3),root(,x))", "root(1,2,3)", "root 3", "sqrt -x", "sqrt 2 sin x", "x^root(3,x)^2", "root(x^2,3)"};
    for (const std::string& s : samples) {
        for (std::size_t n = 0; n <= s.size(); ++n) {
            const std::string text = s.substr(0, n);
            const Formula f = layout(text);
            bool fine = f.stops.size() == n + 1 && f.width >= 0 && f.stops.front().reachable && f.stops.back().reachable;
            for (const auto& stop : f.stops)
                fine &= std::isfinite(stop.x) && stop.x >= -0.01f && stop.x <= f.width + 0.01f && stop.top < stop.bottom &&
                        stop.top >= -f.ascent - 4 && stop.bottom <= f.descent + 4;
            for (const auto& part : f.fractions)
                fine &= 0 <= part.topBegin && part.topBegin <= part.topEnd && part.topEnd < part.bottomBegin &&
                        part.bottomBegin <= part.bottomEnd && part.bottomEnd <= int(n);
            for (int i = 0; i <= int(n); ++i) {
                const auto& stop = f.stops[std::size_t(i)];
                if (!stop.reachable) continue;
                // Clicking at a position gets there, or to another one in the same place.
                const auto& hit = f.stopAt(f.nearestStop(stop.x, (stop.top + stop.bottom) / 2));
                fine &= std::fabs(hit.x - stop.x) < 1 && std::fabs(hit.bottom - stop.bottom) < 8;
            }
            CHECK(fine, "layout of '%s'", text.c_str());
        }
    }

    Formula f = layout("(x+1)/(y-2)+3");
    CHECK(f.fractions.size() == 1 && f.lines.size() == 1 && !shows(f, "("), "parentheses around parts of a fraction aren't shown");
    CHECK(f.stops[2].bottom < f.stops[13].bottom && f.stops[8].bottom > f.stops[13].bottom, "top and bottom of a fraction");
    CHECK(!f.stops[5].reachable && !f.stops[6].reachable && f.stops[7].reachable && !f.stops[11].reachable, "hidden positions");
    CHECK(f.stopAt({0, -1}).bottom == f.stops[13].bottom && f.stopAt({11, 1}).bottom == f.stops[13].bottom && f.stopAt({11, 1}).x > f.stops[10].x, "beside a fraction");
    CHECK(f.nearestStop(-5, 0).outside == -1 && layout("1/2").nearestStop(99, 0).outside == 1, "clicking beside a fraction");
    CHECK(f.reachable(5, 1) == 7 && f.reachable(6, -1) == 4, "moving across hidden positions");
    CHECK(f.nearestStop(f.stops[4].x, f.fractions[0].bottomBegin, f.fractions[0].bottomEnd) == 10, "down to the bottom");
    f = layout("1/2x+3");
    CHECK(f.stops[4].bottom > f.stops[6].bottom, "implicit products stay together, as in the parser");
    f = layout("1/x{x>0}");
    CHECK(near(f.stops[6].bottom, f.stopAt({0, -1}).bottom) && f.stops[6].bottom < f.stops[3].bottom, "a restriction isn't part of the fraction");
    f = layout("(1,2)/3");
    CHECK(shows(f, "("), "points keep their parentheses");
    f = layout("x^{12}+x^2");
    CHECK(!shows(f, "{") && f.stops[3].bottom < f.stops[6].bottom && near(f.stops[6].bottom, f.stops[7].bottom), "powers");
    CHECK(shows(layout("x^(2n)"), "(") && shows(layout("x^{(2n)}"), ")") && shows(layout("log_(2) x"), "("), "parentheses in scripts");
    f = layout("x^2");
    CHECK(f.stopAt({3, 1}).bottom > f.stopAt({3}).bottom + 4 && f.nearestStop(f.width, 0).outside == 1, "after a script without braces");
    f = layout("x_{1}^{2}");
    CHECK(near(f.stops[3].x, f.stops[7].x) || std::fabs(f.stops[3].x - f.stops[7].x) < 1, "a power goes above a subscript");
    f = layout("theta<=2pi");
    CHECK(shows(f, "θ") && shows(f, "≤") && shows(f, "π") && !f.stops[3].reachable && f.stops[5].reachable, "symbols");
    CHECK(layout("d/dx x^2").fractions.size() == 1 && shows(layout("d/dx x^2"), "x"), "derivative");
    CHECK(layout("sum_{n=1}^{5} n/2").fractions.size() == 1 && shows(layout("sum_{n=1}^{5} n"), "∑"), "sum");
    CHECK(layout("a/b/c").fractions.size() == 2 && layout("a/b/c").fractions[0].bottomBegin == 2, "inner fractions first");

    f = layout("root(3,x)");
    CHECK(f.lines.size() == 4 && shows(f, "3") && !shows(f, "(") && !shows(f, ","), "root with an index");
    CHECK(f.stops[5].reachable && f.stops[6].reachable && f.stops[7].reachable && !f.stops[3].reachable, "places in a root");
    CHECK(f.stops[6].bottom < f.stops[7].bottom - 4 && f.stops[5].x < f.stops[7].x, "the index of a root is at its top left");
    CHECK(layout("root(3)").lines.empty() && shows(layout("root(3)"), "root"), "root without an index");
    f = layout("sqrt 2 sin x");
    CHECK(f.stops[6].x < f.scripts.at(0).after.x && f.stops[7].x >= f.scripts.at(0).after.x, "sqrt without parentheses ends before a function");

    // Deep nesting may look plain, but it has to be quick.
    const auto start = std::chrono::steady_clock::now();
    for (const char* part : {"(", "1/(", "x^(", "x^{", "sqrt(", "root(", "root(1,", "root(|", "root([,", "|(", "sum_{", "{x<", "((1/", "-", "1/", "^", "int_0^1 "}) {
        std::string s;
        while (s.size() < 1000) s += part;
        CHECK(layout(s).stops.size() == s.size() + 1, "deep nesting");
    }
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(2), "deep nesting is slow");
}

// Types into a formula, starting with the caret after `text`. < > ^ v after a \ are the arrow
// keys, b is Backspace and d is Delete.
static std::string typed(std::string_view keys, std::string text = {}) {
    Caret caret = outermost(structureOf(text), int(text.size()));
    Ghosts ghosts;
    for (std::size_t i = 0; i < keys.size(); ++i) {
        if (keys[i] != '\\') {
            const std::size_t length = keys.substr(i).starts_with("√") ? 3 : 1;
            typeCharacter(text, caret, ghosts, keys.substr(i, length));
            i += length - 1;
            continue;
        }
        const char key = keys[++i];
        const Formula f = structureOf(text);
        if (key == '<' || key == '>') {
            caret = moveSideways(f, caret, key == '<' ? -1 : 1);
        } else if (key == '^' || key == 'v') {
            if (!openScript(text, caret, ghosts, key == '^'))
                caret = moveVertically(f, caret, key == '^').value_or(caret);
        } else if (key == 'h') {
            caret = inFront(f, 0);
        } else {
            const int direction = key == 'b' ? -1 : 1, next = caret.position + direction;
            if (!eraseSpecial(text, caret, ghosts, direction) && next >= 0 && next <= int(text.size()))
                eraseRange(text, caret, ghosts, std::min(caret.position, next), std::max(caret.position, next));
        }
    }
    return text;
}

static void testFormulaEditing() {
    struct Case {
        const char *start, *keys, *expected;
    };
    const Case cases[] = {
        // What's typed after ^ stays there until the caret leaves.
        {"", "y^2\\>2x", "y^{2}2x"}, {"", "y^2x", "y^{2x}"}, {"", "y^2\\v2x", "y^{2}2x"},
        {"", "x^2+1", "x^{2}+1"}, {"", "x^-2n", "x^{-2n}"}, {"", "x^2/3", "x^{2/3}"}, {"", "x^2\\>/3", "x^{2}/3"},
        {"", "x^2 + 1", "x^{2} + 1"}, {"", "x^2*-3", "x^{2*-3}"}, {"", "e^x^2+1", "e^{x^{2}+1}"},
        {"", "x^2^3", "x^{2^{3}}"}, {"", "x^(2+n)3", "x^{(2+n)3}"}, {"", "y=x^2=4", "y=x^{2}=4"},
        // Typing the braces or closing what's around a script works too.
        {"", "x^{2n+1}+3", "x^{2n+1}+3"}, {"", "x^{a^{b}}c", "x^{a^{b}}c"}, {"", "sum_{n=1}^{10}n", "sum_{n=1}^{10}n"},
        {"", "sum_{n=a^{2}+1}^10 n", "sum_{n=a^{2}+1}^{10} n"}, {"", "int_0^x t dt", "int_{0}^{x} t dt"},
        {"", "(x^2)/3", "(x^{2})/3"}, {"", "(t^2,t^3)", "(t^{2},t^{3})"}, {"", "{x<0:x^2,x_1}", "{x<0:x^{2},x_{1}}"},
        {"", "|x^2|+1", "|x^{2}|+1"}, {"", "x^|2|", "x^{|2|}"}, {"", "x^2{x>0}", "x^{2}{x>0}"},
        // Subscripts
        {"", "a_12=3", "a_{12}=3"}, {"", "x_1^2", "x_{1}^{2}"}, {"", "f_1(x)", "f_{1}(x)"}, {"", "a_1\\>b", "a_{1}b"},
        {"", "a_1\\^b", "a_{1}b"}, {"", "log_2(x)", "log_{2}(x)"}, {"", "x^a_1+2", "x^{a_{1}+2}"},
        {"", "\"x^2", "\"x^2"}, {"x^{2}", "\\<\\<\\<\\by", "y^{2}"},
        // There's only one of each, and the subscript comes first.
        {"", "x^2\\>_1", "x_{1}^{2}"}, {"", "x^2_1", "x_{1}^{2}"}, {"", "x^2_1+1", "x_{1}^{2}+1"}, {"", "x_1^2\\>_3", "x_{13}^{2}"}, {"", "x_1^2\\>^3", "x_{1}^{23}"}, {"", "x_1\\>_2", "x_{12}"},
        {"x_{1}", "\\h\\>^2", "x_{1}^{2}"}, {"x^{2}", "\\h\\>_1", "x_{1}^{2}"}, {"", "int^1_0\\>t dt", "int_{0}^{1}t dt"}, {"", "int^a_b", "int_{b}^{a}"}, {"", "sum^5_n=1\\>n", "sum_{n=1}^{5}n"},
        {"", "log^2\\>_3\\>(x)", "log_{3}^{2}(x)"}, {"", "x^a_1+2", "x^{a_{1}+2}"}, {"", "x^2^3", "x^{2^{3}}"},
        {"x^{2}a^{3}", "\\<\\<\\<\\b", "x^{23}"}, {"x^{2}a^{3}", "\\<\\<\\<\\b4", "x^{243}"}, {"x^{2}a_{3}", "\\<\\<\\<\\b4", "x_{3}^{2}4"}, {"x^{1/2}a^{3}", "\\<\\<\\<\\b", "x^{1/2*3}"}, {"x^{a^2}a^{3}", "\\<\\<\\<\\b", "x^{a^{2}3}"},
        // Without anything to belong to, there's none.
        {"", "^2", "2"}, {"", "_1", "1"}, {"", "x^^2", "x^{2}"}, {"", "x__2", "x_{2}"}, {"", "x+^2", "x+2"}, {"", "2_3", "23"}, {"", "(^2", "(2)"}, {"", "1/^2", "1/2"}, {"", "x^_2", "x^{2}"}, {"", "log_2_3", "log_{23}"},
        // Up and Down go between limits, also to one that isn't there yet.
        {"", "int_0\\^1", "int_{0}^{1}"}, {"", "int_0\\^1\\v2\\^3", "int_{02}^{13}"}, {"", "int\\v0\\^1\\>t", "int_{0}^{1}t"}, {"", "int\\^1\\v0", "int_{0}^{1}"}, {"", "sum\\vn=1\\^5", "sum_{n=1}^{5}"},
        {"int_{0}^{1}t dt", "\\h\\^2", "int_{0}^{21}t dt"}, {"int_{0}^{1}t dt", "\\h\\v2", "int_{20}^{1}t dt"}, {"int_{0}^{1}", "\\v2", "int_{02}^{1}"}, {"int_{0}^{1}", "\\^2", "int_{0}^{12}"},
        {"int_{1/2}", "\\v\\^3", "int_{13/2}"}, {"int_{1/2}", "\\v\\^\\^3", "int_{1/2}^{3}"}, {"prod^{5}n", "\\h\\vn", "prod_{n}^{5}n"}, {"2int_{0}t", "\\h\\>\\^1", "2int_{0}^{1}t"}, {"x_{1}", "\\v\\^2", "x_{1}2"},
        // Up and Down
        {"x^{2}", "\\^3", "x^{23}"}, {"x^{2}", "\\<\\<\\<\\^3", "x^{32}"}, {"x^{23}", "\\<\\<\\va", "xa^{23}"},
        {"x_{1}^{2}", "\\v3", "x_{13}^{2}"}, {"x_{1}^{2}", "\\v\\^3", "x_{1}^{23}"}, {"x_{1}^{2}", "\\v\\>3", "x_{1}^{2}3"}, {"x_1^2", "\\v\\>3", "x_1^{2}3"}, {"x_{1}^{2}", "\\<\\<\\<y", "xy_{1}^{2}"}, {"x_{1}^{2}", "\\h\\>\\>2", "x_{21}^{2}"},
        {"int_{0}^{1}t", "\\h\\>\\>\\>\\>2", "int_{0}^{1}2t"}, {"int_{1/2}^{1}t", "\\h\\v\\>\\>\\>2", "int_{1/2}^{1}2t"},
        {"x_1^2", "\\v3", "x_13^2"}, {"x_1^2", "\\va+", "x_1a^2+"}, {"x_1+1", "\\<\\<\\v2", "x_12+1"},
        {"(1)/(2)", "\\^3", "(13)/(2)"}, {"(1)/(2)", "\\v3", "(1)/(23)"}, {"1/2", "\\^", "1/2"},
        {"sum_{n=1}^{5}", "\\v2", "sum_{n=12}^{5}"},
        // Without braces, they only appear when they're needed.
        {"x^2", "+1", "x^2+1"}, {"x^2", "3", "x^{2}3"}, {"x^2", "\\<3", "x^{23}"}, {"x^2", "\\<\\>\\<x", "x^{2x}"},
        {"x^2", "\\<\\<a", "x^{a2}"}, {"x^a^b", "c", "x^{a^b}c"}, {"x^a^b", "\\<c", "x^a^{b}c"}, {"x^a^b", "\\<\\<c", "x^a^{bc}"},
        {"a_1", "2", "a_{1}2"}, {"a_1", "\\<2", "a_12"}, {"x^(2n)", "\\<\\<3", "x^(2n3)"}, {"x^2+3", "\\<\\b", "x^{2}3"},
        {"x^2+3", "\\<\\b4", "x^{2}43"}, {"x^2+3", "\\<\\<\\d", "x^{2}3"}, {"x^", "2n", "x^{2n}"}, {"x^", "{2n}a", "x^{2n}a"},
        // Erasing
        {"x^{2}", "\\b", "x^{2}"}, {"x^{2}", "\\b\\b", "x^{}"}, {"x^{2}", "\\b\\b\\b", "x"}, {"x^{23}", "\\<\\<\\<\\b", "x23"},
        {"x^{2}y", "\\<\\<\\d", "x2y"}, {"x^{2}", "\\<\\<\\<\\d3", "x^{32}"}, {"x^2", "\\b3", "x^{23}"}, {"x^23", "\\<\\b4", "x^{24}"},
        {"sum_{n=1}^{5}", "\\v\\<\\<\\<\\b+", "sum+_{n=1}^{5}"},
        // Radicals keep what's typed until the caret leaves them.
        {"", "sqrt", "sqrt()"}, {"", "sqrtx+1", "sqrt(x+1)"}, {"", "sqrtx+1\\>+2", "sqrt(x+1)+2"}, {"", "2sqrtx=3", "2sqrt(x=3)"},
        {"", "cbrtx", "root(3,x)"}, {"", "rootn\\>x", "root(n,x)"}, {"", "nthroot5\\vx", "root(5,x)"}, {"", "2nthroot4,x", "2root(4,x)"},
        {"", "root(3,x)+1", "root(3,x)+1"}, {"", "root((a+b)/2,x)", "root((a+b)/2,x)"}, {"", "sqrt(x+1)y", "sqrt((x+1)y)"},
        {"", "sqrtx)+1", "sqrt(x)+1"}, {"", "(sqrtx)+1", "(sqrt(x))+1"}, {"", "(sqrtt,2)", "(sqrt(t),2)"}, {"", "f(sqrtx^2)", "f(sqrt(x^{2}))"},
        {"", "|sqrtx|+1", "|sqrt(x)|+1"}, {"", "{x<0:sqrtx,1}", "{x<0:sqrt(x),1}"}, {"", "[sqrt2,3]", "[sqrt(2),3]"},
        {"", "sqrtsqrtx))+1", "sqrt(sqrt(x))+1"}, {"", "e^sqrtx+1\\>+1", "e^{sqrt(x+1)}+1"}, {"", "1/sqrtx", "1/sqrt(x)"},
        {"", "√x", "sqrt(x)"}, {"", "\"sqrt cbrt", "\"sqrt cbrt"}, {"", "a_sqrt", "a_{sqrt}"}, {"", "log_2\\>sqrtx", "log_{2}sqrt(x)"},
        {"x", "\\<sqrt3", "sqrt(3)x"}, {"sqr(x)", "\\<\\<\\<t2", "sqrt(2x)"}, {"cbr(x)", "\\<\\<\\<t2", "root(3,2x)"},
        // The index
        {"root(3,x)", "\\<\\<\\<4", "root(34,x)"}, {"root(3,x)", "\\<\\<\\^4", "root(34,x)"}, {"root(3,x)", "\\<\\<\\<\\v2", "root(3,2x)"},
        {"root(3,x)", "\\<\\<\\<\\<\\<\\^4", "root(43,x)"}, {"", "cbrt\\b\\b5\\>x", "root(5,x)"},
        {"root(3,x)", "\\<\\<\\b\\b\\b", "sqrt(x)"}, {"root(3,x)", "\\<\\<\\b\\b\\b\\b", "x"}, {"root(3,x)", "\\<\\<\\<\\<\\d\\d", "sqrt(x)"},
        {"sqrt(x)", "\\<\\<\\^4", "root(4,x)"}, {"sqrt x", "\\<\\<\\<\\^4", "root(4, x)"}, {"cbrt(x)", "\\<\\<\\^\\b4", "root(4,x)"},
        {"cbrt(x)", "\\<\\<\\b\\b4", "root(4,x)"}, {"cbrt(x)", "\\<\\<\\<\\^4", "root(34,x)"}, {"1/sqrt(x)", "\\<\\<\\^2", "21/sqrt(x)"},
        {"log_{2}sqrt(x)", "\\<\\<\\<\\v3", "log_{23}sqrt(x)"},
        // Erasing radicals
        {"", "2sqrt\\b", "2"}, {"", "2root\\b", "2"}, {"", "2sqrt\\>\\b", "2"}, {"2sqrt()x", "\\<\\<\\<\\d", "2x"}, {"sqrt(x)", "\\b2", "sqrt(x2)"},
        {"sqrt(x+1)", "\\<\\<\\<\\<\\b2", "2x+1"}, {"sqrt(x)y", "\\<\\<\\d2", "x2y"}, {"sqrt(x)", "\\<\\<\\<\\d2", "sqrt(2x)"},
        // Without parentheses, as in a file
        {"sqrt x", "y", "sqrt( x)y"}, {"sqrt x", "\\<y", "sqrt( xy)"}, {"sqrt x", "+1", "sqrt x+1"}, {"sqrt x", "\\<+1", "sqrt( x+1)"}, {"sqrt", "x", "sqrt(x)"},
        // Brackets come in pairs. Typing the other one, or something after it, puts it in place.
        {"", "f(x", "f(x)"}, {"", "f(x)+1", "f(x)+1"}, {"", "f(x\\>+1", "f(x)+1"}, {"", "[1,(2,3", "[1,(2,3)]"}, {"", "[1,(2,3)]", "[1,(2,3)]"},
        {"", "((x+1)(x-1))/2", "((x+1)(x-1))/2"}, {"", "|x|+1", "|x|+1"}, {"", "|f(x)|", "|f(x)|"}, {"", "y=x{x>0}+1", "y=x{x>0}+1"},
        {"", "{x<0:(x),2}", "{x<0:(x),2}"}, {"", "x^(2)3", "x^{(2)3}"}, {"", "(x^2|", "(x^{2||})"}, {"", "1/(x+1)+2", "1/((x+1)+2)"},
        {"", "\"(x", "\"(x"}, {"", "((((", "(((())))"}, {"", "()", "()"}, {"", "(x\\>)+1", "(x)+1"},
        // They take in what follows, up to the end of what they're in.
        {"x+1", "\\<\\<\\<(", "(x+1)"}, {"x+1", "\\<\\<\\<(\\>)", "(x)+1"}, {"x+1", "\\<\\<\\<(\\>)y", "(x)y+1"},
        {"[x+1,2]", "\\<\\<\\<\\<(", "[x+(1,2)]"}, {"x^{2n}+1", "\\<\\<\\<\\<(", "x^{2(n)}+1"}, {"1/x+2", "\\<\\<\\v\\<(3", "1/(3x)+2"},
        {"1/x+2", "\\<\\<\\<\\<\\<(", "(1/x+2)"}, {"2x/3", "\\<\\<(", "2(x)/3"}, {"d/dx x^2", "\\<\\<\\<\\<(", "d/dx (x^2)"},
        {"sqrt(x)+1", "\\<\\<\\<\\<(", "sqrt((x))+1"}, {"|x|+1", "\\<\\<\\<\\<\\<(", "(|x|+1)"},
        // Closing ones do the same towards the left.
        {"", "x+1)", "(x+1)"}, {"", "x+1)/2", "(x+1)/2"}, {"", "2x+1)\\<\\<\\<\\<(", "2(x+1)"}, {"", "1/x)", "(1/x)"}, {"f(x+1)", "\\<\\<\\<)", "f((x)+1)"},
        {"", "x^2)", "(x^{2})"}, {"x+1", "]", "[x+1]"}, {"f(x)", "\\<)+1", "f(x)+1"},
        // Erasing one
        {"", "(\\b", ""}, {"", "2(x\\<\\b", "2x"}, {"", "(x)\\b+1", "(x+1)"}, {"(x)+1", "\\<\\<\\b", "(x+1)"}, {"(x)+1", "\\<\\<\\b\\>\\>)", "(x+1)"},
        {"(x)+1", "\\<\\<\\b\\<\\b", "x+1"}, {"2(x+1)", "\\<\\<\\<\\<\\b", "(2x+1)"}, {"2(x+1)", "\\<\\<\\<\\<\\b\\>\\>\\>\\>\\b\\b", "2x+"},
        {"2(x+1)", "\\<\\<\\<\\<\\<\\d", "(2x+1)"}, {"(x)+1", "\\<\\<\\<\\d", "(x+1)"}, {"((x))3", "\\<\\<\\b", "((x))3"}, {"(x^2)3", "\\<\\b", "(x^{2}3)"},
        {"", "(x\\>\\by", "(xy)"}, {"1/(x+1)", "\\by", "1/(x+1y)"}, {"1/(x+1)", "\\b\\<\\<\\<\\b", "1x+1"}, {"|x|+1", "\\<\\<\\b", "|x+1|"},
        {"()", "\\<\\b", ""}, {"2()", "\\b\\b", "2"}, {"[(x),2]", "\\<\\<\\<\\b", "[(x,2)]"},
        // Left and Right leave a fraction from either part, and enter the top.
        {"1/2", "\\<3", "13/2"}, {"1/2", "\\<\\<3", "31/2"}, {"1/2", "\\h\\>3", "31/2"}, {"1/2", "\\h\\>\\>\\>+3", "1/2+3"}, {"1/2", "\\v\\<\\<+", "+1/2"},
        {"(x+1)/(x-1)", "\\<2", "(x+12)/(x-1)"}, {"(x+1)/(x-1)", "\\<\\>+2", "(x+1)/(x-1)+2"}, {"(x+1)/(x-1)", "\\h\\>2", "(2x+1)/(x-1)"},
        {"(x+1)/(x-1)", "\\v\\>+2", "(x+1)/(x-1)+2"}, {"1/x+2", "\\<\\<\\<\\<\\<y=", "y=1/x+2"}, {"1/x^2", "\\v\\^\\>3", "1/x^{2}3"}, {"1/x^2", "\\v\\^\\>\\>+3", "1/x^2+3"},
        {"x^{1/2}", "\\<x", "x^{1/2*x}"}, {"x^{1/2}", "\\<\\>\\>+3", "x^{1/2}+3"}, {"1/2/3", "\\<\\>\\>+x", "1/2/3+x"}, {"d/dx x^2", "\\h\\>\\>\\>\\>3", "d/dx 3x^2"},
        {"y=(x)/2", "\\h\\>\\>3", "y=3*(x)/2"}, {"y=(x)/2", "\\h\\>\\>\\>3", "y=(3x)/2"}, {"(1)/(2)+3", "\\<\\<x", "(1)/(2)*x+3"}, {"(1)/(2)+3", "\\<\\<\\<x", "(1x)/(2)+3"},
        // Up and Down go to either part from there.
        {"1/2", "\\v3", "1/23"}, {"1/2", "\\h\\v3", "1/32"}, {"1/2", "\\h\\^3", "31/2"}, {"(1)/(2)", "\\h\\v3", "(1)/(32)"},
        // What's typed outside stays outside.
        {"", "1/2\\>x", "1/2*x"}, {"", "1/2\\>(x)+1", "1/2*(x)+1"}, {"", "1/2\\>=y", "1/2=y"}, {"", "1/2\\> x", "1/2*x"}, {"", "1/2\\>/3", "1/2/3"},
        {"", "1/2\\>^2", "(1/2)^{2}"}, {"1/2", "!", "(1/2)!"}, {"1/2", "{x>0}", "1/2{x>0}"}, {"[1/2]", "\\<,3", "[1/2,3]"}, {"(1)/(2)", "x", "(1)/(2)*x"},
        {"1/2/3", "\\<x", "(1/2*x)/3"}, {"1/2/3", "\\h\\>2+", "(2+1/2)/3"}, {"1/sum_{n=1}^{5}n", "x", "1/(sum_{n=1}^{5}n)*x"},
        {"", "int_0^1\\> 1/2\\>dx", "int_{0}^{1} 1/2 dx"}, {"[n/2]", "\\<for", "[n/2 for]"}, {"d/dx", "x^2", "d/dxx^{2}"},
        {"1/2", "\\h3", "3*1/2"}, {"1/2", "\\h34\\b\\b", "1/2"}, {"1/2", "\\hy=3", "y=3*1/2"}, {"y=1/2", "\\<\\<\\<\\bz", "yz*1/2"}, {"1/2", "\\h(", "(1/2)"},
        {"1/2", "\\hsin", "sin(1/2)"}, {"1/2", "\\hsinh(3", "sinh(3*1/2)"}, {"1/2", "\\hsqrt3", "sqrt(3)*1/2"}, {"1/2", "\\hf(", "f(1/2)"}, {"1/2", "\\hx^2", "x^{2}*1/2"},
        {"n/2", "\\hsum_n=1\\>^5\\>3", "sum_{n=1}^{5}3*n/2"}, {"1/2", "\\hd/dx", "d/dx1/2"}, {"1/2", "\\h3/4", "3/4*1/2"},
        // Typed out as text, they still mean the same.
        {"", "1/2x", "1/2x"}, {"", "1/(x+1)y", "1/(x+1)y"}, {"", "1/2 x", "1/2 x"}, {"", "(x+1)/(x-1)\\>+2", "(x+1)/(x-1)+2"},
        // + - * and / stay in the part of a fraction that the caret is in.
        {"", "1/2+3", "1/(2+3)"}, {"", "1/2-3*x", "1/(2-3*x)"}, {"", "1/2*3\\>+4", "1/(2*3)+4"}, {"", "(x+1)/(x-1)+2", "(x+1)/((x-1)+2)"},
        {"(1)/(2)", "\\^+3", "(1+3)/(2)"}, {"1/2", "\\<+3", "(1+3)/2"}, {"1/2", "\\h\\>-", "(-1)/2"}, {"1/2", "\\h\\>x*", "(x*1)/2"}, {"23/4", "\\h\\>\\>+", "(2+3)/4"}, {"1/2", "\\h-", "-1/2"},
        {"", "1/-2", "1/-2"}, {"", "1/-2+3", "1/(-2+3)"}, {"1/2", "\\h\\vx-", "1/(x-2)"}, {"", "1/x^2+3", "1/(x^{2}+3)"}, {"1/x^2", "\\v\\^\\>+3", "1/(x^2+3)"},
        {"", "x^1/2+3", "x^{1/(2+3)}"}, {"", "x^1/2\\>\\>+3", "x^{1/2}+3"}, {"", "sqrt1/2+3", "sqrt(1/(2+3))"}, {"", "1/sqrtx\\>+2", "1/(sqrt(x)+2)"}, {"", "1/2(x+1)-3", "1/(2(x+1)-3)"},
        // A fraction in a part of another one takes what's to the left, up to an operator.
        {"", "1/2/3", "1/(2/3)"}, {"", "1/2+3/4", "1/(2+3/4)"}, {"", "1/2+3x/4+5", "1/(2+3x/(4+5))"}, {"1/2", "\\</3", "(1/3)/2"}, {"", "a+b/2\\^/3", "a+(b/3)/2"},
        {"(a+b)/2", "\\</3", "(a+b/3)/2"}, {"(1/3)/2", "\\h\\>\\>\\>\\>/4", "(1/3/4)/2"}, {"", "1/2/3\\>/4", "1/(2/3/4)"}, {"", "1/2/3\\>\\>/4", "1/(2/3)/4"}, {"", "1/2\\>/3+4", "1/2/(3+4)"},
        // What's to the right stays there.
        {"1/23", "\\h\\v\\>/5", "1/(2/5*3)"}, {"ab/2", "\\h\\>\\>/5", "(a/5*b)/2"}, {"(a+b)/2", "\\h\\>\\>/5", "(a/5+b)/2"}, {"(a*1/2)/3", "\\h\\>\\>/5", "(a/5*1/2)/3"},
        // Without anything to the left, its top is next.
        {"", "1//2", "1/(2/)"}, {"", "/1\\v2", "1/2"}, {"", "y=/1\\v2", "y=1/2"}, {"", "2+/x+1\\v3", "2+(x+1)/3"}, {"", "(/1\\v2)", "(1/2)"}, {"", "x^/1\\v2", "x^{1/2}"}, {"", "1/2+/3\\v4", "1/(2+3/4)"}, {"b/2", "\\h\\>/5", "(5/*b)/2"}, {"1/2", "\\h/5\\v6", "5/6*1/2"}, {"(1/2)^2", "\\h\\>/5", "(5/*1/2)^2"},
        // What can't be in a fraction still leaves it, and brackets close around it.
        {"", "y=1/x+2=3", "y=1/(x+2)=3"}, {"", "(1/x+2,3)", "(1/(x+2),3)"}, {"", "(1/x+2)+3", "(1/(x+2))+3"}, {"", "[1/x+2,1/2/3]", "[1/(x+2),1/(2/3)]"}, {"", "|1/x+2|+3", "|1/(x+2)|+3"},
        {"", "{x>0:1/x+2,3}", "{x>0:1/(x+2),3}"}, {"", "y=1/x+2{x>0}", "y=1/(x+2){x>0}"}, {"", "x^{1/x+2}+3", "x^{1/(x+2)}+3"}, {"", "sqrt1/x+2)+3", "sqrt(1/(x+2))+3"}, {"", "x^1/x+2=3", "x^{1/(x+2)}=3"},
        {"", "1/(a,2)", "1/(a,2)"}, {"", "f(1/(x+1))+2", "f(1/(x+1))+2"}, {"", "1/2+(x+3)+4", "1/(2+(x+3)+4)"},
        // Erasing what was typed
        {"", "1/2+\\b\\b", "1/"}, {"1/2", "\\<+\\b\\b", "/2"}, {"", "1/2+\\b\\b\\b", "1"}, {"", "1/2+\\b\\b3", "1/3"},
        // Erasing beside a fraction goes into it.
        {"1/2", "\\b3", "1/23"}, {"1/2", "\\h\\d3", "31/2"}, {"y=1/2", "\\<\\<\\b\\b", "y*1/2"}, {"1/2+3", "\\b\\b*4", "1/2*4"},
        // Without what was in between, things still stay outside.
        {"1/2+x", "\\<\\by", "1/2*y*x"}, {"1/2*x", "\\<\\b", "1/2x"}, {"2+1/2", "\\<\\<\\<\\b3", "23*1/2"}, {"1/2+x", "\\<\\<\\d", "1/2*x"}, {"1/2+", "\\b", "1/2"},
        // Existing ones are used, rather than a second one.
        {"x^{2}", "^3", "x^{23}"}, {"x^2", "^3", "x^{23}"},
    };
    for (const Case& c : cases) {
        const std::string result = typed(c.keys, c.start);
        CHECK(result == c.expected, "'%s' after '%s' gives '%s' instead of '%s'", c.keys, c.start, result.c_str(), c.expected);
    }

    // Holding Left or Right gets everywhere from one end to the other, without repeating a place.
    for (const char* s : {"1/2", "(x+1)/(x-1)+3", "1/2/3", "(a)/b/c", "1/(2/3)", "x^{1/2}/y^2", "1/x^2", "1/sum_{n=1}^{5}n/2", "int_0^x1/2 dx",
                          "sqrt(1/2)/(1+1/(1+x))", "d/dx x/2", "1/", "/2", "1/ 2 + 3", "y=[1/2,3/4]", "(1/2)^2", "a/-b"}) {
        const Formula f = structureOf(s);
        for (const int direction : {1, -1}) {
            const Caret first = inFront(f, 0), last = outermost(f, int(f.stops.size()) - 1);
            const Caret goal = direction > 0 ? last : first;
            Caret caret = direction > 0 ? first : last;
            float x = f.stopAt(caret).x;
            bool forward = true;
            std::size_t beside = 0; // both sides of each fraction
            int moves = 0;
            for (; moves < 60 && (caret.position != goal.position || caret.outside != goal.outside); ++moves) {
                beside += caret.outside < 0 || caret.outside > int(f.endingAt(caret.position).size());
                caret = moveSideways(f, caret, direction);
                const float next = f.stopAt(caret).x;
                forward &= (next - x) * float(direction) >= -0.01f;
                x = next;
            }
            CHECK(moves < 60, "%s gets stuck at %d, %d in '%s'", direction > 0 ? "Right" : "Left", caret.position, caret.outside, s);
            beside += caret.outside < 0 || caret.outside > int(f.endingAt(caret.position).size());
            std::size_t expected = 0; // those at the bottom of another one are passed by
            for (const auto& p : f.fractions)
                expected += std::none_of(f.fractions.begin(), f.fractions.end(), [&](const auto& q) {
                    return &p != &q && p.start >= q.bottomBegin && p.end <= q.end;
                }) && f.endingAt(p.start).empty() ? 2 : 0;
            if (std::string_view(s) != "int_0^x1/2 dx")
                CHECK(beside == expected, "%zu places beside fractions in '%s', expected %zu", beside, s, expected);
            if (std::string_view(s).find("sum") == std::string_view::npos && std::string_view(s).find("int") == std::string_view::npos)
                CHECK(forward, "%s goes back in '%s'", direction > 0 ? "Right" : "Left", s);
        }
    }

    // Wherever the caret is in a fraction, arithmetic stays there, and / goes one deeper.
    for (const char* s : {"1/2", "(x+1)/(x-1)+3", "1/2/3", "(a)/b/c", "1/(2/3)", "x^{1/2}/y^2", "1/x^2", "sqrt(1/2)/(1+1/(1+x))", "1/", "/2", "y=[1/2,3/4]",
                          "(1/2)^2", "a/-b", "(1/(a+b/c),x/y)", "|a/b|/c", "sin(x/2)/3", "2x/(3y)", "x_1/x_2^2", "{x>0:1/x,(a+b)/2}"}) {
        const Formula f = structureOf(s);
        const Caret last = outermost(f, int(f.stops.size()) - 1);
        // Which parts a w is in after typing that: b for the bottom and t for the top, from the inside out
        auto placeOf = [&](Caret caret, std::string_view keys) {
            std::string text = s, parts;
            Ghosts ghosts;
            for (const char& c : keys) typeCharacter(text, caret, ghosts, {&c, 1});
            const int at = int(text.find('w'));
            for (const auto& p : structureOf(text).fractions)
                if (p.start <= at && at < p.end) parts += at >= p.bottomBegin ? 'b' : 't';
            return parts;
        };
        Caret caret = inFront(f, 0);
        for (int moves = 0; moves < 60; ++moves) {
            const std::string before = placeOf(caret, "w");
            for (const char* keys : {"+w", "-w", "*w"}) {
                const std::string place = placeOf(caret, keys);
                CHECK(before.empty() || place == before, "'%s' at %d, %d in '%s' ends up in '%s', not '%s'", keys, caret.position, caret.outside, s, place.c_str(), before.c_str());
            }
            const std::string place = placeOf(caret, "/w");
            CHECK(before.empty() || place == "b" + before || place == "t" + before, "/ at %d, %d in '%s' ends up in '%s', not in '%s'", caret.position, caret.outside, s, place.c_str(), before.c_str());
            if (caret.position == last.position && caret.outside == last.outside) break;
            caret = moveSideways(f, caret, 1);
        }
    }

    for (const char* s : {"x^{2}^{3}", "x^{2}_{1}", "x_{1}_{2}", "x_1_2", "x_{1}^{2}_{3}", "sin^{2}^{3}(x)", "int^{1}_{0} t dt", "int_{0}^{1}^{2} t dt", "(x^{2}^{3})", "^2", "2_1"})
        CHECK(!one(s).error.empty() && one(s).error.find("Unexpected") == std::string::npos && one(s).error.find("Missing") == std::string::npos, "the error of '%s': %s", s, one(s).error.c_str());
    CHECK(one("x^{}").error == "Expression is incomplete" && one("x^{2+}").error == "Expression is incomplete", "unfinished powers");
    CHECK(one("/").error == "Expression is incomplete" && one("y=(/2)+1").error == "Expression is incomplete", "unfinished fractions");
    Formula f = structureOf("x^{2}+a_{12}^{3}");
    CHECK(wholeScripts(f, 4, 6) == std::pair(1, 6) && wholeScripts(f, 3, 4) == std::pair(3, 4), "selecting whole scripts");
    CHECK(wholeScripts(f, 0, 5) == std::pair(0, 5) && wholeScripts(f, 10, 14) == std::pair(7, 16), "selecting whole scripts");
    std::string text = "x^{2}+1";
    Caret caret{6};
    Ghosts ghosts;
    eraseRange(text, caret, ghosts, 3, 6);
    CHECK(text == "x1" && caret.position == 1, "erasing whole scripts: %s", text.c_str());
    text = "x^2", caret = {3, 1};
    insertText(text, caret, ghosts, "34");
    CHECK(text == "x^{2}34" && caret.position == 7, "pasting after a script: %s", text.c_str());

    const Formula g = structureOf("2root(3,x)+sqrt(y)");
    CHECK(wholeScripts(g, 6, 7) == std::pair(6, 7) && wholeScripts(g, 8, 9) == std::pair(8, 9), "selecting inside a root");
    CHECK(wholeScripts(g, 6, 9) == std::pair(1, 10) && wholeScripts(g, 9, 10) == std::pair(1, 10) && wholeScripts(g, 3, 7) == std::pair(1, 10) &&
          wholeScripts(g, 10, 17) == std::pair(10, 18), "selecting whole roots");

    const Formula h = structureOf("f(x)+[1,2]");
    CHECK(wholeScripts(h, 2, 3) == std::pair(2, 3) && wholeScripts(h, 2, 4) == std::pair(1, 4) && wholeScripts(h, 3, 7) == std::pair(1, 10), "selecting whole brackets");
    auto wrapped = [&](std::string s, int from, int to, const char* c) {
        Caret at{to};
        return wrapRange(s, at, ghosts, from, to, c) ? s + " " + std::to_string(at.position) : "";
    };
    CHECK(wrapped("x+1", 0, 3, "(") == "(x+1) 1" && wrapped("x+1", 0, 3, ")") == "(x+1) 5" && wrapped("x+1", 2, 3, "|") == "x+|1| 3" &&
          wrapped("|x|+1", 0, 5, "|") == "|(|x|+1)| 2" && wrapped("x+1", 0, 3, "2").empty() && wrapped("\"x", 0, 2, "(").empty(), "putting brackets around a selection");
    // The range is what's between the brackets < and >. A 7 is typed afterwards.
    for (const auto& [selected, expected] : std::initializer_list<std::pair<std::string, const char*>>{
             {"<x>", "x/7"}, {"<x+1>", "(x+1)/7"}, {"<-x>", "(-x)/7"}, {"<2x>", "2x/7"}, {"<(x+1)>", "(x+1)/7"}, {"<1/2>", "1/2/7"}, {"y=<x+1>", "y=(x+1)/7"},
             {"<x>+1", "x/7+1"}, {"1+<x>", "1+x/7"}, {"a<b>", "a*b/7"}, {"<a>b", "a/7*b"}, {"a<b+c>d", "a*(b+c)/7*d"}, {"2<3>4", "2*3/7*4"}, {"<1/2+x>", "(1/2+x)/7"},
             {"<x>^2", "(x/7)^2"}, {"<x^2>", "x^2/7"}, {"x^<2>", "x^{2/7}"}, {"x^{<2>}", "x^{2/7}"}, {"x^{2n+<1>}", "x^{2n+1/7}"}, {"<x>_1", "x_1/7"}, {"sqrt(<x>)+1", "sqrt(x/7)+1"},
             {"1/<2>", "1/(2/7)"}, {"<1>/2", "(1/7)/2"}, {"1/(<x+1>)", "1/((x+1)/7)"}, {"1/(<x>+1)", "1/(x/7+1)"}, {"<1/2>/3", "(1/2/7)/3"}, {"1/x^<2>", "1/x^{2/7}"}, {"1/<2+3>", "(1/2+3)/7"},
             {"sin(<x>)", "sin(x/7)"}, {"sin <x>", "sin (x/7)"}, {"<sin(x)>", "sin(x)/7"}, {"sum_{n=1}^{5}<n>", "sum_{n=1}^{5}(n/7)"}, {"(<1>,2)", "(1/7,2)"}, {"[1,<a+b>]", "[1,(a+b)/7]"},
             {"|<x>|", "|x/7|"}, {"<x >+1", "x/7 +1"}, {"<d/dx x^2>", "(d/dx x^2)/7"}, {"y=<x>{x>0}", "y=x/7{x>0}"}}) {
        std::string s = selected;
        const int from = int(s.find('<'));
        s.erase(std::size_t(from), 1);
        const int to = int(s.find('>'));
        s.erase(std::size_t(to), 1);
        Caret at{to};
        Ghosts none;
        CHECK(divideRange(s, at, none, from, to), "dividing in '%s'", selected.c_str());
        typeCharacter(s, at, none, "7");
        CHECK(s == expected, "dividing what's selected in '%s' gives '%s' instead of '%s'", selected.c_str(), s.c_str(), expected);
    }
    text.clear(), caret = {}, ghosts.clear();
    for (const char* c : {"2", "(", "x"}) typeCharacter(text, caret, ghosts, c);
    CHECK(text == "2(x)" && caret.position == 3 && ghosts == Ghosts{3}, "the added bracket is a ghost");
    f = structureOf(text);
    CHECK(std::any_of(f.texts.begin(), f.texts.end(), [](const auto& t) { return t.text == ")" && t.bracket == 3; }), "finding it in the formula");
    typeCharacter(text, caret, ghosts, ")");
    CHECK(text == "2(x)" && caret.position == 4 && ghosts.empty(), "until it's typed");

    // No keys may break anything, wherever they're pressed. Braces that don't show have to
    // stay in pairs unless the user types some.
    unsigned random = 1;
    for (int round = 0; round < 300; ++round) {
        std::string s = round % 3 == 0 ? "" : round % 3 == 1 ? "x_1^2/a^b^c+int_0^1 t^2 dt" : "(x^{2n})/(y_{1}^{3})", keys;
        for (int i = 0; i < 40; ++i) {
            random = random * 1103515245 + 12345;
            constexpr std::string_view kKeys[] = {"\\<", "\\>", "\\^", "\\v", "\\b", "\\d", "^", "_", "^", "_", "x", "2", "+", "(", ")", "/", " ", "sum", "|", ",", "sqrt", "cbrt", "root", "[", "]", "*", "-", "=", "/"};
            keys += kKeys[(random >> 16) % std::size(kKeys)];
        }
        s = typed(keys, s);
        CHECK(std::count(s.begin(), s.end(), '{') == std::count(s.begin(), s.end(), '}'), "'%s' gives '%s'", keys.c_str(), s.c_str());
        const Formula made = structureOf(s);
        for (const auto& a : made.scripts)
            for (const auto& b : made.scripts)
                CHECK(a.inRadical() || b.inRadical() || a.close != b.mark || (s[std::size_t(a.mark)] == '_' && s[std::size_t(b.mark)] == '^'), "'%s' gives an extra script: '%s'", keys.c_str(), s.c_str());
        CHECK(std::count(s.begin(), s.end(), '(') == std::count(s.begin(), s.end(), ')'), "'%s' gives '%s'", keys.c_str(), s.c_str());
        CHECK(std::count(s.begin(), s.end(), '[') == std::count(s.begin(), s.end(), ']'), "'%s' gives '%s'", keys.c_str(), s.c_str());
    }
}

static Geometry plotOf(const char* s, const View& v, int detail = 1) {
    const Analysis a = one(s);
    CHECK(a.curve, "%s: %s", s, a.error.c_str());
    if (!a.curve) return {};
    return plot(*a.curve, v, detail);
}

// The functions for many values at once against those of the standard library
static void testVectorMath() {
    const double inf = std::numeric_limits<double>::infinity();
    using Many = std::function<void(double*, const double*, std::size_t)>;
    using One = std::function<double(double)>;
    // As programs use them, which can be with AVX2 when the functions here are without
    auto many = [](Op op) -> Many {
        Program p;
        p.registers = 3, p.result = 2, p.usesX = true;
        // The copy makes the operation write over its operand.
        p.code = {{Op::Max, 2, 0, 0, 0, 0}, {op, 2, 2, 2, 2, 0}};
        return [p](double* d, const double* a, std::size_t n) { p.eval(a, nullptr, d, n); };
    };
    auto single = [](Op op) -> One { return [op](double x) { return applyOp(op, x, 0, 0, 0); }; };
    const std::tuple<const char*, Many, One, double (*)(double)> functions[] = {
        {"sin in a program", many(Op::Sin), single(Op::Sin), std::sin},
        {"cos in a program", many(Op::Cos), single(Op::Cos), std::cos},
        {"tan in a program", many(Op::Tan), single(Op::Tan), std::tan},
        {"exp in a program", many(Op::Exp), single(Op::Exp), std::exp},
        {"ln in a program", many(Op::Ln), single(Op::Ln), std::log},
        {"sin", [](double* d, const double* a, std::size_t n) { vec::sin(d, a, n); },
         [](double x) { return vec::sin(x); }, std::sin},
        {"cos", [](double* d, const double* a, std::size_t n) { vec::cos(d, a, n); },
         [](double x) { return vec::cos(x); }, std::cos},
        {"tan", [](double* d, const double* a, std::size_t n) { vec::tan(d, a, n); },
         [](double x) { return vec::tan(x); }, std::tan},
        {"exp", [](double* d, const double* a, std::size_t n) { vec::exp(d, a, n); },
         [](double x) { return vec::exp(x); }, std::exp},
        {"ln", [](double* d, const double* a, std::size_t n) { vec::ln(d, a, n); },
         [](double x) { return vec::ln(x); }, std::log}};
    std::vector<double> x;
    for (double scale : {1e-300, 1e-8, 0.01, 1.0, 30.0, 1e4, 1e6, 1e9})
        for (int i = -500; i <= 500; ++i) x.push_back(scale * i / 313);
    // Next to multiples of pi/2, where results are tiny, huge or close to 1
    for (int k = -3000; k <= 3000; ++k) {
        const double near = k * 331 * (std::numbers::pi / 2);
        for (double v : {std::nextafter(near, -1e9), near, std::nextafter(near, 1e9)}) x.push_back(v);
    }
    // Where e^x becomes infinite, loses digits and becomes 0
    for (double edge : {709.782712893384, -708.0, -708.3964185322641, -745.1332191019411, -800.0, 800.0})
        for (int i = -50; i <= 50; ++i) x.push_back(edge + i * 1e-3), x.push_back(edge * (1 + i * 1e-16));
    // ln close to 1, to where it changes the power of 2, and for the largest and tiniest numbers
    for (double edge : {1.0, std::numbers::sqrt2, std::numbers::sqrt2 / 2, 1e308, 1e-307, 1e-310})
        for (int i = -200; i <= 200; ++i)
            for (double step : {1e-4, 1e-15}) x.push_back(edge * (1 + i * step));
    for (const auto& [name, many, one, library] : functions) {
        const bool wave = !std::strncmp(name, "sin", 3) || !std::strncmp(name, "cos", 3);
        // Values too large for the fast way are among the others in some blocks only.
        for (std::size_t block : {1, 3, 4, 7, 256}) {
            for (std::size_t at = 0; at + block <= x.size(); at += block) {
                std::vector<double> y(block), inPlace(x.begin() + at, x.begin() + at + block);
                many(y.data(), &x[at], block);
                many(inPlace.data(), inPlace.data(), block);
                for (std::size_t i = 0; i < block; ++i) {
                    const double expected = library(x[at + i]), size = std::fabs(expected);
                    const double unit = std::nextafter(size, inf) - size;
                    // Both have an error of their own.
                    const bool undefined = std::isnan(expected);
                    CHECK(undefined ? std::isnan(y[i])
                                    : y[i] == expected || std::fabs(y[i] - expected) <= 2 * unit,
                          "%s(%.17g) = %.17g, not %.17g", name, x[at + i], y[i], expected);
                    CHECK(undefined || y[i] == inPlace[i], "%s(%.17g) in place", name, x[at + i]);
                    CHECK(undefined || y[i] == one(x[at + i]), "%s(%.17g) by itself", name, x[at + i]);
                    CHECK(!wave || std::fabs(y[i]) <= 1, "%s(%.17g) is beyond 1", name, x[at + i]);
                }
            }
        }
        double special[] = {0.0, -0.0, kNaN, 1.0, inf, -inf, kNaN, 2.0};
        double y[8];
        for (std::size_t from : {0, 4}) { // without and with infinity
            many(y, special + from, 4);
            for (int i = 0; i < 4; ++i) {
                const double expected = library(special[from + i]);
                CHECK(std::isnan(expected) ? std::isnan(y[i])
                                           : (y[i] == expected || std::fabs(y[i] - expected) < 1e-15) &&
                                                 std::signbit(y[i]) == std::signbit(expected),
                      "%s(%g) = %g", name, special[from + i], y[i]);
            }
        }
    }
    double zero[4] = {}, result[4];
    vec::cos(result, zero, 4);
    CHECK(result[0] == 1, "cos(0) = %.17g", result[0]);
    vec::exp(result, zero, 4);
    CHECK(result[0] == 1, "e^0 = %.17g", result[0]);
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

    // Many ends and jumps, more than are looked for at a time. This one is defined between
    // every other pair of multiples of pi/20.
    const Geometry arches = plotOf("sqrt(sin(20x))", v);
    std::vector<std::pair<double, double>> drawn;
    double back = 0;
    for (const Segment& s : arches.segments) {
        if (!drawn.empty()) back = std::max(back, drawn.back().first - std::min(s.ax, s.bx));
        drawn.emplace_back(std::min(s.ax, s.bx), std::max(s.ax, s.bx));
    }
    CHECK(back <= 1, "drawn from left to right, but goes back by %g px", back);
    std::sort(drawn.begin(), drawn.end());
    int gaps = 0;
    double right = drawn.empty() ? 0 : drawn[0].second;
    worst = 0;
    for (const auto& [from, to] : drawn) {
        if (from > right + 0.5) {
            ++gaps;
            for (const auto& [x, half] : {std::pair(right, 1.0), std::pair(from, 0.0)}) {
                const double turns = (arches.originX + x * v.unitsX) * 10 / std::numbers::pi - half / 2;
                worst = std::max(worst, std::fabs(turns - std::round(turns)) * std::numbers::pi / 10 / v.unitsX);
            }
        }
        right = std::max(right, to);
    }
    CHECK(gaps > 63 && worst < 0.05, "%d gaps, off by %g px", gaps, worst);

    const Geometry saw = plotOf("mod(5x,1)", v);
    double covered = 0, highest = 0;
    for (const Segment& s : saw.segments) {
        covered += s.bx - s.ax;
        highest = std::max(highest, double(std::fabs(s.by - s.ay)));
    }
    CHECK(covered > 1000 && std::fabs(covered - (saw.segments.back().bx - saw.segments[0].ax)) < 0.01,
          "saw covers %g px", covered);
    CHECK(highest < 6, "saw has a line of %g px across a jump", highest);

    // Logarithmic axes: powers are straight lines there.
    View logs{1, 2, 0.01, 0.01, 1000, 800};
    logs.logX = logs.logY = true;
    for (const char* s : {"y=x^2", "y^3=x^6", "(10^(4t),10^(8t))", "y=x^2{x>0}"}) {
        const Geometry g = plotOf(s, logs);
        double off = 0, longest = 0;
        for (const Segment& e : g.segments) {
            const double lx = g.originX + e.ax * g.unitsX, ly = g.originY + e.ay * g.unitsY;
            off = std::max(off, std::fabs(ly - 2 * lx) / 0.01);
            longest += std::hypot(e.bx - e.ax, e.by - e.ay);
        }
        CHECK(longest > 400 && off < 0.1, "%s on log axes: %g px long, off by %g", s, longest, off);
    }
    logs.logY = false;
    const Geometry half = plotOf("y=2log(x)", logs);
    worst = 0;
    for (const Segment& e : half.segments)
        worst = std::max(worst, std::fabs(half.originY + e.ay * half.unitsY - 2 * (half.originX + e.ax * half.unitsX)) / 0.01);
    CHECK(!half.segments.empty() && worst < 0.1, "one log axis is off by %g", worst);
    const auto near100 = nearestOnLine(half, 100, 4, 5);
    CHECK(near100 && std::fabs(near100->x - 100) < 0.1, "nearest point on a log axis");
    CHECK(plotOf("y=-x", View{0, 0, 0.01, 0.01, 1000, 800, true, true}).segments.empty(), "no negative values on a log axis");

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

    // Dense patterns need more detail. The rings are 2.6 pixels apart at the edge.
    double expected = 0;
    for (int k = 0; (k + 0.5) * std::numbers::pi / 3 < 100; ++k)
        expected += 2 * std::numbers::pi * std::sqrt((k + 0.5) * std::numbers::pi / 3);
    auto ringError = [&](int detail) {
        double total = 0;
        for (const Segment& s : plotOf("cos(3(x^2+y^2))=0{x^2+y^2<100}", {0, 0, 0.02, 0.02, 1000, 1000}, detail).segments)
            total += std::hypot(s.bx - s.ax, s.by - s.ay) * 0.02;
        return std::fabs(total / expected - 1);
    };
    CHECK(ringError(1) > 0.05, "rings are too easy a test (off by %g)", ringError(1));
    CHECK(ringError(kMaxDetail) < 0.01, "rings are off by %g", ringError(kMaxDetail));
    // The wave goes up and down almost 200 times in each of these 0.6 pixel wide columns. Because
    // of floor, it can't be sure that this is continuous, and has to follow it.
    auto fullColumns = [&](int detail) {
        std::vector<std::pair<float, float>> range(1600);
        for (const Segment& s : plotOf("5sin(100000x)floor(1.5+0x)", v, detail).segments) {
            const int i = int((0.5 * (s.ax + s.bx) + 480) / 0.6);
            if (i < 0 || i >= int(range.size())) continue;
            range[i].first = std::min({range[i].first, s.ay, s.by});
            range[i].second = std::max({range[i].second, s.ay, s.by});
        }
        return std::count_if(range.begin(), range.end(), [](auto r) { return r.first < -240 && r.second > 240; });
    };
    CHECK(fullColumns(1) < 1200 && fullColumns(kMaxDetail) == 1600, "dense wave fills %d and %d of 1600 columns", int(fullColumns(1)), int(fullColumns(kMaxDetail)));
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
    covers("[0,5]<y<[1,7]{0<x<2}", 6);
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
    for (const Segment& s : mixed.segments) any[s.kind == kDashed] = true;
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

// Where the first expression meets the others.
static std::vector<Intersection> meeting(const std::vector<std::string>& lines, const View& v) {
    std::vector<PlottedCurve> curves;
    for (const Analysis& a : analyze(lines)) {
        CHECK(a.kind != Kind::Error, "%s: %s", lines[0].c_str(), a.error.c_str());
        if (a.curve) curves.push_back({a.curve, std::make_shared<Geometry>(plot(*a.curve, v))});
    }
    if (curves.empty()) return {};
    auto found = intersections(curves[0], std::span(curves).subspan(1));
    std::erase_if(found, [&](const Intersection& i) { // past the edges
        return std::fabs(toAxis(i.x, v.logX) - v.cx) > v.width / 2 * v.unitsX ||
               std::fabs(toAxis(i.y, v.logY) - v.cy) > v.height / 2 * v.unitsY;
    });
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) {
        return std::fabs(a.x - b.x) > 1e-6 ? a.x < b.x : a.y < b.y;
    });
    return found;
}

static void testIntersections() {
    const View v{0, 0, 0.02, 0.02, 1000, 800};
    const double pi = std::numbers::pi, r2 = std::numbers::sqrt2;
    using Places = std::vector<std::pair<double, double>>;
    // `tolerance` is in pixels.
    auto check = [](const std::vector<std::string>& lines, const View& view, const Places& expected,
                    double tolerance = 1e-6) {
        // It shouldn't matter which one was clicked, except that lists also meet themselves.
        const bool either = lines.size() == 2 && lines[0].find('[') == std::string::npos;
        for (int order = 0; order < (either ? 2 : 1); ++order) {
            auto sorted = lines;
            if (order) std::swap(sorted[0], sorted[1]);
            const auto found = meeting(sorted, view);
            bool same = found.size() == expected.size();
            for (std::size_t i = 0; same && i < found.size(); ++i)
                same = std::fabs(toAxis(found[i].x, view.logX) - toAxis(expected[i].first, view.logX)) <= tolerance * view.unitsX &&
                       std::fabs(toAxis(found[i].y, view.logY) - toAxis(expected[i].second, view.logY)) <= tolerance * view.unitsY;
            std::string all;
            for (const auto& [x, y] : found) {
                char text[80];
                std::snprintf(text, sizeof text, " (%.12g, %.12g)", x, y);
                if (all.size() < 400) all += text;
            }
            CHECK(same, "%s and %s: %zu intersections, expected %zu:%s", sorted[0].c_str(),
                  sorted.size() > 1 ? sorted[1].c_str() : "itself", found.size(), expected.size(), all.c_str());
        }
    };
    // Each kind of curve with each other
    check({"y=x^2", "y=x+2"}, v, {{-1, 1}, {2, 4}});
    check({"y=x^2", "x=y^2"}, v, {{0, 0}, {1, 1}});
    check({"x=2", "y=-3"}, v, {{2, -3}});
    check({"x^2+y^2=25", "y=x+1"}, v, {{-4, -3}, {3, 4}});
    check({"x^2+y^2=25", "x=3"}, v, {{3, -4}, {3, 4}});
    check({"x^2+y^2=25", "(x-6)^2+y^2=25"}, v, {{3, -4}, {3, 4}});
    check({"x^2+y^2=4", "(t,t^2)"}, v, {}); // t only goes to 1
    check({"(3cos(2pi t),3sin(2pi t))", "y=x"}, v, {{-3 / r2, -3 / r2}, {3 / r2, 3 / r2}});
    check({"(3cos(2pi t),3sin(2pi t))", "(4t,4-4t)"}, v, {{2 - 1 / r2, 2 + 1 / r2}, {2 + 1 / r2, 2 - 1 / r2}});
    check({"(3cos(2pi t),3sin(2pi t))", "x y=0"}, v, {{-3, 0}, {0, -3}, {0, 3}, {3, 0}});
    check({"r=2+0theta", "y=0"}, v, {{-2, 0}, {2, 0}});
    check({"y=sin(x)", "y=0"}, v, {{-3 * pi, 0}, {-2 * pi, 0}, {-pi, 0}, {0, 0}, {pi, 0}, {2 * pi, 0}, {3 * pi, 0}});
    check({"y=x", "y=1", "y=2", "x=-1"}, v, {{-1, -1}, {1, 1}, {2, 2}});
    // Steep ones, and those that touch without crossing
    check({"y=tan(x)", "y=1", "x=0"}, {0, 0, 0.005, 0.005, 1000, 800}, {{pi / 4 - pi, 1}, {0, 0}, {pi / 4, 1}});
    check({"y=1000x", "y=2"}, v, {{0.002, 2}});
    check({"y=e^x", "y=5"}, v, {{std::log(5), 5}});
    check({"y=x^2", "y=0"}, v, {{0, 0}}, 1e-3);
    check({"y=x^2", "y=2x-1"}, v, {{1, 1}}, 1e-3);
    check({"y=(x-1)^4", "y=0"}, v, {{1, 0}}, 0.05);
    check({"y=x^3", "y=0"}, v, {{0, 0}}, 1e-3);
    check({"x^2+y^2=25", "y=5"}, v, {{0, 5}}, 1e-3);
    check({"x^2+y^2=25", "(x-8)^2+y^2=9"}, v, {{5, 0}}, 1e-3);
    check({"y=|x-1|", "y=0"}, v, {{1, 0}});
    check({"y=x^2+0.001", "y=0"}, v, {});
    check({"y=x^2-0.0004", "y=0"}, v, {{-0.02, 0}, {0.02, 0}});
    // Ends, holes, jumps and poles
    check({"y=sqrt(x)", "y=0"}, v, {{0, 0}}, 1e-3);
    check({"y=x{x<1}", "y=0.5"}, v, {{0.5, 0.5}});
    check({"y=x{x<1}", "y=2"}, v, {});
    check({"x^2+y^2=25{x>0}", "y=x+1"}, v, {{3, 4}});
    check({"y=1/x", "y=0"}, v, {});
    check({"y=1/x", "x=0"}, v, {});
    check({"y=floor(x)", "y=0.5"}, v, {});
    check({"y=floor(x)", "x=0.5"}, v, {{0.5, 0}});
    check({"y=tan(x)", "y=0"}, {0, 0, 0.005, 0.005, 1000, 800}, {{0, 0}});
    // Running along each other
    check({"y=x", "y=x"}, v, {});
    check({"y=2x+1", "2y=4x+2"}, v, {});
    check({"y=sin(x)^2", "y=1-cos(x)^2"}, v, {});
    check({"x^2+y^2=9", "(3cos(2pi t),3sin(2pi t))"}, v, {});
    check({"x^2+y^2=9", "r=3+0theta"}, v, {});
    check({"y=x{x>0}", "y=x"}, v, {});
    // Inequalities have edges, and lists several lines
    check({"y<x", "y>=2-x"}, v, {{1, 1}});
    check({"y=[1,2]x", "y=2"}, v, {{0, 0}, {1, 2}, {2, 2}});
    check({"y=[1...60]x"}, v, {{0, 0}});
    // Accurate even where numbers have few digits left, and with other axes
    check({"y=x^2", "y=2"}, {r2, 2, 1e-10, 1e-10, 1000, 800}, {{r2, 2}}, 0.01);
    check({"y=x^2", "y=1000"}, {1, 1, 0.01, 0.01, 1000, 800, true, true}, {{std::sqrt(1000), 1000}});
    check({"y=x^2", "y=2x"}, {0, 0, 1e4, 1e8, 1000, 800}, {{0, 0}}, 1);
    // Too many to tell apart
    check({"y=sin(1000x)", "y=0"}, v, {});
    check({"y=sin(1000x)", "x^2+y^2=1"}, v, {});
    check({"y=sin(50x)", "y=0"}, v, {});
    CHECK(meeting({"y=sin(20x)", "y=0"}, v).size() == 127, "close together, but not too close");

    // Plots from slightly different views, as while panning
    const Analysis line = one("y=x"), other = one("y=2-x");
    const PlottedCurve moved{other.curve, std::make_shared<Geometry>(plot(*other.curve, {3, 2, 0.03, 0.03, 1000, 800}))};
    const auto found = intersections({line.curve, std::make_shared<Geometry>(plot(*line.curve, v))}, {&moved, 1});
    CHECK(found.size() == 1 && near(found[0].x, 1) && near(found[0].y, 1), "plots from different views");

    // Kept up to date by the plotter
    Plotter plotter([] {});
    auto wait = [&] {
        for (int i = 0; i < 5000 && !plotter.idle(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        const auto now = plotter.intersections();
        return now ? int(now->size()) : -1;
    };
    plotter.request(1, one("y=x^2").curve, v);
    plotter.request(2, one("y=1").curve, v);
    CHECK(wait() == -1, "nothing selected");
    plotter.intersect(1);
    CHECK(wait() == 2, "selected");
    plotter.request(2, one("y=-1").curve, v);
    CHECK(wait() == 0, "the other one moved");
    plotter.request(3, one("y=x").curve, v);
    CHECK(wait() == 2, "a new one");
    plotter.remove(3);
    CHECK(wait() == 0, "removed again");
    plotter.intersect(-1);
    CHECK(wait() == -1, "nothing selected any more");
}

static bool sameBits(const Geometry& a, const Geometry& b) {
    auto same = [](const auto& x, const auto& y) {
        return x.size() == y.size() &&
               (x.empty() || !std::memcmp(x.data(), y.data(), x.size() * sizeof x[0]));
    };
    return same(a.segments, b.segments) && same(a.triangles, b.triangles) &&
           same(a.parameters, b.parameters) && a.ends == b.ends && a.originX == b.originX &&
           a.originY == b.originY && a.unitsX == b.unitsX && a.unitsY == b.unitsY &&
           a.logX == b.logX && a.logY == b.logY;
}

static void testPacking() {
    for (const char* text : {"x^2", "tan(x)", "sin(200x)", "x^2+y^2=25", "y<sin(x)", "sin(x y)>0.2",
                             "1<x^2+y^2<=9", "(cos(20t),sin(31t))", "r=theta", "[1...5]x", "y=0", "x=2",
                             "y=sqrt(-1-x^2)", "sin(x)+cos(y)=0.5{x>0}"})
        for (const View& v : {View{0, 0, 0.01, 0.01, 1300, 900}, View{-1e6, 3, 1e-9, 2, 700, 500},
                              View{1, 1, 0.01, 0.01, 700, 500, true, true}}) {
            const Geometry g = plot(*one(text).curve, v);
            const PackedGeometry packed(g);
            CHECK(sameBits(packed.unpack(), g), "%s changed by packing", text);
            const std::size_t raw = g.segments.size() * sizeof(Segment) +
                                    g.triangles.size() * sizeof(Vertex);
            CHECK(raw < 20000 || packed.bytes() * 3 < raw, "%s: %zu bytes, packed %zu", text, raw,
                  packed.bytes());
        }
    // Whatever numbers there are, not only the kind that plots have.
    Geometry g;
    unsigned seed = 1;
    auto number = [&] {
        seed = seed * 1664525 + 1013904223;
        const float choices[] = {0.f, -0.f, 1.f, 1e-40f, -3e38f, std::bit_cast<float>(seed & 0xff7fffff)};
        return choices[(seed >> 8) % 6];
    };
    for (int i = 0; i < 3000; ++i) {
        g.segments.push_back({number(), number(), number(), number(), 0, float(i / 1000 % 2)});
        g.parameters.emplace_back(number(), number());
        for (int k = 0; k < 3; ++k) g.triangles.push_back({number(), number()});
    }
    g.ends = {1000, 3000};
    measureRuns(g);
    CHECK(sameBits(PackedGeometry(g).unpack(), g), "arbitrary numbers changed by packing");
    CHECK(sameBits(PackedGeometry(Geometry{}).unpack(), Geometry{}), "nothing to pack");
}

// Whatever the zoom, the numbers that are shown must belong together.
static void testTracing() {
    struct Shown {
        double x = NAN, y = NAN, t = NAN;
        std::string text = "nothing";
    };
    auto shown = [](const char* s, const View& v, double x, double y) {
        const Curve curve = *one(s).curve;
        const Geometry g = plot(curve, v);
        Shown r;
        if (const auto found = trace(curve, &g, v, x, y, 12, true)) {
            r.text = found->text;
            if (std::sscanf(r.text.c_str(), "(%lf, (%lf, %lf))", &r.t, &r.x, &r.y) != 3)
                r.t = NAN, std::sscanf(r.text.c_str(), "(%lf, %lf)", &r.x, &r.y);
        }
        return r;
    };
    auto check = [](const char* s, const Shown& r, double difference, double tolerance) {
        CHECK(std::fabs(difference) <= tolerance, "%s: %s is off by %g", s, r.text.c_str(), difference);
    };
    for (const double units : {1e-9, 0.02, 2.0, 300.0}) {
        const View v{520, 0, units, units, 940, 800};
        const double x = 520 + 3.7234 * units;
        const Shown r = shown("sin(x)", v, x, std::sin(x));
        check("sin(x)", r, r.y - std::sin(r.x), 1e-5);
        CHECK(std::fabs(r.x - x) < 0.1 * units, "sin(x): %s isn't under the mouse", r.text.c_str());
    }
    CHECK(shown("sin(x)", View{0, 0, 2, 2, 940, 800}, 101.93, 3).text == "(101.9, 0.979715)", "got %s",
          shown("sin(x)", View{0, 0, 2, 2, 940, 800}, 101.93, 3).text.c_str());
    // The function's value right at the mouse can be far away where it's steep.
    const View flat{0, 0, 0.5, 0.01, 940, 800};
    Shown r = shown("sin(x)", flat, 40.2, 0.52);
    CHECK(std::fabs(r.x - 40.2) < 6, "steep: %s", r.text.c_str());
    check("steep", r, r.y - std::sin(r.x), 1e-3);
    r = shown("x=sin(y)", View{0, 0, 2, 2, 940, 800}, 1, 101.93);
    check("x=sin(y)", r, r.x - std::sin(r.y), 1e-5);
    for (const double units : {0.02, 1.0}) {
        r = shown("x^2+y^2=25", View{0, 0, units, units, 940, 800}, 3.05, 4.05);
        check("circle", r, std::hypot(r.x, r.y) - 5, 1e-4);
        r = shown("(3cos(2pi t),3sin(2pi t))", View{0, 0, units, units, 940, 800}, 0.1, 3);
        check("parametric x", r, r.x - 3 * std::cos(2 * std::numbers::pi * r.t), 1e-4);
        check("parametric y", r, r.y - 3 * std::sin(2 * std::numbers::pi * r.t), 1e-4);
    }
    r = shown("x^2", View{2, 4, 0.01, 0.01, 940, 800, true, true}, 105, 11000);
    check("log axes", r, r.y / (r.x * r.x) - 1, 1e-4);
    r = shown("x-10^12", View{1e12, 0, 0.01, 0.01, 940, 800}, 1e12 + 1.2345, 1.2345);
    check("far from the origin", r, r.y - (r.x - 1e12), 1e-5);
    r = shown("sqrt(x)", View{0, 0, 1, 1, 940, 800}, 0.0004, 0);
    check("end of the domain", r, r.y - std::sqrt(r.x), 1e-4);
    CHECK(shown("1/x", View{0, 0, 0.02, 0.02, 940, 800}, 3, 5).text == "nothing", "nothing is near");

    // While the plot of a changed curve isn't there yet
    const View v{0, 0, 0.02, 0.02, 940, 800};
    const Geometry old = plotOf("[1,2,3]x", v);
    CHECK(!trace(*one("(t,3)").curve, &old, v, 1, 2, 12, true), "an outdated plot is ignored");

    CHECK(exactNumber(std::cos(std::numbers::pi / 2), 0.02) == "0", "rounding errors aren't shown");
    CHECK(exactNumber(1.23456789, 50) == "1.23457" && exactNumber(2, 50) == "2", "calculated numbers");
    CHECK(exactNumber(3e-9, 0.02, 2e-8) == "0" && exactNumber(3e-9, 0.02) == "3e-09", "small ones");
    CHECK(readoutNumber(1234.5678, 0.02) == "1234.568" && readoutNumber(-0.0001, 0.02) == "0", "rounded to pixels");
}

// Curves that go up and down more than once per pixel are drawn as rectangles.
static void testBands() {
    const View v{0, 0, 0.02, 0.02, 900, 600};
    auto bands = [&](const char* s, const View& view) {
        std::vector<Segment> found;
        for (const Segment& segment : plotOf(s, view).segments)
            if (segment.kind == kFilled) found.push_back(segment);
        return found;
    };
    const auto wave = plotOf("5sin(1000x)", v).segments;
    CHECK(wave.size() == 1 && wave[0].kind == kFilled && std::fabs(wave[0].ay + 250) < 0.01 &&
              std::fabs(wave[0].by - 250) < 0.01 && wave[0].ax < -450 && wave[0].bx > 450,
          "a plain wave has %zu segments", wave.size());
    const auto sideways = bands("x=3cos(5000y)", v);
    CHECK(sideways.size() == 1 && std::fabs(sideways[0].bx - 150) < 0.01 && sideways[0].by > 300,
          "a wave along y");

    struct Case {
        const char* text;
        double (*f)(double);
        double tolerance; // pixels
    };
    for (const Case& c : {Case{"x sin(3000x)", [](double x) { return x * std::sin(3000 * x); }, 1},
                          Case{"sin(1000x)/x", [](double x) { return std::sin(1000 * x) / x; }, 1},
                          Case{"sin(1000x)^2+x", [](double x) { return std::pow(std::sin(1000 * x), 2) + x; }, 1},
                          Case{"1/x+sin(2000x)", [](double x) { return 1 / x + std::sin(2000 * x); }, 1},
                          Case{"sin(1000x)+sin(1414x)", [](double x) { return std::sin(1000 * x) + std::sin(1414 * x); }, 2}}) {
        const auto found = bands(c.text, v);
        double most = 0;
        std::size_t compared = 0;
        for (const Segment& s : found) {
            if (s.ax < -400 || s.bx > 400 || s.bx - s.ax > 1.5 || s.ay < -300 || s.by > 300) continue;
            double low = INFINITY, high = -INFINITY;
            for (int i = 0; i <= 20000; ++i) {
                const double y = c.f((s.ax + (s.bx - s.ax) * i / 20000.) * 0.02) / 0.02;
                low = std::min(low, y), high = std::max(high, y);
            }
            most = std::max({most, std::fabs(low - s.ay), std::fabs(high - s.by)});
            ++compared;
        }
        CHECK(compared > 50 && most < c.tolerance, "%s: %zu bands, off by up to %g", c.text, compared, most);
    }

    // Where a curve jumps, a band would connect what isn't.
    CHECK(bands("floor(x)+sin(1000x)", v).empty() && bands("{x<1:sin(1000x),3}", v).empty() &&
              bands("tan(x)+sin(1000x)", v).empty() && bands("1/sin(1000x)", v).empty(),
          "bands across jumps");
    for (const Segment& s : bands("1/x+sin(2000x)", v))
        CHECK(!(s.ax < 0 && s.bx > 0), "a band across a pole");
    for (const Segment& s : bands("5sin(1000x){x>1}", v))
        CHECK(s.ax >= 49, "a band outside of the restriction, at %g", s.ax);
    CHECK(!bands("5sin(1000x){x>1}", v).empty(), "no bands with a restriction");
    CHECK(bands("5sin(x)", v).empty() && bands("int_0^1 sin(1000x t) dt", v).empty(), "needless bands");
    const std::vector<Input> plain{Input{"5sin(1000x)"}};
    CHECK(plot(*analyze(plain, false, false)[0].curve, v).segments.size() > 1,
          "bands without simplification");
    const auto degrees = plot(*analyze(plain, true)[0].curve, v).segments;
    CHECK(degrees.size() > 100, "in degrees, it's a normal curve");

    // Hovering finds a place in the band where the curve really is.
    const Curve curve = *one("5sin(1000x)").curve;
    const Geometry g = plot(curve, v);
    for (const double y : {-4.5, 0.3, 2.0}) {
        const auto found = trace(curve, &g, v, 3.01, y, 12, false);
        CHECK(found && std::fabs(found->y - y) < 0.02 && std::fabs(found->x - 3.01) < 0.03 &&
                  std::fabs(5 * std::sin(1000 * found->x) - found->y) < 1e-6,
              "hovering at %g: %s", y, found ? found->text.c_str() : "nothing");
    }
    CHECK(!trace(curve, &g, v, 3, 5.5, 12, false), "hovering above the band");
}

static void testParallel() {
    std::vector<std::atomic<int>> calls(3000);
    parallelFor(30, [&](std::size_t i) {
        std::this_thread::sleep_for(std::chrono::microseconds(20)); // so that others help
        parallelFor(100, [&](std::size_t k) { ++calls[100 * i + k]; });
    });
    CHECK(std::all_of(calls.begin(), calls.end(), [](int n) { return n == 1; }), "everything is done once");

    // The threads must not make a difference, also where the budget runs out.
    const View v{0, 0, 0.01, 0.01, 1280, 800};
    for (const char* s : {"sin(1000x)", "sin(x y)>0.2", "sum_{n=1}^{50} sin(n x)/n", "(20t cos(400t),20t sin(300t))"}) {
        const Geometry a = plotOf(s, v);
        const InBackground background;
        const Geometry b = plotOf(s, v);
        auto same = [](const auto& p, const auto& q) {
            return p.size() == q.size() && (p.empty() || !std::memcmp(p.data(), q.data(), p.size() * sizeof p[0]));
        };
        CHECK(same(a.segments, b.segments) && same(a.triangles, b.triangles) && a.ends == b.ends,
              "%s: threads change the plot", s);
    }

    Plotter plotter([] {});
    plotter.request(1, one("sin(x)").curve, v);
    plotter.waitForPlots(std::chrono::seconds(20));
    CHECK(plotter.idle() && plotter.result(1), "waiting for a plot");

    Stop stop;
    stop.now();
    std::atomic<int> count = 0;
    {
        const Stoppable stoppable(stop);
        parallelFor(1000, [&](std::size_t) { ++count; });
        CHECK(count == 0 && stopped(), "stopping");
        for (const char* s : {"sin(x y)>0.2", "sin(200x)", "x^2+y^2=25", "(cos(20t),sin(31t))"}) plotOf(s, v);
    }
    CHECK(!stopped(), "still stopped");
    std::thread background;
    {
        const Urgent urgent;
        background = std::thread([&] {
            const InBackground inBackground;
            parallelFor(1000, [&](std::size_t) { ++count; });
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        CHECK(count == 0, "something in the background didn't pause");
    }
    background.join();
    CHECK(count == 1000, "it didn't go on after that");
}

// Slow curves have less detail while they change.
static void testDrafts() {
    const View v{0, 0, 0.02, 0.02, 700, 500};
    const Plotter* self = nullptr;
    std::mutex mutex;
    std::vector<std::shared_ptr<const Geometry>> seen;
    Plotter plotter([&] {
        std::lock_guard lock(mutex);
        seen.push_back(self->result(1));
    });
    self = &plotter;
    auto wait = [&] {
        for (int i = 0; i < 4000 && !plotter.idle(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        return plotter.idle();
    };
    auto wasSeen = [&](const Geometry& g) {
        std::lock_guard lock(mutex);
        return std::any_of(seen.begin(), seen.end(), [&](const auto& s) { return s && sameBits(*s, g); });
    };
    auto curve = [](int i) { return one("sin(x y)=0." + std::to_string(i)).curve; };
    plotter.setPace(std::chrono::nanoseconds(1));
    plotter.request(1, curve(1), v);
    CHECK(wait() && sameBits(*plotter.result(1), plot(*curve(1), v)), "the first, in full");
    for (int i = 2; i < 6; ++i) plotter.request(1, curve(i), v);
    plotter.waitForPlots(std::chrono::seconds(20));
    CHECK(wait() && sameBits(*plotter.result(1), plot(*curve(5), v)), "the last, in full");
    CHECK(wasSeen(plot(*curve(5), v, 0.5)) || wasSeen(plot(*curve(5), v, 0.25)), "no draft");
    // Drafts aren't remembered as if they were the real thing.
    plotter.request(1, curve(6), v);
    plotter.request(1, curve(5), v);
    CHECK(wait() && sameBits(*plotter.result(1), plot(*curve(5), v)), "back to an earlier one");

    plotter.setPace(std::chrono::seconds(100));
    plotter.request(1, curve(7), v);
    CHECK(wait() && sameBits(*plotter.result(1), plot(*curve(7), v)), "with enough time");
    CHECK(!wasSeen(plot(*curve(7), v, 0.5)), "a needless draft");
    plotter.setPace(std::chrono::nanoseconds(1));
    plotter.request(1, curve(8), v);
    plotter.waitForPlots(std::chrono::seconds(20));
    plotter.remove(1); // while it may be getting the rest of the detail
    CHECK(wait() && !plotter.result(1), "removing a draft");
}

// What's not needed anymore doesn't hold up what is.
static void testStopping() {
    using Clock = std::chrono::steady_clock;
    const View v{0, 0, 0.02, 0.02, 700, 500};
    std::atomic<int> results = 0;
    Plotter plotter([&] { ++results; });
    auto wait = [&] {
        const auto start = Clock::now();
        while (!plotter.idle() && Clock::now() - start < std::chrono::seconds(20))
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return Clock::now() - start;
    };
    auto sum = [](int terms) { return one("sum_{n=1}^{" + std::to_string(terms) + "}sin(n x y)=1").curve; };
    plotter.request(1, sum(1000000), v); // takes a minute
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    plotter.request(1, one("x^2").curve, v);
    CHECK(wait() < std::chrono::seconds(5) && sameBits(*plotter.result(1), plot(*one("x^2").curve, v)), "the next one waits");
    plotter.request(1, sum(1000000), v);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    plotter.remove(1); // or the end of this function would wait for it

    // Nothing incomplete is shown or remembered.
    const auto slow = sum(3000);
    for (int i = 0; i < 4; ++i) {
        plotter.request(2, slow, v);
        std::this_thread::sleep_for(std::chrono::milliseconds(5 + 10 * i));
        plotter.request(2, one("x+" + std::to_string(i)).curve, v);
        if (i % 2) wait();
    }
    plotter.request(2, slow, v);
    wait();
    CHECK(plotter.result(2) && sameBits(*plotter.result(2), plot(*slow, v)), "a plot has gaps after stopping");

    // While something moves, older ones are still shown.
    results = 0;
    const auto start = Clock::now();
    for (int i = 0; results < 2 && Clock::now() - start < std::chrono::seconds(20); ++i) {
        plotter.request(3, one("sum_{n=1}^{300}sin(n x y)=1+" + std::to_string(i) + "/10000").curve, v);
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
    }
    CHECK(results >= 2, "nothing is shown until it stops moving");
    plotter.remove(3);
}

static void testPlotCache() {
    const View v{0, 0, 0.01, 0.01, 700, 500};
    auto curve = [](int i) { return one("x+" + std::to_string(i)).curve; };
    const auto plotted = std::make_shared<const PackedGeometry>(plot(*curve(0), v));
    PlotCache cache;
    cache.add(curve(1), v, 1, plotted);
    CHECK(cache.find(*curve(1), v, 1) && !cache.find(*curve(2), v, 1), "found by what it shows");
    CHECK(!cache.find(*curve(1), v, 2), "found with another detail");
    View other = v;
    other.cx = 0.5;
    CHECK(cache.find(*curve(1), other, 1)->view == v, "a small pan");
    other.cx = 3;
    CHECK(!cache.find(*curve(1), other, 1), "too far away");
    cache.add(curve(1), other, 1, plotted);
    other.cx = 2.5;
    CHECK(cache.find(*curve(1), other, 1)->view.cx == 3, "the closest one");
    other = v;
    other.unitsX *= 1.1;
    CHECK(!cache.find(*curve(1), other, 1), "another scale");
    other = v;
    other.logX = true;
    CHECK(!cache.find(*curve(1), other, 1), "another kind of axis");

    const std::size_t before = cache.bytes();
    cache.add(curve(1), v, 1, plotted);
    CHECK(cache.bytes() == before, "the same one twice");
    const std::size_t each = before / 2;
    PlotCache small(each * 10, each * 4);
    small.add(curve(0), v, 1, plotted);
    small.keep(*curve(0), v, 1);
    for (int i = 1; i < 100; ++i) small.add(curve(i), v, 1, plotted);
    CHECK(small.bytes() <= each * 10, "%zu bytes, with a limit of %zu", small.bytes(), each * 10);
    CHECK(small.find(*curve(0), v, 1).has_value(), "one to keep is gone");
    CHECK(small.find(*curve(99), v, 1) && !small.find(*curve(50), v, 1), "the oldest go first");
    for (int i = 90; i < 100; ++i) small.keep(*curve(i), v, 1);
    small.add(curve(100), v, 1, plotted);
    for (int i = 101; i < 200; ++i) small.add(curve(i), v, 1, plotted);
    CHECK(!small.find(*curve(0), v, 1) && small.find(*curve(99), v, 1), "too many to keep");
    CHECK(small.find(*curve(199), v, 1).has_value(), "no room for new ones");

    // Of a line that's gone, only what undoing that brings back is left.
    PlotCache lines;
    for (int i = 0; i < 10; ++i) lines.add(curve(i), v, 1, plotted, i % 2);
    lines.keep(*curve(3), v, 1), lines.keep(*curve(5), v, 1), lines.keep(*curve(4), v, 1);
    CHECK(lines.forget(1).size() == 4, "how many plots of a line are forgotten");
    CHECK(lines.find(*curve(5), v, 1) && !lines.find(*curve(3), v, 1) && !lines.find(*curve(9), v, 1), "which plots are forgotten");
    for (int i = 0; i < 10; i += 2) CHECK(lines.find(*curve(i), v, 1).has_value(), "a plot of another line is gone");
    CHECK(lines.bytes() > 5.9 * each && lines.bytes() < 6.1 * each, "%zu bytes for 6 plots with %zu", lines.bytes(), each);
    CHECK(lines.clear().size() == 6 && lines.bytes() == 0 && !lines.find(*curve(4), v, 1), "an empty cache");
    lines.add(curve(4), v, 1, plotted);
    CHECK(lines.find(*curve(4), v, 1).has_value(), "using it again");
}

static void testRemembering() {
    const View v{0, 0, 0.02, 0.02, 700, 500};
    std::atomic<int> results = 0;
    Plotter plotter([&] { ++results; });
    auto wait = [&](auto done) {
        for (int i = 0; i < 2000 && !done(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        return done();
    };
    const auto a = one("x^2").curve, b = one("sin(x y)=0.1").curve;
    auto shows = [&](const std::shared_ptr<const Curve>& curve, const View& view) {
        const auto g = plotter.result(1);
        return g && sameBits(*g, plot(*curve, view));
    };
    plotter.request(1, a, v);
    CHECK(wait([&] { return plotter.idle(); }) && shows(a, v), "the first");
    plotter.request(1, b, v);
    CHECK(wait([&] { return plotter.idle(); }) && shows(b, v), "the second");
    // Packing happens just after.
    CHECK(wait([&] { return plotter.request(1, a, v), plotter.idle(); }) && shows(a, v), "back");
    View panned = v;
    panned.cx = 0.3;
    CHECK(plotter.request(1, one("x^2").curve, panned) == v && plotter.idle() && shows(a, v),
          "an equal curve after a small pan");
    // One that was asked for earlier mustn't replace it when it's done.
    const auto slow = one("int_x^y sin(t^2) dt=0.3").curve;
    plotter.request(1, slow, v);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    plotter.request(1, b, v);
    CHECK(wait([&] { return shows(b, v); }), "back while something else is plotted");
    CHECK(wait([&] { return plotter.idle(); }) && shows(b, v), "a late result");

    const auto lines = std::make_shared<const PlottedLines>(
        PlottedLines{{Input{"a = 1"}, Input{"y=x/a"}, Input{"y=a"}}, {true, true, false}});
    std::vector<Upcoming> upcoming;
    for (int i = 0; i < 50; ++i) upcoming.push_back({lines, v, 0, "a = " + std::to_string(i)});
    const int count = results;
    plotter.prepare(upcoming, 20);
    CHECK(wait([&] { return plotter.prepared(); }), "preparing");
    CHECK(results == count, "nothing new to show");
    for (int i : {0, 20, 49}) {
        const auto curve = analyze({"a = " + std::to_string(i), "y=x/a"})[1].curve;
        plotter.request(1, curve, v);
        CHECK(plotter.idle() && shows(curve, v), "prepared %d", i);
    }
    plotter.request(1, one("y=7").curve, v);
    CHECK(!plotter.idle() || results > count, "hidden lines aren't prepared");

    // Asking for what's being prepared.
    const auto same = std::make_shared<const PlottedLines>(
        PlottedLines{{Input{"int_x^y cos(t^2) dt=0.3"}}, {true}});
    plotter.prepare({Upcoming{same, v}});
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const auto curve = one("int_x^y cos(t^2) dt=0.3").curve;
    plotter.request(1, curve, v);
    CHECK(wait([&] { return plotter.idle() && plotter.prepared(); }) && shows(curve, v),
          "asked for while preparing");
    plotter.prepare(upcoming);
    plotter.prepare({});
    CHECK(wait([&] { return plotter.prepared(); }), "nothing left to prepare");

    plotter.remember(false);
    plotter.prepare(upcoming);
    CHECK(plotter.prepared(), "preparing without remembering");
    for (int i = 0; i < 2; ++i) {
        const int before = results;
        plotter.request(1, a, v);
        CHECK(wait([&] { return plotter.idle(); }) && shows(a, v), "without remembering");
        CHECK(wait([&] { return results > before; }), "calculated every time");
    }
    plotter.remember(true);
    CHECK(wait([&] { return plotter.request(1, a, v), plotter.idle(); }) && shows(a, v), "on again");

    // Lines that are gone, and other files, while there's something to do
    plotter.remember(true);
    plotter.request(2, slow, v);
    plotter.request(3, b, v);
    plotter.forget(2);
    CHECK(!plotter.result(2), "a line that's gone still has a plot");
    CHECK(wait([&] { return plotter.idle(); }) && plotter.result(3), "the others stay");
    for (int i = 0; i < 20; ++i) {
        plotter.prepare(upcoming, 20);
        plotter.request(1, i % 2 ? a : b, v);
        plotter.request(2, i % 2 ? slow : a, v);
        if (i % 3 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        i % 4 ? plotter.forget(1) : plotter.clear();
    }
    plotter.clear();
    CHECK(plotter.idle() && !plotter.result(1) && !plotter.result(2) && !plotter.result(3), "a plotter that was cleared");
    plotter.request(1, a, v);
    CHECK(wait([&] { return plotter.idle(); }) && shows(a, v), "using it again");
    plotter.remember(false);
    plotter.request(1, b, v);
    CHECK(wait([&] { return plotter.idle(); }) && shows(b, v), "without remembering");
}

static void testHistory() {
    auto row = [](int id, const char* text) {
        History::Entry e{id, {}};
        e.data.input.text = text;
        return e;
    };
    auto rows = [](auto... entries) { return History::State{{entries...}, {}}; };
    auto text = [](const History::State& s) {
        std::string all;
        for (const auto& e : s.rows) all += std::to_string(e.id) + e.data.input.text + " ";
        return all;
    };
    History h;
    h.reset(rows(row(0, "x")));
    CHECK(!h.canUndo() && !h.canRedo(), "new history");
    h.record(rows(row(0, "x")), 1);
    CHECK(!h.canUndo(), "nothing changed");
    h.record(rows(row(0, "x"), row(1, "")), 1);  // added
    h.record(rows(row(0, "x"), row(1, "a")), 1); // typing is separate from adding
    h.record(rows(row(0, "x"), row(1, "ab")), 1);
    h.record(rows(row(0, "x"), row(1, "abc")), 2);
    h.record(rows(row(1, "abc")), 2); // deleted
    CHECK(text(h.undo()) == "0x 1abc ", "undo deleting");
    CHECK(text(h.undo()) == "0x 1ab ", "undo typing");
    CHECK(text(h.undo()) == "0x 1 ", "typing together is one step");
    CHECK(text(h.redo()) == "0x 1ab ", "redo");
    CHECK(text(h.undo()) == "0x 1 " && text(h.undo()) == "0x " && !h.canUndo(), "undo adding");
    for (int i = 0; i < 4; ++i) h.redo();
    CHECK(!h.canRedo(), "redo everything");
    h.undo();
    h.record(rows(row(0, "y"), row(1, "abc")), 2);
    CHECK(!h.canRedo() && text(h.undo()) == "0x 1abc ", "a change replaces what was undone");
    h.record(rows(row(0, "xx"), row(1, "abc")), 5);
    h.record(rows(row(0, "x"), row(1, "abc")), 5);
    CHECK(text(h.undo()) == "0x 1ab ", "changing back isn't a step");

    h.reset(rows(row(0, "x")));
    h.record(rows(row(0, "x"), row(1, "a")), 1);
    h.record(rows(row(0, "x"), row(1, "ab")), 1);
    CHECK(text(h.undo()) == "0x " && text(h.redo()) == "0x 1ab ", "a new line is one step");
    h.undo();
    h.record(rows(row(0, "x"), row(1, "a")), 2);
    h.record(rows(row(0, "x")), 2);
    CHECK(!h.canUndo(), "typing and erasing a line isn't a step");

    h.reset(rows(row(0, "a = 1")));
    h.record(rows(row(0, "a = 1"), row(1, "")), 1);
    h.amend(0, "a = 1", "a = 2");
    h.record(rows(row(0, "a = 2"), row(1, "")), 1);
    CHECK(text(h.undo()) == "0a = 2 " && !h.canUndo(), "playing sliders aren't undone");
    History::Entry fast = row(0, "a = 2"), once = fast;
    fast.data.slider.speed = 2;
    once.data.slider.playback = Playback::Once;
    h.reset(rows(row(0, "a = 2")));
    h.record(rows(fast), 1);
    h.record(rows(once), 2);
    CHECK(h.undo().rows[0].data.slider.speed == 2 && h.canUndo(), "undo a playback mode");
    CHECK(h.undo().rows[0].data.slider.speed == 1 && !h.canUndo(), "undo a speed");
    for (int i = 0; i < 1000; ++i) h.record(rows(row(0, std::to_string(i).c_str())), 10 + i);
    int steps = 0;
    for (; h.canUndo(); h.undo()) ++steps;
    CHECK(steps == 200, "%d steps kept", steps);
}

static void testViewHistory() {
    auto state = [](const char* text, double cx, double units = 1) {
        History::Entry e{0, {}};
        e.data.input.text = text;
        View v;
        v.cx = cx;
        v.unitsX = v.unitsY = units;
        return History::State{{e}, v};
    };
    auto is = [](const History::State& s, const char* text, double cx) {
        return s.rows[0].data.input.text == text && s.view.cx == cx;
    };
    History h;
    h.reset(state("x", 0));
    History::State resized = state("x", 0);
    resized.view.width = 500;
    CHECK(!h.record(resized, 1) && !h.canUndo(), "resizing the window isn't a step");
    h.record(state("x", 1), 1);
    h.record(state("x", 2), 1);
    h.record(state("x", 2, 3), 2);
    CHECK(is(h.undo(), "x", 2) && h.present().view.unitsX == 1, "undo zooming");
    CHECK(is(h.undo(), "x", 0) && !h.canUndo(), "one drag is one step");
    CHECK(is(h.redo(), "x", 2), "redo moving");
    h.record(state("x", 5), 3);
    CHECK(!h.canRedo(), "moving replaces moves that were undone");
    h.record(state("x", 7), 4);
    h.record(state("x", 5 + 1e-12), 4);
    CHECK(is(h.undo(), "x", 2), "moving away and back isn't a step");

    h.reset(state("x", 0));
    h.record(state("xy", 0), 1);
    h.record(state("xy", 1), 1);
    h.record(state("xyz", 1), 1);
    CHECK(is(h.undo(), "xy", 1) && is(h.undo(), "xy", 0) && is(h.undo(), "x", 0),
          "moving is separate from typing");

    // Looking around after undoing doesn't lose what was undone.
    h.record(state("x", 4), 2);
    h.record(state("x", 5), 2);
    CHECK(is(h.redo(), "xy", 5), "redo typing in the new view");
    CHECK(is(h.redo(), "xy", 1) && is(h.redo(), "xyz", 1) && !h.canRedo(), "redo the rest");
    h.undo(), h.undo(), h.undo();
    CHECK(is(h.present(), "x", 5) && is(h.undo(), "x", 0), "undo moving afterwards");
    h.record(state("x", 8), 3);
    CHECK(is(h.redo(), "xy", 8), "the undone move is replaced, but not the typing");
    h.undo();
    h.record(state("x", 9), 4);
    h.record(state("x", 8), 4);
    CHECK(is(h.present(), "x", 8) && is(h.redo(), "xy", 8), "back in place, with typing to redo");
    h.undo();
    h.record(state("a", 8), 5);
    CHECK(!h.canRedo(), "typing replaces everything that was undone");

    h.reset(state("x", 0));
    h.record(state("xy", 0), 1);
    h.record(state("xy", 1), 2);
    h.undo();
    h.amendView(state("", 3).view);
    CHECK(is(h.undo(), "x", 3) && is(h.redo(), "xy", 3) && is(h.redo(), "xy", 1),
          "a view that changed by itself");
    for (int i = 0; i < 1000; ++i) h.record(state("xy", 10 + i), 10 + i);
    int steps = 0;
    for (; h.canUndo(); h.undo()) ++steps;
    CHECK(steps == 200, "%d steps with moves kept", steps);
}

static void testPlaying() {
    Slider s;
    s.min = 0, s.max = 8; // 2 per second
    auto play = [&](Playback playback, float speed, double from, bool atEnd = false) {
        s.playback = playback;
        s.speed = speed;
        s.play(from, atEnd);
    };
    auto after = [&](double seconds) {
        s.advance(seconds);
        return s.position;
    };
    play(Playback::BackAndForth, 1, 5);
    CHECK(near(after(1), 7) && near(after(1), 8) && near(after(1), 6), "turns around at the maximum");
    CHECK(near(after(4), 0) && near(after(1), 2) && s.playing, "and at the minimum");
    play(Playback::BackAndForth, 0.5f, 5);
    CHECK(near(after(1), 6), "half the speed");

    CHECK(near(after(2), 8) && near(after(2), 6), "on its way back");
    s.playing = false;
    s.play(6, false);
    CHECK(near(after(2), 4), "keeps its direction when paused");

    play(Playback::Repeat, 2, 5);
    CHECK(near(after(0.5), 7) && near(after(0.5), 1) && near(after(0.5), 3), "starts over");
    CHECK(near(after(5), 7) && s.playing, "more than one round at once");
    play(Playback::Repeat, 1, 50);
    CHECK(near(after(1), 2), "starts over from beyond the maximum");

    play(Playback::Once, 1, 5);
    CHECK(near(after(1), 7) && s.playing, "on its way");
    CHECK(near(after(1), 8) && !s.playing, "stops at the maximum");
    play(Playback::Once, 1, 7.9, true);
    CHECK(s.playing && near(after(1), 2), "plays again from the minimum");

    play(Playback::Endless, 1, 7);
    CHECK(near(after(1), 9) && near(after(10), 29) && s.passesMax(), "goes on beyond the maximum");
    s.playing = false;
    CHECK(!s.passesMax(), "only playing goes beyond the maximum");
    s.play(29, true);
    CHECK(near(after(1), 31), "goes on from where it was");

    // Changed while it moves toward the minimum, or is beyond the maximum.
    s.playback = Playback::BackAndForth;
    CHECK(near(after(1), 8) && near(after(1), 6), "comes back from beyond the maximum");
    s.playback = Playback::Repeat;
    CHECK(near(after(0.5), 7), "only goes forward");
}

static void testDocuments() {
    Document d;
    d.view = Document::View{1.0 / 3, -2e-9, 0.02, 1e5};
    d.settings.showMinorGrid = false;
    d.settings.polarGrid = d.settings.degrees = true;
    d.settings.x = {false, true, " time (s)", "pi/2"};
    d.settings.y.label = "h";
    d.file = "/tmp/a b\\c\nd.desmic";
    RowData r;
    r.input = {" y = \\x {x<1} ", {"-pi", "2 pi"}};
    r.style = {-1, {0.1f, 0.2f, 1 / 3.f}, "C_1", 0.5f, 7, LineStyle::Dotted, 0.75f, 20, PointStyle::Cross, true, "p  q", true, PointDrag::X};
    r.visible = false;
    d.rows.push_back(r);
    d.rows.emplace_back();
    d.rows.emplace_back().input.text = "a = 2";
    Slider& slider = d.rows.back().slider;
    slider.text[0] = "0", slider.text[1] = "2 pi", slider.text[2] = "";
    CHECK(!slider.applyText() && near(slider.max, 2 * std::numbers::pi), "slider bounds");
    slider.playback = Playback::Once;
    slider.speed = 0.25f;
    d.rows.emplace_back().input.columns = {{"x_1", {"1", "", " 2"}}, {"y_1", {}}, {"x_1^2", {}}, {"", {"\\"}}};
    d.rows.back().moreStyles.resize(2);
    d.rows.back().style.swatch = 3;
    d.rows.back().moreStyles[1].swatch = 4;
    d.rows.back().moreStyles[1].connect = true;

    std::string error;
    const std::string text = writeDocument(d);
    const auto back = readDocument(text, error);
    CHECK(back && writeDocument(*back) == text, "document changed:\n%s", text.c_str());
    if (!back) return;
    CHECK(back->file == d.file && back->view->cx == 1.0 / 3 && back->view->unitsY == 1e5, "document settings");
    CHECK(back->rows.size() == 4 && back->rows[0].input.text == r.input.text, "row text");
    CHECK(back->rows[0].style.color == r.style.color && back->rows[0].style.labelText == "p  q", "row style");
    CHECK(back->rows[2].slider.max == 2 * std::numbers::pi && back->rows[2].slider.custom, "saved slider");
    CHECK(back->rows[2].slider.playback == Playback::Once && back->rows[2].slider.speed == 0.25f, "saved playback");
    CHECK(text.find("slider-playback once\n") != std::string::npos && text.find("slider-speed 0.25\n") != std::string::npos, "playback in the file");
    d.isFileView = true;
    CHECK(!back->isFileView && readDocument(writeDocument(d), error)->isFileView, "whether the view is the file's");
    d.file.clear();
    CHECK(writeDocument(d).find("file") == std::string::npos, "only the session says so");
    Document plain;
    plain.rows.emplace_back();
    CHECK(writeDocument(plain).find("slider") == std::string::npos, "normal playback isn't written");
    CHECK(back->settings == d.settings && back->rows[0].style == r.style, "settings");
    CHECK(back->rows[3].input == d.rows[3].input && back->rows[3].moreStyles == d.rows[3].moreStyles && back->rows[3].style.swatch == 3, "table");

    CHECK(isFileFor(true, "a/b.desmic3d") && !isFileFor(false, "a/b.desmic3d") && isFileFor(false, "b.desmic") &&
              !isFileFor(true, "b.desmic"), "kinds of files");

    Preferences p;
    p.theme = kDarkTheme;
    p.theme.colors[5] = {0.1f, 0.2f, 0.3f};
    p.plainInput = true;
    p.expressionSize = 27;
    p.simplify = false;
    p.rememberPlots = false;
    p.plotDetail = 3;
    p.numbersOnBox = true;
    p.space = true;
    CHECK(readPreferences("plot-detail 99").plotDetail == kMaxDetail && readPreferences("plot-detail nan").plotDetail == 1, "impossible plot detail");
    CHECK(readPreferences(writePreferences(p)) == p && readPreferences("junk\ngrid 1") == Preferences{}, "preferences");

    for (const char* bad : {"", "\n", "hello", "desmic", "desmic x", "PNG\r\n", "desmic 2\nrow x"}) {
        error.clear();
        CHECK(!readDocument(bad, error) && !error.empty(), "should reject '%s'", bad);
    }
    const auto odd = readDocument("desmic 1\r\nview 0 0 -1 nan\r\nwhat 3\r\nrow x\r\n color 5 x\r\n width 999\r\n"
                                  " slider-min 5\r\n slider-max 1\r\n slider-playback endless\r\n slider-speed 1e9\r\n line zigzag\r\n color 2 0 0", error);
    const auto old = readDocument("desmic 1\nrow x\n color 0.18 0.44 0.7", error);
    CHECK(old && old->rows[0].style.swatch == 1, "colors from before there were themes");
    CHECK(odd && !odd->view && odd->rows.size() == 1, "tolerant reading");
    if (odd && odd->rows.size() == 1) {
        const RowData& o = odd->rows[0];
        CHECK(o.input.text == "x" && o.style.lineWidth == 12 && o.style.swatch == -1 && o.style.color[0] == 1, "damaged row");
        CHECK(!o.slider.custom && o.slider.max == 10, "impossible slider");
        CHECK(o.slider.playback == Playback::Endless && o.slider.speed == kMaxPlaySpeed, "playback doesn't depend on the bounds");
    }
}

// ---------------------------------------------------------------- objects

static void around(const char* s, double expected, double error = 1e-9) {
    const Analysis a = one(s);
    CHECK(a.kind == Kind::Value && std::fabs(a.value - expected) <= error * std::fabs(expected),
          "%s = %.17g, expected %.17g %s", s, a.value, expected, a.error.c_str());
}
static double summaryOf(const Analysis& a, const std::string& name) {
    for (const auto& [title, v] : a.summary)
        if (title == name) return v;
    return kNaN;
}

static void testDistributions() {
    const double pi = std::numbers::pi;
    around("normaldist(0,1).cdf(1.96)", 0.9750021048517795);
    around("normaldist().cdf(-8)", 6.22096057427182e-16);
    around("normaldist(0,1).inversecdf(0.975)", 1.9599639845400536);
    around("inversecdf(normaldist(100,15),0.975)", 100 + 15 * 1.9599639845400536);
    around("normaldist(3,2).pdf(3)", 1 / (2 * std::sqrt(2 * pi)));
    around("normaldist(0,1).cdf(-1.96,1.96)", 0.9500042097035591);
    around("tdist(1).cdf(1)", 0.75);
    around("tdist(5).cdf(2)", 0.9490302605850705);
    around("tdist(12.3).cdf(-1.5)", 0.07941942338275482);
    around("tdist(1).inversecdf(0.75)", 1);
    around("tdist(1).pdf(1)", 1 / (2 * pi));
    around("chisqdist(3).cdf(4)", 0.7385358700508895);
    around("chisqdist(2).inversecdf(0.5)", 2 * std::log(2));
    around("chisqdist(4).pdf(2)", 0.5 * std::exp(-1));
    around("uniformdist(2,6).cdf(3)", 0.25);
    around("uniformdist(2,6).cdf(5,9)", 0.25);
    around("uniformdist(2,6).pdf(3)", 0.25);
    around("binomialdist(10,0.3).pdf(3)", 0.266827932);
    around("binomialdist(100,0.4).cdf(45)", 0.8689095473802518);
    around("binomialdist(100,0.4).cdf(45.9)", 0.8689095473802518);
    around("binomialdist(10).cdf(5,5)", 252.0 / 1024);
    around("binomialdist(4).inversecdf(0.3125)", 1);
    around("poissondist(4).pdf(3)", 0.19536681481316456);
    around("poissondist(4).cdf(6)", 0.8893260215974262);
    around("geodist(0.25).pdf(3)", 0.140625);
    around("geodist(0.25).cdf(2,3)", 0.1875 + 0.140625);
    around("geodist(0.25).inversecdf(0.4375)", 2);
    value("binomialdist(10,0.3).pdf(2.5)", 0);
    value("poissondist(4).cdf(-1)", 0);
    value("mean(binomialdist(10,0.3))", 3);
    value("binomialdist(10,0.3).stdev^2", 2.1);
    value("geodist(0.25).mean", 4);
    value("var(tdist(4))", 2);
    value("uniformdist(2,6).median", 4);
    value("normaldist(5,2).quantile(0.5)", 5);
    for (const char* s : {"normaldist(0,-1).cdf(0)", "tdist(0).cdf(1)", "tdist(1).mean", "binomialdist(2.5).pdf(1)",
                          "poissondist(-1).cdf(1)", "geodist(2).pdf(1)", "normaldist(0,1).inversecdf(2)",
                          "uniformdist(2,1).cdf(1)"}) {
        const Analysis a = one(s);
        CHECK(a.kind == Kind::Value && std::isnan(a.value), "%s should be undefined: %g %s", s, a.value, a.error.c_str());
    }
    // Every cdf is the integral of its density, and its inverse leads back.
    for (const std::string d : {"normaldist(1,2)", "tdist(3.5)", "chisqdist(5)", "uniformdist(-1,4)"}) {
        const auto r = analyze(std::vector<std::string>{"D=" + d, "D.cdf(0.5,2)-int_0.5^2 D.pdf(t) dt", "D.cdf(D.inversecdf(0.3))",
                                                        "f(x)=D.cdf(x)", "f'(1.5)-D.pdf(1.5)", "g(p)=D.inversecdf(p)",
                                                        "g'(0.3)D.pdf(g(0.3))"});
        CHECK(std::fabs(r[1].value) < 1e-9, "%s: cdf and pdf differ by %g %s", d.c_str(), r[1].value, r[1].error.c_str());
        CHECK(std::fabs(r[2].value - 0.3) < 1e-9, "%s: inverse %g %s", d.c_str(), r[2].value, r[2].error.c_str());
        CHECK(std::fabs(r[4].value) < 1e-9, "%s: derivative %g %s", d.c_str(), r[4].value, r[4].error.c_str());
        CHECK(std::fabs(r[6].value - 1) < 1e-9, "%s: inverse's derivative %g %s", d.c_str(), r[6].value, r[6].error.c_str());
        CHECK(r[0].kind == Kind::Curve, "%s is drawn", d.c_str());
    }
    at("normaldist(0,1)", 0, 1 / std::sqrt(2 * pi));
    at("y=normaldist(0,1).cdf(x)", 1.96, 0.9750021048517795);
    const Analysis b = one("binomialdist(4,0.5)");
    CHECK(b.kind == Kind::Points && b.points.size() == 5 && near(b.points[2].y.value, 0.375), "binomial points: %s", b.error.c_str());
    CHECK(b.curve && b.curve->polygons.size() == 5, "lines below the points");
    const auto r = analyze(std::vector<std::string>{"D=normaldist([0,1],1)", "D.cdf(0)", "a=3", "tdist(a).cdf(a)", "h(d)=d.mean+1", "h(normaldist(4))"});
    CHECK(r[0].curve && r[0].curve->boundaries.size() == 2, "list of distributions: %s", r[0].error.c_str());
    CHECK(r[1].values.size() == 2 && near(r[1].values[0], 0.5), "broadcast: %s", r[1].error.c_str());
    CHECK(r[4].error.empty() && near(r[5].value, 5), "as an argument: %s %s", r[4].error.c_str(), r[5].error.c_str());
    for (const char* s : {"normaldist(0,1)+1", "normaldist(1,2,3)", "tdist()", "sin(normaldist())", "(normaldist(),1)",
                          "[normaldist(),1]", "pdf(3,1)", "normaldist().score", "mean(ttest([1,2]))", "[normaldist(), tdist(1)]",
                          "normaldist().x", "sort([normaldist()])", "normaldist([1,2],1)[x]", "y=normaldist()", "-normaldist()", "|normaldist()|"})
        error(s);
}

static void testInference() {
    const std::string l = "L=[5.1,4.9,5.6,5.8,6.2,4.7,5.5,5.9]", m = "M=[4.4,5.0,4.8,5.3,4.1,4.9]";
    auto with = [&](const char* s, double expected, double error = 1e-9) {
        const Analysis a = analyze(std::vector<std::string>{l, m, s})[2];
        CHECK(a.kind == Kind::Value && std::fabs(a.value - expected) <= error * std::fabs(expected), "%s = %.17g, expected %.17g %s",
              s, a.value, expected, a.error.c_str());
    };
    with("ttest(L).null(5).score", 2.5117236632178854);
    with("ttest(L).null(5).p", 0.04029521383289891, 1e-8);
    with("ttest(L).null(5).pright", 0.04029521383289891 / 2, 1e-8);
    with("ttest(L).null(5).pleft", 1 - 0.04029521383289891 / 2);
    with("null(ttest(L),5).p", 0.04029521383289891, 1e-8);
    with("ttest(8,mean(L),stdev(L)).null(5).p", 0.04029521383289891, 1e-8);
    with("ttest(L).dof", 7);
    with("ttest(L).stderr", 0.18413649828320294);
    with("ttest(L).estimate", 5.4625);
    with("ttest(L).conf(0.95).upper", 5.8979136294437495);
    with("ttest(L).conf.upper", 5.8979136294437495);
    with("ttest(L).conf().lower", 2 * 5.4625 - 5.8979136294437495);
    with("ttest(L,M).score", 2.7930887285279384);
    with("ttest(L,M).dof", 11.811487015781353);
    with("ttest(L,M).p", 0.016466200820852928, 1e-8);
    with("ztest(L,2).null(5).score", 0.6540737725975571);
    with("ztest(8,5.4625,2).null(5).score", 0.6540737725975571);
    with("ztest(L,M,1,1).score", (5.4625 - 4.75) / std::sqrt(1.0 / 8 + 1.0 / 6));
    around("zproptest(14,20).score", 1.7888543819998315);
    around("zproptest(14,20).p", 0.07363827012030266);
    around("zproptest(14,20).null(0.7).score+1", 1);
    around("zproptest(14,20,12,25).score", 1.4847401931972968);
    around("zproptest(14,20).conf(0.95).lower", 0.4991634554736407);
    around("chisqtest([10,20,30],[15,12,20]).score", 3.471808510638298);
    around("chisqtest([10,20,30],[15,12,20]).p", 0.17624076156445243);
    value("chisqtest([10,20,30],[15,12,20]).dof", 2);
    around("chisqgof([18,25,17,20,20],[20,20,20,20,20]).score", 1.9);
    around("chisqgof([18,25,17,20,20],[20,20,20,20,20]).p", 0.7541449957362774);
    around("chisqgof([1000,0],[500,500]).p", std::erfc(std::sqrt(500)));

    const Analysis t = analyze(std::vector<std::string>{l, "T=ttest(L)"})[1];
    CHECK(t.kind == Kind::Summary && t.name == "T" && near(summaryOf(t, "dof"), 7) && near(summaryOf(t, "estimate"), 5.4625),
          "summary of a test: %s", t.error.c_str());
    const Analysis c = one("ttest([1,2,3]).conf(0.9)");
    CHECK(c.kind == Kind::Summary && c.summary.size() == 2 && near(summaryOf(c, "lower") + summaryOf(c, "upper"), 4), "interval");
    const Analysis s = one("stats([7,1,3,9,5])");
    CHECK(s.kind == Kind::Summary && s.summary.size() == 5 && s.summary[1].second == 2 && s.summary[3].second == 8, "stats: %s", s.error.c_str());
    value("quartile([1,2,3,4],1)", 1.5);
    value("quartile([7,1,3,9,5],3)", 8);
    value("total(quartile([7,1,3,9,5],[0...4]))", 1 + 2 + 5 + 8 + 9);
    value("spearman([1,2,3,4],[1,8,27,64])", 1);
    value("spearman([1,2,3],[2,2,1])", -std::sqrt(3) / 2);
    value("(ttest([1,2,3]).p-p with p=1)", one("ttest([1,2,3]).p").value - 1);
    for (const char* bad : {"ttest(5)", "ttest(1,2)", "ztest([1,2])", "zproptest(1)", "chisqtest([1,2])", "chisqtest([1,2],[1])",
                            "chisqgof([1,2],[1])", "chisqgof([1,2],[1,2]).conf(0.9)", "ttest([1,2]).null", "conf(3)", "p.p", "3.score",
                            "ztest([1,2],1).dof", "quartile(3,1)", "stats(3)", "spearman([1],2)", "chisqgof([1,2],[1,2]).lower"})
        error(bad);
    value("arcsech(0.5)", std::acosh(2));
    value("arccsch(2)", std::asinh(0.5));
    value("arccoth(2)", std::atanh(0.5));
    value("sech^-1(0.5)", std::acosh(2));
}

static void testRandom() {
    const std::vector<std::string> lines{"a=random()", "a-a", "random()-random()", "random()", "random()", "L=random(500)", "min(L)", "max(L)",
                                         "mean(L)", "random([3,4,5],100)", "mean(random(normaldist(50,2),2000))", "sort(shuffle([1...50]))",
                                         "shuffle([1...50])", "f(n)=random()+0n", "f(1)-f(1)", "total([random() for i=[1...5]])",
                                         "random(3,7)", "random(3,7)", "[1...6].random", "random(0)"};
    std::vector<Input> in;
    for (const auto& s : lines) in.emplace_back().text = s;
    const auto r = analyze(in, false, true, 1), again = analyze(in, false, true, 1), other = analyze(in, false, true, 2);
    for (std::size_t i = 0; i < lines.size(); ++i) {
        CHECK(r[i].error.empty(), "%s: %s", lines[i].c_str(), r[i].error.c_str());
        CHECK(r[i].kind == Kind::Definition || (r[i].values == again[i].values && (r[i].value == again[i].value || r[i].isList)), "%s isn't the same again", lines[i].c_str());
    }
    CHECK(r[0].isRandom && !r[1].isRandom && r[1].value == 0, "a random variable keeps its value");
    CHECK(r[2].value != 0 && r[3].value != r[4].value && other[3].value != r[3].value, "random values differ");
    CHECK(r[5].values.size() == 500 && r[6].value > 0 && r[6].value < 0.05 && r[7].value < 1 && r[7].value > 0.95, "range");
    CHECK(std::fabs(r[8].value - 0.5) < 0.06 && std::fabs(r[10].value - 50) < 0.2, "means: %g %g", r[8].value, r[10].value);
    const std::set<double> picked(r[9].values.begin(), r[9].values.end());
    CHECK(picked == std::set<double>({3, 4, 5}), "items of a list");
    CHECK(r[11].values.size() == 50 && r[11].values[49] == 50 && r[12].values != r[11].values, "shuffle");
    CHECK(r[16].values == r[17].values && r[16].values == other[16].values, "the same seed");
    CHECK(r[18].value >= 1 && r[18].value <= 6 && r[19].values.empty(), "one item, or none");
    // Each call and each term has its own, but a variable is the same everywhere.
    const auto d = analyze(std::vector<std::string>{"f(n)=random()+0n", "f(1)-f(1)", "a=f(1)", "random()+f(1)-f(1)+0a", "[a,a]", "sum_{n=1}^{400} random()",
                                                    "unique([f(1) for n=[1...5]])", "max([a+0n for n=[1...3]])-a", "prod_{n=1}^{2} random()-random()^2", "sum_{n=1}^{2000} random()"});
    CHECK(d[1].value != 0 && d[3].value != 0, "calls of a function: %g %g", d[1].value, d[3].value);
    CHECK(d[4].values.size() == 2 && d[4].values[0] == d[2].value && d[4].values[1] == d[2].value && d[7].value == 0, "a variable");
    CHECK(std::fabs(d[5].value - 200) < 25 && d[5].value != 400 * std::floor(d[5].value), "terms of a sum: %g", d[5].value);
    CHECK(d[6].values.size() == 5 && d[8].value != 0 && d[9].kind == Kind::Error, "items of a list");
    for (const char* bad : {"random(-1)", "random(10^9)", "random(x)", "random((1,2))", "shuffle(3)"}) error(bad);
}

static void testShapes() {
    const double pi = std::numbers::pi;
    const Analysis p = one("polygon((0,0),(4,0),(4,3))");
    CHECK(p.kind == Kind::Curve && p.curve->polygons.size() == 1, "polygon: %s", p.error.c_str());
    const View view{0, 0, 0.02, 0.02, 800, 800};
    auto area = [](const Geometry& g) {
        double sum = 0;
        for (std::size_t i = 0; i + 2 < g.triangles.size(); i += 3) {
            const Vertex &a = g.triangles[i], &b = g.triangles[i + 1], &c = g.triangles[i + 2];
            sum += std::fabs((double(b.x) - a.x) * (double(c.y) - a.y) - (double(c.x) - a.x) * (double(b.y) - a.y)) / 2;
        }
        return sum;
    };
    auto filled = [&](const char* s) {
        const Analysis a = one(s);
        CHECK(a.curve, "%s: %s", s, a.error.c_str());
        return a.curve ? area(plot(*a.curve, view)) * view.unitsX * view.unitsY : 0;
    };
    auto expect = [&](const char* s, double expected) {
        const double found = filled(s);
        CHECK(std::fabs(found - expected) < 0.01, "area of %s: %g, expected %g", s, found, expected);
    };
    expect("polygon((0,0),(4,0),(4,3))", 6);
    expect("polygon([(0,0),(0,3),(4,3)])", 6);
    expect("polygon((0,0),(4,0),(4,4),(2,1),(0,4))", 10); // concave
    expect("polygon((0,0),(2,2),(2,0),(0,2))", 2);        // crosses itself
    expect("polygon((0,0),(1,0))", 0);
    // A pentagram, with its middle: ten triangles between the center, a tip and an inner corner
    expect("polygon([(3cos(4pi n/5),3sin(4pi n/5)) for n=[0...4]])",
           5 * 3 * 3 * std::cos(2 * pi / 5) / std::cos(pi / 5) * std::sin(pi / 5));
    expect("[polygon((k,0),(k+1,0),(k,1)) for k=[1,2]]", 1);
    expect("polygon((0,0),([1,2],0),(0,1))", 1.5);
    expect("polygon((0,0),(4,0),(4,3)){1>2}", 0);
    expect("histogram([1,1,2,5])", 4);
    expect("histogram([1,1,2,5],2)", 8);
    const Geometry g = plot(*p.curve, view);
    CHECK(g.segments.size() == 3 && g.ends.size() == 1, "sides: %zu", g.segments.size());
    // Covers everything, without a side in sight
    const Geometry all = plot(*one("polygon((-1e6,-1e6),(1e6,-1e6),(1e6,1e6),(-1e6,1e6))").curve, view);
    CHECK(area(all) >= 800 * 800 && area(all) < 4 * 800 * 800, "a large one is cut: %g", area(all));
    const auto near3 = trace(*p.curve, &g, view, 2, 0.05, 20, false);
    CHECK(near3 && std::fabs(near3->y) < 0.01, "traces a side");

    const Analysis h = one("histogram([1,1.4,2,5])");
    CHECK(h.hasBins && h.curve->polygons.size() == 3 && h.curve->polygons[0].points[0].first == 0.5 && h.curve->polygons[0].points[2].second == 2, "histogram");
    Input in;
    in.text = "histogram([1,1.4,2.5,5],2)";
    in.binsLeft = true;
    in.barHeight = BarHeight::Density;
    const Analysis left = analyze(std::vector{in})[0];
    CHECK(left.curve && left.curve->polygons.size() == 3 && left.curve->polygons[0].points[0].first == 0 && near(left.curve->polygons[0].points[2].second, 0.25), "bins on the left");
    const Analysis d = one("dotplot([1,1.2,3])");
    CHECK(d.kind == Kind::Points && d.points.size() == 3 && d.points[1].y.value == 2 && d.points[2].x.value == 3, "dot plot");
    const Analysis b = one("boxplot([1,2,3,4,10],3)");
    CHECK(b.curve && b.curve->polygons.size() == 6 && b.curve->polygons[0].points[0] == std::pair(1.5, 2.5) && b.curve->polygons[0].points[2] == std::pair(7.0, 3.5), "box plot");
    CHECK(one("dotplot([1])").curve == nullptr && one("histogram([])").curve, "without bars");

    auto isColor = [](const char* s, float r, float g, float b) {
        const Analysis a = one(s);
        CHECK(a.kind == Kind::Color && a.colors.size() == 1 && std::fabs(a.colors[0][0] - r) < 0.003f && std::fabs(a.colors[0][1] - g) < 0.003f &&
              std::fabs(a.colors[0][2] - b) < 0.003f, "%s: %s", s, a.error.c_str());
    };
    isColor("C=rgb(255,0,51)", 1, 0, 0.2f);
    isColor("hsv(120,1,0.5)", 0, 0.5f, 0);
    isColor("hsv(-60,0.5,1)", 1, 0.5f, 1);
    isColor("oklab(0.627955,0.224863,0.125846)", 1, 0, 0);
    isColor("oklch(0.627955,0.257683,29.2339)", 1, 0, 0);
    isColor("rgb(999,0/0,-4)", 1, 0, 0);
    CHECK(one("rgb([0,255],0,0)").colors.size() == 2, "list of colors");
    for (const char* bad : {"rgb(1,2)", "rgb(x,0,0)", "polygon(1,2)", "polygon((x,1),(1,2),(0,0))", "histogram(3)", "histogram([1],0)", "histogram([(1,2)])",
                            "boxplot(3)", "rgb(1,2,3)+1", "polygon((0,0),(1,1)).x"})
        error(bad);
}

static void testActions() {
    using Updates = std::vector<std::pair<std::string, std::string>>;
    auto check = [](const std::vector<std::string>& lines, const Updates& expected) {
        const Analysis a = analyze(lines).back();
        std::string all;
        for (const auto& [name, text] : a.updates) all += name + "->" + text + " ";
        CHECK(a.kind == Kind::Action && a.updates == expected, "%s: %s %s", lines.back().c_str(), all.c_str(), a.error.c_str());
    };
    check({"a=1", "a->a+1"}, {{"a", "2"}});
    check({"a=1", "a → a+1"}, {{"a", "2"}});
    check({"a=1", "b=5", "a->b,b->a"}, {{"a", "5"}, {"b", "1"}}); // both at once
    check({"a=1", "b=5", "A=a->b,b->a", "A"}, {{"a", "5"}, {"b", "1"}});
    check({"a=1", "b=5", "A=a->2", "A,b->3"}, {{"a", "2"}, {"b", "3"}});
    check({"a=1", "{a>0:a->0,a->7}"}, {{"a", "0"}});
    check({"a=-1", "{a>0:a->0,a->7}"}, {{"a", "7"}});
    check({"a=-1", "{a>0:a->0}"}, {});
    check({"a=1", "a->a+1{a<1}"}, {});
    check({"a=1", "a->a/(a-1)"}, {{"a", "infty"}});
    check({"a=1", "a->sqrt(-a)"}, {{"a", "0/0"}});
    check({"P=(1,2)", "P->P+(1,-2)"}, {{"P", "(2,0)"}});
    check({"L=[1,2]", "L->join(L,3)"}, {{"L", "[1,2,3]"}});
    check({"a=1", "f(n)=a->n", "f(4)"}, {{"a", "4"}});
    CHECK(analyze(std::vector<std::string>{"a=1", "A=a->2,a->3"})[1].kind == Kind::Error, "changes a variable twice");
    for (const auto& lines : {std::vector<std::string>{"b->1"}, {"f(x)=x", "f->1"}, {"a=1", "a->x"}, {"x->1"}, {"a=1", "(a->1)+1"},
                              {"a=1", "a->normaldist()"}, {"a=1", "a->"}, {"a=1", "sin(a->1)"}, {"a=1", "a->1,3"}})
        CHECK(analyze(lines).back().kind == Kind::Error, "%s should be an error", lines.back().c_str());
    Input table;
    table.columns = {{"x_1", {"1"}}};
    Input action;
    action.text = "x_1->3";
    CHECK(analyze(std::vector{table, action})[1].kind == Kind::Error, "a column can't be changed");
    std::vector<Input> lines(1);
    lines[0].text = "a=4";
    const Analysis a = analyzeAlso(lines, "a->a^2");
    CHECK(a.updates == Updates({{"a", "16"}}), "an extra line");
    CHECK(definedName("a = 3") == "a" && definedName("f(x)=x") == "f" && definedName("a+1").empty(), "defined name");
    CHECK(renamed("a_{1} = 3", "b") == "b = 3" && renamed("f(x)=(x)", "g") == "g(x)=(x)" && renamed("a+1", "b").empty(), "renamed");
    const Curve c = *one("polygon((0,0),(4,0),(4,4),(2,1),(0,4))").curve;
    CHECK(fills(c, 1, 1) && !fills(c, 2, 2) && !fills(c, 5, 1) && fills(*one("x^2+y^2<4").curve, 1, 1) && !fills(*one("x^2+y^2<4").curve, 2, 1), "inside");
}

static void testFolders() {
    auto rows = [](const std::string& shape) { // capitals are folders, and + is in front of what's in one
        std::vector<RowData> list;
        for (std::size_t i = 0; i < shape.size(); ++i) {
            const bool inside = shape[i] == '+';
            i += inside;
            RowData& r = list.emplace_back();
            r.input.text = shape[i];
            r.input.isFolder = shape[i] < 'a';
            r.inFolder = inside;
        }
        return list;
    };
    auto shape = [](const std::vector<RowData>& list) {
        std::string s;
        for (const RowData& r : list) s += (r.inFolder ? "+" : "") + r.input.text;
        return s;
    };
    auto moved = [&](const char* before, std::size_t from, std::size_t to, const char* after) {
        auto list = rows(before);
        moveRow(list, from, to, list.size());
        CHECK(shape(list) == after, "%s, %zu to %zu: %s, expected %s", before, from, to, shape(list).c_str(), after);
    };
    moved("abc", 0, 2, "bca");
    moved("abc", 2, 0, "cab");
    moved("aA+b+cd", 0, 1, "A+a+b+cd"); // into the folder
    moved("aA+b+cd", 4, 1, "aA+d+b+c");
    moved("aA+b+cd", 0, 2, "A+b+a+cd");
    moved("aA+b+cd", 2, 4, "aA+cdb"); // and out of it
    moved("aA+b+cd", 3, 0, "caA+bd");
    moved("aA+b+cd", 3, 9, "aA+bdc");
    moved("aA+b+cd", 1, 0, "A+b+cad"); // with what's in it
    moved("aA+b+cd", 1, 4, "adA+b+c");
    moved("aA+b+cd", 1, 3, "aA+b+cd"); // not into itself
    moved("A+bB+cd", 0, 3, "B+cA+bd"); // folders can't be in others
    moved("A+bB+cd", 2, 1, "B+cA+bd");
    moved("A+bB+cd", 2, 9, "A+bdB+c");
    auto list = rows("+aA+b+Bc+d");
    tidyFolders(list);
    CHECK(shape(list) == "aA+bBcd", "tidied: %s", shape(list).c_str());
    list = rows("aA+b+cd");
    CHECK(folderOf(list, 3) == 1 && folderOf(list, 4) == -1 && endOf(list, 1) == 4 && endOf(list, 0) == 1, "folder of a row");

    Document d;
    d.rows = rows("aA+bc");
    d.rows[1].collapsed = true;
    d.rows[1].visible = false;
    d.rows[2].onClick = "a->1\\2";
    d.rows[2].interval = 250;
    d.rows[3].input.binsLeft = true;
    d.rows[3].input.barHeight = BarHeight::Relative;
    d.settings.seed = 4000000000;
    std::string error;
    const auto back = readDocument(writeDocument(d), error);
    CHECK(back && shape(back->rows) == "aA+bc" && back->rows[1].collapsed && !back->rows[1].visible && back->rows[2].onClick == "a->1\\2" &&
          back->rows[2].interval == 250 && back->rows[3].input == d.rows[3].input && back->settings == d.settings, "folders in a file:\n%s", writeDocument(d).c_str());

    std::vector<Input> in;
    for (const RowData& r : rows("aA+bc")) in.push_back(r.input);
    in[1].text = "f(x)=((";
    in[2].text = "b=2", in[3].text = "3b";
    const auto r = analyze(in);
    CHECK(r[1].kind == Kind::Folder && r[1].error.empty() && r[3].value == 6, "what's in folders counts, but not their titles");
}

static void testCatalog() {
    std::set<std::string> names;
    std::vector<Input> in;
    for (const char* s : {"f(x)=x^3", "L=[1,2,4]", "M=[2,3,7]", "A=(1,2)", "B=(3,5)", "s=1"}) in.emplace_back().text = s;
    for (const CatalogEntry& e : catalog()) {
        names.insert(e.name);
        const Analysis a = analyzeAlso(in, e.example, false, 0, e.category == std::string("Complex numbers"),
                                       e.category == std::string("3D"));
        CHECK(a.kind != Kind::Error && a.kind != Kind::Empty, "%s: %s", e.example, a.error.c_str());
        std::string typed = e.typed;
        while (!typed.empty() && typed.back() == '(') typed.pop_back();
        CHECK((std::string(e.example).find(typed) != std::string::npos || typed == "sqrt" || e.typed == std::string("(") || typed == "f'(x)"), "%s isn't in its example", e.typed);
    }
    // Another way of writing something, so that one entry is enough
    const std::set<std::string> others{"asin", "acos", "atan", "asinh", "acosh", "atanh", "acsc", "asec", "acot", "sgn", "mcm", "mcd"};
    for (const std::string& name : functionNames())
        CHECK(names.count(name) || others.count(name), "%s isn't in the menu", name.c_str());
}

// ---------------------------------------------------------------- constructions

// The last line, after some points
static Analysis constructed(const std::vector<std::string>& lines, bool degrees = false, bool space = false) {
    std::vector<Input> in;
    for (const char* s : {"A=(0,0)", "B=(4,0)", "C=(4,3)", "U=(1,0,0)", "V=(0,2,0)", "W=(0,0,2)"})
        if (space || std::strlen(s) < 8) in.emplace_back().text = s;
    for (const std::string& line : lines) in.emplace_back().text = line;
    return analyze(in, degrees, true, 0, false, space).back();
}

static void testConstructions() {
    const double pi = std::numbers::pi, inf = std::numeric_limits<double>::infinity();
    auto value = [](const std::vector<std::string>& lines, double expected, bool degrees = false, bool space = false) {
        const Analysis a = constructed(lines, degrees, space);
        const double v = a.values.size() == 1 ? a.values[0] : std::numeric_limits<double>::quiet_NaN();
        CHECK(near(v, expected) || (std::isnan(v) && std::isnan(expected) && a.error.empty()), "%s = %.15g, expected %.15g %s",
              lines.back().c_str(), v, expected, a.error.c_str());
    };
    auto point = [](const std::vector<std::string>& lines, std::array<double, 3> expected, bool space = false) {
        const Analysis a = constructed(lines, false, space);
        CHECK(a.points.size() == 1, "%s: %s", lines.back().c_str(), a.error.c_str());
        if (a.points.size() != 1) return;
        const Point& p = a.points[0];
        const double got[] = {p.x.value, p.y.value, p.z.value};
        for (std::size_t i = 0; i < 3; ++i)
            CHECK(std::fabs(got[i] - expected[i]) < 1e-9 || (std::isnan(got[i]) && std::isnan(expected[i])),
                  "%s is (%g, %g, %g)", lines.back().c_str(), got[0], got[1], got[2]);
    };
    auto wrong = [](const std::string& line, bool space = false) {
        const Analysis a = constructed({line}, false, space);
        CHECK(a.kind == Kind::Error && !a.error.empty(), "%s should be an error", line.c_str());
    };

    // The triangle with sides 3, 4 and 5
    const std::string t = "T=polygon(A,B,C)";
    value({t, "area(T)"}, 6);
    value({t, "T.area"}, 6);
    value({"area(polygon(C,B,A))"}, 6);
    value({t, "perimeter(T)"}, 12);
    value({t, "length(segment(A,C))"}, 5);
    value({t, "total([length(s) for s=segments(T)])"}, 12);
    value({t, "length(segments(T))"}, 3); // of a list
    value({t, "total(angles(T))"}, pi);
    value({t, "total(angles(T))"}, 180, true);
    value({t, "angles(T)[1]"}, std::atan(0.75));
    value({t, "total(directedangles(T))"}, -pi);
    value({"total(directedangles(polygon(C,B,A)))"}, pi);
    value({"total(angles(polygon((0,0),(4,0),(1,1),(0,4))))"}, 2 * pi);
    value({"max(angles(polygon((0,0),(4,0),(1,1),(0,4))))"}, 2 * pi - std::acos(-0.6)); // the one that points inward
    value({"angle(C,A,B)"}, std::atan(0.75));
    value({"directedangle(C,A,B)"}, -std::atan(0.75));
    value({"directedangle(B,A,(-1,0))"}, pi);
    value({"angle(A,A,B)"}, kNaN);
    value({"coterminal(directedangle(B,A,(0,1)))"}, -1.5 * pi);
    value({"coterminal(angle(B,A,(0,1)))"}, 1.5 * pi);
    value({"coterminal(coterminal(directedangle(B,A,C)))"}, std::atan(0.75));
    value({"supplement(angle(B,A,C))"}, 180 - std::atan(0.75) * 180 / pi, true);
    value({"supplement(directedangle(C,A,B))"}, std::atan(0.75) - pi);
    value({"a=angle(B,A,(0,1))", "sin(a/3)"}, 0.5);
    value({"a=angle(B,A,(0,1))", "sin(a/3)"}, 0.5, true);
    value({"a=angle(B,A,(0,1))", "{a>1:2a,0}"}, pi);
    value({"sin(30°)"}, 0.5);
    value({"sin(30°)"}, 0.5, true);
    value({"2*90°"}, pi);
    value({"radius(circle(A,C))"}, 5);
    value({"circle(A,C).area"}, 25 * pi);
    value({"perimeter(circle(A,2))"}, 4 * pi);
    value({"length(arc((1,0),(0,1),(-1,0)))"}, pi);
    value({"length(arc((1,0),(0,1),(0,-1)))"}, 1.5 * pi);
    value({"length(arc((1,0),(0,-1),(-1,0)))"}, pi);
    value({"radius(arc(A,B,C))"}, 2.5);
    value({"radius(arc(A,B,(8,0)))"}, kNaN);

    point({"center(arc(A,B,C))"}, {2, 1.5});
    point({"midpoint(segment(A,C))"}, {2, 1.5});
    point({"v=vector(C,B)", "v.start"}, {4, 3});
    point({"v=vector(C,B)", "v.end"}, {4, 0});
    point({"end(arc(A,B,C))"}, {4, 3});
    point({"vertices(polygon(A,B,C))[3]"}, {4, 3});
    point({"intersection(line(A,C),line(B,(0,3)))"}, {2, 1.5});
    point({"intersection(segment(A,(1,1)),segment((4,0),(3,1)))"}, {2, 2});
    point({"strictintersection(segment(A,(1,1)),segment((4,0),(3,1)))"}, {kNaN, kNaN});
    point({"strictintersection(ray(A,(1,1)),ray((4,0),(3,1)))"}, {2, 2});
    point({"intersection(line(A,B),line(C,(0,3)))"}, {kNaN, kNaN});
    point({"intersection(line(A,B),circle(A,2))"}, {-2, 0});
    point({"intersection(circle(A,2),line(A,B))"}, {2, 0});
    point({"intersection(line(A,B),circle(A,2),2)"}, {2, 0});
    point({"strictintersection(segment(A,B),circle(A,2))"}, {2, 0});
    point({"strictintersection(segment(A,B),circle(A,2),2)"}, {kNaN, kNaN});
    point({"intersection(line((-1,2),(1,2)),circle(A,2))"}, {0, 2}); // a tangent
    point({"intersection(line((-1,3),(1,3)),circle(A,2))"}, {kNaN, kNaN});
    point({"intersection(circle(A,5),circle((6,0),5))"}, {3, 4});
    point({"intersection(circle((6,0),5),circle(A,5))"}, {3, -4});
    point({"intersection(circle(A,1),circle((3,0),2))"}, {1, 0});
    point({"strictintersection(arc((1,0),(0,1),(-1,0)),line((0,5),(0,-5)))"}, {0, 1});
    point({"strictintersection(arc((1,0),(0,-1),(-1,0)),line((0,5),(0,-5)))"}, {0, -1});
    const Analysis both = constructed({"intersection(circle(A,5),circle((6,0),5),[1,2])"});
    CHECK(both.points.size() == 2 && near(both.points[1].y.value, -4), "both intersections");
    // The centers of the same triangle
    point({"intersection(anglebisector(B,A,C),anglebisector(angle(A,B,C)))"}, {3, 1});
    point({"intersection(perpendicular(segment(A,C),B),line(A,C))"}, {2.56, 1.92});
    point({"intersection(parallel(segment(A,C),B),line(A,(0,1)))"}, {0, -3});

    point({"glider(segment(A,C),0.5)"}, {2, 1.5});
    point({"glider(segment(A,C),7)"}, {4, 3});
    point({"glider(line(A,C),2)"}, {8, 6});
    point({"glider(ray(A,C),-2)"}, {0, 0});
    point({"glider(circle(A,2),0.25)"}, {0, 2});
    point({"glider(arc((1,0),(0,1),(-1,0)),0.5)"}, {0, 1});
    point({"glider(polygon(A,B,C),0.5)"}, {4, 2});
    point({"glider(polygon(A,B,C),1.5)"}, {4, 2});

    point({"rotate(B,A,pi/2)"}, {0, 4});
    point({"rotate(B,C,90°)"}, {7, 3});
    point({"rotate(B,A,angle(B,A,C))"}, {3.2, 2.4});
    point({"dilate(C,B,2)"}, {4, 6});
    point({"translate(C,vector(B,A))"}, {0, 3});
    point({"translate(C,B,A)"}, {0, 3});
    point({"reflect(B,line(A,(1,1)))"}, {0, 4});
    point({"center(rotate(circle(B,1),A,90°))"}, {0, 4});
    value({"radius(dilate(circle(B,2),A,-3))"}, 6);
    value({"area(dilate(polygon(A,B,C),B,3))"}, 54);
    value({"reflect(directedangle(B,A,C),line(A,B))"}, -std::atan(0.75));
    value({"rotate(directedangle(B,A,C),C,2)"}, std::atan(0.75));
    // Functions can take and give all of these.
    point({"T_1(P)=rotate(P,A,90°)", "T_2(P)=dilate(P,A,2)", "T_2(T_1(B))"}, {0, 8});
    value({"T_1(P)=rotate(P,A,90°)", "T_2(P)=dilate(P,A,2)", "area(T_2(T_1(polygon(A,B,C))))"}, 24);
    for (const char* line : {"f(P)=area(P)", "f(P,Q)=intersection(P,line(A,Q))", "f(c,P)=c.radius+distance(c.center,P)",
                             "f(a)=supplement(a)", "f(s)=length(s)+s.start.x", "f(a,b,c)=angle(a,b,c)", "f(P)=glider(P,0.5)",
                             // Also if several have to be something else than numbers and points
                             "f(P,Q,R)=intersection(P,line(Q,R))", "f(a,b,c,d)=a.x+b.y+area(c)+c.radius+length(d)",
                             "f(P,Q)=[k.start.x for k=P]+Q.radius", "f(P,Q)=[k.x for k=P]+Q.x",
                             "f(P,Q)=(P with Q=1).x+Q.x", "f(n,P)=sum_{n=1}^{3}(n P.x)+n"})
        CHECK(constructed({line}).kind == Kind::Definition, "%s: %s", line, constructed({line}).error.c_str());
    for (const char* line : {"f(P,Q)=area(P)+area(Q)+P.x", "f(P,Q,R)=P*angle(Q,x,R)", "f(P)=[P.x for P=[1,2]]", "f(P,Q)=P.x+Q+(1,2)[1]"})
        CHECK(constructed({line}).kind == Kind::Error, "%s works for some arguments", line);

    // What they look like
    auto curveOf = [](const std::vector<std::string>& lines, bool space = false) {
        const Analysis a = constructed(lines, false, space);
        CHECK(a.curve, "%s: %s", lines.back().c_str(), a.error.c_str());
        return a.curve ? *a.curve : Curve{};
    };
    const Curve line = curveOf({"line((0,1),(2,2))"}), steep = curveOf({"line((1,0),(1,5))"}), ray = curveOf({"ray((0,1),(-2,2))"});
    CHECK(line.boundaries.size() == 1 && line.boundaries[0].type == Boundary::YofX && near(line.boundaries[0].function(-10, 0), -4), "line");
    CHECK(steep.boundaries.size() == 1 && steep.boundaries[0].type == Boundary::XofY && near(steep.boundaries[0].function(0, 70), 1), "vertical line");
    CHECK(near(ray.boundaries[0].function(-10, 0), 6) && std::isnan(ray.boundaries[0].function(1, 0)), "ray");
    const Curve circle = curveOf({"circle(C,2)"});
    CHECK(circle.parametric.size() == 1 && near(circle.parametric[0].x(0, 0), 6) && near(circle.parametric[0].y(pi / 2, 0), 5), "circle");
    CHECK(curveOf({"circle([A,B,C],2)"}).parametric.size() == 3, "list of circles");
    CHECK(curveOf({"arc(A,B,(8,0))"}).polygons.size() == 1, "three points on a line");
    CHECK(curveOf({"vector(A,B)"}).polygons.at(0).isArrow, "vector");
    CHECK(curveOf({"angles(polygon(A,B,C))"}).angles.size() == 3, "marks of angles");
    CHECK(constructed({"line(A,A)"}).curve->boundaries.empty(), "a line needs two places");
    // With x in it, an angle or area is an ordinary function.
    const Analysis f = constructed({"f(x)=angle((x,1),A,B)"}), g = constructed({"y=area(polygon(A,B,(x,x)))"});
    CHECK(programOf(f) && near((*programOf(f))(1, 0), pi / 4), "function with an angle: %s", f.error.c_str());
    CHECK(programOf(g) && near((*programOf(g))(3, 0), 6), "function with an area: %s", g.error.c_str());
    const Analysis slope = constructed({"y=d/dx length(segment((x,0),(0,3)))"});
    CHECK(programOf(slope) && near((*programOf(slope))(4, 0), 0.8), "derivative of a length: %s", slope.error.c_str());
    const View v{0, 0, 0.01, 0.01, 1000, 800};
    for (const char* s : {"angle((1,0),(0,0),(0,1))", "directedangle((1,0),(0,0),(0,1))", "vector((0,0),(1,1))", "circle((0,0),1)", "ray((0,0),(1,1))"}) {
        const Geometry plotted = plotOf(s, v);
        CHECK(!plotted.segments.empty() && plotted.ends.back() == plotted.segments.size(), "plot of %s", s);
    }
    // As large as before at another zoom
    for (const double units : {1e-6, 0.01, 1000.0})
        for (const Segment& s : plotOf("angle((1,0),(0,0),(1,1))", {0, 0, units, units, 1000, 800}).segments)
            CHECK(std::fabs(std::hypot(s.ax, s.ay) - 24) < 1, "mark at %g: %g", units, std::hypot(s.ax, s.ay));

    // Gliders know how to find the number for where the mouse is.
    auto glided = [](const std::string& path, double x, double y) {
        const Analysis a = constructed({"glider(" + path + ",0.3)"});
        CHECK(a.points.size() == 1 && a.points[0].glide && a.points[0].glide->at.isLiteral(), "%s can be dragged", path.c_str());
        return a.points.size() == 1 && a.points[0].glide ? a.points[0].glide->closest(x, y, 1) : kNaN;
    };
    CHECK(near(glided("segment(A,B)", 1, 5), 0.25) && near(glided("segment(A,B)", 9, 5), 1), "along a segment");
    CHECK(near(glided("line(A,B)", 40, 5), 10) && near(glided("ray(A,B)", -4, 1), 0), "along a line");
    CHECK(near(glided("circle(A,1)", 0, -7), 0.75), "along a circle");
    CHECK(near(glided("arc((1,0),(0,1),(-1,0))", 0, 9), 0.5) && near(glided("arc((1,0),(0,1),(-1,0))", 1, -2), 0), "along an arc");
    CHECK(near(glided("polygon(A,B,C)", 9, 2), 0.5), "along a polygon");
    for (const char* path : {"segment(A,C)", "circle(C,2)", "arc(A,B,C)", "polygon(A,B,C)"})
        for (const double at : {0.1, 0.45, 0.8}) {
            const Point p = constructed({"glider(" + std::string(path) + "," + formatNumber(at) + ")"}).points.at(0);
            CHECK(near(p.glide->closest(p.x.value, p.y.value, 1), at), "%s at %g", path, at);
        }
    const Analysis slid = constructed({"a=0.5", "P=glider(circle(A,2),a)"});
    CHECK(slid.points.at(0).glide && slid.points[0].glide->at.variable == "a", "a glider with a slider");
    CHECK(!constructed({"glider(circle(A,2),0.1+0.2)"}).points.at(0).glide, "a glider that can't be dragged");
    CHECK(std::isinf(constructed({"glider(line(A,B),1)"}).points.at(0).glide->most) && inf > 0, "endless");

    for (const char* line : {"circle(1,2)", "line(A)", "line(A,2)", "area(A)", "radius(segment(A,B))", "intersection(A,B)",
                             "intersection(polygon(A,B,C),line(A,B))", "vertices(circle(A,1))", "translate(2,A,B)", "rotate(A,2)",
                             "circle(A,x)", "sphere(A,1)", "coterminal(2)", "polygon(A,B,C)+1", "start(circle(A,1))",
                             "intersection(line(A,B),circle(A,x),x)", "reflect(A,B)", "segment(A,B)>2", "line(A,B){x>2}"})
        wrong(line);

    // In space
    value({"area(triangle(U,V,W))"}, std::sqrt(6), false, true);
    value({"total(angles(triangle(U,V,W)))"}, pi, false, true);
    value({"angle(U,(0,0,0),W)"}, pi / 2, false, true);
    value({"radius(arc(U,(0,1,0),(0,0,1)))"}, std::sqrt(2.0 / 3), false, true);
    value({"length(arc((1,0,0),(0,0,1),(-1,0,0)))"}, pi, false, true);
    point({"center(arc(U,(0,1,0),(0,0,1)))"}, {1 / 3.0, 1 / 3.0, 1 / 3.0}, true);
    point({"rotate(U,line((0,0,0),W),90°)"}, {0, 1, 0}, true);
    point({"rotate(U,line((0,0,0),(1,1,1)),120°)"}, {0, 1, 0}, true);
    point({"reflect((1,2,3),triangle((0,0,0),U,V))"}, {1, 2, -3}, true);
    point({"reflect((1,2,3),line((0,0,0),W))"}, {-1, -2, 3}, true);
    point({"translate(U,V,W)"}, {1, -2, 2}, true);
    point({"dilate(W,U,3)"}, {-2, 0, 6}, true);
    point({"glider(segment(U,W),0.5)"}, {0.5, 0, 1}, true);
    point({"intersection(line(U,W),line((0,0,0),(1,0,2)))"}, {0.5, 0, 1}, true);
    point({"intersection(line(U,W),line(V,(0,3,0)))"}, {kNaN, kNaN, kNaN}, true);
    point({"intersection(line((0,0,5),(0,0,4)),sphere((0,0,0),2))"}, {0, 0, 2}, true);
    point({"intersection(line((1,1,5),(1,1,4)),triangle((0,0,0),U,V))"}, {1, 1, 0}, true);
    point({"strictintersection(line((1,1,5),(1,1,4)),triangle((0,0,0),U,V))"}, {kNaN, kNaN, kNaN}, true);
    point({"strictintersection(line((0.2,0.2,5),(0.2,0.2,4)),triangle((0,0,0),U,V))"}, {0.2, 0.2, 0}, true);
    point({"intersection(perpendicular(line((0,0,0),W),(3,4,1)),line((0,0,0),W))"}, {0, 0, 1}, true);
    CHECK(curveOf({"line(U,V)"}, true).space.shapes.at(0).type == Shape::Line && curveOf({"ray(U,V)"}, true).space.shapes.size() == 1, "lines in space");
    CHECK(curveOf({"arc(U,V,W)"}, true).space.curves.size() == 1 && curveOf({"circle(A,2)"}, true).parametric.size() == 1, "round ones in space");
    CHECK(curveOf({"angles(triangle(U,V,W))"}, true).space.shapes.size() == 3, "angles in space");

    // Each point of a polyhedron makes a triangle with the two before it, and nothing else closes it.
    const std::string solid = "P=polyhedron(O,U,V,W,O,U)", origin = "O=(0,0,0)";
    const auto faces = curveOf({origin, solid}, true).space.shapes;
    const SpacePoint o{0, 0, 0}, u{1, 0, 0}, v2{0, 2, 0}, w{0, 0, 2};
    const std::vector<std::vector<SpacePoint>> expected{{o, u, v2}, {u, v2, w}, {v2, w, o}, {w, o, u}};
    CHECK(faces.size() == expected.size(), "a tetrahedron has %zu faces", faces.size());
    for (std::size_t i = 0; i < std::min(faces.size(), expected.size()); ++i)
        CHECK(faces[i].type == Shape::Polygon && faces[i].points == expected[i], "face %zu", i);
    CHECK(curveOf({origin, "[polygon(O,U,V),polygon(U,V,W),polygon(V,W,O),polygon(W,O,U)]"}, true).space.shapes == faces, "like polygons");
    CHECK(curveOf({origin, "polyhedron([O,U,V,W,O,U])"}, true).space.shapes == faces, "a list of its points");
    CHECK(curveOf({origin, "polyhedron(O,U,V,W)"}, true).space.shapes.size() == 2, "an open one");
    CHECK(curveOf({origin, "polyhedron(O,U,V,[W,2W,3W])"}, true).space.shapes.size() == 6, "several at once");
    CHECK(curveOf({origin, "f(h)=polyhedron(O,U,V,(0,0,h),O,U)", "f(2)"}, true).space.shapes == faces, "in a function");
    value({origin, solid, "total(P.area)"}, 1 + std::sqrt(6) + 2 + 1, false, true);
    value({origin, solid, "total(area(dilate(P,U,3)))"}, 9 * (4 + std::sqrt(6)), false, true);
    value({origin, "length(polyhedron([O,U]))"}, 0, false, true);
    value({origin, "length(polyhedron([O,U,V][1...0]))"}, 0, false, true);
    CHECK(constructed({"polyhedron(A,B,C)"}).needsSpace, "a polyhedron needs 3D mode");
    for (const char* line : {"circle(U,1)", "directedangle(U,V,W)", "rotate(U,V,1)", "segment(A,U)", "polyhedron(U,V)", "polyhedron(U,V,1)",
                             "polyhedron(A,U,V)", "polyhedron([1,2,3])", "polyhedron(U)"})
        wrong(line, true);
}

// ---------------------------------------------------------------- complex numbers

static std::vector<Input> inputsOf(const std::vector<std::string>& lines) {
    std::vector<Input> in;
    for (const std::string& line : lines) in.emplace_back().text = line;
    return in;
}
// The last of these lines in complex mode
static Analysis complexOne(const std::vector<std::string>& lines, bool simplify = true) {
    return analyze(inputsOf(lines), false, simplify, 0, true).back();
}
// Or undefined, if it isn't a number
static std::complex<double> complexValue(const Analysis& a) {
    if (a.isComplex && !a.isList) return {a.values[0], a.imaginary[0]};
    if ((a.kind == Kind::Value || a.kind == Kind::Variable) && !a.isList) return a.value;
    return {kNaN, kNaN};
}

static void testComplex() {
    using Z = std::complex<double>;
    // From Python's cmath
    struct Reference {
        const char* text;
        Z values[4];
    };
    const std::complex<double> zs[] = {{0.5, 1.5}, {-2.0, -0.25}, {3.0, -4.0}, {-0.1, 0.2}};
    const Reference references[] = {
        {"sqrt(z)", {{1.020083043208785, 0.7352342586156433}, {0.08821688351624482, -1.416962320789554}, {2, -1}, {0.2486028939392892, 0.4022479320953553}}},
        {"z^(1/3)", {{1.065469733476672, 0.4711507777162235}, {0.6763808635679435, -1.066834102433016}, {1.628937145922176, -0.5201745023045459}, {0.4726632929995124, 0.3807788876958592}}},
        {"root(3,z)", {{1.065469733476672, 0.4711507777162235}, {0.6763808635679435, -1.066834102433016}, {1.628937145922176, -0.5201745023045459}, {0.4726632929995124, 0.3807788876958592}}},
        {"e^z", {{0.1166259290193464, 1.644591201830844}, {0.1311280370236824, -0.03348248489957025}, {-13.12878308146216, 15.20078446306795}, {0.8868009117972078, 0.1797634443195351}}},
        {"ln(z)", {{0.4581453659370776, 1.249045772398254}, {0.7008992738279278, -3.017237659043032}, {1.6094379124341, -0.9272952180016122}, {-1.497866136776995, 2.034443935795703}}},
        {"log(z)", {{0.1989700043360188, 0.5424536865971469}, {0.3043966869934653, -1.310369665913074}, {0.6989700043360187, -0.4027191962733731}, {-0.6505149978319905, 0.8835477750576072}}},
        {"sin(z)", {{1.1278052468057, 1.868618519182647}, {-0.9378612777147958, 0.1051238165125638}, {3.853738037919377, 27.01681325800394}, {-0.1018367494212974, 0.2003301611488157}}},
        {"cos(z)", {{2.064433656760715, -1.020830949597697}, {-0.4292192986881662, -0.2296997296581414}, {-27.03494560307422, 3.851153334811777}, {1.014970670702622, 0.02010006102769189}}},
        {"tan(z)", {{0.0793244548039567, 0.9443729864226215}, {1.596689210770756, -1.099398135211779}, {-0.0001873462046294784, -0.999355987381473}, {-0.09638813085645422, 0.1992841510596105}}},
        {"arcsin(z)", {{0.2734872901415568, 1.226456871251406}, {-1.427924144520526, -1.328763370340808}, {0.6339838656391766, -2.305509031243477}, {-0.09819751113349835, 0.1996393853895331}}},
        {"arccos(z)", {{1.29730903665334, -1.226456871251406}, {2.998720471315422, 1.328763370340808}, {0.9368124611557198, 2.305509031243477}, {1.668993837928395, -0.1996393853895331}}},
        {"arctan(z)", {{1.276795025021113, 0.6412373393653842}, {-1.112111333987829, -0.04954423214593717}, {1.448306995231464, -0.1589971916799992}, {-0.1037481132176013, 0.2005866181312343}}},
        {"sinh(z)", {{0.03686082371280446, 1.124801247057923}, {-3.514110100973511, -0.9307821094643965}, {-6.548120040911003, 7.61923172032141}, {-0.09817008390542765, 0.1996635055138937}}},
        {"cosh(z)", {{0.07976510530654189, 0.5197899547729212}, {3.645238137997194, 0.8972996245648263}, {-6.580663040551157, 7.581552742746545}, {0.9849709957026355, -0.0199000611943586}}},
        {"tanh(z)", {{2.124799127742997, 0.2551492218136518}, {-0.968214572183509, -0.0170094613846015}, {1.000709536067233, -0.00490825806749606}, {-0.1037211500275058, 0.2006144842267547}}},
        {"arcsinh(z)", {{1.069311043158111, 1.171157259458373}, {-1.449208152255119, -0.1114779253684818}, {2.29991404087927, -0.9176168533514787}, {-0.1018639159801243, 0.2003035710993003}}},
        {"arccosh(z)", {{1.226456871251406, 1.29730903665334}, {1.328763370340808, -2.998720471315422}, {2.305509031243477, -0.9368124611557198}, {0.1996393853895331, 1.668993837928395}}},
        {"arctanh(z)", {{0.1469466662255298, 1.017221967897851}, {-0.5358800995910896, -1.489877611175685}, {0.1175009073114339, -1.409921049596575}, {-0.09641562020299617, 0.1992612228332101}}},
        {"sec(z)", {{0.3892233416434862, 0.1924650047020439}, {-1.811119354174798, 0.9692332737694965}, {-0.03625349691586887, -0.00516434460775318}, {0.9848638985356617, -0.01950383891470826}}},
        {"arccot(z)", {{0.2940013017737837, -0.6412373393653842}, {-0.4586849928070674, 0.04954423214593718}, {0.1224893315634321, 0.1589971916799992}, {-1.467048213577295, -0.2005866181312343}}},
        {"2^z", {{0.7162440799296137, 1.219423805723745}, {0.2462558441364415, -0.04310521115420535}, {-7.461496614688569, -2.885492725513448}, {0.9240817705353414, 0.1289319380929055}}},
        {"z^z", {{0.04946848764596379, 0.1866662550023622}, {0.105526156991835, -0.04762399611351876}, {-2.997990598421401, -0.623784586279047}, {0.6775032927316419, -0.3727807335377776}}},
        {"z^3/(z-1)", {{-0.7000000000000001, 2.4}, {2.606465517241379, 0.7775862068965518}, {-2.9, -27.8}, {-0.01, 3.816391647148975e-19}}},
        {"z^(-2)", {{-0.32, -0.24}, {0.2385798816568047, -0.06059171597633136}, {-0.0112, 0.0384}, {-12, 16}}},
        {"conj(z)z", {{2.5, 0}, {4.062499999999999, 0}, {25, 0}, {0.05000000000000001, 0}}},
        {"1/z", {{0.2, -0.6}, {-0.4923076923076923, 0.06153846153846154}, {0.12, 0.16}, {-2, -4}}},
        {"log_2(z)", {{0.6609640474436812, 1.801992141682287}, {1.011183906514227, -4.352953807884807}, {2.321928094887362, -1.337804212450976}, {-2.160964047443681, 2.935082177139085}}},
    };
    const auto near = [](Z a, Z b, double error) { return std::abs(a - b) <= error * std::max(1.0, std::abs(b)); };
    for (const Reference& r : references)
        for (std::size_t i = 0; i < 4; ++i)
            for (const bool simplify : {true, false}) {
                const std::string z = "z=" + formatNumber(zs[i].real()) + "+" + formatNumber(zs[i].imag()) + "i";
                const Z got = complexValue(complexOne({z, r.text}, simplify));
                CHECK(near(got, r.values[i], 1e-12), "%s, %s = %.15g + %.15g i", z.c_str(), r.text, got.real(), got.imag());
            }

    struct Known {
        std::vector<std::string> lines;
        Z value;
    };
    const double pi = std::numbers::pi, e = std::numbers::e;
    const Known known[] = {
        {{"i^2"}, -1}, {{"sqrt(-4)"}, {0, 2}}, {{"sqrt(4)"}, 2}, {{"e^(i pi)"}, -1}, {{"ln(-1)"}, {0, pi}},
        {{"log(-100)"}, {2, pi / std::numbers::ln10}}, {{"(-8)^(1/3)"}, {1, std::sqrt(3)}}, {{"((-8)^(1/3))^3"}, -8},
        {{"i^i"}, std::exp(-pi / 2)}, {{"(1+i)^20"}, -1024}, {{"(1+2i)(3-i)"}, {5, 5}}, {{"(1+2i)/(3-4i)"}, {-0.2, 0.4}},
        {{"|3+4i|"}, 5}, {{"real(3+4i)"}, 3}, {{"imag(3+4i)"}, 4}, {{"conj(3+4i)"}, {3, -4}}, {{"arg(-1)"}, pi},
        {{"arg(-1-i)"}, -3 * pi / 4}, {{"arg(5)"}, 0}, {{"real(2)"}, 2}, {{"imag(2)"}, 0}, {{"(3+4i).real"}, 3},
        {{"arccos(2)"}, {0, std::acosh(2)}}, {{"arccosh(0.5)"}, {0, pi / 3}}, {{"distance(1,i)"}, std::sqrt(2)},
        // Definitions, lists, conditions
        {{"z=1+i", "f(z)=z^2-1", "f(f(z))"}, {-4, -4}}, {{"a=2", "b=-3", "a+b i"}, {2, -3}}, {{"L=[1+i,2]", "L[1]"}, {1, 1}},
        {{"total([1,i,2i])"}, {1, 3}}, {{"mean([1,i])"}, {0.5, 0.5}}, {{"{i^2=-1:i,0}"}, {0, 1}}, {{"z=2+i", "{real(z)>1:z,0}"}, {2, 1}},
        {{"total(i[1...3])"}, {0, 6}}, {{"sort([2i,1,-1+i])[1]"}, {-1, 1}}, {{"(z^2 with z=2i)"}, -4},
        // i can still be the variable of something
        {{"sum_{i=1}^{5} i"}, 15}, {{"f(i)=i^2", "f(3)"}, 9}, {{"total([i for i=[1...4]])"}, 10},
        // Sums and products, short and long ones; integrals
        {{"sum_{n=0}^{200} (i/2)^n"}, {0.8, 0.4}}, {{"sum_{n=1}^{100} (-1)^n/n"}, -0.68817217931019520324},
        {{"prod_{n=1}^{50} i"}, -1}, {{"prod_{n=1}^{3} (n+i)"}, {0, 10}},
        {{"int_0^1 e^(i t) dt"}, {std::sin(1), 1 - std::cos(1)}}, {{"int_{-1}^1 sqrt(t) dt"}, {2 / 3., 2 / 3.}},
        {{"int_0^1 ln(t) dt"}, -1}, {{"int_0^4 sqrt(t) dt"}, 16 / 3.},
        // Derivatives, for which conj(z) doesn't depend on z
        {{"f(z)=z^3", "f'(1+i)"}, {0, 6}}, {{"f(z)=z^3", "f''(1+i)"}, {6, 6}}, {{"z=1+i", "d/dz z^2"}, {2, 2}},
        {{"f(z)=conj(z)", "f'(1+i)"}, 0}, {{"f(z)=z conj(z)", "f'(1+2i)"}, {1, -2}}, {{"f(z)=e^(z^2)", "f'(i)"}, {0, 2 / e}},
        {{"f(x)=sqrt(x)", "f'(4)"}, 0.25}, {{"f(z)=sqrt(z)", "f'(0i-4)"}, {0, -0.25}}, {{"g(t)=e^(i t)", "g'(0)"}, {0, 1}},
        {{"f(z)=z^2", "total(f'([i,2i]))"}, {0, 6}}};
    for (const Known& k : known) {
        const Analysis a = complexOne(k.lines);
        const Z got = complexValue(a);
        CHECK(near(got, k.value, 1e-11), "%s = %.15g + %.15g i %s", k.lines.back().c_str(), got.real(), got.imag(), a.error.c_str());
    }
    const Z series = (1.0 - std::pow(Z(0, 0.5), 21)) / (1.0 - Z(0, 0.5));
    CHECK(near(complexValue(complexOne({"sum_{n=0}^{20} (i/2)^n"})), series, 1e-14), "a short sum");

    // What they're drawn as
    Analysis a = complexOne({"[1,i,2i-1]"});
    CHECK(a.kind == Kind::Points && a.isComplex && a.isList && a.points.size() == 3 && a.points[2].x.value == -1 && a.points[2].y.value == 2, "a list");
    CHECK(complexOne({"1+i, 2i"}).points.size() == 2, "several on a line");
    CHECK(complexOne({"polygon(1,i,-1)"}).curve->polygons[0].points[1] == std::pair(0.0, 1.0), "a polygon");
    for (const char* s : {"e^(i t)", "f(t)=e^(i t)"}) {
        a = complexOne({s});
        CHECK(a.curve && a.curve->parametric.size() == 1 && a.parameter == "t" && std::fabs(a.curve->parametric[0].y(1, 0) - std::sin(1)) < 1e-15, "%s is a curve", s);
    }
    a = complexOne({"f(z)=z^2+i"});
    CHECK(a.kind == Kind::Definition && a.error.empty(), "a function of complex numbers isn't drawn");
    a = complexOne({"f(z)=z^2", "|f(x+i y)|<2"});
    CHECK(a.curve && a.curve->regions[0](1, 0.9) > 0 && a.curve->regions[0](1, 1.1) < 0, "a region");
    a = complexOne({"y=e^(i x)+e^(-i x)"});
    CHECK(a.curve && std::fabs(a.curve->boundaries[0].function(1, 0) - 2 * std::cos(1)) < 1e-15, "real, although it doesn't look like it");
    a = complexOne({"y=sqrt(x)^2"});
    CHECK(a.curve && std::fabs(a.curve->boundaries[0].function(-3, 0) + 3) < 1e-15 * 4, "real again, after a square root");
    CHECK(complexOne({"sin(90)"}).value == std::sin(90) && analyze(inputsOf({"sin(90)"}), true, true, 0, true)[0].value == std::sin(90), "always radians");

    // Numbers to change by dragging, with the sign in front of the second
    a = complexOne({"z = -1 - 2.5i"});
    CHECK(a.name == "z" && a.points[0].x.begin == 4 && a.points[0].x.end == 6 && a.points[0].y.begin == 9 && a.points[0].y.end == 12 &&
          a.points[0].y.sign == 7 && a.points[0].y.value == -2.5, "where the numbers are");
    a = complexOne({"2i"});
    CHECK(a.points[0].y.isLiteral() && a.points[0].y.sign < 0 && !a.points[0].x.isLiteral(), "just an imaginary part");
    a = complexOne({"a=1", "b=2", "a+b i"});
    CHECK(a.points[0].x.variable == "a" && a.points[0].y.variable == "b", "sliders");
    a = complexOne({"a=1", "b=2", "a-b i"});
    CHECK(a.points[0].y.variable.empty(), "the opposite of a slider");
    for (const char* s : {"(1+2i)^2", "3(1+2i)", "1+2i+i", "1−2i"}) {
        a = complexOne({s});
        CHECK(a.isComplex && !a.points[0].y.isLiteral(), "%s can't be dragged up", s);
    }

    a = complexOne({"z=1+2i", "z->z^2"});
    CHECK(a.updates.size() == 1 && a.updates[0].second == "-3+4i" && near(complexValue(complexOne({"z=" + a.updates[0].second})), {-3, 4}, 0), "an action");

    for (const char* s : {"i=2", "i->2", "y=2i", "y=e^(i x)", "e^(i x)", "x+i", "(x+i y)^2=1", "i<2", "max(i,1)", "i!", "(i,2)", "floor(i)", "median([1,i])", "sqrt(t)", "real((1,2))"})
        CHECK(complexOne({s}).kind == Kind::Error, "%s should be an error", s);
    CHECK(one("1+2i").needsComplex && one("real(3)").needsComplex && !one("1+2j").needsComplex && !complexOne({"1+j"}).needsComplex, "complex mode would help");
    CHECK(one("sqrt(-1)").kind == Kind::Value && std::isnan(one("sqrt(-1)").value) && one("(-8)^(1/3)").value == -2, "only in complex mode");

    // Everything else stays the way it is, except maybe for the order in which it's calculated.
    auto alike = [](const Curve& a, const Curve& b) {
        if (a == b) return true;
        bool same = a.boundaries.size() == b.boundaries.size() && a.regions.size() == b.regions.size() && a.parametric == b.parametric;
        auto compare = [&](const Program& f, const Program& g) {
            same &= f.code.size() == g.code.size();
            for (double x = -9.3; x < 10; x += 0.7) {
                const double v = f(x, 4 * std::sin(x)), w = g(x, 4 * std::sin(x));
                same &= v == w || (std::isnan(v) && std::isnan(w));
            }
        };
        for (std::size_t i = 0; same && i < a.boundaries.size(); ++i) compare(a.boundaries[i].function, b.boundaries[i].function);
        for (std::size_t i = 0; same && i < a.regions.size(); ++i) compare(a.regions[i], b.regions[i]);
        return same;
    };
    CHECK(*one("y=x {x>0}").curve == *one("y=x {x>0}").curve, "with a restriction, which would be plotted again");
    for (const Graph& graph : kGraphs) {
        if (graph.mode != Graph::Plane) continue;
        const auto plain = analyze(graph.lines), same = analyze(inputsOf(graph.lines), false, true, 0, true);
        for (std::size_t i = 0; i < plain.size(); ++i)
            CHECK(plain[i].kind == same[i].kind && plain[i].value == same[i].value && bool(plain[i].curve) == bool(same[i].curve) &&
                  (!plain[i].curve || alike(*plain[i].curve, *same[i].curve)), "%s: %s isn't the same in complex mode", graph.name, graph.lines[i].c_str());
    }
    for (const char* s : {"y=sqrt(x)", "y=ln(x)", "y=arcsin(x/2)", "y=x^x", "y=-sqrt(9-x^2)/2", "r=sqrt(cos(theta))", "y>sqrt(x)", "(sqrt(t),t)", "y=int_0^x sqrt(t) dt"})
        CHECK(*one(s).curve == *complexOne({s}).curve, "%s is calculated in another way", s);

    auto written = [](const std::vector<std::string>& lines) { return writeDerivatives(inputsOf(lines), lines.size() - 1, false, true); };
    CHECK(written({"d/dx (x^2+i x)"}).text == "2x+i", "%s", written({"d/dx (x^2+i x)"}).text.c_str());
    CHECK(written({"d/dx sqrt(x)"}).text == written({"d/dx x^(1/2)"}).text && !written({"d/dx sqrt(x)"}).text.empty(), "a root's derivative");
    CHECK(written({"z=1+i", "d/dx |z x+1|"}).text == "(4x+2)/(2sqrt((x+1)^2+x^2))", "written as %s", written({"z=1+i", "d/dx |z x+1|"}).text.c_str());
    CHECK(written({"d/dx (x+floor(2))"}).text == "1" && written({"d/dx (x^2 mod(1,0))"}).error == writeDerivatives(inputsOf({"d/dx (x^2 mod(1,0))"}), 0).error, "undefined, but not complex");
    CHECK(!written({"d/dx real(x)"}).error.empty(), "written as %s", written({"d/dx real(x)"}).text.c_str());

    Document d;
    d.settings.complex = true;
    std::string error;
    CHECK(readDocument(writeDocument(d), error)->settings.complex && readDocument("desmic 1\n", error)->settings.complex == false, "in a file");
}

// ---------------------------------------------------------------- whole graphs

// One of kGraphs with its first line moved somewhere
struct MovedGraph {
    std::vector<std::string> lines;
    std::vector<Analysis> analyses;

    MovedGraph(const Graph& graph, double phase)
        : lines(moved(graph, phase)), analyses(analyzed(graph, movedInputs(graph, phase))) {}

    const Analysis& operator[](const std::string& line) const {
        const auto found = std::find(lines.begin(), lines.end(), line);
        if (found != lines.end()) return analyses[std::size_t(found - lines.begin())];
        CHECK(false, "there's no line %s", line.c_str());
        return analyses[0];
    }
    double value(std::size_t line) const { return analyses[line].value; }
    // Of y = f(x), or the difference between the sides of an equation
    double at(const std::string& line, double x, double y = 0) const {
        const Program* p = programOf((*this)[line]);
        return p ? (*p)(x, y) : NAN;
    }
    std::pair<double, double> point(const std::string& line, std::size_t i = 0) const {
        const auto& points = (*this)[line].points;
        if (i >= points.size()) return {NAN, NAN};
        return {points[i].x.value, points[i].y.value};
    }
    std::pair<double, double> along(const std::string& line, double t, std::size_t i = 0) const {
        const auto& curve = (*this)[line].curve;
        if (!curve || i >= curve->parametric.size()) return {NAN, NAN};
        return {curve->parametric[i].x(t, t), curve->parametric[i].y(t, t)};
    }
    // In 3D
    SpacePoint spacePoint(const std::string& line, std::size_t i = 0) const {
        const auto& points = (*this)[line].points;
        if (i >= points.size()) return {NAN, NAN, NAN};
        return {points[i].x.value, points[i].y.value, points[i].z.value};
    }
    SpacePoint spaceAlong(const std::string& line, double t) const {
        const auto& curve = (*this)[line].curve;
        if (!curve || curve->space.curves.empty()) return {NAN, NAN, NAN};
        const SpaceCurve& c = curve->space.curves[0];
        return {c.x(t, t), c.y(t, t), c.z(t, t)};
    }
    // A height, or the difference between the sides of an equation
    double inSpace(const std::string& line, SpacePoint p) const {
        const auto& curve = (*this)[line].curve;
        if (!curve || curve->space.surfaces.empty()) return NAN;
        const double* const inputs[] = {&p[0], &p[1], &p[2]};
        double value;
        curve->space.surfaces[0].x.evalInputs(inputs, &value, 1);
        return value;
    }
    Shape shape(const std::string& line) const {
        const auto& curve = (*this)[line].curve;
        if (curve && !curve->space.shapes.empty()) return curve->space.shapes[0];
        return {Shape::Arrow, {{NAN, NAN, NAN}, {NAN, NAN, NAN}}};
    }
};
static SpacePoint operator+(SpacePoint a, SpacePoint b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
static SpacePoint operator*(double k, SpacePoint a) { return {k * a[0], k * a[1], k * a[2]}; }
static SpacePoint operator-(SpacePoint a, SpacePoint b) { return a + -1 * b; }
static double dot(SpacePoint a, SpacePoint b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static double size(SpacePoint a) { return std::sqrt(dot(a, a)); }

static void testGraphs() {
    using std::sin, std::cos, std::hypot;
    using P = std::pair<double, double>;
    auto apart = [](P a, P b) { return std::hypot(a.first - b.first, a.second - b.second); };
    for (const double phase : {0.3, 1.9, 3.5, 5.2}) {
        std::size_t next = 0;
        auto graph = [&] {
            const Graph& g = kGraphs[next++];
            MovedGraph m(g, phase);
            for (std::size_t i = 0; i < m.lines.size(); ++i)
                CHECK(m.analyses[i].kind != Kind::Error, "%s, %s: %s", g.name, m.lines[i].c_str(),
                      m.analyses[i].error.c_str());
            return m;
        };
        auto same = [&](double a, double b, const char* what) {
            CHECK(std::fabs(a - b) <= 1e-8 * std::max(1.0, std::fabs(b)), "%s: %s is %.12g instead of %.12g",
                  kGraphs[next - 1].name, what, a, b);
        };
        {
            const MovedGraph m = graph(); // derivatives
            const double c = m.value(0), x = 1.7;
            auto f = [](double x) { return 2 * sin(x) + x * x * x / 40; };
            auto slope = [](double x) { return 2 * cos(x) + 3 * x * x / 40; };
            same(m.at("y = f'(x)", x), slope(x), "f'");
            same(m.at("y = f''(x)", x), -2 * sin(x) + 6 * x / 40, "f''");
            same(m.at("y = f'(c)(x-c) + f(c)", c + 2), f(c) + 2 * slope(c), "the tangent");
            same(m.at("y = f(c) - (x-c)/f'(c)", c + 2), f(c) - 2 / slope(c), "the normal");
            same(m.at("y = int_0^x f(t) dt", x), 2 - 2 * cos(x) + x * x * x * x / 160, "the integral");
            same(m["k = (1+f'(c)^2)/f''(c)"].value,
                 (1 + slope(c) * slope(c)) / (-2 * sin(c) + 6 * c / 40), "the center's height");
            same(m.at("(x - c + f'(c) k)^2 + (y - f(c) - k)^2 = k^2 (1+f'(c)^2)", c, f(c)), 0,
                 "where the circle of curvature touches");
        }
        {
            const MovedGraph m = graph(); // Taylor polynomials
            const double c = m.value(0), x = c + 0.01, f = 3 * sin(x) * std::exp(-x * x / 20);
            same(m.at("y = f(x)", x), f, "f");
            CHECK(std::fabs(m.at("y = T_4(x)", x) - f) < 1e-9, "the 4th is off by %g",
                  m.at("y = T_4(x)", x) - f);
            const double third = m.at("y = T_3(x)", x) - f, wider = m.at("y = T_3(x)", c + 0.02) -
                                 m.at("y = f(x)", c + 0.02);
            CHECK(std::fabs(wider / third - 16) < 1, "the error of the 3rd grows by %g", wider / third);
        }
        {
            const MovedGraph m = graph(); // a triangle
            const P a = m.point(m.lines[0]), b = m.point("B = (0, 4)"), c = m.point("C = (6, -2)");
            const P o = m.point(m.lines[13]), h = m.point("H = A + B + C - 2O");
            const P i = m.point("I = (distance(B, C)A + distance(C, A)B + distance(A, B)C)/p");
            CHECK(m.lines[13].starts_with("O = "), "the circumcenter has moved in the list");
            same(apart(o, a), apart(o, b), "the circumcenter's distance to B");
            same(apart(o, a), apart(o, c), "the circumcenter's distance to C");
            same((h.first - a.first) * (b.first - c.first) + (h.second - a.second) * (b.second - c.second), 0,
                 "the altitude from A");
            auto toSide = [&](P p, P q) {
                return std::fabs((q.first - p.first) * (i.second - p.second) -
                                 (q.second - p.second) * (i.first - p.first)) / apart(p, q);
            };
            const double r = toSide(a, b);
            same(toSide(b, c), r, "the incenter's distance to BC");
            same(toSide(c, a), r, "the incenter's distance to CA");
            same(m.at("distance((x, y), I) = abs(d)/(2p)", i.first, i.second + r), 0, "the incircle");
            same(m.at("distance((x, y), A) = distance((x, y), B)", o.first, o.second), 0, "a bisector");
        }
        {
            const MovedGraph m = graph(); // a Bezier curve
            const P a = m.point(m.lines[0]), points[] = {a, {-1, 5}, {3, -4}, {7, 3}};
            auto bezier = [&](double t, bool slope) {
                const double u = 1 - t;
                const double weights[2][4] = {{u * u * u, 3 * u * u * t, 3 * u * t * t, t * t * t},
                                              {-3 * u * u, 3 * u * u - 6 * u * t, 6 * u * t - 3 * t * t, 3 * t * t}};
                P sum{0, 0};
                for (int k = 0; k < 4; ++k)
                    sum.first += weights[slope][k] * points[k].first, sum.second += weights[slope][k] * points[k].second;
                return sum;
            };
            same(apart(m.along("Z(t)", 0.3), bezier(0.3, false)), 0, "the curve");
            const P third = m.along("Z'(t)/3", 0.7), slope = bezier(0.7, true);
            same(apart(third, {slope.first / 3, slope.second / 3}), 0, "its derivative");
            same(apart(m.along("L(Q(A, B, C, v), Q(B, C, D, v), t)", 0.4), bezier(0.4, false)), 0, "the construction");
            const char* normals = "[Z(s) + t(-Z'(s).y, Z'(s).x)/12 for s = [0, 0.05...1]]";
            for (const int k : {0, 7, 20}) {
                const P d = bezier(k / 20., true), from = m.along(normals, 0, k), to = m.along(normals, 1, k);
                same(apart(from, bezier(k / 20., false)), 0, "the beginning of a normal");
                same(apart(to, {from.first - d.second / 12, from.second + d.first / 12}), 0, "the end of a normal");
            }
        }
        {
            const MovedGraph m = graph(); // conic sections
            const double a = m.value(0);
            const P e = m.point("E = (a cos(u), b sin(u))");
            same(m.at("x^2/a^2 + y^2/b^2 = 1", e.first, e.second), 0, "a point on the ellipse");
            // The tangent goes along the ellipse there.
            same(m.at("x E.x/a^2 + y E.y/b^2 = 1", e.first - a * sin(1), e.second + 2 * cos(1)), 0, "the tangent");
            same(m.at("y^2 = 4a x", a, 2 * a), 0, "the parabola");
            if (a > 2) same(apart(e, m.point("(q, 0), (-q, 0)")) + apart(e, m.point("(q, 0), (-q, 0)", 1)), 2 * a, "the way between the foci");
        }
        {
            const MovedGraph m = graph(); // level lines
            const P p = m.point(m.lines[0]);
            const double dx = cos(p.first) * cos(p.second) + p.second / 12, dy = -sin(p.first) * sin(p.second) + p.first / 12;
            same(m.at("0 = g(x, y) - g(P.x, P.y)", p.first, p.second), 0, "the level line through P");
            const char* gradient = "P + t(g_1(P.x, P.y), g_2(P.x, P.y))";
            same(apart(m.along(gradient, 1), {p.first + dx, p.second + dy}), 0, "the gradient");
            same(m.at("0 = g_1(P.x, P.y)(x-P.x) + g_2(P.x, P.y)(y-P.y)", p.first - dy, p.second + dx), 0, "the tangent");
            CHECK(m["[-1.5, -1...1.5] = g(x, y)"].curve->boundaries.size() == 7, "seven level lines");
        }
        {
            const MovedGraph m = graph(); // polar curves
            const double a = m.value(0), t = 2.2;
            same(apart(m.along("r = a cos(b theta)", t), {a * cos(3 * t) * cos(t), a * cos(3 * t) * sin(t)}), 0, "the rose");
            same(m.along("r = a/(1 + 0.6cos(theta))", 0).first, a / 1.6, "the ellipse");
        }
        {
            const MovedGraph m = graph(); // an oscillator
            const double b = m.value(0), x = 1.3, h = 4 * std::exp(-b * x) * cos(3 * x);
            const double slope = -4 * std::exp(-b * x) * (b * cos(3 * x) + 3 * sin(3 * x));
            same(m.at("y = h'(x) {x > 0}", x), slope, "the speed");
            same(m.at("y = (h'(x)^2 + w^2 h(x)^2)/(2w^2) {x > 0}", x), (slope * slope + 9 * h * h) / 18, "the energy");
            same(apart(m.along("(h(9t), h'(9t)/w)", x / 9), {h, slope / 3}), 0, "the phase");
            CHECK(std::isnan(m.at("y = h(x) {x > 0}", -1)), "the oscillator before it starts");
        }
        {
            const MovedGraph m = graph(); // waves
            const double w = m.value(0), x = -0.8;
            same(m.at("y = f(x) + g(x)", x), 2 * sin(2 * x - w) + 2 * sin(2.4 * x + w), "the sum");
            same(m.at("y = f'(x) + g'(x)", x), 4 * cos(2 * x - w) + 4.8 * cos(2.4 * x + w), "the derivative");
            CHECK(m["y = 2sin(k x - w N)/N"].curve->boundaries.size() == 6, "six waves");
        }
        {
            const MovedGraph m = graph(); // Fourier series
            const double a = m.value(0), x = 0.9;
            double slope = 0, area = 0;
            for (int k = 0; k <= 9; ++k)
                slope += 8 / std::pow(std::numbers::pi, 2) * (k % 2 ? -1 : 1) * a * cos((2 * k + 1) * a * x) / (2 * k + 1);
            for (int k = 1; k < 18; k += 2) area += 4 / std::numbers::pi * (1 - cos(k * a * x)) / (k * k * a);
            same(m.at("y = v'(x) - 3", x), slope - 3, "the derivative of the triangle wave");
            same(m.at("y = int_0^x s(t) dt", x), area, "the integral of the square wave");
        }
        {
            const MovedGraph m = graph(); // normal distributions
            const double mean = m.value(0), top = 8 / (1.5 * std::sqrt(2 * std::numbers::pi));
            same(m.at("y = 8p(x)", mean + 1.5), top * std::exp(-0.5), "the density");
            same(m.at("y = 8p''(x)", mean + 1.5), 0, "where the density turns");
            same(m.at("y = 4int_{-20}^{x} p(t) dt", mean + 1.5), 2 + 2 * std::erf(std::sqrt(0.5)), "the area");
        }
        {
            const MovedGraph m = graph(); // a direction field
            const double a = m.value(0);
            const auto& arrows = m["[(i, j) + t D((1, f(i, j))) for i = [-9...9], j = [-6...6]]"];
            CHECK(arrows.curve && arrows.curve->parametric.size() == 19 * 13, "all arrows");
            for (const int i : {-9, 0, 4}) {
                const std::size_t k = std::size_t(i + 9 + 19 * (2 + 6)); // where y is 2
                const double slope = a * sin(i) - 1, length = 0.35 / hypot(1, slope);
                const P to = m.along("[(i, j) + t D((1, f(i, j))) for i = [-9...9], j = [-6...6]]", 1, k);
                same(apart(to, {i + length, 2 + slope * length}), 0, "an arrow");
            }
            // A solution has the slope that the field says.
            const char* solution = "y = a (b sin(x) - cos(x))/(1+b^2) + 3e^(-b x)";
            const double x = 0.6, y = m.at(solution, x);
            const double slope = (m.at(solution, x + 1e-5) - m.at(solution, x - 1e-5)) / 2e-5;
            CHECK(std::fabs(slope - (a * sin(x) - 0.5 * y)) < 1e-6, "the solution has the slope %g", slope);
        }
        {
            const MovedGraph m = graph(); // statistics
            const double shift = m.value(0), xs[] = {1.2, 2.5, 3.1, 4.7, 5.5, 6.2, 7.9}, ys[] = {2.1, 3.9, 6.2, 8.8, 11.4, 12.1, 16.3};
            double x = 0, y = 0, xx = 0, xy = 0, yy = 0;
            for (int i = 0; i < 7; ++i) x += xs[i] / 7, y += ys[i] / 7;
            for (int i = 0; i < 7; ++i)
                xx += (xs[i] - x) * (xs[i] - x), xy += (xs[i] - x) * (ys[i] - y), yy += (ys[i] - y) * (ys[i] - y);
            const double at = 2.2 + shift, line = y + xy / xx * (at - x - shift);
            CHECK(std::fabs(m.at("y = p x + q", at) - line) < 1e-6, "the regression is %g instead of %g", m.at("y = p x + q", at), line);
            CHECK(std::fabs(m["total(R)"].value) < 1e-6, "what's left adds up to %g", m["total(R)"].value);
            same(m.at("y = D.cdf(x)", x + shift), 0.5, "half of the distribution");
            same(m["corr(L, M)"].value, xy / std::sqrt(xx * yy), "the correlation");
            CHECK(m["histogram(M, 2)"].curve && m["boxplot(L, -3)"].curve && !m["ttest(L, M)"].summary.empty(), "pictures of the samples");
        }
        {
            const MovedGraph m = graph(); // pictures
            const double a = m.value(0);
            const auto& corners = m["polygon(R(S, a))"].curve->polygons[0].points;
            const P s[] = {{1, 0}, {3, -0.5}, {4, 0}, {3, 0.5}};
            for (std::size_t i = 0; i < 4; ++i)
                same(apart(corners[i], {s[i].first * cos(a) - s[i].second * sin(a), s[i].first * sin(a) + s[i].second * cos(a)}), 0, "a corner");
            same(apart(m.point("(5cos(K), 5sin(K))", 3), {5 * cos(a + std::numbers::pi / 2), 5 * sin(a + std::numbers::pi / 2)}), 0, "the third hour");
            double most = -1e9, sum = 0;
            for (int k = 1; k <= 200; ++k) {
                const double v = k / 20. * sin(a) + sin(k / 9.) * cos(a);
                most = std::max(most, v), sum += v / 200;
            }
            same(m["max(V)"].value, most, "the highest"), same(m["mean(V)"].value, sum, "the mean height");
            CHECK(m["C = hsv(100a, 1, 0.8)"].colors.size() == 1, "a color");
        }
        {
            const MovedGraph m = graph(); // a game
            const double p = m.value(0), h = p < 4 ? p * p / 4 : 8 - p;
            const double area = p < 4 ? p * p * p / 12 : 16. / 3 + 8 * (p - 4) - (p * p - 16) / 2;
            same(m.point("B = (p, h(p))").second, h, "the player's height");
            same(m["s = int_0^p h(x) dx"].value, area, "the area so far");
            const auto& step = m["{p < 8: p -> p + v, p -> 0}"].updates;
            CHECK(step.size() == 1 && step[0].first == "p" && std::fabs(std::stod(step[0].second) - p - 0.5) < 1e-9, "the next step");
            same(m.at("y = h(p) + h'(p)(x - p) {abs(x - p) < 2}", p + 1), h + (p < 4 ? p / 2 : -1), "the way it goes on");
        }
        {
            const MovedGraph m = graph(); // complex numbers
            const double a = m.value(0);
            same(apart(m.point("f(w)"), {0, 0}), 0, "what's moved to the center");
            same(hypot(m.along("f(e^(2pi i t))", 0.3).first, m.along("f(e^(2pi i t))", 0.3).second), 1, "the circle, which stays");
            same(m.point("f'(w)").first, 1 / (1 - a * a - 0.25), "the derivative there");
        }
        {
            const MovedGraph m = graph(); // a long document
            const double a = m.value(0), x = 0.7;
            double value = x, slope = 1;
            for (int i = 1; i <= 12; ++i) {
                value = value / 2 + sin(i * x / 4), slope = slope / 2 + i / 4. * cos(i * x / 4);
                if (i == 7) same(m.at("y = f_{7}'(x) + b_{7}", x), slope + 7 / 4., "a derivative in the middle");
            }
            same(m.at("y = f_{12}(x) + a", x), value + a, "the last one");
        }
        {
            const MovedGraph m = graph(); // up to b
            const double b = m.value(0), u = b / 6;
            const P a{-5, -2}, c{6, -1};
            const auto& bezier = m["(1-t)^2 A + 2t(1-t)B + t^2 C"].curve;
            const P end{(1 - u) * (1 - u) * a.first + u * u * c.first, (1 - u) * (1 - u) * a.second + 8 * u * (1 - u) + u * u * c.second};
            const Geometry g = plot(*bezier, View{0, 0, 0.02, 0.02, 900, 600});
            const Segment& last = g.segments.back();
            CHECK(g.parameters.front().first == 0 && std::fabs(g.parameters.back().second - u) < 1e-12 &&
                      apart({g.worldX(last.bx), g.worldY(last.by)}, end) < 1e-4, "the curve doesn't end where the slider says");
        }
        {
            const MovedGraph m = graph(); // three points in 3D
            const SpacePoint a = m.spacePoint(m.lines[0]), b{0, 4, -3}, c{4, -1, 3}, center = 1. / 3 * (a + b + c);
            same(size(m.spaceAlong("(1-t)C + t A", 0.25) - (0.75 * c + 0.25 * a)), 0, "a side");
            same(size(m.spaceAlong("(1-t)^2 A + 2t(1-t)B + t^2 C", 0.5) - (0.25 * a + 0.5 * b + 0.25 * c)), 0, "the Bezier curve");
            const char* through = "(1-t)(1-2t)A + 4t(1-t)B + t(2t-1)C";
            same(size(m.spaceAlong(through, 0) - a) + size(m.spaceAlong(through, 0.5) - b) + size(m.spaceAlong(through, 1) - c), 0,
                 "the curve through all three");
            const Shape arrow = m.shape("vector(G, G + 2N/|N|)");
            const SpacePoint n = arrow.points[1] - arrow.points[0];
            same(size(arrow.points[0] - center), 0, "the beginning of the normal");
            same(size(n), 2, "its length");
            same(dot(n, b - a), 0, "its angle to AB"), same(dot(n, c - a), 0, "its angle to AC");
            same(m.inSpace("distance((x, y, z), B) = distance(A, B)", a), 0, "the sphere through A");
            for (const SpacePoint& p : {b, c}) same(m.inSpace("N * ((x, y, z) - A) = 0", p), 0, "the plane through all three");
        }
        {
            const MovedGraph m = graph(); // the same up to b
            const double b = m.value(0);
            const SpacePoint p = m.spacePoint("(1-b)^2 A + 2b(1-b)B + b^2 C");
            const View v = SpaceView{}.view;
            const auto lines = plot(*m["(1-t)^2 A + 2t(1-t)B + t^2 C"].curve, v).mesh.lines;
            const Mesh::Line& last = lines.back();
            same(size(m.spaceAlong("(1-t)^2 A + 2t(1-t)B + t^2 C", b) - p), 0, "the point at b");
            CHECK(size(SpacePoint{last.bx * v.unitsX, last.by * v.unitsY, last.bz * v.unitsZ} - p) < 1e-4, "the curve doesn't end at b");
        }
        {
            const MovedGraph m = graph(); // a tangent plane
            const double c = m.value(0), d = 0.5, f = 2 * sin(c) * cos(d) + c * d / 8;
            const double dx = 2 * cos(c) * cos(d) + d / 8, dy = -2 * sin(c) * sin(d) + c / 8;
            same(m.inSpace("z = f(x, y)", {c, d, 0}), f, "the surface");
            same(m.inSpace("z = f(c, d) + g(c, d)(x - c) + h(c, d)(y - d)", {c + 1, d - 2, 0}), f + dx - 2 * dy, "the plane");
            const Shape arrow = m.shape("vector(P, P + (-g(c, d), -h(c, d), 1))");
            const SpacePoint n = arrow.points[1] - arrow.points[0];
            same(dot(n, {1, 0, dx}), 0, "the normal's angle to x"), same(dot(n, {0, 1, dy}), 0, "the normal's angle to y");
            same(m["k = |(g(c, d), h(c, d), 1)|"].value, size({dx, dy, 1}), "the normal's length");
        }
        {
            const MovedGraph m = graph(); // solids
            const double a = m.value(0);
            same(m["4pi a^3/3"].value, 4 * std::numbers::pi * a * a * a / 3, "a volume");
            same(size(m.spacePoint("[S(k) for k = [0...12]]", 12) - SpacePoint{a * cos(12), a * sin(12), 4}), 0, "the spiral's end");
            CHECK(m["x^2 + y^2 + z^2 < a^2"].curve->space.solids.size() == 1 && m["z = [-3, -a, a]"].curve->space.surfaces.size() == 3 &&
                      m["sphere((a, 0, 0), a/4)"].curve->space.shapes[0].size == a / 4, "the shapes");
        }
        {
            const MovedGraph m = graph(); // a knot
            const double a = m.value(0), u = 2.1, v = 0.8;
            const SpacePoint k{(3 + cos(3 * u)) * cos(2 * u), (3 + cos(3 * u)) * sin(2 * u), sin(3 * u)};
            same(size(m.spaceAlong("K(t)", u) - k), 0, "the knot");
            const Surface& tube = m["K(u) + a(F(u)cos(v) + (F(u) cross T(u))sin(v))/2"].curve->space.surfaces[0];
            same(size(SpacePoint{tube.x(u, v), tube.y(u, v), tube.z(u, v)} - k), a / 2, "the tube's radius");
            const auto along = m.shape("vector(K(a), K(a) + 2T(a))").points, across = m.shape("vector(K(a), K(a) + 2F(a))").points;
            same(size(along[1] - along[0]), 2, "the direction's length");
            same(dot(along[1] - along[0], across[1] - across[0]), 0, "the angle between both arrows");
        }
        {
            const MovedGraph m = graph(); // a construction
            const P a = m.point(m.lines[0]), b{1, 5}, c{6, -2}, o = m.point("O = intersection(b[1], b[2])");
            const P h = m.point("H = intersection(h(A, B, C), h(B, C, A))"), i = m.point(m.lines[12]), p = m.point("P = glider(c, 0.6)");
            same(h.first + 2 * o.first, a.first + b.first + c.first, "the line through the centers");
            same(h.second + 2 * o.second, a.second + b.second + c.second, "the line through the centers");
            const double ab = apart(a, b), bc = apart(b, c), ca = apart(c, a), all = ab + bc + ca;
            same(i.first, (bc * a.first + ca * b.first + ab * c.first) / all, "the incenter");
            same(apart(o, p), apart(o, a), "the glider");
            const auto& angles = m["angles(T)"].values;
            same(angles.at(0) + angles.at(1) + angles.at(2), std::numbers::pi, "the sum of the angles");
            // Seen from anywhere on the circle, a side has the same angle, or what's left from it.
            same(sin(m["angle(A, P, B)"].values.at(0)), sin(angles[2]), "the angle on the circle");
            for (const Point& on : m["N = [intersection(n, k) for k = s]"].points)
                same(apart({on.x.value, on.y.value}, {(o.first + h.first) / 2, (o.second + h.second) / 2}), apart(o, a) / 2,
                     "the circle through nine points");
            same(2 * apart(o, {(a.first + b.first) / 2, (a.second + b.second) / 2}), apart(h, c), "the distance to a corner");
        }
        CHECK(next == kGraphs.size(), "graphs without a test");
    }
}

static bool sameNumbers(const std::vector<double>& a, const std::vector<double>& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](double u, double v) {
        return u == v || (std::isnan(u) && std::isnan(v));
    });
}
static bool sameAnalysis(const Analysis& a, const Analysis& b) {
    auto samePlace = [](const Coordinate& c, const Coordinate& d) {
        return sameNumbers({c.value}, {d.value}) && c.begin == d.begin && c.end == d.end && c.variable == d.variable &&
               c.column == d.column && c.row == d.row && c.sign == d.sign;
    };
    bool same = a.points.size() == b.points.size() && a.columns.size() == b.columns.size();
    for (std::size_t i = 0; same && i < a.points.size(); ++i)
        same = samePlace(a.points[i].x, b.points[i].x) && samePlace(a.points[i].y, b.points[i].y) &&
               samePlace(a.points[i].z, b.points[i].z) && a.points[i].column == b.points[i].column &&
               bool(a.points[i].glide) == bool(b.points[i].glide);
    for (std::size_t i = 0; same && i < a.columns.size(); ++i) same = sameNumbers(a.columns[i], b.columns[i]);
    auto texts = [](const Analysis& r) {
        return std::tie(r.kind, r.error, r.missing, r.needsComplex, r.needsSpace, r.isList, r.isAngle, r.isComplex, r.slider, r.name,
                        r.colors, r.updates, r.hasBins, r.isRandom, r.parameter, r.parameter2, r.isSurface, r.canExtend, r.hasDerivative);
    };
    auto numbers = [](const Analysis& r) {
        std::vector<double> all{r.value, r.rSquared};
        for (const auto* pairs : {&r.summary, &r.fitted})
            for (const auto& [name, value] : *pairs) all.push_back(double(name.size())), all.push_back(value);
        return all;
    };
    return same && texts(a) == texts(b) && sameNumbers(numbers(a), numbers(b)) && sameNumbers(a.values, b.values) &&
           sameNumbers(a.imaginary, b.imaginary) && bool(a.curve) == bool(b.curve) && (!a.curve || *a.curve == *b.curve);
}

// Only looking at what changed has to give the same as looking at everything.
static void testAnalyzer() {
    unsigned seed = 11;
    auto random = [&](std::size_t n) { return std::size_t((seed = seed * 1664525 + 1013904223) >> 8) % n; };
    std::size_t kept = 0, total = 0;
    Analyzer analyzer;
    std::vector<std::uint64_t> versions;
    auto check = [&](std::span<const Input> lines, Graph::Mode mode, const char* what) {
        const bool complex = mode == Graph::Complex, space = mode == Graph::Space;
        const auto all = analyze(lines, false, true, 0, complex, space);
        const auto& changed = analyzer.analyze(lines, false, true, 0, complex, space);
        CHECK(all.size() == changed.size(), "%s: %zu results", what, changed.size());
        for (std::size_t i = 0; i < std::min(all.size(), changed.size()); ++i) {
            CHECK(sameAnalysis(all[i], changed[i]), "%s: '%s' is still what it was before a change", what, lines[i].text.c_str());
            kept += std::find(versions.begin(), versions.end(), changed[i].version) != versions.end();
        }
        total += changed.size();
        versions.clear();
        for (const Analysis& a : changed) versions.push_back(a.version);
    };
    std::vector<Input> others;
    for (const char* s : {"t = 0.5", "theta = 1", "u = 2", "r = 2theta", "r = z", "random(3)", "a = random()", "f(x) = x^3", "c = 2", "a = 3", "b = c + 1",
                          "[1...4] ~ k [2, 3, 5, 6] + j", "[1, 2, 5] ~ j [1...3]^2", "(t, a t)", "P = (1, 2)", "", "f(3)", "a = b", "x_1 = [1...5]"})
        others.emplace_back().text = s;
    Input& table = others.emplace_back();
    table.columns = {{"x_1", {"1", "2", "a"}}, {"y_1", {"2", "c", "5"}}, {"x_1^2 + k", {}}};
    for (const Graph& g : kGraphs) {
        for (double phase : {0.2, 0.4, 0.6}) check(movedInputs(g, phase), g.mode, g.name);
        auto lines = movedInputs(g, 0.6);
        lines.emplace_back();
        for (const char c : std::string(g.typed)) {
            lines.back().text += c;
            check(lines, g.mode, g.name);
        }
        CHECK(analyzer.analyze(lines, false, true, 0, g.mode == Graph::Complex, g.mode == Graph::Space).back().kind != Kind::Error,
              "%s: %s", g.name, g.typed.c_str());
        for (int i = 0; i < 40; ++i) {
            const std::size_t at = random(lines.size());
            const auto place = lines.begin() + std::ptrdiff_t(at);
            switch (random(5)) {
            case 0: if (lines.size() > 1) lines.erase(place); break;
            case 1: lines.insert(place, others[random(others.size())]); break;
            case 2: lines.insert(place, Input(lines[random(lines.size())])); break;
            case 3: std::swap(lines[at], lines[random(lines.size())]); break;
            case 4: lines[at].bounds[1] = random(2) ? "a" : "2"; break;
            }
            check(lines, g.mode, g.name);
            const Input& also = others[random(others.size())];
            if (also.columns.empty())
                CHECK(sameAnalysis(analyzer.also(also.text), analyzeAlso(lines, also.text, false, 0, g.mode == Graph::Complex, g.mode == Graph::Space)),
                      "'%s' as one more line", also.text.c_str());
        }
    }
    CHECK(kept > total / 2, "only %zu of %zu results were kept", kept, total);

    // What a later regression finds isn't known to one before it, even if it was there already.
    std::vector<Input> lines;
    for (const char* s : {"b = 2k", "[1, 2, 3] ~ [2, 4, 6]k"}) lines.emplace_back().text = s;
    check(lines, Graph::Plane, "a regression");
    lines.insert(lines.begin(), Input{"[1, 2, 3] ~ [2, 4, 6]j + b"});
    check(lines, Graph::Plane, "a regression before it");
    lines.insert(lines.begin(), Input{"b + 1"});
    check(lines, Graph::Plane, "something that needs it");
    CHECK(near(analyzer.analyze(lines)[0].value, 2), "b + 1 is %g", analyzer.analyze(lines)[0].value);
}

// Parts of a curve that were there already must not make a difference.
static void testCurveParts() {
    const Geometry away = plot(*one("polygon((50,50),(60,50),(55,60))").curve, View{0, 0, 0.01, 0.01, 1000, 800});
    CHECK(away.triangles.empty() && away.segments.empty(), "a polygon out of view");

    CurveParts parts;
    std::size_t most = 0;
    for (const Graph& g : kGraphs) {
        if (g.ranges.empty()) continue;
        for (const double phase : {0.1, 0.25, 0.5, 0.55, 2., 3.5, 4., 4.6}) {
            for (const Analysis& a : analyzed(g, movedInputs(g, phase))) {
                if (!a.curve || (a.curve->parametric.empty() && a.curve->space.curves.empty())) continue;
                const View v = g.mode == Graph::Space ? SpaceView{}.view : View{0.3, 0.2, 0.01, 0.01, 1200, 800};
                for (const double detail : {0.25, 1.}) {
                    const Geometry known = plot(*a.curve, v, detail, &parts), all = plot(*a.curve, v, detail);
                    CHECK(sameBits(known, all) && known.mesh.lines.size() == all.mesh.lines.size() &&
                              std::equal(all.mesh.lines.begin(), all.mesh.lines.end(), known.mesh.lines.begin(),
                                         [](const auto& p, const auto& q) { return !std::memcmp(&p, &q, sizeof p); }),
                          "%s: a curve differs if parts of it were known", g.name);
                    CHECK(!known.segments.empty() || !known.mesh.lines.empty(), "%s: an empty curve", g.name);
                }
                most = std::max(most, parts.bytes());
            }
        }
    }
    CHECK(most > 100000 && most <= std::size_t(16) << 20, "%zu bytes of curves", most);
    parts.clear();
    CHECK(parts.bytes() == 0, "parts are still there");
    // What's tiny on the screen has just as few segments, but still goes all the way around.
    for (const double radius : {0.02, 0.2, 2.0}) {
        const Geometry g = plot(*one("(" + formatNumber(radius) + "cos(t)," + formatNumber(radius) + "sin(t))").curve, View{0, 0, 0.01, 0.01, 1000, 800});
        double turned = 0;
        for (const Segment& s : g.segments) turned += std::atan2(s.ax * s.by - s.ay * s.bx, s.ax * s.bx + s.ay * s.by);
        CHECK(near(turned, 1) || std::fabs(turned - 1) < 1e-3, "%g radians of a circle with radius %g", turned, radius);
        CHECK(double(g.segments.size()) < 900 * radius + 30, "%zu segments for a circle with radius %g", g.segments.size(), radius);
    }
    // Ranges far away, very short ones, and ends that are a jump or undefined
    for (const auto& [text, from, to, x, y] : {std::tuple("(t-10^7,1)", "10^7", "10^7+2", 2., 1.), std::tuple("(cos(t),sin(t))", "0", "10^-6", std::cos(1e-6), std::sin(1e-6)),
                                               std::tuple("(floor(t),t)", "-1.5", "2", 2., 2.), std::tuple("(t,sqrt(1-t^2))", "-1", "1", 1., 0.),
                                               std::tuple("(t^2,t)", "-1.7", "-0.3", 0.09, -0.3)}) {
        std::vector<Input> in(1);
        in[0].text = text, in[0].bounds[0] = from, in[0].bounds[1] = to;
        const Analysis a = analyze(in)[0];
        const Geometry g = plot(*a.curve, View{0, 0, 0.01, 0.01, 1000, 800});
        CHECK(!g.segments.empty() && std::fabs(g.worldX(g.segments.back().bx) - x) < 1e-3 && std::fabs(g.worldY(g.segments.back().by) - y) < 1e-3,
              "%s doesn't end at (%g, %g)", text, x, y);
    }
}

// Shortcuts for plots must not change them.
static void testRanges() {
    unsigned seed = 7;
    auto random = [&] { return double((seed = seed * 1664525 + 1013904223) >> 8) / (1 << 24); };
    std::size_t known = 0, exact = 0;
    for (const char* s : {"x+y", "x-y", "x y", "x x", "x/y", "x^2+y^2", "x^y", "x^20", "min(x,y)", "max(x,y)", "-x", "abs(x)",
                          "sign(x)", "floor(x y)", "ceil(x)", "round(x)", "sqrt(x)", "cbrt(x+y)", "e^x", "2^x", "ln(x)",
                          "log(x)", "sin(x)", "cos(x y)", "tan(x)", "asin(x)", "acos(x)", "atan(x)", "sinh(x)", "cosh(x)",
                          "tanh(x)", "asinh(x)", "acosh(x)", "atanh(x)", "erf(x)", "x^(1/3)", "x^(2/3)", "x^(-1/3)",
                          "x^(-2/3)", "x^(-5)", "{x<y: x^2, y<=1: y, x=2: 1, 3}", "{x>0: sin(x)}", "sin(x)cos(y)-x/y",
                          "sqrt((x-1)^2+(y-2)^2)-3", "ln(x^2+y^2)-x y/9", "sum_{n=1}^{5} sin(n x)/n", "mod(x,2)", "distance((x,y),(1,2))",
                          "sin(1e7 x)", "1/x+1/x^2", "e^(e^x)"}) {
        const Analysis a = one(std::string("0=") + s + "+0y");
        const Program* p = programOf(a);
        CHECK(p, "%s: %s", s, a.error.c_str());
        if (!p) continue;
        for (int i = 0; i < 400; ++i) {
            const double size = std::pow(10, 3 * random() - 2.5);
            Range x, y, result;
            x.low = 12 * random() - 6, y.low = 12 * random() - 6;
            x.high = x.low + size * random(), y.high = y.low + size * random();
            rangesOf(*p, &x, &y, &result, 1);
            if (std::isnan(result.low)) continue;
            ++known;
            double least = INFINITY, most = -INFINITY;
            bool inside = true;
            for (int k = 0; k < 40; ++k) {
                // The corners as well
                const double u = k < 4 ? k % 2 : random(), v = k < 4 ? k / 2 : random();
                // Rounding can lead slightly past the end.
                const double value = (*p)(std::min(x.low + u * (x.high - x.low), x.high),
                                          std::min(y.low + v * (y.high - y.low), y.high));
                inside &= value >= result.low && value <= result.high;
                least = std::min(least, value), most = std::max(most, value);
            }
            CHECK(inside, "%s has values from %.17g to %.17g for x from %.17g to %.17g and y from %.17g to %.17g, outside of %.17g to %.17g",
                  s, least, most, x.low, x.high, y.low, y.high, result.low, result.high);
            exact += result.high - result.low < 2 * (most - least) + 1e-9;
        }
    }
    CHECK(known > 10000 && exact > known / 2, "ranges for %zu, and useful ones for %zu", known, exact);

    auto rangeOf = [](const char* s, Range x, Range y) {
        const Analysis a = one(s);
        Range r;
        rangesOf(*programOf(a), &x, &y, &r, 1);
        return r;
    };
    CHECK((rangeOf("0=x^2+y", {-1, 2}, {3, 4}) == Range{-8, -3}) && (rangeOf("x^2+y=0", {-1, 2}, {3, 4}) == Range{3, 8}),
          "the range of a parabola");
    CHECK(std::isnan(rangeOf("1/x+y=0", {-1, 2}, {3, 4}).low) && std::isnan(rangeOf("sqrt(x)+y=0", {-1, 2}, {3, 4}).low),
          "ranges with undefined values in them");

    std::vector<std::shared_ptr<const Curve>> curves;
    for (const Graph& g : kGraphs)
        if (g.mode != Graph::Space)
            for (const Analysis& a : analyzed(g, movedInputs(g, 2.1)))
                if (a.curve) curves.push_back(a.curve);
    for (const char* s : {"x^2+y^2=25", "sin(x y)>0.2", "tan(x y)=1", "floor(x)+floor(y)=2", "1/(x y)<1", "x^y=y^x", "x>2",
                          "round(x)=y", "sqrt(x)+sqrt(y)=2", "1<x^2+y^2<=9{x>0}", "{x<y: x^2, y<3: y, 2}<x y", "mod(x,2)<y"})
        curves.push_back(one(s).curve);
    std::size_t lines = 0;
    for (const View& v : {View{0, 0, 0.02, 0.02, 900, 600}, View{3.3, -1.2, 0.0007, 0.0007, 700, 500},
                          View{0.5, 0.7, 0.004, 0.005, 700, 500, true, true}}) {
        for (const auto& curve : curves) {
            Curve plain = *curve;
            for (Program& p : plain.regions) p.hasRange = false;
            for (Boundary& b : plain.boundaries) b.function.hasRange = false;
            for (Parametric& p : plain.parametric) p.straight = false;
            const Geometry g = plot(*curve, v), expected = plot(plain, v);
            if (curve->parametric.empty()) {
                CHECK(sameBits(g, expected), "a plot differs if parts of it are skipped");
                continue;
            }
            CHECK(g.ends.size() == expected.ends.size(), "lines are missing");
            for (std::size_t i = 0, a = 0, b = 0; i < g.ends.size(); a = g.ends[i], b = expected.ends[i], ++i) {
                if (!curve->parametric[i].straight) continue;
                CHECK((a == g.ends[i]) == (b == expected.ends[i]), "a straight line is missing");
                if (a == g.ends[i] || b == expected.ends[i]) continue;
                ++lines;
                const Segment &from = g.segments[a], &to = g.segments[g.ends[i] - 1];
                const Segment &from2 = expected.segments[b], &to2 = expected.segments[expected.ends[i] - 1];
                CHECK(std::hypot(from.ax - from2.ax, from.ay - from2.ay) < 0.01 &&
                          std::hypot(to.bx - to2.bx, to.by - to2.by) < 0.01 &&
                          near(g.parameters[a].first, expected.parameters[b].first) &&
                          near(g.parameters[g.ends[i] - 1].second, expected.parameters[expected.ends[i] - 1].second),
                      "a straight line has other ends");
            }
        }
    }
    CHECK(lines > 300, "only %zu straight lines", lines);
    auto isStraight = [](const char* s) { return one(s).curve->parametric[0].straight; };
    CHECK(isStraight("(1-t)(1,2)+t(3,5)") && isStraight("(t/2,3-t)") && !isStraight("(t^2,t)") &&
              !isStraight("(t,1/t)") && !isStraight("(t,2t){t>0.5}") && !isStraight("(cos(t),0)"),
          "which curves are straight");
    CHECK(!unsimplified("(t,2t)").curve->parametric[0].straight && !unsimplified("x^2=y^2").curve->boundaries[0].function.hasRange,
          "shortcuts without simplification");
}

static void benchmark() {
    const View v{0, 0, 0.01, 0.01, 2560, 1440};
    std::puts("Plot times at 2560x1440:");
    for (const char* s : {"x^2", "sin(x)", "tan(x)", "sin(1/x)", "sin(1000x)", "x^2+y^2=25",
                          "sin(x)+cos(y)=0.5", "sin(x y)=cos(x)+y/3",
                          "y<sin(x)", "x^2+y^2<25", "sin(x y)>0.2", "(cos(20t),sin(31t))", "r=5sin(7theta/3)",
                          "r=theta", "y=[1...20]sin(x)", "int_0^x sin(t^2) dt", "sum_{n=1}^{200} sin(n x)/n", "d/dx (x^3 sin(x)/(1+x^2))",
                          "int_0^1 e^(-t x y) dt=0.5", "int_x^y sin(t^2) dt=0.3", "int_1^x 1/t dt", "x^(-2)+y^(-2)=1",
                          "e^(-x^2)+e^(-y^2)=0.5", "e^(sin(9x))", "ln(x^2+y^2)=x y/9", "ln(sin(9x))", "polygon([(9cos(900n),5sin(900n)) for n=[1...1000]])",
                          "int_x^y e^(-t^4) dt=0.3", "int_x^y ln(1+t^4) dt=0.3"}) {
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
    std::puts("The same in 3D, and what the mouse is on:");
    for (const char* s : {"z=sin(x)cos(y)", "z=1/x", "z=sin(9x)sin(9y)", "x^2+y^2+z^2=9", "sin(x)+sin(y)+sin(z)=0",
                          "x^2+y^2<z", "r=2+sin(3z)", "rho=2+cos(3theta)sin(phi)", "(cos(u),sin(u),v)", "(cos(9t),sin(9t),t)",
                          "z=[1...5]", "z=int_0^x sin(t y) dt"}) {
        std::vector<Input> in(1);
        in[0].text = s;
        const Analysis a = analyze(in, false, true, 0, false, true)[0];
        double best = 1e9, hover = 1e9;
        Geometry g;
        for (int i = 0; i < 10; ++i) {
            const auto t = std::chrono::steady_clock::now();
            g = plot(*a.curve, SpaceView{}.view);
            const auto middle = std::chrono::steady_clock::now();
            trace(g.mesh, Projection(SpaceView{}, true, 0, 0, 800, 800), 400, 380, 8);
            best = std::min(best, std::chrono::duration<double, std::milli>(middle - t).count());
            hover = std::min(hover, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - middle).count());
        }
        std::printf("  %-26s %7.2f ms  %zu triangles and lines, %.3f ms\n", s, best,
                    g.mesh.triangles.size() / 3 + g.mesh.lines.size(), hover);
    }
    std::puts("Whole graphs, median and most. First while the first line changes, then for each character of a new line:");
    for (const Graph& graph : kGraphs) {
        using Clock = std::chrono::steady_clock;
        const View view = graph.mode == Graph::Space ? SpaceView{}.view : v;
        Analyzer analyzer;
        CurveParts parts;
        std::vector<std::shared_ptr<const Curve>> shown;
        std::vector<double> understanding, plotting;
        std::size_t curves = 0;
        // As in the app, which only plots curves that are different now.
        auto measure = [&](const std::vector<Input>& lines, bool counts) {
            const auto start = Clock::now();
            const auto& analyses = analyzer.analyze(lines, false, true, 0, graph.mode == Graph::Complex, graph.mode == Graph::Space);
            const auto middle = Clock::now();
            shown.resize(lines.size());
            std::size_t changed = 0;
            for (std::size_t i = 0; i < lines.size(); ++i) {
                const auto& curve = analyses[i].curve;
                if (curve && curve != shown[i] && !(shown[i] && *curve == *shown[i])) plot(*curve, view, 1, &parts), ++changed;
                shown[i] = curve;
            }
            const auto end = Clock::now();
            if (!counts) return;
            curves = std::max(curves, changed);
            understanding.push_back(std::chrono::duration<double, std::milli>(middle - start).count());
            plotting.push_back(std::chrono::duration<double, std::milli>(end - middle).count());
        };
        auto show = [&] {
            for (auto* times : {&understanding, &plotting}) std::sort(times->begin(), times->end());
            std::printf(" list %5.2f %5.2f ms, %2zu curves %6.2f %6.2f ms", understanding[understanding.size() / 2],
                        understanding.back(), curves, plotting[plotting.size() / 2], plotting.back());
            understanding.clear(), plotting.clear(), curves = 0;
        };
        std::printf("  %-50s", graph.name);
        for (int i = -1; i < 60; ++i) measure(movedInputs(graph, i / 9.), i >= 0);
        show();
        auto lines = movedInputs(graph, 59 / 9.);
        lines.emplace_back();
        for (const char c : std::string(graph.typed)) lines.back().text += c, measure(lines, true);
        if (!understanding.empty()) std::printf("  |"), show();
        std::puts("");
    }
    std::puts("Going back to a plot:");
    for (const char* s : {"x^2", "sin(1000x)", "sin(x y)=cos(x)+y/3", "sin(x y)>0.2",
                          "y=[1...20]sin(x)", "sum_{n=1}^{200} sin(n x)/n", "int_x^y sin(t^2) dt=0.3"}) {
        const Geometry g = plot(*one(s).curve, v);
        double pack = 1e9, unpack = 1e9;
        std::size_t bytes = 0;
        for (int i = 0; i < 10; ++i) {
            using Clock = std::chrono::steady_clock;
            const auto start = Clock::now();
            const PackedGeometry packed(g);
            const auto middle = Clock::now();
            { const Geometry back = packed.unpack(); }
            unpack = std::min(unpack, std::chrono::duration<double, std::milli>(Clock::now() - middle).count());
            pack = std::min(pack, std::chrono::duration<double, std::milli>(middle - start).count());
            bytes = packed.bytes();
        }
        const std::size_t raw = g.segments.size() * sizeof(Segment) + g.triangles.size() * sizeof(Vertex);
        std::printf("  %-28s %6.2f ms, remembering %5.2f ms  %5zu KB instead of %5zu\n", s, unpack, pack,
                    bytes / 1024, raw / 1024);
    }
    std::puts("Finding intersections:");
    for (const auto& [s, t] : {std::pair("x^2", "x+1"), std::pair("sin(20x)", "cos(x)"),
                               std::pair("x^2+y^2=25", "y=x"), std::pair("sin(x)+cos(y)=0.5", "sin(x y)=cos(x)+y/3"),
                               std::pair("(cos(20t),sin(31t))", "y=x/2"), std::pair("y=[1...20]sin(x)", "y=[1...20]cos(x)"),
                               std::pair("sin(x)", "1-cos(x)^2-sin(x)^2+sin(x)"), std::pair("sin(1000x)", "x"),
                               std::pair("int_0^x sin(t^2) dt", "x/9")}) {
        std::vector<PlottedCurve> curves;
        for (const char* text : {s, t}) {
            const auto curve = one(text).curve;
            curves.push_back({curve, std::make_shared<Geometry>(plot(*curve, v))});
        }
        double best = 1e9;
        std::size_t n = 0;
        for (int i = 0; i < 5; ++i) {
            const auto start = std::chrono::steady_clock::now();
            n = intersections(curves[0], std::span(curves).subspan(1)).size();
            best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        }
        std::printf("  %-22s %-26s %7.2f ms  %zu\n", s, t, best, n);
    }
}

static Written writtenOut(const std::vector<std::string>& lines, std::size_t index, bool degrees = false) {
    std::vector<Input> inputs;
    for (const std::string& line : lines) inputs.emplace_back().text = line;
    return writeDerivatives(inputs, index, degrees);
}

static void testWrittenDerivatives() {
    // The last line of each, with its derivatives written out
    const std::pair<std::vector<std::string>, const char*> formulas[] = {
        {{"f(x)=x^2+sin(x)", "f'(x)"}, "2x+cos(x)"},
        {{"a=2", "b=3", "f(x)=a sin(b x)", "y=f''(x)"}, "y=-a b^2 sin(b x)"},
        {{"a=1", "b=2", "c=3", "f(x)=a x^3+b x^2+c x+1", "f'(x)"}, "3a x^2+2b x+c"},
        {{"d^2/dx^2 sqrt(1+x^2)"}, "1/(x^2+1)^{3/2}"},
        {{"d/dx (x^2-1)/(x^2+1)"}, "4x/(x^2+1)^2"},
        {{"d/dx x ln(x)"}, "ln(x)+1"},
        {{"d/dx e^(-x^2/2)/sqrt(2pi)"}, "-x e^{-x^2/2}/sqrt(2pi)"},
        {{"d/dx 1/sqrt(x)"}, "-1/(2x^{3/2})"},
        {{"d/dx cbrt(x)"}, "1/(3x^{2/3})"},
        {{"n=3", "d/dx x^n"}, "n x^{n-1}"},
        {{"d/dx 3*2^x"}, "3*2^x ln(2)"},
        {{"d/dx 0.3x^2+x/3"}, "0.6x+x/3"},
        {{"d/dx |x|"}, "sign(x)"},
        {{"v_max=2", "d/dx v_max x"}, "v_{max}"},
        // Restrictions and branches
        {{"f(x)=x^2 {x>0}", "f'(x)"}, "2x{x>0}"},
        {{"f(x)={x<0: -x, x<2: x^2, 4}", "f'(x)"}, "{x<0: -1, x<2: 2x, 0}"},
        {{"f(x)={0<x<=1: x^2}", "f'(x)"}, "{0<x<=1: 2x}"},
        // Sums and integrals, whose variables may need another name
        {{"f(x)=sum_{n=1}^{5} x^n/n!", "f'(x)"}, "sum_{n=1}^{5}n x^{n-1}/n!"},
        {{"f(x)=sum_{n=1}^{3} x^n", "sum_{n=1}^{5} f'(n)"}, "sum_{n=1}^{5} (sum_{n_1=1}^{3}n_1 n^{n_1-1})"},
        {{"f(x)=int_0^x sin(t^2) dt", "f'(x)"}, "sin(x^2)"},
        {{"f(x)=int_0^1 sin(x t) dt", "f'(x)"}, "int_{0}^{1}t cos(t x) dt"},
        // Points and lists
        {{"P=(1,2)", "Q=(3,4)", "f(t)=(1-t)P+t Q", "f'(t)"}, "(Q.x-P.x, Q.y-P.y)"},
        {{"L=[1,2,3]", "f(x)=L x^2", "f'(x)"}, "2L x"},
        {{"L=[1,2,3]", "f(x)=total(L) x^2", "f'(x)"}, "12x"},
        {{"f(x)=x^2", "f'([1,2])"}, "[2, 4]"},
        // The rest of the line stays the way it is.
        {{"f(x)=x^2+x", "2 f'(x)  - f(x)"}, "2 (2x+1)  - f(x)"},
        {{"f(x)=x^2+x", "1-f'(x)"}, "1-(2x+1)"},
        {{"f(x)=x^2", "1-f'(x)"}, "1-2x"},
        {{"f(x)=3x", "2f'(x)"}, "2(3)"},
        {{"f(x)=x^2+x", "sin f'(x)^2"}, "sin 1(2x+1)^2"},
        {{"f(x)=x^2", "y<f'(x) {f'(x)<1}"}, "y<2x {2x<1}"},
        {{"f(t)=(t^2,t)", "f'(3).x"}, "(6, 1).x"},
        // New names
        {{"f(x)=x^3", "g_1=2", "g(x)=f'(x)"}, "g_2(x)=3x^2"},
        {{"f(x)=x^3", "a=2", "m=f'(a)"}, "m_1=3a^2"},
        // Where a formula with the same names would mean something else
        {{"a=2", "f(x)=a x^2", "[f'(x) for a=[1,3]]"}, "[4x for a=[1,3]]"},
        // Still polar
        {{"f(x)=2x", "r=f'(theta)"}, "r=2+0theta"},
    };
    for (const auto& [lines, expected] : formulas) {
        const Written w = writtenOut(lines, lines.size() - 1);
        CHECK(w.text == expected, "%s is written as %s, expected %s %s", lines.back().c_str(), w.text.c_str(), expected, w.error.c_str());
        const auto analyses = analyze(lines);
        CHECK(analyses.back().hasDerivative, "%s has a derivative %s", lines.back().c_str(), analyses.back().error.c_str());
        auto with = lines;
        with.push_back(w.text);
        const Analysis copy = analyze(with).back();
        CHECK(copy.kind == analyses.back().kind, "%s is a different kind of line: %s", w.text.c_str(), copy.error.c_str());
    }
    CHECK(writtenOut({"d/dx sin(2x+1)"}, 0, true).text == "pi cos(2x+1)/90", "in degrees");
    CHECK(writtenOut({"d/dx arcsin(x)"}, 0, true).text == "180/(pi sqrt(1-x^2))", "an angle in degrees");
    CHECK(!writtenOut({"d/dx x!"}, 0).error.empty(), "a factorial's derivative has no formula");
    for (const char* s : {"x^2", "\"f'(x)", "f'(x)", "d^2/dx", "a=1"})
        CHECK(!one(s).hasDerivative, "%s has no derivative", s);
    CHECK(!analyze(std::vector<std::string>{"f(x)=x^2", "x_1=[1,2]", "y_1=[2,4]", "y_1~m f'(x_1)"})[3].hasDerivative, "a regression");
    // It's no number that dragging the point could change.
    const auto point = analyze(std::vector<std::string>{"f(x)=x^2", "(1, f'(2))"})[1].points;
    CHECK(point.size() == 1 && point[0].x.isLiteral() && !point[0].y.isLiteral(), "a derivative as a coordinate");

    // The copy goes along with sliders that are moved later.
    auto same = [](std::vector<std::string> lines, const std::vector<std::string>& later, bool degrees) {
        const std::size_t line = lines.size() - 1;
        const Written w = writtenOut(lines, line, degrees);
        lines.push_back(w.text);
        std::copy(later.begin(), later.end(), lines.begin());
        std::vector<Input> inputs;
        for (const std::string& l : lines) inputs.emplace_back().text = l;
        const auto now = analyze(inputs, degrees);
        const Program *p = programOf(now[line]), *q = programOf(now[line + 1]);
        CHECK(p && q, "%s and %s: %s", lines[line].c_str(), w.text.c_str(), w.error.c_str());
        if (!p || !q) return;
        for (double x : {-1.7, -0.6, 0.35, 0.8, 1.9, 3.2}) {
            const double a = (*p)(x, 0), b = (*q)(x, 0);
            CHECK(std::isfinite(a) ? std::fabs(a - b) <= 1e-8 * std::max(1.0, std::fabs(a)) : !std::isfinite(b),
                  "%s at %g is %.12g, but %s is %.12g", lines[line].c_str(), x, a, w.text.c_str(), b);
        }
    };
    for (const bool degrees : {false, true})
        for (const char* f : {"a sin(b x)/(1+x^2)", "e^(-a x)cos(b x+1)", "x^a b^x", "ln(a+x^2)^b", "sqrt(x+a)^2 b", "arctan(x,a)+arcsin(x/9)",
                              "sinh(a x)tanh(b x)", "arccos(x/4)-arccosh(a+x^2+1)", "erf(a x)/arctan(x+5)", "(x^a+1)^(1/3)", "sqrt(1+sqrt(b+x^2))",
                              "{x<a: b x^2, x<b: sin(x), a x}", "max(a x,x^2)min(x,b)", "mod(x,a)|x-1|", "sum_{n=1}^{4} sin(n a x)/n",
                              "prod_{n=1}^{3} (x+n a)", "int_0^x t^a dt+b", "int_x^{a x} cos(t) dt", "log(a+b+x)log_2(x+7)", "tan(x/a)^2"})
            for (const char* line : {"y=f'(x)", "f''(x)", "3-f'(2x)^2"})
                same({"a=2", "b=3", std::string("f(x)=") + f, line}, {"a=1.5", "b=2.5"}, degrees);
    // In whole graphs too
    for (const Graph& graph : kGraphs) {
        if (graph.mode != Graph::Plane) continue;
        const auto before = moved(graph, 0.2), after = moved(graph, 0.7);
        const auto analyses = analyze(before);
        for (std::size_t i = 0; i < before.size(); ++i) {
            if (!analyses[i].hasDerivative) continue;
            const Written w = writtenOut(before, i);
            CHECK(!w.text.empty(), "%s: %s", before[i].c_str(), w.error.c_str());
            auto lines = after;
            lines.push_back(w.text);
            const auto now = analyze(lines);
            const Analysis &a = now[i], &b = now.back();
            CHECK(a.kind == b.kind && b.error.empty(), "%s: %s", w.text.c_str(), b.error.c_str());
            CHECK(near(b.value, a.value) && a.points.size() == b.points.size(), "%s isn't %s", w.text.c_str(), before[i].c_str());
            for (std::size_t k = 0; k < std::min(a.points.size(), b.points.size()); ++k)
                CHECK(near(a.points[k].x.value, b.points[k].x.value) && near(a.points[k].y.value, b.points[k].y.value), "points of %s", w.text.c_str());
            const Program *p = programOf(a), *q = programOf(b);
            if (p && q)
                for (double x : {-2.0, 0.4, 3.0}) {
                    const double u = (*p)(x, 1), v = (*q)(x, 1);
                    CHECK(std::isnan(u) ? std::isnan(v) : std::fabs(u - v) < 1e-8 * (1 + std::fabs(u)), "%s isn't %s at %g", w.text.c_str(), before[i].c_str(), x);
                }
        }
    }
    // Long ones don't take forever.
    std::vector<std::string> chain{"f_0(x)=sin(x)"};
    for (int i = 1; i < 40; ++i) {
        const std::string last = "f_" + std::to_string(i - 1) + "(x)";
        chain.push_back("f_" + std::to_string(i) + "(x)=" + last + "cos(" + last + ")");
    }
    chain.push_back("y=f_39'(x)");
    CHECK(!writtenOut(chain, 40).error.empty(), "2^40 terms are too long to write out");
}

// ---------------------------------------------------------------- 3D

static Analysis spaceOne(const std::vector<std::string>& lines, bool degrees = false) {
    return analyze(inputsOf(lines), degrees, true, 0, false, true).back();
}

// In units of the default view, from -5 to 5
struct Measured {
    double area = 0, length = 0, farthest = 0;
    std::array<double, 3> low{99, 99, 99}, high{-99, -99, -99};
};
static Measured measured(const Geometry& g) {
    Measured m;
    const double units = g.unitsX;
    auto at = [&](std::uint32_t i) {
        const Mesh::Vertex& v = g.mesh.vertices[i];
        return std::array{v.x * units, v.y * units, v.z * units};
    };
    for (std::size_t t = 0; t < g.mesh.triangles.size(); t += 3) {
        const auto a = at(g.mesh.triangles[t]), b = at(g.mesh.triangles[t + 1]), c = at(g.mesh.triangles[t + 2]);
        double square = 0;
        for (std::size_t i = 0; i < 3; ++i) {
            const std::size_t j = (i + 1) % 3, k = (i + 2) % 3;
            const double n = (b[j] - a[j]) * (c[k] - a[k]) - (b[k] - a[k]) * (c[j] - a[j]);
            square += n * n;
            for (const auto& p : {a, b, c}) m.low[i] = std::min(m.low[i], p[i]), m.high[i] = std::max(m.high[i], p[i]);
        }
        m.area += std::sqrt(square) / 2;
    }
    for (const Mesh::Line& l : g.mesh.lines) m.length += units * std::hypot(l.ax - l.bx, l.ay - l.by, l.az - l.bz);
    return m;
}
static Geometry spacePlot(const std::vector<std::string>& lines, double detail = 1) {
    const Analysis a = spaceOne(lines);
    CHECK(a.curve != nullptr, "%s: %s", lines.back().c_str(), a.error.c_str());
    return a.curve ? plot(*a.curve, SpaceView{}.view, detail) : Geometry{};
}

static void testSpace() {
    constexpr double pi = std::numbers::pi;
    auto area = [](const char* s, double expected, double tolerance = 2e-3) {
        const double found = measured(spacePlot({s})).area;
        CHECK(std::fabs(found - expected) <= tolerance * expected, "%s has an area of %g, not %g", s, found, expected);
    };
    // Surfaces, cut exactly where they end
    area("z=3", 100);
    area("z=x+y", 75 * std::sqrt(3));
    area("x=1+0z", 100);
    area("z=x{0<x<1}", 10 * std::sqrt(2));
    area("z=sqrt(9-x^2-y^2)", 18 * pi, 5e-3);
    area("z=floor(x)", 100);
    area("x^2+y^2=4+0z", 40 * pi);
    area("x^2+y^2+z^2=9", 36 * pi);
    area("x^2+y^2+z^2=9{z>0}", 18 * pi);
    area("|x|+|y|+|z|=3", 36 * std::sqrt(3));
    area("z^2=x^2+y^2", 50 * pi * std::sqrt(2));
    area("tan(z)=0", 300); // but nothing at the poles
    area("sphere((1,2,0),2)", 16 * pi, 4e-3);
    area("sphere((0,0,5),2)", 8 * pi, 5e-3);
    area("triangle((0,0,0),(3,0,0),(0,4,0))", 6);
    area("polygon((0,0,1),(2,0,1),(2,2,1),(1,1,1),(0,2,1))", 3);
    // Solids, with lids where they're cut off
    area("0<z<1", 240);
    area("x^2+y^2+z^2<9", 36 * pi);
    area("x^2+y^2+z^2<9{z<0}", 27 * pi);
    // With parameters, and other coordinates
    area("(2cos(2pi u),2sin(2pi u),3v)", 12 * pi);
    area("rho=2", 16 * pi);
    area("r=2+0z", 40 * pi);
    area("r=z", 50 * pi * std::sqrt(2));
    area("z=r{r<2}", 4 * pi * std::sqrt(2));
    area("z=0theta+1{0<theta<pi/2}", 25);
    area("f(x,y)=x+y", 75 * std::sqrt(3));

    // Planes are single polygons, and in the same place as if they weren't known to be planes.
    area("x+y+z=0", 75 * std::sqrt(3)); // a hexagon with sides of 5 sqrt(2)
    area("x+y+z=10", 12.5 * std::sqrt(3)); // a triangle in a corner
    area("z=5", 100), area("x=-5+0z", 100);
    area("(1,2,2)*((x,y,z)-(0,0,1))=0", 1.5 * (100 - 2.25 - 12.25)); // without two of the corners
    area("x+y+z<0", 300 + 75 * std::sqrt(3));
    for (const char* s : {"z=2", "z=5", "z=5.1", "z=x/3+1", "y=2z-7", "x+2y+3z=4", "x-y=0z", "x+y+z=20", "100x+z=0.3y", "2x+3y=1+0z", "0z=1"}) {
        const Analysis a = spaceOne({s});
        if (!a.curve) continue;
        CHECK(a.curve->space.surfaces[0].flat, "%s isn't known to be a plane", s);
        Curve general = *a.curve;
        general.space.surfaces[0].flat = false;
        for (const View& v : {SpaceView{}.view, View{0.7, 0.3, 0.01, 0.02, 1, 1, false, false, true, 1.1, 0.003}}) {
            const Geometry plane = plot(*a.curve, v), same = plot(general, v);
            const Measured m = measured(plane), n = measured(same);
            CHECK(plane.mesh.triangles.size() <= 12 && std::fabs(m.area - n.area) <= 2e-3 * n.area + 1e-6, "%s has an area of %g, not %g", s, m.area, n.area);
            for (std::size_t i = 0; i < 3 && n.area > 0; ++i)
                CHECK(std::fabs(m.low[i] - n.low[i]) < 0.02 && std::fabs(m.high[i] - n.high[i]) < 0.02, "%s goes from %g to %g, not %g to %g", s,
                      m.low[i], m.high[i], n.low[i], n.high[i]);
        }
    }
    for (const char* s : {"z=x^2", "x y=z", "|x|+y+z=1", "x+y+z=1{x>0}", "z=x{x>0}"})
        CHECK(!spaceOne({s}).curve->space.surfaces[0].flat, "%s isn't a plane", s);
    CHECK(!spaceOne({"x+y+z=1{1>2}"}).curve || spacePlot({"x+y+z=1{1>2}"}).mesh.triangles.empty(), "a condition that never holds");

    auto length = [](const char* s, double expected) {
        const double found = measured(spacePlot({s})).length;
        CHECK(std::fabs(found - expected) <= 1e-3 * expected, "%s has a length of %g, not %g", s, found, expected);
    };
    length("(cos(2pi t),sin(2pi t),t)", std::sqrt(4 * pi * pi + 1));
    length("(10t,0,0)", 5);
    length("(t,floor(2t),1)", 1);
    length("segment((0,0,0),(1,2,2))", 3);
    length("x^2+y^2=4", 4 * pi);

    // Everything is in the cube, and the same in each detail.
    for (const char* s : {"z=x^2+y^2", "z=1/x", "xyz=1", "z<x^2", "(9u-5,9v-5,u^2-20v)"}) {
        const Measured m = measured(spacePlot({s})), draft = measured(spacePlot({s}, 0.5));
        for (std::size_t i = 0; i < 3; ++i)
            CHECK(m.low[i] >= -5.0001 && m.high[i] <= 5.0001, "%s goes from %g to %g", s, m.low[i], m.high[i]);
        CHECK(std::fabs(m.area - draft.area) < 0.03 * m.area, "%s: a draft has an area of %g, not %g", s, draft.area, m.area);
    }

    CHECK(spacePlot({"1/(z-1)=0"}).mesh.triangles.empty(), "a pole isn't a solution");

    // Normals point away from a sphere's center, or toward it.
    for (const char* s : {"x^2+y^2+z^2=9", "sphere((0,0,0),3)", "rho=3"}) {
        double worst = 1;
        for (const Mesh::Vertex& v : spacePlot({s}).mesh.vertices)
            worst = std::min(worst, std::fabs(double(v.x) * v.nx + double(v.y) * v.ny + double(v.z) * v.nz) /
                                        (32767 * std::hypot(v.x, v.y, v.z)));
        CHECK(worst > 0.995, "%s: a normal is off by %g", s, worst);
    }

    // Points
    const std::vector<std::string> defined{"A=(1,2,3)", "B=(3,-2,1)", "k=2"};
    auto with = [&](const char* s) {
        auto lines = defined;
        lines.push_back(s);
        return spaceOne(lines);
    };
    auto point = [&](const char* s, double x, double y, double z) {
        const Analysis a = with(s);
        const bool one = a.kind == Kind::Points && a.points.size() == 1 && a.points[0].isSpatial;
        CHECK(one && near(a.points[0].x.value, x) && near(a.points[0].y.value, y) && near(a.points[0].z.value, z),
              "%s isn't (%g, %g, %g) %s", s, x, y, z, a.error.c_str());
    };
    point("A+B", 4, 0, 4);
    point("-k A/2", -1, -2, -3);
    point("A cross B", 8, 8, -8);
    point("(1,0,0)×(0,1,0)", 0, 0, 1);
    point("midpoint(A,B)", 2, 0, 2);
    point("{k>1:A,B}", 1, 2, 3);
    point("total([A,B])", 4, 0, 4);
    auto number = [&](const char* s, double expected) {
        const Analysis a = with(s);
        CHECK(a.kind == Kind::Value && near(a.value, expected), "%s = %g, not %g %s", s, a.value, expected, a.error.c_str());
    };
    number("A*B", 2);
    number("|(2,3,6)|", 7);
    number("distance(A,B)", std::sqrt(24.0));
    number("A.z+B.z", 4);
    number("(1,2)*(3,4)", 11);
    for (const char* s : {"A+(1,2)", "(1,2)cross(3,4)", "z", "2z", "x+z", "(1,2,3,4)", "(1,2).z", "[A,(1,2)]", "z=A",
                          "(x,1,2)", "z->1", "sphere(1,2)", "vector((0,0),(1,1,1))", "sphere((0,0,0))", "z=u"})
        CHECK(with(s).kind == Kind::Error && !with(s).error.empty(), "%s should be an error", s);

    // In 2D, these say what would help.
    for (const char* s : {"z=x^2", "x^2+y^2+z^2=9", "(1,2,3)", "sphere((0,0),1)", "area(sphere((0,0),1))"}) {
        const Analysis a = analyze(std::vector<std::string>{s})[0];
        CHECK(a.kind == Kind::Error && a.needsSpace, "%s doesn't mention 3D mode", s);
    }
    CHECK(analyze(std::vector<std::string>{"z=3"})[0].slider && spaceOne({"z=3"}).kind == Kind::Curve, "z is only a variable in 2D");

    // Parameters
    const Analysis both = spaceOne({"(u,v,uv)"}), polar = spaceOne({"rho=phi"});
    CHECK(both.parameter == "u" && both.parameter2 == "v" && both.isSurface, "parameters u and v");
    CHECK(polar.parameter == "θ" && polar.parameter2 == "φ", "parameters of spherical coordinates");
    std::vector<Input> in = inputsOf({"(u,v,0)"});
    in[0].bounds[1] = "2", in[0].bounds2[0] = "-1";
    const Analysis ranges = analyze(in, false, true, 0, false, true)[0];
    CHECK(ranges.curve && near(measured(plot(*ranges.curve, SpaceView{}.view)).area * 1e-4, 4e-4), "ranges of both parameters");
    CHECK(near(spaceOne({"rho=2"}, true).curve->space.surfaces[0].to[1], 180), "degrees");
    in = inputsOf({"y=x"});
    CHECK(analyze(in, false, true, 0, false, true)[0].canExtend, "a line can be extended");
    in[0].extended = true;
    CHECK(std::fabs(measured(plot(*analyze(in, false, true, 0, false, true)[0].curve, SpaceView{}.view)).area - 100 * std::sqrt(2)) < 0.3,
          "an extended line is a plane");
    CHECK(analyze(in)[0].curve->space == Space{}, "which only matters in 3D");

    // Packing gives back the same.
    for (const char* s : {"z=sin(x)cos(y)", "xyz=1", "(cos(t),t,t)", "vector((0,0,0),(1,1,1))", "z=9"}) {
        const Geometry g = spacePlot({s}), back = PackedGeometry(g).unpack();
        auto same = [](const auto& a, const auto& b) {
            return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof a[0]) == 0);
        };
        CHECK(back.space && back.unitsZ == g.unitsZ && back.originZ == g.originZ && same(g.mesh.vertices, back.mesh.vertices) &&
              same(g.mesh.triangles, back.mesh.triangles) && same(g.mesh.lines, back.mesh.lines) && same(g.mesh.extents, back.mesh.extents),
              "%s changed by packing", s);
    }

    // Looking at it: from places to the screen and back
    SpaceView look;
    look.rotate(40, -30);
    for (const int perspective : {0, kUsualPerspective, 100}) {
        const Projection p(look, perspective, 340, 0, 940, 800);
        const auto middle = p.toScreen({0, 0, 0});
        CHECK(near(middle.x, 810) && near(middle.y, 400), "the center is in the middle");
        const std::array<double, 3> place{100, -250, 320};
        const auto shown = p.toScreen(place);
        const auto ray = p.ray(shown.x, shown.y);
        double along = 0, distance = 0;
        for (std::size_t i = 0; i < 3; ++i) along += (place[i] - ray.origin[i]) * ray.direction[i];
        for (std::size_t i = 0; i < 3; ++i) distance = std::max(distance, std::fabs(ray.origin[i] + along * ray.direction[i] - place[i]));
        CHECK(distance < 1e-6, "a ray misses its place by %g", distance);
        const auto m = p.matrix();
        double clip[4];
        for (std::size_t i = 0; i < 4; ++i) clip[i] = m[i] * place[0] + m[4 + i] * place[1] + m[8 + i] * place[2] + m[12 + i];
        CHECK(std::fabs((clip[0] / clip[3] + 1) / 2 * 940 + 340 - shown.x) < 0.01 &&
              std::fabs((1 - clip[1] / clip[3]) / 2 * 800 - shown.y) < 0.01 && std::fabs(clip[2] / clip[3]) < 1,
              "OpenGL sees it somewhere else");
    }
    // What's closer is larger, except without perspective, and all of the cube fits.
    for (const int perspective : {0, 1, kUsualPerspective, 70, 100}) {
        double most = 0;
        for (int i = 0; i < 400; ++i) {
            SpaceView from;
            from.turn = i * 7, from.tilt = i % 181 - 90;
            const Projection p(from, perspective, 0, 0, 800, 800);
            for (int corner = 0; corner < 8; ++corner) {
                const auto at = p.toScreen({corner & 1 ? 400. : -400., corner & 2 ? 400. : -400., corner & 4 ? 400. : -400.});
                CHECK(at.visible, "a corner can't be seen");
                most = std::max({most, std::fabs(at.x - 400), std::fabs(at.y - 400)});
            }
        }
        CHECK(most < 404, "at %d%%, the cube goes %g pixels from the center", perspective, most);
        SpaceView front;
        front.turn = front.tilt = 0; // from the x axis
        const Projection p(front, perspective, 0, 0, 800, 800);
        const double close = p.toScreen({400, 100, 0}).x - 400, far = p.toScreen({-400, 100, 0}).x - 400;
        CHECK(near(close / far, (1280. / perspective * 100 + 400) / (1280. / perspective * 100 - 400)) ||
                  (perspective == 0 && near(close, far)), "%d%% makes it %g times larger", perspective, close / far);
    }
    for (int i = 0; i < 50; ++i) look.rotate(0, 100);
    CHECK(look.tilt == 90, "it doesn't turn over");

    // What the mouse is on: the side of a sphere that faces the viewer
    const Projection p(SpaceView{}, kUsualPerspective, 0, 0, 800, 800);
    const Analysis ball = spaceOne({"x^2+y^2+z^2=9"});
    const auto hit = trace(plot(*ball.curve, SpaceView{}.view).mesh, p, 400, 400, 8);
    double off = 0;
    for (std::size_t i = 0; hit && i < 3; ++i) off = std::max(off, std::fabs(hit->at[i] - 240 * p.toViewer()[i]));
    CHECK(hit && off < 0.5, "the front of a sphere is off by %g", off);
    CHECK(!trace(plot(*ball.curve, SpaceView{}.view).mesh, p, 10, 10, 8), "nothing in the corner");
    const Analysis bowl = spaceOne({"z=x^2"});
    CHECK(describe(*bowl.curve, SpaceView{}.view, {120.1, 40, 180.2}, 1) == "(1.501, 0.5, 2.253)", "coordinates: %s",
          describe(*bowl.curve, SpaceView{}.view, {120.1, 40, 180.2}, 1).c_str());

    // Files and undo
    Document d;
    d.settings.space = true;
    d.settings.showBox = false, d.settings.perspective = 75;
    d.settings.z.label = "height", d.settings.z.step = "pi";
    d.spaceView = look;
    d.spaceView->view.cz = 2.5, d.spaceView->view.unitsZ = 0.1;
    d.rows.emplace_back().input = in[0];
    d.rows[0].input.bounds2[1] = "2pi";
    std::string error;
    const auto back = readDocument(writeDocument(d), error);
    CHECK(back && back->settings == d.settings && back->spaceView == d.spaceView && back->rows[0].input == d.rows[0].input,
          "3D settings in a file:\n%s", writeDocument(d).c_str());
    for (const auto& [line, percent] : {std::pair("", 40), {"no-perspective", 0}, {"perspective 0", 0}, {"perspective 300", 100}, {"perspective x", 40}}) {
        const auto read = readDocument("desmic 1\n3d\n" + std::string(line) + "\n", error);
        CHECK(read && read->settings.perspective == percent, "%s in a file", line);
    }
    History h;
    History::State state;
    h.reset(state);
    state.space.rotate(30, 0);
    CHECK(h.record(state, 1) && !h.record(state, 2) && h.canUndo(), "rotating is a step");
    CHECK(h.undo().space == SpaceView{} && sameView(h.redo().space, state.space), "undoing it");
}

// What's in memory for this program, in MB, or 0 where that isn't known. Sanitizers keep what's freed.
static double residentMemory() {
#if defined(__linux__) && !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
    if (std::FILE* f = std::fopen("/proc/self/statm", "r")) {
        long total = 0, resident = 0;
        const int found = std::fscanf(f, "%ld %ld", &total, &resident);
        std::fclose(f);
        if (found == 2) return double(resident) * double(sysconf(_SC_PAGESIZE)) / (1 << 20);
    }
#endif
    return 0;
}

// After large plots on all threads, their memory goes back to the system, not only to the program.
static void testGivingBack() {
    Plotter plotter([] {});
    auto fill = [&] {
        for (int i = 0; i < 40; ++i)
            plotter.request(i, spaceOne({"sin(" + std::to_string(i % 20 + 1) + "x/4)+sin(3y)+sin(3z)=0"}).curve, SpaceView{}.view);
        for (int i = 0; i < 4000 && !plotter.idle(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    };
    auto cleared = [&](double goal) {
        plotter.clear();
        double now = residentMemory();
        for (int i = 0; i < 300 && now > goal; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            now = residentMemory();
        }
        return now;
    };
    constexpr double kMore = 45; // threads, and what each may keep
    const double before = residentMemory();
    for (int round = 0; round < 2; ++round) {
        fill();
        const double most = residentMemory(), after = cleared(before + kMore);
        CHECK(after <= before + kMore, "%.0f MB at first, %.0f with plots, and still %.0f without", before, most, after);
    }
}

static void testEverything() {
    testGivingBack(); // first, as the others leave memory behind that would hide a mistake
    testExpressions();
    testPoints();
    testLists();
    testCalculus();
    testVectorMath();
    testTables();
    testFormulas();
    testFormulaEditing();
    testPlots();
    testRegions();
    testIntersections();
    testPlaying();
    testDocuments();
    testDistributions();
    testInference();
    testRandom();
    testShapes();
    testActions();
    testFolders();
    testCatalog();
    testConstructions();
    testComplex();
    testPacking();
    testTracing();
    testBands();
    testParallel();
    testDrafts();
    testStopping();
    testGraphs();
    testAnalyzer();
    testCurveParts();
    testWrittenDerivatives();
    testRanges();
    testPlotCache();
    testRemembering();
    testHistory();
    testViewHistory();
    testSpace();
}

int main(int argc, char** argv) {
    bool bench = false, basic = false;
    for (int i = 1; i < argc; ++i) {
        bench |= !std::strcmp(argv[i], "--bench");
        basic |= !std::strcmp(argv[i], "--no-avx2");
    }
    if (basic && !useAvx2(false)) return std::puts("This build can't do without AVX2."), 1;
    if (bench) return benchmark(), 0;
    testEverything();
    // Most processors that this runs on have AVX2, but the program also has to work without.
    if (!basic && useAvx2(true)) {
        std::puts("Again without AVX2:");
        useAvx2(false);
        testEverything();
    }
    std::printf(failures ? "%d checks failed\n" : "All checks passed\n", failures);
    return failures != 0;
}
