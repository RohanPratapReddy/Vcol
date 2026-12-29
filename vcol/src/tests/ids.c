/* From own ids to nodes and edges (SPEC 19.20): every id of random trees and graphs is asked for, with each kind of index and without one, in files, in tables that were changed, and in files
 * whose index was damaged. The answer must be the place where a full read finds the id; ids that nobody has must not be found.
 *   ids [HOW_MANY [SEED]] */
#define CHANGES_NO_MAIN
#include "changes.c"

/* keys of n nodes in rows that end at ends: different within a row, the same ones in many rows. type 0: i8, 1: u8, 2: text, 3: long texts */
typedef struct { W5In in; int64_t *num; uint8_t *text, *valid; uint64_t *end; } Ids;
static void ids_make(Ids *k, const uint64_t *ends, uint64_t rows, int type, int nulls) {
    const uint64_t n = rows ? ends[rows - 1] : 0;
    memset(k, 0, sizeof *k);
    k->num = malloc(n * 8 + 8); k->text = malloc(n * 420 + 1); k->valid = malloc(n + 1); k->end = malloc(n * 8 + 8);
    uint64_t at = 0;
    for (uint64_t r = 0, x = 0; r < rows; r++) {
        const uint64_t a = x, by = 1 + 2 * (rng() % 500), off = rng() % 50;
        for (; x < ends[r]; x++) {
            const uint64_t v = ((x - a) ^ (off & 7)) * by + off;
            k->num[x] = type ? (int64_t)(v << 50 ^ v) : (int64_t)v - 300;
            k->valid[x] = !nulls || rng() % 5 != 0;
            if (k->valid[x] && !(type == 2 && v == 0)) { at += (uint64_t)sprintf((char *)k->text + at, "%s%llu", type == 3 ? "a/long/name/" : "n", (unsigned long long)v); if (type == 3 && v % 9 == 0) { memset(k->text + at, 'x', 300); at += 300; } }
            k->end[x] = at;                                             /* one of the texts is empty */
        }
    }
    k->in = (W5In){.name = (const uint8_t *)"key", .name_len = 3, .rows = n, .valid = nulls ? k->valid : NULL};
    if (type < 2) { k->in.kind = W5I_NUMBERS; k->in.values = k->num; k->in.nw = 8; k->in.nk = type ? 'u' : 'i'; } else { k->in.kind = W5I_TEXT; k->in.bytes = k->text; k->in.ends = k->end; }
}
static void ids_free(Ids *k) { free(k->num); free(k->text); free(k->valid); free(k->end); }

typedef struct { Set t; GSet g; Ids k[3]; W5In in[2]; } Two;
static int d_type, d_nulls, d_find[3], d_shape, d_bfs, d_many, d_form, d_way;
static void two_make(Two *w, uint64_t rows, uint64_t most) {
    memset(w, 0, sizeof *w);
    set_make(&w->t, rows, most, d_shape, 1, d_many, d_bfs);
    g_make(&w->g, rows, most, most + 5, 0, d_form, d_way, 0);
    ids_make(&w->k[0], w->t.ends, rows, d_type, d_nulls); ids_make(&w->k[1], w->g.ne, rows, (d_type + 1) % 4, d_nulls); ids_make(&w->k[2], w->g.ee, rows, (d_type + 2) % 4, d_nulls);
    w->t.t.key = &w->k[0].in; w->g.g.node_key = &w->k[1].in; w->g.g.edge_key = &w->k[2].in;
    w->t.t.find = d_find[0]; w->g.g.node_find = d_find[1]; w->g.g.edge_find = d_find[2];
    w->in[0] = w->t.in; w->in[1] = w->g.in;
    w->in[0].name = (const uint8_t *)"tree"; w->in[0].name_len = 4; w->in[1].name = (const uint8_t *)"graph"; w->in[1].name_len = 5;
}
static void two_free(Two *w) { set_free(&w->t); g_free(&w->g); for (int z = 0; z < 3; z++) ids_free(&w->k[z]); }
static void d_settings(void) { d_type = (int)(rng() % 4); d_nulls = (int)(rng() % 2); for (int z = 0; z < 3; z++) d_find[z] = (int)(rng() % 4) - 1; d_shape = (int)(rng() % 4); d_bfs = (int)(rng() % 2); d_many = (int)(rng() % 2); d_form = 1 + (int)(rng() % 4); d_way = (int)(rng() % 3); }
/* the kinds of index a file has, for the tree, the nodes and the edges: -1 none, 0 by row, 1 for all */
static void indexes(int got[3]) {
    V5cFile *f = v5c_open(path, 0, 0, 2 | V5C_KNOWS, er, sizeof er);
    V5cCol c, p; got[0] = got[1] = got[2] = -1;
    if (!f) { CHECK(0, "indexes: %s", er); return; }
    for (uint32_t k = 0; !v5c_col(f, k, &c); k++) if (c.role == W5R_KEYS && !v5c_col(f, c.parent, &p)) got[p.role == W5R_NODES ? 1 : p.role == W5R_EDGES ? 2 : 0] = c.extra[17];
    v5c_close(f);
}
static W5Id id_of(const W5Val *v, uint64_t x) {
    if (v->kind == W5V_BYTES) { const uint64_t a = x ? v->ends[x - 1] : 0; return (W5Id){v->ends[x] > a ? v->bytes + a : (const uint8_t *)"", v->ends[x] - a, 0}; }
    W5Id o = {0}; memcpy(&o.number, (const uint8_t *)v->data + 8 * x, 8); return o;
}
/* every id of a file with one segment, one by one and over all rows */
static void ask(const char *what) {
    W5R *r = w5r_open(path, 0, 0, 2, er, sizeof er);
    W5Many *s = w5set_open(path, 2, er, sizeof er);
    W5Tree t; W5Graph g;
    if (!r || !s || w5t_read(r, 0, 0, w5r_rows(r), 1, &t, er, sizeof er)) { CHECK(0, "%s: %s", what, er); return; }
    if (w5g_read(r, 1, 0, w5r_rows(r), 1, &g, er, sizeof er)) { CHECK(0, "%s: %s", what, er); return; }
    const struct { uint32_t col; int what; const uint64_t *ends; const W5NodeData *d; } z[3] = {{0, 0, t.ends, &t.d}, {1, 0, g.node_ends, &g.nodes}, {1, 1, g.edge_ends, &g.edges}};
    for (int q = 0; q < 3; q++) {
        const W5Val *v = &z[q].d->key;
        const uint64_t rows = t.rows, n = rows ? z[q].ends[rows - 1] : 0, step = 1 + n / 1500;
        uint64_t wrong = 0, asked = 0;
        for (uint64_t row = 0, x = 0; row < rows; row++) for (const uint64_t a = x; x < z[q].ends[row]; x++) {
            if ((x % step) || (v->valid && !v->valid[x])) continue;
            const W5Id id = id_of(v, x);
            asked++;
            const int64_t got = x % 2 ? w5r_node(r, z[q].col, row, z[q].what, &id, er, sizeof er) : w5set_node(s, z[q].col, row, z[q].what, &id, er, sizeof er);
            if (got != (int64_t)(x - a) && !wrong++) CHECK(0, "%s: part %d, row %llu, node %llu: %lld %s", what, q, (unsigned long long)row, (unsigned long long)(x - a), (long long)got, got == -2 ? er : "");
            if (asked % 40) continue;
            uint64_t *rs_, *ns, m, want = 0, y = 0;                     /* the same id in all rows */
            if (w5set_nodes(s, z[q].col, z[q].what, &id, &rs_, &ns, &m, er, sizeof er)) { CHECK(0, "%s: %s", what, er); continue; }
            int ok = 1;
            for (uint64_t w = 0; w < rows; w++) for (const uint64_t b = y; y < z[q].ends[w]; y++) {
                if (v->valid && !v->valid[y]) continue;
                const W5Id o = id_of(v, y);
                if (o.number != id.number || o.len != id.len || (o.len && memcmp(o.text, id.text, o.len))) continue;
                ok &= want < m && rs_[want] == w && ns[want] == y - b; want++;
            }
            CHECK(ok && want == m, "%s: part %d: %llu rows with an id, not %llu", what, q, (unsigned long long)m, (unsigned long long)want);
            free(rs_); free(ns);
        }
        CHECK(!wrong, "%s: part %d: %llu of %llu wrong", what, q, (unsigned long long)wrong, (unsigned long long)asked);
        for (int no = 0; no < 6 && rows; no++) {                         /* nobody has these; ids of the other type are refused */
            const W5Id id = v->kind == W5V_BYTES ? (W5Id){(const uint8_t *)"nobody", (uint64_t)no, 0} : (W5Id){NULL, 0, no ? -1000 - no : INT64_MIN}, other = v->kind == W5V_BYTES ? (W5Id){0} : (W5Id){(const uint8_t *)"1", 1, 0};
            if (v->kind == W5V_BYTES && no < 2) continue;
            const uint64_t row = rng() % rows;
            const int64_t a = w5r_node(r, z[q].col, row, z[q].what, &id, er, sizeof er), b = w5r_node(r, z[q].col, row, z[q].what, &other, er, sizeof er);
            CHECK(a == -1 && b == -2 && strstr(er, "the ids of this column are"), "%s: part %d: %lld, %lld: %s", what, q, (long long)a, (long long)b, er);
        }
    }
    const W5Id any = {0};
    CHECK(w5r_node(r, 0, 0, 1, &any, er, sizeof er) == -2 && w5r_node(r, 1, 0, 2, &any, er, sizeof er) == -2 && w5r_node(r, 9, 0, 0, &any, er, sizeof er) == -2 && w5r_node(r, 0, t.rows, 0, &any, er, sizeof er) == -2, "%s: a wrong question was answered", what);
    w5t_free(&t); w5g_free(&g); w5set_close(s); w5r_close(r);
}
static void files(uint64_t round) {
    Two a; char what[80]; int got[3];
    d_settings();
    const uint64_t rows = rng() % 5 ? 1 + rng() % 60 : 1;
    two_make(&a, rows, rows == 1 ? 1 + rng() % 9000 : 1 + rng() % 40);
    snprintf(what, sizeof what, "round %llu, ids %d", (unsigned long long)round, d_type);
    CHECK(!put(a.in, 2, 1), "%s: %s", what, er);
    indexes(got);
    const uint64_t *const ends[3] = {a.t.ends, a.g.ne, a.g.ee};
    for (int z = 0; z < 3; z++) {
        uint64_t most = 0, all = 0;
        for (uint64_t r = 0, x = 0; r < rows; r++) { uint64_t m = 0; for (; x < ends[z][r]; x++) m += !a.k[z].in.valid || a.k[z].valid[x]; all += m; if (m > most) most = m; }
        const int want = !all ? -1 : d_find[z] == W5IDS_NEVER ? -1 : d_find[z] == W5IDS_AUTO ? (most > 65536 ? 0 : -1) : d_find[z] == W5IDS_ALL;
        CHECK(got[z] == want, "%s: part %d: index %d, not %d", what, z, got[z], want);
    }
    CHECK(both(what, NULL) == 1, "%s", what);
    ask(what);
    two_free(&a);
}
/* a table that is changed: the answers are those of the folded file, and the kind of index stays */
static void changed(uint64_t round) {
    Two a, b, c, d; char what[80]; int got[3];
    d_settings();
    for (int z = 0; z < 3; z++) d_find[z] = 1 + (int)(rng() % 2);
    const uint64_t rows = 20 + rng() % 30;
    W5Write w = how();
    snprintf(what, sizeof what, "changed %llu", (unsigned long long)round);
    two_make(&a, rows, 20); two_make(&b, 7, 20); two_make(&c, 3, 20); two_make(&d, 1, 20);
    remove(path);
    CHECK(!w5_write(path, a.in, 2, &w, er, sizeof er), "%s: %s", what, er);
    const uint64_t at[3] = {1, 5, rows + 2};
    CHECK(!w5_append(path, b.in, 2, &w, NULL, er, sizeof er), "%s: append: %s", what, er);
    if (round % 3) CHECK(!w5_update_rows(path, at, 3, c.in, 2, &w, er, sizeof er) && !w5_delete(path, 8, 3, &w, er, sizeof er), "%s: %s", what, er);
    enum { ASKED = 400 };
    struct { uint64_t row; W5Id id; int part; int64_t got; uint64_t rows_, sum; } q[ASKED];
    for (int turn = 0; turn < 2; turn++) {
        W5Many *s = w5set_open(path, 2, er, sizeof er);
        if (!s) { CHECK(0, "%s: %s", what, er); break; }
        uint64_t hits = 0;
        for (int k = 0; k < ASKED; k++) {
            uint64_t *x, *y, n, sum = 0;
            if (!turn) {
                q[k].part = k % 3; q[k].row = rng() % w5set_rows(s);
                const Ids *from = &(k % 5 == 0 ? &b : k % 5 == 1 ? &c : &a)->k[k % 3];
                if (!from->in.rows) { q[k].part = -1; continue; }
                const uint64_t e = rng() % from->in.rows, z = e ? from->end[e - 1] : 0;
                q[k].id = from->in.kind == W5I_TEXT ? (W5Id){from->text + z, from->end[e] - z, 0} : (W5Id){NULL, 0, from->num[e]};
            }
            if (q[k].part < 0) continue;
            const int64_t g = w5set_node(s, q[k].part > 0, q[k].row, q[k].part == 2, &q[k].id, er, sizeof er);
            CHECK(g > -2, "%s: %s", what, er);
            if (w5set_nodes(s, q[k].part > 0, q[k].part == 2, &q[k].id, &x, &y, &n, er, sizeof er)) { CHECK(0, "%s: %s", what, er); continue; }
            for (uint64_t j = 0; j < n; j++) { sum = mix(mix(sum, x[j]), y[j]); if (x[j] == q[k].row) CHECK((int64_t)y[j] == g, "%s: one row and all rows differ", what); }
            free(x); free(y);
            hits += n > 0;
            if (!turn) { q[k].got = g; q[k].rows_ = n; q[k].sum = sum; }
            else CHECK(g == q[k].got && n == q[k].rows_ && sum == q[k].sum, "%s: another answer after folding: %lld, was %lld; %llu rows, were %llu", what, (long long)g, (long long)q[k].got, (unsigned long long)n, (unsigned long long)q[k].rows_);
        }
        CHECK(hits > 100, "%s: only %llu ids found", what, (unsigned long long)hits);
        w5set_close(s);
        if (!turn) CHECK(!w5_compact(path, &w, er, sizeof er), "%s: %s", what, er);
    }
    indexes(got);
    for (int z = 0; z < 3; z++) CHECK(got[z] == d_find[z] - 1, "%s: the index of part %d is now %d, not %d", what, z, got[z], d_find[z] - 1);
    CHECK(both(what, NULL) == 1, "%s", what);
    ask(what);
    two_free(&a); two_free(&b); two_free(&c); two_free(&d);
}
/* an index that is wrong in one place must be refused by both readers */
static void broken(uint64_t many) {
    uint64_t taken = 0, made = 0;
    for (uint64_t k = 0; k < many; k++) {
        Two a; Hand h; W5Opt o; char why[400], name[60];
        d_settings(); for (int z = 0; z < 3; z++) d_find[z] = 1 + (int)(rng() % 2);
        two_make(&a, 1 + rng() % 6, 30);
        w5_options(&o, 1, 100, 0, 0, 1, 0);
        if (!(h.b = w5b_build(&a.in[k % 2], 1, &o, NULL, 0, er, sizeof er))) { CHECK(0, "broken: %s", er); two_free(&a); continue; }
        h.c = w5b_cols(h.b, &h.n); h.s = w5b_spaces(h.b, &h.ns);
        W5Col *x = NULL;
        for (int g = 0; g < 4000; g++) { x = &h.c[rng() % h.n]; if (x->role == W5R_KEYS || (x->parent < h.n && h.c[x->parent].role == W5R_KEYS)) break; x = NULL; }
        const uint64_t what = rng() % 9;
        int change = x != NULL, sure = 0;
        if (x && x->role == W5R_KEYS) {
            uint8_t *t = (uint8_t *)(uintptr_t)x->tail;
            if (what < 3) t[rng() % 16] ^= (uint8_t)(1 + rng() % 255);
            else if (what < 5) t[16] = (uint8_t)(rng() % 60);
            else if (what < 6) t[17] ^= 1; else if (what < 7) t[17] = 2;
            else if (what < 8) x->role = (uint8_t)(rng() % 64); else x->nulls = 1;
        } else if (x) {
            if (what == 0) x->role = (uint8_t)(rng() % 64);
            else if (what == 1) x->parent = (uint32_t)(rng() % h.n);
            else if (x->data.n) { const uint64_t at = rng() % x->data.n, v = get(x, at), to = rng() % 2 ? v + 1 : rng() % 40; set(x, at, to); change = get(x, at) != v; sure = change; }
            else change = 0;
        }
        if (change) {
            snprintf(name, sizeof name, "broken %llu (%llu)", (unsigned long long)k, (unsigned long long)what);
            if (!hand_write(&h)) { const int x_ = both(name, why) == 1; made++; taken += x_; CHECK(!(sure && x_), "%s: a wrong entry was accepted", name); }
        }
        w5b_free(h.b); two_free(&a);
    }
    printf("broken: %llu, written: %llu, still whole: %llu\n", (unsigned long long)many, (unsigned long long)made, (unsigned long long)taken);
    CHECK(made > many / 3 && taken < made / 3, "broken: %llu of %llu accepted", (unsigned long long)taken, (unsigned long long)made);
}
/* without being asked the writer makes an index only for many ids, and not when size counts most */
static void by_itself(void) {
    for (int z = 0; z < 3; z++) {
        Two a; int got[3]; W5Write w = how();
        d_settings(); d_nulls = 0; d_find[0] = d_find[1] = d_find[2] = W5IDS_AUTO;
        two_make(&a, 1, z ? 65537 : 65536);
        w.optimize = z == 2; remove(path);
        CHECK(!w5_write(path, a.in, 2, &w, er, sizeof er), "by itself: %s", er);
        indexes(got);
        CHECK(got[0] == (z == 1 ? 0 : -1) && got[1] == got[0], "by itself %d: %d, %d", z, got[0], got[1]);
        if (z == 1) { CHECK(both("by itself", NULL) == 1, "by itself"); ask("by itself"); }
        two_free(&a);
    }
}
int main(int n, char **a) {
    const uint64_t many = n > 1 ? strtoull(a[1], NULL, 0) : 40;
    if (n > 2) rs = strtoull(a[2], NULL, 0) * 2654435761u + 1;
    snprintf(path, sizeof path - 40, "%s/ids_%d.vcol", getenv("TMPDIR") ? getenv("TMPDIR") : ".", (int)getpid());
    for (uint64_t k = 0; k < many; k++) files(k);
    for (uint64_t k = 0; k < many; k++) changed(k);
    by_itself();
    broken(many * 20);
    remove(path);
    printf("ids: %d checks, %d failed\n", good_ + bad_, bad_);
    return bad_ != 0;
}
