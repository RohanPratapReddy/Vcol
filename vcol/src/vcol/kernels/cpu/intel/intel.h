/* kernels/cpu/intel/intel.h: SSE2, AVX2 and AVX-512, for x86-64 processors of every maker. Part of vcol.c. */
#ifndef VCOL_KERNELS_INTEL_H
#define VCOL_KERNELS_INTEL_H
#if defined(__x86_64__) && defined(__SSE2__) && (defined(__GNUC__) || defined(__clang__))
#define VK_X86 1
static void vk_sse2(VKernels *k);                                    /* replace the entries they are faster in */
static void vk_avx2(VKernels *k);
#if !defined(_WIN32) || defined(__clang__)
#define VK_WIDE 1                                                    /* gcc for Windows does not align the stack for registers of 64 bytes */
static void vk_avx512(VKernels *k);
#endif
#endif
#endif
