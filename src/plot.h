// Turns a compiled curve into line segments and triangles for a given view.
#pragma once
#include <cmath>
#include <cstddef>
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
};

struct Segment {
    float ax, ay, bx, by;
    float start = 0;  // distance along the curve from its beginning to a, for dashes
    float dashed = 0; // 1 for the edges of strict inequalities
};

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

Geometry plot(const Curve& curve, const View& view, int detail = 1);
// Whether what was plotted for one view is enough to show another.
bool covers(const View& plotted, const View& view);

// Fills in how far each segment is along its run of connected ones.
void measureRuns(std::vector<Segment>& segments);

struct NearestPoint {
    double x, y;              // world position
    double t = 0, tUnits = 0; // parametric: the parameter, and its change per pixel
};
// The closest place to (x, y) on a plotted line, if it's within `pixels`.
std::optional<NearestPoint> nearestOnLine(const Geometry& geometry, double x, double y,
                                          double pixels);

} // namespace desmic
