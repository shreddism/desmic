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
    void request(int id, std::shared_ptr<const Curve> curve, const View& view);
    void remove(int id);
    // Latest finished geometry, or null.
    std::shared_ptr<const Geometry> result(int id) const;
    bool idle() const;

private:
    struct Slot {
        std::shared_ptr<const Curve> curve;
        View view;
        bool pending = false, running = false;
        std::uint64_t serial = 0;    // tells apart slots that reuse an id
        std::uint64_t lastStart = 0; // least recently started goes first
        std::shared_ptr<const Geometry> result;
    };
    void work();
    Slot* nextSlot(int& id);

    std::function<void()> onResult_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::map<int, Slot> slots_;
    std::uint64_t counter_ = 0;
    bool stopping_ = false;
    std::vector<std::thread> threads_;
};

} // namespace desmic
