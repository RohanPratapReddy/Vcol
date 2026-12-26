/* Graphs (SPEC 19.17), tested as trees.c tests trees, with its tools: random ones there and back in every form, direction and way of input, the edges at single nodes against a count
 * by hand, one bad file for every rule, many damaged ones. The library and the independent checker must give the same verdict.
 *   graphs [HOW_MANY [SEED [PART]]]      PART r: rules, inputs and special ones, t: random ones, l: a large one, d: damaged ones; else all */
#define TREES_NO_MAIN
#pragma GCC diagnostic ignored "-Wunused-function"
#include "trees.c"

typedef struct {
    uint64_t rows, n, m; uint8_t *valid, *mixed, *nval; uint64_t *ne, *ee, *tend; int64_t *s, *d, *start, *nk, *ek, *w, *sid, *did; uint32_t *code; uint8_t *text; uint64_t *me, t; int64_t *mem, *amount, *mid; uint8_t *side;
    W5In nkey, ekey, src, dst, nkind, ekind, nf, ef[2], mf, midc, in; W5GraphIn g;
} GSet;
static void g_free(GSet *g) { void *p[] = {g->valid, g->mixed, g->nval, g->ne, g->ee, g->tend, g->s, g->d, g->start, g->nk, g->ek, g->w, g->sid, g->did, g->code, g->text, g->me, g->mem, g->amount, g->mid, g->side}; for (size_t k = 0; k < sizeof p / sizeof *p; k++) free(p[k]); }
static W5In ints(const char *name, const int64_t *v, uint64_t n) { return (W5In){.name = (const uint8_t *)name, .name_len = (uint32_t)strlen(name), .kind = W5I_NUMBERS, .rows = n, .values = v, .nw = 8, .nk = 'i'}; }
static void g_wide(GSet *g, int ids);
static void g_make(GSet *g, uint64_t rows, uint64_t nodes, uint64_t edges, int given, int form, int way, int sorted) {
    static const uint8_t labels[] = "useritem"; static const uint64_t lends[] = {4, 8};
    memset(g, 0, sizeof *g);
    g->rows = rows; g->valid = malloc(rows + 1); g->ne = malloc(rows * 8 + 8); g->ee = malloc(rows * 8 + 8);
    for (uint64_t r = 0; r < rows; r++) {
        uint64_t n = 1 + rng() % nodes, m = rng() % (edges + 1);
        g->valid[r] = rng() % 7 != 0;
        if (rows == 1) { n = nodes; m = edges; g->valid[r] = 1; }
        if (!g->valid[r] || (rows > 1 && rng() % 8 == 0)) n = m = 0;
        g->ne[r] = g->n += n; g->ee[r] = g->m += m;
    }
    const uint64_t N = g->n, M = g->m, big = N > M ? N : M;
    int64_t **a[] = {&g->s, &g->d, &g->ek, &g->sid, &g->did, &g->w};
    for (int k = 0; k < 6; k++) *a[k] = malloc(M * 8 + 8);
    g->nk = malloc(N * 8 + 8); g->start = malloc((N + rows) * 8 + 8); g->mixed = malloc(M + 1); g->code = malloc(big * 4 + 4); g->text = malloc(N * 8 + 1); g->tend = malloc(N * 8 + 8); g->nval = malloc(N + 1);
    uint64_t tb = 0;
    for (uint64_t v = 0; v < N; v++) { g->nk[v] = (int64_t)((v * 7919) ^ 0x55) - 3000; g->nval[v] = rng() % 5 != 0; if (g->nval[v]) tb += (uint64_t)sprintf((char *)g->text + tb, "v%u", (unsigned)(rng() % 9999)); g->tend[v] = tb; }
    for (uint64_t k = 0; k < big; k++) g->code[k] = (uint32_t)(rng() % 2);
    for (uint64_t r = 0, x = 0, e = 0; r < rows; x = g->ne[r], e = g->ee[r++]) {
        const uint64_t n = g->ne[r] - x, m = g->ee[r] - e;
        int64_t *st = g->start + x + r;
        for (uint64_t v = 0; v <= n; v++) st[v] = 0;
        for (uint64_t k = 0; k < m; k++) st[rng() % n + 1]++;
        for (uint64_t v = 0; v < n; v++) st[v + 1] += st[v];
        for (uint64_t v = 0; v < n; v++) for (int64_t k = st[v]; k < st[v + 1]; k++) { int64_t o = (int64_t)(rng() % n); int c = given == W5G_CSC; g->s[e + (uint64_t)k] = c ? o : (int64_t)v; g->d[e + (uint64_t)k] = c ? (int64_t)v : o; }
        if (given != W5G_CSR && given != W5G_CSC && !sorted) for (uint64_t k = m; k > 1; k--) { uint64_t j = rng() % k; int64_t z = g->s[e + k - 1]; g->s[e + k - 1] = g->s[e + j]; g->s[e + j] = z; }
        if (sorted) for (uint64_t k = 1; k < m; k++) for (uint64_t j = k; j && g->s[e + j] == g->s[e + j - 1] && g->d[e + j] < g->d[e + j - 1]; j--) { int64_t z = g->d[e + j]; g->d[e + j] = g->d[e + j - 1]; g->d[e + j - 1] = z; }
        for (uint64_t k = e; k < e + m; k++) { g->ek[k] = (int64_t)k * 3 + 1; g->w[k] = (int64_t)(rng() % 1000); g->mixed[k] = rng() % 2; g->sid[k] = g->nk[x + (uint64_t)g->s[k]]; g->did[k] = g->nk[x + (uint64_t)g->d[k]]; }
    }
    g->nkey = ints("key", g->nk, N); g->ekey = ints("key", g->ek, M); g->src = ints("s", g->sid, M); g->dst = ints("d", g->did, M); g->ef[0] = ints("w", g->w, M); g->ef[1] = ints("source", g->ek, M);
    g->nkind = (W5In){.name = (const uint8_t *)"kind", .name_len = 4, .kind = W5I_LABELS, .rows = N, .codes = g->code, .lbytes = labels, .lends = lends, .nlevels = 2};
    g->ekind = g->nkind; g->ekind.rows = M;
    g->nf = (W5In){.name = (const uint8_t *)"name", .name_len = 4, .kind = W5I_TEXT, .rows = N, .valid = g->nval, .bytes = g->text, .ends = g->tend};
    g->g = (W5GraphIn){.node_ends = g->ne, .edge_ends = g->ee, .given = given, .source = g->s, .target = g->d, .start = g->start, .other = given == W5G_CSC ? g->s : g->d, .source_id = &g->src, .target_id = &g->dst, .directed = way, .mixed = g->mixed,
                       .form = form, .node_kind = &g->nkind, .node_key = &g->nkey, .node_fields = &g->nf, .n_node_fields = 1, .edge_kind = &g->ekind, .edge_key = &g->ekey, .edge_fields = g->ef, .n_edge_fields = 2};
    g->in = (W5In){.name = (const uint8_t *)"graph", .name_len = 5, .kind = W5I_GRAPH, .rows = rows, .valid = g->valid, .graph = &g->g};
    if (given == W5G_MEMBERS) g_wide(g, sorted);
}
/* the edges get members in place of two ends: none, one, two, many, the same node twice. ids: given by the keys of the nodes */
static void g_wide(GSet *g, int ids) {
    const int way = g->g.directed;
    uint64_t cap = 64;
    g->me = malloc(g->m * 8 + 8); g->mem = malloc(cap * 8);
    for (uint64_t r = 0, a = 0, e = 0; r < g->rows; a = g->ne[r++]) for (; e < g->ee[r]; e++) {
        const uint64_t c = rng() % 9 == 0 ? rng() % 20 : rng() % 4;
        if (g->t + c > cap) g->mem = realloc(g->mem, (cap = cap * 2 + c) * 8);
        for (uint64_t z = 0; z < c; z++) g->mem[g->t++] = (int64_t)(rng() % (g->ne[r] - a));
        g->me[e] = g->t;
    }
    g->side = malloc(g->t + 1); g->amount = malloc(g->t * 8 + 8); g->mid = malloc(g->t * 8 + 8);
    for (uint64_t r = 0, a = 0, e = 0, x = 0; r < g->rows; a = g->ne[r++]) for (; e < g->ee[r]; e++) for (; x < g->me[e]; x++) {
        g->side[x] = way == W5G_UNDIRECTED || (way == W5G_MIXED && !g->mixed[e]) ? 0 : (uint8_t)(rng() % 3);
        g->amount[x] = (int64_t)(rng() % 100); g->mid[x] = g->nk[a + (uint64_t)g->mem[x]];
    }
    g->mf = ints("node", g->amount, g->t); g->midc = ints("m", g->mid, g->t);
    g->g.given = W5G_MEMBERS; g->g.source = g->g.target = NULL; g->g.member_ends = g->me; g->g.member = ids ? NULL : g->mem; g->g.member_id = ids ? &g->midc : NULL; g->g.side = way == W5G_UNDIRECTED ? NULL : g->side;
    g->g.member_fields = &g->mf; g->g.n_member_fields = 1;
    g->g.node_find = rng() % 3 ? W5IDS_AUTO : 1 + (int)(rng() % 2); g->g.edge_find = rng() % 3 ? W5IDS_AUTO : 1 + (int)(rng() % 2);
}
static void g_same(const char *what, const GSet *g, uint64_t start, uint64_t count) {
    W5R *r = w5r_open(path, 0, 0, 2, er, sizeof er);
    W5Graph t;
    CHECK(r && !w5g_read(r, 0, start, count, 1, &t, er, sizeof er), "%s: %s", what, er);
    if (!r) return;
    if (!t.rows) { w5r_close(r); return; }
    const uint64_t n0 = start ? g->ne[start - 1] : 0, e0 = start ? g->ee[start - 1] : 0;
    const int way = g->g.directed;
    int shape = t.rows == count && t.directed == way && (g->g.form == W5G_AUTO || t.form == g->g.form) && t.nodes.nfields == 1 && t.edges.nfields == 2 && t.nodes.has_key && t.edges.has_kind, data = 1, near = 1;
    for (uint64_t q = 0, a = 0, e = 0; shape && q < count; a = t.node_ends[q], e = t.edge_ends[q++]) {
        const uint64_t n = t.node_ends[q] - a, m = t.edge_ends[q] - e;
        shape &= t.node_ends[q] == g->ne[start + q] - n0 && t.edge_ends[q] == g->ee[start + q] - e0 && (!t.valid || t.valid[q] == g->valid[start + q]);
        for (uint64_t v = a; shape && v < a + n; v++) {
            const uint64_t x = v ? t.nodes.fields[0].ends[v - 1] : 0, y = n0 + v ? g->tend[n0 + v - 1] : 0, l = t.nodes.fields[0].ends[v] - x;
            data &= ((int64_t *)t.nodes.key.data)[v] == g->nk[n0 + v] && ((uint32_t *)t.nodes.kind.data)[v] == g->code[n0 + v] && l == g->tend[n0 + v] - y && !memcmp(t.nodes.fields[0].bytes + x, g->text + y, l);
        }
        for (uint64_t k = 0; shape && k < m; k++) {
            const uint64_t o = e0 + e + (t.order ? t.order[e + k] : k);
            int64_t s = g->s[o], d = g->d[o];
            if (s > d && (way == W5G_UNDIRECTED || (way == W5G_MIXED && !g->mixed[o]))) { int64_t z = s; s = d; d = z; }
            shape &= t.source[e + k] == s && t.target[e + k] == d && (!t.mixed || t.mixed[e + k] == g->mixed[o]);
            data &= ((int64_t *)t.edges.key.data)[e + k] == g->ek[o] && ((int64_t *)t.edges.fields[0].data)[e + k] == g->w[o] && ((uint32_t *)t.edges.kind.data)[e + k] == g->code[o];
        }
        for (int z = 0; shape && z < 4 && n; z++) {
            const uint64_t v = rng() % n; const int in = z & 1;
            uint64_t *ed, *ot, c, want = 0, sum = 0;
            const int can = t.form == W5G_BOTH || t.form == (in ? W5G_IN : W5G_OUT);
            for (uint64_t k = 0; k < m; k++) if ((uint64_t)(in ? t.target : t.source)[e + k] == v) want++;
            const int rc = w5g_near(r, 0, start + q, v, in, &ed, &ot, &c, er, sizeof er);
            near &= (rc == 0) == can && (can || strstr(er, "not indexed"));
            if (rc) continue;
            near &= c == want;
            for (uint64_t k = 0; k < c; k++) { near &= ed[k] < m && (uint64_t)(in ? t.target : t.source)[e + ed[k]] == v && (uint64_t)(in ? t.source : t.target)[e + ed[k]] == ot[k] && (!k || ed[k] > ed[k - 1]); sum++; }
            near &= sum == want;
            free(ed); free(ot);
        }
    }
    CHECK(shape && data && near, "%s: shape %d data %d near %d", what, shape, data, near);
    if (t.form == W5G_LIST) CHECK(!t.order, "%s: a list keeps the order", what);
    w5g_free(&t);
    W5Val v;
    int rc = w5r_values(r, 0, start, count, &v, er, sizeof er);
    CHECK(!rc && v.json, "%s: JSON: %s", what, er);
    if (!rc) w5v_free(&v);
    w5r_close(r);
}

/* 4 nodes, edges 0>1 0>2 1>2 2>0 2>3 2>3, as in the layout. both: out 2 3 6 6, target 1 2 2 0 3 3, in 1 2 4 6, back 3 0 1 2 4 5. in: source 2 0 0 1 2 2 */
static void g_small(GSet *g, int form, int way) {
    static const int64_t s[6] = {0, 0, 1, 2, 2, 2}, d[6] = {1, 2, 2, 0, 3, 3}, u[6] = {1, 2, 2, 3, 3, 3};
    g_make(g, 1, 4, 6, W5G_PAIRS, form, way, 0);
    memcpy(g->s, s, sizeof s); memcpy(g->d, way ? u : d, sizeof d); memset(g->mixed, 0, 6);
}
static W5Col *g_part(Hand *h, int table, int role) {                    /* table 0: the graph, 20: nodes, 21: edges */
    uint32_t p = 0;
    if (table) for (uint32_t i = 0; i < h->n; i++) if (h->c[i].parent == 0 && h->c[i].role == table) p = i;
    if (role < 0) return &h->c[p];
    for (uint32_t i = 0; i < h->n; i++) if (h->c[i].parent == p && h->c[i].role == role) return &h->c[i];
    return NULL;
}
static int g_hand(Hand *h, const GSet *g) {
    W5Opt o; w5_options(&o, 3, 100, 0, 0, 1, 0);
    memset(h, 0, sizeof *h);
    if (!(h->b = w5b_build(&g->in, 1, &o, NULL, 0, er, sizeof er))) return -1;
    h->c = w5b_cols(h->b, &h->n); h->s = w5b_spaces(h->b, &h->ns);
    return 0;
}
static void g_rule(const char *what, int form, int way, int how, int table, int role, uint64_t at, uint64_t v, int want) {
    GSet g; Hand h; char why[400];
    g_small(&g, form, way);
    if (g_hand(&h, &g)) { CHECK(0, "%s: %s", what, er); g_free(&g); return; }
    W5Col *c = g_part(&h, table, role);
    if (!c) CHECK(0, "%s: the part is not there", what);
    else {
        if (how == NUMBER) set(c, at, v);
        if (how == ROLE) c->role = (uint8_t)v;
        if (how == TAIL) c->tail[at] = (uint8_t)v;
        if (how == ELEM) { if (v < 0xE0) c->elem = (uint32_t)v; c->dtype = (uint32_t)v; }
        if (hand_write(&h)) CHECK(want == 0, "%s: %s", what, er);
        else { int got = both(what, why); CHECK(got == want, "%s: %s", what, got ? "accepted" : why); }
    }
    w5b_free(h.b); g_free(&g);
}
static void g_rules(void) {
    const int N = W5R_NODES, E = W5R_EDGES, D = W5G_DIRECTED, U = W5G_UNDIRECTED, M = W5G_MIXED;
    for (int f = W5G_LIST; f <= W5G_BOTH; f++) for (int w = 0; w < 3; w++) g_rule("whole", f, w, NOTHING, 0, -1, 0, 0, 1);
    g_rule("source too large", W5G_LIST, D, NUMBER, E, W5R_SOURCE, 1, 4, 0);
    g_rule("target too large", W5G_LIST, D, NUMBER, E, W5R_TARGET, 1, 4, 0);
    g_rule("another target", W5G_LIST, D, NUMBER, E, W5R_TARGET, 1, 3, 1);
    g_rule("undirected, turned round", W5G_LIST, U, NUMBER, E, W5R_SOURCE, 1, 3, 0);
    g_rule("mixed, undirected and turned round", W5G_LIST, M, NUMBER, E, W5R_SOURCE, 1, 3, 0);
    g_rule("direction 2", W5G_LIST, M, NUMBER, E, W5R_DIRECTED, 1, 2, 0);
    g_rule("direction 1", W5G_LIST, M, NUMBER, E, W5R_DIRECTED, 1, 1, 1);
    g_rule("out falls", W5G_OUT, D, NUMBER, N, W5R_OUT, 1, 1, 0);
    g_rule("out does not end", W5G_OUT, D, NUMBER, N, W5R_OUT, 3, 5, 0);
    g_rule("out too large", W5G_OUT, D, NUMBER, N, W5R_OUT, 2, 7, 0);
    g_rule("out, a node more", W5G_OUT, D, NUMBER, N, W5R_OUT, 2, 4, 1);
    g_rule("out: targets fall", W5G_OUT, D, NUMBER, E, W5R_TARGET, 0, 3, 0);
    g_rule("in falls", W5G_IN, D, NUMBER, N, W5R_IN, 1, 0, 0);
    g_rule("in: sources fall", W5G_IN, D, NUMBER, E, W5R_SOURCE, 2, 3, 0);
    g_rule("both: in wrong", W5G_BOTH, D, NUMBER, N, W5R_IN, 0, 2, 0);
    g_rule("both: back twice", W5G_BOTH, D, NUMBER, E, W5R_BACK, 5, 4, 0);
    g_rule("both: back to another", W5G_BOTH, D, NUMBER, E, W5R_BACK, 0, 0, 0);
    g_rule("both: back too large", W5G_BOTH, D, NUMBER, E, W5R_BACK, 5, 6, 0);
    g_rule("both: target without back", W5G_BOTH, D, NUMBER, E, W5R_TARGET, 5, 2, 0);
    g_rule("a node key twice", W5G_LIST, D, NUMBER, N, W5R_KEY, 1, (uint64_t)(int64_t)(0x55 - 3000), 0);
    g_rule("an edge key twice", W5G_LIST, D, NUMBER, E, W5R_KEY, 1, 1, 0);
    g_rule("nodes in no graph", W5G_LIST, U, NUMBER, N, W5R_ENDS, 0, 3, 0);
    g_rule("edges in no graph", W5G_LIST, D, NUMBER, E, W5R_ENDS, 0, 5, 0);
    g_rule("settings: version", W5G_LIST, D, TAIL, 0, -1, 10, '1', 0);
    g_rule("settings: form", W5G_IN, D, TAIL, 0, -1, 22, 'x', 0);
    g_rule("no source", W5G_LIST, D, ROLE, E, W5R_SOURCE, 0, W5R_BACK, 0);
    g_rule("target twice", W5G_LIST, D, ROLE, E, W5R_SOURCE, 0, W5R_TARGET, 0);
    g_rule("a list with ends", W5G_LIST, D, ROLE, N, W5R_KEY, 0, W5R_OUT, 0);
    g_rule("out beside a source", W5G_OUT, D, ROLE, E, W5R_KEY, 0, W5R_SOURCE, 0);
    g_rule("no nodes", W5G_LIST, D, ROLE, N, -1, 0, W5R_EDGES, 0);
    g_rule("nodes as a field", W5G_LIST, D, ROLE, N, -1, 0, W5R_VALUES, 0);
    g_rule("nodes are a tree", W5G_LIST, D, ELEM, N, -1, 0, 0xED, 0);
    g_rule("a table with nodes", W5G_LIST, D, ELEM, 0, -1, 0, 0xEC, 0);
    g_rule("a tree with nodes", W5G_LIST, D, ELEM, 0, -1, 0, 0xED, 0);
}
static void g_refused(const char *what, GSet *g, const char *why) { int rc = put(&g->in, 1, 1); CHECK(rc && strstr(er, why), "%s: %s", what, rc ? er : "accepted"); g_free(g); }
static void g_inputs(void) {
    GSet g;
    g_small(&g, 0, 0); g.s[2] = 4; g_refused("source outside", &g, "edge 2: there is no node 4");
    g_small(&g, 0, 0); g.d[2] = -1; g_refused("target outside", &g, "there is no node -1");
    g_small(&g, 0, 0); g.nk[3] = g.nk[1]; g_refused("node key twice", &g, "node 3: it has the key of node 1");
    g_small(&g, 0, 0); g.ek[3] = g.ek[1]; g_refused("edge key twice", &g, "edge 3: it has the key of edge 1");
    g_small(&g, 0, 0); g.g.given = W5G_IDS; for (int k = 0; k < 6; k++) { g.sid[k] = g.nk[g.s[k]]; g.did[k] = g.nk[g.d[k]]; } g.did[4] = 77; g_refused("unknown id", &g, "edge 4: its target is not the key of a node");
    g_small(&g, 0, 0); g.g.given = W5G_CSR; g.start[4] = 5; g_refused("starts too short", &g, "do not go from 0");
    g_small(&g, 0, 0); g.g.given = W5G_CSR; g.start[0] = 0; g.start[1] = 4; g.start[2] = 3; g.start[3] = 5; g.start[4] = 6; g_refused("starts go back", &g, "go back");
    g_small(&g, 0, 0); g.valid[0] = 0; g_refused("null with nodes", &g, "a null has nodes");
    g_small(&g, 0, 0); g.ef[0].rows = 5; g_refused("field too short", &g, "5 rows for 6 edges");
    g_small(&g, 0, 2); g.g.mixed = NULL; g_refused("mixed without directions", &g, "which of them");
    g_small(&g, 5, 0); g_refused("form 5", &g, "no such form");
    g_small(&g, 0, 0);
    W5Write w = {.level = -1, .safe = 1, .threads = 1, .read_speed = 100, .partition_rows = 1u << 20};
    CHECK(w5_write(path, &g.in, 1, &w, er, sizeof er) && strstr(er, "graphs"), "a safe file with graphs: %s", er);
    g_free(&g);
}
static void g_special(void) {
    GSet g;
    g_small(&g, W5G_BOTH, 0);
    g.g.node_kind = g.g.edge_kind = g.g.edge_key = NULL; g.g.n_node_fields = 0; for (int k = 0; k < 4; k++) g.nk[k] = 10 + k; for (int k = 0; k < 6; k++) g.w[k] = g.ek[k] = k;
    CHECK(!put(&g.in, 1, 3), "small: %s", er); CHECK(both("small", NULL) == 1, "small");
    json("small", "{\"nodes\":[{\"id\":10},{\"id\":11},{\"id\":12},{\"id\":13}],\"edges\":[{\"$source\":10,\"target\":11,\"w\":0,\"source\":0},{\"$source\":10,\"target\":12,\"w\":1,\"source\":1},{\"$source\":11,\"target\":12,\"w\":2,\"source\":2},"
         "{\"$source\":12,\"target\":10,\"w\":3,\"source\":3},{\"$source\":12,\"target\":13,\"w\":4,\"source\":4},{\"$source\":12,\"target\":13,\"w\":5,\"source\":5}],\"directed\":true}");
    g_free(&g);
    g_small(&g, W5G_LIST, 1); g.g.node_kind = g.g.edge_kind = g.g.node_key = g.g.edge_key = NULL; g.g.n_node_fields = g.g.n_edge_fields = 0;      /* only the shape */
    CHECK(!put(&g.in, 1, 3), "bare: %s", er); CHECK(both("bare", NULL) == 1, "bare");
    json("bare", "{\"nodes\":[{},{},{},{}],\"edges\":[{\"source\":0,\"target\":1},{\"source\":0,\"target\":2},{\"source\":1,\"target\":2},{\"source\":2,\"target\":3},{\"source\":2,\"target\":3},{\"source\":2,\"target\":3}],\"directed\":false}");
    g_free(&g);
    for (int f = 1; f < 5; f++) {
        g_make(&g, 0, 1, 1, W5G_PAIRS, f, f % 3, 0); CHECK(!put(&g.in, 1, 3), "no rows: %s", er); CHECK(both("no rows", NULL) == 1, "no rows"); g_free(&g);
        g_make(&g, 1, 5, 0, W5G_PAIRS, f, f % 3, 0); CHECK(!put(&g.in, 1, 3), "no edges: %s", er); CHECK(both("no edges", NULL) == 1, "no edges"); g_same("no edges", &g, 0, 1); g_free(&g);
    }
    /* a graph whose nodes hold a tree each, and a tree whose nodes hold a graph each */
    Set s; set_make(&s, 5, 6, 0, 1, 0, 0);
    g_make(&g, 1, 5, 9, W5G_PAIRS, W5G_BOTH, 0, 0); s.in.name = (const uint8_t *)"inner"; s.in.name_len = 5; g.g.node_fields = &s.in;
    CHECK(!put(&g.in, 1, 3), "trees in a graph: %s", er); CHECK(both("trees in a graph", NULL) == 1, "trees in a graph"); g_free(&g); set_free(&s);
    small(&s, 1, 0, 0, 0, 0); g_make(&g, 6, 5, 9, W5G_PAIRS, W5G_IN, 0, 0); s.t.fields = &g.in; s.t.nfields = 1;
    CHECK(!put(&s.in, 1, 3), "graphs in a tree: %s", er); CHECK(both("graphs in a tree", NULL) == 1, "graphs in a tree"); g_free(&g); set_free(&s);
    /* sorted by another column, from starts; more rows; changes */
    for (int given = 0; given < 4; given++) {
        g_make(&g, 40, 9, 20, given, W5G_BOTH, 0, 0);
        int64_t n[40]; for (int k = 0; k < 40; k++) n[k] = 40 - k;
        W5In two[2] = {g.in, ints("n", n, 40)};
        W5Write w = {.level = 1, .threads = 1, .read_speed = 100, .partition_rows = 1u << 20, .cluster_by = (const uint8_t *)"n", .cluster_len = 1};
        remove(path); CHECK(!w5_write(path, two, 2, &w, er, sizeof er), "clustered: %s", er); CHECK(both("clustered", NULL) == 1, "clustered");
        W5R *r = w5r_open(path, 0, 0, 2, er, sizeof er); W5Graph t;
        if (r && !w5g_read(r, 0, 0, 40, 1, &t, er, sizeof er)) {
            int ok = 1;
            for (int q = 0; q < 40; q++) {
                const int o = 39 - q; const uint64_t e = q ? t.edge_ends[q - 1] : 0, m = t.edge_ends[q] - e, f = o ? g.ee[o - 1] : 0;
                ok &= m == g.ee[o] - f && t.node_ends[q] - (q ? t.node_ends[q - 1] : 0) == g.ne[o] - (o ? g.ne[o - 1] : 0);
                for (uint64_t k = 0; ok && k < m; k++) { const uint64_t x = f + (t.order ? t.order[e + k] : k); ok &= t.source[e + k] == g.s[x] && t.target[e + k] == g.d[x] && ((int64_t *)t.edges.fields[0].data)[e + k] == g.w[x]; }
            }
            CHECK(ok, "clustered: order, given %d", given); w5g_free(&t);
        } else CHECK(0, "clustered: %s", er);
        if (r) w5r_close(r);
        g_free(&g);
    }
    g_make(&g, 30, 9, 20, W5G_PAIRS, W5G_OUT, 0, 0);
    W5Write w = {.level = 1, .threads = 1, .read_speed = 100, .partition_rows = 1u << 20};
    CHECK(!put(&g.in, 1, 1) && !w5_append(path, &g.in, 1, &w, NULL, er, sizeof er), "append: %s", er);
    CHECK(!w5_delete(path, 0, 1, &w, er, sizeof er), "delete: %s", er);
    VuReport rep;
    CHECK(!vu_validate(path, NULL, NULL, &rep, er, sizeof er) && rep.ok && rep.rows == 59, "validate: %s", rep.json.p ? (const char *)rep.json.p : er);
    vu_report_free(&rep); g_free(&g);
}
static W5Col *h_part(Hand *h, int table, int role);
static void g_damaged(uint64_t many) {
    uint64_t taken = 0;
    char why[400], name[60];
    for (uint64_t k = 0; k < many; k++) {
        GSet g; Hand h;
        const int wide = k % 3 == 0;
        g_make(&g, 1 + rng() % 5, 1 + rng() % 12, rng() % 30, wide ? W5G_MEMBERS : W5G_PAIRS, wide ? 1 + 2 * (int)(rng() % 2) : 1 + (int)(rng() % 4), (int)(rng() % 3), 0);
        if (rng() % 2) { g.g.node_kind = NULL; g.g.edge_key = NULL; }
        if (rng() % 3 == 0) g.g.n_edge_fields = g.g.n_node_fields = 0;
        if (g_hand(&h, &g)) { CHECK(0, "%s", er); g_free(&g); continue; }
        const uint32_t nodes = (uint32_t)(g_part(&h, W5R_NODES, -1) - h.c), edges = (uint32_t)(g_part(&h, W5R_EDGES, -1) - h.c), members = wide ? (uint32_t)(h_part(&h, W5R_MEMBERS, -1) - h.c) : edges;
        for (int z = 1 + (int)(rng() % 2); z--;) {
            W5Col *c = &h.c[rng() % h.n];
            for (int q = 0; q < 6 && c->parent != nodes && c->parent != edges && c->parent != members; q++) c = &h.c[rng() % h.n];
            const uint64_t what = rng() % 24;
            if (what == 0) c->role = (uint8_t)(rng() % 34);
            else if (what == 1) { const uint32_t v = (uint32_t)(rng() % h.ns); if (h.s[v].rows <= h.s[c->space].rows && !c->ndims) { c->space = v; c->rows = h.s[v].rows; if (c->has_data) c->data.n = c->rows; } }
            else if (what == 2 && c->tail_len) c->tail[rng() % c->tail_len] ^= (uint8_t)(1u << rng() % 7);
            else if (what == 3) c->nulls = rng() % 2;
            else if (what == 4 && c->parent != W5_NONE) c->parent = (uint32_t)(rng() % (uint64_t)(c - h.c));
            else if (what == 5 && !c->has_data) c->dtype = 0xEA + (uint32_t)(rng() % 5);
            else if (c->has_data && c->data.n) { uint64_t at = rng() % c->data.n, v = get(c, at); set(c, at, rng() % 3 == 0 ? rng() % 30 : rng() % 2 ? v + 1 : v - 1); }
        }
        snprintf(name, sizeof name, "damaged %llu", (unsigned long long)k);
        if (!hand_write(&h)) {
            int got = both(name, why);
            taken += got == 1;
            if (got == 1) { W5R *r = w5r_open(path, 0, 0, 2, er, sizeof er); W5Val v; if (r && !w5r_values(r, 0, 0, w5r_rows(r), &v, er, sizeof er)) w5v_free(&v); if (r) w5r_close(r); }
        }
        w5b_free(h.b); g_free(&g);
    }
    printf("damaged: %llu, still whole graphs: %llu, refused for something else than its graphs: %llu\n", (unsigned long long)many, (unsigned long long)taken, (unsigned long long)others);
}

/* ---------------------------------------------------------------- edges with any number of nodes: SPEC 19.21 */

static void h_same(const char *what, const GSet *g, uint64_t start, uint64_t count) {
    W5R *r = w5r_open(path, 0, 0, 2, er, sizeof er);
    W5Graph t;
    CHECK(r && !w5g_read(r, 0, start, count, 1, &t, er, sizeof er), "%s: %s", what, er);
    if (!r) return;
    if (!t.rows) { w5r_close(r); return; }
    const uint64_t e0 = start ? g->ee[start - 1] : 0, x0 = e0 ? g->me[e0 - 1] : 0;
    int shape = t.rows == count && t.wide && !t.source && !t.target && !t.order && t.directed == g->g.directed && (g->g.form == W5G_AUTO || t.form == g->g.form) && t.members.nfields == 1, near = 1;
    for (uint64_t q = 0, a = 0, e = 0; shape && q < count; a = t.node_ends[q], e = t.edge_ends[q++]) {
        const uint64_t n = t.node_ends[q] - a, m = t.edge_ends[q] - e;
        shape &= n == g->ne[start + q] - (start + q ? g->ne[start + q - 1] : 0) && t.edge_ends[q] == g->ee[start + q] - e0;
        for (uint64_t k = e; shape && k < e + m; k++) {
            shape &= t.member_ends[k] == g->me[e0 + k] - x0 && (!t.mixed || t.mixed[k] == g->mixed[e0 + k]) && ((int64_t *)t.edges.key.data)[k] == g->ek[e0 + k];
            for (uint64_t x = k ? t.member_ends[k - 1] : 0; shape && x < t.member_ends[k]; x++) shape &= t.member[x] == g->mem[x0 + x] && ((int64_t *)t.members.fields[0].data)[x] == g->amount[x0 + x] && (!t.side ? g->g.directed == W5G_UNDIRECTED : t.side[x] == g->side[x0 + x]);
        }
        for (int z = 0; shape && z < 4 && n; z++) {
            const uint64_t v = rng() % n;
            uint64_t *ed, *e2, *ot, c, c2, have = 0; uint8_t *sd;
            const int rc = w5g_touching(r, 0, start + q, v, &ed, &sd, &c, er, sizeof er);
            near &= (rc == 0) == (t.form == W5G_IN) && (!rc || strstr(er, "not indexed"));
            near &= w5g_near(r, 0, start + q, v, 0, &e2, &ot, &c2, er, sizeof er) != 0 && strstr(er, "any number of nodes") != NULL;
            if (rc) continue;
            for (uint64_t k = e; k < e + m; k++) for (uint64_t x = k ? t.member_ends[k - 1] : 0; x < t.member_ends[k]; x++) if ((uint64_t)t.member[x] == v) { near &= have < c && ed[have] == k - e && sd[have] == (t.side ? t.side[x] : 0); have++; }
            near &= have == c;
            free(ed); free(sd);
        }
    }
    for (uint64_t q = 0, e = 0; near && q < count; e = t.edge_ends[q++]) if (t.edge_ends[q] > e) {      /* an edge by its own id */
        const uint64_t k = e + rng() % (t.edge_ends[q] - e); const W5Id id = {NULL, 0, ((int64_t *)t.edges.key.data)[k]};
        near &= w5r_node(r, 0, start + q, 1, &id, er, sizeof er) == (int64_t)(k - e);
    }
    CHECK(shape && near, "%s: shape %d near %d", what, shape, near);
    w5g_free(&t);
    W5Val v;
    int rc = w5r_values(r, 0, start, count, &v, er, sizeof er);
    CHECK(!rc && v.json, "%s: JSON: %s", what, er);
    if (!rc) w5v_free(&v);
    w5r_close(r);
}
/* the example of the layout: {0 1 2} {2 3} {1}: ends 3 5 6, node 0 1 2 2 3 1, in 1 3 5 6, back 0 1 5 2 3 4 */
static void h_small(GSet *g, int form, int way) {
    static const uint64_t ends[3] = {3, 5, 6}; static const int64_t node[6] = {0, 1, 2, 2, 3, 1};
    g_make(g, 1, 4, 3, W5G_PAIRS, form, way, 0);
    memset(g->mixed, 1, 3); g->mixed[2] = 0;
    g_wide(g, 0);
    g->mem = realloc(g->mem, 64); g->side = realloc(g->side, 8); g->amount = realloc(g->amount, 64);
    memcpy(g->me, ends, sizeof ends); memcpy(g->mem, node, sizeof node); g->t = 6; memcpy(g->side, "\1\2\2\0\1\0", 6);
    for (int k = 0; k < 6; k++) g->amount[k] = k;
    g->mf = ints("part", g->amount, 6); g->g.member = g->mem; g->g.side = way == W5G_UNDIRECTED ? NULL : g->side;
}
static W5Col *h_part(Hand *h, int table, int role) {
    if (table != W5R_MEMBERS) return g_part(h, table, role);
    W5Col *m = g_part(h, W5R_EDGES, W5R_MEMBERS);
    if (!m || role < 0) return m;
    for (uint32_t i = 0; i < h->n; i++) if (h->c[i].parent == (uint32_t)(m - h->c) && h->c[i].role == role) return &h->c[i];
    return NULL;
}
static void h_rule(const char *what, int form, int way, int how, int table, int role, uint64_t at, uint64_t v, int want) {
    GSet g; Hand h; char why[400];
    h_small(&g, form, way);
    if (g_hand(&h, &g)) { CHECK(0, "%s: %s", what, er); g_free(&g); return; }
    W5Col *c = h_part(&h, table, role);
    if (!c) CHECK(0, "%s: the part is not there", what);
    else {
        if (how == NUMBER) set(c, at, v);
        if (how == ROLE) c->role = (uint8_t)v;
        if (how == TAIL) c->tail[at] = (uint8_t)v;
        if (how == ELEM) c->dtype = (uint32_t)v;
        if (hand_write(&h)) CHECK(want == 0, "%s: %s", what, er);
        else { int got = both(what, why); CHECK(got == want, "%s: %s", what, got ? "accepted" : why); }
    }
    w5b_free(h.b); g_free(&g);
}
static void h_rules(void) {
    const int N = W5R_NODES, E = W5R_EDGES, T = W5R_MEMBERS, D = W5G_DIRECTED, U = W5G_UNDIRECTED, M = W5G_MIXED;
    for (int f = W5G_LIST; f <= W5G_IN; f += 2) for (int w = 0; w < 3; w++) h_rule("wide", f, w, NOTHING, 0, -1, 0, 0, 1);
    h_rule("member too large", W5G_LIST, D, NUMBER, T, W5R_NODE, 1, 4, 0);
    h_rule("another member", W5G_LIST, D, NUMBER, T, W5R_NODE, 1, 3, 1);
    h_rule("another member, not in back", W5G_IN, D, NUMBER, T, W5R_NODE, 1, 3, 0);
    h_rule("side 3", W5G_LIST, D, NUMBER, T, W5R_SIDE, 1, 3, 0);
    h_rule("another side", W5G_LIST, D, NUMBER, T, W5R_SIDE, 1, 0, 1);
    h_rule("a side without direction", W5G_LIST, M, NUMBER, T, W5R_SIDE, 5, 1, 0);
    h_rule("direction 2", W5G_LIST, M, NUMBER, E, W5R_DIRECTED, 2, 2, 0);
    h_rule("direction 1", W5G_LIST, M, NUMBER, E, W5R_DIRECTED, 2, 1, 1);
    h_rule("in falls", W5G_IN, D, NUMBER, N, W5R_IN, 1, 0, 0);
    h_rule("in too large", W5G_IN, D, NUMBER, N, W5R_IN, 3, 7, 0);
    h_rule("in too small", W5G_IN, D, NUMBER, N, W5R_IN, 3, 5, 0);
    h_rule("in, one more", W5G_IN, D, NUMBER, N, W5R_IN, 0, 2, 0);
    h_rule("back twice", W5G_IN, D, NUMBER, T, W5R_BACK, 1, 5, 0);
    h_rule("back too large", W5G_IN, D, NUMBER, T, W5R_BACK, 5, 6, 0);
    h_rule("back to another", W5G_IN, D, NUMBER, T, W5R_BACK, 0, 1, 0);
    h_rule("members in no edge", W5G_LIST, D, NUMBER, T, W5R_ENDS, 2, 5, 0);
    h_rule("ends of members fall", W5G_LIST, D, NUMBER, T, W5R_ENDS, 1, 2, 0);
    h_rule("another edge", W5G_LIST, D, NUMBER, T, W5R_ENDS, 1, 4, 1);
    h_rule("edges in no graph", W5G_LIST, D, NUMBER, E, W5R_ENDS, 0, 2, 0);
    h_rule("no node", W5G_LIST, U, ROLE, T, W5R_NODE, 0, W5R_SIDE, 0);
    h_rule("side is back", W5G_LIST, D, ROLE, T, W5R_SIDE, 0, W5R_BACK, 0);
    h_rule("node twice", W5G_LIST, D, ROLE, T, W5R_SIDE, 0, W5R_NODE, 0);
    h_rule("members as a field", W5G_LIST, D, ROLE, T, -1, 0, W5R_VALUES, 0);
    h_rule("members are edges", W5G_LIST, D, ROLE, T, -1, 0, W5R_EDGES, 0);
    h_rule("members are a tree", W5G_LIST, D, ELEM, T, -1, 0, 0xED, 0);
    h_rule("hyper: another word", W5G_LIST, D, TAIL, 0, -1, 45, 'x', 0);
    h_rule("a direction it does not have", W5G_LIST, D, ROLE, E, W5R_KEY, 0, W5R_DIRECTED, 0);
    h_rule("a source it does not have", W5G_LIST, D, ROLE, E, W5R_KEY, 0, W5R_SOURCE, 0);
}
static void h_special(void) {
    GSet g;
    h_small(&g, 0, 0); g.mem[4] = 4; g_refused("member outside", &g, "edge 1: a member is no node");
    h_small(&g, 0, 0); g.mem[0] = -1; g_refused("member -1", &g, "edge 0: a member is no node");
    h_small(&g, 0, 0); g.me[1] = 2; g_refused("ends back", &g, "go back");
    h_small(&g, 0, 0); g.side[2] = 3; g_refused("side 3", &g, "edge 0: a side");
    h_small(&g, 0, 2); g.side[5] = 1; g_refused("side without direction", &g, "edge 2: a side");
    h_small(&g, 2, 0); g_refused("form out", &g, "the form list or in");
    h_small(&g, 4, 0); g_refused("form both", &g, "the form list or in");
    h_small(&g, 0, 0); g.g.member_ends = NULL; g_refused("no ends", &g, "where the members");
    h_small(&g, 0, 0); g.g.member = NULL; g_refused("no members", &g, "numbers of nodes, or keys");
    h_small(&g, 0, 0); g.mf.rows = 5; g_refused("field too short", &g, "5 rows for 6 member");
    h_small(&g, W5G_IN, 0);
    g.g.node_kind = g.g.edge_kind = g.g.edge_key = NULL; g.g.n_node_fields = g.g.n_edge_fields = 0; for (int k = 0; k < 4; k++) g.nk[k] = 10 + k;
    CHECK(!put(&g.in, 1, 3), "wide: %s", er); CHECK(both("wide", NULL) == 1, "wide");
    json("wide", "{\"nodes\":[{\"id\":10},{\"id\":11},{\"id\":12},{\"id\":13}],\"edges\":[{\"members\":[{\"node\":10,\"side\":\"source\",\"part\":0},{\"node\":11,\"side\":\"target\",\"part\":1},{\"node\":12,\"side\":\"target\",\"part\":2}]},"
         "{\"members\":[{\"node\":12,\"part\":3},{\"node\":13,\"side\":\"source\",\"part\":4}]},{\"members\":[{\"node\":11,\"part\":5}]}],\"directed\":true,\"hyper\":true}");
    {
        static const uint64_t in[4] = {1, 3, 5, 6}, back[6] = {0, 1, 5, 2, 3, 4};
        W5R *r = w5r_open(path, 0, 0, 2, er, sizeof er); W5Graph t;
        if (r && !w5g_read(r, 0, 0, 1, 1, &t, er, sizeof er)) { CHECK(!memcmp(t.in, in, sizeof in) && !memcmp(t.back, back, sizeof back), "the numbers of the layout"); w5g_free(&t); } else CHECK(0, "%s", er);
        if (r) w5r_close(r);
    }
    g_free(&g);
    for (int f = 1; f < 4; f += 2) {
        g_make(&g, 0, 1, 1, W5G_MEMBERS, f, f - 1, 0); CHECK(!put(&g.in, 1, 3), "no rows: %s", er); CHECK(both("wide, no rows", NULL) == 1, "no rows"); g_free(&g);
        g_make(&g, 1, 5, 0, W5G_MEMBERS, f, f - 1, 0); CHECK(!put(&g.in, 1, 3), "no edges: %s", er); CHECK(both("wide, no edges", NULL) == 1, "no edges"); h_same("wide, no edges", &g, 0, 1); g_free(&g);
    }
}
#ifndef GRAPHS_NO_MAIN
/* edges that others keep as two (w5g_once, w5g_twice), against the definition: a table of all pairs */
static void g_twice(uint64_t k) {
    enum { MOST = 12 };
    const uint64_t n = 1 + rng() % MOST, loops = rng() % 2, wrong = rng() % 4;
    static int64_t s[2 * MOST * MOST + 2], t[2 * MOST * MOST + 2], w[2 * MOST * MOST + 2], x[MOST * MOST], y[MOST * MOST], os[2 * MOST * MOST], ot[2 * MOST * MOST], oe[2 * MOST * MOST];
    uint8_t keep[2 * MOST * MOST + 2], way[MOST * MOST]; int64_t have[MOST][MOST] = {{0}};
    for (uint64_t a = 0; a < n; a++) for (uint64_t b = a + !loops; b < n; b++) if (rng() % 3 == 0) have[a][b] = have[b][a] = 1 + (int64_t)(rng() % 5);
    uint64_t m = 0, q = 0, all = 0;
    for (uint64_t a = 0; a < n; a++) for (uint64_t b = 0; b < n; b++) if (have[a][b]) { s[m] = (int64_t)a; t[m] = (int64_t)b; w[m++] = have[a][b]; }
    int want = m > 0;
    if (m && wrong == 1) { const uint64_t e = rng() % m; if (s[e] != t[e]) { w[e]++; want = 0; } }                                                     /* other data */
    if (m && wrong == 2) { const uint64_t e = rng() % m; if (s[e] != t[e]) want = 0; memmove(s + e, s + e + 1, (m - e - 1) * 8); memmove(t + e, t + e + 1, (m - e - 1) * 8); memmove(w + e, w + e + 1, (m - e - 1) * 8); m--; if (!m) want = 0; }
    if (m > 1 && wrong == 3) { const uint64_t e = rng() % (m - 1); int64_t z = s[e]; s[e] = s[e + 1]; s[e + 1] = z; z = t[e]; t[e] = t[e + 1]; t[e + 1] = z; want = 0; }        /* another order */
    const W5In f = ints("w", w, m);
    CHECK(w5g_once(s, t, m, n, &f, 1, keep, er, sizeof er) == want, "once %llu: not %d", (unsigned long long)k, want);
    if (want) {
        for (uint64_t e = 0; e < m; e++) { CHECK(keep[e] == (s[e] <= t[e]), "once %llu: edge %llu", (unsigned long long)k, (unsigned long long)e); if (keep[e]) { x[q] = s[e]; y[q++] = t[e]; } }
        CHECK(!w5g_twice(x, y, q, n, NULL, os, ot, oe, &all, er, sizeof er) && all == m && !memcmp(os, s, m * 8) && !memcmp(ot, t, m * 8), "twice %llu", (unsigned long long)k);
        for (uint64_t e = 0; e < all; e++) CHECK((x[oe[e]] == s[e] && y[oe[e]] == t[e]) || (x[oe[e]] == t[e] && y[oe[e]] == s[e]), "twice %llu: the number of edge %llu", (unsigned long long)k, (unsigned long long)e);
    }
    /* any edges, some with a direction, also the same more than once */
    q = rng() % (MOST * MOST);
    uint64_t sum = 0, both_ways = 0;
    for (uint64_t e = 0; e < q; e++) { x[e] = (int64_t)(rng() % n); y[e] = (int64_t)(rng() % n); way[e] = rng() % 2; both_ways += 1 + (!way[e] && x[e] != y[e]); }
    CHECK(!w5g_twice(x, y, q, n, way, os, ot, oe, &all, er, sizeof er) && all == both_ways, "mixed %llu", (unsigned long long)k);
    for (uint64_t e = 0; e < all; e++) {
        const int64_t z = oe[e];
        CHECK((os[e] == x[z] && ot[e] == y[z]) || (!way[z] && os[e] == y[z] && ot[e] == x[z]), "mixed %llu: edge %llu", (unsigned long long)k, (unsigned long long)e);
        CHECK(!e || os[e - 1] < os[e] || (os[e - 1] == os[e] && (ot[e - 1] < ot[e] || (ot[e - 1] == ot[e] && oe[e - 1] < oe[e]))), "mixed %llu: order", (unsigned long long)k);
        sum++;
    }
    CHECK(sum == all, "mixed %llu", (unsigned long long)k);
    if (q) { x[rng() % q] = (int64_t)n; CHECK(w5g_twice(x, y, q, n, way, os, ot, oe, &all, er, sizeof er) == -1 && w5g_once(x, y, q, n, NULL, 0, keep, er, sizeof er) == -1, "a node too many"); }
}
int main(int n, char **a) {
    const uint64_t many = n > 1 ? strtoull(a[1], NULL, 0) : 1500;
    const char *of = n > 3 ? a[3] : "rtld";
    if (n > 2) rs = strtoull(a[2], NULL, 0) * 2654435761u + 1;
    snprintf(path, sizeof path, "%s/graphs_%d.vcol", getenv("TMPDIR") ? getenv("TMPDIR") : ".", (int)getpid());
    if (strchr(of, 'r')) { g_rules(); h_rules(); CHECK(!others, "%llu rules that the checker did not see", (unsigned long long)others); g_inputs(); g_special(); h_special(); }
    for (uint64_t k = 0; strchr(of, 't') && k < many * 20; k++) g_twice(k);
    for (uint64_t k = 0; strchr(of, 't') && k < many / 8; k++) {
        GSet g; char what[80];
        g_make(&g, 1 + rng() % 40, 1 + rng() % 30, rng() % 90, W5G_MEMBERS, (int)(k % 3 ? k % 3 * 2 - 1 : 0), (int)(k / 3 % 3), (int)(k % 2));
        snprintf(what, sizeof what, "wide %llu", (unsigned long long)k);
        CHECK(!put(&g.in, 1, k % 7 ? 1 : 9), "%s: %s", what, er);
        CHECK(both(what, NULL) == 1, "%s", what);
        h_same(what, &g, 0, g.rows);
        uint64_t at = rng() % g.rows; h_same(what, &g, at, 1 + rng() % (g.rows - at));
        CHECK(!through_arrow(1 + k % 5 * 7), "%s, through Arrow: %s", what, er);
        CHECK(both(what, NULL) == 1, "%s, through Arrow", what);
        h_same(what, &g, 0, g.rows);
        g_free(&g);
    }
    for (uint64_t k = 0; strchr(of, 't') && k < many / 4; k++) {
        GSet g; char what[80];
        g_make(&g, 1 + rng() % 40, 1 + rng() % 30, rng() % 90, (int)(k % 4), (int)(k / 4 % 5), (int)(k / 20 % 3), k % 7 == 0 && k % 4 == 0);
        snprintf(what, sizeof what, "random %llu", (unsigned long long)k);
        CHECK(!put(&g.in, 1, k % 7 ? 1 : 9), "%s: %s", what, er);
        CHECK(both(what, NULL) == 1, "%s", what);
        g_same(what, &g, 0, g.rows);
        uint64_t at = rng() % g.rows; g_same(what, &g, at, 1 + rng() % (g.rows - at));
        CHECK(!through_arrow(1 + k % 5 * 7), "%s, through Arrow: %s", what, er);
        CHECK(both(what, NULL) == 1, "%s, through Arrow", what);
        g_same(what, &g, 0, g.rows);
        g_free(&g);
    }
    if (strchr(of, 'l')) for (int f = 1; f < 5; f++) { GSet g; g_make(&g, 1, 100000, 400000, W5G_PAIRS, f, f == 1, 0); CHECK(!put(&g.in, 1, 1), "large: %s", er); CHECK(both("large", NULL) == 1, "large"); g_same("large", &g, 0, 1); g_free(&g); }
    if (strchr(of, 'l')) for (int f = 1; f < 4; f += 2) { GSet g; g_make(&g, 1, 100000, 200000, W5G_MEMBERS, f, f - 1, 0); CHECK(!put(&g.in, 1, 1), "large, wide: %s", er); CHECK(both("large, wide", NULL) == 1, "large, wide"); h_same("large, wide", &g, 0, 1); g_free(&g); }
    if (strchr(of, 'd')) g_damaged(many);
    remove(path);
    printf("graphs: %d checks, %d failed\n", good_ + bad_, bad_);
    return bad_ != 0;
}
#endif
