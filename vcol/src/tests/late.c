/* late.c: writers that prepare their rows before they take the lock, large transactions whose values wait in files, and files that are written anew beside others that work on them.
 * late FOLDER PART [SECONDS [SEED]]. Part of the tests: see .dmp/design/private-writes.md */
#define _GNU_SOURCE
#include "../backend/vcol.h"
#include "../backend/db/db.h"
#include "../backend/utils/cleanup/cleanup.h"
#include "../backend/utils/os/vfile.h"
#include "../backend/utils/versioning/versioning.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <zlib.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int bad, all; static _Thread_local char err[900]; static uint64_t seed = 7; static char dir[600]; static double secs = 8;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return (uint32_t)(seed >> 20) % n; }
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }
#define IS(x, ...) do { all++; if (!(x)) { bad++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf(" (%s)\n", err); fflush(stdout); } } while (0)
#define OK(x) do { err[0] = 0; const int rc_ = (x); IS(!rc_, "%s: %d", #x, rc_); } while (0)
static const char *in(const char *n) { static _Thread_local char b[4][1000]; static _Thread_local int k; k = (k + 1) % 4; snprintf(b[k], sizeof b[k], "%.799s/%.190s", dir, n); return b[k]; }
static int others(const char *what, int say) {                      /* files on their way that lie here */
    DIR *d = opendir(dir); int n = 0; struct dirent *e;
    while (d && (e = readdir(d))) if (strstr(e->d_name, ".tx-") || strstr(e->d_name, ".part-") || strstr(e->d_name, ".next-")) { n++; if (say) printf("  %s: %s\n", what, e->d_name); }
    if (d) closedir(d);
    return n;
}
static int64_t one(Vdb *d, const char *q) {
    VdbResult *r = NULL; int64_t v = -1; err[0] = 0;
    if (vdb_exec(d, q, NULL, 0, NULL, &r, err, sizeof err)) { printf("  %s: %s\n", q, err); return -2; }
    const VdbCell *c = vdb_result_rows(r) ? vdb_result_cell(r, 0, 0) : NULL; char t[40] = "";
    if (c && c->p) { snprintf(t, sizeof t, "%.*s", (int)c->n, (const char *)c->p); v = strtoll(t, NULL, 10); } else if (c) v = c->i;
    vdb_result_free(r); return v;
}
static int run(Vdb *d, const char *q) { VdbResult *r = NULL; const char *rest = q; int rc = 0; err[0] = 0; while (!rc && rest && *rest) { q = rest; rest = NULL; rc = vdb_exec(d, q, NULL, 0, &rest, &r, err, sizeof err); vdb_result_free(r); r = NULL; } return rc; }
static Vdb *enter(const char *p) { VdbOpt o; memset(&o, 0, sizeof o); o.create = 1; o.wait_ms = 60000; Vdb *d = NULL; if (vdb_open(p, &o, &d, err, sizeof err) || vdb_use(d, "main", err, sizeof err)) { printf("open: %s\n", err); fflush(stdout); _exit(3); } return d; }
static long hwm(void) { FILE *f = fopen("/proc/self/status", "r"); char l[200]; long v = 0; while (f && fgets(l, sizeof l, f)) if (sscanf(l, "VmHWM: %ld", &v) == 1) break; if (f) fclose(f); return v / 1024; }

/* ---- columns: id, n, and a text of `wide` bytes that no method makes small */
typedef struct { W5In c[3]; int64_t *id, *n; uint64_t *ends; char *t; } Rows;
static void rows_new(Rows *r, uint64_t m, int64_t from, int64_t step, int64_t n, uint32_t wide) {
    memset(r, 0, sizeof *r); r->id = malloc(m * 8 + 8); r->n = malloc(m * 8 + 8); r->ends = malloc(m * 8 + 8); r->t = malloc(m * wide + 8);
    for (uint64_t k = 0; k < m; k++) { r->id[k] = from + (int64_t)k * step; r->n[k] = n; for (uint32_t z = 0; z < wide; z++) r->t[k * wide + z] = (char)('0' + rnd(75)); r->ends[k] = (k + 1) * wide; }
    const char *name[] = {"id", "n", "t"}; for (int k = 0; k < 3; k++) { r->c[k].name = (const uint8_t *)name[k]; r->c[k].name_len = (uint32_t)strlen(name[k]); r->c[k].rows = m; }
    for (int k = 0; k < 2; k++) { r->c[k].kind = W5I_NUMBERS; r->c[k].nk = 'i'; r->c[k].nw = 8; r->c[k].values = (void *)(k ? r->n : r->id); }
    r->c[2].kind = W5I_TEXT; r->c[2].ends = r->ends; r->c[2].bytes = (void *)r->t;
}
static void rows_free(Rows *r) { free(r->id); free(r->n); free(r->ends); free(r->t); }
static int64_t *col(const char *path, const char *name, uint64_t *n) {
    W5Many *s = w5set_open(path, 2, err, sizeof err); if (!s) return NULL;
    const int64_t c = w5set_find_name(s, (const uint8_t *)name, (uint32_t)strlen(name)); *n = w5set_rows(s); int64_t *v = malloc(*n * 8 + 8);
    W5Val x; memset(&x, 0, sizeof x); int w; if (c < 0 || w5set_values(s, (uint32_t)c, 0, *n, &x, err, sizeof err) || (w = x.w) < 1) { free(v); v = NULL; }
    for (uint64_t k = 0; v && k < *n; k++) { int64_t y = 0; memcpy(&y, x.data + k * (uint64_t)w, (size_t)w); v[k] = w < 8 && x.k == 'i' ? (int64_t)((uint64_t)y << (64 - 8 * w)) >> (64 - 8 * w) : y; }
    w5v_free(&x);
    w5set_close(s); return v;
}

/* ---- plain files: programs that change different rows all get through, and nothing is lost. Same rows: one hears of it, or its change comes after the other */
#define P 4
static void plain(void) {
    char f[900]; snprintf(f, sizeof f, "%s", in("p.vcol")); Rows r; W5Write w; w5_write_defaults(&w); const uint64_t m = 24000;
    rows_new(&r, m, 0, 1, 0, 20); OK(w5_write(f, r.c, 3, &w, err, sizeof err)); rows_free(&r);
    int64_t *seen = mmap(NULL, 1 << 20, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0); fflush(stdout);
    for (int p = 0; p < P; p++) if (!fork()) {                       /* seen[p]: how often its rows were raised, seen[10 + p]: rows added */
        seed += (uint64_t)p * 77771; const double end = now() + secs; int no = 0;
        while (now() < end && !no) {
            const uint64_t k = m / P; uint64_t *at = malloc(k * 8); for (uint64_t z = 0; z < k; z++) at[z] = z * P + (uint64_t)p;
            Rows u; rows_new(&u, k, p, P, ++seen[p], 20); err[0] = 0;
            if (rnd(3)) { W5Op o[2]; memset(o, 0, sizeof o); o[0].op = W5OP_UPDATE; o[0].rows = at; o[0].nrows = k; o[0].in = u.c + 1; o[0].ncols = 2; Rows a; rows_new(&a, 50, 1000000 + p, 0, p, 20); o[1].op = W5OP_APPEND; o[1].in = a.c; o[1].ncols = 3; no = w5_apply(f, o, 2, &w, err, sizeof err); if (!no) seen[10 + p] += 50; rows_free(&a); }
            else no = w5_update_rows(f, at, k, u.c + 1, 2, &w, err, sizeof err);
            if (no) { printf("FAIL writer %d, change %lld: %s\n", p, (long long)seen[p], err); fflush(stdout); }
            rows_free(&u); free(at);
        }
        _exit(no != 0);
    }
    for (int p = 0; p < P; p++) { int st; wait(&st); IS(!st, "a writer ended with %x", st); }
    uint64_t n = 0, wrong = 0; int64_t *id = col(f, "id", &n), *v = col(f, "n", &n); int64_t add[P] = {0}, want = 0; long changes = 0;
    IS(id && v, "read"); for (int p = 0; p < P; p++) { want += seen[10 + p]; changes += seen[p]; }
    IS(n == m + (uint64_t)want, "%llu rows, not %llu", (unsigned long long)n, (unsigned long long)(m + (uint64_t)want));
    for (uint64_t k = 0; id && v && k < n; k++) if (k < m) wrong += id[k] != (int64_t)k || v[k] != seen[k % P]; else if (v[k] >= 0 && v[k] < P) add[v[k]]++;
    IS(!wrong, "%llu rows are not what their writer made of them", (unsigned long long)wrong); for (int p = 0; p < P; p++) IS(add[p] == seen[10 + p], "writer %d added %lld, %lld are there", p, (long long)seen[10 + p], (long long)add[p]);
    printf("  %ld changes by %d programs\n", changes, P); free(id); free(v); munmap(seen, 1 << 20); IS(!others("plain", 1), "left over");
}
/* rows that move while others change them: by key */
static void keys(void) {
    char f[900]; snprintf(f, sizeof f, "%s", in("k.vcol")); Rows r; W5Write w; w5_write_defaults(&w); const uint64_t m = 8000; enum { STEP = 2000 };
    rows_new(&r, m, 0, 1, 0, 20); OK(w5_write(f, r.c, 3, &w, err, sizeof err)); rows_free(&r);
    int64_t *seen = mmap(NULL, 1 << 20, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0); fflush(stdout);
    for (int p = 0; p < P; p++) if (!fork()) {
        seed += (uint64_t)p * 77771; const double end = now() + secs; int no = 0;
        while (now() < end && !no) { Rows u; rows_new(&u, STEP, p, P, ++seen[p], 20); err[0] = 0; no = w5_upsert(f, "id", u.c, 3, &w, err, sizeof err); if (no) { printf("FAIL upsert %d: %s\n", p, err); fflush(stdout); } rows_free(&u); }
        _exit(no != 0);
    }
    for (int p = 0; p < P; p++) { int st; wait(&st); IS(!st, "a writer ended with %x", st); }
    uint64_t n = 0, wrong = 0; int64_t *id = col(f, "id", &n), *v = col(f, "n", &n); char *had = calloc(1, m); long changes = 0;
    IS(id && v && n == m, "%llu rows", (unsigned long long)n); for (uint64_t k = 0; id && v && k < n; k++) { if (id[k] < 0 || id[k] >= (int64_t)m || had[id[k]]++) wrong++; else wrong += v[k] != seen[id[k] % P]; }
    IS(!wrong, "%llu rows are wrong", (unsigned long long)wrong); for (int p = 0; p < P; p++) changes += seen[p]; printf("  %ld changes by key\n", changes); free(id); free(v); free(had);
    /* deleting by number: the rows that were seen go, also when others moved them; a row that another one changed is a conflict that is told */
    int told = 0, same = 0; uint64_t gone = 0;
    for (int p = 0; p < P; p++) if (!fork()) { seed += (uint64_t)p * 991; for (int q = 0; q < 40; q++) { err[0] = 0; uint64_t k = 0; int64_t *a = col(f, "id", &k); if (!a) _exit(9); uint64_t at[20], z = 0; for (uint64_t i = rnd(500); i < k && z < 20; i += 1 + rnd(40)) if (a[i] % P == p) at[z++] = i;
        int64_t s = 0; for (uint64_t i = 0; i < z; i++) s += a[at[i]]; free(a); const int no = z ? w5_delete_rows(f, at, z, &w, err, sizeof err) : 0; if (!no) { __atomic_add_fetch(&seen[100], (int64_t)z, __ATOMIC_RELAXED); __atomic_add_fetch(&seen[101], s, __ATOMIC_RELAXED); } else if (strstr(err, "somebody else changed")) __atomic_add_fetch(&seen[102], 1, __ATOMIC_RELAXED); else { printf("FAIL delete: %s\n", err); fflush(stdout); _exit(1); } } _exit(0); }
    for (int p = 0; p < P; p++) { int st; wait(&st); IS(!st, "a deleter ended with %x", st); }
    gone = (uint64_t)seen[100]; told = (int)seen[102]; id = col(f, "id", &n); IS(id && n == m - gone, "%llu rows left, %llu went of %llu", (unsigned long long)n, (unsigned long long)gone, (unsigned long long)m); (void)same;
    printf("  %llu rows deleted, %d conflicts\n", (unsigned long long)gone, told); free(id); munmap(seen, 1 << 20);
}
/* ---- databases: transactions of many programs against what each of them knows to have done */
/* the database is encrypted from now on, in this program and in those that it starts */
static const uint8_t key[VFI_KEY] = {7, 1, 9, 4};
static void secret(const char *f) { char g[900]; snprintf(g, sizeof g, "%s.enc", f); OK(vfi_recode(f, g, key, 1)); OK(rename(g, f)); OK(vfi_guard(f, key)); IS(vfi_protected(f, key) == 1, "it is not encrypted"); }
static void many(int wal, int parts, int hide, const char *name) {
    char f[900]; snprintf(f, sizeof f, "%s", in(name)); if (hide) { OK(vdb_close(enter(f), err, sizeof err)); secret(f); } Vdb *d = enter(f); char q[600]; const int m = 12000;
    if (wal) OK(vdb_wal(d, 1, err, sizeof err));
    OK(run(d, parts ? "CREATE TABLE t (id bigint, n bigint, t text) PARTITION BY RANGE (id) STEP 100000" : "CREATE TABLE t (id bigint, n bigint, t text)"));
    snprintf(q, sizeof q, "INSERT INTO t SELECT g, 0, 'row ' || g FROM generate_series(0, %d) g; CREATE TABLE s (n bigint); INSERT INTO s VALUES (0)", m - 1); OK(run(d, q)); OK(vdb_close(d, err, sizeof err));
    int64_t *seen = mmap(NULL, 1 << 20, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0); fflush(stdout);
    for (int p = 0; p < P; p++) if (!fork()) {                       /* seen[p] raised, [10+p] rows there of its own, [20+p] of all, [30+p] conflicts */
        seed += (uint64_t)p * 77771; Vdb *b = enter(f); const double end = now() + secs; int no = 0; int64_t next = 1000000ll * (p + 1);
        while (now() < end && !no) {
            const int what = (int)rnd(6), open = rnd(2) == 0, back = open && rnd(5) == 0; const int64_t was = next; int64_t up = 0, own = 0, sh = 0; char z[1500]; size_t at = 0;
            if (open) at += (size_t)snprintf(z + at, sizeof z - at, "BEGIN;");
            if (what < 3 || open) { at += (size_t)snprintf(z + at, sizeof z - at, "UPDATE t SET n = n + 1 WHERE id < %d AND id %% %d = %d;", m, P, p); up = 1; }
            if (what == 3 || (open && what > 3 && !parts)) { const int64_t k = 200 + rnd(3000); at += (size_t)snprintf(z + at, sizeof z - at, "INSERT INTO t SELECT g, -1, 'new ' || g FROM generate_series(%lld, %lld) g;", (long long)next, (long long)(next + k - 1)); next += k; own = k; }
            if (what == 4) { at += (size_t)snprintf(z + at, sizeof z - at, "DELETE FROM t WHERE id >= %lld AND id < %lld;", 1000000ll * (p + 1), (long long)was); own -= seen[10 + p]; }
            if (what == 5) { at += (size_t)snprintf(z + at, sizeof z - at, "UPDATE s SET n = n + 1;"); sh = 1; }
            if (open) snprintf(z + at, sizeof z - at, back ? "ROLLBACK" : "COMMIT"); else z[at - 1] = 0;
            for (int t = 0;; t++) {
                no = run(b, z); if (!no) break;
                if (no != VU_E_CONFLICT) { printf("FAIL program %d, %d: %s\n    %s\n", p, no, err, z); fflush(stdout); break; }
                seen[30 + p]++; if (open) { char e[300]; (void)vdb_rollback(b, NULL, e, sizeof e); } if (t == 200) { printf("FAIL 200 conflicts\n"); fflush(stdout); break; }
            }
            if (!no && !back) { seen[p] += up; seen[10 + p] += own; seen[20 + p] += sh; } seen[40 + p]++;
        }
        (void)vdb_close(b, err, sizeof err); _exit(no != 0);
    }
    for (int p = 0; p < P; p++) { int st; wait(&st); IS(!st, "a program ended with %x", st); }
    d = enter(f); int64_t sh = 0, n = 0, cf = 0;
    for (int p = 0; p < P; p++) {
        snprintf(q, sizeof q, "SELECT count(*) FROM t WHERE id < %d AND id %% %d = %d AND n = %lld", m, P, p, (long long)seen[p]); int64_t v = one(d, q); IS(v == m / P, "program %d: %lld of %d rows were raised %lld times", p, (long long)v, m / P, (long long)seen[p]);
        snprintf(q, sizeof q, "SELECT count(*) FROM t WHERE id >= %lld AND id < %lld AND n = -1 AND t = 'new ' || id", 1000000ll * (p + 1), 1000000ll * (p + 2)); v = one(d, q); IS(v == seen[10 + p], "program %d has %lld rows of its own, not %lld", p, (long long)v, (long long)seen[10 + p]); sh += seen[20 + p]; n += seen[40 + p]; cf += seen[30 + p];
    }
    IS(one(d, "SELECT n FROM s") == sh, "the row of all: %lld raises", (long long)sh); IS(!vdb_verify(d, NULL, NULL, err, sizeof err), "verify"); OK(vdb_close(d, err, sizeof err)); printf("  %s: %lld transactions, %lld conflicts\n", name, (long long)n, (long long)cf); munmap(seen, 1 << 20); IS(!others(name, 1), "left over");
}
static void db(void) { many(0, 0, 0, "d0.vcol"); }
static void wal(void) { many(1, 0, 0, "d1.vcol"); }
static void parts(void) { many(1, 1, 0, "d2.vcol"); }
static void hidden(void) {
    many(1, 0, 1, "d3.vcol"); char f[900]; snprintf(f, sizeof f, "%s", in("h.vcol")); OK(vdb_close(enter(f), err, sizeof err)); secret(f); Vdb *d = enter(f); OK(run(d, "CREATE TABLE t (id bigint, n bigint, t text)")); OK(vdb_begin(d, 0, err, sizeof err)); int seen = 0;
    for (int k = 0; k < 8; k++) {
        Rows r; rows_new(&r, 40000, k * 40000, 1, k, 100); W5Op o; memset(&o, 0, sizeof o); o.op = W5OP_APPEND; o.in = r.c; o.ncols = 3; OK(vdb_change(d, "t", &o, 1, err, sizeof err)); rows_free(&r);
        DIR *g = opendir(dir); struct dirent *e; while (g && (e = readdir(g))) if (strstr(e->d_name, ".tx-") || strstr(e->d_name, ".part-")) { uint8_t b[8] = {0}; FILE *h = fopen(in(e->d_name), "rb"); if (h) { const size_t n = fread(b, 1, 8, h); fclose(h); seen++; IS(n < 8 || !memcmp(b, "VCOLPROT", 8), "%s can be read without the key", e->d_name); } }
        if (g) closedir(g);
    }
    IS(seen > 0, "no files of the transaction"); OK(vdb_commit(d, err, sizeof err)); IS(one(d, "SELECT sum(n) FROM t") == 28 * 40000 && one(d, "SELECT count(*) FROM t") == 320000, "the rows"); OK(vdb_close(d, err, sizeof err)); IS(vfi_protected(f, key) == 1, "it is not encrypted any more"); IS(!others("hidden", 1), "left over");
}

/* ---- one large transaction */
static void big(void) {
    char f[900]; snprintf(f, sizeof f, "%s", in("l.vcol")); Vdb *d = enter(f); struct stat st; const uint64_t each = 100000; const int turns = 50; OK(run(d, "CREATE TABLE t (id bigint, n bigint, t text)")); OK(vdb_wal(d, 1, err, sizeof err)); chmod(f, 0600);
    OK(vdb_begin(d, 0, err, sizeof err)); const long was = hwm(); long half = 0; int most = 0, open = 0; double t = now(); uint64_t s = 0;
    for (int k = 0; k < turns && !bad; k++) {
        Rows r; rows_new(&r, each, (int64_t)(each * (uint64_t)k), 1, k, 16); W5Op o; memset(&o, 0, sizeof o); o.op = W5OP_APPEND; o.in = r.c; o.ncols = 3; OK(vdb_change(d, "t", &o, 1, err, sizeof err)); rows_free(&r);
        const int n = others("", 0); if (n > most) most = n; if (k == turns / 2) half = hwm();
        DIR *g = opendir(dir); struct dirent *e; while (g && (e = readdir(g))) if ((strstr(e->d_name, ".tx-") || strstr(e->d_name, ".part-")) && !stat(in(e->d_name), &st) && st.st_mode & 077) open++;
        if (g) closedir(g);
    }
    const long end = hwm(); IS(!open, "%d files of the transaction may be read by others, the database may not", open); IS(most > 0, "nothing was written to files");
    IS(one(d, "SELECT count(*) FROM t") == (int64_t)(each * (uint64_t)turns), "not all rows are seen in the transaction"); const double t1 = now(); OK(vdb_commit(d, err, sizeof err));
    printf("  %d rows in %.1f s, commit %.2f s; memory %ld MB before, %ld at half, %ld at the end; %d files at most\n", (int)each * turns, t1 - t, now() - t1, was, half, end, most); IS(end - half < 100, "the memory goes on growing: %ld MB at half, %ld at the end", half, end);
    for (uint64_t k = 0; k < (uint64_t)turns; k++) s += k * each;
    IS(one(d, "SELECT count(*) FROM t") == (int64_t)(each * (uint64_t)turns) && one(d, "SELECT sum(n) FROM t") == (int64_t)s && one(d, "SELECT max(id) FROM t") == (int64_t)(each * (uint64_t)turns) - 1, "the rows are not what was written"); OK(vdb_close(d, err, sizeof err)); IS(!others("large", 1), "left over");
}
/* savepoints, going back, and reading and changing what lies in files; against a copy with small steps */
static void back(void) {
    char f[900]; snprintf(f, sizeof f, "%s", in("b.vcol")); Vdb *d = enter(f); char q[400]; OK(run(d, "CREATE TABLE t (id bigint, n bigint, t text)"));
    int64_t have = 0, sum = 0;
    for (int turn = 0; turn < 6 && !bad; turn++) {
        int64_t h[5], s[5]; int deep = 0; OK(vdb_begin(d, 0, err, sizeof err)); const int64_t h0 = have, s0 = sum;
        for (int k = 0; k < 10 && !bad; k++) {
            const uint32_t what = rnd(8);
            if (what < 4) { Rows r; const uint64_t n = 30000; rows_new(&r, n, have, 1, k, 300); W5Op o; memset(&o, 0, sizeof o); o.op = W5OP_APPEND; o.in = r.c; o.ncols = 3; OK(vdb_change(d, "t", &o, 1, err, sizeof err)); rows_free(&r); have += (int64_t)n; sum += (int64_t)n * k; }
            else if (what == 4 && deep < 5) { snprintf(q, sizeof q, "p%d", deep); OK(vdb_savepoint(d, q, err, sizeof err)); h[deep] = have; s[deep++] = sum; }
            else if (what == 5 && deep) { deep = (int)rnd((uint32_t)deep); snprintf(q, sizeof q, "p%d", deep); OK(vdb_rollback(d, q, err, sizeof err)); have = h[deep]; sum = s[deep++]; }
            else if (what == 6 && have) { OK(run(d, "UPDATE t SET n = n + 1 WHERE id % 7 = 3")); sum += (have + 3) / 7; }
            else if (have) { IS(one(d, "SELECT sum(n) FROM t") == sum && one(d, "SELECT count(*) FROM t") == have, "within the transaction, turn %d step %d", turn, k); }
        }
        if (turn % 3 == 1) { OK(vdb_rollback(d, NULL, err, sizeof err)); have = h0; sum = s0; } else OK(vdb_commit(d, err, sizeof err));
        IS(one(d, "SELECT count(*) FROM t") == have && (!have || one(d, "SELECT sum(n) FROM t") == sum) && (!have || one(d, "SELECT count(DISTINCT id) FROM t") == have), "after turn %d: %lld rows, sum %lld wanted", turn, (long long)have, (long long)sum);
    }
    IS(!vdb_verify(d, NULL, NULL, err, sizeof err), "verify"); OK(vdb_close(d, err, sizeof err)); IS(!others("back", 1), "left over"); printf("  %lld rows\n", (long long)have);
}
/* ---- killed at any moment: every transaction is there as a whole or not at all, and what it left goes */
static void killed(void) {
    char f[900]; snprintf(f, sizeof f, "%s", in("x.vcol")); Vdb *d = enter(f); OK(run(d, "CREATE TABLE t (id bigint, n bigint, t text); CREATE TABLE b (k bigint)")); OK(vdb_wal(d, 1, err, sizeof err)); OK(vdb_close(d, err, sizeof err));
    volatile int64_t *done = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0); const double end = now() + secs * 2; int kills = 0, left = 0; done[0] = 0; fflush(stdout); int64_t from = 0;
    while (now() < end && !bad) {
        const pid_t c = fork();
        if (!c) {
            Vdb *b = enter(f); char q[200];
            for (int64_t k = from + 1;; k++) {
                if (vdb_begin(b, 0, err, sizeof err)) _exit(4);
                for (int z = 0; z < 4; z++) { Rows r; rows_new(&r, 15000, k * 100000 + z * 15000, 1, k, 400); W5Op o; memset(&o, 0, sizeof o); o.op = W5OP_APPEND; o.in = r.c; o.ncols = 3; if (vdb_change(b, "t", &o, 1, err, sizeof err)) { printf("FAIL change: %s\n", err); fflush(stdout); _exit(5); } rows_free(&r); }
                snprintf(q, sizeof q, "INSERT INTO b VALUES (%lld); DELETE FROM t WHERE n < %lld", (long long)k, (long long)k - 1);
                if (run(b, q) || vdb_commit(b, err, sizeof err)) { printf("FAIL commit: %s\n", err); fflush(stdout); _exit(6); }
                done[0] = k;
            }
        }
        usleep(30000 + rnd(1200000)); kill(c, SIGKILL); int st; waitpid(c, &st, 0); IS(WIFSIGNALED(st), "the writer ended by itself: %x", st); kills++; left += others("", 0) > 0;
        const int64_t k = done[0]; done[1] = 0; fflush(stdout);
        const pid_t see = fork(); if (see) { waitpid(see, &st, 0); IS(!st, "what is left is wrong"); from = done[0] = done[1]; continue; }      /* another program: only a new one looks at once for what dead ones have left */
        bad = 0; d = enter(f); const int64_t have = one(d, "SELECT count(*) FROM b"); char q[200]; IS(have == k || have == k + 1, "%lld transactions, %lld were confirmed", (long long)have, (long long)k);
        for (int64_t z = have > 1 ? have - 1 : 1; z <= have; z++) { snprintf(q, sizeof q, "SELECT count(*) FROM t WHERE n = %lld", (long long)z); const int64_t v = one(d, q); IS(v == 60000, "transaction %lld has %lld rows", (long long)z, (long long)v); }
        IS(one(d, "SELECT count(*) FROM t") == (have > 1 ? 120000 : have * 60000), "rows of others"); OK(run(d, "CREATE TABLE z (a int); INSERT INTO z VALUES (1); DROP TABLE z")); OK(vdb_close(d, err, sizeof err)); IS(!others("killed", 1), "what the killed one left is still there"); done[1] = have; fflush(stdout); _exit(bad != 0);
    }
    printf("  %d kills, %d left files, %lld transactions\n", kills, left, (long long)from);
}
/* ---- written anew while others work on it */
typedef struct { const char *f; volatile int stop; int64_t did; double longest; int kind; } Work;
static void *works(void *p) {
    Work *w = p; Vdb *d = enter(w->f); char q[200];
    while (!__atomic_load_n(&w->stop, __ATOMIC_ACQUIRE)) { const double t = now(); snprintf(q, sizeof q, w->kind ? "INSERT INTO t VALUES (%lld, 0, 'x')" : "UPDATE t SET n = n + 1 WHERE id = 77", 10000000ll + (long long)w->did); const int rc = run(d, q); if (rc == VU_E_CONFLICT) continue; if (rc) { bad++; printf("FAIL work: %s\n", err); fflush(stdout); break; } if (now() - t > w->longest) w->longest = now() - t; w->did++; usleep(2000); }
    (void)vdb_close(d, err, sizeof err); return NULL;
}
static void anew(void) {
    char f[900]; snprintf(f, sizeof f, "%s", in("a.vcol")); Vdb *d = enter(f); OK(run(d, "CREATE TABLE t (id bigint, n bigint, t text)")); OK(vdb_wal(d, 1, err, sizeof err)); Rows r; rows_new(&r, 200000, 0, 1, 0, 100); W5Op o; memset(&o, 0, sizeof o); o.op = W5OP_APPEND; o.in = r.c; o.ncols = 3; OK(vdb_change(d, "t", &o, 1, err, sizeof err));
    Work w[2] = {{f, 0, 0, 0, 0}, {f, 0, 0, 0, 1}}; pthread_t th[2]; for (int k = 0; k < 2; k++) pthread_create(&th[k], NULL, works, &w[k]);
    const double end = now() + secs; int turns = 0, busy = 0; int64_t raised = 0; double longest = 0;
    while (now() < end) { const int no = run(d, "UPDATE t SET n = n + 1 WHERE id >= 1000 AND id < 100000"); if (no && no != VU_E_CONFLICT) { IS(0, "update"); break; } raised += !no; const double t = now(); err[0] = 0; const int rc = cln_file(f, err, sizeof err); if (now() - t > longest) longest = now() - t; if (rc == VU_E_BUSY) busy++; else IS(!rc, "clean: %d", rc); turns++; }
    for (int k = 0; k < 2; k++) { __atomic_store_n(&w[k].stop, 1, __ATOMIC_RELEASE); pthread_join(th[k], NULL); }
    char q[200]; snprintf(q, sizeof q, "SELECT count(*) FROM t WHERE id >= 1000 AND id < 100000 AND n = %lld", (long long)raised); IS(one(d, q) == 99000, "rows that were raised %lld times", (long long)raised);
    IS(one(d, "SELECT n FROM t WHERE id = 77") == w[0].did, "the one row"); IS(one(d, "SELECT count(*) FROM t") == 200000 + w[1].did, "the new rows"); IS(!vdb_verify(d, NULL, NULL, err, sizeof err), "verify"); OK(vdb_close(d, err, sizeof err)); IS(!others("anew", 1), "left over");
    printf("  %d times written anew (%d busy), longest %.0f ms; meanwhile %lld and %lld commits, the longest took %.0f and %.0f ms\n", turns, busy, longest * 1e3, (long long)w[0].did, (long long)w[1].did, w[0].longest * 1e3, w[1].longest * 1e3); rows_free(&r);
}
/* a version is pushed: the working file is without its old values afterwards, the version has the new state, and a second push finds nothing new */
static int away(const char *p, const struct stat *st, int kind, struct FTW *w) { (void)st; (void)kind; (void)w; return remove(p); }
static void pushed(void) {
    nftw(in("vp.versions"), away, 16, FTW_DEPTH | FTW_PHYS); nftw(in("vd.versions"), away, 16, FTW_DEPTH | FTW_PHYS); unlink(in("Config.vcol"));      /* of an earlier run */
    for (int kind = 0; kind < 2; kind++) {
        char f[900], *at = NULL; snprintf(f, sizeof f, "%s", in(kind ? "vd.vcol" : "vp.vcol")); Rows r; W5Write w; w5_write_defaults(&w); rows_new(&r, 20000, 0, 1, 1, 40); Vdb *d = NULL;
        if (kind) { d = enter(f); OK(run(d, "CREATE TABLE t (id bigint, n bigint, t text)")); W5Op o; memset(&o, 0, sizeof o); o.op = W5OP_APPEND; o.in = r.c; o.ncols = 3; OK(vdb_change(d, "t", &o, 1, err, sizeof err)); OK(vdb_close(d, err, sizeof err)); }
        else OK(w5_write(f, r.c, 3, &w, err, sizeof err));
        rows_free(&r); Vvr *v = NULL; uint64_t no = 0; OK(vvr_init(f, &(VvrInit){.ecc = 0}, &v, err, sizeof err)); if (!v) return;
        OK(vvr_work(v, NULL, &at, err, sizeof err)); if (!at) return;
        if (kind) { d = enter(at); OK(run(d, "DELETE FROM t WHERE id < 5000")); IS(cln_waits(at, err, sizeof err) == 1, "nothing waits: the test tests nothing"); OK(vvr_commit(v, &(VvrCommit){.note = "fewer"}, &no, err, sizeof err)); IS(one(d, "SELECT count(*) FROM t") == 15000, "rows"); OK(vdb_close(d, err, sizeof err)); }
        else { w.purge = W5_PURGE_LATER; OK(w5_delete(at, 0, 5000, &w, err, sizeof err)); IS(cln_waits(at, err, sizeof err) == 1, "nothing waits: the test tests nothing"); OK(vvr_commit(v, &(VvrCommit){.note = "fewer"}, &no, err, sizeof err)); uint64_t n = 0; free(col(at, "id", &n)); IS(n == 15000, "%llu rows", (unsigned long long)n); }
        IS(!cln_waits(at, err, sizeof err), "%d: old values are still in the file: %s", kind, err); IS(vvr_commit(v, &(VvrCommit){.note = "again"}, &no, err, sizeof err) == 1, "%d: a version of nothing: %s", kind, err);
        free(at); vvr_close(v);
    }
}
/* the same for a plain file: a program adds rows and changes others while it is written anew */
static void fresh(void) {
    char f[900]; snprintf(f, sizeof f, "%s", in("f.vcol")); Rows r; W5Write w; w5_write_defaults(&w); const uint64_t m = 100000; rows_new(&r, m, 0, 1, 0, 60); OK(w5_write(f, r.c, 3, &w, err, sizeof err)); rows_free(&r);
    int64_t *seen = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0); fflush(stdout); const double end = now() + secs;
    const pid_t c = fork(); if (!c) { int no = 0; while (now() < end && !no) { Rows a; rows_new(&a, 20, 5000000, 1, -1, 60); no = w5_append(f, a.c, 3, &w, NULL, err, sizeof err); if (!no) seen[0] += 20; else printf("FAIL append: %s\n", err); rows_free(&a); uint64_t at[1] = {7}; rows_new(&a, 1, 7, 1, seen[1] + 1, 60); if (!no) { no = w5_update_rows(f, at, 1, a.c + 1, 2, &w, err, sizeof err); if (!no) seen[1]++; else printf("FAIL one row: %s\n", err); } rows_free(&a); fflush(stdout); usleep(3000); } _exit(no != 0); }
    int turns = 0, busy = 0; int64_t up = 0; uint64_t *at = malloc(m * 8); for (uint64_t k = 0; k < m / 2; k++) at[k] = 1000 + k;
    while (now() < end) { Rows u; rows_new(&u, m / 2, 0, 1, ++up, 60); err[0] = 0; IS(!w5_update_rows(f, at, m / 2, u.c + 1, 2, &w, err, sizeof err), "half of the rows"); rows_free(&u); err[0] = 0; const int rc = cln_file(f, err, sizeof err); if (rc == VU_E_BUSY) busy++; else IS(!rc, "clean: %d", rc); turns++; }
    int st; waitpid(c, &st, 0); IS(!st, "the other ended with %x", st); uint64_t n = 0, wrong = 0; int64_t *v = col(f, "n", &n); IS(v && n == m + (uint64_t)seen[0], "%llu rows, not %llu", (unsigned long long)n, (unsigned long long)(m + (uint64_t)seen[0]));
    for (uint64_t k = 0; v && k < n; k++) wrong += v[k] != (k >= m ? -1 : k == 7 ? seen[1] : k >= 1000 && k < 1000 + m / 2 ? up : 0);
    IS(!wrong, "%llu rows are wrong", (unsigned long long)wrong); free(v); free(at); IS(!others("fresh", 1), "left over");
    printf("  %d times written anew (%d busy) beside %lld additions and %lld changes\n", turns, busy, (long long)seen[0] / 20, (long long)seen[1]); munmap(seen, 4096);
}
/* ---- the power goes at any write of a commit: afterwards there is the old or the new state. The writes of the files of one database are recorded: into which file (by its inode), and what became of names */
enum { NAMES = 4, OBJ = 8192, S_WRITE = 0, S_FLUSH, S_SIZE, S_NAME, S_RENAME, S_GONE, S_FOLDER, S_TRY, S_SURE };
typedef struct { int kind, f, to; uint64_t at; size_t n; uint8_t *p; } Step;      /* f: the file; S_NAME: name `to` is file f from now on; S_RENAME: name f becomes name to; S_GONE: name f */
static Step *step; static size_t nstep; static volatile int tape; static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER; static ino_t node[OBJ]; static int nnode;
static const char *const ends[NAMES] = {"", ".wal", ".lock", ".wal.new"};
static void put(int kind, int f, int to, uint64_t at, const void *p, size_t n) { step = realloc(step, (nstep + 1) * sizeof *step); step[nstep] = (Step){kind, f, to, at, n, p ? malloc(n + 1) : NULL}; if (p) memcpy(step[nstep].p, p, n); nstep++; }
static char nameless[OBJ];                                               /* its last name is gone: only who has it open still writes to it, and a file with a name and this inode is a new one */
static volatile int faulty; static __thread int spared;               /* faulty: every so many-th flush of a data file fails */
/* the writes are caught in the place of the calls of the system, which only Linux allows in this way. Elsewhere the parts that need them are left out */
#if defined __linux__ && !defined C_NO_RECORD
#define RECORDS 1
static int which(const char *p) { const char *b = strrchr(p, '/'); if (!b || strncmp(b + 1, "w.vcol", 6)) return -1; for (int k = 0; k < NAMES; k++) if (!strcmp(b + 7, ends[k])) return k; return -1; }
static int known(const struct stat *st) { for (int k = nnode; k-- > 0;) if (node[k] == st->st_ino) return nameless[k] && st->st_nlink ? -1 : k; return -1; }
static int ours(const char *p) { const char *b = strrchr(p, '/'); return b && !strncmp(b + 1, "w.vcol", 6); }      /* also one with a name for the time being: it can take the place of the file */
static int added(ino_t i) { if (nnode == OBJ) { printf("FAIL too many files for the record\n"); bad++; tape = 0; return -1; } node[nnode] = i; nameless[nnode] = 0; return nnode++; }
static int object(int fd) {                                          /* -1: not one of them, -2: the folder. mu is held */
    struct stat st; if (syscall(SYS_fstat, fd, &st)) return -1;
    int k = known(&st); if (k >= 0) return k;
    char l[64], p[2000]; snprintf(l, sizeof l, "/proc/self/fd/%d", fd); const ssize_t n = readlink(l, p, sizeof p - 1); if (n < 0) return -1; p[n] = 0;
    if (!strcmp(p, dir)) return -2;
    if (!ours(p) || strstr(p, " (deleted)") || (k = added(st.st_ino)) < 0) return -1;
    const int w = which(p); if (w >= 0) put(S_NAME, k, w, 0, NULL, 0);
    return k;
}
/* the file with this name is gone: the next new file may get its inode */
static void forget(const char *p) { struct stat st; if (syscall(SYS_newfstatat, AT_FDCWD, p, &st, 0)) return; const int k = known(&st); if (k >= 0) nameless[k] = 1; }
#define TAPED(kind, at, p, n) do { if (tape) { pthread_mutex_lock(&mu); const int f_ = object(fd); if (f_ >= 0) put(kind, f_, 0, at, p, n); else if (f_ == -2 && kind == S_FLUSH) put(S_FOLDER, 0, 0, 0, NULL, 0); pthread_mutex_unlock(&mu); } } while (0)
ssize_t pwrite(int fd, const void *p, size_t n, off_t at) { const ssize_t r = syscall(SYS_pwrite64, fd, p, n, at); if (r > 0) TAPED(S_WRITE, (uint64_t)at, p, (size_t)r); return r; }
ssize_t write(int fd, const void *p, size_t n) { const off_t at = tape ? lseek(fd, 0, SEEK_CUR) : 0; const ssize_t r = syscall(SYS_write, fd, p, n); if (r > 0 && at >= 0) TAPED(S_WRITE, (uint64_t)at, p, (size_t)r); return r; }
static int fails(int fd) { static int no; char l[64], p[2000]; if (!faulty || spared) return 0; snprintf(l, sizeof l, "/proc/self/fd/%d", fd); const ssize_t n = readlink(l, p, sizeof p - 1); if (n < 5) return 0; p[n] = 0; if (strcmp(p + n - 5, ".vcol") || __atomic_add_fetch(&no, 1, __ATOMIC_RELAXED) % faulty) return 0; errno = EIO; return 1; }
int fsync(int fd) { if (fails(fd)) return -1; const int r = (int)syscall(SYS_fsync, fd); if (!r) TAPED(S_FLUSH, 0, NULL, 0); return r; }
int fdatasync(int fd) { const int r = (int)syscall(SYS_fdatasync, fd); if (!r) TAPED(S_FLUSH, 0, NULL, 0); return r; }
int ftruncate(int fd, off_t n) { const int r = (int)syscall(SYS_ftruncate, fd, n); if (!r) TAPED(S_SIZE, (uint64_t)n, NULL, 0); return r; }
int rename(const char *a, const char *b) {
    if (!tape || !ours(b)) return (int)syscall(SYS_renameat, AT_FDCWD, a, AT_FDCWD, b);
    pthread_mutex_lock(&mu); struct stat st; const int is = !syscall(SYS_newfstatat, AT_FDCWD, a, &st, 0), x = which(a), y = which(b); int k = is ? known(&st) : -1; forget(b);
    const int r = (int)syscall(SYS_renameat, AT_FDCWD, a, AT_FDCWD, b), e = errno;
    if (!r && y >= 0) {
        if (k < 0 && (k = added(st.st_ino)) >= 0) { uint8_t *p = malloc((size_t)st.st_size + 1); const int fd = open(b, O_RDONLY); const ssize_t n = fd < 0 ? 0 : syscall(SYS_pread64, fd, p, (size_t)st.st_size, 0); if (fd >= 0) close(fd); if (n > 0) put(S_WRITE, k, 0, 0, p, (size_t)n); free(p); }      /* never seen before: nobody flushed it either */
        if (x >= 0) put(S_RENAME, x, y, 0, NULL, 0); else if (k >= 0) put(S_NAME, k, y, 0, NULL, 0);
    }
    pthread_mutex_unlock(&mu); errno = e; return r;
}
int unlink(const char *a) {
    if (!tape || !ours(a)) return (int)syscall(SYS_unlinkat, AT_FDCWD, a, 0);
    pthread_mutex_lock(&mu); const int x = which(a); struct stat st; const int k = syscall(SYS_newfstatat, AT_FDCWD, a, &st, 0) ? -1 : known(&st);
    const int r = (int)syscall(SYS_unlinkat, AT_FDCWD, a, 0), e = errno; if (!r) { if (k >= 0) nameless[k] = 1; if (x >= 0) put(S_GONE, x, 0, 0, NULL, 0); }
    pthread_mutex_unlock(&mu); errno = e; return r;
}
#else
#define RECORDS 0
#endif
typedef struct { struct { uint8_t *p; size_t n; } f[OBJ]; int name[NAMES]; } Disk;
static void play(Disk *d, const Step *s, size_t most) {
    if (s->kind == S_NAME) { d->name[s->to] = s->f; return; }
    if (s->kind == S_RENAME) { d->name[s->to] = d->name[s->f]; d->name[s->f] = -1; return; }
    if (s->kind == S_GONE) { d->name[s->f] = -1; return; }
    if (s->kind != S_WRITE && s->kind != S_SIZE) return;
    uint8_t **p = &d->f[s->f].p; size_t *n = &d->f[s->f].n; const size_t m = s->n < most ? s->n : most, end = s->at + m; if (s->kind == S_WRITE && !m) return;
    if (end > *n || s->kind == S_SIZE) { *p = realloc(*p, end + 1); if (end > *n) memset(*p + *n, 0, end - *n); *n = end; }
    if (s->kind == S_WRITE) memcpy(*p + s->at, s->p, m);
}
static Disk copy(const Disk *d) { Disk c = *d; for (int k = 0; k < OBJ; k++) if (d->f[k].p) { c.f[k].p = malloc(d->f[k].n + 1); memcpy(c.f[k].p, d->f[k].p, d->f[k].n); } return c; }
static void drop(Disk *d) { for (int k = 0; k < OBJ; k++) free(d->f[k].p); }
static int64_t state(const char *f) {                                /* what a program finds that comes afterwards */
    VdbOpt o; memset(&o, 0, sizeof o); o.wait_ms = 5000; Vdb *d = NULL; err[0] = 0;
    if (vdb_open(f, &o, &d, err, sizeof err) || vdb_use(d, "main", err, sizeof err)) { if (d) { char e[100]; (void)vdb_close(d, e, sizeof e); } return -5; }
    const int64_t v = one(d, "SELECT sum(n) * 1000003 + count(*) FROM t"); char e[200]; const int no = vdb_verify(d, NULL, NULL, e, sizeof e) != 0; (void)vdb_close(d, e, sizeof e); return no ? -6 : v;
}
/* by a new program: this one remembers which parts of a log it has checked already (vw_seen), and no program outlives a power cut */
static int64_t anew_state(const char *f) {
    static struct { int64_t v; char why[900]; } *said;
    if (!said) said = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    said->v = -9; said->why[0] = 0; fflush(stdout); const pid_t c = fork(); if (!c) { said->v = state(f); snprintf(said->why, sizeof said->why, "%s", err); fflush(stdout); _exit(0); }
    int st; waitpid(c, &st, 0); snprintf(err, sizeof err, "%s", said->why); return st ? -8 : said->v;
}
static int meta(const Step *s) { return s->kind == S_NAME || s->kind == S_RENAME || s->kind == S_GONE; }
static void power(void) {
    int cases = 0, wrong = 0, turn = 0; const double end = now() + secs * 4; char f[900], g[NAMES][900]; snprintf(f, sizeof f, "%s", in("w.vcol")); for (int k = 0; k < NAMES; k++) snprintf(g[k], 900, "%s%s", in("v.vcol"), ends[k]);
    for (; now() < end && wrong < 3 && !bad; turn++) {
        Vdb *d = enter(f); if (!turn) OK(run(d, "CREATE TABLE t (id bigint, n bigint, t text); INSERT INTO t SELECT g, 1, 'a' || g FROM generate_series(1, 5000) g"));
        OK(vdb_wal(d, turn % 2, err, sizeof err)); const int64_t a = one(d, "SELECT sum(n) * 1000003 + count(*) FROM t");
        Disk was; memset(&was, 0, sizeof was); nnode = 0; memset(nameless, 0, sizeof nameless); for (size_t k = 0; k < nstep; k++) free(step[k].p); nstep = 0;
        for (int k = 0; k < NAMES; k++) { char p[900]; struct stat st; snprintf(p, sizeof p, "%s%s", f, ends[k]); was.name[k] = -1; FILE *h = fopen(p, "rb"); if (!h) continue; fstat(fileno(h), &st); node[nnode] = st.st_ino; was.f[nnode].p = malloc((size_t)st.st_size + 1); was.f[nnode].n = fread(was.f[nnode].p, 1, (size_t)st.st_size, h); fclose(h); was.name[k] = nnode++; }
        tape = 1; OK(vdb_begin(d, 0, err, sizeof err)); OK(run(d, "UPDATE t SET n = n + 1 WHERE id % 3 = 1")); const int large = turn % 6 == 5;
        for (int z = 0; z < 3; z++) { Rows r; const uint64_t m = turn % 3 ? 3000 : 40; rows_new(&r, m, 100000 * (turn + 1) + z * 6000, 1, z, large ? 2200 : 30); W5Op o; memset(&o, 0, sizeof o); o.op = W5OP_APPEND; o.in = r.c; o.ncols = 3; OK(vdb_change(d, "t", &o, 1, err, sizeof err)); rows_free(&r); }
        if (turn > 2) OK(run(d, "DELETE FROM t WHERE id > 90000 AND id % 2 = 0"));
        OK(vdb_commit(d, err, sizeof err)); tape = 0; const int64_t b = one(d, "SELECT sum(n) * 1000003 + count(*) FROM t");
        Disk done = copy(&was); char *sure = calloc(1, nstep + 1); size_t *ord = malloc((nstep + 1) * sizeof *ord);
        for (size_t k = 0; k <= nstep && wrong < 3; k++) {
            if (k < nstep && step[k].kind != S_FLUSH && step[k].kind != S_FOLDER) continue;
            for (int c = 0; c < 4; c++) {                            /* of the writes that no flush has covered yet any may have come, in any order, torn at 512 bytes. Names change in their order */
                Disk t = copy(&done); size_t n = 0; for (size_t z = 0; z < k; z++) if (!sure[z]) ord[n++] = z;
                uint32_t names = 0; for (size_t z = 0; z < n; z++) names += (uint32_t)meta(&step[ord[z]]);
                names = c ? rnd(names + 1) : names; for (size_t z = 0; z < n; z++) if (meta(&step[ord[z]]) && names) { play(&t, &step[ord[z]], 0); names--; }
                if (c) for (size_t z = n; z > 1; z--) { const size_t y = rnd((uint32_t)z), x = ord[y]; ord[y] = ord[z - 1]; ord[z - 1] = x; }
                for (size_t z = 0; z < n; z++) { const Step *q = &step[ord[z]]; if (!meta(q) && (!c || rnd(5) < 3)) play(&t, q, !c || rnd(2) ? SIZE_MAX : (size_t)rnd((uint32_t)(q->n / 512 + 1)) * 512); }
                for (int z = 0; z < NAMES; z++) { unlink(g[z]); if (t.name[z] < 0) continue; FILE *h = fopen(g[z], "wb"); if (h) { if (t.f[t.name[z]].n) fwrite(t.f[t.name[z]].p, 1, t.f[t.name[z]].n, h); fclose(h); } }
                const int64_t v = anew_state(g[0]); cases++;
                if (v != a && v != b) { wrong++; for (size_t z = 0; wrong == 1 && z < nstep; z++) { static const char *const w[] = {"write", "flush", "size", "is", "renamed to", "gone", "folder flushed"}; const Step *q = &step[z]; printf("    %zu: %s%d %s %d, %llu + %zu%s\n", z, meta(q) && q->kind != S_NAME ? "name " : "file ", q->f, w[q->kind], q->to, (unsigned long long)q->at, q->n, sure[z] ? ", sure" : ""); } printf("  turn %d, step %zu of %zu, try %d: %lld, not %lld or %lld: %s\n", turn, k, nstep, c, (long long)v, (long long)a, (long long)b, err); }
                else if (k == nstep && !c && v != b) { wrong++; printf("  turn %d: a commit that was confirmed is gone\n", turn); }
                drop(&t);
            }
            for (size_t z = 0; k < nstep && z < k; z++) if (!sure[z] && (step[k].kind == S_FOLDER ? meta(&step[z]) : !meta(&step[z]) && step[z].f == step[k].f)) { play(&done, &step[z], SIZE_MAX); sure[z] = 1; }      /* a flush is of one file only */
        }
        free(sure); free(ord); drop(&was); drop(&done); OK(vdb_close(d, err, sizeof err));
    }
    IS(!wrong && cases > 100, "%d of %d power cuts left neither the old nor the new state", wrong, cases); printf("  %d power cuts in %d commits\n", cases, turn);
}
/* ---- many threads commit to one file at the same time: without a log they share their flushes, and a plain file is flushed after its lock is free. Every thread has a row of its own and raises it by one */
enum { CROWD = 12 };
static char crowd_f[900]; static int crowd_end; static int crowd_plain, crowd_faults; static int64_t *crowd_sure, *crowd_try;      /* of each row: what was confirmed, what was begun */
static void crowd_mark(int kind, int who, int64_t v) { pthread_mutex_lock(&mu); if (tape) put(kind, who, 0, (uint64_t)v, NULL, 0); pthread_mutex_unlock(&mu); }
static int crowd_q(Vdb *d, const char *q, char *e, size_t n) { VdbResult *r = NULL; const char *rest = NULL; const int no = vdb_exec(d, q, NULL, 0, &rest, &r, e, n); vdb_result_free(r); return no; }
static void *crowd_one(void *who) {
    const int me = (int)(intptr_t)who; char e[500] = "", q[300]; Vdb *d = NULL; uint64_t dice = seed + (uint64_t)me * 7919; W5Write w; w5_write_defaults(&w); w.purge = W5_PURGE_LATER;
    if (!crowd_plain) { VdbOpt o; memset(&o, 0, sizeof o); o.wait_ms = 60000; if (vdb_open(crowd_f, &o, &d, e, sizeof e) || vdb_use(d, "main", e, sizeof e)) { printf("FAIL open: %s\n", e); __atomic_add_fetch(&bad, 1, __ATOMIC_RELAXED); return NULL; } }
    while (!__atomic_load_n(&crowd_end, __ATOMIC_RELAXED)) {
        const int64_t to = crowd_sure[me] + 1; dice = dice * 6364136223846793005ull + 1442695040888963407ull; const int how = (int)(dice >> 33) % 8; int no; e[0] = 0;
        crowd_try[me] = to; crowd_mark(S_TRY, me, to);
        if (crowd_plain) {
            const uint64_t at = (uint64_t)me; int64_t v = to; W5In c; memset(&c, 0, sizeof c); c.name = (const uint8_t *)"n"; c.name_len = 1; c.rows = 1; c.kind = W5I_NUMBERS; c.nk = 'i'; c.nw = 8; c.values = (const uint8_t *)&v;
            no = w5_update_rows(crowd_f, &at, 1, &c, 1, &w, e, sizeof e);
        } else {
            snprintf(q, sizeof q, "UPDATE t SET n = %lld WHERE id = %d", (long long)to, me);
            if (how < 4) no = crowd_q(d, q, e, sizeof e);
            else {                                                    /* a transaction, now and then taken back first */
                if (how == 7) { (void)vdb_begin(d, 0, e, sizeof e); (void)crowd_q(d, "UPDATE t SET n = -5 WHERE id >= 0", e, sizeof e); (void)vdb_rollback(d, NULL, e, sizeof e); }
                e[0] = 0; no = vdb_begin(d, how == 6, e, sizeof e); if (!no) no = crowd_q(d, q, e, sizeof e); if (!no) no = vdb_commit(d, e, sizeof e);
                if (no) { char x[300]; (void)vdb_rollback(d, NULL, x, sizeof x); }
            }
        }
        if (!no) { crowd_mark(S_SURE, me, to); __atomic_store_n(&crowd_sure[me], to, __ATOMIC_SEQ_CST); }
        else if (!crowd_faults && no != VU_E_CONFLICT) { printf("FAIL thread %d: %d %s\n", me, no, e); fflush(stdout); __atomic_add_fetch(&bad, 1, __ATOMIC_RELAXED); break; }
        else if (crowd_faults && crowd_plain) { spared = 1; uint64_t n = 0; int64_t *v = col(crowd_f, "n", &n); if (v && n > (uint64_t)me) crowd_sure[me] = v[me]; free(v); spared = 0; }      /* it can be there after such an error */
    }
    if (d) (void)vdb_close(d, e, sizeof e);
    return NULL;
}
static int crowd_state(const char *f, int64_t v[CROWD]) {             /* 0, or it cannot be read */
    if (crowd_plain) { uint64_t n = 0; int64_t *c = col(f, "n", &n); const int no = !c || n != CROWD; if (!no) memcpy(v, c, CROWD * 8); free(c); return no; }
    VdbOpt o; memset(&o, 0, sizeof o); o.wait_ms = 5000; Vdb *d = NULL; char q[200]; err[0] = 0; int no = vdb_open(f, &o, &d, err, sizeof err) || vdb_use(d, "main", err, sizeof err);
    for (int k = 0; k < CROWD && !no; k++) { snprintf(q, sizeof q, "SELECT n FROM t WHERE id = %d", k); v[k] = one(d, q); }
    if (!no) no = vdb_verify(d, NULL, NULL, err, sizeof err);
    if (d) { char e[200]; (void)vdb_close(d, e, sizeof e); }
    return no;
}
static void crowd_new(const char *name, int is_plain) {
    snprintf(crowd_f, sizeof crowd_f, "%s", in(name)); crowd_plain = is_plain; crowd_end = 0;
    if (!crowd_sure) { crowd_sure = mmap(NULL, 1 << 16, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0); crowd_try = crowd_sure + 1024; }
    memset(crowd_sure, 0, 1 << 16); unlink(crowd_f);
    if (is_plain) { Rows r; rows_new(&r, CROWD, 0, 1, 0, 20); W5Write w; w5_write_defaults(&w); OK(w5_write(crowd_f, r.c, 3, &w, err, sizeof err)); rows_free(&r); }
    else { Vdb *d = enter(crowd_f); char q[300]; snprintf(q, sizeof q, "CREATE TABLE t (id bigint, n bigint, t text); INSERT INTO t SELECT g, 0, 'a' || g FROM generate_series(0, %d) g", CROWD - 1); OK(run(d, q)); OK(vdb_close(d, err, sizeof err)); }
}
/* somebody who only reads meanwhile: what was seen once never goes back, also not when the flush of that commit fails */
static void *crowd_look(void *back) {
    int64_t seen[CROWD] = {0}; char e[500] = "", q[200]; VdbOpt o; memset(&o, 0, sizeof o); o.wait_ms = 60000; Vdb *d = NULL; spared = 1;
    if (vdb_open(crowd_f, &o, &d, e, sizeof e) || vdb_use(d, "main", e, sizeof e)) { printf("FAIL open to look: %s\n", e); __atomic_add_fetch(&bad, 1, __ATOMIC_RELAXED); return NULL; }
    for (uint32_t k = 0; !__atomic_load_n(&crowd_end, __ATOMIC_RELAXED); k = (k + 1) % CROWD) { snprintf(q, sizeof q, "SELECT n FROM t WHERE id = %u", k); const int64_t v = one(d, q); if (v < seen[k]) ++*(int *)back; else seen[k] = v; }
    vdb_close(d, e, sizeof e); return NULL;
}
static void crowd_threads(int n) { pthread_t t[CROWD]; for (int k = 0; k < n; k++) pthread_create(&t[k], NULL, crowd_one, (void *)(intptr_t)k); const double end = now() + secs; while (now() < end) usleep(20000); __atomic_store_n(&crowd_end, 1, __ATOMIC_RELAXED); for (int k = 0; k < n; k++) pthread_join(t[k], NULL); }
static void crowd_right(const char *what, int exact) {
    int64_t v[CROWD] = {0}, sum = 0; int wrong = 0; IS(!crowd_state(crowd_f, v), "%s: %s", what, err);
    for (int k = 0; k < CROWD; k++) { sum += crowd_sure[k]; if (v[k] < crowd_sure[k] || v[k] > (exact ? crowd_sure[k] : crowd_try[k])) { wrong++; printf("  row %d: %lld, confirmed %lld, begun %lld\n", k, (long long)v[k], (long long)crowd_sure[k], (long long)crowd_try[k]); } }
    IS(!wrong, "%s: %d rows are wrong", what, wrong); printf("  %s: %lld commits\n", what, (long long)sum); IS(sum > 0, "nothing was done");
}
static void crowd(void) {
    crowd_new("cd.vcol", 0); crowd_threads(CROWD); crowd_right("database", 1); IS(!others("cd", 1), "left over");
    crowd_new("cp.vcol", 1); crowd_threads(CROWD); crowd_right("plain", 1);
}
/* programs with threads, killed one after the other while others go on. Two programs never raise the same row */
static void crowdkill(void) {
    for (int kind = 0; kind < 2; kind++) {
        crowd_new(kind ? "kp.vcol" : "kd.vcol", kind); fflush(stdout); pid_t c[3]; const double end = now() + secs; int kills = 0;
#define START(p) do { fflush(stdout); if (!(c[p] = fork())) { pthread_t t[4]; for (int k = 0; k < 4; k++) pthread_create(&t[k], NULL, crowd_one, (void *)(intptr_t)(p * 4 + k)); while (getppid() != 1 && now() < end + 0.2) usleep(5000); __atomic_store_n(&crowd_end, 1, __ATOMIC_RELAXED); for (int k = 0; k < 4; k++) pthread_join(t[k], NULL); fflush(stdout); _exit(bad != 0); } } while (0)
        for (int p = 0; p < 3; p++) START(p);
        while (now() < end) {
            usleep(60000 + rnd(200000)); const int p = (int)rnd(3); int st; kill(c[p], SIGKILL); waitpid(c[p], &st, 0); kills++; int64_t v[CROWD];
            IS(!crowd_state(crowd_f, v), "after a kill: %s", err); for (int k = 0; k < 4; k++) { const int z = p * 4 + k; IS(v[z] >= crowd_sure[z] && v[z] <= crowd_try[z], "row %d: %lld, confirmed %lld, begun %lld", z, (long long)v[z], (long long)crowd_sure[z], (long long)crowd_try[z]); crowd_sure[z] = v[z]; }
            START(p);
        }
        for (int p = 0; p < 3; p++) { int st; waitpid(c[p], &st, 0); IS(!st, "a program ended with %x", st); }
        printf("  %d kills\n", kills); crowd_right(kind ? "plain" : "database", 1);
    }
}
/* a disk that cannot flush now and then: who was told of an error has nothing in a database, and who was told of none has all of it */
static void crowdfaults(void) {
    crowd_faults = 1;
    for (int kind = 0; kind < 2; kind++) { crowd_new(kind ? "fp.vcol" : "fd.vcol", kind); faulty = 13; int back = 0; pthread_t look; if (!kind) pthread_create(&look, NULL, crowd_look, &back);
        crowd_threads(CROWD); if (!kind) pthread_join(look, NULL); faulty = 0; IS(!back, "%d times a reader saw a commit that was taken back", back); crowd_right(kind ? "plain" : "database", !kind); }
    crowd_faults = 0;
}
/* A flush of a file that is new or has another name keeps its name as well, and all names before: so do ext4, XFS and Btrfs, though POSIX does not ask for it (path.lock is made
 * anew by the first writer, and a plain file that is written again takes the place of the old one).
 * The power goes while they share: what was confirmed until then is there, and nothing that nobody has begun */
static void crowdpower(void) {
    int cases = 0, wrong = 0, commits = 0, mended = 0; static int64_t *said; if (!said) said = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    char g[NAMES][900]; for (int k = 0; k < NAMES; k++) snprintf(g[k], 900, "%s%s", in("v.vcol"), ends[k]);
    const double was_secs = secs;
    for (int kind = 0; kind < 2; kind++) {
        crowd_new("w.vcol", kind); Disk done; memset(&done, 0, sizeof done); nnode = 0; memset(nameless, 0, sizeof nameless); for (size_t k = 0; k < nstep; k++) free(step[k].p); nstep = 0; memset(done.name, -1, sizeof done.name);
        { struct stat st; FILE *h = fopen(crowd_f, "rb"); fstat(fileno(h), &st); node[0] = st.st_ino; done.f[0].p = malloc((size_t)st.st_size + 1); done.f[0].n = fread(done.f[0].p, 1, (size_t)st.st_size, h); fclose(h); done.name[0] = 0; nnode = 1; }
        secs = 0.7; tape = 1; crowd_threads(CROWD); tape = 0; secs = was_secs;
        int64_t low[CROWD] = {0}, high[CROWD] = {0}; char *sure = calloc(1, nstep + 1); size_t *ord = malloc((nstep + 1) * sizeof *ord); size_t from = 0; int *of = malloc((nstep + 1) * sizeof *of), now_is[NAMES] = {0, -1, -1, -1};
        const double end = now() + secs * 2; const uint32_t each = 1 + (uint32_t)(nstep / (size_t)(60 * secs + 1));
        for (size_t k = 0; k <= nstep && wrong < 3 && now() < end * 1.0 + 60; k++) {
            if (k && step[k - 1].kind == S_TRY) high[step[k - 1].f] = (int64_t)step[k - 1].at;
            if (k && step[k - 1].kind == S_SURE) { low[step[k - 1].f] = (int64_t)step[k - 1].at; commits++; }
            if (k == nstep || !rnd(each)) {
                Disk t = copy(&done); size_t n = 0; for (size_t z = from; z < k; z++) if (!sure[z] && step[z].kind != S_TRY && step[z].kind != S_SURE && step[z].kind != S_FLUSH && step[z].kind != S_FOLDER) ord[n++] = z;
                uint32_t names = 0; for (size_t z = 0; z < n; z++) names += (uint32_t)meta(&step[ord[z]]);
                names = rnd(names + 1); for (size_t z = 0; z < n; z++) if (meta(&step[ord[z]]) && names) { play(&t, &step[ord[z]], 0); names--; }
                if (rnd(2)) for (size_t z = n; z > 1; z--) { const size_t y = rnd((uint32_t)z), x = ord[y]; ord[y] = ord[z - 1]; ord[z - 1] = x; }
                for (size_t z = 0; z < n; z++) { const Step *q = &step[ord[z]]; if (!meta(q) && rnd(5) < 3) play(&t, q, rnd(2) ? SIZE_MAX : (size_t)rnd((uint32_t)(q->n / 512 + 1)) * 512); }
                for (int z = 0; z < NAMES; z++) { unlink(g[z]); if (t.name[z] < 0) continue; FILE *h = fopen(g[z], "wb"); if (h) { if (t.f[t.name[z]].n) fwrite(t.f[t.name[z]].p, 1, t.f[t.name[z]].n, h); fclose(h); } }
                { uint8_t b[32]; const int fd = open(g[2], O_RDWR); if (fd >= 0 && pread(fd, b, 32, 0) == 32 && !memcmp(b, "VNP1", 4)) { uint32_t w; memcpy(&w, b + 28, 4); if (w == (uint32_t)crc32(0, b, 28)) { b[5] ^= 0x55; w = (uint32_t)crc32(0, b, 28); memcpy(b + 28, &w, 4); (void)!pwrite(fd, b, 32, 0); } } if (fd >= 0) close(fd); }      /* the computer was started anew: the mark knows its start */
                if (getenv("KEEP")) { char q[4000]; snprintf(q, sizeof q, "rm -f '%s/before.vcol'*; for z in '' .lock .wal; do [ -e '%s/v.vcol'$z ] && cp '%s/v.vcol'$z '%s/before.vcol'$z; done; true", dir, dir, dir, dir); (void)!system(q); }
                memset(said, 0xff, 4096); fflush(stdout); const pid_t c = fork(); if (!c) { int64_t v[CROWD]; int no = crowd_state(g[0], v); if (no && kind) { char how[600]; uint64_t cut = 0; said[200] = 1; no = w5box_repair(g[0], 1, NULL, how, sizeof how, &cut, err, sizeof err) < 0 || crowd_state(g[0], v); }      /* of a plain file nothing says where it was whole: repair looks for it */
                    if (!no) memcpy(said + 1, v, sizeof v);
                    said[0] = no; snprintf((char *)(said + 100), 900, "%s", err); fflush(stdout); _exit(0); }
                int st; waitpid(c, &st, 0); cases++; mended += said[200] == 1; int off = st || said[0]; for (int z = 0; z < CROWD && !off; z++) off = said[1 + z] < low[z] || said[1 + z] > high[z];
                if (off) { wrong++; if (wrong == 1 && getenv("KEEP")) { char q[4000]; snprintf(q, sizeof q, "mkdir -p '%s/kept'; cp '%s/before.vcol'* '%s/kept/'", dir, dir, dir); (void)!system(q); } printf("  %s, step %zu of %zu: state %x %lld %s\n", kind ? "plain" : "database", k, nstep, st, (long long)said[0], (char *)(said + 100)); for (int z = 0; z < CROWD; z++) printf("    row %d: %lld, confirmed %lld, begun %lld\n", z, (long long)said[1 + z], (long long)low[z], (long long)high[z]); }
                if (off && wrong == 1) for (size_t z = 0; z < k; z++) { static const char *const w[] = {"write", "flush", "size", "is", "renamed to", "gone", "folder flushed", "try", "sure"}; const Step *q = &step[z]; size_t same = 0; while (q->p && same < q->n && !q->p[same]) same++; printf("    %zu: %s %d %s at %llu, %zu bytes%s%s\n", z, w[q->kind], q->f, q->kind == S_NAME || q->kind == S_RENAME ? ends[q->to] : "", (unsigned long long)q->at, q->n, q->p && same == q->n ? " zeros" : "", sure[z] ? " sure" : ""); }
                drop(&t);
            }
            if (k < nstep) { const Step *q = &step[k]; of[k] = q->kind == S_RENAME ? now_is[q->f] : q->f; if (q->kind == S_NAME) now_is[q->to] = q->f; if (q->kind == S_RENAME) { now_is[q->to] = now_is[q->f]; now_is[q->f] = -1; } }
            size_t names_to = 0; if (k < nstep && step[k].kind == S_FLUSH) for (size_t z = from; z < k; z++) if (!sure[z] && (step[z].kind == S_NAME || step[z].kind == S_RENAME) && of[z] == step[k].f) names_to = z + 1;
            if (k < nstep && (step[k].kind == S_FLUSH || step[k].kind == S_FOLDER)) for (size_t z = from; z < k; z++) if (!sure[z] && (meta(&step[z]) ? step[k].kind == S_FOLDER || z < names_to : step[k].kind == S_FLUSH && step[z].f == step[k].f && (step[z].kind == S_WRITE || step[z].kind == S_SIZE))) { play(&done, &step[z], SIZE_MAX); sure[z] = 1; }
        }
        free(sure); free(ord); free(of); drop(&done);
    }
    IS(!wrong && cases > 50, "%d of %d power cuts are wrong", wrong, cases); printf("  %d power cuts, %d commits, %d plain files repaired\n", cases, commits, mended);
}
int main(int n, char **a) {
    if (n < 3) return 2;
    mkdir(a[1], 0700); char *whole = realpath(a[1], NULL); if (!whole || strlen(whole) >= sizeof dir) return 2;
    memcpy(dir, whole, strlen(whole) + 1); free(whole);
    if (n > 3) secs = atof(a[3]);
    if (n > 4) seed = strtoull(a[4], NULL, 10) | 1;
#define PART(x) if (!strcmp(a[2], #x) || !strcmp(a[2], "all")) { const double t = now(); x(); printf("%s: %.1f s\n", #x, now() - t); fflush(stdout); }
#define PART_RECORDED(x) if (RECORDS) { PART(x) } else if (!strcmp(a[2], #x) || !strcmp(a[2], "all")) printf("%s: only on Linux\n", #x);
    PART(plain) PART(keys) PART(db) PART(wal) PART(parts) PART(hidden) PART(big) PART(back) PART(killed) PART(anew) PART(fresh) PART(pushed) PART_RECORDED(power)
    PART(crowd) PART(crowdkill) PART_RECORDED(crowdfaults) PART_RECORDED(crowdpower)
    printf("late: %d checks, %d mistakes\n", all, bad); return bad != 0;
}
