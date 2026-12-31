// Remembers plots, so that going back to one takes no calculation.
#pragma once
#include <cstddef>
#include <list>
#include <memory>
#include <optional>
#include <unordered_map>

#include "expression.h"
#include "packed.h"
#include "plot.h"

namespace desmic {

class PlotCache {
public:
    // The bytes to use at most, and how many of them for plots to keep.
    explicit PlotCache(std::size_t limit = std::size_t(256) << 20,
                       std::size_t keepLimit = std::size_t(128) << 20)
        : limit_(limit), keepLimit_(keepLimit) {}

    struct Found {
        std::shared_ptr<const PackedGeometry> plot;
        View view; // that it was made for, which covers the one asked for
    };
    std::optional<Found> find(const Curve& curve, const View& view, double detail);
    void add(std::shared_ptr<const Curve> curve, const View& view, double detail,
             std::shared_ptr<const PackedGeometry> plot);
    // Lets this one outlast any number of others that aren't marked, such as those that
    // dragging a slider leaves behind.
    void keep(const Curve& curve, const View& view, double detail);
    void clear();
    std::size_t bytes() const { return passing_.bytes + kept_.bytes; }

private:
    struct Entry {
        std::size_t hash;
        std::shared_ptr<const Curve> curve;
        View view;
        double detail;
        std::shared_ptr<const PackedGeometry> plot;
        std::size_t bytes;
        bool kept = false;
    };
    using Entries = std::list<Entry>; // used last first
    struct Group {
        Entries entries;
        std::size_t bytes = 0;
    };
    // Those with the same hash may be for other curves, and other views.
    Entries::iterator closest(std::size_t hash, const Curve& curve, const View& view, double detail);
    void moveToFront(Entries::iterator entry, bool kept);

    std::size_t limit_, keepLimit_;
    Group passing_, kept_;
    std::unordered_multimap<std::size_t, Entries::iterator> index_;
};

} // namespace desmic
