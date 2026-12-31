/* cluster.c: keys shared out over several files: moving slots, joining and leaving, several writers while slots move, and moves that are killed half way.
 *
 *     cluster FOLDER [seconds [kills]]        5 seconds of writers, 20 kills. FOLDER has to be there; its files cl_* are made and removed */
#include "../backend/vcol.h"
#include "../backend/db/db.h"
#include "../backend/utils/seal/seal.h"
#include "companion.h"
#include <dirent.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { NODES = 4, KEYS = 1500 };
static const char *dir = "."; static atomic_int bad, done, over;
typedef struct { Vdb *d; VdbKeys *s; VdbKeyConn *c; char id[33]; } Node;
static void path_of(int k, char *p, size_t n) { snprintf(p, n, "%s/cl_%c.vcol", dir, 'a' + k); }
static void gone(int k) { char w[8], p[1300]; DIR *d = opendir(dir); struct dirent *e; snprintf(w, sizeof w, "cl_%c.", 'a' + k); snprintf(p, sizeof p, "%s/%sqvcol", dir, w); co_gone(p); while (d && (e = readdir(d))) if (!strncmp(e->d_name, w, 5)) { snprintf(p, sizeof p, "%s/%s", dir, e->d_name); unlink(p); } if (d) closedir(d); }
static int enter(Node *x, int k, int sync) {
    char p[1000], e[600] = ""; VdbOpt o; VdbKeyOpt q; memset(&o, 0, sizeof o); memset(&q, 0, sizeof q); o.create = 1; o.wait_ms = 20000; q.sync = sync; memset(x, 0, sizeof *x); path_of(k, p, sizeof p);
    if (vdb_open(p, &o, &x->d, e, sizeof e) || vdb_key_open(x->d, &q, &x->s, e, sizeof e) || !(x->c = vdb_key_connect(x->s))) { printf("NO  open %s: %s\n", p, e); bad++; return -1; }
    return 0;
}
static void leave(Node *x) { char e[600]; if (x->c) vdb_key_leave(x->c); if (x->s && vdb_key_close(x->s, e, sizeof e)) { printf("NO  close: %s\n", e); bad++; } if (x->d) vdb_close(x->d, e, sizeof e); memset(x, 0, sizeof *x); }
/* words with spaces between -> the answer as it is sent, ended with a zero */
static char *run(Node *x, const char *cmd) {
    char t[6000], e[600] = "", *a[64], *save = NULL; uint32_t n = 0; WJBuf o = {0}; snprintf(t, sizeof t, "%s", cmd);
    for (char *w = strtok_r(t, " ", &save); w && n < 64; w = strtok_r(NULL, " ", &save)) a[n++] = w;
    const int rc = vdb_key(x->c, n, (const char *const *)a, NULL, &o, e, sizeof e);
    if (rc < 0 && !o.n) { wjb_put(&o, "-", 1); wjb_put(&o, e, strlen(e)); }
    wjb_put(&o, "", 1); return (char *)o.p;
}
static void want(Node *x, const char *cmd, const char *part) {        /* the answer begins with part; with ~ in front: it has it somewhere */
    char *o = run(x, cmd); done++;
    if (*part == '~' ? !strstr(o, part + 1) : strncmp(o, part, strlen(part)) != 0) { bad++; printf("NO  %s\n    %.300s\n    expected %s\n", cmd, o, part); }
    free(o);
}
static void wantf(Node *x, const char *part, const char *f, ...) { char t[6000]; va_list v; va_start(v, f); vsnprintf(t, sizeof t, f, v); va_end(v); want(x, t, part); }
static long number(Node *x, const char *cmd) { char *o = run(x, cmd); const long v = *o == ':' ? atol(o + 1) : -1; free(o); return v; }
static void sum(Node *x, int n, long all, const char *when) { long s = 0; for (int k = 0; k < n; k++) s += number(&x[k], "DBSIZE"); done++; if (s != all) { bad++; printf("NO  %s: %ld keys in all nodes, not %ld\n", when, s, all); } }
static void name_it(Node *x) { char *o = run(x, "CLUSTER MYID"); if (!strncmp(o, "$32\r\n", 5)) memcpy(x->id, o + 5, 32); free(o); }

/* ---- one after the other */
static void every(Node *x, int n, const char *when) {                 /* each key, from each node */
    int miss = 0; for (int z = 0; z < n; z++) for (int k = 0; k < KEYS; k++) { char c[60], w[60], v[20]; snprintf(c, sizeof c, "GET key:%d", k); snprintf(v, sizeof v, "v%d", k); snprintf(w, sizeof w, "$%zu\r\n%s\r\n", strlen(v), v); char *o = run(&x[z], c); if (strcmp(o, w) && !miss++) printf("NO  %s: %s at node %d: %.200s\n", when, c, z, o); free(o); }
    done++; if (miss) { bad++; printf("    %d of them\n", miss); }
}
static void simple(void) {
    Node x[NODES]; char p[1000]; for (int k = 0; k < NODES; k++) { gone(k); if (enter(&x[k], k, VDB_R_EACH)) return; name_it(&x[k]); }
    want(&x[0], "CLUSTER INFO", "~cluster_enabled:0"); want(&x[0], "CLUSTER NODES", "-ERR This instance"); want(&x[0], "CLUSTER KEYSLOT foo", ":12182"); want(&x[0], "CLUSTER KEYSLOT {foo}bar", ":12182"); want(&x[0], "CLUSTER KEYSLOT a{}b", ":"); want(&x[0], "CLUSTER KEYSLOT 123456789", ":12739");
    want(&x[1], "CLUSTER MEET nowhere.vcol", "-ERR This instance");
    for (int k = 0; k < KEYS; k++) wantf(&x[0], "+OK", "SET key:%d v%d", k, k);
    want(&x[0], "HSET h a 1 b 2", ":2"); want(&x[0], "RPUSH l 1 2 3", ":3"); want(&x[0], "ZADD z 1.5 a 2 b", ":2"); want(&x[0], "SADD s a b c", ":3"); want(&x[0], "XADD x 5-1 f v", "$3"); want(&x[0], "SET late 1 EX 1000", "+OK");
    want(&x[0], "CLUSTER MODE files", "+OK"); want(&x[0], "CLUSTER MODE files", "-ERR"); want(&x[0], "CLUSTER MODE", "$5\r\nfiles"); want(&x[0], "CLUSTER INFO", "~cluster_state:ok"); want(&x[0], "SELECT 1", "-ERR select"); want(&x[0], "SELECT 0", "+OK");
    path_of(1, p, sizeof p); wantf(&x[0], "+OK\r\n", "CLUSTER MEET %s", p); wantf(&x[0], "-ERR", "CLUSTER MEET %s", p); path_of(2, p, sizeof p); wantf(&x[1], "+OK\r\n", "CLUSTER MEET %s", p); wantf(&x[0], "-ERR", "CLUSTER MEET %s/no_such.vcol", dir);
    want(&x[3], "SET own 1", "+OK"); path_of(3, p, sizeof p); wantf(&x[0], "~keys of its own", "CLUSTER MEET %s", p); want(&x[3], "DEL own", ":1");
    want(&x[2], "CLUSTER INFO", "~cluster_known_nodes:3"); every(x, 3, "all at the first");
    wantf(&x[0], "+OK\r\n", "CLUSTER MOVESLOTS 5000-9999 %s", x[1].id); wantf(&x[1], "+OK\r\n", "CLUSTER MOVESLOTS 8000-16383 %s", x[2].id); every(x, 3, "shared out"); sum(x, 3, KEYS + 6, "shared out"); want(&x[0], "SET soon 1 PX 300", "+OK");
    for (int k = 0; k < 3; k++) { want(&x[k], "HGET h b", "$1\r\n2"); want(&x[k], "LRANGE l 0 -1", "*3\r\n$1\r\n1\r\n"); want(&x[k], "ZSCORE z a", "$3\r\n1.5"); want(&x[k], "SCARD s", ":3"); want(&x[k], "XRANGE x - +", "~5-1"); long t = number(&x[k], "TTL late"); done++; if (t < 900 || t > 1000) { bad++; printf("NO  the expiry is lost: %ld\n", t); } }
    usleep(350000); want(&x[1], "GET soon", "$-1");
    want(&x[0], "MGET key:1 key:2 key:3", "-CROSSSLOT"); want(&x[0], "MSET {t}1 a {t}2 b", "+OK"); for (int k = 0; k < 3; k++) want(&x[k], "MGET {t}1 {t}2", "*2\r\n$1\r\na\r\n$1\r\nb"); want(&x[1], "ZUNIONSTORE {t}z 1 z", "-CROSSSLOT"); want(&x[1], "XREAD COUNT 1 STREAMS x h 0 0", "-CROSSSLOT"); want(&x[1], "XREAD COUNT 1 STREAMS x 0", "~5-1");
    int in = 0, out = 0; for (int k = 0; k < 3; k++) { want(&x[k], "MULTI", "+OK"); char *o = run(&x[k], "SET {t}1 c"); if (!strncmp(o, "+QUEUED", 7)) { in++; free(o); want(&x[k], "EXEC", "*1\r\n+OK"); } else { out += !strncmp(o, "-MOVED ", 7); free(o); want(&x[k], "EXEC", "-EXECABORT"); } } done++; if (in != 1 || out != 2) { bad++; printf("NO  transactions: %d in, %d out\n", in, out); }
    for (int k = 0; k < 3; k++) { want(&x[k], "BLPOP l 1", "*2\r\n$1\r\nl"); wantf(&x[k], "*-1", "BLPOP nothing%d 0.2", k); }
    want(&x[0], "CLUSTER COUNTKEYSINSLOT 99999", "-ERR"); want(&x[0], "CLUSTER SLOTS", "*3\r\n*3\r\n:0\r\n:4999\r\n"); want(&x[0], "CLUSTER SHARDS", "*3"); want(&x[0], "CLUSTER NODES", "~myself,master");
    want(&x[0], "VCOL.KEYSIN 0 1", "-ERR unknown"); want(&x[0], "VCOL.STORE a 0 b", "-ERR unknown"); want(&x[0], "CLUSTER SETTLE", "-ERR"); want(&x[0], "CLUSTER TAKE nonsense", "-ERR"); want(&x[0], "CLUSTER MOVESLOTS 5-1 x", "-ERR"); want(&x[0], "CLUSTER MOVESLOTS 1 x", "-ERR Unknown"); want(&x[0], "CLUSTER NONSENSE", "-ERR"); want(&x[0], "CLUSTER MODE off", "-ERR there are");
    /* a program that calls keys stays in its file */
    wantf(&x[0], "-ERR this node has slots", "CLUSTER FORGET %s", x[1].id); wantf(&x[2], "+OK\r\n", "CLUSTER MOVESLOTS 0-16383 %s", x[1].id); every(x, 3, "all at the second"); wantf(&x[1], "+OK\r\n", "CLUSTER FORGET %s", x[0].id); want(&x[0], "CLUSTER MODE", "$3\r\noff"); want(&x[0], "DBSIZE", ":0"); every(x + 1, 2, "without the first");
    want(&x[2], "CLUSTER INFO", "~cluster_known_nodes:2"); wantf(&x[1], "+OK\r\n", "CLUSTER FORGET %s", x[2].id); want(&x[1], "CLUSTER DELSLOTS 0", "~"); want(&x[1], "CLUSTER SYNC", "+OK\r\n"); want(&x[1], "CLUSTER MODE off", "+OK"); every(x + 1, 1, "alone again");
    for (int k = 0; k < NODES; k++) { leave(&x[k]); gone(k); }
}
/* ---- names, and addresses that are encrypted */
static void yes(int ok, const char *what) { done++; if (!ok) { bad++; printf("NO  %s\n", what); } }
static int in_file(int k, const char *part) { char p[1100]; path_of(k, p, sizeof p); memcpy(p + strlen(p) - 4, "qvcol", 6); size_t nf; uint8_t *f = co_slurp(p, &nf); if (!f) return -1; char *t = (char *)calloc(1, 200001); const size_t n = nf < 200000 ? nf : 200000, m = strlen(part); int r = 0; memcpy(t, f, n); free(f); for (size_t z = 0; z + m <= n && !r; z++) r = !memcmp(t + z, part, m); free(t); return r; }
static void names(void) {
    Node x[2]; char p[1000]; for (int k = 0; k < 2; k++) { gone(k); if (enter(&x[k], k, VDB_R_EACH)) return; name_it(&x[k]); }
    path_of(1, p, sizeof p); want(&x[0], "CLUSTER MODE files", "+OK"); wantf(&x[0], "-ERR a name", "CLUSTER MEET %s 10.0.0.1", p); wantf(&x[0], "-ERR there is", "CLUSTER MEET %s NODE-A", p); wantf(&x[0], "+OK", "CLUSTER MEET %s west", p);
    want(&x[1], "CLUSTER NODES", "~ west myself,master"); want(&x[0], "CLUSTER NAME west node-a", "-ERR there is"); want(&x[0], "CLUSTER NAME west -x", "-ERR a name"); want(&x[0], "CLUSTER NAME west 0x7f000001", "-ERR a name"); wantf(&x[0], "-ERR a name", "CLUSTER NAME west %s", x[0].id); want(&x[0], "CLUSTER NAME nobody x", "-ERR Unknown");
    wantf(&x[0], "+OK", "CLUSTER NAME %s east", x[1].id); want(&x[1], "CLUSTER MOVESLOTS 0-16383 EAST", "+OK"); want(&x[0], "SET a 1", "+OK"); want(&x[0], "MULTI", "+OK"); want(&x[0], "SET a 1", "-MOVED 15495 east"); want(&x[0], "DISCARD", "+OK");
    want(&x[0], "CLUSTER ADDRESSES", "~readable"); wantf(&x[0], "+OK", "CLUSTER ADDRESS east %s", p); path_of(0, p, sizeof p); wantf(&x[0], "-ERR", "CLUSTER ADDRESS east %s", p); want(&x[0], "CLUSTER HIDE all", "-ERR a cluster of files"); want(&x[0], "CLUSTER HIDE", "$3\r\nips"); want(&x[0], "CLUSTER KEY", "-ERR");
    for (int k = 0; k < 2; k++) { leave(&x[k]); gone(k); }
    /* over the network: the first node alone asks nobody */
    static const char *const ip[] = {"127.0.0.1:1", "10.1.2.3", "[fe80::1]:99", "[::1]", "2130706433:5", "127.1:5", "0x7f.1:5", "127.0.0.0x1:5", "10.0.0.1.:7"}, *const url[] = {"localhost:5", "db.example.org:8266", "node7:5", "10.example:5", "7x:5"};
    char key[2][1100], pub[1100], fp[2][65], e[600]; for (int k = 0; k < 2; k++) { snprintf(key[k], sizeof key[k], "%s/cl_n%d.key", dir, k); snprintf(pub, sizeof pub, "%s/cl_n%d.pub", dir, k); unlink(key[k]); unlink(pub); if (vsl_keygen(key[k], pub, NULL, k, fp[k], e, sizeof e)) { yes(0, e); return; } unlink(pub); }
    for (int z = 0; z < 14; z++) {
        const char *at = z < 9 ? ip[z] : url[z - 9]; char full[300]; snprintf(full, sizeof full, "%s/k.vcol#%s", at, fp[z & 1]); setenv("VCOL_NODE_KEY", key[z & 1], 1); if (enter(&x[0], 0, VDB_R_EACH)) return;
        wantf(&x[0], "+OK", "CLUSTER MODE net %s home", full); yes(in_file(0, at) == (z >= 9), at); want(&x[0], "CLUSTER ADDRESSES", z < 9 ? "~encrypted" : "~readable"); want(&x[0], "CLUSTER ADDRESSES", (snprintf(e, sizeof e, "~%s", full), e)); char *o = run(&x[0], "CLUSTER SLOTS"); yes(!strstr(o, at) && strstr(o, "home"), "SLOTS has names only"); free(o);
        want(&x[0], "CLUSTER HIDE all", "+OK"); yes(!in_file(0, at), "all are hidden"); want(&x[0], "CLUSTER NAME home there", "+OK"); want(&x[0], "CLUSTER ADDRESSES", e); want(&x[0], "CLUSTER HIDE ips", "+OK"); yes(in_file(0, at) == (z >= 9), "only numbers are hidden");
        leave(&x[0]); setenv("VCOL_NODE_KEY", key[!(z & 1)], 1); if (enter(&x[0], 0, VDB_R_EACH)) return;      /* another key: names yes, addresses no */
        want(&x[0], "CLUSTER NODES", "~there"); o = run(&x[0], "CLUSTER ADDRESSES"); yes(!strstr(o, full) == (z < 9), "another key"); free(o); if (z < 9) want(&x[0], "CLUSTER NAME there x", "-ERR this computer cannot read");
        leave(&x[0]); gone(0);
    }
    unsetenv("VCOL_NODE_KEY");
    /* the parts of it: a changed byte, another use, another key */
    for (int k = 0; k < 2; k++) {
        VslKey *a = NULL, *b = NULL; const uint8_t *pk; uint8_t s[32], t[32]; WJBuf g = {0}, h = {0}; for (int z = 0; z < 32; z++) s[z] = (uint8_t)(z * 7); if (vsl_key_read(&a, key[k], NULL, e, sizeof e) || vsl_key_read(&b, key[!k], NULL, e, sizeof e)) { yes(0, e); return; }
        const size_t n = vsl_key_kem(a, &pk); yes(!vsl_give(pk, n, "one", s, &g) && !vsl_given(a, "one", g.p, (size_t)g.n, t) && !memcmp(s, t, 32), "a secret comes over"); yes(vsl_given(a, "two", g.p, (size_t)g.n, t) && vsl_given(b, "one", g.p, (size_t)g.n, t) && vsl_given(a, "one", g.p, (size_t)g.n - 1, t), "not for another use or key"); yes(vsl_give(pk, n - 1, "one", s, &h), "a key that is cut"); h.n = 0;
        int open = 0; for (uint64_t z = 0; z < g.n; z += 13) { g.p[z] ^= 1; open += !vsl_given(a, "one", g.p, (size_t)g.n, t); g.p[z] ^= 1; } yes(!open, "a changed byte of the secret");
        yes(!vsl_text_shut(s, "one", "10.0.0.1:5", &h) && h.n == 92, "a text of 64"); char *o = vsl_text_open(s, "one", h.p, (size_t)h.n); yes(o && !strcmp(o, "10.0.0.1:5"), "the text again"); free(o); for (uint64_t z = 0; z < h.n; z++) { h.p[z] ^= 1; o = vsl_text_open(s, "one", h.p, (size_t)h.n); open += o != NULL; free(o); h.p[z] ^= 1; } o = vsl_text_open(s, "two", h.p, (size_t)h.n); yes(!open && !o, "a changed byte of the text"); free(o);
        free(g.p); free(h.p); vsl_key_free(a); vsl_key_free(b);
    }
    for (int k = 0; k < 2; k++) unlink(key[k]);
}
/* ---- a session that holds its file */
static void holding(void) {
    Node x[2]; char p[1000]; gone(0); gone(1); if (enter(&x[0], 0, VDB_R_NO) || enter(&x[1], 1, VDB_R_EACH)) return;
    name_it(&x[1]); want(&x[0], "CLUSTER MODE files", "+OK"); path_of(1, p, sizeof p); wantf(&x[0], "+OK\r\n", "CLUSTER MEET %s", p);
    for (int k = 0; k < KEYS; k++) wantf(&x[0], "+OK", "SET key:%d v%d", k, k);
    wantf(&x[1], "-CLUSTERDOWN", "CLUSTER MOVESLOTS 0-100 %s", x[1].id);     /* somebody else holds these keys, some of them only in memory */
    wantf(&x[0], "+OK\r\n", "CLUSTER MOVESLOTS 0-8000 %s", x[1].id); every(x, 1, "held"); sum(x, 2, KEYS, "held");
    leave(&x[0]); if (enter(&x[0], 0, VDB_R_EACH)) return;
    every(x, 2, "held, then closed"); for (int k = 0; k < 2; k++) { leave(&x[k]); gone(k); }
}
/* ---- who may do what, and programs */
static void sql(Node *x, const char *q, const char *no) { char e[600] = ""; VdbResult *r = NULL; const int rc = vdb_exec(x->d, q, NULL, 0, NULL, &r, e, sizeof e); vdb_result_free(r); done++; if (no ? !rc || !strstr(e, no) : rc != 0) { bad++; printf("NO  %s: %s, expected %s\n", q, e, no ? no : "no error"); } }
static void rights(void) {
    Node x[2]; char p[1000], e[600]; for (int k = 0; k < 2; k++) { gone(k); if (enter(&x[k], k, VDB_R_EACH)) return; name_it(&x[k]); }
    want(&x[0], "SET key:1 a", "+OK"); want(&x[0], "SET key:2 a", "+OK"); want(&x[0], "CLUSTER MODE files", "+OK"); path_of(1, p, sizeof p); wantf(&x[0], "+OK\r\n", "CLUSTER MEET %s", p); const long s = number(&x[0], "CLUSTER KEYSLOT key:1"); wantf(&x[0], "+OK\r\n", "CLUSTER SETSLOT %ld NODE %s", s, x[1].id);
    vdb_use(x[0].d, "db0", e, sizeof e); sql(&x[0], "CREATE PROCEDURE far() BEGIN KEY 'set', 'key:1', 'b'; END", NULL); sql(&x[0], "CREATE PROCEDURE near() BEGIN KEY 'set', 'key:2', 'b'; END", NULL); sql(&x[0], "CALL far()", "MOVED"); sql(&x[0], "CALL near()", NULL); want(&x[0], "MGET key:2", "*1\r\n$1\r\nb"); want(&x[0], "GET key:1", "$1\r\na");
    sql(&x[0], "CREATE USER one KEY 'AA'", NULL); sql(&x[0], "GRANT select ON * TO one", NULL); sql(&x[0], "SET RIGHTS network", NULL);
    done++; if (vdb_as(x[0].d, "key:AA", e, sizeof e)) { bad++; printf("NO  as: %s\n", e); }
    want(&x[0], "SET key:1 b", "-NOPERM"); want(&x[0], "SET key:2 b", "-NOPERM"); want(&x[0], "CLUSTER INFO", "$"); wantf(&x[0], "-NOPERM", "CLUSTER MOVESLOTS 0-9 %s", x[1].id); want(&x[0], "CLUSTER SYNC", "-NOPERM"); want(&x[0], "CLUSTER TAKE x", "-NOPERM"); want(&x[0], "CLUSTER MODE off", "-NOPERM"); want(&x[0], "GET key:2", "$1\r\nb"); want(&x[0], "GET key:1", "$1\r\na");
    want(&x[1], "SET key:1 c", "+OK"); want(&x[0], "GET key:1", "$1\r\nc");
    for (int k = 0; k < 2; k++) { leave(&x[k]); gone(k); }
}
/* ---- several writers while slots move */
static atomic_llong wrote[64], tries;
static void *writer(void *a) {
    const long me = (long)a; unsigned r = (unsigned)me * 7919 + 1; Node x; if (enter(&x, (int)(me % 3), VDB_R_EACH)) return NULL;
    while (!atomic_load(&over)) {
        const int k = rand_r(&r) % 64; char c[60]; snprintf(c, sizeof c, "INCR n:%d", k); char *o = run(&x, c);
        if (*o == ':') wrote[k]++; else if (!strncmp(o, "-TRYAGAIN", 9)) tries++; else if (bad++ < 20) printf("NO  %s: %.300s\n", c, o);
        free(o); snprintf(c, sizeof c, "GET n:%d", rand_r(&r) % 64); o = run(&x, c); if (*o == '-' && strncmp(o, "-TRYAGAIN", 9) && bad++ < 20) printf("NO  %s: %.300s\n", c, o);
        free(o);
    }
    leave(&x); return NULL;
}
static void together(int seconds) {
    Node x[3]; char p[1000]; pthread_t t[6]; int moves = 0; unsigned r = 5; for (int k = 0; k < 3; k++) { gone(k); if (enter(&x[k], k, VDB_R_EACH)) return; name_it(&x[k]); }
    want(&x[0], "CLUSTER MODE files", "+OK"); for (int k = 1; k < 3; k++) { path_of(k, p, sizeof p); wantf(&x[0], "+OK\r\n", "CLUSTER MEET %s", p); }
    for (long k = 0; k < 6; k++) pthread_create(&t[k], NULL, writer, (void *)k);
    const time_t end = time(NULL) + seconds;
    while (time(NULL) < end) { const int a = rand_r(&r) % 16384, b = a + rand_r(&r) % (16384 - a); char c[100]; snprintf(c, sizeof c, "CLUSTER MOVESLOTS %d-%d %s", a, b, x[rand_r(&r) % 3].id); char *o = run(&x[rand_r(&r) % 3], c); if (strncmp(o, "+OK", 3) && strncmp(o, "-TRYAGAIN", 9) && bad++ < 20) printf("NO  %s: %.300s\n", c, o); moves++; free(o); usleep(20000); }
    atomic_store(&over, 1); for (int k = 0; k < 6; k++) pthread_join(t[k], NULL);
    long long all = 0; for (int k = 0; k < 64; k++) { char c[40]; snprintf(c, sizeof c, "GET n:%d", k); char *o = run(&x[k % 3], c); const long long v = *o == '$' && o[1] != '-' ? atoll(strchr(o, '\n') + 1) : 0; all += v; done++; if (v != wrote[k]) { bad++; printf("NO  %s: %lld, and %lld were made\n", c, v, (long long)wrote[k]); } free(o); }
    printf("cluster: %d moves among 6 writers, %lld changes, %lld of them had to try again\n", moves, all, (long long)tries); for (int k = 0; k < 3; k++) { leave(&x[k]); gone(k); }
}
/* ---- killed at any moment */
static void killed(int times) {
    Node x[3]; char p[1000]; char id[3][33]; unsigned r = 11; int cut = 0; for (int k = 0; k < 3; k++) { gone(k); if (enter(&x[k], k, VDB_R_EACH)) return; name_it(&x[k]); memcpy(id[k], x[k].id, 33); }
    want(&x[0], "CLUSTER MODE files", "+OK"); for (int k = 1; k < 3; k++) { path_of(k, p, sizeof p); wantf(&x[0], "+OK\r\n", "CLUSTER MEET %s", p); }
    for (int k = 0; k < KEYS; k++) wantf(&x[0], "+OK", "SET key:%d v%d", k, k);
    for (int k = 0; k < 3; k++) leave(&x[k]);
    for (int z = 0; z < times; z++) {
        const pid_t c = fork();
        if (!c) { Node y; unsigned q = (unsigned)z * 31 + 7; if (enter(&y, z % 3, VDB_R_EACH)) _exit(1); for (;;) { char t[100]; const int a = rand_r(&q) % 16384, b = a + rand_r(&q) % (16384 - a); snprintf(t, sizeof t, "CLUSTER MOVESLOTS %d-%d %s", a, b, id[rand_r(&q) % 3]); free(run(&y, t)); } }
        usleep(20000 + (useconds_t)rand_r(&r) % 300000); kill(c, SIGKILL); waitpid(c, NULL, 0);
        for (int k = 0; k < 3; k++) if (enter(&x[k], k, VDB_R_EACH)) return;
        char *o = run(&x[0], "CLUSTER INFO"); cut += !strstr(o, "slots_moving:0"); free(o); if (z % 2) every(x, 3, "before SYNC");
        want(&x[z % 3], "CLUSTER SYNC", "+OK\r\n"); want(&x[1], "CLUSTER INFO", "~slots_moving:0"); every(x, 3, "after SYNC"); sum(x, 3, KEYS, "after SYNC"); for (int k = 0; k < 3; k++) leave(&x[k]);
    }
    printf("cluster: killed %d times, %d of them in the middle of a move\n", times, cut); for (int k = 0; k < 3; k++) gone(k);
}
int main(int argc, char **argv) {
    static char full[4096]; if (!realpath(argc > 1 ? argv[1] : ".", full) || strlen(full) > 900) { printf("no such folder, or its path is too long\n"); return 2; }
    dir = full;                                                      /* the settings folder has to be a full path, or it is not taken */
    char c[sizeof full + 16]; snprintf(c, sizeof c, "%s/cl_conf", dir); setenv("VCOL_CONFIG_DIR", c, 1);
    const int seconds = argc > 2 ? atoi(argv[2]) : 5, times = argc > 3 ? atoi(argv[3]) : 20;
    simple(); names(); if (times) killed(times); holding(); rights(); if (seconds) together(seconds);      /* killed: before there are threads */
    snprintf(c, sizeof c, "%s/cl_conf/approved", dir); unlink(c); strcat(c, ".lock"); unlink(c); snprintf(c, sizeof c, "%s/cl_conf", dir); rmdir(c);
    printf("cluster: %d checks, %d mistakes\n", (int)done, (int)bad);
    return bad != 0;
}
