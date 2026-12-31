// Plots in a compact form, for keeping many of them. Unpacking gives back the same bits.
#pragma once
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "plot.h"

namespace desmic {

class PackedGeometry {
public:
    explicit PackedGeometry(const Geometry& geometry);
    Geometry unpack() const;
    std::size_t bytes() const; // that this takes up

private:
    Geometry frame_; // everything but the segments, parameters and triangles
    std::size_t segments_ = 0, parameters_ = 0, vertices_ = 0, meshIds_ = 0;
    std::vector<std::pair<std::size_t, float>> kinds_; // where each run ends, and its value
    std::vector<std::uint8_t> data_;
};

} // namespace desmic
