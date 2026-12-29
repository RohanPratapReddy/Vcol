/* utils/graphs/ids.c: from the number or name that a node or an edge has for its owner to its place, without reading the others (SPEC 19.20): "keys" below a tree, or below the nodes or the edges
 * of graphs. A hash with a random seed gives a bucket of about four entries; an entry is one byte of the hash and a row. The real key is compared always. Without the index the keys of the one
 * tree or graph are read. Part of vcol.c, before tree.c. */

#include "graph.h"

#define IDS_LEAST 65536                                     /* keys in one tree or graph. Measured: about 3 bytes for each, and the first question is hardly faster below this */

/* scope 0: the row of the tree stands in front, so that one id in a million trees does not fill one bucket. high: the upper half of a number of 128 bits */
static uint64_t ids_hash(const uint8_t *seed, int all, uint64_t row, const uint8_t *text, uint64_t n, uint64_t number, int high) {
    uint8_t few[256], *b = text && n > sizeof few - 10 ? (uint8_t *)w5_alloc(n + 10) : few, h[8];
    uint64_t at = 0, r = 0;
    if (!all) { b[at++] = 'r'; for (int k = 0; k < 8; k++) b[at++] = (uint8_t)(row >> (8 * k)); }
    b[at++] = text ? 's' : 'i';
    if (text) { if (n) memcpy(b + at, text, n); at += n; }
    else { for (int k = 0; k < 8; k++) b[at++] = (uint8_t)(number >> (8 * k)); for (int k = 0; k < 8; k++) b[at++] = high ? 0xFF : 0; }
    w5_blake2b(h, 8, seed, 16, b, at);
    if (b != few) free(b);
    for (int k = 0; k < 8; k++) r |= (uint64_t)h[k] << (8 * k);
    return r;
}
static uint64_t ids_bucket(uint64_t h, int bits) { return bits ? h >> (64 - bits) : 0; }

/* the index of the keys of column i, whose tree (or nodes, or edges) of row r are ends[r - 1] .. ends[r] of key. want: see W5TreeIn */
static int ids_write(W5B *b, uint32_t i, const W5In *key, const uint64_t *ends, uint64_t rows, int want) {
    const uint64_t total = rows ? ends[rows - 1] : 0;
    uint64_t n = 0, most = 0;
    if (!key || want < 0) return 0;
    if (want > W5IDS_ALL) return bld_fail(b, "no such kind of index for ids");
    for (uint64_t r = 0, x = 0; r < rows; r++) { const uint64_t was = n; for (; x < ends[r]; x++) n += !key->valid || key->valid[x]; if (n - was > most) most = n - was; }
    if (!n || (!want && (most <= IDS_LEAST || b->opt->optimize))) return 0;
    const int all = want == W5IDS_ALL, wide = total > UINT32_MAX;
    int bits = 0;
    while (bits < 47 && n >> (bits + 3)) bits++;                       /* 4 to 8 keys each */
    uint8_t *tail = (uint8_t *)bld_keep(b, w5_alloc(18));
    if (b->has_seed) memcpy(tail, b->seed, 16);
    else if (v9_random_bytes(tail, 16) != 0) return bld_fail(b, "no random bytes for the index of ids");
    tail[16] = (uint8_t)bits; tail[17] = (uint8_t)all;
    const uint64_t nb = 1ull << bits;
    uint64_t *h = (uint64_t *)w5_alloc(total * 8 + 8), *count = (uint64_t *)w5_zalloc(nb * 8 + 8), *at = (uint64_t *)w5_alloc(nb * 8 + 8);
    for (uint64_t r = 0, x = 0; r < rows; r++) for (; x < ends[r]; x++) {
        if (key->valid && !key->valid[x]) continue;
        if (key->kind == W5I_TEXT) { const uint64_t a = x ? key->ends[x - 1] : 0; h[x] = ids_hash(tail, all, r, key->ends[x] > a ? key->bytes + a : (const uint8_t *)"", key->ends[x] - a, 0, 0); }
        else { uint64_t v; memcpy(&v, (const uint8_t *)key->values + 8 * x, 8); h[x] = ids_hash(tail, all, r, NULL, 0, v, key->nk == 'i' && v >> 63); }
        count[ids_bucket(h[x], bits)]++;
    }
    for (uint64_t k = 0, sum = 0; k < nb; k++) { at[k] = sum; sum += count[k]; }
    W5A mark = owned(b, n, 1, 'u'), row = owned(b, n, wide ? 8 : 4, 'u');
    for (uint64_t x = 0; x < total; x++) {
        if (key->valid && !key->valid[x]) continue;
        const uint64_t to = at[ids_bucket(h[x], bits)]++;
        mark.p[to] = (uint8_t)h[x];
        w5a_set(row, to, x);
    }
    free(h); free(at);
    uint32_t nl;
    const uint32_t space = b->cols[i].space;
    const uint8_t *nm = kid(b, i, "keys", 4, &nl);
    Kw kw = {0};
    kw.tail = tail; kw.tail_len = 18;
    const uint32_t c = bld_add(b, nm, nl, 0x53, i, space, W5R_KEYS, NULL, NULL, 0, &kw), s = ends_col(b, c, space_of(b, space, nb), count, nb);
    free(count);
    nm = kid(b, c, "mark", 4, &nl); add_data(b, nm, nl, 0x50, c, s, W5R_UNITS, mark);
    nm = kid(b, c, "row", 3, &nl); add_data(b, nm, nl, wide ? 0x53 : 0x52, c, s, W5R_UNITS, row);
    return 0;
}

/* ---- reading */

static int64_t tree_space(const W5R *r, uint32_t i);
static uint64_t *tree_numbers(W5R *r, int c, uint64_t first, uint64_t n, char *err, size_t errlen);
static int ids_up(const void *a, const void *b) { const uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return (x > y) - (x < y); }
typedef struct { int ends, mark, row; } IdsCol;
/* what a file says about the index j of the nodes in space s. -> NULL, or what is wrong */
static const char *ids_rules(const W5R *r, uint32_t j, int64_t s, IdsCol *o) {
    const V5Col *k = &r->c[j];
    uint32_t tl, ll;
    const uint8_t *t = tail_of(r, j, &tl);
    *o = (IdsCol){-1, -1, -1};
    if (k->dtype != 0x53 || k->elem || k->rank || k->nulls || k->parts || tl != 18 || t[16] >= 48 || t[17] > 1 || r->kstart[j + 1] - r->kstart[j] != 3) return "a bad index of ids";
    for (uint32_t q = r->kstart[j]; q < r->kstart[j + 1]; q++) {
        const uint32_t c = r->kids[q];
        const uint8_t *l = label_of(r, c, &ll);
        if (r->c[c].role == ENDS) o->ends = (int)c;
        else if (r->c[c].role == UNITS && ll == 4 && !memcmp(l, "mark", 4)) o->mark = (int)c;
        else if (r->c[c].role == UNITS && ll == 3 && !memcmp(l, "row", 3)) o->row = (int)c;
        (void)tail_of(r, c, &tl);
        if (r->c[c].dtype != r->c[c].elem || r->c[c].rank || r->c[c].nulls || tl || r->kstart[c] != r->kstart[c + 1]) return "a bad index of ids";
    }
    if (o->ends < 0 || o->mark < 0 || o->row < 0) return "a bad index of ids";
    const int64_t in = w5r_space_of_ends(r, (uint32_t)o->ends);
    const uint32_t bs = r->c[o->ends].space;
    if (in < 0 || r->c[o->ends].elem != 0x53 || r->sp[in][0] != bs || r->sp[bs][0] != k->space || r->sp[bs][1] != 1ull << t[16] || r->sp[in][1] > r->sp[s][1]
        || r->c[o->mark].elem != 0x50 || (r->c[o->row].elem != 0x52 && r->c[o->row].elem != 0x53) || r->c[o->mark].space != (uint64_t)in || r->c[o->row].space != (uint64_t)in) return "a bad index of ids";
    return NULL;
}
/* the column whose nodes are asked for: a tree, or the nodes (what 0) or edges (1) of graphs */
static int64_t ids_table(W5R *r, uint32_t k, int what, const W5Id *id, char *err, size_t errlen) {
    if (k >= w5r_ncols(r)) return rd_fail(err, errlen, "no such column");
    int64_t i = w5r_named(r, k);
    if (r->c[i].dtype == W5T_GRAPH && (what == 0 || what == 1)) i = rd_kid(r, (uint32_t)i, what ? EDGES : NODES);
    else if (r->c[i].dtype != W5T_TREE || what) return rd_fail(err, errlen, "not a column of trees or graphs, or it has no such part");
    const int y = rd_kid(r, (uint32_t)i, KEY);
    if (y < 0) return rd_fail(err, errlen, "these nodes or edges have no ids of their own");
    if ((r->c[y].dtype == W5T_TEXT) != (id->text != NULL)) return rd_fail(err, errlen, r->c[y].dtype == W5T_TEXT ? "the ids of this column are texts" : "the ids of this column are whole numbers");
    return i;
}
static int ids_is(const W5Val *v, uint64_t j, const W5Id *id) {
    if (v->valid && !v->valid[j]) return 0;
    if (!id->text) { uint64_t x; if (v->kind != W5V_NUMBERS || v->w != 8) return 0; memcpy(&x, (const uint8_t *)v->data + 8 * j, 8); return x == (uint64_t)id->number; }
    if (v->kind != W5V_BYTES) return 0;
    const uint64_t a = j ? v->ends[j - 1] : 0;
    return v->ends[j] - a == id->len && !memcmp(v->bytes + a, id->text, id->len);
}
/* rows of nodes [first, first + n) with this id, rising. row: the tree they belong to, for an index by tree; UINT64_MAX: any. one: stop at the first */
static int ids_look(W5R *r, uint32_t i, uint64_t row, uint64_t first, uint64_t n, const W5Id *id, int one, uint64_t **out, uint64_t *many, char *err, size_t errlen) {
    const uint32_t y = (uint32_t)rd_kid(r, i, KEY);
    const int x = rd_kid(r, i, KEYS);
    uint64_t cap = 4, m = 0, *got = (uint64_t *)xmalloc(cap * 8), *b = NULL, *len = NULL, *rows = NULL;
    uint8_t *mark = NULL;
    int rc = -1;
#define IDS_PUT(v) do { if (m == cap) { cap *= 2; got = (uint64_t *)xrealloc(got, cap * 8); } got[m++] = (v); } while (0)
    if (n && x >= 0) {
        uint32_t tl;
        const uint8_t *t = tail_of(r, (uint32_t)x, &tl);
        IdsCol c;
        if (t[17] || row != UINT64_MAX) {
            const char *bad = ids_rules(r, (uint32_t)x, tree_space(r, i), &c);
            if (bad) { rd_fail(err, errlen, "%s", bad); goto out; }
            const uint64_t h = ids_hash(t, t[17], row, id->text, id->len, (uint64_t)id->number, r->c[y].dtype == 0x43 && id->number < 0);
            if (spans(r, (uint32_t)x, ids_bucket(h, t[16]), 1, &b, &len, err, errlen)) goto out;
            if (len[0] && (!(mark = raw1(r, (uint32_t)c.mark, b[0], len[0], err, errlen)) || !(rows = tree_numbers(r, c.row, b[0], len[0], err, errlen)))) goto out;
            for (uint64_t q = 0; q < len[0]; q++) {
                if (mark[q] != (uint8_t)h) continue;
                if (rows[q] >= r->c[y].rows) { rd_fail(err, errlen, "a bad index of ids"); goto out; }
                if (rows[q] < first || rows[q] - first >= n) continue;
                W5Val v;
                if (rd_values(r, y, rows[q], 1, &v, err, errlen)) goto out;
                const int is = ids_is(&v, 0, id);
                w5v_free(&v);
                if (is) { IDS_PUT(rows[q]); if (one) break; }
            }
            rc = 0;
            goto out;
        }
    }
    for (uint64_t at = 0; at < n;) {                                   /* no index that answers it: read the keys */
        const uint64_t z = n - at < 65536 ? n - at : 65536;
        W5Val v;
        if (rd_values(r, y, first + at, z, &v, err, errlen)) goto out;
        for (uint64_t q = 0; q < z && !(one && m); q++) if (ids_is(&v, q, id)) IDS_PUT(first + at + q);
        w5v_free(&v);
        at = one && m ? n : at + z;
    }
    rc = 0;
out:
#undef IDS_PUT
    free(b); free(len); free(rows); free(mark);
    if (rc) { free(got); return -1; }
    qsort(got, m, 8, ids_up);
    *out = got; *many = m;
    return 0;
}
int64_t w5r_node(W5R *r, uint32_t k, uint64_t row, int what, const W5Id *id, char *err, size_t errlen) {
    const int64_t i = ids_table(r, k, what, id, err, errlen);
    uint64_t *b, *n, *got, m;
    if (i < 0) return -2;
    if (row >= r->c[i].rows) return rd_fail(err, errlen, "rows out of range"), -2;
    if (spans(r, (uint32_t)i, row, 1, &b, &n, err, errlen)) return -2;
    const uint64_t first = b[0], many = n[0];
    free(b); free(n);
    if (ids_look(r, (uint32_t)i, row, first, many, id, 1, &got, &m, err, errlen)) return -2;
    const int64_t o = m ? (int64_t)(got[0] - first) : -1;
    free(got);
    return o;
}
int w5r_nodes(W5R *r, uint32_t k, int what, const W5Id *id, uint64_t **rows, uint64_t **nodes, uint64_t *n, char *err, size_t errlen) {
    const int64_t i = ids_table(r, k, what, id, err, errlen);
    uint64_t *got, m;
    *rows = *nodes = NULL; *n = 0;
    if (i < 0) return -1;
    if (ids_look(r, (uint32_t)i, UINT64_MAX, 0, r->sp[tree_space(r, (uint32_t)i)][1], id, 0, &got, &m, err, errlen)) return -1;
    uint64_t *at = (uint64_t *)xmalloc(m * 8 + 8), *ends = m ? tree_numbers(r, rd_kid(r, (uint32_t)i, ENDS), 0, r->c[i].rows, err, errlen) : NULL;
    if (m && !ends) { free(got); free(at); return -1; }
    for (uint64_t q = 0, z = 0; q < m; q++) {
        while (z < r->c[i].rows && ends[z] <= got[q]) z++;
        if (z == r->c[i].rows) { free(got); free(at); free(ends); return rd_fail(err, errlen, "nodes that are in no tree"); }
        at[q] = z; got[q] -= z ? ends[z - 1] : 0;
    }
    free(ends);
    *rows = at; *nodes = got; *n = m;
    return 0;
}
/* every key once in its bucket, and nothing else */
static int ids_verify(W5R *r, uint32_t i, char *err, size_t errlen) {
    const int x = rd_kid(r, i, KEYS), y = rd_kid(r, i, KEY);
    if (x < 0) return 0;
    const uint64_t n = r->c[y].rows, trees = r->c[i].rows;
    IdsCol c;
    uint32_t tl;
    const uint8_t *t = tail_of(r, (uint32_t)x, &tl);
    const char *bad = ids_rules(r, (uint32_t)x, tree_space(r, i), &c);
    if (bad) return rd_fail(err, errlen, "%s", bad);
    const uint64_t nk = r->c[c.row].rows, nb = r->c[c.ends].rows;
    uint64_t *ends = NULL, *buckets = NULL, *rows = NULL, *where = NULL, found = 0;
    uint8_t *mark = NULL;
    int rc = -1;
    if (n > default_limit() / 8) return rd_fail(err, errlen, "the index of ids is larger than the limit");
    if (!(ends = tree_numbers(r, rd_kid(r, i, ENDS), 0, trees, err, errlen)) || !(buckets = tree_numbers(r, c.ends, 0, nb, err, errlen)) || !(rows = tree_numbers(r, c.row, 0, nk, err, errlen))
        || (nk && !(mark = raw1(r, (uint32_t)c.mark, 0, nk, err, errlen)))) goto out;
    where = (uint64_t *)xmalloc(n * 8 + 8);
    memset(where, 0xFF, n * 8 + 8);
    for (uint64_t q = 0; q < nk; q++) { if (rows[q] >= n || where[rows[q]] != UINT64_MAX) goto wrong; where[rows[q]] = q; }
    for (uint64_t q = 0; q < nb; q++) if (buckets[q] < (q ? buckets[q - 1] : 0) || buckets[q] > nk) goto wrong;
    for (uint64_t at = 0, row = 0; at < n;) {
        const uint64_t z = n - at < 65536 ? n - at : 65536;
        W5Val v;
        if (rd_values(r, (uint32_t)y, at, z, &v, err, errlen)) goto out;
        int good = 1;
        for (uint64_t q = 0; q < z && good; q++) {
            while (row < trees && ends[row] <= at + q) row++;
            if (v.valid && !v.valid[q]) continue;
            uint64_t h, w = where[at + q], num = 0;
            if (v.kind == W5V_BYTES) { const uint64_t a = q ? v.ends[q - 1] : 0; h = ids_hash(t, t[17], row, v.bytes ? v.bytes + a : (const uint8_t *)"", v.ends[q] - a, 0, 0); }
            else { memcpy(&num, (const uint8_t *)v.data + 8 * q, 8); h = ids_hash(t, t[17], row, NULL, 0, num, r->c[y].dtype == 0x43 && num >> 63); }
            const uint64_t k = ids_bucket(h, t[16]);
            good = w != UINT64_MAX && w < buckets[k] && w >= (k ? buckets[k - 1] : 0) && mark[w] == (uint8_t)h;
            found++;
        }
        w5v_free(&v);
        if (!good) goto wrong;
        at += z;
    }
    if (found != nk) goto wrong;
    rc = 0;
    goto out;
wrong:
    rd_fail(err, errlen, "an index of ids that does not say where the ids are");
out:
    free(ends); free(buckets); free(rows); free(mark); free(where);
    return rc;
}
