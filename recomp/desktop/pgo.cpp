#include "pgo.hpp"
#include <cstdio>

#ifdef RUSH_GCC_TRAIN
extern "C" void __gcov_reset();
extern "C" void __gcov_dump();
#endif

namespace desktop_pgo {
bool training() {
#ifdef RUSH_GCC_TRAIN
    return true;
#else
    return false;
#endif
}

void begin() {
#ifdef RUSH_GCC_TRAIN
    __gcov_reset();
#endif
}

void finish() {
#ifdef RUSH_GCC_TRAIN
    __gcov_dump();
    std::fputs("pgo gameplay counters dumped\n", stderr);
#endif
}
}
