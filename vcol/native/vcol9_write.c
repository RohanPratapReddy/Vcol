/* VCL9 segment writer. See vcol9_write.h and SPEC.md section 10. Encoding decisions follow vcol/stream.py (sampling units, dictionary against raw). */
#define _GNU_SOURCE
#include "vcol9_write.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/mman.h>
#include <time.h>
#include <zlib.h>
#include <math.h>

#include "vcol9_read.h"

#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "the writer assumes a little-endian host"
#endif

#define UNIT 65536u
#define BLOCK 65536u
#define PLCAP (8 + (BLOCK / 2) * 40 / 8 + 64)      /* the largest payload: 32768 two-byte values delta+bit-packed at 40 bits */
#define DICT_LIMIT (1u << 20)
#define SAMPLE_HEAD 4
#define SAMPLE_STEP 8
#define SAMPLE_MAX 24
#define NO_COL 0xFFFFFFFFu
enum { P_PLAIN = 0, P_CONST = 3, P_DELTA = 4, P_BITS = 5, P_DBITS = 6, P_SPARSE = 7 };
#define F_DICT 0x20
#define F_BSS 0x10

static int werr(char *err, size_t n, const char *fmt, ...) {
    if (err && n) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(err, n, fmt, ap);
        va_end(ap);
    }
    return -1;
}

static const int ISZ[12] = {0, 1, 2, 4, 8, 1, 2, 4, 8, 4, 8, 2};       /* 11: binary16 (format revision 2) */
static double h2d_(uint16_t h) {
    int e = (h >> 10) & 31, m = h & 1023;
    double v = e == 0 ? ldexp((double)m, -24) : e == 31 ? (m ? NAN : INFINITY) : ldexp((double)(m | 1024), e - 25);
    return (h >> 15) ? -v : v;
}
/* value of element i of a float column (codes 9, 10 and 11) as a double */
static double ldf_(int dt, const uint8_t *p) {
    if (dt == 9) { float f; memcpy(&f, p, 4); return f; }
    if (dt == 11) { uint16_t h; memcpy(&h, p, 2); return h2d_(h); }
    double v; memcpy(&v, p, 8); return v;
}
static char kind_of(int dt) { return dt <= 4 ? 'i' : dt <= 8 ? 'u' : 'f'; }

/* Special-values table (SPEC section 16), rows 0 NULL, 1 NaN, 2 +Inf, 3 -Inf, 4 Zero, 9 NaT, 10 One, 11 -One: the stored bytes of a row for a column of
 * this dtype (dec: decimal64). Returns 0, or -1 when the row has no value there. Must agree with sv_bytes in vcol9_read.c. */
static int sv_bytes(int code, int dt, int dec, uint8_t *out) {
    memset(out, 0, 8);
    int fl = dt >= 9;
    if (code == 4) return 0;
    if (code == 9) { if (dt != 4 || dec) return -1; out[7] = 0x80; return 0; }
    if (dec) return -1;
    if (code == 10 || code == 11) {
        if (code == 11 && !fl && dt > 4) return -1;
        if (!fl) { int64_t v = code == 10 ? 1 : -1; memcpy(out, &v, 8); return 0; }
    } else if (code < 1 || code > 3 || !fl) return -1;
    uint64_t b;
    if (dt == 9) b = code == 1 ? 0x7FC00000u : code == 2 ? 0x7F800000u : code == 3 ? 0xFF800000u : code == 10 ? 0x3F800000u : 0xBF800000u;
    else if (dt == 11) b = code == 1 ? 0x7E00u : code == 2 ? 0x7C00u : code == 3 ? 0xFC00u : code == 10 ? 0x3C00u : 0xBC00u;
    else b = code == 1 ? 0x7FF8000000000000ull : code == 2 ? 0x7FF0000000000000ull : code == 3 ? 0xFFF0000000000000ull : code == 10 ? 0x3FF0000000000000ull : 0xBFF0000000000000ull;
    memcpy(out, &b, (size_t)ISZ[dt]);
    return 0;
}
static int bitlen(uint64_t x) { return x ? 64 - __builtin_clzll(x) : 0; }

typedef struct { int pack, bss, bits; } Cfg;
typedef union { int64_t i; double d; } Z64;
/* Per-block filter material (see SPEC section 6, kind 6): `fbm` is the exact bitmap of the ids of a block, `fk` its distinct keys when there are
 * at most FCAP of them (`fn` = FNONE when there are more). Both are temporary: build_filters folds them into one array per column. */
#define FCAP 819u
#define FNONE 0xFFFFFFFFu
typedef struct { uint8_t *buf; uint32_t len, crc; Z64 zmin, zmax; uint8_t *fbm; uint64_t *fk; uint32_t fn; uint8_t asc; } Blk;

/* ---------------------------------------------------------------- worker scratch and parallel loop */
typedef struct {
    void *cctx;
    uint8_t *pl, *cb;
    int64_t *tmp;
    size_t cbcap;
    int fmode, fbits;                    /* filter wanted for the blocks of the current task: 0 none, 1 bitmap of ids, 2 keys */
} Worker;

static int worker_init(Worker *w, int level) {
    memset(w, 0, sizeof *w);
    w->pl = malloc(PLCAP);
    w->tmp = malloc((size_t)(BLOCK + 8) * sizeof(int64_t));
    if (level >= 0) {
        w->cctx = v9z_cctx_new();
        w->cbcap = v9z_bound(PLCAP);
        w->cb = malloc(w->cbcap);
        if (!w->cctx || !w->cb) return -1;
    }
    return w->pl && w->tmp ? 0 : -1;
}

static void worker_free(Worker *w) {
    v9z_cctx_free(w->cctx);
    free(w->pl);
    free(w->cb);
    free(w->tmp);
}

typedef void (*TaskFn)(void *ctx, size_t i, Worker *w);
typedef struct { size_t n, next; TaskFn fn; void *ctx; int level; int failed; } ParJob;

static void *par_main(void *a) {
    ParJob *j = a;
    Worker w;
    if (worker_init(&w, j->level)) { __atomic_store_n(&j->failed, 1, __ATOMIC_SEQ_CST); worker_free(&w); return NULL; }
    for (;;) {
        size_t i = __atomic_fetch_add(&j->next, 1, __ATOMIC_SEQ_CST);
        if (i >= j->n || __atomic_load_n(&j->failed, __ATOMIC_SEQ_CST)) break;
        j->fn(j->ctx, i, &w);
    }
    worker_free(&w);
    return NULL;
}

static int par_for(size_t n, uint32_t threads, int level, TaskFn fn, void *ctx, int *failed) {
    if (!n) return 0;
    ParJob j = {n, 0, fn, ctx, level, 0};
    if (threads > n) threads = (uint32_t)n;
    pthread_t th[64];
    uint32_t started = 0;
    for (uint32_t t = 1; t < threads; t++) {
        if (pthread_create(&th[started], NULL, par_main, &j) == 0) started++;
    }
    par_main(&j);
    for (uint32_t t = 0; t < started; t++) pthread_join(th[t], NULL);
    if (j.failed) *failed = 1;
    return j.failed ? -1 : 0;
}

/* ---------------------------------------------------------------- value helpers */
static void to_i64(int dt, const uint8_t *p, size_t n, int64_t *o) {
    switch (dt) {
    case 1: for (size_t i = 0; i < n; i++) o[i] = ((const int8_t *)p)[i]; break;
    case 2: for (size_t i = 0; i < n; i++) { int16_t v; memcpy(&v, p + i * 2, 2); o[i] = v; } break;
    case 3: for (size_t i = 0; i < n; i++) { int32_t v; memcpy(&v, p + i * 4, 4); o[i] = v; } break;
    case 4: memcpy(o, p, n * 8); break;
    case 5: for (size_t i = 0; i < n; i++) o[i] = p[i]; break;
    case 6: for (size_t i = 0; i < n; i++) { uint16_t v; memcpy(&v, p + i * 2, 2); o[i] = v; } break;
    case 7: for (size_t i = 0; i < n; i++) { uint32_t v; memcpy(&v, p + i * 4, 4); o[i] = v; } break;
    default: memcpy(o, p, n * 8); break;      /* 8: u8 (< 2^63 is checked by the caller) */
    }
}

/* order-preserving 64-bit key of a value (signed ints are offset, floats use the IEEE total order) */
static uint64_t key_of(int dt, const uint8_t *p) {
    switch (dt) {
    case 1: return (uint64_t)(int64_t)*(const int8_t *)p ^ 0x8000000000000000ull;
    case 2: { int16_t v; memcpy(&v, p, 2); return (uint64_t)(int64_t)v ^ 0x8000000000000000ull; }
    case 3: { int32_t v; memcpy(&v, p, 4); return (uint64_t)(int64_t)v ^ 0x8000000000000000ull; }
    case 4: { int64_t v; memcpy(&v, p, 8); return (uint64_t)v ^ 0x8000000000000000ull; }
    case 5: return *p;
    case 6: { uint16_t v; memcpy(&v, p, 2); return v; }
    case 7: { uint32_t v; memcpy(&v, p, 4); return v; }
    case 8: { uint64_t v; memcpy(&v, p, 8); return v; }
    case 9: { uint32_t b; memcpy(&b, p, 4); return (b & 0x80000000u) ? (uint32_t)~b : (b | 0x80000000u); }
    case 11: { uint16_t b; memcpy(&b, p, 2); return (b & 0x8000u) ? (uint16_t)~b : (uint16_t)(b | 0x8000u); }
    default: { uint64_t b; memcpy(&b, p, 8); return (b & 0x8000000000000000ull) ? ~b : (b | 0x8000000000000000ull); }
    }
}

static void from_key(int dt, uint64_t k, uint8_t *o) {
    switch (dt) {
    case 1: *(int8_t *)o = (int8_t)(int64_t)(k ^ 0x8000000000000000ull); break;
    case 2: { int16_t v = (int16_t)(int64_t)(k ^ 0x8000000000000000ull); memcpy(o, &v, 2); break; }
    case 3: { int32_t v = (int32_t)(int64_t)(k ^ 0x8000000000000000ull); memcpy(o, &v, 4); break; }
    case 4: { int64_t v = (int64_t)(k ^ 0x8000000000000000ull); memcpy(o, &v, 8); break; }
    case 5: *o = (uint8_t)k; break;
    case 6: { uint16_t v = (uint16_t)k; memcpy(o, &v, 2); break; }
    case 7: { uint32_t v = (uint32_t)k; memcpy(o, &v, 4); break; }
    case 8: memcpy(o, &k, 8); break;
    case 9: { uint32_t b = (uint32_t)((k & 0x80000000u) ? (k & 0x7FFFFFFFu) : ~(uint32_t)k); memcpy(o, &b, 4); break; }
    case 11: { uint16_t b = (uint16_t)((k & 0x8000u) ? (k & 0x7FFFu) : (uint16_t)~(uint16_t)k); memcpy(o, &b, 2); break; }
    default: { uint64_t b = (k & 0x8000000000000000ull) ? (k & 0x7FFFFFFFFFFFFFFFull) : ~k; memcpy(o, &b, 8); break; }
    }
}

/* ---------------------------------------------------------------- block encoding */
static void bitpack_put(uint8_t *out, const uint64_t *v, size_t n, int bits) {
    __uint128_t acc = 0;
    int nb = 0;
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        acc |= (__uint128_t)v[i] << nb;
        nb += bits;
        while (nb >= 8) { out[o++] = (uint8_t)acc; acc >>= 8; nb -= 8; }
    }
    if (nb > 0) out[o++] = (uint8_t)acc;
}

/* Working memory of the statistics pass is bounded: columns wait while more than VCOL_MEM_MB (default 2048) MB of key arrays are in flight
 * (a single request larger than that runs alone). */
static pthread_mutex_t mem_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t mem_c = PTHREAD_COND_INITIALIZER;
static uint64_t mem_inflight;
static uint64_t mem_budget(void) {
    const char *e = getenv("VCOL_MEM_MB");
    long v = e ? atol(e) : 0;
    return (uint64_t)(v > 0 ? v : 2048) << 20;
}
static void mem_acquire(uint64_t b) {
    uint64_t cap = mem_budget();
    pthread_mutex_lock(&mem_m);
    while (mem_inflight && mem_inflight + b > cap) pthread_cond_wait(&mem_c, &mem_m);
    mem_inflight += b;
    pthread_mutex_unlock(&mem_m);
}
static void mem_release(uint64_t b) {
    pthread_mutex_lock(&mem_m);
    mem_inflight -= b;
    pthread_cond_broadcast(&mem_c);
    pthread_mutex_unlock(&mem_m);
}

static void bss_put(uint8_t *out, const uint8_t *src, size_t cnt, int isz) {
    for (int b = 0; b < isz; b++)
        for (size_t i = 0; i < cnt; i++) out[(size_t)b * cnt + i] = src[i * (size_t)isz + b];
}

/* Builds the payload of one block into w->pl; for integer columns w->tmp holds the values as int64 afterwards. Returns its length. */
static size_t make_payload(Worker *w, int dt, const uint8_t *src, size_t cnt, Cfg cfg) {
    int isz = ISZ[dt];
    char k = kind_of(dt);
    if (k != 'f') to_i64(dt, src, cnt, w->tmp);
    if (cfg.pack == P_PLAIN) {
        if (cfg.bss) bss_put(w->pl, src, cnt, isz); else memcpy(w->pl, src, cnt * (size_t)isz);
        return cnt * (size_t)isz;
    }
    if (cfg.pack == P_SPARSE) {                          /* u32 k, k u16 gaps, k values; or 0xFFFFFFFF and every value when that is not larger */
        uint8_t def[8];
        sv_bytes(cfg.bits, dt, 0, def);                  /* cfg.bits = the default's row; decimal columns only use Zero, which is all zero bytes */
        size_t k = 0;
        uint8_t *gp = w->pl + 4;
        for (size_t i = 0; i < cnt; i++) if (memcmp(src + i * (size_t)isz, def, (size_t)isz) != 0) k++;
        size_t sparse_len = 4 + k * (2 + (size_t)isz), dense_len = 4 + cnt * (size_t)isz;
        if (sparse_len > dense_len) {
            uint32_t m = 0xFFFFFFFFu;
            memcpy(w->pl, &m, 4);
            memcpy(w->pl + 4, src, cnt * (size_t)isz);
            return dense_len;
        }
        int split = cfg.bss && isz > 1;                  /* the exception values as byte planes (cfg.bss; meaningless for one-byte values) */
        uint32_t kk = (uint32_t)k | (split ? 1u << 30 : 0);
        memcpy(w->pl, &kk, 4);
        uint8_t *vp = w->pl + 4 + 2 * k;
        size_t prev = (size_t)-1, o = 0;
        for (size_t i = 0; i < cnt; i++) {
            if (memcmp(src + i * (size_t)isz, def, (size_t)isz) == 0) continue;
            size_t g = i - prev - 1;
            gp[o] = (uint8_t)g; gp[k + o] = (uint8_t)(g >> 8);       /* low bytes of the gaps, then high bytes */
            if (split) for (int b = 0; b < isz; b++) vp[(size_t)b * k + o] = src[i * (size_t)isz + (size_t)b];
            else memcpy(vp + o * (size_t)isz, src + i * (size_t)isz, (size_t)isz);
            prev = i; o++;
        }
        return sparse_len;
    }
    const int64_t *t = w->tmp;
    if (cfg.pack == P_BITS) {
        int64_t mn = t[0];
        for (size_t i = 1; i < cnt; i++) if (t[i] < mn) mn = t[i];
        memcpy(w->pl, &mn, 8);
        uint64_t *v = (uint64_t *)(void *)w->tmp;           /* in place: v[i] depends on t[i] only */
        for (size_t i = 0; i < cnt; i++) v[i] = (uint64_t)t[i] - (uint64_t)mn;
        bitpack_put(w->pl + 8, v, cnt, cfg.bits);
        for (size_t i = 0; i < cnt; i++) w->tmp[i] = (int64_t)(v[i] + (uint64_t)mn);     /* restore the values for the zone */
        return 8 + (cnt * (size_t)cfg.bits + 7) / 8;
    }
    if (cfg.pack == P_DBITS) {
        int64_t first = t[0];
        uint64_t *z = malloc(cnt * 8);
        if (!z) return 0;
        int64_t prev = first;
        for (size_t i = 0; i < cnt; i++) {
            int64_t d = (int64_t)((uint64_t)t[i] - (uint64_t)prev);
            prev = t[i];
            z[i] = ((uint64_t)d << 1) ^ (uint64_t)(d >> 63);
        }
        memcpy(w->pl, &first, 8);
        bitpack_put(w->pl + 8, z, cnt, cfg.bits);
        free(z);
        return 8 + (cnt * (size_t)cfg.bits + 7) / 8;
    }
    /* P_DELTA: first value, then the differences truncated to the item width (wrapping) */
    memcpy(w->pl, &t[0], 8);
    uint8_t *d = w->pl + 8;
    if (!cfg.bss) {
        int64_t prev = t[0];
        for (size_t i = 0; i < cnt; i++) {
            uint64_t df = (uint64_t)t[i] - (uint64_t)prev;
            prev = t[i];
            memcpy(d + i * (size_t)isz, &df, (size_t)isz);
        }
    } else {
        uint8_t *tmp = malloc(cnt * (size_t)isz);
        if (!tmp) return 0;
        int64_t prev = t[0];
        for (size_t i = 0; i < cnt; i++) {
            uint64_t df = (uint64_t)t[i] - (uint64_t)prev;
            prev = t[i];
            memcpy(tmp + i * (size_t)isz, &df, (size_t)isz);
        }
        bss_put(d, tmp, cnt, isz);
        free(tmp);
    }
    return 8 + cnt * (size_t)isz;
}

static uint64_t fmix(uint64_t z) {
    z += 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

/* the filter material of one block (w->fmode): ids set in a bitmap, or the distinct canonical keys (-0.0 is +0.0; NaN is left out,
 * since no equality predicate matches it) */
static int block_filter(Worker *w, int dt, const uint8_t *src, size_t cnt, Blk *out) {
    if (w->fmode == 1) {
        out->fbm = calloc((size_t)w->fbits / 8 + 8, 1);
        if (!out->fbm) return -1;
        for (size_t i = 0; i < cnt; i++) { uint64_t id = (uint64_t)w->tmp[i]; if (id < (uint64_t)w->fbits) out->fbm[id >> 3] |= (uint8_t)(1u << (id & 7)); }
        return 0;
    }
    enum { SL = 2048 };
    uint64_t tab[SL];
    uint8_t used[SL];
    uint64_t keys[FCAP];
    memset(used, 0, sizeof used);
    uint32_t n = 0;
    int fl = kind_of(dt) == 'f';
    for (size_t i = 0; i < cnt; i++) {
        uint64_t k;
        if (fl) {
            double v;
            v = ldf_(dt, src + i * (size_t)ISZ[dt]);
            if (v != v) continue;
            if (v == 0) v = 0.0;
            memcpy(&k, &v, 8);
        } else k = (uint64_t)w->tmp[i];
        size_t s = (size_t)(fmix(k) & (SL - 1));
        while (used[s] && tab[s] != k) s = (s + 1) & (SL - 1);
        if (used[s]) continue;
        if (n == FCAP) { out->fn = FNONE; return 0; }
        used[s] = 1; tab[s] = k; keys[n++] = k;
    }
    out->fn = n;
    if (n) {
        out->fk = malloc((size_t)n * 8);
        if (!out->fk) return -1;
        memcpy(out->fk, keys, (size_t)n * 8);
    }
    return 0;
}

/* Encodes one block. keep = 0: only the stored size is wanted (returned in out->len). Returns 0 or -1. */
static int enc_block(Worker *w, int dt, const uint8_t *src, size_t cnt, Cfg cfg, int level, int keep, Blk *out) {
    size_t plen = make_payload(w, dt, src, cnt, cfg);
    if (!plen) return -1;
    const uint8_t *use = w->pl;
    size_t ulen = plen;
    if (level >= 0) {
        int64_t c = v9z_compress(w->cctx, w->cb, w->cbcap, w->pl, plen, level);
        if (c >= 0 && (size_t)c < plen) { use = w->cb; ulen = (size_t)c; }
    }
    size_t pre = cfg.pack == P_SPARSE ? 4 : 0;           /* sparse blocks start with the payload length */
    out->len = (uint32_t)(ulen + pre);
    if (!keep) return 0;
    out->buf = malloc(ulen + pre);
    if (!out->buf) return -1;
    if (pre) { uint32_t pl32 = (uint32_t)plen; memcpy(out->buf, &pl32, 4); }
    memcpy(out->buf + pre, use, ulen);
    out->crc = (uint32_t)crc32(0, out->buf, (uInt)(ulen + pre));
    if (w->fmode && block_filter(w, dt, src, cnt, out)) return -1;
    out->asc = 1;
    if (kind_of(dt) == 'f') {
        double lo = 0, hi = 0;
        int seen = 0;
        for (size_t i = 0; i < cnt; i++) {
            double v;
            v = ldf_(dt, src + i * (size_t)ISZ[dt]);
            if (v != v) { out->asc = 0; continue; }
            if (seen && v < hi) out->asc = 0;
            if (!seen) { lo = hi = v; seen = 1; } else { if (v < lo) lo = v; if (v > hi) hi = v; }
        }
        if (!seen) { lo = __builtin_inf(); hi = -__builtin_inf(); }
        out->zmin.d = lo;
        out->zmax.d = hi;
    } else {
        int64_t lo = w->tmp[0], hi = w->tmp[0];
        for (size_t i = 1; i < cnt; i++) { if (w->tmp[i] < w->tmp[i - 1]) out->asc = 0; if (w->tmp[i] < lo) lo = w->tmp[i]; if (w->tmp[i] > hi) hi = w->tmp[i]; }
        out->zmin.i = lo;
        out->zmax.i = hi;
    }
    return 0;
}

/* total stored size of an array encoded with cfg (block by block), for the choice between encodings */
static int64_t trial_size(Worker *w, int dt, const uint8_t *a, size_t n, Cfg cfg, int level) {
    size_t bv = BLOCK / (size_t)ISZ[dt];
    int64_t tot = 0;
    for (size_t s = 0; s < n; s += bv) {
        size_t c = n - s < bv ? n - s : bv;
        Blk b;
        memset(&b, 0, sizeof b);
        if (enc_block(w, dt, a + s * (size_t)ISZ[dt], c, cfg, level, 0, &b)) return -1;
        tot += b.len;
    }
    return tot;
}

/* candidate encodings of an array, in the order stream.py tries them */
static int build_kinds(int dt, int allow, int bits, int zb, int zero, int delta_ok, Cfg *ks) {
    int n = 0, isz = ISZ[dt];
    char k = kind_of(dt);
    int a_bss = allow & V9W_BSS, a_delta = allow & V9W_DELTA, a_bits = allow & V9W_BITS;
    ks[n++] = (Cfg){P_PLAIN, 0, 0};
    if (zero) return n;
    if (isz >= 2 && a_bss) ks[n++] = (Cfg){P_PLAIN, 1, 0};
    if (a_delta && delta_ok && k != 'f') {
        ks[n++] = (Cfg){P_DELTA, 0, 0};
        if (isz >= 2 && a_bss) ks[n++] = (Cfg){P_DELTA, 1, 0};
    }
    if (a_bits && k != 'f' && bits > 0 && bits < 8 * isz) ks[n++] = (Cfg){P_BITS, 0, bits};
    if (a_delta && a_bits && delta_ok && k != 'f' && isz >= 2 && zb > 0 && zb <= 40) ks[n++] = (Cfg){P_DBITS, 0, zb};
    return n;
}

/* the smallest encoding (the first of equals); *size = its stored size, or -1. Byte-split values decode faster than plain ones when the data is high-entropy
 * (the exponent plane compresses, the mantissa planes are stored as literals), so a byte-split candidate also wins when it is at most 2% larger. */
static int pick(Worker *w, int dt, const uint8_t *a, size_t n, const Cfg *ks, int nk, int level, Cfg *best, int64_t *size) {
    *size = -1;
    double adj = 0;
    for (int i = 0; i < nk; i++) {
        int64_t s = trial_size(w, dt, a, n, ks[i], level);
        if (s < 0) return -1;
        double q = ks[i].bss ? (double)s * 0.98 : (double)s;
        if (*size < 0 || q < adj) { *size = s; *best = ks[i]; adj = q; }
    }
    return 0;
}

/* ---------------------------------------------------------------- column analysis and decision */
typedef struct {
    const V9WCol *c;
    int dt, isz;
    char kind;
    uint64_t n;
    uint64_t span, zmax;                 /* integer columns: widest block range; largest zigzag(difference) */
    int dict_ok;
    uint64_t nu;
    uint8_t *u;                          /* sorted distinct values, native type */
    uint8_t *sample;
    uint64_t ns;
    int mode;                            /* 0 raw, 1 dictionary, 2 constant */
    Cfg cfg, dcfg;
    int idw, idt, dzb;
    uint64_t nb, ndb;
    Blk *blk, *dblk;
    uint64_t *cnt;                       /* rows holding each dictionary value (analysis; kept only for dictionary columns) */
    int sorted;                          /* the stored values never decrease from one row to the next (optional record kind 7) */
    int fmode, fbits;                    /* block filter: 0 none, 1 bitmap of ids, 2 Bloom filter of keys; bits per block */
    uint8_t *fbuf;                       /* nb filters of fbits/8 bytes */
    int bad;                             /* unsupported values */
    int hist_ok;                         /* an equi-width histogram is wanted (optional record kind 11) */
    uint64_t hk0, hk1, *hc;              /* its first and last key and the HB counts */
} PC;

typedef struct { PC *pc; uint32_t ncols; int level, store, allow, zero; int failed; char msg[200]; } Ctx;

/* keeps the logic simple: sort with a ping-pong that always ends in `a` */
static void sort_keys(uint64_t *a, uint64_t *tmp, size_t n) {
    uint64_t *src = a, *dst = tmp;
    for (int pass = 0; pass < 8; pass++) {
        size_t cnt[256] = {0};
        int sh = pass * 8;
        for (size_t i = 0; i < n; i++) cnt[(src[i] >> sh) & 255]++;
        int uniform = 0;
        for (int b = 0; b < 256; b++) if (cnt[b] == n) { uniform = 1; break; }
        if (uniform) continue;
        size_t pos = 0;
        for (int b = 0; b < 256; b++) { size_t c = cnt[b]; cnt[b] = pos; pos += c; }
        for (size_t i = 0; i < n; i++) dst[cnt[(src[i] >> sh) & 255]++] = src[i];
        uint64_t *t = src; src = dst; dst = t;
    }
    if (src != a) memcpy(a, src, n * 8);
}

static void analyse(void *vctx, size_t ci, Worker *w) {
    (void)w;
    Ctx *x = vctx;
    PC *p = &x->pc[ci];
    const uint8_t *d = p->c->data;
    size_t n = p->n, isz = (size_t)p->isz;
    p->dict_ok = 1;
    if (p->kind != 'f') {
        size_t bv = UNIT / isz;
        int64_t *t = malloc(bv * 8);
        if (!t) { x->failed = 1; return; }
        uint64_t span = 0, zmax = 0;
        int64_t prev = 0;
        for (size_t s = 0; s < n; s += bv) {
            size_t c = n - s < bv ? n - s : bv;
            to_i64(p->dt, d + s * isz, c, t);
            int64_t lo = t[0], hi = t[0];
            for (size_t i = 0; i < c; i++) {
                if (t[i] < lo) lo = t[i];
                if (t[i] > hi) hi = t[i];
                int64_t df = s == 0 && i == 0 ? 0 : (int64_t)((uint64_t)t[i] - (uint64_t)(i ? t[i - 1] : prev));
                uint64_t zz = ((uint64_t)df << 1) ^ (uint64_t)(df >> 63);
                if (zz > zmax) zmax = zz;
            }
            prev = t[c - 1];
            uint64_t sp = (uint64_t)hi - (uint64_t)lo;
            if (sp > span) span = sp;
            if (p->dt == 8) for (size_t i = 0; i < c; i++) if (t[i] < 0) p->bad = 1;      /* u8 values of 2^63 and up */
        }
        free(t);
        p->span = span;
        p->zmax = zmax;
    } else {
        for (size_t i = 0; i < n; i++) {                 /* a dictionary may hold neither NaN (SPEC.md) nor -0.0 (it would come back as +0.0) */
            if (p->dt == 9) {
                uint32_t b;
                memcpy(&b, d + i * 4, 4);
                if (b == 0x80000000u || (b & 0x7F800000u) == 0x7F800000u) { if (b == 0x80000000u || (b & 0x7FFFFFu)) { p->dict_ok = 0; break; } }
            } else if (p->dt == 11) {
                uint16_t b;
                memcpy(&b, d + i * 2, 2);
                if (b == 0x8000u || ((b & 0x7C00u) == 0x7C00u && (b & 0x3FFu))) { p->dict_ok = 0; break; }
            } else {
                uint64_t b;
                memcpy(&b, d + i * 8, 8);
                if (b == 0x8000000000000000ull || ((b >> 52) & 2047) == 2047) { if (b == 0x8000000000000000ull || (b & 0xFFFFFFFFFFFFFull)) { p->dict_ok = 0; break; } }
            }
        }
    }
    if (p->dict_ok) {                                    /* distinct values (sorted) */
        mem_acquire((uint64_t)n * 16);
        uint64_t *k = malloc(n * 8), *t = malloc(n * 8);
        if (!k || !t) { free(k); free(t); mem_release((uint64_t)n * 16); x->failed = 1; return; }
        for (size_t i = 0; i < n; i++) k[i] = key_of(p->dt, d + i * isz);
        sort_keys(k, t, n);
        size_t u = 0;
        for (size_t i = 0; i < n; i++) if (i == 0 || k[i] != k[i - 1]) u++;
        if (u <= DICT_LIMIT) {
            p->cnt = calloc(u ? u : 1, 8);
            if (!p->cnt) { free(k); free(t); mem_release((uint64_t)n * 16); x->failed = 1; return; }
        }
        u = 0;
        for (size_t i = 0; i < n; i++) {
            if (i == 0 || k[i] != k[i - 1]) { if (p->cnt) p->cnt[u] = 0; k[u++] = k[i]; }
            if (p->cnt && u <= DICT_LIMIT) p->cnt[u - 1]++;
        }
        if (u > DICT_LIMIT) p->dict_ok = 0;
        else {
            p->u = malloc(u * isz);
            if (!p->u) { free(k); free(t); mem_release((uint64_t)n * 16); x->failed = 1; return; }
            for (size_t i = 0; i < u; i++) from_key(p->dt, k[i], p->u + i * isz);
            p->nu = u;
        }
        free(k);
        free(t);
        mem_release((uint64_t)n * 16);
    }
    /* sample: units 0-3, every 8th (the step doubles when more than 24 are held), and the last unit */
    uint64_t nunits = (n + UNIT - 1) / UNIT;
    uint8_t *keep = calloc(nunits ? nunits : 1, 1);
    if (!keep) { x->failed = 1; return; }
    uint64_t step = SAMPLE_STEP;
    for (uint64_t u = 0; u + 1 < nunits; u++) {
        if (u >= SAMPLE_HEAD && u % step) continue;
        keep[u] = 1;
        for (;;) {
            uint64_t held = 0;
            for (uint64_t k2 = SAMPLE_HEAD; k2 < nunits; k2++) held += keep[k2];
            if (held <= SAMPLE_MAX) break;
            step *= 2;
            for (uint64_t k2 = SAMPLE_HEAD; k2 < nunits; k2++) if (keep[k2] && k2 % step) keep[k2] = 0;
        }
    }
    keep[nunits - 1] = 1;
    uint64_t ns = 0;
    for (uint64_t u = 0; u < nunits; u++) if (keep[u]) ns += (u + 1 == nunits) ? n - u * UNIT : UNIT;
    p->sample = malloc(ns * isz + 8);
    if (!p->sample) { free(keep); x->failed = 1; return; }
    uint64_t o = 0;
    for (uint64_t u = 0; u < nunits; u++) {
        if (!keep[u]) continue;
        uint64_t c = (u + 1 == nunits) ? n - u * UNIT : UNIT;
        memcpy(p->sample + o * isz, d + u * UNIT * isz, c * isz);
        o += c;
    }
    p->ns = ns;
    free(keep);
}

static size_t lower_bound(int dt, const uint8_t *u, size_t nu, uint64_t key) {
    size_t lo = 0, hi = nu, isz = (size_t)ISZ[dt];
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (key_of(dt, u + mid * isz) < key) lo = mid + 1; else hi = mid;
    }
    return lo;
}

/* ids of src[0..n) in the sorted distinct values u, as u1 / u2 / u4 */
static void make_ids(PC *p, const uint8_t *src, size_t n, uint8_t *ids) {
    size_t isz = (size_t)p->isz;
    for (size_t i = 0; i < n; i++) {
        size_t j = lower_bound(p->dt, p->u, p->nu, key_of(p->dt, src + i * isz));
        if (p->idw == 1) ids[i] = (uint8_t)j;
        else if (p->idw == 2) { uint16_t v = (uint16_t)j; memcpy(ids + i * 2, &v, 2); }
        else { uint32_t v = (uint32_t)j; memcpy(ids + i * 4, &v, 4); }
    }
}

static int dict_cfg(Worker *w, PC *p, Ctx *x, Cfg *out, int *zbout) {
    int zb = 0;
    if (p->kind != 'f') {
        int64_t *t = malloc(p->nu * 8 + 8);
        if (!t) return -1;
        to_i64(p->dt, p->u, p->nu, t);
        uint64_t zmax = 0;
        for (size_t i = 1; i < p->nu; i++) {
            int64_t d = (int64_t)((uint64_t)t[i] - (uint64_t)t[i - 1]);
            uint64_t zz = ((uint64_t)d << 1) ^ (uint64_t)(d >> 63);
            if (zz > zmax) zmax = zz;
        }
        free(t);
        zb = bitlen(zmax) < 1 ? 1 : bitlen(zmax);
    }
    Cfg ks[8];
    int nk = build_kinds(p->dt, x->allow, 0, zb, x->zero, 1, ks);
    int64_t sz;
    *zbout = zb;
    return pick(w, p->dt, p->u, p->nu, ks, nk, x->level, out, &sz);
}

static void decide(void *vctx, size_t ci, Worker *w) {
    Ctx *x = vctx;
    PC *p = &x->pc[ci];
    int zero = x->zero;
    p->idw = p->nu <= 256 ? 1 : p->nu <= 65536 ? 2 : 4;
    p->idt = p->idw == 1 ? 5 : p->idw == 2 ? 6 : 7;
    int zbd = 0;
    if (p->dict_ok && p->nu == 1) {
        if (dict_cfg(w, p, x, &p->dcfg, &zbd)) { x->failed = 1; return; }
        p->mode = 2;
        return;
    }
    int zb = p->kind != 'f' ? (bitlen(p->zmax) < 1 ? 1 : bitlen(p->zmax)) : 0;
    int bits_raw = p->kind != 'f' ? (bitlen(p->span) < 1 ? 1 : bitlen(p->span)) : 0;
    Cfg ks[8], raw_cfg = {P_PLAIN, 0, 0};
    int nk = build_kinds(p->dt, x->allow, bits_raw, zb, zero, 1, ks);
    int64_t raw_sz;
    if (pick(w, p->dt, p->sample, p->ns, ks, nk, x->level, &raw_cfg, &raw_sz)) { x->failed = 1; return; }
    p->mode = 0;
    p->cfg = raw_cfg;
    double best_sz = (double)raw_sz;                     /* size of the encoding chosen so far on the sample (the dictionary's table counted per sampled row) */
    if (p->dict_ok && p->nu <= p->n / 2) {
        uint8_t *ids = malloc(p->ns * (size_t)p->idw + 8);
        if (!ids) { x->failed = 1; return; }
        make_ids(p, p->sample, p->ns, ids);
        int bits_ids = bitlen(p->nu - 1) < 1 ? 1 : bitlen(p->nu - 1);
        Cfg iks[8], icfg = {P_PLAIN, 0, 0};
        int ink = build_kinds(p->idt, x->allow, bits_ids, 0, zero, 0, iks);
        int64_t id_sz;
        int rc = pick(w, p->idt, ids, p->ns, iks, ink, x->level, &icfg, &id_sz);
        free(ids);
        Cfg dcfg;
        if (rc || dict_cfg(w, p, x, &dcfg, &zbd)) { x->failed = 1; return; }
        int64_t dsz = trial_size(w, p->dt, p->u, p->nu, dcfg, x->level);
        if (dsz < 0) { x->failed = 1; return; }
        double scale = (double)p->n / (double)(p->ns ? p->ns : 1);
        if ((double)id_sz * scale + (double)dsz < (double)raw_sz * scale) {
            p->mode = 1;
            p->cfg = icfg;
            p->dcfg = dcfg;
            best_sz = (double)id_sz + (double)dsz / scale;
        }
    }
    /* sparse: one default row of the special-values table that at least 95% of the sampled values equal; kept when its trial size is smaller */
    if (p->ns >= 64) {
        static const int codes[] = {4, 10, 11, 1, 2, 3, 9};
        int best_code = 0;
        uint64_t best_n = 0;
        for (size_t ci2 = 0; ci2 < sizeof codes / sizeof *codes; ci2++) {
            uint8_t def[8];
            if (sv_bytes(codes[ci2], p->dt, p->c->scale1, def) != 0) continue;
            uint64_t m = 0;
            for (uint64_t i = 0; i < p->ns; i++) m += memcmp(p->sample + i * (uint64_t)p->isz, def, (size_t)p->isz) == 0;
            if (m > best_n) { best_n = m; best_code = codes[ci2]; }
        }
        if (best_code && best_n * 100 >= p->ns * 95) {
            Cfg sc = {P_SPARSE, 0, best_code};
            int64_t ssz = trial_size(w, p->dt, p->sample, p->ns, sc, x->level);
            if (ssz < 0) { x->failed = 1; return; }
            if (p->isz > 1) {                                                  /* values as byte planes: smaller for integers and most floats, larger for rounded floats */
                Cfg sb = {P_SPARSE, 1, best_code};
                int64_t bsz = trial_size(w, p->dt, p->sample, p->ns, sb, x->level);
                if (bsz < 0) { x->failed = 1; return; }
                if (bsz < ssz) { ssz = bsz; sc = sb; }
            }
            if ((double)ssz < best_sz) { p->mode = 0; p->cfg = sc; }
        }
    }
}

/* ---------------------------------------------------------------- encoding tasks */
#define TASK_BLOCKS 16
typedef struct { uint32_t col; int which; uint64_t lo, hi; } Task;
/* One filter per block, probes: bit (h1 + j*h2) mod bits, j = 0..2, h1 and h2 the halves of fmix(key), h2 odd */
#define FPROBES 3
static void bloom_add(uint8_t *f, int bits, uint64_t key) {
    uint64_t h = fmix(key);
    uint32_t h1 = (uint32_t)h, h2 = (uint32_t)(h >> 32) | 1u;
    for (uint32_t j = 0; j < FPROBES; j++) { uint32_t b = (h1 + j * h2) & (uint32_t)(bits - 1); f[b >> 3] |= (uint8_t)(1u << (b & 7)); }
}

static void drop_filter_material(PC *p) {
    for (uint64_t b = 0; b < p->nb; b++) { free(p->blk[b].fbm); free(p->blk[b].fk); p->blk[b].fbm = NULL; p->blk[b].fk = NULL; }
}

/* Folds the per-block material into the column's filter array, or drops the filter when it would not exclude enough blocks:
 * a value that the column holds is expected to pass at most half of the blocks. Returns -1 on out of memory. */
static int build_filter(PC *p) {
    if (!p->fmode) return 0;
    size_t nb = (size_t)p->nb;
    if (p->fmode == 2) {
        uint32_t mx = 0;
        for (size_t b = 0; b < nb; b++) { if (p->blk[b].fn == FNONE) { mx = FNONE; break; } if (p->blk[b].fn > mx) mx = p->blk[b].fn; }
        if (mx == FNONE) { p->fmode = 0; drop_filter_material(p); return 0; }
        int bits = 64;
        while (bits < 10 * (int)(mx ? mx : 1) && bits < 8192) bits *= 2;
        p->fbits = bits;
    }
    size_t fb = (size_t)p->fbits / 8;
    p->fbuf = calloc(nb * fb + 8, 1);
    if (!p->fbuf) { drop_filter_material(p); return -1; }
    double pass = 0;
    for (size_t b = 0; b < nb; b++) {
        uint8_t *dst = p->fbuf + b * fb;
        if (p->fmode == 1) memcpy(dst, p->blk[b].fbm, fb);
        else for (uint32_t i = 0; i < p->blk[b].fn; i++) bloom_add(dst, p->fbits, p->blk[b].fk[i]);
        /* the share of the column's distinct values that this block holds = the chance that a value the column holds passes the filter of
         * this block (unknown column-wide count: the filter is kept) */
        size_t held = 0;
        if (p->fmode == 1) for (size_t i = 0; i < fb; i++) held += (size_t)__builtin_popcount(dst[i]);
        else held = p->blk[b].fn;
        pass += p->nu ? (held >= p->nu ? 1.0 : (double)held / (double)p->nu) : 0.0;
    }
    drop_filter_material(p);
    if (pass / (double)nb > 0.5) { free(p->fbuf); p->fbuf = NULL; p->fmode = 0; }
    return 0;
}

/* sorted: every block ascends inside and the blocks follow each other (an all-NaN block or a NaN breaks it) */
static void mark_sorted(PC *p) {
    p->sorted = 0;
    if (p->mode == 2 || p->nb < 2) return;
    int fl = p->mode == 0 && p->kind == 'f';
    for (uint64_t b = 0; b < p->nb; b++) {
        if (!p->blk[b].asc) return;
        if (b && (fl ? p->blk[b - 1].zmax.d > p->blk[b].zmin.d : p->blk[b - 1].zmax.i > p->blk[b].zmin.i)) return;
    }
    p->sorted = 1;
}

#define HB 64                                            /* buckets of a histogram (optional record kind 11) */
#define HIST_MIN_ROWS 1024                               /* smaller columns get none: a scan answers faster than the record is read */
/* bucket of an integer column that runs from lo to hi: floor((v - lo) * HB / (hi - lo + 1)); of a float column: min(HB - 1, floor(((v - lo) / (hi - lo)) * HB)) in double
 * arithmetic (every operation correctly rounded, no fused multiply-add) */
static inline uint32_t hist_bucket_i(int64_t v, int64_t lo, int64_t hi) {
    unsigned __int128 w = (unsigned __int128)((uint64_t)hi - (uint64_t)lo) + 1;
    return (uint32_t)(((unsigned __int128)((uint64_t)v - (uint64_t)lo) * HB) / w);
}
static inline uint32_t hist_bucket_f(double v, double lo, double hi) {
    volatile double t = (v - lo) / (hi - lo);
    volatile double u = t * (double)HB;
    uint32_t b = (uint32_t)u;
    return b >= HB ? HB - 1 : b;
}
static inline int64_t hist_int(int dt, const uint8_t *p) {
    switch (dt) {
    case 1: return *(const int8_t *)p;
    case 2: { int16_t v; memcpy(&v, p, 2); return v; }
    case 3: { int32_t v; memcpy(&v, p, 4); return v; }
    case 4: { int64_t v; memcpy(&v, p, 8); return v; }
    case 5: return *p;
    case 6: { uint16_t v; memcpy(&v, p, 2); return v; }
    default: { uint32_t v; memcpy(&v, p, 4); return v; }
    }
}
static inline double hist_flt(int dt, const uint8_t *p) {
    if (dt == 9) { float v; memcpy(&v, p, 4); return v; }
    if (dt == 11) { uint16_t b; memcpy(&b, p, 2); int e = (b >> 10) & 31, m = b & 1023; if (e == 31) return m ? NAN : (b & 0x8000u) ? -INFINITY : INFINITY; double v = e == 0 ? ldexp(m, -24) : ldexp(1024 + m, e - 25); return (b & 0x8000u) ? -v : v; }
    double v; memcpy(&v, p, 8); return v;
}
static void hist_task(void *vctx, size_t i, Worker *w) {
    (void)w;
    Ctx *x = vctx;
    PC *p = &x->pc[i];
    if (!p->hist_ok) return;
    const uint8_t *d = p->c->data;
    size_t n = (size_t)p->n, isz = (size_t)p->isz;
    int fl = p->kind == 'f';
    int64_t i0 = INT64_MAX, i1 = INT64_MIN;
    double f0 = INFINITY, f1 = -INFINITY;
    for (size_t r = 0; r < n; r++) {
        if (fl) {
            double v = hist_flt(p->dt, d + r * isz);
            if (!(v - v == 0)) { p->hist_ok = 0; return; }                  /* NaN or infinity have no place on the line */
            if (v < f0) f0 = v;
            if (v > f1) f1 = v;
        } else {
            int64_t v = hist_int(p->dt, d + r * isz);
            if (v < i0) i0 = v;
            if (v > i1) i1 = v;
        }
    }
    if (fl && (!((f1 - f0) - (f1 - f0) == 0) || f0 == f1)) { p->hist_ok = 0; return; }
    uint64_t *h = calloc(HB, 8);
    if (!h) { p->hist_ok = 0; return; }
    if (fl) for (size_t r = 0; r < n; r++) h[hist_bucket_f(hist_flt(p->dt, d + r * isz), f0, f1)]++;
    else for (size_t r = 0; r < n; r++) h[hist_bucket_i(hist_int(p->dt, d + r * isz), i0, i1)]++;
    if (fl) { memcpy(&p->hk0, &f0, 8); memcpy(&p->hk1, &f1, 8); } else { p->hk0 = (uint64_t)i0; p->hk1 = (uint64_t)i1; }
    p->hc = h;
}

#define UG_G 64                                          /* blocks per group of an upper-level zone map (optional record kind 10) */
#define UG_MIN 256                                       /* columns with fewer blocks get none: a scan of their zone map is already short */
typedef struct { Ctx *x; Task *t; } EncCtx;

static void encode_task(void *vctx, size_t ti, Worker *w) {
    EncCtx *e = vctx;
    Ctx *x = e->x;
    Task *t = &e->t[ti];
    PC *p = &x->pc[t->col];
    if (t->which == 0) {                                         /* the column (raw values or dictionary ids) */
        int dt = p->mode == 1 ? p->idt : p->dt;
        size_t isz = (size_t)ISZ[dt], bv = BLOCK / isz;
        uint8_t *ids = NULL;
        w->fmode = p->fmode;
        w->fbits = p->fbits;
        if (p->mode == 1) {
            ids = malloc((t->hi - t->lo) * bv * isz + 8);
            if (!ids) { x->failed = 1; return; }
        }
        for (uint64_t b = t->lo; b < t->hi; b++) {
            size_t s = (size_t)b * bv, c = p->n - s < bv ? p->n - s : bv;
            const uint8_t *src = (const uint8_t *)p->c->data + s * (size_t)p->isz;
            if (ids) {
                make_ids(p, src, c, ids);
                src = ids;
            }
            if (enc_block(w, dt, src, c, p->cfg, x->store, 1, &p->blk[b])) { x->failed = 1; break; }
        }
        free(ids);
        w->fmode = 0;
    } else {                                                     /* dictionary values */
        size_t isz = (size_t)p->isz, bv = BLOCK / isz;
        for (uint64_t b = t->lo; b < t->hi; b++) {
            size_t s = (size_t)b * bv, c = p->nu - s < bv ? p->nu - s : bv;
            if (enc_block(w, p->dt, p->u + s * isz, c, p->dcfg, x->store, 1, &p->dblk[b])) { x->failed = 1; break; }
        }
    }
}

/* ---------------------------------------------------------------- output buffer */
typedef struct { uint8_t *b; size_t len, cap; int fail; } Buf;
static void bput(Buf *o, const void *p, size_t n) {
    if (o->fail) return;
    if (o->len + n > o->cap) {
        size_t nc = o->cap ? o->cap : 4096;
        while (nc < o->len + n) nc *= 2;
        uint8_t *nb = realloc(o->b, nc);
        if (!nb) { o->fail = 1; return; }
        o->b = nb;
        o->cap = nc;
    }
    if (n) memcpy(o->b + o->len, p, n);
    o->len += n;
}
static void bpad(Buf *o) { static const uint8_t z[8] = {0}; bput(o, z, (size_t)((-(int64_t)o->len) & 7)); }
static void bu8(Buf *o, unsigned v) { uint8_t b = (uint8_t)v; bput(o, &b, 1); }
static void bu16(Buf *o, unsigned v) { uint16_t b = (uint16_t)v; bput(o, &b, 2); }
static void bu32(Buf *o, uint32_t v) { bput(o, &v, 4); }
static void bu64(Buf *o, uint64_t v) { bput(o, &v, 8); }
static void bw(Buf *o, uint32_t v, int bytes) { bput(o, &v, (size_t)bytes); }
static int wcode(uint64_t n) { return n <= 255 ? 0 : n <= 65535 ? 1 : n <= 0xFFFFFFFFull ? 2 : 3; }

int v9w_available(void) { return v9z_have_compress(); }

typedef struct { uint8_t *buf; int64_t len; } EBlob;
typedef struct { const V9WExt *ext; EBlob *eb; int level, threads; } EBCtx;
#define K_TEXT_ 1
/* Text tables of 8 MiB or more are written as independent frames of 4 MiB of content each (concatenated frames are one valid zstd stream, so every
 * reader still decodes them with one call); the reader decodes the frames on several threads. */
#define TFRAME (4u << 20)
typedef struct { const uint8_t *src; size_t nf, next, n; int level; uint8_t **out; int64_t *len; int bad; pthread_mutex_t mu; } FJob;
static void *frame_worker(void *a) {
    FJob *J = a;
    void *cc = v9z_cctx_new();
    for (;;) {
        pthread_mutex_lock(&J->mu);
        size_t i = J->next++;
        pthread_mutex_unlock(&J->mu);
        if (i >= J->nf) break;
        size_t off = i * (size_t)TFRAME, n = J->n - off < TFRAME ? J->n - off : TFRAME;
        size_t cap = v9z_bound(n);
        J->out[i] = malloc(cap);
        int64_t r = (J->out[i] && cc) ? v9z_compress(cc, J->out[i], cap, J->src + off, n, J->level) : -1;
        if (r < 0) { pthread_mutex_lock(&J->mu); J->bad = 1; pthread_mutex_unlock(&J->mu); }
        J->len[i] = r;
    }
    if (cc) v9z_cctx_free(cc);
    return NULL;
}
static int64_t compress_frames(uint8_t **dst, const uint8_t *src, size_t n, int level, int threads) {
    size_t nf = (n + TFRAME - 1) / TFRAME;
    uint8_t **outs = calloc(nf, sizeof *outs);
    int64_t *lens = calloc(nf, sizeof *lens);
    int64_t total = -1;
    if (outs && lens) {
        FJob J = {src, nf, 0, n, level, outs, lens, 0, PTHREAD_MUTEX_INITIALIZER};
        pthread_t th[16];
        int nt = threads < 1 ? 1 : threads > 16 ? 16 : threads, started = 0;
        if ((size_t)nt > nf) nt = (int)nf;
        for (int t = 1; t < nt; t++) if (pthread_create(&th[started], NULL, frame_worker, &J) == 0) started++;
        frame_worker(&J);
        for (int t = 0; t < started; t++) pthread_join(th[t], NULL);
        if (!J.bad) {
            total = 0;
            for (size_t i = 0; i < nf; i++) total += lens[i];
            *dst = malloc((size_t)total + 1);
            if (!*dst) total = -1;
            else { size_t o = 0; for (size_t i = 0; i < nf; i++) { memcpy(*dst + o, outs[i], (size_t)lens[i]); o += (size_t)lens[i]; } }
        }
    }
    if (outs) for (size_t i = 0; i < nf; i++) free(outs[i]);
    free(outs); free(lens);
    return total;
}
static void blob_task(void *vctx, size_t e, Worker *w) {
    (void)w;
    EBCtx *c = vctx;
    const V9WExt *E = &c->ext[e];
    c->eb[e].len = -1;
    if (!E->compress || !E->blob_len) return;
    if (E->kind == K_TEXT_ && E->blob_len >= 2ull * TFRAME) {
        c->eb[e].len = compress_frames(&c->eb[e].buf, E->blob, (size_t)E->blob_len, c->level, c->threads);
        return;
    }
    size_t need = v9z_bound((size_t)E->blob_len);
    c->eb[e].buf = malloc(need);
    if (!c->eb[e].buf) return;
    int64_t r = v9z_compress_mt(c->eb[e].buf, need, E->blob, (size_t)E->blob_len, c->level, E->blob_len >= (2u << 20) ? c->threads : 1);
    c->eb[e].len = r;
}

int v9w_write(const char *path, const V9WCol *cols, uint32_t ncols, uint64_t nrows, const V9WExt *ext, uint32_t next, const V9WOpts *opt,
              uint64_t *file_size, char *err, size_t errlen) {
    if (!ncols || !nrows) return werr(err, errlen, "empty table");
    int zero = opt->level < 0;
    if (!zero && !v9z_have_compress()) return werr(err, errlen, "libzstd could not be loaded");
    uint32_t threads = opt->threads;
    if (!threads) { long c = sysconf(_SC_NPROCESSORS_ONLN); threads = c < 1 ? 1 : (uint32_t)c; }
    if (threads > 64) threads = 64;
    Ctx x;
    memset(&x, 0, sizeof x);
    x.ncols = ncols;
    x.level = (opt->decide_level >= 0 && !zero) ? opt->decide_level : opt->level;
    x.store = zero ? -1 : opt->store_level;
    x.allow = opt->allow;
    x.zero = zero;
    x.pc = calloc(ncols, sizeof *x.pc);
    if (!x.pc) return werr(err, errlen, "out of memory");
    int rc = -1;
    uint32_t used = 0;                                  /* rows of the special-values table in use (SPEC section 16) */
    Task *tasks = NULL;
    Buf out = {0}, master = {0}, arrays = {0}, recs = {0};
    FILE *f = NULL;
    for (uint32_t i = 0; i < ncols; i++) {
        PC *p = &x.pc[i];
        p->c = &cols[i];
        p->dt = cols[i].dtype;
        if (p->dt < 1 || p->dt > 11 || (cols[i].scale1 && p->dt != 4)) { werr(err, errlen, "column %u: unsupported dtype", i); goto done; }
        p->isz = ISZ[p->dt];
        p->kind = kind_of(p->dt);
        p->n = nrows;
        if (!cols[i].name_len || cols[i].name_len > 65535) { werr(err, errlen, "column %u: bad name length", i); goto done; }
    }
    int failed = 0;
    int trace = getenv("VCOL_WTRACE") != NULL;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
#define LAP(name) do { clock_gettime(CLOCK_MONOTONIC, &t1); if (trace) fprintf(stderr, "  [writer] %-8s %7.3f s\n", name, (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9); t0 = t1; } while (0)
    par_for(ncols, threads, -1, analyse, &x, &failed);
    LAP("analyse");
    if (failed || x.failed) { werr(err, errlen, "analysis failed (out of memory)"); goto done; }
    for (uint32_t i = 0; i < ncols; i++)
        if (x.pc[i].bad) { werr(err, errlen, "column %u: unsigned 64-bit values of 2^63 and up are not supported", i); goto done; }
    par_for(ncols, threads, zero ? -1 : opt->level, decide, &x, &failed);
    LAP("decide");
    if (failed || x.failed) { werr(err, errlen, "encoding decision failed"); goto done; }

    /* encode */
    size_t nt = 0, cap = 0;
    for (uint32_t i = 0; i < ncols; i++) {
        PC *p = &x.pc[i];
        if (p->mode == 2) {
            p->ndb = (p->nu + (BLOCK / (uint64_t)p->isz) - 1) / (BLOCK / (uint64_t)p->isz);
        } else {
            uint64_t bv = BLOCK / (uint64_t)(p->mode == 1 ? ISZ[p->idt] : p->isz);
            p->nb = (p->n + bv - 1) / bv;
            if (p->mode == 1) p->ndb = (p->nu + (BLOCK / (uint64_t)p->isz) - 1) / (BLOCK / (uint64_t)p->isz);
        }
        if (p->mode != 2 && p->nb > 1) {                  /* a filter can only exclude blocks when there are several */
            if (p->mode == 1 && p->nu <= 4096) { p->fmode = 1; p->fbits = (int)((p->nu + 63) & ~(uint64_t)63); }
            else p->fmode = 2;
        }
        p->blk = calloc(p->nb ? p->nb : 1, sizeof(Blk));
        p->dblk = calloc(p->ndb ? p->ndb : 1, sizeof(Blk));
        if (!p->blk || !p->dblk) { werr(err, errlen, "out of memory"); goto done; }
        cap += (p->nb + TASK_BLOCKS - 1) / TASK_BLOCKS + (p->ndb + TASK_BLOCKS - 1) / TASK_BLOCKS;
    }
    tasks = malloc((cap ? cap : 1) * sizeof *tasks);
    if (!tasks) { werr(err, errlen, "out of memory"); goto done; }
    for (uint32_t i = 0; i < ncols; i++) {
        PC *p = &x.pc[i];
        for (uint64_t b = 0; b < p->nb; b += TASK_BLOCKS) tasks[nt++] = (Task){i, 0, b, b + TASK_BLOCKS < p->nb ? b + TASK_BLOCKS : p->nb};
        for (uint64_t b = 0; b < p->ndb; b += TASK_BLOCKS) tasks[nt++] = (Task){i, 1, b, b + TASK_BLOCKS < p->ndb ? b + TASK_BLOCKS : p->ndb};
    }
    EncCtx ec = {&x, tasks};
    par_for(nt, threads, zero ? -1 : x.store, encode_task, &ec, &failed);
    LAP("encode");
    if (failed || x.failed) { werr(err, errlen, "encoding failed"); goto done; }
    for (uint32_t i = 0; i < ncols; i++) mark_sorted(&x.pc[i]);
    for (uint32_t i = 0; i < ncols; i++) if (build_filter(&x.pc[i])) { werr(err, errlen, "out of memory"); goto done; }
    LAP("filters");
    for (uint32_t i = 0; i < ncols; i++) {               /* histograms: raw numeric columns of a size worth it, without hidden names, nulls or an ext kind but datetime and scaled */
        PC *p = &x.pc[i];
        p->hist_ok = p->mode == 0 && nrows >= HIST_MIN_ROWS && p->dt != 8 && cols[i].name_len && cols[i].name[0] != 0;
        for (uint32_t e = 0; e < next && p->hist_ok; e++) if (ext[e].col == i && ext[e].kind != 2 && ext[e].kind != 3) p->hist_ok = 0;
        for (uint32_t e = 0; e < next && p->hist_ok; e++) if (ext[e].valid_col == i || (ext[e].col == i && ext[e].valid_col != 0xFFFFFFFFu)) p->hist_ok = 0;
    }
    par_for(ncols, threads, -1, hist_task, &x, &failed);
    LAP("histograms");

    /* header body */
    int nlw = 0;
    for (uint32_t i = 0; i < ncols; i++) { int c = wcode(cols[i].name_len); if (c > nlw) nlw = c; }
    for (uint32_t i = 0; i < opt->nxf; i++) { int c = wcode(opt->xf[i].name_len), d = wcode(opt->xf[i].src_len); if (c > nlw) nlw = c; if (d > nlw) nlw = d; }
    int cw = wcode(ncols);
    Buf coltab = {0}, parttab = {0}, body = {0};
    for (uint32_t i = 0; i < ncols; i++) {
        bw(&coltab, cols[i].name_len, 1 << nlw);
        bu8(&coltab, cols[i].scale1 ? 12u : (unsigned)cols[i].dtype);          /* 12: decimal64, the flags byte is the scale */
        bu8(&coltab, cols[i].scale1 ? (unsigned)(cols[i].scale1 - 1) : 0u);
        bput(&coltab, cols[i].name, cols[i].name_len);
        if (cols[i].name_len >= 7 && memcmp(cols[i].name, "\0valid:", 7) == 0) used |= 1u;
    }
    Buf xtab = {0};                                     /* transform table: virtual columns (revision 2) */
    for (uint32_t k = 0; k < opt->nxf; k++) {
        const V9WXform *X = &opt->xf[k];
        int ok = X->name && X->name_len && !memchr(X->name, 0, X->name_len) && X->src && X->src_len && X->op >= V9X_YEAR && X->op <= V9X_BYTES && (X->op == V9X_BUCKET ? X->param >= 1 : X->param == 0);
        int src_found = 0;
        for (uint32_t i = 0; ok && i < ncols; i++) {
            if (cols[i].name_len == X->name_len && memcmp(cols[i].name, X->name, X->name_len) == 0) ok = 0;
            if (cols[i].name_len == X->src_len && memcmp(cols[i].name, X->src, X->src_len) == 0 && cols[i].name[0] != 0) src_found = 1;
        }
        for (uint32_t j = 0; ok && j < k; j++) if (opt->xf[j].name_len == X->name_len && memcmp(opt->xf[j].name, X->name, X->name_len) == 0) ok = 0;
        if (!ok || !src_found) { free(xtab.b); free(coltab.b); werr(err, errlen, "bad virtual column %.*s", (int)X->name_len, X->name ? X->name : ""); goto done; }
        bw(&xtab, X->name_len, 1 << nlw);
        bu8(&xtab, (unsigned)X->op);
        bw(&xtab, X->src_len, 1 << nlw);
        bu64(&xtab, (uint64_t)X->param);
        bput(&xtab, X->name, X->name_len);
        bput(&xtab, X->src, X->src_len);
    }
    int *encb = calloc(ncols, sizeof(int)), *itemws = calloc(ncols, sizeof(int));
    if (!encb || !itemws) { free(encb); free(itemws); free(coltab.b); free(xtab.b); werr(err, errlen, "out of memory"); goto done; }
    for (uint32_t i = 0; i < ncols; i++) {
        PC *p = &x.pc[i];
        int idwv;
        if (p->mode == 2) { encb[i] = F_DICT | P_CONST; itemws[i] = 0; idwv = p->isz; }
        else if (p->mode == 1) {
            encb[i] = F_DICT | (p->cfg.bss ? F_BSS : 0) | p->cfg.pack;
            itemws[i] = (p->cfg.pack == P_BITS || p->cfg.pack == P_DBITS) ? p->cfg.bits : p->idw;
            idwv = p->idw;
        } else {
            encb[i] = (p->cfg.bss && p->cfg.pack != P_SPARSE ? F_BSS : 0) | p->cfg.pack;       /* a sparse block says by itself whether its values are byte planes */
            itemws[i] = (p->cfg.pack == P_BITS || p->cfg.pack == P_DBITS) ? p->cfg.bits : p->isz;
            if (p->cfg.pack == P_SPARSE) used |= 1u << p->cfg.bits;
            idwv = p->isz;
        }
        bw(&parttab, 1, 1 << cw);
        bw(&parttab, i, 1 << cw);
        bu8(&parttab, 0);
        bu8(&parttab, (unsigned)encb[i]);
        bu8(&parttab, 255);
        bu8(&parttab, (p->mode != 2 && p->nb > 1) ? 16 : 0);
        bu8(&parttab, (unsigned)itemws[i]);
        bu8(&parttab, 1);
        bu8(&parttab, (x.pc[i].mode == 0 && x.pc[i].cfg.pack == P_SPARSE) ? (unsigned)x.pc[i].cfg.bits : 0u);      /* level_width: the default's row of a sparse column */
        bu32(&parttab, BLOCK / (uint32_t)idwv);
    }
    bu64(&body, ncols);
    bu64(&body, nrows);
    bu8(&body, (unsigned)((nlw << 2) | 1));
    bu8(&body, (unsigned)cw);
    bu8(&body, 0);
    bu32(&body, (uint32_t)coltab.len);
    bu32(&body, (uint32_t)parttab.len);
    bu32(&body, (uint32_t)xtab.len);
    {                                                   /* special-values table: magic (0 extra rows, 0x5C), then the 34-byte bitmap of the rows in use */
        uint8_t sp[36] = {0};
        sp[1] = 0x5C;
        sp[2] = (uint8_t)used; sp[3] = (uint8_t)(used >> 8);
        bput(&body, sp, sizeof sp);
    }
    bput(&body, "CTAB", 4);
    bput(&body, coltab.b, coltab.len);
    bput(&body, "ctab", 4);
    bput(&body, "PTAB", 4);
    bput(&body, parttab.b, parttab.len);
    bput(&body, "ptab", 4);
    if (xtab.len) { bput(&body, "XTAB", 4); bput(&body, xtab.b, xtab.len); bput(&body, "xtab", 4); }
    free(xtab.b);
    free(coltab.b);
    free(parttab.b);
    size_t hdr_len = 56 + body.len + 32;
    hdr_len += (size_t)((-(int64_t)hdr_len) & 7);

    /* data region: per column the dictionary stream, then the value stream */
    {
        static const uint8_t zeros[64] = {0};
        for (size_t k = 0; k < hdr_len; k += 64) bput(&out, zeros, hdr_len - k < 64 ? hdr_len - k : 64);
    }
    uint64_t *l0_off = calloc(ncols, 8), *l0_len = calloc(ncols, 8), *d_off = calloc(ncols, 8), *d_len = calloc(ncols, 8);
    if (!l0_off || !l0_len || !d_off || !d_len) { free(l0_off); free(l0_len); free(d_off); free(d_len); free(encb); free(itemws); free(body.b); werr(err, errlen, "out of memory"); goto done; }
    for (uint32_t i = 0; i < ncols; i++) {
        PC *p = &x.pc[i];
        if (p->mode != 0) {
            bpad(&out);
            d_off[i] = out.len;
            for (uint64_t b = 0; b < p->ndb; b++) bput(&out, p->dblk[b].buf, p->dblk[b].len);
            d_len[i] = out.len - d_off[i];
        }
        if (p->mode != 2) {
            bpad(&out);
            l0_off[i] = out.len;
            for (uint64_t b = 0; b < p->nb; b++) bput(&out, p->blk[b].buf, p->blk[b].len);
            l0_len[i] = out.len - l0_off[i];
        }
    }
    Buf extrecs = {0};
    /* the string tables are compressed concurrently, and each big one on several zstd threads */
    EBlob *eb = calloc(next ? next : 1, sizeof *eb);
    if (!eb) { werr(err, errlen, "out of memory"); goto done; }
    for (uint32_t e = 0; e < next; e++) eb[e].len = -1;
    if (!zero && next) {
        EBCtx ebc = {ext, eb, x.store, (int)threads};
        par_for(next, threads, -1, blob_task, &ebc, &failed);
    }
    for (uint32_t e = 0; e < next; e++) {
        const V9WExt *E = &ext[e];
        const uint8_t *blob = E->blob;
        size_t blen = (size_t)E->blob_len, raw_len = blen;
        if (eb[e].len >= 0 && (size_t)eb[e].len < blen) { blob = eb[e].buf; blen = (size_t)eb[e].len; }
        bpad(&out);
        uint64_t boff = out.len - hdr_len;
        bput(&out, blob, blen);
        bu32(&extrecs, E->col);
        bu8(&extrecs, E->kind);
        bu8(&extrecs, E->optional ? 1 : 0);
        bu16(&extrecs, 0);
        bput(&extrecs, &E->param, 4);
        bu32(&extrecs, E->valid_col);
        bu32(&extrecs, E->count);
        bu64(&extrecs, boff);
        bu64(&extrecs, blen);
        bu32(&extrecs, (uint32_t)crc32(0, blob, (uInt)blen));
        bu32(&extrecs, (uint32_t)raw_len);
        bu32(&extrecs, 0);
    }
    for (uint32_t e = 0; e < next; e++) free(eb[e].buf);
    free(eb);
    uint32_t nfilt = 0;
    for (uint32_t i = 0; i < ncols; i++) {              /* block filters: optional records of kind 6, stored raw */
        PC *p = &x.pc[i];
        if (!p->fmode) continue;
        size_t flen = (size_t)p->nb * ((size_t)p->fbits / 8);
        bpad(&out);
        uint64_t boff = out.len - hdr_len;
        bput(&out, p->fbuf, flen);
        bu32(&extrecs, i);
        bu8(&extrecs, 6);
        bu8(&extrecs, 1);                                /* flags: bit 0 = optional */
        bu16(&extrecs, 0);
        bu32(&extrecs, (uint32_t)(p->fmode | (p->fmode == 2 ? FPROBES << 8 : 0)));
        bu32(&extrecs, 0xFFFFFFFFu);
        bu32(&extrecs, (uint32_t)p->fbits);              /* count: bits per block */
        bu64(&extrecs, boff);
        bu64(&extrecs, flen);
        bu32(&extrecs, (uint32_t)crc32(0, p->fbuf, (uInt)flen));
        bu32(&extrecs, (uint32_t)flen);
        bu32(&extrecs, 0);
        nfilt++;
    }
    for (uint32_t i = 0; i < ncols; i++) {              /* value counts: optional records of kind 8 (rows per dictionary value, in dictionary order) */
        PC *p = &x.pc[i];
        if (p->mode != 1 || !p->cnt) continue;
        int w8 = nrows > 0xFFFFFFFFull;
        bpad(&out);
        uint64_t boff = out.len - hdr_len, start = out.len;
        for (uint64_t j = 0; j < p->nu; j++) { if (w8) bu64(&out, p->cnt[j]); else bu32(&out, (uint32_t)p->cnt[j]); }
        uint64_t blen = out.len - start;
        bu32(&extrecs, i);
        bu8(&extrecs, 8);
        bu8(&extrecs, 1);
        bu16(&extrecs, 0);
        bu32(&extrecs, w8 ? 8u : 4u);                    /* param: bytes per count */
        bu32(&extrecs, 0xFFFFFFFFu);
        bu32(&extrecs, (uint32_t)p->nu);                 /* count: dictionary entries */
        bu64(&extrecs, boff);
        bu64(&extrecs, blen);
        bu32(&extrecs, (uint32_t)crc32(0, out.b + start, (uInt)blen));
        bu32(&extrecs, (uint32_t)blen);
        bu32(&extrecs, 0);
        nfilt++;
    }
    for (uint32_t i = 0; i < ncols; i++) {              /* upper-level zone maps: optional records of kind 10 (min and max over groups of UG_G blocks) */
        PC *p = &x.pc[i];
        if (p->mode == 2 || p->nb < UG_MIN) continue;
        int fl = p->mode == 0 && p->kind == 'f';
        uint32_t ng = (uint32_t)((p->nb + UG_G - 1) / UG_G);
        bpad(&out);
        uint64_t boff = out.len - hdr_len, start = out.len;
        for (int hi = 0; hi < 2; hi++)
            for (uint32_t g = 0; g < ng; g++) {
                uint64_t b0 = (uint64_t)g * UG_G, b1 = b0 + UG_G < p->nb ? b0 + UG_G : p->nb;
                Z64 z = hi ? p->blk[b0].zmax : p->blk[b0].zmin;
                for (uint64_t b = b0 + 1; b < b1; b++) {
                    Z64 y = hi ? p->blk[b].zmax : p->blk[b].zmin;
                    if (fl ? (hi ? y.d > z.d : y.d < z.d) : (hi ? y.i > z.i : y.i < z.i)) z = y;
                }
                bu64(&out, fl ? 0 : (uint64_t)z.i);
                if (fl) memcpy(out.b + out.len - 8, &z.d, 8);
            }
        uint64_t blen = out.len - start;
        bu32(&extrecs, i);
        bu8(&extrecs, 10);
        bu8(&extrecs, 1);
        bu16(&extrecs, 0);
        bu32(&extrecs, UG_G);                            /* param: blocks per group */
        bu32(&extrecs, 0xFFFFFFFFu);
        bu32(&extrecs, ng);                              /* count: groups */
        bu64(&extrecs, boff);
        bu64(&extrecs, blen);
        bu32(&extrecs, (uint32_t)crc32(0, out.b + start, (uInt)blen));
        bu32(&extrecs, (uint32_t)blen);
        bu32(&extrecs, 0);
        nfilt++;
    }
    for (uint32_t i = 0; i < ncols; i++) {              /* histograms: optional records of kind 11 (first key, last key, HB counts) */
        PC *p = &x.pc[i];
        if (!p->hist_ok || !p->hc) continue;
        int w8 = nrows > 0xFFFFFFFFull;
        bpad(&out);
        uint64_t boff = out.len - hdr_len, start = out.len;
        bu64(&out, p->hk0);
        bu64(&out, p->hk1);
        for (int j = 0; j < HB; j++) { if (w8) bu64(&out, p->hc[j]); else bu32(&out, (uint32_t)p->hc[j]); }
        uint64_t blen = out.len - start;
        bu32(&extrecs, i);
        bu8(&extrecs, 11);
        bu8(&extrecs, 1);
        bu16(&extrecs, 0);
        bu32(&extrecs, w8 ? 8u : 4u);                    /* param: bytes per count */
        bu32(&extrecs, 0xFFFFFFFFu);
        bu32(&extrecs, HB);                              /* count: buckets */
        bu64(&extrecs, boff);
        bu64(&extrecs, blen);
        bu32(&extrecs, (uint32_t)crc32(0, out.b + start, (uInt)blen));
        bu32(&extrecs, (uint32_t)blen);
        bu32(&extrecs, 0);
        nfilt++;
    }
    for (uint32_t i = 0; i < ncols; i++) {              /* sorted columns: optional records of kind 7 without a blob */
        if (!x.pc[i].sorted) continue;
        bu32(&extrecs, i);
        bu8(&extrecs, 7);
        bu8(&extrecs, 1);
        bu16(&extrecs, 0);
        bu32(&extrecs, 0);
        bu32(&extrecs, 0xFFFFFFFFu);
        bu32(&extrecs, 0);
        bu64(&extrecs, 0);
        bu64(&extrecs, 0);
        bu32(&extrecs, 0);
        bu32(&extrecs, 0);
        bu32(&extrecs, 0);
        nfilt++;
    }
    bpad(&out);
    uint64_t data_end = out.len;

    /* master table */
    Buf mrecs = {0}, marr = {0};
    size_t *long_pos = calloc(ncols, sizeof(size_t));
    uint64_t *long_arr = calloc(ncols, 8);
    uint32_t nlong = 0;
    if (!long_pos || !long_arr) { werr(err, errlen, "out of memory"); goto done_master; }
    for (uint32_t i = 0; i < ncols; i++) {
        PC *p = &x.pc[i];
        int has_l0 = p->mode != 2, has_d = p->mode != 0;
        uint64_t nb = has_l0 ? p->nb : 0, nd = has_d ? p->ndb : 0;
        int is_long = nb > 1 || nd > 1;
        uint32_t maxsz = 0;
        for (uint64_t b = 0; b < nb; b++) if (p->blk[b].len > maxsz) maxsz = p->blk[b].len;
        for (uint64_t b = 0; b < nd; b++) if (p->dblk[b].len > maxsz) maxsz = p->dblk[b].len;
        int sw = maxsz <= 65535 ? 2 : 4;
        unsigned flags = (is_long ? 1u : 0) | (is_long && has_l0 ? 2u : 0) | (is_long && has_d ? 4u : 0) | 16u;
        uint32_t s_crc = (has_l0 && !is_long) ? p->blk[0].crc : 0, d_crc = (has_d && !is_long) ? p->dblk[0].crc : 0;
        Cfg dc = has_d ? p->dcfg : (Cfg){P_PLAIN, 0, 0};
        bu8(&mrecs, flags);
        bu8(&mrecs, (unsigned)cols[i].dtype);
        bu8(&mrecs, (unsigned)itemws[i]);
        bu8(&mrecs, (unsigned)sw);
        bu32(&mrecs, has_l0 ? (uint32_t)((l0_off[i] - hdr_len) >> 3) : 0);
        bu32(&mrecs, has_l0 ? (uint32_t)l0_len[i] : 0);
        bu32(&mrecs, has_d ? (uint32_t)((d_off[i] - hdr_len) >> 3) : 0);
        bu32(&mrecs, has_d ? (uint32_t)d_len[i] : 0);
        bu32(&mrecs, has_d ? (uint32_t)p->nu : 0);
        bu32(&mrecs, s_crc);
        bu32(&mrecs, d_crc);
        bu32(&mrecs, 0);
        bu8(&mrecs, (unsigned)((dc.bss ? F_BSS : 0) | dc.pack));
        bu8(&mrecs, (unsigned)dc.bits);
        bu16(&mrecs, 0);
        if (is_long) {
            uint64_t arr_off = marr.len;
            int fl = kind_of(cols[i].dtype) == 'f';
            int raw_zone = has_l0 && p->mode == 0;
            if (has_l0) {
                for (uint64_t b = 0; b < nb; b++) bw(&marr, p->blk[b].len, sw);
                bpad(&marr);
                for (uint64_t b = 0; b < nb; b++) bu32(&marr, p->blk[b].crc);
                bpad(&marr);
                for (int pass = 0; pass < 2; pass++) {
                    for (uint64_t b = 0; b < nb; b++) {
                        Z64 z = pass ? p->blk[b].zmax : p->blk[b].zmin;
                        if (fl && raw_zone) bput(&marr, &z.d, 8); else bput(&marr, &z.i, 8);
                    }
                    bpad(&marr);
                }
            }
            if (has_d) {
                for (uint64_t b = 0; b < nd; b++) bw(&marr, p->dblk[b].len, sw);
                bpad(&marr);
                for (uint64_t b = 0; b < nd; b++) bu32(&marr, p->dblk[b].crc);
                bpad(&marr);
                for (uint64_t b = 0; b < nd; b++) {
                    Z64 z = p->dblk[b].zmin;
                    if (fl) bput(&marr, &z.d, 8); else bput(&marr, &z.i, 8);
                }
                bpad(&marr);
            }
            long_pos[nlong] = mrecs.len;
            long_arr[nlong++] = arr_off;
            bu32(&mrecs, (uint32_t)nb);
            bu32(&mrecs, 0);                                 /* arrays_off, patched below */
            for (int k = 0; k < 3; k++) bu32(&mrecs, 0);
            bu8(&mrecs, 0);
            bu8(&mrecs, 0);
            bu16(&mrecs, 0);
            for (int k = 0; k < 3; k++) bu32(&mrecs, 0);
            bu32(&mrecs, (uint32_t)nd);
        }
    }
    {
        size_t base = 16 + mrecs.len;
        for (uint32_t k = 0; k < nlong; k++) {
            uint32_t v = (uint32_t)(base + long_arr[k]);
            memcpy(mrecs.b + long_pos[k] + 4, &v, 4);
        }
        bput(&master, "MLKP", 4);
        bu32(&master, ncols);
        bu32(&master, 0);
        bu32(&master, 0);
        bput(&master, mrecs.b, mrecs.len);
        bput(&master, marr.b, marr.len);
        if (next + nfilt) {
            bpad(&master);
            uint32_t ml = (uint32_t)master.len;
            memcpy(master.b + 8, &ml, 4);
            bput(&master, "XTBL", 4);
            bu32(&master, next + nfilt);
            bput(&master, extrecs.b, extrecs.len);
        }
    }
    if (out.fail || master.fail) { werr(err, errlen, "out of memory"); goto done_master; }
    bput(&out, master.b, master.len);
    bpad(&out);
    {
        uint64_t file_sz = out.len + 72, master_off = data_end;
        Buf foot = {0};
        bput(&foot, "VCLF", 4);
        bu16(&foot, 3);
        bu16(&foot, 0);
        bu64(&foot, file_sz);
        bu64(&foot, hdr_len);
        bu64(&foot, hdr_len);
        bu64(&foot, data_end);
        bu64(&foot, master_off);
        bu64(&foot, master.len);
        bu32(&foot, (uint32_t)crc32(0, master.b, (uInt)master.len));
        bu32(&foot, (uint32_t)crc32(0, foot.b, (uInt)foot.len));
        bput(&foot, "FLCVFCLV", 8);
        bput(&out, foot.b, foot.len);
        free(foot.b);
        /* header: magic, flags, sizes, SHA-256 of (body + SHA-256 of the master table), then that body */
        size_t body_room = hdr_len - 56;
        uint8_t *sb = calloc(body_room, 1);
        if (!sb || out.fail) { free(sb); werr(err, errlen, "out of memory"); goto done_master; }
        memcpy(sb, body.b, body.len);
        v9_sha256(master.b, master.len, sb + body.len);
        uint8_t dg[32];
        v9_sha256(sb, body_room, dg);
        memcpy(out.b, "VCL9", 4);
        out.b[4] = 0; out.b[5] = 0x30; out.b[6] = 0; out.b[7] = 0;
        memcpy(out.b + 8, &file_sz, 8);
        uint64_t hl = hdr_len;
        memcpy(out.b + 16, &hl, 8);
        memcpy(out.b + 24, dg, 32);
        memcpy(out.b + 56, sb, body_room);
        free(sb);
        LAP("assemble");
        f = fopen(path, "wb");
        if (!f || fwrite(out.b, 1, out.len, f) != out.len || fclose(f)) {
            werr(err, errlen, "cannot write %s", path);
            f = NULL;
            goto done_master;
        }
        f = NULL;
        LAP("write");
        if (file_size) *file_size = out.len;
        rc = 0;
    }
done_master:
    free(mrecs.b); free(marr.b); free(extrecs.b); free(long_pos); free(long_arr);
    free(l0_off); free(l0_len); free(d_off); free(d_len); free(encb); free(itemws); free(body.b);
done:
    if (f) fclose(f);
    free(out.b);
    free(master.b);
    free(arrays.b);
    free(recs.b);
    for (uint32_t i = 0; i < ncols; i++) {
        PC *p = &x.pc[i];
        if (p->blk) drop_filter_material(p);
        free(p->fbuf);
        for (uint64_t b = 0; b < p->nb && p->blk; b++) free(p->blk[b].buf);
        for (uint64_t b = 0; b < p->ndb && p->dblk; b++) free(p->dblk[b].buf);
        free(p->blk); free(p->dblk); free(p->u); free(p->sample); free(p->cnt); free(p->hc);
    }
    free(tasks);
    free(x.pc);
    return rc;
}

/* ======================================================================================================================================
 * Logical layer
 * ==================================================================================================================================== */
#include <math.h>

#define TEXT_LIMIT (1u << 23)
#define K_PLAIN_ 0
#define K_DATETIME_ 2
#define K_SCALED_ 3
#define K_BOOL_ 4
#define K_PERM_ 5
#define MAX_SCALE_ 6
#define FIRST_N 100000

typedef struct {
    const V9TCol *in;
    int fail;
    char msg[200];
    uint8_t *vmask;          /* validity bytes (1 = valid) when the column has nulls, else NULL */
    uint8_t *u8; int64_t *uoff;   /* text from UCS4: UTF-8 copy */
    const uint8_t *tbytes; const int64_t *toff;   /* the text source in Arrow form */
    uint32_t *tid;           /* text: rank of every row's string in the sorted table */
    uint8_t *blob; uint64_t bloblen; uint32_t tcount;
    uint8_t *data; int shared; uint64_t maplen; char *mpath; int pdt; int ekind, eparam;   /* shared: data points into the caller's buffer */
    uint8_t *vcol;           /* physical validity column or NULL */
    int owns_data;
} LC;

typedef struct { LC *lc; const char *path; uint32_t ncols; uint64_t n; const V9TOpts *opt; uint32_t threads; int scale_level; const uint32_t *ord; int failed; } TCtx;

static void lc_fail(LC *l, const char *fmt, ...) {
    if (l->fail) return;
    l->fail = 1;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(l->msg, sizeof l->msg, fmt, ap);
    va_end(ap);
}

/* fixed-width UCS-4 (zero padded) -> Arrow-style offsets + UTF-8 bytes; -1 on an invalid code point or out of memory */
static int ucs4_utf8(const void *data, uint64_t n, uint64_t wd, int64_t **off_out, uint8_t **u8_out) {
    const uint32_t *u = data;
    int64_t *off = malloc((n + 1) * 8);
    uint8_t *u8 = malloc(n * wd * 4 + 1);
    if (!off || !u8) { free(off); free(u8); return -1; }
    uint64_t o = 0;
    for (uint64_t i = 0; i < n; i++) {
        off[i] = (int64_t)o;
        uint64_t len = wd;
        while (len && u[i * wd + len - 1] == 0) len--;
        for (uint64_t k = 0; k < len; k++) {
            uint32_t cp = u[i * wd + k];
            if (cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000)) { free(off); free(u8); return -1; }
            if (cp < 0x80) u8[o++] = (uint8_t)cp;
            else if (cp < 0x800) { u8[o++] = (uint8_t)(0xC0 | cp >> 6); u8[o++] = (uint8_t)(0x80 | (cp & 63)); }
            else if (cp < 0x10000) { u8[o++] = (uint8_t)(0xE0 | cp >> 12); u8[o++] = (uint8_t)(0x80 | ((cp >> 6) & 63)); u8[o++] = (uint8_t)(0x80 | (cp & 63)); }
            else { u8[o++] = (uint8_t)(0xF0 | cp >> 18); u8[o++] = (uint8_t)(0x80 | ((cp >> 12) & 63)); u8[o++] = (uint8_t)(0x80 | ((cp >> 6) & 63)); u8[o++] = (uint8_t)(0x80 | (cp & 63)); }
        }
    }
    off[n] = (int64_t)o;
    *off_out = off; *u8_out = u8;
    return 0;
}

/* ---- prepare: validity bytes, UCS4 -> UTF-8 */
static void prep_task(void *vctx, size_t ci, Worker *w) {
    (void)w;
    TCtx *x = vctx;
    LC *l = &x->lc[ci];
    const V9TCol *c = l->in;
    uint64_t n = x->n;
    if (c->kind != V9T_DATETIME && (c->valid || c->valid_bits)) {
        uint64_t bad = 0;
        if (c->valid) { for (uint64_t i = 0; i < n; i++) bad += c->valid[i] == 0; }
        else { for (uint64_t i = 0; i < n; i++) bad += !((c->valid_bits[i >> 3] >> (i & 7)) & 1); }
        if (bad) {
            l->vmask = malloc(n);
            if (!l->vmask) { lc_fail(l, "out of memory"); return; }
            if (c->valid) for (uint64_t i = 0; i < n; i++) l->vmask[i] = c->valid[i] != 0;
            else for (uint64_t i = 0; i < n; i++) l->vmask[i] = (c->valid_bits[i >> 3] >> (i & 7)) & 1;
        }
    }
    if (c->kind == V9T_TEXT_ARROW) { l->tbytes = c->text; l->toff = c->offsets; }
    else if (c->kind == V9T_TEXT_UCS4) {
        if (ucs4_utf8(c->data, n, c->width, &l->uoff, &l->u8)) { lc_fail(l, "text column: string is not valid Unicode (or out of memory)"); return; }
        l->tbytes = l->u8; l->toff = l->uoff;
    }
}

/* ---- text: string table and ids */
typedef struct { const uint8_t *p; uint32_t len; uint64_t h; } SRef;
typedef struct { SRef *refs; uint32_t nref, cap; uint32_t *slots; uint64_t mask; int oom; } LTab;

static uint64_t hash_bytes(const uint8_t *p, size_t n) {
    uint64_t h = 0x9E3779B97F4A7C15ull ^ (uint64_t)n;
    while (n >= 8) { uint64_t w; memcpy(&w, p, 8); h = (h ^ w) * 0xff51afd7ed558ccdull; h ^= h >> 32; p += 8; n -= 8; }
    if (n) { uint64_t w = 0; memcpy(&w, p, n); h = (h ^ w) * 0xc4ceb9fe1a85ec53ull; h ^= h >> 29; }
    return h ^ (h >> 31);
}

static int ltab_init(LTab *t, uint64_t expect) {
    memset(t, 0, sizeof *t);
    uint64_t sz = 1024;
    while (sz < expect * 2) sz <<= 1;
    t->slots = calloc(sz, 4);
    t->cap = 256;
    t->refs = malloc(t->cap * sizeof(SRef));
    t->mask = sz - 1;
    return t->slots && t->refs ? 0 : -1;
}
static void ltab_free(LTab *t) { free(t->slots); free(t->refs); }

static int ltab_grow(LTab *t) {
    uint64_t sz = (t->mask + 1) * 2;
    uint32_t *ns = calloc(sz, 4);
    if (!ns) return -1;
    for (uint32_t i = 0; i < t->nref; i++) {
        uint64_t s = t->refs[i].h & (sz - 1);
        while (ns[s]) s = (s + 1) & (sz - 1);
        ns[s] = i + 1;
    }
    free(t->slots);
    t->slots = ns;
    t->mask = sz - 1;
    return 0;
}

static int64_t ltab_add(LTab *t, const uint8_t *p, uint32_t len, uint64_t h) {
    uint64_t s = h & t->mask;
    for (;;) {
        uint32_t v = t->slots[s];
        if (!v) break;
        SRef *r = &t->refs[v - 1];
        if (r->h == h && r->len == len && memcmp(r->p, p, len) == 0) return (int64_t)v - 1;
        s = (s + 1) & t->mask;
    }
    if (t->nref == t->cap) {
        SRef *nr = realloc(t->refs, (size_t)t->cap * 2 * sizeof(SRef));
        if (!nr) return -1;
        t->refs = nr;
        t->cap *= 2;
    }
    t->refs[t->nref] = (SRef){p, len, h};
    t->slots[s] = ++t->nref;
    if ((uint64_t)t->nref * 2 > t->mask && ltab_grow(t)) return -1;
    return (int64_t)t->nref - 1;
}

typedef struct { uint64_t pre; const uint8_t *p; uint32_t len, gid; } SK;
static int sk_cmp(const void *a, const void *b) {
    const SK *x = a, *y = b;
    if (x->pre != y->pre) return x->pre < y->pre ? -1 : 1;
    size_t m = x->len < y->len ? x->len : y->len;
    int d = memcmp(x->p, y->p, m);
    if (d) return d;
    return x->len < y->len ? -1 : x->len > y->len;
}

typedef struct { LC *l; uint64_t n; uint32_t T; LTab *tabs; uint32_t *lid; SK *sk, *tmp; uint64_t D; uint32_t **l2g; uint32_t *rank; int fail; } TJob;

static void text_local(void *vj, size_t t, Worker *w) {
    (void)w;
    TJob *j = vj;
    LC *l = j->l;
    uint64_t lo = j->n * t / j->T, hi = j->n * (t + 1) / j->T;
    LTab *tab = &j->tabs[t];
    if (ltab_init(tab, 1024)) { j->fail = 1; return; }
    for (uint64_t i = lo; i < hi; i++) {
        if (l->vmask && !l->vmask[i]) { j->lid[i] = 0; continue; }
        const uint8_t *p = l->tbytes + l->toff[i];
        uint32_t len = (uint32_t)(l->toff[i + 1] - l->toff[i]);
        int64_t id = ltab_add(tab, p, len, hash_bytes(p, len));
        if (id < 0) { j->fail = 1; return; }
        j->lid[i] = (uint32_t)id;
    }
}

static void text_sortrun(void *vj, size_t t, Worker *w) {
    (void)w;
    TJob *j = vj;
    uint64_t lo = j->D * t / j->T, hi = j->D * (t + 1) / j->T;
    qsort(j->sk + lo, hi - lo, sizeof(SK), sk_cmp);
}

static void merge_pair(const SK *a, uint64_t na, const SK *b, uint64_t nb, SK *o) {
    uint64_t i = 0, k = 0, m = 0;
    while (i < na && k < nb) o[m++] = sk_cmp(&a[i], &b[k]) <= 0 ? a[i++] : b[k++];
    while (i < na) o[m++] = a[i++];
    while (k < nb) o[m++] = b[k++];
}

typedef struct { SK *src, *dst; uint64_t *cut; uint32_t runs; } MJob;
static void text_merge(void *vj, size_t p, Worker *w) {
    (void)w;
    MJob *m = vj;
    uint64_t a0 = m->cut[2 * p], a1 = m->cut[2 * p + 1];
    uint64_t b1 = 2 * p + 2 <= m->runs ? m->cut[2 * p + 2] : a1;
    if (2 * p + 1 >= m->runs) { memcpy(m->dst + a0, m->src + a0, (a1 - a0) * sizeof(SK)); return; }
    merge_pair(m->src + a0, a1 - a0, m->src + a1, b1 - a1, m->dst + a0);
}

static void text_ids(void *vj, size_t t, Worker *w) {
    (void)w;
    TJob *j = vj;
    LC *l = j->l;
    uint64_t lo = j->n * t / j->T, hi = j->n * (t + 1) / j->T;
    for (uint64_t i = lo; i < hi; i++) l->tid[i] = (l->vmask && !l->vmask[i]) ? 0 : j->rank[j->l2g[t][j->lid[i]]];
}

static void text_build(TCtx *x, LC *l) {
    uint64_t n = x->n;
    uint32_t T = x->threads;
    if (n < 100000) T = 1;
    TJob j;
    memset(&j, 0, sizeof j);
    j.l = l; j.n = n; j.T = T;
    int failed = 0;
    j.tabs = calloc(T, sizeof(LTab));
    j.lid = malloc(n * 4 + 4);
    l->tid = malloc(n * 4 + 4);
    j.l2g = calloc(T, sizeof(uint32_t *));
    LTab G;
    memset(&G, 0, sizeof G);
    int gin = 0;
    uint64_t *cut = NULL;
    if (!j.tabs || !j.lid || !l->tid || !j.l2g) { lc_fail(l, "out of memory"); goto done; }
    par_for(T, T, -1, text_local, &j, &failed);
    if (failed || j.fail) { lc_fail(l, "out of memory"); goto done; }
    if (ltab_init(&G, 1024)) { lc_fail(l, "out of memory"); goto done; }
    gin = 1;
    if (l->vmask && ltab_add(&G, (const uint8_t *)"", 0, hash_bytes((const uint8_t *)"", 0)) < 0) { lc_fail(l, "out of memory"); goto done; }   /* nulls are stored as the empty string, like the Python writer */
    for (uint32_t t = 0; t < T; t++) {
        j.l2g[t] = malloc((j.tabs[t].nref + 1) * 4);
        if (!j.l2g[t]) { lc_fail(l, "out of memory"); goto done; }
        for (uint32_t r = 0; r < j.tabs[t].nref; r++) {
            SRef *s = &j.tabs[t].refs[r];
            int64_t id = ltab_add(&G, s->p, s->len, s->h);
            if (id < 0) { lc_fail(l, "out of memory"); goto done; }
            j.l2g[t][r] = (uint32_t)id;
        }
        if (G.nref > TEXT_LIMIT) { lc_fail(l, "more than %u distinct strings are not supported", TEXT_LIMIT); goto done; }
    }
    uint64_t D = G.nref;
    j.D = D;
    j.sk = malloc((D + 1) * sizeof(SK));
    j.tmp = malloc((D + 1) * sizeof(SK));
    j.rank = malloc((D + 1) * 4);
    if (!j.sk || !j.tmp || !j.rank) { lc_fail(l, "out of memory"); goto done; }
    for (uint64_t g = 0; g < D; g++) {
        SRef *s = &G.refs[g];
        uint64_t pre = 0;
        uint8_t b[8] = {0};
        memcpy(b, s->p, s->len < 8 ? s->len : 8);
        for (int k = 0; k < 8; k++) pre = pre << 8 | b[k];
        j.sk[g] = (SK){pre, s->p, s->len, (uint32_t)g};
    }
    /* sort: T runs in parallel, then pairwise merges */
    uint32_t R = D < 20000 ? 1 : T;
    j.T = R;
    par_for(R, R, -1, text_sortrun, &j, &failed);
    cut = malloc((R + 2) * sizeof *cut);
    if (!cut) { lc_fail(l, "out of memory"); goto done; }
    for (uint32_t t = 0; t <= R; t++) cut[t] = D * t / R;
    uint32_t runs = R;
    SK *src = j.sk, *dst = j.tmp;
    while (runs > 1) {
        MJob m = {src, dst, cut, runs};
        par_for((runs + 1) / 2, T, -1, text_merge, &m, &failed);
        uint32_t nr = (runs + 1) / 2;
        for (uint32_t t = 0; t <= nr; t++) cut[t] = cut[2 * t > runs ? runs : 2 * t];
        runs = nr;
        SK *t2 = src; src = dst; dst = t2;
    }
    uint64_t total = 0;
    for (uint64_t g = 0; g < D; g++) { j.rank[src[g].gid] = (uint32_t)g; total += src[g].len; }
    if (total >= (1ull << 32) - 8) { lc_fail(l, "string table of %llu bytes is not supported", (unsigned long long)total); goto done; }
    if (D == 0) {
        l->tcount = 1; l->bloblen = 8;
        l->blob = calloc(8, 1);
    } else {
        l->tcount = (uint32_t)D;
        l->bloblen = 4 * (D + 1) + total;
        l->blob = malloc(l->bloblen);
        if (l->blob) {
            uint8_t *body = l->blob + 4 * (D + 1);
            uint32_t o = 0;
            for (uint64_t g = 0; g < D; g++) {
                memcpy(l->blob + 4 * g, &o, 4);
                memcpy(body + o, src[g].p, src[g].len);
                o += src[g].len;
            }
            memcpy(l->blob + 4 * D, &o, 4);
        }
    }
    if (!l->blob) { lc_fail(l, "out of memory"); goto done; }
    j.T = T;
    par_for(T, T, -1, text_ids, &j, &failed);
done:
    if (j.tabs) for (uint32_t t = 0; t < T; t++) ltab_free(&j.tabs[t]);
    if (j.l2g) for (uint32_t t = 0; t < T; t++) free(j.l2g[t]);
    if (gin) ltab_free(&G);
    free(j.tabs); free(j.lid); free(j.l2g); free(j.sk); free(j.tmp); free(j.rank); free(cut);
}

/* ---- row order (clustering): stable, nulls last, NaN / NaT last like NumPy */
static uint64_t order_key(const LC *l, uint64_t i) {
    const V9TCol *c = l->in;
    if (c->kind == V9T_TEXT_ARROW || c->kind == V9T_TEXT_UCS4) return l->tid[i];
    if (c->kind == V9T_BOOL) return ((const uint8_t *)c->data)[i];
    if (c->kind == V9T_DATETIME) { int64_t v = ((const int64_t *)c->data)[i]; return v == INT64_MIN ? ~0ull : (uint64_t)v ^ (1ull << 63); }
    const uint8_t *p = (const uint8_t *)c->data + i * (uint64_t)ISZ[c->dtype];
    char kd = kind_of(c->dtype);
    if (kd == 'f') {
        double d;
        d = ldf_(c->dtype, p);
        if (d != d) return ~0ull;
        if (d == 0) d = 0.0;
        uint64_t b;
        memcpy(&b, &d, 8);
        return (b >> 63) ? ~b : (b | (1ull << 63));
    }
    if (kd == 'i') { int64_t v; to_i64(c->dtype, p, 1, &v); return (uint64_t)v ^ (1ull << 63); }
    uint64_t v = 0;
    memcpy(&v, p, (size_t)ISZ[c->dtype]);
    return v;
}

static int make_order(const LC *l, uint64_t n, uint32_t **ordp) {
    uint32_t *row = malloc(n * 4 + 4), *rt = malloc(n * 4 + 4), *nul = malloc(n * 4 + 4);
    uint64_t *key = malloc(n * 8 + 8), *kt = malloc(n * 8 + 8);
    int rc = -1;
    if (!row || !rt || !nul || !key || !kt) goto out;
    uint64_t nv = 0, nn = 0;
    for (uint64_t i = 0; i < n; i++) {
        if (l->vmask && !l->vmask[i]) { nul[nn++] = (uint32_t)i; continue; }
        row[nv] = (uint32_t)i;
        key[nv++] = order_key(l, i);
    }
    uint64_t *ka = key, *kb = kt;
    uint32_t *ra = row, *rb = rt;
    for (int pass = 0; pass < 8; pass++) {
        uint64_t cnt[256] = {0};
        int sh = pass * 8;
        for (uint64_t i = 0; i < nv; i++) cnt[(ka[i] >> sh) & 255]++;
        int skip = 0;
        for (int b = 0; b < 256; b++) if (cnt[b] == nv) skip = 1;
        if (skip) continue;
        uint64_t pos = 0;
        for (int b = 0; b < 256; b++) { uint64_t c = cnt[b]; cnt[b] = pos; pos += c; }
        for (uint64_t i = 0; i < nv; i++) { uint64_t d = cnt[(ka[i] >> sh) & 255]++; kb[d] = ka[i]; rb[d] = ra[i]; }
        uint64_t *tk = ka; ka = kb; kb = tk;
        uint32_t *tr = ra; ra = rb; rb = tr;
    }
    uint32_t *o = malloc(n * 4 + 4);
    if (!o) goto out;
    memcpy(o, ra, nv * 4);
    memcpy(o + nv, nul, nn * 4);
    *ordp = o;
    rc = 0;
out:
    free(row); free(rt); free(nul); free(key); free(kt);
    return rc;
}

/* ---- physical columns: gather in cluster order, forward fill under nulls, scaled doubles */
static void gather(uint8_t *dst, const uint8_t *src, const uint32_t *ord, uint64_t n, int isz) {
    if (!ord) { memcpy(dst, src, n * (uint64_t)isz); return; }
    switch (isz) {
    case 1: for (uint64_t i = 0; i < n; i++) dst[i] = src[ord[i]]; break;
    case 2: for (uint64_t i = 0; i < n; i++) memcpy(dst + 2 * i, src + 2 * (uint64_t)ord[i], 2); break;
    case 4: for (uint64_t i = 0; i < n; i++) memcpy(dst + 4 * i, src + 4 * (uint64_t)ord[i], 4); break;
    default: for (uint64_t i = 0; i < n; i++) memcpy(dst + 8 * i, src + 8 * (uint64_t)ord[i], 8); break;
    }
}

static void ffill(uint8_t *data, const uint8_t *valid, uint64_t n, int isz) {
    uint64_t f = 0;
    while (f < n && !valid[f]) f++;
    if (f == n) { for (uint64_t i = 1; i < n; i++) memcpy(data + i * (uint64_t)isz, data, (size_t)isz); return; }
    for (uint64_t i = 0; i < f; i++) memcpy(data + i * (uint64_t)isz, data + f * (uint64_t)isz, (size_t)isz);
    for (uint64_t i = f + 1; i < n; i++) if (!valid[i]) memcpy(data + i * (uint64_t)isz, data + (i - 1) * (uint64_t)isz, (size_t)isz);
}

static const double P10[MAX_SCALE_ + 1] = {1, 10, 100, 1000, 10000, 100000, 1000000};

/* smallest k with every value exactly m / 10^k, m an integer below 2^52; -1 when there is none */
static int exact_scale(const double *a, uint64_t n) {
    for (uint64_t i = 0; i < n; i++) if (!isfinite(a[i])) return -1;
    for (int k = 0; k <= MAX_SCALE_; k++) {
        int ok = 1;
        for (uint64_t i = 0; i < n && ok; i++) {
            double m = rint(a[i] * P10[k]);
            if (fabs(m) >= 4503599627370496.0) return -1;
            double back = (double)(int64_t)m / P10[k];
            uint64_t x, y;
            memcpy(&x, &back, 8);
            memcpy(&y, &a[i], 8);
            ok = x == y;
        }
        if (ok) return k;
    }
    return -1;
}

/* does the integer form compress smaller than the doubles (the first FIRST_N rows decide, as in the Python writer) */
static int scaled_smaller(Worker *w, const double *a, uint64_t n, int k, int level, int *res) {
    uint64_t m = n < FIRST_N ? n : FIRST_N;
    int64_t *q = malloc(m * 8 + 8);
    if (!q) return -1;
    int64_t mn = INT64_MAX, mx = INT64_MIN;
    uint64_t zmax = 0;
    for (uint64_t i = 0; i < m; i++) {
        q[i] = (int64_t)rint(a[i] * P10[k]);
        if (q[i] < mn) mn = q[i];
        if (q[i] > mx) mx = q[i];
        int64_t d = q[i] - (i ? q[i - 1] : q[0]);
        uint64_t z = ((uint64_t)d << 1) ^ (uint64_t)(d >> 63);
        if (z > zmax) zmax = z;
    }
    int bits = (int)bitlen((uint64_t)mx - (uint64_t)mn);
    if (bits < 1) bits = 1;
    int zb = (int)bitlen(zmax);
    if (zb < 1) zb = 1;
    Cfg ks[8], ba, bb;
    int64_t sa, sb;
    int nk = build_kinds(10, V9W_BSS | V9W_DELTA | V9W_BITS, 0, 0, 0, 1, ks);
    int rc = pick(w, 10, (const uint8_t *)a, m, ks, nk, level, &ba, &sa);
    if (!rc) {
        nk = build_kinds(4, V9W_BSS | V9W_DELTA | V9W_BITS, bits, zb, 0, 1, ks);
        rc = pick(w, 4, (const uint8_t *)q, m, ks, nk, level, &bb, &sb);
    }
    free(q);
    if (rc) return -1;
    *res = sb < sa;
    return 0;
}

static void phys_task_inner(void *vctx, size_t ci, Worker *w) {
    TCtx *x = vctx;
    LC *l = &x->lc[ci];
    if (l->fail) return;
    const V9TCol *c = l->in;
    uint64_t n = x->n;
    const uint32_t *ord = x->ord;
    int isz;
    l->ekind = K_PLAIN_;
    switch (c->kind) {
    case V9T_TEXT_ARROW: case V9T_TEXT_UCS4: {
        l->ekind = K_TEXT_;
        l->pdt = l->tcount <= 256 ? 5 : l->tcount <= 65536 ? 6 : 7;
        isz = ISZ[l->pdt];
        l->data = malloc(n * (uint64_t)isz + 8);
        if (!l->data) { lc_fail(l, "out of memory"); return; }
        for (uint64_t i = 0; i < n; i++) {
            uint32_t id = l->tid[ord ? ord[i] : i];
            if (isz == 1) l->data[i] = (uint8_t)id; else if (isz == 2) { uint16_t v = (uint16_t)id; memcpy(l->data + 2 * i, &v, 2); } else memcpy(l->data + 4 * i, &id, 4);
        }
        break;
    }
    case V9T_DATETIME:
        l->ekind = K_DATETIME_; l->eparam = c->unit; l->pdt = 4; isz = 8;
        if (!ord) { l->data = (uint8_t *)(uintptr_t)c->data; l->shared = 1; return; }
        l->data = malloc(n * 8 + 8);
        if (!l->data) { lc_fail(l, "out of memory"); return; }
        gather(l->data, c->data, ord, n, 8);
        return;
    case V9T_BOOL:
        l->ekind = K_BOOL_; l->pdt = 5; isz = 1;
        l->data = malloc(n + 8);
        if (!l->data) { lc_fail(l, "out of memory"); return; }
        gather(l->data, c->data, ord, n, 1);
        for (uint64_t i = 0; i < n; i++) l->data[i] = l->data[i] != 0;
        break;
    default:
        l->pdt = c->dtype; isz = ISZ[c->dtype];
        if (!ord && !l->vmask && c->dtype != 10) { l->data = (uint8_t *)(uintptr_t)c->data; l->shared = 1; return; }     /* nothing to change: no copy */
        l->data = malloc(n * (uint64_t)isz + 8);
        if (!l->data) { lc_fail(l, "out of memory"); return; }
        gather(l->data, c->data, ord, n, isz);
        break;
    }
    if (l->vmask) {
        l->vcol = malloc(n + 8);
        if (!l->vcol) { lc_fail(l, "out of memory"); return; }
        if (ord) for (uint64_t i = 0; i < n; i++) l->vcol[i] = l->vmask[ord[i]]; else memcpy(l->vcol, l->vmask, n);
        ffill(l->data, l->vcol, n, isz);
    }
    if (c->kind == V9T_NUM && c->dtype == 10 && n) {
        const double *a = (const double *)(const void *)l->data;
        int k = exact_scale(a, n);
        int smaller = 0;
        if (k >= 0 && x->scale_level >= 0 && scaled_smaller(w, a, n, k, x->scale_level, &smaller)) { lc_fail(l, "scaling decision failed"); return; }
        if (k >= 0 && smaller) {
            int64_t *m = malloc(n * 8 + 8);
            if (!m) { lc_fail(l, "out of memory"); return; }
            for (uint64_t i = 0; i < n; i++) m[i] = (int64_t)rint(a[i] * P10[k]);
            free(l->data);
            l->data = (uint8_t *)m;
            l->pdt = 4; l->ekind = K_SCALED_; l->eparam = k;
        }
    }
}

/* With opt->spill_above set, a physical column of at least that many bytes is written to a file next to the output and mapped back, so a table
 * larger than memory can be reordered (clustering) or converted one column at a time; the working memory of the stage is bounded by the gate. */
static void phys_task(void *vctx, size_t ci, Worker *w) {
    TCtx *x = vctx;
    LC *l = &x->lc[ci];
    uint64_t lim = x->opt->spill_above;
    uint64_t est = x->n * 8;
    if (lim && est >= lim) mem_acquire(est * 2);
    phys_task_inner(vctx, ci, w);
    if (lim && est >= lim) mem_release(est * 2);
    if (!lim || l->fail || !l->data || l->shared) return;
    uint64_t bytes = x->n * (uint64_t)ISZ[l->pdt];
    if (bytes < lim) return;
    char path[1300];
    snprintf(path, sizeof path, "%s.phys%d.%zu", x->path, (int)getpid(), ci);
    FILE *f = fopen(path, "w+b");
    if (!f) { lc_fail(l, "cannot create a spill file next to the output"); return; }
    l->mpath = strdup(path);
    if (fwrite(l->data, 1, bytes, f) != bytes || fflush(f)) { fclose(f); lc_fail(l, "spill write failed (disk full?)"); return; }
    void *m = mmap(NULL, bytes, PROT_READ, MAP_SHARED, fileno(f), 0);
    fclose(f);
    if (m == MAP_FAILED) { lc_fail(l, "cannot map a spill file"); return; }
    free(l->data);
    l->data = m; l->maplen = bytes; l->shared = 1;
}

int v9t_write(const char *path, const V9TCol *cols, uint32_t ncols, uint64_t nrows, const V9TOpts *opt, uint64_t *file_size, char *err, size_t errlen) {
    if (!ncols || !nrows) return werr(err, errlen, "empty table");
    if (nrows >= (1ull << 32)) return werr(err, errlen, "too many rows (4294967296 or more)");
    int zero = opt->w.level < 0;
    if (!v9z_have_compress()) return werr(err, errlen, "libzstd could not be loaded");
    uint32_t threads = opt->w.threads;
    if (!threads) { long c = sysconf(_SC_NPROCESSORS_ONLN); threads = c < 1 ? 1 : (uint32_t)c; }
    if (threads > 64) threads = 64;
    for (uint32_t k = 0; k < opt->w.nxf; k++) {                           /* virtual columns need a source of the right kind */
        const V9WXform *X = &opt->w.xf[k];
        const V9TCol *s = NULL;
        for (uint32_t i = 0; i < ncols; i++) if (cols[i].name_len == X->src_len && memcmp(cols[i].name, X->src, X->src_len) == 0) s = &cols[i];
        int text = X->op == V9X_LENGTH || X->op == V9X_BYTES;
        int ok = s && (text ? (s->kind == V9T_TEXT_ARROW || s->kind == V9T_TEXT_UCS4) : X->op == V9X_BUCKET ? (s->kind == V9T_NUM && s->dtype >= 1 && s->dtype <= 7 && !s->scale1) : s->kind == V9T_DATETIME);
        if (!ok) return werr(err, errlen, "virtual column %.*s: its source must be %s", (int)X->name_len, X->name, text ? "a text column" : X->op == V9X_BUCKET ? "an integer column" : "a datetime column");
    }
    for (uint32_t i = 0; i < ncols; i++) {
        const V9TCol *c = &cols[i];
        if (!c->name_len || c->name_len > 65000) return werr(err, errlen, "bad column name");
        if (c->name[0] == 0 && !(c->name_len > 7 && memcmp(c->name, "\0merge:", 7) == 0 && c->kind == V9T_NUM && c->dtype == 8)) return werr(err, errlen, "bad column name");   /* only a merged-key column (SPEC section 17) may start with NUL */
        if (c->kind == V9T_NUM && (c->dtype < 1 || c->dtype > 11 || (c->scale1 && c->dtype != 4))) return werr(err, errlen, "%.*s: unsupported dtype", (int)c->name_len, c->name);
        if (c->kind == V9T_DATETIME && (c->unit < 0 || c->unit > 9)) return werr(err, errlen, "%.*s: unsupported datetime unit", (int)c->name_len, c->name);
        if ((c->kind == V9T_TEXT_ARROW && (!c->offsets || !c->text)) || (c->kind == V9T_TEXT_UCS4 && !c->width) || (!c->data && c->kind != V9T_TEXT_ARROW))
            return werr(err, errlen, "%.*s: missing data", (int)c->name_len, c->name);
        if (c->kind < V9T_NUM || c->kind > V9T_TEXT_UCS4) return werr(err, errlen, "%.*s: unsupported column kind", (int)c->name_len, c->name);
    }
    if (opt->cluster_col >= (int)ncols) return werr(err, errlen, "cluster column out of range");
    TCtx x;
    memset(&x, 0, sizeof x);
    x.lc = calloc(ncols, sizeof(LC));
    x.ncols = ncols; x.n = nrows; x.opt = opt; x.threads = threads; x.path = path;
    x.scale_level = zero ? opt->scale_level : opt->w.level;
    int rc = -1, failed = 0;
    uint32_t *ord = NULL;
    V9WCol *pc = NULL;
    V9WExt *pe = NULL;
    char **names = NULL;
    uint32_t perm_n = 0;
    if (!x.lc) return werr(err, errlen, "out of memory");
    for (uint32_t i = 0; i < ncols; i++) x.lc[i].in = &cols[i];
    int trace = getenv("VCOL_WTRACE") != NULL;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
#define TLAP(name) do { clock_gettime(CLOCK_MONOTONIC, &t1); if (trace) fprintf(stderr, "  [table ] %-8s %7.3f s\n", name, (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9); t0 = t1; } while (0)
#define CHECK_LC() do { for (uint32_t q = 0; q < ncols; q++) if (x.lc[q].fail) { werr(err, errlen, "%.*s: %s", (int)cols[q].name_len, cols[q].name, x.lc[q].msg); goto done; } if (failed) { werr(err, errlen, "out of memory"); goto done; } } while (0)
    par_for(ncols, threads, -1, prep_task, &x, &failed);
    CHECK_LC();
    TLAP("prepare");
    for (uint32_t i = 0; i < ncols; i++) {
        if (cols[i].kind != V9T_TEXT_ARROW && cols[i].kind != V9T_TEXT_UCS4) continue;
        text_build(&x, &x.lc[i]);
        CHECK_LC();
    }
    TLAP("text");
    if (opt->cluster_col >= 0 && make_order(&x.lc[opt->cluster_col], nrows, &ord)) { werr(err, errlen, "out of memory"); goto done; }
    x.ord = ord;
    TLAP("order");
    par_for(ncols, threads, x.scale_level, phys_task, &x, &failed);
    CHECK_LC();
    TLAP("physical");
    /* hand the physical columns to the writer */
    uint32_t npc = 0, nex = 0;
    for (uint32_t i = 0; i < ncols; i++) npc += 1 + (x.lc[i].vcol != NULL);
    if (ord) npc++;
    pc = calloc(npc, sizeof *pc);
    pe = calloc(ncols + 2, sizeof *pe);
    names = calloc(ncols + 1, sizeof *names);
    if (!pc || !pe || !names) { werr(err, errlen, "out of memory"); goto done; }
    uint32_t k = 0;
    for (uint32_t i = 0; i < ncols; i++) {
        LC *l = &x.lc[i];
        uint32_t vi = NO_COL;
        if (l->vcol) {
            names[i] = malloc(cols[i].name_len + 8);
            if (!names[i]) { werr(err, errlen, "out of memory"); goto done; }
            memcpy(names[i], "\x00valid:", 7);
            memcpy(names[i] + 7, cols[i].name, cols[i].name_len);
            pc[k++] = (V9WCol){names[i], cols[i].name_len + 7, 5, l->vcol};
            vi = k - 1;
        }
        pc[k++] = (V9WCol){cols[i].name, cols[i].name_len, l->pdt, l->data, (cols[i].kind == V9T_NUM && l->ekind == K_PLAIN_ && cols[i].dtype == 4) ? cols[i].scale1 : 0};
        if (l->ekind != K_PLAIN_ || vi != NO_COL)
            pe[nex++] = (V9WExt){k - 1, (uint32_t)l->ekind, l->eparam, vi, l->ekind == K_TEXT_ ? l->tcount : 0, l->ekind == K_TEXT_ ? l->blob : NULL,
                                 l->ekind == K_TEXT_ ? l->bloblen : 0, l->ekind == K_TEXT_ && !opt->raw_text && !zero};
    }
    if (ord) {
        pc[k++] = (V9WCol){"\x00perm", 5, 7, ord};
        pe[nex++] = (V9WExt){k - 1, K_PERM_, 0, NO_COL, 0, NULL, 0, 0};
        pe[nex++] = (V9WExt){k - 1, 9, 0, NO_COL, 0, (const uint8_t *)cols[opt->cluster_col].name, cols[opt->cluster_col].name_len, 0, 1};     /* the clustering key's name (optional kind 9) */
        perm_n = 1;
    }
    (void)perm_n;
    rc = v9w_write(path, pc, k, nrows, pe, nex, &opt->w, file_size, err, errlen);
done:
    for (uint32_t i = 0; i < ncols; i++) {
        LC *l = &x.lc[i];
        free(l->vmask); free(l->u8); free(l->uoff); free(l->tid); free(l->blob); free(l->vcol);
        if (l->maplen) { munmap(l->data, l->maplen); unlink(l->mpath); } else if (!l->shared) free(l->data);
        free(l->mpath);
        if (names) free(names[i]);
    }
    free(names); free(pc); free(pe); free(ord); free(x.lc);
    return rc;
}

/* ---- spill-backed writer: for tables larger than memory. Chunks are appended to files next to the output (numbers and flags as they are, text as
 * rebased Arrow offsets + UTF-8 bytes, nulls as validity bytes); v9s_finish maps the files and runs v9t_write on them, so the operating system
 * pages the input in and out instead of the process holding it. */
typedef struct {
    char *name; uint32_t name_len;
    int kind, dtype, unit, has_valid, scale1;
    FILE *fd, *fv, *fo, *ft;                 /* data, validity bytes, text offsets, text bytes */
    char pd[1200], pv[1200], po[1200], pt[1200];
    uint64_t tbase;                          /* text bytes written so far */
} SCol;

struct V9Spill {
    char *path; V9TOpts opt; uint32_t ncols, cap; SCol *c; uint64_t nrows;
};

static void scol_close(SCol *s, int remove_files) {
    FILE **f[4] = {&s->fd, &s->fv, &s->fo, &s->ft};
    char *p[4] = {s->pd, s->pv, s->po, s->pt};
    for (int i = 0; i < 4; i++) {
        if (*f[i]) { fclose(*f[i]); *f[i] = NULL; }
        if (remove_files && p[i][0]) unlink(p[i]);
    }
    free(s->name); s->name = NULL;
}

V9Spill *v9s_open(const char *path, const V9TOpts *opt) {
    V9Spill *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->path = strdup(path);
    s->opt = *opt;
    if (!s->path) { free(s); return NULL; }
    return s;
}

void v9s_abort(V9Spill *s) {
    if (!s) return;
    for (uint32_t i = 0; i < s->ncols; i++) scol_close(&s->c[i], 1);
    free(s->c); free(s->path); free(s);
}

static int spill_open(V9Spill *s, SCol *c, uint32_t idx, const V9TCol *in, char *err, size_t errlen) {
    c->name = malloc(in->name_len + 1);
    if (!c->name) return werr(err, errlen, "out of memory");
    memcpy(c->name, in->name, in->name_len); c->name[in->name_len] = 0; c->name_len = in->name_len;
    c->kind = (in->kind == V9T_TEXT_UCS4) ? V9T_TEXT_ARROW : in->kind;
    c->dtype = in->dtype; c->unit = in->unit; c->scale1 = in->scale1;
    int text = c->kind == V9T_TEXT_ARROW;
    snprintf(c->pd, sizeof c->pd, "%s.spill%d.%u.d", s->path, (int)getpid(), idx);
    snprintf(c->pv, sizeof c->pv, "%s.spill%d.%u.v", s->path, (int)getpid(), idx);
    snprintf(c->po, sizeof c->po, "%s.spill%d.%u.o", s->path, (int)getpid(), idx);
    snprintf(c->pt, sizeof c->pt, "%s.spill%d.%u.t", s->path, (int)getpid(), idx);
    if (!text) c->fd = fopen(c->pd, "w+b"); else { c->fo = fopen(c->po, "w+b"); c->ft = fopen(c->pt, "w+b"); }
    if ((!text && !c->fd) || (text && (!c->fo || !c->ft))) return werr(err, errlen, "cannot create a spill file next to %s", s->path);
    return 0;
}

static int put_valid(SCol *c, const V9TCol *in, uint64_t n, uint64_t before, char *err, size_t errlen) {
    if (in->kind == V9T_DATETIME) return 0;                     /* NaT is the null */
    if (!in->valid && !in->valid_bits && !c->has_valid) return 0;
    if (!c->fv) {
        c->fv = fopen(c->pv, "w+b");
        if (!c->fv) return werr(err, errlen, "cannot create a spill file");
    }
    uint8_t buf[1 << 16];
    if (!c->has_valid) {                                         /* earlier chunks had no nulls: all valid */
        memset(buf, 1, sizeof buf);
        for (uint64_t d = before; d; ) { size_t k = d < sizeof buf ? (size_t)d : sizeof buf; if (fwrite(buf, 1, k, c->fv) != k) return werr(err, errlen, "spill write failed"); d -= k; }
        c->has_valid = 1;
    }
    for (uint64_t i = 0; i < n; ) {
        size_t k = n - i < sizeof buf ? (size_t)(n - i) : sizeof buf;
        if (in->valid) for (size_t j = 0; j < k; j++) buf[j] = in->valid[i + j] != 0;
        else if (in->valid_bits) for (size_t j = 0; j < k; j++) buf[j] = (in->valid_bits[(i + j) >> 3] >> ((i + j) & 7)) & 1;
        else memset(buf, 1, k);
        if (fwrite(buf, 1, k, c->fv) != k) return werr(err, errlen, "spill write failed");
        i += k;
    }
    return 0;
}

int v9s_push(V9Spill *s, const V9TCol *cols, uint32_t ncols, uint64_t nrows, char *err, size_t errlen) {
    if (!nrows) return 0;
    if (!s->ncols) {
        s->c = calloc(ncols ? ncols : 1, sizeof *s->c);
        if (!s->c) return werr(err, errlen, "out of memory");
        s->cap = ncols;
        for (uint32_t i = 0; i < ncols; i++) {
            s->ncols = i + 1;
            if (spill_open(s, &s->c[i], i, &cols[i], err, errlen)) return -1;
        }
    } else if (ncols != s->ncols) return werr(err, errlen, "every chunk must have the same columns");
    for (uint32_t i = 0; i < ncols; i++) {
        SCol *c = NULL;
        for (uint32_t j = 0; j < s->ncols; j++) if (s->c[j].name_len == cols[i].name_len && !memcmp(s->c[j].name, cols[i].name, cols[i].name_len)) { c = &s->c[j]; break; }
        if (!c) return werr(err, errlen, "chunk has a column the first chunk did not have: %.*s", (int)cols[i].name_len, cols[i].name);
        const V9TCol *in = &cols[i];
        int k = in->kind == V9T_TEXT_UCS4 ? V9T_TEXT_ARROW : in->kind;
        if (k != c->kind || (k == V9T_NUM && (in->dtype != c->dtype || in->scale1 != c->scale1)) || (k == V9T_DATETIME && in->unit != c->unit))
            return werr(err, errlen, "column %s changes type between chunks", c->name);
        if (put_valid(c, in, nrows, s->nrows, err, errlen)) return -1;
        if (k == V9T_TEXT_ARROW) {
            const int64_t *off = in->offsets; const uint8_t *tx = in->text;
            int64_t *o2 = NULL; uint8_t *u8 = NULL;
            if (in->kind == V9T_TEXT_UCS4) {
                if (ucs4_utf8(in->data, nrows, in->width, &o2, &u8)) return werr(err, errlen, "column %s: string is not valid Unicode", c->name);
                off = o2; tx = u8;
            }
            int64_t o0 = off[0];
            uint64_t len = (uint64_t)(off[nrows] - o0);
            uint64_t base = c->tbase;
            int bad = 0;
            for (uint64_t r = 0; r < nrows && !bad; ) {
                int64_t buf[8192];
                size_t m = nrows - r < 8192 ? (size_t)(nrows - r) : 8192;
                for (size_t j = 0; j < m; j++) buf[j] = (int64_t)base + (off[r + j] - o0);
                if (fwrite(buf, 8, m, c->fo) != m) bad = 1;
                r += m;
            }
            if (!bad && len && fwrite(tx + o0, 1, len, c->ft) != len) bad = 1;
            free(o2); free(u8);
            if (bad) return werr(err, errlen, "spill write failed (disk full?)");
            c->tbase += len;
        } else {
            size_t isz = k == V9T_NUM ? (size_t)ISZ[in->dtype] : k == V9T_DATETIME ? 8 : 1;
            if (fwrite(in->data, isz, nrows, c->fd) != nrows) return werr(err, errlen, "spill write failed (disk full?)");
        }
    }
    s->nrows += nrows;
    return 0;
}

static const void *spill_map(FILE *f, uint64_t bytes, uint64_t *mlen, char *err, size_t errlen) {
    static const uint64_t zero[2];
    *mlen = 0;
    if (!f || !bytes) return zero;
    if (fflush(f)) { werr(err, errlen, "spill write failed"); return NULL; }
    void *p = mmap(NULL, bytes, PROT_READ, MAP_SHARED, fileno(f), 0);
    if (p == MAP_FAILED) { werr(err, errlen, "cannot map a spill file"); return NULL; }
    *mlen = bytes;
    return p;
}

int v9s_finish(V9Spill *s, uint64_t *file_size, char *err, size_t errlen) {
    int rc = -1;
    uint32_t nc = s->ncols;
    if (!nc || !s->nrows) { werr(err, errlen, "empty table"); v9s_abort(s); return -1; }
    V9TCol *tc = calloc(nc, sizeof *tc);
    void **map = calloc(4 * (size_t)nc, sizeof *map);
    uint64_t *mlen = calloc(4 * (size_t)nc, 8);
    if (!tc || !map || !mlen) { werr(err, errlen, "out of memory"); goto done; }
    for (uint32_t i = 0; i < nc; i++) {
        SCol *c = &s->c[i];
        V9TCol *t = &tc[i];
        t->name = c->name; t->name_len = c->name_len; t->kind = c->kind; t->dtype = c->dtype; t->unit = c->unit; t->scale1 = c->scale1;
        uint64_t n = s->nrows;
        if (c->kind == V9T_TEXT_ARROW) {
            int64_t last = (int64_t)c->tbase;
            if (fwrite(&last, 8, 1, c->fo) != 1) { werr(err, errlen, "spill write failed"); goto done; }
            if (!(t->offsets = spill_map(c->fo, (n + 1) * 8, &mlen[4 * i + 1], err, errlen))) goto done;
            map[4 * i + 1] = mlen[4 * i + 1] ? (void *)t->offsets : NULL;
            if (!(t->text = spill_map(c->ft, c->tbase, &mlen[4 * i + 2], err, errlen))) goto done;
            map[4 * i + 2] = mlen[4 * i + 2] ? (void *)t->text : NULL;
        } else {
            uint64_t isz = c->kind == V9T_NUM ? (uint64_t)ISZ[c->dtype] : c->kind == V9T_DATETIME ? 8 : 1;
            if (!(t->data = spill_map(c->fd, n * isz, &mlen[4 * i], err, errlen))) goto done;
            map[4 * i] = mlen[4 * i] ? (void *)t->data : NULL;
        }
        if (c->has_valid) {
            if (!(t->valid = spill_map(c->fv, n, &mlen[4 * i + 3], err, errlen))) goto done;
            map[4 * i + 3] = mlen[4 * i + 3] ? (void *)t->valid : NULL;
        }
    }
    if (!s->opt.spill_above) { const char *e = getenv("VCOL_SPILL_MB"); long mb = e ? atol(e) : 0; s->opt.spill_above = (uint64_t)(mb > 0 ? mb : 256) << 20; }
    rc = v9t_write(s->path, tc, nc, s->nrows, &s->opt, file_size, err, errlen);
done:
    for (uint32_t i = 0; map && i < 4 * nc; i++) if (map[i]) munmap(map[i], mlen[i]);
    free(tc); free(map); free(mlen);
    v9s_abort(s);
    return rc;
}

/* ---- Python objects -> Arrow text buffers. `items` is the data of a NumPy object array (an array of PyObject pointers) or of a list. The CPython functions
 * are passed in as pointers (stable ABI), so this library has no build-time or link-time dependence on Python; the caller holds the GIL.
 * valid (n bytes) is written: 1 = str, 0 = None (or not selected by `keep`). Returns 0, or 1 when an item is neither None nor str (the caller then falls
 * back), or -1 on out of memory. *offsets and *text are malloc'ed (v9_free). */

int v9p_strings(void *const *items, uint64_t n, void *none, V9PyUtf8Fn as_utf8, void (*err_clear)(void), const uint8_t *keep, uint8_t *valid,
                int64_t **offsets, uint8_t **text, uint64_t *nvalid) {
    const char **ptr = malloc((n + 1) * sizeof *ptr);
    int64_t *len = malloc((n + 1) * 8), *off = malloc((n + 1) * 8);
    if (!ptr || !len || !off) { free(ptr); free(len); free(off); return -1; }
    uint64_t total = 0, nv = 0;
    for (uint64_t i = 0; i < n; i++) {
        void *o = items[i];
        ptr[i] = NULL; len[i] = 0; valid[i] = 0;
        if (o == none || (keep && !keep[i])) continue;
        int64_t sz = 0;
        const char *s = as_utf8(o, &sz);
        if (!s) { err_clear(); free(ptr); free(len); free(off); return 1; }
        ptr[i] = s; len[i] = sz; valid[i] = 1; total += (uint64_t)sz; nv++;
    }
    uint8_t *buf = malloc(total + 8);
    if (!buf) { free(ptr); free(len); free(off); return -1; }
    uint64_t o = 0;
    for (uint64_t i = 0; i < n; i++) {
        off[i] = (int64_t)o;
        if (len[i]) { memcpy(buf + o, ptr[i], (size_t)len[i]); o += (uint64_t)len[i]; }
    }
    off[n] = (int64_t)o;
    free(ptr); free(len);
    *offsets = off; *text = buf; *nvalid = nv;
    return 0;
}

/* Python numbers (int / float / bool / None) -> a NumPy-compatible buffer. Exact types are recognised by the address of their type object, read from the
 * object header (ob_type is the second pointer of a PyObject; the caller must not use this on a free-threaded build, where the header differs).
 * kind: 1 = every item bool -> bytes, 2 = ints (and bools) -> int64, 3 = any float -> float64. valid: 1 = not None / selected by keep.
 * Returns 0, 1 (some item is of another type, or an int does not fit an int64: the caller falls back), -1 out of memory. *data is malloc'ed. */
int v9p_numbers(void *const *items, uint64_t n, void *none, void *t_bool, void *t_int, void *t_float, V9PyLongFn as_long, V9PyFloatFn as_float,
                void (*err_clear)(void), const uint8_t *keep, uint8_t *valid, int *kind, void **data, uint64_t *nvalid) {
    if (sizeof(void *) != 8) return 1;
    int64_t *iv = malloc((n + 1) * 8);
    double *dv = malloc((n + 1) * 8);
    if (!iv || !dv) { free(iv); free(dv); return -1; }
    int any_float = 0, any_int = 0, any_bool = 0;
    uint64_t nv = 0;
    for (uint64_t i = 0; i < n; i++) {
        void *o = items[i];
        iv[i] = 0; dv[i] = 0; valid[i] = 0;
        if (o == none || (keep && !keep[i])) continue;
        void *ty = *(void *const *)((const char *)o + sizeof(void *));
        if (ty == t_bool || ty == t_int) {
            int ovf = 0;
            long long v = as_long(o, &ovf);
            if (ovf) { err_clear(); free(iv); free(dv); return 1; }
            iv[i] = v; dv[i] = (double)v;
            if (ty == t_bool) any_bool = 1; else any_int = 1;
        } else if (ty == t_float) {
            double v = as_float(o);
            iv[i] = 0; dv[i] = v; any_float = 1;
        } else { free(iv); free(dv); return 1; }
        valid[i] = 1; nv++;
    }
    *nvalid = nv;
    if (any_float) {
        *kind = 3; *data = dv; free(iv);
    } else if (any_bool && !any_int) {
        uint8_t *b = malloc(n + 8);
        if (!b) { free(iv); free(dv); return -1; }
        for (uint64_t i = 0; i < n; i++) b[i] = (uint8_t)(iv[i] != 0);
        *kind = 1; *data = b; free(iv); free(dv);
    } else { *kind = 2; *data = iv; free(dv); }
    return 0;
}
