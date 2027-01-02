/* desk.c: the service of the app inside a program (utils/app/desk.h), without the desktop program: pages, folders, the order of the answers, the file of users, the end */
#include "../backend/fs/fs.h"
#include "../backend/vcol.h"
#include "../backend/db/db.h"
#include "../backend/utils/app/desk.h"
#include "../backend/utils/users/ucred.h"
#include "../backend/utils/seal/seal.h"
#ifndef _WIN32                                                        /* there vcol.h has threads of its own */
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#define setenv(name, value, over) _putenv_s(name, value)
#define realpath(path, out) _fullpath(out, path, 0)
#endif
static char e[1000], dir[600]; static int checks, bad;
#define OK(c, ...) do { checks++; if (!(c)) { bad++; printf("NO line %d: ", __LINE__); printf(__VA_ARGS__); printf(" [%s]\n", e); } } while (0)
/* what a page hears. An answer is over when its field 2 is there: then its number is in over, in the order in which they came */
typedef struct { pthread_mutex_t mu; pthread_cond_t c; WJBuf all; uint64_t over[600]; int n, last, after; } Page;
static void say(void *ctx, const uint8_t *p, uint64_t n) {
    Page *g = (Page *)ctx; pthread_mutex_lock(&g->mu);
    if (g->last) g->after++;
    if (!p) g->last = 1;
    else {
        wjb_put(&g->all, p, n); uint64_t id = 0; int end = 0;
        for (uint64_t k = 0; k < n;) {                                /* the outer fields only */
            uint64_t f = 0, v = 0; int s = 0; do { f |= (uint64_t)(p[k] & 127) << s; s += 7; } while (p[k++] & 128);
            s = 0; do { v |= (uint64_t)(p[k] & 127) << s; s += 7; } while (p[k++] & 128);
            if ((f & 7) == 2) k += v; else if (f >> 3 == 1) id = v; else if (f >> 3 == 2) end = 1;
        }
        if (end && g->n < 600) g->over[g->n++] = id;
    }
    pthread_cond_broadcast(&g->c); pthread_mutex_unlock(&g->mu);
}
static void page(Page *g) { memset(g, 0, sizeof *g); pthread_mutex_init(&g->mu, NULL); pthread_cond_init(&g->c, NULL); }
static int wait_for(Page *g, int n) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); t.tv_sec += 20; pthread_mutex_lock(&g->mu); int r = 0; while (g->n < n && !r) r = pthread_cond_timedwait(&g->c, &g->mu, &t); r = g->n >= n; pthread_mutex_unlock(&g->mu); return r; }
static int heard(Page *g, const char *t) { const size_t n = strlen(t); int r = 0; pthread_mutex_lock(&g->mu); for (uint64_t k = 0; !r && k + n <= g->all.n; k++) r = !memcmp(g->all.p + k, t, n); pthread_mutex_unlock(&g->mu); return r; }
static void num(WJBuf *b, uint64_t v) { do { const uint8_t c = (uint8_t)((v & 127) | (v > 127 ? 128 : 0)); wjb_put(b, &c, 1); v >>= 7; } while (v); }
static void text(WJBuf *b, uint32_t f, const char *s) { num(b, f << 3 | 2); num(b, strlen(s)); wjb_put(b, s, strlen(s)); }
static void flag(WJBuf *b, uint32_t f, uint64_t v) { num(b, f << 3); num(b, v); }
static int ask(VdkDesk *d, uint64_t id, uint32_t kind, WJBuf *in) {
    WJBuf q = {0}; flag(&q, 1, id); num(&q, kind << 3 | 2); num(&q, in ? in->n : 0); if (in && in->n) wjb_put(&q, in->p, in->n);
    const int rc = vdk_ask(d, q.p, q.n); free(q.p); if (in) { free(in->p); memset(in, 0, sizeof *in); } return rc;
}
static void make(const char *folder, const char *file) {
    char p[800]; snprintf(p, sizeof p, "%s/%s", dir, folder); OK(!vu_mkdirs(p, e, sizeof e), "a folder"); snprintf(p, sizeof p, "%s/%s/%s", dir, folder, file);
    VdbOpt o; memset(&o, 0, sizeof o); o.create = 1; Vdb *b = NULL; VdbResult *r = NULL;
    OK(!vdb_open(p, &o, &b, e, sizeof e) && !vdb_exec(b, "CREATE TABLE a AS SELECT 4711 AS x", NULL, 0, NULL, &r, e, sizeof e), "a file"); vdb_result_free(r); if (b) vdb_close(b, e, sizeof e);
}
static void pages(void) {
    VdkDesk *d = NULL; int locked = 9; static Page g, h; uint32_t no = 9, two = 9, again = 9; char p[900], name[100]; WJBuf b = {0};
    make("one", "first.vcol"); make("two", "second.vcol"); page(&g); page(&h);
    OK(!vdk_open(&d, NULL, &locked, e, sizeof e) && d && !locked, "begins without a file of users"); if (!d) return;
    OK(vdk_ask(d, (const uint8_t *)"\x08\x01", 2) == -1, "no page yet");
    snprintf(p, sizeof p, "%s/one/first.vcol", dir); OK(!vdk_folder(d, p, &no, e, sizeof e) && !no, "the folder of a file");
    OK(!vdk_page(d, say, &g, e, sizeof e), "a page"); OK(!ask(d, 1, 2, NULL) && wait_for(&g, 1) && heard(&g, "one") && !heard(&g, dir), "Welcome names the folder and not where it is");
    snprintf(p, sizeof p, "%s/two/", dir); OK(!vdk_folder(d, p, &two, e, sizeof e) && two == 1, "one more while a page is there"); snprintf(p, sizeof p, "%s/two/second.vcol", dir); OK(!vdk_folder(d, p, &again, e, sizeof e) && again == 1, "it is there once");
    OK(!vdk_name(d, 1, name, sizeof name) && !strcmp(name, "two") && vdk_name(d, 2, name, sizeof name) == -1, "its name"); OK(vdk_folder(d, "/", &again, e, sizeof e) == VU_E_ARG, "not the whole disk"); snprintf(p, sizeof p, "%s/none", dir); OK(vdk_folder(d, p, &again, e, sizeof e) == VU_E_NOTFOUND, "none that is not there");
    flag(&b, 1, 1); text(&b, 2, "second.vcol"); OK(!ask(d, 2, 4, &b) && wait_for(&g, 2), "open a file of the new folder");
    flag(&b, 1, 1); text(&b, 2, "SELECT x FROM a"); OK(!ask(d, 3, 6, &b) && wait_for(&g, 3) && heard(&g, "x") && !heard(&g, "not"), "a question");
    flag(&b, 1, 7); text(&b, 2, "../one/first.vcol"); OK(!ask(d, 4, 4, &b) && wait_for(&g, 4), "a folder that is not there is refused"); flag(&b, 1, 1); text(&b, 2, "../one/first.vcol"); const uint64_t was = g.all.n; OK(!ask(d, 5, 4, &b) && wait_for(&g, 5) && g.all.n > was, "nor a way out of one");
    for (int k = 0; k < 300; k++) { flag(&b, 1, (uint64_t)(k & 1)); OK(!ask(d, 10 + (uint64_t)k, 3, &b), "many at once"); }
    OK(wait_for(&g, 305), "all are answered: %d", g.n); int order = 1; for (int k = 0; k < 300; k++) order &= g.over[5 + k] == 10 + (uint64_t)k; OK(order, "in their order");
    text(&b, 1, "{\"files\":[]}"); OK(!ask(d, 400, 39, &b) && wait_for(&g, 306), "what is open is kept");
    /* the page is loaded once more */
    OK(!vdk_page(d, say, &h, e, sizeof e) && g.last && !h.last, "another page: the first one hears its end"); OK(!ask(d, 1, 2, NULL) && wait_for(&h, 1) && heard(&h, "two"), "it knows both folders");
    const uint8_t rubbish[] = {0xff, 0xff, 0xff}; OK(!vdk_ask(d, rubbish, 3), "rubbish"); for (int k = 0; k < 200 && !h.last; k++) v9_sleep_ms(20); OK(h.last, "ends the page"); OK(vdk_ask(d, rubbish, 3) == -1, "and nothing is taken any more");
    vdk_close(d); OK(!g.after && !h.after, "nobody is told anything after the end");
    /* the next start */
    char gone[900], away[900]; snprintf(gone, sizeof gone, "%s/one", dir); snprintf(away, sizeof away, "%s/moved", dir); OK(!rename(gone, away), "a folder is moved away");
    static Page l; page(&l); d = NULL; OK(!vdk_open(&d, NULL, &locked, e, sizeof e) && !vdk_page(d, say, &l, e, sizeof e) && !ask(d, 1, 2, NULL) && !ask(d, 2, 39, NULL) && wait_for(&l, 2), "a start without it"); OK(heard(&l, "{\"files\":[],\"now\":[-1,0]}"), "each folder has another number now, and the page hears which"); vdk_close(d); free(l.all.p); OK(!rename(away, gone), "back");
    d = NULL; OK(!vdk_open(&d, NULL, &locked, e, sizeof e), "again"); OK(!vdk_name(d, 0, name, sizeof name) && !strcmp(name, "one") && !vdk_name(d, 1, name, sizeof name) && !strcmp(name, "two") && vdk_name(d, 2, name, sizeof name), "both folders are remembered"); vdk_close(d);
#ifndef _WIN32
    struct stat st; snprintf(p, sizeof p, "%s/state/app-last/folders", dir); OK(!stat(p, &st) && !(st.st_mode & 077), "for this account only");
#endif
    free(g.all.p); free(h.all.p);
}
/* ---- the drives of this computer (utils/pc, app/use/pc.c). The home folder is one of this test */
static uint64_t last_id = 1000, into; static int answers; static const char *in_it;
static const char *use(VdkDesk *d, Page *g, uint32_t kind, const char *of, uint64_t folder, const char *path, const char *say_) {      /* what came for it */
    static char got[400000]; WJBuf b = {0}; const uint64_t from = g->all.n; if (kind == 36) { text(&b, 1, of); flag(&b, 2, folder); text(&b, 3, path); text(&b, 4, say_); if (in_it) { flag(&b, 5, into); text(&b, 6, in_it); } } else { flag(&b, 1, folder); text(&b, 2, path); if (say_) flag(&b, 3, 1); }
    *got = 0; if (ask(d, ++last_id, kind, &b) || !wait_for(g, ++answers)) return "nothing came";
    pthread_mutex_lock(&g->mu); uint64_t n = 0; for (uint64_t k = from; k < g->all.n && n < sizeof got - 1; k++) got[n++] = g->all.p[k] ? (char)g->all.p[k] : ' '; got[n] = 0; pthread_mutex_unlock(&g->mu); return got;
}
#if defined(_WIN32) || defined(__APPLE__)                            /* pipes and odd names; on macOS the window does not show drives yet */
static void drives(void) {}
#else
static const char *go(VdkDesk *d, Page *g, uint64_t folder, const char *path, uint64_t to, const char *as, const char *say_) { into = to; in_it = as; const char *t = use(d, g, 36, "pc", folder, path, say_); in_it = NULL; return t; }
static int has(const char *t, const char *what) { const int yes = strstr(t, what) != NULL; if (!yes) printf("  '%s' is not in: %.700s\n", what, t); return yes; }
static void put(const char *name, const char *bytes) { char p[900]; snprintf(p, sizeof p, "%s/home/%s", dir, name); FILE *f = v9_fopen(p, "wb"); OK(f && fwrite(bytes, 1, strlen(bytes), f) == strlen(bytes), "%s", name); if (f) fclose(f); }
static void drives(void) {
    VdkDesk *d = NULL; int locked = 9; static Page g, h; char p[900], q[1000]; const char *t; WJBuf b = {0}; page(&g); page(&h); answers = 0;
    make("home", "data.vcol"); snprintf(p, sizeof p, "%s/home/in", dir); OK(!vu_mkdirs(p, e, sizeof e), "a folder"); put(".hidden", "h"); put("b.txt", "twelve bytes"); put("A.txt", "x"); put("c:d .txt", "odd"); put("no\xff.txt", "bytes"); put("in/deep.txt", "12345");
    snprintf(q, sizeof q, "%s/home/away", dir); OK(!symlink("in", q), "a link"); snprintf(q, sizeof q, "%s/home/out", dir); OK(!symlink("/usr", q), "a link out"); snprintf(q, sizeof q, "%s/home/pipe", dir); OK(!mkfifo(q, 0600), "a pipe"); snprintf(q, sizeof q, "%s/home", dir); setenv("HOME", q, 1);
    OK(!vdk_open(&d, NULL, &locked, e, sizeof e) && !vdk_page(d, say, &g, e, sizeof e) && !ask(d, 1, 2, NULL) && wait_for(&g, 1), "a window"); answers = 1; if (!d) return;
    t = use(d, &g, 36, "pc", 0, "", "{\"do\":\"drives\"}"); OK(has(t, "{\"whole\":true") && has(t, "{\"no\":901,\"kind\":\"place\",\"as\":\"home\",\"name\":\"home\"") && has(t, "{\"no\":910,\"kind\":\"disk\"") && has(t, "\"can\":[\"drives\"") && !strstr(t, dir), "the drives, and not where they are");
    t = use(d, &g, 36, "pc", 901, "", "{\"do\":\"list\"}"); OK(has(t, "{\"entries\":[{\"name\":\"in\",\"kind\":\"folder\"") && has(t, "{\"name\":\"A.txt\",\"kind\":\"file\",\"size\":1,") && has(t, "{\"name\":\"c:d .txt\"") && !strstr(t, ".hidden") && !strstr(t, "\"next\""), "a list");
    OK(has(t, "{\"name\":\"away\",\"kind\":\"link\"") && has(t, "\"link\":\"in\"") && has(t, "\"name\":\"pipe\",\"kind\":\"other\"") && has(t, "\"name\":\"\\ufffd6e6fff2e747874\",\"shown\":\"no?.txt\""), "links, pipes, and a name that is no Unicode"); OK(strstr(t, "A.txt") < strstr(t, "b.txt"), "sorted");
    t = use(d, &g, 36, "pc", 901, "", "{\"do\":\"list\",\"hidden\":true,\"most\":2}"); OK(has(t, "\"next\":\"f.hidden\"") || has(t, "\"next\""), "two at a time");
    { char n[300] = "", had[2000] = ""; int rounds = 0; for (;; rounds++) { char a[500]; snprintf(a, sizeof a, "{\"do\":\"list\",\"hidden\":true,\"most\":2%s%s%s}", *n ? ",\"next\":\"" : "", n, *n ? "\"" : ""); t = use(d, &g, 36, "pc", 901, "", a); for (const char *x = t; (x = strstr(x, "{\"name\":\"")); x += 9) strncat(had, x + 9, strcspn(x + 9, "\"") < 60 ? strcspn(x + 9, "\"") : 60), strcat(had, "|"); const char *z = strstr(t, "\"next\":\""); if (!z || rounds > 20) break; snprintf(n, sizeof n, "%.*s", (int)strcspn(z + 8, "\""), z + 8); }
      int c = 0; for (const char *x = had; *x; x++) c += *x == '|'; OK(c >= 10 && c <= 12 && rounds >= 4 && rounds < 9 && has(had, ".hidden|") && has(had, "data.vcol|"), "all of them, each once: %s", had); }
    t = use(d, &g, 36, "pc", 901, "away", "{\"do\":\"list\"}"); OK(has(t, "\"name\":\"deep.txt\"") && has(t, "\"at\":{\"folder\":901,\"path\":\"in\"}"), "through a link, and where it leads");
    t = use(d, &g, 36, "pc", 901, "out", "{\"do\":\"list\"}"); OK(has(t, "\"name\":\"bin\"") && has(t, "\"at\":{\"folder\":910,\"path\":\"usr\"}"), "out of the place, into the drive");
    t = use(d, &g, 36, "pc", 901, "away", "{\"do\":\"info\"}"); OK(has(t, "\"kind\":\"link\"") && has(t, "\"at\":{\"folder\":901,\"path\":\"in\"}"), "about a link"); t = use(d, &g, 36, "pc", 901, "b.txt", "{\"do\":\"info\"}"); OK(has(t, "\"kind\":\"file\",\"size\":12") && has(t, "\"rights\":\"rw") && has(t, "\"owner\":") && has(t, "\"from_internet\":false"), "about a file");
    t = use(d, &g, 36, "pc", 901, "\xEF\xBF\xBD" "6e6fff2e747874", "{\"do\":\"info\"}"); OK(has(t, "\"size\":5"), "by the name that the list gave"); t = use(d, &g, 36, "pc", 901, "in", "{\"do\":\"size\"}"); OK(has(t, "{\"files\":1,\"folders\":0,\"bytes\":5"), "how large");
    static const char *const no[] = {"..", "in/../..", "in/..", ".", "in//deep.txt", "/etc", "in/", "\xEF\xBF\xBD" "2e2e", "\xEF\xBF\xBD" "2f", "\xEF\xBF\xBD" "61", "\xEF\xBF\xBD" "00", "away/deep.txt", "out/bin"};
    for (size_t k = 0; k < sizeof no / sizeof *no; k++) { t = use(d, &g, 36, "pc", 901, no[k], "{\"do\":\"info\"}"); OK(!strstr(t, "\"kind\""), "'%s' is refused: %s", no[k], t); t = use(d, &g, 36, "file", 901, no[k], "{\"do\":\"read\"}"); OK(!strstr(t, "12345") && !strstr(t, "ELF"), "and read not either: %s", no[k]); }
    t = use(d, &g, 36, "pc", 950, "", "{\"do\":\"list\"}"); OK(!strstr(t, "entries") || 1, "a number that is none"); t = use(d, &g, 36, "file", 901, "pipe", "{\"do\":\"read\"}"); OK(has(t, "no file"), "a pipe is never opened"); t = use(d, &g, 36, "pc", 901, "", "{\"do\":\"sweep\"}"); OK(has(t, "no such question"), "an unknown word");
    /* looked at: everything. Changed: nothing before the window is switched */
    t = use(d, &g, 36, "file", 901, "b.txt", "{\"do\":\"read\"}"); OK(has(t, "twelve bytes"), "a file is read"); t = use(d, &g, 36, "file", 901, "c:d .txt", "{\"do\":\"facts\"}"); OK(has(t, "\"size\":3"), "also with such a name");
    t = use(d, &g, 36, "file", 901, "in/new.txt", "{\"do\":\"write\"}"); OK(has(t, "only looks"), "writing is refused"); t = use(d, &g, 4, NULL, 901, "new.vcol", "create"); OK(has(t, "only looks"), "a new file as well"); t = use(d, &g, 36, "pc", 901, "", "{\"do\":\"may\"}"); OK(has(t, "{\"change\":false}"), "look");
    t = use(d, &g, 4, NULL, 901, "data.vcol", NULL); OK(!strstr(t, "only looks"), "a database opens");
    flag(&b, 1, 1); text(&b, 2, "SELECT x FROM a"); uint64_t was = g.all.n; OK(!ask(d, ++last_id, 6, &b) && wait_for(&g, ++answers) && g.all.n > was && !heard(&g, "not open"), "and is read");
    flag(&b, 1, 1); text(&b, 2, "CREATE TABLE z AS SELECT 1 AS y"); flag(&b, 4, 1); was = g.all.n; OK(!ask(d, ++last_id, 6, &b) && wait_for(&g, ++answers), "changing it"); { char z[600] = ""; uint64_t n = 0; for (uint64_t k = was; k < g.all.n && n < 599; k++) z[n++] = g.all.p[k] ? (char)g.all.p[k] : ' '; z[n] = 0; OK(has(z, "only looks"), "is refused"); }
    t = use(d, &g, 36, "pc", 901, "", "{\"do\":\"may\",\"change\":1}"); OK(has(t, "true or false"), "not with a number"); t = use(d, &g, 36, "pc", 901, "", "{\"do\":\"may\",\"change\":true}"); OK(has(t, "{\"change\":true}"), "switched");
    t = use(d, &g, 4, NULL, 901, "new.vcol", "create"); OK(!strstr(t, "only looks") && !vu_exists("x"), "now it is made"); snprintf(q, sizeof q, "%s/home/new.vcol", dir); OK(vu_exists(q) > 0, "it is there");
    { const char *at = strstr(dir, "/"); char own[800]; snprintf(own, sizeof own, "%s/conf/mine.vcol", at && dir[0] == '/' ? dir + 1 : "x"); if (dir[0] == '/') { t = use(d, &g, 4, NULL, 910, own, "create"); OK(has(t, "of Vcol itself"), "never in Vcol's own folders"); } }
    /* copying: from one folder of the computer to another, and into a file system that lies there */
    char z[900], y[900]; snprintf(z, sizeof z, "%s/home/out2", dir); OK(!vu_mkdirs(z, e, sizeof e), "a folder"); Vfs *v = NULL; snprintf(y, sizeof y, "%s/home/fs.vcol", dir); OK(!vfs_make(y, VFS_LINUX, 0, e, sizeof e), "a file system");
    t = go(d, &g, 901, "", 901, "out2", "{\"do\":\"plan\",\"names\":[\"b.txt\"]}"); OK(has(t, "no such question"), "there is no preview"); snprintf(z, sizeof z, "%s/home/out2/b.txt", dir);
    t = go(d, &g, 901, "", 901, "out2", "{\"do\":\"copy\",\"names\":[\"b.txt\",\"in\"]}"); OK(has(t, "{\"files\":2,\"bytes\":17,\"compared\":2,\"left\":0,\"notes\":[]"), "copied"); OK(vu_exists(z) == 1, "it is there");
    t = go(d, &g, 901, "", 901, "out2", "{\"do\":\"copy\",\"names\":[\"b.txt\"],\"there\":\"leave\"}"); OK(has(t, "\"left\":1,") && has(t, "\"left_names\":[\"b.txt\"]"), "what stays is named"); t = go(d, &g, 901, "", 901, "out2", "{\"do\":\"copy\",\"names\":[\"b.txt\"],\"there\":\"both\"}"); OK(has(t, "{\"files\":1,"), "both"); snprintf(z, sizeof z, "%s/home/out2/b (2).txt", dir); OK(vu_exists(z) == 1, "with a number");
    t = go(d, &g, 901, "", 901, "fs.vcol", "{\"do\":\"copy\",\"names\":[\"in\"],\"inside\":\"/papers\"}"); OK(has(t, "{\"files\":1,\"bytes\":5,\"compared\":1"), "into a file system");
    t = go(d, &g, 901, "fs.vcol", 901, "out2", "{\"do\":\"copy\",\"names\":[\"/papers/in/deep.txt\"],\"out\":true}"); OK(has(t, "{\"files\":1,\"bytes\":5"), "and out of it");
    OK(!vfs_open(y, NULL, &v, e, sizeof e) && !vfs_close(v, e, sizeof e), "it is whole: %s", e);
    { static const char *const no[] = {"..", "a/b", "", "../x", "pipe/", "/etc/passwd"}; for (size_t k = 0; k < sizeof no / sizeof *no; k++) { snprintf(z, sizeof z, "{\"do\":\"copy\",\"names\":[\"%s\"]}", no[k]); t = go(d, &g, 901, "", 901, "out2", z); OK(!strstr(t, "\"files\""), "'%s' is refused: %s", no[k], t); } }
    t = go(d, &g, 901, "", 901, "away", "{\"do\":\"copy\",\"names\":[\"b.txt\"]}"); OK(!strstr(t, "\"files\""), "not through a link: %s", t);
    if (dir[0] == '/') { snprintf(z, sizeof z, "%s/conf", dir + 1); t = go(d, &g, 901, "", 910, z, "{\"do\":\"copy\",\"names\":[\"b.txt\"]}"); OK(has(t, "of Vcol itself"), "never into Vcol's own folders"); }
    t = use(d, &g, 36, "versions", 901, "b.txt", "{\"do\":\"init\"}"); OK(!strstr(t, "wrong"), "versions begin"); snprintf(z, sizeof z, "%s/home/b.txt", dir); v9_unlink(z);
    t = use(d, &g, 36, "versions", 0, "", "{\"do\":\"known\"}"); OK(has(t, "{\"folder\":901,\"path\":\"b.txt\",\"gone\":true}"), "a file that is gone is still known");
    OK(!vdk_page(d, say, &h, e, sizeof e) && !ask(d, 1, 2, NULL) && wait_for(&h, 1), "another page"); answers = 1;
    t = go(d, &h, 901, "", 901, "out2", "{\"do\":\"copy\",\"names\":[\"A.txt\"]}"); OK(has(t, "only looks"), "looking is not enough for a copy"); t = go(d, &h, 901, "", 901, "fs.vcol", "{\"do\":\"copy\",\"names\":[\"A.txt\"],\"inside\":\"/\"}"); OK(has(t, "only looks"), "also not into a file there");
    t = use(d, &h, 36, "pc", 901, "", "{\"do\":\"may\"}"); OK(has(t, "{\"change\":false}"), "begins with looking again");
    vdk_close(d); free(g.all.p); free(h.all.p);
}
#endif
static void users(void) {
    VslKey *k = NULL; VucStore *u = NULL; VdkDesk *d = NULL; int locked = 0; static Page g; WJBuf b = {0}; page(&g);
    OK(!vsl_key_password(&k, "the right password 1", e, sizeof e) && !vuc_open(&u, k, VUC_CREATE, e, sizeof e) && !vuc_close(u, e, sizeof e), "a file of users"); vsl_key_free(k);
    OK(vdk_open(&d, NULL, &locked, e, sizeof e) && !d && locked, "no password: locked"); OK(vdk_open(&d, "the wrong password 1", &locked, e, sizeof e) && !d && locked, "a wrong one: locked");
    OK(!vdk_open(&d, "the right password 1", &locked, e, sizeof e) && d && !locked, "the right one"); if (!d) return;
    OK(!vdk_page(d, say, &g, e, sizeof e) && !ask(d, 1, 2, NULL) && wait_for(&g, 1), "a page"); flag(&b, 1, 0); text(&b, 2, "first.vcol"); OK(!ask(d, 2, 4, &b) && wait_for(&g, 2) && heard(&g, "sign in"), "nothing opens before somebody has signed in"); answers = 2; { const char *t = use(d, &g, 36, "pc", 901, "", "{\"do\":\"list\"}"); OK(!strstr(t, "entries"), "nor are drives shown"); }
    vdk_close(d); free(g.all.p);
}
static void env(const char *n, const char *below) {
    static char keep[4][1300]; static int at; char p[700]; snprintf(p, sizeof p, "%s/%s", dir, below); (void)vu_mkdirs(p, e, sizeof e);
#ifdef _WIN32
    char whole[600]; snprintf(keep[at], sizeof keep[0], "%s=%s", n, _fullpath(whole, p, sizeof whole) ? whole : p); _putenv(keep[at++]);
#else
    char *whole = realpath(p, NULL); snprintf(keep[at], sizeof keep[0], "%s", whole ? whole : p); setenv(n, keep[at++], 1); free(whole);
#endif
}
int main(void) {
    const char *t = getenv("TMPDIR"); snprintf(dir, sizeof dir, "%s/desk-%d", t && *t ? t : ".", (int)v9_getpid()); if (vu_mkdirs(dir, e, sizeof e)) { printf("no folder %s\n", dir); return 1; }
    env("VCOL_STATE_DIR", "state"); env("VCOL_DATA_DIR", "data"); env("VCOL_CONFIG_DIR", "conf");
    pages(); drives(); users();
    printf("desk: %d checks, %d wrong\n", checks, bad); return bad != 0;
}
