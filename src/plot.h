// Turns a compiled curve into line segments and triangles for a given view.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <optional>
#include <utility>
#include <vector>

#include "expression.h"

namespace desmic {

// Everything about positions is in units of the axes, which are the powers of ten on a
// logarithmic one: there, a center of 2 means 100.
inline double fromAxis(double v, bool isLog) { return isLog ? std::pow(10, v) : v; }
inline double toAxis(double v, bool isLog) { return isLog ? std::log10(v) : v; }

struct View {
    double cx = 0, cy = 0; // of the center
    double unitsX = 0.02, unitsY = 0.02; // per pixel along each axis
    double width = 1, height = 1; // pixels
    bool logX = false, logY = false;
    bool operator==(const View&) const = default;

    // World units per pixel, at that position on an axis.
    double unitsAt(bool isX, double value) const {
        const double units = isX ? unitsX : unitsY;
        if (!(isX ? logX : logY)) return units;
        return std::max(std::fabs(value) * std::numbers::ln10 * units, 1e-300);
    }
};

struct Segment {
    float ax, ay, bx, by;
    float start = 0; // distance along the curve from its beginning to a, for dashes
    float kind = 0;  // or one of these:
};
inline constexpr float kDashed = 1; // at the edge of a strict inequality
// The whole rectangle with corners a and b, with a at the lower left. Stands for a curve that goes
// up and down so quickly that it fills this.
inline constexpr float kFilled = 2;

struct Vertex {
    float x, y;
};

// Vertices are pixels (y up) relative to a double-precision origin, so they
// stay exact at deep zoom and can be redrawn under a different view.
struct Geometry {
    double originX = 0, originY = 0, unitsX = 1, unitsY = 1;
    bool logX = false, logY = false;
    std::vector<Segment> segments;
    std::vector<std::pair<double, double>> parameters; // parametric: t at a and b per segment
    // Where the segments of each line end: first those of the boundaries, then parametric ones.
    std::vector<std::size_t> ends;
    std::vector<Vertex> triangles; // the filled region, three vertices each
    struct Extent {
        float x0, y0, x1, y1;
    };
    std::vector<Extent> extents; // of each kTogether segments, to find those near a position
    static constexpr std::size_t kTogether = 128;

    // Between pixels and the coordinates that expressions use.
    double worldX(double pixel) const { return fromAxis(originX + pixel * unitsX, logX); }
    double worldY(double pixel) const { return fromAxis(originY + pixel * unitsY, logY); }
    double pixelX(double world) const { return (toAxis(world, logX) - originX) / unitsX; }
    double pixelY(double world) const { return (toAxis(world, logY) - originY) / unitsY; }
};

// Extra area plotted on each side, as a fraction of the view. It leaves room to
// pan before the curve has to be plotted again.
inline constexpr double kOverscan = 0.25;

// How closely to look, for patterns too dense for the usual way. The time they take grows
// with its square at most. At the maximum, equations are evaluated at every pixel.
inline constexpr int kMaxDetail = 4;

// The detail is a whole number, or 1/2 or 1/4 of one for something that's quick to calculate but
// a bit less accurate.
Geometry plot(const Curve& curve, const View& view, double detail = 1);
// Whether what was plotted for one view is enough to show another.
bool covers(const View& plotted, const View& view);

// Fills in how far each segment is along its run of connected ones, within a line.
void measureRuns(Geometry& geometry);
// The same for the extents.
void measureExtents(Geometry& geometry);

struct NearestPoint {
    double x, y;              // world position
    std::size_t line = 0;     // which one, as in Geometry::ends
    bool steep = false;       // goes up or down more than sideways
    bool filled = false;      // it's somewhere in a rectangle that the line fills
    double t = 0, tUnits = 0; // parametric: the parameter, and its change per pixel
};
// The closest place to (x, y) on a plotted line, if it's within `pixels`.
std::optional<NearestPoint> nearestOnLine(const Geometry& geometry, double x, double y,
                                          double pixels);

} // namespace desmic
