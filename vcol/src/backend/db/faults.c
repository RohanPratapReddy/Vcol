/* Which rows a refused command was refused for: beside the message, which names the first one, a list for programs that show it.
 * Part of db.c. Nothing is gathered while no command runs, and nothing is looked at before a row is refused. */
#define VF_MOST 20u                                                  /* rows that are listed; the others are counted */
#define VF_TEXT 200u                                                 /* bytes of one value */

typedef struct { char *db, *table; WJBuf head, vals; } VFault;       /* vals: only for those who may read the table */
typedef struct VFaults { VFault v[VF_MOST]; uint32_t n; uint64_t total; int more; char said[161]; } VFaults;      /* said: how the message begins that they belong to. more: not every row was looked at */
static __thread VFaults *vt_faults;

static void vf_clear(VFaults *f) { for (uint32_t k = 0; k < f->n; k++) { free(f->v[k].db); free(f->v[k].table); free(f->v[k].head.p); free(f->v[k].vals.p); } memset(f, 0, sizeof *f); }
static void vf_new(const char *err) { if (vt_faults) { vf_clear(vt_faults); snprintf(vt_faults->said, sizeof vt_faults->said, "%s", err ? err : ""); } }
static void vf_quote(const uint8_t *p, uint64_t n, WJBuf *o) {
    WJBuf t = {0}; uint64_t m = n < VF_TEXT ? n : VF_TEXT;
    if (m < n) while (m && (p[m] & 0xC0) == 0x80) m--;
    if (!vk()->utf8(p, (size_t)m)) { vu_s(o, "null"); return; }
    wjb_put(&t, p, m); if (m < n) vu_s(&t, "\xE2\x80\xA6");
    wj_quote(t.p, t.n, 0, o); free(t.p);
}
/* ,"name":"value as text" */
static void vf_cell(const char *name, const W5In *c, uint64_t row, WJBuf *o) {
    WJBuf t = {0}; const uint8_t *p; uint64_t n;
    vu_s(o, o->n ? "," : ""); vu_q(o, name); vu_s(o, ":");
    if (vu_null(c, row) || c->kind == W5I_ARRAY || c->kind == W5I_CLIPS || c->kind == W5I_FILES || c->kind == W5I_BYTES || vu_cell_text(c, row, &t, &p, &n)) vu_s(o, "null");
    else vf_quote(p, n, o);
    free(t.p);
}
static void vf_names(const VNames *n, WJBuf *o) { vu_s(o, "["); for (uint32_t k = 0; k < n->n; k++) { if (k) vu_s(o, ","); vu_q(o, n->c[k]); } vu_s(o, "]"); }
/* given: which of the rows that the command brought, row: its place in the table; -1: not known. NULL: it is only counted */
static VFault *vf_add(const char *db, const char *table, const char *kind, const char *rule, const char *say, int64_t given, int64_t row, const VNames *cols) {
    VFaults *f = vt_faults;
    if (f->total++ >= VF_MOST) return NULL;
    VFault *v = &f->v[f->n++]; v->db = v9_strdup(db ? db : ""); v->table = v9_strdup(table);
    WJBuf *o = &v->head;
    vu_s(o, "{\"database\":"); vu_q(o, v->db); vu_s(o, ",\"table\":"); vu_q(o, table); vu_s(o, ",\"kind\":"); vu_q(o, kind); vu_s(o, ",\"rule\":"); vu_q(o, rule); vu_s(o, ",\"text\":"); vu_q(o, say);
    if (given >= 0) vu_f(o, ",\"given\":%lld", (long long)given);
    if (row >= 0) vu_f(o, ",\"row\":%lld", (long long)row);
    if (cols) { vu_s(o, ",\"columns\":"); vf_names(cols, o); }
    return v;
}
static int sq_out_test(const WJDoc *d, uint64_t x, int kind, WJBuf *o);      /* db/sql/sql.c */
/* what ve_row has just said about row q of these columns */
static void vf_row(const VEval *e, uint64_t q, const char *db, const char *table, const char *rule, const char *say, int64_t given, int64_t row) {
    static const char *const kind[] = {"check", "not_null", "values", "shape", "key"}; const VRules *r = e->r; VNames cols = {0};
    if (e->broke) vn_add(&cols, e->col); else vb_test_cols(&r->d, (uint64_t)r->chk[e->chk], vn_add, &cols);
    VFault *v = vf_add(db, table, kind[e->broke], rule, say, given, row, &cols);
    if (v) {
        if (!e->broke) { WJBuf t = {0}; if (!sq_out_test(&r->d, (uint64_t)r->chk[e->chk], VDB_POSTGRES, &t)) { vu_s(&v->head, ",\"test\":"); wj_quote(t.p, t.n, 0, &v->head); } free(t.p); }
        if (r->has_key) for (uint32_t k = 0; k < r->uniq[0].n; k++) vn_add(&cols, r->uniq[0].c[k]);      /* so that the row can be found again */
        for (uint32_t k = 0; k < cols.n; k++) { const int x = is_named(e->in, e->n, (const uint8_t *)cols.c[k], (uint32_t)strlen(cols.c[k])); if (x >= 0) vf_cell(cols.c[k], &e->in[x], q, &v->vals); }
    }
    vnames_free(&cols);
}
/* row q was refused, err says so: this one and the wrong ones behind it. given: which row of the command row 0 is, -1: it brought none. row: its place in the table, -1: it has none yet. ids: the places one by one */
static void vf_rows(VEval *e, uint64_t q, uint64_t rows, const char *db, const char *table, const uint64_t *ids, int64_t given, int64_t row, int rest, const char *err) {
    char rule[120], say[240];
    if (!vt_faults) return;
    vf_new(err); vt_faults->more = rest;
    for (; q < rows; q++) if (ve_row(e, q, 0, rule, sizeof rule, say, sizeof say)) vf_row(e, q, db, table, rule, say, given < 0 ? -1 : given + (int64_t)q, ids ? (int64_t)ids[q] : row < 0 ? -1 : row + (int64_t)q);
}
/* row of the columns in is there more than once */
static void vf_twice(const char *db, const char *table, int key, const VNames *cols, const W5In *const *in, uint64_t q, int64_t given, int64_t row) {
    VFault *v = vf_add(db, table, key ? "key" : "unique", key ? "key" : "unique", "the value is there more than once", given, row, cols);
    for (uint32_t k = 0; v && k < cols->n; k++) vf_cell(cols->c[k], in[k], q, &v->vals);
}
/* a key as vk_of writes it, as values again. as: what the columns were */
static void vf_key(const VNames *cols, const VPAs *as, const uint8_t *p, uint64_t n, WJBuf *o) {
    for (uint32_t k = 0; k < cols->n && n >= 8; k++) {
        uint64_t l; int64_t v = 0; uint32_t c = 0; W5In x; memset(&x, 0, sizeof x); memcpy(&l, p, 8); p += 8; n -= 8; if (l > n) return;
        const uint8_t *b = p; const int kind = as ? as[k].kind : -1; p += l; n -= l; x.kind = kind; x.rows = 1; x.values = &v; x.valid = NULL;
        if (kind == W5I_NUMBERS && l == 9) { memcpy(&v, b + 1, 8); x.nk = b[0] == 'f' ? 'f' : b[0] == 'm' ? 'i' : 'u'; x.nw = 8; }
        else if (kind == W5I_DATETIME && l == 9) { memcpy(&v, b + 1, 8); x.unit = as[k].unit; }
        else if (kind == W5I_DECIMAL && l == 10) { memcpy(&v, b + 2, 8); x.places = b[1]; }
        else if (kind == W5I_CHAR && l == 5) { memcpy(&c, b + 1, 4); x.codes = &c; }
        else if (kind == W5I_TEXT || kind == W5I_URL || kind == W5I_EMAIL || kind == W5I_PHONE || kind == W5I_LABELS || kind == W5I_ENUM) { vu_s(o, o->n ? "," : ""); vu_q(o, cols->c[k]); vu_s(o, ":"); vf_quote(b, l, o); continue; }
        else continue;
        vf_cell(cols->c[k], &x, 0, o);
    }
}
