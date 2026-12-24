/* rsport.c: part of vcol.c, which includes it after goport.c (port_text, port_dump). See rsport.h */
#include "rsport.h"

void vrs_bytes_free(WJBuf *b) { if (b) { free(b->p); memset(b, 0, sizeof *b); } }
static int32_t vrs_end(int64_t rc, VrsErr *e) {                      /* the message is cut at a whole character */
    if (!e) return (int32_t)rc;
    e->code = rc < 0 ? (int32_t)rc : 0;
    if (rc >= 0) e->message[0] = 0;
    size_t n = strlen(e->message); while (n && !wj_utf8((const uint8_t *)e->message, n)) e->message[--n] = 0;
    return (int32_t)rc;
}
#define VRS_E(e) VrsErr vrs_own; if (!(e)) (e) = &vrs_own; (e)->code = 0; (e)->message[0] = 0
#define VRS_M(e) (e)->message, sizeof (e)->message
static int vrs_text(VrsStr s, char **out, VrsErr *e) { return port_text(s.p, s.p ? s.n : UINT64_MAX, out, VRS_M(e)); }

int32_t vrs_open(VrsStr path, uint32_t wait_ms, int32_t flags, Vdb **out, VrsErr *e) {
    VRS_E(e); char *p = NULL; VdbOpt o; memset(&o, 0, sizeof o);
    if (!out) return vrs_end(vu_fail(VRS_M(e), VU_E_ARG, "invalid argument"), e);
    *out = NULL;
    int rc = vrs_text(path, &p, e);
    if (!rc && !p) rc = vu_fail(VRS_M(e), VU_E_ARG, "invalid argument");
    o.wait_ms = wait_ms; o.create = (flags & VRS_CREATE) != 0; o.read_only = (flags & VRS_READ_ONLY) != 0; o.no_companion = (flags & VRS_NO_COMPANION) != 0; o.durability = flags & VRS_NORMAL ? VDB_NORMAL : VDB_FULL;
    if (!rc) rc = vdb_open(p, &o, out, VRS_M(e));
    free(p);
    return vrs_end(rc, e);
}
int32_t vrs_close(Vdb *d, VrsErr *e) { VRS_E(e); return d ? vrs_end(vdb_close(d, VRS_M(e)), e) : 0; }
void vrs_limits(Vdb *d, uint64_t memory, const int32_t *stop) { vdb_limits(d, memory, (const volatile int *)stop); }
int64_t vrs_do(Vdb *d, int32_t what, VrsStr a, VrsStr b, WJBuf *out, VrsErr *e) {
    VRS_E(e); char *x = NULL, *y = NULL; int64_t rc;
    if (!(rc = vrs_text(a, &x, e)) && !(rc = vrs_text(b, &y, e))) rc = vdb_do(d, what, x, y, out, VRS_M(e));
    free(x); free(y); vrs_end(rc, e);
    return rc;
}
int32_t vrs_exec(Vdb *d, int32_t kind, VrsStr sql, const VdbCell *params, uint32_t n, VdbResult **out, VrsErr *e) {
    VRS_E(e); char *q = NULL;
    if (!out) return vrs_end(vu_fail(VRS_M(e), VU_E_ARG, "invalid argument"), e);
    *out = NULL;
    int rc = vrs_text(sql, &q, e); if (!rc) rc = vdb_exec(d, kind, q, params, n, NULL, out, VRS_M(e));
    free(q);
    if (rc && *out) { vdb_result_free(*out); *out = NULL; }
    return vrs_end(rc, e);
}
int32_t vrs_mongo(Vdb *d, VrsStr c, WJBuf *out, VrsErr *e) { VRS_E(e); return vrs_end(d && c.p && out ? vdb_mongo(d, (const char *)c.p, c.n, out, VRS_M(e)) : vu_fail(VRS_M(e), VU_E_ARG, "invalid argument"), e); }
#define VRS_N(s) (s).p, (s).p ? (uint64_t)(s).n : UINT64_MAX
int32_t vrs_import(VrsStr dump, VrsStr dst, VrsStr o, WJBuf *report, VrsErr *e) { VRS_E(e); return vrs_end(port_dump(1, VRS_N(dump), VRS_N(dst), VRS_N(o), report, VRS_M(e)), e); }
int32_t vrs_export(VrsStr src, VrsStr dump, VrsStr o, WJBuf *report, VrsErr *e) { VRS_E(e); return vrs_end(port_dump(0, VRS_N(src), VRS_N(dump), VRS_N(o), report, VRS_M(e)), e); }
int32_t vrs_backup(VrsStr path, VrsStr dst, VrsErr *e) { VRS_E(e); return vrs_end(vgo_backup((const char *)path.p, path.p ? path.n : UINT64_MAX, (const char *)dst.p, dst.p ? dst.n : UINT64_MAX, VRS_M(e)), e); }

int32_t vrs_redis_open(Vdb *d, int32_t sync, uint64_t memory, VdbRedis **out, VrsErr *e) { VRS_E(e); VdbRedisOpt o = {sync, memory}; return vrs_end(vdb_redis_open(d, &o, out, VRS_M(e)), e); }
int32_t vrs_redis_tick(VdbRedis *s, VrsErr *e) { VRS_E(e); return vrs_end(vdb_redis_tick(s, VRS_M(e)), e); }
int32_t vrs_redis_flush(VdbRedis *s, VrsErr *e) { VRS_E(e); return vrs_end(vdb_redis_flush(s, VRS_M(e)), e); }
int32_t vrs_redis_close(VdbRedis *s, VrsErr *e) { VRS_E(e); return vrs_end(vdb_redis_close(s, VRS_M(e)), e); }
int32_t vrs_redis(VdbRedisConn *c, const VrsStr *w, uint32_t n, WJBuf *out, VrsErr *e) {
    VRS_E(e);
    if (!c || !w || !n || !out) return vrs_end(vu_fail(VRS_M(e), VU_E_ARG, "invalid argument"), e);
    const char **a = (const char **)edit_xmalloc((size_t)n * sizeof *a); uint64_t *l = (uint64_t *)edit_xmalloc((size_t)n * 8);
    for (uint32_t k = 0; k < n; k++) { a[k] = w[k].p ? (const char *)w[k].p : ""; l[k] = w[k].p ? w[k].n : 0; }
    int rc = vdb_redis(c, n, a, l, out, VRS_M(e));
    free((void *)a); free(l);
    return vrs_end(rc, e);
}
