/* codec/text.c: texts by predicted probabilities. Part of vcol.c, which includes it. */

/* see v5text.h */

enum { R_VALID = 1, R_ENDS = 2, R_UNITS = 3, R_INDEX = 4, R_UNIQUE = 5 };
#define TFAIL(m) do { if (err && errlen) snprintf(err, errlen, "%s", m); goto bad; } while (0)
#define TRY(x) do { if (x) goto bad; } while (0)

int v5_utf8(const uint8_t *s, uint64_t n) {
    return vk()->utf8(s, n);
}

static inline uint32_t child(V5File *f, uint32_t col, unsigned role) {
    uint64_t info[8]; V5Col c;
    v5_info(f, info);
    for (uint32_t k = col + 1; k < info[1]; k++) if (!v5_col(f, k, &c) && c.parent == col && c.role == role) return k;       /* a child comes after its parent */
    return V5_NONE;
}
static inline int by_id(const void *a, const void *b) { uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return (x > y) - (x < y); }
static inline uint32_t widen(const uint8_t *x, uint64_t k, unsigned w) { uint32_t v = 0; memcpy(&v, x + k * w, w); return v; }      /* little endian, as everywhere in this library */

/* m runs of rows [start, start + count) of a column of texts with ends and units -> offsets (rows + 1) and bytes */
static inline int values(V5File *f, uint32_t col, const uint64_t *start, const uint64_t *count, uint64_t m, V5Text *o, char *err, size_t errlen) {
    uint32_t ends = child(f, col, R_ENDS), units = child(f, col, R_UNITS);
    V5Col e, u; uint64_t n = 0, at = 1, total = 0; uint64_t *from = NULL, *len = NULL;
    if (ends == V5_NONE || units == V5_NONE || v5_col(f, ends, &e) || v5_col(f, units, &u) || e.width != 8 || u.width != 1 || u.rank) TFAIL("bad text column");
    for (uint64_t k = 0; k < m; k++) { if (start[k] > e.rows || count[k] > e.rows - start[k]) TFAIL("rows out of range"); n += count[k]; }
    if (n >> 40) TFAIL("rows out of range");
    o->values = n;
    from = (uint64_t *)malloc((m + 1) * 8); len = (uint64_t *)malloc((m + 1) * 8);
    if (!from || !len || !(o->offsets = (uint64_t *)big_alloc((n + 1) * 8))) TFAIL("out of memory");
    o->offsets[0] = 0;
    for (uint64_t k = 0; k < m; k++) {                                       /* ends in the file -> offsets in the output, run by run */
        uint64_t a = 0, one = 1, before = start[k] - 1, c = count[k], *x = o->offsets + at;
        from[k] = len[k] = 0;
        if (!c) continue;
        if (start[k]) TRY(v5_read(f, ends, &before, &one, 1, (uint8_t *)&a, 8, err, errlen));
        TRY(v5_read(f, ends, &start[k], &c, 1, (uint8_t *)x, 8 * c, err, errlen));
        if (!vk()->ends(x, c, a, a - total)) TFAIL("bad ends column");
        const uint64_t last = x[c - 1] + (a - total);
        if (last > u.rows) TFAIL("bad ends column");
        from[k] = a; len[k] = last - a; total += last - a; at += c;
        if (total >> 40) TFAIL("rows out of range");
    }
    if (!(o->data = (uint8_t *)big_alloc(total + 32))) TFAIL("out of memory");
    if (total) TRY(v5_read(f, units, from, len, m, o->data, total, err, errlen));
    o->bytes = total;
    free(from); free(len);
    return 0;
bad:
    free(from); free(len);
    return -1;
}

/* label table: "CLB4", width of a label, width of a length, 0, 0, (label, length, name)*, "clb4" */
static inline int labels(const uint8_t *b, uint64_t n, const uint8_t *codes, unsigned w, V5Text *o, char *err, size_t errlen) {
    uint32_t *place = NULL; uint64_t count = 0, bytes = 0;
    if (n < 12 || memcmp(b, "CLB4", 4) || memcmp(b + n - 4, "clb4", 4) || (b[4] != 1 && b[4] != 2) || (b[5] != 1 && b[5] != 2 && b[5] != 4)) TFAIL("bad label table");
    unsigned lw = b[4], sw = b[5];
    if (!(place = (uint32_t *)calloc(65536, 4))) TFAIL("out of memory");
    for (int pass = 0; pass < 2; pass++) {
        uint64_t at = 8, k = 0, d = 0;
        while (at < n - 4) {
            if (n - 4 - at < lw + sw) TFAIL("bad label table");
            uint32_t label = widen(b + at, 0, lw), size = widen(b + at + lw, 0, sw);
            at += lw + sw;
            if (size > n - 4 - at || (!pass && place[label])) TFAIL("bad label table");
            if (pass) { memcpy(o->data + d, b + at, size); o->offsets[k + 1] = d + size; }
            place[label] = (uint32_t)++k; at += size; d += size;
        }
        if (pass) break;
        count = k; bytes = d;
        o->offsets = (uint64_t *)malloc((count + 1) * 8); o->data = (uint8_t *)malloc(bytes + 32);
        if (!o->offsets || !o->data) TFAIL("out of memory");
        o->offsets[0] = 0;
    }
    for (uint64_t r = 0; r < o->rows; r++) {
        uint32_t k = place[widen(codes, r, w)];
        if (!k && (!o->valid || o->valid[r])) TFAIL("a row holds a label that is not in the table");
        o->ids[r] = k ? k - 1 : 0;
    }
    o->values = count; o->bytes = bytes;
    free(place);
    return 0;
bad:
    free(place);
    return -1;
}

int v5_text(V5File *f, uint32_t col, uint64_t start, uint64_t count, int utf8, V5Text *o, char *err, size_t errlen) {
    V5Col c, x, u = {0}; uint32_t valid, index, unique = V5_NONE; uint8_t *raw = NULL; uint32_t *ids = NULL; uint64_t *runs = NULL;
    memset(o, 0, sizeof *o);
    if (v5_col(f, col, &c)) TFAIL("no such column");
    if (start > c.rows || count > c.rows - start || count >> 40) TFAIL("rows out of range");
    o->rows = count;
    valid = child(f, col, R_VALID); index = child(f, col, R_INDEX);
    if (valid != V5_NONE) {
        uint8_t any = 0;
        if (v5_col(f, valid, &x) || x.width != 1) TFAIL("bad validity column");
        if (!(o->valid = (uint8_t *)malloc(count ? count : 1))) TFAIL("out of memory");
        if (count) TRY(v5_read(f, valid, &start, &count, 1, o->valid, count, err, errlen));
        for (uint64_t r = 0; r < count; r++) any |= o->valid[r];
        if (any > 1) TFAIL("validity value is not 0 or 1");
    }
    int label = c.dtype == 0xE8 || c.dtype == 0xE9;
    if (!label && index == V5_NONE) {
        TRY(values(f, col, &start, &count, 1, o, err, errlen));
    } else {
        if (label) { x = c; index = col; } else { unique = child(f, col, R_UNIQUE); if (unique == V5_NONE || v5_col(f, index, &x) || v5_col(f, unique, &u)) TFAIL("bad index column"); }
        if ((x.width != 1 && x.width != 2 && x.width != 4) || x.rank) TFAIL("bad index column");
        raw = (uint8_t *)malloc(count * x.width + 1); o->ids = (uint32_t *)malloc(count * 4 + 4);
        if (!raw || !o->ids) TFAIL("out of memory");
        if (count) TRY(v5_read(f, index, &start, &count, 1, raw, count * x.width, err, errlen));
        if (label) {
            if (x.width > 2 || c.extra_len < 4u * c.rank) TFAIL("bad label table");
            TRY(labels(c.extra + 4 * c.rank, c.extra_len - 4u * c.rank, raw, (unsigned)x.width, o, err, errlen));
        } else {
            uint32_t most = 0;
            if (x.width == 4) memcpy(o->ids, raw, count * 4);
            else if (x.width == 2) for (uint64_t r = 0; r < count; r++) { uint16_t v; memcpy(&v, raw + 2 * r, 2); o->ids[r] = v; }
            else for (uint64_t r = 0; r < count; r++) o->ids[r] = raw[r];
            for (uint64_t r = 0; r < count; r++) if (o->ids[r] > most) most = o->ids[r];
            if (count && most >= u.rows) TFAIL("an index is out of range");
            uint64_t all = u.rows, zero = 0, used = 0, m = 0;
            if (count >= all / 4) TRY(values(f, unique, &zero, &all, 1, o, err, errlen));       /* most of the table is used: all of it, in the order of the file */
            else {                                                           /* few rows of a large table: only their values, numbered again */
                ids = (uint32_t *)malloc(count * 4 + 4); runs = (uint64_t *)calloc(count * 2 + 2, 8);
                if (!ids || !runs) TFAIL("out of memory");
                memcpy(ids, o->ids, count * 4);
                qsort(ids, count, 4, by_id);
                for (uint64_t r = 0; r < count; r++) if (!used || ids[r] != ids[used - 1]) ids[used++] = ids[r];
                uint64_t *from = runs, *len = runs + count;
                for (uint64_t k = 0; k < used; k++) { if (m && from[m - 1] + len[m - 1] == ids[k]) len[m - 1]++; else { from[m] = ids[k]; len[m++] = 1; } }
                TRY(values(f, unique, from, len, m, o, err, errlen));
                for (uint64_t r = 0; r < count; r++) {
                    uint64_t lo = 0, hi = used;
                    while (hi - lo > 1) { uint64_t k = (lo + hi) / 2; if (ids[k] <= o->ids[r]) lo = k; else hi = k; }
                    o->ids[r] = (uint32_t)lo;
                }
            }
        }
    }
    if (utf8) {
        int bad_start = 0;
        for (uint64_t k = 0; k < o->values; k++) if (o->offsets[k] < o->bytes) bad_start |= (o->data[o->offsets[k]] & 0xC0) == 0x80;      /* all of it and every start are right: so is every value */
        if (bad_start || !v5_utf8(o->data, o->bytes)) TFAIL("text is not UTF-8");
    }
    free(raw); free(ids); free(runs);
    return 0;
bad:
    free(raw); free(ids); free(runs);
    v5_text_free(o);
    return -1;
}

/* rows of numbers of a table to texts, in blocks: first how long each is, then all of them side by side */
enum { TEXT_BLOCK = 1 << 16 };                                               /* rows; a value is shorter than 2^40, so the bytes of a block fit into 64 bits */
typedef struct { const uint64_t *offsets; const uint8_t *data, *x, *valid; unsigned w; uint64_t n, *at; uint8_t *out; uint64_t *ends; } TextJob;
static void text_sizes(uint64_t k, void *p) {
    const TextJob *j = (const TextJob *)p;
    const uint64_t a = k * TEXT_BLOCK, b = j->n - a < TEXT_BLOCK ? j->n : a + TEXT_BLOCK;
    uint64_t size = 0;
#define SIZES(T) for (uint64_t r = a; r < b; r++) { T q; memcpy(&q, j->x + r * sizeof q, sizeof q); const uint64_t l = j->offsets[q + 1] - j->offsets[q]; size += j->valid && !j->valid[r] ? 0 : l; }
    if (j->w == 1) SIZES(uint8_t) else if (j->w == 2) SIZES(uint16_t) else SIZES(uint32_t)
#undef SIZES
    j->at[k] = size;
}
static void text_blocks(uint64_t k, void *p) {
    const TextJob *j = (const TextJob *)p;
    const uint64_t a = k * TEXT_BLOCK, b = j->n - a < TEXT_BLOCK ? j->n : a + TEXT_BLOCK;
    uint64_t c = b, last = 0, at;
#define VALUE(r) const uint32_t q = widen(j->x, r, j->w); const uint64_t l = j->valid && !j->valid[r] ? 0 : j->offsets[q + 1] - j->offsets[q]
    while (c > a && last < 32) { VALUE(c - 1); last += l; c--; }             /* the kernel writes up to 32 bytes behind its rows: not into the next block, which another thread writes */
    at = vk()->texts(j->out, j->at[k], j->ends + a, j->offsets, j->data, j->x + a * j->w, j->w, j->valid ? j->valid + a : NULL, c - a);
    for (; c < b; c++) { VALUE(c); if (l) memcpy(j->out + at, j->data + j->offsets[q], l); at += l; j->ends[c] = at; }
#undef VALUE
}
/* the same with one value for every row, one after another: bytes, where each row ends, and valid. *ends and *bytes have room for 8 and 32 bytes more */
static inline int text_rows(V5File *f, uint32_t col, uint64_t start, uint64_t count, int utf8, uint8_t **bytes, uint64_t **ends, uint8_t **valid, char *err, size_t errlen) {
    V5Text t; V5Col c, x, u; uint8_t *raw = NULL, *out = NULL; uint64_t *e = NULL, *at = NULL, size = 0;
    const uint32_t index = child(f, col, R_INDEX), unique = child(f, col, R_UNIQUE), ok = child(f, col, R_VALID);
    memset(&t, 0, sizeof t);
    if (!v5_col(f, col, &c) && c.dtype != 0xE8 && c.dtype != 0xE9 && index != V5_NONE && unique != V5_NONE && !v5_col(f, index, &x) && !v5_col(f, unique, &u) && !x.rank &&
        (x.width == 1 || x.width == 2 || x.width == 4) && start <= c.rows && count <= c.rows - start && !(count >> 40) && count && count >= u.rows / 4) {
        /* numbers of a table: they are used as they lie in the file, and the table is read as a whole */
        const uint64_t zero = 0, all = u.rows; uint8_t any = 0; uint32_t top = 0; V5Col b;
        if (ok != V5_NONE) {
            if (v5_col(f, ok, &b) || b.width != 1) TFAIL("bad validity column");
            if (!(t.valid = (uint8_t *)malloc(count + 1))) TFAIL("out of memory");
            TRY(v5_read(f, ok, &start, &count, 1, t.valid, count, err, errlen));
            for (uint64_t r = 0; r < count; r++) any |= t.valid[r];
            if (any > 1) TFAIL("validity value is not 0 or 1");
        }
        if (!(raw = (uint8_t *)malloc(count * x.width))) TFAIL("out of memory");
        TRY(v5_read(f, index, &start, &count, 1, raw, count * x.width, err, errlen));
        if (x.width == 1) { uint8_t m = 0; for (uint64_t r = 0; r < count; r++) m = raw[r] > m ? raw[r] : m; top = m; }
        else if (x.width == 2) for (uint64_t r = 0; r < count; r++) { uint16_t v; memcpy(&v, raw + 2 * r, 2); top = v > top ? v : top; }
        else for (uint64_t r = 0; r < count; r++) { uint32_t v; memcpy(&v, raw + 4 * r, 4); top = v > top ? v : top; }
        if (top >= u.rows) TFAIL("an index is out of range");
        TRY(values(f, unique, &zero, &all, 1, &t, err, errlen));
        const uint64_t blocks = (count + TEXT_BLOCK - 1) / TEXT_BLOCK;
        const int hands = count < 2 * TEXT_BLOCK ? 1 : threads_for(0);
        if (!(at = (uint64_t *)malloc((blocks + 1) * 8))) TFAIL("out of memory");
        TextJob j = {.offsets = t.offsets, .data = t.data, .x = raw, .valid = t.valid, .w = (unsigned)x.width, .n = count, .at = at};
        w5_map(hands, blocks, text_sizes, &j);
        for (uint64_t k = 0; k < blocks; k++) { const uint64_t n = at[k]; at[k] = size; if (n >> 56 || (size += n) >> 46) TFAIL("too much text"); }
        at[blocks] = size;
        out = (uint8_t *)big_alloc(size + 32); e = (uint64_t *)big_alloc(count * 8 + 8);
        if (!out || !e) TFAIL("out of memory");
        if (utf8) {
            int bad_start = 0;
            for (uint64_t k = 0; k < t.values; k++) if (t.offsets[k] < t.bytes) bad_start |= (t.data[t.offsets[k]] & 0xC0) == 0x80;
            if (bad_start || !v5_utf8(t.data, t.bytes)) TFAIL("text is not UTF-8");
        }
        j.out = out; j.ends = e;
        w5_map(hands, blocks, text_blocks, &j);
        *valid = t.valid; t.valid = NULL;
    } else {
        int same = 1;
        if (v5_text(f, col, start, count, utf8, &t, err, errlen)) return -1;
        if (!t.ids && t.valid) for (uint64_t r = 0; r < count; r++) same &= t.valid[r] || t.offsets[r + 1] == t.offsets[r];
        if (!t.ids && same) {                                                /* a value for every row already */
            memmove(t.offsets, t.offsets + 1, count * 8);
            out = t.data; e = t.offsets; t.data = NULL; t.offsets = NULL;
        } else {
            size = v5_text_size(t.offsets, t.ids, t.valid, count);
            out = (uint8_t *)big_alloc(size + 32); e = (uint64_t *)big_alloc(count * 8 + 8);
            if (!out || !e) TFAIL("out of memory");
            v5_text_flat(t.offsets, t.data, t.ids, t.valid, count, e, out);
            memmove(e, e + 1, count * 8);
        }
        *valid = t.valid; t.valid = NULL;
    }
    *bytes = out; *ends = e;
    free(raw); free(at); v5_text_free(&t);
    return 0;
bad:
    free(raw); free(at); free(out); free(e); v5_text_free(&t);
    return -1;
}

void v5_text_free(V5Text *t) {
    free(t->offsets); free(t->data); free(t->ids); free(t->valid);
    memset(t, 0, sizeof *t);
}

/* ------------------------------------------------------------------ work on the arrays */

uint64_t v5_text_size(const uint64_t *offsets, const uint32_t *ids, const uint8_t *valid, uint64_t rows) {
    uint64_t n = 0;
    for (uint64_t r = 0; r < rows; r++) if (!valid || valid[r]) { uint64_t k = ids ? ids[r] : r; n += offsets[k + 1] - offsets[k]; }
    return n;
}
void v5_text_flat(const uint64_t *offsets, const uint8_t *data, const uint32_t *ids, const uint8_t *valid, uint64_t rows, uint64_t *out_offsets, uint8_t *out) {
    uint64_t at = 0;
    out_offsets[0] = 0;
    for (uint64_t r = 0; r < rows; r++) {
        if (!valid || valid[r]) { uint64_t k = ids ? ids[r] : r, n = offsets[k + 1] - offsets[k]; if (n) memcpy(out + at, data + offsets[k], n); at += n; }
        out_offsets[r + 1] = at;
    }
}
static inline int order(const uint8_t *a, uint64_t n, const uint8_t *b, uint64_t m) {
    uint64_t l = n < m ? n : m; int c = l ? memcmp(a, b, l) : 0;
    return c ? c : (n > m) - (n < m);
}
void v5_text_match(const uint64_t *offsets, const uint8_t *data, uint64_t values_, const uint8_t *low, uint64_t low_len, const uint8_t *high, uint64_t high_len, uint8_t *out) {
    for (uint64_t k = 0; k < values_; k++) {
        const uint8_t *p = data + offsets[k]; uint64_t n = offsets[k + 1] - offsets[k];
        out[k] = order(p, n, low, low_len) >= 0 && order(p, n, high, high_len) <= 0;
    }
}

typedef struct { const uint8_t *p; uint64_t n, count; uint32_t k; } Value;
static inline int by_value(const void *a, const void *b) { const Value *x = (const Value *)a, *y = (const Value *)b; return order(x->p, x->n, y->p, y->n); }
static inline int by_count(const void *a, const void *b) { const Value *x = (const Value *)a, *y = (const Value *)b; return x->count != y->count ? (x->count < y->count ? 1 : -1) : (x->k > y->k) - (x->k < y->k); }
int64_t v5_text_sort(const uint8_t *s, const uint64_t *ends, uint32_t *number, uint64_t n, const uint32_t *first, uint64_t m, int by, uint64_t *out_ends, uint8_t *out) {
    Value *v = (Value *)malloc(m * sizeof *v + 1); uint32_t *place = (uint32_t *)malloc(m * 4 + 1); uint64_t at = 0;
    if (!v || !place) { free(v); free(place); return -1; }
    for (uint64_t k = 0; k < m; k++) { uint64_t a = first[k] ? ends[first[k] - 1] : 0; v[k].p = s + a; v[k].n = ends[first[k]] - a; v[k].count = 0; v[k].k = (uint32_t)k; }
    for (uint64_t r = 0; r < n; r++) v[number[r]].count++;
    qsort(v, m, sizeof *v, by == 1 ? by_value : by_count);
    for (uint64_t k = 0; k < m; k++) { if (v[k].n) memcpy(out + at, v[k].p, v[k].n); at += v[k].n; out_ends[k] = at; place[v[k].k] = (uint32_t)k; }
    for (uint64_t r = 0; r < n; r++) number[r] = place[number[r]];
    free(v); free(place);
    return (int64_t)at;
}
#undef TFAIL
#undef TRY
