/* archive.c: a folder as one Vcol file, see archive.h parts 1 to 6 (design: .dmp/.compressions/archive-design.md). To be included by vcol.c after parser.c and algo/; compiled by itself
 * it is empty. The index and its tables are in parser.c, the methods in algo/ and codec/.
 *
 * READING (1, 2): what is wanted is worked out from the index alone, then the groups for it are unpacked side by side, then the contents are put together side by side. One window of
 *   work after the other, so the memory is bounded. The same code shows, takes out, tests, and proves what was packed.
 * PACKING (3): files are read in batches of a fixed size, opened, cut, sorted into groups, packed in several ways. What opening costs when unpacking is paid from a budget: the time that
 *   xz -9e would need (section 4.2). All times are taken from a table and never from a clock, so the same input gives the same groups everywhere.
 * CHANGING (4): a call becomes an operation (VaoOp): what it does by path, with the packed bytes, but without ids. Operations are applied to the index in memory; the commit writes the
 *   difference to the index of the file. When somebody else was faster, the index is read again and the operations are applied once more, without packing again.
 * CLEANING (5) and taking out (6) follow.
 *
 * TESTED: 11 folders byte for byte, random changes against a model, damaged files, address, undefined and
 *   thread checks.
 * NOT DONE YET: patches (VAX_P_PATCH) and dictionaries are neither made nor read, entry points are ignored (test A), settings of zlib are read but not made: choices take their place. */
#ifndef VCOL_UTILS_INSIDE
typedef int vac_archive_part_of_vcol_c;
#else
#include "archive.h"
#if defined(__linux__) || defined(__APPLE__)
#include <sys/xattr.h>
#endif

#define VAC_NEW (1ull << 61)                                          /* ids of an operation before they are given: VAC_NEW + 0, 1, .. */
#define VAC_BATCH (512ull << 20)                                      /* bytes of files packed together. Fixed: it changes the result */
#define VAC_PIECE (256ull << 20)                                      /* a larger file is taken in pieces, and neither opened nor split into columns */
#define VAC_OPENED (256ull << 20)                                     /* opened bytes of one file at most */
#define VAC_MEMORY_LEAST (1ull << 30)
#define VAC_TRIES 8

/* ================================================================ 0. small things */

static VacLimits vac_limits(const VacLimits *l) {                     /* as in vax_limits, but the memory of this machine */
    VacLimits r = {0};
    if (l) r = *l;
    if (!r.memory) {
#ifdef _WIN32
        MEMORYSTATUSEX m; m.dwLength = sizeof m;
        r.memory = GlobalMemoryStatusEx(&m) ? m.ullTotalPhys / 4 : 0;
#else
        const long n = sysconf(_SC_PHYS_PAGES), z = sysconf(_SC_PAGESIZE);
        r.memory = n > 0 && z > 0 ? (uint64_t)n * (uint64_t)z / 4 : 0;
#ifdef __linux__
        const uint64_t group = v9_group_mem(NULL);                    /* a container */
        if (group && group / 4 < r.memory) r.memory = group / 4;
#endif
#endif
        if (r.memory < VAC_MEMORY_LEAST) r.memory = VAC_MEMORY_LEAST;
    }
    return r;
}
static void *vac_more(void *p, uint64_t n, uint64_t *cap, size_t width) {      /* room for n + 1 */
    if (n < *cap) return p;
    *cap = *cap ? 2 * *cap : 16;
    void *q = box_xmalloc((size_t)*cap * width);
    if (n) memcpy(q, p, (size_t)n * width);
    free(p);
    return q;
}
#define VAC_PUSH(list, n, cap, ...) do { (list) = vac_more((list), (n), &(cap), sizeof *(list)); (list)[(n)++] = __VA_ARGS__; } while (0)
static char *vac_dupn(const char *p, uint64_t n) { char *q = (char *)box_xmalloc((size_t)n + 1); if (n) memcpy(q, p, (size_t)n); q[n] = 0; return q; }
static char *vac_dup(const char *p) { return p ? vac_dupn(p, strlen(p)) : NULL; }
static char *vac_join(const char *a, const char *b) {                 /* a/b; one of them empty: the other */
    const size_t n = strlen(a), m = strlen(b);
    const int bar = n && m && a[n - 1] != '/';
    char *q = (char *)box_xmalloc(n + m + 2);
    memcpy(q, a, n);
    if (bar) q[n] = '/';
    memcpy(q + n + bar, b, m + 1);
    return q;
}
static const char *vac_base(const char *p) { const char *q = strrchr(p, '/'); return q ? q + 1 : p; }

void vac_report_free(VacReport *r) {
    if (!r) return;
    for (uint64_t k = 0; k < r->n; k++) { free(r->note[k].path); free(r->note[k].text); }
    free(r->note);
    memset(r, 0, sizeof *r);
}
static void vac_note(VacReport *r, const char *path, int code, const char *f, ...) {
    if (!r) return;
    char t[512];
    va_list v;
    va_start(v, f); vsnprintf(t, sizeof t, f, v); va_end(v);
    VAC_PUSH(r->note, r->n, r->cap, ((VacNote){vac_dup(path), code, vac_dup(t)}));
}

/* ---- texts and hashes that lead to a number */
typedef struct { char **key; uint64_t *val, n, cap; } VacMap;
static uint64_t vac_hash(const char *p) { uint64_t h = 1469598103934665603ull; for (; *p; p++) h = (h ^ (uint8_t)*p) * 1099511628211ull; return h ^ h >> 29; }
static void vac_map_free(VacMap *m) { for (uint64_t k = 0; k < m->cap; k++) free(m->key[k]); free(m->key); free(m->val); memset(m, 0, sizeof *m); }
static uint64_t *vac_map_get(const VacMap *m, const char *key) {
    if (!m->n) return NULL;
    for (uint64_t k = vac_hash(key) & (m->cap - 1); m->key[k]; k = (k + 1) & (m->cap - 1)) if (!strcmp(m->key[k], key)) return &m->val[k];
    return NULL;
}
static void vac_map_put(VacMap *m, const char *key, uint64_t val) {
    uint64_t *old = vac_map_get(m, key);
    if (old) { *old = val; return; }
    if (2 * m->n >= m->cap) {
        VacMap b = {0};
        b.cap = m->cap ? 2 * m->cap : 64;
        b.key = (char **)box_xcalloc((size_t)b.cap * sizeof *b.key); b.val = (uint64_t *)box_xcalloc((size_t)b.cap * 8); b.n = m->n;
        for (uint64_t k = 0; k < m->cap; k++) if (m->key[k]) { uint64_t q = vac_hash(m->key[k]) & (b.cap - 1); while (b.key[q]) q = (q + 1) & (b.cap - 1); b.key[q] = m->key[k]; b.val[q] = m->val[k]; }
        free(m->key); free(m->val);
        *m = b;
    }
    uint64_t q = vac_hash(key) & (m->cap - 1);
    while (m->key[q]) q = (q + 1) & (m->cap - 1);
    m->key[q] = vac_dup(key); m->val[q] = val; m->n++;
}

/* ---- BLAKE2b-256 in pieces: the same as w5_blake2b without a key */
typedef struct { uint64_t h[8], t; uint8_t b[128]; uint32_t n; } VacSum;
static void vac_sum_new(VacSum *s) { memset(s, 0, sizeof *s); memcpy(s->h, B2IV, sizeof s->h); s->h[0] ^= 0x01010000ull ^ 32; }
static void vac_sum_add(VacSum *s, const uint8_t *p, uint64_t n) {
    if (!n) return;
    if (s->n) {
        const uint32_t k = n < 128u - s->n ? (uint32_t)n : 128u - s->n;
        memcpy(s->b + s->n, p, k); s->n += k; p += k; n -= k;
        if (!n) return;                                               /* a full block waits: it may be the last one */
        s->t += 128; b2_compress(s->h, s->b, s->t, 0); s->n = 0;
    }
    for (; n > 128; p += 128, n -= 128) { s->t += 128; b2_compress(s->h, p, s->t, 0); }
    memcpy(s->b, p, (size_t)n); s->n = (uint32_t)n;
}
static void vac_sum_end(VacSum *s, uint8_t out[32]) {
    s->t += s->n;
    memset(s->b + s->n, 0, 128 - s->n);
    b2_compress(s->h, s->b, s->t, 1);
    for (int k = 0; k < 32; k++) out[k] = (uint8_t)(s->h[k >> 3] >> 8 * (k & 7));
}
static uint64_t vac_first8(const uint8_t *p) { uint64_t v = 0; for (int k = 0; k < 8; k++) v |= (uint64_t)p[k] << 8 * k; return v; }

/* ================================================================ 1. groups: packed bytes and back. The program is one of SPEC 19.5 with one output, column 0. In front of the streams
 * stands the length of each, u32; there is no checksum there, because the index has one */

typedef struct { uint8_t op, out, a, b; uint32_t arg; } VagIns;
typedef struct { uint8_t p[8 + 8 * 40]; uint32_t n; } VagProg;
static void vag_ins(VagProg *g, int op, int out, int a, int b, uint32_t arg) {
    uint8_t *q = g->p + g->n;
    q[0] = (uint8_t)op; q[1] = (uint8_t)out; q[2] = (uint8_t)a; q[3] = (uint8_t)b; vax_p32(q + 4, arg);
    g->n += 8; g->p[0]++;
}
static void vag_begin(VagProg *g, int streams) { memset(g, 0, sizeof *g); g->p[1] = (uint8_t)streams; g->p[2] = 1; g->p[3] = 4; g->n = 8; }

typedef struct { const uint8_t *p; uint8_t *own; uint64_t n; } VagReg;
/* packed: g->packed bytes that have its checksum. out: g->raw bytes */
static int vag_unpack(const VaxGroup *g, const uint8_t *packed, uint8_t *out, char *err, size_t errlen) {
#define VAG_BAD(why) do { rc = vu_fail(err, errlen, VU_E_CORRUPT, "archive: group %llu: %s", VU_U(g->id), why); goto done; } while (0)
    if (g->dict) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "archive: group %llu needs a dictionary, which this library does not know yet", VU_U(g->id));
    if (!g->nprogram) { memcpy(out, packed, g->raw); return VU_OK; }
    VagReg r[256];
    int rc = VU_OK, done = 0;
    const uint8_t *q = g->program;
    memset(r, 0, sizeof r);
    if (g->nprogram < 16 || g->nprogram != 8 + 8u * q[0] || !q[1] || q[2] != 1 || q[3] != 4 || q[4] || q[5] || q[6] || q[7]) VAG_BAD("bad program");
    const uint32_t n = q[0], ns = q[1];
    uint64_t at = 4ull * ns, work = 0;
    uint32_t stream = 0;
    if (at > g->packed) VAG_BAD("too short");
    for (uint32_t k = 0; k < n; k++) {
        const uint8_t *z = q + 8 + 8 * (size_t)k;
        const VagIns x = {z[0], z[1], z[2], z[3], vax_g32(z + 4)};
        VagReg *o = &r[x.out], *a = &r[x.a];
        if (done) VAG_BAD("steps after the end");
        if (x.op != V5_LOAD && !a->p) VAG_BAD("a register is read before it is written");
        if (x.op != V5_EMIT && o->p) VAG_BAD("a register is written twice");
        if (x.op == V5_LOAD) {
            if (stream == ns) VAG_BAD("too few streams");
            o->n = vax_g32(packed + 4 * (size_t)stream++);
            if (o->n > g->packed - at) VAG_BAD("bad length of a stream");
            o->p = packed + at; at += o->n;
            continue;
        }
        if (x.op == V5_EMIT) {
            if (a->n != g->raw || x.arg) VAG_BAD("wrong size");
            if (a->p != out) memcpy(out, a->p, a->n);
            done = 1;
            continue;
        }
        uint64_t size = a->n;
        if (x.op == V5_LZMA || x.op == V5_RANGE) { if (a->n < 4) VAG_BAD("bad stream"); size = vax_g32(a->p); }
        else if (x.op == V5_ZSTD) size = ZSTD_getFrameContentSize(a->p, a->n);
        else if (x.op == V5_PLANES) { if (x.b < 2 || x.b > 8 || x.a + x.b > 256) VAG_BAD("bad step"); size = a->n * x.b; }
        else if (x.op != V5_PREDICT) VAG_BAD("an unknown step");
        if (!size || size > g->raw || (work += size) > 8ull * VAC_GROUP_MOST) VAG_BAD("wrong size of a step");
        const int last = size == g->raw && k + 2 == n;                /* made in its place */
        if (!last) o->own = (uint8_t *)box_xmalloc((size_t)size);
        uint8_t *to = last ? out : o->own;
        int bad = 0;
        switch (x.op) {
        case V5_LZMA: bad = v5o_lzma(a->p + 4, a->n - 4, x.arg, to, size); break;
        case V5_RANGE: bad = !x.arg || x.arg > 255 || v5o_range(a->p + 4, a->n - 4, x.arg, to, size); break;
        case V5_ZSTD: bad = x.arg || ZSTD_decompress(to, (size_t)size, a->p, (size_t)a->n) != size; break;
        case V5_PREDICT: {
            const uint32_t w = x.arg & 255, far_ = x.arg >> 8, mode = x.b & 15, near_ = x.b >> 4;
            if (mode < 1 || mode > 4 || !near_ || !far_ || !width_ok(w) || size % w) { bad = 1; break; }
            memcpy(to, a->p, (size_t)size);
            predict(to, size / w, (int)mode, near_, far_, w);
            break;
        }
        default:                                                      /* PLANES: byte k of each value stands in register a + k */
            for (uint32_t b = 0; b < x.b; b++) if (!r[x.a + b].p || r[x.a + b].n != a->n) bad = 1;
            for (uint32_t b = 0; b < x.b && !bad; b++) { const uint8_t *s = r[x.a + b].p; for (uint64_t i = 0; i < a->n; i++) to[i * x.b + b] = s[i]; }
        }
        if (bad) VAG_BAD("the bytes cannot be unpacked");
        o->p = to; o->n = size;
    }
    if (!done || stream != ns || at != g->packed) VAG_BAD("the program does not fit the bytes");
done:
    for (int k = 0; k < 256; k++) free(r[k].own);
    return rc;
#undef VAG_BAD
}

/* ---- how long it takes: ps for a byte (measured 2026-12-26). Ours: a core of eight that are all at work, which takes nearly twice as long as one alone; xz: alone, as it works. Whole numbers,
 * never a clock: the same files give the same archive */
enum { VAG_T_LZMA_RAW = 1000, VAG_T_LZMA_PACKED = 50000, VAG_T_XZ_RAW = 1000, VAG_T_XZ_PACKED = 27000, VAG_T_XZ_STORED = 7000, VAG_T_RANGE = 45000, VAG_T_ZSTD = 2500, VAG_T_PREDICT = 1500,
       VAG_T_PLANES = 600, VAG_T_SUM = 1500, VAG_T_CHOICES = 40000, VAG_T_LEPTON = 100000, VAG_T_COPY = 200 };
/* of the time that xz needs: all work may take VAG_WORK % (spread over the cores), and one group VAG_LONG %, because nothing can be done sooner than its longest piece; VAG_LONG_OPEN % when files were opened, which are put together after it. A piece of less than
 * VAG_SHORT ps is never cut: nobody notices it */
enum { VAG_WORK = 100, VAG_LONG = 80, VAG_LONG_OPEN = 40 };
#define VAG_SHORT 30000000000ull

typedef struct { uint8_t *p; uint32_t n; VagProg prog; uint64_t time; } VagPacked;
typedef struct { int pred, twice, planes; } VagWay;                   /* pred: 0 none, 1 to 4 */

/* one stream in the smallest way: as it is, LZMA with two or three settings, or bytes with the one `back` before as context. Appends to o->p; the register is 16 + me */
static void vag_stream(VagPacked *o, const uint8_t *p, uint32_t n, int me, int shape, uint32_t back, uint8_t *t, uint8_t *u) {
    uint32_t best = n - n / 100, arg = 0;                             /* less than 1 %: not worth unpacking */
    int op = 0;
    uint32_t d = 12;
    while (d < 26 && (1ull << d) < n) d++;
    const uint32_t text = d | 4u << 8, usual = d | 3u << 8 | 2u << 16, plain = d | 2u << 16, wide = d | 2u << 12 | 2u << 16;      /* lc 4 pb 0; lc 3 pb 2; lc 0 pb 2; lp 2 pb 2 */
    const int is_text = shape <= VAX_S_TREE && shape != VAX_S_OTHER, is_num = shape == VAX_S_PIXELS || shape == VAX_S_SOUND || shape == VAX_S_ARRAYS || shape == VAX_S_COLUMN || shape == VAX_S_PACKED;
    const uint32_t args[2] = {usual, is_text ? text : is_num ? plain : wide};
    uint8_t *const to[2] = {u + 4, t + 4};
    int64_t got[2] = {-1, -1};
    if (best > 8) lz_encode_all(2, !is_num, to, best - 4, p, n, args, 273, 96, got);
    uint8_t *const ways[2] = {u, t};
    for (int k = 0; k < 2; k++) {
        if (got[k] > 0 && (uint64_t)got[k] + 4 < best) { best = (uint32_t)got[k] + 4; arg = args[k]; op = V5_LZMA; vax_p32(ways[k], n); t = ways[k]; u = ways[!k]; }
        else if (!k && got[k] < 0 && !is_num) break;                  /* nothing to be had */
    }
    if (is_num) for (uint32_t b = 1; b; b = b == 1 && back > 1 ? back : 0) {
        const int64_t m = v5_range(u, best, p, n, b);
        if (m > 0 && (uint64_t)m < best) { best = (uint32_t)m; arg = b; op = V5_RANGE; uint8_t *s = t; t = u; u = s; }
    }
    memcpy(o->p + o->n, op ? t : p, op ? best : n);
    vax_p32(o->p + 4 * (size_t)me, op ? best : n);
    o->n += op ? best : n;
    vag_ins(&o->prog, V5_LOAD, op ? me : 16 + me, 0, 0, 0);           /* the results stand in a row: 16, 17, .. */
    if (!op) return;
    vag_ins(&o->prog, op, 16 + me, me, 0, arg);
    o->time += op == V5_LZMA ? (uint64_t)n * VAG_T_LZMA_RAW + (uint64_t)best * VAG_T_LZMA_PACKED : (uint64_t)n * VAG_T_RANGE;
}
static uint32_t vag_log(uint64_t v) {                                 /* log2 in 1/4096, without floating point: all machines agree. v from 1 to 2^32 */
    uint32_t b = 0;
    while (v >> (b + 1)) b++;
    uint64_t x = b > 30 ? v >> (b - 30) : v << (30 - b);              /* 1 to 2, as 2^30 to 2^31 */
    uint32_t r = b;
    for (int k = 0; k < 12; k++) { x = x * x >> 30; r <<= 1; if (x >> 31) { r |= 1; x >>= 1; } }
    return r;
}
static uint64_t vag_bits(const uint8_t *p, uint64_t n, uint32_t step) {      /* of the bytes at 0, step, .. when each is coded alone: 1/4096 bits */
    uint32_t c[256] = {0};
    uint64_t m = 0, s = 0;
    for (uint64_t k = 0; k < n; k += step) { c[p[k]]++; m++; }
    if (!m) return 0;
    const uint32_t all = vag_log(m);
    for (int k = 0; k < 256; k++) if (c[k]) s += (uint64_t)c[k] * (all - vag_log(c[k]));
    return s;
}
static uint8_t *vag_before(const uint8_t *p, uint32_t n, const VagWay *w, uint32_t width, uint32_t near_, uint32_t far_) {      /* undoes nothing: what the steps start from */
    uint8_t *a = (uint8_t *)box_xmalloc(n), *b;
    memcpy(a, p, n);
    for (int k = 0; w->pred && k <= w->twice; k++) {
        b = (uint8_t *)box_xmalloc(n);
        memcpy(b + n / width * width, a + n / width * width, n % width);
        v5_unpredict(b, a, n / width, w->pred, near_, far_, width);
        free(a); a = b;
    }
    if (w->planes) {
        b = (uint8_t *)box_xmalloc(n);
        const uint32_t m = n / width;
        for (uint32_t k = 0; k < width; k++) for (uint32_t i = 0; i < m; i++) b[(size_t)k * m + i] = a[(size_t)i * width + k];
        free(a); a = b;
    }
    return a;
}
static void vag_as(VagPacked *o, const uint8_t *p, uint32_t n, int shape, const VagWay *w, uint32_t width, uint32_t near_, uint32_t far_) {
    const uint32_t ns = w->planes ? width : 1;
    uint8_t *t = (uint8_t *)box_xmalloc((size_t)n + 64), *u = (uint8_t *)box_xmalloc((size_t)n + 64);
    memset(o, 0, sizeof *o);
    o->p = (uint8_t *)box_xmalloc((size_t)n + 4 * (size_t)ns + 64); o->n = 4 * ns;
    vag_begin(&o->prog, (int)ns);
    int at = 16;
    for (uint32_t k = 0; k < ns; k++) vag_stream(o, p + (size_t)k * (n / ns), n / ns, (int)k, shape, w->planes ? 1 : near_ * width, t, u);
    if (w->planes) { vag_ins(&o->prog, V5_PLANES, 40, 16, (int)width, 0); at = 40; o->time += (uint64_t)n * VAG_T_PLANES; }
    for (int k = 0; w->pred && k <= w->twice; k++) { vag_ins(&o->prog, V5_PREDICT, 41 + k, at, w->pred | (int)near_ << 4, width | far_ << 8); at = 41 + k; o->time += (uint64_t)n * VAG_T_PREDICT; }
    vag_ins(&o->prog, V5_EMIT, 0, at, 0, 0);
    free(t); free(u);
}
/* the smallest way for a group; packed in all ways that make sense for its shape and compared after unpacking */
static void vag_pack(const uint8_t *p, uint32_t n, int shape, uint32_t width, uint32_t near_, uint32_t far_, VagPacked *out) {
    static const VagWay none = {0, 0, 0};
    VagPacked a, b;
    vag_as(&a, p, n, shape, &none, 1, 1, 1);
    if (width && n >= 4096 && (shape == VAX_S_PIXELS || shape == VAX_S_SOUND || shape == VAX_S_ARRAYS)) {
        VagWay way[6], *best = NULL;
        int nw = 0;
        const int whole = width > 1 && n % width == 0;
        if (whole) way[nw++] = (VagWay){0, 0, 1};
        if (n % width == 0) {
            if (shape == VAX_S_PIXELS && near_) for (int m = 1; m <= 4; m++) way[nw++] = (VagWay){m, 0, whole};
            else { way[nw++] = (VagWay){1, 0, whole}; way[nw++] = (VagWay){1, 1, whole}; }
        }
        const uint32_t nn = near_ ? near_ : 1, ff = far_ ? far_ : 1;
        uint64_t least = 0;
        for (int k = 0; k < nw; k++) {
            uint8_t *t = vag_before(p, n, &way[k], width, nn, ff);
            uint64_t s = 0;
            const uint32_t ns = way[k].planes ? width : 1;
            for (uint32_t q = 0; q < ns; q++) s += vag_bits(t + (size_t)q * (n / ns), n / ns, 1);
            free(t);
            if (!best || s < least) { best = &way[k]; least = s; }
        }
        if (best) {
            uint8_t *t = vag_before(p, n, best, width, nn, ff);
            vag_as(&b, t, n, shape, best, width, nn, ff);
            free(t);
            if (b.n < a.n) { free(a.p); a = b; } else free(b.p);
        }
    }
    int good = a.p && a.n < n;
    if (good) {
        const VaxGroup g = {.raw = n, .packed = a.n, .program = a.prog.p, .nprogram = a.prog.n};
        uint8_t *t = (uint8_t *)box_xmalloc(n);
        char e[200];
        good = !vag_unpack(&g, a.p, t, e, sizeof e) && !memcmp(t, p, n);
        free(t);
    }
    if (!good) { free(a.p); memset(&a, 0, sizeof a); a.p = (uint8_t *)box_xmalloc(n); memcpy(a.p, p, n); a.n = n; a.time = (uint64_t)n * VAG_T_COPY; }
    *out = a;
}
static int vag_pack_fast(const uint8_t *p, uint32_t n, VagPacked *o) {  /* zstd: larger, and unpacked several times as fast. 1: smaller than as it is */
    memset(o, 0, sizeof *o);
    const size_t cap = ZSTD_compressBound(n);
    o->p = (uint8_t *)box_xmalloc(cap + 4);
    const size_t m = ZSTD_compress(o->p + 4, cap, p, n, 19);
    if (ZSTD_isError(m) || m + 4 >= n) { free(o->p); o->p = NULL; return 0; }
    vax_p32(o->p, (uint32_t)m); o->n = (uint32_t)m + 4;
    vag_begin(&o->prog, 1);
    vag_ins(&o->prog, V5_LOAD, 0, 0, 0, 0); vag_ins(&o->prog, V5_ZSTD, 16, 0, 0, 0); vag_ins(&o->prog, V5_EMIT, 0, 16, 0, 0);
    o->time = (uint64_t)n * VAG_T_ZSTD;
    return 1;
}

/* ================================================================ 2. an open archive, and its contents */

typedef struct { uint64_t id; uint8_t *p; uint32_t n; int state; uint64_t used; } VagRaw;      /* state: VAG_READY, VAG_WAITS: being unpacked, VAG_BROKEN */
enum { VAG_READY, VAG_WAITS, VAG_BROKEN };
typedef struct VaoOp VaoOp;
struct Vac {
    char *file;
    Vdb *d;
    VacOpen o;
    VacLimits l;
    int threads;
    VaxIndex ix;                                                      /* as the file is */
    VaxIndex view; int in;                                            /* with the changes of the open transaction; in: one is open. Its texts may lie in ix */
    VaoOp **op; uint64_t nop, capop;                                  /* these changes */
    VagRaw *raw; uint64_t nraw, capraw, clock;                        /* unpacked groups, by id */
    int held, tied;                                                   /* so many calls hold the state of the file (vac_hold); tied: one of them is the open transaction */
    uint64_t followed;                                                /* the newer state whose places the contents of ix have, 0: none (vac_follow) */
    uint64_t *lost, nlost;                                            /* groups of ix that are not there any more */
    char **mv; uint64_t nmv, capmv;                                   /* from, to, from, to ..: names that this transaction changes. What is said about them goes along when it is done (notes.c) */
    char *said;                                                       /* the texts of vac_stat */
    int old, wrote, cleaned;                                          /* old: bytes that nothing needs may be in the file; cleaned: vac_clean was called */
    pthread_t idle; pthread_mutex_t mu; pthread_cond_t cv; int running, stop, waits; double due;      /* the thread of part 5 */
};
static const uint8_t *vao_bytes(const Vac *a, uint64_t group);        /* packed bytes that are not in the file yet, NULL */
static inline const VaxIndex *vac_ix(const Vac *a) { return a->in ? &a->view : &a->ix; }

static int vac_lost(const Vac *a, uint64_t id) { for (uint64_t k = 0; k < a->nlost; k++) if (a->lost[k] == id) return 1; return 0; }
static const char vac_lost_text[] = "archive: these bytes were removed meanwhile; vac_refresh shows the newest state";
static uint64_t vag_find(const Vac *a, uint64_t id) {                 /* the place of a group, or where it would be */
    uint64_t lo = 0, hi = a->nraw;
    while (lo < hi) { const uint64_t m = (lo + hi) / 2; if (a->raw[m].id < id) lo = m + 1; else hi = m; }
    return lo;
}
static const VagRaw *vag_raw(const Vac *a, uint64_t id) { const uint64_t k = vag_find(a, id); return k < a->nraw && a->raw[k].id == id && __atomic_load_n(&a->raw[k].state, __ATOMIC_ACQUIRE) == VAG_READY ? &a->raw[k] : NULL; }
static void vag_forget(Vac *a, uint64_t keep) {                       /* the oldest go until `keep` bytes are left; those used since the last call of vag_load stay */
    uint64_t sum = 0;
    for (uint64_t k = 0; k < a->nraw; k++) sum += a->raw[k].n;
    while (sum > keep) {
        uint64_t old = VAC_NONE;
        for (uint64_t k = 0; k < a->nraw; k++) if (a->raw[k].used < a->clock && (old == VAC_NONE || a->raw[k].used < a->raw[old].used)) old = k;
        if (old == VAC_NONE) return;
        const uint64_t used = a->raw[old].used;                       /* all of one call at once */
        uint64_t m = 0;
        for (uint64_t k = 0; k < a->nraw; k++) if (a->raw[k].used == used) { sum -= a->raw[k].n; free(a->raw[k].p); } else a->raw[m++] = a->raw[k];
        a->nraw = m;
    }
}

/* the contents that files need, one byte for each; the same for recipes, if asked for */
static uint8_t *vac_live(const VaxIndex *ix, uint8_t *recipe) {
    uint8_t *live = (uint8_t *)box_xcalloc((size_t)ix->ncontent + 1);
    for (uint64_t k = 0; k < ix->nfile; k++) if (ix->file[k].content) live[vax_content(ix, ix->file[k].content) - ix->content] = 1;
    for (uint64_t k = ix->ncontent; k--; ) {                          /* a content needs only those before it: once through is enough */
        if (!live[k]) continue;
        const VaxContent *c = &ix->content[k];
        for (uint32_t q = 0; q < c->nparts; q++) {
            const VaxPart *p = &ix->part[c->first + q];
            if (p->kind == VAX_P_ZEROS || p->kind == VAX_P_GROUP) continue;
            const uint64_t at = (uint64_t)(vax_content(ix, p->a) - ix->content);
            const VaxRecipe *r = p->kind == VAX_P_COLUMNS || p->kind == VAX_P_DEFLATE ? vax_recipe(ix, p->b) : NULL;
            const uint32_t n = p->kind == VAX_P_COLUMNS ? vax_g32(r->p) : 1;
            for (uint32_t z = 0; z < n; z++) live[at + z] = 1;
            if (r && recipe) recipe[r - ix->recipe] = 1;
            if (p->kind == VAX_P_CHOICES || p->kind == VAX_P_PATCH) live[vax_content(ix, p->b) - ix->content] = 1;
        }
    }
    return live;
}

typedef struct { uint64_t *id, n, cap; } VagIds;
static void vag_want(VagIds *w, uint64_t id) { if (w->n && w->id[w->n - 1] == id) return; VAC_PUSH(w->id, w->n, w->cap, id); }
static void vag_ids(VagIds *w) { if (!w->n) return; VaxIds s = {w->id, w->n}; vax_ids_sort(&s); w->n = s.n; }
/* the groups that bytes off .. off + len of content c need */
static void vag_need(const VaxIndex *ix, const VaxContent *c, uint64_t off, uint64_t len, VagIds *w) {
    uint64_t at = 0;
    for (uint32_t k = 0; k < c->nparts && len; k++) {
        const VaxPart *p = &ix->part[c->first + k];
        const uint64_t from = at;
        at += p->len;
        if (at <= off) continue;
        if (from >= off + len) break;
        const uint64_t lo = off > from ? off - from : 0, hi = off + len < at ? off + len - from : p->len;
        const VaxContent *a = p->kind == VAX_P_GROUP || p->kind == VAX_P_ZEROS ? NULL : vax_content(ix, p->a), *b;
        if (p->kind == VAX_P_GROUP) vag_want(w, p->a);
        else if (p->kind == VAX_P_CONTENT) vag_need(ix, a, p->off + lo, hi - lo, w);
        else if (p->kind == VAX_P_COLUMNS) { const uint32_t n = vax_g32(vax_recipe(ix, p->b)->p); for (uint32_t q = 0; q < n; q++) vag_need(ix, &a[q], 0, a[q].size, w); }
        else if (a) {
            vag_need(ix, a, 0, a->size, w);
            if ((p->kind == VAX_P_CHOICES || p->kind == VAX_P_PATCH) && (b = vax_content(ix, p->b))) vag_need(ix, b, 0, b->size, w);
        }
    }
}
/* the memory that vag_range takes beside its output, at most */
static uint64_t vag_beside(const VaxIndex *ix, const VaxContent *c) {
    uint64_t most = 0;
    for (uint32_t k = 0; k < c->nparts; k++) {
        const VaxPart *p = &ix->part[c->first + k];
        if (p->kind == VAX_P_GROUP || p->kind == VAX_P_ZEROS) continue;
        const VaxContent *a = vax_content(ix, p->a), *b = p->kind == VAX_P_CHOICES || p->kind == VAX_P_PATCH ? vax_content(ix, p->b) : NULL;
        uint64_t s = p->kind == VAX_P_CONTENT ? 0 : p->len, under = vag_beside(ix, a);
        if (p->kind == VAX_P_COLUMNS) { const uint32_t n = vax_g32(vax_recipe(ix, p->b)->p); for (uint32_t q = 0; q < n; q++) s += a[q].size; }
        else if (p->kind != VAX_P_CONTENT) s += a->size;
        if (b) { const uint64_t u = vag_beside(ix, b); s += b->size; if (u > under) under = u; }
        if (s + under > most) most = s + under;
    }
    return most;
}

typedef struct { const VaxGroup *g; uint8_t *packed, *raw; const uint8_t *p; int rc; char err[300]; } VagJob;
static uint64_t vag_time(const VaxGroup *g) { return g->nprogram ? (uint64_t)g->raw * VAG_T_LZMA_RAW + (uint64_t)g->packed * VAG_T_LZMA_PACKED : (uint64_t)g->raw * VAG_T_COPY; }
static int vag_cmp_job(const void *x, const void *y) { const VagJob *a = (const VagJob *)x, *b = (const VagJob *)y; const uint64_t s = vag_time(a->g), t = vag_time(b->g); return s != t ? (s > t ? -1 : 1) : a->g->id < b->g->id ? -1 : a->g->id > b->g->id; }
/* gets those of the groups w ready that are not there: room for them, and their packed bytes. Whatever was there may go, except these. The longest come first */
static VagJob *vag_ready(Vac *a, VagIds *w, uint64_t *count) {
    const VaxIndex *ix = vac_ix(a);
    vag_ids(w);
    a->clock++;
    uint64_t n = 0;
    VagJob *j = (VagJob *)box_xcalloc((size_t)(w->n + 1) * sizeof *j);
    for (uint64_t k = 0; k < w->n; k++) {
        const uint64_t at = vag_find(a, w->id[k]);
        if (at < a->nraw && a->raw[at].id == w->id[k]) a->raw[at].used = a->clock;
        else j[n++].g = vax_group(ix, w->id[k]);
    }
    vag_forget(a, a->o.cache == VAC_NONE ? 0 : a->o.cache);
    while (a->capraw < a->nraw + n) a->raw = (VagRaw *)vac_more(a->raw, a->capraw, &a->capraw, sizeof *a->raw);
    for (uint64_t k = a->nraw + n, p = a->nraw, q = n; q; ) {         /* both are sorted by id: from the end on */
        if (p && a->raw[p - 1].id > j[q - 1].g->id) a->raw[--k] = a->raw[--p];
        else { q--; j[q].raw = (uint8_t *)box_xmalloc(j[q].g->raw); a->raw[--k] = (VagRaw){j[q].g->id, j[q].raw, j[q].g->raw, VAG_WAITS, a->clock}; }
    }
    a->nraw += n;
    for (uint64_t k = 0; k < n; k++) {                                /* from the file one by one: a handle is for one thread */
        j[k].p = vao_bytes(a, j[k].g->id);
        if (!j[k].p && vac_lost(a, j[k].g->id)) j[k].rc = vu_fail(j[k].err, sizeof j[k].err, VU_E_NOTFOUND, "%s", vac_lost_text);
        else if (!j[k].p) { j[k].packed = (uint8_t *)box_xmalloc(j[k].g->packed); j[k].p = j[k].packed; j[k].rc = vax_bytes(a->d, j[k].g, j[k].packed, j[k].err, sizeof j[k].err); }
    }
    if (n) qsort(j, (size_t)n, sizeof *j, vag_cmp_job);
    *count = n;
    return j;
}
static void vag_job(const Vac *a, VagJob *j) {
    if (!j->rc) j->rc = vag_unpack(j->g, j->p, j->raw, j->err, sizeof j->err);
    __atomic_store_n(&a->raw[vag_find(a, j->g->id)].state, j->rc ? VAG_BROKEN : VAG_READY, __ATOMIC_RELEASE);
}
/* those that are broken go. bad: their ids; NULL: the first of them is an error */
static int vag_over(Vac *a, VagJob *j, uint64_t n, VagIds *bad, char *err, size_t errlen) {
    int rc = VU_OK;
    for (uint64_t k = 0; k < n; k++) {
        free(j[k].packed);
        if (!j[k].rc) continue;
        if (bad) VAC_PUSH(bad->id, bad->n, bad->cap, j[k].g->id); else if (!rc) rc = vu_fail(err, errlen, j[k].rc, "%s", j[k].err);
    }
    uint64_t m = 0;
    for (uint64_t k = 0; k < a->nraw; k++) if (a->raw[k].state == VAG_READY) a->raw[m++] = a->raw[k]; else free(a->raw[k].p);
    a->nraw = m;
    free(j);
    return rc;
}
typedef struct { const Vac *a; VagJob *j; } VagAll;
static void vag_all(uint64_t k, void *ctx) { const VagAll *x = (const VagAll *)ctx; vag_job(x->a, &x->j[k]); }
/* unpacks those of the groups w that are not there */
static int vag_load(Vac *a, VagIds *w, VagIds *bad, char *err, size_t errlen) {
    uint64_t n;
    VagAll x = {a, vag_ready(a, w, &n)};
    w5_map(a->threads, n, vag_all, &x);
    return vag_over(a, x.j, n, bad, err, errlen);
}

/* bytes off .. off + len of content c into out. Its groups are there (vag_load). For several threads. threads: how many may work on it; the parts of a document that have to be packed again do
 * not need each other */
static int vag_range(const Vac *a, const VaxIndex *ix, const VaxContent *c, uint64_t off, uint64_t len, uint8_t *out, int threads, char *err, size_t errlen);
typedef struct { const Vac *a; const VaxIndex *ix; const VaxContent *c; uint8_t *out; const uint64_t *from; int threads; int rc; pthread_mutex_t mu; char err[300]; } VagSpread;
static void vag_spread_one(uint64_t k, void *ctx) {
    VagSpread *s = (VagSpread *)ctx;
    char e[300] = "";
    if (__atomic_load_n(&s->rc, __ATOMIC_RELAXED)) return;
    const int rc = vag_range(s->a, s->ix, s->c, s->from[k], s->from[k + 1] - s->from[k], s->out + s->from[k], 1, e, sizeof e);
    if (!rc) return;
    pthread_mutex_lock(&s->mu);
    if (!s->rc) { memcpy(s->err, e, sizeof e); __atomic_store_n(&s->rc, rc, __ATOMIC_RELAXED); }
    pthread_mutex_unlock(&s->mu);
}
/* all of a content: each stretch up to and with a slow part is a piece of work */
static int vag_whole(const Vac *a, const VaxIndex *ix, const VaxContent *c, uint8_t *out, int threads, char *err, size_t errlen) {
    uint64_t *from = NULL, n = 0, cap = 0, at = 0, slow = 0;
    VAC_PUSH(from, n, cap, 0);
    for (uint32_t k = 0; threads > 1 && k < c->nparts; k++) {
        const VaxPart *p = &ix->part[c->first + k];
        at += p->len;
        if ((p->kind == VAX_P_CHOICES || p->kind == VAX_P_DEFLATE || p->kind == VAX_P_LEPTON) && at - from[n - 1] >= 16384) { VAC_PUSH(from, n, cap, at); slow++; }
    }
    int rc;
    if (slow < 2) rc = vag_range(a, ix, c, 0, c->size, out, threads, err, errlen);
    else {
        if (from[n - 1] < c->size) VAC_PUSH(from, n, cap, c->size);
        VagSpread s = {.a = a, .ix = ix, .c = c, .out = out, .from = from};
        pthread_mutex_init(&s.mu, NULL);
        w5_map(threads, n - 1, vag_spread_one, &s);
        pthread_mutex_destroy(&s.mu);
        rc = s.rc;
        if (rc) vu_fail(err, errlen, rc, "%s", s.err);
    }
    free(from);
    return rc;
}
static int vag_range(const Vac *a, const VaxIndex *ix, const VaxContent *c, uint64_t off, uint64_t len, uint8_t *out, int threads, char *err, size_t errlen) {
    uint64_t at = 0;
    int rc = VU_OK;
    for (uint32_t k = 0; k < c->nparts && len && !rc; k++) {
        const VaxPart *p = &ix->part[c->first + k];
        const uint64_t from = at;
        at += p->len;
        if (at <= off) continue;
        if (from >= off + len) break;
        const uint64_t lo = off > from ? off - from : 0, hi = off + len < at ? off + len - from : p->len;
        uint8_t *to = out + (from + lo - off);
        if (p->kind == VAX_P_ZEROS) { memset(to, 0, (size_t)(hi - lo)); continue; }
        if (p->kind == VAX_P_GROUP) {
            const VagRaw *g = vag_raw(a, p->a);
            if (!g && vac_lost(a, p->a)) return vu_fail(err, errlen, VU_E_NOTFOUND, "%s", vac_lost_text);
            if (!g) return vu_fail(err, errlen, VU_E_CORRUPT, "archive: group %llu could not be unpacked", VU_U(p->a));
            memcpy(to, g->p + p->off + lo, (size_t)(hi - lo));
            continue;
        }
        const VaxContent *x = vax_content(ix, p->a);
        if (p->kind == VAX_P_CONTENT) { rc = vag_range(a, ix, x, p->off + lo, hi - lo, to, threads, err, errlen); continue; }
        if (p->kind == VAX_P_PATCH) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "archive: a patch, which this library does not know yet");
        const int whole = !lo && hi == p->len;                        /* the others are made as a whole */
        uint8_t *all = whole ? to : (uint8_t *)box_xmalloc((size_t)p->len);
        if (p->kind == VAX_P_COLUMNS) {
            const VaxRecipe *r = vax_recipe(ix, p->b);
            const uint32_t n = vax_g32(r->p);
            VacBytes *s = (VacBytes *)box_xcalloc((size_t)n * sizeof *s);
            for (uint32_t q = 0; q < n && !rc; q++) { uint8_t *t = (uint8_t *)box_xmalloc((size_t)x[q].size + 1); s[q] = (VacBytes){t, x[q].size}; rc = vag_range(a, ix, &x[q], 0, x[q].size, t, threads, err, errlen); }
            if (!rc) rc = val_join(s, n, r->p + 4, r->n - 4, all, p->len, err, errlen);
            for (uint32_t q = 0; q < n; q++) free((void *)(uintptr_t)s[q].p);
            free(s);
        } else {
            const VaxContent *y = p->kind == VAX_P_CHOICES ? vax_content(ix, p->b) : NULL;
            const VaxRecipe *r = p->kind == VAX_P_DEFLATE ? vax_recipe(ix, p->b) : NULL;
            uint8_t *t = (uint8_t *)box_xmalloc((size_t)x->size + 1), *b = y ? (uint8_t *)box_xmalloc((size_t)y->size + 1) : NULL;
            rc = vag_range(a, ix, x, 0, x->size, t, threads, err, errlen);
            if (!rc && y) rc = vag_range(a, ix, y, 0, y->size, b, threads, err, errlen);
            if (rc) {}
            else if (p->kind == VAX_P_LEPTON) rc = w5_lepton_unpack(t, x->size, all, p->len) ? vu_fail(err, errlen, vcol_lepton_here() ? VU_E_CORRUPT : VU_E_UNSUPPORTED, vcol_lepton_here() ? "archive: a JPEG cannot be made again" : "archive: a JPEG was packed with Lepton, and this library was built without it") : VU_OK;
            else if (p->kind == VAX_P_JPEG) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "archive: a JPEG was packed by an older Vcol, and this version cannot unpack it: take it out with the version that wrote it");
            else rc = vaz_again(t, x->size, p->kind, y ? b : r->p, y ? y->size : r->n, threads, all, p->len, err, errlen);
            free(t); free(b);
        }
        if (!whole) { if (!rc) memcpy(to, all + lo, (size_t)(hi - lo)); free(all); }
    }
    return rc;
}

/* ---- many contents, one window after the other. see: called with all bytes of content k of the list at once (at 0, last 1), from several threads; one that is too large for that comes in
 * pieces, from one thread. rc not 0: p is NULL, why says what is wrong with it: for a large one that may come after good pieces. Anything but 0 from see stops */
typedef int (*VagSee)(void *who, uint64_t k, const uint8_t *p, uint64_t n, uint64_t at, int last, int rc, const char *why);
typedef struct { uint64_t at, first, late, cost; } VagOrder;          /* first: its first group. late: how long its longest group takes; cost: how long it takes itself */
static int vag_cmp_order(const void *x, const void *y) { const VagOrder *a = (const VagOrder *)x, *b = (const VagOrder *)y; return a->first != b->first ? (a->first < b->first ? -1 : 1) : a->at < b->at ? -1 : a->at > b->at; }
static int vag_cmp_late(const void *x, const void *y) {              /* those that can begin first; of these the longest */
    const VagOrder *a = (const VagOrder *)x, *b = (const VagOrder *)y;
    return a->late != b->late ? (a->late < b->late ? -1 : 1) : a->cost != b->cost ? (a->cost > b->cost ? -1 : 1) : a->at < b->at ? -1 : a->at > b->at;
}
static uint64_t vag_cost(const VaxIndex *ix, const VaxContent *c) {
    uint64_t s = c->size * VAG_T_SUM;
    for (uint32_t k = 0; k < c->nparts; k++) { const VaxPart *p = &ix->part[c->first + k]; if (p->kind == VAX_P_LEPTON) s += p->len * VAG_T_LEPTON; else if (p->kind == VAX_P_CHOICES || p->kind == VAX_P_DEFLATE) s += p->len * VAG_T_CHOICES; }
    return s;
}
/* the groups and the contents are the pieces of one job: a content waits until its groups are ready. No standstill: the groups come first, so each is done or a running thread has it */
typedef struct { const Vac *a; const VaxIndex *ix; const VaxContent **c; const VagOrder *o; VagSee see; void *who; int threads; int stop; VagJob *j; uint64_t nj; pthread_mutex_t mu; pthread_cond_t cv; } VagEach;
static void vag_each_one(uint64_t k, void *ctx) {
    VagEach *e = (VagEach *)ctx;
    if (k < e->nj) {
        vag_job(e->a, &e->j[k]);
        pthread_mutex_lock(&e->mu); pthread_cond_broadcast(&e->cv); pthread_mutex_unlock(&e->mu);
        return;
    }
    k -= e->nj;
    if (__atomic_load_n(&e->stop, __ATOMIC_RELAXED)) return;
    VagIds w = {0};
    if (e->nj) vag_need(e->ix, e->c[e->o[k].at], 0, e->c[e->o[k].at]->size, &w);
    for (uint64_t q = 0; q < w.n; q++) {
        const int *state = &e->a->raw[vag_find(e->a, w.id[q])].state;
        if (__atomic_load_n(state, __ATOMIC_ACQUIRE) != VAG_WAITS) continue;
        pthread_mutex_lock(&e->mu);
        while (__atomic_load_n(state, __ATOMIC_ACQUIRE) == VAG_WAITS) pthread_cond_wait(&e->cv, &e->mu);
        pthread_mutex_unlock(&e->mu);
    }
    free(w.id);
    const VaxContent *c = e->c[e->o[k].at];
    char why[300] = "";
    uint8_t *p = (uint8_t *)big_alloc((size_t)c->size + 1);
    int rc = p ? vag_whole(e->a, e->ix, c, p, e->threads, why, sizeof why) : vu_fail(why, sizeof why, VU_E_LIMIT, "no memory for %llu bytes", VU_U(c->size));
    if (!rc) {
        VacSum s; uint8_t h[32];
        vac_sum_new(&s); vac_sum_add(&s, p, c->size); vac_sum_end(&s, h);
        if (vac_first8(h) != c->check) rc = vu_fail(why, sizeof why, VU_E_CORRUPT, "archive: content %llu does not have its checksum", VU_U(c->id));
    }
    const int r = e->see(e->who, e->o[k].at, rc ? NULL : p, c->size, 0, 1, rc, why);
    free(p);
    if (r) { int none = 0; __atomic_compare_exchange_n(&e->stop, &none, r, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED); }
}
static int vag_large(Vac *a, const VaxContent *c, uint64_t k, uint64_t window, VagSee see, void *who, uint64_t from, uint64_t to, char *err, size_t errlen) {
    VacSum s;
    vac_sum_new(&s);
    const int all = !from && to == c->size;
    uint8_t *p = (uint8_t *)big_alloc((size_t)(window < to - from ? window : to - from) + 1);
    int rc = VU_OK, r = 0;
    char why[300] = "";
    for (uint64_t at = from; !r; ) {
        const uint64_t n = to - at < window ? to - at : window;
        VagIds w = {0};
        vag_need(vac_ix(a), c, at, n, &w);
        rc = vag_load(a, &w, NULL, why, sizeof why);
        free(w.id);
        if (!rc) rc = vag_range(a, vac_ix(a), c, at, n, p, a->threads, why, sizeof why);
        if (!rc && all) {
            vac_sum_add(&s, p, n);
            if (at + n == to) { uint8_t h[32]; vac_sum_end(&s, h); if (vac_first8(h) != c->check) rc = vu_fail(why, sizeof why, VU_E_CORRUPT, "archive: content %llu does not have its checksum", VU_U(c->id)); }
        }
        r = see(who, k, rc ? NULL : p, n, at - from, rc || at + n == to, rc, why);
        at += n;
        if (rc || at == to) break;
    }
    free(p);
    if (r) return vu_fail(err, errlen, VU_E_OTHER, "stopped by the caller");
    return VU_OK;
}
static int vag_each(Vac *a, const VaxContent **c, uint64_t n, VagSee see, void *who, VacGo go, void *gowho, char *err, size_t errlen) {
    const VaxIndex *ix = vac_ix(a);
    const uint64_t window = a->l.memory / 2 < (1ull << 30) ? a->l.memory / 2 : 1ull << 30;
    VagOrder *o = (VagOrder *)box_xmalloc((size_t)n * sizeof *o);
    uint64_t all = 0, done = 0;
    int rc = VU_OK;
    for (uint64_t k = 0; k < n; k++) {
        VagIds w = {0};
        vag_need(ix, c[k], 0, c[k]->size ? 1 : 0, &w);
        o[k] = (VagOrder){k, w.n ? w.id[0] : 0, 0, 0};
        free(w.id);
        all += c[k]->size;
    }
    if (n) qsort(o, (size_t)n, sizeof *o, vag_cmp_order);
    for (uint64_t k = 0; k < n && !rc; ) {
        VagIds w = {0}, bad = {0};
        uint64_t m = k, sum = 0, last = 0, bytes = 0;
        const VaxContent *x = c[o[k].at];
        const uint64_t beside = vag_beside(ix, x);
        if (a->l.memory != VAC_NONE && beside > a->l.memory) { char why[200]; const int r = see(who, o[k].at, NULL, x->size, 0, 1, vu_fail(why, sizeof why, VU_E_LIMIT, "%llu bytes of memory are needed to put it together: more than the limit", VU_U(beside)), why); if (r) rc = vu_fail(err, errlen, VU_E_OTHER, "stopped by the caller"); k++; continue; }
        if (x->size > window / 2) { rc = vag_large(a, x, o[k].at, 64ull << 20, see, who, 0, x->size, err, errlen); bytes = x->size; m = k + 1; }
        else {
            for (; m < n; m++) {
                x = c[o[m].at];
                sum += x->size + vag_beside(ix, x);
                if (o[m].first != last) { sum += VAC_GROUP_MOST; last = o[m].first; }
                if (m > k && (sum > window || x->size > window / 2)) break;
                vag_need(ix, x, 0, x->size, &w);
                bytes += x->size;
            }
            VagEach e = {.a = a, .ix = ix, .c = c, .o = o + k, .see = see, .who = who, .threads = a->threads};
            if (m - k == 1) { rc = vag_load(a, &w, &bad, err, errlen); if (!rc) vag_each_one(0, &e); }
            else {
                e.j = vag_ready(a, &w, &e.nj);
                for (uint64_t q = k; q < m; q++) {
                    VagIds z = {0};
                    vag_need(ix, c[o[q].at], 0, c[o[q].at]->size, &z);
                    for (uint64_t y = 0; y < z.n; y++) if (__atomic_load_n(&a->raw[vag_find(a, z.id[y])].state, __ATOMIC_RELAXED) == VAG_WAITS) { const uint64_t t = vag_time(vax_group(ix, z.id[y])); if (t > o[q].late) o[q].late = t; }
                    free(z.id);
                    o[q].cost = vag_cost(ix, c[o[q].at]);
                }
                qsort(o + k, (size_t)(m - k), sizeof *o, vag_cmp_late);
                pthread_mutex_init(&e.mu, NULL); pthread_cond_init(&e.cv, NULL);
                w5_map(a->threads, e.nj + (m - k), vag_each_one, &e);
                pthread_mutex_destroy(&e.mu); pthread_cond_destroy(&e.cv);
                rc = vag_over(a, e.j, e.nj, &bad, err, errlen);
            }
            if (!rc && e.stop) rc = vu_fail(err, errlen, VU_E_OTHER, "stopped by the caller");
        }
        free(w.id); free(bad.id);
        done += bytes; k = m;
        if (!rc && go && go(gowho, done, all)) rc = vu_fail(err, errlen, VU_E_OTHER, "stopped by the caller");
    }
    free(o);
    vag_forget(a, a->o.cache == VAC_NONE ? 0 : a->o.cache);
    return rc;
}

/* ================================================================ 3. packing: files in, contents, parts and groups out. Their ids are VAC_NEW + 0, 1, .. */

typedef struct {
    /* what the caller says */
    const char *name;                                                 /* its path: similar names are put next to each other */
    const char *from;                                                 /* on the disk. NULL: data, or the content src_id of the archive src */
    const uint8_t *data; uint64_t n;
    Vac *src; uint64_t src_id;
    uint64_t old;                                                     /* the content of the archive that it replaces: stretches of it are not written again. 0: none */
    /* what comes out */
    int rc; char *why;                                                /* rc not 0: it is left out */
    uint64_t content;                                                 /* its id: an old or a new one */
} VapIn;

typedef struct { uint64_t of, at, len; int kind; uint64_t a, off; } VapLoc;      /* bytes at .. of an item: a part (VAX_P_GROUP: a: number of the group in this batch; VAX_P_CONTENT: an old content) */
typedef struct VapNode VapNode;
typedef struct {                                                      /* bytes that are cut and sorted into groups */
    const uint8_t *p; uint64_t n; uint8_t *own;
    uint64_t ref, refat;                                              /* an old content, and where in it these bytes begin: only found in, never written. 0: new */
    int shape; uint32_t width, near_, far_;
    const char *name; uint64_t order;
    VapLoc *loc; uint64_t nloc, caploc;
    int used;                                                         /* others take stretches from it, or it takes some */
} VapItem;
enum { VAP_PLAIN, VAP_OPEN, VAP_LEPTON, VAP_LINES };
struct VapNode {                                                      /* a content that is to be made */
    const uint8_t *p; uint64_t n; uint8_t *own;
    const char *name;
    int way, level, shape; uint32_t width, near_, far_;
    VapNode **kid; uint32_t nkid;                                     /* OPEN: raw bytes and choices of each stream; LEPTON: one; LINES: the columns */
    VazStream *st; uint64_t nst;
    uint8_t *recipe; uint64_t nrecipe;
    uint8_t *lep; uint64_t nlep;                                      /* a JPEG file as a Lepton file */
    uint64_t guess, saved, cost;                                      /* bytes it takes as it is; opened: bytes less, and ps more to unpack */
    VapItem *item;
    uint64_t id;
    VapIn *in;                                                        /* the file it is, NULL: something inside of one, or a piece */
};
typedef struct { uint64_t key, size; uint8_t sum[32]; uint64_t id; const VapIn *in; } VapKnown;      /* id: a content of the archive; 0: that of in */

typedef struct {
    const VacPack *o; VacLimits l; int threads; uint32_t cores, most; uint64_t flags;
    Vac *old;                                                         /* the archive it goes into, NULL: a new one */
    uint64_t total;                                                   /* bytes of all files, as far as it is known */
    VacReport *report;
    uint64_t batch_groups;                                            /* number of the first group of this batch */
    VapKnown *known; uint64_t nknown, capknown;                       /* what was packed already: open addressing, by key */
    /* the result */
    VaxContent *content; uint64_t ncontent, capcontent;
    VaxPart *part; uint64_t npart, cappart;
    VaxGroup *group; uint8_t **bytes; uint64_t ngroup, capgroup, capbytes;
    VaxRecipe *recipe; uint64_t nrecipe, caprecipe;
    uint8_t **hold; uint64_t nhold, caphold;                          /* programs, recipes, hashes */
    uint64_t packed;
    int64_t room;                                                     /* ps for one core that the groups of this batch may take to unpack */
    uint64_t longest;                                                 /* and one of them */
    V9Part tell;                                                      /* how far it is: every byte counts 8 times */
} VapJob;
enum { VAP_T_LOAD = 1, VAP_T_OPEN = 3, VAP_T_PACK = 4 };

static void vap_begin(VapJob *j, const VacPack *o, Vac *old, uint64_t total, VacReport *report) {
    static const VacPack none = {0};
    memset(j, 0, sizeof *j);
    j->o = o ? o : &none; j->old = old; j->total = total; j->report = report;
    j->l = vac_limits(&j->o->limits);
    j->threads = threads_for((int)j->o->threads);
    j->cores = j->o->cores ? j->o->cores : 8;
    j->most = !j->o->group || j->o->group > VAC_GROUP_MOST ? VAC_GROUP_MOST : j->o->group < 65536 ? 65536 : j->o->group;
    j->flags = j->o->flags;
}
static void vap_bytes_free(VapJob *j) { for (uint64_t k = 0; k < j->ngroup; k++) { free(j->bytes[k]); j->bytes[k] = NULL; } }
static void vap_free(VapJob *j) {
    vap_bytes_free(j);
    for (uint64_t k = 0; k < j->nhold; k++) free(j->hold[k]);
    free(j->hold); free(j->content); free(j->part); free(j->group); free(j->bytes); free(j->recipe); free(j->known);
    memset(j, 0, sizeof *j);
}
static const uint8_t *vap_hold(VapJob *j, const void *p, uint64_t n) { uint8_t *q = (uint8_t *)vac_dupn((const char *)p, n); VAC_PUSH(j->hold, j->nhold, j->caphold, q); return q; }

/* ---- what the bytes are, from the bytes alone */
static inline uint32_t vap_le32(const uint8_t *p) { return vax_g32(p); }
static inline uint32_t vap_le16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static void vap_look(VapNode *x) {
    const uint8_t *p = x->p;
    const uint64_t n = x->n;
    x->shape = VAX_S_OTHER; x->width = x->near_ = x->far_ = 0;
    if (n < 16) { x->shape = n ? VAX_S_TEXT : VAX_S_OTHER; return; }
    if (n > 64 && p[0] == 'B' && p[1] == 'M' && vap_le32(p + 14) >= 40 && !vap_le32(p + 30)) {
        const uint32_t bits = vap_le16(p + 28), w = vap_le32(p + 18);
        if ((bits == 24 || bits == 32 || bits == 8) && w && w < 1u << 20) { x->shape = VAX_S_PIXELS; x->width = 1; x->near_ = bits / 8; x->far_ = (w * bits + 31) / 32 * 4; return; }
    }
    if (n > 64 && !memcmp(p, "RIFF", 4) && !memcmp(p + 8, "WAVEfmt ", 8) && (vap_le16(p + 20) == 1 || vap_le16(p + 20) == 0xFFFE)) {
        const uint32_t ch = vap_le16(p + 22), bits = vap_le16(p + 34);
        if (ch && ch <= 4 && (bits == 8 || bits == 16 || bits == 24 || bits == 32)) { x->shape = VAX_S_SOUND; x->width = bits == 24 ? 1 : bits / 8; x->near_ = bits == 24 ? 3 * ch : ch; x->far_ = 1; return; }
    }
    if (!memcmp(p, "\x7f" "ELF", 4) || !memcmp(p, "MZ", 2) || !memcmp(p, "\xcf\xfa\xed\xfe", 4)) { x->shape = VAX_S_PROGRAM; return; }
    /* pieces from the whole length, so that a head of another kind does not decide */
    uint32_t odd = 0;
    const uint32_t m = n < 65536 ? (uint32_t)n : 65536, piece = 4096;
    uint8_t *s = (uint8_t *)box_xmalloc(m);
    if (m == n) memcpy(s, p, m);
    else for (uint32_t k = 0; k < m / piece; k++) memcpy(s + (size_t)k * piece, p + (n - piece) / (m / piece - 1) * k / 64 * 64, piece);      /* 64: in step with numbers of up to 8 bytes */
    for (uint32_t k = 0; k < m; k++) odd += s[k] < 32 ? s[k] != '\n' && s[k] != '\r' && s[k] != '\t' && s[k] != 27 && s[k] != 12 : 0;
    if (odd <= m / 1000) x->shape = VAX_S_TEXT;
    else {
        const uint64_t one = vag_bits(s, m, 1), full = (uint64_t)m * 8 * 4096;
        if (one > full - full / 80) x->shape = VAX_S_PACKED;
        if (n >= 65536) for (uint32_t w = 2; w <= 8; w *= 2) {        /* numbers of w bytes: byte k of each resembles the others */
            uint64_t sum = 0;
            for (uint32_t k = 0; k < w; k++) sum += vag_bits(s + k, m - k, w);
            if (sum < one - one / 14 && (x->shape != VAX_S_ARRAYS)) { x->shape = VAX_S_ARRAYS; x->width = w; x->near_ = x->far_ = 1; }
        }
    }
    free(s);
}
static uint64_t vap_lzma(const uint8_t *p, uint64_t n, uint32_t nice, uint32_t depth) {      /* bytes it packs to, in blocks of 16 MiB */
    uint64_t sum = 0;
    for (uint64_t at = 0; at < n; at += VAC_GROUP_MOST) {
        const uint64_t m = n - at < VAC_GROUP_MOST ? n - at : VAC_GROUP_MOST;
        uint8_t *t = (uint8_t *)box_xmalloc((size_t)m + 16);
        const int64_t k = lz_encode(t, m, p + at, m, v5_lzma_arg((size_t)m), nice, depth);
        sum += k > 0 ? (uint64_t)k : m;
        free(t);
    }
    return sum;
}
static uint64_t vap_guess(const uint8_t *p, uint64_t n) {             /* about: from up to 1 MiB in four places */
    const uint64_t most = 1u << 20;
    if (n <= most) return vap_lzma(p, n, 32, 4);
    uint8_t *t = (uint8_t *)box_xmalloc(most);
    for (uint64_t k = 0; k < 4; k++) memcpy(t + k * (most / 4), p + (n - most / 4) / 3 * k, most / 4);
    const uint64_t g = vap_lzma(t, most, 32, 4);
    free(t);
    return (uint64_t)((double)g / (double)most * (double)n);
}

/* ---- opening: zip, docx, pdf, gz, png, and jpeg when it is asked for, level after level */
static VapNode *vap_node(const uint8_t *p, uint64_t n, uint8_t *own, const char *name, int level) {
    VapNode *x = (VapNode *)box_xcalloc(sizeof *x);
    x->p = p; x->n = n; x->own = own; x->name = name; x->level = level;
    return x;
}
static void vap_node_free(VapNode *x) {
    if (!x) return;
    for (uint32_t k = 0; k < x->nkid; k++) vap_node_free(x->kid[k]);
    free(x->kid); vaz_free(x->st, x->nst); free(x->recipe); free(x->lep); free(x->own); free(x);
}
typedef struct { VapNode **x; const VapJob *j; } VapOpenCtx;
static void vap_try_open(uint64_t k, void *ctx) {
    const VapOpenCtx *c = (const VapOpenCtx *)ctx;
    VapNode *x = c->x[k];
    char e[200];
    vap_look(x);
    x->guess = x->level ? 0 : vap_guess(x->p, x->n);                  /* only files count for the time xz takes */
    if (c->j->flags & VAC_NO_OPEN || x->n < 128 || x->n > VAC_PIECE || x->level > (int)VAC_NEST_MOST) return;
    if (x->p[0] == 0xFF && x->p[1] == 0xD8 && x->p[2] == 0xFF) {
        const int64_t m = c->j->flags & VAC_LEPTON ? w5_lepton_pack(x->p, x->n, &x->lep) : -1;
        if (m > 0) { x->nlep = (uint64_t)m; x->saved = x->n - x->nlep; }              /* cost 0: whoever asks for it has the time */
        return;
    }
    if (x->shape == VAX_S_TEXT && memcmp(x->p, "%PDF", 4)) return;
    if (x->level == (int)VAC_NEST_MOST) return;
    const uint64_t grow = x->n > VAC_OPENED / 100 ? VAC_OPENED : 100 * x->n + (1u << 20);
    if (vaz_open(x->p, x->n, grow < VAC_OPENED ? grow : VAC_OPENED, VAX_P_CHOICES, &x->st, &x->nst, e, sizeof e)) { x->st = NULL; x->nst = 0; }
}
/* what opening saves, by packing both. Small files of the same kind are tried together: alone they would seem to gain less than they do side by side */
typedef struct { VapNode **x; uint64_t n; uint64_t before, after, raw, recipes, packed;  V9Share *tell; } VapTrial;
static void vap_trial(uint64_t k, void *ctx) {
    VapTrial *t = &((VapTrial *)ctx)[k]; V9Share *const own = v9_inner; v9_inner = t->tell;
    WJBuf as = {0}, raw = {0}, how = {0}, rest = {0};
    for (uint64_t q = 0; q < t->n; q++) {
        const VapNode *x = t->x[q];
        uint64_t at = 0;
        wjb_put(&as, x->p, x->n);
        for (uint64_t z = 0; z < x->nst; z++) {
            const VazStream *s = &x->st[z];
            wjb_put(&rest, x->p + at, s->at - at); at = s->at + s->packed;
            wjb_put(&raw, s->raw, s->nraw); wjb_put(&how, s->recipe, s->nrecipe);
            t->packed += s->packed;
        }
        wjb_put(&rest, x->p + at, x->n - at);
    }
    t->raw = raw.n; t->recipes = how.n;
    t->before = vap_lzma((const uint8_t *)as.p, as.n, 32, 8);
    t->after = vap_lzma((const uint8_t *)raw.p, raw.n, 64, 16) + vap_lzma((const uint8_t *)how.p, how.n, 64, 16) + vap_lzma((const uint8_t *)rest.p, rest.n, 64, 16);
    free(as.p); free(raw.p); free(how.p); free(rest.p); v9_inner = own;
}
static int vap_cmp_kind(const void *a, const void *b) {
    const VapNode *x = *(VapNode *const *)a, *y = *(VapNode *const *)b;
    const int c = memcmp(x->p, y->p, 4);
    if (c) return c;
    const int s = strcmp(x->name, y->name);
    return s ? s : x->p < y->p ? -1 : x->p > y->p;
}
static int vap_cmp_worth(const void *a, const void *b) {              /* the most bytes for a second first */
    const VapNode *x = *(VapNode *const *)a, *y = *(VapNode *const *)b;
    const double p = (double)x->saved / (double)(x->cost + 1), q = (double)y->saved / (double)(y->cost + 1);
    return p != q ? (p > q ? -1 : 1) : strcmp(x->name, y->name);
}
/* opens what is worth it. x: the files of this batch; left: what of the budget nothing has used yet, in ps for one core */
static void vap_open(VapJob *j, VapNode **x, uint64_t n, int64_t *left) {
    VapNode **now = (VapNode **)box_xmalloc((size_t)n * sizeof *now);
    memcpy(now, x, (size_t)n * sizeof *now);
    uint64_t wall = 0;
    for (int level = 0; n; level++) {
        VapOpenCtx c = {now, j};
        const uint64_t room = j->l.memory == VAC_NONE ? 64 : j->l.memory / (2 * VAC_OPENED);
        w5_map(n < 64 && room < (uint64_t)j->threads ? (int)(room ? room : 1) : j->threads, n, vap_try_open, &c);
        if (!level) {                                                 /* the budget: what xz needs, less what the bytes need as they are */
            uint64_t xz = 0, ours = 0;
            for (uint64_t k = 0; k < n; k++) {
                const uint64_t g = now[k]->guess, m = now[k]->n;
                xz += g > m - m / 40 ? m * VAG_T_XZ_STORED : m * VAG_T_XZ_RAW + g * VAG_T_XZ_PACKED;
                ours += m * VAG_T_SUM + (g > m - m / 40 ? m * VAG_T_COPY : m * VAG_T_LZMA_RAW + g * VAG_T_LZMA_PACKED);
            }
            uint64_t par = (j->total + (192ull << 20) - 1) / (192ull << 20);      /* xz unpacks blocks of 192 MiB side by side */
            if (par > j->cores) par = j->cores;
            if (!par) par = 1;
            const uint64_t may = xz / par * j->cores / 100 * VAG_WORK;
            uint64_t bytes = 1;
            for (uint64_t k = 0; k < n; k++) bytes += now[k]->n;
            wall = xz / par;
            if (j->total > bytes) wall = (uint64_t)((double)wall * ((double)j->total / (double)bytes));      /* of the whole archive */
            j->longest = wall / 100 * VAG_LONG;
            *left += (int64_t)may - (int64_t)ours;
            j->room = (int64_t)may;
            for (uint64_t k = 0; k < n; k++) j->room -= (int64_t)(now[k]->n * VAG_T_SUM);
        }
        /* the trials */
        VapNode **s = (VapNode **)box_xmalloc((size_t)n * sizeof *s);
        uint64_t ns = 0, nt = 0;
        for (uint64_t k = 0; k < n; k++) if (now[k]->nst) s[ns++] = now[k];
        if (ns) qsort(s, (size_t)ns, sizeof *s, vap_cmp_kind);
        VapTrial *t = (VapTrial *)box_xcalloc((size_t)(ns + 1) * sizeof *t);
        uint64_t *of = (uint64_t *)box_xmalloc((size_t)(ns + 1) * 8);
        for (uint64_t k = 0; k < ns; ) {
            uint64_t m = k + 1, sum = s[k]->n;
            if (s[k]->n < 262144) while (m < ns && s[m]->n < 262144 && !memcmp(s[m]->p, s[k]->p, 4) && sum + s[m]->n < (4u << 20)) sum += s[m++]->n;
            t[nt] = (VapTrial){.x = s + k, .n = m - k, .tell = v9_inner};
            for (; k < m; k++) of[k] = nt;
            nt++;
        }
        w5_map(j->threads, nt, vap_trial, t);
        for (uint64_t k = 0; k < ns; k++) {
            const VapTrial *q = &t[of[k]];
            VapNode *y = s[k];
            if (q->after + q->after / 50 >= q->before) continue;      /* less than 2 %: stays packed */
            const double share = (double)y->n / (double)(q->raw ? q->packed : 1);
            y->saved = (uint64_t)((double)(q->before - q->after) * share) + 1;
            y->cost = (uint64_t)((double)(q->packed * VAG_T_CHOICES + (q->raw + q->recipes) * VAG_T_LZMA_RAW + q->after * VAG_T_LZMA_PACKED) * share);
        }
        free(of); free(t);
        ns = 0;
        for (uint64_t k = 0; k < n; k++) if (now[k]->saved) s[ns++] = now[k];
        if (ns) qsort(s, (size_t)ns, sizeof *s, vap_cmp_worth);
        VapNode **next = NULL;
        uint64_t nn = 0, cap = 0;
        for (uint64_t k = 0; k < ns; k++) {
            VapNode *y = s[k];
            if ((int64_t)y->cost > *left) continue;
            *left -= (int64_t)y->cost;
            if (y->lep) {
                y->way = VAP_LEPTON; y->nkid = 1; y->kid = (VapNode **)box_xcalloc(sizeof *y->kid);
                y->kid[0] = vap_node(y->lep, y->nlep, y->lep, y->name, 99); y->kid[0]->shape = VAX_S_PACKED; y->lep = NULL;
                continue;
            }
            j->longest = wall / 100 * VAG_LONG_OPEN;
            y->way = VAP_OPEN; y->nkid = (uint32_t)(2 * y->nst); y->kid = (VapNode **)box_xcalloc((size_t)y->nkid * sizeof *y->kid);
            for (uint64_t z = 0; z < y->nst; z++) {
                VazStream *q = &y->st[z];
                VapNode *a = y->kid[2 * z] = vap_node(q->raw, q->nraw, q->raw, y->name, level + 1), *b = y->kid[2 * z + 1] = vap_node(q->recipe, q->nrecipe, q->recipe, y->name, 99);
                q->raw = NULL; q->recipe = NULL;
                b->shape = VAX_S_PACKED;
                VAC_PUSH(next, nn, cap, a);
                j->room -= (int64_t)(q->packed * VAG_T_CHOICES);
            }
        }
        free(s);
        for (uint64_t k = 0; k < n; k++) {                            /* what stays as it is */
            if (now[k]->way != VAP_OPEN) { vaz_free(now[k]->st, now[k]->nst); now[k]->st = NULL; now[k]->nst = 0; }
            free(now[k]->lep); now[k]->lep = NULL;
        }
        free(now); now = next; n = nn;
    }
    free(now);
}

/* ---- items: what is cut, sorted and packed */
typedef struct { VapItem **i; uint64_t n, cap; } VapItems;
static VapItem *vap_item(VapItems *l, const uint8_t *p, uint64_t n, uint8_t *own, const VapNode *x) {
    VapItem *i = (VapItem *)box_xcalloc(sizeof *i);
    i->p = p; i->n = n; i->own = own;
    if (x) { i->shape = x->shape; i->width = x->width; i->near_ = x->near_; i->far_ = x->far_; i->name = x->name; }
    i->order = l->n;
    VAC_PUSH(l->i, l->n, l->cap, i);
    return i;
}
static void vap_items(VapItems *l, VapNode *x) {
    if (x->way == VAP_PLAIN) { x->item = vap_item(l, x->p, x->n, NULL, x); return; }
    if (x->way == VAP_OPEN) {                                         /* what stands around the streams */
        uint8_t *t = (uint8_t *)box_xmalloc((size_t)x->n);
        uint64_t at = 0, n = 0;
        for (uint64_t k = 0; k <= x->nst; k++) {
            const uint64_t to = k < x->nst ? x->st[k].at : x->n;
            memcpy(t + n, x->p + at, (size_t)(to - at)); n += to - at;
            if (k < x->nst) at = to + x->st[k].packed;
        }
        x->item = vap_item(l, t, n, t, x);
        x->item->shape = VAX_S_OTHER; x->item->width = 0;
    }
    for (uint32_t k = 0; k < x->nkid; k++) vap_items(l, x->kid[k]);
}
static const char *vap_ending(const char *b) { const char *e = strrchr(b, '.'); return e ? e : ""; }
static int vap_cmp_item(const void *a, const void *b) {
    const VapItem *x = *(VapItem *const *)a, *y = *(VapItem *const *)b;
#define VAP_BY(f) if (x->f != y->f) return x->f < y->f ? -1 : 1
    if (!x->ref != !y->ref) return x->ref ? -1 : 1;
    VAP_BY(shape); VAP_BY(width); VAP_BY(near_); VAP_BY(far_);
#undef VAP_BY
    const char *p = x->name ? x->name : "", *q = y->name ? y->name : "", *u = vac_base(p), *v = vac_base(q);
    int c = strcmp(vap_ending(u), vap_ending(v));
    if (!c) c = strcmp(u, v);
    if (!c) c = strcmp(p, q);
    return c ? c : x->order < y->order ? -1 : x->order > y->order;
}
static void vap_loc(VapItem *i, VapLoc x) { VAC_PUSH(i->loc, i->nloc, i->caploc, x); }

/* lines with patterns: worth it when the columns pack smaller than the text */
typedef struct { VapNode **x;  V9Share *tell; } VapLinesCtx;
static void vap_try_lines(uint64_t k, void *ctx) {
    VapNode *x = ((const VapLinesCtx *)ctx)->x[k];
    V9Share *const own = v9_inner; v9_inner = ((const VapLinesCtx *)ctx)->tell;
    ValSplit s = {0};
    char e[200];
    if (val_split(x->p, x->n, &s, e, sizeof e)) { val_free(&s); v9_inner = own; return; }
    uint64_t sum = s.nrecipe;
    for (uint32_t q = 0; q < s.n; q++) sum += vap_lzma(s.s[q].p, s.s[q].n, 64, 16) + 24;
    if (s.n && sum + sum / 20 < vap_lzma(x->p, x->n, 64, 16)) {
        x->way = VAP_LINES; x->nkid = s.n; x->kid = (VapNode **)box_xcalloc((size_t)s.n * sizeof *x->kid);
        for (uint32_t q = 0; q < s.n; q++) {
            VapNode *y = x->kid[q] = vap_node(s.s[q].p, s.s[q].n, s.s[q].p, x->name, 99);
            s.s[q].p = NULL;
            y->shape = s.s[q].kind == VAL_WORDS || s.s[q].kind == VAL_TEXT || s.s[q].kind == VAL_PLAIN || s.s[q].kind == VAL_PATTERN ? VAX_S_TEXT : VAX_S_COLUMN;
        }
        x->recipe = (uint8_t *)box_xmalloc((size_t)s.nrecipe + 4); x->nrecipe = s.nrecipe + 4;
        vax_p32(x->recipe, s.n); memcpy(x->recipe + 4, s.recipe, (size_t)s.nrecipe);
    }
    val_free(&s);
    v9_inner = own;
}
static void vap_lines(VapJob *j, VapNode **x, uint64_t n, VapItems *l) {
    VapNode **s = NULL, **st = NULL;
    uint64_t ns = 0, cs = 0, m = 0, cap = 0;
    for (uint64_t k = 0; k < n; k++) VAC_PUSH(st, m, cap, x[k]);
    while (m) {
        VapNode *y = st[--m];
        for (uint32_t k = 0; k < y->nkid; k++) VAC_PUSH(st, m, cap, y->kid[k]);
        if (y->way == VAP_PLAIN && y->item && y->shape == VAX_S_TEXT && y->n >= 65536 && y->n <= VAC_PIECE && !y->item->used && !(y->in && y->in->rc)) VAC_PUSH(s, ns, cs, y);
    }
    VapLinesCtx c = {s, v9_inner};
    w5_map(j->threads, ns, vap_try_lines, &c);
    for (uint64_t k = 0; k < ns; k++) if (s[k]->way == VAP_LINES) {
        s[k]->item->n = 0; s[k]->item->nloc = 0; s[k]->item = NULL;
        for (uint32_t q = 0; q < s[k]->nkid; q++) { VapNode *y = s[k]->kid[q]; y->item = vap_item(l, y->p, y->n, NULL, y); y->item->used = 2; }
    }
    free(s); free(st);
}

/* ---- groups */
typedef struct { const VapItem *i; uint64_t off, len, at; } VapSpan;      /* at: in the group */
typedef struct { VapSpan *s; uint64_t ns, cap; uint32_t n; int shape; uint32_t width, near_, far_; VagPacked out, fast; int has_fast, stored, done;  V9Share tell; } VapGroup;      /* stored: of bytes that do not pack */
static uint8_t *vap_gather(const VapGroup *g) { uint8_t *p = (uint8_t *)box_xmalloc(g->n); for (uint64_t k = 0; k < g->ns; k++) memcpy(p + g->s[k].at, g->s[k].i->p + g->s[k].off, (size_t)g->s[k].len); return p; }
static void vap_pack_one(uint64_t k, void *ctx) { VapGroup *g = &((VapGroup *)ctx)[k]; if (g->done) return; g->done = 1; V9Share *const own = v9_inner; V9Share mine = g->tell; v9_inner = &mine; uint8_t *p = vap_gather(g); if (g->stored) { g->out = (VagPacked){.p = p, .n = g->n, .time = (uint64_t)g->n * VAG_T_COPY}; p = NULL; } else vag_pack(p, g->n, g->shape, g->width, g->near_, g->far_, &g->out); free(p); if (mine.p) v9_share_end(&mine); v9_inner = own; }
static void vap_pack_fast(uint64_t k, void *ctx) { VapGroup *g = &((VapGroup *)ctx)[k]; uint8_t *p = vap_gather(g); g->has_fast = g->out.prog.n && vag_pack_fast(p, g->n, &g->fast); free(p); }
static int vap_cmp_fast(const void *a, const void *b) {               /* seconds saved for each byte more: the most first */
    const VapGroup *x = *(VapGroup *const *)a, *y = *(VapGroup *const *)b;
    const double p = (double)(x->out.time - x->fast.time) / (double)(x->fast.n > x->out.n ? x->fast.n - x->out.n : 1), q = (double)(y->out.time - y->fast.time) / (double)(y->fast.n > y->out.n ? y->fast.n - y->out.n : 1);
    return p != q ? (p > q ? -1 : 1) : x < y ? -1 : x > y;
}
/* bytes that LZMA would make less than 1/2 % smaller, by how often each byte occurs (long repeats were found before): unpacking them is all cost and no gain, so they lie in groups of their own */
static int vap_hard(const uint8_t *p, uint64_t n) { return n >= 4096 && vag_bits(p, n, 1) + (184ull << 12) >= (n << 15) - (n << 15) / 200; }
/* the end of the stretch from `at` on whose blocks are all hard, or all not */
static uint64_t vap_stretch(const VapItem *i, uint64_t at, uint64_t end, int *hard) {
    enum { BLOCK = 65536 };
    *hard = 0;
    if (i->width || i->shape == VAX_S_TEXT) return end;
    for (uint64_t k = at; k < end; ) {
        const uint64_t m = end - k < 2 * BLOCK ? end - k : BLOCK;     /* no short rest */
        const int h = vap_hard(i->p + k, m);
        if (k == at) *hard = h; else if (h != *hard) return k;
        k += m;
    }
    return end;
}
/* bytes cut .. of group k become a new group at the end */
static void vap_split(VapGroup **all, uint64_t *ng, uint64_t *cap, uint64_t k, uint32_t cut) {
    VapGroup b = (*all)[k], *a = &(*all)[k];
    free(a->out.p);
    memset(&a->out, 0, sizeof a->out);
    b.out = a->out; b.s = NULL; b.ns = b.cap = 0; b.done = a->done = 0; b.n = a->n - cut;
    uint64_t m = 0;
    for (uint64_t q = 0; q < a->ns; q++) {
        VapSpan s = a->s[q];
        VapItem *i = (VapItem *)(uintptr_t)s.i;
        if (s.at + s.len <= cut) { a->s[m++] = s; continue; }
        uint64_t lo = 0, hi = i->nloc;                                /* its place in the item */
        while (lo < hi) { const uint64_t z = (lo + hi) / 2; if (i->loc[z].at < s.off) lo = z + 1; else hi = z; }
        if (s.at < cut) {                                             /* one that lies in both */
            const uint64_t in = cut - s.at;
            i->loc = (VapLoc *)vac_more(i->loc, i->nloc, &i->caploc, sizeof *i->loc);
            memmove(i->loc + lo + 1, i->loc + lo, (size_t)(i->nloc++ - lo) * sizeof *i->loc);
            i->loc[lo].len = in; lo++;
            i->loc[lo].at += in; i->loc[lo].len -= in;
            a->s[m++] = (VapSpan){i, s.off, in, s.at};
            s.off += in; s.len -= in; s.at = cut;
        }
        s.at -= cut;
        i->loc[lo].a = *ng; i->loc[lo].off = s.at;
        VAC_PUSH(b.s, b.ns, b.cap, s);
    }
    a->ns = m; a->n = cut;
    VAC_PUSH(*all, *ng, *cap, b);
}
static int vap_groups(VapJob *j, VapItems *l, char *err, size_t errlen) {
    if (l->n) qsort(l->i, (size_t)l->n, sizeof *l->i, vap_cmp_item);
    VapGroup *g = NULL;
    uint64_t ng = 0, cap = 0, open[2] = {VAC_NONE, VAC_NONE};         /* the group that is being filled: of bytes that pack, and of others */
    for (uint64_t k = 0; k < l->n; k++) {
        VapItem *i = l->i[k];
        if (i->ref || !i->n) continue;
        for (uint64_t q = 0; q < i->nloc; q++) {
            VapLoc *x = &i->loc[q];
            if (x->kind != VAX_P_GROUP) continue;
            const VapLoc all = *x;
            for (uint64_t done = 0; done < all.len; ) {
                int hard;
                const uint64_t rest = vap_stretch(i, all.at + done, all.at + all.len, &hard) - all.at - done;
                VapGroup *c = open[hard] != VAC_NONE ? &g[open[hard]] : NULL;
                int fresh = !c || c->n >= j->most || (rest <= j->most && rest > j->most - c->n && c->n >= j->most / 2);
                if (!fresh && !hard && (c->shape != i->shape || c->width != i->width || c->near_ != i->near_ || c->far_ != i->far_)) {      /* small rests of any kind lie together: a group costs 1 to 2 KB itself */
                    if (rest >= 262144 || c->n >= 262144) fresh = 1;
                    else { c->shape = VAX_S_OTHER; c->width = c->near_ = c->far_ = 0; }
                }
                if (fresh) { VAC_PUSH(g, ng, cap, ((VapGroup){.shape = i->shape, .width = i->width, .near_ = i->near_, .far_ = i->far_, .stored = hard})); open[hard] = ng - 1; c = &g[ng - 1]; }
                const uint64_t m = rest < j->most - c->n ? rest : j->most - c->n;
                VAC_PUSH(c->s, c->ns, c->cap, ((VapSpan){i, all.at + done, m, c->n}));
                VapLoc y = all;                                       /* one piece may lie in two groups */
                y.at = all.at + done; y.len = m; y.a = open[hard]; y.off = c->n;
                if (!done) i->loc[q] = y;
                else { i->loc = (VapLoc *)vac_more(i->loc, i->nloc, &i->caploc, sizeof *i->loc); q++; memmove(i->loc + q + 1, i->loc + q, (size_t)(i->nloc - q) * sizeof *i->loc); i->loc[q] = y; i->nloc++; }
                c->n += (uint32_t)m; done += m;
            }
        }
    }
    uint32_t most = 0;
    uint64_t need, time = 0;
    for (uint64_t k = 0; k < ng; k++) if (g[k].n > most) most = g[k].n;
    need = 14ull * most + (16u << 20);                                /* LZMA: the tree of places is 8 times the group */
    int threads = j->threads, rc = VU_OK;
    if (j->l.memory != VAC_NONE && need * (uint64_t)threads > j->l.memory) threads = (int)(j->l.memory / need);
    if (!threads) rc = vu_fail(err, errlen, VU_E_LIMIT, "packing needs %llu bytes of memory: more than the limit", VU_U(need));
    uint64_t sum = 0; V9Share *const own = v9_inner; v9_inner = NULL;
    for (uint64_t k = 0; k < ng; k++) sum += g[k].n;
    for (uint64_t k = 0; k < ng && own && own->p; k++) g[k].tell = (V9Share){own->p, (uint64_t)((double)own->all * VAP_T_PACK / VAP_T_OPEN * g[k].n / (double)sum), 0, (g[k].width ? 4ull : 2ull) * g[k].n};
    if (!rc) w5_map(threads, ng, vap_pack_one, g);
    for (uint64_t k = 0; k < ng; k++) memset(&g[k].tell, 0, sizeof g[k].tell);
    for (int turn = 0; turn < 4 && !rc; turn++) {                     /* those that take too long are cut into equal parts */
        const uint64_t had = ng, may = j->longest > VAG_SHORT ? j->longest : VAG_SHORT;
        for (uint64_t k = 0; k < had; k++) {
            if (g[k].out.time <= may + may / 8 || g[k].n < 131072) continue;
            const uint32_t w = g[k].width ? g[k].width : 1;
            uint64_t parts = (g[k].out.time + may - 1) / may;
            if (parts > g[k].n / 65536) parts = g[k].n / 65536;
            uint32_t each = (uint32_t)(g[k].n / parts);
            each -= each % w;
            uint64_t at = k;
            for (uint64_t q = 1; q < parts; q++) { vap_split(&g, &ng, &cap, at, each); at = ng - 1; }
        }
        if (ng == had) break;
        w5_map(threads, ng, vap_pack_one, g);
    }
    v9_inner = own; j->batch_groups = j->ngroup;
    if (!rc) {
        for (uint64_t k = 0; k < ng; k++) time += g[k].out.time;
        if ((int64_t)time > j->room) {                                /* over the budget: the groups that lose least by it are packed with zstd */
            VapGroup **s = (VapGroup **)box_xmalloc((size_t)(ng + 1) * sizeof *s);
            uint64_t m = 0;
            w5_map(j->threads, ng, vap_pack_fast, g);
            for (uint64_t k = 0; k < ng; k++) if (g[k].has_fast && g[k].fast.time < g[k].out.time) s[m++] = &g[k];
            if (m) qsort(s, (size_t)m, sizeof *s, vap_cmp_fast);
            for (uint64_t k = 0; k < m && (int64_t)time > j->room; k++) { VagPacked t = s[k]->out; time -= t.time - s[k]->fast.time; s[k]->out = s[k]->fast; s[k]->fast = t; }
            for (uint64_t k = 0; k < ng; k++) if (g[k].has_fast) free(g[k].fast.p);
            free(s);
        }
        for (uint64_t k = 0; k < ng; k++) {
            VaxGroup x;
            memset(&x, 0, sizeof x);
            x.id = VAC_NEW + j->ngroup; x.raw = g[k].n;
            j->bytes = (uint8_t **)vac_more(j->bytes, j->ngroup, &j->capbytes, sizeof *j->bytes);
            VAC_PUSH(j->group, j->ngroup, j->capgroup, x);
        }
    }
    for (uint64_t k = 0; k < ng; k++) {
        if (rc) { free(g[k].out.p); free(g[k].s); continue; }
        VaxGroup *x = &j->group[j->batch_groups + k];
        x->packed = g[k].out.n; x->crc = crc32_of(g[k].out.p, g[k].out.n);
        if (g[k].out.prog.n) { x->program = vap_hold(j, g[k].out.prog.p, g[k].out.prog.n); x->nprogram = g[k].out.prog.n; }
        j->bytes[j->batch_groups + k] = g[k].out.p; j->packed += x->packed;
        free(g[k].s);
    }
    free(g);
    return rc;
}

/* ---- equal files, and what is in the old version of a file */
static VapKnown *vap_slot(VapJob *j, uint64_t key, uint64_t size, const uint8_t sum[32], int olds, uint64_t *step) {      /* the step-th that could be it, NULL */
    if (!j->capknown) return NULL;
    uint64_t q = mix64(key ^ size) & (j->capknown - 1), hit = 0;
    for (; j->known[q].id || j->known[q].in; q = (q + 1) & (j->capknown - 1)) {
        VapKnown *k = &j->known[q];
        if (k->key == key && k->size == size && (olds ? !k->in : k->in && !memcmp(k->sum, sum, 32)) && hit++ == *step) { ++*step; return k; }
    }
    return NULL;
}
static void vap_know(VapJob *j, VapKnown x) {
    if (2 * j->nknown >= j->capknown) {
        VapKnown *old = j->known;
        const uint64_t n = j->capknown;
        j->capknown = n ? 2 * n : 1024; j->nknown = 0;
        j->known = (VapKnown *)box_xcalloc((size_t)j->capknown * sizeof *j->known);
        for (uint64_t k = 0; k < n; k++) if (old[k].id || old[k].in) vap_know(j, old[k]);
        free(old);
    }
    uint64_t q = mix64(x.key ^ x.size) & (j->capknown - 1);
    while (j->known[q].id || j->known[q].in) q = (q + 1) & (j->capknown - 1);
    j->known[q] = x; j->nknown++;
}
static uint8_t *vac_whole(Vac *a, const VaxContent *c, char *err, size_t errlen) {      /* all bytes of a content; NULL: err */
    VagIds w = {0};
    vag_need(vac_ix(a), c, 0, c->size, &w);
    uint8_t *p = NULL;
    if (!vag_load(a, &w, NULL, err, errlen)) {
        p = (uint8_t *)big_alloc((size_t)c->size + 1);
        if (!p) vu_fail(err, errlen, VU_E_LIMIT, "no memory for %llu bytes", VU_U(c->size));
        else if (vag_range(a, vac_ix(a), c, 0, c->size, p, a->threads, err, errlen)) { free(p); p = NULL; }
    }
    free(w.id);
    return p;
}
static uint32_t vac_steps(const VaxIndex *ix, const VaxContent *c) {
    uint32_t m = 0;
    for (uint32_t k = 0; c && k < c->nparts; k++) {
        const VaxPart *p = &ix->part[c->first + k];
        if (p->kind == VAX_P_GROUP || p->kind == VAX_P_ZEROS) continue;
        uint32_t s = vac_steps(ix, vax_content(ix, p->a));
        if (p->kind == VAX_P_CHOICES || p->kind == VAX_P_PATCH) { const uint32_t t = vac_steps(ix, vax_content(ix, p->b)); if (t > s) s = t; }
        if (s > m) m = s;
    }
    return m + 1;
}
static void vap_refs(VapJob *j, VapItems *l, uint64_t id) {
    const VaxIndex *ix = vac_ix(j->old);
    const VaxContent *c = vax_content(ix, id);
    if (!c || !c->size || c->size > VAC_PIECE || vac_steps(ix, c) > 4) return;
    for (uint64_t k = 0; k < l->n; k++) if (l->i[k]->ref == id) return;
    int open = 0;
    for (uint32_t k = 0; k < c->nparts; k++) { const VaxPart *p = &ix->part[c->first + k]; if (p->kind == VAX_P_JPEG || p->kind == VAX_P_LEPTON) return; if (p->kind == VAX_P_CHOICES || p->kind == VAX_P_DEFLATE) { open = 1; vap_refs(j, l, p->a); } }
    if (open) return;
    char e[200];
    uint8_t *p = vac_whole(j->old, c, e, sizeof e);                   /* damaged: then it is no help */
    if (p) vap_item(l, p, c->size, p, NULL)->ref = id;
}

/* cuts all items: afterwards each has its places. of: an item, as a number */
enum { VAP_ITEM = 100 };
static int vap_cut(VapJob *j, VapItems *l, char *err, size_t errlen) {
    if (l->n) qsort(l->i, (size_t)l->n, sizeof *l->i, vap_cmp_item);
    VacBytes *b = (VacBytes *)box_xmalloc((size_t)l->n * sizeof *b);
    for (uint64_t k = 0; k < l->n; k++) b[k] = (VacBytes){l->i[k]->p, l->i[k]->n};
    VadPiece *p = NULL;
    uint64_t n = 0;
    const int rc = vad_find(b, l->n, NULL, (uint32_t)j->threads, &p, &n, err, errlen);
    for (uint64_t k = 0; k < n && !rc; k++) {
        VapItem *i = l->i[p[k].in];
        if (i->ref) continue;
        if (p[k].of == VAC_NONE) { vap_loc(i, (VapLoc){0, p[k].off, p[k].len, VAX_P_GROUP, 0, 0}); continue; }
        VapItem *o = l->i[p[k].of];
        i->used |= 1; o->used |= 1;
        if (o->ref) vap_loc(i, (VapLoc){0, p[k].off, p[k].len, VAX_P_CONTENT, o->ref, o->refat + p[k].at});
        else vap_loc(i, (VapLoc){(uint64_t)(uintptr_t)o, p[k].off, p[k].len, VAP_ITEM, 0, p[k].at});
    }
    free(p); free(b);
    return rc;
}

/* ---- the result */
static void vap_part(VapJob *j, uint64_t first, VaxPart x) {          /* one more; joined with the one before when it goes on there */
    if (!x.len) return;
    if (j->npart > first) {
        VaxPart *p = &j->part[j->npart - 1];
        if (p->kind == x.kind && p->a == x.a && (x.kind == VAX_P_GROUP || x.kind == VAX_P_CONTENT) && p->off + p->len == x.off) { p->len += x.len; return; }
    }
    VAC_PUSH(j->part, j->npart, j->cappart, x);
}
static void vap_parts(VapJob *j, uint64_t first, const VapItem *i, uint64_t at, uint64_t len) {      /* bytes at .. of an item */
    uint64_t lo = 0, hi = i->nloc;
    while (lo < hi) { const uint64_t m = (lo + hi) / 2; if (i->loc[m].at + i->loc[m].len <= at) lo = m + 1; else hi = m; }
    for (; len; lo++) {
        const VapLoc *x = &i->loc[lo];
        const uint64_t in = at - x->at, n = len < x->len - in ? len : x->len - in;
        if (x->kind == VAP_ITEM) vap_parts(j, first, (const VapItem *)(uintptr_t)x->of, x->off + in, n);
        else vap_part(j, first, (VaxPart){x->kind, x->kind == VAX_P_GROUP ? VAC_NEW + j->batch_groups + x->a : x->a, 0, x->off + in, n});
        at += n; len -= n;
    }
}
static uint64_t vap_content(VapJob *j, uint64_t size, const uint8_t sum[32], int shape, uint64_t first, const uint8_t *sha) {
    VaxContent c;
    memset(&c, 0, sizeof c);
    c.id = VAC_NEW + j->ncontent; c.size = size; c.check = vac_first8(sum); c.shape = (uint32_t)shape; c.first = first; c.nparts = (uint32_t)(j->npart - first);
    if (sha) c.sha256 = vap_hold(j, sha, 32);
    VAC_PUSH(j->content, j->ncontent, j->capcontent, c);
    return c.id;
}
static uint64_t vap_emit(VapJob *j, VapNode *x, const uint8_t *sum, const uint8_t *sha) {      /* those inside first: they need smaller ids */
    uint8_t h[32];
    for (uint32_t k = 0; k < x->nkid; k++) x->kid[k]->id = vap_emit(j, x->kid[k], NULL, NULL);
    const uint64_t first = j->npart;
    if (x->way == VAP_PLAIN) vap_parts(j, first, x->item, 0, x->n);
    else if (x->way == VAP_LEPTON) vap_part(j, first, (VaxPart){VAX_P_LEPTON, x->kid[0]->id, 0, 0, x->n});
    else if (x->way == VAP_LINES) {
        const VaxRecipe r = {VAC_NEW + j->nrecipe, VAX_R_LINES, vap_hold(j, x->recipe, x->nrecipe), x->nrecipe};
        VAC_PUSH(j->recipe, j->nrecipe, j->caprecipe, r);
        vap_part(j, first, (VaxPart){VAX_P_COLUMNS, x->kid[0]->id, r.id, 0, x->n});
    } else {
        uint64_t at = 0, done = 0;
        for (uint64_t k = 0; k <= x->nst; k++) {
            const uint64_t to = k < x->nst ? x->st[k].at : x->n;
            vap_parts(j, first, x->item, done, to - at); done += to - at;
            if (k == x->nst) break;
            VAC_PUSH(j->part, j->npart, j->cappart, ((VaxPart){VAX_P_CHOICES, x->kid[2 * k]->id, x->kid[2 * k + 1]->id, 0, x->st[k].packed}));
            at = to + x->st[k].packed;
        }
    }
    if (!sum) { VacSum s; vac_sum_new(&s); vac_sum_add(&s, x->p, x->n); vac_sum_end(&s, h); sum = h; }
    return vap_content(j, x->n, sum, x->shape, first, sha);
}

/* ---- reading, and one batch */
static int vap_stat(int fd, V9Stat *st, int64_t *ns) {
    if (v9_fstat(fd, st)) return -1;
#if defined(__APPLE__)
    *ns = (int64_t)st->st_mtimespec.tv_sec * 1000000000 + st->st_mtimespec.tv_nsec;
#elif defined(_WIN32)
    *ns = st->st_mtime_ns;
#else
    *ns = (int64_t)st->st_mtim.tv_sec * 1000000000 + st->st_mtim.tv_nsec;
#endif
    return 0;
}
#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif
static int vap_file_open(const char *path, V9Stat *st, int64_t *ns, char *why, size_t whylen) {      /* -> fd, or a VU_E_ code */
    const int fd = sys_open(path, O_RDONLY | O_BINARY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0);
    if (fd < 0) return vu_fail(why, whylen, sys_classify(errno), "%s", sys_strerror(errno));
    if (vap_stat(fd, st, ns)) { const int e = errno; v9_close_fd(fd); return vu_fail(why, whylen, sys_classify(e), "%s", sys_strerror(e)); }
    if (!V9_ISREG(st->st_mode)) { v9_close_fd(fd); return vu_fail(why, whylen, VU_E_UNSUPPORTED, "this is no file any more"); }
    return fd;
}
static int64_t vap_fill(int fd, uint8_t *p, uint64_t n) {             /* -> bytes read: less at the end of the file; < 0: errno */
    uint64_t at = 0;
    while (at < n) {
        const int64_t m = v9_read(fd, p + at, n - at > 1u << 30 ? 1u << 30 : (size_t)(n - at));
        if (m < 0) { if (errno == EINTR) continue; return -1; }
        if (!m) break;
        at += (uint64_t)m;
    }
    return (int64_t)at;
}
typedef struct { VapIn *in; VapNode *x; uint8_t sum[32], sha[32]; int want_sha;  V9Part *tell; } VapLoad;
static void vap_load(uint64_t k, void *ctx) {
    VapLoad *l = &((VapLoad *)ctx)[k];
    VapIn *in = l->in;
    char why[300] = "";
    if (in->rc) return;
    if (in->from) {
        uint8_t *p = NULL;
        uint64_t n = 0;
        int rc = VU_E_CONFLICT;
        for (int turn = 0; turn < 2 && rc == VU_E_CONFLICT; turn++) { /* changed meanwhile: once more */
            V9Stat a, b;
            int64_t s, t;
            const int fd = vap_file_open(in->from, &a, &s, why, sizeof why);
            if (fd < 0) { rc = fd; break; }
            n = (uint64_t)a.st_size;
            free(p); p = NULL;
            if (n > VAC_PIECE) rc = vu_fail(why, sizeof why, VU_E_CONFLICT, "it grew while the folder was read");
            else {
                p = (uint8_t *)box_xmalloc((size_t)n + 1);
                const int64_t m = vap_fill(fd, p, n + 1);
                if (m < 0) rc = vu_fail(why, sizeof why, sys_classify(errno), "%s", sys_strerror(errno));
                else rc = (uint64_t)m == n && !vap_stat(fd, &b, &t) && a.st_size == b.st_size && s == t ? VU_OK : vu_fail(why, sizeof why, VU_E_CONFLICT, "it was changed each time it was read");
            }
            v9_close_fd(fd);
        }
        if (rc) { free(p); in->rc = rc; in->why = vac_dup(why); return; }
        l->x = vap_node(p, n, p, in->name, 0); in->n = n;
    } else if (!in->src) l->x = vap_node(in->data ? in->data : (const uint8_t *)"", in->n, NULL, in->name, 0);
    VacSum s;
    vac_sum_new(&s); vac_sum_add(&s, l->x->p, l->x->n); vac_sum_end(&s, l->sum);
    if (l->want_sha) v9_sha256(l->x->p, l->x->n, l->sha);
    l->x->in = in; v9_part_add(l->tell, in->n * VAP_T_LOAD);
}
static int vap_from_src(void *who, uint64_t k, const uint8_t *p, uint64_t n, uint64_t at, int last, int rc, const char *why) {      /* contents of another archive */
    VapLoad *l = ((VapLoad **)who)[k];
    if (rc) { if (!l->in->rc) { l->in->rc = rc; l->in->why = vac_dup(why); } return 0; }
    if (!l->x) { uint8_t *t = (uint8_t *)big_alloc((size_t)l->in->n + 1); if (!t) { l->in->rc = VU_E_LIMIT; l->in->why = vac_dup("no memory"); return 0; } l->x = vap_node(NULL, l->in->n, t, l->in->name, 0); l->x->p = t; }
    memcpy(l->x->own + at, p, (size_t)n);
    (void)last;
    return 0;
}
static int vap_load_all(VapJob *j, VapLoad *l, uint64_t n, char *err, size_t errlen) {
    Vac *src = NULL;
    uint64_t m = 0;
    int rc = VU_OK;
    const VaxContent **c = (const VaxContent **)box_xmalloc((size_t)(n + 1) * sizeof *c);
    VapLoad **of = (VapLoad **)box_xmalloc((size_t)(n + 1) * sizeof *of);
    for (uint64_t k = 0; k < n; k++) { l[k].tell = &j->tell; l[k].want_sha = (j->flags & VAC_SHA256) != 0; if (l[k].in->src) { src = l[k].in->src; c[m] = vax_content(vac_ix(src), l[k].in->src_id); of[m++] = &l[k]; } }
    if (m) rc = vag_each(src, c, m, vap_from_src, of, NULL, NULL, err, errlen);
    free(c); free(of);
    if (!rc) w5_map(j->threads, n, vap_load, l);
    return rc;
}
/* files of up to VAC_PIECE bytes each, or one piece of a larger one (big: its parts so far) */
typedef struct { VaxPart *part; uint64_t n, cap; uint64_t at; int64_t moved; } VapBig;      /* at: where the next piece begins; moved: how far its bytes stand behind those of the older content */
/* one piece of a larger file: the stretch of the older content where its bytes will be, if they moved by less than VAC_MOVED since the piece before */
#define VAC_MOVED (16ull << 20)
static void vap_ref_near(VapJob *j, VapItems *l, uint64_t id, int64_t at, uint64_t n) {
    const VaxIndex *ix = vac_ix(j->old);
    const VaxContent *c = vax_content(ix, id);
    if (!c || !c->size || vac_steps(ix, c) > 4) return;
    for (uint32_t k = 0; k < c->nparts; k++) { const int kind = ix->part[c->first + k].kind; if (kind != VAX_P_GROUP && kind != VAX_P_ZEROS && kind != VAX_P_CONTENT) return; }
    const uint64_t lo = at > (int64_t)VAC_MOVED ? (uint64_t)at - VAC_MOVED : 0;
    if (lo >= c->size) return;
    const int64_t end = at + (int64_t)(n + VAC_MOVED);
    if (end <= (int64_t)lo) return;
    const uint64_t m = ((uint64_t)end < c->size ? (uint64_t)end : c->size) - lo;
    VagIds w = {0};
    char e[200];
    uint8_t *p = NULL;
    vag_need(ix, c, lo, m, &w);
    if (!vag_load(j->old, &w, NULL, e, sizeof e) && (p = (uint8_t *)big_alloc((size_t)m + 1)) && vag_range(j->old, ix, c, lo, m, p, j->old->threads, e, sizeof e)) { free(p); p = NULL; }      /* damaged: then it is no help */
    free(w.id);
    if (p) { VapItem *i = vap_item(l, p, m, p, NULL); i->ref = id; i->refat = lo; }
}
static int vap_pack_nodes(VapJob *j, VapNode **x, uint64_t n, VapItems *l, char *err, size_t errlen) {
    int64_t left = 0; uint64_t bytes = 0;
    for (uint64_t k = 0; k < n; k++) bytes += x[k]->n;
    V9Share look = {&j->tell, bytes * VAP_T_OPEN, 0, bytes * 4}, *const own = v9_inner;      /* the trials: about so much is packed for them */
    v9_inner = j->tell.w ? &look : NULL;
    vap_open(j, x, n, &left);
    for (uint64_t k = 0; k < n; k++) vap_items(l, x[k]);
    int rc = vap_cut(j, l, err, errlen);
    if (rc) { v9_inner = own; return rc; }
    vap_lines(j, x, n, l);
    if (v9_inner) v9_share_end(&look);
    for (uint64_t k = 0; k < l->n; k++) if (l->i[k]->used == 2 && l->i[k]->n && !l->i[k]->nloc) vap_loc(l->i[k], (VapLoc){0, 0, l->i[k]->n, VAX_P_GROUP, 0, 0});
    rc = vap_groups(j, l, err, errlen);
    v9_inner = own;
    return rc;
}
static void vap_items_free(VapItems *l) { for (uint64_t k = 0; k < l->n; k++) { free(l->i[k]->own); free(l->i[k]->loc); free(l->i[k]); } free(l->i); memset(l, 0, sizeof *l); }
static int vap_batch(VapJob *j, VapIn *in, uint64_t n, char *err, size_t errlen) {
    VapLoad *l = (VapLoad *)box_xcalloc((size_t)n * sizeof *l);
    for (uint64_t k = 0; k < n; k++) l[k].in = &in[k];
    VapNode **x = (VapNode **)box_xmalloc((size_t)n * sizeof *x);
    const VapIn **same = (const VapIn **)box_xcalloc((size_t)n * sizeof *same);
    VapItems it = {0};
    uint64_t m = 0;
    int rc = vap_load_all(j, l, n, err, errlen);
    for (uint64_t k = 0; k < n && !rc; k++) {                         /* equal ones once */
        if (in[k].rc) continue;
        const uint64_t key = vac_first8(l[k].sum);
        uint64_t step = 0;
        VapKnown *q = vap_slot(j, key, in[k].n, l[k].sum, 0, &step);
        if (q) { same[k] = q->in; continue; }
        for (step = 0; j->old && (q = vap_slot(j, key, in[k].n, l[k].sum, 1, &step)); ) {      /* in the archive only 8 bytes of the hash are kept: the bytes decide */
            char e[200];
            uint8_t *t = vac_whole(j->old, vax_content(vac_ix(j->old), q->id), e, sizeof e);
            const int eq = t && !memcmp(t, l[k].x->p, (size_t)in[k].n);
            free(t);
            if (eq) { in[k].content = q->id; break; }
        }
        VapKnown w = {key, in[k].n, {0}, 0, &in[k]};
        memcpy(w.sum, l[k].sum, 32);
        vap_know(j, w);
        if (!in[k].content) x[m++] = l[k].x;
    }
    if (!rc) {
        if (j->old) for (uint64_t k = 0; k < m; k++) if (x[k]->in->old) vap_refs(j, &it, x[k]->in->old);
        rc = vap_pack_nodes(j, x, m, &it, err, errlen);
    }
    for (uint64_t k = 0; k < n && !rc; k++) if (!in[k].rc && !in[k].content && !same[k]) in[k].content = vap_emit(j, l[k].x, l[k].sum, l[k].want_sha ? l[k].sha : NULL);
    for (uint64_t k = 0; k < n && !rc; k++) if (same[k]) in[k].content = same[k]->content;
    for (uint64_t k = 0; k < n; k++) vap_node_free(l[k].x);
    vap_items_free(&it); free(l); free(x); free(same);
    return rc;
}
/* after each batch: the caller may write what is there and free the bytes */
typedef int (*VapFlush)(void *who, VapJob *j, char *err, size_t errlen);
static int vap_piece(VapJob *j, VapIn *in, uint8_t *p, uint64_t n, VapBig *big, char *err, size_t errlen) {      /* takes p */
    VapItems it = {0};
    VapNode *x = vap_node(p, n, p, in->name, 0);
    const uint64_t was = j->flags;
    j->flags |= VAC_NO_OPEN;                                          /* streams would be cut in the middle */
    if (j->old && in->old) vap_ref_near(j, &it, in->old, (int64_t)big->at - big->moved, n);
    int rc = vap_pack_nodes(j, &x, 1, &it, err, errlen);
    j->flags = was;
    if (!rc) {
        const uint64_t first = j->npart;
        if (x->way == VAP_PLAIN) vap_parts(j, first, x->item, 0, n);
        else { x->id = vap_emit(j, x, NULL, NULL); VAC_PUSH(big->part, big->n, big->cap, ((VaxPart){VAX_P_CONTENT, x->id, 0, 0, n})); }
        if (x->way == VAP_PLAIN) { for (uint64_t k = first; k < j->npart; k++) VAC_PUSH(big->part, big->n, big->cap, j->part[k]); j->npart = first; }
    }
    if (!rc && x->item) for (uint64_t k = x->item->nloc; k--;) if (x->item->loc[k].kind == VAX_P_CONTENT && x->item->loc[k].a == in->old) { big->moved = (int64_t)(big->at + x->item->loc[k].at) - (int64_t)x->item->loc[k].off; break; }
    big->at += n;
    vap_node_free(x); vap_items_free(&it);
    return rc;
}
typedef struct { VapJob *j; VapIn *in; VapBig *big; VacSum sum; VapFlush flush; void *who; uint8_t *p; uint64_t n; int rc; char *err; size_t errlen; } VapPieces;
static int vap_pieces_put(VapPieces *z, const uint8_t *p, uint64_t n, int last) {      /* collects VAC_PIECE bytes, then packs them */
    while (n || last) {
        if (!z->p) z->p = (uint8_t *)big_alloc(VAC_PIECE);
        if (!z->p) return z->rc = vu_fail(z->err, z->errlen, VU_E_LIMIT, "no memory for a piece of a large file");
        const uint64_t m = n < VAC_PIECE - z->n ? n : VAC_PIECE - z->n;
        if (m) memcpy(z->p + z->n, p, (size_t)m);
        z->n += m; p += m; n -= m;
        if (z->n < VAC_PIECE && !(last && !n)) return VU_OK;
        if (!z->n) return VU_OK;
        z->rc = vap_piece(z->j, z->in, z->p, z->n, z->big, z->err, z->errlen);
        z->p = NULL; z->n = 0;
        if (!z->rc && z->flush) z->rc = z->flush(z->who, z->j, z->err, z->errlen);
        if (z->rc) return z->rc;
        if (!n) return VU_OK;
    }
    return VU_OK;
}
static int vap_big_src(void *who, uint64_t k, const uint8_t *p, uint64_t n, uint64_t at, int last, int rc, const char *why) {
    VapPieces *z = (VapPieces *)who;
    (void)k; (void)at;
    if (rc) { z->in->rc = rc; z->in->why = vac_dup(why); return 0; }
    vac_sum_add(&z->sum, p, n);
    return vap_pieces_put(z, p, n, last) != VU_OK;
}
static int vap_big(VapJob *j, VapIn *in, VapFlush flush, void *who, char *err, size_t errlen) {      /* larger than VAC_PIECE */
    VapBig big = {0};
    VapPieces z = {.j = j, .in = in, .big = &big, .flush = flush, .who = who, .err = err, .errlen = errlen};
    char why[300] = "";
    vac_sum_new(&z.sum);
    if (in->src) {
        const VaxContent *c = vax_content(vac_ix(in->src), in->src_id);
        const int rc = vag_each(in->src, &c, 1, vap_big_src, &z, NULL, NULL, why, sizeof why);
        if (rc && !z.rc) { z.rc = rc; vu_fail(err, errlen, rc, "%s", why); }
    } else if (in->from) {
        V9Stat a, b;
        int64_t s, t;
        const int fd = vap_file_open(in->from, &a, &s, why, sizeof why);
        if (fd < 0) { in->rc = fd; in->why = vac_dup(why); }
        else {
            uint8_t *p = (uint8_t *)box_xmalloc(8u << 20);
            uint64_t sum = 0;
            int64_t m = 1;
            in->n = (uint64_t)a.st_size;
            while (!z.rc && m > 0 && sum <= in->n) { m = vap_fill(fd, p, 8u << 20); if (m > 0) { sum += (uint64_t)m; vac_sum_add(&z.sum, p, (uint64_t)m); vap_pieces_put(&z, p, (uint64_t)m, 0); } if (!z.rc && j->o->go && j->o->go(j->o->who, sum < in->n ? sum : in->n, j->total)) z.rc = vu_fail(err, errlen, VU_E_OTHER, "stopped by the caller"); }
            if (m < 0) { in->rc = sys_classify(errno); in->why = vac_dup(sys_strerror(errno)); }
            else if (!z.rc && (sum != in->n || vap_stat(fd, &b, &t) || a.st_size != b.st_size || s != t)) { in->rc = VU_E_CONFLICT; in->why = vac_dup("it was changed while it was read"); }
            else if (!z.rc) vap_pieces_put(&z, NULL, 0, 1);
            free(p); v9_close_fd(fd);
        }
    } else { vac_sum_add(&z.sum, in->data, in->n); vap_pieces_put(&z, in->data, in->n, 1); }
    if (!z.rc && !in->rc) {
        uint8_t h[32];
        const uint64_t first = j->npart;
        vac_sum_end(&z.sum, h);
        for (uint64_t k = 0; k < big.n; k++) vap_part(j, first, big.part[k]);
        in->content = vap_content(j, in->n, h, VAX_S_OTHER, first, NULL);
    }
    free(big.part); free(z.p);
    return z.rc;
}
static int vap_run(VapJob *j, VapIn *in, uint64_t n, VapFlush flush, void *who, char *err, size_t errlen) {
    int rc = VU_OK;
    uint64_t done = 0;
    if (j->old) {                                                     /* not those that no file needs: cleaning may take them away before this is written. What this transaction made stays */
        const VaxIndex *ix = vac_ix(j->old), *base = &j->old->ix;
        uint8_t *live = vac_live(base, NULL);
        for (uint64_t k = 0, b = 0; k < ix->ncontent; k++) {
            while (b < base->ncontent && base->content[b].id < ix->content[k].id) b++;
            if (b < base->ncontent && base->content[b].id == ix->content[k].id && !live[b]) continue;
            vap_know(j, (VapKnown){ix->content[k].check, ix->content[k].size, {0}, ix->content[k].id, NULL});
        }
        free(live);
    }
    v9_part_begin(&j->tell, "packing", j->total * (VAP_T_LOAD + VAP_T_OPEN + VAP_T_PACK));
    for (uint64_t k = 0; k < n && !rc; ) {
        uint64_t m = k + 1, sum = in[k].n;
        if (in[k].n > VAC_PIECE) rc = vap_big(j, &in[k], flush, who, err, errlen);
        else {
            while (m < n && in[m].n <= VAC_PIECE && sum + in[m].n <= VAC_BATCH) sum += in[m++].n;
            rc = vap_batch(j, in + k, m - k, err, errlen);
            if (!rc && flush) rc = flush(who, j, err, errlen);
        }
        k = m; done += sum; v9_part_to(&j->tell, done * (VAP_T_LOAD + VAP_T_OPEN + VAP_T_PACK));
        if (!rc && j->o->go && j->o->go(j->o->who, done, j->total)) rc = vu_fail(err, errlen, VU_E_OTHER, "stopped by the caller");
    }
    v9_part_end(&j->tell);
    return rc;
}
static void vap_in_free(VapIn *in, uint64_t n) { for (uint64_t k = 0; k < n; k++) free(in[k].why); free(in); }

/* ================================================================ 4. changing */

typedef struct {                                                      /* a name that comes. The strings are its own */
    char *path; int kind; uint32_t mode; int64_t mtime, uid, gid;
    char *target; uint8_t *xattr; uint64_t nxattr;
    uint64_t content;                                                 /* its id, perhaps from VAC_NEW on */
    int only_if; uint64_t was;
    char *disk; uint64_t size, dev, ino, links;                       /* where it is read from */
    uint64_t in;                                                      /* its VapIn, VAC_NONE */
    int out;                                                          /* it is left out */
} VaoEnt;
typedef struct { VaoEnt *e; uint64_t n, cap; } VaoEnts;
enum { VAO_PUT = 1, VAO_MOVE, VAO_REMOVE };
struct VaoOp { int kind; VaoEnts put; VapJob job; char **path; uint64_t npath; uint64_t c0, g0, r0; };      /* path: MOVE: from, to; REMOVE: all. c0 ..: what the first new ids became */

static void vao_ents_free(VaoEnts *l) { for (uint64_t k = 0; k < l->n; k++) { VaoEnt *e = &l->e[k]; free(e->path); free(e->target); free(e->xattr); free(e->disk); } free(l->e); memset(l, 0, sizeof *l); }
static void vao_free(VaoOp *op) {
    if (!op) return;
    vao_ents_free(&op->put); vap_free(&op->job);
    for (uint64_t k = 0; k < op->npath; k++) free(op->path[k]);
    free(op->path); free(op);
}
static const uint8_t *vao_bytes(const Vac *a, uint64_t group) {
    for (uint64_t k = 0; a->in && k < a->nop; k++) { const VaoOp *o = a->op[k]; if (o->job.ngroup && group >= o->g0 && group - o->g0 < o->job.ngroup) return o->job.bytes[group - o->g0]; }
    return NULL;
}
static int64_t vac_now(void) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec; }

static int vac_path_ok(const char *path, char *err, size_t errlen) {  /* one that may come into the archive */
    if (!path || !*path || strlen(path) > VAC_PATH_MOST) return vu_fail(err, errlen, VU_E_ARG, "a path inside the archive is needed, of at most %u bytes", VAC_PATH_MOST);
    for (const char *p = path; ; ) {
        const char *q = strchr(p, '/');
        const uint64_t n = q ? (uint64_t)(q - p) : strlen(p);
        if (!vax_name_ok(p, n)) return vu_fail(err, errlen, VU_E_ARG, "'%s' cannot be a path in an archive: no '/' in front or at the end, no '.' and '..', names of at most %u bytes", path, VAC_NAME_MOST);
        if (!q) return VU_OK;
        p = q + 1;
    }
}

/* ---- a change in the making */
typedef struct {
    VaxChange c;
    uint64_t capfolder, capfile, capnofolder, capnofile;
    uint64_t *nofolder; VaxFile *nofile;
    VacMap dir, slot, file;                                           /* path -> id of the folder; -> its place in c.add.folder; -> place in c.add.file */
    char **text; uint64_t ntext, captext;
    uint8_t *mark;                                                    /* a byte for each file of the index: it goes, or gets other bytes */
    const Vac *of;                                                    /* whose operation it is, NULL: of a new archive */
    int gone;                                                         /* an old content that the packed bytes need is not there any more */
} VaoMake;
static void vao_make_free(VaoMake *m) {
    free(m->c.add.folder); free(m->c.add.file); free(m->c.add.content); free(m->c.add.part); free(m->c.add.group); free(m->c.add.recipe);
    free((void *)(uintptr_t)m->c.bytes); free(m->nofolder); free(m->nofile); free(m->mark);
    vac_map_free(&m->dir); vac_map_free(&m->slot); vac_map_free(&m->file);
    for (uint64_t k = 0; k < m->ntext; k++) free(m->text[k]);
    free(m->text);
}
static char *vao_text(VaoMake *m, char *t) { VAC_PUSH(m->text, m->ntext, m->captext, t); return t; }      /* takes t */
static const char *vao_dup(VaoMake *m, const char *p) { return p ? vao_text(m, vac_dup(p)) : NULL; }
static void vao_file(VaoMake *m, const char *path, VaxFile f) {       /* the last one with a name counts */
    const uint64_t *at = vac_map_get(&m->file, path);
    if (at) { m->c.add.file[*at] = f; return; }
    vac_map_put(&m->file, path, m->c.add.nfile);
    VAC_PUSH(m->c.add.file, m->c.add.nfile, m->capfile, f);
}
/* the folder path, made with those above it when it is not there */
static int vao_dir(VaoMake *m, const VaxIndex *v, const char *path, uint64_t *id, char *err, size_t errlen) {
    if (!*path) { *id = 1; return VU_OK; }
    const uint64_t *have = vac_map_get(&m->dir, path);
    if (have) { *id = *have; return VU_OK; }
    uint64_t file;
    int rc = vac_map_get(&m->file, path) ? VU_OK : vax_path(v, path, id, &file, err, errlen);
    if (!rc && (vac_map_get(&m->file, path) || file != VAC_NONE)) return vu_fail(err, errlen, VU_E_EXISTS, "'%s' is a file, so nothing can be put into it", path);
    if (rc && rc != VU_E_NOTFOUND) return rc;
    if (rc) {
        char *up = vac_dupn(path, (uint64_t)(vac_base(path) - path));
        if (*up) up[strlen(up) - 1] = 0;
        uint64_t parent;
        rc = vao_dir(m, v, up, &parent, err, errlen);
        free(up);
        if (rc) return rc;
        *id = v->next.folder + m->c.add.nfolder;                      /* only new ones come in here before the first old one: see vao_put */
        vac_map_put(&m->slot, path, m->c.add.nfolder);
        VAC_PUSH(m->c.add.folder, m->c.add.nfolder, m->capfolder, ((VaxFolder){*id, parent, vao_dup(m, vac_base(path)), 0755, vac_now()}));
    }
    vac_map_put(&m->dir, path, *id);
    if (err && errlen) err[0] = 0;
    return VU_OK;
}
/* hard links to files that go or are replaced: the first of them becomes the file, the others point to it */
static void vao_links(VaoMake *m, const VaxIndex *v) {
    VacMap first = {0};
    char **path = NULL;
    uint64_t n = 0, cap = 0;
    for (uint64_t k = 0; m->mark && k < v->nfile; k++) {
        const VaxFile *f = &v->file[k];
        if (f->kind != VAC_HARDLINK || m->mark[k]) continue;
        uint64_t in, at;
        char e[100];
        if (vax_path(v, f->target, &in, &at, e, sizeof e) || at == VAC_NONE || !m->mark[at]) continue;
        char *own = vax_path_of(v, f->folder, f->name);
        VaxFile y = *f;
        const uint64_t *q = vac_map_get(&first, f->target);
        if (q) y.target = vao_dup(m, path[*q]);
        else { vac_map_put(&first, f->target, n); VAC_PUSH(path, n, cap, vac_dup(own)); y.kind = VAC_FILE; y.target = NULL; }
        vao_file(m, own, y);
        free(own);
    }
    for (uint64_t k = 0; k < n; k++) free(path[k]);
    free(path); vac_map_free(&first);
}

/* what an earlier operation of the same transaction made has no fixed id: others may be faster, and then all operations are done again, with other ids. So it is kept as VAO_REF + (number of the
 * operation << 32) + (number of the content in it) */
#define VAO_REF (1ull << 60)
static uint64_t vao_ref(const Vac *a, uint64_t id) {
    if (id < a->ix.next.content || id >= VAO_REF) return id;
    for (uint64_t k = 0; k < a->nop; k++) if (a->op[k]->kind == VAO_PUT && id >= a->op[k]->c0 && id - a->op[k]->c0 < a->op[k]->job.ncontent) return VAO_REF + (k << 32) + (id - a->op[k]->c0);
    return id;
}
static uint64_t vao_old(const Vac *a, uint64_t id) { return !a || id < VAO_REF || id >= VAC_NEW ? id : a->op[(id - VAO_REF) >> 32]->c0 + (uint32_t)id; }
static void vao_refs(const Vac *a, VaoOp *op) {                       /* before it is done for the first time */
    if (op->kind != VAO_PUT || !a->nop) return;
    for (uint64_t k = 0; k < op->put.n; k++) { VaoEnt *e = &op->put.e[k]; if (e->content < VAC_NEW) e->content = vao_ref(a, e->content); if (e->only_if) e->was = vao_ref(a, e->was); }
    for (uint64_t k = 0; k < op->job.npart; k++) { VaxPart *p = &op->job.part[k]; if (p->kind == VAX_P_CONTENT && p->a < VAC_NEW) p->a = vao_ref(a, p->a); }
}

/* contents, parts, groups and recipes of a job, from the numbers c, g and r on, with ids behind those of v */
static int vao_packed(VaoMake *m, const VaxIndex *v, const VapJob *j, uint64_t c, uint64_t g, uint64_t r, char *err, size_t errlen) {
    VaxIndex *a = &m->c.add;
    const uint64_t cb = v->next.content - c, gb = v->next.group - g, rb = v->next.recipe - r;
#define VAO_ID(x, base) ((x) >= VAC_NEW ? (x) - VAC_NEW + (base) : (x))
    a->content = (VaxContent *)box_xmalloc((size_t)(j->ncontent - c) * sizeof *a->content);
    a->group = (VaxGroup *)box_xmalloc((size_t)(j->ngroup - g) * sizeof *a->group);
    a->recipe = (VaxRecipe *)box_xmalloc((size_t)(j->nrecipe - r) * sizeof *a->recipe);
    const uint8_t **bytes = (const uint8_t **)box_xmalloc((size_t)(j->ngroup - g) * sizeof *bytes);
    m->c.bytes = bytes;
    for (uint64_t k = g; k < j->ngroup; k++) { a->group[a->ngroup] = j->group[k]; a->group[a->ngroup].id = k + gb; bytes[a->ngroup++] = j->bytes[k]; }
    for (uint64_t k = r; k < j->nrecipe; k++) { a->recipe[a->nrecipe] = j->recipe[k]; a->recipe[a->nrecipe++].id = k + rb; }
    uint64_t cap = 0;
    for (uint64_t k = c; k < j->ncontent; k++) {
        VaxContent x = j->content[k];
        const uint64_t from = x.first, n = x.nparts;
        x.id = k + cb; x.first = a->npart;
        for (uint64_t q = from; q < from + n; q++) {
            VaxPart p = j->part[q];
            if (p.kind == VAX_P_GROUP) p.a = VAO_ID(p.a, gb);
            else if (p.kind != VAX_P_ZEROS) { p.a = VAO_ID(vao_old(m->of, p.a), cb); p.b = p.kind == VAX_P_COLUMNS || p.kind == VAX_P_DEFLATE ? VAO_ID(p.b, rb) : p.kind == VAX_P_CHOICES ? VAO_ID(p.b, cb) : p.b; }
            if (p.kind == VAX_P_CONTENT && j->part[q].a < VAC_NEW) {  /* of an old content: its own places in the groups where it has some, so that nothing depends on it */
                const VaxContent *o = vax_content(v, p.a);
                if (!o || o->size < p.off + p.len) { m->gone = 1; return vu_fail(err, errlen, VU_E_CONFLICT, "an old version that was used for packing is gone"); }
                uint64_t at = 0, done = 0;
                for (uint32_t z = 0; z < o->nparts && done < p.len; z++) {
                    const VaxPart *w = &v->part[o->first + z];
                    const uint64_t lo = p.off + done, in = lo - at;
                    if (at + w->len > lo) {
                        const uint64_t len = w->len - in < p.len - done ? w->len - in : p.len - done;
                        VaxPart y = {VAX_P_CONTENT, p.a, 0, lo, len};
                        if (w->kind == VAX_P_GROUP || w->kind == VAX_P_CONTENT) { y = *w; y.off += in; y.len = len; }
                        else if (w->kind == VAX_P_ZEROS) { y = *w; y.len = len; }
                        VAC_PUSH(a->part, a->npart, cap, y);
                        done += len;
                    }
                    at += w->len;
                }
            } else VAC_PUSH(a->part, a->npart, cap, p);
        }
        x.nparts = (uint32_t)(a->npart - x.first);
        a->content[a->ncontent++] = x;
    }
    return VU_OK;
}

/* ---- the three operations, as a change of the index v */
static int vao_put(const VaoOp *op, const VaxIndex *v, VaoMake *m, char *err, size_t errlen) {
    int rc = vao_packed(m, v, &op->job, 0, 0, 0, err, errlen);
    m->mark = (uint8_t *)box_xcalloc((size_t)v->nfile + 1);
    for (int turn = 0; turn < 2 && !rc; turn++) for (uint64_t k = 0; k < op->put.n && !rc; k++) {      /* names first; then the rights of folders that were there already */
        const VaoEnt *e = &op->put.e[k];
        if (e->out) continue;
        uint64_t id, file = VAC_NONE;
        if (e->kind == VAC_FOLDER) {
            if (!turn) { rc = vao_dir(m, v, e->path, &id, err, errlen); continue; }
            const uint64_t *at = vac_map_get(&m->slot, e->path);
            id = *vac_map_get(&m->dir, e->path);
            if (at) { m->c.add.folder[*at].mode = e->mode; m->c.add.folder[*at].mtime = e->mtime; }
            else if (id != 1) {
                VaxFolder f = *vax_folder(v, id);
                f.mode = e->mode; f.mtime = e->mtime;
                vac_map_put(&m->slot, e->path, m->c.add.nfolder);
                VAC_PUSH(m->c.add.folder, m->c.add.nfolder, m->capfolder, f);
            }
            continue;
        }
        if (turn) continue;
        char *up = vac_dupn(e->path, (uint64_t)(vac_base(e->path) - e->path));
        if (*up) up[strlen(up) - 1] = 0;
        rc = vao_dir(m, v, up, &id, err, errlen);
        free(up);
        if (rc) break;
        uint64_t in = 0;
        if (vac_map_get(&m->dir, e->path) || (!vax_path(v, e->path, &in, &file, err, errlen) && file == VAC_NONE)) { rc = vu_fail(err, errlen, VU_E_EXISTS, "'%s' is a folder, so no file can take its place", e->path); break; }
        err[0] = 0;
        const uint64_t was = file == VAC_NONE ? 0 : v->file[file].content;
        if (e->only_if && was != vao_old(m->of, e->was)) { rc = vu_fail(err, errlen, VU_E_CONFLICT, "'%s' was changed meanwhile", e->path); break; }
        if (file != VAC_NONE) m->mark[file] = 1;
        VaxFile f;
        memset(&f, 0, sizeof f);
        f.folder = id; f.name = vac_base(e->path); f.kind = e->kind; f.mode = e->mode; f.mtime = e->mtime; f.uid = e->uid; f.gid = e->gid; f.xattr = e->xattr; f.nxattr = e->nxattr; f.target = e->target;
        f.content = e->kind == VAC_SYMLINK ? 0 : VAO_ID(vao_old(m->of, e->content), v->next.content);
        if (e->content && e->content < VAC_NEW && f.content && !vax_content(v, f.content)) { m->gone = 1; rc = vu_fail(err, errlen, VU_E_CONFLICT, "an old version that was used for packing is gone"); break; }
        vao_file(m, e->path, f);
    }
    if (!rc) vao_links(m, v);
    return rc;
}
static int vao_remove(const VaoOp *op, const VaxIndex *v, VaoMake *m, char *err, size_t errlen) {
    uint8_t *dead = (uint8_t *)box_xcalloc((size_t)v->nfolder + 1);   /* 1: goes, 2: stays, 0: not known yet */
    m->mark = (uint8_t *)box_xcalloc((size_t)v->nfile + 1);
    int rc = VU_OK;
    dead[0] = 2;
    for (uint64_t k = 0; k < op->npath && !rc; k++) {
        uint64_t folder, file;
        if ((rc = vax_path(v, op->path[k], &folder, &file, err, errlen))) break;
        if (file != VAC_NONE) m->mark[file] = 1;
        else if (folder == 1) rc = vu_fail(err, errlen, VU_E_ARG, "the root of an archive cannot be removed or moved");
        else dead[vax_folder(v, folder) - v->folder] = 1;
    }
    uint64_t way[VAC_DEPTH_MOST + 2];
    for (uint64_t k = 0; k < v->nfolder && !rc; k++) {
        uint64_t at = k;
        uint32_t n = 0;
        while (!dead[at]) { way[n++] = at; at = (uint64_t)(vax_folder(v, v->folder[at].parent) - v->folder); }
        while (n) dead[way[--n]] = dead[at];
    }
    for (uint64_t k = 0; k < v->nfolder && !rc; k++) if (dead[k] == 1) VAC_PUSH(m->nofolder, m->c.nno_folder, m->capnofolder, v->folder[k].id);
    uint64_t last = 0;
    int gone = 0;
    for (uint64_t k = 0; k < v->nfile && !rc; k++) {                  /* sorted by folder */
        if (v->file[k].folder != last) { last = v->file[k].folder; gone = dead[vax_folder(v, last) - v->folder] == 1; }
        if (gone) m->mark[k] = 1;
        if (m->mark[k]) VAC_PUSH(m->nofile, m->c.nno_file, m->capnofile, v->file[k]);
    }
    m->c.no_folder = m->nofolder; m->c.no_file = m->nofile;
    free(dead);
    if (!rc) vao_links(m, v);
    return rc;
}
static int vao_move(const VaoOp *op, const VaxIndex *v, VaoMake *m, char *err, size_t errlen) {
    const char *from = op->path[0], *to = op->path[1];
    const size_t n = strlen(from);
    uint64_t folder, file, id, a, b;
    int rc = vax_path(v, from, &folder, &file, err, errlen);
    if (rc) return rc;
    if (file == VAC_NONE && folder == 1) return vu_fail(err, errlen, VU_E_ARG, "the root of an archive cannot be removed or moved");
    if (!vax_path(v, to, &a, &b, err, errlen)) return vu_fail(err, errlen, VU_E_EXISTS, "'%s' is there already", to);
    if (file == VAC_NONE && !strncmp(to, from, n) && to[n] == '/') return vu_fail(err, errlen, VU_E_ARG, "a folder cannot be moved into itself");
    char *up = vac_dupn(to, (uint64_t)(vac_base(to) - to));
    if (*up) up[strlen(up) - 1] = 0;
    rc = vao_dir(m, v, up, &id, err, errlen);
    free(up);
    if (rc) return rc;
    if (file == VAC_NONE) {
        VaxFolder f = *vax_folder(v, folder);
        f.parent = id; f.name = vac_base(to);
        VAC_PUSH(m->c.add.folder, m->c.add.nfolder, m->capfolder, f);
    } else {
        VaxFile f = v->file[file];
        VAC_PUSH(m->nofile, m->c.nno_file, m->capnofile, f);
        m->c.no_file = m->nofile;
        f.folder = id; f.name = vac_base(to);
        vao_file(m, to, f);
    }
    for (uint64_t k = 0; k < v->nfile; k++) {                         /* hard links name their file by its path */
        VaxFile f = v->file[k];
        if (f.kind != VAC_HARDLINK || strncmp(f.target, from, n) || (f.target[n] && (f.target[n] != '/' || file != VAC_NONE))) continue;
        char *t = (char *)box_xmalloc(strlen(to) + strlen(f.target + n) + 1);
        strcpy(t, to); strcat(t, f.target + n);
        f.target = vao_text(m, t);
        char *own = vax_path_of(v, f.folder, f.name);
        if (file == k) { free(own); continue; }
        vao_file(m, own, f);
        free(own);
    }
    return VU_OK;
}

static int vac_step(VaxIndex *v, const VaxChange *c, char *err, size_t errlen) {      /* the change in memory; an error leaves v as it was */
    static const VacLimits none = {VAC_NONE, VAC_NONE, VAC_NONE, VAC_NONE};
    VaxIndex t;
    VaxGone g;
    memset(&t, 0, sizeof t); memset(&g, 0, sizeof g);
    int rc = vax_then(v, c, &g, &t, err, errlen);
    if (!rc && (rc = vax_check(&t, &none, err, errlen)) == VU_E_CORRUPT) rc = VU_E_ARG;
    vax_gone_free(&g);
    if (rc) { vax_free(&t); return rc; }
    vax_arrays_free(v);
    VaxIndex moved = t;
    moved.hold = v->hold;
    vax_hold_move(&moved, &t);
    *v = moved;
    return VU_OK;
}
static int vao_apply(Vac *a, VaoOp *op, char *err, size_t errlen) {   /* to a->view */
    VaoMake m;
    memset(&m, 0, sizeof m);
    m.of = a;
    op->c0 = a->view.next.content; op->g0 = a->view.next.group; op->r0 = a->view.next.recipe;
    int rc = op->kind == VAO_PUT ? vao_put(op, &a->view, &m, err, errlen) : op->kind == VAO_MOVE ? vao_move(op, &a->view, &m, err, errlen) : vao_remove(op, &a->view, &m, err, errlen);
    if (!rc) rc = vac_step(&a->view, &m.c, err, errlen);
    vao_make_free(&m);
    return rc;
}

/* ---- the difference between two states */
static int vao_same_file(const VaxFile *x, const VaxFile *y) {
    return x->kind == y->kind && x->content == y->content && x->mode == y->mode && x->mtime == y->mtime && x->uid == y->uid && x->gid == y->gid && !x->target == !y->target && (!x->target || !strcmp(x->target, y->target))
        && !x->xattr == !y->xattr && x->nxattr == y->nxattr && (!x->xattr || !memcmp(x->xattr, y->xattr, (size_t)x->nxattr));
}
static int vao_same_content(const VaxIndex *a, const VaxContent *x, const VaxIndex *b, const VaxContent *y) {
    if (x->size != y->size || x->check != y->check || x->shape != y->shape || x->nparts != y->nparts) return 0;
    for (uint32_t k = 0; k < x->nparts; k++) { const VaxPart *p = &a->part[x->first + k], *q = &b->part[y->first + k]; if (p->kind != q->kind || p->a != q->a || p->b != q->b || p->off != q->off || p->len != q->len) return 0; }
    return 1;
}
typedef struct { VaxChange c; uint64_t *id[5]; uint64_t capid[5]; VaxFile *nofile; const uint8_t **bytes; } VaoDiff;
static void vao_diff_free(VaoDiff *d) { for (int k = 0; k < 5; k++) free(d->id[k]); free(d->nofile); free((void *)(uintptr_t)d->bytes); free(d->c.add.folder); free(d->c.add.file); free(d->c.add.content); free(d->c.add.group); free(d->c.add.recipe); free(d->c.add.dict); }
static void vao_diff(const Vac *a, const VaxIndex *x, const VaxIndex *y, VaoDiff *d) {
    memset(d, 0, sizeof *d);
#define VAO_DIFF(T, f, nf, which, nno, no, same) do { \
        d->c.add.f = (T *)box_xmalloc((size_t)(y->nf + 1) * sizeof(T)); \
        for (uint64_t p = 0, q = 0; p < x->nf || q < y->nf; ) { \
            if (q == y->nf || (p < x->nf && x->f[p].id < y->f[q].id)) { VAC_PUSH(d->id[which], d->c.nno, d->capid[which], x->f[p].id); p++; } \
            else if (p == x->nf || y->f[q].id < x->f[p].id) d->c.add.f[d->c.add.nf++] = y->f[q++]; \
            else { if (!(same)) d->c.add.f[d->c.add.nf++] = y->f[q]; p++; q++; } \
        } \
        d->c.no = d->id[which]; } while (0)
    VAO_DIFF(VaxFolder, folder, nfolder, 0, nno_folder, no_folder, x->folder[p].parent == y->folder[q].parent && x->folder[p].mode == y->folder[q].mode && x->folder[p].mtime == y->folder[q].mtime && !strcmp(x->folder[p].name, y->folder[q].name));
    VAO_DIFF(VaxContent, content, ncontent, 1, nno_content, no_content, vao_same_content(x, &x->content[p], y, &y->content[q]));
    VAO_DIFF(VaxGroup, group, ngroup, 2, nno_group, no_group, 1);
    VAO_DIFF(VaxRecipe, recipe, nrecipe, 3, nno_recipe, no_recipe, 1);
    VAO_DIFF(VaxDict, dict, ndict, 4, nno_dict, no_dict, 1);
    d->c.add.file = (VaxFile *)box_xmalloc((size_t)(y->nfile + 1) * sizeof(VaxFile));
    d->nofile = (VaxFile *)box_xmalloc((size_t)(x->nfile + 1) * sizeof(VaxFile));
    for (uint64_t p = 0, q = 0; p < x->nfile || q < y->nfile; ) {
        const int c = q == y->nfile ? -1 : p == x->nfile ? 1 : vax_cmp_file(&x->file[p], &y->file[q]);
        if (c < 0) d->nofile[d->c.nno_file++] = x->file[p++];
        else if (c > 0) d->c.add.file[d->c.add.nfile++] = y->file[q++];
        else { if (!vao_same_file(&x->file[p], &y->file[q])) d->c.add.file[d->c.add.nfile++] = y->file[q]; p++; q++; }
    }
    d->c.no_file = d->nofile;
    d->c.add.part = y->part; d->c.add.npart = y->npart; d->c.add.next = y->next;
    d->bytes = (const uint8_t **)box_xmalloc((size_t)(d->c.add.ngroup + 1) * sizeof *d->bytes);
    for (uint64_t k = 0; k < d->c.add.ngroup; k++) d->bytes[k] = vao_bytes(a, d->c.add.group[k].id);
    d->c.bytes = d->bytes;
#undef VAO_DIFF
}

/* ---- transactions */
static void vac_unsure(Vac *a) {                                      /* unpacked groups whose ids are not given yet */
    uint64_t m = 0;
    for (uint64_t k = 0; k < a->nraw; k++) if (a->raw[k].id >= a->ix.next.group) free(a->raw[k].p); else a->raw[m++] = a->raw[k];
    a->nraw = m;
}
static int vao_view(Vac *a, char *err, size_t errlen) {               /* the state of the file and all operations on it */
    static const VaxChange none;
    vac_unsure(a);
    vax_free(&a->view);
    VaxGone g;
    memset(&g, 0, sizeof g);
    int rc = vax_then(&a->ix, &none, &g, &a->view, err, errlen);
    vax_gone_free(&g);
    for (uint64_t k = 0; k < a->nop && !rc; k++) rc = vao_apply(a, a->op[k], err, errlen);
    return rc;
}
static void vac_let(Vac *a);
static void vao_end(Vac *a) {
    if (a->tied) { a->tied = 0; vac_let(a); }
    a->in = 0;
    vac_unsure(a);
    vax_free(&a->view);
    for (uint64_t k = 0; k < a->nop; k++) vao_free(a->op[k]);
    a->nop = 0;
}
static void vac_newest(Vac *a) { free(a->lost); a->lost = NULL; a->nlost = a->followed = 0; }
/* THE STATE OF A HANDLE. The file goes on while a handle keeps its index: others change it, and cleaning moves bytes to other groups. So every call that reads groups holds the state of the
 * file while it works (vac_hold .. vac_let): nothing it names is taken away. When that state is newer than the index, the contents are followed to where they stand now: cleaning keeps their
 * ids. What was removed and cleaned away is lost for the old index, and says so. An open transaction holds its state until the commit */
static int vac_follow(Vac *a, char *err, size_t errlen) {
    VaxIndex now, *x = &a->ix;
    memset(&now, 0, sizeof now);
    int rc = vax_load(a->d, VAX_ALL, &a->o.limits, &now, err, errlen);
    if (rc) return rc;
    VaxPart *part = NULL;
    uint64_t n = 0, cap = 0;
    for (uint64_t k = 0; k < x->ncontent; k++) {
        VaxContent *c = &x->content[k];
        const VaxContent *y = vax_content(&now, c->id);
        const int there = y && y->size == c->size && y->check == c->check;
        const VaxPart *from = there ? &now.part[y->first] : &x->part[c->first];
        const uint32_t m = there ? y->nparts : c->nparts;
        c->first = n; c->nparts = m;
        for (uint32_t q = 0; q < m; q++) VAC_PUSH(part, n, cap, from[q]);
    }
    if (!part) part = (VaxPart *)box_xmalloc(sizeof *part);
    VaxGroup *g = (VaxGroup *)box_xmalloc((size_t)(x->ngroup + now.ngroup + 1) * sizeof *g);
    uint64_t *lost = (uint64_t *)box_xmalloc((size_t)(x->ngroup + 1) * 8), nl = 0, ng = 0;
    for (uint64_t p = 0, q = 0; p < x->ngroup || q < now.ngroup; ) {  /* both are sorted by id */
        if (q == now.ngroup || (p < x->ngroup && x->group[p].id < now.group[q].id)) { lost[nl++] = x->group[p].id; g[ng++] = x->group[p++]; }
        else { if (p < x->ngroup && x->group[p].id == now.group[q].id) p++; g[ng++] = now.group[q++]; }
    }
    free(x->part); free(x->group); free(a->lost);
    x->part = part; x->npart = n; x->group = g; x->ngroup = ng;
    a->lost = lost; a->nlost = nl; a->followed = now.change;
    VaxHold *h = (VaxHold *)now.hold;                                 /* the programs of the groups stand there; the order of the names is that of another index */
    if (h) { free(h->by_name); h->by_name = NULL; }
    vax_hold_move(x, &now);
    vax_free(&now);
    return VU_OK;
}
static int vac_reload(Vac *a, char *err, size_t errlen) {             /* the newest state. 1: another one than before */
    VaxHead h;
    int rc = vax_use(a->d, err, errlen);
    if (!rc) rc = vax_head(a->d, &h, err, errlen);
    if (rc) return rc;
    if (h.change == a->ix.change) return 0;
    VaxIndex t;
    memset(&t, 0, sizeof t);
    if ((rc = vax_load(a->d, VAX_ALL, &a->o.limits, &t, err, errlen))) return rc;
    vac_unsure(a);                                                    /* before the ids of others are known: they may be the same */
    vax_free(&a->ix);
    a->ix = t;
    vac_newest(a);
    return 1;
}
static void vac_let(Vac *a) { if (!--a->held && a->d->in) vdb_rollback(a->d, NULL, NULL, 0); }
static int vao_rebase(Vac *a, int mine, char *err, size_t errlen);
static void vao_end(Vac *a);
/* pointers into the index are good from here on. fresh: the newest state, 1: another one than before. An error holds nothing */
static int vac_hold(Vac *a, int fresh, char *err, size_t errlen) {
    if (a->held++) return 0;
    VaxHead h;
    int rc = vax_use(a->d, err, errlen);
    if (!rc) rc = vdb_begin(a->d, 0, err, errlen);
    if (!rc) rc = vax_head(a->d, &h, err, errlen);
    if (!rc && h.change != a->ix.change) {
        if (a->in) { if ((rc = vao_rebase(a, 1, err, errlen))) vao_end(a); }      /* its commit found the file busy, and others were faster since */
        else if (fresh) rc = vac_reload(a, err, errlen);
        else if (h.change != a->followed) rc = vac_follow(a, err, errlen);
    }
    if (rc < 0) vac_let(a);
    return rc;
}
static uint64_t vao_what(const VaxIndex *ix, const char *path) {      /* what stands there: a number that differs when it is something else */
    uint64_t folder, file;
    char e[100];
    if (vax_path(ix, path, &folder, &file, e, sizeof e)) return 0;
    return file == VAC_NONE ? mix64(folder) | 1 : mix64(ix->file[file].content * 4 + (uint64_t)ix->file[file].kind) & ~1ull;
}
static void vai_wake(Vac *a);
/* somebody was faster: the operations once more, on top of that. mine: the caller opened the transaction, so changes of others to the same paths are a conflict */
static int vao_rebase(Vac *a, int mine, char *err, size_t errlen) {
    VaxIndex old = a->ix, now;
    memset(&now, 0, sizeof now);
    int rc = vax_load(a->d, VAX_ALL, &a->o.limits, &now, err, errlen);
    if (rc) return rc;
    const char *hit = NULL;
    for (uint64_t k = 0; mine && !hit && k < a->nop; k++) {
        const VaoOp *o = a->op[k];
        for (uint64_t q = 0; !hit && q < o->npath; q++) if (vao_what(&old, o->path[q]) != vao_what(&now, o->path[q])) hit = o->path[q];
        for (uint64_t q = 0; !hit && q < o->put.n; q++) if (o->put.e[q].kind != VAC_FOLDER && vao_what(&old, o->put.e[q].path) != vao_what(&now, o->put.e[q].path)) hit = o->put.e[q].path;
    }
    if (hit) rc = vu_fail(err, errlen, VU_E_CONFLICT, "somebody else changed '%s' meanwhile: nothing was done, begin again", hit);
    vax_free(&a->view);                                               /* its texts lie in the old one */
    vac_unsure(a);                                                    /* as long as a->ix is the old one: the ids of others may be the same */
    vax_free(&old);
    a->ix = now;
    vac_newest(a);
    return rc ? rc : vao_view(a, err, errlen);
}
static int vao_commit(Vac *a, int mine, char *err, size_t errlen) {
    int rc = VU_E_CONFLICT;
    if (a->tied) { a->tied = 0; vac_let(a); }                         /* all that is needed of the old state is in memory */
    for (int turn = 0; turn < VAC_TRIES; turn++) {
        VaoDiff d;
        vao_diff(a, &a->ix, &a->view, &d);
        rc = vax_commit(a->d, &a->ix, &d.c, err, errlen);
        vao_diff_free(&d);
        if (rc != VU_E_CONFLICT) break;
        if ((rc = vao_rebase(a, mine, err, errlen))) return rc;
        rc = VU_E_CONFLICT;
    }
    return rc;
}
/* need: VCOL_MAY_* for an entry, asked before anything is packed */
static int vac_allows(const Vac *a, uint32_t need, char *err, size_t errlen) { return need && may_go(a->d->file, need | MAY_ENTRY, err, errlen) ? VU_E_PERM : VU_OK; }
static int vac_may(Vac *a, char *err, size_t errlen) {
    if (!a) return vu_fail(err, errlen, VU_E_ARG, "no archive is open");
    return a->o.flags & VAC_WRITE ? VU_OK : vu_fail(err, errlen, VU_E_PERM, "the archive was opened for reading");
}
int vac_begin(Vac *a, char *err, size_t errlen) {
    VU_ERR;
    int rc = vac_may(a, err, errlen);
    if (rc) return rc;
    if (a->in) return vu_fail(err, errlen, VU_E_ARG, "a transaction is open already");
    if ((rc = vac_hold(a, 1, err, errlen)) < 0) return rc;
    a->tied = 1;
    if ((rc = vao_view(a, err, errlen))) { vao_end(a); return rc; }
    a->in = 1;
    return VU_OK;
}
int vac_rollback(Vac *a, char *err, size_t errlen) {
    VU_ERR;
    if (!a) return vu_fail(err, errlen, VU_E_ARG, "no archive is open");
    if (a->in) vao_end(a);
    for (uint64_t k = 0; k < a->nmv; k++) free(a->mv[k]);
    a->nmv = 0;
    return VU_OK;
}
static int vac_purge(Vac *a, VacReport *report, char *err, size_t errlen);
/* what purge_now cannot take away: the bytes of a removed or replaced file that another file has too. Moving is none of it: then as many files have them as before */
static void vao_shared(const VaxIndex *was, const VaxIndex *now, VacReport *r) {
    uint32_t *n = (uint32_t *)box_xcalloc(((size_t)was->ncontent + 1) * sizeof *n), *m = (uint32_t *)box_xcalloc(((size_t)was->ncontent + 1) * sizeof *m);
    uint64_t *by = (uint64_t *)box_xcalloc(((size_t)was->ncontent + 1) * 8);
    for (uint64_t k = 0; k < was->nfile; k++) if (was->file[k].content) n[vax_content(was, was->file[k].content) - was->content]++;
    for (uint64_t k = 0; k < now->nfile; k++) {
        const VaxContent *c = now->file[k].content ? vax_content(was, now->file[k].content) : NULL;
        if (c) { m[c - was->content]++; by[c - was->content] = k; }
    }
    for (uint64_t k = 0; k < was->nfile; k++) {
        const VaxFile *f = &was->file[k];
        if (!f->content) continue;
        const uint64_t c = (uint64_t)(vax_content(was, f->content) - was->content), q = vax_file_in(now, f->folder, f->name, strlen(f->name));
        if (!m[c] || m[c] >= n[c] || (q != VAC_NONE && now->file[q].content == f->content)) continue;
        char *path = vax_path_of(was, f->folder, f->name), *other = vax_path_of(now, now->file[by[c]].folder, now->file[by[c]].name);
        vac_note(r, path, VU_E_CONFLICT, "the bytes stay in the archive: '%s' has the same", other);
        free(path); free(other);
    }
    free(n); free(m); free(by);
}
static void nt_moved(Vdb *d, const char *file, char *const *mv, uint64_t n);
static void vac_moved(Vac *a, int done) { if (done && a->nmv) nt_moved(a->d, a->file, a->mv, a->nmv); for (uint64_t k = 0; k < a->nmv; k++) free(a->mv[k]); a->nmv = 0; }
static int vac_commit_as(Vac *a, int mine, VacReport *report, char *err, size_t errlen) {
    VacReport same = {0};
    int old = 0, some = a->nop > 0;
    for (uint64_t k = 0; k < a->nop; k++) old |= a->op[k]->kind == VAO_REMOVE;
    for (uint64_t k = 0; !old && k < a->ix.nfile; k++) { const VaxFile *f = &a->ix.file[k]; const uint64_t q = vax_file_in(&a->view, f->folder, f->name, strlen(f->name)); old = q == VAC_NONE || a->view.file[q].content != f->content; }      /* a replaced one leaves bytes too */
    if (old && a->o.purge_now && report) vao_shared(&a->ix, &a->view, &same);
    const int rc = some ? vao_commit(a, mine, err, errlen) : VU_OK;
    for (uint64_t k = 0; !rc && k < same.n; k++) vac_note(report, same.note[k].path, same.note[k].code, "%s", same.note[k].text);
    vac_report_free(&same);
    if (rc == VU_E_BUSY && mine) return rc;                           /* it stays open */
    vao_end(a);
    if (rc) return rc;
    a->wrote |= some; a->old |= old;
    if (old && a->o.purge_now) return vac_purge(a, report, err, errlen);
    if (old) vai_wake(a);
    return VU_OK;
}
int vac_commit(Vac *a, VacReport *report, char *err, size_t errlen) {
    VU_ERR;
    int rc = vac_may(a, err, errlen);
    if (rc) return rc;
    if (!a->in) return vu_fail(err, errlen, VU_E_ARG, "no transaction is open");
    rc = vac_commit_as(a, 1, report, err, errlen); if (!a->in) vac_moved(a, !rc);
    return rc;
}
static int vao_prove(Vac *a, const VaoOp *op, char *err, size_t errlen);
/* one operation, in the open transaction or in one of its own. Takes op */
static int vao_do(Vac *a, VaoOp *op, int *gone, VacReport *report, char *err, size_t errlen) {
    const int own = !a->in;
    char why[300] = "";
    int rc = own ? vac_begin(a, err, errlen) : VU_OK;
    if (rc) { vao_free(op); return rc; }
    vao_refs(a, op);
    VAC_PUSH(a->op, a->nop, a->capop, op);
    rc = vao_apply(a, op, err, errlen);
    if (rc) { a->nop--; vao_free(op); }
    else if ((rc = vao_prove(a, op, err, errlen))) { a->nop--; vao_free(op); if (!own && vao_view(a, why, sizeof why)) vao_end(a); }
    if (gone) *gone = rc == VU_E_CONFLICT && strstr(err, "old version") != NULL;
    if (!own) return rc;
    if (rc) { vao_end(a); return rc; }
    rc = vac_commit_as(a, 0, report, err, errlen);
    if (gone) *gone = rc == VU_E_CONFLICT && strstr(err, "old version") != NULL;
    return rc;
}
/* the new contents are put together from the packed bytes, and compared with the hash of what was read */
typedef struct { int rc; char why[300]; } VaoProof;
static int vao_prove_one(void *who, uint64_t k, const uint8_t *p, uint64_t n, uint64_t at, int last, int rc, const char *why) {
    VaoProof *f = (VaoProof *)who;
    (void)k; (void)p; (void)n; (void)at; (void)last;
    int none = 0;
    if (rc && __atomic_compare_exchange_n(&f->rc, &none, rc, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) snprintf(f->why, sizeof f->why, "%s", why);
    return rc != 0;
}
static int vao_prove(Vac *a, const VaoOp *op, char *err, size_t errlen) {
    if (!op->job.ncontent) return VU_OK;
    const int held = vac_hold(a, 0, err, errlen);
    if (held < 0) return held;
    VaoProof f = {0};
    const VaxContent **c = (const VaxContent **)box_xmalloc((size_t)op->job.ncontent * sizeof *c);
    uint8_t *seen = (uint8_t *)box_xcalloc((size_t)op->job.ncontent);
    uint64_t n = 0;
    for (uint64_t k = 0; k < op->put.n; k++) {
        const VaoEnt *e = &op->put.e[k];
        if (e->out || e->kind != VAC_FILE || e->content < VAC_NEW || seen[e->content - VAC_NEW]) continue;
        seen[e->content - VAC_NEW] = 1;
        c[n++] = vax_content(&a->view, e->content - VAC_NEW + op->c0);
    }
    free(seen);
    const int rc = vag_each(a, c, n, vao_prove_one, &f, NULL, NULL, err, errlen);
    vac_let(a);
    free(c);
    return f.rc ? vu_fail(err, errlen, VU_E_OTHER, "what was packed did not give the same bytes again, so nothing was changed: %s", f.why) : rc;
}

/* ---- what is on the disk */
static int vak_lstat(const char *path, V9Stat *st) {
#ifdef _WIN32
    return v9_stat(path, st);
#else
    return lstat(path, st);
#endif
}
static int64_t vak_mtime(const V9Stat *st) {
#if defined(__APPLE__)
    return (int64_t)st->st_mtimespec.tv_sec * 1000000000 + st->st_mtimespec.tv_nsec;
#elif defined(_WIN32)
    return st->st_mtime_ns;
#else
    return (int64_t)st->st_mtim.tv_sec * 1000000000 + st->st_mtim.tv_nsec;
#endif
}
static void vak_xattr(VaoEnt *e, VacReport *r) {                      /* name with its zero, u32 length, bytes; sorted by name */
#if defined(__linux__)
    const ssize_t n = llistxattr(e->disk, NULL, 0);
    if (n <= 0) return;
    char *names = (char *)box_xmalloc((size_t)n + 1), **l = NULL;
    uint64_t m = 0, cap = 0;
    const ssize_t got = llistxattr(e->disk, names, (size_t)n);
    names[got > 0 ? got : 0] = 0;
    for (ssize_t k = 0; k < got; k += (ssize_t)strlen(names + k) + 1) VAC_PUSH(l, m, cap, names + k);
    if (m) qsort(l, (size_t)m, sizeof *l, sys_cmp_name);
    WJBuf b = {0};
    for (uint64_t k = 0; k < m; k++) {
        const ssize_t z = lgetxattr(e->disk, l[k], NULL, 0);
        if (z < 0) { vac_note(r, e->path, VU_E_PERM, "attribute %s: %s", l[k], strerror(errno)); continue; }
        uint8_t *v = (uint8_t *)box_xmalloc((size_t)z + 1), len[4];
        const ssize_t y = lgetxattr(e->disk, l[k], v, (size_t)z);
        if (y == z) { vax_p32(len, (uint32_t)z); wjb_put(&b, l[k], strlen(l[k]) + 1); wjb_put(&b, len, 4); wjb_put(&b, v, (uint64_t)z); }
        free(v);
    }
    free(l); free(names);
    if (b.n) { e->xattr = (uint8_t *)vac_dupn((const char *)b.p, b.n); e->nxattr = b.n; }
    free(b.p);
#else
    (void)e; (void)r;
#endif
}
/* path: in the archive, "": the root. top: the name was given by the caller */
static int vak_walk(VaoEnts *l, const char *disk, const char *path, uint64_t flags, const char *skip, int top, uint32_t depth, VacReport *r, char *err, size_t errlen) {
    V9Stat st;
    if (vak_lstat(disk, &st)) {
        const int e = errno;
        if (top) return vu_fail(err, errlen, sys_classify(e), "%s: %s", disk, sys_strerror(e));
        vac_note(r, path, sys_classify(e), "%s", sys_strerror(e));
        return VU_OK;
    }
    VaoEnt e;
    memset(&e, 0, sizeof e);
    e.mode = (uint32_t)st.st_mode & 07777; e.mtime = vak_mtime(&st); e.uid = e.gid = -1; e.in = VAC_NONE; e.disk = vac_dup(disk); e.path = vac_dup(path);
    int is_link = sys_is_link(disk);
#ifndef _WIN32
    if (flags & VAC_OWNERS) { e.uid = (int64_t)st.st_uid; e.gid = (int64_t)st.st_gid; }
    e.links = (uint64_t)st.st_nlink; e.dev = (uint64_t)st.st_dev; e.ino = (uint64_t)st.st_ino;
#endif
    if (is_link) {
        e.kind = VAC_SYMLINK;
#ifndef _WIN32
        char t[4097];
        const ssize_t n = readlink(disk, t, sizeof t - 1);
        if (n > 0 && n < (ssize_t)sizeof t - 1) { t[n] = 0; e.target = vac_dup(t); }
#else
        { wchar_t *w = sys_wide(disk); char *t = w ? sys_link_of(w) : NULL; WIN32_FILE_ATTRIBUTE_DATA a;
          if (w && GetFileAttributesExW(w, GetFileExInfoStandard, &a)) e.mtime = ((int64_t)((uint64_t)a.ftLastWriteTime.dwHighDateTime << 32 | a.ftLastWriteTime.dwLowDateTime) - 116444736000000000ll) * 100;      /* its own time: above it was that of what it leads to */
          free(w); for (char *s = t; s && *s; s++) if (*s == '\\') *s = '/'; if (t && *t) e.target = vac_dup(t); free(t); }
#endif
        if (!e.target) { vac_note(r, path, VU_E_UNSUPPORTED, "the target of the link cannot be read"); free(e.disk); free(e.path); return VU_OK; }
    } else if (V9_ISDIR(st.st_mode)) e.kind = VAC_FOLDER;
    else if (V9_ISREG(st.st_mode)) { e.kind = VAC_FILE; e.size = (uint64_t)st.st_size; }
    else { vac_note(r, path, VU_E_UNSUPPORTED, "a device, socket or pipe is not packed"); free(e.disk); free(e.path); return VU_OK; }
    if (flags & VAC_XATTR && e.kind != VAC_FOLDER) vak_xattr(&e, r);
    if (*path) VAC_PUSH(l->e, l->n, l->cap, e); else { free(e.disk); free(e.path); free(e.target); free(e.xattr); }
    if (V9_ISDIR(st.st_mode) && !is_link) {
        if (depth >= VAC_DEPTH_MOST) { vac_note(r, path, VU_E_LIMIT, "more than %u folders deep: what is in it is left out", VAC_DEPTH_MOST); return VU_OK; }
        char **name;
        const int64_t n = sys_names(disk, &name);
        if (n < 0) {
            const int no = errno;
            if (top) return vu_fail(err, errlen, sys_classify(no), "%s: %s", disk, sys_strerror(no));
            vac_note(r, path, sys_classify(no), "%s", sys_strerror(no));
            return VU_OK;
        }
        for (int64_t k = 0; k < n; k++) {
            if ((!skip || strncmp(name[k], skip, strlen(skip))) && !vos_is_temp(name[k])) {      /* what a writer is working at is nobody else's: it may never be committed */
                char *a = vac_join(disk, name[k]), *b = vac_join(path, name[k]);
                if (!vax_name_ok(name[k], strlen(name[k])) || strlen(b) > VAC_PATH_MOST) vac_note(r, b, VU_E_LIMIT, "the name or the path is too long");
                else vak_walk(l, a, b, flags, skip, 0, depth + 1, r, err, errlen);
                free(a); free(b);
            }
            free(name[k]);
        }
        free(name);
    }
    return VU_OK;
}
/* files that are one file under several names */
static void vak_links(VaoEnts *l) {
    VacMap m = {0};
    for (uint64_t k = 0; k < l->n; k++) {
        VaoEnt *e = &l->e[k];
        if (e->kind != VAC_FILE || e->links < 2 || !e->disk) continue;
        char t[64];
        snprintf(t, sizeof t, "%llx/%llx", VU_U(e->dev), VU_U(e->ino));
        const uint64_t *q = vac_map_get(&m, t);
        if (!q) { vac_map_put(&m, t, k); continue; }
        e->kind = VAC_HARDLINK; e->target = vac_dup(l->e[*q].path); e->was = e->was ? e->was : 0; e->in = *q;      /* in: the place of the first one, until vak_done */
    }
    vac_map_free(&m);
}
static VapIn *vak_in(VaoEnts *l, uint64_t *n, uint64_t *total) {      /* the files that have to be read */
    VapIn *in = (VapIn *)box_xcalloc((size_t)(l->n + 1) * sizeof *in);
    *n = 0; *total = 0;
    for (uint64_t k = 0; k < l->n; k++) {
        VaoEnt *e = &l->e[k];
        if (e->kind != VAC_FILE || !e->disk) continue;
        e->in = *n;
        in[*n].name = e->path; in[*n].from = e->disk; in[(*n)++].n = e->size;
        *total += e->size;
    }
    return in;
}
static void vak_done(VaoEnts *l, const VapIn *in, VacReport *r) {     /* what could not be read goes out, with the links to it */
    for (uint64_t k = 0; k < l->n; k++) {
        VaoEnt *e = &l->e[k];
        if (e->kind == VAC_FILE && e->in != VAC_NONE) {
            const VapIn *i = &in[e->in];
            if (i->rc) { e->out = 1; vac_note(r, e->path, i->rc, "%s", i->why ? i->why : "it could not be read"); }
            else { e->content = i->content; e->size = i->n; if (r) { r->files++; r->bytes += i->n; } }
        } else if (e->kind == VAC_HARDLINK) {
            const VaoEnt *f = &l->e[e->in];
            if (f->out) { e->out = 1; vac_note(r, e->path, VU_E_NOTFOUND, "a second name of '%s', which could not be read", f->path); }
            else { e->content = f->content; if (r) r->files++; }
        } else if (r && e->kind == VAC_SYMLINK) r->files++;
    }
}

static int vao_done(int rc, char *err, size_t errlen) { if (!rc && errlen) err[0] = 0; return rc; }
static int vak_flush(void *who, VapJob *j, char *err, size_t errlen);
typedef struct { Vac *a; uint64_t c, g, r; } VakFlush;                /* so much of the job is written */
static int vac_put_step(void *who, VapJob *j, char *err, size_t errlen) {      /* vac_put holds the state; for the commit it is let go */
    VakFlush *f = (VakFlush *)who;
    vac_let(f->a);
    int rc = vak_flush(f, j, err, errlen);
    char e[300];
    const int h = vac_hold(f->a, 0, e, sizeof e);
    if (h < 0) { f->a->held++; return rc ? rc : vu_fail(err, errlen, h, "%s", e); }      /* the caller lets go of it */
    return rc;
}
int vac_put(Vac *a, const VacPut *item, uint64_t n, const VacPack *o, VacReport *report, char *err, size_t errlen) {
    VU_ERR;
    int rc = vac_may(a, err, errlen), gone = 1, steps = 0;
    if (rc) return rc;
    if (n && !item) return vu_fail(err, errlen, VU_E_ARG, "nothing to put into the archive");
    if (o && o->flags & VAC_FEC) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "an archive cannot have repair bytes yet");
    for (uint64_t k = 0; k < n; k++) {
        const VacPut *p = &item[k];
        const int root = p->from && p->path && !*p->path && !sys_is_link(p->from);      /* the folder itself joins the root */
        if (!root && (rc = vac_path_ok(p->path, err, errlen))) return rc;
        if (!p->from && (p->kind < 0 || p->kind > VAC_SYMLINK || (p->n && !p->data) || (p->kind == VAC_SYMLINK && (!p->n || p->n > VAC_PATH_MOST || memchr(p->data, 0, (size_t)p->n))) || p->mode > 07777))
            return vu_fail(err, errlen, VU_E_ARG, "'%s': kind, bytes or rights are wrong", p->path);
    }
    for (int turn = 0; turn < 3 && gone; turn++) {                    /* again only when an old version that was used is gone meanwhile */
        gone = 0;
        VacReport r = {0};
        if ((rc = vac_hold(a, 1, err, errlen)) < 0) return rc;
        VaoOp *op = (VaoOp *)box_xcalloc(sizeof *op);
        op->kind = VAO_PUT;
        rc = VU_OK;
        uint64_t nin = 0, total = 0;
        for (uint64_t k = 0; k < n && !rc; k++) {
            const VacPut *p = &item[k];
            const uint64_t at = op->put.n;
            if (p->from) {
                V9Stat st;
                if (!*p->path && !vak_lstat(p->from, &st) && !V9_ISDIR(st.st_mode)) rc = vu_fail(err, errlen, VU_E_ARG, "%s: a file needs a path in the archive", p->from);
                else rc = vak_walk(&op->put, p->from, p->path, o ? o->flags : 0, NULL, 1, 0, &r, err, errlen);
            } else {
                VaoEnt e;
                memset(&e, 0, sizeof e);
                e.path = vac_dup(p->path); e.kind = p->kind ? p->kind : VAC_FILE; e.mode = p->mode ? p->mode : e.kind == VAC_FOLDER ? 0755 : 0644; e.mtime = p->mtime ? p->mtime : vac_now(); e.uid = e.gid = -1; e.in = VAC_NONE;
                if (e.kind == VAC_SYMLINK) { e.mode = 0777; e.target = vac_dupn((const char *)p->data, p->n); }
                VAC_PUSH(op->put.e, op->put.n, op->put.cap, e);
            }
            if (!rc && op->put.n == at + 1 && op->put.e[at].kind != VAC_FOLDER) { op->put.e[at].only_if = p->only_if; op->put.e[at].was = p->was; }
        }
        VapIn *in = NULL;
        if (!rc) {
            vak_links(&op->put);
            in = vak_in(&op->put, &nin, &total);
            for (uint64_t k = 0, q = 0; k < n && !rc; k++) {          /* bytes of the caller: their entries stand in the same order */
                if (item[k].from) continue;
                while (q < op->put.n && op->put.e[q].disk) q++;
                VaoEnt *e = &op->put.e[q++];
                if (e->kind != VAC_FILE) continue;
                VapIn *i = &in[nin];
                e->in = nin++;
                i->name = e->path; i->data = (const uint8_t *)item[k].data; i->n = item[k].n; total += i->n;
            }
            uint32_t need = 0;
            for (uint64_t k = 0; k < op->put.n; k++) {                /* the old version of each */
                const VaoEnt *e = &op->put.e[k];
                uint64_t folder, file;
                char why[100];
                const int there = !vax_path(vac_ix(a), e->path, &folder, &file, why, sizeof why);
                if (!there) need |= VCOL_MAY_CREATE; else if (e->kind != VAC_FOLDER) need |= file == VAC_NONE ? VCOL_MAY_CREATE : VCOL_MAY_UPDATE;
                if (e->kind == VAC_FILE && there && file != VAC_NONE) in[e->in].old = vac_ix(a)->file[file].content;
                else if (e->kind == VAC_FILE && n == 1 && op->put.n == 1 && item[0].like && !vax_path(vac_ix(a), item[0].like, &folder, &file, why, sizeof why) && file != VAC_NONE) in[e->in].old = vac_ix(a)->file[file].content;
            }
            if (!rc) rc = vac_allows(a, need, err, errlen);
            if (!rc && o && o->flags & VAC_STEPS && nin == 1 && op->put.n == 1 && total > VAC_PIECE && !a->in) {
                VapJob j;
                VakFlush f = {a, 0, 0, 0};
                const uint64_t base = a->ix.next.content;
                memset(&j, 0, sizeof j);
                vap_begin(&j, o, a, total, &r);
                rc = vap_run(&j, in, nin, vac_put_step, &f, err, errlen);
                if (!rc && !in[0].rc) rc = vac_put_step(&f, &j, err, errlen);
                if (!rc && in[0].content >= VAC_NEW) in[0].content = in[0].content - VAC_NEW + base;      /* it is in the file */
                op->job.packed = j.packed;
                steps = f.g && (rc || in[0].rc);
                vap_free(&j);
            } else {
                vap_begin(&op->job, o, a, total, &r);
                if (!rc) rc = vap_run(&op->job, in, nin, NULL, NULL, err, errlen);
            }
        }
        if (!rc) { vak_done(&op->put, in, &r); r.packed = op->job.packed; }
        if (in) vap_in_free(in, nin);
        vac_let(a);
        if (steps) { char e[300]; (void)vac_clean(a, NULL, e, sizeof e); }      /* pieces of a file that was not read to its end */
        if (rc) { vao_free(op); vac_report_free(&r); return rc; }
        const int out = !a->in;
        rc = vao_do(a, op, &gone, &r, err, errlen);
        if (!out) gone = 0;
        if (gone && turn < 2) { vac_report_free(&r); continue; }
        if (report) { vac_report_free(report); *report = r; } else vac_report_free(&r);
        gone = 0;
    }
    return vao_done(rc, err, errlen);
}
int vac_move(Vac *a, const char *from, const char *to, char *err, size_t errlen) {
    VU_ERR;
    int rc = vac_may(a, err, errlen);
    if (!rc) rc = vac_allows(a, VCOL_MAY_UPDATE, err, errlen);
    if (!rc && !from) rc = vu_fail(err, errlen, VU_E_ARG, "no path");
    if (!rc) rc = vac_path_ok(to, err, errlen);
    if (rc) return rc;
    VaoOp *op = (VaoOp *)box_xcalloc(sizeof *op);
    op->kind = VAO_MOVE; op->npath = 2; op->path = (char **)box_xcalloc(2 * sizeof *op->path);
    op->path[0] = vac_dup(from); op->path[1] = vac_dup(to);
    const int own = !a->in; if (own) vac_moved(a, 0);
    rc = vao_done(vao_do(a, op, NULL, NULL, err, errlen), err, errlen);
    if (!rc) { VAC_PUSH(a->mv, a->nmv, a->capmv, vac_dup(from)); VAC_PUSH(a->mv, a->nmv, a->capmv, vac_dup(to)); if (own) vac_moved(a, 1); }
    return rc;
}
int vac_remove(Vac *a, const char *const *paths, uint64_t n, VacReport *report, char *err, size_t errlen) {
    VU_ERR;
    int rc = vac_may(a, err, errlen);
    if (!rc) rc = vac_allows(a, VCOL_MAY_DELETE, err, errlen);
    if (rc) return rc;
    if (n && !paths) return vu_fail(err, errlen, VU_E_ARG, "no paths");
    if (!n) return VU_OK;
    VaoOp *op = (VaoOp *)box_xcalloc(sizeof *op);
    op->kind = VAO_REMOVE; op->npath = n; op->path = (char **)box_xcalloc((size_t)n * sizeof *op->path);
    for (uint64_t k = 0; k < n; k++) op->path[k] = vac_dup(paths[k] ? paths[k] : "");
    return vao_done(vao_do(a, op, NULL, report, err, errlen), err, errlen);
}

/* ================================================================ 5. looking after it */

typedef struct { uint64_t group, off, len, to; uint32_t in; } VaiRange;      /* a needed stretch of group (its place in the index): then at `to` in the new group `in` */
static int vai_cmp(const void *a, const void *b) { const VaiRange *x = (const VaiRange *)a, *y = (const VaiRange *)b; return x->group != y->group ? (x->group < y->group ? -1 : 1) : x->off != y->off ? (x->off < y->off ? -1 : 1) : x->len > y->len ? -1 : x->len < y->len; }
typedef struct { uint8_t *content, *recipe, *shape; uint64_t *need; VaiRange *r; uint64_t n; } VaiLive;      /* need: bytes of each group. shape: of the first content in it */
static void vai_live_free(VaiLive *l) { free(l->content); free(l->recipe); free(l->shape); free(l->need); free(l->r); }
static void vai_live(const VaxIndex *ix, VaiLive *l) {                /* what files need, from the index alone */
    uint64_t cap = 0, m = 0;
    memset(l, 0, sizeof *l);
    l->recipe = (uint8_t *)box_xcalloc((size_t)ix->nrecipe + 1);
    l->content = vac_live(ix, l->recipe);
    l->shape = (uint8_t *)box_xcalloc((size_t)ix->ngroup + 1); l->need = (uint64_t *)box_xcalloc(((size_t)ix->ngroup + 1) * 8);
    for (uint64_t k = ix->ncontent; k--; ) for (uint32_t q = 0; l->content[k] && q < ix->content[k].nparts; q++) {
        const VaxPart *p = &ix->part[ix->content[k].first + q];
        if (p->kind != VAX_P_GROUP) continue;
        const uint64_t g = (uint64_t)(vax_group(ix, p->a) - ix->group);
        if (!l->need[g]) { l->need[g] = 1; l->shape[g] = (uint8_t)ix->content[k].shape; }
        VAC_PUSH(l->r, l->n, cap, ((VaiRange){g, p->off, p->len, 0, 0}));
    }
    if (l->n) qsort(l->r, (size_t)l->n, sizeof *l->r, vai_cmp);
    for (uint64_t k = 0; k < l->n; k++) {                             /* those that touch become one */
        VaiRange *b = m ? &l->r[m - 1] : NULL;
        if (b && b->group == l->r[k].group && l->r[k].off <= b->off + b->len) { const uint64_t end = l->r[k].off + l->r[k].len; if (end > b->off + b->len) b->len = end - b->off; }
        else l->r[m++] = l->r[k];
    }
    l->n = m;
    memset(l->need, 0, (size_t)ix->ngroup * 8);
    for (uint64_t k = 0; k < m; k++) l->need[l->r[k].group] += l->r[k].len;
}
static void vai_geometry(const VaxGroup *g, uint32_t *w, uint32_t *near_, uint32_t *far_) {      /* what the program says about the numbers in it */
    *w = *near_ = *far_ = 0;
    for (uint32_t k = 8; k + 8 <= g->nprogram; k += 8) {
        const uint8_t *p = g->program + k;
        const uint32_t arg = vax_g32(p + 4);
        if (p[0] == V5_PLANES && !*w) *w = p[3];
        if (p[0] == V5_PREDICT) { *w = arg & 255; *near_ = p[3] >> 4; *far_ = arg >> 8; }
    }
}
typedef struct { uint8_t *raw; uint32_t n; int shape; uint32_t w, near_, far_; VagPacked out; } VaiNew;
static void vai_pack(uint64_t k, void *ctx) { VaiNew *x = &((VaiNew *)ctx)[k]; vag_pack(x->raw, x->n, x->shape, x->w, x->near_, x->far_, &x->out); }
/* one run. *more: there was something to do */
static int vai_run(Vac *a, VacCleaned *out, int *more, char *err, size_t errlen) {
    const VaxIndex *ix = &a->ix;
    VaiLive l;
    vai_live(ix, &l);
    VaxChange c;
    memset(&c, 0, sizeof c);
    uint64_t *nocontent = NULL, *norecipe = NULL, *nogroup = NULL, cc = 0, cr = 0, cg = 0, gone = 0;
    for (uint64_t k = 0; k < ix->ncontent; k++) if (!l.content[k]) VAC_PUSH(nocontent, c.nno_content, cc, ix->content[k].id);
    for (uint64_t k = 0; k < ix->nrecipe; k++) if (!l.recipe[k]) VAC_PUSH(norecipe, c.nno_recipe, cr, ix->recipe[k].id);
    /* small ones of a kind, when there are enough of them */
    uint32_t small[256] = {0};
    uint8_t *join = (uint8_t *)box_xcalloc((size_t)ix->ngroup + 1);
    for (int turn = 0; turn < 2; turn++) for (uint64_t k = 0; k < ix->ngroup; k++) {
        uint32_t w, n, f;
        vai_geometry(&ix->group[k], &w, &n, &f);
        if (!l.need[k] || w || l.need[k] >= VAC_GROUP_MOST / 4) continue;
        if (!turn) small[l.shape[k]]++; else join[k] = small[l.shape[k]] >= VAC_SMALL_JOIN;
    }
    /* the new groups of this run */
    VaiNew *x = NULL;
    uint64_t nx = 0, capx = 0, sum = 0, at = 0;
    int open[256];                                                    /* the new group that small ones of this shape go into */
    for (int k = 0; k < 256; k++) open[k] = -1;
    VagIds w = {0};
    int rc = VU_OK;
    uint8_t *moved = (uint8_t *)box_xcalloc((size_t)ix->ngroup + 1);
    *more = c.nno_content || c.nno_recipe;
    for (uint64_t k = 0; k < ix->ngroup; k++) {
        const VaxGroup *g = &ix->group[k];
        const uint64_t from = at;
        while (at < l.n && l.r[at].group == k) at++;
        if (!l.need[k]) { VAC_PUSH(nogroup, c.nno_group, cg, g->id); gone += g->packed; *more = 1; continue; }
        if (l.need[k] == g->raw && !join[k]) continue;
        if (sum && sum + g->raw > VAC_CLEAN_RUN) { *more = 1; continue; }      /* the next run */
        sum += g->raw; *more = 1;
        moved[k] = 1;
        int to = join[k] ? open[l.shape[k]] : -1;
        if (to < 0 || x[to].n + l.need[k] > VAC_GROUP_MOST) {
            to = (int)nx;
            VAC_PUSH(x, nx, capx, ((VaiNew){.shape = l.shape[k]}));
            vai_geometry(g, &x[to].w, &x[to].near_, &x[to].far_);
            if (join[k]) open[l.shape[k]] = to;
        }
        for (uint64_t q = from; q < at; q++) { l.r[q].in = (uint32_t)to; l.r[q].to = x[to].n; x[to].n += (uint32_t)l.r[q].len; }
        VAC_PUSH(nogroup, c.nno_group, cg, g->id); gone += g->packed;
        vag_want(&w, g->id);
    }
    if (nx) rc = vag_load(a, &w, NULL, err, errlen);
    vac_let(a);                                                       /* all that is needed is in memory now */
    if (!rc && nx) {
        for (uint64_t k = 0; k < nx; k++) x[k].raw = (uint8_t *)box_xmalloc(x[k].n);
        for (uint64_t k = 0; k < l.n; k++) if (moved[l.r[k].group]) memcpy(x[l.r[k].in].raw + l.r[k].to, vag_raw(a, ix->group[l.r[k].group].id)->p + l.r[k].off, (size_t)l.r[k].len);
        const uint64_t need = 14ull * VAC_GROUP_MOST;
        const uint64_t t = a->l.memory == VAC_NONE ? (uint64_t)a->threads : a->l.memory / need;
        w5_map(t < (uint64_t)a->threads ? (int)(t ? t : 1) : a->threads, nx, vai_pack, x);
        c.add.group = (VaxGroup *)box_xcalloc((size_t)nx * sizeof(VaxGroup));
        const uint8_t **bytes = (const uint8_t **)box_xmalloc((size_t)nx * sizeof *bytes);
        c.bytes = bytes; c.add.ngroup = nx;
        for (uint64_t k = 0; k < nx; k++) {
            VaxGroup *g = &c.add.group[k];
            g->id = ix->next.group + k; g->raw = x[k].n; g->packed = x[k].out.n; g->crc = crc32_of(x[k].out.p, x[k].out.n);
            if (x[k].out.prog.n) { g->program = x[k].out.prog.p; g->nprogram = x[k].out.prog.n; }
            bytes[k] = x[k].out.p;
            gone -= g->packed < gone ? g->packed : gone;
        }
        /* the contents that point into them, with new places. Each stretch is compared */
        uint64_t capc = 0, capp = 0;
        for (uint64_t k = 0; k < ix->ncontent && !rc; k++) {
            VaxContent y = ix->content[k];
            int some = 0;
            for (uint32_t q = 0; l.content[k] && !some && q < y.nparts; q++) { const VaxPart *p = &ix->part[y.first + q]; some = p->kind == VAX_P_GROUP && moved[vax_group(ix, p->a) - ix->group]; }
            if (!some) continue;
            const uint64_t first = c.add.npart;
            for (uint32_t q = 0; q < y.nparts && !rc; q++) {
                VaxPart p = ix->part[y.first + q];
                const uint64_t g = p.kind == VAX_P_GROUP ? (uint64_t)(vax_group(ix, p.a) - ix->group) : 0;
                if (p.kind == VAX_P_GROUP && moved[g]) {
                    uint64_t lo = 0, hi = l.n;                        /* the last stretch that does not begin behind it */
                    while (hi - lo > 1) { const uint64_t m = (lo + hi) / 2; if (l.r[m].group < g || (l.r[m].group == g && l.r[m].off <= p.off)) lo = m; else hi = m; }
                    const VaiRange *z = &l.r[lo];
                    const uint64_t to = z->to + (p.off - z->off);
                    if (z->group != g || p.off + p.len > z->off + z->len || memcmp(x[z->in].raw + to, vag_raw(a, p.a)->p + p.off, (size_t)p.len)) { rc = vu_fail(err, errlen, VU_E_OTHER, "cleaning did not give the same bytes: nothing was changed"); break; }
                    p.a = ix->next.group + z->in; p.off = to;
                    VaxPart *b = c.add.npart > first ? &c.add.part[c.add.npart - 1] : NULL;
                    if (b && b->kind == VAX_P_GROUP && b->a == p.a && b->off + b->len == p.off) { b->len += p.len; continue; }
                }
                VAC_PUSH(c.add.part, c.add.npart, capp, p);
            }
            y.first = first; y.nparts = (uint32_t)(c.add.npart - first);
            VAC_PUSH(c.add.content, c.add.ncontent, capc, y);
        }
    }
    c.no_content = nocontent; c.no_recipe = norecipe; c.no_group = nogroup;
    const uint64_t groups_gone = c.nno_group;
    if (!rc && *more) rc = vax_commit(a->d, &a->ix, &c, err, errlen);
    if (!rc && *more) { out->groups_gone += groups_gone; out->groups_new += nx; out->bytes_gone += gone; a->wrote = 1; }
    for (uint64_t k = 0; k < nx; k++) { free(x[k].raw); free(x[k].out.p); }
    free(x); free(nocontent); free(norecipe); free(nogroup); free(join); free(moved); free(w.id); free(c.add.group); free((void *)(uintptr_t)c.bytes); free(c.add.content); free(c.add.part);
    vai_live_free(&l);
    return rc;
}
int vac_clean(Vac *a, VacCleaned *out, char *err, size_t errlen) {
    VU_ERR;
    VacCleaned none;
    if (!out) out = &none;
    memset(out, 0, sizeof *out);
    int rc = vac_may(a, err, errlen), more = 1;
    if (rc) return rc;
    a->cleaned = 1;
    if (a->in) return vu_fail(err, errlen, VU_E_ARG, "a transaction is open");
    for (int tries = 0; more; ) {
        if ((rc = vac_hold(a, 1, err, errlen)) < 0) return rc;
        rc = vai_run(a, out, &more, err, errlen);
        if (rc == VU_E_CONFLICT && ++tries < VAC_TRIES) { more = 1; continue; }      /* a change came first: this run again */
        if (rc) return rc;
        tries = 0;
    }
    vag_forget(a, a->o.cache == VAC_NONE ? 0 : a->o.cache);
    rc = vax_drop(a->d, &a->ix, err, errlen);
    if (!rc) { a->old = 0; err[0] = 0; }
    return rc;
}
/* purge_now: what was removed has to be gone now; notes say what is not */
static int vac_purge(Vac *a, VacReport *report, char *err, size_t errlen) {
    const int rc = vac_clean(a, NULL, err, errlen);
    if (rc) { vac_note(report, "", rc, "the removed bytes are still in the file: %s", err); err[0] = 0; return VU_OK; }      /* the change itself is done */
    WJBuf b = {0};
    char why[200];
    if (!vdb_state(a->d, &b, why, sizeof why)) {
        wjb_put(&b, "", 1);
        const char *w = strstr((const char *)b.p, "\"waiting\":");
        if (w && strtoull(w + 10, NULL, 10)) vac_note(report, "", VU_E_BUSY, "somebody still reads an older state: the next writer writes the zeros");
    }
    free(b.p);
    return VU_OK;
}

/* ---- the thread that cleans when the archive was left alone. It works with a handle of its own */
static void *vai_work(void *who) {
    Vac *a = (Vac *)who;
    pthread_mutex_lock(&a->mu);
    while (!a->stop) {
        const double left = a->waits ? a->due - mono_now() : 3600;
        if (left > 0) {
            struct timespec t;
            clock_gettime(CLOCK_REALTIME, &t);
            const long long ns = t.tv_nsec + (long long)(left * 1e9);
            t.tv_sec += (time_t)(ns / 1000000000); t.tv_nsec = (long)(ns % 1000000000);
            pthread_cond_timedwait(&a->cv, &a->mu, &t);
            continue;
        }
        a->waits = 0;
        pthread_mutex_unlock(&a->mu);
        VacOpen o = a->o;
        Vac *b = NULL;
        char e[300];
        o.idle_ms = UINT32_MAX; o.purge_now = 0; o.wait_ms = 1000; o.cache = VAC_NONE;
        int rc = vac_open(a->file, &o, &b, e, sizeof e);
        if (!rc) { rc = vac_clean(b, NULL, e, sizeof e); vac_close(b, NULL, 0); }
        pthread_mutex_lock(&a->mu);
        if (rc == VU_E_BUSY || rc == VU_E_CONFLICT) { a->waits = 1; a->due = mono_now() + 5; }      /* others write. Anything else: closing tries again */
    }
    pthread_mutex_unlock(&a->mu);
    return NULL;
}
static void vai_wake(Vac *a) {
    if (a->o.idle_ms == UINT32_MAX) return;
    uint64_t size = 0;
    for (uint64_t k = 0; k < a->ix.ngroup; k++) size += a->ix.group[k].packed;
    pthread_mutex_lock(&a->mu);
    a->waits = 1; a->due = mono_now() + (a->o.idle_ms ? a->o.idle_ms / 1000.0 : 2 + (double)(size >> 12) / 1000);
    if (a->running) pthread_cond_broadcast(&a->cv);
    else {
#ifndef _WIN32
        sigset_t all, was;                                            /* signals are for the threads of the program */
        sigfillset(&all);
        const int set = !pthread_sigmask(SIG_SETMASK, &all, &was);
#endif
        a->running = !pthread_create(&a->idle, NULL, vai_work, a);    /* none to be had: closing does it */
#ifndef _WIN32
        if (set) pthread_sigmask(SIG_SETMASK, &was, NULL);
#endif
    }
    pthread_mutex_unlock(&a->mu);
}

/* ---- opening and closing */
int vac_open(const char *file, const VacOpen *o, Vac **out, char *err, size_t errlen) {
    VU_ERR;
    if (!file || !*file || !out) return vu_fail(err, errlen, VU_E_ARG, "a file is needed");
    *out = NULL;
    Vac *a = (Vac *)box_xcalloc(sizeof *a);
    if (o) a->o = *o;
    if (!a->o.cache) a->o.cache = 64ull << 20;
    a->l = vac_limits(&a->o.limits);
    a->threads = threads_for((int)a->o.threads);
    VdbOpt d;
    memset(&d, 0, sizeof d);
    d.wait_ms = a->o.wait_ms; d.read_only = !(a->o.flags & VAC_WRITE); d.purge_now = a->o.purge_now; d.idle_ms = a->o.idle_ms;
    int rc = vdb_open(file, &d, &a->d, err, errlen);
    if (rc == VU_E_UNSUPPORTED && !vdb_is(file)) rc = vu_fail(err, errlen, VU_E_SCHEMA, "%s: this is no archive", file);
    if (!rc) rc = vax_load(a->d, VAX_ALL, &a->o.limits, &a->ix, err, errlen);
    if (rc) { if (a->d) { char e[200]; vdb_close(a->d, e, sizeof e); } free(a); return rc; }
    a->file = vac_dup(file);
    pthread_mutex_init(&a->mu, NULL); pthread_cond_init(&a->cv, NULL);
    *out = a;
    return VU_OK;
}
#define VAK_SMALL (1u << 20)
#define VAK_QUICK (64u << 20)                                         /* so much is copied in less than a second */
/* An archive that was changed gives back the room that nothing uses, when copying the rest takes little time. Small ones when that room is more than a quarter of the file, or when their tables are in many
 * pieces: each change writes some of the index anew, and for a few files that is more than they are. Larger ones when it is more than half: whoever takes one file out of a group has the others written
 * anew. Who works with the archive at this moment is not waited for: the next one who closes it does it */
static void vac_shorter(const char *file) {                           /* nobody here has it open: closing it writes too */
    Vdb *d = NULL; VdbOpt o; V9Stat st; WJBuf b = {0}; char e[300];
    if (v9_stat(file, &st)) return;
    const uint64_t size = (uint64_t)st.st_size; const int small = size <= VAK_SMALL;
    memset(&o, 0, sizeof o); o.wait_ms = 1; o.idle_ms = UINT32_MAX;
    int rc = vdb_open(file, &o, &d, e, sizeof e);
    VReg *r = rc || !small ? NULL : vr_look(file, e, sizeof e); char *join[8]; uint32_t n = 0;      /* each change is a piece of about 2 KB in six tables */
    for (uint32_t k = 0; r && k < r->ndb; k++) if (!vr_db_in(r, &r->db[k], e, sizeof e)) for (uint32_t t = 0; t < r->db[k].nt && n < 8; t++) { VrTab *x = &r->db[k].t[t]; if (x->nseg >= 4 && !vr_head(r, x, e, sizeof e) && x->name && strcmp(x->name, "data")) join[n++] = vac_dup(x->name); }
    vr_free(r);
    for (uint32_t k = 0; k < n; k++) { if (!rc) rc = vdb_fold(d, join[k], NULL, e, sizeof e); free(join[k]); }
    if (!rc && !(rc = vdb_state(d, &b, e, sizeof e))) {
        wjb_put(&b, "", 1);
        const char *w = strstr((const char *)b.p, "\"dead\":"); const uint64_t dead = w ? strtoull(w + 7, NULL, 10) : 0;
        if (dead >= 8192 && dead <= size && (small ? n || dead > size / 4 : dead > size / 2 && size - dead <= VAK_QUICK)) rc = vdb_vacuum(d, NULL, e, sizeof e);
    }
    free(b.p); if (rc) VCOL_LOG_INFO(VCOL_SUB_DB, "%s: not made shorter: %s", file, e);
    if (d) (void)vdb_close(d, e, sizeof e);
}
int vac_close(Vac *a, char *err, size_t errlen) {
    VU_ERR;
    if (!a) return VU_OK;
    if (a->in) vao_end(a);
    if (a->running) {
        pthread_mutex_lock(&a->mu);
        a->stop = 1;
        pthread_cond_broadcast(&a->cv);
        pthread_mutex_unlock(&a->mu);
        pthread_join(a->idle, NULL);
    }
    if (a->old && a->o.idle_ms != UINT32_MAX) { char e[300]; if (vac_clean(a, NULL, e, sizeof e)) vcol_log_emit(VCOL_LVL_WARN, VCOL_SUB_DB, __FILE__, __LINE__, __func__, "%s: removed bytes are still in the archive: %s", a->file, e); }
    const int rc = vdb_close(a->d, err, errlen);
    if (!rc && (a->wrote || a->cleaned) && (a->o.flags & VAC_WRITE) && a->o.idle_ms != UINT32_MAX) { const int code = vt_code; vac_shorter(a->file); vt_code = code; }
    for (uint64_t k = 0; k < a->nraw; k++) free(a->raw[k].p);
    pthread_mutex_destroy(&a->mu); pthread_cond_destroy(&a->cv);
    vac_newest(a);
    vax_free(&a->ix); free(a->raw); free(a->op); vac_moved(a, 0); free(a->mv); free(a->said); free(a->file); free(a);
    return rc;
}
int vac_refresh(Vac *a, char *err, size_t errlen) {
    VU_ERR;
    if (!a) return vu_fail(err, errlen, VU_E_ARG, "no archive is open");
    if (a->in) return vu_fail(err, errlen, VU_E_ARG, "a transaction is open");
    return vac_reload(a, err, errlen);
}
int vac_is(const char *file) {
    char e[200];
    Vdb *d = NULL;
    VdbOpt o;
    VaxHead h;
    memset(&o, 0, sizeof o);
    o.read_only = 1;
    if (!file || !vdb_is(file) || vdb_open(file, &o, &d, e, sizeof e)) return 0;
    const int yes = !vax_use(d, e, sizeof e) && !vax_head(d, &h, e, sizeof e);
    vdb_close(d, e, sizeof e);
    return yes;
}
int vac_info(Vac *a, VacInfo *out, char *err, size_t errlen) {
    VU_ERR;
    if (!a || !out) return vu_fail(err, errlen, VU_E_ARG, "no archive is open");
    const VaxIndex *ix = vac_ix(a);
    V9Stat st;
    memset(out, 0, sizeof *out);
    if (v9_stat(a->file, &st)) return vu_fail(err, errlen, sys_classify(errno), "%s: %s", a->file, sys_strerror(errno));
    out->files = ix->nfile; out->folders = ix->nfolder - 1; out->contents = ix->ncontent; out->groups = ix->ngroup; out->size = (uint64_t)st.st_size;
    for (uint64_t k = 0; k < ix->nfile; k++) if (ix->file[k].kind == VAC_FILE) out->bytes += vax_content(ix, ix->file[k].content)->size;
    VaiLive l;
    vai_live(ix, &l);
    uint64_t packed = 0, live = 0, small = 0, ns = 0;
    for (uint64_t k = 0; k < ix->ngroup; k++) {
        const VaxGroup *g = &ix->group[k];
        const uint64_t need = (uint64_t)((double)g->packed * (double)l.need[k] / (double)g->raw);
        packed += g->packed; live += need;
        if (g->raw < VAC_GROUP_MOST / 4) { small += need; ns++; }
    }
    vai_live_free(&l);
    WJBuf b = {0};
    if (!vdb_state(a->d, &b, err, errlen)) {
        wjb_put(&b, "", 1);
        const char *w = strstr((const char *)b.p, "\"dead\":");
        if (w) out->dead = strtoull(w + 7, NULL, 10);
    }
    free(b.p);
    const uint64_t in_use = out->size > out->dead ? out->size - out->dead : 0;
    out->index = in_use > packed ? in_use - packed : 0;
    out->dead += packed - live;
    /* small groups pack about a tenth less well than full ones (est.), and cost about 2 KB each */
    if (ns > VAC_SMALL_JOIN && live) out->above = (uint32_t)((small / 10 + 2048 * ns) * 100 / (live + out->index + 1));
    err[0] = 0;
    return VU_OK;
}

/* ---- testing */
typedef struct { VacReport *r; const VaxIndex *ix; const VaxContent **c; pthread_mutex_t mu; uint64_t bad; VacGo go; } VaiTest;
static int vai_test_one(void *who, uint64_t k, const uint8_t *p, uint64_t n, uint64_t at, int last, int rc, const char *why) {
    VaiTest *t = (VaiTest *)who;
    (void)p; (void)at; (void)last;
    pthread_mutex_lock(&t->mu);
    if (t->r) t->r->bytes += n;
    if (rc && rc != VU_E_NOTFOUND) {                                  /* that: removed since this handle looked, no damage */
        int named = 0;
        t->bad++;
        for (uint64_t q = 0; q < t->ix->nfile; q++) if (t->ix->file[q].content == t->c[k]->id) { char *path = vax_path_of(t->ix, t->ix->file[q].folder, t->ix->file[q].name); vac_note(t->r, path, rc, "%s", why); free(path); named = 1; }
        if (!named) vac_note(t->r, "", rc, "%s", why);
    }
    pthread_mutex_unlock(&t->mu);
    return 0;
}
static int vac_test_go(Vac *a, VacGo go, void *who, VacReport *report, char *err, size_t errlen) {
    VU_ERR;
    if (!a) return vu_fail(err, errlen, VU_E_ARG, "no archive is open");
    const VaxIndex *ix = vac_ix(a);
    VaiTest t = {.r = report, .ix = ix};
    pthread_mutex_init(&t.mu, NULL);
    const VaxContent **c = (const VaxContent **)box_xmalloc((size_t)(ix->ncontent + 1) * sizeof *c);
    for (uint64_t k = 0; k < ix->ncontent; k++) c[k] = &ix->content[k];
    t.c = c;
    int rc = vag_each(a, c, ix->ncontent, vai_test_one, &t, go, who, err, errlen);
    VagIds w = {0}, bad = {0};
    uint8_t *used = (uint8_t *)box_xcalloc((size_t)ix->ngroup + 1);
    for (uint64_t q = 0; q < ix->npart; q++) if (ix->part[q].kind == VAX_P_GROUP) used[vax_group(ix, ix->part[q].a) - ix->group] = 1;
    for (uint64_t k = 0; k < ix->ngroup && !rc; k++) {                /* those that nothing names, too */
        w.n = 0;
        if (used[k] || vac_lost(a, ix->group[k].id)) continue;
        vag_want(&w, ix->group[k].id);
        rc = vag_load(a, &w, &bad, err, errlen);
    }
    if (bad.n) { t.bad += bad.n; vac_note(report, "", VU_E_CORRUPT, "%llu groups that no file needs are damaged", VU_U(bad.n)); }
    if (report) for (uint64_t k = 0; k < ix->nfile; k++) report->files++;
    free(w.id); free(bad.id); free(c); free(used);
    pthread_mutex_destroy(&t.mu);
    if (!rc && t.bad) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%llu contents of the archive are damaged", VU_U(t.bad));
    return vao_done(rc, err, errlen);
}
int vac_test(Vac *a, VacGo go, void *who, VacReport *report, char *err, size_t errlen) {
    VU_ERR;
    if (!a) return vu_fail(err, errlen, VU_E_ARG, "no archive is open");
    int rc = vac_hold(a, 0, err, errlen);
    if (rc < 0) return rc;
    rc = vac_test_go(a, go, who, report, err, errlen);
    vac_let(a);
    return rc;
}

/* ================================================================ 6. a new archive: from a folder, or from another archive */

static int vav_walk(const VaxIndex *ix, uint64_t folder, const char *path, uint32_t depth, int (*see)(void *who, const char *path, uint64_t folder, uint64_t file), void *who);
typedef struct { const VaxIndex *ix; VaoEnts *l; } VakCopy;
static int vak_copy(void *who, const char *path, uint64_t folder, uint64_t file) {
    const VakCopy *c = (const VakCopy *)who;
    VaoEnt e;
    memset(&e, 0, sizeof e);
    e.path = vac_dup(path); e.in = VAC_NONE; e.uid = e.gid = -1;
    if (file == VAC_NONE) { const VaxFolder *f = vax_folder(c->ix, folder); e.kind = VAC_FOLDER; e.mode = f->mode; e.mtime = f->mtime; }
    else {
        const VaxFile *f = &c->ix->file[file];
        e.kind = f->kind; e.mode = f->mode; e.mtime = f->mtime; e.uid = f->uid; e.gid = f->gid; e.target = vac_dup(f->target); e.was = f->content;
        if (f->xattr) { e.xattr = (uint8_t *)vac_dupn((const char *)f->xattr, f->nxattr); e.nxattr = f->nxattr; }
    }
    VAC_PUSH(c->l->e, c->l->n, c->l->cap, e);
    return 0;
}
static int vak_flush(void *who, VapJob *j, char *err, size_t errlen) {
    VakFlush *f = (VakFlush *)who;
    if (f->c == j->ncontent && f->g == j->ngroup) return VU_OK;
    VaoMake m;
    memset(&m, 0, sizeof m);
    int rc = vao_packed(&m, &f->a->ix, j, f->c, f->g, f->r, err, errlen);
    if (!rc) rc = vax_commit(f->a->d, &f->a->ix, &m.c, err, errlen);
    vao_make_free(&m);
    f->c = j->ncontent; f->g = j->ngroup; f->r = j->nrecipe;
    vap_bytes_free(j);
    return rc;
}
static void vak_unlink(const char *tmp) {
    static const char *const ends[] = {"", ".lock", ".readers", ".readers.next", ".wal", ".wal.new", ".commit"};
    for (size_t k = 0; k < sizeof ends / sizeof *ends; k++) { char *p = lock_path(tmp, ends[k]); sys_unlink(p); free(p); }
}
/* tmp: a new file, removed again when it fails */
static int vak_make(const char *tmp, const char *dir, Vac *src, const VacPack *o, VacReport *report, char *err, size_t errlen) {
    VacOpen how;
    memset(&how, 0, sizeof how);
    how.flags = VAC_WRITE; how.idle_ms = UINT32_MAX; how.limits = (VacLimits){VAC_NONE, VAC_NONE, VAC_NONE, o ? o->limits.memory : 0}; how.threads = o ? o->threads : 0;
    Vac *a = NULL;
    Vdb *d = NULL;
    VdbOpt dopt;
    VapJob j;
    VaoOp *op = NULL;
    VapIn *in = NULL;
    uint64_t nin = 0, total = 0;
    int dropped = 0;
    memset(&j, 0, sizeof j); memset(&dopt, 0, sizeof dopt);
    dopt.idle_ms = UINT32_MAX;
    const VHead what = {.flags = VCOL_F_ARCHIVE, .may = VCOL_MAY_ALL, .ident = 1};
    int rc = vdb_init_head(tmp, VAX_DB, &what, err, errlen);
    if (!rc) rc = vdb_open(tmp, &dopt, &d, err, errlen);
    if (!rc) rc = vax_init(d, err, errlen);
    if (d) { char e[200]; const int r = vdb_close(d, e, sizeof e); if (!rc && r) rc = vu_fail(err, errlen, r, "%s", e); }
    if (!rc) rc = vac_open(tmp, &how, &a, err, errlen);
    if (!rc) {
        op = (VaoOp *)box_xcalloc(sizeof *op);
        op->kind = VAO_PUT;
        if (dir) { rc = vak_walk(&op->put, dir, "", o ? o->flags : 0, vac_base(tmp), 1, 0, report, err, errlen); vak_links(&op->put); if (!rc) in = vak_in(&op->put, &nin, &total); }
        else {
            VakCopy c = {vac_ix(src), &op->put};
            vav_walk(c.ix, 1, "", 0, vak_copy, &c);
            in = (VapIn *)box_xcalloc((size_t)(op->put.n + 1) * sizeof *in);
            for (uint64_t k = 0; k < op->put.n; k++) {
                VaoEnt *e = &op->put.e[k];
                if (e->kind != VAC_FILE) continue;
                VapIn *i = &in[nin];
                e->in = nin++;
                i->name = e->path; i->src = src; i->src_id = e->was; i->n = vax_content(vac_ix(src), e->was)->size; total += i->n;
            }
            VacMap m = {0};                                           /* a hard link stands next to its file, wherever that is */
            for (uint64_t k = 0; k < op->put.n; k++) if (op->put.e[k].kind == VAC_FILE) vac_map_put(&m, op->put.e[k].path, k);
            for (uint64_t k = 0; k < op->put.n; k++) if (op->put.e[k].kind == VAC_HARDLINK) op->put.e[k].in = *vac_map_get(&m, op->put.e[k].target);
            vac_map_free(&m);
        }
    }
    if (!rc) {
        VakFlush f = {a, 0, 0, 0};
        vap_begin(&j, o, NULL, total, report);
        rc = vap_run(&j, in, nin, vak_flush, &f, err, errlen);
        if (!rc) rc = vak_flush(&f, &j, err, errlen);
    }
    if (!rc) {
        vak_done(&op->put, in, report);
        for (uint64_t k = 0; k < nin; k++) dropped |= in[k].rc && in[k].n > VAC_PIECE;
        for (uint64_t k = 0; k < nin && src; k++) if (in[k].rc) rc = vu_fail(err, errlen, in[k].rc, "'%s': %s", in[k].name, in[k].why ? in[k].why : "damaged");      /* from an archive: all or nothing */
    }
    if (!rc) {
        for (uint64_t k = 0; k < op->put.n; k++) { VaoEnt *e = &op->put.e[k]; if (e->content >= VAC_NEW) e->content = e->content - VAC_NEW + 1; }      /* they are in the file: the first id of a new archive is 1 */
        if (report) report->packed += j.packed;
        rc = vao_do(a, op, NULL, NULL, err, errlen);
        op = NULL;
    }
    if (!rc && dropped) rc = vac_clean(a, NULL, err, errlen);         /* the pieces of a large file that changed while it was read */
    VacInfo room;
    const int spare = !rc && !vac_info(a, &room, NULL, 0) && room.size <= VAK_SMALL && room.dead > room.size / 8;
    if (a) { char e[200]; const int r = vac_close(a, e, sizeof e); if (!rc && r) rc = vu_fail(err, errlen, r, "%s", e); }
    if (in) vap_in_free(in, nin);
    /* a small archive: what its making left behind, one old index for each step, can be more than all that is in it. So it is given back, before the proof */
    if (!rc && spare) {
        d = NULL; rc = vdb_open(tmp, &dopt, &d, err, errlen);
        if (!rc) rc = vdb_vacuum(d, NULL, err, errlen);
        if (d) { char e[200]; const int r = vdb_close(d, e, sizeof e); if (!rc && r) rc = vu_fail(err, errlen, r, "%s", e); }
    }
    vao_free(op); vap_free(&j);
    /* the proof: from the file, as somebody else would read it */
    if (!rc) {
        VacReport r = {0};
        how.flags = 0; a = NULL;
        rc = vac_open(tmp, &how, &a, err, errlen);
        if (!rc) rc = vac_test(a, NULL, NULL, &r, err, errlen);
        if (!rc && src) {
            const VaxIndex *x = vac_ix(src), *y = vac_ix(a);
            rc = x->nfile == y->nfile && x->nfolder == y->nfolder ? VU_OK : VU_E_OTHER;
            for (uint64_t k = 0; k < x->nfile && !rc; k++) {
                char *path = vax_path_of(x, x->file[k].folder, x->file[k].name);
                uint64_t folder, file;
                if (vax_path(y, path, &folder, &file, err, errlen) || file == VAC_NONE) rc = VU_E_OTHER;
                else if (x->file[k].content) { const VaxContent *p = vax_content(x, x->file[k].content), *q = vax_content(y, y->file[file].content); if (!q || p->size != q->size || p->check != q->check) rc = VU_E_OTHER; }
                free(path);
            }
            if (rc) vu_fail(err, errlen, rc, "the new archive is not the same as the old one: it was not kept");
        }
        vac_report_free(&r);
        if (a) { char e[200]; vac_close(a, e, sizeof e); }
    }
    if (rc) vak_unlink(tmp);
    return rc;
}
static int vak_place(const char *tmp, const char *file, char *err, size_t errlen) {      /* gets its name in one step, and never in the place of another file */
    int rc = VU_OK;
    if (name_gate(file) || sys_link(tmp, file)) {
        V9Stat st;
        if (errno == EEXIST || !vak_lstat(file, &st)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: there already", file);
        else if (name_gate(file) || sys_rename(tmp, file)) rc = vu_fail(err, errlen, sys_classify(errno), "%s: %s", file, sys_strerror(errno));      /* a disk without hard links */
    }
    vak_unlink(tmp);
    return rc;
}
static int vaf_create(const char *src, const char *file, const VacPack *o, VacReport *report, char *err, size_t errlen);
int vac_create(const char *dir, const char *file, const VacPack *o, VacReport *report, char *err, size_t errlen) {
    VU_ERR;
    V9Stat st;
    if (!dir || !file || !*file) return vu_fail(err, errlen, VU_E_ARG, "a folder and the name of the archive are needed");
    if (vcol_name_free(file, err, errlen)) return VU_E_ARG;
    if (o && o->flags & VAC_FEC) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "an archive cannot have repair bytes yet");
    if (!vak_lstat(file, &st)) return vu_fail(err, errlen, VU_E_EXISTS, "%s: there already", file);
    if (v9_stat(dir, &st)) return vu_fail(err, errlen, sys_classify(errno), "%s: %s", dir, sys_strerror(errno));
    if (!V9_ISDIR(st.st_mode)) return vaf_create(dir, file, o, report, err, errlen);      /* a .zip or .tar */
    char *tmp = tmp_name(file, "new"), *in = vac_join(dir, "");
    if (sys_is_link(dir)) { char *t = vac_join(dir, "."); free(in); in = t; }      /* the folder it leads to */
    int rc = vak_make(tmp, in, NULL, o, report, err, errlen);
    if (!rc) rc = vak_place(tmp, file, err, errlen);
    free(tmp); free(in);
    return vao_done(rc, err, errlen);
}
int vac_repack(const char *file, const char *into, const VacPack *o, char *err, size_t errlen) {
    VU_ERR;
    V9Stat st;
    if (into && !vak_lstat(into, &st)) return vu_fail(err, errlen, VU_E_EXISTS, "%s: there already", into);
    VacOpen how;
    memset(&how, 0, sizeof how);
    if (o) { how.limits = o->limits; how.threads = o->threads; }
    Vac *a = NULL;
    int rc = vcol_name_free(into ? into : file, err, errlen) ? VU_E_ARG : vac_open(file, &how, &a, err, errlen);
    if (rc) return rc;
    if ((rc = vac_hold(a, 1, err, errlen)) < 0) { char e[200]; vac_close(a, e, sizeof e); return rc; }
    char *tmp = tmp_name(into ? into : file, "new");
    rc = vak_make(tmp, NULL, a, o, NULL, err, errlen);
    const uint64_t change = a->ix.change;
    vac_let(a);
    { char e[200]; vac_close(a, e, sizeof e); }
    if (!rc && into) rc = vak_place(tmp, into, err, errlen);
    else if (!rc) {                                                   /* under the writers' lock, and only when nobody has changed it meanwhile */
        Vdb *d = NULL;
        VdbOpt p;
        VaxHead h;
        char e[200];
        memset(&p, 0, sizeof p);
        p.idle_ms = UINT32_MAX;
        rc = vdb_open(file, &p, &d, err, errlen);
        if (!rc) rc = vax_use(d, err, errlen);
        if (!rc) rc = vdb_begin(d, 1, err, errlen);
        if (!rc) rc = vax_head(d, &h, err, errlen);
        if (!rc && h.change != change) rc = vu_fail(err, errlen, VU_E_CONFLICT, "the archive was changed meanwhile: it stays as it is");
        if (!rc && (v9_stat(file, &st) || chmod(tmp, st.st_mode & 0777) || rename_held(tmp, file))) rc = vu_fail(err, errlen, sys_classify(errno), "%s: %s", file, sys_strerror(errno));
        if (d) { vdb_rollback(d, NULL, e, sizeof e); vdb_close(d, e, sizeof e); }
        vak_unlink(tmp);
    }
    free(tmp);
    return vao_done(rc, err, errlen);
}

/* ================================================================ 7. seeing */

/* everything in a folder, a folder before what is in it, names by their bytes. depth 0: all */
static int vav_walk(const VaxIndex *ix, uint64_t folder, const char *path, uint32_t depth, int (*see)(void *who, const char *path, uint64_t folder, uint64_t file), void *who) {
    const uint64_t *by = ((const VaxHold *)ix->hold)->by_name;
    uint64_t a = 0, b = ix->nfolder, f = 0, g = ix->nfile;
    while (a < b) { const uint64_t m = (a + b) / 2; if (ix->folder[by[m]].parent < folder) a = m + 1; else b = m; }
    while (f < g) { const uint64_t m = (f + g) / 2; if (ix->file[m].folder < folder) f = m + 1; else g = m; }
    int r = 0;
    while (!r) {
        const VaxFolder *x = a < ix->nfolder && ix->folder[by[a]].parent == folder ? &ix->folder[by[a]] : NULL;
        const VaxFile *y = f < ix->nfile && ix->file[f].folder == folder ? &ix->file[f] : NULL;
        if (!x && !y) break;
        const int first = x && (!y || strcmp(x->name, y->name) < 0);
        char *p = vac_join(path, first ? x->name : y->name);
        if (first) { r = see(who, p, x->id, VAC_NONE); if (!r && depth != 1) r = vav_walk(ix, x->id, p, depth ? depth - 1 : 0, see, who); a++; }
        else { r = see(who, p, folder, f); f++; }
        free(p);
    }
    return r;
}
static void vav_entry(const VaxIndex *ix, const char *path, uint64_t folder, uint64_t file, VacEntry *e) {
    memset(e, 0, sizeof *e);
    e->path = path; e->uid = e->gid = -1;
    if (file == VAC_NONE) { const VaxFolder *f = vax_folder(ix, folder); e->kind = VAC_FOLDER; e->mode = f->mode; e->mtime = f->mtime; return; }
    const VaxFile *f = &ix->file[file];
    e->kind = f->kind; e->mode = f->mode; e->mtime = f->mtime; e->content = f->content; e->target = f->target; e->uid = f->uid; e->gid = f->gid;
    if (f->content) e->size = vax_content(ix, f->content)->size;
}
int vac_stat(Vac *a, const char *path, VacEntry *out, char *err, size_t errlen) {
    VU_ERR;
    if (!a || !path || !out) return vu_fail(err, errlen, VU_E_ARG, "no archive, no path, or no place for the answer");
    uint64_t folder, file;
    const int rc = vax_path(vac_ix(a), path, &folder, &file, err, errlen);
    if (rc) return rc;
    VacEntry e;
    vav_entry(vac_ix(a), path, folder, file, &e);
    const size_t n = strlen(path) + 1, m = e.target ? strlen(e.target) + 1 : 0;
    char *t = (char *)box_xmalloc(n + m);
    memcpy(t, path, n);
    if (m) memcpy(t + n, e.target, m);
    free(a->said);
    a->said = t; e.path = t; if (m) e.target = t + n;
    *out = e;
    return VU_OK;
}
typedef struct { const VaxIndex *ix; VacSee see; void *who; const char *pattern; int whole; } VavList;
static int vav_list(void *who, const char *path, uint64_t folder, uint64_t file) { const VavList *l = (const VavList *)who; VacEntry e; vav_entry(l->ix, path, folder, file, &e); return l->see(l->who, &e); }
int vac_list(Vac *a, const char *path, uint32_t depth, VacSee see, void *who, char *err, size_t errlen) {
    VU_ERR;
    if (!a || !see) return vu_fail(err, errlen, VU_E_ARG, "no archive is open");
    uint64_t folder, file;
    if (!path) path = "";
    const int rc = vax_path(vac_ix(a), path, &folder, &file, err, errlen);
    if (rc) return rc;
    VavList l = {vac_ix(a), see, who, NULL, 0};
    if (file != VAC_NONE) vav_list(&l, path, folder, file);
    else vav_walk(l.ix, folder, path, depth, vav_list, &l);
    return VU_OK;
}
/* '*': any bytes but '/'; '**': any; '?': one character. The last star is remembered of each kind: no more than length x length steps */
static int vav_fits(const char *p, const char *s) {
    const char *one = NULL, *ones = NULL, *all = NULL, *alls = NULL;
    while (*s) {
        if (p[0] == '*' && p[1] == '*') { while (*p == '*') p++; all = p; alls = s; one = NULL; continue; }
        if (*p == '*') { one = ++p; ones = s; continue; }
        if (*p == '?' && *s != '/') { p++; s++; while (((uint8_t)*s & 0xC0) == 0x80) s++; continue; }
        if (*p == *s && *p != '?') { p++; s++; continue; }
        if (one && *ones != '/') { p = one; s = ++ones; continue; }
        if (all) { one = NULL; p = all; s = ++alls; continue; }
        return 0;
    }
    while (*p == '*') p++;
    return !*p;
}
static int vav_find(void *who, const char *path, uint64_t folder, uint64_t file) {
    const VavList *l = (const VavList *)who;
    return vav_fits(l->pattern, l->whole ? path : vac_base(path)) ? vav_list(who, path, folder, file) : 0;
}
int vac_find(Vac *a, const char *pattern, VacSee see, void *who, char *err, size_t errlen) {
    VU_ERR;
    if (!a || !see || !pattern) return vu_fail(err, errlen, VU_E_ARG, "no archive or no pattern");
    VavList l = {vac_ix(a), see, who, pattern, strchr(pattern, '/') != NULL || strstr(pattern, "**") != NULL};
    vav_walk(l.ix, 1, "", 0, vav_find, &l);
    return VU_OK;
}
/* the content behind a path. Symbolic links are followed inside the archive */
static int vav_follow(const VaxIndex *ix, const char *path, const VaxContent **out, char *err, size_t errlen) {
    char *left = vac_dup(path), *at = vac_dup("");                    /* at: a real folder, left: what is still to go */
    int rc = VU_OK, links = 0;
    uint64_t folder, file;
    *out = NULL;
    while (!rc) {
        char *p = left;
        while (*p == '/') p++;
        if (!*p) { rc = vu_fail(err, errlen, VU_E_ARG, "'%s' is a folder", path); break; }
        char *q = strchr(p, '/');
        char *name = q ? vac_dupn(p, (uint64_t)(q - p)) : vac_dup(p), *rest = vac_dup(q ? q + 1 : "");
        if (!strcmp(name, "..")) {
            if (!*at) rc = vu_fail(err, errlen, VU_E_PERM, "'%s' leads out of the archive", path);
            else { char *z = strrchr(at, '/'); if (z) *z = 0; else *at = 0; }
        } else if (strcmp(name, ".")) {
            char *next = vac_join(at, name);
            rc = vax_path(ix, next, &folder, &file, err, errlen);
            if (!rc && file == VAC_NONE) { free(at); at = next; next = NULL; }
            else if (!rc && ix->file[file].kind == VAC_SYMLINK) {
                const char *t = ix->file[file].target;
                if (++links > 40) rc = vu_fail(err, errlen, VU_E_LIMIT, "'%s': more than 40 links", path);
                else if (*t == '/') rc = vu_fail(err, errlen, VU_E_PERM, "'%s' leads out of the archive, to %s", path, t);
                else { char *z = vac_join(t, rest); free(rest); rest = z; }
            } else if (!rc) {
                if (*rest) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "'%s' is not there: '%s' is a file", path, next);
                else *out = vax_content(ix, ix->file[file].content);
            }
            free(next);
        }
        free(left); free(name);
        left = rest;
        if (*out) break;
    }
    free(left); free(at);
    return rc;
}
typedef struct { VacSink sink; void *who; int rc; char *err; size_t errlen; int stopped; } VavShow;
static int vav_show(void *who, uint64_t k, const uint8_t *p, uint64_t n, uint64_t at, int last, int rc, const char *why) {
    VavShow *s = (VavShow *)who;
    (void)k; (void)at; (void)last;
    if (rc) { s->rc = vu_fail(s->err, s->errlen, rc, "%s", why); return 0; }
    if (n && s->sink(s->who, p, n)) { s->stopped = 1; return 1; }
    return 0;
}
static int vac_show_go(Vac *a, const char *path, uint64_t from, uint64_t count, VacSink sink, void *who, char *err, size_t errlen) {
    VU_ERR;
    if (!a || !path || !sink) return vu_fail(err, errlen, VU_E_ARG, "no archive, no path, or nobody to take the bytes");
    const VaxContent *c;
    int rc = vav_follow(vac_ix(a), path, &c, err, errlen);
    if (rc || from >= c->size || !count) return rc;
    if (a->l.memory != VAC_NONE && vag_beside(vac_ix(a), c) > a->l.memory) return vu_fail(err, errlen, VU_E_LIMIT, "'%s' needs more memory than the limit", path);
    VavShow s = {sink, who, 0, err, errlen, 0};
    const uint64_t to = count < c->size - from ? from + count : c->size;
    /* what is made as a whole (packed files) is made once and not for each window */
    const uint64_t window = vag_beside(vac_ix(a), c) && c->size <= a->l.memory / 2 ? c->size : 16ull << 20;
    rc = vag_large(a, c, 0, window, vav_show, &s, from, to, err, errlen);
    return s.rc ? s.rc : s.stopped ? vu_fail(err, errlen, VU_E_OTHER, "stopped by the caller") : rc;
}
int vac_show(Vac *a, const char *path, uint64_t from, uint64_t count, VacSink sink, void *who, char *err, size_t errlen) {
    VU_ERR;
    if (!a) return vu_fail(err, errlen, VU_E_ARG, "no archive is open");
    int rc = vac_hold(a, 0, err, errlen);
    if (rc < 0) return rc;
    rc = vac_show_go(a, path, from, count, sink, who, err, errlen);
    vac_let(a);
    return rc;
}
typedef struct { uint8_t *p; uint64_t n; } VavInto;
static int vav_into(void *who, const uint8_t *p, uint64_t n) { VavInto *t = (VavInto *)who; memcpy(t->p + t->n, p, (size_t)n); t->n += n; return 0; }
int vac_read(Vac *a, const char *path, uint64_t from, void *buf, uint64_t count, uint64_t *got, char *err, size_t errlen) {
    VU_ERR;
    if (got) *got = 0;
    if (count && !buf) return vu_fail(err, errlen, VU_E_ARG, "no place for the bytes");
    if (count == VAC_NONE) return vu_fail(err, errlen, VU_E_ARG, "the size of the place is needed");
    VavInto t = {(uint8_t *)buf, 0};
    const int rc = vac_show(a, path, from, count, vav_into, &t, err, errlen);
    if (!rc && got) *got = t.n;
    return rc;
}

/* ---- searching. Lines are handed out from a buffer that holds the end of the last piece */
typedef struct { const char *path, *text; uint64_t len; int flags; int (*hit)(void *who, const VacHit *h); void *who; int stop, skip; uint8_t *b; uint64_t n, cap, base, line; const uint8_t *low; } VavGrep;
static inline uint8_t vav_low(uint8_t c) { return c >= 'A' && c <= 'Z' ? (uint8_t)(c + 32) : c; }
static const uint8_t *vav_seek(const VavGrep *g, const uint8_t *p, uint64_t n) {
    if (n < g->len) return NULL;
    if (!(g->flags & VAC_GREP_NOCASE)) return (const uint8_t *)v9_memmem(p, (size_t)n, g->text, (size_t)g->len);
    for (uint64_t k = 0; k + g->len <= n; k++) {
        if (vav_low(p[k]) != g->low[0]) continue;
        uint64_t q = 1;
        while (q < g->len && vav_low(p[k + q]) == g->low[q]) q++;
        if (q == g->len) return p + k;
    }
    return NULL;
}
enum { VAV_KEEP = 65536, VAV_LINE = 1 << 20 };                        /* bytes around a hit; a longer line is searched in pieces */
static void vav_lines(VavGrep *g, int last) {                         /* the whole lines in the buffer; the rest stays for the next piece */
    uint64_t at = 0;
    while (at < g->n && !g->stop) {
        const uint8_t *e = (const uint8_t *)memchr(g->b + at, '\n', (size_t)(g->n - at));
        uint64_t end = e ? (uint64_t)(e - g->b) : g->n;
        const int cut = !e && !last;
        if (cut && g->n - at < VAV_LINE + g->len) break;
        const uint8_t *h = vav_seek(g, g->b + at, end - at);
        if (h) {
            const uint64_t x = (uint64_t)(h - g->b);
            uint64_t stop = end > at && e && g->b[end - 1] == '\r' ? end - 1 : end;
            if (stop < x + g->len) stop = x + g->len;
            uint64_t lo = at, hi = stop;
            if (hi - lo > VAV_KEEP) { if (x - lo > VAV_KEEP / 2) lo = x - VAV_KEEP / 2; if (hi - lo > VAV_KEEP) hi = lo + VAV_KEEP; if (hi < x + g->len) hi = x + g->len; }
            const VacHit v = {g->path, g->line, g->base + x, (const char *)g->b + lo, hi - lo};
            if (g->hit(g->who, &v)) g->stop = 1;
        }
        if (cut) { at = end - (g->len - 1); if (h) at = end; break; } /* a hit may lie across the cut */
        at = end + (e != NULL);
        if (e) g->line++;
    }
    if (at && g->n > at) memmove(g->b, g->b + at, (size_t)(g->n - at));
    g->n -= at; g->base += at;
}
static int vav_grep_sink(void *who, const uint8_t *p, uint64_t n) {
    VavGrep *g = (VavGrep *)who;
    if (!g->base && !g->n && !(g->flags & VAC_GREP_BINARY) && memchr(p, 0, (size_t)(n < 65536 ? n : 65536))) { g->skip = 1; return 1; }
    if (g->n + n > g->cap) { g->cap = 2 * (g->n + n); uint8_t *t = (uint8_t *)box_xmalloc((size_t)g->cap); if (g->n) memcpy(t, g->b, (size_t)g->n); free(g->b); g->b = t; }
    memcpy(g->b + g->n, p, (size_t)n); g->n += n;
    vav_lines(g, 0);
    return g->stop;
}
typedef struct { Vac *a; VavGrep g; int rc; char *err; size_t errlen; } VavGrepAll;
static int vav_grep_one(void *who, const char *path, uint64_t folder, uint64_t file) {
    VavGrepAll *x = (VavGrepAll *)who;
    (void)folder;
    if (file == VAC_NONE || vac_ix(x->a)->file[file].kind != VAC_FILE) return 0;      /* a hard link is the same file */
    x->g.path = path; x->g.n = x->g.base = 0; x->g.line = 1; x->g.skip = 0;
    x->rc = vac_show(x->a, path, 0, VAC_NONE, vav_grep_sink, &x->g, x->err, x->errlen);
    if (x->g.skip || x->g.stop) x->rc = VU_OK;
    if (!x->rc && !x->g.skip && !x->g.stop) vav_lines(&x->g, 1);
    return x->rc || x->g.stop;
}
static int vac_grep_go(Vac *a, const char *path, const char *text, uint64_t len, int flags, int (*hit)(void *who, const VacHit *h), void *who, char *err, size_t errlen) {
    VU_ERR;
    if (!a || !text || !len || !hit || len > VAV_KEEP) return vu_fail(err, errlen, VU_E_ARG, "a text of 1 to %d bytes is needed", (int)VAV_KEEP);
    if (memchr(text, '\n', (size_t)len)) return vu_fail(err, errlen, VU_E_ARG, "lines are searched one by one: the text cannot have the end of one in it");
    uint64_t folder, file;
    if (!path) path = "";
    int rc = vax_path(vac_ix(a), path, &folder, &file, err, errlen);
    if (rc) return rc;
    uint8_t *low = (uint8_t *)vac_dupn(text, len);
    for (uint64_t k = 0; k < len; k++) low[k] = vav_low(low[k]);
    VavGrepAll x = {.a = a, .g = {.text = text, .len = len, .flags = flags, .hit = hit, .who = who, .low = low}, .err = err, .errlen = errlen};
    if (file != VAC_NONE) vav_grep_one(&x, path, folder, file);
    else vav_walk(vac_ix(a), folder, path, 0, vav_grep_one, &x);
    free(low); free(x.g.b);
    return vao_done(x.rc, err, errlen);
}
int vac_grep(Vac *a, const char *path, const char *text, uint64_t len, int flags, int (*hit)(void *who, const VacHit *h), void *who, char *err, size_t errlen) {
    VU_ERR;
    if (!a) return vu_fail(err, errlen, VU_E_ARG, "no archive is open");
    int rc = vac_hold(a, 0, err, errlen);
    if (rc < 0) return rc;
    rc = vac_grep_go(a, path, text, len, flags, hit, who, err, errlen);
    vac_let(a);
    return rc;
}

/* ================================================================ 8. taking out */

typedef struct { char *rel; uint64_t folder, file; int bad; } VatEnt; /* rel: below the target folder. bad: it is not written */
typedef struct {
    Vac *a; const VaxIndex *ix; const VacOut *o; const char *dir;
    VatEnt *e; uint64_t n, cap;
    VacMap place;                                                     /* rel -> entry */
    VacReport *r; pthread_mutex_t mu;
    uint64_t *of;                                                     /* of each content that is written: its first entry, and next: the others with it */
    uint64_t *next;
    int fd; uint64_t large;                                           /* the file that comes in pieces */
    char *tmp;
} Vat;
static void vat_note(Vat *t, const char *rel, int code, const char *f, ...) {
    char w[400];
    va_list v;
    va_start(v, f); vsnprintf(w, sizeof w, f, v); va_end(v);
    pthread_mutex_lock(&t->mu);
    vac_note(t->r, rel, code, "%s", w);
    pthread_mutex_unlock(&t->mu);
}
typedef struct { Vat *t; uint64_t cut; } VatAdd;                      /* cut: so many bytes in front of each path are left away */
static int vat_add(void *who, const char *path, uint64_t folder, uint64_t file) {
    VatAdd *w = (VatAdd *)who;
    Vat *t = w->t;
    const char *rel = path + w->cut;
    const uint64_t *at = vac_map_get(&t->place, rel);
    if (at) {                                                         /* asked for twice; or, with VAC_FLAT, another one with the same name */
        const VatEnt *e = &t->e[*at];
        if (e->file != file || e->folder != folder) vac_note(t->r, path, VU_E_EXISTS, "another file with this name was asked for too");
        return 0;
    }
    vac_map_put(&t->place, rel, t->n);
    VAC_PUSH(t->e, t->n, t->cap, ((VatEnt){vac_dup(rel), folder, file, 0}));
    return 0;
}
static int vat_name_ok(const char *rel) {
    for (const char *p = rel; ; ) { const char *q = strchr(p, '/'); const uint64_t n = q ? (uint64_t)(q - p) : strlen(p); if (!vax_name_ok(p, n) || !vax_name_here(p, n)) return 0; if (!q) return 1; p = q + 1; }
}
static void vat_times(const char *path, int64_t ns, int link) {
    int64_t s = ns / 1000000000, r = ns % 1000000000;
    if (r < 0) { r += 1000000000; s--; }
#ifdef _WIN32
    if (link) return;
    struct _utimbuf u = {(time_t)s, (time_t)s};
    wchar_t *w = sys_wide(path);
    if (w) { _wutime(w, &u); free(w); }
#else
    const struct timespec t[2] = {{(time_t)s, (long)r}, {(time_t)s, (long)r}};
    (void)!utimensat(AT_FDCWD, path, t, link ? AT_SYMLINK_NOFOLLOW : 0);
#endif
}
/* rights, owner, attributes and time of a file that has another name still, or is new and ours */
static void vat_finish(Vat *t, const char *path, const char *rel, const VaxFile *f, int fd) {
#ifndef _WIN32
    const uint32_t keep = t->o->flags & VAC_SETUID ? 07777 : 0777;
    if (t->o->flags & VAC_RESTORE) {
        if ((f->uid >= 0 || f->gid >= 0) && fchown(fd, f->uid >= 0 ? (uid_t)f->uid : (uid_t)-1, f->gid >= 0 ? (gid_t)f->gid : (gid_t)-1)) vat_note(t, rel, VU_E_PERM, "owner: %s", strerror(errno));
#if defined(__linux__)
        for (uint64_t k = 0; f->xattr && k < f->nxattr; ) {
            const char *name = (const char *)f->xattr + k;
            const uint64_t n = strnlen(name, (size_t)(f->nxattr - k));
            if (n + 5 > f->nxattr - k) break;
            const uint32_t z = vax_g32(f->xattr + k + n + 1);
            if (z > f->nxattr - k - n - 5) break;
            if (fsetxattr(fd, name, f->xattr + k + n + 5, z, 0)) vat_note(t, rel, VU_E_PERM, "attribute %.200s: %s", name, strerror(errno));
            k += n + 5 + z;
        }
#endif
        if (fchmod(fd, f->mode & keep)) vat_note(t, rel, VU_E_PERM, "rights: %s", strerror(errno));
    } else if (f->mode & keep & 07000 && fchmod(fd, f->mode & keep)) vat_note(t, rel, VU_E_PERM, "rights: %s", strerror(errno));
#else
    (void)t; (void)rel; (void)f; (void)fd;
#endif
    (void)path;
}
static const char *vat_kept(const char *path) { return name_kind(path) == NAME_PACKAGE ? NAME_SAYS_PACKAGE : NAME_SAYS_CONFIG; }
/* tmp gets its name; without VAC_OVER never in the place of another file */
static int vat_named(const char *tmp, const char *path, int flags) {
    V9Stat st;
    if (flags & VAC_OVER) return sys_rename(tmp, path);
    if (!sys_link(tmp, path)) { sys_unlink(tmp); return 0; }
    if (errno == EEXIST || !vak_lstat(path, &st)) { errno = EEXIST; return -1; }
    return sys_rename(tmp, path);                                     /* a disk without hard links */
}
static int vat_open(Vat *t, const VatEnt *e, char **path, char **tmp) {      /* -> fd. With VAC_OVER into a file beside it */
    const VaxFile *f = &t->ix->file[e->file];
    *path = vac_join(t->dir, e->rel); *tmp = NULL;
    const int over = (t->o->flags & VAC_OVER) != 0 || name_kind(*path);      /* a kept name only when all of it is there and is of that kind */
    if (over) *tmp = tmp_name(*path, "new");
    const int fd = sys_open(over ? *tmp : *path, O_WRONLY | O_CREAT | O_EXCL | O_BINARY | O_CLOEXEC | O_NOFOLLOW, (int)(f->mode & 0777) | 0200);
    if (fd < 0) { const int no = errno; vat_note(t, e->rel, no == EEXIST ? VU_E_EXISTS : sys_classify(no), "%s", no == EEXIST ? "it is there already" : sys_strerror(no)); }
    return fd;
}
static void vat_close(Vat *t, const VatEnt *e, int fd, char *path, char *tmp, int bad) {      /* takes the names */
    const VaxFile *f = &t->ix->file[e->file];
    const char *now = tmp ? tmp : path;
    if (fd >= 0) {
        if (!bad && !name_fits(now, path)) { vat_note(t, e->rel, VU_E_ARG, "%s", vat_kept(path)); bad = 1; }
        if (!bad) vat_finish(t, now, e->rel, f, fd);
#ifndef _WIN32
        struct stat st;                                               /* it was opened writable for us: that goes unless the archive says so */
        if (!bad && !(t->o->flags & VAC_RESTORE) && !(f->mode & 0200) && !fstat(fd, &st)) (void)!fchmod(fd, st.st_mode & 07577);
#endif
        if (v9_close_fd(fd) && !bad) { vat_note(t, e->rel, sys_classify(errno), "%s", sys_strerror(errno)); bad = 1; }
        if (bad) sys_unlink(now);
        else {
            vat_times(now, f->mtime, 0);
            if (tmp && vat_named(tmp, path, t->o->flags)) { vat_note(t, e->rel, sys_classify(errno), "%s", sys_strerror(errno)); sys_unlink(tmp); bad = 1; }
        }
        if (!bad) { pthread_mutex_lock(&t->mu); if (t->r) { t->r->files++; t->r->bytes += vax_content(t->ix, f->content)->size; } pthread_mutex_unlock(&t->mu); }
    } else bad = 1;
    ((VatEnt *)(uintptr_t)e)->bad = bad;
    free(path); free(tmp);
}
static int vat_put(int fd, const uint8_t *p, uint64_t n) {
    while (n) {
        const int64_t m = v9_write(fd, p, n > 1u << 30 ? 1u << 30 : (size_t)n);
        if (m < 0) { if (errno == EINTR) continue; return -1; }
        p += m; n -= (uint64_t)m;
    }
    return 0;
}
static int vat_write(void *who, uint64_t k, const uint8_t *p, uint64_t n, uint64_t at, int last, int rc, const char *why) {
    Vat *t = (Vat *)who;
    for (uint64_t q = t->of[k]; q != VAC_NONE; q = t->next[q]) {      /* the same bytes may be several files; a large one comes once for each */
        VatEnt *e = &t->e[q];
        if (e->bad) continue;
        if (!at && last) {                                            /* all at once: from several threads */
            if (rc) { vat_note(t, e->rel, rc, "%s", why); e->bad = 1; continue; }
            char *path, *tmp;
            const int fd = vat_open(t, e, &path, &tmp);
            int bad = fd < 0;
            if (!bad && vat_put(fd, p, n)) { vat_note(t, e->rel, sys_classify(errno), "%s", sys_strerror(errno)); bad = 1; }
            vat_close(t, e, fd, path, tmp, bad);
            continue;
        }
        if (q != t->of[k]) break;                                     /* pieces: the first; the others are copies of it, see vac_get */
        char *path = NULL;
        if (!at) { t->fd = rc ? -1 : vat_open(t, e, &path, &t->tmp); free(path); if (t->fd < 0) { e->bad = 1; break; } }
        if (t->fd < 0) break;
        int bad = rc != 0;
        if (rc) vat_note(t, e->rel, rc, "%s", why);
        else if (vat_put(t->fd, p, n)) { vat_note(t, e->rel, sys_classify(errno), "%s", sys_strerror(errno)); bad = 1; }
        if (bad || last) { vat_close(t, e, t->fd, vac_join(t->dir, e->rel), t->tmp, bad); t->fd = -1; t->tmp = NULL; }
        break;
    }
    return 0;
}
/* a link may lead out when its target is absolute, or goes further up than its own place, or goes up after a name: that name may be a link itself */
static int vat_leads_out(const char *rel, const char *target) {
    uint32_t deep = 0;
    int named = 0;
    if (*target == '/' || *target == '\\' || (target[0] && target[1] == ':')) return 1;
    for (const char *p = rel; *p; p++) deep += *p == '/';
    for (const char *p = target; *p; ) {
        const char *q = p;
        while (*q && *q != '/') q++;
        if (q - p == 2 && p[0] == '.' && p[1] == '.') { if (named || !deep) return 1; deep--; }
        else if (q != p && !(q - p == 1 && *p == '.')) named = 1;
        p = *q ? q + 1 : q;
    }
    return 0;
}
static int vat_mkdirs(const char *dir, char *err, size_t errlen) {    /* the target folder and those above it */
    char *t = vac_dup(dir);
    int rc = VU_OK;
    for (char *p = t + 1; *t && !rc; p++) {
        if (*p && *p != '/') continue;
        const char c = *p;
        *p = 0;
        V9Stat st;
        if (v9_stat(t, &st) && sys_mkdir(t, 0777) && errno != EEXIST) rc = vu_fail(err, errlen, sys_classify(errno), "%s: %s", t, sys_strerror(errno));
        *p = c;
        if (!c) break;
    }
    if (!rc) { V9Stat st; if (v9_stat(dir, &st) || !V9_ISDIR(st.st_mode)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: this is no folder", dir); }
    free(t);
    return rc;
}
static int vat_place(Vat *t, VatEnt *e, const char *path) {           /* 1: a link may come here. What is there goes, with VAC_OVER */
    V9Stat st;
    if (vak_lstat(path, &st)) return 1;
    if (!(t->o->flags & VAC_OVER)) vat_note(t, e->rel, VU_E_EXISTS, "it is there already");
    else if (V9_ISDIR(st.st_mode) && !sys_is_link(path)) vat_note(t, e->rel, VU_E_EXISTS, "a folder is there");
    else return 1;
    e->bad = 1;
    return 0;
}
static int vac_get_go(Vac *a, const char *const *paths, uint64_t n, const char *dir, const VacOut *o, VacReport *report, char *err, size_t errlen) {
    VU_ERR;
    static const VacOut none = {0};
    if (!a || !dir || !*dir || (n && !paths)) return vu_fail(err, errlen, VU_E_ARG, "an archive and a folder are needed");
    Vat t;
    memset(&t, 0, sizeof t);
    t.a = a; t.ix = vac_ix(a); t.o = o ? o : &none; t.dir = dir; t.r = report; t.fd = -1;
    int rc = VU_OK;
    static const char *const root[1] = {""};
    if (!n) { paths = root; n = 1; }
    for (uint64_t k = 0; k < n && !rc; k++) {                         /* all of them are there, before anything is written */
        uint64_t folder, file;
        rc = vax_path(t.ix, paths[k] ? paths[k] : "", &folder, &file, err, errlen);
    }
    if (rc) return rc;
    pthread_mutex_init(&t.mu, NULL);
    for (uint64_t k = 0; k < n; k++) {
        const char *p = paths[k] ? paths[k] : "";
        uint64_t folder, file;
        vax_path(t.ix, p, &folder, &file, err, errlen);
        VatAdd w = {&t, t.o->flags & VAC_FLAT ? (uint64_t)(vac_base(p) - p) : 0};
        for (const char *q = p; !(t.o->flags & VAC_FLAT) && (q = strchr(q, '/')); q++) {      /* the folders above it */
            char *up = vac_dupn(p, (uint64_t)(q - p));
            uint64_t uf, uu;
            if (!vax_path(t.ix, up, &uf, &uu, err, errlen)) vat_add(&w, up, uf, uu);
            free(up);
        }
        if (*p) vat_add(&w, p, folder, file);
        if (file == VAC_NONE) vav_walk(t.ix, folder, p, 0, vat_add, &w);
    }
    /* what the caller allows */
    const VacLimits l = vax_limits(&t.o->limits);
    uint64_t total = 0;
    if (t.n > l.files) rc = vu_fail(err, errlen, VU_E_LIMIT, "%llu files and folders: more than the limit", VU_U(t.n));
    for (uint64_t k = 0; k < t.n && !rc; k++) {
        const VaxFile *f = t.e[k].file == VAC_NONE ? NULL : &t.ix->file[t.e[k].file];
        const uint64_t z = f && f->content ? vax_content(t.ix, f->content)->size : 0;
        if (z > l.file) rc = vu_fail(err, errlen, VU_E_LIMIT, "'%s' has %llu bytes: more than the limit for a file", t.e[k].rel, VU_U(z));
        else if (z > l.total || total > l.total - z) rc = vu_fail(err, errlen, VU_E_LIMIT, "the files together have more than %llu bytes, the limit", VU_U(l.total));
        else total += z;
    }
    if (!rc) rc = vat_mkdirs(dir, err, errlen);
    if (!rc) {
        /* folders: each after the one it is in. One that is a link on the disk is not walked through */
        VacMap no = {0};
        for (uint64_t k = 0; k < t.n; k++) {
            VatEnt *e = &t.e[k];
            char *up = vac_dupn(e->rel, (uint64_t)(vac_base(e->rel) - e->rel));
            if (*up) up[strlen(up) - 1] = 0;
            if (vac_map_get(&no, up)) { e->bad = 1; if (e->file == VAC_NONE) vac_map_put(&no, e->rel, 1); free(up); continue; }
            free(up);
            if (!vat_name_ok(e->rel)) { vac_note(report, e->rel, VU_E_UNSUPPORTED, "this system cannot have such a name"); e->bad = 1; if (e->file == VAC_NONE) vac_map_put(&no, e->rel, 1); continue; }
            if ((e->file == VAC_NONE || t.ix->file[e->file].kind == VAC_SYMLINK) && name_kind(e->rel)) {      /* files show it by their bytes */
                vac_note(report, e->rel, VU_E_ARG, "%s", vat_kept(e->rel)); e->bad = 1; if (e->file == VAC_NONE) vac_map_put(&no, e->rel, 1); continue;
            }
            if (e->file != VAC_NONE) continue;
            char *path = vac_join(dir, e->rel);
            V9Stat st;
            if (sys_mkdir(path, 0777)) {
                const int why = errno;
                if (why != EEXIST || sys_is_link(path) || vak_lstat(path, &st) || !V9_ISDIR(st.st_mode)) {
                    vac_note(report, e->rel, why == EEXIST ? VU_E_EXISTS : sys_classify(why), "%s", why == EEXIST ? "something is there that is no folder: what belongs into it is left out" : sys_strerror(why));
                    e->bad = 1; vac_map_put(&no, e->rel, 1);
                } else e->bad = t.o->flags & VAC_OVER ? 0 : 2;        /* 2: it was there: its rights and time stay */
            }
#ifndef _WIN32
            else if (!vak_lstat(path, &st) && (st.st_mode & 0700) != 0700) (void)!chmod(path, (st.st_mode & 07777) | 0700);
#endif
            free(path);
        }
        vac_map_free(&no);
        /* files, by their contents */
        const VaxContent **c = (const VaxContent **)box_xmalloc((size_t)(t.n + 1) * sizeof *c);
        uint64_t *slot = (uint64_t *)box_xmalloc((size_t)(t.ix->ncontent + 1) * 8), m = 0;
        t.of = (uint64_t *)box_xmalloc((size_t)(t.n + 1) * 8); t.next = (uint64_t *)box_xmalloc((size_t)(t.n + 1) * 8);
        for (uint64_t k = 0; k < t.ix->ncontent; k++) slot[k] = VAC_NONE;
        for (uint64_t k = 0; k < t.n; k++) {
            VatEnt *e = &t.e[k];
            t.next[k] = VAC_NONE;
            if (e->file == VAC_NONE || e->bad) continue;
            const VaxFile *f = &t.ix->file[e->file];
            if (f->kind == VAC_SYMLINK) continue;
            if (f->kind == VAC_HARDLINK) {                            /* made later when its file comes too; else it is a file of its own */
                uint64_t folder, file;
                char why[100];
                const uint64_t *z = vac_map_get(&t.place, f->target);
                if (z && !vax_path(t.ix, f->target, &folder, &file, why, sizeof why) && t.e[*z].file == file && !t.e[*z].bad && !name_kind(t.e[*z].rel)) continue;      /* a kept name may be refused later, and this file has another one */
            }
            const VaxContent *x = vax_content(t.ix, f->content);
            const uint64_t at = (uint64_t)(x - t.ix->content);
            const int large = x->size > (32ull << 20);                /* in pieces perhaps: once for each file */
            if (!large && slot[at] != VAC_NONE) { t.next[k] = t.of[slot[at]]; t.of[slot[at]] = k; continue; }
            slot[at] = m; t.of[m] = k; c[m++] = x;
        }
        const int was = a->threads;
        if (t.o->threads) a->threads = threads_for((int)t.o->threads);
        const uint64_t mem = a->l.memory;
        if (t.o->limits.memory) a->l.memory = t.o->limits.memory;
        rc = vag_each(a, c, m, vat_write, &t, t.o->go, t.o->who, err, errlen);
        a->threads = was; a->l.memory = mem;
        if (t.fd >= 0) { v9_close_fd(t.fd); if (t.tmp) sys_unlink(t.tmp); }
        free(t.tmp); free(c); free(slot);
        /* links last: nothing can be written through them */
        for (int hard = 1; hard >= 0 && !rc; hard--) for (uint64_t k = 0; k < t.n; k++) {
            VatEnt *e = &t.e[k];
            if (e->file == VAC_NONE || e->bad) continue;
            const VaxFile *f = &t.ix->file[e->file];
            char *path = vac_join(dir, e->rel);
            if (hard && f->kind == VAC_HARDLINK) {
                const uint64_t *z = vac_map_get(&t.place, f->target);
                const VatEnt *y = z ? &t.e[*z] : NULL;
                char *from = y ? vac_join(dir, y->rel) : NULL;
                uint64_t folder, file;
                char why[100];
                if (!y || vax_path(t.ix, f->target, &folder, &file, why, sizeof why) || y->file != file || name_kind(y->rel)) {}      /* it was written as a file */
                else if (y->bad) { vac_note(report, e->rel, VU_E_NOTFOUND, "its file '%s' was not written", f->target); }
                else if (!name_fits(from, path)) vac_note(report, e->rel, VU_E_ARG, "%s", vat_kept(path));
                else if (vat_place(&t, e, path)) {
                    if (t.o->flags & VAC_OVER) sys_unlink(path);
                    if (sys_link(from, path)) vac_note(report, e->rel, sys_classify(errno), "%s", sys_strerror(errno)); else if (report) report->files++;
                }
                free(from);
            } else if (!hard && f->kind == VAC_SYMLINK) {
                if (!(t.o->flags & VAC_LINKS_OUT) && vat_leads_out(e->rel, f->target)) vac_note(report, e->rel, VU_E_PERM, "the link may lead out of the folder, to %s: left out", f->target);
                else if (vat_place(&t, e, path)) {
#ifdef _WIN32
                    vac_note(report, e->rel, VU_E_UNSUPPORTED, "symbolic links are not made on this system");
#else
                    if (t.o->flags & VAC_OVER) sys_unlink(path);
                    if (symlink(f->target, path)) vac_note(report, e->rel, sys_classify(errno), "%s", sys_strerror(errno));
                    else {
                        if (report) report->files++;
                        if (t.o->flags & VAC_RESTORE && (f->uid >= 0 || f->gid >= 0) && lchown(path, f->uid >= 0 ? (uid_t)f->uid : (uid_t)-1, f->gid >= 0 ? (gid_t)f->gid : (gid_t)-1)) vac_note(report, e->rel, VU_E_PERM, "owner: %s", strerror(errno));
                        vat_times(path, f->mtime, 1);
                    }
#endif
                }
            }
            free(path);
        }
        /* rights and times of folders, the innermost first: writing into them has changed the time */
#ifndef _WIN32
        const mode_t mask = umask(0);
        umask(mask);
#endif
        for (uint64_t k = t.n; k-- && !rc; ) {
            const VatEnt *e = &t.e[k];
            if (e->file != VAC_NONE || e->bad) continue;
            const VaxFolder *f = vax_folder(t.ix, e->folder);
            char *path = vac_join(dir, e->rel);
#ifndef _WIN32
            const uint32_t keep = t.o->flags & VAC_SETUID ? 07777 : 0777;
            if (chmod(path, (mode_t)(t.o->flags & VAC_RESTORE ? f->mode & keep : f->mode & keep & ~(uint32_t)mask))) vac_note(report, e->rel, VU_E_PERM, "rights: %s", strerror(errno));
#endif
            vat_times(path, f->mtime, 0);
            free(path);
        }
    }
    for (uint64_t k = 0; k < t.n; k++) free(t.e[k].rel);
    free(t.e); free(t.of); free(t.next); vac_map_free(&t.place);
    pthread_mutex_destroy(&t.mu);
    return vao_done(rc, err, errlen);
}
int vac_get(Vac *a, const char *const *paths, uint64_t n, const char *dir, const VacOut *o, VacReport *report, char *err, size_t errlen) {
    VU_ERR;
    if (!a) return vu_fail(err, errlen, VU_E_ARG, "no archive is open");
    int rc = vac_hold(a, 0, err, errlen);
    if (rc < 0) return rc;
    rc = vac_get_go(a, paths, n, dir, o, report, err, errlen);
    vac_let(a);
    return rc;
}
#endif
#include "foreign.c"
