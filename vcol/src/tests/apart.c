/* apart.c: what other programs see of a transaction that creates and changes tables, and what is left of it when it is killed.
 * apart FOLDER [ROUNDS [SEED [PART]]] */
#include "../backend/vcol.h"
#include "../backend/db/db.h"
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <glob.h>
#include <time.h>
#include <unistd.h>

static int bad; static _Thread_local char err[800]; static uint64_t seed = 7;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return (uint32_t)(seed >> 20) % n; }
#define OK(x, ...) do { if (!(x)) { bad++; printf("NO  line %d: ", __LINE__); printf(__VA_ARGS__); printf(" (%s)\n", err); } } while (0)
static int run(Vdb *d, const char *q) { VdbResult *r = NULL; err[0] = 0; const int rc = vdb_exec(d, q, NULL, 0, NULL, &r, err, sizeof err); vdb_result_free(r); return rc; }
static void ask(Vdb *d, const char *q, char *to, size_t n) {         /* all cells, as text */
    VdbResult *r = NULL; err[0] = 0; to[0] = 0;
    if (vdb_exec(d, q, NULL, 0, NULL, &r, err, sizeof err)) { snprintf(to, n, "!%s", err); return; }
    size_t at = 0;
    for (uint64_t y = 0; y < vdb_result_rows(r); y++) for (uint32_t c = 0; c < vdb_result_cols(r); c++) {
        const VdbCell *x = vdb_result_cell(r, y, c); if (at + 100 > n) break;
        at += (size_t)snprintf(to + at, n - at, "%s", c ? "|" : ";");
at += (size_t)snprintf(to + at, n - at, "%.*s", x->p ? (int)x->n : 1, x->p ? x->p : "~");
    }
    vdb_result_free(r);
}
static void gone(const char *p) { char t[1000]; glob_t g; snprintf(t, sizeof t, "%s*", p); if (!glob(t, 0, NULL, &g)) { for (size_t k = 0; k < g.gl_pathc; k++) unlink(g.gl_pathv[k]); globfree(&g); } }
static Vdb *enter(const char *p, uint32_t wait) { VdbOpt o; memset(&o, 0, sizeof o); o.create = 1; o.wait_ms = wait; Vdb *d = NULL; if (vdb_open(p, &o, &d, err, sizeof err) || vdb_use(d, "main", err, sizeof err)) { printf("cannot open %s: %s\n", p, err); exit(1); } return d; }
static void state(Vdb *d, char *to, size_t n) {                      /* the tables and all that is in them */
    char names[2000], q[200]; ask(d, "SHOW TABLES", names, sizeof names); size_t at = (size_t)snprintf(to, n, "%s\n", names);
    for (char *s = names, *e; *s; s = e) { if (*s == ';') s++; e = s + strcspn(s, ";"); if (e == s) break; snprintf(q, sizeof q, "SELECT * FROM %.*s ORDER BY 1", (int)(e - s), s); ask(d, q, to + at, n - at); at += strlen(to + at); if (at + 2 < n) { to[at++] = '\n'; to[at] = 0; } }
}
static int step(Vdb *d) {                                            /* one command that may well fail */
    char q[300]; const uint32_t t = rnd(4), u = rnd(4), i = rnd(50);
    switch (rnd(12)) {
    case 0: snprintf(q, sizeof q, "CREATE TABLE t%u (id int, v text DEFAULT 'n%u')", t, i); break;
    case 1: snprintf(q, sizeof q, "DROP TABLE IF EXISTS t%u", t); break;
    case 2: snprintf(q, sizeof q, "ALTER TABLE t%u ADD COLUMN IF NOT EXISTS c%u int DEFAULT %u", t, u, i); break;
    case 3: snprintf(q, sizeof q, "ALTER TABLE t%u RENAME TO t%u", t, u); break;
    case 4: snprintf(q, sizeof q, "CREATE TABLE IF NOT EXISTS t%u AS SELECT id, v FROM t%u", t, u); break;
    case 5: snprintf(q, sizeof q, "DELETE FROM t%u WHERE id %% 3 = %u", t, i % 3); break;
    case 6: snprintf(q, sizeof q, "UPDATE t%u SET v = 'w%u' WHERE id > %u", t, i, i / 2); break;
    case 7: snprintf(q, sizeof q, "CREATE OR REPLACE VIEW w%u AS SELECT %u AS id", t, i); break;
    default: snprintf(q, sizeof q, "INSERT INTO t%u (id) SELECT generate_series(%u, %u)", t, i, i + rnd(30)); break;
    }
    return run(d, q);
}
static char s0[1 << 18], s1[1 << 18], s2[1 << 18], mid[1 << 18];
/* what a transaction does is all there after COMMIT and nothing of it after ROLLBACK or a kill; another handle sees the old state until then */
static void rounds(const char *p, uint32_t n) {
    for (uint32_t k = 0; k < n && bad < 5; k++) {
        const uint32_t end = rnd(4), steps = 1 + rnd(8);
        Vdb *d = enter(p, 0); state(d, s0, sizeof s0);
        if (end == 3) {                                              /* killed somewhere in between */
            vdb_close(d, err, sizeof err);
            int to[2]; if (pipe(to)) exit(1);
            const pid_t c = fork();
            if (!c) { d = enter(p, 0); run(d, "BEGIN"); for (uint32_t z = 0; z < steps; z++) { if (run(d, "SAVEPOINT s")) _exit(2); if (step(d)) run(d, "ROLLBACK TO s"); } if (write(to[1], "x", 1) != 1) _exit(2); pause(); _exit(0); }
            char b; close(to[1]); if (read(to[0], &b, 1) != 1) OK(0, "the other program ended by itself"); close(to[0]);
            Vdb *o = enter(p, 1); state(o, s1, sizeof s1); OK(!strcmp(s0, s1), "round %u: another program sees what is not committed\n%s---\n%s", k, s0, s1);
            kill(c, SIGKILL); waitpid(c, NULL, 0);
            state(o, s1, sizeof s1); OK(!strcmp(s0, s1), "round %u: a killed transaction left something\n%s---\n%s", k, s0, s1);
            OK(!run(o, "CREATE TABLE IF NOT EXISTS t0 (id int, v text)"), "round %u: nothing can be written after a kill", k);
            OK(!run(o, "CHECK DATABASE"), "round %u: check", k);
            vdb_close(o, err, sizeof err);
            for (uint32_t z = 0; z < steps; z++) seed += z;
            continue;
        }
        OK(!run(d, "BEGIN"), "begin");
        if (rnd(2)) OK(!run(d, "SAVEPOINT s"), "savepoint");         /* before the first table is touched */
        int marked = 0;
        for (uint32_t z = 0; z < steps; z++) {
            OK(!run(d, "SAVEPOINT s"), "savepoint");
            if (z == steps / 2) { state(d, s1, sizeof s1); memcpy(mid, s1, sizeof mid); marked = !run(d, "SAVEPOINT m"); OK(!run(d, "SAVEPOINT s"), "savepoint"); }
            if (step(d)) { char why[800]; snprintf(why, sizeof why, "%s", err); OK(!run(d, "ROLLBACK TO s"), "round %u: back to the savepoint after: %s", k, why); }
        }
        if (marked && !rnd(3)) { OK(!run(d, "ROLLBACK TO m"), "back to m"); state(d, s1, sizeof s1); OK(!strcmp(s1, mid), "round %u: the savepoint was another state\n%s---\n%s", k, mid, s1); }
        state(d, s1, sizeof s1);
        { Vdb *o = enter(p, 1); state(o, s2, sizeof s2); OK(!strcmp(s0, s2), "round %u: seen before the commit\n%s---\n%s", k, s0, s2); vdb_close(o, err, sizeof err); }
        if (end) OK(!run(d, "COMMIT"), "round %u: commit", k); else OK(!run(d, "ROLLBACK"), "round %u: rollback", k);
        state(d, s2, sizeof s2); OK(!strcmp(end ? s1 : s0, s2), "round %u: after the %s\n%s---\n%s", k, end ? "commit" : "rollback", end ? s1 : s0, s2);
        if (rnd(2)) step(d);
        if (!rnd(4)) { char e[8]; vdb_wal(d, rnd(2) ? 1 : 0, e, sizeof e); }
        vdb_close(d, err, sizeof err);
        Vdb *o = enter(p, 0); OK(!run(o, "CHECK DATABASE"), "round %u: check", k); vdb_close(o, err, sizeof err);
    }
}
/* many take jobs from one table: every job is done once */
#define JOBS 120
static char jobs_file[900]; static int how_many[JOBS + 1]; static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static void *worker(void *arg) {
    Vdb *d = enter(jobs_file, 0); char a[200], q[200]; const int how = *(const int *)arg;      /* 0 SKIP LOCKED, 1 waits, 2 one command, 3 the same inside a transaction */
    for (int none = 0; none < 3 && bad < 5;) {
        if (how >= 2) {
            static const char *const take = "UPDATE jobs SET state = 'done', n = n + 1 WHERE id IN (SELECT id FROM jobs WHERE state = 'new' ORDER BY id LIMIT 1 FOR UPDATE SKIP LOCKED) RETURNING id";
            int rc = how == 3 ? run(d, "BEGIN") : 0; if (!rc) ask(d, take, a, sizeof a);
            if (how == 3 && !rc && *a != '!') rc = run(d, "COMMIT");
            pthread_mutex_lock(&mu); OK(!rc && *a != '!', "take %d: %d %s", how, rc, a); if (!rc && *a == ';' && atoi(a + 1) <= JOBS) how_many[atoi(a + 1)]++; pthread_mutex_unlock(&mu);
            if (*a != ';') none++;
            continue;
        }
        if (run(d, "BEGIN")) { pthread_mutex_lock(&mu); OK(0, "begin"); pthread_mutex_unlock(&mu); break; }
        ask(d, how ? "SELECT id FROM jobs WHERE state = 'new' ORDER BY id LIMIT 1 FOR UPDATE" : "SELECT id FROM jobs WHERE state = 'new' ORDER BY id LIMIT 1 FOR UPDATE SKIP LOCKED", a, sizeof a);
        if (how == 1 && strstr(a, "locked by another")) { run(d, "ROLLBACK"); continue; }      /* it has waited as long as it may, on a slow computer: once more */
        if (!*a || *a == '!') { if (*a == '!') { pthread_mutex_lock(&mu); OK(0, "take: %s", a); pthread_mutex_unlock(&mu); } run(d, "ROLLBACK"); none++; continue; }
        const int id = atoi(a + 1);
        snprintf(q, sizeof q, "UPDATE jobs SET state = 'done', n = n + 1 WHERE id = %d", id);
        int rc = run(d, q); if (!rc) rc = run(d, "COMMIT");
        pthread_mutex_lock(&mu); OK(!rc, "job %d: %d", id, rc); if (!rc && id >= 0 && id <= JOBS) how_many[id]++; pthread_mutex_unlock(&mu);
    }
    vdb_close(d, err, sizeof err);
    return NULL;
}
static void queue(const char *p, int how) {
    pthread_t t[6]; Vdb *d = enter(p, 0); char q[200], a[200]; const int n = how == 1 ? JOBS / 4 : JOBS;
    snprintf(jobs_file, sizeof jobs_file, "%s", p); memset(how_many, 0, sizeof how_many);
    run(d, "DROP TABLE IF EXISTS jobs"); OK(!run(d, "CREATE TABLE jobs (id int PRIMARY KEY, state text, n int)"), "jobs");
    snprintf(q, sizeof q, "INSERT INTO jobs SELECT g, 'new', 0 FROM generate_series(1, %d) g", n); OK(!run(d, q), "jobs");
    for (int k = 0; k < 6; k++) pthread_create(&t[k], NULL, worker, &how);
    for (int k = 0; k < 6; k++) pthread_join(t[k], NULL);
    for (int k = 1; k <= n; k++) OK(how_many[k] == 1, "job %d was done %d times", k, how_many[k]);
    ask(d, "SELECT count(*), sum(n) FROM jobs WHERE state = 'done'", a, sizeof a); snprintf(q, sizeof q, ";%d|%d", n, n); OK(!strcmp(a, q), "%s, not %s", a, q);
    vdb_close(d, err, sizeof err);
}
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }
static void *later(void *arg) { usleep(150000); OK(!run((Vdb *)arg, "COMMIT"), "commit"); return NULL; }
static void locks(const char *p) {
    Vdb *a = enter(p, 0), *b = enter(p, 60); char x[300]; pthread_t t; double at;
    OK(!run(a, "CREATE TABLE lk (id int PRIMARY KEY, v int)") && !run(a, "CREATE TABLE nk (id int, v text)") && !run(a, "INSERT INTO lk SELECT g, 0 FROM generate_series(1, 10) g") && !run(a, "INSERT INTO nk VALUES (1, 'a'), (2, 'b')"), "tables");
    OK(!run(a, "BEGIN") && !run(a, "SELECT * FROM lk WHERE id = 3 FOR UPDATE"), "lock");
    OK(run(b, "UPDATE lk SET v = 1 WHERE id = 3") == VU_E_BUSY, "a locked row was changed"); OK(run(b, "DELETE FROM lk WHERE id > 2") == VU_E_BUSY, "a locked row was deleted");
    OK(run(b, "INSERT INTO lk VALUES (3, 9) ON CONFLICT (id) DO UPDATE SET v = 9") == VU_E_BUSY, "a locked row was changed by an insert");
    OK(!run(b, "UPDATE lk SET v = 5 WHERE id = 4") && !run(b, "INSERT INTO lk VALUES (11, 0)"), "other rows are free");
    ask(b, "SELECT id FROM lk WHERE id < 5 ORDER BY id LIMIT 2 OFFSET 1 FOR UPDATE SKIP LOCKED", x, sizeof x); OK(!strcmp(x, ";2;4"), "%s", x);
    ask(b, "SELECT id FROM lk WHERE id = 3 FOR UPDATE NOWAIT", x, sizeof x); OK(strstr(x, "locked by another") != NULL, "%s", x);
    ask(b, "SELECT id FROM lk WHERE id = 3 FOR SHARE", x, sizeof x); OK(strstr(x, "locked by another") != NULL, "%s", x);
    ask(b, "UPDATE lk SET v = 5 WHERE id = (SELECT id FROM lk WHERE id > 2 ORDER BY id LIMIT 1 FOR UPDATE SKIP LOCKED) RETURNING id", x, sizeof x); OK(!strcmp(x, ";4"), "in a subquery: %s", x);
    ask(b, "WITH n AS (SELECT id FROM lk WHERE id = 3 FOR UPDATE NOWAIT) UPDATE lk SET v = 5 WHERE id IN (SELECT id FROM n)", x, sizeof x); OK(strstr(x, "locked by another") != NULL, "%s", x);
    OK(!run(a, "UPDATE lk SET v = v + 1 WHERE id = 3") && !run(a, "COMMIT"), "the one who has the lock"); ask(b, "SELECT v FROM lk WHERE id = 3", x, sizeof x); OK(!strcmp(x, ";1"), "%s", x);
    OK(!run(b, "UPDATE lk SET v = 1 WHERE id = 3"), "free again");
    /* shared: both may have it, nobody changes it */
    OK(!run(a, "BEGIN") && !run(a, "SELECT * FROM nk WHERE id = 1 FOR SHARE") && !run(b, "BEGIN") && !run(b, "SELECT * FROM nk WHERE id = 1 FOR SHARE"), "shared");
    OK(!run(a, "UPDATE nk SET v = 'x' WHERE id = 1") && run(a, "SELECT * FROM lk WHERE id = 1") == 0, "update"); at = now(); pthread_create(&t, NULL, later, b); OK(!run(a, "COMMIT"), "waits for the other reader"); OK(now() - at > 0.1, "it did not wait"); pthread_join(t, NULL);
    /* a join, only one of its tables; savepoints; the end frees */
    OK(!run(a, "BEGIN") && !run(a, "SELECT * FROM lk JOIN nk ON lk.id = nk.id WHERE nk.id = 2 FOR UPDATE OF nk"), "join");
    OK(!run(b, "UPDATE lk SET v = 7 WHERE id = 2") && run(b, "DELETE FROM nk WHERE id = 2") == VU_E_BUSY, "only one table"); OK(!run(a, "ROLLBACK") && !run(b, "DELETE FROM nk WHERE id = 2"), "free after ROLLBACK");
    /* an update that waits sees what the other one left */
    { Vdb *c = enter(p, 0); OK(!run(a, "BEGIN") && !run(a, "SELECT v FROM lk WHERE id = 5 FOR UPDATE") && !run(a, "UPDATE lk SET v = 100 WHERE id = 5"), "lock"); pthread_create(&t, NULL, later, a); OK(!run(c, "UPDATE lk SET v = v + 1 WHERE id = 5"), "waits"); pthread_join(t, NULL); ask(c, "SELECT v FROM lk WHERE id = 5", x, sizeof x); OK(!strcmp(x, ";101"), "%s", x); vdb_close(c, err, sizeof err); }
    /* many rows: the whole table */
    OK(!run(a, "INSERT INTO lk SELECT g, 0 FROM generate_series(100, 9000) g") && !run(a, "BEGIN") && !run(a, "SELECT id FROM lk WHERE id > 99 FOR UPDATE"), "many"); OK(run(b, "UPDATE lk SET v = 1 WHERE id = 8999") == VU_E_BUSY, "many"); OK(!run(a, "COMMIT") && !run(b, "UPDATE lk SET v = 1 WHERE id = 8999"), "many, free");
    OK(run(a, "SELECT count(*) FROM lk FOR UPDATE") && run(a, "SELECT DISTINCT v FROM lk FOR UPDATE") && run(a, "SELECT 1 UNION SELECT 2 FOR UPDATE") && run(a, "SELECT * FROM lk FOR UPDATE OF zz"), "what cannot be locked");
    /* a program that dies with a lock */
    int to[2]; if (pipe(to)) exit(1); const pid_t c = fork();
    if (!c) { Vdb *d = enter(p, 0); if (run(d, "BEGIN") || run(d, "SELECT * FROM lk WHERE id = 1 FOR UPDATE")) _exit(2); if (write(to[1], "x", 1) != 1) _exit(2); pause(); _exit(0); }
    char z; close(to[1]); OK(read(to[0], &z, 1) == 1, "the other program"); close(to[0]);
    OK(run(b, "UPDATE lk SET v = 1 WHERE id = 1") == VU_E_BUSY, "locked by another program"); kill(c, SIGKILL); waitpid(c, NULL, 0); OK(!run(b, "UPDATE lk SET v = 1 WHERE id = 1"), "free after its death");
    vdb_close(a, err, sizeof err); vdb_close(b, err, sizeof err);
}
int main(int argc, char **argv) {
    char p[900], q[910]; const char *dir = argc > 1 ? argv[1] : "."; const uint32_t n = argc > 2 ? (uint32_t)atoi(argv[2]) : 150;
    if (argc > 3) seed = strtoull(argv[3], NULL, 10) * 0x9E3779B97F4A7C15ull | 1;
    snprintf(p, sizeof p, "%s/apart%llu.vcol", dir, (unsigned long long)(seed % 1000003)); gone(p);
    if (n) rounds(p, n);
    const int part = argc > 4 ? atoi(argv[4]) : -1;                  /* 0..3 a queue, 4 the locks, else all */
    if (part < 0 || part == 4) locks(p);
    for (int k = 0; k < 4; k++) if (part < 0 || part == k) queue(p, k);
    { /* the lock is held from the first table on, and freed at the end */
        Vdb *a = enter(p, 0), *b = enter(p, 1);
        OK(!run(a, "BEGIN") && !run(a, "CREATE TABLE zz (a int)"), "create"); OK(run(b, "CREATE TABLE yy (a int)") == VU_E_BUSY, "two at once");
        OK(!run(a, "COMMIT"), "commit"); OK(!run(b, "INSERT INTO zz VALUES (1)"), "after the commit"); vdb_close(a, err, sizeof err); vdb_close(b, err, sizeof err);
    }
    snprintf(q, sizeof q, "%s.*", p); glob_t g; if (!glob(q, 0, NULL, &g)) { for (size_t k = 0; k < g.gl_pathc; k++) if (strstr(g.gl_pathv[k], ".read-") || strstr(g.gl_pathv[k], ".tmp-")) OK(0, "left behind: %s", g.gl_pathv[k]); globfree(&g); }
    gone(p);
    printf("apart: %u rounds, %d mistakes\n", n, bad);
    return bad != 0;
}
