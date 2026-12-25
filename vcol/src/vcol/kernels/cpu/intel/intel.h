/* kernels/cpu/intel/intel.h: SSE2 and AVX2, for x86-64 processors of every maker. Part of vcol.c. */
#ifndef VCOL_KERNELS_INTEL_H
#define VCOL_KERNELS_INTEL_H
#if defined(__x86_64__) && defined(__SSE2__) && (defined(__GNUC__) || defined(__clang__))
#define VK_X86 1
static void vk_sse2(VKernels *k);                                    /* replace the entries they are faster in */
static void vk_avx2(VKernels *k);
#endif
#endif
