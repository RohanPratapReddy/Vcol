/* kernels/gpu/nvidia/cells_device.h: what runs on an NVIDIA card. Not part of vcol.c: `make -f vcol/Makefile ptx` compiles it with clang into cells_ptx.h, which is in the
 * repository, so that nobody who builds Vcol needs clang or the CUDA toolkit. The driver compiles the PTX for the card it finds.
 * Nothing is checked here: the processor has done it (codec/card.c). A thread writes only its own number, i < n. */
#include "../gpu.h"
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
#ifndef CELLS_ON_PROCESSOR
#define GLOBAL __attribute__((address_space(1)))
#define SHARED __attribute__((address_space(3)))
#endif
#define CELLS_AT(T, p, i) (((GLOBAL const T *)(p))[i])

static inline u64 cells_number(u64 p, u64 i, u32 w) { return w == 1 ? CELLS_AT(u8, p, i) : w == 2 ? CELLS_AT(u16, p, i) : w == 4 ? CELLS_AT(u32, p, i) : CELLS_AT(u64, p, i); }
static inline u64 cells_source(GLOBAL const CardCell *c, u64 i, u32 g) {
    if (c->kind == CELL_PLANES) {
        u64 v = c->fixed;
        for (u32 k = 0; k < c->sw; k++) if (c->src[k]) v |= (u64)CELLS_AT(u8, c->src[k], i) << (8 * k);
        return v;
    }
    if (c->kind == CELL_BITS) {
        const u64 at = i * c->bits, p = c->src[0] + at / 8;
        const u32 sh = (u32)(at & 7), bytes = (sh + c->bits + 7) / 8;         /* 1 to 9: only those that hold bits of this number */
        u64 v = 0;
        for (u32 k = 0; k < bytes && k < 8; k++) v |= (u64)CELLS_AT(u8, p, k) << (8 * k);
        v >>= sh;
        if (bytes == 9) v |= (u64)CELLS_AT(u8, p, 8) << (64 - sh);
        return c->bits == 64 ? v : v & ((1ull << c->bits) - 1);
    }
    if (c->kind == CELL_RUNS) {                                               /* the first run that ends behind i; a group touches few of them */
        u64 lo = CELLS_AT(u64, c->base, g), hi = CELLS_AT(u64, c->base, g + 1);
        while (lo < hi) { const u64 mid = (lo + hi) / 2; if (CELLS_AT(u32, c->src[1], mid) > i) hi = mid; else lo = mid + 1; }
        return cells_number(c->src[0], lo, c->sw);
    }
    return cells_number(c->src[0], i, c->sw);
}

static SHARED u64 cells_sum[2][CELL_GROUP];

/* the steps of a group: begin, eight times add, end. All threads finish one before any starts the next */
static inline void cells_begin(GLOBAL const CardCell *c, u32 g, u32 t) {
    const u64 i = (u64)g * CELL_GROUP + t;
    u64 v = 0;
    if (!c->sums) { if (i < c->n) v = cells_source(c, i, g); }
    else if (!t) v = CELLS_AT(u64, c->base, g);
    else if (i < c->n) { v = cells_source(c, i - 1, g); if (c->zig) v = (v >> 1) ^ (0 - (v & 1)); }
    cells_sum[0][t] = v;
}
static inline void cells_add(u32 from, u32 d, u32 t) { cells_sum[from ^ 1][t] = cells_sum[from][t] + (t >= d ? cells_sum[from][t - d] : 0); }
static inline void cells_end(GLOBAL const CardCell *c, u32 g, u32 t) {
    const u64 i = (u64)g * CELL_GROUP + t;
    if (i >= c->n) return;
    u64 v = cells_sum[0][t] + c->add;                                               /* after eight additions the result is back in 0 */
    if (c->table) v = cells_number(c->table, v, c->w);
    else if (c->by != 0) {
        const double q = (double)(long long)v / c->by;
        if (c->w == 8) ((GLOBAL double *)c->out)[i] = q; else ((GLOBAL float *)c->out)[i] = (float)q;
        return;
    }
    if (c->w == 1) ((GLOBAL u8 *)c->out)[i] = (u8)v;
    else if (c->w == 2) ((GLOBAL u16 *)c->out)[i] = (u16)v;
    else if (c->w == 4) ((GLOBAL u32 *)c->out)[i] = (u32)v;
    else ((GLOBAL u64 *)c->out)[i] = v;
}

/* cells: CardCell[]; which: u32 per group, the cell it belongs to */
#ifndef CELLS_ON_PROCESSOR                                                    /* tests/card.h runs the steps above without a card */
__attribute__((nvptx_kernel)) void vcol_cells(u64 cells, u64 which) {
    const u32 group = __nvvm_read_ptx_sreg_ctaid_x(), t = __nvvm_read_ptx_sreg_tid_x();
    GLOBAL const CardCell *c = (GLOBAL const CardCell *)cells + CELLS_AT(u32, which, group);
    const u32 g = group - c->group;
    cells_begin(c, g, t);
    if (c->sums) for (u32 d = 1, from = 0; d < CELL_GROUP; d *= 2, from ^= 1) { __nvvm_bar_sync(0); cells_add(from, d, t); }
    if (c->sums) __nvvm_bar_sync(0);
    cells_end(c, g, t);
}
#endif
