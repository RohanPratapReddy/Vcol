/* locks.c: many processes on one database file at the same time. locks [seconds for each part, default 3] [name of a part ...]
 *
 * Every part is something that once went wrong (.dmp/concurrency-audit.md): readers that kept a writer out, readers that saw a commit in the middle, went back in time or waited for a stopped
 * writer, writers that never had their turn, locks that a forked child inherited. Not for Windows: it needs fork */
#include "../backend/vcol.h"
#include "../backend/db/db.h"
#include "../backend/db/nosql/nosql.h"
#include "../backend/logging/logging.h"
#include "companion.h"
#include <signal.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

typedef struct { _Atomic int stop, go; volatile uint64_t n[16], bad[16], worst_us[16]; char why[300]; } Shared;
static Shared *sh;
static double seconds = 3;
static char dir[600], db[700];
static int failed;
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + 1e-9 * (double)t.tv_nsec; }
static void bad(int k, const char *f, const char *e) { sh->bad[k]++; if (!sh->why[0]) snprintf(sh->why, sizeof sh->why, "%.50s: %.240s", f, e); }
#define CHECK(x, ...) do { if (!(x)) { printf("    FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); failed++; } } while (0)

static Vdb *open_db(uint32_t wait) {
    char e[300]; Vdb *d = NULL; VdbOpt o = {.wait_ms = wait, .create = 1};
    if (vdb_open(db, &o, &d, e, sizeof e)) { fprintf(stderr, "open: %s\n", e); return NULL; }
    return d;
}
static int sql(Vdb *d, const char *t, char *e) { VdbResult *r = NULL; int rc = vdb_exec(d, t, NULL, 0, NULL, &r, e, 300); vdb_result_free(r); return rc; }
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
static void empties(int k) {                                         /* a new WAL after every second commit: it is .wal.new for a moment, and then .wal */
    char e[300]; Vdb *d = open_db(0);
    if (!d) { bad(k, "open", "?"); return; }
    while (!sh->stop) {
        if (add(d, "a", 1, e)) bad(k, "a small commit", e); else sh->n[k]++;
        if (!(sh->n[k] % 2) && vdb_checkpoint(d, e, sizeof e)) bad(k, "checkpoint", e);
    }
    vdb_close(d, e, sizeof e);
}
static void part_new_wal(void) {
    pid_t p[6]; fresh(1, 10);
    p[0] = child(empties, 0); for (int k = 1; k < 6; k++) p[k] = child(opens, k);
    run(p, 6); whole(1 + sh->n[0]);
    printf("    %llu commits beside %llu tables read\n", (unsigned long long)sh->n[0], (unsigned long long)(sh->n[1] + sh->n[2] + sh->n[3] + sh->n[4] + sh->n[5]));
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
static void part_stopped_look(void) {                                /* the same, stopped in the one instant in which a writer looks whether somebody reads: it holds that lock alone */
    char e[300], name[720]; fresh(1, 1000);
    for (int k = 0; k < 2; k++) {
        snprintf(name, sizeof name, "%s%s", db, k ? ".readers.next" : ".readers");
        int fd = open(name, O_RDWR | O_CREAT, 0644);
        CHECK(fd >= 0 && !flock(fd, LOCK_EX), "%s", name);
        double most = 0; Vdb *d = open_db(1000);
        for (int q = 0; q < 10; q++) {
            double t = now(); char *a = vdb_address(db, "main", "a");
            W5Many *s = w5set_open(a, 2, e, sizeof e);
            CHECK(s, "open beside a stopped look: %s", e);
            CHECK(vdb_rows(d, "a", e, sizeof e) > 0, "rows beside a stopped look: %s", e);
            if (s && q == 5) {                                       /* what this reader reads, whichever file it holds, is not wiped by the writers that come later */
                flock(fd, LOCK_UN); CHECK(!vdb_drop(d, "a", e, sizeof e) && !vdb_wal(d, 0, e, sizeof e), "drop: %s", e);
                W5Val v; CHECK(!w5set_values(s, 0, 0, w5set_rows(s), &v, e, sizeof e), "a dropped table that is being read: %s", e); w5v_free(&v);
                w5set_close(s); free(a);
                break;
            }
            w5set_close(s); free(a);
            if (now() - t > most) most = now() - t;
        }
        CHECK(most < 0.5, "a reader waited %.0f ms", most * 1e3);
        printf("    %s held: a reader took %.1f ms at most\n", k ? ".readers.next" : ".readers", most * 1e3);
        flock(fd, LOCK_UN); close(fd); vdb_close(d, e, sizeof e);
        fresh(1, 1000);
    }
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
static void part_tail(void) {                                        /* a writer killed in its first commit after a clean close: opening and closing the database cuts off what it left */
    fresh(1, 10); int tails = 0;
    for (int k = 0; k < 20 && !failed; k++) {
        struct stat was, is; stat(db, &was); pid_t p = child(large, 0); sh->go = 1;
        for (double end = now() + 5; now() < end && !stat(db, &is) && is.st_size == was.st_size;) {}      /* until it writes */
        kill(p, SIGKILL); int st; waitpid(p, &st, 0);
        char e[300] = "", now_[128] = ""; uint64_t cut;
        CHECK(!w5box_repair(db, 0, NULL, now_, sizeof now_, &cut, e, sizeof e), "%s", e); tails += !strcmp(now_, "repairable");
        Vdb *d = open_db(0); CHECK(d && vdb_rows(d, "a", e, sizeof e) == 1, "%s", e); vdb_close(d, e, sizeof e);
        CHECK(!w5box_repair(db, 0, NULL, now_, sizeof now_, &cut, e, sizeof e) && !strcmp(now_, "ok"), "after a close: %s %s", now_, e);
    }
    printf("    killed 20 times, something was left behind %d times\n", tails); CHECK(tails > 5, "the test missed its moment");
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
/* first come, first served: writers that come one after another while the lock is held get it in that order. Two of them are killed while they wait: they are passed over, and nobody waits for them */
static void part_line(void) {
#ifndef F_OFD_SETLK
    printf("    not here: this system has no locks on bytes that belong to an open file\n"); return;
#endif
    enum { MEN = 12 }; char p[700], next[720], e[300]; snprintf(p, sizeof p, "%s/line.vcol", dir); snprintf(next, sizeof next, "%s.lock.next", p);
    for (int round = 0; round < 6; round++) {
        W5Write w; w5_write_defaults(&w); w.level = 1; w.threads = 1; int64_t x = -1; W5In in = {.name = (const uint8_t *)"x", .name_len = 1, .rows = 1, .values = &x, .kind = W5I_NUMBERS, .nk = 'i', .nw = 8};
        unlink(p); CHECK(!w5_write(p, &in, 1, &w, e, sizeof e), "%s", e);
        char own[720]; snprintf(own, sizeof own, "%s.lock", p); const int l = open(own, O_RDWR | O_CREAT | O_CLOEXEC, 0644); CHECK(l >= 0 && !flock(l, LOCK_EX | LOCK_NB), "the writers' lock");
        pid_t man[MEN];
        for (int k = 0; k < MEN; k++) {
            if (!(man[k] = fork())) { x = k; const int rc = w5_append(p, &in, 1, &w, NULL, e, sizeof e); if (rc) fprintf(stderr, "writer %d: %s\n", k, e); _exit(rc != 0); }
            for (int t = 0; t < 300; t++) { uint64_t no = 0; int fd = open(next, O_RDONLY); if (fd >= 0) { if (pread(fd, &no, 8, 0) != 8) no = 0; close(fd); } if (no == (uint64_t)k + 1) break; usleep(1000); }      /* it stands in line */
        }
        const int dead[2] = {round % MEN, 7}; int st;
        for (int k = 0; k < 2; k++) if (!k || dead[0] != dead[1]) { kill(man[dead[k]], SIGKILL); waitpid(man[dead[k]], &st, 0); }
        const double t = now(); flock(l, LOCK_UN); close(l);
        for (int k = 0; k < MEN; k++) if (k != dead[0] && k != dead[1]) { waitpid(man[k], &st, 0); CHECK(st == 0, "writer %d", k); }
        const double took = now() - t;
        W5Many *s = w5set_open(p, 1, e, sizeof e); W5Val v; const uint64_t want = MEN + 1 - (dead[0] == dead[1] ? 1 : 2);
        CHECK(s && w5set_rows(s) == want, "%llu rows, not %llu", (unsigned long long)(s ? w5set_rows(s) : 0), (unsigned long long)want);
        if (s && !w5set_values(s, 0, 0, w5set_rows(s), &v, e, sizeof e)) {
            int wrong = 0; for (uint64_t k = 1; k < v.rows; k++) wrong += ((int64_t *)(void *)v.data)[k] <= ((int64_t *)(void *)v.data)[k - 1];
            CHECK(!wrong, "round %d: %d writers were served before their turn", round, wrong); w5v_free(&v);
        }
        w5set_close(s);
        CHECK(took < 3, "%.1f s for %d writers", took, MEN); CHECK(access(next, F_OK), "the line was left behind");
    }
    unlink(p);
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
static void small(int k) {                                           /* own numbers; every fifth is changed at once, every seventh goes again */
    char e[300], q[200]; Vdb *d = open_db(60000);
    if (!d) { bad(k, "open", "?"); return; }
    for (int z = 0; z < 250; z++) {
        int id = k * 1000 + z;
        for (int what = 0; what < 3; what++) {
            if ((what == 1 && z % 5) || (what == 2 && z % 7)) continue;
            snprintf(q, sizeof q, !what ? "INSERT INTO s VALUES (%d, 'new')" : what == 1 ? "UPDATE s SET x = 'changed' WHERE id = %d" : "DELETE FROM s WHERE id = %d", id);
            if (sql(d, q, e)) bad(k, q, e);
        }
    }
    vdb_close(d, e, sizeof e);
}
static void part_small_inserts(void) {                               /* one row at a time does not get slower, and nothing is lost when the pieces are put together */
    for (int wal = 0; wal < 2; wal++) {
        char e[300], q[200]; double first = 0, last = 0;
        fresh(wal, 10); Vdb *d = open_db(0);
        CHECK(d && !sql(d, "CREATE TABLE s (id int primary key, x text)", e), "%s", e); if (!d) return;
        for (int k = 0; k < 600; k++) { snprintf(q, sizeof q, "INSERT INTO s VALUES (%d, 'row')", 900000 + k); double t = now(); CHECK(!sql(d, q, e), "%s", e); t = now() - t; if (k < 100) first += t; if (k >= 500) last += t; if (failed) return; }
        printf("    %s: %.2f ms for the first ones, %.2f ms after 500\n", wal ? "with a WAL" : "without", first * 10, last * 10);
        CHECK(last < 8 * first + 0.2, "inserts become slower: %.2f and %.2f ms", first * 10, last * 10);
        CHECK(sql(d, "INSERT INTO s VALUES (900001, 'again')", e), "a second row with one key");
        char *a = vdb_address(db, "main", "s"); W5Many *m = w5set_open(a, 2, e, sizeof e); W5ColInfo in;
        CHECK(m && !w5set_col_info(m, 0, &in) && in.nsegments < 200 && w5set_rows(m) == 600, "%u segments, %s", m ? in.nsegments : 0, e); w5set_close(m);
        CHECK(!vdb_begin(d, 1, e, sizeof e) && !sql(d, "DELETE FROM s WHERE id < 900300", e), "%s", e);
        for (int k = 0; k < 150; k++) { snprintf(q, sizeof q, "INSERT INTO s VALUES (%d, 'back')", 800000 + k); CHECK(!sql(d, q, e), "%s", e); }
        CHECK(!vdb_rollback(d, NULL, e, sizeof e) && vdb_rows(d, "s", e, sizeof e) == 600, "a transaction that was taken back: %s", e);
        pid_t p[4]; double s = seconds; seconds = 0; for (int k = 0; k < 4; k++) p[k] = child(small, k); run(p, 4); seconds = s;
        for (int k = 0; k < 4; k++) CHECK(!sh->bad[k], "%s", sh->why);
        int64_t n = vdb_rows(d, "s", e, sizeof e), want = 600 + 4 * (250 - 36);
        CHECK(n == want, "%lld rows, not %lld", (long long)n, (long long)want);
        VdbResult *r = NULL; CHECK(!vdb_query(d, "SELECT id FROM s WHERE x = 'changed'", NULL, 0, &r, e, sizeof e) && vdb_result_rows(r) == 4 * (50 - 8), "%lld rows were changed: %s", (long long)(r ? vdb_result_rows(r) : 0), e); vdb_result_free(r);
        r = NULL; CHECK(!vdb_query(d, "SELECT DISTINCT id FROM s", NULL, 0, &r, e, sizeof e) && (int64_t)vdb_result_rows(r) == want, "ids: %s", e); vdb_result_free(r);
        vdb_close(d, e, sizeof e); free(a);
        char st[100]; uint64_t cut; CHECK(!w5box_repair(db, 0, NULL, st, sizeof st, &cut, e, sizeof e) && !strcmp(st, "ok"), "verify: %s", e);
    }
}
static char *said(Vdb *d, const char *q, char *e) {                  /* the first row as text */
    VdbResult *r = NULL; char *o = calloc(1, 1000); size_t n = 0;
    if (vdb_query(d, q, NULL, 0, &r, e, 300)) { vdb_result_free(r); free(o); return NULL; }
    for (uint32_t k = 0; k < vdb_result_cols(r); k++) { const VdbCell *c = vdb_result_cell(r, 0, k); n += (size_t)snprintf(o + n, 1000 - n, "%d:%lld:%.17g:%.*s ", c->type, (long long)c->i, c->f, c->p ? (int)c->n : 0, c->p ? (const char *)c->p : ""); }
    vdb_result_free(r); return o;
}
static void part_lookups(void) {                                     /* a condition that is looked up finds what the same condition finds in every row */
    enum { N = 20000 };
    char e[300], a[500], b[500]; static int64_t id[N], v[N]; static uint64_t u[N]; static uint8_t ok[N]; static char text[N * 8]; static uint64_t ends[N];
    fresh(0, 10); Vdb *d = open_db(0); if (!d) { failed++; return; }
    uint64_t x = 88172645463325252ull, at = 0;
    for (int k = 0; k < N; k++) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; id[k] = k; v[k] = (int64_t)(x % 400) - 200; ok[k] = x % 11 != 0; u[k] = k % 97 ? x >> 50 : UINT64_MAX - 3; at += (uint64_t)sprintf(text + at, "t%d", (int)(x >> 20) % 300); ends[k] = at; }
    W5In c[4] = {{.name = (const uint8_t *)"id", .name_len = 2, .rows = N, .kind = W5I_NUMBERS, .values = id, .nk = 'i', .nw = 8}, {.name = (const uint8_t *)"v", .name_len = 1, .rows = N, .kind = W5I_NUMBERS, .values = v, .nk = 'i', .nw = 8, .valid = ok},
        {.name = (const uint8_t *)"u", .name_len = 1, .rows = N, .kind = W5I_NUMBERS, .values = u, .nk = 'u', .nw = 8}, {.name = (const uint8_t *)"t", .name_len = 1, .rows = N, .kind = W5I_TEXT, .bytes = (const uint8_t *)text, .ends = ends}};
    W5Op o = {.op = W5OP_APPEND, .in = c, .ncols = 4};
    CHECK(!vdb_create(d, &(VdbTable){.name = "l"}, e, sizeof e) && !vdb_change(d, "l", &o, 1, e, sizeof e), "%s", e);
    int64_t f = 0;                                                   /* numbers that are given out: also after somebody wrote a larger one himself */
    CHECK(!vdb_next_id(d, "l", "id", 5, &f, e, sizeof e) && f == N, "%lld %s", (long long)f, e);
    CHECK(!vdb_next_id(d, "l", "id", 1, &f, e, sizeof e) && f == N + 5, "%lld %s", (long long)f, e);
    CHECK(!sql(d, "INSERT INTO l VALUES (25000, 1, 1, 'x'), (24000, 1, 1, 'x')", e) && !vdb_next_id(d, "l", "id", 1, &f, e, sizeof e) && f == 25001, "%lld %s", (long long)f, e);
    CHECK(!vdb_next_id(d, "l", "v", 1, &f, e, sizeof e) && f == 200 && !vdb_next_id(d, "l", "v", 1, &f, e, sizeof e) && f == 201, "%lld %s", (long long)f, e);
    CHECK(vdb_next_id(d, "l", "u", 1, &f, e, sizeof e) == VU_E_LIMIT, "a number above the largest: %s", e);
    static const char *const op[] = {"=", "<", "<=", ">", ">="};
    for (int state = 0; state < 3; state++) {                         /* as it was written, with changes over it, inside a transaction */
        if (state == 1) CHECK(!sql(d, "UPDATE l SET v = 7, t = 't5' WHERE id % 1000 = 3", e) && !sql(d, "DELETE FROM l WHERE id % 1000 = 5", e), "%s", e);
        if (state == 2) CHECK(!vdb_begin(d, 0, e, sizeof e) && !sql(d, "INSERT INTO l VALUES (30000, 7, 5, 't5'), (30001, -7, 6, NULL)", e) && !sql(d, "UPDATE l SET v = NULL WHERE id = 77", e), "%s", e);
        for (int k = 0; k < 120 && !failed; k++) {
            x ^= x << 13; x ^= x >> 7; x ^= x << 17;
            const char *p = op[x % 5], *q = op[(x >> 8) % 5]; long long n = (long long)((x >> 16) % 440) - 220, m = (long long)((x >> 30) % 21000), w = (long long)((x >> 40) % 17000);
            static const char *const all = "SELECT count(*), sum(id), min(id), max(id) FROM l WHERE ";
            switch (k % 6) {
            case 0: snprintf(a, sizeof a, "%sv %s %lld", all, p, n); snprintf(b, sizeof b, "%sv + 0 %s %lld", all, p, n); break;
            case 1: snprintf(a, sizeof a, "%s%lld %s id AND v %s %lld", all, m, p, q, n); snprintf(b, sizeof b, "%s%lld %s id + 0 AND v + 0 %s %lld", all, m, p, q, n); break;
            case 2: snprintf(a, sizeof a, "%st = 't%lld'", all, m % 310); snprintf(b, sizeof b, "%st || '' = 't%lld'", all, m % 310); break;
            case 3: snprintf(a, sizeof a, "%su %s %lld", all, k % 4 ? "=" : p, w - 100); snprintf(b, sizeof b, "%su + 0.0 %s %lld", all, k % 4 ? "=" : p, w - 100); break;
            case 4: snprintf(a, sizeof a, "%sid BETWEEN %lld AND %lld AND t = 't%lld'", all, m, m + w, m % 300); snprintf(b, sizeof b, "%sid + 0 BETWEEN %lld AND %lld AND t || '' = 't%lld'", all, m, m + w, m % 300); break;
            default: snprintf(a, sizeof a, "SELECT count(*), sum(a.id) FROM l a LEFT JOIN l b ON a.id = b.v AND b.id %s %lld WHERE a.id = %lld", p, m, m % 200); snprintf(b, sizeof b, "SELECT count(*), sum(a.id) FROM l a LEFT JOIN l b ON a.id = b.v AND b.id + 0 %s %lld WHERE a.id + 0 = %lld", p, m, m % 200);
            }
            char *f = said(d, a, e), *g = f ? said(d, b, e) : NULL;
            CHECK(f && g && !strcmp(f, g), "%s\n      %s\n      %s\n      %s", a, f ? f : e, g ? g : e, b);
            free(f); free(g);
        }
    }
    vdb_close(d, e, sizeof e);
}
static void part_writer(void) {                                      /* the stream writer appends to a table of a database, with and without a WAL */
    for (int k = 0; k < 2; k++) {
        char e[300] = ""; fresh(k, 10); Vdb *d = open_db(0); if (!d) { failed++; return; }
        char *a = vdb_address(db, "main", "a"); VuWriter *w = NULL; VuWriteOpt o = {.mode = VU_APPEND}; int64_t v[100] = {0};
        CHECK(!vu_writer_open(a, &o, &w, e, sizeof e), "writer: %s", e);
        for (int q = 0; w && q < 50; q++) {
            W5In c = {.name = (const uint8_t *)"v", .name_len = 1, .rows = 100, .kind = W5I_NUMBERS, .values = v, .nk = 'i', .nw = 8}; VuBatch b = {.in = &c, .n = 1, .rows = 100};
            CHECK(!vu_writer_push(w, &b, e, sizeof e), "push: %s", e);
        }
        if (w) CHECK(!vu_writer_finish(w, NULL, e, sizeof e), "finish: %s", e);
        int64_t n = vdb_rows(d, "a", e, sizeof e); CHECK(n == 5001, "%lld rows %s", (long long)n, e);
        CHECK(!add(d, "a", 1, e) && vdb_rows(d, "a", e, sizeof e) == 5002, "an insert after it: %s", e);
        free(a); vdb_close(d, e, sizeof e);
    }
}
static void *makes(void *arg) {                                      /* new databases, one after the other */
    long me = (long)arg; char p[800], e[300] = ""; int64_t v[20] = {0};
    W5In c = {.name = (const uint8_t *)"v", .name_len = 1, .rows = 20, .kind = W5I_NUMBERS, .values = v, .nk = 'i', .nw = 8};
    for (int k = 0; k < 60; k++) {
        Vdb *d = NULL; snprintf(p, sizeof p, "%s.t%ld-%d", db, me, k);
        int rc = vdb_open(p, &(VdbOpt){.create = 1}, &d, e, sizeof e);
        if (!rc) rc = vdb_create(d, &(VdbTable){.name = "a", .cols = &c, .ncols = 1}, e, sizeof e);
        if (d) { int64_t n = vdb_rows(d, "a", e, sizeof e); if (!rc && n != 20) { rc = -1; snprintf(e, sizeof e, "%lld rows, not 20", (long long)n); } vdb_close(d, e, sizeof e); }
        if (rc) { bad((int)me, "a new database", e); return NULL; }
    }
    return NULL;
}
static void part_create(void) {                                      /* threads that make databases do not close the files of each other, nor handle 0 of the program */
    fresh(0, 10);
    int was = dup(0), null = open("/dev/null", O_RDONLY); dup2(null, 0); close(null);      /* handle 0 is there, whatever this was started with */
    char e[300]; Vdb *d = NULL; char p[800]; snprintf(p, sizeof p, "%s.one", db);
    CHECK(!vdb_open(p, &(VdbOpt){.create = 1}, &d, e, sizeof e), "%s", e); vdb_close(d, e, sizeof e);
    CHECK(fcntl(0, F_GETFD) != -1, "making a database closed handle 0");
    close(0);                                                        /* and now files of the library get that number */
    pthread_t t[6]; for (long k = 0; k < 6; k++) pthread_create(&t[k], NULL, makes, (void *)k);
    for (int k = 0; k < 6; k++) pthread_join(t[k], NULL);
    CHECK(!sh->why[0], "%s", sh->why);
    if (was >= 0) { dup2(was, 0); close(was); }
}
static void part_moved(void) {                                       /* a database that is moved keeps the commits that are only in its WAL, and its notes */
    for (int k = 0; k < 4; k++) {
        char e[300], to[800]; int stale; WJBuf o = {0};
        fresh(k & 1, 10); Vdb *d = open_db(0);
        CHECK(d && !add(d, "a", 5, e) && !add(d, "a", 5, e) && !vdb_note_set(d, "a", "{\"views\":[1]}", e, sizeof e), "%s", e);
        snprintf(to, sizeof to, "%s.moved", db);
        char was[820], is[820]; snprintf(was, sizeof was, "%.*s.qvcol", (int)strlen(db) - 5, db); snprintf(is, sizeof is, "%s.qvcol", to); { FILE *f = fopen(was, "wb"); fputs("programs", f); fclose(f); }
        if (k & 2) { FILE *f = fopen(to, "w"); fputs("old", f); fclose(f); }
        CHECK(!vu_move(db, to, k & 2 ? VU_REPLACE : VU_CREATE, e, sizeof e), "move: %s", e);
        vdb_close(d, e, sizeof e); d = NULL;
        { size_t n = 0, m = 0; uint8_t *a = co_slurp(was, &m), *b = co_slurp(is, &n); CHECK(!a && b && n == 8 && !memcmp(b, "programs", 8), "the programs did not come along"); free(a); free(b); } co_gone(is);
        CHECK(access(db, F_OK) && !vdb_open(to, NULL, &d, e, sizeof e) && vdb_rows(d, "a", e, sizeof e) == 11 && vdb_note_get(d, "a", &o, &stale, e, sizeof e) == 1, "after the move: %s", e);
        CHECK(d && !add(d, "a", 1, e) && vdb_rows(d, "a", e, sizeof e) == 12, "write after the move: %s", e);
        free(o.p); vdb_close(d, e, sizeof e);
    }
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
static int left(const char *what) {                                  /* how often these bytes are in the file or in its WAL */
    int seen = 0; size_t w = strlen(what);
    for (int z = 0; z < 2; z++) {
        char p[800]; snprintf(p, sizeof p, "%s%s", db, z ? ".wal" : "");
        FILE *f = fopen(p, "rb"); if (!f) continue;
        fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f); char *b = malloc((size_t)n + 1); n = (long)fread(b, 1, (size_t)n, f); fclose(f);
        for (long k = 0; k + (long)w <= n; k++) seen += !memcmp(b + k, what, w);
        free(b);
    }
    return seen;
}
static Vdb *open_idle(uint32_t idle, int purge) { char e[300]; Vdb *d = NULL; if (vdb_open(db, &(VdbOpt){.create = 1, .idle_ms = idle, .purge_now = purge}, &d, e, sizeof e)) { printf("    open: %s\n", e); return NULL; } return d; }
/* a plain file is opened while others change it: nobody waits, each state is whole, and a writer that is killed in the middle leaves the state before it */
static int64_t *many; enum { MANY = 10000000 };                      /* about 80 MB: above the size that is written again for every change */
static W5In ints(int64_t *v, uint64_t n) { return (W5In){.name = (const uint8_t *)"v", .name_len = 1, .rows = n, .kind = W5I_NUMBERS, .values = v, .nk = 'i', .nw = 8}; }
static void norm_opens(int k) {                                      /* rows: always a number of whole changes */
    char e[300]; W5Val v;
    while (!sh->stop) {
        const double t = now(); W5Many *s = w5set_open(db, 2, e, sizeof e); timed(k, t);
        if (!s) { bad(k, "open", e); continue; }
        const uint64_t n = w5set_rows(s);
        if (n != MANY && (n - MANY) % 1000000) bad(k, "half a change", "seen");
        if (w5set_values(s, 0, n - 3, 3, &v, e, sizeof e)) bad(k, "read", e); else w5v_free(&v);
        w5set_close(s); sh->n[k]++;
    }
}
static void part_plain_norm(void) {
    char e[300]; W5Write w; w5_write_defaults(&w); w.level = 1;
    memset((void *)sh, 0, sizeof *sh); snprintf(db, sizeof db, "%s/norm.vcol", dir);
    many = malloc(MANY * 8ull); uint64_t x = 88172645463325252ull; for (int k = 0; k < MANY; k++) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; many[k] = (int64_t)x; }
    const int64_t old = many[17]; W5In all = ints(many, MANY), more = ints(many, 1000000); int64_t nine = 9; W5In one = ints(&nine, 1);
    CHECK(!w5_write(db, &all, 1, &w, e, sizeof e), "%s", e);
    W5Many *kept = w5set_open(db, 2, e, sizeof e); CHECK(kept, "%s", e);
    pid_t p[3]; for (int k = 0; k < 3; k++) p[k] = child(norm_opens, k);
    sh->go = 1; usleep(100000);
    double t = now(); CHECK(!w5_update(db, 17, &one, 1, &w, e, sizeof e), "%s", e); const double update = now() - t;
    for (int k = 0; k < 3; k++) CHECK(!w5_append(db, &more, 1, &w, NULL, e, sizeof e), "%s", e);
    t = now(); CHECK(!w5_compact(db, &w, e, sizeof e), "%s", e); const double fold = now() - t;
    int cut = 0;
    for (int k = 0; k < 16; k++) {                                   /* killed at any moment of an append */
        struct stat a, b; stat(db, &a); const off_t was = a.st_size;
        fflush(NULL); const pid_t c = fork();
        if (!c) { for (;;) if (w5_append(db, &more, 1, &w, NULL, e, sizeof e)) _exit(1); }
        if (k % 2) usleep((useconds_t)(3000 + 4100 * k));
        else { t = now(); do stat(db, &a); while (a.st_size <= was && now() - t < 20); usleep((useconds_t)(150 * k)); }      /* it has begun to write: how long that takes depends on the machine */
        kill(c, SIGKILL); int st; waitpid(c, &st, 0);
        stat(db, &a);
        W5Many *s = w5set_open(db, 2, e, sizeof e); const uint64_t n = s ? w5set_rows(s) : 0; w5set_close(s);
        CHECK(n >= MANY && (n - MANY) % 1000000 == 0, "after a kill: %llu rows: %s", (unsigned long long)n, e);
        W5Lock l; CHECK(!w5box_lock(db, &l, e, sizeof e), "%s", e); w5box_unlock(&l);      /* the next writer cuts off what is not finished */
        stat(db, &b); cut += b.st_size < a.st_size;
        CHECK(w5box_is(db) != 1 || !w5box_verify_chain(db, NULL, NULL, NULL, e, sizeof e), "%s", e);      /* after the fold it is one image without a list */
        s = w5set_open(db, 2, e, sizeof e); CHECK(s && w5set_rows(s) == n, "the next writer lost or found rows"); w5set_close(s);
    }
    sh->stop = 1; for (int k = 0; k < 3; k++) { int st; waitpid(p[k], &st, 0); }
    CHECK(!sh->why[0], "%s", sh->why);
    W5Val v; CHECK(kept && !w5set_values(kept, 0, 17, 1, &v, e, sizeof e) && *(int64_t *)(void *)v.data == old, "the handle from before the changes must still read its own state"); w5v_free(&v); w5set_close(kept);
    double worst = 0; for (int k = 0; k < 3; k++) if ((double)sh->worst_us[k] / 1e3 > worst) worst = (double)sh->worst_us[k] / 1e3;
    CHECK(cut > 0, "only %d of 16 kills came in the middle", cut);
    CHECK(worst < 100, "opening waited %.0f ms", worst);
    printf("    update of one row in 80 MB %.1f ms, fold %.0f ms; %llu times opened beside it, the longest %.1f ms; %d of 16 kills in the middle\n", update * 1e3, fold * 1e3, (unsigned long long)(sh->n[0] + sh->n[1] + sh->n[2]), worst, cut);
    free(many); unlink(db);
}
static long bytes_left(const void *what, size_t w) { FILE *f = fopen(db, "rb"); if (!f) return -1; fseek(f, 0, SEEK_END); long n = ftell(f), seen = 0; rewind(f); char *b = malloc((size_t)n + 1); n = (long)fread(b, 1, (size_t)n, f); fclose(f); for (const char *q = b; (q = memmem(q, (size_t)(b + n - q), what, w)); q++) seen++; free(b); return seen; }
/* W5_PURGE_AUTO: hidden when the call returns, out of the bytes when the file was left alone for a while. NOW: at once. A copy never has them */
static int goes(const void *what) { for (int k = 0; k < 300; k++) { if (!bytes_left(what, 7)) return 1; usleep(100000); } return 0; }
static void part_purge_auto(void) {
    char e[300]; W5Write w; w5_write_defaults(&w); w.level = 1; w.threads = 4; snprintf(db, sizeof db, "%s/purge.vcol", dir);
    for (int big = 0; big < 2; big++) {
        const uint64_t n = big ? 9000000 : 100000; int64_t *a = malloc(n * 8), nine = 9; uint64_t x = 1234567890123ull; for (uint64_t k = 0; k < n; k++) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; a[k] = (int64_t)x; }
        W5In all = ints(a, n), one = ints(&nine, 1);
        CHECK(!w5_write(db, &all, 1, &w, e, sizeof e), "%s", e);
        const long was = bytes_left(&a[17], 7);
        CHECK(!w5_update(db, 17, &one, 1, &w, e, sizeof e), "%s", e);
        const long after = bytes_left(&a[17], 7); W5Val v; W5Many *s = w5set_open(db, 2, e, sizeof e);
        CHECK(s && !w5set_values(s, 0, 17, 1, &v, e, sizeof e) && *(int64_t *)(void *)v.data == 9, "the new value"); w5v_free(&v); w5set_close(s);
        CHECK(was == 1 && after == 1, "%s file: the old value was there %ld times, then %ld", big ? "large" : "small", was, after);
        CHECK(goes(&a[17]), "%s file: the old value is still there after 30 s", big ? "large" : "small");
        s = w5set_open(db, 2, e, sizeof e);
        CHECK(s && w5set_rows(s) == n && !w5set_values(s, 0, 17, 1, &v, e, sizeof e) && *(int64_t *)(void *)v.data == 9, "after the rewrite: %s", e); w5v_free(&v);
        CHECK(s && !w5set_values(s, 0, 18, 1, &v, e, sizeof e) && *(int64_t *)(void *)v.data == a[18], "after the rewrite, the next row: %s", e); w5v_free(&v); w5set_close(s);
        w.purge = W5_PURGE_NOW; CHECK(!w5_update(db, 18, &one, 1, &w, e, sizeof e) && !bytes_left(&a[18], 7), "purge now left it: %s", e); w.purge = W5_PURGE_AUTO;
        char orig[sizeof db], copy[sizeof db]; memcpy(orig, db, sizeof db); snprintf(copy, sizeof copy, "%s/copy.vcol", dir);
        CHECK(!w5_update(db, 19, &one, 1, &w, e, sizeof e) && !vu_copy(db, copy, VU_CREATE, e, sizeof e), "%s", e);
        memcpy(db, copy, sizeof db); CHECK(!bytes_left(&a[19], 7), "the copy has the old value"); unlink(db);
        memcpy(db, orig, sizeof db); CHECK(goes(&a[19]), "the old value is still there after the copy");
        free(a); unlink(db);
    }
}
/* one reader that stays keeps back what its own state names. What came after it and was replaced again goes, though it is still reading */
static void part_steps(void) {
#ifndef F_OFD_SETLK
    printf("    not here: this system has no locks on bytes that belong to an open file\n"); return;
#endif
    char e[300], q[200]; fresh(0, 10); Vdb *d = open_idle(0, 1);
    CHECK(!sql(d, "CREATE TABLE s (id int, t text)", e) && !sql(d, "INSERT INTO s VALUES (1, 'erste-aaaaaaaaqqq')", e), "%s", e);
    char at[800], *ad = vdb_address(db, "main", "s"); snprintf(at, sizeof at, "%s", ad); free(ad);
    W5Many *s = w5set_open(at, 2, e, sizeof e); CHECK(s, "%s", e);
    for (int k = 0; k < 30; k++) { snprintf(q, sizeof q, "UPDATE s SET t = 'spaeter-%c%c%c%c%c%czzz' WHERE id = 1", 'a' + k % 26, 'b' + k % 25, 'c' + k % 24, 'd' + k % 23, 'e' + k % 22, 'f' + k % 21); CHECK(!sql(d, q, e), "%s", e); }
    W5Val v; CHECK(s && !w5set_values(s, 1, 0, 1, &v, e, sizeof e) && v.ends && !memcmp(v.bytes, "erste-aaaaaaaaqqq", 17), "the reader lost its state: %s", e); w5v_free(&v);
    printf("    beside a reader: its own value %d times, values that came after it %d times\n", left("erste-aaaaaaaaqqq"), left("spaeter-"));
    CHECK(left("erste-aaaaaaaaqqq") == 1 && left("spaeter-") <= 2, "the reader keeps back more than its own state");
    w5set_close(s); vdb_close(d, e, sizeof e);
    d = open_db(0); CHECK(!sql(d, "DELETE FROM s", e) && !sql(d, "INSERT INTO b VALUES (1)", e), "%s", e); vdb_close(d, e, sizeof e);
    CHECK(!left("erste-") && !left("spaeter-"), "after the reader: %d and %d values left", left("erste-"), left("spaeter-"));
}
static void secrets(Vdb *d) {
    char e[300], q[200];
    CHECK(!sql(d, "CREATE TABLE s (id int, t text)", e), "%s", e);
    for (int k = 0; k < 20; k++) { snprintf(q, sizeof q, "INSERT INTO s VALUES (%d, 'geheim-%d-xyzzy-%d')", k, k, k * 7919); CHECK(!sql(d, q, e), "%s", e); }
}
static void hide(Vdb *d) { char e[300], q[200]; for (int k = 0; k < 20; k++) { snprintf(q, sizeof q, k & 1 ? "UPDATE s SET t = 'neu' WHERE id = %d" : "DELETE FROM s WHERE id = %d", k); CHECK(!sql(d, q, e), "%s", e); } }
static void part_old_values(void) {                                  /* UPDATE and DELETE leave old values until the file is idle or closed; readers never see them */
    char e[300];
    for (int wal = 0; wal < 2; wal++) {
        fresh(wal, 10); Vdb *d = open_idle(UINT32_MAX, 0); secrets(d); hide(d);      /* closing */
        CHECK(vdb_rows(d, "s", e, sizeof e) == 10, "rows: %s", e); CHECK(left("xyzzy"), "wal %d: the table was written again for every change", wal);
        CHECK(!vdb_close(d, e, sizeof e), "%s", e); CHECK(!left("xyzzy"), "wal %d: %d old values after closing", wal, left("xyzzy")); whole(1);
        fresh(wal, 10); d = open_idle(100, 0); secrets(d); hide(d);                  /* idle: the handle stays open */
        double t = now(); while (now() - t < 20 && left("xyzzy")) usleep(20000);
        CHECK(!left("xyzzy"), "wal %d: %d old values in an idle file", wal, left("xyzzy")); CHECK(vdb_rows(d, "s", e, sizeof e) == 10, "rows: %s", e);
        CHECK(!add(d, "a", 1, e), "a change after the idle time: %s", e); vdb_close(d, e, sizeof e); whole(2);
        fresh(wal, 10); d = open_idle(0, 1); secrets(d); hide(d);                    /* purge_now */
        CHECK(wal || !left("xyzzy"), "%d old values with purge_now", left("xyzzy")); vdb_close(d, e, sizeof e); CHECK(!left("xyzzy"), "purge_now, closed"); whole(1);
        fresh(wal, 10); fflush(stdout); pid_t p = fork();                            /* a writer that was killed: the next one who writes and closes does it */
        if (!p) { d = open_idle(UINT32_MAX, 0); secrets(d); hide(d); kill(getpid(), SIGKILL); }
        waitpid(p, NULL, 0); CHECK(left("xyzzy"), "nothing was left");
        d = open_db(0); CHECK(vdb_rows(d, "s", e, sizeof e) == 10, "after a kill: %s", e); CHECK(!add(d, "a", 1, e), "%s", e); vdb_close(d, e, sizeof e);
        CHECK(!left("xyzzy"), "wal %d: %d old values after a killed writer", wal, left("xyzzy")); whole(2);
    }
}
static void churn(int k) {                                           /* updates and deletes beside the thread that clears: every handle sees its own rows right */
    char e[300], q[200]; Vdb *d = open_idle(1, 0); int64_t x = 0;
    if (!d) { bad(k, "open", "?"); return; }
    while (!sh->stop) {
        double t = now(); x++;
        snprintf(q, sizeof q, "UPDATE s SET n = %lld WHERE id = %d", (long long)x, k);
        if (sql(d, q, e)) { bad(k, "update", e); continue; }
        timed(k, t); sh->n[k]++;
        snprintf(q, sizeof q, "SELECT n FROM s WHERE id = %d AND n = %lld", k, (long long)x);
        VdbResult *r = NULL;
        if (vdb_exec(d, q, NULL, 0, NULL, &r, e, sizeof e)) bad(k, "select", e); else if (vdb_result_rows(r) != 1) bad(k, "select", "the row does not have the value that was just written");
        vdb_result_free(r);
        if (!(x & 7)) usleep(15000);                                 /* long enough for the thread to begin */
        if (!(x & 63)) { if (vdb_close(d, e, sizeof e)) bad(k, "close", e); if (!(d = open_idle(1, 0))) { bad(k, "open", "?"); return; } }
    }
    if (vdb_close(d, e, sizeof e)) bad(k, "close", e);
}
static void *churns(void *k) { churn((int)(intptr_t)k); return NULL; }
static void part_clearing(void) {
    char e[300]; fresh(1, 10); Vdb *d = open_db(0); CHECK(!sql(d, "CREATE TABLE s (id int, n bigint)", e) && !sql(d, "INSERT INTO s VALUES (0,0),(1,0),(2,0),(3,0),(4,0)", e), "%s", e); vdb_close(d, e, sizeof e);
    pid_t p[2]; for (int k = 0; k < 2; k++) p[k] = child(churn, k);  /* processes, and threads of this one */
    pthread_t t[3]; for (long k = 0; k < 3; k++) pthread_create(&t[k], NULL, churns, (void *)(k + 2));
    run(p, 2); for (int k = 0; k < 3; k++) pthread_join(t[k], NULL);
    CHECK(!sh->why[0], "%s", sh->why);
    for (int k = 0; k < 5; k++) CHECK(sh->n[k] > 3, "writer %d had %llu turns", k, (unsigned long long)sh->n[k]);
    printf("    %llu %llu %llu %llu %llu updates\n", (unsigned long long)sh->n[0], (unsigned long long)sh->n[1], (unsigned long long)sh->n[2], (unsigned long long)sh->n[3], (unsigned long long)sh->n[4]); whole(1);
}
static void counts(int k) {                                          /* rows and lists while the file is replaced again and again: 50 rows, one more for a moment */
    char e[300]; Vdb *d = NULL;
    if (vdb_open(db, &(VdbOpt){.read_only = 1}, &d, e, sizeof e)) { bad(k, "open", e); return; }
    while (!sh->stop) {
        double t = now(); int64_t n = vdb_rows(d, "a", e, sizeof e); timed(k, t);
        if (n < 0) bad(k, "vdb_rows", e); else if (n != 50 && n != 51) { snprintf(e, sizeof e, "%lld rows", (long long)n); bad(k, "vdb_rows", e); }
        WJBuf o = {0}; if (vdb_tables(d, &o, e, sizeof e)) bad(k, "vdb_tables", e); free(o.p);
        o = (WJBuf){0}; if (vdb_db_list(d, &o, e, sizeof e)) bad(k, "vdb_db_list", e); free(o.p);
        sh->n[k]++;
    }
    vdb_close(d, e, sizeof e);
}
static void replaces(int k) {
    char e[300]; Vdb *d = open_idle(UINT32_MAX, 0);
    while (!sh->stop) {
        if (sql(d, "INSERT INTO a VALUES (-1)", e) || sql(d, "DELETE FROM a WHERE v = -1", e)) bad(k, "change", e);
        usleep(300);                                                 /* the DELETE waits now */
        if (vdb_vacuum(d, NULL, e, sizeof e)) bad(k, "vacuum", e);
        sh->n[k]++;
    }
    vdb_close(d, e, sizeof e);
}
static void part_counted(void) {
    for (int wal = 0; wal < 2; wal++) {
        char e[300]; fresh(wal, 10); Vdb *d = open_db(0); CHECK(!add(d, "a", 49, e), "%s", e); vdb_close(d, e, sizeof e);
        pid_t p[4] = {child(replaces, 0), child(counts, 1), child(counts, 2), child(counts, 3)}; run(p, 4);
        CHECK(!sh->why[0], "wal %d: %s", wal, sh->why); CHECK(sh->n[0] > 5 && sh->n[1] > 20, "it hardly ran");
        printf("    %llu times replaced beside %llu looks\n", (unsigned long long)sh->n[0], (unsigned long long)(sh->n[1] + sh->n[2] + sh->n[3])); whole(50);
    }
}
/* ---- everything at once in one program: threads that begin at the same moment, so that what the library makes on first use is made by several of them, and then go on beside each other.
   For ThreadSanitizer, Helgrind and DRD; without them it looks for wrong answers */
static pthread_mutex_t gate = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t opened = PTHREAD_COND_INITIALIZER; static int waiting, wanted_threads, over;
static void together(void) { pthread_mutex_lock(&gate); if (++waiting == wanted_threads) pthread_cond_broadcast(&opened); while (waiting < wanted_threads) pthread_cond_wait(&opened, &gate); pthread_mutex_unlock(&gate); }
static void wrong(const char *f, const char *e) { pthread_mutex_lock(&gate); bad(15, f, e); pthread_mutex_unlock(&gate); }
static int ended(void) { return __atomic_load_n(&over, __ATOMIC_RELAXED); }
static int red(VdbKeyConn *c, const char *a, const char *b, const char *v, const char *want) {
    const char *arg[3] = {a, b, v}; uint32_t n = v ? 3 : b ? 2 : 1; uint64_t len[3]; WJBuf r = {0}; char e[300] = "";
    for (uint32_t k = 0; k < n; k++) len[k] = strlen(arg[k]);
    int rc = vdb_key(c, n, arg, len, &r, e, sizeof e), ok = !rc && (!want || (r.n == strlen(want) && !memcmp(r.p, want, (size_t)r.n)));
    if (!ok) { snprintf(e + strlen(e), sizeof e - strlen(e), " %s %s: %.*s", a, b ? b : "", (int)(r.n < 100 ? r.n : 100), r.p ? (char *)r.p : ""); wrong("keys", e); }
    free(r.p); return ok;
}
static VdbKeys *shared_keys;
static void *all_keys(void *x) {                                    /* a store of its own, which hashes at once, and a session of the shared one */
    int me = (int)(intptr_t)x; char p[800], e[300], k[40], v[40], w[60]; snprintf(p, sizeof p, "%s.r%d", db, me); Vdb *d = NULL; VdbKeys *s = NULL;
    if (vdb_open(p, &(VdbOpt){.create = 1}, &d, e, sizeof e)) { wrong("open", e); together(); return NULL; }
    together();
    if (vdb_key_open(d, &(VdbKeyOpt){.sync = VDB_R_NO}, &s, e, sizeof e)) { wrong("vdb_key_open", e); vdb_close(d, e, sizeof e); return NULL; }
    VdbKeyConn *c = vdb_key_connect(s), *o; VdbKeys *all;
    while (!(all = __atomic_load_n(&shared_keys, __ATOMIC_ACQUIRE))) usleep(1000);
    o = vdb_key_connect(all);
    for (int n = 0; !ended() || n < 3; n++) {
        for (int q = 0; q < 20; q++) { snprintf(k, sizeof k, "k%d", n * 20 + q); snprintf(v, sizeof v, "%d", q); red(c, "SET", k, v, "+OK\r\n"); }
        for (int q = 0; q < 20; q++) { snprintf(k, sizeof k, "k%d", n * 20 + q); snprintf(w, sizeof w, "$%d\r\n%d\r\n", q > 9 ? 2 : 1, q); red(c, "GET", k, NULL, w); }
        snprintf(k, sizeof k, "own%d", me); snprintf(v, sizeof v, "%d", n % 10); snprintf(w, sizeof w, "$1\r\n%d\r\n", n % 10); red(o, "SET", k, v, "+OK\r\n"); red(o, "GET", k, NULL, w); red(o, "INCR", "all", NULL, NULL);
        if (n % 5 == 4 && vdb_key_flush(s, e, sizeof e)) wrong("vdb_key_flush", e);
        if (vdb_key_tick(all, e, sizeof e)) wrong("vdb_key_tick", e);
        __atomic_fetch_add(&sh->n[1], 1, __ATOMIC_RELAXED);
    }
    vdb_key_leave(c); vdb_key_leave(o); if (vdb_key_close(s, e, sizeof e)) wrong("vdb_key_close", e); vdb_close(d, e, sizeof e); return NULL;
}
static void *all_sql(void *x) {                                      /* one file for all of these threads: SQL and documents, every one its own rows */
    int me = (int)(intptr_t)x; char e[300], q[300]; Vdb *d = NULL;
    if (vdb_open(db, &(VdbOpt){.idle_ms = 20, .wait_ms = 600000}, &d, e, sizeof e)) { wrong("open", e); together(); return NULL; }
    together();
    for (int n = 0; !ended() || n < 3; n++) {
        const char *step[4] = {"INSERT INTO m VALUES (%d, %d)", "UPDATE m SET v = v + 1 WHERE id = %d AND v = %d", "SELECT v FROM m WHERE id = %d AND v = %d + 1", "DELETE FROM m WHERE id = %d AND v = %d + 1"};
        for (int s = 0; s < 4; s++) {
            VdbResult *r = NULL; snprintf(q, sizeof q, step[s], me * 100000 + n, n);
            if (vdb_exec(d, q, NULL, 0, NULL, &r, e, sizeof e)) wrong(q, e); else if (s == 2 && vdb_result_rows(r) != 1) wrong(q, "not one row");
            vdb_result_free(r);
        }
        WJBuf o = {0}; int len = snprintf(q, sizeof q, "{\"insert\":\"docs\",\"documents\":[{\"_id\":\"%d-%d\",\"n\":%d}]}", me, n, n);
        if (vdb_doc(d, q, (uint64_t)len, &o, e, sizeof e)) wrong("insert", e);
        o.n = 0; len = snprintf(q, sizeof q, "{\"find\":\"docs\",\"filter\":{\"_id\":\"%d-%d\"}}", me, n);
        if (vdb_doc(d, q, (uint64_t)len, &o, e, sizeof e) || !o.p || !strstr((char *)o.p, "\"n\"")) wrong("find", o.p ? (char *)o.p : e);
        free(o.p); if (vdb_rows(d, "m", e, sizeof e) < 0) wrong("vdb_rows", e);
        __atomic_fetch_add(&sh->n[2], 1, __ATOMIC_RELAXED);
    }
    if (vdb_close(d, e, sizeof e)) wrong("vdb_close", e);
    return NULL;
}
static void *all_files(void *x) {                                    /* plain files with documents and words: written, read, checked, changed; and dumps */
    int me = (int)(intptr_t)x; char p[800], e[300]; enum { N = 9000 }; int64_t *a = malloc(N * 8); uint64_t *ends = malloc(N * 8); char *txt = malloc(N * 40); uint64_t at = 0;
    for (int k = 0; k < N; k++) { a[k] = k; at += (uint64_t)sprintf(txt + at, "{\"k\":%d,\"w\":\"word %d\"}", k, k % 97); ends[k] = at; }
    snprintf(p, sizeof p, "%s.f%d", db, me);
    together();
    for (int n = 0; !ended() || n < 2; n++) {
        W5In in[2] = {{.name = (const uint8_t *)"a", .name_len = 1, .rows = N, .kind = W5I_NUMBERS, .values = a, .nk = 'i', .nw = 8}, {.name = (const uint8_t *)"t", .name_len = 1, .rows = N, .kind = W5I_TEXT, .bytes = (const uint8_t *)txt, .ends = ends}};
        W5Write w; w5_write_defaults(&w); W5Val v = {0}; uint64_t cut; char st[100] = "";
        if (w5_write(p, in, 2, &w, e, sizeof e)) { wrong("w5_write", e); break; }
        W5Many *s = w5set_open(p, 2, e, sizeof e);
        if (!s || w5set_values(s, 1, 0, N, &v, e, sizeof e)) wrong("read", e); else if (v.ends[N - 1] != at || memcmp(v.bytes, txt, at)) wrong("read", "other bytes than were written");
        w5v_free(&v); w5set_close(s);
        if (w5box_repair(p, 0, NULL, st, sizeof st, &cut, e, sizeof e) || strcmp(st, "ok")) wrong("verify", st);
        __atomic_fetch_add(&sh->n[3], 1, __ATOMIC_RELAXED);
    }
    free(a); free(ends); free(txt); return NULL;
}
static void *all_dumps(void *x) {
    char from[800], to[800], e[300]; snprintf(from, sizeof from, "%s.sql%d", db, (int)(intptr_t)x); FILE *f = fopen(from, "w"); fputs("CREATE TABLE z (id int, t text);\nINSERT INTO z VALUES (1,'one'),(2,'two');\n", f); fclose(f);
    snprintf(to, sizeof to, "%s.in%d", db, (int)(intptr_t)x);
    together();
    for (int n = 0; !ended() || n < 2; n++) {
        WJBuf o = {0}; unlink(to);
        if (vdb_import(from, to, &(VdbConvert){.kind = VDB_SQLITE}, &o, e, sizeof e)) wrong("vdb_import", e);
        free(o.p); __atomic_fetch_add(&sh->n[4], 1, __ATOMIC_RELAXED);
    }
    return NULL;
}
static void *all_log(void *x) {                                      /* the log starts and stops beside them, with and without names */
    char to[800], e[300]; snprintf(to, sizeof to, "%s.log", db); mkdir(to, 0755); together();
    for (int n = 0; !ended() || n < 3; n++) {
        vcol_log_config c = {.size = sizeof c}; c.dir = to; c.no_env = 1; c.hide_names = n & 1; c.with_error_text = !(n & 1); c.level = VCOL_LVL_DEBUG;
        if (vcol_log_init(&c, e, sizeof e)) wrong("vcol_log_init", e);
        usleep(30000); vcol_metrics m = {.size = sizeof m}; vcol_log_metrics_get(&m); vcol_log_set_level(-1, VCOL_LVL_TRACE); usleep(20000); vcol_log_shutdown(); __atomic_fetch_add(&sh->n[5], 1, __ATOMIC_RELAXED);
    }
    return x;
}
static void part_everything(void) {
    char e[300], p[800]; fresh(1, 10); Vdb *d = open_db(0), *r = NULL; CHECK(!sql(d, "CREATE TABLE m (id int primary key, v int)", e), "%s", e); vdb_close(d, e, sizeof e);
    snprintf(p, sizeof p, "%s.shared", db); CHECK(!vdb_open(p, &(VdbOpt){.create = 1}, &r, e, sizeof e), "%s", e);
    waiting = over = 0; wanted_threads = 11; shared_keys = NULL; VdbKeys *all = NULL; static void *(*const what[10])(void *) = {all_keys, all_keys, all_keys, all_sql, all_sql, all_sql, all_files, all_files, all_dumps, all_log};
    pthread_t t[10]; for (long k = 0; k < 10; k++) pthread_create(&t[k], NULL, what[k], (void *)k);
    together(); if (vdb_key_open(r, &(VdbKeyOpt){.sync = VDB_R_EVERYSEC}, &all, e, sizeof e)) { fprintf(stderr, "%s\n", e); exit(1); }      /* nobody has opened one before: four threads do now */
    __atomic_store_n(&shared_keys, all, __ATOMIC_RELEASE); usleep((useconds_t)(seconds * 1e6)); __atomic_store_n(&over, 1, __ATOMIC_RELAXED);
    for (int k = 0; k < 10; k++) pthread_join(t[k], NULL);
    CHECK(!vdb_key_close(all, e, sizeof e), "%s", e); vdb_close(r, e, sizeof e);
    CHECK(!sh->why[0], "%s", sh->why); printf("    %llu keys, %llu sql, %llu files, %llu dumps, %llu logs\n", (unsigned long long)sh->n[1], (unsigned long long)sh->n[2], (unsigned long long)sh->n[3], (unsigned long long)sh->n[4], (unsigned long long)sh->n[5]); whole(1);
}
int main(int argc, char **argv) {
    static const struct { const char *name; void (*f)(void); } parts[] = {{"beside_wal", part_beside_wal}, {"beside_file", part_beside_file}, {"readers_all_the_time", part_readers_all_the_time}, {"plain_file", part_plain_file},
        {"large_commit", part_large_commit}, {"stopped_writer", part_stopped_writer}, {"stopped_look", part_stopped_look}, {"killed_writer", part_killed_writer}, {"turns", part_turns}, {"line", part_line}, {"plain_norm", part_plain_norm}, {"purge_auto", part_purge_auto}, {"steps", part_steps}, {"busy", part_busy}, {"fork", part_fork}, {"cancel_join", part_cancel_join}, {"wiped", part_wiped}, {"old_values", part_old_values}, {"clearing", part_clearing}, {"counted", part_counted}, {"everything", part_everything}, {"small_inserts", part_small_inserts}, {"lookups", part_lookups}, {"moved", part_moved}, {"new_wal", part_new_wal}, {"writer", part_writer}, {"create", part_create}, {"tail", part_tail}};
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
