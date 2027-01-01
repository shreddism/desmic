#include "camera.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <numbers>

#include "surface.h"
#include "trace.h"

namespace desmic {
namespace {

constexpr double kRadius = 700;    // around the center, everything is within that many pixels
constexpr double kClosest = 1280;  // distance of the viewer with the strongest perspective
constexpr double kMargin = 1.02;   // around the cube, for its numbers

// How much larger that is on the screen, as its outline is closer than the center
double growth(double nearness) { return 1 / std::sqrt(1 - kRadius * kRadius * nearness * nearness); }

// How far dragging by a pixel rotates the graph, in degrees
constexpr double kDragSpeed = 0.15;

double dot(const SpacePoint& a, const SpacePoint& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

} // namespace

void SpaceView::rotate(double dx, double dy) {
    turn = std::remainder(turn - dx * kDragSpeed, 360);
    tilt = std::clamp(tilt + dy * kDragSpeed, -90.0, 90.0);
}

Projection::Projection(const SpaceView& view, int perspective, double x, double y, double width,
                       double height)
    : nearness_(perspective / (100 * kClosest)), centerX_(x + width / 2), centerY_(y + height / 2),
      width_(width), height_(height) {
    const double turn = view.turn * std::numbers::pi / 180, tilt = view.tilt * std::numbers::pi / 180;
    const double c = std::cos(turn), s = std::sin(turn);
    toViewer_ = {std::cos(tilt) * c, std::cos(tilt) * s, std::sin(tilt)};
    right_ = {-s, c, 0};
    up_ = {-std::sin(tilt) * c, -std::sin(tilt) * s, std::cos(tilt)};
    scale_ = std::max(1.0, std::min(width, height)) / (2 * kRadius * kMargin);
    // The margin is enough for up to the usual one. What's stronger would go past the window.
    if (perspective > kUsualPerspective)
        scale_ *= growth(kUsualPerspective / (100 * kClosest)) / growth(nearness_);
}

Projection::OnScreen Projection::toScreen(const Point& p) const {
    const double toward = dot(p, toViewer_), w = 1 - toward * nearness_;
    if (!(w > 0.05)) return {0, 0, 0, false};
    return {centerX_ + scale_ * dot(p, right_) / w, centerY_ - scale_ * dot(p, up_) / w, -toward, true};
}

double Projection::reach(const Point& p, double radius) const {
    const double w = 1 - dot(p, toViewer_) * nearness_, least = w - radius * nearness_;
    if (!(least > 0.05)) return HUGE_VAL;
    const double out = std::hypot(dot(p, right_), dot(p, up_));
    return scale_ * radius * (w + out * nearness_) / (w * least);
}

Projection::Ray Projection::ray(double x, double y) const {
    const double a = (x - centerX_) / scale_, b = (centerY_ - y) / scale_;
    Ray r;
    for (std::size_t i = 0; i < 3; ++i) {
        r.origin[i] = a * right_[i] + b * up_[i]; // in the plane through the center
        r.direction[i] = -toViewer_[i] + nearness_ * r.origin[i];
    }
    const double size = std::sqrt(dot(r.direction, r.direction));
    for (std::size_t i = 0; i < 3; ++i) {
        r.direction[i] /= size;
        r.origin[i] -= 2 * kRadius * r.direction[i];
    }
    return r;
}

std::array<float, 16> Projection::matrix() const {
    std::array<float, 16> m{};
    for (std::size_t i = 0; i < 3; ++i) {
        m[4 * i] = float(2 * scale_ / width_ * right_[i]);
        m[4 * i + 1] = float(2 * scale_ / height_ * up_[i]);
        m[4 * i + 2] = float(-toViewer_[i] / kRadius);
        m[4 * i + 3] = float(-toViewer_[i] * nearness_);
    }
    m[14] = float(kRadius * nearness_);
    m[15] = 1;
    return m;
}

std::array<double, 3> toWorld(const View& v, const std::array<double, 3>& p) {
    return {v.cx + p[0] * v.unitsX, v.cy + p[1] * v.unitsY, v.cz + p[2] * v.unitsZ};
}
std::array<double, 3> toPixels(const View& v, const std::array<double, 3>& p) {
    return {(p[0] - v.cx) / v.unitsX, (p[1] - v.cy) / v.unitsY, (p[2] - v.cz) / v.unitsZ};
}

std::optional<SpaceTrace> trace(const Mesh& mesh, const Projection& projection, double x, double y,
                                double reach) {
    constexpr double kLimit = kSpacePixels / 2 + 0.01;
    const Projection::Ray ray = projection.ray(x, y);
    std::optional<SpaceTrace> best;
    if (const auto hit = firstHit(mesh, ray.origin, ray.direction, kLimit))
        best = SpaceTrace{hit->at, projection.toScreen(hit->at).depth};
    double closest = reach * reach;
    const Mesh::Line* line = nullptr;
    double along = 0;
    // Whether any of these can be that close
    auto isNear = [&](const Mesh::Extent& e) {
        Projection::Point middle;
        double square = 0;
        for (std::size_t i = 0; i < 3; ++i) {
            middle[i] = (e.low[i] + e.high[i]) / 2.0;
            square += (e.high[i] - middle[i]) * (e.high[i] - middle[i]);
        }
        const auto at = projection.toScreen(middle);
        const double most = std::sqrt(closest) + projection.reach(middle, std::sqrt(square));
        return !((at.x - x) * (at.x - x) + (at.y - y) * (at.y - y) > most * most);
    };
    for (std::size_t group = 0; group < mesh.lineExtents.size(); ++group) {
        if (!isNear(mesh.lineExtents[group])) continue;
        const std::size_t first = group * Mesh::kLinesTogether;
        for (std::size_t i = first; i < std::min(first + Mesh::kLinesTogether, mesh.lines.size()); ++i) {
            const Mesh::Line& l = mesh.lines[i];
            const auto a = projection.toScreen({l.ax, l.ay, l.az}), b = projection.toScreen({l.bx, l.by, l.bz});
            if (!a.visible || !b.visible) continue;
            const double dx = b.x - a.x, dy = b.y - a.y, square = dx * dx + dy * dy;
            const double t = square > 0 ? std::clamp(((x - a.x) * dx + (y - a.y) * dy) / square, 0.0, 1.0) : 0;
            const double offX = a.x + t * dx - x, offY = a.y + t * dy - y, distance = offX * offX + offY * offY;
            if (distance >= closest) continue;
            const double at[] = {l.ax + t * (l.bx - l.ax), l.ay + t * (l.by - l.ay), l.az + t * (l.bz - l.az)};
            if (std::max({std::fabs(at[0]), std::fabs(at[1]), std::fabs(at[2])}) > kLimit) continue;
            closest = distance;
            line = &l;
            along = t;
        }
    }
    if (!line) return best;
    const SpacePoint at{line->ax + along * (line->bx - line->ax), line->ay + along * (line->by - line->ay),
                        line->az + along * (line->bz - line->az)};
    const double depth = projection.toScreen(at).depth;
    // Unless it's clearly behind
    if (!best || depth < best->depth + 8) return SpaceTrace{at, depth};
    return best;
}

std::string describe(const Curve& curve, const View& v, const std::array<double, 3>& at, double pixel) {
    const double units[] = {v.unitsX * pixel, v.unitsY * pixel, v.unitsZ * pixel};
    std::array<double, 3> world = toWorld(v, at);
    std::string text[3];
    for (int i = 0; i < 3; ++i) text[i] = readoutNumber(world[std::size_t(i)], units[i]);
    // For z = f(x, y), z is calculated from exactly the x and y that are shown.
    double closest = 3; // pixels
    for (const Surface& s : curve.space.surfaces) {
        if (s.type != Surface::Height) continue;
        std::array<double, 3> rounded;
        for (std::size_t i = 0; i < 3; ++i) rounded[i] = std::strtod(text[i].c_str(), nullptr);
        const double* const inputs[] = {&rounded[0], &rounded[1], &rounded[2]};
        double value;
        s.x.evalInputs(inputs, &value, 1);
        const double off = std::fabs(value - world[std::size_t(s.axis)]) / units[s.axis];
        if (!(off < closest)) continue;
        closest = off;
        text[s.axis] = exactNumber(value, units[s.axis]);
    }
    return "(" + text[0] + ", " + text[1] + ", " + text[2] + ")";
}

} // namespace desmic
