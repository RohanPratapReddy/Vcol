/* kernels/cpu/cpu.h: the versions for processors. Part of vcol.c. */
#ifndef VCOL_KERNELS_CPU_H
#define VCOL_KERNELS_CPU_H
static void vk_plain(VKernels *k);                                   /* fills every entry */
static uint8_t vk_places[256][8];                                    /* the places of the bits of a byte, rising; made once, before any kernel is used */
#endif
