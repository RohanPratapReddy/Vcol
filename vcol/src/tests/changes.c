/* Tables with trees, graphs and state machines that are changed: rows appended, updated, deleted, columns added, the file folded, versions kept, read and restored. After every step each row
 * is compared with the row the caller gave: its JSON, and the order the caller had. What does not go together must be refused at once, not by a later fold.
 *   changes [HOW_MANY [SEED]] */
#define MACHINES_NO_MAIN
#include "machines.c"

typedef struct { char *text[3]; uint64_t order[3]; int64_t id; } Row;   /* text NULL: a null. order: a hash of the old numbers */
typedef struct { Row *r; uint64_t n; } Rows;
static void rows_free(Rows *r) { for (uint64_t k = 0; k < r->n; k++) for (int c = 0; c < 3; c++) free(r->r[k].text[c]); free(r->r); r->r = NULL; r->n = 0; }
static char *dup_text(const char *s) { return s ? strcpy(malloc(strlen(s) + 1), s) : NULL; }
static Row row_copy(const Row *a) { Row b = *a; for (int c = 0; c < 3; c++) b.text[c] = dup_text(a->text[c]); return b; }
static Rows rows_copy(const Rows *a) { Rows b = {malloc((a->n + 1) * sizeof(Row)), a->n}; for (uint64_t k = 0; k < a->n; k++) b.r[k] = row_copy(&a->r[k]); return b; }
static void rows_put(Rows *a, const Row *r, uint64_t n) { a->r = realloc(a->r, (a->n + n + 1) * sizeof(Row)); for (uint64_t k = 0; k < n; k++) a->r[a->n++] = row_copy(&r[k]); }

typedef struct { Set t; GSet g; MSet m; int64_t *id; W5In in[4]; Rows rows; } Part;
static int c_shape, c_many, c_bfs, c_form, c_way, c_given, c_plain;     /* the settings all rows of one table share */
static int64_t next_id;
static uint64_t mix(uint64_t h, uint64_t x) { h ^= x + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2); return h * 0xBF58476D1CE4E5B9ull; }
/* the rows of a file with one segment, or of a table: JSON; orders only when there is one segment without waiting changes */
static int rows_read(W5Many *s, Rows *o, int orders) {
    static const char *const names[3] = {"tree", "graph", "machine"};
    memset(o, 0, sizeof *o);
    o->n = w5set_rows(s); o->r = calloc(o->n + 1, sizeof(Row));
    for (int c = 0; c < 4; c++) {
        W5Val v;
        const int64_t k = w5set_find_name(s, (const uint8_t *)(c == 3 ? "id" : names[c]), (uint32_t)strlen(c == 3 ? "id" : names[c]));
        if (k < 0 || w5set_values(s, (uint32_t)k, 0, o->n, &v, er, sizeof er)) return -1;
        for (uint64_t r = 0; r < o->n; r++) {
            if (c == 3) { o->r[r].id = ((int64_t *)v.data)[r]; continue; }
            if (v.valid && !v.valid[r]) continue;
            const uint64_t a = r ? v.ends[r - 1] : 0, l = v.ends[r] - a;
            o->r[r].text[c] = calloc(l + 1, 1); memcpy(o->r[r].text[c], v.bytes + a, l);
        }
        w5v_free(&v);
    }
    if (!orders || w5set_nfiles(s) > 1) return 0;                    /* the orders are read from the one image a small table has */
    W5R *r = w5set_file(s, 0, NULL);
    W5Tree t; W5Graph g; W5Machine m;
    const uint8_t *nm; uint32_t nl;
    for (uint32_t k = 0; k < w5r_ncols(r); k++) {
        nm = w5r_name(r, k, &nl);
        if (nl == 4 && !memcmp(nm, "tree", 4)) { if (w5t_read(r, k, 0, o->n, 0, &t, er, sizeof er)) return -1; for (uint64_t q = 0, a = 0; q < o->n; a = t.ends[q++]) for (uint64_t x = a; x < t.ends[q]; x++) o->r[q].order[0] = mix(o->r[q].order[0], t.order ? t.order[x] : x - a); w5t_free(&t); }
        if (nl == 5 && !memcmp(nm, "graph", 5)) { if (w5g_read(r, k, 0, o->n, 0, &g, er, sizeof er)) return -1; for (uint64_t q = 0, a = 0; q < o->n; a = g.edge_ends[q++]) for (uint64_t x = a; x < g.edge_ends[q]; x++) o->r[q].order[1] = mix(o->r[q].order[1], g.order ? g.order[x] : x - a); w5g_free(&g); }
        if (nl == 7 && !memcmp(nm, "machine", 7)) { if (w5sm_read(r, k, 0, o->n, &m, er, sizeof er)) return -1; for (uint64_t q = 0, a = 0; q < o->n; a = m.ends[1][q++]) for (uint64_t x = a; x < m.ends[1][q]; x++) o->r[q].order[2] = mix(o->r[q].order[2], m.order ? m.order[x] : x - a); w5sm_free(&m); }
    }
    return 0;
}
static W5Write how(void) { return (W5Write){.level = 1, .threads = 1, .read_speed = 100, .partition_rows = 1u << 20}; }
static void part_make(Part *p, uint64_t rows) {
    char keep[sizeof path];
    memset(p, 0, sizeof *p);
    set_make(&p->t, rows, 1 + rng() % 12, c_shape, 1, c_many, c_bfs);
    g_make(&p->g, rows, 1 + rng() % 9, rng() % 20, c_given, c_given == W5G_MEMBERS && (c_form == W5G_OUT || c_form == W5G_BOTH) ? c_form - 1 : c_form, c_way, 0);
    m_make(&p->m, rows, 1 + rng() % 7, rng() % 14, 1);
    p->m.m.unfit = W5SM_TO_FAULT; p->m.m.failed = W5SM_ERROR;
    if (c_plain) { p->g.g.edge_key = NULL; p->g.g.n_edge_fields = 1; p->t.t.nfields = 0; p->m.m.priority = NULL; p->m.m.payload = NULL; }
    p->id = malloc(rows * 8 + 8);
    for (uint64_t k = 0; k < rows; k++) p->id[k] = next_id++;
    p->in[0] = p->t.in; p->in[1] = p->g.in; p->in[2] = p->m.in; p->in[3] = ints("id", p->id, rows);
    p->in[0].name = (const uint8_t *)"tree"; p->in[0].name_len = 4;
    /* what these rows are, from a file of their own */
    memcpy(keep, path, sizeof path);
    snprintf(path + strlen(path), 20, ".part");
    W5Write w = how(); remove(path);
    CHECK(!w5_write(path, p->in, 4, &w, er, sizeof er), "a part: %s", er);
    W5Many *s = w5set_open(path, 2, er, sizeof er);
    CHECK(s && !rows_read(s, &p->rows, 1), "a part: %s", er);
    if (s) w5set_close(s);
    remove(path);
    memcpy(path, keep, sizeof path);
}
static void part_free_(Part *p) { set_free(&p->t); g_free(&p->g); m_free(&p->m); free(p->id); rows_free(&p->rows); }
static int rows_same(const Rows *a, const Rows *b, int orders, char *why, size_t n) {
    if (a->n != b->n) { snprintf(why, n, "%llu rows for %llu", (unsigned long long)b->n, (unsigned long long)a->n); return 0; }
    for (uint64_t k = 0; k < a->n; k++) {
        if (a->r[k].id != b->r[k].id) { snprintf(why, n, "row %llu: id", (unsigned long long)k); return 0; }
        for (int c = 0; c < 3; c++) {
            const char *x = a->r[k].text[c], *y = b->r[k].text[c];
            if (!x != !y || (x && strcmp(x, y))) { snprintf(why, n, "row %llu, column %d:\n  %.300s\n  %.300s", (unsigned long long)k, c, x ? x : "null", y ? y : "null"); return 0; }
#ifdef PART_ROWS                                                     /* a build with tiny pieces: 0 is a row of a table in several, where the order was not read */
            if (!a->r[k].order[c] || !b->r[k].order[c]) continue;
#endif
            if (orders && a->r[k].order[c] != b->r[k].order[c]) { snprintf(why, n, "row %llu, column %d: the order", (unsigned long long)k, c); return 0; }
        }
    }
    return 1;
}
static void compare(const char *what, const Rows *want, uint64_t version, int folded) {
    char why[900] = "";
    Rows got;
    W5Many *s = version ? w5set_open_at(path, 2, version, er, sizeof er) : w5set_open(path, 2, er, sizeof er);
    if (!s) { CHECK(0, "%s: %s", what, er); return; }
    const int bad = rows_read(s, &got, folded);
    CHECK(!bad && rows_same(want, &got, folded, why, sizeof why), "%s: %s", what, bad ? er : why);
    if (!version) CHECK(!w5set_verify(s, er, sizeof er), "%s: verify: %s", what, er);
    rows_free(&got); w5set_close(s);
}
static void run(uint64_t round) {
    struct { uint64_t version; Rows rows; } old[16];
    int no = 0;
    char what[120];
    c_shape = (int)(rng() % 4); c_many = (int)(rng() % 2); c_bfs = (int)(rng() % 2); c_form = 1 + (int)(rng() % 4); c_way = (int)(rng() % 3); c_given = (int)(rng() % 5); c_plain = rng() % 4 == 0;
    Part p; part_make(&p, 5 + rng() % 40);
    Rows now = rows_copy(&p.rows);
    W5Write w = how();
    remove(path);
    CHECK(!w5_write(path, p.in, 4, &w, er, sizeof er), "write: %s", er);
    part_free_(&p);
    const int keeps = round % 2;
    for (int step = 0; step < 9; step++) {
        const uint64_t kind = rng() % 6;
        uint64_t made = 0;
        w = how(); w.version_made = &made; w.versioned = keeps; w.level = rng() % 2 ? 1 : 3;
        Rows before = rows_copy(&now);
        int folded = 0, bad = 0;
        const char *name = "?";
        if (kind == 0) {
            name = "append"; part_make(&p, 1 + rng() % 12);
            bad = w5_append(path, p.in, 4, &w, NULL, er, sizeof er);
            rows_put(&now, p.rows.r, p.rows.n); part_free_(&p);
        } else if (kind == 1 && now.n) {
            name = "update rows";
            uint64_t m = 1 + rng() % (now.n < 6 ? now.n : 6), *at = malloc(m * 8), used = 0;
            for (uint64_t k = 0; k < now.n && used < m; k++) if (rng() % (now.n - k) < m - used) at[used++] = k;
            part_make(&p, m);
            const int from = (int)(rng() % 3), many = 1 + (int)(rng() % (uint64_t)(4 - from));      /* some columns */
            bad = w5_update_rows(path, at, m, p.in + from, (uint32_t)many, &w, er, sizeof er);
            for (uint64_t k = 0; k < m; k++) for (int c = from; c < from + many; c++) { if (c == 3) { now.r[at[k]].id = p.rows.r[k].id; continue; } free(now.r[at[k]].text[c]); now.r[at[k]].text[c] = dup_text(p.rows.r[k].text[c]); now.r[at[k]].order[c] = p.rows.r[k].order[c]; }
            free(at); part_free_(&p);
        } else if (kind == 2 && now.n > 6) {
            name = "delete";
            const uint64_t a = rng() % now.n, m = 1 + rng() % (now.n - a < 5 ? now.n - a : 5) - (now.n - a <= 5 && !a);
            bad = w5_delete(path, a, m, &w, er, sizeof er);
            for (uint64_t k = a; k < a + m; k++) for (int c = 0; c < 3; c++) free(now.r[k].text[c]);
            memmove(now.r + a, now.r + a + m, (now.n - a - m) * sizeof(Row)); now.n -= m;
        } else if (kind == 3) { name = "compact"; w.versioned = 0; bad = w5_compact(path, &w, er, sizeof er); folded = 1; }
        else if (kind == 4 && no) {
            name = "restore"; const int z = (int)(rng() % (uint64_t)no);
            bad = w5_restore(path, old[z].version, NULL, &w, er, sizeof er);
            rows_free(&now); now = rows_copy(&old[z].rows);
        } else if (kind == 5 && no) { name = "pack"; w.versioned = 0; bad = w5_versions_pack(path, 0, &w, er, sizeof er); }
        else { rows_free(&before); continue; }
        snprintf(what, sizeof what, "round %llu, step %d, %s%s", (unsigned long long)round, step, name, keeps ? ", versions" : "");
        CHECK(!bad, "%s: %s", what, er);
        if (made && no < 16) { old[no].version = made; old[no++].rows = before; } else rows_free(&before);
        if (bad) break;
        compare(what, &now, 0, folded);
        for (int z = 0; z < no; z++) if (rng() % 2) { char t[160]; snprintf(t, sizeof t, "%s; version %llu", what, (unsigned long long)old[z].version); compare(t, &old[z].rows, old[z].version, 0); }
    }
    w = how();
    CHECK(!w5_compact(path, &w, er, sizeof er), "round %llu, at the end: %s", (unsigned long long)round, er);
    compare("at the end", &now, 0, 1);
    if (!keeps) { char why[300]; CHECK(both("at the end", why) == 1, "at the end: the checker: %s", why); }
    for (int z = 0; z < no; z++) { compare("at the end, a version", &old[z].rows, old[z].version, 0); rows_free(&old[z].rows); }
    rows_free(&now);
}
/* what does not go together is refused, and the file is still the same and can still be folded */
static void refused_change(const char *what, const W5In *first, const W5In *second, const char *why) {
    W5Write w = how(); W5In one = *second;
    remove(path);
    CHECK(!w5_write(path, first, 1, &w, er, sizeof er), "%s: %s", what, er);
    one.name = first->name; one.name_len = first->name_len;
    int rc = w5_append(path, &one, 1, &w, NULL, er, sizeof er);
    CHECK(why ? rc && strstr(er, why) : !rc, "%s, append: %s", what, rc ? er : "accepted");
    uint64_t at[1] = {0}; one.rows = 1;
    rc = w5_update_rows(path, at, 1, &one, 1, &w, er, sizeof er);
    CHECK(why ? rc && strstr(er, why) : !rc, "%s, update: %s", what, rc ? er : "accepted");
    CHECK(!w5_compact(path, &w, er, sizeof er), "%s, compact: %s", what, er);
    CHECK(both(what, NULL) == 1, "%s", what);
}
static void refusals(void) {
    MSet a, b; GSet g, h; Set s, t;
    m_small(&a); m_small(&b); b.m.unfit = W5SM_IGNORE; refused_change("other settings", &a.in, &b.in, "same settings"); m_free(&b);
    m_small(&b); double *x = calloc(8, 8); b.sf[0].values = x; b.sf[0].nk = 'f'; refused_change("a field of another type", &a.in, &b.in, "another type"); free(x); m_free(&b);
    m_small(&b); b.sf[0].name = (const uint8_t *)"other"; refused_change("another field", &a.in, &b.in, NULL); m_free(&b); m_free(&a);
    g_small(&g, W5G_BOTH, 0); g_small(&h, W5G_LIST, 1); refused_change("another form and direction", &g.in, &h.in, NULL);
    h.g.node_kind = NULL; refused_change("no kinds", &g.in, &h.in, "kinds"); g_free(&g); g_free(&h);
    g_small(&g, W5G_BOTH, 0); g_make(&h, 1, 4, 5, W5G_MEMBERS, W5G_IN, 0, 0);
    if (h.t) { refused_change("edges with members beside edges with two ends", &g.in, &h.in, "cannot stand in one column"); refused_change("edges with two ends beside edges with members", &h.in, &g.in, "cannot stand in one column"); }
    g_free(&h); g_make(&h, 1, 3, 0, W5G_MEMBERS, W5G_IN, 0, 0); refused_change("no edges", &g.in, &h.in, NULL); refused_change("no edges first", &h.in, &g.in, NULL); g_free(&g); g_free(&h);
    small(&s, 0, 0, 0, 0, 0); small(&t, 1, 0, 0, 0, 0); t.t.slot = t.slot; refused_change("depth and link, slots", &s.in, &t.in, NULL); set_free(&s); set_free(&t);
}
/* trees whose nodes hold graphs, changed */
static void inside(void) {
    Set s; GSet g; small(&s, 1, 0, 0, 0, 0);
    g_make(&g, s.ends[s.rows - 1], 5, 9, W5G_PAIRS, W5G_OUT, 0, 0); s.t.fields = &g.in; s.t.nfields = 1;
    W5Write w = how();
    remove(path); CHECK(!w5_write(path, &s.in, 1, &w, er, sizeof er), "inside: %s", er);
    W5Many *m = w5set_open(path, 2, er, sizeof er); W5Val a = {0}, b = {0};
    CHECK(m && !w5set_values(m, 0, 0, s.rows, &a, er, sizeof er), "inside: %s", er); w5set_close(m);
    CHECK(!w5_append(path, &s.in, 1, &w, NULL, er, sizeof er) && !w5_delete(path, 0, s.rows, &w, er, sizeof er) && !w5_compact(path, &w, er, sizeof er), "inside: %s", er);
    m = w5set_open(path, 2, er, sizeof er);
    CHECK(m && !w5set_values(m, 0, 0, s.rows, &b, er, sizeof er), "inside: %s", er); w5set_close(m);
    CHECK(a.ends && b.ends && a.ends[s.rows - 1] == b.ends[s.rows - 1] && !memcmp(a.bytes, b.bytes, a.ends[s.rows - 1]), "inside: another value");
    w5v_free(&a); w5v_free(&b); g_free(&g); set_free(&s);
}
/* what is shown as JSON, read back and written again, is shown as the same JSON */
static void texts(uint64_t round) {
    static const int kinds[3] = {W5I_TREE, W5I_GRAPH, W5I_MACHINE};
    char other[320];
    Part p; part_make(&p, 1 + rng() % 30);
    p.m.m.unfit = (int)(rng() % 2); p.m.m.failed = (int)(rng() % 2);
    W5Write w = how(); W5In in[3]; W5Keep k = {0}; W5Val v[3] = {{0}}, z[3] = {{0}};
    remove(path); CHECK(!w5_write(path, p.in, 3, &w, er, sizeof er), "texts: %s", er);
    W5Many *s = w5set_open(path, 2, er, sizeof er);
    if (!s) { CHECK(0, "texts: %s", er); return; }
    int bad = 0;
    for (int c = 0; c < 3 && !bad; c++) {
        bad = w5set_values(s, (uint32_t)c, 0, w5set_rows(s), &v[c], er, sizeof er) != 0;
        CHECK(!bad, "round %llu, texts: %s", (unsigned long long)round, er);
        W5In t = {.name = p.in[c].name, .name_len = p.in[c].name_len, .bytes = v[c].bytes, .ends = v[c].ends, .valid = v[c].valid, .rows = v[c].rows};
        if (!bad) { bad = w5_nested_json(&t, kinds[c], NULL, 0, &in[c], &k, er, sizeof er); CHECK(!bad, "round %llu, read: %s", (unsigned long long)round, er); }
    }
    w5set_close(s);
    snprintf(other, sizeof other, "%s.two", path);
    if (!bad) { bad = w5_write(other, in, 3, &w, er, sizeof er); CHECK(!bad, "round %llu, written again: %s", (unsigned long long)round, er); }
    s = bad ? NULL : w5set_open(other, 2, er, sizeof er);
    for (int c = 0; c < 3 && s; c++) {
        CHECK(!w5set_values(s, (uint32_t)c, 0, w5set_rows(s), &z[c], er, sizeof er), "texts: %s", er);
        for (uint64_t r = 0, a = 0, b = 0; z[c].ends && r < v[c].rows; a = v[c].ends[r], b = z[c].ends[r++]) {
            const uint64_t x = v[c].ends[r] - a, y = z[c].ends[r] - b;
            const int same = x == y && !memcmp(v[c].bytes + a, z[c].bytes + b, x);
            CHECK(same, "round %llu, column %d, row %llu:\n  %.*s\n  %.*s", (unsigned long long)round, c, (unsigned long long)r, (int)(x < 700 ? x : 700), v[c].bytes + a, (int)(y < 700 ? y : 700), z[c].bytes + b);
            if (!same) break;
        }
        w5v_free(&z[c]);
    }
    if (s) w5set_close(s);
    for (int c = 0; c < 3; c++) w5v_free(&v[c]);
    remove(other); w5b_keep_free(&k); part_free_(&p);
}
/* one JSON text of a kind: read, written, shown. want NULL: the same text; why: it is refused, and says this */
static void one_text(int kind, const char *text, const char *types, const char *want, const char *why) {
    const uint64_t ends[1] = {strlen(text)};
    W5In t = {.name = (const uint8_t *)"x", .name_len = 1, .bytes = (const uint8_t *)text, .ends = ends, .rows = 1}, in; W5Keep k = {0}; W5Val v = {0};
    W5Write w = how();
    remove(path);
    const int bad = w5_nested_json(&t, kind, types, types ? strlen(types) : 0, &in, &k, er, sizeof er) || w5_write(path, &in, 1, &w, er, sizeof er);
    if (why) CHECK(bad && strstr(er, why), "%s: %s", text, bad ? er : "accepted");
    else CHECK(!bad, "%s: %s", text, er);
    W5Many *s = bad ? NULL : w5set_open(path, 2, er, sizeof er);
    if (s && !w5set_values(s, 0, 0, 1, &v, er, sizeof er)) { if (!want) want = text; CHECK(v.ends[0] == strlen(want) && !memcmp(v.bytes, want, v.ends[0]), "%s\n  gave %.*s", text, (int)v.ends[0], v.bytes); w5v_free(&v); }
    if (s) { w5set_close(s); CHECK(both(text, NULL) == 1, "%s", text); }
    w5b_keep_free(&k);
}
static void hand_written(void) {
    const int T = W5I_TREE, G = W5I_GRAPH, M = W5I_MACHINE;
    one_text(T, "{\"kind\":\"dir\",\"id\":\"a\",\"size\":1,\"children\":[{\"kind\":\"file\",\"id\":\"b\",\"size\":null}]}", NULL, NULL, NULL);
    one_text(T, "[{\"a\":1.5},{\"a\":-0.0,\"children\":[{\"a\":1e300}]}]", NULL, "[{\"a\":1.5},{\"a\":-0.0,\"children\":[{\"a\":1e+300}]}]", NULL);
    one_text(T, "[]", NULL, NULL, NULL);
    one_text(T, "{}", NULL, NULL, NULL);
    one_text(T, "{\"$kind\":\"k\",\"kind\":3,\"$children\":[{\"$kind\":\"l\",\"kind\":null,\"children\":7}],\"children\":8}", NULL, "{\"$kind\":\"k\",\"kind\":3,\"children\":8,\"$children\":[{\"$kind\":\"l\",\"kind\":null,\"children\":7}]}", NULL);
    one_text(T, "{\"id\":1,\"children\":[{\"id\":1}]}", NULL, NULL, NULL);                 /* not different: a field */
    one_text(T, "{\"v\":1,\"children\":[{\"v\":\"x\"},{\"v\":[1,{\"q\":null}]},{\"v\":18446744073709551616}]}", NULL, NULL, NULL);
    one_text(T, "{\"v\":18446744073709551615}", NULL, NULL, NULL);
    one_text(T, "{\"v\":3}", "{\"v\":\"f64\"}", "{\"v\":3.0}", NULL);
    one_text(T, "{\"v\":300}", "{\"v\":\"u8\"}", NULL, "is not a u8");
    one_text(T, "{\"v\":300}", "{\"v\":\"what\"}", NULL, "is none of");
    one_text(T, "{\"children\":[3]}", NULL, NULL, "a tree is an object");
    one_text(T, "7", NULL, NULL, "a tree is an object");
    one_text(T, "{\"a\":", NULL, NULL, "row 0");
    one_text(G, "{\"nodes\":[{\"id\":\"a\"},{\"id\":\"b\"}],\"edges\":[{\"source\":\"b\",\"target\":\"a\",\"w\":2}],\"directed\":true}", NULL, NULL, NULL);
    one_text(G, "{\"nodes\":[{},{}],\"edges\":[{\"source\":1,\"target\":0}]}", NULL, "{\"nodes\":[{},{}],\"edges\":[{\"source\":1,\"target\":0}],\"directed\":true}", NULL);
    one_text(G, "{\"nodes\":[{},{}],\"edges\":[{\"source\":0,\"target\":1,\"directed\":false},{\"source\":1,\"target\":0,\"directed\":true}],\"directed\":\"mixed\"}", NULL, NULL, NULL);
    one_text(G, "{\"nodes\":[{\"id\":\"a\"}],\"edges\":[{\"source\":\"a\",\"target\":\"z\"}]}", NULL, NULL, "is not the id of a node");
    one_text(G, "{\"nodes\":[{\"id\":\"a\"},{\"id\":\"a\"}],\"edges\":[]}", NULL, NULL, "another node has its id");
    one_text(G, "{\"nodes\":[{}],\"edges\":[{\"source\":0,\"target\":1}]}", NULL, NULL, "is not the number of a node");
    one_text(G, "{\"nodes\":[],\"edges\":[],\"extra\":1}", NULL, NULL, "no member 'extra'");
    one_text(G, "{\"nodes\":[{\"id\":\"a\"},{\"id\":\"b\"}],\"edges\":[{\"members\":[{\"node\":\"b\",\"side\":\"target\",\"n\":2},{\"node\":\"a\",\"n\":null},{\"node\":\"b\",\"n\":1}],\"w\":1},{\"members\":[],\"w\":null}],\"directed\":true,\"hyper\":true}", NULL, "{\"nodes\":[{\"id\":\"a\"},{\"id\":\"b\"}],\"edges\":[{\"w\":1,\"members\":[{\"node\":\"b\",\"side\":\"target\",\"n\":2},{\"node\":\"a\",\"n\":null},{\"node\":\"b\",\"n\":1}]},{\"w\":null,\"members\":[]}],\"directed\":true,\"hyper\":true}", NULL);
    one_text(G, "{\"hyper\":true,\"nodes\":[{},{}],\"edges\":[{\"$members\":[{\"node\":1},{\"node\":0}],\"members\":5}],\"directed\":false}", NULL, "{\"nodes\":[{},{}],\"edges\":[{\"members\":5,\"$members\":[{\"node\":1},{\"node\":0}]}],\"directed\":false,\"hyper\":true}", NULL);
    one_text(G, "{\"nodes\":[],\"edges\":[],\"directed\":true,\"hyper\":true}", NULL, NULL, NULL);
    one_text(G, "{\"nodes\":[{}],\"edges\":[{\"members\":[{\"node\":1}]}],\"hyper\":true}", NULL, NULL, "its node is not the number of a node");
    one_text(G, "{\"nodes\":[{}],\"edges\":[{\"members\":[{\"node\":0,\"side\":\"left\"}]}],\"hyper\":true}", NULL, NULL, "a side is");
    one_text(G, "{\"nodes\":[{}],\"edges\":[{\"members\":[{\"node\":0,\"side\":\"source\"}]}],\"directed\":false,\"hyper\":true}", NULL, NULL, "a side in an edge without direction");
    one_text(G, "{\"nodes\":[{}],\"edges\":[{\"members\":[3]}],\"hyper\":true}", NULL, NULL, "is a list of objects");
    one_text(G, "{\"nodes\":[{}],\"edges\":[{\"source\":0,\"target\":0}],\"hyper\":true}", NULL, NULL, "has a list of members");
    one_text(G, "{\"nodes\":[],\"edges\":[],\"hyper\":1}", NULL, NULL, "hyper is true or false");
    one_text(M, "{\"states\":[{\"id\":\"new\",\"start\":true},{\"id\":\"paid\",\"end\":true}],\"transitions\":[{\"source\":\"new\",\"target\":\"paid\",\"event\":\"pay\",\"guard\":\"enough\"}]}", NULL,
        "{\"states\":[{\"id\":\"new\",\"start\":true},{\"id\":\"paid\",\"end\":true}],\"transitions\":[{\"source\":\"new\",\"target\":\"paid\",\"on\":\"event\",\"event\":\"pay\",\"guard\":\"enough\"}],\"events\":[{\"id\":\"pay\"}],\"functions\":[{\"id\":\"enough\",\"for\":\"guard\"}],\"unfit\":\"error\",\"failed\":\"error\"}", NULL);
    one_text(M, "{\"states\":[{\"id\":\"a\",\"start\":true}],\"transitions\":[{\"source\":\"a\",\"target\":\"b\",\"event\":\"e\"}]}", NULL, NULL, "target is not the name of a state");
    one_text(M, "{\"states\":[{\"id\":\"a\",\"start\":true}],\"transitions\":[{\"source\":\"a\",\"target\":\"a\",\"event\":\"e\"}],\"events\":[]}", NULL, NULL, "event is not the name of an event");
    one_text(M, "{\"states\":[{\"id\":\"a\"}],\"transitions\":[]}", NULL, NULL, "start");
    one_text(M, "{\"states\":[{\"start\":true}],\"transitions\":[]}", NULL, NULL, "needs a name");
}
/* JSON with bytes changed, taken out and doubled: refused or written, and what is written is valid */
static void damaged_texts(uint64_t many) {
    static const char *const seed[4] = {
        "{\"kind\":\"dir\",\"id\":1,\"slot\":0,\"a\":1.5,\"children\":[{\"kind\":\"f\",\"id\":2,\"slot\":0,\"a\":null},{\"kind\":\"f\",\"id\":3,\"slot\":1,\"a\":2,\"children\":[{\"kind\":\"g\",\"id\":4,\"slot\":0}]}]}",
        "{\"nodes\":[{\"kind\":\"k\",\"id\":\"a\"},{\"kind\":\"l\",\"id\":\"b\"}],\"edges\":[{\"source\":\"a\",\"target\":\"b\",\"directed\":true,\"w\":[1]},{\"source\":\"b\",\"target\":\"b\",\"directed\":false}],\"directed\":\"mixed\"}",
        "{\"states\":[{\"id\":\"a\",\"start\":true,\"enter\":\"f\"},{\"id\":\"b\",\"end\":true}],\"transitions\":[{\"source\":\"a\",\"target\":\"b\",\"event\":\"e\",\"priority\":1},{\"source\":null,\"goes\":\"previous\",\"on\":\"time\",\"after\":5},{\"source\":\"a\",\"target\":\"a\",\"on\":\"value\",\"value\":3}],\"variables\":[{\"id\":\"v\",\"start\":[1]}],\"unfit\":\"ignore\"}",
        "{\"nodes\":[{\"id\":\"a\"},{\"id\":\"b\"}],\"edges\":[{\"members\":[{\"node\":\"a\",\"side\":\"source\",\"n\":1},{\"node\":\"b\"}],\"w\":2},{\"members\":[]}],\"directed\":true,\"hyper\":true}"};
    uint64_t taken = 0;
    for (uint64_t q = 0; q < many; q++) {
        const int c = (int)(q % 4);
        char t[1200]; size_t n = strlen(seed[c]);
        memcpy(t, seed[c], n);
        for (uint64_t z = 1 + rng() % 3; z--;) {
            const size_t at = rng() % n, l = 1 + rng() % (n - at < 12 ? n - at : 12);
            if (rng() % 3 == 0) t[at] = "{}[],:\"0-9$ntf\\ae."[rng() % 19];
            else if (rng() % 2 && n > l + 40) { memmove(t + at, t + at + l, n - at - l); n -= l; }
            else { const size_t to = rng() % n; char w[12]; memcpy(w, t + at, l); if (n + l < sizeof t) { memmove(t + to + l, t + to, n - to); memcpy(t + to, w, l); n += l; } }
        }
        const uint64_t ends[1] = {n};
        W5In x = {.name = (const uint8_t *)"x", .name_len = 1, .bytes = (const uint8_t *)t, .ends = ends, .rows = 1}, in; W5Keep k = {0}; W5Write w = how();
        remove(path);
        if (!w5_nested_json(&x, (const int[]){W5I_TREE, W5I_GRAPH, W5I_MACHINE, W5I_GRAPH}[c], NULL, 0, &in, &k, er, sizeof er) && !w5_write(path, &in, 1, &w, er, sizeof er)) { char why[300] = ""; taken++; CHECK(both("damaged text", why) == 1, "%.*s: %s", (int)n, t, why); }
        w5b_keep_free(&k);
    }
    CHECK(taken || many < 50, "damaged texts: all refused");
}
/* batches of a few rows, gathered and written as fewer segments; then all of it through a scan into another table, and rows replaced by a stream */
static void streamed(uint64_t round) {
    static const uint64_t sizes[] = {1, 7, 40, 1u << 20};
    char home[sizeof path], what[60];
    W5StreamOpt o = {.mode = W5SW_NEW, .batch_rows = sizes[rng() % 4]};
    W5Write w = how(); Rows want = {0};
    uint64_t total = 0, waiting = 0;
    snprintf(what, sizeof what, "round %llu, streamed", (unsigned long long)round);
    remove(path);
    W5StreamWriter *sw = w5sw_open_opt(path, &w, &o, er, sizeof er);
    CHECK(sw != NULL, "%s: %s", what, er);
    if (!sw) return;
    for (uint64_t k = 2 + rng() % 12; k--;) {
        Part p; part_make(&p, 1 + rng() % 9);
        CHECK(!w5sw_push(sw, p.in, 4, er, sizeof er), "%s: %s", what, er);
        rows_put(&want, p.rows.r, p.rows.n);
        part_free_(&p);                                                 /* what waits belongs to the writer */
    }
    CHECK(o.batch_rows < 100 || (w5sw_rows(sw, &waiting) == want.n && waiting == want.n), "%s: %llu rows wait", what, (unsigned long long)waiting);
    CHECK(!w5sw_finish(sw, &total, er, sizeof er) && total == want.n, "%s: %s", what, er);
    compare(what, &want, 0, 0);
    memcpy(home, path, sizeof path);
    W5Many *s = w5set_open(home, 2, er, sizeof er);
    W5ScanOpt so = {.batch_rows = 5};
    W5Scan *sc = s ? w5scan_open_opt(s, &so, er, sizeof er) : NULL;
    snprintf(path + strlen(path), 8, ".two"); remove(path);
    sw = sc ? w5sw_open_opt(path, &w, &o, er, sizeof er) : NULL;
    CHECK(sw && !w5sw_push_scan(sw, sc, er, sizeof er), "%s: a scan: %s", what, er);
    if (sw) { CHECK(!w5sw_finish(sw, &total, er, sizeof er), "%s: a scan: %s", what, er); compare("scanned", &want, 0, 0); }
    if (sc) w5scan_close(sc);
    if (s) w5set_close(s);
    remove(path);
    memcpy(path, home, sizeof path);
    rows_free(&want);
}
#ifndef CHANGES_NO_MAIN
/* a list that says how something is undone is never compressed: its bytes stand in the file one behind the other, whatever could be saved, and its numbers take only the bytes they need */
static void plain_lists(void) {
    enum { N = 20000, L = 40 };
    static uint8_t b[N * L]; static uint64_t ends[N];
    memset(b, 'a', sizeof b); for (uint64_t k = 0; k < N; k++) ends[k] = (k + 1) * L;
    for (int how = 0; how < 6; how++) {                               /* 0, 1: marked; 2, 3: by the name of old differences; 4, 5: an ordinary column. Odd: with optimize */
        W5In c; memset(&c, 0, sizeof c);
        c.kind = W5I_FILES; c.arr.code = 0xE1; c.rows = N; c.bytes = b; c.ends = ends; c.plain = how < 2;
        c.name = (const uint8_t *)(how == 2 || how == 3 ? "vcol.old.x" : "x"); c.name_len = how == 2 || how == 3 ? 10 : 1;
        W5Write w; w5_write_defaults(&w); w.optimize = how & 1;
        CHECK(!w5_write(path, &c, 1, &w, er, sizeof er), "plain list %d: %s", how, er);
        FILE *f = fopen(path, "rb"); static uint8_t all[4 * N * L]; const size_t n = f ? fread(all, 1, sizeof all, f) : 0; if (f) fclose(f);
        uint64_t most = 0, run = 0;                                   /* the bytes of the list that stand there as they are */
        for (size_t k = 0; k < n; k++) if (all[k] == 'a') most += ++run == 64 ? 64 : run > 64; else run = 0;
        if (how < 4) CHECK(most >= N * L && n < N * L + N * 3 + 20000, "plain list %d: %llu of %d bytes as they are, file %llu", how, (unsigned long long)most, N * L, (unsigned long long)n);
        else CHECK(n < N * L / 20, "ordinary column %d: %llu bytes", how, (unsigned long long)n);
        W5Many *m = w5set_open(path, 2, er, sizeof er); W5Val v; memset(&v, 0, sizeof v);
        CHECK(m && !w5set_values(m, 0, 0, N, &v, er, sizeof er) && v.ends && !memcmp(v.ends, ends, sizeof ends) && !memcmp(v.bytes, b, sizeof b), "plain list %d comes back: %s", how, er);
        w5v_free(&v); if (m) w5set_close(m);
    }
}
int main(int n, char **a) {
    const uint64_t many = n > 1 ? strtoull(a[1], NULL, 0) : 60;
    if (n > 2) rs = strtoull(a[2], NULL, 0) * 2654435761u + 1;
    snprintf(path, sizeof path - 40, "%s/changes_%d.vcol", getenv("TMPDIR") ? getenv("TMPDIR") : ".", (int)getpid());
    refusals(); inside(); hand_written(); plain_lists();
    for (uint64_t k = 0; k < many * 3; k++) { c_shape = (int)(rng() % 4); c_many = (int)(rng() % 2); c_bfs = 0; c_form = W5G_LIST; c_way = (int)(rng() % 3); c_given = (int)(rng() % 5); c_plain = rng() % 4 == 0; texts(k); }
    damaged_texts(many * 20);
    for (uint64_t k = 0; k < many; k++) { c_shape = (int)(rng() % 4); c_many = (int)(rng() % 2); c_bfs = 0; c_form = 1 + (int)(rng() % 4); c_way = (int)(rng() % 3); c_given = (int)(rng() % 5); c_plain = rng() % 4 == 0; streamed(k); }
    for (uint64_t k = 0; k < many; k++) run(k);
    remove(path);
    printf("changes: %d checks, %d failed\n", good_ + bad_, bad_);
    return bad_ != 0;
}
#endif
