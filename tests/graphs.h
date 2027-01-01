// Whole graphs of the kind that people make, for the tests and the benchmark. The first line is
// a slider or a point, and the others depend on it, mostly by way of each other.
#pragma once
#include <cmath>
#include <cstdio>
#include <span>
#include <string>
#include <vector>

#include "expression.h"

struct Graph {
    const char* name;
    double from, to; // of the slider. A point moves this far around its position instead.
    std::vector<std::string> lines;
    std::string typed = ""; // a new line that needs the others, for measuring how long typing takes
    enum Mode { Plane, Space, Complex } mode = Plane;
    struct Range {
        std::size_t line;
        std::string from, to; // of the parameter
        std::string from2 = "", to2 = ""; // and of the second one
    };
    std::vector<Range> ranges{};
};

// Many lines, most of which have nothing to do with the first one.
inline std::vector<std::string> longDocument() {
    std::vector<std::string> lines{"a = 1", "y = a sin(x)"};
    for (int i = 1; i <= 12; ++i) {
        const std::string n = "_{" + std::to_string(i) + "}", before = i > 1 ? "f_{" + std::to_string(i - 1) + "}(x)" : "x";
        lines.push_back("b" + n + " = " + std::to_string(i) + "/4");
        lines.push_back("f" + n + "(x) = " + before + "/2 + sin(b" + n + " x)");
        lines.push_back("y = f" + n + "'(x) + b" + n);
        lines.push_back("(b" + n + ", f" + n + "(b" + n + "))");
        lines.push_back("total([f" + n + "(k)^2 for k = [1...20]])");
    }
    lines.push_back("y = f_{12}(x) + a");
    return lines;
}

inline const std::vector<Graph> kGraphs = {
    {"a function, its derivatives and its curvature at c", -4, 4,
     {"c = 1", "a = 2", "f(x) = a sin(x) + x^3/40", "y = f(x)", "y = f'(x)", "y = f''(x)",
      "y = f'(c)(x-c) + f(c)", "y = f(c) - (x-c)/f'(c)", "y = int_0^x f(t) dt",
      "(c, f(c)), (c, f'(c)), (c, f''(c))", "k = (1+f'(c)^2)/f''(c)", "(c - f'(c) k, f(c) + k)",
      "(x - c + f'(c) k)^2 + (y - f(c) - k)^2 = k^2 (1+f'(c)^2)"},
     "y = f(c) + f'(c)(x - c) + f''(c)(x - c)^2/2"},
    {"Taylor polynomials around c", -5, 5,
     {"c = 0.5", "f(x) = 3sin(x)e^(-x^2/20)", "f_1(x) = f'(x)", "f_2(x) = f_1'(x)",
      "f_3(x) = f_2'(x)", "f_4(x) = f_3'(x)", "y = f(x)", "T_1(x) = f(c) + f_1(c)(x-c)",
      "T_2(x) = T_1(x) + f_2(c)(x-c)^2/2", "T_3(x) = T_2(x) + f_3(c)(x-c)^3/6",
      "T_4(x) = T_3(x) + f_4(c)(x-c)^4/24", "y = T_1(x)", "y = T_2(x)", "y = T_3(x)", "y = T_4(x)",
      "abs(y - f(x)) < abs(T_4(x) - f(x)) {abs(x-c) < 4}", "(c, f(c))"},
     "y = T_4(x) - f(x) + f_4(c)"},
    {"the centers of a triangle", 4, 3,
     {"A = (-5, -3)", "B = (0, 4)", "C = (6, -2)", "(1-t)A + t B", "(1-t)B + t C", "(1-t)C + t A",
      "M(P, Q) = (P + Q)/2", "(1-t)A + t M(B, C)", "(1-t)B + t M(A, C)", "(1-t)C + t M(A, B)",
      "G = (A + B + C)/3", "d = 2(A.x(B.y-C.y) + B.x(C.y-A.y) + C.x(A.y-B.y))",
      "s(P) = P.x^2 + P.y^2",
      "O = (s(A)(B.y-C.y) + s(B)(C.y-A.y) + s(C)(A.y-B.y),"
      " s(A)(C.x-B.x) + s(B)(A.x-C.x) + s(C)(B.x-A.x))/d",
      "distance((x, y), O) = distance(A, O)", "H = A + B + C - 2O",
      "distance((x, y), (O+H)/2) = distance(A, O)/2", "(1-t)O + t H",
      "p = distance(A, B) + distance(B, C) + distance(C, A)",
      "I = (distance(B, C)A + distance(C, A)B + distance(A, B)C)/p",
      "distance((x, y), I) = abs(d)/(2p)", "distance((x, y), A) = distance((x, y), B)",
      "distance((x, y), B) = distance((x, y), C)"},
     "distance((x, y), G) = distance(A, H)/2"},
    {"a Bezier curve, and how it's made", 4, 3,
     {"A = (-6, 2)", "B = (-1, 5)", "C = (3, -4)", "D = (7, 3)", "v = 0.4",
      "L(P, Q, s) = (1-s)P + s Q", "Q(P, R, S, s) = L(L(P, R, s), L(R, S, s), s)",
      "Z(s) = L(Q(A, B, C, s), Q(B, C, D, s), s)", "Z(t)", "Z'(t)/3", "L(A, B, t)", "L(B, C, t)",
      "L(C, D, t)", "L(L(A, B, v), L(B, C, v), t)", "L(L(B, C, v), L(C, D, v), t)",
      "L(Q(A, B, C, v), Q(B, C, D, v), t)", "Z(v)", "Z(v) + t Z'(v)/3",
      "[Z(s) + t(-Z'(s).y, Z'(s).x)/12 for s = [0, 0.05...1]]", "distance((x, y), Z(v)) = 1"},
     "Z(v) + (cos(2pi t), sin(2pi t))/|Z''(v)|"},
    {"conic sections", 1, 6,
     {"a = 3", "b = 2", "u = 1", "x^2/a^2 + y^2/b^2 = 1", "x^2/a^2 - y^2/b^2 = 1", "y^2 = 4a x",
      "E = (a cos(u), b sin(u))", "x E.x/a^2 + y E.y/b^2 = 1", "q = sqrt(abs(a^2 - b^2))",
      "(q, 0), (-q, 0)", "distance((x, y), (q, 0)) + distance((x, y), (-q, 0)) < 2a",
      "(1-t)(q, 0) + t E", "(1-t)(-q, 0) + t E", "x^2 + y^2 = a^2 + b^2"},
     "distance((x, y), E) = q"},
    {"level lines and gradient of a surface", 4, 3,
     {"P = (2, 1)", "g(x, y) = sin(x)cos(y) + x y/12", "g_1(x, y) = d/dx g(x, y)",
      "g_2(x, y) = d/dy g(x, y)", "0 = g(x, y) - g(P.x, P.y)", "[-1.5, -1...1.5] = g(x, y)",
      "0 = g_1(x, y)", "0 = g_2(x, y)", "0 = g_1(P.x, P.y)(x-P.x) + g_2(P.x, P.y)(y-P.y)",
      "P + t(g_1(P.x, P.y), g_2(P.x, P.y))", "g(P.x, P.y) + 0.5 < g(x, y)", "y = g(x, P.y)",
      "y = g(P.x, x)"},
     "0 = g(x, y) - g_1(P.x, P.y) + g_2(y, x)"},
    {"polar curves", 1, 6,
     {"a = 4", "b = 3", "r = a cos(b theta)", "r = 1 + a cos(theta)", "r = a sin(theta/2) + 1",
      "r = a/(1 + 0.6cos(theta))", "r = theta a/6",
      "(a cos(t) + cos(b a t), a sin(t) - sin(b a t))", "r = a sin(2theta)",
      "(a(t - sin(t))/3, a(1 - cos(t))/3)"},
     "r = a + sin(b theta)^2"},
    {"a damped oscillator", 0, 1,
     {"b = 0.3", "w = 3", "h(t) = 4e^(-b t)cos(w t)", "y = h(x) {x > 0}", "y = h'(x) {x > 0}",
      "y = 4e^(-b x) {x > 0}", "y = -4e^(-b x) {x > 0}", "(h(9t), h'(9t)/w)",
      "y = (h'(x)^2 + w^2 h(x)^2)/(2w^2) {x > 0}", "y = h(x-1) + h(x+1)", "0 < y < h(x) {x > 0}"},
     "y = int_0^x h(t)^2 dt"},
    {"interfering waves", 0, 6,
     {"w = 1", "k = 2", "f(x) = 2sin(k x - w)", "g(x) = 2sin(1.2k x + w)", "y = f(x)", "y = g(x)",
      "y = f(x) + g(x)", "y = f(x)g(x)", "y = f'(x) + g'(x)", "abs(y) < 4abs(cos(1.1k x))",
      "N = [1...6]", "y = 2sin(k x - w N)/N", "sin(k x - w) + sin(k y - w) = 0.5",
      "(f(3t), g(3t))"},
     "y = f(x) + g(f(x))"},
    {"Fourier series", 0.5, 3,
     {"a = 1", "n = 9", "s(x) = 4/pi*sum_{k=1}^{n} sin((2k-1)a x)/(2k-1)",
      "w(x) = 2/pi*sum_{k=1}^{n} (-1)^(k+1) sin(k a x)/k",
      "v(x) = 8/pi^2*sum_{k=0}^{n} (-1)^k sin((2k+1)a x)/(2k+1)^2", "y = s(x)", "y = w(x) + 3",
      "y = v(x) - 3", "y = v'(x) - 3", "y = w'(x)/n + 3", "y = int_0^x s(t) dt",
      "(s(6t) + 3, v(6t))"},
     "y = s(x)w(x) - v(x)/a"},
    {"normal distributions", -4, 4,
     {"m = 0", "s = 1.5", "p(x) = e^(-((x-m)/s)^2/2)/(s sqrt(2pi))", "y = 8p(x)", "y = 8p'(x)",
      "y = 8p''(x)", "0 < y < 8p(x) {abs(x-m) < s}", "y = 4int_{-20}^{x} p(t) dt", "q = [1...5]s",
      "y = 8e^(-((x-m)/q)^2/2)/(q sqrt(2pi))", "x = m + [-2...2]s", "L = [1, 2.5, 3, 4.5, 5, 7]",
      "(L - m, L^2/10)", "y = 8p(x)p(x-2)/p(1)"},
     "y = 8p(x)p'(x) + m"},
    {"a direction field and its solutions", -2, 2,
     {"a = 1", "b = 0.5", "f(x, y) = a sin(x) - b y",
      "D(P) = 0.35P/|P|",
      "[(i, j) + t D((1, f(i, j))) for i = [-9...9], j = [-6...6]]",
      "0 = f(x, y)", "[-2...2] = f(x, y)", "y = a (b sin(x) - cos(x))/(1+b^2) + 3e^(-b x)",
      "y = a (b sin(x) - cos(x))/(1+b^2) - 3e^(-b x)", "0 = d/dx f(x, y) + f(x, y) d/dy f(x, y)"},
     "0 = f(x, f(x, y))"},
    {"statistics of two samples", -3, 3,
     {"m = 1", "L = [1.2, 2.5, 3.1, 4.7, 5.5, 6.2, 7.9] + m", "M = [2.1, 3.9, 6.2, 8.8, 11.4, 12.1, 16.3]",
      "M ~ p L + q", "y = p x + q", "(L, M)", "R = M - p L - q", "(L, R)", "total(R)", "D = normaldist(mean(L), stdev(L))",
      "y = 5D.pdf(x)", "y = D.cdf(x)", "boxplot(L, -3)", "histogram(M, 2)", "ttest(L, M)", "corr(L, M)", "D.inversecdf(0.9)"},
     "y = 5D.pdf(x - mean(R)) + p mean(L)/10"},
    {"pictures made of lists", 0, 3,
     {"a = 0.5", "R(P, s) = (P.x cos(s) - P.y sin(s), P.x sin(s) + P.y cos(s))", "S = [(1, 0), (3, -0.5), (4, 0), (3, 0.5)]",
      "polygon(R(S, a))", "polygon(R(S, a + 2))", "polygon(R(S, a + 4))", "C = hsv(100a, 1, 0.8)",
      "[R((k/20, sin(k/9)), a) for k = [1...200]]", "K = [0...11]pi/6 + a", "(5cos(K), 5sin(K))",
      "[(1-t)(4.5cos(k), 4.5sin(k)) + t(5cos(k), 5sin(k)) for k = K]", "segment((0, 0), R((4, 0), a))",
      "V = [R((k/20, sin(k/9)), a).y for k = [1...200]]", "max(V)", "mean(V)"},
     "(V, sort(V)) {V > mean(V)}"},
    {"a game with actions", 0, 7,
     {"p = 2", "v = 0.5", "n = 40", "h(x) = {x < 0: 0, x < 4: x^2/4, 8 - x}", "B = (p, h(p))", "{p < 8: p -> p + v, p -> 0}",
      "y = h(x)", "y = h'(x)", "distance((x, y), B) < 0.5", "(1-t)B + t(p, 0)", "0 < y < h(x) {0 < x < p}",
      "s = int_0^p h(x) dx", "w = total([h(p k/n) for k = [1...n]])p/n", "(p, s - w)", "v -> -v, n -> n + 1",
      "y = h(p) + h'(p)(x - p) {abs(x - p) < 2}"},
     "(p + cos(2pi t), h(p + cos(2pi t)) + s/10)"},
    {"a Moebius transformation", -0.8, 0.8,
     {"a = 0.5", "w = a + 0.5i", "f(z) = (z - w)/(1 - conj(w)z)", "f(w)", "f(e^(2pi i t))", "|f(x + i y)| = 0.5",
      "real(f(x + i y)) = [-1, -0.5...1]", "f(w + 0.3e^(2pi i [0...20]/20))", "f'(w)", "g(z) = f(f(z))", "g(0.9e^(2pi i t))",
      "|g(x + i y)| < 0.2", "f([0...9]w/9)"},
     "g(f(0.5e^(2pi i t)) + w/9)", Graph::Complex},
    {"a long document", -4, 4, longDocument(), "y = f_{12}(x - b_{3}) + f_{4}'(x)/a"},
    {"curves up to where a slider says", 0.1, 6,
     {"b = 3", "A = (-5, -2)", "B = (0, 4)", "C = (6, -1)", "(1-t)A + t B", "(1-t)^2 A + 2t(1-t)B + t^2 C",
      "(1-t)(1-2t)A + 4t(1-t)B + t(2t-1)C", "(sum_{n=1}^{40} cos(n^2 t)/n^2, sum_{n=1}^{40} sin(n^2 t)/n^2)",
      "(int_0^t cos(u^2) du, int_0^t sin(u^2) du)", "r = 1 + 3cos(5theta)", "(7cos(9t), 4sin(20t))"},
     "(b cos(t), sin(t)) + (A + B + C)/3", Graph::Plane,
     {{4, "0", "b/6"}, {5, "0", "b/6"}, {6, "0", "b/6"}, {7, "0", "b"}, {8, "-b", "b"}, {9, "0", "b"}, {10, "0", "b"}}},
    {"curves between three points in space", 1.5, 2,
     {"A = (-3, -2, 1)", "B = (0, 4, -3)", "C = (4, -1, 3)", "(1-t)A + t B", "(1-t)B + t C", "(1-t)C + t A",
      "(1-t)^2 A + 2t(1-t)B + t^2 C", "(1-t)(1-2t)A + 4t(1-t)B + t(2t-1)C",
      "A cos(pi t/2)^2 + C sin(pi t/2)^2 + B sin(pi t)", "triangle(A, B, C)", "G = (A + B + C)/3", "N = (B - A) cross (C - A)",
      "vector(G, G + 2N/|N|)", "distance((x, y, z), B) = distance(A, B)", "N * ((x, y, z) - A) = 0"},
     "G + (A - G)cos(2pi t) + (B - G)sin(2pi t)", Graph::Space},
    {"the same up to where a slider says", 0.05, 1,
     {"b = 0.5", "A = (-3, -2, 1)", "B = (0, 4, -3)", "C = (4, -1, 3)", "(1-t)A + t B", "(1-t)B + t C", "(1-t)C + t A",
      "(1-t)^2 A + 2t(1-t)B + t^2 C", "(1-t)(1-2t)A + 4t(1-t)B + t(2t-1)C",
      "A cos(pi t/2)^2 + C sin(pi t/2)^2 + B sin(pi t)", "G = (A + B + C)/3", "G + (cos(300t), sin(300t), 4t - 2)",
      "(1-b)^2 A + 2b(1-b)B + b^2 C", "(1-u)((1-v)A + v B) + u C"},
     "(1-b)A + b B + (cos(2pi t), sin(2pi t), t)/2", Graph::Space,
     {{4, "0", "b"}, {5, "0", "b"}, {6, "0", "b"}, {7, "0", "b"}, {8, "0", "b"}, {9, "0", "b"}, {11, "0", "b"},
      {13, "0", "b", "0", "1"}}},
    {"a surface and its tangent plane", -3, 3,
     {"c = 1", "d = 0.5", "f(x, y) = 2sin(x)cos(y) + x y/8", "g(x, y) = d/dx f(x, y)", "h(x, y) = d/dy f(x, y)", "z = f(x, y)",
      "z = f(c, d) + g(c, d)(x - c) + h(c, d)(y - d)", "P = (c, d, f(c, d))", "vector(P, P + (-g(c, d), -h(c, d), 1))",
      "(t, d, f(t, d))", "(c, t, f(c, t))", "0 = f(x, y) - f(c, d)", "k = |(g(c, d), h(c, d), 1)|"},
     "z = f(c, d) + g(c, d)(x - c) + (x - c)^2/k", Graph::Space, {{9, "-5", "5"}, {10, "-5", "5"}}},
    {"solids and other shapes", 1, 3,
     {"a = 2", "x^2 + y^2 + z^2 < a^2", "r = a/2 + 0z", "rho = a + cos(3theta)sin(phi)/3", "sphere((a, 0, 0), a/4)", "z = [-3, -a, a]",
      "x^2 + y^2 = z^2 {0 < z < a}", "4pi a^3/3", "S(k) = (a cos(k), a sin(k), k/3)", "[S(k) for k = [0...12]]",
      "vector((0, 0, 0), S(a))", "y = a x^2", "x^2 + y^2 < 1"},
     "x^2 + y^2 + (z - a)^2 = S(1).x", Graph::Space},
    {"a tube around a knot", 0.4, 1.6,
     {"a = 1", "K(t) = ((3 + cos(3t))cos(2t), (3 + cos(3t))sin(2t), sin(3t))", "T(t) = K'(t)/|K'(t)|",
      "E(t) = T(t) cross (0, 0, 1)", "F(t) = E(t)/|E(t)|", "K(t)", "K(u) + a(F(u)cos(v) + (F(u) cross T(u))sin(v))/2",
      "vector(K(a), K(a) + 2T(a))", "vector(K(a), K(a) + 2F(a))", "int_0^{2pi} |K'(t)| dt"},
     "K(t) + a F(t)", Graph::Space, {{5, "0", "2pi"}, {6, "0", "2pi", "0", "2pi"}}},
    {"a construction with circles and angles", 3, 2,
     {"A = (-5, -3)", "B = (1, 5)", "C = (6, -2)", "T = polygon(A, B, C)", "angles(T)", "s = T.segments",
      "b = [perpendicular(k, k.midpoint) for k = s]", "O = intersection(b[1], b[2])", "c = circle(O, A)",
      "h(P, Q, R) = perpendicular(line(Q, R), P)", "H = intersection(h(A, B, C), h(B, C, A))", "[h(A, B, C), h(B, C, A), h(C, A, B)]",
      "I = intersection(anglebisector(A, B, C), anglebisector(B, C, A))", "circle(I, 2T.area/T.perimeter)",
      "n = circle(midpoint(O, H), c.radius/2)", "N = [intersection(n, k) for k = s]", "P = glider(c, 0.6)", "angle(A, P, B)",
      "arc(A, P, B)", "vector(O, H)", "reflect(T, line(A, B))", "rotate(T, O, 90°)", "dilate(c, H, 1/2)", "directedangles(rotate(T, P, 30°))"},
     "[circle(P, distance(P, Q)) for Q = T.vertices]"},
};

// The same with the first line at another position, where `phase` is in radians: a slider goes back
// and forth, and a point around in a loop.
inline std::vector<std::string> moved(const Graph& graph, double phase) {
    auto lines = graph.lines;
    double x = 0, y = 0, z = 0;
    char name = 0, text[64];
    if (std::sscanf(lines[0].c_str(), "%c = (%lf, %lf, %lf)", &name, &x, &y, &z) == 4) {
        x += graph.from * std::sin(phase), y += graph.to * std::sin(1.4 * phase), z += std::sin(0.8 * phase);
        std::snprintf(text, sizeof text, "%c = (%.6g, %.6g, %.6g)", name, x, y, z);
    } else if (std::sscanf(lines[0].c_str(), "%c = (%lf, %lf)", &name, &x, &y) == 3) {
        x += graph.from * std::sin(phase), y += graph.to * std::sin(1.4 * phase);
        std::snprintf(text, sizeof text, "%c = (%.6g, %.6g)", name, x, y);
    } else {
        x = graph.from + (graph.to - graph.from) * (0.5 + 0.5 * std::sin(phase));
        std::snprintf(text, sizeof text, "%c = %.6g", lines[0][0], x);
    }
    lines[0] = text;
    return lines;
}

inline std::vector<desmic::Input> movedInputs(const Graph& graph, double phase) {
    std::vector<desmic::Input> inputs;
    for (const std::string& line : moved(graph, phase)) inputs.emplace_back().text = line;
    for (const auto& r : graph.ranges) {
        inputs[r.line].bounds[0] = r.from, inputs[r.line].bounds[1] = r.to;
        inputs[r.line].bounds2 = {r.from2, r.to2};
    }
    return inputs;
}

inline std::vector<desmic::Analysis> analyzed(const Graph& graph, std::span<const desmic::Input> lines) {
    return desmic::analyze(lines, false, true, 0, graph.mode == Graph::Complex, graph.mode == Graph::Space);
}
