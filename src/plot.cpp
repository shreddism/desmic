#include "plot.h"

#include "curve_parts.h"
#include "parallel.h"
#include "ranges.h"
#include "surface.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <numeric>
#include <span>
#include <utility>
#include <vector>

namespace desmic {
namespace {

struct Vec {
    double x, y;
    bool finite() const { return std::isfinite(x) && std::isfinite(y); }
};
struct Rect {
    double x0, y0, x1, y1;
    bool contains(Vec p) const { return p.x >= x0 && p.x <= x1 && p.y >= y0 && p.y <= y1; }
};
Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y}; }
Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y}; }
Vec operator*(Vec a, double k) { return {a.x * k, a.y * k}; }
double distance(Vec a, Vec b) { return std::hypot(a.x - b.x, a.y - b.y); }
Vec middle(Vec a, Vec b) { return {0.5 * (a.x + b.x), 0.5 * (a.y + b.y)}; }
Vec between(Vec a, Vec b, double t) { return {a.x + t * (b.x - a.x), a.y + t * (b.y - a.y)}; }

// Liang-Barsky. Returns which part of the line is left, as fractions of its length.
std::optional<std::pair<double, double>> clip(const Rect& r, Vec a, Vec b) {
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
    return std::pair(t0, t1);
}

// Clipping in double precision keeps near-vertical lines through poles from losing their
// direction when stored as floats.
std::optional<std::pair<double, double>> addClipped(std::vector<Segment>& out, const Rect& r, Vec a, Vec b) {
    if (r.contains(a) && r.contains(b)) { // as most are
        out.push_back({float(a.x), float(a.y), float(b.x), float(b.y)});
        return std::pair(0.0, 1.0);
    }
    const auto part = clip(r, a, b);
    if (!part) return part;
    const Vec p = between(a, b, part->first), q = between(a, b, part->second);
    out.push_back({float(p.x), float(p.y), float(q.x), float(q.y)});
    return part;
}

// Programs work on this many values at a time, so dividing them elsewhere would be slower.
constexpr std::size_t kBlock = 256;
std::size_t blocksOf(std::size_t n) { return (n + kBlock - 1) / kBlock; }

void evalAll(const Program& f, const double* x, const double* y, double* out, std::size_t n) {
    parallelFor(blocksOf(n), [&](std::size_t i) {
        const std::size_t at = i * kBlock;
        f.eval(x + at, y + at, out + at, std::min(kBlock, n - at));
    });
}

// ---------------------------------------------------------------- sampled curves

struct SamplerOptions {
    int maxDepth;
    int minCullDepth; // how finely to look before trusting that a piece is off screen
    int budget;       // evaluations; bounds the cost of curves that are noise at this zoom
};

// Draws a curve given as a function from a number to a position in pixels,
// starting from evenly spaced samples and adding more where they're needed.
// eval(u, p) has to put the positions for all of u into p. Evaluating many at once is much
// faster, so a group of intervals is refined together, one level after the other. Threads
// share the work by each taking a part of the curve, with its own copy of eval.
template <class Eval>
class CurveSampler {
public:
    // Leaves out the intervals that are true in `done`, unless that's empty.
    CurveSampler(Eval eval, const Rect& bounds, SamplerOptions options, Geometry& out,
                 bool keepParameters, const std::vector<char>& done)
        : eval_(std::move(eval)), bounds_(bounds), options_(options), budget_(options.budget),
          out_(out), keepParameters_(keepParameters), done_(done) {}

    void run(const std::vector<double>& u) {
        std::vector<Vec> p(u.size());
        eval_(u, p);
        // Always the same parts, so that the result doesn't depend on the number of threads.
        // Usually some need more than their share of the budget, and others less.
        constexpr std::size_t kParts = 16;
        SamplerOptions options = options_;
        options.budget /= 10;
        std::array<Geometry, kParts> parts;
        const std::size_t n = u.size() - 1;
        parallelFor(kParts, [&](std::size_t i) {
            CurveSampler(eval_, bounds_, options, parts[i], keepParameters_, done_)
                .drawPart(u, p, i * n / kParts, (i + 1) * n / kParts);
        });
        for (const Geometry& g : parts) {
            out_.segments.insert(out_.segments.end(), g.segments.begin(), g.segments.end());
            out_.parameters.insert(out_.parameters.end(), g.parameters.begin(), g.parameters.end());
        }
    }

    // Without the first and the last interval, which only tell how it goes on there.
    void runInside(const std::vector<double>& u) {
        std::vector<Vec> p(u.size());
        eval_(u, p);
        drawPart(u, p, 1, u.size() - 2);
    }

private:
    // The intervals from u[begin] to u[end], whose positions are in p.
    void drawPart(const std::vector<double>& u, const std::vector<Vec>& p, std::size_t begin,
                  std::size_t end) {
        // Most intervals are straight at pixel scale; only look closer at the rest.
        auto bent = [&](std::size_t i) {
            if (i == 0 || i + 1 >= p.size()) return false;
            const double dx = p[i - 1].x - 2 * p[i].x + p[i + 1].x;
            const double dy = p[i - 1].y - 2 * p[i].y + p[i + 1].y;
            return !(dx * dx + dy * dy < 0.25);
        };
        std::vector<std::size_t> refined; // intervals that the first pieces are from
        std::size_t drawn = begin;
        auto drawUntil = [&](std::size_t last) {
            refine();
            std::size_t next = 0;
            for (; drawn < last; ++drawn) {
                if (next < refined.size() && refined[next] == drawn)
                    drawPieces(int(next++));
                else if (p[drawn].finite() && p[drawn + 1].finite() && !isDone(drawn))
                    line(u[drawn], p[drawn], u[drawn + 1], p[drawn + 1]);
            }
            refined.clear();
            pieces_.clear();
        };
        bool bent0 = bent(begin);
        for (std::size_t i = begin; i < end; ++i) {
            const bool ok0 = p[i].finite(), ok1 = p[i + 1].finite(), bent1 = bent(i + 1);
            if (!isDone(i) && (ok0 != ok1 || (ok0 && (bent0 || bent1)))) {
                refined.push_back(i);
                pieces_.push_back({u[i], u[i + 1], p[i], p[i + 1]});
                if (refined.size() == kGroup) drawUntil(i + 1);
            } else if (refined.empty()) {
                // Nothing before this is waiting, so it can be drawn right away.
                if (ok0 && !isDone(i)) line(u[i], p[i], u[i + 1], p[i + 1]);
                drawn = i + 1;
            }
            bent0 = bent1;
        }
        drawUntil(end);
    }

    // Intervals refined together. Up to here, more is faster; beyond, their pieces no longer
    // fit into the cache.
    static constexpr std::size_t kGroup = 32;
    // Searches for edges or jumps at the same time
    static constexpr std::size_t kSearches = 256;
    static constexpr int kSearchSteps = 30;

    // Part of the curve, drawn as a line if it isn't divided further. The pieces of an interval
    // are linked in the order they're drawn in.
    struct Piece {
        double u0, u1;
        Vec p0, p1;
        int next = -1;
        bool shown = true;
    };

    bool isDone(std::size_t interval) const { return !done_.empty() && done_[interval]; }

    void line(double u0, Vec p0, double u1, Vec p1) {
        const auto part = addClipped(out_.segments, bounds_, p0, p1);
        if (part && keepParameters_)
            out_.parameters.emplace_back(u0 + part->first * (u1 - u0),
                                         u0 + part->second * (u1 - u0));
    }

    void drawPieces(int first) {
        for (int i = first; i >= 0; i = pieces_[i].next) {
            const Piece& s = pieces_[i];
            if (s.shown) line(s.u0, s.p0, s.u1, s.p1);
        }
    }

    bool offscreenTogether(Vec a, Vec b) const {
        return (a.x < bounds_.x0 && b.x < bounds_.x0) || (a.x > bounds_.x1 && b.x > bounds_.x1) ||
               (a.y < bounds_.y0 && b.y < bounds_.y0) || (a.y > bounds_.y1 && b.y > bounds_.y1);
    }

    // Puts the positions for at_ into found_.
    void evalAll() {
        budget_ -= int(at_.size());
        found_.resize(at_.size());
        if (!at_.empty()) eval_(at_, found_);
    }

    // Ends piece i at u0 and starts another one at u1, which may be the same place.
    int cut(int i, double u0, Vec p0, double u1, Vec p1) {
        const Piece s = pieces_[i];
        const int added = int(pieces_.size());
        pieces_.push_back({u1, s.u1, p1, s.p1, s.next});
        pieces_[i] = {s.u0, u0, s.p0, p0, added};
        return added;
    }

    // Divides pieces_ until they're straight.
    void refine() {
        pending_.resize(pieces_.size());
        std::iota(pending_.begin(), pending_.end(), 0);
        edges_.clear();
        jumps_.clear();
        for (int depth = 0; !pending_.empty(); ++depth) {
            divided_.clear();
            at_.clear();
            for (int i : pending_) {
                Piece& s = pieces_[i];
                const bool ok0 = s.p0.finite(), ok1 = s.p1.finite();
                if (ok0 != ok1) {
                    edges_.push_back(i);
                } else if (!ok0 || (depth >= options_.minCullDepth &&
                                    offscreenTogether(s.p0, s.p1))) {
                    s.shown = false;
                } else if (depth == options_.maxDepth || budget_ <= int(at_.size())) {
                    jumps_.push_back(i);
                } else {
                    divided_.push_back(i);
                    at_.push_back(0.5 * (s.u0 + s.u1));
                }
            }
            evalAll();
            pending_.clear();
            for (std::size_t k = 0; k < divided_.size(); ++k) {
                const int i = divided_[k];
                const Vec pm = found_[k];
                // The first levels always split, since one midpoint can agree by chance.
                const bool straight =
                    depth >= 2 && distance(pm, middle(pieces_[i].p0, pieces_[i].p1)) < 0.1;
                const int added = cut(i, at_[k], pm, at_[k], pm);
                if (!straight) pending_.push_back(i), pending_.push_back(added);
            }
        }
        for (std::size_t i = 0; i < edges_.size(); i += kSearches)
            findEdges(std::span(edges_).subspan(i, std::min(kSearches, edges_.size() - i)));
        for (std::size_t i = 0; i < jumps_.size(); i += kSearches)
            findJumps(std::span(jumps_).subspan(i, std::min(kSearches, jumps_.size() - i)));
    }

    // The curve is defined at only one end, e.g. sqrt(x) near 0: find where it stops.
    void findEdges(std::span<int> pieces) {
        // Start at the end where it's defined.
        for (int i : pieces) {
            Piece& s = pieces_[i];
            if (!s.p0.finite()) std::swap(s.u0, s.u1), std::swap(s.p0, s.p1);
        }
        for (int step = 0; step < kSearchSteps; ++step) {
            at_.clear();
            for (int i : pieces) at_.push_back(0.5 * (pieces_[i].u0 + pieces_[i].u1));
            evalAll();
            for (std::size_t k = 0; k < pieces.size(); ++k) {
                const Vec pm = found_[k];
                if (pm.finite()) pieces[k] = cut(pieces[k], at_[k], pm, at_[k], pm);
                else pieces_[pieces[k]].u1 = at_[k];
            }
        }
        for (int i : pieces) pieces_[i].shown = false;
    }

    // Still not straight at the finest level: either steep or discontinuous. Home
    // in on the biggest change; across a jump or pole it doesn't shrink.
    void findJumps(std::span<const int> pieces) {
        searches_.clear();
        for (int i : pieces) {
            const Piece& s = pieces_[i];
            const double change = distance(s.p0, s.p1);
            if (change >= 1 && budget_ > 0) searches_.push_back({i, change, s.u0, s.u1, s.p0, s.p1});
        }
        for (int step = 0; step < kSearchSteps && !searches_.empty(); ++step) {
            at_.clear();
            for (const Search& s : searches_) at_.push_back(0.5 * (s.a + s.b));
            evalAll();
            std::size_t left = 0;
            for (std::size_t k = 0; k < searches_.size(); ++k) {
                Search s = searches_[k];
                const Vec pm = found_[k];
                if (!pm.finite()) {
                    cut(s.piece, s.a, s.pa, s.b, s.pb);
                    continue;
                }
                if (distance(pm, s.pa) > distance(s.pb, pm)) s.b = at_[k], s.pb = pm;
                else s.a = at_[k], s.pa = pm;
                if (!(distance(s.pa, s.pb) < 0.4 * s.change)) searches_[left++] = s;
            }
            searches_.resize(left);
        }
        for (const Search& s : searches_) cut(s.piece, s.a, s.pa, s.b, s.pb);
    }

    // The biggest change within a piece, so far between a and b
    struct Search {
        int piece;
        double change, a, b;
        Vec pa, pb;
    };

    Eval eval_;
    Rect bounds_;
    SamplerOptions options_;
    int budget_;
    Geometry& out_;
    bool keepParameters_;
    const std::vector<char>& done_;

    std::vector<Piece> pieces_;
    std::vector<int> pending_, divided_, edges_, jumps_;
    std::vector<Search> searches_;
    std::vector<double> at_;
    std::vector<Vec> found_;
};

// Where the phase of a sine goes through a whole period within one of the intervals between
// samples, a curve reaches everything between its lowest and highest value there. So rather than
// following it up and down, this draws rectangles. Returns which intervals are done that way.
template <class Eval>
std::vector<char> drawBands(const Boundary& b, const Eval& eval, const std::vector<double>& samples,
                            const Rect& bounds, Geometry& g) {
    const bool swapped = b.type == Boundary::XofY;
    const std::size_t n = samples.size() - 1;
    std::vector<double> in(n + 1), values(n + 1);
    for (std::size_t i = 0; i <= n; ++i)
        in[i] = swapped ? g.worldY(samples[i]) : g.worldX(samples[i]);
    struct Interval {
        double phase = 0, change = 0; // of the fastest sine: at the beginning, and until the end
        int fast = 0;                 // how many of them change noticeably
    };
    std::vector<Interval> intervals(n);
    for (const Program& p : b.waves.phases) {
        evalAll(p, in.data(), in.data(), values.data(), n + 1);
        for (std::size_t i = 0; i < n; ++i) {
            const double change = values[i + 1] - values[i];
            Interval& interval = intervals[i];
            interval.fast += !(std::fabs(change) < 0.5);
            if (!(std::fabs(change) <= std::fabs(interval.change)))
                interval.phase = values[i], interval.change = change;
        }
    }
    constexpr double kTurn = 2 * std::numbers::pi;
    auto isDense = [&](std::size_t i) {
        return std::fabs(intervals[i].change) >= kTurn && std::isfinite(intervals[i].change);
    };
    std::vector<std::size_t> dense;
    for (std::size_t i = 0; i < n; ++i)
        if (isDense(i)) dense.push_back(i);
    if (dense.empty()) return {};
    for (const Program& p : b.waves.divisors) {
        evalAll(p, in.data(), in.data(), values.data(), n + 1);
        std::erase_if(dense, [&](std::size_t i) { return !(values[i] * values[i + 1] > 0); });
    }

    // Multiples of a sixteenth of a turn have the extremes of sin(x), sin(x)cos(x) and so on, so
    // these find them exactly. If they grow or shrink meanwhile, the first and last turn have the
    // largest. With several sines, it takes many samples to come across all combinations, and an
    // uneven distance so that they don't fall in step.
    auto samplesIn = [&](std::size_t i) { return intervals[i].fast > 1 ? 256 : 32; };
    std::vector<std::pair<double, double>> range(dense.size());
    constexpr std::size_t kTogether = 16;
    parallelFor((dense.size() + kTogether - 1) / kTogether, [&](std::size_t block) {
        Eval evalHere = eval;
        std::vector<double> u;
        std::vector<Vec> p;
        const std::size_t first = block * kTogether;
        const std::size_t last = std::min(first + kTogether, dense.size());
        for (std::size_t k = first; k < last; ++k) {
            const Interval& interval = intervals[dense[k]];
            const double start = samples[dense[k]], length = samples[dense[k] + 1] - start;
            const double turn = kTurn / std::fabs(interval.change); // as a part of the interval
            const int count = samplesIn(dense[k]);
            const bool rising = interval.change > 0;
            for (int s = 0; s < count; ++s) {
                double at;
                if (interval.fast > 1) {
                    at = (s + std::fmod(s * std::numbers::phi, 1.0)) / count;
                } else {
                    // How far it is to this phase, going into the interval from one of its ends
                    const bool fromEnd = s >= 16;
                    const double end = interval.phase + (fromEnd ? interval.change : 0);
                    const double ahead = (s % 16) * (kTurn / 16) - end;
                    const double way = std::fmod(rising != fromEnd ? ahead : -ahead, kTurn);
                    at = (way < 0 ? way + kTurn : way) / kTurn * turn;
                    if (fromEnd) at = 1 - at;
                }
                u.push_back(start + at * length);
            }
        }
        p.resize(u.size());
        evalHere(u, p);
        const Vec* next = p.data();
        for (std::size_t k = first; k < last; ++k) {
            double low = 1e300, high = -1e300;
            for (int s = samplesIn(dense[k]); s > 0; --s, ++next) {
                const double value = swapped ? next->x : next->y;
                if (std::isnan(value)) low = kNaN; // and it stays that way
                low = value < low ? value : low, high = value > high ? value : high;
            }
            range[k] = {low, high};
        }
    });

    // Neighbors that look the same become a single rectangle.
    const double least = swapped ? bounds.x0 : bounds.y0, most = swapped ? bounds.x1 : bounds.y1;
    auto isSame = [](double a, double b) { return std::fabs(a - b) < 0.05; };
    std::vector<char> done(n);
    for (std::size_t k = 0, next; k < dense.size(); k = next) {
        const auto [low, high] = range[k];
        next = k + 1;
        if (std::isnan(low)) continue; // it isn't defined everywhere
        while (next < dense.size() && dense[next] == dense[next - 1] + 1 &&
               isSame(range[next].first, low) && isSame(range[next].second, high))
            ++next;
        for (std::size_t i = dense[k]; i <= dense[next - 1]; ++i) done[i] = true;
        const float from = float(samples[dense[k]]), to = float(samples[dense[next - 1] + 1]);
        const float a = float(std::max(low, least)), z = float(std::min(high, most));
        if (a > z) continue;
        g.segments.push_back(swapped ? Segment{a, from, z, to, 0, kFilled}
                                     : Segment{from, a, to, z, 0, kFilled});
    }
    return done;
}

// y = f(x), or x = f(y)
void plotFunction(const Boundary& b, Geometry& g, const Rect& bounds, double detail) {
    const Program& f = b.function;
    const bool swapped = b.type == Boundary::XofY;
    const double step = std::max(1.0, 1 / detail); // more detail is only for what's between
    const double lo = std::floor((swapped ? bounds.y0 : bounds.x0) / step) * step;
    const double hi = std::ceil(swapped ? bounds.y1 : bounds.x1);
    auto position = [&](double u, double value) {
        return swapped ? Vec{g.pixelX(value), u} : Vec{u, g.pixelY(value)};
    };
    auto input = [&](double u) { return swapped ? g.worldY(u) : g.worldX(u); };
    std::vector<double> samples(static_cast<std::size_t>(std::ceil((hi - lo) / step)) + 1);
    for (std::size_t i = 0; i < samples.size(); ++i) samples[i] = lo + double(i) * step;
    auto eval = [&, in = std::vector<double>(), values = std::vector<double>()](
                    const std::vector<double>& u, std::vector<Vec>& p) mutable {
        in.resize(u.size()), values.resize(u.size());
        for (std::size_t i = 0; i < u.size(); ++i) in[i] = input(u[i]);
        evalAll(f, in.data(), in.data(), values.data(), u.size());
        for (std::size_t i = 0; i < u.size(); ++i) p[i] = position(u[i], values[i]);
    };
    std::vector<char> done;
    if (!b.waves.phases.empty()) done = drawBands(b, eval, samples, bounds, g);
    CurveSampler(eval, bounds, {7, 0, int(300000 * detail * detail)}, g, false, done).run(samples);
}

// Many curves repeat, like r = cos(3θ) after half a turn. Drawing them once saves
// time, and keeps dashes from landing in each other's gaps. Returns the shortened end.
double withoutRepeats(const Parametric& c) {
    constexpr int kSamples = 64;
    const int halfTurns = int(std::min(200.0, (c.to - c.from) / c.halfTurn));
    if (halfTurns < 2) return c.to;
    auto same = [](double x, double y, double x2, double y2) {
        if (std::isnan(x)) return std::isnan(x2);
        return std::fabs(x - x2) + std::fabs(y - y2) < 1e-9 * (1 + std::fabs(x) + std::fabs(y));
    };
    // A single position rules out most of them.
    std::vector<double> t, x2(kSamples), y2(kSamples);
    for (int k = 0; k < halfTurns; ++k) t.push_back(c.from + (0.01 + k) * c.halfTurn);
    std::vector<double> x(t.size()), y(t.size());
    evalAll(c.x, t.data(), t.data(), x.data(), t.size());
    evalAll(c.y, t.data(), t.data(), y.data(), t.size());
    std::vector<int> candidates;
    for (int k = 1; k < halfTurns; ++k)
        if (same(x[0], y[0], x[std::size_t(k)], y[std::size_t(k)])) candidates.push_back(k);
    t.resize(kSamples), x.resize(kSamples), y.resize(kSamples);
    for (const int k : candidates) {
        const double period = k * c.halfTurn, rest = c.to - c.from - period;
        auto sample = [&](double offset, std::vector<double>& xs, std::vector<double>& ys) {
            for (int i = 0; i < kSamples; ++i)
                t[i] = c.from + offset + rest * (i + 0.37) / kSamples;
            c.x.eval(t.data(), t.data(), xs.data(), kSamples);
            c.y.eval(t.data(), t.data(), ys.data(), kSamples);
        };
        sample(0, x, y);
        sample(period, x2, y2);
        int i = 0;
        while (i < kSamples && same(x[i], y[i], x2[i], y2[i])) ++i;
        if (i == kSamples) return c.from + period;
    }
    return c.to;
}

void plotLine(const Parametric& c, Geometry& g, const Rect& bounds) {
    auto at = [&](double t) { return Vec{g.pixelX(c.x(t, t)), g.pixelY(c.y(t, t))}; };
    const Vec a = at(c.from), b = at(c.to);
    if (!a.finite() || !b.finite()) return;
    const auto part = clip(bounds, a, b);
    if (!part) return;
    // A single segment would do for drawing it, but `intersections` needs short ones.
    const auto [first, last] = *part;
    const int n = int(std::ceil(std::clamp((last - first) * distance(a, b) / 4, 1.0, 1e4)));
    auto place = [&](int i) { return first + (last - first) * i / n; };
    for (int i = 0; i < n; ++i) {
        const double s = place(i), e = place(i + 1);
        const Vec p = between(a, b, s), q = between(a, b, e);
        g.segments.push_back({float(p.x), float(p.y), float(q.x), float(q.y)});
        g.parameters.emplace_back(c.from + s * (c.to - c.from), c.from + e * (c.to - c.from));
    }
}

// A curve that's small on the screen has many samples in each pixel. Joining what's too short to see
// leaves less to draw, and far fewer pairs for `intersections` to compare.
void joinShort(std::vector<Segment>& segments, std::vector<std::pair<double, double>>& parameters) {
    constexpr float kShort = 0.25f; // pixels
    auto isShort = [](const Segment& s) { return std::fabs(s.bx - s.ax) < kShort && std::fabs(s.by - s.ay) < kShort; };
    std::size_t kept = 0;
    for (std::size_t i = 0; i < segments.size(); ++i) {
        const Segment s = segments[i];
        if (kept > 0) {
            Segment& last = segments[kept - 1];
            const Segment both{last.ax, last.ay, s.bx, s.by};
            if (last.bx == s.ax && last.by == s.ay && isShort(last) && isShort(both)) {
                last = both;
                parameters[kept - 1].second = parameters[i].second;
                continue;
            }
        }
        segments[kept] = s, parameters[kept] = parameters[i];
        ++kept;
    }
    segments.resize(kept), parameters.resize(kept);
}

// Samples are at the same places for any range, and only the ends are calculated for this one.
void plotParametric(const Parametric& c, Geometry& g, const View& view, const Rect& bounds, double detail,
                    CurveParts* known) {
    if (c.straight && !g.logX && !g.logY) return plotLine(c, g, bounds);
    const PartedRange range(c.from, withoutRepeats(c));
    // At least 1000 for all of the curve, and 10 for each unit of the parameter, up to a limit
    const double most = std::clamp(range.length * PartedRange::kMost * 10, 2048.0, 32768.0);
    const int count = std::max(1, int(std::bit_ceil(unsigned(most)) / PartedRange::kMost * std::min(1.0, detail)));
    // Usually some parts need more than their share, and others less.
    const SamplerOptions options{12, 3, int(200000 * detail * detail) / 12};
    auto eval = [&, x = std::vector<double>(), y = std::vector<double>()](
                    const std::vector<double>& t, std::vector<Vec>& p) mutable {
        x.resize(t.size()), y.resize(t.size());
        evalAll(c.x, t.data(), t.data(), x.data(), t.size());
        evalAll(c.y, t.data(), t.data(), y.data(), t.size());
        for (std::size_t i = 0; i < t.size(); ++i) p[i] = {g.pixelX(x[i]), g.pixelY(y[i])};
    };
    const auto parts = partsOf(known, {c.x, c.y, {}, view, detail, range.origin, range.length}, range, [&](std::int64_t i) {
        std::vector<double> samples;
        for (int k = -1; k <= count + 1; ++k) samples.push_back(range.at(i, k, count));
        Geometry part;
        CurveSampler(eval, bounds, options, part, true, {}).runInside(samples);
        joinShort(part.segments, part.parameters);
        return CurvePart{std::move(part.segments), {}, std::move(part.parameters)};
    });
    joinParts(parts, &CurvePart::segments, range, [&](Segment& s, bool second, double t) {
        Vec p{g.pixelX(c.x(t, t)), g.pixelY(c.y(t, t))};
        if (p.finite()) (second ? s.bx : s.ax) = float(p.x), (second ? s.by : s.ay) = float(p.y);
        return bounds.contains(p);
    }, g.segments, g.parameters);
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

// Samples in a row and in a column of a tile, at least. The largest have 8 times as many.
constexpr int kTile = 8;

// What's in the tiles of a grid: only values below 0, only others, or possibly both.
enum class Tile : char { Outside, Inside, Mixed };

// Mostly, a range for all values in a tile is enough to tell. That's calculated for large tiles
// first, and then for the parts of those where it isn't enough.
std::vector<Tile> classify(const Program& f, const std::vector<double>& xs,
                           const std::vector<double>& ys, int across, int down) {
    std::vector<Tile> tiles(std::size_t(across) * std::size_t(down), Tile::Mixed);
    if (!f.hasRange) return tiles;
    struct Square {
        int x, y; // in tiles
    };
    std::vector<Square> squares, smaller;
    for (int y = 0; y < down; y += 8)
        for (int x = 0; x < across; x += 8) squares.push_back({x, y});
    for (int size = 8; size > 0 && !squares.empty() && !stopped(); size /= 2) {
        constexpr std::size_t kTogether = 64;
        std::vector<Range> found(squares.size());
        parallelFor((squares.size() + kTogether - 1) / kTogether, [&](std::size_t i) {
            const std::size_t first = i * kTogether, n = std::min(kTogether, squares.size() - first);
            // Including the samples around it, so that nothing changes on the way there either.
            auto range = [&](const std::vector<double>& at, int tile) {
                const int from = std::max(tile * kTile - 1, 0);
                const int to = std::min((tile + size) * kTile, int(at.size()) - 1);
                return Range{at[std::size_t(from)], at[std::size_t(to)]};
            };
            Range x[kTogether], y[kTogether];
            for (std::size_t k = 0; k < n; ++k)
                x[k] = range(xs, squares[first + k].x), y[k] = range(ys, squares[first + k].y);
            rangesOf(f, x, y, &found[first], n);
        });
        smaller.clear();
        for (std::size_t i = 0; i < squares.size(); ++i) {
            const auto [x, y] = squares[i];
            if (found[i].low >= 0 || found[i].high < 0) {
                const Tile tile = found[i].low >= 0 ? Tile::Inside : Tile::Outside;
                for (int row = y; row < std::min(y + size, down); ++row)
                    std::fill_n(&tiles[std::size_t(row) * std::size_t(across) + std::size_t(x)],
                                std::min(size, across - x), tile);
                continue;
            }
            const int half = size / 2;
            for (const auto& [right, up] : {std::pair(0, 0), {half, 0}, {0, half}, {half, half}})
                if (half > 0 && x + right < across && y + up < down)
                    smaller.push_back({x + right, y + up});
        }
        std::swap(squares, smaller);
    }
    return tiles;
}

// Neighboring tiles of a kind in the same row
struct Run {
    int begin, end; // samples
    Tile tile;
};

// Evaluates f over the view and calls visit(cell) for each cell, row by row, then
// endRow() after each row. Crossings are left at whole edges, to be located later.
// Cells without any mostly come in groups, for which it calls visitSame(first, last, y, inside)
// instead, with the left sides of the first and last one.
template <class Visit, class VisitSame, class EndRow>
std::vector<Edge> march(const Program& f, const Geometry& g, const Rect& bounds, double cell,
                        Visit visit, VisitSame visitSame, EndRow endRow) {
    // The odd offset keeps lines like x = 0 from running exactly along the grid.
    const double startX = bounds.x0 - 0.382 * cell, startY = bounds.y0 - 0.417 * cell;
    const int nx = int((bounds.x1 - startX) / cell) + 2;
    const int ny = int((bounds.y1 - startY) / cell) + 2;

    constexpr int kAhead = 128; // rows evaluated together
    static_assert(kAhead % kTile == 0);
    const std::size_t width = std::size_t(nx);
    std::vector<double> px(nx), worldX(nx), worldY(ny);
    for (int i = 0; i < nx; ++i) {
        px[i] = startX + i * cell;
        worldX[i] = g.worldX(px[i]);
    }
    for (int j = 0; j < ny; ++j) worldY[j] = g.worldY(startY + j * cell);

    const int across = (nx + kTile - 1) / kTile, down = (ny + kTile - 1) / kTile;
    const std::vector<Tile> tiles = classify(f, worldX, worldY, across, down);
    std::vector<Run> runs;
    std::vector<std::size_t> firstRun; // of each row of tiles
    for (int y = 0; y < down; ++y) {
        firstRun.push_back(runs.size());
        for (int x = 0; x < across; ++x) {
            const Tile tile = tiles[std::size_t(y) * std::size_t(across) + std::size_t(x)];
            const int end = std::min((x + 1) * kTile, nx);
            if (x > 0 && runs.back().tile == tile) runs.back().end = end;
            else runs.push_back({x * kTile, end, tile});
        }
    }
    firstRun.push_back(runs.size());
    auto runsAt = [&](int row) {
        const std::size_t first = firstRun[std::size_t(row / kTile)];
        return std::span(runs).subspan(first, firstRun[std::size_t(row / kTile) + 1] - first);
    };

    // The first row is the last one from before. There are only values in mixed tiles.
    std::vector<double> values(width * (kAhead + 1));
    std::vector<char> inside(width * (kAhead + 1));
    auto evaluate = [&](int firstRow, int count) { // into the rows after the first
        std::copy_n(&values[width * kAhead], width, values.begin());
        std::copy_n(&inside[width * kAhead], width, inside.begin());
        // Without ranges, there's no row that needs less work, and values can take long.
        const int together = f.hasRange ? kTile : 1;
        parallelFor(std::size_t((count + together - 1) / together), [&](std::size_t part) {
            const int row = int(part) * together, rows = std::min(together, count - row);
            // Programs take many values at a time, so those of several runs are evaluated together.
            struct Stretch {
                std::size_t at;
                int length;
            };
            Stretch stretches[kBlock];
            double x[kBlock], y[kBlock], out[kBlock];
            std::size_t used = 0;
            int n = 0;
            auto flush = [&] {
                f.eval(x, y, out, std::size_t(n));
                const double* next = out;
                for (const Stretch& s : std::span(stretches, used))
                    for (std::size_t i = s.at; i < s.at + std::size_t(s.length); ++i)
                        values[i] = *next, inside[i] = *next++ >= 0;
                used = 0, n = 0;
            };
            for (const Run& run : runsAt(firstRow + row)) {
                for (int k = 0; k < rows; ++k) {
                    const std::size_t start = std::size_t(row + k + 1) * width;
                    if (run.tile != Tile::Mixed) {
                        std::fill(&inside[start] + run.begin, &inside[start] + run.end,
                                  run.tile == Tile::Inside);
                        continue;
                    }
                    for (int i = run.begin, length; i < run.end; i += length) {
                        length = std::min(run.end - i, int(kBlock) - n);
                        stretches[used++] = {start + std::size_t(i), length};
                        std::copy_n(&worldX[std::size_t(i)], length, x + n);
                        std::fill_n(y + n, length, worldY[std::size_t(firstRow + row + k)]);
                        if ((n += length) == int(kBlock)) flush();
                    }
                }
            }
            if (n > 0) flush();
        });
    };
    // Whether samples i to i + 8 of a row are all the same.
    auto same = [&](const char* row, int i) {
        std::uint64_t eight;
        std::memcpy(&eight, row + i, 8);
        return eight == (row[i] ? 0x0101010101010101u : 0u) && row[i + 8] == row[i];
    };

    std::vector<Edge> edges;
    std::vector<int> below(nx, -1), above(nx, -1);
    // Of an edge whose ends aren't both inside or outside
    auto crossing = [&](Vec a, double fa, Vec b, double fb) {
        if (!std::isfinite(fa) || !std::isfinite(fb)) return -1;
        edges.push_back({a, b, fa, fb});
        return int(edges.size()) - 1;
    };
    auto alongRow = [&](int j, const double* row, const char* in, std::vector<int>& out) {
        const double y = startY + j * cell;
        std::fill(out.begin(), out.end(), -1);
        for (const Run& run : runsAt(j)) {
            if (run.tile != Tile::Mixed) continue;
            for (int i = run.begin; i < std::min(run.end, nx - 1);) {
                if (i + 8 < nx && same(in, i)) {
                    i += 8;
                    continue;
                }
                if (in[i] != in[i + 1]) out[i] = crossing({px[i], y}, row[i], {px[i + 1], y}, row[i + 1]);
                ++i;
            }
        }
    };

    for (int j = -1; j + 1 < ny && !stopped(); ++j) { // the cells above row j
        const std::size_t at = std::size_t((j + 1) % kAhead);
        if (at == 0) evaluate(j + 1, std::min(kAhead, ny - j - 1));
        const double *row = &values[at * width], *next = row + width;
        const char *in = &inside[at * width], *inNext = in + width;
        const double y0 = startY + j * cell, y1 = startY + (j + 1) * cell;
        std::swap(below, above);
        alongRow(j + 1, next, inNext, above);
        if (j < 0) continue;
        auto upward = [&](int i) { // from this row to the next
            if (in[i] == inNext[i]) return -1;
            return crossing({px[i], y0}, row[i], {px[i], y1}, next[i]);
        };
        int left = -1;
        for (const Run& run : runsAt(j)) {
            const int last = std::min(run.end, nx - 1);
            if (run.begin >= last) continue;
            // As the tile includes its surroundings, none of its cells has a crossing.
            if (run.tile != Tile::Mixed) {
                visitSame(px[run.begin], px[last - 1], y0, run.tile == Tile::Inside);
                left = -1;
                continue;
            }
            if (run.begin == 0) left = upward(0);
            for (int i = run.begin; i < last;) {
                int end = i;
                while (end < last && end + 8 < nx && in[end] == inNext[end] && same(in, end) &&
                       same(inNext, end))
                    end += 8;
                end = std::min(end, last);
                if (end > i) {
                    visitSame(px[i], px[end - 1], y0, bool(in[i]));
                    left = -1;
                    i = end;
                    continue;
                }
                const int right = upward(i + 1);
                visit(Cell{px[i], y0, cell,
                           {bool(in[i]), bool(in[i + 1]), bool(inNext[i + 1]), bool(inNext[i])},
                           {below[i], right, above[i], left}});
                left = right;
                ++i;
            }
        }
        endRow();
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
    parallelFor(blocksOf(edges.size()), [&](std::size_t block) {
        const std::size_t first = block * kBlock, n = std::min(kBlock, edges.size() - first);
        double x[kBlock], y[kBlock], value[kBlock];
        for (int pass = 0; pass < 8; ++pass) {
            for (std::size_t i = 0; i < n; ++i) {
                const Vec m = middle(edges[first + i].a, edges[first + i].b);
                x[i] = g.worldX(m.x);
                y[i] = g.worldY(m.y);
            }
            f.eval(x, y, value, n);
            for (std::size_t i = 0; i < n; ++i) {
                Edge& e = edges[first + i];
                const Vec m = middle(e.a, e.b);
                // Which half it is can't be predicted, so this has no branches.
                const bool second = (value[i] >= 0) == (e.fa >= 0);
                e = {{second ? m.x : e.a.x, second ? m.y : e.a.y},
                     {second ? e.b.x : m.x, second ? e.b.y : m.y},
                     second ? value[i] : e.fa,
                     second ? e.fb : value[i]};
            }
        }
    });
}

// f(x, y) = 0, drawn where domain >= 0.
void plotImplicit(const Program& f, const std::optional<Program>& domain, Geometry& g,
                  const Rect& bounds, double detail) {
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
        [](double, double, double, bool) {}, [] {});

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
void plotRegion(const Program& f, Geometry& g, const Rect& bounds, double detail) {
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

    const double cell = kCell / detail;
    auto extendRun = [&](double first, double last, double y) {
        if (!running) runStart = first, runY = y, runTop = y + cell, running = true;
        runEnd = last + cell;
    };
    auto edges = march(
        f, g, bounds, cell,
        [&](const Cell& c) {
            const int count = c.inside[0] + c.inside[1] + c.inside[2] + c.inside[3];
            if (count == 4) return extendRun(c.x, c.x, c.y);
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
        [&](double first, double last, double y, bool inside) {
            inside ? extendRun(first, last, y) : endRun();
        },
        endRun);

    locate(f, g, edges);
    for (const auto& [vertex, edge] : onEdges) {
        const Vec p = middle(edges[edge].a, edges[edge].b);
        g.triangles[vertex] = {float(p.x), float(p.y)};
    }
}

// ---------------------------------------------------------------- polygons

// What's left of a closed line of points inside of a rectangle, cut along one side at a time. Where
// it leaves, it follows the edge, which is out of view.
std::vector<Vec> clipped(std::vector<Vec> points, const Rect& r) {
    for (int side = 0; side < 4; ++side) {
        auto inside = [&](Vec p) { // how far
            return side == 0 ? p.x - r.x0 : side == 1 ? r.x1 - p.x : side == 2 ? p.y - r.y0 : r.y1 - p.y;
        };
        std::vector<Vec> left;
        for (std::size_t i = 0; i < points.size(); ++i) {
            const Vec a = points[i], b = points[(i + 1) % points.size()];
            const double da = inside(a), db = inside(b);
            if (da >= 0) left.push_back(a);
            if ((da >= 0) != (db >= 0)) left.push_back(between(a, b, da / (da - db)));
        }
        points = std::move(left);
    }
    return points;
}

// Divides it into strips between the heights of all corners and crossings, where no two sides
// cross. Each strip is made of trapezoids. What it goes around in either direction is filled.
void fillPolygon(const std::vector<Vec>& points, std::vector<Vertex>& out) {
    struct Side {
        Vec low, high;
        int direction;
        double at(double y) const {
            return low.x + (high.x - low.x) * std::clamp((y - low.y) / (high.y - low.y), 0.0, 1.0);
        }
    };
    if (points.empty()) return; // all of it is out of view
    constexpr double kThin = 1e-6;
    std::vector<Side> sides;
    std::vector<double> heights;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const Vec a = points[i], b = points[(i + 1) % points.size()];
        heights.push_back(a.y);
        if (std::fabs(a.y - b.y) > kThin) sides.push_back(a.y < b.y ? Side{a, b, 1} : Side{b, a, -1});
    }
    std::sort(sides.begin(), sides.end(), [](const Side& a, const Side& b) { return a.low.y < b.low.y; });
    // With very many sides, those are so short that it doesn't show if they cross within a strip.
    if (sides.size() <= 1500)
        for (std::size_t i = 0; i < sides.size(); ++i)
            for (std::size_t j = i + 1; j < sides.size() && sides[j].low.y < sides[i].high.y; ++j) {
                const double from = sides[j].low.y, to = std::min(sides[i].high.y, sides[j].high.y);
                const double before = sides[i].at(from) - sides[j].at(from);
                const double after = sides[i].at(to) - sides[j].at(to);
                if ((before < 0) != (after < 0) && before != after)
                    heights.push_back(from + (to - from) * before / (before - after));
            }
    std::sort(heights.begin(), heights.end());
    // A star can have hundreds of thousands of crossings. Strips lower than this don't show.
    constexpr double kLowest = 0.05;
    const double top = heights.back();
    double last = -std::numeric_limits<double>::infinity();
    std::erase_if(heights, [&](double y) {
        if (y != top && y - last < kLowest) return true;
        last = y;
        return false;
    });

    std::vector<const Side*> active;
    std::size_t next = 0;
    for (std::size_t i = 0; i + 1 < heights.size(); ++i) {
        const double y0 = heights[i], y1 = heights[i + 1], middle = (y0 + y1) / 2;
        if (y1 - y0 <= kThin) continue;
        if (stopped()) return;
        while (next < sides.size() && sides[next].low.y <= middle) active.push_back(&sides[next++]);
        std::erase_if(active, [&](const Side* s) { return s->high.y <= middle; });
        std::sort(active.begin(), active.end(),
                  [&](const Side* a, const Side* b) { return a->at(middle) < b->at(middle); });
        int turns = 0;
        const Side* left = nullptr;
        for (const Side* s : active) {
            if (turns == 0) left = s;
            if ((turns += s->direction) != 0) continue;
            const Vertex a{float(left->at(y0)), float(y0)}, b{float(s->at(y0)), float(y0)};
            const Vertex c{float(s->at(y1)), float(y1)}, d{float(left->at(y1)), float(y1)};
            for (const Vertex& v : {a, b, c, a, c, d}) out.push_back(v);
        }
    }
}

// Two lines back from the tip
void addArrowHead(Geometry& g, const Rect& bounds, Vec tip, Vec direction, double size) {
    const Vec back = direction * (-0.87 * size), side = Vec{-direction.y, direction.x} * (0.5 * size);
    if (!back.finite()) return;
    addClipped(g.segments, bounds, tip + back + side, tip);
    addClipped(g.segments, bounds, tip, tip + back - side);
}

void plotPolygons(const std::vector<Polygon>& polygons, Geometry& g, const Rect& bounds) {
    std::vector<Vec> points;
    for (const Polygon& polygon : polygons) {
        if (stopped()) return;
        points.clear();
        // A logarithmic axis has no place for some.
        for (const auto& [x, y] : polygon.points)
            if (const Vec p{g.pixelX(x), g.pixelY(y)}; p.finite()) points.push_back(p);
        if (points.size() < 2) continue;
        const bool closed = points.size() > 2;
        for (std::size_t i = 0; i + !closed < points.size(); ++i)
            addClipped(g.segments, bounds, points[i], points[(i + 1) % points.size()]);
        if (closed) fillPolygon(clipped(points, bounds), g.triangles);
        if (polygon.isArrow && !closed) {
            const Vec way = points[1] - points[0];
            const double length = std::hypot(way.x, way.y);
            addArrowHead(g, bounds, points[1], way * (1 / length), std::min(14.0, 0.4 * length));
        }
    }
}

// A part of a circle around the corner, or a square if it's a right angle
void plotAngles(const std::vector<AngleMark>& angles, Geometry& g, const Rect& bounds) {
    for (const AngleMark& angle : angles) {
        if (stopped()) return;
        const Vec corner{g.pixelX(angle.x), g.pixelY(angle.y)};
        constexpr double kRadius = 24, kSquare = 14;
        if (!corner.finite() || corner.x < bounds.x0 - kRadius || corner.x > bounds.x1 + kRadius ||
            corner.y < bounds.y0 - kRadius || corner.y > bounds.y1 + kRadius)
            continue;
        // The axes may have different scales.
        auto toward = [&](double radians) {
            const Vec v{std::cos(radians) / g.unitsX, std::sin(radians) / g.unitsY};
            return v * (1 / std::hypot(v.x, v.y));
        };
        std::vector<Vec> edge;
        if (!angle.directed && std::fabs(std::fabs(angle.sweep) - std::numbers::pi / 2) < 1e-9) {
            const Vec a = toward(angle.from) * kSquare, b = toward(angle.from + angle.sweep) * kSquare;
            edge = {corner + a, corner + a + b, corner + b};
        } else {
            const int parts = std::clamp(int(std::ceil(std::fabs(angle.sweep) * 6)), 1, 100);
            for (int i = 0; i <= parts; ++i) edge.push_back(corner + toward(angle.from + angle.sweep * i / parts) * kRadius);
        }
        for (std::size_t i = 0; i + 1 < edge.size(); ++i) {
            addClipped(g.segments, bounds, edge[i], edge[i + 1]);
            for (const Vec& v : {corner, edge[i], edge[i + 1]}) g.triangles.push_back({float(v.x), float(v.y)});
        }
        if (!angle.directed || angle.sweep == 0) continue;
        // Turned a little, as the end of the line is curved
        const double turn = angle.sweep > 0 ? 1 : -1;
        const Vec out = toward(angle.from + angle.sweep), along = Vec{-out.y, out.x} * turn;
        addArrowHead(g, bounds, edge.back(), along * 0.97 - out * 0.24, std::min(9.0, kRadius * std::fabs(angle.sweep) / 2));
    }
}

} // namespace

void measureRuns(Geometry& g) {
    std::size_t first = 0;
    for (const std::size_t end : g.ends) {
        for (std::size_t i = first + 1; i < end; ++i) {
            const Segment& p = g.segments[i - 1];
            Segment& s = g.segments[i];
            if (s.ax != p.bx || s.ay != p.by) continue;
            const float dx = p.bx - p.ax, dy = p.by - p.ay;
            s.start = p.start + std::sqrt(dx * dx + dy * dy);
        }
        first = end;
    }
}

void measureExtents(Geometry& g) {
    const std::span<const Segment> all(g.segments);
    g.extents.clear();
    for (std::size_t i = 0; i < all.size(); i += Geometry::kTogether) {
        Geometry::Extent e{all[i].ax, all[i].ay, all[i].ax, all[i].ay};
        for (const Segment& s : all.subspan(i, std::min(Geometry::kTogether, all.size() - i))) {
            e.x0 = std::min({e.x0, s.ax, s.bx}), e.x1 = std::max({e.x1, s.ax, s.bx});
            e.y0 = std::min({e.y0, s.ay, s.by}), e.y1 = std::max({e.y1, s.ay, s.by});
        }
        g.extents.push_back(e);
    }
}

void fillPolygon(const std::vector<std::pair<double, double>>& points, std::vector<Vertex>& out) {
    std::vector<Vec> corners;
    for (const auto& [x, y] : points) corners.push_back({x, y});
    fillPolygon(corners, out);
}

Geometry plot(const Curve& curve, const View& view, double detail, CurveParts* known) {
    if (view.space) return plotSpace(curve, view, detail, known);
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

    // One for each region and line, as they can be plotted at the same time
    const std::size_t regions = curve.regions.size(), boundaries = curve.boundaries.size();
    const std::size_t lines = regions + boundaries + curve.parametric.size();
    std::vector<Geometry> parts(lines + curve.hasShapes(), g); // all of those are one
    parallelFor(parts.size(), [&](std::size_t i) {
        Geometry& part = parts[i];
        if (i < regions) return plotRegion(curve.regions[i], part, bounds, detail);
        if (i < regions + boundaries) {
            const Boundary& b = curve.boundaries[i - regions];
            if (b.type == Boundary::Implicit) plotImplicit(b.function, b.domain, part, bounds, detail);
            else plotFunction(b, part, bounds, detail);
            for (Segment& s : part.segments)
                if (b.strict && s.kind != kFilled) s.kind = kDashed;
        } else if (i == lines) {
            plotPolygons(curve.polygons, part, bounds);
            plotAngles(curve.angles, part, bounds);
        } else {
            plotParametric(curve.parametric[i - regions - boundaries], part, view, bounds, detail, known);
        }
        part.ends = {part.segments.size()};
        measureRuns(part);
    });
    if (parts.size() == 1) {
        g = std::move(parts[0]);
    } else {
        auto append = [](auto& to, const auto& from) { to.insert(to.end(), from.begin(), from.end()); };
        std::size_t segments = 0;
        for (const Geometry& part : parts) segments += part.segments.size();
        g.segments.reserve(segments);
        for (const Geometry& part : parts) {
            append(g.triangles, part.triangles);
            append(g.segments, part.segments);
            append(g.parameters, part.parameters);
            if (!part.ends.empty()) g.ends.push_back(g.segments.size());
        }
    }
    measureExtents(g);
    return g;
}

bool covers(const View& plotted, const View& view) {
    const double margin = kOverscan * 0.6;
    // Zooming in and out again can leave rounding errors.
    auto same = [](double a, double b) { return std::fabs(a - b) <= 1e-9 * b; };
    if (plotted.space != view.space) return false;
    if (view.space) { // all of the cube is in view already
        auto near = [](double a, double b, double units) { return std::fabs(a - b) <= 1e-6 * units; };
        return same(plotted.unitsX, view.unitsX) && same(plotted.unitsY, view.unitsY) &&
               same(plotted.unitsZ, view.unitsZ) && near(plotted.cx, view.cx, view.unitsX) &&
               near(plotted.cy, view.cy, view.unitsY) && near(plotted.cz, view.cz, view.unitsZ);
    }
    return same(plotted.unitsX, view.unitsX) && same(plotted.unitsY, view.unitsY) &&
           plotted.width == view.width && plotted.height == view.height &&
           plotted.logX == view.logX && plotted.logY == view.logY &&
           std::fabs(plotted.cx - view.cx) < margin * view.width * view.unitsX &&
           std::fabs(plotted.cy - view.cy) < margin * view.height * view.unitsY;
}

std::optional<NearestPoint> nearestOnLine(const Geometry& g, double x, double y, double pixels) {
    const float px = float(g.pixelX(x)), py = float(g.pixelY(y));
    float best = float(pixels * pixels), along = 0, nx = 0, ny = 0;
    const Segment* nearest = nullptr;
    for (std::size_t i = 0; i < g.segments.size(); ++i) {
        if (i % Geometry::kTogether == 0) {
            const Geometry::Extent& e = g.extents[i / Geometry::kTogether];
            const float x = std::clamp(px, e.x0, e.x1) - px, y = std::clamp(py, e.y0, e.y1) - py;
            if (x * x + y * y >= best) {
                i += Geometry::kTogether - 1;
                continue;
            }
        }
        const Segment& s = g.segments[i];
        const float dx = s.bx - s.ax, dy = s.by - s.ay, length = dx * dx + dy * dy;
        const float t =
            length > 0 ? std::clamp(((px - s.ax) * dx + (py - s.ay) * dy) / length, 0.f, 1.f) : 0;
        const bool filled = s.kind == kFilled;
        const float x = filled ? std::clamp(px, s.ax, s.bx) : s.ax + t * dx;
        const float y = filled ? std::clamp(py, s.ay, s.by) : s.ay + t * dy;
        const float d = (x - px) * (x - px) + (y - py) * (y - py);
        if (d < best) best = d, along = t, nx = x, ny = y, nearest = &s;
    }
    if (!nearest) return std::nullopt;
    const float dx = nearest->bx - nearest->ax, dy = nearest->by - nearest->ay;
    const std::size_t index = std::size_t(nearest - g.segments.data());
    NearestPoint p{g.worldX(nx), g.worldY(ny)};
    p.line = std::size_t(std::upper_bound(g.ends.begin(), g.ends.end(), index) - g.ends.begin());
    p.filled = nearest->kind == kFilled;
    p.steep = std::fabs(dy) > std::fabs(dx);
    if (!g.parameters.empty()) {
        const auto [from, to] = g.parameters[index];
        p.t = from + along * (to - from);
        p.tUnits = std::fabs(to - from) / std::max(0.001f, std::hypot(dx, dy));
    }
    return p;
}

} // namespace desmic
