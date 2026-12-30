#include "plotter.h"

#include <algorithm>

namespace desmic {
namespace {

// A plot that was there for this long is one that somebody may want back. While something
// is dragged, each is there for much less.
constexpr auto kSeen = std::chrono::milliseconds(250);

// Preparing more than this would only push out what was prepared first.
constexpr std::size_t kUpcomingBytes = std::size_t(96) << 20;

} // namespace

Plotter::Plotter(std::function<void()> onResult) : onResult_(std::move(onResult)) {
    // Leave a core for the interface. One thread is always free for what's on the screen.
    const unsigned count = std::max(3u, std::thread::hardware_concurrency()) - 1;
    mostPreparing_ = count - 1;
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

void Plotter::show(Slot& s, std::shared_ptr<const Geometry> geometry,
                   std::shared_ptr<const Curve> curve, const View& view, int detail,
                   std::uint64_t request) {
    s.result = std::move(geometry);
    s.resultCurve = std::move(curve);
    s.resultView = view;
    s.resultDetail = detail;
    s.resultRequest = request;
    s.resultTime = Clock::now();
    if (intersected_ >= 0) intersectionsPending_ = true;
}

void Plotter::keepIfSeen(const Slot& s) {
    if (s.result && Clock::now() - s.resultTime >= kSeen)
        cache_.keep(*s.resultCurve, s.resultView, s.resultDetail);
}

View Plotter::request(int id, std::shared_ptr<const Curve> curve, const View& view, int detail) {
    std::unique_lock lock(mutex_);
    Slot& s = slots_[id]; // only this thread adds and removes them
    if (!s.serial) s.serial = ++counter_;
    keepIfSeen(s);
    const std::uint64_t request = s.requested = ++counter_;
    s.curve = curve;
    s.view = view;
    s.detail = detail;
    const auto found = cache_.find(*curve, view, detail);
    s.pending = !found;
    if (found) {
        lock.unlock();
        auto geometry = std::make_shared<const Geometry>(found->plot->unpack());
        lock.lock();
        show(s, std::move(geometry), std::move(curve), found->view, detail, request);
    }
    const bool work = !found || intersectionsPending_;
    lock.unlock();
    if (work) wake_.notify_one();
    return found ? found->view : view;
}

void Plotter::remove(int id) {
    {
        std::lock_guard lock(mutex_);
        const auto it = slots_.find(id);
        if (it == slots_.end()) return;
        keepIfSeen(it->second);
        slots_.erase(it);
        if (intersected_ < 0) return;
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

void Plotter::remember(bool on) {
    std::lock_guard lock(mutex_);
    if (on == remembers_) return;
    remembers_ = on;
    if (on) return;
    cache_.clear();
    upcoming_.clear();
    begun_.clear();
    ++upcomingSerial_;
}

void Plotter::prepare(std::vector<Upcoming> upcoming, std::size_t first) {
    {
        std::lock_guard lock(mutex_);
        if (!remembers_) return;
        upcoming_ = std::move(upcoming);
        begun_.assign(upcoming_.size(), false);
        aroundUpcoming_ = first;
        upcomingBytes_ = 0;
        ++upcomingSerial_;
        if (upcoming_.empty()) return;
    }
    wake_.notify_all();
}

void Plotter::prepareAround(std::size_t first) {
    std::lock_guard lock(mutex_);
    aroundUpcoming_ = first;
}

bool Plotter::prepared() const {
    std::lock_guard lock(mutex_);
    return !preparing_ && (upcomingBytes_ >= kUpcomingBytes ||
                           std::find(begun_.begin(), begun_.end(), false) == begun_.end());
}

bool Plotter::nextUpcoming(std::size_t& index) const {
    if (preparing_ >= mostPreparing_ || upcomingBytes_ >= kUpcomingBytes) return false;
    const std::size_t n = begun_.size(), around = std::min(aroundUpcoming_, n);
    for (std::size_t distance = 0; distance <= n; ++distance) {
        if (around + distance < n && !begun_[index = around + distance]) return true;
        if (distance <= around && around - distance < n && !begun_[index = around - distance])
            return true;
    }
    return false;
}

// Called with the lock, and returns with it.
void Plotter::prepareNext(std::unique_lock<std::mutex>& lock, std::size_t index) {
    ++preparing_;
    begun_[index] = true;
    const Upcoming next = upcoming_[index];
    const std::uint64_t serial = upcomingSerial_;
    const int detail = next.lines->detail;

    lock.unlock();
    std::vector<Input> inputs = next.lines->inputs;
    if (next.changed >= 0) inputs[std::size_t(next.changed)].text = next.text;
    const auto analyses = analyze(inputs, next.lines->degrees, next.lines->simplify);
    lock.lock();

    bool shown = false;
    for (std::size_t i = 0; i < analyses.size(); ++i) {
        const auto& curve = analyses[i].curve;
        if (stopping_ || serial != upcomingSerial_) break;
        if (!curve || !next.lines->visible[i] || cache_.find(*curve, next.view, detail)) continue;
        lock.unlock();
        auto geometry = std::make_shared<const Geometry>(plot(*curve, next.view, detail));
        auto packed = std::make_shared<const PackedGeometry>(*geometry);
        lock.lock();
        if (serial == upcomingSerial_) upcomingBytes_ += packed->bytes();
        if (remembers_) cache_.add(curve, next.view, detail, std::move(packed));
        // It may have become what's on the screen meanwhile.
        for (auto& [id, s] : slots_) {
            if (s.requested <= s.resultRequest || s.detail != detail || !(s.view == next.view) ||
                !(*s.curve == *curve))
                continue;
            s.pending = false;
            show(s, geometry, s.curve, s.view, detail, s.requested);
            shown = true;
        }
    }
    --preparing_;
    if (!shown) return;
    lock.unlock();
    onResult_();
    lock.lock();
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
        std::size_t upcoming = 0;
        wake_.wait(lock, [&] {
            return stopping_ || (slot = nextSlot(id)) ||
                   (intersectionsPending_ && !intersectionsRunning_) || nextUpcoming(upcoming);
        });
        if (stopping_) return;
        if (!slot) { // the curves themselves come first
            if (intersectionsPending_ && !intersectionsRunning_) findIntersections(lock);
            else prepareNext(lock, upcoming);
            continue;
        }
        slot->pending = false;
        slot->running = true;
        slot->lastStart = ++counter_;
        const auto curve = slot->curve;
        const View view = slot->view;
        const int detail = slot->detail;
        const std::uint64_t serial = slot->serial, request = slot->requested;

        lock.unlock();
        auto geometry = std::make_shared<const Geometry>(plot(*curve, view, detail));
        lock.lock();

        if (const auto it = slots_.find(id); it != slots_.end() && it->second.serial == serial) {
            it->second.running = false;
            // Unless there's already something newer.
            if (request > it->second.resultRequest) {
                show(it->second, geometry, curve, view, detail, request);
                lock.unlock();
                onResult_();
                lock.lock();
            }
        }
        if (!remembers_) continue;
        lock.unlock();
        auto packed = std::make_shared<const PackedGeometry>(*geometry);
        geometry.reset();
        lock.lock();
        if (remembers_) cache_.add(curve, view, detail, std::move(packed));
    }
}

} // namespace desmic
