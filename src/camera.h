// How a 3D graph is seen on the screen.
#pragma once
#include <algorithm>
#include <array>
#include <optional>
#include <string>

#include "plot.h"

namespace desmic {

constexpr int kUsualPerspective = 40; // percent

// What the graph is looked at from, and what's in its cube.
struct SpaceView {
    // From 5 below 0 to 5 above it
    View view{0, 0, 10 / kSpacePixels, 10 / kSpacePixels, kSpacePixels, kSpacePixels,
              false, false, true, 0, 10 / kSpacePixels};
    double turn = 30, tilt = 22; // degrees: around the z axis, and above the plane
    bool operator==(const SpaceView&) const = default;

    // By that many pixels on the screen
    void rotate(double dx, double dy);
};

// Between the pixels of a Mesh and those on the screen.
class Projection {
public:
    using Point = std::array<double, 3>;
    struct OnScreen {
        double x, y;
        double depth; // larger further away
        bool visible; // or behind the viewer
    };
    struct Ray {
        Point origin, direction; // which has a length of 1
    };

    Projection() = default;
    // Into a rectangle whose upper left corner is at (x, y).
    // `perspective` is in percent of the strongest.
    Projection(const SpaceView& view, int perspective, double x, double y, double width, double height);

    OnScreen toScreen(const Point& p) const;
    // How far from there on the screen anything can be that's within `radius` of p.
    double reach(const Point& p, double radius) const;
    Ray ray(double x, double y) const; // what's seen in that place
    // Pixels on the screen for one of a Mesh in the middle.
    double scale() const { return scale_; }
    const Point& right() const { return right_; }
    const Point& up() const { return up_; }
    const Point& toViewer() const { return toViewer_; }
    // 1 / distance of the viewer from the center, in pixels of a Mesh, or 0 without perspective
    double nearness() const { return nearness_; }
    // For OpenGL, by columns
    std::array<float, 16> matrix() const;
    bool operator==(const Projection&) const = default;

private:
    Point right_{}, up_{}, toViewer_{};
    double scale_ = 1, nearness_ = 0;
    double centerX_ = 0, centerY_ = 0, width_ = 1, height_ = 1;
};

// The world coordinates in a view for pixels of its Mesh, and the reverse.
std::array<double, 3> toWorld(const View& view, const std::array<double, 3>& pixels);
std::array<double, 3> toPixels(const View& view, const std::array<double, 3>& world);

// What the mouse is on, if that belongs to the curve.
struct SpaceTrace {
    std::array<double, 3> at; // in pixels of the Mesh
    double depth;             // on the screen, to compare it with others
};
// `reach` is how many pixels on the screen a line can be away.
std::optional<SpaceTrace> trace(const Mesh& mesh, const Projection& projection, double x, double y,
                                double reach);
// The coordinates of a place on a curve, as precise as makes sense if a pixel on the screen is that many
// of the Mesh.
std::string describe(const Curve& curve, const View& view, const std::array<double, 3>& at, double pixel);

} // namespace desmic
