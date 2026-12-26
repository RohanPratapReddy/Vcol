/* logport.c: part of vcol.c, which includes it behind goport.c (port_text). See logport.h */
#include "logport.h"

typedef struct { WJDoc d; int64_t x; W5Keep keep; int rc; char *err; size_t errlen; } LpOpt;

static int lp_bad(LpOpt *o, const char *key, const char *what) { if (!o->rc) o->rc = vu_fail(o->err, o->errlen, VU_E_ARG, "'%s' is not %s", key, what); return o->rc; }
/* names: all that may be there, each with a blank before and behind it */
static int lp_known(LpOpt *o, int64_t x, const char *names) {         /* x: an object */
    uint64_t *k = NULL, *v = NULL;
    uint32_t m = wj_items(&o->d, (uint64_t)x, &k, &v);
    for (uint32_t i = 0; i < m && !o->rc; i++) {
        const WJNode *a = &o->d.node[k[i]];
        char w[40] = " ";
        if (a->v.s.b && a->v.s.b < 32) { memcpy(w + 1, o->d.text + a->v.s.a, (size_t)a->v.s.b); w[a->v.s.b + 1] = ' '; }
        if (!w[1] || strchr(w + 1, ' ') != w + strlen(w) - 1 || !strstr(names, w)) o->rc = vu_fail(o->err, o->errlen, VU_E_ARG, "unknown option '%.*s'", (int)(a->v.s.b > 60 ? 60 : a->v.s.b), (const char *)o->d.text + a->v.s.a);
    }
    free(k); free(v);
    return o->rc;
}
static int lp_open(LpOpt *o, const char *js, uint64_t n, const char *names, char *err, size_t errlen) {
    memset(o, 0, sizeof *o); wj_init(&o->d); o->x = -1; o->err = err; o->errlen = errlen;
    if (!js || !n || n == UINT64_MAX) return 0;
    if ((o->x = wj_parse(&o->d, (const uint8_t *)js, n)) < 0 || (o->d.node[o->x].t != WJ_OBJ && o->d.node[o->x].t != WJ_NULL)) return o->rc = vu_fail(err, errlen, VU_E_ARG, "the options have to be a JSON object");
    if (o->d.node[o->x].t == WJ_NULL) { o->x = -1; return 0; }
    return lp_known(o, o->x, names);
}
static void lp_close(LpOpt *o) {                                       /* a password may have been in it */
    if (o->d.text && o->d.ntext) OPENSSL_cleanse(o->d.text, (size_t)o->d.ntext);
    for (uint32_t k = 0; k < o->keep.n; k++) if (o->keep.p[k]) OPENSSL_cleanse(o->keep.p[k], strlen((const char *)o->keep.p[k]));      /* only texts are kept */
    w5b_keep_free(&o->keep); wj_free(&o->d);
}
static const WJNode *lp_get(const LpOpt *o, int64_t obj, const char *key) { int64_t x = ov_get(&o->d, obj, key); return x < 0 || o->d.node[x].t == WJ_NULL ? NULL : &o->d.node[x]; }
static const char *lp_node_text(LpOpt *o, const WJNode *b, const char *key) {
    char *t = NULL;
    if (b->t != WJ_STR) { lp_bad(o, key, "a text"); return NULL; }
    if (port_text(o->d.text + b->v.s.a, b->v.s.b, &t, o->err, o->errlen)) { o->rc = VU_E_ARG; return NULL; }
    return (const char *)edit_kept(&o->keep, t);
}
static const char *lp_text(LpOpt *o, const char *key) { const WJNode *b = lp_get(o, o->x, key); return b ? lp_node_text(o, b, key) : NULL; }
static int64_t lp_in(LpOpt *o, int64_t obj, const char *key, int64_t none, int64_t least, int64_t most) {
    const WJNode *b = lp_get(o, obj, key);
    if (!b) return none;
    if (b->t != WJ_INT || b->v.i < least || b->v.i > most) { lp_bad(o, key, "a number in its range"); return none; }
    return b->v.i;
}
static const char *const *lp_texts(LpOpt *o, const char *key, uint32_t *n) {      /* a list of texts, or one text. free() the list */
    const int64_t x = ov_get(&o->d, o->x, key);
    *n = 0;
    if (x < 0 || o->d.node[x].t == WJ_NULL) return NULL;
    const WJNode *l = &o->d.node[x];
    const int one = l->t == WJ_STR;
    if (!one && l->t != WJ_ARR) { lp_bad(o, key, "a list of names"); return NULL; }
    const uint32_t m = one ? 1 : l->n;
    const char **t = (const char **)edit_xcalloc((m + 1ull) * sizeof *t);
    uint64_t at = one ? (uint64_t)x : (uint64_t)x + 1;
    for (uint32_t k = 0; k < m && !o->rc; k++, at = wj_next(&o->d, at)) t[k] = lp_node_text(o, &o->d.node[at], key);
    if (o->rc || !m) { if (!m) lp_bad(o, key, "a list with a name in it"); free(t); return NULL; }
    *n = m;
    return t;
}
static int lp_flag(LpOpt *o, const char *key) {
    const WJNode *b = lp_get(o, o->x, key);
    if (b && b->t != WJ_TRUE && b->t != WJ_FALSE) lp_bad(o, key, "true or false");
    return b && b->t == WJ_TRUE;
}
static vcol_log_limits_t lp_limits(LpOpt *o, int64_t x) {
    vcol_log_limits_t l;
    memset(&l, 0, sizeof l);
    l.max_age_days = lp_in(o, x, "max_age_days", 0, -1, INT64_MAX); l.max_files = lp_in(o, x, "max_files", 0, -1, INT64_MAX);
    l.max_total_bytes = lp_in(o, x, "max_total_bytes", 0, -1, INT64_MAX); l.max_file_bytes = lp_in(o, x, "max_file_bytes", 0, -1, INT64_MAX);
    l.compress_after_days = lp_in(o, x, "compress_after_days", 0, -1, INT64_MAX);
    return l;
}
#define LP_LIMITS " max_age_days max_files max_total_bytes max_file_bytes compress_after_days "

/* starts the log and sets its levels: both, or it does not run */
static int lp_start(vcol_log_config *c, const char *levels, char *err, size_t errlen) {
    if (levels && *levels) c->level = VCOL_LVL_INFO;                   /* so that VCOL_LOG does not count */
    int rc = vcol_log_init(c, err, errlen);
    if (!rc && levels && *levels && (rc = vcol_log_levels(levels, err, errlen))) vcol_log_shutdown();
    return rc;
}
static int lp_log_start(LpOpt *o) {
    vcol_log_config c;
    memset(&c, 0, sizeof c);
    c.size = sizeof c;
    const char *levels = lp_text(o, "level");
    c.dir = lp_text(o, "dir"); c.app = lp_text(o, "app");
    c.sync = lp_flag(o, "sync"); c.drop_oldest = lp_flag(o, "drop_oldest"); c.hide_names = lp_flag(o, "hide_names"); c.with_error_text = lp_flag(o, "with_error_text");
    c.no_env = lp_flag(o, "no_env"); c.no_output = lp_flag(o, "no_output"); c.queue_slots = (uint32_t)lp_in(o, o->x, "queue_slots", 0, 0, 1 << 20);
    int64_t l = ov_get(&o->d, o->x, "limits");
    if (l >= 0 && o->d.node[l].t != WJ_NULL) {
        if (o->d.node[l].t != WJ_OBJ) lp_bad(o, "limits", "an object");
        else {
            uint64_t *k = NULL, *v = NULL;
            uint32_t m = wj_items(&o->d, (uint64_t)l, &k, &v);
            for (uint32_t i = 0; i < m; i++) {
                const WJNode *a = &o->d.node[k[i]];
                char w[40] = " ";
                if (a->v.s.b < 32) { memcpy(w + 1, o->d.text + a->v.s.a, (size_t)a->v.s.b); w[a->v.s.b + 1] = ' '; }
                if (!w[2] || !strstr(LP_LIMITS, w)) lp_bad(o, "limits", "one of max_age_days, max_files, max_total_bytes, max_file_bytes, compress_after_days");
            }
            free(k); free(v);
            c.limits = lp_limits(o, l);
        }
    }
    return o->rc ? o->rc : lp_start(&c, levels, o->err, o->errlen);
}
static int lp_output(LpOpt *o) {
    const char *to = lp_text(o, "to"), *lv = lp_text(o, "level"), *fm = lp_text(o, "format"), *dir = lp_text(o, "dir"), *host = lp_text(o, "host"), *path = lp_text(o, "path");
    int level = lv ? vcol_log_level_from(lv, strlen(lv)) : 0, format = !fm ? 0 : !strcmp(fm, "text") ? VCOL_FMT_TEXT : !strcmp(fm, "json") ? VCOL_FMT_JSON : !strcmp(fm, "logfmt") ? VCOL_FMT_LOGFMT : -1;
    int out = lp_flag(o, "stdout"), tcp = lp_flag(o, "tcp"), docs = lp_flag(o, "documents");
    int64_t port = lp_in(o, o->x, "port", 0, 1, 65535);
    if (lv && !level) lp_bad(o, "level", "a level");
    if (format < 0) lp_bad(o, "format", "text, json or logfmt");
    if (o->rc) return o->rc;
    if (to && !strcmp(to, "console")) return vcol_log_to_console(out, level, format, o->err, o->errlen);
    if (to && !strcmp(to, "dir")) return dir ? vcol_log_to_dir(dir, level, format, o->err, o->errlen) : lp_bad(o, "dir", "given");
    if (to && !strcmp(to, "syslog")) return vcol_log_to_syslog(level, o->err, o->errlen);
    if (to && !strcmp(to, "socket")) return host && port ? vcol_log_to_socket(host, (uint16_t)port, tcp, level, format, o->err, o->errlen) : lp_bad(o, "host, port", "given");
    if (to && !strcmp(to, "database")) return path ? vcol_log_to_database(path, docs ? 2 : 1, level, o->err, o->errlen) : lp_bad(o, "path", "given");
    return lp_bad(o, "to", "console, dir, syslog, socket or database");
}
static int lp_event(LpOpt *o) {
    const char *action = lp_text(o, "action"), *resource = lp_text(o, "resource"), *actor = lp_text(o, "actor"), *how = lp_text(o, "outcome");
    int outcome = !how || !strcmp(how, "ok") ? VCOL_AUDIT_OK : !strcmp(how, "denied") ? VCOL_AUDIT_DENIED : !strcmp(how, "error") ? VCOL_AUDIT_ERROR : -1;
    if (outcome < 0) lp_bad(o, "outcome", "ok, denied or error");
    int64_t x = ov_get(&o->d, o->x, "meta");
    uint64_t *k = NULL, *v = NULL;
    uint32_t n = 0;
    vcol_kv *kv = NULL;
    if (x >= 0 && o->d.node[x].t == WJ_OBJ) {
        n = wj_items(&o->d, (uint64_t)x, &k, &v);
        kv = (vcol_kv *)edit_xcalloc(((size_t)n + 1) * sizeof *kv);
        for (uint32_t i = 0; i < n; i++) {
            const WJNode *b = &o->d.node[v[i]];
            kv[i].key = lp_node_text(o, &o->d.node[k[i]], "meta");
            if (b->t == WJ_STR) { kv[i].type = VCOL_KV_STR; kv[i].v.s = lp_node_text(o, b, "meta"); }
            else if (b->t == WJ_NULL) kv[i].type = VCOL_KV_STR;
            else if (b->t == WJ_INT) { kv[i].type = VCOL_KV_I64; kv[i].v.i = b->v.i; }
            else if (b->t == WJ_FLOAT) { kv[i].type = VCOL_KV_F64; kv[i].v.d = b->v.f; }
            else if (b->t == WJ_TRUE || b->t == WJ_FALSE) { kv[i].type = VCOL_KV_BOOL; kv[i].v.b = b->t == WJ_TRUE; }
            else lp_bad(o, "meta", "an object of texts, numbers and booleans");
        }
    } else if (x >= 0 && o->d.node[x].t != WJ_NULL) lp_bad(o, "meta", "an object");
    int rc = o->rc ? o->rc : vcol_audit_event(actor, action, resource, outcome, kv, n, o->err, o->errlen);
    free(k); free(v); free(kv);
    return rc;
}
static int lp_verify(LpOpt *o, WJBuf *out) {
    const char *path = lp_text(o, "path"), **keys = NULL;
    int64_t x = ov_get(&o->d, o->x, "keys");
    uint32_t n = 0;
    if (!path) return lp_bad(o, "path", "given");
    if (x >= 0 && o->d.node[x].t == WJ_ARR) {
        n = o->d.node[x].n;
        keys = (const char **)edit_xcalloc(((size_t)n + 1) * sizeof *keys);
        uint64_t c = (uint64_t)x + 1;
        for (uint32_t k = 0; k < n; k++, c = wj_next(&o->d, c)) keys[k] = lp_node_text(o, &o->d.node[c], "keys");
    } else if (x >= 0 && o->d.node[x].t != WJ_NULL) lp_bad(o, "keys", "a list of files");
    vcol_audit_report r;
    memset(&r, 0, sizeof r);
    int rc = o->rc ? o->rc : vcol_audit_verify(path, keys, n, &r, o->err, o->errlen);
    free((void *)keys);
    if (rc && !(rc == VU_E_CORRUPT && r.bad_line)) return rc;
    if (out) {
        char t[400];
        snprintf(t, sizeof t, "{\"good\":%s,\"events\":%llu,\"marks\":%llu,\"unknown_marks\":%llu,\"marked\":%llu,\"torn_bytes\":%llu,\"bad_line\":%llu,\"file\":", rc ? "false" : "true", (unsigned long long)r.events,
            (unsigned long long)r.marks, (unsigned long long)r.unknown_marks, (unsigned long long)r.marked, (unsigned long long)r.torn_bytes, (unsigned long long)r.bad_line);
        vu_s(out, t); vu_q(out, r.file_id); vu_s(out, ",\"why\":"); vu_q(out, r.why); vu_s(out, "}");
    }
    return VU_OK;
}

int vcol_port_log(int what, const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    static const char *const names[] = {[VCOL_LOG_START] = " level dir app sync queue_slots drop_oldest hide_names with_error_text no_env no_output limits ", [VCOL_LOG_FLUSH] = " timeout_ms ",
        [VCOL_LOG_LEVELS] = " levels ", [VCOL_LOG_LIMITS] = LP_LIMITS, [VCOL_LOG_OUTPUT] = " to level format stdout dir host port tcp path documents ", [VCOL_LOG_REMOVE] = " name ",
        [VCOL_LOG_METRICS] = " text ", [VCOL_LOG_AUDIT_START] = " path key password actor ", [VCOL_LOG_AUDIT_EVENT] = " action resource actor outcome meta ", [VCOL_LOG_AUDIT_VERIFY] = " path keys ",
        [VCOL_LOG_CRASH_ON] = " path ", [VCOL_LOG_CRASH_OFF] = NULL};
    VU_ERR;
    LpOpt o;
    int rc;
    const char *t;
    vcol_log_from_env();                                               /* before anything that an interpreter could wait for */
    if (lp_open(&o, options, n, what > 0 && what <= VCOL_LOG_CRASH_OFF && names[what] ? names[what] : " ", err, errlen)) { rc = o.rc; lp_close(&o); return rc; }
    switch (what) {
    case VCOL_LOG_START: rc = lp_log_start(&o); break;
    case VCOL_LOG_STOP: vcol_log_shutdown(); rc = 0; break;
    case VCOL_LOG_FLUSH: {
        int64_t ms = lp_in(&o, o.x, "timeout_ms", 5000, 0, INT32_MAX);
        if (!(rc = o.rc) && (rc = vcol_log_flush((uint32_t)ms))) vu_fail(err, errlen, rc, rc == VU_E_BUSY ? "the log was not written in this time" : "an output of the log failed");
        break;
    }
    case VCOL_LOG_LEVELS:
        t = lp_text(&o, "levels");
        rc = o.rc ? o.rc : t && *t ? vcol_log_levels(t, err, errlen) : 0;
        for (int k = 0; !rc && out && k < VCOL_SUBS; k++) { vu_s(out, k ? "," : "{"); vu_q(out, vcol_log_subsystem_name(k)); vu_s(out, ":"); vu_q(out, vcol_log_level_name(vcol_log_get_level(k))); }
        if (!rc && out) vu_s(out, "}");
        break;
    case VCOL_LOG_LIMITS: { vcol_log_limits_t l = lp_limits(&o, o.x); rc = o.rc ? o.rc : vcol_log_limits(&l, err, errlen); break; }
    case VCOL_LOG_OUTPUT: rc = lp_output(&o); break;
    case VCOL_LOG_REMOVE:
        t = lp_text(&o, "name");
        if (!(rc = o.rc) && (rc = vcol_log_remove(t))) vu_fail(err, errlen, rc, rc == VU_E_NOTFOUND ? "the log has no output of this name" : "the output cannot be removed here");
        break;
    case VCOL_LOG_METRICS: { int text = lp_flag(&o, "text"); rc = o.rc ? o.rc : out ? vcol_log_metrics(text, out) : 0; break; }
    case VCOL_LOG_END: wk_end(); cln_end(); vcol_log_shutdown();       /* old values go before the log ends. On Windows nothing else does it */ rc = vcol_audit_stop(err, errlen); break;
    case VCOL_LOG_AUDIT_START: {
        const char *path = lp_text(&o, "path"), *key = lp_text(&o, "key"), *pw = lp_text(&o, "password"), *actor = lp_text(&o, "actor");
        rc = o.rc ? o.rc : vcol_audit_start(path, key, pw, actor, err, errlen);
        break;
    }
    case VCOL_LOG_AUDIT_STOP: rc = vcol_audit_stop(err, errlen); break;
    case VCOL_LOG_AUDIT_EVENT: rc = lp_event(&o); break;
    case VCOL_LOG_AUDIT_SIGN: rc = vcol_audit_sign(out, err, errlen); break;
    case VCOL_LOG_AUDIT_VERIFY: rc = lp_verify(&o, out); break;
    case VCOL_LOG_CRASH_ON: t = lp_text(&o, "path"); rc = o.rc ? o.rc : vcol_crash_install(t, err, errlen); break;
    case VCOL_LOG_CRASH_OFF: vcol_crash_remove(); rc = 0; break;
    default: rc = vu_fail(err, errlen, VU_E_ARG, "unknown call %d", what);
    }
    lp_close(&o);
    return rc;
}

/* an output for a function of a package. s is taken, also when it fails; s NULL: no memory, and the caller has said so with done */
static int lp_attach(VlogSink *s, const char *levels, uint64_t n, char *err, size_t errlen) {
    char *t = NULL;
    vcol_log_config c;
    memset(&c, 0, sizeof c);
    c.size = sizeof c; c.no_output = 1;
    vcol_log_from_env();
    int rc = port_text(levels, levels ? n : UINT64_MAX, &t, err, errlen);
    if (!rc) {
        rc = lp_start(&c, t, err, errlen);
        if (rc == VU_E_EXISTS) rc = t && *t ? vcol_log_levels(t, err, errlen) : 0;      /* the program has started it */
    }
    free(t);
    if (rc) { vlog_sink_free(s); return rc; }
    (void)vcol_log_remove(s->name);
    return vlog_attach(s, err, errlen);
}
typedef struct { vcol_port_batch fn; vcol_port_done done; uintptr_t ctx; } LpSink;
static int lp_sink_write(VlogSink *s, const vcol_log_record *const *r, uint32_t n) {
    LpSink *p = (LpSink *)s->ctx;
    const size_t each = 8192;                                          /* always enough for one (logging.h) */
    char *b = (char *)malloc(n * each + 2);
    size_t at = 1;
    if (!b) return -1;
    b[0] = '[';
    for (uint32_t k = 0; k < n; k++) {
        int64_t l = vcol_log_format(r[k], VCOL_FMT_JSON, 0, b + at, each);
        if (l > 0) { at += (size_t)l; b[at - 1] = ','; }               /* in the place of the line end */
    }
    if (at > 1) at--;
    b[at++] = ']';
    int rc = p->fn(p->ctx, (uint8_t *)b, at) ? -1 : 0;
    free(b);
    return rc;
}
static void lp_sink_close(VlogSink *s) { LpSink *p = (LpSink *)s->ctx; if (p->done) p->done(p->ctx); free(p); }
int vcol_port_log_to(const char *name, const char *levels, uint64_t n, vcol_port_batch fn, vcol_port_done done, uintptr_t ctx, char *err, size_t errlen) {
    VU_ERR;
    LpSink *p = fn && name && *name && strlen(name) < 32 ? (LpSink *)calloc(1, sizeof *p) : NULL;
    VlogSink *s = p ? vlog_sink_new(name, 0, 0, p) : NULL;
    if (!s) { free(p); if (done) done(ctx); return vu_fail(err, errlen, VU_E_ARG, "an output needs a function and a name of 1 to 31 bytes"); }
    p->fn = fn; p->done = done; p->ctx = ctx;
    s->write = lp_sink_write; s->close = lp_sink_close; s->threaded = 1;
    return lp_attach(s, levels, n, err, errlen);
}
void vcol_port_exported(const char *path, int failed) { if (vlog_audit_on()) vaud_call("table.export", VCOL_SUB_PORT, path, 0, failed ? VU_E_OTHER : 0); }
#undef LP_LIMITS
