#include "plotter.h"

#include <algorithm>
#include <cmath>

#include "memory_pools.h"
#include "parallel.h"

namespace desmic {
namespace {

// A plot that was there for this long is one that somebody may want back. While something
// is dragged, each is there for much less.
constexpr auto kSeen = std::chrono::milliseconds(250);

// Preparing more than this would only push out what was prepared first.
constexpr std::size_t kUpcomingBytes = std::size_t(96) << 20;

// Requests that follow each other this quickly are from something that moves, and it has stopped
// after this long without one.
constexpr auto kMoving = std::chrono::milliseconds(200), kStill = std::chrono::milliseconds(80);

// Remembered plots up to this size are unpacked right away. For others, that takes a noticeable
// part of a frame.
constexpr std::size_t kSmall = 32 << 10;

// Memory is given back this long after the last plot, if they were that large together. For what was
// dropped, it only has to be long enough for the interface to let go of it as well.
constexpr auto kQuiet = std::chrono::seconds(1);
constexpr auto kDropped = std::chrono::milliseconds(100);
constexpr std::size_t kWorthTidying = std::size_t(32) << 20;

std::size_t bytesOf(const Geometry& g) {
    auto bytes = [](const auto& v) { return v.size() * sizeof v[0]; };
    return bytes(g.segments) + bytes(g.parameters) + bytes(g.triangles) + bytes(g.mesh.vertices) +
           bytes(g.mesh.triangles) + bytes(g.mesh.lines);
}

} // namespace

bool Upcoming::operator==(const Upcoming& o) const {
    return changed == o.changed && text == o.text && view == o.view &&
           (lines == o.lines || *lines == *o.lines);
}

Plotter::Plotter(std::function<void()> onResult) : onResult_(std::move(onResult)) {
    // Leave a core for the interface. Two threads are always free for what's on the screen, so that
    // one can plot what's new while the other still notices that it has to stop.
    const unsigned count = std::max(4u, std::thread::hardware_concurrency()) - 1;
    mostPreparing_ = count - 2;
    for (unsigned i = 0; i < count; ++i) threads_.emplace_back([this] { work(); });
}

Plotter::~Plotter() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
        for (auto& [id, s] : slots_) s.stop();
        for (const Preparing& p : preparing_) p.stop->now();
    }
    wake_.notify_all();
    for (std::thread& t : threads_) t.join();
}

void Plotter::show(Slot& s, std::shared_ptr<const Geometry> geometry,
                   std::shared_ptr<const Curve> curve, const View& view, double detail,
                   std::uint64_t request) {
    s.result = std::move(geometry);
    s.resultCurve = std::move(curve);
    s.resultView = view;
    s.resultDetail = detail;
    s.resultRequest = request;
    s.resultTime = Clock::now();
    s.draft = detail < s.detail;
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
    if (s.refining) std::exchange(s.refining, nullptr)->now();
    if (s.detail != detail) std::fill(std::begin(s.cost), std::end(s.cost), Seconds(0));
    const std::uint64_t request = s.requested = ++counter_;
    const auto found = cache_.find(*curve, view, detail);
    s.curve = curve;
    s.view = found ? found->view : view;
    s.detail = detail;
    const auto now = Clock::now();
    s.refineTime = now - s.requestTime < kMoving ? now + kStill : now;
    s.requestTime = lastRequest_ = now;
    // While something moves, a plot of where it was before is better than none. Afterwards, it would
    // only hold up the new one.
    if (s.plotting) s.plotting->at(s.refineTime);
    s.remembered = found && found->plot->bytes() > kSmall ? found->plot : nullptr;
    s.pending = !found || s.remembered;
    s.expected = found ? Seconds(0) : s.cost[draftFor(s)];
    if (!s.pending) {
        lock.unlock();
        auto geometry = std::make_shared<const Geometry>(found->plot->unpack());
        lock.lock();
        show(s, std::move(geometry), std::move(curve), s.view, detail, request);
    }
    const bool work = s.pending || intersectionsPending_;
    const View result = s.view;
    lock.unlock();
    if (work) wake_.notify_one();
    return result;
}

void Plotter::remove(int id) {
    {
        std::lock_guard lock(mutex_);
        const auto it = slots_.find(id);
        if (it == slots_.end()) return;
        keepIfSeen(it->second);
        it->second.stop();
        slots_.erase(it);
        if (intersected_ < 0) return;
        intersectionsPending_ = true;
    }
    wake_.notify_one();
}

void Plotter::forget(int id) {
    remove(id);
    {
        std::lock_guard lock(mutex_);
        drop(cache_.forget(id));
        // Those would be added later.
        for (const Preparing& p : preparing_) p.stop->now();
    }
    wake_.notify_one();
}

void Plotter::clear() {
    {
        std::lock_guard lock(mutex_);
        for (auto& [id, s] : slots_) s.stop();
        slots_.clear();
        for (const Preparing& p : preparing_) p.stop->now();
        upcoming_.clear();
        begun_.clear();
        intersections_ = nullptr;
        intersectionsPending_ = intersected_ >= 0;
        drop(cache_.clear());
    }
    parts_.clear();
    wake_.notify_one();
}

void Plotter::drop(PlotCache::Entries entries) {
    if (entries.empty()) return;
    dropped_.splice(dropped_.end(), entries);
    dropTime_ = Clock::now();
}

// When to give memory back, if there's any reason to.
std::optional<Plotter::Clock::time_point> Plotter::tidyTime() const {
    if (dropTime_) return *dropTime_ + kDropped;
    if (plottedBytes_ >= kWorthTidying) return lastPlot_ + kQuiet;
    // That goes on for as long as a slider is playing.
    if (plottedBytes_ + unpackedBytes_ >= kWorthTidying) return std::max(lastPlot_, lastRequest_) + kQuiet;
    return std::nullopt;
}

// Called with the lock, and returns with it.
void Plotter::tidy(std::unique_lock<std::mutex>& lock) {
    dropTime_ = std::nullopt;
    plottedBytes_ = unpackedBytes_ = 0;
    PlotCache::Entries dropped = std::exchange(dropped_, {});
    lock.unlock();
    dropped.clear();
    parts_.clear();
    // Plots need a lot of memory for a moment, on many threads. What those keep for later can add up to
    // more than everything that's in use.
    askForPools();
    tidyHelpers();
    lock.lock();
    wake_.notify_all();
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

// There's something new to show. Called with the lock, and returns with it.
void Plotter::announce(std::unique_lock<std::mutex>& lock) {
    lock.unlock();
    announced_.notify_all();
    onResult_();
    lock.lock();
}

bool Plotter::idle() const {
    std::lock_guard lock(mutex_);
    return settled() && std::none_of(slots_.begin(), slots_.end(),
                                     [](const auto& s) { return s.second.draft; });
}

void Plotter::waitForPlots(std::chrono::duration<double> most) const {
    std::unique_lock lock(mutex_);
    announced_.wait_for(lock, most, [&] { return settled(most); });
}

// Leaves out what's expected to take longer than that.
bool Plotter::settled(Seconds most) const {
    return !intersectionsPending_ && !intersectionsRunning_ &&
           std::none_of(slots_.begin(), slots_.end(), [&](const auto& entry) {
               const Slot& s = entry.second;
               return (s.pending || s.running) && s.expected <= most;
           });
}

void Plotter::setPace(std::chrono::duration<double> most) {
    std::lock_guard lock(mutex_);
    pace_ = most;
}

void Plotter::remember(bool on) {
    std::lock_guard lock(mutex_);
    if (on == remembers_) return;
    remembers_ = on;
    if (on) return;
    drop(cache_.clear());
    parts_.clear();
    upcoming_.clear();
    begun_.clear();
    for (const Preparing& p : preparing_) p.stop->now();
    wake_.notify_one();
}

void Plotter::prepare(std::vector<Upcoming> upcoming, std::size_t first) {
    {
        std::lock_guard lock(mutex_);
        if (!remembers_) return;
        upcoming_ = std::move(upcoming);
        begun_.assign(upcoming_.size(), false);
        aroundUpcoming_ = first;
        upcomingBytes_ = 0;
        // What isn't needed anymore would only take time away from the rest.
        for (const Preparing& p : preparing_) {
            const auto same = std::find(upcoming_.begin(), upcoming_.end(), p.what);
            if (same == upcoming_.end()) p.stop->now();
            else if (!p.stop->wasDue()) begun_[std::size_t(same - upcoming_.begin())] = true;
        }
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
    return preparing_.empty() && (upcomingBytes_ >= kUpcomingBytes ||
                           std::find(begun_.begin(), begun_.end(), false) == begun_.end());
}

bool Plotter::nextUpcoming(std::size_t& index) const {
    if (preparing_.size() >= mostPreparing_ || upcomingBytes_ >= kUpcomingBytes) return false;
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
    begun_[index] = true;
    const Upcoming next = upcoming_[index];
    const auto stop = std::make_shared<Stop>();
    const auto entry = preparing_.insert(preparing_.end(), {next, stop});
    const int detail = next.lines->detail;

    lock.unlock();
    const InBackground background;
    const Stoppable stoppable(*stop);
    std::vector<Input> inputs = next.lines->inputs;
    if (next.changed >= 0) inputs[std::size_t(next.changed)].text = next.text;
    const auto analyses = analyze(inputs, next.lines->degrees, next.lines->simplify, next.lines->seed,
                                  next.lines->complex, next.lines->space);
    lock.lock();

    bool shown = false;
    for (std::size_t i = 0; i < analyses.size() && !stop->wasDue(); ++i) {
        const auto& curve = analyses[i].curve;
        if (!curve || !next.lines->visible[i] || cache_.find(*curve, next.view, detail)) continue;
        lock.unlock();
        auto geometry = std::make_shared<const Geometry>(plot(*curve, next.view, detail, &parts_));
        auto packed = stop->wasDue() ? nullptr : std::make_shared<const PackedGeometry>(*geometry);
        lock.lock();
        plottedBytes_ += bytesOf(*geometry);
        lastPlot_ = Clock::now();
        if (stop->wasDue()) break;
        upcomingBytes_ += packed->bytes();
        cache_.add(curve, next.view, detail, std::move(packed),
                   i < next.lines->ids.size() ? next.lines->ids[i] : -1);
        // It may have become what's on the screen meanwhile.
        for (auto& [id, s] : slots_) {
            if ((s.requested <= s.resultRequest && !s.draft) || s.detail != detail ||
                !(s.view == next.view) || !(*s.curve == *curve))
                continue;
            s.pending = false;
            if (s.refining) std::exchange(s.refining, nullptr)->now();
            show(s, geometry, s.curve, s.view, detail, s.requested);
            shown = true;
        }
    }
    preparing_.erase(entry);
    if (shown) announce(lock);
}

Plotter::Slot* Plotter::nextSlot(int& id) {
    Slot* best = nullptr;
    for (auto& [slotId, s] : slots_) {
        // One at a time, but what's remembered doesn't have to wait for that.
        if (!s.pending || (s.running && !s.remembered)) continue;
        if (best && best->lastStart <= s.lastStart) continue;
        best = &s;
        id = slotId;
    }
    return best;
}

Plotter::Slot* Plotter::nextDraft(int& id) {
    const auto now = Clock::now();
    for (auto& [slotId, s] : slots_) {
        if (!s.draft || s.pending || s.running || s.refining || s.refineTime > now) continue;
        id = slotId;
        return &s;
    }
    return nullptr;
}

std::optional<Plotter::Clock::time_point> Plotter::nextDraftTime() const {
    std::optional<Clock::time_point> next;
    for (const auto& [id, s] : slots_)
        if (s.draft && !s.pending && !s.running && !s.refining)
            next = std::min(next.value_or(s.refineTime), s.refineTime);
    return next;
}

// How many times to halve the detail.
int Plotter::draftFor(const Slot& s) const {
    if (pace_ <= Seconds(0) || s.cost[0] <= pace_) return 0;
    // The second is visibly coarse, so it's only for what would take several frames.
    return s.cost[1] <= 4 * pace_ ? 1 : 2;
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
    std::shared_ptr<const std::vector<Intersection>> found;
    {
        const Urgent urgent;
        found = std::make_shared<const std::vector<Intersection>>(
            desmic::intersections(curve, others));
    }
    lock.lock();

    intersectionsRunning_ = false;
    if (id != intersected_) return;
    intersections_ = std::move(found);
    announce(lock);
}

// Called with the lock, and returns with it.
void Plotter::showRemembered(std::unique_lock<std::mutex>& lock, int id, Slot& slot) {
    const auto packed = std::exchange(slot.remembered, nullptr);
    const auto curve = slot.curve;
    const View view = slot.view;
    const int detail = slot.detail;
    const std::uint64_t serial = slot.serial, request = slot.requested;
    slot.pending = false;
    ++slot.running;

    lock.unlock();
    auto geometry = std::make_shared<const Geometry>(packed->unpack());
    lock.lock();

    unpackedBytes_ += bytesOf(*geometry);
    const auto it = slots_.find(id);
    if (it == slots_.end() || it->second.serial != serial) return;
    --it->second.running;
    if (request <= it->second.resultRequest) return;
    show(it->second, std::move(geometry), curve, view, detail, request);
    announce(lock);
}

// Called with the lock, and returns with it.
void Plotter::plotSlot(std::unique_lock<std::mutex>& lock, int id, Slot& slot, bool refine) {
    const auto curve = slot.curve;
    const View view = slot.view;
    const int fullDetail = slot.detail, draft = refine ? 0 : draftFor(slot);
    const double detail = std::ldexp(fullDetail, -draft);
    const std::uint64_t serial = slot.serial, request = slot.requested;
    CurveParts* const parts = remembers_ ? &parts_ : nullptr;
    const auto stop = std::make_shared<Stop>();
    if (refine) slot.refining = stop;
    else slot.plotting = stop, slot.pending = false, ++slot.running;
    slot.lastStart = ++counter_;

    lock.unlock();
    const auto start = Clock::now();
    std::shared_ptr<const Geometry> geometry;
    {
        const Urgent urgent;
        const Stoppable stoppable(*stop);
        geometry = std::make_shared<const Geometry>(plot(*curve, view, detail, parts));
    }
    const auto end = Clock::now();
    const Seconds cost = end - start;
    lock.lock();

    plottedBytes_ += bytesOf(*geometry);
    lastPlot_ = end;
    const bool isStopped = stop->wasDue(); // there's something newer
    if (const auto it = slots_.find(id); it != slots_.end() && it->second.serial == serial) {
        Slot& s = it->second;
        if (!refine) s.plotting = nullptr, --s.running;
        else if (!isStopped) s.refining = nullptr;
        if (isStopped) {
            // It would have taken even longer, which is enough to know that it needs a draft.
            if (!refine && s.detail == fullDetail) s.cost[draft] = std::max(s.cost[draft], cost);
            return;
        }
        if (s.detail == fullDetail) {
            s.cost[draft] = cost;
            // Half the detail is usually a quarter of the work. Going by that, it may be
            // possible to do without drafts again.
            if (draft > 0) s.cost[draft - 1] = std::min(s.cost[draft - 1], 5 * cost);
        }
        if (request > s.resultRequest || refine) {
            show(s, geometry, curve, view, detail, request);
            if (s.draft) wake_.notify_one(); // somebody has to keep an eye on the time
            announce(lock);
        }
    }
    if (isStopped || !remembers_ || draft > 0) return;
    lock.unlock();
    auto packed = std::make_shared<const PackedGeometry>(*geometry);
    geometry.reset();
    lock.lock();
    // It may be gone by now, along with everything else that belonged to it.
    if (const auto it = slots_.find(id); it == slots_.end() || it->second.serial != serial) return;
    if (remembers_) cache_.add(curve, view, fullDetail, std::move(packed), id);
}

void Plotter::work() {
    std::unique_lock lock(mutex_);
    while (!stopping_) {
        int id = 0;
        std::size_t upcoming = 0;
        if (Slot* slot = nextSlot(id)) {
            if (slot->remembered) showRemembered(lock, id, *slot);
            else plotSlot(lock, id, *slot, false);
        } else if (intersectionsPending_ && !intersectionsRunning_) {
            findIntersections(lock);
        } else if (Slot* draft = nextDraft(id)) {
            plotSlot(lock, id, *draft, true);
        } else if (nextUpcoming(upcoming)) {
            prepareNext(lock, upcoming);
        } else {
            const auto next = nextDraftTime(), tidying = tidyTime();
            constexpr auto kNever = Clock::time_point::max();
            if (tidying && *tidying <= Clock::now()) {
                tidy(lock);
            } else if (poolIsDue()) {
                lock.unlock();
                emptyPool();
                lock.lock();
            } else if (next || tidying) {
                wake_.wait_until(lock, std::min(next.value_or(kNever), tidying.value_or(kNever)));
            } else {
                wake_.wait(lock);
            }
        }
    }
}

} // namespace desmic
