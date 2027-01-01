#include "parallel.h"

#include "memory_pools.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

namespace desmic {
namespace {

// Waking other threads takes about as long.
constexpr auto kWorthIt = std::chrono::microseconds(30);

thread_local bool inBackground = false;
std::atomic<int> urgent = 0;
thread_local const std::atomic<bool>* stopWhen = nullptr;

struct Job {
    const std::function<void(std::size_t)>& f;
    std::size_t n;
    std::atomic<std::size_t> next;
    const std::atomic<bool>* stop; // may be null
    int helpers = 0;

    void work() {
        for (std::size_t i; (i = next++) < n;)
            if (!stop || !*stop) f(i);
    }
};

class Helpers {
public:
    Helpers() {
        // Another thread has the job itself, and one is for the interface.
        const unsigned count = std::max(3u, std::thread::hardware_concurrency()) - 2;
        for (unsigned i = 0; i < count; ++i) threads_.emplace_back([this] { help(); });
    }
    ~Helpers() {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        wake_.notify_all();
        for (std::thread& t : threads_) t.join();
    }

    void run(Job& job) {
        {
            std::lock_guard lock(mutex_);
            jobs_.push_back(&job);
        }
        wake_.notify_all();
        job.work();
        std::unique_lock lock(mutex_);
        std::erase(jobs_, &job);
        done_.wait(lock, [&] { return job.helpers == 0; });
    }

    void tidy() {
        { std::lock_guard lock(mutex_); } // or one that's about to wait would miss it
        wake_.notify_all();
    }

private:
    void help() {
        std::unique_lock lock(mutex_);
        for (;;) {
            std::vector<Job*>::iterator found;
            wake_.wait(lock, [&] {
                found = std::find_if(jobs_.begin(), jobs_.end(),
                                     [](const Job* j) { return j->next < j->n; });
                return stopping_ || found != jobs_.end() || poolIsDue();
            });
            if (stopping_) return;
            if (found == jobs_.end()) {
                lock.unlock();
                emptyPool();
                lock.lock();
                continue;
            }
            Job& job = **found;
            ++job.helpers;
            lock.unlock();
            stopWhen = job.stop;
            job.work();
            stopWhen = nullptr;
            lock.lock();
            if (--job.helpers == 0) done_.notify_all();
        }
    }

    std::mutex mutex_;
    std::condition_variable wake_, done_;
    std::vector<Job*> jobs_;
    bool stopping_ = false;
    std::vector<std::thread> threads_;
};

Helpers& helpers() {
    static Helpers all;
    return all;
}

} // namespace

void tidyHelpers() { helpers().tidy(); }

void parallelFor(std::size_t n, const std::function<void(std::size_t)>& f) {
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    std::size_t i = 0;
    while (i < n && !stopped() && (inBackground || Clock::now() - start < kWorthIt)) f(i++);
    if (i == n || stopped()) return;
    Job job{f, n, i, stopWhen};
    helpers().run(job);
}

InBackground::InBackground() { inBackground = true; }
InBackground::~InBackground() { inBackground = false; }

Urgent::Urgent() { ++urgent; }
Urgent::~Urgent() {
    if (--urgent == 0) urgent.notify_all();
}

Stoppable::Stoppable(const std::atomic<bool>& stop) { stopWhen = &stop; }
Stoppable::~Stoppable() { stopWhen = nullptr; }
bool stopped() {
    if (inBackground)
        while (const int others = urgent) urgent.wait(others);
    return stopWhen && *stopWhen;
}

} // namespace desmic
