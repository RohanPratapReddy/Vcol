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
        int wide = 0, wider = 0;
        if ((r[2] >> 27 & 1) && (r[2] >> 28 & 1)) { unsigned a, d; __asm__ volatile("xgetbv" : "=a"(a), "=d"(d) : "c"(0)); (void)d; wide = (a & 6) == 6; wider = (a & 0xE6) == 0xE6; }
        if (most >= 7) { __cpuidex(r, 7, 0); if (r[1] >> 8 & 1) k |= CPU_BMI2; if (wide && (r[1] >> 5 & 1)) k |= CPU_AVX2 | ((k & CPU_CLMUL) && (r[2] >> 10 & 1) ? CPU_CLMUL4 : 0);
            if (wide && wider && (r[1] >> 5 & 1) && ((unsigned)r[1] & 0xC0030000u) == 0xC0030000u && (r[2] & 0x42) == 0x42) k |= CPU_AVX512; }
        known = k;
    }
    return (k & what) == what;
}
#else
static inline int cpu_can(int what) {
    return (!(what & CPU_CLMUL) || (__builtin_cpu_supports("pclmul") && __builtin_cpu_supports("sse4.1"))) && (!(what & CPU_BMI2) || __builtin_cpu_supports("bmi2")) &&
           (!(what & CPU_AVX2) || __builtin_cpu_supports("avx2")) && (!(what & CPU_CLMUL4) || (__builtin_cpu_supports("avx2") && __builtin_cpu_supports("pclmul") && __builtin_cpu_supports("vpclmulqdq"))) &&
           (!(what & CPU_AVX512) || (__builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512bw") && __builtin_cpu_supports("avx512dq") && __builtin_cpu_supports("avx512vl") && __builtin_cpu_supports("avx512vbmi") && __builtin_cpu_supports("avx512vbmi2"))) && !(what & (CPU_NEON | CPU_CRC));
}
#endif
#elif defined(__aarch64__) || defined(_M_ARM64)
/* NEON is in every one of these processors. The sums of CRC-32 are in every one of Apple and in nearly every other: Linux says whether */
#if (defined(__linux__) || defined(__APPLE__)) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__ && (defined(__GNUC__) || defined(__clang__))
#define CPU_ASKS_CRC 1
#endif
#if defined(CPU_ASKS_CRC) && defined(__linux__)
#include <sys/auxv.h>
static inline int cpu_can(int what) { return !(what & ~(CPU_NEON | CPU_CRC)) && (!(what & CPU_CRC) || (getauxval(AT_HWCAP) >> 7 & 1)); }     /* HWCAP_CRC32 */
#elif defined(CPU_ASKS_CRC)
static inline int cpu_can(int what) { return !(what & ~(CPU_NEON | CPU_CRC)); }
#else
static inline int cpu_can(int what) { return what == CPU_NEON; }
#endif
#elif defined(__riscv) && defined(__linux__)
#include <sys/auxv.h>
static inline int cpu_can(int what) { return what == CPU_RVV && (getauxval(AT_HWCAP) >> ('v' - 'a') & 1); }
#else
static inline int cpu_can(int what) { (void)what; return 0; }
#endif
