/* card.h: a graphics card for tests, made of ordinary memory. The kernel is the one for the real card (kernels/gpu/nvidia/cells_device.h), run by the processor thread after thread, so that the
 * address checker sees every byte it touches. Include it behind vcol.c. */
#ifndef VCOL_TESTS_CARD_H
#define VCOL_TESTS_CARD_H
#define CELLS_ON_PROCESSOR
#define GLOBAL
#define SHARED
#define u8 card_u8
#define u16 card_u16
#define u32 card_u32
#define u64 card_u64
#include "../vcol/kernels/gpu/nvidia/cells_device.h"
#undef u8
#undef u16
#undef u32
#undef u64
enum { FAKE_BLOCKS = 64 };
static struct { uint8_t *p; size_t n; int context; } fake_block[FAKE_BLOCKS];
static pthread_mutex_t fake_lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t fake_copies, fake_launches, fake_loads, fake_seen[4], fake_sums, fake_zig, fake_adds, fake_tables, fake_quotients, fake_widths;      /* what the kernel was used for */
static int fake_fail;                                      /* > 0: so many calls from now, one fails */
static _Thread_local void *fake_stack[4]; static _Thread_local int fake_depth;
static uint64_t fake_take(size_t n, int context) {         /* exactly n bytes, for the address checker */
    uint8_t *p = (uint8_t *)malloc(n ? n : 1);
    pthread_mutex_lock(&fake_lock);
    for (int k = 0; p && k < FAKE_BLOCKS; k++) if (!fake_block[k].p) { fake_block[k].p = p; fake_block[k].n = n; fake_block[k].context = context; pthread_mutex_unlock(&fake_lock); return (uint64_t)(uintptr_t)p; }
    abort();
}
static void fake_give(uint64_t at) { pthread_mutex_lock(&fake_lock); for (int k = 0; k < FAKE_BLOCKS; k++) if (at && (uint64_t)(uintptr_t)fake_block[k].p == at) { free(fake_block[k].p); fake_block[k].p = NULL; } pthread_mutex_unlock(&fake_lock); }
static int fake_of(uint64_t at) { int o = -1; pthread_mutex_lock(&fake_lock); for (int k = 0; k < FAKE_BLOCKS; k++) if (fake_block[k].p && at >= (uint64_t)(uintptr_t)fake_block[k].p && at < (uint64_t)(uintptr_t)fake_block[k].p + fake_block[k].n) o = k; pthread_mutex_unlock(&fake_lock); return o; }
static int fake_bad(void) { int bad = 0; pthread_mutex_lock(&fake_lock); if (fake_fail && !--fake_fail) bad = 1; pthread_mutex_unlock(&fake_lock); return bad ? 999 : 0; }
static int NV_CALL fake_pointer(void *o, int what, uint64_t at) {
    const int k = fake_of(at);
    if (k < 0) return 1;
    if (what == 2) { const unsigned t = 2; memcpy(o, &t, sizeof t); } else { void *c = (void *)(uintptr_t)(0x1000 + fake_block[k].context); memcpy(o, &c, sizeof c); }
    return 0;
}
static int NV_CALL fake_range(uint64_t *base, size_t *n, uint64_t at) { const int k = fake_of(at); if (k < 0) return 1; *base = (uint64_t)(uintptr_t)fake_block[k].p; *n = fake_block[k].n; return 0; }
static int NV_CALL fake_push(void *c) { if (fake_depth == 4) abort(); fake_stack[fake_depth++] = c; return 0; }
static int NV_CALL fake_pop(void **c) { if (!fake_depth) abort(); *c = fake_stack[--fake_depth]; return 0; }
static int NV_CALL fake_number(void *c, unsigned long long *n) { *n = 0xFA4E00000000ull + (uint64_t)(uintptr_t)c; return 0; }
static int NV_CALL fake_load(void **m, const void *text) { if (fake_bad()) return 999; if (strncmp((const char *)text, ".version", 8) || !strstr((const char *)text, "vcol_cells")) abort(); __atomic_add_fetch(&fake_loads, 1, __ATOMIC_RELAXED); *m = &fake_loads; return 0; }
static int NV_CALL fake_unload(void *m) { (void)m; __atomic_sub_fetch(&fake_loads, 1, __ATOMIC_RELAXED); return 0; }
static int NV_CALL fake_function(void **f, void *m, const char *name) { (void)m; *f = strcmp(name, "vcol_cells") ? NULL : (void *)&fake_launches; return !*f; }
static int NV_CALL fake_up(uint64_t to, const void *from, size_t n) {
    if (!fake_depth) return 201;                           /* no context */
    if (fake_bad()) return 999;
    const int k = fake_of(to);
    if (k < 0 || to + n > (uint64_t)(uintptr_t)fake_block[k].p + fake_block[k].n) abort();
    memcpy((void *)(uintptr_t)to, from, n);
    __atomic_add_fetch(&fake_copies, 1, __ATOMIC_RELAXED);
    return 0;
}
static int NV_CALL fake_launch(void *f, unsigned x, unsigned y, unsigned z, unsigned bx, unsigned by, unsigned bz, unsigned shared, void *stream, void **args, void **extra) {
    uint64_t cells, which;
    if (!fake_depth) return 201;
    if (fake_bad()) return 999;
    if (f != (void *)&fake_launches || y != 1 || z != 1 || bx != CELL_GROUP || by != 1 || bz != 1 || shared || stream || extra) abort();
    memcpy(&cells, args[0], 8); memcpy(&which, args[1], 8);
    pthread_mutex_lock(&fake_lock);                        /* cells_sum is there once */
    fake_launches++;
    for (unsigned group = 0; group < x; group++) {
        const CardCell *c = (const CardCell *)(uintptr_t)cells + ((const uint32_t *)(uintptr_t)which)[group];
        const unsigned g = group - c->group;
        if (!g) { fake_seen[c->kind]++; fake_sums += c->sums; fake_zig += c->zig; fake_adds += c->add != 0; fake_tables += c->table != 0; fake_quotients += c->by != 0; fake_widths |= 1u << c->w; }
        for (unsigned t = 0; t < CELL_GROUP; t++) cells_begin(c, g, t);
        if (c->sums) for (unsigned d = 1, from = 0; d < CELL_GROUP; d *= 2, from ^= 1) for (unsigned t = 0; t < CELL_GROUP; t++) cells_add(from, d, t);
        for (unsigned t = 0; t < CELL_GROUP; t++) cells_end(c, g, t);
    }
    pthread_mutex_unlock(&fake_lock);
    return 0;
}
static int NV_CALL fake_wait(void *stream) { (void)stream; return fake_bad(); }
static int NV_CALL fake_name(int code, const char **s) { (void)code; *s = "FAKE_ERROR"; return 0; }
static void fake_on(void) {
    pthread_once(&nv_once, nv_find);
    nv.pointer = fake_pointer; nv.range = fake_range; nv.push = fake_push; nv.pop = fake_pop; nv.number = fake_number; nv.load = fake_load; nv.unload = fake_unload; nv.function = fake_function;
    nv.up = fake_up; nv.launch = fake_launch; nv.wait = fake_wait; nv.name = fake_name; nv.ok = 1;
}
#endif
