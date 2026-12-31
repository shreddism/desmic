// Finds what to show about the place on a curve that the mouse is close to.
#pragma once
#include <optional>
#include <string>

#include "plot.h"

namespace desmic {

// As many digits as are meaningful when a pixel stands for `units`.
std::string readoutNumber(double value, double units);
// For values that were calculated, which don't depend on the zoom. `error` is how far off they
// may be; anything smaller is 0.
std::string exactNumber(double value, double units, double error);
std::string exactNumber(double value, double units);

struct Trace {
    double x, y;
    std::string text; // the coordinates, after the parameter if there is one to show
};
// The place on a curve that's closest to (x, y), if it's within `reach` pixels. `geometry` is the
// curve's plot, and may be null. One coordinate, or the parameter, is rounded to a pixel or a bit
// better, and the rest calculated from that. So the numbers belong together at any zoom.
std::optional<Trace> trace(const Curve& curve, const Geometry* geometry, const View& view, double x,
                           double y, double reach, bool showParameter);

// Whether a place is in what the curve fills, with a region or polygon.
bool fills(const Curve& curve, double x, double y);

} // namespace desmic
