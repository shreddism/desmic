// Plots 3D graphs: surfaces as triangles, and curves as lines through space.
#pragma once
#include <array>
#include <optional>

#include "plot.h"

namespace desmic {

// Everything that a curve has in the cube of a 3D view. Called by `plot`.
Geometry plotSpace(const Curve& curve, const View& view, double detail, CurveParts* parts = nullptr);

// Fills in the extents.
void measureExtents(Mesh& mesh);

// Where a ray from `origin` first meets a triangle, in multiples of `direction`. Leaves out what's
// beyond `limit` pixels from the center along an axis.
struct Hit {
    double along;
    std::array<double, 3> at;
};
std::optional<Hit> firstHit(const Mesh& mesh, const std::array<double, 3>& origin,
                            const std::array<double, 3>& direction, double limit);

} // namespace desmic
