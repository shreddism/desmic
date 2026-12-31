#include "trace.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace desmic {
namespace {

// The number that readoutNumber shows.
double rounded(double value, double units) {
    return std::strtod(readoutNumber(value, units).c_str(), nullptr);
}

// Where a function of an axis position is 0, within two pixels.
template <class F> std::optional<double> solveNear(F f, double at, double units) {
    for (const double distance : {0.1, 0.5, 2.0}) {
        double a = at - distance * units, b = at + distance * units;
        const double fa = f(a), fb = f(b);
        if (!std::isfinite(fa) || !std::isfinite(fb) || (fa >= 0) == (fb >= 0)) continue;
        for (int i = 0; i < 60; ++i) {
            const double middle = 0.5 * (a + b);
            ((f(middle) >= 0) == (fa >= 0) ? a : b) = middle;
        }
        // The sign also changes at a pole.
        if (std::fabs(f(b)) <= std::max(std::fabs(fa), std::fabs(fb))) return b;
    }
    return std::nullopt;
}

// The same for one that's 0 many times within a pixel. Any of them will do.
template <class F> std::optional<double> solveWithin(F f, double at, double units) {
    constexpr int kSteps = 512;
    const double step = units / kSteps;
    for (int i = 0; i < kSteps; ++i) {
        const double middle = at + (i % 2 ? i + 1 : -i) / 2 * step;
        if (const auto solved = solveNear(f, middle, step)) return solved;
    }
    return std::nullopt;
}

} // namespace

std::string readoutNumber(double v, double units) {
    const double size = std::fabs(v);
    if (size < units / 100) return "0";
    char buffer[400];
    if (size >= 1e9 || size < 1e-5) {
        const int digits = int(std::clamp(std::ceil(std::log10(size / units)) + 1, 6.0, 17.0));
        std::snprintf(buffer, sizeof buffer, "%.*g", digits, v);
        return buffer;
    }
    const int decimals = std::clamp(int(std::ceil(-std::log10(std::max(units, 1e-16)))) + 1, 0, 16);
    std::snprintf(buffer, sizeof buffer, "%.*f", decimals, v);
    std::string s = buffer;
    if (s.find('.') != s.npos) {
        s.erase(s.find_last_not_of('0') + 1);
        if (s.back() == '.') s.pop_back();
    }
    return s == "-0" ? "0" : s;
}

std::string exactNumber(double v, double units, double error) {
    if (std::fabs(v) <= error) return "0";
    return readoutNumber(v, std::min(units, std::max(1e-4 * std::fabs(v), error)));
}

std::string exactNumber(double v, double units) {
    return exactNumber(v, units, 1e-12 * std::min(units, 1.0)); // cos(pi/2) isn't quite 0
}

std::optional<Trace> trace(const Curve& curve, const Geometry* geometry, const View& view, double x,
                           double y, double reach, bool showParameter) {
    std::optional<Trace> best;
    double bestDistance = reach;
    auto pixels = [](double a, double b, bool isLog, double units) {
        return (toAxis(a, isLog) - toAxis(b, isLog)) / units;
    };
    enum Rounded { None = 0, X = 1, Y = 2, Both = 3 };
    auto consider = [&](double px, double py, Rounded which, const std::string& parameter = {}) {
        const double distance = std::hypot(pixels(px, x, view.logX, view.unitsX),
                                           pixels(py, y, view.logY, view.unitsY));
        if (!(distance < bestDistance)) return false;
        bestDistance = distance;
        auto text = [&](bool isX, double value) {
            const double units = view.unitsAt(isX, value);
            return which & (isX ? X : Y) ? readoutNumber(value, units) : exactNumber(value, units);
        };
        best = {px, py, "(" + text(true, px) + ", " + text(false, py) + ")"};
        if (!parameter.empty()) best->text = "(" + parameter + ", " + best->text + ")";
        return true;
    };

    // Follow the mouse exactly along functions.
    const double roundX = rounded(x, view.unitsAt(true, x));
    const double roundY = rounded(y, view.unitsAt(false, y));
    for (const Boundary& b : curve.boundaries) {
        if (b.type == Boundary::Implicit) continue;
        const bool ofX = b.type == Boundary::YofX;
        // Rounding can leave the domain.
        for (const double in : {ofX ? roundX : roundY, ofX ? x : y}) {
            const double out = b.function(in, in);
            if (!std::isfinite(out)) continue;
            ofX ? consider(in, out, X) : consider(out, in, Y);
            break;
        }
    }
    // The plot may still be of what the curve was before.
    if (best || !geometry || geometry->ends.size() != curve.boundaries.size() + curve.parametric.size() + !curve.polygons.empty())
        return best;

    // Elsewhere, and where they're steep, begin with the closest spot on the drawn line.
    const auto near = nearestOnLine(*geometry, x, y, reach);
    if (!near) return best;
    if (near->line >= curve.boundaries.size() + curve.parametric.size()) { // of a polygon
        consider(near->x, near->y, Both);
        return best;
    }
    if (near->line >= curve.boundaries.size()) {
        const Parametric& c = curve.parametric[near->line - curve.boundaries.size()];
        const double t = std::clamp(rounded(near->t, near->tUnits), c.from, c.to);
        const double px = c.x(t, t), py = c.y(t, t);
        const std::string parameter = showParameter ? readoutNumber(t, near->tUnits) : "";
        // The line may cross a jump that the curve doesn't.
        if (std::hypot(pixels(px, near->x, view.logX, view.unitsX),
                       pixels(py, near->y, view.logY, view.unitsY)) > 2 ||
            !consider(px, py, None, parameter))
            consider(near->x, near->y, Both, parameter);
        return best;
    }
    const Boundary& b = curve.boundaries[near->line];
    auto equation = [&](double px, double py) {
        if (b.type == Boundary::YofX) return b.function(px, px) - py;
        if (b.type == Boundary::XofY) return b.function(py, py) - px;
        return b.function(px, py);
    };
    const bool solveX = near->filled ? b.type == Boundary::YofX : near->steep;
    const bool isLog = solveX ? view.logX : view.logY;
    const double fixed = solveX ? rounded(near->y, view.unitsAt(false, near->y))
                                : rounded(near->x, view.unitsAt(true, near->x));
    auto difference = [&](double at) {
        const double v = fromAxis(at, isLog);
        return solveX ? equation(v, fixed) : equation(fixed, v);
    };
    const double from = toAxis(solveX ? near->x : near->y, isLog);
    const double units = solveX ? view.unitsX : view.unitsY;
    const auto solved = near->filled ? solveWithin(difference, from, units)
                                     : solveNear(difference, from, units);
    const double value = solved ? fromAxis(*solved, isLog) : 0;
    if (!solved || !(solveX ? consider(value, fixed, Y) : consider(fixed, value, X)))
        consider(near->x, near->y, Both);
    return best;
}

bool fills(const Curve& curve, double x, double y) {
    for (const Program& region : curve.regions)
        if (region(x, y) >= 0) return true;
    for (const Polygon& polygon : curve.polygons) {
        const auto& points = polygon.points;
        if (points.size() < 3) continue;
        int turns = 0; // how often it goes around that place
        for (std::size_t i = 0; i < points.size(); ++i) {
            const auto [ax, ay] = points[i];
            const auto [bx, by] = points[(i + 1) % points.size()];
            if ((ay <= y) == (by <= y)) continue;
            if (ax + (bx - ax) * ((y - ay) / (by - ay)) > x) turns += ay <= y ? 1 : -1;
        }
        if (turns != 0) return true;
    }
    return false;
}

} // namespace desmic
