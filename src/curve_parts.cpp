#include "curve_parts.h"

#include <cmath>

#include "hash.h"
#include "parallel.h"

namespace desmic {

PartedRange::PartedRange(double from, double to) : from(from), to(to) {
    // Not a round number, so that samples don't fall in step with periodic curves. A bit less than
    // one, as ranges are often 1, 2 or 4 long, which then just need the fewest parts.
    constexpr double kUneven = 0.9973;
    int exponent = 0;
    std::frexp((to - from) / kUneven, &exponent);
    length = std::ldexp(kUneven, exponent) / kMost;
    // Far from 0, there wouldn't be enough digits for the steps.
    constexpr double kFar = 1e9;
    if (std::max(std::fabs(from), std::fabs(to)) > kFar * length) origin = from;
    begin = std::int64_t(std::floor((from - origin) / length));
    end = std::max(begin + 1, std::int64_t(std::ceil((to - origin) / length)));
}

CurveParts::Entry* CurveParts::find(std::size_t hash, const Source& source) {
    const auto [first, last] = index_.equal_range(hash);
    for (auto i = first; i != last; ++i) {
        if (!(i->second->source == source)) continue;
        entries_.splice(entries_.begin(), entries_, i->second);
        return &entries_.front();
    }
    return nullptr;
}

std::vector<CurveParts::Part> CurveParts::get(const Source& source, const PartedRange& range,
                                              const std::function<CurvePart(std::int64_t)>& plot) {
    Hash h;
    for (const Program* p : {&source.x, &source.y, &source.z}) h.add(*p);
    for (const double v : {source.view.cx, source.view.cy, source.view.unitsX, source.detail, source.length}) h.add(v);
    const std::size_t hash = h.value();

    std::vector<Part> parts(std::size_t(range.end - range.begin));
    std::vector<std::size_t> missing;
    {
        std::lock_guard lock(mutex_);
        const Entry* entry = find(hash, source);
        for (std::size_t i = 0; i < parts.size(); ++i) {
            if (entry)
                if (const auto found = entry->parts.find(range.begin + std::int64_t(i)); found != entry->parts.end())
                    parts[i] = found->second;
            if (!parts[i]) missing.push_back(i);
        }
    }
    if (missing.empty()) return parts;
    parallelFor(missing.size(), [&](std::size_t k) {
        parts[missing[k]] = std::make_shared<const CurvePart>(plot(range.begin + std::int64_t(missing[k])));
    });
    if (stopped()) { // some may be incomplete
        for (Part& part : parts)
            if (!part) part = std::make_shared<const CurvePart>();
        return parts;
    }

    std::list<Entry> old; // freed without the lock
    std::lock_guard lock(mutex_);
    Entry* entry = find(hash, source);
    if (!entry) {
        entries_.push_front({hash, source, {}, 0});
        index_.emplace(hash, entries_.begin());
        entry = &entries_.front();
    }
    for (const std::size_t i : missing) {
        if (!entry->parts.emplace(range.begin + std::int64_t(i), parts[i]).second) continue;
        entry->bytes += parts[i]->bytes();
        bytes_ += parts[i]->bytes();
    }
    while (bytes_ > limit_ && !entries_.empty()) {
        const auto last = std::prev(entries_.end());
        const auto [from, to] = index_.equal_range(last->hash);
        index_.erase(std::find_if(from, to, [&](const auto& e) { return e.second == last; }));
        bytes_ -= last->bytes;
        old.splice(old.end(), entries_, last);
    }
    return parts;
}

void CurveParts::clear() {
    std::list<Entry> old;
    std::lock_guard lock(mutex_);
    old.swap(entries_);
    index_.clear();
    bytes_ = 0;
}

std::size_t CurveParts::bytes() const {
    std::lock_guard lock(mutex_);
    return bytes_;
}

std::vector<CurveParts::Part> partsOf(CurveParts* known, const CurveParts::Source& source, const PartedRange& range,
                                      const std::function<CurvePart(std::int64_t)>& plot) {
    if (known) return known->get(source, range, plot);
    std::vector<CurveParts::Part> parts(std::size_t(range.end - range.begin));
    parallelFor(parts.size(), [&](std::size_t i) {
        parts[i] = std::make_shared<const CurvePart>(plot(range.begin + std::int64_t(i)));
    });
    for (CurveParts::Part& part : parts) // if it was stopped
        if (!part) part = std::make_shared<const CurvePart>();
    return parts;
}

} // namespace desmic
