/* Compound layout (footer version 4). See vcol9v4.h. All integers little endian. */
#include <fcntl.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "v9os.h"
#include "vcol9v4.h"
int v9_all_raw(const V9File *f);
#include "codecs/gs_rvq.h"
#include "codecs/gs_rvq_t.h"

#ifdef FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION
#define SUMS_OFF 1       /* fuzz builds only: let mutated bytes reach the parsers */
#else
#define SUMS_OFF 0
#endif

int v9z_decompress(uint8_t *dst, size_t rawlen, const uint8_t *src, size_t blen);

#define FOOT 72
#define TABLES 211u                              /* offset of CTB4 in the header */
#define MAX_HDR (64u << 20)
#define MAX_META (256u << 20)
#define MAX_NAME 65535u
#define MAX_ITEM (1u << 30)
#define MAX_ROW_BYTES (256u << 20)
#define MAX_LABELS 65536u
#define BLK 65536u
#define DEC_PREFIX 0xC0004000u

static int fail(char *err, size_t n, const char *fmt, ...) {
    if (err && n) { va_list a; va_start(a, fmt); vsnprintf(err, n, fmt, a); va_end(a); }
    return -1;
}
#define FAIL(...) do { fail(err, errlen, __VA_ARGS__); goto fail; } while (0)

static uint16_t r16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }
static uint32_t r32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t r64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static uint64_t rn(const uint8_t *p, unsigned n) { uint64_t v = 0; for (unsigned k = 0; k < n; k++) v |= (uint64_t)p[k] << (8 * k); return v; }
static uint64_t up(uint64_t n, uint64_t a) { return (n + a - 1) / a * a; }
static int inr(uint64_t off, uint64_t n, uint64_t total) { return off <= total && n <= total - off; }
static uint32_t crc_of(const uint8_t *p, uint64_t n) {
    uint32_t c = (uint32_t)crc32(0, NULL, 0);
    while (n) { uint32_t k = n > (1u << 30) ? (1u << 30) : (uint32_t)n; c = (uint32_t)crc32(c, p, k); p += k; n -= k; }
    return c;
}

static uint64_t xx_rot(uint64_t x, int r) { return (x << r) | (x >> (64 - r)); }
static uint64_t xx_round(uint64_t a, uint64_t v) { return xx_rot(a + v * 0xC2B2AE3D27D4EB4Full, 31) * 0x9E3779B185EBCA87ull; }
static uint64_t xxh64(const uint8_t *p, uint64_t n) {
    const uint64_t P1 = 0x9E3779B185EBCA87ull, P2 = 0xC2B2AE3D27D4EB4Full, P3 = 0x165667B19E3779F9ull, P4 = 0x85EBCA77C2B2AE63ull, P5 = 0x27D4EB2F165667C5ull;
    const uint8_t *e = p + n;
    uint64_t h;
    if (n >= 32) {
        uint64_t v1 = P1 + P2, v2 = P2, v3 = 0, v4 = 0 - P1;
        for (; e - p >= 32; p += 32) { v1 = xx_round(v1, r64(p)); v2 = xx_round(v2, r64(p + 8)); v3 = xx_round(v3, r64(p + 16)); v4 = xx_round(v4, r64(p + 24)); }
        h = xx_rot(v1, 1) + xx_rot(v2, 7) + xx_rot(v3, 12) + xx_rot(v4, 18);
        h = (h ^ xx_round(0, v1)) * P1 + P4; h = (h ^ xx_round(0, v2)) * P1 + P4;
        h = (h ^ xx_round(0, v3)) * P1 + P4; h = (h ^ xx_round(0, v4)) * P1 + P4;
    } else h = P5;
    h += n;
    for (; e - p >= 8; p += 8) h = xx_rot(h ^ xx_round(0, r64(p)), 27) * P1 + P4;
    if (e - p >= 4) { h = xx_rot(h ^ (uint64_t)r32(p) * P1, 23) * P2 + P3; p += 4; }
    for (; p < e; p++) h = xx_rot(h ^ *p * P5, 11) * P1;
    h ^= h >> 33; h *= P2; h ^= h >> 29; h *= P3;
    return h ^ (h >> 32);
}

static uint32_t elem_size(uint32_t e) {
    switch (e) {
    case 0x40: case 0x50: return 1;
    case 0x41: case 0x51: case 0x61: return 2;
    case 0x42: case 0x52: case 0x62: return 4;
    case 0x43: case 0x53: case 0x63: return 8;
    }
    return 0;
}
static int elem_ok(uint32_t type, uint32_t e) {
    switch (type) {
    case V4D_IMAGE: return e == 0x50 || e == 0x51;
    case V4D_VIDEO: return e == 0x50;
    case V4D_AUDIO: return e == 0x41 || e == 0x42 || e == 0x62;
    case V4D_VECTOR: return e == 0x61 || e == 0x62 || e == 0x63 || e == 0x40 || e == 0x50;
    case V4D_MATRIX: case V4D_TENSOR: return elem_size(e) != 0;
    }
    return 0;
}
static int rank_ok(uint32_t type, uint32_t rank) {
    switch (type) {
    case V4D_VECTOR: return rank == 1;
    case V4D_MATRIX: return rank == 2;
    case V4D_IMAGE: return rank == 2 || rank == 3;
    case V4D_VIDEO: return rank == 4;
    case V4D_AUDIO: return rank == 1 || rank == 2;
    case V4D_TENSOR: return rank >= 1 && rank <= 8;
    }
    return 0;
}
static int files_ok(uint32_t type) { return type == V4D_IMAGE || type == V4D_VIDEO || type == V4D_AUDIO || type == V4D_JSON || type == V4D_YAML; }
static int is_e(uint32_t d) { return d >= 0xE1 && d <= 0xEC; }   /* the 0xE_ types of this reader */
static int dtype_known(uint32_t d) {
    return (d >= 0x40 && d <= 0x43) || (d >= 0x50 && d <= 0x53) || (d >= 0x61 && d <= 0x63) || d == 0x30 || (d >= 0x70 && d <= 0x72) || d == 0x90 ||
           (d >= DEC_PREFIX && d <= DEC_PREFIX + 18) || is_e(d);
}
/* Widening: 0xTV -> 0xT00V (2 bytes) -> 0xT000000V (4) -> zero extension (8). Returns 0 for a code that is not canonical. */
static uint32_t widen_get(const uint8_t *p, unsigned w) {
    uint64_t v = rn(p, w);
    if (w == 1) return (uint32_t)v;
    if (w == 2) return (v & 0x0FF0) == 0 ? (uint32_t)(((v >> 12) << 4) | (v & 15)) : 0;
    if (w == 8 && (v >> 32)) return 0;
    uint32_t x = (uint32_t)v;
    if (x >= DEC_PREFIX && x <= DEC_PREFIX + 18) return x;
    return (x & 0x0FFFFFF0u) == 0 ? (((x >> 28) << 4) | (x & 15)) : 0;
}

static int utf8_ok(const uint8_t *s, uint64_t n) {
    uint64_t i = 0;
    while (i < n) {
        uint32_t c = s[i], cp, mn; unsigned k;
        if (c < 0x80) { i++; continue; }
        if ((c & 0xE0) == 0xC0) { k = 1; cp = c & 31; mn = 0x80; }
        else if ((c & 0xF0) == 0xE0) { k = 2; cp = c & 15; mn = 0x800; }
        else if ((c & 0xF8) == 0xF0) { k = 3; cp = c & 7; mn = 0x10000; }
        else return 0;
        if (n - i <= k) return 0;
        for (unsigned j = 1; j <= k; j++) { if ((s[i + j] & 0xC0) != 0x80) return 0; cp = (cp << 6) | (s[i + j] & 63); }
        if (cp < mn || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return 0;
        i += k + 1;
    }
    return 1;
}

/* label table: 'CLB4' | lw | nlw | pad 16 | rows (label, name_length, name) | 'clb4'. Fills the count and the largest label. */
static int labels_check(const uint8_t *b, uint64_t n, uint32_t *count, uint32_t *lw_out, uint64_t *maxlab, char *err, size_t errlen) {
    const uint8_t **names = NULL; uint32_t *lens = NULL;
    if (n < 12 || memcmp(b, "CLB4", 4) || memcmp(b + n - 4, "clb4", 4)) FAIL("bad label table markers");
    unsigned lw = b[4], nlw = b[5];
    if ((lw != 1 && lw != 2) || (nlw != 1 && nlw != 2 && nlw != 4) || b[6] || b[7]) FAIL("bad label table header");
    uint64_t o = 8, end = n - 4, last = 0; uint32_t k = 0, cap = 0;
    while (o < end) {
        if (k >= MAX_LABELS || end - o < lw + nlw) FAIL("label table overrun");
        uint64_t lab = rn(b + o, lw), ln = rn(b + o + lw, nlw);
        o += lw + nlw;
        if (ln == 0 || ln > end - o || !utf8_ok(b + o, ln)) FAIL("bad label name");
        if (k && lab <= last) FAIL("labels are not strictly increasing");
        if (k == cap) {
            cap = cap ? cap * 2 : 64;
            const uint8_t **a = (const uint8_t **)realloc(names, cap * sizeof *a); if (a) names = a;
            uint32_t *c = (uint32_t *)realloc(lens, cap * sizeof *c); if (c) lens = c;
            if (!a || !c) FAIL("out of memory");
        }
        names[k] = b + o; lens[k] = (uint32_t)ln; last = lab; k++; o += ln;
    }
    if (!k) FAIL("empty label table");
    {   /* names unique: an open-addressing set */
        uint32_t m = 2; while (m < 2 * k) m *= 2;
        uint32_t *set = (uint32_t *)calloc(m, 4);
        if (!set) FAIL("out of memory");
        for (uint32_t i = 0; i < k; i++) {
            uint64_t h = xxh64(names[i], lens[i]) & (m - 1);
            while (set[h]) {
                uint32_t j = set[h] - 1;
                if (lens[j] == lens[i] && !memcmp(names[j], names[i], lens[i])) { free(set); FAIL("duplicate label name"); }
                h = (h + 1) & (m - 1);
            }
            set[h] = i + 1;
        }
        free(set);
    }
    free(names); free(lens);
    *count = k; *lw_out = lw; *maxlab = last;
    return 0;
fail:
    free(names); free(lens);
    return -1;
}

/* ---- codecs (representation B) ---- */
static int gs_dtype(uint32_t e) {                             /* element code -> dtype of the tensor codec */
    switch (e) {
    case 0x61: return 0; case 0x62: return 2; case 0x63: return 3; case 0x40: return 4; case 0x41: return 5; case 0x42: return 6;
    case 0x43: return 7; case 0x50: return 8; case 0x51: return 9; case 0x52: return 10; case 0x53: return 11;
    }
    return -1;
}
static double elem_at(uint32_t e, const uint8_t *p, uint64_t i) {
    switch (e) {
    case 0x62: { float f; memcpy(&f, p + 4 * i, 4); return f; }
    case 0x63: { double d; memcpy(&d, p + 8 * i, 8); return d; }
    case 0x61: { uint16_t h = r16(p + 2 * i); int ex = (h >> 10) & 31, m = h & 1023; double v = ex == 0 ? ldexp(m, -24) : ex == 31 ? (m ? NAN : INFINITY) : ldexp(1024 + m, ex - 25); return h & 0x8000 ? -v : v; }
    }
    unsigned w = elem_size(e); uint64_t u = rn(p + i * w, w);
    if (e <= 0x43) { if (w < 8 && (u >> (8 * w - 1))) u |= ~0ull << (8 * w); return (double)(int64_t)u; }
    return (double)u;
}
/* rmse and largest absolute difference; values that differ and are not finite count as infinite error */
static void error_of(uint32_t e, const uint8_t *a, const uint8_t *b, uint64_t n, double *sum, double *mx) {
    unsigned w = elem_size(e);
    for (uint64_t i = 0; i < n; i++) {
        if (!memcmp(a + i * w, b + i * w, w)) continue;
        double d = fabs(elem_at(e, a, i) - elem_at(e, b, i));
        if (!(d <= 1e308)) d = INFINITY;
        *sum += d * d;
        if (d > *mx) *mx = d;
    }
}
/* the tensor archive of `data`, shape [n, row shape]; lossy archives that miss the target are encoded again bit exact */
static int enc_tensor(const uint8_t *data, uint64_t n, const V4WCol *c, int level, uint8_t **out, size_t *out_len, int *lossless, double *mse, double *mx) {
    uint64_t shape[9], items = n, isz = elem_size(c->elem);
    shape[0] = n;
    for (uint32_t k = 0; k < c->rank; k++) { shape[k + 1] = c->shape[k]; items *= c->shape[k]; }
    int dt = gs_dtype(c->elem);
    *lossless = !c->lossy;
    for (;;) {
        GSRVTConfig cfg;
        gsrvt_default_config(&cfg, (uint8_t)dt, (uint8_t)(c->rank + 1), shape);
        cfg.lossless_mode = *lossless != 0;
        cfg.tau_stop = *lossless ? 0.0f : (float)c->max_rmse;
        if (level > 0) cfg.zstd_level = (uint8_t)(level > 19 ? 19 : level);
        if (gsrvt_write_memory(data, items * isz, 1, (uint8_t)dt, (uint8_t)(c->rank + 1), shape, &cfg, NULL, out, out_len) != GSRVT_OK) return -1;
        uint8_t *back = (uint8_t *)malloc(items * isz);
        GSRVTReader *r = NULL;
        int ok = back && gsrvt_open_memory(*out, *out_len, &r) == GSRVT_OK && gsrvt_read_step(r, 0, back, items * isz) == GSRVT_OK;
        double sum = 0; *mx = 0;
        if (ok) error_of(c->elem, data, back, items, &sum, mx);
        if (r) gsrvt_close(r);
        free(back);
        if (!ok) { free(*out); *out = NULL; return -1; }
        *mse = sum / (double)items;
        if (*lossless ? sum == 0 : sqrt(*mse) <= c->max_rmse) return 0;
        free(*out); *out = NULL;
        if (*lossless) return -1;
        *lossless = 1;
    }
}
static int enc_images(const uint8_t *const *imgs, const uint32_t *w, const uint32_t *h, uint32_t n, int channels, const V4WCol *c, int level,
                      uint8_t **out, size_t *out_len, int *lossless, double *mse, double *mx) {
    *lossless = !c->lossy;
    for (;;) {
        GSRVQConfig cfg;
        gs_rvq_default_config(&cfg);
        cfg.channels = channels;
        cfg.lossless_mode = *lossless != 0;
        if (channels == 1) cfg.chroma_420 = 0;
        if (!*lossless) { cfg.tau_stop = (float)c->max_rmse; cfg.tau_stop_chroma = (float)c->max_rmse; }
        if (level > 0) cfg.zstd_level = level > 19 ? 19 : level;
        if (gs_rvq_encode_archive(out, out_len, &cfg, imgs, w, h, n, 0, NULL) != GSRVQ_OK) return -1;
        GSRVQDataset *ds = NULL;
        int ok = gs_rvq_dataset_open_memory(*out, *out_len, &ds) == GSRVQ_OK;
        double sum = 0, total = 0; *mx = 0;
        for (uint32_t i = 0; ok && i < n; i++) {
            size_t bytes = (size_t)w[i] * h[i] * (size_t)channels;
            uint8_t *back = (uint8_t *)malloc(bytes);
            ok = back && gs_rvq_dataset_read_image(ds, i, back, bytes) == GSRVQ_OK;
            if (ok) error_of(0x50, imgs[i], back, bytes, &sum, mx);
            total += (double)bytes;
            free(back);
        }
        if (ds) gs_rvq_dataset_close(ds);
        if (!ok) { free(*out); *out = NULL; return -1; }
        *mse = sum / total;
        if (*lossless ? sum == 0 : sqrt(*mse) <= c->max_rmse) return 0;
        free(*out); *out = NULL;
        if (*lossless) return -1;
        *lossless = 1;
    }
}

/* ============================================================ writer ============================================================ */

typedef struct { uint8_t *b; size_t len, cap; int bad; } Buf;
static void bput(Buf *o, const void *p, size_t n) {
    if (o->bad) return;
    if (n > o->cap - o->len) {
        size_t c = o->cap ? o->cap : 4096;
        while (c - o->len < n) { if (c > (size_t)-1 / 2) { o->bad = 1; return; } c *= 2; }
        uint8_t *g = (uint8_t *)realloc(o->b, c);
        if (!g) { o->bad = 1; return; }
        o->b = g; o->cap = c;
    }
    if (n) { if (p) memcpy(o->b + o->len, p, n); else memset(o->b + o->len, 0, n); }
    o->len += n;
}
static void bzero_(Buf *o, size_t n) { bput(o, NULL, n); }
static void bal(Buf *o, size_t a) { bzero_(o, (a - o->len % a) % a); }
static void bn(Buf *o, uint64_t v, unsigned n) { uint8_t t[8]; for (unsigned k = 0; k < 8; k++) t[k] = (uint8_t)(v >> (8 * k)); bput(o, t, n); }
static void bpatch(Buf *o, size_t at, uint64_t v, unsigned n) { if (!o->bad) for (unsigned k = 0; k < n; k++) o->b[at + k] = (uint8_t)(v >> (8 * k)); }

/* one column of the version 4 file being built */
typedef struct {
    const V4WCol *in;               /* NULL for hidden validity columns */
    char *name; uint32_t name_len;
    uint32_t dtype;
    int32_t v3;                     /* column of the version 3 image, or -1 */
    int32_t valid_col;              /* index in the version 4 file, or -1 */
    const uint8_t *valid;           /* validity values (own stream) */
    uint64_t null_count, n_blocks, raw_bytes, rows;
    uint8_t enc, itemw, kind;
    uint32_t vpb, block_flag;
    Buf rec;                        /* short master record, then the long record */
    Buf arr;                        /* master arrays */
    /* extension record */
    int has_ext; uint64_t recipe_off, recipe_len; uint32_t recipe_crc, count;
    uint64_t lab_off, lab_len; uint32_t lab_crc, lab_count, lab_w;
    Buf dir;                        /* chunk directory with offsets relative to the data start */
    uint64_t dir_off;
} WCol;

typedef struct { uint64_t off, len; } Region;                    /* relative to the data start */
typedef struct { Region *r; size_t n, cap; int bad; } Regions;
static void reg_add(Regions *g, uint64_t off, uint64_t len) {
    if (!len || g->bad) return;
    if (g->n == g->cap) {
        size_t c = g->cap ? g->cap * 2 : 256;
        Region *x = (Region *)realloc(g->r, c * sizeof *x);
        if (!x) { g->bad = 1; return; }
        g->r = x; g->cap = c;
    }
    g->r[g->n].off = off; g->r[g->n++].len = len;
}
static int reg_cmp(const void *a, const void *b) { uint64_t x = ((const Region *)a)->off, y = ((const Region *)b)->off; return x < y ? -1 : x > y; }

static void zone_of(const uint8_t *p, uint64_t n, uint32_t e, uint8_t *mn, uint8_t *mx) {
    if (e >= 0x61 && e <= 0x63) {
        double lo = 0, hi = 0; int have = 0;
        for (uint64_t i = 0; i < n; i++) {
            double v;
            if (e == 0x62) { float f; memcpy(&f, p + 4 * i, 4); v = f; }
            else if (e == 0x63) memcpy(&v, p + 8 * i, 8);
            else { uint16_t h = r16(p + 2 * i); int ex = (h >> 10) & 31, m = h & 1023; v = ex == 0 ? ldexp(m, -24) : ex == 31 ? (m ? NAN : INFINITY) : ldexp(1024 + m, ex - 25); if (h & 0x8000) v = -v; }
            if (isnan(v)) continue;
            if (!have || v < lo) lo = v;
            if (!have || v > hi) hi = v;
            have = 1;
        }
        memcpy(mn, &lo, 8); memcpy(mx, &hi, 8);
    } else {
        int64_t lo = 0, hi = 0; unsigned w = elem_size(e);
        for (uint64_t i = 0; i < n; i++) {
            uint64_t u = rn(p + i * w, w);
            if (e <= 0x43 && w < 8 && (u >> (8 * w - 1))) u |= ~0ull << (8 * w);
            int64_t v = (int64_t)u;
            if (!i || v < lo) lo = v;
            if (!i || v > hi) hi = v;
        }
        memcpy(mn, &lo, 8); memcpy(mx, &hi, 8);
    }
}

/* plain element stream of nrows rows of N elements: whole rows per block, each block stored raw unless zstd is smaller */
static int put_stream(Buf *data, WCol *w, const uint8_t *src, const uint8_t *valid, uint64_t nrows, uint64_t N, uint32_t elem, int level,
                      Regions *regs, char *err, size_t errlen) {
    uint32_t isz = elem_size(elem);
    uint64_t row_bytes = N * isz, rpb = BLK / row_bytes ? BLK / row_bytes : 1, nb = nrows / rpb + (nrows % rpb != 0);
    uint64_t bmax = rpb * row_bytes;
    uint8_t *raw = NULL, *shuf = NULL, *z = NULL; void *cctx = NULL;
    uint32_t *sizes = NULL, *crcs = NULL; uint8_t *zmin = NULL, *zmax = NULL;
    size_t zcap = v9z_bound(bmax);
    raw = (uint8_t *)malloc(bmax); shuf = (uint8_t *)malloc(bmax); z = (uint8_t *)malloc(zcap);
    sizes = (uint32_t *)malloc(nb * 4); crcs = (uint32_t *)malloc(nb * 4); zmin = (uint8_t *)malloc(nb * 8); zmax = (uint8_t *)malloc(nb * 8);
    cctx = v9z_cctx_new();
    if (!raw || !shuf || !z || !sizes || !crcs || !zmin || !zmax || !cctx) FAIL("out of memory");
    bal(data, 8);
    uint64_t start = data->len;
    int bss = 0, maxsz_big = 0;
    for (uint64_t b = 0; b < nb; b++) {
        uint64_t r0 = b * rpb, nr = nrows - r0 < rpb ? nrows - r0 : rpb, len = nr * row_bytes;
        memcpy(raw, src + r0 * row_bytes, len);
        if (valid) for (uint64_t r = 0; r < nr; r++) if (!valid[r0 + r]) memset(raw + r * row_bytes, 0, row_bytes);
        const uint8_t *payload = raw;
        if (isz > 1) {
            uint64_t cnt = len / isz;
            for (uint32_t k = 0; k < isz; k++) for (uint64_t i = 0; i < cnt; i++) shuf[k * cnt + i] = raw[i * isz + k];
        }
        if (b == 0 && isz > 1 && level >= 0) {                  /* byte split: decided on the first block for the whole column */
            int64_t a = v9z_compress(cctx, z, zcap, raw, len, level), s = v9z_compress(cctx, z, zcap, shuf, len, level);
            bss = s >= 0 && a >= 0 && s < a;
        }
        if (bss) payload = shuf;
        int64_t zn = level >= 0 ? v9z_compress(cctx, z, zcap, payload, len, level) : -1;
        const uint8_t *out = payload; uint64_t outn = len;
        if (zn >= 0 && (uint64_t)zn < len) { out = z; outn = (uint64_t)zn; }
        sizes[b] = (uint32_t)outn; crcs[b] = crc_of(out, outn);
        if (outn > 65535) maxsz_big = 1;
        zone_of(raw, len / isz, elem, zmin + 8 * b, zmax + 8 * b);
        bput(data, out, outn);
    }
    uint64_t slen = data->len - start;
    if (slen > UINT32_MAX || start / 8 > UINT32_MAX || rpb * N > UINT32_MAX) FAIL("column %.*s is too large for one stream", (int)w->name_len, w->name);
    reg_add(regs, start, slen);
    {
        int sw = maxsz_big ? 4 : 2, lng = nb > 1;
        bn(&w->rec, (lng ? 1u | 2u : 0) | 16u, 1);
        bn(&w->rec, w->dtype <= 0xFF ? w->dtype : 0xFF, 1);
        bn(&w->rec, isz, 1); bn(&w->rec, (unsigned)sw, 1);
        bn(&w->rec, start / 8, 4); bn(&w->rec, slen, 4);
        bzero_(&w->rec, 12);                                     /* no dictionary */
        bn(&w->rec, lng ? 0 : crcs[0], 4);
        bzero_(&w->rec, 12);                                     /* dict crc, hist, dict enc, dict bits, pad */
        if (lng) {
            bn(&w->rec, nb, 4); bzero_(&w->rec, 36);
            for (uint64_t b = 0; b < nb; b++) bn(&w->arr, sizes[b], (unsigned)sw);
            bal(&w->arr, 8);
            for (uint64_t b = 0; b < nb; b++) bn(&w->arr, crcs[b], 4);
            bal(&w->arr, 8);
            bput(&w->arr, zmin, nb * 8); bput(&w->arr, zmax, nb * 8);
        }
    }
    w->n_blocks = nb; w->raw_bytes = nrows * row_bytes; w->itemw = (uint8_t)isz; w->kind = 0; w->enc = bss ? 0x10 : 0;
    w->vpb = (uint32_t)(rpb * N); w->block_flag = nb > 1 ? 16 : 0;
    free(raw); free(shuf); free(z); free(sizes); free(crcs); free(zmin); free(zmax); v9z_cctx_free(cctx);
    return 0;
fail:
    free(raw); free(shuf); free(z); free(sizes); free(crcs); free(zmin); free(zmax); v9z_cctx_free(cctx);
    return -1;
}

/* representation C: chunks of an item table and payloads; the chunk directory goes into w->dir */
static int put_files(Buf *data, WCol *w, const V4WCol *c, uint64_t nrows, const V4WOpts *opt, Regions *regs, char *err, size_t errlen) {
    uint64_t target = opt->chunk_bytes ? opt->chunk_bytes : 8u << 20;
    uint32_t max_rows = opt->chunk_rows && opt->chunk_rows < 65536 ? opt->chunk_rows : 65536;
    int level = opt->level;
    Buf tab = {0}, raws = {0}, pay = {0}, crcs = {0};
    uint8_t *z = NULL; size_t zcap = 0; void *cctx = v9z_cctx_new();
    uint32_t *set = NULL;
    uint32_t nchunk = 0;
    if (!cctx) FAIL("out of memory");
    for (uint64_t r0 = 0; r0 < nrows;) {
        uint64_t r1 = r0, rawsum = 0;
        while (r1 < nrows && r1 - r0 < max_rows) {
            uint64_t l = (!c->valid || c->valid[r1]) ? c->lens[r1] : 0;
            if (l > MAX_ITEM) FAIL("column %.*s: a value of row %llu is larger than 1 GiB", (int)w->name_len, w->name, (unsigned long long)r1);
            if (r1 > r0 && rawsum + l > target) break;
            rawsum += l; r1++;
        }
        uint32_t n = (uint32_t)(r1 - r0), m = 2; while (m < 2 * n) m *= 2;
        free(set); set = (uint32_t *)calloc(m, 4);
        if (!set) FAIL("out of memory");
        tab.len = raws.len = pay.len = crcs.len = 0;
        int any_pipe = 0, all_null = 1;
        for (uint32_t i = 0; i < n; i++) {
            uint64_t row = r0 + i;
            int present = !c->valid || c->valid[row];
            const uint8_t *src = present ? c->items[row] : NULL;
            uint64_t l = present ? c->lens[row] : 0, hash = present ? xxh64(src, l) : 0;
            uint64_t off = pay.len, stored = 0; unsigned fmt = present ? c->fmts[row] : 0, pipe = 0, flags = 0; uint32_t crc = crc_of(NULL, 0);
            if (present && fmt > 255) FAIL("format id %u is out of range", fmt);
            if (present) all_null = 0;
            if (present && l) {
                uint64_t h = hash & (m - 1); int dup = 0;
                while (set[h]) {                                 /* an identical earlier item of this chunk is stored once */
                    uint64_t j = set[h] - 1, jr = r0 + j;
                    if (c->lens[jr] == l && !memcmp(c->items[jr], src, l)) {
                        const uint8_t *e = tab.b + 24 * j;
                        off = r64(e); stored = r32(e + 8); pipe = e[14]; flags = 1; crc = r32(crcs.b + 4 * j); dup = 1;
                        break;
                    }
                    h = (h + 1) & (m - 1);
                }
                if (!dup) {
                    set[h] = i + 1;
                    const uint8_t *out = src; stored = l;
                    if (level >= 0) {
                        size_t need = v9z_bound(l);
                        if (need > zcap) { uint8_t *g = (uint8_t *)realloc(z, need); if (!g) FAIL("out of memory"); z = g; zcap = need; }
                        int64_t zn = v9z_compress(cctx, z, zcap, src, l, level);
                        if (zn >= 0 && (uint64_t)zn < l - l / 32) { out = z; stored = (uint64_t)zn; pipe = 1; }
                    }
                    crc = crc_of(out, stored);
                    bput(&pay, out, stored);
                }
            }
            if (pipe) any_pipe = 1;
            bn(&tab, off, 8); bn(&tab, stored, 4); bn(&tab, fmt, 2); bn(&tab, pipe, 1); bn(&tab, flags, 1); bn(&tab, hash, 8);
            bn(&raws, l, 4); bn(&crcs, crc, 4);
        }
        uint64_t alen = tab.len + (any_pipe ? raws.len : 0) + pay.len, crc_off = up(32 + alen, 8);
        if (crc_off + crcs.len > UINT32_MAX) FAIL("column %.*s: a chunk is too large", (int)w->name_len, w->name);
        bal(data, 64);
        uint64_t start = data->len;
        bput(data, "VCCK", 4); bn(data, 1, 2); bn(data, 5, 1); bn(data, 1, 1); bn(data, alen, 8); bn(data, crc_off, 4); bn(data, n, 4); bn(data, 0, 4);
        if (data->bad) FAIL("out of memory");
        bn(data, crc_of(data->b + start, 28), 4);
        bput(data, tab.b, tab.len);
        if (any_pipe) bput(data, raws.b, raws.len);
        bput(data, pay.b, pay.len);
        bal(data, 8);
        bput(data, crcs.b, crcs.len);
        bal(data, 64);
        if (data->bad || tab.bad || raws.bad || pay.bad || crcs.bad) FAIL("out of memory");
        uint64_t clen = data->len - start;
        reg_add(regs, start, clen);
        bn(&w->dir, r0, 8); bn(&w->dir, n, 4); bn(&w->dir, 0, 4); bn(&w->dir, start, 8); bn(&w->dir, clen, 8); bn(&w->dir, rawsum, 8);
        bn(&w->dir, crc_of(data->b + start, clen), 4); bn(&w->dir, n, 4);
        bn(&w->dir, 5, 1); bn(&w->dir, 0, 1); bn(&w->dir, 1u | (all_null ? 4u : 0), 2); bzero_(&w->dir, 28);
        w->raw_bytes += rawsum;
        nchunk++;
        r0 = r1;
    }
    w->count = nchunk; w->n_blocks = nchunk; w->kind = 1; w->itemw = 1;
    free(tab.b); free(raws.b); free(pay.b); free(crcs.b); free(z); free(set); v9z_cctx_free(cctx);
    return 0;
fail:
    free(tab.b); free(raws.b); free(pay.b); free(crcs.b); free(z); free(set); v9z_cctx_free(cctx);
    return -1;
}

/* representation B: each chunk is one codec archive; rows are in raw data order */
static int put_codec(Buf *data, WCol *w, const V4WCol *c, uint64_t nrows, const V4WOpts *opt, Regions *regs, char *err, size_t errlen) {
    uint64_t target = opt->chunk_bytes ? opt->chunk_bytes : 8u << 20, isz = elem_size(c->elem), at = 0;
    uint32_t max_rows = opt->chunk_rows && opt->chunk_rows < 65536 ? opt->chunk_rows : 65536, nchunk = 0;
    int channels = c->rank == 3 ? (int)(c->shapes ? c->shapes[2] : c->shape[2]) : 1;
    uint8_t *buf = NULL, *arc = NULL;
    const uint8_t **imgs = NULL; uint32_t *ws = NULL, *hs = NULL;
    const uint8_t *src = (const uint8_t *)c->data;
    if (c->codec == V4C_IMAGE && c->shapes && c->rank == 3)
        for (uint64_t r = 0; r < nrows; r++) if (c->shapes[3 * r]) { channels = (int)c->shapes[3 * r + 2]; break; }
    if (c->codec == V4C_IMAGE && channels != 1 && channels != 3) FAIL("column %.*s: the image codec takes 1 or 3 channels", (int)w->name_len, w->name);
    for (uint64_t r0 = 0; r0 < nrows;) {
        uint64_t r1 = r0, raw = 0;
        while (r1 < nrows && r1 - r0 < max_rows) {
            uint64_t n = 1;
            for (uint32_t k = 0; k < c->rank; k++) n *= c->shapes ? c->shapes[r1 * c->rank + k] : c->shape[k];
            if (c->codec == V4C_IMAGE && c->shapes && c->valid && !c->valid[r1]) n = 0;
            if (r1 > r0 && raw + n * isz > target) break;
            raw += n * isz; r1++;
        }
        uint32_t nr = (uint32_t)(r1 - r0), flags = 0, m = 0;
        int lossless = 1; double mse = 0, mx = 0; size_t alen = 0;
        free(arc); arc = NULL;
        if (c->codec == V4C_TENSOR) {
            uint64_t row = raw / nr;
            free(buf); buf = (uint8_t *)malloc(raw);
            if (!buf) FAIL("out of memory");
            memcpy(buf, src + at, raw);
            if (c->valid) for (uint32_t i = 0; i < nr; i++) if (!c->valid[r0 + i]) memset(buf + i * row, 0, row);
            if (enc_tensor(buf, nr, c, opt->level, &arc, &alen, &lossless, &mse, &mx)) FAIL("column %.*s: the tensor codec failed", (int)w->name_len, w->name);
            at += raw;
        } else {
            free(imgs); free(ws); free(hs);
            imgs = (const uint8_t **)malloc(nr * sizeof *imgs); ws = (uint32_t *)malloc(nr * 4); hs = (uint32_t *)malloc(nr * 4);
            if (!imgs || !ws || !hs) FAIL("out of memory");
            for (uint32_t i = 0; i < nr; i++) {
                uint64_t r = r0 + i, h = c->shapes ? c->shapes[r * c->rank] : c->shape[0], wd = c->shapes ? c->shapes[r * c->rank + 1] : c->shape[1];
                uint64_t ch = c->rank == 3 ? (c->shapes ? c->shapes[r * 3 + 2] : c->shape[2]) : 1, size = h * wd * ch;
                if (!c->valid || c->valid[r]) {
                    if (!size || ch != (uint64_t)channels || h > 65535 || wd > 65535) FAIL("column %.*s: images of one column need the same number of channels and sides up to 65535", (int)w->name_len, w->name);
                    imgs[m] = src + at; ws[m] = (uint32_t)wd; hs[m] = (uint32_t)h; m++;
                }
                at += size;
            }
            if (m && enc_images(imgs, ws, hs, m, channels, c, opt->level, &arc, &alen, &lossless, &mse, &mx)) FAIL("column %.*s: the image codec failed", (int)w->name_len, w->name);
            if (!m) flags |= 4;
        }
        if (lossless) flags |= 1;
        uint64_t crc_off = up(32 + alen, 8);
        if (crc_off > UINT32_MAX) FAIL("column %.*s: a chunk is too large", (int)w->name_len, w->name);
        bal(data, 64);
        uint64_t start = data->len;
        bput(data, "VCCK", 4); bn(data, 1, 2); bn(data, c->codec, 1); bn(data, 0, 1); bn(data, alen, 8); bn(data, crc_off, 4); bn(data, 1, 4); bn(data, 0, 4);
        if (data->bad) FAIL("out of memory");
        bn(data, crc_of(data->b + start, 28), 4);
        bput(data, arc, alen);
        bal(data, 8);
        bn(data, crc_of(arc, alen), 4);
        bal(data, 64);
        if (data->bad) FAIL("out of memory");
        uint64_t clen = data->len - start;
        reg_add(regs, start, clen);
        float tau = lossless ? 0.0f : (float)c->max_rmse, fm = lossless ? 0.0f : (float)mse, fx = lossless ? 0.0f : (float)mx;
        bn(&w->dir, r0, 8); bn(&w->dir, nr, 4); bn(&w->dir, 0, 4); bn(&w->dir, start, 8); bn(&w->dir, clen, 8); bn(&w->dir, raw, 8);
        bn(&w->dir, crc_of(data->b + start, clen), 4); bn(&w->dir, 1, 4);
        bn(&w->dir, c->codec, 1); bn(&w->dir, lossless ? 0 : 2, 1); bn(&w->dir, flags, 2);
        bput(&w->dir, &tau, 4); bput(&w->dir, &fm, 4); bput(&w->dir, &fx, 4); bzero_(&w->dir, 16);
        w->raw_bytes += raw;
        nchunk++;
        r0 = r1;
    }
    w->count = nchunk; w->n_blocks = nchunk; w->kind = 1; w->itemw = (uint8_t)isz;
    free(buf); free(arc); free(imgs); free(ws); free(hs);
    return 0;
fail:
    free(buf); free(arc); free(imgs); free(ws); free(hs);
    return -1;
}

static void put_recipe(Buf *data, WCol *w, const V4WCol *c, const V4WOpts *opt) {
    uint64_t payload = 0;
    if (c->kind == V4K_BLOB) {                                   /* the payload is its own hashed region */
        bal(data, 8);
        payload = data->len;
        bput(data, c->blob, c->blob_len);
    }
    bal(data, 8);
    w->recipe_off = data->len;
    if (c->kind == V4K_BLOB || w->dtype == V4D_JSON || w->dtype == V4D_YAML) {      /* mode (0 TEXT, 1 SHREDDED, 2 HASHED), syntax, payload */
        bn(data, c->kind == V4K_BLOB ? (c->mode ? c->mode : 1) : 0, 1); bn(data, w->dtype == V4D_YAML, 1); bzero_(data, 6);
        bn(data, payload, 8); bn(data, c->kind == V4K_BLOB ? c->blob_len : 0, 8); bzero_(data, 8);
    } else {
        int files = c->kind == V4K_FILES, ragged = !files && c->shapes;
        bn(data, 1, 2); bn(data, w->dtype & 15, 1); bn(data, files ? 1 : c->rank, 1); bn(data, files || ragged ? 0 : 1, 1); bzero_(data, 3);
        bn(data, c->elem, 8);
        for (unsigned k = 0; k < 8; k++) bn(data, !files && !ragged && k < c->rank ? c->shape[k] : 0, 8);
        bzero_(data, 32); bzero_(data, 4);                       /* tile, super_block_tiles */
        bn(data, opt->chunk_bytes > UINT32_MAX ? UINT32_MAX : opt->chunk_bytes, 4); bn(data, opt->chunk_rows, 4);
        bn(data, !files && c->lossy ? 2 : 0, 1); bn(data, opt->level > 0 ? opt->level : 0, 1); bzero_(data, 3);
        bn(data, files ? 5 : c->codec ? 0 : 4, 1); bzero_(data, 2);             /* codec_mode */
        float q = !files && c->lossy ? (float)c->max_rmse : 0.0f;
        bput(data, &q, 4); bzero_(data, 8);                      /* gop, router flags */
        if (ragged) bput(data, c->shapes, 4ull * c->rank * w->rows);
    }
    w->recipe_len = data->len - w->recipe_off;
    if (!data->bad) w->recipe_crc = crc_of(data->b + w->recipe_off, w->recipe_len);
    w->has_ext = 1;
}

/* a parsed version 3 image (written by us a moment ago, so only shape is checked) */
typedef struct {
    const uint8_t *img, *master, *ptab, *coltab, *spec;
    uint64_t len, hlen, dend, mlen;
    uint32_t ncols, nlw, cw, ext_off;
} V3;

static int v3_parse(V3 *v, const uint8_t *img, uint64_t len) {
    memset(v, 0, sizeof *v);
    if (len < TABLES || len < FOOT) return -1;
    const uint8_t *ft = img + len - FOOT;
    v->img = img; v->len = len; v->hlen = r64(ft + 16); v->dend = r64(ft + 32); v->mlen = r64(ft + 48);
    v->master = img + r64(ft + 40);
    v->ncols = (uint32_t)r64(img + 56);
    v->nlw = 1u << ((img[72] >> 2) & 3); v->cw = 1u << img[73];
    v->spec = img + 87;
    uint32_t csz = r32(img + 75);
    v->coltab = img + 123 + 4;
    v->ptab = img + 123 + 8 + csz + 4;
    v->ext_off = r32(v->master + 8);
    return 0;
}

static uint8_t *slurp(const char *path, uint64_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    Buf b = {0}; uint8_t t[1 << 16]; size_t n;
    while ((n = fread(t, 1, sizeof t, f)) > 0) bput(&b, t, n);
    int bad = ferror(f) || b.bad || !b.len;
    fclose(f);
    if (bad) { free(b.b); return NULL; }
    *len = b.len;
    return b.b;
}

static char *temp_name(const char *path, const char *tag) {
    uint64_t r;
    if (v9_random64(&r) != 0) return NULL;
    size_t n = strlen(path) + strlen(tag) + 24;
    char *s = (char *)malloc(n);
    if (s) snprintf(s, n, "%s.%s-%016llx", path, tag, (unsigned long long)r);
    return s;
}

static int write_whole(const char *path, const uint8_t *p, size_t n, char *err, size_t errlen) {
    char *tmp = temp_name(path, "tmp");
    if (!tmp) return fail(err, errlen, "out of memory");
    FILE *f = fopen(tmp, "wbx");
    int ok = f && fwrite(p, 1, n, f) == n;
    if (f && fclose(f)) ok = 0;
#ifdef _WIN32
    if (ok) remove(path);
#endif
    if (ok && rename(tmp, path) != 0) ok = 0;
    if (!ok && f) remove(tmp);
    free(tmp);
    return ok ? 0 : fail(err, errlen, "cannot write %s", path);
}

int v4_write(const char *path, const V4WCol *cols, uint32_t ncols, uint64_t nrows, const V4WOpts *opt, char *err, size_t errlen) {
    int rc = -1;
    V9TCol *t3 = NULL; uint8_t *img = NULL; char *tmp3 = NULL;
    WCol *w = NULL; uint32_t nw = 0, n3user = 0;
    Buf data = {0}, meta = {0}, hdr = {0}, out = {0}, master = {0};
    Regions regs = {0};
    V3 v; memset(&v, 0, sizeof v);
    if (!ncols || !nrows) FAIL("empty table");
    if (ncols > (1u << 20)) FAIL("too many columns");
    if (nrows >= (1ull << 32)) FAIL("too many rows (4294967296 or more)");

    t3 = (V9TCol *)calloc(ncols, sizeof *t3);
    if (!t3) FAIL("out of memory");
    for (uint32_t i = 0; i < ncols; i++) {
        const V4WCol *c = &cols[i];
        int perm = c->kind == V4K_SCALAR && c->dtype == 0x52 && c->t.name && c->t.name_len == 5 && !memcmp(c->t.name, "\0perm", 5);
        if (!c->t.name || !c->t.name_len || c->t.name_len > MAX_NAME || (!c->t.name[0] && !perm) || !utf8_ok((const uint8_t *)c->t.name, c->t.name_len))
            FAIL("column %u: the name must be UTF-8, not empty, at most 65535 bytes and not start with a zero byte", i);
        for (uint32_t j = 0; j < i; j++)
            if (cols[j].t.name_len == c->t.name_len && !memcmp(cols[j].t.name, c->t.name, c->t.name_len)) FAIL("duplicate column name");
        if (!dtype_known(c->dtype)) FAIL("column %u: unknown dtype 0x%x", i, c->dtype);
        if (c->kind == V4K_SCALAR) {
            if (is_e(c->dtype)) FAIL("column %u: dtype 0x%x is not a scalar type", i, c->dtype);
            if (c->t.name_len == 5 && !memcmp(c->t.name, "\1perm", 5)) FAIL("column %u: reserved name", i);
            t3[n3user] = c->t;
            if (perm) t3[n3user].name = "\1perm";      /* the version 3 writer refuses a leading zero byte; the real name is put back below */
            n3user++;
        } else if (c->kind == V4K_LABELS) {
            uint32_t k, lw; uint64_t mx;
            if (c->dtype != V4D_NOMINAL && c->dtype != V4D_ORDINAL) FAIL("column %u: a label column is nominal or ordinal", i);
            if (labels_check(c->labels, c->labels_len, &k, &lw, &mx, err, errlen) != 0) goto fail;
            if (c->t.kind != V9T_NUM || c->t.dtype != (lw == 1 ? 5 : 6)) FAIL("column %u: labels must be stored in %u-byte unsigned integers", i, lw);
            t3[n3user++] = c->t;
        } else if (c->kind == V4K_ARRAY) {
            uint64_t n = 1;
            if (!rank_ok(c->dtype, c->rank) || !elem_ok(c->dtype, c->elem)) FAIL("column %.*s: rank or element type not allowed", (int)c->t.name_len, c->t.name);
            if (c->codec == V4C_IMAGE ? (c->dtype != V4D_IMAGE || c->elem != 0x50) : c->codec == V4C_TENSOR ? (c->dtype == V4D_IMAGE || c->dtype == V4D_VIDEO || c->shapes || c->rank > 7) : c->codec != 0)
                FAIL("column %.*s: the codec does not take this column", (int)c->t.name_len, c->t.name);
            if (c->lossy && (!c->codec || !(c->max_rmse > 0) || !(c->max_rmse <= 1e30))) FAIL("column %.*s: a lossy column needs a codec and a positive error limit", (int)c->t.name_len, c->t.name);
            if (!c->data) FAIL("column %.*s: there is no data", (int)c->t.name_len, c->t.name);
            if (!c->shapes) {
                for (uint32_t k = 0; k < c->rank; k++) {
                    if (!c->shape[k] || c->shape[k] > MAX_ROW_BYTES / n) FAIL("column %.*s: empty or too large row shape", (int)c->t.name_len, c->t.name);
                    n *= c->shape[k];
                }
                if (n * elem_size(c->elem) > MAX_ROW_BYTES) FAIL("column %.*s: one row is larger than 256 MiB", (int)c->t.name_len, c->t.name);
            } else if (nrows > (1u << 24) || c->rank > 8) FAIL("column %.*s: too many rows for a column of varying shape", (int)c->t.name_len, c->t.name);
        } else if (c->kind == V4K_BLOB) {
            if (!c->blob || !c->blob_len || c->blob_len > (1ull << 31) || (c->dtype != V4D_TABLE && c->dtype != V4D_AV && c->dtype != V4D_JSON && c->dtype != V4D_YAML))
                FAIL("column %.*s: bad blob column", (int)c->t.name_len, c->t.name);
            if ((c->dtype == V4D_JSON || c->dtype == V4D_YAML) && c->mode != 1 && c->mode != 2) FAIL("column %.*s: bad document mode", (int)c->t.name_len, c->t.name);
        } else if (c->kind == V4K_FILES) {
            if (!files_ok(c->dtype) || !c->items || !c->lens || !c->fmts) FAIL("column %.*s: not a file or document column", (int)c->t.name_len, c->t.name);
            if ((c->dtype == V4D_IMAGE || c->dtype == V4D_VIDEO) ? c->elem != 0x50 : c->dtype == V4D_AUDIO ? c->elem != 0x41 : c->elem != 0)
                FAIL("column %.*s: bad element type for a file column", (int)c->t.name_len, c->t.name);
        } else FAIL("column %u: unknown kind", i);
    }
    if (opt->cluster_col >= (int32_t)ncols) FAIL("bad cluster column");

    if (n3user) {   /* scalar columns: the version 3 writer, into a temporary file next to the target */
        V9TOpts o; memset(&o, 0, sizeof o);
        o.w.level = opt->level; o.w.store_level = opt->level; o.w.decide_level = opt->level < 0 ? -1 : 1; o.w.allow = V9W_BSS | V9W_DELTA | V9W_BITS;
        o.w.threads = opt->threads; o.cluster_col = -1; o.scale_level = 1;
        tmp3 = temp_name(path, "v3tmp");
        if (!tmp3) FAIL("out of memory");
        uint64_t fsz = 0, len = 0;
        int e = v9t_write(tmp3, t3, n3user, nrows, &o, &fsz, err, errlen);
        if (e == 0) img = slurp(tmp3, &len);
        remove(tmp3);
        if (e != 0) goto fail;
        if (!img || v3_parse(&v, img, len) != 0) FAIL("cannot read back the scalar columns");
    }
    static const uint8_t no_spec[36] = {0, 0x5C};
    if (!n3user) v.spec = no_spec;

    /* column order: the caller's columns, the hidden columns of the version 3 image where it has them, then validity of the other columns */
    w = (WCol *)calloc((size_t)ncols * 2 + v.ncols + 1, sizeof *w);
    if (!w) FAIL("out of memory");
    {
        const char **n3 = (const char **)calloc(v.ncols + 1, sizeof *n3); uint32_t *l3 = (uint32_t *)calloc(v.ncols + 1, 4);
        if (!n3 || !l3) { free(n3); free(l3); FAIL("out of memory"); }
        uint64_t o = 0;
        for (uint32_t i = 0; i < v.ncols; i++) { l3[i] = (uint32_t)rn(v.coltab + o, v.nlw); n3[i] = (const char *)v.coltab + o + v.nlw + 2; o += v.nlw + 2 + l3[i]; }
        uint32_t next3 = 0;
        for (uint32_t i = 0; i <= ncols; i++) {
            const V4WCol *c = i < ncols ? &cols[i] : NULL;
            if (c && c->kind != V4K_SCALAR && c->kind != V4K_LABELS) {
                WCol *x = &w[nw++]; x->in = c; x->v3 = -1; x->valid_col = -1; x->dtype = c->dtype; x->name_len = c->t.name_len;
                x->name = (char *)malloc(x->name_len);
                if (!x->name) { free(n3); free(l3); FAIL("out of memory"); }
                memcpy(x->name, c->t.name, x->name_len);
                continue;
            }
            /* the version 3 image holds the caller's scalar columns in order, hidden columns between them: emit up to the one named here */
            int found = !c;
            while (next3 < v.ncols && (!c || !found)) {
                WCol *x = &w[nw++]; x->v3 = (int32_t)next3; x->valid_col = -1; x->name_len = l3[next3];
                x->name = (char *)malloc(x->name_len ? x->name_len : 1);
                if (!x->name) { free(n3); free(l3); FAIL("out of memory"); }
                memcpy(x->name, n3[next3], x->name_len);
                if (c && x->name_len == 5 && !memcmp(x->name, "\1perm", 5) && c->t.name_len == 5 && !memcmp(c->t.name, "\0perm", 5)) x->name[0] = 0;
                if (c && x->name_len == c->t.name_len && !memcmp(x->name, c->t.name, x->name_len)) { x->in = c; x->dtype = c->dtype; found = 1; }
                else x->dtype = 0x50;                            /* hidden validity column */
                next3++;
            }
            if (!found) { free(n3); free(l3); FAIL("internal: column order"); }
        }
        free(n3); free(l3);
    }
    {
        uint32_t base = nw;
        for (uint32_t i = 0; i < base; i++) {
            WCol *x = &w[i];
            if (x->v3 >= 0 || !x->in->valid) continue;
            int nulls = 0;
            for (uint64_t r = 0; r < nrows; r++) if (!x->in->valid[r]) { nulls = 1; x->null_count++; }
            if (!nulls) continue;
            WCol *h = &w[nw];
            h->v3 = -1; h->valid_col = -1; h->dtype = 0x50; h->name_len = x->name_len + 7;
            h->name = (char *)malloc(h->name_len);
            if (!h->name) FAIL("out of memory");
            memcpy(h->name, "\0valid:", 7); memcpy(h->name + 7, x->name, x->name_len);
            h->valid = x->in->valid;
            x->valid_col = (int32_t)nw++;
        }
    }

    /* data region: the version 3 data first (offsets relative to its start stay valid), then the new streams and blobs, then the chunks */
    if (n3user) bput(&data, img + v.hlen, v.dend - v.hlen);
    for (uint32_t i = 0; i < nw; i++) {
        WCol *x = &w[i];
        if (x->v3 >= 0) continue;
        if (!x->in) {                                            /* validity: one byte per row, 0 or 1 */
            uint8_t *nz = (uint8_t *)malloc(nrows);
            if (!nz) FAIL("out of memory");
            for (uint64_t r = 0; r < nrows; r++) nz[r] = x->valid[r] != 0;
            int e = put_stream(&data, x, nz, NULL, nrows, 1, 0x50, opt->level, &regs, err, errlen);
            free(nz);
            if (e) goto fail;
        } else if (x->in->kind == V4K_ARRAY && !x->in->codec && x->in->shapes) {      /* varying shape: one stream of elements */
            uint64_t total = 0;
            for (uint64_t r = 0; r < nrows; r++) {
                uint64_t n = 1;
                for (uint32_t k = 0; k < x->in->rank; k++) if (__builtin_mul_overflow(n, x->in->shapes[r * x->in->rank + k], &n)) FAIL("array column is too large");
                if (__builtin_add_overflow(total, n, &total) || total > (1ull << 34)) FAIL("array column is too large");
            }
            if (!total) FAIL("column %.*s holds no elements", (int)x->name_len, x->name);
            if (put_stream(&data, x, (const uint8_t *)x->in->data, NULL, total, 1, x->in->elem, opt->level, &regs, err, errlen)) goto fail;
        } else if (x->in->kind == V4K_ARRAY && !x->in->codec) {
            uint64_t n = 1;
            for (uint32_t k = 0; k < x->in->rank; k++) n *= x->in->shape[k];
            if (nrows > (1ull << 62) / (n * elem_size(x->in->elem))) FAIL("array column is too large");
            if (put_stream(&data, x, (const uint8_t *)x->in->data, x->in->valid, nrows, n, x->in->elem, opt->level, &regs, err, errlen)) goto fail;
        }
    }
    for (uint32_t i = 0; i < nw; i++) {
        WCol *x = &w[i];
        if (!x->in) continue;
        if (x->in->kind == V4K_LABELS) {
            bal(&data, 8);
            x->lab_off = data.len; x->lab_len = x->in->labels_len; x->lab_crc = crc_of(x->in->labels, x->lab_len);
            uint32_t k, lw; uint64_t mx;
            if (labels_check(x->in->labels, x->lab_len, &k, &lw, &mx, err, errlen) != 0) goto fail;
            x->lab_count = k; x->lab_w = lw | ((uint32_t)x->in->labels[5] << 8) | (1u << 16);
            bput(&data, x->in->labels, x->lab_len);
            reg_add(&regs, x->lab_off, x->lab_len);
        } else if (x->v3 < 0) {
            x->rows = nrows;
            put_recipe(&data, x, x->in, opt);
            reg_add(&regs, x->recipe_off, x->recipe_len);
            if (x->in->kind == V4K_BLOB && !data.bad) reg_add(&regs, r64(data.b + x->recipe_off + 8), x->in->blob_len);
            if (x->in->kind == V4K_BLOB) { bn(&x->rec, 0, 1); bn(&x->rec, x->dtype, 1); bzero_(&x->rec, 38); }   /* a record that names the column only */
        }
    }
    bal(&data, 64);
    uint64_t coded_rel = data.len;
    for (uint32_t i = 0; i < nw; i++) {                          /* chunk directory placeholders first, then the chunks */
        WCol *x = &w[i];
        if (!x->in || x->v3 >= 0 || (x->in->kind != V4K_FILES && !(x->in->kind == V4K_ARRAY && x->in->codec))) continue;
        if (x->in->kind == V4K_FILES ? put_files(&data, x, x->in, nrows, opt, &regs, err, errlen) : put_codec(&data, x, x->in, nrows, opt, &regs, err, errlen)) goto fail;
        bal(&data, 8);
        x->dir_off = data.len;
        bput(&data, x->dir.b, x->dir.len);
        reg_add(&regs, x->dir_off, x->dir.len);
        bal(&data, 64);
    }
    if (data.bad) FAIL("out of memory");

    /* version 3 master records, arrays and regions */
    {
        uint64_t mo = 16, po = 0;
        uint32_t i3 = 0;
        for (uint32_t i = 0; i < nw; i++) {
            WCol *x = &w[i];
            if (x->v3 < 0) continue;
            const uint8_t *r = v.master + mo, *pe = v.ptab + po + 2 * v.cw;
            int lng = r[0] & 1, has_d = pe[1] & 0x20;
            bput(&x->rec, r, lng ? 80 : 40);
            bpatch(&x->rec, 1, x->dtype <= 0xFF ? x->dtype : 0xFF, 1);
            x->kind = pe[0]; x->enc = pe[1]; x->block_flag = pe[3]; x->itemw = pe[4]; x->vpb = r32(pe + 7);
            x->raw_bytes = 0;
            if ((r[0] & 16) && r32(r + 8)) reg_add(&regs, (uint64_t)r32(r + 4) * 8, r32(r + 8));
            if (has_d && r32(r + 16)) reg_add(&regs, (uint64_t)r32(r + 12) * 8, r32(r + 16));
            x->n_blocks = 1;
            if (lng) {
                uint64_t nb = r32(r + 40), aoff = r32(r + 44), nd = r32(r + 76), sw = r[3];
                uint64_t alen = up(sw * nb, 8) + up(4 * nb, 8) + 16 * nb + (has_d ? up(sw * nd, 8) + up(4 * nd, 8) + 8 * nd : 0);
                if (!inr(aoff, alen, v.mlen)) FAIL("internal: master arrays");
                bput(&x->arr, v.master + aoff, alen);
                x->n_blocks = nb;
            }
            mo += lng ? 80 : 40;
            po += 2ull * v.cw + 11;
            i3++;
        }
        if (i3 != v.ncols) FAIL("internal: column count");
    }

    /* extension section (metadata part 4) */
    Buf ext = {0};
    uint32_t next_rec = 0;
    {
        uint32_t *map = (uint32_t *)calloc(v.ncols, 4);
        uint8_t *nullable = (uint8_t *)calloc(v.ncols, 1);
        if (!map || !nullable) { free(map); free(nullable); FAIL("out of memory"); }
        for (uint32_t i = 0; i < nw; i++) if (w[i].v3 >= 0) map[w[i].v3] = i;
        if (v.ext_off) {
            uint32_t n = r32(v.master + v.ext_off + 4);
            for (uint32_t k = 0; k < n; k++) {
                const uint8_t *r = v.master + v.ext_off + 8 + 48ull * k;
                uint32_t ci = r32(r), vi = r32(r + 12);
                uint64_t bo = r64(r + 20), bl = r64(r + 28);
                if (bl) reg_add(&regs, bo, bl);
                size_t at = ext.len;
                bput(&ext, r, 48);
                bpatch(&ext, at, map[ci], 4);
                if (vi != V9_NO_COL) { bpatch(&ext, at + 12, map[vi], 4); w[map[ci]].valid_col = (int32_t)map[vi]; }
                next_rec++;
            }
        }
        free(map); free(nullable);
    }
    for (uint32_t i = 0; i < nw; i++) {
        WCol *x = &w[i];
        if (x->name_len == 5 && !memcmp(x->name, "\0perm", 5)) {        /* kind 5: the row permutation (the version 3 writer stored it as a plain u4) */
            bn(&ext, i, 4); bn(&ext, 5, 1); bzero_(&ext, 7); bn(&ext, 0xFFFFFFFFu, 4); bzero_(&ext, 32);
            next_rec++;
        }
        if (x->lab_count) {
            bn(&ext, i, 4); bn(&ext, 19, 1); bzero_(&ext, 3); bn(&ext, x->lab_w, 4); bn(&ext, 0xFFFFFFFFu, 4); bn(&ext, x->lab_count, 4);
            bn(&ext, x->lab_off, 8); bn(&ext, x->lab_len, 8); bn(&ext, x->lab_crc, 4); bn(&ext, x->lab_len, 4); bzero_(&ext, 4);
            next_rec++;
        }
        if (x->has_ext) {
            bn(&ext, i, 4); bn(&ext, 12, 1); bzero_(&ext, 3); bn(&ext, x->in->lossy ? 0 : 1, 4); bn(&ext, x->valid_col >= 0 ? (uint32_t)x->valid_col : 0xFFFFFFFFu, 4); bn(&ext, x->count, 4);
            bn(&ext, x->recipe_off, 8); bn(&ext, x->recipe_len, 8); bn(&ext, x->recipe_crc, 4); bn(&ext, x->recipe_len, 4); bzero_(&ext, 4);
            next_rec++;
        }
    }
    /* records of one column are adjacent, columns in order */
    {
        uint8_t *s2 = (uint8_t *)malloc(ext.len ? ext.len : 1);
        if (!s2 || ext.bad) { free(s2); FAIL("out of memory"); }
        size_t at = 0;
        for (uint32_t i = 0; i < nw; i++)
            for (size_t k = 0; k < ext.len; k += 48) if (r32(ext.b + k) == i) { memcpy(s2 + at, ext.b + k, 48); at += 48; }
        if (at) memcpy(ext.b, s2, at);
        free(s2);
    }
    /* null counts of scalar columns */
    for (uint32_t i = 0; i < nw; i++) {
        WCol *x = &w[i];
        if (x->v3 < 0 || !x->in || x->valid_col < 0) continue;
        const V9TCol *s = &x->in->t;
        for (uint64_t r = 0; r < nrows; r++) if (s->valid && !s->valid[r]) x->null_count++;
    }

    {   /* header tables, metadata section, then everything that depends on the data start */
        uint64_t nsum = 0, maxname = 0; uint32_t maxdt = 0;
        for (uint32_t i = 0; i < nw; i++) { nsum += w[i].name_len; if (w[i].name_len > maxname) maxname = w[i].name_len; if (w[i].dtype > maxdt) maxdt = w[i].dtype; }
        unsigned iwc = nw <= 256 ? 0 : nw <= 65536 ? 1 : 2, nlwc = maxname <= 255 ? 0 : 1, dwc = maxdt <= 0xFF ? 0 : 2;
        unsigned iw = 1u << iwc, nlw = 1u << nlwc, dw = 1u << dwc;
        unsigned cwc = nw <= 255 ? 0 : nw <= 65535 ? 1 : 2, cw = 1u << cwc;
        uint64_t csz = (uint64_t)nw * (iw + nlw + dw), psz = (uint64_t)nw * (2 * cw + 11);
        uint64_t hlen = up(TABLES + 8 + csz + 8 + psz + 32, 8);
        if (hlen > MAX_HDR) FAIL("header is larger than 64 MiB");
        int docs = 0, has_valid = 0; uint32_t n_e = 0;
        for (uint32_t i = 0; i < nw; i++) {
            if (w[i].dtype == V4D_JSON || w[i].dtype == V4D_YAML) docs = 1;
            if (is_e(w[i].dtype)) n_e++;
            if (w[i].name_len >= 7 && !memcmp(w[i].name, "\0valid:", 7)) has_valid = 1;
        }

        qsort(regs.r, regs.n, sizeof *regs.r, reg_cmp);
        if (regs.bad) FAIL("out of memory");
        uint64_t len1 = 4 + 4 + nsum + (uint64_t)nw * iw, len2 = 64ull * nw, groups = (nrows + 65535) / 65536;
        int32_t clu = -1, permc = -1;
        if (opt->cluster_col >= 0) for (uint32_t i = 0; i < nw; i++) {
            if (w[i].in == &cols[opt->cluster_col]) clu = (int32_t)i;
            if (w[i].name_len == 5 && !memcmp(w[i].name, "\0perm", 5)) permc = (int32_t)i;
        }
        if (opt->cluster_col >= 0 && (clu < 0 || permc < 0)) FAIL("clustering needs the permutation column");
        uint64_t len3 = 24 + (clu >= 0 ? 8 : 0) + 16 * groups, len4 = 8 + ext.len, len5 = 48ull * regs.n;
        uint64_t lens[5] = {len1, len2, len3, len4, len5}, offs[5], pos = 16 + 5 * 32;
        for (int k = 0; k < 5; k++) { offs[k] = pos; pos += up(lens[k], 8); }
        uint64_t mlen = up(hlen + pos, 64) - hlen;
        if (mlen > MAX_META) FAIL("metadata section is larger than 256 MiB");
        uint64_t dstart = hlen + mlen;

        /* chunk directory offsets become absolute */
        for (uint32_t i = 0; i < nw; i++) {
            WCol *x = &w[i];
            if (!x->dir.len) continue;
            for (size_t at = 0; at < x->dir.len; at += 80) bpatch(&data, x->dir_off + at + 16, r64(x->dir.b + at + 16) + dstart, 8);
            bn(&x->rec, 2 | 16, 1); bn(&x->rec, x->dtype, 1); bn(&x->rec, x->itemw, 1); bn(&x->rec, 2, 1);
            bn(&x->rec, x->dir_off / 8, 4); bn(&x->rec, x->dir.len, 4); bzero_(&x->rec, 12);
            bn(&x->rec, crc_of(data.b + x->dir_off, x->dir.len), 4); bzero_(&x->rec, 12);
            if (x->dir_off / 8 > UINT32_MAX || x->dir.len > UINT32_MAX) FAIL("data region is too large");
        }

        /* master table: records, then arrays */
        bput(&master, "MLKP", 4); bn(&master, nw, 4); bzero_(&master, 8);
        uint64_t recs = 0;
        for (uint32_t i = 0; i < nw; i++) recs += w[i].rec.len;
        uint64_t apos = 16 + recs;
        for (uint32_t i = 0; i < nw; i++) {
            WCol *x = &w[i];
            if (x->arr.len) { if (apos > UINT32_MAX) FAIL("master table is too large"); bpatch(&x->rec, 44, apos, 4); apos += x->arr.len; }
            if (x->rec.bad || x->arr.bad) FAIL("out of memory");
            bput(&master, x->rec.b, x->rec.len);
        }
        for (uint32_t i = 0; i < nw; i++) bput(&master, w[i].arr.b, w[i].arr.len);

        /* metadata section */
        bput(&meta, "META", 4); bn(&meta, 1, 2); bn(&meta, 5, 2); bzero_(&meta, 8);
        for (int k = 0; k < 5; k++) { bn(&meta, (unsigned)k + 1, 4); bzero_(&meta, 4); bn(&meta, offs[k], 8); bn(&meta, lens[k], 8); bzero_(&meta, 8); }
        bput(&meta, "CNM4", 4);
        for (uint32_t i = 0; i < nw; i++) { bn(&meta, i, iw); bput(&meta, w[i].name, w[i].name_len); }
        bput(&meta, "cnm4", 4);
        bal(&meta, 8);
        for (uint32_t i = 0; i < nw; i++) {                      /* column metadata */
            WCol *x = &w[i];
            int coded = is_e(x->dtype);
            uint32_t flags = (x->valid_col >= 0 ? 1u : 0) | (coded ? 8u : 0) | (x->kind == 1 ? 16u : 0);
            uint32_t phys = 0;                                   /* version 3 dtype code of a scalar column */
            if (x->v3 >= 0) { uint64_t o = 0; for (int32_t j = 0; j < x->v3; j++) o += v.nlw + 2 + rn(v.coltab + o, v.nlw); phys = v.coltab[o + v.nlw] | ((uint32_t)v.coltab[o + v.nlw + 1] << 8); }
            bn(&meta, i, 4); bn(&meta, flags, 4); bn(&meta, nrows, 8); bn(&meta, x->null_count, 8); bn(&meta, x->n_blocks, 8); bn(&meta, x->raw_bytes, 8);
            {
                uint32_t first = 0, cnt = 0;
                for (size_t k = 0; k < ext.len; k += 48) { uint32_t ci = r32(ext.b + k); if (ci < i) first++; else if (ci == i) cnt++; }
                bn(&meta, cnt ? first : 0, 4); bn(&meta, cnt, 4);
            }
            bn(&meta, x->valid_col >= 0 ? (uint32_t)x->valid_col : 0xFFFFFFFFu, 4); bn(&meta, 0xFFFFFFFFu, 4); bn(&meta, phys, 8);
        }
        bn(&meta, nrows, 8); bn(&meta, 65536, 4); bn(&meta, groups, 4); bn(&meta, (uint32_t)permc, 4); bn(&meta, clu >= 0, 4);
        if (clu >= 0) { bn(&meta, clu, 4); bn(&meta, 0, 4); }
        for (uint64_t g = 0; g < groups; g++) { bn(&meta, g * 65536, 8); bn(&meta, nrows - g * 65536 < 65536 ? nrows - g * 65536 : 65536, 4); bn(&meta, 0, 4); }
        bal(&meta, 8);
        bput(&meta, "XTBL", 4); bn(&meta, next_rec, 4); bput(&meta, ext.b, ext.len); bal(&meta, 8);
        for (size_t k = 0; k < regs.n; k++) {
            uint8_t dg[32];
            v9_sha256(data.b + regs.r[k].off, regs.r[k].len, dg);
            bn(&meta, dstart + regs.r[k].off, 8); bn(&meta, regs.r[k].len, 8); bput(&meta, dg, 32);
        }
        if (meta.bad || meta.len > mlen) FAIL("internal: metadata size");
        bzero_(&meta, mlen - meta.len);
        if (meta.bad) FAIL("out of memory");
        bpatch(&meta, 8, crc_of(meta.b, meta.len), 4);

        bal(&data, 8);
        uint64_t dend = dstart + data.len, total = dend + master.len + FOOT;

        bput(&hdr, "VCL9", 4); bn(&hdr, 0x00004000u, 4);
        bn(&hdr, total, 8); bn(&hdr, hlen, 8); bzero_(&hdr, 32);
        bn(&hdr, nw, 8); bn(&hdr, nrows, 8);
        bn(&hdr, (dwc << 6) | (nlwc << 4) | (iwc << 2) | 2, 1); bn(&hdr, cwc, 1); bn(&hdr, opt->collection ? (opt->collection > 1 ? 3 : 2) : docs, 1);
        bn(&hdr, csz, 4); bn(&hdr, psz, 4); bn(&hdr, 0, 4);
        {   /* special-values table: that of the version 3 image, plus the NULL row for validity columns of the new kinds */
            uint8_t sp[36]; memcpy(sp, v.spec, 36);
            if (has_valid) sp[2] |= 1;
            bput(&hdr, sp, 36);
        }
        uint64_t coded_off = n_e ? dstart + coded_rel : 0;
        bn(&hdr, coded_off, 8); bn(&hdr, n_e ? data.len - coded_rel : 0, 8); bn(&hdr, coded_off, 8); bn(&hdr, 0, 4); bn(&hdr, 0, 4); bn(&hdr, n_e, 4); bn(&hdr, 0, 4);
        {
            uint8_t dg[32];
            if (hdr.bad) FAIL("out of memory");
            v9_sha256(meta.b, meta.len, dg);
            bn(&hdr, hlen, 8); bn(&hdr, mlen, 8); bput(&hdr, dg, 32);
        }
        bput(&hdr, "CTB4", 4);
        for (uint32_t i = 0; i < nw; i++) {
            uint32_t d = w[i].dtype;
            if (dw == 4 && d <= 0xFF) d = ((d >> 4) << 28) | (d & 15);
            bn(&hdr, i, iw); bn(&hdr, w[i].name_len, nlw); bn(&hdr, d, dw);
        }
        bput(&hdr, "ctb4", 4);
        bput(&hdr, "PTAB", 4);
        for (uint32_t i = 0; i < nw; i++) {
            WCol *x = &w[i];
            bn(&hdr, 1, cw); bn(&hdr, i, cw); bn(&hdr, x->kind, 1); bn(&hdr, x->enc, 1); bn(&hdr, x->kind ? (x->in->codec && x->in->kind == V4K_ARRAY ? x->in->codec : 0) : 255, 1); bn(&hdr, x->block_flag, 1);
            bn(&hdr, x->itemw, 1); bn(&hdr, x->kind ? 2 : 1, 1); bn(&hdr, x->v3 >= 0 ? v.ptab[(uint64_t)x->v3 * (2 * v.cw + 11) + 2 * v.cw + 6] : 0, 1); bn(&hdr, x->vpb, 4);
        }
        bput(&hdr, "ptab", 4);
        {
            uint8_t dg[32];
            v9_sha256(master.b, master.len, dg);
            bput(&hdr, dg, 32);
        }
        if (hdr.bad || hdr.len > hlen) FAIL("internal: header size");
        bzero_(&hdr, hlen - hdr.len);
        if (hdr.bad || master.bad || data.bad) FAIL("out of memory");
        {
            uint8_t dg[32];
            v9_sha256(hdr.b + 56, hlen - 56, dg);
            memcpy(hdr.b + 24, dg, 32);
        }
        bput(&out, hdr.b, hdr.len); bput(&out, meta.b, meta.len); bput(&out, data.b, data.len);
        bput(&out, master.b, master.len);                        /* records and arrays are multiples of 8 */
        size_t fat = out.len;
        bput(&out, "VCLF", 4); bn(&out, 4, 2); bn(&out, 0, 2); bn(&out, total, 8); bn(&out, hlen, 8); bn(&out, dstart, 8); bn(&out, dend, 8);
        bn(&out, dend, 8); bn(&out, master.len, 8);
        if (out.bad) FAIL("out of memory");
        bn(&out, crc_of(master.b, master.len), 4);
        bn(&out, crc_of(out.b + fat, 60), 4);
        bput(&out, "FLCVFCLV", 8);
        if (out.bad || out.len != total) FAIL("internal: file size");
    }
    free(ext.b);
    if (write_whole(path, out.b, out.len, err, errlen)) goto fail;
    rc = 0;
fail:
    if (w) for (uint32_t i = 0; i < nw; i++) { free(w[i].name); free(w[i].rec.b); free(w[i].arr.b); free(w[i].dir.b); }
    free(w); free(t3); free(img); free(tmp3); free(regs.r);
    free(data.b); free(meta.b); free(hdr.b); free(out.b); free(master.b);
    return rc;
}

/* ============================================================ reader ============================================================ */

typedef struct {
    const uint8_t *name; uint32_t name_len, dtype;
    int kind;                                   /* V4K_* */
    int32_t v3, valid_col;
    int is_validity;
    uint8_t pkind, enc, codec, blkflag, itemw, levels, lw; uint32_t vpb;
    const uint8_t *rec;                         /* master record(s) */
    uint32_t phys, scale;
    /* arrays and files */
    uint32_t elem, rank; uint64_t shape[8], N, total;       /* N: elements per stream row; total: stream rows */
    int has_recipe, ragged, doc_mode, coded_lossy; uint32_t count;
    const uint8_t *shapes; uint64_t *offs;      /* varying shape: dimensions and element offsets */
    /* array stream */
    uint64_t soff, slen, rpb, nb; uint64_t *starts; const uint8_t *crcs; uint32_t crc1;
    /* chunks */
    const uint8_t *dir;
    const uint8_t *labels; uint64_t labels_len;
    uint64_t blob_off, blob_len;
    uint64_t md_nulls, md_blocks, md_raw; uint32_t md_flags, md_ext, md_first, seen_ext, first_ext;
    /* caches */
    uint8_t *valid;
    uint32_t cached; uint8_t *tensor; GSRVQDataset *images;     /* one decoded chunk (cached = chunk + 1) */
} RCol;

typedef struct { uint64_t off, len; const uint8_t *sha; uint8_t *data; int checked; } RReg;

struct V4File {
    const uint8_t *mem; uint8_t *owned; int fd; uint64_t base, len;      /* the image: in memory, or at [base, base + len) of fd */
    uint8_t *head, *tail;                       /* [0, data start) and [master, end) */
    uint8_t *v3img; V9File *v3;
    uint32_t ncols; uint64_t nrows, dstart, dend, mlen, coded_off, coded_len;
    int mode, profile; int32_t cluster, perm;
    const uint8_t *master, *part3, *spec;
    uint32_t next_rec;
    RReg *regs; uint64_t nregs;
    RCol *cols;
};

static int src_read(const V4File *f, uint64_t off, uint64_t n, uint8_t *out) {
    if (!inr(off, n, f->len)) return -1;
    if (f->mem) { memcpy(out, f->mem + off, n); return 0; }
    uint64_t done = 0;
    while (done < n) {
        uint64_t k = n - done > (1u << 30) ? (1u << 30) : n - done;
        int64_t got = v9_pread(f->fd, out + done, (size_t)k, f->base + off + done);
        if (got <= 0) return -1;
        done += (uint64_t)got;
    }
    return 0;
}

static RReg *find_region(const V4File *f, uint64_t off, uint64_t len) {
    uint64_t lo = 0, hi = f->nregs;
    while (lo < hi) { uint64_t m = lo + (hi - lo) / 2; if (f->regs[m].off < off) lo = m + 1; else hi = m; }
    return lo < f->nregs && f->regs[lo].off == off && f->regs[lo].len == len ? &f->regs[lo] : NULL;
}

/* one data region: read into private memory once, hashed there, and only then handed out */
static const uint8_t *region(V4File *f, uint64_t off, uint64_t len, char *err, size_t errlen) {
    RReg *r = find_region(f, off, len);
    if (!r) { fail(err, errlen, "a region is not in the digest table"); return NULL; }
    if (r->data) return r->data;
    uint8_t *d = (uint8_t *)malloc(len ? len : 1);
    if (!d) { fail(err, errlen, "out of memory"); return NULL; }
    if (src_read(f, off, len, d)) { free(d); fail(err, errlen, "cannot read the file"); return NULL; }
    if (!SUMS_OFF) {
        uint8_t dg[32];
        v9_sha256(d, len, dg);
        if (memcmp(dg, r->sha, 32)) { free(d); fail(err, errlen, "data digest mismatch"); return NULL; }
    }
    r->data = d;
    return d;
}

void v4_close(V4File *f) {
    if (!f) return;
    if (f->v3) v9_close(f->v3);
    if (f->cols) for (uint32_t i = 0; i < f->ncols; i++) {
        RCol *c = &f->cols[i];
        free(c->starts); free(c->offs); free(c->valid); free(c->tensor);
        if (c->images) gs_rvq_dataset_close(c->images);
    }
    if (f->regs) for (uint64_t k = 0; k < f->nregs; k++) free(f->regs[k].data);
    if (!f->mem && f->fd >= 0) close(f->fd);
    free(f->regs); free(f->cols); free(f->v3img); free(f->head); free(f->tail); free(f->owned); free(f);
}
uint64_t v4_nrows(const V4File *f) { return f->nrows; }
uint32_t v4_ncols(const V4File *f) { return f->ncols; }
int v4_mode(const V4File *f) { return f->mode; }
int32_t v4_cluster(const V4File *f) { return f->cluster; }

int v4_col(const V4File *f, uint32_t i, V4Col *o) {
    if (i >= f->ncols) return -1;
    const RCol *c = &f->cols[i];
    memset(o, 0, sizeof *o);
    o->name = (const char *)c->name; o->name_len = c->name_len; o->kind = c->kind; o->dtype = c->dtype; o->elem = c->elem; o->rank = c->rank;
    memcpy(o->shape, c->shape, sizeof o->shape); o->v3_index = c->v3; o->has_valid = c->valid_col >= 0;
    o->codec = c->kind == V4K_ARRAY && c->pkind == 1 ? c->codec : 0; o->ragged = c->ragged; o->doc_mode = c->doc_mode;
    return 0;
}

int v4_labels(const V4File *f, uint32_t col, const uint8_t **blob, uint64_t *len) {
    if (col >= f->ncols || !f->cols[col].labels) return -1;
    *blob = f->cols[col].labels; *len = f->cols[col].labels_len;
    return 0;
}

int v4_blob(V4File *f, uint32_t col, const uint8_t **blob, uint64_t *len, char *err, size_t errlen) {
    if (col >= f->ncols || f->cols[col].kind != V4K_BLOB) return fail(err, errlen, "not a blob column");
    const RCol *c = &f->cols[col];
    if (!(*blob = region(f, f->dstart + c->blob_off, c->blob_len, err, errlen))) return -1;
    *len = c->blob_len;
    return 0;
}

/* one block of an array stream, checked and decoded into out */
static int read_block(const RCol *c, const uint8_t *stream, uint64_t b, uint8_t *out, char *err, size_t errlen) {
    uint32_t isz = elem_size(c->elem);
    uint64_t r0 = b * c->rpb, nr = c->total - r0 < c->rpb ? c->total - r0 : c->rpb, len = nr * c->N * isz;
    const uint8_t *src = stream + c->starts[b];
    uint64_t stored = c->starts[b + 1] - c->starts[b];
    uint32_t crc = c->nb > 1 ? r32(c->crcs + 4 * b) : c->crc1;
    if (!SUMS_OFF && crc_of(src, stored) != crc) return fail(err, errlen, "block CRC mismatch");
    uint8_t *tmp = NULL;
    const uint8_t *pl = src;
    if (stored != len) {
        tmp = (uint8_t *)malloc(len);
        if (!tmp) return fail(err, errlen, "out of memory");
        if (v9z_decompress(tmp, len, src, stored) != 0) { free(tmp); return fail(err, errlen, "bad compressed block"); }
        pl = tmp;
    }
    if (c->enc & 0x10) {
        uint64_t cnt = len / isz;
        for (uint32_t k = 0; k < isz; k++) for (uint64_t i = 0; i < cnt; i++) out[i * isz + k] = pl[k * cnt + i];
    } else memcpy(out, pl, len);
    free(tmp);
    return 0;
}

static int read_stream(V4File *f, const RCol *c, uint64_t row0, uint64_t n, uint8_t *out, char *err, size_t errlen) {
    uint64_t row_bytes = c->N * elem_size(c->elem), cap = c->rpb * row_bytes, done = 0;
    uint8_t *blk = NULL;
    const uint8_t *stream = region(f, f->dstart + c->soff, c->slen, err, errlen);
    if (!stream) return -1;
    while (done < n) {
        uint64_t r = row0 + done, b = r / c->rpb, first = b * c->rpb;
        uint64_t nr = c->total - first < c->rpb ? c->total - first : c->rpb;
        uint64_t take = first + nr - r; if (take > n - done) take = n - done;
        if (r == first && take == nr) { if (read_block(c, stream, b, out + done * row_bytes, err, errlen)) goto fail; }
        else {
            if (!blk && !(blk = (uint8_t *)malloc(cap))) FAIL("out of memory");
            if (read_block(c, stream, b, blk, err, errlen)) goto fail;
            memcpy(out + done * row_bytes, blk + (r - first) * row_bytes, take * row_bytes);
        }
        done += take;
    }
    free(blk);
    return 0;
fail:
    free(blk);
    return -1;
}

/* validity of a column as nrows bytes, kept; NULL with *err set on failure; only call when c->valid_col >= 0 */
static const uint8_t *validity(V4File *f, RCol *c, char *err, size_t errlen) {
    if (c->valid) return c->valid;
    const RCol *h = &f->cols[c->valid_col];
    uint8_t *v = (uint8_t *)malloc(f->nrows);
    if (!v) { fail(err, errlen, "out of memory"); return NULL; }
    if (h->v3 >= 0) {
        V9File *v3 = v4_scalars(f, err, errlen);
        if (!v3 || v9_read_column(v3, (uint32_t)h->v3, v, f->nrows, err, errlen)) { free(v); return NULL; }
    } else if (read_stream(f, h, 0, f->nrows, v, err, errlen)) { free(v); return NULL; }
    for (uint64_t r = 0; r < f->nrows; r++) if (v[r] > 1) { free(v); fail(err, errlen, "validity value is not 0 or 1"); return NULL; }
    return c->valid = v;
}

int v4_valid(V4File *f, uint32_t col, uint8_t *out, char *err, size_t errlen) {
    if (col >= f->ncols) return fail(err, errlen, "no such column");
    RCol *c = &f->cols[col];
    if (c->valid_col < 0) { memset(out, 1, f->nrows); return 0; }
    const uint8_t *v = validity(f, c, err, errlen);
    if (!v) return -1;
    memcpy(out, v, f->nrows);
    return 0;
}

static uint64_t row_elems(const RCol *c, uint64_t row) { return c->ragged ? c->offs[row + 1] - c->offs[row] : c->N; }

int v4_shape(V4File *f, uint32_t col, uint64_t row, uint64_t *shape8, char *err, size_t errlen) {
    if (col >= f->ncols || f->cols[col].kind != V4K_ARRAY || row >= f->nrows) return fail(err, errlen, "not a row of an array column");
    const RCol *c = &f->cols[col];
    for (unsigned k = 0; k < 8; k++) shape8[k] = k >= c->rank ? 0 : c->ragged ? r32(c->shapes + 4 * (row * c->rank + k)) : c->shape[k];
    return 0;
}

/* ---- chunks ---- */
typedef struct { uint64_t row0, off, len, alen, crc_off; uint32_t n, units; const uint8_t *ck; } Chunk;

static int chunk_of(V4File *f, const RCol *c, uint64_t row, uint32_t *index, Chunk *k, char *err, size_t errlen) {
    uint32_t lo = 0, hi = c->count;                               /* the last chunk with row_start <= row */
    while (hi - lo > 1) { uint32_t m = lo + (hi - lo) / 2; if (r64(c->dir + 80ull * m) <= row) lo = m; else hi = m; }
    const uint8_t *e = c->dir + 80ull * lo;
    *index = lo; k->row0 = r64(e); k->n = r32(e + 8); k->off = r64(e + 16); k->len = r64(e + 24); k->units = r32(e + 44);
    if (!(k->ck = region(f, k->off, k->len, err, errlen))) return -1;
    const uint8_t *ck = k->ck;
    unsigned used = e[48];
    if (k->len < 32 || memcmp(ck, "VCCK", 4) || r16(ck + 4) != 1 || ck[6] != used || ck[7] != (used == 5) || r32(ck + 24) || (!SUMS_OFF && crc_of(ck, 28) != r32(ck + 28)))
        return fail(err, errlen, "bad chunk header");
    k->alen = r64(ck + 8); k->crc_off = r32(ck + 16);
    if (r32(ck + 20) != k->units || k->alen > k->len - 32 || k->crc_off != up(32 + k->alen, 8) || !inr(k->crc_off, 4ull * k->units, k->len))
        return fail(err, errlen, "bad chunk extents");
    return 0;
}

/* representation B: the chunk that holds `row` decoded (tensor) or opened (images) */
static int load_coded(V4File *f, RCol *c, uint64_t row, Chunk *k, char *err, size_t errlen) {
    uint32_t idx;
    if (chunk_of(f, c, row, &idx, k, err, errlen)) return -1;
    if (c->cached == idx + 1) return 0;
    free(c->tensor); c->tensor = NULL;
    if (c->images) { gs_rvq_dataset_close(c->images); c->images = NULL; }
    c->cached = 0;
    const uint8_t *arc = k->ck + 32;
    if (!SUMS_OFF && crc_of(arc, k->alen) != r32(k->ck + k->crc_off)) return fail(err, errlen, "archive CRC mismatch");
    if (!k->alen) return c->codec == V4C_IMAGE ? (c->cached = idx + 1, 0) : fail(err, errlen, "empty archive");
    if (c->codec == V4C_TENSOR) {
        uint32_t isz = elem_size(c->elem);
        uint64_t bytes = (uint64_t)k->n * c->N * isz;
        if (bytes > v9_get_default_limit()) return fail(err, errlen, "chunk is larger than the size limit");
        GSRVTReader *r = NULL;
        GSRVTInfo in;
        if (gsrvt_open_memory(arc, k->alen, &r) != GSRVT_OK) return fail(err, errlen, "bad tensor archive");
        int ok = gsrvt_get_info(r, &in) == GSRVT_OK && in.seq_len == 1 && in.dtype == gs_dtype(c->elem) && in.rank == c->rank + 1 && in.shape[0] == k->n;
        for (uint32_t d = 0; ok && d < c->rank; d++) ok = in.shape[d + 1] == c->shape[d];
        if (ok && (c->tensor = (uint8_t *)malloc(bytes))) ok = gsrvt_read_step(r, 0, c->tensor, bytes) == GSRVT_OK;
        else ok = 0;
        gsrvt_close(r);
        if (!ok) { free(c->tensor); c->tensor = NULL; return fail(err, errlen, "bad tensor archive"); }
    } else if (gs_rvq_dataset_open_memory(arc, k->alen, &c->images) != GSRVQ_OK) return fail(err, errlen, "bad image archive");
    c->cached = idx + 1;
    return 0;
}

int v4_read_rows(V4File *f, uint32_t col, uint64_t row0, uint64_t n, void *out_, uint64_t cap, uint64_t *size, char *err, size_t errlen) {
    uint8_t *out = (uint8_t *)out_;
    if (col >= f->ncols || f->cols[col].kind != V4K_ARRAY) return fail(err, errlen, "not an array column");
    RCol *c = &f->cols[col];
    if (!inr(row0, n, f->nrows)) return fail(err, errlen, "rows out of range");
    uint32_t isz = elem_size(c->elem);
    uint64_t elems, lim = v9_get_default_limit();
    if (c->ragged) elems = c->offs[row0 + n] - c->offs[row0];
    else { if (n && c->N > lim / isz / n) return fail(err, errlen, "result is larger than the size limit"); elems = n * c->N; }
    if (elems > lim / isz) return fail(err, errlen, "result is larger than the size limit");
    *size = elems * isz;
    if (!out) return 0;
    if (cap < elems * isz) return fail(err, errlen, "output buffer is too small");
    if (c->pkind == 0) return read_stream(f, c, c->ragged ? c->offs[row0] : row0, c->ragged ? elems : n, out, err, errlen);
    const uint8_t *valid = NULL;
    if (c->valid_col >= 0 && !(valid = validity(f, c, err, errlen))) return -1;
    for (uint64_t r = row0; r < row0 + n; r++) {
        Chunk k;
        uint64_t bytes = row_elems(c, r) * isz;
        if (load_coded(f, c, r, &k, err, errlen)) return -1;
        if (valid && !valid[r]) memset(out, 0, bytes);
        else if (c->codec == V4C_TENSOR) memcpy(out, c->tensor + (r - k.row0) * c->N * isz, bytes);
        else {
            uint64_t idx = 0;                                     /* the archive holds the present rows of the chunk */
            if (valid) for (uint64_t q = k.row0; q < r; q++) idx += valid[q];
            else idx = r - k.row0;
            GSRVQImageInfo in;
            uint64_t sh[8];
            if (v4_shape(f, col, r, sh, err, errlen)) return -1;
            if (!c->images || gs_rvq_dataset_get_info(c->images, idx, &in) != GSRVQ_OK || in.height != sh[0] || in.width != sh[1] || in.channels != (c->rank == 3 ? sh[2] : 1) ||
                gs_rvq_dataset_read_image(c->images, idx, out, bytes) != GSRVQ_OK)
                return fail(err, errlen, "bad image in the archive");
        }
        out += bytes;
    }
    return 0;
}

int v4_item(V4File *f, uint32_t col, uint64_t row, uint8_t **out, uint64_t *len, uint32_t *fmt, char *err, size_t errlen) {
    *out = NULL; *len = 0; *fmt = 0;
    if (col >= f->ncols || f->cols[col].kind != V4K_FILES) return fail(err, errlen, "not a file or document column");
    if (row >= f->nrows) return fail(err, errlen, "row out of range");
    RCol *c = &f->cols[col];
    Chunk kk; uint32_t index;
    if (chunk_of(f, c, row, &index, &kk, err, errlen)) return -1;
    const uint8_t *ck = kk.ck;
    uint32_t n = kk.n;
    uint64_t alen = kk.alen;
    if (kk.units != n || alen < 24ull * n) return fail(err, errlen, "bad chunk extents");
    const uint8_t *tab = ck + 32;
    int any_pipe = 0;
    for (uint32_t i = 0; i < n; i++) { const uint8_t *x = tab + 24ull * i; if (x[14] > 1 || x[15] > 1) return fail(err, errlen, "bad item flags"); if (x[14]) any_pipe = 1; }
    if (any_pipe && f->profile == 0) return fail(err, errlen, "compressed data needs profile 1");
    uint64_t pay = 24ull * n + (any_pipe ? 4ull * n : 0);
    if (pay > alen) return fail(err, errlen, "bad chunk extents");
    uint64_t k = row - kk.row0;
    const uint8_t *it = tab + 24ull * k;
    uint64_t po = r64(it), stored = r32(it + 8), raw = any_pipe ? r32(tab + 24ull * n + 4 * k) : stored;
    unsigned format = r16(it + 12), pipe = it[14];
    if (format > 255 || !inr(po, stored, alen - pay) || raw > MAX_ITEM || (!pipe && raw != stored)) return fail(err, errlen, "bad item");
    if (c->valid_col >= 0) {
        const uint8_t *valid = validity(f, c, err, errlen);
        if (!valid) return -1;
        if (!valid[row]) return stored || format ? fail(err, errlen, "a null row holds a value") : 0;
    }
    const uint8_t *src = ck + 32 + pay + po;
    if (!SUMS_OFF && crc_of(src, stored) != r32(ck + kk.crc_off + 4 * k)) return fail(err, errlen, "item CRC mismatch");
    if (raw > v9_get_default_limit()) return fail(err, errlen, "value is larger than the size limit");
    uint8_t *o = (uint8_t *)malloc(raw ? raw : 1);
    if (!o) return fail(err, errlen, "out of memory");
    if (pipe) { if (v9z_decompress(o, raw, src, stored) != 0) { free(o); return fail(err, errlen, "bad compressed item"); } }
    else memcpy(o, src, raw);
    if (!SUMS_OFF && xxh64(o, raw) != r64(it + 16)) { free(o); return fail(err, errlen, "item hash mismatch"); }
    if ((c->dtype == V4D_JSON && format != 48) || (c->dtype == V4D_YAML && format != 49) || ((c->dtype == V4D_JSON || c->dtype == V4D_YAML) && !utf8_ok(o, raw))) {
        free(o); return fail(err, errlen, "bad document");
    }
    *out = o; *len = raw; *fmt = format;
    return 0;
}

static V4File *open_common(V4File *f, int profile, char *err, size_t errlen) {
    uint8_t ft[FOOT];
    f->profile = profile; f->cluster = -1; f->perm = -1;
    uint64_t len = f->len;
    if (profile < 0 || profile > 2) FAIL("profile must be 0, 1 or 2");
    if (len < TABLES + 8 + 32 + FOOT) FAIL("truncated file");
    if (src_read(f, len - FOOT, FOOT, ft)) FAIL("cannot read the file");
    if (memcmp(ft + 64, "FLCVFCLV", 8) || memcmp(ft, "VCLF", 4)) FAIL("bad footer");
    if (!SUMS_OFF && crc_of(ft, 60) != r32(ft + 60)) FAIL("footer CRC mismatch");
    if (r16(ft + 4) != 4 || r16(ft + 6)) FAIL("not a version 4 file");
    uint64_t fsize = r64(ft + 8), hlen = r64(ft + 16), dstart = r64(ft + 24), dend = r64(ft + 32), moff = r64(ft + 40), mlen = r64(ft + 48);
    if (fsize != len || hlen % 8 || hlen < TABLES + 8 + 32 || hlen > MAX_HDR || dstart % 8 || dstart < hlen || dstart - hlen > MAX_META || dend < dstart || moff != dend || moff % 8 || mlen < 16 || mlen % 8 ||
        moff > len - FOOT || mlen != len - FOOT - moff || dstart > dend || mlen > MAX_META) FAIL("bad extents");
    f->dstart = dstart; f->dend = dend; f->mlen = mlen;
    f->head = (uint8_t *)malloc(dstart); f->tail = (uint8_t *)malloc(mlen);
    if (!f->head || !f->tail) FAIL("out of memory");
    if (src_read(f, 0, dstart, f->head) || src_read(f, moff, mlen, f->tail)) FAIL("cannot read the file");
    const uint8_t *buf = f->head, *master = f->tail;
    f->master = master;
    if (!SUMS_OFF && crc_of(master, mlen) != r32(ft + 56)) FAIL("master CRC mismatch");
    if (memcmp(buf, "VCL9", 4) || r32(buf + 4) != 0x00004000u) FAIL("bad magic or header flags");
    if (r64(buf + 8) != len || r64(buf + 16) != hlen) FAIL("header disagrees with footer");
    uint8_t dg[32];
    v9_sha256(buf + 56, hlen - 56, dg);
    if (!SUMS_OFF && memcmp(dg, buf + 24, 32)) FAIL("header checksum mismatch");
    uint64_t nc = r64(buf + 56), nrows = r64(buf + 64);
    if (!nc || nc > (1u << 20) || !nrows || nrows >= (1ull << 32)) FAIL("empty or too large table");
    f->nrows = nrows;
    unsigned cm = buf[72];
    if ((cm & 3) != 2) FAIL("bad column magic");
    unsigned iw = 1u << ((cm >> 2) & 3), nlw = 1u << ((cm >> 4) & 3), dw = 1u << ((cm >> 6) & 3);
    if (buf[73] > 3) FAIL("bad partition flag");
    unsigned cw = 1u << buf[73];
    f->mode = buf[74];
    if (f->mode > 3) FAIL("unknown content mode %d", f->mode);
    uint64_t csz = r32(buf + 75), psz = r32(buf + 79);
    if (r32(buf + 83)) FAIL("transform tables are not supported in version 4");
    const uint8_t *spec = buf + 87;
    f->spec = spec;
    if (spec[1] != 0x5C) FAIL("bad special-values magic");
    uint64_t coded_off = r64(buf + 123), coded_len = r64(buf + 131), cbdir_off = r64(buf + 139);
    uint32_t cbn = r32(buf + 147), cbcrc = r32(buf + 151), n_e = r32(buf + 155), cflags = r32(buf + 159);
    if (cbn || cbcrc || cflags || cbdir_off != coded_off) FAIL("codebooks are not supported");
    if (n_e) { if (coded_off % 64 || coded_off < dstart || !inr(coded_off, coded_len, dend)) FAIL("bad coded region"); }
    else if (coded_off || coded_len) FAIL("bad coded region");
    f->coded_off = coded_off; f->coded_len = coded_len;
    uint64_t meta_off = r64(buf + 163), meta_len = r64(buf + 171);
    if (meta_off != hlen || meta_len % 8 || meta_len != dstart - hlen || meta_len < 16 + 5 * 32) FAIL("bad metadata extents");
    const uint8_t *meta = buf + hlen;
    v9_sha256(meta, meta_len, dg);
    if (!SUMS_OFF && memcmp(dg, buf + 179, 32)) FAIL("metadata checksum mismatch");

    /* header tables */
    if (csz != nc * (uint64_t)(iw + nlw + dw) || psz != nc * (2ull * cw + 11)) FAIL("bad table sizes");
    uint64_t q = TABLES;
    if (!inr(q, 8 + csz + 8 + psz + 32, hlen)) FAIL("header too short");
    if (memcmp(buf + q, "CTB4", 4) || memcmp(buf + q + 4 + csz, "ctb4", 4)) FAIL("bad column table markers");
    const uint8_t *ctab = buf + q + 4;
    q += 8 + csz;
    if (memcmp(buf + q, "PTAB", 4) || memcmp(buf + q + 4 + psz, "ptab", 4)) FAIL("bad partition table markers");
    const uint8_t *ptab = buf + q + 4;
    q += 8 + psz;
    v9_sha256(master, mlen, dg);
    if (!SUMS_OFF && memcmp(dg, buf + q, 32)) FAIL("master checksum mismatch");
    for (uint64_t i = q + 32; i < hlen; i++) if (buf[i]) FAIL("non-zero header padding");

    /* metadata parts */
    const uint8_t *part[5]; uint64_t plen[5];
    {
        if (memcmp(meta, "META", 4) || r16(meta + 4) != 1 || r16(meta + 6) != 5 || r32(meta + 12)) FAIL("bad metadata header");
        if (!SUMS_OFF) {
            uint32_t c = (uint32_t)crc32(0, NULL, 0); const uint8_t z[4] = {0};
            c = (uint32_t)crc32(c, meta, 8); c = (uint32_t)crc32(c, z, 4); c = (uint32_t)crc32(c, meta + 12, (uInt)(meta_len - 12));
            if (c != r32(meta + 8)) FAIL("metadata CRC mismatch");
        }
        uint64_t pos = 16 + 5 * 32;
        for (int k = 0; k < 5; k++) {
            const uint8_t *d = meta + 16 + 32 * k;
            uint64_t o = r64(d + 8), n = r64(d + 16);
            if (r32(d) != (uint32_t)k + 1 || r32(d + 4) || r64(d + 24) || o != pos || !inr(o, n, meta_len)) FAIL("bad metadata directory");
            part[k] = meta + o; plen[k] = n;
            pos = up(o + n, 8);
            if (pos > meta_len) FAIL("bad metadata directory");
            for (uint64_t i = o + n; i < pos; i++) if (meta[i]) FAIL("non-zero metadata padding");
        }
        for (uint64_t i = pos; i < meta_len; i++) if (meta[i]) FAIL("non-zero metadata padding");
    }
    if (nc > plen[1] / 64) FAIL("bad column metadata size");
    f->cols = (RCol *)calloc(nc, sizeof(RCol));
    if (!f->cols) FAIL("out of memory");
    f->ncols = (uint32_t)nc;
    /* column table and names */
    {
        if (plen[0] < 8 || memcmp(part[0], "CNM4", 4) || memcmp(part[0] + plen[0] - 4, "cnm4", 4)) FAIL("bad names table markers");
        uint64_t o = 4, end = plen[0] - 4;
        for (uint32_t i = 0; i < nc; i++) {
            RCol *c = &f->cols[i];
            const uint8_t *r = ctab + (uint64_t)i * (iw + nlw + dw);
            uint64_t id = rn(r, iw), ln = rn(r + iw, nlw);
            c->dtype = widen_get(r + iw + nlw, dw);
            c->v3 = -1; c->valid_col = -1;
            if (id != i || !ln || ln > MAX_NAME || !dtype_known(c->dtype)) FAIL("bad column entry %u", i);
            if (!inr(o, iw + ln, end) || rn(part[0] + o, iw) != i) FAIL("bad names table");
            c->name = part[0] + o + iw; c->name_len = (uint32_t)ln;
            o += iw + ln;
            if (!utf8_ok(c->name, ln)) FAIL("column name is not UTF-8");
        }
        if (o != end) FAIL("names table size mismatch");
        uint32_t m = 2; while (m < 2 * nc) m *= 2;
        uint32_t *set = (uint32_t *)calloc(m, 4);
        if (!set) FAIL("out of memory");
        for (uint32_t i = 0; i < nc; i++) {
            const RCol *c = &f->cols[i];
            uint64_t h = xxh64(c->name, c->name_len) & (m - 1);
            while (set[h]) {
                const RCol *d = &f->cols[set[h] - 1];
                if (d->name_len == c->name_len && !memcmp(d->name, c->name, c->name_len)) { free(set); FAIL("duplicate column name"); }
                h = (h + 1) & (m - 1);
            }
            set[h] = i + 1;
        }
        free(set);
    }
    for (uint32_t i = 0; i < nc; i++) {                           /* partition entries */
        RCol *c = &f->cols[i];
        const uint8_t *p = ptab + (uint64_t)i * (2 * cw + 11);
        if (rn(p, cw) != 1 || rn(p + cw, cw) != i) FAIL("bad partition entry %u", i);
        p += 2 * cw;
        c->pkind = p[0]; c->enc = p[1]; c->codec = p[2]; c->blkflag = p[3]; c->itemw = p[4]; c->levels = p[5]; c->lw = p[6]; c->vpb = r32(p + 7);
        if (c->pkind > 1) FAIL("unsupported partition kind");
    }
    if (plen[1] != 64 * nc) FAIL("bad column metadata size");
    for (uint32_t i = 0; i < nc; i++) {
        RCol *c = &f->cols[i];
        const uint8_t *r = part[1] + 64ull * i;
        uint32_t vc = r32(r + 48);
        if (r32(r) != i || r64(r + 8) != nrows || r32(r + 52) != 0xFFFFFFFFu) FAIL("bad column metadata row %u", i);
        c->md_flags = r32(r + 4); c->md_nulls = r64(r + 16); c->md_blocks = r64(r + 24); c->md_raw = r64(r + 32); c->md_ext = r32(r + 44); c->md_first = r32(r + 40);
        if (vc != 0xFFFFFFFFu) { if (vc >= nc || vc == i) FAIL("bad validity column"); c->valid_col = (int32_t)vc; }
        if (c->md_nulls > nrows || (c->md_nulls && c->valid_col < 0 && c->dtype != 0x43)) FAIL("bad null count");
        uint64_t ph = r64(r + 56);
        if (ph >> 16) FAIL("bad stored dtype");
        c->phys = (uint32_t)(ph & 0xFF); c->scale = (uint32_t)(ph >> 8);
        uint32_t want = (c->valid_col >= 0 ? 1u : 0) | (is_e(c->dtype) ? 8u : 0) | (c->pkind == 1 ? 16u : 0);
        if (c->md_flags != want) FAIL("column metadata flags do not match");
    }
    {   /* row metadata */
        uint64_t groups = (nrows + 65535) / 65536;
        const uint8_t *p = part[2];
        if (plen[2] < 24) FAIL("bad row metadata");
        uint32_t ncl = r32(p + 20), perm = r32(p + 16);
        if (ncl > 1 || plen[2] != 24 + 8ull * ncl + 16 * groups || r64(p) != nrows || r32(p + 8) != 65536 || r32(p + 12) != groups) FAIL("bad row metadata");
        if (ncl) {
            uint32_t cc = r32(p + 24);
            if (cc >= nc || perm >= nc || r32(p + 28)) FAIL("bad clustering columns");
            const RCol *pc = &f->cols[perm];
            if (pc->name_len != 5 || memcmp(pc->name, "\0perm", 5) || pc->dtype != 0x52) FAIL("bad permutation column");
            f->cluster = (int32_t)cc; f->perm = (int32_t)perm;
        } else if (perm != 0xFFFFFFFFu) FAIL("bad row metadata");
        for (uint64_t g = 0; g < groups; g++) {
            const uint8_t *e = p + 24 + 8ull * ncl + 16 * g;
            if (r64(e) != g * 65536 || r32(e + 8) != (nrows - g * 65536 < 65536 ? nrows - g * 65536 : 65536) || r32(e + 12)) FAIL("bad row group");
        }
    }
    /* digest table: regions in order, inside the data section */
    {
        if (plen[4] % 48) FAIL("bad digest table");
        f->nregs = plen[4] / 48;
        f->regs = (RReg *)calloc(f->nregs ? f->nregs : 1, sizeof *f->regs);
        if (!f->regs) FAIL("out of memory");
        uint64_t pos = dstart, total = 0;
        for (uint64_t k = 0; k < f->nregs; k++) {
            const uint8_t *e = part[4] + 48 * k;
            uint64_t o = r64(e), n = r64(e + 8);
            if (o < pos || !n || !inr(o, n, dend)) FAIL("bad digest region");
            f->regs[k].off = o; f->regs[k].len = n; f->regs[k].sha = e + 16;
            pos = o + n; total += n;
        }
        if (total > len) FAIL("bad digest table");
    }
#define NEED(off_, len_) do { if ((len_) && !find_region(f, (off_), (len_))) FAIL("a region is not in the digest table"); } while (0)
    /* extension records: kinds 12 and 19 are read here, the others belong to the scalar columns */
    if (plen[3] < 8 || memcmp(part[3], "XTBL", 4) || plen[3] != 8 + 48ull * r32(part[3] + 4)) FAIL("bad extension section");
    f->part3 = part[3];
    f->next_rec = r32(part[3] + 4);
    if (f->next_rec > 8ull * nc) FAIL("too many extension records");
    for (uint32_t k = 0; k < f->next_rec; k++) {
        const uint8_t *r = part[3] + 8 + 48ull * k;
        uint32_t ci = r32(r), vi = r32(r + 12);
        uint64_t bo = r64(r + 20), bl = r64(r + 28);
        if (ci >= nc || (vi != V9_NO_COL && vi >= nc) || vi == ci || !inr(bo, bl, dend - dstart) || bo % 8) FAIL("bad extension record");
        if (k && ci < r32(r - 48)) FAIL("extension records are not in column order");
        RCol *c = &f->cols[ci];
        if (!c->seen_ext++) c->first_ext = k;
        NEED(dstart + bo, bl);
        if (r[4] == 12) {
            if (c->has_recipe || !is_e(c->dtype) || c->dtype == V4D_NOMINAL || c->dtype == V4D_ORDINAL) FAIL("unexpected recipe");
            if (r[5] || r[6] || r[7] || r32(r + 8) > 1 || r32(r + 44) || r32(r + 40) != bl) FAIL("bad recipe record");
            const uint8_t *b = region(f, dstart + bo, bl, err, errlen);
            if (!b) goto fail;
            if (!SUMS_OFF && crc_of(b, bl) != r32(r + 36)) FAIL("recipe CRC mismatch");
            if ((vi == V9_NO_COL ? -1 : (int32_t)vi) != c->valid_col) FAIL("recipe and column metadata disagree on validity");
            c->has_recipe = 1; c->count = r32(r + 16); c->coded_lossy = !r32(r + 8);
            if (bl == 32) {                                       /* documents and blob columns */
                uint64_t po = r64(b + 8), pl = r64(b + 16);
                if (b[1] != (c->dtype == V4D_YAML) || r16(b + 2) || r32(b + 4) || r64(b + 24)) FAIL("bad document or blob recipe");
                if (b[0] == 0) {
                    if ((c->dtype != V4D_JSON && c->dtype != V4D_YAML) || po || pl) FAIL("bad document recipe");
                    c->kind = V4K_FILES;
                    c->count = r32(r + 16);
                } else {
                    int doc = c->dtype == V4D_JSON || c->dtype == V4D_YAML;
                    if (b[0] > 2 || (!doc && (b[0] != 1 || (c->dtype != V4D_TABLE && c->dtype != V4D_AV))) || !pl || !inr(po, pl, dend - dstart)) FAIL("bad blob recipe");
                    NEED(dstart + po, pl);
                    c->kind = V4K_BLOB; c->blob_off = po; c->blob_len = pl; c->doc_mode = doc ? b[0] : 0;
                }
            } else {
                if (bl < 144 || r16(b) != 1 || b[2] != (c->dtype & 15) || b[5] || b[6] || b[7]) FAIL("bad recipe");
                unsigned mode = b[129];
                uint64_t el = r64(b + 8);
                if (el > 0xFF) FAIL("bad element type");
                c->elem = (uint32_t)el;
                if (mode == 4 || mode == 0) {
                    c->kind = V4K_ARRAY; c->rank = b[3]; c->ragged = !b[4];
                    if (b[4] > 1 || !rank_ok(c->dtype, c->rank) || !elem_ok(c->dtype, c->elem)) FAIL("bad array recipe");
                    if (mode == 4 ? c->count || c->pkind : c->pkind != 1 || (c->codec == V4C_IMAGE ? c->dtype != V4D_IMAGE || c->elem != 0x50 : c->codec != V4C_TENSOR || c->ragged || c->rank > 7 || c->dtype == V4D_IMAGE || c->dtype == V4D_VIDEO)) FAIL("bad array recipe");
                    c->N = 1;
                    for (uint32_t d = 0; d < 8; d++) {
                        c->shape[d] = r64(b + 16 + 8 * d);
                        if (d >= c->rank || c->ragged) { if (c->shape[d]) FAIL("bad shape"); continue; }
                        if (!c->shape[d] || c->shape[d] > MAX_ROW_BYTES / c->N) FAIL("bad shape");
                        c->N *= c->shape[d];
                    }
                    if (c->N * elem_size(c->elem) > MAX_ROW_BYTES) FAIL("one row is too large");
                    c->total = nrows;
                    if (c->ragged) {
                        if (nrows > (1u << 24) || bl != 144 + 4ull * c->rank * nrows) FAIL("bad shape table");
                        c->shapes = b + 144;
                        c->offs = (uint64_t *)malloc((nrows + 1) * 8);
                        if (!c->offs) FAIL("out of memory");
                        uint64_t tot = 0;
                        for (uint64_t row = 0; row < nrows; row++) {
                            uint64_t n = 1;
                            c->offs[row] = tot;
                            for (uint32_t d = 0; d < c->rank; d++) if (__builtin_mul_overflow(n, (uint64_t)r32(c->shapes + 4 * (row * c->rank + d)), &n) || n > (1ull << 34)) FAIL("bad shape table");
                            tot += n;
                            if (tot > (1ull << 34)) FAIL("bad shape table");
                        }
                        c->offs[nrows] = tot;
                        c->N = 1; c->total = tot;
                        if (!tot) FAIL("empty array column");
                    } else if (bl != 144) FAIL("bad recipe length");
                } else if (mode == 5) {
                    c->kind = V4K_FILES; c->rank = 1;
                    if (bl != 144 || !files_ok(c->dtype) || c->elem != (c->dtype == V4D_AUDIO ? 0x41u : 0x50u) || b[3] != 1 || b[4]) FAIL("bad file recipe");
                    for (uint32_t d = 0; d < 8; d++) if (r64(b + 16 + 8 * d)) FAIL("bad shape");
                } else FAIL("unsupported codec mode %u", mode);
            }
        } else if (r[4] == 19) {
            uint32_t cnt, lw; uint64_t mx;
            if (c->labels || (c->dtype != V4D_NOMINAL && c->dtype != V4D_ORDINAL)) FAIL("unexpected label table");
            if (r[5] || r[6] || r[7] || vi != V9_NO_COL || r32(r + 44) || r32(r + 40) != bl) FAIL("bad label record");
            const uint8_t *b = region(f, dstart + bo, bl, err, errlen);
            if (!b) goto fail;
            if (!SUMS_OFF && crc_of(b, bl) != r32(r + 36)) FAIL("label table CRC mismatch");
            if (labels_check(b, bl, &cnt, &lw, &mx, err, errlen)) goto fail;
            if (cnt != r32(r + 16) || r32(r + 8) != (lw | ((uint32_t)b[5] << 8) | (1u << 16)) || c->phys != (lw == 1 ? 5 : 6) || mx >= (1ull << (8 * lw))) FAIL("label record does not match its table");
            c->labels = b; c->labels_len = bl; c->kind = V4K_LABELS;
        }
    }
    for (uint32_t i = 0; i < nc; i++) {
        RCol *c = &f->cols[i];
        if (c->md_ext != c->seen_ext || c->md_first != c->first_ext) FAIL("column metadata disagrees with the extension section");
        if (is_e(c->dtype) && (c->dtype == V4D_NOMINAL || c->dtype == V4D_ORDINAL ? !c->labels : !c->has_recipe)) FAIL("column %u has no recipe or label table", i);
        if (profile < 2 && (c->kind == V4K_FILES || c->kind == V4K_BLOB || (c->kind == V4K_ARRAY && c->pkind == 1)))
            FAIL("this file has file, document, blob or codec columns: it needs profile 2");
    }
    for (uint32_t i = 0; i < nc; i++) {                           /* validity columns of the new kinds are read here */
        RCol *c = &f->cols[i];
        if ((c->kind != V4K_ARRAY && c->kind != V4K_FILES && c->kind != V4K_BLOB) || c->valid_col < 0) continue;
        RCol *h = &f->cols[c->valid_col];
        if (h->is_validity || h->dtype != 0x50 || h->kind != V4K_SCALAR || h->valid_col >= 0 || h->name_len != c->name_len + 7 || memcmp(h->name, "\0valid:", 7) || memcmp(h->name + 7, c->name, c->name_len)) FAIL("bad validity column");
        h->is_validity = 1; h->elem = 0x50; h->N = 1; h->rank = 0; h->total = nrows;
    }
    {
        uint32_t n3 = 0;
        for (uint32_t i = 0; i < nc; i++) {
            RCol *c = &f->cols[i];
            if ((c->kind == V4K_SCALAR && !c->is_validity) || c->kind == V4K_LABELS) c->v3 = (int32_t)n3++;
        }
    }
    {   /* master records, and the arrays behind them */
        if (memcmp(master, "MLKP", 4) || r32(master + 4) != nc || r32(master + 8) || r32(master + 12)) FAIL("bad master header");
        uint64_t mo = 16;
        for (uint32_t i = 0; i < nc; i++) {
            RCol *c = &f->cols[i];
            if (!inr(mo, 40, mlen)) FAIL("master records overrun the table");
            c->rec = master + mo;
            uint64_t n = c->rec[0] & 1 ? 80 : 40;
            if (!inr(mo, n, mlen)) FAIL("master records overrun the table");
            if (c->rec[1] != (c->dtype <= 0xFF ? c->dtype : 0xFF)) FAIL("master record %u disagrees with the column table", i);
            mo += n;
        }
        uint64_t apos = mo;
        for (uint32_t i = 0; i < nc; i++) {
            RCol *c = &f->cols[i];
            const uint8_t *r = c->rec;
            uint64_t blocks = 1;
            if (r[0] & 1) {
                uint64_t nb = r32(r + 40), aoff = r32(r + 44), nd = r32(r + 76), sw = r[3], has_d = c->enc & 0x20;
                if ((sw != 2 && sw != 4) || !nb || nb > mlen || nd > mlen || (nd && !has_d) || aoff != apos) FAIL("bad stream arrays");
                apos += up(sw * nb, 8) + up(4 * nb, 8) + 16 * nb + (has_d ? up(sw * nd, 8) + up(4 * nd, 8) + 8 * nd : 0);
                if (apos > mlen) FAIL("bad stream arrays");
                blocks = nb;
            }
            if (c->kind == V4K_BLOB) {
                for (unsigned j = 2; j < 40; j++) if (r[j]) FAIL("bad blob record %u", i);
                if (r[0] || c->pkind || c->enc || c->codec != 255 || c->blkflag || c->itemw || c->levels != 1 || c->lw || c->vpb || c->md_blocks || c->md_raw) FAIL("bad blob entry %u", i);
            }
            if (c->kind == V4K_LABELS || (c->kind == V4K_SCALAR && !c->is_validity)) { if ((r[0] & 1) && c->md_blocks != blocks) FAIL("column metadata disagrees with the master"); }
        }
        if (apos != mlen) FAIL("master has unexplained bytes");
    }
    /* array streams, validity streams and chunk directories */
    for (uint32_t i = 0; i < nc; i++) {
        RCol *c = &f->cols[i];
        const uint8_t *r = c->rec;
        if ((c->kind == V4K_ARRAY && c->pkind == 0) || c->is_validity) {
            uint32_t isz = elem_size(c->elem);
            uint64_t total = c->total, row_bytes = c->N * isz, rpb = BLK / row_bytes ? BLK / row_bytes : 1, nb = total / rpb + (total % rpb != 0);
            uint64_t so = (uint64_t)r32(r + 4) * 8, sl = r32(r + 8), sw = r[3];
            int lng = r[0] & 1;
            if (total > (1ull << 62) / row_bytes) FAIL("array column is too large");
            if (c->pkind != 0 || (c->enc & ~0x10) || c->codec != 255 || c->levels != 1 || c->lw || c->itemw != isz || r[2] != isz || (sw != 2 && sw != 4) || c->vpb != rpb * c->N || c->blkflag != (nb > 1 ? 16 : 0)) FAIL("bad plain stream entry %u", i);
            if (r[0] != (lng ? 19 : 16) || lng != (nb > 1) || r32(r + 12) || r32(r + 16) || r32(r + 20) || r32(r + 28) || r32(r + 32) || r32(r + 36)) FAIL("bad plain stream record %u", i);
            if (!inr(so, sl, dend - dstart)) FAIL("stream outside the data region");
            NEED(dstart + so, sl);
            c->soff = so; c->slen = sl; c->rpb = rpb; c->nb = nb; c->crc1 = r32(r + 24);
            if (nb > sl) FAIL("bad block count");
            c->starts = (uint64_t *)malloc((nb + 1) * 8);
            if (!c->starts) FAIL("out of memory");
            const uint8_t *sizes = NULL;
            if (lng) {
                uint64_t aoff = r32(r + 44), a1 = up(sw * nb, 8), a2 = up(4 * nb, 8);
                if (r32(r + 40) != nb || r32(r + 76) || aoff % 8 || !inr(aoff, a1 + a2 + 16 * nb, mlen)) FAIL("bad stream arrays");
                sizes = master + aoff; c->crcs = sizes + a1;
            }
            uint64_t pos = 0;
            for (uint64_t b = 0; b < nb; b++) {
                uint64_t nr = total - b * rpb < rpb ? total - b * rpb : rpb, z = lng ? rn(sizes + b * sw, (unsigned)sw) : sl;
                c->starts[b] = pos;
                if (!z || z > nr * row_bytes) FAIL("bad block size");
                if (profile == 0 && z != nr * row_bytes) FAIL("compressed data needs profile 1");
                pos += z;
                if (pos > sl) FAIL("block sizes exceed the stream");
            }
            c->starts[nb] = pos;
            if (pos != sl) FAIL("block sizes do not add up");
            if (c->md_blocks != nb || c->md_raw != total * row_bytes) FAIL("column metadata disagrees with the stream");
        } else if (c->kind == V4K_FILES || (c->kind == V4K_ARRAY && c->pkind == 1)) {
            uint64_t so = (uint64_t)r32(r + 4) * 8, sl = r32(r + 8);
            int files = c->kind == V4K_FILES;
            unsigned used = files ? 5 : c->codec, isz = files ? 1 : elem_size(c->elem);
            if (c->pkind != 1 || c->enc || (files && c->codec) || c->blkflag || c->itemw != isz || c->levels != 2 || c->lw || c->vpb) FAIL("bad coded partition entry %u", i);
            if (r[0] != 18 || r[2] != isz || !c->count || c->count > nrows || sl != 80ull * c->count || !inr(so, sl, dend - dstart)) FAIL("bad coded record %u", i);
            NEED(dstart + so, sl);
            c->dir = region(f, dstart + so, sl, err, errlen);
            if (!c->dir) goto fail;
            if (!SUMS_OFF && crc_of(c->dir, sl) != r32(r + 24)) FAIL("chunk directory CRC mismatch");
            uint64_t row = 0, end = coded_off, raw = 0;
            for (uint32_t k = 0; k < c->count; k++) {
                const uint8_t *e = c->dir + 80ull * k;
                uint64_t off = r64(e + 16), n = r64(e + 24), nr = r32(e + 8), rw = r64(e + 32);
                unsigned flg = r16(e + 50);
                if (r64(e) != row || !nr || nr > nrows - row || r32(e + 12) || off % 64 || off < end || !n || !inr(off, n, coded_off + coded_len) || r32(e + 44) != (files ? nr : 1) ||
                    e[48] != used || (e[49] != 0 && e[49] != 2) || (flg & ~5u) || (files && !(flg & 1))) FAIL("bad chunk directory entry");
                for (int j = 64; j < 80; j++) if (e[j]) FAIL("bad chunk directory entry");
                for (int j = 0; j < 3; j++) { float v; memcpy(&v, e + 52 + 4 * j, 4); if (!(v >= 0) || v > 1e38f) FAIL("bad chunk quality field"); }
                NEED(off, n);
                row += nr; end = off + n;
                if (rw > UINT64_MAX - raw) FAIL("bad chunk size");
                raw += rw;
            }
            if (row != nrows || c->md_blocks != c->count || c->md_raw != raw) FAIL("chunk directory does not cover the column");
        }
    }
    {   /* content mode, coded column count, special values */
        int docs = 0, any_valid = 0, has_id = 0; uint32_t count_e = 0, plain3 = 0;
        for (uint32_t i = 0; i < nc; i++) {
            const RCol *c = &f->cols[i];
            if (is_e(c->dtype)) count_e++;
            if (c->dtype == V4D_JSON || c->dtype == V4D_YAML) docs = 1;
            if (c->name_len == 3 && !memcmp(c->name, "_id", 3)) has_id = 1;
            if (c->name[0]) plain3++;
            if (c->name_len >= 7 && !memcmp(c->name, "\0valid:", 7)) any_valid = 1;
        }
        if (count_e != n_e) FAIL("coded column count does not match");
        if (f->mode < 2 ? f->mode != docs : !docs || !has_id || (f->mode == 2 && plain3 != 2)) FAIL("content mode does not match the columns");
        if ((spec[2] & 1) != any_valid) FAIL("special-values table does not match the columns");
    }
    if (profile == 0) {                                           /* the scalar columns too must be stored uncompressed */
        V9File *v3 = v4_scalars(f, err, errlen);
        int any = 0;
        for (uint32_t i = 0; i < nc; i++) if (f->cols[i].v3 >= 0) any = 1;
        if (any && !v3) goto fail;
        if (v3 && !v9_all_raw(v3)) FAIL("compressed data needs profile 1");
    }
    return f;
fail:
    v4_close(f);
    return NULL;
}

/* the version 3 image of the scalar and label columns, with every type checked against the column table */
V9File *v4_scalars(V4File *f, char *err, size_t errlen) {
    if (f->v3) return f->v3;
    uint32_t *map3 = NULL;
    Buf v3 = {0}, vm = {0}, body = {0}, ext3 = {0}, arr = {0};
    V9File *out = NULL;
    uint32_t nc = f->ncols;
    uint64_t nrows = f->nrows, dstart = f->dstart, mlen = f->mlen;
    const uint8_t *master = f->master, *part3 = f->part3;
    uint8_t dg[32];
    map3 = (uint32_t *)malloc(nc * sizeof *map3);
    if (!map3) FAIL("out of memory");
    uint32_t n3 = 0; uint64_t nsum = 0, maxname = 0, v3_end = 0;
    int used0 = 0;
    for (uint32_t i = 0; i < nc; i++) {
        RCol *c = &f->cols[i];
        map3[i] = V9_NO_COL;
        if (c->v3 < 0) continue;
        map3[i] = n3++;
        nsum += c->name_len; if (c->name_len > maxname) maxname = c->name_len;
        if (c->name_len >= 7 && !memcmp(c->name, "\0valid:", 7)) used0 = 1;
    }
    if (!n3) FAIL("there is no scalar column");
    unsigned nlwc = maxname <= 255 ? 0 : 1, cwc = n3 <= 255 ? 0 : n3 <= 65535 ? 1 : 2, l = 1u << nlwc, w3 = 1u << cwc;
    bput(&vm, "MLKP", 4); bn(&vm, n3, 4); bzero_(&vm, 8);
    uint64_t recs = 0;
    for (uint32_t i = 0; i < nc; i++) if (f->cols[i].v3 >= 0) recs += f->cols[i].rec[0] & 1 ? 80 : 40;
    uint64_t apos = 16 + recs;
    for (uint32_t i = 0; i < nc; i++) {
        RCol *c = &f->cols[i];
        if (c->v3 < 0) continue;
        const uint8_t *r = c->rec;
        int lng = r[0] & 1, has_d = c->enc & 0x20;
        size_t at = vm.len;
        bput(&vm, r, lng ? 80 : 40);
        if (vm.bad) FAIL("out of memory");
        bpatch(&vm, at + 1, c->phys == 12 ? 4 : c->phys, 1);                 /* decimal64 is code 12 in the column table, 4 in the record */
        for (int d = 0; d < 2; d++) {                             /* stream and dictionary */
            uint64_t off = (uint64_t)r32(r + (d ? 12 : 4)) * 8, len = r32(r + (d ? 16 : 8));
            if (!len) continue;
            NEED(dstart + off, len);
            if (off + len > v3_end) v3_end = off + len;
        }
        if (lng) {
            uint64_t nb = r32(r + 40), aoff = r32(r + 44), nd = r32(r + 76), sw = r[3];
            uint64_t alen = up(sw * nb, 8) + up(4 * nb, 8) + 16 * nb + (has_d ? up(sw * nd, 8) + up(4 * nd, 8) + 8 * nd : 0);
            if (apos + arr.len > UINT32_MAX || arr.len > mlen) FAIL("bad stream arrays");
            bpatch(&vm, at + 44, apos + arr.len, 4);
            bput(&arr, master + aoff, alen);
        }
    }
    bput(&vm, arr.b, arr.len);
    for (uint32_t k = 0; k < f->next_rec; k++) {
        const uint8_t *r = part3 + 8 + 48ull * k;
        uint64_t bo = r64(r + 20), bl = r64(r + 28);
        if (r[4] != 12 && r[4] != 19 && bl && bo + bl > v3_end) v3_end = bo + bl;
    }
    uint64_t data3 = up(v3_end, 8);
    if (data3 > f->dend - dstart || data3 > f->len) FAIL("stream outside the data region");
    uint32_t nrec3 = 0;
    for (uint32_t k = 0; k < f->next_rec; k++) {
        const uint8_t *r = part3 + 8 + 48ull * k;
        if (r[4] == 12 || r[4] == 19) continue;
        uint32_t ci = r32(r), vi = r32(r + 12);
        if (map3[ci] == V9_NO_COL || (vi != V9_NO_COL && map3[vi] == V9_NO_COL)) FAIL("extension record on the wrong column");
        if (!(r[5] & 1) && vi != V9_NO_COL && f->cols[ci].valid_col != (int32_t)vi) FAIL("validity columns disagree");
        size_t at = ext3.len;
        bput(&ext3, r, 48);
        if (ext3.bad) FAIL("out of memory");
        bpatch(&ext3, at, map3[ci], 4);
        if (vi != V9_NO_COL) bpatch(&ext3, at + 12, map3[vi], 4);
        nrec3++;
    }
    bal(&vm, 8);
    if (nrec3) { bpatch(&vm, 8, vm.len, 4); bput(&vm, "XTBL", 4); bn(&vm, nrec3, 4); bput(&vm, ext3.b, ext3.len); }
    bal(&vm, 8);
    uint64_t csz3 = nsum + (uint64_t)n3 * (l + 2), psz3 = (uint64_t)n3 * (2 * w3 + 11);
    uint64_t hlen3 = up(123 + 8 + csz3 + 8 + psz3 + 32, 8);
    bn(&body, n3, 8); bn(&body, nrows, 8); bn(&body, (nlwc << 2) | 1, 1); bn(&body, cwc, 1); bn(&body, 0, 1); bn(&body, csz3, 4); bn(&body, psz3, 4); bn(&body, 0, 4);
    {
        uint8_t sp[36]; memcpy(sp, f->spec, 36);
        sp[2] = (uint8_t)((sp[2] & ~1) | used0);
        bput(&body, sp, 36);
    }
    bput(&body, "CTAB", 4);
    for (uint32_t i = 0; i < nc; i++) {
        const RCol *c = &f->cols[i];
        if (c->v3 < 0) continue;
        bn(&body, c->name_len, l); bn(&body, c->phys, 1); bn(&body, c->scale, 1); bput(&body, c->name, c->name_len);
    }
    bput(&body, "ctab", 4); bput(&body, "PTAB", 4);
    for (uint32_t i = 0; i < nc; i++) {
        const RCol *c = &f->cols[i];
        if (c->v3 < 0) continue;
        if (c->pkind || c->codec != 255 || c->levels != 1) FAIL("bad partition entry %u", i);
        bn(&body, 1, w3); bn(&body, (uint32_t)c->v3, w3); bn(&body, 0, 1); bn(&body, c->enc, 1); bn(&body, 255, 1); bn(&body, c->blkflag, 1); bn(&body, c->itemw, 1); bn(&body, 1, 1); bn(&body, c->lw, 1); bn(&body, c->vpb, 4);
    }
    bput(&body, "ptab", 4);
    if (vm.bad || body.bad || ext3.bad || arr.bad) FAIL("out of memory");
    v9_sha256(vm.b, vm.len, dg);
    bput(&body, dg, 32);
    if (body.bad || body.len + 56 > hlen3) FAIL("internal: scalar header");
    bzero_(&body, hlen3 - 56 - body.len);
    uint64_t total3 = hlen3 + data3 + vm.len + FOOT;
    bput(&v3, "VCL9", 4); bn(&v3, 0x00003000u, 4); bn(&v3, total3, 8); bn(&v3, hlen3, 8);
    if (body.bad) FAIL("out of memory");
    v9_sha256(body.b, body.len, dg);
    bput(&v3, dg, 32); bput(&v3, body.b, body.len);
    size_t data_at = v3.len;
    bzero_(&v3, data3);                                           /* then only the hashed regions of these columns are copied in */
    if (v3.bad) FAIL("out of memory");
    for (uint64_t k = 0; k < f->nregs && f->regs[k].off < dstart + data3; k++) {
        if (f->regs[k].off + f->regs[k].len > dstart + data3) FAIL("a region crosses the scalar data");
        const uint8_t *d = region(f, f->regs[k].off, f->regs[k].len, err, errlen);
        if (!d) goto fail;
        memcpy(v3.b + data_at + (f->regs[k].off - dstart), d, f->regs[k].len);
    }
    bput(&v3, vm.b, vm.len);
    size_t fat = v3.len;
    bput(&v3, "VCLF", 4); bn(&v3, 3, 2); bn(&v3, 0, 2); bn(&v3, total3, 8); bn(&v3, hlen3, 8); bn(&v3, hlen3, 8); bn(&v3, hlen3 + data3, 8); bn(&v3, hlen3 + data3, 8); bn(&v3, vm.len, 8);
    bn(&v3, crc_of(vm.b, vm.len), 4);
    if (v3.bad) FAIL("out of memory");
    bn(&v3, crc_of(v3.b + fat, 60), 4);
    bput(&v3, "FLCVFCLV", 8);
    if (v3.bad) FAIL("out of memory");
    char e3[200] = "";
    out = v9_open_buf(v3.b, total3, 0, e3, sizeof e3);
    if (!out) FAIL("scalar columns: %s", e3);
    for (uint32_t i = 0; i < nc; i++) {                           /* the logical dtype of every scalar column must be what is stored */
        const RCol *c = &f->cols[i];
        if (c->v3 < 0) continue;
        uint32_t j = (uint32_t)c->v3, d = c->dtype;
        int dt = v9_col_dtype(out, j), kind = v9_col_kind(out, j), sc = v9_col_scale(out, j), ok;
        static const uint8_t code[12] = {0, 0x40, 0x41, 0x42, 0x43, 0x50, 0x51, 0x52, 0x53, 0x62, 0x63, 0x61};
        if (d >= DEC_PREFIX) ok = sc == (int)(d - DEC_PREFIX) && kind == V9_PLAIN;
        else if (sc >= 0) ok = 0;
        else if (d == 0x90) ok = kind == V9_TEXT;
        else if (d == 0x30) ok = kind == V9_BOOL;
        else if (d >= 0x70 && d <= 0x72) ok = kind == V9_PLAIN && dt == 5 + (int)(d - 0x70);
        else if (d == V4D_NOMINAL || d == V4D_ORDINAL) ok = kind == V9_PLAIN && (dt == 5 || dt == 6);
        else if (d == 0x43) ok = dt == 4 && (kind == V9_PLAIN || kind == V9_DATETIME);
        else if (d == 0x63) ok = (dt == 10 && kind == V9_PLAIN) || (dt == 4 && kind == V9_SCALED);
        else ok = (kind == V9_PLAIN || kind == V9_PERM) && dt >= 1 && dt <= 11 && code[dt] == d;
        if (!ok) FAIL("column %u does not hold the type its column table says", i);
        uint32_t v = v9_col_valid(out, j);
        if (v == V9_NO_COL) { if (c->valid_col >= 0) FAIL("validity columns disagree"); }
        else if (c->valid_col < 0 || f->cols[c->valid_col].v3 != (int32_t)v) FAIL("validity columns disagree");
        if (c->md_raw) FAIL("column metadata disagrees");
    }
    f->v3img = v3.b; v3.b = NULL; f->v3 = out; out = NULL;
fail:
    if (out) v9_close(out);
    free(map3); free(vm.b); free(body.b); free(ext3.b); free(arr.b); free(v3.b);
    return f->v3;
}

V4File *v4_open_buf(const uint8_t *src, uint64_t len, int profile, char *err, size_t errlen) {
    V4File *f = (V4File *)calloc(1, sizeof *f);
    if (!f || !(f->owned = (uint8_t *)malloc(len ? len : 1))) { free(f); fail(err, errlen, "out of memory"); return NULL; }
    memcpy(f->owned, src, len);
    f->mem = f->owned; f->len = len; f->fd = -1;
    return open_common(f, profile, err, errlen);
}

V4File *v4_open_range(const char *path, uint64_t off, uint64_t len, int profile, char *err, size_t errlen) {
    V4File *f = (V4File *)calloc(1, sizeof *f);
    if (!f) { fail(err, errlen, "out of memory"); return NULL; }
    f->fd = v9_open(path, O_RDONLY | O_CLOEXEC);
    V9Stat st;
    if (f->fd < 0 || v9_fstat(f->fd, &st) != 0 || !V9_ISREG(st.st_mode) || st.st_size < 0) { fail(err, errlen, "cannot read %s", path); v4_close(f); return NULL; }
    uint64_t size = (uint64_t)st.st_size;
    if (off > size || (len && len > size - off)) { fail(err, errlen, "segment outside the file"); v4_close(f); return NULL; }
    f->base = off; f->len = len ? len : size - off;
    return open_common(f, profile, err, errlen);
}

V4File *v4_open(const char *path, int profile, char *err, size_t errlen) { return v4_open_range(path, 0, 0, profile, err, errlen); }

int v4_verify(V4File *f, char *err, size_t errlen) {
    uint8_t *vals = NULL, *zeros = NULL, *tmp = NULL;
    int any3 = 0;
    for (uint64_t k = 0; k < f->nregs; k++) if (!region(f, f->regs[k].off, f->regs[k].len, err, errlen)) return -1;
    {   /* every byte of the data section that is in no region is zero */
        uint64_t pos = f->dstart;
        zeros = (uint8_t *)malloc(1 << 16);
        if (!zeros) return fail(err, errlen, "out of memory");
        for (uint64_t k = 0; k <= f->nregs; k++) {
            uint64_t stop = k < f->nregs ? f->regs[k].off : f->dend;
            while (pos < stop) {
                uint64_t n = stop - pos < (1 << 16) ? stop - pos : (1 << 16);
                if (src_read(f, pos, n, zeros)) FAIL("cannot read the file");
                for (uint64_t i = 0; i < n; i++) if (zeros[i]) FAIL("non-zero padding");
                pos += n;
            }
            if (k < f->nregs) pos = f->regs[k].off + f->regs[k].len;
        }
    }
    for (uint32_t i = 0; i < f->ncols; i++) if (f->cols[i].kind == V4K_SCALAR || f->cols[i].kind == V4K_LABELS) any3 |= !f->cols[i].is_validity;
    if (any3 && (!v4_scalars(f, err, errlen) || v9_verify(f->v3, err, errlen))) goto fail;
    for (uint32_t i = 0; i < f->ncols; i++) {
        RCol *c = &f->cols[i];
        if (c->is_validity) continue;
        const uint8_t *valid = NULL;
        uint64_t nulls = 0;
        if (c->valid_col >= 0) {
            if (!(valid = validity(f, c, err, errlen))) goto fail;
            for (uint64_t r = 0; r < f->nrows; r++) nulls += !valid[r];
        }
        if (c->dtype != 0x43 && nulls != c->md_nulls) FAIL("null count of column %u is wrong", i);
        if (c->kind == V4K_ARRAY && c->pkind == 0) {
            const uint8_t *stream = region(f, f->dstart + c->soff, c->slen, err, errlen);
            tmp = (uint8_t *)malloc(c->rpb * c->N * elem_size(c->elem));
            if (!stream || !tmp) FAIL("out of memory");
            for (uint64_t b = 0; b < c->nb; b++) if (read_block(c, stream, b, tmp, err, errlen)) goto fail;
            free(tmp); tmp = NULL;
        } else if (c->kind == V4K_ARRAY) {
            for (uint64_t r = 0; r < f->nrows;) {
                Chunk k; uint64_t size;
                if (load_coded(f, c, r, &k, err, errlen)) goto fail;
                uint64_t end = k.row0 + k.n;
                if (v4_read_rows(f, i, r, end - r, NULL, 0, &size, err, errlen)) goto fail;
                free(tmp); tmp = (uint8_t *)malloc(size ? size : 1);
                if (!tmp || v4_read_rows(f, i, r, end - r, tmp, size, &size, err, errlen)) goto fail;
                r = end;
            }
        } else if (c->kind == V4K_FILES) {
            for (uint64_t r = 0; r < f->nrows; r++) {
                uint8_t *o; uint64_t n; uint32_t fm;
                if (v4_item(f, i, r, &o, &n, &fm, err, errlen)) goto fail;
                free(o);
            }
        } else if (c->kind == V4K_LABELS) {
            unsigned lw = c->labels[4], nlw = c->labels[5];
            uint8_t *known = (uint8_t *)calloc(MAX_LABELS, 1);
            if (!known) FAIL("out of memory");
            for (uint64_t o = 8; o + 4 < c->labels_len;) { known[rn(c->labels + o, lw)] = 1; o += lw + nlw + rn(c->labels + o + lw, nlw); }
            free(vals); vals = (uint8_t *)malloc(f->nrows * lw);
            if (!vals || v9_read_column(f->v3, (uint32_t)c->v3, vals, f->nrows * lw, err, errlen)) { free(known); if (!vals) fail(err, errlen, "out of memory"); goto fail; }
            for (uint64_t r = 0; r < f->nrows; r++) if ((!valid || valid[r]) && !known[rn(vals + r * lw, lw)]) { free(known); FAIL("a row holds a label that is not in the table"); }
            free(known);
        }
    }
    free(vals); free(zeros); free(tmp);
    return 0;
fail:
    free(vals); free(zeros); free(tmp);
    return -1;
}
