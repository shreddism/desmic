#include "memory_pools.h"

#include <atomic>
#include <cstdlib>
#include <mutex>

#if defined(__GLIBC__) || defined(_WIN32)
#include <malloc.h>
#endif

namespace desmic {
namespace {

std::atomic<unsigned> asked = 0;
thread_local unsigned done = 0;

#if defined(__GLIBC__)
// While there's something to do, pools keep this much, as asking the system each time is slow. It's
// what glibc gets to by itself, but it stops adjusting once the other number is set.
constexpr int kKept = 64 << 20, kFromPools = 32 << 20;
constexpr int kLeft = 128 << 10;
#endif

} // namespace

void askForPools() {
    ++asked;
#if defined(__GLIBC__)
    malloc_trim(0);
#elif defined(_WIN32)
    _heapmin(); // all threads share one
#endif
}

bool poolIsDue() { return done != asked; }

void emptyPool() {
    done = asked;
#if defined(__GLIBC__)
    // The end of a pool is only looked at when something large is freed.
    static std::mutex mutex;
    std::lock_guard lock(mutex);
    mallopt(M_MMAP_THRESHOLD, kFromPools);
    mallopt(M_TRIM_THRESHOLD, kLeft);
    void* volatile large = std::malloc(kLeft); // volatile, or the compiler leaves both out
    std::free(large);
    mallopt(M_TRIM_THRESHOLD, kKept);
#endif
}

} // namespace desmic
