/* nosql.c (logging): records as documents of the collection "logs", by the MongoDB commands insert and delete. time is a date (milliseconds); fields is a document */
#include "db.h"
#include "../data/data.h"
#include "../format/format.h"

static void vlog_doc_put(WJBuf *b, const char *s) { wjb_put(b, s, strlen(s)); }
static int vlog_docs_run(Vdb *d, const WJBuf *q, char *err, size_t errlen) {
    WJBuf a = {NULL, 0, 0};
    int rc = vdb_mongo(d, (const char *)q->p, q->n, &a, err, errlen);
    if (!rc && a.p && strstr((const char *)a.p, "\"writeErrors\"")) { if (err && errlen) snprintf(err, errlen, "documents were refused"); rc = VU_E_DATA; }
    free(a.p);
    return rc;
}
int vlog_docs_store(Vdb *d, const vcol_log_record *r, uint32_t n, char *err, size_t errlen) {
    WJBuf q = {NULL, 0, 0};
    char *t = (char *)malloc(VLOG_FIELDS_MOST), h[256];
    if (!t) return VU_E_OTHER;
    vlog_doc_put(&q, "{\"insert\":\"logs\",\"documents\":[");
    for (uint32_t k = 0; k < n; k++, r++) {
        const char *file = r->file;
        size_t m;
        if (file) for (const char *p = file; *p; p++) if (*p == '/' || *p == '\\') file = p + 1;
        snprintf(h, sizeof h, "%s{\"seq\":{\"$numberLong\":\"%llu\"},\"time\":{\"$date\":{\"$numberLong\":\"%llu\"}},\"level\":\"%s\",\"subsystem\":\"%s\",\"pid\":{\"$numberLong\":\"%u\"},\"message\":", k ? "," : "",
            (unsigned long long)r->seq, (unsigned long long)(r->wall_ns / 1000000), vcol_log_level_name(r->level), vcol_log_subsystem_name(r->subsystem), (unsigned)r->pid);
        vlog_doc_put(&q, h);
        wjb_put(&q, t, vlog_json_quote(r->text, r->msg_len, t, VLOG_FIELDS_MOST));
        if (r->code) { snprintf(h, sizeof h, ",\"code\":\"%s\"", vu_error_name(r->code)); vlog_doc_put(&q, h); }
        if (file && (m = vlog_json_quote(file, strnlen(file, 200), t, VLOG_FIELDS_MOST)) != 0) {
            vlog_doc_put(&q, ",\"file\":"); wjb_put(&q, t, m);
            snprintf(h, sizeof h, ",\"line\":%u", (unsigned)r->line); vlog_doc_put(&q, h);
        }
        if (r->trace_id) { snprintf(h, sizeof h, ",\"trace\":\"%016llx\",\"span\":\"%016llx\"", (unsigned long long)r->trace_id, (unsigned long long)r->span_id); vlog_doc_put(&q, h); }
        if (r->fields_len && (m = vlog_fields_json(r, t, VLOG_FIELDS_MOST)) != 0) { vlog_doc_put(&q, ",\"fields\":"); wjb_put(&q, t, m); }
        vlog_doc_put(&q, "}");
    }
    vlog_doc_put(&q, "]}");
    int rc = vlog_docs_run(d, &q, err, errlen);
    free(q.p); free(t);
    return rc;
}
int vlog_docs_clean(Vdb *d, uint64_t before_us, char *err, size_t errlen) {
    WJBuf q = {NULL, 0, 0};
    char t[200];
    snprintf(t, sizeof t, "{\"delete\":\"logs\",\"deletes\":[{\"q\":{\"time\":{\"$lt\":{\"$date\":{\"$numberLong\":\"%llu\"}}}},\"limit\":0}]}", (unsigned long long)(before_us / 1000));
    vlog_doc_put(&q, t);
    int rc = vlog_docs_run(d, &q, err, errlen);
    free(q.p);
    return rc;
}
