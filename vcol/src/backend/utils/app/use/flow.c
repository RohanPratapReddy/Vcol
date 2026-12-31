/* flow.c: part of use.c. Rows that come from files of other programs, or go to them, and from one file of Vcol into another. The source is read piece by piece; the target gets all of it or nothing */

/* ---- where rows go: new tables in a file that is there, or in a new one. A plain file is changed as a copy, a database in one transaction */
typedef struct { const WuAsk *q; char *path, *base, *name, *at; int db, fresh, over, staged, one; uint32_t made; VuStage g; char etag[80]; WuData o; uint64_t rows; } WuLand;      /* one: the only table of a new file */
static int wu_land_open(const WuAsk *q, const char *path, uint32_t tables, int anew, WuLand *l) {      /* anew: what is there makes room */
    V9Stat st; memset(l, 0, sizeof *l); l->q = q; l->path = vu_dup(path, strlen(path)); l->over = !v9_stat(path, &st); l->fresh = anew || !l->over; l->one = l->fresh && tables == 1; const char *b = v9_base(path); const size_t n = strlen(b); l->base = vu_dup(b, wap_ends(b, ".vcol") ? n - 5 : n);
    if (!l->fresh && vdb_is(path) == 1) { l->db = 1; int rc = wu_data_at(q, path, 1, &l->o); if (!rc) rc = wu_table_in(q, &l->o, NULL, NULL); return rc ? rc : vdb_begin(l->o.d, 1, WU_ERR(q)); }
    int closed; if (!l->fresh && wu_kind(path, &closed) != WU_DATASET) return vu_fail(WU_ERR(q), VU_E_ARG, "%s: a table has no place in this file", b);
    uint8_t sha[32]; int rc = l->fresh ? VU_OK : vu_etag(path, 0, l->etag, WU_ERR(q)); if (!rc) rc = vu_stage_open(path, &l->g, WU_ERR(q)); if (rc) return rc;
    l->staged = 1; (void)v9_unlink(l->g.tmp); if (l->fresh) return VU_OK;
    W5FileTables t; memset(&t, 0, sizeof t); if ((rc = ns_copy_out(path, l->g.tmp, sha, WU_ERR(q)))) return rc;
    if (w5file_tables(l->g.tmp, &t, WU_ERR(q))) return vu_classify(0, q->err);
    l->made = t.named ? 0 : 1; w5file_tables_free(&t); return VU_OK;      /* 1: its table will be called like the copy, for a moment */
}
static void wu_land_table(WuLand *l, const char *name) { free(l->name); free(l->at); l->at = NULL; l->name = vu_dup(name, strlen(name)); }
static int wu_land_put(WuLand *l, W5In *in, uint32_t n) {             /* rows of that table; the first ones make it, also when there are none */
    const WuAsk *q = l->q; const uint64_t rows = n ? in[0].rows : 0; int rc = VU_OK; if (!n) return vu_fail(WU_ERR(q), VU_E_ARG, "a table has at least one column");
    if (l->at && !rows) return VU_OK;
    if (l->db) {
        if (!l->at) { VdbTable x; memset(&x, 0, sizeof x); x.name = l->name; x.cols = in; x.ncols = n; x.block.form = VDB_SQL; x.block.outer = VDB_TABLE; x.block.inner = VDB_BOTH; rc = vdb_create(l->o.d, &x, WU_ERR(q)); l->at = vu_dup("", 0); }
        else { W5Op op; memset(&op, 0, sizeof op); op.op = W5OP_APPEND; op.in = in; op.ncols = n; rc = vdb_change(l->o.d, l->name, &op, 1, WU_ERR(q)); }
    } else {
        W5Write w; wu_now(&w);
        if (l->at) rc = w5_append(l->at, in, n, &w, NULL, WU_ERR(q)) ? vpt_w5(q->err, VU_E_DATA) : VU_OK;
        else if (l->one && rows && !strcmp(l->name, l->base)) { rc = w5_write(l->g.tmp, in, n, &w, WU_ERR(q)) ? vpt_w5(q->err, VU_E_DATA) : VU_OK; l->at = vu_dup(l->g.tmp, strlen(l->g.tmp)); }      /* a file that needs no list */
        else {
            rc = l->made == 1 && !strcmp(l->name, l->base) ? vu_fail(WU_ERR(q), VU_E_EXISTS, "there is a table '%s' already", l->name) : w5file_table_add(l->g.tmp, l->name, in, n, &w, WU_ERR(q));
            if (!rc && l->made == 1) {
                l->made = 0; W5FileTables t; memset(&t, 0, sizeof t); if (w5file_tables(l->g.tmp, &t, WU_ERR(q))) rc = vu_classify(0, q->err);
                for (uint32_t k = 0; k < t.n && !rc; k++) if (strcmp(t.t[k].name, l->name)) { char *was = vu_dup(t.t[k].name, strlen(t.t[k].name)); if (strcmp(was, l->base)) rc = w5file_table_rename(l->g.tmp, was, l->base, WU_ERR(q)); free(was); break; }
                w5file_tables_free(&t);
            }
            l->at = vdb_address(l->g.tmp, NULL, l->name);
        }
    }
    if (!rc) { l->rows += rows; rc = wu_left(q); }
    return rc;
}
static int wu_land_end(WuLand *l, int rc) {
    const WuAsk *q = l->q;
    if (l->db) { if (!rc) rc = vdb_commit(l->o.d, WU_ERR(q)); wu_data_end(&l->o); }
    else if (l->staged) { char *t = vu_dup(l->g.tmp, strlen(l->g.tmp)); if (rc) vu_stage_abort(&l->g); else rc = vu_stage_commit(&l->g, l->over ? VU_REPLACE : VU_CREATE, l->fresh ? NULL : l->etag, WU_ERR(q)); tmp_beside(t); free(t); }
    if (l->fresh) { char *lock = vu_join(l->path, ".lock"); v9_unlink(lock); free(lock); }
    free(l->path); free(l->base); free(l->name); free(l->at); memset(l, 0, sizeof *l); return rc;
}

/* ---- cells of other programs, read as the page says. A column of texts keeps them as they are written there: only what is a date or a number all the way down is changed */
typedef struct { int header, comma, dates; VNames none; } WuHow;      /* dates: y, d or m, what is first */
static int wu_how(const WuAsk *q, WuHow *h) {
    memset(h, 0, sizeof *h); char *d = wu_text(q, "dates"); h->header = !wu_has(q, "header") || wu_yes(q, "header"); h->comma = wu_yes(q, "comma"); h->dates = !d || !strcmp(d, "ymd") ? 'y' : !strcmp(d, "dmy") ? 'd' : !strcmp(d, "mdy") ? 'm' : 0; free(d);
    const int64_t l = ov_get(&q->d, q->x, "empty"); if (l >= 0 && q->d.node[l].t == WJ_ARR) { uint64_t at = (uint64_t)l + 1; for (uint64_t k = 0; k < q->d.node[l].n; k++, at = wj_next(&q->d, at)) { char *s = vj_dup(&q->d, (int64_t)at); if (s && *s) vn_add(&h->none, s); free(s); } }
    return h->dates ? VU_OK : vu_fail(WU_ERR(q), VU_E_ARG, "dates are ymd, dmy or mdy");
}
static int wu_when(const uint8_t *p, uint64_t n, int first, char *o) {      /* 3.2.2024, 03/02/2024 10:30 -> as a program writes it. The number of characters, 0: no date */
    int v[3] = {0, 0, 0}, d[3] = {0, 0, 0}; uint64_t k = 0; uint8_t sep = 0;
    for (int i = 0; i < 3; i++) { while (k < n && p[k] >= '0' && p[k] <= '9' && d[i] < 5) { v[i] = 10 * v[i] + p[k++] - '0'; d[i]++; } if (!d[i]) return 0; if (i < 2) { if (k >= n || (p[k] != '.' && p[k] != '/' && p[k] != '-') || (sep && p[k] != sep)) return 0; sep = p[k++]; } }
    const int y = first == 'y' || d[0] == 4 ? 0 : 2, m = !y ? 1 : first == 'm' ? 0 : 1, t = !y ? 2 : first == 'm' ? 1 : 0; if (d[y] != 4 || d[m] > 2 || d[t] > 2) return 0;
    int len = snprintf(o, 40, "%04d-%02d-%02d", v[y], v[m], v[t]);
    if (k < n) {                                                      /* a time behind it: 9:05, 09:05:30, 09:05:30.25 */
        if (p[k] != ' ' && p[k] != 'T') return 0;
        k++; int c[3] = {0, 0, 0}, i = 0; for (; i < 3; i++) { int g = 0; while (k < n && p[k] >= '0' && p[k] <= '9' && g < 3) { c[i] = 10 * c[i] + p[k++] - '0'; g++; } if (!g || g > 2 || (i && g != 2)) return 0; if (k == n || p[k] != ':') { i++; break; } if (i == 2) return 0; k++; }
        if (i < 2) return 0;
        len += snprintf(o + len, 16, " %02d:%02d:%02d", c[0], c[1], c[2]); if (k < n) { if (p[k] != '.' || n - k > 10 || i < 3) return 0; memcpy(o + len, p + k, n - k); len += (int)(n - k); }
    }
    return dta_unit((const uint8_t *)o, (uint64_t)len) < 0 ? 0 : len;
}
static int wu_comma(const uint8_t *p, uint64_t n, char *o) {          /* -1.234,5 -> -1234.5. 0: that is no number; -1: a number with a point, which means something else there */
    uint64_t k = n && *p == '-', m = 0; int run = 0, group = 0, point = 0; if (n > 40) return 0;
    if (k) o[m++] = '-';
    for (; k < n; k++) {
        if (p[k] >= '0' && p[k] <= '9') { o[m++] = (char)p[k]; run++; }
        else if (p[k] == '.' && !point) { if (!run || run > 3 || (group && run != 3)) return -1; group = 1; run = 0; }
        else if (p[k] == ',' && !point) { if (!run || (group && run != 3)) return 0; point = 1; group = 0; run = 0; o[m++] = '.'; }
        else return 0;
    }
    if (!run || (group && run != 3)) return group ? -1 : 0;
    return (int)m;
}
static int wu_isnone(const WuHow *h, const uint8_t *p, uint64_t n) { while (n && *p <= ' ') { p++; n--; } while (n && p[n - 1] <= ' ') n--; for (uint32_t k = 0; k < h->none.n; k++) if (strlen(h->none.c[k]) == n && !memcmp(h->none.c[k], p, n)) return 1; return 0; }
/* the cells as the types see them (o), and as a text keeps them (w; NULL: not needed) */
static void wu_convert(const WuHow *h, int csv, const DtaCells *c, DtaCells *o, DtaCells *w) {
    dta_empty(o); if (w) dta_empty(w); char t[64];
    for (uint64_t r = 0; r < c->n; r++) {
        uint64_t n; const uint8_t *p = dta_get(c, r, &n), *x = p; uint64_t m = n; int k = c->k[r]; if (!dta_null(k) && h->none.n && wu_isnone(h, p, n)) k = 0;
        if (k == 'u' && csv) { while (m && *x <= ' ') { x++; m--; } while (m && x[m - 1] <= ' ') m--; }
        int g = k == 'u' && csv && m ? wu_when(x, m, h->dates, t) : 0; int as = k; if (!g && k == 'u' && csv && h->comma && m && (g = wu_comma(x, m, t)) < 0) { as = 's'; g = 0; }
        if (g) dta_put(o, as, (const uint8_t *)t, (uint64_t)g, 0, 0); else if (dta_null(k)) dta_put(o, k, NULL, 0, 0, 0); else dta_put(o, as, x, m, 0, 0);
        if (w) dta_put(w, dta_null(k) ? k : k == 'u' ? 's' : k, p, dta_null(k) ? 0 : n, 0, 0);
    }
}
typedef struct { char *key; DtaCol *c; uint32_t n; uint64_t rows, wrong; uint64_t used; } WuLook;      /* what a sheet holds: the whole file was read for it, and a page asks for the same again and again */
enum { WU_LOOKS = 16 };
static struct { pthread_mutex_t mu; WuLook l[WU_LOOKS]; uint64_t clock; } wu_looks = {PTHREAD_MUTEX_INITIALIZER, {{NULL, NULL, 0, 0, 0, 0}}, 0};
static void wu_look_end(WuLook *l) { for (uint32_t k = 0; k < l->n; k++) free(l->c[k].name); free(l->c); free(l->key); memset(l, 0, sizeof *l); }
static void wu_look_copy(const WuLook *l, WuLook *o) { *o = *l; o->key = vu_dup(l->key, strlen(l->key)); o->c = (DtaCol *)edit_xcalloc((l->n + 1ull) * sizeof *o->c); for (uint32_t k = 0; k < l->n; k++) { o->c[k] = l->c[k]; o->c[k].name = vu_dup(l->c[k].name, strlen(l->c[k].name)); } }
static int wu_src(const WuAsk *q, const char *path, const WuHow *h, const char *sheet, VcolData **v) { WJBuf w = {NULL, 0, 0}; vu_s(&w, "{"); wu_b(&w, "header", h->header); if (sheet && *sheet) wu_q(&w, "sheet", sheet); vu_s(&w, "}"); const int rc = dta_open_as(path, 0, 1, (const char *)w.p, w.n, v, WU_ERR(q)); free(w.p); return rc; }
static void wu_types(const VcolData *v, const DtaGuess *g, WuLook *l) {
    l->n = v->ncol; l->c = (DtaCol *)edit_xcalloc((v->ncol + 1ull) * sizeof *l->c); for (uint32_t k = 0; k < v->ncol; k++) { l->c[k].name = vu_dup(v->name[k], strlen(v->name[k])); if (v->format == DTA_PARQUET) dtp_type(&v->pq->c[k], &l->c[k]); else dta_type(&g[k], v->format == DTA_JSON, &l->c[k]); }
}
static int wu_look_at(const WuAsk *q, const char *path, const WuHow *h, VcolData *v, WuLook *o) {      /* the types of the columns, from all rows. free with wu_look_end */
    V9Stat st; WJBuf key = {NULL, 0, 0}; memset(o, 0, sizeof *o); if (v9_stat(path, &st)) return vu_fail(WU_ERR(q), VU_E_IO, "%s cannot be read", v9_base(path));
    vu_s(&key, path); vu_f(&key, "\x1f%llu\x1f%lld\x1f%u\x1f%d%d%c", VU_U(st.st_size), (long long)vu_mtime_ns(&st), v->sheet, h->header, h->comma, h->dates); for (uint32_t k = 0; k < h->none.n; k++) { vu_s(&key, "\x1f"); vu_s(&key, h->none.c[k]); } wjb_put(&key, "", 1);
    pthread_mutex_lock(&wu_looks.mu); for (int k = 0; k < WU_LOOKS; k++) if (wu_looks.l[k].key && !strcmp(wu_looks.l[k].key, (const char *)key.p)) { wu_looks.l[k].used = ++wu_looks.clock; wu_look_copy(&wu_looks.l[k], o); break; } pthread_mutex_unlock(&wu_looks.mu);
    if (o->key) { free(key.p); return VU_OK; }
    DtaRead r; DtaGuess *g = (DtaGuess *)edit_xmalloc((v->ncol + 1ull) * sizeof *g); DtaCells t; memset(&t, 0, sizeof t); int rc; for (uint32_t k = 0; k < v->ncol; k++) g[k] = dta_open;
    dta_begin(v, &r); while ((rc = dta_next(v, &r, WU_ERR(q))) > 0) { for (uint32_t k = 0; k < v->ncol; k++) { for (uint64_t i = 0; i < r.c[k].n; i++) o->wrong += r.c[k].k[i] == 'e'; if (v->format != DTA_PARQUET) { wu_convert(h, v->format == DTA_CSV, &r.c[k], &t, NULL); dta_guess(&g[k], &t); } } o->rows += r.n_rows; wu_tell((void *)(uintptr_t)q, o->rows, 0); if ((rc = wu_left(q))) break; }
    dta_end(&r); dta_drop(&t); if (!rc) { wu_types(v, g, o); o->key = (char *)key.p; key.p = NULL; }
    free(g); free(key.p); if (rc) { memset(o, 0, sizeof *o); return rc; }
    pthread_mutex_lock(&wu_looks.mu); int old = 0; for (int k = 1; k < WU_LOOKS; k++) if (wu_looks.l[k].used < wu_looks.l[old].used) old = k; wu_look_end(&wu_looks.l[old]); wu_look_copy(o, &wu_looks.l[old]); wu_looks.l[old].used = ++wu_looks.clock; pthread_mutex_unlock(&wu_looks.mu); return VU_OK;
}
static const char *wu_cls(DtaType t) { return t.t == DT_TEXT ? "text" : t.t == DT_BOOL ? "logical" : t.t == DT_TIME ? t.unit == 3 ? "date" : "datetime" : t.t == DT_JSON || t.t == DT_BYTES ? "any" : "number"; }
/* one batch as columns for a table */
static int wu_batch(const WuAsk *q, const VcolData *v, const WuHow *h, const WuLook *l, const DtaRead *r, DtaCells *t, W5In *in, W5Keep *keep) {
    int rc = VU_OK; for (uint32_t k = 0; k < l->n && !rc; k++) { const DtaCells *c = &r->c[k]; if (v->format != DTA_PARQUET) { const int text = l->c[k].is.t == DT_TEXT; wu_convert(h, v->format == DTA_CSV, c, &t[0], text ? &t[1] : NULL); c = &t[text]; } rc = dta_in(c, &l->c[k], &in[k], keep, WU_ERR(q)); } return rc;
}

/* ---- what is in such a file */
static int wu_sheet_say(const WuAsk *q, const char *path, const WuHow *h, VcolData *v, const char *name, WJBuf *out) {
    WuLook l; const int rc = wu_look_at(q, path, h, v, &l); if (rc) return rc;
    vu_s(out, "{"); wu_q(out, "name", name); wu_b(out, "table", 1); wu_n(out, "rows", l.rows); vu_s(out, ",\"columns\":["); uint32_t loose = 0; const char *one = NULL;
    for (uint32_t k = 0; k < l.n; k++) { vu_s(out, k ? ",{" : "{"); wu_q(out, "name", l.c[k].name); wu_q(out, "type", wu_cls(l.c[k].is)); vu_s(out, "}"); if (l.c[k].loose && v->format != DTA_CSV) { loose++; if (!one) one = l.c[k].name; } }
    vu_s(out, "],\"notes\":["); int any = 0; char t[300];
    if (loose) { snprintf(t, sizeof t, loose == 1 ? "%.200s holds several kinds of values and becomes text" : "%.200s and %u other columns hold several kinds of values and become text", one, loose - 1); vu_q(out, t); any = 1; }
    if (l.wrong) { snprintf(t, sizeof t, "%llu cells show an error and become empty", VU_U(l.wrong)); if (any) vu_s(out, ","); vu_q(out, t); }
    vu_s(out, "]}"); wu_look_end(&l); return VU_OK;
}
static int wu_strange(const WuAsk *q, int rc) { return rc == VU_E_UNSUPPORTED || (rc == VU_E_DATA && (strstr(q->err, "no table that is known") || strstr(q->err, "there is nothing in it"))); }
static int wu_source(const WuAsk *q, WJBuf *out) {
    char *path = NULL; WuHow h; V9Stat st; int closed, rc = wu_how(q, &h); if (!rc) rc = wu_own(q, RG_SELECT, WU_THERE, &path); if (rc) { vnames_free(&h.none); return rc; }
    const uint64_t bytes = v9_stat(path, &st) ? 0 : (uint64_t)st.st_size; const int kind = wu_kind(path, &closed);
    if (kind == WU_DATASET || kind == WU_DATABASE) {
        WuData o; WJBuf f = {NULL, 0, 0}; WJDoc d; wj_init(&d); int64_t l = -1; if (!(rc = wu_data_at(q, path, 0, &o))) { rc = wu_facts(q, &o, &f); wu_data_end(&o); }
        if (!rc && ((l = wj_parse(&d, f.p, f.n)) < 0 || (l = ov_get(&d, l, "tables")) < 0)) rc = vu_fail(WU_ERR(q), VU_E_CORRUPT, "the tables cannot be read");
        if (!rc) { vu_s(out, "{\"kind\":\"database\""); wu_n(out, "bytes", bytes); vu_s(out, ",\"sheets\":["); uint64_t at = (uint64_t)l + 1; for (uint64_t k = 0; k < d.node[l].n; k++, at = wj_next(&d, at)) { char *n = vj_dup(&d, ov_get(&d, (int64_t)at, "name")); vu_s(out, k ? ",{" : "{"); wu_q(out, "name", n); wu_b(out, "table", 1); wu_n(out, "rows", (uint64_t)vj_int(&d, (int64_t)at, "rows", 0)); vu_s(out, ",\"columns\":"); wj_dump(&d, (uint64_t)ov_get(&d, (int64_t)at, "columns"), 0, out); vu_s(out, ",\"notes\":[]}"); free(n); } vu_s(out, "]}"); }
        wj_free(&d); free(f.p);
    } else if (kind || closed) { vu_s(out, "{\"kind\":\"\""); wu_n(out, "bytes", bytes); vu_s(out, ",\"sheets\":[]}"); }
    else {
        static const char *const word[] = {"csv", "jsonl", "xlsx", "parquet"}; VcolData *v = NULL; const uint64_t was = out->n; VNames s; memset(&s, 0, sizeof s); rc = wu_src(q, path, &h, NULL, &v); int fmt = v ? v->format : -1;
        if (!v && rc == VU_E_DATA && strstr(q->err, "is empty")) { fmt = DTA_EXCEL; XlBook b; memset(&b, 0, sizeof b); if (!(rc = xl_book(&b, path, WU_ERR(q)) ? dta_e(q->err) : VU_OK)) for (uint32_t k = 0; k < b.n; k++) if (b.s[k].name) vn_add(&s, b.s[k].name); xl_close(&b); }      /* the first sheet has nothing in it, others may */
        else if (v && fmt == DTA_EXCEL) for (uint32_t k = 0; k < v->book.n; k++) vn_add(&s, v->book.s[k].name);
        if (rc && wu_strange(q, rc)) { *q->err = 0; rc = VU_OK; vu_s(out, "{\"kind\":\"\""); wu_n(out, "bytes", bytes); vu_s(out, ",\"sheets\":[]}"); }
        else if (!rc) {
            vu_s(out, "{"); wu_q(out, "kind", word[fmt]); wu_n(out, "bytes", bytes); vu_s(out, ",\"sheets\":["); if (fmt != DTA_EXCEL) rc = wu_sheet_say(q, path, &h, v, v9_base(path), out);
            for (uint32_t k = 0; k < s.n && !rc; k++) {
                if (k) vu_s(out, ",");
                if (v && !strcmp(v->book.s[v->sheet].name, s.c[k])) { rc = wu_sheet_say(q, path, &h, v, s.c[k], out); continue; }
                VcolData *x = NULL; if (!(rc = wu_src(q, path, &h, s.c[k], &x))) { rc = wu_sheet_say(q, path, &h, x, s.c[k], out); vcol_data_close(x); }
                else if (rc != VU_E_LIMIT && rc != VU_E_OTHER && rc != VU_E_IO) { const int empty = strstr(q->err, "is empty") != NULL; *q->err = 0; rc = VU_OK; vu_s(out, "{"); wu_q(out, "name", s.c[k]); vu_f(out, ",\"table\":false,\"rows\":0,\"columns\":[],\"notes\":[\"%s\"]}", empty ? "it is empty" : "a chart, or no cells"); }
            }
            vu_s(out, "]}"); if (rc) out->n = was;
        }
        vcol_data_close(v); vnames_free(&s);
    }
    vnames_free(&h.none); free(path); return rc;
}
static int wu_source_rows(const WuAsk *q, WJBuf *out) {
    char *path = NULL, *sheet = wu_text(q, "sheet"); WuHow h; int closed; VcolData *v = NULL; WuLook l; memset(&l, 0, sizeof l); int64_t n = wu_int(q, "count", 20); if (n < 1 || n > 1000) n = 20;
    int rc = wu_how(q, &h); if (!rc) rc = wu_own(q, RG_SELECT, WU_THERE, &path); const int kind = rc ? 0 : wu_kind(path, &closed);
    if (!rc && kind) {
        WuData o; WJBuf w = {NULL, 0, 0}; WJDoc d; int64_t x = -1; if (!(rc = wu_data_at(q, path, 0, &o))) { if (!(rc = wu_table(q, &o, sheet ? sheet : ""))) { vu_s(&w, "{\"do\":\"run\""); wu_q(&w, "table", sheet); wu_n(&w, "count", (uint64_t)n); if (!(rc = wu_engine(q, &o, &w, &d, "rows", &x))) { vu_s(out, "{\"rows\":"); wj_dump(&d, (uint64_t)x, 0, out); vu_s(out, "}"); } wj_free(&d); } wu_data_end(&o); }
        free(w.p);
    } else if (!rc) rc = wu_src(q, path, &h, NULL, &v);
    if (v && !rc && v->format == DTA_EXCEL && sheet && strcmp(sheet, v->book.s[v->sheet].name)) { vcol_data_close(v); v = NULL; rc = wu_src(q, path, &h, sheet, &v); }
    if (v && !rc && !(rc = wu_look_at(q, path, &h, v, &l))) {
        DtaRead r; DtaCells t[2]; memset(t, 0, sizeof t); dta_begin(v, &r); int more = dta_next(v, &r, WU_ERR(q)); if (more < 0) rc = more; W5In *in = (W5In *)edit_xcalloc((l.n + 1ull) * sizeof *in); W5Keep keep = {NULL, 0, 0}; const uint64_t m = more > 0 ? r.n_rows < (uint64_t)n ? r.n_rows : (uint64_t)n : 0;
        for (uint32_t k = 0; k < l.n && more > 0; k++) if (r.c[k].n > m) { r.c[k].n = m; r.c[k].b.n = m ? r.c[k].end[m - 1] : 0; }
        if (!rc && m) rc = wu_batch(q, v, &h, &l, &r, t, in, &keep);
        if (!rc) { vu_s(out, "{\"rows\":["); for (uint64_t i = 0; i < m; i++) { vu_s(out, i ? ",[" : "["); for (uint32_t k = 0; k < l.n; k++) { if (k) vu_s(out, ","); const DtaCells *c = &r.c[k]; DtaCells a, b; memset(&a, 0, sizeof a); memset(&b, 0, sizeof b); DtaCells z = *c; if (v->format != DTA_PARQUET) { const uint64_t f = i ? c->end[i - 1] : 0; uint64_t e = c->end[i] - f; z.n = 1; z.k = c->k + i; z.end = &e; z.b.p = c->b.p ? c->b.p + f : NULL; z.b.n = e; wu_convert(&h, v->format == DTA_CSV, &z, &a, &b); c = l.c[k].is.t == DT_TEXT ? &b : &a; }
                const uint64_t at = v->format == DTA_PARQUET ? i : 0; uint64_t e; const uint8_t *p = dta_get(c, at, &e); const int kind_ = c->k[at], ty = l.c[k].is.t; if (dta_null(kind_)) vu_s(out, "null"); else if (ty == DT_BOOL) vu_s(out, ieq(p, e, "true") ? "true" : "false"); else if ((ty == DT_INT || ty == DT_UINT || ty == DT_FLOAT || ty == DT_DEC || (ty == DT_JSON && kind_ != 's')) && e) { double fl; if (ty == DT_FLOAT && (!as_float(p, e, &fl) || !isfinite(fl))) vu_s(out, "null"); else wjb_put(out, p, e); } else if (ty == DT_TIME && e >= 10 && l.c[k].is.unit > 3) { vu_s(out, "\""); wjb_put(out, p, 10); vu_s(out, "T"); if (e > 11) wjb_put(out, p + 11, e - 11); else vu_s(out, "00:00:00"); vu_s(out, "\""); } else if (kind_ == 'x') vu_f(out, "\"%llu bytes\"", VU_U(e)); else if (wj_utf8(p, e)) wj_quote(p, e, 0, out); else vu_s(out, "\"?\"");
                dta_drop(&a); dta_drop(&b); } vu_s(out, "]"); } vu_s(out, "]}"); }
        w5b_keep_free(&keep); free(in); dta_drop(&t[0]); dta_drop(&t[1]); dta_end(&r);
    }
    vcol_data_close(v); wu_look_end(&l); vnames_free(&h.none); free(path); free(sheet); return rc;
}

/* ---- rows of a table, or of a command, for another file */
typedef struct { WuData *o; Vdb *from; char *name; int temp; W5Many *s; VuSchema t; uint32_t *col, n; uint64_t rows; } WuFrom;      /* s NULL: there are no rows */
static void wu_from_end(WuFrom *f) { char e[300]; if (f->s) w5set_close(f->s); vu_schema_free(&f->t); free(f->col); if (f->temp) { WJBuf w = {NULL, 0, 0}; vu_s(&w, "DROP TABLE temp."); wu_name(&w, f->name); (void)wap_run(f->o->d, &w, e, sizeof e); free(w.p); } free(f->name); memset(f, 0, sizeof *f); }
static int wu_from_sql(const WuAsk *q, WuData *o, const char *sql, WuFrom *f) {      /* a table for the moment, so the types stay. The file is open for reading only */
    WJBuf w = {NULL, 0, 0}; memset(f, 0, sizeof *f); f->o = o; f->name = vu_dup("answer", 6); vu_s(&w, "CREATE TEMP TABLE answer AS "); vu_s(&w, sql); vdb_limits(o->d, WAP_MEM, q->stop); int rc = wap_run(o->d, &w, WU_ERR(q)); vdb_limits(o->d, 0, q->stop); free(w.p); if (rc) return rc;
    f->temp = 1; f->from = o->d->temp; *q->err = 0; f->s = vdb_table(f->from, f->name, WU_ERR(q)); if (!f->s && *q->err) return vu_classify(0, q->err);
    f->rows = f->s ? w5set_rows(f->s) : 0; return wu_fields(f->from, f->name, &f->t, WU_ERR(q));
}
static int wu_from(const WuAsk *q, WuData *o, const char *table, const VNames *cols, WuFrom *f) {
    memset(f, 0, sizeof *f); f->o = o; f->from = o->d; *q->err = 0; f->s = vdb_table(o->d, table, WU_ERR(q)); int rc = VU_OK;
    if (!f->s) {                                                      /* in parts, or without rows */
        WJBuf w = {NULL, 0, 0}; *q->err = 0; vu_s(&w, "SELECT "); for (uint32_t k = 0; k < cols->n; k++) { if (k) vu_s(&w, ", "); wu_name(&w, cols->c[k]); } vu_s(&w, cols->n ? " FROM " : "* FROM "); wu_name(&w, table); wjb_put(&w, "", 1); rc = wu_from_sql(q, o, (const char *)w.p, f); free(w.p); return rc;
    }
    f->name = vu_dup(table, strlen(table)); f->rows = w5set_rows(f->s); char *at = o->plain ? wu_plain_at(o, o->path, table) : NULL; rc = wu_schema(q, o, at, table, &f->t); free(at); if (rc || !cols->n) return rc;
    f->col = (uint32_t *)edit_xcalloc((cols->n + 1ull) * 4); for (uint32_t k = 0; k < cols->n && !rc; k++) { const int64_t c = w5set_find_name(f->s, (const uint8_t *)cols->c[k], (uint32_t)strlen(cols->c[k])); if (c < 0) rc = vu_fail(WU_ERR(q), VU_E_NOTFOUND, "there is no column '%s'", cols->c[k]); else f->col[f->n++] = (uint32_t)c; }
    return rc;
}
static int wu_pour(const WuAsk *q, const WuFrom *f, WuLand *l) {
    int rc = VU_OK; if (!f->rows) { VuBatch b; WuCol *c = (WuCol *)edit_xcalloc((f->t.n + 1ull) * sizeof *c); for (uint32_t k = 0; k < f->t.n; k++) c[k].name = vu_dup(f->t.f[k].name, f->t.f[k].name_len); if (!(rc = wu_fit(q, c, f->t.n, &f->t, &b))) { rc = wu_land_put(l, b.in, b.n); vu_batch_free(&b); } for (uint32_t k = 0; k < f->t.n; k++) wu_col_end(&c[k]); free(c); return rc; }
    const uint32_t nc = f->col ? f->n : w5set_ncols(f->s); uint32_t *col = (uint32_t *)edit_xcalloc((nc + 1ull) * 4); for (uint32_t k = 0; k < nc; k++) col[k] = f->col ? f->col[k] : k;
    for (uint64_t at = 0; at < f->rows && !rc; at += 250000) { InList in; memset(&in, 0, sizeof in); const uint64_t n = f->rows - at < 250000 ? f->rows - at : 250000; wu_tell((void *)(uintptr_t)q, at, f->rows); if (!(rc = vvd_input(f->s, col, nc, NULL, at, n, &in, WU_ERR(q)))) rc = wu_land_put(l, in.c, in.n); in_free(&in); }
    free(col); return rc;
}
static void wu_list_of(const WuAsk *q, const char *key, VNames *n) { const int64_t l = ov_get(&q->d, q->x, key); uint64_t at = (uint64_t)l + 1; for (uint64_t k = 0; l >= 0 && q->d.node[l].t == WJ_ARR && k < q->d.node[l].n; k++, at = wj_next(&q->d, at)) { char *s = vj_dup(&q->d, (int64_t)at); if (s) vn_add(n, s); free(s); } }
static int wu_own_either(const WuAsk *q, char **path) { V9Stat st; int rc = wu_own(q, RG_CREATE, WU_NEW, path); if (rc != VU_E_EXISTS) return rc; *q->err = 0; if (!(rc = wu_own(q, WU_CHANGE, WU_THERE, path)) && !v9_stat(*path, &st)) rc = may_go(*path, VCOL_MAY_APPEND, WU_ERR(q)); if (rc) { free(*path); *path = NULL; } return rc; }

static int wu_import_go(const WuAsk *q, const char *from, const char *to, const WuHow *h, int64_t list, WJBuf *out) {
    WuLand l; const uint32_t n = (uint32_t)q->d.node[list].n; int closed; const int kind = wu_kind(from, &closed); int rc = wu_land_open(q, to, n, 0, &l); WuData o; memset(&o, 0, sizeof o); if (!rc && kind) rc = wu_data_at(q, from, 0, &o);
    uint64_t at = (uint64_t)list + 1; for (uint32_t k = 0; k < n && !rc; k++, at = wj_next(&q->d, at)) {
        char *sheet = vj_dup(&q->d, ov_get(&q->d, (int64_t)at, "sheet")), *name = vj_dup(&q->d, ov_get(&q->d, (int64_t)at, "name")); VcolData *v = NULL; WuLook look; memset(&look, 0, sizeof look); if (!name || !*name) rc = vu_fail(WU_ERR(q), VU_E_ARG, "which table, and what is it called here?"); else wu_land_table(&l, name);
        if (!rc && kind) { WuFrom f; VNames none; memset(&none, 0, sizeof none); if (!(rc = wu_table(q, &o, sheet ? sheet : ""))) { if (!(rc = wu_from(q, &o, sheet, &none, &f))) rc = wu_pour(q, &f, &l); wu_from_end(&f); } }
        else if (!rc) {
            int csv = 0; rc = wu_src(q, from, h, NULL, &v); csv = v && v->format != DTA_EXCEL; if (!csv && (rc == VU_OK || strstr(q->err, "is empty")) && sheet && (!v || strcmp(sheet, v->book.s[v->sheet].name))) { vcol_data_close(v); v = NULL; *q->err = 0; rc = wu_src(q, from, h, sheet, &v); }
            if (!rc && !(rc = wu_look_at(q, from, h, v, &look))) {
                DtaRead r; DtaCells t[2]; memset(t, 0, sizeof t); W5In *in = (W5In *)edit_xcalloc((look.n + 1ull) * sizeof *in); int more = 1, first = 1; dta_begin(v, &r); uint64_t done = 0;
                while (!rc && more > 0) { if ((more = dta_next(v, &r, WU_ERR(q))) < 0) { rc = more; break; } if (!more && !first) break; W5Keep keep = {NULL, 0, 0}; if (!(rc = wu_batch(q, v, h, &look, &r, t, in, &keep))) rc = wu_land_put(&l, in, look.n); w5b_keep_free(&keep); first = 0; done += r.n_rows; wu_tell((void *)(uintptr_t)q, done, look.rows); }
                free(in); dta_drop(&t[0]); dta_drop(&t[1]); dta_end(&r);
            }
        }
        vcol_data_close(v); wu_look_end(&look); free(sheet); free(name);
    }
    if (!rc) { vu_s(out, "{"); wu_n(out, "rows", l.rows); vu_s(out, "}"); }
    wu_data_end(&o); return wu_land_end(&l, rc);
}
static int wu_import(const WuAsk *q, WJBuf *out) {
    char *to = NULL, *from = NULL; WuHow h; int rc = wu_how(q, &h); const int64_t l = ov_get(&q->d, q->x, "tables"); if (!rc && (l < 0 || q->d.node[l].t != WJ_ARR || !q->d.node[l].n || q->d.node[l].n > 10000)) rc = vu_fail(WU_ERR(q), VU_E_ARG, "which tables?");
    if (!rc) rc = wu_other(q, RG_SELECT, WU_THERE, &from);
    if (!rc) rc = wu_own_either(q, &to);
    if (!rc && !strcmp(from, to)) rc = vu_fail(WU_ERR(q), VU_E_ARG, "that is the same file");
    if (!rc) rc = wu_import_go(q, from, to, &h, l, out);
    vnames_free(&h.none); free(from); free(to); return rc;
}
static int wu_table_new(const WuAsk *q, WJBuf *out) {                 /* the rows are the data: [[value,..],..] */
    char *path = NULL, *table = wu_text(q, "table"); const int64_t cl = ov_get(&q->d, q->x, "columns"); int rc = !table || !*table || cl < 0 || q->d.node[cl].t != WJ_ARR || !q->d.node[cl].n || q->d.node[cl].n > DTA_COLS ? vu_fail(WU_ERR(q), VU_E_ARG, "a table has a name and columns") : VU_OK; WJDoc d; wj_init(&d); int64_t top = -1;
    const uint32_t n = rc ? 0 : (uint32_t)q->d.node[cl].n; WuCol *c = (WuCol *)edit_xcalloc((n + 1ull) * sizeof *c); VuSchema s; s.n = 0; s.f = (VuField *)edit_xcalloc((n + 1ull) * sizeof *s.f); uint64_t at = (uint64_t)cl + 1;
    for (uint32_t k = 0; k < n && !rc; k++, at = wj_next(&q->d, at)) { char *cls = vj_dup(&q->d, ov_get(&q->d, (int64_t)at, "type")); c[k].name = vj_dup(&q->d, ov_get(&q->d, (int64_t)at, "name")); if (!c[k].name || !*c[k].name || wu_field(cls, c[k].name, &s.f[k])) rc = vu_fail(WU_ERR(q), VU_E_ARG, "a column has a name and a type"); else if (vu_schema_find(&s, c[k].name, strlen(c[k].name)) >= 0) rc = vu_fail(WU_ERR(q), VU_E_ARG, "two columns are called '%s'", c[k].name); else s.n++; free(cls); }
    if (!rc && q->ndata && ((top = wj_parse(&d, q->data, q->ndata)) < 0 || d.node[top].t != WJ_ARR)) rc = vu_fail(WU_ERR(q), VU_E_ARG, "the rows cannot be read");
    uint64_t r = (uint64_t)top + 1; for (uint64_t k = 0; !rc && top >= 0 && k < d.node[top].n; k++, r = wj_next(&d, r)) { if (d.node[r].t != WJ_ARR || d.node[r].n != n) { rc = vu_fail(WU_ERR(q), VU_E_ARG, "row %llu has another number of values than the table has columns", VU_U(k + 1)); break; } uint64_t v = r + 1; for (uint32_t i = 0; i < n; i++, v = wj_next(&d, v)) wu_col_json(&c[i], &d, (int64_t)v); }
    VuBatch b; WuLand l; if (!rc && !(rc = wu_own_either(q, &path)) && !(rc = wu_fit(q, c, n, &s, &b))) { rc = wu_land_open(q, path, 1, 0, &l); wu_land_table(&l, table); if (!rc) rc = wu_land_put(&l, b.in, b.n); const uint64_t rows = l.rows; rc = wu_land_end(&l, rc); vu_batch_free(&b); if (!rc) { vu_s(out, "{"); wu_n(out, "rows", rows); vu_s(out, "}"); } }
    for (uint32_t k = 0; k < n; k++) wu_col_end(&c[k]);
    free(c); free(s.f); wj_free(&d); free(path); free(table); return rc;
}
static int wu_copy(const WuAsk *q, WJBuf *out) {
    char *from = NULL, *to = NULL, *table = wu_text(q, "table"), *sql = wu_text(q, "sql"), *into = NULL; const int join = wu_yes(q, "into"), whole = !table && !sql; const int64_t version = wu_int(q, "version", 0); VNames cols; memset(&cols, 0, sizeof cols); wu_list_of(q, "columns", &cols); WuOld old; memset(&old, 0, sizeof old); uint64_t rows = 0;
    int rc = wu_own(q, RG_SELECT, WU_THERE, &from);
    if (!rc) rc = join ? wu_other(q, WU_CHANGE, WU_THERE, &to) : wu_target(q, &to);
    if (!rc && join) rc = may_go(to, VCOL_MAY_APPEND, WU_ERR(q));
    if (!rc) rc = wu_old(q, from, version > 0 ? (uint64_t)version : 0, &old);
    if (!rc && !strcmp(from, to)) rc = vu_fail(WU_ERR(q), VU_E_ARG, "that is the same file");
    if (!rc && whole && join) rc = vu_fail(WU_ERR(q), VU_E_ARG, "which table?");
    if (!rc && whole) {                                               /* its pages, programs and versions lie beside it, and stay there */
        WuData o; if (!(rc = wu_data_at(q, old.path, 0, &o))) { VNames all; memset(&all, 0, sizeof all); if (!o.plain) rc = wu_dbs(q, &o, &all); for (uint32_t z = 0; !rc && z < (o.plain ? 1 : all.n); z++) if ((o.plain || !(rc = vdb_use(o.d, all.c[z], WU_ERR(q)))) && !(rc = wu_list(q, &o))) { uint64_t at = (uint64_t)o.l + 1; for (uint64_t k = 0; k < o.j.node[o.l].n; k++, at = wj_next(&o.j, at)) rows += (uint64_t)vj_int(&o.j, (int64_t)at, "rows", 0); } vnames_free(&all); wu_data_end(&o); }
        VuStage g; uint8_t sha[32]; if (!rc && !(rc = vu_stage_open(to, &g, WU_ERR(q)))) { (void)v9_unlink(g.tmp); rc = vdb_is(old.path) == 1 ? vdb_backup(old.path, g.tmp, WU_ERR(q)) : ns_copy_out(old.path, g.tmp, sha, WU_ERR(q)); if (rc) vu_stage_abort(&g); else rc = vu_stage_commit(&g, wu_yes(q, "replace") ? VU_REPLACE : VU_CREATE, NULL, WU_ERR(q)); char *lock = vu_join(to, ".lock"); v9_unlink(lock); free(lock); }
    } else if (!rc) {
        WuData o; WuFrom f; WuLand l; memset(&f, 0, sizeof f); const char *b = v9_base(to); const size_t n = strlen(b); into = join && table ? vu_dup(table, strlen(table)) : sql || !table ? vu_dup(b, wap_ends(b, ".vcol") ? n - 5 : n) : vu_dup(table, strlen(table));
        if (!(rc = wu_data_at(q, old.path, 0, &o))) { if (!(rc = wu_table(q, &o, sql ? NULL : table)) && !(rc = sql ? wu_from_sql(q, &o, sql, &f) : wu_from(q, &o, table, &cols, &f))) { rc = wu_land_open(q, to, 1, !join, &l); wu_land_table(&l, into); if (!rc) rc = wu_pour(q, &f, &l); rows = l.rows; rc = wu_land_end(&l, rc); } if (f.o) wu_from_end(&f); wu_data_end(&o); }
    }
    if (!rc) { vu_s(out, "{"); wu_n(out, "rows", rows); vu_s(out, "}"); }
    wu_old_end(&old); vnames_free(&cols); free(from); free(to); free(table); free(sql); free(into); return rc;
}

/* ---- Parquet, with the writer of utils/viewers/data: it wants a file that was read, so it gets a schema of ours */
static void wu_pq_col(WJBuf *w, const char *name, int phys, int old, int places, int logical, int unit) {
    int l = 0; dtp_wi(w, &l, 1, 5, phys); dtp_wi(w, &l, 3, 5, 1); dtp_wf(w, &l, 4, 8); dtp_wu(w, strlen(name)); vu_s(w, name); if (old >= 0) dtp_wi(w, &l, 6, 5, old); if (logical == 5) { dtp_wi(w, &l, 7, 5, places); dtp_wi(w, &l, 8, 5, 18); }
    if (logical) {
        int m = 0, x = 0; dtp_wf(w, &l, 10, 12); dtp_wf(w, &m, logical, 12); if (logical == 5) { dtp_wi(w, &x, 1, 5, places); dtp_wi(w, &x, 2, 5, 18); }
        if (logical == 8) { int u = 0; dtp_wf(w, &x, 1, 2); dtp_wf(w, &x, 2, 12); dtp_wf(w, &u, unit - 6, 12); dtp_w0(w); dtp_w0(w); }      /* false: no zone is said */
        dtp_w0(w); dtp_w0(w);
    }
    dtp_w0(w);
}
static int wu_pq_kind(const VuField *f, DtaType *t) {                 /* can the writer take it as it is? */
    memset(t, 0, sizeof *t); if (!strcmp(f->type, "bool")) t->t = DT_BOOL; else if (!strcmp(f->type, "i8")) t->t = DT_INT; else if (!strcmp(f->type, "f8")) { t->t = DT_FLOAT; t->w = 8; } else if (!strcmp(f->type, "text")) t->t = DT_TEXT; else if (!strcmp(f->type, "json")) t->t = DT_JSON; else if (!strcmp(f->type, "bytes")) t->t = DT_BYTES;
    else if (!strcmp(f->type, "decimal") && f->places >= 0 && f->places <= 18) { t->t = DT_DEC; t->places = (uint8_t)f->places; } else if (!strcmp(f->type, "datetime") && (f->unit == 3 || (f->unit >= 7 && f->unit <= 9))) { t->t = DT_TIME; t->unit = (uint8_t)f->unit; } else return 0;
    return 1;
}
static int wu_parquet(const WuAsk *q, WuData *o, WuFrom *f, const char *to) {      /* f: a table for the moment */
    WJBuf w = {NULL, 0, 0}; int same = 1, rc = VU_OK; DtaType t;
    for (uint32_t k = 0; k < f->t.n; k++) same &= wu_pq_kind(&f->t.f[k], &t);
    if (!same) {
        vu_s(&w, "CREATE TEMP TABLE plainer AS SELECT "); for (uint32_t k = 0; k < f->t.n; k++) { const char *y = f->t.f[k].type; if (k) vu_s(&w, ", "); if (wu_pq_kind(&f->t.f[k], &t)) { wu_name(&w, f->t.f[k].name); continue; } vu_s(&w, "CAST("); wu_name(&w, f->t.f[k].name); vu_f(&w, " AS %s) AS ", (*y == 'i' || (*y == 'u' && strcmp(y, "u8"))) && strlen(y) == 2 ? "BIGINT" : *y == 'f' && strlen(y) == 2 ? "DOUBLE PRECISION" : !strcmp(y, "datetime") ? "TIMESTAMP" : "TEXT"); wu_name(&w, f->t.f[k].name); }
        vu_s(&w, " FROM temp.answer"); vdb_limits(o->d, WAP_MEM, q->stop); rc = wap_run(o->d, &w, WU_ERR(q)); vdb_limits(o->d, 0, q->stop); free(w.p); memset(&w, 0, sizeof w); if (rc) return rc;
        if (f->s) w5set_close(f->s);
        f->s = NULL; vu_schema_free(&f->t); memset(&f->t, 0, sizeof f->t); free(f->name); f->name = vu_dup("plainer", 7); if ((rc = wu_fields(f->from, f->name, &f->t, WU_ERR(q)))) return rc;
    }
    VcolData v; DtaForm g; memset(&v, 0, sizeof v); memset(&g, 0, sizeof g); g.n = f->t.n; g.none = !f->rows; g.c = (DtaCol *)edit_xcalloc((f->t.n + 1ull) * sizeof *g.c); g.table = vdb_address(f->from->file, f->from->use, f->name);
    dtp_wl(&w, 12, f->t.n + 1ull); { int l = 0; dtp_wf(&w, &l, 4, 8); dtp_wu(&w, 6); vu_s(&w, "schema"); dtp_wi(&w, &l, 5, 5, f->t.n); dtp_w0(&w); }
    for (uint32_t k = 0; k < f->t.n && !rc; k++) {
        const VuField *x = &f->t.f[k]; if (!wu_pq_kind(x, &t)) { rc = vu_fail(WU_ERR(q), VU_E_UNSUPPORTED, "column '%s' has a type that does not go into a Parquet file", x->name); break; } g.c[k].is = t; g.c[k].name = x->name;
        switch (t.t) {
        case DT_BOOL: wu_pq_col(&w, x->name, DTP_BOOL, -1, 0, 0, 0); break; case DT_INT: wu_pq_col(&w, x->name, DTP_I64, -1, 0, 0, 0); break; case DT_FLOAT: wu_pq_col(&w, x->name, DTP_DOUBLE, -1, 0, 0, 0); break; case DT_DEC: wu_pq_col(&w, x->name, DTP_I64, 5, t.places, 5, 0); break;
        case DT_TIME: if (t.unit == 3) wu_pq_col(&w, x->name, DTP_I32, 6, 0, 6, 0); else wu_pq_col(&w, x->name, DTP_I64, t.unit == 7 ? 9 : t.unit == 8 ? 10 : -1, 0, 8, t.unit); break;
        case DT_JSON: wu_pq_col(&w, x->name, DTP_BYTES, 19, 0, 12, 0); break; case DT_BYTES: wu_pq_col(&w, x->name, DTP_BYTES, -1, 0, 0, 0); break; default: wu_pq_col(&w, x->name, DTP_BYTES, 0, 0, 1, 0);
        }
    }
    DtpFile *p = (DtpFile *)edit_xcalloc(sizeof *p); DtpIn in = {w.p, w.p + w.n, 0}; if (!rc) rc = dtp_schema(p, &in, v9_base(to), WU_ERR(q)); for (uint32_t k = 0; k < p->n; k++) p->c[k].codec = 1;
    p->version = 1; p->schema.at = 0; p->schema.n = w.n; v.pq = p; v.map.p = w.p; v.map.n = w.n; v.path = (char *)(uintptr_t)v9_base(to);
    if (!rc) { DtaOut u; memset(&u, 0, sizeof u); u.fd = v9_open(to, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_BINARY, 0666); if (u.fd < 0) rc = vu_fail(WU_ERR(q), VU_E_IO, "%s cannot be written", v9_base(to)); else { rc = dtp_save(&v, &g, &u, WU_ERR(q)); if (!rc) rc = dta_flush(&u, 0, WU_ERR(q)); v9_close_fd(u.fd); } free(u.b.p); }
    dtp_free(p); free(g.table); free(g.c); free(w.p); return rc;
}
static int wu_out(const WuAsk *q, WJBuf *out) {
    WuData o; char *table = NULL, *to = NULL, *kind = wu_text(q, "kind"); uint64_t rows = 0; const int over = wu_yes(q, "replace"); static const char kinds[] = " xlsx csv jsonl parquet "; WJBuf w = {NULL, 0, 0}, r = {NULL, 0, 0}; WJDoc d; wj_init(&d); int64_t x = -1; char end[16] = "";
    int rc = !kind || !wu_in(kinds, kind) ? vu_fail(WU_ERR(q), VU_E_ARG, "kind is xlsx, csv, jsonl or parquet") : VU_OK; if (!rc) snprintf(end, sizeof end, ".%s", kind); if (!rc && !(rc = wu_target(q, &to)) && !wap_ends(to, end)) rc = vu_fail(WU_ERR(q), VU_E_ARG, "the name has to end with %s", end); if (rc) { free(to); free(kind); return rc; }
    if (!(rc = wu_open(q, 0, &o, &table))) {
        const int xl = !strcmp(kind, "xlsx"); vu_s(&w, "{"); wu_q(&w, "do", xl ? "excel" : "sql"); wu_q(&w, "table", table); static const char *const more[] = {"steps", "parameters", "formats"}; for (int k = 0; k < (xl ? 3 : 2); k++) { const int64_t v = ov_get(&q->d, q->x, more[k]); if (v >= 0) { vu_f(&w, ",\"%s\":", more[k]); wj_dump(&q->d, (uint64_t)v, 0, &w); } }
        if (xl) { wu_q(&w, "to", to); wu_b(&w, "replace", over); wu_b(&w, "cut", 1); vu_s(&w, "}"); vdb_limits(o.d, WAP_MEM, q->stop); if (!(rc = vcol_blocks_at(o.d, 0, (const char *)w.p, w.n, &r, WU_ERR(q))) && (x = wj_parse(&d, r.p, r.n)) >= 0) rows = (uint64_t)vj_int(&d, x, "rows", 0); }
        else if (!(rc = wu_engine(q, &o, &w, &d, "sql", &x))) {
            char *sql = vj_dup(&d, x); WuFrom f; VuStage g; if (!(rc = wu_from_sql(q, &o, sql ? sql : "", &f)) && !(rc = vu_stage_open(to, &g, WU_ERR(q)))) {
                rows = f.rows; rc = !strcmp(kind, "parquet") ? wu_parquet(q, &o, &f, g.tmp) : wap_write(g.tmp, kind, f.name, f.s, f.from, f.name, NULL, 0, wu_yes(q, "escape"), WU_ERR(q)); if (!rc) rc = wu_left(q); if (rc) vu_stage_abort(&g); else rc = vu_stage_commit(&g, over ? VU_REPLACE : VU_CREATE, NULL, WU_ERR(q));
            }
            wu_from_end(&f); free(sql);
        }
        char *lock = vu_join(to, ".lock"); v9_unlink(lock); free(lock); wu_data_end(&o);
    }
    if (!rc) { vu_s(out, "{"); wu_n(out, "rows", rows); vu_s(out, "}"); }
    wj_free(&d); free(w.p); free(r.p); free(table); free(to); free(kind); return rc;
}

/* ---- a Vcol file in a cell. It is looked at as a copy in a folder of its own */
static int wu_cell_in(const WuAsk *q, const WuData *o, const char *table, InList *l) {      /* the cell as a value for a change. in_free */
    char *col = wu_text(q, "column"); const int64_t row = wu_int(q, "row", -1); memset(l, 0, sizeof *l); *q->err = 0; W5Many *s = vdb_table(o->d, table, WU_ERR(q)); const int64_t c = s && col ? w5set_find_name(s, (const uint8_t *)col, (uint32_t)strlen(col)) : -1; const uint32_t k = (uint32_t)c;
    const int rc = !s ? *q->err ? vu_classify(0, q->err) : vu_fail(WU_ERR(q), VU_E_NOTFOUND, "there are no rows") : c < 0 || row < 0 || (uint64_t)row >= w5set_rows(s) ? vu_fail(WU_ERR(q), VU_E_NOTFOUND, "there is no such cell") : vvd_input(s, &k, 1, NULL, (uint64_t)row, 1, l, WU_ERR(q));
    if (s) w5set_close(s);
    free(col); return rc;
}
static int wu_is_list(const W5In *x) { return x->kind == W5I_ARRAY && x->arr.ek == 'u' && x->arr.ew == 1; }      /* bytes made with SQL are a list of small numbers */
static int wu_cell_at(const WuAsk *q, const WuData *o, const char *table, char **dir, char **file, uint64_t *bytes) {
    InList l; int rc = wu_cell_in(q, o, table, &l); if (rc) { in_free(&l); return rc; }
    const W5In *x = &l.c[0]; const uint8_t *p = NULL; uint64_t n = 0; WJBuf t = {NULL, 0, 0};
    if (x->valid && !x->valid[0]) rc = vu_fail(WU_ERR(q), VU_E_NOTFOUND, "this cell is empty");
    else if (wu_is_list(x)) { const uint32_t *w = x->arr.shapes ? x->arr.shapes : x->arr.shape; n = 1; for (uint32_t k = 0; k < x->arr.ndim; k++) n *= w[k]; p = (const uint8_t *)x->arr.data; }
    else if (x->kind == W5I_BYTES && x->nw) { p = (const uint8_t *)x->values; n = (uint64_t)x->nw; } else if ((x->kind == W5I_BYTES || x->kind == W5I_FILES || x->kind == W5I_TEXT || x->kind == W5I_DOCS) && x->ends) { p = x->bytes; n = x->ends[0]; }
    else if (!vu_cell_json(x, 0, &t)) { p = t.p; n = t.n; } else rc = vu_fail(WU_ERR(q), VU_E_UNSUPPORTED, "this cell holds no file");
    *bytes = n; if (!rc && !(*dir = wap_aside(o->path, WU_ERR(q)))) rc = VU_E_IO;
    if (!rc) { *file = vu_path(*dir, "table.vcol"); rc = vu_put_file(*file, n ? p : (const uint8_t *)"", n, VU_CREATE, 0, WU_ERR(q)); }
    free(t.p); in_free(&l); return rc;
}
static int wu_cell_put(const WuAsk *q, WuData *o, const char *table) {
    char *from = NULL; uint8_t *p = NULL; uint64_t n = 0, row = (uint64_t)wu_int(q, "row", -1); int rc = wu_other(q, RG_SELECT, WU_THERE, &from); InList l; memset(&l, 0, sizeof l); if (!rc) rc = vu_get_file(from, 1ull << 31, &p, &n, WU_ERR(q));
    if (!rc && !(rc = wu_cell_in(q, o, table, &l))) {
        W5In in = l.c[0]; const uint32_t shape = (uint32_t)n; in.valid = NULL; if (in.kind == W5I_FILES && in.arr.code == W5T_VCOL && vu_is_vcol(from) != 1) rc = vu_fail(WU_ERR(q), VU_E_ARG, "that is no Vcol file");
        if (wu_is_list(&in)) { in.arr.data = p; in.arr.ndim = 1; in.arr.shape = &shape; in.arr.shapes = NULL; } else if (in.kind == W5I_FILES || (in.kind == W5I_BYTES && !in.nw)) { in.bytes = p; in.ends = &n; } else if (!rc) rc = vu_fail(WU_ERR(q), VU_E_UNSUPPORTED, "this column holds no files");
        W5Op op; memset(&op, 0, sizeof op); op.op = W5OP_UPDATE; op.rows = &row; op.nrows = 1; op.in = &in; op.ncols = 1;
        if (!rc && !o->plain) rc = vdb_change(o->d, table, &op, 1, WU_ERR(q)); else if (!rc) { W5Write w; w5_write_defaults(&w); char *at = wu_plain_at(o, o->path, table); if (w5_apply(at, &op, 1, &w, WU_ERR(q))) rc = vpt_w5(q->err, VU_E_DATA); free(at); }
    }
    in_free(&l); free(p); free(from); return rc;
}
static int wu_cell_do(const WuAsk *q, WJBuf *out) {
    WuData o, in; char *table = NULL, *dir = NULL, *file = NULL, *to = NULL, *inner = wu_text(q, "inner"); uint64_t bytes = 0; const int put = wu_is(q, "cell_put"); int closed, rc = wu_open(q, put, &o, &table); if (rc) { free(table); free(inner); return rc; }
    if (put) { if (!(rc = wu_cell_put(q, &o, table))) vu_s(out, "{\"done\":1}"); goto out; }
    if ((rc = wu_cell_at(q, &o, table, &dir, &file, &bytes))) goto out;
    if (wu_is(q, "cell_out")) { if (!(rc = wu_target(q, &to))) rc = vu_copy_as(file, to, wu_yes(q, "replace") ? VU_REPLACE : VU_CREATE, 0, WU_ERR(q)); if (!rc) { vu_s(out, "{"); wu_n(out, "bytes", bytes); vu_s(out, "}"); char *lock = vu_join(to, ".lock"); v9_unlink(lock); free(lock); } goto out; }
    const int kind = wu_kind(file, &closed);
    if (wu_is(q, "cell")) {
        static const char *const word[] = {"", "dataset", "database", "versions", "files", "archive", "package", "files"}; vu_s(out, "{"); wu_q(out, "kind", closed ? "encrypted file" : word[kind]); wu_n(out, "bytes", bytes); wu_n(out, "level", 2); vu_s(out, ",\"tables\":");
        if (kind != WU_DATASET && kind != WU_DATABASE) { vu_s(out, "[]}"); goto out; }
        WJBuf f = {NULL, 0, 0}; WJDoc d; wj_init(&d); int64_t l; if (!(rc = wu_data_at(q, file, 0, &in))) { rc = wu_facts(q, &in, &f); wu_data_end(&in); } if (!rc && (l = wj_parse(&d, f.p, f.n)) >= 0 && (l = ov_get(&d, l, "tables")) >= 0) wj_dump(&d, (uint64_t)l, 0, out); else if (!rc) vu_s(out, "[]"); vu_s(out, "}"); wj_free(&d); free(f.p);
    } else if (!(rc = wu_data_at(q, file, 0, &in))) {
        WJBuf w = {NULL, 0, 0}; WJDoc d; int64_t l = -1; const int64_t at = wu_int(q, "start", 0), n = wu_int(q, "count", 200); if (!(rc = wu_table_in(q, &in, NULL, inner ? inner : ""))) { vu_s(&w, "{\"do\":\"run\""); wu_q(&w, "table", inner); wu_n(&w, "start", at > 0 ? (uint64_t)at : 0); wu_n(&w, "count", n > 0 && n <= 10000 ? (uint64_t)n : 200); if (!(rc = wu_engine(q, &in, &w, &d, "rows", &l))) { vu_s(out, "{\"rows\":"); wj_dump(&d, (uint64_t)l, 0, out); vu_s(out, "}"); } wj_free(&d); }
        free(w.p); wu_data_end(&in);
    }
out:
    if (dir) { wap_sweep(dir, 1); free(dir); }
    wu_data_end(&o); free(file); free(to); free(table); free(inner); return rc;
}
static int wu_flows(WuAsk *q, WJBuf *out) {
    if (wu_is(q, "source")) return wu_source(q, out);
    if (wu_is(q, "source_rows")) return wu_source_rows(q, out);
    if (wu_is(q, "import")) return wu_import(q, out);
    if (wu_is(q, "table_new")) return wu_table_new(q, out);
    if (wu_is(q, "copy")) return wu_copy(q, out);
    if (wu_is(q, "out")) return wu_out(q, out);
    if (wu_in(" cell cell_rows cell_out cell_put ", q->what)) return wu_cell_do(q, out);
    return wu_unknown(q);
}
