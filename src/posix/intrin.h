// POSIX stand-in for <intrin.h>.
#pragma once
#include <cstdint>
static inline void bgt_cpuid(int out[4], int leaf) {
#if defined(__x86_64__) || defined(__i386__)
    __asm__ __volatile__("cpuid" : "=a"(out[0]), "=b"(out[1]), "=c"(out[2]), "=d"(out[3]) : "a"(leaf), "c"(0));
#else
    out[0] = out[1] = out[2] = out[3] = 0;
#endif
}

static inline void __cpuid(int out[4], int leaf) { bgt_cpuid(out, leaf); }
