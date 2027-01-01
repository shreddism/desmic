#include "intersections.h"

#include <algorithm>
#include <cmath>
#include <compare>
#include <cstdint>
#include <limits>
#include <optional>
#include <tuple>
#include <utility>

namespace desmic {
namespace {

// The plotted segments show about where to look, and then the functions themselves are
// solved from there. Everything in between is in the pixels of the first curve's plot.

constexpr double kTouching = 0.75; // pixels between lines that may touch without crossing
constexpr double kSame = 0.5;      // pixels between intersections that count as one
constexpr double kCrowded = 5;   // pixels
constexpr double kCell = 16;       // pixels
constexpr std::size_t kMaxShown = 500;
// These bound the time for lines that are noise at this zoom.
constexpr int kMaxSolved = 3000;
constexpr std::size_t kMaxEntries = 2'000'000, kMaxVisits = 20'000'000;

struct Vec {
    double x = 0, y = 0;
    bool finite() const { return std::isfinite(x) && std::isfinite(y); }
    double length() const { return std::hypot(x, y); }
};
Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y}; }
Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y}; }
Vec operator*(double k, Vec a) { return {k * a.x, k * a.y}; }
double dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y; }
double cross(Vec a, Vec b) { return a.x * b.y - a.y * b.x; }

// The slope of a function of one number at 0. Works at the end of its domain too.
template <class F, class Value> Value slope(F f, Value middle, double step) {
    const Value after = f(step), before = f(-step);
    const Value both = (0.5 / step) * (after - before);
    if (both.finite()) return both;
    const Value right = (1 / step) * (after - middle);
    return right.finite() ? right : (1 / step) * (middle - before);
}

struct Line {
    Vec a, b;
};

// One line of a curve: a boundary or a parametric curve.
struct Part {
    const Boundary* boundary = nullptr;
    const Parametric* parametric = nullptr;
    const Geometry* geometry = nullptr; // where its segments are
    const Geometry* frame = nullptr;    // whose pixels are used
    std::size_t first = 0, last = 0;    // segments
    double step = 1e-3; // pixels, for finding slopes

    // Paths give a position for each value of a parameter, which is the one of a parametric
    // curve, or the pixel along the axis for a function. Otherwise there's an equation.
    bool isPath() const { return parametric || boundary->type != Boundary::Implicit; }

    Vec position(double u) const {
        if (parametric) {
            u = std::clamp(u, parametric->from, parametric->to);
            return {frame->pixelX(parametric->x(u, u)), frame->pixelY(parametric->y(u, u))};
        }
        const bool swapped = boundary->type == Boundary::XofY;
        const double in = swapped ? frame->worldY(u) : frame->worldX(u);
        const double out = boundary->function(in, in);
        return swapped ? Vec{frame->pixelX(out), u} : Vec{u, frame->pixelY(out)};
    }
    double equation(Vec p) const {
        return boundary->function(frame->worldX(p.x), frame->worldY(p.y));
    }
    Vec gradient(Vec p) const {
        auto along = [&](Vec direction) {
            auto f = [&](double d) { return Vec{equation(p + d * direction), 0}; };
            return slope(f, f(0), step).x;
        };
        return {along({1, 0}), along({0, 1})};
    }
    // About how far a position is from the line, if it's close.
    double error(Vec p) const {
        const double value = equation(p);
        return value == 0 ? 0 : std::fabs(value) / gradient(p).length();
    }
    // Whether it's drawn there, or right next to it.
    bool allows(Vec p) const {
        if (!boundary || !boundary->domain) return true;
        for (const Vec d : {Vec{0, 0}, {step, 0}, {-step, 0}, {0, step}, {0, -step}})
            if ((*boundary->domain)(frame->worldX(p.x + d.x), frame->worldY(p.y + d.y)) >= 0) return true;
        return false;
    }

    // Where a line is a solid band, there's no point in looking for intersections.
    bool isBand(std::size_t i) const { return geometry->segments[i].kind == kFilled; }
    Line segment(std::size_t i) const {
        const Segment& s = geometry->segments[i];
        const double x = (geometry->originX - frame->originX) / frame->unitsX;
        const double y = (geometry->originY - frame->originY) / frame->unitsY;
        const double kx = geometry->unitsX / frame->unitsX, ky = geometry->unitsY / frame->unitsY;
        return {{x + kx * s.ax, y + ky * s.ay}, {x + kx * s.bx, y + ky * s.by}};
    }
};

// A place on a part. For paths `u` is the parameter, and `perPixel` about how much it changes
// from one pixel to the next.
struct Place {
    Vec at;
    double u = 0, perPixel = 1;
};

Place placeOn(const Part& part, std::size_t segment, double along) {
    const Line s = part.segment(segment);
    Place p{s.a + along * (s.b - s.a)};
    if (!part.isPath()) return p;
    double from, to, least = 1e-9;
    if (part.parametric) {
        std::tie(from, to) = part.geometry->parameters[segment];
        least *= part.parametric->to - part.parametric->from;
    } else {
        const bool swapped = part.boundary->type == Boundary::XofY;
        from = swapped ? s.a.y : s.a.x;
        to = swapped ? s.b.y : s.b.x;
    }
    p.u = from + along * (to - from);
    p.perPixel = std::max(std::fabs(to - from) / std::max((s.b - s.a).length(), 1e-3), least);
    return p;
}

// ---------------------------------------------------------------- solving

// Newton's method for f(w) = 0 from w = 0, where w is in pixels or close to it. The result
// is as good as it gets, but not necessarily a solution.
template <class F> std::optional<Vec> solve(F f, double step) {
    Vec w, value = f(w);
    double before = 0; // length of the last move
    for (int i = 0; i < 60 && value.finite() && value.length() > 0; ++i) {
        const Vec dx = slope([&](double d) { return f(w + Vec{d, 0}); }, value, step);
        const Vec dy = slope([&](double d) { return f(w + Vec{0, d}); }, value, step);
        const double determinant = cross(dx, dy);
        Vec move = (-1 / determinant) * Vec{cross(value, dy), cross(dx, value)};
        if (!move.finite()) break;
        if (const double length = move.length(); length > 10) move = (10 / length) * move;

        // Shorter moves help where it overshoots or leaves the domain.
        Vec next = w + move, there = f(next);
        bool whole = true;
        for (int k = 0; k < 40 && !(there.length() < value.length()); ++k) {
            move = 0.5 * move;
            next = w + move, there = f(next), whole = false;
        }
        if (!(there.length() < value.length())) break;
        // Where lines touch, each move covers only part of the distance that's left, always
        // the same one. So the rest can be added right away.
        const double length = move.length(), ratio = before > 0 ? length / before : 0;
        if (whole && ratio > 0.4 && ratio < 0.98) {
            const Vec far = w + (1 / (1 - ratio)) * move, farther = f(far);
            if (farther.length() < there.length()) next = far, there = farther;
        }
        w = next, value = there, before = length;
        if (w.length() > 50) return std::nullopt; // it's no longer about this place
        if (length < 1e-12) break;
    }
    if (!w.finite() || !value.finite()) return std::nullopt;
    return w;
}

// The closest place to p on a part, looking around `start`. Nothing if it doesn't get there.
std::optional<Vec> nearestOn(const Part& part, Vec p, Place start, double tolerance) {
    if (!part.isPath()) {
        for (int i = 0; i < 20; ++i) {
            const Vec g = part.gradient(p);
            const double value = part.equation(p);
            if (value == 0) return p;
            const Vec move = (-value / dot(g, g)) * g;
            if (!move.finite()) return std::nullopt;
            p = p + move;
            if (move.length() < 0.1 * tolerance) return p;
        }
        return std::nullopt;
    }
    double u = start.u;
    for (int i = 0; i < 20; ++i) {
        const Vec q = part.position(u);
        const Vec d = slope([&](double k) { return part.position(u + k * start.perPixel); }, q, part.step);
        const double move = dot(p - q, d) / dot(d, d);
        if (!std::isfinite(move)) return std::nullopt;
        if (std::fabs(move) * d.length() < 0.1 * tolerance) return q;
        u += std::clamp(move, -20.0, 20.0) * start.perPixel;
    }
    return std::nullopt;
}

Place closestPlace(const Part& part, Vec p) {
    double best = std::numeric_limits<double>::infinity();
    Place place{p};
    for (std::size_t i = part.first; i < part.last && part.isPath(); ++i) {
        if (part.isBand(i)) continue;
        const Line s = part.segment(i);
        const Vec d = s.b - s.a;
        const double along = dot(d, d) > 0 ? std::clamp(dot(p - s.a, d) / dot(d, d), 0.0, 1.0) : 0;
        if (const double distance = (s.a + along * d - p).length(); distance < best) {
            best = distance;
            place = placeOn(part, i, along);
        }
    }
    return place;
}

struct Solution {
    Place a, b;
    Vec at;
};

Vec directionAt(const Part& part, const Place& p) {
    Vec d;
    if (part.isPath()) {
        d = slope([&](double k) { return part.position(p.u + k * p.perPixel); }, part.position(p.u), part.step);
    } else {
        const Vec g = part.gradient(p.at);
        d = {-g.y, g.x};
    }
    return (1 / d.length()) * d; // undefined if there's none
}

// Whether two lines are the same on either side of a place where they meet.
bool runTogether(const Part& a, const Part& b, const Solution& s, double tolerance) {
    const Vec along = directionAt(a, s.a), other = directionAt(b, s.b);
    if (std::fabs(cross(along, other)) > 0.01) return false;
    for (const double side : {-1.0, 1.0}) {
        bool same = false, different = false;
        for (const double distance : {2.0, 5.0, 40.0}) {
            Place from = s.a;
            std::optional<Vec> onA;
            if (a.isPath()) {
                onA = a.position(s.a.u + side * distance * s.a.perPixel);
            } else {
                from.at = s.at + side * distance * along;
                onA = nearestOn(a, from.at, from, tolerance);
            }
            if (!onA || !onA->finite() || !a.allows(*onA)) continue;
            const auto onB = nearestOn(b, *onA, closestPlace(b, *onA), tolerance);
            if (!onB || !b.allows(*onB)) continue;
            ((*onB - *onA).length() < 10 * tolerance ? same : different) = true;
        }
        if (same && !different) return true;
    }
    return false;
}

std::optional<Solution> meet(const Part& a, const Part& b, Place pa, Place pb, double tolerance) {
    const double step = std::max(a.step, b.step);
    Solution s{pa, pb, {}};
    if (a.isPath() && b.isPath()) {
        auto gap = [&](Vec w) {
            return a.position(pa.u + w.x * pa.perPixel) - b.position(pb.u + w.y * pb.perPixel);
        };
        const auto w = solve(gap, step);
        if (!w || !(gap(*w).length() < tolerance)) return std::nullopt;
        s.a.u += w->x * pa.perPixel;
        s.b.u += w->y * pb.perPixel;
        s.at = a.position(s.a.u);
    } else if (a.isPath() || b.isPath()) {
        const Part &path = a.isPath() ? a : b, &other = a.isPath() ? b : a;
        Place& place = a.isPath() ? s.a : s.b;
        const Place start = place;
        // Any scale works, but the numbers in equations can be too large to square.
        const double size = other.gradient(start.at).length();
        const double scale = size > 0 && std::isfinite(size) ? 1 / size : 1;
        const auto w = solve(
            [&](Vec w) {
                return Vec{scale * other.equation(path.position(start.u + w.x * start.perPixel)), w.y};
            },
            step);
        if (!w) return std::nullopt;
        place.u += w->x * start.perPixel;
        s.at = path.position(place.u);
        if (!(other.error(s.at) < tolerance)) return std::nullopt;
    } else {
        const Vec start = 0.5 * (pa.at + pb.at);
        auto scale = [&](const Part& part) {
            const double size = part.gradient(start).length();
            return size > 0 && std::isfinite(size) ? 1 / size : 1;
        };
        const double ka = scale(a), kb = scale(b);
        const auto w = solve(
            [&](Vec w) { return Vec{ka * a.equation(start + w), kb * b.equation(start + w)}; }, step);
        if (!w) return std::nullopt;
        s.at = start + *w;
        if (!(a.error(s.at) < tolerance) || !(b.error(s.at) < tolerance)) return std::nullopt;
    }
    if (!s.at.finite() || !a.allows(s.at) || !b.allows(s.at)) return std::nullopt;
    s.a.at = s.b.at = s.at;
    return s;
}

// ---------------------------------------------------------------- where to look

struct Closeness {
    double distance, alongA = 0, alongB = 0;
    bool crossing = false;
};

Closeness closeness(const Line& a, const Line& b) {
    const Vec da = a.b - a.a, db = b.b - b.a, offset = b.a - a.a;
    if (const double d = cross(da, db); d != 0) {
        const double t = cross(offset, db) / d, s = cross(offset, da) / d;
        if (t >= 0 && t <= 1 && s >= 0 && s <= 1) return {0, t, s, true};
    }
    // Otherwise one of the ends is closest.
    auto fraction = [](Vec p, const Line& l) {
        const Vec d = l.b - l.a;
        return dot(d, d) > 0 ? std::clamp(dot(p - l.a, d) / dot(d, d), 0.0, 1.0) : 0;
    };
    Closeness best{std::numeric_limits<double>::infinity()};
    auto consider = [&](double t, double s) {
        const Vec gap = a.a + t * da - (b.a + s * db);
        if (const double square = dot(gap, gap); square < best.distance) best = {square, t, s};
    };
    consider(0, fraction(a.a, b));
    consider(1, fraction(a.b, b));
    consider(fraction(b.a, a), 0);
    consider(fraction(b.b, a), 1);
    best.distance = std::sqrt(best.distance);
    return best;
}

struct Box {
    double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
    void add(Vec p) {
        x0 = std::min(x0, p.x), y0 = std::min(y0, p.y);
        x1 = std::max(x1, p.x), y1 = std::max(y1, p.y);
    }
};

struct Reference {
    std::uint32_t part, segment;
    auto operator<=>(const Reference&) const = default;
};

// Knows which segments are close to a place. Parts have to be added in their order.
class Grid {
public:
    explicit Grid(const Box& box)
        : box_(box), nx_(int((box.x1 - box.x0) / kCell) + 1), ny_(int((box.y1 - box.y0) / kCell) + 1),
          heads_(std::size_t(nx_) * std::size_t(ny_), -1) {}

    // False once there's too much in it.
    bool add(const Line& l, Reference r) {
        eachCell(l, [&](int& head) {
            entries_.push_back({r, head, float(std::min(l.a.x, l.b.x)), float(std::min(l.a.y, l.b.y)),
                                float(std::max(l.a.x, l.b.x)), float(std::max(l.a.y, l.b.y))});
            head = int(entries_.size()) - 1;
        });
        return entries_.size() < kMaxEntries;
    }
    // What may touch a segment, once each, but only from parts after that one. Returns how much there was
    // to look at.
    std::size_t find(const Line& l, std::uint32_t part, std::vector<Reference>& out) {
        out.clear();
        constexpr double kReach = kTouching + 0.01; // the boxes are rounded
        const float x0 = float(std::min(l.a.x, l.b.x) - kReach), x1 = float(std::max(l.a.x, l.b.x) + kReach);
        const float y0 = float(std::min(l.a.y, l.b.y) - kReach), y1 = float(std::max(l.a.y, l.b.y) + kReach);
        std::size_t visits = 0;
        eachCell(l, [&](int& head) {
            ++visits;
            for (int i = head; i >= 0; ++visits) {
                const Entry& e = entries_[std::size_t(i)];
                if (e.reference.part <= part) break; // and so are the rest
                if (e.x0 <= x1 && e.x1 >= x0 && e.y0 <= y1 && e.y1 >= y0) out.push_back(e.reference);
                i = e.next;
            }
        });
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return visits;
    }

private:
    struct Entry {
        Reference reference;
        int next; // added before this one
        float x0, y0, x1, y1;
    };
    template <class F> void eachCell(const Line& l, F f) {
        const double x0 = std::min(l.a.x, l.b.x) - kTouching, x1 = std::max(l.a.x, l.b.x) + kTouching;
        const double y0 = std::min(l.a.y, l.b.y) - kTouching, y1 = std::max(l.a.y, l.b.y) + kTouching;
        if (!(x1 >= box_.x0 && x0 <= box_.x1 && y1 >= box_.y0 && y0 <= box_.y1)) return;
        auto cell = [](double v, int n) { return int(std::clamp(v / kCell, 0.0, double(n - 1))); };
        const int fromX = cell(x0 - box_.x0, nx_), toX = cell(x1 - box_.x0, nx_);
        const int fromY = cell(y0 - box_.y0, ny_), toY = cell(y1 - box_.y0, ny_);
        for (int y = fromY; y <= toY; ++y)
            for (int x = fromX; x <= toX; ++x) f(heads_[std::size_t(y) * std::size_t(nx_) + std::size_t(x)]);
    }

    Box box_;
    int nx_, ny_;
    std::vector<int> heads_;
    std::vector<Entry> entries_;
};

void addParts(const PlottedCurve& c, const Geometry& frame, std::vector<Part>& out) {
    const Curve& curve = *c.curve;
    const Geometry& g = *c.geometry;
    // How well positions are known decides how small a step can be.
    const double size = std::max(std::fabs(frame.originX / frame.unitsX), std::fabs(frame.originY / frame.unitsY));
    std::size_t first = 0;
    // Polygons, which come last, have none.
    for (std::size_t i = 0; i < std::min(g.ends.size(), curve.boundaries.size() + curve.parametric.size()); ++i) {
        Part p;
        if (i < curve.boundaries.size()) p.boundary = &curve.boundaries[i];
        else p.parametric = &curve.parametric[i - curve.boundaries.size()];
        p.geometry = &g;
        p.frame = &frame;
        p.first = std::exchange(first, g.ends[i]);
        p.last = first;
        p.step = std::clamp(1e-12 * size, 1e-3, 0.5);
        out.push_back(p);
    }
}

} // namespace

std::vector<Intersection> intersections(const PlottedCurve& curve, std::span<const PlottedCurve> others) {
    if (!curve.curve || !curve.geometry) return {};
    const Geometry& frame = *curve.geometry;
    std::vector<Part> parts;
    addParts(curve, frame, parts);
    const std::size_t own = parts.size();
    for (const PlottedCurve& c : others)
        if (c.curve && c.geometry && c.geometry->logX == frame.logX && c.geometry->logY == frame.logY)
            addParts(c, frame, parts);
    if (parts.size() < 2 || frame.segments.empty()) return {};

    Box box;
    for (const Segment& s : frame.segments) box.add({s.ax, s.ay}), box.add({s.bx, s.by});
    Grid grid(box);
    for (std::size_t p = own > 1 ? 0 : own; p < parts.size(); ++p)
        for (std::size_t i = parts[p].first; i < parts[p].last; ++i)
            if (!parts[p].isBand(i) && !grid.add(parts[p].segment(i), {std::uint32_t(p), std::uint32_t(i)})) return {};

    const double pixels = std::max(std::fabs(frame.originX / frame.unitsX), std::fabs(frame.originY / frame.unitsY));
    const double tolerance = std::max(1e-6, 1e-14 * pixels);

    struct Hit {
        std::uint32_t part, segment, other; // the segment is of the part being looked at
        Closeness close;
    };
    std::vector<Hit> hits;
    std::vector<Reference> nearby;
    std::vector<Vec> found;
    std::size_t visits = 0;
    int solved = 0;

    for (std::size_t p = 0; p < own; ++p) {
        const Part& a = parts[p];
        hits.clear();
        for (std::size_t i = a.first; i < a.last; ++i) {
            if (a.isBand(i)) continue;
            const Line line = a.segment(i);
            visits += grid.find(line, std::uint32_t(p), nearby); // those before are done already
            if (visits > kMaxVisits) return {};
            for (const Reference& r : nearby) {
                const Closeness c = closeness(line, parts[r.part].segment(r.segment));
                if (c.distance < kTouching) hits.push_back({r.part, std::uint32_t(i), r.segment, c});
            }
        }
        std::stable_sort(hits.begin(), hits.end(), [](const Hit& x, const Hit& y) {
            return std::pair(x.part, x.segment) < std::pair(y.part, y.segment);
        });

        for (std::size_t from = 0, to; from < hits.size(); from = to) {
            // A stretch where two lines stay close. If they don't cross in it, they may
            // touch where they're closest.
            bool crosses = false;
            std::size_t closest = from;
            for (to = from; to < hits.size() && hits[to].part == hits[from].part &&
                            (to == from || hits[to].segment <= hits[to - 1].segment + 1);
                 ++to) {
                crosses |= hits[to].close.crossing;
                if (hits[to].close.distance < hits[closest].close.distance) closest = to;
            }
            const Part& b = parts[hits[from].part];
            Vec last{1e300, 1e300};
            for (std::size_t k = crosses ? from : closest; k < (crosses ? to : closest + 1); ++k) {
                const Hit& h = hits[k];
                if (crosses && !h.close.crossing) continue;
                const Place pa = placeOn(a, h.segment, h.close.alongA);
                const Place pb = placeOn(b, h.other, h.close.alongB);
                // Crossing where two segments join counts for both.
                if ((pa.at - last).length() < 0.01) continue;
                last = pa.at;
                // Many lines can go through the same place.
                if (std::any_of(found.begin(), found.end(),
                                [&](Vec f) { return (f - pa.at).length() < kSame / 2; }))
                    continue;
                if (++solved > kMaxSolved) return {};
                const auto s = meet(a, b, pa, pb, tolerance);
                if (!s) continue;
                if (runTogether(a, b, *s, tolerance)) break;
                if (std::none_of(found.begin(), found.end(),
                                 [&](Vec f) { return (f - s->at).length() < kSame; }))
                    found.push_back(s->at);
                if (found.size() > kMaxShown) return {};
            }
        }
    }

    // A few can be close together, but where a line is a solid band, they'd hide everything.
    if (found.size() > 50) {
        const auto crowded = std::count_if(found.begin(), found.end(), [&](Vec p) {
            return std::count_if(found.begin(), found.end(),
                                 [&](Vec q) { return (p - q).length() < kCrowded; }) > 1; // itself
        });
        if (std::size_t(crowded) > found.size() / 2) return {};
    }

    std::vector<Intersection> result;
    for (const Vec& p : found) result.push_back({frame.worldX(p.x), frame.worldY(p.y)});
    return result;
}

} // namespace desmic
