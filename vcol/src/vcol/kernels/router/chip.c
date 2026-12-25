/* kernels/router/chip.c: what the processor can do, asked while the program runs. Part of vcol.c, which includes it.
 * Clang for MSVC links without the library that __builtin_cpu_supports asks (__cpu_model): there cpuid itself is asked, once. */
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
#ifdef _MSC_VER
#include <intrin.h>
static inline int cpu_can(int what) {
    static volatile long known;                                      /* 1 << 30: it was asked */
    long k = known;
    if (!k) {
        int r[4];
        k = 1L << 30;
        __cpuid(r, 0);
        int most = r[0];
        __cpuid(r, 1);
        if ((r[2] >> 1 & 1) && (r[2] >> 19 & 1)) k |= CPU_CLMUL;
        int wide = 0;
        if ((r[2] >> 27 & 1) && (r[2] >> 28 & 1)) { unsigned a, d; __asm__ volatile("xgetbv" : "=a"(a), "=d"(d) : "c"(0)); (void)d; wide = (a & 6) == 6; }
        if (most >= 7) { __cpuidex(r, 7, 0); if (r[1] >> 8 & 1) k |= CPU_BMI2; if (wide && (r[1] >> 5 & 1)) k |= CPU_AVX2; }
        known = k;
    }
    return (k & what) == what;
}
#else
static inline int cpu_can(int what) {
    return (!(what & CPU_CLMUL) || (__builtin_cpu_supports("pclmul") && __builtin_cpu_supports("sse4.1"))) && (!(what & CPU_BMI2) || __builtin_cpu_supports("bmi2")) &&
           (!(what & CPU_AVX2) || __builtin_cpu_supports("avx2")) && !(what & CPU_NEON);
}
#endif
#elif defined(__aarch64__) || defined(_M_ARM64)
static inline int cpu_can(int what) { return what == CPU_NEON; }     /* every one of these processors has it */
#else
static inline int cpu_can(int what) { (void)what; return 0; }
#endif
