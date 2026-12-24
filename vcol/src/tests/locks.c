/* locks.c: many processes on one database file at the same time. locks [seconds for each part, default 3] [name of a part ...]
 *
 * Every part is something that once went wrong (.dmp/concurrency-audit.md): readers that kept a writer out, readers that saw a commit in the middle, went back in time or waited for a stopped
 * writer, writers that never had their turn, locks that a forked child inherited. Not for Windows: it needs fork */
#include "../vcol/vcol.h"
#include "../vcol/db/db.h"
#include <signal.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

typedef struct { volatile int stop, go; volatile uint64_t n[16], bad[16], worst_us[16]; char why[300]; } Shared;
static Shared *sh;
static double seconds = 3;
static char dir[600], db[700];
static int failed;
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + 1e-9 * (double)t.tv_nsec; }
static void bad(int k, const char *f, const char *e) { sh->bad[k]++; if (!sh->why[0]) snprintf(sh->why, sizeof sh->why, "%s: %s", f, e); }
#define CHECK(x, ...) do { if (!(x)) { printf("    FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); failed++; } } while (0)

static Vdb *open_db(uint32_t wait) {
    char e[300]; Vdb *d = NULL; VdbOpt o = {.wait_ms = wait, .create = 1};
    if (vdb_open(db, &o, &d, e, sizeof e)) { fprintf(stderr, "open: %s\n", e); return NULL; }
    return d;
}
static int sql(Vdb *d, const char *t, char *e) { VdbResult *r = NULL; int rc = vdb_exec(d, VDB_POSTGRES, t, NULL, 0, NULL, &r, e, 300); vdb_result_free(r); return rc; }
static int64_t *some; static uint32_t nsome;
static int add(Vdb *d, const char *table, uint64_t rows, char *e) {
    if (nsome < rows) { free(some); some = malloc(rows * 8); nsome = (uint32_t)rows; for (uint64_t k = 0; k < rows; k++) some[k] = (int64_t)(k * 2654435761u % 1000003); }
    W5In c = {.name = (const uint8_t *)"v", .name_len = 1, .rows = rows, .kind = W5I_NUMBERS, .values = some, .nk = 'i', .nw = 8};
    W5Op o = {.op = W5OP_APPEND, .in = &c, .ncols = 1};
    return vdb_change(d, table, &o, 1, e, 300);
}
static void fresh(int wal, uint64_t rows) {
    static int no;
    char e[300];
    memset((void *)sh, 0, sizeof *sh);
    snprintf(db, sizeof db, "%s/%d.vcol", dir, no++);
    Vdb *d = open_db(0);
    CHECK(d && !sql(d, "CREATE TABLE a (v bigint)", e) && !sql(d, "CREATE TABLE b (v bigint)", e), "make: %s", e);
    if (wal) CHECK(!vdb_wal(d, 1, e, sizeof e), "wal: %s", e);
    CHECK(!add(d, "a", 1, e) && !add(d, "b", rows, e), "rows: %s", e);
    vdb_close(d, e, sizeof e);
}
static pid_t child(void (*f)(int), int arg) { fflush(stdout); pid_t p = fork(); if (!p) { while (!sh->go) usleep(100); f(arg); _exit(0); } return p; }
static void run(pid_t *p, int n) { sh->go = 1; usleep((useconds_t)(seconds * 1e6)); sh->stop = 1; for (int k = 0; k < n; k++) { int st; waitpid(p[k], &st, 0); CHECK(WIFEXITED(st) && !WEXITSTATUS(st), "process %d ended with %x", k, st); } }
static void timed(int k, double t) { uint64_t us = (uint64_t)((now() - t) * 1e6); if (us > sh->worst_us[k]) sh->worst_us[k] = us; }

/* ---- readers */
static void look(int k) {                                            /* the number of rows only grows; nothing fails */
    char e[300]; Vdb *d = open_db(0); int64_t was = 0;
    if (!d) { bad(k, "open", "?"); return; }
    while (!sh->stop) {
        double t = now();
        int64_t n = vdb_rows(d, "a", e, sizeof e);
        timed(k, t); sh->n[k]++;
        if (n < 0) bad(k, "vdb_rows", e); else if (n < was) bad(k, "vdb_rows", "fewer rows than before");
        if (n > was) was = n;
        if (!(sh->n[k] & 7)) {
            if (vdb_begin(d, 0, e, sizeof e)) { bad(k, "vdb_begin", e); continue; }
            int64_t a = vdb_rows(d, "a", e, sizeof e), b = vdb_rows(d, "a", e, sizeof e);
            if (a < was || a != b) bad(k, "a transaction", a < 0 ? e : "the state changed inside it");
            vdb_rollback(d, NULL, e, sizeof e);
        }
        if (!(sh->n[k] & 15)) { vdb_close(d, e, sizeof e); if (!(d = open_db(0))) { bad(k, "vdb_open", "failed beside a writer"); return; } }
    }
    vdb_close(d, e, sizeof e);
}
static void opens(int k) {                                           /* opens the whole table and reads it: every value has to be one that was written */
    char e[300], *a = vdb_address(db, "main", "a");
    uint64_t was = 0;
    while (!sh->stop) {
        double t = now();
        W5Many *s = w5set_open(a, 2, e, sizeof e);
        timed(k, t);
        if (!s) { bad(k, "w5set_open", e); continue; }
        uint64_t n = w5set_rows(s); W5Val v = {0};
        if (n < was) bad(k, "w5set_open", "fewer rows than before");
        was = n;
        if (w5set_values(s, 0, 0, n, &v, e, sizeof e)) bad(k, "read", e);
        else for (uint64_t q = 0; q < n; q++) if (((int64_t *)v.data)[q]) { bad(k, "read", "a value that nobody wrote"); break; }
        w5v_free(&v); w5set_close(s); sh->n[k]++;
    }
    free(a);
}
/* ---- writers */
static void adds(int k) {                                            /* one row at a time */
    char e[300]; Vdb *d = open_db(0);
    if (!d) { bad(k, "open", "?"); return; }
    while (!sh->stop) {
        double t = now();
        int rc = add(d, "a", 1, e);
        timed(k, t);
        if (rc) bad(k, "a small commit", e); else sh->n[k]++;
        if (k == 0 && !(sh->n[0] % 40) && vdb_checkpoint(d, e, sizeof e)) bad(k, "checkpoint", e);
    }
    vdb_close(d, e, sizeof e);
}
static void changes(int k) {                                         /* folds, drops: old bytes are wiped */
    char e[300]; Vdb *d = open_db(0);
    if (!d) { bad(k, "open", "?"); return; }
    while (!sh->stop) {
        if (sql(d, "CREATE TABLE t (v bigint)", e) || add(d, "t", 500, e) || sql(d, "UPDATE b SET v = v + 1 WHERE v = 7", e) || vdb_drop(d, "t", e, sizeof e)) bad(k, "change", e);
        else sh->n[k]++;
    }
    vdb_close(d, e, sizeof e);
}
static void large(int k) { char e[300]; Vdb *d = open_db(0); while (d && !sh->stop) { if (add(d, "b", 4000000, e)) bad(k, "a large commit", e); else sh->n[k]++; } vdb_close(d, e, sizeof e); }

static void whole(uint64_t least) {
    char e[300] = "", st[128] = ""; uint64_t cut;
    CHECK(!sh->why[0], "%s", sh->why);
    CHECK(!w5box_repair(db, 0, NULL, st, sizeof st, &cut, e, sizeof e) && !strcmp(st, "ok"), "verify: %s %s", st, e);
    Vdb *d = open_db(0); int64_t n = d ? vdb_rows(d, "a", e, sizeof e) : -1;
    CHECK(n == (int64_t)least, "%lld rows, not %llu", (long long)n, (unsigned long long)least);
    vdb_close(d, e, sizeof e);
}
static void beside(int wal) {                                        /* findings 5 and 6 */
    pid_t p[5]; fresh(wal, 1000);
    p[0] = child(adds, 0); p[1] = child(changes, 1); p[2] = child(look, 2); p[3] = child(look, 3); p[4] = child(opens, 4);
    run(p, 5); whole(1 + sh->n[0]);
    printf("    %llu commits, %llu changes, %llu looks, %llu tables read\n", (unsigned long long)sh->n[0], (unsigned long long)sh->n[1], (unsigned long long)(sh->n[2] + sh->n[3]), (unsigned long long)sh->n[4]);
}
static void part_beside_wal(void) { beside(1); }
static void part_beside_file(void) { beside(0); }
static void part_readers_all_the_time(void) {                        /* finding 1 */
    pid_t p[9]; fresh(1, 1000);
    for (int k = 1; k < 9; k++) p[k] = child(opens, k);
    p[0] = child(adds, 0);
    run(p, 9); whole(1 + sh->n[0]);
    CHECK(sh->n[0] > 20 && sh->worst_us[0] < 3000000, "the writer made %llu commits, the longest took %.0f ms", (unsigned long long)sh->n[0], (double)sh->worst_us[0] / 1e3);
    printf("    beside 8 readers: %llu commits, the longest %.1f ms\n", (unsigned long long)sh->n[0], (double)sh->worst_us[0] / 1e3);
}
static void plain_reads(int k) { char e[300]; while (!sh->stop) { W5Many *s = w5set_open(db, 2, e, sizeof e); if (s) sh->n[k]++; else bad(k, "open", e); w5set_close(s); } }
static void plain_adds(int k) {
    char e[300]; int64_t v = 0; W5In c = {.name = (const uint8_t *)"v", .name_len = 1, .rows = 1, .kind = W5I_NUMBERS, .values = &v, .nk = 'i', .nw = 8};
    W5Write w; w5_write_defaults(&w);
    while (!sh->stop) { double t = now(); uint64_t g; if (w5_append(db, &c, 1, &w, &g, e, sizeof e)) bad(k, "append", e); else sh->n[k]++; timed(k, t); }
}
static void part_plain_file(void) {                                  /* finding 1 for a file of one table: it still has a lock for readers */
    char e[300]; int64_t v = 0; W5In c = {.name = (const uint8_t *)"v", .name_len = 1, .rows = 1, .kind = W5I_NUMBERS, .values = &v, .nk = 'i', .nw = 8};
    W5Write w; w5_write_defaults(&w);
    memset((void *)sh, 0, sizeof *sh); snprintf(db, sizeof db, "%s/plain.vcol", dir);
    CHECK(!w5_write(db, &c, 1, &w, e, sizeof e), "write: %s", e);
    pid_t p[10]; for (int k = 2; k < 10; k++) p[k] = child(plain_reads, k);
    p[0] = child(plain_adds, 0); p[1] = child(plain_adds, 1);
    run(p, 10);
    CHECK(!sh->why[0], "%s", sh->why);
    W5Many *s = w5set_open(db, 2, e, sizeof e);
    CHECK(s && w5set_rows(s) == 1 + sh->n[0] + sh->n[1], "rows are missing: %s", s ? "" : e);
    w5set_close(s);
    CHECK(sh->worst_us[0] < 3000000 && sh->worst_us[1] < 3000000 && sh->n[0] > 5 && sh->n[1] > 5, "%llu and %llu appends, the longest %.0f and %.0f ms", (unsigned long long)sh->n[0], (unsigned long long)sh->n[1], (double)sh->worst_us[0] / 1e3, (double)sh->worst_us[1] / 1e3);
    printf("    beside 8 readers: %llu and %llu appends, the longest %.1f and %.1f ms\n", (unsigned long long)sh->n[0], (unsigned long long)sh->n[1], (double)sh->worst_us[0] / 1e3, (double)sh->worst_us[1] / 1e3);
}
static void part_large_commit(void) {                                /* finding 2 */
    pid_t p[3]; fresh(0, 1000);
    p[0] = child(large, 0); p[1] = child(look, 1); p[2] = child(opens, 2);
    run(p, 3); whole(1);
    CHECK(sh->worst_us[1] < 300000 && sh->worst_us[2] < 300000, "a reader waited %.0f and %.0f ms", (double)sh->worst_us[1] / 1e3, (double)sh->worst_us[2] / 1e3);
    printf("    beside %llu commits of 4 million rows: a look took %.1f ms at most, opening a table %.1f ms\n", (unsigned long long)sh->n[0], (double)sh->worst_us[1] / 1e3, (double)sh->worst_us[2] / 1e3);
}
static void part_stopped_writer(void) {                              /* finding 3: SIGSTOP at any moment of a commit. Readers go on, a writer is told, and nothing is lost afterwards */
    char e[300]; fresh(1, 1000);
    pid_t p = child(adds, 0);
    sh->go = 1;
    double end = now() + seconds, most = 0; int turns = 0, held = 0;
    Vdb *d = open_db(50);
    while (now() < end) {
        usleep(3000 + (useconds_t)(turns * 137 % 5000)); kill(p, SIGSTOP); usleep(2000);
        double t = now(); char *a = vdb_address(db, "main", "a");
        W5Many *s = w5set_open(a, 2, e, sizeof e);
        CHECK(s, "open beside a stopped writer: %s", e);
        w5set_close(s); free(a);
        CHECK(vdb_rows(d, "a", e, sizeof e) > 0, "rows beside a stopped writer: %s", e);
        if (now() - t > most) most = now() - t;
        int rc = add(d, "b", 1, e);
        if (rc == VU_E_BUSY) held++; else CHECK(!rc, "a writer beside a stopped one: %d %s", rc, e);
        kill(p, SIGCONT); turns++;
        if (failed > 5) break;
    }
    sh->stop = 1; int st; waitpid(p, &st, 0); vdb_close(d, e, sizeof e);
    whole(1 + sh->n[0]);
    CHECK(most < 0.5, "a reader waited %.0f ms", most * 1e3);
    printf("    stopped %d times, %d times in the middle of a commit; a reader took %.1f ms at most\n", turns, held, most * 1e3);
}
static void part_killed_writer(void) {
    fresh(1, 1000); uint64_t sure = 1; int kills = 0;
    double end = now() + seconds;
    sh->go = 1;
    while (now() < end) {
        pid_t p = child(adds, 0); usleep(2000 + (useconds_t)(kills * 733 % 9000)); kill(p, SIGKILL); int st; waitpid(p, &st, 0); kills++;
        char e[300]; Vdb *d = open_db(0); int64_t n = d ? vdb_rows(d, "a", e, sizeof e) : -1;
        CHECK(n >= (int64_t)(sure + sh->n[0]) && n <= (int64_t)(sure + sh->n[0] + 1), "%lld rows after a kill, %llu commits were made", (long long)n, (unsigned long long)(sure + sh->n[0]));
        sure = (uint64_t)n; sh->n[0] = 0;
        vdb_close(d, e, sizeof e);
        if (failed > 5) break;
    }
    whole(sure); printf("    killed %d times, %llu commits\n", kills, (unsigned long long)sure - 1);
}
static void part_turns(void) {                                       /* finding 11 */
    pid_t p[6]; fresh(1, 10); uint64_t all = 0, few = UINT64_MAX, most = 0, worst = 0;
    for (int k = 0; k < 6; k++) p[k] = child(adds, k);
    run(p, 6);
    for (int k = 0; k < 6; k++) { all += sh->n[k]; if (sh->n[k] < few) few = sh->n[k]; if (sh->n[k] > most) most = sh->n[k]; if (sh->worst_us[k] > worst) worst = sh->worst_us[k]; }
    whole(1 + all);
    CHECK(few * 10 > most && worst < 3000000, "between %llu and %llu commits, the longest wait %.0f ms", (unsigned long long)few, (unsigned long long)most, (double)worst / 1e3);
    printf("    6 writers: between %llu and %llu commits each, the longest %.1f ms\n", (unsigned long long)few, (unsigned long long)most, (double)worst / 1e3);
}
static void part_busy(void) {                                        /* findings 7, 13, 22 */
    char e[300]; fresh(1, 10);
    Vdb *a = open_db(0), *b = open_db(100); static volatile int stop;
    CHECK(!vdb_begin(a, 1, e, sizeof e), "begin: %s", e);
    CHECK(!vdb_begin(b, 0, e, sizeof e) && !add(b, "a", 1, e), "change: %s", e);
    int rc = vdb_commit(b, e, sizeof e);
    CHECK(rc == VU_E_BUSY, "commit behind another writer: %d %s", rc, e);
    CHECK(!add(a, "a", 1, e) && !vdb_commit(a, e, sizeof e), "commit: %s", e);
    CHECK(!(rc = vdb_commit(b, e, sizeof e)), "the same commit again: %d %s", rc, e);
    CHECK(vdb_rows(a, "a", e, sizeof e) == 3, "3 rows expected");
    CHECK(!vdb_begin(a, 1, e, sizeof e), "begin: %s", e);
    Vdb *c = open_db(20000); vdb_limits(c, 0, &stop); stop = 1;
    double t = now(); rc = add(c, "a", 1, e);
    CHECK(rc && now() - t < 1, "cancelled after %.0f ms: %d %s", (now() - t) * 1e3, rc, e);
    char lock[800]; snprintf(lock, sizeof lock, "%s.lock", db); unlink(lock);
    CHECK(!add(a, "a", 1, e), "change: %s", e);
    rc = vdb_commit(a, e, sizeof e);
    CHECK(rc == VU_E_CONFLICT, "commit after the lock file was removed: %d %s", rc, e);
    vdb_close(a, e, sizeof e); vdb_close(b, e, sizeof e); vdb_close(c, e, sizeof e); whole(3);
}
static void *commits(void *x) { char e[300]; Vdb *d = open_db(0); while (!sh->stop) { if (add(d, "a", 1, e)) bad(0, "commit", e); else __atomic_fetch_add(&sh->n[0], 1, __ATOMIC_RELAXED); } vdb_close(d, e, sizeof e); return x; }
static void part_fork(void) {                                        /* findings 18 and 20 */
    char e[300]; fresh(1, 10);
    Vdb *a = open_db(0), *b = open_db(50); int st;
    CHECK(!vdb_begin(a, 1, e, sizeof e) && !add(a, "a", 1, e), "begin: %s", e);
    pid_t p = fork();
    if (!p) { int rc = vdb_commit(a, e, sizeof e); vdb_close(a, e, sizeof e); _exit(rc ? 0 : 1); }
    waitpid(p, &st, 0);
    CHECK(WIFEXITED(st) && !WEXITSTATUS(st), "a child committed the transaction of its parent");
    CHECK(add(b, "a", 1, e) == VU_E_BUSY, "the child gave the lock of its parent away");
    CHECK(!vdb_commit(a, e, sizeof e), "commit: %s", e);
    vdb_close(a, e, sizeof e); vdb_close(b, e, sizeof e);
    pthread_t t[3]; for (int k = 0; k < 3; k++) pthread_create(&t[k], NULL, commits, NULL);
    double end = now() + seconds; int forks = 0;
    while (now() < end) {
        if (!(p = fork())) { alarm(20); Vdb *d = open_db(0); int rc = !d || add(d, "a", 1, e); if (!rc) __atomic_fetch_add(&sh->n[0], 1, __ATOMIC_RELAXED); vdb_close(d, e, sizeof e); _exit(rc != 0); }
        waitpid(p, &st, 0); forks++;
        CHECK(WIFEXITED(st) && !WEXITSTATUS(st), "a forked child %s", WIFSIGNALED(st) ? "waited for ever" : "could not commit");
        if (failed > 3) break;
    }
    sh->stop = 1; for (int k = 0; k < 3; k++) pthread_join(t[k], NULL);
    whole(2 + sh->n[0]); printf("    %d children of a program with 3 writing threads\n", forks);
}
static void part_cancel_join(void) {                                 /* finding 12 */
    char e[300]; fresh(0, 200000); Vdb *d = open_db(0); static volatile int stop; int pid = 0;
    vdb_limits(d, 0, (volatile int *)&sh->stop); (void)stop;
    if (!(pid = fork())) { usleep(200000); sh->stop = 1; _exit(0); }
    double t = now(); int rc = sql(d, "SELECT count(*) FROM b x, b y WHERE x.v + y.v < 0", e);
    CHECK(rc && now() - t < 2, "a join went on for %.1f s after it was cancelled", now() - t);
    int st; waitpid(pid, &st, 0); vdb_close(d, e, sizeof e);
}
static void part_wiped(void) {                                       /* what was deleted is not in the file any more, also when dead places lie side by side */
    char e[300]; fresh(0, 10); Vdb *d = open_db(0);
    CHECK(!sql(d, "CREATE TABLE s (id int, t text)", e), "%s", e);
    for (int k = 0; k < 40; k++) { char q[200]; snprintf(q, sizeof q, "INSERT INTO s VALUES (%d, 'geheim-%d-xyzzy-%d')", k, k, k * 7919); CHECK(!sql(d, q, e), "%s", e); }
    for (int k = 0; k < 40; k++) { char q[200]; snprintf(q, sizeof q, k & 1 ? "UPDATE s SET t = 'neu' WHERE id = %d" : "DELETE FROM s WHERE id = %d", k); CHECK(!sql(d, q, e), "%s", e); }
    CHECK(!sql(d, "INSERT INTO b VALUES (1)", e), "%s", e);
    vdb_close(d, e, sizeof e);
    FILE *f = fopen(db, "rb"); fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f); char *b = malloc((size_t)n); n = (long)fread(b, 1, (size_t)n, f); fclose(f);
    int seen = 0; for (long k = 0; k + 5 < n; k++) seen += !memcmp(b + k, "xyzzy", 5);
    CHECK(!seen, "%d deleted values are still in the file", seen); free(b); whole(1);
}
int main(int argc, char **argv) {
    static const struct { const char *name; void (*f)(void); } parts[] = {{"beside_wal", part_beside_wal}, {"beside_file", part_beside_file}, {"readers_all_the_time", part_readers_all_the_time}, {"plain_file", part_plain_file},
        {"large_commit", part_large_commit}, {"stopped_writer", part_stopped_writer}, {"killed_writer", part_killed_writer}, {"turns", part_turns}, {"busy", part_busy}, {"fork", part_fork}, {"cancel_join", part_cancel_join}, {"wiped", part_wiped}};
    const char *t = getenv("TMPDIR"); int all = 0, from = 1;
    if (argc > 1 && atof(argv[1]) > 0) { seconds = atof(argv[1]); from = 2; }
    snprintf(dir, sizeof dir, "%s/vcol_locks_%d", t && *t ? t : ".", (int)getpid());
    if (mkdir(dir, 0755)) { perror(dir); return 2; }
    sh = mmap(NULL, sizeof *sh, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    for (size_t k = 0; k < sizeof parts / sizeof *parts; k++) {
        int want = argc <= from; for (int q = from; q < argc; q++) want |= !strcmp(argv[q], parts[k].name);
        if (!want) continue;
        failed = 0; printf("  %s\n", parts[k].name); parts[k].f(); printf("  %s  %s\n", failed ? "FAIL" : "PASS", parts[k].name); fflush(stdout); all += failed != 0;
    }
    free(some);
    char cmd[700]; snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
    if (all) printf("the files are in %s\n", dir); else if (system(cmd)) perror(cmd);
    return all != 0;
}
