// How graphs are drawn.
#pragma once
#include <array>
#include <string>

namespace desmic {

enum class LineStyle { Solid, Dashed, Dotted };
enum class PointStyle { Filled, Open, Cross };
enum class PointDrag { Both, X, Y, None }; // along which axes

using Color = std::array<float, 3>;

struct Theme {
    Color background, grid, text;
    std::array<Color, 6> colors; // for graphs
    bool operator==(const Theme&) const = default;
};
inline constexpr Theme kLightTheme{
    {1, 1, 1}, {0.75f, 0.75f, 0.75f}, {0.12f, 0.12f, 0.12f},
    {{{0.78f, 0.27f, 0.25f}, {0.18f, 0.44f, 0.70f}, {0.22f, 0.55f, 0.27f},
      {0.38f, 0.26f, 0.65f}, {0.98f, 0.49f, 0.10f}, {0.10f, 0.10f, 0.10f}}}};
inline constexpr Theme kDarkTheme{
    {0.11f, 0.12f, 0.13f}, {0.33f, 0.35f, 0.37f}, {0.90f, 0.91f, 0.92f},
    {{{0.95f, 0.42f, 0.40f}, {0.38f, 0.67f, 0.96f}, {0.42f, 0.78f, 0.45f},
      {0.70f, 0.56f, 0.95f}, {1.00f, 0.64f, 0.27f}, {0.92f, 0.92f, 0.92f}}}};

struct Style {
    int swatch = 0; // which of the theme's colors, or -1 for `color`
    Color color{};
    std::string colorName{}; // a variable to use instead, if it's a color
    float opacity = 1;
    float lineWidth = 2.5f; // pixels
    LineStyle line = LineStyle::Solid;
    float fillOpacity = 0.25f;
    float pointSize = 10; // pixels across
    PointStyle point = PointStyle::Filled;
    bool label = false;
    std::string labelText{}; // empty shows the coordinates
    bool connect = false;    // points with lines
    PointDrag drag = PointDrag::Both; // as far as its coordinates can change
    bool dragsAlongX() const { return drag == PointDrag::Both || drag == PointDrag::X; }
    bool dragsAlongY() const { return drag == PointDrag::Both || drag == PointDrag::Y; }
    bool operator==(const Style&) const = default;
};

} // namespace desmic
