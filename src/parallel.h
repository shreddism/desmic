// Shares the work of a single plot between threads.
#pragma once
#include <atomic>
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

// While this exists, setting `stop` makes parallelFor leave out whatever hasn't begun. Its thread
// then gets to the end quickly, with a result that's of no use.
class Stoppable {
public:
    explicit Stoppable(const std::atomic<bool>& stop);
    ~Stoppable();
    Stoppable(const Stoppable&) = delete;
};
bool stopped(); // for loops that don't use parallelFor

} // namespace desmic
