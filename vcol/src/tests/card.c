/* Columns in the memory of a graphics card (w5set_card_read) against the same rows read as always: first with a card made of ordinary memory (card.h), then with the real one, if there is one.
 * The same with Vulkan: a made device, then every real one that fits, if vulkan.h was there to compile this. VCOL_CHECK=1: with the validation layer. VCOL_CARDS=made: no real one.
 * card [ROUNDS [SEED]]; card seeds FOLDER: small files for the fuzzer. Writes into $TMPDIR */
#include "../backend/vcol.c"
#include "card.h"
#if defined(__has_include)
#if __has_include(<vulkan/vulkan.h>)
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#define REAL_VULKAN
#endif
#endif
#ifndef _WIN32
#include <unistd.h>
#endif

static uint64_t seed = 88172645463325252ull, checks, failed;
static uint64_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed * 0x2545F4914F6CDD1Dull; }
#define OK(c, ...) do { checks++; if (!(c)) { if (failed++ < 20) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); puts(""); } } } while (0)
static char dir[400], e[400];

/* ---- the card: a made one or the real one */
static int real;                                           /* 1: the card is real */
static W5Vk *vulkan;                                       /* not NULL: everything goes through this */
#ifdef REAL_VULKAN
#include "card_vulkan.h"
#endif
static int (NV_CALL *r_alloc)(uint64_t *, size_t), (NV_CALL *r_free)(uint64_t), (NV_CALL *r_down)(void *, uint64_t, size_t), (NV_CALL *r_fill)(uint64_t, unsigned char, size_t);
static void *r_context;
enum { EDGE = 256 };
static uint64_t dev_take(size_t n) {                       /* the real card has no address checker: marked bytes on both sides */
    if (!real) return fake_take(n, 0);
#ifdef REAL_VULKAN
    if (vulkan) return tv_take(n, EDGE);
#endif
    uint64_t p = 0;
    if (r_alloc(&p, n + 2 * EDGE) || r_fill(p, 0xA5, n + 2 * EDGE)) { puts("the card has no memory left"); exit(2); }
    return p + EDGE;
}
static void dev_read(void *o, uint64_t at, size_t n) {
#ifdef REAL_VULKAN
    if (vulkan && real) { tv_move(at, o, n, 0); return; }
#endif
    if (!real) memcpy(o, (void *)(uintptr_t)at, n); else if (n && r_down(o, at, n)) abort(); }
static void dev_give(uint64_t at, size_t n) {
    if (!real) { fake_give(at); return; }
    uint8_t edge[EDGE]; int same = 1;
    for (int k = 0; k < 2; k++) { dev_read(edge, k ? at + n : at - EDGE, EDGE); for (int b = 0; b < EDGE; b++) same &= edge[b] == 0xA5; }
    OK(same, "bytes beside the block were written");
#ifdef REAL_VULKAN
    if (vulkan) { tv_give(at - EDGE); return; }
#endif
    r_free(at - EDGE);
}
static int card_read(W5Many *m, uint32_t col, uint64_t start, uint64_t count, W5Card *c, char *er, size_t erlen) {
    if (!vulkan) return w5set_card_read(m, col, start, count, c, er, erlen);
    const uint64_t at[3] = {c->to, c->mask, c->work};
    W5VkBuffer block[3] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
    for (int k = 0; k < 3; k++) {
        if (!at[k]) continue;
#ifdef REAL_VULKAN
        if (real) { tv_block(at[k], &block[k]); continue; }
#endif
        const int f = fake_of(at[k]);
        if (f >= 0) { block[k].buffer = block[k].address = (uint64_t)(uintptr_t)fake_block[f].p; block[k].size = fake_block[f].n; }
    }
    const int rc = w5set_card_read_vk(m, col, start, count, c, vulkan, block, er, erlen);
    if (!real && late_queued) abort();                     /* something was still on its way */
    return rc;
}
static int real_on(void) {
#ifdef _WIN32
    void *h = (void *)LoadLibraryExA("nvcuda.dll", NULL, 0x800);
#else
    void *h = v9_dlopen("libcuda.so.1");
    if (!h) h = v9_dlopen("/usr/lib/wsl/lib/libcuda.so.1");
#endif
    if (!h) return 0;
    int (NV_CALL *init)(unsigned), (NV_CALL *get)(int *, int), (NV_CALL *make)(void **, unsigned, int), (NV_CALL *pop)(void **), dev;
#define GET(v, s) do { NvFn fn = (NvFn)v9_dlsym(h, s); memcpy(&v, &fn, sizeof fn); if (!v) return 0; } while (0)
    GET(init, "cuInit"); GET(get, "cuDeviceGet"); GET(make, "cuCtxCreate_v2"); GET(pop, "cuCtxPopCurrent_v2");
    GET(r_alloc, "cuMemAlloc_v2"); GET(r_free, "cuMemFree_v2"); GET(r_down, "cuMemcpyDtoH_v2"); GET(r_fill, "cuMemsetD8_v2");
    (void)pop;
    if (init(0) || get(&dev, 0) || make(&r_context, 0, dev)) return 0;
    nv_find();                                             /* the driver itself again */
    return nv.ok;
}

/* ---- one read against the same rows as always */
static void same(W5Many *m, uint32_t col, uint64_t start, uint64_t count, uint64_t work, const char *what) {
    W5Card c; W5Val v = {0};
    const int rc = w5set_values(m, col, start, count, &v, e, sizeof e);
    OK(!rc, "%s: %s", what, e);
    if (rc) return;
    OK(!w5set_card_ask(m, col, start, count, &c, e, sizeof e), "%s: %s", what, e);
    uint64_t one = (uint64_t)v.w, nulls = 0;
    if (v.kind == W5V_ARRAY) for (uint32_t k = 0; k < v.ndim; k++) one *= v.shape[k];
    for (uint64_t k = 0; v.valid && k < count; k++) nulls += !v.valid[k];
    OK(c.kind == v.kind && c.k == v.k && c.w == v.w && c.rows == count && c.bytes == one * count && (c.may_null || !nulls), "%s: ask says something else", what);
    const int masked = c.may_null && (nulls || rnd() & 1);
    c.to_size = c.bytes; c.to = dev_take(c.bytes); c.mask_size = count; c.mask = masked ? dev_take(count) : 0; c.work_size = work; c.work = work ? dev_take(work) : 0;
    const int got = card_read(m, col, start, count, &c, e, sizeof e);
    OK(!got, "%s: %s", what, e);
    uint8_t *b = (uint8_t *)malloc(c.bytes + count + 1);
    if (!got && b) {
        dev_read(b, c.to, c.bytes);
        uint64_t k = 0;
        while (k < c.bytes && b[k] == v.data[k]) k++;
        OK(k == c.bytes, "%s: rows %llu + %llu, work %llu: byte %llu of %llu is %02x, not %02x", what, (unsigned long long)start, (unsigned long long)count, (unsigned long long)work, (unsigned long long)k, (unsigned long long)c.bytes, b[k], v.data[k]);
        OK(c.nulls == nulls, "%s: %llu nulls, not %llu", what, (unsigned long long)c.nulls, (unsigned long long)nulls);
        if (c.mask) { dev_read(b, c.mask, count); for (k = 0; k < count && b[k] == (v.valid ? v.valid[k] : 1); k++) {} OK(k == count, "%s: wrong mask", what); }
    }
    free(b);
    dev_give(c.to, c.bytes); if (c.mask) dev_give(c.mask, count); if (c.work) dev_give(c.work, work);
    w5v_free(&v);
}

/* ---- numbers of many habits, so that the writer uses all its steps */
enum { HABITS = 14 };
static uint64_t habit(int h, uint64_t i, uint64_t r) {
    switch (h) {
    case 0: return rnd();                                  /* nothing to save */
    case 1: return rnd() % 1000;
    case 2: return 1700000000000ull + i * 1000 + rnd() % 900;
    case 3: return (rnd() % 200) * 0x9E3779B97F4A7C15ull >> 3;
    case 4: return (i / 37 * 2654435761u) >> 12;
    case 5: return 7;
    case 6: return i;
    case 7: return (uint64_t)((int64_t)(i * 5) + (int64_t)(rnd() % 7) - 3);
    case 8: return 0 - (rnd() % 90);
    case 9: return rnd() % 50 ? 0 : rnd() >> 20;
    case 10: return (rnd() % 60000) * 0x9E3779B97F4A7C15ull;
    case 11: return r + rnd() % 3;
    case 12: return (i / (90 + r % 50) + 1) * 0xD6E8FEB86659FD93ull;      /* long runs */
    default: return (rnd() % 100000) << 17;
    }
}
static uint64_t some_rows(void) { static const uint64_t n[] = {1, 2, 255, 256, 257, 511, 4096, 5000, 8191, 32768, 32769, 70000, 131072, 200001}; return n[rnd() % 14]; }
static void put_number(uint8_t *o, uint64_t v, int w) { memcpy(o, &v, (size_t)w); }
typedef struct { W5In in[24]; int n; void *own[72]; int no; uint64_t rows; uint32_t shape[2]; } Sample;
static void *hold(Sample *t, size_t n) { void *p = calloc(1, n + 8); if (!p) abort(); t->own[t->no++] = p; return p; }
static W5In *column(Sample *t, int kind) {
    char *name = (char *)hold(t, 8);
    snprintf(name, 8, "c%d", t->n);
    W5In *in = &t->in[t->n++];
    memset(in, 0, sizeof *in);
    in->kind = kind; in->name = (const uint8_t *)name; in->name_len = (uint32_t)strlen(name); in->rows = t->rows;
    return in;
}
static void table_made(Sample *t, uint64_t rows, uint64_t style) {  /* the same style gives the same columns, for segments of one table */
    const uint64_t was = seed;
    memset(t, 0, sizeof *t);
    t->rows = rows;
    for (int c = 0; c < 14; c++) {
        seed = style * 977 + (uint64_t)c * 131 + 1; for (int k = 0; k < 5; k++) rnd();
        const int f = c % 3 == 2, w = f ? rnd() & 1 ? 8 : 4 : 1 << rnd() % 4, sign = (int)(rnd() & 1), nulls = c % 5 == 4, places = (int)(rnd() % 5);
        seed = was + (uint64_t)c * 7919 + 1; for (int k = 0; k < 5; k++) rnd();
        const int h = (int)((rows + style + (uint64_t)c) % HABITS); const uint64_t r = rnd() % 100000;
        W5In *in = column(t, c == 12 ? W5I_DATETIME : c == 13 ? W5I_DECIMAL : W5I_NUMBERS);
        const int wide = c >= 12 ? 8 : w;
        uint8_t *x = (uint8_t *)hold(t, rows * (uint64_t)wide), *ok = nulls ? (uint8_t *)hold(t, rows) : NULL;
        for (uint64_t i = 0; i < rows; i++) {
            uint64_t v = habit(h, i, r);
            if (c < 12 && f) { double d = (double)(int64_t)(v % 100000000) / (places == 0 ? 1 : places == 1 ? 10 : places == 2 ? 100 : places == 3 ? 1000 : 3); float s = (float)d; if (wide == 8) memcpy(x + i * 8, &d, 8); else memcpy(x + i * 4, &s, 4); }
            else if (c >= 12) put_number(x + i * 8, v >> 8, 8);
            else put_number(x + i * (uint64_t)wide, v, wide);
            if (ok) { ok[i] = rnd() % 9 != 0; if (!ok[i]) memset(x + i * (uint64_t)wide, 0, (size_t)wide); }
        }
        in->values = x; in->valid = ok; in->nk = f ? 'f' : sign ? 'i' : 'u'; in->nw = wide; in->unit = 7; in->places = 2;
    }
    seed = was + 5; for (int k = 0; k < 5; k++) rnd();
    for (int c = 0; c < 3; c++) {                          /* arrays of one shape: without and with a limit for the error; a bool */
        if (c == 2) { W5In *in = column(t, W5I_NUMBERS); uint8_t *x = (uint8_t *)hold(t, rows); for (uint64_t i = 0; i < rows; i++) x[i] = rnd() & 1; in->nk = 'b'; in->nw = 1; in->values = x; continue; }
        t->shape[0] = 16;
        W5In *in = column(t, W5I_ARRAY);
        float *x = (float *)hold(t, rows * 64);
        for (uint64_t i = 0; i < rows * 16; i++) x[i] = (float)((double)(rnd() % 2001) / 1000 - 1);
        in->arr.code = 0xE4; in->arr.ek = 'f'; in->arr.ew = 4; in->arr.data = x; in->arr.ndim = 1; in->arr.shape = t->shape; in->arr.lossy = c && style % 4 == 0; in->arr.max_rmse = in->arr.lossy ? .05 : 0;
    }
}
static void table_gone(Sample *t) { for (int k = 0; k < t->no; k++) free(t->own[k]); }
static void some_range(uint64_t rows, uint64_t *a, uint64_t *n) { *a = 0; *n = rows; if (rnd() % 3 == 0) { *a = rnd() % (rows + 1); *n = rnd() % (rows - *a + 1); } }

static void t_tables(int rounds) {
    char path[500];
    snprintf(path, sizeof path, "%s/card_%d.vcol", dir, (int)getpid());
    static const uint64_t works[] = {5 << 20, 0, 1 << 20, 300, 5 << 20, 60000, 250000};
    for (int q = 0; q < rounds; q++) {
        Sample t; W5Write o;
        const uint64_t style = rnd() % 1000 * 4 + (uint64_t)(q % 6 != 1), rows = q % 6 == 1 ? some_rows() % 4000 + 1 : q % 4 == 3 ? some_rows() % 20000 + 1 : some_rows();      /* with a limit for the error writing is slow */
        w5_write_defaults(&o);
        table_made(&t, rows, style);
        remove(path);
        int rc = w5_write(path, t.in, (uint32_t)t.n, &o, e, sizeof e);
        OK(!rc, "write: %s", e);
        table_gone(&t);
        for (int k = 0; !rc && q % 2 && k < 2; k++) {      /* more segments */
            table_made(&t, some_rows() % (style % 4 ? 40000 : 2000) + 1, style);
            rc = w5_append(path, t.in, (uint32_t)t.n, &o, NULL, e, sizeof e);
            OK(!rc, "append: %s", e);
            table_gone(&t);
        }
        if (!rc && q % 4 == 3) {                           /* changes over them */
            table_made(&t, 1, style);
            rc = w5_update(path, rows / 2, t.in, 5, &o, e, sizeof e) || w5_delete(path, rows / 3, 1, &o, e, sizeof e);
            OK(!rc, "change: %s", e);
            table_gone(&t);
        }
        W5Many *m = rc ? NULL : w5set_open(path, 2, e, sizeof e);
        OK(m != NULL, "open: %s", e);
        if (!m) continue;
        for (uint32_t c = 0; c < w5set_ncols(m); c++) for (int k = 0; k < 2; k++) {
            uint64_t a, n; char what[60];
            some_range(w5set_rows(m), &a, &n);
            snprintf(what, sizeof what, "round %d column %u%s", q, c, real ? " on the card" : "");
            same(m, c, a, n, works[(uint64_t)(q + k) % 7], what);
        }
        w5set_close(m);
    }
    remove(path); snprintf(path, sizeof path, "%s/card_%d.vcol.lock", dir, (int)getpid()); remove(path);
}

/* ---- what is refused, and errors of the card on the way */
static void t_refused(void) {
    char path[500];
    snprintf(path, sizeof path, "%s/card_%d_r.vcol", dir, (int)getpid());
    enum { R = 40000 };
    Sample t = {0}; W5Write o; W5Card c, x;
    t.rows = R;
    w5_write_defaults(&o);
    W5In *in = column(&t, W5I_NUMBERS); int64_t *v = (int64_t *)hold(&t, R * 8); uint8_t *ok = (uint8_t *)hold(&t, R), *text = (uint8_t *)hold(&t, R); uint64_t *ends = (uint64_t *)hold(&t, R * 8);
    uint32_t *codes = (uint32_t *)hold(&t, R * 4), *shapes = (uint32_t *)hold(&t, R * 4); float *arr = (float *)hold(&t, R * 12);
    uint64_t lends[3] = {1, 2, 3};
    for (int i = 0; i < R; i++) { v[i] = (int64_t)(rnd() % 1000); ok[i] = i % 7 != 0; if (!ok[i]) v[i] = 0; text[i] = 'a'; ends[i] = (uint64_t)i + 1; codes[i] = (uint32_t)(rnd() % 3); shapes[i] = 1 + (uint32_t)(i & 1); }
    in->values = v; in->nk = 'i'; in->nw = 8;
    in = column(&t, W5I_NUMBERS); in->values = v; in->nk = 'i'; in->nw = 8; in->valid = ok;
    in = column(&t, W5I_TEXT); in->bytes = text; in->ends = ends;
    in = column(&t, W5I_LABELS); in->codes = codes; in->lbytes = (const uint8_t *)"xyz"; in->lends = lends; in->nlevels = 3;
    in = column(&t, W5I_ARRAY); in->arr = (W5Arr){0xE4, 'f', 4, arr, 1, NULL, shapes, 0, 0, 0, 0};
    in = column(&t, W5I_CHAR); in->codes = codes;
    const int rc = w5_write(path, t.in, (uint32_t)t.n, &o, e, sizeof e);
    OK(!rc, "write: %s", e);
    W5Many *m = rc ? NULL : w5set_open(path, 2, e, sizeof e);
    if (!m) { OK(0, "open: %s", e); table_gone(&t); return; }
    same(m, 3, 0, R, 0, "labels"); same(m, 3, 5, 700, 1 << 20, "labels"); same(m, 5, 0, R, 1 << 20, "characters"); same(m, 1, R, 0, 0, "no rows");
#define NO(call, text_) do { e[0] = 0; OK((call) && strstr(e, text_), "should say '%s', says '%s'", text_, e); } while (0)
    NO(w5set_card_ask(m, 2, 0, R, &c, e, sizeof e), "only numbers");
    NO(w5set_card_ask(m, 4, 0, R, &c, e, sizeof e), "different shapes");
    NO(w5set_card_ask(m, 9, 0, R, &c, e, sizeof e), "no such column");
    NO(w5set_card_ask(m, 0, 1, R, &c, e, sizeof e), "out of range");
    OK(!w5set_card_ask(m, 1, 0, R, &c, e, sizeof e) && c.may_null, "nulls are announced");
    c.to = dev_take(c.bytes); c.to_size = c.bytes; c.work_size = 0;
#define READ(...) (x = c, __VA_ARGS__, card_read(m, 1, 0, R, &x, e, sizeof e))
    NO(READ(x.mask = 0), "a mask is needed");
    NO(READ(x.to_size--), "too small");
    NO(READ(x.to_size += 64, x.bytes += 8), "not what w5set_card_ask said");
    NO(READ(x.to += 1), "does not suit");
    if (!real) NO(READ(x.to += 8), "ends too early");
    NO(READ(x.to = (uint64_t)(uintptr_t)v), "not in the memory");
    NO(READ(x.to = 0), "not in the memory");
    NO(READ(x.mask = x.to + 16, x.mask_size = R), "overlap");
    NO(READ(x.mask = x.to, x.mask_size = R - 1), "mask is too small");
    if (!real && !vulkan) {
        const uint64_t other = fake_take(R, 1);            /* of another context */
        NO(READ(x.mask = other, x.mask_size = R), "different contexts");
        fake_give(other);
        const uint64_t work = dev_take(1 << 20);
        int errors = 0;
        nv_nloaded = 0;                                    /* loading may fail, too */
        for (int k = 1; k < 9; k++) {                      /* every call to the driver fails once */
            W5Card y;
            w5set_card_ask(m, 0, 0, R, &y, e, sizeof e);
            uint64_t to = dev_take(y.bytes);
            y.to = to; y.to_size = y.bytes; y.work = work; y.work_size = 1 << 20; y.mask = 0;
            fake_fail = k; e[0] = 0;
            if (w5set_card_read(m, 0, 0, R, &y, e, sizeof e)) { errors++; OK(strstr(e, "FAKE_ERROR") != NULL, "%s", e); }
            fake_fail = 0;
            OK(!fake_depth, "the context stays pushed");
            dev_give(to, y.bytes);
        }
        OK(errors >= 3, "only %d errors of the driver came back", errors);
        dev_give(work, 1 << 20);
        same(m, 0, 0, R, 1 << 20, "after errors");
    }
    dev_give(c.to, c.bytes);
    w5set_close(m); remove(path); table_gone(&t);
    snprintf(path, sizeof path, "%s/card_%d_r.vcol.lock", dir, (int)getpid()); remove(path);
}

/* a made Vulkan device whose calls fail, one after another, from w5vk_open on: an error comes back, nothing is left over, and the next read is right */
static void t_errors(void) {
    char path[500];
    snprintf(path, sizeof path, "%s/card_%d_e.vcol", dir, (int)getpid());
    enum { R = 200000 };
    W5In in; W5Write o; W5Vulkan v; int errors = 0, calls = 0, later = 0;
    int64_t *x = (int64_t *)malloc(R * 8);
    if (!x) abort();
    for (int i = 0; i < R; i++) x[i] = (int64_t)(rnd() % 1000);
    memset(&in, 0, sizeof in); in.kind = W5I_NUMBERS; in.name = (const uint8_t *)"a"; in.name_len = 1; in.rows = R; in.values = x; in.nk = 'i'; in.nw = 8;
    w5_write_defaults(&o); o.partition_rows = 30000;
    OK(!w5_write(path, &in, 1, &o, e, sizeof e), "write: %s", e);
    W5Many *m = w5set_open(path, 2, e, sizeof e);
    OK(m != NULL, "open: %s", e);
    const uint64_t stage = late_stage(&v, W5VK_STAGING_LEAST);
#define REFUSED(change, text_) do { W5Vulkan y = v; change; e[0] = 0; W5Vk *k_ = w5vk_open(&y, e, sizeof e); OK(!k_ && strstr(e, text_), "should say '%s', says '%s'", text_, e); } while (0)
    REFUSED(y.device = NULL, "are needed"); REFUSED(y.unlock = NULL, "are needed"); REFUSED(y.staging_size--, "too small");
    snprintf(late_missing, sizeof late_missing, "vkCmdDispatch"); REFUSED((void)y, "functions that are needed"); late_missing[0] = 0;
    for (int k = 1; m && k < 400; k++) {
        W5Card y;
        late_code = k % 3 == 0 ? VLK_LOST : -2; late_was = late_healed = 0;
        fake_fail = k; e[0] = 0;
        vulkan = w5vk_open(&v, e, sizeof e);
        if (!vulkan) { errors++; fake_fail = 0; OK(strstr(e, "Vulkan result") != NULL, "%s", e); OK(!late_objects, "%d objects are left", late_objects); continue; }
        OK(!w5set_card_ask(m, 0, 0, R, &y, e, sizeof e), "%s", e);
        y.to_size = y.bytes; y.to = dev_take(y.bytes); y.work_size = 1 << 20; y.work = dev_take(1 << 20);
        const int rc = card_read(m, 0, 0, R, &y, e, sizeof e), more = fake_fail;
        fake_fail = 0;
        if (rc) { errors++; later++; OK(strstr(e, "Vulkan result") != NULL, "%s", e); }
        else { OK(more > 0 || late_healed, "call %d failed and nobody heard of it", k); OK(!memcmp((void *)(uintptr_t)y.to, x, R * 8), "other values"); if (more) calls = k - more; }
        dev_give(y.to, y.bytes); dev_give(y.work, 1 << 20);
        if (rc && vulkan->lost) { W5Card z; e[0] = 0; w5set_card_ask(m, 0, 0, R, &z, e, sizeof e); z.to = dev_take(z.bytes); z.to_size = z.bytes; z.work = 0; OK(card_read(m, 0, 0, R, &z, e, sizeof e) && strstr(e, "open it again"), "%s", e); dev_give(z.to, z.bytes); }
        else same(m, 0, 0, R, 1 << 20, "after an error");
        w5vk_close(vulkan); vulkan = NULL;
        OK(!late_objects, "%d objects are left", late_objects);
        if (calls) break;
    }
    OK(calls > 20 && later > 10, "%d errors came back, %d of them while reading; %d calls", errors, later, calls);
    w5set_close(m); fake_give(stage); free(x); remove(path);
    snprintf(path, sizeof path, "%s/card_%d_e.vcol.lock", dir, (int)getpid()); remove(path);
}

/* the driver of NVIDIA keeps 300 bytes for ever: the only leak that the address checker is to pass over */
const char *__lsan_default_suppressions(void);
const char *__lsan_default_suppressions(void) { return "leak:libcuda.so\n"; }

/* one column per habit, whole, with room to work: so every step of the kernel is used in every run */
static void t_habits(void) {
    char path[500];
    snprintf(path, sizeof path, "%s/card_%d_h.vcol", dir, (int)getpid());
    Sample t; W5Write o;
    w5_write_defaults(&o);
    memset(&t, 0, sizeof t);
    t.rows = 140001;
    for (int h = 0; h < HABITS; h++) {
        W5In *in = column(&t, W5I_NUMBERS);
        const int w = h == 4 ? 4 : 8;
        uint8_t *x = (uint8_t *)hold(&t, t.rows * 8);
        for (uint64_t i = 0; i < t.rows; i++) put_number(x + i * (uint64_t)w, habit(h, i, 12345), w);
        in->values = x; in->nk = 'i'; in->nw = w;
    }
    W5In *in = column(&t, W5I_NUMBERS);
    double *d = (double *)hold(&t, t.rows * 8);
    for (uint64_t i = 0; i < t.rows; i++) d[i] = (double)(rnd() % 2000000) / 100;
    in->values = d; in->nk = 'f'; in->nw = 8;
    in = column(&t, W5I_ARRAY);
    in->rows = t.rows; t.shape[0] = 2;
    float *x = (float *)hold(&t, t.rows * 8);
    for (uint64_t i = 0; i < t.rows * 2; i++) x[i] = (float)((double)(rnd() % 2001) / 1000 - 1);
    in->arr.code = 0xE4; in->arr.ek = 'f'; in->arr.ew = 4; in->arr.data = x; in->arr.ndim = 1; in->arr.shape = t.shape; in->arr.lossy = 1; in->arr.max_rmse = .05;
    const int rc = w5_write(path, t.in, (uint32_t)t.n, &o, e, sizeof e);
    OK(!rc, "write: %s", e);
    W5Many *m = rc ? NULL : w5set_open(path, 2, e, sizeof e);
    OK(m != NULL, "open: %s", e);
    for (uint32_t c = 0; m && c < w5set_ncols(m); c++) { char what[40]; snprintf(what, sizeof what, "habit %u%s", c, real ? " on the card" : ""); same(m, c, 0, t.rows, 5 << 20, what); same(m, c, 100, t.rows - 200, 5 << 20, what); }
    w5set_close(m); table_gone(&t); remove(path);
    snprintf(path, sizeof path, "%s/card_%d_h.vcol.lock", dir, (int)getpid()); remove(path);
}

static int seeds(const char *to) {                         /* files of one column each, small, whose chunks are large enough for the card */
    int n = 0;
    for (int q = 0; q < 6; q++) {
        Sample t; W5Write o; char path[500];
        w5_write_defaults(&o);
        table_made(&t, 9000, (uint64_t)q);
        for (int c = 0; c < t.n; c++) { snprintf(path, sizeof path, "%s/card%d_%d.vcol", to, q, c); if (w5_write(path, &t.in[c], 1, &o, e, sizeof e)) { puts(e); return 1; } n++; }
        table_gone(&t);
    }
    printf("%d files\n", n);
    return 0;
}
int main(int argc, char **argv) {
    const char *t = getenv("TMPDIR");
    snprintf(dir, sizeof dir, "%s", t && *t ? t : ".");
    if (argc > 2 && !strcmp(argv[1], "seeds")) return seeds(argv[2]);
    const int rounds = argc > 1 ? atoi(argv[1]) : 12;
    if (argc > 2) seed += strtoull(argv[2], NULL, 10) * 7919;
    fake_on();
    t_habits();
    t_tables(rounds);
    t_refused();
    printf("made card: %llu checks, %llu kernels, %llu copies; chunks of planes %llu, bits %llu, numbers %llu, runs %llu; sums %llu (%llu zigzag), additions %llu, tables %llu, quotients %llu\n", (unsigned long long)checks, (unsigned long long)fake_launches,
           (unsigned long long)fake_copies, (unsigned long long)fake_seen[0], (unsigned long long)fake_seen[1], (unsigned long long)fake_seen[2], (unsigned long long)fake_seen[3], (unsigned long long)fake_sums, (unsigned long long)fake_zig,
           (unsigned long long)fake_adds, (unsigned long long)fake_tables, (unsigned long long)fake_quotients);
    OK(fake_seen[0] && fake_seen[1] && fake_seen[2] && fake_seen[3] && fake_sums && fake_zig && fake_adds && fake_tables && fake_quotients, "a part of the kernel was never used");
#define ALL(what) do { const uint64_t was = checks; t_habits(); t_tables(rounds); t_refused(); printf("%s: %llu checks\n", what, (unsigned long long)(checks - was)); } while (0)
    {
        W5Vulkan v; const uint64_t stage = late_stage(&v, 1 << 20), was = fake_launches;
        OK(getenv("VCOL_UNTESTED") || (!w5vk_open(&v, e, sizeof e) && strstr(e, "VCOL_UNTESTED")), "it is not switched off");
#ifdef _WIN32
        _putenv_s("VCOL_UNTESTED", "vulkan");
#else
        setenv("VCOL_UNTESTED", "vulkan", 1);
#endif
        vulkan = w5vk_open(&v, e, sizeof e);
        OK(vulkan != NULL, "%s", e);
        if (vulkan) ALL("made Vulkan device");
        OK(fake_launches > was, "its kernel was never used");
        w5vk_close(vulkan); vulkan = NULL;
        OK(!late_objects, "%d objects are left", late_objects);
        fake_give(stage);
        t_errors();
        for (int k = 0; k < 2; k++) { free(late_list[k].l); memset(&late_list[k], 0, sizeof late_list[k]); }
    }
    const char *cards = getenv("VCOL_CARDS");
    const int made = cards && !strcmp(cards, "made");
#ifdef REAL_VULKAN
    real = 1;
    int tried = 0;
    for (int k = 0; !made && tv_on(k); k++) { if (vulkan) { tried++; ALL(tv_name); w5vk_close(vulkan); vulkan = NULL; } tv_off(); }
    OK(tried || made || !getenv("VCOL_CHECK"), "no Vulkan device was there to be checked");
    OK(!tv_complaints, "%d complaints of the validation layer", tv_complaints);
    real = 0;
#else
    puts("compiled without vulkan.h: no real Vulkan device was tried");
#endif
    if (!made && real_on()) { real = 1; ALL("real card of NVIDIA"); }
    else puts("no real card of NVIDIA here");
    printf("%llu checks, %llu failed\n", (unsigned long long)checks, (unsigned long long)failed);
    return failed != 0;
}
