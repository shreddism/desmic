#include "surface.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <numbers>
#include <utility>
#include <vector>

#include "curve_parts.h"
#include "parallel.h"
#include "ranges.h"

namespace desmic {
namespace {

constexpr double kHalf = kSpacePixels / 2; // from the center of the cube to its sides
constexpr std::size_t kBlock = 256;        // values that programs work on at a time
constexpr int kCells = 96;                 // along each axis, for a detail of 1
constexpr int kBisections = 24;

struct Vec {
    double x, y, z;
    bool finite() const { return std::isfinite(x) && std::isfinite(y) && std::isfinite(z); }
    double operator[](int i) const { return i == 0 ? x : i == 1 ? y : z; }
};
constexpr Vec kNowhere{kNaN, kNaN, kNaN};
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

// For large arrays, filling them with zeros first would be a noticeable part of the work.
template <class T> using Unfilled = std::unique_ptr<T[]>;
template <class T> Unfilled<T> unfilled(std::size_t n) { return std::make_unique_for_overwrite<T[]>(n); }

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
// of the grid are cut exactly there. Calculating the surface is often the smaller part of the work,
// so threads share the rest as well. What they make is put together in the order of the grid.
class GridMesher {
public:
    GridMesher(const GridEval& eval, const double (&from)[2], const double (&to)[2], Mesh& out)
        : eval_(eval), from_{from[0], from[1]}, to_{to[0], to[1]}, out_(out) {}

    // Uses more than `cells` along each side if the surface has too many bends for that.
    void run(int cells, int most) {
        sample(cells);
        while (2 * n_ <= most && isCoarse() && !stopped()) sample(2 * n_);
        if (std::none_of(inside_.get(), inside_.get() + size(), [](char i) { return i; })) return;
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
        int step;         // which of kSteps leads from one to the other
        bool jump;        // both ends are inside
        double ua, va, ub, vb;
        Vec pa, pb;
        double gap = 0; // at first
        int vertexA = -1, vertexB = -1;
    };
    static constexpr double kJump = 40; // pixels; smaller ones look like something steep

    std::size_t at(int i, int j) const { return std::size_t(j) * std::size_t(n_ + 1) + std::size_t(i); }
    std::size_t size() const { return at(0, n_ + 1); }
    double u(int i) const { return from_[0] + (to_[0] - from_[0]) * i / n_; }
    double v(int j) const { return from_[1] + (to_[1] - from_[1]) * j / n_; }

    // Calls f(part, first, last) for the first `count` rows, with enough of them in each part to be
    // worth it.
    int rowsTogether() const { return std::max(1, 1024 / (n_ + 1)); }
    std::size_t partsOf(int count) const { return std::size_t((count + rowsTogether() - 1) / rowsTogether()); }
    template <class F> void forRows(int count, F f) const {
        parallelFor(partsOf(count), [&](std::size_t part) {
            const int first = int(part) * rowsTogether();
            f(part, first, std::min(count, first + rowsTogether()));
        });
    }

    void evaluate(const std::vector<double>& u, const std::vector<double>& v, std::vector<Vec>& p) {
        p.resize(u.size());
        parallelFor((u.size() + kBlock - 1) / kBlock, [&](std::size_t k) {
            const std::size_t first = k * kBlock;
            eval_(&u[first], &v[first], &p[first], std::min(kBlock, u.size() - first));
        });
    }

    void sample(int cells) {
        // With twice as many, every second point in both directions is known already.
        const int known = cells == 2 * n_ ? n_ : 0;
        const Unfilled<Vec> before = std::exchange(p_, {});
        n_ = cells;
        p_ = unfilled<Vec>(size());
        inside_ = unfilled<char>(size());
        forRows(n_ + 1, [&](std::size_t, int first, int last) {
            double us[kBlock], vs[kBlock];
            Vec found[kBlock];
            std::size_t where[kBlock], count = 0;
            auto finish = [&] {
                if (count > 0) eval_(us, vs, found, count);
                for (std::size_t k = 0; k < count; ++k) p_[where[k]] = found[k];
                count = 0;
            };
            for (int j = first; j < last; ++j)
                for (int i = 0; i <= n_; ++i) {
                    if (known && i % 2 == 0 && j % 2 == 0) {
                        p_[at(i, j)] = before[std::size_t(j / 2) * std::size_t(known + 1) + std::size_t(i / 2)];
                        continue;
                    }
                    us[count] = u(i), vs[count] = v(j), where[count] = at(i, j);
                    if (++count == kBlock) finish();
                }
            finish();
            for (std::size_t k = at(0, first); k < at(0, last); ++k) inside_[k] = isInside(p_[k]);
        });
    }

    // Whether more than a few places are visibly off from what triangles show.
    bool isCoarse() const {
        std::atomic<std::size_t> bent = 0;
        auto isBent = [&](std::size_t a, std::size_t b, std::size_t c) {
            if (!inside_[a] || !inside_[b] || !inside_[c]) return false;
            // A jump doesn't get any better.
            const Vec first = p_[b] - p_[a], second = p_[c] - p_[b];
            const auto [least, most] = std::minmax({dot(first, first), dot(second, second)});
            if (most > kJump * kJump && most > 5 * 5 * least) return false;
            const Vec bend = first - second, along = p_[c] - p_[a];
            const double square = dot(along, along);
            const Vec across = square > 0 ? bend - along * (dot(bend, along) / square) : bend;
            constexpr double kVisible = 8 * 0.4;
            return dot(across, across) > kVisible * kVisible;
        };
        forRows(n_ + 1, [&](std::size_t, int first, int last) {
            std::size_t count = 0;
            for (int j = first; j < last; ++j)
                for (int i = 0; i <= n_; ++i) {
                    if (i > 0 && i < n_) count += isBent(at(i - 1, j), at(i, j), at(i + 1, j));
                    if (j > 0 && j < n_) count += isBent(at(i, j - 1), at(i, j), at(i, j + 1));
                }
            bent += count;
        });
        return bent > size() / 60;
    }

    // Each point has the edges to its right, above it, and to both.
    static constexpr int kSteps[3][2] = {{1, 0}, {0, 1}, {1, 1}};
    void findCuts() {
        std::vector<std::vector<Cut>> found(partsOf(n_ + 1));
        forRows(n_ + 1, [&](std::size_t part, int first, int last) {
            for (int j = first; j < last; ++j)
                for (int i = 0; i <= n_; ++i)
                    for (int k = 0; k < 3; ++k) {
                        const int i2 = i + kSteps[k][0], j2 = j + kSteps[k][1];
                        if (i2 > n_ || j2 > n_) continue;
                        const std::size_t a = at(i, j), b = at(i2, j2);
                        if (!inside_[a] && !inside_[b]) continue;
                        const bool jump = inside_[a] && inside_[b];
                        const Vec across = p_[a] - p_[b];
                        if (jump && dot(across, across) < kJump * kJump) continue;
                        found[part].push_back({a, b, k, jump, u(i), v(j), u(i2), v(j2), p_[a], p_[b],
                                               jump ? length(across) : 0});
                    }
        });
        for (const auto& part : found) cuts_.insert(cuts_.end(), part.begin(), part.end());
        if (cuts_.empty()) return; // so that most surfaces don't need this:
        cutAt_.assign(3 * size(), -1);
        for (std::size_t k = 0; k < cuts_.size(); ++k) cutAt_[edgeOf(cuts_[k])] = int(k);
    }
    static std::size_t edgeOf(const Cut& c) { return 3 * c.a + std::size_t(c.step); }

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
        for (const Cut& c : cuts_)
            if (c.jump && c.gap == 0) cutAt_[edgeOf(c)] = -1;
    }

    const Cut* cutBetween(int i, int j, int k) const {
        const int found = cutAt_.empty() ? -1 : cutAt_[3 * at(i, j) + std::size_t(k)];
        return found < 0 ? nullptr : &cuts_[std::size_t(found)];
    }

    // From the difference to the neighbors on both sides, if they belong together.
    Vec slope(int i, int j, int k) const {
        const std::size_t here = at(i, j);
        Vec from = p_[here], to = from;
        constexpr double kFar = 4 * kHalf;
        auto usable = [&](std::size_t other) {
            const Vec away = p_[other] - p_[here];
            return dot(away, away) < kFar * kFar; // not if it's undefined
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
        normals_ = unfilled<Vec>(size());
        ids_ = unfilled<int>(size());
        struct Part {
            std::size_t vertices = 0;
            bool hasPole = false;
        };
        std::vector<Part> parts(partsOf(n_ + 1));
        forRows(n_ + 1, [&](std::size_t part, int first, int last) {
            for (int j = first; j < last; ++j)
                for (int i = 0; i <= n_; ++i) {
                    const std::size_t k = at(i, j);
                    normals_[k] = inside_[k] ? normalized(cross(slope(i, j, 0), slope(i, j, 1))) : Vec{0, 0, 0};
                    if (!inside_[k]) continue;
                    ++parts[part].vertices;
                    parts[part].hasPole |= !(dot(normals_[k], normals_[k]) > 0);
                }
        });
        for (std::size_t part = 0; part < parts.size(); ++part)
            if (parts[part].hasPole) facePoles(int(part) * rowsTogether());

        std::vector<std::size_t> firsts;
        std::size_t count = out_.vertices.size();
        for (const Part& part : parts) firsts.push_back(count), count += part.vertices;
        out_.vertices.resize(count);
        forRows(n_ + 1, [&](std::size_t part, int first, int last) {
            std::size_t id = firsts[part];
            for (std::size_t k = at(0, first); k < at(0, last); ++k) {
                ids_[k] = inside_[k] ? int(id) : -1;
                if (inside_[k]) out_.vertices[id++] = vertex(p_[k], normals_[k]);
            }
        });
    }

    // At the poles of a sphere, all of one side is the same place.
    void facePoles(int first) {
        for (int j = first; j < std::min(n_ + 1, first + rowsTogether()); ++j)
            for (int i = 0; i <= n_; ++i) {
                const std::size_t k = at(i, j);
                if (!inside_[k]) continue;
                for (const auto& [di, dj] : {std::pair(0, 1), {0, -1}, {1, 0}, {-1, 0}}) {
                    if (dot(normals_[k], normals_[k]) > 0) break;
                    if (i + di >= 0 && i + di <= n_ && j + dj >= 0 && j + dj <= n_)
                        normals_[k] = normals_[at(i + di, j + dj)];
                }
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
        // Mostly, all of a part is there, and then it's clear where its triangles go.
        struct Part {
            bool isWhole = false;
            std::size_t first = 0;
            std::vector<std::uint32_t> triangles{};
        };
        std::vector<Part> parts(partsOf(n_));
        const std::size_t perRow = 6 * std::size_t(n_);
        forRows(n_, [&](std::size_t part, int first, int last) {
            const std::size_t from = at(0, first), to = at(0, last + 1); // with those above
            Part& p = parts[part];
            p.isWhole = std::all_of(inside_.get() + from, inside_.get() + to, [](char i) { return i; }) &&
                        (cutAt_.empty() || std::all_of(cutAt_.data() + 3 * from, cutAt_.data() + 3 * to,
                                                       [](int k) { return k < 0; }));
            if (p.isWhole) return;
            for (int j = first; j < last; ++j)
                for (int i = 0; i < n_; ++i) {
                    const std::size_t a = at(i, j), b = at(i + 1, j), c = at(i + 1, j + 1), d = at(i, j + 1);
                    add({a, b, c}, {cutBetween(i, j, 0), cutBetween(i + 1, j, 1), cutBetween(i, j, 2)}, p.triangles);
                    add({a, c, d}, {cutBetween(i, j, 2), cutBetween(i, j + 1, 0), cutBetween(i, j, 1)}, p.triangles);
                }
        });
        std::size_t count = out_.triangles.size();
        for (std::size_t part = 0; part < parts.size(); ++part) {
            const int first = int(part) * rowsTogether(), last = std::min(n_, first + rowsTogether());
            parts[part].first = count;
            count += parts[part].isWhole ? std::size_t(last - first) * perRow : parts[part].triangles.size();
        }
        out_.triangles.resize(count);
        forRows(n_, [&](std::size_t part, int first, int last) {
            const Part& p = parts[part];
            if (!p.isWhole) {
                std::copy(p.triangles.begin(), p.triangles.end(), out_.triangles.begin() + std::ptrdiff_t(p.first));
                return;
            }
            std::uint32_t* out = &out_.triangles[p.first];
            for (int j = first; j < last; ++j) {
                const auto low = std::uint32_t(ids_[at(0, j)]), high = std::uint32_t(ids_[at(0, j + 1)]);
                for (std::uint32_t i = 0; i < std::uint32_t(n_); ++i)
                    for (const std::uint32_t id : {low + i, low + i + 1, high + i + 1, low + i, high + i + 1, high + i})
                        *out++ = id;
            }
        });
    }

    // Each cut is on the edge from that corner to the next one.
    void add(const std::array<std::size_t, 3>& corners, const std::array<const Cut*, 3>& cuts,
             std::vector<std::uint32_t>& out) const {
        const int count = int(!!cuts[0]) + int(!!cuts[1]) + int(!!cuts[2]);
        auto put = [&](int a, int b, int c) {
            if (a < 0 || b < 0 || c < 0) return;
            for (const int id : {a, b, c}) out.push_back(std::uint32_t(id));
        };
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
    Unfilled<Vec> p_, normals_; // of each point
    Unfilled<char> inside_;
    Unfilled<int> ids_;
    std::vector<int> cutAt_; // of each edge, or empty if there are none
    std::vector<Cut> cuts_;
};

// Adds all of these. Threads share that, as it's a lot to copy.
void append(Mesh& out, const std::vector<Mesh>& parts) {
    struct First {
        std::size_t vertex, triangle, line;
    };
    std::vector<First> firsts;
    First next{out.vertices.size(), out.triangles.size(), out.lines.size()};
    for (const Mesh& part : parts) {
        firsts.push_back(next);
        next.vertex += part.vertices.size();
        next.triangle += part.triangles.size();
        next.line += part.lines.size();
    }
    out.vertices.resize(next.vertex);
    out.triangles.resize(next.triangle);
    out.lines.resize(next.line);
    parallelFor(parts.size(), [&](std::size_t i) {
        const Mesh& part = parts[i];
        const First& first = firsts[i];
        std::copy(part.vertices.begin(), part.vertices.end(), out.vertices.begin() + std::ptrdiff_t(first.vertex));
        std::copy(part.lines.begin(), part.lines.end(), out.lines.begin() + std::ptrdiff_t(first.line));
        for (std::size_t k = 0; k < part.triangles.size(); ++k)
            out.triangles[first.triangle + k] = std::uint32_t(first.vertex) + part.triangles[k];
    });
}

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

// The part of a plane that's in the cube. Returns false if it isn't one, as with 0 = 0.
bool plotPlane(const Surface& s, const Frame& f, Mesh& out) {
    // How far the coordinate is from its value, or the difference between the sides of an equation
    auto at = [&](double x, double y, double z) {
        const double p[3] = {f.world(0, x), f.world(1, y), f.world(2, z)};
        const double* const inputs[3] = {&p[0], &p[1], &p[2]};
        double value;
        s.x.evalInputs(inputs, &value, 1);
        return s.type == Surface::Height ? f.pixel(s.axis, value) - f.pixel(s.axis, p[s.axis]) : value;
    };
    const double middle = at(0, 0, 0);
    const double slope[3] = {(at(kHalf, 0, 0) - at(-kHalf, 0, 0)) / (2 * kHalf),
                             (at(0, kHalf, 0) - at(0, -kHalf, 0)) / (2 * kHalf),
                             (at(0, 0, kHalf) - at(0, 0, -kHalf)) / (2 * kHalf)};
    const Vec normal = normalized({slope[0], slope[1], slope[2]});
    if (!std::isfinite(middle) || !normal.finite()) return false;
    int axis = 0; // the one that it crosses at the least angle
    for (int i : {1, 2})
        if (std::fabs(slope[i]) > std::fabs(slope[axis])) axis = i;
    const int across = (axis + 1) % 3, up = (axis + 2) % 3;
    using Place = std::array<double, 3>;
    std::vector<Place> corners;
    for (const auto& [u, v] : {std::pair(-kHalf, -kHalf), {kHalf, -kHalf}, {kHalf, kHalf}, {-kHalf, kHalf}}) {
        Place& p = corners.emplace_back();
        p[across] = u, p[up] = v;
        p[axis] = -(middle + slope[across] * u + slope[up] * v) / slope[axis];
    }
    for (const double side : {-1.0, 1.0}) {
        constexpr double kMost = kHalf * (1 + 1e-9); // the sides of the cube are part of it
        std::vector<Place> inside;
        for (std::size_t i = 0; i < corners.size(); ++i) {
            const Place &a = corners[i], &b = corners[(i + 1) % corners.size()];
            const double da = kMost - side * a[axis], db = kMost - side * b[axis];
            if (da >= 0) inside.push_back(a);
            if ((da >= 0) == (db >= 0)) continue;
            Place& cut = inside.emplace_back();
            for (int k = 0; k < 3; ++k) cut[k] = a[k] + (b[k] - a[k]) * da / (da - db);
        }
        corners = std::move(inside);
    }
    if (corners.size() < 3) return true;
    for (const Place& p : corners) out.vertices.push_back(vertex({p[0], p[1], p[2]}, normal));
    for (std::uint32_t i = 2; i < corners.size(); ++i) out.triangles.insert(out.triangles.end(), {0, i - 1, i});
    return true;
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
                p[i] = value[i] >= 0 ? Vec{at[0], at[1], at[2]} : kNowhere;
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
        const int blocks = n_ / kSide;
        const auto active = activeBlocks(blocks);
        std::vector<Mesh> parts(active.size());
        parallelFor(active.size(), [&](std::size_t i) {
            const int b = active[i];
            plotBlock({b % blocks, b / blocks % blocks, b / blocks / blocks}, parts[i]);
        });
        append(out, parts);
    }

private:
    double pixel(double k) const { return -kHalf + k * size_; }

    // Those where the value can be 0
    std::vector<int> activeBlocks(int blocks) const {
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
        std::vector<int> active;
        for (std::size_t i = 0; i < values.size(); ++i)
            if (!(values[i].low > 0 || values[i].high < 0)) active.push_back(int(i));
        return active;
    }

    // The values at place(0), ..., place(n - 1)
    template <class Place>
    void evaluate(const Program& f, std::size_t n, Place place, double* out) const {
        double c[3][kBlock];
        const double* const inputs[3] = {c[0], c[1], c[2]};
        for (std::size_t first = 0; first < n; first += kBlock) {
            const std::size_t count = std::min(kBlock, n - first);
            for (std::size_t i = 0; i < count; ++i) {
                const Vec p = place(first + i);
                c[0][i] = f_.world(0, p.x), c[1][i] = f_.world(1, p.y), c[2][i] = f_.world(2, p.z);
            }
            f.evalInputs(inputs, out + first, count);
        }
    }
    void evaluate(const Program& f, const std::vector<Vec>& p, std::vector<double>& out) const {
        out.resize(p.size());
        evaluate(f, p.size(), [&](std::size_t i) { return p[i]; }, out.data());
    }

    struct Crossing {
        Vec a, b;
        double fa, fb, start; // the larger value at either end
        int side = 0;         // which end the last step replaced
    };
    static constexpr int kPoints = kSide + 1;
    static constexpr std::size_t kAll = kPoints * kPoints * kPoints;
    static constexpr std::size_t kSteps[3] = {1, kPoints, kPoints * kPoints}; // to the next one along an axis
    static std::size_t at(int i, int j, int k) { return std::size_t((k * kPoints + j) * kPoints + i); }

    void plotBlock(const std::array<int, 3>& block, Mesh& out) const {
        static const CubeTable table;
        double along[3][kPoints], coordinates[3][kAll], values[kAll];
        for (int axis = 0; axis < 3; ++axis)
            for (int i = 0; i < kPoints; ++i) along[axis][i] = pixel(block[std::size_t(axis)] * kSide + i);
        for (int k = 0; k < kPoints; ++k)
            for (int j = 0; j < kPoints; ++j)
                for (int i = 0; i < kPoints; ++i) {
                    coordinates[0][at(i, j, k)] = f_.world(0, along[0][i]);
                    coordinates[1][at(i, j, k)] = f_.world(1, along[1][j]);
                    coordinates[2][at(i, j, k)] = f_.world(2, along[2][k]);
                }
        for (std::size_t first = 0; first < kAll; first += kBlock) {
            const double* const inputs[3] = {coordinates[0] + first, coordinates[1] + first, coordinates[2] + first};
            s_.x.evalInputs(inputs, values + first, std::min(kBlock, kAll - first));
        }
        // On which side each point is, and which have a value at all
        std::uint8_t in[kAll], known[kAll];
        std::size_t countIn = 0, countKnown = 0;
        for (std::size_t i = 0; i < kAll; ++i) {
            in[i] = values[i] >= 0, known[i] = values[i] == values[i];
            countIn += in[i], countKnown += known[i];
        }
        if (countIn == 0 || countIn == countKnown) return; // as in many of them

        int crossingAt[3 * kAll];
        std::vector<Crossing> crossings;
        crossings.reserve(256);
        for (int k = 0; k < kPoints; ++k)
            for (int j = 0; j < kPoints; ++j)
                for (int i = 0; i < kPoints; ++i) {
                    const std::size_t a = at(i, j, k);
                    const bool isLast[3] = {i == kSide, j == kSide, k == kSide};
                    for (std::size_t axis = 0; axis < 3; ++axis) {
                        const std::size_t b = a + kSteps[axis];
                        if (isLast[axis] || in[a] == in[b] || !known[a] || !known[b]) continue;
                        crossingAt[3 * a + axis] = int(crossings.size());
                        const Vec from{along[0][i], along[1][j], along[2][k]};
                        const Vec to{along[0][i + (axis == 0)], along[1][j + (axis == 1)], along[2][k + (axis == 2)]};
                        crossings.push_back({from, to, values[a], values[b],
                                             std::max(std::fabs(values[a]), std::fabs(values[b]))});
                    }
                }
        if (crossings.empty()) return;
        std::vector<Vec> found(crossings.size());
        solve(crossings, found);
        addVertices(found, out);

        bool isWhole = true;
        out.triangles.reserve(6 * found.size());
        constexpr std::size_t x = kSteps[0], y = kSteps[1], z = kSteps[2];
        constexpr std::size_t kCorners[8] = {0, x, y, x + y, z, x + z, y + z, x + y + z};
        for (int k = 0; k < kSide; ++k)
            for (int j = 0; j < kSide; ++j)
                for (int i = 0; i < kSide; ++i) {
                    const std::size_t first = at(i, j, k);
                    unsigned corners = 0;
                    for (unsigned c = 0; c < 8; ++c) corners |= unsigned(in[first + kCorners[c]]) << c;
                    if (corners == 0 || corners == 255) continue;
                    if (countKnown < kAll &&
                        !std::all_of(kCorners, kCorners + 8, [&](std::size_t c) { return known[first + c]; })) {
                        isWhole = false;
                        continue;
                    }
                    const auto& edges = table.triangles[corners];
                    for (std::size_t t = 0; t < edges.size(); t += 3) {
                        int ids[3];
                        for (std::size_t e = 0; e < 3; ++e)
                            ids[e] = crossingAt[3 * (first + kCorners[edges[t + e] / 3]) + edges[t + e] % 3];
                        // It isn't a solution where the value jumps across 0.
                        if (std::any_of(ids, ids + 3, [&](int id) { return !found[std::size_t(id)].finite(); })) {
                            isWhole = false;
                            continue;
                        }
                        for (const int id : ids) out.triangles.push_back(std::uint32_t(id));
                    }
                }
        if (s_.domain) cut(out);
        if (s_.domain || !isWhole) dropUnused(out);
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
    void solve(std::vector<Crossing>& crossings, std::vector<Vec>& found) const {
        // Of the value at the start. That's far less than a pixel, also where the value only just
        // gets to the other side, as with a third power.
        constexpr double kExact = 1e-7;
        std::vector<std::size_t> active(crossings.size());
        for (std::size_t i = 0; i < active.size(); ++i) active[i] = i;
        std::vector<double> values(crossings.size());
        // Where a line between both would be 0
        auto between = [](const Crossing& c) { return c.fa / (c.fa - c.fb); };
        auto evaluateActive = [&] {
            evaluate(s_.x, active.size(), [&](std::size_t i) { return found[active[i]]; }, values.data());
        };
        for (int round = 0; round < 8 && !active.empty(); ++round) {
            for (const std::size_t i : active) {
                const Crossing& c = crossings[i];
                // Sometimes that keeps getting stuck on one side.
                double t = between(c);
                if (round % 3 == 2 || !(t >= 0 && t <= 1)) t = 0.5;
                found[i] = c.a + (c.b - c.a) * t;
            }
            evaluateActive();
            std::size_t left = 0;
            for (std::size_t k = 0; k < active.size(); ++k) {
                const std::size_t i = active[k];
                Crossing& c = crossings[i];
                const double value = values[k];
                if (std::fabs(value) <= kExact * c.start) continue; // done
                active[left++] = i;
                if (std::isnan(value)) continue;
                const bool replacesA = (value >= 0) == (c.fa >= 0);
                if (replacesA) {
                    c.a = found[i], c.fa = value;
                    if (c.side == 1) c.fb /= 2;
                    c.side = 1;
                } else {
                    c.b = found[i], c.fb = value;
                    if (c.side == 2) c.fa /= 2;
                    c.side = 2;
                }
            }
            active.resize(left);
        }
        for (const std::size_t i : active) {
            const Crossing& c = crossings[i];
            const double t = between(c);
            found[i] = c.a + (c.b - c.a) * (t >= 0 && t <= 1 ? t : 0.5);
        }
        evaluateActive();
        for (std::size_t k = 0; k < active.size(); ++k)
            if (!(std::fabs(values[k]) <= 0.5 * crossings[active[k]].start)) found[active[k]] = kNowhere;
    }

    // They face where the value changes the most.
    void addVertices(const std::vector<Vec>& found, Mesh& out) const {
        constexpr double kStep = 0.05; // pixels
        std::vector<double> values(6 * found.size());
        evaluate(s_.x, values.size(), [&](std::size_t i) {
            Vec p = found[i / 6];
            (i % 6 < 2 ? p.x : i % 6 < 4 ? p.y : p.z) += i % 2 ? kStep : -kStep;
            return p;
        }, values.data());
        out.vertices.reserve(found.size());
        for (std::size_t i = 0; i < found.size(); ++i) {
            auto difference = [&](std::size_t axis) {
                const double low = values[6 * i + 2 * axis], high = values[6 * i + 2 * axis + 1];
                // The value is 0 in between.
                return std::isnan(low) ? 2 * high : std::isnan(high) ? -2 * low : high - low;
            };
            out.vertices.push_back(vertex(found[i], normalized({difference(0), difference(1), difference(2)})));
        }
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

Mesh::Line lineBetween(Vec a, Vec b) {
    return {float(a.x), float(a.y), float(a.z), float(b.x), float(b.y), float(b.z)};
}
void addLine(Mesh& out, Vec a, Vec b) { out.lines.push_back(lineBetween(a, b)); }

// From the first of these samples to the last one.
CurvePart plotPart(const SpaceCurve& c, const Frame& f, std::vector<double> t, std::size_t budget) {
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
    constexpr int kDeepest = 12;
    std::vector<Vec> p;
    eval(t, p);
    std::vector<Piece> pieces, done, ends;
    for (std::size_t i = 0; i + 1 < t.size(); ++i) pieces.push_back({t[i], t[i + 1], p[i], p[i + 1], 0});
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
    CurvePart part;
    for (const Piece& s : done) {
        part.lines.push_back(lineBetween(s.a, s.b));
        part.parameters.emplace_back(s.from, s.to);
    }
    return part;
}

// As in 2D, only the ends depend on the range.
void plotCurve(const SpaceCurve& c, const View& view, const Frame& f, double detail, Mesh& out, CurveParts* known) {
    constexpr int kSteps = 16; // in each part, at first
    const std::size_t budget = std::size_t(60000 * std::max(detail, 0.25)) / 12; // some need more than others
    const PartedRange range(c.from, c.to);
    const auto parts = partsOf(known, {c.x, c.y, c.z, view, detail, range.origin, range.length}, range, [&](std::int64_t i) {
        std::vector<double> samples;
        for (int k = 0; k <= kSteps; ++k) samples.push_back(range.at(i, k, kSteps));
        return plotPart(c, f, std::move(samples), budget);
    });
    std::vector<std::pair<double, double>> parameters;
    joinParts(parts, &CurvePart::lines, range, [&](Mesh::Line& line, bool second, double t) {
        const Vec p = f.pixels(c.x(t, t), c.y(t, t), c.z(t, t));
        if (!p.finite()) return false;
        float* to = second ? &line.bx : &line.ax;
        to[0] = float(p.x), to[1] = float(p.y), to[2] = float(p.z);
        return isInside(p);
    }, out.lines, parameters);
}

// ---------------------------------------------------------------- shapes

void plotSphere(const Shape& s, const Frame& f, double detail, Mesh& out) {
    const SpacePoint c = s.points[0];
    const GridEval eval = [&](const double* u, const double* v, Vec* p, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) {
            const double r = s.size * std::sin(v[i]);
            p[i] = f.pixels(c[0] + r * std::cos(u[i]), c[1] + r * std::sin(u[i]),
                            c[2] + s.size * std::cos(v[i]));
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

// The part of an endless line or ray that's in the cube
void plotStraight(const Shape& s, const Frame& f, Mesh& out) {
    const Vec a = f.pixels(s.points[0][0], s.points[0][1], s.points[0][2]);
    const Vec b = f.pixels(s.points[1][0], s.points[1][1], s.points[1][2]);
    const Vec along = normalized(b - a);
    if (!a.finite() || !b.finite() || !(dot(along, along) > 0)) return;
    constexpr double kEndless = std::numeric_limits<double>::infinity();
    double from = s.type == Shape::Ray ? 0 : -kEndless, to = kEndless;
    for (int axis = 0; axis < 3; ++axis) {
        const double p = (-kHalf - a[axis]) / along[axis], q = (kHalf - a[axis]) / along[axis];
        if (along[axis] == 0) {
            if (std::fabs(a[axis]) > kHalf) return;
            continue;
        }
        from = std::max(from, std::min(p, q)), to = std::min(to, std::max(p, q));
    }
    if (from < to) addLine(out, a + along * from, a + along * to);
}

// As in the plane, a part of a circle around the corner, or a square if it's a right angle
void plotAngle(const Shape& s, const Frame& f, Mesh& out) {
    auto pixels = [&](const SpacePoint& p) { return f.pixels(p[0], p[1], p[2]); };
    const Vec corner = pixels(s.points[1]);
    if (!corner.finite()) return;
    auto direction = [&](std::size_t i) {
        return Vec{s.points[i][0] - s.points[1][0], s.points[i][1] - s.points[1][1], s.points[i][2] - s.points[1][2]};
    };
    const Vec u = normalized(direction(0)), c = direction(2);
    Vec v = normalized(c - u * dot(c, u));
    if (!(dot(v, v) > 0)) // it's straight, so any side will do
        v = normalized(cross(u, std::fabs(u.z) < 0.9 ? Vec{0, 0, 1} : Vec{1, 0, 0}));
    // Each axis can have another scale.
    auto toward = [&](double radians) {
        const Vec at = u * std::cos(radians) + v * std::sin(radians);
        const SpacePoint p{s.points[1][0] + at.x, s.points[1][1] + at.y, s.points[1][2] + at.z};
        return normalized(pixels(p) - corner);
    };
    constexpr double kRadius = 40, kSquare = 24;
    std::vector<Vec> edge;
    if (std::fabs(std::fabs(s.size) - std::numbers::pi / 2) < 1e-9) {
        const Vec a = toward(0) * kSquare, b = toward(s.size) * kSquare;
        edge = {corner + a, corner + a + b, corner + b};
    } else {
        const int parts = std::clamp(int(std::ceil(std::fabs(s.size) * 8)), 1, 100);
        for (int i = 0; i <= parts; ++i) edge.push_back(corner + toward(s.size * i / parts) * kRadius);
    }
    const Vec normal = normalized(cross(edge.front() - corner, edge[1] - corner));
    const auto first = std::uint32_t(out.vertices.size());
    out.vertices.push_back(vertex(corner, normal));
    for (const Vec& p : edge) out.vertices.push_back(vertex(p, normal));
    for (std::uint32_t i = 1; i < edge.size(); ++i) {
        addLine(out, edge[i - 1], edge[i]);
        out.triangles.insert(out.triangles.end(), {first, first + i, first + i + 1});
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

void plotFlat(const Curve& curve, const View& view, const Frame& f, double detail, Mesh& out, CurveParts* known) {
    const double level = f.pixel(2, 0);
    if (!(std::fabs(level) <= kHalf)) return;
    Curve flat = curve;
    flat.space = {};
    // Plots extend beyond the view, which would be outside of the cube.
    constexpr double kSize = (kSpacePixels + 2) / (1 + 2 * kOverscan);
    const View above{view.cx, view.cy, view.unitsX, view.unitsY, kSize, kSize};
    const Geometry g = plot(flat, above, detail, known);
    const double dx = (g.originX - view.cx) / view.unitsX, dy = (g.originY - view.cy) / view.unitsY;
    auto put = [&](const Vertex& v) {
        out.triangles.push_back(std::uint32_t(out.vertices.size()));
        out.vertices.push_back(vertex({v.x + dx, v.y + dy, level}, {0, 0, 1}));
    };
    auto same = [](const Vertex& a, const Vertex& b) { return a.x == b.x && a.y == b.y; };
    out.triangles.reserve(g.triangles.size());
    out.lines.reserve(g.segments.size());
    for (std::size_t i = 0; i < g.triangles.size(); i += 3) {
        const Vertex* t = &g.triangles[i];
        // Most continue from the one before, around the same corner.
        if (i > 0 && same(t[0], t[-3]) && same(t[1], t[-1])) {
            const std::size_t end = out.triangles.size();
            const std::uint32_t around = out.triangles[end - 3], last = out.triangles[end - 1];
            out.triangles.insert(out.triangles.end(), {around, last});
        } else {
            put(t[0]), put(t[1]);
        }
        put(t[2]);
    }
    for (const Segment& s : g.segments) {
        if (s.kind == kFilled) {
            for (const Vertex& v : {Vertex{s.ax, s.ay}, {s.bx, s.ay}, {s.bx, s.by},
                                    {s.ax, s.ay}, {s.bx, s.by}, {s.ax, s.by}})
                put(v);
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
    // include(i, extent) is for each of `count` things, of which `together` share an extent.
    auto measure = [](std::vector<Mesh::Extent>& extents, std::size_t count, std::size_t together, auto include) {
        extents.resize((count + together - 1) / together);
        constexpr std::size_t kPart = 64;
        parallelFor((extents.size() + kPart - 1) / kPart, [&](std::size_t part) {
            for (std::size_t e = part * kPart; e < std::min((part + 1) * kPart, extents.size()); ++e) {
                constexpr float kMost = std::numeric_limits<float>::infinity();
                Mesh::Extent extent{{kMost, kMost, kMost}, {-kMost, -kMost, -kMost}};
                for (std::size_t i = e * together; i < std::min((e + 1) * together, count); ++i) include(i, extent);
                extents[e] = extent;
            }
        });
    };
    auto include = [](Mesh::Extent& e, float x, float y, float z) {
        const float at[] = {x, y, z};
        for (int axis = 0; axis < 3; ++axis) {
            e.low[axis] = std::min(e.low[axis], at[axis]);
            e.high[axis] = std::max(e.high[axis], at[axis]);
        }
    };
    measure(mesh.extents, mesh.triangles.size(), 3 * Mesh::kTogether, [&](std::size_t i, Mesh::Extent& e) {
        const Mesh::Vertex& v = mesh.vertices[mesh.triangles[i]];
        include(e, v.x, v.y, v.z);
    });
    measure(mesh.lineExtents, mesh.lines.size(), Mesh::kLinesTogether, [&](std::size_t i, Mesh::Extent& e) {
        const Mesh::Line& l = mesh.lines[i];
        include(e, l.ax, l.ay, l.az), include(e, l.bx, l.by, l.bz);
    });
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

Geometry plotSpace(const Curve& curve, const View& view, double detail, CurveParts* known) {
    Geometry g;
    g.space = true;
    g.originX = view.cx, g.originY = view.cy, g.originZ = view.cz;
    g.unitsX = view.unitsX, g.unitsY = view.unitsY, g.unitsZ = view.unitsZ;
    const Frame f(view);
    const Space& s = curve.space;
    const bool hasFlat = curve.lines() > 0 || !curve.regions.empty();
    const bool isSolid = !s.solids.empty();
    const std::size_t solids = s.surfaces.size(), curves = solids + s.solids.size(),
                      shapes = curves + s.curves.size(), flat = shapes + s.shapes.size();
    std::vector<Mesh> parts(flat + hasFlat);
    parallelFor(parts.size(), [&](std::size_t i) {
        Mesh& out = parts[i];
        if (i < solids) {
            const Surface& surface = s.surfaces[i];
            if (surface.flat && plotPlane(surface, f, out)) {
            } else if (surface.type == Surface::Height) plotHeight(surface, f, detail, out);
            else if (surface.type == Surface::Parametric) plotParametric(surface, f, detail, out);
            else ImplicitMesher(surface, f, detail).run(out);
        } else if (i < curves) {
            plotCaps(s.solids[i - solids], f, detail, out);
        } else if (i < shapes) {
            plotCurve(s.curves[i - curves], view, f, detail, out, known);
        } else if (i < flat) {
            const Shape& shape = s.shapes[i - shapes];
            if (shape.type == Shape::Sphere) plotSphere(shape, f, detail, out);
            else if (shape.type == Shape::Arrow) plotArrow(shape, f, out);
            else if (shape.type == Shape::Line || shape.type == Shape::Ray) plotStraight(shape, f, out);
            else if (shape.type == Shape::Angle) plotAngle(shape, f, out);
            else plotPolygon(shape, f, out);
        } else {
            plotFlat(curve, view, f, detail, out, known);
        }
        if (i < flat) measureRuns(out.lines);
        const bool isAngle = i >= shapes && i < flat && s.shapes[i - shapes].type == Shape::Angle;
        for (Mesh::Vertex& v : out.vertices) v.isFill = i >= flat || isSolid || isAngle;
    });
    if (parts.size() == 1) g.mesh = std::move(parts[0]);
    else append(g.mesh, parts);
    measureExtents(g.mesh);
    return g;
}

} // namespace desmic
