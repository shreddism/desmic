#include "plot.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <utility>

namespace desmic {
namespace {

struct Rect {
    double x0, y0, x1, y1;
};
struct Vec {
    double x, y;
    bool finite() const { return std::isfinite(x) && std::isfinite(y); }
};
double distance(Vec a, Vec b) { return std::hypot(a.x - b.x, a.y - b.y); }
Vec middle(Vec a, Vec b) { return {0.5 * (a.x + b.x), 0.5 * (a.y + b.y)}; }

// Liang-Barsky. Clipping in double precision keeps near-vertical lines through
// poles from losing their direction when stored as floats. Returns which part of the
// line is left, as fractions of its length.
std::optional<std::pair<double, double>> addClipped(std::vector<Segment>& out, const Rect& r, Vec a, Vec b) {
    double t0 = 0, t1 = 1;
    const double dx = b.x - a.x, dy = b.y - a.y;
    for (const auto& [p, q] : {std::pair(-dx, a.x - r.x0), std::pair(dx, r.x1 - a.x),
                               std::pair(-dy, a.y - r.y0), std::pair(dy, r.y1 - a.y)}) {
        if (p == 0) {
            if (q < 0) return std::nullopt;
        } else if (p < 0) {
            t0 = std::max(t0, q / p);
        } else {
            t1 = std::min(t1, q / p);
        }
    }
    if (!(t0 <= t1)) return std::nullopt;
    out.push_back({float(a.x + t0 * dx), float(a.y + t0 * dy), float(a.x + t1 * dx),
                   float(a.y + t1 * dy)});
    return std::pair(t0, t1);
}

// ---------------------------------------------------------------- sampled curves

struct SamplerOptions {
    int maxDepth;
    int minCullDepth; // how finely to look before trusting that a piece is off screen
    int budget;       // evaluations; bounds the cost of curves that are noise at this zoom
};

// Draws a curve given as a function from a number to a position in pixels,
// starting from evenly spaced samples and adding more where they're needed.
template <class Eval>
class CurveSampler {
public:
    CurveSampler(Eval eval, const Rect& bounds, SamplerOptions options, Geometry& out,
                 bool keepParameters)
        : eval_(std::move(eval)), bounds_(bounds), options_(options), budget_(options.budget),
          out_(out), keepParameters_(keepParameters) {}

    void run(const std::vector<double>& u, const std::vector<Vec>& p) {
        // Most intervals are straight at pixel scale; only look closer at the rest.
        auto bent = [&](std::size_t i) {
            if (i == 0 || i + 1 >= p.size()) return false;
            return !(std::hypot(p[i - 1].x - 2 * p[i].x + p[i + 1].x,
                                p[i - 1].y - 2 * p[i].y + p[i + 1].y) < 0.5);
        };
        for (std::size_t i = 0; i + 1 < p.size(); ++i) {
            const bool ok0 = p[i].finite(), ok1 = p[i + 1].finite();
            if (!ok0 && !ok1) continue;
            if (!ok0 || !ok1 || bent(i) || bent(i + 1)) refine(u[i], p[i], u[i + 1], p[i + 1], 0);
            else line(u[i], p[i], u[i + 1], p[i + 1]);
        }
    }

private:
    Vec eval(double u) {
        --budget_;
        return eval_(u);
    }
    void line(double u0, Vec p0, double u1, Vec p1) {
        const auto part = addClipped(out_.segments, bounds_, p0, p1);
        if (part && keepParameters_)
            out_.parameters.emplace_back(u0 + part->first * (u1 - u0),
                                         u0 + part->second * (u1 - u0));
    }

    bool offscreenTogether(Vec a, Vec b) const {
        return (a.x < bounds_.x0 && b.x < bounds_.x0) || (a.x > bounds_.x1 && b.x > bounds_.x1) ||
               (a.y < bounds_.y0 && b.y < bounds_.y0) || (a.y > bounds_.y1 && b.y > bounds_.y1);
    }

    void refine(double u0, Vec p0, double u1, Vec p1, int depth) {
        const bool ok0 = p0.finite(), ok1 = p1.finite();
        if (!ok0 && !ok1) return;
        if (!ok0 || !ok1) return domainEdge(u0, p0, u1, p1);
        if (depth >= options_.minCullDepth && offscreenTogether(p0, p1)) return;
        if (depth == options_.maxDepth || budget_ <= 0) return jumpOrLine(u0, p0, u1, p1);
        const double um = 0.5 * (u0 + u1);
        const Vec pm = eval(um);
        // The first levels always split, since one midpoint can agree by chance.
        if (depth >= 2 && distance(pm, middle(p0, p1)) < 0.1) {
            line(u0, p0, um, pm);
            line(um, pm, u1, p1);
            return;
        }
        refine(u0, p0, um, pm, depth + 1);
        refine(um, pm, u1, p1, depth + 1);
    }

    // The curve is defined at only one end, e.g. sqrt(x) near 0: find where it stops.
    void domainEdge(double u0, Vec p0, double u1, Vec p1) {
        const bool leftOk = p0.finite();
        double good = leftOk ? u0 : u1, bad = leftOk ? u1 : u0;
        Vec last = leftOk ? p0 : p1;
        for (int i = 0; i < 30; ++i) {
            const double um = 0.5 * (good + bad);
            const Vec pm = eval(um);
            if (pm.finite()) {
                line(good, last, um, pm);
                good = um;
                last = pm;
            } else {
                bad = um;
            }
        }
    }

    // Still not straight at the finest level: either steep or discontinuous. Home
    // in on the biggest change; across a jump or pole it doesn't shrink.
    void jumpOrLine(double u0, Vec p0, double u1, Vec p1) {
        const double change = distance(p0, p1);
        if (change < 1 || budget_ <= 0) return line(u0, p0, u1, p1);
        double a = u0, b = u1;
        Vec pa = p0, pb = p1;
        for (int i = 0; i < 30; ++i) {
            const double um = 0.5 * (a + b);
            const Vec pm = eval(um);
            if (!pm.finite()) break;
            if (distance(pm, pa) > distance(pb, pm)) {
                b = um;
                pb = pm;
            } else {
                a = um;
                pa = pm;
            }
            if (distance(pa, pb) < 0.4 * change) return line(u0, p0, u1, p1);
        }
        line(u0, p0, a, pa);
        line(b, pb, u1, p1);
    }

    Eval eval_;
    Rect bounds_;
    SamplerOptions options_;
    int budget_;
    Geometry& out_;
    bool keepParameters_;
};

// y = f(x), or x = f(y) if `swapped`.
void plotFunction(const Program& f, bool swapped, Geometry& g, const Rect& bounds, int detail) {
    const double lo = std::floor(swapped ? bounds.y0 : bounds.x0);
    const double hi = std::ceil(swapped ? bounds.y1 : bounds.x1);
    auto position = [&](double u, double value) {
        return swapped ? Vec{g.pixelX(value), u} : Vec{u, g.pixelY(value)};
    };
    auto input = [&](double u) { return swapped ? g.worldY(u) : g.worldX(u); };
    const std::size_t n = static_cast<std::size_t>(hi - lo) + 1;
    std::vector<double> u(n), in(n), values(n);
    std::vector<Vec> p(n);
    for (std::size_t i = 0; i < n; ++i) {
        u[i] = lo + double(i);
        in[i] = input(u[i]);
    }
    f.eval(in.data(), in.data(), values.data(), n);
    for (std::size_t i = 0; i < n; ++i) p[i] = position(u[i], values[i]);
    CurveSampler(
        [&](double at) {
            const double world = input(at);
            return position(at, f(world, world));
        },
        bounds, {7, 0, 300000 * detail * detail}, g, false)
        .run(u, p);
}

// Many curves repeat, like r = cos(3θ) after half a turn. Drawing them once saves
// time, and keeps dashes from landing in each other's gaps. Returns the shortened end.
double withoutRepeats(const Parametric& c) {
    constexpr int kSamples = 64;
    const int halfTurns = int(std::min(200.0, (c.to - c.from) / c.halfTurn));
    std::vector<double> t(kSamples), x(kSamples), y(kSamples), x2(kSamples), y2(kSamples);
    for (int k = 1; k < halfTurns; ++k) {
        const double period = k * c.halfTurn, rest = c.to - c.from - period;
        auto sample = [&](double offset, std::vector<double>& xs, std::vector<double>& ys) {
            for (int i = 0; i < kSamples; ++i)
                t[i] = c.from + offset + rest * (i + 0.37) / kSamples;
            c.x.eval(t.data(), t.data(), xs.data(), kSamples);
            c.y.eval(t.data(), t.data(), ys.data(), kSamples);
        };
        sample(0, x, y);
        sample(period, x2, y2);
        bool same = true;
        for (int i = 0; i < kSamples && same; ++i) {
            const double tolerance = 1e-9 * (1 + std::fabs(x[i]) + std::fabs(y[i]));
            same = std::isnan(x[i]) ? std::isnan(x2[i])
                                    : std::fabs(x[i] - x2[i]) + std::fabs(y[i] - y2[i]) < tolerance;
        }
        if (same) return c.from + period;
    }
    return c.to;
}

void plotParametric(const Parametric& c, Geometry& g, const Rect& bounds, int detail) {
    const double to = withoutRepeats(c);
    // Not a round number, so samples don't fall in step with periodic curves.
    const std::size_t n = std::size_t(std::clamp((to - c.from) * 10, 1021.0, 20011.0)) + 1;
    auto position = [&](double x, double y) {
        return Vec{g.pixelX(x), g.pixelY(y)};
    };
    std::vector<double> t(n), x(n), y(n);
    std::vector<Vec> p(n);
    for (std::size_t i = 0; i < n; ++i)
        t[i] = i + 1 == n ? to : c.from + (to - c.from) * double(i) / double(n - 1);
    c.x.eval(t.data(), t.data(), x.data(), n);
    c.y.eval(t.data(), t.data(), y.data(), n);
    for (std::size_t i = 0; i < n; ++i) p[i] = position(x[i], y[i]);
    CurveSampler([&](double at) { return position(c.x(at, at), c.y(at, at)); }, bounds,
                 {12, 3, 200000 * detail * detail}, g, true)
        .run(t, p);
}

// ---------------------------------------------------------------- marching squares

// Pixels, to be divided by the detail. The result has to fit into 64 a whole number of times,
// because plot() moves the origin in steps of 64.
constexpr double kCell = 4;

// Part of a grid edge with a change of sign between its ends.
struct Edge {
    Vec a, b;
    double fa, fb;
};

struct Cell {
    double x, y;    // lower left corner in pixels
    double size;
    bool inside[4]; // corners, counterclockwise from the lower left: f >= 0
    int hit[4];     // crossed edges, where edge k joins corners k and k + 1, or -1
};

// Evaluates f over the view and calls visit(cell) for each cell, row by row, then
// endRow() after each row. Crossings are left at whole edges, to be located later.
template <class Visit, class EndRow>
std::vector<Edge> march(const Program& f, const Geometry& g, const Rect& bounds, double cell,
                        Visit visit, EndRow endRow) {
    // The odd offset keeps lines like x = 0 from running exactly along the grid.
    const double startX = bounds.x0 - 0.382 * cell, startY = bounds.y0 - 0.417 * cell;
    const int nx = int((bounds.x1 - startX) / cell) + 2;
    const int ny = int((bounds.y1 - startY) / cell) + 2;

    std::vector<double> px(nx), worldX(nx), worldY(nx), row(nx), next(nx);
    for (int i = 0; i < nx; ++i) {
        px[i] = startX + i * cell;
        worldX[i] = g.worldX(px[i]);
    }
    auto evalRow = [&](int j, std::vector<double>& out) {
        std::fill(worldY.begin(), worldY.end(), g.worldY(startY + j * cell));
        f.eval(worldX.data(), worldY.data(), out.data(), nx);
    };

    std::vector<Edge> edges;
    std::vector<int> below(nx, -1), above(nx, -1);
    auto crossing = [&](Vec a, double fa, Vec b, double fb) {
        if ((fa >= 0) == (fb >= 0) || !std::isfinite(fa) || !std::isfinite(fb)) return -1;
        edges.push_back({a, b, fa, fb});
        return int(edges.size()) - 1;
    };

    evalRow(0, row);
    for (int i = 0; i + 1 < nx; ++i)
        below[i] = crossing({px[i], startY}, row[i], {px[i + 1], startY}, row[i + 1]);
    for (int j = 0; j + 1 < ny; ++j) {
        const double y0 = startY + j * cell, y1 = y0 + cell;
        evalRow(j + 1, next);
        for (int i = 0; i + 1 < nx; ++i)
            above[i] = crossing({px[i], y1}, next[i], {px[i + 1], y1}, next[i + 1]);
        int left = crossing({px[0], y0}, row[0], {px[0], y1}, next[0]);
        for (int i = 0; i + 1 < nx; ++i) {
            const int right =
                crossing({px[i + 1], y0}, row[i + 1], {px[i + 1], y1}, next[i + 1]);
            visit(Cell{px[i], y0, cell,
                       {row[i] >= 0, row[i + 1] >= 0, next[i + 1] >= 0, next[i] >= 0},
                       {below[i], right, above[i], left}});
            left = right;
        }
        endRow();
        std::swap(row, next);
        std::swap(below, above);
    }
    return edges;
}

// Whether f >= 0 in the middle of a cell. When opposite corners agree, this tells
// which of them are connected.
bool insideCenter(const Program& f, const Geometry& g, const Cell& c) {
    return f(g.worldX(c.x + c.size / 2), g.worldY(c.y + c.size / 2)) >= 0;
}

// Narrows each edge down to where the sign changes.
void locate(const Program& f, const Geometry& g, std::vector<Edge>& edges) {
    const std::size_t n = edges.size();
    std::vector<double> x(n), y(n), value(n);
    for (int pass = 0; pass < 8; ++pass) {
        for (std::size_t i = 0; i < n; ++i) {
            const Vec m = middle(edges[i].a, edges[i].b);
            x[i] = g.worldX(m.x);
            y[i] = g.worldY(m.y);
        }
        f.eval(x.data(), y.data(), value.data(), n);
        for (std::size_t i = 0; i < n; ++i) {
            Edge& e = edges[i];
            const Vec m = middle(e.a, e.b);
            if ((value[i] >= 0) == (e.fa >= 0)) {
                e.a = m;
                e.fa = value[i];
            } else {
                e.b = m;
                e.fb = value[i];
            }
        }
    }
}

// f(x, y) = 0, drawn where domain >= 0.
void plotImplicit(const Program& f, const std::optional<Program>& domain, Geometry& g,
                  const Rect& bounds, int detail) {
    std::vector<std::pair<int, int>> links;
    auto edges = march(
        f, g, bounds, kCell / detail,
        [&](const Cell& c) {
            int hit[4], count = 0;
            for (int e : c.hit)
                if (e >= 0) hit[count++] = e;
            if (count == 2) {
                links.emplace_back(hit[0], hit[1]);
            } else if (count == 4) {
                const bool joined = insideCenter(f, g, c) == c.inside[0];
                links.emplace_back(hit[joined ? 0 : 3], hit[joined ? 1 : 0]);
                links.emplace_back(hit[joined ? 2 : 1], hit[joined ? 3 : 2]);
            }
        },
        [] {});

    const std::size_t n = edges.size();
    std::vector<double> jump(n);
    for (std::size_t i = 0; i < n; ++i) jump[i] = std::fabs(edges[i].fb - edges[i].fa);
    locate(f, g, edges);
    std::vector<Vec> at(n);
    for (std::size_t i = 0; i < n; ++i) {
        const Edge& e = edges[i];
        // Closing in on a real zero shrinks the difference. A sign change across
        // a pole or jump isn't a solution.
        const bool zero = std::fabs(e.fb - e.fa) <= 0.5 * jump[i];
        const double t = e.fb == e.fa ? 0.5 : e.fa / (e.fa - e.fb);
        at[i] = zero ? Vec{e.a.x + t * (e.b.x - e.a.x), e.a.y + t * (e.b.y - e.a.y)}
                     : Vec{kNaN, kNaN};
    }

    auto allowedAt = [&](Vec p) {
        return (*domain)(g.worldX(p.x), g.worldY(p.y)) >= 0;
    };
    std::vector<char> allowed(n, true);
    if (domain)
        for (std::size_t i = 0; i < n; ++i) allowed[i] = at[i].finite() && allowedAt(at[i]);

    // Join the links into continuous curves. An edge borders two cells, so it has
    // at most two neighbors.
    std::vector<std::array<int, 2>> neighbors(n, {-1, -1});
    for (const auto& [a, b] : links) {
        if (!at[a].finite() || !at[b].finite()) continue;
        neighbors[a][neighbors[a][0] >= 0] = b;
        neighbors[b][neighbors[b][0] >= 0] = a;
    }
    auto emit = [&](int i, int j) {
        Vec a = at[i], b = at[j];
        if (!allowed[i] && !allowed[j]) return;
        if (allowed[i] != allowed[j]) {
            // Cut the segment where the domain ends.
            Vec in = allowed[i] ? a : b, out = allowed[i] ? b : a;
            for (int pass = 0; pass < 10; ++pass) {
                const Vec m = middle(in, out);
                (allowedAt(m) ? in : out) = m;
            }
            (allowed[i] ? b : a) = in;
        }
        g.segments.push_back({float(a.x), float(a.y), float(b.x), float(b.y)});
    };
    std::vector<char> visited(n);
    auto follow = [&](int first) {
        int current = first, length = 0;
        for (;;) {
            visited[current] = true;
            int next = -1;
            for (int candidate : neighbors[current])
                if (candidate >= 0 && !visited[candidate]) next = candidate;
            if (next < 0) break;
            emit(current, next);
            current = next;
            ++length;
        }
        const bool closed = neighbors[current][0] == first || neighbors[current][1] == first;
        if (length > 1 && closed) emit(current, first);
    };
    // Open curves from one of their ends first; what remains are loops.
    for (std::size_t i = 0; i < n; ++i)
        if (!visited[i] && neighbors[i][0] >= 0 && neighbors[i][1] < 0) follow(int(i));
    for (std::size_t i = 0; i < n; ++i)
        if (!visited[i] && neighbors[i][0] >= 0) follow(int(i));
}

// Fills the area where f >= 0. f must be defined everywhere.
void plotRegion(const Program& f, Geometry& g, const Rect& bounds, int detail) {
    std::vector<std::pair<std::size_t, int>> onEdges; // vertices still to be placed
    auto addCorner = [&](double x, double y) { g.triangles.push_back({float(x), float(y)}); };

    // Neighboring full cells become a single rectangle.
    double runStart = 0, runEnd = 0, runY = 0, runTop = 0;
    bool running = false;
    auto endRun = [&] {
        if (!std::exchange(running, false)) return;
        addCorner(runStart, runY), addCorner(runEnd, runY), addCorner(runEnd, runTop);
        addCorner(runStart, runY), addCorner(runEnd, runTop), addCorner(runStart, runTop);
    };

    auto edges = march(
        f, g, bounds, kCell / detail,
        [&](const Cell& c) {
            const int count = c.inside[0] + c.inside[1] + c.inside[2] + c.inside[3];
            if (count == 4) {
                if (!running) runStart = c.x, runY = c.y, runTop = c.y + c.size, running = true;
                runEnd = c.x + c.size;
                return;
            }
            endRun();
            if (count == 0) return;
            const Vec corners[4] = {{c.x, c.y}, {c.x + c.size, c.y}, {c.x + c.size, c.y + c.size},
                                    {c.x, c.y + c.size}};
            struct Item {
                Vec corner;
                int edge;
            };
            auto add = [&](const Item& item) {
                if (item.edge >= 0) onEdges.emplace_back(g.triangles.size(), item.edge);
                addCorner(item.corner.x, item.corner.y);
            };
            if (count == 2 && c.inside[0] == c.inside[2] && !insideCenter(f, g, c)) {
                for (int k : {0, 1, 2, 3}) {
                    if (!c.inside[k]) continue;
                    add({corners[k], -1}), add({{}, c.hit[k]}), add({{}, c.hit[(k + 3) % 4]});
                }
                return;
            }
            Item polygon[8];
            int size = 0;
            for (int k = 0; k < 4; ++k) {
                if (c.inside[k]) polygon[size++] = {corners[k], -1};
                if (c.hit[k] >= 0) polygon[size++] = {{}, c.hit[k]};
            }
            for (int k = 1; k + 1 < size; ++k) add(polygon[0]), add(polygon[k]), add(polygon[k + 1]);
        },
        endRun);

    locate(f, g, edges);
    for (const auto& [vertex, edge] : onEdges) {
        const Vec p = middle(edges[edge].a, edges[edge].b);
        g.triangles[vertex] = {float(p.x), float(p.y)};
    }
}

} // namespace

void measureRuns(std::vector<Segment>& segments) {
    for (std::size_t i = 1; i < segments.size(); ++i) {
        const Segment& p = segments[i - 1];
        Segment& s = segments[i];
        if (s.ax == p.bx && s.ay == p.by) s.start = p.start + std::hypot(p.bx - p.ax, p.by - p.ay);
    }
}

Geometry plot(const Curve& curve, const View& view, int detail) {
    Geometry g;
    g.unitsX = view.unitsX;
    g.unitsY = view.unitsY;
    g.logX = view.logX;
    g.logY = view.logY;
    // Sampling at fixed world positions stops curves from shimmering while panning.
    const double snapX = 64 * view.unitsX, snapY = 64 * view.unitsY;
    g.originX = std::round(view.cx / snapX) * snapX;
    g.originY = std::round(view.cy / snapY) * snapY;
    const double cx = (view.cx - g.originX) / view.unitsX;
    const double cy = (view.cy - g.originY) / view.unitsY;
    const double hw = view.width * (0.5 + kOverscan), hh = view.height * (0.5 + kOverscan);
    // Whole cells, so the implicit grid lands on the same positions too.
    auto down = [](double v) { return std::floor(v / kCell) * kCell; };
    const Rect bounds{down(cx - hw), down(cy - hh), cx + hw, cy + hh};

    for (const Program& region : curve.regions) plotRegion(region, g, bounds, detail);
    for (const Boundary& b : curve.boundaries) {
        const std::size_t first = g.segments.size();
        if (b.type == Boundary::Implicit) plotImplicit(b.function, b.domain, g, bounds, detail);
        else plotFunction(b.function, b.type == Boundary::XofY, g, bounds, detail);
        for (std::size_t i = first; i < g.segments.size(); ++i) g.segments[i].dashed = b.strict;
        g.ends.push_back(g.segments.size());
    }
    for (const Parametric& p : curve.parametric) {
        plotParametric(p, g, bounds, detail);
        g.ends.push_back(g.segments.size());
    }
    measureRuns(g.segments);
    return g;
}

bool covers(const View& plotted, const View& view) {
    const double margin = kOverscan * 0.6;
    // Zooming in and out again can leave rounding errors.
    auto same = [](double a, double b) { return std::fabs(a - b) <= 1e-9 * b; };
    return same(plotted.unitsX, view.unitsX) && same(plotted.unitsY, view.unitsY) &&
           plotted.width == view.width && plotted.height == view.height &&
           plotted.logX == view.logX && plotted.logY == view.logY &&
           std::fabs(plotted.cx - view.cx) < margin * view.width * view.unitsX &&
           std::fabs(plotted.cy - view.cy) < margin * view.height * view.unitsY;
}

std::optional<NearestPoint> nearestOnLine(const Geometry& g, double x, double y, double pixels) {
    const float px = float(g.pixelX(x)), py = float(g.pixelY(y));
    float best = float(pixels * pixels), along = 0;
    const Segment* nearest = nullptr;
    for (const Segment& s : g.segments) {
        const float dx = s.bx - s.ax, dy = s.by - s.ay, length = dx * dx + dy * dy;
        const float t =
            length > 0 ? std::clamp(((px - s.ax) * dx + (py - s.ay) * dy) / length, 0.f, 1.f) : 0;
        const float nx = s.ax + t * dx, ny = s.ay + t * dy;
        const float d = (nx - px) * (nx - px) + (ny - py) * (ny - py);
        if (d < best) best = d, along = t, nearest = &s;
    }
    if (!nearest) return std::nullopt;
    const float dx = nearest->bx - nearest->ax, dy = nearest->by - nearest->ay;
    NearestPoint p{g.worldX(nearest->ax + along * dx), g.worldY(nearest->ay + along * dy)};
    if (!g.parameters.empty()) {
        const auto [from, to] = g.parameters[std::size_t(nearest - g.segments.data())];
        p.t = from + along * (to - from);
        p.tUnits = std::fabs(to - from) / std::max(0.001f, std::hypot(dx, dy));
    }
    return p;
}

} // namespace desmic
