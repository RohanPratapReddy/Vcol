/* The file system (backend/fs): random calls against a simple model in memory, then every kind of thing by itself, damaged files, and the core of a mount without a kernel.
 *   fs [HOW_MANY [SEED [PART]]]      PART m: model, s: single things, d: damaged ones, c: core of a mount, w: writers at the same time, n: the NFS server that macOS mounts, p: the call of the packages, y: many entries in one step; else all. VCOL_FS_KERNELS=wide: the same with the wide loops */
#include "../backend/vcol.h"
#include "../backend/utils/utils.h"
#include "../backend/fs/fs.h"
#include "../backend/fs/mount/mount.h"
#include "../backend/utils/autosave/autosave.h"
#include "../backend/porting/tools/fs/fs.h"
#include "../backend/logging/audit/audit.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifndef _WIN32
#include <pthread.h>                                                  /* there it comes with vcol.h */
#endif
#ifndef _WIN32
#include <arpa/inet.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <sys/socket.h>
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#endif

static int bad_, good_;
#define CHECK(ok, ...) do { if (ok) good_++; else { bad_++; if (bad_ < 40) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } } while (0)
static uint64_t rs = 0x9E3779B97F4A7C15ull;
static uint64_t rng(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; }
static char er[600], path[300];
#define ER er, sizeof er
#define OK(call) do { const int r_ = (call); CHECK(!r_, "%s: %d %s", #call, r_, er); } while (0)
#define NO(code, call) do { const int r_ = (call); CHECK(r_ == (code), "%s: %d instead of %d (%s)", #call, r_, (int)(code), r_ ? er : ""); } while (0)

static void gone(const char *p) {                                     /* the file, what stands beside it, and its data files */
    static const char *const end[] = {"", ".wal", ".wal.new", ".lock"};
    char t[400];
    for (int k = 0; k < 4; k++) { snprintf(t, sizeof t, "%s%s", p, end[k]); remove(t); }
    for (int k = 1; k < 200; k++) for (int i = 0; i < 4; i++) { snprintf(t, sizeof t, "%s.data/%d.vcol%s", p, k, end[i]); remove(t); }
    snprintf(t, sizeof t, "%s.data", p); rmdir(t);
}
static void fill(uint8_t *p, uint64_t n) {                            /* some of it random, some repeated, some zeros */
    for (uint64_t k = 0; k < n;) {
        uint64_t m = 1 + rng() % 40000;
        const int how = (int)(rng() % 3);
        if (m > n - k) m = n - k;
        for (uint64_t i = 0; i < m; i++) p[k + i] = how == 0 ? 0 : how == 1 ? (uint8_t)rng() : (uint8_t)("the same words again and again. "[i % 32]);
        k += m;
    }
}

/* ================================================================ the model */

typedef struct { uint8_t *p; uint64_t n; int names; uint8_t *was; uint64_t nwas, wasno; } File;      /* was: a version that was kept by hand */
#define NAMES 48
#define MOST 400000u
static File *at[NAMES];                                               /* the file behind name k, NULL: there is none */
static const char *name_of(uint32_t k) { static char t[4][64]; static int i; char *o = t[i++ & 3]; snprintf(o, 64, "/d%u/x%u.%s", k % 3, k, k % 2 ? "txt" : "bin"); return o; }
static void let_go(uint32_t k) { File *f = at[k]; at[k] = NULL; if (f && !--f->names) { free(f->p); free(f->was); free(f); } }
static void same(Vfs *v, uint32_t k, const char *when) {
    VfsEntry e;
    const char *p = name_of(k);
    const int r = vfs_stat(v, p, &e, ER);
    if (!at[k]) { CHECK(r == VU_E_NOTFOUND, "%s: %s is there: %d", when, p, r); return; }
    const File *f = at[k];
    CHECK(!r && e.size == f->n && e.names == (uint64_t)f->names, "%s: %s: %d %s, %llu bytes, %llu names, not %llu, %d", when, p, r, er, (unsigned long long)e.size, (unsigned long long)e.names, (unsigned long long)f->n, f->names);
    uint8_t *b = malloc(f->n + 100);
    uint64_t got = 0;
    const int q = vfs_read(v, p, 0, b, f->n + 100, &got, ER);
    CHECK(!q && got == f->n && !memcmp(b, f->p, f->n), "%s: %s has other bytes: %d %s", when, p, q, er);
    if (f->was) {
        const int z = vfs_version_read(v, p, f->wasno, 0, b, f->nwas < f->n + 100 ? f->nwas : f->n + 100, &got, ER);
        CHECK(!z && !memcmp(b, f->was, got), "%s: %s, version %llu: %d %s", when, p, (unsigned long long)f->wasno, z, er);
    }
    free(b);
}
static void all_same(Vfs *v, const char *when) { for (uint32_t k = 0; k < NAMES; k++) same(v, k, when); }
static void model(uint64_t many) {
    Vfs *v = NULL;
    static uint8_t buf[MOST];
    gone(path);
    OK(vfs_make(path, VFS_LINUX, 0, ER));
    OK(vfs_open(path, NULL, &v, ER));
    if (!v) return;
    for (int k = 0; k < 3; k++) { char t[8]; snprintf(t, sizeof t, "/d%d", k); OK(vfs_folder(v, t, -1, 0, ER)); }
    OK(vfs_data_files(v, 16u << 20, ER));
    for (uint64_t i = 0; i < many && bad_ < 40; i++) {
        const uint32_t k = (uint32_t)(rng() % NAMES), z = (uint32_t)(rng() % NAMES);
        const char *p = name_of(k), *q = name_of(z);
        File *f = at[k];
        const uint32_t what = (uint32_t)(rng() % 100);
        if (what < 25) {                                              /* all bytes anew; often nearly the old ones, for the differences */
            uint64_t n = rng() % (rng() % 4 ? (rng() % 2 ? 300 : 5000) : MOST);      /* some stand in the tree itself */
            if (f && f->n > 70000 && rng() % 4) {
                const uint64_t cut = rng() % f->n, more = rng() % 3000;
                n = f->n + more > MOST ? MOST : f->n + more;
                memcpy(buf, f->p, cut); fill(buf + cut, n - f->n); memcpy(buf + cut + (n - f->n), f->p + cut, f->n - cut);
            } else fill(buf, n);
            OK(vfs_put(v, p, buf, n, ER));
            if (!f) { f = at[k] = calloc(1, sizeof *f); f->names = 1; }
            free(f->p); f->p = malloc(n + 1); memcpy(f->p, buf, n); f->n = n;
        } else if (what < 50 && f) {                                  /* one to four places in one step */
            VfsPart part[4];
            uint64_t end = 0, a = 0;
            const uint32_t n = 1 + (uint32_t)(rng() % 4);
            uint32_t m = 0;
            for (uint32_t j = 0; j < n; j++) {
                const uint64_t len = 1 + rng() % 20000, off = end + rng() % (f->n / n + 3000);
                if (off + len > MOST) break;
                fill(buf + a, len);
                part[m++] = (VfsPart){off, buf + a, len};
                a += len; end = off + len;
            }
            if (!m) continue;
            OK(vfs_writes(v, p, part, m, ER));
            if (end > f->n) { uint8_t *b = calloc(1, end + 1); memcpy(b, f->p, f->n); free(f->p); f->p = b; f->n = end; }
            for (uint32_t j = 0; j < m; j++) memcpy(f->p + part[j].at, part[j].p, part[j].n);
        } else if (what < 58 && f) {
            const uint64_t n = rng() % (rng() % 3 ? MOST : 300);
            OK(vfs_cut(v, p, n, ER));
            uint8_t *b = calloc(1, n + 1);
            memcpy(b, f->p, n < f->n ? n : f->n); free(f->p); f->p = b; f->n = n;
        } else if (what < 66) { if (f) { OK(vfs_remove(v, p, ER)); let_go(k); } else NO(VU_E_NOTFOUND, vfs_remove(v, p, ER)); }
        else if (what < 76 && f && k != z) {
            const int over = (int)(rng() % 2);
            if (at[z] && !over) NO(VU_E_EXISTS, vfs_move(v, p, q, 0, ER));
            else { OK(vfs_move(v, p, q, over, ER)); if (at[z] != f) { let_go(z); at[z] = f; at[k] = NULL; } }      /* two names of one file: both stay */
        } else if (what < 84 && f) { if (at[z]) NO(VU_E_EXISTS, vfs_name(v, p, q, ER)); else { OK(vfs_name(v, p, q, ER)); at[z] = f; f->names++; } }
        else if (what < 88 && f && f->n) { free(f->was); f->was = malloc(f->n); memcpy(f->was, f->p, f->n); f->nwas = f->n; OK(vfs_version_save(v, p, &f->wasno, ER)); }
        else if (what < 90 && f && f->was) { OK(vfs_version_restore(v, p, f->wasno, ER)); free(f->p); f->p = malloc(f->nwas); memcpy(f->p, f->was, f->nwas); f->n = f->nwas; }
        else if (what == 90) { OK(vfs_close(v, ER)); OK(vfs_open(path, NULL, &v, ER)); if (!v) return; }
        else if (what == 91) OK(vfs_clean(v, NULL, ER));
        else if (what == 92) { OK(vfs_join(v, NULL, NULL, ER)); all_same(v, "joined"); }
        else if (what == 93) { OK(vfs_alike(v, NULL, NULL, ER)); all_same(v, "alike"); }
        else if (what == 94) OK(vfs_check(v, 1, NULL, ER));
        same(v, k, "after a step");
        same(v, z, "after a step");
    }
    all_same(v, "at the end");
    OK(vfs_alike(v, NULL, NULL, ER)); OK(vfs_join(v, NULL, NULL, ER)); OK(vfs_clean(v, NULL, ER)); OK(vfs_clean(v, NULL, ER)); OK(vfs_check(v, 1, NULL, ER));
    all_same(v, "after all work on the blobs");
    OK(vfs_close(v, ER));
    OK(vfs_open(path, NULL, &v, ER));
    if (v) { all_same(v, "opened again"); OK(vfs_close(v, ER)); }
    for (uint32_t k = 0; k < NAMES; k++) let_go(k);
}

/* ================================================================ one thing after the other */

typedef struct { int n; char last[300]; } Seen;
static int see_attr(void *who, const char *name, const uint8_t *p, uint64_t n) { Seen *s = who; (void)p; (void)n; CHECK(strcmp(s->last, name) < 0, "attributes are not in order"); snprintf(s->last, sizeof s->last, "%s", name); s->n++; return 0; }
static int see_entry(void *who, const VfsEntry *e) { Seen *s = who; CHECK(!s->n || strcmp(s->last, e->name) < 0, "entries are not in order"); snprintf(s->last, sizeof s->last, "%s", e->name); s->n++; return 0; }
static int see_version(void *who, const VfsVersion *x) { (void)x; ((Seen *)who)->n++; return 0; }
typedef struct { uint64_t bytes, entries; } Uses;
static int see_tenant(void *who, const VfsTenant *t) { *(Uses *)who = (Uses){t->bytes, t->entries}; return 0; }
static const uint8_t hello[] = "hello";
/* a folder with more entries than one branch holds, and more small files than the tree takes */
static void crowded(int small) {
    Vfs *v = NULL;
    uint64_t got;
    gone(path);
    OK(vfs_make(path, VFS_LINUX, 0, ER)); OK(vfs_open(path, NULL, &v, ER));
    if (!v) return;
    OK(vfs_folder(v, "/a", -1, 0, ER));
    if (small) {
        for (int k = 0; k < 600; k++) {
            char t[40];
            uint8_t x[256], y[256];
            memset(x, k, sizeof x); snprintf(t, sizeof t, "/a/s%d", k);
            OK(vfs_put(v, t, x, 1 + (uint64_t)k % 256, ER)); OK(vfs_read(v, t, 0, y, sizeof y, &got, ER)); CHECK(got == 1 + (uint64_t)k % 256 && !memcmp(x, y, got), "small file %d", k);
        }
        OK(vfs_check(v, 1, NULL, ER)); OK(vfs_close(v, ER));
        return;
    }
    Seen s;
    OK(vfs_folder(v, "/many", -1, 0, ER));
    for (int k = 0; k < 3000; k++) { char t[40]; snprintf(t, sizeof t, "/many/%d", (k * 7919) % 3000); OK(vfs_folder(v, t, -1, 0, ER)); }
    s = (Seen){0, ""}; OK(vfs_list(v, "/many", NULL, see_entry, &s, ER)); CHECK(s.n == 3000, "%d of 3000 entries", s.n);
    OK(vfs_move(v, "/many", "/a/many", 0, ER)); NO(VU_E_ARG, vfs_move(v, "/a", "/a/many/b", 0, ER)); NO(VU_E_ARG, vfs_remove(v, "/a/many", ER));
    OK(vfs_check(v, 1, NULL, ER));
    OK(vfs_close(v, ER));
}
static void single(void) {
    Vfs *v = NULL;
    VfsEntry e, z;
    uint8_t b[100];
    uint64_t got;
    gone(path);
    OK(vfs_make(path, VFS_LINUX, 0, ER)); NO(VU_E_EXISTS, vfs_make(path, VFS_LINUX, 0, ER));
    {   /* what it is stands in its first 256 bytes, also after it was written anew */
        for (int k = 0; k < 2; k++) {
            uint8_t h[VCOL_HDR_PREFIX_LEN]; FILE *g = fopen(path, "rb"); CHECK(g && fread(h, 1, sizeof h, g) == sizeof h, "the first bytes"); if (g) fclose(g);
            CHECK((h[VCOL_OFF_FLAGS] & (VCOL_F_FS | VCOL_F_DB | VCOL_F_ARCHIVE)) == (VCOL_F_FS | VCOL_F_DB) && !vcol_hdr_wrong(h), "a file system says so in its header: %d", h[VCOL_OFF_FLAGS]);
            h[VCOL_OFF_FLAGS] = VCOL_F_FS; CHECK(vcol_hdr_wrong(h), "a file system is a database file"); h[VCOL_OFF_FLAGS] = VCOL_F_FS | VCOL_F_DB | VCOL_F_ARCHIVE; CHECK(vcol_hdr_wrong(h), "not both");
            if (!k) { Vdb *w = NULL; OK(vdb_open(path, NULL, &w, ER)); if (w) { OK(vdb_vacuum(w, NULL, ER)); OK(vdb_close(w, ER)); } }
        }
    }
    OK(vfs_open(path, NULL, &v, ER));
    if (!v) return;
    /* names */
    OK(vfs_folder(v, "/a", -1, 0, ER)); OK(vfs_put(v, "/a/x", hello, 5, ER)); OK(vfs_stat(v, "/a/x", &e, ER));
    OK(vfs_attr_set(v, "/a/x", "user.k", hello, 5, ER));
    OK(vfs_name(v, "/a/x", "/y", ER)); OK(vfs_stat(v, "/y", &z, ER));
    CHECK(z.id == e.id && z.names == 2, "the second name: another file");
    OK(vfs_perm(v, "/y", VFS_LINUX, 0600, ER)); OK(vfs_stat(v, "/a/x", &z, ER)); CHECK((z.perm & 0777) == 0600, "rights of a shared file");
    OK(vfs_attr_get(v, "/y", "user.k", b, sizeof b, &got, ER)); CHECK(got == 5 && !memcmp(b, hello, 5), "attribute through the other name");
    OK(vfs_remove(v, "/a/x", ER)); OK(vfs_read(v, "/y", 0, b, sizeof b, &got, ER)); CHECK(got == 5, "the file goes only with its last name");
    NO(VU_E_ARG, vfs_name(v, "/a", "/aa", ER));
    OK(vfs_check(v, 1, NULL, ER));
    /* attributes */
    for (int k = 0; k < 300; k++) { char t[40]; snprintf(t, sizeof t, "user.%d", (int)(rng() % 100000)); OK(vfs_attr_set(v, "/a", t, hello, (uint64_t)k % 6, ER)); }
    Seen s = {0, ""};
    OK(vfs_attr_list(v, "/a", see_attr, &s, ER)); CHECK(s.n > 250, "%d attributes", s.n);
    NO(VU_E_NOTFOUND, vfs_attr_remove(v, "/a", "none", ER)); OK(vfs_attr_set(v, "/", "top", NULL, 0, ER)); OK(vfs_attr_remove(v, "/", "top", ER));
    /* versions by themselves */
    OK(vfs_versions_keep(v, 3, 0, ER));
    for (int k = 0; k < 6; k++) { uint8_t c = (uint8_t)k; OK(vfs_put(v, "/v", &c, 1, ER)); }
    s = (Seen){0, ""}; OK(vfs_versions(v, "/v", see_version, &s, ER)); CHECK(s.n == 3, "%d versions instead of 3", s.n);
    OK(vfs_version_drop(v, "/v", 0, ER)); s.n = 0; OK(vfs_versions(v, "/v", see_version, &s, ER)); CHECK(!s.n, "versions that were dropped are there");
    OK(vfs_versions_keep(v, 0, 0, ER));
    /* tenants */
    uint64_t t1 = 0, t2 = 0, anna = 0, ben = 0;
    const VfsTenant a1 = {.name = "acme", .bytes_most = 1000, .entries_most = 3}, a2 = {.name = "other"};
    OK(vfs_tenant_add(v, &a1, &t1, ER)); OK(vfs_tenant_add(v, &a2, &t2, ER)); NO(VU_E_EXISTS, vfs_tenant_add(v, &a1, NULL, ER));
    const VfsPrincipal p1 = {.name = "anna", .kind = VFS_USER, .tenant = t1}, p2 = {.name = "ben", .kind = VFS_USER, .tenant = t2};
    OK(vfs_principal_add(v, &p1, &anna, ER)); OK(vfs_principal_add(v, &p2, &ben, ER));
    OK(vfs_owner(v, "/acme", anna, 0, ER)); OK(vfs_owner(v, "/other", ben, 0, ER)); NO(VU_E_NOTFOUND, vfs_owner(v, "/acme", ben, 0, ER));
    OK(vfs_perm(v, "/acme", VFS_LINUX, 0777, ER));
    OK(vfs_as(v, anna, ER));
    OK(vfs_put(v, "/mine", hello, 5, ER)); NO(VU_E_NOTFOUND, vfs_stat(v, "/acme", &e, ER)); NO(VU_E_NOTFOUND, vfs_stat(v, "/v", &e, ER)); NO(VU_E_ARG, vfs_remove(v, "/", ER));
    { uint8_t *x = calloc(1, 2000); NO(VU_E_FULL, vfs_put(v, "/large", x, 2000, ER)); free(x); }
    OK(vfs_put(v, "/2", hello, 5, ER)); OK(vfs_put(v, "/3", hello, 5, ER)); NO(VU_E_FULL, vfs_put(v, "/4", hello, 5, ER)); OK(vfs_remove(v, "/3", ER));
    OK(vfs_as(v, ben, ER)); NO(VU_E_NOTFOUND, vfs_stat(v, "/mine", &e, ER));
    OK(vfs_as(v, VFS_ADMIN, ER)); OK(vfs_stat(v, "/acme/mine", &e, ER)); NO(VU_E_PERM, vfs_move(v, "/acme/mine", "/other/mine", 0, ER)); NO(VU_E_PERM, vfs_name(v, "/acme/mine", "/mine", ER)); NO(VU_E_ARG, vfs_move(v, "/acme", "/b", 0, ER));
    Uses u = {0, 0};
    OK(vfs_tenants(v, see_tenant, &u, ER));
    OK(vfs_tenant_suspend(v, t1, 1, ER)); OK(vfs_as(v, anna, ER)); NO(VU_E_PERM, vfs_read(v, "/mine", 0, b, 5, &got, ER)); OK(vfs_as(v, VFS_ADMIN, ER)); OK(vfs_tenant_suspend(v, t1, 0, ER));
    NO(VU_E_ARG, vfs_tenant_remove(v, t1, ER));
    OK(vfs_check(v, 1, NULL, ER));
    /* small files stand in the tree. Their bytes are not told to who may only see the entry */
    OK(vfs_put(v, "/small", hello, 5, ER)); OK(vfs_stat(v, "/small", &e, ER)); CHECK(e.size == 5 && !e.target_len, "the bytes of a file as a target");
    OK(vfs_write(v, "/small", 3, (const uint8_t *)"p me", 4, ER)); OK(vfs_read(v, "/small", 0, b, sizeof b, &got, ER)); CHECK(got == 7 && !memcmp(b, "help me", 7), "a small file that is written in place");
    { static uint8_t x[1000]; OK(vfs_write(v, "/small", 7, x, sizeof x, ER)); OK(vfs_read(v, "/small", 0, b, 7, &got, ER)); CHECK(!memcmp(b, "help me", 7), "a small file that has grown"); }
    OK(vfs_check(v, 1, NULL, ER));
    /* the log of access. Without a trail "must" stops everything but switching it off */
    int log = 0;
    OK(vfs_log(v, VFS_LOG_READ | VFS_LOG_MUST, ER)); OK(vfs_logged(v, &log, ER)); CHECK(log == (VFS_LOG_READ | VFS_LOG_MUST), "log %d", log);
    NO(VU_E_PERM, vfs_read(v, "/small", 0, b, 5, &got, ER)); OK(vfs_put(v, "/small", hello, 5, ER)); OK(vfs_log(v, 0, ER)); OK(vfs_read(v, "/small", 0, b, 5, &got, ER));
    /* with a trail: what was refused stands in it, also when nobody asked for a log */
    {
        char trail[700]; snprintf(trail, sizeof trail, "%s.trail", path); gone(trail); const VfsPrincipal p = {.name = "carl", .kind = VFS_USER}; uint64_t carl = 0;
        OK(vfs_principal_add(v, &p, &carl, ER)); OK(vfs_perm(v, "/small", VFS_LINUX, 0600, ER));
        OK(vcol_audit_start(trail, NULL, NULL, "tester", ER));
        OK(vfs_as(v, carl, ER)); NO(VU_E_PERM, vfs_read(v, "/small", 0, b, 5, &got, ER)); OK(vfs_as(v, VFS_ADMIN, ER)); OK(vfs_read(v, "/small", 0, b, 5, &got, ER));
        OK(vcol_audit_stop(ER));
        static char t[1 << 16]; FILE *f = fopen(trail, "rb"); const size_t n = f ? fread(t, 1, sizeof t - 1, f) : 0; if (f) fclose(f); t[n] = 0;
        const char *at = strstr(t, "\"action\":\"fs.read\""); CHECK(at && strstr(at, "\"outcome\":\"denied\""), "a refused access is not in the trail");
        CHECK(!at || !strstr(at + 1, "\"action\":\"fs.read\""), "one that nobody asked for is in the trail");
        gone(trail);
    }
    /* the task that does the work on the blobs */
    VfsCaring *c = NULL;
    const VfsCare once = {.alike = 1, .join = 1, .clean = 1, .check = 1};
    uint64_t rounds = 0;
    OK(vfs_care_start(path, &once, &c, ER));
    for (int k = 0; c && k < 200 && !rounds; k++) { usleep(100000); vfs_care_state(c, NULL, &rounds, ER); }
    CHECK(rounds == 1, "the task has done %llu rounds", (unsigned long long)rounds);
    OK(vfs_care_stop(c, ER));
    OK(vfs_close(v, ER));
}

/* ================================================================ many entries in one step: as if each had been a call */

#define MANY 2600
static void item_bytes(uint32_t k, uint8_t *b, uint64_t *n) {         /* what file k holds: sizes around every limit, some twice, some only zeros */
    static const uint32_t size[] = {0, 1, 256, 257, 700, 5000, 131072, 200000, 262144, 262145, 1100000};
    const uint32_t same = k % 7 == 3 ? k - k % 70 : k;
    uint64_t x = same * 2654435761u + 7;
    *n = size[same % 211 < 200 ? same % 6 : 6 + same % 5];
    for (uint64_t i = 0; i < *n; i++) { x = x * 6364136223846793005ull + 1442695040888963407ull; b[i] = same % 13 == 5 ? 0 : same % 3 ? (uint8_t)('a' + (x >> 60)) : (uint8_t)(x >> 56); }
}
static void together(void) {
    static const uint8_t to[] = "../a";
    Vfs *v = NULL;
    VfsItem *it = calloc(MANY + 64, sizeof *it);
    uint8_t **b = calloc(MANY + 64, sizeof *b), *w = malloc(1200000);
    uint64_t n, got;
    uint32_t m = 0, done = 9;
    VfsEntry e;
    VfsReport r;
    char p[64];
    gone(path);
    OK(vfs_make(path, VFS_LINUX, 0, ER)); OK(vfs_open(path, NULL, &v, ER));
    if (!v) return;
#define ADD(k_, p_, b_, n_, l_) do { it[m].kind = (k_); it[m].path = strdup(p_); it[m].p = (b_); it[m].n = (n_); it[m++].letters = (l_); } while (0)
    for (int k = 0; k < 9; k++) { snprintf(p, sizeof p, "/d%d", k); ADD(VFS_FOLDER, p, NULL, 0, k ? 0700 : -1); }
    for (uint32_t k = 0; k < MANY; k++) {
        b[k] = malloc(1200000); item_bytes(k, b[k], &n); b[k] = realloc(b[k], n + 1);
        snprintf(p, sizeof p, "/d%u/f%u.txt", k % 9, k); ADD(VFS_FILE, p, b[k], n, k % 2 ? 0640 : -1);
    }
    ADD(VFS_LINK, "/d1/link", to, 4, -1); ADD(VFS_FOLDER, "/d1", NULL, 0, 0755); ADD(0, "/d2", NULL, 0, 0500);
    OK(vfs_many(v, it, m, &done, ER)); CHECK(done == m, "%u of %u are in", done, m);
    for (int again = 0; again < 2; again++) {
        for (uint32_t k = 0; k < MANY; k++) {
            item_bytes(k, w, &n); snprintf(p, sizeof p, "/d%u/f%u.txt", k % 9, k);
            uint8_t *q = malloc(n + 10);
            OK(vfs_read(v, p, 0, q, n + 10, &got, ER)); CHECK(got == n && !memcmp(q, w, n), "%s has other bytes", p);
            free(q);
            if (k < 20) { OK(vfs_stat(v, p, &e, ER)); CHECK((e.perm & 0777) == (k % 2 ? 0640 : 0644), "%s: %o", p, (unsigned)e.perm); }
        }
        OK(vfs_stat(v, "/d1", &e, ER)); CHECK((e.perm & 0777) == 0700, "a folder that was there keeps its letters: %o", (unsigned)e.perm);
        OK(vfs_stat(v, "/d2", &e, ER)); CHECK((e.perm & 0777) == 0500, "letters alone: %o", (unsigned)e.perm);
        OK(vfs_stat(v, "/d1/link", &e, ER)); CHECK(e.kind == VFS_LINK && e.target_len == 4, "the link");
        OK(vfs_check(v, 1, &r, ER)); CHECK(r.files == MANY && r.blobs < 80, "%llu files, %llu blobs", (unsigned long long)r.files, (unsigned long long)r.blobs);
        if (!again) {                                                 /* all once more, and twice with other bytes: the old ones are read while new ones are there already */
            OK(vfs_many(v, it, m - 3, &done, ER));
            for (int z = 0; z < 2; z++) { for (uint32_t k = 9; k < m - 3; k++) if (it[k].n > 60000) for (uint64_t i = 0; i < it[k].n; i += 40000) b[k - 9][i] ^= 1; OK(vfs_many(v, it, m - 3, &done, ER)); CHECK(done == m - 3, "%u", done); }
            OK(vfs_check(v, 1, NULL, ER));
            OK(vfs_join(v, NULL, NULL, ER)); OK(vfs_clean(v, NULL, ER)); OK(vfs_close(v, ER)); OK(vfs_open(path, NULL, &v, ER)); }
    }
    /* one that cannot be: those before it are in, it and those behind it are not */
    static const uint8_t old[90000] = {1}, new_[90001] = {1, 2};
    VfsItem few[] = {{VFS_FOLDER, "/z", NULL, 0, -1}, {VFS_FILE, "/z/a", old, sizeof old, -1}, {VFS_FILE, "/z/a", new_, sizeof new_, -1}, {VFS_FILE, "/z", old, 5, -1}, {VFS_FILE, "/z/b", old, 5, -1}};
    NO(VU_E_ARG, vfs_many(v, few, 5, &done, ER)); CHECK(done == 3, "%u are in, not 3", done);
    OK(vfs_read(v, "/z/a", 0, w, 100000, &got, ER)); CHECK(got == sizeof new_ && !memcmp(w, new_, got), "the same name twice"); NO(VU_E_NOTFOUND, vfs_stat(v, "/z/b", &e, ER));
    few[0].path = "/no/where"; NO(VU_E_NOTFOUND, vfs_many(v, few, 5, &done, ER)); CHECK(!done, "%u", done);
    few[0].kind = 9; NO(VU_E_ARG, vfs_many(v, few, 5, &done, ER)); OK(vfs_many(v, few, 0, &done, ER)); NO(VU_E_ARG, vfs_many(v, NULL, 1, NULL, ER));
    /* a tenant that is full, and one that must not see what others have */
    const VfsTenant full = {.name = "full", .bytes_most = 3000}, other = {.name = "other"};
    uint64_t id;
    OK(vfs_tenant_add(v, &full, &id, ER)); OK(vfs_tenant_add(v, &other, &id, ER));
    VfsItem mine[] = {{VFS_FILE, "/other/a", old, 2000, -1}, {VFS_FILE, "/full/a", old, 2000, -1}, {VFS_FILE, "/other/b", old, 2000, -1}, {VFS_FILE, "/full/b", old, 2000, -1}, {VFS_FILE, "/other/c", old, 2000, -1}};
    NO(VU_E_FULL, vfs_many(v, mine, 5, &done, ER)); CHECK(done == 3, "%u are in, not 3", done);
    NO(VU_E_NOTFOUND, vfs_stat(v, "/full/b", &e, ER)); OK(vfs_check(v, 1, NULL, ER));
    OK(vfs_close(v, ER));
    for (uint32_t k = 0; k < m; k++) free((void *)(uintptr_t)it[k].path);
    for (uint32_t k = 0; k < MANY; k++) free(b[k]);
    free(it); free(b); free(w);
#ifndef _WIN32
    /* killed at any moment: whole files only, the first ones without a gap, and all that was told as done */
    for (int round = 0; round < 12; round++) {
        int fd[2];
        uint32_t told = 0, x;
        gone(path); OK(vfs_make(path, VFS_LINUX, 0, ER));
        if (pipe(fd)) break;
        fflush(stdout);
        const pid_t pid = fork();
        if (!pid) {
            char name[40][16];
            static uint8_t z[40][3000];
            VfsItem y[40];
            Vfs *c = NULL;
            if (vfs_open(path, NULL, &c, ER)) _exit(1);
            for (uint32_t k = 0;; k += 40) {
                for (uint32_t i = 0; i < 40; i++) { snprintf(name[i], 16, "/k%u", k + i); memset(z[i], (int)((k + i) % 251 + 1), 3000); y[i] = (VfsItem){VFS_FILE, name[i], z[i], 100 + (k + i) % 2900, -1}; }
                if (vfs_many(c, y, 40, NULL, ER)) _exit(1);
                x = k + 40;
                if (write(fd[1], &x, 4) != 4) _exit(1);
            }
        }
        close(fd[1]);
        poll(NULL, 0, 30 + (int)(rng() % 250)); kill(pid, SIGKILL); waitpid(pid, NULL, 0);
        while (read(fd[0], &x, 4) == 4) told = x;
        close(fd[0]);
        OK(vfs_open(path, NULL, &v, ER)); if (!v) return;
        OK(vfs_check(v, 1, &r, ER)); CHECK(r.files >= told && r.files % 40 == 0, "%llu files, %u were told", (unsigned long long)r.files, told);
        for (uint32_t k = 0; k < r.files; k++) {
            uint8_t z[3000]; int same_ = 1;
            snprintf(p, sizeof p, "/k%u", k); OK(vfs_read(v, p, 0, z, 3000, &got, ER));
            for (uint64_t i = 0; i < got; i++) same_ &= z[i] == k % 251 + 1;
            CHECK(got == 100 + k % 2900 && same_, "%s after the kill", p);
        }
        OK(vfs_close(v, ER)); v = NULL;
    }
#endif
}
/* ================================================================ writers at the same time: every change that was told as done is there, whichever handle did it */

#define WRITERS 4
#define ROUNDS 60
typedef struct { Vfs *v; int no, own, bad; char why[300]; } Writer;
static void *writes(void *who) {
    Writer *w = who;
    char p[40];
    Vfs *v = w->v;
    if (w->own) { const VfsOpt o = {.wait_ms = 60000}; if (vfs_open(path, &o, &v, w->why, sizeof w->why)) { w->bad = 1; return NULL; } }
    for (int k = 0; k < ROUNDS && !w->bad; k++) { snprintf(p, sizeof p, "/w%d-%d", w->no, k); w->bad = vfs_put(v, p, hello, 5, w->why, sizeof w->why) != 0; }
    if (w->own) { char e[8]; vfs_close(v, e, sizeof e); }
    return NULL;
}
static void writers(int own) {                                        /* own: each has a handle; else they share one */
    Vfs *v = NULL;
    pthread_t t[WRITERS];
    Writer w[WRITERS];
    VfsReport r;
    gone(path);
    OK(vfs_make(path, VFS_LINUX, 0, ER)); OK(vfs_open(path, NULL, &v, ER));
    if (!v) return;
    memset(w, 0, sizeof w);
    for (int k = 0; k < WRITERS; k++) { w[k].v = v; w[k].no = k; w[k].own = own; CHECK(!pthread_create(&t[k], NULL, writes, &w[k]), "no thread"); }
    for (int k = 0; k < WRITERS; k++) { pthread_join(t[k], NULL); CHECK(!w[k].bad, "writer %d: %s", k, w[k].why); }
    OK(vfs_close(v, ER)); OK(vfs_open(path, NULL, &v, ER));
    if (v) { OK(vfs_check(v, 1, &r, ER)); CHECK(r.files == WRITERS * ROUNDS, "%llu files", (unsigned long long)r.files); OK(vfs_close(v, ER)); }
}

/* ================================================================ damaged files: an error or the right bytes, never a crash and never an endless loop */

static int look_all(void *who, const VfsEntry *e) { (void)who; (void)e; return 0; }
static void damaged(uint64_t many) {
    Vfs *v = NULL;
    WJBuf all = {0};
    char hurt[320];
    static uint8_t b[200000];
    gone(path);
    OK(vfs_make(path, VFS_MASK16, 0, ER)); OK(vfs_open(path, NULL, &v, ER));
    if (!v) return;
    fill(b, sizeof b);
    OK(vfs_folder(v, "/a", -1, 0, ER)); OK(vfs_put(v, "/a/x", b, sizeof b, ER)); OK(vfs_name(v, "/a/x", "/y", ER)); OK(vfs_attr_set(v, "/y", "k", hello, 5, ER)); OK(vfs_version_save(v, "/y", &(uint64_t){0}, ER));
    const VfsTenant t = {.name = "t"};
    OK(vfs_tenant_add(v, &t, NULL, ER));
    OK(vfs_close(v, ER));
    snprintf(hurt, sizeof hurt, "%s_hurt.vcol", path);
    FILE *f = fopen(path, "rb");
    CHECK(f != NULL, "%s cannot be read", path);
    if (!f) return;
    for (size_t r; (r = fread(b, 1, sizeof b, f)) > 0;) wjb_put(&all, b, r);
    fclose(f);
    for (uint64_t k = 0; k < many; k++) {
        gone(hurt);
        if (!(f = fopen(hurt, "wb"))) break;
        fwrite(all.p, 1, (size_t)all.n, f);
        for (uint32_t i = 0, n = 1 + (uint32_t)(rng() % 4); i < n; i++) { const uint8_t c = (uint8_t)rng(); fseek(f, (long)(rng() % all.n), SEEK_SET); fwrite(&c, 1, 1, f); }
        fclose(f);
        if (vfs_open(hurt, NULL, &v, ER)) { good_++; continue; }
        uint64_t got;
        vfs_check(v, 1, NULL, ER); vfs_list(v, "/", NULL, look_all, NULL, ER); vfs_read(v, "/a/x", 0, b, sizeof b, &got, ER);
        vfs_put(v, "/a/x", hello, 5, ER); vfs_remove(v, "/y", ER); vfs_clean(v, NULL, ER);
        vfs_close(v, ER);
        good_++;
    }
    gone(hurt); free(all.p);
}

/* ================================================================ the core of a mount */

static void core(void) {
    Vmt *m = NULL;
    Vfs *v = NULL;
    VmtAttr d, a, x;
    VmtHandle *h = NULL, *g = NULL;
    VmtEntry e;
    uint8_t *b = malloc(300000), *w = malloc(300000);
    uint64_t got, size = 0;
    gone(path);
    OK(vfs_make(path, VFS_LINUX, 0, ER)); OK(vmt_open(path, NULL, &m, ER));
    if (!m) return;
    memset(b, 0, 300000);
    OK(vmt_make(m, 1, "d", VFS_FOLDER, 0750, NULL, &d, ER)); CHECK(d.mode == 0750, "mode %o", (unsigned)d.mode);
    OK(vmt_make(m, d.no, "f", VFS_FILE, 0600, NULL, &a, ER)); NO(VU_E_EXISTS, vmt_make(m, d.no, "f", VFS_FILE, 0600, NULL, &x, ER));
    OK(vmt_begin(m, a.no, VMT_READ | VMT_WRITE, &h, ER));
    for (int k = 0; h && k < 3000; k++) {                             /* what waits is seen at once, by everybody who reads */
        const uint64_t at_ = rng() % 250000, n = 1 + rng() % 5000;
        fill(w, n);
        OK(vmt_write(m, h, at_, w, n, ER)); memcpy(b + at_, w, n); if (at_ + n > size) size = at_ + n;
        if (k % 50 == 0) { OK(vmt_read(m, h, 0, w, 300000, &got, ER)); CHECK(got == size && !memcmp(b, w, size), "step %d: other bytes than were written", k); }
        if (k % 700 == 0) OK(vmt_sync(m, h, ER));
    }
    OK(vmt_attr(m, a.no, &x, ER)); CHECK(x.size == size, "size %llu, not %llu", (unsigned long long)x.size, (unsigned long long)size);
    /* deleted, and replaced, while it is open */
    OK(vmt_remove(m, d.no, "f", 0, ER)); NO(VU_E_NOTFOUND, vmt_lookup(m, d.no, "f", &x, ER));
    OK(vmt_read(m, h, 0, w, 300000, &got, ER)); CHECK(got == size && !memcmp(b, w, size), "a deleted file that is open");
    OK(vmt_make(m, d.no, "f", VFS_FILE, 0644, NULL, &a, ER)); OK(vmt_begin(m, a.no, VMT_READ | VMT_WRITE, &g, ER)); OK(vmt_write(m, g, 0, hello, 5, ER));
    OK(vmt_make(m, d.no, "n", VFS_FILE, 0644, NULL, &x, ER)); OK(vmt_rename(m, d.no, "n", d.no, "f", 1, ER));
    OK(vmt_read(m, g, 0, w, 100, &got, ER)); CHECK(got == 5 && !memcmp(w, hello, 5), "a replaced file that is open");
    VmtHandle *l = NULL;
    OK(vmt_begin(m, d.no, 0, &l, ER));
    CHECK(vmt_entry(m, l, 0, &e, ER) == 1 && !strcmp(e.name, "f"), "the only entry"); free(e.name); CHECK(!vmt_entry(m, l, 1, &e, ER), "hidden names are seen");
    OK(vmt_end(m, l, ER));
    NO(VMT_E_NOTEMPTY, vmt_remove(m, 1, "d", 1, ER)); NO(VMT_E_FOLDER, vmt_remove(m, 1, "d", 0, ER));
    OK(vmt_end(m, h, ER)); OK(vmt_end(m, g, ER));
    OK(vmt_attr_set(m, d.no, "user.a", hello, 5, 1, ER)); NO(VU_E_EXISTS, vmt_attr_set(m, d.no, "user.a", hello, 5, 1, ER)); NO(VMT_E_NOATTR, vmt_attr_set(m, d.no, "user.b", hello, 5, 2, ER)); NO(VMT_E_NOATTR, vmt_attr_get(m, d.no, "user.b", w, 5, &got, ER));
    /* who makes a file may write it, even with letters that let nobody: once */
    OK(vmt_make(m, d.no, "ro", VFS_FILE, 0444, NULL, &a, ER)); OK(vmt_begin(m, a.no, VMT_WRITE, &h, ER)); OK(vmt_write(m, h, 0, hello, 5, ER)); OK(vmt_end(m, h, ER));
    NO(VU_E_PERM, vmt_begin(m, a.no, VMT_WRITE, &h, ER)); OK(vmt_begin(m, a.no, VMT_READ, &h, ER)); OK(vmt_read(m, h, 0, w, 100, &got, ER)); CHECK(got == 5, "%d bytes", (int)got); OK(vmt_end(m, h, ER));
    OK(vmt_up(m, a.no, &x, ER)); CHECK(x.no == d.no, "the folder above"); OK(vmt_may(m, d.no, "ro", VFS_DELETE, ER)); OK(vmt_remove(m, d.no, "ro", 0, ER));
    /* a folder that moves takes the numbers in it along */
    OK(vmt_lookup(m, d.no, "f", &a, ER)); OK(vmt_rename(m, 1, "d", 1, "dd", 0, ER)); OK(vmt_attr(m, a.no, &x, ER)); CHECK(x.no == a.no, "after its folder was moved");
    OK(vmt_close(m, ER));
    OK(vfs_open(path, NULL, &v, ER));
    if (v) { VfsReport r; OK(vfs_check(v, 1, &r, ER)); CHECK(r.files == 1, "%llu files are left, not 1", (unsigned long long)r.files); OK(vfs_close(v, ER)); }
    free(b); free(w);
}

/* what waits is saved by the times of the file (utils/autosave), many files in one flush */
static uint64_t kept(const char *name) { Vfs *v = NULL; VfsEntry e; VfsOpt o; memset(&o, 0, sizeof o); o.read_only = 1; uint64_t n = 0; OK(vfs_open(path, &o, &v, ER)); if (v) { if (!vfs_stat(v, name, &e, ER)) n = e.size; vfs_close(v, ER); } return n; }
static void times(const char *f, ...) { char q[2000], a[1500]; WJBuf o = {NULL, 0, 0}; va_list l; va_start(l, f); vsnprintf(a, sizeof a, f, l); va_end(l); snprintf(q, sizeof q, "{\"path\":\"%s\",%s}", path, a); OK(vcol_autosave(q, strlen(q), &o, ER)); free(o.p); }
static uint64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000; }
static void saved(void) {
    uint64_t from = now_ms(); int slow = 0, early = 0;
    Vmt *m = NULL; VmtAttr a[20]; VmtHandle *h[20]; char n[30]; gone(path);
    OK(vfs_make(path, VFS_LINUX, 0, ER)); times("\"do\":\"set\",\"after_ms\":1000,\"every_ms\":0"); OK(vmt_open(path, NULL, &m, ER)); if (!m) return;
    from = now_ms(); for (int k = 0; k < 20; k++) { snprintf(n, sizeof n, "f%d", k); OK(vmt_make(m, 1, n, VFS_FILE, 0644, NULL, &a[k], ER)); OK(vmt_begin(m, a[k].no, VMT_WRITE, &h[k], ER)); OK(vmt_write(m, h[k], 0, hello, 5, ER)); }
    if (now_ms() - from < 900) { vmt_autosave(m); CHECK(now_ms() - from > 900 || !kept("/f3"), "saved at once"); early = kept("/f7") != 0; }      /* a slow computer may be past the second already */
    { VcolAutosave s; vcol_autosave_of(path, &s); CHECK(s.own && s.on && s.after_ms == 1000 && !s.every_ms, "the times of the file"); }
    usleep(1200000); from = now_ms(); OK(vmt_write(m, h[7], 5, hello, 5, ER)); vmt_autosave(m); slow = now_ms() - from > 900;
    CHECK(kept("/f3") == 5 && kept("/f19") == 5, "not saved a second after the last change"); CHECK(slow || early || !kept("/f7"), "saved right after a change");
    times("\"do\":\"set\",\"after_ms\":0,\"every_ms\":2000"); usleep(1000000); OK(vmt_write(m, h[7], 10, hello, 5, ER)); usleep(1100000); vmt_autosave(m); CHECK(kept("/f7") == 15, "not saved while the work goes on: %d", (int)kept("/f7"));
    times("\"do\":\"off\""); usleep(2100000); OK(vmt_write(m, h[7], 15, hello, 5, ER)); vmt_autosave(m); usleep(2100000); vmt_autosave(m); CHECK(kept("/f7") == 15, "saved though it is off");
    OK(vmt_sync(m, h[7], ER)); CHECK(kept("/f7") == 20, "fsync"); OK(vmt_write(m, h[8], 5, hello, 5, ER)); for (int k = 0; k < 20; k++) OK(vmt_end(m, h[k], ER)); OK(vmt_close(m, ER)); CHECK(kept("/f8") == 10, "not there after the end"); times("\"do\":\"reset\"");
}

#ifndef _WIN32
/* ================================================================ the NFS server, asked as macOS asks it */

typedef struct { int fd; uint32_t xid, uid; uint8_t q[200000], r[200000]; uint32_t n, at, len; } Ask;
static void put32(Ask *k, uint32_t v) { v = htonl(v); memcpy(k->q + k->n, &v, 4); k->n += 4; }
static void put64(Ask *k, uint64_t v) { put32(k, (uint32_t)(v >> 32)); put32(k, (uint32_t)v); }
static void puts_(Ask *k, const void *p, uint32_t n) { put32(k, n); memset(k->q + k->n, 0, n + 4); if (n) memcpy(k->q + k->n, p, n); k->n += (n + 3) & ~3u; }
static uint32_t get32(Ask *k) { uint32_t v = 0; if (k->at + 4 <= k->len) memcpy(&v, k->r + k->at, 4); k->at += 4; return ntohl(v); }
static uint64_t get64(Ask *k) { const uint64_t h = get32(k); return h << 32 | get32(k); }
static void begin(Ask *k, uint32_t prog, uint32_t proc) {
    k->n = 4;
    put32(k, ++k->xid); put32(k, 0); put32(k, 2); put32(k, prog); put32(k, 3); put32(k, proc);
    put32(k, 1); put32(k, 20); put32(k, 0); put32(k, 0); put32(k, k->uid); put32(k, 0); put32(k, 0);      /* AUTH_UNIX without a name */
    put32(k, 0); put32(k, 0);
}
static int all_of(int fd, uint8_t *p, size_t n) { while (n) { const ssize_t r = recv(fd, p, n, 0); if (r <= 0) return 0; p += r; n -= (size_t)r; } return 1; }
/* -> the status of the call; 1000000 and more: RPC itself has refused it; UINT32_MAX: the connection has ended */
static uint32_t ask(Ask *k) {
    uint32_t v = htonl(0x80000000u | (k->n - 4));
    memcpy(k->q, &v, 4);
    if (send(k->fd, k->q, k->n, MSG_NOSIGNAL) != (ssize_t)k->n || !all_of(k->fd, (uint8_t *)&v, 4)) return UINT32_MAX;
    k->len = ntohl(v) & 0x7fffffffu; k->at = 0;
    if (k->len > sizeof k->r || !all_of(k->fd, k->r, k->len)) return UINT32_MAX;
    CHECK(get32(k) == k->xid, "the answer to another call");
    get32(k);
    if (get32(k)) return 1000000;
    get32(k); get32(k);
    const uint32_t st = get32(k);
    return st ? 1000000 + st : get32(k);
}
static void skip_attr(Ask *k) { if (get32(k)) k->at += 84; }
static int nfs_connect(uint16_t port) {
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port), .sin_addr = {htonl(INADDR_LOOPBACK)}};
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(!connect(fd, (struct sockaddr *)&a, sizeof a), "nobody listens");
    return fd;
}
static void nfs(void) {
    static Ask k, o;
    Vmt *m = NULL;
    Vmn *s = NULL;
    uint16_t port = 0;
    char seen[1024];
    uint8_t top[64], file[64], bad[64], w[100000], verf[8];
    uint32_t z, zf, st;
    gone(path);
    OK(vfs_make(path, VFS_LINUX, 0, ER)); OK(vmt_open(path, NULL, &m, ER)); OK(vmn_open(m, path, NULL, &s, &port, seen, ER));
    if (!s) return;
    k.fd = nfs_connect(port); o.fd = nfs_connect(port); k.uid = o.uid = (uint32_t)getuid();
    begin(&k, 100005, 1); puts_(&k, "/vcol-", 6); CHECK((st = ask(&k)) == 13, "a wrong path: %u", st);
    begin(&k, 100005, 1); puts_(&k, seen, (uint32_t)strlen(seen)); CHECK(!(st = ask(&k)), "MNT: %u", st);
    z = get32(&k); CHECK(z == 32, "a handle of %u bytes", z); memcpy(top, k.r + k.at, 32);
    begin(&o, 100005, 1); puts_(&o, seen, (uint32_t)strlen(seen)); CHECK((st = ask(&o)) == 13, "somebody else gets in with the path: %u", st);
    vmn_mounted(s);
    begin(&k, 100005, 1); puts_(&k, seen, (uint32_t)strlen(seen)); CHECK((st = ask(&k)) == 13, "the path is good for ever: %u", st);
    memcpy(bad, top, 32); bad[3] ^= 1;
    begin(&o, 100003, 1); puts_(&o, bad, 32); CHECK((st = ask(&o)) == 10001, "a wrong secret: %u", st);
    begin(&o, 100003, 1); puts_(&o, top, 31); CHECK((st = ask(&o)) == 10001, "a short handle: %u", st);
    if (k.uid) { k.uid++; begin(&k, 100003, 1); puts_(&k, top, 32); CHECK((st = ask(&k)) == 1000000, "another user: %u", st); k.uid--; }
    /* CREATE with 0444, WRITE, COMMIT, READ */
    begin(&k, 100003, 8); puts_(&k, top, 32); puts_(&k, "f", 1); put32(&k, 1); put32(&k, 1); put32(&k, 0444); for (int q = 0; q < 5; q++) put32(&k, 0);
    CHECK(!(st = ask(&k)), "CREATE: %u", st); get32(&k); zf = get32(&k); CHECK(zf == 32, "a handle of %u bytes", zf); memcpy(file, k.r + k.at, 32);
    fill(w, sizeof w);
    for (uint32_t at = 0; at < 1000000; at += sizeof w) {
        begin(&k, 100003, 7); puts_(&k, file, 32); put64(&k, at); put32(&k, sizeof w); put32(&k, 0); puts_(&k, w, sizeof w);
        CHECK(!(st = ask(&k)), "WRITE: %u", st); get32(&k); skip_attr(&k); CHECK(get32(&k) == sizeof w, "fewer bytes were written"); get32(&k); memcpy(verf, k.r + k.at, 8);
    }
    begin(&k, 100003, 21); puts_(&k, file, 32); put64(&k, 0); put32(&k, 0); CHECK(!(st = ask(&k)), "COMMIT: %u", st); get32(&k); skip_attr(&k); CHECK(!memcmp(verf, k.r + k.at, 8), "another verifier");
    begin(&k, 100003, 6); puts_(&k, file, 32); put64(&k, 900000); put32(&k, 131072); CHECK(!(st = ask(&k)), "READ: %u", st); skip_attr(&k);
    CHECK(get32(&k) == sizeof w, "not all bytes come"); CHECK(get32(&k) == 1, "the end is not told"); get32(&k); CHECK(!memcmp(k.r + k.at, w, sizeof w), "other bytes than were written");
    /* LOOKUP, RENAME, REMOVE, a list in small pieces */
    begin(&k, 100003, 14); puts_(&k, top, 32); puts_(&k, "f", 1); puts_(&k, top, 32); puts_(&k, "g", 1); CHECK(!(st = ask(&k)), "RENAME: %u", st);
    begin(&k, 100003, 3); puts_(&k, top, 32); puts_(&k, "f", 1); CHECK((st = ask(&k)) == 2, "LOOKUP of an old name: %u", st);
    begin(&k, 100003, 3); puts_(&k, top, 32); puts_(&k, "g", 1); CHECK(!(st = ask(&k)), "LOOKUP: %u", st); get32(&k); CHECK(!memcmp(file, k.r + k.at, 32), "another handle after a rename");
    for (int q = 0; q < 300; q++) { char t[20]; snprintf(t, sizeof t, "d%03d", q); begin(&k, 100003, 9); puts_(&k, top, 32); puts_(&k, t, 4); for (int y = 0; y < 6; y++) put32(&k, 0); CHECK(!(st = ask(&k)), "MKDIR: %u", st); }
    uint64_t cookie = 0, list = 0;
    uint32_t n = 0, end = 0, calls = 0;
    while (!end && calls++ < 1000) {
        begin(&k, 100003, 16); puts_(&k, top, 32); put64(&k, cookie); put64(&k, list); put32(&k, 512);
        if ((st = ask(&k))) { CHECK(0, "READDIR: %u", st); break; }
        skip_attr(&k); list = get64(&k);
        while (get32(&k)) { get64(&k); z = get32(&k); k.at += (z + 3) & ~3u; cookie = get64(&k); n++; }
        end = get32(&k);
        CHECK(k.at == k.len, "%u bytes, and %u were read", k.len, k.at);
    }
    CHECK(n == 303, "%u names, not 303", n);
    begin(&k, 100003, 12); puts_(&k, top, 32); puts_(&k, "g", 1); CHECK(!(st = ask(&k)), "REMOVE: %u", st);
    begin(&k, 100003, 1); puts_(&k, file, 32); CHECK((st = ask(&k)) == 70, "a deleted file: %u", st);
    /* calls with something wrong in them: an answer or the end of the connection, never more */
    for (int q = 0; q < 20000; q++) {
        begin(&k, rng() % 8 ? 100003 : 100005, (uint32_t)(rng() % 24)); puts_(&k, top, 32);
        for (uint64_t y = rng() % 12; y; y--) { if (rng() % 3) put32(&k, (uint32_t)(rng() % 4 ? rng() % 40 : rng())); else puts_(&k, "d001", 4); }
        if (rng() % 4 == 0) k.q[4 + rng() % (k.n - 4)] ^= (uint8_t)(1u << rng() % 8);
        uint32_t len = htonl(0x80000000u | (k.n - 4)), got;
        memcpy(k.q, &len, 4);
        if (send(k.fd, k.q, k.n, MSG_NOSIGNAL) != (ssize_t)k.n || !all_of(k.fd, (uint8_t *)&got, 4) || (ntohl(got) & 0x7fffffffu) > sizeof k.r || !all_of(k.fd, k.r, ntohl(got) & 0x7fffffffu)) { close(k.fd); k.fd = nfs_connect(port); }
    }
    close(k.fd); close(o.fd);
    vmn_close(s); OK(vmt_close(m, ER));
    Vfs *v = NULL;
    OK(vfs_open(path, NULL, &v, ER));
    if (v) { OK(vfs_check(v, 1, NULL, ER)); OK(vfs_close(v, ER)); }
}
#endif

/* ================================================================ the call of the packages (porting/tools/fs) */

static char said[70000];
static int say(const char *js, const void *data, uint64_t n) {        /* -> the code; the answer is in said */
    WJBuf o = {0};
    const int rc = vcol_port_fs(js, strlen(js), data, n, &o, ER);
    const size_t z = o.n < sizeof said - 1 ? (size_t)o.n : sizeof said - 1;
    if (z) memcpy(said, o.p, z);
    said[z] = 0;
    free(o.p);
    return rc;
}
static void port(void) {
    char js[PATH_MAX + 200];
    gone(path);
    snprintf(js, sizeof js, "{\"do\":\"make\",\"file\":\"%s\"}", path); OK(say(js, NULL, 0)); NO(VU_E_EXISTS, say(js, NULL, 0));
    snprintf(js, sizeof js, "{\"do\":\"open\",\"file\":\"%s\"}", path); OK(say(js, NULL, 0));
    int id = 0;
    CHECK(sscanf(said, "{\"handle\":%d}", &id) == 1, "open: %s", said);
#define SAY(rest) (snprintf(js, sizeof js, "{\"handle\":%d,%s}", id, rest), js)
    OK(say(SAY("\"do\":\"folder\",\"path\":\"/a\""), NULL, 0)); OK(say(SAY("\"do\":\"put\",\"path\":\"/a/f\""), hello, 5)); OK(say(SAY("\"do\":\"put\",\"path\":\"/a/g\",\"text\":\"x\""), NULL, 0));
    OK(say(SAY("\"do\":\"read\",\"path\":\"/a/f\""), NULL, 0)); CHECK(!strcmp(said, "hello"), "read: %s", said);
    OK(say(SAY("\"do\":\"read\",\"path\":\"/a/f\",\"start\":1,\"count\":3"), NULL, 0)); CHECK(!strcmp(said, "ell"), "a part: %s", said);
    OK(say(SAY("\"do\":\"list\",\"path\":\"/a\""), NULL, 0)); CHECK(strstr(said, "\"name\":\"f\"") && strstr(said, "\"name\":\"g\"") && !strstr(said, "hello"), "list: %s", said);
    OK(say(SAY("\"do\":\"many\",\"entries\":[{\"path\":\"/b\",\"kind\":\"folder\"},{\"path\":\"/b/x\",\"size\":2},{\"path\":\"/b/y\",\"size\":3},{\"path\":\"/b/l\",\"kind\":\"link\",\"target\":\"x\"}]"), hello, 5)); CHECK(!strcmp(said, "{\"done\":4}"), "many: %s", said);
    OK(say(SAY("\"do\":\"read\",\"path\":\"/b/y\""), NULL, 0)); CHECK(!strcmp(said, "llo"), "the second of many: %s", said);
    NO(VU_E_ARG, say(SAY("\"do\":\"many\",\"entries\":[{\"path\":\"/b/x\",\"size\":2}]"), hello, 5)); NO(VU_E_ARG, say(SAY("\"do\":\"many\",\"entries\":[{\"path\":\"/b/x\",\"size\":9}]"), hello, 5));
    OK(say(SAY("\"do\":\"remove\",\"path\":\"/b\",\"all\":true"), NULL, 0));
    OK(say(SAY("\"do\":\"user_add\",\"name\":\"anna\""), NULL, 0)); OK(say(SAY("\"do\":\"rule_add\",\"path\":\"/a\",\"principal\":\"anna\",\"effect\":\"deny\",\"rights\":[\"read\",\"write\"]"), NULL, 0));
    OK(say(SAY("\"do\":\"rules\",\"path\":\"/a\""), NULL, 0)); CHECK(strstr(said, "\"deny\"") && strstr(said, "[\"read\",\"write\"]"), "rules: %s", said);
    OK(say(SAY("\"do\":\"version_save\",\"path\":\"/a/f\""), NULL, 0)); OK(say(SAY("\"do\":\"cut\",\"path\":\"/a/f\",\"size\":0"), NULL, 0)); OK(say(SAY("\"do\":\"version_read\",\"path\":\"/a/f\",\"no\":1"), NULL, 0)); CHECK(!strcmp(said, "hello"), "a version: %s", said);
    NO(VU_E_ARG, say(SAY("\"do\":\"stat\""), NULL, 0)); NO(VU_E_ARG, say(SAY("\"do\":\"fly\""), NULL, 0)); NO(VU_E_ARG, say(SAY("\"do\":\"stat\",\"path\":\"/a\",\"color\":1"), NULL, 0)); NO(VU_E_ARG, say(SAY("\"do\":\"stat\",\"path\":\"/a\""), hello, 5));
    OK(say(SAY("\"do\":\"remove\",\"path\":\"/a\",\"all\":true"), NULL, 0)); OK(say(SAY("\"do\":\"check\""), NULL, 0)); CHECK(strstr(said, "\"files\":0,"), "check: %s", said);
    OK(say(SAY("\"do\":\"close\""), NULL, 0)); NO(VU_E_NOTFOUND, say(SAY("\"do\":\"stat\",\"path\":\"/\""), NULL, 0));
#undef SAY
}

int main(int n, char **a) {
    const uint64_t many = n > 1 ? strtoull(a[1], NULL, 0) : 1500;
    if (n > 2) rs = strtoull(a[2], NULL, 0) * 2654435761u + 1;
    const char *of = n > 3 ? a[3] : "msktwdcnpya";
    snprintf(path, sizeof path, "%s/fs_%d.vcol", getenv("TMPDIR") ? getenv("TMPDIR") : ".", (int)getpid());
    if (strchr(of, 's')) { CHECK(vfs_kernels_check(rs, 20000, ER) >= 0, "%s", er); single(); }
    if (strchr(of, 'k')) crowded(0);
    if (strchr(of, 't')) crowded(1);
    if (strchr(of, 'c')) core();
    if (strchr(of, 'a')) saved();
    if (strchr(of, 'w')) { writers(0); writers(1); }
#ifndef _WIN32
    if (strchr(of, 'n')) nfs();
#endif
    if (strchr(of, 'p')) port();
    if (strchr(of, 'y')) together();
    if (strchr(of, 'm')) model(many);
    if (strchr(of, 'd')) damaged(many / 5);
    gone(path);
    printf("fs: %d checks, %d failed\n", good_ + bad_, bad_);
    return bad_ != 0;
}
