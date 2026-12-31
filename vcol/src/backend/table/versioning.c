/* table/versioning.c: versions of a table: what is kept, how it is stored, read, compared and brought back. Part of vcol.c, which includes it.
 *
 * THE RULE. Every change says itself, with W5Write.versioned, whether the values it replaces are kept. 0, the default: they are gone for good, nothing keeps them in secret.
 * 1: they become a version, numbered from 1 up, with a time and, if given, a label. A scope says which of the touched cells are kept; without one it is all of them.
 * A saved scope never acts by itself. Asking for a value that was not kept is an error ("not kept"), never a guess. This is about versions of the DATA in a file;
 * the version of the file format is the trailer version and the footer version (.dmp/SPEC.md).
 *
 * IN THE FILE (SPEC 15.4 and 19.13, trailer version 6, in older files 4)
 *     [ data segments ][ change images ][ history images ][ list | trailer ]
 *     change image    flag 1. What an update, delete, insert, append, new or dropped column did. Appended, so nothing in the file moves; the trailer makes it count
 *     history image   flag 2. Old values of versioned changes, written by a fold
 *     vcol.change     the record in every image: kind, what, version, time, label, scope, and the rows it is about
 *
 * READING plays that log over the data: forwards for what the table is now, backwards for what it was. The result (W5Over in internal.h) is a list of runs of stored rows,
 * and for every column the cells that come from an image. table/box.c opens a table with ov_open and reads through ov_pieces and ov_fetch.
 *
 * WRITING. table/edit.c makes the change; what a version keeps of it is decided here (scope_of, scope_mask). A fold writes the current table again as one segment
 * and puts the old values into history images, each one whole or as its difference from the next newer value, whichever is smaller, with at most OLD_RUN
 * differences in a row. Rows have ids that are given once and never used again, so versions can be compared and brought back after rows have moved.
 *
 *     1 reading     the log, runs and cells, differences, searching in old values
 *     2 row ids     3 scopes     4 the fold: old values and history images
 *     5 for callers w5_versions, w5_versions_drop, w5_versions_pack, w5_scope_save/drop, w5_scopes, w5_diff, w5_restore, w5set_version, w5set_kept, w5set_row_ids */

/* ---------------------------------------------------------------- changes and versions (SPEC section 15.4)
 * A file with changes holds, besides its data segments, small images that say what was changed (flag 1: a change not yet folded in, flag 2: history).
 * Together with the data segments added later they are a log. Rows are named by their number in the table as it was when the change was made, so the log can
 * be played forwards over the data (changes) or backwards (history). What a reader sees is then: runs of stored rows, and for every column the cells that
 * come from somewhere else than its stored rows. Stored rows are numbered as in the data segments; rows that are only in an image get numbers after them. */

static inline W5R *w5set_home(const W5Many *s, uint32_t col, uint32_t *lc) {   /* a segment that has the column: its name, type and settings */
    (void)sub_of(s, &col);
    if (s->col_group[col] != OV_NOGROUP) { *lc = s->col_local[col]; return s->gf[s->col_group[col]][0]; }
    const OvCol *c = &s->ov->col[s->ov_col[col]];
    *lc = c->hlc;
    return s->ov->xr[c->hseg];
}

static inline int64_t ov_get(const WJDoc *d, int64_t o, const char *key) {
    if (o < 0 || d->node[o].t != WJ_OBJ) return -1;
    uint64_t *k, *v, l = strlen(key);
    uint32_t m = wj_items(d, (uint64_t)o, &k, &v);
    int64_t got = -1;
    for (uint32_t j = 0; j < m; j++) if (d->node[k[j]].v.s.b == l && !memcmp(d->text + d->node[k[j]].v.s.a, key, l)) got = (int64_t)v[j];
    free(k); free(v);
    return got;
}
static inline uint64_t ov_int(const WJDoc *d, int64_t o, const char *key) { int64_t x = ov_get(d, o, key); return x >= 0 && d->node[x].t == WJ_INT && d->node[x].v.i > 0 ? (uint64_t)d->node[x].v.i : 0; }
static inline int ov_is(const WJDoc *d, int64_t x, const char *t) { return x >= 0 && d->node[x].t == WJ_STR && d->node[x].v.s.b == strlen(t) && !memcmp(d->text + d->node[x].v.s.a, t, strlen(t)); }
/* the record of an image, parsed -> its root, or -1 */
static inline int64_t ov_meta(const W5R *r, WJDoc *d) {
    for (uint32_t q = 0; q < w5r_next(r); q++) {
        const uint8_t *nm, *dt; uint32_t nl; int64_t c; int cr, fo; uint64_t dl;
        w5r_ext(r, q, &nm, &nl, &c, &cr, &fo, &dt, &dl);
        if (nl == 11 && !memcmp(nm, "vcol.change", 11)) { int64_t x = wj_parse(d, dt, dl); return x >= 0 && d->node[x].t == WJ_OBJ ? x : -1; }
    }
    return -1;
}
static inline int64_t ov_rec(const W5Over *o, const OvLog *e, WJDoc *d) {
    if (!e->rec) return ov_meta(o->xr[e->xr], d);
    int64_t x = wj_parse(d, e->rec, e->reclen);
    return x >= 0 && d->node[x].t == WJ_OBJ ? x : -1;
}
static int ov_u64s(W5R *r, uint32_t col, uint64_t start, uint64_t count, uint64_t **out, uint64_t *n, char *err, size_t errlen) {
    W5Val v;
    if (w5r_values(r, col, start, count, &v, err, errlen)) return -1;
    if (v.kind != W5V_NUMBERS || v.k != 'u' || v.w != 8 || v.valid) { w5v_free(&v); return box_fail(err, errlen, "bad change image"); }
    *out = (uint64_t *)v.data; *n = v.rows; v.data = NULL;
    w5v_free(&v);
    return 0;
}
/* the rows a change names: numbers in rising order, below `rows` */
static int ov_positions(const W5Over *o, const OvLog *e, const WJDoc *d, int64_t m, uint64_t rows, uint64_t **out, uint64_t *n, char *err, size_t errlen) {
    if (ov_get(d, m, "dummy") >= 0) { *out = (uint64_t *)box_xmalloc(8); *n = 0; return 0; }
    uint32_t nl;
    W5R *r = o->xr[e->xr];
    const uint8_t *nm = w5r_name(r, 0, &nl);
    if (nl != 10 || memcmp(nm, "vcol.c.row", 10)) return box_fail(err, errlen, "bad change image");
    if (ov_u64s(r, 0, e->at, e->rows, out, n, err, errlen)) return -1;
    for (uint64_t q = 0; q < *n; q++) if ((*out)[q] >= rows || (q && (*out)[q] <= (*out)[q - 1])) { free(*out); *out = NULL; *n = 0; return box_fail(err, errlen, "a change names rows that are not there"); }
    return 0;
}

static inline void ov_run_put(OvRun **r, uint64_t *n, uint64_t *cap, uint64_t phys, uint64_t len) {
    if (!len) return;
    if (*n && (*r)[*n - 1].phys + (*r)[*n - 1].n == phys) { (*r)[*n - 1].n += len; return; }
    if (*n == *cap) { *cap = *cap * 2 + 16; *r = (OvRun *)realloc(*r, *cap * sizeof **r); if (!*r) abort(); }
    (*r)[*n].phys = phys; (*r)[*n].n = len; (*r)[*n].view = *n ? (*r)[*n - 1].view + (*r)[*n - 1].n : 0; (*n)++;
}
static inline void ov_locate(const W5Over *o, const uint64_t *pos, uint64_t n, uint64_t *phys) {
    uint64_t k = 0;
    for (uint64_t q = 0; q < n; q++) { while (o->run[k].view + o->run[k].n <= pos[q]) k++; phys[q] = o->run[k].phys + (pos[q] - o->run[k].view); }
}
static void ov_take_out(W5Over *o, const uint64_t *pos, uint64_t n) {
    OvRun *r = NULL; uint64_t nr = 0, cap = 0, q = 0;
    for (uint64_t k = 0; k < o->nrun; k++) {
        uint64_t at = o->run[k].view, end = at + o->run[k].n, ph = o->run[k].phys - at;
        while (q < n && pos[q] < end) { ov_run_put(&r, &nr, &cap, ph + at, pos[q] - at); at = pos[q] + 1; q++; }
        ov_run_put(&r, &nr, &cap, ph + at, end - at);
    }
    free(o->run); o->run = r; o->nrun = nr; o->rows -= n;
}
/* new rows, numbered from phys on, at these positions of the longer table */
static void ov_put_in(W5Over *o, const uint64_t *pos, uint64_t n, uint64_t phys) {
    OvRun *r = NULL; uint64_t nr = 0, cap = 0, k = 0, used = 0, at = 0, rows = o->rows + n, q = 0;
    while (at < rows) {
        if (q < n && pos[q] == at) { ov_run_put(&r, &nr, &cap, phys + q, 1); q++; at++; continue; }
        uint64_t len = o->run[k].n - used, room = (q < n ? pos[q] : rows) - at;
        if (len > room) len = room;
        ov_run_put(&r, &nr, &cap, o->run[k].phys + used, len);
        used += len; at += len;
        if (used == o->run[k].n) { k++; used = 0; }
    }
    free(o->run); o->run = r; o->nrun = nr; o->rows = rows;
}
static void ov_cut(W5Over *o, uint64_t n) {                          /* the last n rows go */
    o->rows -= n;
    while (n) { OvRun *l = &o->run[o->nrun - 1]; if (l->n > n) { l->n -= n; n = 0; } else { n -= l->n; o->nrun--; } }
}
static inline void ov_cell(OvCol *c, uint64_t phys, uint32_t seg, uint32_t lc, uint64_t at) {
    if (c->n == c->cap) { c->cap = c->cap * 2 + 64; c->c = (OvCell *)realloc(c->c, c->cap * sizeof *c->c); if (!c->c) abort(); }
    c->c[c->n++] = (OvCell){phys, at, seg, lc};
}
static inline OvCol *ov_new_col(W5Over *o) { o->col = (OvCol *)realloc(o->col, (o->ncol + 1) * sizeof *o->col); if (!o->col) abort(); memset(&o->col[o->ncol], 0, sizeof *o->col); return &o->col[o->ncol++]; }
static inline const uint8_t *ov_col_name(const W5Many *s, const OvCol *c, uint32_t *nl) { return c->grp != OV_NOGROUP ? w5r_name(s->gf[c->grp][0], c->lc, nl) : w5r_name(s->ov->xr[c->hseg], c->hlc, nl); }
static inline int ov_in_list(const WJDoc *d, int64_t a, const uint8_t *nm, uint32_t nl) {
    if (a < 0 || d->node[a].t != WJ_ARR) return 0;
    uint64_t c = (uint64_t)a + 1;
    for (uint32_t k = 0; k < d->node[a].n; k++, c = wj_next(d, c)) if (d->node[c].t == WJ_STR && d->node[c].v.s.b == nl && !memcmp(d->text + d->node[c].v.s.a, nm, nl)) return 1;
    return 0;
}
/* a column of an image, if the change e has it: a packed image has the columns of all its changes */
static inline int64_t ov_has_col(const W5Over *o, const OvLog *e, const WJDoc *d, int64_t m, const uint8_t *nm, uint32_t nl) {
    int64_t c = w5r_find_name(o->xr[e->xr], nm, nl);
    return c >= 0 && e->rec && !ov_in_list(d, ov_get(d, m, "cols"), nm, nl) ? -1 : c;
}
/* the column of a change with the old or new values of column nm (-1: none; with OV_OLD: as differences), and its set mask (NULL: every row) */
static int ov_image_col(const W5Over *o, const OvLog *e, const WJDoc *d, int64_t rec, const uint8_t *nm, uint32_t nl, int64_t *lc, uint8_t **mask, char *err, size_t errlen) {
    char *t = (char *)box_xmalloc(nl + 10);
    memcpy(t, "vcol.set.", 9); memcpy(t + 9, nm, nl);
    *mask = NULL;
    *lc = ov_has_col(o, e, d, rec, nm, nl);
    int64_t m = ov_has_col(o, e, d, rec, (const uint8_t *)t, nl + 9);
    if (*lc < 0 && e->hist && e->kind == OV_UPDATE) { memcpy(t, "vcol.old.", 9); *lc = ov_has_col(o, e, d, rec, (const uint8_t *)t, nl + 9); if (*lc >= 0) *lc |= OV_OLD; }
    free(t);
    if (m < 0) return 0;
    W5Val v;
    if (w5r_values(o->xr[e->xr], (uint32_t)m, e->at, e->rows, &v, err, errlen)) return -1;
    if (v.kind != W5V_NUMBERS || v.w != 1 || v.valid) { w5v_free(&v); return box_fail(err, errlen, "bad change image"); }
    *mask = v.data; v.data = NULL; w5v_free(&v);
    return 0;
}
/* every column a list of names in the record names: hidden or shown again */
static inline void ov_hide(W5Many *s, const WJDoc *d, int64_t list) {
    for (uint32_t k = 0; k < s->ov->ncol; k++) { uint32_t nl; const uint8_t *nm; if (s->ov->col[k].hidden) continue; nm = ov_col_name(s, &s->ov->col[k], &nl); if (ov_in_list(d, list, nm, nl)) s->ov->col[k].hidden = 1; }
}
/* cells of an image for these stored rows: of every shown column that the image has (or, whole: of every shown column; those without a value are lost) */
static int ov_cells(W5Many *s, const OvLog *e, const WJDoc *d, int64_t m, const uint64_t *phys, uint64_t n, int whole, char *err, size_t errlen) {
    W5Over *o = s->ov;
    int64_t lost = ov_get(d, m, "lost");
    for (uint32_t k = 0; k < o->ncol; k++) {
        if (o->col[k].hidden) continue;
        uint32_t nl; int64_t lc; uint8_t *mask;
        const uint8_t *nm = ov_col_name(s, &o->col[k], &nl);
        if (ov_image_col(o, e, d, m, nm, nl, &lc, &mask, err, errlen)) return -1;
        if (lc >= 0) for (uint64_t q = 0; q < n; q++) { if (mask && !mask[q]) ov_cell(&o->col[k], phys[q], OV_LOST, 0, 0); else ov_cell(&o->col[k], phys[q], e->xr, (uint32_t)lc, e->at + q); }
        else if (whole || ov_in_list(d, lost, nm, nl)) for (uint64_t q = 0; q < n; q++) ov_cell(&o->col[k], phys[q], OV_LOST, 0, 0);
        free(mask);
    }
    return 0;
}
static inline uint64_t ov_ghosts(W5Over *o, const OvLog *e, uint64_t n) {
    o->ghost = realloc(o->ghost, (o->nghost + 1) * sizeof *o->ghost);
    if (!o->ghost) abort();
    uint64_t p = o->nphys;
    o->ghost[o->nghost].phys = p; o->ghost[o->nghost].n = n; o->ghost[o->nghost].seg = e->xr; o->ghost[o->nghost].at = e->at; o->nghost++;
    o->nphys += n;
    return p;
}
static inline void ov_add_group(W5Over *o, const W5Many *s, uint32_t g) { for (uint32_t c = 0; c < w5r_ncols(s->gf[g][0]); c++) { OvCol *n = ov_new_col(o); n->grp = g; n->lc = c; } }

/* one entry of the log, forwards */
static int ov_forward(W5Many *s, const OvLog *e, char *err, size_t errlen) {
    W5Over *o = s->ov;
    if (e->xr == OV_BASE) {
        if (e->kind == OV_ADD) ov_add_group(o, s, e->grp);
        else { uint64_t cap = o->nrun; ov_run_put(&o->run, &o->nrun, &cap, e->phys, e->n); o->rows += e->n; }
        return 0;
    }
    if (e->kind == OV_APPEND || e->kind == OV_ADD || e->kind == OV_SCOPES) return 0;       /* a note only: the data segment after it does it */
    W5R *x = o->xr[e->xr];
    WJDoc d; wj_init(&d);
    int64_t m = ov_rec(o, e, &d);
    uint64_t *pos = NULL, n = 0;
    int rc = -1;
    if (m < 0) { box_fail(err, errlen, "bad change image"); goto out; }
    if (e->kind == OV_DROP) { ov_hide(s, &d, ov_get(&d, m, "names")); rc = 0; goto out; }
    if (e->kind == OV_INSERT) {
        if (ov_positions(o, e, &d, m, o->rows + e->rows, &pos, &n, err, errlen)) goto out;
        uint64_t p = ov_ghosts(o, e, n), *ph = (uint64_t *)box_xmalloc(n * 8 + 8);
        for (uint64_t q = 0; q < n; q++) ph[q] = p + q;
        ov_put_in(o, pos, n, p);
        rc = ov_cells(s, e, &d, m, ph, n, 1, err, errlen);
        free(ph);
        goto out;
    }
    if (ov_positions(o, e, &d, m, o->rows, &pos, &n, err, errlen)) goto out;
    if (e->kind == OV_DELETE) { ov_take_out(o, pos, n); rc = 0; goto out; }
    uint64_t *ph = (uint64_t *)box_xmalloc(n * 8 + 8);
    ov_locate(o, pos, n, ph);
    /* the new values stand under the names of their columns; "vcol.set" masks and "lost" say what a version keeps and are not for this direction */
    rc = 0;
    for (uint32_t k = 0; k < o->ncol; k++) {
        if (o->col[k].hidden) continue;
        uint32_t nl;
        const uint8_t *nm = ov_col_name(s, &o->col[k], &nl);
        int64_t lc = w5r_find_name(x, nm, nl);
        if (lc >= 0) for (uint64_t q = 0; q < n; q++) ov_cell(&o->col[k], ph[q], e->xr, (uint32_t)lc, q);
    }
    free(ph);
out:
    free(pos); wj_free(&d);
    return rc;
}
/* one entry of history, backwards */
static int ov_backward(W5Many *s, const OvLog *e, char *err, size_t errlen) {
    W5Over *o = s->ov;
    if (e->kind == OV_SCOPES) return 0;
    W5R *x = o->xr[e->xr];
    WJDoc d; wj_init(&d);
    int64_t m = ov_rec(o, e, &d);
    uint64_t *pos = NULL, n = 0, *ph = NULL;
    int rc = -1;
    if (m < 0) { box_fail(err, errlen, "bad history image"); goto out; }
    switch (e->kind) {
    case OV_APPEND: if (e->n > o->rows) { box_fail(err, errlen, "bad history image"); goto out; } ov_cut(o, e->n); rc = 0; goto out;
    case OV_ADD: ov_hide(s, &d, ov_get(&d, m, "names")); rc = 0; goto out;
    case OV_INSERT: if (ov_positions(o, e, &d, m, o->rows, &pos, &n, err, errlen)) goto out; ov_take_out(o, pos, n); rc = 0; goto out;
    case OV_DELETE: {
        if (ov_positions(o, e, &d, m, o->rows + e->rows, &pos, &n, err, errlen)) goto out;
        uint64_t p = ov_ghosts(o, e, n);
        ph = (uint64_t *)box_xmalloc(n * 8 + 8);
        for (uint64_t q = 0; q < n; q++) ph[q] = p + q;
        ov_put_in(o, pos, n, p);
        rc = ov_cells(s, e, &d, m, ph, n, 1, err, errlen);
        goto out;
    }
    case OV_UPDATE:
        if (ov_positions(o, e, &d, m, o->rows, &pos, &n, err, errlen)) goto out;
        ph = (uint64_t *)box_xmalloc(n * 8 + 8);
        ov_locate(o, pos, n, ph);
        rc = ov_cells(s, e, &d, m, ph, n, 0, err, errlen);
        goto out;
    case OV_DROP: {                                                  /* the image holds the whole column; none of it kept: the column does not come back */
        if (ov_positions(o, e, &d, m, o->rows, &pos, &n, err, errlen)) goto out;
        ph = (uint64_t *)box_xmalloc(n * 8 + 8);
        ov_locate(o, pos, n, ph);
        for (uint32_t c = 0; c < w5r_ncols(x); c++) {
            uint32_t nl; int64_t lc; uint8_t *mask;
            const uint8_t *nm = w5r_name(x, c, &nl);
            if (nl >= 5 && !memcmp(nm, "vcol.", 5) && !ov_in_list(&d, ov_get(&d, m, "names"), nm, nl)) continue;
            if (e->rec && !ov_in_list(&d, ov_get(&d, m, "cols"), nm, nl)) continue;
            if (n != o->rows) { box_fail(err, errlen, "bad history image"); goto out; }
            if (ov_image_col(o, e, &d, m, nm, nl, &lc, &mask, err, errlen)) goto out;
            OvCol *k = ov_new_col(o);
            k->grp = OV_NOGROUP; k->hseg = e->xr; k->hlc = c;
            for (uint64_t q = 0; q < n; q++) { if (mask && !mask[q]) ov_cell(k, ph[q], OV_LOST, 0, 0); else ov_cell(k, ph[q], e->xr, c, e->at + q); }
            free(mask);
        }
        rc = 0;
        goto out;
    }
    }
    box_fail(err, errlen, "bad history image");
out:
    free(pos); free(ph); wj_free(&d);
    return rc;
}
/* cells that changes from entry `from` on overwrite or remove, and that the first of these changes did not keep, are lost to the table as it was before */
typedef struct { uint64_t phys; uint32_t kept, no; } OvTouch;
static int cmp_touch(const void *a, const void *b) { const OvTouch *x = a, *y = b; return x->phys < y->phys ? -1 : x->phys > y->phys ? 1 : x->no < y->no ? -1 : x->no > y->no; }
static int ov_mark_lost(W5Many *s, uint32_t from, char *err, size_t errlen) {
    W5Over *o = s->ov, sim = *o;
    uint32_t nc = o->ncol;
    OvTouch **t = (OvTouch **)box_xcalloc((nc + 1) * sizeof *t);
    uint64_t *tn = (uint64_t *)box_xcalloc((nc + 1) * 8), *tc = (uint64_t *)box_xcalloc((nc + 1) * 8);
    uint8_t *gone = (uint8_t *)box_xcalloc(nc + 1);
    sim.run = (OvRun *)box_xmalloc((o->nrun + 1) * sizeof *sim.run);
    memcpy(sim.run, o->run, o->nrun * sizeof *sim.run);
    int rc = -1;
    uint32_t no = 0;
    for (uint32_t i = from; i < o->nlog; i++) {
        const OvLog *e = &o->log[i];
        no++;
        if (e->xr == OV_BASE) { if (e->kind == OV_APPEND) { uint64_t cap = sim.nrun; ov_run_put(&sim.run, &sim.nrun, &cap, e->phys, e->n); sim.rows += e->n; } continue; }
        if (e->kind == OV_APPEND || e->kind == OV_ADD || e->kind == OV_SCOPES) continue;
        WJDoc d; wj_init(&d);
        int64_t m = ov_rec(o, e, &d);
        uint64_t *pos = NULL, n = 0, *ph = NULL;
        if (m < 0) { wj_free(&d); box_fail(err, errlen, "bad change image"); goto out; }
        if (e->kind == OV_INSERT) {
            if (ov_positions(o, e, &d, m, sim.rows + e->rows, &pos, &n, err, errlen)) { wj_free(&d); goto out; }
            ov_put_in(&sim, pos, n, sim.nphys); sim.nphys += n;
            free(pos); wj_free(&d);
            continue;
        }
        if (e->kind != OV_DROP || ov_get(&d, m, "dummy") < 0) {
            if (ov_positions(o, e, &d, m, sim.rows, &pos, &n, err, errlen)) { wj_free(&d); goto out; }
            ph = (uint64_t *)box_xmalloc(n * 8 + 8);
            ov_locate(&sim, pos, n, ph);
        }
        int64_t lost = ov_get(&d, m, "lost"), names = ov_get(&d, m, "names");
        for (uint32_t k = 0; k < nc; k++) {
            if (o->col[k].hidden || gone[k]) continue;
            uint32_t nl; int64_t lc; uint8_t *mask = NULL;
            const uint8_t *nm = ov_col_name(s, &o->col[k], &nl);
            if (e->kind == OV_DROP && !ov_in_list(&d, names, nm, nl)) continue;
            if (ov_image_col(o, e, &d, m, nm, nl, &lc, &mask, err, errlen)) { free(pos); free(ph); wj_free(&d); goto out; }
            if (e->kind == OV_UPDATE && lc < 0) { free(mask); continue; }
            int keep = e->ver && !ov_in_list(&d, lost, nm, nl);
            if (e->kind == OV_DROP) { gone[k] = 1; if (!keep) { o->col[k].hidden = 1; free(mask); continue; } if (!mask) continue; }
            if (tn[k] + n > tc[k]) { tc[k] = (tn[k] + n) * 2; t[k] = (OvTouch *)realloc(t[k], tc[k] * sizeof **t); if (!t[k]) abort(); }
            for (uint64_t q = 0; q < n; q++) t[k][tn[k]++] = (OvTouch){ph[q], keep && (!mask || mask[q]), no};
            free(mask);
        }
        if (e->kind == OV_DELETE) ov_take_out(&sim, pos, n);
        free(pos); free(ph); wj_free(&d);
    }
    for (uint32_t k = 0; k < nc; k++) {
        if (tn[k]) qsort(t[k], tn[k], sizeof **t, cmp_touch);
        for (uint64_t q = 0; q < tn[k]; q++) if ((!q || t[k][q].phys != t[k][q - 1].phys) && !t[k][q].kept) ov_cell(&o->col[k], t[k][q].phys, OV_LOST, 1, 0);      /* 1: lost only once the waiting changes are folded in */
    }
    rc = 0;
out:
    for (uint32_t k = 0; k < nc; k++) free(t[k]);
    free(t); free(tn); free(tc); free(gone); free(sim.run);
    return rc;
}
/* cells sorted by row; of several for one row the one added last */
static void ov_settle(OvCol *c, int keep_all) {
    int up = 1;
    for (uint64_t q = 0; q < c->n; q++) { keep_all |= c->c[q].seg != OV_LOST && (c->c[q].lc & OV_OLD); if (q) up &= c->c[q - 1].phys < c->c[q].phys; }
    if (!up) {
        OvCell *a = c->c, *b = (OvCell *)box_xmalloc(c->n * sizeof *b);   /* a stable merge sort */
        for (uint64_t w = 1; w < c->n; w *= 2) {
            for (uint64_t lo = 0; lo < c->n; lo += 2 * w) {
                uint64_t m = lo + w < c->n ? lo + w : c->n, hi = lo + 2 * w < c->n ? lo + 2 * w : c->n, i = lo, j = m, at = lo;
                while (i < m || j < hi) b[at++] = j >= hi || (i < m && a[i].phys <= a[j].phys) ? a[i++] : a[j++];
            }
            OvCell *x = a; a = b; b = x;
        }
        free(b);
        c->c = a; c->cap = c->n;
    }
    if (keep_all && c->n) { c->all = (OvCell *)box_xmalloc(c->n * sizeof *c->all); memcpy(c->all, c->c, c->n * sizeof *c->all); c->nall = c->n; }
    uint64_t m = 0;
    if (!up) { for (uint64_t q = 0; q < c->n; q++) if (q + 1 == c->n || c->c[q + 1].phys != c->c[q].phys) c->c[m++] = c->c[q]; c->n = m; }
}
static const OvRun *g_ov_sort;                                       /* qsort has no context; the opener holds ov_sort_lock */
static pthread_mutex_t ov_sort_lock = PTHREAD_MUTEX_INITIALIZER;
static int cmp_inv(const void *a, const void *b) { uint64_t x = g_ov_sort[*(const uint32_t *)a].phys, y = g_ov_sort[*(const uint32_t *)b].phys; return x < y ? -1 : x > y; }

static void ov_free(W5Over *o) {
    if (!o) return;
    for (uint32_t k = 0; k < o->nx; k++) w5r_close(o->xr[k]);
    for (uint32_t k = 0; k < o->nown; k++) w5set_close(o->own[k]);
    for (uint32_t k = 0; k < o->ncol; k++) { free(o->col[k].c); free(o->col[k].all); }
    for (uint32_t k = 0; k < o->nlog; k++) free(o->log[k].rec);
    free(o->own); free(o->xr); free(o->xoff); free(o->xlen); free(o->xhist); free(o->log); free(o->run); free(o->inv); free(o->col); free(o->ghost); free(o);
}
/* reads the log of a version 4 trailer and shows the table as it is now (version 0, entry -1), as it was before change `version`, or before entry `entry`;
   entry -2 - i: before entry i, but as it can be read once all waiting changes are folded in */
static int ov_open(W5Many *s, const W5Trailer *t, uint64_t version, int64_t entry, char *err, size_t errlen) {
    W5Over *o = s->ov = (W5Over *)box_xcalloc(sizeof *o);
    uint32_t nf = 0;
    for (uint32_t k = 0; k < t->nseg; k++) nf += t->seg[k].flags != 0;
    o->xr = (W5R **)box_xcalloc((nf + 1) * sizeof *o->xr);
    o->xoff = (uint64_t *)box_xcalloc((nf + 1) * 8); o->xlen = (uint64_t *)box_xcalloc((nf + 1) * 8); o->xhist = (uint8_t *)box_xcalloc(nf + 1);
    uint64_t room = (uint64_t)t->nseg + 1;
    o->log = (OvLog *)box_xcalloc(room * sizeof *o->log);
    o->prows = o->nphys = s->prows;
    uint32_t base = 0;                                               /* the segments before the first history image are the table that the history leads back from: one, or its pieces */
    for (uint32_t k = 0; k < t->nseg && !base; k++) if (t->seg[k].flags == 2) base = k;
    uint8_t *seen = (uint8_t *)box_xcalloc(t->ngroups + 1);
    uint64_t noted = 0, first_rows = 0, last_ver = 0;
    for (uint32_t k = 0; k < t->nseg; k++) {
        const W5Seg *g = &t->seg[k];
        OvLog *e = &o->log[o->nlog];
        if (!g->flags) {
            int fresh = !seen[g->group];
            seen[g->group] = 1;
            if (!k) { if (g->group || g->row_start) { free(seen); return box_fail(err, errlen, "bad order of segments"); } first_rows = g->nrows; continue; }
            if (k < base && !g->group) { if (g->row_start != first_rows) { free(seen); return box_fail(err, errlen, "bad order of segments"); } first_rows += g->nrows; continue; }      /* another piece of the same table */
            if (g->group && !fresh) continue;                        /* rows of another group: the segment of group 0 stands for them */
            if (g->group && g->row_start) { free(seen); return box_fail(err, errlen, "bad order of segments"); }
            e->kind = g->group ? OV_ADD : OV_APPEND; e->xr = OV_BASE; e->grp = g->group; e->n = g->nrows; e->phys = g->row_start; e->ver = noted;
            noted = 0; o->nlog++;
            continue;
        }
        W5R *x = seg_open(s, g, err, errlen);
        if (!x) { free(seen); return -1; }
        uint32_t xi = o->nx++;
        o->xr[xi] = x; o->xoff[xi] = g->off; o->xlen[xi] = g->len; o->xhist[xi] = g->flags == 2;
        WJDoc d; wj_init(&d);
        int64_t m = ov_meta(x, &d), ps = -1;
        int pack = m >= 0 && g->flags == 2 && ov_is(&d, ov_get(&d, m, "kind"), "pack"), bad = m < 0 || w5r_rows(x) != g->nrows;
        if (pack) { ps = ov_get(&d, m, "parts"); bad |= ps < 0 || d.node[ps].t != WJ_ARR || !d.node[ps].n; }
        uint64_t np = pack && !bad ? d.node[ps].n : 1, at = 0, c = (uint64_t)ps + 1;
        if (o->nlog + np + (t->nseg - k) > room) {
            room = (o->nlog + np + t->nseg) * 2;
            o->log = (OvLog *)realloc(o->log, room * sizeof *o->log);
            if (!o->log) abort();
            memset(o->log + o->nlog, 0, (room - o->nlog) * sizeof *o->log);
        }
        for (uint64_t p = 0; p < np && !bad; p++, c = pack ? wj_next(&d, c) : c) {
            int64_t r = pack ? (int64_t)c : m, kd = ov_get(&d, r, "kind");
            e = &o->log[o->nlog];
            for (uint32_t q = 1; q < sizeof ov_names / sizeof *ov_names; q++) if (ov_is(&d, kd, ov_names[q])) e->kind = (uint8_t)q;
            e->xr = xi; e->hist = g->flags == 2; e->ver = ov_int(&d, r, "version"); e->time = (int64_t)ov_int(&d, r, "time"); e->until = (int64_t)ov_int(&d, r, "until"); e->n = ov_int(&d, r, "rows");
            e->at = at; e->rows = pack ? ov_int(&d, r, "n") : w5r_rows(x);
            e->bytes = pack ? (uint64_t)((double)g->len * (double)(e->rows + 1) / (double)(w5r_rows(x) + np)) : g->len;
            if (e->rows > w5r_rows(x) - at) { bad = 1; break; }
            at += e->rows;
            if (pack) { WJBuf t2 = {0}; bad = wj_dump(&d, c, 0, &t2) != 0; e->rec = t2.p; e->reclen = t2.n; }
            bad |= !e->kind || (e->hist && o->nlog != o->nhist) || e->ver > INT64_MAX || (e->ver && e->ver < last_ver);
            if (e->ver) last_ver = e->ver;
            o->nhist += e->hist; o->nlog++;
            noted = !e->hist && ov_get(&d, r, "with") >= 0 ? e->ver : 0;
        }
        wj_free(&d);
        if (bad) { free(seen); return box_fail(err, errlen, "bad change image"); }
    }
    free(seen);
    int64_t stop = o->nlog;
    int lossy = version != 0;                                        /* as a reader of a version sees it: what no version keeps is lost */
    if (entry <= -2) { lossy = 1; o->keep_all = 1; entry = -2 - entry; }
    if (entry >= 0) stop = entry < (int64_t)o->nlog ? entry : o->nlog;
    if (version) {
        for (stop = 0; stop < (int64_t)o->nlog && o->log[stop].ver != version; stop++) {}
        if (stop == (int64_t)o->nlog) return box_fail(err, errlen, "no version %llu in this file", (unsigned long long)version);
    }
    o->at = (uint32_t)stop; o->version = version;
    uint64_t cap = 0;
    ov_run_put(&o->run, &o->nrun, &cap, 0, first_rows); o->rows = first_rows;
    ov_add_group(o, s, 0);
    for (uint32_t i = o->nhist; i < o->nlog && (int64_t)i < stop; i++) {
        if (ov_forward(s, &o->log[i], err, errlen)) return -1;
    }
    if (lossy) {
        if (ov_mark_lost(s, stop > o->nhist ? (uint32_t)stop : o->nhist, err, errlen)) return -1;
        for (int64_t i = (int64_t)o->nhist - 1; i >= stop; i--) if (ov_backward(s, &o->log[i], err, errlen)) return -1;
    }
    for (uint32_t k = 0; k < o->ncol; k++) ov_settle(&o->col[k], o->keep_all);
    if (o->nrun > 0xFFFFFFFEu) return box_fail(err, errlen, "too many changes");
    o->inv = (uint32_t *)box_xmalloc((o->nrun + 1) * 4);
    for (uint64_t k = 0; k < o->nrun; k++) o->inv[k] = (uint32_t)k;
    VCOL_LOCK(&ov_sort_lock, "sort");
    g_ov_sort = o->run;
    qsort(o->inv, o->nrun, 4, cmp_inv);
    VCOL_UNLOCK(&ov_sort_lock);
    s->rows = o->rows;
    return 0;
}
static inline uint64_t ov_run_of(const W5Over *o, uint64_t row) { uint64_t lo = 0, hi = o->nrun; while (hi - lo > 1) { uint64_t mid = lo + (hi - lo) / 2; if (o->run[mid].view <= row) lo = mid; else hi = mid; } return lo; }
static inline uint64_t ov_phys(const W5Over *o, uint64_t row) { const OvRun *r = &o->run[ov_run_of(o, row)]; return r->phys + (row - r->view); }
/* the row a reader sees a stored row as, -1: it is deleted */
static inline int64_t ov_view(const W5Over *o, uint64_t phys) {
    if (!o->nrun) return -1;
    uint64_t lo = 0, hi = o->nrun;
    while (hi - lo > 1) { uint64_t mid = lo + (hi - lo) / 2; if (o->run[o->inv[mid]].phys <= phys) lo = mid; else hi = mid; }
    const OvRun *r = &o->run[o->inv[lo]];
    return phys >= r->phys && phys < r->phys + r->n ? (int64_t)(r->view + (phys - r->phys)) : -1;
}
static inline uint64_t ov_cell_from(const OvCol *c, uint64_t phys) { uint64_t lo = 0, hi = c->n; while (lo < hi) { uint64_t mid = lo + (hi - lo) / 2; if (c->c[mid].phys < phys) lo = mid + 1; else hi = mid; } return lo; }
static inline const OvCell *ov_cell_at(const OvCol *c, uint64_t phys) { uint64_t k = ov_cell_from(c, phys); return k < c->n && c->c[k].phys == phys ? &c->c[k] : NULL; }

/* the place of a cell among all cells of its column, the next newer cell of the same row, -1: the stored row itself */
static inline uint64_t ov_all_of(const OvCol *c, const OvCell *x) {
    uint64_t lo = 0, hi = c->nall;
    while (lo < hi) { uint64_t mid = lo + (hi - lo) / 2; if (c->all[mid].phys < x->phys) lo = mid + 1; else hi = mid; }
    while (lo + 1 < c->nall && !(c->all[lo].seg == x->seg && c->all[lo].lc == x->lc && c->all[lo].at == x->at)) lo++;
    return lo;
}
static inline int64_t ov_newer(const OvCol *c, uint64_t i) {
    uint64_t p = c->all[i].phys;
    while (i-- > 0 && c->all[i].phys == p) if (c->all[i].seg != OV_LOST || !c->all[i].lc) return (int64_t)i;
    return -1;
}

/* where rows of a column are stored: pieces in the order they are read in, each a run of rows of the data segments or of one image */

static inline void ov_piece(OvPieces *q, uint32_t seg, uint32_t lc, uint64_t at, uint64_t n, uint64_t to) {
    if (q->n) { OvPiece *l = &q->p[q->n - 1]; if (l->seg == seg && l->lc == lc && l->at + l->n == at) { l->n += n; return; } }
    if (q->n == q->cap) { q->cap = q->cap * 2 + 16; q->p = (OvPiece *)realloc(q->p, q->cap * sizeof *q->p); if (!q->p) abort(); }
    q->p[q->n++] = (OvPiece){seg, lc, at, n, to};
}
static int ov_pieces(const W5Many *s, uint32_t col, uint64_t start, uint64_t count, uint64_t to, OvPieces *q, char *err, size_t errlen) {
    if (!count) return 0;
    if (!s->ov) { ov_piece(q, OV_BASE, 0, start, count, to); return 0; }
    const W5Over *o = s->ov;
    const OvCol *c = &o->col[s->ov_col[col]];
    for (uint64_t k = ov_run_of(o, start); count; k++) {
        uint64_t off = start - o->run[k].view, len = o->run[k].n - off, ph = o->run[k].phys + off;
        if (len > count) len = count;
        start += len; count -= len;
        uint64_t end = ph + len, x = c->n ? ov_cell_from(c, ph) : 0;
        while (ph < end) {
            uint64_t next = x < c->n && c->c[x].phys < end ? c->c[x].phys : end;
            if (next > ph) {
                if (ph >= o->prows || c->grp == OV_NOGROUP) goto lost;
                ov_piece(q, OV_BASE, 0, ph, next - ph, to); to += next - ph; ph = next;
            }
            if (ph < end) {
                if (c->c[x].seg == OV_LOST) goto lost;
                if (c->c[x].lc & OV_OLD) ov_piece(q, OV_DIFF, 0, ov_all_of(c, &c->c[x]), 1, to);
                else ov_piece(q, c->c[x].seg, c->c[x].lc, c->c[x].at, 1, to);
                to++; ph++; x++;
            }
        }
    }
    return 0;
lost: {
        uint32_t nl; const uint8_t *nm = w5set_col_name(s, col, &nl);
        return box_fail(err, errlen, "column '%.*s': version %llu asks for old values that were not kept", (int)(nl > 100 ? 100 : nl), nm, (unsigned long long)o->version);
    }
}
static int base_rows(W5Many *s, uint32_t grp, uint32_t lcol, const SubCol *u, uint64_t start, uint64_t count, W5Val *out, char *err, size_t errlen);
static int cmp_piece(const void *a, const void *b) {
    const OvPiece *x = a, *y = b;
    if (x->seg != y->seg) return x->seg < y->seg ? 1 : -1;            /* the data segments first */
    if (x->lc != y->lc) return x->lc < y->lc ? -1 : 1;
    if (x->at != y->at) return x->at < y->at ? -1 : 1;
    return x->to < y->to ? -1 : x->to > y->to;
}
static int cmp_pick_to(const void *a, const void *b) { const OvPiece *x = a, *y = b; return x->to < y->to ? -1 : x->to > y->to; }

/* ---- old values as differences from the next newer value (SPEC section 19.13): of numbers new - old in wrapping integers, of floats and bools the bits that differ, of
 * texts, documents and files a list of copied and new bytes, of arrays the elements as of numbers. Where the newer value is null, or an array has another shape, the
 * old value itself. Labels are always kept whole. */
static inline uint64_t old_get(const uint8_t *p, int w) { uint64_t x = 0; memcpy(&x, p, (size_t)w); return x; }      /* the low w bytes decide, on any machine we run on */
/* a = b - a, or a = a ^ b: the same step makes and undoes a difference */
static void old_mix(uint8_t *a, const uint8_t *b, uint64_t n, int w, int bits) {
    if (bits) { for (uint64_t k = 0; k < n * (uint64_t)w; k++) a[k] ^= b[k]; return; }
    for (uint64_t k = 0; k < n; k++) { uint64_t x = old_get(b + k * (uint64_t)w, w) - old_get(a + k * (uint64_t)w, w); memcpy(a + k * (uint64_t)w, &x, (size_t)w); }
}
static inline int old_width(const W5Val *v) { return v->kind == W5V_CHAR ? 4 : v->kind == W5V_DATETIME || v->kind == W5V_DECIMAL ? 8 : v->w; }
/* a (values or differences) and the newer values b, of one row each -> differences or values, in place. 0 when the two do not go together */
static int old_mix_val(W5Val *a, const W5Val *b) {
    if (a->rows != b->rows || a->kind != b->kind) return 0;
    if (a->kind == W5V_CLIPS) return old_mix_val(a->video, b->video) && old_mix_val(a->audio, b->audio);
    int w = old_width(b), bits = b->k == 'f' || b->k == 'b';
    if (w != 1 && w != 2 && w != 4 && w != 8) return 0;
    if (a->kind == W5V_ARRAY) {
        if (a->w != w || a->ndim != b->ndim) return 0;
        uint64_t *x = varr_starts(a), *y = varr_starts(b);
        for (uint64_t r = 0; r < a->rows; r++) {
            if ((a->valid && !a->valid[r]) || (b->valid && !b->valid[r])) continue;
            if (memcmp(a->fixed ? a->shape : a->shapes + r * a->ndim, b->fixed ? b->shape : b->shapes + r * b->ndim, a->ndim * 4)) continue;
            old_mix(a->data + x[r] * (uint64_t)w, b->data + y[r] * (uint64_t)w, x[r + 1] - x[r], w, bits);
        }
        free(x); free(y);
        return 1;
    }
    if (a->kind != W5V_NUMBERS && a->kind != W5V_DATETIME && a->kind != W5V_DECIMAL && a->kind != W5V_CHAR) return 0;
    if (old_width(a) != w) return 0;
    for (uint64_t r = 0; r < a->rows; r++) if (!(a->valid && !a->valid[r]) && !(b->valid && !b->valid[r])) old_mix(a->data + r * (uint64_t)w, b->data + r * (uint64_t)w, 1, w, bits);
    return 1;
}
static inline void old_num(box_Buf *b, uint64_t v) { uint8_t t[10]; int n = 0; do { t[n] = (uint8_t)(v & 127); v >>= 7; if (v) t[n] |= 128; n++; } while (v); box_put(b, t, (uint64_t)n); }
static inline int old_take(const uint8_t **p, const uint8_t *e, uint64_t *v) {
    *v = 0;
    for (int s = 0; s < 63; s += 7) { if (*p >= e) return -1; uint8_t c = *(*p)++; *v |= (uint64_t)(c & 127) << s; if (!(c & 128)) return 0; }
    return -1;
}
/* old bytes from new ones: nothing (they are the same), 0 and the old bytes, 2 and a list of changes (below), or 1, their number, the bytes at the front and at the end that both have, and for the middle:
   a number of new bytes, these bytes, a number of bytes to copy, where from (from the end of the last copy on, zigzag), and so on */
#define OLD_BLOCK 16
static inline uint32_t old_hash(const uint8_t *p, int bits) { uint64_t a, b; memcpy(&a, p, 8); memcpy(&b, p + 8, 8); return (uint32_t)(((a ^ (b * 0x9E3779B97F4A7C15ull)) * 0xD6E8FEB86659FD93ull) >> (64 - bits)); }
/* Form 2: the bytes `val` told as changes of the bytes `ref`, compared byte by byte. 2, the number of changes, for each: how many bytes stay the same before it, how many of ref go, how many come;
 * then all bytes that come, back to back. Only bytes that go: a removal; only bytes that come: an addition; both: an update. What stays the same is not stored at all */
/* where nothing is found for long the search takes larger steps, all odd, so that a common piece of 528 bytes is found in any case: two files without anything in common cost little */
#define OLD_STEP(none) (1 + 2 * ((none) >> 12 < 16 ? (none) >> 12 : 16))
#define OLD_NEAR 4                                                   /* so few equal bytes between two changes: one change is shorter than two */
typedef struct { box_Buf h, d; uint64_t n, end; } OldEdits;          /* end: behind the last change, in ref */
static void old_edit(OldEdits *e, uint64_t at, uint64_t gone, const uint8_t *come, uint64_t n) {
    if (!gone && !n) return;
    old_num(&e->h, at - e->end); old_num(&e->h, gone); old_num(&e->h, n);
    box_put(&e->d, come, n); e->end = at + gone; e->n++;
}
/* ref[a .. a + an) became val[b .. b + bn): of the same length: only the runs of bytes that differ */
static void old_edit_split(OldEdits *e, const uint8_t *ref, uint64_t a, uint64_t an, const uint8_t *val, uint64_t b, uint64_t bn) {
    while (an && bn && ref[a] == val[b]) { a++; b++; an--; bn--; }
    while (an && bn && ref[a + an - 1] == val[b + bn - 1]) { an--; bn--; }
    if (an != bn) { old_edit(e, a, an, val + b, bn); return; }
    for (uint64_t k = 0; k < an;) {
        if (ref[a + k] == val[b + k]) { k++; continue; }
        uint64_t to = k + 1, same = 0;
        for (uint64_t z = to; z < an && same < OLD_NEAR; z++) if (ref[a + z] == val[b + z]) same++; else { same = 0; to = z + 1; }
        old_edit(e, a + k, to - k, val + b + k, to - k);
        k = to;
    }
}
/* the changes in rising order: pieces of 16 bytes of ref that come again in val, each made as long as it goes to both sides; between them is what changed */
static void old_edit_find(OldEdits *e, const uint8_t *ref, uint64_t rn, const uint8_t *val, uint64_t vn) {
    uint64_t pre = 0, suf = 0, least = rn < vn ? rn : vn;
    while (pre < least && ref[pre] == val[pre]) pre++;
    while (suf < least - pre && ref[rn - 1 - suf] == val[vn - 1 - suf]) suf++;
    const uint64_t ae = rn - suf, be = vn - suf, na = (ae - pre) / OLD_BLOCK;
    uint64_t a = pre, b = pre;                                       /* up to here both are told */
    if (na && be - pre >= OLD_BLOCK && na < 0xFFFFFFFFu) {
        int bits = 8;
        while (bits < 22 && (1ull << bits) < na * 2) bits++;
        uint32_t *head = (uint32_t *)box_xcalloc((1ull << bits) * 4), *next = (uint32_t *)box_xmalloc((na + 1) * 4);      /* number of a piece + 1, those of one slot rising */
        for (uint64_t k = na; k-- > 0;) { const uint32_t h = old_hash(ref + pre + k * OLD_BLOCK, bits); next[k] = head[h]; head[h] = (uint32_t)(k + 1); }
        for (uint64_t at = pre, none = 0; at + OLD_BLOCK <= be;) {
            const uint32_t h = old_hash(val + at, bits);
            while (head[h] && pre + (head[h] - 1ull) * OLD_BLOCK < a) head[h] = next[head[h] - 1];      /* these lie before what is told: never needed again */
            uint64_t from = 0, len = 0;
            int tries = 32;
            for (uint32_t k = head[h]; k && tries--; k = next[k - 1]) if (!memcmp(ref + pre + (k - 1ull) * OLD_BLOCK, val + at, OLD_BLOCK)) { from = pre + (k - 1ull) * OLD_BLOCK; len = OLD_BLOCK; break; }
            if (!len) { at += OLD_STEP(none); none++; continue; }
            uint64_t to = at;
            while (to > b && from > a && val[to - 1] == ref[from - 1]) { to--; from--; len++; }
            while (from + len < ae && to + len < be && ref[from + len] == val[to + len]) len++;
            if (len < (from - a) >> 6) { at++; continue; }           /* a short piece far away: everything before it would count as gone */
            old_edit_split(e, ref, a, from - a, val, b, to - b);
            a = from + len; b = at = to + len; none = 0;
        }
        free(head); free(next);
    }
    old_edit_split(e, ref, a, ae - a, val, b, be - b);
}
static void old_edits(const uint8_t *val, uint64_t vn, const uint8_t *ref, uint64_t rn, box_Buf *b) {
    OldEdits e = {{0}, {0}, 0, 0}, f = {{0}, {0}, 0, 0};
    if (rn == vn) old_edit_split(&e, ref, 0, rn, val, 0, vn);        /* bytes that were replaced in their places: pictures, numbers, fields of one width */
    if (rn != vn || e.d.n > rn / 4) old_edit_find(&f, ref, rn, val, vn);
    OldEdits *x = rn != vn || (f.n && f.h.n + f.d.n < e.h.n + e.d.n) ? &f : &e;
    const uint8_t two = 2;
    box_put(b, &two, 1); old_num(b, x->n); box_put(b, x->h.p, x->h.n); box_put(b, x->d.p, x->d.n);
    free(e.h.p); free(e.d.p); free(f.h.p); free(f.d.p);
}
/* the changes of such a list one after the other. begin: 0, or -1: it is damaged or does not fit rn bytes */
typedef struct { const uint8_t *p, *d, *e; uint64_t left, at, rn, vn; } OldWalk;      /* vn: length of the value that comes out */
static int old_walk(OldWalk *w, const uint8_t *p, uint64_t pn, uint64_t rn) {
    memset(w, 0, sizeof *w);
    if (!pn || *p != 2) return -1;
    w->p = p + 1; w->e = p + pn; w->rn = rn; w->vn = rn;
    if (old_take(&w->p, w->e, &w->left) || w->left > (uint64_t)(w->e - w->p) / 3) return -1;
    const uint8_t *q = w->p;
    uint64_t at = 0, sum = 0;
    for (uint64_t k = 0; k < w->left; k++) {
        uint64_t same, gone, come;
        if (old_take(&q, w->e, &same) || old_take(&q, w->e, &gone) || old_take(&q, w->e, &come) || same > rn - at || gone > rn - at - same || come > (uint64_t)(w->e - q) || sum > (uint64_t)(w->e - q) - come || (!gone && !come)) return -1;
        at += same + gone; sum += come; w->vn = w->vn - gone + come;
    }
    if (sum != (uint64_t)(w->e - q)) return -1;
    w->d = q;
    return 0;
}
static int old_walk_next(OldWalk *w, uint64_t *at, uint64_t *gone, uint64_t *come, const uint8_t **bytes) {      /* 1, 0: that was all. at: in ref */
    uint64_t same = 0;
    if (!w->left--) { w->left = 0; return 0; }
    (void)old_take(&w->p, w->e, &same); (void)old_take(&w->p, w->e, gone); (void)old_take(&w->p, w->e, come);
    *at = w->at + same; *bytes = w->d; w->d += *come; w->at = *at + *gone;
    return 1;
}
static int old_unedit(const uint8_t *p, uint64_t pn, const uint8_t *ref, uint64_t rn, box_Buf *b) {
    OldWalk w;
    uint64_t last = 0, at, gone, come;
    const uint8_t *d;
    if (old_walk(&w, p, pn, rn)) return -1;
    while (old_walk_next(&w, &at, &gone, &come, &d)) { box_put(b, ref + last, at - last); box_put(b, d, come); last = at + gone; }
    box_put(b, ref + last, rn - last);
    return 0;
}
/* TWO GROUPS. Places and numbers of all cells stand in the column "vcol.old.NAME" (in a diff file: "changes"), and all bytes that come in one behind the other in "vcol.add.NAME" ("added"):
 * like stands beside like, so zstd makes the second one smaller, and only the blocks with the wanted cells are unpacked. The first says how a value is made back: it is stored as it is, never
 * compressed, and counts with all its bytes when the smaller form is chosen (W5In.plain). A difference is the bytes of the first and then those of the second.
 * How many bytes of a difference belong to the first: of form 1 all, it mixes both */
static uint64_t old_head(const uint8_t *p, uint64_t n) {
    if (!n || *p == 0) return n != 0;
    if (*p != 2) return n;
    const uint8_t *q = p + 1, *e = p + n;
    uint64_t left, x;
    if (old_take(&q, e, &left)) return n;
    for (; left; left--) for (int z = 0; z < 3; z++) if (old_take(&q, e, &x)) return n;
    return (uint64_t)(q - p);
}
/* the column of image r with the second group of column lc; -1: it has none */
static int64_t old_added(const W5R *r, uint32_t lc) {
    uint32_t nl, al; const uint8_t *nm = w5r_name(r, lc, &nl);
    if (nl > 9 && !memcmp(nm, "vcol.old.", 9)) {
        char *t = (char *)box_xmalloc(nl);
        memcpy(t, "vcol.add.", 9); memcpy(t + 9, nm + 9, nl - 9);
        const int64_t c = w5r_find_name(r, (const uint8_t *)t, nl);
        free(t);
        return c;
    }
    if (lc || w5r_ncols(r) != 2 || nl != 7 || memcmp(nm, "changes", 7)) return -1;
    nm = w5r_name(r, 1, &al);
    return al == 5 && !memcmp(nm, "added", 5) ? 1 : -1;
}
/* the smaller of both: form 1 also finds pieces that stand in another order now, form 2 is shorter for all else */
static void old_patch1(const uint8_t *old, uint64_t on, const uint8_t *new, uint64_t nn, box_Buf *b);
static void old_patch(const uint8_t *old, uint64_t on, const uint8_t *new, uint64_t nn, box_Buf *b) {
    if (on == nn && (!on || !memcmp(old, new, on))) return;
    const uint64_t first = b->n;
    box_Buf one = {0};
    old_edits(old, on, new, nn, b);
    if (b->n - first < on / 8) return;                               /* small already */
    /* form 1 keeps bytes that come in between its places, where the group of them all does not see them: only when it is far smaller, as with parts that changed places */
    old_patch1(old, on, new, nn, &one);
    if (one.n < (b->n - first) / 2) { b->n = first; box_put(b, one.p, one.n); }
    free(one.p);
}
static void old_patch1(const uint8_t *old, uint64_t on, const uint8_t *new, uint64_t nn, box_Buf *b) {
    uint64_t pre = 0, suf = 0, least = on < nn ? on : nn, first = b->n;
    if (on == nn && (!on || !memcmp(old, new, on))) return;
    while (pre < least && old[pre] == new[pre]) pre++;
    while (suf < least - pre && old[on - 1 - suf] == new[nn - 1 - suf]) suf++;
    uint8_t one = 1, zero = 0;
    box_put(b, &one, 1); old_num(b, on); old_num(b, pre); old_num(b, suf);
    uint64_t at = pre, end = on - suf, lit = pre, last = pre, none = 0;
    if (end - pre >= OLD_BLOCK && nn >= OLD_BLOCK && nn < 1ull << 40) {
        int bits = 8;
        while (bits < 22 && (1ull << bits) < nn / OLD_BLOCK * 2) bits++;
        uint64_t *t = (uint64_t *)box_xcalloc((1ull << bits) * 8);
        for (uint64_t k = 0; k + OLD_BLOCK <= nn; k += OLD_BLOCK) { uint32_t h = old_hash(new + k, bits); if (!t[h]) t[h] = k + 1; }
        while (at + OLD_BLOCK <= end) {
            uint64_t j = t[old_hash(old + at, bits)];
            if (!j || memcmp(old + at, new + j - 1, OLD_BLOCK)) { at += OLD_STEP(none); none++; continue; }
            uint64_t from = j - 1, len = OLD_BLOCK;
            while (at > lit && from && old[at - 1] == new[from - 1]) { at--; from--; len++; }
            while (at + len < end && from + len < nn && old[at + len] == new[from + len]) len++;
            old_num(b, at - lit); box_put(b, old + lit, at - lit); old_num(b, len);
            int64_t d = (int64_t)from - (int64_t)last;
            old_num(b, (uint64_t)d << 1 ^ (uint64_t)(d >> 63));
            at += len; lit = at; last = from + len; none = 0;
            if (b->n - first > on) break;
        }
        free(t);
    }
    if (end > lit) { old_num(b, end - lit); box_put(b, old + lit, end - lit); }
    if (b->n - first > on) { b->n = first; box_put(b, &zero, 1); box_put(b, old, on); }
}
static int old_unpatch(const uint8_t *p, uint64_t pn, const uint8_t *new, uint64_t nn, box_Buf *b) {
    if (!pn) { box_put(b, new, nn); return 0; }
    const uint8_t *e = p + pn;
    if (*p == 0) { box_put(b, p + 1, pn - 1); return 0; }
    if (*p == 2) return old_unedit(p, pn, new, nn, b);
    if (*p++ != 1) return -1;
    uint64_t on, pre, suf, left, last;
    if (old_take(&p, e, &on) || old_take(&p, e, &pre) || old_take(&p, e, &suf) || pre > nn || suf > nn - pre || pre > on || suf > on - pre) return -1;
    box_put(b, new, pre);
    left = on - pre - suf; last = pre;
    while (p < e) {
        uint64_t n, z;
        if (old_take(&p, e, &n) || n > (uint64_t)(e - p) || n > left) return -1;
        box_put(b, p, n); p += n; left -= n;
        if (p == e) break;
        if (old_take(&p, e, &n) || old_take(&p, e, &z) || n > left) return -1;
        uint64_t from = last + ((z >> 1) ^ (0 - (z & 1)));
        if (from > nn || n > nn - from) return -1;
        box_put(b, new + from, n); left -= n; last = from + n;
    }
    if (left) return -1;
    box_put(b, new + nn - suf, suf);
    return 0;
}
/* differences p and the newer values v -> the old values, which p becomes. -1: they do not fit */
static int old_undo(W5Val *p, const W5Val *v) {
    if (p->rows != v->rows) return -1;
    if (v->kind != W5V_BYTES) {
        if (v->kind == W5V_LABELS) return -1;
        W5Val a = *p;
        if (v->kind == W5V_DATETIME || v->kind == W5V_DECIMAL || v->kind == W5V_CHAR) {           /* stored as whole numbers */
            if (p->kind != W5V_NUMBERS || p->k != 'i' || p->w != old_width(v)) return -1;
            a.kind = v->kind; a.w = v->w; a.k = v->k;
        }
        if (!old_mix_val(&a, v)) return -1;
        *p = a;
        W5Val *to[3] = {p, p->video, p->audio}; const W5Val *of[3] = {v, v->video, v->audio};
        for (int z = 0; z < (v->kind == W5V_CLIPS ? 3 : 1); z++) { to[z]->k = of[z]->k; to[z]->w = of[z]->w; to[z]->dtype = of[z]->dtype; to[z]->unit = of[z]->unit; to[z]->places = of[z]->places; }
        return 0;
    }
    if (p->kind != W5V_BYTES) return -1;
    box_Buf b = {0};
    uint64_t *ends = (uint64_t *)box_xmalloc(p->rows * 8 + 8);
    uint8_t *formats = v->formats ? (uint8_t *)box_xcalloc(p->rows + 1) : NULL;
    for (uint64_t r = 0; r < p->rows; r++) {
        if (!(p->valid && !p->valid[r])) {
            uint64_t a = r ? p->ends[r - 1] : 0, c = r ? v->ends[r - 1] : 0, at = b.n;
            int none = v->valid && !v->valid[r];
            if (old_unpatch(p->bytes + a, p->ends[r] - a, v->bytes + c, none ? 0 : v->ends[r] - c, &b)) { free(b.p); free(ends); free(formats); return -1; }
            if (formats) formats[r] = file_form(v->dtype, b.p + at, b.n - at);
        }
        ends[r] = b.n;
    }
    free(p->bytes); free(p->ends); free(p->formats);
    p->bytes = b.p ? b.p : (uint8_t *)box_xmalloc(1); p->ends = ends; p->formats = formats; p->json = v->json; p->dtype = v->dtype;
    return 0;
}

static int ov_old_read(W5Many *s, const OvCol *c, const uint64_t *idx, uint64_t n, int depth, W5Val *out, char *err, size_t errlen);
static int ov_newer_read(W5Many *s, const OvCol *c, const uint64_t *idx, uint64_t n, int depth, W5Val *out, char *err, size_t errlen);
/* reads the pieces: near ones together, then every row at its place. c: NULL without changes; grp, lcol: the stored column */
static int ov_gather(W5Many *s, const OvCol *c, uint32_t grp, uint32_t lcol, const SubCol *u, int depth, OvPieces *q, W5Val *out, char *err, size_t errlen) {
    memset(out, 0, sizeof *out);
#define OV_READ(seg_, lc_, a_, n_, o_) ((seg_) == OV_BASE ? base_rows(s, grp, lcol, u, a_, n_, o_, err, errlen) : seg_values(s->ov->xr[seg_], lc_, u, a_, n_, o_, err, errlen))
    if (q->n == 1 && q->p[0].seg != OV_DIFF) return OV_READ(q->p[0].seg, q->p[0].lc, q->p[0].at, q->p[0].n, out);
    qsort(q->p, q->n, sizeof *q->p, cmp_piece);
    W5Val *src = NULL; uint32_t ns = 0, cap = 0;
    int rc = 0;
    for (uint64_t i = 0; i < q->n && !rc;) {
        uint64_t j = i + 1, a = q->p[i].at, end = a + q->p[i].n;
        int diff = q->p[i].seg == OV_DIFF;
        while (j < q->n && q->p[j].seg == q->p[i].seg && q->p[j].lc == q->p[i].lc && (diff || q->p[j].at <= end + 4096)) { uint64_t e2 = q->p[j].at + q->p[j].n; if (e2 > end) end = e2; j++; }
        if (ns == cap) { cap = cap * 2 + 8; src = (W5Val *)realloc(src, cap * sizeof *src); if (!src) abort(); }
        if (diff) {
            uint64_t m = 0, *idx;
            for (uint64_t k = i; k < j; k++) m += q->p[k].n;
            idx = (uint64_t *)box_xmalloc(m * 8 + 8); m = 0;
            for (uint64_t k = i; k < j; k++) { uint64_t from = q->p[k].at; q->p[k].at = m; for (uint64_t z = 0; z < q->p[k].n; z++) idx[m++] = from + z; }
            rc = ov_old_read(s, c, idx, m, depth + 1, &src[ns], err, errlen);
            free(idx);
            a = 0;
        } else rc = OV_READ(q->p[i].seg, q->p[i].lc, a, end - a, &src[ns]);
        if (!rc) { for (uint64_t k = i; k < j; k++) { q->p[k].at -= a; q->p[k].seg = ns; } ns++; }
        i = j;
    }
#undef OV_READ
    if (!rc) {
        qsort(q->p, q->n, sizeof *q->p, cmp_pick_to);
        VPick *p = (VPick *)box_xmalloc(q->n * sizeof *p);
        for (uint64_t k = 0; k < q->n; k++) p[k] = (VPick){q->p[k].seg, q->p[k].at, q->p[k].n};
        rc = vgather(src, ns, p, q->n, out, err, errlen);
        free(p);
    }
    for (uint32_t k = 0; k < ns; k++) w5v_free(&src[k]);
    free(src);
    return rc;
}
/* the second group behind the first, for the cells whose image has one */
static int ov_add_read(W5Many *s, const OvCol *c, const uint64_t *idx, uint64_t n, W5Val *out, char *err, size_t errlen) {
    OvPieces q = {0};
    uint8_t *has = (uint8_t *)box_xcalloc(n + 1);
    uint64_t m = 0;
    uint32_t seg = OV_BASE, lc = 0;
    int64_t add = -1;
    for (uint64_t k = 0; k < n; k++) {
        const OvCell *x = &c->all[idx[k]];
        if (x->seg != seg || (x->lc & ~OV_OLD) != lc) { seg = x->seg; lc = x->lc & ~OV_OLD; add = old_added(s->ov->xr[seg], lc); }
        if (add >= 0) { has[k] = 1; ov_piece(&q, seg, (uint32_t)add, x->at, 1, m++); }
    }
    W5Val v = {0};
    int rc = 0;
    if (m) {
        if (out->kind != W5V_BYTES || out->rows != n) rc = box_fail(err, errlen, "bad difference of an old value");
        else rc = ov_gather(s, c, c->grp, c->lc, NULL, 0, &q, &v, err, errlen);
        if (!rc && (v.kind != W5V_BYTES || v.rows != m || v.valid)) rc = box_fail(err, errlen, "bad difference of an old value");
    }
    if (m && !rc) {
        box_Buf b = {0};
        uint64_t *ends = (uint64_t *)box_xmalloc(n * 8 + 8), z = 0;
        for (uint64_t k = 0; k < n; k++) {
            const uint64_t a = k ? out->ends[k - 1] : 0;
            box_put(&b, out->bytes + a, out->ends[k] - a);
            if (has[k]) { const uint64_t f = z ? v.ends[z - 1] : 0; box_put(&b, v.bytes + f, v.ends[z] - f); z++; }
            ends[k] = b.n;
        }
        free(out->bytes); free(out->ends); free(out->formats);
        out->bytes = b.p ? b.p : (uint8_t *)box_xmalloc(1); out->ends = ends; out->formats = NULL;
    }
    w5v_free(&v); free(q.p); free(has);
    return rc;
}
/* the values of cells idx of c->all that are kept as differences: the newer values first, which may be differences too */
static int ov_old_read(W5Many *s, const OvCol *c, const uint64_t *idx, uint64_t n, int depth, W5Val *out, char *err, size_t errlen) {
    memset(out, 0, sizeof *out);
    if (depth > OV_DEEP) return box_fail(err, errlen, "too many differences in a row");
    OvPieces df = {0};
    W5Val v = {0};
    int rc = -1;
    for (uint64_t q = 0; q < n; q++) { const OvCell *x = &c->all[idx[q]]; ov_piece(&df, x->seg, x->lc & ~OV_OLD, x->at, 1, q); }
    if (ov_newer_read(s, c, idx, n, depth, &v, err, errlen) || ov_gather(s, c, c->grp, c->lc, NULL, depth, &df, out, err, errlen) || ov_add_read(s, c, idx, n, out, err, errlen)) goto out;
    if (old_undo(out, &v)) { box_fail(err, errlen, "bad difference of an old value"); goto out; }
    rc = 0;
out:
    if (rc) { w5v_free(out); memset(out, 0, sizeof *out); }
    free(df.p); w5v_free(&v);
    return rc;
}
/* the value every one of these cells got next */
static int ov_newer_read(W5Many *s, const OvCol *c, const uint64_t *idx, uint64_t n, int depth, W5Val *out, char *err, size_t errlen) {
    OvPieces nw = {0};
    int rc = -1;
    for (uint64_t q = 0; q < n; q++) {
        const OvCell *x = &c->all[idx[q]];
        int64_t j = ov_newer(c, idx[q]);
        const OvCell *y = j < 0 ? NULL : &c->all[j];
        if (y ? y->seg == OV_LOST : c->grp == OV_NOGROUP || x->phys >= s->ov->prows) { box_fail(err, errlen, "a difference without the value it belongs to"); goto out; }
        if (!y) ov_piece(&nw, OV_BASE, 0, x->phys, 1, q);
        else if (y->lc & OV_OLD) ov_piece(&nw, OV_DIFF, 0, (uint64_t)j, 1, q);
        else ov_piece(&nw, y->seg, y->lc, y->at, 1, q);
    }
    rc = ov_gather(s, c, c->grp, c->lc, NULL, depth, &nw, out, err, errlen);
out:
    free(nw.p);
    return rc;
}
static int ov_fetch(W5Many *s, uint32_t col, OvPieces *q, W5Val *out, char *err, size_t errlen) {
    const uint32_t d = w5set_col_dtype(s, col);
    const SubCol *u = sub_of(s, &col);
    if (!q->n) { uint32_t lc; W5R *r = w5set_home(s, col, &lc); return seg_values(r, lc, u, 0, 0, out, err, errlen); }
    int one = q->n == 1;
    if (ov_gather(s, s->ov ? &s->ov->col[s->ov_col[col]] : NULL, s->col_group[col], s->col_local[col], u, 0, q, out, err, errlen)) return -1;
    if (!one) out->dtype = d;
    return 0;
}
/* an image in memory; free *out */
static int mem_image(const W5In *c, uint32_t n, int level, uint8_t **out, uint64_t *len, char *err, size_t errlen) {
    W5Write w; w5_write_defaults(&w);
    w.level = level; w.vocabulary = 0;
    W5Sink k = {0}, *was = w5_sink;
    w5_sink = &k;
    int rc = write_in("image", c, n, &w, err, errlen);
    w5_sink = was;
    if (rc) { free(k.p); return -1; }
    *out = k.p; *len = k.n;
    return 0;
}
static int val_in(W5R *r0, uint32_t lc, const W5Val *vp, W5In *o, W5Keep *keep, char *err, size_t errlen);
/* before a search looks into the images: cells of the column that are differences move, as whole values, to an image in memory */
static int ov_solid(W5Many *s, uint32_t col, char *err, size_t errlen) {
    if (!s->ov) return 0;
    W5Over *o = s->ov;
    OvCol *c = &o->col[s->ov_col[col]];
    uint64_t n = 0, *idx, len;
    for (uint64_t q = 0; q < c->n; q++) n += c->c[q].seg != OV_LOST && (c->c[q].lc & OV_OLD);
    if (!n) return 0;
    idx = (uint64_t *)box_xmalloc(n * 8); n = 0;
    for (uint64_t q = 0; q < c->n; q++) if (c->c[q].seg != OV_LOST && (c->c[q].lc & OV_OLD)) idx[n++] = ov_all_of(c, &c->c[q]);
    W5Val v; W5In in; W5Keep keep = {0};
    uint8_t *b = NULL; uint32_t lc; W5R *h = w5set_home(s, col, &lc), *x = NULL;
    int rc = ov_old_read(s, c, idx, n, 0, &v, err, errlen);
    free(idx);
    if (rc) return -1;
    v.dtype = w5set_col_dtype(s, col);
    rc = val_in(h, lc, &v, &in, &keep, err, errlen);
    w5v_free(&v);
    if (!rc) { in.mode = 0; in.key = NULL; in.key_len = 0; in.types = in.kind == W5I_DOCS ? NULL : in.types; in.types_len = in.types ? in.types_len : 0; rc = mem_image(&in, 1, -1, &b, &len, err, errlen); }
    if (!rc && !(x = w5r_open_buf(b, len, s->profile, err, errlen))) rc = -1;
    free(b); w5b_keep_free(&keep);
    if (rc) return -1;
    o->xr = (W5R **)realloc(o->xr, (o->nx + 1) * sizeof *o->xr);
    if (!o->xr) abort();
    o->xr[o->nx] = x; n = 0;
    for (uint64_t q = 0; q < c->n; q++) if (c->c[q].seg != OV_LOST && (c->c[q].lc & OV_OLD)) { c->c[q].seg = o->nx; c->c[q].lc = 0; c->c[q].at = n++; }
    o->nx++;
    return 0;
}
/* one row of a column: the segment that holds it, its column and row there */
static int ov_one(W5Many *s, uint32_t col, uint64_t row, W5R **r, uint32_t *lc, uint64_t *at, char *err, size_t errlen) {
    if (col >= s->ncols) return box_fail(err, errlen, "no such column");
    if (row >= s->rows) return box_fail(err, errlen, "row out of range");
    OvPieces q = {0};
    if (ov_pieces(s, col, row, 1, 0, &q, err, errlen)) { free(q.p); return -1; }
    if (q.p[0].seg == OV_DIFF) { q.n = 0; if (ov_solid(s, col, err, errlen) || ov_pieces(s, col, row, 1, 0, &q, err, errlen)) { free(q.p); return -1; } }
    OvPiece p = q.p[0];
    free(q.p);
    if (p.seg != OV_BASE) { *r = s->ov->xr[p.seg]; *lc = p.lc; *at = p.at; return 0; }
    uint32_t g = s->col_group[col], k = w5set_seg(s->gfirst[g], s->gn[g], p.at);
    if (!(*r = w5set_at(s, g, k, err, errlen))) return -1;
    *lc = s->col_local[col]; *at = p.at - s->gfirst[g][k];
    return 0;
}
/* one row whose value is a difference, read by itself: only the blocks with this cell and the ones above it. 1: it is no difference, or so many were asked for one by one that
   all of the column is made whole at once (ov_one does it) */
enum { OV_ONES = 16 };
static int ov_single(W5Many *s, uint32_t col, uint64_t row, W5Val *out, char *err, size_t errlen) {
    if (!s->ov || col >= s->ncols || row >= s->rows) return 1;
    OvPieces q = {0};
    int rc = ov_pieces(s, col, row, 1, 0, &q, err, errlen) ? -1 : 1;
    if (rc > 0 && q.n == 1 && q.p[0].seg == OV_DIFF) {
        OvCol *c = &s->ov->col[s->ov_col[col]];
        if (c->ones < OV_ONES) { c->ones++; rc = ov_fetch(s, col, &q, out, err, errlen) ? -1 : 0; }
    }
    free(q.p);
    return rc;
}
static int cmp_u64s(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }
/* a search over a column: the data segments and every image it takes cells from are searched as they are, and rows whose cell is no longer
   (or not yet) what was searched are left out */

static int ov_search(W5Many *s, uint32_t col, OvSearch f, void *ctx, uint64_t *base, uint64_t nbase, uint64_t **rows, uint64_t *n, char *err, size_t errlen) {
    if (ov_solid(s, col, err, errlen)) { free(base); return -1; }
    const W5Over *o = s->ov;
    const OvCol *c = &o->col[s->ov_col[col]];
    box_Buf b = {0};
    for (uint64_t q = 0; q < c->n; q++) if (c->c[q].seg == OV_LOST && ov_view(o, c->c[q].phys) >= 0) {
        uint32_t nl; const uint8_t *nm = w5set_col_name(s, col, &nl);
        free(base);
        return box_fail(err, errlen, "column '%.*s': version %llu asks for old values that were not kept", (int)(nl > 100 ? 100 : nl), nm, (unsigned long long)o->version);
    }
    for (uint64_t q = 0; q < nbase; q++) { int64_t v = ov_view(o, base[q]); if (v >= 0 && !ov_cell_at(c, base[q])) { uint64_t x = (uint64_t)v; box_put(&b, &x, 8); } }
    free(base);
    if (c->n) {
        uint8_t **hit = (uint8_t **)box_xcalloc((o->nx + 1) * sizeof *hit);
        int rc = 0;
        for (uint64_t q = 0; q < c->n && !rc; q++) {
            const OvCell *e = &c->c[q];
            if (e->seg == OV_LOST) continue;
            if (!hit[e->seg]) {                                      /* one column has one place in an image */
                uint64_t *r = NULL, m = 0;
                rc = f(o->xr[e->seg], e->lc, ctx, &r, &m, err, errlen);
                if (rc) break;
                hit[e->seg] = (uint8_t *)box_xcalloc(w5r_rows(o->xr[e->seg]) + 1);
                for (uint64_t z = 0; z < m; z++) hit[e->seg][r[z]] = 1;
                free(r);
            }
            if (hit[e->seg][e->at]) { int64_t v = ov_view(o, e->phys); if (v >= 0) { uint64_t x = (uint64_t)v; box_put(&b, &x, 8); } }
        }
        for (uint32_t k = 0; k < o->nx; k++) free(hit[k]);
        free(hit);
        if (rc) { free(b.p); return -1; }
    }
    if (b.n > 8) qsort(b.p, b.n / 8, 8, cmp_u64s);
    *rows = (uint64_t *)b.p; *n = b.n / 8;
    return 0;
}
uint64_t w5set_version(const W5Many *s) { return s->ov ? s->ov->version : 0; }
/* 1 for every row whose value of this column can be read, 0 where an old value was not kept */
int w5set_kept(W5Many *s, uint32_t col, uint64_t start, uint64_t count, uint8_t *out, char *err, size_t errlen) {
    if (s) (void)sub_of(s, &col);
    if (col >= s->ncols) return box_fail(err, errlen, "no such column");
    if (start > s->rows || count > s->rows - start) return box_fail(err, errlen, "rows out of range");
    memset(out, 1, count);
    if (!s->ov) return 0;
    const OvCol *c = &s->ov->col[s->ov_col[col]];
    for (uint64_t q = 0; q < c->n; q++) if (c->c[q].seg == OV_LOST) { int64_t v = ov_view(s->ov, c->c[q].phys); if (v >= (int64_t)start && (uint64_t)v < start + count) out[(uint64_t)v - start] = 0; }
    return 0;
}

/* ---- row ids: given once, never used again */
typedef struct { uint64_t *first, *n, runs, next, *after; int said; } IdMap;      /* the runs of ids of all stored rows. said: the first segment has a record */
/* Every segment can have a record of its own: {the next id, runs of ids}. Without one its rows have the next ids there are. after[k]: the first id that is not given out behind segment k */
static void ids_run(IdMap *m, uint64_t *cap, uint64_t first, uint64_t n) {
    if (!n) return;
    if (m->runs && m->first[m->runs - 1] + m->n[m->runs - 1] == first) { m->n[m->runs - 1] += n; return; }
    if (m->runs == *cap) { *cap = *cap * 2 + 16; m->first = (uint64_t *)realloc(m->first, *cap * 8); m->n = (uint64_t *)realloc(m->n, *cap * 8); if (!m->first || !m->n) abort(); }
    m->first[m->runs] = first; m->n[m->runs++] = n;
}
static inline void ids_free(IdMap *m) { free(m->first); free(m->n); free(m->after); memset(m, 0, sizeof *m); }
static int ids_open(const W5Many *s, IdMap *m, char *err, size_t errlen) {
    uint64_t cap = 0;
    memset(m, 0, sizeof *m);
    m->after = (uint64_t *)edit_xcalloc((s->gn[0] + 1ull) * 8);
    for (uint32_t f = 0; f < s->gn[0]; f++) {
        const W5R *r = w5set_at(s, 0, f, err, errlen);
        if (!r) { ids_free(m); return -1; }
        const uint64_t rows = w5r_rows(r);
        int said = 0;
        for (uint32_t q = 0; q < w5r_next(r) && !said; q++) {
            const uint8_t *nm, *dt; uint32_t nl; int64_t c; int cr, fo; uint64_t dl;
            w5r_ext(r, q, &nm, &nl, &c, &cr, &fo, &dt, &dl);
            const int plain = rowids_raw(nm, nl, dl);
            if (!plain && (nl != 11 || memcmp(nm, "vcol.rowids", 11))) continue;
            uint64_t raw = plain ? dl : dl >= 16 ? box_g64(dt) : 0, total = 0;
            if (raw < 24 || raw % 16 != 8 || raw > (1ull << 34) || (!plain && (dl - 8) < raw / 4096)) { ids_free(m); return edit_fail(err, errlen, "bad row id record"); }
            uint64_t *b = (uint64_t *)edit_xmalloc(raw);
            if (plain) memcpy(b, dt, raw);
            else if (ZSTD_decompress(b, raw, dt + 8, dl - 8) != raw) { free(b); ids_free(m); return edit_fail(err, errlen, "bad row id record"); }
            for (uint64_t k = 0; k < (raw - 8) / 16 && total != UINT64_MAX; k++) {      /* a sum that runs over would fit again: UINT64_MAX is never the number of rows */
                const uint64_t n = b[2 + 2 * k];
                total = n > rows - total ? UINT64_MAX : total + n;
                if (total != UINT64_MAX) ids_run(m, &cap, b[1 + 2 * k], n);
            }
            if (b[0] > m->next) m->next = b[0];
            free(b);
            if (total != rows) { ids_free(m); return edit_fail(err, errlen, "bad row id record"); }
            said = 1;
        }
        if (!said) { ids_run(m, &cap, m->next, rows); m->next += rows; }
        if (!f) m->said = said;
        m->after[f] = m->next;
    }
    return 0;
}
/* the ids of all rows a reader sees (malloc'ed); *next: the first id not given out */
static uint64_t *ids_all(W5Many *s, uint64_t *next, char *err, size_t errlen) {
    IdMap m;
    if (ids_open(s, &m, err, errlen)) return NULL;
    uint64_t *base = (uint64_t *)edit_xmalloc(s->prows * 8 + 8), *out = (uint64_t *)edit_xmalloc(s->rows * 8 + 8), at = 0;
    for (uint64_t k = 0; k < m.runs; k++) for (uint64_t q = 0; q < m.n[k] && at < s->prows; q++) base[at++] = m.first[k] + q;
    if (at != s->prows) { free(base); free(out); ids_free(&m); edit_fail(err, errlen, "bad row id record"); return NULL; }
    if (next) *next = m.next;
    const W5Over *o = s->ov;
    OvRun whole = {0, s->rows, 0};
    const OvRun *run = o ? o->run : &whole;
    for (uint64_t k = 0; k < (o ? o->nrun : 1); k++) {
        uint64_t p = run[k].phys, e = p + run[k].n, v = run[k].view;
        for (; p < e && p < s->prows; p++) out[v++] = base[p];
        while (p < e) {                                              /* rows that are only in an image, which holds their ids */
            uint32_t g = 0;
            while (g < o->nghost && !(p >= o->ghost[g].phys && p < o->ghost[g].phys + o->ghost[g].n)) g++;
            uint64_t *id = NULL, ni = 0;
            int64_t ic = g < o->nghost ? w5r_find_name(o->xr[o->ghost[g].seg], (const uint8_t *)"vcol.c.id", 9) : -1;
            if (ic < 0 || ov_u64s(o->xr[o->ghost[g].seg], (uint32_t)ic, o->ghost[g].at, o->ghost[g].n, &id, &ni, err, errlen)) { if (ic < 0) edit_fail(err, errlen, "a change image has no row ids"); free(base); free(out); ids_free(&m); return NULL; }
            for (; p < e && p < o->ghost[g].phys + o->ghost[g].n; p++) out[v++] = id[p - o->ghost[g].phys];
            free(id);
        }
    }
    free(base); ids_free(&m);
    return out;
}
int w5set_row_ids(W5Many *s, uint64_t start, uint64_t count, uint64_t *out, char *err, size_t errlen) {
    if (start > s->rows || count > s->rows - start) return edit_fail(err, errlen, "rows out of range");
    uint64_t *a = ids_all(s, NULL, err, errlen);
    if (!a) return -1;
    memcpy(out, a + start, count * 8);
    free(a);
    return 0;
}

/* ---- scopes: which of the touched cells a version keeps */
/* what a document holds at a path (steps of w5_steps), as text: every value there, with the places in lists */
static int path_text(const WJDoc *d, int64_t x, const uint8_t *p, const uint32_t *at, const uint32_t *len, uint32_t n, WJBuf *o) {
    if (x < 0) return 0;
    if (!n) { js(o, "="); wj_dump(d, (uint64_t)x, 0, o); js(o, ";"); return 1; }
    int some = 0;
    if (len[0] == 2 && p[at[0]] == '[') {
        if (d->node[x].t != WJ_ARR) return 0;
        uint64_t c = (uint64_t)x + 1;
        js(o, "[");
        for (uint32_t k = 0; k < d->node[x].n; k++, c = wj_next(d, c)) { js(o, ","); some |= path_text(d, (int64_t)c, p, at + 1, len + 1, n - 1, o); }
        js(o, "]");
        return some;
    }
    if (d->node[x].t != WJ_OBJ) return 0;
    const uint8_t *nm = p + at[0]; uint64_t nl = len[0];
    WJDoc q; wj_init(&q);
    if (nl >= 2 && nm[0] == '"') { int64_t z = wj_parse(&q, nm, nl); if (z >= 0 && q.node[z].t == WJ_STR) { nm = q.text + q.node[z].v.s.a; nl = q.node[z].v.s.b; } }      /* a quoted name */
    uint64_t *k, *v;
    uint32_t m = wj_items(d, (uint64_t)x, &k, &v);
    int64_t got = -1;
    for (uint32_t j = 0; j < m; j++) if (d->node[k[j]].v.s.b == nl && !memcmp(d->text + d->node[k[j]].v.s.a, nm, nl)) got = (int64_t)v[j];
    free(k); free(v); wj_free(&q);
    return path_text(d, got, p, at + 1, len + 1, n - 1, o);
}
static int64_t doc_root(WJDoc *d, const W5In *c, uint64_t r) {        /* -1: null, or no document */
    if (c->valid && !c->valid[r]) return -1;
    uint64_t a = r ? c->ends[r - 1] : 0;
    return c->yaml ? wy_parse(d, c->bytes + a, c->ends[r] - a) : wj_parse(d, c->bytes + a, c->ends[r] - a);
}
/* rows whose document has another value at the path in `new` (NULL: whose document has a value there at all) -> 1 in m */
static int path_mask(W5Many *s, uint32_t k, const char *path, const uint64_t *pos, uint64_t n, const W5In *new, uint8_t *m, char *err, size_t errlen) {
    uint32_t pl = (uint32_t)strlen(path), *at = (uint32_t *)edit_xmalloc((pl + 1) * 4), *len = (uint32_t *)edit_xmalloc((pl + 1) * 4), ns = w5_steps((const uint8_t *)path, pl, at, len);
    W5Val v = {0};
    WJBuf a = {0}, b = {0};
    WJDoc d; wj_init(&d);
    int rc = ns ? (pos ? w5set_take(s, &k, 1, pos, n, &v, err, errlen) : w5set_values(s, k, 0, n, &v, err, errlen)) : edit_fail(err, errlen, "scope: '%s' is no path", path);
    W5In old; memset(&old, 0, sizeof old);
    old.valid = v.valid; old.bytes = v.bytes; old.ends = v.ends;     /* read as JSON, also from YAML */
    for (uint64_t q = 0; q < n && !rc; q++) {
        a.n = b.n = 0;
        wj_clear(&d);
        int has = path_text(&d, doc_root(&d, &old, q), (const uint8_t *)path, at, len, ns, &a);
        if (new) {
            wj_clear(&d);
            int will = path_text(&d, doc_root(&d, new, q), (const uint8_t *)path, at, len, ns, &b);
            has = has != will || (has && (a.n != b.n || memcmp(a.p, b.p, a.n)));
        }
        m[q] = (uint8_t)has;
    }
    free(at); free(len); free(a.p); free(b.p); wj_free(&d); w5v_free(&v);
    return rc;
}
/* a name in a scope that is no column but a document column and a path in it, "orders.items[].sku" -> the path, or NULL */
static const char *scope_path(W5Many *s, const char *t, const uint8_t *nm, uint32_t nl, int64_t *col) {
    size_t l = strlen(t);
    if (l <= nl || memcmp(t, nm, nl) || (t[nl] != '.' && t[nl] != '[') || w5set_find_name(s, (const uint8_t *)t, (uint32_t)l) >= 0) return NULL;
    *col = w5set_find_name(s, nm, nl);
    if (*col < 0) return NULL;
    uint32_t d = w5set_col_dtype(s, (uint32_t)*col);
    return d == 0xEA || d == 0xEB ? t + nl + (t[nl] == '.') : NULL;
}
/* new: the values these cells get, for scopes on paths in documents (NULL: they go) */
static int scope_mask(W5Many *s, const W5Scope *sc, const uint8_t *nm, uint32_t nl, const uint64_t *pos, uint64_t n, const W5In *new, uint8_t **mask, int *none, char *err, size_t errlen) {
    *mask = NULL; *none = 0;
    if (!sc) return 0;
    uint8_t *m = (uint8_t *)edit_xcalloc(n + 1), *in = NULL;
    uint64_t *ids = NULL, kept = 0;
    int rc = -1, whole = 0;
    W5Keep keep = {0};
    for (uint32_t p = 0; p < sc->nparts && !whole; p++) {
        const W5ScopePart *a = &sc->parts[p];
        int named = !a->ncols, paths = 0;
        int64_t dc = -1;
        for (uint32_t c = 0; c < a->ncols && !named; c++) { named = strlen(a->cols[c]) == nl && !memcmp(a->cols[c], nm, nl); paths |= !named && scope_path(s, a->cols[c], nm, nl, &dc); }
        if (!named && !paths) continue;
        if (named) paths = 0;
        if (!a->rows && !a->ntests && !paths) { whole = 1; break; }
        uint8_t *hit_path = NULL;
        if (paths) {                                                 /* documents whose value at one of the paths changes */
            uint8_t *one = (uint8_t *)edit_xmalloc(n + 1);
            hit_path = (uint8_t *)kalloc(&keep, n + 1); memset(hit_path, 0, n + 1);
            for (uint32_t c = 0; c < a->ncols; c++) {
                const char *path = scope_path(s, a->cols[c], nm, nl, &dc);
                if (!path) continue;
                if (path_mask(s, (uint32_t)dc, path, pos, n, new, one, err, errlen)) { free(one); goto out; }
                for (uint64_t q = 0; q < n; q++) hit_path[q] |= one[q];
            }
            free(one);
        }
        in = (uint8_t *)edit_xcalloc(s->rows + 1);
        if (a->rows) {                                               /* rows by their ids */
            W5Map h; w5map_init(&h);
            for (uint64_t q = 0; q < a->nrows; q++) w5map_put(&h, &a->rows[q], 8, NULL);
            if (!ids && !(ids = ids_all(s, NULL, err, errlen))) { w5map_free(&h); goto out; }
            for (uint64_t q = 0; q < s->rows; q++) in[q] = w5map_get(&h, &ids[q], 8) >= 0;
            w5map_free(&h);
        } else memset(in, 1, s->rows);
        if (a->ntests) {
            W5Pred *pr = (W5Pred *)edit_xcalloc(a->ntests * sizeof *pr);
            uint64_t *hit = NULL, nh = 0;
            for (uint32_t q = 0; q < a->ntests; q++) {
                int64_t c = w5set_find_col(s, (const uint8_t *)a->tests[q].col, (uint32_t)strlen(a->tests[q].col));
                if (c < 0) { edit_fail(err, errlen, "scope: no column '%s'", a->tests[q].col); free(pr); goto out; }
                pr[q] = (W5Pred){(uint32_t)c, a->tests[q].op, a->tests[q].val, a->tests[q].val_len, a->tests[q].val2, a->tests[q].val2_len};
            }
            int bad = w5set_filter(s, pr, a->ntests, 1, &hit, &nh, err, errlen);
            free(pr);
            if (bad) goto out;
            uint64_t at = 0;
            for (uint64_t q = 0; q < s->rows; q++) { while (at < nh && hit[at] < q) at++; if (at >= nh || hit[at] != q) in[q] = 0; }
            free(hit);
        }
        for (uint64_t q = 0; q < n; q++) m[q] |= in[pos ? pos[q] : q] && (!hit_path || hit_path[q]);
        free(in); in = NULL;
    }
    for (uint64_t q = 0; q < n; q++) kept += m[q];
    if (whole || kept == n) { free(m); m = NULL; }
    else if (!kept) { *none = 1; free(m); m = NULL; }
    *mask = m; m = NULL;
    rc = 0;
out:
    w5b_keep_free(&keep);
    free(m); free(in); free(ids);
    return rc;
}
static void scope_json(const W5Scope *sc, WJBuf *b) {
    static const char *const ops[] = {"eq", "ne", "lt", "le", "gt", "ge", "between", "is_null", "is_not_null", "prefix"};
    js(b, "[");
    for (uint32_t p = 0; p < sc->nparts; p++) {
        const W5ScopePart *a = &sc->parts[p];
        js(b, p ? ",{\"part\":1" : "{\"part\":1");
        if (a->rows) { char t[32]; js(b, ",\"rows\":["); for (uint64_t q = 0; q < a->nrows; q++) { snprintf(t, sizeof t, q ? ",%llu" : "%llu", (unsigned long long)a->rows[q]); js(b, t); } js(b, "]"); }
        if (a->ncols) { js(b, ",\"cols\":["); for (uint32_t q = 0; q < a->ncols; q++) { if (q) js(b, ","); wj_quote((const uint8_t *)a->cols[q], strlen(a->cols[q]), 0, b); } js(b, "]"); }
        if (a->ntests) {
            js(b, ",\"where\":[");
            for (uint32_t q = 0; q < a->ntests; q++) {
                const W5ScopeTest *t = &a->tests[q];
                js(b, q ? ",{\"op\":\"" : "{\"op\":\""); js(b, t->op <= 9 ? ops[t->op] : "eq"); js(b, "\"");
                js_str(b, "col", t->col, strlen(t->col));
                if (t->val) js_str(b, "val", t->val, t->val_len);
                if (t->val2) js_str(b, "val2", t->val2, t->val2_len);
                js(b, "}");
            }
            js(b, "]");
        }
        js(b, "}");
    }
    js(b, "]");
}
/* the scopes saved in a file, as one JSON object {name: parts}: the newest record */
static int scopes_text(W5Many *s, WJBuf *out) {
    js(out, "{");
    if (s->ov) for (uint32_t k = s->ov->nlog; k-- > 0;) if (s->ov->log[k].kind == OV_SCOPES) {
        WJDoc d; wj_init(&d);
        int64_t m = ov_rec(s->ov, &s->ov->log[k], &d), x = ov_get(&d, m, "scopes");
        out->n = 0;
        if (x >= 0 && d.node[x].t == WJ_OBJ) wj_dump(&d, (uint64_t)x, 0, out); else js(out, "{");
        wj_free(&d);
        if (out->n > 1) return 1;
        break;
    }
    js(out, "}");
    return 0;
}
static char *sc_str(W5Keep *k, const WJDoc *d, int64_t x, uint64_t *len) {
    if (x < 0 || d->node[x].t != WJ_STR) return NULL;
    char *t = (char *)kdup(k, d->text + d->node[x].v.s.a, d->node[x].v.s.b);
    t[d->node[x].v.s.b] = 0;
    if (len) *len = d->node[x].v.s.b;
    return t;
}
static int scope_parse(const WJDoc *d, int64_t x, W5Scope *sc, W5Keep *k) {
    static const char *const ops[] = {"eq", "ne", "lt", "le", "gt", "ge", "between", "is_null", "is_not_null", "prefix"};
    if (x < 0 || d->node[x].t != WJ_ARR) return -1;
    W5ScopePart *ps = (W5ScopePart *)kalloc(k, (d->node[x].n + 1) * sizeof *ps);
    memset(ps, 0, (d->node[x].n + 1) * sizeof *ps);
    sc->nparts = d->node[x].n; sc->parts = ps;
    uint64_t c = (uint64_t)x + 1;
    for (uint32_t p = 0; p < sc->nparts; p++, c = wj_next(d, c)) {
        int64_t r = ov_get(d, (int64_t)c, "rows"), cs = ov_get(d, (int64_t)c, "cols"), wh = ov_get(d, (int64_t)c, "where");
        if (r >= 0 && d->node[r].t == WJ_ARR) {
            uint64_t *v = (uint64_t *)kalloc(k, d->node[r].n * 8ull + 8), q = (uint64_t)r + 1;
            for (uint32_t j = 0; j < d->node[r].n; j++, q = wj_next(d, q)) v[j] = d->node[q].t == WJ_INT ? (uint64_t)d->node[q].v.i : UINT64_MAX;
            ps[p].rows = v; ps[p].nrows = d->node[r].n;
        }
        if (cs >= 0 && d->node[cs].t == WJ_ARR) {
            const char **v = (const char **)kalloc(k, (d->node[cs].n + 1) * sizeof *v);
            uint64_t q = (uint64_t)cs + 1;
            for (uint32_t j = 0; j < d->node[cs].n; j++, q = wj_next(d, q)) if (!(v[j] = sc_str(k, d, (int64_t)q, NULL))) return -1;
            ps[p].cols = v; ps[p].ncols = d->node[cs].n;
        }
        if (wh >= 0 && d->node[wh].t == WJ_ARR) {
            W5ScopeTest *v = (W5ScopeTest *)kalloc(k, (d->node[wh].n + 1) * sizeof *v);
            memset(v, 0, (d->node[wh].n + 1) * sizeof *v);
            uint64_t q = (uint64_t)wh + 1;
            for (uint32_t j = 0; j < d->node[wh].n; j++, q = wj_next(d, q)) {
                int64_t op = ov_get(d, (int64_t)q, "op");
                for (uint8_t z = 0; z < 10; z++) if (ov_is(d, op, ops[z])) v[j].op = z;
                if (!(v[j].col = sc_str(k, d, ov_get(d, (int64_t)q, "col"), NULL))) return -1;
                v[j].val = (const uint8_t *)sc_str(k, d, ov_get(d, (int64_t)q, "val"), &v[j].val_len);
                v[j].val2 = (const uint8_t *)sc_str(k, d, ov_get(d, (int64_t)q, "val2"), &v[j].val2_len);
            }
            ps[p].tests = v; ps[p].ntests = d->node[wh].n;
        }
    }
    return 0;
}
/* the scope a change names: given, saved, or none. *sc is *hold or NULL */
static int scope_of(W5Many *s, const W5Scope *given, const char *name, W5Scope *hold, const W5Scope **sc, W5Keep *keep, char *err, size_t errlen) {
    *sc = given;
    if (!name || given) return 0;
    WJBuf t = {0};
    scopes_text(s, &t);
    WJDoc d; wj_init(&d);
    int64_t x = wj_parse(&d, t.p, t.n);
    int bad = scope_parse(&d, ov_get(&d, x, name), hold, keep);
    wj_free(&d); free(t.p);
    if (bad) return edit_fail(err, errlen, "no scope '%s' in this file", name);
    *sc = hold;
    return 0;
}

/* ---- the fold */
static void meta_copy(WJBuf *b, const char *kind, const WJDoc *d, int64_t m, uint64_t ver) {
    js(b, "{\"kind\":\""); js(b, kind); js(b, "\"");
    if (ver) js_num(b, "version", ver);
    static const char *const keys[] = {"what", "time", "label", "scope", "until"};
    for (int k = 0; k < 5; k++) { int64_t x = ov_get(d, m, keys[k]); if (x < 0 || (!ver && k > 1)) continue; js(b, ",\""); js(b, keys[k]); js(b, "\":"); wj_dump(d, (uint64_t)x, 0, b); }
}
/* old values of column k in these rows, as an input column */
static int old_values(W5Many *s, uint32_t k, const uint64_t *pos, uint64_t n, InList *l, char *err, size_t errlen) {
    W5Val v;
    uint32_t lc;
    W5In c;
    if (nested_type(w5set_col_dtype(s, k))) { if (native_in(s, k, pos, n, &c, &l->keep, err, errlen)) return -1; *in_add(l) = c; return 0; }
    if (w5set_take(s, &k, 1, pos, n, &v, err, errlen)) return -1;
    W5R *h = w5set_home(s, k, &lc);
    int rc = val_in(h, lc, &v, &c, &l->keep, err, errlen);
    w5v_free(&v);
    if (!rc) rc = yaml_in(s, k, pos, n, &c, &l->keep, err, errlen);
    if (!rc) *in_add(l) = c;
    return rc;
}
/* ---- old values in the smaller of two forms: whole, or as the difference from the next newer value */
#define OLD_RUN 16                                                   /* at most this many differences one after the other: then a whole value, so old versions stay fast to read */
#define OLD_SMALL 256                                                /* fewer bytes are kept whole without asking */
#define HISTORY_LOOSE 64                                             /* more small history images than this are packed into one by the next fold */
#define HISTORY_SMALL (1ull << 18)
static uint64_t nested_bytes(const W5In *c);
static uint64_t in_bytes(const W5In *c) {
    uint64_t n = c->rows;
    if (!n) return 0;
    switch (c->kind) {
    case W5I_NUMBERS: return n * (uint64_t)c->nw;
    case W5I_DATETIME: case W5I_DECIMAL: return n * 8;
    case W5I_CHAR: case W5I_LABELS: case W5I_ENUM: return n * 4;
    case W5I_BYTES: return c->nw ? n * (uint64_t)c->nw : c->ends[n - 1];
    case W5I_ARRAY: case W5I_CLIPS: {
        uint64_t *s = arr_starts(&c->arr, n, c->valid), b = s[n] * (uint64_t)c->arr.ew;
        free(s);
        if (c->kind == W5I_CLIPS) { s = arr_starts(&c->audio, n, c->valid); b += s[n] * (uint64_t)c->audio.ew; free(s); }
        return b;
    }
    case W5I_STRUCT: case W5I_COMPLEX: case W5I_FRACTION: case W5I_TREE: case W5I_GRAPH: case W5I_MACHINE: case W5I_CODE: return nested_bytes(c);
    default: return c->ends[n - 1];
    }
}
/* about how many bytes n columns with the same rows take: their first rows are written, in memory. < 0: they cannot be written */
static double forms_size(const W5In *c, uint32_t k) {
    uint64_t n = c->rows, m = n < 16384 ? n : 16384, b = 0;
    for (uint32_t z = 0; z < k; z++) b += in_bytes(&c[z]);
    if (b > 8u << 20) { m = (uint64_t)((double)m * (double)(8u << 20) / (double)b); if (!m) m = 1; }
    W5In some[2] = {c[0], c[k - 1]};
    W5Keep keep = {0};
    char e[200];
    uint8_t *p = NULL; uint64_t len = 0;
    int bad = 0;
    for (uint32_t z = 0; z < k && m < n && !bad; z++) { edit_Piece pc = {&c[z], 0, m}; bad = join_in(&pc, 1, &some[z], &keep, e, sizeof e); some[z].plain = c[z].plain; }
    bad = bad || mem_image(some, k, 3, &p, &len, e, sizeof e);
    free(p); w5b_keep_free(&keep);
    return bad ? -1 : (double)len * (double)n / (double)m;
}
static double form_size(const W5In *c) { return forms_size(c, 1); }
static int old_split(W5In *c, W5In *add, const char *name, uint32_t nl, W5Keep *keep);
/* the same of a column of differences, as its two groups: what changed counts with all its bytes, since it is stored as it is */
static double diff_size(const W5In *d) {
    W5Keep keep = {0};
    W5In two[2] = {*d, *d};
    const double x = forms_size(two, old_split(&two[0], &two[1], "vcol.add.", 9, &keep) ? 2 : 1);
    w5b_keep_free(&keep);
    return x;
}
/* the difference between old values (which are used up) and the newer ones as a column "vcol.old.NAME". 0: no such form for them */
static int old_diff(const W5In *whole, W5Val *old, const W5Val *new, W5In *d, W5Keep *keep) {
    if (old->rows != new->rows || old->kind != new->kind || whole->lossless_yaml || old->kind == W5V_LABELS) return 0;
    *d = *whole;
    char *t = (char *)kalloc(keep, whole->name_len + 10);
    memcpy(t, "vcol.old.", 9); memcpy(t + 9, whole->name, whole->name_len);
    d->name = (const uint8_t *)t; d->name_len = whole->name_len + 9;
    if (old->kind == W5V_BYTES) {
        box_Buf b = {0}, z = {0};
        uint64_t *ends = (uint64_t *)kalloc(keep, old->rows * 8 + 8);
        int ok = 1;
        for (uint64_t r = 0; r < old->rows && ok; r++) {
            uint64_t a = r ? old->ends[r - 1] : 0, c = r ? new->ends[r - 1] : 0, n = old->ends[r] - a, at = b.n;
            uint64_t m = new->valid && !new->valid[r] ? 0 : new->ends[r] - c;
            if (!(old->valid && !old->valid[r])) {
                old_patch(old->bytes + a, n, new->bytes + c, m, &b);
                z.n = 0;                                             /* nothing goes into a file that does not come back out */
                ok = !old_unpatch(b.p + at, b.n - at, new->bytes + c, m, &z) && z.n == n && (!n || !memcmp(z.p, old->bytes + a, n));
            }
            ends[r] = b.n;
        }
        free(z.p);
        d->bytes = (const uint8_t *)edit_kept(keep, b.p ? b.p : edit_xmalloc(1)); d->ends = ends;
        d->kind = W5I_FILES; memset(&d->arr, 0, sizeof d->arr); d->arr.code = 0xE1; d->yaml = 0; d->mode = 0; d->key = NULL; d->key_len = 0; d->types = NULL; d->types_len = 0;
        return ok;
    }
    if (!old_mix_val(old, new)) return 0;
    if (old->kind == W5V_ARRAY) { arr_of(old, &d->arr, keep); if (d->arr.ek == 'f') d->arr.ek = 'u'; return 1; }
    if (old->kind == W5V_CLIPS) { arr_of(old->video, &d->arr, keep); arr_of(old->audio, &d->audio, keep); if (d->arr.ek == 'f') d->arr.ek = 'u'; if (d->audio.ek == 'f') d->audio.ek = 'u'; return 1; }
    int w = old_width(old);
    d->kind = W5I_NUMBERS; d->nk = old->k == 'f' || old->k == 'b' ? 'u' : 'i'; d->nw = w; d->values = kdup(keep, old->data, old->rows * (uint64_t)w); d->codes = NULL;
    if (old->kind != W5V_NUMBERS) d->nk = 'i';
    return 1;
}
/* the blocks of an image or a table with such a group: 1 MiB, since like bytes are found again only within a block, and one of them is unpacked in well under a millisecond. 0: as usual */
static uint64_t old_blocks(const W5In *c, uint32_t n) {
    for (uint32_t k = 0; k < n; k++) {
        const int add = (c[k].name_len > 9 && !memcmp(c[k].name, "vcol.add.", 9)) || (c[k].name_len == 5 && !memcmp(c[k].name, "added", 5));
        if (add && c[k].kind == W5I_FILES && c[k].rows && c[k].ends[c[k].rows - 1] >= 1u << 18) return 1u << 20;
    }
    return 0;
}
/* a column of differences becomes two: c the first group, *add the second, named so. 0: these differences are numbers or arrays, and stay one column */
static int old_split(W5In *c, W5In *add, const char *name, uint32_t nl, W5Keep *keep) {
    if (c->kind != W5I_FILES) return 0;
    const uint64_t n = c->rows, all = n ? c->ends[n - 1] : 0;
    uint8_t *a = (uint8_t *)kalloc(keep, all + 1), *b = (uint8_t *)kalloc(keep, all + 1);
    uint64_t *ae = (uint64_t *)kalloc(keep, n * 8 + 8), *be = (uint64_t *)kalloc(keep, n * 8 + 8), at = 0, bt = 0;
    for (uint64_t r = 0; r < n; r++) {
        const uint64_t from = r ? c->ends[r - 1] : 0, len = c->ends[r] - from, h = c->valid && !c->valid[r] ? 0 : old_head(c->bytes + from, len), t = c->valid && !c->valid[r] ? 0 : len - h;
        if (h) memcpy(a + at, c->bytes + from, h);
        if (t) memcpy(b + bt, c->bytes + from + h, t);
        ae[r] = at += h; be[r] = bt += t;
    }
    *add = *c;
    add->name = (const uint8_t *)kdup(keep, name, nl); add->name_len = nl;
    add->valid = NULL; add->bytes = b; add->ends = be;
    add->plain = 0;
    c->bytes = a; c->ends = ae; c->plain = 1;
    return 1;
}
/* how many differences in a row every column has at the newer end of its history */
typedef struct { uint8_t *nm; uint32_t nl, n; } Run;
typedef struct { Run *p; uint32_t n; W5Keep keep; } Runs;
static Run *run_of(Runs *r, const uint8_t *nm, uint32_t nl) {
    for (uint32_t k = 0; k < r->n; k++) if (r->p[k].nl == nl && !memcmp(r->p[k].nm, nm, nl)) return &r->p[k];
    r->p = (Run *)realloc(r->p, (r->n + 1) * sizeof *r->p); if (!r->p) abort();
    r->p[r->n] = (Run){(uint8_t *)kdup(&r->keep, nm, nl), nl, 0};
    return &r->p[r->n++];
}
/* the last column of l, old values of column k in these rows, as a difference when that is smaller and the newer values stay readable */
static int history_form(const char *path, uint32_t i, W5Many *s, W5Many **after, uint32_t k, const uint8_t *nm, uint32_t nl, const uint64_t *pos, uint64_t n, Runs *runs, InList *l, char *err, size_t errlen) {
    W5In *c = &l->c[l->n - 1];
    c->name = (const uint8_t *)kdup(&l->keep, nm, nl); c->name_len = nl;
    Run *run = run_of(runs, nm, nl);
    if (run->n >= OLD_RUN - 1 || in_bytes(c) <= OLD_SMALL || c->kind == W5I_LABELS || c->lossless_yaml || nested_kind(c->kind)) { run->n = 0; return 0; }
    uint32_t was = run->n;
    run->n = 0;
    if (!*after && !(*after = w5set_open_when(path, 2, 0, 0, -2 - ((int64_t)i + 1), err, errlen))) return -1;
    int64_t a = w5set_find_name(*after, nm, nl);
    if (a < 0) return 0;
    uint8_t *kept = (uint8_t *)edit_xmalloc((*after)->rows + 1);
    int rc = w5set_kept(*after, (uint32_t)a, 0, (*after)->rows, kept, err, errlen), all = 1;
    for (uint64_t q = 0; q < n && !rc; q++) all &= kept[pos[q]];
    free(kept);
    if (rc || !all) return rc;
    W5Val old = {0}, new = {0};
    uint32_t ac = (uint32_t)a;
    if (w5set_take(s, &k, 1, pos, n, &old, err, errlen)) return -1;
    if (w5set_take(*after, &ac, 1, pos, n, &new, err, errlen)) { w5v_free(&old); return -1; }
    W5In d;
    if (old_diff(c, &old, &new, &d, &l->keep)) {
        double x = form_size(c), y = diff_size(&d);
        if (y >= 0 && y < x) { l->c[l->n - 1] = d; run_of(runs, nm, nl)->n = was + 1; }
    }
    w5v_free(&old); w5v_free(&new);
    return 0;
}
/* entry i of the log, a change that is folded in now, as the columns and the record of history. *none: nothing to write */
static int make_history(const char *path, const W5Over *o, uint32_t i, Runs *runs, InList *lp, WJBuf *mp, int *none, char *err, size_t errlen) {
    const OvLog *e = &o->log[i];
    *none = 1;
    if (e->kind == OV_SCOPES) return 0;
    if (e->xr != OV_BASE && (e->kind == OV_APPEND || e->kind == OV_ADD)) return 0;       /* the data segment after it tells the same */
    *none = 0;
    W5Many *s = w5set_open_when(path, 2, 0, 0, i, err, errlen), *after = NULL;
    if (!s) return -1;
    WJDoc d; wj_init(&d);
    WJBuf meta = {0};
    InList l = {0};
    Names lost = {0}, names = {0};
    uint64_t *pos = NULL, n = 0;
    int rc = -1;
    int64_t m = -1;
    W5R *x = e->xr == OV_BASE ? NULL : s->ov->xr[e->xr];
    const W5Over *so = s->ov; const OvLog *se = &so->log[i];
    if (x) m = ov_meta(x, &d);
    else if (e->ver) m = ov_meta(s->ov->xr[s->ov->log[i - 1].xr], &d);
    int64_t lst = ov_get(&d, m, "lost"), nms = ov_get(&d, m, "names");
    meta_copy(&meta, ov_names[e->kind], &d, m, e->ver);
    switch (e->kind) {
    case OV_APPEND: js_num(&meta, "rows", e->n); js(&meta, ",\"dummy\":1"); break;
    case OV_ADD:
        for (uint32_t c = 0; c < w5r_ncols(s->gf[e->grp][0]); c++) { uint32_t nl; const uint8_t *nm = w5r_name(s->gf[e->grp][0], c, &nl); names_add(&names, nm, nl); }
        js_names(&meta, "names", &names); js(&meta, ",\"dummy\":1");
        break;
    case OV_INSERT:
        if (ov_positions(so, se, &d, m, s->rows + se->rows, &pos, &n, err, errlen)) goto out;
        *in_add(&l) = in_u64("vcol.c.row", pos, n);
        break;
    case OV_DELETE: case OV_UPDATE: case OV_DROP: {
        if (e->kind == OV_DROP) { n = s->rows; pos = (uint64_t *)edit_xmalloc(n * 8 + 8); for (uint64_t q = 0; q < n; q++) pos[q] = q; }
        else if (ov_positions(so, se, &d, m, s->rows, &pos, &n, err, errlen)) goto out;
        *in_add(&l) = in_u64("vcol.c.row", pos, n);
        if (e->kind == OV_DELETE) {
            uint64_t *ids = ids_all(s, NULL, err, errlen);
            if (!ids) goto out;
            uint64_t *mine = (uint64_t *)kalloc(&l.keep, n * 8 + 8);
            for (uint64_t q = 0; q < n; q++) mine[q] = ids[pos[q]];
            free(ids);
            *in_add(&l) = in_u64("vcol.c.id", mine, n);
        }
        uint32_t kept = 0;
        for (uint32_t k = 0; k < s->ncols; k++) {
            uint32_t nl; int64_t lc; uint8_t *mask;
            const uint8_t *nm = w5set_col_name(s, k, &nl);
            if (e->kind == OV_DROP && !ov_in_list(&d, nms, nm, nl)) continue;
            if (ov_image_col(so, se, &d, m, nm, nl, &lc, &mask, err, errlen)) goto out;
            if (e->kind == OV_UPDATE && lc < 0) { free(mask); continue; }
            if (!e->ver || ov_in_list(&d, lst, nm, nl)) { names_add(&lost, nm, nl); free(mask); continue; }
            if (mask) {                                              /* cells outside the scope: their old values must not get into the file */
                uint64_t a = 0, *p2 = (uint64_t *)edit_xmalloc(n * 8 + 8);
                while (a < n && !mask[a]) a++;
                uint64_t with = a < n ? pos[a] : pos[0];
                for (uint64_t q = 0; q < n; q++) { if (mask[q]) with = pos[q]; p2[q] = with; }
                in_mask(&l, nm, nl, mask, n);
                free(mask);
                int bad = old_values(s, k, p2, n, &l, err, errlen);
                if (!bad && e->kind == OV_UPDATE) bad = history_form(path, i, s, &after, k, nm, nl, p2, n, runs, &l, err, errlen);
                free(p2);
                if (bad) goto out;
            } else if (old_values(s, k, pos, n, &l, err, errlen) || (e->kind == OV_UPDATE && history_form(path, i, s, &after, k, nm, nl, pos, n, runs, &l, err, errlen))) goto out;
            kept++;
        }
        js_names(&meta, "lost", &lost);
        if (e->kind == OV_DROP && nms >= 0) { js(&meta, ",\"names\":"); wj_dump(&d, (uint64_t)nms, 0, &meta); }
        if (e->kind == OV_DROP && !kept) { l.n = 0; js(&meta, ",\"dummy\":1"); }
        break;
    }
    }
    js(&meta, "}");
    if (pos) edit_kept(&l.keep, pos);                                /* the columns point to them */
    pos = NULL;
    *lp = l; *mp = meta; memset(&l, 0, sizeof l); memset(&meta, 0, sizeof meta);
    rc = 0;
out:
    w5set_close(s); w5set_close(after); in_free(&l); wj_free(&d); free(meta.p); free(pos); free(lost.b.p); free(names.b.p);
    return rc;
}
/* ---- history that is written again: h shows the table before the first entry that stays, with all cells (entry -2 - first) */
typedef struct { uint32_t xr, lc, col; uint64_t at, idx; } OldRef;   /* row at of column lc of image xr is cell idx of all cells of column col */
typedef struct { OldRef *p; uint64_t n; } OldRefs;
static int cmp_ref(const void *a, const void *b) { const OldRef *x = a, *y = b; return x->xr != y->xr ? (x->xr < y->xr ? -1 : 1) : x->lc != y->lc ? (x->lc < y->lc ? -1 : 1) : x->at < y->at ? -1 : x->at > y->at; }
static void refs_make(const W5Over *o, OldRefs *r) {
    uint64_t n = 0;
    for (uint32_t k = 0; k < o->ncol; k++) n += o->col[k].nall;
    r->p = (OldRef *)edit_xmalloc(n * sizeof *r->p + 1); r->n = 0;
    for (uint32_t k = 0; k < o->ncol; k++) for (uint64_t q = 0; q < o->col[k].nall; q++) { const OvCell *c = &o->col[k].all[q]; if (c->seg != OV_LOST) r->p[r->n++] = (OldRef){c->seg, c->lc, k, c->at, q}; }
    qsort(r->p, r->n, sizeof *r->p, cmp_ref);
}
static const OldRef *ref_find(const OldRefs *r, uint32_t xr, uint32_t lc, uint64_t at) {
    OldRef k = {xr, lc, 0, at, 0};
    return r->n ? (const OldRef *)bsearch(&k, r->p, r->n, sizeof k, cmp_ref) : NULL;
}
static inline int newer_goes(const OvCol *c, uint64_t i) { return i && c->all[i - 1].phys == c->all[i].phys && c->all[i - 1].seg == OV_LOST; }      /* the value a difference belongs to will not be there */
/* rows [at, at + n) of a stored column of an image, as an input column of the same name */
static int image_in(W5R *x, uint32_t lc, uint64_t at, uint64_t n, W5In *o, W5Keep *keep, char *err, size_t errlen) {
    W5Val v;
    if (nested_type(w5r_dtype(x, lc))) {
        uint32_t nl; const uint8_t *nm = w5r_name(x, lc, &nl);
        const int bad = native_rows(x, w5r_named(x, lc), at, n, o, keep, err, errlen);
        o->name = (const uint8_t *)kdup(keep, nm, nl); o->name_len = nl;
        return bad;
    }
    if (w5r_values(x, lc, at, n, &v, err, errlen)) return -1;
    int rc = val_in(x, lc, &v, o, keep, err, errlen);
    w5v_free(&v);
    if (rc || w5r_dtype(x, lc) != 0xEB) return rc;
    RawYaml y;                                                       /* YAML word for word */
    if ((rc = raw_yaml_open(x, lc, &y, err, errlen))) return rc < 0 ? -1 : 0;
    box_Buf b = {0};
    uint64_t *ends = (uint64_t *)kalloc(keep, n * 8 + 8);
    int any = 0;
    for (uint64_t q = 0; q < n; q++) {
        const uint8_t *p; uint64_t len;
        if (raw_yaml_row(&y, at + q, &p, &len)) any = 1;
        else { uint64_t a = q ? o->ends[q - 1] : 0; p = o->bytes + a; len = o->ends[q] - a; }
        box_put(&b, p, len); ends[q] = b.n;
    }
    free(y.keep);
    if (!any) { free(b.p); return 0; }
    o->bytes = (const uint8_t *)edit_kept(keep, b.p ? b.p : edit_xmalloc(1)); o->ends = ends; o->lossless_yaml = 1;
    return 0;
}
/* the cells rows of a part's column stand for; rows outside the scope get the cell of another row. NULL: the table no longer has the column */
static uint64_t *part_cells(const W5Over *o, const OldRefs *rf, const OvLog *e, uint32_t lc, const OvCol **c) {
    uint64_t *idx = (uint64_t *)edit_xmalloc(e->rows * 8 + 8), with = UINT64_MAX;
    for (uint64_t q = 0; q < e->rows; q++) { const OldRef *r = ref_find(rf, e->xr, lc, e->at + q); idx[q] = r ? r->idx : UINT64_MAX; if (r) { *c = &o->col[r->col]; if (with == UINT64_MAX) with = r->idx; } }
    if (with == UINT64_MAX) { free(idx); return NULL; }
    for (uint64_t q = 0; q < e->rows; q++) { if (idx[q] == UINT64_MAX) idx[q] = with; else with = idx[q]; }
    return idx;
}
/* a column of an image as it is, both groups of a difference together again */
static int image_whole(W5R *x, uint32_t lc, uint64_t at, uint64_t n, W5In *o, W5Keep *keep, char *err, size_t errlen) {
    const int64_t add = old_added(x, lc);
    W5In b;
    if (image_in(x, lc, at, n, o, keep, err, errlen)) return -1;
    if (add < 0) return 0;
    if (image_in(x, (uint32_t)add, at, n, &b, keep, err, errlen)) return -1;
    if (o->kind != W5I_FILES || b.kind != W5I_FILES || b.valid) return edit_fail(err, errlen, "bad difference of an old value");
    uint8_t *p = (uint8_t *)kalloc(keep, (n ? o->ends[n - 1] + b.ends[n - 1] : 0) + 1);
    uint64_t *ends = (uint64_t *)kalloc(keep, n * 8 + 8), to = 0;
    for (uint64_t r = 0; r < n; r++) {
        const uint64_t f = r ? o->ends[r - 1] : 0, g = r ? b.ends[r - 1] : 0;
        memcpy(p + to, o->bytes + f, o->ends[r] - f); to += o->ends[r] - f;
        memcpy(p + to, b.bytes + g, b.ends[r] - g); to += b.ends[r] - g;
        ends[r] = to;
    }
    o->bytes = p; o->ends = ends;
    return 0;
}
enum { AS_IT_IS, WHOLE, ONLY_DIFFERENCE };
/* old values of a part's column (stored as column lc | OV_OLD?) in the wanted form. *ws, *ds (or NULL): the sizes of both forms, ds < 0: there is no difference */
static int part_col(W5Many *h, const OldRefs *rf, const OvLog *e, uint32_t lc, int want, W5In *out, W5Keep *keep, double *ws, double *ds, char *err, size_t errlen) {
    const W5Over *o = h->ov;
    W5R *x = o->xr[e->xr];
    uint32_t nl; const uint8_t *nm = w5r_name(x, lc, &nl);
    int is_old = nl > 9 && !memcmp(nm, "vcol.old.", 9), rc = -1, goes = 0;
    const OvCol *c = NULL;
    uint64_t *idx = NULL;
    W5Val v = {0}, nv = {0};
    if (ws) { *ws = 0; *ds = -1; }
    if (e->kind == OV_UPDATE && (is_old || want != AS_IT_IS || ws)) idx = part_cells(o, rf, e, is_old ? lc | OV_OLD : lc, &c);
    if (!idx) return image_whole(x, lc, e->at, e->rows, out, keep, err, errlen);
    for (uint64_t q = 0; q < e->rows; q++) goes |= newer_goes(c, idx[q]);
    if (is_old && want == AS_IT_IS && !goes) { rc = image_whole(x, lc, e->at, e->rows, out, keep, err, errlen); goto out; }
    if (!is_old) { if (image_in(x, lc, e->at, e->rows, out, keep, err, errlen)) goto out; }
    else {
        W5R *home = c->grp != OV_NOGROUP ? h->gf[c->grp][0] : o->xr[c->hseg];
        uint32_t hl = c->grp != OV_NOGROUP ? c->lc : c->hlc;
        if (ov_old_read(h, c, idx, e->rows, 0, &v, err, errlen)) goto out;
        v.dtype = w5r_dtype(home, hl);
        if (val_in(home, hl, &v, out, keep, err, errlen)) goto out;
        out->mode = 0; out->key = NULL; out->key_len = 0;
        out->name = (const uint8_t *)kdup(keep, nm + 9, nl - 9); out->name_len = nl - 9;
        w5v_free(&v); memset(&v, 0, sizeof v);
    }
    if (goes || out->kind == W5I_LABELS || nested_kind(out->kind) || out->lossless_yaml || in_bytes(out) <= OLD_SMALL || (want != ONLY_DIFFERENCE && !ws)) { if (ws) *ws = form_size(out); rc = 0; goto out; }
    if ((is_old ? ov_old_read(h, c, idx, e->rows, 0, &v, err, errlen) : w5r_values(x, lc, e->at, e->rows, &v, err, errlen)) || ov_newer_read(h, c, idx, e->rows, 0, &nv, err, errlen)) goto out;
    {
        W5In d;
        int ok = old_diff(out, &v, &nv, &d, keep);
        if (ws) { *ws = form_size(out); if (ok) *ds = diff_size(&d); }
        else if (ok) *out = d;
    }
    rc = 0;
out:
    free(idx); w5v_free(&v); w5v_free(&nv);
    return rc;
}
static inline int part_has(const W5Over *o, const OvLog *e, const WJDoc *d, int64_t m, uint32_t lc) { uint32_t nl; const uint8_t *nm = w5r_name(o->xr[e->xr], lc, &nl); return !e->rec || ov_in_list(d, ov_get(d, m, "cols"), nm, nl); }
static inline int plain_col(const W5R *x, uint32_t lc) { uint32_t nl; const uint8_t *nm = w5r_name(x, lc, &nl); return !(nl > 7 && !memcmp(nm, "vcol.c.", 7)) && !(nl > 9 && (!memcmp(nm, "vcol.set.", 9) || !memcmp(nm, "vcol.add.", 9))); }
static inline int added_col(const W5R *x, uint32_t lc) { uint32_t nl; const uint8_t *nm = w5r_name(x, lc, &nl); return nl > 9 && !memcmp(nm, "vcol.add.", 9); }      /* it goes with its vcol.old */
/* entry i of history as columns and record. want: the form of each column of its image, or NULL */
static int part_again(W5Many *h, const OldRefs *rf, uint32_t i, const uint8_t *want, InList *l, WJBuf *meta, char *err, size_t errlen) {
    const W5Over *o = h->ov; const OvLog *e = &o->log[i];
    WJDoc d; wj_init(&d);
    int64_t m = ov_rec(o, e, &d);
    int rc = -1;
    uint64_t *k = NULL, *v = NULL; uint32_t n = m < 0 ? 0 : wj_items(&d, (uint64_t)m, &k, &v), put = 0;
    js(meta, "{");
    for (uint32_t q = 0; q < n; q++) {
        const uint8_t *p = d.text + d.node[k[q]].v.s.a; uint64_t len = d.node[k[q]].v.s.b;
        if (e->rec && ((len == 1 && *p == 'n') || (len == 4 && !memcmp(p, "cols", 4)))) continue;
        if (put++) js(meta, ",");
        wj_quote(p, len, 0, meta); js(meta, ":"); wj_dump(&d, v[q], 0, meta);
    }
    js(meta, "}");
    free(k); free(v);
    if (ov_get(&d, m, "dummy") < 0) for (uint32_t c = 0; c < w5r_ncols(o->xr[e->xr]); c++) {
        W5In one;
        if (!part_has(o, e, &d, m, c) || added_col(o->xr[e->xr], c)) continue;
        if (plain_col(o->xr[e->xr], c) ? part_col(h, rf, e, c, want ? want[c] : AS_IT_IS, &one, &l->keep, NULL, NULL, err, errlen) : image_in(o->xr[e->xr], c, e->at, e->rows, &one, &l->keep, err, errlen)) goto out;
        *in_add(l) = one;
    }
    rc = 0;
out:
    wj_free(&d);
    return rc;
}
/* several changes in one image */
typedef struct { InList l; WJBuf meta; uint64_t rows; } HPart;
typedef struct { HPart *p; uint32_t n; uint64_t rows; } HPack;
static int nested_like(const W5In *a, const W5In *b);
static int same_input(const W5In *a, const W5In *b) {
    if (a->kind != b->kind || a->yaml != b->yaml || a->lossless_yaml != b->lossless_yaml || a->ordered != b->ordered) return 0;
#define ARR_AS(x, y) ((x).code == (y).code && (x).ek == (y).ek && (x).ew == (y).ew && (x).ndim == (y).ndim)
    switch (a->kind) {
    case W5I_NUMBERS: return a->nk == b->nk && a->nw == b->nw;
    case W5I_DATETIME: return a->unit == b->unit;
    case W5I_DECIMAL: return a->places == b->places;
    case W5I_FILES: return a->arr.code == b->arr.code;
    case W5I_CLIPS: return ARR_AS(a->arr, b->arr) && ARR_AS(a->audio, b->audio) && a->has_fps == b->has_fps && a->has_rate == b->has_rate && a->fps == b->fps && a->sample_rate == b->sample_rate;
    case W5I_ARRAY: return ARR_AS(a->arr, b->arr);
    case W5I_STRUCT: case W5I_COMPLEX: case W5I_FRACTION: case W5I_TREE: case W5I_GRAPH: case W5I_MACHINE: case W5I_CODE: return nested_like(a, b);
    case W5I_BYTES: return a->nw == b->nw;
    case W5I_ENUM: return a->nlevels == b->nlevels && !enums_clash(a->lbytes, a->lends, a->numbers, a->nlevels, b->lbytes, b->lends, b->numbers, b->nlevels) && !memcmp(a->states ? a->states : b->lbytes, a->states && b->states ? b->states : b->lbytes, a->states && b->states ? a->nlevels : 0) && !a->states == !b->states;
    case W5I_TABLE: return a->types_len == b->types_len && (!a->types_len || !memcmp(a->types, b->types, a->types_len));
    }
    return 1;
}
static void pack_free(HPack *k) { for (uint32_t q = 0; q < k->n; q++) { in_free(&k->p[q].l); free(k->p[q].meta.p); } free(k->p); memset(k, 0, sizeof *k); }
static int pack_flush(HPack *k, Files *f, const char *tmp, const W5Write *w, char *err, size_t errlen) {
    if (!k->n) return 0;
    int rc = -1;
    InList all = {0};
    WJBuf meta = {0};
    edit_Piece *pc = NULL;
    if (k->n == 1) { rc = put_image(f, tmp, 2, k->p[0].l.c, k->p[0].l.n, &k->p[0].meta, w, err, errlen); goto out; }
    pc = (edit_Piece *)edit_xmalloc((k->rows + k->n + 1) * sizeof *pc);
    js(&meta, "{\"kind\":\"pack\",\"parts\":[");
    for (uint32_t q = 0; q < k->n; q++) {
        HPart *p = &k->p[q];
        Names cols = {0};
        if (q) js(&meta, ",");
        wjb_put(&meta, p->meta.p, p->meta.n - 1);
        js_num(&meta, "n", p->rows);
        for (uint32_t c = 0; c < p->l.n; c++) names_add(&cols, p->l.c[c].name, p->l.c[c].name_len);
        js_names(&meta, "cols", &cols); js(&meta, "}");
        for (uint32_t c = 0; c < p->l.n; c++) {
            const W5In *me = &p->l.c[c];
            if (is_named(all.c, all.n, me->name, me->name_len) >= 0) continue;
            uint32_t np = 0;
            for (uint32_t z = 0; z < k->n; z++) {
                const HPart *y = &k->p[z];
                int at = is_named(y->l.c, y->l.n, me->name, me->name_len);
                if (at >= 0) { if (y->rows) pc[np++] = (edit_Piece){&y->l.c[at], 0, y->rows}; }
                else for (uint64_t r = 0; r < y->rows; r++) pc[np++] = (edit_Piece){me, 0, 1};      /* rows of a change without this column: any value */
            }
            W5In one;
            if (join_in(pc, np, &one, &all.keep, err, errlen)) goto out;
            *in_add(&all) = one;
        }
    }
    js(&meta, "]}");
    rc = put_image(f, tmp, 2, all.c, all.n, &meta, w, err, errlen);
out:
    in_free(&all); free(meta.p); free(pc); pack_free(k);
    return rc;
}
/* one more change, whose memory k takes over; what does not fit goes into the next image */
static int pack_add(HPack *k, InList *l, WJBuf *meta, Files *f, const char *tmp, const W5Write *w, char *err, size_t errlen) {
    for (uint32_t c = 0, had = l->n; c < had; c++) {                  /* every difference goes into the file as its two groups */
        W5In one = l->c[c], add;
        if (one.name_len <= 9 || memcmp(one.name, "vcol.old.", 9)) continue;
        char *nm = (char *)kdup(&l->keep, one.name, one.name_len);
        memcpy(nm, "vcol.add.", 9);
        if (old_split(&one, &add, nm, one.name_len, &l->keep)) { l->c[c] = one; *in_add(l) = add; }
    }
    int fits = k->rows + (l->n ? l->c[0].rows : 0) <= 1u << 20;
    for (uint32_t c = 0; c < l->n && fits; c++) for (uint32_t q = 0; q < k->n && fits; q++) { int at = is_named(k->p[q].l.c, k->p[q].l.n, l->c[c].name, l->c[c].name_len); if (at >= 0) fits = same_input(&k->p[q].l.c[at], &l->c[c]); }
    if (!fits && pack_flush(k, f, tmp, w, err, errlen)) return -1;
    k->p = (HPart *)realloc(k->p, (k->n + 1) * sizeof *k->p); if (!k->p) abort();
    k->p[k->n] = (HPart){*l, *meta, l->n ? l->c[0].rows : 0};
    k->rows += k->p[k->n++].rows;
    memset(l, 0, sizeof *l); memset(meta, 0, sizeof *meta);
    return 0;
}
/* which old values stay whole: for every column the cheapest choice along its changes with never more than `deep` differences in a row (the plan's arborescence with a
   depth limit; every version has one newer neighbour, so it is a shortest path). want[i]: NULL or a form for every column of the image of entry i */
static int choose_forms(W5Many *h, const OldRefs *rf, uint32_t first, uint32_t deep, uint8_t **want, char *err, size_t errlen) {
    const W5Over *o = h->ov;
    typedef struct { uint32_t i, lc, col; double ws, ds; } Touch;
    Touch *t = NULL; uint32_t n = 0;
    int rc = -1;
    for (uint32_t i = first; i < o->nhist; i++) {
        const OvLog *e = &o->log[i];
        if (e->kind != OV_UPDATE) continue;
        uint32_t nc = w5r_ncols(o->xr[e->xr]);
        want[i] = (uint8_t *)edit_xcalloc(nc + 1);
        WJDoc d; wj_init(&d);
        int64_t m = ov_rec(o, e, &d);
        for (uint32_t c = 0; c < nc; c++) {
            if (!plain_col(o->xr[e->xr], c) || !part_has(o, e, &d, m, c)) continue;
            uint32_t nl; const uint8_t *nm = w5r_name(o->xr[e->xr], c, &nl);
            uint32_t lc = nl > 9 && !memcmp(nm, "vcol.old.", 9) ? c | OV_OLD : c;
            const OvCol *col = NULL;
            uint64_t *idx = part_cells(o, rf, e, lc, &col);
            if (!idx) continue;
            free(idx);
            t = (Touch *)realloc(t, (n + 1) * sizeof *t); if (!t) abort();
            t[n] = (Touch){i, c, (uint32_t)(col - o->col), 0, -1};
            W5In one; W5Keep keep = {0};
            int bad = part_col(h, rf, e, c, WHOLE, &one, &keep, &t[n].ws, &t[n].ds, err, errlen);
            w5b_keep_free(&keep);
            if (bad) { wj_free(&d); goto out; }
            n++;
        }
        wj_free(&d);
    }
    for (uint32_t k = 0; k < o->ncol; k++) {
        uint32_t m = 0, *at = (uint32_t *)edit_xmalloc((n + 1) * 4);
        for (uint32_t q = 0; q < n; q++) if (t[q].col == k) at[m++] = q;
        double *cost = (double *)edit_xmalloc((deep + 1) * sizeof *cost);      /* cost[r]: the last r values are differences */
        uint32_t *back = (uint32_t *)edit_xmalloc((m + 1) * 4);                 /* the best r before a whole value */
        for (uint32_t r = 0; r <= deep; r++) cost[r] = r ? 1e300 : 0;
        for (uint32_t q = 0; q <= m; q++) {
            uint32_t best = 0;
            for (uint32_t r = 1; r <= deep; r++) if (cost[r] < cost[best]) best = r;
            back[q] = best;
            if (q == m) break;
            const Touch *x = &t[at[q]];
            double low = cost[best];
            for (uint32_t r = deep; r > 0; r--) cost[r] = x->ds >= 0 ? cost[r - 1] + x->ds : 1e300;
            cost[0] = low + x->ws;
        }
        for (uint32_t q = m, r = back[m]; q > 0; q--) {
            const Touch *x = &t[at[q - 1]];
            want[x->i][x->lc] = r ? ONLY_DIFFERENCE : WHOLE;
            r = r ? r - 1 : back[q - 1];
        }
        free(at); free(cost); free(back);
    }
    rc = 0;
out:
    free(t);
    return rc;
}
/* the history of entries first.. of the log for a table that is written again, into f. deep: 0, or pack all of it with this many differences in a row at most */
static int keep_history(Files *f, const char *tmp, const char *path, const W5Over *o, uint32_t first, uint32_t deep, const W5Write *w, char *err, size_t errlen) {
    uint8_t *again = (uint8_t *)edit_xcalloc(o->nx + 1), **want = (uint8_t **)edit_xcalloc((o->nlog + 1) * sizeof *want);
    uint32_t loose = 0, last = UINT32_MAX;
    int any = 0, olds = 0, rc = -1;
    W5Many *h = NULL;
    OldRefs rf = {0};
    Runs runs = {0};
    HPack pk = {0};
    InList l = {0};
    WJBuf meta = {0};
    box_Map map = {0};
    int mapped = 0;
#define SMALL_ONE(e) (!(e)->rec && o->xlen[(e)->xr] < HISTORY_SMALL)
    for (uint32_t i = first; i < o->nhist; i++) {
        const OvLog *e = &o->log[i];
        if (e->kind == OV_SCOPES) continue;
        loose += SMALL_ONE(e);
        if (e->kind != OV_UPDATE) continue;
        WJDoc d; wj_init(&d);
        int64_t m = ov_rec(o, e, &d);
        for (uint32_t c = 0; c < w5r_ncols(o->xr[e->xr]); c++) {
            uint32_t nl; const uint8_t *nm = w5r_name(o->xr[e->xr], c, &nl);
            if (!plain_col(o->xr[e->xr], c) || !part_has(o, e, &d, m, c)) continue;
            if (nl > 9 && !memcmp(nm, "vcol.old.", 9)) { olds = 1; run_of(&runs, nm + 9, nl - 9)->n++; } else run_of(&runs, nm, nl)->n = 0;
        }
        wj_free(&d);
    }
    int join = deep || loose > HISTORY_LOOSE;
    for (uint32_t i = 0; i < o->nhist; i++) {
        const OvLog *e = &o->log[i];
        if (e->kind == OV_SCOPES) continue;
        if (i < first ? e->rec != NULL : deep || (join && SMALL_ONE(e))) again[e->xr] = 1;      /* a packed image that loses a part, and what is to be packed */
    }
    for (uint32_t i = first; i < o->nhist; i++) any |= again[o->log[i].xr];
    if (first < o->nhist && (any || (olds && o->nhist < o->nlog))) {
        if (!(h = w5set_open_when(path, 2, 0, 0, -2 - (int64_t)first, err, errlen))) goto out;
        refs_make(h->ov, &rf);
        for (uint32_t k = 0; k < h->ov->ncol; k++) {                 /* differences whose newer value goes with this fold */
            const OvCol *c = &h->ov->col[k];
            for (uint64_t q = 0; q < c->nall; q++) if (c->all[q].seg != OV_LOST && (c->all[q].lc & OV_OLD) && newer_goes(c, q)) again[c->all[q].seg] = 1;
        }
        if (deep && choose_forms(h, &rf, first, deep, want, err, errlen)) goto out;
    }
    for (uint32_t i = first; i < o->nlog; i++) {
        const OvLog *e = &o->log[i];
        if (e->kind == OV_SCOPES) continue;
        int none = 0, hold = deep != 0;
        if (!e->hist) { if (make_history(path, o, i, &runs, &l, &meta, &none, err, errlen)) goto out; if (none) continue; }
        else if (again[e->xr]) { if (part_again(h, &rf, i, want[i], &l, &meta, err, errlen)) goto out; hold |= e->rec != NULL || (join && SMALL_ONE(e)); }
        else {
            if (pack_flush(&pk, f, tmp, w, err, errlen)) goto out;
            if (e->xr == last) continue;                             /* the other changes of an image that is copied already */
            last = e->xr;
            char *t = files_new(f, tmp, "history", 2, 0, 0, w5r_rows(o->xr[last]));      /* byte for byte */
            char *whole = vt_file(path);
            int none = !t || (!mapped && map_file(whole, &map, err, errlen));
            free(whole);
            if (none) goto out;
            mapped = 1;
            int fd = v9_open(t, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, tmp_rights(t));
            int bad = fd < 0 || wall(fd, map.p + o->xoff[last], o->xlen[last], 0);
            if (fd >= 0) v9_close_fd(fd);
            if (bad) { edit_fail(err, errlen, "%s: %s", t, strerror(errno)); goto out; }
            continue;
        }
        if (!hold && pack_flush(&pk, f, tmp, w, err, errlen)) goto out;
        if (pack_add(&pk, &l, &meta, f, tmp, w, err, errlen) || (!hold && pack_flush(&pk, f, tmp, w, err, errlen))) goto out;
    }
    rc = pack_flush(&pk, f, tmp, w, err, errlen);
out:
    for (uint32_t i = 0; i < o->nlog; i++) free(want[i]);
    if (mapped) unmap(&map);
    free(want); free(again); free(rf.p); free(runs.p); w5b_keep_free(&runs.keep); in_free(&l); free(meta.p); pack_free(&pk); w5set_close(h);
    return rc;
}
/* a plain file without a row and without a version that needs its images: the columns alone, as a list of one table, which may be empty. Closes *sp */
static int fold_none(const char *path, W5Many **sp, const VHead *head, uint8_t pct, char *err, size_t errlen) {
    W5Keep keep = {0}; W5In *less = NULL; uint32_t n = 0;
    char *tmp = tmp_name(path, "new"), *of = v9_strdup(path);
    if (of && strlen(of) > 21 && !memcmp(of + strlen(of) - 21, ".new-", 5)) of[strlen(of) - 21] = 0;      /* a clean-up writes beside the file (tmp_name): the table has the name of the file */
    char *name = of ? vd_stem(of) : NULL;
    free(of);
    if (!tmp || !name) { free(tmp); free(name); return edit_fail(err, errlen, "no random bytes"); }
    int rc = pt_less(*sp, NULL, 0, &less, &n, &keep, err, errlen);
    if (!rc) {
        const VHead *was = w5_head;
        W5Write w; w5_write_defaults(&w); w.fec_pct = pct;
        const W5TableIn one = {name, less, n, &w, 0};
        const WrTabs a = {&one, 1, 1};
        w5_head = head;
        rc = write_tabs(tmp, &a, &w, err, errlen);
        w5_head = was;
    }
    w5set_close(*sp); *sp = NULL;                                    /* no handle on the file while it is replaced (Windows) */
    if (!rc && rename_held(tmp, path)) rc = edit_fail(err, errlen, "%s: %s", path, strerror(errno));
    if (rc) v9_unlink(tmp);
    free(tmp); free(name); free(less); w5b_keep_free(&keep);
    return rc ? -1 : 0;
}
/* writes the table *sp shows again as one segment (a large one as pieces, table/parts.c), with the history that is still wanted after it. forget: versions below it are dropped (0: none).
   deep: 0, or write all history again, packed, with at most this many differences in a row. The caller holds the lock; *sp is closed */
static int fold_go(const char *path, W5Many **sp, const W5Write *given, uint64_t forget, uint32_t deep, char *err, size_t errlen) {
    W5Write own = *given;
    if (vt_is(path)) { if (vt_opts(path, &own, err, errlen) || vt_settle(path, sp, err, errlen)) return -1; given = &own; }
    W5Many *s = *sp;
    const W5Over *o = s->ov;
    W5Keep keep = {0};
    W5In *cols = NULL;
    uint32_t n = 0, first = o ? o->nlog : 0;
    Kept k;
    memset(&k, 0, sizeof k);
    Files f = {0};
    uint64_t *order = NULL, *ids = NULL;
    char *tmp = NULL;
    uint64_t next = 0;
    int need = 0;
    WJBuf sc = {0};
    int rc = -1, scopes = 0, tail;
    uint8_t pct = given->fec_pct ? given->fec_pct : w5_fec_pct(path);
    VHead head = hdr_plain;                                          /* permissions, and in a partition file salt and id, stay. Its rows keep their ids, by which its set finds them */
    if (!vt_is(path)) { const int is = hdr_head(path, &head); if (is <= 0) return edit_fail(err, errlen, "%s: %s", path, is ? strerror(errno) : "bad header"); }
    const int stamped = hdr_in_set(&head);
    W5Write hold = *given; hold.versioned = 0; hold.keep_days = 0;
    const uint64_t asked = forget;
    forget = ov_over(s, forget);                  /* versions that were kept for some days go with every rewrite */
    for (uint32_t i = 0; o && i < o->nlog; i++) if (o->log[i].ver && o->log[i].ver >= forget) { first = i; break; }
    if (o) scopes = scopes_text(s, &sc);
    tail = scopes || (o && first < o->nlog);
    if (w5_name_from && tail) { edit_fail(err, errlen, "a table with versions or scopes keeps the names of its columns: drop them first"); goto out; }
    if (!s->rows) {                                                  /* all rows were deleted, and kept. As long as a version needs them everything stays as it is; then the table is empty */
        rc = asked && ov_left(s) ? edit_fail(err, errlen, "a table without rows: its versions go all together, or not at all") : ov_left(s) ? 0 : vt_is(path) ? vt_clear(path, sp, &hold, err, errlen) : s->ov ? fold_none(path, sp, &head, pct, err, errlen) : 0;
        goto out;
    }
    if (!scopes) sc.n = 0;                                           /* "{}" is not worth an image */
    if (!deep && (rc = parts_fold(path, sp, given, first, tail, &sc, &head, pct, err, errlen)) != 1) goto out;      /* only the pieces that have old values */
    if (!vt_is(path) && !stamped) head.ident = 1;                    /* a file from before there were uids gets one when all of it is written anew */
    rc = -1;
    if (all_specs(s, &cols, &n, &keep, err, errlen) || edit_gather(s, &k, err, errlen)) goto out;
    for (uint32_t i = 0; w5_name_from && i < n; i++) if (cols[i].name_len == strlen(w5_name_from) && !memcmp(cols[i].name, w5_name_from, cols[i].name_len)) { cols[i].name = (const uint8_t *)w5_name_to; cols[i].name_len = (uint32_t)strlen(w5_name_to); break; }
    if (o && k.order && w5set_nfiles(s) == 1) {                      /* a sorted table without some rows: the order of the others, numbered again */
        uint64_t m = 0, at = 0, all = s->prows;
        int whole = !o->nghost;
        uint64_t *rank = (uint64_t *)edit_xcalloc(all * 8 + 8);
        for (uint64_t q = 0; q < s->rows && whole; q++) { uint64_t p = ov_phys(o, q); if (k.order[p] < all) rank[k.order[p]] = 1; }
        for (uint64_t q = 0; q < all; q++) { uint64_t live = rank[q]; rank[q] = at; at += live; }
        order = (uint64_t *)edit_xmalloc(s->rows * 8 + 8);
        for (uint64_t q = 0; q < s->rows && whole; q++) { uint64_t p = ov_phys(o, q); order[m++] = k.order[p] < all ? rank[k.order[p]] : 0; }
        free(rank);
        free(k.order); k.order = whole ? order : NULL; if (whole) order = NULL;
    }
    W5Write w;
    with_kept(&w, given, &k, n, NULL);
    w.fec_pct = tail ? 0 : pct;
    if ((tail || stamped) && !given->cluster_by && !k.order) w.cluster_by = NULL;
    if (tail || stamped || (vt_is(path) && (!w.cluster_by || (k.order && !given->cluster_by)))) {      /* in a database file always: other writers find their rows by these ids */
        /* history counts rows as they stand: the table is not sorted again */
        if (!(ids = ids_all(s, &next, err, errlen))) goto out;
        need = 1;
    }
    if (given->cluster_by && tail) { edit_fail(err, errlen, "a file with versions or scopes cannot be sorted again: drop them first"); goto out; }
    if (given->cluster_by && stamped) { edit_fail(err, errlen, "a file of a set cannot be sorted again"); goto out; }
    if (!(tmp = tmp_name(path, "new"))) { edit_fail(err, errlen, "no random bytes"); goto out; }
    {
        if (parts_new(tmp, cols, n, &w, need ? ids : NULL, next, &head, err, errlen)) goto out;
    }
    if (tail) {
        if (keep_history(&f, tmp, path, o, first, deep, given, err, errlen)) goto out;
        if (scopes) {
            WJBuf meta = {0};
            js(&meta, "{\"kind\":\"scopes\",\"what\":\"scopes\",\"dummy\":1,\"scopes\":"); wjb_put(&meta, sc.p, sc.n); js(&meta, "}");
            int bad = put_image(&f, tmp, 2, NULL, 0, &meta, given, err, errlen);
            free(meta.p);
            if (bad) goto out;
        }
        V9Stat z;
        if (v9_stat(tmp, &z)) { edit_fail(err, errlen, "%s: %s", tmp, strerror(errno)); goto out; }
        if (w5box_append_fl(tmp, (const char *const *)f.p, f.first, f.rows, f.groups, f.flags, f.n, 1, s->rows, (uint64_t)z.st_size, NULL, err, errlen)) goto out;
        if (pct && fec_add_held(tmp, pct, err, errlen)) goto out;
    }
    w5set_close(s); *sp = s = NULL; o = NULL;                        /* no handle on the file while it is replaced (Windows) */
    if (vt_is(path)) { if (vt_replace(path, tmp, err, errlen) || vt_publish(path, err, errlen)) goto out; }
    else if (rename_held(tmp, path)) { edit_fail(err, errlen, "%s: %s", path, strerror(errno)); goto out; }
    rc = 0;
out:
    if (tmp) { if (rc) v9_unlink(tmp); free(tmp); }
    w5set_close(*sp); *sp = NULL;
    files_free(&f); kept_free(&k); free(cols); free(order); free(ids); free(sc.p);
    w5b_keep_free(&keep);
    return rc;
}
static int fold(const char *path, W5Many **sp, const W5Write *given, uint64_t forget, uint32_t deep, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_FOLD, VCOL_SUB_WRITER, err, errlen);
    int rc_ = fold_go(path, sp, given, forget, deep, err, errlen);
    VLOG_DONE(c_, rc_, path, 0);
    return rc_;
}

/* packs the history: all versions in as few images as possible, each old value whole or as its difference from the next newer one, whichever makes the file smallest */
static int w5_versions_pack_go(const char *path, uint32_t deep, const W5Write *w, char *err, size_t errlen) {
    if (deep > 1000) return edit_fail(err, errlen, "at most 1000 differences in a row");
    W5Lock l;
    W5Many *s = begin(path, &l, err, errlen);
    if (!s) return -1;
    int rc = fold(path, &s, w, 0, deep ? deep : OLD_RUN, err, errlen);
    w5set_close(s);
    w5box_unlock(&l);
    return rc;
}
int w5_versions_pack(const char *path, uint32_t deep, const W5Write *w, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(-1, VCOL_SUB_WRITER, err, errlen);
    int rc_ = w5_versions_pack_go(path, deep, w, err, errlen);
    VLOG_DONE(c_, rc_, path, 0);
    return rc_;
}

/* ---- versions */
/* options for a change, for callers in other languages; free() it. scope: a scope saved in the file, or NULL */
W5Write *w5_change_options(int versioned, const char *scope, const char *label, int purge, uint64_t *version_made) {
    W5Write *w = (W5Write *)edit_xmalloc(sizeof *w);
    w5_write_defaults(w);
    w->versioned = versioned; w->scope_name = scope; w->version_label = label; w->purge = purge; w->version_made = version_made;
    return w;
}
void w5_change_days(W5Write *w, uint32_t days) { if (w) w->keep_days = days; }
int w5set_fields(W5Many *s, uint32_t col, WJBuf *out, char *err, size_t errlen) {
    if (col >= s->ncols) return edit_fail(err, errlen, "no such column");
    uint32_t lc; W5R *r = w5set_home(s, col, &lc);
    return w5r_fields(r, lc, out, err, errlen);
}
int w5_changes_pending(const char *path, uint64_t *changes, uint64_t *bytes, char *err, size_t errlen) {
    W5State st;
    if (w5box_state(path, &st, err, errlen)) return -1;
    *changes = *bytes = 0;
    for (uint32_t k = 0; k < st.nseg; k++) if (st.seg[k].flags == 1) { ++*changes; *bytes += st.seg[k].len; }
    free(st.seg);
    return 0;
}
void w5_versions_free(W5VersionInfo *v, uint32_t n) { for (uint32_t k = 0; v && k < n; k++) { free(v[k].what); free(v[k].label); free(v[k].scope); } free(v); }
int w5_versions(const char *path, W5VersionInfo **out, uint32_t *n, char *err, size_t errlen) {
    *out = NULL; *n = 0;
    W5Many *s = w5set_open(path, 2, err, errlen);
    if (!s) return -1;
    const W5Over *o = s->ov;
    const uint64_t ended = ov_ended(s);
    for (uint32_t i = 0; o && i < o->nlog; i++) {
        const OvLog *e = &o->log[i];
        if (!e->ver || e->ver < ended) continue;
        if (!*n || (*out)[*n - 1].version != e->ver) {
            *out = (W5VersionInfo *)realloc(*out, (*n + 1) * sizeof **out);
            if (!*out) abort();
            memset(&(*out)[*n], 0, sizeof **out);
            (*out)[*n].version = e->ver; ++*n;
        }
        W5VersionInfo *v = &(*out)[*n - 1];
        if (e->xr == OV_BASE) { v->rows += e->kind == OV_APPEND ? e->n : 0; continue; }
        WJDoc d; wj_init(&d);
        int64_t m = ov_rec(o, e, &d);
        W5Keep k = {0};
        const char *t;
        if (!v->what && (t = sc_str(&k, &d, ov_get(&d, m, "what"), NULL))) v->what = v9_strdup(t);
        if (!v->label && (t = sc_str(&k, &d, ov_get(&d, m, "label"), NULL))) v->label = v9_strdup(t);
        if (!v->scope && (t = sc_str(&k, &d, ov_get(&d, m, "scope"), NULL))) v->scope = v9_strdup(t);
        v->time = e->time; if (e->until > v->until) v->until = e->until;
        v->bytes += e->bytes; v->pending |= !e->hist;
        v->rows += e->kind == OV_APPEND ? e->n : ov_get(&d, m, "dummy") >= 0 ? 0 : e->rows;
        w5b_keep_free(&k); wj_free(&d);
    }
    w5set_close(s);
    return 0;
}
static int w5_versions_drop_go(const char *path, uint64_t before, const W5Write *w, char *err, size_t errlen) {
    W5Lock l;
    W5Many *s = begin(path, &l, err, errlen);
    if (!s) return -1;
    int old = 0;
    for (uint32_t i = 0; s->ov && i < s->ov->nlog; i++) old |= s->ov->log[i].ver && s->ov->log[i].ver < before;
    int rc = old ? fold(path, &s, w, before, 0, err, errlen) : 0;
    w5set_close(s);
    w5box_unlock(&l);
    return rc;
}
int w5_versions_drop(const char *path, uint64_t before, const W5Write *w, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(-1, VCOL_SUB_WRITER, err, errlen);
    int rc_ = w5_versions_drop_go(path, before, w, err, errlen);
    VLOG_DONE(c_, rc_, path, 0);
    return rc_;
}
static int put_scopes(const char *path, const char *name, const W5Scope *sc, char *err, size_t errlen) {
    if (!name || !*name || (sc && !sc->nparts)) return edit_fail(err, errlen, "a scope needs a name and at least one part");
    W5Lock l;
    if (may_go(path, VCOL_MAY_WRITE | VCOL_MAY_VERSION | (sc ? MAY_INNER : 0), err, errlen)) return -1;
    W5Many *s = begin(path, &l, err, errlen);
    if (!s) return -1;
    WJBuf t = {0}, m = {0};
    WJDoc d; wj_init(&d);
    W5Write w; w5_write_defaults(&w);
    Files f = {0};
    W5State st = {0};
    int rc = -1, had = 0;
    uint8_t pct = w5_fec_pct(path);
    FecKept *kept = pct && !vt_is(path) ? fec_keep(path) : NULL;
    scopes_text(s, &t);
    int64_t x = wj_parse(&d, t.p, t.n);
    uint64_t *k = NULL, *v = NULL;
    uint32_t n = x >= 0 ? wj_items(&d, (uint64_t)x, &k, &v) : 0, put = 0;
    js(&m, "{\"kind\":\"scopes\",\"what\":\"scopes\",\"dummy\":1,\"scopes\":{");
    for (uint32_t q = 0; q < n; q++) {
        const uint8_t *p = d.text + d.node[k[q]].v.s.a; uint64_t len = d.node[k[q]].v.s.b;
        if (len == strlen(name) && !memcmp(p, name, len)) { had = 1; continue; }
        if (put++) js(&m, ",");
        wj_quote(p, len, 0, &m); js(&m, ":"); wj_dump(&d, v[q], 0, &m);
    }
    free(k); free(v);
    if (sc) { if (put) js(&m, ","); wj_quote((const uint8_t *)name, strlen(name), 0, &m); js(&m, ":"); scope_json(sc, &m); }
    else if (!had) { edit_fail(err, errlen, "no scope '%s' in this file", name); goto out; }
    js(&m, "}}");
    if (w5box_state(path, &st, err, errlen) || put_image(&f, path, 1, NULL, 0, &m, &w, err, errlen)) goto out;
    w5set_close(s); s = NULL;
    if (mark_begin(path) < 0) { edit_fail(err, errlen, "%s: %s", path, strerror(errno)); goto out; }
    if (w5box_append_fl(path, (const char *const *)f.p, f.first, f.rows, f.groups, f.flags, f.n, st.ngroups, st.rows, st.size, NULL, err, errlen)) {
        int fd = vt_is(path) ? -1 : v9_open(path, (O_RDWR | O_CLOEXEC) | O_BINARY);      /* as it was */
        if (fd >= 0) { char e[8]; const int cut = mark_cut(fd, st.size); v9_close_fd(fd); if (pct && !cut) fec_again(path, pct, kept, st.size, e, sizeof e); }
        goto out;
    }
    rc = vt_is(path) ? vt_publish(path, err, errlen) : pct ? fec_again(path, pct, kept, st.size, err, errlen) : 0;
out:
    mark_end();
    fec_keep_free(kept);
    w5set_close(s); files_free(&f); free(st.seg); free(t.p); free(m.p); wj_free(&d);
    w5box_unlock(&l);
    return rc;
}
static int scope_text_ok(const char *name, const W5Scope *s) {
    if (!name || !wj_utf8((const uint8_t *)name, strlen(name))) return 0;
    for (uint32_t k = 0; k < s->nparts; k++) for (uint32_t z = 0; z < s->parts[k].ntests; z++) {
        const W5ScopeTest *t = &s->parts[k].tests[z];
        if ((t->val && !wj_utf8((const uint8_t *)t->val, t->val_len)) || (t->val2 && !wj_utf8((const uint8_t *)t->val2, t->val2_len))) return 0;
    }
    return 1;
}
int w5_scope_save(const char *path, const char *name, const W5Scope *s, char *err, size_t errlen) { if (s && !scope_text_ok(name, s)) return edit_fail(err, errlen, "the name and the values of a scope have to be UTF-8"); return s ? put_scopes(path, name, s, err, errlen) : edit_fail(err, errlen, "no scope given"); }
int w5_scope_drop(const char *path, const char *name, char *err, size_t errlen) { return put_scopes(path, name, NULL, err, errlen); }
int w5_scopes(const char *path, WJBuf *out, char *err, size_t errlen) {
    W5Many *s = w5set_open(path, 2, err, errlen);
    if (!s) return -1;
    out->n = 0;
    scopes_text(s, out);
    w5set_close(s);
    return 0;
}

/* two rows hold the same value */
static int same_cell(const W5Val *a, uint64_t i, const W5Val *b, uint64_t j) {
    int na = a->valid && !a->valid[i], nb = b->valid && !b->valid[j];
    if (na || nb) return na == nb;
    switch (a->kind) {
    case W5V_BYTES: { uint64_t x = i ? a->ends[i - 1] : 0, y = j ? b->ends[j - 1] : 0, n = a->ends[i] - x; return n == b->ends[j] - y && !memcmp(a->bytes + x, b->bytes + y, n); }
    case W5V_LABELS: {
        uint32_t c, e; memcpy(&c, a->data + 4 * i, 4); memcpy(&e, b->data + 4 * j, 4);
        uint64_t x = c ? a->lends[c - 1] : 0, y = e ? b->lends[e - 1] : 0, n = a->lends[c] - x;
        return n == b->lends[e] - y && !memcmp(a->lbytes + x, b->lbytes + y, n);
    }
    case W5V_CLIPS: return same_cell(a->video, i, b->video, j) && same_cell(a->audio, i, b->audio, j);
    case W5V_ARRAY: {
        uint64_t *s = varr_starts(a), *t = varr_starts(b), n = s[i + 1] - s[i];
        int same = n == t[j + 1] - t[j] && !memcmp(a->fixed ? a->shape : a->shapes + i * a->ndim, b->fixed ? b->shape : b->shapes + j * b->ndim, a->ndim * 4) && !memcmp(a->data + s[i] * (uint64_t)a->w, b->data + t[j] * (uint64_t)b->w, n * (uint64_t)a->w);
        free(s); free(t);
        return same;
    }
    case W5V_CHAR: return !memcmp(a->data + 4 * i, b->data + 4 * j, 4);
    default: return !memcmp(a->data + i * (uint64_t)a->w, b->data + j * (uint64_t)b->w, (size_t)a->w);
    }
}
/* what differs between two states of one file: rows of a that b has not (by id), rows of b that a has not, and for a column of both the rows whose value differs.
   Only cells with another source are read and compared */
typedef struct { uint64_t *ia, *ib, *pa, *pb, n, *only_a, na, *only_b, nb; } Match;      /* pa[k] of a and pb[k] of b are one row */
static void match_free(Match *m) { free(m->ia); free(m->ib); free(m->pa); free(m->pb); free(m->only_a); free(m->only_b); }
static int match_rows(W5Many *a, W5Many *b, Match *m, char *err, size_t errlen) {
    memset(m, 0, sizeof *m);
    if (!(m->ia = ids_all(a, NULL, err, errlen)) || !(m->ib = ids_all(b, NULL, err, errlen))) { match_free(m); return -1; }
    W5Map h; w5map_init(&h);
    for (uint64_t q = 0; q < b->rows; q++) w5map_put(&h, &m->ib[q], 8, NULL);
    m->pa = (uint64_t *)edit_xmalloc(a->rows * 8 + 8); m->pb = (uint64_t *)edit_xmalloc(a->rows * 8 + 8);
    m->only_a = (uint64_t *)edit_xmalloc(a->rows * 8 + 8); m->only_b = (uint64_t *)edit_xmalloc(b->rows * 8 + 8);
    uint8_t *seen = (uint8_t *)edit_xcalloc(b->rows + 1);
    for (uint64_t q = 0; q < a->rows; q++) { int64_t e = w5map_get(&h, &m->ia[q], 8); if (e < 0) m->only_a[m->na++] = q; else { m->pa[m->n] = q; m->pb[m->n++] = (uint64_t)e; seen[e] = 1; } }
    for (uint64_t q = 0; q < b->rows; q++) if (!seen[q]) m->only_b[m->nb++] = q;
    free(seen); w5map_free(&h);
    return 0;
}
static void cell_source(W5Many *s, uint32_t col, uint64_t row, OvCell *c) {
    uint64_t p = s->ov ? ov_phys(s->ov, row) : row;
    const OvCell *x = s->ov ? ov_cell_at(&s->ov->col[s->ov_col[col]], p) : NULL;
    if (x) *c = *x;
    else *c = (OvCell){0, p, OV_BASE, s->col_group[col] == OV_NOGROUP ? 0 : s->col_group[col] << 16 | s->col_local[col]};
}
/* k with rows pa[k], pb[k] whose cells differ -> indices into the match; *lost: old values that were not kept, left out */
static int differ_cells(W5Many *a, uint32_t ca, W5Many *b, uint32_t cb, const Match *m, uint64_t **out, uint64_t *n, uint64_t *lost, char *err, size_t errlen) {
    uint64_t *k = (uint64_t *)edit_xmalloc(m->n * 8 + 8), nk = 0, w = 0;
    *n = 0; *lost = 0;
    for (uint64_t q = 0; q < m->n; q++) {
        OvCell x, y;
        cell_source(a, ca, m->pa[q], &x); cell_source(b, cb, m->pb[q], &y);
        if (x.seg == OV_LOST || y.seg == OV_LOST) { ++*lost; continue; }
        if (x.seg != y.seg || x.at != y.at || x.lc != y.lc) k[nk++] = q;
    }
    if (nk) {
        uint64_t *ra = (uint64_t *)edit_xmalloc(nk * 8), *rb = (uint64_t *)edit_xmalloc(nk * 8);
        for (uint64_t q = 0; q < nk; q++) { ra[q] = m->pa[k[q]]; rb[q] = m->pb[k[q]]; }
        W5Val va = {0}, vb = {0};
        int rc = w5set_take(a, &ca, 1, ra, nk, &va, err, errlen) || w5set_take(b, &cb, 1, rb, nk, &vb, err, errlen);
        for (uint64_t q = 0; q < nk && !rc; q++) if (va.kind != vb.kind || va.w != vb.w || !same_cell(&va, q, &vb, q)) k[w++] = k[q];
        w5v_free(&va); w5v_free(&vb); free(ra); free(rb);
        if (rc) { free(k); return -1; }
    }
    *out = k; *n = w;
    return 0;
}
/* for a scope on paths: the documents rows of a column have in the other state (*in NULL: not needed) */
static int other_docs(W5Many *s, uint32_t col, const W5Scope *sc, const uint64_t *rows, uint64_t n, W5Val *v, W5In *in, W5In **ip, char *err, size_t errlen) {
    memset(v, 0, sizeof *v); memset(in, 0, sizeof *in); *ip = NULL;
    uint32_t d = w5set_col_dtype(s, col);
    if (!sc || (d != 0xEA && d != 0xEB) || !n) return 0;
    if (w5set_take(s, &col, 1, rows, n, v, err, errlen)) return -1;
    in->valid = v->valid; in->bytes = v->bytes; in->ends = v->ends; *ip = in;
    return 0;
}
static void js_ids(WJBuf *b, const char *key, const uint64_t *ids, const uint64_t *rows, uint64_t n) { char t[32]; js(b, ",\""); js(b, key); js(b, "\":["); for (uint64_t q = 0; q < n; q++) { snprintf(t, sizeof t, q ? ",%llu" : "%llu", (unsigned long long)ids[rows[q]]); js(b, t); } js(b, "]"); }
int w5_diff(const char *path, uint64_t from, uint64_t to, const char *scope_name, WJBuf *out, char *err, size_t errlen) {
    W5Many *a = w5set_open_at(path, 2, from, err, errlen), *b = a ? w5set_open_at(path, 2, to, err, errlen) : NULL;
    Match m; memset(&m, 0, sizeof m);
    W5Keep keep = {0};
    W5Scope hold; const W5Scope *sc = NULL;
    int rc = -1, some = 0;
    if (!b || match_rows(a, b, &m, err, errlen) || scope_of(b, NULL, scope_name, &hold, &sc, &keep, err, errlen)) goto out;
    out->n = 0;
    js(out, "{\"from\":"); { char t[48]; snprintf(t, sizeof t, "%llu,\"to\":%llu", (unsigned long long)from, (unsigned long long)to); js(out, t); }
    js_ids(out, "rows_removed", m.ia, m.only_a, m.na);
    js_ids(out, "rows_added", m.ib, m.only_b, m.nb);
    Names gone = {0}, new = {0};
    for (uint32_t c = 0; c < a->ncols; c++) { uint32_t nl; const uint8_t *nm = w5set_col_name(a, c, &nl); if (w5set_find_name(b, nm, nl) < 0) names_add(&gone, nm, nl); }
    for (uint32_t c = 0; c < b->ncols; c++) { uint32_t nl; const uint8_t *nm = w5set_col_name(b, c, &nl); if (w5set_find_name(a, nm, nl) < 0) names_add(&new, nm, nl); }
    js_names(out, "columns_removed", &gone); js_names(out, "columns_added", &new);
    js(out, ",\"cells\":[");
    for (uint32_t c = 0; c < a->ncols; c++) {
        uint32_t nl; const uint8_t *nm = w5set_col_name(a, c, &nl);
        int64_t d = w5set_find_name(b, nm, nl);
        if (d < 0) continue;
        uint64_t *k, n, lost, w = 0; uint8_t *mask; int none;
        if (differ_cells(a, c, b, (uint32_t)d, &m, &k, &n, &lost, err, errlen)) goto out;
        W5Val ov; W5In od, *op;
        for (uint64_t q = 0; q < n; q++) m.only_a[q] = m.pa[k[q]];     /* its rows are printed already: room for other row numbers */
        if (other_docs(a, c, sc, m.only_a, n, &ov, &od, &op, err, errlen)) { free(k); goto out; }
        for (uint64_t q = 0; q < n; q++) k[q] = m.pb[k[q]];
        int bad = scope_mask(b, sc, nm, nl, k, n, op, &mask, &none, err, errlen);
        w5v_free(&ov);
        if (bad) { free(k); goto out; }
        for (uint64_t q = 0; q < n && !none; q++) if (!mask || mask[q]) k[w++] = k[q];
        free(mask);
        if (w || lost) {
            js(out, some++ ? ",{\"column\":" : "{\"column\":"); wj_quote(nm, nl, 0, out);
            js_ids(out, "rows", m.ib, k, w);
            if (lost) js_num(out, "not_kept", lost);
            js(out, "}");
        }
        free(k);
    }
    js(out, "]}");
    rc = 0;
out:
    match_free(&m); w5b_keep_free(&keep); w5set_close(a); w5set_close(b);
    return rc;
}
/* the table, or the cells of a scope, as before change `version`: one change like any other */
static int w5_restore_go(const char *path, uint64_t version, const char *scope_name, const W5Write *w, char *err, size_t errlen) {
    W5Lock l;
    if (!version) return edit_fail(err, errlen, "no version 0");
    W5Many *s = begin(path, &l, err, errlen), *old = NULL;
    if (!s) return -1;
    int rc = -1;
    Match m; memset(&m, 0, sizeof m);
    W5Keep keep = {0};
    InList set = {0}, ins = {0}, add = {0};
    W5Scope hold; const W5Scope *sc = NULL;
    uint64_t *ids = NULL;
    char **drop = NULL; uint32_t nd = 0, np = 0;
    SetPart *parts = (SetPart *)edit_xcalloc((s->ncols + 1) * sizeof *parts);
    W5In *sets = (W5In *)edit_xcalloc((s->ncols + 1) * sizeof *sets);
    if (version < ov_ended(s)) { edit_fail(err, errlen, "version %llu was kept for some days, and they are over", (unsigned long long)version); goto out; }
    if (!(old = w5set_open_when(path, 2, 0, version, -1, err, errlen)) || match_rows(s, old, &m, err, errlen) || scope_of(s, NULL, scope_name, &hold, &sc, &keep, err, errlen)) goto out;
    drop = (char **)edit_xcalloc((s->ncols + 1) * sizeof *drop);
    for (uint32_t c = 0; c < s->ncols; c++) {
        uint32_t nl; const uint8_t *nm = w5set_col_name(s, c, &nl);
        int64_t d = w5set_find_name(old, nm, nl);
        if (d < 0) { if (!sc) { drop[nd] = (char *)kdup(&keep, nm, nl); drop[nd++][nl] = 0; } continue; }
        uint64_t *k, n, lost, *cur; uint8_t *mask; int none;
        if (differ_cells(s, c, old, (uint32_t)d, &m, &k, &n, &lost, err, errlen)) goto out;
        if (lost && !sc) { free(k); edit_fail(err, errlen, "column '%.*s': %llu old values were not kept; restore a scope", (int)nl, nm, (unsigned long long)lost); goto out; }
        cur = (uint64_t *)kalloc(&keep, n * 8 + 8);
        for (uint64_t q = 0; q < n; q++) cur[q] = m.pa[k[q]];
        uint64_t *from = (uint64_t *)edit_xmalloc(n * 8 + 8), w2 = 0;
        W5Val ov; W5In od, *op;
        for (uint64_t q = 0; q < n; q++) from[q] = m.pb[k[q]];
        int bad = other_docs(old, (uint32_t)d, sc, from, n, &ov, &od, &op, err, errlen);
        if (bad) { mask = NULL; none = 1; }
        else { bad = scope_mask(s, sc, nm, nl, cur, n, op, &mask, &none, err, errlen); w5v_free(&ov); }
        /* only the cells that differ: the others stay as they are, in the older versions too */
        for (uint64_t q = 0; q < n && !none && !bad; q++) if (!mask || mask[q]) { from[w2] = m.pb[k[q]]; cur[w2++] = cur[q]; }
        free(k); free(mask);
        W5Val v = {0};
        uint32_t col = (uint32_t)d;
        if (!bad && w2) {
            if (!(bad = w5set_take(old, &col, 1, from, w2, &v, err, errlen))) {
                uint32_t lc; W5R *h = w5set_home(s, c, &lc);
                bad = val_in(h, lc, &v, &sets[np], &set.keep, err, errlen) || yaml_in(old, (uint32_t)d, from, w2, &sets[np], &set.keep, err, errlen);
                w5v_free(&v);
            }
            sets[np].name = (const uint8_t *)kdup(&set.keep, nm, nl); sets[np].name_len = nl;
            parts[np] = (SetPart){cur, w2, &sets[np], 1}; np++;
        }
        free(from);
        if (bad) goto out;
    }
    Change ch = {.what = "restore", .set = parts, .nset = np};
    if (!sc) {
        ch.del = m.only_a; ch.ndel = m.na; ch.drop = (const char *const *)drop; ch.ndrop = nd;
        if (m.nb) {                                                  /* rows that came back, with the ids they had */
            ids = (uint64_t *)edit_xmalloc(m.nb * 8);
            for (uint64_t q = 0; q < m.nb; q++) ids[q] = m.ib[m.only_b[q]];
            for (uint32_t c = 0; c < s->ncols; c++) {
                uint32_t nl; const uint8_t *nm = w5set_col_name(s, c, &nl);
                int64_t d = w5set_find_name(old, nm, nl);
                if (d < 0) continue;
                if (old_values(old, (uint32_t)d, m.only_b, m.nb, &ins, err, errlen)) goto out;
                ins.c[ins.n - 1].name = (const uint8_t *)kdup(&ins.keep, nm, nl);
            }
            ch.ins_pos = m.only_b; ch.ins_ids = ids; ch.nins = m.nb; ch.ins = ins.c; ch.nins_cols = ins.n;
        }
        for (uint32_t c = 0; c < old->ncols; c++) {
            uint32_t nl; const uint8_t *nm = w5set_col_name(old, c, &nl);
            if (w5set_find_name(s, nm, nl) >= 0) continue;
            uint64_t *all = row_range(0, old->rows);
            int bad = old_values(old, c, all, old->rows, &add, err, errlen);
            free(all);
            if (bad) goto out;
            add.c[add.n - 1].name = (const uint8_t *)kdup(&add.keep, nm, nl);
        }
    }
    w5set_close(old); old = NULL;
    if (ch.nset || ch.ndel || ch.ndrop || ch.nins) rc = commit(path, &s, &ch, w, NULL, NULL, err, errlen); else rc = 0;
    if (!rc && add.n) {                                              /* columns that came back: a change of their own, on the rows as they are now */
        W5Write w2 = *w; w2.version_made = NULL;
        Change c2 = {.what = "restore", .cols = add.c, .ncols = add.n};
        if (!s && !(s = w5set_open_ex(path, 2, 0, err, errlen))) rc = -1;
        else rc = commit(path, &s, &c2, &w2, NULL, NULL, err, errlen);
    }
out:
    match_free(&m); in_free(&set); in_free(&ins); in_free(&add); w5b_keep_free(&keep);
    free(ids); free(drop); free(parts); free(sets);
    w5set_close(old); w5set_close(s);
    w5box_unlock(&l);
    return rc;
}
int w5_restore(const char *path, uint64_t version, const char *scope_name, const W5Write *w, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_UPDATE, VCOL_SUB_WRITER, err, errlen);
    int rc_ = w5_restore_go(path, version, scope_name, w, err, errlen);
    VLOG_DONE(c_, rc_, path, 0);
    return rc_;
}
