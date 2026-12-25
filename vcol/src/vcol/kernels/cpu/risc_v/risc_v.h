/* kernels/cpu/risc_v/risc_v.h: the vector extension of RISC-V, for any length of its registers from 128 bits on. Part of vcol.c.
 * It has been tested in an emulator only: it runs when VCOL_KERNELS=rvv asks for it, never by itself. */
#ifndef VCOL_KERNELS_RISC_V_H
#define VCOL_KERNELS_RISC_V_H
#if defined(__riscv) && __riscv_xlen == 64 && defined(__linux__) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__ && ((defined(__clang__) && __clang_major__ >= 19) || (!defined(__clang__) && defined(__GNUC__) && __GNUC__ >= 14))
#define VK_RISCV 1
static void vk_rvv(VKernels *k);                                     /* replaces the entries that it has */
#endif
#endif
