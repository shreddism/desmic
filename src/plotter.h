// Plots curves on background threads so the interface never waits for math, and remembers
// them. Threads with nothing else to do plot what may be shown next.
#pragma once
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "intersections.h"
#include "plot.h"
#include "plot_cache.h"

namespace desmic {

// An expression list with everything that its plots depend on.
struct PlottedLines {
    std::vector<Input> inputs;
    std::vector<bool> visible;
    bool degrees = false, simplify = true;
    int detail = 1;
    bool operator==(const PlottedLines&) const = default;
};

// Something that may be shown soon.
struct Upcoming {
    std::shared_ptr<const PlottedLines> lines;
    View view;
    int changed = -1; // the line that has another text, if any
    std::string text{};
};

class Plotter {
public:
    // `onResult` is called from a worker thread whenever new geometry is ready.
    explicit Plotter(std::function<void()> onResult);
    ~Plotter();
    Plotter(const Plotter&) = delete;
    Plotter& operator=(const Plotter&) = delete;

    // Replaces any request for `id` that hasn't started yet. If the plot is remembered, it's
    // the result right away. Returns the view that it's for, which covers `view`.
    View request(int id, std::shared_ptr<const Curve> curve, const View& view, int detail = 1);
    void remove(int id);
    // Latest finished geometry, or null.
    std::shared_ptr<const Geometry> result(int id) const;
    // Keeps looking for where the lines of `id` meet all others, as they change. Only for one
    // at a time; -1 for none.
    void intersect(int id);
    // Those found last, or null. `onResult` is also called for new ones.
    std::shared_ptr<const std::vector<Intersection>> intersections() const;
    bool idle() const; // apart from what's below

    // Without this, every request is calculated, and nothing is prepared. It's on at first.
    void remember(bool on);
    // Plots these while there's nothing else to do, instead of any from before. Begins with
    // those closest to `first`, which can change later.
    void prepare(std::vector<Upcoming> upcoming, std::size_t first = 0);
    void prepareAround(std::size_t first);
    bool prepared() const; // done with that

private:
    using Clock = std::chrono::steady_clock;
    struct Slot {
        std::shared_ptr<const Curve> curve;
        View view;
        int detail = 1;
        bool pending = false, running = false;
        std::uint64_t serial = 0;    // tells apart slots that reuse an id
        std::uint64_t requested = 0; // number of the last request
        std::uint64_t lastStart = 0; // least recently started goes first
        std::shared_ptr<const Geometry> result;
        std::shared_ptr<const Curve> resultCurve; // what that shows
        View resultView;
        int resultDetail = 1;
        std::uint64_t resultRequest = 0;
        Clock::time_point resultTime;
    };
    void show(Slot& slot, std::shared_ptr<const Geometry> geometry,
              std::shared_ptr<const Curve> curve, const View& view, int detail,
              std::uint64_t request);
    void keepIfSeen(const Slot& slot);
    void work();
    void findIntersections(std::unique_lock<std::mutex>& lock);
    Slot* nextSlot(int& id);
    bool nextUpcoming(std::size_t& index) const;
    void prepareNext(std::unique_lock<std::mutex>& lock, std::size_t index);

    std::function<void()> onResult_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::map<int, Slot> slots_;
    std::uint64_t counter_ = 0;
    int intersected_ = -1;
    bool intersectionsPending_ = false, intersectionsRunning_ = false;
    std::shared_ptr<const std::vector<Intersection>> intersections_;
    PlotCache cache_; // empty unless this is on:
    bool remembers_ = true;
    std::vector<Upcoming> upcoming_;
    std::vector<bool> begun_; // which of those
    std::size_t aroundUpcoming_ = 0, upcomingBytes_ = 0;
    std::uint64_t upcomingSerial_ = 0; // tells apart what `prepare` was called with
    unsigned preparing_ = 0, mostPreparing_ = 0; // threads
    bool stopping_ = false;
    std::vector<std::thread> threads_;
};

} // namespace desmic
