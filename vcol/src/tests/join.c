/* Tables that grow by many small appends: their segments are joined in steps (table/join.c) and opened when they are first used. After every few steps each value is compared with a copy in
 * memory, the ids of old rows must be what they were, the file must verify, and there must be few segments.
 *   join [HOW_MANY [SEED [ONLY]]]       ONLY: 0..23, one kind of table; 24: the rest, 25: single rows with a log */
#include "../backend/vcol.h"
#include "../backend/db/db.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

static char er[600];
static uint64_t checks, failed, seed;
static uint64_t rng(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed; }
#define CHECK(ok, ...) do { checks++; if (!(ok)) { failed++; if (failed < 30) { printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf(" | %s\n", er); } } } while (0)

typedef struct { int64_t x; double f; int null; char s[24], j[48]; uint64_t id; } Row;
static Row *all; static uint64_t n, room;
typedef struct { int64_t *x; double *f; uint8_t *ok; WJBuf s, j; uint64_t *se, *je; } Cols;
static void put(WJBuf *b, const char *t) { const size_t l = strlen(t); b->p = realloc(b->p, b->n + l + 1); memcpy(b->p + b->n, t, l + 1); b->n += l; }
static void name(W5In *c, const char *t) { c->name = (const uint8_t *)t; c->name_len = (uint32_t)strlen(t); }
/* m new rows, also behind those in memory */
static void make(uint64_t m, int docs, int late, Cols *c, W5In in[4]) {
    memset(c, 0, sizeof *c); memset(in, 0, 4 * sizeof *in);
    c->x = malloc(m * 8 + 8); c->f = malloc(m * 8 + 8); c->ok = malloc(m + 1); c->se = malloc(m * 8 + 8); c->je = malloc(m * 8 + 8);
    if (n + m > room) { room = (n + m) * 2; all = realloc(all, room * sizeof *all); }
    for (uint64_t k = 0; k < m; k++) {
        Row *r = &all[n++];
        memset(r, 0, sizeof *r);
        r->id = UINT64_MAX; r->x = c->x[k] = (int64_t)(rng() % 5 ? n * 3 : rng()); r->f = c->f[k] = (double)(rng() % 100000) / 100; r->null = rng() % 9 == 0; c->ok[k] = !r->null;
        if (!r->null) snprintf(r->s, sizeof r->s, "%s %u", rng() % 2 ? "north" : "south", (unsigned)(rng() % 300));
        snprintf(r->j, sizeof r->j, late ? "{\"a\":%u,\"late\":1}" : "{\"a\":%u}", (unsigned)(rng() % 1000));
        put(&c->s, r->s); c->se[k] = c->s.n; put(&c->j, r->j); c->je[k] = c->j.n;
    }
    for (int k = 0; k < 4; k++) in[k].rows = m;
    name(&in[0], "x"); in[0].kind = W5I_NUMBERS; in[0].nk = 'i'; in[0].nw = 8; in[0].values = c->x;
    name(&in[1], "f"); in[1].kind = W5I_NUMBERS; in[1].nk = 'f'; in[1].nw = 8; in[1].values = c->f;
    name(&in[2], "s"); in[2].kind = W5I_TEXT; in[2].bytes = c->s.p ? (const uint8_t *)c->s.p : (const uint8_t *)""; in[2].ends = c->se; in[2].valid = c->ok;
    if (docs) { name(&in[3], "j"); in[3].kind = W5I_DOCS; in[3].bytes = (const uint8_t *)c->j.p; in[3].ends = c->je; in[3].mode = 1; }
}
static void unmake(Cols *c) { free(c->x); free(c->f); free(c->ok); free(c->s.p); free(c->j.p); free(c->se); free(c->je); }
static int text_is(const W5Val *v, uint64_t k, const char *t) { const uint64_t a = k ? v->ends[k - 1] : 0, l = v->ends[k] - a; return l == strlen(t) && !memcmp(v->bytes + a, t, l); }
/* rows from .. from + m of an open table against the copy */
static void same(W5Many *s, uint64_t from, uint64_t m, const char *what) {
    for (uint32_t c = 0; c < w5set_ncols(s); c++) {
        W5Val v; uint32_t nl; const uint8_t *nm = w5set_col_name(s, c, &nl);
        if (w5set_values(s, c, from, m, &v, er, sizeof er)) { CHECK(0, "%s: column %u cannot be read", what, c); continue; }
        uint64_t bad = v.rows != m;
        for (uint64_t k = 0; k < m && !bad; k++) {
            const Row *r = &all[from + k];
            const int ok = !v.valid || v.valid[k];
            if (nl == 1 && *nm == 'x') bad += !ok || ((int64_t *)v.data)[k] != r->x;
            if (nl == 1 && *nm == 'f') bad += !ok || ((double *)v.data)[k] != r->f;
            if (nl == 1 && *nm == 's') bad += ok == r->null || (ok && !text_is(&v, k, r->s));
            if (nl == 1 && *nm == 'j') bad += !ok || !text_is(&v, k, r->j);
        }
        CHECK(!bad, "%s: column %.*s, rows %llu + %llu of %llu", what, (int)nl, nm, (unsigned long long)from, (unsigned long long)m, (unsigned long long)n);
        w5v_free(&v);
    }
}
static uint32_t look(const char *p, int ids, const char *what) {
    W5Many *s = w5set_open(p, 2, er, sizeof er);
    CHECK(s != NULL, "%s: open", what);
    if (!s) return 0;
    CHECK(w5set_rows(s) == n, "%s: %llu rows, not %llu", what, (unsigned long long)w5set_rows(s), (unsigned long long)n);
    const uint32_t segs = w5set_nfiles(s);
    if (w5set_rows(s) == n) {
        for (int k = 0; k < 3 && n; k++) { const uint64_t a = rng() % n, m = 1 + rng() % (n - a < 50 ? n - a : 50); same(s, a, m, what); }      /* a few first: most segments are not open yet */
        same(s, 0, n, what);
        const int64_t key = n ? all[rng() % n].x : 0; uint64_t *at = NULL, hits = 0, want = 0;
        for (uint64_t k = 0; k < n; k++) want += all[k].x == key;
        char kt[32]; const uint64_t kl = (uint64_t)snprintf(kt, sizeof kt, "%lld", (long long)key);
        const int bad = w5set_find(s, 0, (const uint8_t *)kt, kl, (const uint8_t *)kt, kl, &at, &hits, er, sizeof er);
        CHECK(!bad && hits == want, "%s: found %llu, not %llu", what, (unsigned long long)hits, (unsigned long long)want);
        free(at);
        uint64_t *id = malloc(n * 8 + 8);
        const int no = w5set_row_ids(s, 0, n, id, er, sizeof er); uint64_t moved = 0;
        for (uint64_t k = 0; !no && k < n; k++) { moved += ids && all[k].id != UINT64_MAX && all[k].id != id[k]; all[k].id = id[k]; }
        CHECK(!no && !moved, "%s: %llu rows have other ids", what, (unsigned long long)moved);
        free(id);
        CHECK(!w5set_verify(s, er, sizeof er), "%s: verify", what);
    }
    w5set_close(s);
    return segs;
}
static uint64_t some(int how) { const uint64_t r = rng() % 100; return how == 0 ? 1 : how == 1 ? 1 + rng() % 4 : r < 80 ? 1 + rng() % 20 : r < 97 ? 1 + rng() % 400 : 1 + rng() % 5000; }
static void grow(const char *p, int table, int docs, int fec, int drops, int how, int steps) {
    char what[100];
    W5Write w; w5_write_defaults(&w); w.level = 1; w.threads = 1;
    snprintf(what, sizeof what, "%s%s%s%s, sizes %d", table == 2 ? "table with a log" : table ? "table" : "file", docs ? ", documents" : "", fec ? ", error correction" : "", drops ? ", deletes" : "", how);
    uint32_t most = 0; int ids = 1;
    for (int k = 0; k < steps; k++) {
        Cols c; W5In in[4];
        if (drops && n > 5 && rng() % 60 == 0) {
            const uint64_t a = rng() % (n - 3), m = 1 + rng() % 3;
            const int bad = w5_delete(p, a, m, &w, er, sizeof er);
            CHECK(!bad, "%s: delete", what);
            if (!bad) { memmove(all + a, all + a + m, (n - a - m) * sizeof *all); n -= m; }
            if (!table) ids = 0;                                     /* a fold of a plain file numbers the rows again */
        }
        make(some(how), docs, docs && rng() % 40 == 0, &c, in);
        const int first = !table && !k;
        w.fec_pct = first && fec ? 10 : 0;
        const int bad = first ? w5_write(p, in, docs ? 4 : 3, &w, er, sizeof er) : w5_append(p, in, docs ? 4 : 3, &w, NULL, er, sizeof er);
        CHECK(!bad, "%s: append %d", what, k);
        unmake(&c);
        if (bad) return;
        if (k % 37 == 36 || k == steps - 1) {
            const uint32_t segs = look(p, ids, what);
            if (segs > most) most = segs;
            ids = 1;
            if (!table) {
                uint64_t rows = 0;
                CHECK(w5box_is(p) != 1 || (!w5box_verify_chain(p, NULL, NULL, &rows, er, sizeof er) && (drops ? rows >= n : rows == n)), "%s: the chain of the file", what);
                CHECK(!fec || w5_fec_pct(p) == 10, "%s: the error correction is gone", what);
            }
        }
    }
#ifdef PART_ROWS                                                     /* a build with tiny pieces: a segment of half a piece is not joined any more */
    const uint32_t done = (uint32_t)(n / (PART_ROWS / 2));
#else
    const uint32_t done = 0;
#endif
    CHECK(docs || most <= done + (table == 2 ? 257 + 80 : !table && drops ? 256 + 8 : 66 + 80), "%s: %u segments", what, most);
    printf("%-50s %7llu rows, at most %u segments\n", what, (unsigned long long)n, most);
}
/* a file as it was made by an older program: many segments, joined at the next append; columns that were added later */
static void groups(const char *p) {
    W5Write w; w5_write_defaults(&w); w.level = 1; w.threads = 1;
    Cols c; W5In in[4];
    n = 0; make(500, 0, 0, &c, in); CHECK(!w5_write(p, in, 1, &w, er, sizeof er), "write"); CHECK(!w5_append_columns(p, in + 1, 2, &w, NULL, er, sizeof er), "a second group"); unmake(&c);
    for (int k = 0; k < 200; k++) { make(1 + rng() % 30, 0, 0, &c, in); CHECK(!w5_append(p, in, 3, &w, NULL, er, sizeof er), "append %d", k); unmake(&c); }
    CHECK(look(p, 1, "two groups") < 100, "two groups: too many segments");
    CHECK(!w5box_verify_chain(p, NULL, NULL, NULL, er, sizeof er), "two groups: the chain");
    /* the second group comes after some appends */
    remove(p); n = 0;
    for (int k = 0; k < 230; k++) {
        if (k == 45) {                                               /* f and s of all rows so far */
            Cols a; W5In more[4]; const uint64_t had = n; Row *keep = malloc((had + 1) * sizeof *keep); memcpy(keep, all, had * sizeof *keep);
            make(had, 0, 0, &a, more);
            for (uint64_t q = 0; q < had; q++) { const int64_t x = keep[q].x; const uint64_t id = keep[q].id; all[q] = all[had + q]; all[q].x = x; all[q].id = id; }
            n = had; free(keep);
            CHECK(!w5_append_columns(p, more + 1, 2, &w, NULL, er, sizeof er), "a group in the middle"); unmake(&a);
        }
        make(1 + rng() % 9, 0, 0, &c, in);
        const int cols = k < 45 ? 1 : 3;
        CHECK(!(k ? w5_append(p, in, cols, &w, NULL, er, sizeof er) : w5_write(p, in, cols, &w, er, sizeof er)), "append %d", k); unmake(&c);
        if (k == 120 || k == 200) { CHECK(!w5_delete(p, 30, 2, &w, er, sizeof er), "delete"); memmove(all + 30, all + 32, (n - 32) * sizeof *all); n -= 2; }
        if (k > 45 && k % 9 == 0) look(p, 0, "a group in the middle");
    }
    look(p, 0, "a group in the middle");
}
/* damage in a segment: the table opens, everything else can be read, this segment cannot, and verify says so. A file that is replaced while it is open */
static void damage(const char *p) {
    W5Write w; w5_write_defaults(&w); w.level = 1; w.threads = 1;
    Cols c; W5In in[4]; W5Trailer t; char q[700];
    n = 0; remove(p);
    for (int k = 0; k < 20; k++) { make(100, 0, 0, &c, in); CHECK(!(k ? w5_append(p, in, 3, &w, NULL, er, sizeof er) : w5_write(p, in, 3, &w, er, sizeof er)), "append"); unmake(&c); }
    W5Many *s = w5set_open(p, 2, er, sizeof er);
    CHECK(s && !w5box_trailer(p, &t, er, sizeof er) && t.nseg == 20, "20 segments");
    if (!s) return;
    snprintf(q, sizeof q, "%s.other", p); remove(q);
    const uint64_t had = n; Row *keep = malloc(had * sizeof *keep); memcpy(keep, all, had * sizeof *keep);
    make(77, 0, 0, &c, in); CHECK(!w5_write(q, in, 3, &w, er, sizeof er), "another file"); unmake(&c);
#ifndef _WIN32
    CHECK(!rename(q, p), "replace");
    memcpy(all, keep, had * sizeof *keep); n = had;
    same(s, 0, n, "a file that was replaced after it was opened");
#endif
    w5set_close(s);
    remove(p); n = 0;
    for (int k = 0; k < 20; k++) { make(100, 0, 0, &c, in); CHECK(!(k ? w5_append(p, in, 3, &w, NULL, er, sizeof er) : w5_write(p, in, 3, &w, er, sizeof er)), "append"); unmake(&c); }
    w5box_trailer_free(&t);
    CHECK(!w5box_trailer(p, &t, er, sizeof er), "trailer");
    FILE *f = fopen(p, "r+b");
    for (uint64_t k = 60; k < t.seg[7].len - 200; k += 3) { fseek(f, (long)(t.seg[7].off + k), SEEK_SET); fputc(0x5A, f); }
    fclose(f);
    s = w5set_open(p, 2, er, sizeof er);
    CHECK(s != NULL, "one damaged segment: the table opens");
    if (s) {
        W5Val v;
        same(s, 0, 700, "before the damage"); same(s, 800, 1200, "behind the damage");
        for (uint32_t k = 0; k < 3; k++) { CHECK(w5set_values(s, k, 650, 100, &v, er, sizeof er) != 0, "damaged values were returned"); }
        CHECK(w5set_verify(s, er, sizeof er) != 0, "verify does not see the damage");
        w5set_close(s);
    }
    CHECK(w5box_verify_chain(p, NULL, NULL, NULL, er, sizeof er) != 0, "the chain does not see the damage");
    w5box_trailer_free(&t); free(keep); remove(q);
}
/* cluster_by without the old order: sorted rows, a smaller file, no numbers; the same from a sorted file that is written again */
static int by_x(const void *a, const void *b) { const Row *p = (const Row *)a, *q = (const Row *)b; return p->x != q->x ? (p->x < q->x ? -1 : 1) : (p->id > q->id) - (p->id < q->id); }
static uint64_t bytes_of(const char *p) { FILE *f = fopen(p, "rb"); if (!f) return 0; fseek(f, 0, SEEK_END); const long l = ftell(f); fclose(f); return (uint64_t)l; }
static void sorted(const char *p) {
    W5Write w; w5_write_defaults(&w); w.level = 3; w.threads = 1; w.cluster_by = (const uint8_t *)"x"; w.cluster_len = 1;
    Cols c; W5In in[4]; uint64_t size[3];
    remove(p); n = 0; make(20000, 0, 0, &c, in);
    for (uint64_t k = 0; k < n; k++) all[k].id = k;
    qsort(all, n, sizeof *all, by_x);
    for (int z = 0; z < 3; z++) {                                    /* with the numbers, without them, and without them later */
        w.forget_order = z == 1;
        CHECK(!w5_write(p, in, 3, &w, er, sizeof er), "sorted %d", z);
        if (z == 2) { W5Write again; w5_write_defaults(&again); again.level = 3; again.forget_order = 1; CHECK(!w5_compact(p, &again, er, sizeof er), "written again"); }
        W5Many *s = w5set_open(p, 2, er, sizeof er);
        CHECK(s != NULL, "sorted %d: open", z);
        if (!s) continue;
        same(s, 0, n, "sorted");
        uint64_t *was = w5r_original_rows(w5set_file(s, 0, NULL), er, sizeof er), bad = 0;
        for (uint64_t k = 0; was && k < n; k++) bad += was[k] != all[k].id;
        CHECK(z ? w5r_cluster(w5set_file(s, 0, NULL)) < 0 : was && !bad, "sorted %d: the old numbers", z);
        free(was); w5set_close(s);
        size[z] = bytes_of(p);
    }
    CHECK(size[1] < size[0] && size[2] < size[0], "the file is not smaller: %llu, %llu, %llu", (unsigned long long)size[0], (unsigned long long)size[1], (unsigned long long)size[2]);
    unmake(&c);
}
/* Single rows with a write-ahead log. Before every checkpoint they are joined in the log (vt_tidy in db/db.c): each used to go into the file as an image of its own, 3.5 KB for one row */
static int64_t ask(Vdb *d, const char *q) {
    VdbResult *r = NULL; int64_t v = INT64_MIN;
    if (vdb_exec(d, q, NULL, 0, NULL, &r, er, sizeof er) >= 0 && r && vdb_result_rows(r) == 1) { const VdbCell *c = vdb_result_cell(r, 0, 0); v = c->type == VDB_T_INT ? c->i : c->type == VDB_T_FLOAT ? (int64_t)c->f : INT64_MIN; }
    vdb_result_free(r);
    return v;
}
static int said_no(Vdb *d, const char *q) { VdbResult *r = NULL; const int rc = vdb_exec(d, q, NULL, 0, NULL, &r, er, sizeof er) < 0; vdb_result_free(r); return rc; }
static Vdb *small_open(const char *p, int create) { VdbOpt o; memset(&o, 0, sizeof o); o.create = create; o.wait_ms = 20000; Vdb *d = NULL; return vdb_open(p, &o, &d, er, sizeof er) < 0 ? NULL : d; }
static void small_rows(const char *p) {
    char q[600]; int64_t sum[2] = {0, 0}, rows[2] = {0, 0};
    remove(p);
    Vdb *d = small_open(p, 1);
    CHECK(d && !said_no(d, "CREATE TABLE a (x bigint, s text)") && !said_no(d, "CREATE TABLE b (x bigint, f double precision)") && vdb_wal(d, 1, er, sizeof er) >= 0, "a database with a log");
    if (!d) return;
    said_no(d, "INSERT INTO a VALUES (0, 'first')"); said_no(d, "INSERT INTO b VALUES (0, 0)"); rows[0] = rows[1] = 1;
    vdb_close(d, er, sizeof er);
    const uint64_t was = bytes_of(p);
    if (!(d = small_open(p, 0))) { CHECK(0, "open again"); return; }
    Vdb *other = small_open(p, 0);                                   /* reads all the time, also what is joined below */
    for (int k = 1; k <= 330; k++) {
        const int back = k % 50 == 0;
        if (k % 10 == 0) said_no(d, "BEGIN");
        snprintf(q, sizeof q, "INSERT INTO a VALUES (%d, 'text %d')", k, k % 7); CHECK(!said_no(d, q), "a row");
        if (k % 5 == 0) { snprintf(q, sizeof q, "INSERT INTO b VALUES (%d, 0.5)", k * 3); CHECK(!said_no(d, q), "a row"); }
        if (k % 10 == 0) CHECK(!said_no(d, back ? "ROLLBACK" : "COMMIT"), "the end of a transaction");
        if (!back) { rows[0]++; sum[0] += k; if (k % 5 == 0) { rows[1]++; sum[1] += k * 3; } }
        if (other && k % 40 == 0) CHECK(ask(other, "SELECT COUNT(*) FROM a") == rows[0], "another handle sees %lld rows", (long long)rows[0]);
    }
    for (int z = 0; z < 2; z++) {
        CHECK(ask(d, "SELECT COUNT(*) FROM a") == rows[0] && ask(d, "SELECT SUM(x) FROM a") == sum[0] && ask(d, "SELECT COUNT(*) FROM b") == rows[1] && ask(d, "SELECT SUM(x) FROM b") == sum[1], "%s", z ? "after closing" : "the rows");
        CHECK(ask(d, "SELECT COUNT(*) FROM a WHERE s = 'text 3' AND x % 7 <> 3") == 0, "each text is with its number");
        if (z) break;
        if (other) vdb_close(other, er, sizeof er);
        CHECK(!vdb_close(d, er, sizeof er), "close");
        CHECK(bytes_of(p) < was + (110u << 10), "330 single rows made the file %llu bytes larger", (unsigned long long)(bytes_of(p) - was));
        if (!(d = small_open(p, 0))) { CHECK(0, "open again"); return; }
    }
    WJBuf rep = {0}; CHECK(!vdb_verify(d, NULL, &rep, er, sizeof er), "verify: %.*s", (int)rep.n, rep.p ? (const char *)rep.p : ""); free(rep.p); memset(&rep, 0, sizeof rep);
    vdb_close(d, er, sizeof er);
#ifndef _WIN32
    for (int z = 0; z < 12; z++) {                                   /* killed at any place, most often in a checkpoint: every row that was promised is there */
        int pp[2]; if (pipe(pp)) return;
        fflush(stdout);
        const pid_t c = fork();
        if (!c) {
            close(pp[0]);
            for (int at = 0;;) { Vdb *h = small_open(p, 0); if (!h) _exit(1); for (int k = 0; k < 20; k++, at++) { if (said_no(h, "INSERT INTO a VALUES (1000000, 'killed')") || write(pp[1], "x", 1) != 1) _exit(1); } vdb_close(h, er, sizeof er); }
        }
        close(pp[1]); int64_t told = 0; char b[4096]; ssize_t g = read(pp[0], b, 1); told += g > 0;      /* a slow computer: from its first row on */
        usleep(20000 + (useconds_t)(rng() % 200000)); kill(c, SIGKILL); waitpid(c, NULL, 0);
        while ((g = read(pp[0], b, sizeof b)) > 0) told += g;
        close(pp[0]);
        if (!(d = small_open(p, 0))) { CHECK(0, "open after a kill"); return; }
        const int64_t now = ask(d, "SELECT COUNT(*) FROM a");
        CHECK(now == rows[0] + told || now == rows[0] + told + 1, "killed: %lld rows, promised %lld", (long long)now, (long long)(rows[0] + told));
        CHECK(told > 0, "the child wrote something"); rows[0] = now;
        CHECK(!vdb_verify(d, NULL, &rep, er, sizeof er), "verify after a kill"); free(rep.p); memset(&rep, 0, sizeof rep);
        vdb_close(d, er, sizeof er);
    }
#endif
    static const char *const more[] = {"", ".wal", ".wal.new", ".lock", ".readers", ".readers.next", ".rows", ".db"};
    for (size_t k = 0; k < sizeof more / sizeof *more; k++) { snprintf(q, sizeof q, "%s%s", p, more[k]); remove(q); }
}
int main(int argc, char **argv) {
    const int many = argc > 1 ? atoi(argv[1]) : 260; const uint64_t first = argc > 2 ? strtoull(argv[2], NULL, 10) : 1;
    const int only = argc > 3 ? atoi(argv[3]) : -1; const char *dir = getenv("TMPDIR"); char p[500], wal[520];
    snprintf(p, sizeof p, "%s/join_test.vcol", dir ? dir : "."); snprintf(wal, sizeof wal, "%s.wal", p);
    for (int how = 0; how < 3; how++) for (int z = 0; z < 8; z++) {
        if (only >= 0 && only != how * 8 + z) continue;
        const int table = z % 4 == 3 ? 2 : z % 4 == 2, docs = z >= 6, fec = z == 1 || z == 5, drops = z >= 4;
        snprintf(p, sizeof p, "%s/join_test%d.vcol", dir ? dir : ".", table != 0); snprintf(wal, sizeof wal, "%s.wal", p);      /* a plain file in the place of a database file waits at its note */
        seed = first * 1000003 + (uint64_t)(how * 8 + z) * 7919 + 1; n = 0;
        remove(p); remove(wal);
        if (!table) { grow(p, 0, docs || z == 4, fec, drops, how, many); continue; }
        VdbOpt o; memset(&o, 0, sizeof o); o.create = 1; o.wait_ms = 20000;
        Vdb *d = NULL; VdbResult *r = NULL;
        int bad = vdb_open(p, &o, &d, er, sizeof er) < 0;
        if (!bad) bad = vdb_exec(d, docs ? "CREATE TABLE a (x bigint, f double precision, s text, j jsonb)" : "CREATE TABLE a (x bigint, f double precision, s text)", NULL, 0, NULL, &r, er, sizeof er) < 0 || vdb_wal(d, table == 2, er, sizeof er) < 0;
        CHECK(!bad, "a database file");
        vdb_result_free(r);
        if (bad) continue;
        char *a = vdb_address(p, "main", "a");
        grow(a, table, docs, 0, drops, how, many);
        free(a);
        WJBuf rep = {0};
        CHECK(vdb_verify(d, "a", &rep, er, sizeof er) == 0, "the database file: %.*s", (int)rep.n, rep.p ? (const char *)rep.p : "");
        free(rep.p);
        vdb_close(d, er, sizeof er);
        a = vdb_address(p, "main", "a"); look(a, 1, "after the database was closed"); free(a);
    }
    remove(p); remove(wal);
    snprintf(p, sizeof p, "%s/join_test0.vcol", dir ? dir : "."); remove(p);
    if (only < 0 || only == 24) { groups(p); damage(p); sorted(p); }
    remove(p);
    if (only < 0 || only == 25) { seed = first * 1000003 + 25; snprintf(p, sizeof p, "%s/join_small.vcol", dir ? dir : "."); small_rows(p); }
    free(all);
    printf("join: %llu checks, %llu failed\n", (unsigned long long)checks, (unsigned long long)failed);
    return failed != 0;
}
