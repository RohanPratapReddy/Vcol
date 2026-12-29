/* kernels/router/router.h: what this machine has. Part of vcol.c. */
#ifndef VCOL_KERNELS_ROUTER_H
#define VCOL_KERNELS_ROUTER_H
enum { CPU_CLMUL = 1, CPU_BMI2 = 2, CPU_AVX2 = 4, CPU_NEON = 8, CPU_CRC = 16, CPU_CLMUL4 = 32, CPU_RVV = 64, CPU_AVX512 = 128 };      /* CPU_CLMUL: with SSE 4.1. CPU_AVX2: and a system that keeps its registers. CPU_CRC: CRC-32 on ARM. CPU_CLMUL4: the products of CPU_CLMUL two at a time, with AVX2.
                                                              * CPU_AVX512: F, BW, DQ, VL, VBMI and VBMI2, and a system that keeps the registers */
static inline int cpu_can(int what);
#endif
