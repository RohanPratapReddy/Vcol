/* table/nested.c: trees, graphs and state machines when a table is changed or written again. Their values are JSON for people; written again they are the arrays the caller once gave,
 * with every type, in the order of the caller. Here: rows of a file -> the input of the writer, rows of several inputs one after the other, and whether two columns go together.
 * Part of vcol.c, which includes it after edit.c and versioning.c. */

static int nested_type(uint32_t d) { return (d >= W5T_TREE && d <= W5T_CODE) || W5T_IS_STRUCT(d); }
static int struct_kind(int k) { return k == W5I_STRUCT || k == W5I_COMPLEX || k == W5I_FRACTION; }
static int nested_kind(int k) { return k == W5I_TREE || k == W5I_GRAPH || k == W5I_MACHINE || k == W5I_CODE || struct_kind(k); }
static int struct_in(W5R *r, uint32_t i, uint64_t at, uint64_t n, W5In *o, W5Keep *k, char *err, size_t errlen);      /* table/structs.c */
static int struct_fits(W5R *a, uint32_t i, W5R *b, uint32_t j, char *err, size_t errlen);
static int native_rows(W5R *r, uint32_t i, uint64_t at, uint64_t n, W5In *o, W5Keep *k, char *err, size_t errlen);

/* ---------------------------------------------------------------- from a file */

/* rows [at, at + n) of stored column i, of any type, as input with its own name */
static int stored_in(W5R *r, uint32_t i, uint64_t at, uint64_t n, W5In *o, W5Keep *k, char *err, size_t errlen) {
    uint32_t nl; const uint8_t *nm = label_of(r, i, &nl);
    int rc;
    if (nested_type(r->c[i].dtype)) rc = native_rows(r, i, at, n, o, k, err, errlen);
    else {
        W5Val v;
        if (rd_values(r, i, at, n, &v, err, errlen)) return -1;
        rc = val_in_at(r, i, &v, o, k, err, errlen);
        w5v_free(&v);
    }
    o->name = (const uint8_t *)kdup(k, nm, nl); o->name_len = nl;
    return rc;
}
/* order: the number every stored row had, in each of the rows with these ends -> for every row the caller gave, the stored row it is. NULL: they never moved */
static uint64_t *way_back(const uint64_t *ends, uint64_t rows, const uint64_t *order, W5Keep *k) {
    if (!order) return NULL;
    const uint64_t total = rows ? ends[rows - 1] : 0;
    uint64_t *p = (uint64_t *)kalloc(k, total * 8 + 8);
    for (uint64_t q = 0, a = 0; q < rows; a = ends[q++]) for (uint64_t j = a; j < ends[q]; j++) p[a + order[j]] = j;
    return p;
}
/* the child of table t with this role, or NULL in *o; back: see above */
static int child_in(W5R *r, int t, int role, uint64_t first, uint64_t n, const uint64_t *back, const W5In **o, W5Keep *k, char *err, size_t errlen) {
    const int c = t < 0 ? -1 : rd_kid(r, (uint32_t)t, role);
    *o = NULL;
    if (c < 0) return 0;
    W5In *x = (W5In *)kalloc(k, 2 * sizeof *x);
    if (stored_in(r, (uint32_t)c, first, n, &x[0], k, err, errlen)) return -1;
    if (back && in_pick(&x[0], back, n, &x[1], k, err, errlen)) return -1;
    *o = &x[back != NULL];
    return 0;
}
static int fields_in(W5R *r, int t, uint64_t first, uint64_t n, const uint64_t *back, const W5In **o, uint32_t *many, W5Keep *k, char *err, size_t errlen) {
    *o = NULL; *many = 0;
    if (t < 0) return 0;
    const uint32_t nk = r->kstart[t + 1] - r->kstart[t];
    W5In *x = (W5In *)kalloc(k, (nk + 1) * sizeof *x);
    for (uint32_t q = 0; q < nk; q++) {
        const uint32_t j = r->kids[r->kstart[t] + q];
        W5In y;
        if (r->c[j].role != VALUES) continue;
        if (stored_in(r, j, first, n, &y, k, err, errlen)) return -1;
        if (!back) x[*many] = y; else if (in_pick(&y, back, n, &x[*many], k, err, errlen)) return -1;
        ++*many;
    }
    *o = x;
    return 0;
}
static int first_of(W5R *r, int t, uint64_t at, uint64_t n, uint64_t *first, char *err, size_t errlen) {
    uint64_t *b, *m;
    *first = 0;
    if (t < 0 || !n) return 0;
    if (spans(r, (uint32_t)t, at, 1, &b, &m, err, errlen)) return -1;
    *first = b[0];
    free(b); free(m);
    return 0;
}
/* an array turned back; NULL stays NULL */
static const void *back_to(const void *p, const uint64_t *back, uint64_t n, uint64_t w, W5Keep *k) { return !p ? NULL : back ? perm_fixed(k, p, n, w, back) : kdup(k, p, n * w); }

/* the index that a column has, so that a change keeps it */
static int ids_kind(const W5R *r, int t) { uint32_t tl; const int x = t < 0 ? -1 : rd_kid(r, (uint32_t)t, KEYS); return x < 0 ? W5IDS_AUTO : tail_of(r, (uint32_t)x, &tl)[17] ? W5IDS_ALL : W5IDS_ROW; }
static int tree_in(W5R *r, uint32_t i, uint64_t at, uint64_t n, W5In *o, W5Keep *k, char *err, size_t errlen) {
    W5Tree t;
    uint64_t first;
    if (first_of(r, (int)i, at, n, &first, err, errlen) || tree_load(r, i, at, n, 0, &t, err, errlen)) return -1;
    W5TreeIn *q = (W5TreeIn *)kalloc(k, sizeof *q);
    memset(q, 0, sizeof *q);
    const uint64_t total = n ? t.ends[n - 1] : 0;
    const uint64_t *back = way_back(t.ends, n, t.order, k);
    int64_t *p = (int64_t *)kalloc(k, total * 8 + 8);
    for (uint64_t g = 0, a = 0; g < n; a = t.ends[g++]) for (uint64_t j = a; j < t.ends[g]; j++) {
        const int64_t x = t.parent[j];
        if (t.order) p[a + t.order[j]] = x < 0 ? -1 : (int64_t)t.order[a + (uint64_t)x]; else p[j] = x;
    }
    q->given = W5TREE_PARENT; q->parent = p; q->slot = (const uint64_t *)back_to(t.slot, back, total, 8, k);
    q->bfs = t.bfs; q->many = t.many; q->find = ids_kind(r, (int)i);
    q->structure = rd_kid(r, i, LINK) >= 0 ? W5TREE_LINK : W5TREE_LEVELS; q->reach = rd_kid(r, i, REACH) >= 0 ? 1 : -1;
    o->kind = W5I_TREE; o->rows = n; o->tree = q; o->ends = (const uint64_t *)kdup(k, t.ends, n * 8); o->valid = t.valid ? (const uint8_t *)kdup(k, t.valid, n) : NULL;
    w5t_free(&t);
    return child_in(r, (int)i, KIND, first, total, back, &q->kind, k, err, errlen) || child_in(r, (int)i, KEY, first, total, back, &q->key, k, err, errlen)
        || fields_in(r, (int)i, first, total, back, &q->fields, &q->nfields, k, err, errlen) ? -1 : 0;
}
static int graph_in(W5R *r, uint32_t i, uint64_t at, uint64_t n, W5In *o, W5Keep *k, char *err, size_t errlen) {
    W5Graph g;
    uint64_t first[2];
    const int V = rd_kid(r, i, NODES), E = rd_kid(r, i, EDGES);
    if (first_of(r, V, at, n, &first[0], err, errlen) || first_of(r, E, at, n, &first[1], err, errlen) || graph_load(r, i, at, n, 0, &g, err, errlen)) return -1;
    W5GraphIn *q = (W5GraphIn *)kalloc(k, sizeof *q);
    memset(q, 0, sizeof *q);
    const uint64_t nodes = n ? g.node_ends[n - 1] : 0, edges = n ? g.edge_ends[n - 1] : 0;
    const uint64_t *back = way_back(g.edge_ends, n, g.order, k);
    const int M = g.wide ? rd_kid(r, E, MEMBERS) : -1;
    uint64_t mfirst = 0, members = 0;
    if (M >= 0) {
        if (first_of(r, M, first[1], edges, &mfirst, err, errlen)) { w5g_free(&g); return -1; }
        members = edges ? g.member_ends[edges - 1] : 0;
        q->member_ends = (const uint64_t *)kdup(k, g.member_ends, edges * 8); q->member = (const int64_t *)kdup(k, g.member, members * 8); q->side = g.side ? (const uint8_t *)kdup(k, g.side, members) : NULL;
    }
    q->given = M >= 0 ? W5G_MEMBERS : W5G_PAIRS; q->form = g.form; q->directed = g.directed; q->node_find = ids_kind(r, V); q->edge_find = ids_kind(r, E);
    q->node_ends = (const uint64_t *)kdup(k, g.node_ends, n * 8); q->edge_ends = (const uint64_t *)kdup(k, g.edge_ends, n * 8);
    q->source = (const int64_t *)back_to(g.source, back, edges, 8, k); q->target = (const int64_t *)back_to(g.target, back, edges, 8, k); q->mixed = (const uint8_t *)back_to(g.mixed, back, edges, 1, k);
    o->kind = W5I_GRAPH; o->rows = n; o->graph = q; o->valid = g.valid ? (const uint8_t *)kdup(k, g.valid, n) : NULL;
    w5g_free(&g);
    return child_in(r, V, KIND, first[0], nodes, NULL, &q->node_kind, k, err, errlen) || child_in(r, V, KEY, first[0], nodes, NULL, &q->node_key, k, err, errlen)
        || fields_in(r, V, first[0], nodes, NULL, &q->node_fields, &q->n_node_fields, k, err, errlen)
        || child_in(r, E, KIND, first[1], edges, back, &q->edge_kind, k, err, errlen) || child_in(r, E, KEY, first[1], edges, back, &q->edge_key, k, err, errlen)
        || fields_in(r, E, first[1], edges, back, &q->edge_fields, &q->n_edge_fields, k, err, errlen)
        || (M >= 0 && fields_in(r, M, mfirst, members, NULL, &q->member_fields, &q->n_member_fields, k, err, errlen)) ? -1 : 0;
}
static int machine_in(W5R *r, uint32_t i, uint64_t at, uint64_t n, W5In *o, W5Keep *k, char *err, size_t errlen) {
    W5Machine m;
    uint64_t first[W5SM_PARTS], total[W5SM_PARTS];
    int t[W5SM_PARTS];
    for (int p = 0; p < W5SM_PARTS; p++) { t[p] = rd_kid(r, i, SM_ROLE[p]); if (first_of(r, t[p], at, n, &first[p], err, errlen)) return -1; }
    if (machine_load(r, i, at, n, &m, err, errlen)) return -1;
    W5MachineIn *q = (W5MachineIn *)kalloc(k, sizeof *q);
    memset(q, 0, sizeof *q);
    for (int p = 0; p < W5SM_PARTS; p++) { total[p] = n ? m.ends[p][n - 1] : 0; q->ends[p] = (const uint64_t *)kdup(k, m.ends[p], n * 8); }
    const uint64_t s = total[W5SM_STATES], e = total[W5SM_TRANSITIONS];
    const uint64_t *back = way_back(m.ends[W5SM_TRANSITIONS], n, m.order, k);
    q->unfit = m.unfit; q->failed = m.failed;
    q->state_is = (const uint8_t *)kdup(k, m.state_is, s); q->enter = (const int64_t *)kdup(k, m.enter, s * 8); q->stay = (const int64_t *)kdup(k, m.stay, s * 8); q->exit = (const int64_t *)kdup(k, m.exit, s * 8);
#define BACK(x, w) *(const void **)&q->x = back_to(m.x, back, e, w, k)
    BACK(source, 8); BACK(target, 8); BACK(event, 8); BACK(guard, 8); BACK(action, 8); BACK(after, 8); BACK(priority, 8); BACK(goes, 1); BACK(on, 1); BACK(reenter, 1);
#undef BACK
    q->internal = (const uint8_t *)kdup(k, m.internal, total[W5SM_EVENTS]); q->function_for = (const uint8_t *)kdup(k, m.function_for, total[W5SM_FUNCTIONS]);
    o->kind = W5I_MACHINE; o->rows = n; o->machine = q; o->valid = m.valid ? (const uint8_t *)kdup(k, m.valid, n) : NULL;
    w5sm_free(&m);
    const struct { int p, role; const W5In **to; } get[] = {{W5SM_STATES, KEY, &q->state_name}, {W5SM_TRANSITIONS, VALUE, &q->value}, {W5SM_EVENTS, KEY, &q->event_name}, {W5SM_EVENTS, ABOUT, &q->payload}, {W5SM_FUNCTIONS, KEY, &q->function_name},
                                                            {W5SM_VARIABLES, KEY, &q->variable_name}, {W5SM_VARIABLES, ABOUT, &q->variable_start}};
    for (unsigned z = 0; z < sizeof get / sizeof *get; z++) if (child_in(r, t[get[z].p], get[z].role, first[get[z].p], total[get[z].p], get[z].p == W5SM_TRANSITIONS ? back : NULL, get[z].to, k, err, errlen)) return -1;
    return fields_in(r, t[W5SM_STATES], first[W5SM_STATES], s, NULL, &q->state_fields, &q->n_state_fields, k, err, errlen)
        || fields_in(r, t[W5SM_TRANSITIONS], first[W5SM_TRANSITIONS], e, back, &q->transition_fields, &q->n_transition_fields, k, err, errlen) ? -1 : 0;
}
static int code_in(W5R *r, uint32_t i, uint64_t at, uint64_t n, W5In *o, W5Keep *k, char *err, size_t errlen) {
    W5Code c;
    if (code_load(r, i, at, n, &c, err, errlen)) return -1;
    W5CodeIn *q = (W5CodeIn *)kalloc(k, sizeof *q);
    memset(q, 0, sizeof *q);
    uint64_t total[W5C_PARTS] = {0}, first[W5C_PARTS] = {0};
    int t[W5C_PARTS], bad = 0;
    for (int p = 0; p < W5C_PARTS; p++) { t[p] = rd_kid(r, i, CODE_ROLE[p]); total[p] = n ? c.ends[p][n - 1] : 0; q->ends[p] = (const uint64_t *)kdup(k, c.ends[p], n * 8); bad |= first_of(r, t[p], at, n, &first[p], err, errlen); }
    q->to = (const uint64_t *)kdup(k, c.to, total[W5C_METHODS] * 32); q->word = (const uint64_t *)kdup(k, c.word, total[W5C_WORDS] * 8); q->line = c.line ? (const uint64_t *)kdup(k, c.line, total[W5C_WORDS] * 8) : NULL;
    q->catches = (const uint64_t *)kdup(k, c.catches, total[W5C_CATCHES] * 40); q->inner = (const int64_t *)kdup(k, c.inner, total[W5C_CONSTANTS] * 8);
    o->kind = W5I_CODE; o->rows = n; o->code = q; o->valid = c.valid ? (const uint8_t *)kdup(k, c.valid, n) : NULL;
    w5c_free(&c);
    const struct { int p, role; const W5In **to; } get[] = {{-1, ABOUT, &q->about}, {W5C_METHODS, KEY, &q->name}, {W5C_METHODS, ABOUT, &q->method_about}, {W5C_METHODS, W5R_SOURCE_TEXT, &q->source}, {W5C_NAMES, KEY, &q->names}, {W5C_CONSTANTS, ABOUT, &q->constant}};
    for (unsigned z = 0; !bad && z < sizeof get / sizeof *get; z++) { const int p = get[z].p; bad = child_in(r, p < 0 ? (int)i : t[p], get[z].role, p < 0 ? at : first[p], p < 0 ? n : total[p], NULL, get[z].to, k, err, errlen); }
    return bad ? -1 : 0;
}
static int join_nested(const edit_Piece *p, uint32_t n, W5In *o, W5Keep *k, char *err, size_t errlen);
/* rows of one stored column; more than the reader takes at once in pieces */
static int native_rows(W5R *r, uint32_t i, uint64_t at, uint64_t n, W5In *o, W5Keep *k, char *err, size_t errlen) {
    const uint32_t d = r->c[i].dtype;
    memset(o, 0, sizeof *o);
    char e[400] = "";
    if (!(W5T_IS_STRUCT(d) ? struct_in : d == W5T_TREE ? tree_in : d == W5T_GRAPH ? graph_in : d == W5T_MACHINE ? machine_in : code_in)(r, i, at, n, o, k, e, sizeof e)) return 0;
    if (n < 2 || !strstr(e, "larger than the limit")) return edit_fail(err, errlen, "%s", e);
    W5In *x = (W5In *)kalloc(k, 2 * sizeof *x);
    if (native_rows(r, i, at, n / 2, &x[0], k, err, errlen) || native_rows(r, i, at + n / 2, n - n / 2, &x[1], k, err, errlen)) return -1;
    const edit_Piece p[2] = {{&x[0], 0, n / 2}, {&x[1], 0, n - n / 2}};
    return join_nested(p, 2, o, k, err, errlen);
}
int w5sm_of_row(W5Many *s, uint32_t col, uint64_t row, W5Machine *o, char *err, size_t errlen) {
    W5R *r; uint32_t lc; uint64_t at;
    memset(o, 0, sizeof *o);
    if (!s) return edit_fail(err, errlen, "no table");
    return ov_one(s, col, row, &r, &lc, &at, err, errlen) ? -1 : w5sm_read(r, lc, at, 1, o, err, errlen);
}
/* the same for rows of a table (NULL: 0 .. n), each from the segment or change that holds it */
static int native_in(W5Many *s, uint32_t c, const uint64_t *rows, uint64_t n, W5In *o, W5Keep *k, char *err, size_t errlen) {
    typedef struct { W5R *r; uint32_t i; uint64_t at, n; } Run;
    Run *run = NULL; uint32_t nr = 0, cap = 0;
    int rc = -1;
    uint32_t nl; const uint8_t *nm = w5set_col_name(s, c, &nl);
    for (uint64_t q = 0; q < n; q++) {
        W5R *r; uint32_t lc; uint64_t at;
        if (ov_one(s, c, rows ? rows[q] : q, &r, &lc, &at, err, errlen)) goto out;
        Run *l = nr ? &run[nr - 1] : NULL;
        if (l && l->r == r && l->i == r->named[lc] && l->at + l->n == at) { l->n++; continue; }
        if (nr == cap) { cap = cap * 2 + 8; run = (Run *)realloc(run, cap * sizeof *run); if (!run) abort(); }
        run[nr++] = (Run){r, r->named[lc], at, 1};
    }
    if (!nr) { uint32_t lc; W5R *r = w5set_home(s, c, &lc); rc = native_rows(r, r->named[lc], 0, 0, o, k, err, errlen); }
    else {
        W5In *x = (W5In *)kalloc(k, nr * sizeof *x);
        edit_Piece *p = (edit_Piece *)kalloc(k, nr * sizeof *p);
        for (uint32_t q = 0; q < nr; q++) { if (native_rows(run[q].r, run[q].i, run[q].at, run[q].n, &x[q], k, err, errlen)) goto out; p[q] = (edit_Piece){&x[q], 0, run[q].n}; }
        rc = nr == 1 ? (*o = x[0], 0) : join_nested(p, nr, o, k, err, errlen);
    }
    o->name = (const uint8_t *)kdup(k, nm, nl); o->name_len = nl;
out:
    free(run);
    return rc;
}

/* ---------------------------------------------------------------- one after the other */

/* rows of the kind of c, all null */
static int null_rows(const W5In *c, uint64_t n, W5In *o, W5Keep *k, char *err, size_t errlen) {
    if (nested_kind(c->kind)) { if (in_pick(c, NULL, 0, o, k, err, errlen)) return -1; }
    else *o = *c;
    const uint64_t each = c->kind == W5I_BYTES && c->nw > 64 ? (uint64_t)c->nw : 64;
    uint8_t *z = (uint8_t *)kalloc(k, n * each + 64);
    memset(z, 0, n * each + 64);
    o->rows = n; o->valid = z;
    if (c->kind == W5I_DATETIME) { int64_t *t = (int64_t *)(void *)z; for (uint64_t q = 0; q < n; q++) t[q] = INT64_MIN; o->valid = NULL; }
    o->values = z; o->codes = (const uint32_t *)(const void *)z; o->bytes = z; o->ends = (const uint64_t *)(const void *)z;
    W5Arr *a[2] = {&o->arr, &o->audio};
    for (int q = 0; q < 2; q++) { a[q]->data = z; a[q]->shape = NULL; a[q]->shapes = (const uint32_t *)(const void *)z; }
    if (struct_kind(c->kind)) {
        W5In *f = (W5In *)kalloc(k, c->nfield * sizeof *f + 1);
        for (uint32_t q = 0; q < c->nfield; q++) if (null_rows(&c->field[q], n, &f[q], k, err, errlen)) return -1;
        o->field = f; o->nfield = c->nfield;
    }
    if (c->kind == W5I_GRAPH) { W5GraphIn *g = (W5GraphIn *)kdup(k, o->graph, sizeof *g); g->node_ends = g->edge_ends = (const uint64_t *)(const void *)z; g->start = (const int64_t *)(const void *)z; o->graph = g; }
    if (c->kind == W5I_MACHINE) { W5MachineIn *m = (W5MachineIn *)kdup(k, o->machine, sizeof *m); for (int p = 0; p < W5SM_PARTS; p++) m->ends[p] = (const uint64_t *)(const void *)z; o->machine = m; }
    if (c->kind == W5I_CODE) { W5CodeIn *m = (W5CodeIn *)kdup(k, o->code, sizeof *m); for (int p = 0; p < W5C_PARTS; p++) m->ends[p] = (const uint64_t *)(const void *)z; m->about = NULL; o->code = m; }
    return 0;
}
/* the columns c[q] with rows[q] rows each -> one; c[q] NULL: nulls. need: what they are, when a missing one is an error. NULL in *o: nobody has it */
static int join_cols(const W5In *const *c, const uint64_t *rows, uint32_t n, const char *need, const W5In **o, W5Keep *k, char *err, size_t errlen) {
    const W5In *like = NULL;
    uint32_t np = 0;
    *o = NULL;
    for (uint32_t q = 0; q < n; q++) if (c[q] && (!like || (rows[q] && !like->rows))) like = c[q];
    if (!like) return 0;
    edit_Piece *p = (edit_Piece *)kalloc(k, (n + 1) * sizeof *p);
    for (uint32_t q = 0; q < n; q++) {
        if (!rows[q]) continue;
        const W5In *x = c[q];
        if (!x) {
            W5In *z = (W5In *)kalloc(k, sizeof *z);
            if (need) return edit_fail(err, errlen, "some have %s and some do not: they cannot stand in one column", need);
            if (null_rows(like, rows[q], z, k, err, errlen)) return -1;
            x = z;
        }
        p[np++] = (edit_Piece){x, 0, rows[q]};
    }
    if (!np) { *o = like; return 0; }
    W5In *y = (W5In *)kalloc(k, sizeof *y);
    if (np == 1) *y = *p[0].c; else if (join_in(p, np, y, k, err, errlen)) return -1;
    y->name = like->name; y->name_len = like->name_len;
    *o = y;
    return 0;
}
typedef struct { const W5In *f; uint32_t n; } Fields;
/* fields by name: a field that only some have is null in the others */
static int join_fields(const Fields *f, const uint64_t *rows, uint32_t n, const W5In **o, uint32_t *many, W5Keep *k, char *err, size_t errlen) {
    uint32_t all = 0;
    for (uint32_t q = 0; q < n; q++) all += f[q].n;
    W5In *x = (W5In *)edit_xcalloc((all + 1) * sizeof *x);
    const W5In **c = (const W5In **)edit_xmalloc((n + 1) * sizeof *c);
    uint32_t m = 0;
    int rc = 0;
    for (uint32_t q = 0; q < n && !rc; q++) for (uint32_t j = 0; j < f[q].n && !rc; j++) {
        const W5In *me = &f[q].f[j], *one;
        uint32_t z = 0;
        while (z < m && (x[z].name_len != me->name_len || memcmp(x[z].name, me->name, me->name_len))) z++;
        if (z < m) continue;
        for (uint32_t y = 0; y < n; y++) { c[y] = NULL; for (uint32_t h = 0; h < f[y].n; h++) if (f[y].f[h].name_len == me->name_len && !memcmp(f[y].f[h].name, me->name, me->name_len)) { c[y] = &f[y].f[h]; break; } }
        if (!(rc = join_cols(c, rows, n, NULL, &one, k, err, errlen))) x[m++] = *one;
    }
    free(c);
    if (!rc) *o = (const W5In *)kdup(k, x, m * sizeof *x);
    *many = m;
    free(x);
    return rc;
}
/* arrays of rows[q] elements; one that is not there is filled with this byte. Nobody has it: NULL */
static const void *join_plain(const void *const *a, const uint64_t *rows, uint32_t n, uint64_t w, int fill, W5Keep *k) {
    uint64_t sum = 0; int any = 0;
    for (uint32_t q = 0; q < n; q++) { sum += rows[q]; any |= a[q] != NULL; }
    if (!any) return NULL;
    uint8_t *o = (uint8_t *)kalloc(k, sum * w + 8), *p = o;
    for (uint32_t q = 0; q < n; p += rows[q++] * w) { if (!rows[q]) continue; if (a[q]) memcpy(p, a[q], rows[q] * w); else memset(p, fill, rows[q] * w); }
    return o;
}
static const uint64_t *join_ends(const uint64_t *const *e, const W5In *x, uint32_t n, uint64_t rows, uint64_t *each, W5Keep *k) {
    uint64_t *o = (uint64_t *)kalloc(k, rows * 8 + 8), at = 0, sum = 0;
    for (uint32_t q = 0; q < n; q++) { for (uint64_t r = 0; r < x[q].rows; r++) o[at++] = sum + (e[q] ? e[q][r] : 0); sum += each[q] = e[q] && x[q].rows ? e[q][x[q].rows - 1] : 0; }
    return o;
}
/* depth or children -> parents (and slots) */
static int tree_plain(W5In *c, W5Keep *k, char *err, size_t errlen) {
    const W5TreeIn *t = c->tree;
    if (t->given == W5TREE_PARENT) return 0;
    const uint64_t total = c->rows ? c->ends[c->rows - 1] : 0;
    if (total && (t->given == W5TREE_DEPTH ? !t->depth : t->given != W5TREE_CHILDREN || !t->left || !t->right)) return edit_fail(err, errlen, "parent, depth or left and right must say what the trees are");
    W5TreeIn *q = (W5TreeIn *)kdup(k, t, sizeof *q);
    int64_t *p = (int64_t *)kalloc(k, total * 8 + 8);
    uint64_t *slot = t->given == W5TREE_CHILDREN ? (uint64_t *)kalloc(k, total * 8 + 8) : NULL, *last = (uint64_t *)kalloc(k, total * 8 + 8);
    for (uint64_t r = 0, a = 0; r < c->rows; a = c->ends[r++]) {
        const uint64_t m = c->ends[r] - a;
        if (!slot) {
            for (uint64_t i = 0; i < m; i++) {
                const uint64_t d = t->depth[a + i];
                if (d > (i ? (uint64_t)t->depth[a + i - 1] + 1 : 0)) return edit_fail(err, errlen, "row %llu, node %llu: depth %llu has no parent before it", (unsigned long long)r, (unsigned long long)i, (unsigned long long)d);
                p[a + i] = d ? (int64_t)last[d - 1] : -1; last[d] = i;
            }
            continue;
        }
        for (uint64_t i = 0; i < m; i++) p[a + i] = -1;
        for (uint64_t i = 0; i < m; i++) for (int s = 0; s < 2; s++) {
            const int64_t x = (s ? t->right : t->left)[a + i];
            if (x == -1) continue;
            if (x < 0 || (uint64_t)x >= m || p[a + (uint64_t)x] != -1) return edit_fail(err, errlen, "row %llu, node %llu: child %lld is not there or has two parents", (unsigned long long)r, (unsigned long long)i, (long long)x);
            p[a + (uint64_t)x] = (int64_t)i; slot[a + (uint64_t)x] = (uint64_t)s;
        }
        for (uint64_t i = 0, root = 0; i < m; i++) if (p[a + i] < 0) slot[a + i] = root++;
    }
    q->given = W5TREE_PARENT; q->parent = p; q->depth = NULL; q->left = q->right = NULL;
    if (slot) q->slot = slot;
    c->tree = q;
    return 0;
}
/* no slots given: the place among the children of a parent, as the nodes were given */
static const uint64_t *tree_places(const W5In *c, W5Keep *k) {
    const uint64_t total = c->rows ? c->ends[c->rows - 1] : 0;
    uint64_t *slot = (uint64_t *)kalloc(k, total * 8 + 8), *next = (uint64_t *)edit_xcalloc(total * 8 + 8), roots = 0;
    for (uint64_t r = 0, a = 0; r < c->rows; a = c->ends[r++], roots = 0) for (uint64_t i = a; i < c->ends[r]; i++) { const int64_t p = c->tree->parent[i]; slot[i] = p < 0 || (uint64_t)p >= c->ends[r] - a ? roots++ : next[a + (uint64_t)p]++; }
    free(next);
    return slot;
}
static int graph_plain(W5In *c, W5Keep *k, char *err, size_t errlen) {
    const W5GraphIn *t = c->graph;
    if (t->given == W5G_PAIRS) return 0;
    const uint64_t edges = c->rows ? t->edge_ends[c->rows - 1] : 0;
    W5GraphIn *q = (W5GraphIn *)kdup(k, t, sizeof *q);
    if (t->given == W5G_MEMBERS) {                                      /* keys -> numbers */
        if (edges && !t->member_ends) return edit_fail(err, errlen, "it is not said where the members of the edges end");
        if (t->member || !edges) return 0;
        int64_t *m = (int64_t *)kalloc(k, t->member_ends[edges - 1] * 8 + 8);
        if (graph_members(c, m, err, errlen)) return -1;
        q->member = m; q->member_id = NULL; c->graph = q;
        return 0;
    }
    int64_t *s = (int64_t *)kalloc(k, edges * 8 + 8), *d = (int64_t *)kalloc(k, edges * 8 + 8);
    if (graph_pairs(c, (uint64_t *)s, (uint64_t *)d, err, errlen)) return -1;
    q->given = W5G_PAIRS; q->source = s; q->target = d; q->start = q->other = NULL; q->source_id = q->target_id = NULL;
    c->graph = q;
    return 0;
}
#define EACH(expr) do { for (uint32_t q = 0; q < n; q++) c[q] = (expr); } while (0)
#define PLAIN(to, field, rows_, w, fill) do { for (uint32_t q = 0; q < n; q++) v[q] = x[q].from->field; *(const void **)&(to)->field = join_plain(v, rows_, n, w, fill, k); } while (0)
int w5set_arrays(W5Many *s, uint32_t col, const uint64_t *rows, uint64_t n, W5In *o, W5Keep *k, char *err, size_t errlen) {
    if (col >= w5set_ncols(s)) return edit_fail(err, errlen, "no such column");
    const uint32_t d = w5set_col_dtype(s, col);
    if (d != W5T_TREE && d != W5T_GRAPH) return edit_fail(err, errlen, "this column holds neither trees nor graphs");
    for (uint64_t r = 0; rows && r < n; r++) if (rows[r] >= w5set_rows(s)) return edit_fail(err, errlen, "rows out of range");
    if (!rows && n > w5set_rows(s)) return edit_fail(err, errlen, "rows out of range");
    return native_in(s, col, rows, n, o, k, err, errlen) || (d == W5T_TREE ? tree_plain(o, k, err, errlen) : graph_plain(o, k, err, errlen)) ? -1 : 0;
}
static int join_nested(const edit_Piece *p, uint32_t n, W5In *o, W5Keep *k, char *err, size_t errlen) {
    const int kind = p[0].c->kind;
    W5In *x = (W5In *)kalloc(k, (n + 1) * sizeof *x);
    uint64_t rows = 0, *each[W5SM_PARTS];
    int any = 0, rc = -1;
    for (uint32_t q = 0; q < n; q++) {
        const W5In *a = p[q].c;
        const uint64_t m = p[q].b - p[q].a;
        if (a->kind != kind || !(struct_kind(kind) ? (const void *)a->field : kind == W5I_TREE ? (const void *)a->tree : kind == W5I_GRAPH ? (const void *)a->graph : kind == W5I_MACHINE ? (const void *)a->machine : (const void *)a->code)) return edit_fail(err, errlen, "column '%.*s': the new values must have the type of the column", (int)p[0].c->name_len, p[0].c->name);
        if (!p[q].a && m == a->rows) x[q] = *a;
        else {
            uint64_t *at = (uint64_t *)edit_xmalloc(m * 8 + 8);
            for (uint64_t r = 0; r < m; r++) at[r] = p[q].a + r;
            const int bad = in_pick(a, at, m, &x[q], k, err, errlen);
            free(at);
            if (bad) return -1;
        }
        x[q].rows = m;
        if (kind == W5I_TREE ? tree_plain(&x[q], k, err, errlen) : kind == W5I_GRAPH ? graph_plain(&x[q], k, err, errlen) : 0) return -1;
        rows += m; any |= x[q].valid != NULL;
    }
    const W5In **c = (const W5In **)edit_xmalloc((n + 1) * sizeof *c);
    const void **v = (const void **)edit_xmalloc((n + 1) * sizeof *v);
    const uint64_t **e = (const uint64_t **)edit_xmalloc((n + 1) * sizeof *e);
    Fields *f = (Fields *)edit_xmalloc((n + 1) * sizeof *f);
    for (int z = 0; z < W5SM_PARTS; z++) each[z] = (uint64_t *)edit_xcalloc((n + 1) * 8);
    *o = *p[0].c;
    o->rows = rows; o->valid = NULL; o->text = NULL; o->text_ends = NULL;
    if (any) { uint64_t *m = each[0]; for (uint32_t q = 0; q < n; q++) { v[q] = x[q].valid; m[q] = x[q].rows; } o->valid = (const uint8_t *)join_plain(v, m, n, 1, 1, k); }
    if (struct_kind(kind)) {
        for (uint32_t q = 0; q < n; q++) { f[q] = (Fields){x[q].field, x[q].nfield}; each[0][q] = x[q].rows; }
        if (join_fields(f, each[0], n, &o->field, &o->nfield, k, err, errlen)) goto out;
        for (uint32_t q = 0; q < n && !o->sname_len; q++) { o->sname = x[q].sname; o->sname_len = x[q].sname_len; }
    } else if (kind == W5I_TREE) {
#define from tree
        W5TreeIn *t = (W5TreeIn *)kdup(k, x[0].tree, sizeof *t);
        uint64_t *m = each[0]; int slots = 0;
        for (uint32_t q = 0; q < n; q++) {
            const W5TreeIn *y = x[q].tree;
            e[q] = x[q].ends; slots |= y->slot != NULL; t->many |= y->many; t->forget_order &= y->forget_order;
            if (y->structure != t->structure) t->structure = W5TREE_AUTO;
            if (y->reach != t->reach) t->reach = 0;
            if (!t->find) t->find = y->find;
        }
        if (t->bfs) t->structure = t->structure == W5TREE_LEVELS ? W5TREE_AUTO : t->structure;
        if (t->structure == W5TREE_LEVELS && t->reach > 0) t->structure = W5TREE_AUTO;
        o->ends = join_ends(e, x, n, rows, m, k);
        if (slots) { for (uint32_t q = 0; q < n; q++) v[q] = x[q].tree->slot ? x[q].tree->slot : tree_places(&x[q], k); t->slot = (const uint64_t *)join_plain(v, m, n, 8, 0, k); }
        PLAIN(t, parent, m, 8, 0);
        EACH(x[q].tree->kind); if (join_cols(c, m, n, "kinds", &t->kind, k, err, errlen)) goto out;
        EACH(x[q].tree->key); if (join_cols(c, m, n, NULL, &t->key, k, err, errlen)) goto out;
        for (uint32_t q = 0; q < n; q++) f[q] = (Fields){x[q].tree->fields, x[q].tree->nfields};
        if (join_fields(f, m, n, &t->fields, &t->nfields, k, err, errlen)) goto out;
        o->tree = t;
#undef from
    } else if (kind == W5I_GRAPH) {
#define from graph
        W5GraphIn *t = (W5GraphIn *)kdup(k, x[0].graph, sizeof *t);
        int mixed = 0;
        for (uint32_t q = 0; q < n; q++) { const W5GraphIn *y = x[q].graph; if (t->form == W5G_AUTO) t->form = y->form; if (!t->node_find) t->node_find = y->node_find; if (!t->edge_find) t->edge_find = y->edge_find; if (y->directed != t->directed) mixed = 1; t->forget_order &= y->forget_order; }
        for (uint32_t q = 0; q < n; q++) e[q] = x[q].graph->node_ends;
        t->node_ends = join_ends(e, x, n, rows, each[0], k);
        for (uint32_t q = 0; q < n; q++) e[q] = x[q].graph->edge_ends;
        t->edge_ends = join_ends(e, x, n, rows, each[1], k);
        int wide = 0, two = 0;
        for (uint32_t q = 0; q < n; q++) {                              /* pieces without an edge go with both */
            const W5GraphIn *y = x[q].graph;
            if (!each[1][q]) continue;
            if (y->given == W5G_MEMBERS) wide = 1; else two = 1;
        }
        if (wide && two) { edit_fail(err, errlen, "edges with two ends and edges with any number of nodes cannot stand in one column"); goto out; }
        for (uint32_t q = 0; q < n && !two && !wide; q++) wide = x[q].graph->given == W5G_MEMBERS;
        if (wide) {
            W5In *at = (W5In *)edit_xcalloc((n + 1) * sizeof *at);
            uint64_t edges = 0;
            for (uint32_t q = 0; q < n; q++) { edges += at[q].rows = each[1][q]; e[q] = x[q].graph->member_ends; }
            t->member_ends = join_ends(e, at, n, edges, each[2], k);
            free(at);
            for (uint32_t q = 0; q < n; q++) if (x[q].graph->given != W5G_MEMBERS) each[2][q] = 0;
            t->given = W5G_MEMBERS; t->source = t->target = NULL; t->member_id = NULL;
            if (t->form == W5G_OUT || t->form == W5G_BOTH) t->form = W5G_AUTO;
            for (uint32_t q = 0; q < n && t->form == W5G_AUTO; q++) if (x[q].graph->given == W5G_MEMBERS) t->form = x[q].graph->form;
            PLAIN(t, member, each[2], 8, 0); PLAIN(t, side, each[2], 1, 0);
            for (uint32_t q = 0; q < n; q++) f[q] = x[q].graph->given == W5G_MEMBERS ? (Fields){x[q].graph->member_fields, x[q].graph->n_member_fields} : (Fields){NULL, 0};
            if (join_fields(f, each[2], n, &t->member_fields, &t->n_member_fields, k, err, errlen)) goto out;
        } else {
            t->given = W5G_PAIRS; t->member_ends = NULL; t->member = NULL; t->side = NULL; t->member_fields = NULL; t->n_member_fields = 0;
            PLAIN(t, source, each[1], 8, 0); PLAIN(t, target, each[1], 8, 0);
        }
        if (mixed || t->directed == W5G_MIXED) {
            for (uint32_t q = 0; q < n; q++) { const W5GraphIn *y = x[q].graph; uint8_t *w = y->directed == W5G_MIXED ? NULL : (uint8_t *)kalloc(k, each[1][q] + 1); if (w) memset(w, y->directed == W5G_DIRECTED, each[1][q]); v[q] = w ? w : y->mixed; }
            t->mixed = (const uint8_t *)join_plain(v, each[1], n, 1, 0, k); t->directed = W5G_MIXED;
        }
        EACH(x[q].graph->node_kind); if (join_cols(c, each[0], n, "kinds", &t->node_kind, k, err, errlen)) goto out;
        EACH(x[q].graph->node_key); if (join_cols(c, each[0], n, NULL, &t->node_key, k, err, errlen)) goto out;
        EACH(x[q].graph->edge_kind); if (join_cols(c, each[1], n, "kinds", &t->edge_kind, k, err, errlen)) goto out;
        EACH(x[q].graph->edge_key); if (join_cols(c, each[1], n, NULL, &t->edge_key, k, err, errlen)) goto out;
        for (uint32_t q = 0; q < n; q++) f[q] = (Fields){x[q].graph->node_fields, x[q].graph->n_node_fields};
        if (join_fields(f, each[0], n, &t->node_fields, &t->n_node_fields, k, err, errlen)) goto out;
        for (uint32_t q = 0; q < n; q++) f[q] = (Fields){x[q].graph->edge_fields, x[q].graph->n_edge_fields};
        if (join_fields(f, each[1], n, &t->edge_fields, &t->n_edge_fields, k, err, errlen)) goto out;
        o->graph = t;
#undef from
    } else if (kind == W5I_CODE) {
#define from code
        W5CodeIn *t = (W5CodeIn *)kdup(k, x[0].code, sizeof *t);
        uint64_t *of_row = (uint64_t *)kalloc(k, (n + 1) * 8);
        for (uint32_t q = 0; q < n; q++) of_row[q] = x[q].rows;
        for (int z = 0; z < W5C_PARTS; z++) { for (uint32_t q = 0; q < n; q++) e[q] = x[q].code->ends[z]; t->ends[z] = join_ends(e, x, n, rows, each[z], k); }
        PLAIN(t, to, each[W5C_METHODS], 32, 0); PLAIN(t, word, each[W5C_WORDS], 8, 0); PLAIN(t, line, each[W5C_WORDS], 8, 0); PLAIN(t, catches, each[W5C_CATCHES], 40, 0); PLAIN(t, inner, each[W5C_CONSTANTS], 8, 0xFF);
        EACH(x[q].code->about); if (join_cols(c, of_row, n, NULL, &t->about, k, err, errlen)) goto out;
        EACH(x[q].code->name); if (join_cols(c, each[W5C_METHODS], n, NULL, &t->name, k, err, errlen)) goto out;
        EACH(x[q].code->method_about); if (join_cols(c, each[W5C_METHODS], n, NULL, &t->method_about, k, err, errlen)) goto out;
        EACH(x[q].code->source); if (join_cols(c, each[W5C_METHODS], n, NULL, &t->source, k, err, errlen)) goto out;
        EACH(x[q].code->names); if (join_cols(c, each[W5C_NAMES], n, NULL, &t->names, k, err, errlen)) goto out;
        EACH(x[q].code->constant); if (join_cols(c, each[W5C_CONSTANTS], n, NULL, &t->constant, k, err, errlen)) goto out;
        o->code = t;
#undef from
    } else {
#define from machine
        W5MachineIn *t = (W5MachineIn *)kdup(k, x[0].machine, sizeof *t);
        for (uint32_t q = 0; q < n; q++) if (x[q].machine->unfit != t->unfit || x[q].machine->failed != t->failed) { edit_fail(err, errlen, "state machines of one column have the same settings for unfit and failed"); goto out; }
        for (int z = 0; z < W5SM_PARTS; z++) { for (uint32_t q = 0; q < n; q++) e[q] = x[q].machine->ends[z]; t->ends[z] = join_ends(e, x, n, rows, each[z], k); }
        uint64_t *s = each[W5SM_STATES], *m = each[W5SM_TRANSITIONS];
        PLAIN(t, state_is, s, 1, 0); PLAIN(t, enter, s, 8, 0xFF); PLAIN(t, stay, s, 8, 0xFF); PLAIN(t, exit, s, 8, 0xFF);
        PLAIN(t, source, m, 8, 0xFF); PLAIN(t, target, m, 8, 0xFF); PLAIN(t, goes, m, 1, 0); PLAIN(t, on, m, 1, 0); PLAIN(t, event, m, 8, 0xFF); PLAIN(t, guard, m, 8, 0xFF); PLAIN(t, action, m, 8, 0xFF);
        PLAIN(t, after, m, 8, 0); PLAIN(t, priority, m, 8, 0); PLAIN(t, reenter, m, 1, 0); PLAIN(t, internal, each[W5SM_EVENTS], 1, 0); PLAIN(t, function_for, each[W5SM_FUNCTIONS], 1, 0);
        EACH(x[q].machine->state_name); if (join_cols(c, s, n, NULL, &t->state_name, k, err, errlen)) goto out;
        EACH(x[q].machine->value); if (join_cols(c, m, n, NULL, &t->value, k, err, errlen)) goto out;
        EACH(x[q].machine->event_name); if (join_cols(c, each[W5SM_EVENTS], n, NULL, &t->event_name, k, err, errlen)) goto out;
        EACH(x[q].machine->payload); if (join_cols(c, each[W5SM_EVENTS], n, NULL, &t->payload, k, err, errlen)) goto out;
        EACH(x[q].machine->function_name); if (join_cols(c, each[W5SM_FUNCTIONS], n, NULL, &t->function_name, k, err, errlen)) goto out;
        EACH(x[q].machine->variable_name); if (join_cols(c, each[W5SM_VARIABLES], n, NULL, &t->variable_name, k, err, errlen)) goto out;
        EACH(x[q].machine->variable_start); if (join_cols(c, each[W5SM_VARIABLES], n, NULL, &t->variable_start, k, err, errlen)) goto out;
        for (uint32_t q = 0; q < n; q++) f[q] = (Fields){x[q].machine->state_fields, x[q].machine->n_state_fields};
        if (join_fields(f, s, n, &t->state_fields, &t->n_state_fields, k, err, errlen)) goto out;
        for (uint32_t q = 0; q < n; q++) f[q] = (Fields){x[q].machine->transition_fields, x[q].machine->n_transition_fields};
        if (join_fields(f, m, n, &t->transition_fields, &t->n_transition_fields, k, err, errlen)) goto out;
        o->machine = t;
#undef from
    }
    rc = 0;
out:
    free(c); free(v); free(e); free(f);
    for (int z = 0; z < W5SM_PARTS; z++) free(each[z]);
    return rc;
}
#undef EACH
#undef PLAIN

/* ---------------------------------------------------------------- do two columns go together? What does not would make the next fold fail, so it is refused before it is in the file */

static int tables_fit(W5R *a, int i, W5R *b, int j, const char *what, char *err, size_t errlen);
static int columns_fit(W5R *a, uint32_t i, W5R *b, uint32_t j, char *err, size_t errlen) {
    const V5Col *p = &a->c[i], *q = &b->c[j];
    uint32_t nl, tn, un; const uint8_t *nm = label_of(b, j, &nl), *t, *u;
    if (p->dtype != q->dtype || p->rank != q->rank) return edit_fail(err, errlen, "field '%.*s' has another type than in the rows that are there", (int)(nl > 200 ? 200 : nl), nm);
    if (p->dtype >= 0xE1 && p->dtype <= 0xE6 && p->elem != q->elem) return edit_fail(err, errlen, "field '%.*s' has another type than in the rows that are there", (int)(nl > 200 ? 200 : nl), nm);
    if (W5T_IS_STRUCT(p->dtype) || p->dtype == W5T_BYTE || p->dtype == W5T_ENUM) return struct_fits(a, i, b, j, err, errlen);
    if (p->dtype == W5T_TREE) return tables_fit(a, (int)i, b, (int)j, "nodes", err, errlen);
    if (p->dtype == W5T_GRAPH) {
        const int x = rd_kid(a, i, EDGES), y = rd_kid(b, j, EDGES), m = x < 0 ? -1 : rd_kid(a, (uint32_t)x, MEMBERS), o = y < 0 ? -1 : rd_kid(b, (uint32_t)y, MEMBERS);
        if (x >= 0 && y >= 0 && (m < 0) != (o < 0) && a->sp[tree_space(a, (uint32_t)x)][1] && b->sp[tree_space(b, (uint32_t)y)][1]) return edit_fail(err, errlen, "edges with two ends and edges with any number of nodes cannot stand in one column");
        return tables_fit(a, rd_kid(a, i, NODES), b, rd_kid(b, j, NODES), "nodes", err, errlen) || tables_fit(a, x, b, y, "edges", err, errlen) || tables_fit(a, m, b, o, "members", err, errlen) ? -1 : 0;
    }
    if (p->dtype != W5T_MACHINE) return 0;
    t = tail_of(a, i, &tn); u = tail_of(b, j, &un);
    if (tn != un || memcmp(t, u, tn)) return edit_fail(err, errlen, "state machines of one column have the same settings for unfit and failed");
    for (int z = 0; z < W5SM_PARTS; z++) if (tables_fit(a, rd_kid(a, i, SM_ROLE[z]), b, rd_kid(b, j, SM_ROLE[z]), SM_PART[z], err, errlen)) return -1;
    return 0;
}
static int tables_fit(W5R *a, int i, W5R *b, int j, const char *what, char *err, size_t errlen) {
    if (i < 0 || j < 0) return 0;
    const int64_t s = tree_space(a, (uint32_t)i), t = tree_space(b, (uint32_t)j);
    if (s < 0 || t < 0 || !a->sp[s][1] || !b->sp[t][1]) return 0;     /* nothing there: goes with everything */
    static const int same[] = {KEY, VALUE};
    if ((rd_kid(a, (uint32_t)i, KIND) < 0) != (rd_kid(b, (uint32_t)j, KIND) < 0)) return edit_fail(err, errlen, "%s with and without kinds cannot stand in one column", what);
    for (unsigned z = 0; z < 2; z++) { const int x = rd_kid(a, (uint32_t)i, same[z]), y = rd_kid(b, (uint32_t)j, same[z]); if (x >= 0 && y >= 0 && columns_fit(a, (uint32_t)x, b, (uint32_t)y, err, errlen)) return -1; }
    for (uint32_t q = b->kstart[j]; q < b->kstart[j + 1]; q++) for (uint32_t h = a->kstart[i]; h < a->kstart[i + 1]; h++) {
        const uint32_t y = b->kids[q], x = a->kids[h];
        uint32_t yl, xl; const uint8_t *yn, *xn;
        if (b->c[y].role != VALUES || a->c[x].role != VALUES) continue;
        yn = label_of(b, y, &yl); xn = label_of(a, x, &xl);
        if (xl == yl && !memcmp(xn, yn, xl) && columns_fit(a, x, b, y, err, errlen)) return -1;
    }
    return 0;
}
/* column c of x beside all that table s holds in column k, the changes that wait included */
static int nested_fits(W5Many *s, uint32_t k, W5R *x, uint32_t c, char *err, size_t errlen) {
    if (!nested_type(w5r_dtype(x, c)) && w5r_dtype(x, c) != W5T_BYTE && w5r_dtype(x, c) != W5T_ENUM) return 0;
    uint32_t nl, l; const uint8_t *nm = w5set_col_name(s, k, &nl);
    char e[300] = "";
    const uint32_t g = s->col_group[k];
    int bad = 0;
    if (g != OV_NOGROUP) { W5R *a = s->gf[g][0]; if (w5r_dtype(a, s->col_local[k]) == w5r_dtype(x, c)) bad = columns_fit(a, a->named[s->col_local[k]], x, x->named[c], e, sizeof e); }
    for (uint32_t f = 0; s->ov && f < s->ov->nx && !bad; f++) for (uint32_t q = 0; q < w5r_ncols(s->ov->xr[f]) && !bad; q++) {
        W5R *a = s->ov->xr[f]; const uint8_t *an = w5r_name(a, q, &l);
        if (l == nl && !memcmp(an, nm, nl) && w5r_dtype(a, q) == w5r_dtype(x, c)) bad = columns_fit(a, a->named[q], x, x->named[c], e, sizeof e);
    }
    return bad ? edit_fail(err, errlen, "column '%.*s': %s", (int)(nl > 200 ? 200 : nl), nm, e) : 0;
}
/* the same for two inputs, coarser: 0 only keeps them out of one history image */
static int fields_like(const W5In *a, uint32_t na, const W5In *b, uint32_t nb);
static int cols_like(const W5In *a, const W5In *b) { return !a == !b && (!a || same_input(a, b)); }
static int nested_like(const W5In *a, const W5In *b) {
    if (struct_kind(a->kind)) return a->sname_len == b->sname_len && (!a->sname_len || !memcmp(a->sname, b->sname, a->sname_len)) && fields_like(a->field, a->nfield, b->field, b->nfield);
    if (a->kind == W5I_TREE) { const W5TreeIn *x = a->tree, *y = b->tree; return x && y && cols_like(x->kind, y->kind) && cols_like(x->key, y->key) && x->bfs == y->bfs && fields_like(x->fields, x->nfields, y->fields, y->nfields); }
    if (a->kind == W5I_GRAPH) {
        const W5GraphIn *x = a->graph, *y = b->graph;
        return x && y && x->form == y->form && (x->given == W5G_MEMBERS) == (y->given == W5G_MEMBERS) && fields_like(x->member_fields, x->n_member_fields, y->member_fields, y->n_member_fields) && x->directed == y->directed && cols_like(x->node_kind, y->node_kind) && cols_like(x->node_key, y->node_key) && cols_like(x->edge_kind, y->edge_kind) && cols_like(x->edge_key, y->edge_key)
            && fields_like(x->node_fields, x->n_node_fields, y->node_fields, y->n_node_fields) && fields_like(x->edge_fields, x->n_edge_fields, y->edge_fields, y->n_edge_fields);
    }
    if (a->kind == W5I_CODE) return a->code && b->code;
    const W5MachineIn *x = a->machine, *y = b->machine;
    return x && y && x->unfit == y->unfit && x->failed == y->failed && cols_like(x->value, y->value) && fields_like(x->state_fields, x->n_state_fields, y->state_fields, y->n_state_fields) && fields_like(x->transition_fields, x->n_transition_fields, y->transition_fields, y->n_transition_fields);
}
static int fields_like(const W5In *a, uint32_t na, const W5In *b, uint32_t nb) {
    if (na != nb) return 0;
    for (uint32_t k = 0; k < na; k++) if (a[k].name_len != b[k].name_len || memcmp(a[k].name, b[k].name, a[k].name_len) || !same_input(&a[k], &b[k])) return 0;
    return 1;
}
/* what a picked column still shares with the one it came from: names, labels, shapes. Made its own, in the tables inside as well */
static void in_own(W5In *c, W5Keep *k) {
    c->name = (const uint8_t *)kdup(k, c->name, c->name_len);
#define OWN(field, type, n) do { if (c->field) c->field = (const type *)kdup(k, c->field, n); } while (0)
    OWN(key, uint8_t, c->key_len); OWN(types, uint8_t, c->types_len);
    OWN(sname, uint8_t, c->sname_len); OWN(states, uint8_t, c->nlevels); OWN(numbers, int64_t, c->nlevels * 8ull);
    if (c->kind == W5I_LABELS || c->kind == W5I_ENUM) { OWN(lbytes, uint8_t, c->nlevels ? c->lends[c->nlevels - 1] : 0); OWN(lends, uint64_t, c->nlevels * 8ull); }
    OWN(arr.shape, uint32_t, c->arr.ndim * 4ull); OWN(audio.shape, uint32_t, c->audio.ndim * 4ull);
#undef OWN
    /* the parts were made by in_pick: they can be written to */
#define ONE(x) do { if (x) in_own((W5In *)(uintptr_t)(x), k); } while (0)
#define ALL(x, n) do { for (uint32_t q_ = 0; q_ < (n); q_++) in_own((W5In *)(uintptr_t)&(x)[q_], k); } while (0)
    if (struct_kind(c->kind)) ALL(c->field, c->nfield);
    if (c->kind == W5I_TREE) { const W5TreeIn *t = c->tree; ONE(t->kind); ONE(t->key); ALL(t->fields, t->nfields); }
    if (c->kind == W5I_GRAPH) {
        const W5GraphIn *g = c->graph;
        ONE(g->node_kind); ONE(g->node_key); ONE(g->edge_kind); ONE(g->edge_key); ONE(g->source_id); ONE(g->target_id); ALL(g->node_fields, g->n_node_fields); ALL(g->edge_fields, g->n_edge_fields);
        if (g->given == W5G_MEMBERS) { ONE(g->member_id); ALL(g->member_fields, g->n_member_fields); }
    }
    if (c->kind == W5I_MACHINE) {
        const W5MachineIn *m = c->machine;
        ONE(m->state_name); ALL(m->state_fields, m->n_state_fields);
        if (m->ends[W5SM_TRANSITIONS]) { ONE(m->value); ALL(m->transition_fields, m->n_transition_fields); }
        if (m->ends[W5SM_EVENTS]) { ONE(m->event_name); ONE(m->payload); }
        if (m->ends[W5SM_FUNCTIONS]) ONE(m->function_name);
        if (m->ends[W5SM_VARIABLES]) { ONE(m->variable_name); ONE(m->variable_start); }
    }
    if (c->kind == W5I_CODE) {
        const W5CodeIn *t = c->code;
        ONE(t->about);
        if (t->ends[W5C_METHODS]) { ONE(t->name); ONE(t->method_about); ONE(t->source); }
        if (t->ends[W5C_NAMES]) ONE(t->names);
        if (t->ends[W5C_CONSTANTS]) ONE(t->constant);
    }
#undef ONE
#undef ALL
}
int w5b_copy(const W5In *c, W5In *out, W5Keep *k, char *err, size_t errlen) {
    uint64_t *at = (uint64_t *)edit_xmalloc(c->rows * 8 + 8);
    for (uint64_t r = 0; r < c->rows; r++) at[r] = r;
    const int bad = in_pick(c, at, c->rows, out, k, err, errlen);
    free(at);
    if (bad) return -1;
    in_own(out, k);
    return 0;
}
/* about how many bytes they are in memory */
static uint64_t nested_bytes(const W5In *c) {
    uint64_t b = 0;
    if (!c || !c->rows) return 0;
    const uint64_t last = c->rows - 1;
#define ADD(x) do { if (x) b += in_bytes(x); } while (0)
#define ADDS(f, n) do { for (uint32_t q = 0; q < (n); q++) b += in_bytes(&(f)[q]); } while (0)
    if (struct_kind(c->kind)) ADDS(c->field, c->nfield);
    if (c->kind == W5I_TREE && c->tree) { b = c->ends[last] * 8; ADD(c->tree->key); ADDS(c->tree->fields, c->tree->nfields); }
    if (c->kind == W5I_GRAPH && c->graph) { const W5GraphIn *g = c->graph; b = g->edge_ends[last] * 16 + g->node_ends[last]; ADD(g->node_key); ADD(g->edge_key); ADDS(g->node_fields, g->n_node_fields); ADDS(g->edge_fields, g->n_edge_fields); if (g->given == W5G_MEMBERS && g->edge_ends[last] && g->member_ends) b += g->member_ends[g->edge_ends[last] - 1] * 9; ADDS(g->member_fields, g->n_member_fields); }
    if (c->kind == W5I_MACHINE && c->machine) { const W5MachineIn *m = c->machine; b = m->ends[0][last] * 32 + (m->ends[1] ? m->ends[1][last] * 60 : 0); ADD(m->state_name); ADDS(m->state_fields, m->n_state_fields); ADDS(m->transition_fields, m->n_transition_fields); }
    if (c->kind == W5I_CODE && c->code) { const W5CodeIn *t = c->code; for (int p = 0; p < W5C_PARTS; p++) if (t->ends[p]) b += t->ends[p][last] * (p == W5C_METHODS ? 32 : 8); ADD(t->about); ADD(t->name); ADD(t->source); ADD(t->names); ADD(t->constant); }
#undef ADD
#undef ADDS
    return b;
}

/* ---- by own ids, in a table of several segments and with its changes */
int64_t w5set_node(W5Many *s, uint32_t col, uint64_t row, int what, const W5Id *id, char *err, size_t errlen) {
    W5R *r; uint32_t lc; uint64_t at;
    if (ov_one(s, col, row, &r, &lc, &at, err, errlen)) return -2;
    return w5r_node(r, lc, at, what, id, err, errlen);
}
int w5set_nodes(W5Many *s, uint32_t col, int what, const W5Id *id, uint64_t **rows, uint64_t **nodes, uint64_t *n, char *err, size_t errlen) {
    uint64_t cap = 16, m = 0, *a = (uint64_t *)xmalloc(cap * 8), *b = (uint64_t *)xmalloc(cap * 8);
    *rows = *nodes = NULL; *n = 0;
    if (col >= s->ncols) { free(a); free(b); return rd_fail(err, errlen, "no such column"); }
#define IDS_ROOM(more) do { if (m + (more) > cap) { while (m + (more) > cap) cap *= 2; a = (uint64_t *)xrealloc(a, cap * 8); b = (uint64_t *)xrealloc(b, cap * 8); } } while (0)
    if (s->ov) {                                                       /* rows were changed or taken out: each one where it stands now */
        for (uint64_t q = 0; q < s->rows; q++) {
            const int64_t x = w5set_node(s, col, q, what, id, err, errlen);
            if (x == -2) goto bad;
            if (x >= 0) { IDS_ROOM(1); a[m] = q; b[m++] = (uint64_t)x; }
        }
    } else {
        const uint32_t g = s->col_group[col];
        for (uint32_t k = 0; k < s->gn[g]; k++) {
            uint64_t *x, *y, z;
            if (!w5set_at(s, g, k, err, errlen) || w5r_nodes(s->gf[g][k], s->col_local[col], what, id, &x, &y, &z, err, errlen)) goto bad;
            IDS_ROOM(z);
            for (uint64_t q = 0; q < z; q++) { a[m] = x[q] + s->gfirst[g][k]; b[m++] = y[q]; }
            free(x); free(y);
        }
    }
#undef IDS_ROOM
    *rows = a; *nodes = b; *n = m;
    return 0;
bad:
    free(a); free(b);
    return -1;
}
