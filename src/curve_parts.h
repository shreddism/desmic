// Parts of parametric curves. They begin at the same places whatever range the parameter has, so that
// a slider that changes only the range needs nothing new but the part where the curve ends.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

#include "plot.h"

namespace desmic {

// Which parts a range consists of: 16 to 32, and those at its ends usually go on beyond it.
struct PartedRange {
    static constexpr int kMost = 32;

    PartedRange(double from, double to);
    // The first sample of a part, where the one before ends too, and those after it. The parts
    // have `count` steps each.
    double at(std::int64_t part, int sample, int count) const {
        return origin + (double(part) * count + sample) * (length / count);
    }
    double at(std::int64_t part) const { return at(part, 0, 1); }

    double from, to;
    double origin = 0, length = 1;
    std::int64_t begin = 0, end = 1;
};

struct CurvePart {
    std::vector<Segment> segments;  // in 2D
    std::vector<Mesh::Line> lines;  // in 3D
    std::vector<std::pair<double, double>> parameters; // for either: t at both ends
    std::size_t bytes() const {
        return sizeof *this + segments.capacity() * sizeof segments[0] + lines.capacity() * sizeof lines[0] +
               parameters.capacity() * sizeof parameters[0];
    }
};

// Those that were plotted last. Can be used by several threads.
class CurveParts {
public:
    explicit CurveParts(std::size_t limit = std::size_t(16) << 20) : limit_(limit) {}

    using Part = std::shared_ptr<const CurvePart>;
    // What a part looks like depends on this, and on its number.
    struct Source {
        Program x, y, z; // the last one only in 3D
        View view;
        double detail, origin, length;
        bool operator==(const Source&) const = default;
    };
    // All parts of a range. Calls `plot` for those that aren't there yet, from several threads.
    std::vector<Part> get(const Source& source, const PartedRange& range,
                          const std::function<CurvePart(std::int64_t)>& plot);
    void clear();
    std::size_t bytes() const;

private:
    struct Entry {
        std::size_t hash;
        Source source;
        std::unordered_map<std::int64_t, Part> parts;
        std::size_t bytes = 0;
    };
    Entry* find(std::size_t hash, const Source& source);

    mutable std::mutex mutex_;
    std::size_t limit_, bytes_ = 0;
    std::list<Entry> entries_; // used last first
    std::unordered_multimap<std::size_t, std::list<Entry>::iterator> index_;
};

// The same without remembering them, if `known` is null.
std::vector<CurveParts::Part> partsOf(CurveParts* known, const CurveParts::Source& source, const PartedRange& range,
                                      const std::function<CurvePart(std::int64_t)>& plot);

// All lines of these parts, up to where the range ends. at(line, second, t) moves one end of a line to
// the position at t, and tells whether it's on the screen. Neither happens if it's undefined there.
template <class Line, class Position>
void joinParts(const std::vector<CurveParts::Part>& parts, std::vector<Line> CurvePart::* lines, const PartedRange& range,
               Position at, std::vector<Line>& out, std::vector<std::pair<double, double>>& parameters) {
    std::size_t count = 0;
    for (const auto& part : parts) count += ((*part).*lines).size();
    out.reserve(count + 2);
    parameters.reserve(count + 2);
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const std::vector<Line>& all = (*parts[i]).*lines;
        const auto& along = parts[i]->parameters;
        const std::int64_t number = range.begin + std::int64_t(i);
        if (range.at(number) >= range.from && range.at(number + 1) <= range.to) {
            out.insert(out.end(), all.begin(), all.end());
            parameters.insert(parameters.end(), along.begin(), along.end());
            continue;
        }
        for (std::size_t k = 0; k < all.size(); ++k) {
            Line line = all[k];
            auto [a, b] = along[k]; // in either direction
            if (std::max(a, b) <= range.from || std::min(a, b) >= range.to) continue;
            for (const bool second : {false, true}) {
                double& t = second ? b : a;
                const double inside = std::clamp(t, range.from, range.to);
                if (inside == t) continue;
                at(line, second, inside);
                t = inside;
            }
            out.push_back(line);
            parameters.emplace_back(a, b);
        }
    }
    // Right behind a jump, all that's left of the curve may be a single position at its end.
    for (const double t : {range.from, range.to}) {
        Line line{};
        if (!at(line, false, t) || !at(line, true, t)) continue;
        const bool first = t == range.from;
        if (!out.empty()) {
            const auto [a, b] = first ? parameters.front() : parameters.back();
            const Line& last = first ? out.front() : out.back();
            const bool second = std::fabs(b - t) < std::fabs(a - t);
            const float x = second ? last.bx : last.ax, y = second ? last.by : last.ay;
            float apart = std::fabs(x - line.ax) + std::fabs(y - line.ay);
            if constexpr (requires { line.az; }) apart += std::fabs((second ? last.bz : last.az) - line.az);
            if (apart < 1) continue;
        }
        out.insert(first ? out.begin() : out.end(), line);
        parameters.insert(first ? parameters.begin() : parameters.end(), {t, t});
    }
}

} // namespace desmic
