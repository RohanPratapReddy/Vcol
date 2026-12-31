/* workport.c: part of vcol.c, which includes it behind porting/tools/logs/logs.c (lp_), porting/tools/archive/archive.c (ap_) and porting/tools/version/version.c (vp_). See workport.h */
#include "workport.h"
#include "../utils/socks/socks.h"
#include "../utils/viewing/viewing.h"
#include "../utils/viewers/linker.h"
#include "../utils/viewers/regex/regex.h"
#include "../utils/viewers/external/external.h"
#include "../porting/tools/connect/connect.h"
#include "../porting/tools/connect/parts.h"

enum { WP_SQL = 1, WP_DOC, WP_READ, WP_COUNT, WP_STAT, WP_VERSIONS, WP_ROWS, WP_CALL, WP_ARCHIVE, WP_FAMILY, WP_NET, WP_KEY, WP_STEP, WP_BLOCKS, WP_EXCEL, WP_SETS, WP_TABLES, WP_HISTORY, WP_DATASET, WP_ASK, WP_FN };
/* how: who does it. WP_CALL: wk_do_call with op, a WK_. need: P path, L its line, 2 to, f from, k key, q sql, m command, c columns, v version, d rows or from, r rows or start and count; w: it may wait */
typedef struct { const char *name; int how, op; const char *need; } WpOp;
static const WpOp wp_ops[] = {
    {"sql", WP_SQL, 0, "Pqw"}, {"doc", WP_DOC, 0, "Pmw"}, {"key", WP_KEY, 0, "PLw"}, {"step", WP_STEP, 0, "Pw"}, {"blocks", WP_BLOCKS, 0, ""}, {"excel", WP_EXCEL, 0, "w"}, {"partitions", WP_SETS, 0, "Pw"}, {"tables", WP_TABLES, 0, "Pw"}, {"history", WP_HISTORY, 0, "Pw"}, {"dataset", WP_DATASET, 0, "Pw"}, {"config", WP_ASK, 0, "Pw"}, {"package", WP_ASK, 1, "w"}, {"nested", WP_ASK, 2, "w"}, {"autosave", WP_ASK, 3, ""}, {"view", WP_ASK, 4, "w"}, {"link", WP_ASK, 5, "w"}, {"office", WP_ASK, 6, "w"}, {"ffmpeg", WP_ASK, 7, "w"}, {"search", WP_ASK, 8, "w"}, {"read", WP_READ, 0, "P"}, {"count", WP_COUNT, 0, "P"}, {"stat", WP_STAT, 0, "P"}, {"versions", WP_VERSIONS, 0, "P"},
    {"check", WP_CALL, WK_CHECK, "P"}, {"verify", WP_CALL, WK_VERIFY, "P"}, {"digest", WP_CALL, WK_DIGEST, "P"},
    {"write", WP_ROWS, WK_WRITE, "PLdw"}, {"append", WP_ROWS, WK_APPEND, "PLdw"}, {"upsert", WP_ROWS, WK_UPSERT, "PLdkw"}, {"delete", WP_CALL, WK_DELETE, "PLrw"},
    {"drop_columns", WP_CALL, WK_DROP_COLUMNS, "PLcw"}, {"rename_column", WP_CALL, WK_RENAME_COLUMN, "PLf2w"}, {"compact", WP_CALL, WK_COMPACT, "PLw"}, {"clean", WP_CALL, WK_CLEAN, "PLw"},
    {"restore", WP_CALL, WK_RESTORE, "PLvw"}, {"drop_versions", WP_CALL, WK_DROP_VERSIONS, "PLvw"}, {"fec_add", WP_CALL, WK_FEC_ADD, "PLw"}, {"fec_repair", WP_CALL, WK_FEC_REPAIR, "PLw"},
    {"sign", WP_CALL, WK_SIGN, "PLkw"}, {"check_sign", WP_CALL, WK_CHECK_SIGN, "Pk"}, {"copy", WP_CALL, WK_COPY, "P2w"}, {"backup", WP_CALL, WK_DB_BACKUP, "P2w"}, {"move", WP_CALL, WK_DB_MOVE, "P2w"},
    {"import", WP_CALL, WK_DB_IMPORT, "PLfw"}, {"export", WP_CALL, WK_DB_EXPORT, "P2w"}, {"archive", WP_ARCHIVE, 0, "w"}, {"family", WP_FAMILY, 0, "Pw"},
    {"seal", WP_ASK, 10, "w"}, {"users", WP_ASK, 11, "w"}, {"replica", WP_ASK, 12, "w"}, {"folder", WP_ASK, 13, "w"}, {"mount", WP_ASK, 14, "w"}, {"lease", WP_ASK, 15, "w"}, {"channel", WP_ASK, 16, "w"}, {"tidy", WP_ASK, 17, "w"}, {"nodes", WP_ASK, 18, ""}, {"machine", WP_ASK, 19, ""}, {"graphs", WP_ASK, 20, "w"}, {"about", WP_ASK, 21, "w"}, {"addon", WP_ASK, 22, "w"}, {"files", WP_ASK, 23, "w"}, {"descriptions", WP_ASK, 24, "w"}, {"filelog", WP_ASK, 25, "w"}, {"identity", WP_ASK, 26, "w"},
    {"net", WP_NET, 0, "w"}
};
static const WpOp wp_op_fn = {"call", WP_FN, 0, "w"};               /* vcol_port_call; not among those of VCOL_WORK_START */
#define WP_NAMES " op path database table sql params command columns start count version deep rows from to key password percent fix replace kind target tables strict " \
    "level versioned label keep_days scope order priority first next guard as cap address server task how late proto sheet every no_names tables cut plain files append far paths most who limit skip" AP_NAMES VP_NAMES VPQ_NAMES

typedef struct WpTask {
    uint64_t id; struct WpTask *next;                                /* all of them, the newest first */
    const WpOp *op; WkTask *t;
    LpOpt o;                                                         /* the options: all texts below belong to it */
    const char *path, *database, *table, *sql, *from, *key, *as, *cap;
    char *at;                                                        /* path, or the address of the table */
    VdbExcel x; int excel;
    int deep, guard;                                          /* guard: 1: commands may not name files, 2: they may not change anything */
    const char *const *columns; uint32_t ncolumns;
    VdbCell *cells; uint32_t ncells;
    uint64_t *rows; WJBuf data;                                      /* rows as numbers; as JSON lines, or the command */
    WkCall c; W5Write w; VdbConvert conv; uint64_t version;
    vcol_work_fn fn; vcol_work_over told; uintptr_t ctx;             /* WP_FN: its result goes to told, so it is forgotten from the begin */
    int over, forgotten;
    uint32_t far;                                                    /* 1 + how far it is, of 1000; 0: not known */
    uint64_t mail;                                                   /* the box it goes to with "next"; 0: none */
    uint64_t order;                                                  /* in which they were done */
    int64_t rc; char err[512]; WJBuf out;                            /* the result as JSON; none: {"result":rc} */
} WpTask;
static struct { pthread_mutex_t lock; pthread_cond_t some; WpTask *all; uint64_t last, done; } wp = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, NULL, 0, 0};
#define WP_LOCK() VCOL_LOCK(&wp.lock, "tasks of the packages")
#define WP_UNLOCK() VCOL_UNLOCK(&wp.lock)

static void wp_free(WpTask *e) {
    if (!e) return;
    wk_free(e->t);
    for (uint32_t k = 0; k < e->ncells; k++) free((void *)(uintptr_t)e->cells[k].p);
    free(e->cells); free((void *)(uintptr_t)e->columns); free((void *)(uintptr_t)e->conv.tables); free(e->rows); free(e->data.p); free(e->out.p); free(e->at);
    lp_close(&e->o);
    free(e);
}
static void wp_cut(const WpTask *e) { WpTask **p = &wp.all; while (*p && *p != e) p = &(*p)->next; if (*p) *p = e->next; }      /* the lock is held */
static WpTask *wp_find(uint64_t id, int fn) { WpTask *e = wp.all; while (e && (e->id != id || (e->forgotten && !(fn && e->fn)))) e = e->next; return e; }      /* fn: also functions */
#ifndef _WIN32
static void wp_forked(void) { pthread_mutex_init(&wp.lock, NULL); pthread_cond_init(&wp.some, NULL); wp.all = NULL; }      /* the tasks are those of the parent */
static void wp_first(void) { pthread_atfork(NULL, NULL, wp_forked); }
#endif

/* ================================================================ the work */

static void wp_n(WJBuf *b, uint64_t v) { char t[24]; snprintf(t, sizeof t, "%llu", (unsigned long long)v); vu_s(b, t); }
static void wp_i(WJBuf *b, int64_t v) { char t[24]; snprintf(t, sizeof t, "%lld", (long long)v); vu_s(b, t); }
/* as JSON: numbers as they are, decimals, dates and bytes (as hex) as texts */
static void wp_cell(WJBuf *b, const VdbCell *c) {
    static const char hex[] = "0123456789abcdef";
    char t[40];
    switch (c->type) {
    case VDB_T_NULL: vu_s(b, "null"); return;
    case VDB_T_BOOL: vu_s(b, c->i ? "true" : "false"); return;
    case VDB_T_INT: wp_i(b, c->i); return;
    case VDB_T_FLOAT:
        if (!isfinite(c->f)) { vu_q(b, isnan(c->f) ? "NaN" : c->f > 0 ? "Infinity" : "-Infinity"); return; }
        snprintf(t, sizeof t, "%.17g", c->f);
        for (char *p = t; *p; p++) if (*p == ',') *p = '.';           /* the language of the program */
        vu_s(b, t);
        return;
    case VDB_T_JSON: if (c->n) wjb_put(b, c->p, c->n); else vu_s(b, "null"); return;
    case VDB_T_BYTES:
        vu_s(b, "\"");
        for (uint64_t k = 0; k < c->n; k++) { const uint8_t x = (uint8_t)c->p[k]; const char h[2] = {hex[x >> 4], hex[x & 15]}; wjb_put(b, h, 2); }
        vu_s(b, "\"");
        return;
    default: wj_quote((const uint8_t *)(c->p ? c->p : ""), c->n, 0, b);
    }
}
static int wp_result(WJBuf *b, VdbResult *r, char *err, size_t errlen) {
    const uint32_t nc = vdb_result_cols(r);
    const uint64_t n = vdb_result_rows(r);
    vu_s(b, "{\"columns\":[");
    for (uint32_t c = 0; c < nc; c++) { if (c) vu_s(b, ","); vu_q(b, vdb_result_name(r, c)); }
    vu_s(b, "],\"rows\":[");
    for (uint64_t k = 0; k < n; k++) {
        vu_s(b, k ? ",[" : "[");
        for (uint32_t c = 0; c < nc; c++) {
            const VdbCell *x = vdb_result_cell(r, k, c);
            if (!x) return vu_fail(err, errlen, VU_E_LIMIT, "row %llu: out of memory", VU_U(k));
            if (c) vu_s(b, ",");
            wp_cell(b, x);
        }
        vu_s(b, "]");
        if (k % 1024 == 0 && wk_stopped()) return vu_fail(err, errlen, WK_GONE, "cancelled");
    }
    vu_s(b, "],\"changed\":"); wp_n(b, vdb_result_changed(r));
    vu_s(b, ",\"last_id\":"); wp_i(b, vdb_result_last_id(r));
    vu_s(b, ",\"notice\":"); vu_q(b, vdb_result_notice(r)); vu_s(b, "}");
    return 0;
}
static int wp_open(const WpTask *e, Vdb **d, char *err, size_t errlen) {
    VdbOpt o;
    memset(&o, 0, sizeof o);
    o.keep_days = e->w.keep_days; o.read_only = (e->guard & 2) != 0;
    int rc = vdb_open(e->path, &o, d, err, errlen);
    if (rc) return rc;
    (*d)->no_files = e->guard & 1;
    vdb_limits(*d, 0, wk_stop_flag());
    if (e->cap) rc = rg_cap_make(e->cap, e->path, &(*d)->cap, err, errlen);      /* first of all: the permissions of a user of vcol net */
    if (!rc && e->as) rc = vdb_as(*d, e->as, err, errlen);
    if (!rc && e->database) rc = vdb_use(*d, e->database, err, errlen);
    if (rc) { char x[200]; (void)vdb_close(*d, x, sizeof x); *d = NULL; }
    return rc;
}
static int wp_close(Vdb *d, int rc, char *err, size_t errlen) { char x[512] = ""; const int r = vdb_close(d, rc ? x : err, rc ? sizeof x : errlen); return rc ? rc : r; }
static int64_t wp_sql(WpTask *e, char *err, size_t errlen) {
    Vdb *d = NULL;
    int rc = wp_open(e, &d, err, errlen), n = 0;
    if (rc) return rc;
    vu_s(&e->out, "[");
    for (const char *s = e->sql; !rc && s;) {
        while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n' || *s == ';') s++;
        if (!*s) break;
        const char *rest = NULL;
        VdbResult *r = NULL;
        if (wk_stopped()) rc = vu_fail(err, errlen, WK_GONE, "cancelled");
        else if (!(rc = vdb_exec(d, s, e->cells, e->ncells, &rest, &r, err, errlen))) { if (n++) vu_s(&e->out, ","); rc = wp_result(&e->out, r, err, errlen); }
        vdb_result_free(r);
        s = rest;
    }
    vu_s(&e->out, "]");
    return wp_close(d, rc, err, errlen);
}
static int64_t wp_doc(WpTask *e, char *err, size_t errlen) {
    Vdb *d = NULL;
    int rc = wp_open(e, &d, err, errlen);
    if (rc) return rc;
    rc = vdb_doc(d, (const char *)e->data.p, e->data.n, &e->out, err, errlen);
    return wp_close(d, rc, err, errlen);
}
/* what was put into b from `from` on: NaN and Infinity, which JSON does not have, as texts */
static void wp_strict(WJBuf *b, uint64_t from) {
    int odd = 0, in = 0;
    for (uint64_t k = from; k < b->n && !odd; k++) {
        const uint8_t c = b->p[k];
        if (in) { if (c == '\\') k++; else if (c == '"') in = 0; }
        else if (c == '"') in = 1;
        else odd = c == 'N' || c == 'I';
    }
    if (!odd) return;
    WJBuf t = {0};
    in = 0;
    for (uint64_t k = from; k < b->n;) {
        const uint8_t *p = b->p + k;
        const uint64_t left = b->n - k;
        if (!in) {
            const uint64_t w = left >= 3 && !memcmp(p, "NaN", 3) ? 3 : left >= 8 && !memcmp(p, "Infinity", 8) ? 8 : left >= 9 && !memcmp(p, "-Infinity", 9) ? 9 : 0;
            if (w) { vu_s(&t, "\""); wjb_put(&t, p, w); vu_s(&t, "\""); k += w; continue; }
        }
        const uint64_t w = in && *p == '\\' && left > 1 ? 2 : 1;
        if (w == 1 && *p == '"') in = !in;
        wjb_put(&t, p, w);
        k += w;
    }
    b->n = from;
    wjb_put(b, t.p, t.n);
    free(t.p);
}
static int64_t wp_read(WpTask *e, char *err, size_t errlen) {
    W5Many *s = e->c.version ? w5set_open_at(e->at, 2, e->c.version, err, errlen) : w5set_open(e->at, 2, err, errlen);
    if (!s) return wk_said(1, err);
    const uint32_t nc = e->columns ? e->ncolumns : w5set_ncols(s);
    uint32_t *col = (uint32_t *)edit_xcalloc((nc + 1ull) * 4);
    W5Val *v = (W5Val *)edit_xcalloc((nc + 1ull) * sizeof *v);
    WJBuf names = {0}, *b = &e->out;
    uint64_t *end = (uint64_t *)edit_xcalloc((nc + 1ull) * 8), n = 0, all = 0;
    int64_t rc = 0;
    for (uint32_t c = 0; c < nc && !rc; c++) {
        const int64_t at = e->columns ? w5set_find_col(s, (const uint8_t *)e->columns[c], (uint32_t)strlen(e->columns[c])) : (int64_t)c;
        if (at < 0) { rc = vu_fail(err, errlen, VU_E_NOTFOUND, "no column '%s'", e->columns[c]); break; }
        col[c] = (uint32_t)at;
        uint32_t nl;
        const uint8_t *nm = w5set_col_name(s, col[c], &nl);
        if (c) vu_s(&names, ",");
        wj_quote(nm, nl, 0, &names); vu_s(&names, ":");
        end[c] = names.n;
    }
    const uint64_t rows = w5set_rows(s);
    if (!rc) { vu_s(b, "{\"rows\":"); wp_n(b, rows); vu_s(b, ",\"data\":["); }
    if (!rc && nc && e->c.start < rows) {
        const W5ScanOpt so = {.cols = col, .nc = nc, .start = e->c.start, .count = e->c.count, .batch_bytes = 16ull << 20};
        W5Scan *sc = w5scan_open_opt(s, &so, err, errlen);
        int more = sc ? 0 : -1;
        while (sc && !rc && (more = w5scan_next(sc, v, &n, err, errlen)) == 1) {
            for (uint64_t r = 0; r < n && !rc; r++) {
                vu_s(b, all++ ? ",{" : "{");
                for (uint32_t c = 0; c < nc && !rc; c++) {
                    const uint64_t a = c ? end[c - 1] : 0;
                    wjb_put(b, names.p + a, end[c] - a);
                    const uint64_t cell = b->n;
                    if (w5v_json(&v[c], r, 0, b)) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "column '%s': JSON cannot hold its values", e->columns ? e->columns[c] : "?");
                    else wp_strict(b, cell);
                }
                vu_s(b, "}");
            }
            for (uint32_t c = 0; c < nc; c++) w5v_free(&v[c]);
            if (!rc && wk_stopped()) rc = vu_fail(err, errlen, WK_GONE, "cancelled");
        }
        if (!rc && more < 0) rc = wk_said(1, err);
        w5scan_close(sc);
    }
    if (!rc) vu_s(b, "]}");
    free(col); free(v); free(end); free(names.p);
    w5set_close(s);
    return rc;
}
static int64_t wp_versions(WpTask *e, char *err, size_t errlen) {
    W5VersionInfo *v = NULL;
    uint32_t n = 0;
    if (w5_versions(e->at, &v, &n, err, errlen)) return wk_said(1, err);
    WJBuf *b = &e->out;
    vu_s(b, "[");
    for (uint32_t k = 0; k < n; k++) {
        vu_s(b, k ? ",{\"version\":" : "{\"version\":"); wp_n(b, v[k].version); vu_s(b, ",\"rows\":"); wp_n(b, v[k].rows); vu_s(b, ",\"bytes\":"); wp_n(b, v[k].bytes);
        vu_s(b, ",\"time\":"); wp_i(b, v[k].time); vu_s(b, ",\"until\":"); wp_i(b, v[k].until);
        const char *const t[] = {v[k].what, v[k].label, v[k].scope}, *const name[] = {",\"what\":", ",\"label\":", ",\"scope\":"};
        for (int z = 0; z < 3; z++) { vu_s(b, name[z]); if (t[z]) vu_q(b, t[z]); else vu_s(b, "null"); }
        vu_s(b, "}");
    }
    vu_s(b, "]");
    w5_versions_free(v, n);
    return 0;
}
/* the rows get the types of the table; those they do not have become nulls, or the default of a database */
static int wp_fit(const char *at, VuBatch *b, int every, char *err, size_t errlen) {
    VuSchema s, q;
    memset(&s, 0, sizeof s);
    int rc = vu_schema_read(at, &s, err, errlen);
    if (!rc && s.n) {
        q = s; q.n = 0;
        q.f = (VuField *)edit_xcalloc((s.n + 1ull) * sizeof *q.f);
        for (uint32_t k = 0; k < s.n; k++) {
            int there = every;
            for (uint32_t c = 0; !there && c < b->n; c++) there = b->in[c].name_len == s.f[k].name_len && !memcmp(b->in[c].name, s.f[k].name, s.f[k].name_len);
            if (there) { q.f[q.n] = s.f[k]; q.f[q.n++].nullable = 1; }
        }
        rc = vu_coerce(b, &q, 1, VU_BAD_FAIL, NULL, NULL, err, errlen);
        free(q.f);                                                   /* the names are those of s */
    }
    vu_schema_free(&s);
    return rc;
}
static int64_t wp_rows(WpTask *e, char *err, size_t errlen) {
    VuBatch b;
    memset(&b, 0, sizeof b);
    int64_t rc = 0;
    int r;
    if (e->from) {
        const char *dot = strrchr(e->from, '.');
        W5XlsxRead how; memset(&how, 0, sizeof how); how.sheet = lp_text(&e->o, "sheet");
        r = dot && (!v9_strcasecmp(dot, ".xlsx") || !v9_strcasecmp(dot, ".xlsm")) ? w5_read_xlsx(e->from, &how, &b.in, &b.n, &b.keep, err, errlen) : dot && !strcmp(dot, ".csv") ? w5_read_csv(e->from, &b.in, &b.n, &b.keep, err, errlen) : w5_read_jsonl(e->from, &b.in, &b.n, &b.keep, err, errlen);
    } else r = jsonl_rows("rows", e->data.p, e->data.n, &b.in, &b.n, &b.keep, err, errlen);
    if (r < 0) { w5b_keep_free(&b.keep); return wk_said(1, err); }
    b.rows = b.n ? b.in[0].rows : 0;
    if (e->table) {                                                  /* through the rules of the database */
        Vdb *d = NULL;
        W5Op op;
        memset(&op, 0, sizeof op);
        if (!(rc = wp_open(e, &d, err, errlen))) {
            char x[400] = "";
            VuSchema said;                                           /* a table that nobody described takes the types of its first rows */
            memset(&said, 0, sizeof said);
            const int known = !vu_schema_read(e->at, &said, x, sizeof x) && said.n;
            vu_schema_free(&said);
            if (known) rc = wp_fit(e->at, &b, 0, err, errlen);
            op.op = e->op->op == WK_UPSERT ? W5OP_UPSERT : W5OP_APPEND; op.in = b.in; op.ncols = b.n; op.key = e->op->op == WK_UPSERT ? e->key : NULL;
            if (!rc) rc = vdb_change(d, e->table, &op, 1, err, errlen);
            rc = wp_close(d, (int)rc, err, errlen);
        }
    } else {
        uint64_t gen;
        if (e->op->op != WK_WRITE) rc = wp_fit(e->at, &b, 1, err, errlen);
        if (!rc) rc = wk_said((e->op->op == WK_WRITE ? w5_write(e->at, b.in, b.n, &e->w, err, errlen) : e->op->op == WK_APPEND ? w5_append(e->at, b.in, b.n, &e->w, &gen, err, errlen)
            : w5_upsert(e->at, e->key, b.in, b.n, &e->w, err, errlen)) != 0, err);
    }
    if (!rc) { vu_s(&e->out, "{\"rows\":"); wp_n(&e->out, b.rows); if (e->version) { vu_s(&e->out, ",\"version\":"); wp_n(&e->out, e->version); } vu_s(&e->out, "}"); }
    vu_batch_free(&b);
    return rc;
}
static int64_t wp_call(WpTask *e, char *err, size_t errlen) {
    char hex[65] = "";
    uint64_t size = 0;
    WkCall c = e->c;
    int64_t rc;
    if (c.op == WK_VERIFY) {
        if (!(c.h = w5set_open(e->at, 2, err, errlen))) return wk_said(1, err);
        rc = wk_do_call(&c, err, errlen);
        w5set_close((W5Many *)c.h);
        return rc;
    }
    if (c.op == WK_DIGEST) { c.out = hex; c.nfound = &size; }
    if (c.op == WK_CHECK_SIGN) c.out = hex;
    if (c.op == WK_DB_IMPORT || c.op == WK_DB_EXPORT) c.out = &e->out;
    rc = wk_do_call(&c, err, errlen);
    if (rc < 0) return rc;
    if (c.op == WK_DIGEST) { vu_s(&e->out, "{\"sha256\":"); vu_q(&e->out, hex); vu_s(&e->out, ",\"bytes\":"); wp_n(&e->out, size); vu_s(&e->out, "}"); }
    if (c.op == WK_CHECK_SIGN) { vu_s(&e->out, "{\"fingerprint\":"); vu_q(&e->out, hex); vu_s(&e->out, "}"); }
    if (e->version) { vu_s(&e->out, "{\"version\":"); wp_n(&e->out, e->version); vu_s(&e->out, "}"); }
    return rc;
}
static int64_t wp_net_do(WpTask *e, char *err, size_t errlen) {      /* its options were looked at by wp_options */
    LpOpt *o = &e->o;
    VsoDo n;
    memset(&n, 0, sizeof n);
    n.what = lp_text(o, "do"); n.address = lp_text(o, "address"); n.key = lp_text(o, "key"); n.password = lp_text(o, "password"); n.server = lp_text(o, "server");
    n.path = lp_text(o, "path"); n.to = lp_text(o, "to"); n.from = lp_text(o, "from"); n.replace = lp_flag(o, "replace");
    if (e->data.n) { n.task = (const char *)e->data.p; n.ntask = e->data.n; }
    if (n.what && !strcmp(n.what, "open")) return vcol_far_open(n.address, n.key, n.password, n.server, n.path, &e->out, err, errlen);
    if (n.what && !strcmp(n.what, "close")) { const int64_t far = lp_in(o, o->x, "far", 0, 1, INT64_MAX); return far ? vcol_far_close(far, err, errlen) : vu_fail(err, errlen, VU_E_ARG, "'far' is the number that open gave"); }
    return vso_do(&n, &e->out, err, errlen);
}
static int64_t wp_key(WpTask *e, char *err, size_t errlen) {         /* a command for keys, from another node of a cluster (db/nosql/cluster.c) */
    Vdb *d = NULL; char x[200];
    int rc = wp_open(e, &d, err, errlen);
    if (!rc) rc = vdb_key_task(d, (const char *)e->data.p, e->data.n, &e->out, err, errlen);
    if (d) (void)vdb_close(d, x, sizeof x);
    return rc;
}
static int64_t wp_step(WpTask *e, char *err, size_t errlen) {        /* a run of commands that is gone through from outside (db/code/step.c); it lives in this process, not in the task */
    Vdb *d = NULL; char x[200];
    int rc = wp_open(e, &d, err, errlen);
    if (!rc && !e->data.n) rc = vu_fail(err, errlen, VU_E_ARG, "'command' is not given: {\"do\": ..}");
    if (!rc) { wjb_put(&e->data, "", 1); e->data.n--; rc = vdb_code_step(d, (const char *)e->data.p, &e->out, err, errlen); }
    if (d) (void)vdb_close(d, x, sizeof x);
    return rc;
}
static int64_t wp_blocks(WpTask *e, char *err, size_t errlen) {      /* see utils/blocks/blocks.h. Without a path the command names it */
    Vdb *d = NULL; char x[200];
    if (!e->data.n) return vu_fail(err, errlen, VU_E_ARG, "'command' is not given: {\"do\": ..}");
    const int guard = e->guard; e->guard |= 2;
    int rc = e->path ? wp_open(e, &d, err, errlen) : 0;
    if (!rc) rc = vcol_blocks_at(d, guard, (const char *)e->data.p, e->data.n, &e->out, err, errlen);
    if (d) (void)vdb_close(d, x, sizeof x);
    return rc;
}
static int64_t wp_dataset(WpTask *e, char *err, size_t errlen) {     /* see utils/dataset/dataset.h. The data is only read */
    Vdb *d = NULL; char x[200];
    if (!e->data.n) return vu_fail(err, errlen, VU_E_ARG, "'command' is not given: {\"do\": ..}");
    const int guard = e->guard; e->guard |= 2;
    int rc = wp_open(e, &d, err, errlen);
    if (!rc) { wjb_put(&e->data, "", 1); e->data.n--; rc = vcol_dataset_at(d, guard, (const char *)e->data.p, &e->out, err, errlen); }
    if (d) (void)vdb_close(d, x, sizeof x);
    return rc;
}
/* config, package, nested, view, link, office, ffmpeg, search: "command" says all of it, also the names of files. So a task that may not name files, or not change them, cannot be one of these; vcol net does not take them either */
static int64_t wp_ask(WpTask *e, char *err, size_t errlen) {
    if (!e->data.n) return vu_fail(err, errlen, VU_E_ARG, "'command' is not given: {\"do\": ..}");
    if (e->guard || e->cap) return vu_fail(err, errlen, VU_E_PERM, "this task names files, which is not allowed here");
    wjb_put(&e->data, "", 1); e->data.n--; const char *ask = (const char *)e->data.p;
    if (e->op->op >= 10) {
        static int (*const calls[])(const char *, uint64_t, WJBuf *, char *, size_t) = {vcol_seal, vcol_users, vcol_replica, vcol_folder, vcol_mount, vcol_lease, vcol_channel, vcol_tidy, vcol_nodes, vcol_machine, vcol_graphs, vcol_about, vcol_addon_do, vcol_files, vcol_notes, vcol_filelog, vcol_identity};
        return calls[e->op->op - 10](ask, e->data.n, &e->out, err, errlen);
    }
    if (e->op->op == 4) return vcol_view(ask, e->data.n, &e->out, err, errlen);
    if (e->op->op == 5) return vcol_link(ask, e->data.n, &e->out, err, errlen);
    if (e->op->op == 8) return vcol_search(ask, e->data.n, &e->out, err, errlen);
    if (e->op->op >= 6) return (e->op->op == 6 ? vcol_office : vcol_ffmpeg)(ask, e->data.n, &e->out, err, errlen);
    return !e->op->op ? vcol_config(e->path, ask, e->data.n, &e->out, err, errlen) : e->op->op == 3 ? vcol_autosave(ask, e->data.n, &e->out, err, errlen) : e->op->op == 1 ? vcol_package(ask, e->data.n, &e->out, err, errlen) : vcol_nested(ask, e->data.n, &e->out, err, errlen);
}
static int64_t wp_excel(WpTask *e, char *err, size_t errlen) {
    if (e->excel == 1) return w5_xlsx_sheets(e->from, &e->out, err, errlen) ? vu_classify(0, err) : 0;
    return e->excel == 2 ? vdb_excel_in(e->from, e->path, &e->x, &e->out, err, errlen) : vdb_excel_out(e->path, e->c.to, &e->x, &e->out, err, errlen);
}
static void wp_far(void *ctx, const char *step, uint64_t done, uint64_t total) {
    WpTask *e = (WpTask *)ctx;
    if (step && total && !strcmp(step, "running")) __atomic_store_n(&e->far, 1 + (uint32_t)((double)done / (double)total * 1000), __ATOMIC_RELAXED);      /* the other steps are only parts of a task */
}
static int64_t wp_one(WpTask *e, char *err, size_t errlen) {
    uint64_t n = 0;
    int rc;
    VU_ERR;
    e->o.err = err; e->o.errlen = errlen;                            /* what is wrong with an option may be found only now */
    switch (e->op->how) {
    case WP_SQL: return wp_sql(e, err, errlen);
    case WP_DOC: return wp_doc(e, err, errlen);
    case WP_KEY: return wp_key(e, err, errlen);
    case WP_STEP: return wp_step(e, err, errlen);
    case WP_BLOCKS: return wp_blocks(e, err, errlen);
    case WP_DATASET: return wp_dataset(e, err, errlen);
    case WP_ASK: return wp_ask(e, err, errlen);
    case WP_EXCEL: return wp_excel(e, err, errlen);
    case WP_READ: return wp_read(e, err, errlen);
    case WP_COUNT: if ((rc = vu_count(e->at, &n, err, errlen))) return rc; wp_n(&e->out, n); return 0;
    case WP_STAT: return vu_stats(e->at, e->deep, &e->out, err, errlen);
    case WP_VERSIONS: return wp_versions(e, err, errlen);
    case WP_FN: return e->fn(e->ctx);
    case WP_ARCHIVE: return ap_do(&e->o, NULL, 0, &e->out, 1, wk_stop_flag(), err, errlen);
    case WP_SETS: return vpq_do(&e->o, &e->out, err, errlen);
    case WP_TABLES: return ptq_do(&e->o, &e->out, err, errlen);
    case WP_HISTORY: return vhq_do(&e->o, &e->out, err, errlen);
    case WP_FAMILY: return vp_do(&e->o, &e->out, err, errlen);
    case WP_NET: return wp_net_do(e, err, errlen);
    case WP_ROWS: return wp_rows(e, err, errlen);
    default: return wp_call(e, err, errlen);
    }
}
static int64_t wp_run(void *ctx, char *err, size_t errlen) {          /* a span of the trace, by the name of the task */
    WpTask *e = (WpTask *)ctx;
    const int see = !v9_work && e->op->how != WP_FN;
    const vcol_span s = vcol_trace_start_span(e->op->name);
    if (see) vcol_progress(wp_far, ctx);
    const int64_t rc = wp_one(e, err, errlen);
    if (see) vcol_progress(NULL, NULL);
    vcol_trace_end_span(&s);
    return rc;
}
static void wp_done(void *tag, int64_t rc, const char *err) {
    WpTask *e = (WpTask *)tag;
    WP_LOCK();
    e->rc = rc; e->over = 1; e->order = ++wp.done;
    snprintf(e->err, sizeof e->err, "%s", err ? err : "");
    const int gone = e->forgotten;
    if (gone) wp_cut(e);
    pthread_cond_broadcast(&wp.some);
    WP_UNLOCK();
    if (gone && e->told) e->told(e->ctx, rc);
    if (gone) wp_free(e);
}

/* ================================================================ the options */

static int wp_params(WpTask *e) {
    LpOpt *o = &e->o;
    const int64_t x = ov_get(&o->d, o->x, "params");
    if (x < 0 || o->d.node[x].t == WJ_NULL) return 0;
    if (o->d.node[x].t != WJ_ARR) return lp_bad(o, "params", "a list");
    e->ncells = o->d.node[x].n;
    e->cells = (VdbCell *)edit_xcalloc((e->ncells + 1ull) * sizeof *e->cells);
    uint64_t at = (uint64_t)x + 1;
    for (uint32_t k = 0; k < e->ncells; k++, at = wj_next(&o->d, at)) {
        const WJNode *v = &o->d.node[at];
        VdbCell *c = &e->cells[k];
        WJBuf t = {0};
        switch (v->t) {
        case WJ_NULL: c->type = VDB_T_NULL; continue;
        case WJ_FALSE: case WJ_TRUE: c->type = VDB_T_BOOL; c->i = v->t == WJ_TRUE; continue;
        case WJ_INT: c->type = VDB_T_INT; c->i = v->v.i; continue;
        case WJ_FLOAT: c->type = VDB_T_FLOAT; c->f = v->v.f; continue;
        case WJ_STR: case WJ_BIG: c->type = v->t == WJ_STR ? VDB_T_TEXT : VDB_T_DECIMAL; wjb_put(&t, o->d.text + v->v.s.a, v->v.s.b); break;
        default: c->type = VDB_T_JSON; wj_dump(&o->d, at, 0, &t);
        }
        c->n = t.n;
        wjb_put(&t, "", 1);
        c->p = (const char *)t.p;
    }
    return 0;
}
/* rows: [{..}, ..] -> JSON lines, [7, 9] -> numbers */
static int wp_given(WpTask *e, int numbers) {
    LpOpt *o = &e->o;
    const int64_t x = ov_get(&o->d, o->x, "rows");
    if (x < 0 || o->d.node[x].t == WJ_NULL) return 0;
    const uint32_t n = o->d.node[x].n;
    if (o->d.node[x].t != WJ_ARR || !n) return lp_bad(o, "rows", "a list with something in it");
    if (numbers) e->rows = (uint64_t *)edit_xcalloc((n + 1ull) * 8);
    uint64_t at = (uint64_t)x + 1;
    for (uint32_t k = 0; k < n; k++, at = wj_next(&o->d, at)) {
        const WJNode *v = &o->d.node[at];
        if (numbers ? v->t != WJ_INT || v->v.i < 0 : v->t != WJ_OBJ) return lp_bad(o, "rows", numbers ? "a list of row numbers" : "a list of objects");
        if (numbers) e->rows[k] = (uint64_t)v->v.i;
        else { wj_dump(&o->d, at, 0, &e->data); vu_s(&e->data, "\n"); }
    }
    e->c.nrows = numbers ? n : 0;
    return 0;
}
/* a command that only reads does not wait for the changes of others */
static int wp_only_reads(const char *t) {
    static const char *const words[] = {"select", "values", "show", "\"find\"", "\"aggregate\"", "\"count\"", "\"distinct\""};
    while (*t == ' ' || *t == '\t' || *t == '\r' || *t == '\n' || *t == '{') t++;
    for (size_t k = 0; k < sizeof words / sizeof *words; k++) {
        const char *w = words[k], *p = t;
        while (*w && (*p | (*p >= 'A' && *p <= 'Z' ? 32 : 0)) == *w) { w++; p++; }
        if (!*w) return 1;
    }
    return 0;
}
static uint64_t wp_box(LpOpt *o) {                                   /* "next": true is box 1 */
    const WJNode *b = lp_get(o, o->x, "next");
    return !b || b->t == WJ_FALSE ? 0 : b->t == WJ_TRUE ? 1 : (uint64_t)lp_in(o, o->x, "next", 0, 1, INT64_MAX);
}
static int wp_order(LpOpt *o, WkJob *j) {
    const char *t;
    j->priority = (int)lp_in(o, o->x, "priority", 0, -8, 7);
    if ((t = lp_text(o, "order"))) { if (!strcmp(t, "stack")) j->order = WK_STACK; else if (strcmp(t, "queue")) lp_bad(o, "order", "queue or stack"); }
    if (lp_flag(o, "first")) j->flags |= WK_FIRST;
    return o->rc;
}
static int wp_options(WpTask *e, WkJob *j) {
    LpOpt *o = &e->o;
    const char *op = lp_text(o, "op"), *t;
    if (e->fn) e->op = &wp_op_fn;
    for (size_t k = 0; op && k < sizeof wp_ops / sizeof *wp_ops; k++) if (!strcmp(wp_ops[k].name, op)) e->op = &wp_ops[k];
    if (!e->op) { if (!o->rc) o->rc = vu_fail(o->err, o->errlen, VU_E_ARG, "'%.60s' is no task", op ? op : ""); return o->rc; }
    if (e->op->how == WP_NET) {                                      /* paths are here or there, so there is no line of a file but for the one that is fetched */
        static const char *const texts[] = {"do", "address", "key", "password", "server", "path", "to", "from"};
        for (size_t k = 0; k < sizeof texts / sizeof *texts && !o->rc; k++) (void)lp_text(o, texts[k]);
        const int64_t x = ov_get(&o->d, o->x, "task");
        if (x >= 0 && o->d.node[x].t != WJ_NULL) { if (o->d.node[x].t != WJ_OBJ) lp_bad(o, "task", "an object"); else wj_dump(&o->d, (uint64_t)x, 0, &e->data); }
        (void)lp_flag(o, "replace");
        j->file = lp_text(o, "to"); j->flags |= WK_WAITS; e->mail = wp_box(o);
        return o->rc ? o->rc : wp_order(o, j);
    }
    if (e->op->how == WP_FAMILY) {                                   /* its words mean other things: "version" may be a name. Calls for one dataset go in their order */
        if (!vp_check(o)) return o->rc;
        j->file = e->path = lp_text(o, "path"); j->flags |= WK_WAITS; e->mail = wp_box(o);
        return wp_order(o, j);
    }
    e->path = lp_text(o, "path"); e->database = lp_text(o, "database"); e->table = lp_text(o, "table"); e->sql = lp_text(o, "sql"); e->from = lp_text(o, "from"); e->key = lp_text(o, "key"); e->as = lp_text(o, "as"); e->cap = lp_text(o, "cap");
    const char *to = lp_text(o, "to"), *pass = lp_text(o, "password"), *scope = lp_text(o, "scope");
    e->deep = lp_flag(o, "deep"); e->mail = wp_box(o); e->guard = (int)lp_in(o, o->x, "guard", 0, 0, 3);
    e->columns = lp_texts(o, "columns", &e->ncolumns);
    w5_write_defaults(&e->w);
    e->w.level = (int)lp_in(o, o->x, "level", e->w.level, -1, 22);
    e->w.keep_days = (uint32_t)lp_in(o, o->x, "keep_days", 0, 0, 36500);
    e->w.versioned = lp_flag(o, "versioned") || e->w.keep_days; e->w.version_label = lp_text(o, "label"); e->w.scope_name = e->w.versioned ? scope : NULL;
    e->w.version_made = &e->version;
    wp_order(o, j);
    WkCall *c = &e->c;
    c->op = e->op->op; c->w = &e->w; c->pass = pass; c->to = to;
    c->start = (uint64_t)lp_in(o, o->x, "start", 0, 0, INT64_MAX); c->count = (uint64_t)lp_in(o, o->x, "count", 0, 0, INT64_MAX); c->version = (uint64_t)lp_in(o, o->x, "version", 0, 0, INT64_MAX);
    const int64_t doc = ov_get(&o->d, o->x, "command");
    if (e->op->how == WP_KEY) wj_dump(&o->d, (uint64_t)o->x, 0, &e->data);
    else if (doc >= 0) { if (o->d.node[doc].t != WJ_OBJ) lp_bad(o, "command", "an object"); else wj_dump(&o->d, (uint64_t)doc, 0, &e->data); }
    if (e->op->how == WP_SQL) wp_params(e);
    if (e->op->how == WP_ROWS) wp_given(e, 0);
    if (c->op == WK_DELETE) wp_given(e, 1);
    int line = 0;
    for (const char *p = e->op->need; *p && !o->rc; p++) switch (*p) {
        case 'P': if (!e->path || !*e->path) lp_bad(o, "path", "given"); break;
        case 'L': line = 1; break;
        case '2': if (!to || !*to) lp_bad(o, "to", "given"); break;
        case 'f': if (!e->from) lp_bad(o, "from", "given"); break;
        case 'k': if (!e->key) lp_bad(o, "key", "given"); break;
        case 'q': if (!e->sql) lp_bad(o, "sql", "given"); else line = !wp_only_reads(e->sql); break;
        case 'm': if (!e->data.n) lp_bad(o, "command", "given"); else { wjb_put(&e->data, "", 1); e->data.n--; line = !wp_only_reads((const char *)e->data.p); } break;
        case 'c': if (!e->columns) lp_bad(o, "columns", "given"); break;
        case 'v': if (!c->version) lp_bad(o, "version", "given"); break;
        case 'd': if ((e->from != NULL) == (e->data.n != 0)) lp_bad(o, "rows", "given, or 'from' (one of them)"); break;
        case 'r': if ((e->rows != NULL) == (c->count != 0)) lp_bad(o, "rows", "given, or 'start' and 'count' (one of them)"); break;
        case 'w': j->flags |= WK_WAITS; break;
        default: break;
    }
    if (o->rc) return o->rc;
    if (e->fn) {
        const int64_t h = lp_in(o, o->x, "handle", 0, INT64_MIN, INT64_MAX);
        j->file = e->path;
        if (!e->path) j->handle = (const void *)(uintptr_t)h;
        return o->rc;
    }
    if (e->op->how == WP_ARCHIVE) {                                  /* its options are looked at now, so that a mistake is an error of the start */
        int write;
        if (!ap_check(o, &write)) return o->rc;
        const int64_t h = lp_in(o, o->x, "handle", 0, 1, INT64_MAX);
        if (h) j->handle = (const void *)(uintptr_t)h;               /* a handle does one thing at a time, in the order of the calls */
        else if (write) j->file = e->path;
        return o->rc;
    }
    if (e->op->how == WP_HISTORY) {                                  /* the .vcol itself is only read */
        const char *d = lp_text(o, "do");
        if (d && strcmp(d, "state") && strcmp(d, "on") && strcmp(d, "off") && strcmp(d, "list")) return lp_bad(o, "do", "state, on, off or list");
        return o->rc;
    }
    if (e->op->how == WP_SETS || e->op->how == WP_TABLES) {
        const int change = (e->op->how == WP_SETS ? vpq_changes : ptq_changes)(lp_text(o, "do"));
        if (change < 0) return lp_bad(o, "do", e->op->how == WP_SETS ? "a command for partitions" : "list, add, drop, rename, pack or unpack");
        if (change) j->file = e->path;
        return o->rc;
    }
    if (e->op->how == WP_ROWS && e->table && c->op == WK_WRITE && vdb_is(e->path) == 1) return o->rc = vu_fail(o->err, o->errlen, VU_E_ARG, "a table of a database is not written as a whole: append, or sql");
    if (e->op->how == WP_ROWS && e->table && (lp_flag(o, "versioned") || e->w.version_label || scope)) return o->rc = vu_fail(o->err, o->errlen, VU_E_ARG, "a table of a database takes keep_days, not versioned, label or scope");
    if (e->op->how == WP_ROWS && !e->table && e->database) return lp_bad(o, "table", "given");
    if (e->op->how == WP_BLOCKS || e->op->how == WP_ASK) {            /* package and nested have none */
        if (e->op->how == WP_ASK && e->op->op == 4 && doc >= 0) { const int64_t h = lp_in(o, doc, "view", 0, 1, INT64_MAX); if (h) j->handle = (const void *)((uintptr_t)h | (uintptr_t)1 << (8 * sizeof(uintptr_t) - 2)); }      /* what is asked of one view is done in the order of the calls */
        c->path = e->path; return o->rc;
    }
    if (e->op->how == WP_EXCEL) {
        const char *what = lp_text(o, "do"); VdbExcel *x = &e->x; e->excel = !what ? 0 : !strcmp(what, "sheets") ? 1 : !strcmp(what, "import") ? 2 : !strcmp(what, "export") ? 3 : 0;
        x->sheet = lp_text(o, "sheet"); x->every = lp_flag(o, "every"); x->plain = lp_flag(o, "plain"); x->no_names = lp_flag(o, "no_names"); x->cut = lp_flag(o, "cut"); x->replace = lp_flag(o, "replace"); x->table = e->table; x->database = e->database;
        x->tables = lp_texts(o, "tables", &x->ntables); x->columns = e->columns; x->ncolumns = e->ncolumns; x->limit = c->count; if (e->excel == 3 && e->table && !x->ntables) { x->tables = &x->table; x->ntables = 1; }
        if (!e->excel) lp_bad(o, "do", "sheets, import or export"); else if (e->excel != 3 && !e->from) lp_bad(o, "from", "given: the workbook"); else if (e->excel != 1 && (!e->path || !*e->path)) lp_bad(o, "path", "given"); else if (e->excel == 3 && (!to || !*to)) lp_bad(o, "to", "given: the workbook");
        c->path = e->path; j->file = e->excel == 2 ? e->path : NULL;
        return o->rc;
    }
    e->at = e->table ? vdb_address(e->path, e->database, e->table) : v9_strdup(e->path);
    if (!e->at) return o->rc = vu_fail(o->err, o->errlen, VU_E_ARG, "'%.200s' is no table", e->table ? e->table : e->path);
    c->path = e->at;
    switch (c->op) {
    case WK_DELETE: c->rows = e->rows; if (e->rows) c->op = WK_DELETE_ROWS; break;
    case WK_DROP_COLUMNS: c->names = e->columns; c->n = e->ncolumns; break;
    case WK_RENAME_COLUMN: c->text = e->from; break;
    case WK_RESTORE: c->text = scope; break;
    case WK_FEC_ADD: c->what = (int)lp_in(o, o->x, "percent", 10, 1, 50); break;
    case WK_FEC_REPAIR: c->all = lp_flag(o, "fix"); break;
    case WK_SIGN: case WK_CHECK_SIGN: c->text = e->key; break;
    case WK_COPY: c->what = lp_flag(o, "replace") ? VU_REPLACE : VU_CREATE; break;
    case WK_DB_IMPORT: case WK_DB_EXPORT: {
        static const char *const kinds[] = {"auto", "postgres", "mysql", "sqlite", "mongo", "redis"};
        size_t z = 0;
        if ((t = lp_text(o, "kind"))) { while (z < 6 && strcmp(kinds[z], t)) z++; if (z == 6) lp_bad(o, "kind", "auto, postgres, mysql, sqlite, mongo or redis"); }
        e->conv.kind = (int)z; e->conv.strict = lp_flag(o, "strict"); e->conv.database = e->database; e->conv.target = lp_text(o, "target");
        e->conv.tables = lp_texts(o, "tables", &e->conv.ntables);
        c->conv = &e->conv; c->text = e->from;
        if (c->op == WK_DB_IMPORT || c->op == WK_DB_EXPORT) c->path = e->path;
        break;
    }
    default: break;
    }
    if (line) j->file = e->path;
    if (c->op == WK_COPY) j->file = to;
    return o->rc;
}

/* ================================================================ the calls */

static void wp_say(const WpTask *e, WJBuf *b) {                      /* its result */
    vu_s(b, "{\"task\":"); wp_n(b, e->id); vu_s(b, ",\"op\":"); vu_q(b, e->op->name); vu_s(b, ",\"over\":true");
    if (e->rc < 0) {
        vu_s(b, ",\"ok\":false,\"code\":"); wp_i(b, e->rc); vu_s(b, ",\"name\":"); vu_q(b, e->rc == WK_GONE ? "cancelled" : vu_error_name((int)e->rc)); vu_s(b, ",\"error\":"); vu_q(b, e->err);
    } else { vu_s(b, ",\"ok\":true,\"result\":"); if (e->out.n) wjb_put(b, e->out.p, e->out.n); else wp_i(b, e->rc); }
    vu_s(b, "}");
}
typedef struct { vcol_work_fn fn; vcol_work_over told; uintptr_t ctx; uint64_t bytes; } WpFn;
static int wp_start(LpOpt *o, const WpFn *f, WJBuf *out, char *err, size_t errlen) {      /* takes o */
    WpTask *e = (WpTask *)calloc(1, sizeof *e);
    WkJob j = {0};
    if (!e) return vu_fail(err, errlen, VU_E_LIMIT, "no memory for a task");
    e->o = *o; memset(o, 0, sizeof *o); wj_init(&o->d);
    if (f) { e->fn = f->fn; e->told = f->told; e->ctx = f->ctx; e->forgotten = 1; }
    int rc = wp_options(e, &j);
    if (rc) { wp_free(e); return rc; }
    e->o.err = NULL; e->o.errlen = 0;                                /* they belong to this call */
    j.fn = wp_run; j.ctx = e; j.done = wp_done; j.tag = e;
    j.bytes = sizeof *e + e->data.n + e->o.d.ntext + e->o.d.nnode * sizeof *e->o.d.node + e->c.nrows * 8 + (f ? f->bytes : 0);
    WP_LOCK();
    const uint64_t id = e->id = ++wp.last;
    e->next = wp.all; wp.all = e;
    WP_UNLOCK();
    if ((rc = wk_go(&j, &e->t, err, errlen))) { WP_LOCK(); wp_cut(e); WP_UNLOCK(); e->t = NULL; wp_free(e); return rc; }
    if (out) { vu_s(out, "{\"task\":"); wp_n(out, id); vu_s(out, "}"); }      /* e may be gone already: somebody took its result */
    return VU_OK;
}
static void wp_place(int back) {                                     /* a function of a package waits for another task: its place is free meanwhile */
    if (!wk_me) return;
    WK_LOCK();
    wk.run[wk_me->cls] += back ? 1 : -1;
    if (!back) wk_more();
    WK_UNLOCK();
}
static void wp_sleep(double until) {                                 /* the lock is held. 0: until there is a sign */
    double left = until - mono_now();
    if (until > 0 && left <= 0) return;
    wp_place(0);
    if (until <= 0) { VCOL_COND_WAIT(&wp.some, &wp.lock); wp_place(1); return; }
    if (left > 3600) left = 3600;
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    const long long ns = t.tv_nsec + (long long)(left * 1e9);
    t.tv_sec += (time_t)(ns / 1000000000); t.tv_nsec = (long)(ns % 1000000000);
    VCOL_COND_TIMEDWAIT(&wp.some, &wp.lock, &t);
    wp_place(1);
}
/* id 0: the next one for the box */
static int wp_wait(uint64_t id, uint64_t box, int64_t ms, WJBuf *out, char *err, size_t errlen) {
    const double until = wk_until(ms);
    uint64_t open = 0; uint32_t far = 0;
    WpTask *e;
    WP_LOCK();
    for (;;) {
        if (id) {
            if (!(e = wp_find(id, 0))) { WP_UNLOCK(); return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no task %llu, or somebody has its result", VU_U(id)); }
            if (e->over) break;
        } else {
            open = 0; e = NULL;
            for (WpTask *x = wp.all; x; x = x->next) if (x->mail == box && !x->forgotten) { open++; if (x->over && (!e || x->order < e->order)) e = x; }
            if (e || !open) break;
        }
        if (!ms || (until > 0 && mono_now() >= until)) { if (id) { far = __atomic_load_n(&e->far, __ATOMIC_RELAXED); e = NULL; } break; }
        wp_sleep(until);
    }
    if (e) wp_cut(e);
    WP_UNLOCK();
    if (e) { if (out) wp_say(e, out); wp_free(e); return VU_OK; }
    if (!out) return VU_OK;
    if (id) { vu_s(out, "{\"task\":"); wp_n(out, id); vu_s(out, ",\"over\":false"); if (far) { vu_s(out, ",\"far\":"); wp_n(out, far - 1); } vu_s(out, "}"); }
    else { vu_s(out, "{\"open\":"); wp_n(out, open); vu_s(out, "}"); }
    return VU_OK;
}
static int wp_cancel(uint64_t id, WJBuf *out, char *err, size_t errlen) {
    WkTask *t = NULL;
    WP_LOCK();
    WpTask *e = wp_find(id, 1);
    if (e && !e->over && e->t) { t = e->t; WK_LOCK(); t->refs++; WK_UNLOCK(); }      /* wp_done needs the lock that is held here */
    WP_UNLOCK();
    if (!e) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no task %llu, or somebody has its result", VU_U(id));
    const int yes = t && wk_cancel(t);
    wk_free(t);
    if (out) { vu_s(out, "{\"task\":"); wp_n(out, id); vu_s(out, yes ? ",\"cancelled\":true}" : ",\"cancelled\":false}"); }
    return VU_OK;
}
static int wp_forget(uint64_t id, char *err, size_t errlen) {
    WP_LOCK();
    WpTask *e = wp_find(id, 0);
    const int over = e && e->over;
    if (over) wp_cut(e); else if (e) e->forgotten = 1;
    WP_UNLOCK();
    if (over) wp_free(e);
    return e ? VU_OK : vu_fail(err, errlen, VU_E_NOTFOUND, "there is no task %llu, or somebody has its result", VU_U(id));
}
#ifndef _WIN32
static void wp_begin(void) { static pthread_once_t once = PTHREAD_ONCE_INIT; pthread_once(&once, wp_first); }
#else
static void wp_begin(void) { }
#endif
int vcol_port_call(const char *options, uint64_t n, uint64_t bytes, vcol_work_fn fn, vcol_work_over over, uintptr_t ctx, WJBuf *out, char *err, size_t errlen) {
    VU_ERR;
    LpOpt o;
    WpFn f = {fn, over, ctx, bytes};
    if (!fn) return vu_fail(err, errlen, VU_E_ARG, "a task needs a function");
    wp_begin();
    int rc = lp_open(&o, options, n, " path handle order priority first bytes ", err, errlen);
    if (!rc) { f.bytes += (uint64_t)lp_in(&o, o.x, "bytes", 0, 0, INT64_MAX / 2); rc = o.rc; }
    if (!rc && (!f.bytes || f.bytes > 65536) && wk_tight()) rc = vu_fail(err, errlen, VU_E_BUSY, "tasks are waiting, and little memory is left: try again when some are done");
    if (!rc) rc = wp_start(&o, &f, out, err, errlen);
    lp_close(&o);
    return rc;
}
int vcol_port_work(int what, const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    static const char *const names[] = {"", WP_NAMES, " task ms ", " ms next ", " task ", " task ", " ", " calculate wait bytes end_ms ", " ms ", " "};
    VU_ERR;
    LpOpt o;
    if (what < VCOL_WORK_START || what > VCOL_WORK_END) return vu_fail(err, errlen, VU_E_ARG, "unknown call %d", what);
    wp_begin();
    int rc = lp_open(&o, options, n, names[what], err, errlen);
    if (!rc && what == VCOL_WORK_START) rc = wp_start(&o, NULL, out, err, errlen);
    else if (!rc) {
        const int asks = strstr(names[what], " task ") != NULL;
        const uint64_t id = asks ? (uint64_t)lp_in(&o, o.x, "task", 0, 1, INT64_MAX) : 0;
        const int64_t ms = strstr(names[what], " ms ") ? lp_in(&o, o.x, "ms", -1, -1, INT64_MAX / 2) : -1;
        const uint64_t box = what == VCOL_WORK_NEXT ? wp_box(&o) : 0;
        if (asks && !id) lp_bad(&o, "task", "the number of a task");
        if (!(rc = o.rc)) switch (what) {
        case VCOL_WORK_WAIT: case VCOL_WORK_NEXT: rc = wp_wait(id, box ? box : 1, ms, out, err, errlen); break;
        case VCOL_WORK_CANCEL: rc = wp_cancel(id, out, err, errlen); break;
        case VCOL_WORK_FORGET: rc = wp_forget(id, err, errlen); break;
        case VCOL_WORK_END: wk_end(); cn_end(); ap_end(); cln_end(); break;
        case VCOL_WORK_STATE: if (out) wk_state(out); break;
        case VCOL_WORK_LIMITS: {
            const int64_t a = lp_in(&o, o.x, "calculate", 0, 0, 64), b = lp_in(&o, o.x, "wait", 0, 0, 128), c = lp_in(&o, o.x, "bytes", 0, 0, INT64_MAX), d = lp_in(&o, o.x, "end_ms", -1, -1, INT64_MAX / 2);
            if (!(rc = o.rc)) { wk_limits((uint32_t)a, (uint32_t)b, (uint64_t)c); wk_end_most(d); }
            break;
        }
        default: { const uint64_t left = wk_drain(ms); if (out) { vu_s(out, "{\"left\":"); wp_n(out, left); vu_s(out, "}"); } }
        }
    }
    lp_close(&o);
    return rc;
}
