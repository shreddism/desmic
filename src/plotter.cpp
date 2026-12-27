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

void Plotter::request(int id, std::shared_ptr<const Curve> curve, const View& view) {
    {
        std::lock_guard lock(mutex_);
        Slot& s = slots_[id];
        if (!s.serial) s.serial = ++counter_;
        s.curve = std::move(curve);
        s.view = view;
        s.pending = true;
    }
    wake_.notify_one();
}

void Plotter::remove(int id) {
    std::lock_guard lock(mutex_);
    slots_.erase(id);
}

std::shared_ptr<const Geometry> Plotter::result(int id) const {
    std::lock_guard lock(mutex_);
    const auto it = slots_.find(id);
    return it == slots_.end() ? nullptr : it->second.result;
}

bool Plotter::idle() const {
    std::lock_guard lock(mutex_);
    return std::none_of(slots_.begin(), slots_.end(),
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

void Plotter::work() {
    std::unique_lock lock(mutex_);
    for (;;) {
        int id = 0;
        Slot* slot = nullptr;
        wake_.wait(lock, [&] { return stopping_ || (slot = nextSlot(id)); });
        if (stopping_) return;
        slot->pending = false;
        slot->running = true;
        slot->lastStart = ++counter_;
        const auto curve = slot->curve;
        const View view = slot->view;
        const std::uint64_t serial = slot->serial;

        lock.unlock();
        auto geometry = std::make_shared<const Geometry>(plot(*curve, view));
        lock.lock();

        const auto it = slots_.find(id);
        if (it == slots_.end() || it->second.serial != serial) continue;
        it->second.running = false;
        it->second.result = std::move(geometry);
        lock.unlock();
        onResult_();
        lock.lock();
    }
}

} // namespace desmic
