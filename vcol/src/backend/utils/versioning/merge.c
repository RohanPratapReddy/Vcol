/* merge.c: merge, rebase, pick, revert, squash, stash, and the conflicts they leave (design: .dmp/.versions/05, sections 6 and 7). Part of vcol.c, behind versioning.c; compiled by itself it is
 * empty.
 *
 * THREE STATES: C, from which both sides come | A ("ours"), the branch that gets something | B ("theirs"), what it gets. Every operation is a list of such steps:
 *     merge  C = newest common version, B = the other version          pick x    C = parent of x, B = x
 *     revert x  C = x, B = parent of x                                 rebase    one step like pick for every version of the branch, A = the last result
 * A step finds what A and B changed since C (vvd_delta) and gives every cell, row, column, table, name and rule a side. Where both changed the same thing differently, it is a CONFLICT with a
 * number. Finding them needs no result: nothing is written, and nothing of the branch changes, until every conflict has an answer. The numbers are always the same for the same three states.
 *
 * WHAT WAITS stands in "<name>.versions/merge-<branch>.json": the operation, its steps, how far it is, the conflicts and their answers. vvr_finish does the step again with the answers. */
#ifndef VCOL_UTILS_INSIDE
typedef int vvm_merge_part_of_vcol_c;
#else

#define VVM_LISTED 100000u                                            /* conflicts one by one; of more, all together can only be ours or theirs */

/* ================================================================ rows of two versions mixed */

typedef struct { uint64_t at, a, b, n; } VvmPiece;                    /* rows at .. at + n of the result: rows a .. of A and b .. of B are the same rows; VVL_NONE: not on that side */
typedef struct { char *name; uint32_t ia, ib; int from_b; uint64_t *oa, *ob, no, cap; } VvmCol;      /* its column in A and B, VVL_NONE32: none. from_b: rows of both take B. oa rising: row oa[k] of A takes the value of row ob[k] of B */
struct VvmMix { W5Many *a, *b; VvmPiece *p; uint64_t np, cap, rows; VvmCol *col; uint32_t ncol; };
static void vvm_mix_free(VvmMix *m) {
    if (!m) return;
    for (uint32_t c = 0; c < m->ncol; c++) { free(m->col[c].name); free(m->col[c].oa); free(m->col[c].ob); }
    w5set_close(m->a); w5set_close(m->b);
    free(m->col); free(m->p); free(m);
}
static void vvm_piece(VvmMix *m, uint64_t a, uint64_t b, uint64_t n) {
    if (!n) return;
    VvmPiece *l = m->np ? &m->p[m->np - 1] : NULL;
    if (l && (a == VVL_NONE ? l->a == VVL_NONE : l->a != VVL_NONE && l->a + l->n == a) && (b == VVL_NONE ? l->b == VVL_NONE : l->b != VVL_NONE && l->b + l->n == b)) l->n += n;
    else {
        if (m->np == m->cap) { m->cap = m->cap * 2 + 32; m->p = (VvmPiece *)conv_xrealloc(m->p, (size_t)m->cap * sizeof *m->p); }
        m->p[m->np++] = (VvmPiece){m->rows, a, b, n};
    }
    m->rows += n;
}
static uint64_t vvm_step(const VvmMix *m) {
    const uint64_t a = m->a ? vvd_batch(m->a) : UINT64_MAX, b = m->b ? vvd_batch(m->b) : UINT64_MAX, s = a < b ? a : b;
    return s < VVD_BATCH ? s : VVD_BATCH;
}
/* rows at .. at + n (n 0: only what kind of columns there are) */
static int vvm_rows(VvmMix *m, uint64_t at, uint64_t n, InList *l, char *err, size_t errlen) {
    uint64_t lo = 0, hi = m->np;
    while (hi - lo > 1) { const uint64_t x = lo + (hi - lo) / 2; if (m->p[x].at <= at) lo = x; else hi = x; }
    uint64_t *pa = (uint64_t *)box_xmalloc((size_t)(n + 1) * 8), *pb = (uint64_t *)box_xmalloc((size_t)(n + 1) * 8);
    uint8_t *from = (uint8_t *)box_xmalloc((size_t)n + 1);            /* 0 a row of pa, 1 of pb, 2 none: null */
    int rc = VU_OK;
    for (uint32_t c = 0; c < m->ncol && !rc; c++) {
        const VvmCol *x = &m->col[c];
        uint64_t na = 0, nb = 0, nulls = 0, q = 0, o = 0;
        for (uint64_t k = lo; q < n; k++) {
            const VvmPiece *p = &m->p[k];
            const uint64_t skip = at + q - p->at, len = p->n - skip < n - q ? p->n - skip : n - q;
            const int side = p->a != VVL_NONE && p->b != VVL_NONE ? (x->from_b || x->ia == VVL_NONE32 ? 1 : 0) : p->a != VVL_NONE ? 0 : 1;
            const uint64_t first = (side ? p->b : p->a) + skip;
            if ((side ? x->ib : x->ia) == VVL_NONE32) { memset(from + q, 2, (size_t)len); nulls += len; }
            else if (side) { for (uint64_t z = 0; z < len; z++) { from[q + z] = 1; pb[nb++] = first + z; } }
            else {
                const int mix = p->b != VVL_NONE && x->no;            /* cells that B changed */
                if (mix) { uint64_t i = 0, j = x->no; while (i < j) { const uint64_t y = i + (j - i) / 2; if (x->oa[y] < first) i = y + 1; else j = y; } o = i; }
                for (uint64_t z = 0; z < len; z++) {
                    if (mix && o < x->no && x->oa[o] == first + z) { from[q + z] = 1; pb[nb++] = x->ob[o++]; } else { from[q + z] = 0; pa[na++] = first + z; }
                }
            }
            q += len;
        }
        const uint64_t zero = 0;
        W5Many *some = x->ia != VVL_NONE32 && m->a ? m->a : m->b;     /* for nulls: any value of the column, of which only the type counts */
        InList la = {0}, lb = {0}, ln = {0};
        if (na || !(nb || nulls)) { if (x->ia != VVL_NONE32) rc = vvd_input(m->a, &x->ia, 1, pa, 0, na, &la, err, errlen); else rc = vvd_input(m->b, &x->ib, 1, pb, 0, 0, &la, err, errlen); }
        if (!rc && nb) rc = vvd_input(m->b, &x->ib, 1, pb, 0, nb, &lb, err, errlen);
        if (!rc && nulls) rc = vvd_input(some, some == m->a ? &x->ia : &x->ib, 1, &zero, 0, 1, &ln, err, errlen);
        if (!rc) {
            edit_Piece *e = (edit_Piece *)box_xmalloc((size_t)(n + 1) * sizeof *e);
            uint32_t ne = 0;
            uint64_t ua = 0, ub = 0;
            for (uint64_t z = 0, y; z < n; z = y) {
                for (y = z + 1; y < n && from[y] == from[z] && from[z] != 2; y++) { }
                if (from[z] == 0) { e[ne++] = (edit_Piece){la.c, ua, ua + (y - z)}; ua += y - z; }
                else if (from[z] == 1) { e[ne++] = (edit_Piece){lb.c, ub, ub + (y - z)}; ub += y - z; }
                else e[ne++] = (edit_Piece){ln.c, 0, 1};
            }
            if (!ne) e[ne++] = (edit_Piece){la.c, 0, 0};
            W5In r;
            W5Keep one = {0};
            if (join_in(e, ne, &r, &one, err, errlen)) rc = vpt_w5(err, VU_E_SCHEMA);
            else {
                if (nulls) {
                    uint8_t *v = (uint8_t *)kalloc(&one, n + 1);
                    if (r.valid) memcpy(v, r.valid, (size_t)n); else memset(v, 1, (size_t)n);
                    for (uint64_t z = 0; z < n; z++) if (from[z] == 2) v[z] = 0;
                    r.valid = v;
                    if (r.kind == W5I_DATETIME) {                     /* there a null is a value of its own */
                        int64_t *d = (int64_t *)kdup(&one, r.values, (size_t)n * 8);
                        for (uint64_t z = 0; z < n; z++) if (from[z] == 2) d[z] = INT64_MIN;
                        r.values = d; r.valid = NULL;
                    }
                }
                r.name = (const uint8_t *)x->name; r.name_len = (uint32_t)strlen(x->name);
                W5In out;
                if (w5b_copy(&r, &out, &l->keep, err, errlen)) rc = vpt_w5(err, VU_E_OTHER); else *in_add(l) = out;      /* the parts of a joined column may lie in the three lists */
            }
            w5b_keep_free(&one);
            free(e);
        }
        in_free(&la); in_free(&lb); in_free(&ln);
    }
    free(pa); free(pb); free(from);
    return rc;
}

/* ================================================================ conflicts */

enum { VVM_CELL = 0, VVM_ROW, VVM_KEY, VVM_COLUMN, VVM_TABLE, VVM_NAME, VVM_RULE, VVM_KINDS };
static const char *const vvm_kind[VVM_KINDS] = {"cell", "row", "key", "column", "table", "name", "rule"};
static const char *const vvm_take[3] = {NULL, "ours", "theirs"};
typedef struct { int kind, take; char *db, *table, *column, *before, *ours, *theirs, *value; int64_t row; } VvmCon;      /* before, ours, theirs: JSON. value: text given for a cell */
typedef struct { uint32_t tab, col; uint64_t row; char *value; } VvmFix;      /* a given value: of row `row` of A */
typedef struct { int from; uint32_t k; VvmMix *mix; } VvmFrom;        /* a table of the result: 1 table k of A, 2 of B, 3 mix, 0 it has no rows */
typedef struct {
    const VvdChain *c, *a, *b;
    int all;                                                          /* the answer to everything that has none, VVR_ASK */
    const VvmCon *in; uint64_t nin;                                   /* answers */
    VvmCon *con; uint64_t ncon, listed, open;                         /* found: all, those in con, those without an answer */
    VvdState st; VvmFrom *from;                                       /* the result */
    VvmFix *fix; uint32_t nfix;
} VvmPlan;
static void vvm_con_free(VvmCon *c, uint64_t n) {
    for (uint64_t k = 0; k < n; k++) { free(c[k].db); free(c[k].table); free(c[k].column); free(c[k].before); free(c[k].ours); free(c[k].theirs); free(c[k].value); }
    free(c);
}
static void vvm_plan_free(VvmPlan *p) {
    vvm_con_free(p->con, p->listed);
    for (uint32_t k = 0; k < p->st.n; k++) if (p->from) vvm_mix_free(p->from[k].mix);
    for (uint32_t k = 0; k < p->nfix; k++) free(p->fix[k].value);
    free(p->fix); free(p->from); vvd_state_free(&p->st);
    p->con = NULL; p->from = NULL; p->fix = NULL;
}
static char *vvm_buf(WJBuf *b) { char *s = b->n ? vu_dup(b->p, (size_t)b->n) : NULL; free(b->p); memset(b, 0, sizeof *b); return s; }
static void vvm_buf_drop(WJBuf *b) { free(b->p); memset(b, 0, sizeof *b); }
/* one more; before, ours, theirs are taken over. -> the side that counts: VVR_OURS, VVR_THEIRS; *value (may be NULL): a given one, borrowed */
static int vvm_ask(VvmPlan *p, int kind, const VvdTab *t, const char *column, int64_t row, WJBuf *before, WJBuf *ours, WJBuf *theirs, const char **value) {
    const uint64_t n = p->ncon++;
    int take = n < p->nin && p->in[n].take ? p->in[n].take : p->all;
    const char *given = n < p->nin ? p->in[n].value : NULL;
    if (value) *value = given;
    if (!take && !given) p->open++;
    if (n < VVM_LISTED) {
        p->con = (VvmCon *)conv_xrealloc(p->con, (size_t)(p->listed + 1) * sizeof *p->con);
        VvmCon *c = &p->con[p->listed++];
        memset(c, 0, sizeof *c);
        c->kind = kind; c->take = take; c->db = v9_strdup(t->db); c->table = v9_strdup(t->name); c->column = column ? v9_strdup(column) : NULL; c->row = row; c->value = given ? v9_strdup(given) : NULL;
        c->before = before ? vvm_buf(before) : NULL; c->ours = ours ? vvm_buf(ours) : NULL; c->theirs = theirs ? vvm_buf(theirs) : NULL;
    } else { if (before) vvm_buf_drop(before); if (ours) vvm_buf_drop(ours); if (theirs) vvm_buf_drop(theirs); }
    return take ? take : VVR_OURS;
}
static int vvm_row_json(W5Many *s, uint64_t row, WJBuf *o, char *err, size_t errlen) {
    int rc = VU_OK;
    vu_s(o, "{");
    for (uint32_t c = 0; c < w5set_ncols(s) && !rc; c++) { uint32_t nl; const uint8_t *nm = w5set_col_name(s, c, &nl); if (c) vu_s(o, ","); vvr_qn(o, (const char *)nm, nl); vu_s(o, ":"); rc = vvr_cell(s, c, row, o, err, errlen); }
    vu_s(o, "}");
    return rc;
}

/* ================================================================ the rows of one table */

static int64_t vvm_find(const W5Many *s, const uint8_t *name, uint32_t nl, uint32_t dtype) {      /* that column with that type, -1 */
    const int64_t x = s ? w5set_find_name(s, name, nl) : -1;
    return x >= 0 && vvd_dtype_same(w5set_col_dtype(s, (uint32_t)x), dtype) ? x : -1;
}
static const VvdDCol *vvm_dcol(const VvdDelta *d, int64_t c) { return c >= 0 && (uint32_t)c < d->ncol ? &d->col[c] : NULL; }
static VvmCol *vvm_col(VvmMix *m, const uint8_t *name, uint32_t nl, int64_t ia, int64_t ib) {
    m->col = (VvmCol *)conv_xrealloc(m->col, ((size_t)m->ncol + 1) * sizeof *m->col);
    VvmCol *c = &m->col[m->ncol++];
    memset(c, 0, sizeof *c);
    c->name = vu_dup(name, nl); c->ia = ia < 0 ? VVL_NONE32 : (uint32_t)ia; c->ib = ib < 0 ? VVL_NONE32 : (uint32_t)ib;
    return c;
}
static int vvm_cmp_u64(const void *x, const void *y) { const uint64_t a = *(const uint64_t *)x, b = *(const uint64_t *)y; return (a > b) - (a < b); }
/* rows of C in which this side changed a cell, each once */
static uint64_t *vvm_changed(const VvdDelta *d, uint64_t *n) {
    uint64_t m = 0, k = 0, u = 0;
    for (uint32_t c = 0; c < d->ncol; c++) m += d->col[c].n;
    uint64_t *p = (uint64_t *)box_xmalloc((size_t)(m + 1) * 8);
    for (uint32_t c = 0; c < d->ncol; c++) { if (d->col[c].n) memcpy(p + k, d->col[c].pa, (size_t)d->col[c].n * 8); k += d->col[c].n; }
    qsort(p, (size_t)m, 8, vvm_cmp_u64);
    for (k = 0; k < m; k++) if (!u || p[u - 1] != p[k]) p[u++] = p[k];
    *n = u;
    return p;
}
static uint64_t vvm_from(const uint64_t *p, uint64_t n, uint64_t v) { uint64_t lo = 0, hi = n; while (lo < hi) { const uint64_t m = lo + (hi - lo) / 2; if (p[m] < v) lo = m + 1; else hi = m; } return lo; }
/* do rows ra[k] of a and rb[k] of b have the same values in these columns? same[k] */
static int vvm_same(W5Many *a, const uint32_t *ca, const uint64_t *ra, W5Many *b, const uint32_t *cb, const uint64_t *rb, uint32_t nc, uint64_t n, uint8_t *same, char *err, size_t errlen) {
    static const uint64_t seed[2] = {0x6A09E667F3BCC908ull, 0xBB67AE8584CAA73Bull};
    memset(same, 1, (size_t)n);
    for (uint32_t c = 0; c < nc; c++) {
        VvdDCol x = {.ca = ca[c], .cb = cb[c]};
        const int rc = vvd_test(a, b, &x, ra, rb, n, seed, err, errlen);
        for (uint64_t k = 0, q = 0; k < n && q < x.n; k++) if (ra[k] == x.pa[q] && rb[k] == x.pb[q]) { same[k] = 0; q++; }      /* both in the order they were asked */
        free(x.pa); free(x.pb);
        if (rc) return rc;
    }
    return VU_OK;
}
typedef struct { uint64_t a, b; int take; } VvmDup;                   /* rows with one key, added on both sides. take: VVR_OURS, VVR_THEIRS */
static int vvm_cmp_dup_b(const void *x, const void *y) { const VvmDup *a = (const VvmDup *)x, *b = (const VvmDup *)y; return (a->b > b->b) - (a->b < b->b); }
static int vvm_cmp_dup_a(const void *x, const void *y) { const VvmDup *a = (const VvmDup *)x, *b = (const VvmDup *)y; return (a->a > b->a) - (a->a < b->a); }
static int vvm_dups(VvmPlan *p, const VvdTab *t, const VvmMix *m, const char *key, const VvdDelta *da, const VvdDelta *db, VvmDup **out, uint64_t *n, char *err, size_t errlen) {
    static const uint64_t seed[2] = {0x3C6EF372FE94F82Bull, 0xA54FF53A5F1D36F1ull};
    *out = NULL; *n = 0;
    if (!key || !m->a || !m->b || !da->in || !db->in) return VU_OK;
    const int64_t ka = w5set_find_name(m->a, (const uint8_t *)key, (uint32_t)strlen(key)), kb = w5set_find_name(m->b, (const uint8_t *)key, (uint32_t)strlen(key));
    if (ka < 0 || kb < 0) return VU_OK;
    uint64_t *pa, *pb, na, nb;
    vvd_views(da, 1, &pa, &na); vvd_views(db, 1, &pb, &nb);
    uint64_t *h = (uint64_t *)box_xcalloc((size_t)(na + nb + 1) * 16);
    int rc = VU_OK;
    for (int side = 0; side < 2 && !rc; side++) {
        const uint64_t cnt = side ? nb : na;
        const uint32_t col = (uint32_t)(side ? kb : ka);
        for (uint64_t at = 0; at < cnt && !rc; at += VVD_BATCH) {
            const uint64_t q = cnt - at < VVD_BATCH ? cnt - at : VVD_BATCH;
            W5Val v;
            if (w5set_take(side ? m->b : m->a, &col, 1, (side ? pb : pa) + at, q, &v, err, errlen)) { rc = vpt_w5(err, VU_E_CORRUPT); break; }
            vvd_hash_val(&v, seed, h + 2 * ((side ? na : 0) + at));
            w5v_free(&v);
        }
    }
    if (!rc) {
        VvdKey *x = vvd_keys(h, na), *y = vvd_keys(h + 2 * na, nb);
        VvmDup *d = (VvmDup *)box_xmalloc((size_t)((na < nb ? na : nb) + 1) * sizeof *d);
        uint64_t nd = 0;
        for (uint64_t i = 0, j = 0; i < na && j < nb;) {
            if (vvd_same_key(&x[i], &y[j])) { d[nd++] = (VvmDup){pa[x[i].i], pb[y[j].i], VVR_OURS}; i++; j++; }
            else if (x[i].h0 < y[j].h0 || (x[i].h0 == y[j].h0 && x[i].h1 < y[j].h1)) i++; else j++;
        }
        free(x); free(y);
        qsort(d, (size_t)nd, sizeof *d, vvm_cmp_dup_a);
        uint32_t *ca = (uint32_t *)box_xmalloc(((size_t)m->ncol + 1) * 4), *cb = (uint32_t *)box_xmalloc(((size_t)m->ncol + 1) * 4), nc = 0;
        for (uint32_t c = 0; c < m->ncol; c++) if (m->col[c].ia != VVL_NONE32 && m->col[c].ib != VVL_NONE32) { ca[nc] = m->col[c].ia; cb[nc++] = m->col[c].ib; }
        uint64_t *ra = (uint64_t *)box_xmalloc((size_t)(nd + 1) * 8), *rb = (uint64_t *)box_xmalloc((size_t)(nd + 1) * 8);
        uint8_t *same = (uint8_t *)box_xmalloc((size_t)nd + 1);
        for (uint64_t k = 0; k < nd; k++) { ra[k] = d[k].a; rb[k] = d[k].b; }
        rc = vvm_same(m->a, ca, ra, m->b, cb, rb, nc, nd, same, err, errlen);
        for (uint64_t k = 0; k < nd && !rc; k++) {
            if (same[k]) continue;
            WJBuf o = {0}, r = {0};
            if (p->ncon < VVM_LISTED && !(rc = vvm_row_json(m->a, d[k].a, &o, err, errlen))) rc = vvm_row_json(m->b, d[k].b, &r, err, errlen);
            d[k].take = vvm_ask(p, VVM_KEY, t, key, (int64_t)d[k].a, NULL, &o, &r, NULL);
        }
        free(ca); free(cb); free(ra); free(rb); free(same);
        *out = d; *n = nd;
    }
    free(h); free(pa); free(pb);
    return rc;
}
/* the columns of the result, with their conflicts; then the cells both sides have */
static int vvm_columns(VvmPlan *p, uint32_t ti, const VvdTab *t, VvmMix *m, W5Many *c, const VvdDelta *da, const VvdDelta *db, char *err, size_t errlen) {
    int rc = VU_OK;
    W5Many *a = m->a, *b = m->b;
    const uint32_t na = a ? w5set_ncols(a) : 0, nb = b ? w5set_ncols(b) : 0;
    for (uint32_t j = 0; j < na && !rc; j++) {
        uint32_t nl; const uint8_t *nm = w5set_col_name(a, j, &nl);
        const uint32_t dt = w5set_col_dtype(a, j);
        const int64_t ib = vvm_find(b, nm, nl, dt), ic = vvm_find(c, nm, nl, dt), other = b && ib < 0 ? w5set_find_name(b, nm, nl) : -1;
        char *name = vu_dup(nm, nl);
        int keep = 1, from_b = 0;
        if (ib < 0 && b && ic >= 0) {                                 /* B took it away, or gave it another type */
            const VvdDCol *x = vvm_dcol(da, j);
            keep = x && x->n ? vvm_ask(p, VVM_COLUMN, t, name, -1, NULL, NULL, NULL, NULL) == VVR_OURS : 0;
        } else if (ib < 0 && other >= 0) keep = vvm_ask(p, VVM_COLUMN, t, name, -1, NULL, NULL, NULL, NULL) == VVR_OURS;      /* both added it, with different types */
        else if (ib >= 0 && ic < 0 && c) {                            /* both added it: the same values in the rows that both have? */
            uint64_t *ra = NULL, *rb = NULL, n = 0;
            int differs = 0;
            for (uint64_t x = 0, y = 0; x < da->n && y < db->n && !differs && !rc;) {
                const VvdRun *u = &da->r[x], *w = &db->r[y];
                const uint64_t lo = u->a > w->a ? u->a : w->a, eu = u->a + u->n, ew = w->a + w->n, hi = eu < ew ? eu : ew;
                for (uint64_t q = lo; q < hi && !differs && !rc;) {
                    const uint64_t k = hi - q < VVD_BATCH ? hi - q : VVD_BATCH;
                    ra = (uint64_t *)conv_xrealloc(ra, (size_t)k * 8); rb = (uint64_t *)conv_xrealloc(rb, (size_t)k * 8);
                    for (n = 0; n < k; n++) { ra[n] = u->b + (q + n - u->a); rb[n] = w->b + (q + n - w->a); }
                    uint8_t *same = (uint8_t *)box_xmalloc((size_t)k);
                    const uint32_t cx = j, cy = (uint32_t)ib;
                    rc = vvm_same(a, &cx, ra, b, &cy, rb, 1, k, same, err, errlen);
                    for (uint64_t z = 0; z < k && !rc; z++) differs |= !same[z];
                    free(same);
                    q += k;
                }
                if (eu <= ew) x++; else y++;
            }
            free(ra); free(rb);
            if (!rc && differs) from_b = vvm_ask(p, VVM_COLUMN, t, name, -1, NULL, NULL, NULL, NULL) == VVR_THEIRS;
        }
        if (keep && !rc) vvm_col(m, nm, nl, j, ib)->from_b = from_b;
        free(name);
    }
    for (uint32_t j = 0; j < nb && !rc; j++) {
        uint32_t nl; const uint8_t *nm = w5set_col_name(b, j, &nl);
        const uint32_t dt = w5set_col_dtype(b, j);
        if (vvm_find(a, nm, nl, dt) >= 0) continue;
        int keep = 1;
        if (a && vvm_find(c, nm, nl, dt) >= 0) {                      /* A took it away */
            const VvdDCol *x = vvm_dcol(db, j);
            char *name = vu_dup(nm, nl);
            keep = x && x->n ? vvm_ask(p, VVM_COLUMN, t, name, -1, NULL, NULL, NULL, NULL) == VVR_THEIRS : 0;
            free(name);
        }
        for (uint32_t k = 0; k < m->ncol && keep; k++) if (strlen(m->col[k].name) == nl && !memcmp(m->col[k].name, nm, nl)) keep = 0;      /* asked above: ours */
        if (keep) vvm_col(m, nm, nl, -1, j);
    }
    /* cells of rows that both kept */
    for (uint32_t k = 0; k < m->ncol && !rc; k++) {
        VvmCol *x = &m->col[k];
        const VvdDCol *u = x->ia == VVL_NONE32 ? NULL : vvm_dcol(da, x->ia), *w = x->ib == VVL_NONE32 ? NULL : vvm_dcol(db, x->ib);
        if (!u || !w || u->ca == VVL_NONE32 || w->ca == VVL_NONE32) continue;
        uint64_t i = 0, run = 0;
        for (uint64_t at = 0; at < w->n && !rc; at += VVD_BATCH) {
            const uint64_t q = w->n - at < VVD_BATCH ? w->n - at : VVD_BATCH;
            uint64_t *ra = (uint64_t *)box_xmalloc((size_t)q * 8), *rb = (uint64_t *)box_xmalloc((size_t)q * 8), *rc_ = (uint64_t *)box_xmalloc((size_t)q * 8), nn = 0;
            uint8_t *same = (uint8_t *)box_xmalloc((size_t)q + 1), *both = (uint8_t *)box_xmalloc((size_t)q + 1);
            for (uint64_t z = 0; z < q; z++) {                        /* its row in A; if A took it away, the whole row is one conflict (vvm_data) */
                const uint64_t r = w->pa[at + z];
                while (run < da->n && da->r[run].a + da->r[run].n <= r) run++;
                if (run == da->n || r < da->r[run].a) continue;
                while (i < u->n && u->pa[i] < r) i++;
                rc_[nn] = r; ra[nn] = da->r[run].b + (r - da->r[run].a); rb[nn] = w->pb[at + z]; both[nn++] = i < u->n && u->pa[i] == r;
            }
            rc = vvm_same(a, &x->ia, ra, b, &x->ib, rb, 1, nn, same, err, errlen);
            for (uint64_t z = 0; z < nn && !rc; z++) {
                if (same[z]) continue;
                if (both[z]) {
                    WJBuf f = {0}, o = {0}, h = {0};
                    const char *value = NULL;
                    if (p->ncon < VVM_LISTED && !(rc = vvr_cell(c, u->ca, rc_[z], &f, err, errlen)) && !(rc = vvr_cell(a, x->ia, ra[z], &o, err, errlen))) rc = vvr_cell(b, x->ib, rb[z], &h, err, errlen);
                    const int take = vvm_ask(p, VVM_CELL, t, x->name, (int64_t)ra[z], &f, &o, &h, &value);
                    if (value) {
                        p->fix = (VvmFix *)conv_xrealloc(p->fix, ((size_t)p->nfix + 1) * sizeof *p->fix);
                        p->fix[p->nfix++] = (VvmFix){ti, k, ra[z], v9_strdup(value)};
                        continue;
                    }
                    if (take == VVR_OURS) continue;
                }
                if (x->no == x->cap) { x->cap = x->cap * 2 + 64; x->oa = (uint64_t *)conv_xrealloc(x->oa, (size_t)x->cap * 8); x->ob = (uint64_t *)conv_xrealloc(x->ob, (size_t)x->cap * 8); }
                x->oa[x->no] = ra[z]; x->ob[x->no++] = rb[z];
            }
            free(ra); free(rb); free(rc_); free(same); free(both);
        }
    }
    return rc;
}
/* what one side added in front of row c of C: once per gap between its runs */
static void vvm_added(VvmMix *m, const VvdDelta *d, int side, uint64_t run, uint64_t *at, const VvmDup *dup, uint64_t ndup) {
    const uint64_t to = run < d->n ? d->r[run].b : d->rows_b, from = run ? d->r[run - 1].b + d->r[run - 1].n : 0;
    if (*at < from) *at = from;                                       /* the rows of the run before are there already */
    uint64_t lo = 0, hi = ndup;
    while (lo < hi) { const uint64_t x = lo + (hi - lo) / 2; if ((side ? dup[x].b : dup[x].a) < *at) lo = x + 1; else hi = x; }
    while (*at < to) {
        const uint64_t stop = lo < ndup && (side ? dup[lo].b : dup[lo].a) < to ? (side ? dup[lo].b : dup[lo].a) : to;
        vvm_piece(m, side ? VVL_NONE : *at, side ? *at : VVL_NONE, stop - *at);
        *at = stop;
        if (stop == to) break;
        if (!side) { if (dup[lo].take == VVR_THEIRS) vvm_piece(m, VVL_NONE, dup[lo].b, 1); else vvm_piece(m, *at, VVL_NONE, 1); }      /* the row stands where A has it */
        (*at)++; lo++;
    }
}
/* table t of the result, from three tables (c NULL: it had no rows, or both made it) */
static int vvm_data(VvmPlan *p, uint32_t ti, const VvdTab *t, const char *key, W5Many *c, W5Many *a, W5Many *b, VvmMix **out, char *err, size_t errlen) {
    VvmMix *m = (VvmMix *)box_xcalloc(sizeof *m);
    VvdDelta da, db;
    VvmDup *dup = NULL, *dup_b = NULL;
    uint64_t ndup = 0, na = 0, nb = 0, *ca = NULL, *cb = NULL;
    m->a = a; m->b = b;
    memset(&db, 0, sizeof db);
    int rc = vvd_delta(c, a, NULL, NULL, key, &da, err, errlen);
    if (!rc) rc = vvd_delta(c, b, NULL, NULL, key, &db, err, errlen);
    if (!rc) rc = vvm_columns(p, ti, t, m, c, &da, &db, err, errlen);
    if (!rc) rc = vvm_dups(p, t, m, key, &da, &db, &dup, &ndup, err, errlen);
    if (!rc) {
        dup_b = (VvmDup *)box_xmalloc((size_t)(ndup + 1) * sizeof *dup_b);
        if (ndup) memcpy(dup_b, dup, (size_t)ndup * sizeof *dup_b);
        qsort(dup_b, (size_t)ndup, sizeof *dup_b, vvm_cmp_dup_b);
        ca = vvm_changed(&da, &na); cb = vvm_changed(&db, &nb);
        const uint64_t nc = c ? w5set_rows(c) : 0;
        uint64_t at = 0, ra = 0, rb = 0, a_at = 0, b_at = 0;
        for (;;) {
            if (ra <= da.n && at == (ra ? da.r[ra - 1].a + da.r[ra - 1].n : 0)) vvm_added(m, &da, 0, ra, &a_at, dup, ndup);
            if (rb <= db.n && at == (rb ? db.r[rb - 1].a + db.r[rb - 1].n : 0)) vvm_added(m, &db, 1, rb, &b_at, dup_b, ndup);
            if (at == nc) break;
            const VvdRun *x = ra < da.n ? &da.r[ra] : NULL, *y = rb < db.n ? &db.r[rb] : NULL;
            const int ina = x && at >= x->a, inb = y && at >= y->a;
            uint64_t ea = ina ? x->a + x->n : x ? x->a : nc, eb = inb ? y->a + y->n : y ? y->a : nc, e = ea < eb ? ea : eb;
            const uint64_t pa = ina ? x->b + (at - x->a) : 0, pb = inb ? y->b + (at - y->a) : 0;
            if (ina && inb) vvm_piece(m, pa, pb, e - at);
            else if (ina || inb) {                                    /* one side took these rows away: did the other one change them? */
                const uint64_t *l = ina ? ca : cb, n = ina ? na : nb;
                for (uint64_t k = vvm_from(l, n, at); k < n && l[k] < e && !rc; k++) {
                    const uint64_t row = (ina ? pa : pb) + (l[k] - at);
                    WJBuf f = {0}, o = {0};
                    if (p->ncon < VVM_LISTED && !(rc = vvm_row_json(c, l[k], &f, err, errlen))) rc = vvm_row_json(ina ? a : b, row, &o, err, errlen);
                    const int take = vvm_ask(p, VVM_ROW, t, NULL, (int64_t)row, &f, ina ? &o : NULL, ina ? NULL : &o, NULL);
                    if (ina && take == VVR_OURS) vvm_piece(m, row, VVL_NONE, 1);
                    if (inb && take == VVR_THEIRS) vvm_piece(m, VVL_NONE, row, 1);
                }
            }
            if (rc) break;
            at = e;
            if (x && at == x->a + x->n) ra++;
            if (y && at == y->a + y->n) rb++;
        }
    }
    vvd_delta_free(&da); vvd_delta_free(&db);
    free(dup); free(dup_b); free(ca); free(cb);
    if (rc) { m->a = m->b = NULL; vvm_mix_free(m); m = NULL; }        /* the caller closes them then */
    *out = m;
    return rc;
}

/* ================================================================ tables, names, rules */

static void vvm_set(char **to, const char *from) { char *x = from ? v9_strdup(from) : NULL; free(*to); *to = x; }
/* one text of three: *out what counts. -> 1: both sides changed it differently */
static int vvm_text3(const char *c, const char *a, const char *b, const char **out) {
    *out = vvd_str_same(a, c) ? b : a;
    return !vvd_str_same(a, b) && !vvd_str_same(a, c) && !vvd_str_same(b, c);
}
/* the rules of a table: every key of the object by itself, and in "columns" every column */
static char *vvm_rules3(VvmPlan *p, const VvdTab *t, const char *prefix, const char *c, const char *a, const char *b) {
    const char *one;
    if (!vvm_text3(c, a, b, &one)) return one ? v9_strdup(one) : NULL;
    const char *side[3] = {c ? c : "{}", a ? a : "{}", b ? b : "{}"};
    WJDoc d[3];
    uint64_t *kk[3] = {NULL, NULL, NULL}, *vv[3] = {NULL, NULL, NULL};
    uint32_t n[3] = {0, 0, 0};
    int bad = 0;
    for (int s = 0; s < 3; s++) {
        wj_init(&d[s]);
        const int64_t r = wj_parse(&d[s], (const uint8_t *)side[s], strlen(side[s]));
        if (r < 0 || d[s].node[r].t != WJ_OBJ) bad = 1; else n[s] = wj_items(&d[s], (uint64_t)r, &kk[s], &vv[s]);
    }
    char *res = NULL;
    if (bad) res = v9_strdup(side[vvm_ask(p, VVM_RULE, t, prefix, -1, NULL, NULL, NULL, NULL) == VVR_THEIRS ? 2 : 1]);
    else {
        WJBuf o = {0};
        uint32_t put = 0;
        vu_s(&o, "{");
        for (int s = 1; s < 3; s++)
            for (uint32_t q = 0; q < n[s]; q++) {
                char *key = vj_dup(&d[s], (int64_t)kk[s][q]), *x[3] = {NULL, NULL, NULL}, *r = NULL;
                int again = 0;
                for (int z = 0; z < 3; z++) for (uint32_t w = 0; w < n[z]; w++) if (ov_is(&d[z], (int64_t)kk[z][w], key)) { x[z] = vvd_json_dup(&d[z], (int64_t)vv[z][w]); if (z == 1 && s == 2) again = 1; }
                if (!again) {
                    const int deep = !prefix && !strcmp(key, "columns");
                    if (deep) r = vvm_rules3(p, t, "columns", x[0], x[1], x[2]);
                    else {
                        const char *v;
                        if (vvm_text3(x[0], x[1], x[2], &v)) {
                            WJBuf f = {0}, g = {0}, h = {0};
                            if (x[0]) vu_s(&f, x[0]);
                            if (x[1]) vu_s(&g, x[1]);
                            if (x[2]) vu_s(&h, x[2]);
                            v = vvm_ask(p, VVM_RULE, t, key, -1, &f, &g, &h, NULL) == VVR_THEIRS ? x[2] : x[1];
                        }
                        r = v ? v9_strdup(v) : NULL;
                    }
                    if (r) { if (put++) vu_s(&o, ","); vu_q(&o, key); vu_s(&o, ":"); vu_s(&o, r); }
                }
                free(key); free(x[0]); free(x[1]); free(x[2]); free(r);
            }
        vu_s(&o, "}");
        res = vvm_buf(&o);
    }
    for (int s = 0; s < 3; s++) { free(kk[s]); free(vv[s]); wj_free(&d[s]); }
    return res;
}
static VvdTab *vvm_add(VvmPlan *p, const VvdTab *t, int from, uint32_t k) {      /* a copy of t as the next table of the result */
    VvdTab *o = vvd_tab_add(&p->st);
    p->from = (VvmFrom *)conv_xrealloc(p->from, (size_t)p->st.n * sizeof *p->from);
    p->from[p->st.n - 1] = (VvmFrom){t->rows && !t->parts ? from : 0, k, NULL};
    o->db = v9_strdup(t->db); o->name = v9_strdup(t->name);
    vvm_set(&o->uid, t->uid); vvm_set(&o->rules, t->rules); vvm_set(&o->storage, t->storage); vvm_set(&o->fields, t->fields);
    o->form = t->form; o->outer = t->outer; o->inner = t->inner; o->parts = t->parts; o->rows = t->rows;
    for (uint32_t c = 0; c < t->ncol; c++) vvd_col_add(o, (const uint8_t *)t->col[c].name, (uint32_t)strlen(t->col[c].name), t->col[c].dtype, c);
    return o;
}
/* 1: table y of `to` is not what x of `from` is; rows, columns, name or rules. < 0: an error */
static int vvm_differs(const VvdChain *from, uint32_t x, const VvdChain *to, uint32_t y, char *err, size_t errlen) {
    const VvdTab *s = &vvd_top(from)->t[x], *t = &vvd_top(to)->t[y];
    if (strcmp(s->db, t->db) || strcmp(s->name, t->name) || !vvd_str_same(s->rules, t->rules) || !vvd_str_same(s->storage, t->storage) || s->rows != t->rows || s->ncol != t->ncol) return 1;
    if (!s->rows || s->parts) return 0;
    W5Many *a = NULL, *b = NULL;
    VvdDelta d;
    char *key = vvd_key_of(t);
    int rc = vvd_open_table(from, x, NULL, &a, NULL, err, errlen);
    if (!rc) rc = vvd_open_table(to, y, NULL, &b, NULL, err, errlen);
    if (!rc && !(rc = vvd_delta(a, b, NULL, NULL, key, &d, err, errlen))) { rc = vvd_delta_any(&d); vvd_delta_free(&d); }
    w5set_close(a); w5set_close(b); free(key);
    return rc;
}
/* the step: p->st, p->from and the conflicts */
static int vvm_plan_go(VvmPlan *p, char *err, size_t errlen) {
    const VvdState *c = vvd_top(p->c), *a = vvd_top(p->a), *b = vvd_top(p->b);
    uint8_t *used = (uint8_t *)box_xcalloc((size_t)b->n + 1), *seen = (uint8_t *)box_xcalloc((size_t)c->n + 1);
    int rc = VU_OK;
    for (uint32_t k = 0; k < a->ndb; k++) {                           /* databases: gone when one side took them away */
        int inc = 0, inb = 0;
        for (uint32_t q = 0; q < c->ndb; q++) inc |= !strcmp(c->db[q], a->db[k]);
        for (uint32_t q = 0; q < b->ndb; q++) inb |= !strcmp(b->db[q], a->db[k]);
        if (!inc || inb) vvd_db_add(&p->st, a->db[k]);
    }
    for (uint32_t k = 0; k < b->ndb; k++) { int in = 0; for (uint32_t q = 0; q < a->ndb; q++) in |= !strcmp(a->db[q], b->db[k]); for (uint32_t q = 0; q < c->ndb; q++) in |= !strcmp(c->db[q], b->db[k]); if (!in) vvd_db_add(&p->st, b->db[k]); }
    for (uint32_t k = 0; k < a->n && rc >= 0; k++) {
        const VvdTab *x = &a->t[k];
        const int64_t ic = vvd_was(c, x), ib = ic >= 0 ? vvd_was(b, &c->t[ic]) : vvd_was(b, x);
        if (ic >= 0) seen[ic] = 1;
        if (ib < 0) {
            if (ic >= 0) {                                            /* B took it away */
                if ((rc = vvm_differs(p->c, (uint32_t)ic, p->a, k, err, errlen)) < 0) break;
                if (!rc || vvm_ask(p, VVM_TABLE, x, NULL, -1, NULL, NULL, NULL, NULL) == VVR_THEIRS) { rc = 0; continue; }
                rc = 0;
            }
            vvm_add(p, x, 1, k);
            continue;
        }
        const VvdTab *y = &b->t[ib], *z = ic >= 0 ? &c->t[ic] : NULL;
        used[ib] = 1;
        VvdTab *o = vvm_add(p, x, 1, k);
        const uint32_t ti = p->st.n - 1;
        /* name, rules, storage */
        const char *db, *name, *st;
        if (vvm_text3(z ? z->name : NULL, x->name, y->name, &name) | vvm_text3(z ? z->db : NULL, x->db, y->db, &db)) {
            WJBuf f = {0}, g = {0}, h = {0};
            if (z) vu_q(&f, z->name);
            vu_q(&g, x->name); vu_q(&h, y->name);
            const int w = vvm_ask(p, VVM_NAME, x, NULL, -1, &f, &g, &h, NULL) == VVR_THEIRS;
            name = w ? y->name : x->name; db = w ? y->db : x->db;
        }
        vvm_set(&o->name, name); vvm_set(&o->db, db);
        if (vvm_text3(z ? z->storage : NULL, x->storage, y->storage, &st)) st = vvm_ask(p, VVM_RULE, x, "storage", -1, NULL, NULL, NULL, NULL) == VVR_THEIRS ? y->storage : x->storage;
        vvm_set(&o->storage, st);
        { char *r = vvm_rules3(p, x, NULL, z ? z->rules : NULL, x->rules, y->rules); free(o->rules); o->rules = r; }
        if (z && x->form == z->form) o->form = y->form;
        if (z && x->outer == z->outer) o->outer = y->outer;
        if (z && x->inner == z->inner) o->inner = y->inner;
        if (x->parts || y->parts) { if (x->parts != y->parts) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "table '%s' is partitioned on one side only: that cannot be merged", x->name); continue; }
        /* rows */
        W5Many *mc = NULL, *ma = NULL, *mb = NULL;
        char *key = vvd_key_of(o);
        if (z) rc = vvd_open_table(p->c, (uint32_t)ic, NULL, &mc, NULL, err, errlen);
        if (!rc) rc = vvd_open_table(p->a, k, NULL, &ma, NULL, err, errlen);
        if (!rc) rc = vvd_open_table(p->b, (uint32_t)ib, NULL, &mb, NULL, err, errlen);
        if (!rc && (ma || mb)) {
            VvmMix *m = NULL;
            if (!(rc = vvm_data(p, ti, x, key, mc, ma, mb, &m, err, errlen))) {
                ma = mb = NULL;                                       /* they belong to the mix now */
                p->from[ti] = (VvmFrom){m->rows ? 3 : 0, 0, m};
                o = &p->st.t[ti];
                o->rows = m->rows;
                for (uint32_t q = 0; q < o->ncol; q++) free(o->col[q].name);
                o->ncol = 0;
                for (uint32_t q = 0; q < m->ncol; q++) vvd_col_add(o, (const uint8_t *)m->col[q].name, (uint32_t)strlen(m->col[q].name), m->col[q].ia != VVL_NONE32 ? w5set_col_dtype(m->a, m->col[q].ia) : w5set_col_dtype(m->b, m->col[q].ib), q);
            }
        } else if (!rc) p->from[ti].from = 0;
        w5set_close(mc); w5set_close(ma); w5set_close(mb); free(key);
    }
    for (uint32_t k = 0; k < b->n && rc >= 0; k++) {
        if (used[k]) continue;
        const VvdTab *y = &b->t[k];
        const int64_t ic = vvd_was(c, y);
        if (ic >= 0 && !seen[ic]) {                                   /* A took it away */
            if ((rc = vvm_differs(p->c, (uint32_t)ic, p->b, k, err, errlen)) < 0) break;
            if (!rc || vvm_ask(p, VVM_TABLE, y, NULL, -1, NULL, NULL, NULL, NULL) == VVR_OURS) { rc = 0; continue; }
            rc = 0;
        }
        vvm_add(p, y, 2, k);
    }
    for (uint32_t k = 0; k < p->st.n && rc >= 0; k++) if (vvd_tab_find(&p->st, p->st.t[k].db, p->st.t[k].name) != (int64_t)k) rc = vu_fail(err, errlen, VU_E_CONFLICT, "both sides have a table '%s', and they are not the same one: rename one of them first", p->st.t[k].name);
    free(used); free(seen);
    return rc;
}
static int vvm_plan(VvmPlan *p, char *err, size_t errlen) {
    V9Part tell; v9_part_begin(&tell, "comparing", 2 * vvd_rows_of(vvd_top(p->c)) + vvd_rows_of(vvd_top(p->a)) + vvd_rows_of(vvd_top(p->b)));
    const int rc = vvm_plan_go(p, err, errlen);
    v9_part_end(&tell);
    return rc;
}
static int vvm_open_src(void *ctx, uint32_t k, VvdSrc *out, char *err, size_t errlen) {
    const VvmPlan *p = (const VvmPlan *)ctx;
    const VvmFrom *f = &p->from[k];
    memset(out, 0, sizeof *out);
    if (f->from == 3) { out->mix = f->mix; out->rows = f->mix->rows; return VU_OK; }
    if (!f->from) return VU_OK;
    const int rc = vvd_open_table(f->from == 1 ? p->a : p->b, f->k, NULL, &out->s, NULL, err, errlen);
    out->rows = out->s ? w5set_rows(out->s) : 0;
    return rc;
}
/* the values that were typed in, into the written result */
static int vvm_fix(const VvmPlan *p, int kind, const char *path, char *err, size_t errlen) {
    int rc = VU_OK;
    for (uint32_t k = 0; k < p->nfix && !rc; k++) {
        const VvmFix *f = &p->fix[k];
        const VvdTab *t = &p->st.t[f->tab];
        const VvmMix *m = p->from[f->tab].mix;
        uint64_t row = VVL_NONE;
        for (uint64_t q = 0; m && q < m->np; q++) if (m->p[q].a != VVL_NONE && f->row >= m->p[q].a && f->row - m->p[q].a < m->p[q].n) row = m->p[q].at + (f->row - m->p[q].a);
        if (row == VVL_NONE) continue;                                /* the row went by another decision */
        if (strchr(t->name, '#')) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "values for a partitioned table are typed in after the merge"); break; }
        char *a = kind == VVR_DATABASE ? vdb_address(path, t->db, t->name) : v9_strdup(path);
        VuSchema all = {0}, one = {0};
        VuBatch b;
        memset(&b, 0, sizeof b);
        if (!(rc = vu_schema_read(a, &all, err, errlen))) {
            const char *col = m->col[f->col].name;
            const int64_t at = vu_schema_find(&all, col, strlen(col));
            if (at < 0) rc = vu_fail(err, errlen, VU_E_SCHEMA, "no column '%s'", col);
            else {
                one.f = &all.f[at]; one.n = 1;
                b.in = (W5In *)edit_kept(&b.keep, box_xcalloc(sizeof *b.in)); b.n = 1; b.rows = 1;
                uint64_t *end = (uint64_t *)kalloc(&b.keep, 8);
                *end = strlen(f->value);
                b.in->kind = W5I_TEXT; b.in->rows = 1; b.in->name = (const uint8_t *)kdup(&b.keep, col, strlen(col)); b.in->name_len = (uint32_t)strlen(col); b.in->bytes = (const uint8_t *)kdup(&b.keep, f->value, strlen(f->value)); b.in->ends = end;
                uint64_t *bad = NULL, nbad = 0;
                if (!(rc = vu_coerce(&b, &one, 0, 0, &bad, &nbad, err, errlen)) && nbad) rc = vu_fail(err, errlen, VU_E_DATA, "'%s' is no value for column '%s'", f->value, col);
                free(bad);
                W5Write w; w5_write_defaults(&w);
                w.purge = W5_PURGE_NOW;
                if (!rc && w5_update_rows(a, &row, 1, b.in, 1, &w, err, errlen)) rc = vpt_w5(err, VU_E_DATA);
                vu_batch_free(&b);
            }
        }
        vu_schema_free(&all); free(a);
    }
    return rc;
}

/* ================================================================ what waits */

enum { VVM_MERGE = 1, VVM_REBASE, VVM_PICK, VVM_REVERT, VVM_STASH, VVM_OPS };
static const char *const vvm_op[VVM_OPS] = {NULL, "merge", "rebase", "pick", "revert", "stash"};
typedef struct { uint64_t c, b, second, again; } VvmStep;             /* c VVL_NONE: nothing in common */
typedef struct {
    int op; uint32_t branch, onto;                                    /* onto: for a rebase the branch it then stands on; for a stash its row */
    uint64_t start, tip, stands; char *note, *author;                 /* start: newest version when it began; tip: how far it is */
    VvmStep *step; uint32_t nstep, at, made; int all;
    VvmCon *con; uint64_t ncon, listed;                               /* of step `at` */
} VvmWait;
static void vvm_wait_free(VvmWait *w) { free(w->note); free(w->author); free(w->step); vvm_con_free(w->con, w->listed); memset(w, 0, sizeof *w); }
static char *vvm_path(const Vvr *v, uint32_t branch) { char b[48]; snprintf(b, sizeof b, "/merge-%u.json", branch); return vvr_cat(v->dir, v->sub, b); }
static int vvm_waits(Vvr *v, uint32_t branch) { char *p = vvm_path(v, branch); const int r = vu_exists(p) == 1; free(p); return r; }
static void vvm_con_json(const VvmCon *c, uint64_t n, WJBuf *o) {
    vu_f(o, "{\"n\":%llu,\"kind\":\"%s\",\"database\":", VVD_U(n + 1), vvm_kind[c->kind]); vu_q(o, c->db); vu_s(o, ",\"table\":"); vu_q(o, c->table);
    vu_s(o, ",\"row\":"); if (c->row < 0) vu_s(o, "null"); else vu_f(o, "%lld", (long long)c->row);
    vu_s(o, ",\"column\":"); if (c->column) vu_q(o, c->column); else vu_s(o, "null");
    const char *const x[3] = {c->before, c->ours, c->theirs}, *const nm[3] = {"before", "ours", "theirs"};
    for (int k = 0; k < 3; k++) { vu_f(o, ",\"%s\":", nm[k]); vu_s(o, x[k] ? x[k] : "null"); }
    vu_s(o, ",\"take\":"); if (c->value) { vu_s(o, "{\"value\":"); vu_q(o, c->value); vu_s(o, "}"); } else if (c->take) vu_q(o, vvm_take[c->take]); else vu_s(o, "null");
    vu_s(o, "}");
}
static void vvm_num(WJBuf *o, const char *name, uint64_t v) { if (v == VVL_NONE) vu_f(o, ",\"%s\":null", name); else vu_f(o, ",\"%s\":%llu", name, VVD_U(v)); }
static int vvm_put(const Vvr *v, const VvmWait *w, char *err, size_t errlen) {
    WJBuf o = {0};
    vu_f(&o, "{\"form\":1,\"op\":\"%s\",\"branch\":%u,\"onto\":%u", vvm_op[w->op], w->branch, w->onto);
    vvm_num(&o, "start", w->start); vvm_num(&o, "tip", w->tip); vvm_num(&o, "stands", w->stands);
    vu_f(&o, ",\"at\":%u,\"made\":%u,\"all\":%d,\"note\":", w->at, w->made, w->all); if (w->note) vu_q(&o, w->note); else vu_s(&o, "null");
    vu_s(&o, ",\"author\":"); vu_q(&o, w->author ? w->author : "");
    vu_s(&o, ",\"steps\":[");
    for (uint32_t k = 0; k < w->nstep; k++) { const VvmStep *s = &w->step[k]; vu_f(&o, "%s{\"k\":%u", k ? "," : "", k); vvm_num(&o, "c", s->c); vvm_num(&o, "b", s->b); vvm_num(&o, "second", s->second); vvm_num(&o, "again", s->again); vu_s(&o, "}"); }
    vu_f(&o, "],\"count\":%llu,\"conflicts\":[", VVD_U(w->ncon));
    for (uint64_t k = 0; k < w->listed; k++) { if (k) vu_s(&o, ","); vvm_con_json(&w->con[k], k, &o); }
    vu_s(&o, "]}");
    char *p = vvm_path(v, w->branch);
    const int rc = vu_put_file(p, o.p, o.n, VU_REPLACE, 1, err, errlen);
    free(p); free(o.p);
    return rc;
}
static int vvm_get_num(const WJDoc *d, int64_t o, const char *name, uint64_t *v) { const int64_t x = ov_get(d, o, name); *v = VVL_NONE; if (x < 0) return -1; return d->node[x].t == WJ_NULL ? 0 : vvd_u64(d, x, v); }
static int vvm_get(const Vvr *v, uint32_t branch, VvmWait *w, char *err, size_t errlen) {
    char *p = vvm_path(v, branch);
    uint8_t *b = NULL; uint64_t n = 0, x;
    memset(w, 0, sizeof *w);
    int rc = vu_get_file(p, 1ull << 30, &b, &n, err, errlen);
    if (rc == VU_E_NOTFOUND) rc = vu_fail(err, errlen, rc, "nothing waits on this branch");
    if (rc) { free(p); return rc; }
    WJDoc d; wj_init(&d);
    const int64_t r = wj_parse(&d, b, n), st = ov_get(&d, r, "steps"), cs = ov_get(&d, r, "conflicts"), op = ov_get(&d, r, "op");
    int ok = r >= 0 && st >= 0 && cs >= 0 && d.node[st].t == WJ_ARR && d.node[cs].t == WJ_ARR;
    for (int k = 1; ok && k < VVM_OPS; k++) if (ov_is(&d, op, vvm_op[k])) w->op = k;
    ok = ok && w->op && !vvm_get_num(&d, r, "start", &w->start) && !vvm_get_num(&d, r, "tip", &w->tip) && !vvm_get_num(&d, r, "stands", &w->stands);
#define VVM_U32(name, to) (vvm_get_num(&d, r, name, &x) || x > UINT32_MAX ? 0 : ((to) = (uint32_t)x, 1))
    uint32_t all = 0;
    ok = ok && VVM_U32("branch", w->branch) && VVM_U32("onto", w->onto) && VVM_U32("at", w->at) && VVM_U32("made", w->made) && VVM_U32("all", all) && all <= VVR_THEIRS && !vvm_get_num(&d, r, "count", &w->ncon) && w->branch == branch;
#undef VVM_U32
    w->all = (int)all;
    if (ok) {
        w->note = vj_dup(&d, ov_get(&d, r, "note")); w->author = vj_dup(&d, ov_get(&d, r, "author"));
        w->nstep = d.node[st].n; w->step = (VvmStep *)box_xcalloc(((size_t)w->nstep + 1) * sizeof *w->step);
        uint64_t c = (uint64_t)st + 1;
        for (uint32_t k = 0; k < w->nstep; k++, c = wj_next(&d, c)) ok = ok && !vvm_get_num(&d, (int64_t)c, "c", &w->step[k].c) && !vvm_get_num(&d, (int64_t)c, "b", &w->step[k].b) && !vvm_get_num(&d, (int64_t)c, "second", &w->step[k].second) && !vvm_get_num(&d, (int64_t)c, "again", &w->step[k].again);
        ok = ok && w->at < w->nstep;
        const uint32_t m = d.node[cs].n;
        w->con = (VvmCon *)box_xcalloc(((size_t)m + 1) * sizeof *w->con);
        c = (uint64_t)cs + 1;
        for (uint32_t k = 0; ok && k < m; k++, c = wj_next(&d, c)) {
            VvmCon *q = &w->con[w->listed++];
            const int64_t o = (int64_t)c, kd = ov_get(&d, o, "kind"), tk = ov_get(&d, o, "take"), rw = ov_get(&d, o, "row");
            for (q->kind = 0; q->kind < VVM_KINDS && !ov_is(&d, kd, vvm_kind[q->kind]); q->kind++) { }
            q->db = vj_dup(&d, ov_get(&d, o, "database")); q->table = vj_dup(&d, ov_get(&d, o, "table")); q->column = vj_dup(&d, ov_get(&d, o, "column"));
            q->before = vvd_json_dup(&d, ov_get(&d, o, "before")); q->ours = vvd_json_dup(&d, ov_get(&d, o, "ours")); q->theirs = vvd_json_dup(&d, ov_get(&d, o, "theirs"));
            q->row = rw >= 0 && d.node[rw].t == WJ_INT ? d.node[rw].v.i : -1;
            q->take = ov_is(&d, tk, "ours") ? VVR_OURS : ov_is(&d, tk, "theirs") ? VVR_THEIRS : 0;
            if (tk >= 0 && d.node[tk].t == WJ_OBJ) q->value = vj_dup(&d, ov_get(&d, tk, "value"));
            if (q->kind == VVM_KINDS || !q->db || !q->table) ok = 0;
        }
    }
    if (!ok) { rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: what waits is not readable; it can be stopped", p); vvm_wait_free(w); }
    wj_free(&d); free(b); free(p);
    return rc;
}

/* ================================================================ common versions */

/* the newest versions that both come from: those that no other common one leads to. -> how many (at most `most` in out, newest first) */
static uint32_t vvm_common(const Vvr *v, uint64_t a, uint64_t b, uint64_t *out, uint32_t most) {
    uint64_t nv;
    const VvlVersion *x = vvl_versions(v->p, &nv);
    const int64_t ra = vvl_find_version(v->p, a), rb = vvl_find_version(v->p, b);
    if (ra < 0 || rb < 0) return 0;
    uint8_t *m = (uint8_t *)box_xcalloc((size_t)nv + 1);              /* 1 reached from a, 2 from b, 4 below a common one */
    uint32_t n = 0;
    m[ra] |= 1; m[rb] |= 2;
    for (int64_t k = ra > rb ? ra : rb; k >= 0; k--) {                /* parents are older */
        if (!m[k]) continue;
        uint8_t down = m[k];
        if ((m[k] & 3) == 3) { if (!(m[k] & 4) && n < most) out[n++] = x[k].number; down |= 4; }
        const uint64_t p[2] = {x[k].parent, x[k].second};
        for (int q = 0; q < 2; q++) if (p[q] != VVL_NONE) { const int64_t r = vvl_find_version(v->p, p[q]); if (r >= 0) m[r] |= down; }
    }
    free(m);
    return n;
}

/* ================================================================ doing it */

static void vvm_result(const VvmPlan *p, WJBuf *o) {
    vu_f(o, "{\"count\":%llu,\"conflicts\":[", VVD_U(p->ncon));
    for (uint64_t k = 0; k < p->listed; k++) { if (k) vu_s(o, ","); vvm_con_json(&p->con[k], k, o); }
    vu_s(o, "]}");
}
/* one step: out NULL: only the conflicts. work: A is the working file as it is now (stash), else version tip */
static int vvm_step_do(Vvr *v, const VvmStep *s, uint64_t tip, const char *work, VvmPlan *p, const char *out, char *err, size_t errlen) {
    VvdChain c, a, b;
    memset(&c, 0, sizeof c); memset(&a, 0, sizeof a); memset(&b, 0, sizeof b);
    int rc = s->c == VVL_NONE ? VU_OK : vvr_chain(v, s->c, &c, err, errlen);
    if (!rc) rc = work ? vvd_chain_open(&work, 1, NULL, &a, err, errlen) : vvr_chain(v, tip, &a, err, errlen);
    if (!rc) rc = vvr_chain(v, s->b, &b, err, errlen);
    V9Part *const tell = v9_part_here();                             /* that of vvm_go: 1000 for each step */
    if (!rc) {
        if (tell) v9_part_room(tell, 450);
        p->c = &c; p->a = &a; p->b = &b;
        c.kind = a.kind;
        rc = vvm_plan(p, err, errlen);
    }
    if (!rc && out && !p->open) {
        char *path = NULL;
        VvdState *st = &p->st;
        if (tell) v9_part_room(tell, 300);
        rc = vvd_flatten_as(v->kind, st, vvm_open_src, p, a.path, out, err, errlen);
        if (!rc) rc = vvm_fix(p, v->kind, out, err, errlen);
        if (!rc && v->kind == VVR_DATABASE) {                         /* two sides that are right by themselves can break a rule together */
            Vdb *d = NULL;
            VdbOpt o = {.read_only = 1};
            WJBuf rep = {0};
            if (!(rc = vdb_open(out, &o, &d, err, errlen))) {
                const int64_t bad = vdb_verify(d, NULL, &rep, err, errlen);
                char e[200];
                (void)vdb_close(d, e, sizeof e);
                if (bad < 0) rc = (int)bad;
                else if (bad) { path = vu_dup(rep.p, rep.n > 300 ? 300 : (size_t)rep.n); rc = vu_fail(err, errlen, VU_E_DATA, "together the two sides break %lld rules of the tables: %s", (long long)bad, path); }
            }
            free(rep.p); free(path);
        }
    }
    for (uint32_t k = 0; k < p->st.n; k++) if (p->from) { vvm_mix_free(p->from[k].mix); p->from[k].mix = NULL; }      /* they read from the files of the chains */
    p->c = p->a = p->b = NULL;
    vvd_chain_free(&c); vvd_chain_free(&a); vvd_chain_free(&b);
    return rc;
}
static int vvm_stash_done(Vvr *v, VvmWait *w, char *err, size_t errlen) { return vvr_row_put(v, w->onto, VVL_B_REMOVED, VVL_B_STASH, NULL, err, errlen); }
/* goes on from w->at. The branch is locked. -> 1: conflicts wait, and stand in the file; r (may be NULL) */
static int vvm_go(Vvr *v, VvmWait *w, int dry, VvrResult *r, char *err, size_t errlen) {
    int rc = VU_OK;
    char *path = NULL;
    if (w->op == VVM_STASH && (rc = vvr_work_locked(v, w->branch, &path, err, errlen))) return rc;
    const uint32_t first = w->at;
    V9Part tell; v9_part_begin(&tell, "merging", 1000ull * (w->nstep - first));      /* comparing 450, writing 300, saving 250 */
    for (; w->at < w->nstep && !rc; w->at++) {
        const VvmStep s = w->step[w->at];
        v9_part_to(&tell, 1000ull * (w->at - first));
        VvmPlan p;
        memset(&p, 0, sizeof p);
        p.all = w->all; p.in = w->con; p.nin = w->listed;
        char *tmp = dry ? NULL : vvr_tmp(v, "merge");
        if (!dry && !tmp) { rc = vu_fail(err, errlen, VU_E_IO, "no random bytes"); break; }
        PlkFile was;
        memset(&was, 0, sizeof was);
        if (path && !(rc = vvr_checkpoint(path, err, errlen))) rc = vvr_facts(v->kind, path, &was, err, errlen);
        if (!rc) rc = vvm_step_do(v, &s, w->tip, path, &p, tmp, err, errlen);
        if (!rc && r) { free(r->json.p); memset(&r->json, 0, sizeof r->json); r->conflicts = p.open; vvm_result(&p, &r->json); }
        if (!rc && dry) { rc = p.open != 0; vvm_plan_free(&p); break; }
        if (!rc && p.open) {                                          /* it waits, with what was answered so far */
            vvm_con_free(w->con, w->listed);
            w->con = p.con; w->listed = p.listed; w->ncon = p.ncon; p.con = NULL; p.listed = 0;
            if (!(rc = vvr_folder(v, err, errlen)) && !(rc = vvm_put(v, w, err, errlen))) rc = 1;
            if (r) r->conflicts = p.open;
        } else if (!rc && w->op == VVM_STASH) {
            if (!(rc = vvr_swap(v, path, &was, tmp, err, errlen))) rc = vvm_stash_done(v, w, err, errlen);
        } else if (!rc) {
            char note[600];
            const VvlVersion *bv = vvr_ver(v, s.b);
            const VvlVersion *av = s.again != VVL_NONE ? vvr_ver(v, s.again) : NULL;
            char *old = av ? vu_dup(vvl_text(v->p, av->note_off), av->note_len) : NULL, *who = av && bv ? vu_dup(vvl_text(v->p, av->note_off + av->note_len), av->author_len) : NULL;
            if (w->op == VVM_REVERT) snprintf(note, sizeof note, "takes back version %llu%s%s", VVD_U(s.again), old && *old ? ": " : "", old ? old : "");
            else if (w->op == VVM_MERGE) snprintf(note, sizeof note, "merge of version %llu", VVD_U(s.b));
            else snprintf(note, sizeof note, "%s", old ? old : "");
            const VvrSave sv = {.branch = w->branch, .content = tmp, .parent = w->tip, .second = s.second, .again = s.again, .note = w->note && w->op != VVM_REBASE ? w->note : note,
                                .author = w->author && *w->author ? w->author : w->op == VVM_REBASE ? who : NULL, .force = w->op == VVM_MERGE, .loose = 1};
            uint64_t n = VVL_NONE;
            v9_part_to(&tell, 1000ull * (w->at - first) + 750); v9_part_room(&tell, 250);
            rc = vvr_save(v, &sv, &n, err, errlen);
            if (!rc) { w->tip = n; w->made++; }
            if (rc == 1) rc = VU_OK;                                  /* this change is there already */
            free(old); free(who);
        }
        vvm_plan_free(&p);
        if (tmp) vvr_drop_file(tmp);
        free(tmp);
        if (rc) break;
        vvm_con_free(w->con, w->listed);                              /* the answers were for this step; `all` stays */
        w->con = NULL; w->listed = w->ncon = 0;
    }
    v9_part_end(&tell);
    if (!rc && !dry && w->op != VVM_STASH) {
        if (vvl_branches(v->p, NULL)[w->branch].newest != w->start) rc = vu_fail(err, errlen, VU_E_CONFLICT, "the branch moved on meanwhile: begin again");
        else if (w->tip != w->start && !(rc = vvr_point(v, w->branch, w->tip, 0, err, errlen)) && w->op == VVM_REBASE) {
            VvrRec k;
            if (!(rc = vvr_rec_begin(v, &k, err, errlen))) {
                VvlBranch b = vvl_branches(v->p, NULL)[w->branch];
                b.stands = w->stands;
                if (w->onto != VVL_NONE32 && w->onto != w->branch) b.prime = w->onto;
                if (b.prime != VVL_NONE32) vvl_log_put(&k.l, VVL_SEC_BRANCHES, w->branch, &b, sizeof b);
                rc = vvr_rec_end(&k, VU_OK, err, errlen);
            }
        }
    }
    if (!rc && !dry) { char *f = vvm_path(v, w->branch); v9_unlink(f); free(f); }
    if (r) { r->version = !dry && rc == 0 && w->tip != w->start ? w->tip : VVR_NONE; r->versions = w->made; }
    free(path);
    return rc;
}
/* what every operation begins with: the branch, its lock, nothing waits, nothing is uncommitted */
static int vvm_begin(Vvr *v, const VvrMerge *o, int protect, uint32_t *branch, W5Lock *l, VvrResult *r, char *err, size_t errlen) {
    if (r) { memset(r, 0, sizeof *r); r->version = VVR_NONE; }
    if (!o) return vu_fail(err, errlen, VU_E_ARG, "nothing to do");
    const int64_t b = vvr_branch_row(v, o->into, err, errlen);
    if (b < 0) return VU_E_NOTFOUND;
    int rc = vvr_may_change(v, (uint32_t)b, protect, err, errlen);
    if (rc || (rc = vvr_branch_lock(v, (uint32_t)b, l, err, errlen))) return rc;
    *branch = (uint32_t)b;
    if (vvm_waits(v, *branch) && !o->dry) rc = vu_fail(err, errlen, VU_E_CONFLICT, "a merge into this branch waits for decisions already: finish or stop it first");
    if (!rc && !o->dry) {
        char *p = NULL; PlkFile f; int ch = 0;
        if (!(rc = vvr_work_state(v, *branch, &p, &f, &ch, err, errlen)) && ch) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s has changes that are not committed: commit, stash or discard them first", p);
        free(p);
    }
    if (rc) w5box_unlock(l);
    return rc;
}
static void vvm_new(VvmWait *w, int op, uint32_t branch, uint64_t start, const VvrMerge *o) {
    memset(w, 0, sizeof *w);
    w->op = op; w->branch = branch; w->onto = VVL_NONE32; w->start = w->tip = start; w->stands = VVL_NONE; w->all = o->prefer;
    w->note = o->note ? v9_strdup(o->note) : NULL; w->author = o->author ? v9_strdup(o->author) : NULL;
}
static void vvm_add_step(VvmWait *w, uint64_t c, uint64_t b, uint64_t second, uint64_t again) {
    w->step = (VvmStep *)conv_xrealloc(w->step, ((size_t)w->nstep + 1) * sizeof *w->step);
    w->step[w->nstep++] = (VvmStep){c, b, second, again};
}
int vvr_merge(Vvr *v, const VvrMerge *o, VvrResult *r, char *err, size_t errlen) {
    VVR_BEGIN(v);
    VVF_NOT(v);
    W5Lock l;
    uint32_t b = 0;
    int rc = vvm_begin(v, o, 0, &b, &l, r, err, errlen);
    if (rc) return rc;
    const uint64_t a = vvl_branches(v->p, NULL)[b].newest;
    const int prot = !!(vvl_branches(v->p, NULL)[b].flags & VVL_B_PROTECTED);
    uint64_t base[16] = {0};
    if (!(rc = vvr_ver_ok(v, o->version, err, errlen)) && !vvl_reaches(v->p, a, o->version, 1)) {      /* else everything is there already */
        const uint32_t n = vvm_common(v, a, o->version, base, 16);
        if (vvl_reaches(v->p, o->version, a, 1) && (!prot || v->kind == VVR_SET)) {      /* nothing new here: the branch only moves on */
            if (r) { r->forward = 1; r->version = o->dry ? VVR_NONE : o->version; }
            if (!o->dry) rc = vvr_point(v, b, o->version, 0, err, errlen);
        } else if (v->kind == VVR_SET) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "both branches of this set of partition files have new versions: such sets are not merged row by row. Export the version, and put its rows in");
        else {
            VvmWait w;
            if (n > 1 && !o->prefer) {                                /* after merging in both directions: only when all of them lead to the same result */
                char *t[2] = {vvr_tmp(v, "merge"), vvr_tmp(v, "merge")};
                VvdChain x, y;
                VvdState st;
                memset(&x, 0, sizeof x); memset(&y, 0, sizeof y); memset(&st, 0, sizeof st);
                for (uint32_t k = 0; k < n && !rc; k++) {
                    VvmPlan p;
                    memset(&p, 0, sizeof p);
                    const VvmStep s = {base[k], o->version, o->version, VVL_NONE};
                    char *to = t[k ? 1 : 0];
                    vvr_drop_file(to);
                    if (!(rc = vvr_folder(v, err, errlen))) rc = vvm_step_do(v, &s, a, NULL, &p, to, err, errlen);
                    if (!rc && p.open) { vvm_plan_free(&p); break; }  /* it asks anyway, below */
                    vvm_plan_free(&p);
                    if (!rc && k) {
                        const char *p0 = t[0], *p1 = t[1];
                        if (!(rc = vvd_chain_open(&p0, 1, NULL, &x, err, errlen)) && !(rc = vvd_chain_open(&p1, 1, NULL, &y, err, errlen)) && (rc = vvd_make(&x, &y, NULL, NULL, NULL, 0, &st, err, errlen)) >= 0)
                            rc = rc == VVD_NOTHING ? VU_OK : vu_fail(err, errlen, VU_E_CONFLICT, "the branches have several common versions (%llu, %llu ..) that lead to different results: merge with --ours or --theirs, or rebase", VVD_U(base[0]), VVD_U(base[k]));
                        vvd_state_free(&st); vvd_chain_free(&x); vvd_chain_free(&y);
                        memset(&x, 0, sizeof x); memset(&y, 0, sizeof y);
                    }
                }
                for (int k = 0; k < 2; k++) { if (t[k]) vvr_drop_file(t[k]); free(t[k]); }
            }
            vvm_new(&w, VVM_MERGE, b, a, o);
            vvm_add_step(&w, n ? base[0] : VVL_NONE, o->version, o->version, VVL_NONE);
            if (!rc) rc = vvm_go(v, &w, o->dry, r, err, errlen);
            vvm_wait_free(&w);
        }
    }
    w5box_unlock(&l);
    return rc;
}
static int vvm_one(Vvr *v, const VvrMerge *o, int op, VvrResult *r, char *err, size_t errlen) {
    if (v && v->kind == VVR_FILE) return vvf_no(err, errlen);
    VVR_BEGIN(v);
    W5Lock l;
    uint32_t b = 0;
    int rc = vvm_begin(v, o, 1, &b, &l, r, err, errlen);
    if (rc) return rc;
    if (!(rc = vvr_ver_ok(v, o->version, err, errlen))) {
        const uint64_t parent = vvr_ver(v, o->version)->parent;
        if (parent == VVL_NONE) rc = vu_fail(err, errlen, VU_E_ARG, "version %llu is the first one: there is no change to %s", VVD_U(o->version), op == VVM_PICK ? "pick" : "take back");
        else if (op == VVM_REVERT && !vvl_reaches(v->p, vvl_branches(v->p, NULL)[b].newest, o->version, 1)) rc = vu_fail(err, errlen, VU_E_ARG, "version %llu is not in this branch", VVD_U(o->version));
        else {
            VvmWait w;
            vvm_new(&w, op, b, vvl_branches(v->p, NULL)[b].newest, o);
            if (op == VVM_PICK) vvm_add_step(&w, parent, o->version, VVL_NONE, o->version); else vvm_add_step(&w, o->version, parent, VVL_NONE, o->version);
            rc = vvm_go(v, &w, o->dry, r, err, errlen);
            vvm_wait_free(&w);
        }
    }
    w5box_unlock(&l);
    return rc;
}
int vvr_pick(Vvr *v, const VvrMerge *o, VvrResult *r, char *err, size_t errlen) { return vvm_one(v, o, VVM_PICK, r, err, errlen); }
int vvr_revert(Vvr *v, const VvrMerge *o, VvrResult *r, char *err, size_t errlen) { return vvm_one(v, o, VVM_REVERT, r, err, errlen); }
int vvr_rebase(Vvr *v, const VvrMerge *o, VvrResult *r, char *err, size_t errlen) {
    VVR_BEGIN(v);
    VVF_NOT(v);
    W5Lock l;
    uint32_t b = 0, prime;
    uint64_t onto = VVL_NONE;
    int rc = vvm_begin(v, o, 1, &b, &l, r, err, errlen);
    if (rc) return rc;
    prime = vvl_branches(v->p, NULL)[b].prime;
    if (o->onto && *o->onto) { const int64_t x = vvl_find_branch(v->p, o->onto, strlen(o->onto)); if (x >= 0) prime = (uint32_t)x; rc = vvr_find(v, o->onto, &onto, err, errlen); }
    else if (prime == VVL_NONE32 || vvl_branches(v->p, NULL)[prime].flags & VVL_B_REMOVED) rc = vu_fail(err, errlen, VU_E_ARG, "this branch has no prime: say onto which version");
    else onto = vvl_branches(v->p, NULL)[prime].newest;
    const uint64_t a = vvl_branches(v->p, NULL)[b].newest;
    if (!rc && vvl_reaches(v->p, a, onto, 1)) { w5box_unlock(&l); return VU_OK; }      /* it stands there already */
    if (!rc && vvl_reaches(v->p, onto, a, 1)) {
        if (r) { r->forward = 1; r->version = o->dry ? VVR_NONE : onto; }
        if (!o->dry) rc = vvr_point(v, b, onto, 0, err, errlen);
    } else if (!rc) {
        VvmWait w;
        vvm_new(&w, VVM_REBASE, b, a, o);
        w.tip = w.stands = onto; w.onto = prime;
        uint64_t *list = NULL, n = 0;
        for (uint64_t k = a; k != VVL_NONE && !vvl_reaches(v->p, onto, k, 1);) { const VvlVersion *x = vvr_ver(v, k); list = (uint64_t *)conv_xrealloc(list, (size_t)(n + 1) * 8); list[n++] = k; k = x->parent; }
        for (uint64_t k = n; k-- > 0 && !rc;) {
            const VvlVersion *x = vvr_ver(v, list[k]);
            if (!o->force && vvr_named_by(v, list[k], b)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "another branch or a label stands on version %llu: with force it keeps the old versions", VVD_U(list[k]));
            else if (x->second == VVL_NONE && x->parent != VVL_NONE) vvm_add_step(&w, x->parent, list[k], VVL_NONE, list[k]);      /* a merge brought what the others have anyway */
            else if (x->parent != VVL_NONE && !vvl_reaches(v->p, onto, x->second, 1)) vvm_add_step(&w, x->parent, list[k], VVL_NONE, list[k]);
        }
        free(list);
        if (!rc && !w.nstep) rc = vu_fail(err, errlen, VU_E_ARG, "there is nothing to put onto version %llu", VVD_U(onto));
        if (!rc) rc = vvm_go(v, &w, o->dry, r, err, errlen);
        vvm_wait_free(&w);
    }
    w5box_unlock(&l);
    return rc;
}
int vvr_squash(Vvr *v, const VvrMerge *o, VvrResult *r, char *err, size_t errlen) {
    VVR_BEGIN(v);
    VVF_NOT(v);
    if (v->kind == VVR_SET) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "versions of a set of partition files share their files already: there is nothing to win by a squash");
    W5Lock l;
    uint32_t b = 0;
    int rc = vvm_begin(v, o, 1, &b, &l, r, err, errlen);
    if (rc) return rc;
    const uint64_t a = vvl_branches(v->p, NULL)[b].newest;
    if (!(rc = vvr_ver_ok(v, o->version, err, errlen))) {
        const uint64_t parent = vvr_ver(v, o->version)->parent;
        if (!vvl_reaches(v->p, a, o->version, 0)) rc = vu_fail(err, errlen, VU_E_ARG, "version %llu is not in this branch", VVD_U(o->version));
        else if (parent == VVL_NONE) rc = vu_fail(err, errlen, VU_E_ARG, "the first version cannot be part of it: begin with the next one");
        else if (!o->dry) {
            char *tmp = vvr_tmp(v, "squash");
            uint64_t n = VVL_NONE;
            if (!tmp) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes");
            if (!rc && !(rc = vvr_folder(v, err, errlen)) && !(rc = vvr_export(v, a, tmp, VU_CREATE, err, errlen))) {
                const VvrSave s = {.branch = b, .content = tmp, .parent = parent, .second = VVL_NONE, .again = VVL_NONE, .note = o->note, .author = o->author, .loose = 1};
                rc = vvr_save(v, &s, &n, err, errlen);
                if (rc == 1) { n = parent; rc = VU_OK; }              /* all of it together changes nothing */
                if (!rc) rc = vvr_point(v, b, n, 0, err, errlen);
            }
            if (!rc && r) { r->version = n; r->versions = 1; }
            if (tmp) vvr_drop_file(tmp);
            free(tmp);
        }
    }
    w5box_unlock(&l);
    return rc;
}

/* ================================================================ stash */

static int64_t vvm_stash_row(Vvr *v, uint32_t branch, const char *name, char *err, size_t errlen) {      /* that one, or the last one of the branch */
    uint64_t n;
    const VvlBranch *b = vvl_branches(v->p, &n);
    for (uint64_t k = n; k-- > 0;) {
        if ((b[k].flags & (VVL_B_STASH | VVL_B_REMOVED)) != VVL_B_STASH) continue;
        if (name && *name ? b[k].name_len == strlen(name) && !memcmp(vvl_text(v->p, b[k].name_off), name, b[k].name_len) : b[k].prime == branch) return (int64_t)k;
    }
    (void)vu_fail(err, errlen, VU_E_NOTFOUND, "nothing was put aside%s%s", name && *name ? " as " : "", name && *name ? name : "");
    return -1;
}
int vvr_stash(Vvr *v, int what, const char *branch, const char *name, const char *note, VvrResult *r, char *err, size_t errlen) {
    VVR_BEGIN(v);
    VVF_NOT(v);
    if (r) { memset(r, 0, sizeof *r); r->version = VVR_NONE; }
    if (v->kind == VVR_SET) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "not for sets of partition files: make a branch and commit there");
    const int64_t b = vvr_branch_row(v, branch, err, errlen);
    if (b < 0) return VU_E_NOTFOUND;
    if (what == VVR_S_LIST) {
        uint64_t n, put = 0;
        const VvlBranch *x = vvl_branches(v->p, &n);
        if (!r) return VU_OK;
        vu_s(&r->json, "[");
        for (uint64_t k = 0; k < n; k++) {
            if ((x[k].flags & (VVL_B_STASH | VVL_B_REMOVED)) != VVL_B_STASH) continue;
            const VvlVersion *y = vvr_ver(v, x[k].newest);
            vu_s(&r->json, put++ ? ",{\"name\":" : "{\"name\":"); vvr_qn(&r->json, vvl_text(v->p, x[k].name_off), x[k].name_len);
            vu_s(&r->json, ",\"branch\":"); vvr_qn(&r->json, vvl_text(v->p, vvl_branches(v->p, NULL)[x[k].prime].name_off), vvl_branches(v->p, NULL)[x[k].prime].name_len);
            vu_f(&r->json, ",\"version\":%llu,\"time\":%lld,\"note\":", VVD_U(x[k].newest), (long long)x[k].time); vvr_qn(&r->json, vvl_text(v->p, y->note_off), y->note_len); vu_s(&r->json, "}");
        }
        vu_s(&r->json, "]");
        return VU_OK;
    }
    W5Lock l;
    int rc = vvr_branch_lock(v, (uint32_t)b, &l, err, errlen);
    if (rc) return rc;
    if (vvm_waits(v, (uint32_t)b)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "a merge into this branch waits for decisions: finish or stop it first");
    else if (what == VVR_S_SAVE) {
        char *path = NULL; PlkFile f; int ch = 0;
        uint32_t id = 0;
        if (!(rc = vvr_work_state(v, (uint32_t)b, &path, &f, &ch, err, errlen)) && !ch) rc = 1;
        if (!rc) {
            char nm[300];
            if (name && *name) snprintf(nm, sizeof nm, "%s", name); else { uint64_t n; (void)vvl_branches(v->p, &n); snprintf(nm, sizeof nm, "stash %llu", VVD_U(n)); }
            rc = vvr_branch_new(v, nm, vvl_branches(v->p, NULL)[b].newest, (uint32_t)b, VVL_B_STASH, &id, err, errlen);
        }
        if (!rc) {
            VvrHold h;
            uint64_t n = VVL_NONE;
            if (!(rc = vvr_hold(v, path, &h, err, errlen))) {
                const VvrSave s = {.branch = id, .content = path, .d = h.d, .parent = VVL_NONE, .second = VVL_NONE, .again = VVL_NONE, .note = note};
                rc = vvr_save(v, &s, &n, err, errlen);
                vvr_let_go(&h);
            }
            if (rc) { char e[300]; (void)vvr_row_put(v, id, VVL_B_REMOVED, VVL_B_STASH, NULL, e, sizeof e); }
            else if (!(rc = vvr_point(v, (uint32_t)b, VVL_NONE, 1, err, errlen)) && r) r->version = n;
        }
        free(path);
    } else {
        const int64_t s = vvm_stash_row(v, (uint32_t)b, name, err, errlen);
        if (s < 0) rc = VU_E_NOTFOUND;
        else if (what == VVR_S_DROP) rc = vvr_row_put(v, (uint32_t)s, VVL_B_REMOVED, VVL_B_STASH, NULL, err, errlen);
        else if (what == VVR_S_TAKE) {
            const VvrMerge none = {0};
            VvmWait w;
            const VvlBranch x = vvl_branches(v->p, NULL)[s];
            vvm_new(&w, VVM_STASH, (uint32_t)b, vvl_branches(v->p, NULL)[b].newest, &none);
            w.onto = (uint32_t)s;
            vvm_add_step(&w, x.stands, x.newest, VVL_NONE, VVL_NONE);
            rc = vvm_go(v, &w, 0, r, err, errlen);
            vvm_wait_free(&w);
        } else rc = vu_fail(err, errlen, VU_E_ARG, "what is to be done with it?");
    }
    w5box_unlock(&l);
    return rc;
}

/* ================================================================ answers */

int vvr_conflicts(Vvr *v, const char *branch, WJBuf *out, uint64_t *open, char *err, size_t errlen) {
    VVR_BEGIN(v);
    VVF_NOT(v);
    const int64_t b = vvr_branch_row(v, branch, err, errlen);
    if (b < 0) return VU_E_NOTFOUND;
    if (open) *open = 0;
    if (!vvm_waits(v, (uint32_t)b)) { if (out) vu_s(out, "[]"); return VU_OK; }
    VvmWait w;
    const int rc = vvm_get(v, (uint32_t)b, &w, err, errlen);
    if (rc) return rc;
    if (out) { vu_s(out, "["); for (uint64_t k = 0; k < w.listed; k++) { if (k) vu_s(out, ","); vvm_con_json(&w.con[k], k, out); } vu_s(out, "]"); }
    uint64_t n = w.all ? 0 : w.ncon - w.listed;
    for (uint64_t k = 0; k < w.listed; k++) n += !w.all && !w.con[k].take && !w.con[k].value;
    if (open) *open = n;
    vvm_wait_free(&w);
    return VU_OK;
}
int vvr_resolve(Vvr *v, const VvrResolve *o, uint64_t *left, char *err, size_t errlen) {
    VVR_BEGIN(v);
    VVF_NOT(v);
    if (!o || (o->take != VVR_OURS && o->take != VVR_THEIRS && !o->value)) return vu_fail(err, errlen, VU_E_ARG, "ours, theirs or a value?");
    const int64_t b = vvr_branch_row(v, o->branch, err, errlen);
    if (b < 0) return VU_E_NOTFOUND;
    W5Lock l;
    int rc = vvr_branch_lock(v, (uint32_t)b, &l, err, errlen);
    if (rc) return rc;
    VvmWait w;
    if (!(rc = vvm_get(v, (uint32_t)b, &w, err, errlen))) {
        uint64_t hit = 0, n = 0;
        if (o->all && o->value) rc = vu_fail(err, errlen, VU_E_ARG, "one value for all of them? Name a table, column or row");
        else if (!o->all && !o->n && !o->table && !o->column && o->row < 0) rc = vu_fail(err, errlen, VU_E_ARG, "which of them? A number, a table, a column, a row, or all");
        for (uint64_t k = 0; k < w.listed && !rc; k++) {
            VvmCon *c = &w.con[k];
            if (!o->all && ((o->n && o->n != k + 1) || (o->database && *o->database && strcmp(o->database, c->db)) || (o->table && strcmp(o->table, c->table)) || (o->column && (!c->column || strcmp(o->column, c->column))) || (o->row >= 0 && o->row != c->row))) continue;
            if (o->value && c->kind != VVM_CELL) { rc = vu_fail(err, errlen, VU_E_ARG, "conflict %llu is not about a cell: ours or theirs", VVD_U(k + 1)); break; }
            free(c->value); c->value = o->value ? v9_strdup(o->value) : NULL; c->take = o->value ? 0 : o->take;
            hit++;
        }
        if (!rc && o->all && w.ncon > w.listed) w.all = o->take;      /* also those that are not listed */
        if (!rc && !hit && !w.all) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no such conflict");
        if (!rc) rc = vvm_put(v, &w, err, errlen);
        n = w.all ? 0 : w.ncon - w.listed;
        for (uint64_t k = 0; k < w.listed; k++) n += !w.all && !w.con[k].take && !w.con[k].value;
        if (left) *left = n;
        vvm_wait_free(&w);
    }
    w5box_unlock(&l);
    return rc;
}
int vvr_finish(Vvr *v, const char *branch, VvrResult *r, char *err, size_t errlen) {
    VVR_BEGIN(v);
    VVF_NOT(v);
    if (r) { memset(r, 0, sizeof *r); r->version = VVR_NONE; }
    const int64_t b = vvr_branch_row(v, branch, err, errlen);
    if (b < 0) return VU_E_NOTFOUND;
    W5Lock l;
    int rc = vvr_branch_lock(v, (uint32_t)b, &l, err, errlen);
    if (rc) return rc;
    VvmWait w;
    if (!(rc = vvm_get(v, (uint32_t)b, &w, err, errlen))) {
        uint64_t n = w.all ? 0 : w.ncon - w.listed;
        for (uint64_t k = 0; k < w.listed; k++) n += !w.all && !w.con[k].take && !w.con[k].value;
        rc = n ? vu_fail(err, errlen, VU_E_CONFLICT, "%llu conflicts have no answer yet", VVD_U(n)) : vvm_go(v, &w, 0, r, err, errlen);
        vvm_wait_free(&w);
    }
    w5box_unlock(&l);
    return rc;
}
int vvr_stop(Vvr *v, const char *branch, char *err, size_t errlen) {
    VVR_BEGIN(v);
    VVF_NOT(v);
    const int64_t b = vvr_branch_row(v, branch, err, errlen);
    if (b < 0) return VU_E_NOTFOUND;
    W5Lock l;
    int rc = vvr_branch_lock(v, (uint32_t)b, &l, err, errlen);
    if (rc) return rc;
    char *p = vvm_path(v, (uint32_t)b);
    if (v9_unlink(p)) rc = errno == ENOENT ? vu_fail(err, errlen, VU_E_NOTFOUND, "nothing waits on this branch") : VU_SYS(p);
    free(p);
    w5box_unlock(&l);
    return rc;
}
#endif
