/* read/index.c: what helps finding: metadata of paths, hash directory, time tree. Part of vcol.c, which includes it. */

/* Metadata parts 5 and 6, see w5meta.h. */

#define FEW 8                    /* fewer path columns are found by their names just as well, and the file stays smaller */

uint32_t w5_steps(const uint8_t *p, uint32_t n, uint32_t *at, uint32_t *len) {
    uint32_t k = 0, i = 0;
    while (i < n) {
        if (p[i] == '"') {                                            /* "(?:[^"\\]|\\.)*" */
            uint32_t j = i + 1;
            while (j < n && p[j] != '"') { if (p[j] == '\\') { if (j + 1 >= n) break; j++; } j++; }
            if (j < n && p[j] == '"') { at[k] = i; len[k++] = j + 1 - i; i = j + 1; continue; }
        }
        if (p[i] == '[' && i + 1 < n && p[i + 1] == ']') { at[k] = i; len[k++] = 2; i += 2; continue; }
        if (p[i] != '.' && p[i] != '"' && p[i] != '[') {
            uint32_t j = i;
            while (j < n && p[j] != '.' && p[j] != '"' && p[j] != '[') j++;
            at[k] = i; len[k++] = j - i; i = j; continue;
        }
        i++;
    }
    return k;
}

typedef struct { uint8_t *p; uint64_t n, cap; } meta_Buf;
static inline void meta_put(meta_Buf *b, const void *p, uint64_t n) {
    if (b->n + n > b->cap) { b->cap = (b->n + n) * 2 + 256; b->p = (uint8_t *)w5_realloc(b->p, b->cap); }
    if (n) memcpy(b->p + b->n, p, n);
    b->n += n;
}

typedef struct { meta_Buf nodes, names; uint32_t count, at; } Tree;
static inline uint32_t meta_node(Tree *t, uint32_t parent, uint32_t col, const uint8_t *name, uint32_t nl, uint8_t kind) {
    uint8_t r[16];
    uint16_t l = (uint16_t)nl;
    memcpy(r, &parent, 4); memcpy(r + 4, &col, 4); memcpy(r + 8, &t->at, 4); memcpy(r + 12, &l, 2); r[14] = kind; r[15] = 0;
    meta_put(&t->nodes, r, 16);
    meta_put(&t->names, name, nl);
    t->at += nl;
    return t->count++;
}
static inline int is_doc(const W5Col *c) { return (c->dtype == 0xEA || c->dtype == 0xEB) && c->role != 6; }

int w5_tree(const W5Col *cols, uint32_t ncols, const W5Event *ev, uint32_t nev, uint8_t **out, uint64_t *len, char *err, size_t errlen) {
    *out = NULL; *len = 0;
    if (nev > W5_KEEP_EVENTS && !ev[0].table) { ev += nev - W5_KEEP_EVENTS; nev = W5_KEEP_EVENTS; }
    uint32_t paths = 0;
    for (uint32_t k = 0; k < ncols; k++) paths += cols[k].role == 6;
    if (!nev && paths < FEW) return 0;
    Tree t = {0};
    uint64_t mcap = paths * 4ull + 16;
    uint32_t *made = (uint32_t *)w5_alloc(mcap * sizeof *made), nmade = 0;      /* the node of every entry of had */
    W5Map had; w5map_init(&had);                                     /* column, depth and path */
    meta_Buf key = {0};
    uint32_t *begin = (uint32_t *)w5_zalloc((ncols + 2) * 4ull), *below = (uint32_t *)w5_alloc((paths + 1) * 4ull);      /* the paths of column i: below[begin[i] .. begin[i + 1]) */
    for (uint32_t k = 0; k < ncols; k++) if (cols[k].role == 6 && cols[k].parent < ncols) begin[cols[k].parent + 1]++;
    for (uint32_t k = 0; k < ncols; k++) begin[k + 1] += begin[k];
    for (uint32_t k = ncols; k-- > 0;) if (cols[k].role == 6 && cols[k].parent < ncols) below[--begin[cols[k].parent + 1]] = k;
    for (uint32_t k = 0; k < ncols; k++) begin[k] = begin[k + 1];
    begin[ncols] = 0; for (uint32_t k = 0; k < ncols; k++) begin[ncols] += cols[k].role == 6 && cols[k].parent < ncols;
    uint32_t *at = (uint32_t *)w5_alloc(65536 * 4), *ln = (uint32_t *)w5_alloc(65536 * 4);
    for (uint32_t i = 0; i < ncols; i++) {                            /* sorted(set(docs) | set(below)) */
        if (!is_doc(&cols[i]) && begin[i] == begin[i + 1]) continue;
        uint32_t root = meta_node(&t, W5_NONE, i, NULL, 0, 0);
        for (uint32_t y = begin[i]; y < begin[i + 1]; y++) {
            const uint32_t k = below[y];
            const uint8_t *nm = cols[k].name;
            uint32_t nl = cols[k].name_len, s = nl;
            while (s && nm[s - 1]) s--;                               /* the label: after the last NUL */
            const uint8_t *path = nm + s + 1;                         /* without the kind letter */
            uint32_t pl = nl - s ? nl - s - 1 : 0;
            if (nl == s) { path = nm + s; pl = 0; }
            uint32_t m = w5_steps(path, pl, at, ln), up = root;
            for (uint32_t j = 0; j < m; j++) {
                uint32_t keylen = at[j] + ln[j];
                uint32_t found = W5_NONE;
                int added;
                key.n = 0; meta_put(&key, &i, 4); meta_put(&key, &j, 4); meta_put(&key, path, keylen);
                const uint64_t e = w5map_put(&had, key.p, key.n, &added);
                if (!added) found = made[e];
                if (found == W5_NONE) {
                    if (ln[j] > 65535) { free(made); free(begin); free(below); free(key.p); w5map_free(&had); free(at); free(ln); free(t.nodes.p); free(t.names.p); snprintf(err, errlen, "a key of a document is too long"); return -1; }
                    found = meta_node(&t, up, W5_NONE, path + at[j], ln[j], 1);
                    if (nmade == mcap) made = (uint32_t *)w5_realloc(made, (mcap *= 2) * sizeof *made);
                    made[nmade++] = found;                       /* entry e */
                }
                up = found;
            }
            meta_node(&t, up, k, NULL, 0, 2);
        }
    }
    free(made); free(begin); free(below); free(key.p); w5map_free(&had); free(at); free(ln);
    meta_Buf tail = {0};
    for (uint32_t k = 0; k < nev; k++) {
        uint8_t r[32] = {0};
        memcpy(r, &ev[k].number, 4); r[4] = ev[k].kind;
        if (ev[k].table) { const uint32_t t = ev[k].table - 1; r[5] = (uint8_t)t; r[6] = (uint8_t)(t >> 8); r[7] = (uint8_t)(t >> 16); }
        memcpy(r + 8, &ev[k].was, 4); memcpy(r + 12, &ev[k].now, 4); memcpy(r + 16, &ev[k].rows, 8); memcpy(r + 24, &t.at, 4); memcpy(r + 28, &ev[k].name_len, 4);
        meta_put(&tail, r, 32);
        meta_put(&t.names, ev[k].name, ev[k].name_len);
        t.at += ev[k].name_len;
    }
    meta_Buf o = {0};
    uint32_t h[3] = {t.count, nev, t.at};
    meta_put(&o, "PTH5", 4); meta_put(&o, h, 12); meta_put(&o, t.nodes.p, t.nodes.n); meta_put(&o, tail.p, tail.n); meta_put(&o, t.names.p, t.names.n);
    free(t.nodes.p); free(t.names.p); free(tail.p);
    *out = o.p; *len = o.n;
    return 0;
}

int w5_records(const W5Ext *x, uint32_t n, uint8_t **out, uint64_t *len, char *err, size_t errlen) {
    *out = NULL; *len = 0;
    if (!n) return 0;
    meta_Buf r = {0}, heap = {0};
    uint32_t at = 0;
    for (uint32_t k = 0; k < n; k++) {
        if (x[k].name_len < 1 || x[k].name_len > 255) { snprintf(err, errlen, "the name of an extension has 1 to 255 bytes"); goto bad; }
        if ((uint64_t)at + x[k].name_len + x[k].len > 1u << 28) { snprintf(err, errlen, "extensions are limited to 256 MiB"); goto bad; }
        for (uint32_t j = 0; j < k; j++)
            if (x[j].column == x[k].column && x[j].table == x[k].table && x[j].name_len == x[k].name_len && !memcmp(x[j].name, x[k].name, x[k].name_len)) { snprintf(err, errlen, "an extension is there twice"); goto bad; }
        const int of = x[k].column < 0 && x[k].table;
        uint32_t v[6] = {of ? x[k].table - 1 : x[k].column < 0 ? W5_NONE : (uint32_t)x[k].column, (uint32_t)((x[k].critical ? 1 : 0) | (x[k].follows ? 2 : 0) | (of ? 4 : 0)), at, x[k].name_len, at + x[k].name_len, (uint32_t)x[k].len};
        meta_put(&r, v, 24);
        meta_put(&heap, x[k].name, x[k].name_len); meta_put(&heap, x[k].data, x[k].len);
        at += x[k].name_len + (uint32_t)x[k].len;
    }
    meta_Buf o = {0};
    uint32_t h[3] = {n, at, 0};
    meta_put(&o, "XTN5", 4); meta_put(&o, h, 12); meta_put(&o, r.p, r.n); meta_put(&o, heap.p, heap.n);
    free(r.p); free(heap.p);
    *out = o.p; *len = o.n;
    return 0;
bad:
    free(r.p); free(heap.p);
    return -1;
}
#undef FEW

/* ================================================================================================================================ */

/* ================================================================================================================================ */

/* Optional hash directory ("vcol.hashdir", XTN5 extension record, payload magic "HDI5"): maps BLAKE2b-64(seed, canonical value) -> chunk_id. */
static inline double hdi5_f16(uint16_t h) {
    uint32_t s = (uint32_t)(h >> 15) << 31, e = (h >> 10) & 31, m = h & 1023, u;
    if (!e) { if (!m) u = s; else { e = 1; while (!(m & 1024)) { m <<= 1; e--; } m &= 1023; u = s | ((e + 112) << 23) | (m << 13); } }
    else if (e == 31) u = s | 0x7F800000u | (m << 13);
    else u = s | ((e + 112) << 23) | (m << 13);
    float f; memcpy(&f, &u, 4); return (double)f;
}
static inline uint64_t hdi5_hash_val(const uint8_t seed[8], uint8_t kind, uint64_t bits) {
    uint8_t in[9], h8[8];
    in[0] = kind;
    for (int j = 0; j < 8; j++) in[1 + j] = (uint8_t)(bits >> (8 * j));
    w5_blake2b(h8, 8, seed, 8, in, 9);
    uint64_t h; memcpy(&h, h8, 8);
    return h;
}
static inline uint64_t hdi5_hash_bytes(const uint8_t seed[8], const uint8_t *p, uint64_t n) {
    uint8_t stack[256], *b = n + 1 <= sizeof stack ? stack : (uint8_t *)w5_alloc(n + 1), h8[8];
    b[0] = 's'; if (n) memcpy(b + 1, p, n);
    w5_blake2b(h8, 8, seed, 8, b, n + 1);
    if (b != stack) free(b);
    uint64_t h; memcpy(&h, h8, 8);
    return h;
}
typedef struct { uint32_t bucket, chunk; uint8_t tag; } HdiEntry;
static int hdi5_cmp_entry(const void *a, const void *b) {
    const HdiEntry *x = (const HdiEntry *)a, *y = (const HdiEntry *)b;
    if (x->bucket != y->bucket) return x->bucket < y->bucket ? -1 : 1;
    if (x->tag != y->tag) return x->tag < y->tag ? -1 : 1;
    return (x->chunk > y->chunk) - (x->chunk < y->chunk);
}
static inline int hdi5_build_col(const W5Enc *e, const W5In *in, uint32_t target_col, const uint8_t seed[8], uint8_t **out, uint64_t *out_len) {
    *out = NULL; *out_len = 0;
    uint32_t total_chunks = 0;
    uint32_t np_match = 0;
    for (uint32_t i = 0; i < e->nparts; i++) {
        const W5Part *p = &e->parts[i];
        int has = 0;
        for (uint32_t j = 0; j < p->ncols; j++) if (p->cols[j] == target_col) { has = 1; break; }
        if (has) { total_chunks += (uint32_t)p->n; np_match++; }
    }
    if (!np_match || !total_chunks) return 0;
    if (in->kind != W5I_NUMBERS && in->kind != W5I_DATETIME && in->kind != W5I_DECIMAL && in->kind != W5I_CHAR && in->kind != W5I_LABELS && in->kind != W5I_TEXT) return 0;
    uint64_t rows = in->rows;
    uint32_t cw = total_chunks <= 256 ? 1 : total_chunks <= 65536 ? 2 : 4;
    uint32_t bits = 0;
    while (bits < 20 && (1u << bits) * 8ull < rows) bits++;
    uint32_t nbuckets = 1u << bits;
    HdiEntry *ent = (HdiEntry *)w5_alloc((rows ? rows : 1) * sizeof *ent);
    uint64_t nent = 0, gbase = 0;
    for (uint32_t pi = 0; pi < e->nparts; pi++) {
        const W5Part *p = &e->parts[pi];
        int has = 0;
        for (uint32_t j = 0; j < p->ncols; j++) if (p->cols[j] == target_col) { has = 1; break; }
        if (!has) continue;
        for (uint64_t x = 0; x < p->rows; x++) {
            uint64_t r = p->first + x;
            if (r >= rows) break;
            if (in->valid && !in->valid[r]) continue;
            uint32_t ch = 0;
            if (p->flags & 2) {
                uint64_t g = x >> p->grain;
                const uint8_t *m = p->body.p + p->rowmap + (g >> 8) * 260;
                uint32_t bch; memcpy(&bch, m, 4);
                ch = bch + m[4 + (g & 255)];
            } else {
                ch = (uint32_t)(x >> p->chunk);
            }
            if (ch >= p->n) continue;
            uint64_t h = 0;
            int skip = 0;
            if (in->kind == W5I_TEXT) {
                uint64_t a = r ? in->ends[r - 1] : 0, b = in->ends[r];
                h = hdi5_hash_bytes(seed, in->bytes + a, b - a);
            } else if (in->kind == W5I_DATETIME || in->kind == W5I_DECIMAL) {
                int64_t v = ((const int64_t *)in->values)[r];
                h = hdi5_hash_val(seed, 'i', (uint64_t)v);
            } else if (in->kind == W5I_CHAR || in->kind == W5I_LABELS) {
                uint64_t v = in->codes[r];
                h = hdi5_hash_val(seed, 'u', v);
            } else if (in->nk == 'f') {
                double d = 0;
                if (in->nw == 2) { uint16_t u; memcpy(&u, (const uint8_t *)in->values + r * 2, 2); d = hdi5_f16(u); }
                else if (in->nw == 4) { float f; memcpy(&f, (const uint8_t *)in->values + r * 4, 4); d = (double)f; }
                else { memcpy(&d, (const uint8_t *)in->values + r * 8, 8); }
                if (isnan(d)) skip = 1;
                else { if (d == 0.0) d = 0.0; uint64_t u; memcpy(&u, &d, 8); h = hdi5_hash_val(seed, 'f', u); }
            } else if (in->nk == 'i') {
                int64_t v = 0;
                const uint8_t *q = (const uint8_t *)in->values + r * (uint64_t)in->nw;
                if (in->nw == 1) v = (int8_t)q[0];
                else if (in->nw == 2) { int16_t s; memcpy(&s, q, 2); v = s; }
                else if (in->nw == 4) { int32_t s; memcpy(&s, q, 4); v = s; }
                else memcpy(&v, q, 8);
                h = hdi5_hash_val(seed, 'i', (uint64_t)v);
            } else {
                uint64_t v = 0;
                const uint8_t *q = (const uint8_t *)in->values + r * (uint64_t)in->nw;
                if (in->nw == 1) v = q[0];
                else if (in->nw == 2) { uint16_t s; memcpy(&s, q, 2); v = s; }
                else if (in->nw == 4) { uint32_t s; memcpy(&s, q, 4); v = s; }
                else memcpy(&v, q, 8);
                h = hdi5_hash_val(seed, 'u', v);
            }
            if (skip) continue;
            ent[nent++] = (HdiEntry){bits ? (uint32_t)(h >> (64 - bits)) : 0u, (uint32_t)(gbase + ch), (uint8_t)(h & 0xFFu)};
        }
        gbase += p->n;
    }
    if (nent > 1) qsort(ent, nent, sizeof *ent, hdi5_cmp_entry);
    uint64_t uniq = 0;
    for (uint64_t k = 0; k < nent; k++) {
        if (!uniq || ent[k].bucket != ent[uniq - 1].bucket || ent[k].tag != ent[uniq - 1].tag || ent[k].chunk != ent[uniq - 1].chunk)
            ent[uniq++] = ent[k];
    }
    /* Smart cardinality gating: skip useless hashdir when average key hits >50% of chunks */
    if (total_chunks >= 8 && uniq > 0) {
        uint64_t nkeys = 0;
        for (uint64_t k = 0; k < uniq; k++) {
            if (!k || ent[k].bucket != ent[k - 1].bucket || ent[k].tag != ent[k - 1].tag) nkeys++;
        }
        if ((double)uniq > 0.5 * (double)nkeys * (double)total_chunks) { free(ent); return 0; }
    }
    uint64_t total_len = 24ull + 4ull * ((uint64_t)nbuckets + 1) + uniq * (1ull + cw);
    uint8_t *buf = (uint8_t *)w5_zalloc(total_len);
    memcpy(buf, "HDI5", 4);
    buf[4] = 1; buf[5] = (uint8_t)cw; buf[6] = (uint8_t)bits; buf[7] = 0;
    uint32_t u32_n = (uint32_t)uniq;
    memcpy(buf + 8, &u32_n, 4);
    memcpy(buf + 12, &total_chunks, 4);
    memcpy(buf + 16, seed, 8);
    uint8_t *offs = buf + 24, *data = offs + 4ull * ((uint64_t)nbuckets + 1);
    uint64_t pos = 0;
    for (uint32_t bk = 0; bk < nbuckets; bk++) {
        uint32_t o = (uint32_t)pos;
        memcpy(offs + 4ull * bk, &o, 4);
        while (pos < uniq && ent[pos].bucket == bk) {
            uint8_t *d = data + pos * (1ull + cw);
            d[0] = ent[pos].tag;
            for (uint32_t j = 0; j < cw; j++) d[1 + j] = (uint8_t)(ent[pos].chunk >> (8 * j));
            pos++;
        }
    }
    uint32_t oend = (uint32_t)pos;
    memcpy(offs + 4ull * nbuckets, &oend, 4);
    free(ent);
    *out = buf; *out_len = total_len;
    return 1;
}

/* ================================================================================================================================ */

/* Dynamic unique-value time-tree ("DTR5") for datetime columns.
 *   year (16b: bit15=leap, bit14=bce, bits13..10=millennium 0..15, bits9..8=256-yr timeframe 0..3, bits7..0=offset 0..255)
 *   month (4b), day (5b), hour (5b), minute (6b), second (6b), ms/us/ns/ps/fs/as (10b each). */
static const uint8_t W5TT_BITS[12] = {16, 4, 5, 5, 6, 6, 10, 10, 10, 10, 10, 10};

static inline int w5tt_is_leap(int32_t y) {
    return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}
uint16_t w5_year_encode(int32_t year) {
    uint16_t flags = 0;
    if (w5tt_is_leap(year)) flags |= 0x8000u;
    int32_t ay = year;
    if (year < 0) { flags |= 0x4000u; ay = -year; }
    if (ay > 15999) ay = 15999;
    uint16_t mill = (uint16_t)(ay / 1000);
    uint16_t rem = (uint16_t)(ay % 1000);
    uint16_t tf = (uint16_t)(rem >> 8);
    uint16_t off = (uint16_t)(rem & 0xFFu);
    return (uint16_t)(flags | (mill << 10) | (tf << 8) | off);
}
int32_t w5_year_decode(uint16_t code, int *is_leap, int *is_bce) {
    int leap = (code >> 15) & 1;
    int bce = (code >> 14) & 1;
    int32_t mill = (int32_t)((code >> 10) & 0xFu);
    int32_t tf = (int32_t)((code >> 8) & 0x3u);
    int32_t off = (int32_t)(code & 0xFFu);
    int32_t ay = mill * 1000 + (tf << 8) + off;
    if (is_leap) *is_leap = leap;
    if (is_bce) *is_bce = bce;
    return bce ? -ay : ay;
}

/* Howard Hinnant civil <-> days since 1970-01-01 */
static inline int64_t w5tt_days_from_civil(int32_t y, unsigned m, unsigned d) {
    int64_t yr = (int64_t)y - (m <= 2 ? 1 : 0);
    int64_t era = (yr >= 0 ? yr : yr - 399) / 400;
    uint64_t yoe = (uint64_t)(yr - era * 400);
    uint64_t doy = (153u * (m + (m > 2 ? (unsigned)-3 : 9u)) + 2u) / 5u + d - 1u;
    uint64_t doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097LL + (int64_t)doe - 719468LL;
}
static inline void w5tt_civil_from_days(int64_t z, int32_t *y, uint8_t *m, uint8_t *d) {
    z += 719468LL;
    int64_t era = (z >= 0 ? z : z - 146096LL) / 146097LL;
    uint64_t doe = (uint64_t)(z - era * 146097LL);
    uint64_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    int64_t yr = (int64_t)yoe + era * 400LL;
    uint64_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    uint64_t mp = (5u * doy + 2u) / 153u;
    unsigned day = (unsigned)(doy - (153u * mp + 2u) / 5u + 1u);
    unsigned mon = (unsigned)(mp + (mp < 10 ? 3 : (unsigned)-9));
    yr += (mon <= 2 ? 1 : 0);
    *y = (int32_t)yr;
    *m = (uint8_t)mon;
    *d = (uint8_t)day;
}
static inline int64_t w5tt_div_floor(int64_t a, int64_t b, int64_t *rem) {
    int64_t q = a / b, r = a % b;
    if (r < 0) { r += b; q -= 1; }
    *rem = r;
    return q;
}
int w5_epoch_to_dt(int64_t val, int unit, W5DateTime *out) {
    memset(out, 0, sizeof *out);
    if (val == INT64_MIN || unit < 0 || unit > 12) return -1;
    int64_t days = 0, sec = 0, sub_ns = 0, rem = 0;
    switch (unit) {
    case 0: out->year = (int32_t)(1970LL + val); out->month = 1; out->day = 1; break;
    case 1: {
        int64_t m = w5tt_div_floor(val, 12, &rem);
        out->year = (int32_t)(1970LL + m); out->month = (uint8_t)(rem + 1); out->day = 1;
        break;
    }
    case 2: days = val * 7LL; w5tt_civil_from_days(days, &out->year, &out->month, &out->day); break;
    case 3: days = val; w5tt_civil_from_days(days, &out->year, &out->month, &out->day); break;
    case 4: days = w5tt_div_floor(val, 24, &rem); out->hour = (uint8_t)rem; w5tt_civil_from_days(days, &out->year, &out->month, &out->day); break;
    case 5: {
        int64_t h = w5tt_div_floor(val, 60, &rem); out->minute = (uint8_t)rem;
        days = w5tt_div_floor(h, 24, &rem); out->hour = (uint8_t)rem;
        w5tt_civil_from_days(days, &out->year, &out->month, &out->day);
        break;
    }
    case 6: sec = val; break;
    case 7: sec = w5tt_div_floor(val, 1000, &rem); out->ms = (uint16_t)rem; break;
    case 8: {
        int64_t ms = w5tt_div_floor(val, 1000, &rem); out->us = (uint16_t)rem;
        sec = w5tt_div_floor(ms, 1000, &rem); out->ms = (uint16_t)rem;
        break;
    }
    case 9: {
        int64_t us = w5tt_div_floor(val, 1000, &rem); out->ns = (uint16_t)rem;
        int64_t ms = w5tt_div_floor(us, 1000, &rem); out->us = (uint16_t)rem;
        sec = w5tt_div_floor(ms, 1000, &rem); out->ms = (uint16_t)rem;
        break;
    }
    case 10: {
        int64_t ns = w5tt_div_floor(val, 1000, &rem); out->ps = (uint16_t)rem;
        int64_t us = w5tt_div_floor(ns, 1000, &rem); out->ns = (uint16_t)rem;
        int64_t ms = w5tt_div_floor(us, 1000, &rem); out->us = (uint16_t)rem;
        sec = w5tt_div_floor(ms, 1000, &rem); out->ms = (uint16_t)rem;
        break;
    }
    case 11: {
        int64_t ps = w5tt_div_floor(val, 1000, &rem); out->fs = (uint16_t)rem;
        int64_t ns = w5tt_div_floor(ps, 1000, &rem); out->ps = (uint16_t)rem;
        int64_t us = w5tt_div_floor(ns, 1000, &rem); out->ns = (uint16_t)rem;
        int64_t ms = w5tt_div_floor(us, 1000, &rem); out->us = (uint16_t)rem;
        sec = w5tt_div_floor(ms, 1000, &rem); out->ms = (uint16_t)rem;
        break;
    }
    case 12: {
        int64_t fs = w5tt_div_floor(val, 1000, &rem); out->as_ = (uint16_t)rem;
        int64_t ps = w5tt_div_floor(fs, 1000, &rem); out->fs = (uint16_t)rem;
        int64_t ns = w5tt_div_floor(ps, 1000, &rem); out->ps = (uint16_t)rem;
        int64_t us = w5tt_div_floor(ns, 1000, &rem); out->ns = (uint16_t)rem;
        int64_t ms = w5tt_div_floor(us, 1000, &rem); out->us = (uint16_t)rem;
        sec = w5tt_div_floor(ms, 1000, &rem); out->ms = (uint16_t)rem;
        break;
    }
    }
    (void)sub_ns;
    if (unit >= 6) {
        days = w5tt_div_floor(sec, 86400, &rem);
        out->hour = (uint8_t)(rem / 3600);
        rem %= 3600;
        out->minute = (uint8_t)(rem / 60);
        out->second = (uint8_t)(rem % 60);
        w5tt_civil_from_days(days, &out->year, &out->month, &out->day);
    }
    if (out->year < -15999 || out->year > 15999) return -1;
    out->is_leap = (uint8_t)w5tt_is_leap(out->year);
    out->is_bce = (uint8_t)(out->year < 0);
    return 0;
}
int w5_dt_to_epoch(const W5DateTime *dt, int unit, int64_t *out) {
    if (!dt || !out || unit < 0 || unit > 12) return -1;
    if (dt->year < -15999 || dt->year > 15999) return -1;
    if (unit == 0) { *out = (int64_t)dt->year - 1970LL; return 0; }
    if (unit == 1) { *out = ((int64_t)dt->year - 1970LL) * 12LL + (int64_t)(dt->month - 1); return 0; }
    int64_t days = w5tt_days_from_civil(dt->year, dt->month ? dt->month : 1, dt->day ? dt->day : 1);
    if (unit == 2) { *out = days / 7LL; return 0; }
    if (unit == 3) { *out = days; return 0; }
    if (unit == 4) { *out = days * 24LL + dt->hour; return 0; }
    if (unit == 5) { *out = (days * 24LL + dt->hour) * 60LL + dt->minute; return 0; }
    __int128 v = (__int128)days * 86400 + dt->hour * 3600 + dt->minute * 60 + dt->second;
    if (unit >= 7) v = v * 1000 + dt->ms;
    if (unit >= 8) v = v * 1000 + dt->us;
    if (unit >= 9) v = v * 1000 + dt->ns;
    if (unit >= 10) v = v * 1000 + dt->ps;
    if (unit >= 11) v = v * 1000 + dt->fs;
    if (unit >= 12) v = v * 1000 + dt->as_;
    if (v <= INT64_MIN || v > INT64_MAX) return -1;
    *out = (int64_t)v;
    return 0;
}

static inline uint16_t w5tt_field(const W5DateTime *d, int lv) {
    switch (lv) {
    case 0: return w5_year_encode(d->year);
    case 1: return d->month;
    case 2: return d->day;
    case 3: return d->hour;
    case 4: return d->minute;
    case 5: return d->second;
    case 6: return d->ms;
    case 7: return d->us;
    case 8: return d->ns;
    case 9: return d->ps;
    case 10: return d->fs;
    default: return d->as_;
    }
}
static inline void w5tt_set_field(W5DateTime *d, int lv, uint16_t v) {
    switch (lv) {
    case 0: { int l = 0, b = 0; d->year = w5_year_decode(v, &l, &b); d->is_leap = (uint8_t)l; d->is_bce = (uint8_t)b; break; }
    case 1: d->month = (uint8_t)v; break;
    case 2: d->day = (uint8_t)v; break;
    case 3: d->hour = (uint8_t)v; break;
    case 4: d->minute = (uint8_t)v; break;
    case 5: d->second = (uint8_t)v; break;
    case 6: d->ms = v; break;
    case 7: d->us = v; break;
    case 8: d->ns = v; break;
    case 9: d->ps = v; break;
    case 10: d->fs = v; break;
    default: d->as_ = v; break;
    }
}
static inline int w5tt_cmp_dt(const W5DateTime *a, const W5DateTime *b) {
    if (a->year != b->year) return a->year < b->year ? -1 : 1;
    if (a->month != b->month) return a->month < b->month ? -1 : 1;
    if (a->day != b->day) return a->day < b->day ? -1 : 1;
    if (a->hour != b->hour) return a->hour < b->hour ? -1 : 1;
    if (a->minute != b->minute) return a->minute < b->minute ? -1 : 1;
    if (a->second != b->second) return a->second < b->second ? -1 : 1;
    if (a->ms != b->ms) return a->ms < b->ms ? -1 : 1;
    if (a->us != b->us) return a->us < b->us ? -1 : 1;
    if (a->ns != b->ns) return a->ns < b->ns ? -1 : 1;
    if (a->ps != b->ps) return a->ps < b->ps ? -1 : 1;
    if (a->fs != b->fs) return a->fs < b->fs ? -1 : 1;
    return (a->as_ > b->as_) - (a->as_ < b->as_);
}
static inline int w5tt_cmp_key(int lv, uint16_t a, uint16_t b) {
    if (lv == 0) {
        int32_t ya = w5_year_decode(a, NULL, NULL), yb = w5_year_decode(b, NULL, NULL);
        return (ya > yb) - (ya < yb);
    }
    return (a > b) - (a < b);
}
typedef struct { const W5DateTime *dts; uint64_t idx; } TTItem;
static int w5tt_cmp_item(const void *p, const void *q) {
    const TTItem *a = (const TTItem *)p, *b = (const TTItem *)q;
    int c = w5tt_cmp_dt(&a->dts[a->idx], &b->dts[b->idx]);
    return c ? c : (a->idx > b->idx) - (a->idx < b->idx);
}
static inline void w5tt_put_bits(W5Buf *b, uint64_t *acc, int *nbits, uint16_t v, int w) {
    *acc |= (uint64_t)v << *nbits;
    *nbits += w;
    while (*nbits >= 8) { w5buf_u8(b, (uint8_t)(*acc & 0xFFu)); *acc >>= 8; *nbits -= 8; }
}
static inline void w5tt_put_uleb(W5Buf *b, uint32_t v) {
    do { uint8_t c = (uint8_t)(v & 0x7Fu); v >>= 7; if (v) c |= 0x80u; w5buf_u8(b, c); } while (v);
}

int w5tt_build(const W5DateTime *dts, uint64_t n, const uint8_t *valid, int unit,
               uint8_t **tree_out, uint64_t *tree_len, uint32_t *ids_out,
               uint32_t *n_unique_out, int *has_nat_out, char *err, size_t errlen) {
    *tree_out = NULL; *tree_len = 0; *n_unique_out = 0; *has_nat_out = 0;
    if (unit < 0 || unit > 12) { if (err && errlen) snprintf(err, errlen, "bad datetime unit"); return -1; }
    uint16_t mask = 1u; /* year always active */
    int has_nat = 0;
    TTItem *items = (TTItem *)w5_alloc((n ? n : 1) * sizeof *items);
    uint64_t m = 0;
    for (uint64_t i = 0; i < n; i++) {
        if (valid && !valid[i]) { has_nat = 1; continue; }
        const W5DateTime *d = &dts[i];
        if (d->month > 1) mask |= 1u << 1;
        if (d->day > 1) mask |= 1u << 2;
        if (d->hour) mask |= 1u << 3;
        if (d->minute) mask |= 1u << 4;
        if (d->second) mask |= 1u << 5;
        if (d->ms) mask |= 1u << 6;
        if (d->us) mask |= 1u << 7;
        if (d->ns) mask |= 1u << 8;
        if (d->ps) mask |= 1u << 9;
        if (d->fs) mask |= 1u << 10;
        if (d->as_) mask |= 1u << 11;
        items[m++] = (TTItem){dts, i};
    }
    int sorted = 1;                                                  /* times mostly come in order */
    for (uint64_t i = 1; i < m && sorted; i++) sorted = w5tt_cmp_item(&items[i - 1], &items[i]) < 0;
    if (!sorted) qsort(items, m, sizeof *items, w5tt_cmp_item);
    /* collect unique indices in sorted order and assign ids */
    uint64_t *u_idx = (uint64_t *)w5_alloc((m ? m : 1) * sizeof *u_idx);
    uint32_t U = 0;
    for (uint64_t i = 0; i < m; i++) {
        if (!U || w5tt_cmp_dt(&dts[items[i].idx], &dts[u_idx[U - 1]]) != 0) {
            u_idx[U++] = items[i].idx;
        }
        if (ids_out) ids_out[items[i].idx] = U - 1;
    }
    if (ids_out && has_nat) {
        for (uint64_t i = 0; i < n; i++) if (valid && !valid[i]) ids_out[i] = U;
    }
    free(items);

    int levels[12], D = 0;
    for (int lv = 0; lv < 12; lv++) if (mask & (1u << lv)) levels[D++] = lv;

    /* build per-level node arrays & child counts from sorted unique entries */
    uint16_t *vals[12] = {0};
    uint32_t *ccnt[12] = {0};
    uint32_t cnt[12] = {0};
    uint32_t *prev_node = NULL;
    if (U > 0) {
        prev_node = (uint32_t *)w5_zalloc(U * 4);
        for (int j = 0; j < D; j++) {
            int lv = levels[j];
            vals[j] = (uint16_t *)w5_alloc(U * 2);
            ccnt[j] = (uint32_t *)w5_zalloc(U * 4);
            uint32_t *cur_node = (uint32_t *)w5_alloc(U * 4);
            uint32_t nc = 0;
            for (uint32_t u = 0; u < U; u++) {
                uint16_t v = w5tt_field(&dts[u_idx[u]], lv);
                if (!u || prev_node[u] != prev_node[u - 1] || v != vals[j][nc - 1]) {
                    vals[j][nc] = v;
                    if (j > 0) ccnt[j - 1][prev_node[u]]++;
                    nc++;
                }
                cur_node[u] = nc - 1;
            }
            cnt[j] = nc;
            free(prev_node);
            prev_node = cur_node;
        }
        free(prev_node);
    }
    free(u_idx);

    W5Buf out = {0};
    w5buf_put(&out, "DTR5", 4);
    w5buf_u8(&out, 1);
    w5buf_u8(&out, (uint8_t)unit);
    w5buf_u16(&out, mask);
    w5buf_u32(&out, U);
    w5buf_u32(&out, has_nat ? 1u : 0u);
    for (int j = 0; j < D; j++) w5buf_u32(&out, cnt[j]);
    for (int j = 0; j < D; j++) {
        int bw = W5TT_BITS[levels[j]];
        uint64_t acc = 0; int nbits = 0;
        for (uint32_t k = 0; k < cnt[j]; k++) w5tt_put_bits(&out, &acc, &nbits, vals[j][k], bw);
        if (nbits) w5buf_u8(&out, (uint8_t)(acc & 0xFFu));
        if (j + 1 < D) for (uint32_t k = 0; k < cnt[j]; k++) w5tt_put_uleb(&out, ccnt[j][k]);
    }
    for (int j = 0; j < D; j++) { free(vals[j]); free(ccnt[j]); }
    *tree_out = out.p;
    *tree_len = out.n;
    *n_unique_out = U;
    *has_nat_out = has_nat;
    return 0;
}

struct W5TimeTree {
    uint8_t unit, depth, has_nat;
    uint16_t mask;
    uint32_t n_unique;
    int levels[12];
    uint32_t cnt[12];
    uint16_t *vals[12];
    uint32_t *child_off[12]; /* length cnt[j] + 1 for j < depth - 1 */
    uint32_t *parent[12];    /* length cnt[j] for j > 0 */
};

static inline uint32_t w5tt_get_bits(const uint8_t *p, uint64_t *bit_pos, int w) {
    uint64_t bp = *bit_pos;
    uint32_t v = 0;
    for (int b = 0; b < w; b++, bp++) {
        v |= (uint32_t)((p[bp >> 3] >> (bp & 7)) & 1u) << b;
    }
    *bit_pos = bp;
    return v;
}
W5TimeTree *w5tt_open(const uint8_t *buf, uint64_t len, char *err, size_t errlen) {
    if (!buf || len < 16 || memcmp(buf, "DTR5", 4)) { if (err && errlen) snprintf(err, errlen, "bad time tree"); return NULL; }
    uint8_t ver = buf[4], unit = buf[5];
    uint16_t mask; uint32_t U, flags;
    memcpy(&mask, buf + 6, 2); memcpy(&U, buf + 8, 4); memcpy(&flags, buf + 12, 4);
    if (ver != 1 || unit > 12 || !(mask & 1u) || (mask & ~0x0FFFu) || (flags & ~1u)) {
        if (err && errlen) snprintf(err, errlen, "bad time tree header");
        return NULL;
    }
    W5TimeTree *t = (W5TimeTree *)w5_zalloc(sizeof *t);
    t->unit = unit; t->mask = mask; t->n_unique = U; t->has_nat = (uint8_t)(flags & 1u);
    int D = 0;
    for (int lv = 0; lv < 12; lv++) if (mask & (1u << lv)) t->levels[D++] = lv;
    t->depth = (uint8_t)D;
    uint64_t at = 16;
    if (at + 4ull * (uint64_t)D > len) goto bad;
    for (int j = 0; j < D; j++) { memcpy(&t->cnt[j], buf + at, 4); at += 4; }
    if (t->cnt[D - 1] != U) goto bad;
    uint64_t least = at;                                             /* what the values of all levels take: checked before memory is taken for them */
    for (int j = 0; j < D; j++) least += ((uint64_t)t->cnt[j] * (uint64_t)W5TT_BITS[t->levels[j]] + 7ull) >> 3;
    if (least > len) goto bad;
    for (int j = 0; j < D; j++) {
        uint32_t c = t->cnt[j];
        int bw = W5TT_BITS[t->levels[j]];
        uint64_t vbytes = ((uint64_t)c * (uint64_t)bw + 7ull) >> 3;
        if (at + vbytes > len) goto bad;
        t->vals[j] = (uint16_t *)w5_alloc((size_t)(c ? c : 1) * 2);
        uint64_t bp = 0;
        for (uint32_t k = 0; k < c; k++) t->vals[j][k] = (uint16_t)w5tt_get_bits(buf + at, &bp, bw);
        at += vbytes;
        if (j + 1 < D) {
            t->child_off[j] = (uint32_t *)w5_alloc(((size_t)c + 1) * 4);
            t->parent[j + 1] = (uint32_t *)w5_alloc((size_t)(t->cnt[j + 1] ? t->cnt[j + 1] : 1) * 4);
            uint64_t off = 0;
            for (uint32_t k = 0; k < c; k++) {
                t->child_off[j][k] = (uint32_t)off;
                uint32_t v = 0, shift = 0;
                for (;;) {
                    if (at >= len || shift > 28) goto bad;
                    uint8_t byte = buf[at++];
                    v |= (uint32_t)(byte & 0x7Fu) << shift;
                    if (!(byte & 0x80u)) break;
                    shift += 7;
                }
                if (!v || off + v > t->cnt[j + 1]) goto bad;
                for (uint32_t z = 0; z < v; z++) t->parent[j + 1][off + z] = k;
                off += v;
            }
            if (off != t->cnt[j + 1]) goto bad;
            t->child_off[j][c] = (uint32_t)off;
        }
    }
    if (at != len) goto bad;
    return t;
bad:
    w5tt_close(t);
    if (err && errlen) snprintf(err, errlen, "corrupt time tree");
    return NULL;
}
void w5tt_close(W5TimeTree *t) {
    if (!t) return;
    for (int j = 0; j < 12; j++) { free(t->vals[j]); free(t->child_off[j]); free(t->parent[j]); }
    free(t);
}
uint32_t w5tt_count(const W5TimeTree *t) { return t ? t->n_unique : 0; }
uint16_t w5tt_level_mask(const W5TimeTree *t) { return t ? t->mask : 0; }
int w5tt_has_nat(const W5TimeTree *t) { return t ? t->has_nat : 0; }

int w5tt_reverse(const W5TimeTree *t, uint32_t leaf_id, W5DateTime *out) {
    if (!t || !out || leaf_id >= t->n_unique) return -1;
    memset(out, 0, sizeof *out);
    out->month = 1; out->day = 1;
    uint32_t idx = leaf_id;
    for (int j = (int)t->depth - 1; j >= 0; j--) {
        w5tt_set_field(out, t->levels[j], t->vals[j][idx]);
        if (j > 0) idx = t->parent[j][idx];
    }
    return 0;
}
int64_t w5tt_lookup(const W5TimeTree *t, const W5DateTime *dt) {
    if (!t || !dt || !t->n_unique) return -1;
    for (int lv = 0; lv < 12; lv++) {
        if (!(t->mask & (1u << lv))) {
            uint16_t def = (lv == 1 || lv == 2) ? 1 : 0;
            if (w5tt_field(dt, lv) != def) return -1;
        }
    }
    uint32_t lo = 0, hi = t->cnt[0];
    for (int j = 0; j < (int)t->depth; j++) {
        int lv = t->levels[j];
        uint16_t key = w5tt_field(dt, lv);
        uint32_t a = lo, b = hi, found = UINT32_MAX;
        while (a < b) {
            uint32_t mid = a + (b - a) / 2;
            int cmp = w5tt_cmp_key(lv, t->vals[j][mid], key);
            if (cmp == 0) { found = mid; break; }
            if (cmp < 0) a = mid + 1; else b = mid;
        }
        if (found == UINT32_MAX) return -1;
        if (j + 1 == (int)t->depth) return (int64_t)found;
        lo = t->child_off[j][found];
        hi = t->child_off[j][found + 1];
    }
    return -1;
}
int w5tt_range(const W5TimeTree *t, const W5DateTime *lo_dt, const W5DateTime *hi_dt, uint32_t *first_id, uint32_t *last_id) {
    if (!t || !lo_dt || !hi_dt || !t->n_unique || w5tt_cmp_dt(lo_dt, hi_dt) > 0) return 0;
    uint32_t a = 0, b = t->n_unique;
    while (a < b) {
        uint32_t mid = a + (b - a) / 2;
        W5DateTime d;
        w5tt_reverse(t, mid, &d);
        if (w5tt_cmp_dt(&d, lo_dt) < 0) a = mid + 1; else b = mid;
    }
    uint32_t f = a;
    if (f >= t->n_unique) return 0;
    a = f; b = t->n_unique;
    while (a < b) {
        uint32_t mid = a + (b - a) / 2;
        W5DateTime d;
        w5tt_reverse(t, mid, &d);
        if (w5tt_cmp_dt(&d, hi_dt) <= 0) a = mid + 1; else b = mid;
    }
    if (a <= f) return 0;
    *first_id = f;
    *last_id = a - 1;
    return 1;
}
