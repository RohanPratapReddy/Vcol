/* goport.c: part of vcol.c, which includes it. See goport.h */
#include "goport.h"

struct VgoDb { Vdb *d; volatile int stop; uint64_t memory; };
struct VgoRows { VdbResult *r; uint64_t at; };
void vgo_free(void *p) { free(p); }

/* text from a language that has lengths and no zero at the end. 0; n UINT64_MAX: NULL */
static int port_text(const void *p, uint64_t n, char **out, char *err, size_t errlen) {
    *out = NULL;
    if (n == UINT64_MAX) return VU_OK;
    if ((!p && n) || n > UINT32_MAX || (n && memchr(p, 0, (size_t)n))) return vu_fail(err, errlen, VU_E_ARG, n && p && n <= UINT32_MAX ? "a text with a zero byte" : "invalid argument");
    char *t = (char *)edit_xmalloc((size_t)n + 1); if (n) memcpy(t, p, (size_t)n); t[n] = 0; *out = t;
    return VU_OK;
}
/* the options of a conversion as JSON; strings go into keep */
static int port_convert(const char *js, VdbConvert *o, W5Keep *keep, char *err, size_t errlen) {
    static const char *const kinds[] = {"auto", "postgres", "mysql", "sqlite", "mongo", "redis"};
    memset(o, 0, sizeof *o);
    if (!js || !*js) return VU_OK;
    WJDoc d; wj_init(&d); int64_t x = wj_parse(&d, (const uint8_t *)js, strlen(js)); int rc = VU_OK; uint64_t *k = NULL, *v = NULL;
    if (x < 0 || d.node[x].t != WJ_OBJ) { wj_free(&d); return vu_fail(err, errlen, VU_E_ARG, "the options have to be a JSON object"); }
    uint32_t n = wj_items(&d, (uint64_t)x, &k, &v);
    for (uint32_t i = 0; i < n && !rc; i++) {
        const WJNode *a = &d.node[k[i]], *b = &d.node[v[i]]; char w[24] = ""; if (a->v.s.b < sizeof w) memcpy(w, d.text + a->v.s.a, (size_t)a->v.s.b);
        char *t = NULL; if (b->t == WJ_STR && port_text(d.text + b->v.s.a, b->v.s.b, &t, err, errlen)) { rc = VU_E_ARG; break; }
        if (t) edit_kept(keep, t);
        if (!strcmp(w, "kind") && t) { int z = 0; while (z < 6 && strcmp(kinds[z], t)) z++; if (z == 6) rc = vu_fail(err, errlen, VU_E_ARG, "unknown kind '%s'", t); else o->kind = z; }
        else if (!strcmp(w, "strict") && (b->t == WJ_TRUE || b->t == WJ_FALSE)) o->strict = b->t == WJ_TRUE;
        else if (!strcmp(w, "database") && t) o->database = *t ? t : NULL;
        else if (!strcmp(w, "target") && t) o->target = *t ? t : NULL;
        else if (!strcmp(w, "tables") && b->t == WJ_ARR) {
            const char **l = (const char **)edit_kept(keep, edit_xcalloc(((size_t)b->n + 1) * sizeof *l)); uint64_t c = v[i] + 1;
            for (uint32_t z = 0; z < b->n && !rc; z++, c = wj_next(&d, c)) { char *u = NULL; if (d.node[c].t != WJ_STR) rc = vu_fail(err, errlen, VU_E_ARG, "tables: names"); else if (!(rc = port_text(d.text + d.node[c].v.s.a, d.node[c].v.s.b, &u, err, errlen))) l[z] = (const char *)edit_kept(keep, u); }
            o->tables = l; o->ntables = b->n;
        } else rc = vu_fail(err, errlen, VU_E_ARG, "unknown option, or not its type: '%s'", w);
    }
    free(k); free(v); wj_free(&d);
    return rc;
}
static int port_dump(int in, const void *src, uint64_t sn, const void *dst, uint64_t dn, const void *opts, uint64_t on, WJBuf *report, char *err, size_t errlen) {
    VU_ERR; char *a = NULL, *b = NULL, *c = NULL; VdbConvert o; W5Keep keep = {0}; int rc;
    if (!(rc = port_text(src, sn, &a, err, errlen)) && !(rc = port_text(dst, dn, &b, err, errlen)) && !(rc = port_text(opts, on, &c, err, errlen)) && !(rc = port_convert(c, &o, &keep, err, errlen))) {
        if (!a || !b) rc = vu_fail(err, errlen, VU_E_ARG, "invalid argument");
        else rc = in ? vdb_import(a, b, &o, report, err, errlen) : vdb_export(a, b, &o, report, err, errlen);
    }
    free(a); free(b); free(c); w5b_keep_free(&keep);
    return rc;
}

static void vgo_give(VgoOut *o, WJBuf *b) { if (o) { o->p = b->p; o->n = b->n; } else free(b->p); }
static void vgo_none(VgoOut *o) { if (o) { o->p = NULL; o->n = 0; } }

int vgo_open(const char *path, uint64_t pathlen, uint32_t wait_ms, int flags, VgoDb **out, char *err, size_t errlen) {
    VU_ERR; char *p; VdbOpt o; Vdb *d; memset(&o, 0, sizeof o);
    if (!out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    *out = NULL;
    int rc = port_text(path, pathlen, &p, err, errlen);
    if (rc) return rc;
    if (!p) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    o.wait_ms = wait_ms; o.create = (flags & VGO_CREATE) != 0; o.read_only = (flags & VGO_READ_ONLY) != 0; o.no_companion = (flags & VGO_NO_COMPANION) != 0; o.durability = flags & VGO_NORMAL ? VDB_NORMAL : VDB_FULL; o.purge_now = (flags & VGO_PURGE_NOW) != 0; o.keep_days = (uint32_t)flags >> VGO_KEEP_DAYS;
    rc = vdb_open(p, &o, &d, err, errlen); free(p);
    if (rc) return rc;
    VgoDb *g = (VgoDb *)edit_xcalloc(sizeof *g); g->d = d; vdb_limits(d, 0, &g->stop); *out = g;
    return VU_OK;
}
int vgo_close(VgoDb *g, char *err, size_t errlen) { VU_ERR; if (!g) return VU_OK; int rc = vdb_close(g->d, err, errlen); free(g); return rc; }
void vgo_stop(VgoDb *g, int on) { if (g) __atomic_store_n(&g->stop, on, __ATOMIC_RELAXED); }
void vgo_memory(VgoDb *g, uint64_t most) { if (g) vdb_limits(g->d, most, &g->stop); }
int64_t vgo_do(VgoDb *g, int what, const char *a, uint64_t an, const char *b, uint64_t bn, VgoOut *out, char *err, size_t errlen) {
    VU_ERR; char *x = NULL, *y = NULL; WJBuf w = {0}; int64_t rc; vgo_none(out);
    if (!g) return vu_fail(err, errlen, VU_E_ARG, "the database is closed");
    if (!(rc = port_text(a, an, &x, err, errlen)) && !(rc = port_text(b, bn, &y, err, errlen))) rc = vdb_do(g->d, what, x, y, &w, err, errlen);
    free(x); free(y);
    if (rc < 0) free(w.p); else vgo_give(out, &w);
    return rc;
}
void vgo_rows_free(VgoRows *r) { if (r) { vdb_result_free(r->r); free(r); } }
int vgo_next(VgoRows *r, uint64_t most, VgoOut *out, int *end, char *err, size_t errlen) {
    VU_ERR; WJBuf b = {0}; vgo_none(out);
    if (!r || !out || !end) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    if (!most) most = UINT64_MAX;
    int rc = vdb_pack_result(r->r, r->at, most, &b, err, errlen);
    if (rc) { free(b.p); return rc; }
    uint64_t left = vdb_result_rows(r->r) - r->at; r->at += most < left ? most : left; *end = r->at >= vdb_result_rows(r->r); vgo_give(out, &b);
    return VU_OK;
}
int vgo_exec(VgoDb *g, const char *sql, uint64_t n, const uint8_t *params, uint64_t pn, uint64_t most, VgoOut *out, VgoRows **more, char *err, size_t errlen) {
    VU_ERR; char *q; VdbCell *c = NULL; uint32_t nc = 0; VdbResult *res = NULL; int end = 1; vgo_none(out);
    if (more) *more = NULL;
    if (!g || !out) return vu_fail(err, errlen, VU_E_ARG, "the database is closed");
    int rc = port_text(sql, n, &q, err, errlen);
    if (!rc && !(rc = vdb_unpack_cells(params, pn, &c, &nc, err, errlen))) rc = vdb_exec(g->d, q, c, nc, NULL, &res, err, errlen);
    free(q); free(c);
    if (rc) { vdb_result_free(res); return rc; }
    VgoRows *r = (VgoRows *)edit_xcalloc(sizeof *r); r->r = res;
    rc = vgo_next(r, more ? most : 0, out, &end, err, errlen);
    if (rc || end || !more) vgo_rows_free(r); else *more = r;
    return rc;
}
int vgo_doc(VgoDb *g, const char *command, uint64_t n, VgoOut *out, char *err, size_t errlen) {
    VU_ERR; WJBuf b = {0}; vgo_none(out);
    if (!g || (!command && n)) return vu_fail(err, errlen, VU_E_ARG, g ? "invalid argument" : "the database is closed");
    int rc = vdb_doc(g->d, command, n, &b, err, errlen);
    vgo_give(out, &b);                                               /* an error has a document as well */
    return rc;
}
int vgo_import(const char *dump, uint64_t dn, const char *dst, uint64_t n, const char *opts, uint64_t on, VgoOut *report, char *err, size_t errlen) { WJBuf b = {0}; int rc = port_dump(1, dump, dn, dst, n, opts, on, &b, err, errlen); vgo_give(report, &b); return rc; }
int vgo_export(const char *src, uint64_t sn, const char *dump, uint64_t n, const char *opts, uint64_t on, VgoOut *report, char *err, size_t errlen) { WJBuf b = {0}; int rc = port_dump(0, src, sn, dump, n, opts, on, &b, err, errlen); vgo_give(report, &b); return rc; }
int vgo_backup(const char *path, uint64_t pn, const char *dst, uint64_t n, char *err, size_t errlen) {
    VU_ERR; char *a = NULL, *b = NULL; int rc;
    if (!(rc = port_text(path, pn, &a, err, errlen)) && !(rc = port_text(dst, n, &b, err, errlen))) rc = vdb_backup(a, b, err, errlen);
    free(a); free(b);
    return rc;
}

int vgo_key_open(VgoDb *g, int sync, uint64_t memory, VdbKeys **out, char *err, size_t errlen) { VU_ERR; if (!g) return vu_fail(err, errlen, VU_E_ARG, "the database is closed"); VdbKeyOpt o = {sync, memory}; return vdb_key_open(g->d, &o, out, err, errlen); }
int vgo_key(VdbKeyConn *c, const uint8_t *w, uint64_t n, VgoOut *out, char *err, size_t errlen) {
    VU_ERR; uint64_t at = 0, k = 0; WJBuf b = {0}; vgo_none(out);
    while (at + 4 <= n) { uint64_t l = pk_g(w + at, 4); if (l > n - at - 4) break; at += 4 + l; k++; }
    if (!c || at != n || !k || k > UINT32_MAX / 2 || !out) return vu_fail(err, errlen, VU_E_ARG, "bad list of words");
    const char **a = (const char **)edit_xmalloc((size_t)k * sizeof *a); uint64_t *l = (uint64_t *)edit_xmalloc((size_t)k * 8); at = 0;
    for (uint64_t z = 0; z < k; z++) { l[z] = pk_g(w + at, 4); a[z] = (const char *)w + at + 4; at += 4 + l[z]; }
    int rc = vdb_key(c, (uint32_t)k, a, l, &b, err, errlen);
    free((void *)a); free(l); vgo_give(out, &b);
    return rc;
}
void vgo_key_mail(VdbKeyConn *c, VgoOut *out) { WJBuf b = {0}; vgo_none(out); if (c && out && vdb_key_mail(c, &b)) vgo_give(out, &b); }

void vgo_start(void) { __atomic_store_n(&vlog_crash_never, 1, __ATOMIC_RELAXED); }
int vgo_log(int what, const char *options, uint64_t n, VgoOut *out, char *err, size_t errlen) { WJBuf b = {0}; int rc = vcol_port_log(what, options, n, &b, err, errlen); vgo_give(out, &b); return rc; }
int vgo_work(int what, const char *options, uint64_t n, VgoOut *out, char *err, size_t errlen) { WJBuf b = {0}; int rc = vcol_port_work(what, options, n, &b, err, errlen); vgo_give(out, &b); return rc; }
int vgo_archive(const char *options, uint64_t n, const uint8_t *data, uint64_t nd, VgoOut *out, char *err, size_t errlen) { WJBuf b = {0}; int rc = vcol_port_archive(options, n, data, nd, &b, err, errlen); vgo_give(out, &b); return rc; }
int vgo_fs(const char *options, uint64_t n, const uint8_t *data, uint64_t nd, VgoOut *out, char *err, size_t errlen) { WJBuf b = {0}; int rc = vcol_port_fs(options, n, data, nd, &b, err, errlen); vgo_give(out, &b); return rc; }
int vgo_versions(const char *options, uint64_t n, VgoOut *out, char *err, size_t errlen) { WJBuf b = {0}; int rc = vcol_port_versions(options, n, &b, err, errlen); vgo_give(out, &b); return rc; }
int vgo_perms(const char *options, uint64_t n, VgoOut *out, char *err, size_t errlen) { WJBuf b = {0}; int rc = vcol_port_perms(options, n, &b, err, errlen); vgo_give(out, &b); return rc; }
int vgo_submit(const char *options, uint64_t n, int64_t (*run)(uintptr_t), void (*over)(uintptr_t, int64_t), uintptr_t ctx, VgoOut *out, char *err, size_t errlen) {
    WJBuf b = {0};
    int rc = vcol_port_call(options, n, 0, run, over, ctx, &b, err, errlen);
    vgo_give(out, &b);
    return rc;
}
