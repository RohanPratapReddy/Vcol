/* history.c: NAME.vcol.hist, the history beside a file: switched on and off, limits, the list, killed programs, many writers. Everything stays in the folder of the test */
#include "../backend/vcol.h"
#include "../backend/db/db.h"
#include "../backend/utils/history/history.h"
#ifndef _WIN32
#include <pthread.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
static char e[1000], dir[600], path[700], hist[720]; static int checks, bad; static WJBuf said;
#define OK(c, ...) do { checks++; if (!(c)) { bad++; printf("NO line %d: ", __LINE__); printf(__VA_ARGS__); printf(" [%s]\n", e); } } while (0)
static void name(const char *n) { snprintf(path, sizeof path, "%s/%s.vcol", dir, n); snprintf(hist, sizeof hist, "%s.hist", path); }
static int ask(const char *more) {                                    /* the answer is in said */
    WJBuf q = {0}; wjb_put(&q, "{\"path\":", 8); wj_quote((const uint8_t *)path, strlen(path), 0, &q); wjb_put(&q, more, strlen(more)); wjb_put(&q, "}", 1);
    said.n = 0; e[0] = 0; const int rc = vcol_history((const char *)q.p, q.n, &said, e, sizeof e); wjb_put(&said, "", 1); free(q.p); return rc;
}
static int has(const char *t) { return said.p && strstr((const char *)said.p, t) != NULL; }
static int times(const char *t) { int n = 0; for (const char *p = (const char *)said.p; p && (p = strstr(p, t)); p += strlen(t)) n++; return n; }
static Vdb *open_it(void) { VdbOpt o; memset(&o, 0, sizeof o); o.create = 1; o.wait_ms = 30000; Vdb *d = NULL; return vdb_open(path, &o, &d, e, sizeof e) ? NULL : d; }
static int run(Vdb *d, const char *q) { VdbResult *r = NULL; const int rc = vdb_exec(d, q, NULL, 0, NULL, &r, e, sizeof e); vdb_result_free(r); return rc; }
static long long one(Vdb *d, const char *q) { VdbResult *r = NULL; if (vdb_exec(d, q, NULL, 0, NULL, &r, e, sizeof e)) { vdb_result_free(r); return -999; } const long long v = vdb_result_rows(r) ? vdb_result_cell(r, 0, 0)->i : -998; vdb_result_free(r); return v; }
/* what must be true of every history */
static long long sound(long long most) {
    Vdb *g = NULL; OK(!vdb_open(hist, NULL, &g, e, sizeof e), "open the history"); if (!g) return -1;
    const long long n = one(g, "SELECT count(*) FROM files");
    OK(one(g, "SELECT count(DISTINCT idx) FROM files") == n, "a number twice among %lld", n);
    OK(one(g, "SELECT count(*) FROM changes c LEFT JOIN files f ON f.idx = c.idx WHERE f.idx IS NULL") == 0, "changes without an entry");
    if (most) OK(n <= most && one(g, "SELECT max(idx) FROM files") < most, "%lld entries, most %lld", n, most);
    vdb_close(g, e, sizeof e); return n;
}
static void switches(void) {
    name("switch"); Vdb *d; WJBuf b = {0};
    OK(ask(",\"do\":\"state\"") == VU_E_NOTFOUND && ask(",\"do\":\"off\"") == VU_E_NOTFOUND, "a file that is not there");
    d = open_it(); OK(d && !run(d, "CREATE TABLE a (x int, y text)") && !run(d, "INSERT INTO a VALUES (1,'p'),(2,'q'),(3,'r')"), "make it");
    OK(vu_exists(hist) == 0 && !ask("") && !strcmp((char *)said.p, "{\"on\":false,\"exists\":false}"), "off is the default");
    OK(ask(",\"do\":\"list\"") == VU_E_NOTFOUND, "no list"); OK(!ask(",\"do\":\"off\"") && vu_exists(hist) == 0, "off makes nothing");
    OK(!ask(",\"do\":\"on\"") && has("\"on\":true") && has("\"most\":65536") && has("\"index_bytes\":2") && has("\"held\":1,"), "on: %s", said.p);
    OK(!run(d, "UPDATE a SET y = 'z' WHERE x = 2") && !run(d, "DELETE FROM a WHERE x = 1") && !run(d, "CREATE TABLE b (k int)") && !run(d, "ALTER TABLE b RENAME TO c") && !run(d, "DROP TABLE c"), "changes");
    OK(!ask(",\"do\":\"list\",\"limit\":2") && times("\"idx\":") == 2 && has("\"more\":true"), "two: %s", said.p);
    OK(!ask(",\"do\":\"list\",\"kind\":\"update\"") && times("\"idx\":") == 1 && has("\"rows\":\"1\",\"columns\":\"y\"") && has("SQL UPDATE"), "update: %s", said.p);
    OK(!ask(",\"do\":\"list\",\"kind\":\"delete\",\"table\":\"a\"") && times("\"idx\":") == 1 && has("\"rows\":\"0\""), "delete: %s", said.p);
    OK(!ask(",\"do\":\"list\",\"kind\":\"drop\"") && times("\"idx\":") == 1, "drop: %s", said.p); OK(!ask(",\"do\":\"list\",\"kind\":\"rename\"") && times("\"idx\":") == 1, "rename: %s", said.p);
    OK(!ask(",\"do\":\"list\",\"who\":\"nobody at all\"") && !times("\"idx\":") && has("\"more\":false"), "who: %s", said.p);
    OK(!ask(",\"do\":\"list\",\"to\":\"2020-01-01 00:00:00\"") && !times("\"idx\":"), "to: %s", said.p); OK(!ask(",\"do\":\"list\",\"from\":\"2020-01-01 00:00:00\"") && times("\"idx\":") > 5, "from: %s", said.p);
    OK(!ask(",\"do\":\"off\"") && has("\"on\":false,\"exists\":true"), "off: %s", said.p); const long long n = sound(0);
    OK(!run(d, "INSERT INTO a VALUES (4,'s')") && !run(d, "INSERT INTO a VALUES (5,'t')") && sound(0) == n, "off writes nothing");
    OK(!ask(",\"do\":\"on\"") && sound(0) == n + 1, "on again: one entry"); OK(!ask(",\"do\":\"list\",\"limit\":1") && has("\"unknown\"") && has("\"who\":null") && times("\"rows\":\"") == 2, "what happened between: %s", said.p);
    char to[760]; snprintf(to, sizeof to, "%s/copy.vcol", dir); OK(!vdb_backup(path, to, e, sizeof e), "backup"); OK(!ask("") && !has("\"backup\":null") && has("\"changed_since_backup\":false"), "backup: %s", said.p);
    OK(!run(d, "INSERT INTO a VALUES (6,'u')") && !ask("") && has("\"changed_since_backup\":true"), "since: %s", said.p);
    vdb_close(d, e, sizeof e); sound(65536);
    OK(!vdb_open(hist, NULL, &d, e, sizeof e) && run(d, "DELETE FROM files") && run(d, "CREATE TABLE q (a int)"), "only Vcol writes it"); vdb_close(d, e, sizeof e);
    static const char *const wrong[] = {",\"do\":\"purge\"", ",\"do\":\"list\",\"kind\":\"none\"", ",\"do\":\"list\",\"limit\":0", ",\"do\":\"list\",\"limit\":1001", ",\"do\":\"on\",\"most\":-1", ",\"do\":\"on\",\"most\":\"x\"", ",\"no\":1", ",\"do\":\"list\",\"from\":\"yesterday or so\""};
    for (int k = 0; k < 8; k++) OK(ask(wrong[k]) && e[0], "taken: %s", wrong[k]);
    (void)b;
}
/* the numbers go round, and another most keeps the order */
static void limits(void) {
    static const uint64_t to[] = {5, 300, 7, 70000, 0, 6, 0}; char q[80], a[24];
    name("limit"); Vdb *d = open_it(); OK(d && !run(d, "CREATE TABLE t (a int)") && !run(d, "INSERT INTO t VALUES (0)") && !vhs_on(path, 9, e, sizeof e), "make it");
    for (int k = 0; k < 31; k++) OK(!run(d, "UPDATE t SET a = a + 1"), "update");
    long long n = sound(9); OK(n >= 7, "%lld of 9", n);
    for (int k = 0; k < 7; k++) {
        ask(",\"do\":\"list\",\"limit\":1"); WJBuf was = {0}; const char *at = strstr((char *)said.p, "\"at\""); wjb_put(&was, at ? at : "", at ? 30 : 0); wjb_put(&was, "", 1);
        snprintf(q, sizeof q, ",\"do\":\"on\",\"most\":%llu", (unsigned long long)to[k]); snprintf(a, sizeof a, "\"index_bytes\":%d,", vcol_hist_width(to[k]));
        OK(!ask(q) && has(a), "most %llu: %s", (unsigned long long)to[k], said.p); const long long m = sound((long long)to[k]); OK(m == (to[k] && (long long)to[k] < n ? (long long)to[k] : n), "%lld entries, there were %lld", m, n);
        OK(!ask(",\"do\":\"list\",\"limit\":1") && has((char *)was.p), "the newest is another: %s", said.p); free(was.p);
        for (int z = 0; z < 4; z++) OK(!run(d, "UPDATE t SET a = a + 1"), "update");
        n = sound((long long)to[k]);
    }
    vdb_close(d, e, sizeof e);
}
/* files that are no database */
static void plain(void) {
    name("plain"); int64_t a[100]; for (int k = 0; k < 100; k++) a[k] = k * k;
    W5In in; memset(&in, 0, sizeof in); in.name = (const uint8_t *)"a"; in.name_len = 1; in.kind = W5I_NUMBERS; in.rows = 100; in.values = a; in.nk = 'i'; in.nw = 8; W5Write w; w5_write_defaults(&w);
    uint64_t gen; const uint64_t rows[2] = {3, 50}; OK(!w5_write(path, &in, 1, &w, e, sizeof e) && !vhs_on(path, 0, e, sizeof e), "write, on"); in.rows = 10;
    OK(!w5_append(path, &in, 1, &w, &gen, e, sizeof e), "append"); OK(!w5_delete_rows(path, rows, 2, &w, e, sizeof e), "delete"); W5Write k = w; k.versioned = 1; OK(!w5_delete(path, 0, 5, &k, e, sizeof e), "delete with a version"); OK(!w5_compact(path, &w, e, sizeof e), "compact");
    OK(!ask(",\"do\":\"list\"") && times("\"idx\":") == 5 && has("\"rows\":\"100-109\"") && has("\"rows\":\"3,50\"") && has("\"version\":1"), "entries: %s", said.p); sound(0);
    char to[760]; snprintf(to, sizeof to, "%s/other.vcol", dir); OK(!vu_copy(path, to, VU_CREATE, e, sizeof e), "copy"); strcat(to, ".hist"); OK(vu_exists(to) == 0, "a copy has no history");
    OK(!vu_remove(path, 0, e, sizeof e) && vu_exists(path) == 0 && vu_exists(hist) == 0, "deleted, and its history with it");
    FILE *f = fopen(hist, "w"); if (f) { fputs("mine", f); fclose(f); } OK(!w5_write(path, &in, 1, &w, e, sizeof e) && !vu_remove(path, 0, e, sizeof e) && vu_exists(hist) == 1, "a file of somebody else with that name stays");
}
/* another name: programs, rights and history go along, and nothing is ever written over */
static int beside(const char *p, const char *end) { char f[800]; snprintf(f, sizeof f, "%s%s", p, end); return vu_exists(f) == 1; }
static void rights_of(const char *p, char q[800]) { snprintf(q, 800, "%.*s.qvcol", (int)(strlen(p) - 5), p); }
static void moved(void) {
    char to[700], q[800], q2[800]; name("move"); snprintf(to, sizeof to, "%s/moved.vcol", dir); rights_of(path, q); rights_of(to, q2);
    Vdb *d = open_it(), *o; OK(d && !run(d, "CREATE TABLE t (a int)") && !run(d, "INSERT INTO t VALUES (1)") && !run(d, "CREATE FUNCTION f() RETURNS int BEGIN RETURN 7; END") && !run(d, "CREATE USER ann") && !vhs_on(path, 0, e, sizeof e), "make it");
    OK(!vdb_wal(d, 1, e, sizeof e) && !run(d, "INSERT INTO t VALUES (2)"), "a change that is only in the log"); OK(beside(path, ".wal"), "the log");
    OK(!vdb_begin(d, 0, e, sizeof e) && one(d, "SELECT count(*) FROM t") == 2, "somebody reads"); int rc = vdb_move(path, to, e, sizeof e); OK(rc == VU_E_BUSY && vu_exists(path) == 1 && vu_exists(to) == 0 && vu_exists(q2) == 0, "beside a reader: %d", rc); vdb_rollback(d, NULL, e, sizeof e);
    FILE *f = fopen(to, "w"); if (f) fclose(f); OK(vdb_move(path, to, e, sizeof e) == VU_E_EXISTS, "over a file"); remove(to); f = fopen(q2, "w"); if (f) { fputs("mine", f); fclose(f); } OK(vdb_move(path, to, e, sizeof e) == VU_E_EXISTS && vu_exists(path) == 1 && vu_exists(q2) == 1, "over programs"); remove(q2);
    vdb_close(d, e, sizeof e); OK(!vu_copy(q, q2, VU_CREATE, e, sizeof e), "what a stopped move leaves");
    rc = vdb_move(path, to, e, sizeof e); OK(!rc, "move: %d", rc); OK(!beside(path, "") && !beside(path, ".hist") && !beside(path, ".wal") && vu_exists(q) == 0 && beside(to, ".hist") && vu_exists(q2) == 1, "all of it");
    snprintf(path, sizeof path, "%s", to); snprintf(hist, sizeof hist, "%s.hist", to); d = open_it(); OK(d && one(d, "SELECT count(*) FROM t") == 2 && one(d, "SELECT f()") == 7, "its rows and its programs"); vdb_close(d, e, sizeof e);
    OK(!ask(",\"do\":\"list\",\"kind\":\"rename\"") && times("\"idx\":") == 1, "an entry about it: %s", said.p); sound(0);
    OK(vdb_move(hist, "x.vcol", e, sizeof e) == VU_E_UNSUPPORTED && vdb_move("nothing.vcol", "x.vcol", e, sizeof e) == VU_E_NOTFOUND && vdb_move(path, path, e, sizeof e) == VU_E_EXISTS, "what cannot be moved");
    name("move_plain"); int64_t a[10] = {1}; W5In in; memset(&in, 0, sizeof in); in.name = (const uint8_t *)"a"; in.name_len = 1; in.kind = W5I_NUMBERS; in.rows = 10; in.values = a; in.nk = 'i'; in.nw = 8; W5Write w; w5_write_defaults(&w);
    snprintf(to, sizeof to, "%s/plain2.vcol", dir); OK(!w5_write(path, &in, 1, &w, e, sizeof e) && !vhs_on(path, 5, e, sizeof e) && !vdb_move(path, to, e, sizeof e) && vu_exists(path) == 0 && beside(to, ".hist"), "a plain file"); (void)o;
}
#ifndef _WIN32
/* moves that are killed: the data are in one place, and their rights beside them */
static void torn(void) {
    char to[700], q[800], q2[800]; name("torn"); snprintf(to, sizeof to, "%s/torn2.vcol", dir); rights_of(path, q); rights_of(to, q2);
    Vdb *d = open_it(); OK(d && !run(d, "CREATE TABLE t (a int)") && !run(d, "INSERT INTO t VALUES (1)") && !run(d, "CREATE USER ann") && !vhs_on(path, 100, e, sizeof e), "make it"); vdb_close(d, e, sizeof e);
    for (int k = 0; k < 60; k++) {
        const pid_t p = fork(); if (!p) { char g[400]; for (;;) { if (vu_exists(path) == 1 ? vdb_move(path, to, g, sizeof g) : vdb_move(to, path, g, sizeof g)) { fprintf(stderr, "%s\n", g); _exit(3); } } }
        usleep((useconds_t)(3000 + 7919 * k % 60000)); kill(p, SIGKILL); int st; waitpid(p, &st, 0); OK(WIFSIGNALED(st), "it ended by itself");
        const int a = vu_exists(path) == 1, b = vu_exists(to) == 1; OK(a + b == 1, "%d and %d", a, b); OK(vu_exists(a ? q : q2) == 1, "data without their rights after %d", k);
        OK(beside(a ? path : to, ".hist"), "data without their history after %d", k);
    }
}
/* programs that are killed anywhere: the history never stops a change, and after the next one it knows the state of the file */
static void killed(void) {
    name("killed"); Vdb *d = open_it(); OK(d && !run(d, "CREATE TABLE t (a int)") && !run(d, "INSERT INTO t VALUES (0)") && !vhs_on(path, 50, e, sizeof e), "make it"); vdb_close(d, e, sizeof e);
    for (int k = 0; k < 25; k++) {
        const pid_t p = fork();
        if (!p) { Vdb *g = open_it(); if (g) for (;;) if (run(g, "INSERT INTO t VALUES (1)")) _exit(3); _exit(2); }
        usleep((useconds_t)(20000 + 7919 * k % 90000)); kill(p, SIGKILL); int st = 0; waitpid(p, &st, 0); OK(WIFSIGNALED(st), "it ended by itself with %d", WEXITSTATUS(st));
        d = open_it(); OK(d != NULL, "open after %d", k); if (!d) return;
        OK(!run(d, "INSERT INTO t VALUES (2)"), "write after %d", k); const long long n = one(d, "SELECT count(*) FROM t");
        OK(!ask(",\"do\":\"list\",\"limit\":1") && times("\"idx\":") == 1, "list after %d", k); char last[40]; snprintf(last, sizeof last, "%lld\"", n - 1); OK(has(last), "row %s is not in the newest entry: %s", last, said.p);
        vdb_close(d, e, sizeof e); sound(50);
    }
}
static int wrong_; static void *writer(void *x) { char f[500]; VdbOpt o; memset(&o, 0, sizeof o); o.wait_ms = 60000; Vdb *d; (void)x; if (vdb_open(path, &o, &d, f, sizeof f)) { __atomic_fetch_add(&wrong_, 1, __ATOMIC_RELAXED); return NULL; }
    for (int k = 0; k < 12; k++) { VdbResult *r = NULL; if (vdb_exec(d, "INSERT INTO t VALUES (7)", NULL, 0, NULL, &r, f, sizeof f)) { printf("writer: %s\n", f); __atomic_fetch_add(&wrong_, 1, __ATOMIC_RELAXED); } vdb_result_free(r); } vdb_close(d, f, sizeof f); return NULL; }
static void many(void) {
    name("many"); Vdb *d = open_it(); OK(d && !run(d, "CREATE TABLE t (a int)") && !vhs_on(path, 1000, e, sizeof e), "make it"); vdb_close(d, e, sizeof e);
    pid_t p[2]; for (int k = 0; k < 2; k++) if (!(p[k] = fork())) { pthread_t t[3]; for (int z = 0; z < 3; z++) pthread_create(&t[z], NULL, writer, NULL); for (int z = 0; z < 3; z++) pthread_join(t[z], NULL); _exit(wrong_ != 0); }
    for (int k = 0; k < 6; k++) { usleep(60000); OK(!ask(k & 1 ? ",\"do\":\"on\",\"most\":100000" : ",\"do\":\"on\",\"most\":500"), "another most beside writers"); }
    for (int k = 0; k < 2; k++) { int st; waitpid(p[k], &st, 0); OK(!st, "writers: %d", st); }
    d = open_it(); OK(one(d, "SELECT count(*) FROM t") == 72, "rows"); vdb_close(d, e, sizeof e); sound(100000);
}
#endif
int main(int c, char **v) {
    const char *t = getenv("TMPDIR"), *only = c > 1 ? v[1] : NULL; snprintf(dir, sizeof dir, "%s/history-%d", t && *t ? t : ".", (int)v9_getpid());
    if (vu_mkdirs(dir, e, sizeof e)) { printf("no folder %s\n", dir); return 1; }
    if (!getenv("VCOL_CONFIG_DIR")) {                                 /* what is approved here is nothing for the account */
#ifdef _WIN32
        static char conf[1100]; char whole[1024]; snprintf(conf, sizeof conf, "VCOL_CONFIG_DIR=%s", _fullpath(whole, dir, sizeof whole) ? whole : dir); _putenv(conf);
#else
        char *whole = realpath(dir, NULL); setenv("VCOL_CONFIG_DIR", whole ? whole : dir, 1); free(whole);
#endif
    }
    static const struct { const char *n; void (*f)(void); } all[] = {{"switches", switches}, {"limits", limits}, {"plain", plain}, {"moved", moved},
#ifndef _WIN32
        {"killed", killed}, {"torn", torn}, {"many", many},
#endif
    };
    for (size_t k = 0; k < sizeof all / sizeof *all; k++) if (!only || !strcmp(only, all[k].n)) { all[k].f(); fflush(stdout); }
    free(said.p); printf("history: %d checks, %d failed\n", checks, bad); return bad != 0;
}
