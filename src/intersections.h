// Finds where the lines of one expression cross those of others.
#pragma once
#include <memory>
#include <span>
#include <vector>

#include "plot.h"

namespace desmic {

struct PlottedCurve {
    std::shared_ptr<const Curve> curve;
    std::shared_ptr<const Geometry> geometry; // of that same curve
};

struct Intersection {
    double x, y; // world position
};

// Where the lines of `curve` meet those of `others`, or each other if it has several. Only
// what was plotted is searched, but the positions are as accurate as the functions. Where
// lines run along each other there are none, and neither if they'd be too dense to tell apart.
std::vector<Intersection> intersections(const PlottedCurve& curve,
                                        std::span<const PlottedCurve> others);

} // namespace desmic
