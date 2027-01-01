/* notes.c: what stands beside the data since there are uids: .avcol, .vvcol and .fvcol (utils/notes), .vcol.log (utils/filelog), and the uid itself (utils/identity).
 *   notes FOLDER       everything stays in there */
#include "../backend/vcol.h"
#include "../backend/db/db.h"
#include "../backend/fs/fs.h"
#include "../backend/utils/archive/archive.h"
#include "../backend/utils/versioning/versioning.h"
#include "../backend/utils/config/config.h"
#include "../backend/utils/filelog/filelog.h"
#include "../backend/utils/identity/identity.h"
#include "../backend/utils/notes/notes.h"
#ifndef _WIN32
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
static char err[1200], dir[600]; static int checks, bad; static WJBuf o;
#define IS(c, ...) do { checks++; if (!(c)) { bad++; printf("NO line %d: ", __LINE__); printf(__VA_ARGS__); printf(" [%s] %.300s\n", err, o.p ? (const char *)o.p : ""); } } while (0)
#define OK(x) do { err[0] = 0; const int rc_ = (x); IS(!rc_, "%s: %d", #x, rc_); } while (0)
#define NO(x, code, part) do { err[0] = 0; const int rc_ = (x); IS(rc_ == (code) && strstr(err, part), "%s: %d", #x, rc_); } while (0)
#define HAS(t) IS(strstr((const char *)o.p, t), "missing: %s", t)
#define HASNT(t) IS(!strstr((const char *)o.p, t), "not expected: %s", t)
typedef int (*Ask)(const char *, uint64_t, WJBuf *, char *, size_t);
static const char *in(const char *n) { static char b[8][900]; static int k; k = (k + 1) & 7; snprintf(b[k], sizeof b[k], "%s/%s", dir, n); return b[k]; }
static int ask(Ask f, const char *file, const char *more) {
    WJBuf q = {0}; const char *p = in(file); wjb_put(&q, "{\"path\":", 8); wj_quote((const uint8_t *)p, strlen(p), 0, &q); wjb_put(&q, more, strlen(more)); wjb_put(&q, "}", 1);
    o.n = 0; const int rc = f((const char *)q.p, q.n, &o, err, sizeof err); wjb_put(&o, "", 1); free(q.p); return rc;
}
#define N(file, more) ask(vcol_notes, file, more)
#define L(file, more) ask(vcol_filelog, file, more)
#define I(file, more) ask(vcol_identity, file, more)
static int conf(const char *what) { o.n = 0; const int rc = vcol_config(dir, what, strlen(what), &o, err, sizeof err); wjb_put(&o, "", 1); return rc; }
static uint8_t *slurp(const char *p, size_t *n) { FILE *f = fopen(p, "rb"); *n = 0; if (!f) return NULL; uint8_t *b = (uint8_t *)malloc(1 << 22); *n = fread(b, 1, 1 << 22, f); fclose(f); return b; }
static void spit(const char *p, const uint8_t *b, size_t n) { FILE *f = fopen(p, "wb"); IS(f && fwrite(b, 1, n, f) == n, "write %s", p); if (f) fclose(f); }
static int count(const char *t) { int n = 0; for (const char *p = (const char *)o.p; p && (p = strstr(p, t)); p += strlen(t)) n++; return n; }
static Vdb *data(const char *n) { VdbOpt q; memset(&q, 0, sizeof q); q.create = 1; Vdb *d = NULL; OK(vdb_open(in(n), &q, &d, err, sizeof err)); return d; }
static int run(Vdb *d, const char *q) { int rc = 0; for (const char *t = q; !rc && t && *t; ) { VdbResult *r = NULL; const char *next = NULL; rc = vdb_exec(d, t, NULL, 0, &next, &r, err, sizeof err); vdb_result_free(r); t = next; } return rc; }
static void uid(const char *file, char to[129]) { to[0] = 0; if (!I(file, "")) { const char *p = strstr((const char *)o.p, "\"uid\":\""); if (p) snprintf(to, 129, "%.128s", p + 7); } }

static void archive(void) {
    Vac *a = NULL; VacReport r; memset(&r, 0, sizeof r); VacPut it[2]; memset(it, 0, sizeof it); it[0].path = "2026/plan.txt"; it[0].data = "abc"; it[0].n = 3; it[1].path = "b.txt"; it[1].data = "xyz"; it[1].n = 3;
    char q[900]; mkdir(in("src"), 0755); { size_t z = 1; spit(in("src/c.txt"), (const uint8_t *)"c", z); }
    OK(vac_create(in("src"), in("arc.vcol"), NULL, &r, err, sizeof err)); VacOpen w; memset(&w, 0, sizeof w); w.flags = VAC_WRITE; OK(vac_open(in("arc.vcol"), &w, &a, err, sizeof err)); OK(vac_put(a, it, 2, NULL, &r, err, sizeof err)); OK(vac_close(a, err, sizeof err));
    OK(N("arc.vcol", ",\"do\":\"list\"")); HAS("\"of\":\"archive\",\"revision\":0"); HAS("\"objects\":[]"); OK(conf("{\"do\":\"list\"}")); HASNT("arc.avcol");
    OK(N("arc.vcol", ",\"do\":\"save\",\"revision\":0,\"objects\":[{\"kind\":\"archive\",\"text\":{\"title\":\"Backup\",\"views\":[\"new\"]}},{\"kind\":\"entry\",\"name\":\"2026/plan.txt\",\"text\":{\"title\":\"The plan\",\"tags\":[\"work\",\"x\"],\"later\":{\"a\":1}}},{\"kind\":\"entry\",\"name\":\"gone.txt\",\"text\":{}},{\"kind\":\"search\",\"name\":\"big\",\"text\":{\"for\":\"plan\",\"in\":[\"names\"]}}]")); HAS("{\"revision\":1,\"numbers\":[1,2,3,4]}");
    OK(N("arc.vcol", ",\"do\":\"list\",\"check\":true")); HAS("\"missing\":[{\"number\":3,\"kind\":\"entry\",\"name\":\"gone.txt\"}]"); HAS("\"name\":\"archive\""); OK(N("arc.vcol", ",\"do\":\"get\",\"number\":2")); HAS("\"later\":{\"a\":1}"); HAS("\"The plan\"");
    OK(conf("{\"do\":\"list\"}")); HAS("\"name\":\"arc.avcol\""); HAS("\"of\":\"arc.vcol\""); OK(conf("{\"do\":\"check\"}")); HAS("\"wrong\":0");
    /* refused, and nothing changes */
    NO(N("arc.vcol", ",\"do\":\"save\",\"revision\":0,\"objects\":[{\"kind\":\"view\",\"name\":\"v\",\"text\":{}}]"), VU_E_CONFLICT, "revision 1");
    NO(N("arc.vcol", ",\"do\":\"save\",\"objects\":[]"), VU_E_ARG, "revision"); NO(N("arc.vcol", ",\"do\":\"save\",\"revision\":1,\"objects\":[]"), VU_E_ARG, "objects"); NO(N("arc.vcol", ",\"do\":\"eat\""), VU_E_ARG, ""); NO(N("arc.vcol", ",\"nmae\":1"), VU_E_ARG, "nmae");
    NO(N("arc.vcol", ",\"do\":\"save\",\"revision\":1,\"objects\":[{\"kind\":\"entry\",\"name\":\"b.txt\",\"text\":{\"title\":7}}]"), VU_E_ARG, "'title' is a text"); NO(N("arc.vcol", ",\"do\":\"save\",\"revision\":1,\"objects\":[{\"kind\":\"entry\",\"name\":\"b.txt\",\"text\":{\"tags\":[1]}}]"), VU_E_ARG, "list of texts");
    NO(N("arc.vcol", ",\"do\":\"save\",\"revision\":1,\"objects\":[{\"kind\":\"entry\",\"name\":\"2026/plan.txt\",\"text\":{}}]"), VU_E_EXISTS, "already"); NO(N("arc.vcol", ",\"do\":\"save\",\"revision\":1,\"objects\":[{\"kind\":\"branch\",\"name\":\"1\",\"text\":{}}]"), VU_E_ARG, "not known here");
    NO(N("arc.vcol", ",\"do\":\"save\",\"revision\":1,\"objects\":[{\"kind\":\"view\",\"name\":\"v\"}]"), VU_E_ARG, "'text'"); NO(N("arc.vcol", ",\"do\":\"save\",\"revision\":1,\"objects\":[{\"number\":9,\"text\":{}}]"), VU_E_NOTFOUND, "9"); NO(N("arc.vcol", ",\"do\":\"get\",\"number\":9"), VU_E_NOTFOUND, "9");
    NO(N("arc.vcol", ",\"of\":\"files\""), VU_E_UNSUPPORTED, "no file system"); NO(N("arc.vcol", ",\"do\":\"drop\",\"revision\":1,\"numbers\":[1,77]"), VU_E_NOTFOUND, ""); OK(N("arc.vcol", "")); HAS("\"revision\":1"); IS(count("\"number\":") == 4, "all four are there");
    /* changed, called otherwise, dropped; numbers never come again */
    OK(N("arc.vcol", ",\"do\":\"save\",\"revision\":1,\"objects\":[{\"number\":4,\"name\":\"large\"},{\"number\":2,\"text\":{\"title\":\"Plan 2\"}}]")); OK(N("arc.vcol", ",\"do\":\"drop\",\"revision\":2,\"numbers\":[3,4]")); HAS("\"revision\":3"); OK(N("arc.vcol", ",\"do\":\"save\",\"revision\":3,\"objects\":[{\"kind\":\"view\",\"name\":\"n\",\"text\":{\"columns\":[\"name\"]}}]")); HAS("[5]");
    /* a second one of the same file: its versions */
    OK(N("arc.vcol", ",\"of\":\"versions\",\"do\":\"save\",\"revision\":0,\"objects\":[{\"kind\":\"keep\",\"name\":\"k\",\"text\":{\"days\":30}}]")); OK(conf("{\"do\":\"list\"}")); HAS("arc.avcol"); HAS("arc.vvcol");
    /* copied, moved, in a package */
    OK(vu_copy(in("arc.vcol"), in("arc2.vcol"), VU_CREATE, err, sizeof err)); OK(N("arc2.vcol", ",\"do\":\"get\",\"number\":2")); HAS("Plan 2"); OK(N("arc2.vcol", ",\"do\":\"save\",\"revision\":4,\"objects\":[{\"number\":2,\"text\":{\"title\":\"Plan 3\"}}]")); OK(N("arc.vcol", ",\"do\":\"get\",\"number\":2")); HAS("Plan 2"); OK(N("arc2.vcol", ",\"of\":\"versions\"")); HAS("\"keep\"");
    IS(!rename(in("arc2.vcol"), in("arc3.vcol")), "called otherwise by hand"); OK(N("arc3.vcol", ",\"do\":\"get\",\"number\":2")); HAS("Plan 3"); OK(N("arc3.vcol", ",\"do\":\"drop\",\"revision\":5,\"numbers\":[5]")); OK(conf("{\"do\":\"list\"}")); HAS("arc3.avcol"); HASNT("arc2.avcol"); OK(conf("{\"do\":\"check\"}")); HAS("\"wrong\":0");
    /* taken out, and damaged: refused, never read as something else */
    snprintf(q, sizeof q, "{\"do\":\"out\",\"name\":\"arc.avcol\",\"to\":\"%s\"}", in("x.bin")); OK(conf(q)); size_t n; uint8_t *b = slurp(in("x.bin"), &n); IS(b && n >= 512 && b[53] == 9, "taken out"); mkdir(in("d"), 0755);
    { size_t m; uint8_t *f = slurp(in("arc.vcol"), &m); spit(in("d/arc.vcol"), f, m); free(f); } int wrong = 0, tries = 0, mended = 0;
    spit(in("d/arc.avcol"), b, b ? n : 0); OK(N("d/arc.vcol", ",\"do\":\"get\",\"number\":2")); char good[2000]; snprintf(good, sizeof good, "%s", (char *)o.p);
    for (size_t k = 0; b && k < n; k += 7) {                         /* refused, or mended with its repair bytes: then it says what it said before */
        remove(in("d/Config.vcol")); b[k] ^= 0x20; FILE *f = fopen(in("d/arc.avcol"), "wb"); fwrite(b, 1, n, f); fclose(f); b[k] ^= 0x20; tries++;
        if (!N("d/arc.vcol", ",\"do\":\"get\",\"number\":2")) { if (strcmp(good, (char *)o.p)) wrong++; else mended++; }
    }
    printf("  %d of %d damaged ones were mended\n", mended, tries); IS(!wrong && mended, "%d of %d damaged ones said something else", wrong, tries); free(b);
}
static int said(const char *file, const char *kind, const char *name, const char *title) {      /* is there an object of this kind and name with this title? */
    char q[200], h[500]; snprintf(q, sizeof q, ",\"texts\":true,\"kind\":\"%s\"", kind); OK(N(file, q)); snprintf(h, sizeof h, "\"kind\":\"%s\",\"name\":\"%s\",\"text\":{\"title\":\"%s\"", kind, name, title); return strstr((char *)o.p, h) != NULL;
}
static void renamed(void) {                                           /* what is said about a file in an archive goes along when it gets another name */
    Vac *a = NULL; VacReport r; memset(&r, 0, sizeof r); VacOpen w; memset(&w, 0, sizeof w); w.flags = VAC_WRITE; VacPut it[4]; memset(it, 0, sizeof it); const char *const at[4] = {"d/x.txt", "d/in/y.txt", "dx.txt", "e.txt"};
    for (int k = 0; k < 4; k++) { it[k].path = at[k]; it[k].data = "abc"; it[k].n = 3; }
    OK(vac_create(in("src"), in("mv.vcol"), NULL, &r, err, sizeof err)); OK(vac_open(in("mv.vcol"), &w, &a, err, sizeof err)); OK(vac_put(a, it, 4, NULL, &r, err, sizeof err));
    OK(vac_move(a, "e.txt", "e1.txt", err, sizeof err)); OK(conf("{\"do\":\"list\"}")); HASNT("mv.avcol");      /* nothing was said: nothing is made */
    OK(N("mv.vcol", ",\"do\":\"save\",\"revision\":0,\"objects\":[{\"kind\":\"entry\",\"name\":\"d\",\"text\":{\"title\":\"D\"}},{\"kind\":\"entry\",\"name\":\"d/x.txt\",\"text\":{\"title\":\"X\"}},{\"kind\":\"entry\",\"name\":\"d/in/y.txt\",\"text\":{\"title\":\"Y\"}},{\"kind\":\"entry\",\"name\":\"dx.txt\",\"text\":{\"title\":\"DX\"}},{\"kind\":\"entry\",\"name\":\"f/x.txt\",\"text\":{\"title\":\"Old\"}},{\"kind\":\"search\",\"name\":\"d\",\"text\":{\"for\":\"d\"}}]"));
    OK(vac_move(a, "d", "f", err, sizeof err)); IS(said("mv.vcol", "entry", "f", "D") && said("mv.vcol", "entry", "f/x.txt", "X") && said("mv.vcol", "entry", "f/in/y.txt", "Y") && said("mv.vcol", "entry", "dx.txt", "DX"), "all below it, and no other");
    IS(said("mv.vcol", "entry", "d/x.txt", "Old"), "what had the new name is not lost"); HAS("\"revision\":2"); OK(N("mv.vcol", ",\"kind\":\"search\"")); IS(count("\"number\":") == 1 && strstr((char *)o.p, "\"name\":\"d\""), "a search keeps its name");
    /* in a transaction: only when it is done */
    OK(vac_begin(a, err, sizeof err)); OK(vac_move(a, "dx.txt", "g.txt", err, sizeof err)); IS(said("mv.vcol", "entry", "dx.txt", "DX"), "not yet"); OK(vac_rollback(a, err, sizeof err)); IS(said("mv.vcol", "entry", "dx.txt", "DX"), "never");
    OK(vac_begin(a, err, sizeof err)); OK(vac_move(a, "dx.txt", "t.txt", err, sizeof err)); OK(vac_move(a, "f/x.txt", "dx.txt", err, sizeof err)); OK(vac_move(a, "t.txt", "f/x.txt", err, sizeof err)); OK(vac_commit(a, &r, err, sizeof err));
    IS(said("mv.vcol", "entry", "dx.txt", "X") && said("mv.vcol", "entry", "f/x.txt", "DX"), "two change places");
    NO(vac_move(a, "none", "z", err, sizeof err), VU_E_NOTFOUND, ""); OK(vac_close(a, err, sizeof err)); OK(N("mv.vcol", ",\"check\":true")); const char *m = strstr((char *)o.p, "\"missing\""); IS(m && strstr(m, "d/x.txt") && !strstr(m, "\"f"), "only the old one is missing");
    NO(N("mv.vcol", ",\"kind\":\"branch\""), VU_E_ARG, "branch");
    { WJBuf b = {0}; char x[100]; wjb_put(&b, ",\"do\":\"save\",\"revision\":3,\"objects\":[", 37); for (int k = 0; k < 200; k++) { snprintf(x, sizeof x, "%s{\"kind\":\"entry\",\"name\":\"n%d\",\"text\":{}}", k ? "," : "", k); wjb_put(&b, x, strlen(x)); } wjb_put(&b, "]", 2); OK(N("mv.vcol", (const char *)b.p)); HAS(",200,"); IS(strstr((char *)o.p, "]}"), "the numbers of many"); free(b.p); }
}
static void versions(void) {
    Vdb *d = data("ver.vcol"); OK(run(d, "CREATE TABLE t (a int); INSERT INTO t VALUES (1)")); OK(vdb_close(d, err, sizeof err)); Vvr *v = NULL; OK(vvr_init(in("ver.vcol"), NULL, &v, err, sizeof err)); { VvrBranch nb = {VVR_B_NEW, "dev", NULL, NULL, 0}; OK(vvr_branch(v, &nb, err, sizeof err)); } vvr_close(v);
    OK(N("ver.vcol", ",\"do\":\"save\",\"revision\":0,\"objects\":[{\"kind\":\"version\",\"name\":\"1\",\"text\":{\"title\":\"First\"}},{\"kind\":\"version\",\"name\":\"99\",\"text\":{}},{\"kind\":\"branch\",\"name\":\"1\",\"text\":{\"title\":\"Trial\"}},{\"kind\":\"branch\",\"name\":\"77\",\"text\":{\"place\":2}},{\"kind\":\"versions\",\"text\":{\"title\":\"Sales\"}}]"));
    OK(N("ver.vcol", ",\"check\":true")); HAS("\"of\":\"versions\""); const char *m = strstr((const char *)o.p, "\"missing\""); IS(m && strstr(m, "\"99\"") && strstr(m, "\"77\"") && !strstr(m, "\"1\""), "two are missing, and neither the version nor the branch 1");
    NO(N("ver.vcol", ",\"do\":\"save\",\"revision\":1,\"objects\":[{\"kind\":\"branch\",\"name\":\"main\",\"text\":{}}]"), VU_E_ARG, "its number"); NO(N("ver.vcol", ",\"do\":\"save\",\"revision\":1,\"objects\":[{\"kind\":\"branch\",\"name\":\"5\",\"text\":{\"place\":-1}}]"), VU_E_ARG, "number from 0");
}
static void files(void) {
    OK(vfs_make(in("fs.vcol"), VFS_LINUX, 0, err, sizeof err)); Vfs *s = NULL; OK(vfs_open(in("fs.vcol"), NULL, &s, err, sizeof err)); OK(vfs_folder(s, "/a", VFS_LINUX, 0755, err, sizeof err)); OK(vfs_put(s, "/a/f.txt", (const uint8_t *)"hello", 5, err, sizeof err)); VfsEntry e; memset(&e, 0, sizeof e); OK(vfs_stat(s, "/a/f.txt", &e, err, sizeof err)); const unsigned long long id = e.id; char q[600];
    snprintf(q, sizeof q, ",\"do\":\"save\",\"revision\":0,\"objects\":[{\"kind\":\"path\",\"name\":\"%llu\",\"text\":{\"title\":\"F\",\"path\":\"/a/f.txt\"}},{\"kind\":\"path\",\"name\":\"900\",\"text\":{\"path\":\"/a/none\"}},{\"kind\":\"view\",\"name\":\"/a\",\"text\":{\"as\":\"list\"}}]", id); OK(N("fs.vcol", q));
    OK(N("fs.vcol", ",\"check\":true")); HAS("\"of\":\"files\""); const char *m = strstr((const char *)o.p, "\"missing\""); IS(m && strstr(m, "\"900\"") && count("\"number\":") == 4, "one is missing"); HAS("\"filtered\":true");
    OK(vfs_folder(s, "/b", -1, 0, err, sizeof err)); OK(vfs_move(s, "/a/f.txt", "/b/g.txt", 0, err, sizeof err)); OK(N("fs.vcol", ",\"check\":true")); IS(count("\"number\":") == 4, "moved is not gone");
    NO(N("fs.vcol", ",\"do\":\"save\",\"revision\":1,\"objects\":[{\"kind\":\"mount\",\"name\":\"m\",\"text\":{\"path\":\"/mnt\"}}]"), VU_E_ARG, "no business"); OK(N("fs.vcol", ",\"do\":\"save\",\"revision\":1,\"objects\":[{\"kind\":\"mount\",\"name\":\"m\",\"text\":{\"read_only\":true,\"cache\":64}}]")); OK(vfs_close(s, err, sizeof err));
}
static void identity(void) {
    char a[129], b[129], c[129]; Vdb *d = data("id1.vcol"); OK(run(d, "CREATE TABLE t (a int); INSERT INTO t VALUES (1)")); OK(vdb_close(d, err, sizeof err)); uid("id1.vcol", a); IS(strlen(a) == 128, "a uid"); HAS("\"kind\":\"data\""); HAS("\"of\":null,\"member\":null");
    size_t n; uint8_t *f = slurp(in("id1.vcol"), &n); spit(in("id2.vcol"), f, n); free(f); uid("id2.vcol", b); IS(!strcmp(a, b), "a copy by hand is the same file"); OK(I("id2.vcol", ",\"do\":\"new\"")); uid("id2.vcol", b); uid("id1.vcol", c); IS(strcmp(a, b) && !strcmp(a, c), "a file of its own now"); IS(!memcmp(a, c, 128), "the first one stays");
    d = data("id2.vcol"); IS(vdb_rows(d, "t", err, sizeof err) == 1, "its rows"); OK(vdb_close(d, err, sizeof err)); NO(I("none.vcol", ""), VU_E_NOTFOUND, "none"); spit(in("text.vcol"), (const uint8_t *)"hello", 5); NO(I("text.vcol", ""), VU_E_UNSUPPORTED, "no Vcol file"); NO(I("id1.vcol", ",\"do\":\"old\""), VU_E_ARG, ""); OK(I("Config.vcol", "")); HAS("\"kind\":\"config\"");
}

/* ---- the log */
static void logged(void) {
    Vdb *d = data("log.vcol"); OK(run(d, "CREATE TABLE t (a int, b text)")); OK(L("log.vcol", ",\"do\":\"state\"")); IS(!strcmp((char *)o.p, "{\"on\":false,\"exists\":false}"), "off is the default"); NO(L("log.vcol", ",\"do\":\"list\""), VU_E_NOTFOUND, "no log"); OK(L("log.vcol", ",\"do\":\"off\"")); HAS("\"exists\":false");
    OK(L("log.vcol", ",\"do\":\"on\"")); HAS("\"on\":true,\"exists\":true,\"records\":0"); OK(run(d, "INSERT INTO t VALUES (1, 'top secret value')")); IS(run(d, "INSERT INTO nowhere VALUES ('hidden words')"), "an error"); OK(run(d, "UPDATE t SET a = 2 WHERE a = 1")); OK(vdb_close(d, err, sizeof err));
    OK(L("log.vcol", ",\"do\":\"flush\"")); HAS("\"whole\":true"); OK(L("log.vcol", ",\"do\":\"list\"")); IS(count("\"number\":") >= 3, "at least three"); HASNT("secret"); HASNT("hidden"); HASNT("nowhere"); HAS("\"level\":\"warning\""); const int all = count("\"number\":");
    OK(L("log.vcol", ",\"do\":\"list\",\"limit\":1")); IS(count("\"number\":") == 1, "one"); OK(L("log.vcol", ",\"do\":\"list\",\"level\":\"warning\"")); IS(count("\"number\":") >= 1 && !count("\"info\""), "only warnings"); OK(L("log.vcol", ",\"do\":\"list\",\"to\":1000")); HAS("\"records\":[]"); NO(L("log.vcol", ",\"do\":\"list\",\"level\":\"loud\""), VU_E_ARG, ""); NO(L("log.vcol", ",\"do\":\"sing\""), VU_E_ARG, "");
    OK(conf("{\"do\":\"list\"}")); HAS("log.vcol.log"); OK(conf("{\"do\":\"check\"}")); HAS("\"wrong\":0"); { FILE *z = fopen(in("log.vcol.log"), "rb"); IS(!z, "nothing beside"); if (z) fclose(z); };
    /* a copy starts without one; a new name takes it along; off keeps it, and writes nothing */
    OK(vu_copy(in("log.vcol"), in("log2.vcol"), VU_CREATE, err, sizeof err)); OK(L("log2.vcol", ",\"do\":\"state\"")); HAS("\"exists\":false"); OK(vdb_move(in("log.vcol"), in("log3.vcol"), err, sizeof err)); OK(L("log3.vcol", ",\"do\":\"state\"")); HAS("\"on\":true"); OK(L("log3.vcol", ",\"do\":\"list\"")); IS(count("\"number\":") >= all, "all came along");
    OK(L("log3.vcol", ",\"do\":\"off\"")); HAS("\"on\":false,\"exists\":true"); OK(L("log3.vcol", ",\"do\":\"list\"")); const int still = count("\"number\":"); d = data("log3.vcol"); OK(run(d, "INSERT INTO t VALUES (5, 'x')")); OK(vdb_close(d, err, sizeof err)); OK(L("log3.vcol", ",\"do\":\"flush\"")); OK(L("log3.vcol", ",\"do\":\"list\"")); IS(count("\"number\":") == still, "nothing new while off");
    OK(L("log3.vcol", ",\"do\":\"on\"")); d = data("log3.vcol"); for (int k = 0; k < 300; k++) if (run(d, "INSERT INTO t VALUES (6, 'y')")) { IS(0, "insert"); break; } OK(vdb_close(d, err, sizeof err)); OK(L("log3.vcol", ",\"do\":\"flush\"")); OK(L("log3.vcol", ",\"do\":\"list\",\"limit\":10000")); IS(count("\"number\":") >= still + 300, "%d after 300 more", count("\"number\":")); HAS("\"whole\":true");
    /* every damage: found, and what stands before it can be read */
    char q[900]; snprintf(q, sizeof q, "{\"do\":\"out\",\"name\":\"log3.vcol.log\",\"to\":\"%s\"}", in("l.bin")); OK(conf(q)); size_t n; uint8_t *b = slurp(in("l.bin"), &n), *f; size_t m; f = slurp(in("log3.vcol"), &m); mkdir(in("e"), 0755); spit(in("e/log3.vcol"), f, m); free(f); int missed = 0, tries = 0;
    for (size_t k = 0; b && k < n; k += 1 + n / 400) { b[k] ^= 4; FILE *w = fopen(in("e/log3.vcol.log"), "wb"); fwrite(b, 1, n, w); fclose(w); b[k] ^= 4; tries++; if (!L("e/log3.vcol", ",\"do\":\"state\"") && !strstr((char *)o.p, "\"whole\":false")) { missed++; if (missed < 4) printf("  byte %d of %d\n", (int)k, (int)n); } }
    IS(!missed, "%d of %d damages were not seen", missed, tries);
    if (b) { spit(in("e/log3.vcol.log"), b, n - 5); OK(L("e/log3.vcol", ",\"do\":\"state\"")); HAS("\"whole\":false"); d = data("e/log3.vcol"); OK(run(d, "INSERT INTO t VALUES (7, 'z')")); OK(vdb_close(d, err, sizeof err)); OK(L("e/log3.vcol", ",\"do\":\"flush\"")); HAS("\"whole\":true"); OK(L("e/log3.vcol", ",\"do\":\"list\"")); IS(count("\"number\":") > 0, "it goes on"); } free(b);
    OK(L("log3.vcol", ",\"do\":\"discard\"")); HAS("\"exists\":false"); OK(conf("{\"do\":\"list\"}")); HASNT("log3.vcol.log"); d = data("log3.vcol"); OK(run(d, "INSERT INTO t VALUES (8, 'x')")); OK(vdb_close(d, err, sizeof err)); OK(L("log3.vcol", ",\"do\":\"flush\"")); HAS("\"exists\":false");
    NO(L("none.vcol", ""), VU_E_NOTFOUND, "none"); NO(L("Config.vcol", ",\"do\":\"on\""), VU_E_UNSUPPORTED, "with data");
}
#ifndef _WIN32
static void many(void) {                                              /* programs at the same time, one of them killed: the file stays good, and all that ended well is in there */
    Vdb *d = data("many.vcol"); OK(run(d, "CREATE TABLE t (a int)")); OK(vdb_close(d, err, sizeof err)); OK(L("many.vcol", ",\"do\":\"on\"")); pid_t p[4];
    for (int k = 0; k < 4; k++) if (!(p[k] = fork())) { VdbOpt w; memset(&w, 0, sizeof w); w.wait_ms = 60000; int no = 0; for (int z = 0; z < (k == 3 ? 100000 : 15); z++) { Vdb *x = NULL; if (vdb_open(in("many.vcol"), &w, &x, err, sizeof err) || run(x, "INSERT INTO t VALUES (1)")) no = 1; vdb_close(x, err, sizeof err); } exit(no); }
    usleep(700000); kill(p[3], SIGKILL); int good = 1; for (int k = 0; k < 4; k++) { int st; waitpid(p[k], &st, 0); if (k < 3 && (!WIFEXITED(st) || WEXITSTATUS(st))) good = 0; }
    IS(good, "all writers ended well"); OK(L("many.vcol", ",\"do\":\"state\"")); HAS("\"whole\":true"); OK(L("many.vcol", ",\"do\":\"list\",\"limit\":10000")); IS(count("\"event\":\"saved\"") + count("\"event\":\"command\"") >= 45, "%d saved", count("\"event\":\"saved\"")); OK(conf("{\"do\":\"check\"}")); HAS("\"wrong\":0");
}
#endif
int main(int n, char **a) {
    if (n < 2) return 2;
    snprintf(dir, sizeof dir, "%s", a[1]);
    archive(); renamed(); versions(); files(); identity(); logged();
#ifndef _WIN32
    many();
#endif
    printf("notes: %d checks, %d mistakes\n", checks, bad); return bad != 0;
}
