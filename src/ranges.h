// Which values a program can have within a rectangle, without trying every place in it. Plots of
// equations and inequalities use this to skip where there's nothing to find.
#pragma once
#include <cstddef>

#include "program.h"

namespace desmic {

struct Range {
    double low, high; // both undefined if nothing is known, or if some values may be undefined
    bool operator==(const Range&) const = default;
};

// Whether rangesOf knows this operation. For the others, it would always answer that it can't tell.
bool hasRange(Op op);

// The results of a program are somewhere in out[i] for all places in x[i] and y[i]. The actual
// range can be smaller, more so for large rectangles.
void rangesOf(const Program& program, const Range* x, const Range* y, Range* out, std::size_t n);
// The same for a program with a third input.
void rangesOf(const Program& program, const Range* x, const Range* y, const Range* z, Range* out,
              std::size_t n);

} // namespace desmic
