/* threads.c (tests): SQL, documents and keys from many threads at once, on one file. Nothing may be lost: sums and counts are known at the end, and a reader never sees half a transfer.
 * threads [folder] [rounds]. Under ThreadSanitizer: make races */
#include "../backend/vcol.h"
#include "../backend/db/db.h"
#include "companion.h"
#ifndef _WIN32
#include <pthread.h>
#endif
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { EACH = 3 };
static char file[900], kfile[900];
static int rounds = 20;
static atomic_int bad, over, again;
static VdbKeys *keys;
static void no(const char *what, const char *err) { if (atomic_fetch_add(&bad, 1) < 20) fprintf(stderr, "%s: %s\n", what, err); }
static Vdb *enter(const char *p) { char e[600] = ""; VdbOpt o; Vdb *d = NULL; memset(&o, 0, sizeof o); o.create = 1; if (vdb_open(p, &o, &d, e, sizeof e)) no("open", e); return d; }
static void leave(Vdb *d) { char e[600] = ""; if (d && vdb_close(d, e, sizeof e)) no("close", e); }
/* one command; the first number of its answer goes to n */
static int sql(Vdb *d, const char *q, long long *n) {
    char e[600] = ""; VdbResult *r = NULL;
    const int rc = vdb_exec(d, q, NULL, 0, NULL, &r, e, sizeof e);
    if (!rc && n) { const VdbCell *c = vdb_result_rows(r) ? vdb_result_cell(r, 0, 0) : NULL; *n = c && c->type == VDB_T_INT ? (long long)c->i : -1; }
    if (rc && rc != VU_E_CONFLICT) no(q, e);
    vdb_result_free(r);
    return rc;
}
static int doc(Vdb *d, const char *q, WJBuf *out) {
    char e[600] = ""; WJBuf r = {0};
    const int rc = vdb_doc(d, q, strlen(q), &r, e, sizeof e);
    if (rc) no(q, e); else if (strstr((const char *)r.p, "writeErrors")) no(q, (const char *)r.p);
    if (out) *out = r; else free(r.p);
    return rc;
}
static void *move(void *a) {                                         /* transfers, each a transaction of its own */
    Vdb *d = enter(file); const int me = (int)(intptr_t)a; char q[200];
    for (int k = 0; d && k < rounds; k++) for (int t = 0;; t++) {
        if (me == 1 && k % 2) {                                      /* the same as a procedure */
            snprintf(q, sizeof q, "CALL transfer(%d, %d)", (k + me) % 5, (k + me) % 5 + 5); const int one = sql(d, q, NULL); if (!one || one != VU_E_CONFLICT) break;
            atomic_fetch_add(&again, 1); if (t > 2000) { no("transfer", "never got through"); break; } continue;
        }
        int rc = sql(d, "BEGIN", NULL);
        snprintf(q, sizeof q, "UPDATE Account SET left_ = left_ - 1 WHERE id = %d", (k + me) % 5); if (!rc) rc = sql(d, q, NULL);
        snprintf(q, sizeof q, "UPDATE Account SET left_ = left_ + 1 WHERE id = %d", (k + me) % 5 + 5); if (!rc) rc = sql(d, q, NULL);
        if (!rc) rc = sql(d, "COMMIT", NULL);
        if (!rc) break;
        char e[200]; vdb_rollback(d, NULL, e, sizeof e); atomic_fetch_add(&again, 1);
        if (t > 2000) { no("transfer", "never got through"); break; }
    }
    leave(d); return NULL;
}
static void *count(void *a) {                                        /* one command each: these are repeated by the library */
    Vdb *d = enter(file); (void)a;
    for (int k = 0; d && k < rounds; k++) { int t = 0; while (sql(d, "INSERT INTO seen VALUES ('x', 1) ON CONFLICT (name) DO UPDATE SET n = seen.n + 1", NULL) == VU_E_CONFLICT && t++ < 2000) atomic_fetch_add(&again, 1); }
    leave(d); return NULL;
}
static void *renew(void *a) {                                        /* a function that is made again and again while others use it */
    Vdb *d = enter(file); char q[200]; (void)a;
    for (int k = 1; d && k <= rounds; k++) { snprintf(q, sizeof q, "CREATE OR REPLACE FUNCTION made() RETURNS int BEGIN RETURN %d; END", k); sql(d, q, NULL); if (k % 8 == 1) sql(d, k % 16 == 1 ? "GRANT delete ON seen TO other" : "REVOKE delete ON seen FROM other", NULL); }
    leave(d); return NULL;
}
static void *limited(void *a) {                                      /* one who may read a single table, while rights and programs change */
    Vdb *d = enter(file); char e[600] = ""; (void)a; if (d && vdb_as(d, "key:AA", e, sizeof e)) no("as", e);
    while (d && !atomic_load(&over)) {
        long long n = 0; VdbResult *r = NULL; char w[800] = ""; const int rc = vdb_exec(d, "SELECT count(*) FROM account", NULL, 0, NULL, &r, w, sizeof w); if (!rc) { const VdbCell *c = vdb_result_rows(r) ? vdb_result_cell(r, 0, 0) : NULL; n = c ? (long long)c->i : -1; } vdb_result_free(r); r = NULL;
        if (rc || n != 10) { char t[900]; snprintf(t, sizeof t, "may read, and could not: %d, %lld rows, %s", rc, n, w); no("rights", t); }
        if (vdb_exec(d, "SELECT n FROM seen", NULL, 0, NULL, &r, e, sizeof e) != VU_E_PERM) no("rights", "may not read, and could");
        vdb_result_free(r); r = NULL; if (vdb_exec(d, "UPDATE account SET left_ = 0", NULL, 0, NULL, &r, e, sizeof e) != VU_E_PERM) no("rights", "may not write, and could");
        vdb_result_free(r); usleep(500);
    }
    leave(d); return NULL;
}
static void *use(void *a) {
    Vdb *d = enter(file); long long was = 0, n = 0; (void)a;
    while (d && !atomic_load(&over)) { if (!sql(d, "SELECT made()", &n) && n < was) no("a function", "an older one came back"); was = n; }
    if (d && (sql(d, "SELECT made()", &n) || n != rounds)) no("a function", "not the last one");
    leave(d); return NULL;
}
static void *look(void *a) {
    Vdb *d = enter(file); (void)a;
    while (d && !atomic_load(&over)) { long long n = 0; if (!sql(d, "SELECT sum(a.left_)::bigint FROM account a JOIN (SELECT id FROM account) b USING (id) WHERE a.id ~ '^[0-9]$'", &n) && n != 1000) no("sum", "half a transfer was seen"); usleep(2000); }
    leave(d); return NULL;
}
static void *docs(void *a) {
    Vdb *d = enter(file); const int me = (int)(intptr_t)a; char q[300];
    for (int k = 0; d && k < rounds; k++) {
        doc(d, "{\"update\":\"c\",\"updates\":[{\"q\":{\"_id\":\"n\"},\"u\":{\"$inc\":{\"n\":1},\"$push\":{\"l\":{\"$each\":[1],\"$slice\":-5}}},\"upsert\":true}]}", NULL);
        snprintf(q, sizeof q, "{\"insert\":\"c\",\"documents\":[{\"_id\":\"%d.%d\",\"g\":%d}]}", me, k, k % 3); doc(d, q, NULL);
        if (k % 4 == 0) doc(d, "{\"aggregate\":\"c\",\"pipeline\":[{\"$match\":{\"g\":{\"$gte\":0}}},{\"$group\":{\"_id\":\"$g\",\"n\":{\"$sum\":1}}},{\"$sort\":{\"_id\":1}}],\"cursor\":{}}", NULL);
    }
    leave(d); return NULL;
}
/* the changes of the documents, while they are made: each once, in their order */
static char from[200];
static int token(const WJBuf *r) { const char *p = r->p ? strstr((const char *)r->p, "postBatchResumeToken") : NULL; return p && (p = strstr(p, "\"_data\":\"")) && sscanf(p + 9, "%199[0-9a-z]", from) == 1; }
static void *follow(void *a) {
    Vdb *d = enter(file); const long long want = 2LL * rounds * EACH; long long seen = 0, n = 0; char q[500]; (void)a;
    for (int empty = 0; d && seen < want && empty < 60;) {
        WJBuf r = {0}; snprintf(q, sizeof q, "{\"aggregate\":\"c\",\"pipeline\":[{\"$changeStream\":{\"resumeAfter\":{\"_data\":\"%s\"},\"fullDocument\":\"updateLookup\"}}],\"cursor\":{\"batchSize\":7},\"maxAwaitTimeMS\":1000}", from);
        if (doc(d, q, &r)) { free(r.p); break; }
        const long long was = seen; wjb_put(&r, "", 1);
        for (const char *p = (const char *)r.p; (p = strstr(p, "\"operationType\":\"")); p++) {
            const char *e = strstr(p + 1, "\"operationType\":\""), *z = strstr(p, "\"fullDocument\":{\"_id\":\"n\""); seen++;
            if (z && (!e || z < e)) { z = strstr(z, "\"n\":{\"$numberInt\":\""); const long long now = z ? atoll(z + 19) : -1; if (now != ++n) { char t[90]; snprintf(t, sizeof t, "%lld, not %lld", now, n); no("the next change", t); n = now; } }
        }
        if (!token(&r)) { no("token", (const char *)r.p); free(r.p); break; }
        free(r.p); empty = seen == was ? empty + 1 : 0;
    }
    if (seen != want || n != want / 2) { char t[90]; snprintf(t, sizeof t, "%lld and %lld, not %lld and %lld", seen, n, want, want / 2); no("changes seen", t); }
    leave(d); return NULL;
}
static void key(VdbKeyConn *c, const char *what, const char *a, const char *b, const char *want) {
    const char *v[3] = {what, a, b}; uint64_t n[3] = {strlen(what), a ? strlen(a) : 0, b ? strlen(b) : 0}; WJBuf r = {0}; char e[600] = "";
    const int rc = vdb_key(c, b ? 3 : a ? 2 : 1, v, n, &r, e, sizeof e); wjb_put(&r, "", 1);
    if (rc || (r.p && *r.p == '-') || (want && strcmp((const char *)r.p, want))) no(what, rc ? e : (const char *)r.p);
    free(r.p);
}
static void *keyed(void *a) {                                        /* one store, a connection for every thread */
    VdbKeyConn *c = vdb_key_connect(keys); (void)a;
    if (!c) { no("connect", ""); return NULL; }
    for (int k = 0; k < rounds * 10; k++) { key(c, "incr", "n", NULL, NULL); key(c, "rpush", "l", "x", NULL); key(c, "lpop", "l", NULL, NULL); key(c, "pfadd", "h", "x", NULL); if (k % 7 == 0) key(c, "expire", "h", "100", NULL); }
    vdb_key_leave(c); return NULL;
}
static atomic_int still, looks;
static void *reads(void *a) {                                        /* while the file is rewritten again and again: who is in no transaction does not notice */
    static const char *const q[] = {"SELECT count(*) FROM account", "SELECT count(*) FROM account a JOIN account b ON a.id = b.id"}; const int me = (int)(intptr_t)a; Vdb *d = enter(file); char e[600], t[900]; VdbKeys *ks = NULL; VdbKeyConn *c = NULL;
    if (d && me == 3) { if (vdb_key_open(d, NULL, &ks, e, sizeof e)) { no("keys", e); leave(d); return NULL; } c = vdb_key_connect(ks); }
    while (d && atomic_load(&still)) {
        int rc = 0; long long n = 10; e[0] = 0;
        if (me < 2) { VdbResult *r = NULL; if (!(rc = vdb_exec(d, q[me], NULL, 0, NULL, &r, e, sizeof e))) n = (long long)vdb_result_cell(r, 0, 0)->i; vdb_result_free(r); }
        else if (me == 2) { static const char f[] = "{\"count\":\"c\"}"; WJBuf r = {0}; rc = vdb_doc(d, f, sizeof f - 1, &r, e, sizeof e); free(r.p); }
        else { const char *w[] = {"GET", "nothing"}; WJBuf r = {0}; rc = vdb_key(c, 2, w, NULL, &r, e, sizeof e); if (r.n && r.p[0] == '-') { rc = 1; snprintf(e, sizeof e, "%.*s", (int)(r.n > 500 ? 500 : r.n), (const char *)r.p); } free(r.p); }
        atomic_fetch_add(&looks, 1); if (rc || n != 10) { snprintf(t, sizeof t, "%d, %lld rows, %s", rc, n, e); no("a read beside VACUUM", t); }
    }
    if (c) vdb_key_leave(c);
    if (ks && vdb_key_close(ks, e, sizeof e)) no("close the keys", e);
    leave(d); return NULL;
}
/* the same new documents at the same moment by everybody: one of them makes each, the others change it, and no one is told that it is there more than once */
#define UPS 8
static atomic_int came;
static void *ups(void *a) {
    Vdb *d = enter(file); char q[200]; (void)a;
    for (int k = 0; k < 40; k++) {
        atomic_fetch_add(&came, 1); while (atomic_load(&came) < UPS * (k + 1)) usleep(20);
        snprintf(q, sizeof q, "{\"update\":\"ups\",\"updates\":[{\"q\":{\"_id\":\"%d\"},\"u\":{\"$inc\":{\"n\":1}},\"upsert\":true}]}", k); if (d) doc(d, q, NULL);
    }
    leave(d); return NULL;
}
int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : "."; if (argc > 2) rounds = atoi(argv[2]);
    char e[600] = "", q[200], want[60]; const char *end[] = {"", ".db", ".wal", ".lock", ".readers", ".readers.next"};
    snprintf(file, sizeof file, "%s/threads_test.vcol", dir); snprintf(kfile, sizeof kfile, "%s/threads_keys.vcol", dir);
    for (int k = 0; k < 12; k++) { char p[960]; snprintf(p, sizeof p, "%s%s", k < 6 ? file : kfile, end[k % 6]); unlink(p); }
    { char p[960]; snprintf(p, sizeof p, "%s/threads_test.qvcol", dir); co_gone(p); /* the whole path: another one does not count */
#ifdef _WIN32
      char whole[700]; if (!_fullpath(whole, dir, sizeof whole)) return 1;
      snprintf(p, sizeof p, "%s/threads_conf", whole);
      _putenv_s("VCOL_CONFIG_DIR", p); }
#else
      char *whole = realpath(dir, NULL); if (!whole) return 1;
      snprintf(p, sizeof p, "%s/threads_conf", whole); free(whole); setenv("VCOL_CONFIG_DIR", p, 1); }                              /* what is approved here is no business of this account */
#endif
    Vdb *d = enter(file), *kd = enter(kfile); if (!d || !kd) return 1;
    sql(d, "CREATE TABLE \"Account\" (id int PRIMARY KEY, left_ int NOT NULL)", NULL); sql(d, "CREATE TABLE seen (name text PRIMARY KEY, n int)", NULL);
    for (int k = 0; k < 10; k++) { snprintf(q, sizeof q, "INSERT INTO account VALUES (%d, 100)", k); sql(d, q, NULL); }
    sql(d, "CREATE TABLE moves (id int, d int)", NULL); sql(d, "CREATE FUNCTION made() RETURNS int BEGIN RETURN 0; END", NULL);
    sql(d, "CREATE USER one KEY 'AA'", NULL); sql(d, "CREATE USER other", NULL); sql(d, "GRANT select ON account TO one", NULL); sql(d, "SET RIGHTS network", NULL);
    sql(d, "CREATE TRIGGER told AFTER UPDATE ON account BEGIN INSERT INTO moves VALUES (NEW.id, NEW.left_ - OLD.left_); END", NULL);
    sql(d, "CREATE PROCEDURE transfer(a int, b int) BEGIN UPDATE account SET left_ = left_ - 1 WHERE id = a; UPDATE account SET left_ = left_ + 1 WHERE id = b; END", NULL);
    VdbKeyOpt o; memset(&o, 0, sizeof o); if (vdb_key_open(kd, &o, &keys, e, sizeof e)) { no("keys", e); return 1; }
    void *(*const job[])(void *) = {move, count, docs, keyed}; pthread_t t[4 * EACH], w, f, g, h, i; WJBuf s = {0};
    doc(d, "{\"create\":\"c\",\"changeStreamPreAndPostImages\":{\"enabled\":true}}", NULL);
    if (doc(d, "{\"aggregate\":\"c\",\"pipeline\":[{\"$changeStream\":{}}],\"cursor\":{}}", &s) || (wjb_put(&s, "", 1), !token(&s))) no("a stream", "no token");
    free(s.p);
    pthread_create(&w, NULL, look, NULL); pthread_create(&f, NULL, follow, NULL); pthread_create(&g, NULL, use, NULL); pthread_create(&h, NULL, renew, NULL); pthread_create(&i, NULL, limited, NULL);
    for (int k = 0; k < 4 * EACH; k++) pthread_create(&t[k], NULL, job[k / EACH], (void *)(intptr_t)(k % EACH));
    for (int k = 0; k < 4 * EACH; k++) pthread_join(t[k], NULL);
    pthread_join(h, NULL); atomic_store(&over, 1); pthread_join(g, NULL); pthread_join(w, NULL); pthread_join(f, NULL); pthread_join(i, NULL);
    long long n = 0; const long long all = (long long)rounds * EACH;
    if (sql(d, "SELECT sum(left_)::bigint FROM account", &n) || n != 1000) { snprintf(e, sizeof e, "%lld, not 1000", n); no("sum of the accounts", e); }
    if (sql(d, "SELECT sum(left_)::bigint FROM account WHERE id < 5", &n) || n != 500 - all) { snprintf(e, sizeof e, "%lld, not %lld", n, 500 - all); no("transfers", e); }
    if (sql(d, "SELECT count(*) FROM moves WHERE abs(d) = 1", &n) || n != 2 * all) { snprintf(e, sizeof e, "%lld, not %lld", n, 2 * all); no("changes a trigger wrote down", e); }
    if (sql(d, "SELECT count(*) FROM (SELECT a.id FROM account a JOIN moves m ON m.id = a.id GROUP BY a.id, a.left_ HAVING a.left_ <> 100 + sum(m.d)) x", &n) || n) no("what a trigger wrote down", "it is not what happened");
    if (sql(d, "SELECT n FROM seen", &n) || n != all) { snprintf(e, sizeof e, "%lld, not %lld", n, all); no("counted by SQL", e); }
    WJBuf r = {0}; snprintf(want, sizeof want, "\"n\":{\"$numberInt\":\"%lld\"}", all);
    if (!doc(d, "{\"find\":\"c\",\"filter\":{\"_id\":\"n\"}}", &r) && !strstr((const char *)r.p, want)) no("counted by documents", (const char *)r.p);
    free(r.p); snprintf(want, sizeof want, "{\"n\":{\"$numberInt\":\"%lld\"}", all + 1);
    if (!doc(d, "{\"count\":\"c\"}", &r) && strncmp((const char *)r.p, want, strlen(want))) no("documents", (const char *)r.p);
    free(r.p);
    VdbKeyConn *c = vdb_key_connect(keys);
    char val[30]; const int m = snprintf(val, sizeof val, "%lld", all * 10); snprintf(want, sizeof want, "$%d\r\n%s\r\n", m, val);
    if (c) { key(c, "get", "n", NULL, want); key(c, "llen", "l", NULL, ":0\r\n"); vdb_key_leave(c); }
    if (vdb_key_close(keys, e, sizeof e)) no("close the keys", e);
    doc(d, "{\"create\":\"ups\"}", NULL); for (int k = 0; k < UPS; k++) pthread_create(&t[k], NULL, ups, NULL);
    for (int k = 0; k < UPS; k++) pthread_join(t[k], NULL);
    r = (WJBuf){0}; snprintf(want, sizeof want, "\"n\":{\"$numberInt\":\"%d\"}", UPS * 40);
    if (!doc(d, "{\"aggregate\":\"ups\",\"pipeline\":[{\"$group\":{\"_id\":null,\"n\":{\"$sum\":\"$n\"}}}],\"cursor\":{}}", &r) && !strstr((const char *)r.p, want)) no("documents made by everybody at once", (const char *)r.p);
    free(r.p);
    int made = 0; atomic_store(&still, 1); for (int k = 0; k < 4; k++) pthread_create(&t[k], NULL, reads, (void *)(intptr_t)k);
    for (int k = 0; k < 12; k++) { VdbResult *x = NULL; sql(d, "UPDATE account SET left_ = left_ + 0 WHERE id = 1", NULL); made += !vdb_exec(d, "VACUUM", NULL, 0, NULL, &x, e, sizeof e); vdb_result_free(x); }
    atomic_store(&still, 0); for (int k = 0; k < 4; k++) pthread_join(t[k], NULL);
    leave(d); leave(kd); printf("threads: %d looks beside %d rewrites\n", atomic_load(&looks), made);
    printf("threads: %d threads, %lld changes of each kind, %d transactions once more, %d mistakes\n", 4 * EACH + 5, all, atomic_load(&again), atomic_load(&bad));
    return atomic_load(&bad) != 0;
}
