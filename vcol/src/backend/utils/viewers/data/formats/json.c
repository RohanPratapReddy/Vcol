/* json.c: JSON lines, and a JSON file that is a list of objects. Part of vcol.c, through ../data.c. A row is one object. What was not changed keeps its bytes, also blanks, the order of the names and numbers like 1.50 */

static int dtj_blank(uint8_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
static uint64_t dtj_skip(const uint8_t *p, uint64_t n, uint64_t i) {  /* behind the value that begins at i. wj_parse has checked it, or does afterwards */
    uint64_t deep = 0; if (i >= n) return i;
    if (p[i] != '"' && p[i] != '{' && p[i] != '[') { while (i < n && !dtj_blank(p[i]) && p[i] != ',' && p[i] != '}' && p[i] != ']') i++; return i; }
    for (; i < n; i++) {
        if (p[i] == '"') { for (i++; i < n && p[i] != '"'; i++) if (p[i] == '\\') i++; if (i >= n) return n; }
        else if (p[i] == '{' || p[i] == '[') deep++; else if (p[i] == '}' || p[i] == ']') deep--;
        if (!deep) return i + 1;
    }
    return n;
}
typedef struct { uint64_t key, colon, val, end; uint64_t kn, vn; int64_t col; } DtjPart;      /* key: where the name begins; colon: behind it; kn, vn: nodes */
/* the members of the object at [b, e), which r->d holds as node x */
static DtjPart *dtj_parts(const uint8_t *p, uint64_t b, uint64_t e, const WJDoc *d, uint64_t x, uint32_t *n) {
    const uint32_t m = d->node[x].n / 2; DtjPart *a = (DtjPart *)edit_xmalloc((m + 1ull) * sizeof *a); uint64_t i = b + 1, node = x + 1;
    for (uint32_t k = 0; k < m; k++) {
        while (i < e && (dtj_blank(p[i]) || p[i] == ',')) i++;
        a[k].key = i; i = a[k].colon = dtj_skip(p, e, i); while (i < e && (dtj_blank(p[i]) || p[i] == ':')) i++;
        a[k].val = i; i = a[k].end = dtj_skip(p, e, i); a[k].kn = node; a[k].vn = node + 1; a[k].col = -1; node = wj_next(d, node + 1);
    }
    *n = m; return a;
}
static int dtj_next(VcolData *v, DtaRead *r, char *err, size_t errlen) {
    const uint8_t *p = v->map.p; const uint64_t n = v->map.n, first = r->at; int64_t *slot = NULL; uint32_t nslot = 0; int rc = VU_OK;
    while (!rc && r->n_rows < DTA_ROWS && r->at - first < DTA_BYTES) {
        const uint64_t from = r->at, no = r->first + r->n_rows + 1; uint64_t i = from; int comma = 0; while (i < n && (dtj_blank(p[i]) || (v->list && p[i] == ',' && !comma++))) i++;
        if (i >= n || (v->list && p[i] == ']')) {
            r->end = 1; if (v->list && (i >= n || comma)) rc = vu_fail(err, errlen, VU_E_DATA, i >= n ? "the list is not closed: the file is cut off" : "behind the last comma of the list there is nothing");
            if (!rc && v->list) { for (i++; i < n && dtj_blank(p[i]); i++) {} if (i < n) rc = vu_fail(err, errlen, VU_E_DATA, "behind the list there is something else"); }
            break;
        }
        if (v->list && no > 1 && !comma) { rc = vu_fail(err, errlen, VU_E_DATA, "a comma is missing before entry %llu", VU_U(no)); break; }
        const uint64_t b = i, e = dtj_skip(p, n, i); wj_clear(&r->d); const int64_t x = p[b] == '{' ? wj_parse(&r->d, p + b, e - b) : -1;
        if (x < 0) { rc = vu_fail(err, errlen, VU_E_DATA, "entry %llu %s%s. As a text the file can be opened", VU_U(no), p[b] == '{' ? "is no JSON: " : "is no object, so this is no table", p[b] == '{' ? r->d.err : ""); break; }
        uint32_t m; DtjPart *a = dtj_parts(p, b, e, &r->d, (uint64_t)x, &m);
        for (uint32_t k = 0; k < m && !rc; k++) {
            const WJNode *w = &r->d.node[a[k].kn]; const uint8_t *t = r->d.text + w->v.s.a; int64_t c = w5map_get(&v->names, t, w->v.s.b);
            if (c < 0 && r->grow) {
                if (v->ncol == DTA_COLS) { rc = vu_fail(err, errlen, VU_E_LIMIT, "the objects have more than %u different names", DTA_COLS); break; }
                if (!w->v.s.b || memchr(t, 0, (size_t)w->v.s.b) || w->v.s.b > 60000 || !wj_utf8(t, w->v.s.b)) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "entry %llu: a name that is empty, very long or no text cannot be a column", VU_U(no)); break; }
                int added = 0; c = (int64_t)w5map_put(&v->names, t, w->v.s.b, &added); v->name = (char **)edit_xrealloc(v->name, (v->ncol + 1ull) * sizeof *v->name); v->name[v->ncol++] = vu_dup(t, (size_t)w->v.s.b);
                dta_wide(r, v->ncol); while (r->c[c].n < r->n_rows) dta_put(&r->c[c], 'm', NULL, 0, 0, 0);
            }
            if (c < 0) { rc = vu_fail(err, errlen, VU_E_CORRUPT, "entry %llu has a name that was not there before", VU_U(no)); break; }
            if (nslot < r->n) { slot = (int64_t *)edit_xrealloc(slot, r->n * sizeof *slot); for (; nslot < r->n; nslot++) slot[nslot] = -1; }
            slot[c] = k;                                              /* the same name twice: the last one counts, as everywhere */
        }
        if (nslot < r->n) { slot = (int64_t *)edit_xrealloc(slot, r->n * sizeof *slot); for (; nslot < r->n; nslot++) slot[nslot] = -1; }
        for (uint32_t c = 0; c < r->n && !rc; c++) {
            if (slot[c] < 0) { dta_put(&r->c[c], 'm', NULL, 0, e - 1, 0); continue; }
            const DtjPart *q = &a[slot[c]]; const WJNode *w = &r->d.node[q->vn]; slot[c] = -1;
            const int k = w->t == WJ_NULL ? 0 : w->t == WJ_STR ? 's' : w->t == WJ_TRUE || w->t == WJ_FALSE ? 'b' : w->t == WJ_INT || w->t == WJ_BIG || w->t == WJ_FLOAT ? 'n' : 'j';
            if (k == 's') dta_put(&r->c[c], k, r->d.text + w->v.s.a, w->v.s.b, q->val, q->end - q->val); else dta_put(&r->c[c], k, p + q->val, k ? q->end - q->val : 0, q->val, q->end - q->val);
        }
        free(a); if (!rc) { dta_row(r, from, b, e, e); r->at = e; }
    }
    free(slot); return rc;
}
static int dtj_open(VcolData *v, int grow, char *err, size_t errlen) {
    const uint8_t *p = v->map.p; const uint64_t n = v->map.n; uint64_t i = n >= 3 && !memcmp(p, "\xEF\xBB\xBF", 3) ? 3 : 0; const uint64_t mark = i; DtaRead r; int rc; uint64_t rows = 0;
    while (i < n && dtj_blank(p[i])) i++;
    if (i >= n) return vu_fail(err, errlen, VU_E_DATA, "%s: there is nothing in it", v->path);
    v->list = p[i] == '['; v->start = v->list ? i + 1 : mark; v->lead = v->gap = (DtaSpan){v->start, 0}; v->tail = v->start; strcpy(v->eol, memchr(p, '\r', (size_t)(n < 65536 ? n : 65536)) ? "\r\n" : "\n");
    dta_begin(v, &r); r.grow = grow;
    while ((rc = dta_next(v, &r, err, errlen)) > 0) {
        for (uint64_t k = 0; k < r.n_rows && rows + k < 2; k++) *(rows + k ? &v->gap : &v->lead) = (DtaSpan){r.from[k], r.begin[k] - r.from[k]};
        rows += r.n_rows; v->tail = r.to[r.n_rows - 1];
    }
    dta_end(&r); if (!rc && !v->ncol) rc = vu_fail(err, errlen, VU_E_DATA, "%s: there is no object with a name in it, so this is no table", v->path);
    return rc;
}

/* ================================================================ saving */

static void dtj_value(WJBuf *o, int kind, const WJBuf *t) { if (!kind) vu_s(o, "null"); else if (kind == 's' || kind == 'd') (void)wj_quote(t->n ? t->p : (const uint8_t *)"", t->n, 0, o); else wjb_put(o, t->p, t->n); }
static void dtj_name(WJBuf *o, const char *name) { (void)wj_quote((const uint8_t *)name, strlen(name), 0, o); }
typedef struct { DtaOut o; uint64_t rows; int64_t *form; int other; } DtjSave;      /* form[c]: where column c of the file is in the table, -1: gone. other: names or columns changed */
static int dtj_emit(DtaMerge *m, int what, void *who, char *err, size_t errlen) {
    DtjSave *s = (DtjSave *)who; const VcolData *v = m->v; const DtaForm *f = m->f; WJBuf *o = &s->o.b; const uint8_t *p = v->map.p; const uint64_t r = m->r; if (what == 'd') return VU_OK;
    if (!s->rows++) wjb_put(o, p + v->lead.at, v->lead.n); else if (what == 'k' && m->rd.first + r) wjb_put(o, p + m->rd.from[r], m->rd.begin[r] - m->rd.from[r]); else if (v->gap.n) wjb_put(o, p + v->gap.at, v->gap.n); else { if (v->list) vu_s(o, ","); vu_s(o, v->eol); }
    if (what == 'n') {
        int any = 0; vu_s(o, "{"); for (uint32_t k = 0; k < f->n; k++) { const int kind = dta_cell(&m->val[k], m->q, f->c[k].is, &m->b); if (!kind) continue; if (any++) vu_s(o, ", "); dtj_name(o, f->c[k].name); vu_s(o, ": "); dtj_value(o, kind, &m->b); }
        vu_s(o, "}"); return dta_flush(&s->o, 1u << 20, err, errlen);
    }
    const uint64_t b = m->rd.begin[r], e = m->rd.stop[r]; if (m->all && !s->other) { wjb_put(o, p + b, e - b); return dta_flush(&s->o, 1u << 20, err, errlen); }
    WJDoc d; wj_init(&d); const int64_t x = wj_parse(&d, p + b, e - b); if (x < 0) { wj_free(&d); return vu_fail(err, errlen, VU_E_CORRUPT, "the copy of the file was changed"); }
    uint32_t n, wrote = 0; DtjPart *a = dtj_parts(p, b, e, &d, (uint64_t)x, &n); uint8_t *has = (uint8_t *)edit_xcalloc(f->n + 1ull); vu_s(o, "{");
    for (uint32_t k = 0; k < n; k++) {
        const WJNode *w = &d.node[a[k].kn]; const int64_t c = w5map_get(&v->names, d.text + w->v.s.a, w->v.s.b), j = c < 0 ? -1 : s->form[c]; if (j < 0) continue;
        const DtaCol *q = &f->c[j]; const DtaCells *z = &m->rd.c[c]; const uint64_t since = wrote ? k ? a[k - 1].end : b + 1 : b + 1, until = wrote ? a[k].key : a[0].key; wjb_put(o, p + since, until - since); wrote++; has[j] = 1;
        if (strcmp(q->name, v->name[c])) dtj_name(o, q->name); else wjb_put(o, p + a[k].key, a[k].colon - a[k].key);
        wjb_put(o, p + a[k].colon, a[k].val - a[k].colon);
        if (m->same[j] || z->at[r] != a[k].val) wjb_put(o, p + a[k].val, a[k].end - a[k].val); else { const int kind = dta_cell(&m->val[j], m->q, q->is, &m->b); dtj_value(o, kind, &m->b); }      /* of a name that is there twice only the last one is the cell */
    }
    for (uint32_t j = 0; j < f->n; j++) if (!has[j] && !m->same[j]) {
        const int kind = dta_cell(&m->val[j], m->q, f->c[j].is, &m->b);
        if (wrote) { if (n > 1) wjb_put(o, p + a[0].end, a[1].key - a[0].end); else vu_s(o, ", "); } else if (n) wjb_put(o, p + b + 1, a[0].key - b - 1);
        dtj_name(o, f->c[j].name); if (n) wjb_put(o, p + a[0].colon, a[0].val - a[0].colon); else vu_s(o, ": ");
        dtj_value(o, kind, &m->b); wrote++;
    }
    if (n) wjb_put(o, p + a[n - 1].end, e - a[n - 1].end); else vu_s(o, "}");
    free(a); free(has); wj_free(&d); return dta_flush(&s->o, 1u << 20, err, errlen);
}
