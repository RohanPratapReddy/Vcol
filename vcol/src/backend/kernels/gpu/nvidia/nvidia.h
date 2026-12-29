/* kernels/gpu/nvidia/nvidia.h: the driver of an NVIDIA card. Part of vcol.c. */
#ifndef VCOL_KERNELS_GPU_NVIDIA_H
#define VCOL_KERNELS_GPU_NVIDIA_H
/* what a call to the card needs: the caller's context, and the kernel in it */
typedef struct { void *context, *module, *cells; int keep; } NvCard;
/* finds the context that `to` belongs to -> 0. The addresses are checked: `size` bytes of card memory lie there, of one context. Size 0: that address is not used */
static int nv_open(NvCard *c, const uint64_t *at, const uint64_t *size, int n, char *err, size_t errlen);
static int nv_ready(NvCard *c, char *err, size_t errlen);                      /* the kernel is there */
static void nv_close(NvCard *c);
static int nv_up(const NvCard *c, uint64_t to, const void *from, uint64_t n, char *err, size_t errlen);               /* returns when `from` may be used again; the bytes arrive in order with all else */
static int nv_cells(const NvCard *c, uint64_t cells, uint64_t which, uint32_t groups, char *err, size_t errlen);      /* begins after all that was sent before */
static int nv_wait(const NvCard *c, char *err, size_t errlen);                                                         /* until all of it is done */
#endif
