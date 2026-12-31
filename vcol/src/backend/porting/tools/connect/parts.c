/* parts.c: part of vcol.c, which includes it behind connect.c. See parts.h */
#include "parts.h"
#include "../../../utils/statemachine/statemachine.h"
#include "../../../utils/addons/addons.h"
#include "../../../utils/recovery/recovery.h"
#include "../../../logging/crash/crash.h"

static int64_t cn_column(W5Many *s, const char *name, int *rc, char *err, size_t errlen) { const int64_t c = w5set_find_name(s, (const uint8_t *)name, (uint32_t)strlen(name)); if (c < 0) *rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no column '%.200s'", name); return c; }
static void cn_notes(char *notes, WJBuf *b) {                         /* [..], a text for each line; frees notes */
    vu_s(b, "["); int some = 0;
    for (char *p = notes, *e; p && *p; p = e + 1) { if (!(e = strchr(p, '\n'))) e = p + strlen(p); vu_s(b, some++ ? "," : ""); wj_quote((const uint8_t *)p, (uint64_t)(e - p), 0, b); if (!*e) break; }
    vu_s(b, "]"); free(notes);
}

/* ================================================================ state machines */

static void cn_sm(const W5Machine *m, int part, int64_t k, const char *key, WJBuf *b) {
    const W5Val *v = &m->part[part].key; vu_s(b, b->p[b->n - 1] == '{' ? "" : ","); vu_q(b, key); vu_s(b, ":");
    if (k < 0) vu_s(b, "null"); else { const uint64_t a = k ? v->ends[k - 1] : 0; wj_quote(v->bytes + a, v->ends[k] - a, 0, b); }
}
static int64_t cn_sm_find(LpOpt *o, const W5Machine *m, int part, const char *key, const char *name) {
    if (!name || o->rc) return -1;
    const int64_t k = w5sm_find(m, 0, part, name, strlen(name)); if (k < 0) o->rc = vu_fail(o->err, o->errlen, VU_E_NOTFOUND, "'%s': the machine has no '%.200s'", key, name); return k;
}
int vcol_machine(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; LpOpt o; int rc = 0; const int w = cn_do(&o, ask, n, " do path column row version state event value waited_ms previous to ", "next doubts", err, errlen);
    const char *path = w < 0 ? NULL : cn_need(&o, "path"), *col = w < 0 ? NULL : cn_need(&o, "column"), *state = w ? NULL : lp_text(&o, "state"), *event = w ? NULL : lp_text(&o, "event"), *before = w ? NULL : lp_text(&o, "previous"), *to = w ? NULL : lp_text(&o, "to");
    const uint64_t row = w < 0 ? 0 : cn_u(&o, "row", 0), ver = w < 0 ? 0 : cn_u(&o, "version", 0), waited = w < 0 ? 0 : cn_u(&o, "waited_ms", 0); const int64_t vx = w ? -1 : ov_get(&o.d, o.x, "value"); const int timed = !w && lp_get(&o, o.x, "waited_ms");
    if (!o.rc && (event != NULL) + (vx >= 0) + timed > 1) lp_bad(&o, "event", "alone: a step has one reason, event, value or waited_ms");
    if (waited > UINT64_MAX / 1000000) lp_bad(&o, "waited_ms", "that long");
    if (o.rc) { rc = o.rc; lp_close(&o); return rc; }
    W5Machine m; WJBuf js = {NULL, 0, 0}; W5Many *s = ver ? w5set_open_at(path, 2, ver, err, errlen) : w5set_open(path, 2, err, errlen); if (!s) { lp_close(&o); return vu_classify(0, err); }
    const int64_t c = cn_column(s, col, &rc, err, errlen);
    if (!rc && w5set_dtype(s, (uint32_t)c) != W5T_MACHINE) rc = vu_fail(err, errlen, VU_E_SCHEMA, "'%.200s' is not a column of state machines", col);
    if (!rc && row >= w5set_rows(s)) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no row %llu", VU_U(row));
    if (!rc && w5sm_of_row(s, (uint32_t)c, row, &m, err, errlen)) rc = vu_classify(0, err);
    w5set_close(s); if (rc) { lp_close(&o); return rc; }
    if (m.valid && !m.valid[0]) vu_s(out, "null");
    else if (w) {
        const uint64_t ns = m.ends[W5SM_STATES][0], nt = m.ends[W5SM_TRANSITIONS][0]; uint8_t *x = (uint8_t *)edit_xcalloc(ns + 1), *y = (uint8_t *)edit_xcalloc(nt + 1); w5sm_doubts(&m, 0, x, y); const W5Val *v = &m.part[W5SM_STATES].key; int some = 0;
        vu_s(out, "{\"states\":["); for (uint64_t k = 0; k < ns; k++) if (x[k]) { const uint64_t a = k ? v->ends[k - 1] : 0; vu_s(out, some++ ? "," : ""); wj_quote(v->bytes + a, v->ends[k] - a, 0, out); }
        vu_s(out, "],\"transitions\":["); some = 0; for (uint64_t k = 0; k < nt; k++) if (y[k]) vu_f(out, "%s%llu", some++ ? "," : "", VU_U(k)); vu_s(out, "]}"); free(x); free(y);
    } else {
        static const char *const none[] = {"ignore", "error", "fault"}; W5MachineGot got; memset(&got, 0, sizeof got); got.on = event ? W5SM_ON_EVENT : vx >= 0 ? W5SM_ON_VALUE : timed ? W5SM_ON_TIME : W5SM_ON_NOTHING; got.waited = waited * 1000000;
        int64_t st = cn_sm_find(&o, &m, W5SM_STATES, "state", state); const int64_t pre = cn_sm_find(&o, &m, W5SM_STATES, "previous", before), chosen = cn_sm_find(&o, &m, W5SM_STATES, "to", to); if (event) got.event = cn_sm_find(&o, &m, W5SM_EVENTS, "event", event);
        if (vx >= 0) { wj_dump(&o.d, (uint64_t)vx, 0, &js); got.value = (const char *)js.p; got.value_len = (size_t)js.n; }
        if (!state) for (uint64_t k = 0; k < m.ends[W5SM_STATES][0]; k++) if (m.state_is[k] & W5SM_START) st = (int64_t)k;
        if (!o.rc) {
            vu_s(out, "{"); cn_sm(&m, W5SM_STATES, st, "state", out); cn_kb(out, "end", st >= 0 && (m.state_is[st] & W5SM_END)); vu_s(out, ",\"fits\":["); int some = 0;
            for (int64_t t = -1; (t = w5sm_next(&m, 0, st, &got, t)) >= 0;) {
                W5MachineStep g; if (w5sm_go(&m, 0, t, st, pre, chosen, &g, err, errlen)) { rc = VU_E_ARG; break; }
                vu_s(out, some++ ? ",{" : "{"); cn_sm(&m, W5SM_FUNCTIONS, m.guard[t], "guard", out); cn_sm(&m, W5SM_STATES, g.state, "state", out); cn_sm(&m, W5SM_STATES, g.previous, "previous", out);
                cn_sm(&m, W5SM_FUNCTIONS, g.exit, "exit", out); cn_sm(&m, W5SM_FUNCTIONS, g.action, "action", out); cn_sm(&m, W5SM_FUNCTIONS, g.enter, "enter", out); cn_sm(&m, W5SM_FUNCTIONS, g.stay, "stay", out); vu_s(out, "}");
                if (m.guard[t] < 0) break;                             /* nothing behind it is ever tried */
            }
            vu_s(out, "]"); cn_kv(out, "else", m.unfit >= 0 && m.unfit < 3 ? none[m.unfit] : NULL); vu_s(out, "}");
        }
    }
    if (o.rc) rc = o.rc;
    free(js.p); w5sm_free(&m); lp_close(&o); return rc;
}

/* ================================================================ trees and graphs */

static void cn_roles(LpOpt *o, W5FileOpt *f) {
    const struct { const char *word, **to; } role[] = {{"id", &f->id}, {"source", &f->source}, {"target", &f->target}, {"parent", &f->parent}, {"nodes", &f->nodes}, {"edges", &f->edges}, {"children", &f->children}, {"weight", &f->weight}, {"name", &f->name}, {"length", &f->length}};
    memset(f, 0, sizeof *f); f->strict = lp_flag(o, "strict"); if (lp_get(o, o->x, "directed")) f->directed = lp_flag(o, "directed") ? 1 : -1;
    const int64_t x = ov_get(&o->d, o->x, "names"); if (o->rc || x < 0 || o->d.node[x].t == WJ_NULL) return;
    if (o->d.node[x].t != WJ_OBJ) { lp_bad(o, "names", "an object"); return; }
    if (lp_known(o, x, " id source target parent nodes edges children weight name length ")) return;
    for (size_t k = 0; k < sizeof role / sizeof *role; k++) { const WJNode *b = lp_get(o, x, role[k].word); if (b) *role[k].to = lp_node_text(o, b, "names"); }
}
/* a table as a whole: .csv, .jsonl or .vcol */
static int cn_table(const char *path, VuBatch *b, char *err, size_t errlen) {
    memset(b, 0, sizeof *b); const char *dot = strrchr(path, '.'); int r;
    if (dot && !v9_strcasecmp(dot, ".csv")) r = w5_read_csv(path, &b->in, &b->n, &b->keep, err, errlen) < 0;
    else if (dot && !v9_strcasecmp(dot, ".jsonl")) r = w5_read_jsonl(path, &b->in, &b->n, &b->keep, err, errlen) < 0;
    else { uint64_t rows = 0; r = vu_count(path, &rows, err, errlen); VuReadOpt ro; memset(&ro, 0, sizeof ro); if (!r) r = vu_peek(path, VU_HEAD, rows ? rows : 1, 0, &ro, b, err, errlen); if (r) { memset(b, 0, sizeof *b); return r; } }
    if (r) { vu_batch_free(b); memset(b, 0, sizeof *b); return vu_classify(0, err); }
    b->rows = b->n ? b->in[0].rows : 0; return VU_OK;
}
static int cn_graph_put(const char *path, W5In *in, uint32_t n, int append, int replace, WJBuf *out, char *err, size_t errlen) {
    W5Write w; w5_write_defaults(&w); int rc = 0;
    if (append) {                                                     /* the columns by their names */
        VuBatch b; memset(&b, 0, sizeof b); b.in = in; b.n = n; b.rows = in[0].rows; uint64_t gen; W5In put[2]; uint32_t m = 0;
        W5Many *s = w5set_open(path, 2, err, errlen); if (!s) return vu_classify(0, err);
        if (w5set_ncols(s) != n) rc = vu_fail(err, errlen, VU_E_SCHEMA, "the file has other columns than %s", n == 2 ? "a tree or graph and about" : "a tree or graph alone");
        for (uint32_t k = 0; !rc && k < n; k++) { uint32_t len, q = 0; const uint8_t *name = w5set_col_name(s, k, &len); while (q < n && (in[q].name_len != len || memcmp(in[q].name, name, len))) q++; if (q == n) rc = vu_fail(err, errlen, VU_E_SCHEMA, "the file has a column '%.*s'", (int)(len < 200 ? len : 200), name); else put[m++] = in[q]; }
        w5set_close(s); if (!rc && w5_append(path, put, m, &w, &gen, err, errlen)) rc = vu_classify(0, err);
    } else if (!replace && vu_exists(path)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s is there already ('replace' or 'append')", path);
    else if (w5_write(path, in, n, &w, err, errlen)) rc = vu_classify(0, err);
    if (!rc) vu_f(out, "{\"rows\":%llu", VU_U(in[0].rows));
    return rc;
}
int vcol_graphs(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; LpOpt o; W5FileOpt f; int rc = 0; char *notes = NULL; const int w = cn_do(&o, ask, n, " do from path to format names directed strict append replace column first count edges nodes parents ", "in out of tree", err, errlen);
    if (w < 0) { rc = o.rc; lp_close(&o); return rc; }
    cn_roles(&o, &f); const char *path = cn_need(&o, "path"), *word = lp_text(&o, "format"), *file = cn_need(&o, w == 0 ? "from" : w == 1 ? "to" : w == 2 ? "edges" : "parents"), *also = w == 2 ? lp_text(&o, "nodes") : NULL, *col = lp_text(&o, "column");
    const int append = lp_flag(&o, "append"), replace = lp_flag(&o, "replace"); const uint64_t first = cn_u(&o, "first", 0), count = cn_u(&o, "count", INT64_MAX); W5Keep keep = {0};
    const int format = o.rc || w > 1 ? 0 : w5_file_format(word, word ? NULL : file);
    if (!o.rc && w < 2 && (!format || (!w && format >= W5FILE_DOT && format < W5FILE_OBJECTS) || (w && format >= W5FILE_OBJECTS))) lp_bad(&o, "format", w ? "one that is written: graphml, node-link, mtx, nested, newick, nexus, dot, edges, nodes, parents" : "one that is read: graphml, node-link, mtx, nested, newick, nexus, objects, pickle, marshal, java, v8, gob");
    if (o.rc) { rc = o.rc; lp_close(&o); return rc; }
    if (w == 0) {
        uint64_t z = 0; uint8_t *b = vd_slurp(file, 8ull << 30, &z, err, errlen); W5In cols[2]; uint32_t m = 0;
        if (!b) rc = vu_classify(0, err); else { if (w5_graph_parse(format, b, z, &f, cols, &m, &keep, &notes, err, errlen)) rc = err[0] ? vu_classify(0, err) : VU_E_DATA; else rc = cn_graph_put(path, cols, m, append, replace, out, err, errlen); }
        free(b);
    } else if (w == 1) {
        W5Many *s = w5set_open(path, 2, err, errlen); uint8_t *text = NULL; uint64_t z = 0; const int64_t c = s ? w5_file_column(s, format, col, err, errlen) : -1; const uint64_t rows = s ? w5set_rows(s) : 0, from = first > rows ? rows : first;
        if (c < 0 || w5_graph_print(format, s, (uint32_t)c, from, count > rows - from ? rows - from : count, &f, &text, &z, &notes, err, errlen)) rc = vu_classify(0, err);
        if (s) w5set_close(s);
        if (!rc && !(rc = vu_put_file(file, text, z, replace ? VU_REPLACE : VU_CREATE, 0, err, errlen))) vu_f(out, "{\"bytes\":%llu", VU_U(z));
        free(text);
    } else {
        VuBatch e, m; W5In x; memset(&m, 0, sizeof m);
        if (!(rc = cn_table(file, &e, err, errlen))) {
            if (!also || !(rc = cn_table(also, &m, err, errlen))) {
                if (w == 2 ? w5_graph_of_tables(e.in, e.n, also ? m.in : NULL, m.n, &f, &x, &keep, err, errlen) : w5_tree_of_table(e.in, e.n, &f, &x, &keep, err, errlen)) rc = VU_E_DATA;
                else { x.name = (const uint8_t *)(w == 2 ? "graph" : "tree"); x.name_len = w == 2 ? 5 : 4; rc = cn_graph_put(path, &x, 1, append, replace, out, err, errlen); }
                if (also) vu_batch_free(&m);
            }
            vu_batch_free(&e);
        }
    }
    if (!rc) { vu_s(out, ",\"notes\":"); cn_notes(notes, out); vu_s(out, "}"); notes = NULL; }
    free(notes); w5b_keep_free(&keep); lp_close(&o); return rc;
}

/* ================================================================ about a table or a file */

int vcol_about(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; LpOpt o; int rc = 0;
    enum { SCHEMA, PERSONAL, COMPARE, CHECK, ADVICE, NOTE, SET_NOTE, UNDO, SPLIT, DOMAIN_, PHONE, YAML, KEYGEN, CRASH, CRASH_OFF };
    const int w = cn_do(&o, ask, n, " do path with schema database table note to rows column name suffix code row key pub password ", "schema personal compare check advice note set_note undo split domain phone yaml keygen crash crash_off", err, errlen);
    const char *path = w < 0 || w >= KEYGEN ? NULL : cn_need(&o, "path"), *col = w >= DOMAIN_ && w <= YAML ? cn_need(&o, "column") : NULL, *what = w == DOMAIN_ ? cn_need(&o, "name") : w == PHONE ? cn_need(&o, "code") : NULL, *to = w == SPLIT ? cn_need(&o, "to") : w == CRASH ? lp_text(&o, "to") : NULL;
    if (o.rc) { rc = o.rc; lp_close(&o); return rc; }
    switch (w) {
    case SCHEMA: case PERSONAL: {
        VuSchema s; memset(&s, 0, sizeof s); if ((rc = vu_schema_read(path, &s, err, errlen))) break;
        vu_s(out, "{\"columns\":");
        if (w == SCHEMA) vu_schema_json(&s, out);
        else {
            VuBatch b; VuReadOpt ro; memset(&ro, 0, sizeof ro); if (!(rc = vu_peek(path, VU_SAMPLE, 200, 1, &ro, &b, err, errlen))) { vu_schema_tag(&s, &b); vu_batch_free(&b); }
            vu_s(out, "["); for (uint32_t k = 0; k < s.n; k++) { vu_s(out, k ? ",{\"name\":" : "{\"name\":"); wj_quote((const uint8_t *)s.f[k].name, s.f[k].name_len, 0, out); cn_kv(out, "personal", s.f[k].pii ? vu_pii_name(s.f[k].pii) : NULL); vu_s(out, "}"); } vu_s(out, "]");
        }
        vu_s(out, "}"); vu_schema_free(&s); break;
    }
    case COMPARE: {
        const char *with = cn_need(&o, "with"); if (o.rc) break;
        W5Many *a = w5set_open(path, 2, err, errlen), *b = a ? w5set_open(with, 2, err, errlen) : NULL; if (!b || w5_schema_diff(a, b, out)) rc = err[0] ? vu_classify(0, err) : vu_fail(err, errlen, VU_E_OTHER, "they cannot be compared");
        if (b) w5set_close(b); 
        if (a) w5set_close(a); 
        break;
    }
    case CHECK: {
        VuSchema s; VuReport r; memset(&s, 0, sizeof s); memset(&r, 0, sizeof r); const int64_t x = ov_get(&o.d, o.x, "schema"); const int want = x >= 0 && o.d.node[x].t != WJ_NULL;
        if (want) { WJBuf b = {NULL, 0, 0}; wj_dump(&o.d, (uint64_t)x, 0, &b); rc = vu_schema_parse(b.p, b.n, &s, err, errlen); free(b.p); }
        if (!rc && !(rc = vu_validate(path, want ? &s : NULL, NULL, &r, err, errlen))) { vu_f(out, "{\"ok\":%s,\"errors\":%u,\"warnings\":%u,\"rows\":%llu,\"bad_rows\":%llu,\"found\":", r.ok ? "true" : "false", (unsigned)r.errors, (unsigned)r.warnings, VU_U(r.rows), VU_U(r.bad_rows)); if (r.json.n) wjb_put(out, r.json.p, r.json.n); else vu_s(out, "[]"); vu_s(out, "}"); }
        vu_report_free(&r); vu_schema_free(&s); break;
    }
    case ADVICE: {
        W5State st; if (w5box_state(path, &st, err, errlen)) { rc = vu_classify(0, err); break; }
        uint32_t small = 0; for (uint32_t k = 0; k < st.nseg; k++) small += st.seg[k].nrows * 50 < st.rows;
        const int many = st.nseg > 16, thin = st.nseg >= 4 && small * 2 > st.nseg; vu_f(out, "{\"rows\":%llu,\"bytes\":%llu,\"segments\":%u,\"small\":%u,\"notes\":[", VU_U(st.rows), VU_U(st.size), (unsigned)st.nseg, (unsigned)small);
        if (many) vu_f(out, "\"%u segments (more than 16): every condition visits each one\"", (unsigned)st.nseg);
        if (thin) vu_f(out, "%s\"%u of %u segments hold under 2%% of the rows\"", many ? "," : "", (unsigned)small, (unsigned)st.nseg);
        vu_s(out, "]"); cn_kv(out, "advice", many || thin ? "compact" : NULL); vu_s(out, "}"); free(st.seg); break;
    }
    case NOTE: case SET_NOTE: {
        const char *db = lp_text(&o, "database"), *table = lp_text(&o, "table"); const int64_t x = ov_get(&o.d, o.x, "note"); if (w == SET_NOTE && x < 0) lp_bad(&o, "note", "given");
        if (o.rc) break;
        Vdb *d = NULL; VdbOpt how; memset(&how, 0, sizeof how); how.wait_ms = 10000; how.read_only = w == NOTE; WJBuf b = {NULL, 0, 0}; int stale = 0; char own[300] = "";
        if ((rc = vdb_open(path, &how, &d, err, errlen))) break;
        if (db) rc = vdb_use(d, db, err, errlen);
        if (!rc && w == SET_NOTE) { const int none = o.d.node[x].t == WJ_NULL; if (!none) { wj_dump(&o.d, (uint64_t)x, 0, &b); wjb_put(&b, "", 1); } rc = vdb_note_set(d, table, none ? NULL : (const char *)b.p, err, errlen); }
        else if (!rc) { const int r = vdb_note_get(d, table, &b, &stale, err, errlen); if (r < 0) rc = r; else { vu_s(out, "{\"note\":"); if (r) wjb_put(out, b.p, b.n); else vu_s(out, "null"); cn_kb(out, "stale", stale); vu_s(out, "}"); } }
        const int r = vdb_close(d, own, sizeof own); if (r && !rc) rc = vu_fail(err, errlen, r, "%s", own); free(b.p); break;
    }
    case UNDO: { char *rescue = NULL; if (!(rc = vrc_undo(path, &rescue, err, errlen))) { vu_s(out, "{"); cn_kv(out, "rescue", rescue); vu_s(out, "}"); } free(rescue); break; }
    case SPLIT: { const uint64_t rows = (uint64_t)lp_in(&o, o.x, "rows", 0, 1, INT64_MAX); uint32_t parts = 0; if (!rows) lp_bad(&o, "rows", "given"); if (!o.rc && !(rc = vu_split(path, to, rows, NULL, NULL, &parts, err, errlen))) vu_f(out, "{\"parts\":%u}", (unsigned)parts); break; }
    case DOMAIN_: case PHONE: case YAML: {
        const char *suffix = lp_text(&o, "suffix"); const uint64_t row = cn_u(&o, "row", 0); uint64_t *rows = NULL, m = 0; if (o.rc) break;
        W5Many *s = w5set_open(path, 2, err, errlen); if (!s) { rc = vu_classify(0, err); break; }
        const int64_t c = cn_column(s, col, &rc, err, errlen);
        if (!rc && w == YAML) { WJBuf b = {NULL, 0, 0}; if (w5set_raw_yaml(s, (uint32_t)c, row, &b, err, errlen)) rc = vu_classify(0, err); else { vu_s(out, "{\"text\":"); wj_quote(b.p, b.n, 0, out); vu_s(out, "}"); } free(b.p); }
        else if (!rc) {
            if (w == DOMAIN_ ? w5set_url_find_domain(s, (uint32_t)c, what, suffix, &rows, &m, err, errlen) : w5set_phone_find_cc(s, (uint32_t)c, what, &rows, &m, err, errlen)) rc = vu_classify(0, err);
            else { vu_s(out, "{\"rows\":["); for (uint64_t k = 0; k < m; k++) vu_f(out, "%s%llu", k ? "," : "", VU_U(rows[k])); vu_s(out, "]}"); }
            free(rows);
        }
        w5set_close(s); break;
    }
    case KEYGEN: { const char *key = cn_need(&o, "key"), *pub = cn_need(&o, "pub"), *pw = lp_text(&o, "password"); char fp[65]; if (o.rc) break; if (w5_keygen(key, pub, pw, fp, err, errlen)) rc = vu_classify(0, err); else { vu_s(out, "{"); cn_kv(out, "fingerprint", fp); vu_s(out, "}"); } break; }
    case CRASH: rc = vcol_crash_install(to, err, errlen); break;
    default: vcol_crash_remove();
    }
    if (o.rc) rc = o.rc;
    lp_close(&o); return rc;
}

/* ================================================================ many files */

typedef struct { char sha[65]; uint64_t n; int rc; char err[300]; } CnOne;
typedef struct { const char *path; CnOne *one; } CnCount;
static int64_t cn_count(void *ctx, char *err, size_t errlen) { const CnCount *c = (const CnCount *)ctx; return vu_count(c->path, &c->one->n, err, errlen); }
static int64_t cn_whole(void *ctx, char *err, size_t errlen) { const CnCount *c = (const CnCount *)ctx; W5Many *s = w5set_open(c->path, 2, err, errlen); if (!s) return vu_classify(0, err); const int bad = w5set_verify(s, err, errlen); w5set_close(s); return bad ? vu_classify(0, err) : 0; }
int vcol_files(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; LpOpt o; int rc = 0; uint32_t m = 0; char **own = NULL; const char *const *paths = NULL; const int w = cn_do(&o, ask, n, " do paths path pattern ", "check verify digest count", err, errlen);
    const char *dir = w < 0 ? NULL : lp_text(&o, "path"), *pat = lp_text(&o, "pattern"); if (w >= 0 && !dir) paths = lp_texts(&o, "paths", &m);
    if (!dir && !paths) lp_bad(&o, "paths", "given");
    if (!o.rc && dir) { VuFile *f = NULL; if (!(rc = vu_list(dir, pat, &f, &m, err, errlen))) { own = (char **)edit_xcalloc((m + 1ull) * sizeof *own); for (uint32_t k = 0; k < m; k++) own[k] = vu_path(dir, f[k].path); vu_files_free(f, m); paths = (const char *const *)own; } }
    WkGroup *g = !o.rc && !rc ? wk_group_new() : NULL;
    if (g) {
        static const int ops[] = {WK_CHECK, WK_FN, WK_DIGEST, WK_FN}; CnOne *r = (CnOne *)edit_xcalloc((m + 1ull) * sizeof *r); WkCall *c = (WkCall *)edit_xcalloc((m + 1ull) * sizeof *c); CnCount *q = (CnCount *)edit_xcalloc((m + 1ull) * sizeof *q); uint32_t begun = 0, over = 0, bad = 0;
        for (uint32_t k = 0; k < m; k++) { c[k].op = ops[w]; c[k].group = g; c[k].tag = &r[k]; q[k].path = paths[k]; q[k].one = &r[k]; if (w & 1) { c[k].fn = w == 1 ? cn_whole : cn_count; c[k].ctx = &q[k]; } else c[k].path = paths[k]; if (w == 2) { c[k].out = r[k].sha; c[k].nfound = &r[k].n; } }
        while (over < m) {                                             /* what waits may take a part of the memory only: then the rest begins when some are done */
            char why[300] = ""; int none = 0;
            if (v9_step(over, m)) { wk_group_cancel(g); rc = vu_fail(err, errlen, VU_E_OTHER, "stopped"); break; }
            if (begun < m && !wk_stopped()) { const uint32_t more = wk_batch(c + begun, m - begun, why, sizeof why); begun += more; none = !more; }
            if (over == begun) { rc = vu_fail(err, errlen, VU_E_BUSY, "%s", *why ? why : "it was ended"); break; }
            WkTask *t = NULL; if (wk_group_next(g, &t, begun < m && !none ? 0 : v9_work ? 200 : WK_FOREVER)) continue;
            CnOne *x = (CnOne *)wk_tag(t); const int64_t e = wk_wait(t, WK_FOREVER, x->err, sizeof x->err); x->rc = e < 0 ? (int)e : 0; bad += e < 0; wk_free(t); over++;
        }
        wk_group_free(g);
        if (!rc) {
            vu_f(out, "{\"good\":%u,\"bad\":%u,\"files\":[", (unsigned)(m - bad), (unsigned)bad);
            for (uint32_t k = 0; k < m; k++) { vu_s(out, k ? ",{" : "{"); cn_kv(out, "path", paths[k]); if (!r[k].rc && w == 2) { cn_kv(out, "sha256", r[k].sha); cn_kn(out, "bytes", (int64_t)r[k].n); } if (!r[k].rc && w == 3) cn_kn(out, "rows", (int64_t)r[k].n); cn_kv(out, "error", r[k].rc ? r[k].err : NULL); vu_s(out, "}"); }
            vu_s(out, "]}");
        }
        free(r); free(c); free(q);
    } else if (!o.rc && !rc) rc = vu_fail(err, errlen, VU_E_LIMIT, "no memory for a group");
    if (o.rc) rc = o.rc;
    if (own) { for (uint32_t k = 0; k < m; k++) free(own[k]); free(own); } else free((void *)(uintptr_t)paths);
    lp_close(&o); return rc;
}

/* ================================================================ add-ons */

int vcol_addon_do(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; LpOpt o; int rc = 0, why; char *said = NULL; const int w = cn_do(&o, ask, n, " do name operation path from to width height show values ", "list table test off remove run functions try look", err, errlen);
    const char *name = w == 0 ? NULL : w == 1 || w == 2 || w == 6 ? lp_text(&o, "name") : w > 0 ? cn_need(&o, "name") : NULL, *op = w == 5 ? cn_need(&o, "operation") : NULL, *path = w == 5 ? cn_need(&o, "path") : NULL;
    const WJNode *a = lp_get(&o, o.x, "from"), *b = lp_get(&o, o.x, "to"); const double from = !a ? 0 : a->t == WJ_FLOAT ? a->v.f : (double)a->v.i, to = !b ? 0 : b->t == WJ_FLOAT ? b->v.f : (double)b->v.i; if (a && a->t != WJ_INT && a->t != WJ_FLOAT) lp_bad(&o, "from", "a number of seconds"); if (b && b->t != WJ_INT && b->t != WJ_FLOAT) lp_bad(&o, "to", "a number of seconds");
    const uint32_t wide = (uint32_t)lp_in(&o, o.x, "width", 0, 0, 1 << 20), high = (uint32_t)lp_in(&o, o.x, "height", 0, 0, 1 << 20); const int show = w == 5 && lp_flag(&o, "show");
    if (o.rc) rc = o.rc;
    else if ((why = vcol_addons_ready(err, errlen))) rc = vcol_addons_code(why);
    else if (w == 6) { if ((why = vcol_addon_tell(5, name, &said, err, errlen))) rc = vcol_addons_code(why); else if (said) { vu_s(out, said); vcol_addon_free(said); } }
    else if (w == 8) { if ((why = vcol_addon_tell(6, name, &said, err, errlen))) rc = vcol_addons_code(why); else if (said) { vu_s(out, said); vcol_addon_free(said); } }
    else if (w == 7) { uint32_t m = 0; const char *const *v = lp_get(&o, o.x, "values") ? lp_texts(&o, "values", &m) : NULL; if (o.rc) rc = o.rc; else if (!(rc = vcol_addon_try(name, v, m, &said, err, errlen)) && said) { vu_s(out, said); free(said); } free((void *)(uintptr_t)v); }
    else if (w == 5) { if (!(rc = vcol_addons_run(name, op, path, from, to, wide, high, show, &said, err, errlen)) && said) { vu_s(out, said); free(said); } }
    else if (w < 3) { if ((why = vcol_addon_tell(w + 1, name, &said, err, errlen))) rc = vcol_addons_code(why); else if (said) { vu_s(out, said); vcol_addon_free(said); } }
    else if ((why = vcol_addon_change(w - 1, name, NULL, NULL, err, errlen))) rc = vcol_addons_code(why);
    lp_close(&o); return rc;
}
