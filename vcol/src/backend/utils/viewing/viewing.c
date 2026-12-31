/* viewing.c: see viewing.h. Part of vcol.c, which includes it behind utils/viewers/viewers.c (all viewers, and the programs of the user), linker.c (lkf_, lkc_: ways out of a .vcol and back) and utils/nested/nested.c (ns_, nc_: places) */
#include "viewing.h"
#include "../viewers/viewers.h"

#define VWR_MOST 1024
#define VWR_MORE " limit_s format separator header sheet "
#define VWR_OLD_MS (7 * 86400000ll)                                    /* copies of a program that was killed go after so long */
/* in: the copy of a file that lies in another one, when place is given; owed: the copy was saved, and not put back yet */
struct VcolView { pthread_mutex_t mu; int change, owed; char *path, *place; VcolShow *p; LkCopy in; };

/* {"kind","as","sure","program","on","change"} of a file on the disk: what the text viewer finds in it, and what vcol_show_open would do */
static int vwr_look(const char *path, WJBuf *out, char *err, size_t errlen) {
    WJBuf q = {NULL, 0, 0}, a = {NULL, 0, 0}, b = {NULL, 0, 0}; WJDoc d, e; wj_init(&d); wj_init(&e);
    vu_s(&q, "{\"do\":\"kind\",\"path\":"); if (wj_quote((const uint8_t *)path, strlen(path), 0, &q)) { free(q.p); return vu_fail(err, errlen, VU_E_ARG, "the name is no UTF-8"); } vu_s(&q, "}");
    int rc = vcol_text(NULL, (const char *)q.p, q.n, &a, err, errlen); if (!rc) rc = vcol_show(NULL, (const char *)q.p, q.n, &b, err, errlen);
    const int64_t x = rc ? -1 : wj_parse(&d, a.p, a.n), y = rc ? -1 : wj_parse(&e, b.p, b.n);
    if (!rc && (x < 0 || y < 0)) rc = vu_fail(err, errlen, VU_E_OTHER, "an answer is broken");
    if (!rc) {
        static const char *const more[] = {"program", "on", "change"}; const int64_t k = ov_get(&d, x, "kind"), as = ov_get(&d, x, "as"); char *shown = lkc_text(&e, y, "kind"); const int own = ov_is(&d, k, "vcol"), same = shown && ov_is(&d, k, shown), sure = ov_get(&d, x, "sure") >= 0 && d.node[ov_get(&d, x, "sure")].t == WJ_TRUE;
        vu_s(out, "{\"kind\":"); vu_q(out, own ? "vcol" : shown ? shown : "hex"); vu_s(out, ",\"as\":"); if (as < 0 || wj_dump(&d, (uint64_t)as, 0, out)) vu_s(out, "null");
        vu_f(out, ",\"sure\":%s", (own || same ? sure : shown && !strcmp(shown, "media")) ? "true" : "false"); free(shown);
        for (int i = 0; i < 3; i++) { const int64_t v = ov_get(&e, y, more[i]); vu_f(out, ",\"%s\":", more[i]); if (v < 0 || wj_dump(&e, (uint64_t)v, 0, out)) vu_s(out, "null"); }
        vu_s(out, "}");
    }
    wj_free(&d); wj_free(&e); free(q.p); free(a.p); free(b.p); return rc;
}

/* ================================================================ files that lie in others */

/* the table `name` of a file as an address; name NULL: its only one */
static int vwr_table(const char *file, const char *name, char **at, char *err, size_t errlen) {
    if (name) { char *own = NULL; const int rc = ns_step(file, name, at, &own, err, errlen); if (own) { vfi_unmount(own); free(own); } return rc < 0 ? rc : VU_OK; }
    NsTabs l; const NsTab *t = NULL; const int rc = nt_list(file, &l, err, errlen); if (rc) return rc;
    for (uint32_t k = 0; k < l.n && !t; k++) if (!l.t[k].part) t = &l.t[k];
    if (t) *at = nt_at(file, t);
    nt_free(&l); return *at ? VU_OK : vu_fail(err, errlen, VU_E_NOTFOUND, "%s: there is no table in it", file);
}
static int vwr_from(const char *path, const char *place, LkFrom *f, char *err, size_t errlen) {
    uint8_t use = 0; int locked = 0, rc; memset(f, 0, sizeof *f); f->row = -1;
    char *real = mde_real(path); if (!real) return VU_SYS(path);
    if (!*place) rc = vu_fail(err, errlen, VU_E_ARG, "%s: which file in it?", path);
    else if (!(rc = ns_use(real, &use, &locked, err, errlen))) {
        if (locked) rc = vu_fail(err, errlen, VU_E_PERM, "%s is encrypted: open it with its key first", path);
        else if (use == 6) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s is a package: unpack it first (vcol pkg unpack)", path);
        else if (use == 5) f->kind = 'a';
        else if (ns_is_fs(real, use)) f->kind = 'd';
        else {
            NsCell c; if (!(rc = nc_find(real, place, &c, err, errlen))) {
                uint32_t n = 0; const uint8_t *name = w5set_col_name(c.s, c.col, &n); f->kind = 't'; f->row = (int64_t)c.row; f->column = vu_dup(name, n);
                rc = vwr_table(real, c.table, &f->file, err, errlen); nc_free(&c);
            }
        }
    }
    if (!rc && f->kind != 't') { f->in = f->kind == 'd' && *place != '/' ? vu_join("/", place) : vu_dup(place, strlen(place)); f->file = real; real = NULL; }
    free(real); if (rc) lkf_free(f);
    return rc;
}
int vcol_view_place(const char *path, const char *place, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; LkFrom f; if (!path || !place || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    const int rc = vwr_from(path, place, &f, err, errlen); if (rc) return rc;
    vu_s(out, f.kind == 't' ? "\"file\":" : f.kind == 'a' ? "\"archive\":" : "\"disk\":"); wj_quote((const uint8_t *)f.file, strlen(f.file), 0, out);
    if (f.kind == 't') { vu_s(out, ",\"column\":"); wj_quote((const uint8_t *)f.column, strlen(f.column), 0, out); vu_f(out, ",\"row\":%lld", (long long)f.row); } else { vu_s(out, ",\"entry\":"); wj_quote((const uint8_t *)f.in, strlen(f.in), 0, out); }
    lkf_free(&f); return VU_OK;
}
static int vwr_home(char **out, char *err, size_t errlen) {            /* the private folder of the copies. What a killed program left there goes when it is old */
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER; static int swept; char *c = NULL, **name = NULL; const int rc = vos_dir(VOS_CACHE, 1, &c, err, errlen); if (rc) return rc;
    *out = vu_path(c, "view"); free(c); if (v9_mkdir_own(*out) && errno != EEXIST) return VU_SYS(*out);
    pthread_mutex_lock(&mu); const int first = !swept; swept = 1; pthread_mutex_unlock(&mu); if (!first) return VU_OK;
    const int64_t n = sys_names(*out, &name);
    for (int64_t k = 0; k < n; k++) {
        V9Stat st; LkCopy o; char no[300]; memset(&o, 0, sizeof o);
        if (strlen(name[k]) == 16 && lkc_id(name[k])) { o.dir = vu_path(*out, name[k]); if (!v9_stat(o.dir, &st) && vu_now_ms() - (int64_t)st.st_mtime * 1000 > VWR_OLD_MS) (void)lkc_drop(&o, no, sizeof no); free(o.dir); }
        free(name[k]);
    }
    if (n >= 0) free(name);
    return VU_OK;
}
static int vwr_out(VcolView *v, char *err, size_t errlen) {            /* the copy */
    LkCopy *c = &v->in; char *home = NULL, *in = NULL; uint8_t r[8]; int fd = -1, rc = vwr_from(v->path, v->place, &c->from, err, errlen); if (rc) return rc;
    if (c->from.kind == 't') { char t[64]; snprintf(t, sizeof t, "row %lld", (long long)c->from.row); c->name = vu_dup(t, strlen(t)); } else c->name = lkn_clean(c->from.in);      /* a cell has no name: what is in it says the kind */
    if (!(rc = vwr_home(&home, err, errlen)) && v9_random_bytes(r, 8)) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes");
    if (!rc) { for (int k = 0; k < 8; k++) snprintf(c->id + 2 * k, 3, "%02x", r[k]); c->dir = vu_path(home, c->id); in = vu_path(c->dir, "files"); c->path = vu_path(in, c->name); if (v9_mkdir_own(c->dir) || v9_mkdir_own(in)) rc = VU_SYS(c->dir); }
    if (!rc && (fd = v9_open(c->path, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, v->change ? 0600 : 0400)) < 0) rc = VU_SYS(c->path);
    if (!rc) { rc = lkf_get(&c->from, fd, c->took, err, errlen); if (v9_close_fd(fd) && !rc) rc = VU_SYS(c->path); }
    free(home); free(in); return rc;
}
static int vwr_same(const VcolView *v, char *err, size_t errlen) {     /* is in the .vcol still what was taken out? */
    uint8_t there[32]; const int rc = lkf_get(&v->in.from, -1, there, err, errlen); if (rc) return rc;
    return memcmp(there, v->in.took, 32) ? vu_fail(err, errlen, VU_E_CONFLICT, "%s: %s is another file by now. 'anyway' puts this one in its place", v->path, v->place) : VU_OK;
}
static int vwr_back(VcolView *v, char *err, size_t errlen) {
    int rc = lkf_put(&v->in.from, v->in.path, err, errlen); if (rc) return rc;
    if (!(rc = lkf_get(&v->in.from, -1, v->in.took, err, errlen))) v->owed = 0;
    return rc;
}

/* ================================================================ one view */

void vcol_view_close(VcolView *v) {
    if (!v) return;
    char no[300]; vcol_show_close(v->p); if (v->in.dir) (void)lkc_drop(&v->in, no, sizeof no);
    lkc_free(&v->in); pthread_mutex_destroy(&v->mu); free(v->path); free(v->place); free(v);
}
const char *vcol_view_kind(const VcolView *v) { return v ? vcol_show_kind(v->p) : ""; }
/* the options for vcol_show_open */
static int vwr_options(const VcolViewOpt *o, WJBuf *t, char *err, size_t errlen) {
    static const char *const key[] = {"kind", "program", "as", "password"}; const char *const val[] = {o->kind, o->program, o->as, o->password}; LpOpt q; int any = 0, rc;
    vu_s(t, "{"); for (int k = 0; k < 4; k++) if (val[k]) { vu_f(t, "%s\"%s\":", any++ ? "," : "", key[k]); if (wj_quote((const uint8_t *)val[k], strlen(val[k]), 0, t)) return vu_fail(err, errlen, VU_E_ARG, "'%s' is no UTF-8", key[k]); }
    if (o->make) vu_s(t, any++ ? ",\"new\":true" : "\"new\":true");
    if (!(rc = lp_open(&q, o->more, o->more ? strlen(o->more) : 0, VWR_MORE, err, errlen)) && q.x >= 0) {
        static const char *const more[] = {"limit_s", "format", "separator", "header", "sheet"};
        for (int k = 0; k < 5; k++) { const int64_t x = ov_get(&q.d, q.x, more[k]); if (x < 0) continue; vu_f(t, "%s\"%s\":", any++ ? "," : "", more[k]); (void)wj_dump(&q.d, (uint64_t)x, 0, t); }
    }
    lp_close(&q); vu_s(t, "}"); return rc;
}
int vcol_view_open(const char *path, const VcolViewOpt *o, VcolView **out, char *err, size_t errlen) {
    VU_ERR; if (!path || !*path || !o || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    *out = NULL; if (o->make && o->place) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "a new file in another one: add it there, then open it");
    WJBuf t = {NULL, 0, 0}; int rc = vwr_options(o, &t, err, errlen);
    VcolView *v = (VcolView *)edit_xcalloc(sizeof *v); pthread_mutex_init(&v->mu, NULL); v->path = vu_dup(path, strlen(path)); v->place = o->place ? vu_dup(o->place, strlen(o->place)) : NULL; v->change = o->change || o->make;
    if (!rc && v->place) rc = vwr_out(v, err, errlen);
    if (!rc) rc = vcol_show_open(v->place ? v->in.path : v->path, v->change, (const char *)t.p, t.n, &v->p, err, errlen);
    if (t.p) OPENSSL_cleanse(t.p, (size_t)t.n);                       /* the password */
    free(t.p);
    const char *is = rc ? "" : vcol_show_kind(v->p);
    if (!rc && o->as && strcmp(is, "text") && strcmp(is, "markdown") && strcmp(is, "data")) rc = vu_fail(err, errlen, VU_E_ARG, "'as' is for texts and tables");
    if (!rc && o->password && strcmp(is, "pdf")) rc = vu_fail(err, errlen, VU_E_ARG, "'password' is for PDF files");
    if (rc) vcol_view_close(v); else *out = v;
    return rc;
}
static int vwr_unsaved(VcolView *v) {                                  /* mu is held */
    static const char q[] = "{\"do\":\"state\"}"; WJBuf o = {NULL, 0, 0}; WJDoc d; char e[300]; int yes = v->owed;
    if (!v->change) return 0;
    wj_init(&d); if (!vcol_show(v->p, q, sizeof q - 1, &o, e, sizeof e)) { const int64_t x = wj_parse(&d, o.p, o.n), c = x < 0 ? -1 : ov_get(&d, x, "changed"); yes |= c >= 0 && d.node[c].t == WJ_TRUE; }
    wj_free(&d); free(o.p); return yes;
}
int vcol_view_unsaved(VcolView *v) { if (!v) return 0; pthread_mutex_lock(&v->mu); const int yes = vwr_unsaved(v); pthread_mutex_unlock(&v->mu); return yes; }
static int vwr_ask(VcolView *v, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {      /* mu is held */
    int save = 0, anyway = 0, rc = VU_OK;
    if (v->place) {
        WJDoc d; wj_init(&d); const int64_t x = wj_parse(&d, (const uint8_t *)ask, n);
        if (x >= 0 && ov_is(&d, ov_get(&d, x, "do"), "save")) {
            const int64_t a = ov_get(&d, x, "anyway"), p = ov_get(&d, x, "path"), b = ov_get(&d, x, "backup"); save = 1; anyway = a >= 0 && d.node[a].t == WJ_TRUE;
            if (p >= 0 && d.node[p].t != WJ_NULL) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "a file that lies in another one is saved where it is: take it out to give it another name");
            else if (b >= 0 && d.node[b].t == WJ_TRUE) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "'backup' is for files on the disk: a .vcol keeps old values by itself (versions)");
        }
        wj_free(&d);
        if (!rc && save && !anyway) rc = vwr_same(v, err, errlen);     /* before anything is written */
        if (rc) return rc;
    }
    const uint64_t had = out->n;
    if ((rc = vcol_show(v->p, ask, n, out, err, errlen)) || !save) return rc;
    v->owed = 1; if ((rc = vwr_back(v, err, errlen))) out->n = had;    /* the copy is there still: `save` once more tries again */
    return rc;
}
int vcol_view_ask(VcolView *v, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; if (!v || !ask || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    pthread_mutex_lock(&v->mu); const int rc = vwr_ask(v, ask, n, out, err, errlen); pthread_mutex_unlock(&v->mu); return rc;
}
int vcol_view_plain(const char *kind, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; if (!kind || !ask || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    if (!strcmp(kind, "markdown")) return vcol_note(NULL, ask, n, out, err, errlen);
    if (!strcmp(kind, "hex")) return vcol_bytes(NULL, ask, n, out, err, errlen);
    if (!strcmp(kind, "text")) return vcol_text(NULL, ask, n, out, err, errlen);
    return vu_fail(err, errlen, VU_E_ARG, "without a file 'kind' is markdown, hex or text");
}

/* ================================================================ with numbers */

/* refs: who works with it now, with vwrs.mu; gone: it is in the list no more, and the last one closes it */
typedef struct VwrOpen { struct VwrOpen *next; uint64_t no; uint32_t refs; int gone; VcolView *v; } VwrOpen;
static struct { pthread_mutex_t mu; VwrOpen *all; uint64_t last; uint32_t n; } vwrs = {PTHREAD_MUTEX_INITIALIZER, NULL, 0, 0};
static VwrOpen *vwr_take(uint64_t no, char *err, size_t errlen) {
    pthread_mutex_lock(&vwrs.mu); VwrOpen *e = vwrs.all; while (e && e->no != no) e = e->next; if (e) e->refs++; pthread_mutex_unlock(&vwrs.mu);
    if (!e) (void)vu_fail(err, errlen, VU_E_NOTFOUND, "view %llu is not open", VU_U(no));
    return e;
}
static void vwr_let(VwrOpen *e) { pthread_mutex_lock(&vwrs.mu); const int last = !--e->refs && e->gone; pthread_mutex_unlock(&vwrs.mu); if (last) { vcol_view_close(e->v); free(e); } }
static int vwr_cut(VwrOpen *e) {                                        /* 0: somebody else has closed it already */
    pthread_mutex_lock(&vwrs.mu); const int mine = !e->gone; if (mine) { VwrOpen **p = &vwrs.all; while (*p != e) p = &(*p)->next; *p = e->next; e->gone = 1; vwrs.n--; } pthread_mutex_unlock(&vwrs.mu); return mine;
}
static int vwrj_kind(LpOpt *q, WJBuf *o) {
    const char *path = lp_text(q, "path"), *place = lp_text(q, "place"); if (q->rc) return q->rc;
    if (!path || !*path) return lp_bad(q, "path", "given");
    if (!place) return vwr_look(path, o, q->err, q->errlen);
    VcolView v; memset(&v, 0, sizeof v); v.path = vu_dup(path, strlen(path)); v.place = vu_dup(place, strlen(place));      /* a copy, looked at and gone again */
    int rc = vwr_out(&v, q->err, q->errlen); if (!rc) rc = vwr_look(v.in.path, o, q->err, q->errlen);
    char no[300]; if (v.in.dir) (void)lkc_drop(&v.in, no, sizeof no);
    lkc_free(&v.in); free(v.path); free(v.place); return rc;
}
static int vwrj_open(LpOpt *q, WJBuf *o) {
    static const char state[] = "{\"do\":\"state\"}"; VcolViewOpt w; VcolView *v = NULL; const char *path = lp_text(q, "path"); memset(&w, 0, sizeof w);
    w.place = lp_text(q, "place"); w.kind = lp_text(q, "kind"); w.program = lp_text(q, "program"); w.as = lp_text(q, "as"); w.password = lp_text(q, "password"); w.change = lp_flag(q, "change"); w.make = lp_flag(q, "new");
    if (q->rc) return q->rc;
    if (!path || !*path) return lp_bad(q, "path", "given");
    pthread_mutex_lock(&vwrs.mu); const int full = vwrs.n >= VWR_MOST; if (!full) vwrs.n++; pthread_mutex_unlock(&vwrs.mu); if (full) return vu_fail(q->err, q->errlen, VU_E_LIMIT, "%u files are open already: close some", VWR_MOST);
    WJBuf s = {NULL, 0, 0}, m = {NULL, 0, 0}; int any = 0; static const char *const more[] = {"limit_s", "format", "separator", "header", "sheet"};
    for (int k = 0; k < 5; k++) { const int64_t x = ov_get(&q->d, q->x, more[k]); if (x >= 0) { vu_f(&m, "%s\"%s\":", any++ ? "," : "{", more[k]); (void)wj_dump(&q->d, (uint64_t)x, 0, &m); } }
    if (any) { vu_s(&m, "}"); wjb_put(&m, "", 1); w.more = (const char *)m.p; }
    int rc = vcol_view_open(path, &w, &v, q->err, q->errlen); free(m.p);
    if (!rc && (rc = vcol_view_ask(v, state, sizeof state - 1, &s, q->err, q->errlen))) vcol_view_close(v);
    VwrOpen *e = rc ? NULL : (VwrOpen *)edit_xcalloc(sizeof *e);
    pthread_mutex_lock(&vwrs.mu); if (e) { e->v = v; e->no = ++vwrs.last; e->next = vwrs.all; vwrs.all = e; vu_f(o, "{\"view\":%llu,\"kind\":\"%s\",\"state\":", VU_U(e->no), vcol_view_kind(v)); } else vwrs.n--; pthread_mutex_unlock(&vwrs.mu);
    if (!rc) { wjb_put(o, s.p, s.n); vu_s(o, "}"); }
    free(s.p); return rc;
}
static int vwrj_ask(LpOpt *q, WJBuf *o) {
    const int64_t no = lp_in(q, q->x, "view", 0, 1, INT64_MAX), x = ov_get(&q->d, q->x, "ask"); const char *kind = lp_text(q, "kind"); WJBuf a = {NULL, 0, 0}; int rc = q->rc; if (rc) return rc;
    if (x < 0 || q->d.node[x].t != WJ_OBJ) return lp_bad(q, "ask", "an object: {\"do\": ..}");
    if ((no != 0) == (kind != NULL)) return vu_fail(q->err, q->errlen, VU_E_ARG, "'view', or 'kind' for what needs no file: one of them");
    if (wj_dump(&q->d, (uint64_t)x, 0, &a)) { free(a.p); return vu_fail(q->err, q->errlen, VU_E_LIMIT, "out of memory"); }
    if (kind) rc = vcol_view_plain(kind, (const char *)a.p, a.n, o, q->err, q->errlen);
    else { VwrOpen *e = vwr_take((uint64_t)no, q->err, q->errlen); if (!e) rc = VU_E_NOTFOUND; else { rc = vcol_view_ask(e->v, (const char *)a.p, a.n, o, q->err, q->errlen); vwr_let(e); } }
    free(a.p); return rc;
}
static int vwrj_close(LpOpt *q, WJBuf *o) {
    const int64_t no = lp_in(q, q->x, "view", 0, 1, INT64_MAX); const int drop = lp_flag(q, "drop"); int rc = q->rc; if (rc) return rc;
    if (!no) return lp_bad(q, "view", "given");
    VwrOpen *e = vwr_take((uint64_t)no, q->err, q->errlen); if (!e) return VU_E_NOTFOUND;
    if (!drop && vcol_view_unsaved(e->v)) rc = vu_fail(q->err, q->errlen, VU_E_CONFLICT, "%s has changes that are not saved. 'drop' throws them away", e->v->path);
    else if (!vwr_cut(e)) rc = vu_fail(q->err, q->errlen, VU_E_NOTFOUND, "view %lld is not open", (long long)no);
    vwr_let(e); if (!rc) vu_f(o, "{\"view\":%lld,\"closed\":true}", (long long)no);
    return rc;
}
static int vwrj_list(WJBuf *o) {
    VwrOpen **l; uint32_t n = 0;
    pthread_mutex_lock(&vwrs.mu); l = (VwrOpen **)edit_xcalloc(((size_t)vwrs.n + 1) * sizeof *l); for (VwrOpen *e = vwrs.all; e && n < vwrs.n; e = e->next) { e->refs++; l[n++] = e; } pthread_mutex_unlock(&vwrs.mu);
    vu_s(o, "[");
    for (uint32_t k = n; k-- > 0;) {                                  /* the oldest first */
        const VcolView *v = l[k]->v; vu_f(o, "%s{\"view\":%llu,\"kind\":\"%s\",\"path\":", k + 1 < n ? "," : "", VU_U(l[k]->no), vcol_view_kind(v)); wj_quote((const uint8_t *)v->path, strlen(v->path), 0, o);
        vu_s(o, ",\"place\":"); if (v->place) wj_quote((const uint8_t *)v->place, strlen(v->place), 0, o); else vu_s(o, "null");
        vu_f(o, ",\"change\":%s,\"unsaved\":%s}", v->change ? "true" : "false", vcol_view_unsaved(l[k]->v) ? "true" : "false"); vwr_let(l[k]);
    }
    vu_s(o, "]"); free(l); return VU_OK;
}
int vcol_view(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; if (!ask || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    static const struct { const char *name, *with; } job[] = {{"kind", " do path place "}, {"open", " do path place kind program as password change new" VWR_MORE}, {"ask", " do view kind ask "}, {"close", " do view drop "}, {"list", " do "}, {"programs", " do "}};
    LpOpt q; const uint64_t had = out->n; int k = 0, rc = lp_open(&q, ask, n, " do path place kind program as password change new view ask drop" VWR_MORE, err, errlen); const char *what = rc ? NULL : lp_text(&q, "do");
    if (!rc && !(rc = q.rc)) {
        while (what && k < 6 && strcmp(what, job[k].name)) k++;
        if (!what || k == 6) rc = lp_bad(&q, "do", "kind, open, ask, close, list or programs");
        else if (!(rc = lp_known(&q, q.x, job[k].with))) switch (k) {
        case 0: rc = vwrj_kind(&q, out); break;
        case 1: rc = vwrj_open(&q, out); break;
        case 2: rc = vwrj_ask(&q, out); break;
        case 3: rc = vwrj_close(&q, out); break;
        case 4: rc = vwrj_list(out); break;
        default: rc = vcol_show(NULL, "{\"do\":\"programs\"}", 17, out, err, errlen); break;
        }
    }
    if (rc) out->n = had;
    lp_close(&q); return rc;
}
