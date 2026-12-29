/* kernels/threads/parallel/parallel.h: one job in many pieces; who has the job waits for the last of them. Part of vcol.c. */
#ifndef VCOL_KERNELS_PARALLEL_H
#define VCOL_KERNELS_PARALLEL_H
/* f(k, ctx) for k in 0 .. n - 1, on up to `threads` threads, this one among them. Pieces are taken one at a time, in order: a slow processor takes fewer */
void w5_map(int threads, uint64_t n, void (*f)(uint64_t, void *), void *ctx);
/* fn(arg, part, hand): the same, and no two parts run at the same time with the same hand, a number below `threads` */
static inline void spread_work(int threads, uint32_t parts, void (*fn)(void *, uint32_t, int), void *arg);
#endif
