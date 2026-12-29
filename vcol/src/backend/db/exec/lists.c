/* lists.c: lists of values as a spreadsheet spreads them over cells: FILTER, SORT, UNIQUE, TAKE, VSTACK, GROUPBY .. and LAMBDA with MAP, REDUCE, SCAN, BYROW. exec.c includes it behind stats.c.
 * A list is JSON: [1,2,3] is a column of three cells, [[1,2],[3,4]] two rows of two. One value stands for a list of one cell. A cell that could not be worked out is {"error":"#VALUE!"}: whoever
 * takes its value fails, so that IFERROR sees it, and the other cells keep theirs. */
#ifndef VCOL_H
typedef int vcol_exec_lists_part_of_vcol_c;
#else

enum { XA_SLOTS = 64, XA_MOST = 1 << 26 };                            /* names that lambdas in each other may have; cells of a list */
typedef struct { uint64_t rows, cols; XVal *v; } XaGrid;
static const char xa_none[] = "{\"error\":\"#N/A\"}", xa_wrong[] = "{\"error\":\"#VALUE!\"}";
static int xa_bad(const XVal *a) { return a->t == XV_JSON && a->n >= 11 && !memcmp(a->v.p, "{\"error\":\"#", 11); }
static XVal xa_error(int none) { return none ? xv_bytes(XV_JSON, xa_none, sizeof xa_none - 1) : xv_bytes(XV_JSON, xa_wrong, sizeof xa_wrong - 1); }
static int xa_raise(XCtx *c, const XVal *a) { if (!xa_bad(a)) return 0; (void)xl_none(c, a->n == sizeof xa_none - 1 && !memcmp(a->v.p, xa_none, sizeof xa_none - 1)); return x_no(c, VU_E_DATA, "a cell of the list could not be worked out"); }
static int xa_room(XCtx *c, XaGrid *g, uint64_t rows, uint64_t cols) {
    if ((cols && rows > XA_MOST / cols) || rows > XA_MOST || cols > XA_MOST) return x_no(c, VU_E_LIMIT, "a list has at most %d cells", XA_MOST);
    g->rows = rows; g->cols = cols; g->v = (XVal *)xm_get(c->mem, (rows * cols + 1) * sizeof(XVal));
    return g->v ? 0 : x_big(c);
}
static int xa_read(XCtx *c, const XVal *a, XaGrid *g) {
    WJDoc d; int64_t x; const uint8_t *p = a->v.p; uint64_t k = 0;
    if (a->t == XV_JSON) while (k < a->n && p[k] <= ' ') k++;
    if (a->t != XV_JSON || k == a->n || p[k] != '[') { if (xa_room(c, g, 1, 1)) return -1; g->v[0] = *a; return 0; }
    if (xj_open(c, a, &d, &x)) return -1;
    const WJNode *n = &d.node[x]; const uint64_t rows = n->n; uint64_t cols = 1, at = (uint64_t)x + 1; int two = rows != 0;
    for (uint64_t r = 0, y = at; r < rows; r++, y = wj_next(&d, y)) { if (d.node[y].t != WJ_ARR) { two = 0; cols = 1; break; } if (d.node[y].n > cols) cols = d.node[y].n; }
    uint8_t *text = (uint8_t *)xm_get(c->mem, d.ntext + 1); int rc = text ? xa_room(c, g, rows, rows ? cols : 0) : x_big(c);
    if (!rc && d.ntext) memcpy(text, d.text, (size_t)d.ntext);
    for (uint64_t r = 0; r < rows && !rc; r++, at = wj_next(&d, at)) {
        const uint64_t many = two ? d.node[at].n : 1; uint64_t y = two ? at + 1 : at;
        for (uint64_t q = 0; q < cols && !rc; q++) {
            XVal *o = &g->v[r * cols + q]; if (q >= many) { *o = xa_error(1); continue; }
            if (d.node[y].t >= WJ_ARR) rc = xj_give(c, &d, (int64_t)y, 0, o); else { xj_val(&d, (int64_t)y, o); if (o->t == XV_TEXT) o->v.p = text + d.node[y].v.s.a; }
            y = wj_next(&d, y);
        }
    }
    wj_free(&d); return rc ? -1 : 0;
}
/* flat: 1 one list whatever the shape, 2 always rows, 0 a column is one list */
static int xa_write(XCtx *c, const XaGrid *g, int flat, XVal *o) {
    WJBuf b = {0}; const int lines = flat == 2 || (!flat && g->cols != 1); vu_s(&b, "[");
    for (uint64_t r = 0, i = 0; r < g->rows; r++) {
        if (lines) vu_s(&b, r ? ",[" : "[");
        for (uint64_t q = 0; q < g->cols; q++, i++) { if (lines ? q : i) vu_s(&b, ","); if (xj_put(c, &g->v[i], &b)) { free(b.p); return -1; } }
        if (lines) vu_s(&b, "]");
        if (c->mem->max && b.n > c->mem->max) { free(b.p); return x_big(c); }
    }
    vu_s(&b, "]"); return xv_buf(c, XV_JSON, &b, o);
}
static int xa_give(XCtx *c, const XaGrid *g, XVal *o) { return g->rows && g->cols ? xa_write(c, g, 0, o) : x_no(c, VU_E_DATA, "nothing is left of the list"); }
static int xa_yes(XCtx *c, const XVal *a, int *yes) { double f; if (xa_raise(c, a) || xl_float(c, a, &f)) return -1; *yes = f != 0; return 0; }
static int xa_num(XCtx *c, const XVal *a, double other, double *f) { if (!a || a->t == XV_NULL) { *f = other; return 0; } if (a->t == XV_JSON) { XaGrid g; if (xa_read(c, a, &g)) return -1; if (!g.rows || xa_raise(c, &g.v[0])) return g.rows ? -1 : x_no(c, VU_E_DATA, "a number is needed here"); return xl_float(c, &g.v[0], f); } return xl_float(c, a, f); }
/* numbers, texts, yes and no, errors, blanks; capitals do not matter */
static int xa_kind(const XVal *a) { return a->t == XV_NULL ? 4 : xa_bad(a) ? 3 : 0; }
typedef struct { XCtx *c; const XaGrid *g; const uint32_t *col; const int *down; uint32_t n; int rc; } XOrd;
static int xa_order(XCtx *c, const XVal *a, const XVal *b, int down) { const int x = xa_kind(a), y = xa_kind(b); int r = 0; if (x || y) return x == y ? 0 : x < y ? -1 : 1; if (a->t == XV_JSON || b->t == XV_JSON) r = x_order(a, b); else if (xl_compare(c, a, b, &r)) return 0; return down ? -r : r; }
static int xa_rows(const XOrd *o, uint64_t a, uint64_t b) { for (uint32_t k = 0; k < o->n; k++) { const int r = xa_order(o->c, &o->g->v[a * o->g->cols + o->col[k]], &o->g->v[b * o->g->cols + o->col[k]], o->down[k]); if (r) return r; } return 0; }
static uint64_t *xa_sorted(XOrd *o) {                                 /* the rows in order, equal ones as they were */
    const uint64_t n = o->g->rows; uint64_t *a = (uint64_t *)xm_get(o->c->mem, (n + 1) * 8), *b = (uint64_t *)xm_get(o->c->mem, (n + 1) * 8);
    if (!a || !b) { (void)x_big(o->c); return NULL; }
    for (uint64_t k = 0; k < n; k++) a[k] = k;
    for (uint64_t w = 1; w < n; w *= 2) {
        for (uint64_t lo = 0; lo < n; lo += 2 * w) {
            const uint64_t mid = lo + w < n ? lo + w : n, hi = lo + 2 * w < n ? lo + 2 * w : n; uint64_t i = lo, j = mid;
            for (uint64_t k = lo; k < hi; k++) b[k] = i < mid && (j >= hi || xa_rows(o, a[i], a[j]) <= 0) ? a[i++] : a[j++];
        }
        uint64_t *t = a; a = b; b = t;
    }
    return o->c->code ? NULL : a;
}
static int xa_turn(XCtx *c, XaGrid *g) { XaGrid t; if (xa_room(c, &t, g->cols, g->rows)) return -1; for (uint64_t r = 0; r < g->rows; r++) for (uint64_t q = 0; q < g->cols; q++) t.v[q * g->rows + r] = g->v[r * g->cols + q]; *g = t; return 0; }
static int xa_pick(XCtx *c, const XaGrid *g, const uint64_t *row, uint64_t n, XaGrid *o) { if (xa_room(c, o, n, g->cols)) return -1; for (uint64_t k = 0; k < n; k++) memcpy(&o->v[k * g->cols], &g->v[row[k] * g->cols], (size_t)g->cols * sizeof(XVal)); return 0; }
static XVal xa_at(const XaGrid *g, uint64_t r, uint64_t q) { if (g->rows == 1) r = 0; if (g->cols == 1) q = 0; return r < g->rows && q < g->cols ? g->v[r * g->cols + q] : xa_error(1); }      /* one row or column stands for as many as are needed */
static int xa_same(XCtx *c, const XaGrid *g, uint64_t a, uint64_t b) { for (uint64_t q = 0; q < g->cols; q++) { const XVal *x = &g->v[a * g->cols + q], *y = &g->v[b * g->cols + q]; if (x->t == XV_NULL || y->t == XV_NULL ? x->t != y->t : xa_order(c, x, y, 0) != 0) return 0; } return 1; }

enum { XA_FLAT, XA_LINES, XA_SHOW, XA_FILTER, XA_SORT, XA_SORTBY, XA_UNIQUE, XA_TAKE, XA_DROP, XA_ROWS, XA_COLS, XA_TOCOL, XA_TOROW, XA_WRAPROWS, XA_WRAPCOLS, XA_VSTACK, XA_HSTACK, XA_EXPAND, XA_RANDOM, XA_TRIM, XA_TEXT, XA_SPLIT, XA_FREQ, XA_MODES, XA_SEQ, XA_TURN, XA_INDEX, XA_MATCH, XA_NROWS, XA_NCOLS, XA_ITEM, XA_WIDTH };
static int xa_split(XCtx *c, const XVal *a, uint32_t n, XVal *o) {   /* TEXTSPLIT(text, between columns, between rows, without empty ones, any case, what fills up) */
    XVal t; XaGrid by[2], g; double skip, any; uint64_t cap = 0, rows = 0, cols = 0, many = 0; typedef struct { uint64_t at, n, row; } Part; Part *p = NULL;
    if (xl_plain(c, a, &t) || xa_num(c, n > 3 ? &a[3] : NULL, 0, &skip) || xa_num(c, n > 4 ? &a[4] : NULL, 0, &any)) return -1;
    for (uint32_t z = 0; z < 2; z++) { by[z].rows = by[z].cols = 0; by[z].v = NULL; if (n > z + 1 && a[z + 1].t != XV_NULL && xa_read(c, &a[z + 1], &by[z])) return -1; for (uint64_t k = 0; k < by[z].rows * by[z].cols; k++) { XVal s; if (xa_raise(c, &by[z].v[k]) || xl_plain(c, &by[z].v[k], &s)) return -1; if (!s.n) return x_no(c, VU_E_DATA, "what stands between must be a text"); if (any && xl_case(c, &s, 1, 0, &s)) return -1; by[z].v[k] = s; } }
    if (!by[0].rows && !by[1].rows) return x_no(c, VU_E_DATA, "what stands between is missing");
    XVal low = t; if (any) { if (xl_case(c, &t, 1, 0, &low)) return -1; if (low.n != t.n) low = t; }
    uint64_t from = 0;
    for (uint64_t i = 0; i <= t.n;) {
        int hit = i == t.n ? 3 : 0; uint64_t len = 0;
        for (int z = 1; z >= 0 && !hit; z--) for (uint64_t k = 0; k < by[z].rows * by[z].cols; k++) { const XVal *s = &by[z].v[k]; if (s->n > len && i + s->n <= t.n && !memcmp(low.v.p + i, s->v.p, (size_t)s->n)) { hit = z + 1; len = s->n; } }
        if (!hit) { i++; continue; }
        if (!skip || i > from) { if (many == cap) { cap = cap ? 2 * cap : 16; Part *q = (Part *)xm_get(c->mem, cap * sizeof *q); if (!q) return x_big(c); if (many) memcpy(q, p, (size_t)many * sizeof *q); p = q; } p[many].at = from; p[many].n = i - from; p[many++].row = rows; }
        if (hit == 3) break;
        if (hit == 2) rows += !skip || (many && p[many - 1].row == rows);
        i += len; from = i;
    }
    if (!many) return x_no(c, VU_E_DATA, "nothing is left of the text");
    rows = p[many - 1].row + 1; for (uint64_t k = 0, q = 0; k < many; k++) { q = k && p[k].row == p[k - 1].row ? q + 1 : 0; if (q >= cols) cols = q + 1; }
    if (xa_room(c, &g, rows, cols)) return -1;
    for (uint64_t k = 0; k < rows * cols; k++) g.v[k] = n > 5 ? a[5] : xa_error(1);
    for (uint64_t k = 0, q = 0; k < many; k++) { q = k && p[k].row == p[k - 1].row ? q + 1 : 0; g.v[p[k].row * cols + q] = xv_bytes(XV_TEXT, t.v.p + p[k].at, p[k].n); }
    return xa_give(c, &g, o);
}
static int xa_match(XCtx *c, const XVal *a, uint32_t n, XVal *o) {   /* XMATCH(value, list, 0 | -1 or the next smaller | 1 or the next larger | 2 with * and ?, search from the end) */
    XaGrid g; double mode, way; uint64_t best = UINT64_MAX; if (xa_read(c, &a[1], &g) || xa_num(c, n > 2 ? &a[2] : NULL, 0, &mode) || xa_num(c, n > 3 ? &a[3] : NULL, 1, &way) || xa_raise(c, a)) return -1;
    if (g.rows != 1 && g.cols != 1) return x_no(c, VU_E_DATA, "a list to look in has one row or one column");
    const uint64_t many = g.rows * g.cols;
    for (uint64_t i = 0; i < many; i++) {
        const uint64_t k = way < 0 ? many - 1 - i : i; const XVal *v = &g.v[k]; int r; if (xa_kind(v)) continue;
        if (mode == 2 && a->t == XV_TEXT) { XVal q[2] = {*v, *a}, hit; if (xl_general(c, v, 1, 0, &q[0]) || xl_match(c, q, 2, 0, &hit)) return -1; if (hit.v.i) { best = k; break; } continue; }
        if ((v->t == XV_TEXT) != (a->t == XV_TEXT) || (v->t == XV_BOOL) != (a->t == XV_BOOL)) continue;      /* a text is no number */
        if (xl_compare(c, v, a, &r)) return -1;
        if (!r) { best = k; break; }
        if ((mode == -1 && r < 0) || (mode == 1 && r > 0)) { if (best != UINT64_MAX) { if (xl_compare(c, v, &g.v[best], &r)) return -1; if (mode == -1 ? r <= 0 : r >= 0) continue; } best = k; }
    }
    if (best == UINT64_MAX) { (void)xl_none(c, 1); return x_no(c, VU_E_DATA, "the value was not found"); }
    *o = xv_int((int64_t)best + 1); return 0;
}
static int xa_stack(XCtx *c, const XVal *a, uint32_t n, int beside, XVal *o) {
    XaGrid *g = (XaGrid *)xm_get(c->mem, n * sizeof *g), r; uint64_t rows = 0, cols = 0, at = 0; if (!g) return x_big(c);
    for (uint32_t k = 0; k < n; k++) { if (xa_read(c, &a[k], &g[k])) return -1; if (beside) { cols += g[k].cols; if (g[k].rows > rows) rows = g[k].rows; } else { rows += g[k].rows; if (g[k].cols > cols) cols = g[k].cols; } }
    if (xa_room(c, &r, rows, cols)) return -1;
    for (uint64_t k = 0; k < rows * cols; k++) r.v[k] = xa_error(1);
    for (uint32_t k = 0; k < n; k++) { for (uint64_t i = 0; i < g[k].rows; i++) for (uint64_t q = 0; q < g[k].cols; q++) r.v[(beside ? i : at + i) * cols + (beside ? at + q : q)] = g[k].v[i * g[k].cols + q]; at += beside ? g[k].cols : g[k].rows; }
    return xa_give(c, &r, o);
}
static int xa_make(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* SEQUENCE and RANDARRAY: rows, columns, .. */
    double f[5] = {1, 1, how == XA_SEQ, 1, 0}; XaGrid g;
    for (uint32_t k = 0; k < n && k < 5; k++) if (xa_num(c, &a[k], f[k], &f[k])) return -1;
    const double rows = trunc(f[0]), cols = trunc(f[1]); if (!(rows >= 1) || !(cols >= 1) || rows > XA_MOST || cols > XA_MOST) return x_no(c, VU_E_DATA, "a list has at least one row and one column");
    if (how == XA_RANDOM && !(f[2] <= f[3])) return x_no(c, VU_E_DATA, "the smallest number is larger than the largest");
    if (xa_room(c, &g, (uint64_t)rows, (uint64_t)cols)) return -1;
    for (uint64_t k = 0; k < g.rows * g.cols; k++) {
        if (how == XA_SEQ) { if (xl_give(c, f[2] + (double)k * f[3], &g.v[k])) return -1; continue; }
        XVal r; if (xf_real2(c, a, 0, 15, &r)) return -1;
        if (f[4]) { const double lo = ceil(f[2]), hi = floor(f[3]); if (lo > hi) return x_no(c, VU_E_DATA, "no whole number lies between these"); g.v[k] = xv_int((int64_t)(lo + floor(xv_f(&r) * (hi - lo + 1)))); } else g.v[k] = xv_float(f[2] + xv_f(&r) * (f[3] - f[2]));
    }
    return xa_give(c, &g, o);
}
static int xa_fn(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XaGrid g, m, r; double f = 0, h = 0; uint64_t k = 0, w = 0, *at; int yes;
    if (how == XA_SEQ || how == XA_RANDOM) return xa_make(c, a, n, how, o);
    if (how == XA_SPLIT) return xa_split(c, a, n, o);
    if (how == XA_MATCH) return xa_match(c, a, n, o);
    if (how == XA_VSTACK || how == XA_HSTACK) return xa_stack(c, a, n, how == XA_HSTACK, o);
    if (xa_read(c, a, &g)) return -1;
    const uint64_t all = g.rows * g.cols;
    switch (how) {
    case XA_FLAT: for (; k < all; k++) if (xa_raise(c, &g.v[k])) return -1; return xa_write(c, &g, 1, o);
    case XA_LINES: return xa_write(c, &g, 2, o);
    case XA_SHOW: if (all != 1) return xa_give(c, &g, o); if (xa_raise(c, g.v)) return -1; *o = g.v[0]; return 0;
    case XA_NROWS: *o = xv_int((int64_t)g.rows); return 0; case XA_NCOLS: *o = xv_int((int64_t)g.cols); return 0;
    case XA_ITEM: if (xa_num(c, &a[1], 1, &f)) return -1; *o = f >= 1 && f <= (double)all && !xa_bad(&g.v[(uint64_t)f - 1]) ? g.v[(uint64_t)f - 1] : xv_null(); return 0;      /* for the cells of a table: an error is a blank */
    case XA_FILTER: {
        if (xa_read(c, &a[1], &m)) return -1;
        const int cols = m.rows == 1 && m.cols == g.cols && !(g.rows == 1 && g.cols == 1); if (!cols && !(m.cols == 1 && m.rows == g.rows)) return x_no(c, VU_E_DATA, "the conditions must be as many as the rows");
        if (cols && xa_turn(c, &g)) return -1;
        if (!(at = (uint64_t *)xm_get(c->mem, (g.rows + 1) * 8))) return x_big(c);
        for (; k < g.rows; k++) { if (xa_yes(c, &m.v[k], &yes)) return -1; if (yes) at[w++] = k; }
        if (!w) { if (n > 2) { *o = a[2]; return 0; } return x_no(c, VU_E_DATA, "no row fits the condition"); }
        if (xa_pick(c, &g, at, w, &r) || (cols && xa_turn(c, &r))) return -1;
        return xa_give(c, &r, o);
    }
    case XA_SORT: case XA_SORTBY: {                                   /* list, columns, 1 or -1, by columns; list, by, 1 or -1, by .. */
        XaGrid by = g, u = {0, 0, NULL}, v = {0, 0, NULL}; uint32_t many = how == XA_SORT ? 1 : n / 2, *col = NULL; int *down = NULL, side = 0;
        if (how == XA_SORT) { if (n > 3) { if (xa_num(c, &a[3], 0, &f)) return -1; side = f != 0; } if (n > 1 && a[1].t != XV_NULL) { if (xa_read(c, &a[1], &u)) return -1; many = (uint32_t)(u.rows * u.cols); } if (n > 2 && a[2].t != XV_NULL && xa_read(c, &a[2], &v)) return -1; }
        if (side) { if (xa_turn(c, &g)) return -1; by = g; }
        if (!many || many > 1000 || !(col = (uint32_t *)xm_get(c->mem, many * sizeof *col)) || !(down = (int *)xm_get(c->mem, many * sizeof *down))) return x_big(c);
        for (uint32_t z = 0; z < many; z++) {
            f = 1; h = 1; if (how == XA_SORT) { if (u.v && (xa_raise(c, &u.v[z]) || xl_float(c, &u.v[z], &f))) return -1; const uint64_t vn = v.rows * v.cols; if (vn && xl_float(c, &v.v[vn == 1 ? 0 : z < vn ? z : vn - 1], &h)) return -1; }
            else {
                if (xa_read(c, &a[1 + 2 * z], &m) || xa_num(c, 2 + 2 * z < n ? &a[2 + 2 * z] : NULL, 1, &h)) return -1;
                if (!z) { side = m.rows == 1 && m.cols == g.cols && g.rows != 1; if (side && xa_turn(c, &g)) return -1; if (xa_room(c, &by, g.rows, many)) return -1; }
                if (m.rows * m.cols != g.rows || (m.rows != 1 && m.cols != 1)) return x_no(c, VU_E_DATA, "what is sorted by must be as long as the list");
                for (k = 0; k < g.rows; k++) by.v[k * many + z] = m.v[k];
                f = z + 1;
            }
            if (!(f >= 1 && f <= (double)by.cols) || (h != 1 && h != -1)) return x_no(c, VU_E_DATA, "a column of the list and 1 or -1 are needed for an order");
            col[z] = (uint32_t)f - 1; down[z] = h < 0;
        }
        XOrd q = {c, &by, col, down, many, 0}; if (!(at = xa_sorted(&q)) || xa_pick(c, &g, at, g.rows, &r) || (side && xa_turn(c, &r))) return -1;
        return xa_give(c, &r, o);
    }
    case XA_UNIQUE: {
        double side = 0, once = 0; if (xa_num(c, n > 1 ? &a[1] : NULL, 0, &side) || xa_num(c, n > 2 ? &a[2] : NULL, 0, &once) || (side != 0 && xa_turn(c, &g))) return -1;
        uint32_t *col = (uint32_t *)xm_get(c->mem, (g.cols + 1) * sizeof *col); int *down = (int *)xm_get(c->mem, (g.cols + 1) * sizeof *down); uint8_t *keep = (uint8_t *)xm_get(c->mem, g.rows + 1); if (!col || !down || !keep) return x_big(c);
        for (uint32_t z = 0; z < g.cols; z++) { col[z] = z; down[z] = 0; }
        XOrd q = {c, &g, col, down, (uint32_t)g.cols, 0}; if (!(at = xa_sorted(&q))) return -1;
        memset(keep, 0, (size_t)g.rows); for (uint64_t i = 0, j; i < g.rows; i = j) { for (j = i + 1; j < g.rows && xa_same(c, &g, at[i], at[j]); j++) {} keep[at[i]] = !once || j == i + 1; }
        for (; k < g.rows; k++) if (keep[k]) at[w++] = k;
        if (xa_pick(c, &g, at, w, &r) || (side != 0 && xa_turn(c, &r))) return -1;
        return xa_give(c, &r, o);
    }
    case XA_TAKE: case XA_DROP: case XA_EXPAND: {                     /* rows, columns: below 0 from the end; what is left out stays whole */
        const int have = n > 1 && a[1].t != XV_NULL, too = n > 2 && a[2].t != XV_NULL; uint64_t x0 = 0, x1 = g.rows, y0 = 0, y1 = g.cols;
        if (xa_num(c, have ? &a[1] : NULL, (double)g.rows, &f) || xa_num(c, too ? &a[2] : NULL, (double)g.cols, &h)) return -1;
        f = trunc(f); h = trunc(h);
        if (how == XA_EXPAND) {
            if (f < (double)g.rows || h < (double)g.cols || f > XA_MOST || h > XA_MOST) return x_no(c, VU_E_DATA, "a list can only become larger");
            if (xa_room(c, &r, (uint64_t)f, (uint64_t)h)) return -1;
            for (uint64_t i = 0; i < r.rows; i++) for (uint64_t q = 0; q < r.cols; q++) r.v[i * r.cols + q] = i < g.rows && q < g.cols ? g.v[i * g.cols + q] : n > 3 ? a[3] : xa_error(1);
            return xa_give(c, &r, o);
        }
        for (int z = 0; z < 2; z++) { const double many = (double)(z ? g.cols : g.rows), t = z ? h : f; uint64_t *lo = z ? &y0 : &x0, *hi = z ? &y1 : &x1; if (!(z ? too : have)) continue; const uint64_t part = (uint64_t)fmin(fabs(t), many); if (how == XA_TAKE) { if (t >= 0) *hi = part; else *lo = *hi - part; } else { if (t >= 0) *lo = part; else *hi -= part; } }
        if (xa_room(c, &r, x1 - x0, y1 - y0)) return -1;
        for (uint64_t i = x0; i < x1; i++) for (uint64_t q = y0; q < y1; q++) r.v[(i - x0) * r.cols + q - y0] = g.v[i * g.cols + q];
        return xa_give(c, &r, o);
    }
    case XA_ROWS: case XA_COLS: {
        if (how == XA_COLS && xa_turn(c, &g)) return -1;
        for (uint32_t z = 1; z < n; z++) { if (xa_read(c, &a[z], &m)) return -1; w += m.rows * m.cols; }
        if (!w || w > XA_MOST || !(at = (uint64_t *)xm_get(c->mem, w * 8))) return x_big(c);
        for (uint32_t z = 1; z < n; z++) { if (xa_read(c, &a[z], &m)) return -1; for (uint64_t i = 0; i < m.rows * m.cols; i++) { if (xa_raise(c, &m.v[i]) || xl_float(c, &m.v[i], &f)) return -1; f = trunc(f); if (f < 0) f += (double)g.rows + 1; if (!(f >= 1 && f <= (double)g.rows)) return x_no(c, VU_E_DATA, "the list has no such row or column"); at[k++] = (uint64_t)f - 1; } }
        if (xa_pick(c, &g, at, w, &r) || (how == XA_COLS && xa_turn(c, &r))) return -1;
        return xa_give(c, &r, o);
    }
    case XA_TOCOL: case XA_TOROW: {                                   /* leave out: 1 blanks, 2 errors, 3 both; column by column */
        double skip = 0, down = 0; if (xa_num(c, n > 1 ? &a[1] : NULL, 0, &skip) || xa_num(c, n > 2 ? &a[2] : NULL, 0, &down) || (down != 0 && xa_turn(c, &g)) || xa_room(c, &r, all, 1)) return -1;
        for (; k < all; k++) { const int kind = xa_kind(&g.v[k]); if ((kind == 4 && ((int)skip & 1)) || (kind == 3 && ((int)skip & 2))) continue; r.v[w++] = g.v[k]; }
        r.rows = how == XA_TOCOL ? w : w != 0; r.cols = how == XA_TOCOL ? 1 : w; return xa_give(c, &r, o);
    }
    case XA_WRAPROWS: case XA_WRAPCOLS: {
        if (xa_num(c, &a[1], 0, &f)) return -1;
        if (g.rows != 1 && g.cols != 1) return x_no(c, VU_E_DATA, "only one row or column can be wrapped");
        if (!(f >= 1)) return x_no(c, VU_E_DATA, "a line holds at least one value");
        const uint64_t line = f > (double)all ? all : (uint64_t)f; if (xa_room(c, &r, (all + line - 1) / line, line)) return -1;
        for (; k < r.rows * line; k++) r.v[k] = k < all ? g.v[k] : n > 2 ? a[2] : xa_error(1);
        if (how == XA_WRAPCOLS && xa_turn(c, &r)) return -1;
        return xa_give(c, &r, o);
    }
    case XA_TURN: if (xa_turn(c, &g)) return -1; return xa_give(c, &g, o);
    case XA_TRIM: {                                                  /* TRIMRANGE: blank rows and columns at the ends; 0 none, 1 before, 2 behind, 3 both */
        double x = 3, y = 3; uint64_t e[4] = {0, g.rows, 0, g.cols}; if (xa_num(c, n > 1 ? &a[1] : NULL, 3, &x) || xa_num(c, n > 2 ? &a[2] : NULL, 3, &y)) return -1;
        for (int z = 0; z < 4; z++) { if (!((int)(z < 2 ? x : y) >> (z & 1) & 1)) continue; for (;;) { if (e[z & 2] >= e[(z & 2) + 1]) break; const uint64_t i = z & 1 ? e[z] - 1 : e[z]; int full = 0; if (z < 2) for (uint64_t q = 0; q < g.cols; q++) full |= g.v[i * g.cols + q].t != XV_NULL; else for (uint64_t q = 0; q < g.rows; q++) full |= g.v[q * g.cols + i].t != XV_NULL; if (full) break; if (z & 1) e[z]--; else e[z]++; } }
        if (xa_room(c, &r, e[1] - e[0], e[3] - e[2])) return -1;
        for (uint64_t i = 0; i < r.rows; i++) for (uint64_t q = 0; q < r.cols; q++) r.v[i * r.cols + q] = g.v[(i + e[0]) * g.cols + q + e[2]];
        return xa_give(c, &r, o);
    }
    case XA_TEXT: {                                                  /* ARRAYTOTEXT: 0 as cells show it, 1 as a formula has it */
        WJBuf b = {0}; if (xa_num(c, n > 1 ? &a[1] : NULL, 0, &f)) return -1;
        if (f) vu_s(&b, "{");
        for (; k < all; k++) { XVal t, q[2] = {g.v[k], xv_int(f != 0)}; if (k) vu_s(&b, !f ? ", " : k % g.cols ? "," : ";"); if (xa_bad(&g.v[k])) { wjb_put(&b, g.v[k].v.p + 10, g.v[k].n - 12); continue; } if (xe_astext(c, q, 2, 0, &t)) { free(b.p); return -1; } if (t.t != XV_NULL) wjb_put(&b, t.v.p, t.n); }
        if (f) vu_s(&b, "}");
        return xv_buf(c, XV_TEXT, &b, o);
    }
    case XA_FREQ: case XA_MODES: {                                   /* FREQUENCY(numbers, upper ends); MODE.MULT */
        XsList l, e; if (xs_list(c, a, &l)) return -1;
        xs_pack(&l); if (l.n) qsort(l.v, (size_t)l.n, 8, xs_up);
        if (how == XA_MODES) {
            uint64_t most = 1; for (uint64_t i = 0, j; i < l.n; i = j) { for (j = i; j < l.n && l.v[j] == l.v[i]; j++) {} if (j - i > most) most = j - i; }
            if (most < 2) { (void)xl_none(c, 1); return x_no(c, VU_E_DATA, "no number is there twice"); }
            if (xa_room(c, &r, l.n, 1)) return -1;
            for (uint64_t i = 0, j; i < l.n; i = j) { for (j = i; j < l.n && l.v[j] == l.v[i]; j++) {} if (j - i == most && xl_give(c, l.v[i], &r.v[w++])) return -1; }
            r.rows = w; return xa_give(c, &r, o);
        }
        if (xs_list(c, &a[1], &e)) return -1;
        xs_pack(&e); if (xa_room(c, &r, e.n + 1, 1)) return -1;
        for (uint64_t i = 0; i <= e.n; i++) { double lo = -INFINITY, hi = i < e.n ? e.v[i] : INFINITY; for (uint64_t j = 0; j < e.n; j++) if (e.v[j] < hi && e.v[j] > lo) lo = e.v[j]; uint64_t hits = 0; int first = 1; for (uint64_t j = 0; j < i && i < e.n; j++) first &= e.v[j] != hi; for (uint64_t j = 0; j < l.n; j++) hits += l.v[j] > lo && l.v[j] <= hi; r.v[i] = xv_int(first ? (int64_t)hits : 0); }
        return xa_give(c, &r, o);
    }
    default: {                                                       /* XA_INDEX(list, row, column): 0 or nothing: all of them */
        const int one = n < 3 && g.rows == 1; if (xa_num(c, n > 1 ? &a[1] : NULL, 0, &f) || xa_num(c, n > 2 ? &a[2] : NULL, 0, &h)) return -1;
        if (one) { h = f; f = 1; }
        f = trunc(f); h = trunc(h); if (!(f >= 0 && f <= (double)g.rows) || !(h >= 0 && h <= (double)g.cols)) return x_no(c, VU_E_DATA, "the list has no such place");
        if (g.cols == 1 && !h) h = 1;
        if (g.rows == 1 && !f) f = 1;
        if (f && h) { *o = g.v[((uint64_t)f - 1) * g.cols + (uint64_t)h - 1]; return xa_raise(c, o); }
        if (xa_room(c, &r, f ? 1 : g.rows, h ? 1 : g.cols)) return -1;
        for (uint64_t i = 0; i < r.rows; i++) for (uint64_t q = 0; q < r.cols; q++) r.v[i * r.cols + q] = g.v[(f ? (uint64_t)f - 1 : i) * g.cols + (h ? (uint64_t)h - 1 : q)];
        return xa_give(c, &r, o);
    }
    }
}

/* ================================================================ LAMBDA */

/* xl_each(how, first slot, options, body, values ..): works the body out again and again, each time with other values in the slots that xl_arg(slot) reads. x_eval gives it the expressions themselves */
enum { XE_LET, XE_MAP, XE_REDUCE, XE_SCAN, XE_ROW, XE_COL, XE_MAKE, XE_GROUP, XE_PIVOT };
static int xy_arg(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    (void)n; (void)how; const int64_t k = a->t == XV_INT ? a->v.i : -1;
    if (!c->lam || k < 0 || k >= XA_SLOTS) return x_no(c, VU_E_ARG, "the names of a LAMBDA cannot be used within a function over a group or over other rows");
    *o = c->lam[k]; return xa_raise(c, o);
}
static int xy_each(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) { (void)a; (void)n; (void)how; (void)o; return x_no(c, VU_E_ARG, "a LAMBDA cannot stand here"); }
typedef struct { XCtx *c; const XE *body; XMem mem; const uint64_t *all; uint64_t nall, col; } XLam;      /* all, nall, col: what stands in the second place of a group already */
static int xy_run(XLam *l, XMem *to, XVal *o) {                     /* the body once: what it needs meanwhile is given back, what comes out is copied to. A failure becomes a cell that says so */
    XCtx *c = l->c; XVal r; XMem *own = c->mem; if (c->stop && c->stop(c)) return -1;
    c->mem = &l->mem; int rc = x_eval(c, l->body, &r); c->mem = to;
    if (rc) { const int none = c->none; if (xl_fails(c)) { *o = xa_error(none); rc = 0; } }
    else if (xv_long(&r)) rc = xv_copy(c, r.t, r.v.p, r.n, o); else *o = r;
    c->mem = own; xm_clear(&l->mem); return rc;
}
static int xy_fold(XLam *l, XVal *slot, XVal sum, const XaGrid *g, int first, XVal *o) {      /* REDUCE: the sum moves between two places, so that the old one is given back */
    XCtx *c = l->c; const uint64_t all = g->rows * g->cols; uint64_t i = 0; int rc = 0, side = 0; XMem two[2]; memset(two, 0, sizeof two); two[0].max = two[1].max = c->mem->max;
    if (first && all) { sum = g->v[0]; i = 1; }
    for (; i < all && !rc; i++) { slot[0] = sum; slot[1] = g->v[i]; rc = xy_run(l, &two[side], &sum); side = !side; xm_clear(&two[side]); }
    if (!rc) rc = xa_raise(c, &sum) || (xv_long(&sum) ? xv_copy(c, sum.t, sum.v.p, sum.n, o) : (*o = sum, 0));
    xm_free(&two[0]); xm_free(&two[1]); return rc;
}
static int xy_cell(XCtx *c, XVal *v) {                               /* a cell holds one value: a list of one becomes it, a longer one is an error */
    if (v->t != XV_JSON || !v->n || *v->v.p != '[') return 0;
    XaGrid g; if (xa_read(c, v, &g)) return -1;
    *v = g.rows * g.cols == 1 ? g.v[0] : xa_error(0); return 0;
}
static int xy_line(XCtx *c, const XaGrid *g, uint64_t k, int col, XVal *o) { XaGrid t; if (xa_room(c, &t, col ? g->rows : 1, col ? 1 : g->cols)) return -1; for (uint64_t i = 0; i < (col ? g->rows : g->cols); i++) t.v[i] = col ? g->v[i * g->cols + k] : g->v[k * g->cols + i]; return xa_write(c, &t, 0, o); }
static int xy_some(XCtx *c, const XaGrid *g, uint64_t col, const uint64_t *row, uint64_t n, XVal *o) { XaGrid t; if (xa_room(c, &t, n, 1)) return -1; for (uint64_t i = 0; i < n; i++) t.v[i] = g->v[row[i] * g->cols + col]; return xa_write(c, &t, 1, o); }
/* the rows of g that at lists, in groups of equal ones: at is sorted, end[k] is where group k ends */
static int xy_groups(XCtx *c, const XaGrid *g, uint64_t *at, uint64_t n, uint64_t cols, uint64_t **end, uint64_t *many) {
    uint64_t *e = (uint64_t *)xm_get(c->mem, (n + 1) * 8); XaGrid key = *g; *many = 0; if (!e) return x_big(c);
    for (uint64_t i = 0, j; i < n; i = j) { for (j = i + 1; j < n; j++) { int same = 1; for (uint64_t q = 0; q < cols && same; q++) { const XVal *x = &key.v[at[i] * key.cols + q], *y = &key.v[at[j] * key.cols + q]; same = x->t == XV_NULL || y->t == XV_NULL ? x->t == y->t : !xa_order(c, x, y, 0); } if (!same) break; } e[(*many)++] = j; }
    *end = e; return c->code ? -1 : 0;
}
static uint64_t *xy_sort(XCtx *c, const XaGrid *g) {
    uint32_t *col = (uint32_t *)xm_get(c->mem, (g->cols + 1) * sizeof *col); int *down = (int *)xm_get(c->mem, (g->cols + 1) * sizeof *down); if (!col || !down) { (void)x_big(c); return NULL; }
    for (uint32_t z = 0; z < g->cols; z++) { col[z] = z; down[z] = 0; }
    XOrd q = {c, g, col, down, (uint32_t)g->cols, 0}; return xa_sorted(&q);
}
/* the rows of r (keys and results) in the order that s asks for: columns from 1, below 0 the largest first */
static int xy_resort(XCtx *c, const XVal *s, XaGrid *r) {
    XaGrid m, t; if (s->t == XV_NULL) return 0;
    if (xa_read(c, s, &m)) return -1;
    const uint32_t many = (uint32_t)(m.rows * m.cols); if (!many || many > 1000) return x_no(c, VU_E_DATA, "an order names columns of the result");
    uint32_t *col = (uint32_t *)xm_get(c->mem, many * sizeof *col); int *down = (int *)xm_get(c->mem, many * sizeof *down); if (!col || !down) return x_big(c);
    for (uint32_t k = 0; k < many; k++) { double f; if (xl_float(c, &m.v[k], &f)) return -1; if (!(fabs(f) >= 1 && fabs(f) <= (double)r->cols)) return x_no(c, VU_E_DATA, "an order names columns of the result"); col[k] = (uint32_t)fabs(f) - 1; down[k] = f < 0; }
    XOrd q = {c, r, col, down, many, 0}; uint64_t *at = xa_sorted(&q); if (!at || xa_pick(c, r, at, r->rows, &t)) return -1;
    *r = t; return 0;
}
static int xy_heads(XCtx *c, const XVal *a, XaGrid *g, XVal **head) {  /* 0 no names, 1 there are but they are not shown, 2 none, made up, 3 there are, shown */
    double f; if (xa_num(c, a, 0, &f)) return -1;
    const int how = (int)f; if (how < 0 || how > 3) return x_no(c, VU_E_DATA, "headers is 0, 1, 2 or 3");
    if (how == 1 || how == 3) { if (g->rows < 2) return x_no(c, VU_E_DATA, "there is no row below the names"); *head = g->v; g->v += g->cols; g->rows--; }
    return how;
}
static int xy_mask(XCtx *c, const XVal *a, int skip, uint64_t rows, uint8_t **keep) {
    XaGrid m; int yes; *keep = NULL; if (a->t == XV_NULL) return 0;
    if (xa_read(c, a, &m)) return -1;
    if (skip && m.rows == rows + 1) { m.v += m.cols; m.rows--; }
    if (m.rows != rows || m.cols != 1) return x_no(c, VU_E_DATA, "the conditions must be as many as the rows");
    if (!(*keep = (uint8_t *)xm_get(c->mem, rows + 1))) return x_big(c);
    for (uint64_t k = 0; k < rows; k++) { if (xa_yes(c, &m.v[k], &yes)) return -1; (*keep)[k] = (uint8_t)yes; }
    return 0;
}
static int xy_put(XLam *l, XVal *slot, const XaGrid *val, uint64_t col, const uint64_t *row, uint64_t n, const uint64_t *whole, uint64_t nw, XVal *o) {      /* the function over some rows of one column of the values */
    XCtx *c = l->c; if (!n) { *o = xv_null(); return 0; }
    return xy_some(c, val, col, row, n, &slot[0]) || (whole && (l->all != whole || l->nall != nw || l->col != col) && xy_some(c, val, col, whole, nw, &slot[1])) || ((void)(l->all = whole, l->nall = nw, l->col = col), 0) || xy_run(l, c->mem, o) || xy_cell(c, o) ? -1 : 0;
}
/* GROUPBY: the values are rows, values, headers, totals, order, filter. PIVOTBY: rows, columns, values, headers, row totals, row order, column totals, column order, filter, what a share is of */
static int xy_group(XLam *l, XVal *slot, const XVal *a, uint32_t n, XVal *o) {
    XCtx *c = l->c; XaGrid key, val, r; XVal *h1 = NULL, *h2 = NULL; uint8_t *keep; double depth; const XVal none = xv_null(), *arg[8]; uint64_t *end, ng, m = 0;
    for (uint32_t k = 0; k < 8; k++) arg[k] = k < n ? &a[k] : &none;
    if (xa_read(c, arg[0], &key) || xa_read(c, arg[1], &val)) return -1;
    const int head = xy_heads(c, arg[2], &key, &h1); if (head < 0 || xy_heads(c, arg[2], &val, &h2) < 0 || xa_num(c, arg[3], 1, &depth)) return -1;
    if (key.rows != val.rows) return x_no(c, VU_E_DATA, "the fields and the values must have as many rows");
    if (xy_mask(c, arg[5], head & 1, key.rows, &keep)) return -1;
    uint64_t *at = xy_sort(c, &key); if (!at) return -1;
    for (uint64_t k = 0; k < key.rows; k++) if (!keep || keep[at[k]]) at[m++] = at[k];
    if (!m) return x_no(c, VU_E_DATA, "no row fits the condition");
    if (xy_groups(c, &key, at, m, key.cols, &end, &ng)) return -1;
    const uint64_t w = key.cols + val.cols; XaGrid body; if (xa_room(c, &body, ng, w)) return -1;
    for (uint64_t k = 0; k < ng; k++) {
        const uint64_t from = k ? end[k - 1] : 0; memcpy(&body.v[k * w], &key.v[at[from] * key.cols], (size_t)key.cols * sizeof(XVal));
        for (uint64_t q = 0; q < val.cols; q++) if (xy_put(l, slot, &val, q, at + from, end[k] - from, at, m, &body.v[k * w + key.cols + q])) return -1;
    }
    if (xy_resort(c, arg[4], &body)) return -1;
    const int subs = fabs(depth) >= 2 && key.cols > 1, top = depth < 0; uint64_t at_ = 0;
    if (xa_room(c, &r, ng * (subs ? 2 : 1) + 2, w)) return -1;
    #define XE_TOTAL(text, rows_, many_, first) do { const XVal *const first_ = first; XVal *t_ = &r.v[at_++ * w]; for (uint64_t q_ = 0; q_ < key.cols; q_++) t_[q_] = xv_bytes(XV_TEXT, "", 0); t_[0] = first_ ? *first_ : xv_bytes(XV_TEXT, text, strlen(text)); for (uint64_t q_ = 0; q_ < val.cols; q_++) if (xy_put(l, slot, &val, q_, rows_, many_, at, m, &t_[key.cols + q_])) return -1; } while (0)
    if (head >= 2) { for (uint64_t q = 0; q < w; q++) { if (head == 3) { r.v[q] = q < key.cols ? h1[q] : h2[q - key.cols]; continue; } char t[40]; snprintf(t, sizeof t, q < key.cols ? "Row Field %llu" : "Value %llu", (unsigned long long)(q < key.cols ? q : q - key.cols) + 1); if (xv_copy(c, XV_TEXT, t, strlen(t), &r.v[q])) return -1; } at_ = 1; }
    if (depth != 0 && top) XE_TOTAL(subs ? "Grand Total" : "Total", at, m, (const XVal *)NULL);
    for (uint64_t k = 0, j; k < ng; k = j) {                         /* the groups that share the first key stand together, unless the order says otherwise */
        for (j = k + 1; subs && j < ng && !xa_order(c, &body.v[j * w], &body.v[k * w], 0); j++) {}
        uint64_t *part = NULL, np = 0; if (subs) { if (!(part = (uint64_t *)xm_get(c->mem, m * 8))) return x_big(c); for (uint64_t i = 0; i < m; i++) if (!xa_order(c, &key.v[at[i] * key.cols], &body.v[k * w], 0)) part[np++] = at[i]; }
        if (subs && top) XE_TOTAL("", part, np, &body.v[k * w]);
        for (uint64_t i = k; i < j; i++) memcpy(&r.v[at_++ * w], &body.v[i * w], (size_t)w * sizeof(XVal));
        if (subs && !top) XE_TOTAL("", part, np, &body.v[k * w]);
    }
    if (depth != 0 && !top) XE_TOTAL(subs ? "Grand Total" : "Total", at, m, (const XVal *)NULL);
    #undef XE_TOTAL
    r.rows = at_; return xa_give(c, &r, o);
}
static int xy_pivot(XLam *l, XVal *slot, const XVal *a, uint32_t n, XVal *o) {
    XCtx *c = l->c; XaGrid rk, ck, val, r, cb, body; XVal *h[3] = {NULL, NULL, NULL}; uint8_t *keep; double rt, ct, rel; const XVal none = xv_null(), *arg[10]; uint64_t *re, *ce, nr, nc, mr = 0, mc = 0;
    for (uint32_t k = 0; k < 10; k++) arg[k] = k < n ? &a[k] : &none;
    if (xa_read(c, arg[0], &rk) || xa_read(c, arg[1], &ck) || xa_read(c, arg[2], &val)) return -1;
    const int head = xy_heads(c, arg[3], &rk, &h[0]); if (head < 0 || xy_heads(c, arg[3], &ck, &h[1]) < 0 || xy_heads(c, arg[3], &val, &h[2]) < 0 || xa_num(c, arg[4], 1, &rt) || xa_num(c, arg[6], 1, &ct) || xa_num(c, arg[9], 0, &rel)) return -1;
    if (rk.rows != val.rows || ck.rows != val.rows) return x_no(c, VU_E_DATA, "the fields and the values must have as many rows");
    if (fabs(rt) > 1 || fabs(ct) > 1) return x_no(c, VU_E_DATA, "PIVOTBY makes totals of everything, no subtotals: -1, 0 or 1");
    if (xy_mask(c, arg[8], head & 1, rk.rows, &keep)) return -1;
    uint64_t *ra = xy_sort(c, &rk), *ca = ra ? xy_sort(c, &ck) : NULL; if (!ca) return -1;
    for (uint64_t k = 0; k < rk.rows; k++) { if (!keep || keep[ra[k]]) ra[mr++] = ra[k]; if (!keep || keep[ca[k]]) ca[mc++] = ca[k]; }
    if (!mr) return x_no(c, VU_E_DATA, "no row fits the condition");
    if (xy_groups(c, &rk, ra, mr, rk.cols, &re, &nr) || xy_groups(c, &ck, ca, mc, ck.cols, &ce, &nc)) return -1;
    uint64_t *cg = (uint64_t *)xm_get(c->mem, (rk.rows + 1) * 8), *some = (uint64_t *)xm_get(c->mem, (mr + 1) * 8), *order = (uint64_t *)xm_get(c->mem, (nc + 1) * 8); if (!cg || !some || !order) return x_big(c);
    for (uint64_t k = 0; k < nc; k++) { order[k] = k; for (uint64_t i = k ? ce[k - 1] : 0; i < ce[k]; i++) cg[ca[i]] = k; }
    if (arg[7]->t != XV_NULL) {                                       /* the columns in another order: by their keys, or by their totals */
        if (xa_room(c, &cb, nc, ck.cols + val.cols + 1)) return -1;
        for (uint64_t k = 0; k < nc; k++) { const uint64_t from = k ? ce[k - 1] : 0; memcpy(&cb.v[k * cb.cols], &ck.v[ca[from] * ck.cols], (size_t)ck.cols * sizeof(XVal)); for (uint64_t q = 0; q < val.cols; q++) if (xy_put(l, slot, &val, q, ca + from, ce[k] - from, ca, mc, &cb.v[k * cb.cols + ck.cols + q])) return -1; cb.v[(k + 1) * cb.cols - 1] = xv_int((int64_t)k); }
        if (xy_resort(c, arg[7], &cb)) return -1;
        for (uint64_t k = 0; k < nc; k++) order[k] = (uint64_t)cb.v[(k + 1) * cb.cols - 1].v.i;
    }
    /* the results: a line for every group of rows and one for their total, a place for every group of columns and one for the total */
    const uint64_t vc = val.cols, wide = rk.cols + (nc + 1) * vc; if (xa_room(c, &body, nr, wide)) return -1;
    XVal *total = (XVal *)xm_get(c->mem, (nc + 1) * vc * sizeof(XVal)); if (!total) return x_big(c);
    for (uint64_t i = 0; i <= nr; i++) {
        const uint64_t from = i == nr || !i ? 0 : re[i - 1], to = i == nr ? mr : re[i]; if (i < nr) memcpy(&body.v[i * wide], &rk.v[ra[from] * rk.cols], (size_t)rk.cols * sizeof(XVal));
        for (uint64_t k = 0; k <= nc; k++) {
            uint64_t many = 0; for (uint64_t z = from; z < to; z++) if (k == nc || cg[ra[z]] == order[k]) some[many++] = ra[z];
            const uint64_t *whole = ra; uint64_t nw = mr; if (rel == 1) { whole = ra + from; nw = to - from; } else if (rel == 0 && k < nc) { whole = ca + (order[k] ? ce[order[k] - 1] : 0); nw = ce[order[k]] - (order[k] ? ce[order[k] - 1] : 0); }
            for (uint64_t q = 0; q < vc; q++) if (xy_put(l, slot, &val, q, some, many, whole, nw, i < nr ? &body.v[i * wide + rk.cols + k * vc + q] : &total[k * vc + q])) return -1;
        }
    }
    if (xy_resort(c, arg[5], &body)) return -1;
    const int names = head >= 2; const uint64_t tops = ck.cols + (uint64_t)names, w = rk.cols + (nc + (ct != 0)) * vc, first = rk.cols + (ct < 0 ? vc : 0); if (xa_room(c, &r, tops + nr + (rt != 0), w)) return -1;
    for (uint64_t k = 0; k < tops * w; k++) r.v[k] = xv_bytes(XV_TEXT, "", 0);
    for (uint64_t k = 0; k < nc; k++) for (uint64_t q = 0; q < vc; q++) for (uint64_t z = 0; z < ck.cols; z++) r.v[z * w + first + k * vc + q] = ck.v[ca[order[k] ? ce[order[k] - 1] : 0] * ck.cols + z];
    const uint64_t last = ct < 0 ? rk.cols : rk.cols + nc * vc; if (ct != 0) for (uint64_t q = 0; q < vc; q++) r.v[last + q] = xv_bytes(XV_TEXT, "Total", 5);
    if (names) for (uint64_t q = 0; q < w; q++) { XVal *t = &r.v[ck.cols * w + q]; if (head == 3) { *t = q < rk.cols ? h[0][q] : h[2][(q - rk.cols) % vc]; continue; } char s[40]; snprintf(s, sizeof s, q < rk.cols ? "Row Field %llu" : "Value %llu", (unsigned long long)(q < rk.cols ? q : (q - rk.cols) % vc) + 1); if (xv_copy(c, XV_TEXT, s, strlen(s), t)) return -1; }
    for (uint64_t i = 0; i < nr + (rt != 0); i++) {
        const int sum = rt < 0 ? !i : i == nr; XVal *t = &r.v[(tops + i) * w]; const XVal *from = sum ? NULL : &body.v[(rt < 0 ? i - 1 : i) * wide];
        for (uint64_t q = 0; q < rk.cols; q++) t[q] = from ? from[q] : q ? xv_bytes(XV_TEXT, "", 0) : xv_bytes(XV_TEXT, "Total", 5);
        const XVal *v = from ? from + rk.cols : total; memcpy(&t[first], v, (size_t)(nc * vc) * sizeof(XVal)); if (ct != 0) memcpy(&t[last], v + nc * vc, (size_t)vc * sizeof(XVal));
    }
    return xa_give(c, &r, o);
}
static int xy_lambda(XCtx *c, const XE *e, XVal *o) {
    int64_t k[3]; if (e->n < 4) return x_no(c, VU_E_ARG, "a LAMBDA without a body");
    for (int i = 0; i < 3; i++) { XVal t; if (x_eval(c, e->a[i], &t)) return -1; k[i] = t.t == XV_INT ? t.v.i : -1; }
    const int how = (int)k[0]; const uint32_t n = e->n - 4; if (k[1] < 0 || k[1] + (n > 2 ? n : 2) > XA_SLOTS) return x_no(c, VU_E_LIMIT, "too many names in a LAMBDA");
    XVal *a = (XVal *)xm_get(c->mem, (n + 1) * sizeof *a), *was = c->lam; if (!a) return x_big(c);
    for (uint32_t i = 0; i < n; i++) if (x_eval(c, e->a[i + 4], &a[i])) { if (how != XE_LET || !xl_fails(c)) return -1; a[i] = xa_error(0); }      /* LET: a name that is not used may fail */
    if (!was) { if (!(c->lam = (XVal *)xm_get(c->mem, XA_SLOTS * sizeof *a))) { c->lam = was; return x_big(c); } for (int i = 0; i < XA_SLOTS; i++) c->lam[i] = xv_null(); }
    XVal *slot = c->lam + k[1]; int rc = 0;
    if (how == XE_LET) { for (uint32_t i = 0; i < n; i++) slot[i] = a[i]; rc = x_eval(c, e->a[3], o); c->lam = was; return rc; }
    XLam l; memset(&l, 0, sizeof l); l.c = c; l.body = e->a[3]; l.mem.max = c->mem->max;
    XaGrid g, r;
    if (how == XE_MAP) {                                              /* as many rows and columns as the largest list has */
        XaGrid *q = (XaGrid *)xm_get(c->mem, (n + 1) * sizeof *q); uint64_t rows = 0, cols = 0; rc = q ? 0 : x_big(c);
        for (uint32_t i = 0; i < n && !rc; i++) if (!(rc = xa_read(c, &a[i], &q[i]))) { if (q[i].rows > rows) rows = q[i].rows; if (q[i].cols > cols) cols = q[i].cols; if (!q[i].rows) rc = x_no(c, VU_E_DATA, "the list is empty"); }
        if (!rc) rc = xa_room(c, &r, rows, cols);
        for (uint64_t i = 0; i < rows && !rc; i++) for (uint64_t z = 0; z < cols && !rc; z++) { for (uint32_t x = 0; x < n; x++) slot[x] = xa_at(&q[x], i, z); rc = xy_run(&l, c->mem, &r.v[i * cols + z]) || xy_cell(c, &r.v[i * cols + z]); }
        if (!rc) rc = xa_give(c, &r, o);
    } else if (how == XE_REDUCE || how == XE_SCAN) {                  /* the options: 1: it starts with the first value */
        XVal sum = a[0]; rc = n < 2 ? x_no(c, VU_E_ARG, "a list is missing") : xa_read(c, &a[1], &g);
        if (!rc && how == XE_REDUCE) rc = xy_fold(&l, slot, sum, &g, k[2] != 0, o);
        else if (!rc && !(rc = xa_room(c, &r, g.rows, g.cols))) {
            uint64_t i = 0; if (k[2] && g.rows) { r.v[0] = sum = g.v[0]; i = 1; }
            for (; i < g.rows * g.cols && !rc; i++) { slot[0] = sum; slot[1] = g.v[i]; rc = xy_run(&l, c->mem, &sum) || xy_cell(c, &sum); r.v[i] = sum; }
            if (!rc) rc = xa_give(c, &r, o);
        }
    } else if (how == XE_ROW || how == XE_COL) {
        const int col = how == XE_COL; rc = xa_read(c, &a[0], &g); const uint64_t many = rc ? 0 : col ? g.cols : g.rows; if (!rc) rc = xa_room(c, &r, col ? 1 : many, col ? many : 1);
        for (uint64_t i = 0; i < many && !rc; i++) rc = xy_line(c, &g, i, col, &slot[0]) || xy_run(&l, c->mem, &r.v[i]) || xy_cell(c, &r.v[i]);
        if (!rc) rc = xa_give(c, &r, o);
    } else if (how == XE_MAKE) {
        double f, h; rc = xa_num(c, &a[0], 1, &f) || xa_num(c, n > 1 ? &a[1] : NULL, 1, &h) ? -1 : !(f >= 1 && f <= XA_MOST) || !(h >= 1 && h <= XA_MOST) ? x_no(c, VU_E_DATA, "a list has at least one row and one column") : xa_room(c, &r, (uint64_t)f, (uint64_t)h);
        for (uint64_t i = 0; !rc && i < r.rows; i++) for (uint64_t z = 0; z < r.cols && !rc; z++) { slot[0] = xv_int((int64_t)i + 1); slot[1] = xv_int((int64_t)z + 1); rc = xy_run(&l, c->mem, &r.v[i * r.cols + z]) || xy_cell(c, &r.v[i * r.cols + z]); }
        if (!rc) rc = xa_give(c, &r, o);
    } else rc = how == XE_GROUP ? xy_group(&l, slot, a, n, o) : xy_pivot(&l, slot, a, n, o);
    xm_free(&l.mem); c->lam = was; return rc ? -1 : 0;
}
#define X_LIST_FNS \
    {"xl_flat", 1, 1, 1, XA_FLAT, xa_fn}, {"xl_lines", 1, 1, 1, XA_LINES, xa_fn}, {"xl_show", 1, 1, 1, XA_SHOW, xa_fn}, {"xl_item", 2, 2, 1, XA_ITEM, xa_fn}, {"xl_filter", 2, 3, 1, XA_FILTER, xa_fn}, {"xl_sort", 1, 4, 1, XA_SORT, xa_fn}, {"xl_sortby", 2, 255, 1, XA_SORTBY, xa_fn}, {"xl_unique", 1, 3, 1, XA_UNIQUE, xa_fn}, \
    {"xl_take", 1, 3, 1, XA_TAKE, xa_fn}, {"xl_drop", 1, 3, 1, XA_DROP, xa_fn}, {"xl_chooserows", 2, 255, 1, XA_ROWS, xa_fn}, {"xl_choosecols", 2, 255, 1, XA_COLS, xa_fn}, {"xl_tocol", 1, 3, 1, XA_TOCOL, xa_fn}, {"xl_torow", 1, 3, 1, XA_TOROW, xa_fn}, {"xl_wraprows", 2, 3, 1, XA_WRAPROWS, xa_fn}, {"xl_wrapcols", 2, 3, 1, XA_WRAPCOLS, xa_fn}, \
    {"xl_vstack", 1, 255, 1, XA_VSTACK, xa_fn}, {"xl_hstack", 1, 255, 1, XA_HSTACK, xa_fn}, {"xl_expand", 1, 4, 1, XA_EXPAND, xa_fn}, {"xl_randarray", 0, 5, 1, XA_RANDOM, xa_fn}, {"xl_trimrange", 1, 3, 1, XA_TRIM, xa_fn}, {"xl_arraytotext", 1, 2, 1, XA_TEXT, xa_fn}, {"xl_textsplit", 2, 6, 1, XA_SPLIT, xa_fn}, \
    {"xl_frequency", 2, 2, 1, XA_FREQ, xa_fn}, {"xl_modes", 1, 1, 1, XA_MODES, xa_fn}, {"xl_sequence", 1, 4, 1, XA_SEQ, xa_fn}, {"xl_turn", 1, 1, 1, XA_TURN, xa_fn}, {"xl_index", 1, 3, 1, XA_INDEX, xa_fn}, {"xl_xmatch", 2, 4, 1, XA_MATCH, xa_fn}, {"xl_nrows", 1, 1, 1, XA_NROWS, xa_fn}, {"xl_ncols", 1, 1, 1, XA_NCOLS, xa_fn}, \
    {"xl_arg", 1, 1, 1, 0, xy_arg}, {"xl_each", 4, 255, 1, 0, xy_each},
#endif
