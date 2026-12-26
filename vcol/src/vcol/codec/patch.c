/* codec/patch.c: the patch store: patches as a graph of differences. Part of vcol.c, which includes it. */

/* see patch.h. Patches form a graph: node 0 is the zero patch (never stored); node k >= 1 is either literal values, or
 * base + step * residual where base and residual are earlier nodes (base 0 = zero). The residual is found the same way as any patch.
 * Layout (little endian):
 *   "VPS2" u8 version=1, u8 elem, u16 tile_h, u16 tile_w, u8 index_width, u8 value_mode, u32 nodes, u32 values, u64 indices,
 *   u32 partitions, u32 index_chunks, u32 indices_per_chunk, u32 0, u32 values_stored, u64 table_stored
 *   values     the distinct element values of all literal nodes, sorted (value_mode 1, 2)
 *   table      four u32 columns of one value per node: bytes; node - base (0 = no base); node - residual (0 = literal); step
 *   partition table   per partition: u32 first node, u32 nodes, u32 stored, u32 raw
 *   chunk table       per index chunk: u32 stored
 *   partitions        the values of the literal nodes of each partition, back to back
 *   index chunks      index_width bytes per index: the nodes of each row in tile order
 * value_mode: 0 elements as they are, 1 index_of_value in 1 or 2 bytes, 2 index_of_value in ceil(log2(values)) bits per element.
 * Every section, partition and chunk is a zstd frame or, when stored equals its raw size, plain bytes. Base + residual is modulo
 * 2^bits for step 1; for step > 1 the residual is signed and the result is clamped to the element type. */

size_t v9z_bound(size_t n);
void *v9z_cctx_new(void);
void v9z_cctx_free(void *c);
int64_t v9z_compress(void *cctx, void *dst, size_t cap, const void *src, size_t n, int level);
int v9z_decompress(uint8_t *dst, size_t rawlen, const uint8_t *src, size_t blen);

#define HEAD 56
#define MAX_PATCH (1u << 20)                  /* bytes */
#define TABLES 8
#define MAX_DEPTH 8                           /* longest chain of bases and residuals */
#define PART_BYTES (1u << 17)
#define CHUNK_REFS 4096u
#define MAX_VALUES 65536u
#define RECENT 8
#define SAMPLE_BYTES (1u << 20)               /* patch size and similarity threshold are chosen on this much */

static inline uint64_t getn(const uint8_t *p, unsigned n) { uint64_t v = 0; for (unsigned k = 0; k < n; k++) v |= (uint64_t)p[k] << (8 * k); return v; }
static inline void putn(uint8_t *p, uint64_t v, unsigned n) { for (unsigned k = 0; k < n; k++) p[k] = (uint8_t)(v >> (8 * k)); }
static inline uint64_t mask_of(uint32_t es) { return es >= 8 ? ~0ull : (1ull << (8 * es)) - 1; }
static inline int64_t sext(uint64_t v, uint32_t es) { unsigned s = 64 - 8 * es; return (int64_t)(v << s) >> s; }
static inline int is_int(uint32_t e) { return (e >> 4) == 4 || (e >> 4) == 5; }

static inline double value(uint32_t elem, uint32_t es, const uint8_t *p) {
    uint64_t v = getn(p, es);
    if ((elem >> 4) == 4) return (double)sext(v, es);
    if ((elem >> 4) == 6 && es == 4) { uint32_t u = (uint32_t)v; float f; memcpy(&f, &u, 4); return f; }
    if ((elem >> 4) == 6 && es == 8) { double f; memcpy(&f, &v, 8); return f; }
    return (double)v;
}

static inline uint64_t tiles(uint64_t n, uint64_t t) { return n / t + (n % t != 0); }
static inline unsigned bits_for(uint32_t nv) { unsigned b = 1; while (b < 16 && (1u << b) < nv) b++; return b; }
static inline size_t literal_size(int mode, uint32_t len, uint32_t es, uint32_t nv) {
    if (mode == 0) return len;
    if (mode == 1) return (size_t)(len / es) * (nv <= 256 ? 1 : 2);
    return ((size_t)(len / es) * bits_for(nv) + 7) / 8;
}
/* out = base (NULL = zero) + step * res; step > 1 needs es <= 4 (checked by the callers) */
static inline void compose(uint32_t elem, uint32_t es, uint32_t step, const uint8_t *base, const uint8_t *res, uint64_t n, uint8_t *out) {
    int sgn = (elem >> 4) == 4;
    int64_t lo = sgn ? -(1ll << (8 * (es < 8 ? es : 1) - 1)) : 0, hi = sgn ? -lo - 1 : (int64_t)mask_of(es < 8 ? es : 1);
    for (uint64_t i = 0; i < n; i++) {
        uint64_t v = getn(res + i * es, es), b = base ? getn(base + i * es, es) : 0;
        if (step > 1) {
            int64_t r = (sgn ? sext(b, es) : (int64_t)b) + sext(v, es) * (int64_t)step;
            putn(out + i * es, (uint64_t)(r < lo ? lo : r > hi ? hi : r), es);
        } else putn(out + i * es, b + v, es);
    }
}

/* ------------------------------------------------------------------ encoder */

typedef struct { uint8_t *b; size_t len, cap; } Vec;
static inline uint8_t *grow(Vec *v, size_t n) {
    if (n > v->cap - v->len || !v->b) {
        size_t cap = v->cap ? v->cap : 4096;
        while (cap - v->len < n) { if (cap > SIZE_MAX / 2) return NULL; cap *= 2; }
        uint8_t *g = (uint8_t *)realloc(v->b, cap);
        if (!g) return NULL;
        v->b = g; v->cap = cap;
    }
    uint8_t *at = v->b + v->len;
    v->len += n;
    return at;
}

typedef struct { uint32_t len, base, res, step, height; uint64_t data; } Node;    /* data: what it decodes to, in e->recon */
typedef struct { uint64_t hash; uint32_t id; } Slot;
typedef struct { Slot *s; size_t cap, n; } Map;

static inline uint64_t mix(uint64_t h, uint64_t v) { h ^= v; h *= 0x9E3779B97F4A7C15ull; return h ^ (h >> 29); }
static inline uint64_t hash_bytes(const uint8_t *p, size_t n) {
    uint64_t h = mix(0x243F6A8885A308D3ull, n);
    for (; n >= 8; p += 8, n -= 8) h = mix(h, getn(p, 8));
    return n ? mix(h, getn(p, (unsigned)n)) : h;
}
static inline int map_reserve(Map *m) {
    if (2 * (m->n + 1) <= m->cap) return 0;
    size_t cap = m->cap ? 2 * m->cap : 1024;
    Slot *s = (Slot *)calloc(cap, sizeof *s);
    if (!s) return -1;
    for (size_t i = 0; i < m->cap; i++) if (m->s[i].id) {
        size_t h = m->s[i].hash & (cap - 1);
        while (s[h].id) h = (h + 1) & (cap - 1);
        s[h] = m->s[i];
    }
    free(m->s); m->s = s; m->cap = cap;
    return 0;
}

typedef struct {
    uint32_t elem, es; double tau, scale, sim;    /* sim: largest mean absolute difference of similar patches */
    Vec nodes, recon, refs;                    /* node k is nodes[k - 1]; refs: u32 per index */
    Map exact, like;                           /* like: similarity key -> latest node that had it */
} Enc;

static inline Node *node(Enc *e, uint32_t id) { return (Node *)e->nodes.b + (id - 1); }
static inline uint32_t node_count(const Enc *e) { return (uint32_t)(e->nodes.len / sizeof(Node)); }

/* bytes an order 0 coder would need */
static inline double entropy_of(const uint8_t *p, size_t n) {
    uint32_t c[256] = {0};
    for (size_t i = 0; i < n; i++) c[p[i]]++;
    double bits = 0;
    for (int i = 0; i < 256; i++) if (c[i]) bits -= c[i] * log2((double)c[i] / (double)n);
    return bits / 8;
}

static inline double rmse_of(const Enc *e, const uint8_t *a, const uint8_t *b, uint64_t n) {    /* b = NULL: zeros */
    static const uint8_t zero[8];
    double s = 0;
    for (uint64_t i = 0; i < n; i++) {
        const uint8_t *x = a + i * e->es, *y = b ? b + i * e->es : zero;
        if (!memcmp(x, y, e->es)) continue;
        double d = value(e->elem, e->es, x) - value(e->elem, e->es, y);
        if (!isfinite(d)) return INFINITY;
        s += d * d;
    }
    return n ? sqrt(s / (double)n) : 0;
}

/* mean absolute difference of the values of two patches (b = NULL: of the values themselves) */
static inline double mad_of(const Enc *e, uint32_t elem, const uint8_t *a, const uint8_t *b, uint32_t n) {
    double s = 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *x = a + (size_t)i * e->es, *y = b ? b + (size_t)i * e->es : NULL;
        if (y && !memcmp(x, y, e->es)) continue;
        double d = fabs(value(elem, e->es, x) - (y ? value(elem, e->es, y) : 0));
        if (!isfinite(d)) return INFINITY;
        s += d;
    }
    return n ? s / n : 0;
}

/* TABLES keys under which similar patches are likely to meet: four from coarse means of the quarters (noise), four from single
 * elements at fixed places (a few changed elements) */
static inline void like_keys(const Enc *e, uint32_t elem, const uint8_t *p, uint32_t len, uint64_t key[TABLES]) {
    uint32_t n = len / e->es;
    double mean[4] = {0};
    for (int q = 0; q < 4; q++) {
        uint32_t lo = (uint32_t)((uint64_t)n * q / 4), hi = (uint32_t)((uint64_t)n * (q + 1) / 4);
        for (uint32_t i = lo; i < hi; i++) { double v = value(elem, e->es, p + (size_t)i * e->es); if (isfinite(v)) mean[q] += v; }
        if (hi > lo) mean[q] /= hi - lo;
    }
    for (int t = 0; t < 4; t++) {
        double x = floor(mean[t] / e->scale + t * 0.25), y = floor(mean[(t + 1) % 4] / e->scale + t * 0.25);
        key[t] = mix(mix(mix(len, t + 1), (uint64_t)(int64_t)(fabs(x) < 1e18 ? x : 0)), (uint64_t)(int64_t)(fabs(y) < 1e18 ? y : 0));
    }
    for (int t = 4; t < TABLES; t++) {
        uint64_t h = mix(len, t + 1);
        for (int k = 0; k < 3; k++) h = mix(h, getn(p + (size_t)(mix(t * 7 + k, 0x5851F42D4C957F2Dull) % n) * e->es, e->es));
        key[t] = h;
    }
}

static inline void delta_of(const Enc *e, const uint8_t *x, const uint8_t *base, uint32_t n, uint8_t *out) {
    for (uint32_t i = 0; i < n; i++)
        putn(out + (size_t)i * e->es, getn(x + (size_t)i * e->es, e->es) - getn(base + (size_t)i * e->es, e->es), e->es);
}

/* signed residual k of x against base (or zero) with the largest step that keeps the patch within tau; 0 if only lossless does */
static inline uint32_t quantize(Enc *e, const uint8_t *x, const uint8_t *base, uint32_t len, uint8_t *k_out, uint8_t *recon) {
    int sgn = (e->elem >> 4) == 4;
    double top = e->tau * 3.4641, limit = (double)mask_of(e->es);
    for (uint32_t step = (uint32_t)(top < limit ? top : limit); step > 1; step = step * 3 / 4) {
        for (uint32_t i = 0; i < len / e->es; i++) {
            uint64_t a = getn(x + (size_t)i * e->es, e->es), b = base ? getn(base + (size_t)i * e->es, e->es) : 0;
            int64_t d = (sgn ? sext(a, e->es) : (int64_t)a) - (sgn ? sext(b, e->es) : (int64_t)b);
            int64_t k = llround((double)d / step), top_k = (int64_t)(mask_of(e->es) >> 1);
            k = k > top_k ? top_k : k < -top_k ? -top_k : k;
            putn(k_out + (size_t)i * e->es, (uint64_t)k, e->es);
        }
        compose(e->elem, e->es, step, base, k_out, len / e->es, recon);
        if (rmse_of(e, x, recon, len / e->es) <= e->tau) return step;
    }
    return 0;
}

/* the node of patch x. depth 0 is a patch of the data (may be approximated within tau); deeper ones are residuals and are exact */
static inline int add_patch(Enc *e, const uint8_t *x, uint32_t len, int depth, uint32_t *out) {
    uint32_t n = len / e->es, i0 = 0;
    double tau = depth ? 0 : e->tau;
    while (i0 < len && !x[i0]) i0++;
    if (i0 == len || (tau > 0 && rmse_of(e, x, NULL, n) <= tau)) { *out = 0; return 0; }
    uint64_t h = hash_bytes(x, len);
    for (size_t at = h & (e->exact.cap - 1); e->exact.cap && e->exact.s[at].id; at = (at + 1) & (e->exact.cap - 1)) {
        const Node *q = node(e, e->exact.s[at].id);
        if (e->exact.s[at].hash == h && q->len == len && !memcmp(e->recon.b + q->data, x, len)) { *out = e->exact.s[at].id; return 0; }
    }
    uint64_t key[TABLES];
    uint32_t seen_as = depth && is_int(e->elem) ? 0x40 | (e->elem & 15) : e->elem;    /* a residual of integers reads as signed */
    like_keys(e, seen_as, x, len, key);
    uint32_t base = 0, step = 1, near_id = 0;
    double raw = entropy_of(x, len), own = mad_of(e, seen_as, x, NULL, n), best = INFINITY, near_err = INFINITY;
    uint8_t *m = (uint8_t *)malloc(6 * (size_t)len);
    if (!m) return -1;
    uint8_t *res = m, *qk = m + 2 * (size_t)len, *qr = m + 3 * (size_t)len, *dk = m + 4 * (size_t)len, *dr = m + 5 * (size_t)len;
    uint32_t seen[TABLES + RECENT]; int nseen = 0, rc = -1;
    const uint8_t *recon = x;
    uint32_t made = node_count(e);
    for (int t = 0; t < TABLES + RECENT && e->like.cap && depth < MAX_DEPTH; t++) {   /* the key matches, then the latest nodes */
        uint32_t c = 0;
        if (t >= TABLES) c = made > (uint32_t)(t - TABLES) ? made - (uint32_t)(t - TABLES) : 0;
        else for (size_t p = key[t] & (e->like.cap - 1); e->like.s[p].id; p = (p + 1) & (e->like.cap - 1))
            if (e->like.s[p].hash == key[t]) { c = e->like.s[p].id; break; }
        int dup = !c || node(e, c)->len != len || node(e, c)->height >= MAX_DEPTH;
        for (int k = 0; k < nseen && !dup; k++) dup = seen[k] == c;
        if (dup) continue;
        seen[nseen++] = c;
        const uint8_t *b = e->recon.b + node(e, c)->data;
        if (tau > 0) {                                         /* close enough: that node stands for this patch */
            double err = rmse_of(e, x, b, n);
            if (err <= tau) { *out = c; free(m); return 0; }
            if (err < near_err) { near_err = err; near_id = c; }
        }
        double diff = mad_of(e, seen_as, x, b, n);
        if (diff <= e->sim && diff < own && diff < best) { best = diff; base = c; }
    }
    if (base) delta_of(e, x, e->recon.b + node(e, base)->data, n, res);
    else memcpy(res, x, len);
    if (tau > 0 && is_int(e->elem) && e->es <= 4) {
        uint32_t s0 = quantize(e, x, NULL, len, qk, qr);
        double cur = base ? entropy_of(res, len) + 16 : raw;
        if (s0) { double c0 = entropy_of(qk, len); if (c0 < cur) { base = 0; step = s0; cur = c0; memcpy(res, qk, len); recon = qr; } }
        if (near_id) {
            uint32_t s1 = quantize(e, x, e->recon.b + node(e, near_id)->data, len, dk, dr);
            if (s1 && entropy_of(dk, len) + 16 < cur) { base = near_id; step = s1; memcpy(res, dk, len); recon = dr; }
        }
    }
    Node q = {len, 0, 0, 0, 1, 0};
    if (base || step > 1) {                                    /* the residual goes through the same search */
        uint32_t rid;
        if (add_patch(e, res, len, depth + 1, &rid)) goto done;
        if (!rid) { *out = base; rc = 0; goto done; }
        q.base = base; q.res = rid; q.step = step;
        uint32_t hb = base ? node(e, base)->height : 0, hr = node(e, rid)->height;
        q.height = 1 + (hb > hr ? hb : hr);
    }
    uint32_t id = node_count(e) + 1;
    if (id >= 0xFFFFFFF0u) goto done;
    q.data = e->recon.len;
    uint8_t *r = grow(&e->recon, len);
    if (!r) goto done;
    memcpy(r, recon, len);
    Node *dst = (Node *)grow(&e->nodes, sizeof q);
    if (!dst || map_reserve(&e->exact)) goto done;
    memcpy(dst, &q, sizeof q);
    {
        uint64_t hr = hash_bytes(recon, len);
        size_t at = hr & (e->exact.cap - 1);
        while (e->exact.s[at].id) at = (at + 1) & (e->exact.cap - 1);
        e->exact.s[at].hash = hr; e->exact.s[at].id = id; e->exact.n++;
    }
    for (int t = 0; t < TABLES; t++) {
        if (map_reserve(&e->like)) goto done;
        size_t p = key[t] & (e->like.cap - 1);
        while (e->like.s[p].id && e->like.s[p].hash != key[t]) p = (p + 1) & (e->like.cap - 1);
        if (!e->like.s[p].id) e->like.n++;
        e->like.s[p].hash = key[t]; e->like.s[p].id = id;
    }
    *out = id;
    rc = 0;
done:
    free(m);
    return rc;
}

/* appends src compressed, or plain when that is not smaller; returns the stored size or -1. The fastest level is tried too: on noise
 * like residuals the higher ones spend more on short matches than they save */
static inline int64_t section(Vec *out, const uint8_t *src, size_t n, int level) {
    if (level >= 0 && n) {
        size_t cap = v9z_bound(n), before = out->len;
        uint8_t *z = grow(out, 2 * cap);
        void *c = v9z_cctx_new();
        int64_t zn = z && c ? v9z_compress(c, z, cap, src, n, level) : -1;
        if (zn > 0 && level != 1) {
            int64_t fast = v9z_compress(c, z + cap, cap, src, n, 1);
            if (fast > 0 && fast < zn) { memcpy(z, z + cap, (size_t)fast); zn = fast; }
        }
        v9z_cctx_free(c);
        if (!z) return -1;
        out->len = before;
        if (zn > 0 && (size_t)zn < n) { out->len += (size_t)zn; return zn; }
    }
    uint8_t *p = grow(out, n);
    if (!p) return -1;
    if (n) memcpy(p, src, n);
    return (int64_t)n;
}

/* the distinct element values of the literal nodes, sorted; 0 when there are more than MAX_VALUES */
static inline uint32_t global_values(Enc *e, uint64_t *values) {
    uint32_t cap = 4 * MAX_VALUES, nv = 0;
    uint64_t *set = (uint64_t *)malloc(cap * sizeof *set);
    uint8_t *used = (uint8_t *)calloc(cap, 1);
    for (uint32_t id = 1; set && used && id <= node_count(e); id++) {
        const Node *q = node(e, id);
        if (q->res) continue;
        for (uint32_t i = 0; i < q->len; i += e->es) {
            uint64_t v = getn(e->recon.b + q->data + i, e->es);
            size_t p = mix(1, v) & (cap - 1);
            while (used[p] && set[p] != v) p = (p + 1) & (cap - 1);
            if (used[p]) continue;
            if (nv == MAX_VALUES) { nv = 0; goto done; }
            used[p] = 1; set[p] = v; values[nv++] = v;
        }
    }
done:
    free(set); free(used);
    return nv;
}
static inline int pat_cmp_u64(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }

/* partitions of literal values under one value mode: their table and their bytes */
static inline int partitions(Enc *e, int mode, const uint64_t *values, uint32_t nv, int level, Vec *table, Vec *body) {
    Vec raw = {0};
    uint32_t np = node_count(e), first = 1;
    int rc = -1;
    for (uint32_t id = 1; id <= np; id++) {
        const Node *q = node(e, id);
        if (!q->res) {
            const uint8_t *v = e->recon.b + q->data;
            size_t l = literal_size(mode, q->len, e->es, nv);
            uint8_t *p = grow(&raw, l);
            if (!p) goto done;
            if (mode == 0) memcpy(p, v, l);
            else {
                unsigned bits = mode == 1 ? (nv <= 256 ? 8 : 16) : bits_for(nv);
                memset(p, 0, l);
                for (uint32_t i = 0; i < q->len / e->es; i++) {
                    uint64_t x = getn(v + (size_t)i * e->es, e->es);
                    uint32_t lo = 0, hi = nv;
                    while (hi - lo > 1) { uint32_t m = (lo + hi) / 2; if (values[m] <= x) lo = m; else hi = m; }
                    size_t bit = (size_t)i * bits;
                    for (uint32_t w = lo << (bit % 8), at = 0; at < (bit % 8 + bits + 7) / 8; at++, w >>= 8) p[bit / 8 + at] |= (uint8_t)w;
                }
            }
        }
        if (id == np || raw.len >= PART_BYTES) {
            int64_t st = section(body, raw.b, raw.len, level);
            uint8_t *t = grow(table, 16);
            if (st < 0 || !t) goto done;
            putn(t, first, 4); putn(t + 4, id - first + 1, 4); putn(t + 8, (uint64_t)st, 4); putn(t + 12, raw.len, 4);
            first = id + 1; raw.len = 0;
        }
    }
    rc = 0;
done:
    free(raw.b);
    return rc;
}

static inline int assemble(Enc *e, uint32_t th, uint32_t tw, int level, Vec *out) {
    uint32_t np = node_count(e), nv, mode = 0;
    uint64_t nref = e->refs.len / 4;
    unsigned iw = np < 256 ? 1 : np < 65536 ? 2 : 4;
    uint64_t *values = (uint64_t *)malloc(MAX_VALUES * sizeof *values);
    uint8_t *vraw = NULL, *tab = (uint8_t *)malloc(16 * (size_t)np + 1), *chunk = (uint8_t *)malloc(CHUNK_REFS * 4u);
    Vec parts[3] = {{0}}, body[3] = {{0}}, ctab = {0}, cbody = {0};
    int rc = -1;
    if (!values || !tab || !chunk) goto done;
    nv = global_values(e, values);
    qsort(values, nv, 8, pat_cmp_u64);
    if (partitions(e, 0, values, nv, level, &parts[0], &body[0])) goto done;
    for (int k = 1; k <= 2 && nv; k++) {                       /* keep whichever value mode is smallest */
        if (8 * e->es <= (k == 1 ? (nv <= 256 ? 8u : 16u) : bits_for(nv))) continue;
        if (partitions(e, k, values, nv, level, &parts[k], &body[k])) goto done;
        if (body[k].len + (size_t)nv * e->es < body[mode].len + (mode ? (size_t)nv * e->es : 0)) mode = k;
    }
    if (!mode) nv = 0;
    if (!(vraw = (uint8_t *)malloc((size_t)nv * e->es + 1))) goto done;
    for (uint32_t i = 0; i < nv; i++) putn(vraw + (size_t)i * e->es, values[i], e->es);
    for (uint32_t id = 1; id <= np; id++) {
        const Node *q = node(e, id);
        uint8_t *t = tab + 4 * (size_t)(id - 1);                /* columns, links as distances back: they compress far better */
        putn(t, q->len, 4); putn(t + 4 * (size_t)np, q->base ? id - q->base : 0, 4); putn(t + 8 * (size_t)np, q->res ? id - q->res : 0, 4);
        putn(t + 12 * (size_t)np, q->step, 4);
    }
    uint32_t nchunk = 0;
    for (uint64_t at = 0; at < nref; at += CHUNK_REFS, nchunk++) {
        uint32_t n = nref - at < CHUNK_REFS ? (uint32_t)(nref - at) : CHUNK_REFS;
        for (uint32_t i = 0; i < n; i++) putn(chunk + (size_t)i * iw, getn(e->refs.b + 4 * (at + i), 4), iw);
        int64_t st = section(&cbody, chunk, (size_t)n * iw, level);
        uint8_t *t = grow(&ctab, 4);
        if (st < 0 || !t) goto done;
        putn(t, (uint64_t)st, 4);
    }
    size_t h0 = out->len;
    if (!grow(out, HEAD)) goto done;
    int64_t sv = section(out, vraw, (size_t)nv * e->es, level), st = section(out, tab, 16 * (size_t)np, level);
    if (sv < 0 || st < 0) goto done;
    const Vec *tail[4] = {&parts[mode], &ctab, &body[mode], &cbody};
    for (int k = 0; k < 4; k++) {
        uint8_t *p = grow(out, tail[k]->len);
        if (!p) goto done;
        if (tail[k]->len) memcpy(p, tail[k]->b, tail[k]->len);
    }
    uint8_t *h = out->b + h0;
    memcpy(h, "VPS2", 4); h[4] = 1; h[5] = (uint8_t)e->elem; putn(h + 6, th, 2); putn(h + 8, tw, 2); h[10] = (uint8_t)iw; h[11] = (uint8_t)mode;
    putn(h + 12, np, 4); putn(h + 16, nv, 4); putn(h + 20, nref, 8); putn(h + 28, parts[mode].len / 16, 4); putn(h + 32, nchunk, 4);
    putn(h + 36, CHUNK_REFS, 4); putn(h + 40, 0, 4); putn(h + 44, (uint64_t)sv, 4); putn(h + 48, (uint64_t)st, 8);
    rc = 0;
done:
    free(values); free(vraw); free(tab); free(chunk); free(ctab.b); free(cbody.b);
    for (int k = 0; k < 3; k++) { free(parts[k].b); free(body[k].b); }
    return rc;
}

static inline int encode_one(const VpsRow *rows, uint64_t nrows, uint32_t elem, uint32_t es, double tau, double scale, double sim, uint32_t th, uint32_t tw, int level, Vec *out) {
    Enc e;
    memset(&e, 0, sizeof e);
    e.elem = elem; e.es = es; e.tau = tau; e.scale = scale; e.sim = sim;
    uint8_t *tile = (uint8_t *)malloc(MAX_PATCH);
    int rc = -1;
    if (!tile) goto done;
    for (uint64_t r = 0; r < nrows; r++) {
        const VpsRow *w = &rows[r];
        uint64_t row = w->w * w->b * es, plane = w->h * row;
        for (uint64_t ia = 0; ia < w->a; ia++)
            for (uint64_t i0 = 0; i0 < w->h; i0 += th)
                for (uint64_t j0 = 0; j0 < w->w; j0 += tw) {
                    uint64_t nh = w->h - i0 < th ? w->h - i0 : th, nw = w->w - j0 < tw ? w->w - j0 : tw, run = nw * w->b * es;
                    for (uint64_t i = 0; i < nh; i++) memcpy(tile + i * run, w->p + ia * plane + (i0 + i) * row + j0 * w->b * es, run);
                    uint32_t id = 0;
                    uint8_t *ref = grow(&e.refs, 4);
                    if (!ref || add_patch(&e, tile, (uint32_t)(nh * run), 0, &id)) goto done;
                    putn(ref, id, 4);
                }
    }
    rc = assemble(&e, th, tw, level, out);
done:
    free(tile); free(e.nodes.b); free(e.recon.b); free(e.refs.b); free(e.exact.s); free(e.like.s);
    return rc;
}

/* encodes rows with one patch size and threshold into an empty v; keeps it in best if smaller */
static int attempt(const VpsRow *rows, uint64_t nrows, uint32_t elem, uint32_t es, double tau, double scale, double sim, const uint16_t size[2], int level,
                   Vec *best, int *better) {
    Vec v = {0};
    *better = 0;
    if (encode_one(rows, nrows, elem, es, tau, scale, sim, size[0], size[1], level, &v)) { free(v.b); return -1; }
    if (!best->b || v.len < best->len) { free(best->b); *best = v; *better = 1; } else free(v.b);
    return 0;
}

int vps_encode(const VpsRow *rows, uint64_t nrows, uint32_t elem, uint32_t es, double max_rmse, double similarity, int level, uint8_t **out, size_t *out_len) {
    static const uint16_t grid[][2] = {{8, 8}, {16, 16}, {32, 32}}, line[][2] = {{64, 1}, {256, 1}};
    static const double parts[] = {1. / 32, 1. / 16, 1. / 8, 1. / 4, 1. / 2, 1};        /* thresholds tried, as parts of the spread */
    int one_d = 1;
    uint64_t cell = 1, total = 0;
    for (uint64_t r = 0; r < nrows; r++) {
        if (rows[r].w > 1) one_d = 0;
        if (rows[r].b > cell) cell = rows[r].b;
        total += rows[r].a * rows[r].h * rows[r].w * rows[r].b * es;
    }
    double sum = 0, sum2 = 0, n = 0;                           /* the spread of the values sets the scale of "similar" */
    for (uint64_t r = 0; r < nrows; r++) {
        uint64_t m = rows[r].a * rows[r].h * rows[r].w * rows[r].b;
        for (uint64_t i = 0; i < m; i += 1 + m / 4096) { double v = value(elem, es, rows[r].p + i * es); if (fabs(v) < 1e150) { sum += v; sum2 += v * v; n++; } }
    }
    double var = n ? sum2 / n - (sum / n) * (sum / n) : 0, sd = var > 0 && isfinite(var) ? sqrt(var) : 8, scale = sd / 8;
    uint64_t ns = 0, taken = 0;                                /* blocks of neighbouring rows, spread over the column */
    VpsRow *sample = (VpsRow *)malloc((nrows ? nrows : 1) * sizeof *sample);
    if (!sample) return -1;
    for (uint64_t part = 0, next = 0; part < 4; part++) {
        uint64_t r = total <= SAMPLE_BYTES ? next : part * (nrows / 4), got = 0;
        if (r < next) r = next;
        for (; r < nrows && (total <= SAMPLE_BYTES || got < SAMPLE_BYTES / 4) && taken < 2 * SAMPLE_BYTES; r++) {
            uint64_t bytes = rows[r].a * rows[r].h * rows[r].w * rows[r].b * es;
            sample[ns++] = rows[r]; got += bytes; taken += bytes;
        }
        next = r;
    }
    double sim = similarity > 0 ? similarity : similarity < 0 ? -1 : sd / 4;
    const uint16_t (*sizes)[2] = one_d ? line : grid;
    Vec best = {0};
    int pick = -1, better, rc = -1;
    for (int k = 0; k < (one_d ? 2 : 3); k++) {
        if (cell > MAX_PATCH / es / sizes[k][0] / sizes[k][1]) continue;
        if (attempt(sample, ns, elem, es, max_rmse, scale, sim, sizes[k], level, &best, &better)) goto done;
        if (better) pick = k;
    }
    if (pick < 0) goto done;
    if (similarity == 0) {                                     /* then the threshold, at that patch size */
        double first = sim;
        for (int k = -1; k < (int)(sizeof parts / sizeof *parts); k++) {
            double t = k < 0 ? -1 : sd * parts[k];
            if (attempt(sample, ns, elem, es, max_rmse, scale, t, sizes[pick], level, &best, &better)) goto done;
            if (better) first = t;
        }
        sim = first;
    }
    Vec v = {0};
    if (encode_one(rows, nrows, elem, es, max_rmse, scale, sim, sizes[pick][0], sizes[pick][1], level, &v)) { free(v.b); goto done; }
    *out = v.b; *out_len = v.len;
    rc = 0;
done:
    free(best.b); free(sample);
    return rc;
}

/* ------------------------------------------------------------------ decoder */

typedef struct { uint32_t first, n, stored, raw; uint64_t at; uint8_t *data; } Part;
typedef struct { uint32_t stored; uint64_t at; uint8_t *data; } Refs;
struct Vps {
    const uint8_t *buf;                /* the store itself: it must stay until vps_close */
    uint32_t elem, es, th, tw, iw, mode, np, nv, nparts, nchunks, per_chunk;
    uint64_t nref;
    uint8_t *values, *tab, *data, *done;
    uint64_t *off, *lit;               /* node k decodes to data[off[k-1], off[k]); lit[k-1]: its place in its partition */
    uint32_t *stack, *part_of;
    Part *parts;
    Refs *chunks;
};

void vps_close(Vps *s) {
    if (!s) return;
    if (s->parts) for (uint32_t i = 0; i < s->nparts; i++) free(s->parts[i].data);
    if (s->chunks) for (uint32_t i = 0; i < s->nchunks; i++) free(s->chunks[i].data);
    free(s->values); free(s->tab); free(s->data); free(s->done); free(s->off); free(s->lit); free(s->stack); free(s->part_of); free(s->parts); free(s->chunks); free(s);
}
uint64_t vps_nrefs(const Vps *s) { return s->nref; }
uint64_t vps_row_refs(const Vps *s, uint64_t a, uint64_t h, uint64_t w) { return a * tiles(h, s->th) * tiles(w, s->tw); }

/* a section as raw bytes (malloc'ed) */
static inline uint8_t *unpack(const uint8_t *src, uint64_t stored, uint64_t raw) {
    if (stored > raw) return NULL;
    uint8_t *p = (uint8_t *)malloc(raw ? raw : 1);
    if (!p) return NULL;
    if (stored == raw) { if (raw) memcpy(p, src, raw); }
    else if (v9z_decompress(p, raw, src, stored)) { free(p); return NULL; }
    return p;
}

Vps *vps_open(const uint8_t *buf, size_t len, uint32_t elem, uint32_t es, uint64_t max_bytes) {
    if (!buf || len < HEAD || memcmp(buf, "VPS2", 4) || buf[4] != 1 || buf[5] != elem || (es != 1 && es != 2 && es != 4 && es != 8)) return NULL;
    Vps *s = (Vps *)calloc(1, sizeof *s);
    if (!s) return NULL;
    s->buf = buf; s->elem = elem; s->es = es;
    s->th = (uint32_t)getn(buf + 6, 2); s->tw = (uint32_t)getn(buf + 8, 2); s->iw = buf[10]; s->mode = buf[11];
    s->np = (uint32_t)getn(buf + 12, 4); s->nv = (uint32_t)getn(buf + 16, 4); s->nref = getn(buf + 20, 8);
    s->nparts = (uint32_t)getn(buf + 28, 4); s->nchunks = (uint32_t)getn(buf + 32, 4); s->per_chunk = (uint32_t)getn(buf + 36, 4);
    uint64_t sv = getn(buf + 44, 4), st = getn(buf + 48, 8), at = HEAD;
    if (!s->th || !s->tw || (s->iw != 1 && s->iw != 2 && s->iw != 4) || s->mode > 2 || getn(buf + 40, 4) || s->nv > MAX_VALUES || (s->mode != 0) != (s->nv != 0) ||
        s->np > max_bytes / 16 || s->nref > max_bytes / s->iw || !s->per_chunk || s->per_chunk > (1u << 20) ||
        s->nchunks != tiles(s->nref, s->per_chunk) || s->nparts > s->np || sv > len - at) goto bad;
    if (!(s->values = unpack(buf + at, sv, (uint64_t)s->nv * es))) goto bad;
    at += sv;
    {                                                          /* columns of distances -> one (bytes, base, residual, step) row per node */
        uint8_t *c = st > len - at ? NULL : unpack(buf + at, st, 16ull * s->np);
        if (!c || !(s->tab = (uint8_t *)malloc(16ull * s->np + 1))) { free(c); goto bad; }
        for (size_t k = 0; k < s->np; k++) {
            uint32_t v[4];
            for (int j = 0; j < 4; j++) v[j] = (uint32_t)getn(c + 4 * (j * (size_t)s->np + k), 4);
            if (v[1] > k || v[2] > k) { free(c); goto bad; }       /* a link reaches an earlier node */
            putn(s->tab + 16 * k, v[0], 4); putn(s->tab + 16 * k + 4, v[1] ? k + 1 - v[1] : 0, 4);
            putn(s->tab + 16 * k + 8, v[2] ? k + 1 - v[2] : 0, 4); putn(s->tab + 16 * k + 12, v[3], 4);
        }
        free(c);
    }
    at += st;
    if (16ull * s->nparts + 4ull * s->nchunks > len - at) goto bad;
    const uint8_t *pt = buf + at, *ct = pt + 16ull * s->nparts;
    at += 16ull * s->nparts + 4ull * s->nchunks;
    size_t np = s->np;
    s->off = (uint64_t *)malloc((np + 1) * 8); s->lit = (uint64_t *)malloc(np * 8 + 1); s->part_of = (uint32_t *)malloc(np * 4 + 1);
    s->stack = (uint32_t *)malloc((np + 1) * 4); s->done = (uint8_t *)calloc(np + 1, 1);
    s->parts = (Part *)calloc(s->nparts ? s->nparts : 1, sizeof *s->parts); s->chunks = (Refs *)calloc(s->nchunks ? s->nchunks : 1, sizeof *s->chunks);
    if (!s->off || !s->lit || !s->part_of || !s->stack || !s->done || !s->parts || !s->chunks) goto bad;
    uint64_t total = 0;
    for (size_t k = 0; k < np; k++) {                          /* base and residual are earlier and of the same size */
        const uint8_t *t = s->tab + 16 * k;
        uint32_t l = (uint32_t)getn(t, 4), base = (uint32_t)getn(t + 4, 4), res = (uint32_t)getn(t + 8, 4), step = (uint32_t)getn(t + 12, 4);
        if (!l || l > MAX_PATCH || l % es || l > max_bytes - total) goto bad;
        if (!res) { if (base || step) goto bad; }
        else if (res > k || base > k || !step || (step > 1 && (!is_int(elem) || es > 4)) || getn(s->tab + 16 * (size_t)(res - 1), 4) != l ||
                 (base && getn(s->tab + 16 * (size_t)(base - 1), 4) != l)) goto bad;
        s->off[k] = total; total += l;
    }
    s->off[np] = total;
    if (!(s->data = (uint8_t *)malloc(total ? total : 1))) goto bad;
    uint32_t next = 1;
    for (uint32_t i = 0; i < s->nparts; i++) {
        Part *p = &s->parts[i];
        p->first = (uint32_t)getn(pt + 16ull * i, 4); p->n = (uint32_t)getn(pt + 16ull * i + 4, 4);
        p->stored = (uint32_t)getn(pt + 16ull * i + 8, 4); p->raw = (uint32_t)getn(pt + 16ull * i + 12, 4); p->at = at;
        if (p->first != next || !p->n || p->n > np - (next - 1) || p->stored > len - at || p->raw > max_bytes) goto bad;
        uint64_t raw = 0;
        for (uint32_t k = next - 1; k < next - 1 + p->n; k++) {
            s->part_of[k] = i; s->lit[k] = raw;
            if (!getn(s->tab + 16 * (size_t)k + 8, 4)) raw += literal_size(s->mode, (uint32_t)(s->off[k + 1] - s->off[k]), es, s->nv);
        }
        if (raw != p->raw) goto bad;
        next += p->n; at += p->stored;
    }
    if (next != np + 1) goto bad;
    for (uint32_t i = 0; i < s->nchunks; i++) {
        s->chunks[i].stored = (uint32_t)getn(ct + 4ull * i, 4); s->chunks[i].at = at;
        if (s->chunks[i].stored > len - at) goto bad;
        at += s->chunks[i].stored;
    }
    if (at != len) goto bad;
    return s;
bad:
    vps_close(s);
    return NULL;
}

/* decodes node `id` (>= 1) and what it is made of; only the partitions that are needed are unpacked */
static inline int need(Vps *s, uint32_t id) {
    uint32_t top = 0, es = s->es;
    if (s->done[id - 1]) return 0;
    s->stack[top++] = id;
    while (top) {
        uint32_t k = s->stack[top - 1] - 1;
        const uint8_t *t = s->tab + 16 * (size_t)k;
        uint32_t base = (uint32_t)getn(t + 4, 4), res = (uint32_t)getn(t + 8, 4), step = (uint32_t)getn(t + 12, 4), l = (uint32_t)(s->off[k + 1] - s->off[k]);
        uint8_t *out = s->data + s->off[k];
        if (res) {
            if (base && !s->done[base - 1]) { s->stack[top++] = base; continue; }     /* ids only get smaller, so this ends */
            if (!s->done[res - 1]) { s->stack[top++] = res; continue; }
            compose(s->elem, es, step, base ? s->data + s->off[base - 1] : NULL, s->data + s->off[res - 1], l / es, out);
        } else {
            Part *p = &s->parts[s->part_of[k]];
            if (!p->data && !(p->data = unpack(s->buf + p->at, p->stored, p->raw))) return -1;
            const uint8_t *v = p->data + s->lit[k];
            if (!s->mode) memcpy(out, v, l);
            else {
                unsigned bits = s->mode == 1 ? (s->nv <= 256 ? 8 : 16) : bits_for(s->nv);
                for (uint32_t i = 0; i < l / es; i++) {
                    size_t bit = (size_t)i * bits;
                    uint32_t w = 0;
                    for (unsigned a = 0; a < (bit % 8 + bits + 7) / 8; a++) w |= (uint32_t)v[bit / 8 + a] << (8 * a);
                    w = (w >> (bit % 8)) & ((1u << bits) - 1);
                    if (w >= s->nv) return -1;
                    memcpy(out + (size_t)i * es, s->values + (size_t)w * es, es);
                }
            }
        }
        s->done[k] = 1; top--;
    }
    return 0;
}

static inline int ref_at(Vps *s, uint64_t ref, uint64_t *id) {
    if (ref >= s->nref) return -1;
    uint64_t c = ref / s->per_chunk;
    Refs *r = &s->chunks[c];
    uint64_t n = s->nref - c * s->per_chunk < s->per_chunk ? s->nref - c * s->per_chunk : s->per_chunk;
    if (!r->data && !(r->data = unpack(s->buf + r->at, r->stored, n * s->iw))) return -1;
    *id = getn(r->data + (ref % s->per_chunk) * s->iw, s->iw);
    return *id > s->np ? -1 : 0;
}

int vps_read(Vps *s, uint64_t ref, uint64_t a, uint64_t h, uint64_t w, uint64_t b, uint8_t *out) {
    uint64_t row = w * b * s->es, plane = h * row;
    for (uint64_t ia = 0; ia < a; ia++)
        for (uint64_t i0 = 0; i0 < h; i0 += s->th)
            for (uint64_t j0 = 0; j0 < w; j0 += s->tw) {
                uint64_t nh = h - i0 < s->th ? h - i0 : s->th, nw = w - j0 < s->tw ? w - j0 : s->tw, run = nw * b * s->es, id;
                uint8_t *to = out + ia * plane + i0 * row + j0 * b * s->es;
                if (ref_at(s, ref++, &id)) return -1;
                if (!id) { for (uint64_t i = 0; i < nh; i++) memset(to + i * row, 0, run); continue; }
                if (s->off[id] - s->off[id - 1] != nh * run || need(s, (uint32_t)id)) return -1;
                for (uint64_t i = 0; i < nh; i++) memcpy(to + i * row, s->data + s->off[id - 1] + i * run, run);
            }
    return 0;
}
#undef HEAD
#undef MAX_PATCH
#undef TABLES
#undef MAX_DEPTH
#undef PART_BYTES
#undef CHUNK_REFS
#undef MAX_VALUES
#undef RECENT
#undef SAMPLE_BYTES
