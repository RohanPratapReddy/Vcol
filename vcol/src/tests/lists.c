/* Lists in pages: the segments of a table with their bounds (SPEC 15.1) and the dead ranges of a database file (SPEC 20.6). Every search is compared with a copy in memory, every
 * byte of a list is damaged once, bounds are made false with all checksums right, files are cut in the middle of an append, and lists of older programs go on in pages.
 *   lists [SEGMENTS [SEED]] */
#include "../backend/vcol.h"
#include "../backend/db/db.h"
#include "../backend/utils/checks/check.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <io.h>
#define cut_file(f, n) _chsize_s(_fileno(f), (long long)(n))
#else
#include <unistd.h>
#define cut_file(f, n) ftruncate(fileno(f), (off_t)(n))
#endif

static char er[600];
static uint64_t checks, failed, seed;
static uint64_t rng(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed; }
#define CHECK(ok, ...) do { checks++; if (!(ok)) { failed++; if (failed < 30) { printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf(" | %s\n", er); } } } while (0)
#define U(x) ((unsigned long long)(x))

enum { ID, TIME, FEW, REAL, SMALL, WILD, NCOL };                     /* rising numbers; times; times of which many are the same; doubles with NaN; u16; any i32 */
static const char *const names[NCOL] = {"id", "t", "few", "f", "u", "w"};
typedef struct { int64_t id, t, few; double f; uint16_t u; int32_t w; } Row;
static Row *all; static uint64_t n, room;
static int64_t clock_at;
static uint8_t *slurp(const char *p, uint64_t *len) { FILE *f = fopen(p, "rb"); if (!f) { *len = 0; return calloc(1, 1); } fseek(f, 0, SEEK_END); *len = (uint64_t)ftell(f); rewind(f); uint8_t *b = malloc(*len + 1); if (fread(b, 1, *len, f) != *len) *len = 0; fclose(f); return b; }
static void spit(const char *p, const uint8_t *b, uint64_t len) { FILE *f = fopen(p, "wb"); if (fwrite(b, 1, len, f) != len) failed++; fclose(f); }
static int image(const char *p, uint64_t m) {                        /* m new rows as a file of its own */
    int64_t *id = malloc(m * 8), *t = malloc(m * 8), *few = malloc(m * 8); double *f = malloc(m * 8); uint16_t *u = malloc(m * 2); int32_t *w = malloc(m * 4);
    if (n + m > room) { room = (n + m) * 2; all = realloc(all, room * sizeof *all); }
    for (uint64_t k = 0; k < m; k++) {
        clock_at += (int64_t)(rng() % 2000);
        Row *r = &all[n++];
        r->id = id[k] = (int64_t)n * 3 - 100; r->t = t[k] = rng() % 50 ? clock_at : INT64_MIN; r->few = few[k] = clock_at / 5000000 * 5000000;
        r->f = f[k] = rng() % 20 ? (double)n / 7 - (double)(rng() % 100) : NAN; r->u = u[k] = (uint16_t)(n / 50); r->w = w[k] = (int32_t)rng();
    }
    W5In in[NCOL]; W5Write o; w5_write_defaults(&o); o.level = 1; o.threads = 1; o.partition_rows = 1ull << 31;      /* it is added as a segment: one image */
    memset(in, 0, sizeof in);
    const void *const v[NCOL] = {id, t, few, f, u, w}; static const uint8_t size[NCOL] = {8, 8, 8, 8, 2, 4};
    for (int c = 0; c < NCOL; c++) {
        in[c].name = (const uint8_t *)names[c]; in[c].name_len = (uint32_t)strlen(names[c]); in[c].rows = m; in[c].values = v[c]; in[c].kind = W5I_NUMBERS;
        in[c].nk = c == REAL ? 'f' : c == SMALL ? 'u' : 'i'; in[c].nw = size[c];
        if (c == TIME || c == FEW) { in[c].kind = W5I_DATETIME; in[c].unit = 8; }
    }
    const int rc = w5_write(p, in, NCOL, &o, er, sizeof er);
    free(id); free(t); free(few); free(f); free(u); free(w);
    return rc;
}
static double value(const Row *r, int c) { return c == ID ? (double)r->id : c == TIME ? (double)r->t : c == FEW ? (double)r->few : c == REAL ? r->f : c == SMALL ? r->u : r->w; }      /* all of them are exact */
static int inside(const Row *r, int c, const Row *lo, const Row *hi) { if (c == TIME && r->t == INT64_MIN) return 0; const double x = value(r, c); return x >= value(lo, c) && x <= value(hi, c); }
static void text_of(const Row *r, int c, char *o) { if (c == REAL) sprintf(o, "%.17g", r->f); else sprintf(o, "%lld", (long long)(c == ID ? r->id : c == TIME ? r->t : c == FEW ? r->few : c == SMALL ? r->u : r->w)); }
static void finds(const char *p, int many) {
    for (int z = 0; z < many; z++) {
        W5Many *s = w5set_open(p, 2, er, sizeof er);                 /* a new one each time: no segment is open yet */
        CHECK(s && w5set_rows(s) == n, "open");
        if (!s) return;
        for (int q = 0; q < 4; q++) {
            const int c = (int)(rng() % NCOL);
            Row a = all[rng() % n], b = rng() % 3 ? all[rng() % n] : a;
            if (rng() % 6 == 0) { b.id += 1; b.t += 1; b.few += 1; b.f += 0.01; b.w = b.w < INT32_MAX ? b.w + 1 : b.w; b.u++; if (rng() % 2) a = b; }
            if (rng() % 9 == 0) { a = b = all[n - 1]; a.id = b.id = 1ll << 50; a.few = b.few = -5; a.f = b.f = 1e300; }      /* nowhere */
            if (isnan(a.f) || isnan(b.f)) a.f = b.f = 3;
            if (a.t == INT64_MIN) a.t = b.t;
            if (b.t == INT64_MIN) a.t = b.t = 77;
            if (value(&a, c) > value(&b, c)) { const Row x = a; a = b; b = x; }
            char lo[40], hi[40]; text_of(&a, c, lo); text_of(&b, c, hi);
            uint64_t *at = NULL, hits = 0, want = 0, bad = 0;
            const int rc = w5set_find(s, (uint32_t)c, (const uint8_t *)lo, strlen(lo), (const uint8_t *)hi, strlen(hi), &at, &hits, er, sizeof er);
            CHECK(!rc, "%s from %s to %s", names[c], lo, hi);
            for (uint64_t k = 0; k < n && !rc; k++) if (inside(&all[k], c, &a, &b)) { bad += want >= hits || at[want] != k; want++; }
            CHECK(rc || (!bad && want == hits), "%s from %s to %s: %llu rows, not %llu", names[c], lo, hi, U(hits), U(want));
            free(at);
        }
        w5set_close(s);
    }
}
static int whole(const char *p) { uint64_t rows = 0; return !w5box_verify_chain(p, NULL, NULL, &rows, er, sizeof er) && rows == n; }
static uint32_t crc(const uint8_t *p, uint64_t len) { uint32_t c = ~0u; for (uint64_t k = 0; k < len; k++) { c ^= p[k]; for (int q = 0; q < 8; q++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1))); } return ~c; }
static uint32_t g4(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t g8(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static void p4(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static void p8(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }
static void seal(uint8_t *b, uint64_t len, uint64_t pages) {         /* every checksum of the list made right again */
    uint8_t *t = b + len - 72, *root = b + g8(t + 32);
    for (uint64_t k = 0; k < pages; k++) p4(root + 24 * k + 16, crc(b + g8(root + 24 * k), g4(root + 24 * k + 8)));
    p4(t + 56, crc(root, 24 * pages)); p4(t + 60, crc(t, 60));
}
static int add(const char *p, const char *q, uint64_t m) {           /* m rows as a segment, never joined with others */
    W5State st; const uint64_t first = n;
    if (image(q, m) || w5box_state(p, &st, er, sizeof er)) return -1;
    const int rc = w5box_append(p, (const char *const[]){q}, &first, &m, 1, n, st.size, NULL, er, sizeof er);
    free(st.seg);
    return rc;
}
static uint64_t size_of(const char *p) { FILE *f = fopen(p, "rb"); if (!f) return 0; fseek(f, 0, SEEK_END); const uint64_t l = (uint64_t)ftell(f); fclose(f); return l; }
static void container(const char *p, const char *q, int segs) {
    uint64_t before = 0;
    n = 0; clock_at = 1700000000000000ll;
    CHECK(!image(p, 900), "the first file");
    for (int k = 1; k < segs; k++) {
        before = size_of(p);
        CHECK(!add(p, q, rng() % 5 ? 1 + rng() % 90 : 1 + rng() % 4000), "segment %d", k);
        CHECK(size_of(p) - before - size_of(q) <= 64 * 240 + 24 * ((uint64_t)k / 32 + 2) + 72 + 16, "segment %d: %llu bytes for the list", k, U(size_of(p) - before - size_of(q)));
        if (k % 40 == 39 || k == 1) { CHECK(whole(p), "the chain with %d segments", k + 1); finds(p, 6); }
    }
    CHECK(whole(p), "the chain"); finds(p, 40);
    W5Trailer t; uint64_t len, bounds = 0, trees = 0;
    CHECK(!w5box_trailer(p, &t, er, sizeof er) && t.nseg == (uint32_t)segs, "the trailer");
    if (t.nseg != (uint32_t)segs) { w5box_trailer_free(&t); return; }
    for (uint32_t k = 0; k < t.nseg; k++) { bounds += t.seg[k].nb; for (uint32_t z = 0; z < t.seg[k].nb; z++) trees += t.seg[k].b[z].kind == 3; }
    CHECK(bounds == (uint64_t)NCOL * t.nseg && trees > 10, "%llu bounds, %llu of time trees", U(bounds), U(trees));
    uint8_t *b = slurp(p, &len), *was = malloc(len);
    memcpy(was, b, len);
    const uint64_t root = t.entries_off, pages = (len - 72 - root) / 24;
    CHECK(pages > (uint64_t)segs / 64 && pages <= (uint64_t)segs / 32 + 1, "%llu pages", U(pages));
    uint64_t missed = 0;                                             /* a changed bit anywhere in the pages, the root or the trailer */
    for (uint64_t k = 0; k < pages; k++) for (uint64_t at = g8(b + root + 24 * k), end = at + g4(b + root + 24 * k + 8); at < end; at += 1 + rng() % 90) {
        b[at] ^= (uint8_t)(1 << rng() % 8); spit(q, b, len); W5Trailer x; if (!w5box_trailer(q, &x, er, sizeof er)) { missed++; w5box_trailer_free(&x); } b[at] = was[at];
    }
    for (uint64_t at = root; at < len; at++) { b[at] ^= (uint8_t)(1 << rng() % 8); spit(q, b, len); if (w5box_is(q) == 1) { W5Trailer x; if (!w5box_trailer(q, &x, er, sizeof er)) { missed++; w5box_trailer_free(&x); } } b[at] = was[at]; }
    CHECK(!missed, "%llu damaged lists were accepted", U(missed));
    for (int z = 0; z < 35; z++) {                                   /* a bound that leaves out a value, a page of another list, an entry too many: all checksums are right */
        const uint64_t pg = rng() % pages, off = g8(b + root + 24 * pg), m = g4(b + root + 24 * pg + 12), plen = g4(b + root + 24 * pg + 8);
        uint8_t *bound = b + off + 48 * m + 24 * (rng() % ((plen - 48 * m) / 24));
        const int how = z % 7; int may_open = how < 3 ? -1 : 0;          /* -1: when the smallest is above the largest now, opening says so already */
        if (how == 0) { if (bound[20] == 2) { double x; memcpy(&x, bound, 8); x += fabs(x) * 0.001 + 1e-3; memcpy(bound, &x, 8); } else p8(bound, g8(bound) + 1); }
        if (how == 1) { if (bound[20] == 2) { double x; memcpy(&x, bound + 8, 8); x -= fabs(x) * 0.001 + 1e-3; memcpy(bound + 8, &x, 8); } else p8(bound + 8, g8(bound + 8) - 1); }
        if (how == 2) bound[20] ^= 1;
        if (how == 3) p4(b + root + 24 * pg + 12, (uint32_t)m - 1);
        if (how == 4) bound[23] = 1;
        if (how == 5) p4(b + off + 44, 9);
        if (how == 6) { bound[20] = 2; p8(bound, 0x7FF8000000000000ull); }
        if (bound[20] == 2 && how < 2 && isinf(*(double *)(void *)bound)) { memcpy(b, was, len); continue; }
        seal(b, len, pages); spit(q, b, len);
        W5Trailer x; const int opens = !w5box_trailer(q, &x, er, sizeof er);
        if (opens) w5box_trailer_free(&x);
        CHECK(may_open < 0 || opens == may_open, "false list %d: %s", how, opens ? "accepted" : "refused");
        CHECK(!whole(q), "false list %d: verify says it is right", how);
        if (opens) { W5Many *s = w5set_open(q, 2, er, sizeof er); CHECK(s && w5set_verify(s, er, sizeof er), "false list %d: the set says it is right", how); w5set_close(s); }
        memcpy(b, was, len);
    }
    for (int z = 0; z < 3; z++) {                                    /* a generation number that no file can have: nothing is reserved for it */
        p8(b + len - 56, z ? z == 1 ? 1ull << 40 : 0xD000000000000000ull : len / 72 + 1); seal(b, len, pages); spit(q, b, len);
        char st[100]; uint64_t cut; CHECK(!whole(q), "generation %d", z); CHECK(!w5box_repair(q, 0, NULL, st, sizeof st, &cut, er, sizeof er), "generation %d: repair", z); memcpy(b, was, len);
    }
    for (int z = 0; z < 6; z++) {                                    /* an append that was cut off */
        const uint64_t at = before + 1 + (z ? rng() % (len - before - 1) : len - before - 2); char st[100]; uint64_t cut;
        spit(q, was, at);
        CHECK(w5box_repair(q, 1, NULL, st, sizeof st, &cut, er, sizeof er) == 0 && !strcmp(st, "repaired") && size_of(q) == before, "cut at %llu: %s", U(at), st);
        CHECK(!w5box_verify_chain(q, NULL, NULL, NULL, er, sizeof er), "cut at %llu: the chain", U(at));
    }
    b[len - 14] ^= 1; spit(q, b, len);                               /* only the checksum of the trailer */
    { char st[100]; uint64_t cut; CHECK(!w5box_repair(q, 1, NULL, st, sizeof st, &cut, er, sizeof er) && !strcmp(st, "repaired") && size_of(q) == len && whole(q), "a checksum: %s", st); }
    { uint8_t *o = malloc(200); char st[100]; uint64_t cut;           /* the mark of a trailer where no trailer can stand */
        for (uint64_t at = 8; at < 100; at += 8) { memset(o, 0, 200); memcpy(o, was, 8); memcpy(o + at, "TRLCVCLV", 8); spit(q, o, at + 8); (void)w5box_repair(q, 1, NULL, st, sizeof st, &cut, er, sizeof er); CHECK(size_of(q) == at + 8, "a mark at %llu", U(at)); }
        free(o); }
    /* the same table as an older program would have left it: one list in one piece. It is read, and the next append writes pages */
    uint64_t old = 0; const uint64_t seg0 = t.seg[0].len, listed = 48ull * t.nseg;
    uint8_t *o = calloc(1, len + listed + 8ull * t.nseg + 100), *list = calloc(1, listed);
    for (uint32_t k = 0; k < t.nseg; k++) {
        old = (old + 7) / 8 * 8; memcpy(o + old, was + t.seg[k].off, t.seg[k].len);
        uint8_t *e = list + 48ull * k; p8(e, old); p8(e + 8, t.seg[k].len); p8(e + 16, t.seg[k].row_start); p8(e + 24, t.seg[k].nrows); p4(e + 40, t.seg[k].footer_crc);
        old += t.seg[k].len;
    }
    old = (old + 7) / 8 * 8; memcpy(o + old, list, listed);
    uint8_t *f = o + old + listed;
    memcpy(f, "VCLT", 4); p4(f + 4, 3); p8(f + 8, old + listed + 72); p8(f + 16, 1); p8(f + 24, seg0); p8(f + 32, old); p4(f + 40, t.nseg); p4(f + 44, 1); p8(f + 48, n); p4(f + 56, crc(list, listed)); p4(f + 60, crc(f, 60)); memcpy(f + 64, "TRLCVCLV", 8);
    spit(p, o, old + listed + 72); free(o); free(list);
    CHECK(whole(p), "a list in one piece"); finds(p, 6);
    for (int k = 0; k < 5; k++) CHECK(!add(p, q, 50), "behind it, %d", k);
    CHECK(whole(p), "the chain from one to the other"); finds(p, 10);
    w5box_trailer_free(&t);
    CHECK(!w5box_trailer(p, &t, er, sizeof er) && t.seg[3].nb == NCOL, "its segments have bounds now");
    w5box_trailer_free(&t); free(b); free(was);
}
/* a table of a database file while somebody reads it: nothing can be wiped, so the dead ranges add up; then the reader goes */
static VdbResult *run(Vdb *d, const char *sql) { VdbResult *r = NULL; CHECK(vdb_exec(d, sql, NULL, 0, NULL, &r, er, sizeof er) >= 0, "%s", sql); return r; }
static uint64_t waiting(Vdb *d) { WJBuf b = {0}; uint64_t v = UINT64_MAX; if (vdb_state(d, &b, er, sizeof er) == 0) { char *t = malloc(b.n + 1); memcpy(t, b.p, b.n); t[b.n] = 0; const char *x = strstr(t, "\"waiting\":"); if (x) v = strtoull(x + 10, NULL, 10); free(t); } free(b.p); return v; }
static void dead(const char *p, int commits) {
    VdbOpt o; memset(&o, 0, sizeof o); o.create = 1; o.wait_ms = 20000;
    Vdb *d = NULL; char sql[200]; WJBuf rep = {0};
    CHECK(vdb_open(p, &o, &d, er, sizeof er) >= 0, "a database file");
    if (!d) return;
    vdb_result_free(run(d, "CREATE TABLE a (x bigint, y bigint)")); vdb_result_free(run(d, "CREATE TABLE b (x bigint)")); vdb_result_free(run(d, "INSERT INTO a VALUES (1, 1), (2, 2)")); vdb_result_free(run(d, "INSERT INTO b VALUES (7)"));
    char *a = vdb_address(p, "main", "b");
    W5Many *reader = w5set_open(a, 2, er, sizeof er);
    CHECK(reader != NULL, "a reader");
    uint64_t was = size_of(p), sum = 3, most = 0;
    int64_t last = 2;
    for (int k = 0; k < commits; k++) {
        snprintf(sql, sizeof sql, "INSERT INTO a VALUES (%d, %d)", k + 3, k); last = k + 3; sum += (uint64_t)last;
        vdb_result_free(run(d, sql));
        if (rng() % 7 == 0) { vdb_result_free(run(d, rng() % 2 ? "DROP TABLE b" : "SELECT 1")); vdb_result_free(run(d, "CREATE TABLE IF NOT EXISTS b (x bigint)")); vdb_result_free(run(d, "INSERT INTO b VALUES (8)")); }
        const uint64_t now = size_of(p);
        if (now > was && now - was > most) most = now - was;
        was = now;
        if (k % 150 == 149 || k == commits - 1) {
            const int64_t v = v5c_db_verify(p, er, sizeof er); CHECK(v > 0, "the checker after %d commits: %lld", k + 1, (long long)v);
            rep.n = 0; CHECK(vdb_verify(d, "a", &rep, er, sizeof er) == 0, "verify after %d commits", k + 1);
        }
    }
    const uint64_t kept = waiting(d);
    CHECK(kept > 1000 && kept != UINT64_MAX, "%llu bytes wait", U(kept));
    w5set_close(reader);
    vdb_result_free(run(d, "INSERT INTO a VALUES (0, 0)"));
    CHECK(waiting(d) == 0, "%llu bytes wait when nobody reads", U(waiting(d)));
    CHECK(v5c_db_verify(p, er, sizeof er) > 0, "the checker after wiping");
    snprintf(sql, sizeof sql, "SELECT 1 FROM a WHERE x = %lld", (long long)last);
    VdbResult *r = run(d, "SELECT sum(x), count(*) FROM a"); vdb_result_free(r); vdb_result_free(run(d, sql));
    char *aa = vdb_address(p, "main", "a"); W5Many *s = w5set_open(aa, 2, er, sizeof er);
    CHECK(s && w5set_rows(s) == (uint64_t)commits + 3, "the rows of the table");
    if (s) { W5Val v; CHECK(!w5set_values(s, 0, 0, w5set_rows(s), &v, er, sizeof er), "read"); uint64_t got = 0; for (uint64_t k = 0; k < v.rows; k++) got += (uint64_t)((int64_t *)(void *)v.data)[k]; CHECK(got == sum, "sum %llu, not %llu", U(got), U(sum)); w5v_free(&v); w5set_close(s); }
    free(aa); free(a); free(rep.p);
    CHECK(vdb_vacuum(d, NULL, er, sizeof er) >= 0 && v5c_db_verify(p, er, sizeof er) > 0, "written again");
    vdb_close(d, er, sizeof er);
    printf("%d commits beside a reader: %llu bytes waited, at most %llu bytes for one commit\n", commits, U(kept), U(most));
}
/* a bound can be the very value that is deleted: nothing of it may be left in the file or its log when the database is closed */
#define SECRET 0x1122334455667788ll
static int left(const char *p) { uint64_t len; uint8_t *b = slurp(p, &len); const int64_t x = SECRET; int c = 0; for (uint64_t k = 0; k + 8 <= len; k++) c += !memcmp(b + k, &x, 8); free(b); return c; }
static void gone(const char *p) {
    static const char *const how[] = {"DELETE FROM a WHERE id = 1234605616436508552", "UPDATE a SET id = 5 WHERE id = 1234605616436508552", "DROP TABLE a", "TRUNCATE TABLE a"};
    char q[600], wal[560]; snprintf(wal, sizeof wal, "%s.wal", p);
    for (int z = 0; z < 16; z++) {
        const int now = z / 4 == 1, log = z / 4 == 2, plain = z / 4 == 3; int seen = 0;      /* wiped at once; with a log; a file with segments that becomes a database */
        remove(p); remove(wal);
        VdbOpt o; memset(&o, 0, sizeof o); o.create = 1; o.wait_ms = 20000; o.purge_now = now; Vdb *d = NULL; VdbResult *r = NULL;
        if (plain) {
            for (int k = 0; k < 40; k++) {
                int64_t x[2] = {k, k == 7 ? SECRET : k + 100}; W5In in; W5Write w; w5_write_defaults(&w); w.level = 1; w.threads = 1; memset(&in, 0, sizeof in);
                in.name = (const uint8_t *)"id"; in.name_len = 2; in.rows = 2; in.values = x; in.kind = W5I_NUMBERS; in.nk = 'i'; in.nw = 8;
                CHECK(!(k ? w5_append(p, &in, 1, &w, NULL, er, sizeof er) : w5_write(p, &in, 1, &w, er, sizeof er)), "append");
            }
            seen = left(p);
            CHECK(!vdb_init(p, NULL, er, sizeof er), "a file that becomes a database");
        }
        CHECK(vdb_open(p, &o, &d, er, sizeof er) >= 0, "open");
        if (!d) return;
        if (plain) {                                                 /* its table is called like the file */
            char name[520]; const char *b = strrchr(p, '/'); snprintf(name, sizeof name, "%s", b ? b + 1 : p); *strstr(name, ".vcol") = 0;
            snprintf(q, sizeof q, "ALTER TABLE %s RENAME TO a", name); vdb_result_free(run(d, q));
        } else {
            vdb_result_free(run(d, "CREATE TABLE a (id bigint)"));
            if (log) CHECK(vdb_wal(d, 1, er, sizeof er) >= 0, "a log");
            for (int k = 0; k < 40; k++) { snprintf(q, sizeof q, "INSERT INTO a VALUES (%d), (%lld)", k, k == 7 ? SECRET : k + 100ll); vdb_result_free(run(d, q)); if (k == 7 || k == 20) seen += left(p) + left(wal); }
        }
        CHECK(seen > 0, "%d: the value was never there", z);
        r = NULL; CHECK(vdb_exec(d, how[z % 4], NULL, 0, NULL, &r, er, sizeof er) >= 0, "%s", how[z % 4]); vdb_result_free(r);
        if (now) CHECK(!left(p) && !left(wal), "%s, wiped at once: %d copies left", how[z % 4], left(p) + left(wal));
        CHECK(vdb_close(d, er, sizeof er) >= 0, "close");
        CHECK(!left(p) && !left(wal), "%s, case %d: %d copies left in the file, %d in the log", how[z % 4], z / 4, left(p), left(wal));
        CHECK(v5c_db_verify(p, er, sizeof er) >= 0, "the checker, case %d", z);
    }
    remove(p); remove(wal);
}
/* a table that claims more segments than its pages or the file can have, all checksums right: it is refused before anything is reserved */
static void claims(const char *p) {
    VdbOpt o; memset(&o, 0, sizeof o); o.create = 1; o.wait_ms = 20000; Vdb *d = NULL;
    CHECK(vdb_open(p, &o, &d, er, sizeof er) >= 0, "open");
    if (!d) return;
    vdb_result_free(run(d, "CREATE TABLE a (x bigint)")); vdb_result_free(run(d, "INSERT INTO a VALUES (1)")); vdb_close(d, er, sizeof er);
    uint64_t len; uint8_t *b = slurp(p, &len), *was = malloc(len); memcpy(was, b, len);
    static const uint32_t many[] = {65, 1000, 10000000, 0xFFFFFFFF, 1};
    for (int z = 0; z < 5; z++) {
        uint8_t *t = b + len - 72, *root = b + g8(t + 32), *dbs = b + g8(root + 64), *one = b + g8(dbs + 32), *tabs = b + g8(one + 64);
        p4(tabs + 48, many[z]);
        p4(one + 76, crc(tabs, 96ull * g4(one + 72))); p4(dbs + 44, crc(one, g4(dbs + 40))); p4(root + 76, crc(dbs, 64ull * g4(root + 72))); p4(t + 56, crc(root, 64 + 16ull * (g4(t + 44) + g4(t + 48)))); p4(t + 60, crc(t, 60));
        spit(p, b, len);
        char *a = vdb_address(p, "main", "a"); W5Many *s = w5set_open(a, 2, er, sizeof er); const int good = many[z] == 1;
        CHECK(good == (s != NULL), "%u segments claimed: %s", many[z], s ? "opened" : "refused");
        CHECK(good == (v5c_db_verify(p, er, sizeof er) > 0), "%u segments claimed: the checker", many[z]);
        w5set_close(s); free(a); memcpy(b, was, len);
    }
    free(b); free(was); remove(p);
}
static uint64_t part(Vdb *d, const char *name) { WJBuf b = {0}; uint64_t v = UINT64_MAX; char k[40]; snprintf(k, sizeof k, "\"%s\":", name); if (!vdb_state(d, &b, er, sizeof er)) { wjb_put(&b, "", 1); const char *x = strstr((char *)b.p, k); if (x) v = strtoull(x + strlen(k), NULL, 10); } free(b.p); return v; }
static int does(Vdb *d, const char *q) { VdbResult *r = NULL; const int rc = vdb_exec(d, q, NULL, 0, NULL, &r, er, sizeof er); vdb_result_free(r); return rc; }
/* what the state says about deleted rows: a part of the live bytes, until the table is written again */
static void deleted(const char *p) {
    VdbOpt o; memset(&o, 0, sizeof o); o.create = 1; o.idle_ms = UINT32_MAX; Vdb *d = NULL;
    CHECK(!vdb_open(p, &o, &d, er, sizeof er), "open"); if (!d) return;
    CHECK(!does(d, "CREATE TABLE t (a int, b text)") && !does(d, "INSERT INTO t SELECT g, 'text ' || g * 7919 FROM generate_series(1, 20000) g"), "fill");
    CHECK(part(d, "deleted") == 0, "nothing is deleted yet");
    CHECK(!does(d, "UPDATE t SET a = a + 0 WHERE a = 5") && part(d, "deleted") == 0, "a change of a value is no deleted row");
    CHECK(!does(d, "DELETE FROM t WHERE a > 5000"), "delete");
    const uint64_t live = part(d, "live"), del = part(d, "deleted");
    CHECK(del > live / 2 && del < live * 4 / 5, "3 of 4 rows: %llu of %llu", U(del), U(live));
    CHECK(!does(d, "BEGIN") && part(d, "deleted") == del && !does(d, "ROLLBACK"), "inside a transaction");
    CHECK(!vdb_vacuum(d, NULL, er, sizeof er) && part(d, "deleted") == 0 && part(d, "live") < live / 2, "after VACUUM");
    CHECK(!vdb_close(d, er, sizeof er), "close"); remove(p);
}
/* two ends of one column are one search (w5set_filter): the same rows as each end alone, and both lists cut */
static uint64_t dice = 88172645463325252ull;
static uint32_t roll(uint32_t n) { dice ^= dice << 13; dice ^= dice >> 7; dice ^= dice << 17; return (uint32_t)(dice % n); }
static void ranges(const char *p) {
    enum { N = 20000, C = 5 }; static const char *const name[C] = {"i", "f", "d", "t", "s"}; static const uint8_t up[2] = {W5_OP_GE, W5_OP_GT}, down[2] = {W5_OP_LE, W5_OP_LT};
    int64_t *a = (int64_t *)malloc(N * 8 * 3); double *f = (double *)malloc(N * 8); uint8_t *ok = (uint8_t *)malloc(N), *txt = (uint8_t *)malloc(N * 8); uint64_t *ends = (uint64_t *)malloc(N * 8), t = 0;
    for (int k = 0; k < N; k++) { for (int z = 0; z < 3; z++) a[z * N + k] = (int64_t)roll(3000) - 1500; f[k] = k % 997 ? (roll(3000) - 1500.0) / 4 : strtod("nan", NULL); ok[k] = roll(10) != 0; t += (uint64_t)sprintf((char *)txt + t, "%04u", roll(3000)); ends[k] = t; }
    W5In in[C]; memset(in, 0, sizeof in); for (int k = 0; k < C; k++) { in[k].name = (const uint8_t *)name[k]; in[k].name_len = 1; in[k].rows = N; in[k].valid = ok; }
    in[0].kind = W5I_NUMBERS; in[0].nk = 'i'; in[0].nw = 8; in[0].values = a; in[1].kind = W5I_NUMBERS; in[1].nk = 'f'; in[1].nw = 8; in[1].values = f; in[2].kind = W5I_DECIMAL; in[2].places = 1; in[2].values = a + N;
    in[3].kind = W5I_DATETIME; in[3].unit = 3; in[3].values = a + 2 * N; in[4].kind = W5I_TEXT; in[4].bytes = txt; in[4].ends = ends;
    W5Write w; w5_write_defaults(&w); w.partition_rows = 3000; remove(p); CHECK(!w5_write(p, in, C, &w, er, sizeof er), "write"); W5Many *s = w5set_open(p, 2, er, sizeof er); CHECK(s != NULL, "open");
    for (int q = 0; s && q < 1500; q++) {
        const uint32_t col = (uint32_t)q % C; int lo = (int)roll(3400) - 1700, hi = q % 7 ? lo + (int)roll(400) - 20 : (int)roll(3400) - 1700; char l[2][40]; const int turn = (int)roll(2), n = 2 + !roll(4);
        if (col == 4) { lo = abs(lo); hi = abs(hi); }
        for (int z = 0; z < 2; z++) { const int v = z ? hi : lo; if (col == 1) snprintf(l[z], 40, "%.2f", v / 4.0); else if (col == 2) snprintf(l[z], 40, "%s%d.%d", v < 0 ? "-" : "", abs(v) / 10, abs(v) % 10); else snprintf(l[z], 40, col == 4 ? "%04d" : "%d", v); }
        W5Pred d[3]; memset(d, 0, sizeof d); d[turn] = (W5Pred){.col = col, .op = up[roll(2)], .val = (const uint8_t *)l[0], .val_len = strlen(l[0])}; d[!turn] = (W5Pred){.col = col, .op = down[roll(2)], .val = (const uint8_t *)l[1], .val_len = strlen(l[1])};
        d[2] = (W5Pred){.col = 0, .op = W5_OP_GE, .val = (const uint8_t *)"100", .val_len = 3};
        uint64_t *r = NULL, nr = 0, at = 0; uint8_t *hits = (uint8_t *)calloc(N, 1); int bad = w5set_filter(s, d, (uint32_t)n, 1, &r, &nr, er, sizeof er);
        for (int z = 0; z < n; z++) { uint64_t *o = NULL, no = 0; bad |= w5set_filter(s, &d[z], 1, 1, &o, &no, er, sizeof er); for (uint64_t y = 0; y < no; y++) hits[o[y]]++; free(o); }
        for (uint64_t k = 0; k < N && !bad; k++) if (hits[k] == n) { bad = at >= nr || r[at] != k; at++; }
        CHECK(!bad && at == nr, "%s from %s to %s: %llu rows, not %llu", name[col], l[0], l[1], U(nr), U(at)); free(r); free(hits);
    }
    w5set_close(s); free(a); free(f); free(ok); free(txt); free(ends);
}
/* ORDER BY a column LIMIT n looks at few rows only: the same questions with the column as (c + 0), which that way does not take, have to give the same rows */
static char *said(Vdb *d, const char *t) {
    VdbResult *r = NULL; WJBuf b = {0}; const int rc = vdb_exec(d, t, NULL, 0, NULL, &r, er, sizeof er);
    CHECK(!rc, "%.200s", t);
    if (!rc) vdb_pack_result(r, 0, 5000, &b, er, sizeof er);
    vdb_result_free(r); wjb_put(&b, "", 1); return (char *)b.p;
}
static void first_rows(const char *p) {
    VdbOpt o; Vdb *d = NULL; memset(&o, 0, sizeof o); o.create = 1; remove(p); CHECK(!vdb_open(p, &o, &d, er, sizeof er), "open"); if (!d) return;
    char *t = (char *)malloc(4 << 20), *x; int id = 0; free(said(d, "CREATE TABLE t (up INT NOT NULL, mix INT, few INT, big BIGINT, day TIMESTAMP, grp INT)"));
    for (int k = 0; k < 3; k++) {
        size_t l = (size_t)sprintf(t, "INSERT INTO t VALUES ");
        for (int q = 0; q < 14000; q++, id++) {
            char m[20], y[40]; if (roll(50)) sprintf(m, "%d", (int)roll(1000000) - 500000); else strcpy(m, "NULL");
            if (roll(90)) sprintf(y, "'20%02u-%02u-%02u %02u:%02u:00'", 10 + roll(15), 1 + roll(12), 1 + roll(28), roll(24), roll(60)); else strcpy(y, "NULL");
            l += (size_t)sprintf(t + l, "%s(%d,%s,%u,%lld,%s,%u)", q ? "," : "", id * 3 - 60000, m, roll(5), (long long)(dice >> 1) * (roll(2) ? 1 : -1), y, roll(300));
        }
        free(said(d, t));
    }
    static const char *const col[5] = {"up", "mix", "few", "big", "day"}, *const way[5] = {"", " DESC", " NULLS FIRST", " DESC NULLS LAST", " ASC"};
    for (int k = 0; k < 200; k++) {
        if (k == 50) { free(said(d, "UPDATE t SET mix = mix - 700000 WHERE grp = 7")); free(said(d, "DELETE FROM t WHERE grp = 9 OR up BETWEEN 100 AND 9000")); }
        if (k == 100) free(said(d, "INSERT INTO t VALUES (-900000, NULL, 9, 5, NULL, 1), (900000, 900000, -1, -5, '1999-01-01 00:00:00', 2)"));
        const uint32_t a = roll(5), w = roll(6); char c[300] = "", more[60] = "", q1[800], q2[800];
        if (w == 1) sprintf(c, "WHERE up %s %d", roll(2) ? ">=" : "<", (int)roll(130000) - 62000);
        if (w == 2) sprintf(c, "WHERE grp = %u", roll(300));
        if (w == 3) sprintf(c, "WHERE %s > %d AND grp < %u", a == 4 ? "up" : col[a], (int)roll(100000) - 50000, 1 + roll(300));
        if (w == 4) sprintf(c, "WHERE day >= '20%02u-05-05 00:00:00'", 10 + roll(16));
        if (w == 5) sprintf(c, "WHERE %d < up AND up <= %d", (int)roll(60000) - 60000, (int)roll(70000));
        if (roll(2)) sprintf(more, ", %s%s", col[roll(4)], roll(2) ? " DESC" : "");
        const uint32_t many = 1 + roll(roll(2) ? 20 : 600), off = roll(3) ? 0 : roll(300); const char *y = way[roll(5)];
        sprintf(q1, "SELECT * FROM t %s ORDER BY %s%s%s LIMIT %u OFFSET %u", c, col[a], y, more, many, off);
        sprintf(q2, "SELECT * FROM t %s ORDER BY %s%s%s%s LIMIT %u OFFSET %u", c, a == 4 ? "coalesce(day, NULL)" : col[a], a == 4 ? "" : " + 0", y, more, many, off);
        char *z = said(d, q2); x = said(d, q1); CHECK(!strcmp(x, z), "other rows: %s", q1); free(x); free(z);
    }
    free(t); vdb_close(d, er, sizeof er); remove(p);
}
int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    const int segs = argc > 1 ? atoi(argv[1]) : 170; const uint64_t s0 = argc > 2 ? strtoull(argv[2], NULL, 10) : 1;
    const char *dir = getenv("TMPDIR"); char p[500], q[520], l[540];
    snprintf(p, sizeof p, "%s/lists_%d_%llu.vcol", dir ? dir : ".", segs, U(s0)); snprintf(q, sizeof q, "%s.seg", p);
    seed = s0 * 1000003 + 77;
    static const char *const more[] = {"", ".wal", ".lock", ".readers", ".readers.next", ".seg", ".seg.lock"};      /* what a run that was stopped left */
    for (int k = 0; k < 7; k++) { snprintf(l, sizeof l, "%s%s", p, more[k]); remove(l); }
    container(p, q, segs < 40 ? 40 : segs);
    remove(p); remove(q);
    dead(p, segs * 4);
    gone(p);
    claims(p);
    deleted(p);
    ranges(p); first_rows(p);
    remove(p); snprintf(l, sizeof l, "%s.lock", p); remove(l); snprintf(l, sizeof l, "%s.readers", p); remove(l); snprintf(l, sizeof l, "%s.readers.next", p); remove(l);
    snprintf(l, sizeof l, "%s.lock", q); remove(l);
    free(all);
    printf("lists: %llu checks, %llu failed\n", U(checks), U(failed));
    return failed != 0;
}
