// How a graph is drawn.
#pragma once
#include <array>
#include <string>

namespace desmic {

enum class LineStyle { Solid, Dashed, Dotted };
enum class PointStyle { Filled, Open, Cross };

struct Style {
    std::array<float, 3> color{};
    float opacity = 1;
    float lineWidth = 2.5f; // pixels
    LineStyle line = LineStyle::Solid;
    float fillOpacity = 0.25f;
    float pointSize = 10; // pixels across
    PointStyle point = PointStyle::Filled;
    bool label = false;
    std::string labelText{}; // empty shows the coordinates
    bool operator==(const Style&) const = default;
};

} // namespace desmic
