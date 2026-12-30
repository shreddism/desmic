#include "plotter.h"

#include <algorithm>

namespace desmic {

Plotter::Plotter(std::function<void()> onResult) : onResult_(std::move(onResult)) {
    // Leave a core for the interface.
    const unsigned count = std::max(2u, std::thread::hardware_concurrency()) - 1;
    for (unsigned i = 0; i < count; ++i) threads_.emplace_back([this] { work(); });
}

Plotter::~Plotter() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    for (std::thread& t : threads_) t.join();
}

void Plotter::request(int id, std::shared_ptr<const Curve> curve, const View& view, int detail) {
    {
        std::lock_guard lock(mutex_);
        Slot& s = slots_[id];
        if (!s.serial) s.serial = ++counter_;
        s.curve = std::move(curve);
        s.view = view;
        s.detail = detail;
        s.pending = true;
    }
    wake_.notify_one();
}

void Plotter::remove(int id) {
    {
        std::lock_guard lock(mutex_);
        if (!slots_.erase(id) || intersected_ < 0) return;
        intersectionsPending_ = true;
    }
    wake_.notify_one();
}

void Plotter::intersect(int id) {
    {
        std::lock_guard lock(mutex_);
        if (id == intersected_) return;
        intersected_ = id;
        intersections_ = nullptr;
        intersectionsPending_ = id >= 0;
        if (id < 0) return;
    }
    wake_.notify_one();
}

std::shared_ptr<const std::vector<Intersection>> Plotter::intersections() const {
    std::lock_guard lock(mutex_);
    return intersections_;
}

std::shared_ptr<const Geometry> Plotter::result(int id) const {
    std::lock_guard lock(mutex_);
    const auto it = slots_.find(id);
    return it == slots_.end() ? nullptr : it->second.result;
}

bool Plotter::idle() const {
    std::lock_guard lock(mutex_);
    return !intersectionsPending_ && !intersectionsRunning_ &&
           std::none_of(slots_.begin(), slots_.end(),
                               [](const auto& s) { return s.second.pending || s.second.running; });
}

Plotter::Slot* Plotter::nextSlot(int& id) {
    Slot* best = nullptr;
    for (auto& [slotId, s] : slots_) {
        if (!s.pending || s.running || (best && best->lastStart <= s.lastStart)) continue;
        best = &s;
        id = slotId;
    }
    return best;
}

// Called with the lock, and returns with it.
void Plotter::findIntersections(std::unique_lock<std::mutex>& lock) {
    intersectionsPending_ = false;
    intersectionsRunning_ = true;
    const int id = intersected_;
    PlottedCurve curve;
    std::vector<PlottedCurve> others;
    for (const auto& [slotId, s] : slots_) {
        if (!s.result) continue;
        if (slotId == id) curve = {s.resultCurve, s.result};
        else others.push_back({s.resultCurve, s.result});
    }

    lock.unlock();
    auto found = std::make_shared<const std::vector<Intersection>>(
        desmic::intersections(curve, others));
    lock.lock();

    intersectionsRunning_ = false;
    if (id != intersected_) return;
    intersections_ = std::move(found);
    lock.unlock();
    onResult_();
    lock.lock();
}

void Plotter::work() {
    std::unique_lock lock(mutex_);
    for (;;) {
        int id = 0;
        Slot* slot = nullptr;
        wake_.wait(lock, [&] { 
            return stopping_ || (slot = nextSlot(id)) ||
                   (intersectionsPending_ && !intersectionsRunning_);
        });
        if (stopping_) return;
        if (!slot) { // the curves themselves come first
            findIntersections(lock);
            continue;
        }
        slot->pending = false;
        slot->running = true;
        slot->lastStart = ++counter_;
        const auto curve = slot->curve;
        const View view = slot->view;
        const int detail = slot->detail;
        const std::uint64_t serial = slot->serial;

        lock.unlock();
        auto geometry = std::make_shared<const Geometry>(plot(*curve, view, detail));
        lock.lock();

        const auto it = slots_.find(id);
        if (it == slots_.end() || it->second.serial != serial) continue;
        it->second.running = false;
        it->second.result = std::move(geometry);
        it->second.resultCurve = curve;
        if (intersected_ >= 0) intersectionsPending_ = true;
        lock.unlock();
        onResult_();
        lock.lock();
    }
}

} // namespace desmic
