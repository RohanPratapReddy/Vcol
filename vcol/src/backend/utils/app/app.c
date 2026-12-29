/* app.c: the local service of the database app, see app.h */
#include "app.h"
#ifdef VCOL_UTILS_INSIDE
#include "page.h"
typedef struct { const char *path, *type; const uint8_t *p; uint32_t n; int gz; } WapPage;
#if defined(__has_include)
#if __has_include("pages.h")
#include "pages.h"                                                    /* written by `npm run build` in vcol/src/frontend/schema-viewer: static const WapPage wap_pages[], NPAGES */
#define WAP_REAL 1
#endif
#endif
#ifndef WAP_REAL
#define WAP_REAL 0
#define WAP_NPAGES 3
#define WAP_IN(path, type, s) {path, type, (const uint8_t *)s, sizeof s - 1, 0}
static const WapPage wap_pages[WAP_NPAGES] = {WAP_IN("/", "text/html; charset=utf-8", wap_html), WAP_IN("/app.js", "text/javascript; charset=utf-8", wap_js), WAP_IN("/app.css", "text/css; charset=utf-8", wap_css)};
#endif
#ifdef __GLIBC__
#include <malloc.h>
#endif
#define WAP_CONNS 32
#define WAP_FILES 64                                                  /* open files of one page */
#define WAP_LANES 3                                                   /* reading, changing, long work (work.c); WapLane.change is this number */
#define WAP_JOBS 1024                                                 /* questions that wait, of one file */
#define WAP_KEPT 4                                                    /* results of one file that are kept for more pages of them; the oldest goes */
#define WAP_ASK (64u << 20)                                           /* bytes of a question */
#define WAP_LOOK_MS 500
#define WAP_REST_MS 2000                                              /* after so long without a question memory that nobody uses goes back to the system */

typedef struct WapJob { struct WapJob *next; uint64_t id; int kind, off; uint8_t *p; uint64_t n; } WapJob;      /* kind: field in Ask; p: its bytes; off: nobody wants it any more */
typedef struct { uint64_t id; VdbResult *r; } WapKept;
struct WapFile;
#define WAP_TAKES 8                                                   /* files that come in at the same time, of one open file */
typedef struct { uint64_t no, size, got, errors; char *dir, *path, *as; FILE *f; VuBatch b; } WapTake;      /* f: it is not whole yet; as: how b was read from it, NULL: b is empty */
typedef struct {
    struct WapFile *f; int change, on, quit; pthread_t t; pthread_cond_t some;
    WapJob *first, *last; uint32_t njob; uint64_t now; volatile int stop;      /* now: the question that is being answered; stop: end it */
    Vdb *d; WapKept kept[WAP_KEPT]; uint32_t nkept; uint64_t version; VdbMark *mark; uint32_t nmark; uint64_t notes; int seen, used; uint64_t used_at;
} WapLane;
typedef struct WapFile { struct WapConn *c; uint32_t no, folder; char *path; pthread_mutex_t mu; WapLane lane[WAP_LANES]; int look; WapTake take[WAP_TAKES]; uint64_t taken; } WapFile;
typedef struct { char *root, *name; } WapFolder;
typedef struct Wap {
    const WapServe *o; pthread_mutex_t mu; pthread_cond_t gone; uint32_t n, pages; uint64_t alone; VsoFd fd[WAP_CONNS]; char on[WAP_CONNS]; int closing;      /* alone: since when nobody is there */
    char code[33], secret[65], host[32], origin[48]; uint64_t code_until; WapFolder *folder; uint32_t nfolder;
} Wap;
typedef struct WapConn { Wap *a; VsoFd fd; uint32_t slot; Wsk w; WapFile *file[WAP_FILES]; uint32_t last; } WapConn;

/* ---- answers. o: WSK_ROOM free bytes, then one Say */
static void wap_new(WJBuf *o, uint64_t id) { static const uint8_t z[WSK_ROOM]; o->n = 0; wjb_put(o, z, sizeof z); if (id) pb_num(o, 1, id); }
static int wap_out(WapConn *c, WJBuf *o, int end) { if (end) pb_num(o, 2, 1); return wsk_send(&c->w, 2, o->p, o->n - WSK_ROOM); }
static int wap_fail_for(WapConn *c, WJBuf *o, uint64_t id, int64_t rc, char *text, const WJBuf *rows) {
    for (uint32_t k = 0; k < c->a->nfolder; k++) vso_hide(text, c->a->folder[k].root);
    wap_new(o, id); const uint64_t at = pb_open(o, 9); pb_int(o, 1, rc); if (vk()->utf8((const uint8_t *)text, strlen(text))) pb_str(o, 2, text); if (rows && rows->n) pb_raw(o, 3, rows->p, rows->n); pb_shut(o, at);
    return wap_out(c, o, 1);
}
static int wap_fail(WapConn *c, WJBuf *o, uint64_t id, int64_t rc, char *text) { return wap_fail_for(c, o, id, rc, text, NULL); }
static int wap_done(WapConn *c, WJBuf *o, uint64_t id, int64_t value, const WJBuf *json) { wap_new(o, id); const uint64_t at = pb_open(o, 10); if (value) pb_int(o, 1, value); if (json && json->n) pb_raw(o, 2, json->p, json->n); pb_shut(o, at); return wap_out(c, o, 1); }
/* rows from .. of a result, count at most. end: nothing follows in this answer */
static int wap_rows(WapLane *l, WJBuf *o, uint64_t id, VdbResult *r, uint64_t from, uint64_t count, int end) {
    const uint64_t rows = vdb_result_rows(r); if (from > rows) from = rows;
    if (count > rows - from) count = rows - from;
    do {
        wap_new(o, id);
        const int64_t n = pb_batch(o, 7, r, from, count);
        if (n < 0) { char e[] = "out of memory"; return wap_fail(l->f->c, o, id, VU_E_LIMIT, e), -1; }
        from += (uint64_t)n; count -= (uint64_t)n;
        if (wap_out(l->f->c, o, end && !count)) return -1;
    } while (count && !__atomic_load_n(&l->stop, __ATOMIC_RELAXED));
    if (count) { char e[] = "stopped"; wap_fail(l->f->c, o, id, VU_E_OTHER, e); return -1; }
    return 0;
}

/* ---- one thread of a file */
static char *wap_text(const PbIn *r) { return r->w == 2 && !memchr(r->s, 0, (size_t)r->v) && vk()->utf8(r->s, r->v) ? vu_dup((const char *)r->s, (size_t)r->v) : NULL; }
static int wap_open(WapLane *l, char *err, size_t errlen) {
    if (l->d) return VU_OK;
    VdbOpt o; memset(&o, 0, sizeof o); o.read_only = !l->change;
    const int rc = vdb_open(l->f->path, &o, &l->d, err, errlen);
    if (!rc) { l->d->no_files = l->d->page = 1; vdb_limits(l->d, 0, &l->stop); }
    return rc;
}
static void wap_keep(WapLane *l, uint64_t id, VdbResult *r) {
    if (l->nkept == WAP_KEPT) { vdb_result_free(l->kept[0].r); memmove(l->kept, l->kept + 1, (WAP_KEPT - 1) * sizeof *l->kept); l->nkept--; }
    l->kept[l->nkept++] = (WapKept){id, r};
}
static void wap_query(WapLane *l, const WapJob *j, WJBuf *o) {
    PbIn r = pb_in(j->p, j->n); char *sql = NULL, *db = NULL, err[600] = ""; uint64_t first = 0; int keep = 0, bad = 0, rc = VU_OK; VdbCell *p = NULL; uint32_t np = 0, room = 0; int ran = 0;
    while (pb_next(&r)) {
        if (r.f == 2) { free(sql); bad |= !(sql = wap_text(&r)); } else if (r.f == 7) { free(db); bad |= !(db = wap_text(&r)); }
        else if (r.f == 5) first = r.v; else if (r.f == 6) keep = r.v != 0;
        else if (r.f == 3) { if (np == room) p = (VdbCell *)conv_xrealloc(p, (size_t)(room = room ? 2 * room : 8) * sizeof *p); bad |= r.w != 2 || pb_cell(r.s, r.v, &p[np]); np++; }
    }
    if (bad || r.bad || !sql) rc = vu_fail(err, sizeof err, VU_E_ARG, "a broken question");
    if (!rc) rc = wap_open(l, err, sizeof err);
    if (!rc && db) rc = vdb_use(l->d, db, err, sizeof err);
    const char *at = sql; if (!first) first = l->change ? UINT64_MAX : 200;
    while (!rc) {
        VdbResult *s = NULL; const char *rest = NULL; ran = 1;
        if ((rc = vdb_exec(l->d, at, p, np, &rest, &s, err, sizeof err))) { vdb_result_free(s); break; }
        at = rest; while (at && isspace((unsigned char)*at)) at++;
        const int more = at && *at;
        if (vdb_result_cols(s)) {
            wap_new(o, j->id); pb_head(o, 6, s);
            if (wap_out(l->f->c, o, 0) || (vdb_result_rows(s) && wap_rows(l, o, j->id, s, 0, first, 0))) { vdb_result_free(s); break; }
        }
        wap_new(o, j->id); pb_tail(o, 8, s);
        const int gone = wap_out(l->f->c, o, !more);                  /* the thread that asks for a page of it comes back here first: it is kept by then */
        if (keep && !more && !gone && vdb_result_cols(s)) wap_keep(l, j->id, s); else vdb_result_free(s);
        if (gone || !more) break;
    }
    if (rc) { WJBuf f = {NULL, 0, 0}; if (ran && !vdb_faults(l->d, &f)) f.n = 0; wap_fail_for(l->f->c, o, j->id, rc, err, &f); free(f.p); }
    free(sql); free(db); free(p);
}
static void wap_page(WapLane *l, const WapJob *j, WJBuf *o) {
    PbIn r = pb_in(j->p, j->n); uint64_t of = 0, from = 0, count = 0; uint32_t k = 0;
    while (pb_next(&r)) if (r.w == 0) { if (r.f == 2) of = r.v; else if (r.f == 3) from = r.v; else if (r.f == 4) count = r.v; }
    while (k < l->nkept && l->kept[k].id != of) k++;
    if (r.bad || k == l->nkept) { char e[] = "this result is not kept any more: ask again"; wap_fail(l->f->c, o, j->id, VU_E_NOTFOUND, e); return; }
    if (j->kind == 8) { vdb_result_free(l->kept[k].r); memmove(l->kept + k, l->kept + k + 1, (l->nkept - k - 1) * sizeof *l->kept); l->nkept--; wap_done(l->f->c, o, j->id, 0, NULL); return; }
    const WapKept it = l->kept[k];
    memmove(l->kept + k, l->kept + k + 1, (l->nkept - k - 1) * sizeof *l->kept); l->kept[l->nkept - 1] = it;      /* used last: it goes last */
    (void)wap_rows(l, o, j->id, it.r, from, count, 1);
}
static void wap_do(WapLane *l, const WapJob *j, WJBuf *o) {
    PbIn r = pb_in(j->p, j->n); char *a = NULL, *b = NULL, err[600] = ""; uint64_t what = 0; int bad = 0; WJBuf json = {NULL, 0, 0}; int64_t rc;
    while (pb_next(&r)) { if (r.f == 2) what = r.v; else if (r.f == 3) { free(a); bad |= !(a = wap_text(&r)); } else if (r.f == 4) { free(b); bad |= !(b = wap_text(&r)); } }
    if (bad || r.bad || !what || what > 1000) rc = vu_fail(err, sizeof err, VU_E_ARG, "a broken question");
    else if ((what == VDB_DO_VACUUM && a) || what == VDB_DO_TO_PLAIN) rc = vu_fail(err, sizeof err, VU_E_PERM, "this would write another file, which pages cannot name here");
    else if (!(rc = wap_open(l, err, sizeof err))) rc = vdb_do(l->d, (int)what, a, b, &json, err, sizeof err);
    if (!j->id) {}                                                    /* a login, which the page has asked of another thread */
    else if (rc < 0) wap_fail(l->f->c, o, j->id, rc, err); else wap_done(l->f->c, o, j->id, rc, &json);
    if (b) OPENSSL_cleanse(b, strlen(b));
    free(a); free(b); free(json.p);
}
#include "work.c"
static const VdbMark *wap_mark(const VdbMark *m, uint32_t n, uint32_t at, const VdbMark *of) {      /* mostly it is at the same place */
    for (uint32_t k = 0; k < n; k++) { const VdbMark *x = &m[(at + k) % n]; if (!strcmp(x->table, of->table) && !strcmp(x->database, of->database)) return x; }
    return NULL;
}
static void wap_table(WJBuf *o, const VdbMark *m) { const uint64_t at = pb_open(o, 2); pb_str(o, 1, m->database); pb_str(o, 2, m->table); pb_shut(o, at); }
static uint64_t wap_beside(const WapLane *l) {                        /* views and comments stand in a file of their own, and that has no number for its state */
    char *p = vu_join(l->f->path, ".db"); V9Stat st; const uint64_t v = v9_stat(p, &st) ? 0 : (uint64_t)vu_mtime_ns(&st) * 31 + (uint64_t)st.st_size; free(p); return v;
}
static void wap_changed(WapLane *l, WJBuf *o) {                       /* has somebody committed since the last look? */
    char e[300]; VdbMark *m; uint32_t n; uint64_t notes;
    if (wap_open(l, e, sizeof e)) return;
    const uint64_t v = vdb_data_version(l->d) * 31 + wap_beside(l);
    if (l->seen && v == l->version) return;
    const int known = !vdb_marks(l->d, &m, &n, &notes, e, sizeof e);
    if (l->seen) {
        wap_new(o, 0); const uint64_t at = pb_open(o, 11); pb_num(o, 1, l->f->no); int any = 0;
        if (known && l->mark) {
            for (uint32_t k = 0; k < n; k++) { const VdbMark *x = wap_mark(l->mark, l->nmark, k, &m[k]); if (!x || x->state != m[k].state || memcmp(x->id, m[k].id, 16)) { wap_table(o, &m[k]); any = 1; } }
            for (uint32_t k = 0; k < l->nmark; k++) if (!wap_mark(m, n, k, &l->mark[k])) { wap_table(o, &l->mark[k]); any = 1; }      /* gone, or it has another name now */
        }
        if (!any || !known || notes != l->notes) pb_num(o, 3, 1);
        pb_shut(o, at); (void)wap_out(l->f->c, o, 1);
    }
    vdb_marks_free(l->mark, l->nmark); l->mark = known ? m : NULL; l->nmark = known ? n : 0; l->notes = notes;
    l->version = v; l->seen = 1;
}
static void wap_wait(WapLane *l, uint32_t ms) {                       /* with the lock */
    if (!ms) { pthread_cond_wait(&l->some, &l->f->mu); return; }
    struct timespec t; clock_gettime(CLOCK_REALTIME, &t); t.tv_nsec += (long)ms * 1000000; t.tv_sec += t.tv_nsec / 1000000000; t.tv_nsec %= 1000000000;
    pthread_cond_timedwait(&l->some, &l->f->mu, &t);
}
static void wap_rest(void) {
#ifdef __GLIBC__
    malloc_trim(0);
#endif
}
static void *wap_lane(void *own) {
    WapLane *l = (WapLane *)own; WapFile *f = l->f; WJBuf o = {NULL, 0, 0}; uint64_t looked = 0; char e[300];
    pthread_mutex_lock(&f->mu);
    for (;;) {
        WapJob *j = l->first;
        if (!j) {
            if (l->quit) break;
            const int look = !l->change && f->look; const uint64_t now = sys_mono_ms();
            if (l->used && now - l->used_at >= WAP_REST_MS) { l->used = 0; pthread_mutex_unlock(&f->mu); wap_rest(); pthread_mutex_lock(&f->mu); continue; }
            if (!look) { l->seen = 0; wap_wait(l, l->used ? (uint32_t)(WAP_REST_MS - (now - l->used_at)) : 0); continue; }
            if (l->seen && now - looked < WAP_LOOK_MS) { wap_wait(l, (uint32_t)(WAP_LOOK_MS - (now - looked))); continue; }
            looked = now;
            pthread_mutex_unlock(&f->mu); wap_changed(l, &o); pthread_mutex_lock(&f->mu);
            continue;
        }
        if (!(l->first = j->next)) l->last = NULL;
        l->njob--; l->now = j->id;
        if (!l->quit || l->change == 1) __atomic_store_n(&l->stop, 0, __ATOMIC_RELEASE);
        const int off = j->off || (l->quit && l->change != 1);            /* what was to be changed is changed, also when the page has gone */
        pthread_mutex_unlock(&f->mu);
        if (off && !j->id) {}
        else if (off) { snprintf(e, sizeof e, "stopped"); wap_fail(f->c, &o, j->id, VU_E_OTHER, e); }
        else if (j->kind == 6) wap_query(l, j, &o);
        else if (j->kind == 10) wap_do(l, j, &o);
        else if (j->kind == 22) wap_work(l, j, &o);
        else wap_page(l, j, &o);
        if (o.cap > 1u << 20) { free(o.p); memset(&o, 0, sizeof o); }
        OPENSSL_cleanse(j->p, (size_t)j->n); free(j->p); free(j);                   /* a password may stand in it */
        pthread_mutex_lock(&f->mu);
        l->now = 0; l->used = 1; l->used_at = sys_mono_ms();
    }
    pthread_mutex_unlock(&f->mu);
    for (uint32_t k = 0; k < l->nkept; k++) vdb_result_free(l->kept[k].r);
    vdb_marks_free(l->mark, l->nmark); l->mark = NULL; l->nmark = 0;
    if (l->d) { vdb_limits(l->d, 0, NULL); vdb_close(l->d, e, sizeof e); }
    free(o.p);
    return NULL;
}
static void wap_file_end(WapFile *f) {                                /* waits until everything of it has ended */
    pthread_mutex_lock(&f->mu);
    for (int k = 0; k < WAP_LANES; k++) { f->lane[k].quit = 1; if (k != 1) __atomic_store_n(&f->lane[k].stop, 1, __ATOMIC_RELEASE); pthread_cond_signal(&f->lane[k].some); }
    pthread_mutex_unlock(&f->mu);
    for (int k = 0; k < WAP_LANES; k++) {
        if (f->lane[k].on) pthread_join(f->lane[k].t, NULL);
        else if (f->lane[k].d) { vdb_limits(f->lane[k].d, 0, NULL); vdb_close(f->lane[k].d, NULL, 0); }      /* nobody ever asked: its thread never began */
        pthread_cond_destroy(&f->lane[k].some);
    }
    for (uint32_t k = 0; k < WAP_TAKES; k++) if (f->take[k].no) wap_take_free(&f->take[k]);
    pthread_mutex_destroy(&f->mu); free(f->path); free(f);
}

/* ---- questions */
static WapFile *wap_of(WapConn *c, uint64_t no) { for (uint32_t k = 0; k < WAP_FILES && no; k++) if (c->file[k] && c->file[k]->no == no) return c->file[k]; return NULL; }
static int wap_give(WapFile *f, int change, uint64_t id, int kind, const uint8_t *p, uint64_t n, char *err, size_t errlen) {
    WapLane *l = &f->lane[change]; int rc = VU_OK;
    WapJob *j = (WapJob *)edit_xcalloc(sizeof *j); j->id = id; j->kind = kind; j->n = n; j->p = (uint8_t *)edit_xmalloc((size_t)n + 1); if (n) memcpy(j->p, p, (size_t)n);
    pthread_mutex_lock(&f->mu);
    if (l->njob >= WAP_JOBS) rc = vu_fail(err, errlen, VU_E_LIMIT, "too many questions wait already");
    else if (!l->on && pthread_create(&l->t, NULL, wap_lane, l)) rc = vu_fail(err, errlen, VU_E_FULL, "no more threads");
    else { l->on = 1; if (l->last) l->last->next = j; else l->first = j; l->last = j; l->njob++; pthread_cond_signal(&l->some); }
    pthread_mutex_unlock(&f->mu);
    if (rc) { free(j->p); free(j); }
    return rc;
}
static void wap_cancel(WapConn *c, uint64_t id) {
    for (uint32_t k = 0; k < WAP_FILES && id; k++) {
        WapFile *f = c->file[k]; if (!f) continue;
        pthread_mutex_lock(&f->mu);
        for (int z = 0; z < WAP_LANES; z++) { if (f->lane[z].now == id) __atomic_store_n(&f->lane[z].stop, 1, __ATOMIC_RELEASE); for (WapJob *j = f->lane[z].first; j; j = j->next) if (j->id == id) j->off = 1; }
        pthread_mutex_unlock(&f->mu);
    }
}
static int wap_place(const WapConn *c, PbIn r, int folder, uint32_t *no, char **out, char **rel, char *err, size_t errlen) {
    uint64_t at = 0; int bad = 0; *rel = NULL; *out = NULL;
    while (pb_next(&r)) { if (r.f == 1) at = r.v; else if (r.f == 2) { free(*rel); bad |= !(*rel = wap_text(&r)); } }
    if (!*rel) *rel = vu_dup("", 0);
    if (bad || r.bad || at >= c->a->nfolder) return vu_fail(err, errlen, VU_E_ARG, "a broken question");
    *no = (uint32_t)at;
    return vso_path(c->a->folder[at].root, *rel, strlen(*rel), folder, out, err, errlen);
}
static int wap_list(WapConn *c, WJBuf *o, uint64_t id, PbIn r, char *err, size_t errlen) {
    char *dir, *rel, **name = NULL; uint32_t no;
    int rc = wap_place(c, r, 1, &no, &dir, &rel, err, errlen); int64_t n = 0;
    if (!rc && (n = sys_names(dir, &name)) < 0) rc = VU_SYS(dir);
    if (!rc) {
        wap_new(o, id); const uint64_t all = pb_open(o, 4);
        for (int64_t k = 0; k < n; k++) {
            char *in = vu_join(dir, "/"), *p = vu_join(in, name[k]); const size_t m = strlen(name[k]); V9Stat st;
            if (vso_part_ok(name[k], m) && !strstr(name[k], ".take-") && vk()->utf8((const uint8_t *)name[k], m) && !sys_is_link(p) && !v9_stat(p, &st) && (V9_ISDIR(st.st_mode) || (V9_ISREG(st.st_mode) && ((m > 5 && !strcmp(name[k] + m - 5, ".vcol")) || (m > 6 && !strcmp(name[k] + m - 6, ".vcolx")))))) {
                const uint64_t at = pb_open(o, 1);
                char *as = *rel ? vu_join(rel, "/") : vu_dup("", 0), *whole = vu_join(as, name[k]);
                pb_str(o, 1, whole); if (V9_ISDIR(st.st_mode)) pb_num(o, 2, 1); else { pb_num(o, 3, (uint64_t)st.st_size); pb_int(o, 4, (int64_t)st.st_mtime * 1000); }
                pb_shut(o, at); free(as); free(whole);
            }
            free(in); free(p);
        }
        pb_shut(o, all); (void)wap_out(c, o, 1);
    }
    for (int64_t k = 0; k < n; k++) free(name[k]);
    free(name); free(dir); free(rel); return rc;
}
static int wap_begin(WapConn *c, WJBuf *o, uint64_t id, PbIn r, char *err, size_t errlen) {
    char *path, *rel; uint32_t no, k = 0; int create = 0; Vdb *d = NULL;
    int rc = wap_place(c, r, 0, &no, &path, &rel, err, errlen);
    while (pb_next(&r)) if (r.f == 3) create = r.v != 0;
    while (k < WAP_FILES && c->file[k]) k++;
    if (!rc && k == WAP_FILES) rc = vu_fail(err, errlen, VU_E_LIMIT, "too many files are open");
    if (!rc) {
        VdbOpt opt; memset(&opt, 0, sizeof opt); opt.create = create; opt.read_only = !create;
        if (create && vu_exists(path) > 0) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", rel);
        else if (!(rc = vdb_open(path, &opt, &d, err, errlen))) {
            WapFile *f = (WapFile *)edit_xcalloc(sizeof *f);
            f->c = c; f->no = ++c->last; f->folder = no; f->path = path; path = NULL; pthread_mutex_init(&f->mu, NULL);
            for (int z = 0; z < WAP_LANES; z++) { f->lane[z].f = f; f->lane[z].change = z; pthread_cond_init(&f->lane[z].some, NULL); }
            if (!create) { f->lane[0].d = d; d->no_files = d->page = 1; vdb_limits(d, 0, &f->lane[0].stop); d = NULL; }      /* the reading thread goes on with this handle */
            c->file[k] = f;
            wap_new(o, id); const uint64_t at = pb_open(o, 5); pb_num(o, 1, f->no); pb_shut(o, at); (void)wap_out(c, o, 1);
        }
        if (d) vdb_close(d, NULL, 0);
    }
    free(path); free(rel); return rc;
}
static int wap_same(const char *a, const uint8_t *b, uint64_t n) { const size_t m = strlen(a); int x = m != n || !m; for (size_t k = 0; k < m && k < n; k++) x |= a[k] ^ b[k]; return !x; }      /* as long as it takes for a wrong one */
static int wap_hello(WapConn *c, WJBuf *o, uint64_t id, PbIn r) {
    Wap *a = c->a; int ok = 0;
    while (pb_next(&r)) {
        if (r.w != 2) continue;
        pthread_mutex_lock(&a->mu);
        if (r.f == 1 && sys_mono_ms() < a->code_until && wap_same(a->code, r.s, r.v)) { ok = 1; a->code_until = 0; }
        if (r.f == 2 && wap_same(a->secret, r.s, r.v)) ok = 1;
        pthread_mutex_unlock(&a->mu);
    }
    if (!ok || r.bad) { char e[] = "this code does not count, or not any more: start vcol app again"; wap_fail(c, o, id, VU_E_PERM, e); return 0; }
    wap_new(o, id); const uint64_t at = pb_open(o, 3);
    pb_str(o, 1, a->secret); pb_str(o, 2, w5_version()); for (uint32_t k = 0; k < a->nfolder; k++) pb_str(o, 3, a->folder[k].name);
    pb_shut(o, at);
    return !wap_out(c, o, 1);
}
/* 0: go on */
static int wap_ask(WapConn *c, const WJBuf *q, WJBuf *o, int *known) {
    PbIn r = pb_in(q->p, q->n); uint64_t id = 0; uint32_t kind = 0; const uint8_t *p = NULL; uint64_t n = 0; char err[600] = ""; int rc = VU_OK;
    while (pb_next(&r)) { if (r.f == 1 && r.w == 0) id = r.v; else if (r.w == 2 && r.f > 1) { kind = r.f; p = r.s; n = r.v; } }
    if (r.bad || !id || (!*known && kind != 2)) { wsk_close(&c->w, 1008); return -1; }
    if (!*known) { *known = wap_hello(c, o, id, pb_in(p, n)); if (!*known) wsk_close(&c->w, 1008); return *known ? 0 : -1; }
    PbIn in = pb_in(p, n); uint64_t no = 0, change = 0, one = 0;
    if (kind != 3 && kind != 4) { while (pb_next(&in)) { if (in.f == 1) no = in.v; if (in.f == 2) one = in.v; if ((kind == 6 && in.f == 4) || (kind == 10 && in.f == 5)) change = in.v; } if (in.bad) rc = vu_fail(err, sizeof err, VU_E_ARG, "a broken question"); }
    WapFile *f = kind == 9 ? NULL : wap_of(c, no);
    if (rc) {}
    else if (kind == 3) rc = wap_list(c, o, id, pb_in(p, n), err, sizeof err);
    else if (kind == 4) rc = wap_begin(c, o, id, pb_in(p, n), err, sizeof err);
    else if (kind == 9) { wap_cancel(c, no); return wap_done(c, o, id, 0, NULL); }
    else if (kind < 5 || (kind > 11 && (kind < 20 || kind > 22))) rc = vu_fail(err, sizeof err, VU_E_UNSUPPORTED, "this service does not know such a question");
    else if (!f) rc = vu_fail(err, sizeof err, VU_E_NOTFOUND, "this file is not open");
    else if (kind == 5) { for (uint32_t k = 0; k < WAP_FILES; k++) if (c->file[k] == f) c->file[k] = NULL; wap_file_end(f); return wap_done(c, o, id, 0, NULL); }
    else if (kind == 11) {
        WapLane *l = &f->lane[0];
        pthread_mutex_lock(&f->mu);
        f->look = one != 0;
        if (!l->on && one) { if (pthread_create(&l->t, NULL, wap_lane, l)) rc = vu_fail(err, sizeof err, VU_E_FULL, "no more threads"); else l->on = 1; }
        pthread_cond_signal(&l->some);
        pthread_mutex_unlock(&f->mu);
        if (!rc) return wap_done(c, o, id, 0, NULL);
    } else if (kind == 20) { const int64_t k = wap_take(f, pb_in(p, n), err, sizeof err); if (k >= 0) return wap_done(c, o, id, k, NULL); rc = (int)k; }
    else if (kind == 21) { if (!(rc = wap_part(f, pb_in(p, n), err, sizeof err))) return wap_done(c, o, id, 0, NULL); }
    else if (kind == 22) rc = wap_give(f, 2, id, 22, p, n, err, sizeof err);
    else if (kind == 10 && change && one == VDB_DO_LOGIN && (rc = wap_give(f, 2, 0, 10, p, n, err, sizeof err))) {}      /* the long work has the same rights */
    else rc = wap_give(f, change != 0, id, (int)kind, p, n, err, sizeof err);
    return rc ? wap_fail(c, o, id, rc, err) : 0;
}

/* ---- pages */
int wap_real(void) { return WAP_REAL; }
static void wap_http(VsoFd fd, const Wap *a, int code, const char *type, const void *body, size_t n, int gz) {
    char h[1000];
    const int m = snprintf(h, sizeof h, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\n%sContent-Length: %llu\r\nConnection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\n"
        "Referrer-Policy: no-referrer\r\nCross-Origin-Resource-Policy: same-origin\r\nCross-Origin-Opener-Policy: same-origin\r\n"
        "Content-Security-Policy: default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self'; font-src 'self'; connect-src ws://%s; base-uri 'none'; form-action 'none'; frame-ancestors 'none'\r\n\r\n",
        code, code == 200 ? "OK" : code == 403 ? "Forbidden" : code == 404 ? "Not Found" : "Bad Request", type, gz ? "Content-Encoding: gzip\r\n" : "", (unsigned long long)n, a->host);
    if (!vso_tcp_write(fd, h, (size_t)m, 5000)) (void)vso_tcp_write(fd, body, n, 5000);
}
static void wap_no(VsoFd fd, const Wap *a, int code, const char *why) { wap_http(fd, a, code, "text/plain; charset=utf-8", why, strlen(why), 0); }
static void wap_talk(WapConn *c) {
    Wap *a = c->a; WskAsk q; int known = 0;
    if (wsk_hear_head(c->fd, &q, sys_mono_ms() + 10000)) { wap_no(c->fd, a, 400, "no request\n"); return; }
    if (strcmp(q.host, a->host)) { wap_no(c->fd, a, 403, "not under this name\n"); return; }
    if (strcmp(q.method, "GET")) { wap_no(c->fd, a, 400, "only GET\n"); return; }
    if (strcmp(q.path, "/ws")) {
        for (size_t k = 0; k < WAP_NPAGES; k++) if (!strcmp(q.path, wap_pages[k].path)) { const WapPage *p = &wap_pages[k]; wap_http(c->fd, a, 200, p->type, p->p, p->n, p->gz); return; }
        wap_no(c->fd, a, 404, "nothing here\n");
        return;
    }
    if (strcmp(q.origin, a->origin)) { wap_no(c->fd, a, 403, "not from this page\n"); return; }
    if (wsk_begin(&c->w, c->fd, &q, "vcol-app-1")) { wap_no(c->fd, a, 400, "no WebSocket\n"); return; }
    WJBuf in = {NULL, 0, 0}, o = {NULL, 0, 0}; const uint64_t late = sys_mono_ms() + 10000;
    while (!__atomic_load_n(&a->closing, __ATOMIC_RELAXED)) {
        const int64_t k = wsk_message(&c->w, &in, known ? WAP_ASK : 4096, known ? sys_mono_ms() + 30000 : late);
        if (k == VSO_AGAIN && known) { if (sys_mono_ms() - c->w.heard > 90000 || wsk_ping(&c->w)) break; continue; }      /* a browser answers a ping by itself */
        if (k <= 0) break;
        const int was = known;
        if (wap_ask(c, &in, &o, &known)) break;
        if (!was && known) { pthread_mutex_lock(&a->mu); a->pages++; pthread_mutex_unlock(&a->mu); }
        if (in.p) OPENSSL_cleanse(in.p, (size_t)in.n);
        in.n = 0;
        if (in.cap > 1u << 20) { free(in.p); memset(&in, 0, sizeof in); }
    }
    pthread_mutex_lock(&c->w.w); c->w.gone = 1; pthread_mutex_unlock(&c->w.w);      /* nobody writes there any more */
    for (uint32_t k = 0; k < WAP_FILES; k++) if (c->file[k]) wap_file_end(c->file[k]);
    if (known) { pthread_mutex_lock(&a->mu); if (!--a->pages) a->alone = sys_mono_ms(); pthread_mutex_unlock(&a->mu); }
    wsk_end(&c->w); free(in.p); free(o.p);
}
static void *wap_thread(void *own) {
    WapConn *c = (WapConn *)own; Wap *a = c->a;
    wap_talk(c);
    pthread_mutex_lock(&a->mu);
    a->on[c->slot] = 0; vso_fd_stop(c->fd); vso_fd_close(c->fd); a->n--;
    pthread_cond_signal(&a->gone);
    pthread_mutex_unlock(&a->mu);
    free(c);
    return NULL;
}
static void wap_hex(char *to, size_t n) { uint8_t r[32]; if (v9_random_bytes(r, n)) memset(r, 0, sizeof r), *to = 0; else for (size_t k = 0; k < n; k++) sprintf(to + 2 * k, "%02x", r[k]); }
int wap_serve(const WapServe *o, char *err, size_t errlen) {
    VU_ERR; Wap a; VsoFd l[VSO_LISTENS]; uint32_t nl = 0; int rc = VU_OK; char at[128];
    if (!o || !o->nfolder || !o->stop || !o->ready) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    memset(&a, 0, sizeof a); a.o = o; a.folder = (WapFolder *)edit_xcalloc((size_t)o->nfolder * sizeof *a.folder);
    for (uint32_t k = 0; k < o->nfolder && !rc; k++) {
        char full[PATH_MAX]; V9Stat st;
        if (!v9_realpath(o->folder[k], full) || v9_stat(full, &st)) { rc = VU_SYS(o->folder[k]); break; }
#ifdef _WIN32
        for (char *p = full; *p; p++) if (*p == '\\') *p = '/';
#endif
        for (size_t z = strlen(full); z > 1 && full[z - 1] == '/'; z--) full[z - 1] = 0;
        if (!V9_ISDIR(st.st_mode)) rc = vu_fail(err, errlen, VU_E_ARG, "%s: not a folder", o->folder[k]);
        else if (!strcmp(full, "/")) rc = vu_fail(err, errlen, VU_E_ARG, "not the whole disk: name a folder");
        else { const char *s = strrchr(full, '/'); a.folder[a.nfolder].root = vu_dup(full, strlen(full)); s = s ? s + 1 : full; a.folder[a.nfolder++].name = vk()->utf8((const uint8_t *)s, strlen(s)) ? vu_dup(s, strlen(s)) : vu_dup("folder", 6); }
    }
    wap_hex(a.code, 16); wap_hex(a.secret, 32);
    if (!rc && (!*a.code || !*a.secret)) rc = vu_fail(err, errlen, VU_E_OTHER, "no random numbers");
    if (!rc) rc = vso_tcp_listen("127.0.0.1:0", l, &nl, err, errlen);
    if (!rc) {
        struct sockaddr_in s; socklen_t n = sizeof s;
        if (getsockname(l[0], (struct sockaddr *)&s, &n)) rc = vu_fail(err, errlen, VU_E_IO, "no port");
        else snprintf(a.host, sizeof a.host, "127.0.0.1:%u", (unsigned)ntohs(s.sin_port));
    }
    if (!rc) {
        snprintf(a.origin, sizeof a.origin, "http://%s", a.host); snprintf(at, sizeof at, "%s/#%s", a.origin, a.code);
        pthread_mutex_init(&a.mu, NULL); pthread_cond_init(&a.gone, NULL);
        const uint32_t idle = o->idle_ms ? o->idle_ms : 30000;
        a.alone = sys_mono_ms(); a.code_until = a.alone + 30000;
        o->ready(o->ctx, at);
        while (!__atomic_load_n(o->stop, __ATOMIC_RELAXED)) {
            VsoPoll p; char who[80]; memset(&p, 0, sizeof p); p.fd = l[0]; p.events = POLLIN;
            const int r = vso_poll(&p, 1, 1000);
            pthread_mutex_lock(&a.mu); const uint64_t now = sys_mono_ms(); const int nobody = !a.pages && now > a.alone + idle && now > a.code_until; pthread_mutex_unlock(&a.mu);
            if (nobody) break;
            if (r <= 0) continue;
            const VsoFd fd = vso_tcp_accept(l[0], who);
            if (fd == VSO_NOFD) { if (!vso_again()) v9_sleep_ms(50); continue; }
            WapConn *c = (WapConn *)calloc(1, sizeof *c); pthread_t t; int ok = 0;
            pthread_mutex_lock(&a.mu);
            if (c && a.n < WAP_CONNS) {
                while (a.on[c->slot]) c->slot++;
                c->a = &a; c->fd = fd;
                if (!pthread_create(&t, NULL, wap_thread, c)) { pthread_detach(t); a.on[c->slot] = 1; a.fd[c->slot] = fd; a.n++; ok = 1; }
            }
            pthread_mutex_unlock(&a.mu);
            if (!ok) { free(c); vso_fd_close(fd); }
        }
        __atomic_store_n(&a.closing, 1, __ATOMIC_RELAXED);
        vso_fd_close(l[0]);
        pthread_mutex_lock(&a.mu);
        for (int k = 0; k < WAP_CONNS; k++) if (a.on[k]) vso_fd_stop(a.fd[k]);
        while (a.n) pthread_cond_wait(&a.gone, &a.mu);                /* a change that has begun is finished */
        pthread_mutex_unlock(&a.mu);
        pthread_cond_destroy(&a.gone); pthread_mutex_destroy(&a.mu);
    } else if (nl) vso_fd_close(l[0]);
    for (uint32_t k = 0; k < a.nfolder; k++) { free(a.folder[k].root); free(a.folder[k].name); }
    free(a.folder);
    return rc;
}
#endif
