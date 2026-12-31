// Whole graphs of the kind that people make, for the tests and the benchmark. The first line is
// a slider or a point, and the others depend on it, mostly by way of each other.
#pragma once
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

struct Graph {
    const char* name;
    double from, to; // of the slider. A point moves this far around its position instead.
    std::vector<std::string> lines;
};

inline const std::vector<Graph> kGraphs = {
    {"a function, its derivatives and its curvature at c", -4, 4,
     {"c = 1", "a = 2", "f(x) = a sin(x) + x^3/40", "y = f(x)", "y = f'(x)", "y = f''(x)",
      "y = f'(c)(x-c) + f(c)", "y = f(c) - (x-c)/f'(c)", "y = int_0^x f(t) dt",
      "(c, f(c)), (c, f'(c)), (c, f''(c))", "k = (1+f'(c)^2)/f''(c)", "(c - f'(c) k, f(c) + k)",
      "(x - c + f'(c) k)^2 + (y - f(c) - k)^2 = k^2 (1+f'(c)^2)"}},
    {"Taylor polynomials around c", -5, 5,
     {"c = 0.5", "f(x) = 3sin(x)e^(-x^2/20)", "f_1(x) = f'(x)", "f_2(x) = f_1'(x)",
      "f_3(x) = f_2'(x)", "f_4(x) = f_3'(x)", "y = f(x)", "T_1(x) = f(c) + f_1(c)(x-c)",
      "T_2(x) = T_1(x) + f_2(c)(x-c)^2/2", "T_3(x) = T_2(x) + f_3(c)(x-c)^3/6",
      "T_4(x) = T_3(x) + f_4(c)(x-c)^4/24", "y = T_1(x)", "y = T_2(x)", "y = T_3(x)", "y = T_4(x)",
      "abs(y - f(x)) < abs(T_4(x) - f(x)) {abs(x-c) < 4}", "(c, f(c))"}},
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
      "distance((x, y), B) = distance((x, y), C)"}},
    {"a Bezier curve, and how it's made", 4, 3,
     {"A = (-6, 2)", "B = (-1, 5)", "C = (3, -4)", "D = (7, 3)", "v = 0.4",
      "L(P, Q, s) = (1-s)P + s Q", "Q(P, R, S, s) = L(L(P, R, s), L(R, S, s), s)",
      "Z(s) = L(Q(A, B, C, s), Q(B, C, D, s), s)", "Z(t)", "Z'(t)/3", "L(A, B, t)", "L(B, C, t)",
      "L(C, D, t)", "L(L(A, B, v), L(B, C, v), t)", "L(L(B, C, v), L(C, D, v), t)",
      "L(Q(A, B, C, v), Q(B, C, D, v), t)", "Z(v)", "Z(v) + t Z'(v)/3",
      "[Z(s) + t(-Z'(s).y, Z'(s).x)/12 for s = [0, 0.05...1]]", "distance((x, y), Z(v)) = 1"}},
    {"conic sections", 1, 6,
     {"a = 3", "b = 2", "u = 1", "x^2/a^2 + y^2/b^2 = 1", "x^2/a^2 - y^2/b^2 = 1", "y^2 = 4a x",
      "E = (a cos(u), b sin(u))", "x E.x/a^2 + y E.y/b^2 = 1", "q = sqrt(abs(a^2 - b^2))",
      "(q, 0), (-q, 0)", "distance((x, y), (q, 0)) + distance((x, y), (-q, 0)) < 2a",
      "(1-t)(q, 0) + t E", "(1-t)(-q, 0) + t E", "x^2 + y^2 = a^2 + b^2"}},
    {"level lines and gradient of a surface", 4, 3,
     {"P = (2, 1)", "g(x, y) = sin(x)cos(y) + x y/12", "g_1(x, y) = d/dx g(x, y)",
      "g_2(x, y) = d/dy g(x, y)", "0 = g(x, y) - g(P.x, P.y)", "[-1.5, -1...1.5] = g(x, y)",
      "0 = g_1(x, y)", "0 = g_2(x, y)", "0 = g_1(P.x, P.y)(x-P.x) + g_2(P.x, P.y)(y-P.y)",
      "P + t(g_1(P.x, P.y), g_2(P.x, P.y))", "g(P.x, P.y) + 0.5 < g(x, y)", "y = g(x, P.y)",
      "y = g(P.x, x)"}},
    {"polar curves", 1, 6,
     {"a = 4", "b = 3", "r = a cos(b theta)", "r = 1 + a cos(theta)", "r = a sin(theta/2) + 1",
      "r = a/(1 + 0.6cos(theta))", "r = theta a/6",
      "(a cos(t) + cos(b a t), a sin(t) - sin(b a t))", "r = a sin(2theta)",
      "(a(t - sin(t))/3, a(1 - cos(t))/3)"}},
    {"a damped oscillator", 0, 1,
     {"b = 0.3", "w = 3", "h(t) = 4e^(-b t)cos(w t)", "y = h(x) {x > 0}", "y = h'(x) {x > 0}",
      "y = 4e^(-b x) {x > 0}", "y = -4e^(-b x) {x > 0}", "(h(9t), h'(9t)/w)",
      "y = (h'(x)^2 + w^2 h(x)^2)/(2w^2) {x > 0}", "y = h(x-1) + h(x+1)", "0 < y < h(x) {x > 0}"}},
    {"interfering waves", 0, 6,
     {"w = 1", "k = 2", "f(x) = 2sin(k x - w)", "g(x) = 2sin(1.2k x + w)", "y = f(x)", "y = g(x)",
      "y = f(x) + g(x)", "y = f(x)g(x)", "y = f'(x) + g'(x)", "abs(y) < 4abs(cos(1.1k x))",
      "N = [1...6]", "y = 2sin(k x - w N)/N", "sin(k x - w) + sin(k y - w) = 0.5",
      "(f(3t), g(3t))"}},
    {"Fourier series", 0.5, 3,
     {"a = 1", "n = 9", "s(x) = 4/pi*sum_{k=1}^{n} sin((2k-1)a x)/(2k-1)",
      "w(x) = 2/pi*sum_{k=1}^{n} (-1)^(k+1) sin(k a x)/k",
      "v(x) = 8/pi^2*sum_{k=0}^{n} (-1)^k sin((2k+1)a x)/(2k+1)^2", "y = s(x)", "y = w(x) + 3",
      "y = v(x) - 3", "y = v'(x) - 3", "y = w'(x)/n + 3", "y = int_0^x s(t) dt",
      "(s(6t) + 3, v(6t))"}},
    {"normal distributions", -4, 4,
     {"m = 0", "s = 1.5", "p(x) = e^(-((x-m)/s)^2/2)/(s sqrt(2pi))", "y = 8p(x)", "y = 8p'(x)",
      "y = 8p''(x)", "0 < y < 8p(x) {abs(x-m) < s}", "y = 4int_{-20}^{x} p(t) dt", "q = [1...5]s",
      "y = 8e^(-((x-m)/q)^2/2)/(q sqrt(2pi))", "x = m + [-2...2]s", "L = [1, 2.5, 3, 4.5, 5, 7]",
      "(L - m, L^2/10)", "y = 8p(x)p(x-2)/p(1)"}},
    {"a direction field and its solutions", -2, 2,
     {"a = 1", "b = 0.5", "f(x, y) = a sin(x) - b y",
      "D(P) = 0.35P/|P|",
      "[(i, j) + t D((1, f(i, j))) for i = [-9...9], j = [-6...6]]",
      "0 = f(x, y)", "[-2...2] = f(x, y)", "y = a (b sin(x) - cos(x))/(1+b^2) + 3e^(-b x)",
      "y = a (b sin(x) - cos(x))/(1+b^2) - 3e^(-b x)", "0 = d/dx f(x, y) + f(x, y) d/dy f(x, y)"}},
};

// The same with the first line at another position, where `phase` is in radians: a slider goes back
// and forth, and a point around in a loop.
inline std::vector<std::string> moved(const Graph& graph, double phase) {
    auto lines = graph.lines;
    double x = 0, y = 0;
    char name = 0, text[64];
    if (std::sscanf(lines[0].c_str(), "%c = (%lf, %lf)", &name, &x, &y) == 3) {
        x += graph.from * std::sin(phase), y += graph.to * std::sin(1.4 * phase);
        std::snprintf(text, sizeof text, "%c = (%.6g, %.6g)", name, x, y);
    } else {
        x = graph.from + (graph.to - graph.from) * (0.5 + 0.5 * std::sin(phase));
        std::snprintf(text, sizeof text, "%c = %.6g", lines[0][0], x);
    }
    lines[0] = text;
    return lines;
}
