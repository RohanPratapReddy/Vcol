/* sys.c: logging, audit trail, crash reports, the channel between processes, replication. sys [name of a part, or handles:log ...]. Not for Windows: it needs fork */
#include "../backend/vcol.h"
#include "../backend/db/db.h"
#include "../backend/db/nosql/nosql.h"
#include "../backend/logging/logging.h"
#include "../backend/logging/audit/audit.h"
#include "../backend/logging/crash/crash.h"
#include "../backend/utils/sys/sys.h"
#include "../backend/utils/replication/replication.h"
#include "companion.h"
#include <dirent.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/resource.h>
#include <fcntl.h>
#include <poll.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static char dir[600], e[600];
static int failed;
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + 1e-9 * (double)t.tv_nsec; }
#define CHECK(x, ...) do { if (!(x)) { printf("    FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); failed++; } } while (0)
static const char *at(const char *name) { static _Thread_local char b[4][800]; static _Thread_local int k; k = (k + 1) & 3; snprintf(b[k], sizeof b[k], "%s/%s", dir, name); return b[k]; }
static char *slurp(const char *p, size_t *n) {
    FILE *f = fopen(p, "rb"); if (!f) return NULL;
    size_t have = 0, cap = 1 << 16; char *b = malloc(cap + 1);
    for (size_t k; (k = fread(b + have, 1, cap - have, f)) > 0;) if ((have += k) == cap) b = realloc(b, (cap *= 2) + 1);
    fclose(f); b[have] = 0; if (n) *n = have; return b;
}
static uint64_t lines_with(const char *t, const char *word) { uint64_t n = 0; for (const char *p = t; p && (p = strstr(p, word)); p += strlen(word)) n++; return n; }
static char *all_logs(const char *d, int *files) {                   /* every .log file of a folder, one behind the other */
    DIR *x = opendir(d); struct dirent *f; char *all = calloc(1, 1); size_t n = 0; if (files) *files = 0;
    while (x && (f = readdir(x))) { size_t m; char p[1200]; if (!strstr(f->d_name, ".log")) continue; if (files) ++*files; if (strstr(f->d_name, ".zst")) continue; snprintf(p, sizeof p, "%s/%s", d, f->d_name); char *b = slurp(p, &m); if (!b) continue; all = realloc(all, n + m + 1); memcpy(all + n, b, m + 1); n += m; free(b); }
    if (x) closedir(x);
    return all;
}
static int write_table(const char *p, int64_t v) {
    W5In c = {.name = (const uint8_t *)"v", .name_len = 1, .rows = 1, .kind = W5I_NUMBERS, .values = &v, .nk = 'i', .nw = 8};
    W5Write w; w5_write_defaults(&w); return w5_write(p, &c, 1, &w, e, sizeof e);
}
/* ---------------- the log */
typedef struct { uint64_t n, bad; int slow, fail; char last[64]; } Got;
static int taken(void *x, const vcol_log_record *const *r, uint32_t n) { Got *g = x; for (uint32_t k = 0; k < n; k++) { char t[8192]; if (vcol_log_format(r[k], VCOL_FMT_JSON, 0, t, sizeof t) <= 0) g->bad++; g->n++; snprintf(g->last, sizeof g->last, "%.*s", (int)(r[k]->msg_len < 60 ? r[k]->msg_len : 60), r[k]->text); } if (g->slow) usleep((useconds_t)g->slow); return g->fail; }
static void *talk(void *x) { int me = (int)(intptr_t)x; for (int k = 0; k < 20000; k++) VCOL_LOG_INFO(VCOL_SUB_WAL, "thread %d says %d", me, k); return NULL; }
static void part_log_threads(void) {                                 /* nothing is lost without being counted, nothing is torn */
    vcol_log_config c = {.size = sizeof c, .no_env = 1, .dir = at("threads"), .queue_slots = 4096};
    vcol_metrics m = {.size = sizeof m}, b = {.size = sizeof b};
    mkdir(at("threads"), 0755); vcol_log_metrics_get(&b);
    CHECK(!vcol_log_init(&c, e, sizeof e), "init: %s", e);
    CHECK(vcol_log_init(&c, e, sizeof e) == VU_E_EXISTS, "a second init was not refused");
    pthread_t t[6]; for (int k = 0; k < 6; k++) pthread_create(&t[k], NULL, talk, (void *)(intptr_t)k);
    for (int k = 0; k < 6; k++) pthread_join(t[k], NULL);
    CHECK(!vcol_log_flush(20000), "flush");
    vcol_log_metrics_get(&m); vcol_log_shutdown();
    char *s = all_logs(at("threads"), NULL); uint64_t said = lines_with(s, " says "), gone = m.dropped_full - b.dropped_full;
    CHECK(said + gone == 120000, "%llu written and %llu counted as dropped of 120000", (unsigned long long)said, (unsigned long long)gone);
    printf("    %llu of 120000 records written, %llu dropped and counted\n", (unsigned long long)said, (unsigned long long)gone);
    free(s);
}
static void part_log_outputs(void) {
    vcol_log_config c = {.size = sizeof c, .no_env = 1, .no_output = 1}; Got g = {0}, f = {.fail = 1};
    CHECK(!vcol_log_init(&c, e, sizeof e) && !vcol_log_to_callback("mine", taken, NULL, &g, VCOL_LVL_TRACE, e, sizeof e) && !vcol_log_to_callback("fails", taken, NULL, &f, VCOL_LVL_TRACE, e, sizeof e), "%s", e);
    CHECK(vcol_log_to_callback("mine", taken, NULL, &g, 0, e, sizeof e) == VU_E_EXISTS, "a name was taken twice");
    mkdir(at("out"), 0755);
    CHECK(!vcol_log_to_dir(at("out"), 0, VCOL_FMT_JSON, e, sizeof e), "dir: %s", e);
    CHECK(!vcol_log_to_database(at("logs.vcol"), VDB_SQL, 0, e, sizeof e), "database: %s", e);
    int s = socket(AF_INET, SOCK_DGRAM, 0); struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)}; socklen_t al = sizeof a;
    CHECK(!bind(s, (void *)&a, sizeof a) && !getsockname(s, (void *)&a, &al), "bind");
    CHECK(!vcol_log_to_socket("127.0.0.1", ntohs(a.sin_port), 0, 0, VCOL_FMT_JSON, e, sizeof e), "socket: %s", e);
    CHECK(!vcol_log_levels("info,wal=trace,sql=off", e, sizeof e) && vcol_log_levels("wal=loud", e, sizeof e), "levels");
    VCOL_LOG_TRACE(VCOL_SUB_WAL, "a \"quoted\" text\nwith %s and \x01", "Gr\u00fc\u00dfe");
    VCOL_LOG_FATAL(VCOL_SUB_SQL, "this is off");
    vcol_kv kv[3] = {{"n", VCOL_KV_U64, {.u = UINT64_MAX}}, {"path", VCOL_KV_NAME, {.s = "/x/y"}}, {"d", VCOL_KV_NAME, {.s = NULL}}};
    vcol_log_fields(VCOL_LVL_WARN, VCOL_SUB_READER, "fields", kv, 3);
    char big[20000]; memset(big, 'x', sizeof big - 1); big[sizeof big - 1] = 0; VCOL_LOG_ERROR(VCOL_SUB_READER, "%s", big);
    for (int k = 0; k < 50; k++) VCOL_LOG_WARN(VCOL_SUB_READER, "again and again");
    CHECK(!vcol_log_flush(10000), "flush");
    CHECK(g.n >= 8 && g.n < 20 && !g.bad, "%llu records, %llu could not be written as text", (unsigned long long)g.n, (unsigned long long)g.bad);
    char net[65536]; ssize_t got = recv(s, net, sizeof net - 1, MSG_DONTWAIT); CHECK(got > 0 && net[0] == '{', "nothing came through the socket"); close(s);
    CHECK(!vcol_log_remove("mine") && vcol_log_remove("mine") == VU_E_NOTFOUND, "remove");
    vcol_log_shutdown();
    char *t = all_logs(at("out"), NULL);
    CHECK(strstr(t, "a \\\"quoted\\\" text\\nwith Gr\u00fc\u00dfe") && !strstr(t, "this is off") && strstr(t, "18446744073709551615"), "the file has not what was logged: %.600s", t);
    int bad = 0; for (char *p = t; *p;) { char *z = strchr(p, '\n'); if (!z) { bad++; break; } WJDoc j; wj_init(&j); bad += wj_parse(&j, (const uint8_t *)p, (uint64_t)(z - p)) < 0; wj_free(&j); p = z + 1; }
    CHECK(!bad, "%d lines are not JSON", bad); free(t);
    Vdb *d = NULL; VdbResult *r = NULL;
    CHECK(!vdb_open(at("logs.vcol"), NULL, &d, e, sizeof e) && !vdb_query(d, "SELECT * FROM logs", NULL, 0, &r, e, sizeof e) && vdb_result_rows(r) >= 8, "the database of logs: %s", e);
    vdb_result_free(r); vdb_close(d, e, sizeof e);
}
static void part_log_slow_output(void) {                             /* a slow output never holds the program up */
    vcol_log_config c = {.size = sizeof c, .no_env = 1, .no_output = 1, .queue_slots = 256}; Got g = {.slow = 20000};
    CHECK(!vcol_log_init(&c, e, sizeof e) && !vcol_log_to_callback("slow", taken, NULL, &g, 0, e, sizeof e), "%s", e);
    double t = now(); for (int k = 0; k < 50000; k++) VCOL_LOG_INFO(VCOL_SUB_READER, "%d", k);
    CHECK(now() - t < 1, "50000 records took %.2f s", now() - t);
    t = now(); vcol_log_shutdown(); CHECK(now() - t < 7, "shutdown took %.1f s", now() - t);
}
static void *shutter(void *x) { (void)x; for (int k = 0; k < 30; k++) { usleep(1500); vcol_log_shutdown(); vcol_log_config c = {.size = sizeof c, .no_env = 1, .no_output = 1}; char r[200]; vcol_log_init(&c, r, sizeof r); } return NULL; }
static void part_log_stop_and_start(void) {                          /* other threads log while it is stopped and started, and add outputs */
    pthread_t s, t[3]; static Got g; char r[200];
    vcol_log_config c = {.size = sizeof c, .no_env = 1, .no_output = 1}; vcol_log_init(&c, e, sizeof e);
    pthread_create(&s, NULL, shutter, NULL); for (int k = 0; k < 3; k++) pthread_create(&t[k], NULL, talk, (void *)(intptr_t)k);
    for (int k = 0; k < 300; k++) { vcol_log_to_callback("x", taken, NULL, &g, 0, r, sizeof r); usleep(100); vcol_log_remove("x"); vcol_log_flush(1); }
    pthread_join(s, NULL); for (int k = 0; k < 3; k++) pthread_join(t[k], NULL); vcol_log_shutdown();
}
static void part_log_limits(void) {                                  /* the size of one file and the number of files are kept */
    vcol_log_config c = {.size = sizeof c, .no_env = 1, .dir = at("limits"), .sync = 1, .limits = {.max_file_bytes = 1 << 20, .max_files = 3, .compress_after_days = -1}};
    mkdir(at("limits"), 0755); CHECK(!vcol_log_init(&c, e, sizeof e), "%s", e);
    FILE *f = fopen(at("limits/other.txt"), "w"); fputs("mine", f); fclose(f);
    char x[1001]; memset(x, 'y', 1000); x[1000] = 0; for (int k = 0; k < 8000; k++) VCOL_LOG_INFO(VCOL_SUB_READER, "%s", x);
    vcol_log_shutdown(); int n; free(all_logs(at("limits"), &n)); CHECK(n >= 2 && n <= 4, "%d log files", n); CHECK(!access(at("limits/other.txt"), F_OK), "a file that is no log was deleted");
}
static void part_log_fork(void) {
    vcol_log_config c = {.size = sizeof c, .no_env = 1, .dir = at("fork")}; mkdir(at("fork"), 0755); CHECK(!vcol_log_init(&c, e, sizeof e), "%s", e);
    pthread_t t[2]; for (int k = 0; k < 2; k++) pthread_create(&t[k], NULL, talk, (void *)(intptr_t)k);
    for (int k = 0; k < 20; k++) { pid_t p = fork(); int st; if (!p) { alarm(10); VCOL_LOG_ERROR(VCOL_SUB_READER, "a child"); vcol_log_flush(2000); vcol_log_shutdown(); _exit(0); } waitpid(p, &st, 0); CHECK(WIFEXITED(st), "a child hangs in the log"); if (failed) break; }
    for (int k = 0; k < 2; k++) pthread_join(t[k], NULL);
    vcol_log_shutdown();
}
static void part_metrics(void) {
    vcol_log_config c = {.size = sizeof c, .no_env = 1, .no_output = 1}; vcol_metrics a = {.size = sizeof a}, b = {.size = sizeof b}; WJBuf o = {0};
    CHECK(!vcol_log_init(&c, e, sizeof e), "%s", e); vcol_log_metrics_get(&a);
    CHECK(!write_table(at("m.vcol"), 1), "%s", e); W5Many *s = w5set_open(at("m.vcol"), 2, e, sizeof e); W5Val v = {0}; CHECK(s && !w5set_values(s, 0, 0, 1, &v, e, sizeof e), "%s", e); w5v_free(&v); w5set_close(s);
    w5set_close(w5set_open(at("none.vcol"), 2, e, sizeof e)); vcol_log_metrics_get(&b);
    CHECK(b.count[VCOL_COUNT_ROWS_WRITTEN] == a.count[VCOL_COUNT_ROWS_WRITTEN] + 1 && b.count[VCOL_COUNT_ROWS_READ] == a.count[VCOL_COUNT_ROWS_READ] + 1 && b.op[VCOL_OP_OPEN].count == a.op[VCOL_OP_OPEN].count + 2 && b.op[VCOL_OP_OPEN].errors == a.op[VCOL_OP_OPEN].errors + 1, "the counters do not fit: %llu rows, %llu read, %llu opens, %llu failed", (unsigned long long)b.count[VCOL_COUNT_ROWS_WRITTEN], (unsigned long long)b.count[VCOL_COUNT_ROWS_READ], (unsigned long long)b.op[VCOL_OP_OPEN].count, (unsigned long long)b.op[VCOL_OP_OPEN].errors);
    CHECK(!vcol_log_metrics(0, &o), "json"); WJDoc j; wj_init(&j); CHECK(wj_parse(&j, o.p, o.n) >= 0, "the metrics are not JSON: %.*s", (int)o.n, (char *)o.p); wj_free(&j); free(o.p); vcol_log_shutdown();
}
/* ---------------- audit */
static void *event(void *x) { char r[300]; for (int k = 0; k < 50; k++) if (vcol_audit_event("me", "test.event", "thing \"x\"", VCOL_AUDIT_OK, NULL, 0, r, sizeof r)) __atomic_fetch_add((int *)x, 1, __ATOMIC_RELAXED); return NULL; }
static void part_audit(void) {
    vcol_audit_report r; const char *pub = at("k.pub"); char priv[800]; snprintf(priv, sizeof priv, "%s", at("k.key")); int miss = 0; uint64_t n, m;
    char fp[128] = ""; CHECK(!w5_keygen(at("k.key"), at("k.pub"), NULL, fp, e, sizeof e), "keygen: %s", e); char keep[800]; snprintf(keep, sizeof keep, "%s", at("k.pub")); pub = keep;
    CHECK(!vcol_audit_start(at("a.jsonl"), priv, NULL, "tester", e, sizeof e), "start: %s", e);
    CHECK(!write_table(at("secret_free.vcol"), 424242), "%s", e);
    pthread_t t[4]; for (int k = 0; k < 4; k++) pthread_create(&t[k], NULL, event, &miss); for (int k = 0; k < 4; k++) pthread_join(t[k], NULL);
    CHECK(!miss && vcol_audit_running(&n, &m) == 1 && n >= 201 && !m, "%d events failed, %llu written, %llu missed", miss, (unsigned long long)n, (unsigned long long)m);
    pid_t p = fork(); int st; if (!p) { alarm(10); char x[300]; write_table(at("child.vcol"), 1); vcol_audit_stop(x, sizeof x); _exit(0); } waitpid(p, &st, 0); CHECK(WIFEXITED(st), "a child hangs");
    CHECK(!vcol_audit_stop(e, sizeof e), "stop: %s", e);
    CHECK(!vcol_audit_verify(at("a.jsonl"), &pub, 1, &r, e, sizeof e) && r.events >= 201 && r.marked == r.events && !r.torn_bytes, "verify: %s %s", r.why, e);
    size_t len; char *b = slurp(at("a.jsonl"), &len); CHECK(strstr(b, "secret_free.vcol") && !strstr(b, "424242"), "the trail names the file and no value");
    CHECK(!vcol_audit_start(at("a.jsonl"), priv, NULL, "again", e, sizeof e) && !vcol_audit_event(NULL, "x", "y", 0, NULL, 0, e, sizeof e) && !vcol_audit_stop(e, sizeof e), "go on: %s", e);
    CHECK(!vcol_audit_verify(at("a.jsonl"), &pub, 1, &r, e, sizeof e), "verify after going on: %s", r.why);
    int caught = 0, tries = 0;
    for (size_t k = 5; k < len; k += len / 60 + 1) { char o = b[k]; b[k] = o == 'q' ? 'z' : 'q'; FILE *f = fopen(at("bad.jsonl"), "wb"); fwrite(b, 1, len, f); fclose(f); b[k] = o; tries++; caught += vcol_audit_verify(at("bad.jsonl"), &pub, 1, &r, e, sizeof e) == VU_E_CORRUPT || r.marked < r.events || r.torn_bytes; }
    CHECK(caught == tries, "%d of %d changed trails were noticed", caught, tries); free(b);
}
/* ---------------- crash */
static void deep(volatile char *x) { volatile char y[4096]; y[0] = x ? x[0] : 0; if (y[0] != 77) deep(y); y[1] = y[0]; }
static void part_crash(void) {
    for (int how = 0; how < 3; how++) {
        char f[800]; snprintf(f, sizeof f, "%s%d", at("crash"), how);
        pid_t p = fork(); int st;
        if (!p) { alarm(20); if (vcol_crash_install(f, e, sizeof e)) _exit(1); fclose(stderr); if (how == 0) { volatile int *q = NULL; *q = 1; } else if (how == 1) abort(); else deep(NULL); _exit(2); }
        waitpid(p, &st, 0); char *t = slurp(f, NULL);
        CHECK(WIFSIGNALED(st) && WTERMSIG(st) == (how == 1 ? SIGABRT : SIGSEGV), "the process ended with %x", st);
        CHECK(t && strlen(t) > 200, "no report"); free(t);
    }
}
/* ---------------- a channel, replication */
static SysChan *listener; static volatile int stop_all;
typedef struct { Vrep *r; SysChan *c; int rc; char e[300]; } Serve;
static void *serve(void *x) { Serve *s = x; VrepIo io = {sys_chan_read, sys_chan_write, sys_chan_close, s->c, 1}; s->rc = vrep_serve(s->r, &io, s->e, sizeof s->e); return NULL; }
typedef struct { const char *path, *node; int rc; char e[300]; volatile int stop; } Follow;
static void *follow(void *x) {
    Follow *f = x;
    while (!__atomic_load_n(&f->stop, __ATOMIC_RELAXED)) { SysChan *c; if (sys_connect(at("sock"), &c)) { usleep(5000); continue; } VrepIo io = {sys_chan_read, sys_chan_write, sys_chan_close, c, 1}; f->rc = vrep_follow(f->path, f->node, &io, &f->stop, f->e, sizeof f->e); usleep(5000); }
    return NULL;
}
static void *accepts(void *x) {
    Vrep *r = x; Serve s[64]; pthread_t t[64]; int n = 0;
    while (!__atomic_load_n(&stop_all, __ATOMIC_RELAXED) && n < 64) { SysChan *c; int k = sys_accept(listener, 50, &c); if (k) continue; s[n] = (Serve){.r = r, .c = c}; pthread_create(&t[n], NULL, serve, &s[n]); n++; }
    while (n--) pthread_join(t[n], NULL);
    return NULL;
}
static int run(Vdb *d, const char *t) { VdbResult *r = NULL; int rc = vdb_exec(d, t, NULL, 0, NULL, &r, e, sizeof e); vdb_result_free(r); return rc; }
static int64_t count(const char *p) { Vdb *d = NULL; if (vdb_open(p, &(VdbOpt){.read_only = 1}, &d, e, sizeof e)) return -1; int64_t n = vdb_rows(d, "t", e, sizeof e); char x[200]; vdb_close(d, x, sizeof x); return n; }
static int same(const char *a, const char *b) { size_t n, m; char *x = slurp(a, &n), *y = slurp(b, &m); int r = x && y && n == m && !memcmp(x, y, n); free(x); free(y); return r; }
typedef struct { volatile int *flag; int ms; } Late;
static void *late(void *x) { Late *l = x; usleep((useconds_t)l->ms * 1000); __atomic_store_n(l->flag, 1, __ATOMIC_RELAXED); return NULL; }
static void part_channel(void) {
    SysChan *l, *a, *b, *no; char x[100000], y[100000]; for (size_t k = 0; k < sizeof x; k++) x[k] = (char)(k * 31);
    CHECK(!sys_listen(at("chan"), &l), "listen: %s", strerror(errno)); CHECK(sys_listen(at("chan"), &no) == -1 && errno == EADDRINUSE, "a second listener"); CHECK(sys_accept(l, 10, &a) == SYS_AGAIN, "accept without anybody");
    CHECK(!sys_connect(at("chan"), &b) && !sys_accept(l, 1000, &a), "connect: %s", strerror(errno));
    pid_t p = fork(); if (!p) { _exit(sys_chan_write(b, x, sizeof x) < 0); }
    size_t have = 0; int64_t k; while (have < sizeof y && (k = sys_chan_read(a, y + have, sizeof y - have)) > 0) have += (size_t)k; waitpid(p, NULL, 0);
    CHECK(have == sizeof y && !memcmp(x, y, sizeof x), "%zu bytes came", have);
    sys_chan_close(b); CHECK(sys_chan_read(a, y, 10) == SYS_CLOSED, "the end was not seen"); CHECK(sys_chan_write(a, x, sizeof x) == SYS_FAILED, "writing to nobody"); sys_chan_close(a); sys_chan_close(l); CHECK(access(at("chan"), F_OK), "the file of the socket is still there");
}
static void replicate(int wal) {
    char one[800], two[800], three[800]; snprintf(one, sizeof one, "%s", at(wal ? "w1.vcol" : "f1.vcol")); snprintf(two, sizeof two, "%s", at(wal ? "w2.vcol" : "f2.vcol")); snprintf(three, sizeof three, "%s", at(wal ? "w3.vcol" : "f3.vcol"));
    Vdb *d = NULL; Vrep *r = NULL; stop_all = 0; pthread_t ac, ft[2];
    CHECK(!vdb_open(one, &(VdbOpt){.create = 1}, &d, e, sizeof e) && !run(d, "CREATE TABLE t (id int primary key, x text)") && (!wal || !vdb_wal(d, 1, e, sizeof e)), "make: %s", e);
    CHECK(!vrep_init(one, "one", e, sizeof e) && !vrep_open(one, NULL, &r, e, sizeof e), "primary: %s", e); if (!r) return;
    CHECK(!sys_listen(at("sock"), &listener), "listen"); pthread_create(&ac, NULL, accepts, r);
    static Follow f[2]; f[0] = (Follow){.path = two, .node = "two"}; f[1] = (Follow){.path = three, .node = "three"}; for (int k = 0; k < 2; k++) pthread_create(&ft[k], NULL, follow, &f[k]);
    for (int k = 0; k < 120; k++) {
        char q[200]; snprintf(q, sizeof q, k % 10 == 7 ? "UPDATE t SET x = 'new' WHERE id = %d" : k % 10 == 8 ? "DELETE FROM t WHERE id = %d" : "INSERT INTO t VALUES (%d, 'row')", k % 10 >= 7 && k % 10 < 9 ? k - 5 : k);
        CHECK(!run(d, q), "%s: %s", q, e);
        if (k == 60) CHECK(!vdb_checkpoint(d, e, sizeof e), "%s", e);
        if (k == 30 || k == 100) { char p[820], n[830]; snprintf(p, sizeof p, "%.*s.qvcol", (int)strlen(one) - 5, one); snprintf(n, sizeof n, "%s.new", p); FILE *h = fopen(n, "wb"); fputs(k == 30 ? "programs" : "programs two", h); fclose(h); CHECK(!rename(n, p), "rename"); }
        if (k == 90) CHECK(!vdb_vacuum(d, NULL, e, sizeof e), "%s", e);
        if (k > 20 && k % 5 == 0) { int64_t n = count(two); CHECK(n >= 0 || !strcmp(e, "") || strstr(e, "No such file"), "reading a replica: %s", e); }
        if (failed > 3) break;
    }
    double w = now(); int64_t want = vdb_rows(d, "t", e, sizeof e); VrepPos to; CHECK(!vrep_position(one, &to, e, sizeof e), "%s", e);
    CHECK(!vrep_wait(two, &to, 15000, e, sizeof e), "replica two is behind: %s | %d %s", e, f[0].rc, f[0].e); CHECK(!vrep_wait(three, &to, 15000, e, sizeof e), "replica three is behind: %s | %d %s", e, f[1].rc, f[1].e);
    CHECK(count(two) == want && count(three) == want && want > 50, "%lld and %lld rows, not %lld: %s", (long long)count(two), (long long)count(three), (long long)want, e); printf("    behind for %.0f ms\n", (now() - w) * 1e3); CHECK(now() - w < 5, "the replicas were behind for %.1f s: %d %s | %d %s", now() - w, f[0].rc, f[0].e, f[1].rc, f[1].e);
    double z = now();
    while (now() - z < 15 && !(same(one, two) && same(one, three))) { usleep(20000); Vdb *x = NULL; char q[200]; if (!vdb_open(one, NULL, &x, q, sizeof q)) vdb_close(x, q, sizeof q); }      /* what a replica was just reading on the primary is wiped by the next one that closes it */
    CHECK(now() - z < 15, "a replica is not the same byte for byte");
    for (int k = 0; k < 2; k++) {                                    /* its programs come along */
        char p[820], q[100]; size_t n = 0; snprintf(p, sizeof p, "%.*s.qvcol", (int)strlen(k ? three : two) - 5, k ? three : two);
        for (int m = 0; m < 200; m++) { uint8_t *b = co_slurp(p, &n); if (b) memcpy(q, b, n < sizeof q ? n : sizeof q); free(b); if (n == 12) break; usleep(20000); }
        CHECK(n == 12 && !memcmp(q, "programs two", 12), "the programs of a replica: %d bytes", (int)n);
    }
    printf("    the same byte for byte after %.0f ms\n", (now() - z) * 1e3);
    { Vdb *x = NULL; char q[300] = ""; CHECK(!vdb_open(two, NULL, &x, q, sizeof q), "open a replica: %s", q); VdbResult *y = NULL; int no = vdb_exec(x, "INSERT INTO t VALUES (99999, 'no')", NULL, 0, NULL, &y, q, sizeof q); vdb_result_free(y); CHECK(no == VU_E_PERM, "a replica took a change: %d %s", no, q); CHECK(!vdb_close(x, q, sizeof q), "close a replica: %s", q); CHECK(same(one, two), "opening and closing changed a replica"); }
    WJBuf st = {0}; CHECK(!vrep_status(one, &st, e, sizeof e) && st.n && memmem(st.p, (size_t)st.n, "\"two\"", 5), "status: %.*s %s", (int)st.n, (char *)st.p, e); free(st.p);
    for (int k = 0; k < 2; k++) __atomic_store_n(&f[k].stop, 1, __ATOMIC_RELAXED);
    for (int k = 0; k < 2; k++) pthread_join(ft[k], NULL);
    double t = now(); __atomic_store_n(&stop_all, 1, __ATOMIC_RELAXED); vrep_close(r); pthread_join(ac, NULL); sys_chan_close(listener); vdb_close(d, e, sizeof e); CHECK(now() - t < 8, "closing took %.1f s", now() - t);
    CHECK(!vrep_promote(two, 0, e, sizeof e), "promote: %s", e); d = NULL; CHECK(!vdb_open(two, NULL, &d, e, sizeof e) && !run(d, "INSERT INTO t VALUES (100000, 'after')"), "write after the promotion: %s", e); vdb_close(d, e, sizeof e); CHECK(count(two) == want + 1, "rows after the promotion");
    char s[100]; uint64_t cut; CHECK(!w5box_repair(three, 0, NULL, s, sizeof s, &cut, e, sizeof e) && !strcmp(s, "ok"), "verify: %s %s", s, e);
}
/* a commit that returns is on a replica already; without enough of them it stays, and says so */
static void confirmed(int wal) {
    char one[800], two[800]; snprintf(one, sizeof one, "%s", at(wal ? "cw1.vcol" : "cf1.vcol")); snprintf(two, sizeof two, "%s", at(wal ? "cw2.vcol" : "cf2.vcol"));
    Vdb *d = NULL; Vrep *r = NULL; pthread_t ac, ft; stop_all = 0;
    CHECK(!vdb_open(one, &(VdbOpt){.create = 1}, &d, e, sizeof e) && !run(d, "CREATE TABLE t (id int primary key, x text)") && (!wal || !vdb_wal(d, 1, e, sizeof e)), "make: %s", e);
    CHECK(!vrep_init(one, "one", e, sizeof e) && !vrep_open(one, &(VrepOpt){.size = sizeof(VrepOpt), .confirm = 1, .confirm_ms = 400}, &r, e, sizeof e), "primary: %s", e); if (!r) return;
    double t = now(); int rc = run(d, "INSERT INTO t VALUES (0, 'alone')");
    CHECK(rc == VU_E_UNCONFIRMED && now() - t > 0.3 && now() - t < 3, "nobody there: %d %s after %.2f s", rc, e, now() - t); CHECK(vdb_rows(d, "t", e, sizeof e) == 1, "an unconfirmed commit stays");
    CHECK(!sys_listen(at("sock"), &listener), "listen"); pthread_create(&ac, NULL, accepts, r);
    static Follow f; f = (Follow){.path = two, .node = "two"}; pthread_create(&ft, NULL, follow, &f);
    VrepPos a, b; for (int k = 0; k < 2000 && access(two, F_OK); k++) usleep(5000);
    CHECK(!vrep_position(one, &a, e, sizeof e) && !vrep_wait(two, &a, 15000, e, sizeof e), "the first copy: %s", e);
    t = now();
    for (int k = 1; k <= 60 && failed < 4; k++) {
        char q[200]; snprintf(q, sizeof q, "INSERT INTO t VALUES (%d, 'row')", k);
        CHECK(!run(d, q), "%s: %s", q, e);
        CHECK(!vrep_position(one, &a, e, sizeof e) && !vrep_position(two, &b, e, sizeof e) && !memcmp(&a, &b, sizeof a), "commit %d returned before the replica had it: %llu/%llu, %llu/%llu %s", k, (unsigned long long)a.generation, (unsigned long long)a.transaction, (unsigned long long)b.generation, (unsigned long long)b.transaction, e);
    }
    printf("    a confirmed commit: %.1f ms\n", (now() - t) * 1e3 / 60);
    __atomic_store_n(&f.stop, 1, __ATOMIC_RELAXED); pthread_join(ft, NULL); __atomic_store_n(&stop_all, 1, __ATOMIC_RELAXED); vrep_close(r); pthread_join(ac, NULL); sys_chan_close(listener);
    CHECK(run(d, "INSERT INTO t VALUES (999, 'x')") == VU_E_PERM, "a commit that nobody can confirm: %s", e); vdb_close(d, e, sizeof e);
}
static void part_confirm_wal(void) { confirmed(1); }
static void part_confirm_file(void) { confirmed(0); }
static void part_replication_wal(void) { replicate(1); }
static void part_replication_file(void) { replicate(0); }

/* ---------------- files and sockets are given back: after the work, and when they run out in the middle of it. Errors are expected then, an open handle is not */
static int handles(int print) {                                      /* how many are open; every one that the library has open must not go to programs that are started */
    DIR *x = opendir("/dev/fd"); struct dirent *f; int n = 0; if (!x) return -1;
    while ((f = readdir(x))) { char *end; long k = strtol(f->d_name, &end, 10); if (*end || end == f->d_name || k == dirfd(x)) continue; n++;
        if (print) { char p[100], to[500]; snprintf(p, sizeof p, "/proc/self/fd/%ld", k); ssize_t m = readlink(p, to, sizeof to - 1); printf("      %ld %.*s\n", k, (int)(m < 0 ? 0 : m), to); } }
    closedir(x); return n;
}
static unsigned char given[200];                                     /* open before main: from the program that started this one, with gaps in the numbers */
static int lost_mark(void) { for (int k = 3; k < 200; k++) { int f = fcntl(k, F_GETFD); if (f >= 0 && !(f & FD_CLOEXEC) && !given[k]) return k; } return -1; }
static void marked(const char *where) { int k = lost_mark(); CHECK(k < 0, "%s: handle %d goes to programs that are started", where, k); }
static const VdbOpt quick = {.create = 1, .idle_ms = UINT32_MAX, .wait_ms = 50};
static void h_database(void) {
    char x[800], to[800]; snprintf(x, sizeof x, "%s", at("h.vcol")); snprintf(to, sizeof to, "%s", at("h2.vcol")); Vdb *d = NULL, *b = NULL; if (vdb_open(x, &quick, &d, e, sizeof e)) return;
    run(d, "CREATE TABLE IF NOT EXISTS t (id int, x text)"); vdb_wal(d, 1, e, sizeof e); run(d, "INSERT INTO t VALUES (1,'a'),(2,'b')"); run(d, "UPDATE t SET x = 'c' WHERE id = 1"); run(d, "SELECT nothing FROM t");
    if (!vdb_open(x, &(VdbOpt){.read_only = 1}, &b, e, sizeof e)) { run(b, "BEGIN"); run(b, "SELECT count(*) FROM t"); marked("a database"); }
    run(d, "BEGIN"); run(d, "DELETE FROM t"); run(d, "ROLLBACK"); vdb_checkpoint(d, e, sizeof e); vdb_vacuum(d, NULL, e, sizeof e); if (b) vdb_close(b, e, sizeof e);
    unlink(to); vdb_backup(x, to, e, sizeof e); vdb_wal(d, 0, e, sizeof e); vdb_close(d, e, sizeof e);
}
static void h_keys(void) {
    Vdb *d = NULL; VdbKeys *s = NULL; if (vdb_open(at("hr.vcol"), &quick, &d, e, sizeof e)) return;
    if (!vdb_key_open(d, NULL, &s, e, sizeof e)) {
        VdbKeyConn *c = vdb_key_connect(s); WJBuf r = {0}; const char *a[3] = {"SET", "k", "v"}; uint64_t n[3] = {3, 1, 1}; vdb_key(c, 3, a, n, &r, e, sizeof e); marked("keys"); free(r.p); vdb_key_leave(c);
        if (vdb_key_close(s, e, sizeof e)) vdb_key_abandon(s);
    }
    vdb_close(d, e, sizeof e);
}
static void h_dumps(void) {
    char f[800], x[800], o[800]; snprintf(f, sizeof f, "%s", at("h.sql")); snprintf(x, sizeof x, "%s", at("hd.vcol")); snprintf(o, sizeof o, "%s", at("ho.sql")); WJBuf r = {0};
    if (access(f, F_OK)) { FILE *t = fopen(f, "w"); if (t) { fputs("CREATE TABLE z (id int, t text);\nINSERT INTO z VALUES (1,'one'),(2,'two');\n", t); fclose(t); } }
    unlink(x); vdb_import(f, x, &(VdbConvert){.kind = VDB_SQLITE}, &r, e, sizeof e); r.n = 0; unlink(o); vdb_export(x, o, &(VdbConvert){.kind = VDB_POSTGRES}, &r, e, sizeof e);
    r.n = 0; vdb_import(at("nothing.sql"), x, &(VdbConvert){.kind = VDB_SQLITE}, &r, e, sizeof e); free(r.p);
}
static void h_files(void) {
    char p[800], q[800]; snprintf(p, sizeof p, "%s", at("h.one")); snprintf(q, sizeof q, "%s", at("h.bad")); write_table(p, 7); int64_t v = 9;
    W5In c = {.name = (const uint8_t *)"v", .name_len = 1, .rows = 1, .kind = W5I_NUMBERS, .values = &v, .nk = 'i', .nw = 8}; W5Write w; w5_write_defaults(&w); uint64_t g, cut; char s[100];
    w5_append(p, &c, 1, &w, &g, e, sizeof e); w5_update(p, 0, &c, 1, &w, e, sizeof e); w5_delete(p, 0, 1, &w, e, sizeof e);
    W5Many *m = w5set_open(p, 1, e, sizeof e); if (m) { marked("a file"); w5set_close(m); }
    size_t n; char *b = slurp(p, &n); FILE *f = b ? fopen(q, "wb") : NULL; if (f) { b[n / 2] ^= 1; b[n - 9] ^= 1; fwrite(b, 1, n, f); fclose(f); } free(b);
    if ((m = w5set_open(q, 1, e, sizeof e))) w5set_close(m);
    w5box_repair(q, 0, NULL, s, sizeof s, &cut, e, sizeof e); if ((m = w5set_open(at("nothing"), 1, e, sizeof e))) w5set_close(m);
}
static void h_sockets(void) {
    SysChan *l = NULL, *no = NULL, *a = NULL, *b = NULL; char t[10]; if (sys_connect(at("nobody"), &no) == 0) sys_chan_close(no);
    if (sys_listen(at("hs"), &l)) return;
    if (sys_listen(at("hs"), &no) == 0) sys_chan_close(no);
    if (!sys_connect(at("hs"), &a)) { if (!sys_accept(l, 50, &b)) { marked("a socket"); sys_chan_write(a, "abc", 3); sys_chan_read(b, t, sizeof t); sys_chan_close(b); sys_chan_write(a, "abc", 3); } sys_chan_close(a); }
    sys_chan_close(l);
}
static int own(int fd) { if (fd >= 0) fcntl(fd, F_SETFD, FD_CLOEXEC); return fd; }
static void h_log(void) {                                            /* to files, a datagram socket, a connection that is taken and cut, and one that nobody takes */
    vcol_log_config c = {.size = sizeof c, .no_env = 1, .no_output = 1}; if (vcol_log_init(&c, e, sizeof e)) return;
    mkdir(at("hl"), 0755); vcol_log_to_dir(at("hl"), 0, VCOL_FMT_JSON, e, sizeof e);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)}; socklen_t al = sizeof a; int s = own(socket(AF_INET, SOCK_STREAM, 0));
    if (s >= 0 && !bind(s, (void *)&a, sizeof a) && !getsockname(s, (void *)&a, &al) && !listen(s, 4)) {
        vcol_log_to_socket("127.0.0.1", ntohs(a.sin_port), 1, 0, VCOL_FMT_JSON, e, sizeof e); vcol_log_to_socket("127.0.0.1", ntohs(a.sin_port), 1, 0, VCOL_FMT_JSON, e, sizeof e);      /* the second is refused: there is one */
        VCOL_LOG_ERROR(VCOL_SUB_READER, "one"); vcol_log_flush(100); struct pollfd p = {s, POLLIN, 0}; int k = poll(&p, 1, 200) > 0 ? own(accept(s, NULL, NULL)) : -1; marked("the log"); if (k >= 0) close(k);
        close(s); s = -1; for (int q = 0; q < 3; q++) { VCOL_LOG_ERROR(VCOL_SUB_READER, "nobody hears %d", q); vcol_log_flush(20); }
    }
    if (s >= 0) close(s);
    vcol_log_remove("socket"); vcol_log_to_socket("127.0.0.1", 9, 0, 0, VCOL_FMT_JSON, e, sizeof e); VCOL_LOG_ERROR(VCOL_SUB_READER, "two"); vcol_log_flush(100); vcol_log_shutdown();
}
static void h_audit(void) {
    char k[800], p[800]; snprintf(k, sizeof k, "%s", at("h.key")); snprintf(p, sizeof p, "%s", at("h.pub")); const char *pub = p; char fp[128]; vcol_audit_report r;
    if (access(p, F_OK)) { unlink(k); w5_keygen(k, p, NULL, fp, e, sizeof e); }
    if (!vcol_audit_start(at("h.jsonl"), k, NULL, "x", e, sizeof e)) { vcol_audit_event(NULL, "a", "b", 0, NULL, 0, e, sizeof e); marked("the audit trail"); vcol_audit_stop(e, sizeof e); }
    vcol_audit_verify(at("h.jsonl"), &pub, 1, &r, e, sizeof e); if (!vcol_audit_start(at("h.jsonl"), at("nothing"), NULL, "x", e, sizeof e)) vcol_audit_stop(e, sizeof e);
}
static void h_replica(void) {                                        /* a replica whose connection ends at once, and a primary that nobody follows for long */
    char x[800], y[800]; snprintf(x, sizeof x, "%s", at("hp.vcol")); snprintf(y, sizeof y, "%s", at("hq.vcol")); Vdb *d = NULL; Vrep *r = NULL; SysChan *l = NULL, *a = NULL, *b = NULL; volatile int stop = 0;
    if (access(x, F_OK)) { if (vdb_open(x, &quick, &d, e, sizeof e)) return; run(d, "CREATE TABLE t (id int)"); vdb_close(d, e, sizeof e); vrep_init(x, "one", e, sizeof e); }
    if (vrep_open(x, NULL, &r, e, sizeof e)) return;
    if (!sys_listen(at("hc"), &l) && !sys_connect(at("hc"), &a) && !sys_accept(l, 50, &b)) {
        Serve s = {.r = r, .c = b}; pthread_t t; Follow f = {.path = y, .node = "two"};
        if (pthread_create(&t, NULL, serve, &s)) sys_chan_close(b); else { b = NULL; VrepIo io = {sys_chan_read, sys_chan_write, sys_chan_close, a, 1}; a = NULL; pthread_t z; Late w = {&stop, 60}; int on = !pthread_create(&z, NULL, late, &w);
            if (!on) stop = 1;
            f.rc = vrep_follow(y, "two", &io, &stop, f.e, sizeof f.e); if (on) pthread_join(z, NULL); vrep_close(r); r = NULL; pthread_join(t, NULL); }
    }
    sys_chan_close(a); if (l) sys_chan_close(l); if (r) vrep_close(r);
}
static const char *only;
static void part_handles(void) {
    static const struct { const char *name; void (*f)(void); } w[] = {{"database", h_database}, {"keys", h_keys}, {"dumps", h_dumps}, {"files", h_files}, {"sockets", h_sockets}, {"log", h_log}, {"audit", h_audit}, {"replica", h_replica}};
    struct rlimit was; getrlimit(RLIMIT_NOFILE, &was);
    for (size_t k = 0; k < sizeof w / sizeof *w; k++) {
        if (only && strcmp(only, w[k].name)) continue;
        double began = now(); w[k].f(); w[k].f(); int start = handles(0), n = start, ran_out = 0;      /* what is opened once for the program is there now */
        for (int q = 0, same = 0; q < 200 && same < 10; q++) { usleep(20000); n = handles(0); same = n == start ? same + 1 : 0; start = n; }      /* and what another thread still closes is gone */
        for (int q = 0; q < (w[k].f == h_replica ? 5 : 25); q++) w[k].f();      /* a replica waits a second and more for its end */
        for (int q = 0; q < 100 && (n = handles(0)) != start; q++) usleep(20000);
        CHECK(n == start, "%s: %d handles were open, now %d", w[k].name, start, n); if (n != start) { handles(1); start = n; }
        for (int spare = 0; spare < 25; spare++) {                    /* so many can still be opened */
            int top = 3, have = 0; for (;; top++) { if (fcntl(top, F_GETFD) < 0 && have++ == spare) break; }
            struct rlimit few = was; few.rlim_cur = (rlim_t)top; setrlimit(RLIMIT_NOFILE, &few); e[0] = 0; w[k].f(); ran_out += strstr(e, strerror(EMFILE)) != NULL; setrlimit(RLIMIT_NOFILE, &was);
            for (int q = 0; q < 100 && (n = handles(0)) != start; q++) usleep(20000);
            CHECK(n == start, "%s with %d handles left: %d were open, now %d", w[k].name, spare, start, n); if (n != start) { handles(1); start = n; }
        }
        w[k].f(); printf("    %s: %d open before and after, %d runs ended with too few handles (%.1f s)\n", w[k].name, start, ran_out, now() - began);
    }
}

int main(int argc, char **argv) {
    static const struct { const char *name; void (*f)(void); } parts[] = {{"log_threads", part_log_threads}, {"log_outputs", part_log_outputs}, {"log_slow_output", part_log_slow_output}, {"log_stop_and_start", part_log_stop_and_start}, {"log_limits", part_log_limits}, {"log_fork", part_log_fork},
        {"metrics", part_metrics}, {"audit", part_audit}, {"crash", part_crash}, {"channel", part_channel}, {"handles", part_handles}, {"confirm_wal", part_confirm_wal}, {"confirm_file", part_confirm_file}, {"replication_wal", part_replication_wal}, {"replication_file", part_replication_file}};
    for (int k = 0; k < 200; k++) given[k] = fcntl(k, F_GETFD) >= 0;
    const char *t = getenv("TMPDIR"); int all = 0;
    snprintf(dir, sizeof dir, "%s/vcol_sys_%d", t && *t ? t : ".", (int)getpid()); if (mkdir(dir, 0755)) { perror(dir); return 2; }
    for (size_t k = 0; k < sizeof parts / sizeof *parts; k++) {
        int want = argc < 2; for (int q = 1; q < argc; q++) want |= !strcmp(argv[q], parts[k].name) || (!strncmp(argv[q], "handles:", 8) && !strcmp(parts[k].name, "handles") && (only = argv[q] + 8));
        if (!want) continue;
        failed = 0; double s = now(); parts[k].f(); printf("  %s  %s (%.1f s)\n", failed ? "FAIL" : "PASS", parts[k].name, now() - s); fflush(stdout); all += failed != 0;
    }
    char cmd[700]; snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir); if (all) printf("the files are in %s\n", dir); else if (system(cmd)) perror(cmd);
    return all != 0;
}
