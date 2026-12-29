/* Equal stretches stored once (SPEC 19.19): columns of trees, graphs and state machines in which rows come again and again, some of them changed a little. What is read must be what is read
 * without sharing, whole and in pieces, by both readers; and broken runs must be refused by both.
 *   runs [HOW_MANY [SEED]] */
#define CHANGES_NO_MAIN
#include "changes.c"

typedef struct { W5In in[3]; W5Keep keep; Part p; } Again;
/* rows in which stretches of others come again; near: one number in a few hundred is another one */
static void again_make(Again *a, uint64_t rows, uint64_t different, int near) {
    memset(a, 0, sizeof *a);
    part_make(&a->p, rows);
    uint64_t *at = malloc(rows * 8);
    for (uint64_t k = 0, from = 0; k < rows; k++) { if (!(rng() % 60)) from = rng() % different; at[k] = (from + k) % different; }
    for (int c = 0; c < 3; c++) CHECK(!w5b_permute(&a->p.in[c], at, &a->in[c], &a->keep, er, sizeof er), "again: %s", er);
    free(at);
    for (int c = 0; c < 2 && near; c++) {
        const W5In *f = c ? a->in[c].graph->edge_fields : a->in[c].tree->fields; const uint32_t n = c ? a->in[c].graph->n_edge_fields : a->in[c].tree->nfields;
        for (uint32_t j = 0; j < n; j++) if (f[j].kind == W5I_NUMBERS && f[j].nw == 8) for (uint64_t k = rng() % 300; k < f[j].rows; k += 1 + rng() % 600) ((uint64_t *)(uintptr_t)f[j].values)[k] ^= 1ull << rng() % 40;
    }
}
static void again_free(Again *a) { w5b_keep_free(&a->keep); part_free_(&a->p); }
static uint64_t size_of(void) { FILE *f = fopen(path, "rb"); if (!f) return 0; fseek(f, 0, SEEK_END); const long n = ftell(f); fclose(f); return (uint64_t)n; }
static W5Write one_image(void) { W5Write w = how(); w.partition_rows = 1ull << 31; return w; }      /* what is counted here are the columns of one image */
static uint32_t shared(void) {                                         /* how many columns are in runs */
    V5cFile *f = v5c_open(path, 0, 0, 2 | V5C_KNOWS, er, sizeof er);
    V5cCol c; uint32_t n = 0;
    if (!f) return 0;
    for (uint32_t k = 0; !v5c_col(f, k, &c); k++) n += c.role == W5R_RUNS;
    v5c_close(f);
    return n;
}
static void settings(void) { c_shape = (int)(rng() % 4); c_many = (int)(rng() % 2); c_bfs = (int)(rng() % 2); c_form = 1 + (int)(rng() % 4); c_way = (int)(rng() % 3); c_given = (int)(rng() % 4); c_plain = rng() % 4 == 0; }
static void one(uint64_t round) {
    Again a; char what[80], why[900] = "";
    Rows want = {0}, got = {0};
    settings();
    const uint64_t rows = 600 + rng() % 600;
    again_make(&a, rows, 100 + rng() % 200, (int)(round % 2));
    W5In in[4] = {a.in[0], a.in[1], a.in[2], ints("id", a.p.id, rows)};
    W5Write w = one_image();
    snprintf(what, sizeof what, "round %llu", (unsigned long long)round);
    w.no_sharing = 1; remove(path);
    CHECK(!w5_write(path, in, 4, &w, er, sizeof er), "%s: %s", what, er);
    CHECK(!shared(), "%s: shared although it should not be", what);
    const uint64_t plain = size_of();
    W5Many *s = w5set_open(path, 2, er, sizeof er);
    if (s) { CHECK(!rows_read(s, &want, 1), "%s: %s", what, er); w5set_close(s); }
    w.no_sharing = -1; remove(path);
    CHECK(!w5_write(path, in, 4, &w, er, sizeof er), "%s: %s", what, er);
    const uint32_t n = shared();
    CHECK(n > 0, "%s: nothing is shared", what);
    if (round < 3) printf("round %llu: %u columns in runs, %llu bytes, %llu without\n", (unsigned long long)round, n, (unsigned long long)size_of(), (unsigned long long)plain);
    s = w5set_open(path, 2, er, sizeof er);
    if (s) {
        const int bad = rows_read(s, &got, 1);
        CHECK(!bad && rows_same(&want, &got, 1, why, sizeof why), "%s: %s", what, bad ? er : why);
        for (int z = 0; z < 60; z++) {                                  /* a few rows, one row, any rows */
            const uint32_t c = (uint32_t)(rng() % 3); const uint64_t at = rng() % rows, m = z % 3 ? 1 : 1 + rng() % (rows - at < 90 ? rows - at : 90);
            W5Val v;
            if (w5set_values(s, c, at, m, &v, er, sizeof er)) { CHECK(0, "%s: rows %llu + %llu: %s", what, (unsigned long long)at, (unsigned long long)m, er); continue; }
            int ok = 1;
            for (uint64_t r = 0; r < m; r++) { const char *t = want.r[at + r].text[c]; const uint64_t b = r ? v.ends[r - 1] : 0; ok &= t ? strlen(t) == v.ends[r] - b && !memcmp(t, v.bytes + b, strlen(t)) : v.valid && !v.valid[r]; }
            CHECK(ok, "%s: rows %llu + %llu of column %u", what, (unsigned long long)at, (unsigned long long)m, c);
            w5v_free(&v);
        }
        w5set_close(s);
    }
    CHECK(both(what, NULL) == 1, "%s", what);
    /* changed and written again, it is still the same */
    w = one_image(); w.no_sharing = -1;
    CHECK(!w5_delete(path, 7, 5, &w, er, sizeof er) && !w5_compact(path, &w, er, sizeof er), "%s: %s", what, er);
    for (uint64_t k = 7; k < 12; k++) for (int c = 0; c < 3; c++) free(want.r[k].text[c]);
    memmove(want.r + 7, want.r + 12, (want.n - 12) * sizeof(Row)); want.n -= 5;
    compare(what, &want, 0, 1);
    CHECK(shared() > 0, "%s: folded, nothing is shared", what);
    rows_free(&want); rows_free(&got); again_free(&a);
}
/* files made by hand: roles, spaces, types and numbers of the runs changed */
static void broken(uint64_t many) {
    uint64_t taken = 0, made = 0;
    for (uint64_t k = 0; k < many; k++) {
        Again a; Hand h; W5Opt o; char why[400], name[60];
        if (k % 25 == 0) { if (k) again_free(&a); settings(); again_make(&a, 700, 60 + rng() % 100, 1); }
        w5_options(&o, 1, 100, 0, 0, 1, 0); o.no_runs = -1;
        const uint64_t c = k % 3;
        if (!(h.b = w5b_build(&a.in[c], 1, &o, NULL, 0, er, sizeof er))) { CHECK(0, "broken: %s", er); continue; }
        h.c = w5b_cols(h.b, &h.n); h.s = w5b_spaces(h.b, &h.ns);
        W5Col *x = NULL;
        for (int g = 0; g < 4000; g++) { x = &h.c[rng() % h.n]; if (x->role == W5R_PARTS || x->role == W5R_RUNS || x->role == W5R_REF) break; x = NULL; }
        const uint64_t what = rng() % 10;
        if (x) {
            if (what == 0) x->role = (uint8_t)(rng() % 64);
            else if (what == 1) { const uint32_t v = (uint32_t)(rng() % h.ns); if (h.s[v].rows <= h.s[x->space].rows) { x->space = v; x->rows = h.s[v].rows; x->data.n = x->rows; } }
            else if (what == 2) x->parent = (uint32_t)(rng() % h.n);
            else if (what == 3) x->nulls = 1;
            else if (what == 4 && x->role != W5R_PARTS) x->elem = x->dtype = 0x42;
            else if (x->data.n) { const uint64_t at = rng() % 3 ? rng() % x->data.n : rng() % 2 ? 0 : x->data.n - 1, v = get(x, at); set(x, at, rng() % 3 == 0 ? rng() % 50 : rng() % 2 ? v + 1 : v - 1); }
            snprintf(name, sizeof name, "broken %llu (%llu)", (unsigned long long)k, (unsigned long long)what);
            if (!hand_write(&h)) { made++; taken += both(name, why) == 1; }
        }
        w5b_free(h.b);
        if (k + 1 == many) again_free(&a);
    }
    printf("broken: %llu, written: %llu, still whole: %llu\n", (unsigned long long)many, (unsigned long long)made, (unsigned long long)taken);
    CHECK(made > many / 3 && taken < made, "broken: %llu of %llu accepted", (unsigned long long)taken, (unsigned long long)made);
}
/* versions of one big tree: the writer itself finds that sharing pays, and the file is smaller */
static void versions(void) {
    Set s; W5Keep keep = {0}; W5In in; W5Write w = one_image();
    uint64_t at[12], size[3];
    set_make(&s, 12, 30000, 0, 0, 0, 0);
    for (int r = 0; r < 12; r++) { at[r] = 0; while (s.ends[at[r]] - (at[r] ? s.ends[at[r] - 1] : 0) < 5000 && at[r] < 11) at[r]++; }
    CHECK(!w5b_permute(&s.in, at, &in, &keep, er, sizeof er), "versions: %s", er);
    int64_t *x = (int64_t *)(uintptr_t)in.tree->fields[0].values;
    for (uint64_t k = 17; k < in.ends[11]; k += 1 + rng() % 5000) x[k] = (int64_t)(rng() % 100000);
    for (int z = 0; z < 2; z++) {
        W5Val v; w.no_sharing = !z; remove(path);
        CHECK(!w5_write(path, &in, 1, &w, er, sizeof er), "versions: %s", er);
        size[z] = size_of();
        CHECK((shared() > 0) == z, "versions: shared %u", shared());
        CHECK(both("versions", NULL) == 1, "versions");
        W5Many *f = w5set_open(path, 2, er, sizeof er);
        if (f && !w5set_values(f, 0, 0, 12, &v, er, sizeof er)) { uint64_t h = 7; for (uint64_t k = 0; k < v.ends[11]; k++) h = (h ^ v.bytes[k]) * 1099511628211ull; if (!z) size[2] = h; else CHECK(h == size[2], "versions: another value"); w5v_free(&v); } else CHECK(0, "versions: %s", er);
        if (f) w5set_close(f);
    }
    CHECK(size[1] < size[0] * 7 / 10, "versions: %llu bytes with runs, %llu without", (unsigned long long)size[1], (unsigned long long)size[0]);
    printf("round 0: versions of a tree: %llu bytes in runs, %llu without\n", (unsigned long long)size[1], (unsigned long long)size[0]);
    w5b_keep_free(&keep); set_free(&s);
}
int main(int n, char **a) {
    const uint64_t many = n > 1 ? strtoull(a[1], NULL, 0) : 12;
    if (n > 2) rs = strtoull(a[2], NULL, 0) * 2654435761u + 1;
    snprintf(path, sizeof path - 40, "%s/runs_%d.vcol", getenv("TMPDIR") ? getenv("TMPDIR") : ".", (int)getpid());
    for (uint64_t k = 0; k < many; k++) one(k);
    versions();
    broken(many * 12);
    remove(path);
    printf("runs: %d checks, %d failed\n", good_ + bad_, bad_);
    return bad_ != 0;
}
