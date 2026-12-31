/* kernels/kernel.c: the table of kernels and which version is in it. Part of vcol.c, which includes it before the codecs. */
#include "kernel.h"
#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>                       /* before any pragma that asks for speed: behind one, a build without optimisation cannot read it */
#endif
#include "router/router.h"
#include "router/chip.c"
#include "router/os.c"
#include "threads/threads.h"
#include "threads/threads.c"
#include "threads/parallel/parallel.h"
#include "threads/parallel/parallel.c"
#include "threads/concurrent/concurrent.h"
#include "threads/concurrent/concurrent.c"
#include "cpu/cpu.h"
#include "cpu/cpu.c"
#include "cpu/utf8.h"
#include "cpu/intel/intel.h"
#include "cpu/intel/intel.c"
#include "cpu/intel/avx512.c"
#include "cpu/arm/arm.h"
#include "cpu/arm/arm.c"
#include "cpu/risc_v/risc_v.h"
#include "cpu/risc_v/risc_v.c"

enum { VK_PLAIN, VK_SSE2, VK_AVX2, VK_AVX512, VK_NEON, VK_RVV, VK_KINDS };
static VKernels vk_all[VK_KINDS];
static const VKernels *vk_best;
static pthread_once_t vk_once = PTHREAD_ONCE_INIT;
static void vk_fill(void) {
    for (int b = 0; b < 256; b++) for (int k = 0, m = 0; k < 8; k++) if (b >> k & 1) vk_places[b][m++] = (uint8_t)k;
    vk_plain(&vk_all[VK_PLAIN]);
    vk_best = &vk_all[VK_PLAIN];
#ifdef VK_X86
    vk_all[VK_SSE2] = vk_all[VK_PLAIN]; vk_sse2(&vk_all[VK_SSE2]);
    vk_best = &vk_all[VK_SSE2];
    if (cpu_can(CPU_AVX2)) { vk_all[VK_AVX2] = vk_all[VK_SSE2]; vk_avx2(&vk_all[VK_AVX2]); vk_best = &vk_all[VK_AVX2]; }
#ifdef VK_WIDE
    if (cpu_can(CPU_AVX2 | CPU_AVX512)) { vk_all[VK_AVX512] = vk_all[VK_AVX2]; vk_avx512(&vk_all[VK_AVX512]); vk_best = &vk_all[VK_AVX512]; }
#endif
#endif
#ifdef VK_ARM
    vk_all[VK_NEON] = vk_all[VK_PLAIN]; vk_neon(&vk_all[VK_NEON]);
    vk_best = &vk_all[VK_NEON];
#endif
#ifdef VK_RISCV
    if (cpu_can(CPU_RVV)) { vk_all[VK_RVV] = vk_all[VK_PLAIN]; vk_rvv(&vk_all[VK_RVV]); }      /* there, but only for those who ask: it never ran on a real processor */
#endif
    const char *want = sys_env("VCOL_KERNELS");
    if (want && *want) for (int k = 0; k < VK_KINDS; k++) if (vk_all[k].name && !strcmp(vk_all[k].name, want)) vk_best = &vk_all[k];
}
static inline const VKernels *vk(void) { pthread_once(&vk_once, vk_fill); return vk_best; }
static inline const VKernels *vk_named(const char *name) {
    pthread_once(&vk_once, vk_fill);
    for (int k = 0; k < VK_KINDS; k++) if (vk_all[k].name && !strcmp(vk_all[k].name, name)) return &vk_all[k];
    return NULL;
}
