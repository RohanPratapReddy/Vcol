/* jobs.h: random jobs for a graphics card, and the same jobs on the processor to compare with. Part of metal.m */
#define CELLS_ON_PROCESSOR
#define GLOBAL
#define SHARED
#define u8 card_u8
#define u16 card_u16
#define u32 card_u32
#define u64 card_u64
#include "../../backend/kernels/gpu/nvidia/cells_device.h"
#undef u8
#undef u16
#undef u32
#undef u64
enum { ROOM_IN = 40 << 20, ROOM_TO = 72 << 20, JOBS_MOST = 64, STYLES = 6 };
typedef struct { uint64_t used, cells, which, out; uint32_t groups, n; } Jobs;
static uint64_t job_seed = 1;
static uint64_t job_rnd(void) { job_seed ^= job_seed << 13; job_seed ^= job_seed >> 7; job_seed ^= job_seed << 17; return job_seed * 0x2545F4914F6CDD1Dull; }
static uint64_t job_put(uint8_t *p, Jobs *j, const void *x, uint64_t n) {                 /* x NULL: random bytes. -> where, never 0 */
    const uint64_t at = (j->used + 31) & ~15ull;
    if (at + n + 80 > ROOM_IN) { puts("no room for the jobs"); exit(1); }
    if (x) memcpy(p + at, x, n); else for (uint64_t k = 0; k < n; k += 8) { const uint64_t r = job_rnd(); memcpy(p + at + k, &r, 8); }
    j->used = at + n;
    return at;
}
/* style -1: anything; else one kind of column, 65536 numbers a job. Bytes go to p, which is `at` for whoever runs them; results belong at `to` */
static Jobs jobs_make(uint8_t *p, uint64_t at, uint64_t to, int count, int style) {
    static const double ten[19] = {1, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18};
    static const int kinds[STYLES] = {0, 1, 1, 2, 0, 3}, wide[STYLES] = {3, 3, 3, 0, 3, 2}, bits[STYLES] = {0, 13, 20, 0, 0, 0}, lasts[STYLES] = {0, 0, 2, 1, 0, 0};
    static uint32_t which[1 << 20], ends[1 << 17]; static uint64_t base[1 << 12];
    CardCell list[JOBS_MOST]; Jobs j; const int any = style < 0;
    memset(&j, 0, sizeof j); memset(list, 0, sizeof list);
    for (int k = 0; k < count; k++) {
        CardCell *x = &list[k];
        const uint32_t r = (uint32_t)(job_rnd() >> 32);
        x->n = any ? 1 + (uint32_t)(job_rnd() % (job_rnd() % 3 ? 5000 : 40000)) : 65536; x->group = j.groups;
        const uint32_t groups = (x->n + 255) / 256;
        x->kind = any ? r >> 26 & 3 : (uint32_t)kinds[style];
        x->sw = 1u << (any ? r & 3 : (uint32_t)wide[style]); x->w = 1u << (any ? r >> 2 & 3 : style == 5 ? 2u : 3u);
        x->sums = x->kind != 3 && (any ? r >> 4 & 1 : style == 0); x->zig = any ? r >> 5 & 1 : style == 0;
        if (any ? r >> 6 & 1 : style == 1 || style == 2) x->add = job_rnd() >> (job_rnd() % 64);
        x->bits = any ? 1 + (r >> 7) % 64 : (uint32_t)bits[style];
        const int last = any ? (int)(r >> 13 & 3) : lasts[style];
        if (last == 1) { x->sw = 1; x->add = 0; x->sums = x->zig = 0; if (x->kind == 1) x->bits = 1 + x->bits % 8; x->table = at + job_put(p, &j, NULL, 256 * 8); }
        if (last == 2) { x->w = any && (r >> 20 & 1) ? 4 : 8; x->by = ten[any ? job_rnd() % 19 : 2]; }
        if (x->kind == 0) for (uint32_t b = 0; b < x->sw; b++) { if (any ? job_rnd() & 1 : b < (style ? 6u : 2u)) x->src[b] = at + job_put(p, &j, NULL, x->n); else x->fixed |= (style ? job_rnd() & 255 : 0) << (8 * b); }
        if (x->kind == 1) x->src[0] = at + job_put(p, &j, NULL, ((uint64_t)x->n * x->bits + 7) / 8);
        if (x->kind == 2) x->src[0] = at + job_put(p, &j, NULL, (uint64_t)x->n * x->sw);
        if (x->kind == 3) {
            uint32_t runs = 0, e = 0, of = 0;
            while (e < x->n) { e += (uint32_t)(job_rnd() % (any && (r >> 21 & 1) ? 3 : 200)); if (e > x->n) e = x->n; for (; of < groups && of * 256 < e; of++) base[of] = runs; ends[runs++] = e; }
            base[groups] = runs - 1;
            x->src[0] = at + job_put(p, &j, NULL, (uint64_t)runs * x->sw); x->src[1] = at + job_put(p, &j, ends, runs * 4ull); x->base = at + job_put(p, &j, base, (groups + 1) * 8ull);
        }
        if (x->sums) x->base = at + job_put(p, &j, NULL, groups * 8ull);
        x->out = to + j.out; j.out = (j.out + (uint64_t)x->n * x->w + 7) & ~7ull;
        if (j.out + 64 > ROOM_TO) { puts("no room for the results"); exit(1); }
        for (uint32_t g = 0; g < groups; g++) which[j.groups++] = (uint32_t)k;
    }
    j.n = (uint32_t)count; j.cells = at + job_put(p, &j, list, (uint64_t)count * sizeof *list); j.which = at + job_put(p, &j, which, j.groups * 4ull);
    return j;
}
static void jobs_run(const Jobs *j) {                                                      /* made with real addresses */
    for (uint32_t group = 0; group < j->groups; group++) {
        const CardCell *c = (const CardCell *)(uintptr_t)j->cells + ((const uint32_t *)(uintptr_t)j->which)[group]; const unsigned g = group - c->group;
        for (unsigned t = 0; t < 256; t++) cells_begin(c, g, t);
        if (c->sums) for (unsigned d = 1, f = 0; d < 256; d *= 2, f ^= 1) for (unsigned t = 0; t < 256; t++) cells_add(f, d, t);
        for (unsigned t = 0; t < 256; t++) cells_end(c, g, t);
    }
}
/* the speed test's jobs with the kernels of the library, one thread; tmp: room for a job twice. 0: this style has no such way */
static int jobs_library(const Jobs *j, int style, uint8_t *tmp) {
    const CardCell *c = (const CardCell *)(uintptr_t)j->cells;
    for (uint32_t k = 0; k < j->n; k++, c++) {
        uint8_t *to = (uint8_t *)(uintptr_t)c->out, zero[8] = {0}; const uint8_t *of[8]; uint32_t same = 0;
        for (int b = 0; b < 8; b++) { of[b] = c->src[b] ? (const uint8_t *)(uintptr_t)c->src[b] : (zero[b] = (uint8_t)(c->fixed >> (8 * b)), &zero[b]); if (!c->src[b]) same |= 1u << b; }
        if (style == 0) { vk()->planes(tmp, of, same, c->n, 8); vk()->sums(to, tmp, c->n - 1, *(const uint64_t *)(uintptr_t)c->base, 8, 8, 1); }
        else if (style == 1) vk()->bits(to, of[0], c->n, c->bits, 8);
        else if (style == 2) { vk()->bits(tmp, of[0], c->n, c->bits, 8); vk()->scale(to, tmp, c->n, c->by, 8); }
        else if (style == 4) vk()->planes(to, of, same, c->n, 8);
        else return 0;
    }
    return 1;
}
