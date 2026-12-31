/* desk.c: the service of the app inside a program (utils/app/desk.h), without the desktop program: pages, folders, the order of the answers, the file of users, the end */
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
static void users(void) {
    VslKey *k = NULL; VucStore *u = NULL; VdkDesk *d = NULL; int locked = 0; static Page g; WJBuf b = {0}; page(&g);
    OK(!vsl_key_password(&k, "the right password 1", e, sizeof e) && !vuc_open(&u, k, VUC_CREATE, e, sizeof e) && !vuc_close(u, e, sizeof e), "a file of users"); vsl_key_free(k);
    OK(vdk_open(&d, NULL, &locked, e, sizeof e) && !d && locked, "no password: locked"); OK(vdk_open(&d, "the wrong password 1", &locked, e, sizeof e) && !d && locked, "a wrong one: locked");
    OK(!vdk_open(&d, "the right password 1", &locked, e, sizeof e) && d && !locked, "the right one"); if (!d) return;
    OK(!vdk_page(d, say, &g, e, sizeof e) && !ask(d, 1, 2, NULL) && wait_for(&g, 1), "a page"); flag(&b, 1, 0); text(&b, 2, "first.vcol"); OK(!ask(d, 2, 4, &b) && wait_for(&g, 2) && heard(&g, "sign in"), "nothing opens before somebody has signed in");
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
    pages(); users();
    printf("desk: %d checks, %d wrong\n", checks, bad); return bad != 0;
}
