// Plots curves on background threads so the interface never waits for math, and remembers
// them. Threads with nothing else to do plot what may be shown next. Curves that would fall behind
// while they're moving have less detail until they stop.
#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "parallel.h"
#include "curve_parts.h"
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
    std::uint64_t seed = 0; // for random numbers
    bool complex = false, space = false;
    std::vector<int> ids{}; // as in requests
    bool operator==(const PlottedLines&) const = default;
};

// Something that may be shown soon.
struct Upcoming {
    std::shared_ptr<const PlottedLines> lines;
    View view;
    int changed = -1; // the line that has another text, if any
    std::string text{};
    bool operator==(const Upcoming& other) const;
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
    void remove(int id); // may come back
    // The same for one that was deleted: only the last plot of it is still remembered, for undo.
    void forget(int id);
    void clear(); // everything, for another file
    // Latest finished geometry, or null.
    std::shared_ptr<const Geometry> result(int id) const;
    // Keeps looking for where the lines of `id` meet all others, as they change. Only for one
    // at a time; -1 for none.
    void intersect(int id);
    // Those found last, or null. `onResult` is also called for new ones.
    std::shared_ptr<const std::vector<Intersection>> intersections() const;
    bool idle() const; // apart from what's below
    // Until there's a plot for every request, if only a draft, but not for longer than that. Most
    // take less time than a frame, and waiting for them is better than showing the previous one
    // again. Doesn't wait for those that took longer the last time.
    void waitForPlots(std::chrono::duration<double> most) const;
    // How long a plot should take. Curves for which that isn't enough are shown as a draft with
    // less detail first, and in full once there are no new requests. 0 is for no drafts.
    void setPace(std::chrono::duration<double> most);

    // Without this, every request is calculated, and nothing is prepared. It's on at first.
    void remember(bool on);
    // Plots these while there's nothing else to do, instead of any from before. Begins with
    // those closest to `first`, which can change later.
    void prepare(std::vector<Upcoming> upcoming, std::size_t first = 0);
    void prepareAround(std::size_t first);
    bool prepared() const; // done with that

private:
    using Clock = std::chrono::steady_clock;
    using Seconds = std::chrono::duration<double>;
    static constexpr int kDrafts = 2; // each has half the detail of the one before
    struct Slot {
        std::shared_ptr<const Curve> curve;
        View view;
        int detail = 1;
        bool pending = false;
        int running = 0; // threads that are at it, for this request or an earlier one
        std::uint64_t serial = 0;    // tells apart slots that reuse an id
        std::uint64_t requested = 0; // number of the last request
        std::uint64_t lastStart = 0; // least recently started goes first
        Clock::time_point requestTime;
        std::shared_ptr<const PackedGeometry> remembered; // the result, if it's not a small one
        Seconds cost[kDrafts + 1]{}; // of a plot in full and of the drafts; 0 if unknown
        Seconds expected{};          // for what was requested last
        bool draft = false;          // the result is one, and has to be replaced
        Clock::time_point refineTime; // but not before this
        // Set while that happens, and while there's a plot of what was requested
        std::shared_ptr<Stop> refining, plotting;
        std::shared_ptr<const Geometry> result;
        std::shared_ptr<const Curve> resultCurve; // what that shows
        View resultView;
        double resultDetail = 1;
        std::uint64_t resultRequest = 0;
        Clock::time_point resultTime;

        void stop() const { // as nobody needs it anymore
            for (const auto& s : {refining, plotting})
                if (s) s->now();
        }
    };
    void show(Slot& slot, std::shared_ptr<const Geometry> geometry,
              std::shared_ptr<const Curve> curve, const View& view, double detail,
              std::uint64_t request);
    void keepIfSeen(const Slot& slot);
    void drop(PlotCache::Entries entries);
    std::optional<Clock::time_point> tidyTime() const;
    void tidy(std::unique_lock<std::mutex>& lock);
    void announce(std::unique_lock<std::mutex>& lock);
    bool settled(Seconds most = Seconds::max()) const;
    void work();
    void findIntersections(std::unique_lock<std::mutex>& lock);
    Slot* nextSlot(int& id);
    Slot* nextDraft(int& id); // whose time has come
    std::optional<Clock::time_point> nextDraftTime() const;
    int draftFor(const Slot& slot) const;
    void plotSlot(std::unique_lock<std::mutex>& lock, int id, Slot& slot, bool refine);
    void showRemembered(std::unique_lock<std::mutex>& lock, int id, Slot& slot);
    bool nextUpcoming(std::size_t& index) const;
    void prepareNext(std::unique_lock<std::mutex>& lock, std::size_t index);

    std::function<void()> onResult_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    mutable std::condition_variable announced_;
    std::map<int, Slot> slots_;
    std::uint64_t counter_ = 0;
    int intersected_ = -1;
    bool intersectionsPending_ = false, intersectionsRunning_ = false;
    std::shared_ptr<const std::vector<Intersection>> intersections_;
    PlotCache cache_; // empty unless this is on:
    bool remembers_ = true;
    CurveParts parts_; // the same; doesn't need the lock
    Seconds pace_{};
    std::vector<Upcoming> upcoming_;
    std::vector<bool> begun_; // which of those
    struct Preparing {
        Upcoming what;
        std::shared_ptr<Stop> stop;
    };
    std::list<Preparing> preparing_; // one for each thread that does so
    std::size_t aroundUpcoming_ = 0, upcomingBytes_ = 0;
    unsigned mostPreparing_ = 0;
    // Freed memory stays with the program, so once it was a lot, it's given back when nothing happens.
    PlotCache::Entries dropped_; // yet to be freed
    std::optional<Clock::time_point> dropTime_;
    std::size_t plottedBytes_ = 0, unpackedBytes_ = 0; // since the last time
    Clock::time_point lastPlot_, lastRequest_;
    bool stopping_ = false;
    std::vector<std::thread> threads_;
};

} // namespace desmic
