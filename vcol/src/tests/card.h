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
#include "../backend/kernels/gpu/nvidia/cells_device.h"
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
static void fake_run(uint64_t cells, uint64_t which, unsigned first, unsigned groups) {
    pthread_mutex_lock(&fake_lock);                        /* cells_sum is there once */
    fake_launches++;
    for (unsigned group = first; group < first + groups; group++) {
        const CardCell *c = (const CardCell *)(uintptr_t)cells + ((const uint32_t *)(uintptr_t)which)[group];
        const unsigned g = group - c->group;
        if (!g) { fake_seen[c->kind]++; fake_sums += c->sums; fake_zig += c->zig; fake_adds += c->add != 0; fake_tables += c->table != 0; fake_quotients += c->by != 0; fake_widths |= 1u << c->w; }
        for (unsigned t = 0; t < CELL_GROUP; t++) cells_begin(c, g, t);
        if (c->sums) for (unsigned d = 1, from = 0; d < CELL_GROUP; d *= 2, from ^= 1) for (unsigned t = 0; t < CELL_GROUP; t++) cells_add(from, d, t);
        for (unsigned t = 0; t < CELL_GROUP; t++) cells_end(c, g, t);
    }
    pthread_mutex_unlock(&fake_lock);
}
static int NV_CALL fake_launch(void *f, unsigned x, unsigned y, unsigned z, unsigned bx, unsigned by, unsigned bz, unsigned shared, void *stream, void **args, void **extra) {
    uint64_t cells, which;
    if (!fake_depth) return 201;
    if (fake_bad()) return 999;
    if (f != (void *)&fake_launches || y != 1 || z != 1 || bx != CELL_GROUP || by != 1 || bz != 1 || shared || stream || extra) abort();
    memcpy(&cells, args[0], 8); memcpy(&which, args[1], 8);
    fake_run(cells, which, 0, x);
    return 0;
}
static int NV_CALL fake_wait(void *stream) { (void)stream; return fake_bad(); }
static int NV_CALL fake_name(int code, const char **s) { (void)code; *s = "FAKE_ERROR"; return 0; }
static void fake_on(void) {
    pthread_once(&nv_once, nv_find);
    nv.pointer = fake_pointer; nv.range = fake_range; nv.push = fake_push; nv.pop = fake_pop; nv.number = fake_number; nv.load = fake_load; nv.unload = fake_unload; nv.function = fake_function;
    nv.up = fake_up; nv.launch = fake_launch; nv.wait = fake_wait; nv.name = fake_name; nv.ok = 1;
}

/* ---- a Vulkan device of the same memory. Work begins as late as Vulkan allows: when somebody waits for a fence. So staging memory that is filled again too early gives wrong values.
 * A kernel behind a copy, or a copy behind a kernel, without a barrier ends the test */
enum { LATE_COPY = 1, LATE_BARRIER, LATE_RUN };
typedef struct { int op; uint64_t a, b, n; } Late;
typedef struct { Late *l; uint64_t n, cap; int state; uint64_t cells, which; unsigned first; } LateList;      /* state: 0 new, 1 open, 2 closed, 3 sent */
static LateList late_list[2];
static struct { LateList *list; uint64_t fence; } late_queue[8];
static int late_dead, late_healed, late_queued, late_objects, late_made, late_locked, late_was;
static char late_missing[40], late_signal[1 << 16];        /* fences that say done */
static int late_code;                                      /* what a call that fails says */
static int late_bad(void) { return fake_bad(); }
static void late_add(void *c, Late x) {
    LateList *l = (LateList *)c;
    if (l->state != 1) abort();
    if (l->n == l->cap && !(l->l = (Late *)realloc(l->l, (l->cap = l->cap * 2 + 64) * sizeof *l->l))) abort();
    l->l[l->n++] = x;
}
static void late_go(LateList *l) {
    for (uint64_t k = 0; k < l->n; k++) {
        const Late x = l->l[k];
        if (x.op == LATE_BARRIER) { late_was = 0; continue; }
        if (late_was && late_was != x.op) abort();
        if (x.op == LATE_COPY) {
            const int to = fake_of(x.b), from = fake_of(x.a);
            if (to < 0 || from < 0 || x.b + x.n > (uint64_t)(uintptr_t)fake_block[to].p + fake_block[to].n || x.a + x.n > (uint64_t)(uintptr_t)fake_block[from].p + fake_block[from].n) abort();
            memcpy((void *)(uintptr_t)x.b, (const void *)(uintptr_t)x.a, x.n); fake_copies++; late_was = LATE_COPY;
        } else { fake_run(x.a, x.b, (unsigned)(x.n >> 32), (unsigned)x.n); late_was = LATE_RUN; }
    }
    l->n = 0; l->state = 2;
}
static uint64_t late_new(void) { late_objects++; return (uint64_t)++late_made; }
static int VLK_CALL late_pool(void *d, const VlkPoolInfo *i, const void *a, uint64_t *o) { (void)a; if (!d || i->type != 39 || i->flags != 2 || i->family != 5) abort(); if (late_bad()) return late_code; late_dead = 0; if (!late_objects) { late_made = 0; memset(late_signal, 0, 64); } *o = late_new(); return 0; }
static int VLK_CALL late_commands(void *d, const VlkCommandInfo *i, void **o) { (void)d; if (i->type != 40 || i->level || i->count != 2 || !i->pool) abort(); if (late_bad()) return late_code; for (int k = 0; k < 2; k++) { o[k] = &late_list[k]; late_list[k].n = 0; late_list[k].state = 0; } return 0; }
static int VLK_CALL late_begin(void *c, const VlkBeginInfo *i) { LateList *l = (LateList *)c; if (l->state == 1 || l->state == 3 || i->type != 42) abort(); if (late_bad()) return late_code; l->state = 1; l->n = 0; return 0; }
static int VLK_CALL late_end(void *c) { LateList *l = (LateList *)c; if (l->state != 1) abort(); l->state = 2; if (late_bad()) { l->state = 0; return late_code; } return 0; }
static int VLK_CALL late_fence(void *d, const VlkFenceInfo *i, const void *a, uint64_t *o) { (void)d; (void)a; if (i->type != 8 || i->flags) abort(); if (late_bad()) return late_code; *o = late_new(); return 0; }
static int VLK_CALL late_reset(void *d, uint32_t n, const uint64_t *f) { (void)d; if (n != 1) abort(); for (int k = 0; k < late_queued; k++) if (late_queue[k].fence == *f) abort(); if (late_bad()) return late_code; late_signal[*f] = 0; return 0; }
static int VLK_CALL late_wait(void *d, uint32_t n, const uint64_t *f, uint32_t all, uint64_t time) {
    (void)d; (void)all;
    int upto = -1;
    if (late_dead) return VLK_LOST;
    for (int k = 0; k < late_queued; k++) if (late_queue[k].fence == *f) upto = k;
    if (n != 1 || time != UINT64_MAX || (upto < 0 && !late_signal[*f])) abort();                /* nobody would ever signal it */
    if (late_bad()) {
        if (late_code != VLK_LOST) { late_healed++; return late_code; }          /* the work goes on */
        late_dead = 1; late_queued = 0; return late_code;
    }
    for (int k = 0; k <= upto; k++) { late_go(late_queue[k].list); late_signal[late_queue[k].fence] = 1; }
    late_queued -= upto + 1;
    memmove(late_queue, late_queue + upto + 1, (size_t)late_queued * sizeof *late_queue);
    return 0;
}
static int VLK_CALL late_layout(void *d, const VlkLayoutInfo *i, const void *a, uint64_t *o) { (void)d; (void)a; if (i->type != 30 || i->nsets || i->npush != 1 || i->push->size != 20) abort(); if (late_bad()) return late_code; *o = late_new(); return 0; }
static int VLK_CALL late_code_(void *d, const VlkCodeInfo *i, const void *a, uint64_t *o) { (void)d; (void)a; if (i->type != 16 || i->size % 4 || i->code[0] != 0x07230203) abort(); if (late_bad()) return late_code; *o = late_new(); return 0; }
static int VLK_CALL late_kernel(void *d, uint64_t cache, uint32_t n, const VlkKernelInfo *i, const void *a, uint64_t *o) { (void)d; (void)a; if (cache || n != 1 || i->type != 29 || i->stage.type != 18 || i->stage.stage != 0x20 || strcmp(i->stage.name, "main") || !i->layout) abort(); if (late_bad()) return late_code; *o = late_new(); return 0; }
static void VLK_CALL late_gone(void *d, uint64_t o, const void *a) { (void)d; (void)a; if (!o || late_queued) abort(); late_objects--; }
static void VLK_CALL late_bind(void *c, int point, uint64_t kernel) { if (((LateList *)c)->state != 1 || point != 1 || !kernel) abort(); }
static void VLK_CALL late_push(void *c, uint64_t layout, uint32_t stages, uint32_t at, uint32_t n, const void *p) { LateList *l = (LateList *)c; if (!layout || stages != 0x20 || at || n != 20) abort(); memcpy(&l->cells, p, 8); memcpy(&l->which, (const char *)p + 8, 8); memcpy(&l->first, (const char *)p + 16, 4); }
static void VLK_CALL late_dispatch(void *c, uint32_t x, uint32_t y, uint32_t z) { const LateList *l = (LateList *)c; if (!x || x > 65535 || y != 1 || z != 1) abort(); late_add(c, (Late){LATE_RUN, l->cells, l->which, (uint64_t)l->first << 32 | x}); }
static void VLK_CALL late_copy(void *c, uint64_t from, uint64_t to, uint32_t n, const VlkCopy *r) { if (n != 1 || !r->size) abort(); late_add(c, (Late){LATE_COPY, from + r->from, to + r->to, r->size}); }
static void VLK_CALL late_barrier(void *c, uint32_t from, uint32_t to, uint32_t how, uint32_t n, const VlkBarrier *b, uint32_t nb, const void *bb, uint32_t ni, const void *ib) { (void)bb; (void)ib; if (from != 0x1800 || !to || how || n != 1 || b->type != 46 || nb || ni) abort(); late_add(c, (Late){LATE_BARRIER, 0, 0, 0}); }
static int VLK_CALL late_submit(void *q, uint32_t n, const VlkSubmitInfo *i, uint64_t fence) {
    LateList *l = (LateList *)i->command[0];
    if (!q || n != 1 || i->type != 4 || i->ncommand != 1 || i->nwait || i->nsignal || l->state != 2 || !fence || late_locked != 1 || late_queued == 8 || late_signal[fence]) abort();
    if (late_bad()) return late_code;
    l->state = 3; late_queue[late_queued].list = l; late_queue[late_queued++].fence = fence;
    return 0;
}
static void late_lock(void *user) { if (user != &late_locked || late_locked++) abort(); }
static void late_unlock(void *user) { if (user != &late_locked || --late_locked) abort(); }
typedef void (VLK_CALL *LateAny)(void);
static LateAny VLK_CALL late_get(void *d, const char *name) {
    static const struct { const char *name; LateAny fn; } all[] = {
        {"vkCreateCommandPool", (LateAny)late_pool}, {"vkDestroyCommandPool", (LateAny)late_gone}, {"vkAllocateCommandBuffers", (LateAny)late_commands}, {"vkBeginCommandBuffer", (LateAny)late_begin},
        {"vkEndCommandBuffer", (LateAny)late_end}, {"vkCreateFence", (LateAny)late_fence}, {"vkDestroyFence", (LateAny)late_gone}, {"vkResetFences", (LateAny)late_reset}, {"vkWaitForFences", (LateAny)late_wait},
        {"vkCreatePipelineLayout", (LateAny)late_layout}, {"vkDestroyPipelineLayout", (LateAny)late_gone}, {"vkCreateShaderModule", (LateAny)late_code_}, {"vkDestroyShaderModule", (LateAny)late_gone},
        {"vkCreateComputePipelines", (LateAny)late_kernel}, {"vkDestroyPipeline", (LateAny)late_gone}, {"vkCmdBindPipeline", (LateAny)late_bind}, {"vkCmdPushConstants", (LateAny)late_push},
        {"vkCmdDispatch", (LateAny)late_dispatch}, {"vkCmdCopyBuffer", (LateAny)late_copy}, {"vkCmdPipelineBarrier", (LateAny)late_barrier}, {"vkQueueSubmit", (LateAny)late_submit}};
    if (!d) abort();
    for (size_t k = 0; k < sizeof all / sizeof *all; k++) if (!strcmp(all[k].name, name) && strcmp(name, late_missing)) return all[k].fn;
    return NULL;
}
static uint64_t late_stage(W5Vulkan *v, uint64_t n) {      /* -> the staging memory, for fake_give */
    LateAny (VLK_CALL *get)(void *, const char *) = late_get;
    memset(v, 0, sizeof *v);
    memcpy(&v->get, &get, sizeof get);
    v->device = v->queue = &late_queued; v->family = 5; v->staging_buffer = fake_take(n, 0); v->staging = (void *)(uintptr_t)v->staging_buffer; v->staging_size = n;
    v->lock = late_lock; v->unlock = late_unlock; v->user = &late_locked;
    return v->staging_buffer;
}
#endif
