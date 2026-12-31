/* tool.c: what a tool needs that edits programs: words with their kinds, all mistakes, the parts of the head and changing one of them in the text, what changed since the approval, where a name is
 * used, many programs as one change, and test runs that leave nothing behind. db.c includes this file behind rights.c. step.c: going through a run from outside. */

/* functions that the parser knows by itself */
static int qp_built(const char *w) { static const char *const k[] = {"cast", "try_cast", "extract", "position", "trim", "interval", "exists", "if", "iif", "grouping", "nextval", "currval", "overlay", "substring"}; for (size_t z = 0; z < sizeof k / sizeof *k; z++) if (!strcasecmp(w, k[z])) return 1; return qp_win(w) > 0 || qp_table_fn(w) > 0; }
/* ---- the commands of a text */
typedef struct { uint64_t from, end; int what, open; char kind[40]; PgMore more; PgProg *prog; } TlCmd;      /* what: PGC_. prog: of CREATE FUNCTION | PROCEDURE | TRIGGER, when it is right. open: its end was not found, so there may be more commands in it */
typedef struct { TlCmd *c; uint32_t n; } TlCmds;
#define TL_CMDS 100000u
static void tl_cmds_free(TlCmds *a) { for (uint32_t k = 0; k < a->n; k++) { pg_more_free(&a->c[k].more); pg_free(a->c[k].prog); } free(a->c); memset(a, 0, sizeof *a); }
static void tl_open(Sq *q, CvIn *in, const char *t, uint64_t n, char *e, size_t en) { memset(q, 0, sizeof *q); cv_mem(in, t, n); q->in = in; q->kind = SQ_VCOL; q->max = n + 1; q->err = e; q->errlen = en; e[0] = 0; }
static void tl_shut(Sq *q, CvIn *in) { free(q->s.p); cv_close(in); }
/* after a program that has no right end: where the next one begins */
static uint64_t tl_resync(const char *t, uint64_t at, uint64_t n) {
    char e[300]; CvIn in; Sq q; uint64_t end = n; int semi = 0; tl_open(&q, &in, t + at, n - at, e, sizeof e);
    for (;;) { const int w = sq_next(&q); if (w == SQ_END) break; if (semi && sq_is(&q, "create")) { end = at + q.from; break; } semi = w == SQ_SIGN && q.s.p[0] == ';'; }
    tl_shut(&q, &in);
    return end;
}
static uint64_t cq_end(const char *t, uint64_t n, int *open);          /* utils/blocks/calc.c */
/* looks: with words and mistakes; else only the places. Nothing runs */
static int tl_split(const char *text, uint64_t n, int looks, TlCmds *a, char *err, size_t errlen) {
    uint64_t at = 0; memset(a, 0, sizeof *a);
    for (;;) {
        char e[600]; CvIn in; Sq q; tl_open(&q, &in, text + at, n - at, e, sizeof e);
        do sq_next(&q); while (sq_is(&q, ";"));
        if (q.t == SQ_END && !q.bad) { tl_shut(&q, &in); return VU_OK; }
        if (a->n >= TL_CMDS) { tl_shut(&q, &in); tl_cmds_free(a); return vu_fail(err, errlen, VU_E_LIMIT, "a text can have %u commands", TL_CMDS); }
        if (!(a->n & (a->n - 1))) a->c = (TlCmd *)conv_xrealloc(a->c, (size_t)(a->n ? 2 * a->n : 1) * sizeof *a->c);
        TlCmd *c = &a->c[a->n++]; memset(c, 0, sizeof *c); c->from = at + q.from; c->what = q.bad ? PGC_NONE : pg_about(text + c->from, n - c->from);
        if (q.t == SQ_WORD) { const int two = sq_is(&q, "create") || sq_is(&q, "drop") || sq_is(&q, "alter") || sq_is(&q, "show") || sq_is(&q, "set"); size_t w = 0; for (int z = 0; z < 2; z++) { for (uint64_t k = 0; k < q.s.n && w + 2 < sizeof c->kind; k++) c->kind[w++] = (char)tolower(q.s.p[k]); if (z || !two) break; do sq_next(&q); while (sq_is(&q, "or") || sq_is(&q, "replace")); if (q.t != SQ_WORD) break; c->kind[w++] = ' '; } while (w && c->kind[w - 1] == ' ') w--; c->kind[w] = 0; }
        if (c->what == PGC_MAKE) {
            int re; uint64_t used = 0, wrong = 0; const int rc = pg_make_go(text + c->from, n - c->from, &c->prog, &re, &used, &wrong, e, sizeof e, &c->more);
            c->open = rc && !used; c->end = c->open ? tl_resync(text, c->from + wrong, n) : c->from + used; snprintf(c->kind, sizeof c->kind, "create %s", c->prog ? qv_kind[c->prog->kind] : "program");
            if (!looks) { pg_more_free(&c->more); }
        } else if (c->what == PGC_CALC) {                             /* read as Excel does: "text", [column] */
            c->end = c->from + cq_end(text + c->from, n - c->from, &c->open); if (c->open) pg_wrong(&c->more, c->from, "a quote or a bracket has no end");
        } else {
            uint64_t end = c->from, js = c->what == PGC_DOC && text[c->from] == '{' ? rt_json(text + c->from, n - c->from) : 0; tl_shut(&q, &in);
            if (js) { c->end = c->from + js; tl_open(&q, &in, "", 0, e, sizeof e); snprintf(c->kind, sizeof c->kind, "document"); tl_shut(&q, &in); at = c->end; continue; } tl_open(&q, &in, text + c->from, n - c->from, e, sizeof e);
            for (;;) { const int w = sq_next(&q); if (w == SQ_END || (w == SQ_SIGN && q.s.p[0] == ';')) break; end = c->from + in.at; }
            c->open = q.bad; c->end = q.bad ? n : end;
            if (q.bad) pg_wrong(&c->more, q.from, e);
            else if (looks && !c->what) {
                PgIn g; XMem m = {0}; memset(&g, 0, sizeof g); m.max = 64ull << 20; g.p.mem = &m; g.p.mark = &c->more.mark; g.p.q.err = e; g.p.q.errlen = sizeof e; e[0] = 0;
                char *s = vu_dup(text + c->from, c->end - c->from); if (pg_syntax(&g, s, 0)) pg_wrong(&c->more, g.p.q.from, e);
                free(s); xm_free(&m);
            }
        }
        tl_shut(&q, &in); if (c->end <= c->from) c->end = n;
        at = c->end;
    }
}

/* ---- words */
static const char *const tl_kind[] = {"keyword", "name", "alias", "database", "table", "with", "column", "function", "procedure", "trigger", "type", "variable", "text", "number", "comment"};
enum { TK_TEXT = QK_VAR + 1, TK_NUMBER, TK_COMMENT };
typedef struct { uint64_t from, upto; int kind, sign; char *s; uint32_t line, col, len; } TlWord;      /* sign: '.' or '(' and so on; those are not given out */
typedef struct { TlWord *w; uint32_t n; } TlWords;
typedef struct { const char *t; uint64_t at; uint32_t line, col; } TlPlace;
static void tl_goto(TlPlace *p, uint64_t at) { for (; p->at < at; p->at++) if (p->t[p->at] == '\n') { p->line++; p->col = 1; } else if (((uint8_t)p->t[p->at] & 0xC0) != 0x80) p->col++; }
static uint32_t tl_chars(const char *t, uint64_t a, uint64_t b) { uint32_t n = 0; for (; a < b; a++) n += ((uint8_t)t[a] & 0xC0) != 0x80; return n; }
static void tl_words_free(TlWords *a) { for (uint32_t k = 0; k < a->n; k++) free(a->w[k].s); free(a->w); memset(a, 0, sizeof *a); }
static TlWord *tl_word(TlWords *a, TlPlace *p, uint64_t from, uint64_t upto, int kind) {
    if (!(a->n & (a->n - 1))) a->w = (TlWord *)conv_xrealloc(a->w, (size_t)(a->n ? 2 * a->n : 1) * sizeof *a->w);
    TlWord *w = &a->w[a->n++]; memset(w, 0, sizeof *w); tl_goto(p, from); w->from = from; w->upto = upto; w->kind = kind; w->line = p->line; w->col = p->col; w->len = tl_chars(p->t, from, upto);
    return w;
}
/* the comments between two words. f NULL: only the first one's length is of interest */
static uint64_t tl_comment(const char *t, uint64_t *at, uint64_t end) {      /* 0: no more; else where it ends, *at where it begins */
    uint64_t k = *at;
    for (; k + 1 < end; k++) {
        if (t[k] == '-' && t[k + 1] == '-') { *at = k; while (k < end && t[k] != '\n') k++; return k; }
        if (t[k] == '/' && t[k + 1] == '*') { int deep = 0; *at = k; while (k < end) { if (k + 1 < end && t[k] == '/' && t[k + 1] == '*') { deep++; k += 2; } else if (k + 1 < end && t[k] == '*' && t[k + 1] == '/') { k += 2; if (!--deep) break; } else k++; } return k; }
    }
    return 0;
}
static void tl_gap(TlWords *a, TlPlace *p, uint64_t from, uint64_t upto) { uint64_t e; while ((e = tl_comment(p->t, &from, upto))) { tl_word(a, p, from, e, TK_COMMENT); from = e; } }
static int tl_by_place(const void *x, const void *y) { const QMarked *a = (const QMarked *)x, *b = (const QMarked *)y; return a->from != b->from ? (a->from < b->from ? -1 : 1) : a->no < b->no ? -1 : a->no > b->no; }
static int tl_is(const TlWord *w, const char *s) { return w->kind == QK_NONE && !w->sign && w->s && !strcasecmp(w->s, s); }
static void tl_words(const char *text, uint64_t from, const TlCmd *c, TlPlace *p, TlWords *a) {      /* from: where the last command ended */
    const uint32_t first = a->n; const QMark *m = &c->more.mark; char e[300]; CvIn in; Sq q; uint64_t last = from; uint32_t z = 0; if (m->n) qsort(m->v, m->n, sizeof *m->v, tl_by_place);
    tl_open(&q, &in, text + from, c->end - from, e, sizeof e);
    for (;;) {
        const int t = sq_next(&q); if (t == SQ_END) break;
        const uint64_t x = from + q.from, y = from + in.at; tl_gap(a, p, last, x); last = y;
        TlWord *w = tl_word(a, p, x, y, t == SQ_STR || t == SQ_BYTES ? TK_TEXT : t == SQ_NUM ? TK_NUMBER : t == SQ_NAME ? QK_NAME : QK_NONE);
        if (t == SQ_SIGN) { w->sign = q.s.p[0]; continue; }
        if (t != SQ_WORD && t != SQ_NAME) continue;
        w->s = vu_dup((const char *)q.s.p, q.s.n);
        while (z < m->n && c->from + m->v[z].from < x) z++;
        while (z < m->n && c->from + m->v[z].from == x) w->kind = m->v[z++].kind;
    }
    tl_gap(a, p, last, c->end); tl_shut(&q, &in);
    for (uint32_t k = first; k < a->n; k++) {                         /* what the places around it say */
        TlWord *w = &a->w[k]; const TlWord *b = k > first ? w - 1 : NULL, *nx = k + 1 < a->n ? w + 1 : NULL; if (!w->s) continue;
        if (w->kind == QK_TABLE && nx && nx->sign == '(' && b && (tl_is(b, "from") || tl_is(b, "join") || (b->sign == ',' && k > first + 1))) w->kind = QK_FUNC;
        else if (w->kind == QK_TABLE && nx && nx->sign == '.') w->kind = QK_DB;
        else if (w->kind == QK_NONE && c->what == PGC_NONE && b && (tl_is(b, "table") || (tl_is(b, "exists") && k > first + 2 && tl_is(w - 3, "table"))) && !tl_is(w, "if")) w->kind = QK_TABLE;
        if (w->kind == QK_NAME || w->kind == QK_ALIAS || (w->kind == QK_COLUMN && !(b && b->sign == '.'))) for (const char *v = (const char *)c->more.vars.p, *end = v + c->more.vars.n; v && v < end; v += strlen(v) + 1) if (!strcasecmp(v, w->s)) { w->kind = QK_VAR; break; }
    }
    for (uint32_t k = first; k < a->n; k++) if (a->w[k].kind == QK_TABLE) for (uint32_t y = first; y < a->n; y++) if (a->w[y].kind == QK_WITH && !strcasecmp(a->w[y].s, a->w[k].s)) { a->w[k].kind = QK_WITH; break; }
}
static void tl_at(WJBuf *o, uint32_t line, uint32_t col, uint32_t len) { vu_f(o, "\"line\":%u,\"column\":%u,\"length\":%u", line, col, len); }
static void tl_mistake(WJBuf *o, const char *text, uint64_t n, uint64_t at, const char *message) {
    uint64_t end = at; uint32_t line, col; while (end < n && (isalnum((uint8_t)text[end]) || text[end] == '_' || (text[end] & 0x80))) end++;
    pg_place(text, at, &line, &col); tl_at(o, line, col, end > at ? tl_chars(text, at, end) : at < n); vu_s(o, ",\"message\":"); vu_q(o, message);
}

/* ---- the parts of the head */
static void tl_str(WJBuf *o, const char *s) { if (s) vu_q(o, s); else vu_s(o, "null"); }
static void tl_events(int ev, WJBuf *o) { static const char *const w[] = {"insert", "update", "delete"}; int some = 0; vu_s(o, "["); for (int k = 0; k < 3; k++) if (ev & (1 << k)) vu_f(o, "%s\"%s\"", some++ ? "," : "", w[k]); vu_s(o, "]"); }
static void tl_head(const PgProg *p, WJBuf *o) {
    static const char *const when[] = {"before", "after", "after commit"}, *const mode[] = {"in", "out", "inout"};
    if (p->kind == QV_TRIGGER) {
        vu_f(o, "{\"time\":\"%s\",\"events\":", when[p->when]); tl_events(p->events, o); vu_s(o, ",\"columns\":["); for (uint32_t k = 0; k < p->nof; k++) { if (k) vu_s(o, ","); vu_q(o, p->of[k]); }
        vu_s(o, "],\"table\":"); tl_str(o, p->tab); vu_f(o, ",\"each\":\"%s\",\"condition\":", p->each ? "row" : "statement"); tl_str(o, p->cond ? p->cond->text : NULL); vu_s(o, "}");
        return;
    }
    vu_s(o, "{\"parameters\":[");
    for (uint32_t k = 0; k < p->npar; k++) { const PgDef *d = &p->v[k]; char *t = vu_dup(p->text + d->a, d->b - d->a); if (k) vu_s(o, ","); vu_s(o, "{\"name\":"); vu_q(o, d->name); vu_f(o, ",\"mode\":\"%s\",\"type\":", mode[d->mode]); vu_q(o, t); vu_s(o, "}"); free(t); }
    vu_s(o, "]"); if (p->kind == QV_FUNCTION) { char *t = vu_dup(p->text + p->ret.a, p->ret.b - p->ret.a); vu_s(o, ",\"returns\":"); vu_q(o, t); free(t); } vu_s(o, "}");
}
/* the head of a program that is saved: its parts, or what is wrong with it */
static void tl_saved(QvObj *x, WJBuf *o) {
    char e[600] = ""; PgProg *p;
    if (x->kind == QV_SCRIPT) { TlCmds a; if (tl_split(x->text, x->ntext, 0, &a, e, sizeof e)) { vu_s(o, "null"); return; } vu_f(o, "{\"commands\":%u}", a.n); tl_cmds_free(&a); }
    else if (x->kind > QV_PROCEDURE) vu_s(o, "null");
    else if (pg_ready(x, &p, e, sizeof e)) { vu_s(o, "{\"error\":"); vu_q(o, e); vu_s(o, "}"); }
    else tl_head(p, o);
}

/* ---- looking at a text */
static VrTab *tl_table(VReg *r, uint32_t db, const char *dbname, const char *name) {
    char e[300]; VrDb *b = NULL; VrTab *t = NULL; int hits = 0;
    if (dbname) { if (vr_need(r, dbname, NULL, &b, NULL, e, sizeof e)) b = NULL; } else b = db == VR_NONE ? NULL : vr_find_db_no(r, db);
    if (!b || vr_db_in(r, b, e, sizeof e)) return NULL;
    for (uint32_t k = 0; k < b->nt; k++) { VrTab *x = &b->t[k]; if (vr_head(r, x, e, sizeof e)) continue; if (!strcmp(x->name, name)) return x; if (!strcasecmp(x->name, name)) { t = x; hits++; } }
    return hits == 1 ? t : NULL;
}
static int tl_temp(Vdb *d, const char *name) { char e[300]; VReg *r = d->temp && d->temp->use ? vd_look(d->temp, e, sizeof e) : NULL; const int is = r && tl_table(r, VR_NONE, d->temp->use, name); if (r) vr_free(r); return is; }
static int tl_create(const TlWord *w, uint32_t z) { while (z > 0 && (tl_is(&w[z - 1], "table") || tl_is(&w[z - 1], "exists") || tl_is(&w[z - 1], "not") || tl_is(&w[z - 1], "if") || tl_is(&w[z - 1], "temporary") || tl_is(&w[z - 1], "temp"))) z--; return z > 0 && tl_is(&w[z - 1], "create"); }      /* is it the table that CREATE TABLE makes? */
static int tl_made(const TlCmds *a, int kind, const char *name) { for (uint32_t k = 0; k < a->n; k++) if (a->c[k].prog && a->c[k].prog->kind == kind && !strcasecmp(a->c[k].prog->name, name)) return 1; return 0; }
/* {"ok","kind","name","head","errors":[{"line","column","length","message"}],"commands":[{"kind","name","goes": the file it changes, "vcol" | "qvcol","line","column","length"}],"words":[{"kind","line","column","length"}],"missing":[{"kind","name",..}]} */
int vdb_code_look(Vdb *d, const char *text, WJBuf *o, char *err, size_t errlen) {
    VU_ERR; if (!text || !o) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    const uint64_t n = strnlen(text, QV_MAX + 1); if (n > QV_MAX) return vu_fail(err, errlen, VU_E_LIMIT, "a text of programs can have 64 MiB");
    if (!wj_utf8((const uint8_t *)text, n)) return vu_fail(err, errlen, VU_E_ARG, "the text is not UTF-8");
    TlCmds a; TlWords w = {0}; int rc = tl_split(text, n, 1, &a, err, errlen); if (rc) return rc;
    uint32_t bad = 0, given = 0; for (uint32_t k = 0; k < a.n; k++) bad += a.c[k].more.nerr;
    const TlCmd *one = a.n == 1 && a.c[0].what == PGC_MAKE ? &a.c[0] : NULL;
    vu_f(o, "{\"ok\":%s,\"kind\":", bad ? "false" : "true"); tl_str(o, one ? (one->prog ? qv_kind[one->prog->kind] : NULL) : "script"); vu_s(o, ",\"name\":"); tl_str(o, one && one->prog ? one->prog->name : NULL);
    vu_s(o, ",\"head\":"); if (one && one->prog) tl_head(one->prog, o); else vu_s(o, "null");
    vu_s(o, ",\"errors\":["); for (uint32_t k = 0; k < a.n; k++) for (uint32_t z = 0; z < a.c[k].more.nerr && given < PG_ERRS; z++) { vu_s(o, given++ ? ",{" : "{"); tl_mistake(o, text, n, a.c[k].from + a.c[k].more.e[z].at, a.c[k].more.e[z].text); vu_s(o, "}"); }
    vu_s(o, "],\"commands\":["); { TlPlace p = {text, 0, 1, 1}; for (uint32_t k = 0; k < a.n; k++) { const TlCmd *c = &a.c[k]; tl_goto(&p, c->from); vu_s(o, k ? ",{\"kind\":" : "{\"kind\":"); vu_q(o, c->kind); vu_s(o, ",\"name\":"); tl_str(o, c->prog ? c->prog->name : NULL); vu_f(o, ",\"goes\":\"%s\",", rt_goes(c->what)); tl_at(o, p.line, p.col, tl_chars(text, c->from, c->end)); vu_s(o, "}"); } }
    { TlPlace p = {text, 0, 1, 1}; uint64_t at = 0; for (uint32_t k = 0; k < a.n; k++) { tl_words(text, at, &a.c[k], &p, &w); at = a.c[k].end; } tl_gap(&w, &p, at, n); }
    vu_s(o, "],\"words\":["); for (uint32_t k = 0, some = 0; k < w.n; k++) if (!w.w[k].sign) { vu_f(o, "%s{\"kind\":\"%s\",", some++ ? "," : "", tl_kind[w.w[k].kind]); tl_at(o, w.w[k].line, w.w[k].col, w.w[k].len); vu_s(o, "}"); }
    vu_s(o, "],\"missing\":[");
    if (d) {                                                          /* what is not in this file, and not made by the text itself */
        QvCache *c; VReg *r = NULL; uint32_t some = 0; const uint32_t db = pg_db(d); char e[300]; if (qv_look(d, &c, err, errlen) || !(r = vd_look(d, err, errlen))) rc = vu_classify(0, err);
        for (uint32_t k = 0; k < w.n && !rc; k++) {
            const TlWord *x = &w.w[k]; int known, no = 0; if (!x->s) continue;
            const char *in = k > 1 && x[-1].sign == '.' && x[-2].s ? x[-2].s : NULL;
            if (x->kind == QK_TABLE) { no = !tl_create(w.w, k) && !tl_table(r, db, in, x->s) && strcasecmp(in ? in : "", "information_schema") && !tl_temp(d, x->s); for (uint32_t z = 0; z < k && no; z++) if (w.w[z].kind == QK_TABLE && w.w[z].s && !strcasecmp(w.w[z].s, x->s) && tl_create(w.w, z)) no = 0; }
            else if (x->kind == QK_FUNC) no = !(x_fn(x->s, strlen(x->s), 0, &known) || known || qp_agg(x->s) >= 0 || qp_built(x->s) || tl_made(&a, QV_FUNCTION, x->s) || (c->have && qv_find(&c->f, QV_FUNCTION, db, x->s)));
            else if (x->kind == QK_PROC) no = !(tl_made(&a, QV_PROCEDURE, x->s) || (c->have && qv_find(&c->f, QV_PROCEDURE, db, x->s)));
            if (!no) continue;
            vu_f(o, "%s{\"kind\":\"%s\",\"name\":", some++ ? "," : "", tl_kind[x->kind]); vu_q(o, x->s); vu_s(o, ","); tl_at(o, x->line, x->col, x->len); vu_s(o, "}");
        }
        if (r) vr_free(r);
        (void)e; vt_code = 0;
    }
    vu_s(o, "]}"); tl_words_free(&w); tl_cmds_free(&a);
    return rc;
}

/* ---- one setting of the head, in the text */
static void tl_name(WJBuf *o, const char *s) {                       /* as it is written: bare when that is the same name */
    int plain = isalpha((uint8_t)*s) || *s == '_'; for (const char *z = s; *z; z++) plain &= (*z >= 'a' && *z <= 'z') || isdigit((uint8_t)*z) || *z == '_';
    Sq q; memset(&q, 0, sizeof q); CvIn in; cv_mem(&in, "", 0); q.in = &in; q.t = SQ_WORD; q.s.p = (uint8_t *)(uintptr_t)s; q.s.n = strlen(s); if (plain) plain = !qp_reserved(&q);
    cv_close(&in);
    if (plain) { vu_s(o, s); return; }
    vu_s(o, "\""); for (; *s; s++) { if (*s == '"') vu_s(o, "\""); wjb_put(o, s, 1); } vu_s(o, "\"");
}
static void tl_dotted(WJBuf *o, const char *s) { for (;;) { const char *e = strchr(s, '.'); char *w = vu_dup(s, e ? (size_t)(e - s) : strlen(s)); tl_name(o, w); free(w); if (!e) return; vu_s(o, "."); s = e + 1; } }
typedef struct { uint32_t a, b; WJBuf t; int have; } TlNew;
static WJBuf *tl_new(TlNew *v, const PgProg *p, int part) { TlNew *x = &v[part]; x->a = p->part[part][0]; x->b = p->part[part][1]; x->have = 1; x->t.n = 0; return &x->t; }
/* settings: {"name","time","events","columns","table","each","condition","parameters","returns","body"}. Only the words of what is named change; comments between them go behind the new ones */
static int tl_set(const char *text, const WJDoc *j, int64_t s, char **out, char *err, size_t errlen) {
    static const char *const can[] = {"name", "time", "events", "columns", "table", "each", "condition", "parameters", "returns", "body"}, *const evs[] = {"insert", "update", "delete"};
    PgProg *p = NULL; TlNew v[PP_N]; int re, rc; uint64_t used, at; memset(v, 0, sizeof v); *out = NULL;
    if ((rc = pg_make(text, strlen(text), &p, &re, &used, &at, err, errlen))) { uint32_t line, col; char *w = v9_strdup(err); pg_place(text, at, &line, &col); rc = vu_fail(err, errlen, rc, "line %u, column %u: %s", line, col, w); free(w); return rc; }
    if (!wj_utf8((const uint8_t *)text, strlen(text))) rc = vu_fail(err, errlen, VU_E_ARG, "the text is not UTF-8");
    else if (s < 0 || j->node[s].t != WJ_OBJ) rc = vu_fail(err, errlen, VU_E_ARG, "the settings are a JSON object");
    uint64_t k = s < 0 ? 0 : (uint64_t)s + 1;
    for (uint32_t z = 0; !rc && z < (uint32_t)j->node[s].n; z += 2) {   /* names that are not known here are not passed over in silence */
        char *w = vj_dup(j, (int64_t)k); int hit = -1; for (int q = 0; w && q < 10; q++) if (!strcmp(w, can[q])) hit = q;
        const int trig = hit >= 1 && hit <= 6;
        if (hit < 0) rc = vu_fail(err, errlen, VU_E_ARG, "there is no setting '%s'", w ? w : ""); else if ((trig && p->kind != QV_TRIGGER) || (hit == 7 && p->kind == QV_TRIGGER) || (hit == 8 && p->kind != QV_FUNCTION)) rc = vu_fail(err, errlen, VU_E_ARG, "a %s has no '%s'", qv_kind[p->kind], w);
        free(w); k = wj_next(j, k + 1);
    }
#define TL_GET(name) char *name = rc ? NULL : vj_dup(j, ov_get(j, s, #name))
    TL_GET(name); TL_GET(time); TL_GET(table); TL_GET(each); TL_GET(condition); TL_GET(parameters); TL_GET(returns); TL_GET(body);
#undef TL_GET
    const int64_t ev = rc ? -1 : ov_get(j, s, "events"), co = rc ? -1 : ov_get(j, s, "columns"), cn = rc ? -1 : ov_get(j, s, "condition"); int when = p->when, bits = p->events; char **of = NULL; uint32_t nof = 0;
    if (time) { when = !strcasecmp(time, "before") ? 0 : !strcasecmp(time, "after") ? 1 : !strcasecmp(time, "after commit") ? 2 : 3; if (when > 2) rc = vu_fail(err, errlen, VU_E_ARG, "'time' is before, after or after commit"); }
    if (!rc && ev >= 0) { bits = 0; uint64_t x = (uint64_t)ev + 1; if (j->node[ev].t != WJ_ARR || !j->node[ev].n) rc = vu_fail(err, errlen, VU_E_ARG, "'events' is a list of insert, update, delete"); for (uint32_t z = 0; !rc && z < (uint32_t)j->node[ev].n; z++, x = wj_next(j, x)) { int hit = 0; for (int q = 0; q < 3; q++) if (ov_is(j, (int64_t)x, evs[q])) hit = 1 << q; if (!hit) rc = vu_fail(err, errlen, VU_E_ARG, "'events' is a list of insert, update, delete"); bits |= hit; } }
    if (!rc && co >= 0) { uint64_t x = (uint64_t)co + 1; if (j->node[co].t != WJ_ARR) rc = vu_fail(err, errlen, VU_E_ARG, "'columns' is a list of names"); else { of = (char **)edit_xcalloc(((size_t)j->node[co].n + 1) * sizeof *of); for (; nof < (uint32_t)j->node[co].n && !rc; x = wj_next(j, x)) { if (!(of[nof] = vj_dup(j, (int64_t)x)) || !*of[nof]) { free(of[nof]); rc = vu_fail(err, errlen, VU_E_ARG, "'columns' is a list of names"); } else nof++; } } if (!rc && nof && !(bits & 2)) rc = vu_fail(err, errlen, VU_E_ARG, "columns belong to the event update"); }
    else if (!rc && (bits & 2)) { of = (char **)edit_xcalloc(((size_t)p->nof + 1) * sizeof *of); for (; nof < p->nof; nof++) of[nof] = v9_strdup(p->of[nof]); }
    if (!rc && each && strcasecmp(each, "row") && strcasecmp(each, "statement")) rc = vu_fail(err, errlen, VU_E_ARG, "'each' is row or statement");
    if (!rc) {
        WJBuf *o; const int bare = p->part[PP_EVENTS][0] == p->part[PP_EVENTS][1];
        if (name) tl_name(tl_new(v, p, PP_NAME), name);
        if (time) vu_s(tl_new(v, p, PP_TIME), when == 0 ? "BEFORE" : when == 1 ? "AFTER" : "AFTER COMMIT");
        if (ev >= 0 || co >= 0 || (time && bare && when != 2)) { o = tl_new(v, p, PP_EVENTS); if (bare) vu_s(o, " "); for (int q = 0, some = 0; q < 3; q++) if (bits & (1 << q)) { vu_s(o, some++ ? " OR " : ""); vu_s(o, q == 0 ? "INSERT" : q == 1 ? "UPDATE" : "DELETE"); if (q == 1) for (uint32_t z = 0; z < nof; z++) { vu_s(o, z ? ", " : " OF "); tl_name(o, of[z]); } } }
        if (table) tl_dotted(tl_new(v, p, PP_TABLE), table);
        if (each) { o = tl_new(v, p, PP_EACH); if (v[PP_EACH].a == v[PP_EACH].b) vu_s(o, " "); vu_s(o, strcasecmp(each, "row") ? "FOR EACH STATEMENT" : "FOR EACH ROW"); }
        if (cn >= 0) { o = tl_new(v, p, PP_WHEN); if (condition && *condition) { if (v[PP_WHEN].a == v[PP_WHEN].b) vu_s(o, " "); vu_s(o, "WHEN "); vu_s(o, condition); } }
        if (parameters) { o = tl_new(v, p, PP_PARAMS); vu_s(o, "("); vu_s(o, parameters); vu_s(o, ")"); }
        if (returns) vu_s(tl_new(v, p, PP_RETURNS), returns);
        if (body) vu_s(tl_new(v, p, PP_BODY), body);
        WJBuf w = {0}; uint32_t done = 0;
        for (int q = 0; q < PP_N; q++) if (v[q].have) {               /* they stand in this order */
            wjb_put(&w, text + done, v[q].a - done); wjb_put(&w, v[q].t.p, v[q].t.n); done = v[q].b;
            if (q != PP_BODY) for (uint64_t a = v[q].a, e; (e = tl_comment(text, &a, v[q].b)); a = e) { vu_s(&w, " "); wjb_put(&w, text + a, e - a); if (text[a] == '-') vu_s(&w, "\n"); }
        }
        vu_s(&w, text + done); wjb_put(&w, "", 1);
        PgProg *z = NULL; const char *t = (const char *)w.p;
        if ((rc = pg_make(t, strlen(t), &z, &re, &used, &at, err, errlen))) { char *m = v9_strdup(err); rc = vu_fail(err, errlen, rc, "this setting is not possible: %s", m); free(m); }
        else if (z->part[PP_BODY][1] - z->part[PP_BODY][0] != (body ? strlen(body) : p->part[PP_BODY][1] - p->part[PP_BODY][0]) || z->kind != p->kind) rc = vu_fail(err, errlen, VU_E_ARG, "this setting is not possible: it would change more than itself");
        else { *out = (char *)w.p; w.p = NULL; }
        pg_free(z); free(w.p);
    }
    for (int q = 0; q < PP_N; q++) free(v[q].t.p);
    for (uint32_t z = 0; z < nof; z++) free(of[z]);
    free(of); free(name); free(time); free(table); free(each); free(condition); free(parameters); free(returns); free(body); pg_free(p);
    return rc;
}
/* {"text": the program with these settings}. Nothing is saved */
int vdb_code_set(const char *text, const char *settings, WJBuf *o, char *err, size_t errlen) {
    VU_ERR; if (!text || !settings || !o) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    WJDoc j; wj_init(&j); char *t; const int64_t x = wj_parse(&j, (const uint8_t *)settings, strlen(settings)); const int rc = x < 0 ? vu_fail(err, errlen, VU_E_ARG, "the settings are no JSON") : tl_set(text, &j, x, &t, err, errlen);
    if (!rc) { vu_s(o, "{\"text\":"); vu_q(o, t); vu_s(o, "}"); free(t); }
    wj_free(&j);
    return rc;
}

/* ---- changes of the file */
/* {"kind","name","to": another name,"off"}: one change. Who was given a function or procedure keeps it under its new name; texts that use the old name stay as they are (vdb_code_uses shows them) */
static int tl_alter(Vdb *d, int kind, const char *name, const char *to, int off, int64_t rev, char *err, size_t errlen) {
    QvCache *c; int rc = rg_need(d, NULL, NULL, RG_GRANT, err, errlen); if (rc || (rc = qv_look(d, &c, err, errlen))) return rc;
    if (d->in) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "programs are not made, changed or dropped inside a transaction");
    if (qv_shut(d)) return vu_fail(err, errlen, VU_E_PERM, "programs cannot be made, changed or dropped over this connection");
    const QvObj *x = c->have ? qv_find(&c->f, kind, pg_db(d), name) : NULL; int known;
    if (!x) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no %s '%s'", qv_kind[kind], name);
    if (off >= 0 && kind != QV_TRIGGER) return vu_fail(err, errlen, VU_E_ARG, "only triggers are switched on and off");
    if (to && (!*to || strlen(to) > 200)) return vu_fail(err, errlen, VU_E_ARG, "a name has 1 to 200 bytes");
    if (to && kind == QV_FUNCTION && (x_fn(to, strlen(to), 0, &known) || known || qp_agg(to) >= 0 || qp_built(to))) return vu_fail(err, errlen, VU_E_EXISTS, "%s() is a function of Vcol: choose another name", to);
    QvObj o = *x, was = *x; char *text = NULL; o.made = NULL; was.name = v9_strdup(x->name); o.name = v9_strdup(to ? to : x->name); o.nname = (uint32_t)strlen(o.name); o.head = v9_strdup(x->head);
    if (off >= 0) o.flags = (uint16_t)((o.flags & ~1u) | (off ? 1u : 0u));
    if (to && kind != QV_SCRIPT) { WJBuf s = {0}; WJDoc j; wj_init(&j); vu_s(&s, "{\"name\":"); vu_q(&s, to); vu_s(&s, "}"); rc = tl_set(x->text, &j, wj_parse(&j, s.p, s.n), &text, err, errlen); wj_free(&j); free(s.p); }
    if (!text) text = v9_strdup(x->text);
    o.text = text; o.ntext = (uint32_t)strlen(text); const QvEdit e = {&o, &was, 1};
    if (!rc) rc = qv_edit(d, &e, 1, rev, err, errlen);
    free(was.name); free(o.name); free(o.head); free(text);
    return rc;
}
static int tl_kind_no(const char *kind) { for (int z = 1; kind && z <= QV_SCRIPT; z++) if (!strcmp(kind, qv_kind[z])) return z; return 0; }
int vdb_code_alter(Vdb *d, const char *spec, int64_t revision, char *err, size_t errlen) {
    VD_BEGIN(d); if (!spec) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, (const uint8_t *)spec, strlen(spec)), f = x < 0 ? -1 : ov_get(&j, x, "off"); char *kind = x < 0 ? NULL : vj_dup(&j, ov_get(&j, x, "kind")), *name = x < 0 ? NULL : vj_dup(&j, ov_get(&j, x, "name")), *to = x < 0 ? NULL : vj_dup(&j, ov_get(&j, x, "to"));
    const int k = tl_kind_no(kind), off = f < 0 || (j.node[f].t != WJ_TRUE && j.node[f].t != WJ_FALSE) ? -1 : j.node[f].t == WJ_TRUE;
    const int rc = !k || !name ? vu_fail(err, errlen, VU_E_ARG, "a JSON object with kind, name, and to or off was expected") : !to && off < 0 ? vu_fail(err, errlen, VU_E_ARG, "neither 'to' nor 'off' is given: nothing would change") : tl_alter(d, k, name, to, off, revision, err, errlen);
    free(kind); free(name); free(to); wj_free(&j); vt_code = 0;
    return rc > 0 ? VU_E_OTHER : rc;
}
/* CREATE FUNCTION | PROCEDURE | TRIGGER | SCRIPT commands, one after the other: all of them, or none */
int vdb_code_import(Vdb *d, const char *text, int64_t revision, char *err, size_t errlen) {
    VD_BEGIN(d); if (!text) return vu_fail(err, errlen, VU_E_ARG, "invalid argument"); if (d->in) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "programs are not made, changed or dropped inside a transaction");
    if (qv_shut(d)) return vu_fail(err, errlen, VU_E_PERM, "programs cannot be made, changed or dropped over this connection");
    int rc = rg_need(d, NULL, NULL, RG_GRANT, err, errlen); const uint64_t n = strnlen(text, QV_MAX + 1); if (rc) return rc; if (n > QV_MAX) return vu_fail(err, errlen, VU_E_LIMIT, "a text of programs can have 64 MiB");
    TlCmds a; if ((rc = tl_split(text, n, 0, &a, err, errlen))) return rc;
    XMem m = {0}; QRun r = tg_begin(d, &m, err, errlen); PgMade *v = (PgMade *)edit_xcalloc(((size_t)a.n + 1) * sizeof *v); QvEdit *e = (QvEdit *)edit_xcalloc(((size_t)a.n + 1) * sizeof *e); uint32_t k, set = 0;
    for (k = 0; k < a.n && !rc; k++) {
        const TlCmd *c = &a.c[k]; uint64_t used = 0;
        if (c->what == PGC_MAKE) rc = pg_plan(&r, text + c->from, n - c->from, 0, &used, &v[k]); else if (c->what == PGC_SCRIPT) rc = pg_plan_script(&r, text + c->from, c->end - c->from, &v[k]); else rc = vu_fail(err, errlen, VU_E_ARG, "an import has only CREATE FUNCTION, PROCEDURE, TRIGGER and SCRIPT, not '%s'", c->kind);
        e[k] = (QvEdit){&v[k].o, NULL, v[k].re};
        if (rc) { uint32_t line, col; char *w = v9_strdup(err); pg_place(text, c->from, &line, &col); rc = vu_fail(err, errlen, rc, "command %u, at line %u: %s", k + 1, line, w); free(w); }
    }
    if (!rc && !a.n) rc = vu_fail(err, errlen, VU_E_ARG, "there is no program in this text");
    char *was = d->use; uint8_t *mine = (uint8_t *)edit_xcalloc((size_t)a.n + 1);
    for (; set < a.n && !rc; set++) if (v[set].tab) { d->use = v[set].use; int had; if (!(rc = tg_flagged(d, v[set].tab, &had, err, errlen)) && !had) { rc = tg_flag(d, v[set].tab, 1, err, errlen); mine[set] = !rc; } d->use = was; }      /* the marks first: a trigger without one would not run */
    if (!rc) rc = qv_edit(d, e, a.n, revision, err, errlen);
    if (rc) for (uint32_t z = 0; z < set; z++) if (mine[z]) { char no[300]; d->use = v[z].use; tg_flag(d, v[z].tab, 0, no, sizeof no); d->use = was; }
    for (uint32_t z = 0; z < k; z++) pg_plan_free(&v[z]);
    free(v); free(e); free(mine); tl_cmds_free(&a); xm_free(&m); vt_code = 0;
    return rc > 0 ? VU_E_OTHER : rc;
}
/* GRANT and REVOKE, one after the other, as one change: all, or none. Each sees what the ones before it did, and is looked at as if it came alone */
int vdb_code_rights(Vdb *d, const char *text, int64_t revision, char *err, size_t errlen) {
    VD_BEGIN(d); if (!text) return vu_fail(err, errlen, VU_E_ARG, "invalid argument"); if (d->in || d->frame) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "rights are not changed inside a transaction or a program");
    if (d->o.read_only) return vd_only_read(d, err, errlen);
    const uint64_t n = strnlen(text, QV_MAX + 1); if (n > QV_MAX) return vu_fail(err, errlen, VU_E_LIMIT, "a text of commands can have 64 MiB");
    TlCmds a; int rc = tl_split(text, n, 0, &a, err, errlen); if (rc) return rc;
    char *p = qv_path(d->file); W5Lock l = {-1, -1}; QvCache *c = NULL; uint8_t was[32]; HdrOf was_of = {{0}, {0}}; int had = 0; uint64_t rev = 0;
    if (!a.n) rc = vu_fail(err, errlen, VU_E_ARG, "there is no GRANT and no REVOKE in this text");
    if (!rc && !(rc = vcf_lock(p, &l, err, errlen))) rc = qv_may_run(d, &c, err, errlen);
    if (!rc) { had = c->have; rev = had ? c->f.rev : 0; if (had) { memcpy(was, c->f.hash, 32); was_of = c->f.of; } if (revision >= 0 && (uint64_t)revision != rev) rc = vu_fail(err, errlen, VU_E_CONFLICT, "the rights were changed meanwhile: they are at revision %llu, not %lld", VU_U(rev), (long long)revision); }
    if (!rc) {
        c->held = 1;
        for (uint32_t k = 0; k < a.n && !rc; k++) {
            const TlCmd *x = &a.c[k]; uint64_t used = 0; XMem m = {0}; QRun r = tg_begin(d, &m, err, errlen); VdbResult s; memset(&s, 0, sizeof s);
            if (strcasecmp(x->kind, "grant") && strcasecmp(x->kind, "revoke")) rc = vu_fail(err, errlen, VU_E_ARG, "only GRANT and REVOKE can be here, not '%s'", x->kind);
            else rc = rg_command(&r, text + x->from, x->end - x->from, 1, &used, &s);
            xm_free(&m); if (rc > 0) rc = VU_E_OTHER;
            if (rc) { uint32_t line, col; char *w = v9_strdup(err); pg_place(text, x->from, &line, &col); rc = vu_fail(err, errlen, rc, "command %u, at line %u: %s", k + 1, line, w); free(w); }
        }
        if (!rc && c->held == 2) { c->f.rev = rev; rc = qv_save(p, &c->f, &was_of, had ? was : NULL, err, errlen); }
        c->held = 0; qv_free(&c->f); c->have = 0;                     /* read again, from the file */
    }
    w5box_unlock(&l); free(p); tl_cmds_free(&a); vt_code = 0;
    return rc;
}
/* where a table, function, procedure or script is named: {"uses":[{"kind","name","database","line","column","length"}]}. Names in texts that a program puts together while it runs are not found */
int vdb_code_uses(Vdb *d, const char *kind, const char *name, WJBuf *o, char *err, size_t errlen) {
    VD_BEGIN(d); QvCache *c; const int run = kind && !strcmp(kind, "script"), want = !kind ? 0 : !strcmp(kind, "table") ? QK_TABLE : !strcmp(kind, "function") ? QK_FUNC : !strcmp(kind, "procedure") ? QK_PROC : 0;
    if (!name || (!want && !run)) return vu_fail(err, errlen, VU_E_ARG, "what can be looked for is a table, function, procedure or script");
    int rc = rg_need(d, NULL, NULL, RG_GRANT, err, errlen); if (rc || (rc = qv_look(d, &c, err, errlen))) return rc;
    const uint32_t db = pg_db(d); uint32_t some = 0; vu_s(o, "{\"uses\":[");
    for (uint32_t k = 0; c->have && k < c->f.n && !rc; k++) {
        const QvObj *x = &c->f.o[k]; if (x->kind < 1 || x->kind > QV_SCRIPT) continue;
        TlCmds a; TlWords w = {0}; TlPlace p = {x->text, 0, 1, 1}; uint64_t at = 0; if ((rc = tl_split(x->text, x->ntext, 1, &a, err, errlen))) break;
        for (uint32_t z = 0; z < a.n; z++) { tl_words(x->text, at, &a.c[z], &p, &w); at = a.c[z].end; }
        int real = 0;                                                 /* t.column counts when the table itself is there */
        for (int pass = 0; pass < 2; pass++) for (uint32_t z = 0; z < w.n; z++) {
            const TlWord *t = &w.w[z]; if (!t->s || strcasecmp(t->s, name)) continue;
            int hit = run ? z > 0 && tl_is(t - 1, "run") : t->kind == want; char *in = NULL;
            if (hit && want == QK_TABLE) { if (z > 1 && t[-1].sign == '.' && t[-2].s) in = t[-2].s; hit = in ? d->use && !strcasecmp(in, d->use) : x->db == db; } else if (hit) hit = x->db == db;
            if (!pass) { real |= hit; continue; }
            hit |= real && want == QK_TABLE && t->kind == QK_ALIAS && z + 1 < w.n && t[1].sign == '.';
            if (!hit) continue;
            char *dn = x->db == VR_NONE ? NULL : rg_dbname(d, x->db); vu_f(o, "%s{\"kind\":\"%s\",\"name\":", some++ ? "," : "", qv_kind[x->kind]); vu_q(o, x->name); vu_s(o, ",\"database\":"); tl_str(o, dn); vu_s(o, ","); tl_at(o, t->line, t->col, t->len); vu_s(o, "}"); free(dn);
        }
        tl_words_free(&w); tl_cmds_free(&a);
    }
    vu_s(o, "]}"); vt_code = 0;
    return rc;
}

/* ---- since the approval */
/* {"known": is there a copy of the state approved last,"approved","revision","was_revision","objects":[{"kind","name","database","table","off","text","state":"new"|"changed"|"gone","was": text,"was_off"}]}, only what is different */
int vdb_code_changes(Vdb *d, WJBuf *o, char *err, size_t errlen) {
    VD_BEGIN(d); QvCache *c; int rc = rg_need(d, NULL, NULL, RG_GRANT, err, errlen); if (rc || (rc = qv_look(d, &c, err, errlen))) return rc;
    QvFile f; memset(&f, 0, sizeof f); const int known = c->have && !qv_seen(c->f.of.id, &f); uint32_t some = 0;
    vu_f(o, "{\"known\":%s,\"approved\":%s,\"revision\":%llu,\"was_revision\":", known ? "true" : "false", !c->have || c->trusted ? "true" : "false", VU_U(c->have ? c->f.rev : 0)); if (known) vu_f(o, "%llu", VU_U(f.rev)); else vu_s(o, "null");
    vu_s(o, ",\"objects\":[");
    for (int pass = 0; pass < 2 && c->have; pass++) {
        const QvFile *a = pass ? &f : &c->f, *b = pass ? &c->f : &f;
        for (uint32_t k = 0; k < a->n; k++) {
            const QvObj *x = &a->o[k], *y = qv_find(b, x->kind, x->db, x->name); const int hide = x->kind == QV_USER;
            if (y && (pass || (x->tab == y->tab && x->flags == y->flags && !strcmp(x->text, y->text) && !strcmp(x->head, y->head)))) continue;
            char *dn = x->db == VR_NONE ? NULL : rg_dbname(d, x->db), *tn = x->tab == VR_NONE ? NULL : tg_name(d, x->db, x->tab); if (some++) vu_s(o, ",");
            qv_say(x, dn, tn, 1, o); o->n--;                          /* one object more behind it */
            vu_f(o, ",\"state\":\"%s\",\"was\":", pass ? "gone" : y ? "changed" : "new"); tl_str(o, pass ? (hide ? NULL : x->text) : y && !hide ? y->text : NULL); vu_f(o, ",\"was_off\":%s}", (pass ? x->flags : y ? y->flags : 0) & 1 ? "true" : "false"); free(dn); free(tn);
        }
    }
    vu_s(o, "]}"); qv_free(&f); vt_code = 0;
    return VU_OK;
}

/* ---- test runs. The whole run is one transaction that is never saved. What its commands say about transactions is done with savepoints, so they see what they would see */
typedef struct { WJBuf list; uint32_t n; int in, ran; char *use; } VdTrial;      /* in: a BEGIN of the commands is open; ran: the command was a script, whose commands have been looked after one by one */
static void tr_note(VdTrial *t, const char *what) { vu_f(&t->list, "%s{\"what\":\"%s\"", t->n++ ? "," : "", what); }
static void tr_late(Vdb *d) {                                        /* the triggers that would run now: they are listed */
    VdTrial *t = (VdTrial *)d->trial;
    for (uint32_t k = 0; k < d->nlate; k++) {
        const TgBatch *b = (const TgBatch *)d->late[k];
        for (uint32_t z = 0; z < b->n; z++) { uint32_t n = 0; int had = 0; for (uint32_t y = 0; y < z; y++) had |= b->e[y].p == b->e[z].p; if (had) continue; for (uint32_t y = z; y < b->n; y++) n += b->e[y].p == b->e[z].p; tr_note(t, "trigger"); vu_s(&t->list, ",\"name\":"); vu_q(&t->list, b->e[z].p->name); vu_s(&t->list, ",\"database\":"); tl_str(&t->list, b->db); vu_s(&t->list, ",\"table\":"); tl_str(&t->list, b->table); vu_f(&t->list, ",\"times\":%u}", n); }
    }
    tg_late(d, 0);
}
static void tr_ran(Vdb *d) { if (d->trial) ((VdTrial *)d->trial)->ran = 1; }
static int tr_out(const Vdb *d) { return d->trial && !((const VdTrial *)d->trial)->in; }
static int tr_begin(Vdb *d, char *err, size_t errlen) { VdTrial *t = (VdTrial *)d->trial; if (t->in) return vu_fail(err, errlen, VU_E_ARG, "a transaction is open already"); const int rc = vdb_savepoint(d, " now", err, errlen); if (!rc) t->in = 1; return rc; }
static void tr_close(Vdb *d) { VdTrial *t = (VdTrial *)d->trial; char e[300]; vdb_release(d, " now", e, sizeof e); t->in = 0; d->broken = d->still = d->only = 0; }
static int tr_commit(Vdb *d, char *err, size_t errlen) { VdTrial *t = (VdTrial *)d->trial; if (!t->in) return vu_fail(err, errlen, VU_E_ARG, "no transaction is open"); tr_close(d); tr_note(t, "commit"); vu_s(&t->list, "}"); tr_late(d); return VU_OK; }
static int tr_rollback(Vdb *d, char *err, size_t errlen) { VdTrial *t = (VdTrial *)d->trial; if (!t->in) return vu_fail(err, errlen, VU_E_ARG, "no transaction is open"); const int rc = vdb_rollback(d, " now", err, errlen); if (!rc) tr_close(d); return rc; }
static int vdb_exec_in(Vdb *d, const char *sql, const VdbCell *params, uint32_t nparams, const char **rest, VdbResult **out, char *err, size_t errlen);
static int vdb_exec_go(Vdb *d, const char *sql, const VdbCell *params, uint32_t nparams, const char **rest, VdbResult **out, char *err, size_t errlen) {
    if (vd_gate && sql) { if (out) *out = NULL; const int no = vd_gate(1, sql, strlen(sql), err, errlen); if (no) return no; }
    VdTrial *t = d ? (VdTrial *)d->trial : NULL; if (!t || t->in || d->frame || !d->in) return vdb_exec_in(d, sql, params, nparams, rest, out, err, errlen);
    int rc = vdb_savepoint(d, " one", err, errlen); char e[300]; if (rc) return rc;      /* a command alone fails alone */
    const int ran = t->ran; t->ran = 0; rc = vdb_exec_in(d, sql, params, nparams, rest, out, err, errlen);
    if (rc && !t->ran && !t->in) vdb_rollback(d, " one", e, sizeof e);
    if (!t->in) { vdb_release(d, " one", e, sizeof e); d->broken = 0; tr_late(d); }
    t->ran = ran; vt_code = 0;
    return rc;
}
/* on: from here to the end nothing is saved, and COMMIT and triggers AFTER COMMIT are listed instead. off: everything goes back; out: {"not_done":[{"what":"commit"} | {"what":"trigger","name","database","table","times"}]} */
int vdb_trial(Vdb *d, int on, WJBuf *o, char *err, size_t errlen) {
    VD_BEGIN(d); VdTrial *t = (VdTrial *)d->trial; int rc;
    if (on) {
        if (t) return vu_fail(err, errlen, VU_E_ARG, "this is a test run already");
        if (d->in) return vu_fail(err, errlen, VU_E_ARG, "a test run does not begin inside a transaction");
        if ((rc = vdb_begin(d, 0, err, errlen))) return rc;
        t = (VdTrial *)edit_xcalloc(sizeof *t); t->use = d->use ? v9_strdup(d->use) : NULL; d->trial = t;
        return VU_OK;
    }
    if (!t) return vu_fail(err, errlen, VU_E_ARG, "this is no test run");
    if (!t->in) tr_late(d);
    d->trial = NULL; rc = d->in ? vdb_rollback(d, NULL, err, errlen) : VU_OK; d->broken = 0;
    if (o) { vu_s(o, "{\"not_done\":["); wjb_put(o, t->list.p, t->list.n); vu_s(o, "]}"); }
    free(d->use); d->use = t->use; free(t->list.p); free(t);
    return rc;
}
static void tr_drop(Vdb *d) { VdTrial *t = (VdTrial *)d->trial; if (t) { free(t->list.p); free(t->use); free(t); d->trial = NULL; } }
