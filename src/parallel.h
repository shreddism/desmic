// Shares the work of a single plot between threads.
#pragma once
#include <atomic>
#include <chrono>
#include <cstddef>
#include <functional>

namespace desmic {

// Calls f(0), ..., f(n - 1) in any order, and returns once all are done. Other threads only
// help if it takes long enough to be worth waking them.
void parallelFor(std::size_t n, const std::function<void(std::size_t)>& f);

// Makes the other threads give back memory that they've kept, if that's due (memory_pools.h).
void tidyHelpers();

// While this exists, its thread does everything by itself, and pauses in parallelFor and stopped()
// for as long as another one has something Urgent. With more threads than processors, those that
// matter would have to wait for their turn, and the interface as well.
class InBackground {
public:
    InBackground();
    ~InBackground();
    InBackground(const InBackground&) = delete;
};
class Urgent {
public:
    Urgent();
    ~Urgent();
    Urgent(const Urgent&) = delete;
};

// Tells other threads to stop, now or at some time that can still change. Once one of them has, that's
// final, as its result is incomplete.
class Stop {
public:
    using Clock = std::chrono::steady_clock;
    void now() { done_ = true; }
    void at(Clock::time_point time) { time_ = time.time_since_epoch().count(); }
    bool isDue() {
        if (!done_ && time_ != kNever && Clock::now().time_since_epoch().count() >= time_) done_ = true;
        return done_;
    }
    bool wasDue() const { return done_; } // or still isn't, as far as anyone knows

private:
    static constexpr Clock::rep kNever = Clock::time_point::max().time_since_epoch().count();
    std::atomic<bool> done_ = false;
    std::atomic<Clock::rep> time_ = kNever;
};

// While this exists, `stop` makes parallelFor leave out whatever hasn't begun. Its thread
// then gets to the end quickly, with a result that's of no use.
class Stoppable {
public:
    explicit Stoppable(Stop& stop);
    ~Stoppable();
    Stoppable(const Stoppable&) = delete;
};
bool stopped(); // for loops that don't use parallelFor

} // namespace desmic
