/* kernels/cpu/arm/arm.h: NEON, which every ARM processor of 64 bits has, also those of Apple. Part of vcol.c. */
#ifndef VCOL_KERNELS_ARM_H
#define VCOL_KERNELS_ARM_H
#if defined(__aarch64__) && defined(__ARM_NEON) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__ && (defined(__GNUC__) || defined(__clang__))
#define VK_ARM 1
static void vk_neon(VKernels *k);                                    /* replaces the entries it is faster in */
#endif
#endif
