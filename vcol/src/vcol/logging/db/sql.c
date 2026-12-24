/* sql.c (logging): records as rows. Values go in as parameters only. time: microseconds since 1970, UTC */
#include "db.h"
#include "../data/data.h"
#include "../format/format.h"
#define VLOG_COLS 12
#define VLOG_ROWS 64                                                   /* in one command */

int vlog_sql_make(Vdb *d, char *err, size_t errlen) {
    VdbResult *s = NULL;
    int rc = vdb_exec(d, VDB_SQLITE, "CREATE TABLE logs (\"seq\" BIGINT, \"time\" BIGINT, \"level\" TEXT, \"subsystem\" TEXT, \"code\" TEXT, \"message\" TEXT, \"file\" TEXT, \"line\" BIGINT, "
        "\"pid\" BIGINT, \"trace\" TEXT, \"span\" TEXT, \"fields\" TEXT)", NULL, 0, NULL, &s, err, errlen);
    vdb_result_free(s);
    return rc;
}
static VdbCell vlog_cell_text(const char *s, uint64_t n) { VdbCell c; memset(&c, 0, sizeof c); if (s) { c.type = VDB_T_TEXT; c.p = s; c.n = n; } else c.type = VDB_T_NULL; return c; }
static VdbCell vlog_cell_int(uint64_t v) { VdbCell c; memset(&c, 0, sizeof c); c.type = VDB_T_INT; c.i = (int64_t)v; return c; }
typedef struct { char message[VLOG_FIELDS_MOST], fields[VLOG_FIELDS_MOST], trace[20], span[20]; } VlogRowText;

static void vlog_sql_row(const vcol_log_record *r, VlogRowText *t, VdbCell *c) {
    size_t mn = r->msg_len, fn = r->fields_len ? vlog_fields_json(r, t->fields, sizeof t->fields) : 0;
    const char *m = r->text, *code = r->code ? vu_error_name(r->code) : NULL, *file = r->file;
    if (!wj_utf8((const uint8_t *)m, mn)) { mn = vlog_json_quote(m, mn, t->message, sizeof t->message); m = t->message; }      /* a text column takes only UTF-8 */
    if (file) for (const char *p = file; *p; p++) if (*p == '/' || *p == '\\') file = p + 1;
    snprintf(t->trace, sizeof t->trace, "%016llx", (unsigned long long)r->trace_id); snprintf(t->span, sizeof t->span, "%016llx", (unsigned long long)r->span_id);
    const char *level = vcol_log_level_name(r->level), *sub = vcol_log_subsystem_name(r->subsystem);
    c[0] = vlog_cell_int(r->seq); c[1] = vlog_cell_int(r->wall_ns / 1000);
    c[2] = vlog_cell_text(level, strlen(level)); c[3] = vlog_cell_text(sub, strlen(sub));
    c[4] = vlog_cell_text(code, code ? strlen(code) : 0); c[5] = vlog_cell_text(m, mn);
    c[6] = vlog_cell_text(file, file ? strlen(file) : 0); c[7] = vlog_cell_int(r->line); c[8] = vlog_cell_int(r->pid);
    c[9] = vlog_cell_text(r->trace_id ? t->trace : NULL, 16); c[10] = vlog_cell_text(r->span_id ? t->span : NULL, 16);
    c[11] = vlog_cell_text(fn ? t->fields : NULL, fn);
}
/* all of them or none, in one transaction */
int vlog_sql_store(Vdb *d, const vcol_log_record *r, uint32_t n, char *err, size_t errlen) {
    static const char head[] = "INSERT INTO logs (\"seq\",\"time\",\"level\",\"subsystem\",\"code\",\"message\",\"file\",\"line\",\"pid\",\"trace\",\"span\",\"fields\") VALUES ";
    static const char row[] = ",(?,?,?,?,?,?,?,?,?,?,?,?)";
    VlogRowText *t = (VlogRowText *)malloc(VLOG_ROWS * sizeof *t);
    VdbCell *c = (VdbCell *)malloc(VLOG_ROWS * VLOG_COLS * sizeof *c);
    WJBuf q = {NULL, 0, 0};
    int rc = t && c ? vdb_begin(d, 1, err, errlen) : VU_E_OTHER;
    if (rc) { free(t); free(c); return rc; }
    for (uint32_t at = 0; !rc && at < n;) {
        uint32_t m = n - at < VLOG_ROWS ? n - at : VLOG_ROWS;
        VdbResult *s = NULL;
        q.n = 0;
        wjb_put(&q, head, sizeof head - 1);
        for (uint32_t k = 0; k < m; k++) { wjb_put(&q, row + !k, sizeof row - 1 - !k); vlog_sql_row(&r[at + k], &t[k], c + k * VLOG_COLS); }
        wjb_put(&q, "", 1);
        rc = vdb_exec(d, VDB_SQLITE, (const char *)q.p, c, m * VLOG_COLS, NULL, &s, err, errlen);
        vdb_result_free(s);
        at += m;
    }
    if (!rc) rc = vdb_commit(d, err, errlen);
    if (rc) { char why[200]; vdb_rollback(d, NULL, why, sizeof why); }  /* after VU_E_BUSY the transaction is still open; else this does nothing */
    free(q.p); free(t); free(c);
    return rc;
}
int vlog_sql_clean(Vdb *d, uint64_t before_us, char *err, size_t errlen) {
    VdbResult *s = NULL;
    VdbCell c = vlog_cell_int(before_us);
    int rc = vdb_exec(d, VDB_SQLITE, "DELETE FROM logs WHERE \"time\" < ?", &c, 1, NULL, &s, err, errlen);
    vdb_result_free(s);
    return rc;
}
#undef VLOG_COLS
#undef VLOG_ROWS
