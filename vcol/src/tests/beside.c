/* beside.c: what a file leaves beside itself. beside [seconds for each part, default 3] [name of a part ...]
 *
 * The last one who is done with a file takes .lock, .readers, .rows and an empty .wal away. So these files come and go while others open them, and every part here opens and closes all the time:
 * nothing may fail, no commit may be lost, no reader may see half of one, two may never have the same row, and at the end the file stands alone. Not for Windows: it needs fork */
#include "../backend/vcol.h"
#include "../backend/db/db.h"
#include <dirent.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* nothing here cuts the power, and without waiting for the disk there are a hundred times as many moments in which something can go wrong */
int fsync(int fd) { (void)fd; return 0; }
int fdatasync(int fd) { (void)fd; return 0; }
enum { PROCS = 8 };
typedef struct { _Atomic int stop, go, has[PROCS]; _Atomic uint64_t n[16], bad[16]; char why[400]; } Shared;
static Shared *sh;
static double seconds = 3;
static char dir[600], db[700];
static int failed, checks;
static void bad(int k, const char *f, const char *e) { if (!sh->bad[k]++ && !sh->why[0]) snprintf(sh->why, sizeof sh->why, "%.60s: %.300s", f, e); }
#define CHECK(x, ...) do { checks++; if (!(x)) { printf("    FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); failed++; } } while (0)

static Vdb *open_db(int ro) {
    char e[300] = ""; Vdb *d = NULL; const VdbOpt o = {.create = !ro, .read_only = ro, .durability = VDB_NORMAL};
    if (vdb_open(db, &o, &d, e, sizeof e)) { bad(15, "open", e); return NULL; }
    return d;
}
static int sql(Vdb *d, const char *t, int64_t *out, char *e) {       /* out: the first number of the first row */
    VdbResult *r = NULL; e[0] = 0;
    const int rc = vdb_exec(d, t, NULL, 0, NULL, &r, e, 300);
    if (!rc && out) { const VdbCell *c = vdb_result_cols(r) ? vdb_result_cell(r, 0, 0) : NULL; *out = !c || c->type == VDB_T_NULL ? INT64_MIN : c->type == VDB_T_INT ? c->i : c->p ? strtoll(c->p, NULL, 10) : (int64_t)c->f; }
    vdb_result_free(r);
    return rc;
}
/* what lies in the folder besides the files of these names, as text */
static const char *others(const char *a, const char *b) {
    static char s[2000]; s[0] = 0;
    DIR *f = opendir(dir); struct dirent *x;
    while (f && (x = readdir(f))) if (x->d_name[0] != '.' && strcmp(x->d_name, a) && (!b || strcmp(x->d_name, b)) && strlen(s) < 1700) { strcat(s, " "); strcat(s, x->d_name); }
    if (f) closedir(f);
    return s;
}
static void clear(void) {
    DIR *f = opendir(dir); struct dirent *x; char p[900];
    while (f && (x = readdir(f))) if (x->d_name[0] != '.') { snprintf(p, sizeof p, "%s/%s", dir, x->d_name); unlink(p); }
    if (f) closedir(f);
    memset((void *)sh, 0, sizeof *sh);
}
static void put(const char *end, const void *b, size_t n, mode_t mode) { char p[900]; snprintf(p, sizeof p, "%s%s", db, end); const int fd = open(p, O_RDWR | O_CREAT | O_TRUNC, 0600); if (write(fd, b, n) < 0) {} fchmod(fd, mode); close(fd); }
static int is(const char *end) { char p[900]; struct stat st; snprintf(p, sizeof p, "%s%s", db, end); return !lstat(p, &st); }
static pid_t child(void (*f)(int), int arg) { fflush(stdout); const pid_t p = fork(); if (!p) { while (!sh->go) usleep(100); f(arg); _exit(0); } return p; }
static void run(pid_t *p, int n, int kills) {
    sh->go = 1;
    if (!kills) usleep((useconds_t)(seconds * 1e6));
    sh->stop = !kills;
    for (int k = 0; k < n; k++) { int st; waitpid(p[k], &st, 0); CHECK(WIFEXITED(st) && !WEXITSTATUS(st), "child %d ended badly (%d)", k, st); }
}
static void good(const char *what, int k) { CHECK(sh->n[k] > 0 && !sh->bad[k], "%s: %llu done, %llu wrong: %s", what, (unsigned long long)sh->n[k], (unsigned long long)sh->bad[k], sh->why); }

/* ---- one step after the other: after each of them the file stands alone */
static int64_t some[100];
static W5In col(uint64_t rows) { return (W5In){.name = (const uint8_t *)"v", .name_len = 1, .rows = rows, .kind = W5I_NUMBERS, .values = some, .nk = 'i', .nw = 8}; }
static void part_alone(void) {
    char e[300]; int64_t v; Vdb *d;
    snprintf(db, sizeof db, "%s/a.vcol", dir);
#define ALONE(what) CHECK(!*others("a.vcol", NULL), "%s left:%s", what, others("a.vcol", NULL))
    for (int wal = 0; wal < 2; wal++) {
        clear();
        d = open_db(0);
        CHECK(!sql(d, "CREATE TABLE t (id bigint PRIMARY KEY, v bigint)", NULL, e), "%s", e);
        if (wal) CHECK(!vdb_wal(d, 1, e, sizeof e), "%s", e);
        CHECK(!sql(d, "INSERT INTO t VALUES (1, 5), (2, 6)", NULL, e), "%s", e);
        CHECK(is(".readers") || is(".lock"), "nothing beside an open database: does this test look at the right files?");
        CHECK(is(".wal") == wal, "the log");
        vdb_close(d, e, sizeof e); ALONE("a change");
        d = open_db(1); CHECK(!sql(d, "SELECT v FROM t WHERE id = 2", &v, e) && v == 6, "read %lld %s", (long long)v, e); vdb_close(d, e, sizeof e); ALONE("reading only");
        d = open_db(0); CHECK(!sql(d, "BEGIN", NULL, e) && !sql(d, "SELECT v FROM t WHERE id = 1 FOR UPDATE", &v, e) && is(".rows"), "%s", e);
        CHECK(!sql(d, "UPDATE t SET v = 7 WHERE id = 1", NULL, e) && !sql(d, "ROLLBACK", NULL, e), "%s", e); vdb_close(d, e, sizeof e); ALONE("a locked row");
        d = open_db(0); CHECK(!sql(d, "BEGIN", NULL, e) && !sql(d, "UPDATE t SET v = 8 WHERE id = 1", NULL, e), "%s", e); vdb_close(d, e, sizeof e); ALONE("closing inside a transaction");
        Vdb *a = open_db(0), *b = open_db(0);
        CHECK(!sql(a, "SELECT v FROM t WHERE id = 1", &v, e) && v == 5, "%lld %s", (long long)v, e); vdb_close(a, e, sizeof e);
        CHECK(!sql(b, "UPDATE t SET v = 9 WHERE id = 1", NULL, e), "%s", e); vdb_close(b, e, sizeof e); ALONE("two handles");
        char *t = vdb_address(db, "main", "t"); W5Many *s = w5set_open(t, 2, e, sizeof e); CHECK(s && w5set_rows(s) == 2, "%s", e); w5set_close(s); ALONE("one table opened as a file"); free(t);
        CHECK(!vdb_vacuum(d = open_db(0), NULL, e, sizeof e), "%s", e); vdb_close(d, e, sizeof e); ALONE("writing it again");
    }
    clear();
    W5Write w; w5_write_defaults(&w); W5In c = col(10);
    for (int fec = 0; fec < 2; fec++) {
        CHECK(!w5_write(db, &c, 1, &w, e, sizeof e), "%s", e); ALONE("a new plain file");
        if (fec) { CHECK(!w5_fec_add(db, 10, e, sizeof e), "%s", e); ALONE("repair bytes"); }
        CHECK(!w5_append(db, &c, 1, &w, NULL, e, sizeof e), "%s", e); ALONE("rows for a plain file");
        W5Many *s = w5set_open(db, 2, e, sizeof e); CHECK(s && w5set_rows(s) == 20, "%s", e); w5set_close(s); ALONE("reading a plain file");
        W5Lock l; CHECK(!vu_lock(db, 0, &l, e, sizeof e) && is(".lock"), "%s", e); vu_unlock(&l); ALONE("the lock alone");
        unlink(db);
    }
}
/* ---- what has to stay */
static void part_stays(void) {
    char e[300], p[900], q[900]; W5Lock l; W5Write w; w5_write_defaults(&w); W5In c = col(10);
    snprintf(db, sizeof db, "%s/s.vcol", dir); clear();
    CHECK(!w5_write(db, &c, 1, &w, e, sizeof e), "%s", e);
    put(".lock", "", 0, 0666); CHECK(!vu_lock(db, 0, &l, e, sizeof e), "%s", e); vu_unlock(&l); CHECK(is(".lock"), "a lock file that others may write was put there on purpose"); 
    put(".lock", "", 0, 0644); CHECK(!vu_lock(db, 0, &l, e, sizeof e), "%s", e); vu_unlock(&l); CHECK(!is(".lock"), "an old one goes");
    snprintf(p, sizeof p, "%s.lock", db); snprintf(q, sizeof q, "%s/target", dir); put(".x", "", 0, 0644); char x[900]; snprintf(x, sizeof x, "%s.x", db); rename(x, q); if (symlink(q, p)) {}
    CHECK(!vu_lock(db, 0, &l, e, sizeof e), "%s", e); vu_unlock(&l); CHECK(is(".lock"), "a link"); unlink(p); unlink(q);
    /* somebody still reads or has a row: held files stay, and go with the next one */
    clear(); Vdb *d = open_db(0); CHECK(!sql(d, "CREATE TABLE t (id bigint PRIMARY KEY, v bigint)", NULL, e) && !sql(d, "INSERT INTO t VALUES (1, 5)", NULL, e), "%s", e); vdb_close(d, e, sizeof e);
    int to[2], from[2]; char b; if (pipe(to) || pipe(from)) return;
    const pid_t kid = fork();
    if (!kid) { d = open_db(0); int64_t v; const int no = sql(d, "BEGIN", NULL, e) || sql(d, "SELECT v FROM t WHERE id = 1 FOR UPDATE", &v, e); b = (char)no; if (write(from[1], &b, 1) < 0 || read(to[0], &b, 1) < 0) {} vdb_close(d, e, sizeof e); _exit(0); }
    CHECK(read(from[0], &b, 1) == 1 && !b, "the child has the row");
    d = open_db(0); int64_t v; CHECK(!sql(d, "SELECT v FROM t WHERE id = 1", &v, e) && v == 5, "%s", e); vdb_close(d, e, sizeof e);
    CHECK(is(".rows"), "the file with the lock of another process was taken away");
    d = open_db(0); CHECK(sql(d, "SELECT v FROM t WHERE id = 1 FOR UPDATE NOWAIT", &v, e) == VU_E_BUSY, "the lock is not seen: %s", e); vdb_close(d, e, sizeof e);
    if (write(to[1], "x", 1) < 0) {} waitpid(kid, NULL, 0); close(to[0]); close(to[1]); close(from[0]); close(from[1]);
    CHECK(!*others("s.vcol", NULL), "after the last one:%s", others("s.vcol", NULL));
    /* a log in which nothing stands, of no state: it goes. One with something in it: nobody throws that away */
    put(".wal", "VWL5", 4, 0644); vdb_close(open_db(0), e, sizeof e); CHECK(!is(".wal"), "an empty log");
    char big[500] = "VWL5"; put(".wal", big, sizeof big, 0644); vdb_close(open_db(0), e, sizeof e); CHECK(is(".wal"), "a log that is not empty");
}
/* ---- opening, one step, closing, all at once */
static void moves(int k) {                                           /* from one account to the other: the sum stays */
    char e[300], q[200];
    for (uint32_t i = 0; !sh->stop; i++) {
        Vdb *d = open_db(0); if (!d) return;
        const int a = 1 + (int)((i + (uint32_t)k) % 5), b = 1 + (int)((i * 7 + (uint32_t)k + 1) % 5);
        int rc = sql(d, "BEGIN IMMEDIATE", NULL, e);
        snprintf(q, sizeof q, "UPDATE m SET v = v - 1 WHERE id = %d", a); if (!rc) rc = sql(d, q, NULL, e);
        snprintf(q, sizeof q, "UPDATE m SET v = v + 1 WHERE id = %d", b); if (!rc) rc = sql(d, q, NULL, e);
        if (!rc) rc = sql(d, "UPDATE c SET n = n + 1", NULL, e);
        if (!rc) rc = sql(d, "COMMIT", NULL, e);
        if (rc) bad(0, "a move", e); else sh->n[0]++;
        vdb_close(d, e, sizeof e);
    }
}
static void sums(int k) {
    char e[300]; int64_t v, n, was = 0; (void)k;
    while (!sh->stop) {
        Vdb *d = open_db(1); if (!d) return;
        if (sql(d, "SELECT sum(v) AS s FROM m", &v, e)) bad(1, "reading", e); else if (v) { snprintf(e, sizeof e, "the sum is %lld", (long long)v); bad(1, "half a change", e); }
        if (sql(d, "SELECT n FROM c", &n, e)) bad(1, "reading", e); else if (n < was) bad(1, "reading", "an older state"); else was = n;
        sh->n[1]++; vdb_close(d, e, sizeof e);
    }
}
static void keeps(int k) {                                           /* one state for some time: nobody may write over what it names */
    char e[300], *a = vdb_address(db, "main", "m"); (void)k;
    while (!sh->stop) {
        W5Many *s = w5set_open(a, 2, e, sizeof e); if (!s) { bad(2, "opening a table", e); continue; }
        for (int z = 0; z < 3; z++) {
            W5Val v = {0}; int64_t sum = 0;
            if (w5set_values(s, 1, 0, w5set_rows(s), &v, e, sizeof e)) bad(2, "a state that was open", e);
            else { for (uint64_t i = 0; i < w5set_rows(s); i++) sum += ((int64_t *)v.data)[i]; if (sum) bad(2, "a state that was open", "it changed"); }
            w5v_free(&v); usleep(3000);
        }
        w5set_close(s); sh->n[2]++;
    }
    free(a);
}
static void doors(int wal) {
    char e[300]; int64_t v; pid_t p[PROCS]; int n = 0;
    snprintf(db, sizeof db, "%s/d.vcol", dir); clear();
    Vdb *d = open_db(0);
    CHECK(!sql(d, "CREATE TABLE m (id int PRIMARY KEY, v bigint)", NULL, e) && !sql(d, "INSERT INTO m VALUES (1,0),(2,0),(3,0),(4,0),(5,0)", NULL, e) && !sql(d, "CREATE TABLE c (n bigint)", NULL, e) && !sql(d, "INSERT INTO c VALUES (0)", NULL, e), "%s", e);
    if (wal) CHECK(!vdb_wal(d, 1, e, sizeof e), "%s", e);
    vdb_close(d, e, sizeof e);
    for (int k = 0; k < 3; k++) p[n++] = child(moves, k);
    for (int k = 0; k < 2; k++) p[n++] = child(sums, k);
    for (int k = 0; k < 2; k++) p[n++] = child(keeps, k);
    run(p, n, 0);
    good("moves", 0); good("sums", 1); good("states that stay open", 2); CHECK(!sh->bad[15], "%s", sh->why);
    CHECK(!*others("d.vcol", NULL), "left:%s", others("d.vcol", NULL));
    d = open_db(0); CHECK(!sql(d, "SELECT n FROM c", &v, e) && (uint64_t)v == sh->n[0], "%lld of %llu commits are there %s", (long long)v, (unsigned long long)sh->n[0], e); vdb_close(d, e, sizeof e);
    printf("    %llu moves, %llu sums, %llu states kept open\n", (unsigned long long)sh->n[0], (unsigned long long)sh->n[1], (unsigned long long)sh->n[2]);
}
static void part_doors(void) { doors(0); }
static void part_doors_wal(void) { doors(1); }
/* ---- rows */
static void owns(int k) {
    char e[300], q[200]; int64_t v;
    for (uint32_t i = 0; !sh->stop; i++) {
        Vdb *d = open_db(0); if (!d) return;
        const int r = (int)((i + (uint32_t)k) % 2);
        snprintf(q, sizeof q, "SELECT v FROM r WHERE id = %d FOR UPDATE", r);
        int rc = sql(d, "BEGIN", NULL, e); if (!rc) rc = sql(d, q, &v, e);
        if (rc) bad(3, "locking a row", e);
        else { if (sh->has[r]++) bad(3, "a row", "two have it"); usleep(200); sh->has[r]--; sh->n[3]++; }
        snprintf(q, sizeof q, "SELECT v FROM r WHERE id = %d FOR UPDATE NOWAIT", 10 + k);      /* nobody else ever wants this one */
        if (!rc && sql(d, q, &v, e)) bad(4, "a row of its own", e); else sh->n[4]++;
        sql(d, "ROLLBACK", NULL, e);
        if (!sql(d, "BEGIN", NULL, e) && sql(d, q, &v, e)) bad(4, "a row of its own, first", e);
        sql(d, "ROLLBACK", NULL, e);
        vdb_close(d, e, sizeof e);
    }
}
static void part_rows(void) {
    char e[300]; pid_t p[PROCS];
    snprintf(db, sizeof db, "%s/r.vcol", dir); clear();
    Vdb *d = open_db(0); CHECK(!sql(d, "CREATE TABLE r (id int PRIMARY KEY, v bigint)", NULL, e) && !sql(d, "INSERT INTO r VALUES (0,0),(1,0),(10,0),(11,0),(12,0),(13,0),(14,0),(15,0)", NULL, e), "%s", e); vdb_close(d, e, sizeof e);
    for (int k = 0; k < 6; k++) p[k] = child(owns, k);
    run(p, 6, 0);
    good("rows of all", 3); good("rows of one", 4); CHECK(!sh->bad[15], "%s", sh->why);
    CHECK(!*others("r.vcol", NULL), "left:%s", others("r.vcol", NULL));
    printf("    %llu locks\n", (unsigned long long)sh->n[3]);
}
/* ---- a plain file: readers have only the number of the mark */
static void grows(int k) {
    char e[300]; W5Write w; w5_write_defaults(&w); W5In c = col(10), two[2] = {col(10), col(9)}; two[1].name = (const uint8_t *)"w";
    for (uint32_t i = 0; !sh->stop; i++) {
        if (i % 5 == 4) { if (!w5_append(db, two, 2, &w, NULL, e, sizeof e)) bad(5, "rows", "a change that cannot be made was made"); continue; }
        if (w5_append(db, &c, 1, &w, NULL, e, sizeof e)) bad(5, "rows for a plain file", e); else sh->n[5]++;
        if (k && i % 7 == 6) usleep(1000);
    }
}
static void sees(int k) {
    char e[300]; uint64_t was = 0; (void)k;
    while (!sh->stop) {
        W5Many *s = w5set_open(db, 2, e, sizeof e); if (!s) { bad(6, "opening a plain file", e); continue; }
        const uint64_t n = w5set_rows(s); W5Val v = {0};
        if (n % 10) bad(6, "rows", "half a change");
        if (n < was) bad(6, "rows", "an older state");
        was = n;
        if (n >= 10 && w5set_values(s, 0, n - 10, 10, &v, e, sizeof e)) bad(6, "the last rows", e);
        w5v_free(&v); w5set_close(s); sh->n[6]++;
    }
}
static void plain(int fec) {
    char e[300]; pid_t p[PROCS]; W5Write w; w5_write_defaults(&w); W5In c = col(10);
    snprintf(db, sizeof db, "%s/p.vcol", dir); clear();
    CHECK(!w5_write(db, &c, 1, &w, e, sizeof e) && (!fec || !w5_fec_add(db, 10, e, sizeof e)), "%s", e);
    for (int k = 0; k < 6; k++) p[k] = child(k < 2 ? grows : sees, k);
    run(p, 6, 0);
    good("rows", 5); good("readers", 6);
    W5Many *s = w5set_open(db, 2, e, sizeof e); CHECK(s && w5set_rows(s) == 10 + 10 * sh->n[5], "%llu rows, not %llu: %s", s ? (unsigned long long)w5set_rows(s) : 0ull, 10 + 10 * (unsigned long long)sh->n[5], e); w5set_close(s);
    CHECK(!*others("p.vcol", NULL), "left:%s", others("p.vcol", NULL));
    printf("    %llu changes, %llu times read\n", (unsigned long long)sh->n[5], (unsigned long long)sh->n[6]);
}
static void part_plain(void) { plain(0); }
static void part_plain_fec(void) { plain(1); }
/* ---- killed at any moment, also while it takes files away */
static void part_killed(void) {
    char e[300]; int64_t v, n = 0; const time_t end = time(NULL) + (time_t)seconds + 1; uint32_t rounds = 0, stayed = 0;
    snprintf(db, sizeof db, "%s/k.vcol", dir); clear();
    Vdb *d = open_db(0);
    CHECK(!sql(d, "CREATE TABLE m (id int PRIMARY KEY, v bigint)", NULL, e) && !sql(d, "INSERT INTO m VALUES (1,0),(2,0),(3,0),(4,0),(5,0)", NULL, e) && !sql(d, "CREATE TABLE c (n bigint)", NULL, e) && !sql(d, "INSERT INTO c VALUES (0)", NULL, e), "%s", e);
    vdb_close(d, e, sizeof e);
    while (time(NULL) < end) {
        pid_t p[3]; for (int k = 0; k < 3; k++) p[k] = child(moves, k);
        sh->go = 1; usleep((useconds_t)(3000 + (rounds * 7919u) % 30000));
        for (int k = 0; k < 3; k++) kill(p[k], SIGKILL);
        for (int k = 0; k < 3; k++) waitpid(p[k], NULL, 0);
        const uint64_t said = sh->n[0]; stayed += is(".lock"); rounds++;
        d = open_db(0); if (!d) break;
        CHECK(!sql(d, "SELECT sum(v) AS s FROM m", &v, e) && !v, "round %u: the sum is %lld %s", rounds, (long long)v, e);
        CHECK(!sql(d, "SELECT n FROM c", &n, e) && (uint64_t)n >= said, "round %u: %lld commits, %llu were told of %s", rounds, (long long)n, (unsigned long long)said, e);
        sh->n[0] = (uint64_t)n; vdb_close(d, e, sizeof e);
        CHECK(!is(".lock") && !is(".readers") && !is(".rows") && !is(".wal"), "round %u: left:%s", rounds, others("k.vcol", NULL));
        if (failed) break;
    }
    CHECK(!sh->bad[0] && !sh->bad[15], "%s", sh->why);
    printf("    %u rounds, lock files after a kill: %u\n", rounds, stayed);
}
static const struct { const char *name; void (*f)(void); } parts[] = {{"alone", part_alone}, {"stays", part_stays}, {"doors", part_doors}, {"doors_wal", part_doors_wal}, {"rows", part_rows}, {"plain", part_plain}, {"plain_fec", part_plain_fec}, {"killed", part_killed}};
int main(int argc, char **argv) {
    int at = 1; const char *t = getenv("TMPDIR");
    if (argc > 1 && atof(argv[1]) > 0) seconds = atof(argv[at++]);
    snprintf(dir, sizeof dir, "%s/vcol-beside-XXXXXX", t ? t : "/var/tmp");
    if (!mkdtemp(dir)) { perror(dir); return 2; }
    sh = mmap(NULL, sizeof *sh, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    for (size_t k = 0; k < sizeof parts / sizeof *parts; k++) {
        int want = at >= argc; for (int a = at; a < argc; a++) want |= !strcmp(argv[a], parts[k].name);
        if (!want) continue;
        const int was = failed; printf("%s\n", parts[k].name); parts[k].f(); printf("  %s  %s\n", failed == was ? "PASS" : "FAIL", parts[k].name); fflush(stdout);
    }
    if (!failed) { clear(); rmdir(dir); }
    printf("beside: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
