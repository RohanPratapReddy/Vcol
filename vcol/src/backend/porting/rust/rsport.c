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
    o.wait_ms = wait_ms; o.create = (flags & VRS_CREATE) != 0; o.read_only = (flags & VRS_READ_ONLY) != 0; o.no_companion = (flags & VRS_NO_COMPANION) != 0; o.durability = flags & VRS_NORMAL ? VDB_NORMAL : VDB_FULL; o.purge_now = (flags & VRS_PURGE_NOW) != 0; o.keep_days = (uint32_t)flags >> VRS_KEEP_DAYS;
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
int32_t vrs_exec(Vdb *d, VrsStr sql, const VdbCell *params, uint32_t n, VdbResult **out, VrsErr *e) {
    VRS_E(e); char *q = NULL;
    if (!out) return vrs_end(vu_fail(VRS_M(e), VU_E_ARG, "invalid argument"), e);
    *out = NULL;
    int rc = vrs_text(sql, &q, e); if (!rc) rc = vdb_exec(d, q, params, n, NULL, out, VRS_M(e));
    free(q);
    if (rc && *out) { vdb_result_free(*out); *out = NULL; }
    return vrs_end(rc, e);
}
int32_t vrs_doc(Vdb *d, VrsStr c, WJBuf *out, VrsErr *e) { VRS_E(e); return vrs_end(d && c.p && out ? vdb_doc(d, (const char *)c.p, c.n, out, VRS_M(e)) : vu_fail(VRS_M(e), VU_E_ARG, "invalid argument"), e); }
#define VRS_N(s) (s).p, (s).p ? (uint64_t)(s).n : UINT64_MAX
int32_t vrs_import(VrsStr dump, VrsStr dst, VrsStr o, WJBuf *report, VrsErr *e) { VRS_E(e); return vrs_end(port_dump(1, VRS_N(dump), VRS_N(dst), VRS_N(o), report, VRS_M(e)), e); }
int32_t vrs_export(VrsStr src, VrsStr dump, VrsStr o, WJBuf *report, VrsErr *e) { VRS_E(e); return vrs_end(port_dump(0, VRS_N(src), VRS_N(dump), VRS_N(o), report, VRS_M(e)), e); }
size_t vrs_sizes(size_t *out, size_t n) {
    const size_t s[] = {sizeof(VuLimits), sizeof(W5SafeOpt), sizeof(W5Val), sizeof(WJBuf), sizeof(W5VersionInfo), sizeof(W5Integrity), sizeof(W5DateTime), sizeof(W5ScanOpt), sizeof(W5Range), sizeof(W5Op), sizeof(W5StreamOpt), sizeof(W5Arr), sizeof(W5In), sizeof(W5FileStats), sizeof(W5ColInfo), sizeof(W5Pred), sizeof(struct ArrowSchema), sizeof(struct ArrowArray), sizeof(W5IO), sizeof(W5Card), sizeof(VrsStr), sizeof(VrsErr), sizeof(VdbCell), sizeof(VrsLogRecord), sizeof(VrsLogField), sizeof(W5Keep)};
    for (size_t k = 0; out && k < n && k < sizeof s / sizeof *s; k++) out[k] = s[k];
    return sizeof s / sizeof *s;
}
int32_t vrs_backup(VrsStr path, VrsStr dst, VrsErr *e) { VRS_E(e); return vrs_end(vgo_backup((const char *)path.p, path.p ? path.n : UINT64_MAX, (const char *)dst.p, dst.p ? dst.n : UINT64_MAX, VRS_M(e)), e); }

int32_t vrs_key_open(Vdb *d, int32_t sync, uint64_t memory, VdbKeys **out, VrsErr *e) { VRS_E(e); VdbKeyOpt o = {sync, memory}; return vrs_end(vdb_key_open(d, &o, out, VRS_M(e)), e); }
int32_t vrs_key_tick(VdbKeys *s, VrsErr *e) { VRS_E(e); return vrs_end(vdb_key_tick(s, VRS_M(e)), e); }
int32_t vrs_key_flush(VdbKeys *s, VrsErr *e) { VRS_E(e); return vrs_end(vdb_key_flush(s, VRS_M(e)), e); }
int32_t vrs_key_close(VdbKeys *s, VrsErr *e) { VRS_E(e); return vrs_end(vdb_key_close(s, VRS_M(e)), e); }
int32_t vrs_key(VdbKeyConn *c, const VrsStr *w, uint32_t n, WJBuf *out, VrsErr *e) {
    VRS_E(e);
    if (!c || !w || !n || !out) return vrs_end(vu_fail(VRS_M(e), VU_E_ARG, "invalid argument"), e);
    const char **a = (const char **)edit_xmalloc((size_t)n * sizeof *a); uint64_t *l = (uint64_t *)edit_xmalloc((size_t)n * 8);
    for (uint32_t k = 0; k < n; k++) { a[k] = w[k].p ? (const char *)w[k].p : ""; l[k] = w[k].p ? w[k].n : 0; }
    int rc = vdb_key(c, n, a, l, out, VRS_M(e));
    free((void *)a); free(l);
    return vrs_end(rc, e);
}

int32_t vrs_log(int32_t what, VrsStr o, WJBuf *out, VrsErr *e) { VRS_E(e); return vrs_end(vcol_port_log(what, (const char *)o.p, o.p ? o.n : 0, out, VRS_M(e)), e); }
int32_t vrs_work(int32_t what, VrsStr o, WJBuf *out, VrsErr *e) { VRS_E(e); return vrs_end(vcol_port_work(what, (const char *)o.p, o.p ? o.n : 0, out, VRS_M(e)), e); }
int32_t vrs_archive(VrsStr o, VrsStr d, WJBuf *out, VrsErr *e) { VRS_E(e); return vrs_end(vcol_port_archive((const char *)o.p, o.p ? o.n : 0, d.p, d.p ? d.n : 0, out, VRS_M(e)), e); }
int32_t vrs_fs(VrsStr o, VrsStr d, WJBuf *out, VrsErr *e) { VRS_E(e); return vrs_end(vcol_port_fs((const char *)o.p, o.p ? o.n : 0, d.p, d.p ? d.n : 0, out, VRS_M(e)), e); }
int32_t vrs_versions(VrsStr o, WJBuf *out, VrsErr *e) { VRS_E(e); return vrs_end(vcol_port_versions((const char *)o.p, o.p ? o.n : 0, out, VRS_M(e)), e); }
int32_t vrs_perms(VrsStr o, WJBuf *out, VrsErr *e) { VRS_E(e); return vrs_end(vcol_port_perms((const char *)o.p, o.p ? o.n : 0, out, VRS_M(e)), e); }
int32_t vrs_submit(VrsStr o, int64_t (*run)(uintptr_t), void (*over)(uintptr_t, int64_t), uintptr_t ctx, WJBuf *out, VrsErr *e) {
    VRS_E(e);
    return vrs_end(vcol_port_call((const char *)o.p, o.p ? o.n : 0, 0, run, over, ctx, out, VRS_M(e)), e);
}
static VrsStr vrs_str(const char *s) { VrsStr r = {(const uint8_t *)s, s ? strlen(s) : 0}; return r; }
int32_t vrs_log_field(const void *raw, uint32_t *at, VrsLogField *o) {
    vcol_field f;
    if (!raw || !at || !o || !vcol_fields_next((const vcol_log_record *)raw, at, &f)) return 0;
    memset(o, 0, sizeof *o);
    o->type = f.type; o->name.p = (const uint8_t *)f.key; o->name.n = f.key_len;
    if (f.type == VCOL_KV_STR) { o->text.p = (const uint8_t *)f.s; o->text.n = f.n; }
    else if (f.type == VCOL_KV_I64) o->i = f.i;
    else if (f.type == VCOL_KV_U64) o->u = f.u;
    else if (f.type == VCOL_KV_F64) o->f = f.d;
    else o->i = f.b;
    return 1;
}
typedef struct { VrsLogFn fn; void (*done)(void *); void *ctx; } VrsSink;
static int vrs_sink_write(VlogSink *s, const vcol_log_record *const *r, uint32_t n) {
    VrsSink *p = (VrsSink *)s->ctx;
    int bad = 0;
    for (uint32_t k = 0; k < n; k++) {
        const vcol_log_record *x = r[k];
        VrsLogRecord v;
        memset(&v, 0, sizeof v);
        v.wall_ns = x->wall_ns; v.seq = x->seq; v.trace_id = x->trace_id; v.span_id = x->span_id; v.raw = x;
        v.message.p = (const uint8_t *)x->text; v.message.n = x->msg_len;
        v.subsystem = vrs_str(vcol_log_subsystem_name(x->subsystem)); v.code = vrs_str(x->code ? vu_error_name(x->code) : NULL); v.file = vrs_str(x->file); v.func = vrs_str(x->func);
        v.level = x->level; v.sys_errno = x->sys_errno; v.line = x->line; v.pid = x->pid; v.tid = x->tid;
        bad |= p->fn(p->ctx, &v) != 0;
    }
    return bad ? -1 : 0;
}
static void vrs_sink_close(VlogSink *s) { VrsSink *p = (VrsSink *)s->ctx; if (p->done) p->done(p->ctx); free(p); }
int32_t vrs_log_to(VrsStr levels, VrsLogFn fn, void (*done)(void *), void *ctx, VrsErr *e) {
    VRS_E(e);
    VrsSink *p = fn ? (VrsSink *)calloc(1, sizeof *p) : NULL;
    VlogSink *s = p ? vlog_sink_new("rust", 0, 0, p) : NULL;
    if (!s) { free(p); if (done) done(ctx); return vrs_end(vu_fail(VRS_M(e), VU_E_ARG, "invalid argument"), e); }
    p->fn = fn; p->done = done; p->ctx = ctx;
    s->write = vrs_sink_write; s->close = vrs_sink_close;
    return vrs_end(lp_attach(s, levels.p ? (const char *)levels.p : NULL, levels.n, VRS_M(e)), e);
}
