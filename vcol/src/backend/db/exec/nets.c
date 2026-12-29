/* nets.c: functions for graphs, trees, state machines, records, enumerations and fractions. exec.c includes it. They work on the JSON in which such columns are read:
 *   graph    {"nodes": [{"id": .., fields}], "edges": [{"source": .., "target": .., fields}], "directed": true}; without ids a node is its number from 0; edges with "members" join all of these
 *   tree     {"id": .., fields, "children": [..]}, or a list of such roots; without ids a node is its number from the root, depth first
 *   machine  {"states": [..], "transitions": [..], "events": [..], "unfit": .., ..} (SPEC 19.18)
 * Nodes come out as their ids. A node is named by its id, as a number or as a text. */
#ifndef VCOL_DB_H
typedef int vdb_nets_part_of_vcol_c;
#else

#define XN_NO UINT32_MAX
typedef struct {
    WJDoc d; int64_t x; int open, mapped, ids, directed; W5Map by;   /* by: the text of an id -> its node */
    uint32_t n; uint64_t *at;                                        /* where node k stands in the document */
    uint64_t m; uint32_t *from, *to; uint64_t *edge; uint8_t *both; double *w;      /* arcs: an edge without direction is there once, both says so */
    uint64_t *start, *arc;                                           /* arcs that leave node k: arc[start[k] .. start[k + 1]); 2 a, or 2 a + 1 for arc a the other way round */
    uint64_t *istart, *iarc;                                         /* that arrive */
    uint32_t *up, *deep, *last;                                      /* trees: the parent (XN_NO: a root), the depth, one behind the last node of the subtree */
} XnNet;
static void xn_free(XnNet *g) { if (g->open) wj_free(&g->d); if (g->mapped) w5map_free(&g->by); }
static int64_t xn_in(const WJDoc *d, int64_t x, const char *name) { const XStep s = {name, (uint32_t)strlen(name), 0, 0}; return x < 0 ? -1 : xj_step(d, x, &s); }
static int xn_is(const WJDoc *d, int64_t v, const char *w) { return v >= 0 && d->node[v].t == WJ_STR && d->node[v].v.s.b == strlen(w) && !memcmp(d->text + d->node[v].v.s.a, w, strlen(w)); }
static void xn_int(WJBuf *b, uint32_t v) { char t[16]; wjb_put(b, t, (uint64_t)snprintf(t, sizeof t, "%u", v)); }
/* the text of an id: the same for 5 and "5" */
static void xn_key(const WJDoc *d, int64_t v, WJBuf *b) { b->n = 0; if (d->node[v].t == WJ_STR) wjb_put(b, d->text + d->node[v].v.s.a, d->node[v].v.s.b); else wj_dump(d, (uint64_t)v, 0, b); wjb_put(b, "", 1); b->n--; }
static uint32_t xn_find(XnNet *g, const uint8_t *p, uint64_t n) {
    if (g->ids) { const int64_t k = w5map_get(&g->by, p, n); return k < 0 ? XN_NO : (uint32_t)k; }
    uint64_t v = 0; if (!n || n > 9) return XN_NO; for (uint64_t k = 0; k < n; k++) { if (p[k] < '0' || p[k] > '9') return XN_NO; v = v * 10 + p[k] - '0'; } return v < g->n ? (uint32_t)v : XN_NO;
}
static int xn_name(XCtx *c, XnNet *g, uint32_t k, uint64_t x, WJBuf *b) {      /* node k is the object at x */
    const int64_t id = xn_in(&g->d, (int64_t)x, "id"); int new = 0;
    if (!k) g->ids = id >= 0;
    if ((id >= 0) != g->ids) return x_no(c, VU_E_DATA, "some nodes have an id and some have none");
    if (g->ids) { xn_key(&g->d, id, b); w5map_put(&g->by, b->p, b->n, &new); if (!new) return x_no(c, VU_E_DATA, "two nodes have the id '%.60s'", (const char *)b->p); }
    return 0;
}
static int xn_node(XCtx *c, XnNet *g, const XVal *a, uint32_t *k) { XVal t; if (x_text(c, a, &t)) return -1; *k = xn_find(g, t.v.p, t.n); return *k == XN_NO ? x_no(c, VU_E_DATA, "there is no node '%.*s'", (int)(t.n < 60 ? t.n : 60), (const char *)t.v.p) : 0; }
static void xn_put(const XnNet *g, uint32_t k, WJBuf *b) { if (b->n && b->p[b->n - 1] != '[' && b->p[b->n - 1] != ':') vu_s(b, ","); if (g->ids) wj_dump(&g->d, (uint64_t)xn_in(&g->d, (int64_t)g->at[k], "id"), 0, b); else xn_int(b, k); }

/* one id as a value: a number or a text without quotes; a whole tree list goes the usual way */
static int xn_one(XCtx *c, const XnNet *g, uint32_t k, XVal *o) { if (!g->ids) { *o = xv_int(k); return 0; } const int64_t id = xn_in(&g->d, (int64_t)g->at[k], "id"); if (g->d.node[id].t >= WJ_ARR) return xj_give(c, &g->d, id, 0, o); xj_val(&g->d, id, o); return o->t == XV_TEXT ? xv_copy(c, XV_TEXT, o->v.p, o->n, o) : 0; }

/* ---------------------------------------------------------------- graphs */

static void xn_arc(XnNet *g, uint32_t from, uint32_t to, uint64_t edge, int both, double w) { g->from[g->m] = from; g->to[g->m] = to; g->edge[g->m] = edge; g->both[g->m] = (uint8_t)both; g->w[g->m++] = w; }
/* weight: the field of edges that holds it, or NULL: every edge counts 1 */
static int xn_graph(XCtx *c, const XVal *a, const char *weight, XnNet *g) {
    WJBuf b = {0}; int rc = -1; memset(g, 0, sizeof *g);
    if (xj_open(c, a, &g->d, &g->x)) return -1;
    const WJDoc *d = &g->d; const int64_t N = xn_in(d, g->x, "nodes"), E = xn_in(d, g->x, "edges"), D = xn_in(d, g->x, "directed"); uint64_t most = 0;
    g->open = 1; w5map_init(&g->by); g->mapped = 1;
    if (N < 0 || E < 0 || d->node[N].t != WJ_ARR || d->node[E].t != WJ_ARR) { x_no(c, VU_E_DATA, "a graph was expected: {\"nodes\": [..], \"edges\": [..]}"); goto out; }
    g->directed = D < 0 || d->node[D].t != WJ_FALSE; g->n = d->node[N].n;
    if (!(g->at = (uint64_t *)xm_get(c->mem, (uint64_t)g->n * 8 + 8))) { x_big(c); goto out; }
    for (uint64_t q = (uint64_t)N + 1, k = 0; k < g->n; k++, q = wj_next(d, q)) { g->at[k] = q; if (d->node[q].t != WJ_OBJ) { x_no(c, VU_E_DATA, "node %llu is no object", (unsigned long long)k); goto out; } if (xn_name(c, g, (uint32_t)k, q, &b)) goto out; }
    for (uint64_t q = (uint64_t)E + 1, k = 0; k < d->node[E].n; k++, q = wj_next(d, q)) { const int64_t M = xn_in(d, (int64_t)q, "members"); const uint64_t z = M >= 0 && d->node[M].t == WJ_ARR ? d->node[M].n : 2; most += z * z / 2 + 1; if (most > 1u << 28) { x_big(c); goto out; } }
    if (!(g->from = (uint32_t *)xm_get(c->mem, most * 4 + 4)) || !(g->to = (uint32_t *)xm_get(c->mem, most * 4 + 4)) || !(g->edge = (uint64_t *)xm_get(c->mem, most * 8 + 8)) || !(g->both = (uint8_t *)xm_get(c->mem, most + 1)) || !(g->w = (double *)xm_get(c->mem, most * 8 + 8))) { x_big(c); goto out; }
    for (uint64_t q = (uint64_t)E + 1, k = 0; k < d->node[E].n; k++, q = wj_next(d, q)) {
        const int64_t own = xn_in(d, (int64_t)q, "directed"), M = xn_in(d, (int64_t)q, "members"); const int both = own >= 0 && d->node[own].t <= WJ_TRUE ? d->node[own].t != WJ_TRUE : !g->directed; double w = 1; uint32_t end[2];
        if (weight) { const int64_t v = xn_in(d, (int64_t)q, weight); if (v < 0 || (d->node[v].t != WJ_INT && d->node[v].t != WJ_FLOAT)) { x_no(c, VU_E_DATA, "edge %llu has no number '%s'", (unsigned long long)k, weight); goto out; } w = d->node[v].t == WJ_INT ? (double)d->node[v].v.i : d->node[v].v.f; }
        if (M >= 0 && d->node[M].t == WJ_ARR) {                      /* sources to targets; those without a side to one another */
            const uint32_t z = d->node[M].n; uint32_t *who = (uint32_t *)xm_get(c->mem, (uint64_t)z * 4 + 4); uint8_t *side = (uint8_t *)xm_get(c->mem, (uint64_t)z + 1); if (!who || !side) { x_big(c); goto out; }
            for (uint64_t p = (uint64_t)M + 1, i = 0; i < z; i++, p = wj_next(d, p)) { const int64_t v = xn_in(d, (int64_t)p, "node"), s = xn_in(d, (int64_t)p, "side"); if (v < 0) { x_no(c, VU_E_DATA, "a member of edge %llu names no node", (unsigned long long)k); goto out; } xn_key(d, v, &b); if ((who[i] = xn_find(g, b.p, b.n)) == XN_NO) { x_no(c, VU_E_DATA, "edge %llu names a node '%.60s' that is not there", (unsigned long long)k, (const char *)b.p); goto out; } side[i] = xn_is(d, s, "source") ? 1 : xn_is(d, s, "target") ? 2 : 0; }
            for (uint32_t i = 0; i < z; i++) for (uint32_t j = i + 1; j < z; j++) { if (side[i] == side[j] && side[i]) continue; if (side[i] == 2 || side[j] == 1) xn_arc(g, who[j], who[i], k, !(side[i] == 2 && side[j] == 1), w); else xn_arc(g, who[i], who[j], k, !(side[i] == 1 && side[j] == 2), w); }
            continue;
        }
        for (int i = 0; i < 2; i++) { const int64_t v = xn_in(d, (int64_t)q, i ? "target" : "source"); if (v < 0) { x_no(c, VU_E_DATA, "edge %llu has no %s", (unsigned long long)k, i ? "target" : "source"); goto out; } xn_key(d, v, &b); if ((end[i] = xn_find(g, b.p, b.n)) == XN_NO) { x_no(c, VU_E_DATA, "edge %llu names a node '%.60s' that is not there", (unsigned long long)k, (const char *)b.p); goto out; } }
        xn_arc(g, end[0], end[1], k, both, w);
    }
    for (int in = 0; in < 2; in++) {                                 /* the lists of every node, in the order of the edges */
        uint64_t *s = (uint64_t *)xm_get(c->mem, ((uint64_t)g->n + 2) * 8), *l = (uint64_t *)xm_get(c->mem, g->m * 16 + 8); if (!s || !l) { x_big(c); goto out; }
        memset(s, 0, ((size_t)g->n + 2) * 8);
        for (uint64_t k = 0; k < g->m; k++) { s[(in ? g->to[k] : g->from[k]) + 2]++; if (g->both[k] && g->from[k] != g->to[k]) s[(in ? g->from[k] : g->to[k]) + 2]++; }
        for (uint32_t k = 2; k < g->n + 2; k++) s[k] += s[k - 1];
        for (uint64_t k = 0; k < g->m; k++) { l[s[(in ? g->to[k] : g->from[k]) + 1]++] = 2 * k; if (g->both[k] && g->from[k] != g->to[k]) l[s[(in ? g->from[k] : g->to[k]) + 1]++] = 2 * k + 1; }
        if (in) { g->istart = s; g->iarc = l; } else { g->start = s; g->arc = l; }
    }
    rc = 0;
out:
    free(b.p); if (rc) xn_free(g);
    return rc;
}
static uint32_t xn_goes(const XnNet *g, uint64_t arc) { return arc & 1 ? g->from[arc / 2] : g->to[arc / 2]; }
static uint32_t xn_comes(const XnNet *g, uint64_t arc) { return arc & 1 ? g->to[arc / 2] : g->from[arc / 2]; }
/* the order in which nodes are found, depth or breadth first; seen: 0 for those not yet found. -> how many */
static uint32_t xn_walk(XCtx *c, const XnNet *g, uint32_t from, int breadth, uint8_t *seen, uint32_t *out) {
    uint32_t n = 0;
    if (breadth) { out[n++] = from; seen[from] = 1; for (uint32_t k = 0; k < n; k++) for (uint64_t q = g->start[out[k]]; q < g->start[out[k] + 1]; q++) { const uint32_t t = xn_goes(g, g->arc[q]); if (!seen[t]) { seen[t] = 1; out[n++] = t; } } return n; }
    uint32_t *st = (uint32_t *)xm_get(c->mem, (uint64_t)g->n * 4 + 4), top = 0; uint64_t *at = (uint64_t *)xm_get(c->mem, (uint64_t)g->n * 8 + 8); if (!st || !at) { x_big(c); return XN_NO; }
    st[top++] = from; seen[from] = 1; out[n++] = from; at[from] = g->start[from];
    while (top) { const uint32_t v = st[top - 1]; if (at[v] == g->start[v + 1]) { top--; continue; } const uint32_t t = xn_goes(g, g->arc[at[v]++]); if (!seen[t]) { seen[t] = 1; out[n++] = t; at[t] = g->start[t]; st[top++] = t; } }
    return n;
}
/* every node behind those that lead to it -> how many there is an order for: fewer than g->n when there are circles */
static uint32_t xn_order(XCtx *c, const XnNet *g, uint32_t *out) {
    uint32_t n = 0; uint64_t *in = (uint64_t *)xm_get(c->mem, (uint64_t)g->n * 8 + 8); if (!in) { x_big(c); return XN_NO; }
    for (uint32_t k = 0; k < g->n; k++) if (!(in[k] = g->istart[k + 1] - g->istart[k])) out[n++] = k;
    for (uint32_t k = 0; k < n; k++) for (uint64_t q = g->start[out[k]]; q < g->start[out[k] + 1]; q++) { const uint32_t t = xn_goes(g, g->arc[q]); if (!--in[t]) out[n++] = t; }
    return n;
}
typedef struct { double d; uint32_t v; } XnNear;
static void xn_push(XnNear *h, uint64_t *n, double d, uint32_t v) { uint64_t k = (*n)++; for (; k && h[(k - 1) / 2].d > d; k = (k - 1) / 2) h[k] = h[(k - 1) / 2]; h[k] = (XnNear){d, v}; }
static XnNear xn_pop(XnNear *h, uint64_t *n) { const XnNear top = h[0], e = h[--*n]; uint64_t k = 0; for (uint64_t q; (q = 2 * k + 1) < *n; k = q) { if (q + 1 < *n && h[q + 1].d < h[q].d) q++; if (h[q].d >= e.d) break; h[k] = h[q]; } if (*n) h[k] = e; return top; }
enum { XN_NODES, XN_EDGES, XN_COUNT, XN_ECOUNT, XN_DEGREE, XN_INDEGREE, XN_OUTDEGREE, XN_NEAR, XN_DIRECTED, XN_DAG, XN_PATH, XN_BFS, XN_DFS, XN_TOPO, XN_PARTS, XN_STRONG, XN_RANK, XN_BETWEEN, XN_SUB, XN_MATRIX };
static int xn_graphs(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XnNet g; WJBuf b = {0}; XVal t; uint32_t k = 0, z = 0; char w[64] = {0}; int rc = -1; double *f; uint32_t *p; uint8_t *seen;
    const uint32_t wat = how == XN_PATH ? 3 : how == XN_MATRIX ? 1 : 0;
    if (wat && n > wat) { if (x_text(c, &a[wat], &t)) return -1; if (t.n > 63) return x_no(c, VU_E_DATA, "no field has such a long name"); memcpy(w, t.v.p, (size_t)t.n); }
    if (xn_graph(c, a, *w ? w : NULL, &g)) return -1;
    const uint32_t N = g.n; const uint64_t room = (uint64_t)N * 8 + 8;
    if (!(p = (uint32_t *)xm_get(c->mem, room)) || !(seen = (uint8_t *)xm_get(c->mem, (uint64_t)N + 1))) { x_big(c); goto out; }
    memset(seen, 0, (size_t)N + 1);
    if (((how >= XN_DEGREE && how <= XN_NEAR) || (how >= XN_PATH && how <= XN_DFS && how != XN_TOPO)) && xn_node(c, &g, &a[1], &k)) goto out;
    switch (how) {
    case XN_NODES: vu_s(&b, "["); for (uint32_t i = 0; i < N; i++) xn_put(&g, i, &b); vu_s(&b, "]"); break;
    case XN_EDGES: wj_dump(&g.d, (uint64_t)xn_in(&g.d, g.x, "edges"), 0, &b); break;
    case XN_COUNT: *o = xv_int(N); rc = 0; goto out;
    case XN_ECOUNT: *o = xv_int(g.d.node[xn_in(&g.d, g.x, "edges")].n); rc = 0; goto out;
    case XN_DIRECTED: *o = xv_bool(g.directed); rc = 0; goto out;
    case XN_INDEGREE: *o = xv_int((int64_t)(g.istart[k + 1] - g.istart[k])); rc = 0; goto out;
    case XN_OUTDEGREE: *o = xv_int((int64_t)(g.start[k + 1] - g.start[k])); rc = 0; goto out;
    case XN_DEGREE: { int64_t s = 0; for (uint64_t q = 0; q < g.m; q++) s += (g.from[q] == k) + (g.to[q] == k); *o = xv_int(s); rc = 0; goto out; }      /* an edge from a node to itself counts twice */
    case XN_NEAR: {                                                  /* "out" (what a directed graph means), "in", "both": every one once */
        if (n > 2) { if (x_text(c, &a[2], &t)) goto out; snprintf(w, sizeof w, "%.*s", (int)(t.n < 60 ? t.n : 60), (const char *)t.v.p); } else strcpy(w, "out");
        const int in = !strcmp(w, "in"), all = !strcmp(w, "both"); if (!in && !all && strcmp(w, "out")) { x_no(c, VU_E_DATA, "'%s' is none of out, in, both", w); goto out; }
        vu_s(&b, "["); if (!in) for (uint64_t q = g.start[k]; q < g.start[k + 1]; q++) { const uint32_t v = xn_goes(&g, g.arc[q]); if (!seen[v]) { seen[v] = 1; xn_put(&g, v, &b); } } if (in || all) for (uint64_t q = g.istart[k]; q < g.istart[k + 1]; q++) { const uint32_t v = xn_comes(&g, g.iarc[q]); if (!seen[v]) { seen[v] = 1; xn_put(&g, v, &b); } } vu_s(&b, "]"); break;
    }
    case XN_DAG: case XN_TOPO: {
        int turns = 0; for (uint64_t q = 0; q < g.m; q++) turns |= g.both[q];
        z = turns ? 0 : xn_order(c, &g, p); if (z == XN_NO) goto out;
        if (how == XN_DAG) { *o = xv_bool(!turns && z == N); rc = 0; goto out; }
        if (turns || z < N) { x_no(c, VU_E_DATA, turns ? "edges without direction give no order" : "the graph goes in circles: there is no order"); goto out; }
        vu_s(&b, "["); for (uint32_t i = 0; i < N; i++) xn_put(&g, p[i], &b); vu_s(&b, "]"); break;
    }
    case XN_BFS: case XN_DFS: if ((z = xn_walk(c, &g, k, how == XN_BFS, seen, p)) == XN_NO) goto out; vu_s(&b, "["); for (uint32_t i = 0; i < z; i++) xn_put(&g, p[i], &b); vu_s(&b, "]"); break;
    case XN_PATH: {                                                  /* the cheapest way; null: there is none */
        uint32_t to; uint64_t have = 0; if (xn_node(c, &g, &a[2], &to)) goto out;
        for (uint64_t q = 0; q < g.m; q++) if (!(g.w[q] >= 0)) { x_no(c, VU_E_DATA, "a way needs weights from 0"); goto out; }
        XnNear *h = (XnNear *)xm_get(c->mem, (g.start[N] + 2) * sizeof *h); f = (double *)xm_get(c->mem, room); if (!h || !f) { x_big(c); goto out; }
        for (uint32_t i = 0; i < N; i++) { f[i] = INFINITY; p[i] = XN_NO; }
        f[k] = 0; xn_push(h, &have, 0, k);
        while (have) { const XnNear e = xn_pop(h, &have); if (seen[e.v]) continue; seen[e.v] = 1; if (e.v == to) break; for (uint64_t q = g.start[e.v]; q < g.start[e.v + 1]; q++) { const uint32_t v = xn_goes(&g, g.arc[q]); const double l = e.d + g.w[g.arc[q] / 2]; if (l < f[v]) { f[v] = l; p[v] = e.v; xn_push(h, &have, l, v); } } }
        if (!isfinite(f[to])) { *o = xv_null(); rc = 0; goto out; }
        uint32_t *r = (uint32_t *)xm_get(c->mem, room); if (!r) { x_big(c); goto out; }
        for (uint32_t v = to; v != XN_NO; v = p[v]) r[z++] = v;
        vu_s(&b, "{\"path\":["); while (z) xn_put(&g, r[--z], &b); char q[32]; vu_s(&b, "],\"cost\":"); *xq_put(q, f[to]) = 0; vu_s(&b, q); vu_s(&b, "}"); break;
    }
    case XN_PARTS: {                                                 /* what hangs together, whatever the directions; the parts in the order of their first nodes */
        uint32_t *r = p; for (uint32_t i = 0; i < N; i++) r[i] = i;
        for (uint64_t q = 0; q < g.m; q++) { uint32_t u = g.from[q], v = g.to[q]; while (r[u] != u) u = r[u] = r[r[u]]; while (r[v] != v) v = r[v] = r[r[v]]; if (u < v) r[v] = u; else r[u] = v; }
        uint32_t *next = (uint32_t *)xm_get(c->mem, room), *last = (uint32_t *)xm_get(c->mem, room); if (!next || !last) { x_big(c); goto out; }
        for (uint32_t i = 0; i < N; i++) { uint32_t v = i; while (r[v] != v) v = r[v]; next[i] = XN_NO; if (v != i) next[last[v]] = i; last[v] = i; r[i] = v; }
        vu_s(&b, "["); for (uint32_t i = 0; i < N; i++) if (r[i] == i) { vu_s(&b, b.n > 1 ? ",[" : "["); for (uint32_t v = i; v != XN_NO; v = next[v]) xn_put(&g, v, &b); vu_s(&b, "]"); } vu_s(&b, "]"); break;
    }
    case XN_STRONG: {                                                /* parts in which every node leads to every other (Tarjan) */
        uint32_t *low = (uint32_t *)xm_get(c->mem, room), *num = (uint32_t *)xm_get(c->mem, room), *st = (uint32_t *)xm_get(c->mem, room), *call = (uint32_t *)xm_get(c->mem, room), top = 0, deep = 0, count = 0; uint64_t *at = (uint64_t *)xm_get(c->mem, room); if (!low || !num || !st || !call || !at) { x_big(c); goto out; }
        for (uint32_t i = 0; i < N; i++) num[i] = XN_NO;
        vu_s(&b, "[");
        for (uint32_t i = 0; i < N; i++) {
            if (num[i] != XN_NO) continue;
            call[deep++] = i; num[i] = low[i] = count++; st[top++] = i; seen[i] = 1; at[i] = g.start[i];
            while (deep) {
                const uint32_t v = call[deep - 1];
                if (at[v] < g.start[v + 1]) { const uint32_t u = xn_goes(&g, g.arc[at[v]++]); if (num[u] == XN_NO) { num[u] = low[u] = count++; st[top++] = u; seen[u] = 1; at[u] = g.start[u]; call[deep++] = u; } else if (seen[u] && num[u] < low[v]) low[v] = num[u]; continue; }
                deep--; if (deep && low[v] < low[call[deep - 1]]) low[call[deep - 1]] = low[v];
                if (low[v] == num[v]) { vu_s(&b, b.n > 1 ? ",[" : "["); for (;;) { const uint32_t u = st[--top]; seen[u] = 0; xn_put(&g, u, &b); if (u == v) break; } vu_s(&b, "]"); }
            }
        }
        vu_s(&b, "]"); break;
    }
    case XN_RANK: case XN_BETWEEN: {                                 /* [{"node": .., "score": ..}] */
        double damp = 0.85; if (how == XN_RANK && n > 1 && xl_float(c, &a[1], &damp)) goto out;
        if (!(damp >= 0 && damp < 1)) { x_no(c, VU_E_DATA, "damping is a number from 0 to 1"); goto out; }
        f = (double *)xm_get(c->mem, room * 4); if (!f) { x_big(c); goto out; }
        double *e = f + N, *s = e + N, *dist = s + N;
        if (how == XN_RANK) {
            for (uint32_t i = 0; i < N; i++) f[i] = 1.0 / N;
            for (int turn = 0; turn < 1000; turn++) { double lost = 0, far = 0; for (uint32_t i = 0; i < N; i++) { e[i] = 0; if (g.start[i] == g.start[i + 1]) lost += f[i]; } for (uint32_t i = 0; i < N; i++) for (uint64_t q = g.start[i]; q < g.start[i + 1]; q++) e[xn_goes(&g, g.arc[q])] += f[i] / (double)(g.start[i + 1] - g.start[i]); for (uint32_t i = 0; i < N; i++) { e[i] = (1 - damp) / N + damp * (e[i] + lost / N); far += fabs(e[i] - f[i]); f[i] = e[i]; } if (far < 1e-13) break; }
        } else {                                                     /* how many shortest ways lead through a node (Brandes), as a part of all pairs */
            if ((double)N * (double)(g.m + N) > 2e10) { x_no(c, VU_E_LIMIT, "the graph is too large for this"); goto out; }
            memset(f, 0, (size_t)N * 8);
            for (uint32_t i = 0; i < N; i++) {
                uint32_t have = 0; for (uint32_t v = 0; v < N; v++) { e[v] = s[v] = 0; dist[v] = -1; } s[i] = 1; dist[i] = 0; p[have++] = i;
                for (uint32_t v = 0; v < have; v++) for (uint64_t q = g.start[p[v]]; q < g.start[p[v] + 1]; q++) { const uint32_t u = xn_goes(&g, g.arc[q]); if (dist[u] < 0) { dist[u] = dist[p[v]] + 1; p[have++] = u; } if (dist[u] == dist[p[v]] + 1) s[u] += s[p[v]]; }
                while (have-- > 1) { const uint32_t v = p[have]; for (uint64_t q = g.istart[v]; q < g.istart[v + 1]; q++) { const uint32_t u = xn_comes(&g, g.iarc[q]); if (dist[u] >= 0 && dist[u] == dist[v] - 1) e[u] += s[u] / s[v] * (1 + e[v]); } f[v] += e[v]; }
            }
            const double pairs = N > 2 ? ((double)N - 1) * ((double)N - 2) : 1; for (uint32_t i = 0; i < N; i++) f[i] /= pairs;
        }
        vu_s(&b, "["); for (uint32_t i = 0; i < N; i++) { char q[40]; vu_s(&b, i ? ",{\"node\":" : "{\"node\":"); xn_put(&g, i, &b); vu_s(&b, ",\"score\":"); *xq_put(q, f[i]) = 0; vu_s(&b, q); vu_s(&b, "}"); } vu_s(&b, "]"); break;
    }
    case XN_SUB: {                                                   /* these nodes and the edges between them; without ids the nodes get new numbers */
        WJDoc l; int64_t x; WJBuf q = {0}; uint32_t many = 0; int bad = 0; if (xj_open(c, &a[1], &l, &x)) goto out;
        if (l.node[x].t != WJ_ARR) bad = x_no(c, VU_E_DATA, "a list of nodes was expected");
        for (uint64_t r = (uint64_t)x + 1, i = 0; !bad && i < l.node[x].n; i++, r = wj_next(&l, r)) { xn_key(&l, (int64_t)r, &q); const uint32_t v = xn_find(&g, q.p, q.n); if (v == XN_NO) bad = x_no(c, VU_E_DATA, "there is no node '%.60s'", (const char *)q.p); else seen[v] = 1; }
        wj_free(&l); free(q.p); if (bad) goto out;
        const int64_t E = xn_in(&g.d, g.x, "edges"); int any = 0; for (uint32_t i = 0; i < N; i++) if (seen[i]) p[i] = many++;
        vu_s(&b, "{\"nodes\":["); for (uint32_t i = 0; i < N; i++) if (seen[i]) { if (any++) vu_s(&b, ","); wj_dump(&g.d, g.at[i], 0, &b); }
        vu_s(&b, "],\"edges\":["); any = 0;
        for (uint64_t r = (uint64_t)E + 1, i = 0, arc = 0; i < g.d.node[E].n; i++, r = wj_next(&g.d, r)) {
            int in = 1; const uint64_t first = arc; while (arc < g.m && g.edge[arc] == i) { in &= seen[g.from[arc]] && seen[g.to[arc]]; arc++; }
            if (!in || arc == first) continue;
            if (any++) vu_s(&b, ",");
            if (g.ids || xn_in(&g.d, (int64_t)r, "members") >= 0) { if (!g.ids) { x_no(c, VU_E_UNSUPPORTED, "edges with members need nodes with ids here"); goto out; } wj_dump(&g.d, r, 0, &b); continue; }
            vu_s(&b, "{\"source\":"); xn_int(&b, p[g.from[first]]); vu_s(&b, ",\"target\":"); xn_int(&b, p[g.to[first]]);
            for (uint64_t y = r + 1, j = 0; j < xj_count(&g.d.node[r]); j++) { const uint64_t v = wj_next(&g.d, y); if (!xn_is(&g.d, (int64_t)y, "source") && !xn_is(&g.d, (int64_t)y, "target")) { vu_s(&b, ","); wj_dump(&g.d, y, 0, &b); vu_s(&b, ":"); wj_dump(&g.d, v, 0, &b); } y = wj_next(&g.d, v); }
            vu_s(&b, "}");
        }
        vu_s(&b, g.directed ? "],\"directed\":true" : "],\"directed\":false"); if (xn_in(&g.d, g.x, "hyper") >= 0) vu_s(&b, ",\"hyper\":true"); vu_s(&b, "}"); break;
    }
    default: { XTen m; if (N > 8192 || xq_mat(c, N, N, &m)) { if (N > 8192) x_no(c, VU_E_LIMIT, "a matrix for %u nodes is too large", N); goto out; } for (uint64_t q = 0; q < g.m; q++) { m.v[(uint64_t)g.from[q] * N + g.to[q]] += g.w[q]; if (g.both[q] && g.from[q] != g.to[q]) m.v[(uint64_t)g.to[q] * N + g.from[q]] += g.w[q]; } rc = xq_out(c, &m, o); goto out; }
    }
    rc = xv_buf(c, XV_JSON, &b, o);
out:
    free(b.p); xn_free(&g); return rc;
}

/* ---------------------------------------------------------------- trees */

static int xn_tree(XCtx *c, const XVal *a, XnNet *g) {
    WJBuf b = {0}; int rc = -1; uint32_t top = 0; memset(g, 0, sizeof *g);
    if (xj_open(c, a, &g->d, &g->x)) return -1;
    const WJDoc *d = &g->d; const uint64_t most = d->nnode; g->open = 1; w5map_init(&g->by); g->mapped = 1;
    struct { uint64_t q; uint32_t left, up; } *st = malloc((size_t)(most + 1) * sizeof *st); if (!st) { x_big(c); goto out; }
    if (!(g->at = (uint64_t *)xm_get(c->mem, most * 8 + 8)) || !(g->up = (uint32_t *)xm_get(c->mem, most * 4 + 4)) || !(g->deep = (uint32_t *)xm_get(c->mem, most * 4 + 4)) || !(g->last = (uint32_t *)xm_get(c->mem, most * 4 + 4))) { x_big(c); goto out; }
    if (d->node[g->x].t == WJ_ARR) { st[top].q = (uint64_t)g->x + 1; st[top].left = d->node[g->x].n; } else { st[top].q = (uint64_t)g->x; st[top].left = 1; }
    st[top++].up = XN_NO;
    while (top) {
        const uint32_t i = top - 1;
        if (!st[i].left) { if (st[i].up != XN_NO) g->last[st[i].up] = g->n; top--; continue; }
        const uint64_t q = st[i].q; const uint32_t k = g->n++;
        if (d->node[q].t != WJ_OBJ) { x_no(c, VU_E_DATA, "a tree was expected: {\"id\": .., \"children\": [..]}"); goto out; }
        if (--st[i].left) st[i].q = wj_next(d, q);
        g->at[k] = q; g->up[k] = st[i].up; g->deep[k] = st[i].up == XN_NO ? 0 : g->deep[st[i].up] + 1; g->last[k] = g->n;
        if (xn_name(c, g, k, q, &b)) goto out;
        const int64_t kids = xn_in(d, (int64_t)q, "children"); if (kids >= 0 && d->node[kids].t == WJ_ARR && d->node[kids].n) { st[top].q = (uint64_t)kids + 1; st[top].left = d->node[kids].n; st[top++].up = k; }
    }
    rc = 0;
out:
    free(st); free(b.p); if (rc) xn_free(g);
    return rc;
}
enum { XT_ROOT, XT_PARENT, XT_KIDS, XT_ANCESTORS, XT_BELOW, XT_LEAVES, XT_DEPTH, XT_HEIGHT, XT_SIZE, XT_LCA, XT_PRE, XT_POST, XT_LEVEL, XT_WAY, XT_SUBTREE, XT_GRAPH, XT_JSON };
static int xn_trees(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XnNet g; WJBuf b = {0}; uint32_t k = 0, r = 0, *p; int rc = -1;
    if (xn_tree(c, a, &g)) return -1;
    const uint32_t N = g.n; if (n > 1 && xn_node(c, &g, &a[1], &k)) goto out;
    if (!(p = (uint32_t *)xm_get(c->mem, (uint64_t)N * 8 + 8))) { x_big(c); goto out; }
    *o = xv_null(); vu_s(&b, "[");
    switch (how) {
    case XT_ROOT: for (uint32_t i = 0; i < N; i = g.last[i]) { p[r++] = i; xn_put(&g, i, &b); } if (r == 1) { rc = xn_one(c, &g, 0, o); goto out; } else if (!r) { rc = 0; goto out; } else vu_s(&b, "]"); break;      /* several roots: a list */
    case XT_PARENT: if (g.up[k] == XN_NO) { rc = 0; goto out; } rc = xn_one(c, &g, g.up[k], o); goto out;
    case XT_KIDS: for (uint32_t i = k + 1; i < g.last[k]; i = g.last[i]) xn_put(&g, i, &b); vu_s(&b, "]"); break;
    case XT_ANCESTORS: for (uint32_t i = g.up[k]; i != XN_NO; i = g.up[i]) xn_put(&g, i, &b); vu_s(&b, "]"); break;      /* from the parent up */
    case XT_WAY: for (uint32_t i = k; i != XN_NO; i = g.up[i]) p[r++] = i; while (r) xn_put(&g, p[--r], &b); vu_s(&b, "]"); break;
    case XT_BELOW: for (uint32_t i = k + 1; i < g.last[k]; i++) xn_put(&g, i, &b); vu_s(&b, "]"); break;
    case XT_LEAVES: for (uint32_t i = n > 1 ? k : 0; i < (n > 1 ? g.last[k] : N); i++) if (g.last[i] == i + 1) xn_put(&g, i, &b); vu_s(&b, "]"); break;
    case XT_DEPTH: *o = xv_int(g.deep[k]); rc = 0; goto out;
    case XT_HEIGHT: { if (!N) { rc = 0; goto out; } uint32_t most = 0, base = n > 1 ? g.deep[k] : 0; for (uint32_t i = n > 1 ? k : 0; i < (n > 1 ? g.last[k] : N); i++) if (g.deep[i] - base > most) most = g.deep[i] - base; *o = xv_int(most); rc = 0; goto out; }      /* steps to the deepest node */
    case XT_SIZE: *o = xv_int(n > 1 ? g.last[k] - k : N); rc = 0; goto out;
    case XT_LCA: { uint32_t j; if (xn_node(c, &g, &a[2], &j)) goto out; while (k != XN_NO && !(j >= k && j < g.last[k])) k = g.up[k]; if (k == XN_NO) { rc = 0; goto out; } rc = xn_one(c, &g, k, o); goto out; }
    case XT_PRE: for (uint32_t i = 0; i < N; i++) xn_put(&g, i, &b); vu_s(&b, "]"); break;
    case XT_POST: for (uint32_t i = 0; i < N; i++) { p[r++] = i; while (r && g.last[p[r - 1]] == i + 1) xn_put(&g, p[--r], &b); } vu_s(&b, "]"); break;
    case XT_LEVEL: { uint32_t m = 0; for (uint32_t i = 0; i < N; i = g.last[i]) p[m++] = i; for (; r < m; r++) { xn_put(&g, p[r], &b); for (uint32_t i = p[r] + 1; i < g.last[p[r]]; i = g.last[i]) p[m++] = i; } vu_s(&b, "]"); break; }
    case XT_SUBTREE: b.n = 0; wj_dump(&g.d, g.at[k], 0, &b); break;
    case XT_JSON: b.n = 0; wj_dump(&g.d, (uint64_t)g.x, 0, &b); break;
    default:                                                         /* the nodes without "children", an edge from every parent to every child */
        b.n = 0; vu_s(&b, "{\"nodes\":[");
        for (uint32_t i = 0; i < N; i++) { int any = 0; vu_s(&b, i ? ",{" : "{"); for (uint64_t q = g.at[i] + 1, j = 0; j < xj_count(&g.d.node[g.at[i]]); j++) { const uint64_t v = wj_next(&g.d, q); if (!xn_is(&g.d, (int64_t)q, "children")) { if (any++) vu_s(&b, ","); wj_dump(&g.d, q, 0, &b); vu_s(&b, ":"); wj_dump(&g.d, v, 0, &b); } q = wj_next(&g.d, v); } vu_s(&b, "}"); }
        vu_s(&b, "],\"edges\":["); for (uint32_t i = 0; i < N; i++) if (g.up[i] != XN_NO) { vu_s(&b, b.p[b.n - 1] == '[' ? "{\"source\":" : ",{\"source\":"); xn_put(&g, g.up[i], &b); vu_s(&b, ",\"target\":"); xn_put(&g, i, &b); vu_s(&b, "}"); }
        vu_s(&b, "],\"directed\":true}");
    }
    rc = xv_buf(c, XV_JSON, &b, o);
out:
    free(b.p); xn_free(&g); return rc;
}

/* ---------------------------------------------------------------- state machines */

typedef struct { uint32_t from, to; int64_t on, value; int guard, free, back; } XnMove;      /* from XN_NO: any state. to XN_NO: back, or the event says where. on: the event, value: what sets it off, -1: neither; free: nothing but its guard */
typedef struct { XnNet g; XnMove *t; uint32_t nt, start, fault; uint8_t *end; int unfit; int64_t events; } XnMachine;      /* unfit: 0 ignore, 1 error, 2 to the fault state */
static int xn_machine(XCtx *c, const XVal *a, XnMachine *m) {
    WJBuf b = {0}; int rc = -1; memset(m, 0, sizeof *m); m->start = m->fault = XN_NO;
    XnNet *g = &m->g; if (xj_open(c, a, &g->d, &g->x)) return -1;
    const WJDoc *d = &g->d; g->open = 1; w5map_init(&g->by); g->mapped = 1; const int64_t S = xn_in(d, g->x, "states"), T = xn_in(d, g->x, "transitions"), U = xn_in(d, g->x, "unfit"); m->events = xn_in(d, g->x, "events");
    if (S < 0 || d->node[S].t != WJ_ARR || !d->node[S].n || (T >= 0 && d->node[T].t != WJ_ARR)) { x_no(c, VU_E_DATA, "a state machine was expected: {\"states\": [..], \"transitions\": [..]}"); goto out; }
    m->unfit = xn_is(d, U, "error") ? 1 : xn_is(d, U, "fault") ? 2 : 0; g->n = d->node[S].n; m->nt = T < 0 ? 0 : d->node[T].n;
    if (!(g->at = (uint64_t *)xm_get(c->mem, (uint64_t)g->n * 8)) || !(m->end = (uint8_t *)xm_get(c->mem, g->n)) || !(m->t = (XnMove *)xm_get(c->mem, (uint64_t)m->nt * sizeof *m->t + 8))) { x_big(c); goto out; }
    for (uint64_t q = (uint64_t)S + 1, k = 0; k < g->n; k++, q = wj_next(d, q)) {
        g->at[k] = q; if (d->node[q].t != WJ_OBJ || xn_in(d, (int64_t)q, "id") < 0) { x_no(c, VU_E_DATA, "a state has no id"); goto out; } if (xn_name(c, g, (uint32_t)k, q, &b)) goto out;
        const int64_t s = xn_in(d, (int64_t)q, "start"), e = xn_in(d, (int64_t)q, "end"), f = xn_in(d, (int64_t)q, "fault"); if (s >= 0 && d->node[s].t == WJ_TRUE) m->start = (uint32_t)k; if (f >= 0 && d->node[f].t == WJ_TRUE) m->fault = (uint32_t)k; m->end[k] = e >= 0 && d->node[e].t == WJ_TRUE;
    }
    if (m->start == XN_NO) { x_no(c, VU_E_DATA, "the machine has no start state"); goto out; }
    for (uint64_t q = m->nt ? (uint64_t)T + 1 : 0, k = 0; k < m->nt; k++, q = wj_next(d, q)) {
        XnMove *t = &m->t[k]; const int64_t s = xn_in(d, (int64_t)q, "source"), e = xn_in(d, (int64_t)q, "target"), on = xn_in(d, (int64_t)q, "on"), gd = xn_in(d, (int64_t)q, "guard"); memset(t, 0, sizeof *t); t->from = t->to = XN_NO;
        if (s >= 0 && d->node[s].t != WJ_NULL) { xn_key(d, s, &b); if ((t->from = xn_find(g, b.p, b.n)) == XN_NO) { x_no(c, VU_E_DATA, "a transition leaves '%.60s', which is no state", (const char *)b.p); goto out; } }
        if (e >= 0 && d->node[e].t != WJ_NULL) { xn_key(d, e, &b); if ((t->to = xn_find(g, b.p, b.n)) == XN_NO) { x_no(c, VU_E_DATA, "a transition goes to '%.60s', which is no state", (const char *)b.p); goto out; } }
        t->back = xn_is(d, xn_in(d, (int64_t)q, "goes"), "previous"); t->on = xn_in(d, (int64_t)q, "event"); t->value = xn_in(d, (int64_t)q, "value"); t->guard = gd >= 0 && d->node[gd].t != WJ_NULL; t->free = xn_is(d, on, "nothing");
    }
    rc = 0;
out:
    free(b.p); if (rc) xn_free(g);
    return rc;
}
/* the transition that an event (or a value) sets off in this state: its own first, then those from any state, in the order of the machine. Guards are functions of a program and are taken to say yes. event NULL: those that need none */
static uint32_t xn_fits(const XnMachine *m, uint32_t s, const uint8_t *event, uint64_t n) {
    WJBuf b = {0}; uint32_t hit = XN_NO;
    if (m->end[s]) return XN_NO;
    for (int any = 0; any < 2 && hit == XN_NO; any++) for (uint32_t k = 0; k < m->nt && hit == XN_NO; k++) {
        const XnMove *t = &m->t[k]; if (any ? t->from != XN_NO : t->from != s) continue;
        if (!event) { if (t->free && !t->guard) hit = k; continue; }
        const int64_t on = t->on >= 0 ? t->on : t->value; if (on < 0) continue;
        xn_key(&m->g.d, on, &b); if (b.n == n && !memcmp(b.p, event, (size_t)n)) hit = k;
    }
    free(b.p); return hit;
}
/* one step. before: the state before the last one. how XN_NO: the machine does not take this event */
static uint32_t xn_step(const XnMachine *m, uint32_t *s, uint32_t *before, const uint8_t *event, uint64_t n, uint32_t *by) {
    const uint32_t k = *by = xn_fits(m, *s, event, n), was = *s; if (k == XN_NO) { if (!event || m->unfit == 0) return event ? *s : XN_NO; if (m->unfit == 2 && m->fault != XN_NO) { *before = was; return *s = m->fault; } return XN_NO; }
    const uint32_t to = m->t[k].back ? *before : m->t[k].to; if (to == XN_NO) return XN_NO;
    *before = was; return *s = to;
}
/* over all transitions, whatever sets them off; back: from where a state can be reached */
static void xn_spread(const XnMachine *m, uint8_t *seen, int back) {
    for (int more = 1; more;) { more = 0; for (uint32_t k = 0; k < m->nt; k++) { const XnMove *t = &m->t[k];
        for (uint32_t s = t->from == XN_NO ? 0 : t->from; s < (t->from == XN_NO ? m->g.n : t->from + 1); s++) { if (m->end[s]) continue; if (t->to == XN_NO) continue; if (!back && seen[s] && !seen[t->to]) seen[t->to] = 1, more = 1; if (back && seen[t->to] && !seen[s]) seen[s] = 1, more = 1; } } }
    if (!back && m->unfit == 2 && m->fault != XN_NO) seen[m->fault] = 1;
}
enum { XM_STATES, XM_EVENTS, XM_START, XM_ACCEPTING, XM_SURE, XM_REACH, XM_DEAD, XM_STEP, XM_RUN, XM_TRACE, XM_ACCEPTS, XM_CAN };
static int xn_machines(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XnMachine m; WJBuf b = {0}; XVal t; uint32_t s, before = XN_NO, by, z; int rc = -1;
    if (xn_machine(c, a, &m)) return -1;
    const uint32_t N = m.g.n; uint8_t *seen = (uint8_t *)xm_get(c->mem, (uint64_t)N + 1); if (!seen) { x_big(c); goto out; }
    memset(seen, 0, (size_t)N + 1); s = m.start; *o = xv_null(); vu_s(&b, "[");
    switch (how) {
    case XM_STATES: for (uint32_t k = 0; k < N; k++) xn_put(&m.g, k, &b); vu_s(&b, "]"); break;
    case XM_EVENTS: { const WJDoc *d = &m.g.d; if (m.events >= 0) for (uint64_t q = (uint64_t)m.events + 1, k = 0; k < d->node[m.events].n; k++, q = wj_next(d, q)) { const int64_t id = xn_in(d, (int64_t)q, "id"); if (id < 0) continue; if (b.n > 1) vu_s(&b, ","); wj_dump(d, (uint64_t)id, 0, &b); } vu_s(&b, "]"); break; }
    case XM_START: rc = xn_one(c, &m.g, m.start, o); goto out;
    case XM_ACCEPTING: for (uint32_t k = 0; k < N; k++) if (m.end[k]) xn_put(&m.g, k, &b); vu_s(&b, "]"); break;
    case XM_SURE: {                                                  /* no state has two transitions for one event, nor one that needs no event beside others; guards may tell them apart, but nothing here knows that */
        int sure = 1; WJBuf p = {0}, q = {0};
        for (uint32_t i = 0; i < m.nt && sure; i++) for (uint32_t j = i + 1; j < m.nt && sure; j++) {
            const XnMove *x = &m.t[i], *y = &m.t[j]; if (x->from != y->from) continue;      /* those from any state come after a state's own: the order decides */
            if (x->free || y->free) { sure = 0; continue; }
            const int64_t u = x->on >= 0 ? x->on : x->value, v = y->on >= 0 ? y->on : y->value; if (u < 0 || v < 0 || (x->on >= 0) != (y->on >= 0)) continue;
            xn_key(&m.g.d, u, &p); xn_key(&m.g.d, v, &q); if (p.n == q.n && !memcmp(p.p, q.p, (size_t)p.n)) sure = 0;
        }
        free(p.p); free(q.p); *o = xv_bool(sure); rc = 0; goto out;
    }
    case XM_REACH: seen[s] = 1; xn_spread(&m, seen, 0); for (uint32_t k = 0; k < N; k++) if (seen[k]) xn_put(&m.g, k, &b); vu_s(&b, "]"); break;
    case XM_DEAD: for (uint32_t k = 0; k < N; k++) seen[k] = m.end[k]; xn_spread(&m, seen, 1); for (uint32_t k = 0; k < N; k++) if (!seen[k]) xn_put(&m.g, k, &b); vu_s(&b, "]"); break;      /* from there no end is ever reached */
    case XM_CAN: if (xn_node(c, &m.g, &a[1], &s) || xn_node(c, &m.g, &a[2], &z)) goto out; seen[s] = 1; xn_spread(&m, seen, 0); *o = xv_bool(seen[z]); rc = 0; goto out;
    case XM_STEP: if (xn_node(c, &m.g, &a[1], &s) || x_text(c, &a[2], &t)) goto out; if (xn_step(&m, &s, &before, t.v.p, t.n, &by) == XN_NO) { rc = 0; goto out; } rc = xn_one(c, &m.g, s, o); goto out;
    default: {                                                       /* a list of events: names, or values for transitions that wait for one */
        WJDoc e; int64_t x; WJBuf q = {0}; int ok = 1; if (n > 2 && xn_node(c, &m.g, &a[2], &s)) goto out;
        if (xj_open(c, &a[1], &e, &x)) goto out;
        if (e.node[x].t != WJ_ARR) { wj_free(&e); x_no(c, VU_E_DATA, "a list of events was expected"); goto out; }
        for (uint64_t r = (uint64_t)x + 1, k = 0; ok && k < e.node[x].n; k++, r = wj_next(&e, r)) {
            for (int f = 0; f < 1000; f++) { const uint32_t was = s; if (xn_fits(&m, s, NULL, 0) == XN_NO || xn_step(&m, &s, &before, NULL, 0, &by) == XN_NO) break; if (how == XM_TRACE) { vu_s(&b, b.n > 1 ? ",{\"state\":" : "{\"state\":"); xn_put(&m.g, was, &b); vu_s(&b, ",\"event\":null,\"to\":"); xn_put(&m.g, s, &b); vu_s(&b, "}"); } }
            const uint32_t was = s; xn_key(&e, (int64_t)r, &q); ok = xn_step(&m, &s, &before, q.p, q.n, &by) != XN_NO; if (how == XM_ACCEPTS && by == XN_NO) ok = 0;      /* a word with an event that fits nothing is not accepted */
            if (how == XM_TRACE) { vu_s(&b, b.n > 1 ? ",{\"state\":" : "{\"state\":"); xn_put(&m.g, was, &b); vu_s(&b, ",\"event\":"); wj_dump(&e, r, 0, &b); vu_s(&b, ",\"to\":"); if (ok) xn_put(&m.g, s, &b); else vu_s(&b, "null"); vu_s(&b, "}"); }
        }
        for (int f = 0; ok && f < 1000 && xn_fits(&m, s, NULL, 0) != XN_NO; f++) if (xn_step(&m, &s, &before, NULL, 0, &by) == XN_NO) break;
        wj_free(&e); free(q.p);
        if (how == XM_ACCEPTS) { *o = xv_bool(ok && m.end[s]); rc = 0; goto out; }
        if (how == XM_RUN) { if (!ok) { rc = 0; goto out; } rc = xn_one(c, &m.g, s, o); goto out; } else vu_s(&b, "]");
    }
    }
    rc = xv_buf(c, XV_JSON, &b, o);
out:
    free(b.p); xn_free(&m.g); return rc;
}

/* ---------------------------------------------------------------- records, enumerations, fractions */

enum { XR_GET, XR_SET, XR_VALUES, XR_PICK, XR_OMIT };
static int xn_record(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* a field by its name as it is, no path */
    WJDoc d; int64_t x; WJBuf b = {0}; XVal t; int any = 0;
    if (a->t == XV_NULL) { *o = xv_null(); return 0; }
    if (xj_open(c, a, &d, &x)) return -1;
    if (d.node[x].t != WJ_OBJ) { wj_free(&d); return x_no(c, VU_E_DATA, "a record was expected: {\"name\": value, ..}"); }
    if (how == XR_GET) {
        if (x_text(c, &a[1], &t)) { wj_free(&d); return -1; }
        const XStep s = {(const char *)t.v.p, (uint32_t)t.n, 0, 0}; const int64_t v = xj_step(&d, x, &s); int rc = 0;
        if (v < 0) *o = n > 2 ? a[2] : xv_null(); else if (d.node[v].t >= WJ_ARR) rc = xj_give(c, &d, v, 0, o); else { xj_val(&d, v, o); if (o->t == XV_TEXT) rc = xv_copy(c, XV_TEXT, o->v.p, o->n, o); }
        wj_free(&d); return rc;
    }
    uint32_t hit = 0; if (how == XR_SET) { if (x_text(c, &a[1], &t)) { wj_free(&d); return -1; } }
    vu_s(&b, how == XR_VALUES ? "[" : "{");
    if (how == XR_PICK) for (uint32_t k = 1; k < n; k++) { if (x_text(c, &a[k], &t)) goto bad; const XStep s = {(const char *)t.v.p, (uint32_t)t.n, 0, 0}; const int64_t v = xj_step(&d, x, &s); if (v < 0) continue; if (any++) vu_s(&b, ","); wj_quote(t.v.p, t.n, 0, &b); vu_s(&b, ":"); wj_dump(&d, (uint64_t)v, 0, &b); }
    else for (uint64_t q = (uint64_t)x + 1, k = 0; k < xj_count(&d.node[x]); k++) {
        const uint64_t v = wj_next(&d, q); const uint8_t *p = d.text + d.node[q].v.s.a; const uint64_t len = d.node[q].v.s.b; int drop = 0, now = 0;
        if (how == XR_OMIT) for (uint32_t i = 1; i < n && !drop; i++) { if (x_text(c, &a[i], &t)) goto bad; drop = t.n == len && !memcmp(t.v.p, p, (size_t)len); }
        if (how == XR_SET) now = t.n == len && !memcmp(t.v.p, p, (size_t)len);
        if (!drop) { if (any++) vu_s(&b, ","); if (how != XR_VALUES) { wj_dump(&d, q, 0, &b); vu_s(&b, ":"); } if (now) { hit = 1; if (xj_put(c, &a[2], &b)) goto bad; } else wj_dump(&d, v, 0, &b); }
        q = wj_next(&d, v);
    }
    if (how == XR_SET && !hit) { if (any) vu_s(&b, ","); if (wj_quote(t.v.p, t.n, 0, &b)) { x_no(c, VU_E_DATA, "the text is not UTF-8"); goto bad; } vu_s(&b, ":"); if (xj_put(c, &a[2], &b)) goto bad; }
    vu_s(&b, how == XR_VALUES ? "]" : "}"); wj_free(&d);
    return xv_buf(c, XV_JSON, &b, o);
bad:
    wj_free(&d); free(b.p); return -1;
}
/* an enumeration is the list of its names: 0 the name at a place (from 0), 1 the place of a name, 2 the name if it is one of them, whatever its case */
static int xn_enum(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    WJDoc d; int64_t x, at = -1, i = 0; XVal t; (void)n;
    if (how ? x_text(c, &a[1], &t) : xq_int(c, &a[1], 0, UINT32_MAX, &i)) return -1;
    if (xj_open(c, a, &d, &x)) return -1;
    if (d.node[x].t != WJ_ARR) { wj_free(&d); return x_no(c, VU_E_DATA, "the names of an enumeration are a list"); }
    uint64_t q = (uint64_t)x + 1; for (uint32_t k = 0; k < d.node[x].n; k++, q = wj_next(&d, q)) { if (d.node[q].t != WJ_STR) continue; const uint8_t *p = d.text + d.node[q].v.s.a; const uint64_t len = d.node[q].v.s.b; int is = !how ? k == i : len == t.n; for (uint64_t z = 0; how && is && z < len; z++) is = p[z] == t.v.p[z] || (how == 2 && p[z] < 128 && t.v.p[z] < 128 && (p[z] | 32) == (t.v.p[z] | 32) && (p[z] | 32) >= 'a' && (p[z] | 32) <= 'z'); if (is) { at = k; i = (int64_t)q; break; } }
    int rc = 0; if (at < 0) *o = xv_null(); else if (how == 1) *o = xv_int(at); else rc = xj_give(c, &d, i, 1, o);
    wj_free(&d); return rc;
}
/* a fraction: "3/4", or a number: decimals as they are, those with more than 12 places (a third, written out) and floating point numbers as the simplest fraction next to them */
static int xn_fraction(XCtx *c, const XVal *a, __int128 *num, __int128 *den) {
    XVal t = *a; int neg = 0; *den = 1;
    if (a->t == XV_TEXT) {
        const uint8_t *p = a->v.p, *e = p + a->n; __int128 v[2] = {0, 1}; int k = 0, digits = 0; while (p < e && *p == ' ') p++; if (p < e && (*p == '-' || *p == '+')) neg = *p++ == '-';
        for (const uint8_t *q = p; q <= e; q++) { if (q < e && *q >= '0' && *q <= '9' && digits < 36) { if (!digits) v[k] = 0; v[k] = v[k] * 10 + *q - '0'; digits++; } else if (q < e && *q == '/' && !k && digits) { k = 1; digits = 0; } else if (q == e && digits && k) { if (!v[1]) return x_no(c, VU_E_DATA, "a fraction with 0 below"); *num = neg ? -v[0] : v[0]; *den = v[1]; return 0; } else break; }
        if (xv_num(c, a, &t)) return -1;
    }
    int sc; if (!xd_exact(&t, num, &sc) && (a->t == XV_TEXT || sc <= 12)) { while (sc-- > 0) *den *= 10; return 0; }
    double f; if (xl_float(c, &t, &f)) return -1;
    if (!isfinite(f) || fabs(f) > 1e15) return x_no(c, VU_E_DATA, "this number is no fraction");
    __int128 h1 = 1, h0 = 0, k1 = 0, k0 = 1; double r = fabs(f);     /* continued fraction, until it is the same number */
    for (int i = 0; i < 40; i++) { const double w = floor(r); const __int128 h = (__int128)w * h1 + h0, k = (__int128)w * k1 + k0; h0 = h1; h1 = h; k0 = k1; k1 = k; if (fabs((double)h / (double)k - fabs(f)) <= 1e-15 * fabs(f) || r == w || k > 1000000000000LL) break; r = 1 / (r - w); }
    *num = f < 0 ? -h1 : h1; *den = k1; return 0;
}
static int xn_fractions(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* 0 make one and reduce it, 1 num, 2 den, 3 as a number, 4 .. 7: add, sub, mul, div */
    __int128 p, q, r, s; if (xn_fraction(c, a, &p, &q)) return -1;
    if (n > 1) {
        if (xn_fraction(c, &a[1], &r, &s)) return -1;
        __int128 u, v; int over; if (how == 0 || how == 7) { if (!r) return x_no(c, VU_E_DATA, "a fraction with 0 below"); over = (int)__builtin_mul_overflow(p, s, &u) | (int)__builtin_mul_overflow(q, r, &v); } else if (how == 6) over = (int)__builtin_mul_overflow(p, r, &u) | (int)__builtin_mul_overflow(q, s, &v);
        else { __int128 x, y; over = (int)__builtin_mul_overflow(p, s, &x) | (int)(int)__builtin_mul_overflow(r, q, &y) | (int)__builtin_mul_overflow(q, s, &v); over |= how == 4 ? __builtin_add_overflow(x, y, &u) : __builtin_sub_overflow(x, y, &u); }
        if (over) return x_no(c, VU_E_DATA, "the fraction is too long");
        p = u; q = v; if (q < 0) { p = -p; q = -q; }
    }
    __int128 x = p < 0 ? -p : p, y = q; while (y) { const __int128 z = x % y; x = y; y = z; }
    if (x > 1) { p /= x; q /= x; }
    if (how == 3) { *o = xv_float((double)p / (double)q); return 0; }
    if (p > INT64_MAX || p < -INT64_MAX || q > INT64_MAX) return x_no(c, VU_E_DATA, "the fraction is too long");
    if (how == 1 || how == 2) { *o = xv_int((int64_t)(how == 1 ? p : q)); return 0; }
    char t[64]; const int len = snprintf(t, sizeof t, "%lld/%lld", (long long)p, (long long)q); return xv_copy(c, XV_TEXT, t, (uint64_t)len, o);
}

#define X_NET_FNS \
    {"graph_nodes", 1, 1, 0, XN_NODES, xn_graphs}, {"graph_edges", 1, 1, 0, XN_EDGES, xn_graphs}, {"graph_node_count", 1, 1, 0, XN_COUNT, xn_graphs}, {"graph_edge_count", 1, 1, 0, XN_ECOUNT, xn_graphs}, {"graph_degree", 2, 2, 0, XN_DEGREE, xn_graphs}, {"graph_in_degree", 2, 2, 0, XN_INDEGREE, xn_graphs}, \
    {"graph_out_degree", 2, 2, 0, XN_OUTDEGREE, xn_graphs}, {"graph_neighbors", 2, 3, 0, XN_NEAR, xn_graphs}, {"graph_is_directed", 1, 1, 0, XN_DIRECTED, xn_graphs}, {"graph_is_dag", 1, 1, 0, XN_DAG, xn_graphs}, {"graph_shortest_path", 3, 4, 0, XN_PATH, xn_graphs}, {"graph_bfs", 2, 2, 0, XN_BFS, xn_graphs}, \
    {"graph_dfs", 2, 2, 0, XN_DFS, xn_graphs}, {"graph_topo_sort", 1, 1, 0, XN_TOPO, xn_graphs}, {"graph_connected_components", 1, 1, 0, XN_PARTS, xn_graphs}, {"graph_strong_components", 1, 1, 0, XN_STRONG, xn_graphs}, {"graph_pagerank", 1, 2, 0, XN_RANK, xn_graphs}, {"graph_betweenness", 1, 1, 0, XN_BETWEEN, xn_graphs}, \
    {"graph_subgraph", 2, 2, 0, XN_SUB, xn_graphs}, {"graph_to_adj_matrix", 1, 2, 0, XN_MATRIX, xn_graphs}, \
    {"tree_root", 1, 1, 0, XT_ROOT, xn_trees}, {"tree_parent", 2, 2, 0, XT_PARENT, xn_trees}, {"tree_children", 2, 2, 0, XT_KIDS, xn_trees}, {"tree_ancestors", 2, 2, 0, XT_ANCESTORS, xn_trees}, {"tree_descendants", 2, 2, 0, XT_BELOW, xn_trees}, {"tree_leaves", 1, 2, 0, XT_LEAVES, xn_trees}, {"tree_depth", 2, 2, 0, XT_DEPTH, xn_trees}, \
    {"tree_height", 1, 2, 0, XT_HEIGHT, xn_trees}, {"tree_size", 1, 2, 0, XT_SIZE, xn_trees}, {"tree_lca", 3, 3, 0, XT_LCA, xn_trees}, {"tree_preorder", 1, 1, 0, XT_PRE, xn_trees}, {"tree_postorder", 1, 1, 0, XT_POST, xn_trees}, {"tree_levelorder", 1, 1, 0, XT_LEVEL, xn_trees}, {"tree_path", 2, 2, 0, XT_WAY, xn_trees}, \
    {"tree_subtree", 2, 2, 0, XT_SUBTREE, xn_trees}, {"tree_to_graph", 1, 1, 0, XT_GRAPH, xn_trees}, {"tree_to_json", 1, 1, 0, XT_JSON, xn_trees}, \
    {"machine_states", 1, 1, 0, XM_STATES, xn_machines}, {"machine_events", 1, 1, 0, XM_EVENTS, xn_machines}, {"machine_initial", 1, 1, 0, XM_START, xn_machines}, {"machine_accepting", 1, 1, 0, XM_ACCEPTING, xn_machines}, {"machine_is_deterministic", 1, 1, 0, XM_SURE, xn_machines}, {"machine_reachable_states", 1, 1, 0, XM_REACH, xn_machines}, \
    {"machine_dead_states", 1, 1, 0, XM_DEAD, xn_machines}, {"machine_step", 3, 3, 0, XM_STEP, xn_machines}, {"machine_run", 2, 3, 0, XM_RUN, xn_machines}, {"machine_trace", 2, 3, 0, XM_TRACE, xn_machines}, {"machine_accepts", 2, 3, 0, XM_ACCEPTS, xn_machines}, {"machine_can_reach", 3, 3, 0, XM_CAN, xn_machines}, \
    {"struct_get", 2, 3, 1, XR_GET, xn_record}, {"struct_set", 3, 3, 1, XR_SET, xn_record}, {"struct_values", 1, 1, 0, XR_VALUES, xn_record}, {"struct_pick", 1, -1, 0, XR_PICK, xn_record}, {"struct_omit", 1, -1, 0, XR_OMIT, xn_record}, \
    {"enum_name", 2, 2, 0, 0, xn_enum}, {"enum_value", 2, 2, 0, 1, xn_enum}, {"enum_parse", 2, 2, 0, 2, xn_enum}, \
    {"fraction", 1, 2, 0, 0, xn_fractions}, {"fraction_num", 1, 1, 0, 1, xn_fractions}, {"fraction_den", 1, 1, 0, 2, xn_fractions}, {"fraction_to_float", 1, 1, 0, 3, xn_fractions}, {"fraction_add", 2, 2, 0, 4, xn_fractions}, {"fraction_sub", 2, 2, 0, 5, xn_fractions}, {"fraction_mul", 2, 2, 0, 6, xn_fractions}, {"fraction_div", 2, 2, 0, 7, xn_fractions},
#endif
