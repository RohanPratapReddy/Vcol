/* utils/graphs/graph.c: graphs as values of a column (SPEC 19.17): from the arrays of a caller to stored columns, and back. Part of vcol.c, which includes it after tree.c;
 * kinds, keys and fields of nodes and edges are handled there (part_...). */
static const char *const GRAPH_FORM[] = {"", "list", "out", "in", "both"}, *const GRAPH_WAY[] = {"true", "false", "\"mixed\""};
static int graph_text(char out[80], int form, int way, int wide) { return snprintf(out, 80, "{\"graph\": 2, \"form\": \"%s\", \"directed\": %s%s}", GRAPH_FORM[form], GRAPH_WAY[way], wide ? ", \"hyper\": true" : ""); }
#define HAS_OUT(f) ((f) == W5G_OUT || (f) == W5G_BOTH)
#define HAS_IN(f) ((f) == W5G_IN || (f) == W5G_BOTH)

/* ---------------------------------------------------------------- writing */

static int graph_ends(W5B *b, const W5In *in, const uint64_t *ends, const char *what, uint64_t *total) {
    const int cl = (int)(in->name_len > 200 ? 200 : in->name_len);
    uint64_t was = 0;
    if (in->rows && !ends) return bld_fail(b, "column '%.*s': no ends of %ss given", cl, in->name, what);
    for (uint64_t r = 0; r < in->rows; r++) {
        if (ends[r] < was) return bld_fail(b, "column '%.*s': the ends of %ss go back", cl, in->name, what);
        if (ends[r] != was && in->valid && !in->valid[r]) return bld_fail(b, "column '%.*s', row %llu: a null has %ss", cl, in->name, (unsigned long long)r, what);
        if (ends[r] - was >= TREE_TOP) return bld_fail(b, "column '%.*s', row %llu: too many %ss", cl, in->name, (unsigned long long)r, what);
        was = ends[r];
    }
    *total = was;
    return 0;
}
/* key a of c against key b of d, in the order of tree_key_cmp */
static int graph_key_cmp(const W5In *c, uint64_t a, const W5In *d, uint64_t b) {
    if (c->kind != W5I_TEXT) return memcmp((const uint8_t *)c->values + 8 * a, (const uint8_t *)d->values + 8 * b, 8);
    uint64_t sa = a ? c->ends[a - 1] : 0, sb = b ? d->ends[b - 1] : 0, la = c->ends[a] - sa, lb = d->ends[b] - sb;
    return la != lb ? (la < lb ? -1 : 1) : la ? memcmp(c->bytes + sa, d->bytes + sb, la) : 0;
}
/* the edges at[0 .. m) in the order of by[edge], those with the same number as they stood. count: room for n + 1, to: for m */
static void graph_sort(uint64_t *at, uint64_t m, const uint64_t *by, uint64_t n, uint64_t *count, uint64_t *to) {
    memset(count, 0, (n + 1) * 8);
    for (uint64_t k = 0; k < m; k++) count[by[k] + 1]++;
    for (uint64_t v = 0; v < n; v++) count[v + 1] += count[v];
    for (uint64_t k = 0; k < m; k++) to[count[by[at[k]]]++] = at[k];
    memcpy(at, to, m * 8);
}

#define GRAPH_NO(...) do { bld_fail(b, __VA_ARGS__); goto out; } while (0)
#define AT_EDGE "column '%.*s', row %llu, edge %llu: "
#define WHERE(e_) cl, in->name, (unsigned long long)r, (unsigned long long)(e_)
/* the nodes a .. a + n that have a key, sorted by it in at; and which of them has the key x of id */
static uint64_t graph_known(const W5In *key, uint64_t a, uint64_t n, uint64_t *at) {
    TreeKeys c = {key};
    uint64_t known = 0;
    for (uint64_t v = 0; v < n; v++) if (!key->valid || key->valid[a + v]) at[known++] = a + v;
    v9_qsort_r(at, known, 8, tree_key_sort, &c);
    return known;
}
static uint64_t graph_who(const W5In *key, const uint64_t *at, uint64_t known, const W5In *id, uint64_t x) {
    uint64_t lo = 0, hi = known;
    if (id->valid && !id->valid[x]) return UINT64_MAX;
    while (lo < hi) { const uint64_t q = lo + (hi - lo) / 2; if (graph_key_cmp(key, at[q], id, x) < 0) lo = q + 1; else hi = q; }
    return lo == known || graph_key_cmp(key, at[lo], id, x) ? UINT64_MAX : at[lo];
}
static int graph_id_like(const W5In *key, const W5In *id, uint64_t rows) { return key && id && id->rows == rows && id->kind == key->kind && (id->kind != W5I_NUMBERS || (id->nw == 8 && id->nk == key->nk)); }
#define PAIRS_NO(...) do { snprintf(err, errlen, __VA_ARGS__); goto out; } while (0)
/* the two ends of every edge, from whatever the caller gave; every number is checked */
static int graph_pairs(const W5In *in, uint64_t *src, uint64_t *dst, char *err, size_t errlen) {
    const W5GraphIn *t = in->graph;
    const int cl = (int)(in->name_len > 200 ? 200 : in->name_len), given = t->given, csr = given == W5G_CSR || given == W5G_CSC;
    uint64_t wide = 0;
    int rc = -1;
    for (uint64_t r = 0; r < in->rows; r++) { const uint64_t n = t->node_ends[r] - (r ? t->node_ends[r - 1] : 0); if (n > wide) wide = n; }
    uint64_t *w1 = (uint64_t *)w5_alloc((wide + 1) * 8);
    for (uint64_t r = 0, a = 0, e = 0; r < in->rows; a = t->node_ends[r], e = t->edge_ends[r++]) {
        const uint64_t n = t->node_ends[r] - a, m = t->edge_ends[r] - e;
        if (csr) {
            const int64_t *st = t->start + a + r;
            if (st[0] || st[n] < 0 || (uint64_t)st[n] != m) PAIRS_NO("column '%.*s', row %llu: the starts of its edges do not go from 0 to their number", cl, in->name, (unsigned long long)r);
            for (uint64_t v = 0; v < n; v++) {
                if (st[v + 1] < st[v] || (uint64_t)st[v + 1] > m) PAIRS_NO("column '%.*s', row %llu, node %llu: the starts of the edges go back", WHERE(v));
                for (int64_t k = st[v]; k < st[v + 1]; k++) (given == W5G_CSR ? src : dst)[e + (uint64_t)k] = v;
            }
        }
        const uint64_t known = given == W5G_IDS ? graph_known(t->node_key, a, n, w1) : 0;
        for (int z = 0; z < 2; z++) {
            const int64_t *g = given == W5G_PAIRS ? (z ? t->target : t->source) : given == (z ? W5G_CSR : W5G_CSC) ? t->other : NULL;
            const W5In *id = given == W5G_IDS ? (z ? t->target_id : t->source_id) : NULL;
            uint64_t *to = (z ? dst : src) + e;
            for (uint64_t k = 0; g && k < m; k++) { if (g[e + k] < 0 || (uint64_t)g[e + k] >= n) PAIRS_NO(AT_EDGE "there is no node %lld", WHERE(k), (long long)g[e + k]); to[k] = (uint64_t)g[e + k]; }
            for (uint64_t k = 0; id && k < m; k++) {
                const uint64_t x = graph_who(t->node_key, w1, known, id, e + k);
                if (x == UINT64_MAX) PAIRS_NO(AT_EDGE "its %s is not the key of a node", WHERE(k), z ? "target" : "source");
                to[k] = x - a;
            }
        }
    }
    rc = 0;
out:
    free(w1);
    return rc;
}
/* edges with any number of nodes: the node of every member; ends, nodes and sides are checked */
static int graph_members(const W5In *in, int64_t *node, char *err, size_t errlen) {
    const W5GraphIn *t = in->graph;
    const int cl = (int)(in->name_len > 200 ? 200 : in->name_len);
    const uint64_t edges = in->rows ? t->edge_ends[in->rows - 1] : 0, total = edges ? t->member_ends[edges - 1] : 0;
    uint64_t wide = 0;
    int rc = -1;
    if (total && !t->member && !graph_id_like(t->node_key, t->member_id, total)) { snprintf(err, errlen, "column '%.*s': the members of edges are numbers of nodes, or keys of nodes of the same type", cl, in->name); return -1; }
    for (uint64_t r = 0; r < in->rows; r++) { const uint64_t n = t->node_ends[r] - (r ? t->node_ends[r - 1] : 0); if (n > wide) wide = n; }
    uint64_t *w1 = (uint64_t *)w5_alloc((wide + 1) * 8);
    for (uint64_t r = 0, a = 0, e = 0, x = 0; r < in->rows; a = t->node_ends[r++]) {
        const uint64_t n = t->node_ends[r] - a, from = e, known = t->member || !total ? 0 : graph_known(t->node_key, a, n, w1);
        for (; e < t->edge_ends[r]; e++) {
            if (t->member_ends[e] < x) PAIRS_NO(AT_EDGE "the ends of the members go back", WHERE(e - from));
            for (; x < t->member_ends[e]; x++) {
                const uint64_t v = t->member ? (uint64_t)t->member[x] : graph_who(t->node_key, w1, known, t->member_id, x);
                if (t->member ? v >= n : v == UINT64_MAX) PAIRS_NO(AT_EDGE "%s", WHERE(e - from), t->member ? "a member is no node of the graph" : "a member is not the key of a node");
                node[x] = (int64_t)(t->member ? v : v - a);
                if (t->side && (t->side[x] > W5G_ARRIVES || (t->side[x] && (t->directed == W5G_UNDIRECTED || (t->directed == W5G_MIXED && !t->mixed[e]))))) PAIRS_NO(AT_EDGE "a side that is none, or a side in an edge without direction", WHERE(e - from));
            }
        }
    }
    rc = 0;
out:
    free(w1);
    return rc;
}
#undef PAIRS_NO
/* the column for them. Their order stays; the form IN adds the way from a node to the members that are it */
static int graph_wide(W5B *b, const W5In *in, const At *at, uint64_t nodes, uint64_t edges) {
    const W5GraphIn *t = in->graph;
    const int cl = (int)(in->name_len > 200 ? 200 : in->name_len), form = t->form == W5G_AUTO ? W5G_LIST : t->form;
    const uint64_t rows = in->rows;
    if (HAS_OUT(form)) return bld_fail(b, "column '%.*s': edges with any number of nodes have the form list or in", cl, in->name);
    if (edges && !t->member_ends) return bld_fail(b, "column '%.*s': it is not said where the members of the edges end", cl, in->name);
    const uint64_t total = edges ? t->member_ends[edges - 1] : 0;
    if (total >= TREE_TOP) return bld_fail(b, "column '%.*s': too many members", cl, in->name);
    if (part_inputs(b, in, "member", NULL, NULL, t->member_fields, t->n_member_fields, total)) return -1;
    int64_t *node = (int64_t *)w5_alloc(total * 8 + 8);
    uint64_t *way = NULL, *arr = NULL, *back = NULL, *counts = NULL, *w1 = NULL;
    int rc = -1;
    if (graph_members(in, node, b->err, b->errlen)) goto out;
    w1 = (uint64_t *)w5_alloc((nodes > edges ? nodes : edges) * 8 + 16);
    for (uint64_t r = 0, a = 0, e = 0; r < rows; a = t->node_ends[r], e = t->edge_ends[r++]) {
        uint64_t x, y;
        if (t->node_key && part_twice(t->node_key, a, t->node_ends[r] - a, w1, &x, &y)) GRAPH_NO("column '%.*s', row %llu, node %llu: it has the key of node %llu", WHERE(y - a), (unsigned long long)(x - a));
        if (t->edge_key && part_twice(t->edge_key, e, t->edge_ends[r] - e, w1, &x, &y)) GRAPH_NO(AT_EDGE "it has the key of edge %llu", WHERE(y - e), (unsigned long long)(x - e));
    }
    if (form == W5G_IN) {
        arr = (uint64_t *)w5_alloc(nodes * 8 + 8); back = (uint64_t *)w5_alloc(total * 8 + 8);
        for (uint64_t r = 0, a = 0, x = 0; r < rows; a = t->node_ends[r++]) {
            const uint64_t n = t->node_ends[r] - a, end = t->edge_ends[r] ? t->member_ends[t->edge_ends[r] - 1] : 0;
            memset(w1, 0, (n + 1) * 8);
            for (uint64_t k = x; k < end; k++) w1[node[k] + 1]++;
            for (uint64_t v = 0; v < n; v++) arr[a + v] = w1[v + 1] += w1[v];
            for (uint64_t k = x; k < end; k++) back[x + w1[node[k]]++] = k - x;
            x = end;
        }
    }
    char text[80];
    Kw kw = {0};
    graph_text(text, form, t->directed, 1);
    kw.tail = text_of(b, text, &kw.tail_len);
    const uint32_t i = add_at(b, at, W5T_GRAPH, NULL, NULL, 0, &kw);
    valid_col(b, i, at->space, in->valid, rows);
    counts = (uint64_t *)w5_alloc((rows > edges ? rows : edges) * 8 + 8);
    way = (uint64_t *)w5_alloc((total > edges ? total : edges) * 8 + 8);
    for (int z = 0; z < 2; z++) {
        const uint64_t *ends = z ? t->edge_ends : t->node_ends;
        At p;
        p.name = z ? kid(b, i, "edges", 5, &p.nl) : kid(b, i, "nodes", 5, &p.nl);
        p.parent = i; p.space = at->space; p.role = z ? W5R_EDGES : W5R_NODES;
        const uint32_t c = add_at(b, &p, W5T_TABLE, NULL, NULL, 0, NULL);
        for (uint64_t r = 0; r < rows; r++) counts[r] = ends[r] - (r ? ends[r - 1] : 0);
        const uint32_t sp = ends_col(b, c, at->space, counts, rows);
        if (!z) {
            if (arr) tree_part(b, c, sp, "in", W5R_IN, arr, nodes);
            if (part_columns(b, c, sp, t->node_kind, t->node_key, t->node_fields, t->n_node_fields, NULL, ends, rows, t->node_find)) goto out;
            continue;
        }
        if (t->directed == W5G_MIXED) { for (uint64_t k = 0; k < edges; k++) way[k] = t->mixed[k] != 0; tree_part(b, c, sp, "directed", W5R_DIRECTED, way, edges); }
        if (part_columns(b, c, sp, t->edge_kind, t->edge_key, t->edge_fields, t->n_edge_fields, NULL, ends, rows, t->edge_find)) goto out;
        p.name = kid(b, c, "members", 7, &p.nl); p.parent = c; p.space = sp; p.role = W5R_MEMBERS;
        const uint32_t m = add_at(b, &p, W5T_TABLE, NULL, NULL, 0, NULL);
        for (uint64_t k = 0; k < edges; k++) counts[k] = t->member_ends[k] - (k ? t->member_ends[k - 1] : 0);
        const uint32_t ms = ends_col(b, m, sp, counts, edges);
        tree_part(b, m, ms, "node", W5R_NODE, (const uint64_t *)node, total);
        if (t->directed != W5G_UNDIRECTED) { for (uint64_t k = 0; k < total; k++) way[k] = t->side ? t->side[k] : 0; tree_part(b, m, ms, "side", W5R_SIDE, way, total); }
        if (back) tree_part(b, m, ms, "back", W5R_BACK, back, total);
        if (part_columns(b, m, ms, NULL, NULL, t->member_fields, t->n_member_fields, NULL, NULL, 0, W5IDS_NEVER)) goto out;
    }
    rc = (int)i;
out:
    free(node); free(way); free(arr); free(back); free(counts); free(w1);
    return rc;
}
static int graph_col(W5B *b, const W5In *in, const At *at) {
    const W5GraphIn *t = in->graph;
    const int cl = (int)(in->name_len > 200 ? 200 : in->name_len);
    const uint64_t rows = in->rows;
    uint64_t nodes = 0, edges = 0, wide = 0;
    if (!t) return bld_fail(b, "column '%.*s': no graphs given", cl, in->name);
    if (graph_ends(b, in, t->node_ends, "node", &nodes) || graph_ends(b, in, t->edge_ends, "edge", &edges)) return -1;
    if (t->form < W5G_AUTO || t->form > W5G_BOTH || t->directed < W5G_DIRECTED || t->directed > W5G_MIXED) return bld_fail(b, "column '%.*s': no such form or direction", cl, in->name);
    if (t->directed == W5G_MIXED && edges && !t->mixed) return bld_fail(b, "column '%.*s': mixed edges need to say which of them are directed", cl, in->name);
    const int given = t->given, csr = given == W5G_CSR || given == W5G_CSC;
    if (given < W5G_PAIRS || given > W5G_MEMBERS || (csr && ((rows && !t->start) || (edges && !t->other))) || (edges && ((given == W5G_PAIRS && (!t->source || !t->target)) || (given == W5G_IDS && (!t->source_id || !t->target_id)))))
        return bld_fail(b, "column '%.*s': it is not said where the edges are", cl, in->name);
    if (part_inputs(b, in, "node", t->node_kind, t->node_key, t->node_fields, t->n_node_fields, nodes) || part_inputs(b, in, "edge", t->edge_kind, t->edge_key, t->edge_fields, t->n_edge_fields, edges)) return -1;
    if (given == W5G_MEMBERS) return graph_wide(b, in, at, nodes, edges);
    for (int z = 0; given == W5G_IDS && z < 2; z++) {
        const W5In *k = z ? t->target_id : t->source_id;
        if (!graph_id_like(t->node_key, k, edges))
            return bld_fail(b, "column '%.*s': the ends of edges must be keys of nodes, of the same type, two for each edge", cl, in->name);
    }

    int rc = -1, moved = 0, form = t->form;
    for (uint64_t r = 0; r < rows; r++) { uint64_t n = t->node_ends[r] - (r ? t->node_ends[r - 1] : 0), m = t->edge_ends[r] - (r ? t->edge_ends[r - 1] : 0); if (n > wide) wide = n; if (m > wide) wide = m; }
    uint64_t *src = (uint64_t *)w5_alloc(edges * 8 + 8), *dst = (uint64_t *)w5_alloc(edges * 8 + 8), *old = (uint64_t *)w5_alloc(edges * 8 + 8), *w1 = (uint64_t *)w5_alloc((wide + 1) * 8), *w2 = (uint64_t *)w5_alloc((wide + 1) * 8);
    uint64_t *out = NULL, *arr = NULL, *back = NULL, *way = NULL, *counts = NULL;
    /* the two ends of every edge */
    if (graph_pairs(in, src, dst, b->err, b->errlen)) goto out;
    for (uint64_t r = 0, a = 0, e = 0; r < rows; a = t->node_ends[r], e = t->edge_ends[r++]) {
        const uint64_t n = t->node_ends[r] - a, m = t->edge_ends[r] - e;
        uint64_t x, y;
        if (t->node_key && part_twice(t->node_key, a, n, w1, &x, &y)) GRAPH_NO("column '%.*s', row %llu, node %llu: it has the key of node %llu", WHERE(y - a), (unsigned long long)(x - a));
        if (t->edge_key && part_twice(t->edge_key, e, m, w1, &x, &y)) GRAPH_NO(AT_EDGE "it has the key of edge %llu", WHERE(y - e), (unsigned long long)(x - e));
        for (uint64_t k = e; k < e + m; k++) if (src[k] > dst[k] && (t->directed == W5G_UNDIRECTED || (t->directed == W5G_MIXED && !t->mixed[k]))) { x = src[k]; src[k] = dst[k]; dst[k] = x; }
    }
    if (form == W5G_AUTO) {
        form = t->directed == W5G_DIRECTED && edges ? W5G_OUT : W5G_LIST;
        for (uint64_t r = 0, e = 0; form == W5G_OUT && r < rows; e = t->edge_ends[r++]) for (uint64_t k = e + 1; k < t->edge_ends[r]; k++) if (src[k] < src[k - 1] || (src[k] == src[k - 1] && dst[k] < dst[k - 1])) { form = W5G_LIST; break; }
    }
    /* their order, and the ways in */
    if (HAS_OUT(form)) out = (uint64_t *)w5_alloc(nodes * 8 + 8);
    if (HAS_IN(form)) arr = (uint64_t *)w5_alloc(nodes * 8 + 8);
    if (form == W5G_BOTH) back = (uint64_t *)w5_alloc(edges * 8 + 8);
    for (uint64_t r = 0, a = 0, e = 0; r < rows; a = t->node_ends[r], e = t->edge_ends[r++]) {
        const uint64_t n = t->node_ends[r] - a, m = t->edge_ends[r] - e;
        uint64_t *o = old + e, *s = src + e, *d = dst + e;
        for (uint64_t k = 0; k < m; k++) o[k] = k;
        if (form != W5G_LIST) {
            graph_sort(o, m, form == W5G_IN ? s : d, n, w1, w2);
            graph_sort(o, m, form == W5G_IN ? d : s, n, w1, w2);
            for (uint64_t k = 0; k < m; k++) { w2[k] = s[o[k]]; moved |= o[k] != k; }
            memcpy(s, w2, m * 8);
            for (uint64_t k = 0; k < m; k++) w2[k] = d[o[k]];
            memcpy(d, w2, m * 8);
        }
        for (int z = 0; z < 2; z++) {
            uint64_t *x = z ? arr : out, *y = z ? d : s, sum = 0;
            if (!x) continue;
            for (uint64_t v = 0; v < n; v++) x[a + v] = 0;
            for (uint64_t k = 0; k < m; k++) x[a + y[k]]++;
            for (uint64_t v = 0; v < n; v++) x[a + v] = sum += x[a + v];
        }
        if (back) { for (uint64_t k = 0; k < m; k++) back[e + k] = k; graph_sort(back + e, m, d, n, w1, w2); }
    }

    char text[80];
    Kw kw = {0};
    graph_text(text, form, t->directed, 0);
    kw.tail = text_of(b, text, &kw.tail_len);
    const uint32_t i = add_at(b, at, W5T_GRAPH, NULL, NULL, 0, &kw);
    valid_col(b, i, at->space, in->valid, rows);
    counts = (uint64_t *)w5_alloc(rows * 8 + 8);
    for (int z = 0; z < 2; z++) {
        const uint64_t *ends = z ? t->edge_ends : t->node_ends;
        At p;
        p.name = z ? kid(b, i, "edges", 5, &p.nl) : kid(b, i, "nodes", 5, &p.nl);
        p.parent = i; p.space = at->space; p.role = z ? W5R_EDGES : W5R_NODES;
        const uint32_t c = add_at(b, &p, W5T_TABLE, NULL, NULL, 0, NULL);
        for (uint64_t r = 0; r < rows; r++) counts[r] = ends[r] - (r ? ends[r - 1] : 0);
        const uint32_t sp = ends_col(b, c, at->space, counts, rows);
        if (!z) {
            if (out) tree_part(b, c, sp, "out", W5R_OUT, out, nodes);
            if (arr) tree_part(b, c, sp, "in", W5R_IN, arr, nodes);
            if (part_columns(b, c, sp, t->node_kind, t->node_key, t->node_fields, t->n_node_fields, NULL, ends, rows, t->node_find)) goto out;
            continue;
        }
        if (!out) tree_part(b, c, sp, "source", W5R_SOURCE, src, edges);
        if (form != W5G_IN) tree_part(b, c, sp, "target", W5R_TARGET, dst, edges);
        if (back) tree_part(b, c, sp, "back", W5R_BACK, back, edges);
        if (moved && !t->forget_order) tree_part(b, c, sp, "order", W5R_ORDER, old, edges);
        for (uint64_t r = 0, e = 0; moved && r < rows; e = ends[r++]) for (uint64_t k = e; k < ends[r]; k++) old[k] += e;      /* rows of all edges */
        if (t->directed == W5G_MIXED) {
            way = (uint64_t *)w5_alloc(edges * 8 + 8);
            for (uint64_t k = 0; k < edges; k++) way[k] = t->mixed[moved ? old[k] : k] != 0;
            tree_part(b, c, sp, "directed", W5R_DIRECTED, way, edges);
        }
        if (part_columns(b, c, sp, t->edge_kind, t->edge_key, t->edge_fields, t->n_edge_fields, moved ? old : NULL, ends, rows, t->edge_find)) goto out;
    }
    rc = (int)i;
out:
    free(src); free(dst); free(old); free(w1); free(w2); free(out); free(arr); free(back); free(way); free(counts);
    return rc;
}
#undef GRAPH_NO
#undef AT_EDGE
#undef WHERE

/* rows o[0 .. n) of the graphs */
static uint64_t *graph_pick_rows(const uint64_t *ends, const uint64_t *o, uint64_t n, W5Keep *k, const uint64_t **newends, uint64_t *total) {
    uint64_t *e = (uint64_t *)kept(k, w5_alloc(n * 8 + 8)), sum = 0, m = 0;
    for (uint64_t r = 0; r < n; r++) e[r] = sum += ends[o[r]] - (o[r] ? ends[o[r] - 1] : 0);
    uint64_t *at = (uint64_t *)kept(k, w5_alloc(sum * 8 + 8));
    for (uint64_t r = 0; r < n; r++) for (uint64_t x = o[r] ? ends[o[r] - 1] : 0; x < ends[o[r]]; x++) at[m++] = x;
    *newends = e; *total = sum;
    return at;
}
static int graph_pick(const W5In *c, const uint64_t *o, uint64_t n, W5In *out, W5Keep *k, char *err, size_t errlen) {
    const W5GraphIn *t = c->graph;
    if (!t || (c->rows && (!t->node_ends || !t->edge_ends))) { snprintf(err, errlen, "no graphs given"); return -1; }
    for (uint64_t r = 1; r < c->rows; r++) if (t->node_ends[r] < t->node_ends[r - 1] || t->edge_ends[r] < t->edge_ends[r - 1]) { snprintf(err, errlen, "ends of graphs go back"); return -1; }
    const uint64_t nodes = c->rows ? t->node_ends[c->rows - 1] : 0, edges = c->rows ? t->edge_ends[c->rows - 1] : 0;
    W5GraphIn *q = (W5GraphIn *)kept(k, w5_alloc(sizeof *q));
    *q = *t;
    uint64_t tn, te;
    const uint64_t *an = graph_pick_rows(t->node_ends, o, n, k, &q->node_ends, &tn), *ae = graph_pick_rows(t->edge_ends, o, n, k, &q->edge_ends, &te);
    q->source = (const int64_t *)perm_fixed(k, t->source, te, 8, ae); q->target = (const int64_t *)perm_fixed(k, t->target, te, 8, ae); q->other = (const int64_t *)perm_fixed(k, t->other, te, 8, ae);
    q->mixed = (const uint8_t *)perm_fixed(k, t->mixed, te, 1, ae);
    if (t->start) {
        int64_t *s = (int64_t *)kept(k, w5_alloc((tn + n) * 8 + 8));
        q->start = s;
        for (uint64_t r = 0; r < n; r++) { const uint64_t a = o[r] ? t->node_ends[o[r] - 1] : 0, m = t->node_ends[o[r]] - a + 1; memcpy(s, t->start + a + o[r], m * 8); s += m; }
    }
    if (t->given == W5G_MEMBERS) {
        uint64_t was = 0, tm;
        if (edges && !t->member_ends) { snprintf(err, errlen, "it is not said where the members of the edges end"); return -1; }
        for (uint64_t e = 0; e < edges; e++) { if (t->member_ends[e] < was) { snprintf(err, errlen, "the ends of the members go back"); return -1; } was = t->member_ends[e]; }
        const uint64_t *am = graph_pick_rows(t->member_ends, ae, te, k, &q->member_ends, &tm);
        q->member = (const int64_t *)perm_fixed(k, t->member, tm, 8, am); q->side = (const uint8_t *)perm_fixed(k, t->side, tm, 1, am);
        W5In *y = (W5In *)kept(k, w5_alloc((t->n_member_fields + 1ull) * sizeof *y));
        for (uint32_t j = 0; j <= t->n_member_fields; j++) {
            const W5In *f = j ? &t->member_fields[j - 1] : t->member_id;
            if (f && f->rows != was) { snprintf(err, errlen, "a column of members has the wrong number of rows"); return -1; }
            if (f && in_pick(f, am, tm, &y[j], k, err, errlen)) return -1;
        }
        q->member_id = t->member_id ? y : NULL; q->member_fields = y + 1;
    }
    const uint32_t many = t->n_node_fields + t->n_edge_fields;
    W5In *x = (W5In *)kept(k, w5_alloc((many + 6ull) * sizeof *x));
    const W5In *one[6] = {t->node_kind, t->node_key, t->edge_kind, t->edge_key, t->source_id, t->target_id};
    for (uint32_t j = 0; j < many + 6; j++) {
        const W5In *f = j < 6 ? one[j] : j - 6 < t->n_node_fields ? &t->node_fields[j - 6] : &t->edge_fields[j - 6 - t->n_node_fields];
        const int node = j < 2 || (j >= 6 && j - 6 < t->n_node_fields);
        if (f && f->rows != (node ? nodes : edges)) { snprintf(err, errlen, "a column of nodes or edges has the wrong number of rows"); return -1; }
        if (f && in_pick(f, node ? an : ae, node ? tn : te, &x[j], k, err, errlen)) return -1;
    }
    q->node_kind = one[0] ? &x[0] : NULL; q->node_key = one[1] ? &x[1] : NULL; q->edge_kind = one[2] ? &x[2] : NULL; q->edge_key = one[3] ? &x[3] : NULL;
    q->source_id = one[4] ? &x[4] : NULL; q->target_id = one[5] ? &x[5] : NULL;
    q->node_fields = x + 6; q->edge_fields = x + 6 + t->n_node_fields;
    out->graph = q;
    return 0;
}

/* ---------------------------------------------------------------- reading */

static int graph_kind_of(const W5R *r, uint32_t i, int *form, int *way, int *wide) {   /* the settings: one of eighteen texts */
    uint32_t n;
    const uint8_t *t = tail_of(r, i, &n);
    for (int f = W5G_LIST; f <= W5G_BOTH; f++) for (int w = 0; w < 6; w++) { char x[80]; if (w > 2 && HAS_OUT(f)) break; int l = graph_text(x, f, w % 3, w > 2); if ((uint32_t)l == n && !memcmp(x, t, n)) { *form = f; *way = w % 3; *wide = w > 2; return 0; } }
    return -1;
}
static int graph_rules(W5R *r, uint32_t i, char *err, size_t errlen) {
    const V5Col *c = &r->c[i];
    int form = 0, way = 0, wide = 0;
    uint32_t by[NROLES];
    const char *bad = NULL;
    if (c->elem || c->rank || graph_kind_of(r, i, &form, &way, &wide)) return rd_fail(err, errlen, "a graph with settings that this program does not know");
    if ((bad = part_rules(r, i, -1, BIT(VALID) | BIT(NODES) | BIT(EDGES), by))) return rd_fail(err, errlen, "%s", bad);
    if (!by[NODES] || !by[EDGES]) return rd_fail(err, errlen, "a graph needs nodes and edges");
    for (int z = 0; z < 2; z++) {
        const uint32_t p = (uint32_t)rd_kid(r, i, z ? EDGES : NODES);
        const int64_t s = tree_space(r, p);
        const uint64_t must = z && wide ? BIT(MEMBERS) | (way == W5G_MIXED ? BIT(DIRECTED) : 0) : z ? (HAS_OUT(form) ? 0 : BIT(SOURCE)) | (form == W5G_IN ? 0 : BIT(TARGET)) | (form == W5G_BOTH ? BIT(BACK) : 0) | (way == W5G_MIXED ? BIT(DIRECTED) : 0)
                                : (HAS_OUT(form) ? BIT(OUTS) : 0) | (HAS_IN(form) ? BIT(INS) : 0);
        if (s < 0 || r->sp[s][0] != c->space) return rd_fail(err, errlen, "a graph without nodes or edges of its own");
        if ((bad = part_rules(r, p, s, PART_DATA | BIT(KEYS) | BIT(ENDS) | must | (z && !wide ? BIT(ORDER) : 0), by))) return rd_fail(err, errlen, "%s", bad);
        for (int q = LINK; q < 64; q++) if ((must >> q & 1) && !by[q]) return rd_fail(err, errlen, "a graph lacks a part of its form");
        if (way == W5G_MIXED && z && r->c[rd_kid(r, p, DIRECTED)].elem != 0x50) return rd_fail(err, errlen, "a bad part of a graph");
        if (!z || !wide) continue;
        const uint32_t m = (uint32_t)rd_kid(r, p, MEMBERS);
        const int64_t ms = tree_space(r, m);
        const uint64_t need = BIT(NODE) | (way == W5G_UNDIRECTED ? 0 : BIT(SIDE)) | (form == W5G_IN ? BIT(BACK) : 0);
        if (ms < 0 || r->sp[ms][0] != (uint64_t)s) return rd_fail(err, errlen, "bad members of the edges of a graph");
        if ((bad = part_rules(r, m, ms, BIT(VALUES) | BIT(ENDS) | need, by))) return rd_fail(err, errlen, "%s", bad);
        for (int q = LINK; q < 64; q++) if ((need >> q & 1) && !by[q]) return rd_fail(err, errlen, "the members of the edges of a graph lack a part");
        if (way != W5G_UNDIRECTED && r->c[rd_kid(r, m, SIDE)].elem != 0x50) return rd_fail(err, errlen, "bad members of the edges of a graph");
    }
    return 0;
}
void w5g_free(W5Graph *g) {
    if (!g) return;
    free(g->valid); free(g->node_ends); free(g->edge_ends); free(g->source); free(g->target); free(g->out); free(g->in); free(g->back); free(g->order); free(g->mixed);
    free(g->member_ends); free(g->member); free(g->side);
    part_free(&g->nodes); part_free(&g->edges); part_free(&g->members);
    memset(g, 0, sizeof *g);
}
/* the rules of SPEC 19.17 for one graph with n nodes and m edges. What the form does not store of source and target is made here. seen: room for m, when there is an order */
static const char *graph_check(const W5Graph *g, uint64_t a, uint64_t n, uint64_t e, uint64_t m, uint8_t *seen) {
    int64_t *s = g->source + e, *d = g->target + e;
    for (int z = 0; z < 2; z++) {
        const uint64_t *x = z ? g->in : g->out;
        uint64_t was = 0;
        if (!x) continue;
        for (uint64_t v = 0; v < n; v++) {
            const uint64_t to = x[a + v];
            if (to < was || to > m) return "the ends of the edges of a graph go back";
            if (!z || g->form == W5G_IN) for (uint64_t k = was; k < to; k++) (z ? d : s)[k] = (int64_t)v;
            was = to;
        }
        if (was != m) return "edges of a graph that belong to no node";
    }
    for (uint64_t k = 0; k < m; k++) {
        if ((uint64_t)s[k] >= n || (uint64_t)d[k] >= n) return "an edge of a graph without a node at its end";
        if (g->mixed && g->mixed[e + k] > 1) return "a direction in a graph that is not 0 or 1";
        if (s[k] > d[k] && (g->directed == W5G_UNDIRECTED || (g->mixed && !g->mixed[e + k]))) return "an undirected edge of a graph with its larger end first";
        if (k && g->out && s[k] == s[k - 1] && d[k] < d[k - 1]) return "the edges of a graph are not sorted";
        if (k && g->form == W5G_IN && d[k] == d[k - 1] && s[k] < s[k - 1]) return "the edges of a graph are not sorted";
    }
    for (uint64_t v = 0, k = 0; g->back && v < n; v++) for (uint64_t first = k; k < g->in[a + v]; k++) {      /* m edges, all different: so every edge once */
        const uint64_t x = g->back[e + k];
        if (x >= m || d[x] != (int64_t)v || (k > first && x <= g->back[e + k - 1])) return "the way back in a graph is wrong";
    }
    if (g->order) {
        memset(seen, 0, m);
        for (uint64_t k = 0; k < m; k++) { const uint64_t x = g->order[e + k]; if (x >= m || seen[x]) return "the old numbers of the edges of a graph are wrong"; seen[x] = 1; }
    }
    return NULL;
}
/* the same for edges with any number of nodes: SPEC 19.21. n nodes from a, edges from .. to with members x .. x + m */
static const char *wide_check(const W5Graph *g, uint64_t a, uint64_t n, uint64_t from, uint64_t to, uint64_t x, uint64_t m) {
    for (uint64_t e = from, k = x; e < to; e++) for (; k < g->member_ends[e]; k++) {
        if ((uint64_t)g->member[k] >= n) return "a member of an edge that is no node of the graph";
        if (g->side && (g->side[k] > W5G_ARRIVES || (g->side[k] && g->mixed && !g->mixed[e]))) return "a side of an edge of a graph that is none";
    }
    for (uint64_t e = from; g->mixed && e < to; e++) if (g->mixed[e] > 1) return "a direction in a graph that is not 0 or 1";
    if (!g->in) return NULL;
    uint64_t was = 0;
    for (uint64_t v = 0; v < n; v++) {
        const uint64_t end = g->in[a + v];
        if (end < was || end > m) return "the ends of the edges of a graph go back";
        for (uint64_t k = was; k < end; k++) { const uint64_t y = g->back[x + k]; if (y >= m || g->member[x + y] != (int64_t)v || (k > was && y <= g->back[x + k - 1])) return "the way back in a graph is wrong"; }
        was = end;
    }
    return was != m ? "members of the edges of a graph that belong to no node" : NULL;
}
static int graph_load(W5R *r, uint32_t i, uint64_t start, uint64_t count, int what, W5Graph *o, char *err, size_t errlen) {
    memset(o, 0, sizeof *o);
    if (start > r->c[i].rows || count > r->c[i].rows - start) return rd_fail(err, errlen, "rows out of range");
    if (graph_kind_of(r, i, &o->form, &o->directed, &o->wide)) return rd_fail(err, errlen, "not a graph");
    const uint32_t part[2] = {(uint32_t)rd_kid(r, i, NODES), (uint32_t)rd_kid(r, i, EDGES)};
    uint64_t first[2] = {0, 0}, total[2] = {0, 0}, most = 0, mfirst = 0, mtotal = 0;
    uint8_t *seen = NULL;
    int bad = 0, rc = -1;
    o->rows = count;
    o->valid = valid_of(r, i, start, count, err, errlen, &bad);
    if (bad) goto out;
    for (int z = 0; z < 2; z++) {
        uint64_t *b, *n, *x = (uint64_t *)xmalloc(count * 8 + 8);
        if (z) o->edge_ends = x; else o->node_ends = x;
        if (spans(r, part[z], start, count, &b, &n, err, errlen)) goto out;
        if (count) first[z] = b[0];
        for (uint64_t q = 0; q < count; q++) {
            if (n[q] >= TREE_TOP || (n[q] && o->valid && !o->valid[q])) bad = 1;
            if (z && n[q] > most) most = n[q];
            x[q] = total[z] += n[q];
        }
        free(b); free(n);
        if (bad) { rd_fail(err, errlen, "a null graph with nodes or edges, or one with too many"); goto out; }
    }
    if (total[0] > default_limit() / 32 || total[1] > default_limit() / 48) { rd_fail(err, errlen, "the graphs are larger than the limit: read fewer rows at once"); goto out; }
    const int M = o->wide ? rd_kid(r, part[1], MEMBERS) : -1;
    if (M >= 0) {
        uint64_t *b, *n;
        o->member_ends = (uint64_t *)xmalloc(total[1] * 8 + 8);
        if (spans(r, (uint32_t)M, first[1], total[1], &b, &n, err, errlen)) goto out;
        if (total[1]) mfirst = b[0];
        for (uint64_t e = 0; e < total[1]; e++) { if (n[e] >= TREE_TOP) bad = 1; o->member_ends[e] = mtotal += n[e]; }
        free(b); free(n);
        if (bad || mtotal > default_limit() / 32) { rd_fail(err, errlen, bad ? "an edge with too many members" : "the graphs are larger than the limit: read fewer rows at once"); goto out; }
        if (!(o->member = (int64_t *)tree_numbers(r, rd_kid(r, (uint32_t)M, NODE), mfirst, mtotal, err, errlen))) goto out;
        if (o->directed != W5G_UNDIRECTED && !(o->side = mtotal ? raw1(r, (uint32_t)rd_kid(r, (uint32_t)M, SIDE), mfirst, mtotal, err, errlen) : (uint8_t *)xmalloc(1))) goto out;
        if (o->form == W5G_IN && !(o->back = tree_numbers(r, rd_kid(r, (uint32_t)M, BACK), mfirst, mtotal, err, errlen))) goto out;
    }
    const struct { int z, role; uint64_t **to; } get[] = {{0, OUTS, &o->out}, {0, INS, &o->in}, {1, SOURCE, (uint64_t **)&o->source}, {1, TARGET, (uint64_t **)&o->target}, {1, BACK, &o->back}, {1, ORDER, &o->order}};
    for (unsigned k = 0; k < sizeof get / sizeof *get; k++) {
        const int c = rd_kid(r, part[get[k].z], get[k].role);
        if (c >= 0) { if (!(*get[k].to = tree_numbers(r, c, first[get[k].z], total[get[k].z], err, errlen))) goto out; }
        else if (!o->wide && (get[k].role == SOURCE || get[k].role == TARGET)) *get[k].to = (uint64_t *)xmalloc(total[1] * 8 + 8);
    }
    if (o->directed == W5G_MIXED && !(o->mixed = total[1] ? raw1(r, (uint32_t)rd_kid(r, part[1], DIRECTED), first[1], total[1], err, errlen) : (uint8_t *)xmalloc(1))) goto out;
    seen = (uint8_t *)xmalloc(most + 1);
    for (uint64_t q = 0, a = 0, e = 0; q < count; a = o->node_ends[q], e = o->edge_ends[q++]) {
        const uint64_t to = o->edge_ends[q], x = o->wide && e ? o->member_ends[e - 1] : 0;
        const char *no = o->wide ? wide_check(o, a, o->node_ends[q] - a, e, to, x, to > e ? o->member_ends[to - 1] - x : 0) : graph_check(o, a, o->node_ends[q] - a, e, to - e, seen);
        if (no) { rd_fail(err, errlen, "%s", no); goto out; }
    }
    for (int z = 0; z < 2; z++) if (part_load(r, part[z], first[z], total[z], z ? o->edge_ends : o->node_ends, count, what, z ? &o->edges : &o->nodes, err, errlen)) goto out;
    if (M >= 0 && part_load(r, (uint32_t)M, mfirst, mtotal, NULL, 0, what & TREE_DATA, &o->members, err, errlen)) goto out;
    rc = 0;
out:
    free(seen);
    if (rc) w5g_free(o);
    return rc;
}
static int graph_named(W5R *r, uint32_t k, char *err, size_t errlen) {
    if (!r || k >= r->nnamed || r->c[r->named[k]].dtype != W5T_GRAPH) { rd_fail(err, errlen, "not a column of graphs"); return -1; }
    return (int)r->named[k];
}
int w5g_read(W5R *r, uint32_t k, uint64_t start, uint64_t count, int with_fields, W5Graph *o, char *err, size_t errlen) {
    memset(o, 0, sizeof *o);
    int i = graph_named(r, k, err, errlen);
    return i < 0 ? -1 : graph_load(r, (uint32_t)i, start, count, with_fields ? TREE_DATA | TREE_NAMES : 0, o, err, errlen);
}
int w5g_near(W5R *r, uint32_t k, uint64_t row, uint64_t node, int incoming, uint64_t **edge, uint64_t **other, uint64_t *n, char *err, size_t errlen) {
    int form, way, wide, rc = -1;
    uint64_t *b = NULL, *len = NULL, *x = NULL, *out = NULL, at[2], many[2];
    *edge = *other = NULL; *n = 0;
    const int i = graph_named(r, k, err, errlen);
    if (i < 0) return -1;
    if (graph_kind_of(r, (uint32_t)i, &form, &way, &wide)) return rd_fail(err, errlen, "not a graph");
    if (wide) return rd_fail(err, errlen, "the edges of these graphs have any number of nodes: ask for the edges that touch a node");
    if (incoming ? !HAS_IN(form) : !HAS_OUT(form)) return rd_fail(err, errlen, "not indexed: a graph in the form '%s' has no list of the edges that %s a node", GRAPH_FORM[form], incoming ? "arrive at" : "leave");
    if (row >= r->c[i].rows) return rd_fail(err, errlen, "rows out of range");
    const uint32_t part[2] = {(uint32_t)rd_kid(r, (uint32_t)i, NODES), (uint32_t)rd_kid(r, (uint32_t)i, EDGES)};
    for (int z = 0; z < 2; z++) {
        if (spans(r, part[z], row, 1, &b, &len, err, errlen)) return -1;
        at[z] = b[0]; many[z] = len[0];
        free(b); free(len);
    }
    if (node >= many[0]) return rd_fail(err, errlen, "the graph has no such node");
    const uint64_t lead = node > 0;
    const int oc = rd_kid(r, part[0], OUTS);
    if (!(x = tree_numbers(r, rd_kid(r, part[0], incoming ? INS : OUTS), at[0] + node - lead, 1 + lead, err, errlen))) return -1;
    const uint64_t from = lead ? x[0] : 0, to = x[lead], m = to - from;
    free(x);
    if (to < from || to > many[1]) return rd_fail(err, errlen, "the ends of the edges of a graph go back");
    if (m > default_limit() / 48) return rd_fail(err, errlen, "the edges at this node are larger than the limit");
    const int far = incoming && form == W5G_BOTH;
    if (far) *edge = tree_numbers(r, rd_kid(r, part[1], BACK), at[1] + from, m, err, errlen);
    else if ((*edge = (uint64_t *)malloc(m * 8 + 8))) for (uint64_t q = 0; q < m; q++) (*edge)[q] = from + q;
    if (!*edge) return far ? -1 : rd_fail(err, errlen, "out of memory");
    if (!far) { if (!(*other = tree_numbers(r, rd_kid(r, part[1], incoming ? SOURCE : TARGET), at[1] + from, m, err, errlen))) goto out; }
    else {                                                             /* the source of an edge: the first node whose edges end behind it */
        const int all = m > 64;
        *other = (uint64_t *)xmalloc(m * 8 + 8);
        if (all && !(out = tree_numbers(r, oc, at[0], many[0], err, errlen))) goto out;
        for (uint64_t q = 0; q < m; q++) {
            uint64_t lo = 0, hi = many[0];
            while (lo < hi) {
                const uint64_t mid = lo + (hi - lo) / 2;
                uint64_t v;
                if (all) v = out[mid]; else { uint64_t *one = tree_numbers(r, oc, at[0] + mid, 1, err, errlen); if (!one) goto out; v = *one; free(one); }
                if (v > (*edge)[q]) hi = mid; else lo = mid + 1;
            }
            (*other)[q] = lo;
        }
    }
    for (uint64_t q = 0; q < m; q++) if ((*other)[q] >= many[0] || (*edge)[q] >= many[1]) { rd_fail(err, errlen, "an edge of a graph without a node at its end"); goto out; }
    *n = m;
    rc = 0;
out:
    free(out);
    if (rc) { free(*edge); free(*other); *edge = *other = NULL; }
    return rc;
}

int w5g_touching(W5R *r, uint32_t k, uint64_t row, uint64_t node, uint64_t **edge, uint8_t **side, uint64_t *n, char *err, size_t errlen) {
    int form, way, wide, rc = -1;
    uint64_t *b = NULL, *len = NULL, *x = NULL, *mem = NULL, *is = NULL, *ends = NULL, at[2], many[2], mfirst = 0, mtotal = 0;
    *edge = NULL; *side = NULL; *n = 0;
    const int i = graph_named(r, k, err, errlen);
    if (i < 0) return -1;
    if (graph_kind_of(r, (uint32_t)i, &form, &way, &wide)) return rd_fail(err, errlen, "not a graph");
    if (!wide || form != W5G_IN) return rd_fail(err, errlen, wide ? "not indexed: a graph in the form 'list' has no list of the edges at a node" : "the edges of these graphs have two ends: ask for those that leave or arrive");
    if (row >= r->c[i].rows) return rd_fail(err, errlen, "rows out of range");
    const uint32_t part[2] = {(uint32_t)rd_kid(r, (uint32_t)i, NODES), (uint32_t)rd_kid(r, (uint32_t)i, EDGES)}, M = (uint32_t)rd_kid(r, part[1], MEMBERS);
    for (int z = 0; z < 2; z++) {
        if (spans(r, part[z], row, 1, &b, &len, err, errlen)) return -1;
        at[z] = b[0]; many[z] = len[0];
        free(b); free(len);
    }
    if (node >= many[0]) return rd_fail(err, errlen, "the graph has no such node");
    if (many[1]) {                                                      /* its members: from the first of its first edge to the last of its last one */
        for (int z = 0; z < 2; z++) {
            if (spans(r, M, at[1] + (z ? many[1] - 1 : 0), 1, &b, &len, err, errlen)) return -1;
            if (z) mtotal = b[0] + len[0] - mfirst; else mfirst = b[0];
            const int back = z && b[0] + len[0] < mfirst;
            free(b); free(len);
            if (back) return rd_fail(err, errlen, "the ends of the edges of a graph go back");
        }
    }
    const uint64_t lead = node > 0;
    if (!(x = tree_numbers(r, rd_kid(r, part[0], INS), at[0] + node - lead, 1 + lead, err, errlen))) return -1;
    const uint64_t from = lead ? x[0] : 0, to = x[lead], m = to - from;
    free(x);
    if (to < from || to > mtotal) return rd_fail(err, errlen, "the ends of the edges of a graph go back");
    if (m > default_limit() / 48) return rd_fail(err, errlen, "the edges at this node are larger than the limit");
    *edge = (uint64_t *)xmalloc(m * 8 + 8); *side = (uint8_t *)xmalloc(m + 1);
    if (!(mem = tree_numbers(r, rd_kid(r, M, BACK), mfirst + from, m, err, errlen))) goto out;
    const int all = m > 64;
    if (all && !(ends = tree_numbers(r, rd_kid(r, M, ENDS), at[1], many[1], err, errlen))) goto out;
    for (uint64_t q = 0; q < m; q++) {
        if (mem[q] >= mtotal) { rd_fail(err, errlen, "the way back in a graph is wrong"); goto out; }
        uint64_t lo = 0, hi = many[1];
        while (lo < hi) {
            const uint64_t mid = lo + (hi - lo) / 2;
            uint64_t v;
            if (all) v = ends[mid]; else { uint64_t *one = tree_numbers(r, rd_kid(r, M, ENDS), at[1] + mid, 1, err, errlen); if (!one) goto out; v = *one; free(one); }
            if (v > mfirst + mem[q]) hi = mid; else lo = mid + 1;
        }
        if (lo >= many[1]) { rd_fail(err, errlen, "the way back in a graph is wrong"); goto out; }
        (*edge)[q] = lo; (*side)[q] = 0;
    }
    /* what stands there: the node must be this one */
    for (int z = 0; z < (way == W5G_UNDIRECTED ? 1 : 2); z++) {
        for (uint64_t q = 0; q < m;) {                                  /* members that follow each other in one read */
            uint64_t e = q + 1;
            while (e < m && mem[e] == mem[e - 1] + 1) e++;
            if (!(is = tree_numbers(r, rd_kid(r, M, z ? SIDE : NODE), mfirst + mem[q], e - q, err, errlen))) goto out;
            for (uint64_t y = q; y < e; y++) {
                if (z ? is[y - q] > W5G_ARRIVES : is[y - q] != node) { rd_fail(err, errlen, "the way back in a graph is wrong"); goto out; }
                if (z) (*side)[y] = (uint8_t)is[y - q];
            }
            free(is); is = NULL;
            q = e;
        }
    }
    *n = m;
    rc = 0;
out:
    free(mem); free(is); free(ends);
    if (rc) { free(*edge); free(*side); *edge = NULL; *side = NULL; }
    return rc;
}

/* every graph of the file with its fields, in pieces of about a million nodes and edges; and the number of nulls */
static int graphs_verify(W5R *r, char *err, size_t errlen) {
    for (uint32_t i = 0; i < r->ncol; i++) {
        if (r->c[i].dtype != W5T_GRAPH) continue;
        const uint32_t part[2] = {(uint32_t)rd_kid(r, i, NODES), (uint32_t)rd_kid(r, i, EDGES)};
        uint64_t nulls = 0, end[2] = {0, 0}, members = 0;
        for (uint64_t at = 0; at < r->c[i].rows;) {
            uint64_t *b[2] = {NULL, NULL}, *n[2] = {NULL, NULL}, m = r->c[i].rows - at < 65536 ? r->c[i].rows - at : 65536;
            int rc = spans(r, part[0], at, m, &b[0], &n[0], err, errlen);
            if (!rc) rc = spans(r, part[1], at, m, &b[1], &n[1], err, errlen);
            for (uint64_t q = 0; !rc && q < m;) {
                uint64_t z = q, sum = 0;
                while (z < m && (z == q || sum + n[0][z] + n[1][z] <= 1u << 20)) { sum += n[0][z] + n[1][z]; z++; }
                W5Graph g;
                rc = graph_load(r, i, at + q, z - q, TREE_DATA | TREE_NAMES | TREE_ALL, &g, err, errlen);
                if (!rc) { for (uint64_t x = 0; g.valid && x < z - q; x++) nulls += !g.valid[x]; if (g.wide && sum && g.edge_ends[z - q - 1]) members += g.member_ends[g.edge_ends[z - q - 1] - 1]; w5g_free(&g); }
                q = z;
            }
            for (int z = 0; z < 2; z++) { if (!rc) end[z] = b[z][m - 1] + n[z][m - 1]; free(b[z]); free(n[z]); }
            if (rc) return -1;
            at += m;
        }
        for (int z = 0; z < 2; z++) if (end[z] != r->sp[tree_space(r, part[z])][1]) return rd_fail(err, errlen, "nodes or edges that are in no graph");
        const int M = rd_kid(r, part[1], MEMBERS);
        if (M >= 0 && members != r->sp[tree_space(r, (uint32_t)M)][1]) return rd_fail(err, errlen, "members of the edges of a graph that are in no edge");
        if (nulls != r->c[i].nulls) return rd_fail(err, errlen, "wrong null count of a column of graphs");
        if (ids_verify(r, part[0], err, errlen) || ids_verify(r, part[1], err, errlen)) return -1;
    }
    return 0;
}

/* {"nodes": [{"kind": .., "id": .., fields ..}], "edges": [{"source": .., "target": .., "kind": .., "id": .., "directed": .., fields ..}], "directed": ..}. The ends of an edge are ids
 * when every node of the graph has one, else numbers of nodes, from 0 */
static int graph_json(W5R *r, uint32_t i, uint64_t start, uint64_t count, W5Val *o, char *err, size_t errlen) {
    W5Graph g;
    if (graph_load(r, i, start, count, TREE_DATA | TREE_NAMES, &g, err, errlen)) return -1;
    WJBuf out = {0};
    uint64_t *ends = (uint64_t *)xmalloc(count * 8 + 8);
    int rc = 0;
    text_uniform = r->f->uniform;
    for (uint64_t q = 0, a = 0, e = 0; q < count && !rc; a = g.node_ends[q], e = g.edge_ends[q++]) {
        const uint64_t n = g.node_ends[q] - a, m = g.edge_ends[q] - e;
        int ids = g.nodes.has_key;
        if (g.valid && !g.valid[q]) { ends[q] = out.n; continue; }
        for (uint64_t k = 0; ids && g.nodes.key.valid && k < n; k++) ids = g.nodes.key.valid[a + k];
        wjb_put(&out, "{\"nodes\":[", 10);
        for (uint64_t k = 0; k < n; k++) {
            int any = 0;
            wjb_put(&out, k ? ",{" : "{", k ? 2 : 1);
            rc |= part_json_names(&out, &any, &g.nodes, a + k) | part_json_fields(&out, &any, &g.nodes, a + k);
            wjb_put(&out, "}", 1);
        }
        wjb_put(&out, "],\"edges\":[", 11);
        for (uint64_t k = 0; k < m; k++) {
            int any = 0;
            wjb_put(&out, k ? ",{" : "{", k ? 2 : 1);
            for (int z = 0; z < 2 && !g.wide; z++) {
                const uint64_t v = (uint64_t)(z ? g.target : g.source)[e + k];
                tree_member(&out, &any, &g.edges, z ? "target" : "source");
                if (ids) rc |= w5v_json(&g.nodes.key, a + v, 0, &out); else tree_number(&out, v);
            }
            rc |= part_json_names(&out, &any, &g.edges, e + k);
            if (g.mixed || text_uniform) { tree_member(&out, &any, &g.edges, "directed"); if (g.mixed ? g.mixed[e + k] : g.directed == W5G_DIRECTED) wjb_put(&out, "true", 4); else wjb_put(&out, "false", 5); }
            rc |= part_json_fields(&out, &any, &g.edges, e + k);
            if (g.wide) {
                static const char *const sides[] = {"", "\"source\"", "\"target\""};
                tree_member(&out, &any, &g.edges, "members");
                wjb_put(&out, "[", 1);
                for (uint64_t x = e + k ? g.member_ends[e + k - 1] : 0, x0 = x; x < g.member_ends[e + k]; x++) {
                    int more = 0;
                    wjb_put(&out, x > x0 ? ",{" : "{", x > x0 ? 2 : 1);
                    tree_member(&out, &more, &g.members, "node");
                    if (ids) rc |= w5v_json(&g.nodes.key, a + (uint64_t)g.member[x], 0, &out); else tree_number(&out, (uint64_t)g.member[x]);
                    if (g.side && g.side[x]) { tree_member(&out, &more, &g.members, "side"); wjb_put(&out, sides[g.side[x]], strlen(sides[g.side[x]])); }
                    rc |= part_json_fields(&out, &more, &g.members, x);
                    wjb_put(&out, "}", 1);
                }
                wjb_put(&out, "]", 1);
            }
            wjb_put(&out, "}", 1);
        }
        if (text_uniform) { wjb_put(&out, "]}", 2); ends[q] = out.n; continue; }      /* a segment without an edge does not know of the others */
        wjb_put(&out, "],\"directed\":", 13); wjb_put(&out, GRAPH_WAY[g.directed], strlen(GRAPH_WAY[g.directed])); if (g.wide) wjb_put(&out, ",\"hyper\":true", 13); wjb_put(&out, "}", 1);
        ends[q] = out.n;
    }
    text_uniform = 0;
    if (rc) { rd_fail(err, errlen, "a value JSON cannot hold"); free(out.p); free(ends); }
    else { o->kind = W5V_BYTES; o->json = 1; o->rows = count; o->ends = ends; o->bytes = out.p ? out.p : (uint8_t *)xmalloc(1); }
    w5g_free(&g);
    return rc ? -1 : 0;
}
#undef HAS_OUT
#undef HAS_IN

/* ---- edges without direction that others keep as two */

/* do rows a and b of a field hold the same? Types that nobody gives here: no */
static int once_same(const W5In *c, uint64_t a, uint64_t b) {
    if (c->valid && c->valid[a] != c->valid[b]) return 0;
    if (c->valid && !c->valid[a]) return 1;
    const uint8_t *v = (const uint8_t *)c->values; uint64_t w = 8;
    switch (c->kind) {
    case W5I_NUMBERS: w = (uint64_t)c->nw; break;
    case W5I_DATETIME: case W5I_DECIMAL: break;
    case W5I_LABELS: v = (const uint8_t *)c->codes; w = 4; break;
    case W5I_ARRAY:
        if (!c->arr.shape) return 0;
        v = (const uint8_t *)c->arr.data; w = (uint64_t)c->arr.ew;
        for (uint32_t k = 0; k < c->arr.ndim; k++) w *= c->arr.shape[k];
        break;
    case W5I_TEXT: case W5I_DOCS: {
        const uint64_t p = a ? c->ends[a - 1] : 0, q = b ? c->ends[b - 1] : 0, n = c->ends[a] - p;
        return c->ends[b] - q == n && (!n || !memcmp(c->bytes + p, c->bytes + q, n));
    }
    default: return 0;
    }
    return !memcmp(v + a * w, v + b * w, w);
}
int w5g_once(const int64_t *s, const int64_t *t, uint64_t m, uint64_t nodes, const W5In *f, uint32_t nf, uint8_t *keep, char *err, size_t errlen) {
    for (uint64_t e = 0; e < m; e++) if (s[e] < 0 || t[e] < 0 || (uint64_t)s[e] >= nodes || (uint64_t)t[e] >= nodes) return rd_fail(err, errlen, "edge %llu: a node that is not there", (unsigned long long)e);
    if (!m) return 0;
    for (uint64_t e = 1; e < m; e++) if (s[e] < s[e - 1] || (s[e] == s[e - 1] && t[e] <= t[e - 1])) return 0;
    uint64_t *next = (uint64_t *)malloc((size_t)(nodes + 1) * 8);      /* of every node: its first edge whose other way was not met yet */
    if (!next) return rd_fail(err, errlen, "out of memory");
    for (uint64_t v = 0, e = 0; v <= nodes; v++) { while (e < m && (uint64_t)s[e] < v) e++; next[v] = e; }
    int same = 1;
    for (uint64_t e = 0; e < m && same; e++) {                          /* sources ascend, so the other ways at a node are met in their order */
        const uint64_t o = next[t[e]]++;
        same = o < m && s[o] == t[e] && t[o] == s[e];
        for (uint32_t k = 0; same && s[e] < t[e] && k < nf; k++) same = once_same(&f[k], e, o);
        keep[e] = s[e] <= t[e];
    }
    free(next);
    return same;
}
int w5g_twice(const int64_t *s, const int64_t *t, uint64_t m, uint64_t nodes, const uint8_t *directed, int64_t *os, int64_t *ot, int64_t *oe, uint64_t *n, char *err, size_t errlen) {
    uint64_t all = 0;
    for (uint64_t e = 0; e < m; e++) {
        if (s[e] < 0 || t[e] < 0 || (uint64_t)s[e] >= nodes || (uint64_t)t[e] >= nodes) return rd_fail(err, errlen, "edge %llu: a node that is not there", (unsigned long long)e);
        all += 1 + (s[e] != t[e] && !(directed && directed[e]));
    }
    *n = all;
    if (!all) return 0;
    uint64_t *at = (uint64_t *)malloc((size_t)(nodes + 1) * 8);
    int64_t *x = (int64_t *)malloc((size_t)all * 8);                    /* 2 e: as it is, 2 e + 1: the other way */
    if (!at || !x) { free(at); free(x); return rd_fail(err, errlen, "out of memory"); }
#define ONE_WAY(from, to) ((x_) & 1 ? (to)[x_ >> 1] : (from)[x_ >> 1])
    uint64_t k = 0;
    for (uint64_t e = 0; e < m; e++) { oe[k++] = (int64_t)(2 * e); if (s[e] != t[e] && !(directed && directed[e])) oe[k++] = (int64_t)(2 * e + 1); }
    for (int by = 0; by < 2; by++) {                                    /* by target, then by source; each keeps the order it finds */
        const int64_t *from = by ? x : oe; int64_t *to = by ? oe : x;
        const int64_t *a = by ? s : t, *b = by ? t : s;
        memset(at, 0, (size_t)(nodes + 1) * 8);
        for (uint64_t q = 0; q < all; q++) { const int64_t x_ = from[q]; at[ONE_WAY(a, b) + 1]++; }
        for (uint64_t v = 0; v < nodes; v++) at[v + 1] += at[v];
        for (uint64_t q = 0; q < all; q++) { const int64_t x_ = from[q]; to[at[ONE_WAY(a, b)]++] = x_; }
    }
    for (uint64_t q = 0; q < all; q++) { const int64_t x_ = oe[q]; os[q] = ONE_WAY(s, t); ot[q] = ONE_WAY(t, s); oe[q] = x_ >> 1; }
#undef ONE_WAY
    free(at); free(x);
    return 0;
}
