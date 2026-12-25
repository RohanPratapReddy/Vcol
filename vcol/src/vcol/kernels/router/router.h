/* kernels/router/router.h: what this machine has. Part of vcol.c. */
#ifndef VCOL_KERNELS_ROUTER_H
#define VCOL_KERNELS_ROUTER_H
enum { CPU_CLMUL = 1, CPU_BMI2 = 2, CPU_AVX2 = 4, CPU_NEON = 8 };      /* CPU_CLMUL: with SSE 4.1. CPU_AVX2: and a system that keeps its registers */
static inline int cpu_can(int what);
#endif
