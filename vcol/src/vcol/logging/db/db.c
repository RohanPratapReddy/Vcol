/* db.c (logging): the output "database". vcol.c includes this file behind db/db.c.
 * Old records are not deleted yet: today a small DELETE writes the whole table again (finding 8 of concurrency-audit.md). With VCOL_LOG_DB_DELETE it is built in. */
#include "db.h"
#include "../data/data.h"
#include "../format/format.h"
#include "../retention/retention.h"
#include "../sinks/sink.h"
#include "../telemetry/telemetry.h"
#include "sql.c"
#include "nosql.c"

typedef struct { Vdb *d; int docs; uint32_t n; uint64_t since, cleaned; vcol_log_record r[VLOG_DB_BATCH]; } VlogDb;

static int vlog_db_store(VlogDb *b) {
    char err[256] = "";
    uint32_t n = b->n;
    if (!n) return 0;
    b->n = 0;
    return b->docs ? vlog_docs_store(b->d, b->r, n, err, sizeof err) : vlog_sql_store(b->d, b->r, n, err, sizeof err);
}
static int vlog_db_write(VlogSink *s, const vcol_log_record *const *r, uint32_t n) {
    VlogDb *b = (VlogDb *)s->ctx;
    int rc = 0;
    for (uint32_t k = 0; k < n; k++) {
        if (!b->n) b->since = vlog_mono_ns();
        memcpy(&b->r[b->n++], r[k], offsetof(vcol_log_record, text) + r[k]->msg_len + r[k]->fields_len);
        if (b->n == VLOG_DB_BATCH && vlog_db_store(b)) { VLOG_ADD(lost, VLOG_DB_BATCH - (k + 1)); rc = -1; }      /* the caller counts its own n; the ones before were counted as written when they came */
    }
    return rc;
}
static int vlog_db_flush(VlogSink *s) { VlogDb *b = (VlogDb *)s->ctx; uint32_t n = b->n; if (!vlog_db_store(b)) return 0; VLOG_ADD(lost, n); return -1; }
static void vlog_db_tick(VlogSink *s, uint64_t mono) {
    VlogDb *b = (VlogDb *)s->ctx;
    if (b->n && mono - b->since >= 2000000000ull && vlog_db_flush(s)) VLOG_ADD(sink_errors, 1);
#ifdef VCOL_LOG_DB_DELETE
    if (mono - b->cleaned >= 3600000000000ull) {
        vcol_log_limits_t l;
        char err[256];
        uint64_t now = vlog_wall_ns() / 1000;
        vlog_limits_now(&l);
        b->cleaned = mono;
        if (l.max_age_days > 0 && now / 86400000000ull > (uint64_t)l.max_age_days) {
            uint64_t before = now - (uint64_t)l.max_age_days * 86400000000ull;
            if (b->docs ? vlog_docs_clean(b->d, before, err, sizeof err) : vlog_sql_clean(b->d, before, err, sizeof err)) VLOG_ADD(sink_errors, 1);
        }
    }
#endif
}
static void vlog_db_close(VlogSink *s) {
    VlogDb *b = (VlogDb *)s->ctx;
    char err[256];
    if (b->d) { vlog_db_flush(s); vdb_close(b->d, err, sizeof err); }
    free(b);
}
/* 1: "logs" is there, 0: the file is empty. Anything else in it is somebody's data */
static int vlog_db_look(Vdb *d, int docs, const char *path, char *err, size_t errlen) {
    WJBuf t = {NULL, 0, 0};
    WJDoc j;
    int rc = vdb_tables(d, &t, err, errlen);
    if (rc) { free(t.p); return rc < 0 ? rc : VU_E_OTHER; }
    wj_init(&j);
    int64_t root = wj_parse(&j, t.p, t.n);
    if (root < 0 || j.node[root].t != WJ_ARR) rc = vlog_say(err, errlen, VU_E_OTHER, "the tables of %s cannot be read", path);
    for (uint64_t k = 0, x = (uint64_t)root + 1; rc >= 0 && k < j.node[root].n; k++, x = wj_next(&j, x)) {
        uint64_t *keys = NULL, *vals = NULL;
        int name = 0, form = 0;
        uint32_t m = j.node[x].t == WJ_OBJ ? wj_items(&j, x, &keys, &vals) : 0;
        for (uint32_t q = 0; q < m; q++) {
            const WJNode *a = &j.node[keys[q]], *b = &j.node[vals[q]];
            if (b->t != WJ_STR) continue;
            const char *as = (const char *)j.text + a->v.s.a, *bs = (const char *)j.text + b->v.s.a;
            if (a->v.s.b == 4 && !memcmp(as, "name", 4)) name = b->v.s.b == 4 && !memcmp(bs, "logs", 4);
            if (a->v.s.b == 4 && !memcmp(as, "form", 4)) form = b->v.s.b == 5 && !memcmp(bs, "nosql", 5) ? 2 : 1;
        }
        free(keys); free(vals);
        if (!name) rc = vlog_say(err, errlen, VU_E_ARG, "%s holds other tables: logs need a file of their own", path);
        else if (form != (docs ? 2 : 1)) rc = vlog_say(err, errlen, VU_E_ARG, "'logs' in %s is of the other kind", path);
        else rc = 1;
    }
    wj_free(&j); free(t.p);
    return rc;
}
int vcol_log_to_database(const char *path, int kind, int level, char *err, size_t errlen) {
    V9Stat st;
    if (level < 0 || level > VCOL_LVL_OFF) return vlog_say(err, errlen, VU_E_ARG, "%d is not a level", level);
    if (!path || !*path || (kind != 1 && kind != 2)) return vlog_say(err, errlen, VU_E_ARG, "a database for logs needs a path and a kind, 1 (table) or 2 (documents)");
    if (vlog_inside) return vlog_say(err, errlen, VU_E_BUSY, "an output of the log cannot change the outputs");
    if (!v9_stat(path, &st) && st.st_size && !vdb_is(path)) return vlog_say(err, errlen, VU_E_ARG, "%s is not a database file", path);
    VlogDb *b = (VlogDb *)calloc(1, sizeof *b);
    VlogSink *s = b ? vlog_sink_new("database", level, 0, b) : NULL;
    if (!s) { free(b); return vlog_say(err, errlen, VU_E_OTHER, "out of memory"); }
    s->write = vlog_db_write; s->flush = vlog_db_flush; s->tick = vlog_db_tick; s->close = vlog_db_close;
    s->threaded = 1;                                                   /* a caller may hold locks of the library that writing to a database takes too */
    b->docs = kind == 2; b->cleaned = vlog_mono_ns();
    VdbOpt o;
    memset(&o, 0, sizeof o);
    o.wait_ms = 100; o.durability = VDB_NORMAL; o.create = 1;
    vlog_inside = 1;                                                   /* what the library says about this file does not go into the log */
    int rc = vdb_open(path, &o, &b->d, err, errlen);
    if (!rc && (rc = vlog_db_look(b->d, b->docs, path, err, errlen)) >= 0) {
        int there = rc;
        rc = vdb_wal(b->d, 1, err, errlen);
        if (!rc && !there && !b->docs) rc = vlog_sql_make(b->d, err, errlen);      /* a collection begins with its first document */
    }
    vlog_inside = 0;
    if (rc) { vlog_inside = 1; vlog_sink_free(s); vlog_inside = 0; return rc < 0 ? rc : VU_E_OTHER; }
    return vlog_attach(s, err, errlen);
}
