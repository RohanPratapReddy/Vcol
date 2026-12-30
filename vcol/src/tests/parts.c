/* Tables that are stored in pieces: a large table is cut when it is written, a clean-up rewrites the pieces that something changed in and copies the others byte for byte. After every step the
 * rows are compared with the rows the caller gave. Also: values that were replaced are gone from the bytes, versions stay, a reader keeps its state, a kill leaves the old or the new one.
 *   parts [ROUNDS [SEED]] */
#include "../backend/vcol.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <sys/stat.h>
#ifndef _WIN32
#include <sys/wait.h>
#endif
#ifndef O_BINARY
#define O_BINARY 0
#endif
#define U(x) ((unsigned long long)(x))
#define ROWS 1100000ull
static uint64_t checks, failed, state = 88172645463325252ull;
static char path[400], er[600];
#define CHECK(ok, ...) do { checks++; if (!(ok)) { failed++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fflush(stdout); } } while (0)
static uint64_t rng(void) { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state; }
typedef struct { int64_t *id, *v; uint8_t *valid; uint64_t n, room; } T;      /* v is null where valid is 0 */
static int64_t next_id;
static void grow(T *t, uint64_t n) { if (n <= t->room) return; t->room = n + n / 4; t->id = realloc(t->id, t->room * 8); t->v = realloc(t->v, t->room * 8); t->valid = realloc(t->valid, t->room); }
static void more(T *t, uint64_t m) { grow(t, t->n + m); for (uint64_t k = 0; k < m; k++, t->n++) { t->id[t->n] = next_id++; t->v[t->n] = (int64_t)rng(); t->valid[t->n] = rng() % 50 != 0; } }
static T copy(const T *a) { T b = {0}; grow(&b, a->n + 1); memcpy(b.id, a->id, a->n * 8); memcpy(b.v, a->v, a->n * 8); memcpy(b.valid, a->valid, a->n); b.n = a->n; return b; }
static void drop(T *t) { free(t->id); free(t->v); free(t->valid); memset(t, 0, sizeof *t); }
static void cut(T *t, uint64_t a, uint64_t m) { const uint64_t e = a + m, l = t->n - e; memmove(t->id + a, t->id + e, l * 8); memmove(t->v + a, t->v + e, l * 8); memmove(t->valid + a, t->valid + e, l); t->n -= m; }
static void in_of(const T *t, uint64_t at, uint64_t m, W5In in[2]) {
    memset(in, 0, 2 * sizeof *in);
    for (int c = 0; c < 2; c++) { in[c].kind = W5I_NUMBERS; in[c].nk = 'i'; in[c].nw = 8; in[c].rows = m; in[c].name = (const uint8_t *)(c ? "v" : "id"); in[c].name_len = c ? 1 : 2; }
    in[0].values = t->id + at; in[1].values = t->v + at; in[1].valid = t->valid + at;
}
static uint64_t unit;                                                /* 0: large pieces, else the rows of a small blob; the record "vcol.blobs" */
static W5Write how(void) {
    static uint8_t b[8]; static W5Ext x; W5Write w; w5_write_defaults(&w); w.level = 1;
    memcpy(b, &unit, 8); x = (W5Ext){(const uint8_t *)"vcol.blobs", 10, -1, 0, 0, b, 8}; w.ext = &x; w.next = 1;
    return w;
}
static void same(const char *what, const T *t, uint64_t version) {
    W5Many *s = version ? w5set_open_at(path, 2, version, er, sizeof er) : w5set_open(path, 2, er, sizeof er);
    if (!s) { CHECK(0, "%s: %s", what, er); return; }
    CHECK(w5set_rows(s) == t->n, "%s: %llu rows, not %llu", what, U(w5set_rows(s)), U(t->n));
    if (w5set_rows(s) == t->n) {
        W5Val a, b; int bad = w5set_values(s, 0, 0, t->n, &a, er, sizeof er) || w5set_values(s, 1, 0, t->n, &b, er, sizeof er);
        CHECK(!bad, "%s: %s", what, er);
        if (!bad) {
            uint64_t k = 0;
            for (; k < t->n; k++) { const int there = !b.valid || b.valid[k]; if (((int64_t *)a.data)[k] != t->id[k] || there != t->valid[k] || (there && ((int64_t *)b.data)[k] != t->v[k])) break; }
            CHECK(k == t->n, "%s: row %llu is another one", what, U(k));
            w5v_free(&a); w5v_free(&b);
        }
        for (int z = 0; z < 20 && t->n; z++) {                       /* ranges, also over the end of a piece */
            const uint64_t at = rng() % t->n, m = 1 + rng() % (t->n - at < 3000 ? t->n - at : 3000);
            if (w5set_values(s, 0, at, m, &a, er, sizeof er)) { CHECK(0, "%s: %s", what, er); continue; }
            CHECK(!memcmp(a.data, t->id + at, m * 8), "%s: rows from %llu", what, U(at)); w5v_free(&a);
        }
    }
    if (!version) CHECK(!w5set_verify(s, er, sizeof er), "%s: verify: %s", what, er);
    w5set_close(s);
    uint64_t rows = 0;
    if (!version && w5box_is(path) == 1) CHECK(!w5box_verify_chain(path, NULL, NULL, &rows, er, sizeof er), "%s: the chain: %s", what, er);
}
typedef struct { uint64_t n, off[4096], len[4096], hash[4096]; } Pieces;
static void look(Pieces *p) {                                        /* the pieces of the file and a hash of the bytes of each */
    W5State st; memset(p, 0, sizeof *p);
    if (w5box_state(path, &st, er, sizeof er)) { CHECK(0, "%s", er); return; }
    const int fd = open(path, O_RDONLY | O_BINARY);
    for (uint32_t k = 0; k < st.nseg && k < 4096; k++) if (!st.seg[k].flags) {
        uint8_t *b = malloc(st.seg[k].len); uint64_t h = 1469598103934665603ull;
        if (lseek(fd, (off_t)st.seg[k].off, SEEK_SET) < 0 || read(fd, b, st.seg[k].len) != (ssize_t)st.seg[k].len) CHECK(0, "piece %u cannot be read", k);
        for (uint64_t q = 256; q < st.seg[k].len; q++) h = (h ^ b[q]) * 1099511628211ull;      /* not the prefix: the first one carries the generation of the file */
        free(b); p->off[p->n] = st.seg[k].off; p->len[p->n] = st.seg[k].len; p->hash[p->n++] = h;
    }
    close(fd); free(st.seg);
}
static uint64_t kept(const Pieces *a, const Pieces *b) { uint64_t n = 0; for (uint64_t k = 0; k < a->n; k++) for (uint64_t q = 0; q < b->n; q++) if (a->hash[k] == b->hash[q] && a->len[k] == b->len[q]) { n++; break; } return n; }
static int has(const uint8_t *b, size_t n, const void *v) { for (size_t k = 0; k + 8 <= n; k++) if (!memcmp(b + k, v, 8)) return 1; return 0; }
static int holds(int64_t v) {                                        /* do the bytes of the file have this value? */
    const int fd = open(path, O_RDONLY | O_BINARY); struct stat st; if (fd < 0 || fstat(fd, &st)) return -1;
    uint8_t *b = malloc((size_t)st.st_size); const int bad = read(fd, b, (size_t)st.st_size) != (ssize_t)st.st_size; close(fd);
    const int got = bad ? -1 : has(b, (size_t)st.st_size, &v); free(b); return got;
}
static Pieces before, after;
static void basics(void) {
    T t = {0}; W5In in[2]; W5Write w = how(); w.level = -1; w.purge = W5_PURGE_NOW;      /* nothing compressed: values can be found in the bytes */
    more(&t, ROWS); in_of(&t, 0, t.n, in); remove(path);
    CHECK(!w5_write(path, in, 2, &w, er, sizeof er), "write: %s", er);
    look(&before); same("written", &t, 0);
    CHECK(unit ? before.n >= ROWS / unit : before.n >= 4 && before.n < 20, "%llu pieces", U(before.n));
    for (uint64_t k = 0; k < before.n; k++) CHECK((before.off[k] % 4096 == 0 || (before.len[k] < 256 << 10 && before.off[k] % 8 == 0)) && (!k || before.len[k] < before.len[0] * 3 / 2), "piece %llu at %llu, %llu bytes", U(k), U(before.off[k]), U(before.len[k]));
    W5Many *old = w5set_open(path, 2, er, sizeof er); CHECK(old != NULL, "%s", er);
    const uint64_t at = ROWS / 2; t.valid[at] = 1; int64_t was = 0; W5Val v = {0};
    CHECK(old && !w5set_values(old, 1, at, 1, &v, er, sizeof er), "%s", er); if (v.data) was = *(int64_t *)v.data; w5v_free(&v);
    if (was) CHECK(holds(was) == 1, "the value to be replaced is not found: the check below would say nothing");
    t.v[at] = 77; in_of(&t, at, 1, in);
    CHECK(!w5_update(path, at, in, 2, &w, er, sizeof er) && !w5_compact(path, &w, er, sizeof er), "one cell: %s", er);
    look(&after); same("one cell", &t, 0);
    CHECK(after.n == before.n && kept(&before, &after) == before.n - 1, "one cell: %llu of %llu pieces stayed", U(kept(&before, &after)), U(before.n));
    if (was) CHECK(!holds(was), "the replaced value is still in the bytes");
    CHECK(old && !w5set_values(old, 1, at, 1, &v, er, sizeof er) && (!was || *(int64_t *)v.data == was), "a reader from before lost its state: %s", er); w5v_free(&v); w5set_close(old);
    /* rows of the first, a middle and the last piece, whole pieces, all but a few rows */
    const uint64_t one = ROWS / before.n, gone[][2] = {{0, 5}, {0, one}, {one, one + 10}, {ROWS, one}, {3, ROWS}};
    for (size_t k = 0; k < sizeof gone / sizeof *gone; k++) {
        uint64_t a = gone[k][0], m = gone[k][1];
        if (a == ROWS) a = t.n - m;
        if (m == ROWS) m = t.n - a - 2;
        char what[60]; snprintf(what, sizeof what, "%llu rows from %llu deleted", U(m), U(a));
        cut(&t, a, m);
        CHECK(!w5_delete(path, a, m, &w, er, sizeof er) && !w5_compact(path, &w, er, sizeof er), "%s: %s", what, er);
        same(what, &t, 0);
    }
    /* a file in pieces is not a segment of another file */
    uint64_t first = t.n, m = ROWS; struct stat st; char other[420]; snprintf(other, sizeof other, "%s.other", path);
    T u = {0}; more(&u, ROWS); in_of(&u, 0, u.n, in); W5Write o = how(); CHECK(!w5_write(other, in, 2, &o, er, sizeof er), "%s", er);
    W5State s; stat(path, &st); CHECK(!w5box_state(path, &s, er, sizeof er), "%s", er); free(s.seg);
    CHECK(w5box_append(path, (const char *const[]){other}, &first, &m, 1, first + m, s.size, NULL, er, sizeof er) && strstr(er, "several segments"), "a file in pieces was added as one segment");
    same("after the refusal", &t, 0);
    remove(other); drop(&u); drop(&t);
}
static void many(uint64_t round) {
    unit = round % 4 < 2 ? 16000 : 0;
    T t = {0}, old[6]; uint64_t ver[6]; int no = 0; const int keeps = round % 2; char what[120]; W5In in[2]; W5Write w = how();
    w.purge = round % 3 ? W5_PURGE_NOW : W5_PURGE_LATER; if (round % 4 == 3) w.fec_pct = 5;
    more(&t, 300000 + rng() % 700000); in_of(&t, 0, t.n, in); remove(path);
    CHECK(!w5_write(path, in, 2, &w, er, sizeof er), "write: %s", er);
    for (int step = 0; step < 9; step++) {
        const int kind = keeps && no == 6 ? 3 : (int)(rng() % 5); T was = {0};      /* a change without a version would take old values from the versions before it */ uint64_t made = 0; int bad;
        w.versioned = keeps && kind < 3 && no < 6; w.version_made = &made; if (w.versioned) was = copy(&t);
        if (kind == 0) { const uint64_t a = t.n, m = rng() % 2 ? 1 + rng() % 5000 : 200000 + rng() % 400000; more(&t, m); in_of(&t, a, m, in); bad = w5_append(path, in, 2, &w, NULL, er, sizeof er); }
        else if (kind == 1) { const uint64_t a = rng() % t.n, m = 1 + rng() % (t.n - a < 2000 ? t.n - a : 2000); for (uint64_t k = a; k < a + m; k++) { t.v[k] = (int64_t)rng(); t.valid[k] = 1; } in_of(&t, a, m, in); bad = w5_update(path, a, in, 2, &w, er, sizeof er); }
        else if (kind == 2) { const uint64_t a = rng() % t.n, l = t.n - a, m = 1 + rng() % (rng() % 3 ? (l < 900 ? l : 900) : l / 2 + 1); if (m >= t.n) { drop(&was); continue; } cut(&t, a, m); bad = w5_delete(path, a, m, &w, er, sizeof er); }
        else bad = w5_compact(path, &w, er, sizeof er);
        snprintf(what, sizeof what, "round %llu, step %d, kind %d%s", U(round), step, kind, keeps ? ", versions" : "");
        CHECK(!bad, "%s: %s", what, er);
        if (w.versioned && made && !bad) { ver[no] = made; old[no++] = was; } else drop(&was);
        if (bad) break;
        same(what, &t, 0);
    }
    w.versioned = 0; w.version_made = NULL;
    CHECK(!w5_compact(path, &w, er, sizeof er), "round %llu: %s", U(round), er);
    snprintf(what, sizeof what, "round %llu, at the end", U(round)); same(what, &t, 0);
    for (int z = 0; z < no; z++) { snprintf(what, sizeof what, "round %llu, version %llu", U(round), U(ver[z])); same(what, &old[z], ver[z]); drop(&old[z]); }
    CHECK(!w.fec_pct || w5_fec_pct(path) == w.fec_pct, "round %llu: the error correction is gone", U(round));
    drop(&t);
}
#ifndef _WIN32
/* a child deletes and cleans up without end and is killed: the file is as before or as after one of its steps */
static void killed(void) {
    unit = unit ? 0 : 16000;
    T t = {0}; W5In in[2]; W5Write w = how(); w.purge = W5_PURGE_NOW; more(&t, 600000); in_of(&t, 0, t.n, in); remove(path);
    CHECK(!w5_write(path, in, 2, &w, er, sizeof er), "%s", er);
    uint64_t moved = 0;
    for (int k = 0; k < 14; k++) {
        fflush(NULL); const pid_t c = fork();
        if (!c) { for (;;) if (w5_delete(path, 1000, 1, &w, er, sizeof er) || w5_compact(path, &w, er, sizeof er)) { fprintf(stderr, "child: %s\n", er); _exit(1); } }
        usleep((useconds_t)(2000 + rng() % 180000)); kill(c, SIGKILL); int st; waitpid(c, &st, 0);
        CHECK(WIFSIGNALED(st), "the child failed by itself");
        W5Many *s = w5set_open(path, 2, er, sizeof er); const uint64_t n = s ? w5set_rows(s) : 0; w5set_close(s);
        CHECK(n && n <= t.n, "after a kill: %llu rows of %llu: %s", U(n), U(t.n), er); if (!n || n > t.n) break;
        moved += t.n - n; cut(&t, 1000, t.n - n);
        CHECK(!w5_compact(path, &w, er, sizeof er), "after a kill: %s", er); same("after a kill", &t, 0);
    }
    printf("killed 14 times, %llu rows deleted before\n", U(moved)); drop(&t);
}
#else
static void killed(void) { puts("  no fork here: nothing is killed"); }
#endif
/* nobody says which: random numbers do as well in small blobs. Related columns and long text keep their values, appended rows and joined ones the kind of the table */
static void decides(void) {
    enum { N = 1000000 }; T t = {0}; W5In in[4]; W5Write w; w5_write_defaults(&w); w.level = 1; w.purge = W5_PURGE_NOW; more(&t, N); in_of(&t, 0, N, in);
    int64_t *sum = malloc(N * 8); char *text = malloc(N * 36ull); uint64_t *ends = malloc(N * 8), e = 0;
    for (uint64_t k = 0; k < N; k++) { sum[k] = t.id[k] * 3 + 7; e += k < N / 2 ? (uint64_t)sprintf(text + e, "a%016llx%016llx", U(rng()), U(rng())) : (uint64_t)sprintf(text + e, "town %llu", U(rng() % 90000)); ends[k] = e; }
    in[2] = in[0]; in[2].values = sum; in[2].name = (const uint8_t *)"sum"; in[2].name_len = 3;
    memset(&in[3], 0, sizeof *in); in[3].kind = W5I_TEXT; in[3].rows = N; in[3].name = (const uint8_t *)"text"; in[3].name_len = 4; in[3].bytes = (const uint8_t *)text; in[3].ends = ends;
    remove(path); CHECK(!w5_write(path, in, 4, &w, er, sizeof er), "decides: %s", er);
    look(&before); CHECK(before.n >= N / 17000, "decides: %llu images", U(before.n));
    for (int step = 0; step < 3; step++) {
        W5Many *s = w5set_open(path, 2, er, sizeof er); W5Val a, b; CHECK(s && w5set_rows(s) == N && !w5set_verify(s, er, sizeof er), "decides: %s", er); if (!s) break;
        const int bad = w5set_values(s, 2, 0, N, &a, er, sizeof er) || w5set_values(s, 3, 0, N, &b, er, sizeof er); CHECK(!bad, "decides: %s", er);
        if (!bad) { CHECK(!memcmp(a.data, sum, N * 8), "decides: other sums"); CHECK(!memcmp(b.bytes, text, e) && !memcmp(b.ends, ends, N * 8), "decides: other texts"); w5v_free(&a); w5v_free(&b); }
        w5set_close(s);
        if (step == 2) break;
        sum[300000 + step] = -5; W5In one = in[2]; one.rows = 1; one.values = sum + 300000 + step;
        CHECK(!w5_update(path, 300000 + (uint64_t)step, &one, 1, &w, er, sizeof er) && !w5_compact(path, &w, er, sizeof er), "decides: %s", er);
        look(&after); CHECK(after.n == before.n && kept(&before, &after) == before.n - 1, "decides: %llu of %llu images stayed", U(kept(&before, &after)), U(before.n)); before = after;
    }
    free(sum); free(text); free(ends); drop(&t);
}
/* a long read puts numbers straight to their place, short ones join them: both show the same, for every kind and with nulls, from any row to any row */
static void kinds(void) {
    enum { N = 700000, C = 9 };
    static const struct { const char *name; int kind; char k; int w; } c[C] = {{"i1", W5I_NUMBERS, 'i', 1}, {"i4", W5I_NUMBERS, 'i', 4}, {"u2", W5I_NUMBERS, 'u', 2}, {"u8", W5I_NUMBERS, 'u', 8}, {"f4", W5I_NUMBERS, 'f', 4}, {"f8", W5I_NUMBERS, 'f', 8}, {"yes", W5I_NUMBERS, 'b', 1}, {"time", W5I_DATETIME, 'i', 8}, {"price", W5I_DECIMAL, 'i', 8}};
    W5In in[C]; void *v[C]; uint8_t *ok = malloc(N); W5Write w = how(); memset(in, 0, sizeof in);
    for (uint64_t k = 0; k < N; k++) ok[k] = k < N / 2 || rng() % 9 != 0;      /* the first pieces have no nulls */
    for (int q = 0; q < C; q++) {
        v[q] = calloc(N, (size_t)c[q].w);
        for (uint64_t k = 0; k < N; k++) {
            const uint64_t x = rng() % 100000; if ((q & 1) && !ok[k]) { if (c[q].kind == W5I_DATETIME) ((int64_t *)v[q])[k] = INT64_MIN; continue; }      /* a date has its null in the value */
            if (c[q].k == 'f') { const float f = (float)x / 8; const double d = (double)x / 7; memcpy((char *)v[q] + k * (size_t)c[q].w, c[q].w == 4 ? (const void *)&f : (const void *)&d, (size_t)c[q].w); }
            else { const uint64_t y = c[q].k == 'b' ? x & 1 : c[q].w == 1 ? x % 100 : c[q].w == 2 ? x % 60000 : x; memcpy((char *)v[q] + k * (size_t)c[q].w, &y, (size_t)c[q].w); }
        }
        in[q].kind = c[q].kind; in[q].nk = c[q].k; in[q].nw = c[q].w; in[q].name = (const uint8_t *)c[q].name; in[q].name_len = (uint32_t)strlen(c[q].name); in[q].rows = N; in[q].values = v[q];
        in[q].unit = 6; in[q].places = 2; if (q & 1) in[q].valid = ok;
    }
    remove(path); CHECK(!w5_write(path, in, C, &w, er, sizeof er), "kinds: %s", er);
    W5Many *s = w5set_open(path, 2, er, sizeof er); CHECK(s != NULL, "kinds: %s", er);
    for (int q = 0; s && q < C; q++) for (int z = 0; z < 3; z++) {
        const uint64_t at = z ? rng() % (N / 3) : 0, n = z ? 65536 + rng() % (N - at - 65536) : N, one = (uint64_t)c[q].w; W5Val a, b; uint64_t bad = 0;
        if (w5set_values(s, (uint32_t)q, at, n, &a, er, sizeof er)) { CHECK(0, "kinds, %s: %s", c[q].name, er); continue; }
        CHECK(a.rows == n && (uint64_t)a.w == one && !memcmp(a.data, (char *)v[q] + at * one, n * one), "kinds, %s: other values from %llu", c[q].name, U(at));
        for (uint64_t k = 0; k < n; k++) bad += (!a.valid || a.valid[k]) != (!(q & 1) || c[q].kind == W5I_DATETIME || ok[at + k]);
        CHECK(!bad, "kinds, %s: %llu wrong nulls", c[q].name, U(bad));
        for (uint64_t k = 0; k < n; k += 50000) {
            const uint64_t m = n - k < 50000 ? n - k : 50000;
            if (w5set_values(s, (uint32_t)q, at + k, m, &b, er, sizeof er)) { CHECK(0, "kinds, %s: %s", c[q].name, er); break; }
            CHECK(a.kind == b.kind && a.dtype == b.dtype && a.k == b.k && a.w == b.w && a.unit == b.unit && a.places == b.places && !memcmp(a.data + k * one, b.data, m * one), "kinds, %s: long and short reads differ", c[q].name); w5v_free(&b);
        }
        w5v_free(&a);
    }
    w5set_close(s); for (int q = 0; q < C; q++) free(v[q]);
    free(ok);
}
int main(int argc, char **argv) {
    const uint64_t rounds = argc > 1 ? strtoull(argv[1], NULL, 10) : 12; const char *d = getenv("TMPDIR");
    if (argc > 2) state ^= strtoull(argv[2], NULL, 10) * 0x9E3779B97F4A7C15ull;
    snprintf(path, sizeof path, "%s/vcol_parts_%d.vcol", d && *d ? d : ".", (int)getpid());
    basics(); kinds(); unit = 16000; basics(); kinds(); decides(); for (uint64_t k = 0; k < rounds; k++) many(k); remove(path);
    snprintf(path, sizeof path, "%s/vcol_parts_%d_kill.vcol", d && *d ? d : ".", (int)getpid());      /* a file of its own: many() left the other one to the idle clean-up of this process, for the child another writer */
    killed(); killed(); remove(path);
    printf("parts: %llu checks, %llu failed\n", U(checks), U(failed));
    return failed != 0;
}
