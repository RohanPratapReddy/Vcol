/* shapes.c: between tables and values of one piece. exec.c includes it. From rows: a graph from edges, a tree from nodes with their parents, a matrix from its numbers. Into rows: a list with one list
 * per row, which FROM graph_nodes(x) and the others there turn into a table (db/sql/query.c). */
#ifndef VCOL_DB_H
typedef int vdb_shapes_part_of_vcol_c;
#else

/* an object as fields behind others; what stands in skip is left out */
static void xs_fields(const WJDoc *d, int64_t x, const char *const *skip, WJBuf *b) {
    if (x < 0 || d->node[x].t != WJ_OBJ) return;
    uint64_t q = (uint64_t)x + 1;
    for (uint32_t k = 0; k < xj_count(&d->node[x]); k++) {
        const uint64_t v = wj_next(d, q); int out = 0; for (const char *const *z = skip; z && *z; z++) out |= xn_is(d, (int64_t)q, *z);
        if (!out) { if (b->n && b->p[b->n - 1] != '{') vu_s(b, ","); wj_dump(d, q, 0, b); vu_s(b, ":"); wj_dump(d, v, 0, b); }
        q = wj_next(d, v);
    }
}
/* the parts of a row: [a, b, {fields}] or {"source": a, "target": b, fields}. Not there: -1 */
static int xs_row(const WJDoc *d, uint64_t x, const char *const *name, uint32_t n, int64_t *at) {
    for (uint32_t k = 0; k <= n; k++) at[k] = -1;
    if (d->node[x].t == WJ_OBJ) { for (uint32_t k = 0; k < n; k++) at[k] = xn_in(d, (int64_t)x, name[k]); at[n] = (int64_t)x; return 0; }
    if (d->node[x].t != WJ_ARR || d->node[x].n < n || d->node[x].n > n + 1) return -1;
    uint64_t q = x + 1; for (uint32_t k = 0; k < d->node[x].n; k++, q = wj_next(d, q)) at[k] = (int64_t)q;
    return 0;
}
static int xs_plain(const WJDoc *d, int64_t x) { return x >= 0 && (d->node[x].t == WJ_STR || d->node[x].t == WJ_INT || d->node[x].t == WJ_BIG); }
/* one more node; its first mention gives it its place. 0: it was there */
static int xs_node(W5Map *m, const WJDoc *d, int64_t id, WJBuf *key) { int new = 0; xn_key(d, id, key); w5map_put(m, key->p, key->n, &new); return new; }
/* graph_from_edges(edges [, nodes [, directed]]) */
static int xs_graph(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    static const char *const ends[] = {"source", "target"}, *const skip[] = {"source", "target", NULL}, *const own[] = {"id", NULL}; (void)how;
    WJDoc d, e; int64_t x, y = -1, at[3]; WJBuf N = {0}, E = {0}, key = {0}; W5Map m; int rc = -1, open = 0, dir = 1; XVal t;
    if (a[0].t == XV_NULL) { *o = xv_null(); return 0; }
    if (n > 2 && a[2].t != XV_NULL) { if (x_cast(c, &a[2], XV_BOOL, 0, &t)) return -1; dir = t.v.i != 0; }
    if (xj_open(c, &a[0], &d, &x)) return -1;
    w5map_init(&m); vu_s(&N, "{\"nodes\":["); vu_s(&E, "],\"edges\":[");
    if (n > 1 && a[1].t != XV_NULL) {                                  /* those with fields, and those without edges */
        if (xj_open(c, &a[1], &e, &y)) goto out;
        open = 1; if (e.node[y].t != WJ_ARR) { x_no(c, VU_E_DATA, "a list of nodes was expected"); goto out; }
        uint64_t q = (uint64_t)y + 1;
        for (uint32_t k = 0; k < e.node[y].n; k++, q = wj_next(&e, q)) {
            const int w = e.node[q].t; int64_t id = w == WJ_OBJ ? xn_in(&e, (int64_t)q, "id") : w == WJ_ARR && e.node[q].n ? (int64_t)q + 1 : (int64_t)q, more = w == WJ_OBJ ? (int64_t)q : w == WJ_ARR && e.node[q].n > 1 ? (int64_t)wj_next(&e, q + 1) : -1;
            if (!xs_plain(&e, id)) { x_no(c, VU_E_DATA, "node %u has no id", k + 1); goto out; }
            if (!xs_node(&m, &e, id, &key)) { x_no(c, VU_E_DATA, "two nodes have the id '%.60s'", (const char *)key.p); goto out; }
            WJBuf f = {0}; vu_s(&f, "{"); xs_fields(&e, more, own, &f); vu_s(&N, m.n > 1 ? ",{\"id\":" : "{\"id\":"); wj_dump(&e, (uint64_t)id, 0, &N); if (f.n > 1) { vu_s(&N, ","); wjb_put(&N, f.p + 1, f.n - 1); } vu_s(&N, "}"); free(f.p);
        }
    }
    if (d.node[x].t != WJ_ARR) { x_no(c, VU_E_DATA, "a list of edges was expected"); goto out; }
    uint64_t q = (uint64_t)x + 1; uint64_t edges = 0;
    for (uint32_t k = 0; k < d.node[x].n; k++, q = wj_next(&d, q)) {
        if (d.node[q].t == WJ_NULL) continue;
        if (xs_row(&d, q, ends, 2, at)) { x_no(c, VU_E_DATA, "edge %u: a source and a target were expected", k + 1); goto out; }
        if ((at[0] >= 0 && d.node[at[0]].t == WJ_NULL) || (at[1] >= 0 && d.node[at[1]].t == WJ_NULL)) continue;      /* a row of an outer join */
        if (!xs_plain(&d, at[0]) || !xs_plain(&d, at[1])) { x_no(c, VU_E_DATA, "edge %u: a source and a target were expected", k + 1); goto out; }
        for (int z = 0; z < 2; z++) if (xs_node(&m, &d, at[z], &key)) { vu_s(&N, m.n > 1 ? ",{\"id\":" : "{\"id\":"); wj_dump(&d, (uint64_t)at[z], 0, &N); vu_s(&N, "}"); }
        vu_s(&E, edges++ ? ",{\"source\":" : "{\"source\":"); wj_dump(&d, (uint64_t)at[0], 0, &E); vu_s(&E, ",\"target\":"); wj_dump(&d, (uint64_t)at[1], 0, &E); xs_fields(&d, at[2], skip, &E); vu_s(&E, "}");
    }
    wjb_put(&N, E.p, E.n); vu_s(&N, dir ? "],\"directed\":true}" : "],\"directed\":false}");
    rc = xv_buf(c, XV_JSON, &N, o);
out:
    if (open) wj_free(&e);
    wj_free(&d); w5map_free(&m); free(N.p); free(E.p); free(key.p);
    return rc;
}
/* tree_from_nodes(rows): [id, parent [, fields]] or {"id", "parent", ..}; parent null: a root */
static int xs_tree(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    static const char *const names[] = {"id", "parent"}, *const skip[] = {"id", "parent", "children", NULL}; (void)n; (void)how;
    WJDoc d; int64_t x, at[3], *id = NULL, *more = NULL; WJBuf b = {0}, key = {0}, *f = NULL; W5Map m; int rc = -1; uint32_t cnt = 0, roots = 0, *up = NULL, *first = NULL, *next = NULL, *last = NULL;
    if (xj_open(c, &a[0], &d, &x)) return -1;
    w5map_init(&m); if (d.node[x].t != WJ_ARR) { x_no(c, VU_E_DATA, "a list of nodes was expected"); goto out; }
    cnt = (uint32_t)d.node[x].n; const uint64_t z = (uint64_t)cnt * 4 + 4;
    if (!(id = (int64_t *)xm_get(c->mem, 2 * z)) || !(more = (int64_t *)xm_get(c->mem, 2 * z)) || !(up = (uint32_t *)xm_get(c->mem, z)) || !(first = (uint32_t *)xm_get(c->mem, z + 4)) || !(next = (uint32_t *)xm_get(c->mem, z)) || !(last = (uint32_t *)xm_get(c->mem, z + 4))) { x_big(c); goto out; }
    uint64_t q = (uint64_t)x + 1; memset(first, 0xFF, z + 4); memset(last, 0xFF, z + 4); memset(next, 0xFF, z);
    int64_t *par = (int64_t *)xm_get(c->mem, 2 * z); if (!par) { x_big(c); goto out; }
    for (uint32_t k = 0; k < cnt; k++, q = wj_next(&d, q)) {
        if (xs_row(&d, q, names, 2, at) || !xs_plain(&d, at[0])) { x_no(c, VU_E_DATA, "node %u: an id and a parent were expected", k + 1); goto out; }
        if (!xs_node(&m, &d, at[0], &key)) { x_no(c, VU_E_DATA, "two nodes have the id '%.60s'", (const char *)key.p); goto out; }
        id[k] = at[0]; more[k] = at[2]; par[k] = at[1] >= 0 && d.node[at[1]].t != WJ_NULL ? at[1] : -1;
    }
    for (uint32_t k = 0; k < cnt; k++) {
        up[k] = cnt;                                                   /* cnt: above the roots */
        if (par[k] >= 0) { xn_key(&d, par[k], &key); const int64_t p = w5map_get(&m, key.p, key.n); if (p < 0) { x_no(c, VU_E_DATA, "there is no node '%.60s', which is the parent of another", (const char *)key.p); goto out; } up[k] = (uint32_t)p; } else roots++;
        if (last[up[k]] == XN_NO) first[up[k]] = k; else next[last[up[k]]] = k;
        last[up[k]] = k;
    }
    if (!cnt) { *o = xv_null(); rc = 0; goto out; }
    if (!roots) { x_no(c, VU_E_DATA, "no node is a root: the parent of a root is null"); goto out; }
    uint32_t k = first[cnt], seen = 0; if (roots > 1) vu_s(&b, "[");
    for (;;) {                                                       /* depth first */
        seen++; vu_s(&b, "{\"id\":"); wj_dump(&d, (uint64_t)id[k], 0, &b); xs_fields(&d, more[k], skip, &b);
        if (first[k] != XN_NO) { vu_s(&b, ",\"children\":["); k = first[k]; continue; }
        vu_s(&b, "}");
        while (k != cnt && next[k] == XN_NO) { k = up[k]; if (k != cnt) vu_s(&b, "]}"); }
        if (k == cnt) break;
        vu_s(&b, ","); k = next[k];
    }
    if (roots > 1) vu_s(&b, "]");
    if (seen != cnt) { x_no(c, VU_E_DATA, "some nodes are their own ancestors"); goto out; }
    rc = xv_buf(c, XV_JSON, &b, o);
out:
    wj_free(&d); w5map_free(&m); free(b.p); free(key.p); free(f);
    return rc;
}
/* matrix_from_elements([[row, column, value], ..]), counted from 0; what is not there is 0. With two numbers in a row: a vector */
static int xs_matrix(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    WJDoc d; int64_t x, at[8]; int rc = -1; uint32_t nd = 0; XTen t; uint8_t *had = NULL; (void)n; (void)how; memset(&t, 0, sizeof t);
    if (xj_open(c, &a[0], &d, &x)) return -1;
    if (d.node[x].t != WJ_ARR) { x_no(c, VU_E_DATA, "a list of [row, column, value] was expected"); goto out; }
    if (!d.node[x].n) { *o = xv_null(); rc = 0; goto out; }
    for (int pass = 0; pass < 2; pass++) {
        uint64_t q = (uint64_t)x + 1;
        for (uint32_t k = 0; k < d.node[x].n; k++, q = wj_next(&d, q)) {
            const uint32_t w = d.node[q].t == WJ_ARR ? (uint32_t)d.node[q].n : 0; uint64_t y = q + 1, place = 0; XVal v;
            if (w < 2 || w > 3 || (nd && w != nd + 1)) { x_no(c, VU_E_DATA, "element %u: [row, column, value] was expected", k + 1); goto out; }
            nd = w - 1; for (uint32_t z = 0; z < w; z++, y = wj_next(&d, y)) at[z] = (int64_t)y;
            for (uint32_t z = 0; z < nd; z++) {
                const WJNode *i = &d.node[at[z]]; if (i->t != WJ_INT || i->v.i < 0 || i->v.i > 100000000) { x_no(c, VU_E_DATA, "element %u: rows and columns are whole numbers from 0", k + 1); goto out; }
                if (!pass) { if (i->v.i >= t.shape[z]) t.shape[z] = (uint32_t)i->v.i + 1; } else place = place * t.shape[z] + (uint64_t)i->v.i;
            }
            if (!pass) continue;
            xj_val(&d, at[nd], &v); XVal g; if (v.t == XV_NULL) continue;
            if (x_cast(c, &v, XV_FLOAT, 0, &g)) goto out;
            if (had[place]) { x_no(c, VU_E_DATA, "element %u: this place has a value already", k + 1); goto out; }
            had[place] = 1; t.v[place] = g.v.f;
        }
        if (!pass) {
            t.nd = nd; t.n = nd == 2 ? (uint64_t)t.shape[0] * t.shape[1] : t.shape[0];
            if (t.n > 1u << 27) { x_no(c, VU_E_LIMIT, "the matrix is too large"); goto out; }
            if (!(t.v = (double *)xm_get(c->mem, t.n * 8 + 8)) || !(had = (uint8_t *)xm_get(c->mem, t.n + 1))) { x_big(c); goto out; }
            memset(t.v, 0, (size_t)t.n * 8); memset(had, 0, (size_t)t.n);
        }
    }
    rc = xq_out(c, &t, o);
out:
    wj_free(&d);
    return rc;
}
static int xs_same(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) { (void)c; (void)n; (void)how; *o = a[0]; return 0; }
/* ---- into rows. o: [[..], ..] */
enum { XS_GNODES = 1, XS_GEDGES, XS_TNODES, XS_STATES, XS_TRANS, XS_CELLS, XS_VALUES };
static void xs_id(const XnNet *g, uint32_t k, WJBuf *b) { if (g->ids) wj_dump(&g->d, (uint64_t)xn_in(&g->d, (int64_t)g->at[k], "id"), 0, b); else xn_int(b, k); }
static void xs_rest(const WJDoc *d, uint64_t x, const char *const *skip, WJBuf *b) { vu_s(b, "{"); xs_fields(d, (int64_t)x, skip, b); vu_s(b, "}"); }
static int xs_rows(XCtx *c, const XVal *a, int how, WJBuf *b) {
    static const char *const node[] = {"id", "children", NULL}, *const edge[] = {"source", "target", NULL}, *const move[] = {"source", "target", "event", "from", "to", NULL};
    vu_s(b, "[");
    if (how == XS_GNODES || how == XS_GEDGES || how == XS_TNODES) {
        XnNet g; if (how == XS_TNODES ? xn_tree(c, a, &g) : xn_graph(c, a, NULL, &g)) return -1;
        if (how == XS_GEDGES) {
            const int64_t E = xn_in(&g.d, g.x, "edges"); uint64_t q = (uint64_t)E + 1;
            for (uint32_t k = 0; k < g.d.node[E].n; k++, q = wj_next(&g.d, q)) {
                vu_s(b, k ? ",[" : "["); for (int z = 0; z < 2; z++) { const int64_t y = xn_in(&g.d, (int64_t)q, edge[z]); if (y >= 0) wj_dump(&g.d, (uint64_t)y, 0, b); else vu_s(b, "null"); vu_s(b, ","); }
                xs_rest(&g.d, q, edge, b); vu_s(b, "]");
            }
        } else for (uint32_t k = 0; k < g.n; k++) {
            vu_s(b, k ? ",[" : "["); xs_id(&g, k, b); vu_s(b, ",");
            if (how == XS_TNODES) { if (g.up[k] == XN_NO) vu_s(b, "null"); else xs_id(&g, g.up[k], b); vu_f(b, ",%u,", g.deep[k]); }
            xs_rest(&g.d, g.at[k], node, b); vu_s(b, "]");
        }
        xn_free(&g);
    } else if (how == XS_STATES || how == XS_TRANS) {
        WJDoc d; int64_t x; if (xj_open(c, a, &d, &x)) return -1;
        const int64_t l = xn_in(&d, x, how == XS_STATES ? "states" : "transitions"); uint64_t q = (uint64_t)l + 1;
        if (how == XS_STATES && l < 0) { wj_free(&d); return x_no(c, VU_E_DATA, "a machine was expected: {\"states\": [..], \"transitions\": [..]}"); }
        for (uint32_t k = 0; l >= 0 && d.node[l].t == WJ_ARR && k < d.node[l].n; k++, q = wj_next(&d, q)) {
            vu_s(b, k ? ",[" : "[");
            if (how == XS_STATES) { const int64_t y = xn_in(&d, (int64_t)q, "id"); if (y >= 0) wj_dump(&d, (uint64_t)y, 0, b); else xn_int(b, k); vu_s(b, ","); xs_rest(&d, q, node, b); }
            else { static const char *const w[] = {"source", "event", "target"}; for (int z = 0; z < 3; z++) { const int64_t y = xn_in(&d, (int64_t)q, w[z]); if (y >= 0) wj_dump(&d, (uint64_t)y, 0, b); else vu_s(b, "null"); vu_s(b, ","); } xs_rest(&d, q, move, b); }
            vu_s(b, "]");
        }
        wj_free(&d);
    } else {                                                          /* the numbers of a matrix or tensor with their places */
        XTen t; if (xq_real(c, a, &t)) return -1;
        if (how == XS_CELLS && t.nd != 2) return x_no(c, VU_E_DATA, "a matrix was expected, not a list with %u dimensions", t.nd);
        for (uint64_t k = 0; k < t.n; k++) {
            uint64_t at[XQ_DIMS], r = k; for (uint32_t z = t.nd; z-- > 0;) { at[z] = r % t.shape[z]; r /= t.shape[z]; }
            vu_s(b, k ? ",[" : "["); if (how == XS_VALUES) vu_s(b, "["); for (uint32_t z = 0; z < t.nd; z++) vu_f(b, "%s%llu", z ? "," : "", (unsigned long long)at[z]); if (how == XS_VALUES) vu_s(b, "]");
            vu_s(b, ","); if (!isfinite(t.v[k])) vu_s(b, "null"); else if (t.v[k] == nearbyint(t.v[k]) && fabs(t.v[k]) < 1e15) vu_f(b, "%lld", (long long)t.v[k]); else vu_f(b, "%.17g", t.v[k]);
            vu_s(b, "]");
        }
    }
    vu_s(b, "]");
    return 0;
}
static int fl_read(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o);      /* db/code/files.c */
#define X_SHAPE_FNS {"archive_read", 2, 2, 0, 0, fl_read}, {"archive_text", 2, 2, 0, 1, fl_read}, {"graph_from_edges", 1, 3, 1, 0, xs_graph}, {"tree_from_nodes", 1, 1, 0, 0, xs_tree}, {"matrix_from_elements", 1, 1, 0, 0, xs_matrix},
#endif
