/* table/convert.c: CSV, JSON lines, statistics, filters, upsert, batches, Arrow. Part of vcol.c, which includes it. */

/* CSV and JSON lines <-> tables, see w5conv.h. */

int64_t w5_parse_datetime(const uint8_t *s, uint64_t n, int unit, int *ok);

static inline int conv_fail(char *err, size_t errlen, const char *f, ...) {
    va_list a;
    va_start(a, f);
    if (err && errlen) vsnprintf(err, errlen, f, a);
    va_end(a);
    return -1;
}
static inline void *conv_xrealloc(void *p, size_t n) { p = realloc(p, n ? n : 1); if (!p) { fputs("vcol: out of memory\n", stderr); abort(); } return p; }
static inline void *conv_kept(W5Keep *k, void *p) {
    if (k->n == k->cap) { k->cap = k->cap * 2 + 16; k->p = (void **)conv_xrealloc(k->p, k->cap * sizeof *k->p); }
    k->p[k->n++] = p;
    return p;
}
static inline void *conv_kalloc(W5Keep *k, size_t n) { return conv_kept(k, calloc(1, n ? n : 1)); }

typedef struct { uint8_t *p; uint64_t n, cap; } conv_Buf;
static inline void conv_put(conv_Buf *b, const void *p, uint64_t n) {
    if (b->n + n > b->cap) { b->cap = (b->n + n) * 2 + 64; b->p = (uint8_t *)conv_xrealloc(b->p, b->cap); }
    if (n) memcpy(b->p + b->n, p, n);
    b->n += n;
}
static inline void putc_(conv_Buf *b, uint8_t c) { conv_put(b, &c, 1); }

/* ---------------------------------------------------------------- one column of cells, its type found from all of them */

typedef struct { conv_Buf bytes, ends, valid; uint64_t rows; int nulls; } Cells;
static inline void cell(Cells *c, const uint8_t *p, uint64_t n, int null) {
    conv_put(&c->bytes, p, n);
    uint64_t e = c->bytes.n;
    conv_put(&c->ends, &e, 8);
    putc_(&c->valid, (uint8_t)!null);
    c->nulls |= null;
    c->rows++;
}
static inline int ieq(const uint8_t *p, uint64_t n, const char *s) { if (n != strlen(s)) return 0; for (uint64_t k = 0; k < n; k++) if ((p[k] >= 'A' && p[k] <= 'Z' ? p[k] | 32 : p[k]) != (uint8_t)s[k]) return 0; return 1; }
static inline int as_int(const uint8_t *p, uint64_t n, int64_t *v) {
    char t[32];
    if (!n || n > 20) return 0;
    if (n < 19 && ((p[0] >= '0' && p[0] <= '9') || p[0] == '-')) {
        const uint64_t neg = p[0] == '-';
        int64_t x = 0;
        for (uint64_t k = neg; k < n; k++) { if (p[k] < '0' || p[k] > '9') return 0; x = x * 10 + (p[k] - '0'); }
        if (n == neg) return 0;
        *v = neg ? -x : x;
        return 1;
    }
    memcpy(t, p, n); t[n] = 0;
    char *e;
    errno = 0;
    long long x = strtoll(t, &e, 10);
    if (e != t + n || errno || t[0] == ' ' || t[0] == '+') return 0;
    *v = x;
    return 1;
}
static inline int as_float(const uint8_t *p, uint64_t n, double *v) {
    char t[64];
    if (float_plain(p, n, v)) return 1;
    if (!n || n > 63 || p[0] == ' ' || p[n - 1] == ' ') return 0;
    memcpy(t, p, n); t[n] = 0;
    if (ieq(p, n, "nan")) { *v = NAN; return 1; }
    if (ieq(p, n, "inf") || ieq(p, n, "+inf") || ieq(p, n, "infinity")) { *v = INFINITY; return 1; }
    if (ieq(p, n, "-inf") || ieq(p, n, "-infinity")) { *v = -INFINITY; return 1; }
    for (uint64_t k = 0; k < n; k++) if (!p[k] || !strchr("0123456789+-.eE", p[k])) return 0;
    char *e;
    *v = strtod(t, &e);
    return !*e;
}
/* a date or a date and time; its unit: D for dates, s / ms / us / ns by the digits of the fraction */
static inline int date_unit(const uint8_t *p, uint64_t n) {
    if (n < 10 || p[4] != '-' || p[7] != '-') return -1;
    for (int k = 0; k < 4; k++) if (p[k] < '0' || p[k] > '9') return -1;
    if (n == 10) return 3;
    if (p[10] != 'T' && p[10] != ' ') return -1;
    const uint8_t *dot = memchr(p, '.', n);
    int fd = dot ? (int)(n - (uint64_t)(dot - p) - 1) : 0;
    return fd == 0 ? 6 : fd <= 3 ? 7 : fd <= 6 ? 8 : 9;
}
/* what all cells of a column have in common; more cells can only take something away, so it can be found piece by piece. unit: -2: no cell yet, -1: no dates */
typedef struct { int any, isb, isi, isf, unit; } CType;
static const CType conv_open_type = {0, 1, 1, 1, -2};
static inline void conv_guess(const Cells *c, CType *t) {
    const uint8_t *b = c->bytes.p ? c->bytes.p : (const uint8_t *)"";
    const uint64_t *e = (const uint64_t *)(const void *)c->ends.p;
    const uint8_t *valid = c->valid.p;
    int isb = t->isb, isi = t->isi, isf = t->isf, unit = t->unit, any = t->any;
    for (uint64_t r = 0; r < c->rows && (!any || isb || isi || isf || unit != -1); r++) {
        if (!valid[r]) continue;
        any = 1;
        const uint8_t *p = b + (r ? e[r - 1] : 0);
        uint64_t n = e[r] - (r ? e[r - 1] : 0);
        int64_t iv; double fv;
        if (isb && !ieq(p, n, "true") && !ieq(p, n, "false")) isb = 0;
        if (isi && !as_int(p, n, &iv)) isi = 0;
        if (isf && !isi && !as_float(p, n, &fv)) isf = 0;
        if (unit != -1) {
            int u = date_unit(p, n), ok = 0;
            if (u >= 0) w5_parse_datetime(p, n, u, &ok);
            if (u < 0 || !ok) unit = -1;
            else if (u > unit) unit = u;
        }
    }
    *t = (CType){any, isb, isi, isf, unit};
}
static inline void conv_both(CType *t, const CType *o) {              /* the cells of both */
    t->any |= o->any; t->isb &= o->isb; t->isi &= o->isi; t->isf &= o->isf;
    t->unit = t->unit == -1 || o->unit == -1 ? -1 : t->unit > o->unit ? t->unit : o->unit;
}
/* t NULL: a text, whatever it looks like. The cells are used up */
static inline void conv_make(Cells *c, const CType *t, const uint8_t *name, uint32_t nl, W5In *o, W5Keep *k) {
    memset(o, 0, sizeof *o);
    o->name = name; o->name_len = nl; o->rows = c->rows;
    const uint8_t *b = c->bytes.p ? c->bytes.p : (const uint8_t *)"";
    const uint64_t *e = (const uint64_t *)(const void *)c->ends.p;
    const uint8_t *valid = c->valid.p;
    const int any = t && t->any, isb = t && t->isb, isi = t && t->isi, isf = t && t->isf, unit = t ? t->unit : -1;
    const uint64_t rows = c->rows;
    conv_kept(k, c->valid.p);                                        /* freed with the rest: the cells below still read it */
    o->valid = c->nulls ? valid : NULL;
    if (any && (isb || isi || isf)) {
        o->kind = W5I_NUMBERS;
        o->nk = isb ? 'b' : isi ? 'i' : 'f'; o->nw = isb ? 1 : 8;
        uint8_t *d = (uint8_t *)conv_kalloc(k, rows * (uint64_t)o->nw + 8);
        for (uint64_t r = 0; r < rows; r++) {
            if (!valid[r]) continue;
            const uint8_t *p = b + (r ? e[r - 1] : 0);
            uint64_t n = e[r] - (r ? e[r - 1] : 0);
            if (isb) d[r] = ieq(p, n, "true");
            else if (isi) { int64_t x = 0; as_int(p, n, &x); memcpy(d + 8 * r, &x, 8); }
            else { int64_t i = 0; double x = 0; if (as_int(p, n, &i)) x = (double)i; else as_float(p, n, &x); memcpy(d + 8 * r, &x, 8); }
        }
        o->values = d;
        free(c->bytes.p); free(c->ends.p);
        return;
    }
    if (any && unit >= 0) {
        o->kind = W5I_DATETIME; o->unit = unit; o->valid = NULL;
        int64_t *d = (int64_t *)conv_kalloc(k, rows * 8 + 8);
        for (uint64_t r = 0; r < rows; r++) {
            int ok;
            d[r] = valid[r] ? w5_parse_datetime(b + (r ? e[r - 1] : 0), e[r] - (r ? e[r - 1] : 0), unit, &ok) : INT64_MIN;
        }
        o->values = d;
        free(c->bytes.p); free(c->ends.p);
        return;
    }
    o->kind = W5I_TEXT;
    o->bytes = (const uint8_t *)conv_kept(k, c->bytes.p ? c->bytes.p : calloc(1, 1));
    o->ends = (const uint64_t *)conv_kept(k, c->ends.p ? c->ends.p : calloc(1, 8));
}
static inline void conv_typed(Cells *c, int text, const uint8_t *name, uint32_t nl, W5In *o, W5Keep *k) {      /* text: JSON says that it is one, also "2.5" */
    CType t = conv_open_type;
    if (!text) conv_guess(c, &t);
    conv_make(c, text ? NULL : &t, name, nl, o, k);
}

/* ---------------------------------------------------------------- CSV */

/* the next field at *at: its bytes (quotes taken away) into f; *end_row when it ends a row; 0 at the end of the file */
static inline int field(const uint8_t *p, uint64_t n, uint64_t *at, conv_Buf *f, int *quoted, int *end_row) {
    uint64_t i = *at;
    f->n = 0; *quoted = 0; *end_row = 0;
    if (i >= n) return 0;
    if (p[i] == '"') {
        *quoted = 1;
        i++;
        for (;;) {
            if (i >= n) return -1;
            const uint8_t *q = (const uint8_t *)memchr(p + i, '"', (size_t)(n - i));
            if (!q) return -1;
            conv_put(f, p + i, (uint64_t)(q - p) - i); i = (uint64_t)(q - p);
            if (i + 1 < n && p[i + 1] == '"') { putc_(f, '"'); i += 2; continue; }
            i++; break;
        }
    } else {
        uint64_t s = i;
        while (i < n && p[i] != ',' && p[i] != '\n' && p[i] != '\r') i++;
        conv_put(f, p + s, i - s);
    }
    if (i < n && p[i] == ',') i++;
    else { if (i < n && p[i] == '\r') i++; if (i < n && p[i] == '\n') i++; *end_row = 1; }
    if (i >= n) *end_row = 1;
    *at = i;
    return 1;
}
enum { CONV_OWN, CONV_TEXT, CONV_DOCS, CONV_SKIP };                   /* what becomes of a column: the type of its cells, the text as it stands in the file, JSON, nothing */
/* A file without quotes ends its rows at every line end, so its parts can be read at once. Whatever is wrong with a row is said by the way for all files, which knows its number */
typedef struct { const uint8_t *p; uint64_t *cut; uint32_t parts, n; Cells *c; int bad; uint8_t **names; const uint32_t *nlen; W5In *out; W5Keep *keep; CType *types; Cells *first; const uint8_t *as; V9Part *tell; } CsvParts;      /* types: they are only looked for, or (as) known already */
#define CONV_TELL (1u << 20)                                          /* so many bytes are read before it is told. A step of reading counts every byte three times: twice when it is read, once when its column is made */
static void csv_part(uint64_t x, void *arg) {
    CsvParts *s = (CsvParts *)arg;
    Cells *c = s->c + x * s->n;
    conv_Buf f = {0};
    int q, end;
    uint64_t told = s->cut[x];
    for (uint64_t at = s->cut[x], stop = s->cut[x + 1]; at < stop && !__atomic_load_n(&s->bad, __ATOMIC_RELAXED);) {
        uint32_t k = 0;
        if (at - told >= CONV_TELL) { v9_part_add(s->tell, 2 * (at - told)); told = at; }
        if (s->p[at] == '\n' || s->p[at] == '\r') { at++; continue; }
        for (end = 0; !end && k < s->n;) { field(s->p, stop, &at, &f, &q, &end); cell(&c[k++], f.p, f.n, !f.n); }
        if (!end || k != s->n) __atomic_store_n(&s->bad, 1, __ATOMIC_RELAXED);
    }
    v9_part_add(s->tell, 2 * (s->cut[x + 1] - told));
    free(f.p);
}
static void cells_free(Cells *c) { free(c->bytes.p); free(c->ends.p); free(c->valid.p); memset(c, 0, sizeof *c); }
static void cells_first(const Cells *c, Cells *first) {               /* the first one that is not empty */
    const uint64_t *e = (const uint64_t *)(const void *)c->ends.p;
    for (uint64_t r = 0; r < c->rows && !first->rows; r++) if (c->valid.p[r]) cell(first, c->bytes.p + (r ? e[r - 1] : 0), e[r] - (r ? e[r - 1] : 0), 0);
}
static void csv_look(uint64_t x, void *arg) {                         /* one part of one column */
    CsvParts *s = (CsvParts *)arg;
    CType t = conv_open_type;
    conv_guess(&s->c[x], &t);
    s->types[s->n + x] = t;
}
static void csv_column(uint64_t k, void *arg) {                       /* the parts of a column become one, and get their type */
    CsvParts *s = (CsvParts *)arg;
    Cells all = {0};
    if (s->as && s->as[k] == CONV_SKIP) { for (uint32_t x = 0; x < s->parts; x++) cells_free(&s->c[x * (uint64_t)s->n + k]); return; }
    for (uint32_t x = 0; x < s->parts; x++) { const Cells *c = &s->c[x * (uint64_t)s->n + k]; all.bytes.cap += c->bytes.n; all.rows += c->rows; all.nulls |= c->nulls; }
    all.bytes.p = (uint8_t *)conv_xrealloc(NULL, (size_t)all.bytes.cap);
    all.ends.p = (uint8_t *)conv_xrealloc(NULL, (size_t)all.rows * 8); all.valid.p = (uint8_t *)conv_xrealloc(NULL, (size_t)all.rows);
    all.ends.cap = all.rows * 8; all.valid.cap = all.rows;
    for (uint32_t x = 0; x < s->parts; x++) {
        Cells *c = &s->c[x * (uint64_t)s->n + k];
        const uint64_t base = all.bytes.n, *from = (const uint64_t *)(const void *)c->ends.p;
        uint64_t *to = (uint64_t *)(void *)(all.ends.p + all.ends.n);
        for (uint64_t r = 0; r < c->rows; r++) to[r] = base + from[r];
        all.ends.n += c->rows * 8;
        conv_put(&all.bytes, c->bytes.p, c->bytes.n); conv_put(&all.valid, c->valid.p, c->valid.n);
        free(c->bytes.p); free(c->ends.p); free(c->valid.p);
        memset(c, 0, sizeof *c);
    }
    v9_part_add(s->tell, (s->cut[s->parts] - s->cut[0]) / s->n);
    if (s->as) conv_make(&all, s->as[k] == CONV_TEXT ? NULL : &s->types[k], s->names[k], s->nlen[k], &s->out[k], &s->keep[k]);
    else conv_typed(&all, 0, s->names[k], s->nlen[k], &s->out[k], &s->keep[k]);
}
/* types and first: nothing is made, they learn from these rows, and rows is how many there are. types and as: made as it says */
static int csv_parts(const uint8_t *p, uint64_t at, uint64_t size, uint32_t n, uint8_t **names, const uint32_t *nlen, W5In *out, W5Keep *keep, CType *types, Cells *first, const uint8_t *as, uint64_t *rows) {      /* 1: done, 0: not this way */
    const int threads = threads_for(0);
    if (threads < 2 || size - at < 1u << 20 || (uint64_t)n * 64 > (size - at) / (uint64_t)threads || memchr(p + at, '"', (size_t)(size - at))) return 0;
    CsvParts s = {.p = p, .n = n, .parts = (uint32_t)threads, .names = names, .nlen = nlen, .out = out, .first = first, .as = as, .tell = v9_part_here()};
    CType *own = first ? (CType *)calloc(((size_t)threads + 1) * n, sizeof *own) : NULL;      /* n free places, then those of the parts */
    s.types = first ? own : types;
    s.cut = (uint64_t *)calloc((size_t)threads + 1, 8);
    s.c = (Cells *)calloc((size_t)threads * n, sizeof *s.c);
    s.keep = (W5Keep *)calloc(n, sizeof *s.keep);
    if (!s.cut || !s.c || !s.keep || (first && !own)) s.bad = 1;
    else {
        s.cut[0] = at; s.cut[threads] = size;
        for (int k = 1; k < threads; k++) {
            uint64_t x = at + (size - at) / (uint64_t)threads * (uint64_t)k;
            if (x < s.cut[k - 1]) x = s.cut[k - 1];
            const uint8_t *e = (const uint8_t *)memchr(p + x, '\n', (size_t)(size - x));
            s.cut[k] = e ? (uint64_t)(e - p) + 1 : size;
        }
        w5_map(threads, s.parts, csv_part, &s);
        if (!s.bad && first) {
            w5_map(threads, (uint64_t)threads * n, csv_look, &s);
            for (uint64_t x = 0; x < (uint64_t)threads; x++) for (uint32_t k = 0; k < n; k++) { conv_both(&types[k], &own[n + x * n + k]); cells_first(&s.c[x * n + k], &first[k]); }
            *rows = 0; for (uint64_t x = 0; x < (uint64_t)threads; x++) *rows += s.c[x * n].rows;
        } else if (!s.bad) { if (rows) { *rows = 0; for (uint64_t x = 0; x < (uint64_t)threads; x++) *rows += s.c[x * n].rows; } w5_map(threads, n, csv_column, &s); }
        for (uint32_t k = 0; !s.bad && k < n; k++) { for (uint32_t q = 0; q < s.keep[k].n; q++) conv_kept(keep, s.keep[k].p[q]); free(s.keep[k].p); }
        for (uint64_t k = 0; (s.bad || first) && k < (uint64_t)threads * n; k++) cells_free(&s.c[k]);
    }
    free(s.cut); free(s.c); free(s.keep); free(own);
    return !s.bad;
}
/* the names in the first row; *at: behind it */
static int csv_names(const char *path, const uint8_t *p, uint64_t size, uint64_t *at, uint8_t ***names, uint32_t **nlen, uint32_t *n, W5Keep *keep, char *err, size_t errlen) {
    conv_Buf f = {0};
    int q, end, rc;
    *at = size >= 3 && !memcmp(p, "\xEF\xBB\xBF", 3) ? 3 : 0;
    *names = NULL; *nlen = NULL; *n = 0;
    while ((rc = field(p, size, at, &f, &q, &end)) == 1) {
        *names = (uint8_t **)conv_xrealloc(*names, (*n + 1) * sizeof **names); *nlen = (uint32_t *)conv_xrealloc(*nlen, (*n + 1) * 4);
        (*names)[*n] = (uint8_t *)conv_kalloc(keep, f.n + 1); if (f.n) memcpy((*names)[*n], f.p, f.n);
        (*nlen)[*n] = (uint32_t)f.n; ++*n;
        if (end) break;
    }
    free(f.p);
    if (rc >= 0 && *n) return 0;
    free(*names); free(*nlen); *names = NULL; *nlen = NULL; *n = 0;
    return conv_fail(err, errlen, "%s: %s", path, rc < 0 ? "an unclosed quote" : "no header row");
}
/* rows from *at on into c, until one ends at or behind until. line: of the row before, counted from 1; NULL: only looked at, 1: it is well-formed so far */
static int csv_cells(const char *path, const uint8_t *p, uint64_t size, uint64_t *at, uint64_t until, uint32_t n, Cells *c, uint64_t *line, char *err, size_t errlen) {
    conv_Buf f = {0};
    int q, end, rc = 0;
    V9Part *const tell = v9_part_here(); uint64_t told = *at;
    while (*at < until && !rc) {
        uint32_t k = 0;
        if (tell && *at - told >= CONV_TELL) { v9_part_add(tell, 2 * (*at - told)); told = *at; }
        ++*line;
        if (p[*at] == '\n' || p[*at] == '\r') { *at += p[*at] == '\r' && *at + 1 < size && p[*at + 1] == '\n' ? 2 : 1; continue; }   /* empty lines */
        for (;;) {
            if (field(p, size, at, &f, &q, &end) < 0) { rc = conv_fail(err, errlen, "%s: an unclosed quote in row %llu", path, (unsigned long long)*line); break; }
            if (k >= n) { rc = conv_fail(err, errlen, "%s: row %llu has more than %u fields", path, (unsigned long long)*line, n); break; }
            cell(&c[k++], f.p, f.n, !q && !f.n);
            if (end) break;
        }
        if (!rc && k != n) rc = conv_fail(err, errlen, "%s: row %llu has %u fields, not %u", path, (unsigned long long)*line, k, n);
    }
    free(f.p);
    return rc;
}
static int w5_read_csv_go(const char *path, W5In **cols, uint32_t *ncols, W5Keep *keep, char *err, size_t errlen) {
    conv_Map m = {0};
    if (map(path, &m, err, errlen)) return -1;
    uint64_t at, line = 1; uint32_t n; uint8_t **names; uint32_t *nlen; int rc = 0;
    if (csv_names(path, m.p, m.n, &at, &names, &nlen, &n, keep, err, errlen)) { conv_unmap(&m); return -1; }
    *cols = (W5In *)conv_kalloc(keep, n * sizeof **cols);
    V9Part tell; v9_part_begin(&tell, "reading", 3 * (m.n - at));
    if (!csv_parts(m.p, at, m.n, n, names, nlen, *cols, keep, NULL, NULL, NULL, NULL)) {
        Cells *c = (Cells *)calloc(n, sizeof *c);
        rc = csv_cells(path, m.p, m.n, &at, m.n, n, c, &line, err, errlen);
        for (uint32_t k = 0; k < n; k++) if (rc) cells_free(&c[k]); else { conv_typed(&c[k], 0, names[k], nlen[k], &(*cols)[k], keep); v9_part_add(&tell, tell.total / 3 / n); }
        free(c);
    }
    v9_part_end(&tell);
    conv_unmap(&m); free(names); free(nlen);
    if (rc) return -1;
    *ncols = n;
    return (int)n;
}
int w5_read_csv(const char *path, W5In **cols, uint32_t *ncols, W5Keep *keep, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_IMPORT, VCOL_SUB_IMPORT, err, errlen);
    int rc_ = w5_read_csv_go(path, cols, ncols, keep, err, errlen);
    VLOG_DONE(c_, rc_, path, *ncols ? (*cols)[0].rows : 0);
    return rc_;
}

/* ---------------------------------------------------------------- JSON lines */

enum { J_BOOL = 1, J_INT = 2, J_FLOAT = 4, J_STR = 8, J_OTHER = 16 };
typedef struct { uint8_t *name; uint32_t nl; int kinds; Cells c; } JCol;
/* the column of a key: map entry k is column k, as both are added once per new name */
static inline int64_t col_of(JCol **cs, uint32_t *n, uint32_t *cap, W5Map *names, const uint8_t *name, uint64_t nl, uint64_t rows_before) {
    int added = 0;
    uint64_t k = w5map_put(names, name, nl, &added);
    if (!added) return (int64_t)k;
    if (*n == *cap) { *cap = *cap ? *cap * 2 : 16; *cs = (JCol *)conv_xrealloc(*cs, (size_t)*cap * sizeof **cs); }
    JCol *c = &(*cs)[*n];
    memset(c, 0, sizeof *c);
    c->name = (uint8_t *)malloc(nl + 1); memcpy(c->name, name, nl); c->nl = (uint32_t)nl;
    for (uint64_t r = 0; r < rows_before; r++) cell(&c->c, NULL, 0, 1);         /* rows before it had no such key */
    return (*n)++;
}
typedef struct { JCol *cs; uint32_t n, cap; W5Map names; WJDoc d; WJBuf t; uint64_t line; } JRows;
static void jsonl_begin(JRows *j) { memset(j, 0, sizeof *j); wj_init(&j->d); w5map_init(&j->names); }
static void jsonl_end(JRows *j) {
    for (uint32_t k = 0; k < j->n; k++) { free(j->cs[k].name); cells_free(&j->cs[k].c); }
    free(j->cs); free(j->t.p); w5map_free(&j->names); wj_free(&j->d);
}
/* rows from *at on, until one ends at or behind until; a column that is new gets its place here. path: how errors call it */
static int jsonl_cells(JRows *j, const char *path, const uint8_t *src, uint64_t size, uint64_t *at, uint64_t until, uint64_t *got, char *err, size_t errlen) {
    WJDoc *const d = &j->d;
    uint64_t rows = 0, told = *at;
    V9Part *const tell = v9_part_here();
    while (*at < until) {
        if (tell && *at - told >= CONV_TELL) { v9_part_add(tell, 2 * (*at - told)); told = *at; }
        const uint8_t *s = src + *at, *e = (const uint8_t *)memchr(s, '\n', (size_t)(size - *at));
        const uint64_t len = e ? (uint64_t)(e - s) : size - *at;
        uint64_t z = 0;
        j->line++;
        *at += len + 1 > size - *at ? size - *at : len + 1;
        while (z < len && (s[z] == ' ' || s[z] == '\t' || s[z] == '\r')) z++;
        if (z == len) continue;
        wj_clear(d);
        int64_t root = wj_parse(d, s, len);
        if (root < 0) return conv_fail(err, errlen, "%s: line %llu: %s", path, (unsigned long long)j->line, d->err);
        if (d->node[root].t != WJ_OBJ) return conv_fail(err, errlen, "%s: line %llu is not a JSON object", path, (unsigned long long)j->line);
        uint64_t *ks, *vs;
        uint32_t ni = wj_items(d, (uint64_t)root, &ks, &vs);
        for (uint32_t q = 0; q < ni; q++) {
            int64_t k = col_of(&j->cs, &j->n, &j->cap, &j->names, d->text + d->node[ks[q]].v.s.a, d->node[ks[q]].v.s.b, rows);
            JCol *c = &j->cs[k];
            if (c->c.rows > rows) { free(ks); free(vs); return conv_fail(err, errlen, "%s: line %llu has the key '%.*s' twice", path, (unsigned long long)j->line, (int)c->nl, c->name); }
            const WJNode *v = &d->node[vs[q]];
            switch (v->t) {
            case WJ_NULL: cell(&c->c, NULL, 0, 1); continue;
            case WJ_TRUE: case WJ_FALSE: c->kinds |= J_BOOL; break;
            case WJ_INT: c->kinds |= J_INT; break;
            case WJ_FLOAT: c->kinds |= J_FLOAT; break;
            case WJ_STR: c->kinds |= J_STR; break;
            default: c->kinds |= J_OTHER;
            }
            j->t.n = 0;
            if (v->t == WJ_STR) { /* text as it is, and as JSON for a mixed column: both kept, the JSON after a zero byte */
                wjb_put(&j->t, d->text + v->v.s.a, v->v.s.b);
                uint8_t zero = 0; wjb_put(&j->t, &zero, 1);
            }
            wj_dump(d, vs[q], 0, &j->t);
            cell(&c->c, j->t.p, j->t.n, 0);
        }
        free(ks); free(vs);
        rows++;
        for (uint32_t k = 0; k < j->n; k++) if (j->cs[k].c.rows < rows) cell(&j->cs[k].c, NULL, 0, 1);
    }
    *got = rows;
    return 0;
}
/* what a column becomes when nobody says it: CONV_OWN: numbers or booleans, as CType says; CONV_TEXT: strings; CONV_DOCS: anything */
static int jsonl_as(int kinds) { return kinds == J_STR ? CONV_TEXT : !kinds || (!(kinds & (J_STR | J_OTHER)) && (kinds == J_BOOL || !(kinds & J_BOOL))) ? CONV_OWN : CONV_DOCS; }
/* from: cells of jsonl_cells, they are used up. as CONV_TEXT: strings as they are, all else as JSON. t: for CONV_OWN; NULL: found here */
static void jsonl_make(Cells *from, int as, const CType *t, const uint8_t *name, uint32_t nl, W5In *in, W5Keep *keep) {
    Cells o = {0};
    const uint64_t *e = (const uint64_t *)(const void *)from->ends.p;
    for (uint64_t r = 0; r < from->rows; r++) {                      /* the cells as text (strings) or JSON (the rest) */
        const uint8_t *p = from->bytes.p + (r ? e[r - 1] : 0);
        uint64_t len = e[r] - (r ? e[r - 1] : 0);
        int null = !from->valid.p[r];
        uint64_t z = null ? 0 : len;
        while (z && p[z - 1]) z--;                                   /* the last zero byte: in JSON there is none, in a text there may be some */
        const uint8_t *zero = z ? p + z - 1 : NULL;
        int is_str = zero && p[len - 1] == '"';
        if (null) cell(&o, NULL, 0, 1);
        else if (is_str && as == CONV_TEXT) cell(&o, p, (uint64_t)(zero - p), 0);
        else if (is_str) cell(&o, zero + 1, len - (uint64_t)(zero + 1 - p), 0);
        else cell(&o, p, len, 0);
    }
    cells_free(from);
    if (as == CONV_OWN && !t) conv_typed(&o, 0, name, nl, in, keep);
    else if (as != CONV_DOCS) conv_make(&o, as == CONV_TEXT ? NULL : t, name, nl, in, keep);
    else {
        memset(in, 0, sizeof *in);
        in->kind = W5I_DOCS; in->name = name; in->name_len = nl; in->rows = o.rows;
        in->bytes = (const uint8_t *)conv_kept(keep, o.bytes.p ? o.bytes.p : calloc(1, 1)); in->ends = (const uint64_t *)conv_kept(keep, o.ends.p ? o.ends.p : calloc(1, 8));
        in->valid = o.nulls ? (const uint8_t *)conv_kept(keep, o.valid.p) : NULL;
        if (!o.nulls) free(o.valid.p);
    }
}
static int jsonl_rows(const char *path, const uint8_t *src, uint64_t size, W5In **cols, uint32_t *ncols, W5Keep *keep, char *err, size_t errlen) {
    JRows j; uint64_t at = 0, rows = 0;
    jsonl_begin(&j);
    V9Part tell; v9_part_begin(&tell, "reading", 3 * size);
    int rc = jsonl_cells(&j, path, src, size, &at, size, &rows, err, errlen);
    if (!rc && !j.n) rc = conv_fail(err, errlen, "%s: no rows", path);
    if (!rc) {
        *cols = (W5In *)conv_kalloc(keep, j.n * sizeof **cols);
        for (uint32_t k = 0; k < j.n; k++) {
            JCol *c = &j.cs[k];
            uint8_t *name = (uint8_t *)conv_kalloc(keep, c->nl + 1);
            memcpy(name, c->name, c->nl);
            jsonl_make(&c->c, jsonl_as(c->kinds), NULL, name, c->nl, &(*cols)[k], keep);
            v9_part_add(&tell, size / j.n);
        }
        *ncols = j.n; rc = (int)j.n;
    }
    v9_part_end(&tell); jsonl_end(&j);
    return rc;
}
static int w5_read_jsonl_go(const char *path, W5In **cols, uint32_t *ncols, W5Keep *keep, char *err, size_t errlen) {
    conv_Map m = {0};
    if (map(path, &m, err, errlen)) return -1;
    const int rc = jsonl_rows(path, m.p, m.n, cols, ncols, keep, err, errlen);
    conv_unmap(&m);
    return rc;
}
int w5_read_jsonl(const char *path, W5In **cols, uint32_t *ncols, W5Keep *keep, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_IMPORT, VCOL_SUB_IMPORT, err, errlen);
    int rc_ = w5_read_jsonl_go(path, cols, ncols, keep, err, errlen);
    VLOG_DONE(c_, rc_, path, *ncols ? (*cols)[0].rows : 0);
    return rc_;
}

#include "pieces.c"

/* ---------------------------------------------------------------- dump */

struct W5Scan {
    W5Many *s;
    uint32_t *cols; uint32_t nc;
    uint64_t *ids;                              /* the rows a filter found, or NULL: every row */
    uint64_t pos, end, first, got;              /* rows, or places in ids; the last batch */
    uint64_t batch_rows, batch_bytes;
    int threads;
    uint64_t *sum, wstart, wend;                /* with batch_bytes: bytes of the rows wstart .. of the window, added up */
    uint64_t *seen, *seen_rows;                 /* of every column: bytes and rows read so far, for types whose size is not known before reading */
    /* reading ahead: from the third batch in a row on, the next one is read while the caller works on the last. Until later_end only that work touches use, sum, wstart, wend and seen */
    W5Many *use, *own;                          /* use: the handle that reads. own: one more on the same state, because the caller may use s in the meantime */
    Later *later; W5Val *next; uint64_t next_rows; int next_rc, calls; char why[400];
};
static inline void csv_cell(WJBuf *o, const uint8_t *p, uint64_t n, int escape) {
    int q = n && (p[0] == ' ' || p[n - 1] == ' ' || memchr(p, ',', n) || memchr(p, '"', n) || memchr(p, '\n', n) || memchr(p, '\r', n));
    int f = escape && n && (p[0] == '=' || p[0] == '+' || p[0] == '-' || p[0] == '@');
    if (q) wjb_put(o, "\"", 1);
    if (f) wjb_put(o, "'", 1);
    for (const uint8_t *e = p + n, *x; q && p < e && (x = (const uint8_t *)memchr(p, '"', (size_t)(e - p))); p = x + 1) { wjb_put(o, p, (uint64_t)(x + 1 - p)); wjb_put(o, "\"", 1); n = (uint64_t)(e - x - 1); }
    wjb_put(o, p, n);
    if (q) wjb_put(o, "\"", 1);
}
static int w5_dump_go(W5Many *s, const char *const *columns, uint32_t k, const uint64_t *rows, uint64_t m, int64_t limit, int jsonl, int row_id, int escape, FILE *out, char *err, size_t errlen) {
    uint32_t nc = columns ? k : w5set_ncols(s);
    uint32_t *col = (uint32_t *)calloc(nc + 1, 4);
    for (uint32_t c = 0; c < nc; c++) {
        if (!columns) { col[c] = c; continue; }
        int64_t i = w5set_find_col(s, (const uint8_t *)columns[c], (uint32_t)strlen(columns[c]));
        if (i < 0) { free(col); return conv_fail(err, errlen, "no column '%s'", columns[c]); }
        col[c] = (uint32_t)i;
    }
    uint64_t total = rows ? m : w5set_rows(s);
    if (limit >= 0 && total > (uint64_t)limit) total = (uint64_t)limit;
    WJBuf nb = {0}, t = {0}, o = {0};
    uint64_t *ne = (uint64_t *)box_xmalloc((nc + 1) * 8ull);         /* the names as they are written before every value */
    WJDoc d;
    wj_init(&d);
    if (!jsonl && row_id) wjb_put(&o, "row_id", 6);
    for (uint32_t c = 0; c < nc; c++) {
        uint32_t nl; const uint8_t *nm = w5set_col_name(s, col[c], &nl);
        if (!jsonl) { if (c || row_id) wjb_put(&o, ",", 1); csv_cell(&o, nm, nl, escape); }
        else { if (c || row_id) wjb_put(&nb, ", ", 2); wj_quote(nm, nl, 0, &nb); wjb_put(&nb, ": ", 2); }
        ne[c] = nb.n;
    }
    if (!jsonl) wjb_put(&o, "\n", 1);
    W5Val *v = (W5Val *)calloc(nc + 1, sizeof *v);
    W5ScanOpt so = {.cols = col, .nc = nc, .batch_bytes = 64ull << 20};
    W5Scan *sc = nc && total ? w5scan_open_opt(s, &so, err, errlen) : NULL;
    int rc = nc && total && !sc ? -1 : 0, more = 0;
    if (sc) {
        sc->end = total;
        if (rows) { sc->ids = (uint64_t *)box_xmalloc(total * 8); memcpy(sc->ids, rows, total * 8); }
    }
    uint64_t n, did = 0;
    while (sc && (more = w5scan_next(sc, v, &n, err, errlen)) == 1) {
        for (uint64_t at = 0; at < n; at++) {
            if (jsonl) wjb_put(&o, "{", 1);
            if (row_id) {
                char x[48];
                int l = snprintf(x, sizeof x, jsonl ? "\"row_id\": %llu" : "%llu", (unsigned long long)(sc->ids ? sc->ids[sc->first + at] : sc->first + at));
                wjb_put(&o, x, (uint64_t)l);
            }
            for (uint32_t c = 0; c < nc; c++) {
                if (jsonl) { uint64_t a = c ? ne[c - 1] : 0; wjb_put(&o, nb.p + a, ne[c] - a); w5v_json(&v[c], at, 0, &o); continue; }
                if (c || row_id) wjb_put(&o, ",", 1);
                t.n = 0;
                if (v[c].dtype == W5T_BYTE || v[c].dtype == W5T_BYTES) {   /* bytes: hexadecimal, as a search takes them */
                    if (!v[c].valid || v[c].valid[at]) { w5v_hex(&v[c], at, &t); csv_cell(&o, t.p, t.n, 0); }
                    continue;
                }
                w5v_json(&v[c], at, 0, &t);
                if (t.n == 4 && !memcmp(t.p, "null", 4)) continue;
                if (t.n && t.p[0] == '"') {                              /* a JSON string: its text */
                    wj_clear(&d);
                    int64_t x = wj_parse(&d, t.p, t.n);
                    if (x >= 0) csv_cell(&o, d.text + d.node[x].v.s.a, d.node[x].v.s.b, escape);
                } else csv_cell(&o, t.p, t.n, escape && t.n && t.p[0] != '-');
            }
            wjb_put(&o, jsonl ? "}\n" : "\n", jsonl ? 2 : 1);
            if (o.n >= 1 << 20) { fwrite(o.p, 1, o.n, out); o.n = 0; }
        }
        for (uint32_t c = 0; c < nc; c++) w5v_free(&v[c]);
        if (ferror(out)) break;
        if (v9_step(did += n, total)) { more = 0; rc = conv_fail(err, errlen, "stopped"); break; }
    }
    if (more < 0) rc = -1;
    if (o.n) fwrite(o.p, 1, o.n, out);
    w5scan_close(sc);
    free(v); free(col); free(nb.p); free(t.p); free(o.p); free(ne);
    wj_free(&d);
    if (!rc && ferror(out)) rc = conv_fail(err, errlen, "cannot write the output");
    return rc;
}
int w5_dump(W5Many *s, const char *const *columns, uint32_t k, const uint64_t *rows, uint64_t m, int64_t limit, int jsonl, int row_id, int escape, FILE *out, char *err, size_t errlen) {
    VLOG_ENTER(s, "W5Many");
    VlogHook c_ = vlog_in(VCOL_OP_EXPORT, VCOL_SUB_EXPORT, err, errlen);
    int rc_ = w5_dump_go(s, columns, k, rows, m, limit, jsonl, row_id, escape, out, err, errlen);
    VLOG_DONE(c_, rc_, s ? s->path : NULL, 0);
    VLOG_LEAVE(s);
    return rc_;
}

/* ============================================================================
 * Backend Extensions: Introspection, Stats, Schema Diff, Streaming Scan/Write,
 * Sparse Gather, Compound Filter, Sparse Delete, Upsert, Arrow C Data
 * ============================================================================ */

/* ---- Phase 1: Runtime version, capabilities, unified stats, schema diff/compatibility */

const char *w5_version(void) {
    return "0.0.0";
}

uint64_t w5_capabilities(void) {
    uint64_t caps = W5_CAP_ZSTD | W5_CAP_LZMA | W5_CAP_TEXT | W5_CAP_GSRVQ | W5_CAP_DTR5 |
                    W5_CAP_URL5 | W5_CAP_FEC5 | W5_CAP_ED25519 |
                    W5_CAP_APPEND_COLS | W5_CAP_ARROW_C | W5_CAP_VIRTUAL_IO;
#ifdef X86
    caps |= W5_CAP_SIMD_X86;
#endif
    if (vcol_lepton_here()) caps |= W5_CAP_JPEG;
    return caps;
}

static inline int w5e_nulls(W5Many *s, uint32_t col, int want_null, uint64_t **out, uint64_t *on, char *err, size_t errlen);
int w5set_stats(const W5Many *s, W5FileStats *out, char *err, size_t errlen) {
    if (!s || !out) {
        if (err && errlen) snprintf(err, errlen, "invalid argument");
        return -1;
    }
    memset(out, 0, sizeof *out);
    out->rows = s->rows;
    out->ncols = s->ncols;
    out->ngroups = s->ngroups;
    for (uint32_t g = 0; g < s->ngroups; g++) out->nsegments += s->gn[g];
    if (s->path) {
        V9Stat st;
        if (path_stat(s->path, &st) == 0) {
            out->file_bytes = (uint64_t)st.st_size;
            int fd = vt_is(s->path) ? -1 : v9_open(s->path, O_RDONLY | O_CLOEXEC | O_BINARY);
            if (fd >= 0) {
                uint64_t lend = box_end(fd, s->path, out->file_bytes);
                v9_close_fd(fd);
                out->logical_bytes = lend;
                if (lend < out->file_bytes && w5_fec_pct(s->path)) {      /* else a writer is at work behind it */
                    out->has_fec = 1;
                    out->fec_bytes = out->file_bytes - lend;
                }
            } else {
                out->logical_bytes = out->file_bytes;
            }
        }
        int box = w5box_is(s->path);
        out->is_container = (box == 1) ? 1 : 0;
    }
    if (s->ngroups > 0 && s->gn[0] > 0 && s->gf[0][0]) {
        w5r_integrity(s->gf[0][0], &out->integrity);
    }
    return 0;
}

int w5set_col_info(const W5Many *s, uint32_t col, W5ColInfo *out) {
    if (!s || !out || col >= s->ncols) return -1;
    memset(out, 0, sizeof *out);
    uint32_t g = s->col_group[col], lc;
    const W5R *r0 = w5set_home(s, col, &lc);
    uint32_t nl = 0;
    out->name = w5r_name(r0, lc, &nl);
    out->name_len = nl;
    out->dtype = w5r_dtype(r0, lc);
    out->group_id = g == OV_NOGROUP ? 0 : g;
    out->nsegments = g == OV_NOGROUP ? 1 : s->gn[g];
    out->width = r0->c[r0->named[lc]].width;
    for (uint32_t k = 0; g != OV_NOGROUP && k < s->gn[g]; k++) {
        char e[8]; const W5R *rk = w5set_at(s, g, k, e, sizeof e);
        if (!rk) return -1;
        out->nulls += rk->c[rk->named[lc]].nulls;
        uint32_t next = w5r_next(rk);
        for (uint32_t e = 0; e < next; e++) {
            const uint8_t *en = NULL, *ed = NULL;
            uint32_t enl = 0;
            int64_t ecol = -1;
            int crit = 0, fol = 0;
            uint64_t edl = 0;
            w5r_ext(rk, e, &en, &enl, &ecol, &crit, &fol, &ed, &edl);
            if (en && enl == 12 && !memcmp(en, "vcol.hashdir", 12) &&
                (ecol < 0 || (uint32_t)ecol == rk->named[lc])) {
                out->has_hashdir = 1;
            }
            if (en && enl == 9 && !memcmp(en, "vcol.dtr5", 9) &&
                (ecol < 0 || (uint32_t)ecol == rk->named[lc])) {
                out->has_timetree = 1;
            }
        }
    }
    if (s->ov) {                                                     /* the stored counts are those of the data segments */
        uint64_t *rows = NULL, n = 0; char e[8];
        if (w5e_nulls((W5Many *)s, col, 1, &rows, &n, e, sizeof e) == 0) out->nulls = n;
        free(rows);
    }
    return 0;
}

static inline void w5e_put(WJBuf *b, const char *s, size_t n) {
    if (b->n + n + 1 > b->cap) {
        size_t nc = (b->n + n + 1) * 2 + 64;
        b->p = (uint8_t *)realloc(b->p, nc);
        if (!b->p) return;
        b->cap = nc;
    }
    if (n) memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = 0;
}

static inline void w5e_puts(WJBuf *b, const char *s) { w5e_put(b, s, strlen(s)); }

int w5_schema_diff(const W5Many *a, const W5Many *b, WJBuf *out) {
    if (!a || !b || !out) return -1;
    out->n = 0;
    w5e_puts(out, "{\"added\":[");
    int first = 1;
    for (uint32_t j = 0; j < b->ncols; j++) {
        uint32_t nl = 0;
        const uint8_t *nm = w5set_col_name(b, j, &nl);
        if (w5set_find_name(a, nm, nl) < 0) {
            if (!first) w5e_puts(out, ",");
            first = 0;
            w5e_puts(out, "{\"name\":");
            wj_quote(nm, nl, 0, out);
            w5e_puts(out, ",\"dtype\":\"");
            w5e_puts(out, w5r_type_name(w5set_col_dtype(b, j)));
            w5e_puts(out, "\"}");
        }
    }
    w5e_puts(out, "],\"removed\":[");
    first = 1;
    for (uint32_t i = 0; i < a->ncols; i++) {
        uint32_t nl = 0;
        const uint8_t *nm = w5set_col_name(a, i, &nl);
        if (w5set_find_name(b, nm, nl) < 0) {
            if (!first) w5e_puts(out, ",");
            first = 0;
            w5e_puts(out, "{\"name\":");
            wj_quote(nm, nl, 0, out);
            w5e_puts(out, ",\"dtype\":\"");
            w5e_puts(out, w5r_type_name(w5set_col_dtype(a, i)));
            w5e_puts(out, "\"}");
        }
    }
    w5e_puts(out, "],\"changed\":[");
    first = 1;
    for (uint32_t i = 0; i < a->ncols; i++) {
        uint32_t nl = 0;
        const uint8_t *nm = w5set_col_name(a, i, &nl);
        int64_t j = w5set_find_name(b, nm, nl);
        if (j >= 0) {
            uint32_t da = w5set_col_dtype(a, i);
            uint32_t db = w5set_col_dtype(b, (uint32_t)j);
            if (da != db) {
                if (!first) w5e_puts(out, ",");
                first = 0;
                w5e_puts(out, "{\"name\":");
                wj_quote(nm, nl, 0, out);
                w5e_puts(out, ",\"old\":\"");
                w5e_puts(out, w5r_type_name(da));
                w5e_puts(out, "\",\"new\":\"");
                w5e_puts(out, w5r_type_name(db));
                w5e_puts(out, "\"}");
            }
        }
    }
    w5e_puts(out, "]}");
    return 0;
}

static inline uint32_t w5e_in_dtype(const W5In *c) {
    switch (c->kind) {
    case W5I_NUMBERS:
        if (c->nk == 'b') return 0x30;
        if (c->nk == 'i') return c->nw == 1 ? 0x40 : c->nw == 2 ? 0x41 : c->nw == 4 ? 0x42 : 0x43;
        if (c->nk == 'u') return c->nw == 1 ? 0x50 : c->nw == 2 ? 0x51 : c->nw == 4 ? 0x52 : 0x53;
        if (c->nk == 'f') return c->nw == 2 ? 0x61 : c->nw == 4 ? 0x62 : 0x63;
        return 0;
    case W5I_DATETIME: return 0x43;                 /* the writer stores datetimes as int64 (the unit is in the column's extra) */
    case W5I_DECIMAL:  return W5T_DECIMAL;
    case W5I_TEXT: case W5I_URL: case W5I_EMAIL: case W5I_PHONE: return W5T_TEXT;
    case W5I_CHAR:     return 0x72;
    case W5I_DOCS:     return 0xEA;
    case W5I_TABLE:    return 0xEC;
    case W5I_TREE:     return W5T_TREE;
    case W5I_GRAPH:    return W5T_GRAPH;
    case W5I_MACHINE:  return W5T_MACHINE;
    case W5I_CODE:     return W5T_CODE;
    case W5I_STRUCT:   return W5T_STRUCT;
    case W5I_ENUM:     return W5T_ENUM;
    case W5I_BYTES:    return c->nw ? W5T_BYTE : W5T_BYTES;
    case W5I_COMPLEX:  return c->nfield == 2 ? complex_code(c->field[0].kind == W5I_ARRAY ? number_code(c->field[0].arr.ek, c->field[0].arr.ew) : number_code(c->field[0].nk, c->field[0].nw)) : 0;
    case W5I_FRACTION: return c->nfield == 3 ? number_code('u', c->field[1].nw) - 0x50 + 0xB0 : 0;
    case W5I_FILES:    return (uint32_t)c->arr.code; /* image, video or sound files: 0xE1 .. 0xE3, as the writer stores them */
    default:           return 0;
    }
}

int w5_schema_compatible(const W5Many *s, const W5In *in, uint32_t ncols, char *err, size_t errlen) {
    if (!s || (!in && ncols)) {
        if (err && errlen) snprintf(err, errlen, "invalid argument");
        return -1;
    }
    if (ncols != s->ncols) {
        if (err && errlen) snprintf(err, errlen, "column count mismatch: expected %u, got %u", s->ncols, ncols);
        return -1;
    }
    for (uint32_t c = 0; c < ncols; c++) {
        uint32_t nl = 0;
        const uint8_t *nm = w5set_col_name(s, c, &nl);
        if (in[c].name_len != nl || memcmp(in[c].name, nm, nl) != 0) {
            if (err && errlen) snprintf(err, errlen, "column %u name mismatch: expected %.*s, got %.*s",
                                        c, (int)nl, (const char *)nm, (int)in[c].name_len, (const char *)in[c].name);
            return -1;
        }
        uint32_t want = w5set_col_dtype(s, c);
        uint32_t got = w5e_in_dtype(&in[c]);
        if (got == W5T_DECIMAL) got = W5T_DECIMAL + (uint32_t)in[c].places;  /* the scale is part of the type: an append keeps it */
        if (want == 0x43 && got == 0x43) {                                 /* datetimes keep their unit */
            int su = w5set_dt_unit((W5Many *)s, c), iu = in[c].kind == W5I_DATETIME ? (int)in[c].unit : -1;
            if (su != iu) {
                static const char *units[] = {"Y", "M", "W", "D", "h", "m", "s", "ms", "us", "ns"};
                if (err && errlen) snprintf(err, errlen, "column %.*s: expected %s, got %s", (int)nl, (const char *)nm,
                                            su < 0 ? "int64" : su < 10 ? units[su] : "datetime", iu < 0 ? "int64" : iu < 10 ? units[iu] : "datetime");
                return -1;
            }
        }
        if (got && want != got) {
            if (!(
                  (want >= 0xE3 && want <= 0xE6 && got >= 0xE3 && got <= 0xE6) ||
                  (want >= 0x70 && want <= 0x72 && got >= 0x70 && got <= 0x72) ||     /* characters: the width follows the largest code point */
                  (want == 0xEA && got == 0xEB) || (want == 0xEB && got == 0xEA))) {
                if (err && errlen) snprintf(err, errlen, "column %.*s dtype mismatch: expected %s, got %s",
                                            (int)nl, (const char *)nm, w5r_type_name(want), w5r_type_name(got));
                return -1;
            }
        }
    }
    return 0;
}

static inline int w5e_cmp_u64(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : x > y ? 1 : 0;
}

static W5Range *ranges_of(const uint64_t *rows, uint64_t n, uint64_t *ng) {      /* rows that follow each other are one range */
    uint64_t m = 0, k = 0;
    for (uint64_t i = 0; i < n; i++) m += !i || rows[i] != rows[i - 1] + 1;
    W5Range *g = (W5Range *)box_xmalloc((m + 1) * sizeof *g);
    for (uint64_t i = 0; i < n; i++) { if (i && rows[i] == rows[i - 1] + 1) g[k - 1].count++; else g[k++] = (W5Range){rows[i], 1}; }
    if (!m) g[m++] = (W5Range){0, 0};
    *ng = m;
    return g;
}
static int picked_rows(W5Many *s, const uint32_t *cols, uint32_t nc, const uint64_t *rows, uint64_t n, int threads, W5Val *outs, char *err, size_t errlen) {
    for (uint64_t i = 0; i < n; i++) if (rows[i] >= s->rows) return box_fail(err, errlen, "row index %llu out of range", (unsigned long long)rows[i]);
    uint64_t ng;
    W5Range *g = ranges_of(rows, n, &ng);
    int rc = w5set_read_ranges(s, cols, nc, g, ng, threads, outs, err, errlen);
    free(g);
    return rc;
}
static int w5set_take_go(W5Many *s, const uint32_t *cols, uint32_t nc, const uint64_t *row_ids, uint64_t n, W5Val *outs, char *err, size_t errlen) {
    if (!s || !cols || !outs || (!row_ids && n)) return box_fail(err, errlen, "invalid argument");
    return picked_rows(s, cols, nc, row_ids, n, 0, outs, err, errlen);
}
int w5set_take(W5Many *s, const uint32_t *cols, uint32_t nc, const uint64_t *row_ids, uint64_t n, W5Val *outs, char *err, size_t errlen) {
    VLOG_ENTER(s, "W5Many");
    VlogHook c_ = vlog_in(VCOL_OP_READ, VCOL_SUB_READER, err, errlen);
    int rc_ = w5set_take_go(s, cols, nc, row_ids, n, outs, err, errlen);
    VLOG_DONE(c_, rc_, s ? s->path : NULL, n * nc);
    VLOG_LEAVE(s);
    return rc_;
}

/* ---- Phase 3: Compound predicate pushdown (w5set_filter), sparse delete, key upsert */

#define W5E_TEXT 0x90u          /* the dtypes of a text and of a decimal with 0 places, as in the reader */
#define W5E_DEC 0xC0004000u
/* rows a \ b, both sorted; *a is replaced */
static inline void w5e_minus(uint64_t **a, uint64_t *an, const uint64_t *b, uint64_t bn) {
    uint64_t i = 0, j = 0, m = 0, *x = *a;
    while (i < *an) {
        while (j < bn && b[j] < x[i]) j++;
        if (j < bn && b[j] == x[i]) { i++; continue; }
        x[m++] = x[i++];
    }
    *an = m;
}
static inline int is_sorted64(const uint64_t *x, uint64_t n) { uint64_t bad = 0; for (uint64_t k = 1; k < n; k++) bad += x[k] < x[k - 1]; return !bad; }
static inline int w5e_find_sorted(W5Many *s, uint32_t col, const uint8_t *lo, uint64_t ll, const uint8_t *hi, uint64_t hl, uint64_t **rows, uint64_t *n, char *err, size_t errlen) {
    if (w5set_find(s, col, lo, ll, hi, hl, rows, n, err, errlen)) return -1;
    if (!is_sorted64(*rows, *n)) qsort(*rows, (size_t)*n, 8, w5e_cmp_u64);
    return 0;
}
/* the lowest and highest literal of a column's type, for find with one open end; 0: find cannot take this type */
static inline int w5e_ends(uint32_t d, char lo[48], uint64_t *ll, char hi[48], uint64_t *hl) {
    if (d >= W5E_DEC) {                                                   /* decimals: a value past the int64 range at this scale, cut by find */
        int places = (int)(d - W5E_DEC); places = places < 0 ? 0 : places > 18 ? 18 : places;
        snprintf(lo, 48, "-1e%d", 19 - places); snprintf(hi, 48, "1e%d", 19 - places);
    } else if (d >= 0x40 && d <= 0x43) { strcpy(lo, "-9223372036854775808"); strcpy(hi, "9223372036854775807"); }   /* also datetimes */
    else if ((d >= 0x50 && d <= 0x53) || d == 0x30) { strcpy(lo, "0"); strcpy(hi, "18446744073709551615"); }
    else if (d >= 0x61 && d <= 0x63) { strcpy(lo, "-inf"); strcpy(hi, "inf"); }
    else if (d >= 0x70 && d <= 0x72) { lo[0] = 0; hi[0] = (char)0xF4; hi[1] = (char)0x8F; hi[2] = (char)0xBF; hi[3] = (char)0xBF; *ll = 1; *hl = 4; return 1; }
    else if (d == W5T_BYTE || d == W5T_BYTES) { strcpy(lo, "x''"); strcpy(hi, "x'~'"); }
    else if (W5T_IS_FRACTION(d)) { strcpy(lo, "-1/0"); strcpy(hi, "1/0"); }
    else if (d == W5E_TEXT || d == W5T_ENUM) { *ll = 0; hi[0] = (char)0xFF; *hl = 1; return 1; }   /* "" is below every text and 0xFF (never in UTF-8) above */
    else return 0;
    *ll = strlen(lo); *hl = strlen(hi);
    return 1;
}
/* rows with (want_null = 1) or without a value; a datetime NaT counts as null. Segments whose header says they have no nulls,
   or only nulls, are answered without decoding */
static inline int w5e_nulls(W5Many *s, uint32_t col, int want_null, uint64_t **out, uint64_t *on, char *err, size_t errlen) {
    uint64_t *res = NULL, rn = 0, cap = 0;
    if (s->ov || col >= s->ncols) {
        W5Val v;
        if (w5set_values(s, col, 0, s->rows, &v, err, errlen)) return -1;
        res = (uint64_t *)box_xmalloc(s->rows * 8 + 8);
        for (uint64_t r = 0; r < s->rows; r++) {
            int null = v.valid && !v.valid[r];
            if (!null && v.kind == W5V_DATETIME) { int64_t t; memcpy(&t, v.data + 8 * r, 8); null = t == INT64_MIN; }
            if (null == want_null) res[rn++] = r;
        }
        w5v_free(&v);
        *out = res; *on = rn;
        return 0;
    }
    const uint32_t g = s->col_group[col], lc = s->col_local[col];
    for (uint32_t k = 0; k < s->gn[g]; k++) {
        W5R *rk = w5set_at(s, g, k, err, errlen);
        if (!rk) { free(res); return -1; }
        uint64_t first = s->gfirst[g][k], rows = w5r_rows(rk), nulls = rk->c[rk->named[lc]].nulls;
        if (rn + rows > cap) { cap = (rn + rows) * 2 + 64; res = (uint64_t *)realloc(res, (size_t)cap * 8); if (!res) abort(); }
        if (nulls == 0 || nulls == rows) {
            if ((nulls == 0) != want_null) for (uint64_t r = 0; r < rows; r++) res[rn++] = first + r;
            continue;
        }
        W5Val v; memset(&v, 0, sizeof v);
        if (W5T_IS_STRUCT(w5r_dtype(rk, lc))) {                         /* not its text */
            int bad;
            v.valid = valid_of(rk, rk->named[lc], 0, rows, err, errlen, &bad);
            if (bad) { free(res); return -1; }
        } else if (w5r_values(rk, lc, 0, rows, &v, err, errlen)) { free(res); return -1; }
        for (uint64_t r = 0; r < rows; r++) {
            int null = (v.valid && !v.valid[r]);
            if (!null && v.kind == W5V_DATETIME) { int64_t t; memcpy(&t, v.data + 8 * r, 8); null = t == INT64_MIN; }
            if (null == want_null) res[rn++] = first + r;
        }
        w5v_free(&v);
    }
    *out = res; *on = rn;
    return 0;
}
/* one predicate -> sorted rows. Comparisons go through find, so a literal is read once and in the same way as find reads it
   (dates as ISO 8601 or numbers, decimals at the column's scale, whole-number bounds rounded inwards), level tables rule out chunks,
   and nulls and NaN match no comparison. NE is "has a value" minus EQ. Label columns take EQ, NE, BETWEEN, PREFIX and the null tests */
static inline int w5e_eval_pred(W5Many *s, const W5Pred *pr, uint64_t **out_rows, uint64_t *out_n, char *err, size_t errlen) {
    *out_rows = NULL;
    *out_n = 0;
    if (pr->col >= s->ncols + s->nsub) {
        if (err && errlen) snprintf(err, errlen, "predicate column %u out of range", pr->col);
        return -1;
    }
    uint32_t d = w5set_col_dtype(s, pr->col);
    switch (pr->op) {
    case W5_OP_EQ: return w5e_find_sorted(s, pr->col, pr->val, pr->val_len, pr->val, pr->val_len, out_rows, out_n, err, errlen);
    case W5_OP_BETWEEN: return w5e_find_sorted(s, pr->col, pr->val, pr->val_len, pr->val2, pr->val2_len, out_rows, out_n, err, errlen);
    case W5_OP_IS_NULL: case W5_OP_IS_NOT_NULL: return w5e_nulls(s, pr->col, pr->op == W5_OP_IS_NULL, out_rows, out_n, err, errlen);
    case W5_OP_NE: {
        uint64_t *eq = NULL, ne = 0;
        if (w5e_find_sorted(s, pr->col, pr->val, pr->val_len, pr->val, pr->val_len, &eq, &ne, err, errlen)) return -1;
        if (w5e_nulls(s, pr->col, 0, out_rows, out_n, err, errlen)) { free(eq); return -1; }
        w5e_minus(out_rows, out_n, eq, ne); free(eq);
        return 0;
    }
    case W5_OP_PREFIX: {
        if (d == 0xE8 || d == 0xE9 || d == W5T_ENUM) {                  /* labels: the names that start so */
            W5Val v; memset(&v, 0, sizeof v);
            if (w5set_values(s, pr->col, 0, s->rows, &v, err, errlen)) return -1;
            uint8_t *ok = (uint8_t *)calloc((size_t)v.nlevels + 1, 1); uint64_t *res = (uint64_t *)malloc((size_t)(v.rows + 1) * 8), rn = 0;
            if (!ok || !res) abort();
            for (uint32_t c = 0; c < v.nlevels; c++) { uint64_t a = c ? v.lends[c - 1] : 0, l = v.lends[c] - a; ok[c] = l >= pr->val_len && (!pr->val_len || !memcmp(v.lbytes + a, pr->val, (size_t)pr->val_len)); }
            for (uint64_t r = 0; r < v.rows; r++) { uint32_t c; memcpy(&c, v.data + 4 * r, 4); if ((!v.valid || v.valid[r]) && c < v.nlevels && ok[c]) res[rn++] = r; }
            free(ok); w5v_free(&v);
            *out_rows = res; *out_n = rn;
            return 0;
        }
        const int plain = d == W5T_BYTE || d == W5T_BYTES;
        if (d != W5E_TEXT && !plain) { if (err && errlen) snprintf(err, errlen, "PREFIX needs a text, bytes or label column"); return -1; }
        uint8_t *hi = (uint8_t *)malloc((size_t)pr->val_len + 1);
        if (!hi) abort();
        if (plain) {                                                    /* x'0a' -> up to x'0a~' (table/structs.c) */
            if (pr->val_len < 3) { free(hi); return conv_fail(err, errlen, "bytes are written as x'0a1b'"); }
            memcpy(hi, pr->val, (size_t)pr->val_len - 1); hi[pr->val_len - 1] = '~'; hi[pr->val_len] = '\'';
            int rc = w5e_find_sorted(s, pr->col, pr->val, pr->val_len, hi, pr->val_len + 1, out_rows, out_n, err, errlen);
            free(hi);
            return rc;
        }
        if (pr->val_len) memcpy(hi, pr->val, (size_t)pr->val_len);
        hi[pr->val_len] = 0xFF;                                         /* every text that starts with the prefix sorts below prefix + 0xFF */
        int rc = w5e_find_sorted(s, pr->col, pr->val, pr->val_len, hi, pr->val_len + 1, out_rows, out_n, err, errlen);
        free(hi);
        return rc;
    }
    case W5_OP_LT: case W5_OP_LE: case W5_OP_GT: case W5_OP_GE: {
        char lo[48], hi[48]; uint64_t ll = 0, hl = 0;
        if (!w5e_ends(d, lo, &ll, hi, &hl)) { if (err && errlen) snprintf(err, errlen, "an order comparison needs a column of numbers, dates, decimals, fractions, characters, texts, bytes or an enum, not %s", w5r_type_name(d)); return -1; }
        int below = pr->op == W5_OP_LT || pr->op == W5_OP_LE;
        if (below ? w5e_find_sorted(s, pr->col, (const uint8_t *)lo, ll, pr->val, pr->val_len, out_rows, out_n, err, errlen)
                  : w5e_find_sorted(s, pr->col, pr->val, pr->val_len, (const uint8_t *)hi, hl, out_rows, out_n, err, errlen)) return -1;
        if (pr->op == W5_OP_LT || pr->op == W5_OP_GT) {                 /* strict: without the rows equal to the literal */
            uint64_t *eq = NULL, ne = 0;
            if (w5e_find_sorted(s, pr->col, pr->val, pr->val_len, pr->val, pr->val_len, &eq, &ne, err, errlen)) { free(*out_rows); *out_rows = NULL; *out_n = 0; return -1; }
            w5e_minus(out_rows, out_n, eq, ne); free(eq);
        }
        return 0;
    }
    default:
        if (err && errlen) snprintf(err, errlen, "unknown predicate operator %u", pr->op);
        return -1;
    }
}

/* a >= x and a < y are one range, not two: each alone may be nearly all rows of the table */
static inline int w5e_side(uint8_t op) { return op == W5_OP_GE || op == W5_OP_GT ? 1 : op == W5_OP_LE || op == W5_OP_LT ? 2 : 0; }
static int w5e_eval_range(W5Many *s, const W5Pred *lo, const W5Pred *hi, uint64_t **rows, uint64_t *n, char *err, size_t errlen) {
    if (w5e_find_sorted(s, lo->col, lo->val, lo->val_len, hi->val, hi->val_len, rows, n, err, errlen)) return -1;
    for (int k = 0; k < 2 && *n; k++) {                               /* strict: without the rows equal to the literal */
        const W5Pred *p = k ? hi : lo; uint64_t *eq = NULL, ne = 0;
        if (p->op != W5_OP_LT && p->op != W5_OP_GT) continue;
        if (w5e_find_sorted(s, p->col, p->val, p->val_len, p->val, p->val_len, &eq, &ne, err, errlen)) { free(*rows); *rows = NULL; *n = 0; return -1; }
        w5e_minus(rows, n, eq, ne); free(eq);
    }
    return 0;
}
/* the other end of preds[p], behind it: its number, or 0 */
static uint32_t w5e_other_end(W5Many *s, const W5Pred *preds, uint32_t npreds, uint32_t p, const uint8_t *done) {
    const int side = w5e_side(preds[p].op); char a[48], b[48]; uint64_t al, bl;
    if (!side || preds[p].col >= s->ncols + s->nsub) return 0;
    const uint32_t d = w5set_col_dtype(s, preds[p].col);
    if (d == W5T_ENUM || !w5e_ends(d, a, &al, b, &bl)) return 0;
    for (uint32_t q = p + 1; q < npreds; q++) if (!done[q] && preds[q].col == preds[p].col && w5e_side(preds[q].op) == 3 - side) return q;
    return 0;
}
int w5set_filter(W5Many *s, const W5Pred *preds, uint32_t npreds, int match_all, uint64_t **rows, uint64_t *n, char *err, size_t errlen) {
    if (!s || !rows || !n || (!preds && npreds)) {
        if (err && errlen) snprintf(err, errlen, "invalid argument");
        return -1;
    }
    *rows = NULL;
    *n = 0;
    if (npreds == 0) {
        uint64_t *all = (uint64_t *)malloc((size_t)(s->rows ? s->rows : 1) * sizeof(uint64_t));
        if (!all) { if (err && errlen) snprintf(err, errlen, "out of memory"); return -1; }
        for (uint64_t i = 0; i < s->rows; i++) all[i] = i;
        *rows = all;
        *n = s->rows;
        return 0;
    }
    uint64_t *acc = NULL, an = 0;
    uint8_t *done = (uint8_t *)box_xcalloc(npreds);
    for (uint32_t p = 0; p < npreds; p++) {
        uint64_t *cur = NULL, cn = 0;
        if (done[p]) continue;
        const uint32_t q = match_all ? w5e_other_end(s, preds, npreds, p, done) : 0;
        const int low = w5e_side(preds[p].op) == 1;
        if (q) done[q] = 1;
        if (q ? w5e_eval_range(s, &preds[low ? p : q], &preds[low ? q : p], &cur, &cn, err, errlen) : w5e_eval_pred(s, &preds[p], &cur, &cn, err, errlen)) { free(acc); free(done); return -1; }
        if (!is_sorted64(cur, cn)) qsort(cur, (size_t)cn, sizeof(uint64_t), w5e_cmp_u64);
        if (p == 0) {
            acc = cur;
            an = cn;
            continue;
        }
        if (match_all) {
            uint64_t *next = (uint64_t *)malloc((size_t)((an < cn ? an : cn) + 1) * sizeof(uint64_t));
            uint64_t nn = 0, i = 0, j = 0;
            while (i < an && j < cn) {
                if (acc[i] == cur[j]) { next[nn++] = acc[i]; i++; j++; }
                else if (acc[i] < cur[j]) i++;
                else j++;
            }
            free(acc); free(cur);
            acc = next; an = nn;
            if (an == 0) break;
        } else {
            uint64_t *next = (uint64_t *)malloc((size_t)(an + cn + 1) * sizeof(uint64_t));
            uint64_t nn = 0, i = 0, j = 0;
            while (i < an && j < cn) {
                if (acc[i] == cur[j]) { next[nn++] = acc[i]; i++; j++; }
                else if (acc[i] < cur[j]) next[nn++] = acc[i++];
                else next[nn++] = cur[j++];
            }
            while (i < an) next[nn++] = acc[i++];
            while (j < cn) next[nn++] = cur[j++];
            free(acc); free(cur);
            acc = next; an = nn;
        }
    }
    free(done);
    *rows = acc;
    *n = an;
    return 0;
}

/* ---- upsert keys: one form for equal values, whatever the width or scale they were given in */
static inline void ups_int(uint8_t *kb, int neg, uint64_t v) { kb[0] = neg ? 'm' : 'p'; memcpy(kb + 1, &v, 8); }   /* i and u of the same value agree */
static inline void ups_dec(uint8_t *kb, int64_t v, int places) {
    while (places > 0 && v % 10 == 0) { v /= 10; places--; }                   /* 1.50 and 1.5 agree */
    kb[0] = 'd'; kb[1] = (uint8_t)(v ? places : 0); memcpy(kb + 2, &v, 8);
}
static inline int ups_float(uint8_t *kb, double d) {
    if (d != d) return 0;                                                       /* NaN equals nothing */
    if (d == 0) d = 0;                                                          /* -0 is 0 */
    kb[0] = 'f'; memcpy(kb + 1, &d, 8); return 1;
}
/* nanoseconds of the fixed units W .. ns (2 .. 9); years and months are 0 */
static inline uint64_t ups_unit_ns(int u) { static const uint64_t f[10] = {0, 0, 604800000000000ull, 86400000000000ull, 3600000000000ull, 60000000000ull, 1000000000ull, 1000000ull, 1000ull, 1ull}; return u >= 0 && u <= 9 ? f[u] : 0; }
/* a datetime of unit `from` in unit `to`: 0 when it has no exact value there */
static inline int ups_time(int64_t v, int from, int to, int64_t *out) {
    if (from == to) { *out = v; return 1; }
    if (from == 0 && to == 1) { if (v > INT64_MAX / 12 || v < INT64_MIN / 12) return 0; *out = v * 12; return 1; }
    if (from == 1 && to == 0) { if (v % 12) return 0; *out = v / 12; return 1; }
    uint64_t a = ups_unit_ns(from), b = ups_unit_ns(to);
    if (!a || !b) return 0;                                                     /* a calendar unit against a fixed one */
    if (a >= b) { int64_t f = (int64_t)(a / b); if (v > INT64_MAX / f || v < -(INT64_MAX / f)) return 0; *out = v * f; return 1; }
    int64_t f = (int64_t)(b / a); if (v % f) return 0; *out = v / f; return 1;
}
static inline void ups_frac(uint8_t *kb, const SxFrac *z) { kb[0] = 'q'; kb[1] = z->neg != 0; memcpy(kb + 2, &z->num, 8); memcpy(kb + 10, &z->den, 8); }      /* z is reduced */
/* the key of stored row r: 1 with the key in *p, *n; 0 for a null */
static inline int ups_key_val(const W5Val *v, uint64_t r, uint8_t kb[24], const uint8_t **p, uint64_t *n) {
    if (v->valid && !v->valid[r]) return 0;
    *p = kb; *n = 9;
    switch (v->kind) {
    case W5V_BYTES: { uint64_t a = r ? v->ends[r - 1] : 0; *p = v->bytes + a; *n = v->ends[r] - a; if (W5T_IS_FRACTION(v->dtype)) { SxFrac z; if (!fraction_literal(*p, *n, &z)) return 0; ups_frac(kb, &z); *p = kb; *n = 18; } return 1; }
    case W5V_LABELS: {
        uint32_t c; memcpy(&c, v->data + 4 * r, 4);
        if (c >= v->nlevels) return 0;
        uint64_t a = c ? v->lends[c - 1] : 0; *p = v->lbytes + a; *n = v->lends[c] - a; return 1;
    }
    case W5V_CHAR: { uint32_t c; memcpy(&c, v->data + 4 * r, 4); kb[0] = 'c'; memcpy(kb + 1, &c, 4); *n = 5; return 1; }
    case W5V_DATETIME: { int64_t t; memcpy(&t, v->data + 8 * r, 8); if (t == INT64_MIN) return 0; kb[0] = 't'; memcpy(kb + 1, &t, 8); return 1; }
    case W5V_DECIMAL: { int64_t d; memcpy(&d, v->data + 8 * r, 8); ups_dec(kb, d, v->places); *n = 10; return 1; }
    case W5V_NUMBERS: {
        const uint8_t *q = v->data + (uint64_t)v->w * r;
        if (v->k == 'f') { double d; if (v->w == 2) { uint16_t h; memcpy(&h, q, 2); d = hdi5_f16(h); } else if (v->w == 4) { float f; memcpy(&f, q, 4); d = f; } else memcpy(&d, q, 8); return ups_float(kb, d); }
        if (v->k == 'i') { int64_t x = 0; if (v->w == 1) x = (int8_t)q[0]; else if (v->w == 2) { int16_t t; memcpy(&t, q, 2); x = t; } else if (v->w == 4) { int32_t t; memcpy(&t, q, 4); x = t; } else memcpy(&x, q, 8); ups_int(kb, x < 0, (uint64_t)x); return 1; }
        uint64_t x = 0; memcpy(&x, q, (size_t)(v->w < 8 ? v->w : 8)); ups_int(kb, 0, x); return 1;
    }
    default: return 0;
    }
}
/* the key of new row r, in the form of the stored column `like` (its unit and scale): 1 key, 0 null or no such stored value, -1 not a key type */
static inline int ups_key_in(const W5In *c, uint64_t r, const W5Val *like, uint8_t kb[24], const uint8_t **p, uint64_t *n) {
    if (c->valid && !c->valid[r]) return 0;
    *p = kb; *n = 9;
    switch (c->kind) {
    case W5I_TEXT: case W5I_URL: case W5I_EMAIL: case W5I_PHONE: { uint64_t a = r ? c->ends[r - 1] : 0; *p = c->bytes + a; *n = c->ends[r] - a; return 1; }
    case W5I_BYTES: { if (c->nw) { *p = (const uint8_t *)c->values + r * (uint64_t)c->nw; *n = (uint64_t)c->nw; return 1; } uint64_t a = r ? c->ends[r - 1] : 0; *p = c->bytes + a; *n = c->ends[r] - a; return 1; }
    case W5I_FRACTION: {
        if (c->nfield != 3) return -1;
        const uint64_t a = get_u((const uint8_t *)c->field[1].values + r * (uint64_t)c->field[1].nw, c->field[1].nw), b = get_u((const uint8_t *)c->field[2].values + r * (uint64_t)c->field[2].nw, c->field[2].nw), g = sx_gcd(a, b);
        if (!b) return 0;                                            /* refused when it is written */
        const SxFrac z = {a && ((const uint8_t *)c->field[0].values)[r], a / g, b / g};
        ups_frac(kb, &z); *n = 18;
        return 1;
    }
    case W5I_LABELS: case W5I_ENUM: {
        uint32_t k = c->codes[r];
        if (k >= c->nlevels) return 0;
        uint64_t a = k ? c->lends[k - 1] : 0; *p = c->lbytes + a; *n = c->lends[k] - a; return 1;
    }
    case W5I_CHAR: kb[0] = 'c'; memcpy(kb + 1, &c->codes[r], 4); *n = 5; return 1;
    case W5I_DATETIME: {
        int64_t t = ((const int64_t *)c->values)[r], u;
        if (t == INT64_MIN) return 0;
        if (!ups_time(t, c->unit, like->kind == W5V_DATETIME ? like->unit : c->unit, &u)) return 0;
        kb[0] = 't'; memcpy(kb + 1, &u, 8); return 1;
    }
    case W5I_DECIMAL: ups_dec(kb, ((const int64_t *)c->values)[r], c->places); *n = 10; return 1;
    case W5I_NUMBERS: {
        const uint8_t *q = (const uint8_t *)c->values + (uint64_t)c->nw * r;
        if (c->nk == 'f') { double d; if (c->nw == 2) { uint16_t h; memcpy(&h, q, 2); d = hdi5_f16(h); } else if (c->nw == 4) { float f; memcpy(&f, q, 4); d = f; } else memcpy(&d, q, 8); return ups_float(kb, d); }
        if (c->nk == 'i') { int64_t x = 0; if (c->nw == 1) x = (int8_t)q[0]; else if (c->nw == 2) { int16_t t; memcpy(&t, q, 2); x = t; } else if (c->nw == 4) { int32_t t; memcpy(&t, q, 4); x = t; } else memcpy(&x, q, 8); ups_int(kb, x < 0, (uint64_t)x); return 1; }
        uint64_t x = 0; memcpy(&x, q, (size_t)(c->nw < 8 ? c->nw : 8)); ups_int(kb, 0, x); return 1;
    }
    default: return -1;
    }
}

#define KEY_BATCH (1u << 20)                                         /* rows of a key column looked at together */
enum { KEYS_FEW = 16, KEYS_LOOK = 4096 };                            /* so few keys, or more rows than this: not every row is looked at */
static int keys_like(W5Many *s, uint32_t col, W5Val *v, char *err, size_t errlen) { return w5set_values(s, col, 0, s->rows ? 1 : 0, v, err, errlen); }
/* puts the keys of these rows into the map; which[r]: the entry of row r, -1 for a null. NULL: not needed */
static int keys_add(W5Many *s, uint32_t col, const W5In *in, W5Map *keys, int64_t *which, char *err, size_t errlen) {
    W5Val like;
    if (keys_like(s, col, &like, err, errlen)) return -1;
    int rc = 0;
    for (uint64_t r = 0; r < in->rows && !rc; r++) {
        uint8_t kb[24]; const uint8_t *p; uint64_t n;
        int got = ups_key_in(in, r, &like, kb, &p, &n);
        if (got < 0) rc = edit_fail(err, errlen, "key column '%.*s': this type cannot be a key", (int)in->name_len, in->name);
        int64_t e = got > 0 ? (int64_t)w5map_put(keys, p, n, NULL) : -1;
        if (which) which[r] = e;
    }
    w5v_free(&like);
    return rc;
}
/* the rows whose key is in the map, in order; which: the entry of each as u32. Reads the column in batches */
static int cmp_pair(const void *a, const void *b);
static int keys_hit(W5Many *s, uint32_t col, const W5Map *keys, box_Buf *rows, box_Buf *which, char *err, size_t errlen) {
    uint8_t *skip = NULL;                                            /* segments whose values all lie outside the keys */
    const uint32_t grp = s->ov ? 0 : s->col_group[col], nseg = s->ov ? 0 : s->gn[grp];
    if (keys->n && s->rows > KEYS_LOOK) {
        W5Val like;
        if (keys_like(s, col, &like, err, errlen)) return -1;
        const int whole = like.kind == W5V_NUMBERS && (like.k == 'i' || like.k == 'u') && w5set_col_dtype(s, col) != 0x30, text = like.kind == W5V_BYTES && w5set_col_dtype(s, col) == 0x90;
        w5v_free(&like);
        if ((whole || text) && keys->n <= KEYS_FEW) {                 /* each is looked for by itself, with the tables and the hash directory of the file */
            box_Buf pair = {0};
            int rc = 0;
            for (uint64_t e = 0; e < keys->n && !rc; e++) {
                const uint8_t *k = keys->kb + keys->ko[e]; uint64_t l = keys->ko[e + 1] - keys->ko[e], *hit = NULL, nh = 0;
                char t[32];
                if (whole) { int64_t v; if (l != 9 || (k[0] != 'p' && k[0] != 'm')) continue; memcpy(&v, k + 1, 8); l = (uint64_t)(k[0] == 'm' ? snprintf(t, sizeof t, "%lld", (long long)v) : snprintf(t, sizeof t, "%llu", (unsigned long long)v)); k = (const uint8_t *)t; }
                rc = w5set_find(s, col, k, l, k, l, &hit, &nh, err, errlen);
                for (uint64_t q = 0; q < nh && !rc; q++) { const uint64_t p[2] = {hit[q], e}; box_put(&pair, p, 16); }
                free(hit);
            }
            const uint64_t n = pair.n / 16, *p = (const uint64_t *)(const void *)pair.p;
            if (n > 1) qsort(pair.p, (size_t)n, 16, cmp_pair);
            for (uint64_t q = 0; q < n && !rc; q++) { const uint32_t x = (uint32_t)p[2 * q + 1]; box_put(rows, &p[2 * q], 8); if (which) box_put(which, &x, 4); }
            free(pair.p);
            return rc ? -1 : 0;
        }
        if (whole && nseg > 1) {
            __int128 lo = 0, hi = 0; int any = 0;
            for (uint64_t e = 0; e < keys->n; e++) {
                const uint8_t *k = keys->kb + keys->ko[e]; uint64_t u; int64_t i;
                if (keys->ko[e + 1] - keys->ko[e] != 9 || (k[0] != 'p' && k[0] != 'm')) continue;
                memcpy(&u, k + 1, 8); memcpy(&i, k + 1, 8);
                const __int128 v = k[0] == 'm' ? (__int128)i : (__int128)u;
                if (!any || v < lo) lo = v;
                if (!any || v > hi) hi = v;
                any = 1;
            }
            skip = (uint8_t *)edit_xcalloc(nseg);
            for (uint32_t g = 0; g < nseg; g++) {
                const W5Bound *w = any && s->gseg ? seg_has(&s->gseg[grp][g], s->col_local[col]) : NULL;      /* the list may rule it out before it is opened */
                if (w && w->kind < 2 && (w->kind ? hi < (__int128)w->lo || lo > (__int128)w->hi : hi < (__int128)(int64_t)w->lo || lo > (__int128)(int64_t)w->hi)) { skip[g] = 1; continue; }
                __int128 a, b; W5R *r = any ? w5set_at(s, grp, g, err, errlen) : NULL; if (any && !r) { free(skip); return -1; } skip[g] = !any || (w5r_bounds(r, s->col_local[col], &a, &b) && (a > hi || b < lo));
            }
        }
    }
    uint32_t g = 0;
    for (uint64_t at = 0; at < s->rows && keys->n; at += KEY_BATCH) {
        W5Val v;
        uint64_t n = s->rows - at < KEY_BATCH ? s->rows - at : KEY_BATCH;
        if (skip) {
            while (g < nseg && skip[g]) g++;                          /* the next segment that may have one of them */
            if (g == nseg) break;
            uint32_t z = g;
            while (z + 1 < nseg && !skip[z + 1]) z++;
            const uint64_t from = s->gfirst[grp][g], to = z + 1 < nseg ? s->gfirst[grp][z + 1] : s->rows;
            if (at < from) at = from;
            if (at >= to) { g = z + 1; at -= KEY_BATCH; continue; }
            n = to - at < KEY_BATCH ? to - at : KEY_BATCH;
        }
        if (w5set_values(s, col, at, n, &v, err, errlen)) { free(skip); return -1; }
        for (uint64_t r = 0; r < n; r++) {
            uint8_t kb[24]; const uint8_t *p; uint64_t len;
            int64_t e = ups_key_val(&v, r, kb, &p, &len) == 1 ? w5map_get(keys, p, len) : -1;
            if (e < 0) continue;
            uint64_t row = at + r; uint32_t x = (uint32_t)e;
            box_put(rows, &row, 8);
            if (which) box_put(which, &x, 4);
        }
        w5v_free(&v);
        if (skip && n < KEY_BATCH) at -= KEY_BATCH - n;               /* the end of a stretch of segments, not of the table */
    }
    free(skip);
    return 0;
}
int w5set_find_many(W5Many *s, uint32_t col, const W5In *keys, uint64_t **rows, uint64_t *ends, char *err, size_t errlen) {
    if (!s || !keys || !rows || (!ends && keys->rows)) return edit_fail(err, errlen, "invalid argument");
    *rows = NULL;
    if (col >= s->ncols) return edit_fail(err, errlen, "column index %u out of range", col);
    uint64_t n = keys->rows, all = 0;
    box_Buf hit = {0}, ent = {0};
    W5Map m; w5map_init(&m);
    int64_t *which = (int64_t *)edit_xmalloc(n * 8 + 8);
    int rc = keys_add(s, col, keys, &m, which, err, errlen) || keys_hit(s, col, &m, &hit, &ent, err, errlen) ? -1 : 0;
    if (!rc) {
        uint64_t nh = hit.n / 8, *at = (uint64_t *)edit_xcalloc((m.n + 1) * 8ull), *by = (uint64_t *)edit_xmalloc(nh * 8 + 8);
        const uint64_t *hr = (const uint64_t *)(const void *)hit.p; const uint32_t *he = (const uint32_t *)(const void *)ent.p;
        for (uint64_t q = 0; q < nh; q++) at[he[q] + 1]++;            /* rows by entry, then by key as given: a key given twice gets its rows twice */
        for (uint64_t e = 0; e < m.n; e++) at[e + 1] += at[e];
        for (uint64_t r = 0; r < n; r++) { if (which[r] >= 0) all += at[which[r] + 1] - at[which[r]]; ends[r] = all; }
        uint64_t *out = (uint64_t *)edit_xmalloc(all * 8 + 8), *next = (uint64_t *)edit_xmalloc(m.n * 8ull + 8);
        if (m.n) memcpy(next, at, m.n * 8ull);
        for (uint64_t q = 0; q < nh; q++) by[next[he[q]]++] = hr[q];
        for (uint64_t r = 0; r < n; r++) if (which[r] >= 0) { uint64_t k = at[which[r] + 1] - at[which[r]]; memcpy(out + (ends[r] - k), by + at[which[r]], k * 8); }
        free(at); free(by); free(next);
        *rows = out;
    }
    w5map_free(&m); free(hit.p); free(ent.p); free(which);
    return rc;
}
static int w5_upsert_go(const char *path, const char *key_col, const W5In *in, uint32_t ncols, const W5Write *opts, char *err, size_t errlen);
static int free_upsert(const char *path, const W5Op *o, uint32_t n, const W5Write *w, char *err, size_t errlen) { (void)n; return w5_upsert_go(path, o->key, o->in, o->ncols, w, err, errlen); }
static int w5_upsert_go(const char *path, const char *key_col, const W5In *in, uint32_t ncols, const W5Write *opts, char *err, size_t errlen) {
    if (!path || !key_col || !in || ncols == 0) {
        if (err && errlen) snprintf(err, errlen, "invalid argument");
        return -1;
    }
    V9Stat st;
    if (vt_is(path)) { W5Write w; if (opts) w = *opts; else w5_write_defaults(&w); int first = vt_first(path, in, ncols, &w, err, errlen); if (first <= 0) return first; }
    else if (v9_stat(path, &st) != 0) {
        W5Write w;
        if (opts) w = *opts; else w5_write_defaults(&w);
        W5Lock n;
        if (lock_name(path, &n, err, errlen)) return -1;
        int gone = v9_stat(path, &st) != 0, rc = gone ? whole_new(path, path, in, ncols, &w, err, errlen) : 0;
        w5box_unlock(&n);
        if (gone) { if (!rc) VLOG_COUNT(VCOL_COUNT_ROWS_WRITTEN, in[0].rows); return rc; }
    }
    if (!plf.on) { const W5Op o = {.op = W5OP_UPSERT, .in = in, .ncols = ncols, .key = key_col}; const int done = free_go(path, &o, 1, opts, free_upsert, err, errlen); if (done <= 0) return done; }
    W5Lock l;
    if (!plf.on && lock_wait(path, &l, err, errlen)) return -1;
    if (plf.on) l.fd = l.mutex = -1;
    W5Many *s = plf.on == 1 ? w5set_open_few(path, 1, err, errlen) : w5set_open_ex(path, 2, 0, err, errlen);
    if (!s) { w5box_unlock(&l); return -1; }
    if (w5_schema_compatible(s, in, ncols, err, errlen) != 0) { w5set_close(s); w5box_unlock(&l); return -1; }
    int64_t kidx = w5set_find_name(s, (const uint8_t *)key_col, (uint32_t)strlen(key_col));
    if (kidx < 0) {
        w5set_close(s); w5box_unlock(&l);
        if (err && errlen) snprintf(err, errlen, "key column '%s' not found", key_col);
        return -1;
    }
    uint64_t in_rows = in[0].rows;
    W5Map keys; w5map_init(&keys);
    box_Buf gone = {0};                                              /* every old row whose key is one of the new keys goes; a null key matches nothing */
    if (keys_add(s, (uint32_t)kidx, &in[kidx], &keys, NULL, err, errlen) || keys_hit(s, (uint32_t)kidx, &keys, &gone, NULL, err, errlen)) {
        w5map_free(&keys); free(gone.p); w5set_close(s); w5box_unlock(&l);
        return -1;
    }
    w5map_free(&keys);
    uint64_t *del = (uint64_t *)(void *)gone.p, dn = gone.n / 8;
    W5Write w;
    if (opts) w = *opts; else w5_write_defaults(&w);
    /* the rows that go and the rows that come are one change: both, or neither */
    Change c = {.what = "upsert", .del = del, .ndel = dn, .rows = in, .nrows_cols = ncols, .swaps = 1};
    int rc = in_rows ? 0 : 1;
    int64_t bad = rc ? -1 : w5set_dt_mismatch(s, in, ncols);
    if (bad >= 0) { if (err && errlen) snprintf(err, errlen, "column '%.*s': appended datetimes must have the unit of the stored ones", (int)in[bad].name_len, (const char *)in[bad].name); rc = -1; }
    if (!rc) rc = commit(path, &s, &c, &w, NULL, NULL, err, errlen);
    free(del);
    w5set_close(s); w5box_unlock(&l);
    return rc < 0 ? -1 : rc == 2 ? 2 : 0;                             /* 2: others were faster (free_go) */
}
int w5_upsert(const char *path, const char *key_col, const W5In *in, uint32_t ncols, const W5Write *opts, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_UPDATE, VCOL_SUB_WRITER, err, errlen);
    int rc_ = w5_upsert_go(path, key_col, in, ncols, opts, err, errlen);
    VLOG_DONE(c_, rc_, path, in && ncols ? in[0].rows : 0);
    return rc_;
}

static int cmp_pair(const void *a, const void *b);
/* the ops from .. to that give this column new values, as bits in uses */
static int op_uses(const W5Op *ops, uint32_t nops, const W5In *c, uint8_t *uses) {
    int any = 0;
    for (uint32_t k = 0; k < nops; k++) { uses[k] = ops[k].op == W5OP_UPDATE && is_named(ops[k].in, ops[k].ncols, c->name, c->name_len) >= 0; any |= uses[k]; }
    return any;
}
static int w5_apply_go(const char *path, const W5Op *ops, uint32_t nops, const W5Write *opts, char *err, size_t errlen) {
    if (!path || (!ops && nops)) return edit_fail(err, errlen, "invalid argument");
    if (!nops) return 0;
    if (!plf.on) { const int done = free_go(path, ops, nops, opts, w5_apply_go, err, errlen); if (done <= 0) return done; }
    W5Write w;
    if (opts) w = *opts; else w5_write_defaults(&w);
    if (vt_is(path) && enc_ahead) { const int there = vt_there(path); if (there <= 0) return there < 0 || nops != 1 || ops->op != W5OP_APPEND || !ops->in || !ops->ncols ? 0 : vt_first(path, ops->in, ops->ncols, &w, err, errlen); }
    else if (vt_is(path)) { int first = vt_first_ops(path, ops, nops, &w, err, errlen); if (first <= 0) return first; }
    W5Lock l;
    int only = !w.versioned, swaps = 0, deletes = 0;                 /* only: new rows and nothing else */
    for (uint32_t k = 0; k < nops; k++) { swaps |= ops[k].op == W5OP_UPSERT; deletes |= ops[k].op == W5OP_DELETE && ops[k].nrows; }
    for (uint32_t k = 0; k < nops && only; k++) only = ops[k].op == W5OP_APPEND;
    W5Many *s = only ? begin_few(path, &l, err, errlen) : begin(path, &l, err, errlen);
    if (!s) return -1;
    int rc = -1;
    W5Keep keep = {0};
    W5Map keys; w5map_init(&keys);
    box_Buf del = {0};
    const char *key = NULL; int64_t kc = -1;
    uint64_t nnew = 0, nset = 0;
    uint32_t np = 0, nparts = 0, nsets = 0;
    edit_Piece *p = (edit_Piece *)edit_xmalloc((nops + 1) * sizeof *p);
    uint32_t *from = (uint32_t *)edit_xmalloc((nops + 1) * 4ull);
    uint8_t *uses = (uint8_t *)edit_xmalloc(nops + 1ull), *other = (uint8_t *)edit_xmalloc(nops + 1ull);
    for (uint32_t k = 0; k < nops; k++) {
        const W5Op *o = &ops[k];
        if (o->op == W5OP_UPDATE || o->op == W5OP_DELETE) {
            if (o->nrows && !o->rows) { edit_fail(err, errlen, "operation %u: no row numbers", k); goto out; }
            for (uint64_t q = 0; q < o->nrows; q++) if (o->rows[q] >= s->rows) { edit_fail(err, errlen, "operation %u: row %llu is out of range", k, (unsigned long long)o->rows[q]); goto out; }
        }
        if (o->op == W5OP_DELETE) { box_put(&del, o->rows, o->nrows * 8); continue; }
        if (!o->in || !o->ncols) { edit_fail(err, errlen, "operation %u: no columns", k); goto out; }
        uint64_t rows = o->op == W5OP_UPDATE ? o->nrows : o->in[0].rows;
        for (uint32_t c = 0; c < o->ncols; c++) {
            if (o->in[c].rows != rows) { edit_fail(err, errlen, "operation %u: all columns must have the same number of rows", k); goto out; }
            if (o->op == W5OP_UPDATE && w5set_find_col(s, o->in[c].name, o->in[c].name_len) < 0) { edit_fail(err, errlen, "no column '%.*s'", (int)o->in[c].name_len, o->in[c].name); goto out; }
        }
        if (own_name(o->in, o->ncols, err, errlen)) goto out;
        int64_t bad = o->op == W5OP_UPDATE ? sorted_by(s, o->in, o->ncols) : -1;
        if (bad >= 0) { edit_fail(err, errlen, "the rows are sorted by '%.*s'; write the file again to change that column", (int)o->in[bad].name_len, o->in[bad].name); goto out; }
        if (o->op == W5OP_UPDATE) { nset += o->ncols; if ((bad = w5set_dt_mismatch(s, o->in, o->ncols)) >= 0) { edit_fail(err, errlen, "column '%.*s': the new values must have the type of the column", (int)o->in[bad].name_len, o->in[bad].name); goto out; } continue; }
        if (o->op != W5OP_APPEND && o->op != W5OP_UPSERT) { edit_fail(err, errlen, "operation %u: unknown kind %d", k, o->op); goto out; }
        if (!enc_ghost && w5_schema_compatible(s, o->in, o->ncols, err, errlen)) goto out;
        if (o->op == W5OP_UPSERT) {
            if (!o->key || (key && strcmp(key, o->key))) { edit_fail(err, errlen, key ? "all upserts of one call need the same key column" : "an upsert needs a key column"); goto out; }
            key = o->key;
            if ((kc = w5set_find_name(s, (const uint8_t *)key, (uint32_t)strlen(key))) < 0) { edit_fail(err, errlen, "key column '%s' not found", key); goto out; }
        }
        if (rows) { from[np] = k; p[np++] = (edit_Piece){o->in, 0, rows}; nnew += rows; }
    }
    /* new rows, the last operation first: a row gives way to a later upsert with its key */
    W5In *add = (W5In *)kalloc(&keep, (s->ncols + 1) * sizeof *add);
    if (np) {
        uint64_t *pick = (uint64_t *)kalloc(&keep, nnew * 8 + 8), at = nnew, base = nnew;
        W5Val like;
        if (kc >= 0 && keys_like(s, (uint32_t)kc, &like, err, errlen)) goto out;
        int bad = 0;
        for (uint32_t k = np; k-- > 0 && kc >= 0;) {
            const W5Op *o = &ops[from[k]];
            base -= p[k].b;
            for (uint64_t r = p[k].b; r-- > 0 && !bad;) {
                uint8_t kb[24]; const uint8_t *kp; uint64_t kl; int added = 1;
                int got = ups_key_in(&o->in[kc], r, &like, kb, &kp, &kl);
                if (got < 0) bad = edit_fail(err, errlen, "key column '%s': this type cannot be a key", key);
                else if (got && o->op == W5OP_UPSERT) (void)w5map_put(&keys, kp, kl, &added);
                else if (got) added = w5map_get(&keys, kp, kl) < 0;
                if (added) pick[--at] = base + r;
            }
        }
        if (kc >= 0) w5v_free(&like);
        if (bad || (kc >= 0 && keys_hit(s, (uint32_t)kc, &keys, &del, NULL, err, errlen))) goto out;
        for (uint32_t c = 0; c < s->ncols; c++) {
            for (uint32_t k = 0; k < np; k++) p[k].c = &ops[from[k]].in[c];
            if (np == 1) add[c] = *p[0].c; else if (join_in(p, np, &add[c], &keep, err, errlen)) goto out;
            if (kc >= 0 && at) { W5In all = add[c]; if (in_pick(&all, pick + at, nnew - at, &add[c], &keep, err, errlen)) goto out; }
        }
        int64_t dt = enc_ghost ? -1 : w5set_dt_mismatch(s, add, s->ncols);
        if (dt >= 0) { edit_fail(err, errlen, "column '%.*s': appended datetimes must have the unit of the stored ones", (int)add[dt].name_len, add[dt].name); goto out; }
    }
    uint64_t *d = (uint64_t *)(void *)del.p, nd = 0;
    if (del.n > 8) qsort(d, del.n / 8, 8, cmp_u64s);
    for (uint64_t q = 0; q < del.n / 8; q++) if (!q || d[q] != d[nd - 1]) d[nd++] = d[q];
    if (nd == s->rows && !np && enc_ahead) { rc = 0; goto out; }
    if (nd && nd == s->rows && !np && !(w5_emptied && !vt_is(path))) { rc = delete_all(path, &s, &w, err, errlen); goto out; }
    if (nd && nd == s->rows && !np && w5_emptied) { w5_emptied = 2; rc = 0; goto out; }
    /* new values, column by column: of a cell given more than once the last one, and none for rows that go. Columns given by the same operations are one part */
    SetPart *parts = (SetPart *)kalloc(&keep, (nset + 1) * sizeof *parts);
    W5In *sets = (W5In *)kalloc(&keep, (nset + 1) * sizeof *sets);
    for (uint32_t k = 0; k < nops; k++) for (uint32_t c = 0; ops[k].op == W5OP_UPDATE && c < ops[k].ncols; c++) {
        const W5In *me = &ops[k].in[c];
        if (is_named(sets, nsets, me->name, me->name_len) >= 0) continue;
        (void)op_uses(ops, nops, me, uses);
        uint64_t m = 0, n = 0;
        for (uint32_t z = k; z < nops; z++) if (uses[z]) m += ops[z].nrows;
        uint64_t *pair = (uint64_t *)edit_xmalloc(m * 16 + 16), *pos = (uint64_t *)kalloc(&keep, m * 8 + 8), *pick = (uint64_t *)kalloc(&keep, m * 8 + 8), at = 0, x = 0;
        for (uint32_t z = k; z < nops; z++) if (uses[z]) for (uint64_t q = 0; q < ops[z].nrows; q++, at++) { pair[2 * at] = ops[z].rows[q]; pair[2 * at + 1] = at; }
        qsort(pair, m, 16, cmp_pair);
        for (uint64_t q = 0; q < m; q++) {
            uint64_t row = pair[2 * q];
            if (q + 1 < m && pair[2 * q + 2] == row) continue;
            while (x < nd && d[x] < row) x++;
            if (x < nd && d[x] == row) continue;
            pos[n] = row; pick[n++] = pair[2 * q + 1];
        }
        free(pair);
        uint32_t first = nsets;
        for (uint32_t c2 = c; c2 < ops[k].ncols; c2++) {
            const W5In *you = &ops[k].in[c2];
            if (is_named(sets, nsets, you->name, you->name_len) >= 0) continue;
            (void)op_uses(ops, nops, you, other);
            if (memcmp(uses, other, nops)) continue;
            uint32_t j = 0;
            for (uint32_t z = k; z < nops; z++) if (uses[z] && ops[z].nrows) p[j++] = (edit_Piece){&ops[z].in[is_named_by(ops[z].in, ops[z].ncols, c2, you->name, you->name_len)], 0, ops[z].nrows};
            W5In all = *you;
            if (j && join_in(p, j, &all, &keep, err, errlen)) goto out;
            if (in_pick(&all, pick, n, &sets[nsets], &keep, err, errlen)) goto out;
            nsets++;
        }
        if (n) parts[nparts++] = (SetPart){pos, n, sets + first, nsets - first};
    }
    if (!nparts && !nd && !np) { rc = 0; goto out; }
    Change c = {.what = "apply", .set = parts, .nset = nparts, .del = nd ? d : NULL, .ndel = nd, .rows = np ? add : NULL, .nrows_cols = np ? s->ncols : 0, .swaps = swaps && !deletes};
    rc = commit(path, &s, &c, &w, NULL, NULL, err, errlen);          /* 2: others were faster (free_go) */
out:
    w5map_free(&keys); free(del.p); free(p); free(from); free(uses); free(other);
    w5b_keep_free(&keep);
    w5set_close(s);
    if (!enc_ahead) w5box_unlock(&l);
    return rc;
}
int w5_apply(const char *path, const W5Op *ops, uint32_t nops, const W5Write *opts, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_UPDATE, VCOL_SUB_WRITER, err, errlen);
    int rc_ = w5_apply_go(path, ops, nops, opts, err, errlen);
    VLOG_DONE(c_, rc_, path, 0);
    return rc_;
}

/* ---- reading in batches (W5Scan), one large value in pieces (W5Blob), writing in batches (W5StreamWriter), rows picked one by one (w5set_take) */

static uint64_t val_bytes(const W5Val *v) {
    if (v->kind == W5V_CLIPS) return val_bytes(v->video) + val_bytes(v->audio);
    if (v->kind == W5V_BYTES) return (v->rows ? v->ends[v->rows - 1] : 0) + 8 * v->rows;
    if (v->kind != W5V_ARRAY) return v->rows * (uint64_t)(v->kind == W5V_LABELS ? 4 : old_width(v));
    uint64_t *x = varr_starts(v), n = x[v->rows];
    free(x);
    return n * (uint64_t)v->w;
}
/* the batch that was read ahead goes: the scan ends, or goes on somewhere else */
static void scan_forget(W5Scan *sc) {
    if (!sc->later) return;
    if (later_end(sc->later)) { if (sc->next_rc == 1) for (uint32_t k = 0; k < sc->nc; k++) w5v_free(&sc->next[k]); }
    else { sc->own = NULL; sc->next = NULL; sc->sum = NULL; }        /* after a fork: who knows how far it was */
    sc->later = NULL; sc->calls = 0;
}
void w5scan_close(W5Scan *sc) {
    if (!sc) return;
    scan_forget(sc);
    w5set_close(sc->own); free(sc->next);
    if (!--sc->s->scans) while (sc->s->ntwin) w5set_close(sc->s->twin[--sc->s->ntwin]);
    free(sc->cols); free(sc->ids); free(sc->sum); free(sc->seen); free(sc->seen_rows);
    free(sc);
}
W5Scan *w5scan_open_opt(W5Many *s, const W5ScanOpt *o, char *err, size_t errlen) {
    if (!s || !o) { edit_fail(err, errlen, "null table handle"); return NULL; }
    uint32_t nc = o->nc && o->cols ? o->nc : s->ncols;
    if (o->start > s->rows || o->count > s->rows - o->start) { edit_fail(err, errlen, "rows out of range"); return NULL; }
    W5Scan *sc = (W5Scan *)edit_xcalloc(sizeof *sc);
    sc->cols = (uint32_t *)edit_xcalloc((nc + 1) * 4ull);
    sc->seen = (uint64_t *)edit_xcalloc((nc + 1) * 8ull); sc->seen_rows = (uint64_t *)edit_xcalloc((nc + 1) * 8ull);
    sc->s = sc->use = s; sc->nc = nc; sc->threads = o->threads; s->scans++;
    sc->batch_rows = o->batch_rows ? o->batch_rows : 65536; sc->batch_bytes = o->batch_bytes;
    for (uint32_t i = 0; i < nc; i++) {
        sc->cols[i] = o->nc && o->cols ? o->cols[i] : i;
        if (sc->cols[i] >= s->ncols) { edit_fail(err, errlen, "column index %u out of range", sc->cols[i]); w5scan_close(sc); return NULL; }
    }
    sc->pos = o->start; sc->end = o->count ? o->start + o->count : s->rows;
    if (o->npreds) {
        uint64_t n = 0, m = 0;
        if (w5set_filter(s, o->preds, o->npreds, !o->match_any, &sc->ids, &n, err, errlen)) { w5scan_close(sc); return NULL; }
        if (!sc->ids) sc->ids = (uint64_t *)edit_xcalloc(8);
        for (uint64_t k = 0; k < n; k++) if (sc->ids[k] >= sc->pos && sc->ids[k] < sc->end) sc->ids[m++] = sc->ids[k];
        sc->pos = 0; sc->end = m;
    }
    sc->first = sc->pos;
    return sc;
}
W5Scan *w5scan_open(W5Many *s, const uint32_t *cols, uint32_t nc, uint64_t batch_rows, int threads, char *err, size_t errlen) {
    W5ScanOpt o = {.cols = cols, .nc = nc, .batch_rows = batch_rows, .threads = threads};
    return w5scan_open_opt(s, &o, err, errlen);
}
/* adds the bytes of column k in rows pos .. pos + n: from the ends of texts and files, else what a row took so far */
static int scan_sizes(W5Scan *sc, uint32_t k, uint64_t n, uint64_t *add, char *err, size_t errlen) {
    W5Many *s = sc->use;
    uint32_t col = sc->cols[k], d = w5set_col_dtype(s, col);
    if (!sc->seen_rows[k]) {
        W5Val v;
        if (w5set_values(s, col, sc->ids ? sc->ids[sc->pos] : sc->pos, 1, &v, err, errlen)) return -1;
        sc->seen[k] = val_bytes(&v); sc->seen_rows[k] = 1;
        w5v_free(&v);
    }
    uint64_t mean = (sc->seen[k] + sc->seen_rows[k] - 1) / sc->seen_rows[k];
    if (col >= s->ncols || (d != 0x90 && d != W5T_BYTES && d != W5T_VCOL && (d < 0xE1 || d > 0xEB || d == 0xE8 || d == 0xE9))) { for (uint64_t r = 0; r < n; r++) add[r] += mean; return 0; }
    OvPieces q = {0};
    int rc = 0;
    uint64_t ng = 1, to = 0;
    W5Range whole = {sc->pos, n}, *g = sc->ids ? ranges_of(sc->ids + sc->pos, n, &ng) : &whole;
    for (uint64_t k = 0; k < ng && !rc; k++) { rc = ov_pieces(s, col, g[k].start, g[k].count, to, &q, err, errlen); to += g[k].count; }
    if (sc->ids) free(g);
    for (uint64_t p = 0; p < q.n && !rc; p++) {
        OvPiece x = q.p[p];
        while (x.n && !rc) {
            W5R *r = NULL; uint32_t lc = x.lc; uint64_t at = x.at, m = x.n;
            if (x.seg == OV_BASE) {
                uint32_t g = s->col_group[col], f = w5set_seg(s->gfirst[g], s->gn[g], at);
                if (!(r = w5set_at(s, g, f, err, errlen))) { rc = -1; break; }
                lc = s->col_local[col]; at -= s->gfirst[g][f];
                if (m > w5r_rows(r) - at) m = w5r_rows(r) - at;
            } else if (x.seg != OV_DIFF) r = s->ov->xr[x.seg];
            uint32_t i = r ? r->named[lc] : 0;
            uint64_t *b = NULL, *l = NULL;
            if (r && !r->c[i].elem && rd_kid(r, i, W5R_ENDS) >= 0 && rd_kid(r, i, W5R_UNITS) >= 0) rc = spans(r, i, at, m, &b, &l, err, errlen);
            if (!rc) for (uint64_t j = 0; j < m; j++) add[x.to + j] += l ? l[j] + 8 : mean;
            free(b); free(l);
            x.n -= m; x.at += m; x.to += m;
        }
    }
    free(q.p);
    return rc;
}
/* the rows of the next batch: 1, 0 at the end, -1 */
static int scan_cut(W5Scan *sc, uint64_t *rows, char *err, size_t errlen) {
    *rows = 0;
    if (sc->pos >= sc->end) return 0;
    uint64_t n = sc->end - sc->pos;
    if (n > sc->batch_rows) n = sc->batch_rows;
    while (sc->batch_bytes) {
        int fresh = !sc->sum || sc->pos < sc->wstart || sc->pos >= sc->wend;
        if (fresh) {
            uint64_t *a = (uint64_t *)edit_xcalloc((n + 1) * 8);
            for (uint32_t k = 0; k < sc->nc; k++) if (scan_sizes(sc, k, n, a, err, errlen)) { free(a); return -1; }
            uint64_t t = 0;
            for (uint64_t r = 0; r < n; r++) a[r] = t += a[r];
            free(sc->sum); sc->sum = a; sc->wstart = sc->pos; sc->wend = sc->pos + n;
        }
        uint64_t off = sc->pos - sc->wstart, before = off ? sc->sum[off - 1] : 0, most = sc->wend - sc->pos, m = 0;
        while (m < most && m < n && sc->sum[off + m] - before <= sc->batch_bytes) m++;
        if (!fresh && m == most && m < n) { sc->wend = sc->wstart; continue; }      /* the window ended, not the batch: a new window from here */
        n = m ? m : 1;
        break;
    }
    *rows = n;
    return 1;
}
static void scan_done(W5Scan *sc, uint64_t rows) { sc->first = sc->pos; sc->got = rows; sc->pos += rows; }
static int scan_read(W5Scan *sc, W5Val *outs, uint64_t *n, char *err, size_t errlen) {
    int more = scan_cut(sc, n, err, errlen);
    if (more <= 0) return more;
    memset(outs, 0, sc->nc * sizeof *outs);
    return (sc->ids ? picked_rows(sc->use, sc->cols, sc->nc, sc->ids + sc->pos, *n, sc->threads, outs, err, errlen)
                    : w5set_read_columns(sc->use, sc->cols, sc->nc, sc->pos, *n, sc->threads, outs, err, errlen)) ? -1 : 1;
}
static void scan_ahead(void *p) { W5Scan *sc = (W5Scan *)p; sc->why[0] = 0; sc->next_rc = scan_read(sc, sc->next, &sc->next_rows, sc->why, sizeof sc->why); }
#define AHEAD_LEAST (256u << 10)                                     /* bytes of a batch: below it another thread takes longer to wake up than to read */
static void scan_begin(W5Scan *sc, const W5Val *last) {
    const int threads = threads_for(sc->threads);
    if (threads < 2 || ++sc->calls < 2 || sc->pos >= sc->end || !sc->s->path || sc->s->rfd == -2) return;
    if (!sc->own) {
        uint64_t bytes = 0;
        for (uint32_t k = 0; k < sc->nc; k++) bytes += val_bytes(&last[k]);
        if (bytes < AHEAD_LEAST) return;
        if (!(sc->own = box_again(sc->s))) { sc->calls = INT_MIN; return; }      /* the file is another one by now: s goes on alone */
        sc->own->scans++;                                            /* it keeps its handles from batch to batch */
        sc->next = (W5Val *)edit_xcalloc((sc->nc + 1) * sizeof *sc->next);
    }
    sc->use = sc->own;
    sc->later = later_begin(threads, scan_ahead, sc);
}
int w5scan_next(W5Scan *sc, W5Val *outs, uint64_t *got_rows, char *err, size_t errlen) {
    if (!sc || !outs || !got_rows) return edit_fail(err, errlen, "invalid argument");
    uint64_t n = 0;
    int more;
    *got_rows = 0;
    if (sc->later && later_end(sc->later)) {
        n = sc->next_rows; more = sc->next_rc;
        if (more == 1) memcpy(outs, sc->next, sc->nc * sizeof *outs); else if (more < 0) edit_fail(err, errlen, "%s", sc->why);
        sc->later = NULL; sc->use = sc->s;
    } else {
        if (sc->later) { sc->own = NULL; sc->next = NULL; sc->sum = NULL; sc->later = NULL; sc->use = sc->s; sc->calls = 0; }      /* after a fork: see scan_forget */
        more = scan_read(sc, outs, &n, err, errlen);
    }
    if (more <= 0) return more;
    for (uint32_t k = 0; k < sc->nc && sc->batch_bytes; k++) { sc->seen[k] += val_bytes(&outs[k]); sc->seen_rows[k] += n; }
    scan_done(sc, n);
    *got_rows = n;
    scan_begin(sc, outs);
    return 1;
}
uint64_t w5scan_rows(const W5Scan *sc, uint64_t *out) {
    for (uint64_t k = 0; out && k < sc->got; k++) out[k] = sc->ids ? sc->ids[sc->first + k] : sc->first + k;
    return sc->got;
}
void w5scan_seek(W5Scan *sc, uint64_t row) {
    scan_forget(sc);
    sc->use = sc->s; sc->calls = 0;
    if (sc->ids) { uint64_t lo = 0, hi = sc->end; while (lo < hi) { uint64_t mid = lo + (hi - lo) / 2; if (sc->ids[mid] < row) lo = mid + 1; else hi = mid; } row = lo; }
    sc->pos = row < sc->end ? row : sc->end;
    sc->first = sc->pos; sc->got = 0;
}

/* ---- one value in pieces: of a text or file only the chunks that hold the piece are decoded */
#define BLOB_AHEAD (1ull << 20)
struct W5Blob {
    W5R *r; uint32_t units; uint64_t from, size, at;
    uint8_t *own;                               /* a value that is put together from several columns: all of it */
    uint8_t *buf; uint64_t bat, bn;
};
void w5blob_close(W5Blob *b) { if (b) { free(b->own); free(b->buf); free(b); } }
static int blob_get(W5Blob *b, uint64_t at, uint64_t n, uint8_t *out, char *err, size_t errlen) {
    uint64_t a = b->from + at;
    return v5_read(b->r->f, b->units, &a, &n, 1, out, n, err, errlen);
}
int w5blob_open(W5Many *s, uint32_t col, uint64_t row, W5Blob **out, uint64_t *size, char *err, size_t errlen) {
    W5R *r; uint32_t lc; uint64_t at;
    if (!s || !out) return edit_fail(err, errlen, "invalid argument");
    *out = NULL;
    if (size) *size = 0;
    const uint32_t ct = col < s->ncols ? w5set_col_dtype(s, col) : 0;
    if (ct == 0x90 || ct == W5T_BYTES || ct == W5T_VCOL || (ct >= 0xE1 && ct <= 0xE6)) {      /* an old value that is kept as a difference */
        W5Val w = {0};
        const int one = ov_single(s, col, row, &w, err, errlen);
        if (one < 0) return -1;
        if (!one) {
            if (w.valid && !w.valid[0]) { w5v_free(&w); return 1; }
            if (w.kind != W5V_BYTES || w.rows != 1) { w5v_free(&w); return edit_fail(err, errlen, "only texts, documents and files can be read in pieces"); }
            W5Blob *b = (W5Blob *)edit_xcalloc(sizeof *b);
            b->own = w.bytes; w.bytes = NULL; b->size = w.ends[0];
            w5v_free(&w);
            if (size) *size = b->size;
            *out = b;
            return 0;
        }
    }
    if (ov_one(s, col, row, &r, &lc, &at, err, errlen)) return -1;
    uint32_t i = r->named[lc], d = r->c[i].dtype;
    if (r->c[i].elem || !(d == 0x90 || d == W5T_BYTES || d == W5T_VCOL || d == 0xEA || d == 0xEB || d == 0xEC || (d >= 0xE1 && d <= 0xE6))) return edit_fail(err, errlen, "only texts, documents and files can be read in pieces");
    int bad;
    uint8_t *v = valid_of(r, i, at, 1, err, errlen, &bad);
    if (bad) return -1;
    int null = v && !v[0];
    free(v);
    if (null) return 1;
    W5Blob *b = (W5Blob *)edit_xcalloc(sizeof *b);
    b->r = r;
    uint32_t c = i; uint64_t p = at;
    int x = rd_kid(r, i, W5R_INDEX), whole = 0;
    if (x >= 0) {                                                    /* values stored once: the number of this one */
        int u = rd_kid(r, i, W5R_UNIQUE);
        uint64_t *id = u < 0 ? NULL : numbers_of(r, (uint32_t)x, at, 1, err, errlen);
        if (u < 0) edit_fail(err, errlen, "bad index column");
        else if (id && *id >= r->c[u].rows) { edit_fail(err, errlen, "an index is out of range"); free(id); id = NULL; }
        if (!id) { free(b); return -1; }
        c = (uint32_t)u; p = *id;
        free(id);
    }
    int un = rd_kid(r, c, W5R_UNITS);
    if (rd_kid(r, i, W5R_SKELETON) >= 0 || rd_kid(r, c, W5R_ENDS) < 0 || un < 0 || rd_kid(r, (uint32_t)un, W5R_INDEX) >= 0) whole = 1;
    else {
        uint64_t *from, *len;
        if (spans(r, c, p, 1, &from, &len, err, errlen)) { free(b); return -1; }
        b->units = (uint32_t)un; b->from = *from; b->size = *len;
        free(from); free(len);
        uint8_t one = 0;
        if (r->jpeg && r->jpeg[i] && b->size) { if (blob_get(b, 0, 1, &one, err, errlen)) { free(b); return -1; } whole = one == 'J'; }       /* packed by an older Vcol: reading it whole says what is the matter */
        if (r->lepton && r->lepton[i] && b->size) { if (blob_get(b, 0, 1, &one, err, errlen)) { free(b); return -1; } whole = one == 0xCF; }     /* a Lepton file, perhaps: it is unpacked whole */
    }
    if (whole) {
        W5Val w;
        if (w5r_values(r, lc, at, 1, &w, err, errlen)) { free(b); return -1; }
        if (w.kind != W5V_BYTES) { w5v_free(&w); free(b); return edit_fail(err, errlen, "only texts, documents and files can be read in pieces"); }
        b->own = w.bytes; w.bytes = NULL; b->size = w.ends[0];
        w5v_free(&w);
    }
    if (size) *size = b->size;
    *out = b;
    return 0;
}
uint64_t w5blob_size(const W5Blob *b) { return b->size; }
void w5blob_seek(W5Blob *b, uint64_t at) { b->at = at < b->size ? at : b->size; }
int64_t w5blob_read(W5Blob *b, uint8_t *out, uint64_t cap, char *err, size_t errlen) {
    uint64_t done = 0;
    if (cap > (uint64_t)INT64_MAX) cap = INT64_MAX;
    if (cap > b->size - b->at) cap = b->size - b->at;
    while (done < cap) {
        uint64_t n = cap - done;
        if (b->own) memcpy(out + done, b->own + b->at, n);
        else if (b->at >= b->bat && b->at < b->bat + b->bn) {
            uint64_t have = b->bat + b->bn - b->at;
            if (n > have) n = have;
            memcpy(out + done, b->buf + (b->at - b->bat), n);
        } else if (n >= BLOB_AHEAD) { if (blob_get(b, b->at, n, out + done, err, errlen)) return -1; }
        else {
            uint64_t m = b->size - b->at < BLOB_AHEAD ? b->size - b->at : BLOB_AHEAD;
            if (!b->buf) b->buf = (uint8_t *)edit_xmalloc(m > BLOB_AHEAD ? m : BLOB_AHEAD);
            b->bn = 0;
            if (blob_get(b, b->at, m, b->buf, err, errlen)) return -1;
            b->bat = b->at; b->bn = m;
            continue;
        }
        done += n; b->at += n;
    }
    return (int64_t)done;
}

/* ---- writing in batches: rows are gathered until they make a segment of a good size */
typedef struct { W5In h; int vary, vary2, has_valid; box_Buf text, valid, data, ends, shapes, data2, shapes2, names, lends; W5Map labels; edit_Piece *part; uint32_t np, pcap; uint64_t bytes; W5Keep keep; } SwCol;   /* h: the settings; text: what h points to; part: trees, graphs and state machines as they came, copied, joined when they are written */
struct W5StreamWriter {
    char *path, *tmp, *key;                     /* tmp: a new table grows here and takes its name at the end */
    W5Write opts; W5StreamOpt o;
    SwCol *c; uint32_t nc; uint64_t rows;       /* waiting rows */
    box_Buf ids;                                /* their numbers (update), all numbers (delete) */
    uint64_t written; int started, failed, open;
    /* writing behind, for a new table only (nobody sees it before the end): a full batch is written while the caller gathers the next one */
    Later *later; struct W5StreamWriter *back;  /* back: a writer with the batch that is on its way; without one its c is spare */
    int back_rc; uint64_t back_rows; char why[400];
};
static void sw_drop(W5StreamWriter *sw) {
    if (sw->back) { sw_drop(sw->back); free(sw->back); sw->back = NULL; }      /* the batch on its way was waited for */
    for (uint32_t k = 0; k < sw->nc; k++) {
        SwCol *c = &sw->c[k];
        free(c->text.p); free(c->valid.p); free(c->data.p); free(c->ends.p); free(c->shapes.p); free(c->data2.p); free(c->shapes2.p); free(c->names.p); free(c->lends.p); free(c->part);
        w5b_keep_free(&c->keep); w5map_free(&c->labels);
    }
    free(sw->c); sw->c = NULL; sw->nc = 0; sw->rows = 0;
}
static void sw_empty(W5StreamWriter *sw) {
    for (uint32_t k = 0; k < sw->nc; k++) {
        SwCol *c = &sw->c[k];
        c->valid.n = c->data.n = c->ends.n = c->shapes.n = c->data2.n = c->shapes2.n = c->names.n = c->lends.n = 0;
        c->has_valid = 0; w5map_free(&c->labels); w5map_init(&c->labels);
        c->np = 0; c->bytes = 0; w5b_keep_free(&c->keep);
    }
    sw->rows = 0;
    if (sw->o.mode != W5SW_DELETE) sw->ids.n = 0;
}
W5StreamWriter *w5sw_open_opt(const char *path, const W5Write *opts, const W5StreamOpt *o, char *err, size_t errlen) {
    if (!path || !*path) { edit_fail(err, errlen, "empty path"); return NULL; }
    W5StreamOpt so = {0};
    if (o) so = *o;
    if (so.mode < W5SW_NEW || so.mode > W5SW_DELETE) { edit_fail(err, errlen, "unknown mode"); return NULL; }
    if (so.mode == W5SW_UPSERT && (!so.key || !*so.key)) { edit_fail(err, errlen, "an upsert needs the name of the key column"); return NULL; }
    V9Stat st;
    if (vcol_name_free(path, err, errlen)) return NULL;
    int there = path_stat(path, &st) == 0;
    if (!vt_is(path) && vr_is(path)) { edit_fail(err, errlen, "%s: this is a database file: name one of its tables", path); return NULL; }
    if (!there && (so.mode == W5SW_UPDATE || so.mode == W5SW_DELETE)) { edit_fail(err, errlen, "%s: %s", path, strerror(errno)); return NULL; }
    if (!there && so.mode == W5SW_APPEND) so.mode = W5SW_NEW;
    W5StreamWriter *sw = (W5StreamWriter *)edit_xcalloc(sizeof *sw);
    if (!so.batch_rows) so.batch_rows = 1ull << 20;
    if (!so.batch_bytes) so.batch_bytes = 64ull << 20;
    if (opts) sw->opts = *opts; else w5_write_defaults(&sw->opts);
    if (so.mode == W5SW_NEW && there && !vt_is(path) && in_place_of(path, &sw->opts, err, errlen)) { free(sw); return NULL; }
    if (so.key) sw->key = v9_strdup(so.key);
    sw->path = v9_strdup(path);
    so.key = sw->key; sw->o = so;
    if (so.mode == W5SW_NEW && !(sw->tmp = tmp_name(path, "stream"))) { edit_fail(err, errlen, "no random bytes"); w5sw_abort(sw); return NULL; }
    return sw;
}
W5StreamWriter *w5sw_open(const char *path, const W5Write *opts, char *err, size_t errlen) { return w5sw_open_opt(path, opts, NULL, err, errlen); }
static void sw_free(W5StreamWriter *sw) {
    if (sw->later && !later_end(sw->later)) sw->back = NULL;         /* 0: a child after fork, what the thread of the parent had is lost */
    sw->later = NULL;
    sw_drop(sw);
    if (sw->tmp) {
        char *l = (char *)edit_xmalloc(strlen(sw->tmp) + 8);
        sprintf(l, "%s.lock", sw->tmp);
        v9_unlink(l); free(l);
        v9_unlink(sw->tmp);
    }
    free(sw->tmp); free(sw->path); free(sw->key); free(sw->ids.p); free(sw);
}
void w5sw_abort(W5StreamWriter *sw) { if (sw) sw_free(sw); }

static int cmp_pair(const void *a, const void *b) {
    const uint64_t *x = (const uint64_t *)a, *y = (const uint64_t *)b;
    return x[0] != y[0] ? (x[0] < y[0] ? -1 : 1) : x[1] < y[1] ? -1 : x[1] > y[1];
}
/* writes rows out. Of rows with one number or one key only the last counts, as if every push had been a change of its own */
static int sw_emit(W5StreamWriter *sw, const W5In *in, uint32_t nc, const uint64_t *ids, char *err, size_t errlen) {
    uint64_t n = in[0].rows, m = 0;
    int rc = 0;
    if (sw->o.mode == W5SW_NEW && sw->started) rc = w5_append(sw->tmp, in, nc, &sw->opts, NULL, err, errlen);
    else if (sw->o.mode == W5SW_NEW) { rc = whole_new(sw->tmp, sw->path, in, nc, &sw->opts, err, errlen); if (!rc) VLOG_COUNT(VCOL_COUNT_ROWS_WRITTEN, n); }
    else if (sw->o.mode == W5SW_APPEND) rc = w5_append(sw->path, in, nc, &sw->opts, NULL, err, errlen);
    else {
        uint64_t *pick = (uint64_t *)edit_xmalloc(n * 8 + 8), *rows = (uint64_t *)edit_xmalloc(n * 8 + 8);
        if (sw->o.mode == W5SW_UPDATE) {
            uint64_t *p = (uint64_t *)edit_xmalloc(n * 16 + 16);
            for (uint64_t r = 0; r < n; r++) { p[2 * r] = ids[r]; p[2 * r + 1] = r; }
            qsort(p, n, 16, cmp_pair);
            for (uint64_t r = 0; r < n; r++) if (r + 1 == n || p[2 * r + 2] != p[2 * r]) { rows[m] = p[2 * r]; pick[m++] = p[2 * r + 1]; }
            free(p);
        } else {
            uint32_t k = 0, kl = (uint32_t)strlen(sw->key);
            while (k < nc && (in[k].name_len != kl || memcmp(in[k].name, sw->key, kl))) k++;
            if (k == nc) rc = edit_fail(err, errlen, "key column '%s' not found", sw->key);
            W5Map keys; w5map_init(&keys);
            W5Val like; memset(&like, 0, sizeof like);
            uint64_t at = n;
            for (uint64_t r = n; r-- > 0 && !rc; ) {
                uint8_t kb[24]; const uint8_t *kp; uint64_t len; int added = 1;
                int got = ups_key_in(&in[k], r, &like, kb, &kp, &len);
                if (got < 0) rc = edit_fail(err, errlen, "key column '%s': this type cannot be a key", sw->key);
                else if (got) (void)w5map_put(&keys, kp, len, &added);
                if (added && !rc) pick[--at] = r;
            }
            w5map_free(&keys);
            m = n - at;
            memmove(pick, pick + at, m * 8);
        }
        W5Keep keep = {0};
        W5In *c = (W5In *)edit_xmalloc(nc * sizeof *c);
        for (uint32_t k = 0; k < nc; k++) c[k] = in[k];
        int moved = m != n;
        for (uint64_t r = 0; r < m && !moved; r++) moved = pick[r] != r;
        for (uint32_t k = 0; k < nc && moved && !rc; k++) rc = in_pick(&in[k], pick, m, &c[k], &keep, err, errlen);
        if (!rc) rc = sw->o.mode == W5SW_UPDATE ? w5_update_rows(sw->path, rows, m, c, nc, &sw->opts, err, errlen) : w5_upsert(sw->path, sw->key, c, nc, &sw->opts, err, errlen);
        w5b_keep_free(&keep);
        free(c); free(pick); free(rows);
    }
    if (rc) { sw->failed = 1; return -1; }
    sw->started = 1; sw->written += n;
    return 0;
}
static uint64_t sw_bytes(const W5StreamWriter *sw) {
    uint64_t t = 0;
    for (uint32_t k = 0; k < sw->nc; k++) t += sw->c[k].data.n + sw->c[k].data2.n + sw->c[k].ends.n + sw->c[k].names.n + sw->c[k].bytes;
    return t;
}
static int sw_ready(W5StreamWriter *sw, char *err, size_t errlen) {
    if (!sw) return edit_fail(err, errlen, "invalid argument");
    if (sw->failed) return edit_fail(err, errlen, "an earlier step of this writer failed");
    if (sw->open) return edit_fail(err, errlen, "a row is still open: w5sw_end first");
    return 0;
}
/* kinds of which whole pieces are kept until they are written */
static int sw_parts(int kind) { return nested_kind(kind) || kind == W5I_ENUM; }
static int sw_write(W5StreamWriter *sw, char *err, size_t errlen) {
    static const uint8_t none[8];
    if (!sw->rows) return 0;
#define OR(x) ((x).p ? (x).p : none)
    W5In *in = (W5In *)edit_xcalloc(sw->nc * sizeof *in);
    int rc = 0;
    for (uint32_t k = 0; k < sw->nc && !rc; k++) {
        SwCol *c = &sw->c[k]; W5In *i = &in[k];
        if (sw_parts(c->h.kind)) { rc = join_in(c->part, c->np, i, &c->keep, err, errlen); i->name = c->h.name; i->name_len = c->h.name_len; continue; }
        *i = c->h; i->rows = sw->rows;
        if (c->has_valid) i->valid = c->valid.p;
        i->values = i->bytes = OR(c->data); i->codes = (const uint32_t *)(const void *)OR(c->data); i->ends = (const uint64_t *)(const void *)OR(c->ends);
        i->arr.data = OR(c->data); i->audio.data = OR(c->data2);
        if (c->vary) i->arr.shapes = (const uint32_t *)(const void *)OR(c->shapes);
        if (c->vary2) i->audio.shapes = (const uint32_t *)(const void *)OR(c->shapes2);
        if (i->kind == W5I_LABELS) { i->lbytes = OR(c->names); i->lends = (const uint64_t *)(const void *)OR(c->lends); i->nlevels = (uint32_t)(c->lends.n / 8); }
    }
#undef OR
    if (rc) sw->failed = 1; else rc = sw_emit(sw, in, sw->nc, (const uint64_t *)(const void *)sw->ids.p, err, errlen);
    free(in);
    sw_empty(sw);
    return rc;
}
static void sw_head(SwCol *c, const W5In *b);
static void sw_behind(void *p) { W5StreamWriter *sw = (W5StreamWriter *)p; sw->why[0] = 0; sw->back_rc = sw_write(sw, sw->why, sizeof sw->why); }
/* waits for the batch that is on its way */
static int sw_wait(W5StreamWriter *sw, char *err, size_t errlen) {
    if (!sw->later) return 0;
    W5StreamWriter *b = sw->back;
    const int here = later_end(sw->later);
    sw->later = NULL; sw->back_rows = 0;
    if (!here) { sw->back = NULL; sw->failed = 1; return edit_fail(err, errlen, "this process is a child of the one that was writing"); }
    sw->started = b->started; sw->written = b->written;
    if (b->back_rc) { sw->failed = 1; return edit_fail(err, errlen, "%s", b->why); }
    return 0;
}
#define BEHIND_LEAST (1u << 20)                                      /* bytes of a batch: a smaller one is written here and now */
static int sw_out(W5StreamWriter *sw, char *err, size_t errlen) {
    if (sw_wait(sw, err, errlen)) return -1;
    const int threads = threads_for(sw->opts.threads);
    if (sw->o.mode != W5SW_NEW || threads < 2 || w5_sink || !sw->rows || sw_bytes(sw) < BEHIND_LEAST) return sw_write(sw, err, errlen);
    W5StreamWriter *b = sw->back;
    if (!b) {
        b = sw->back = (W5StreamWriter *)edit_xcalloc(sizeof *b);
        b->c = (SwCol *)edit_xcalloc(sw->nc * sizeof *b->c); b->nc = sw->nc;
        for (uint32_t k = 0; k < sw->nc; k++) { sw_head(&b->c[k], &sw->c[k].h); b->c[k].vary = sw->c[k].vary; b->c[k].vary2 = sw->c[k].vary2; }
    }
    SwCol *mine = b->c;                                              /* the rows change hands, not their bytes */
    b->path = sw->path; b->tmp = sw->tmp; b->key = sw->key; b->opts = sw->opts; b->o = sw->o; b->started = sw->started; b->written = sw->written; b->failed = 0;
    b->c = sw->c; b->rows = sw->back_rows = sw->rows;
    sw->c = mine; sw->rows = 0;
    sw->later = later_begin(threads, sw_behind, b);
    return 0;
}
/* the caller waits for it anyway: it is written on its own thread, which may be told how far it is (vcol_progress) */
int w5sw_flush(W5StreamWriter *sw, char *err, size_t errlen) { return sw_ready(sw, err, errlen) || sw_wait(sw, err, errlen) ? -1 : sw_write(sw, err, errlen); }

static int same_bytes(const void *a, uint64_t an, const void *b, uint64_t bn) { return an == bn && (!an || !memcmp(a, b, an)); }
static int same_arr(const W5Arr *a, const W5Arr *b, int vary) {
    return a->code == b->code && a->ek == b->ek && a->ew == b->ew && a->ndim == b->ndim && vary == (b->shapes != NULL) && a->lossy == b->lossy && a->max_rmse == b->max_rmse
        && a->has_similarity == b->has_similarity && a->similarity == b->similarity && (vary || same_bytes(a->shape, a->shape ? 4ull * a->ndim : 0, b->shape, b->shape ? 4ull * b->ndim : 0));
}
/* 0: another type, 1: other settings (a segment of its own), 2: the rows go together */
static int sw_same(const SwCol *c, const W5In *b) {
    const W5In *a = &c->h;
    if (a->kind != b->kind || !same_bytes(a->name, a->name_len, b->name, b->name_len)) return 0;
    if ((a->kind == W5I_NUMBERS && (a->nk != b->nk || a->nw != b->nw)) || (a->kind == W5I_BYTES && a->nw != b->nw)) return 0;
    if ((a->kind == W5I_DATETIME && a->unit != b->unit) || (a->kind == W5I_DECIMAL && a->places != b->places) || (a->kind == W5I_LABELS && a->ordered != b->ordered)) return 0;
    if (nested_kind(a->kind)) return !c->np || nested_like(c->part[0].c, b) ? 2 : 1;
    if (a->kind == W5I_ENUM) { const W5In *f = c->np ? c->part[0].c : NULL; return !f || !enums_clash(f->lbytes, f->lends, f->numbers, f->nlevels, b->lbytes, b->lends, b->numbers, b->nlevels) ? 2 : 1; }
    if (a->kind == W5I_LABELS && a->ordered && c->lends.n) {          /* their order means something: only the same list can go on */
        if (c->lends.n != 8ull * b->nlevels || memcmp(c->lends.p, b->lends, c->lends.n) || !same_bytes(c->names.p, c->names.n, b->lbytes, b->nlevels ? b->lends[b->nlevels - 1] : 0)) return 1;
    }
    return a->yaml == b->yaml && a->mode == b->mode && a->lossless_yaml == b->lossless_yaml && a->has_fps == b->has_fps && a->has_rate == b->has_rate && a->fps == b->fps && a->sample_rate == b->sample_rate
        && same_bytes(a->key, a->key_len, b->key, b->key_len) && same_bytes(a->types, a->types_len, b->types, b->types_len) && same_arr(&a->arr, &b->arr, c->vary) && same_arr(&a->audio, &b->audio, c->vary2) ? 2 : 1;
}
static void sw_head(SwCol *c, const W5In *b) {
    memset(c, 0, sizeof *c);
    c->h = *b;
    w5map_init(&c->labels);
    uint64_t s1 = b->arr.shape ? 4ull * b->arr.ndim : 0, s2 = b->audio.shape ? 4ull * b->audio.ndim : 0;
    uint8_t *t = c->text.p = (uint8_t *)edit_xmalloc(s1 + s2 + b->name_len + b->key_len + b->types_len + 8);
#define PUT(field, n) do { if (n) memcpy(t, c->h.field, (size_t)(n)); if (c->h.field) c->h.field = (const void *)t; t += (n); } while (0)
    PUT(arr.shape, s1); PUT(audio.shape, s2); PUT(name, b->name_len); PUT(key, b->key_len); PUT(types, b->types_len);
#undef PUT
    c->h.valid = NULL; c->h.values = NULL; c->h.bytes = NULL; c->h.ends = NULL; c->h.codes = NULL; c->h.lbytes = NULL; c->h.lends = NULL; c->h.nlevels = 0;
    c->h.field = NULL; c->h.states = NULL; c->h.numbers = NULL; c->h.sname = NULL; c->h.sname_len = 0;
    c->h.tree = NULL; c->h.graph = NULL; c->h.machine = NULL; c->h.code = NULL;
    c->vary = b->arr.shapes != NULL; c->vary2 = b->audio.shapes != NULL;
    c->h.arr.data = c->h.audio.data = NULL; c->h.arr.shapes = c->h.audio.shapes = NULL;
}
static void sw_arr(const W5Arr *a, uint64_t n, const uint8_t *valid, box_Buf *data, box_Buf *shapes) {
    uint64_t one = 1, items = 0;
    for (uint32_t j = 0; j < a->ndim && !a->shapes; j++) one *= a->shape[j];
    if (!a->shapes) items = one * n;
    else {
        for (uint64_t r = 0; r < n; r++) if (!valid || valid[r]) { uint64_t m = 1; for (uint32_t j = 0; j < a->ndim; j++) m *= a->shapes[r * a->ndim + j]; items += m; }
        box_put(shapes, a->shapes, n * a->ndim * 4);
    }
    box_put(data, a->data, items * (uint64_t)a->ew);
}
static int sw_rows(SwCol *c, const W5In *b, uint64_t have, char *err, size_t errlen) {
    uint64_t n = b->rows;
    if (sw_parts(b->kind)) {
        W5In *own = (W5In *)kalloc(&c->keep, sizeof *own);
        if (w5b_copy(b, own, &c->keep, err, errlen)) return -1;
        if (c->np == c->pcap) { c->pcap = c->pcap * 2 + 8; c->part = (edit_Piece *)nj_grow(c->part, c->pcap * sizeof *c->part); }
        c->part[c->np++] = (edit_Piece){own, 0, n};
        c->bytes += in_bytes(own);
        return 0;
    }
    if (b->valid || c->has_valid) {
        if (c->valid.n < have) { uint64_t m = have - c->valid.n; memset(box_room(&c->valid, m), 1, m); }
        if (b->valid) box_put(&c->valid, b->valid, n); else memset(box_room(&c->valid, n), 1, n);
        c->has_valid = 1;
    }
    switch (b->kind) {
    case W5I_BYTES: if (!b->nw) goto by_ends;      /* else as numbers */
        __attribute__((fallthrough));
    case W5I_NUMBERS: box_put(&c->data, b->values, n * (uint64_t)b->nw); break;
    case W5I_DATETIME: case W5I_DECIMAL: box_put(&c->data, b->values, n * 8); break;
    case W5I_CHAR: box_put(&c->data, b->codes, n * 4); break;
    case W5I_LABELS: {
        uint32_t *map = (uint32_t *)edit_xmalloc(b->nlevels * 4ull + 4);
        for (uint32_t k = 0; k < b->nlevels; k++) {
            uint64_t a = k ? b->lends[k - 1] : 0, l = b->lends[k] - a; int added = 0;
            map[k] = (uint32_t)w5map_put(&c->labels, b->lbytes + a, l, &added);
            if (added) { box_put(&c->names, b->lbytes + a, l); uint64_t e = c->names.n; box_put(&c->lends, &e, 8); }
        }
        uint32_t *x = (uint32_t *)box_room(&c->data, n * 4);         /* a code without a name is refused when the rows are written, as in w5_write */
        for (uint64_t r = 0; r < n; r++) x[r] = b->valid && !b->valid[r] ? 0 : b->codes[r] < b->nlevels ? map[b->codes[r]] : UINT32_MAX;
        free(map);
        break;
    }
    case W5I_ARRAY: sw_arr(&b->arr, n, b->valid, &c->data, &c->shapes); break;
    case W5I_CLIPS: sw_arr(&b->arr, n, b->valid, &c->data, &c->shapes); sw_arr(&b->audio, n, b->valid, &c->data2, &c->shapes2); break;
    default: by_ends: {
        box_rows(&c->ends, b->ends, n, c->data.n);
        box_put(&c->data, b->bytes, n ? b->ends[n - 1] : 0);
    }
    }
    return 0;
}
static int sw_full(const W5StreamWriter *sw) { return sw->rows >= sw->o.batch_rows || sw_bytes(sw) >= sw->o.batch_bytes; }
static uint64_t sw_size(const W5In *b) { return nested_kind(b->kind) ? nested_bytes(b) : b->kind == W5I_NUMBERS || (b->kind == W5I_BYTES && b->nw) ? b->rows * (uint64_t)b->nw : b->ends && b->rows ? b->ends[b->rows - 1] : 0; }
static int sw_push(W5StreamWriter *sw, const uint64_t *ids, uint64_t nids, const W5In *in, uint32_t nc, int hold, char *err, size_t errlen) {
    if (sw_ready(sw, err, errlen)) return -1;
    if (sw->o.mode == W5SW_DELETE) {
        if (in || nc || (!ids && nids)) return edit_fail(err, errlen, "a delete takes row numbers and no columns");
        box_put(&sw->ids, ids, nids * 8);
        return 0;
    }
    if (!in || !nc) return edit_fail(err, errlen, "no columns");
    uint64_t n = in[0].rows;
    if ((sw->o.mode == W5SW_UPDATE) != (ids != NULL) && n) return edit_fail(err, errlen, ids ? "row numbers are for an update or a delete" : "an update needs the numbers of the rows");
    if (ids && nids != n) return edit_fail(err, errlen, "as many row numbers as rows are needed");
    for (uint32_t k = 1; k < nc; k++) if (in[k].rows != n) return edit_fail(err, errlen, "all columns must have the same number of rows");
    if (!n) return 0;
    int same = sw->nc == nc ? 2 : 0;
    for (uint32_t k = 0; k < nc && same; k++) {
        int x = sw_same(&sw->c[k], &in[k]);
        if (!x && sw->o.mode != W5SW_UPDATE) return edit_fail(err, errlen, "column '%.*s': the name or type is not that of the rows before", (int)in[k].name_len, (const char *)in[k].name);
        if (x < same) same = x;
    }
    if (!same && sw->nc && sw->o.mode != W5SW_UPDATE) return edit_fail(err, errlen, "%u columns, the rows before had %u", nc, sw->nc);
    if (same < 2) {
        if (sw_wait(sw, err, errlen) || sw_write(sw, err, errlen)) return -1;
        sw_drop(sw);
        sw->c = (SwCol *)edit_xcalloc(nc * sizeof *sw->c); sw->nc = nc;
        for (uint32_t k = 0; k < nc; k++) sw_head(&sw->c[k], &in[k]);
    }
    uint64_t bytes = 0;
    for (uint32_t k = 0; k < nc; k++) bytes += sw_size(&in[k]);
    if (!sw->rows && !hold && (n >= sw->o.batch_rows || bytes >= sw->o.batch_bytes)) return sw_wait(sw, err, errlen) ? -1 : sw_emit(sw, in, nc, ids, err, errlen);      /* large enough as it is: no copy */
    for (uint32_t k = 0; k < nc; k++) if (sw_rows(&sw->c[k], &in[k], sw->rows, err, errlen)) { sw->failed = 1; return -1; }
    if (ids) box_put(&sw->ids, ids, n * 8);
    sw->rows += n;
    return !hold && sw_full(sw) ? sw_out(sw, err, errlen) : 0;
}
int w5sw_push(W5StreamWriter *sw, const W5In *batch, uint32_t ncols, char *err, size_t errlen) { return sw_push(sw, NULL, 0, batch, ncols, 0, err, errlen); }
int w5sw_push_rows(W5StreamWriter *sw, const uint64_t *rows, uint64_t n, const W5In *batch, uint32_t ncols, char *err, size_t errlen) { return sw_push(sw, rows, n, batch, ncols, 0, err, errlen); }
/* a row whose long values come in pieces */
int w5sw_begin(W5StreamWriter *sw, const uint64_t *row, const W5In *in, uint32_t ncols, char *err, size_t errlen) {
    if (sw && sw->o.mode == W5SW_DELETE) return edit_fail(err, errlen, "a delete has no values");
    if (in && ncols && in[0].rows != 1) return edit_fail(err, errlen, "one row at a time");
    if (sw_push(sw, row, row != NULL, in, ncols, 1, err, errlen)) return -1;
    sw->open = 1;
    return 0;
}
int w5sw_more(W5StreamWriter *sw, uint32_t col, const uint8_t *p, uint64_t n, char *err, size_t errlen) {
    if (!sw || !sw->open) return edit_fail(err, errlen, "no row is open: w5sw_begin first");
    if (col >= sw->nc) return edit_fail(err, errlen, "no such column");
    SwCol *c = &sw->c[col];
    if (c->ends.n != 8 * sw->rows) return edit_fail(err, errlen, "only texts, documents and files can be written in pieces");
    box_put(&c->data, p, n);
    memcpy(c->ends.p + c->ends.n - 8, &c->data.n, 8);
    if (c->has_valid) c->valid.p[c->valid.n - 1] = 1;
    return 0;
}
int w5sw_end(W5StreamWriter *sw, char *err, size_t errlen) {
    if (!sw || !sw->open) return edit_fail(err, errlen, "no row is open: w5sw_begin first");
    sw->open = 0;
    return sw_full(sw) ? sw_out(sw, err, errlen) : 0;
}
int w5sw_push_scan(W5StreamWriter *sw, W5Scan *sc, char *err, size_t errlen) {
    if (sw_ready(sw, err, errlen) || !sc) return -1;
    W5Val *v = (W5Val *)edit_xcalloc((sc->nc + 1) * sizeof *v);
    W5In *in = (W5In *)edit_xcalloc((sc->nc + 1) * sizeof *in);
    int more; uint64_t n;
    while ((more = w5scan_next(sc, v, &n, err, errlen)) == 1) {
        W5Keep keep = {0};
        uint64_t *ids = (uint64_t *)edit_xmalloc(n * 8 + 8);
        w5scan_rows(sc, ids);
        int rc = 0;
        for (uint32_t k = 0; k < sc->nc; k++) {
            uint32_t lc, real = sc->cols[k]; W5R *r = w5set_home(sc->s, sc->cols[k], &lc);
            const SubCol *u = sub_of(sc->s, &real);
            if (!rc && u) {                                          /* place.x: a column of that name */
                const int i = struct_sub(r, r->named[lc], u->path, u->plen);
                if (i < 0 || nested_type(u->dtype)) rc = edit_fail(err, errlen, "'%.*s' cannot be copied by itself: take the whole struct", (int)u->nl, (const char *)u->name);
                else if (!(rc = val_in_at(r, (uint32_t)i, &v[k], &in[k], &keep, err, errlen))) { in[k].name = u->name; in[k].name_len = u->nl; }
            } else if (!rc && nested_type(w5r_dtype(r, lc))) rc = native_in(sc->s, sc->cols[k], ids, n, &in[k], &keep, err, errlen);
            else if (!rc) rc = val_in(r, lc, &v[k], &in[k], &keep, err, errlen) || yaml_in(sc->s, sc->cols[k], ids, n, &in[k], &keep, err, errlen);
            w5v_free(&v[k]);
        }
        if (!rc) rc = sw_push(sw, sw->o.mode == W5SW_UPDATE ? ids : NULL, sw->o.mode == W5SW_UPDATE ? n : 0, in, sc->nc, 0, err, errlen);
        w5b_keep_free(&keep); free(ids);
        if (rc) { more = -1; break; }
    }
    free(v); free(in);
    return more;
}
uint64_t w5sw_rows(const W5StreamWriter *sw, uint64_t *waiting) { if (waiting) *waiting = sw->rows; return sw->written + sw->back_rows + sw->rows; }
int w5sw_finish(W5StreamWriter *sw, uint64_t *total_rows, char *err, size_t errlen) {
    if (total_rows) *total_rows = 0;
    if (!sw) return edit_fail(err, errlen, "invalid argument");
    int rc = w5sw_flush(sw, err, errlen);
    if (!rc && sw->o.mode == W5SW_DELETE && sw->ids.n) {
        uint64_t *x = (uint64_t *)(void *)sw->ids.p, n = sw->ids.n / 8, m = 0;
        qsort(x, n, 8, cmp_u64s);
        for (uint64_t r = 0; r < n; r++) if (!m || x[m - 1] != x[r]) x[m++] = x[r];
        rc = w5_delete_rows(sw->path, x, m, &sw->opts, err, errlen);
        sw->written = m;
    }
    if (!rc && sw->tmp && sw->started && vt_is(sw->path)) rc = vt_adopt(sw->path, sw->tmp, err, errlen);
    else if (!rc && sw->tmp && sw->started && may_go(sw->path, VCOL_MAY_WRITE | VCOL_MAY_APPEND | VCOL_MAY_DELETE, err, errlen)) rc = -1;
    else if (!rc && sw->tmp && sw->started && v9_rename_replace(sw->tmp, sw->path)) rc = edit_fail(err, errlen, "%s: %s", sw->path, strerror(errno));
    if (!rc && total_rows) *total_rows = sw->written;
    sw_free(sw);
    return rc;
}

/* ---- Phase 4: Zero-copy Arrow C Data Interface */

/* every array owns its buffers, so that a consumer may take one column and release the rest */
typedef struct { void *mem[3]; const void *buf[3]; } AwHold;
static void aw_schema_release(struct ArrowSchema *c) {
    for (int64_t i = 0; i < c->n_children; i++) { if (c->children[i]->release) c->children[i]->release(c->children[i]); free(c->children[i]); }
    if (c->dictionary) { if (c->dictionary->release) c->dictionary->release(c->dictionary); free(c->dictionary); }
    free(c->children); free((void *)c->name); free((void *)c->format); free((void *)(uintptr_t)c->metadata);
    c->release = NULL;
}
static void aw_array_release(struct ArrowArray *c) {
    for (int64_t i = 0; i < c->n_children; i++) { if (c->children[i]->release) c->children[i]->release(c->children[i]); free(c->children[i]); }
    if (c->dictionary) { if (c->dictionary->release) c->dictionary->release(c->dictionary); free(c->dictionary); }
    AwHold *h = (AwHold *)c->private_data;
    if (h) for (int k = 0; k < 3; k++) free(h->mem[k]);
    free(h); free(c->children);
    c->release = NULL;
}
/* the buffers b0 (validity), b1, b2 now belong to the array */
static void aw_node(struct ArrowSchema *sc, struct ArrowArray *ar, const char *fmt, const uint8_t *name, uint64_t nl, uint64_t rows, uint64_t nulls, int nbuf, void *b0, void *b1, void *b2, uint32_t kids) {
    memset(sc, 0, sizeof *sc); memset(ar, 0, sizeof *ar);
    char *nm = (char *)edit_xmalloc(nl + 1);
    if (nl) memcpy(nm, name, nl);
    nm[nl] = 0;
    sc->format = v9_strdup(fmt); sc->name = nm; sc->flags = ARROW_FLAG_NULLABLE; sc->n_children = kids; sc->release = aw_schema_release;
    AwHold *h = (AwHold *)edit_xcalloc(sizeof *h);
    h->mem[0] = b0; h->mem[1] = b1; h->mem[2] = b2;
    for (int k = 0; k < 3; k++) h->buf[k] = h->mem[k];
    ar->length = (int64_t)rows; ar->null_count = (int64_t)nulls; ar->n_buffers = nbuf; ar->buffers = h->buf; ar->private_data = h; ar->n_children = kids; ar->release = aw_array_release;
    if (!kids) return;
    sc->children = (struct ArrowSchema **)edit_xcalloc(kids * sizeof *sc->children); ar->children = (struct ArrowArray **)edit_xcalloc(kids * sizeof *ar->children);
    for (uint32_t k = 0; k < kids; k++) { sc->children[k] = (struct ArrowSchema *)edit_xcalloc(sizeof **sc->children); ar->children[k] = (struct ArrowArray *)edit_xcalloc(sizeof **ar->children); }
}
/* one byte a row -> one bit a row; NULL when all are 1 and `all` is 0 */
static uint8_t *aw_bits(const uint8_t *v, uint64_t n, int all, uint64_t *zeros) {
    uint64_t z = 0;
    for (uint64_t r = 0; r < n; r++) z += !v[r];
    if (zeros) *zeros = z;
    if (!z && !all) return NULL;
    uint8_t *b = (uint8_t *)edit_xcalloc(n / 8 + 8);
    for (uint64_t r = 0; r < n; r++) if (v[r]) b[r >> 3] |= (uint8_t)(1u << (r & 7));
    return b;
}
static uint64_t *aw_offsets(const uint64_t *ends, uint64_t n) { uint64_t *o = (uint64_t *)edit_xmalloc((n + 1) * 8); o[0] = 0; if (n) memcpy(o + 1, ends, n * 8); return o; }
#define AW_TAKE(p) ({ void *t_ = (p); (p) = NULL; t_; })
static const char *aw_number(char k, int w) {
    if (k == 'i') return w == 1 ? "c" : w == 2 ? "s" : w == 4 ? "i" : "l";
    if (k == 'u') return w == 1 ? "C" : w == 2 ? "S" : w == 4 ? "I" : "L";
    return w == 2 ? "e" : w == 4 ? "f" : "g";
}
static void aw_meta_add(struct ArrowSchema *sc, const char *key, const void *v, uint64_t n);      /* table/arrow.c */
static void enum_note(const uint8_t *lb, const uint64_t *le, uint32_t n, const uint8_t *states, const int64_t *numbers, WJBuf *o);
/* rows of n bytes -> w:n, else Z: from the ends of v */
static int64_t aw_width(const W5Val *v) { int64_t w = v->rows ? (int64_t)v->ends[0] : 0; for (uint64_t r = 1; r < v->rows; r++) if ((int64_t)(v->ends[r] - v->ends[r - 1]) != w) return 0; return w; }
/* a column as an Arrow array; takes what it can from v */
static int aw_column(W5Val *v, const uint8_t *nm, uint64_t nl, struct ArrowSchema *sc, struct ArrowArray *ar, char *err, size_t errlen) {
    uint64_t n = v->rows, nulls = 0;
    uint8_t *bm = v->valid ? aw_bits(v->valid, n, 0, &nulls) : NULL;
    char f[48];
    switch (v->kind) {
    case W5V_NUMBERS:
        if (v->k == 'b') aw_node(sc, ar, "b", nm, nl, n, nulls, 2, bm, aw_bits(v->data, n, 1, NULL), NULL, 0);
        else aw_node(sc, ar, aw_number(v->k, v->w), nm, nl, n, nulls, 2, bm, AW_TAKE(v->data), NULL, 0);
        return 0;
    case W5V_DATETIME: {                                             /* Arrow counts seconds, ms, us or ns: longer units become seconds */
        static const int64_t sec[] = {0, 0, 604800, 86400, 3600, 60, 1};
        int64_t *t = (int64_t *)v->data;
        uint8_t *ok = (uint8_t *)edit_xmalloc(n + 1);
        for (uint64_t r = 0; r < n; r++) {
            ok[r] = t[r] != INT64_MIN;
            if (!ok[r]) { t[r] = 0; continue; }
            if (v->unit >= 6) continue;
            int64_t x = t[r], by = sec[v->unit];
            if (v->unit < 2) { int64_t mo = v->unit ? x : 0, y = v->unit ? (mo >= 0 ? mo / 12 : -((11 - mo) / 12)) : x; if (y > 1000000 || y < -1000000) { free(ok); free(bm); return edit_fail(err, errlen, "a date too far away for Arrow"); } x = days_from_civil(1970 + y, v->unit ? (unsigned)(mo - y * 12) + 1 : 1, 1); by = 86400; }
            if (x > INT64_MAX / by || x < INT64_MIN / by) { free(ok); free(bm); return edit_fail(err, errlen, "a date too far away for Arrow"); }
            t[r] = x * by;
        }
        free(bm);
        bm = aw_bits(ok, n, 0, &nulls);
        free(ok);
        aw_node(sc, ar, v->unit <= 6 ? "tss:" : v->unit == 7 ? "tsm:" : v->unit == 8 ? "tsu:" : "tsn:", nm, nl, n, nulls, 2, bm, AW_TAKE(v->data), NULL, 0);
        return 0;
    }
    case W5V_DECIMAL: {
        int64_t *d = (int64_t *)edit_xmalloc(n * 16 + 16);
        for (uint64_t r = 0; r < n; r++) { memcpy(&d[2 * r], v->data + 8 * r, 8); d[2 * r + 1] = d[2 * r] < 0 ? -1 : 0; }
        snprintf(f, sizeof f, "d:%d,%d", v->places > 19 ? 38 : 19, v->places);
        aw_node(sc, ar, f, nm, nl, n, nulls, 2, bm, d, NULL, 0);
        return 0;
    }
    case W5V_CHAR: aw_node(sc, ar, "I", nm, nl, n, nulls, 2, bm, AW_TAKE(v->data), NULL, 0); return 0;
    case W5V_LABELS: {
        aw_node(sc, ar, "I", nm, nl, n, nulls, 2, bm, AW_TAKE(v->data), NULL, 0);
        if (v->dtype == 0xE9 || (v->dtype == W5T_ENUM && !v->numbers)) sc->flags |= 1;                        /* the order of the names means something */
        uint64_t total = v->nlevels ? v->lends[v->nlevels - 1] : 0;
        uint8_t *names = (uint8_t *)edit_xmalloc(total + 1);
        if (total) memcpy(names, v->lbytes, total);
        sc->dictionary = (struct ArrowSchema *)edit_xcalloc(sizeof *sc); ar->dictionary = (struct ArrowArray *)edit_xcalloc(sizeof *ar);
        aw_node(sc->dictionary, ar->dictionary, "U", NULL, 0, v->nlevels, 0, 3, NULL, aw_offsets(v->lends, v->nlevels), names, 0);
        if (v->dtype == W5T_ENUM) { WJBuf t = {0}; enum_note(v->lbytes, v->lends, v->nlevels, v->states, v->numbers, &t); aw_meta_add(sc, "vcol", t.p, t.n); free(t.p); }
        return 0;
    }
    case W5V_BYTES:
        if (v->dtype == W5T_BYTE && aw_width(v) > 0) {               /* every row has as many, nulls too */
            snprintf(f, sizeof f, "w:%lld", (long long)aw_width(v));
            aw_node(sc, ar, f, nm, nl, n, nulls, 2, bm, AW_TAKE(v->bytes), NULL, 0);
            return 0;
        }
        aw_node(sc, ar, (v->dtype >= 0xE1 && v->dtype <= 0xE3) || v->dtype == W5T_BYTE || v->dtype == W5T_BYTES || v->dtype == W5T_VCOL ? "Z" : "U", nm, nl, n, nulls, 3, bm, aw_offsets(v->ends, n), AW_TAKE(v->bytes), 0); return 0;
    case W5V_ARRAY: {
        uint64_t *st = varr_starts(v), items = st[n];
        if (v->fixed) {
            uint64_t one = 1;
            for (uint32_t j = 0; j < v->ndim; j++) one *= v->shape[j];
            if (one > INT32_MAX) { free(st); free(bm); return edit_fail(err, errlen, "arrays too large for Arrow"); }
            snprintf(f, sizeof f, "+w:%llu", (unsigned long long)one);
            free(st);
            aw_node(sc, ar, f, nm, nl, n, nulls, 1, bm, NULL, NULL, 1);
        } else aw_node(sc, ar, "+L", nm, nl, n, nulls, 2, bm, st, NULL, 1);
        aw_node(sc->children[0], ar->children[0], aw_number(v->k, v->w), (const uint8_t *)"item", 4, items, 0, 2, NULL, AW_TAKE(v->data), NULL, 0);
        return 0;
    }
    case W5V_CLIPS:
        aw_node(sc, ar, "+s", nm, nl, n, nulls, 1, bm, NULL, NULL, 2);
        return aw_column(v->video, (const uint8_t *)"video", 5, sc->children[0], ar->children[0], err, errlen) || aw_column(v->audio, (const uint8_t *)"audio", 5, sc->children[1], ar->children[1], err, errlen) ? -1 : 0;
    }
    free(bm);
    return edit_fail(err, errlen, "Arrow has no form for this column");
}

/* ---- documents as typed columns: one for every path. A path through a list ("orders[].sku") gives a list with the values of all items, null where an item has none */
enum { DL_NULL, DL_BOOL, DL_INT, DL_FLOAT, DL_STR, DL_JSON };
typedef struct { WJBuf path; int list; uint32_t mask; uint8_t *tag, *here; uint64_t *val, *end; uint64_t n, cap; WJBuf text; } DLeaf;      /* val: the number, or where its text ends; here, end: of every row (lists) */
typedef struct { uint8_t *name; uint64_t nl; uint32_t *kid, nkid; int64_t arr, leaf; int listed; } DNode;
typedef struct { uint8_t op; uint32_t leaf, col, reg; uint8_t tag; uint64_t val; uint8_t *text; } DOp;       /* DO_ below */
enum { DO_CONST, DO_HOLE, DO_HERE, DO_COUNT, DO_MANY, DO_NULLS };
typedef struct { DOp *op; uint32_t n, cap; } DProg;
typedef struct { DNode *t; uint32_t nt; DLeaf *leaf; uint32_t nleaf; } DTree;
static uint32_t dt_node(DTree *t) { t->t = (DNode *)realloc(t->t, (t->nt + 1) * sizeof *t->t); if (!t->t) abort(); memset(&t->t[t->nt], 0, sizeof *t->t); t->t[t->nt].arr = t->t[t->nt].leaf = -1; return t->nt++; }
static uint32_t dt_kid(DTree *t, uint32_t at, const uint8_t *nm, uint64_t nl) {
    for (uint32_t k = 0; k < t->t[at].nkid; k++) { const DNode *c = &t->t[t->t[at].kid[k]]; if (c->nl == nl && !memcmp(c->name, nm, nl)) return t->t[at].kid[k]; }
    uint32_t c = dt_node(t);
    t->t[c].name = (uint8_t *)edit_xmalloc(nl + 1); if (nl) memcpy(t->t[c].name, nm, nl);
    t->t[c].nl = nl; t->t[c].listed = t->t[at].listed;
    t->t[at].kid = (uint32_t *)realloc(t->t[at].kid, (t->t[at].nkid + 1) * 4); if (!t->t[at].kid) abort();
    t->t[at].kid[t->t[at].nkid++] = c;
    return c;
}
static uint32_t dt_arr(DTree *t, uint32_t at) { if (t->t[at].arr < 0) { uint32_t c = dt_node(t); t->t[c].listed = 1; t->t[at].arr = c; } return (uint32_t)t->t[at].arr; }
static void dt_leaf(DTree *t, uint32_t at) { if (t->t[at].leaf < 0) t->t[at].leaf = 0; }
/* the values a skeleton leaves open stand in its text as strings: `mark`, a kind and a number */
typedef struct { const uint8_t *mark; const rd2_Pieces *pc; const rd2_Path *paths; } DHoles;
static const Hole *dt_hole(const WJDoc *d, uint64_t x, const DHoles *h) {
    if (!h || d->node[x].t != WJ_STR || d->node[x].v.s.b <= 16 || memcmp(d->text + d->node[x].v.s.a, h->mark, 16)) return NULL;
    char t[16] = ""; uint64_t n = d->node[x].v.s.b - 16;
    memcpy(t, d->text + d->node[x].v.s.a + 16, n > 15 ? 15 : n);
    uint32_t k = (uint32_t)strtoul(t, NULL, 10);
    return k < h->pc->n ? &h->pc->holes[k] : NULL;
}
static const uint8_t *dt_field(const rd2_Path *p, uint32_t *n) { uint32_t k = p->plen; while (k > 0 && p->path[k - 1] != '.') k--; *n = p->plen - k; return p->path + k; }
/* first pass: which places there are */
static void dt_see(DTree *t, uint32_t at, const WJDoc *d, uint64_t x, const DHoles *h) {
    const Hole *o = dt_hole(d, x, h);
    if (o && o->kind == 2) { dt_leaf(t, dt_arr(t, at)); return; }
    if (o && o->kind == 4) { uint32_t a = dt_arr(t, at); for (uint32_t f = 0; f < o->nfields; f++) { uint32_t n; const uint8_t *nm = dt_field(&h->paths[o->fields[f]], &n); dt_leaf(t, dt_kid(t, a, nm, n)); } return; }
    if (d->node[x].t == WJ_ARR) { uint32_t a = dt_arr(t, at); uint64_t c = x + 1; for (uint32_t k = 0; k < d->node[x].n; k++, c = wj_next(d, c)) dt_see(t, a, d, c, h); return; }
    if (d->node[x].t == WJ_OBJ && d->node[x].n) {
        uint64_t *k, *v; uint32_t n = wj_items(d, x, &k, &v);
        for (uint32_t j = 0; j < n; j++) dt_see(t, dt_kid(t, at, d->text + d->node[k[j]].v.s.a, d->node[k[j]].v.s.b), d, v[j], h);
        free(k); free(v);
        return;
    }
    dt_leaf(t, at);
}
static int dt_any(const DTree *t, uint32_t at) { const DNode *n = &t->t[at]; if (n->leaf >= 0 || n->nkid) return 1; return n->arr >= 0 && dt_any(t, (uint32_t)n->arr); }
static void dt_name(DTree *t, uint32_t at, const WJBuf *path) {      /* the leaves, in document order */
    if (t->t[at].arr >= 0 && !dt_any(t, (uint32_t)t->t[at].arr)) t->t[t->t[at].arr].leaf = 0;      /* only empty lists there */
    if (t->t[at].leaf >= 0) {
        t->leaf = (DLeaf *)realloc(t->leaf, (t->nleaf + 1) * sizeof *t->leaf); if (!t->leaf) abort();
        memset(&t->leaf[t->nleaf], 0, sizeof *t->leaf);
        wjb_put(&t->leaf[t->nleaf].path, path->p, path->n); t->leaf[t->nleaf].list = t->t[at].listed;
        t->t[at].leaf = t->nleaf++;
    }
    for (uint32_t k = 0; k <= t->t[at].nkid; k++) {
        WJBuf p = {0};
        wjb_put(&p, path->p, path->n);
        if (k == t->t[at].nkid) { if (t->t[at].arr >= 0) { wjb_put(&p, "[]", 2); dt_name(t, (uint32_t)t->t[at].arr, &p); } }
        else {
            const DNode *c = &t->t[t->t[at].kid[k]];
            int odd = !c->nl;
            for (uint64_t z = 0; z < c->nl; z++) odd |= c->name[z] == '.' || c->name[z] == '"' || c->name[z] == '[' || !c->name[z];
            if (p.n) wjb_put(&p, ".", 1);
            if (odd) wj_quote(c->name, c->nl, 0, &p); else wjb_put(&p, c->name, c->nl);
            dt_name(t, t->t[at].kid[k], &p);
        }
        free(p.p);
    }
}
static DOp *dprog_op(DProg *p, uint8_t op, uint32_t leaf) { if (p->n == p->cap) { p->cap = p->cap * 2 + 8; p->op = (DOp *)realloc(p->op, p->cap * sizeof *p->op); if (!p->op) abort(); } DOp *o = &p->op[p->n++]; memset(o, 0, sizeof *o); o->op = op; o->leaf = leaf; return o; }
static void dprog_value(const WJDoc *d, uint64_t x, uint8_t *tag, uint64_t *val, WJBuf *text) {
    const WJNode *n = &d->node[x];
    *val = 0; text->n = 0;
    switch (n->t) {
    case WJ_NULL: *tag = DL_NULL; return;
    case WJ_TRUE: case WJ_FALSE: *tag = DL_BOOL; *val = n->t == WJ_TRUE; return;
    case WJ_INT: *tag = DL_INT; memcpy(val, &n->v.i, 8); return;
    case WJ_FLOAT: *tag = DL_FLOAT; memcpy(val, &n->v.f, 8); return;
    case WJ_STR: *tag = DL_STR; wjb_put(text, d->text + n->v.s.a, n->v.s.b); return;
    }
    *tag = DL_JSON; wj_dump(d, x, 0, text);
}
/* lists below a node that are there: a row's list may be empty, but it is not null */
static void dprog_here(DProg *p, const DTree *t, uint32_t at) {
    if (t->t[at].leaf >= 0) dprog_op(p, DO_HERE, (uint32_t)t->t[at].leaf);
    for (uint32_t k = 0; k < t->t[at].nkid; k++) dprog_here(p, t, t->t[at].kid[k]);
    if (t->t[at].arr >= 0) dprog_here(p, t, (uint32_t)t->t[at].arr);
}
/* second pass: what a document (x < 0: a missing value) puts where. times: a register with a number of items, or ~0: once */
static void dprog_make(DProg *p, uint32_t *regs, const DTree *t, uint32_t at, const WJDoc *d, int64_t x, const DHoles *h, uint32_t times) {
    const DNode *n = &t->t[at];
    const Hole *o = x < 0 ? NULL : dt_hole(d, (uint64_t)x, h);
    int ty = x < 0 ? -1 : d->node[x].t, list = o ? o->kind != 1 : ty == WJ_ARR, obj = !o && ty == WJ_OBJ && d->node[x].n;
    if (n->leaf >= 0) {
        if (o && o->kind == 1) dprog_op(p, DO_HOLE, (uint32_t)n->leaf)->col = o->h[0];
        else if (x < 0 || list || obj) { DOp *q = dprog_op(p, times == UINT32_MAX ? DO_CONST : DO_NULLS, (uint32_t)n->leaf); q->reg = times; }
        else { WJBuf b = {0}; DOp *q = dprog_op(p, DO_CONST, (uint32_t)n->leaf); uint8_t tag; uint64_t v; dprog_value(d, (uint64_t)x, &tag, &v, &b); q->tag = tag; q->val = tag >= DL_STR ? b.n : v; if (tag >= DL_STR) q->text = b.p; else free(b.p); }
    }
    if (n->arr >= 0 && list) {
        uint32_t a = (uint32_t)n->arr;
        dprog_here(p, t, a);
        if (o) {
            uint32_t reg = (*regs)++;
            dprog_op(p, DO_COUNT, 0)->col = o->h[0]; p->op[p->n - 1].reg = reg;
            if (o->kind == 2) {
                if (t->t[a].leaf >= 0) { DOp *q = dprog_op(p, DO_MANY, (uint32_t)t->t[a].leaf); q->col = o->h[1]; q->reg = reg; }
                for (uint32_t k = 0; k < t->t[a].nkid; k++) dprog_make(p, regs, t, t->t[a].kid[k], NULL, -1, NULL, reg);
            } else {
                if (t->t[a].leaf >= 0) dprog_op(p, DO_NULLS, (uint32_t)t->t[a].leaf)->reg = reg;
                for (uint32_t k = 0; k < t->t[a].nkid; k++) {
                    uint32_t c = t->t[a].kid[k], f = 0;
                    for (; f < o->nfields; f++) { uint32_t nl; const uint8_t *nm = dt_field(&h->paths[o->fields[f]], &nl); if (t->t[c].nl == nl && !memcmp(t->t[c].name, nm, nl)) break; }
                    if (f == o->nfields) { dprog_make(p, regs, t, c, NULL, -1, NULL, reg); continue; }
                    DOp *q = dprog_op(p, DO_MANY, (uint32_t)t->t[c].leaf); q->col = o->fields[f]; q->reg = reg;
                    for (uint32_t z = 0; z < t->t[c].nkid; z++) dprog_make(p, regs, t, t->t[c].kid[z], NULL, -1, NULL, reg);
                }
            }
        } else { uint64_t c = (uint64_t)x + 1; for (uint32_t k = 0; k < d->node[x].n; k++, c = wj_next(d, c)) dprog_make(p, regs, t, a, d, (int64_t)c, h, UINT32_MAX); }
    }
    if (!n->nkid) return;
    uint64_t *k = NULL, *v = NULL; uint32_t m = obj ? wj_items(d, (uint64_t)x, &k, &v) : 0;
    for (uint32_t c = 0; c < n->nkid; c++) {
        const DNode *kid = &t->t[n->kid[c]];
        int64_t got = -1;
        for (uint32_t j = 0; j < m; j++) if (d->node[k[j]].v.s.b == kid->nl && !memcmp(d->text + d->node[k[j]].v.s.a, kid->name, kid->nl)) got = (int64_t)v[j];
        dprog_make(p, regs, t, n->kid[c], d, got, h, times);
    }
    free(k); free(v);
}
static void dprog_free(DProg *p) { for (uint32_t k = 0; k < p->n; k++) free(p->op[k].text); free(p->op); memset(p, 0, sizeof *p); }
static void dl_add(DLeaf *l, uint8_t tag, uint64_t val, const uint8_t *text) {
    if (l->n == l->cap) { l->cap = l->cap * 2 + 64; l->tag = (uint8_t *)realloc(l->tag, l->cap); l->val = (uint64_t *)realloc(l->val, l->cap * 8); if (!l->tag || !l->val) abort(); }
    if (tag >= DL_STR) { wjb_put(&l->text, text, val); val = l->text.n; }
    l->tag[l->n] = tag; l->val[l->n++] = val; l->mask |= 1u << tag;
}
/* the next value of a path column */
static int dl_feed(DLeaf *l, Feed *f, WJBuf *b, WJDoc *d) {
    if (f->next >= f->v.rows) return -1;
    uint64_t r = f->next, x = 0;
    if (f->v.valid && !f->v.valid[r]) { f->next++; dl_add(l, DL_NULL, 0, NULL); return 0; }
    if (f->v.kind == W5V_NUMBERS && f->v.k != 'f' && !(f->v.k == 'u' && f->v.w == 8)) {
        int64_t i = f->v.k == 'i' ? get_i(f->v.data + r * (uint64_t)f->v.w, f->v.w) : (int64_t)rd2_get_u(f->v.data + r * (uint64_t)f->v.w, f->v.w);
        memcpy(&x, &i, 8); f->next++; dl_add(l, f->v.k == 'b' ? DL_BOOL : DL_INT, x, NULL);
        return 0;
    }
    if (f->v.kind == W5V_NUMBERS && f->v.k == 'f' && f->v.w == 8) { memcpy(&x, f->v.data + 8 * r, 8); f->next++; dl_add(l, DL_FLOAT, x, NULL); return 0; }
    if (f->v.kind == W5V_BYTES && !f->v.json && !f->v.formats) { uint64_t a = r ? f->v.ends[r - 1] : 0; f->next++; dl_add(l, DL_STR, f->v.ends[r] - a, f->v.bytes + a); return 0; }
    b->n = 0;                                                        /* any other type: as JSON shows it */
    if (feed_text(f, b)) return -1;
    wj_clear(d);
    int64_t z = wj_parse(d, b->p, b->n);
    if (z < 0) return -1;
    uint8_t tag;
    dprog_value(d, (uint64_t)z, &tag, &x, b);
    dl_add(l, tag, tag >= DL_STR ? b->n : x, b->p);
    return 0;
}
static int dprog_run(const DProg *p, DTree *t, Feed *feed, uint64_t *took, uint64_t q, uint64_t row, uint64_t *reg, WJBuf *b, WJDoc *d) {
    for (uint32_t k = 0; k < p->n; k++) {
        const DOp *o = &p->op[k];
        DLeaf *l = t->nleaf ? &t->leaf[o->leaf] : NULL;
        uint64_t n = o->op == DO_MANY || o->op == DO_NULLS ? reg[o->reg] : 1;
        switch (o->op) {
        case DO_CONST: dl_add(l, o->tag, o->val, o->text); break;
        case DO_HERE: l->here[row] = 1; break;
        case DO_COUNT: { int64_t c = feed_int(&feed[o->col]); if (c < 0) return -1; reg[o->reg] = (uint64_t)c; took[o->col]++; break; }
        case DO_NULLS: if (n > 1u << 30) return -1; for (uint64_t z = 0; z < n; z++) dl_add(l, DL_NULL, 0, NULL); break;
        default:
            if (n > feed[o->col].n[q]) return -1;
            took[o->col] += n;
            for (uint64_t z = 0; z < n; z++) if (dl_feed(l, &feed[o->col], b, d)) return -1;
        }
    }
    return 0;
}
static inline void dl_row(DTree *t, uint64_t row) { for (uint32_t k = 0; k < t->nleaf; k++) if (t->leaf[k].list) t->leaf[k].end[row] = t->leaf[k].n; }
static void dl_none(DTree *t, uint64_t row) { for (uint32_t k = 0; k < t->nleaf; k++) if (!t->leaf[k].list) dl_add(&t->leaf[k], DL_NULL, 0, NULL); dl_row(t, row); }      /* a null document */
/* rows of a shredded column of one segment: every different skeleton is looked at once. row: where they go; ok: 1 for a document. pass 0: only the places */
static int dt_shredded(DTree *t, int pass, W5R *r, uint32_t i, uint64_t start, uint64_t count, uint64_t row, uint8_t *ok, char *err, size_t errlen) {
    W5Val sk = {0};
    int bad = 0, rc = -1;
    uint8_t *valid = valid_of(r, i, start, count, err, errlen, &bad), mark[16], *keep = NULL;
    if (bad) return -1;
    if (w5r_col_values(r, (uint32_t)w5r_kid(r, i, rd2_SKELETON), start, count, &sk, err, errlen)) { free(valid); return -1; }
    rd2_Path *paths; uint32_t np = paths_of(r, i, &paths), npool = 0, nk = 0, regs = 0, *lens = NULL, *which = (uint32_t *)edit_xmalloc(count * 4 + 4);
    char **strs = NULL;
    Feed *feed = (Feed *)rd2_xcalloc((np + 1) * sizeof *feed);
    uint8_t *used = (uint8_t *)rd2_xcalloc(np + 1);
    uint64_t *took = (uint64_t *)rd2_xcalloc((np + 1) * 8), *reg = NULL;
    DProg *prog = NULL; rd2_Pieces *pcs = NULL;
    W5Map seen; w5map_init(&seen);
    WJBuf b = {0};
    WJDoc d; wj_init(&d);
    if (v9_random_bytes(mark, 16)) { edit_fail(err, errlen, "no random bytes"); goto out; }
    for (int k = 0; k < 16; k++) mark[k] = (uint8_t)('a' + mark[k] % 16);
    if (dpl5_load(r, i, &strs, &lens, &npool, &keep)) { edit_fail(err, errlen, "bad document pool"); goto out; }
    for (uint64_t q = 0; q < count; q++) {
        if (valid && !valid[q]) continue;
        uint64_t a = q ? sk.ends[q - 1] : 0; int fresh = 0;
        which[q] = (uint32_t)w5map_put(&seen, sk.bytes + a, sk.ends[q] - a, &fresh);
        if (!fresh) continue;
        prog = (DProg *)realloc(prog, (nk + 1) * sizeof *prog); pcs = (rd2_Pieces *)realloc(pcs, (nk + 1) * sizeof *pcs); if (!prog || !pcs) abort();
        memset(&prog[nk], 0, sizeof *prog); memset(&pcs[nk], 0, sizeof *pcs);
        rd2_Pieces *pc = &pcs[nk++];
        if (pieces(sk.bytes + a, sk.ends[q] - a, np, npool, pc)) { pc->n = 0; pc->holes = NULL; edit_fail(err, errlen, "bad document skeleton"); goto out; }
        b.n = 0;
        wjb_put(&b, pc->head, pc->hlen);
        for (uint32_t h = 0; h < pc->n; h++) {
            const Hole *x = &pc->holes[h];
            char num[16]; int nl = snprintf(num, sizeof num, "%u\"", h);
            if (x->kind == 3) wjb_put(&b, strs[x->h[0]], lens[x->h[0]]);
            else { wjb_put(&b, "\"", 1); wjb_put(&b, mark, 16); wjb_put(&b, num, (size_t)nl); }
            if (x->kind == 1 || x->kind == 2) used[x->h[0]] = 1;
            if (x->kind == 2) used[x->h[1]] = 1;
            if (x->kind == 4) { used[x->h[0]] = 1; for (uint32_t f = 0; f < x->nfields; f++) used[x->fields[f]] = 1; }
            wjb_put(&b, x->rest, x->rlen);
        }
        wj_clear(&d);
        int64_t x = wj_parse(&d, b.p ? b.p : (const uint8_t *)"", b.n);
        if (x < 0) { edit_fail(err, errlen, "bad document skeleton"); goto out; }
        DHoles h = {mark, pc, paths};
        if (!pass) dt_see(t, 0, &d, (uint64_t)x, &h);
        else dprog_make(&prog[nk - 1], &regs, t, 0, &d, x, &h, UINT32_MAX);
    }
    if (pass) {
        reg = (uint64_t *)edit_xcalloc((regs + 1) * 8);
        for (uint32_t k = 0; k < np; k++) if (used[k] && rd2_path_values(r, paths[k].col, start, count, &feed[k], err, errlen)) goto out;
        for (uint64_t q = 0; q < count; q++, row++) {
            if (valid && !valid[q]) { ok[row] = 0; dl_none(t, row); continue; }
            ok[row] = 1;
            memset(took, 0, (np + 1) * 8);
            int no = dprog_run(&prog[which[q]], t, feed, took, q, row, reg, &b, &d);
            for (uint32_t k = 0; k < np && !no; k++) no = used[k] && feed[k].n[q] != took[k];
            if (no) { edit_fail(err, errlen, "bad document skeleton"); goto out; }
            dl_row(t, row);
        }
    }
    rc = 0;
out:
    for (uint32_t k = 0; k < nk; k++) { dprog_free(&prog[k]); for (uint32_t h = 0; h < pcs[k].n; h++) free(pcs[k].holes[h].fields); free(pcs[k].holes); }
    for (uint32_t k = 0; k < np; k++) { w5v_free(&feed[k].v); free(feed[k].n); }
    free(prog); free(pcs); free(feed); free(used); free(took); free(reg); free(which); free(paths); free(strs); free(lens); free(keep); free(valid); free(b.p); wj_free(&d); w5map_free(&seen); w5v_free(&sk);
    return rc;
}
/* the same for documents that are kept as text or changed */
static int dt_texts(DTree *t, int pass, const W5Val *v, uint64_t row, uint8_t *ok, char *err, size_t errlen) {
    WJDoc d; wj_init(&d);
    WJBuf b = {0};
    DProg p = {0};
    int rc = 0;
    for (uint64_t q = 0; q < v->rows && !rc; q++, row++) {
        if (v->valid && !v->valid[q]) { if (pass) { ok[row] = 0; dl_none(t, row); } continue; }
        uint64_t a = q ? v->ends[q - 1] : 0;
        wj_clear(&d);
        int64_t x = wj_parse(&d, v->bytes + a, v->ends[q] - a);
        if (x < 0) { rc = edit_fail(err, errlen, "not a document"); break; }
        if (!pass) { dt_see(t, 0, &d, (uint64_t)x, NULL); continue; }
        uint32_t regs = 0;
        ok[row] = 1;
        dprog_make(&p, &regs, t, 0, &d, x, NULL, UINT32_MAX);
        rc = dprog_run(&p, t, NULL, NULL, 0, row, NULL, &b, &d);
        for (uint32_t k = 0; k < p.n; k++) free(p.op[k].text);
        p.n = 0;
        dl_row(t, row);
    }
    dprog_free(&p); wj_free(&d); free(b.p);
    return rc;
}
static int dt_pass(DTree *t, int pass, W5Many *s, uint32_t col, uint64_t start, uint64_t count, uint8_t *ok, char *err, size_t errlen) {
    int whole = !s->ov || (!s->ov->col[s->ov_col[col]].n && s->col_group[col] != OV_NOGROUP);      /* no cell of the column was changed */
    uint64_t row = 0;
    OvPieces q = {0};
    if (whole) { if (ov_pieces(s, col, start, count, 0, &q, err, errlen)) { free(q.p); return -1; } }
    else ov_piece(&q, OV_BASE, 0, start, count, 0);
    int rc = 0;
    for (uint64_t k = 0; k < q.n && !rc; k++) {
        uint64_t at = q.p[k].at, left = q.p[k].n;
        while (left && !rc) {
            uint64_t n = left;
            if (whole) {
                uint32_t g = s->col_group[col], z = w5set_seg(s->gfirst[g], s->gn[g], at);
                W5R *r = w5set_at(s, g, z, err, errlen);
                if (!r) { rc = -1; break; }
                uint64_t from = at - s->gfirst[g][z];
                if (n > w5r_rows(r) - from) n = w5r_rows(r) - from;
                uint32_t i = w5r_named(r, s->col_local[col]);
                if (w5r_kid(r, i, rd2_SKELETON) >= 0) rc = dt_shredded(t, pass, r, i, from, n, row, ok, err, errlen);
                else { W5Val v; rc = w5r_values(r, s->col_local[col], from, n, &v, err, errlen); if (!rc) { rc = dt_texts(t, pass, &v, row, ok, err, errlen); w5v_free(&v); } }
            } else { W5Val v; rc = w5set_values(s, col, at, n, &v, err, errlen); if (!rc) { rc = dt_texts(t, pass, &v, row, ok, err, errlen); w5v_free(&v); } }
            at += n; left -= n; row += n;
        }
    }
    free(q.p);
    return rc;
}
/* one path as an array: whole numbers, floats, bools or texts when all values are of that kind; else the JSON text of each */
static void dl_array(DLeaf *l, uint64_t rows, struct ArrowSchema *sc, struct ArrowArray *ar) {
    uint32_t m = l->mask & ~(1u << DL_NULL);
    if (m == (1u << DL_INT | 1u << DL_FLOAT)) {                      /* whole numbers among floats, if a double holds them */
        int fit = 1;
        for (uint64_t k = 0; k < l->n && fit; k++) if (l->tag[k] == DL_INT) { int64_t x; memcpy(&x, &l->val[k], 8); fit = x <= 1ll << 53 && x >= -(1ll << 53); }
        if (fit) { for (uint64_t k = 0; k < l->n; k++) if (l->tag[k] == DL_INT) { int64_t x; memcpy(&x, &l->val[k], 8); double f = (double)x; memcpy(&l->val[k], &f, 8); l->tag[k] = DL_FLOAT; } m = 1u << DL_FLOAT; }
    }
    struct ArrowSchema *is = sc; struct ArrowArray *ia = ar;
    const uint8_t *nm = l->path.p; uint64_t nl = l->path.n;
    if (l->list) {
        uint64_t nulls;
        uint8_t *bm = aw_bits(l->here, rows, 0, &nulls);
        aw_node(sc, ar, "+L", nm, nl, rows, nulls, 2, bm, aw_offsets(l->end, rows), NULL, 1);
        is = sc->children[0]; ia = ar->children[0]; nm = (const uint8_t *)"item"; nl = 4;
    }
    uint64_t n = l->n, nulls = 0;
    uint8_t *ok = (uint8_t *)edit_xmalloc(n + 1);
    for (uint64_t k = 0; k < n; k++) ok[k] = l->tag[k] != DL_NULL;
    uint8_t *bm = aw_bits(ok, n, 0, &nulls);
    if (m == 1u << DL_INT || m == 1u << DL_FLOAT) { if (!l->val) l->val = (uint64_t *)edit_xmalloc(8); aw_node(is, ia, m == 1u << DL_INT ? "l" : "g", nm, nl, n, nulls, 2, bm, AW_TAKE(l->val), NULL, 0); }
    else if (m == 1u << DL_BOOL) { for (uint64_t k = 0; k < n; k++) ok[k] = l->tag[k] == DL_BOOL && l->val[k]; aw_node(is, ia, "b", nm, nl, n, nulls, 2, bm, aw_bits(ok, n, 1, NULL), NULL, 0); }
    else {
        uint64_t *off = (uint64_t *)edit_xmalloc((n + 1) * 8), at = 0;
        WJBuf o = {0};
        off[0] = 0;
        for (uint64_t k = 0; k < n; k++) {
            uint64_t from = at;
            if (l->tag[k] >= DL_STR) at = l->val[k];
            if (m == 1u << DL_STR) { off[k + 1] = at; continue; }
            WJDoc d; wj_init(&d);
            WJNode x; memset(&x, 0, sizeof x);
            if (l->tag[k] == DL_STR) wj_quote(l->text.p + from, at - from, 0, &o);
            else if (l->tag[k] == DL_JSON) wjb_put(&o, l->text.p + from, at - from);
            else if (l->tag[k] != DL_NULL) { x.t = l->tag[k] == DL_BOOL ? (l->val[k] ? WJ_TRUE : WJ_FALSE) : l->tag[k] == DL_INT ? WJ_INT : WJ_FLOAT; memcpy(&x.v, &l->val[k], 8); d.node = &x; d.nnode = 1; wj_dump(&d, 0, 0, &o); d.node = NULL; d.nnode = 0; }
            wj_free(&d);
            off[k + 1] = o.n;
        }
        if (m == 1u << DL_STR) { free(o.p); o = l->text; l->text.p = NULL; }
        aw_node(is, ia, "U", nm, nl, n, nulls, 3, bm, off, o.p ? o.p : edit_xmalloc(1), 0);
    }
    free(ok);
}
static int aw_documents(W5Many *s, uint32_t col, uint64_t start, uint64_t count, const uint8_t *nm, uint32_t nl, struct ArrowSchema *sc, struct ArrowArray *ar, char *err, size_t errlen) {
    DTree t = {0};
    WJBuf none = {0};
    uint8_t *ok = (uint8_t *)edit_xmalloc(count + 1);
    dt_node(&t);
    int rc = dt_pass(&t, 0, s, col, start, count, ok, err, errlen);
    if (!rc) {
        dt_name(&t, 0, &none);
        for (uint32_t k = 0; k < t.nleaf; k++) if (t.leaf[k].list) { t.leaf[k].here = (uint8_t *)edit_xcalloc(count + 1); t.leaf[k].end = (uint64_t *)edit_xcalloc(count * 8 + 8); }
        rc = dt_pass(&t, 1, s, col, start, count, ok, err, errlen);
    }
    if (!rc) {
        uint64_t nulls;
        uint8_t *bm = aw_bits(ok, count, 0, &nulls);
        aw_node(sc, ar, "+s", nm, nl, count, nulls, 1, bm, NULL, NULL, t.nleaf);
        for (uint32_t k = 0; k < t.nleaf; k++) dl_array(&t.leaf[k], count, sc->children[k], ar->children[k]);
    }
    for (uint32_t k = 0; k < t.nleaf; k++) { DLeaf *l = &t.leaf[k]; free(l->path.p); free(l->tag); free(l->here); free(l->val); free(l->end); free(l->text.p); }
    for (uint32_t k = 0; k < t.nt; k++) { free(t.t[k].name); free(t.t[k].kid); }
    free(t.leaf); free(t.t); free(ok);
    return rc;
}

int w5set_export_arrow(W5Many *s, const uint32_t *cols, uint32_t nc, uint64_t start, uint64_t count, struct ArrowSchema *schema_out, struct ArrowArray *array_out, char *err, size_t errlen) {
    return w5set_export_arrow_docs(s, cols, nc, start, count, 0, schema_out, array_out, err, errlen);
}
static int export_rows(W5Many *s, const uint32_t *cols, uint32_t nc, uint64_t start, uint64_t count, const uint64_t *ids, int paths, struct ArrowSchema *schema_out, struct ArrowArray *array_out, char *err, size_t errlen);
int w5set_export_arrow_docs(W5Many *s, const uint32_t *cols, uint32_t nc, uint64_t start, uint64_t count, int paths, struct ArrowSchema *schema_out, struct ArrowArray *array_out, char *err, size_t errlen) {
    return export_rows(s, cols, nc, start, count, NULL, paths, schema_out, array_out, err, errlen);
}
/* table/arrow.c: trees, graphs and lists of numbers */
typedef struct { const W5In *kind, *key, *f; uint32_t n; uint8_t *ragged; } NestSide;      /* like: rows do not matter */
typedef struct { int tree, slot, mixed, way, wide, many, bfs, form, find[2]; NestSide side[3]; } NestPlan;     /* nodes, edges, members */
static int nest_plan(W5Many *s, uint32_t col, NestPlan *p, W5Keep *k, char *err, size_t errlen);
static void nest_note(const struct ArrowSchema *sc, W5In *c, W5Keep *k);
static int nest_out(W5Many *s, uint32_t col, const uint64_t *rows, uint64_t start, uint64_t n, const uint8_t *nm, uint64_t nl, struct ArrowSchema *sc, struct ArrowArray *ar, char *err, size_t errlen);
static int nest_ext(const struct ArrowSchema *sc);
static int struct_plan(W5Many *s, uint32_t col, char *err, size_t errlen);
static int struct_out(W5Many *s, uint32_t col, const uint64_t *rows, uint64_t start, uint64_t n, const uint8_t *nm, uint64_t nl, struct ArrowSchema *sc, struct ArrowArray *ar, char *err, size_t errlen);
static int struct_arrow_in(const struct ArrowSchema *sc, const struct ArrowArray *a, int64_t from, uint64_t rows, W5In *in, W5Keep *k, char *err, size_t errlen);
static int struct_ext(const struct ArrowSchema *sc);
static int nest_arrow_in(const struct ArrowSchema *sc, const struct ArrowArray *a, int64_t from, uint64_t rows, W5In *in, W5Keep *k, char *err, size_t errlen);
static int arrow_list(const struct ArrowSchema *sc, const struct ArrowArray *a, int64_t from, uint64_t rows, W5In *in, W5Keep *k, char *err, size_t errlen);
/* rows start .. start + count, or the count rows ids */
static int export_rows(W5Many *s, const uint32_t *cols, uint32_t nc, uint64_t start, uint64_t count, const uint64_t *ids, int paths, struct ArrowSchema *schema_out, struct ArrowArray *array_out, char *err, size_t errlen) {
    if (!s || !schema_out || !array_out) return edit_fail(err, errlen, "invalid argument");
    memset(schema_out, 0, sizeof *schema_out); memset(array_out, 0, sizeof *array_out);
    if (!ids && start > s->rows) start = s->rows;
    if (!ids && count > s->rows - start) count = s->rows - start;
    if (!cols || !nc) { nc = s->ncols; cols = NULL; }
    uint32_t *plain = (uint32_t *)edit_xmalloc((nc + 1) * 4), np = 0;
    uint8_t *doc = (uint8_t *)edit_xcalloc(nc + 1);
    W5Val *v = (W5Val *)edit_xcalloc((nc + 1) * sizeof *v);
    int rc = 0;
    for (uint32_t i = 0; i < nc && !rc; i++) {
        uint32_t c = cols ? cols[i] : i;
        if (c >= s->ncols + s->nsub) { rc = edit_fail(err, errlen, "no such column"); break; }
        uint32_t d = w5set_col_dtype(s, c);
        if (paths && c < s->ncols && (d == 0xEA || d == 0xEB)) doc[i] = 1;
        else if (c < s->ncols && W5T_IS_STRUCT(d)) { const int no = struct_plan(s, c, err, errlen); if (no < 0) rc = -1; else if (no) plain[np++] = c; else doc[i] = 3; }
        else if (d == W5T_TREE || d == W5T_GRAPH) {
            W5Keep keep = {0}; NestPlan p;
            const int no = nest_plan(s, c, &p, &keep, err, errlen);     /* 1: with values that Arrow has no form for: JSON */
            w5b_keep_free(&keep);
            if (no < 0) rc = -1; else if (no) plain[np++] = c; else doc[i] = 2;
        } else plain[np++] = c;
    }
    if (!rc && np) rc = ids ? w5set_take(s, plain, np, ids, count, v, err, errlen) : w5set_read_columns(s, plain, np, start, count, 0, v, err, errlen);
    if (rc) { free(plain); free(doc); free(v); return -1; }
    aw_node(schema_out, array_out, "+s", NULL, 0, count, 0, 1, NULL, NULL, NULL, nc);
    schema_out->flags = 0;
    uint32_t at = 0;
    for (uint32_t i = 0; i < nc && !rc; i++) {
        uint32_t c = cols ? cols[i] : i, nl;
        const uint8_t *nm = w5set_col_name(s, c, &nl);
        rc = doc[i] == 3 ? struct_out(s, c, ids, start, count, nm, nl, schema_out->children[i], array_out->children[i], err, errlen) : doc[i] == 2 ? nest_out(s, c, ids, start, count, nm, nl, schema_out->children[i], array_out->children[i], err, errlen) : doc[i] ? aw_documents(s, c, start, count, nm, nl, schema_out->children[i], array_out->children[i], err, errlen) : aw_column(&v[at++], nm, nl, schema_out->children[i], array_out->children[i], err, errlen);
    }
    for (uint32_t k = 0; k < np; k++) w5v_free(&v[k]);
    free(plain); free(doc); free(v);
    if (rc) { schema_out->release(schema_out); array_out->release(array_out); return -1; }
    return 0;
}

/* rows from .. from + rows of an Arrow array as a column */
static int arrow_col(const struct ArrowSchema *cs, const struct ArrowArray *ca, int64_t from, uint64_t rows, W5In *in, W5Keep *keep, char *err, size_t errlen) {
    memset(in, 0, sizeof *in);
    const char *nm = cs->name ? cs->name : "";
    in->name = (const uint8_t *)nm;
    in->name_len = (uint32_t)strlen(nm);
    in->rows = rows;
    if (ca->null_count != 0 && ca->buffers[0]) {
        const uint8_t *bm = (const uint8_t *)ca->buffers[0];
        uint8_t *v = (uint8_t *)kalloc(keep, rows + 1);
        for (uint64_t r = 0; r < rows; r++) {
            uint64_t idx = r + (uint64_t)from;
            v[r] = (uint8_t)((bm[idx >> 3] >> (idx & 7)) & 1u);
        }
        in->valid = v;
    }
    const char *fmt = cs->format ? cs->format : "";
    if (nest_ext(cs)) return nest_arrow_in(cs, ca, from, rows, in, keep, err, errlen);
    if (!strcmp(fmt, "+s") || struct_ext(cs)) return struct_arrow_in(cs, ca, from, rows, in, keep, err, errlen);
    if (!strncmp(fmt, "+w:", 3) || !strcmp(fmt, "+l") || !strcmp(fmt, "+L")) return arrow_list(cs, ca, from, rows, in, keep, err, errlen);
    if (!strncmp(fmt, "w:", 2)) {                                       /* so many bytes each */
        const long long w = strtoll(fmt + 2, NULL, 10);
        if (w <= 0 || w > INT32_MAX) return edit_fail(err, errlen, "column '%s': bytes of a length that a column cannot have", nm);
        in->kind = W5I_BYTES; in->nw = (int)w; in->values = (const uint8_t *)ca->buffers[1] + (uint64_t)from * (uint64_t)w;
        return 0;
    }
    if (!strcmp(fmt, "U") || !strcmp(fmt, "Z")) {
        in->kind = *fmt == 'Z' ? W5I_BYTES : W5I_TEXT;
        const int64_t *off = (const int64_t *)ca->buffers[1] + from;
        const uint8_t *data = (const uint8_t *)ca->buffers[2];
        uint64_t *e = (uint64_t *)kalloc(keep, rows * 8 + 8);
        for (uint64_t r = 0; r < rows; r++) e[r] = (uint64_t)(off[r + 1] - off[0]);      /* a slice starts in the middle of the bytes */
        in->bytes = rows && data ? data + off[0] : (const uint8_t *)"";
        in->ends = e;
    } else if (!strcmp(fmt, "u") || !strcmp(fmt, "z")) {
        in->kind = *fmt == 'z' ? W5I_BYTES : W5I_TEXT;
        const int32_t *off = (const int32_t *)ca->buffers[1] + from;
        const uint8_t *data = (const uint8_t *)ca->buffers[2];
        uint64_t *e = (uint64_t *)kalloc(keep, rows * 8 + 8);
        for (uint64_t r = 0; r < rows; r++) e[r] = (uint64_t)(off[r + 1] - off[0]);      /* a slice starts in the middle of the bytes */
        in->bytes = rows && data ? data + off[0] : (const uint8_t *)"";
        in->ends = e;
    } else if (!strcmp(fmt, "vu") || !strcmp(fmt, "vz")) {       /* 16 bytes a row: length, then the text or its first 4 bytes, buffer and place */
        in->kind = fmt[1] == 'z' ? W5I_BYTES : W5I_TEXT;
        const uint8_t *view = (const uint8_t *)ca->buffers[1] + 16 * from;
        uint64_t *e = (uint64_t *)kalloc(keep, rows * 8 + 8), all = 0;
        for (uint64_t r = 0; r < rows; r++) { int32_t len; memcpy(&len, view + 16 * r, 4); if (!in->valid || in->valid[r]) all += (uint64_t)len; e[r] = all; }
        uint8_t *q = (uint8_t *)kalloc(keep, all + 1);
        for (uint64_t r = 0; r < rows; r++) {
            uint64_t a = r ? e[r - 1] : 0, len = e[r] - a; int32_t w[4];
            memcpy(w, view + 16 * r, 16);
            memcpy(q + a, len > 12 ? (const uint8_t *)ca->buffers[2 + w[2]] + w[3] : view + 16 * r + 4, len);
        }
        in->bytes = q; in->ends = e;
    } else if (!strncmp(fmt, "ts", 2)) {
        in->kind = W5I_DATETIME;
        in->unit = fmt[2] == 's' ? 6 : fmt[2] == 'm' ? 7 : fmt[2] == 'u' ? 8 : 9;
        const int64_t *x = (const int64_t *)ca->buffers[1] + from;
        int64_t *d = (int64_t *)kalloc(keep, rows * 8 + 8);
        for (uint64_t r = 0; r < rows; r++) d[r] = in->valid && !in->valid[r] ? INT64_MIN : x[r];
        in->values = d; in->valid = NULL;
    } else if (!strncmp(fmt, "d:", 2) && !strchr(strchr(fmt, ',') ? strchr(fmt, ',') + 1 : fmt, ',')) {      /* decimal128 whose values fit 64 bits */
        in->kind = W5I_DECIMAL; in->places = strchr(fmt, ',') ? atoi(strchr(fmt, ',') + 1) : 0;
        const int64_t *x = (const int64_t *)ca->buffers[1] + 2 * from;
        int64_t *d = (int64_t *)kalloc(keep, rows * 8 + 8);
        in->values = d;
        for (uint64_t r = 0; r < rows; r++) {
            d[r] = in->valid && !in->valid[r] ? 0 : x[2 * r];
            if ((!in->valid || in->valid[r]) && x[2 * r + 1] != (x[2 * r] < 0 ? -1 : 0)) {
                return edit_fail(err, errlen, "column '%s': a decimal of more than 64 bits", nm);
            }
        }
    } else if (!strcmp(fmt, "b")) {
        in->kind = W5I_NUMBERS; in->nk = 'b'; in->nw = 1;
        const uint8_t *x = (const uint8_t *)ca->buffers[1];
        uint8_t *d = (uint8_t *)kalloc(keep, rows + 8);
        for (uint64_t r = 0; r < rows; r++) { uint64_t k = r + (uint64_t)from; d[r] = (uint8_t)(x[k >> 3] >> (k & 7) & 1); }
        in->values = d;
    } else if (cs->dictionary && ca->dictionary && !strcmp(fmt, "I") && !strcmp(cs->dictionary->format, "U") && ca->dictionary->length > 0 && ca->dictionary->offset == 0) {
        in->kind = W5I_LABELS; in->ordered = (cs->flags & 1) != 0;
        in->codes = (const uint32_t *)ca->buffers[1] + from; in->nlevels = (uint32_t)ca->dictionary->length;
        in->lends = (const uint64_t *)ca->dictionary->buffers[1] + 1; in->lbytes = (const uint8_t *)ca->dictionary->buffers[2];
    } else if (cs->dictionary && ca->dictionary && fmt[0] && !fmt[1] && strchr("csilCSIL", fmt[0]) && cs->dictionary->format && (!strcmp(cs->dictionary->format, "u") || !strcmp(cs->dictionary->format, "U")) && !cs->dictionary->dictionary && ca->dictionary->length > 0 && ca->dictionary->length < UINT32_MAX) {
        const int64_t m = ca->dictionary->length, o = ca->dictionary->offset;      /* numbers of any width for the names, as other programs write them */
        const int w = strchr("cC", fmt[0]) ? 1 : strchr("sS", fmt[0]) ? 2 : strchr("iI", fmt[0]) ? 4 : 8, large = cs->dictionary->format[0] == 'U';
        W5In t = {.kind = W5I_NUMBERS, .nk = fmt[0] >= 'a' ? 'i' : 'u', .nw = w, .rows = rows, .valid = in->valid, .values = (const uint8_t *)ca->buffers[1] + (size_t)from * (size_t)w};
        uint32_t *codes = (uint32_t *)kalloc(keep, rows * 4 + 4);
        uint64_t *e = (uint64_t *)kalloc(keep, (uint64_t)m * 8);
        const uint8_t *text = (const uint8_t *)ca->dictionary->buffers[2];
#define AT(k) (large ? (uint64_t)((const int64_t *)ca->dictionary->buffers[1])[o + (k)] : (uint64_t)((const int32_t *)ca->dictionary->buffers[1])[o + (k)])
        if (ca->dictionary->null_count > 0) return edit_fail(err, errlen, "column '%s': a null among the names of a dictionary", nm);
        for (int64_t k = 0; k < m; k++) e[k] = AT(k + 1) - AT(0);
        in->lbytes = text ? text + AT(0) : (const uint8_t *)"";
#undef AT
        for (uint64_t r = 0; r < rows; r++) {
            uint64_t x = 0;
            codes[r] = 0;
            if (in->valid && !in->valid[r]) continue;
            memcpy(&x, (const uint8_t *)t.values + r * (uint64_t)w, (size_t)w);
            if (x >= (uint64_t)m) return edit_fail(err, errlen, "column '%s': a number without a name", nm);      /* also a negative one */
            codes[r] = (uint32_t)x;
        }
        in->kind = W5I_LABELS; in->ordered = (cs->flags & 1) != 0; in->codes = codes; in->nlevels = (uint32_t)m; in->lends = e;
    } else {
        in->kind = W5I_NUMBERS;
        if (cs->dictionary) fmt = "dictionary";
        if (!strcmp(fmt, "e")) { in->nk = 'f'; in->nw = 2; }
        else if (!strcmp(fmt, "c")) { in->nk = 'i'; in->nw = 1; }
        else if (!strcmp(fmt, "s")) { in->nk = 'i'; in->nw = 2; }
        else if (!strcmp(fmt, "i")) { in->nk = 'i'; in->nw = 4; }
        else if (!strcmp(fmt, "l")) { in->nk = 'i'; in->nw = 8; }
        else if (!strcmp(fmt, "C")) { in->nk = 'u'; in->nw = 1; }
        else if (!strcmp(fmt, "S")) { in->nk = 'u'; in->nw = 2; }
        else if (!strcmp(fmt, "I")) { in->nk = 'u'; in->nw = 4; }
        else if (!strcmp(fmt, "L")) { in->nk = 'u'; in->nw = 8; }
        else if (!strcmp(fmt, "f")) { in->nk = 'f'; in->nw = 4; }
        else if (!strcmp(fmt, "g")) { in->nk = 'f'; in->nw = 8; }
        else {
            if (err && errlen) snprintf(err, errlen, "unsupported Arrow format '%s'", fmt);
            return -1;
        }
        in->values = (const uint8_t *)ca->buffers[1] + (size_t)from * (size_t)in->nw;
    }
    return 0;
}
/* an Arrow struct array as columns; what is made for them stays in keep, the rest belongs to the array */
static int arrow_in(const struct ArrowSchema *schema, const struct ArrowArray *array, W5In **out, uint32_t *n, W5Keep *keep, char *err, size_t errlen) {
    if (!schema || !array || !schema->format || strcmp(schema->format, "+s") != 0 || schema->n_children != array->n_children || schema->n_children <= 0)
        return edit_fail(err, errlen, "expected non-empty Arrow struct (+s) schema/array");
    uint32_t nc = (uint32_t)schema->n_children;
    W5In *ins = (W5In *)kalloc(keep, nc * sizeof *ins);
    for (uint32_t c = 0; c < nc; c++) {                                  /* a slice of the rows moves every column */
        if (arrow_col(schema->children[c], array->children[c], array->children[c]->offset + array->offset, (uint64_t)array->length, &ins[c], keep, err, errlen)) return -1;
        if (!nest_ext(schema->children[c])) nest_note(schema->children[c], &ins[c], keep);
    }
    *out = ins; *n = nc;
    return 0;
}
int w5_write_arrow(const char *path, const struct ArrowSchema *schema, const struct ArrowArray *array,
                   const W5Write *opts, char *err, size_t errlen) {
    if (!path) return edit_fail(err, errlen, "invalid argument");
    W5Keep keep = {0}; W5In *in; uint32_t nc;
    W5Write w;
    if (opts) w = *opts; else w5_write_defaults(&w);
    int rc = arrow_in(schema, array, &in, &nc, &keep, err, errlen);
    if (!rc) rc = w5_write(path, in, nc, &w, err, errlen);
    w5b_keep_free(&keep);
    return rc;
}
int w5sw_push_arrow(W5StreamWriter *sw, const struct ArrowSchema *schema, const struct ArrowArray *array, char *err, size_t errlen) {
    W5Keep keep = {0}; W5In *in; uint32_t nc;
    if (sw_ready(sw, err, errlen)) return -1;
    int rc = arrow_in(schema, array, &in, &nc, &keep, err, errlen);
    if (!rc) rc = w5sw_push(sw, in, nc, err, errlen);
    w5b_keep_free(&keep);
    return rc;
}
int w5sw_push_arrow_stream(W5StreamWriter *sw, struct ArrowArrayStream *st, char *err, size_t errlen) {
    struct ArrowSchema sc; struct ArrowArray a;
    if (sw_ready(sw, err, errlen)) return -1;
    if (!st || !st->release) return edit_fail(err, errlen, "the Arrow stream is released");
    memset(&sc, 0, sizeof sc);
    int rc = 0;
#define STREAM_FAIL() do { const char *t = st->get_last_error ? st->get_last_error(st) : NULL; rc = edit_fail(err, errlen, "Arrow stream: %s", t ? t : "it failed"); } while (0)
    if (st->get_schema(st, &sc)) { STREAM_FAIL(); return rc; }
    while (!rc) {
        memset(&a, 0, sizeof a);
        if (st->get_next(st, &a)) { STREAM_FAIL(); break; }
        if (!a.release) break;                                       /* the end */
        rc = w5sw_push_arrow(sw, &sc, &a, err, errlen);
        a.release(&a);
    }
#undef STREAM_FAIL
    if (sc.release) sc.release(&sc);
    return rc;
}

typedef struct { W5Many *s; W5Scan *sc; int paths; char err[512]; } AwStream;
static int aws_next(struct ArrowArrayStream *st, struct ArrowArray *out) {
    AwStream *x = (AwStream *)st->private_data;
    struct ArrowSchema sc; uint64_t n;
    memset(out, 0, sizeof *out);
    int more = scan_cut(x->sc, &n, x->err, sizeof x->err);
    if (more <= 0) return more ? EIO : 0;
    if (export_rows(x->s, x->sc->cols, x->sc->nc, x->sc->pos, n, x->sc->ids ? x->sc->ids + x->sc->pos : NULL, x->paths, &sc, out, x->err, sizeof x->err)) { memset(out, 0, sizeof *out); return EIO; }
    sc.release(&sc);
    scan_done(x->sc, n);
    return 0;
}
static int aws_schema(struct ArrowArrayStream *st, struct ArrowSchema *out) {
    AwStream *x = (AwStream *)st->private_data;
    struct ArrowArray a;
    if (export_rows(x->s, x->sc->cols, x->sc->nc, 0, 0, NULL, x->paths, out, &a, x->err, sizeof x->err)) { memset(out, 0, sizeof *out); return EIO; }
    a.release(&a);
    return 0;
}
static const char *aws_error(struct ArrowArrayStream *st) { AwStream *x = (AwStream *)st->private_data; return x->err[0] ? x->err : NULL; }
static void aws_release(struct ArrowArrayStream *st) {
    AwStream *x = (AwStream *)st->private_data;
    w5scan_close(x->sc); w5set_close(x->s); free(x);
    st->release = NULL; st->private_data = NULL;
}
int w5_arrow_stream(const char *path, int profile, uint64_t version, const W5ScanOpt *o, int paths, struct ArrowArrayStream *out, char *err, size_t errlen) {
    if (!path || !o || !out) return edit_fail(err, errlen, "invalid argument");
    memset(out, 0, sizeof *out);
    if (paths && o->npreds) return edit_fail(err, errlen, "documents as typed columns cannot go with a filter");
    AwStream *x = (AwStream *)edit_xcalloc(sizeof *x);
    x->paths = paths;
    if (!(x->s = w5set_open_at(path, profile, version, err, errlen))) { free(x); return -1; }
    if (!(x->sc = w5scan_open_opt(x->s, o, err, errlen))) { w5set_close(x->s); free(x); return -1; }
    *out = (struct ArrowArrayStream){aws_schema, aws_next, aws_error, aws_release, x};
    return 0;
}
