// Turns a compiled curve into line segments and triangles for a given view.
#pragma once
#include <optional>
#include <utility>
#include <vector>

#include "expression.h"

namespace desmic {

struct View {
    double cx = 0, cy = 0; // world position of the center
    double unitsX = 0.02, unitsY = 0.02; // world units per pixel along each axis
    double width = 1, height = 1; // pixels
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
    std::vector<Segment> segments;
    std::vector<std::pair<double, double>> parameters; // parametric: t at a and b per segment
    std::vector<Vertex> triangles; // the filled region, three vertices each
};

// Extra area plotted on each side, as a fraction of the view. It leaves room to
// pan before the curve has to be plotted again.
inline constexpr double kOverscan = 0.25;

Geometry plot(const Curve& curve, const View& view);

struct NearestPoint {
    double x, y;              // world position
    double t = 0, tUnits = 0; // parametric: the parameter, and its change per pixel
};
// The closest place to (x, y) on a plotted line, if it's within `pixels`.
std::optional<NearestPoint> nearestOnLine(const Geometry& geometry, double x, double y,
                                          double pixels);

} // namespace desmic
