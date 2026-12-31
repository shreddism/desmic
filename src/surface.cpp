#include "surface.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <numbers>
#include <utility>
#include <vector>

#include "parallel.h"
#include "ranges.h"

namespace desmic {
namespace {

constexpr double kHalf = kSpacePixels / 2; // from the center of the cube to its sides
constexpr std::size_t kBlock = 256;        // values that programs work on at a time
constexpr int kCells = 96;                 // along each axis, for a detail of 1
constexpr int kBisections = 24;

struct Vec {
    double x = kNaN, y = kNaN, z = kNaN;
    bool finite() const { return std::isfinite(x) && std::isfinite(y) && std::isfinite(z); }
    double operator[](int i) const { return i == 0 ? x : i == 1 ? y : z; }
};
Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec operator*(Vec a, double s) { return {a.x * s, a.y * s, a.z * s}; }
double dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
double length(Vec a) { return std::sqrt(dot(a, a)); }
Vec cross(Vec a, Vec b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
// Zero if there's no direction.
Vec normalized(Vec a) {
    const double size = length(a);
    return size > 0 && std::isfinite(size) ? a * (1 / size) : Vec{0, 0, 0};
}

bool isInside(Vec p) {
    constexpr double kMost = kHalf * (1 + 1e-9);
    return std::fabs(p.x) <= kMost && std::fabs(p.y) <= kMost && std::fabs(p.z) <= kMost;
}

Mesh::Vertex vertex(Vec p, Vec normal) {
    auto packed = [](double v) { return std::int16_t(std::lround(v * 32767)); };
    return {float(p.x), float(p.y), float(p.z), packed(normal.x), packed(normal.y), packed(normal.z)};
}

// Between pixels and the coordinates that expressions use.
struct Frame {
    double center[3], units[3];
    explicit Frame(const View& v) : center{v.cx, v.cy, v.cz}, units{v.unitsX, v.unitsY, v.unitsZ} {}
    double world(int axis, double pixel) const { return center[axis] + pixel * units[axis]; }
    double pixel(int axis, double world) const { return (world - center[axis]) / units[axis]; }
    Vec pixels(double x, double y, double z) const { return {pixel(0, x), pixel(1, y), pixel(2, z)}; }
};

// ---------------------------------------------------------------- surfaces with two parameters

// eval(u, v, p, n) puts the positions for n parameters into p. What's undefined isn't finite.
using GridEval = std::function<void(const double*, const double*, Vec*, std::size_t)>;

// Divides the parameters into a grid. Where the surface ends, or leaves the cube, or jumps, the edges
// of the grid are cut exactly there.
class GridMesher {
public:
    GridMesher(const GridEval& eval, const double (&from)[2], const double (&to)[2], Mesh& out)
        : eval_(eval), from_{from[0], from[1]}, to_{to[0], to[1]}, out_(out) {}

    // Uses more than `cells` along each side if the surface has too many bends for that.
    void run(int cells, int most) {
        sample(cells);
        while (2 * n_ <= most && isCoarse() && !stopped()) sample(2 * n_);
        if (std::none_of(inside_.begin(), inside_.end(), [](char i) { return i; })) return;
        findCuts();
        locateCuts();
        if (stopped()) return;
        addVertices();
        addCutVertices();
        addTriangles();
    }

private:
    // Where an edge of the grid is cut, coming from either end. A side that isn't there has no vertex.
    struct Cut {
        std::size_t a, b; // ends
        bool jump;        // both ends are inside
        double ua, va, ub, vb;
        Vec pa, pb;
        double gap = 0; // at first
        int vertexA = -1, vertexB = -1;
    };
    static constexpr double kJump = 40; // pixels; smaller ones look like something steep

    std::size_t at(int i, int j) const { return std::size_t(j) * std::size_t(n_ + 1) + std::size_t(i); }
    double u(int i) const { return from_[0] + (to_[0] - from_[0]) * i / n_; }
    double v(int j) const { return from_[1] + (to_[1] - from_[1]) * j / n_; }

    void evaluate(const std::vector<double>& u, const std::vector<double>& v, std::vector<Vec>& p) {
        p.resize(u.size());
        parallelFor((u.size() + kBlock - 1) / kBlock, [&](std::size_t k) {
            const std::size_t first = k * kBlock;
            eval_(&u[first], &v[first], &p[first], std::min(kBlock, u.size() - first));
        });
    }

    void sample(int cells) {
        n_ = cells;
        std::vector<double> us, vs;
        us.reserve(at(0, n_ + 1)), vs.reserve(at(0, n_ + 1));
        for (int j = 0; j <= n_; ++j)
            for (int i = 0; i <= n_; ++i) us.push_back(u(i)), vs.push_back(v(j));
        evaluate(us, vs, p_);
        inside_.resize(p_.size());
        for (std::size_t k = 0; k < p_.size(); ++k) inside_[k] = isInside(p_[k]);
    }

    // Whether more than a few places are visibly off from what triangles show.
    bool isCoarse() const {
        std::size_t bent = 0;
        auto check = [&](std::size_t a, std::size_t b, std::size_t c) {
            if (!inside_[a] || !inside_[b] || !inside_[c]) return;
            // A jump doesn't get any better.
            const double before = length(p_[b] - p_[a]), after = length(p_[c] - p_[b]);
            if (std::max(before, after) > kJump && std::max(before, after) > 5 * std::min(before, after))
                return;
            const Vec bend = p_[a] + p_[c] - p_[b] * 2, along = p_[c] - p_[a];
            const double square = dot(along, along);
            const Vec across = square > 0 ? bend - along * (dot(bend, along) / square) : bend;
            bent += length(across) > 8 * 0.4;
        };
        for (int j = 0; j <= n_; ++j)
            for (int i = 0; i <= n_; ++i) {
                if (i > 0 && i < n_) check(at(i - 1, j), at(i, j), at(i + 1, j));
                if (j > 0 && j < n_) check(at(i, j - 1), at(i, j), at(i, j + 1));
            }
        return bent > p_.size() / 60;
    }

    // Each point has the edges to its right, above it, and to both.
    static constexpr int kSteps[3][2] = {{1, 0}, {0, 1}, {1, 1}};
    void findCuts() {
        cutAt_.assign(3 * p_.size(), -1);
        for (int j = 0; j <= n_; ++j)
            for (int i = 0; i <= n_; ++i)
                for (int k = 0; k < 3; ++k) {
                    const int i2 = i + kSteps[k][0], j2 = j + kSteps[k][1];
                    if (i2 > n_ || j2 > n_) continue;
                    const std::size_t a = at(i, j), b = at(i2, j2);
                    if (!inside_[a] && !inside_[b]) continue;
                    const bool jump = inside_[a] && inside_[b];
                    double gap = 0;
                    if (jump && (gap = length(p_[a] - p_[b])) < kJump) continue;
                    cutAt_[3 * a + std::size_t(k)] = int(cuts_.size());
                    cuts_.push_back({a, b, jump, u(i), v(j), u(i2), v(j2), p_[a], p_[b], gap});
                }
    }

    void locateCuts() {
        std::vector<double> us, vs;
        std::vector<Vec> p;
        std::vector<std::size_t> active(cuts_.size());
        for (std::size_t k = 0; k < active.size(); ++k) active[k] = k;
        for (int round = 0; round < kBisections && !active.empty() && !stopped(); ++round) {
            us.clear(), vs.clear();
            for (const std::size_t k : active) {
                us.push_back((cuts_[k].ua + cuts_[k].ub) / 2);
                vs.push_back((cuts_[k].va + cuts_[k].vb) / 2);
            }
            evaluate(us, vs, p);
            std::size_t left = 0;
            for (std::size_t i = 0; i < active.size(); ++i) {
                Cut& c = cuts_[active[i]];
                const bool in = isInside(p[i]);
                bool replaceA;
                if (!c.jump) replaceA = in == bool(inside_[c.a]);
                else if (!in) { // there's a gap, and either side of it will do
                    c.gap = 0;
                    continue;
                } else replaceA = length(p[i] - c.pa) < length(p[i] - c.pb);
                if (replaceA) c.ua = us[i], c.va = vs[i], c.pa = p[i];
                else c.ub = us[i], c.vb = vs[i], c.pb = p[i];
                // It's only steep if the difference gets smaller along with the distance.
                if (c.jump && length(c.pa - c.pb) < 0.2 * c.gap) {
                    c.gap = 0;
                    continue;
                }
                active[left++] = active[i];
            }
            active.resize(left);
        }
        for (int& k : cutAt_)
            if (k >= 0 && cuts_[std::size_t(k)].jump && cuts_[std::size_t(k)].gap == 0) k = -1;
    }

    const Cut* cutBetween(int i, int j, int k) const {
        const int found = cutAt_[3 * at(i, j) + std::size_t(k)];
        return found < 0 ? nullptr : &cuts_[std::size_t(found)];
    }

    // From the difference to the neighbors on both sides, if they belong together.
    Vec slope(int i, int j, int k) const {
        const std::size_t here = at(i, j);
        Vec from = p_[here], to = from;
        constexpr double kFar = 4 * kHalf;
        auto usable = [&](std::size_t other) {
            return p_[other].finite() && length(p_[other] - p_[here]) < kFar;
        };
        auto isJump = [](const Cut* c) { return c && c->jump; };
        const int di = kSteps[k][0], dj = kSteps[k][1];
        if (i >= di && j >= dj && usable(at(i - di, j - dj)) && !isJump(cutBetween(i - di, j - dj, k)))
            from = p_[at(i - di, j - dj)];
        if (i + di <= n_ && j + dj <= n_ && usable(at(i + di, j + dj)) && !isJump(cutBetween(i, j, k)))
            to = p_[at(i + di, j + dj)];
        return to - from;
    }

    void addVertices() {
        ids_.assign(p_.size(), -1);
        normals_.assign(p_.size(), Vec{0, 0, 0});
        parallelFor(std::size_t(n_ + 1), [&](std::size_t row) {
            for (int i = 0, j = int(row); i <= n_; ++i)
                if (inside_[at(i, j)]) normals_[at(i, j)] = normalized(cross(slope(i, j, 0), slope(i, j, 1)));
        });
        for (int j = 0; j <= n_; ++j)
            for (int i = 0; i <= n_; ++i) {
                const std::size_t k = at(i, j);
                if (!inside_[k]) continue;
                // At the poles of a sphere, all of one side is the same place.
                for (const auto& [di, dj] : {std::pair(0, 1), {0, -1}, {1, 0}, {-1, 0}}) {
                    if (dot(normals_[k], normals_[k]) > 0) break;
                    if (i + di >= 0 && i + di <= n_ && j + dj >= 0 && j + dj <= n_)
                        normals_[k] = normals_[at(i + di, j + dj)];
                }
                ids_[k] = int(out_.vertices.size());
                out_.vertices.push_back(vertex(p_[k], normals_[k]));
            }
    }

    void addCutVertices() {
        struct Side {
            Cut* cut;
            bool isA;
        };
        std::vector<Side> sides;
        std::vector<double> us, vs;
        const double du = (to_[0] - from_[0]) / n_ / 64, dv = (to_[1] - from_[1]) / n_ / 64;
        for (Cut& c : cuts_) {
            if (c.jump && c.gap == 0) continue;
            for (const bool isA : {true, false}) {
                if (!inside_[isA ? c.a : c.b]) continue;
                sides.push_back({&c, isA});
                for (const auto& [i, j] : {std::pair(-1, 0), {1, 0}, {0, -1}, {0, 1}}) {
                    us.push_back(std::clamp((isA ? c.ua : c.ub) + i * du, from_[0], to_[0]));
                    vs.push_back(std::clamp((isA ? c.va : c.vb) + j * dv, from_[1], to_[1]));
                }
            }
        }
        std::vector<Vec> p;
        evaluate(us, vs, p);
        for (std::size_t s = 0; s < sides.size(); ++s) {
            Cut& c = *sides[s].cut;
            const Vec here = sides[s].isA ? c.pa : c.pb;
            auto difference = [&](Vec before, Vec after) {
                // Whichever is on the same side of the cut
                const double a = before.finite() ? length(here - before) : kNaN;
                const double b = after.finite() ? length(after - here) : kNaN;
                const bool useA = a > 0 && !(b > 0 && b < a / 4), useB = b > 0 && !(a > 0 && a < b / 4);
                return (useB ? after : here) - (useA ? before : here);
            };
            Vec normal = normalized(cross(difference(p[4 * s], p[4 * s + 1]),
                                          difference(p[4 * s + 2], p[4 * s + 3])));
            if (!(dot(normal, normal) > 0)) normal = normals_[sides[s].isA ? c.a : c.b];
            // The one next to it should face the same way, as the colors between them are mixed.
            if (dot(normal, normals_[sides[s].isA ? c.a : c.b]) < 0) normal = normal * -1;
            (sides[s].isA ? c.vertexA : c.vertexB) = int(out_.vertices.size());
            out_.vertices.push_back(vertex(here, normal));
        }
    }

    void addTriangles() {
        for (int j = 0; j < n_; ++j)
            for (int i = 0; i < n_; ++i) {
                const std::size_t a = at(i, j), b = at(i + 1, j), c = at(i + 1, j + 1), d = at(i, j + 1);
                add({a, b, c}, {cutBetween(i, j, 0), cutBetween(i + 1, j, 1), cutBetween(i, j, 2)});
                add({a, c, d}, {cutBetween(i, j, 2), cutBetween(i, j + 1, 0), cutBetween(i, j, 1)});
            }
    }

    void put(int a, int b, int c) {
        if (a < 0 || b < 0 || c < 0) return;
        for (const int id : {a, b, c}) out_.triangles.push_back(std::uint32_t(id));
    }

    // Each cut is on the edge from that corner to the next one.
    void add(const std::array<std::size_t, 3>& corners, const std::array<const Cut*, 3>& cuts) {
        const int count = int(!!cuts[0]) + int(!!cuts[1]) + int(!!cuts[2]);
        auto id = [&](std::size_t k) { return ids_[corners[k % 3]]; };
        if (count == 0) return put(id(0), id(1), id(2));
        // The end of a jump, which leaves a hole that's too small to see
        if (count == 1) return;
        // On the side of that corner
        auto onEdge = [&](std::size_t edge, std::size_t corner) {
            const Cut& c = *cuts[edge % 3];
            return corners[corner % 3] == c.a ? c.vertexA : c.vertexB;
        };
        for (std::size_t k = 0; k < 3; ++k) {
            if (!cuts[k] || !cuts[(k + 2) % 3]) continue;
            put(id(k), onEdge(k, k), onEdge(k + 2, k));
            if (count == 3) continue;
            const int p = onEdge(k, k + 1), q = onEdge(k + 2, k + 2);
            put(p, id(k + 1), id(k + 2));
            put(p, id(k + 2), q);
        }
    }

    const GridEval& eval_;
    double from_[2], to_[2];
    Mesh& out_;
    int n_ = 0;
    std::vector<Vec> p_, normals_;
    std::vector<char> inside_;
    std::vector<int> cutAt_, ids_;
    std::vector<Cut> cuts_;
};

int cellsFor(double detail) { return std::max(8, int(std::lround(kCells * detail / 8)) * 8); }

void plotHeight(const Surface& s, const Frame& f, double detail, Mesh& out) {
    const int across = (s.axis + 1) % 3, up = (s.axis + 2) % 3;
    const GridEval eval = [&](const double* u, const double* v, Vec* p, std::size_t n) {
        double a[kBlock], b[kBlock], value[kBlock];
        for (std::size_t i = 0; i < n; ++i) a[i] = f.world(across, u[i]), b[i] = f.world(up, v[i]);
        const double* inputs[3] = {};
        inputs[across] = a, inputs[up] = b, inputs[s.axis] = a; // which it doesn't use
        s.x.evalInputs(inputs, value, n);
        for (std::size_t i = 0; i < n; ++i) {
            double at[3];
            at[across] = u[i], at[up] = v[i], at[s.axis] = f.pixel(s.axis, value[i]);
            p[i] = {at[0], at[1], at[2]};
        }
    };
    const double from[2] = {-kHalf, -kHalf}, to[2] = {kHalf, kHalf};
    const int cells = cellsFor(detail);
    GridMesher(eval, from, to, out).run(cells, 4 * cells);
}

void plotParametric(const Surface& s, const Frame& f, double detail, Mesh& out) {
    const GridEval eval = [&](const double* u, const double* v, Vec* p, std::size_t n) {
        double x[kBlock], y[kBlock], z[kBlock];
        s.x.eval(u, v, x, n), s.y.eval(u, v, y, n), s.z.eval(u, v, z, n);
        for (std::size_t i = 0; i < n; ++i) p[i] = f.pixels(x[i], y[i], z[i]);
    };
    double from[2] = {s.from[0], s.from[1]}, to[2] = {s.to[0], s.to[1]};
    if (s.endless) from[1] = f.world(2, -kHalf), to[1] = f.world(2, kHalf);
    const int cells = cellsFor(detail);
    GridMesher(eval, from, to, out).run(cells, 4 * cells);
}

// The sides of the cube, where a region reaches them.
void plotCaps(const Program& region, const Frame& f, double detail, Mesh& out) {
    for (int side = 0; side < 6; ++side) {
        const int axis = side / 2, across = (axis + 1) % 3, up = (axis + 2) % 3;
        const double level = side % 2 ? kHalf : -kHalf;
        const GridEval eval = [&](const double* u, const double* v, Vec* p, std::size_t n) {
            double c[3][kBlock], value[kBlock];
            for (std::size_t i = 0; i < n; ++i) {
                c[across][i] = f.world(across, u[i]);
                c[up][i] = f.world(up, v[i]);
                c[axis][i] = f.world(axis, level);
            }
            const double* const inputs[3] = {c[0], c[1], c[2]};
            region.evalInputs(inputs, value, n);
            for (std::size_t i = 0; i < n; ++i) {
                double at[3];
                at[across] = u[i], at[up] = v[i], at[axis] = level;
                p[i] = value[i] >= 0 ? Vec{at[0], at[1], at[2]} : Vec{};
            }
        };
        const double from[2] = {-kHalf, -kHalf}, to[2] = {kHalf, kHalf};
        GridMesher(eval, from, to, out).run(cellsFor(detail), 0);
    }
}

// ---------------------------------------------------------------- implicit surfaces

// Which edges of a cube the surface goes through, for each combination of corners on one side of it,
// and how those make triangles. Corners are numbered by their coordinates: x + 2y + 4z. An edge is its
// lower corner times 3, plus its axis.
struct CubeTable {
    std::vector<std::uint8_t> triangles[256]; // three edges each

    CubeTable() {
        for (unsigned corners = 0; corners < 256; ++corners) fill(corners);
    }

private:
    static int edgeBetween(int a, int b) {
        const int difference = a ^ b;
        return std::min(a, b) * 3 + (difference == 1 ? 0 : difference == 2 ? 1 : 2);
    }
    // On each side of the cube, lines lead from edge to edge. Together, these are closed loops. If two
    // opposite corners of a side are in, there are two ways, and the lines go around each of them.
    // That's what the cube on the other side of it does too, so there are no holes.
    void fill(unsigned corners) {
        int next[24];
        std::fill(std::begin(next), std::end(next), -1);
        for (int side = 0; side < 6; ++side) {
            const int axis = side / 2, a = 1 << (axis + 1) % 3, b = 1 << (axis + 2) % 3;
            const int first = side % 2 ? 1 << axis : 0;
            int around[4] = {first, first + a, first + a + b, first + b};
            if (side % 2 == 0) std::swap(around[1], around[3]); // seen from outside
            auto isIn = [&](int k) { return corners >> around[k % 4] & 1; };
            for (int k = 0; k < 4; ++k) {
                if (isIn(k) || !isIn(k + 1)) continue; // where the corners begin to be in
                int end = k + 1;
                while (isIn(end + 1)) ++end;
                next[edgeBetween(around[k], around[(k + 1) % 4])] =
                    edgeBetween(around[end % 4], around[(end + 1) % 4]);
            }
        }
        for (int start = 0; start < 24; ++start) {
            if (next[start] < 0) continue;
            std::vector<int> loop;
            for (int at = start; next[at] >= 0;) loop.push_back(at), at = std::exchange(next[at], -1);
            for (std::size_t k = 1; k + 1 < loop.size(); ++k)
                for (const int edge : {loop[0], loop[k], loop[k + 1]})
                    triangles[corners].push_back(std::uint8_t(edge));
        }
    }
};

constexpr int kSide = 8; // cells along a block

class ImplicitMesher {
public:
    ImplicitMesher(const Surface& s, const Frame& f, double detail)
        : s_(s), f_(f), n_(cellsFor(detail)), size_(kSpacePixels / n_) {}

    void run(Mesh& out) {
        const std::size_t blocks = std::size_t(n_ / kSide);
        std::vector<Mesh> parts(blocks * blocks * blocks);
        const auto active = activeBlocks(int(blocks));
        parallelFor(active.size(), [&](std::size_t i) {
            const std::size_t b = active[i];
            plotBlock({int(b % blocks), int(b / blocks % blocks), int(b / blocks / blocks)}, parts[i]);
        });
        for (std::size_t i = 0; i < active.size(); ++i) {
            const auto first = std::uint32_t(out.vertices.size());
            out.vertices.insert(out.vertices.end(), parts[i].vertices.begin(), parts[i].vertices.end());
            for (const std::uint32_t t : parts[i].triangles) out.triangles.push_back(first + t);
        }
    }

private:
    double pixel(double k) const { return -kHalf + k * size_; }

    // Those where the value can be 0
    std::vector<std::size_t> activeBlocks(int blocks) const {
        std::vector<Range> x, y, z;
        for (int k = 0; k < blocks; ++k)
            for (int j = 0; j < blocks; ++j)
                for (int i = 0; i < blocks; ++i) {
                    auto range = [&](int axis, int b) {
                        return Range{f_.world(axis, pixel(b * kSide)), f_.world(axis, pixel((b + 1) * kSide))};
                    };
                    x.push_back(range(0, i)), y.push_back(range(1, j)), z.push_back(range(2, k));
                }
        std::vector<Range> values(x.size(), Range{kNaN, kNaN});
        const std::size_t layer = std::size_t(blocks) * std::size_t(blocks);
        if (s_.x.hasRange)
            parallelFor(std::size_t(blocks), [&](std::size_t k) {
                rangesOf(s_.x, &x[k * layer], &y[k * layer], &z[k * layer], &values[k * layer], layer);
            });
        std::vector<std::size_t> active;
        for (std::size_t i = 0; i < values.size(); ++i)
            if (!(values[i].low > 0 || values[i].high < 0)) active.push_back(i);
        return active;
    }

    void evaluate(const Program& f, const std::vector<Vec>& p, std::vector<double>& out) const {
        out.resize(p.size());
        double c[3][kBlock];
        for (std::size_t at = 0; at < p.size(); at += kBlock) {
            const std::size_t n = std::min(kBlock, p.size() - at);
            for (std::size_t i = 0; i < n; ++i)
                for (int axis = 0; axis < 3; ++axis) c[axis][i] = f_.world(axis, p[at + i][axis]);
            const double* const inputs[3] = {c[0], c[1], c[2]};
            f.evalInputs(inputs, &out[at], n);
        }
    }

    struct Crossing {
        Vec a, b;
        double fa, fb, start; // the larger value at either end
        int side = 0;         // which end the last step replaced
    };

    void plotBlock(const std::array<int, 3>& block, Mesh& out) const {
        static const CubeTable table;
        constexpr int kPoints = kSide + 1;
        auto at = [](int i, int j, int k) { return std::size_t((k * kPoints + j) * kPoints + i); };
        std::vector<Vec> p;
        p.reserve(at(0, 0, kPoints));
        for (int k = 0; k < kPoints; ++k)
            for (int j = 0; j < kPoints; ++j)
                for (int i = 0; i < kPoints; ++i)
                    p.push_back({pixel(block[0] * kSide + i), pixel(block[1] * kSide + j),
                                 pixel(block[2] * kSide + k)});
        std::vector<double> values;
        evaluate(s_.x, p, values);

        std::vector<int> crossingAt(3 * p.size(), -1);
        std::vector<Crossing> crossings;
        for (int k = 0; k < kPoints; ++k)
            for (int j = 0; j < kPoints; ++j)
                for (int i = 0; i < kPoints; ++i)
                    for (int axis = 0; axis < 3; ++axis) {
                        const int i2 = i + (axis == 0), j2 = j + (axis == 1), k2 = k + (axis == 2);
                        if (i2 > kSide || j2 > kSide || k2 > kSide) continue;
                        const std::size_t a = at(i, j, k), b = at(i2, j2, k2);
                        const double fa = values[a], fb = values[b];
                        if (std::isnan(fa) || std::isnan(fb) || (fa >= 0) == (fb >= 0)) continue;
                        crossingAt[3 * a + std::size_t(axis)] = int(crossings.size());
                        crossings.push_back({p[a], p[b], fa, fb, std::max(std::fabs(fa), std::fabs(fb))});
                    }
        if (crossings.empty()) return;
        const std::vector<Vec> found = solve(crossings);
        const std::vector<Vec> normals = gradients(found);
        for (std::size_t i = 0; i < found.size(); ++i) out.vertices.push_back(vertex(found[i], normals[i]));

        for (int k = 0; k < kSide; ++k)
            for (int j = 0; j < kSide; ++j)
                for (int i = 0; i < kSide; ++i) {
                    unsigned corners = 0;
                    bool defined = true;
                    for (int c = 0; c < 8; ++c) {
                        const double value = values[at(i + (c & 1), j + (c >> 1 & 1), k + (c >> 2))];
                        defined &= !std::isnan(value);
                        corners |= unsigned(value >= 0) << c;
                    }
                    if (!defined) continue;
                    const auto& edges = table.triangles[corners];
                    for (std::size_t t = 0; t < edges.size(); t += 3) {
                        int ids[3];
                        for (std::size_t e = 0; e < 3; ++e) {
                            const int c = edges[t + e] / 3, axis = edges[t + e] % 3;
                            ids[e] = crossingAt[3 * at(i + (c & 1), j + (c >> 1 & 1), k + (c >> 2)) +
                                                std::size_t(axis)];
                        }
                        // It isn't a solution where the value jumps across 0.
                        if (std::any_of(ids, ids + 3, [&](int id) { return !found[std::size_t(id)].finite(); }))
                            continue;
                        for (const int id : ids) out.triangles.push_back(std::uint32_t(id));
                    }
                }
        if (s_.domain) cut(out);
        dropUnused(out);
    }

    static void dropUnused(Mesh& mesh) {
        std::vector<int> ids(mesh.vertices.size(), -1);
        std::vector<Mesh::Vertex> used;
        for (std::uint32_t& t : mesh.triangles) {
            if (ids[t] < 0) ids[t] = int(used.size()), used.push_back(mesh.vertices[t]);
            t = std::uint32_t(ids[t]);
        }
        mesh.vertices = std::move(used);
    }

    // The places where the value is 0, or something that isn't finite if there's a pole or a jump.
    std::vector<Vec> solve(std::vector<Crossing>& crossings) const {
        std::vector<Vec> middle(crossings.size());
        std::vector<double> values;
        for (int round = 0; round < 8; ++round) {
            for (std::size_t i = 0; i < crossings.size(); ++i) {
                const Crossing& c = crossings[i];
                // Where a line between both would be 0. Sometimes that keeps getting stuck on one side.
                double t = c.fa / (c.fa - c.fb);
                if (round % 3 == 2 || !(t >= 0 && t <= 1)) t = 0.5;
                middle[i] = c.a + (c.b - c.a) * t;
            }
            evaluate(s_.x, middle, values);
            for (std::size_t i = 0; i < crossings.size(); ++i) {
                Crossing& c = crossings[i];
                const double value = values[i];
                if (std::isnan(value)) continue;
                const bool replacesA = (value >= 0) == (c.fa >= 0);
                if (replacesA) {
                    c.a = middle[i], c.fa = value;
                    if (c.side == 1) c.fb /= 2;
                    c.side = 1;
                } else {
                    c.b = middle[i], c.fb = value;
                    if (c.side == 2) c.fa /= 2;
                    c.side = 2;
                }
            }
        }
        for (std::size_t i = 0; i < crossings.size(); ++i) {
            const Crossing& c = crossings[i];
            const double t = c.fa / (c.fa - c.fb);
            middle[i] = c.a + (c.b - c.a) * (t >= 0 && t <= 1 ? t : 0.5);
        }
        evaluate(s_.x, middle, values);
        for (std::size_t i = 0; i < crossings.size(); ++i)
            if (!(std::fabs(values[i]) <= 0.5 * crossings[i].start)) middle[i] = Vec{};
        return middle;
    }

    std::vector<Vec> gradients(const std::vector<Vec>& p) const {
        constexpr double kStep = 0.05; // pixels
        std::vector<Vec> around;
        for (const Vec& at : p)
            for (int axis = 0; axis < 3; ++axis)
                for (const double step : {-kStep, kStep})
                    around.push_back(at + Vec{axis == 0 ? step : 0, axis == 1 ? step : 0, axis == 2 ? step : 0});
        std::vector<double> values;
        evaluate(s_.x, around, values);
        std::vector<Vec> result;
        for (std::size_t i = 0; i < p.size(); ++i) {
            auto difference = [&](std::size_t axis) {
                const double low = values[6 * i + 2 * axis], high = values[6 * i + 2 * axis + 1];
                // The value is 0 in between.
                return std::isnan(low) ? 2 * high : std::isnan(high) ? -2 * low : high - low;
            };
            result.push_back(normalized({difference(0), difference(1), difference(2)}));
        }
        return result;
    }

    // Leaves only what's in the domain.
    void cut(Mesh& mesh) const {
        std::vector<Vec> p;
        for (const Mesh::Vertex& v : mesh.vertices) p.push_back({v.x, v.y, v.z});
        std::vector<double> values;
        evaluate(*s_.domain, p, values);
        auto isIn = [&](std::uint32_t id) { return values[id] >= 0; };

        struct Edge {
            std::uint32_t in, out;
        };
        std::vector<Edge> edges;
        std::vector<std::uint32_t> triangles; // with edges counting on after the vertices
        const auto count = std::uint32_t(p.size());
        for (std::size_t t = 0; t < mesh.triangles.size(); t += 3) {
            const std::uint32_t* ids = &mesh.triangles[t];
            const int inside = isIn(ids[0]) + isIn(ids[1]) + isIn(ids[2]);
            if (inside == 0) continue;
            if (inside == 3) {
                triangles.insert(triangles.end(), ids, ids + 3);
                continue;
            }
            std::size_t lone = 0;
            while (isIn(ids[lone]) != (inside == 1)) ++lone;
            const std::uint32_t a = ids[lone], b = ids[(lone + 1) % 3], c = ids[(lone + 2) % 3];
            const std::uint32_t ab = count + std::uint32_t(edges.size()), ac = ab + 1;
            if (inside == 1) {
                edges.push_back({a, b}), edges.push_back({a, c});
                triangles.insert(triangles.end(), {a, ab, ac});
            } else {
                edges.push_back({b, a}), edges.push_back({c, a});
                triangles.insert(triangles.end(), {ab, b, c, ab, c, ac});
            }
        }
        std::vector<double> in(edges.size(), 0), out(edges.size(), 1);
        std::vector<Vec> middle(edges.size());
        for (int round = 0; round < 16; ++round) {
            for (std::size_t i = 0; i < edges.size(); ++i)
                middle[i] = p[edges[i].in] + (p[edges[i].out] - p[edges[i].in]) * ((in[i] + out[i]) / 2);
            evaluate(*s_.domain, middle, values);
            for (std::size_t i = 0; i < edges.size(); ++i) (values[i] >= 0 ? in : out)[i] = (in[i] + out[i]) / 2;
        }
        for (std::size_t i = 0; i < edges.size(); ++i) {
            Mesh::Vertex v = mesh.vertices[edges[i].in];
            const Vec at = p[edges[i].in] + (p[edges[i].out] - p[edges[i].in]) * in[i];
            v.x = float(at.x), v.y = float(at.y), v.z = float(at.z);
            mesh.vertices.push_back(v);
        }
        mesh.triangles = std::move(triangles);
    }

    const Surface& s_;
    const Frame& f_;
    int n_;       // cells along an axis
    double size_; // of one, in pixels
};

// ---------------------------------------------------------------- curves

void addLine(Mesh& out, Vec a, Vec b, float kind = 0) {
    // Closer to one another, floats can't tell them apart.
    out.lines.push_back({float(a.x), float(a.y), float(a.z), float(b.x), float(b.y), float(b.z), 0, kind});
}

void plotCurve(const SpaceCurve& c, const Frame& f, double detail, Mesh& out) {
    struct Piece {
        double from, to;
        Vec a, b;
        int depth;
    };
    auto eval = [&](const std::vector<double>& t, std::vector<Vec>& p) {
        p.resize(t.size());
        parallelFor((t.size() + kBlock - 1) / kBlock, [&](std::size_t k) {
            const std::size_t at = k * kBlock, n = std::min(kBlock, t.size() - at);
            double x[kBlock], y[kBlock], z[kBlock];
            c.x.eval(&t[at], &t[at], x, n), c.y.eval(&t[at], &t[at], y, n), c.z.eval(&t[at], &t[at], z, n);
            for (std::size_t i = 0; i < n; ++i) p[at + i] = f.pixels(x[i], y[i], z[i]);
        });
    };
    constexpr int kStart = 256, kDeepest = 12;
    const std::size_t budget = std::size_t(60000 * std::max(detail, 0.25));
    std::vector<double> t;
    std::vector<Vec> p;
    for (int i = 0; i <= kStart; ++i) t.push_back(c.from + (c.to - c.from) * i / kStart);
    eval(t, p);
    std::vector<Piece> pieces, done, ends;
    for (std::size_t i = 0; i < kStart; ++i) pieces.push_back({t[i], t[i + 1], p[i], p[i + 1], 0});
    std::size_t used = 0;
    while (!pieces.empty() && !stopped()) {
        t.clear();
        for (const Piece& s : pieces) t.push_back((s.from + s.to) / 2);
        used += t.size();
        eval(t, p);
        std::vector<Piece> next;
        for (std::size_t i = 0; i < pieces.size(); ++i) {
            const Piece& s = pieces[i];
            const Vec m = p[i];
            const bool a = isInside(s.a), b = isInside(s.b), middle = isInside(m);
            const bool last = s.depth >= kDeepest || used > budget;
            if (a && b && middle) {
                const Vec chord = s.b - s.a, half = m - s.a;
                const double square = dot(chord, chord);
                const double along = square > 0 ? std::clamp(dot(half, chord) / square, 0.0, 1.0) : 0;
                const double off = length(half - chord * along);
                if (off < 0.15 && std::fabs(along - 0.5) < 0.4) {
                    done.push_back(s);
                    continue;
                }
                // Steps this large that don't get smaller are jumps.
                if (last) {
                    if (length(half) < 4) done.push_back({s.from, t[i], s.a, m, 0});
                    if (length(s.b - m) < 4) done.push_back({t[i], s.to, m, s.b, 0});
                    continue;
                }
            } else if (!a && !b && !middle && s.depth >= 2) {
                continue;
            } else if (last) {
                for (const Piece& part : {Piece{s.from, t[i], s.a, m, 0}, Piece{t[i], s.to, m, s.b, 0}})
                    if (isInside(part.a) != isInside(part.b)) ends.push_back(part);
                continue;
            }
            next.push_back({s.from, t[i], s.a, m, s.depth + 1});
            next.push_back({t[i], s.to, m, s.b, s.depth + 1});
        }
        pieces = std::move(next);
    }
    // Up to where it ends or leaves the cube
    for (int round = 0; round < kBisections && !ends.empty(); ++round) {
        t.clear();
        for (const Piece& s : ends) t.push_back((s.from + s.to) / 2);
        eval(t, p);
        for (std::size_t i = 0; i < ends.size(); ++i) {
            Piece& s = ends[i];
            if (round == 0) s.depth = isInside(s.a); // which end was in
            if (isInside(p[i]) == bool(s.depth)) {
                if (s.depth) done.push_back({s.from, t[i], s.a, p[i], 0});
                else done.push_back({t[i], s.to, p[i], s.b, 0});
                (s.depth ? s.from : s.to) = t[i], (s.depth ? s.a : s.b) = p[i];
            } else {
                (s.depth ? s.to : s.from) = t[i], (s.depth ? s.b : s.a) = p[i];
            }
        }
    }
    std::sort(done.begin(), done.end(), [](const Piece& a, const Piece& b) { return a.from < b.from; });
    for (const Piece& s : done) addLine(out, s.a, s.b);
}

// ---------------------------------------------------------------- shapes

void plotSphere(const Shape& s, const Frame& f, double detail, Mesh& out) {
    const SpacePoint c = s.points[0];
    const GridEval eval = [&](const double* u, const double* v, Vec* p, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) {
            const double r = s.radius * std::sin(v[i]);
            p[i] = f.pixels(c[0] + r * std::cos(u[i]), c[1] + r * std::sin(u[i]),
                            c[2] + s.radius * std::cos(v[i]));
        }
    };
    const double from[2] = {0, 0}, to[2] = {2 * std::numbers::pi, std::numbers::pi};
    const int cells = cellsFor(detail / 2);
    GridMesher(eval, from, to, out).run(cells, 4 * cells);
}

// Its head has the same size at any zoom.
void plotArrow(const Shape& s, const Frame& f, Mesh& out) {
    const Vec a = f.pixels(s.points[0][0], s.points[0][1], s.points[0][2]);
    const Vec b = f.pixels(s.points[1][0], s.points[1][1], s.points[1][2]);
    const Vec along = normalized(b - a);
    if (!a.finite() || !b.finite() || !(dot(along, along) > 0)) return;
    const double head = std::min(26.0, 0.4 * length(b - a)), radius = 0.36 * head;
    const Vec base = b - along * head;
    addLine(out, a, base);
    const Vec side = normalized(cross(along, std::fabs(along.z) < 0.9 ? Vec{0, 0, 1} : Vec{1, 0, 0}));
    const Vec other = cross(along, side);
    constexpr int kParts = 24;
    const auto first = std::uint32_t(out.vertices.size());
    for (int i = 0; i <= kParts; ++i) {
        const double angle = 2 * std::numbers::pi * i / kParts;
        const Vec away = side * std::cos(angle) + other * std::sin(angle);
        const Vec rim = base + away * radius, normal = normalized(away * head + along * radius);
        out.vertices.push_back(vertex(rim, normal));
        out.vertices.push_back(vertex(b, normal));
        out.vertices.push_back(vertex(rim, along));
    }
    out.vertices.push_back(vertex(base, along));
    const auto middle = std::uint32_t(out.vertices.size() - 1);
    for (std::uint32_t i = 0; i < kParts; ++i) {
        const std::uint32_t at = first + 3 * i;
        out.triangles.insert(out.triangles.end(), {at, at + 3, at + 1, at + 2, at + 5, middle});
    }
}

void plotPolygon(const Shape& s, const Frame& f, Mesh& out) {
    std::vector<Vec> p;
    for (const SpacePoint& c : s.points)
        if (const Vec at = f.pixels(c[0], c[1], c[2]); at.finite()) p.push_back(at);
    if (p.size() < 2) return;
    const bool closed = p.size() > 2;
    Vec normal{0, 0, 0};
    for (std::size_t i = 0; i + !closed < p.size(); ++i) {
        const Vec a = p[i], b = p[(i + 1) % p.size()];
        addLine(out, a, b);
        normal = normal + cross(a - p[0], b - p[0]);
    }
    normal = normalized(normal);
    if (!closed || !(dot(normal, normal) > 0)) return;
    const auto first = std::uint32_t(out.vertices.size());
    const bool isPlane = std::all_of(p.begin(), p.end(), [&](Vec v) {
        return std::fabs(dot(v - p[0], normal)) < 0.5;
    });
    if (p.size() == 3 || !isPlane) {
        for (const Vec& v : p) out.vertices.push_back(vertex(v, normal));
        for (std::uint32_t i = 1; i + 1 < p.size(); ++i)
            out.triangles.insert(out.triangles.end(), {first, first + i, first + i + 1});
        return;
    }
    // Seen along the axis that it faces most, it's a flat one.
    const double size[] = {std::fabs(normal.x), std::fabs(normal.y), std::fabs(normal.z)};
    const int axis = int(std::max_element(size, size + 3) - size);
    const int across = (axis + 1) % 3, up = (axis + 2) % 3;
    std::vector<std::pair<double, double>> flat;
    for (const Vec& v : p) flat.emplace_back(v[across], v[up]);
    std::vector<Vertex> triangles;
    fillPolygon(flat, triangles);
    for (const Vertex& v : triangles) {
        double at[3];
        at[across] = v.x, at[up] = v.y;
        at[axis] = p[0][axis] -
                   ((v.x - p[0][across]) * normal[across] + (v.y - p[0][up]) * normal[up]) / normal[axis];
        out.triangles.push_back(std::uint32_t(out.vertices.size()));
        out.vertices.push_back(vertex({at[0], at[1], at[2]}, normal));
    }
}

// ---------------------------------------------------------------- the plane where z is 0

void plotFlat(const Curve& curve, const View& view, const Frame& f, double detail, Mesh& out) {
    const double level = f.pixel(2, 0);
    if (!(std::fabs(level) <= kHalf)) return;
    Curve flat = curve;
    flat.space = {};
    const View above{view.cx, view.cy, view.unitsX, view.unitsY, kSpacePixels, kSpacePixels};
    const Geometry g = plot(flat, above, detail);
    const double dx = (g.originX - view.cx) / view.unitsX, dy = (g.originY - view.cy) / view.unitsY;
    auto put = [&](double x, double y) {
        out.triangles.push_back(std::uint32_t(out.vertices.size()));
        out.vertices.push_back(vertex({x + dx, y + dy, level}, {0, 0, 1}));
    };
    for (const Vertex& v : g.triangles) put(v.x, v.y);
    for (const Segment& s : g.segments) {
        if (s.kind == kFilled) {
            for (const auto& [x, y] : {std::pair(s.ax, s.ay), {s.bx, s.ay}, {s.bx, s.by},
                                       {s.ax, s.ay}, {s.bx, s.by}, {s.ax, s.by}})
                put(x, y);
            continue;
        }
        out.lines.push_back({float(s.ax + dx), float(s.ay + dy), float(level), float(s.bx + dx),
                             float(s.by + dy), float(level), s.start, s.kind});
    }
}

// How far each line is along those that it's connected to.
void measureRuns(std::vector<Mesh::Line>& lines) {
    for (std::size_t i = 0; i < lines.size(); ++i) {
        Mesh::Line& s = lines[i];
        s.start = 0;
        if (i == 0) continue;
        const Mesh::Line& before = lines[i - 1];
        if (std::hypot(before.bx - s.ax, before.by - s.ay, before.bz - s.az) > 0.01f) continue;
        s.start = before.start + std::hypot(before.bx - before.ax, before.by - before.ay, before.bz - before.az);
    }
}

} // namespace

void measureExtents(Mesh& mesh) {
    mesh.extents.clear();
    constexpr std::size_t kIds = 3 * Mesh::kTogether;
    for (std::size_t first = 0; first < mesh.triangles.size(); first += kIds) {
        constexpr float kMost = std::numeric_limits<float>::infinity();
        Mesh::Extent e{{kMost, kMost, kMost}, {-kMost, -kMost, -kMost}};
        for (std::size_t i = first; i < std::min(first + kIds, mesh.triangles.size()); ++i) {
            const Mesh::Vertex& v = mesh.vertices[mesh.triangles[i]];
            const float at[] = {v.x, v.y, v.z};
            for (int axis = 0; axis < 3; ++axis) {
                e.low[axis] = std::min(e.low[axis], at[axis]);
                e.high[axis] = std::max(e.high[axis], at[axis]);
            }
        }
        mesh.extents.push_back(e);
    }
}

std::optional<Hit> firstHit(const Mesh& mesh, const std::array<double, 3>& origin,
                            const std::array<double, 3>& direction, double limit) {
    const Vec from{origin[0], origin[1], origin[2]}, along{direction[0], direction[1], direction[2]};
    std::optional<Hit> best;
    for (std::size_t e = 0; e < mesh.extents.size(); ++e) {
        double enter = -std::numeric_limits<double>::infinity(), leave = best ? best->along : -enter;
        for (int axis = 0; axis < 3; ++axis) {
            const double a = (mesh.extents[e].low[axis] - 0.01 - from[axis]) / along[axis];
            const double b = (mesh.extents[e].high[axis] + 0.01 - from[axis]) / along[axis];
            // Not a number if it runs along that side, which then doesn't matter.
            enter = std::max(enter, std::fmin(a, b)), leave = std::min(leave, std::fmax(a, b));
        }
        if (enter > leave) continue;
        const std::size_t first = 3 * Mesh::kTogether * e;
        for (std::size_t t = first; t < std::min(first + 3 * Mesh::kTogether, mesh.triangles.size()); t += 3) {
            Vec p[3];
            for (std::size_t k = 0; k < 3; ++k) {
                const Mesh::Vertex& v = mesh.vertices[mesh.triangles[t + k]];
                p[k] = {v.x, v.y, v.z};
            }
            const Vec u = p[1] - p[0], v = p[2] - p[0], n = cross(along, v);
            const double size = dot(u, n);
            if (size == 0) continue;
            const Vec s = from - p[0], q = cross(s, u);
            const double a = dot(s, n) / size, b = dot(along, q) / size, at = dot(v, q) / size;
            if (a < 0 || b < 0 || a + b > 1 || (best && at >= best->along)) continue;
            const Vec hit = from + along * at;
            if (std::max({std::fabs(hit.x), std::fabs(hit.y), std::fabs(hit.z)}) > limit) continue;
            best = Hit{at, {hit.x, hit.y, hit.z}};
        }
    }
    return best;
}

Geometry plotSpace(const Curve& curve, const View& view, double detail) {
    Geometry g;
    g.space = true;
    g.originX = view.cx, g.originY = view.cy, g.originZ = view.cz;
    g.unitsX = view.unitsX, g.unitsY = view.unitsY, g.unitsZ = view.unitsZ;
    const Frame f(view);
    const Space& s = curve.space;
    const bool hasFlat = !curve.boundaries.empty() || !curve.regions.empty() || !curve.parametric.empty() ||
                         !curve.polygons.empty();
    const bool isSolid = !s.solids.empty();
    const std::size_t solids = s.surfaces.size(), curves = solids + s.solids.size(),
                      shapes = curves + s.curves.size(), flat = shapes + s.shapes.size();
    std::vector<Mesh> parts(flat + hasFlat);
    parallelFor(parts.size(), [&](std::size_t i) {
        Mesh& out = parts[i];
        if (i < solids) {
            const Surface& surface = s.surfaces[i];
            if (surface.type == Surface::Height) plotHeight(surface, f, detail, out);
            else if (surface.type == Surface::Parametric) plotParametric(surface, f, detail, out);
            else ImplicitMesher(surface, f, detail).run(out);
        } else if (i < curves) {
            plotCaps(s.solids[i - solids], f, detail, out);
        } else if (i < shapes) {
            plotCurve(s.curves[i - curves], f, detail, out);
        } else if (i < flat) {
            const Shape& shape = s.shapes[i - shapes];
            if (shape.type == Shape::Sphere) plotSphere(shape, f, detail, out);
            else if (shape.type == Shape::Arrow) plotArrow(shape, f, out);
            else plotPolygon(shape, f, out);
        } else {
            plotFlat(curve, view, f, detail, out);
        }
        if (i < flat) measureRuns(out.lines);
        for (Mesh::Vertex& v : out.vertices) v.isFill = i >= flat || isSolid;
    });
    for (Mesh& part : parts) {
        if (g.mesh.vertices.empty() && g.mesh.lines.empty()) {
            g.mesh = std::move(part);
            continue;
        }
        const auto first = std::uint32_t(g.mesh.vertices.size());
        g.mesh.vertices.insert(g.mesh.vertices.end(), part.vertices.begin(), part.vertices.end());
        g.mesh.lines.insert(g.mesh.lines.end(), part.lines.begin(), part.lines.end());
        for (const std::uint32_t t : part.triangles) g.mesh.triangles.push_back(first + t);
    }
    measureExtents(g.mesh);
    return g;
}

} // namespace desmic
