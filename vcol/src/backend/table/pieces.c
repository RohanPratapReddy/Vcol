/* pieces.c: a CSV or JSON lines file of any size, piece by piece, so that only one piece is in memory. convert.c includes it.
 * It is read twice: first for the types, which all rows have a say in, then for the rows. The types are those that w5_read_csv and w5_read_jsonl find. */
typedef struct {
    conv_Map m; char *path; int jsonl; uint64_t start, at, row, rows, step, line;      /* start: behind the names; row: rows given so far, of rows */
    uint32_t n; uint8_t **names; uint32_t *nlen; CType *type; Cells *first; uint8_t *as; W5Keep keep; JRows j;      /* as: what each column becomes by itself */
} W5Pieces;

static void w5p_free(W5Pieces *p) {
    if (!p) return;
    for (uint32_t k = 0; p->first && k < p->n; k++) cells_free(&p->first[k]);
    if (p->jsonl) jsonl_end(&p->j);
    conv_unmap(&p->m); w5b_keep_free(&p->keep); free(p->names); free(p->nlen); free(p->type); free(p->first); free(p->as); free(p->path); free(p);
}
static void w5p_again(W5Pieces *p) { p->at = p->start; p->row = 0; p->line = !p->jsonl; p->j.line = 0; }
/* how many rows are before this place: only for the words of an error */
static uint64_t w5p_line(const W5Pieces *p, uint64_t to) {
    uint64_t line = 1; conv_Buf f = {0}; int q, end;
    for (uint64_t at = p->start; at < to; line++) {
        if (p->m.p[at] == '\n' || p->m.p[at] == '\r') { at += p->m.p[at] == '\r' && at + 1 < p->m.n && p->m.p[at + 1] == '\n' ? 2 : 1; continue; }
        do if (field(p->m.p, p->m.n, &at, &f, &q, &end) < 0) { free(f.p); return line; } while (!end);
    }
    free(f.p); return line;
}
/* the next piece of a CSV. out NULL: only types and first values. as: CONV_.. of every column */
static int w5p_csv(W5Pieces *p, const uint8_t *as, W5In *out, W5Keep *keep, uint64_t *rows, char *err, size_t errlen) {
    const uint64_t from = p->at; uint64_t until = p->m.n - from > p->step ? from + p->step : p->m.n;
    if (until < p->m.n) { const uint8_t *e = (const uint8_t *)memchr(p->m.p + until, '\n', (size_t)(p->m.n - until)); until = e ? (uint64_t)(e - p->m.p) + 1 : p->m.n; }
    if (csv_parts(p->m.p, from, until, p->n, p->names, p->nlen, out, keep, p->type, out ? NULL : p->first, as, rows)) { p->at = until; p->line = 0; return 0; }
    if (!p->line) p->line = 1;                                       /* it is counted when somebody wants to know it */
    Cells *c = (Cells *)calloc(p->n, sizeof *c); char e[300]; uint64_t line = p->line;
    int rc = csv_cells(p->path, p->m.p, p->m.n, &p->at, until, p->n, c, &line, e, sizeof e);
    if (rc) { line = w5p_line(p, from); p->at = from; for (uint32_t k = 0; k < p->n; k++) cells_free(&c[k]); (void)csv_cells(p->path, p->m.p, p->m.n, &p->at, until, p->n, c, &line, err, errlen); }
    *rows = c[0].rows;
    for (uint32_t k = 0; k < p->n; k++) {
        if (!rc && !out) { conv_guess(&c[k], &p->type[k]); cells_first(&c[k], &p->first[k]); }
        else if (!rc && as[k] != CONV_SKIP) conv_make(&c[k], as[k] == CONV_TEXT ? NULL : &p->type[k], p->names[k], p->nlen[k], &out[k], keep);
        if (rc || !out || as[k] == CONV_SKIP) cells_free(&c[k]);
    }
    free(c); return rc;
}
static int w5p_jsonl(W5Pieces *p, const uint8_t *as, W5In *out, W5Keep *keep, uint64_t *rows, char *err, size_t errlen) {
    const uint64_t until = p->m.n - p->at > p->step ? p->at + p->step : p->m.n;
    const int rc = jsonl_cells(&p->j, p->path, p->m.p, p->m.n, &p->at, until, rows, err, errlen);
    if (!out && p->j.n > p->n) {
        p->type = (CType *)conv_xrealloc(p->type, p->j.n * sizeof *p->type); p->first = (Cells *)conv_xrealloc(p->first, p->j.n * sizeof *p->first);
        for (; p->n < p->j.n; p->n++) { p->type[p->n] = conv_open_type; memset(&p->first[p->n], 0, sizeof *p->first); }
    }
    for (uint32_t k = 0; k < p->n; k++) {
        Cells *c = &p->j.cs[k].c;
        if (!rc && !out) { conv_guess(c, &p->type[k]); cells_first(c, &p->first[k]); }
        else if (!rc && as[k] != CONV_SKIP) jsonl_make(c, as[k], &p->type[k], p->names[k], p->nlen[k], &out[k], keep);
        cells_free(c);
    }
    return rc;
}
/* reads the file once. In pieces of about step bytes; 0: 32 MB, and up to 64 MB for very large files, so that the table does not get too many segments. Work with it needs about 20 times as much memory */
static W5Pieces *w5p_open(const char *path, int jsonl, uint64_t step, char *err, size_t errlen) {
    W5Pieces *p = (W5Pieces *)calloc(1, sizeof *p); int rc;
    if (!p) { conv_fail(err, errlen, "out of memory"); return NULL; }
    p->path = v9_strdup(path); p->jsonl = jsonl; if (jsonl) jsonl_begin(&p->j);
    if (map(path, &p->m, err, errlen)) { w5p_free(p); return NULL; }
    p->step = step ? step : p->m.n / 256 < 32u << 20 ? 32u << 20 : p->m.n / 256 > 64u << 20 ? 64u << 20 : p->m.n / 256;
    rc = jsonl ? 0 : csv_names(path, p->m.p, p->m.n, &p->start, &p->names, &p->nlen, &p->n, &p->keep, err, errlen);
    if (!rc && !jsonl) {
        p->type = (CType *)calloc(p->n, sizeof *p->type); p->first = (Cells *)calloc(p->n, sizeof *p->first);
        for (uint32_t k = 0; k < p->n; k++) p->type[k] = conv_open_type;
    }
    for (w5p_again(p); !rc && p->at < p->m.n;) {
        uint64_t got = 0;
        rc = (jsonl ? w5p_jsonl : w5p_csv)(p, NULL, NULL, NULL, &got, err, errlen); p->rows += got;
        if (!rc && v9_step(p->at, p->m.n)) rc = conv_fail(err, errlen, "stopped");
    }
    if (!rc && !p->n) rc = conv_fail(err, errlen, "%s: no rows", path);
    if (rc) { w5p_free(p); return NULL; }
    if (jsonl) {
        p->names = (uint8_t **)calloc(p->n, sizeof *p->names); p->nlen = (uint32_t *)calloc(p->n, sizeof *p->nlen);
        for (uint32_t k = 0; k < p->n; k++) { p->names[k] = p->j.cs[k].name; p->nlen[k] = p->j.cs[k].nl; }
    }
    p->as = (uint8_t *)calloc(p->n, 1);
    for (uint32_t k = 0; k < p->n; k++) p->as[k] = (uint8_t)(jsonl ? jsonl_as(p->j.cs[k].kinds) : CONV_OWN);
    w5p_again(p);
    return p;
}
/* 1: the next rows, 0: that was all, -1. as: NULL: every column by itself. out: n places; a column that is skipped stays empty. Its memory is in keep, the names are in p */
static int w5p_next(W5Pieces *p, const uint8_t *as, W5In *out, uint64_t *rows, W5Keep *keep, char *err, size_t errlen) {
    if (!as) as = p->as;
    memset(out, 0, p->n * sizeof *out);
    for (*rows = 0; p->at < p->m.n && !*rows;) if ((p->jsonl ? w5p_jsonl : w5p_csv)(p, as, out, keep, rows, err, errlen)) return -1;      /* a piece of empty lines has no rows */
    p->row += *rows;
    return *rows != 0;
}
/* every column with its first value (some 1) or without rows, in its own type */
static void w5p_like(const W5Pieces *p, int some, W5In *out, W5Keep *keep) {
    for (uint32_t k = 0; k < p->n; k++) {
        const Cells *f = &p->first[k]; Cells c = {0};
        if (some) cell(&c, f->bytes.p, f->rows ? f->bytes.n : 0, !f->rows);
        if (p->jsonl) jsonl_make(&c, p->as[k], &p->type[k], p->names[k], p->nlen[k], &out[k], keep); else conv_make(&c, &p->type[k], p->names[k], p->nlen[k], &out[k], keep);
    }
}
