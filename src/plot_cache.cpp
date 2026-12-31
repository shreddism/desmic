#include "plot_cache.h"

#include <bit>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <utility>

namespace desmic {
namespace {

class Hash {
public:
    void add(std::uint64_t v) {
        v = (v ^ value_) * 0x9e3779b97f4a7c15u;
        value_ = v ^ v >> 32;
    }
    // What's equal needs equal hashes: 0 and -0, and anything undefined.
    void add(double v) { add(std::bit_cast<std::uint64_t>(v == 0 ? 0.0 : v != v ? kNaN : v)); }
    void add(const Program& p) {
        add(std::uint64_t(p.result));
        for (const Program::Constant& c : p.constants) add(std::uint64_t(c.reg)), add(c.value);
        for (const Instr& i : p.code) {
            add(std::uint64_t(i.op) << 48 | std::uint64_t(i.a) << 32 | std::uint64_t(i.b) << 16 |
                i.c);
            add(i.imm);
        }
        for (const Program::Loop& l : p.loops) add(l.body);
    }
    std::size_t value() const { return std::size_t(value_); }

private:
    std::uint64_t value_ = 1;
};

std::size_t hashOf(const Curve& c) {
    Hash h;
    for (const Boundary& b : c.boundaries) h.add(std::uint64_t(b.type)), h.add(b.function);
    for (const Program& p : c.regions) h.add(p);
    for (const Parametric& p : c.parametric) h.add(p.x), h.add(p.y), h.add(p.from), h.add(p.to);
    for (const Polygon& p : c.polygons)
        for (const auto& [x, y] : p.points) h.add(x), h.add(y);
    for (const Surface& s : c.space.surfaces) {
        h.add(std::uint64_t(s.type) << 8 | std::uint64_t(s.axis));
        h.add(s.x), h.add(s.y), h.add(s.z);
        if (s.domain) h.add(*s.domain);
        for (int i = 0; i < 2; ++i) h.add(s.from[i]), h.add(s.to[i]);
    }
    for (const Program& p : c.space.solids) h.add(p);
    for (const SpaceCurve& s : c.space.curves)
        h.add(s.x), h.add(s.y), h.add(s.z), h.add(s.from), h.add(s.to);
    for (const Shape& s : c.space.shapes) {
        h.add(std::uint64_t(s.type)), h.add(s.radius);
        for (const SpacePoint& p : s.points)
            for (const double v : p) h.add(v);
    }
    return h.value();
}

std::size_t bytesOf(const Program& p) {
    std::size_t sum = sizeof p + p.code.size() * sizeof p.code[0] +
                      p.constants.size() * sizeof p.constants[0];
    for (const Program::Loop& l : p.loops) sum += sizeof l + bytesOf(l.body);
    return sum;
}

std::size_t bytesOf(const Curve& c) {
    std::size_t sum = sizeof c;
    for (const Boundary& b : c.boundaries) {
        sum += sizeof b + bytesOf(b.function) + (b.domain ? bytesOf(*b.domain) : 0);
        for (const Program& p : b.waves.phases) sum += bytesOf(p);
        for (const Program& p : b.waves.divisors) sum += bytesOf(p);
    }
    for (const Program& p : c.regions) sum += bytesOf(p);
    for (const Polygon& p : c.polygons) sum += sizeof p + p.points.size() * sizeof p.points[0];
    for (const Parametric& p : c.parametric) sum += sizeof p + bytesOf(p.x) + bytesOf(p.y);
    for (const Surface& s : c.space.surfaces)
        sum += sizeof s + bytesOf(s.x) + bytesOf(s.y) + bytesOf(s.z) + (s.domain ? bytesOf(*s.domain) : 0);
    for (const Program& p : c.space.solids) sum += bytesOf(p);
    for (const SpaceCurve& s : c.space.curves) sum += sizeof s + bytesOf(s.x) + bytesOf(s.y) + bytesOf(s.z);
    for (const Shape& s : c.space.shapes) sum += sizeof s + s.points.size() * sizeof s.points[0];
    return sum;
}

} // namespace

PlotCache::Entries::iterator PlotCache::closest(std::size_t hash, const Curve& curve,
                                                const View& view, double detail) {
    auto best = passing_.entries.end();
    double bestDistance = 0;
    const auto [first, last] = index_.equal_range(hash);
    for (auto i = first; i != last; ++i) {
        const Entry& e = *i->second;
        if (e.detail != detail || !covers(e.view, view)) continue;
        const double distance = std::hypot((e.view.cx - view.cx) / view.unitsX,
                                           (e.view.cy - view.cy) / view.unitsY);
        if (best != passing_.entries.end() && distance >= bestDistance) continue;
        if (e.curve.get() != &curve && !(*e.curve == curve)) continue;
        best = i->second;
        bestDistance = distance;
    }
    return best;
}

void PlotCache::moveToFront(Entries::iterator entry, bool kept) {
    Group &from = entry->kept ? kept_ : passing_, &to = kept ? kept_ : passing_;
    to.entries.splice(to.entries.begin(), from.entries, entry);
    from.bytes -= entry->bytes;
    to.bytes += entry->bytes;
    entry->kept = kept;
}

std::optional<PlotCache::Found> PlotCache::find(const Curve& curve, const View& view, double detail) {
    const auto entry = closest(hashOf(curve), curve, view, detail);
    if (entry == passing_.entries.end()) return std::nullopt;
    moveToFront(entry, entry->kept);
    return Found{entry->plot, entry->view};
}

void PlotCache::add(std::shared_ptr<const Curve> curve, const View& view, double detail,
                    std::shared_ptr<const PackedGeometry> plot) {
    const std::size_t hash = hashOf(*curve);
    const auto old = closest(hash, *curve, view, detail);
    if (old != passing_.entries.end() && old->view == view) return moveToFront(old, old->kept);
    const std::size_t bytes = sizeof(Entry) + plot->bytes() + bytesOf(*curve);
    passing_.entries.push_front({hash, std::move(curve), view, detail, std::move(plot), bytes});
    passing_.bytes += bytes;
    index_.emplace(hash, passing_.entries.begin());
    while (this->bytes() > limit_ && !passing_.entries.empty()) {
        const auto last = std::prev(passing_.entries.end());
        const auto [from, to] = index_.equal_range(last->hash);
        for (auto i = from; i != to; ++i) {
            if (i->second != last) continue;
            index_.erase(i);
            break;
        }
        passing_.bytes -= last->bytes;
        passing_.entries.erase(last);
    }
}

void PlotCache::clear() {
    index_.clear();
    passing_ = {};
    kept_ = {};
}

void PlotCache::keep(const Curve& curve, const View& view, double detail) {
    const auto entry = closest(hashOf(curve), curve, view, detail);
    if (entry == passing_.entries.end()) return;
    moveToFront(entry, true);
    // The oldest get in line with the others again.
    while (kept_.bytes > keepLimit_) moveToFront(std::prev(kept_.entries.end()), false);
}

} // namespace desmic
