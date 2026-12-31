#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <numbers>
#include <span>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "document.h"
#include "formula_edit.h"
#include "graphs.h"
#include "history.h"
#include "intersections.h"
#include "plot.h"
#include "packed.h"
#include "parallel.h"
#include "plot_cache.h"
#include "plotter.h"
#include "program.h"
#include "ranges.h"
#include "trace.h"
#include "vector_math.h"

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
    const char* names[] = {"empty", "error", "definition", "variable", "value", "curve", "points", "regression", "note"};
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
            if (key == 'v' || !openIndex(text, caret, ghosts))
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
        {"", "\"x^2", "\"x^2"}, {"", "^2", "^{2}"}, {"x^{2}", "\\<\\<\\<\\by", "y^{2}"},
        // Up and Down
        {"x^{2}", "\\^3", "x^{23}"}, {"x^{2}", "\\<\\<\\<\\^3", "x^{32}"}, {"x^{23}", "\\<\\<\\va", "xa^{23}"},
        {"x_{1}^{2}", "\\v3", "x_{13}^{2}"}, {"x_{1}^{2}", "\\v\\^3", "x_{1}^{23}"}, {"x_{1}^{2}", "\\v\\>3", "x_{1}^{32}"},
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
        {"", "{x<0:(x),2}", "{x<0:(x),2}"}, {"", "x^(2)3", "x^{(2)3}"}, {"", "(x^2|", "(x^{2||})"}, {"", "1/(x+1)+2", "1/(x+1)+2"},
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
        {"", "1/2x", "1/2x"}, {"", "1/(x+1)y", "1/(x+1)y"}, {"", "1/2 x", "1/2 x"}, {"", "(x+1)/(x-1)+2", "(x+1)/(x-1)+2"},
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

    CHECK(one("x^{}").error == "Expression is incomplete" && one("x^{2+}").error == "Expression is incomplete", "unfinished powers");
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
            constexpr std::string_view kKeys[] = {"\\<", "\\>", "\\^", "\\v", "\\b", "\\d", "^", "_", "^", "_", "x", "2", "+", "(", ")", "/", " ", "sum", "|", ",", "sqrt", "cbrt", "root", "[", "]"};
            keys += kKeys[(random >> 16) % std::size(kKeys)];
        }
        s = typed(keys, s);
        CHECK(std::count(s.begin(), s.end(), '{') == std::count(s.begin(), s.end(), '}'), "'%s' gives '%s'", keys.c_str(), s.c_str());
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

    std::atomic<bool> stop = true;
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
    r.style = {-1, {0.1f, 0.2f, 1 / 3.f}, 0.5f, 7, LineStyle::Dotted, 0.75f, 20, PointStyle::Cross, true, "p  q", true};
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
    Document plain;
    plain.rows.emplace_back();
    CHECK(writeDocument(plain).find("slider") == std::string::npos, "normal playback isn't written");
    CHECK(back->settings == d.settings && back->rows[0].style == r.style, "settings");
    CHECK(back->rows[3].input == d.rows[3].input && back->rows[3].moreStyles == d.rows[3].moreStyles && back->rows[3].style.swatch == 3, "table");

    Preferences p;
    p.theme = kDarkTheme;
    p.theme.colors[5] = {0.1f, 0.2f, 0.3f};
    p.plainInput = true;
    p.expressionSize = 27;
    p.simplify = false;
    p.rememberPlots = false;
    p.plotDetail = 3;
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

// ---------------------------------------------------------------- whole graphs

// One of kGraphs with its first line moved somewhere
struct MovedGraph {
    std::vector<std::string> lines;
    std::vector<Analysis> analyses;

    MovedGraph(const Graph& graph, double phase) : lines(moved(graph, phase)), analyses(analyze(lines)) {}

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
};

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
        CHECK(next == kGraphs.size(), "graphs without a test");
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
                const double value = (*p)(x.low + u * (x.high - x.low), y.low + v * (y.high - y.low));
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
        for (const Analysis& a : analyze(moved(g, 2.1)))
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
                          "e^(-x^2)+e^(-y^2)=0.5", "e^(sin(9x))", "ln(x^2+y^2)=x y/9", "ln(sin(9x))",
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
    std::puts("Whole graphs while the first line changes, median and most:");
    for (const Graph& graph : kGraphs) {
        constexpr int kSteps = 60;
        std::vector<double> understanding, plotting;
        std::size_t curves = 0;
        for (int i = 0; i < kSteps; ++i) {
            using Clock = std::chrono::steady_clock;
            const auto lines = moved(graph, i / 9.);
            const auto start = Clock::now();
            const auto analyses = analyze(lines);
            const auto middle = Clock::now();
            curves = 0;
            for (const Analysis& a : analyses)
                if (a.curve) plot(*a.curve, v), ++curves;
            const auto end = Clock::now();
            understanding.push_back(std::chrono::duration<double, std::milli>(middle - start).count());
            plotting.push_back(std::chrono::duration<double, std::milli>(end - middle).count());
        }
        for (auto* times : {&understanding, &plotting}) std::sort(times->begin(), times->end());
        std::printf("  %-50s list %5.2f %5.2f ms, %2zu curves one after the other %6.2f %6.2f ms\n",
                    graph.name, understanding[kSteps / 2], understanding.back(), curves,
                    plotting[kSteps / 2], plotting.back());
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

static void testEverything() {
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
    testPacking();
    testTracing();
    testBands();
    testParallel();
    testDrafts();
    testGraphs();
    testWrittenDerivatives();
    testRanges();
    testPlotCache();
    testRemembering();
    testHistory();
    testViewHistory();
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
