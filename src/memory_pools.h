// Gives memory back to the system that was freed but kept.
#pragma once

namespace desmic {

// Freed memory stays with the program. With glibc, each thread has a pool of its own, and only that
// thread can make it let go of what's at its end, which is most of it after a large plot.
void askForPools();  // makes each pool due, and gives back what this thread can for the others
bool poolIsDue();    // whether that was asked for since this thread did so
void emptyPool();

} // namespace desmic
