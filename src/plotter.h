// Plots curves on background threads so the interface never waits for math.
#pragma once
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "intersections.h"
#include "plot.h"

namespace desmic {

class Plotter {
public:
    // `onResult` is called from a worker thread whenever new geometry is ready.
    explicit Plotter(std::function<void()> onResult);
    ~Plotter();
    Plotter(const Plotter&) = delete;
    Plotter& operator=(const Plotter&) = delete;

    // Replaces any request for `id` that hasn't started yet.
    void request(int id, std::shared_ptr<const Curve> curve, const View& view, int detail = 1);
    void remove(int id);
    // Latest finished geometry, or null.
    std::shared_ptr<const Geometry> result(int id) const;
    // Keeps looking for where the lines of `id` meet all others, as they change. Only for one
    // at a time; -1 for none.
    void intersect(int id);
    // Those found last, or null. `onResult` is also called for new ones.
    std::shared_ptr<const std::vector<Intersection>> intersections() const;
    bool idle() const;

private:
    struct Slot {
        std::shared_ptr<const Curve> curve;
        View view;
        int detail = 1;
        bool pending = false, running = false;
        std::uint64_t serial = 0;    // tells apart slots that reuse an id
        std::uint64_t lastStart = 0; // least recently started goes first
        std::shared_ptr<const Geometry> result;
        std::shared_ptr<const Curve> resultCurve; // what that shows
    };
    void work();
    void findIntersections(std::unique_lock<std::mutex>& lock);
    Slot* nextSlot(int& id);

    std::function<void()> onResult_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::map<int, Slot> slots_;
    std::uint64_t counter_ = 0;
    int intersected_ = -1;
    bool intersectionsPending_ = false, intersectionsRunning_ = false;
    std::shared_ptr<const std::vector<Intersection>> intersections_;
    bool stopping_ = false;
    std::vector<std::thread> threads_;
};

} // namespace desmic
