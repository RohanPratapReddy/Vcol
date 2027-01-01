/* app.c: the local service of the database app, see app.h */
#include "app.h"
#ifdef VCOL_UTILS_INSIDE
#include "page.h"
#include "wire.h"
#include "door.h"
#include "desk.h"
#include "../users/oauth.h"
typedef struct { const char *path, *type; const uint8_t *p; uint32_t n; int gz; } WapPage;
typedef struct { const char *of; const WapPage *pages; uint32_t n; } WapApp;
#if defined(__has_include)
#if __has_include("apps.h")
#include "apps.h"                                                     /* written by apps/tools/pack.mjs: static const WapApp wap_apps[], WAP_NAPPS */
#endif
#endif
#if defined(__has_include)
#if __has_include("pages.h")
#include "pages.h"                                                    /* written by `npm run build` in apps/database: static const WapPage wap_pages[], NPAGES */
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
#define WAP_LINES 32                                                  /* servers that one page is connected with */
#define WAP_FAR 1000                                                  /* folders from this number on are servers: 1000 and the number of the server */
#define WAP_SEE_MS 30000                                              /* so often it is looked whether who has signed in may stay */
#define WAP_AWAY_MS 600000                                            /* so long a page of a provider may take */
#define WAP_REST_MS 2000                                              /* after so long without a question memory that nobody uses goes back to the system */

struct WapFile; struct WapConn; struct Wap; struct WapLine; struct WapServer; struct WapEnd; struct WapNote;
/* long work. It belongs to the service: the page that began it may go, and one that comes back hears of it. mu: all but next. c: who listens, NULL: nobody; id: the question that is answered there.
 * state: 0 waits, 1 runs, 2 is over; brief: nobody wants it without its page; told: the end has been heard */
typedef struct WapWork { struct WapWork *next; uint64_t no, over_at; char who[72]; int64_t user; pthread_mutex_t mu; struct WapConn *c; uint64_t id; struct WapFile *f; char *note; int brief, state, off, told; const char *phase; uint64_t done, total; int64_t rc; char *text; WJBuf out, faults, o; } WapWork;
typedef struct WapJob { struct WapJob *next; uint64_t id; int kind, off; uint8_t *p; uint64_t n; WapWork *w; } WapJob;      /* kind: field in Ask; p: its bytes; off: nobody wants it any more; w: of long work */
typedef struct { uint64_t id; VdbResult *r; } WapKept;
#define WAP_TAKES 8                                                   /* files that come in at the same time, of one open file */
typedef struct { char *path; uint64_t size; } WapPiece;
/* one file, or a folder with several. path: of that file or folder; piece: the files, of which at have come; f: the one that is coming, left: what it lacks. as: how b (a sheet) or p was read from it, NULL: neither */
typedef struct { uint64_t no, size, got, errors, left; char *dir, *path, *as; FILE *f; WapPiece *piece; uint32_t npiece, at; int folder; VuBatch b; W5Pieces *p; int marked; uint8_t mark[16]; } WapTake;      /* mark: who has it goes on after a break (host.c) */
typedef struct WapWaits { struct WapWaits *next; char who[72], *path; uint64_t at; WapTake t; } WapWaits;      /* path: the database that it was sent for */
typedef struct {
    struct WapFile *f; int change, on, quit; pthread_t t; pthread_cond_t some;
    WapJob *first, *last; uint32_t njob; uint64_t now; volatile int stop;      /* now: the question that is being answered; stop: end it */
    Vdb *d; WapKept kept[WAP_KEPT]; uint32_t nkept; uint64_t version; VdbMark *mark; uint32_t nmark; uint64_t notes; int seen, used, rows; uint64_t used_at;      /* rows: the answer had some, besides its last message */
    RgCap *cap; uint32_t turn; int ro;                                /* cap: Vdb.cap, the one of the file when its turn was this; ro: d was opened for reading only */
} WapLane;
typedef struct WapFile { struct WapConn *c; uint32_t no, folder; char *path; pthread_mutex_t mu; WapLane lane[WAP_LANES]; int look; WapTake take[WAP_TAKES]; uint64_t taken; struct Wap *a; struct WapFile *next; uint32_t works; int left;
    char who[72]; int may; struct WapLine *line; uint32_t born, server; int dead; char *there; int prog; char *root; struct WapNote *note;
    RgCap *cap; uint32_t turn; int64_t user; char *given; } WapFile;      /* works: long work that is not over; left: its page has gone, the thread for long work ends that and then this. who, may: it is asked from another computer (host.c), by whom, and whether that one may change something. line, born, server, dead, there: it lies on a server (far.c), and path is only a place for files on their way there. cap: what the user may do in this file, NULL: there are no users; turn: counts the changes of it; user: its number; given: the permissions as a text, from which cap was made. prog: programs can be changed as well; root: the folder of who asks from afar; note: note.c */
typedef struct { char *root, *name; } WapFolder;
typedef struct Wap {
    const WapServe *o; pthread_mutex_t mu; pthread_cond_t gone; uint32_t n, pages; uint64_t alone; char on[WAP_CONNS]; int closing;      /* alone: since when nobody is there */
    char code[33], secret[65], host[32], origin[48]; uint64_t code_until; WapFolder *folder; uint32_t nfolder;
    pthread_mutex_t wm; WapWork *work; uint64_t works; WapFile *left; char again[65], *door;      /* wm: the list of work; left: files whose page has gone, with mu; again: who shows this gets a new code; door: the file in which it stands, while somebody may need it */
    int host_side, desk, pc_who, pc_change; char *drop; int drop_lock; char *hide; uint8_t run[16]; pthread_mutex_t em; struct WapEnd *ends; struct WapConn *conn; WapWaits *waits;      /* host.c; em: ends, conn and waits. pc_who: who is there may see the drives, pc_change: and has switched to Change (drop.c) */
    pthread_mutex_t sm; struct WapServer *server; uint32_t nserver, server_next;      /* far.c: the servers of this person; sm: all of them */
    pthread_mutex_t mm; pthread_cond_t mcond; struct WapMount *mount;      /* use/disk.c: file systems that are folders of this computer as long as this service runs */
    struct { char state[65], *code, *iss; int no; } away[WAP_CONNS];      /* by slot: what the page of a provider has brought back. no: it said no */
} Wap;
typedef struct WapConn { Wap *a; struct WapViews *views; VsoFd fd; uint32_t slot; const VcolDoorLine *out; void (*say)(void *ctx, const uint8_t *p, uint64_t n); void *say_ctx; int known; WJBuf o; WapFile *file[WAP_FILES]; uint32_t last;      /* out: the way to the page; say: in its place, when the page is in this program (desk.c), one after the other with lm; o: what the thread of this connection writes into */
   
    VsoLink *l; pthread_mutex_t lm; int broken, may, prog; struct WapNote *note; char who[72]; const char *root; uint8_t token[16]; struct WapConn *next;      /* host.c: it comes over the network, by l, instead of out; lm: who writes there. broken: nobody hears it any more */
    struct WapLine *line[WAP_LINES]; uint32_t nline; int cuts, wants, desk_on, desk_busy; pthread_t desk;      /* far.c. cuts: a connection to a server broke; wants: it hears how the servers are; desk: a thread for what takes long */
    int64_t user; int must; VucNow now; uint64_t asked, stayed; VoaFlow flow; int link; uint64_t flow_until; const char *text;      /* user: who has signed in, the same as long as files are open. must: first another password. now: the user as of the last question; asked: when a person did something. flow: a sign-in at a provider that has begun; link: for who is signed in already. text: the permissions of the user of a key (host.c) */
} WapConn;

/* ---- answers. o: one Say */
static void wap_new(WJBuf *o, uint64_t id) { o->n = 0; if (id) pb_num(o, 1, id); }
static int wap_out(WapConn *c, WJBuf *o, int end) {
    if (end) pb_num(o, 2, 1);
    if (c->say) { pthread_mutex_lock(&c->lm); const int off = c->broken; if (!off) c->say(c->say_ctx, o->p, o->n); pthread_mutex_unlock(&c->lm); return off ? -1 : 0; }
    if (!c->l) return __atomic_load_n(&c->broken, __ATOMIC_ACQUIRE) || vcol_door_say(c->out, o->p, o->n) ? -1 : 0;
    char e[80]; pthread_mutex_lock(&c->lm);
    if (!c->broken && vso_say(c->l, VSO_M_SAID, 0, o->p, o->n, e, sizeof e)) { c->broken = 1; vso_fd_stop(c->fd); }
    const int bad = c->broken; pthread_mutex_unlock(&c->lm); return bad ? -1 : 0;
}
static const char *wap_own_dir(int make);
static void wap_mute(const Wap *a, char *text) { { const char *own = wap_own_dir(0); if (own) vso_hide(text, own); } if (a->hide) vso_hide(text, a->hide); if (a->drop) vso_hide(text, a->drop); for (uint32_t k = 0; k < a->nfolder; k++) vso_hide(text, a->folder[k].root); }
static int wap_fail_for(WapConn *c, WJBuf *o, uint64_t id, int64_t rc, char *text, const WJBuf *rows) {
    if (c->root) vso_hide(text, c->root);
    wap_mute(c->a, text);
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
#include "note.c"
static char *wap_text(const PbIn *r) { return r->w == 2 && !memchr(r->s, 0, (size_t)r->v) && vk()->utf8(r->s, r->v) ? vu_dup((const char *)r->s, (size_t)r->v) : NULL; }
/* who: NULL or "": the person at this computer; from another one programs of a file are changed only with prog */
static int wap_reach(void *ctx, const char *path, char *err, size_t errlen);
static int wap_reach_own(void *ctx, const char *path, char *err, size_t errlen);
static int wap_whose(struct Wap *a, Vdb *d, const char *who, int prog, char *err, size_t errlen) { const int far = who && *who; d->no_files = 1; d->page = !far || prog; if (!far && !d->cap) { d->reach = wap_reach; d->reach_ctx = a; } return far ? vdb_as(d, who, err, errlen) : VU_OK; }      /* with users: wap_bound */
/* the permissions of who asks, NULL: there are no users, and the rights are those of the account or of the key */
static char *wdr_text(const WapConn *c, const char *text);             /* use/bring.c */
static const char *wap_text_of(const WapConn *c) { return c->l ? c->text : c->a->o->users ? c->now.permissions : NULL; }
static void wap_bound(WapLane *l) { rg_cap_drop(l->d->cap); l->d->cap = rg_cap_hold(l->cap); l->d->capu = l->f->user; if (l->cap && !*l->f->who) { l->d->reach = wap_reach_own; l->d->reach_ctx = l->f; } }
/* the rights in this file are others now: cap is taken over. Results of before are not shown any more, and a handle that only reads is opened again when it is needed */
static void wap_turn(WapLane *l, RgCap *cap, uint32_t turn) {
    char e[300];
    while (l->nkept) vdb_result_free(l->kept[--l->nkept].r);
    if (l->d && l->ro && l->change) { vdb_close(l->d, e, sizeof e); l->d = NULL; }
    rg_cap_drop(l->cap); l->cap = cap; l->turn = turn;
    if (l->d) wap_bound(l);
}
static int wap_open(WapLane *l, char *err, size_t errlen) {
    if (l->d) return VU_OK;
    VdbOpt o; memset(&o, 0, sizeof o); o.read_only = l->ro = !l->change || (*l->f->who && !l->f->may) || (l->cap && !(l->cap->any & ~(uint32_t)RG_SELECT));      /* who can only read must not hold the lock of the writers either */
    int rc = vdb_open(l->f->path, &o, &l->d, err, errlen);
    if (!rc) wap_bound(l);                                            /* first of all */
    if (!rc && (rc = wap_whose(l->f->a, l->d, l->f->who, l->f->prog, err, errlen))) { char e[300]; vdb_close(l->d, e, sizeof e); l->d = NULL; }
    if (!rc) vdb_limits(l->d, 0, &l->stop);
    return rc;
}
static void wap_keep(WapLane *l, uint64_t id, VdbResult *r) {
    if (l->nkept == WAP_KEPT) { vdb_result_free(l->kept[0].r); memmove(l->kept, l->kept + 1, (WAP_KEPT - 1) * sizeof *l->kept); l->nkept--; }
    l->kept[l->nkept++] = (WapKept){id, r};
}
/* how many commands: 0: that is not known */
static uint32_t wap_commands(const char *sql) { TlCmds a; char e[300]; const size_t n = strlen(sql); if (n > 1u << 20 || tl_split(sql, n, 0, &a, e, sizeof e)) return 0; const uint32_t k = a.n; tl_cmds_free(&a); return k; }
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
    if (!rc && l->f->note && l->change) wap_note_begin(l->f->note, j->id, 1, wap_commands(sql), l->f->path, NULL);
    const char *at = sql; if (!first) first = l->change ? UINT64_MAX : 200;
    while (!rc) {
        VdbResult *s = NULL; const char *rest = NULL; wap_heed.cmd = (uint32_t)ran++;
        if ((rc = vdb_exec(l->d, at, p, np, &rest, &s, err, sizeof err))) { vdb_result_free(s); break; }
        at = rest; while (at && isspace((unsigned char)*at)) at++;
        const int more = at && *at;
        if (vdb_result_cols(s)) {
            l->rows = 1; wap_new(o, j->id); pb_head(o, 6, s);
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
    else if (!(rc = wap_open(l, err, sizeof err))) {
        static const uint8_t plain[] = {VDB_DO_USE, VDB_DO_BEGIN, VDB_DO_BEGIN_NOW, VDB_DO_COMMIT, VDB_DO_ROLLBACK, VDB_DO_SAVEPOINT, VDB_DO_RELEASE, VDB_DO_CREATE_DB, VDB_DO_RENAME_DB, VDB_DO_DROP_DB, VDB_DO_RENAME, VDB_DO_DROP, VDB_DO_FOLD};      /* these change the file with a commit, or nothing */
        if (l->f->note && l->change == 1 && j->id) wap_note_begin(l->f->note, j->id, what < 256 && memchr(plain, (int)what, sizeof plain), 1, l->f->path, NULL);
        HST_ENTER(l->d, NULL, 'A'); rc = vdb_do(l->d, (int)what, a, b, &json, err, sizeof err); HST_LEAVE();
    }
    if (!j->id) {}                                                    /* a login, which the page has asked of another thread */
    else if (rc < 0) wap_fail(l->f->c, o, j->id, rc, err); else wap_done(l->f->c, o, j->id, rc, &json);
    if (b) OPENSSL_cleanse(b, strlen(b));
    free(a); free(b); free(json.p);
}
#include "drop.c"
/* the history of the file (utils/history). It tells of all tables, so it is for who may read all of them; it is switched only on the computer where the file is */
/* the folder of this service in which a whole path is, and what stands behind it; < 0: in none */
static int wap_inside(const struct Wap *a, const char *path, const char **rel) {
    int at = -1; size_t most = 0; if (wdr_in(__atomic_load_n(&a->drop, __ATOMIC_ACQUIRE), path, rel)) return WAP_DROP;
    if (wdr_in(wap_own_dir(0), path, rel)) return WAP_MINE;
    for (uint32_t k = 0; k < a->nfolder; k++) { const char *root = a->folder[k].root; const size_t n = strlen(root); if (n >= most && !strncmp(path, root, n) && (path[n] == '/' || path[n] == '\\')) { at = (int)k; most = n; *rel = path + n + 1; } }
    if (at < 0 && wap_pc_ok(a)) { const uint32_t no = pc_place_of(path, rel); if (no) return (int)no; }
    return at;
}
static int wap_reach(void *ctx, const char *path, char *err, size_t errlen) {      /* Vdb.reach: only files that the page could open, too */
    const struct Wap *a = (const struct Wap *)ctx; const char *rel = ""; const int k = wap_inside(a, path, &rel); char *t, *full; int rc;
    if (k < 0) return vu_fail(err, errlen, VU_E_PERM, "a node of this cluster is in none of the folders that vcol app was started with");
    t = vu_dup(rel, strlen(rel)); for (char *p = t; *p; p++) if (*p == '\\') *p = '/';
    { const char *root = wap_root_of(a, (uint64_t)k, t); rc = root ? wap_below((uint64_t)k, root, t, 0, &full, err, errlen) : vu_fail(err, errlen, VU_E_PERM, "a broken name"); if (!rc) free(full); } free(t);
    return rc;
}
/* the same for who has signed in. The rights of a file count for its whole cluster (cl_link), so each node has to give this user all that this file does: else a cluster would open what is closed */
static int wap_reach_own(void *ctx, const char *path, char *err, size_t errlen) {
    WapFile *f = (WapFile *)ctx; uint32_t whole = 0; const int rc = wap_reach(f->a, path, err, errlen); if (rc) return rc;
    pthread_mutex_lock(&f->mu);
    if (f->given) (void)rg_text_on(f->given, path, 0, &whole);
    const int ok = f->cap && !(f->cap->any & ~whole);
    pthread_mutex_unlock(&f->mu);
    return ok ? VU_OK : vu_fail(err, errlen, VU_E_PERM, "this user has fewer rights on a node of this cluster than on this file");
}
/* [["name","id","node"|"copy","encrypted"|"readable",address]..] -> without whole paths */
static int wap_nodes(const struct Wap *a, const VdbCell *c, WJBuf *out, char *err, size_t errlen) {
    WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, (const uint8_t *)c->p, c->n);
    if (x < 0 || j.node[x].t != WJ_ARR) { wj_free(&j); return vu_fail(err, errlen, VU_E_CORRUPT, "an answer that cannot be read"); }
    uint64_t k = (uint64_t)x + 1; vu_s(out, "[");
    for (uint64_t z = 0; z < j.node[x].n; z++) {
        const uint64_t next = wj_next(&j, k); const uint8_t *t[5] = {NULL}; uint64_t n[5] = {0}, w = k + 1; const char *rel = ""; int at = -1; char *p;
        for (uint32_t q = 0; q < 5 && q < j.node[k].n; q++, w = wj_next(&j, w)) if (j.node[w].t == WJ_STR) { t[q] = j.text + j.node[w].v.s.a; n[q] = j.node[w].v.s.b; }
        p = vu_dup(t[4] ? (const char *)t[4] : "", t[4] ? n[4] : 0); if (t[4]) at = wap_inside(a, p, &rel);
        vu_s(out, z ? ",{\"name\":" : "{\"name\":"); wj_quote(t[0], n[0], 0, out); vu_s(out, ",\"id\":"); wj_quote(t[1], n[1], 0, out);
        vu_f(out, ",\"copy\":%s,\"folder\":%d,\"path\":", n[2] == 4 && !memcmp(t[2], "copy", 4) ? "true" : "false", at); wj_quote((const uint8_t *)rel, at < 0 ? 0 : strlen(rel), 0, out); vu_s(out, "}");
        free(p); k = next;
    }
    vu_s(out, "]"); wj_free(&j); return VU_OK;
}
static void wap_node(WapLane *l, const WapJob *j, WJBuf *o) {
    static const char *const word[] = {"", "meet", "replicate", "replicate", "address", "addresses"};
    PbIn r = pb_in(j->p, j->n); char *rel = NULL, *node = NULL, *name = NULL, *path = NULL, err[900] = ""; uint64_t what = 0, folder = 0; int bad = 0, rc = VU_OK; WJBuf out = {NULL, 0, 0};
    while (pb_next(&r)) { char **t = r.f == 4 ? &rel : r.f == 5 ? &node : r.f == 6 ? &name : NULL; if (t) { free(*t); bad |= !(*t = wap_text(&r)); } else if (r.f == 2) what = r.v; else if (r.f == 3) folder = r.v; }
    if (bad || r.bad || !what || what > 5 || (what < 5 && (!rel || folder >= l->f->a->nfolder)) || (what > 1 && what < 5 && !node)) rc = vu_fail(err, sizeof err, VU_E_ARG, "a broken question");
    if (!rc && what < 5) rc = vso_path(l->f->a->folder[folder].root, rel, strlen(rel), 0, &path, err, sizeof err);
    if (!rc) rc = wap_open(l, err, sizeof err);
    if (!rc) {
        const char *v[3]; uint32_t k = 0; WJBuf t = {NULL, 0, 0}; VdbResult *q = NULL; const VdbCell *c;
        if (what == 1) { v[k++] = path; if (name && *name) v[k++] = name; } else if (what < 5) { v[k++] = node; v[k++] = path; if (what == 3) v[k++] = "drop"; }
        vu_f(&t, "CLUSTER %s", word[what]);
        for (uint32_t z = 0; z < k; z++) { vu_s(&t, " '"); for (const char *p = v[z]; *p; p++) wjb_put(&t, *p == '\'' ? "''" : p, *p == '\'' ? 2 : 1); vu_s(&t, "'"); }
        wjb_put(&t, "", 1);
        if (!(rc = vdb_exec(l->d, (const char *)t.p, NULL, 0, NULL, &q, err, sizeof err)) && vdb_result_rows(q) && (c = vdb_result_cell(q, 0, 0)) != NULL) {
            if (what == 5) rc = wap_nodes(l->f->a, c, &out, err, sizeof err);
            else { vu_s(&out, "{\"said\":"); wj_quote((const uint8_t *)c->p, c->n, 0, &out); vu_s(&out, "}"); }
        }
        vdb_result_free(q); free(t.p);
    }
    if (rc) wap_fail(l->f->c, o, j->id, rc, err); else wap_done(l->f->c, o, j->id, 0, &out);
    free(rel); free(node); free(name); free(path); free(out.p);
}
static void wap_history(WapLane *l, const WapJob *j, WJBuf *o) {
    PbIn r = pb_in(j->p, j->n); char *json = NULL, err[600] = ""; uint64_t what = 0; int bad = 0, rc; WJBuf out = {NULL, 0, 0}; const int whose = *l->f->who != 0;
    while (pb_next(&r)) { if (r.f == 2) what = r.v; else if (r.f == 3) { free(json); bad |= !(json = wap_text(&r)); } }
    if (bad || r.bad || !what || what > 4) rc = vu_fail(err, sizeof err, VU_E_ARG, "a broken question");
    else if (!(rc = wap_open(l, err, sizeof err)) && !(rc = rg_need(l->d, NULL, NULL, what == 2 || what == 3 ? RG_ALL : RG_SELECT, err, sizeof err)) && !(whose && (rc = vdb_whole_file(l->f->path, l->f->who, err, sizeof err)))) {
        LpOpt p; const char *q = json ? json : "{}";
        if (!(rc = lp_open(&p, q, strlen(q), what == 2 ? " most " : what == 4 ? " table kind who from to skip limit without_cleanup " : " ", err, sizeof err))) {
            if (what == 4) rc = hst_list(&p, l->d->file, &out, err, sizeof err);
            else if (l->d->in && what != 1) rc = vu_fail(err, sizeof err, VU_E_BUSY, "a transaction is open in this file: finish it first");
            else {
                const int64_t most = what == 2 ? lp_in(&p, p.x, "most", -1, 0, INT64_MAX) : -1; rc = p.rc;
                if (!rc && what == 2) rc = vhs_on(l->d->file, most < 0 ? VHS_SAME : (uint64_t)most, err, sizeof err);
                if (!rc && what == 3) { HST_ENTER(l->d, NULL, 'A'); rc = vhs_off(l->d->file, err, sizeof err); HST_LEAVE(); }
                if (rc) {} else if (vhs_is(l->d->file)) {
                    wjb_put(&out, "{", 1); WJBuf all = {NULL, 0, 0}; rc = vhs_state(l->d->file, &all, err, sizeof err); if (!rc) wjb_put(&all, "", 1);
                    const char *from = rc ? NULL : strstr((const char *)all.p, ",\"on\":"); if (from) vu_s(&out, from + 1); else out.n = 0;      /* without its path, which stands first: nobody there is told where the file lies */
                    free(all.p);
                } else vu_s(&out, "{\"on\":false,\"exists\":false}");
            }
        }
        lp_close(&p);
    }
    if (rc) wap_fail(l->f->c, o, j->id, rc, err); else wap_done(l->f->c, o, j->id, 0, &out);
    free(json); free(out.p);
}
static void wap_take_waits(WapFile *f, WapTake *t);
static int wap_take_again(WapFile *f, const uint8_t mark[16], const char *name, uint64_t size, WapTake *t);
#include "work.c"
static void wap_waits_free(WapWaits *w) { if (w->t.dir) wap_take_free(&w->t); free(w->path); free(w); }
static void wap_end_is(WapFile *f, uint64_t id, const WJBuf *o, int open, int rows);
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
static void wap_file_free(WapFile *f) {
    for (uint32_t k = 0; k < WAP_TAKES; k++) if (f->take[k].no) { WapTake *t = &f->take[k]; if (t->marked && !t->errors && !(t->left && !t->f) && !__atomic_load_n(&f->a->closing, __ATOMIC_RELAXED)) wap_take_waits(f, t); else wap_take_free(t); }
    wap_note_drop(f->note); free(f->root);
    for (int k = 0; k < WAP_LANES; k++) pthread_cond_destroy(&f->lane[k].some);
    for (int k = 0; k < WAP_LANES; k++) rg_cap_drop(f->lane[k].cap);
    rg_cap_drop(f->cap); free(f->given); pthread_mutex_destroy(&f->mu); free(f->path); free(f->there); free(f);
}
static void wap_file_gone(WapFile *f) {                               /* the last work of a file without a page is over */
    Wap *a = f->a;
    pthread_mutex_lock(&a->mu);
    for (WapFile **p = &a->left; *p; p = &(*p)->next) if (*p == f) { *p = f->next; break; }
    wap_file_free(f);
    a->alone = sys_mono_ms();
    pthread_cond_signal(&a->gone);
    pthread_mutex_unlock(&a->mu);
}
static void *wap_lane(void *own) {
    WapLane *l = (WapLane *)own; WapFile *f = l->f; WJBuf o = {NULL, 0, 0}; uint64_t looked = 0; char e[300];
    pthread_mutex_lock(&f->mu);
    for (;;) {
        if (l->turn != f->turn) { RgCap *cap = rg_cap_hold(f->cap); const uint32_t turn = f->turn; pthread_mutex_unlock(&f->mu); wap_turn(l, cap, turn); pthread_mutex_lock(&f->mu); continue; }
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
        l->njob--; l->now = j->w ? 0 : j->id; l->rows = 0;
        const int ends = l->quit && l->change != 1 && f->left != 1;       /* what was to be changed is changed, also when the page has gone, and so is long work */
        int off = j->off || ends;
        if (j->w) off = wap_work_begins(j->w, &l->stop, ends); else if (!ends) __atomic_store_n(&l->stop, 0, __ATOMIC_RELEASE);
        pthread_mutex_unlock(&f->mu);
        if (off && j->w) { snprintf(e, sizeof e, "stopped"); wap_work_over(j->w, VU_E_OTHER, e, NULL, NULL); }
        else if (off && !j->id) {}
        else if (off) { snprintf(e, sizeof e, "stopped"); wap_fail(f->c, &o, j->id, VU_E_OTHER, e); }
        else if (j->kind == 6) wap_query(l, j, &o);
        else if (j->kind == 10) wap_do(l, j, &o);
        else if (j->kind == 29) wap_history(l, j, &o);
        else if (j->kind == 31) wap_node(l, j, &o);
        else if (j->w) wap_work(l, j);
        else wap_page(l, j, &o);
        if (*f->who && l->change == 1 && j->id) { wap_note_end(f->note, j->id, l->d && l->d->in, l->rows, o.p, o.n); wap_end_is(f, j->id, &o, l->d && l->d->in, l->rows); }
        if (o.cap > 1u << 20) { free(o.p); memset(&o, 0, sizeof o); }
        const int was = j->w && !j->off;                              /* here off says: not counted */
        OPENSSL_cleanse(j->p, (size_t)j->n); free(j->p); free(j);                   /* a password may stand in it */
        pthread_mutex_lock(&f->mu);
        if (was) f->works--;
        l->now = 0; l->used = 1; l->used_at = sys_mono_ms();
    }
    pthread_mutex_unlock(&f->mu);
    for (uint32_t k = 0; k < l->nkept; k++) vdb_result_free(l->kept[k].r);
    vdb_marks_free(l->mark, l->nmark); l->mark = NULL; l->nmark = 0;
    if (l->d) { vdb_limits(l->d, 0, NULL); vdb_close(l->d, e, sizeof e); l->d = NULL; }
    rg_cap_drop(l->cap); l->cap = NULL;
    free(o.p);
    if (f->left && l->change == 2) wap_file_gone(f);
    return NULL;
}
static void wap_file_quit(WapFile *f, int most) {                      /* waits until its threads below most have ended */
    pthread_mutex_lock(&f->mu);
    for (int k = 0; k < most; k++) { f->lane[k].quit = 1; if (k != 1) __atomic_store_n(&f->lane[k].stop, 1, __ATOMIC_RELEASE); pthread_cond_signal(&f->lane[k].some); }
    pthread_mutex_unlock(&f->mu);
    for (int k = 0; k < most; k++) {
        if (f->lane[k].on) pthread_join(f->lane[k].t, NULL);
        else if (f->lane[k].d) { vdb_limits(f->lane[k].d, 0, NULL); vdb_close(f->lane[k].d, NULL, 0); }      /* nobody ever asked: its thread never began */
        f->lane[k].on = 0; f->lane[k].d = NULL;
    }
}
static void wap_file_end(WapFile *f) { wap_file_quit(f, WAP_LANES); wap_file_free(f); }
/* its page has gone. Long work goes on: the thread that does it takes the file over */
static void wap_file_leave_as(WapFile *f, int how) {                  /* how: 1: long work goes on; 2: it ends, but nobody waits for that */
    Wap *a = f->a; int some;
    wap_file_quit(f, 2);
    pthread_mutex_lock(&a->mu);
    pthread_mutex_lock(&f->mu);
    const pthread_t t = f->lane[2].t;
    if ((some = f->works && f->lane[2].on && !__atomic_load_n(&a->closing, __ATOMIC_RELAXED))) { f->next = a->left; a->left = f; f->left = how; f->lane[2].quit = 1; if (how == 2) __atomic_store_n(&f->lane[2].stop, 1, __ATOMIC_RELEASE); pthread_cond_signal(&f->lane[2].some); }
    pthread_mutex_unlock(&f->mu);
    pthread_mutex_unlock(&a->mu);
    if (some) pthread_detach(t); else wap_file_end(f);                /* f may be gone by now */
}
static void wap_file_leave(WapFile *f) { wap_file_leave_as(f, 1); }

/* ---- questions */
static WapFile *wap_of(WapConn *c, uint64_t no) { for (uint32_t k = 0; k < WAP_FILES && no; k++) if (c->file[k] && c->file[k]->no == no) return c->file[k]; return NULL; }
static int wap_give(WapFile *f, int change, uint64_t id, int kind, const uint8_t *p, uint64_t n, WapWork *w, char *err, size_t errlen) {      /* w stays with who gave it when this fails */
    WapLane *l = &f->lane[change]; int rc = VU_OK;
    WapJob *j = (WapJob *)edit_xcalloc(sizeof *j); j->id = id; j->kind = kind; j->n = n; j->w = w; j->off = w && w->brief; j->p = (uint8_t *)edit_xmalloc((size_t)n + 1); if (n) memcpy(j->p, p, (size_t)n);
    pthread_mutex_lock(&f->mu);
    if (l->njob >= WAP_JOBS) rc = vu_fail(err, errlen, VU_E_LIMIT, "too many questions wait already");
    else if (!l->on && pthread_create(&l->t, NULL, wap_lane, l)) rc = vu_fail(err, errlen, VU_E_FULL, "no more threads");
    else { l->on = 1; if (l->last) l->last->next = j; else l->first = j; l->last = j; l->njob++; f->works += w && !w->brief; pthread_cond_signal(&l->some); }
    pthread_mutex_unlock(&f->mu);
    if (rc) { free(j->p); free(j); }
    return rc;
}
static void wap_cancel(WapConn *c, uint64_t id) {
    wap_work_cancel(c, id);
    for (uint32_t k = 0; k < WAP_FILES && id; k++) {
        WapFile *f = c->file[k]; if (!f) continue;
        pthread_mutex_lock(&f->mu);
        for (int z = 0; z < WAP_LANES; z++) { if (f->lane[z].now == id && id) __atomic_store_n(&f->lane[z].stop, 1, __ATOMIC_RELEASE); for (WapJob *j = f->lane[z].first; j; j = j->next) if (j->id == id && !j->w) j->off = 1; }
        pthread_mutex_unlock(&f->mu);
    }
}
static int wap_place(const WapConn *c, PbIn r, int folder, uint32_t *no, char **out, char **rel, char *err, size_t errlen) {
    uint64_t at = 0; int bad = 0; *rel = NULL; *out = NULL;
    while (pb_next(&r)) { if (r.f == 1) at = r.v; else if (r.f == 2) { free(*rel); bad |= !(*rel = wap_text(&r)); } }
    if (!*rel) *rel = vu_dup("", 0);
    const char *root = c->l ? c->root : wap_root_of(c->a, at, *rel); if (bad || r.bad || (c->l && at) || !root) return vu_fail(err, errlen, VU_E_ARG, "a broken question");
    *no = (uint32_t)at;
    return wap_below(c->l ? 0 : at, root, *rel, folder, out, err, errlen);
}
static int wap_viewable(const char *name);
static int wap_shown(const char *name, size_t m, int all) {            /* the files that pages may see. all: also those that exports make; 2: every file that a view opens (view.c) */
    static const char *const end[] = {".vcol", ".vcolx", ".csv", ".jsonl", ".xlsx", ".sql", ".redis"};
    if (name_kind_of(name, 0) == NAME_CONFIG) return 0;               /* it is what belongs to the files here */
    if (all & 2) return wap_viewable(name);
    for (size_t k = 0; k < (all ? sizeof end / sizeof *end : 2); k++) { const size_t e = strlen(end[k]); if (m > e && !strcmp(name + m - e, end[k])) return 1; }
    return 0;
}
static int wap_list(WapConn *c, WJBuf *o, uint64_t id, PbIn r, char *err, size_t errlen) {
    char *dir, *rel, **name = NULL; uint32_t no; int more = 0;
    { PbIn q = r; while (pb_next(&q)) { if (q.f == 3) more |= q.v != 0 && (!c->l || c->may); else if (q.f == 4 && !c->l && q.v) more |= 2; } }      /* over the network only files of Vcol are seen, unless this key can make others */
    int rc = wap_place(c, r, 1, &no, &dir, &rel, err, errlen); int64_t n = 0;
    const char *own = wap_text_of(c);
    if (!rc && own && *rel && !rg_text_on(own, dir, 1, NULL)) rc = vu_fail(err, errlen, VU_E_PERM, "this user has no rights there");
    if (!rc && (n = sys_names(dir, &name)) < 0) rc = VU_SYS(dir);
    if (!rc) {
        wap_new(o, id); const uint64_t all = pb_open(o, 4);
        for (int64_t k = 0; k < n; k++) {
            char *in = vu_join(dir, "/"), *p = vu_join(in, name[k]); const size_t m = strlen(name[k]); V9Stat st;
            if (!(own && !v9_stat(p, &st) && !rg_text_on(own, p, V9_ISDIR(st.st_mode), NULL)) &&      /* what the user has no rights on is not told */
                vso_part_ok(name[k], m) && !strstr(name[k], ".take-") && vk()->utf8((const uint8_t *)name[k], m) && !sys_is_link(p) && !v9_stat(p, &st) && (V9_ISDIR(st.st_mode) || (V9_ISREG(st.st_mode) && wap_shown(name[k], m, more)))) {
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
    char *path, *rel; uint32_t no, k = 0, whole = 0; uint64_t as = 0; int create = 0, protect = 0; Vdb *d = NULL; VucStore *u = c->a->o->users; RgCap *cap = NULL; char *own = wdr_text(c, wap_text_of(c));
    int rc = wap_place(c, r, 0, &no, &path, &rel, err, errlen);
    while (pb_next(&r)) if (r.f == 3) create = r.v != 0; else if (r.f == 4 && c->l) as = r.v; else if (r.f == 5) protect = r.v != 0;
    while (k < WAP_FILES && c->file[k]) k++;
    if (!rc && create && !c->l) rc = wap_pc_change(c->a, no, path, err, errlen);
    if (!rc && own && !rg_text_on(own, path, 0, &whole)) rc = vu_fail(err, errlen, VU_E_PERM, "this user has no rights there");      /* before it is looked whether it is there */
    if (!rc && own && create && !(whole & RG_CREATE)) rc = vu_fail(err, errlen, VU_E_PERM, "this user has no right to create");
    if (!rc && protect && (!create || !u)) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "only a new file is made protected here, and only with a file of users");
    if (!rc && own && !(rc = rg_cap_make(own, path, &cap, err, errlen)) && cap) rg_cap_name(cap, c->now.name);
    if (!rc && u && !(create && vu_exists(path) > 0)) rc = vuc_guard(u, path, protect, err, errlen);
    if (!rc && k == WAP_FILES) rc = vu_fail(err, errlen, VU_E_LIMIT, "too many files are open");
    if (!rc && as && (as > UINT32_MAX || wap_of(c, as))) rc = vu_fail(err, errlen, VU_E_ARG, "a broken question");
    if (!rc) {
        VdbOpt opt; memset(&opt, 0, sizeof opt); opt.create = create; opt.read_only = !create;
        if (create && vu_exists(path) > 0) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", rel);
        else if (!(rc = vdb_open(path, &opt, &d, err, errlen)) && !(rc = wap_whose(c->a, d, c->who, c->prog, err, errlen))) {
            WapFile *f = (WapFile *)edit_xcalloc(sizeof *f);
            f->c = c; f->a = c->a; f->no = as ? (uint32_t)as : ++c->last; memcpy(f->who, c->who, sizeof f->who); f->may = c->may; f->prog = c->prog; f->note = wap_note_more(c->note); if (c->root) f->root = vu_dup(c->root, strlen(c->root)); f->folder = no; f->path = path; path = NULL; f->cap = cap; cap = NULL; f->user = c->user; if (own) f->given = vu_dup(own, strlen(own)); pthread_mutex_init(&f->mu, NULL);
            for (int z = 0; z < WAP_LANES; z++) { f->lane[z].f = f; f->lane[z].change = z; f->lane[z].cap = rg_cap_hold(f->cap); f->lane[z].ro = !z; pthread_cond_init(&f->lane[z].some, NULL); }
            if (!create) { f->lane[0].d = d; vdb_limits(d, 0, &f->lane[0].stop); d = NULL; }      /* the reading thread goes on with this handle */
            if (f->lane[0].d) wap_bound(&f->lane[0]);
            c->file[k] = f;
            wap_new(o, id); const uint64_t at = pb_open(o, 5); pb_num(o, 1, f->no); pb_shut(o, at); (void)wap_out(c, o, 1);
        }
        if (d) vdb_close(d, NULL, 0);
    }
    if (rc && protect && path && vu_exists(path) == 0) vfi_guard_off(path);
    rg_cap_drop(cap); free(path); free(own); free(rel); return rc;
}
#include "last.c"
#include "host.c"
#include "far.c"
#include "view.c"
static int wap_same(const char *a, const uint8_t *b, uint64_t n) { const size_t m = strlen(a); int x = m != n || !m; for (size_t k = 0; k < m && k < n; k++) x |= a[k] ^ b[k]; return !x; }      /* as long as it takes for a wrong one */
static int wap_hello(WapConn *c, WJBuf *o, uint64_t id, PbIn r) {
    Wap *a = c->a; int ok = 0;
    while (pb_next(&r)) {
        if (r.w != 2 || c->say) continue;
        pthread_mutex_lock(&a->mu);
        if (r.f == 1 && sys_mono_ms() < a->code_until && wap_same(a->code, r.s, r.v)) { ok = 1; a->code_until = 0; }
        if (r.f == 2 && wap_same(a->secret, r.s, r.v)) ok = 1;
        pthread_mutex_unlock(&a->mu);
    }
    if (c->say) ok = 1;                                               /* nobody else can speak here */
    if (!ok || r.bad) { char e[] = "this code does not count, or not any more: start vcol app again"; wap_fail(c, o, id, VU_E_PERM, e); return 0; }
    wap_new(o, id); const uint64_t at = pb_open(o, 3);
    pb_str(o, 1, a->secret); pb_str(o, 2, w5_version()); for (uint32_t k = 0; k < a->nfolder; k++) pb_str(o, 3, a->folder[k].name);
    if (a->o->users) {
        VucProvider v; char e[300];
        pb_num(o, 4, 1);
        for (uint32_t k = 0; !c->say && !vuc_provider(a->o->users, NULL, k, &v, e, sizeof e); k++) pb_str(o, 5, v.name);
        OPENSSL_cleanse(&v, sizeof v);
    }
    pb_shut(o, at);
    return !wap_out(c, o, 1);
}
/* ---- who sits there */
static void wap_wipe(char *s) { if (s) { OPENSSL_cleanse(s, strlen(s)); free(s); } }
/* the own rights, for the page: a folder is {0}, {1} .. in place of its whole path, and what is elsewhere is left out */
static void wap_rights(const WapConn *c, WJBuf *o) {
    const char *t = c->now.permissions; RgRule r; char e[300]; int k;
    while ((k = rg_rule(&t, &r, e, sizeof e)) > 0) {
        int here = !r.file || !strcmp(r.file, "*");
        for (uint32_t z = 0; z < c->a->nfolder && !here; z++) {
            const char *root = c->a->folder[z].root; const size_t n = strlen(root);
            if (!strncmp(r.file, root, n) && r.file[n] == '/') { char *was = r.file; r.file = (char *)edit_xmalloc(strlen(was) + 16); sprintf(r.file, "{%u}%s", z, was + n); free(was); here = 1; }
            else if (rg_rule_is(&r, root, 1)) { free(r.file); r.file = (char *)edit_xmalloc(20); sprintf(r.file, "{%u}/*", z); here = 1; }      /* of a folder above this one */
        }
        if (here) rg_rule_say(&r, o);
        rg_rule_free(&r);
    }
    rg_rule_free(&r); wjb_put(o, "", 1);
}
/* what the user may do now. The files that are open get it too */
static int wap_renew(WapConn *c, char *err, size_t errlen) {
    VucNow *n = (VucNow *)edit_xcalloc(sizeof *n);
    int rc = vuc_now(c->a->o->users, c->user, n, err, errlen);
    if (!rc && strcmp(n->permissions, c->now.permissions)) {
        for (uint32_t k = 0; k < WAP_FILES && !rc; k++) {
            WapFile *f = c->file[k]; RgCap *cap; char *text; if (!f || f->line) continue;
            text = wdr_text(c, n->permissions); if ((rc = rg_cap_make(text, f->path, &cap, err, errlen))) { free(text); continue; }
            pthread_mutex_lock(&f->mu);
            if (cap) rg_cap_name(cap, n->name);
            rg_cap_drop(f->cap); f->cap = cap; f->turn++; free(f->given); f->given = text;
            if (f->works) __atomic_store_n(&f->lane[2].stop, 1, __ATOMIC_RELEASE);      /* long work asked for its rights when it began: it ends, and may be begun again */
            for (int z = 0; z < WAP_LANES; z++) pthread_cond_signal(&f->lane[z].some);
            pthread_mutex_unlock(&f->mu);
        }
    }
    if (!rc) c->now = *n;
    free(n);
    return rc;
}
static void wap_away_end(WapConn *c) {                                /* of a sign-in at a provider nothing stays */
    Wap *a = c->a;
    pthread_mutex_lock(&a->mu);
    wap_wipe(a->away[c->slot].code); free(a->away[c->slot].iss); memset(&a->away[c->slot], 0, sizeof a->away[c->slot]);
    pthread_mutex_unlock(&a->mu);
    voa_end(&c->flow); c->link = 0; c->flow_until = 0;
}
/* the page has gone, or its user: open files, kept results, a transaction, a login inside a file end. works: long work goes on, and this user hears of it when it is over */
static void wap_leave(WapConn *c, int works) {
    wap_view_end(c);
    wap_far_end(c);
    wap_work_let_go(c);
    for (uint32_t k = 0; k < WAP_FILES; k++) if (c->file[k]) { WapFile *f = c->file[k]; c->file[k] = NULL; wap_file_leave_as(f, works ? 1 : 2); }
    wap_away_end(c);
    c->user = 0; c->must = 0; memset(&c->now, 0, sizeof c->now);
}
static void wap_put_out(WapConn *c, WJBuf *o, int works, const char *why) {      /* the service signs somebody out by itself */
    wap_leave(c, works); wap_new(o, 0); const uint64_t at = pb_open(o, 13); pb_str(o, 1, why); pb_shut(o, at); (void)wap_out(c, o, 1);
}
static int wap_busy(WapConn *c) {
    int yes = wap_view_busy(c);
    for (uint32_t k = 0; k < WAP_FILES && !yes; k++) if (c->file[k]) { pthread_mutex_lock(&c->file[k]->mu); for (int z = 0; z < WAP_LANES; z++) yes |= c->file[k]->lane[z].njob || c->file[k]->lane[z].now; yes |= c->file[k]->works != 0; pthread_mutex_unlock(&c->file[k]->mu); }
    for (uint32_t k = 0; k < c->nline && !yes; k++) { pthread_mutex_lock(&c->line[k]->mu); yes = c->line[k]->on != NULL; pthread_mutex_unlock(&c->line[k]->mu); }
    return yes;
}
/* may who has signed in stay? Every 30 seconds, also when nobody asks */
static void wap_stay(WapConn *c, WJBuf *o) {
    char e[300]; const uint64_t now = sys_mono_ms();
    if (!c->user || now - c->stayed < WAP_SEE_MS) return;
    c->stayed = now;
    const int rc = wap_renew(c, e, sizeof e);
    if (rc && rc != VU_E_BUSY) { wap_put_out(c, o, 0, "this account does not count any more: ask whoever manages the users"); return; }
    if (wap_busy(c)) { c->asked = now; return; }                      /* a long answer is waited for */
    if (c->now.idle_ms && now - c->asked >= (uint64_t)c->now.idle_ms) wap_put_out(c, o, 1, "nothing was done for a long time");
}
static int wap_me(WapConn *c, WJBuf *o, uint64_t id, char *err, size_t errlen) {
    WJBuf r = {NULL, 0, 0};
    const int rc = wap_renew(c, err, errlen); if (rc) { wap_leave(c, 0); return rc; }
    wap_rights(c, &r);
    wap_new(o, id); const uint64_t at = pb_open(o, 12); pb_num(o, 1, (uint64_t)c->user); pb_str(o, 2, c->now.name); pb_str(o, 3, (const char *)r.p); if (c->must) pb_num(o, 4, 1); if (c->now.manage) pb_num(o, 5, 1); if (c->now.idle_ms) pb_num(o, 6, (uint64_t)c->now.idle_ms); pb_shut(o, at);
    (void)wap_out(c, o, 1); free(r.p); return VU_OK;
}
/* kind 12: name and password, 13: the old and the new password, 14: out */
static int wap_sign(WapConn *c, WJBuf *o, uint64_t id, int kind, PbIn r, char *err, size_t errlen) {
    VucStore *u = c->a->o->users; char *a = NULL, *b = NULL; int bad = 0, rc = VU_OK;
    if (!u) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "nobody signs in here: there is no file of users");
    if (kind == 14) { wap_leave(c, 1); (void)wap_done(c, o, id, 0, NULL); return VU_OK; }
    while (pb_next(&r)) { if (r.f == 1) { wap_wipe(a); bad |= !(a = wap_text(&r)); } else if (r.f == 2) { wap_wipe(b); bad |= !(b = wap_text(&r)); } }
    if (bad || r.bad || !a || !b) rc = vu_fail(err, errlen, VU_E_ARG, "a broken question");
    else if (kind == 12 && c->user) rc = vu_fail(err, errlen, VU_E_ARG, "somebody is signed in: sign out first");
    else if (kind == 13 && !c->user) rc = vu_fail(err, errlen, VU_E_PERM, "sign in first");
    else {
        int64_t who = 0; int how = VUC_IN;
        rc = kind == 12 ? vuc_login(u, a, b, &who, &how, err, errlen) : vuc_change(u, c->user, a, b, err, errlen);
        if (rc == VU_E_PERM) v9_sleep_ms(500);                        /* only this connection waits */
        if (!rc) { if (kind == 12) { c->user = who; c->must = how == VUC_IN_CHANGE; } else c->must = 0; }
    }
    wap_wipe(a); wap_wipe(b);
    return rc ? rc : wap_me(c, o, id, err, errlen);
}
/* kind 15: where the browser has to go to sign in at a provider, 16: has it come back? Nobody can finish it but the connection that began it */
static int wap_oauth(WapConn *c, WJBuf *o, uint64_t id, int kind, PbIn r, char *err, size_t errlen) {
    Wap *a = c->a; VucStore *u = a->o->users; VucProvider v; char *name = NULL, *url = NULL, back[80]; int bad = 0, link = 0, rc;
    if (!u) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "nobody signs in here: there is no file of users");
    if (c->say) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "a provider sends its answer to a browser: sign in with name and password here, or start vcol app --tab");
    memset(&v, 0, sizeof v);
    if (kind == 15) {
        while (pb_next(&r)) { if (r.f == 1) { free(name); bad |= !(name = wap_text(&r)); } else if (r.f == 2) link = r.v != 0; }
        if (bad || r.bad || !name) rc = vu_fail(err, errlen, VU_E_ARG, "a broken question");
        else if (link && (!c->user || c->must)) rc = vu_fail(err, errlen, VU_E_PERM, "sign in first");
        else if (!link && c->user) rc = vu_fail(err, errlen, VU_E_ARG, "somebody is signed in: sign out first");
        else {
            wap_away_end(c); snprintf(back, sizeof back, "%s/oauth", a->origin);
            if (!(rc = vuc_provider(u, name, 0, &v, err, errlen))) rc = voa_begin(&v, back, &c->flow, &url, err, errlen);
        }
        if (rc) voa_end(&c->flow);
        else {
            c->link = link; c->flow_until = sys_mono_ms() + WAP_AWAY_MS;
            pthread_mutex_lock(&a->mu); memcpy(a->away[c->slot].state, c->flow.state, 65); pthread_mutex_unlock(&a->mu);
            wap_new(o, id); const uint64_t at = pb_open(o, 14); pb_str(o, 1, url); pb_shut(o, at); (void)wap_out(c, o, 1);
        }
        OPENSSL_cleanse(&v, sizeof v); wap_wipe(url); free(name);
        return rc;
    }
    if (!c->flow_until) return vu_fail(err, errlen, VU_E_NOTFOUND, "no sign-in at a provider has begun");
    char *code, *iss, subject[256]; int no;
    pthread_mutex_lock(&a->mu);
    code = a->away[c->slot].code; iss = a->away[c->slot].iss; no = a->away[c->slot].no; a->away[c->slot].code = a->away[c->slot].iss = NULL;
    pthread_mutex_unlock(&a->mu);
    if (!code && !no) {
        if (sys_mono_ms() < c->flow_until) { (void)wap_done(c, o, id, 0, NULL); return VU_OK; }
        wap_away_end(c); return vu_fail(err, errlen, VU_E_IO, "the provider was not answered in time: start again");
    }
    if (no) rc = vu_fail(err, errlen, VU_E_PERM, "the provider did not sign you in");
    else if (!(rc = vuc_provider(u, c->flow.provider, 0, &v, err, errlen))) {
        if (iss && strcmp(iss, v.issuer)) rc = vu_fail(err, errlen, VU_E_PERM, "the answer is of another provider");
        else rc = voa_finish(&v, &c->flow, code, subject, err, errlen);
    }
    link = c->link;
    wap_wipe(code); free(iss); wap_away_end(c);                     /* a code counts once */
    if (!rc && link) {
        VucSet s = {.status = -1, .must_change = -1}; s.oauth_issuer = v.issuer; s.oauth_subject = subject;
        rc = !c->user || wap_renew(c, err, errlen) ? vu_fail(err, errlen, VU_E_PERM, "sign in first") : vuc_set(u, c->user, &s, NULL, err, errlen);
    } else if (!rc) { int64_t who = 0; if (!(rc = vuc_login_oauth(u, v.issuer, subject, &who, err, errlen))) { c->user = who; c->must = 0; } }
    if (rc == VU_E_PERM) v9_sleep_ms(500);
    OPENSSL_cleanse(&v, sizeof v);
    return rc ? rc : wap_me(c, o, id, err, errlen);
}
/* before every other question. The rights are asked for anew each time */
static int wap_allowed(WapConn *c, int manage, char *err, size_t errlen) {
    int rc;
    if (!c->a->o->users) return manage ? vu_fail(err, errlen, VU_E_UNSUPPORTED, "there is no file of users") : VU_OK;
    if (!c->user) return vu_fail(err, errlen, VU_E_PERM, "sign in first");
    if ((rc = wap_renew(c, err, errlen))) return rc;
    if (c->must) return vu_fail(err, errlen, VU_E_PERM, "the password has to be changed first");
    if (manage ? !c->now.manage : !c->now.some) return vu_fail(err, errlen, VU_E_PERM, manage ? "this user may not manage the users" : "this user has no rights yet");
    return VU_OK;
}
/* kind 17: all users, 18: one is made or changed, 19: one goes. Who does it has the right users. It cannot be taken from oneself, so somebody always has it */
static int wap_users(WapConn *c, WJBuf *o, uint64_t id, int kind, PbIn r, char *err, size_t errlen) {
    VucStore *u = c->a->o->users; int rc = VU_OK;
    if (kind == 17) {
        WJBuf j = {NULL, 0, 0};
        vu_s(&j, "{\"folders\":["); for (uint32_t k = 0; k < c->a->nfolder; k++) { if (k) vu_s(&j, ","); vu_q(&j, c->a->folder[k].root); }      /* permissions name whole paths, so who gives them has to know these */
        vu_s(&j, "],\"users\":");
        if (!(rc = vuc_list(u, 0, &j, err, errlen))) { vu_s(&j, "}"); (void)wap_done(c, o, id, 0, &j); }
        free(j.p); return rc;
    }
    VucSet s = {.status = -1, .must_change = -1}; char *t[12] = {NULL}; int64_t idx = 0, made = 0; int bad = 0; uint32_t bits = 0;
    while (pb_next(&r)) {
        if (r.f == 1 && r.w == 0) idx = (int64_t)r.v;
        else if (kind != 18) continue;
        else if (r.f == 7 && r.w == 0) s.status = r.v == 1 ? VUC_ACTIVE : VUC_OFF;
        else if (r.f == 8 && r.w == 0) s.must_change = r.v != 0;
        else if (r.f >= 2 && r.f <= 11 && r.f != 7 && r.f != 8) { wap_wipe(t[r.f]); bad |= !(t[r.f] = wap_text(&r)); }
    }
    s.name = t[2]; s.email = t[3]; s.password = t[4]; s.permissions = t[5]; s.policies = t[6]; s.oauth_issuer = t[9]; s.oauth_subject = t[10]; s.net_key = t[11];
    if (bad || r.bad || idx < 0 || (kind == 19 && !idx)) rc = vu_fail(err, errlen, VU_E_ARG, "a broken question");
    else if (idx == c->user && (kind == 19 || s.status == VUC_OFF || (s.permissions && !vuc_rights(s.permissions, &bits, NULL, err, errlen) && !(bits & RG_USERS)))) rc = vu_fail(err, errlen, VU_E_PERM, "not the own account: another user who may manage users can do that");
    else rc = kind == 19 ? vuc_remove(u, idx, err, errlen) : vuc_set(u, idx, &s, &made, err, errlen);
    for (int k = 0; k < 12; k++) wap_wipe(t[k]);
    if (!rc) (void)wap_done(c, o, id, idx ? idx : made, NULL);
    return rc;
}
/* is this question about a server? */
static int wap_is_far(WapConn *c, uint32_t kind, PbIn r) {
    if (kind == 25 || kind == 26) return 1;
    if (kind == 5 || kind == 9 || kind == 23 || kind == 24) return 0;
    uint64_t no = 0; while (pb_next(&r)) if (r.f == 1 && !r.w) no = r.v;
    if (kind == 3 || kind == 4) return no >= WAP_FAR;
    const WapFile *f = wap_of(c, no); return f && f->line;
}
/* may this user have such long work? What is done in the database is asked by the engine; here: files that it writes, and which of them are encrypted */
static int wap_work_may(WapConn *c, WapFile *f, PbIn r, char *err, size_t errlen) {
    VucStore *u = c->a->o->users; char *what = NULL, *rel = NULL, *path = NULL; uint64_t folder = 0; int bad = 0, rc = VU_OK; uint32_t whole = 0; if (!u) return VU_OK;
    while (pb_next(&r)) { if (r.f == 2) { free(what); bad |= !(what = wap_text(&r)); } else if (r.f == 5) folder = r.v; else if (r.f == 6) { free(rel); bad |= !(rel = wap_text(&r)); } }
    if (bad || r.bad || !what) rc = vu_fail(err, errlen, VU_E_ARG, "a broken question");
    else if (strcmp(what, "export") && strcmp(what, "backup")) {}
    else if (!rel || !*rel || folder >= c->a->nfolder) rc = vu_fail(err, errlen, VU_E_ARG, "under which name?");
    else if (!(rc = vso_path(c->a->folder[folder].root, rel, strlen(rel), 1, &path, err, errlen))) {
        const int there = vu_exists(path); (void)rg_text_on(c->now.permissions, path, 0, &whole);
        if (!(whole & RG_CREATE)) rc = vu_fail(err, errlen, VU_E_PERM, "this user has no right to create files there");
        else if (there && !(whole & RG_DROP)) rc = vu_fail(err, errlen, VU_E_PERM, "%s: it exists already, and this user has no right to drop it", rel);
        else if (!there && !f->line && vso_ends(path, strlen(path), ".vcol")) rc = vuc_guard(u, path, vfi_guarded(f->path), err, errlen);
    }
    free(what); free(rel); free(path); return rc;
}
/* long work whose page has gone: may its user still? With other rights, or none, it ends */
static void wap_left_see(Wap *a) {
    VucNow *n = (VucNow *)edit_xcalloc(sizeof *n); char e[300];
    pthread_mutex_lock(&a->mu);
    for (WapFile *f = a->left; f; f = f->next) {
        if (!f->given || f->left == 2) continue;
        const int rc = vuc_now(a->o->users, f->user, n, e, sizeof e);
        if (rc == VU_E_BUSY || (!rc && !strncmp(n->permissions, f->given, strlen(n->permissions)) && (!f->given[strlen(n->permissions)] || f->folder == WAP_DROP))) continue;
        pthread_mutex_lock(&f->mu); f->left = 2; __atomic_store_n(&f->lane[2].stop, 1, __ATOMIC_RELEASE); pthread_mutex_unlock(&f->mu);
    }
    pthread_mutex_unlock(&a->mu); free(n);
}
/* they count for everybody who has the file open, so whoever only signs in to this service looks and does not change them, unless they may manage it */
static int wap_autosave(WapConn *c, WapFile *f, PbIn r, WJBuf *out, char *err, size_t errlen) {
    char *json = NULL; int bad = 0, rc = VU_OK; WJBuf q = {NULL, 0, 0};
    while (pb_next(&r)) if (r.f == 2 && r.w == 2) { free(json); bad |= !(json = wap_text(&r)); }
    LpOpt p; const char *s = json ? json : "{\"do\":\"show\"}";
    if (bad || r.bad) rc = vu_fail(err, errlen, VU_E_ARG, "a broken question");
    else if (!(rc = lp_open(&p, s, strlen(s), " do after_ms every_ms ", err, errlen))) {
        const char *what = lp_text(&p, "do");
        if (p.rc) rc = p.rc;
        else if (c->a->o->users && !c->now.manage && (!what || strcmp(what, "show"))) rc = vu_fail(err, errlen, VU_E_PERM, "these times count for everybody who has the file open: only who may manage the users changes them");
        else if (what && strcmp(what, "show") && (rc = wap_pc_change(c->a, f->line ? 0 : f->folder, f->path, err, errlen))) {}
        else { size_t n = strlen(s); while (n && s[n - 1] != '}') n--; wjb_put(&q, s, n ? n - 1 : 0); vu_s(&q, p.d.node[p.x].n ? ",\"path\":" : "\"path\":"); wj_quote((const uint8_t *)f->path, strlen(f->path), 0, &q); vu_s(&q, "}"); rc = vcol_autosave((const char *)q.p, q.n, out, err, errlen);
            uint64_t at = 0; while (!rc && at + 8 < out->n && memcmp(out->p + at, ",\"path\":", 8)) at++;      /* where the file lies here is no business of the page */
            if (!rc && at + 8 < out->n) { out->n = at; vu_s(out, "}"); } }
    }
    if (!(bad || r.bad)) lp_close(&p);
    free(q.p); free(json); return rc;
}
/* 0: go on */
static int wap_ask(WapConn *c, const WJBuf *q, WJBuf *o, int *known) {
    uint64_t id = 0; uint32_t kind = 0; const uint8_t *p = NULL; uint64_t n = 0; char err[600] = "", why[200]; int rc = VU_OK, quiet = 0;
    const int seen = vcol_safe_wire_ask(q->p, q->n, c->l ? 2 : *known, &id, why, sizeof why);      /* before anything here reads it */
    if (seen < 0) return -1;
    if (seen) { rc = seen == 2 ? vu_fail(err, sizeof err, VU_E_UNSUPPORTED, "%s", why) : vu_fail(err, sizeof err, VU_E_ARG, "a broken question: %s", why); return wap_fail(c, o, id, rc, err); }
    PbIn r = pb_in(q->p, q->n);
    while (pb_next(&r)) { if (r.f == 1 && r.w == 0) id = r.v; else if (r.f == 30 && r.w == 0) quiet = r.v != 0; else if (r.w == 2 && r.f > 1) { kind = r.f; p = r.s; n = r.v; } }
    if (r.bad || !id || (!*known && kind != 2)) return -1;
    if (c->a->desk) __atomic_store_n(&c->a->pc_who, !c->a->o->users || (c->user && !c->must && c->now.manage), __ATOMIC_RELEASE);
    if (!*known) { *known = wap_hello(c, o, id, pb_in(p, n)); return *known ? 0 : -1; }
    if (!quiet) c->asked = sys_mono_ms();                             /* the page did not ask by itself: somebody is there */
    if (kind >= 12 && kind <= 14) { rc = wap_sign(c, o, id, (int)kind, pb_in(p, n), err, sizeof err); return rc ? wap_fail(c, o, id, rc, err) : 0; }
    if (kind == 15 || kind == 16) { rc = wap_oauth(c, o, id, (int)kind, pb_in(p, n), err, sizeof err); return rc ? wap_fail(c, o, id, rc, err) : 0; }
    if (kind != 5 && kind != 9 && (rc = wap_allowed(c, kind >= 17 && kind <= 19, err, sizeof err))) return wap_fail(c, o, id, rc, err);      /* closing and stopping are always right */
    if (kind >= 17 && kind <= 19) { rc = wap_users(c, o, id, (int)kind, pb_in(p, n), err, sizeof err); return rc ? wap_fail(c, o, id, rc, err) : 0; }
    if (kind >= 33 && kind <= 38) { rc = wap_view(c, id, kind, p, n, err, sizeof err); return rc ? wap_fail(c, o, id, rc, err) : 0; }      /* view.c */
    if (kind == 39 && !c->l) { WJBuf j = {NULL, 0, 0}; if (!(rc = wap_last(c, pb_in(p, n), &j, err, sizeof err))) { const int gone = wap_done(c, o, id, 0, &j); free(j.p); return gone; } return wap_fail(c, o, id, rc, err); }
    PbIn in = pb_in(p, n); uint64_t no = 0, change = 0, one = 0;
    if (!c->l) wap_far_sweep(c);
    if (!c->l && wap_is_far(c, kind, in) && (rc = vcol_utility("network", err, sizeof err))) return wap_fail(c, o, id, rc, err);
    if (c->a->o->users && !c->now.manage && wap_is_far(c, kind, in)) { char e[] = "servers are only for who may manage the users: the keys to them belong to this account"; return wap_fail(c, o, id, VU_E_PERM, e); }
    if (kind != 3 && kind != 4 && kind != 25 && kind != 26 && kind != 28) { while (pb_next(&in)) { if (in.f == 1) no = in.v; if (in.f == 2) one = in.v; if ((kind == 6 && in.f == 4) || (kind == 10 && in.f == 5)) change = in.v; } if (kind == 29) change = one == 2 || one == 3; if (kind == 31) change = one != 5; if (kind == 32) change = 0; if (in.bad) rc = vu_fail(err, sizeof err, VU_E_ARG, "a broken question"); }
    WapFile *f = kind == 9 || kind == 24 || (kind > 24 && kind != 29 && kind != 31 && kind != 32) ? NULL : wap_of(c, no);
    if (!rc && c->l) rc = wap_host_may(c, kind, change != 0, one, pb_in(p, n), err, sizeof err);
    if (!rc && !c->l && f && !f->line && wap_is_pc(f->folder) && wap_changes(kind, change != 0, one, pb_in(p, n))) rc = wap_pc_change(c->a, f->folder, f->path, err, sizeof err);
    if (!rc && !c->l && wap_far(c, q, id, kind, pb_in(p, n), f, change != 0, &rc, o, err, sizeof err)) {}
    else if (rc) {}
    else if (kind == 3) rc = wap_list(c, o, id, pb_in(p, n), err, sizeof err);
    else if (kind == 4) rc = wap_begin(c, o, id, pb_in(p, n), err, sizeof err);
    else if (kind == 28 && c->l) return wap_ended(c, o, id, pb_in(p, n));
    else if (kind == 9) { wap_cancel(c, no); wap_view_cancel(c, no); return wap_done(c, o, id, 0, NULL); }
    else if (kind == 23) return wap_works(c, o, id);
    else if (kind == 24) rc = wap_follow(c, no, id, err, sizeof err);
    else if (kind < 5 || (kind > 11 && (kind < 20 || kind > 24) && kind != 29 && kind != 31 && kind != 32)) rc = vu_fail(err, sizeof err, VU_E_UNSUPPORTED, "this service does not know such a question");
    else if (!f && __atomic_load_n(&c->cuts, __ATOMIC_ACQUIRE) && no && no <= c->last) return wap_cut(c, o, id, 2, "the connection to the server broke");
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
    } else if (c->a->o->users && !f->line && (rc = vuc_guard(c->a->o->users, f->path, 0, err, sizeof err))) {}
    else if (kind == 32) { WJBuf said = {NULL, 0, 0}; if (!(rc = wap_autosave(c, f, pb_in(p, n), &said, err, sizeof err))) { const int gone = wap_done(c, o, id, 0, &said); free(said.p); return gone; } free(said.p); }
    else if (kind == 22 && (rc = wap_work_may(c, f, pb_in(p, n), err, sizeof err))) {}
    else if ((kind == 20 || kind == 21) && f->cap && !(f->cap->any & ~(uint32_t)RG_SELECT)) rc = vu_fail(err, sizeof err, VU_E_PERM, "this user may only read in this file");
    else if (kind == 20) { WJBuf had = {NULL, 0, 0}; const int64_t k = wap_take(f, pb_in(p, n), &had, err, sizeof err); if (k >= 0) { const int gone = wap_done(c, o, id, k, &had); free(had.p); return gone; } rc = (int)k; }
    else if (kind == 21) { if (!(rc = wap_part(f, pb_in(p, n), err, sizeof err))) return wap_done(c, o, id, 0, NULL); }
    else if (kind == 22) { WapWork *w = wap_work_new(f, id, pb_in(p, n)); if ((rc = wap_give(f, 2, id, 22, p, n, w, err, sizeof err))) wap_work_drop(c->a, w); }
    else if (kind == 10 && change && one == VDB_DO_LOGIN && (rc = wap_give(f, 2, 0, 10, p, n, NULL, err, sizeof err))) {}      /* the long work has the same rights */
    else { if (c->l && change) wap_end_new(f, id); rc = wap_give(f, change != 0, id, (int)kind, p, n, NULL, err, sizeof err); if (rc && c->l && change) { o->n = 0; wap_end_is(f, id, o, 1, 0); } }
    return rc ? wap_fail(c, o, id, rc, err) : 0;
}

/* ---- pages */
static const char wap_back[] = "<!doctype html><html lang=en><meta charset=utf-8><title>Vcol</title><link rel=stylesheet href=/app.css><p>You can close this window and go back to Vcol.</p></html>";
static char *wap_param(const char *q, const char *name) {             /* of an address; NULL: not there, twice, or no text */
    const size_t n = strlen(name); char *out = NULL;
    for (; *q; q += strcspn(q, "&"), q += *q == '&') {
        if (strncmp(q, name, n) || q[n] != '=') continue;
        if (out) { wap_wipe(out); return NULL; }
        const char *p = q + n + 1; const size_t m = strcspn(p, "&"); char *t = out = (char *)edit_xmalloc(m + 1);
        for (size_t k = 0; k < m; k++) {
            unsigned v = (uint8_t)p[k];
            if (p[k] == '+') v = ' '; else if (p[k] == '%') { if (m - k < 3 || !isxdigit((unsigned char)p[k + 1]) || !isxdigit((unsigned char)p[k + 2]) || sscanf(p + k + 1, "%2x", &v) != 1 || !v) { free(out); return NULL; } k += 2; }
            *t++ = (char)v;
        }
        *t = 0;
    }
    return out;
}
/* the browser comes back from a provider. What it brings counts only for the page that has begun with this state */
static int wap_came_back(Wap *a, const char *q) {
    char *state = wap_param(q, "state"), *code = wap_param(q, "code"), *iss = wap_param(q, "iss"); int ok = 0;
    pthread_mutex_lock(&a->mu);
    for (int k = 0; k < WAP_CONNS && state; k++) if (!ok && wap_same(a->away[k].state, (const uint8_t *)state, strlen(state)) && !a->away[k].code && !a->away[k].no) {
        ok = 1; if (code && *code) { a->away[k].code = code; a->away[k].iss = iss; code = iss = NULL; } else a->away[k].no = 1;
    }
    pthread_mutex_unlock(&a->mu);
    wap_wipe(state); wap_wipe(code); free(iss);
    return ok;
}
static void wap_hex(char *to, size_t n) { uint8_t r[32]; if (v9_random_bytes(r, n)) memset(r, 0, sizeof r), *to = 0; else for (size_t k = 0; k < n; k++) sprintf(to + 2 * k, "%02x", r[k]); }
/* the pages of one app; of NULL: the databases. NULL: there are none */
static const WapPage *wap_app(const char *of, size_t *n) {
    if (!of) { *n = WAP_NPAGES; return wap_pages; }
#ifdef WAP_NAPPS
    for (size_t k = 0; k < WAP_NAPPS; k++) if (!strcmp(of, wap_apps[k].of)) { *n = wap_apps[k].n; return wap_apps[k].pages; }
#endif
    *n = 0; return NULL;
}
int wap_real(const char *of) { size_t n; return of ? wap_app(of, &n) != NULL : WAP_REAL; }
static int wap_text_page(VcolDoorPage *o, int code, const char *text) { o->kind = "text/plain; charset=utf-8"; snprintf(o->text, sizeof o->text, "%s", text); return code; }

/* ---- what is behind the door (door.h) */
static int wap_get(void *ctx, const char *path, int origin, VcolDoorPage *o) {
    Wap *a = (Wap *)ctx;
    if (!strncmp(path, "/again/", 7) && !origin) {                    /* vcol app was started once more: a new code for the page that it opens */
        char code[33]; pthread_mutex_lock(&a->mu); const int ok = a->door && wap_same(a->again, (const uint8_t *)path + 7, strlen(path + 7));
        if (ok) { wap_hex(a->code, 16); a->code_until = *a->code ? sys_mono_ms() + 30000 : 0; }
        memcpy(code, a->code, sizeof code); pthread_mutex_unlock(&a->mu);
        return ok && *code ? wap_text_page(o, 200, code) : wap_text_page(o, 403, "no\n");
    }
    if (!strncmp(path, "/oauth?", 7)) {
        if (!wap_came_back(a, path + 7)) return wap_text_page(o, 404, "nobody waits for this here\n");
        o->kind = "text/html; charset=utf-8"; o->body = (const uint8_t *)wap_back; o->n = sizeof wap_back - 1; return 200;
    }
    size_t n; const WapPage *own = wap_app(a->o->of, &n);
    for (size_t k = 0; k < n; k++) if (!strcmp(path, own[k].path)) { o->kind = own[k].type; o->body = own[k].p; o->n = own[k].n; o->gzip = own[k].gz; return 200; }
    return wap_text_page(o, 404, "nothing here\n");
}
static void *wap_come(void *ctx, const VcolDoorLine *line) {
    Wap *a = (Wap *)ctx; WapConn *c = (WapConn *)calloc(1, sizeof *c); if (!c) return NULL;
    pthread_mutex_lock(&a->mu);
    const int ok = a->n < WAP_CONNS && !a->closing;
    if (ok) { while (a->on[c->slot]) c->slot++; a->on[c->slot] = 1; a->n++; }
    pthread_mutex_unlock(&a->mu);
    if (!ok) { free(c); return NULL; }
    c->a = a; c->fd = VSO_NOFD; c->out = line; return c;
}
static void wap_waited(void *guest) { WapConn *c = (WapConn *)guest; if (c->known) wap_stay(c, &c->o); }
static int wap_asked(void *guest, uint8_t *p, uint64_t n) {
    WapConn *c = (WapConn *)guest; Wap *a = c->a; const WJBuf in = {p, n, n}; const int was = c->known;
    wap_waited(c);
    const int bad = wap_ask(c, &in, &c->o, &c->known);
    if (!was && c->known) { pthread_mutex_lock(&a->mu); a->pages++; pthread_mutex_unlock(&a->mu); }
    OPENSSL_cleanse(p, (size_t)n);
    return bad ? 1008 : 0;
}
static void wap_gone(void *guest) {
    WapConn *c = (WapConn *)guest; Wap *a = c->a;
    __atomic_store_n(&c->broken, 1, __ATOMIC_RELEASE);                /* nobody writes there any more */
    wap_leave(c, 1);
    free(c->o.p);
    OPENSSL_thread_stop();                                            /* what it keeps for this thread: once the last one has said that it is gone, the program may end */
    pthread_mutex_lock(&a->mu);
    if (c->known && !--a->pages) a->alone = sys_mono_ms();
    a->on[c->slot] = 0; a->n--;
    pthread_cond_signal(&a->gone);
    pthread_mutex_unlock(&a->mu);
    free(c);
}
/* A service that still has work, or an end that nobody has heard, can be found again by the same person: vcol app for the same folders opens a page of that one. The file lies in a folder that only
 * this account can read, and only as long as no page is there */
static char *wap_door(const Wap *a) {
    char *dir, e[300]; uint8_t h[32]; WJBuf b = {NULL, 0, 0};
    if (vos_dir(VOS_RUN, 1, &dir, e, sizeof e)) return NULL;
    for (uint32_t k = 0; k < a->nfolder; k++) wjb_put(&b, a->folder[k].root, strlen(a->folder[k].root) + 1);
    if (a->o->of) { wjb_put(&b, "of", 3); wjb_put(&b, a->o->of, strlen(a->o->of) + 1); }      /* each app has pages of its own */
    if (a->o->users) wjb_put(&b, "users", 6);                          /* where people sign in and where not are two services */
    SHA256(b.p, (size_t)b.n, h); free(b.p);
    char name[60]; int m = snprintf(name, sizeof name, "app-"); for (int k = 0; k < 16; k++) m += snprintf(name + m, sizeof name - (size_t)m, "%02x", h[k]);
    char *p = vu_path(dir, name); free(dir); return p;
}
static void wap_door_open(Wap *a) {
    char *p = wap_door(a); if (!p) return;
    v9_unlink(p); const int fd = v9_open(p, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600);
    char t[128]; const int n = snprintf(t, sizeof t, "%s\n%s\n", a->host, a->again);
    if (fd < 0) { free(p); return; }
    const int bad = wall(fd, t, (uint64_t)n, 0); v9_close_fd(fd);
    if (bad) { v9_unlink(p); free(p); } else a->door = p;
}
static void wap_door_shut(Wap *a) { if (a->door) { v9_unlink(a->door); free(a->door); a->door = NULL; } }
/* 1: a service for these folders is there still, at: the address of a new page of it */
static int wap_knock(const Wap *a, char *at, size_t room) {
    char *p = wap_door(a), t[200] = "", host[40], again[70], e[300], q[300]; int ok = 0; VsoFd fd;
    FILE *f = p ? v9_fopen(p, "rb") : NULL;
    if (f) { const size_t n = fread(t, 1, sizeof t - 1, f); t[n] = 0; fclose(f); }
    if (f && sscanf(t, "%39s %69s", host, again) == 2 && strlen(again) == 64 && !strncmp(host, "127.0.0.1:", 10)) {
        if (!vso_tcp_connect(host, sys_mono_ms() + 3000, &fd, e, sizeof e)) {
            const int n = snprintf(q, sizeof q, "GET /again/%s HTTP/1.1\r\nHost: %s\r\n\r\n", again, host); size_t got = 0; char b[2000]; int64_t k;
            if (!vso_tcp_write(fd, q, (size_t)n, 3000)) while (got < sizeof b - 1 && (k = vso_tcp_read(fd, b + got, sizeof b - 1 - got, sys_mono_ms() + 3000)) > 0) got += (size_t)k;
            b[got] = 0; const char *c = strstr(b, "\r\n\r\n");
            if (!strncmp(b, "HTTP/1.1 200", 12) && c && strlen(c + 4) == 32 && strspn(c + 4, "0123456789abcdef") == 32) { snprintf(at, room, "http://%s/#%s", host, c + 4); ok = 1; }
            vso_fd_close(fd);
        }
        if (!ok) v9_unlink(p);                                        /* of one that was killed */
    }
    free(p); return ok;
}
/* one more folder; *no: which. The room for it is there already, so whoever reads the others meanwhile is not disturbed */
static int wap_folder(Wap *a, const char *path, uint32_t *no, char *err, size_t errlen) {
    char full[PATH_MAX]; V9Stat st;
    if (!v9_realpath(path, full) || v9_stat(full, &st)) return VU_SYS(path);
#ifdef _WIN32
    for (char *p = full; *p; p++) if (*p == '\\') *p = '/';
#endif
    for (size_t z = strlen(full); z > 1 && full[z - 1] == '/'; z--) full[z - 1] = 0;
    if (!V9_ISDIR(st.st_mode)) return vu_fail(err, errlen, VU_E_ARG, "%s: not a folder", path);
    int disk = !strcmp(full, "/");
#ifdef _WIN32
    disk |= full[0] && full[1] == ':' && !full[2];                    /* C:/ without its stroke */
#endif
    if (disk) return vu_fail(err, errlen, VU_E_ARG, "not the whole disk: name a folder");
    const char *s = strrchr(full, '/'); const uint32_t n = a->nfolder; s = s ? s + 1 : full;
    if (no) for (uint32_t k = 0; k < n; k++) if (!strcmp(a->folder[k].root, full)) { *no = k; return VU_OK; }
    a->folder[n].root = vu_dup(full, strlen(full)); a->folder[n].name = vk()->utf8((const uint8_t *)s, strlen(s)) ? vu_dup(s, strlen(s)) : vu_dup("folder", 6);
    __atomic_store_n(&a->nfolder, n + 1, __ATOMIC_RELEASE); if (no) *no = n; return VU_OK;
}
static void wap_folders_free(Wap *a) { wdr_end(a); for (uint32_t k = 0; k < a->nfolder; k++) { free(a->folder[k].root); free(a->folder[k].name); } free(a->folder); }
static void wap_ready(Wap *a) { pthread_mutex_init(&a->mu, NULL); pthread_mutex_init(&a->wm, NULL); pthread_mutex_init(&a->em, NULL); pthread_mutex_init(&a->sm, NULL); pthread_cond_init(&a->gone, NULL); pthread_mutex_init(&a->mm, NULL); pthread_cond_init(&a->mcond, NULL); }
static void wap_over(Wap *a) {                                         /* closing is set, and nobody new comes */
    pthread_mutex_lock(&a->mu);
    wap_left_stop(a);
    while (a->n || a->left) pthread_cond_wait(&a->gone, &a->mu);      /* a change that has begun is finished; long work ends */
    wap_door_shut(a);
    pthread_mutex_unlock(&a->mu);
    while (a->work) wap_work_drop(a, a->work);
    wap_mounts_end(a); wap_servers_free(a); wap_give_back(a);
}
/* At the start, before anything is used: every link of addon.json and every hash, checked at once (.dmp/design/install-folder.md 4b). Each one that would not start is told in a line; nothing is
 * started or changed here. The pages do not show it yet (app.proto has no message for it): it is told where the program tells its notes, and written into the log */
static void wap_addons_check(const WapServe *o) {
    char e[512] = "", *out = NULL;
    if (vcol_addons_ready(e, sizeof e) || vcol_addon_sync(6, NULL, &out, e, sizeof e) || !out) { vcol_addon_free(out); return; }
    WJDoc d; wj_init(&d);
    const int64_t x = wj_parse(&d, (const uint8_t *)out, strlen(out));
    if (x >= 0 && d.node[x].t == WJ_ARR && d.node[x].n) {
        uint64_t c = (uint64_t)x + 1;
        for (uint64_t k = 0, n = d.node[x].n; k < n; k++, c = wj_next(&d, c)) {
            const int64_t nm = ov_get(&d, (int64_t)c, "name"), why = ov_get(&d, (int64_t)c, "why");
            char line[1400];
            snprintf(line, sizeof line, "add-on %.*s does not start: %.*s",
                nm >= 0 && d.node[nm].t == WJ_STR ? (int)d.node[nm].v.s.b : 1, nm >= 0 && d.node[nm].t == WJ_STR ? (const char *)d.text + d.node[nm].v.s.a : "?",
                why >= 0 && d.node[why].t == WJ_STR ? (int)d.node[why].v.s.b : 1, why >= 0 && d.node[why].t == WJ_STR ? (const char *)d.text + d.node[why].v.s.a : "?");
            if (o->said) o->said(o->ctx, line);
            VCOL_LOG_WARN(VCOL_SUB_UTILS, "%s", line);
        }
        if (o->said) o->said(o->ctx, "vcol addon sync asks about each of them");
    }
    wj_free(&d); vcol_addon_free(out);
}
int wap_serve(const WapServe *o, char *err, size_t errlen) {
    VU_ERR; Wap a; VsoFd l[VSO_LISTENS]; uint32_t nl = 0; int rc = VU_OK; char at[128];
    if (!o || !o->nfolder || !o->stop || !o->ready) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    if (!vcol_settings_loaded() && (rc = vcol_settings_start(err, errlen))) return rc;      /* the window of the desktop: vcol has read it already */
    if ((rc = vcol_utility("app", err, errlen))) return rc;
    if (o->of && !wap_real(o->of)) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "this program was built without the pages of the app '%s'", o->of);
    memset(&a, 0, sizeof a); a.o = o; a.folder = (WapFolder *)edit_xcalloc((size_t)o->nfolder * sizeof *a.folder);
    for (uint32_t k = 0; k < o->nfolder && !rc; k++) rc = wap_folder(&a, o->folder[k], NULL, err, errlen);
    if (!rc && wap_knock(&a, at, sizeof at)) {
        if (o->said) o->said(o->ctx, "vcol app is still there for these folders and has work: this is a new page of it");
        o->ready(o->ctx, at);
        wap_folders_free(&a); return VU_OK;
    }
    wap_hex(a.code, 16); wap_hex(a.secret, 32); wap_hex(a.again, 32);
    if (!rc && (!*a.code || !*a.secret || !*a.again)) rc = vu_fail(err, errlen, VU_E_OTHER, "no random numbers");
    snprintf(at, sizeof at, "127.0.0.1:%u", (unsigned)o->port);
    if (!rc) rc = vso_tcp_listen(at, l, &nl, err, errlen);
    if (!rc) {
        struct sockaddr_in s; socklen_t n = sizeof s;
        if (getsockname(l[0], (struct sockaddr *)&s, &n)) rc = vu_fail(err, errlen, VU_E_IO, "no port");
        else snprintf(a.host, sizeof a.host, "127.0.0.1:%u", (unsigned)ntohs(s.sin_port));
    }
    if (!rc) {
        snprintf(a.origin, sizeof a.origin, "http://%s", a.host); snprintf(at, sizeof at, "%s/#%s", a.origin, a.code);
        wap_addons_check(o);
        wap_ready(&a);
        const uint32_t idle = o->idle_ms ? o->idle_ms : 30000;
        a.alone = sys_mono_ms(); a.code_until = a.alone + 30000;
        uint64_t saw = a.alone; (void)vcol_settings_fresh();
        const VcolDoorHouse house = {&a, wap_get, wap_come, wap_asked, wap_waited, wap_gone}; char why[200] = "";
        VcolDoor *door = vcol_door_open((int64_t)l[0], a.host, WAP_ASK, &house, why, sizeof why);
        if (door) o->ready(o->ctx, at); else rc = vu_fail(err, errlen, VU_E_IO, "%s: %s", a.host, why);
        while (door && !__atomic_load_n(o->stop, __ATOMIC_RELAXED)) {
            for (int k = 0; k < 10 && !__atomic_load_n(o->stop, __ATOMIC_RELAXED); k++) v9_sleep_ms(100);
            (void)vcol_settings_fresh();                             /* somebody has changed settings.json: from now on it is so */
            if (o->users && sys_mono_ms() - saw >= WAP_SEE_MS) { saw = sys_mono_ms(); wap_left_see(&a); }
            const int held = wap_mounted(&a), news = wap_work_any(&a);                       /* work that no page listens to, or an end that nobody has heard: that one is kept for longer */
            pthread_mutex_lock(&a.mu); const uint64_t now = sys_mono_ms(); const int nobody = !held && !a.pages && !a.left && now > a.alone + (uint64_t)idle * (news ? 20 : 1) && now > a.code_until;
            if (news && !a.pages && !a.door) wap_door_open(&a); else if (a.door && (!news || a.pages)) wap_door_shut(&a);
            pthread_mutex_unlock(&a.mu);
            if (nobody) break;
        }
        __atomic_store_n(&a.closing, 1, __ATOMIC_RELAXED);
        pthread_mutex_lock(&a.mu); wap_left_stop(&a); pthread_mutex_unlock(&a.mu);
        vcol_door_close(door);
        wap_over(&a);
    } else if (nl) vso_fd_close(l[0]);
    wap_folders_free(&a);
    return rc;
}
#include "desk.c"
#endif
