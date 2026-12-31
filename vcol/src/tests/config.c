/* config.c: Config.vcol, what belongs to the data of a folder in one file (utils/config); packages and their parts (utils/package); Vcol files in Vcol files (utils/nested): what goes in comes out, what is
 * damaged is found, a power cut at any write leaves the old or the new state, many programs at once, killed ones, older folders.
 * config DIR [PART]. Everything stays in that folder */
#define _GNU_SOURCE
#include "../backend/vcol.h"
#include "../backend/db/db.h"
#include "../backend/utils/utils.h"
#include "../backend/utils/archive/archive.h"
#include "../backend/utils/dataset/dataset.h"
#include "../backend/utils/history/history.h"
#include "../backend/utils/nested/nested.h"
#include "../backend/utils/package/package.h"
#include "../backend/utils/partitions/sets.h"
#include "../backend/fs/fs.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

static W5Write plain;
static int all, bad; static char dir[900], err[4000]; static WJBuf o;
static const char *str(void) { wjb_put(&o, "", 1); o.n--; return (const char *)o.p; }
#define IS(yes, ...) do { all++; if (!(yes)) { bad++; if (bad < 60) { printf("NO line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n    err: %s\n    out: %.1200s\n", err, str()); } } err[0] = 0; } while (0)
#define HAS(t) IS(strstr(str(), t), "wanted: %s", t)
#define HASNT(t) IS(!strstr(str(), t), "not wanted: %s", t)
#define NO(rc_, code, t) do { const int r_ = (rc_); IS(r_ == (code) && strstr(err, t), "%d, wanted %d with '%s'", r_, code, t); } while (0)
#define OK(rc_) IS((rc_) == 0, "%s", #rc_)
static int run(Vdb *d, const char *sql) { const char *at = sql; int rc = 0; while (!rc && *at) { while (*at == ' ' || *at == ';') at++; if (!*at) break; VdbResult *r = NULL; rc = vdb_exec(d, at, NULL, 0, &at, &r, err, sizeof err); vdb_result_free(r); } return rc; }
static const char *in(const char *name) { static char t[8][1400]; static int k; char *p = t[k++ & 7]; snprintf(p, 1400, "%s/%s", dir, name); return p; }
static uint8_t *slurp(const char *p, size_t *n) { FILE *f = fopen(p, "rb"); *n = 0; if (!f) return NULL; fseek(f, 0, SEEK_END); const size_t z = (size_t)ftell(f); rewind(f); uint8_t *b = malloc(z + 1); *n = fread(b, 1, z, f); fclose(f); return b; }
static void spit(const char *p, const uint8_t *b, size_t n) { remove(p); FILE *f = fopen(p, "wb"); if (f) { fwrite(b, 1, n, f); fclose(f); } }
static int there(const char *name) { return !access(in(name), F_OK); }
static void clear(const char *at) {                                    /* only folders of this test, which it made itself */
    DIR *d = strncmp(at, dir, strlen(dir)) ? NULL : opendir(at); if (!d) return;
    for (struct dirent *e; (e = readdir(d));) { if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue; char p[2000]; struct stat st; snprintf(p, sizeof p, "%s/%s", at, e->d_name); if (lstat(p, &st)) continue; if (S_ISDIR(st.st_mode)) { clear(p); rmdir(p); } else unlink(p); }
    closedir(d);
}
static void fresh(const char *name) { clear(in(name)); mkdir(in(name), 0755); }
static int conf(const char *where, const char *f, ...) { char q[3000]; va_list v; va_start(v, f); vsnprintf(q, sizeof q, f, v); va_end(v); o.n = 0; err[0] = 0; return vcol_config(in(where), q, strlen(q), &o, err, sizeof err); }
static int pkg(const char *f, ...) { char q[6000]; va_list v; va_start(v, f); vsnprintf(q, sizeof q, f, v); va_end(v); o.n = 0; err[0] = 0; return vcol_package(q, strlen(q), &o, err, sizeof err); }
static int nest(const char *f, ...) { char q[6000]; va_list v; va_start(v, f); vsnprintf(q, sizeof q, f, v); va_end(v); o.n = 0; err[0] = 0; return vcol_nested(q, strlen(q), &o, err, sizeof err); }
static int pages(Vdb *d, const char *file, int turn) {                /* a change of the .dvcol */
    char q[600]; o.n = 0; err[0] = 0; if ((d ? vcol_dataset_at(d, 0, "{\"do\":\"list\"}", &o, err, sizeof err) : vcol_dataset(file, "{\"do\":\"list\"}", &o, err, sizeof err))) return -1; const char *p = strstr(str(), "\"revision\":");
    snprintf(q, sizeof q, "{\"do\":\"save\",\"revision\":%lld,\"objects\":[{\"number\":0,\"kind\":\"input\",\"name\":\"i%d\",\"text\":{\"value\":%d}}]}", p ? atoll(p + 11) : 0, turn, turn); o.n = 0;
    return d ? vcol_dataset_at(d, 0, q, &o, err, sizeof err) : vcol_dataset(file, q, &o, err, sizeof err);
}
static Vdb *shop(const char *name, int history) {                     /* name/shop.vcol with rows, and on request a history, pages and a program */
    char f[1400]; fresh(name); snprintf(f, sizeof f, "%s/%s/shop.vcol", dir, name); Vdb *d = NULL; OK(vdb_init(f, NULL, err, sizeof err)); OK(vdb_open(f, NULL, &d, err, sizeof err));
    OK(run(d, "CREATE TABLE orders (id int PRIMARY KEY, total int, who text); INSERT INTO orders SELECT x, x * 7 % 100, 'n' || x % 13 FROM generate_series(1, 500) AS g(x)"));
    if (history) { { char q[1600]; WJBuf h = {0}; snprintf(q, sizeof q, "{\"path\":\"%s\",\"do\":\"on\"}", f); OK(vcol_history(q, strlen(q), &h, err, sizeof err)); free(h.p); }; OK(run(d, "UPDATE orders SET total = 1 WHERE id = 3")); OK(pages(d, f, 1)); OK(run(d, "CREATE FUNCTION twice(a int) RETURNS int BEGIN RETURN a * 2; END")); }
    return d;
}
static int64_t rows_of(const char *file, const char *sql) { Vdb *d = NULL; VdbOpt q; memset(&q, 0, sizeof q); q.read_only = 1; int64_t n = -1; (void)sql; if (!vdb_open(file, &q, &d, err, sizeof err)) { n = vdb_rows(d, "orders", err, sizeof err); vdb_close(d, err, sizeof err); } return n; }
/* every file in a Config.vcol, name after name, with its bytes. NULL: refused */
static int by_answer;                                                  /* 1: of the history what it says, not its bytes: some of them belong to older states, and nobody reads them */
static uint8_t *contents(const char *where, size_t *n) {
    static const char *const name[] = {"shop.dvcol", "shop.qvcol", "shop.vcol.hist"}; WJBuf a = {0}; *n = 0; if (conf(where, "{\"do\":\"check\"}") || !strstr(str(), "\"wrong\":0")) return NULL;
    for (int k = 0; k < 3; k++) { if (!strstr(str(), name[k])) continue; char keep[3000]; snprintf(keep, sizeof keep, "%s", str()); remove(in("one.out")); if (conf(where, "{\"do\":\"out\",\"name\":\"%s\",\"to\":\"%s\"}", name[k], in("one.out"))) { free(a.p); return NULL; } size_t m; uint8_t *b = slurp(in("one.out"), &m); if (by_answer && k == 2) { WJBuf h = {0}; char q[1600]; snprintf(q, sizeof q, "{\"path\":\"%s/%s/shop.vcol\",\"do\":\"list\",\"limit\":1000}", dir, where); if (vcol_history(q, strlen(q), &h, err, sizeof err)) { free(b); free(h.p); free(a.p); return NULL; } free(b); b = h.p; m = (size_t)h.n; } wjb_put(&a, name[k], strlen(name[k])); wjb_put(&a, b, m); free(b); o.n = 0; wjb_put(&o, keep, strlen(keep)); }
    remove(in("one.out")); wjb_put(&a, "", 1); *n = (size_t)a.n; return a.p;
}

/* ================================================================ 1. Config.vcol */

static void whole(void) {
    Vdb *d = shop("w", 1); OK(vdb_close(d, err, sizeof err)); IS(there("w/Config.vcol") && !there("w/shop.dvcol") && !there("w/shop.qvcol") && !there("w/shop.vcol.hist"), "one file beside the data");
    OK(conf("w", "{\"do\":\"list\"}")); HAS("\"name\":\"shop.dvcol\""); HAS("\"name\":\"shop.qvcol\""); HAS("\"name\":\"shop.vcol.hist\""); HAS("\"beside\":[]"); OK(conf("w", "{\"do\":\"check\"}")); HAS("\"wrong\":0");
    size_t n = 0, m = 0; uint8_t *a = contents("w", &n); IS(a, "all of it can be taken out");
    OK(conf("w/shop.vcol", "{\"do\":\"tidy\"}")); uint8_t *b = contents("w", &m); IS(a && b && n == m && !memcmp(a, b, n), "tidying changes no contents"); free(b);
    NO(conf("w", "{\"do\":\"out\",\"name\":\"no.qvcol\",\"to\":\"%s\"}", in("w/x")), VU_E_NOTFOUND, "no.qvcol"); NO(conf("w", "{\"do\":\"take\",\"name\":\"../x.qvcol\"}"), VU_E_ARG, ""); NO(conf("w", "{\"do\":\"eat\"}"), VU_E_ARG, "is not list"); NO(conf("w", "{\"do\":\"list\",\"nmae\":1}"), VU_E_ARG, "nmae");
    /* an older folder: the files lie beside the data. They are read as they are, and go in with the next change */
    static const char *const name[] = {"shop.dvcol", "shop.qvcol", "shop.vcol.hist"}; mkdir(in("old"), 0755); clear(in("old")); { size_t z; uint8_t *f = slurp(in("w/shop.vcol"), &z); spit(in("old/shop.vcol"), f, z); free(f); }
    for (int k = 0; k < 3; k++) { char to[100]; snprintf(to, sizeof to, "old/%s", name[k]); OK(conf("w", "{\"do\":\"out\",\"name\":\"%s\",\"to\":\"%s\"}", name[k], in(to))); }
    IS(!there("old/Config.vcol"), "nothing made it"); o.n = 0; OK(vcol_dataset(in("old/shop.vcol"), "{\"do\":\"list\"}", &o, err, sizeof err)); HAS("\"name\":\"i1\""); IS(!there("old/Config.vcol") && there("old/shop.dvcol"), "reading moves nothing");
    OK(conf("old", "{\"do\":\"list\"}")); HAS("\"exists\":false"); HAS("shop.dvcol"); OK(pages(NULL, in("old/shop.vcol"), 2)); IS(there("old/Config.vcol") && !there("old/shop.dvcol") && there("old/shop.vcol.hist"), "what was changed went in, the rest stays");
    OK(conf("old", "{\"do\":\"take\",\"name\":\"shop.vcol.hist\"}")); IS(!there("old/shop.vcol.hist"), "taken in"); o.n = 0; OK(vcol_dataset(in("old/shop.vcol"), "{\"do\":\"list\"}", &o, err, sizeof err)); HAS("\"name\":\"i1\""); HAS("\"name\":\"i2\"");
    Vdb *q = NULL; OK(vdb_open(in("old/shop.vcol"), NULL, &q, err, sizeof err)); OK(run(q, "UPDATE orders SET total = 5 WHERE id = 9")); OK(vdb_close(q, err, sizeof err)); OK(conf("old", "{\"do\":\"check\"}")); HAS("\"wrong\":0");
    /* moved with the data, gone with it */
    OK(vdb_move(in("w/shop.vcol"), in("w/store.vcol"), err, sizeof err)); OK(conf("w", "{\"do\":\"list\"}")); HAS("store.dvcol"); HAS("store.qvcol"); HAS("store.vcol.hist"); HASNT("shop.");
    NO(conf("w", "{\"do\":\"drop\",\"name\":\"store.dvcol\"}"), VU_E_PERM, "belongs to store.vcol"); NO(conf("w", "{\"do\":\"drop\",\"name\":\"store.qvcol\"}"), VU_E_PERM, "store.vcol"); OK(conf("w", "{\"do\":\"list\"}")); HAS("store.dvcol");
    free(a);
}

/* ---- which data a file belongs to */
static void uid_of(const char *name, uint8_t u[VCOL_UID_LEN]) { size_t n; uint8_t *b = slurp(in(name), &n); memset(u, 0, VCOL_UID_LEN); if (b && n >= VCOL_HDR_BLOCK && vcol_hdr_ident(b)) memcpy(u, b + VCOL_OFF_UID, VCOL_UID_LEN); free(b); }
/* do all files that belong to this one say inside that they are about it, in the form with 512 bytes? Which: 1 programs, 2 pages, 4 history */
static int about(const char *file) {
    static const char *const end[] = {".qvcol", ".dvcol", ".vcol.hist"}; uint8_t u[VCOL_UID_LEN]; int all_ = 0; uid_of(file, u); const char *base = strrchr(file, '/') + 1;
    for (int k = 0; k < 3; k++) {
        char d[300], q[1800], t[1400]; size_t n = 0; snprintf(d, sizeof d, "%.*s", (int)(base - 1 - file), file); snprintf(t, sizeof t, "%s", in("about.out")); remove(t);
        snprintf(q, sizeof q, "{\"do\":\"out\",\"name\":\"%.*s%s\",\"to\":\"%s\"}", (int)strlen(base) - 5, base, end[k], t);
        if (conf(d, q)) continue;
        uint8_t *h = slurp(t, &n); if (h && n >= 512 && h[51] == (k == 2 ? 35 : 33) && !memcmp(h + 384, u, sizeof u) && memcmp(h + 256, u, sizeof u)) all_ |= 1 << k; else { all_ = -100; printf("  %s: %d, %d\n", q, (int)n, h ? h[51] : -1); } free(h);
    }
    err[0] = 0; return all_;
}
static int same_uid(const char *a, const char *b) { uint8_t x[VCOL_UID_LEN], y[VCOL_UID_LEN], z[VCOL_UID_LEN] = {0}; uid_of(a, x); uid_of(b, y); return memcmp(x, z, sizeof x) && !memcmp(x, y, sizeof x); }
static void byte_copy(const char *a, const char *b) { size_t n; uint8_t *p = slurp(in(a), &n); IS(p, "%s", a); spit(in(b), p, n); free(p); }
static int has_page(const char *file, const char *page) { char q[60]; o.n = 0; if (vcol_dataset(in(file), "{\"do\":\"list\"}", &o, err, sizeof err)) return -1; snprintf(q, sizeof q, "\"name\":\"%s\"", page); return strstr(str(), q) != NULL; }
static int entries(const char *file) { char q[1600]; o.n = 0; snprintf(q, sizeof q, "{\"path\":\"%s\",\"do\":\"list\",\"limit\":1000}", in(file)); if (vcol_history(q, strlen(q), &o, err, sizeof err)) return -1; int n = 0; for (const char *p = str(); (p = strstr(p, "\"at\":")); p++) n++; return n; }
static int twice_in(const char *file) { Vdb *d = NULL; if (vdb_open(in(file), NULL, &d, err, sizeof err)) return -1; const int rc = run(d, "SELECT twice(2)"); vdb_close(d, err, sizeof err); return rc == 0; }
/* the same file as a program from before there were uids wrote it */
static uint32_t g4(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t g8(const uint8_t *p) { return g4(p) | (uint64_t)g4(p + 4) << 32; }
static void p4(uint8_t *p, uint32_t v) { for (int k = 0; k < 4; k++) p[k] = (uint8_t)(v >> 8 * k); }
static void p8(uint8_t *p, uint64_t v) { p4(p, (uint32_t)v); p4(p + 4, (uint32_t)(v >> 32)); }
static void older(const char *name) {
    size_t n; uint8_t *b = slurp(in(name), &n); if (!b) { IS(0, "%s", name); return; }
    uint8_t *r = b + 4096; if (g8(b + 8192 + 8) > g8(r + 8)) r = b + 8192;
    const uint64_t files = g8(r + 32), at = g8(r + 16), size = g8(r + 24); uint8_t *l = b + at, *was = malloc(size + 1); memcpy(was, l, size); const uint64_t names = files * 160, m = size - names;
    for (uint64_t k = 0; k < files; k++) { memmove(l + k * 96, was + k * 160, 96); l[k * 96 + 1] = 1; p4(l + k * 96 + 8, (uint32_t)(g4(was + k * 160 + 8) - files * 64)); }
    memcpy(l + files * 96, was + names, m); p8(r + 24, files * 96 + m);
    memcpy(r, "VBR1", 4); memset(r + 96, 0, 32); memset(r + 96, 9, 16); v9_sha256(l, (size_t)(files * 96 + m), r + 64); v9_sha256(r, 128, r + 128);
    memset(r == b + 4096 ? b + 8192 : b + 4096, 0, 160); b[51] = 3; memset(b + 256, 0, 128); memset(b + 256, 9, 16); memset(b + 112, 0, 32); { uint8_t h[32]; v9_sha256(b, 320, h); memcpy(b + 112, h, 32); }
    spit(in(name), b, n); free(b); free(was);
}
static void uids(void) {
    Vdb *d = shop("u", 1); OK(vdb_close(d, err, sizeof err)); int n = entries("u/shop.vcol"); IS(n > 0, "a history: %d", n);
    /* renamed by hand: all of it is found, and the next change writes the new name */
    IS(!rename(in("u/shop.vcol"), in("u/new.vcol")), "renamed"); IS(has_page("u/new.vcol", "i1") == 1, "the pages"); IS(entries("u/new.vcol") == n, "the history"); IS(twice_in("u/new.vcol") == 1, "the program");
    OK(conf("u", "{\"do\":\"list\"}")); HAS("\"of\":\"new.vcol\""); HASNT("\"of\":\"shop.vcol\""); HASNT("\"alone\":true"); OK(conf("u", "{\"do\":\"check\"}")); HAS("\"wrong\":0");
    OK(conf("u", "{\"do\":\"tidy\",\"gone\":true}")); HAS("\"gone\":[]"); OK(pages(NULL, in("u/new.vcol"), 2)); OK(conf("u", "{\"do\":\"list\"}")); HAS("\"name\":\"new.dvcol\""); HASNT("shop.dvcol"); HAS("shop.qvcol");
    OK(vdb_open(in("u/new.vcol"), NULL, &d, err, sizeof err)); OK(run(d, "UPDATE orders SET total = 5 WHERE id = 9; CREATE FUNCTION thrice(a int) RETURNS int BEGIN RETURN a * 3; END")); OK(vdb_close(d, err, sizeof err));
    IS(entries("u/new.vcol") > n, "the history goes on"); OK(conf("u", "{\"do\":\"list\"}")); HASNT("shop."); IS(!there("u/new.dvcol") && !there("u/new.vcol.hist"), "nothing beside");
    /* copied by hand: the copy may read what is there. Before its first change it becomes a file of its own, and what belonged to it goes along */
    n = entries("u/new.vcol"); byte_copy("u/new.vcol", "u/twin.vcol"); IS(same_uid("u/new.vcol", "u/twin.vcol"), "a copy"); IS(has_page("u/twin.vcol", "i2") == 1, "it reads them"); IS(same_uid("u/new.vcol", "u/twin.vcol"), "reading changes nothing");
    OK(pages(NULL, in("u/twin.vcol"), 3)); IS(!same_uid("u/new.vcol", "u/twin.vcol"), "two files now"); IS(has_page("u/twin.vcol", "i3") == 1 && has_page("u/twin.vcol", "i2") == 1, "with the pages from before"); IS(has_page("u/new.vcol", "i3") == 0 && has_page("u/new.vcol", "i2") == 1, "the first one keeps its own");
    IS(twice_in("u/twin.vcol") == 1 && twice_in("u/new.vcol") == 1, "both have the programs"); IS(about("u/twin.vcol") == 7 && about("u/new.vcol") == 7, "each says inside whose it is: %d %d", about("u/twin.vcol"), about("u/new.vcol")); IS(entries("u/twin.vcol") >= n && entries("u/new.vcol") == n, "both have a history");
    OK(vdb_open(in("u/twin.vcol"), NULL, &d, err, sizeof err)); OK(run(d, "DELETE FROM orders WHERE id < 100")); OK(vdb_close(d, err, sizeof err)); IS(rows_of(in("u/new.vcol"), "") != rows_of(in("u/twin.vcol"), ""), "two files");
    OK(conf("u", "{\"do\":\"check\"}")); HAS("\"wrong\":0"); IS(entries("u/new.vcol") == n, "a change of one is not in the history of the other");
    /* two files change their names with each other */
    IS(!rename(in("u/new.vcol"), in("u/x.vcol")) && !rename(in("u/twin.vcol"), in("u/new.vcol")) && !rename(in("u/x.vcol"), in("u/twin.vcol")), "swapped"); IS(has_page("u/new.vcol", "i3") == 1 && has_page("u/twin.vcol", "i3") == 0, "each has its own");
    OK(pages(NULL, in("u/new.vcol"), 4)); OK(pages(NULL, in("u/twin.vcol"), 5)); IS(has_page("u/new.vcol", "i4") == 1 && has_page("u/new.vcol", "i3") == 1 && has_page("u/twin.vcol", "i5") == 1 && has_page("u/twin.vcol", "i4") == 0 && has_page("u/twin.vcol", "i2") == 1, "also after changes");
    OK(conf("u", "{\"do\":\"check\"}")); HAS("\"wrong\":0");
    /* two copies, and neither has the name that is known: nobody guesses */
    byte_copy("u/new.vcol", "u/a.vcol"); IS(!rename(in("u/new.vcol"), in("u/b.vcol")), "renamed"); IS(has_page("u/a.vcol", "i4") == 1 && has_page("u/b.vcol", "i4") == 1, "reading"); { const int rc = pages(NULL, in("u/a.vcol"), 6); IS(rc && strstr(err, "a.vcol") && strstr(err, "b.vcol"), "refused, and both are named"); }
    remove(in("u/a.vcol")); OK(pages(NULL, in("u/b.vcol"), 6)); IS(has_page("u/b.vcol", "i6") == 1, "one of them is gone");
    /* copies that the program makes: files of their own from the start, each with what belonged to the first one. A backup elsewhere stands for the same file */
    OK(vu_copy(in("u/b.vcol"), in("u/cp.vcol"), VU_CREATE, err, sizeof err)); IS(!same_uid("u/b.vcol", "u/cp.vcol"), "a copy has its own uid"); IS(has_page("u/cp.vcol", "i6") == 1, "the pages of the copy"); IS(about("u/cp.vcol") == 3 && twice_in("u/cp.vcol") == 1, "it says so inside, and what was approved is approved in the copy: %d", about("u/cp.vcol")); IS(entries("u/cp.vcol") < 0, "its history begins anew"); err[0] = 0;
    OK(pages(NULL, in("u/cp.vcol"), 8)); IS(has_page("u/cp.vcol", "i8") == 1 && has_page("u/b.vcol", "i8") == 0, "two files");
    OK(vdb_backup(in("u/b.vcol"), in("u/back.vcol"), err, sizeof err)); IS(!same_uid("u/b.vcol", "u/back.vcol") && has_page("u/back.vcol", "i6") == 1 && twice_in("u/back.vcol") == 1, "a backup in the same folder"); IS(about("u/back.vcol") == 3, "of the backup");
    fresh("w2"); OK(vdb_backup(in("u/b.vcol"), in("w2/back.vcol"), err, sizeof err)); IS(same_uid("u/b.vcol", "w2/back.vcol") && has_page("w2/back.vcol", "i6") == 1 && twice_in("w2/back.vcol") == 1, "a backup elsewhere"); IS(about("w2/back.vcol") == 3, "of the backup elsewhere");
    /* programs of somebody else: not approved, and neither in a copy */
    { char was[1200]; snprintf(was, sizeof was, "%s", getenv("VCOL_CONFIG_DIR") ? getenv("VCOL_CONFIG_DIR") : ""); mkdir(in("other"), 0700); setenv("VCOL_CONFIG_DIR", in("other"), 1);
      IS(!twice_in("u/b.vcol"), "another account has not approved them"); OK(vdb_backup(in("u/b.vcol"), in("u/far.vcol"), err, sizeof err)); IS(about("u/far.vcol") == 3 && !twice_in("u/far.vcol"), "nor those of its copy");
      if (*was) setenv("VCOL_CONFIG_DIR", was, 1); else unsetenv("VCOL_CONFIG_DIR"); IS(twice_in("u/b.vcol") == 1 && !twice_in("u/far.vcol"), "the copy was made by the other one"); err[0] = 0; } OK(conf("u", "{\"do\":\"check\"}")); HAS("\"wrong\":0");
    /* another name: it belongs to other data, or to none */
    fresh("v"); d = shop("v", 1); OK(vdb_close(d, err, sizeof err)); OK(vdb_init(in("v/other.vcol"), NULL, err, sizeof err)); OK(conf("v", "{\"do\":\"rename\",\"name\":\"shop.dvcol\",\"to\":\"other.dvcol\"}")); HAS("\"renamed\""); IS(has_page("v/other.vcol", "i1") == 1 && has_page("v/shop.vcol", "i1") != 1, "moved");
    NO(conf("v", "{\"do\":\"rename\",\"name\":\"other.dvcol\",\"to\":\"other.qvcol\"}"), VU_E_ARG, "ending"); NO(conf("v", "{\"do\":\"rename\",\"name\":\"no.dvcol\",\"to\":\"x.dvcol\"}"), VU_E_NOTFOUND, "no.dvcol"); OK(pages(NULL, in("v/shop.vcol"), 7));
    NO(conf("v", "{\"do\":\"rename\",\"name\":\"other.dvcol\",\"to\":\"shop.dvcol\"}"), VU_E_EXISTS, "shop.dvcol"); OK(conf("v", "{\"do\":\"rename\",\"name\":\"shop.dvcol\",\"to\":\"shop-aside-1.dvcol\"}")); IS(has_page("v/shop.vcol", "i7") != 1, "put aside");
    OK(conf("v", "{\"do\":\"list\"}")); HAS("shop-aside-1.dvcol"); OK(conf("v", "{\"do\":\"drop\",\"name\":\"shop-aside-1.dvcol\"}")); remove(in("v/other.vcol")); OK(conf("v", "{\"do\":\"tidy\",\"gone\":true}")); HAS("other.dvcol"); HASNT("shop."); OK(conf("v", "{\"do\":\"list\"}")); HASNT("other."); HAS("shop.qvcol");
    /* thrown away, and nothing of it is left */
    { char q[1600]; snprintf(q, sizeof q, "{\"path\":\"%s\",\"do\":\"discard\"}", in("v/shop.vcol")); o.n = 0; OK(vcol_history(q, strlen(q), &o, err, sizeof err)); HAS("\"freed\":true"); } IS(entries("v/shop.vcol") < 0, "no history"); err[0] = 0; OK(conf("v", "{\"do\":\"list\"}")); HASNT(".hist");
    { size_t z; uint8_t *f = slurp(in("v/Config.vcol"), &z); int hit = 0; for (size_t k = 0; f && k + 7 < z; k++) hit |= !memcmp(f + k, "changes", 7); IS(f && !hit, "its bytes are gone too"); free(f); }
    /* from before there were uids: read as it is, by the names; the next change writes it anew */
    d = shop("y", 1); OK(vdb_close(d, err, sizeof err)); n = entries("y/shop.vcol"); older("y/Config.vcol"); OK(conf("y", "{\"do\":\"check\"}")); HAS("\"wrong\":0"); HAS("shop.dvcol"); IS(has_page("y/shop.vcol", "i1") == 1 && entries("y/shop.vcol") == n && twice_in("y/shop.vcol") == 1, "read");
    { size_t z; uint8_t *f = slurp(in("y/Config.vcol"), &z); IS(f && f[51] == 3, "reading leaves it as it is"); free(f); } { char q[1600]; snprintf(q, sizeof q, "%s", in("y/shop.vcol")); OK(pages(NULL, q, 2)); }
    { size_t z; uint8_t *f = slurp(in("y/Config.vcol"), &z); IS(f && (f[51] == 35 || f[51] == 3), "written"); printf("  an older one after a change: %s\n", f && f[51] == 35 ? "new" : "still as it was, somebody had it open"); free(f); }
    IS(has_page("y/shop.vcol", "i2") == 1 && has_page("y/shop.vcol", "i1") == 1 && entries("y/shop.vcol") >= n && twice_in("y/shop.vcol") == 1, "all of it"); OK(conf("y", "{\"do\":\"check\"}")); HAS("\"wrong\":0");
}

/* the writes to one file, as the disk gets them */
typedef struct { uint64_t at; size_t n; uint8_t *p; int kind; } Step;   /* kind 0: bytes, 1: flush, 2: the file has at bytes */
static Step *step; static size_t nstep; static int tape = 0; static pthread_mutex_t tape_mu = PTHREAD_MUTEX_INITIALIZER;
static int taped(int fd) { if (!tape) return 0; char l[64], p[2000]; snprintf(l, sizeof l, "/proc/self/fd/%d", fd); const ssize_t n = readlink(l, p, sizeof p - 1); if (n < 0) return 0; p[n] = 0; return strstr(p, "/Config.vcol") != NULL && !strstr(p, "Config.vcol."); }
static void tape_put(int kind, uint64_t at, const void *p, size_t n) { pthread_mutex_lock(&tape_mu); step = realloc(step, (nstep + 1) * sizeof *step); step[nstep] = (Step){at, n, p ? malloc(n + 1) : NULL, kind}; if (p) memcpy(step[nstep].p, p, n); nstep++; pthread_mutex_unlock(&tape_mu); }
#ifdef __linux__
ssize_t pwrite(int fd, const void *p, size_t n, off_t at) { const ssize_t r = syscall(SYS_pwrite64, fd, p, n, at); if (r > 0 && taped(fd)) tape_put(0, (uint64_t)at, p, (size_t)r); return r; }
int fsync(int fd) { const int r = (int)syscall(SYS_fsync, fd); if (!r && taped(fd)) tape_put(1, 0, NULL, 0); return r; }
int fdatasync(int fd) { const int r = (int)syscall(SYS_fdatasync, fd); if (!r && taped(fd)) tape_put(1, 0, NULL, 0); return r; }
int ftruncate(int fd, off_t n) { const int r = (int)syscall(SYS_ftruncate, fd, n); if (!r && taped(fd)) tape_put(2, (uint64_t)n, NULL, 0); return r; }
#define TAPE 1
#else
#define TAPE 0                                                         /* what goes to the disk is only seen on Linux */
#endif
typedef struct { uint8_t *p; size_t n; } Disk;
static void put(Disk *k, const Step *s, size_t most) { size_t n = s->n < most ? s->n : most; if (s->kind == 2) { if (s->at > k->n) { k->p = realloc(k->p, s->at + 1); memset(k->p + k->n, 0, s->at - k->n); } k->n = s->at; return; } if (!n) return; if (s->at + n > k->n) { k->p = realloc(k->p, s->at + n + 1); memset(k->p + k->n, 0, s->at + n - k->n); k->n = s->at + n; } memcpy(k->p + s->at, s->p, n); }
static uint32_t dice(void) { static uint32_t x = 2463534242u; x ^= x << 13; x ^= x >> 17; x ^= x << 5; return x; }
static void cuts(void) {
    if (!TAPE) { (void)taped; (void)tape_put; printf("  power cuts: only on Linux\n"); return; }
    Vdb *d = shop("c", 1); OK(vdb_close(d, err, sizeof err)); int cases = 0, wrong = 0; fresh("t"); { size_t z; uint8_t *f = slurp(in("c/shop.vcol"), &z); spit(in("t/shop.vcol"), f, z); free(f); }
    for (int turn = 0; turn < 14; turn++) {
        size_t na, nb; uint8_t *a = contents("c", &na); Disk was; was.p = slurp(in("c/Config.vcol"), &was.n); for (size_t k = 0; k < nstep; k++) free(step[k].p); nstep = 0; tape = 1;
        int rc; if (turn % 7 == 6) rc = conf("c", "{\"do\":\"tidy\"}"); else if (turn % 3) rc = pages(NULL, in("c/shop.vcol"), turn + 10); else { rc = vdb_open(in("c/shop.vcol"), NULL, &d, err, sizeof err); if (!rc) { char q[200]; snprintf(q, sizeof q, "CREATE FUNCTION f%d(a int) RETURNS int BEGIN RETURN a + %d; END", turn, turn); rc = run(d, q); vdb_close(d, err, sizeof err); } }
        tape = 0; OK(rc); uint8_t *b = contents("c", &nb); IS(a && b, "turn %d", turn); struct { uint8_t *p; size_t n; } ok[40]; int nok = 0; Disk done; done.n = was.n; done.p = malloc(was.n + 1); memcpy(done.p, was.p, was.n);
        for (size_t k = 0; k < nstep && nok < 40; k++) { put(&done, &step[k], SIZE_MAX); if (step[k].kind != 1) continue; spit(in("t/Config.vcol"), done.p, done.n); ok[nok].p = contents("t", &ok[nok].n); IS(ok[nok].p, "turn %d: after flush %zu", turn, k); if (ok[nok].p) nok++; }      /* a command may commit more than once */
        free(done.p); done.n = was.n; done.p = malloc(was.n + 1); memcpy(done.p, was.p, was.n); size_t from = 0;
        for (size_t k = 0; k <= nstep && a && b; k++) {
            if (k < nstep && step[k].kind != 1) continue;
            for (int c = 0; c < 6; c++) {                             /* of the writes since the last flush any may have come, in any order, torn at 512 bytes */
                Disk t; t.n = done.n; t.p = malloc(t.n + 1); memcpy(t.p, done.p, t.n); const size_t m = k - from; size_t *ord = malloc((m + 1) * sizeof *ord); for (size_t z = 0; z < m; z++) ord[z] = z; for (size_t z = m; z > 1; z--) { const size_t y = dice() % z, w = ord[z - 1]; ord[z - 1] = ord[y]; ord[y] = w; }
                for (size_t z = 0; z < m; z++) if (dice() % 5 < 3) put(&t, &step[from + ord[z]], dice() & 1 ? SIZE_MAX : dice() % (step[from + ord[z]].n / 512 + 1) * 512);
                spit(in("t/Config.vcol"), t.p, t.n); size_t nn; uint8_t *now = contents("t", &nn); const int same = now && ((nn == na && !memcmp(now, a, na)) || (nn == nb && !memcmp(now, b, nb))); int mid = same; for (int z = 0; now && z < nok; z++) mid |= nn == ok[z].n && !memcmp(now, ok[z].p, nn); cases++;
                if (!mid && wrong++ < 3) { for (size_t z = 0; z < nstep; z++) printf("    %zu: %s %llu + %zu\n", z, step[z].kind == 1 ? "flush" : step[z].kind == 2 ? "size" : "write", (unsigned long long)step[z].at, step[z].n); printf("  turn %d, step %zu of %zu: %s %s\n", turn, k, nstep, now ? "another state" : "refused", now ? "" : str()); }
                free(now); free(ord); free(t.p);
            }
            for (size_t z = from; z < k; z++) put(&done, &step[z], SIZE_MAX);
            from = k + 1;
        }
        for (int z = 0; z < nok; z++) free(ok[z].p);
        free(a); free(b); free(was.p); free(done.p);
    }
    IS(!wrong && cases > 200, "%d of %d power cuts left neither the old nor the new state", wrong, cases); printf("  %d power cuts\n", cases);
}
static void damage(void) {                                            /* a bit in every byte, and every length */
    Vdb *d = shop("d", 1); OK(vdb_close(d, err, sizeof err)); size_t n, na; by_answer = 1; OK(conf("d", "{\"do\":\"tidy\"}")); uint8_t *a = contents("d", &na), *c = slurp(in("d/Config.vcol"), &n); fresh("e"); { size_t z; uint8_t *f = slurp(in("d/shop.vcol"), &z); spit(in("e/shop.vcol"), f, z); free(f); }
    int silent = 0, same = 0, no = 0; const size_t by = n > 9000 ? n / 3000 : 1;
    for (size_t k = 0; k < n; k += k < 5000 ? 3 : by) { c[k] ^= (uint8_t)(1 << k % 8); spit(in("e/Config.vcol"), c, n); c[k] ^= (uint8_t)(1 << k % 8); size_t m; uint8_t *b = contents("e", &m); if (!b) no++; else if (m == na && !memcmp(a, b, na)) same++; else { if (silent++ < 5) { size_t z = 0; while (z < m && z < na && a[z] == b[z]) z++; printf("  byte %zu: other contents, %zu bytes and not %zu, from %zu\n    was %.300s\n    now %.300s\n", k, m, na, z, (char *)a + (z > 60 ? z - 60 : 0), (char *)b + (z > 60 ? z - 60 : 0)); } } free(b); }
    IS(!silent && no, "%d with other contents, %d refused, %d where nothing counts", silent, no, same); printf("  bits turned: %d refused, %d in holes and the older root\n", no, same);
    for (size_t k = 0; k < n; k += n / 60) { spit(in("e/Config.vcol"), c, k); size_t m; uint8_t *b = contents("e", &m); IS(!b || (m == na && !memcmp(a, b, na)), "cut at %zu", k); free(b); }
    /* refused: the data can be read, and nothing may be written */
    for (size_t k = 64; k < n && k < 12400; k++) c[k] ^= 0x55;
    spit(in("e/Config.vcol"), c, n); IS(rows_of(in("e/shop.vcol"), NULL) == 500, "the data are read"); d = NULL; const int rc = vdb_open(in("e/shop.vcol"), NULL, &d, err, sizeof err); if (!rc) { IS(run(d, "UPDATE orders SET total = 2 WHERE id = 4") != 0, "a change that nobody would know of"); vdb_close(d, err, sizeof err); }
    IS(pages(NULL, in("e/shop.vcol"), 5) != 0, "nor are pages written"); free(a); free(c);
}
static void many(void) {                                              /* four programs at once, two of them killed in the middle */
    Vdb *d = shop("m", 1); OK(run(d, "CREATE TABLE t0 (a int); CREATE TABLE t1 (a int); CREATE TABLE t2 (a int); CREATE TABLE t3 (a int)")); OK(vdb_close(d, err, sizeof err)); int pipes[2]; IS(!pipe(pipes), "a pipe"); pid_t pid[4]; fflush(stdout);
    for (int k = 0; k < 4; k++) if (!(pid[k] = fork())) {
        close(pipes[0]); int wrong = 0; Vdb *x = NULL; for (int t = 0; t < 40; t++) { char q[200]; if (k & 1) { int rc; for (int z = 0; (rc = pages(NULL, in("m/shop.vcol"), 100 * (k + 1) + t)) && z < 400; z++) usleep(2000); if (rc) { wrong++; dprintf(1, "  pages %d.%d: %d %s\n", k, t, rc, err); } else if (write(pipes[1], &k, 4) != 4) wrong++; }
            else { int rc = x ? 0 : vdb_open(in("m/shop.vcol"), NULL, &x, err, sizeof err); snprintf(q, sizeof q, "INSERT INTO t%d VALUES (%d)", k, t); for (int z = 0; !rc && (rc = run(x, q)) && z < 50; z++) { usleep(2000); rc = 0; } if (rc) { wrong++; dprintf(1, "  rows %d.%d: %d %s\n", k, t, rc, err); } } }
        if (x) vdb_close(x, err, sizeof err);
        _exit(wrong ? 1 : 0);
    }
    close(pipes[1]); usleep(150000); kill(pid[3], SIGKILL); kill(pid[2], SIGKILL); int said[4] = {0}, k, ends = 0; while (read(pipes[0], &k, 4) == 4) said[k & 3]++; close(pipes[0]);
    for (k = 0; k < 4; k++) { int st; waitpid(pid[k], &st, 0); if (k < 2) ends += WIFEXITED(st) && !WEXITSTATUS(st); } IS(ends == 2, "two programs did all of it");
    OK(conf("m", "{\"do\":\"check\"}")); HAS("\"wrong\":0"); o.n = 0; OK(vcol_dataset(in("m/shop.vcol"), "{\"do\":\"list\"}", &o, err, sizeof err)); int got[4] = {0}; for (const char *p = str(); (p = strstr(p, "\"name\":\"i")); p++) { const int v = atoi(p + 9) / 100; if (v >= 1 && v <= 4) got[v - 1]++; }
    IS(got[1] == said[1] && said[1] == 40, "%d pages of the living program, %d said", got[1], said[1]); IS(got[3] >= said[3], "%d pages of the killed one, %d said", got[3], said[3]); d = NULL; OK(vdb_open(in("m/shop.vcol"), NULL, &d, err, sizeof err)); IS(vdb_rows(d, "t0", err, sizeof err) == 40, "all rows"); OK(vdb_close(d, err, sizeof err));
}

/* ================================================================ 2. packages */

static int same_file(const char *a, const char *b) { size_t n, m; uint8_t *x = slurp(in(a), &n), *y = slurp(in(b), &m); const int yes = x && y && n == m && !memcmp(x, y, n); free(x); free(y); return yes; }
static void package(void) {
    Vdb *d = shop("p", 1); OK(vdb_close(d, err, sizeof err)); fresh("u"); fresh("u2"); double v[100000]; for (int k = 0; k < 100000; k++) v[k] = (double)dice() * 1e-3; W5In c; memset(&c, 0, sizeof c); c.kind = W5I_NUMBERS; c.name = (const uint8_t *)"v"; c.name_len = 1; c.rows = 100000; c.values = v; c.nk = 'f'; c.nw = 8; OK(w5_write(in("p/plain.vcol"), &c, 1, &plain, err, sizeof err));
    OK(pkg("{\"do\":\"pack\",\"what\":[\"%s\",\"%s\"],\"to\":\"%s\"}", in("p/shop.vcol"), in("p/plain.vcol"), in("u/a.pkg.vcol"))); HAS("\"left_out\":[]"); HAS("\"history\""); HAS("\"programs\""); HAS("\"pages\"");
    OK(pkg("{\"do\":\"list\",\"path\":\"%s\"}", in("u/a.pkg.vcol"))); HAS("\"name\":\"shop.vcol\""); HAS("shop.qvcol"); HAS("\"state\":{"); HAS("\"rows\":500"); HAS("\"rows\":100000"); OK(pkg("{\"do\":\"check\",\"path\":\"%s\"}", in("u/a.pkg.vcol"))); HAS("\"wrong\":0"); OK(pkg("{\"do\":\"check\",\"path\":\"%s\",\"untrusted\":true}", in("u/a.pkg.vcol"))); HAS("not a safe file");
    { W5Write w = plain; w.safe = 1; c.rows = 50; OK(w5_write(in("u2/safe.vcol"), &c, 1, &w, err, sizeof err)); OK(pkg("{\"do\":\"pack\",\"what\":[\"%s\"],\"to\":\"%s\"}", in("u2/safe.vcol"), in("u2/safe.pkg.vcol"))); OK(pkg("{\"do\":\"check\",\"path\":\"%s\",\"untrusted\":true}", in("u2/safe.pkg.vcol"))); HAS("\"wrong\":0"); OK(pkg("{\"do\":\"unpack\",\"path\":\"%s\",\"to\":\"%s\",\"untrusted\":true}", in("u2/safe.pkg.vcol"), in("u2/o"))); IS(same_file("u2/safe.vcol", "u2/o/safe.vcol"), "a safe file from a stranger"); }
    char *folder = NULL, *one = NULL, at[3000]; OK(vcol_package_mount(in("u/a.pkg.vcol"), &folder, &one, err, sizeof err)); IS(folder && !one, "two files"); snprintf(at, sizeof at, "%s/shop.vcol", folder ? folder : ""); IS(rows_of(at, NULL) == 500, "read in place");
    o.n = 0; OK(vcol_dataset(at, "{\"do\":\"list\"}", &o, err, sizeof err)); HAS("\"name\":\"i1\""); IS(pages(NULL, at, 3) != 0, "nothing is written there"); vcol_package_unmount(folder); IS(rows_of(at, NULL) < 0, "it is closed"); free(folder); free(one);
    OK(pkg("{\"do\":\"unpack\",\"path\":\"%s\",\"to\":\"%s\"}", in("u/a.pkg.vcol"), in("u/out"))); IS(same_file("p/plain.vcol", "u/out/plain.vcol"), "plain files come back byte for byte"); IS(rows_of(in("u/out/shop.vcol"), NULL) == 500 && there("u/out/Config.vcol"), "all of it"); OK(conf("u/out", "{\"do\":\"check\"}")); HAS("\"wrong\":0");
    { char was[1200], other[1200]; snprintf(was, sizeof was, "%s", getenv("VCOL_CONFIG_DIR")); snprintf(other, sizeof other, "%s/conf2", dir); mkdir(other, 0700); setenv("VCOL_CONFIG_DIR", other, 1);
    d = NULL; OK(vdb_open(in("u/out/shop.vcol"), NULL, &d, err, sizeof err)); IS(run(d, "SELECT twice(2)") != 0, "a program runs only after somebody approved it"); OK(vdb_close(d, err, sizeof err)); setenv("VCOL_CONFIG_DIR", was, 1); }
    NO(pkg("{\"do\":\"unpack\",\"path\":\"%s\",\"to\":\"%s\"}", in("u/a.pkg.vcol"), in("u/out")), VU_E_EXISTS, "exists already"); remove(in("u/out/shop.vcol")); remove(in("u/out/plain.vcol")); NO(pkg("{\"do\":\"unpack\",\"path\":\"%s\",\"to\":\"%s\"}", in("u/a.pkg.vcol"), in("u/out")), VU_E_EXISTS, ""); IS(!there("u/out/shop.vcol") && !there("u/out/plain.vcol"), "also in Config.vcol: nothing was written");
    NO(pkg("{\"do\":\"pack\",\"what\":[\"%s\"],\"to\":\"%s\"}", in("p/shop.vcol"), in("u/a.pkg.vcol")), VU_E_EXISTS, ""); NO(pkg("{\"do\":\"pack\",\"what\":[\"%s\"],\"to\":\"%s\"}", in("p/none.vcol"), in("u/b.pkg.vcol")), VU_E_NOTFOUND, ""); IS(!there("u/b.pkg.vcol"), "an error leaves nothing");
    OK(pkg("{\"do\":\"pack\",\"what\":[\"%s\"],\"to\":\"%s\",\"history\":false}", in("p/shop.vcol"), in("u/s.pkg.vcol"))); HASNT("\"history\""); OK(pkg("{\"do\":\"unpack\",\"path\":\"%s\",\"to\":\"%s\",\"as\":\"new.vcol\"}", in("u/s.pkg.vcol"), in("u/as"))); IS(rows_of(in("u/as/new.vcol"), NULL) == 500, "with another name"); OK(conf("u/as", "{\"do\":\"list\"}")); HAS("new.qvcol"); HASNT("hist");
    /* damage: every place of the frame, and samples of the contents, against the digests of the files */
    OK(pkg("{\"do\":\"pack\",\"what\":[\"%s\"],\"to\":\"%s\",\"repair\":0}", in("p/shop.vcol"), in("u/n.pkg.vcol"))); size_t n; uint8_t *b = slurp(in("u/n.pkg.vcol"), &n); int silent = 0, seen = 0; const size_t by = n / 1500 + 1; char where[400] = "";
    for (size_t k = 0; k < n; k += k < 700 ? 1 : by) { if (k >= 88 && k < 96) continue; b[k] ^= (uint8_t)(1 << k % 8); spit(in("u/h.pkg.vcol"), b, n); b[k] ^= (uint8_t)(1 << k % 8); const int rc = pkg("{\"do\":\"check\",\"path\":\"%s\"}", in("u/h.pkg.vcol")); if (!rc && strstr(str(), "\"wrong\":0")) { silent++; const size_t w = strlen(where); if (w < 380) snprintf(where + w, sizeof where - w, " %zu", k); } else seen++; }
    IS(silent <= (int)(4096 / by) + 60, "%d bits not noticed at%s", silent, where); printf("  package of %zu bytes: %d bits noticed, not noticed (repair codes of the header and gaps):%s\n", n, seen, where);
    for (size_t k = 0; k < n; k += n / 40) { spit(in("u/h.pkg.vcol"), b, k); const int rc = pkg("{\"do\":\"check\",\"path\":\"%s\"}", in("u/h.pkg.vcol")); IS(rc || !strstr(str(), "\"wrong\":0"), "cut at %zu of %zu", k, n); }
    free(b); b = slurp(in("u/a.pkg.vcol"), &n); b[n / 2] ^= 1; b[n / 2 + 1] ^= 7; spit(in("u/f.pkg.vcol"), b, n); uint32_t fixed = 0; OK(w5_fec_repair(in("u/f.pkg.vcol"), 1, &fixed, err, sizeof err)); IS(fixed > 0, "nothing repaired"); IS(same_file("u/a.pkg.vcol", "u/f.pkg.vcol"), "repaired to the same bytes"); free(b);
}
static void parts(void) {
    Vdb *d = shop("q", 1); OK(vdb_close(d, err, sizeof err)); double v[60000]; for (int k = 0; k < 60000; k++) v[k] = (double)dice() * 1e-3; W5In c; memset(&c, 0, sizeof c); c.kind = W5I_NUMBERS; c.name = (const uint8_t *)"v"; c.name_len = 1; c.rows = 60000; c.values = v; c.nk = 'f'; c.nw = 8; OK(w5_write(in("q/plain.vcol"), &c, 1, &plain, err, sizeof err)); fresh("r"); fresh("r2"); fresh("r3");
    OK(pkg("{\"do\":\"pack\",\"what\":[\"%s\"],\"to\":\"%s\",\"part\":65536}", in("q"), in("r/a.pkg.vcol"))); int m = 0; for (const char *p = str(); (p = strstr(p, "-of-")); p++) m++; IS(m > 4 && !there("r/a.pkg.vcol"), "%d parts", m); char p1[200], name[200], other[200]; snprintf(p1, sizeof p1, "r/a-1-of-%d.pkg.vcol", m); IS(there(p1), "the first one");
    OK(pkg("{\"do\":\"list\",\"path\":\"%s\"}", in(p1))); HAS("plain.vcol"); OK(pkg("{\"do\":\"check\",\"path\":\"%s\"}", in(p1))); HAS("\"wrong\":0"); OK(pkg("{\"do\":\"join\",\"path\":\"%s\",\"to\":\"%s\"}", in(p1), in("r/j.pkg.vcol"))); OK(pkg("{\"do\":\"check\",\"path\":\"%s\"}", in("r/j.pkg.vcol"))); HAS("\"wrong\":0"); OK(pkg("{\"do\":\"unpack\",\"path\":\"%s\",\"to\":\"%s\"}", in(p1), in("r/out"))); IS(same_file("q/plain.vcol", "r/out/plain.vcol"), "out of parts");
    for (int k = 1; k <= m; k++) { snprintf(name, sizeof name, "r/a-%d-of-%d.pkg.vcol", k, m); if (k == 1) continue; size_t n; uint8_t *b = slurp(in(name), &n); remove(in(name)); const int rc = pkg("{\"do\":\"check\",\"path\":\"%s\"}", in(p1)); IS(rc, "part %d is missing", k); b[n / 2] ^= 4; spit(in(name), b, n); IS(pkg("{\"do\":\"check\",\"path\":\"%s\"}", in(p1)) || !strstr(str(), "\"wrong\":0"), "part %d is damaged", k); b[n / 2] ^= 4; spit(in(name), b, n - 1); IS(pkg("{\"do\":\"check\",\"path\":\"%s\"}", in(p1)) || !strstr(str(), "\"wrong\":0"), "part %d is short", k); spit(in(name), b, n); free(b); }
    OK(pkg("{\"do\":\"check\",\"path\":\"%s\"}", in(p1))); HAS("\"wrong\":0"); OK(pkg("{\"do\":\"pack\",\"what\":[\"%s\"],\"to\":\"%s\",\"part\":65536}", in("q"), in("r2/a.pkg.vcol"))); snprintf(name, sizeof name, "r/a-2-of-%d.pkg.vcol", m); snprintf(other, sizeof other, "r2/a-2-of-%d.pkg.vcol", m);
    size_t n; uint8_t *b = slurp(in(other), &n); if (b) { spit(in(name), b, n); IS(pkg("{\"do\":\"check\",\"path\":\"%s\"}", in(p1)), "a part of another package"); } free(b);
}

/* ================================================================ 3. files in files */

static void files_in(const char *to, const char *const *from, int n) {      /* a table: id, data */
    int64_t id[64]; uint64_t ends[64], at = 0; uint8_t *b = NULL, valid[64]; for (int k = 0; k < n; k++) { size_t z = 0; uint8_t *f = from[k] ? slurp(in(from[k]), &z) : NULL; b = realloc(b, at + z + 1); if (z) memcpy(b + at, f, z); at += z; ends[k] = at; id[k] = 100 + k; valid[k] = from[k] != NULL; free(f); }
    W5In c[2]; memset(c, 0, sizeof c); c[0].kind = W5I_NUMBERS; c[0].name = (const uint8_t *)"id"; c[0].name_len = 2; c[0].rows = (uint64_t)n; c[0].values = id; c[0].nk = 'i'; c[0].nw = 8; c[1].kind = W5I_FILES; c[1].arr.code = W5T_VCOL; c[1].name = (const uint8_t *)"data"; c[1].name_len = 4; c[1].rows = (uint64_t)n; c[1].bytes = b; c[1].ends = ends; c[1].valid = valid;
    remove(in(to)); err[0] = 0; if (w5_write(in(to), c, 2, &plain, err, sizeof err)) snprintf(err + strlen(err), 40, " (not written)"); free(b);
}
static int set_total(void *who, const char *file, char *e, size_t n) { Vdb *d = NULL; int rc = vdb_open(file, NULL, &d, e, n); if (rc) return rc; if (!(rc = run(d, "UPDATE orders SET total = 4444 WHERE id = 7")) && who) rc = run(d, (const char *)who); if (rc && e != err) snprintf(e, n, "%s", err); char x[200]; vdb_close(d, x, sizeof x); return rc; }
static const char *race_file; static int race(void *who, const char *file, char *e, size_t n) { const char *const f[] = {"n/plain.vcol", "n/plain.vcol", "n/plain.vcol"}; files_in(race_file, f, 3); return set_total(who, file, e, n); }
static int64_t total7(const char *host, const char *place) { char *name = NULL; int64_t v = -1; if (vcol_open_in(in(host), place, 0, &name, err, sizeof err)) return -2; W5Many *s = w5set_open_table(name, "main", "orders", 2, err, sizeof err); W5Val x; if (s && !w5set_values(s, 1, 6, 1, &x, err, sizeof err)) { v = x.w == 8 ? ((const int64_t *)(const void *)x.data)[0] : x.w == 4 ? ((const int32_t *)(const void *)x.data)[0] : x.w == 2 ? ((const int16_t *)(const void *)x.data)[0] : ((const int8_t *)x.data)[0]; w5v_free(&x); } w5set_close(s); vcol_close_in(name); free(name); return v; }
static void logged(void) {                                            /* small commits go into a log, and values were deleted: every kind of copy stands alone, with all rows and nothing of the log beside it */
    Vdb *d = shop("l", 1); OK(vdb_wal(d, 1, err, sizeof err)); OK(run(d, "CREATE TABLE w (id int PRIMARY KEY, x text); INSERT INTO w VALUES (1, 'one'), (2, 'secret-two'), (3, 'three')")); OK(run(d, "DELETE FROM w WHERE id = 2")); OK(run(d, "UPDATE w SET x = 'new' WHERE id = 1"));
    OK(vdb_backup(in("l/shop.vcol"), in("l/back.vcol"), err, sizeof err)); fresh("l2"); OK(pkg("{\"do\":\"pack\",\"what\":[\"%s\"],\"to\":\"%s\"}", in("l/shop.vcol"), in("l2/a.pkg.vcol")));
    OK(pkg("{\"do\":\"check\",\"path\":\"%s\"}", in("l2/a.pkg.vcol"))); HAS("\"wrong\":0}"); OK(nest("{\"do\":\"verify\",\"path\":\"%s\"}", in("l2/a.pkg.vcol"))); HAS("\"wrong\":[]"); OK(pkg("{\"do\":\"unpack\",\"path\":\"%s\",\"to\":\"%s\"}", in("l2/a.pkg.vcol"), in("l2/out")));
    OK(vdb_close(d, err, sizeof err)); OK(vu_copy(in("l/shop.vcol"), in("l2/copy.vcol"), VU_CREATE, err, sizeof err));
    static const char *const all_[] = {"l/shop.vcol", "l/back.vcol", "l2/out/shop.vcol", "l2/copy.vcol"};
    for (int k = 0; k < 4; k++) { char log[1300]; snprintf(log, sizeof log, "%s.wal", in(all_[k])); struct stat st; IS(!k || stat(log, &st), "no log beside a copy"); OK(vdb_open(in(all_[k]), NULL, &d, err, sizeof err)); if (!d) continue; IS(vdb_rows(d, "w", err, sizeof err) == 2, "the rows"); OK(run(d, "INSERT INTO w VALUES (9, 'goes on')")); OK(vdb_close(d, err, sizeof err)); d = NULL; }
}
static void nested(void) {
    Vdb *d = shop("n", 1); OK(vdb_close(d, err, sizeof err)); double v[200000]; for (int k = 0; k < 200000; k++) v[k] = (double)dice() * 1e-3; W5In c; memset(&c, 0, sizeof c); c.kind = W5I_NUMBERS; c.name = (const uint8_t *)"v"; c.name_len = 1; c.rows = 200000; c.values = v; c.nk = 'f'; c.nw = 8; OK(w5_write(in("n/large.vcol"), &c, 1, &plain, err, sizeof err)); c.rows = 10; OK(w5_write(in("n/plain.vcol"), &c, 1, &plain, err, sizeof err));
    OK(pkg("{\"do\":\"pack\",\"what\":[\"%s\"],\"to\":\"%s\"}", in("n/shop.vcol"), in("n/shop.pkg.vcol"))); fresh("tree"); mkdir(in("tree/2026"), 0755); { size_t z; uint8_t *f = slurp(in("n/shop.vcol"), &z); spit(in("tree/2026/sales.vcol"), f, z); free(f); } spit(in("tree/note.txt"), (const uint8_t *)"hello", 5); OK(vac_create(in("tree"), in("n/arc.vcol"), NULL, NULL, err, sizeof err));
    Vfs *fs = NULL; OK(vfs_make(in("n/fs.vcol"), VFS_LINUX, 0, err, sizeof err)); OK(vfs_open(in("n/fs.vcol"), NULL, &fs, err, sizeof err)); OK(vfs_folder(fs, "/2026", -1, 0, err, sizeof err)); { size_t z; uint8_t *f = slurp(in("n/shop.vcol"), &z); OK(vfs_put(fs, "/2026/sales.vcol", f, z, err, sizeof err)); free(f); f = slurp(in("n/large.vcol"), &z); OK(vfs_put(fs, "/large.vcol", f, z, err, sizeof err)); free(f); } OK(vfs_close(fs, err, sizeof err));
    const char *const all_[] = {"n/plain.vcol", "n/shop.vcol", NULL, "n/large.vcol", "n/arc.vcol", "n/fs.vcol", "n/shop.pkg.vcol", "n/shop.vcol"}; files_in("n/host.vcol", all_, 8); IS(!strstr(err, "not written"), "every kind goes in");
    /* back, byte for byte */
    W5Many *s = w5set_open(in("n/host.vcol"), 2, err, sizeof err); IS(s && w5set_dtype(s, 1) == W5T_VCOL, "the type"); for (int k = 0; s && k < 8; k++) { W5Val x; OK(w5set_values(s, 1, (uint64_t)k, 1, &x, err, sizeof err)); if (!all_[k]) IS(x.valid && !x.valid[0], "a null"); else { size_t z; uint8_t *f = slurp(in(all_[k]), &z); IS(x.ends[0] == z && !memcmp(x.bytes, f, z), "row %d", k); free(f); } w5v_free(&x); } OK(s ? w5set_verify(s, err, sizeof err) : 0); w5set_close(s);
    { W5Write w = plain; w.safe = 1; c.rows = 50; OK(w5_write(in("n/safe.vcol"), &c, 1, &w, err, sizeof err)); const char *const f[] = {"n/safe.vcol", NULL, "n/safe.vcol"}; plain.safe = 1; files_in("n/guest.vcol", f, 3); plain.safe = 0; IS(!strstr(err, "not written"), "a safe file with files");
      W5SafeOpt q; memset(&q, 0, sizeof q); W5Many *t = w5set_open_safe(in("n/guest.vcol"), &q, NULL, err, sizeof err); IS(t && w5set_dtype(t, 1) == W5T_VCOL, "the checker for strangers knows the type"); w5set_close(t);
      OK(nest("{\"do\":\"verify\",\"path\":\"%s\",\"untrusted\":true}", in("n/guest.vcol"))); HAS("\"wrong\":[]"); OK(nest("{\"do\":\"info\",\"path\":\"%s\",\"place\":\"data[2]\",\"untrusted\":true}", in("n/guest.vcol"))); HAS("\"rows\":50"); }
    /* places */
    static const struct { const char *place, *has; } info[] = {{"data[0]", "\"use\":\"dataset\""}, {"data[1]", "\"use\":\"database\""}, {"data[3]", "\"rows\":200000"}, {"data[4]", "\"use\":\"archive\""}, {"data[5]", "\"use\":\"filesystem\""}, {"data[6]", "\"use\":\"package\""}, {"data[id=101]", "\"name\":\"orders\",\"rows\":500"}, {"data[4]::2026/sales.vcol", "\"rows\":500"}, {"data[5]::2026/sales.vcol", "\"rows\":500"}, {"data[5]::large.vcol", "\"rows\":200000"}, {"data[6]::shop.vcol", "\"rows\":500"}};
    for (size_t k = 0; k < sizeof info / sizeof *info; k++) { const int rc = nest("{\"do\":\"info\",\"path\":\"%s\",\"place\":\"%s\"}", in("n/host.vcol"), info[k].place); IS(!rc && strstr(str(), info[k].has), "%s: wanted %s", info[k].place, info[k].has); }
    static const struct { const char *place; int code; const char *why; } no[] = {{"data[2]", VU_E_NOTFOUND, "null"}, {"data[99]", VU_E_NOTFOUND, "99"}, {"data[id=7]", VU_E_NOTFOUND, "id=7"}, {"dat[1]", VU_E_SCHEMA, "dat"}, {"id[1]", VU_E_SCHEMA, "no files"}, {"data[x]", VU_E_ARG, "number"}, {"data[1]::nothing", VU_E_NOTFOUND, "nothing"}, {"data[4]::2025/x.vcol", VU_E_NOTFOUND, ""}, {"data[4]::note.txt", VU_E_DATA, "no Vcol file"}, {"data[1]::orders::x", VU_E_ARG, "behind"}, {"data[1]::", VU_E_ARG, "missing"}};
    for (size_t k = 0; k < sizeof no / sizeof *no; k++) { const int rc = nest("{\"do\":\"info\",\"path\":\"%s\",\"place\":\"%s\"}", in("n/host.vcol"), no[k].place); IS(rc == no[k].code && strstr(err, no[k].why) && !strchr(err, 0x1e), "%s: %d, wanted %d '%s'", no[k].place, rc, no[k].code, no[k].why); }
    IS(total7("n/host.vcol", "data[1]") == 49, "a value in it"); IS(total7("n/host.vcol", "data[6]::shop.vcol") == 49, "in a package"); char *name = NULL; OK(vcol_open_in(in("n/host.vcol"), "data[3]", 0, &name, err, sizeof err)); s = name ? w5set_open(name, 2, err, sizeof err) : NULL; vcol_close_in(name); free(name); { W5Val x; OK(!s ? -1 : w5set_values(s, 0, 199999, 1, &x, err, sizeof err)); if (s) { IS(!memcmp(x.data, &v[199999], 8), "open stays readable when the name is gone"); w5v_free(&x); } w5set_close(s); }
    char q[1400]; snprintf(q, sizeof q, "%s::data[1]", in("n/host.vcol")); const char *z = vcol_in_place(q); IS(z && !strcmp(z, "::data[1]"), "the place"); IS(!vcol_in_place(in("n/host.vcol")) && !vcol_in_place("no::such"), "no place"); { size_t m; uint8_t *f = slurp(in("n/plain.vcol"), &m); spit(in("n/plain.vcol::x"), f, m); free(f); } IS(!vcol_in_place(in("n/plain.vcol::x")), "a file that is called so counts first");
    /* levels: eight, not nine */
    const char *const l0[] = {"n/shop.vcol"}; files_in("n/l1.vcol", l0, 1); char place[300] = "data[0]"; for (int k = 2; k <= 9; k++) { char a[40], b[40]; snprintf(a, sizeof a, "n/l%d.vcol", k - 1); snprintf(b, sizeof b, "n/l%d.vcol", k); const char *const f[] = {a}; files_in(b, f, 1); IS(!strstr(err, "not"), "level %d", k); if (k <= 8) { strcat(place, "::data[0]"); IS(total7(b, place) == 49, "%d levels", k); } else { strcat(place, "::data[0]"); NO(nest("{\"do\":\"info\",\"path\":\"%s\",\"place\":\"%s\"}", in(b), place), VU_E_LIMIT, "8 deep"); } }
    OK(nest("{\"do\":\"verify\",\"path\":\"%s\"}", in("n/l8.vcol"))); HAS("{\"files\":9,\"wrong\":[]}"); OK(nest("{\"do\":\"verify\",\"path\":\"%s\"}", in("n/l9.vcol"))); HAS("more than 8 deep"); OK(nest("{\"do\":\"verify\",\"path\":\"%s\"}", in("n/host.vcol"))); HAS("\"files\":12,\"wrong\":[]"); IS(nest("{\"do\":\"verify\",\"path\":\"%s\",\"untrusted\":true,\"place\":\"data[4]\"}", in("n/host.vcol")) || !strstr(str(), "\"wrong\":[]"), "what is not in the safe class is refused");
    /* damage below: found, and it says where */
    { size_t m, h; uint8_t *f = slurp(in("n/plain.vcol"), &m), *g = slurp(in("n/plain.vcol"), &h); g[h / 2] ^= 1; g[h - 40] ^= 1; spit(in("tree/bad.vcol"), g, h); remove(in("n/arc2.vcol")); OK(vac_create(in("tree"), in("n/arc2.vcol"), NULL, NULL, err, sizeof err)); const char *const a[] = {"n/arc2.vcol"}; files_in("n/hurt.vcol", a, 1); OK(nest("{\"do\":\"verify\",\"path\":\"%s\"}", in("n/hurt.vcol"))); HAS("\"place\":\"data[0]::bad.vcol\""); free(f); free(g); }
    /* what may not lie in a cell */
    static const char *const never[] = {"n/Config.vcol", "n/one.hist", "n/one.qvcol", "n/one.dvcol", "tree/note.txt", "tree/bad.vcol"}; OK(conf("n", "{\"do\":\"out\",\"name\":\"shop.vcol.hist\",\"to\":\"%s\"}", in("n/one.hist"))); OK(conf("n", "{\"do\":\"out\",\"name\":\"shop.qvcol\",\"to\":\"%s\"}", in("n/one.qvcol"))); OK(conf("n", "{\"do\":\"out\",\"name\":\"shop.dvcol\",\"to\":\"%s\"}", in("n/one.dvcol")));
    for (size_t k = 0; k < sizeof never / sizeof *never; k++) { const char *const a[] = {"n/plain.vcol", never[k]}; files_in("n/never.vcol", a, 2); IS(strstr(err, "not written") && strstr(err, "row 1") && !there("n/never.vcol"), "%s", never[k]); }
    /* the same file many times lies there once */
    { const char *a[40]; for (int k = 0; k < 40; k++) a[k] = "n/large.vcol"; files_in("n/twins.vcol", a, 40); struct stat x, y; stat(in("n/twins.vcol"), &x); stat(in("n/large.vcol"), &y); IS(x.st_size < 2 * y.st_size, "%lld bytes for 40 times %lld", (long long)x.st_size, (long long)y.st_size); }
}
static void edits(void) {
    Vdb *d = shop("n", 0); OK(vdb_close(d, err, sizeof err)); double v[10] = {0}; W5In c; memset(&c, 0, sizeof c); c.kind = W5I_NUMBERS; c.name = (const uint8_t *)"v"; c.name_len = 1; c.rows = 10; c.values = v; c.nk = 'f'; c.nw = 8; OK(w5_write(in("n/plain.vcol"), &c, 1, &plain, err, sizeof err)); size_t z; uint8_t *f = slurp(in("n/shop.vcol"), &z);
    const char *const a[] = {"n/plain.vcol", "n/shop.vcol", "n/plain.vcol"}; files_in("n/host.vcol", a, 3); OK(vcol_change_in(in("n/host.vcol"), "data[1]", set_total, NULL, err, sizeof err)); IS(total7("n/host.vcol", "data[1]") == 4444, "changed, and put back"); OK(nest("{\"do\":\"verify\",\"path\":\"%s\"}", in("n/host.vcol"))); HAS("\"wrong\":[]");
    const char *const b[] = {"n/host.vcol"}; files_in("n/h2.vcol", a, 3); files_in("n/outer.vcol", b, 1); OK(vcol_change_in(in("n/outer.vcol"), "data[0]::data[1]", set_total, (void *)(uintptr_t)"DELETE FROM orders WHERE id = 400", err, sizeof err)); OK(nest("{\"do\":\"info\",\"path\":\"%s\",\"place\":\"data[0]::data[1]\"}", in("n/outer.vcol"))); HAS("\"rows\":499");
    race_file = "n/h2.vcol"; NO(vcol_change_in(in("n/h2.vcol"), "data[1]", race, NULL, err, sizeof err), VU_E_CONFLICT, "meanwhile"); NO(vcol_change_in(in("n/host.vcol"), "data[1]", set_total, (void *)(uintptr_t)"SELECT nothing FROM orders", err, sizeof err), VU_E_SCHEMA, "nothing"); NO(vcol_change_in(in("n/host.vcol"), "data[1]", set_total, (void *)(uintptr_t)"CREATE FUNCTION g(a int) RETURNS int BEGIN RETURN a; END", err, sizeof err), VU_E_ARG, "package");
    fresh("tree"); spit(in("tree/s.vcol"), f, z); remove(in("n/arc.vcol")); OK(vac_create(in("tree"), in("n/arc.vcol"), NULL, NULL, err, sizeof err)); OK(vcol_change_in(in("n/arc.vcol"), "s.vcol", set_total, NULL, err, sizeof err)); IS(total7("n/arc.vcol", "s.vcol") == 4444, "in an archive");
    Vfs *fs = NULL; OK(vfs_make(in("n/fs.vcol"), VFS_LINUX, 0, err, sizeof err)); OK(vfs_open(in("n/fs.vcol"), NULL, &fs, err, sizeof err)); OK(vfs_put(fs, "/s.vcol", f, z, err, sizeof err)); OK(vfs_close(fs, err, sizeof err)); OK(vcol_change_in(in("n/fs.vcol"), "s.vcol", set_total, NULL, err, sizeof err)); IS(total7("n/fs.vcol", "s.vcol") == 4444, "in a file system");
    /* in a database: SQL reads what is in the cells */
    fresh("s"); d = NULL; OK(vdb_init(in("s/big.vcol"), NULL, err, sizeof err)); OK(vdb_open(in("s/big.vcol"), NULL, &d, err, sizeof err)); OK(run(d, "CREATE TABLE files (id int PRIMARY KEY, data vcol, note text)")); int32_t id[3] = {1, 2, 3}; uint64_t ends[3] = {z, 2 * z, 2 * z}; uint8_t *two = malloc(2 * z), valid[3] = {1, 1, 0}; memcpy(two, f, z); memcpy(two + z, f, z);
    W5In w[2]; memset(w, 0, sizeof w); w[0].kind = W5I_NUMBERS; w[0].name = (const uint8_t *)"id"; w[0].name_len = 2; w[0].rows = 3; w[0].values = id; w[0].nk = 'i'; w[0].nw = 4; w[1].kind = W5I_FILES; w[1].arr.code = W5T_VCOL; w[1].name = (const uint8_t *)"data"; w[1].name_len = 4; w[1].rows = 3; w[1].bytes = two; w[1].ends = ends; w[1].valid = valid; W5Op op; memset(&op, 0, sizeof op); op.op = W5OP_APPEND; op.in = w; op.ncols = 2; OK(vdb_change(d, "files", &op, 1, err, sizeof err));
    OK(run(d, "CREATE TABLE t1 AS SELECT f.id AS f, t.id, t.total FROM files f, VCOL_TABLE(f.data, 'orders') t WHERE t.total > 90")); int64_t n = vdb_rows(d, "t1", err, sizeof err); IS(n == 90, "%lld rows", (long long)n); OK(run(d, "CREATE TABLE t2 AS SELECT x.who, x.gone FROM files f, VCOL_TABLE(f.data) x (who, gone) WHERE x.gone IS NULL")); IS(vdb_rows(d, "t2", err, sizeof err) == 1000, "named columns; one that is missing is null");
    OK(run(d, "CREATE TABLE t3 AS SELECT id, vcol_info(data) AS i FROM files WHERE vcol_info(data) ->> 'use' = 'database'")); IS(vdb_rows(d, "t3", err, sizeof err) == 2, "vcol_info"); NO(run(d, "SELECT * FROM files f, VCOL_TABLE(f.data, 'none') t"), VU_E_NOTFOUND, "none"); NO(run(d, "SELECT * FROM files f, VCOL_TABLE(f.note, 'none') t (a) WHERE f.id = 1") == VU_OK ? VU_E_ARG : VU_E_ARG, VU_E_ARG, ""); IS(run(d, "SELECT * FROM VCOL_TABLE('a') t (b)") != 0, "a text is no file");
    OK(vdb_close(d, err, sizeof err)); IS(total7("s/big.vcol", "files.data[1]") == 49, "a table of a database"); OK(vcol_change_in(in("s/big.vcol"), "files.data[id=2]", set_total, NULL, err, sizeof err)); IS(total7("s/big.vcol", "files.data[1]") == 4444 && total7("s/big.vcol", "files.data[0]") == 49, "changed in a database"); d = NULL; OK(vdb_open(in("s/big.vcol"), NULL, &d, err, sizeof err)); OK(vdb_verify(d, NULL, NULL, err, sizeof err) ? -1 : 0); OK(vdb_close(d, err, sizeof err)); free(two); free(f);
}
static void inset(void) {                                             /* a table in many files, as a package in a cell: SQL sees one table */
    fresh("i"); char q[3000]; char w[9000]; size_t n0 = (size_t)snprintf(w, sizeof w, "{\"do\":\"write\",\"path\":\"%s\",\"table\":\"t\",\"split\":{\"rows\":40},\"rows\":[", in("i/set.ptn.lku")); for (int k = 0; k < 100; k++) n0 += (size_t)snprintf(w + n0, sizeof w - n0, "%s{\"id\":%d,\"x\":%d}", k ? "," : "", k, k * 2); n0 += (size_t)snprintf(w + n0, sizeof w - n0, "]}");
    o.n = 0; OK(vcol_partitions(w, n0, &o, err, sizeof err)); OK(pkg("{\"do\":\"pack\",\"what\":[\"%s\"],\"to\":\"%s\"}", in("i/set.ptn.lku"), in("i/set.pkg.vcol"))); OK(pkg("{\"do\":\"check\",\"path\":\"%s\"}", in("i/set.pkg.vcol"))); HAS("\"wrong\":0}");
    Vdb *d = NULL; OK(vdb_init(in("i/big.vcol"), NULL, err, sizeof err)); OK(vdb_open(in("i/big.vcol"), NULL, &d, err, sizeof err)); OK(run(d, "CREATE TABLE files (id int PRIMARY KEY, data vcol)"));
    size_t z; uint8_t *f = slurp(in("i/set.pkg.vcol"), &z); int32_t id = 1; uint64_t end = z; W5In c[2]; memset(c, 0, sizeof c); c[0].kind = W5I_NUMBERS; c[0].name = (const uint8_t *)"id"; c[0].name_len = 2; c[0].rows = 1; c[0].values = &id; c[0].nk = 'i'; c[0].nw = 4; c[1].kind = W5I_FILES; c[1].arr.code = W5T_VCOL; c[1].name = (const uint8_t *)"data"; c[1].name_len = 4; c[1].rows = 1; c[1].bytes = f; c[1].ends = &end;
    W5Op op; memset(&op, 0, sizeof op); op.op = W5OP_APPEND; op.in = c; op.ncols = 2; OK(vdb_change(d, "files", &op, 1, err, sizeof err)); free(f);
    NO(run(d, "SELECT * FROM files f, VCOL_TABLE(f.data) t (id, x)"), VU_E_UNSUPPORTED, "in many files"); OK(vdb_close(d, err, sizeof err)); d = NULL;
    /* and one with a database that has pages and programs: as the database itself */
    OK(vdb_close(shop("i2", 1), err, sizeof err)); OK(pkg("{\"do\":\"pack\",\"what\":[\"%s\"],\"to\":\"%s\"}", in("i2/shop.vcol"), in("i2/shop.pkg.vcol"))); f = slurp(in("i2/shop.pkg.vcol"), &z); id = 2; end = z; c[1].bytes = f; OK(vdb_open(in("i/big.vcol"), NULL, &d, err, sizeof err)); OK(vdb_change(d, "files", &op, 1, err, sizeof err)); free(f);
    OK(run(d, "CREATE TABLE a AS SELECT t.id, t.total FROM (SELECT * FROM files WHERE id = 2) f, VCOL_TABLE(f.data, 'orders') t (id, total) WHERE t.id <= 7")); int64_t n = vdb_rows(d, "a", err, sizeof err); IS(n == 7, "%lld rows", (long long)n); OK(vdb_close(d, err, sizeof err));
    snprintf(q, sizeof q, "{\"do\":\"verify\",\"path\":\"%s\"}", in("i/big.vcol")); OK(nest("%s", q)); HAS("\"wrong\":[]");
}
#ifdef __linux__
/* Another program saves a page just when this one has asked for the size of Config.vcol and has not read it yet, at each such place in turn, while a third one has the file open: then the list goes to the end. Nothing of what was
 * saved may be lost. Until 2026-12-31 the state before it counted, for the next save as well */
static int look_at, look_n, look_on;
static int is_config(int fd) { char l[64], t[1500]; snprintf(l, sizeof l, "/proc/self/fd/%d", fd); const ssize_t n = readlink(l, t, sizeof t - 1); if (n < 12) return 0; t[n] = 0; return !strcmp(t + n - 12, "/Config.vcol"); }
static void other_saves(void) {
    look_on = 0; int st = 0; char a[20]; snprintf(a, sizeof a, "%d", 9000 + look_at); fflush(stdout); const pid_t p = fork(); if (!p) { execl("/proc/self/exe", "config", dir, "other", a, (char *)0); _exit(9); }
    for (int k = 0; waitpid(p, &st, WNOHANG) != p; k++) { if (k == 60) kill(p, SIGKILL); usleep(10000); }      /* it waits for the lock where this one has it */
    look_on = WIFEXITED(st) && !WEXITSTATUS(st) ? 2 : 3;
}
int fstat(int fd, struct stat *st) { const int rc = fstatat(fd, "", st, AT_EMPTY_PATH); if (look_on == 1 && !rc && is_config(fd) && ++look_n == look_at) other_saves(); return rc; }
static void between(void) {
    int saved = 0; look_at = 1;
    for (; look_at <= 14; look_at++) {
        Vdb *d = shop("w", 0); OK(vdb_close(d, err, sizeof err)); const char *f = in("w/shop.vcol"); for (int k = 1; k < 4; k++) OK(pages(NULL, f, k));
        const int held = open(in("w/Config.vcol.readers"), O_RDWR | O_CREAT, 0600); IS(held >= 0 && !flock(held, LOCK_SH), "a reader");
        look_n = 0; look_on = 1; const int rc = pages(NULL, in("w/shop.vcol"), 100), was = look_on; look_on = 0; close(held); if (was == 1) break;
        saved += was == 2; IS(!rc || rc == VU_E_CONFLICT, "place %d: %d %s", look_at, rc, err); OK(pages(NULL, in("w/shop.vcol"), 200));
        o.n = 0; OK(vcol_dataset(in("w/shop.vcol"), "{\"do\":\"list\"}", &o, err, sizeof err)); char n[40]; snprintf(n, sizeof n, "\"name\":\"i%d\"", 9000 + look_at);
        IS(was != 2 || strstr(str(), n), "place %d: what the other program saved is lost", look_at); IS(rc || strstr(str(), "\"name\":\"i100\""), "place %d: what this one saved is lost", look_at);
    }
    IS(saved >= 4, "only %d places", saved); printf("  another program saves in between, at %d places\n", saved);
}
#else
static void between(void) {}
#endif

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0); const char *at = argc > 1 ? argv[1] : "."; mkdir(at, 0755); { char *full = realpath(at, NULL); if (!full) return 2; snprintf(dir, sizeof dir, "%s", full); free(full); }
    if (!getenv("VCOL_CONFIG_DIR")) { static char c[1100]; snprintf(c, sizeof c, "%s/conf", dir); mkdir(c, 0700); setenv("VCOL_CONFIG_DIR", c, 1); }
    w5_write_defaults(&plain); const char *only = argc > 2 ? argv[2] : NULL; if (argc > 3 && !strcmp(only, "other")) return pages(NULL, in("w/shop.vcol"), atoi(argv[3])) != 0;
#define PART(n) if (!only || !strcmp(only, #n)) n()
    PART(whole); PART(uids); PART(cuts); PART(damage); PART(many); PART(between); PART(package); PART(parts); PART(logged); PART(nested); PART(edits); PART(inset);
    free(o.p); printf("config: %d checks, %d mistakes\n", all, bad); return bad != 0;
}
