/* dataset.c: dataset.h says what it is for. vcol.c includes it behind utils/blocks/blocks.c, whose formulas, steps and charts the objects are made of */
#include "dataset.h"
#include "walk.c"

/* ================================================================ the state, and what it is about */

static void dv_end(Dv *v) { for (DvMem *m = v->mem; m;) { DvMem *q = m->next; free(m); m = q; } v->mem = NULL; }
/* the tables of the data, with the types that {"do": "columns"} says */
static int dv_tabs(Dv *v, char *err, size_t errlen) {
    WJBuf w = {0}; WJDoc j; wj_init(&j); int rc = vdb_tables(v->d, &w, err, errlen); if (!rc && wj_parse(&j, w.p, w.n)) rc = vu_fail(err, errlen, VU_E_CORRUPT, "the list of the tables cannot be read");
    if (!rc) {
        v->tab = (DvTab *)dv_get(v, (j.node[0].n + 1ull) * sizeof *v->tab); uint64_t at = 1;
        for (uint32_t k = 0, n = (uint32_t)j.node[0].n; k < n; k++, at = wj_next(&j, at)) {
            DvTab *t = &v->tab[v->ntab]; if (!(t->name = dv_member(v, &j, (int64_t)at, "name"))) continue;
            t->no = (uint32_t)vu_get_int(&j, (int64_t)at, "number", VR_NONE); const int64_t c = vu_get(&j, (int64_t)at, "columns"); const uint32_t m = c < 0 || j.node[c].t != WJ_ARR ? 0 : (uint32_t)j.node[c].n;
            t->col = (const char **)dv_get(v, (m + 1ull) * sizeof *t->col); t->type = (const char **)dv_get(v, (m + 1ull) * sizeof *t->type); uint64_t q = (uint64_t)c + 1;
            for (uint32_t z = 0; z < m; z++, q = wj_next(&j, q)) { const char *n1 = dv_member(v, &j, (int64_t)q, "name"), *ty = dv_member(v, &j, (int64_t)q, "type"), *un = dv_member(v, &j, (int64_t)q, "unit"); if (n1) { t->col[t->n] = n1; t->type[t->n++] = bl_cls(bl_class(ty ? ty : "", un ? un : "")); } }
            v->ntab++;
        }
    }
    wj_free(&j); free(w.p); return rc;
}
/* j as text, with other texts in the place of some nodes. rep NULL: as it is. A name of a member with "" goes with its value */
static void dv_dump(const WJDoc *j, uint64_t x, char *const *rep, WJBuf *o) {
    const WJNode *n = &j->node[x]; if (rep && rep[x]) { vu_s(o, rep[x]); return; }
    if (!rep || (n->t != WJ_OBJ && n->t != WJ_ARR)) { wj_dump(j, x, 0, o); return; }
    const int obj = n->t == WJ_OBJ; uint64_t at = x + 1; int some = 0; vu_s(o, obj ? "{" : "[");
    for (uint64_t k = 0; k < n->n; k += obj ? 2 : 1) {
        const uint64_t key = at; if (obj) { at = wj_next(j, at); if (rep[key] && !*rep[key]) { at = wj_next(j, at); continue; } }
        if (some++) vu_s(o, ",");
        if (obj) { if (rep[key]) vu_s(o, rep[key]); else wj_dump(j, key, 0, o); vu_s(o, ":"); }
        dv_dump(j, at, rep, o); at = wj_next(j, at);
    }
    vu_s(o, obj ? "}" : "]");
}
static char *dv_quoted(Dv *v, const char *t) { WJBuf w = {0}; vu_q(&w, t); return dv_keep(v, &w); }
/* {name} in a text; {{ is a brace. The names as they stand there */
static void dv_braces(Dv *v, const char *t, DvToks *o) {
    memset(o, 0, sizeof *o);
    for (const char *p = t; *p; p++) {
        if (*p != '{') continue;
        if (p[1] == '{') { p++; continue; }
        const char *e = strchr(p, '}'); if (!e) return;
        if (!(o->n % 64)) { DvTok *q = (DvTok *)dv_get(v, (o->n + 64ull) * sizeof *q); if (o->n) memcpy(q, o->t, o->n * sizeof *q); o->t = q; }
        DvTok *k = &o->t[o->n++]; k->what = DT_NAME; k->at = (uint32_t)(p + 1 - t); k->len = (uint32_t)(e - p - 1); k->name = dv_dup(v, p + 1, k->len); p = e;
    }
}
/* what a name in a formula of this place means: a summary or an input, NULL: something else. Summaries are only named by summaries */
static const DvObj *dw_value(const DvWalk *w, int what, const char *name) {
    if (what == DW_FORMULA && w->o->kind != DV_SUMMARY) return NULL;  /* the label of a table knows columns alone */
    if (what == DW_LINE) for (uint32_t k = 0; k < w->nline; k++) if (!strcasecmp(w->line[k], name)) return NULL;
    const DvObj *x = dv_value(&w->v->f, name); return x && (x->kind == DV_INPUT || what == DW_FORMULA || what == DW_WORDS) ? x : NULL;
}

/* ---- which tables an object is about, also through others that it names */
typedef struct { const char **t; uint32_t n, deep, first; int odd; char **rep; uint32_t blocks, hidden; } DvAbout;      /* odd: it says something that nobody here understands */
static void da_table(Dv *v, DvAbout *a, const char *t) {
    for (uint32_t k = a->first; k < a->n; k++) if (!strcmp(a->t[k], t)) return;
    if (!(a->n % 64)) { const char **q = (const char **)dv_get(v, (a->n + 64ull) * sizeof *q); if (a->n) memcpy(q, a->t, a->n * sizeof *q); a->t = q; }
    a->t[a->n++] = dv_dup(v, t, strlen(t));
}
static int dv_may(Dv *v, const char *t, uint32_t need) {
    char e[300]; if (need == RG_SELECT) { if (v->all) return 1; for (uint32_t k = 0; k < v->nasked; k++) if (!strcmp(v->asked[k], t)) return v->may[k]; }
    const int yes = !rg_need(v->d, v->d->use, t, need, e, sizeof e); vt_code = 0;
    if (need == RG_SELECT) {
        if (!(v->nasked % 64)) { const char **q = (const char **)dv_get(v, (v->nasked + 64ull) * sizeof *q); uint8_t *m = (uint8_t *)dv_get(v, v->nasked + 64ull); if (v->nasked) { memcpy(q, v->asked, v->nasked * sizeof *q); memcpy(m, v->may, v->nasked); } v->asked = q; v->may = m; }
        v->asked[v->nasked] = dv_dup(v, t, strlen(t)); v->may[v->nasked++] = (uint8_t)yes;
    }
    return yes;
}
static int da_may(Dv *v, const DvAbout *a, uint32_t need) { if (a->odd && !dv_may(v, NULL, need)) return 0; for (uint32_t k = a->first; k < a->n; k++) if (!dv_may(v, a->t[k], need)) return 0; return 1; }
static void da_go(Dv *v, const DvObj *o, DvAbout *a);
static void da_see(DvWalk *w, int what, int64_t x) {
    DvAbout *a = (DvAbout *)w->ctx; Dv *v = w->v;
    if (what == DW_BLOCK || what == DW_CHOICE) { if (a->rep) { a->first = a->n; a->odd = 0; } return; }
    if (what == DW_END) {
        if (!a->rep) return;
        a->blocks += w->where[0] == 'b' || strstr(w->where, "block") != NULL;
        if (!da_may(v, a, RG_SELECT)) {
            WJBuf b = {0}; vu_s(&b, "{"); const int64_t id = vu_get(w->j, x, "id"), wide = vu_get(w->j, x, "width"); if (id >= 0) { vu_s(&b, "\"id\":"); wj_dump(w->j, (uint64_t)id, 0, &b); vu_s(&b, ","); } if (wide >= 0) { vu_s(&b, "\"width\":"); wj_dump(w->j, (uint64_t)wide, 0, &b); vu_s(&b, ","); }
            vu_s(&b, "\"kind\":\"hidden\"}"); a->rep[x] = dv_keep(v, &b); a->hidden += strstr(w->where, "block") != NULL;
        }
        a->first = a->n; a->odd = 0; return;
    }
    if (what == DW_ODD) { a->odd = 1; return; }
    if (what == DW_TABLE) { char *t = x < 0 ? w->o->name : dw_str(w, x); if (t) da_table(v, a, t); return; }
    if (what == DW_SUMMARY || what == DW_SHEET) { const DvObj *o = dv_no(&v->f, (uint64_t)w->j->node[x].v.i); if (o) da_go(v, o, a); return; }
    if (what == DW_COLOUR && a->rep) {                                /* "table.column": the table may have a . in its name */
        char *t = dw_str(w, x); int no = 1; for (char *p = t; !v->all && t && (p = strchr(p, '.')) != NULL; p++) { *p = 0; if (dv_tab(v, t) && dv_may(v, t, RG_SELECT)) no = 0; *p = '.'; }
        if (no && !v->all) a->rep[x] = dv_dup(v, "", 0);
        return;
    }
    if (what == DW_FORMULA || what == DW_SFORMULA || what == DW_LINE || what == DW_WORDS) {
        char *f = dw_str(w, x), why[300]; DvToks q; if (!f) return;
        if (what == DW_WORDS) dv_braces(v, f, &q); else if (dv_tokens(v, f, &q, why, sizeof why)) a->odd = 1;
        for (uint32_t k = 0; k < q.n; k++) {
            if (q.t[k].tab) da_table(v, a, q.t[k].tab);
            if (q.t[k].what != DT_NAME) continue;
            const DvObj *o = dw_value(w, what, q.t[k].name); if (o) { if (o->kind == DV_SUMMARY) da_go(v, o, a); continue; }
            for (uint32_t z = 0; z < v->ntab; z++) if (!strcasecmp(v->tab[z].name, q.t[k].name)) da_table(v, a, v->tab[z].name);
        }
    }
}
static void da_go(Dv *v, const DvObj *o, DvAbout *a) {
    if (a->deep > 12) return;                                         /* in a circle: what it names is known by now */
    WJDoc j; wj_init(&j); DvWalk w; memset(&w, 0, sizeof w); w.v = v; w.see = da_see; char **rep = a->rep; w.ctx = a; a->deep++;
    if (wj_parse(&j, (const uint8_t *)o->text, o->ntext)) a->odd = 1; else { if (a->deep > 1) a->rep = NULL; dw_go(&w, o, &j); a->rep = rep; }
    a->deep--; wj_free(&j);
}
/* may it be read? text (or NULL): what of it, as JSON */
static int dv_seen(Dv *v, const DvObj *o, WJBuf *text) {
    if (v->all) { if (text) wjb_put(text, o->text, o->ntext); return 1; }
    WJDoc j; wj_init(&j); DvAbout a; memset(&a, 0, sizeof a); int yes = 0;
    if (!wj_parse(&j, (const uint8_t *)o->text, o->ntext)) {
        if (o->form == 1 && (o->kind == DV_PAGE || o->kind == DV_DATASET)) a.rep = (char **)dv_get(v, (j.nnode + 1) * sizeof *a.rep);
        DvWalk w; memset(&w, 0, sizeof w); w.v = v; w.see = da_see; w.ctx = &a; a.deep = 1; dw_go(&w, o, &j);
        yes = da_may(v, &a, RG_SELECT) && !(a.blocks && a.hidden == a.blocks); if (yes && text) dv_dump(&j, 0, a.rep, text);
    }
    wj_free(&j); return yes;
}
/* may it be changed? Every table that it is about, needs grant */
static int dv_own(Dv *v, const DvObj *o, char *err, size_t errlen) {
    if (dv_may(v, NULL, RG_GRANT)) return VU_OK;
    DvAbout a; memset(&a, 0, sizeof a); da_go(v, o, &a);
    if (a.odd || !a.n) return rg_need(v->d, v->d->use, NULL, RG_GRANT, err, errlen);      /* inputs and pages of texts belong to everybody */
    for (uint32_t k = 0; k < a.n; k++) { const int rc = rg_need(v->d, v->d->use, a.t[k], RG_GRANT, err, errlen); if (rc) return rc; }
    return VU_OK;
}

/* ---- who names whom */
typedef struct { const uint32_t *no; uint32_t n; int hit; } DvAsk;
static void du_see(DvWalk *w, int what, int64_t x) {
    DvAsk *a = (DvAsk *)w->ctx; uint64_t no = 0; if (x < 0 || a->hit) return;
    if (what <= DW_INPUT) no = (uint64_t)w->j->node[x].v.i;
    else if (what == DW_SETKEY || what == DW_PARAM) { char *n = dw_str(w, x); const DvObj *o = n ? dv_value(&w->v->f, n) : NULL; if (o) no = o->no; }
    else if (what == DW_FORMULA || what == DW_SFORMULA || what == DW_LINE || what == DW_WORDS) {
        char *f = dw_str(w, x), why[300]; DvToks q; if (!f) return;
        if (what == DW_WORDS) dv_braces(w->v, f, &q); else (void)dv_tokens(w->v, f, &q, why, sizeof why);
        for (uint32_t k = 0; k < q.n; k++) { const DvObj *o = q.t[k].what == DT_NAME ? dw_value(w, what, q.t[k].name) : NULL; for (uint32_t z = 0; o && z < a->n; z++) a->hit |= a->no[z] == o->no; }
    }
    for (uint32_t z = 0; no && z < a->n; z++) a->hit |= a->no[z] == no;
}
static int dv_names(Dv *v, const DvObj *o, const uint32_t *no, uint32_t n) {
    WJDoc j; wj_init(&j); DvAsk a = {no, n, 0}; DvWalk w; memset(&w, 0, sizeof w); w.v = v; w.see = du_see; w.ctx = &a;
    if (!wj_parse(&j, (const uint8_t *)o->text, o->ntext)) dw_go(&w, o, &j);
    wj_free(&j); return a.hit;
}
/* a formula that means something else by this name, which a summary or an input is about to get: it would mean that from then on */
typedef struct { const char *name; int hit; } DvBare;
static void db_see(DvWalk *w, int what, int64_t x) {
    DvBare *a = (DvBare *)w->ctx; char *f, why[300]; DvToks q; if ((what != DW_FORMULA && what != DW_SFORMULA) || (what == DW_FORMULA && w->o->kind != DV_SUMMARY) || !(f = dw_str(w, x))) return;
    (void)dv_tokens(w->v, f, &q, why, sizeof why); for (uint32_t k = 0; k < q.n; k++) a->hit |= q.t[k].what == DT_NAME && !strcasecmp(q.t[k].name, a->name);
}
static const DvObj *dv_bare(Dv *v, const char *name) {
    for (uint32_t k = 0; k < v->f.n; k++) {
        const DvObj *o = &v->f.o[k]; if (o->kind != DV_SUMMARY && o->kind != DV_SHEET && o->kind != DV_PAGE) continue;
        WJDoc j; wj_init(&j); DvBare a = {name, 0}; DvWalk w; memset(&w, 0, sizeof w); w.v = v; w.see = db_see; w.ctx = &a; if (!wj_parse(&j, (const uint8_t *)o->text, o->ntext)) dw_go(&w, o, &j); wj_free(&j);
        if (a.hit) return o;
    }
    return NULL;
}

/* ================================================================ is it right? */

/* the formula of a summary with those of the others in it, in brackets (6.2). level: how many are around it. NULL: why says it */
static char *dv_whole(Dv *v, const DvObj *o, int level, char *why, size_t room) {
    if (level > 8) { snprintf(why, room, "more than 8 summaries within each other, or one that names itself"); return NULL; }
    WJDoc j; wj_init(&j); const int64_t r = wj_parse(&j, (const uint8_t *)o->text, o->ntext); char *f = r < 0 ? NULL : dv_member(v, &j, r, "formula"), *table = r < 0 ? NULL : dv_member(v, &j, r, "table"), e[300]; wj_free(&j); DvToks q;
    if (!f || !table) { snprintf(why, room, "the summary '%.60s' has no formula", o->name); return NULL; }
    if (dv_tokens(v, f, &q, e, sizeof e)) { snprintf(why, room, "%s", e); return NULL; }
    WJBuf w = {0}; uint32_t at = 0; const char *p = f; while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++; if (*p == '=') p++; at = (uint32_t)(p - f);
    for (uint32_t k = 0; k < q.n; k++) {
        const DvTok *t = &q.t[k]; const DvObj *s = t->what == DT_NAME ? dv_value(&v->f, t->name) : NULL; const DvTab *mine = dv_tab(v, table);
        if ((t->tab && strcasecmp(t->tab, table)) || (!s && t->what == DT_NAME && dv_tab(v, t->name) && dv_col(mine, t->name) < 0 && strcmp(t->name, table))) { snprintf(why, room, "it names another table, '%.60s': the choices of a page would not reach that", t->tab ? t->tab : t->name); free(w.p); return NULL; }
        if (!s || s->kind != DV_SUMMARY) continue;
        WJDoc i; wj_init(&i); const int64_t z = wj_parse(&i, (const uint8_t *)s->text, s->ntext); char *other = z < 0 ? NULL : dv_member(v, &i, z, "table"); wj_free(&i);
        if (!other || strcmp(other, table)) { snprintf(why, room, "it names the summary '%.60s', which is about another table", s->name); free(w.p); return NULL; }
        char *in = dv_whole(v, s, level + 1, why, room); if (!in) { free(w.p); return NULL; }
        wjb_put(&w, f + at, t->at - at); vu_s(&w, "("); vu_s(&w, in); vu_s(&w, ")"); at = t->at + t->len;
        if (w.n > BL_LONG) { snprintf(why, room, "with the formulas of the others in it, it is longer than %d bytes", BL_LONG); free(w.p); return NULL; }
    }
    vu_s(&w, f + at); return dv_keep(v, &w);
}
/* the values of all inputs, as parameters of the engine. line: of a calculation, with the lines above it */
static char *dv_inputs(Dv *v, const DvWalk *line) {
    WJBuf w = {0}; int some = 0; vu_s(&w, "{");
    for (uint32_t k = 0; k < v->f.n; k++) {
        const DvObj *o = &v->f.o[k]; if (o->kind != DV_INPUT || o->form != 1) continue;
        int over = 0; for (uint32_t z = 0; line && z < line->nline; z++) over |= !strcasecmp(line->line[z], o->name);
        WJDoc j; wj_init(&j); const int64_t r = wj_parse(&j, (const uint8_t *)o->text, o->ntext), x = r < 0 ? -1 : vu_get(&j, r, "value");
        if (!over && x >= 0 && j.node[x].t != WJ_OBJ && j.node[x].t != WJ_ARR && j.node[x].t != WJ_NULL) { if (some++) vu_s(&w, ","); vu_q(&w, o->name); vu_s(&w, ":"); wj_dump(&j, (uint64_t)x, 0, &w); }
        wj_free(&j);
    }
    for (uint32_t z = 0; line && z < line->nline; z++) { if (some++) vu_s(&w, ","); vu_q(&w, line->line[z]); vu_s(&w, ":1"); }
    vu_s(&w, "}"); return dv_keep(v, &w);
}
/* one question to the engine, which is given no names of files. -> NULL: it is right, or what it says */
static char *dj_ask(Dv *v, const char *table, const char *what, const char *params) {
    WJBuf q = {0}, o = {0}; char e[600] = "", *no = NULL; vu_s(&q, "{\"table\":"); vu_q(&q, table); vu_s(&q, ",\"parameters\":"); vu_s(&q, params); vu_s(&q, ","); vu_s(&q, what); vu_s(&q, "}");
    if (vcol_blocks_at(v->d, 3, (const char *)q.p, q.n, &o, e, sizeof e)) no = dv_dup(v, *e ? e : "the engine refuses it", *e ? strlen(e) : 21);
    else { WJDoc j; wj_init(&j); const int64_t r = wj_parse(&j, o.p, o.n), k = r < 0 ? -1 : vu_get(&j, r, "ok"); if (k >= 0 && j.node[k].t == WJ_FALSE) { char *t = dv_member(v, &j, r, "error"); no = t ? t : dv_dup(v, "the engine refuses it", 21); } wj_free(&j); }
    vt_code = 0; free(q.p); free(o.p); return no;
}
static void dj_formula(DvWalk *w, const char *table, const char *f, int group, const char *params) { WJBuf q = {0}; vu_s(&q, group ? "\"do\":\"check\",\"group\":true,\"formula\":" : "\"do\":\"check\",\"formula\":"); vu_q(&q, f); char *no = dj_ask(w->v, table, dv_keep(w->v, &q), params); if (no) dw_no(w, 1, "%s", no); }
/* [ .. steps, more ]: what they give is asked, no row is read unless a step needs the data to know its columns */
static void dj_steps(DvWalk *w, const char *table, int64_t steps, char *const *rep, const char *more, int64_t formats) {
    WJBuf q = {0}; vu_s(&q, "\"do\":\"sql\",\"steps\":["); int some = 0; DW_EACH(w, steps, x) { if (some++) vu_s(&q, ","); dv_dump(w->j, x, rep, &q); } if (more) { if (some) vu_s(&q, ","); vu_s(&q, more); } vu_s(&q, "]");
    if (formats >= 0) { vu_s(&q, ",\"formats\":"); dv_dump(w->j, (uint64_t)formats, rep, &q); }
    char *no = dj_ask(w->v, table, dv_keep(w->v, &q), dv_inputs(w->v, NULL)); if (no) dw_no(w, 1, "%s", no);
}
static void dj_list(DvWalk *w, WJBuf *q, int64_t l, char *const *rep, int *some, int values) { DW_EACH(w, l, x) { if ((*some)++) vu_s(q, ","); const int text = values && dw_t(w, (int64_t)x) == WJ_STR; if (text) vu_s(q, "{\"column\":"); dv_dump(w->j, x, rep, q); if (text) vu_s(q, "}"); } }
static void dj_chart(DvWalk *w, const char *table, int64_t steps, int64_t c, char *const *rep) {      /* its axes as a group behind the steps, which takes the same keys and values */
    char *kind = dv_member(w->v, w->j, c, "kind"); const int64_t x = vu_get(w->j, c, "x"), y = vu_get(w->j, c, "y"), s = vu_get(w->j, c, "series"), z = vu_get(w->j, c, "size"), cmp = vu_get(w->j, c, "compare"); WJBuf q = {0}; int some = 0; if (!kind) return;
    const int point = !strcmp(kind, "scatter") || !strcmp(kind, "bubble"), box = !strcmp(kind, "box"), hist = !strcmp(kind, "histogram"), kpi = !strcmp(kind, "kpi");
    if (x < 0 && !box && !kpi && !(hist && y >= 0)) { dw_no(w, 1, "'x' is missing"); return; }
    if (y < 0 && !hist) { dw_no(w, 1, "'y' is missing"); return; }
    if (cmp >= 0) { vu_s(&q, "{\"do\":\"filter\",\"where\":"); dv_dump(w->j, (uint64_t)cmp, rep, &q); vu_s(&q, "},"); }
    if (point || box || hist) {                                       /* columns as they are */
        const int64_t l[] = {hist && y >= 0 ? -1 : x, y, s, z}; vu_s(&q, "{\"do\":\"select\",\"columns\":[");
        for (int k = 0; k < 4; k++) DW_EACH(w, l[k], e) { char *n = dw_t(w, (int64_t)e) == WJ_OBJ ? dv_member(w->v, w->j, (int64_t)e, "column") : dw_str(w, (int64_t)e); if (!n) { dw_no(w, 1, "a chart of this kind takes columns as they are"); free(q.p); return; } if (some++) vu_s(&q, ","); vu_q(&q, n); }
        vu_s(&q, "]}");
    } else { vu_s(&q, "{\"do\":\"group\",\"by\":["); if (!kpi) { dj_list(w, &q, x, rep, &some, 0); dj_list(w, &q, s, rep, &some, 0); } vu_s(&q, "],\"values\":["); some = 0; dj_list(w, &q, y, rep, &some, 1); vu_s(&q, "]}"); }
    dj_steps(w, table, steps, rep, dv_keep(w->v, &q), -1);
}
typedef struct { char **rep; uint32_t stops; const char *table; } DvJudge;      /* stops: how many mistakes there were when the block began */
static void dj_see(DvWalk *w, int what, int64_t x) {
    DvJudge *g = (DvJudge *)w->ctx; Dv *v = w->v; char why[400];
    if (what == DW_BLOCK) g->stops = v->stops;
    else if (what == DW_SUMVALUE) {
        const int64_t s = vu_get(w->j, x, "summary"); const DvObj *o = dv_no(&v->f, (uint64_t)w->j->node[s].v.i); char *as = dv_member(v, w->j, x, "name"), *f = o ? dv_whole(v, o, 1, why, sizeof why) : NULL; if (!f) { if (o) dw_no(w, 1, "the summary '%.60s': %s", o->name, why); return; }
        WJBuf b = {0}; vu_s(&b, "{\"formula\":"); vu_q(&b, f); vu_s(&b, ",\"name\":"); vu_q(&b, as ? as : o->name); vu_s(&b, "}"); g->rep[x] = dv_keep(v, &b);
    } else if (what == DW_FORMULA) {
        char *f = dw_str(w, x); if (!w->table || !dv_tab(v, w->table)) return;      /* said already */
        if (w->o->kind == DV_TABLE) { dj_formula(w, w->table, f, 0, "{}"); return; }
        char *all = dv_whole(v, w->o, 1, why, sizeof why); if (!all) dw_no(w, 1, "%s", why); else dj_formula(w, w->table, all, 1, dv_inputs(v, NULL));
    } else if (what == DW_LINE || what == DW_WORDS) {
        char *f = dw_str(w, x); DvToks q; if (what == DW_WORDS) dv_braces(v, f, &q); else if (dv_tokens(v, f, &q, why, sizeof why)) { dw_no(w, 1, "%s", why); return; }
        for (uint32_t k = 0; k < q.n; k++) {
            if (q.t[k].what != DT_NAME) { dw_no(w, 1, "a calculation has no columns: '%.60s' has to be a line above, an input or a summary of its own line", q.t[k].name); return; }
            int above = 0; for (uint32_t z = 0; what == DW_LINE && z < w->nline; z++) above |= !strcasecmp(w->line[z], q.t[k].name);
            if (!above && !dw_value(w, what, q.t[k].name)) { dw_no(w, 1, what == DW_LINE ? "'%.60s' is no line above and no input" : "there is no summary or input '%.60s'", q.t[k].name); return; }
        }
        if (what == DW_LINE && v->ntab) dj_formula(w, v->tab[0].name, f, 0, dv_inputs(v, w));
    } else if (what == DW_END && w->where[0] == 'b' && v->stops == g->stops) {      /* a block whose parts are right: do they fit together? */
        char *kind = dv_member(v, w->j, x, "kind"), *table = dv_member(v, w->j, x, "table"); const int64_t steps = vu_get(w->j, x, "steps"); if (!kind) return;
        if (!strcmp(kind, "chart")) dj_chart(w, table, steps, vu_get(w->j, x, "chart"), g->rep);
        else if (!strcmp(kind, "cross")) { WJBuf q = {0}; int some = 0; vu_s(&q, "{\"do\":\"group\",\"by\":["); dj_list(w, &q, vu_get(w->j, x, "down"), g->rep, &some, 0); dj_list(w, &q, vu_get(w->j, x, "across"), g->rep, &some, 0); vu_s(&q, "],\"values\":["); some = 0; dj_list(w, &q, vu_get(w->j, x, "values"), g->rep, &some, 1); vu_s(&q, "]}"); dj_steps(w, table, steps, g->rep, dv_keep(v, &q), -1); }
        else if (!strcmp(kind, "number") && dw_t(w, vu_get(w->j, x, "compare")) >= 0 && dw_t(w, vu_get(w->j, x, "compare")) != WJ_STR) {
            const DvObj *o = dv_no(&v->f, (uint64_t)w->j->node[vu_get(w->j, x, "summary")].v.i); WJDoc j; wj_init(&j); const int64_t r = wj_parse(&j, (const uint8_t *)o->text, o->ntext); char *t = r < 0 ? NULL : dv_member(v, &j, r, "table"); wj_free(&j);
            WJBuf q = {0}; vu_s(&q, "{\"do\":\"filter\",\"where\":"); dv_dump(w->j, (uint64_t)vu_get(w->j, x, "compare"), g->rep, &q); vu_s(&q, "}"); if (t) dj_steps(w, t, -1, g->rep, dv_keep(v, &q), -1); else free(q.p);
        }
    }
}
/* what is wrong with o goes into v->bad */
static void dv_judge(Dv *v, const DvObj *o) {
    WJDoc j; wj_init(&j); DvWalk w; DvJudge g; memset(&w, 0, sizeof w); memset(&g, 0, sizeof g); w.v = v; w.judge = 1; w.o = o; w.see = dj_see; w.ctx = &g; const uint32_t was = v->stops;
    if (o->kind >= DV_KINDS || o->form != 1) { dw_no(&w, 0, "made by a newer Vcol"); return; }
    if (wj_parse(&j, (const uint8_t *)o->text, o->ntext)) { dw_no(&w, 1, "it is no JSON"); wj_free(&j); return; }
    g.rep = (char **)dv_get(v, (j.nnode + 1) * sizeof *g.rep); dw_go(&w, o, &j); *w.where = 0;
    if (o->kind == DV_SHEET && v->stops == was) {                     /* steps, formats and chart together */
        char *t = dv_member(v, &j, 0, "table"); const int64_t steps = vu_get(&j, 0, "steps"), c = vu_get(&j, 0, "chart"); dj_steps(&w, t, steps, g.rep, NULL, vu_get(&j, 0, "formats")); if (c >= 0 && v->stops == was) dj_chart(&w, t, steps, c, g.rep);
    }
    if (o->kind == DV_INPUT && v->stops == was) {
        const int64_t x = vu_get(&j, 0, "value"), a = vu_get(&j, 0, "min"), z = vu_get(&j, 0, "max"), s = vu_get(&j, 0, "step"), l = vu_get(&j, 0, "values");
        if (l >= 0 && (a >= 0 || z >= 0 || s >= 0)) dw_no(&w, 1, "'values' stands instead of 'min', 'max' and 'step'");
        else if ((a >= 0 || z >= 0) && !dw_num(&w, x)) dw_no(&w, 1, "'value' has to be a number between 'min' and 'max'");
        else if ((a >= 0 && dw_f(&w, x) < dw_f(&w, a)) || (z >= 0 && dw_f(&w, x) > dw_f(&w, z)) || (a >= 0 && z >= 0 && dw_f(&w, a) > dw_f(&w, z))) dw_no(&w, 1, "'value' has to be between 'min' and 'max'");
        else if (s >= 0 && !(dw_f(&w, s) > 0)) dw_no(&w, 1, "'step' has to be above 0");
        else if (l >= 0) { int in = 0; WJBuf p = {0}, q = {0}; wj_dump(&j, (uint64_t)x, 0, &p); DW_EACH(&w, l, e) { q.n = 0; wj_dump(&j, e, 0, &q); in |= p.n == q.n && !memcmp(p.p, q.p, (size_t)p.n); } free(p.p); free(q.p); if (!in) dw_no(&w, 1, "'value' has to be one of 'values'"); }
    }
    wj_free(&j);
}

/* ================================================================ other names */

typedef struct { char **rep; int any, formula; const char *old; char *no; } DvNew;      /* old: of a summary or an input. no: why it cannot be done */
/* the formula with the new names, NULL: nothing in it changes. what: DW_FORMULA of w->table, DW_SFORMULA behind steps, DW_LINE */
static char *dr_formula(DvWalk *w, const char *f, int what) {
    Dv *v = w->v; DvNew *r = (DvNew *)w->ctx; DvToks q, z; char why[300]; WJBuf o = {0}; uint32_t at = 0; int any = 0; const int scope = what == DW_SFORMULA; const char *mine = scope ? w->over : w->table; if (dv_tokens(v, f, &q, why, sizeof why)) return NULL;
    for (uint32_t k = 0; k < q.n; k++) {
        const DvTok *t = &q.t[k]; WJBuf n = {0}; const char *p = f + t->at; const DvObj *val = t->what == DT_NAME ? dw_value(w, what, t->name) : NULL;
        if (val) { if (r && w->sum == val->no) vu_s(&n, w->n1); }
        else if (t->tab) {
            const int here = w->t0 && !strcasecmp(t->tab, w->t0), col = here && w->c0 && !strcasecmp(t->name, w->c0);
            if (here && (col || strcmp(w->t0, w->t1))) { dt_table(&n, w->t1); const char *b = p; if (*b == '\'') { for (b++; *b && (*b != '\'' || b[1] == '\''); b++) if (*b == '\'') b++; if (*b) b++; } else while (bl_wordy((uint8_t)*b)) b++; if (col) dt_col(&n, w->c1, b[0] == '[' && b[1] == '@'); else wjb_put(&n, b, t->len - (uint64_t)(b - p)); }
        } else {
            const char *to = scope ? dw_now(w, t->name) : w->c0 && w->t0 && mine && !strcmp(mine, w->t0) && !strcasecmp(t->name, w->c0) ? w->c1 : NULL;
            if (to) dt_col(&n, to, t->what == DT_COL && p[1] == '@');
            else if (t->what == DT_NAME && w->t0 && strcmp(w->t0, w->t1) && !strcasecmp(t->name, w->t0) && dv_col(dv_tab(v, mine && !strcmp(mine, w->t0) ? w->t1 : mine), t->name) < 0) dt_table(&n, w->t1);
        }
        if (!n.n) continue;
        wjb_put(&o, f + at, t->at - at); wjb_put(&o, n.p, n.n); free(n.p); at = t->at + t->len; any = 1;
    }
    if (!any) { free(o.p); return NULL; }
    vu_s(&o, f + at); char *g = dv_keep(v, &o); if (r) { r->formula = 1; if (dv_tokens(v, g, &z, why, sizeof why) || z.n != q.n) r->no = dv_dup(v, "a formula in it has given this name to something of its own", 59); }      /* LET(x, ..) would catch it */
    return g;
}
static char *dv_formula_to(DvWalk *w, const char *f, int scope) { return w->t0 || w->sum ? dr_formula(w, f, scope ? DW_SFORMULA : DW_FORMULA) : NULL; }
static void dr_put(DvWalk *w, int64_t x, const char *text) { DvNew *r = (DvNew *)w->ctx; r->rep[x] = dv_quoted(w->v, text); r->any = 1; }
static void dr_see(DvWalk *w, int what, int64_t x) {
    DvNew *r = (DvNew *)w->ctx; Dv *v = w->v; if (x < 0 || what == DW_BLOCK || what == DW_CHOICE || what == DW_END || what == DW_ODD || what == DW_SUMVALUE || what <= DW_INPUT) return;
    char *s = dw_str(w, x); const char *to; if (!s) return; const int mine = w->table && w->t0 && !strcmp(w->table, w->t0) && w->c0 && !strcmp(s, w->c0);
    if (what == DW_TABLE) { if (w->t0 && strcmp(w->t0, w->t1) && !strcmp(s, w->t0)) dr_put(w, x, w->t1); }
    else if (what == DW_COL || what == DW_KEYCOL) { if (mine) dr_put(w, x, w->c1); }
    else if (what == DW_SCOL || what == DW_SKEY) { if ((to = dw_now(w, s))) dr_put(w, x, to); }
    else if (what == DW_SSORT) { if ((to = dw_now(w, s))) dr_put(w, x, to); else if (*s == '-' && (to = dw_now(w, s + 1))) { WJBuf b = {0}; vu_s(&b, "-"); vu_s(&b, to); dr_put(w, x, dv_keep(v, &b)); } }
    else if (what == DW_SAME) {
        to = dw_now(w, s); const char *theirs = mine ? w->c1 : s; if (!to) to = s;
        if (!strcmp(to, theirs)) { if (strcmp(to, s)) dr_put(w, x, to); } else { WJBuf b = {0}; vu_s(&b, "["); vu_q(&b, to); vu_s(&b, ","); vu_q(&b, theirs); vu_s(&b, "]"); r->rep[x] = dv_keep(v, &b); r->any = 1; }
    } else if (what == DW_FORMULA || what == DW_SFORMULA || what == DW_LINE) { char *g = dr_formula(w, s, what); if (g) dr_put(w, x, g); }
    else if (what == DW_WORDS) {
        DvToks q; WJBuf o = {0}; uint32_t at = 0; if (!w->sum) return;
        dv_braces(v, s, &q); for (uint32_t k = 0; k < q.n; k++) if (!strcasecmp(q.t[k].name, r->old)) { wjb_put(&o, s + at, q.t[k].at - at); vu_s(&o, w->n1); at = q.t[k].at + q.t[k].len; }
        if (at) { vu_s(&o, s + at); dr_put(w, x, dv_keep(v, &o)); } else free(o.p);
    } else if (what == DW_SETKEY || what == DW_PARAM) { if (w->sum && !strcasecmp(s, r->old)) dr_put(w, x, w->n1); }
    else if (what == DW_COLOUR && w->t0) {
        const size_t n = strlen(w->t0); if (strncmp(s, w->t0, n) || s[n] != '.' || (w->c0 && strcmp(s + n + 1, w->c0))) return;
        WJBuf b = {0}; vu_s(&b, w->t1); vu_s(&b, "."); vu_s(&b, w->c0 ? w->c1 : s + n + 1); dr_put(w, x, dv_keep(v, &b));
    }
}

/* ================================================================ the question */

typedef struct { Dv v; DvFile old; const WJDoc *j; const char *path; char *file, *err; size_t errlen; HdrOf of; int other; WJBuf *out; } DvQ;
#define DQ_NO(q_, ...) vu_fail((q_)->err, (q_)->errlen, __VA_ARGS__)

static void dq_obj(WJBuf *o, const char *lead, uint32_t no, int kind, const char *name) { vu_f(o, "%s\"number\":%u,\"kind\":", lead, no); if (kind < DV_KINDS && kind) vu_q(o, dv_kind[kind]); else vu_f(o, "%d", kind); vu_s(o, ",\"name\":"); vu_q(o, name); }
static char *dq_table(Dv *v, const DvObj *o) { if (o->kind == DV_TABLE) return o->name; WJDoc j; wj_init(&j); const int64_t r = wj_parse(&j, (const uint8_t *)o->text, o->ntext); char *t = r < 0 ? NULL : dv_member(v, &j, r, "table"); wj_free(&j); return t; }
static void dq_bad(Dv *v, WJBuf *o, const char *name) { vu_f(o, ",\"%s\":[", name); for (uint32_t k = 0; k < v->nbad; k++) { const DvBad *b = &v->bad[k]; dq_obj(o, k ? ",{" : "{", b->no, b->kind, b->name); vu_s(o, ",\"why\":"); vu_q(o, b->why); vu_s(o, b->stops ? ",\"stops\":true}" : ",\"stops\":false}"); } vu_s(o, "]"); }
/* what the descriptions of tables say and the data does not (section 7) */
static int dq_missing(Dv *v, const DvObj *o, WJBuf *w, int some) {
    const DvTab *t = dv_tab(v, o->name);
    if (!t) {
        const DvTab *now = NULL; for (uint32_t k = 0; o->tab != VR_NONE && k < v->ntab; k++) if (v->tab[k].no == o->tab) now = &v->tab[k];
        for (uint32_t k = 0; now && k < v->f.n; k++) if (v->f.o[k].kind == DV_TABLE && !strcmp(v->f.o[k].name, now->name)) now = NULL;      /* that one is described already */
        vu_f(w, "%s{\"number\":%u,\"table\":", some++ ? "," : "", o->no); vu_q(w, o->name); if (now) { vu_s(w, ",\"state\":\"renamed\",\"to\":"); vu_q(w, now->name); vu_s(w, "}"); } else vu_s(w, ",\"state\":\"missing\"}");
        return some;
    }
    WJDoc j; wj_init(&j); const int64_t r = wj_parse(&j, (const uint8_t *)o->text, o->ntext), l = r < 0 ? -1 : vu_get(&j, r, "columns"); if (l < 0 || j.node[l].t != WJ_ARR) { wj_free(&j); return some; }
    uint64_t at = (uint64_t)l + 1; const uint64_t n = j.node[l].n; uint8_t *known = (uint8_t *)dv_get(v, t->n + 1ull);
    for (uint64_t k = 0; k < n; k++, at = wj_next(&j, at)) { char *c = j.node[at].t == WJ_ARR && j.node[at].n == 2 ? dv_str(v, &j, (int64_t)at + 1) : NULL; const int z = c ? dv_col(t, c) : -1; if (z >= 0) known[z] = 1; }
    at = (uint64_t)l + 1;
    for (uint64_t k = 0; k < n; k++, at = wj_next(&j, at)) {
        if (j.node[at].t != WJ_ARR || j.node[at].n != 2) continue;
        char *c = dv_str(v, &j, (int64_t)at + 1), *ty = dv_str(v, &j, (int64_t)wj_next(&j, at + 1)); if (!c || !ty) continue;
        const int z = dv_col(t, c); if (z >= 0 && !strcmp(t->type[z], ty)) continue;
        vu_f(w, "%s{\"number\":%u,\"table\":", some++ ? "," : "", o->no); vu_q(w, o->name); vu_s(w, ",\"column\":"); vu_q(w, c);
        if (z >= 0) { vu_s(w, ",\"state\":\"type\",\"was\":"); vu_q(w, ty); vu_s(w, ",\"is\":"); vu_q(w, t->type[z]); vu_s(w, "}"); continue; }
        int one = -1, many = 0; for (uint32_t i = 0; i < t->n; i++) if (!known[i] && !strcmp(t->type[i], ty)) { one = (int)i; many++; }
        vu_s(w, ",\"state\":\"missing\""); if (many == 1) { vu_s(w, ",\"perhaps\":"); vu_q(w, t->col[one]); } vu_s(w, "}");
    }
    wj_free(&j); return some;
}
static int dq_list(DvQ *q, int check) {
    Dv *v = &q->v; WJBuf *o = q->out; int some = 0;
    vu_f(o, "{\"revision\":%llu,\"next\":%llu,\"writable\":%s", VU_U(v->f.rev), VU_U(v->f.next ? v->f.next : 1), v->f.newer ? "false" : "true"); if (q->other) vu_s(o, ",\"other_file\":true"); vu_s(o, ",\"objects\":[");
    uint8_t *yes = (uint8_t *)dv_get(v, v->f.n + 1ull);
    for (uint32_t k = 0; k < v->f.n; k++) { const DvObj *x = &v->f.o[k]; if (!(yes[k] = (uint8_t)dv_seen(v, x, NULL))) continue; char *t = dq_table(v, x); dq_obj(o, some++ ? ",{" : "{", x->no, x->kind, x->name); vu_s(o, ",\"table\":"); if (t) vu_q(o, t); else vu_s(o, "null"); vu_s(o, "}"); }
    vu_s(o, "],\"missing\":["); some = 0; for (uint32_t k = 0; k < v->f.n; k++) if (yes[k] && v->f.o[k].kind == DV_TABLE && v->f.o[k].form == 1) some = dq_missing(v, &v->f.o[k], o, some);
    vu_s(o, "]"); if (check) { for (uint32_t k = 0; k < v->f.n; k++) if (yes[k]) dv_judge(v, &v->f.o[k]); dq_bad(v, o, "problems"); }
    vu_s(o, "}"); return VU_OK;
}
static int dq_get(DvQ *q, int64_t no) {
    Dv *v = &q->v; const DvObj *x = no > 0 ? dv_no(&v->f, (uint64_t)no) : NULL; WJBuf t = {0}; if (!x || !dv_seen(v, x, &t)) { free(t.p); return DQ_NO(q, VU_E_NOTFOUND, "there is no object %lld", (long long)no); }
    char *tab = dq_table(v, x); vu_f(q->out, "{\"revision\":%llu", VU_U(v->f.rev)); dq_obj(q->out, ",", x->no, x->kind, x->name);
    vu_s(q->out, ",\"table\":"); if (tab) vu_q(q->out, tab); else vu_s(q->out, "null"); vu_s(q->out, ",\"text\":"); wjb_put(q->out, t.p, t.n); vu_s(q->out, "}"); free(t.p); return VU_OK;
}
/* new columns of the data come into the descriptions of its tables, and other numbers of the tables. Not while a column is missing there: which one took its place has to be said first */
static void dq_fresh(DvQ *q) {
    Dv *v = &q->v;
    for (uint32_t k = 0; k < v->f.n; k++) {
        DvObj *o = &v->f.o[k]; const DvTab *t = o->kind == DV_TABLE && o->form == 1 ? dv_tab(v, o->name) : NULL; if (!t) continue;
        if (!v->d->plain) o->tab = t->no;
        if (!dv_may(v, o->name, RG_GRANT)) continue;
        WJDoc j; wj_init(&j); const int64_t r = wj_parse(&j, (const uint8_t *)o->text, o->ntext), l = r < 0 ? -1 : vu_get(&j, r, "columns"); int gone = l < 0 || j.node[l].t != WJ_ARR; uint8_t *known = (uint8_t *)dv_get(v, t->n + 1ull); uint32_t have = 0;
        uint64_t at = (uint64_t)l + 1; for (uint64_t i = 0; !gone && i < j.node[l].n; i++, at = wj_next(&j, at)) { char *c = j.node[at].t == WJ_ARR && j.node[at].n == 2 ? dv_str(v, &j, (int64_t)at + 1) : NULL; const int z = c ? dv_col(t, c) : -1; if (z < 0) gone = 1; else if (!known[z]) { known[z] = 1; have++; } }
        if (!gone && have < t->n) {
            char **rep = (char **)dv_get(v, (j.nnode + 1) * sizeof *rep); WJBuf w = {0}, all = {0}; wj_dump(&j, (uint64_t)l, 0, &w); w.n--; int some = j.node[l].n != 0;
            for (uint32_t z = 0; z < t->n; z++) if (!known[z]) { vu_s(&w, some++ ? ",[" : "["); vu_q(&w, t->col[z]); vu_s(&w, ","); vu_q(&w, t->type[z]); vu_s(&w, "]"); }
            vu_s(&w, "]"); rep[l] = dv_keep(v, &w); dv_dump(&j, 0, rep, &all); if (all.n <= DV_TEXT) { o->ntext = (uint32_t)all.n; o->text = dv_keep(v, &all); } else free(all.p);
        }
        wj_free(&j);
    }
}
static int dq_same(const DvObj *a, const DvObj *b) { return a->kind == b->kind && a->nname == b->nname && a->ntext == b->ntext && !memcmp(a->name, b->name, a->nname) && !memcmp(a->text, b->text, a->ntext); }
static int dq_write(DvQ *q) { dq_fresh(q); q->v.f.of = q->of; return dv_save(q->file, &q->v.f, q->err, q->errlen); }
/* the state gets a list of its own; the texts stay those of q->old, and new ones belong to the memory of the question */
static void dq_edit(DvQ *q, uint64_t more) { DvObj *o = (DvObj *)dv_get(&q->v, (q->old.n + more + 1) * sizeof *o); if (q->old.n) memcpy(o, q->old.o, q->old.n * sizeof *o); q->v.f = q->old; q->v.f.o = o; if (!q->v.f.next) q->v.f.next = 1; }

static int dq_save(DvQ *q, int64_t l) {
    const WJDoc *j = q->j; Dv *v = &q->v; if (l >= 0 && j->node[l].t != WJ_ARR) return DQ_NO(q, VU_E_ARG, "'objects' is a list");
    const uint64_t n = l < 0 ? 0 : j->node[l].n; if (n > DV_OBJECTS) return DQ_NO(q, VU_E_LIMIT, "at most %u objects belong to one file", DV_OBJECTS);
    dq_edit(q, n); DvFile *f = &v->f; uint32_t *no = (uint32_t *)dv_get(v, (n + 1) * sizeof *no); uint8_t *changed = (uint8_t *)dv_get(v, n + 1); uint64_t at = (uint64_t)l + 1; int rc = VU_OK, any = q->other; char *e = NULL;
    static const char *const known[] = {"number", "kind", "name", "text", "table"};
    for (uint64_t k = 0; k < n; k++, at = wj_next(j, at)) {
        const int64_t x = (int64_t)at; if (j->node[x].t != WJ_OBJ) return DQ_NO(q, VU_E_ARG, "an object to save is {\"number\", \"kind\", \"name\", \"text\"}");
        uint64_t m = at + 1; for (uint64_t i = 0; i < j->node[x].n; i += 2, m = wj_next(j, wj_next(j, m))) { int hit = 0; for (size_t z = 0; z < 5; z++) hit |= sh_same(j, m, known[z]); if (!hit) return DQ_NO(q, VU_E_ARG, "'%.*s' is not known here", (int)(j->node[m].v.s.b > 60 ? 60 : j->node[m].v.s.b), (const char *)j->text + j->node[m].v.s.a); }
        const int64_t nn = vu_get(j, x, "number"), t = vu_get(j, x, "text"), kn = vu_get(j, x, "kind"), nm = vu_get(j, x, "name"); char *kind = dv_member(v, j, x, "kind"), *name = dv_member(v, j, x, "name");
        if (nn < 0 || j->node[nn].t != WJ_INT || j->node[nn].v.i < 0 || j->node[nn].v.i >= VR_NONE) return DQ_NO(q, VU_E_ARG, "'number' is the number of the object, 0 for a new one");
        if (t < 0 || j->node[t].t != WJ_OBJ) return DQ_NO(q, VU_E_ARG, "'text' of an object is a JSON object");
        if ((kn >= 0 && !kind) || (nm >= 0 && (!name || strlen(name) != j->node[nm].v.s.b))) return DQ_NO(q, VU_E_ARG, "'kind' and 'name' are texts without zero bytes");
        int is = 0; for (int z = 1; kind && z < DV_KINDS; z++) if (!strcmp(dv_kind[z], kind)) is = z;
        if (kind && !is) return DQ_NO(q, VU_E_ARG, "there is no kind '%.40s': dataset, table, link, summary, input, sheet or page", kind);
        DvObj *o; const uint64_t number = (uint64_t)j->node[nn].v.i;
        if (number) {
            if (!(o = dv_no(f, number)) || !dv_seen(v, o, NULL)) return DQ_NO(q, VU_E_NOTFOUND, "there is no object %llu", VU_U(number));
            for (uint64_t z = 0; z < k; z++) if (no[z] == number) return DQ_NO(q, VU_E_ARG, "the object %llu is there twice", VU_U(number));
            if (is && is != o->kind) return DQ_NO(q, VU_E_ARG, "the object %llu is a %s: that stays so", VU_U(number), dv_kind[o->kind]);
            if (name && strcmp(name, o->name) && (dv_named(o->kind) || o->kind == DV_TABLE || o->kind == DV_DATASET)) return DQ_NO(q, VU_E_ARG, "'%.60s' gets another name with {\"do\": \"rename\"}: others may name it", o->name);
        } else {
            if (!is || !name) return DQ_NO(q, VU_E_ARG, "a new object needs 'kind' and 'name'");
            if (f->next >= VR_NONE) return DQ_NO(q, VU_E_LIMIT, "no more numbers are left for new objects");
            o = &f->o[f->n++]; memset(o, 0, sizeof *o); o->kind = (uint8_t)is; o->form = 1; o->tab = VR_NONE; o->no = (uint32_t)f->next++;
        }
        const DvObj was = *o; WJBuf w = {0}; wj_dump(j, (uint64_t)t, 0, &w); if (w.n > DV_TEXT) { free(w.p); return DQ_NO(q, VU_E_LIMIT, "the text of an object can have 1 MiB"); }
        o->ntext = (uint32_t)w.n; o->text = dv_keep(v, &w); if (name) { const size_t z = strlen(name); if (!z || z > 1000 || !wj_utf8((const uint8_t *)name, z)) return DQ_NO(q, VU_E_ARG, "a name has 1 to 1000 bytes of UTF-8"); o->name = name; o->nname = (uint32_t)z; }
        if (dv_named(o->kind) && !dv_name_ok(o->name)) return DQ_NO(q, VU_E_ARG, "'%.60s' can be no name of a %s: letters, digits, _ and ., not a digit first, at most 100 bytes. What people read is its 'title'", o->name, dv_kind[o->kind]);
        if (o->kind == DV_DATASET && strcmp(o->name, "dataset")) return DQ_NO(q, VU_E_ARG, "the object of this kind is named 'dataset'");
        for (uint32_t z = 0; z < f->n; z++) { const DvObj *y = &f->o[z]; if (y != o && (dv_named(o->kind) ? dv_named(y->kind) && !strcasecmp(y->name, o->name) : y->kind == o->kind && !strcmp(y->name, o->name))) return DQ_NO(q, VU_E_EXISTS, "the name '%.60s' is taken already (%s)", y->name, dv_kind[y->kind]); }
        no[k] = o->no; if (!number || !dq_same(&was, o)) changed[k] = 1, any = 1;
        if (!number && dv_named(o->kind)) { DvFile now = *f; *f = q->old; const DvObj *b = dv_bare(v, o->name); *f = now; if (b) return DQ_NO(q, VU_E_EXISTS, "a formula of the %s '%.60s' means a column by '%.60s': write it as [%.60s] there first, or take another name", dv_kind[b->kind], b->name, o->name, o->name); }
    }
    for (uint32_t k = 0; !rc && k < n; k++) {                         /* rights: before the change and after it */
        if (!changed[k]) continue;
        const DvObj *o = dv_no(f, no[k]), *b = dv_no(&q->old, no[k]); if (b) { DvFile now = *f; *f = q->old; rc = dv_own(v, b, q->err, q->errlen); *f = now; } if (!rc) rc = dv_own(v, o, q->err, q->errlen);
        if (!rc) dv_judge(v, o);
    }
    if (rc) return rc;
    for (uint32_t k = 0; k < f->n; k++) {                             /* summaries that name a changed one: still not in a circle, and of one table */
        const DvObj *o = &f->o[k]; int is = 0; char why[400], why2[400]; if (o->kind != DV_SUMMARY || o->form != 1) continue;
        for (uint64_t z = 0; z < n; z++) is |= no[z] == o->no;
        if (is || dv_whole(v, o, 1, why, sizeof why)) continue;
        DvFile now = *f; *f = q->old; const int fine = dv_whole(v, o, 1, why2, sizeof why2) != NULL; *f = now; if (fine) return DQ_NO(q, VU_E_ARG, "with this change the summary '%.60s' would be wrong: %s", o->name, why);
    }
    for (uint32_t k = 0; k < v->nbad && !e; k++) if (v->bad[k].stops) return DQ_NO(q, VU_E_ARG, "%s '%.60s': %s", dv_kind[v->bad[k].kind], v->bad[k].name, v->bad[k].why);
    if (any && (rc = dq_write(q))) return rc;
    vu_f(q->out, "{\"revision\":%llu,\"numbers\":[", VU_U(v->f.rev)); for (uint64_t k = 0; k < n; k++) vu_f(q->out, k ? ",%u" : "%u", no[k]); vu_s(q->out, "]"); dq_bad(v, q->out, "reported"); vu_s(q->out, "}"); return VU_OK;
}
static int dq_drop(DvQ *q, int64_t l, int anyway) {
    const WJDoc *j = q->j; Dv *v = &q->v; int rc = VU_OK; if (l < 0 || j->node[l].t != WJ_ARR || !j->node[l].n || j->node[l].n > DV_OBJECTS) return DQ_NO(q, VU_E_ARG, "'numbers' is a list of numbers");
    const uint32_t n = (uint32_t)j->node[l].n; uint32_t *no = (uint32_t *)dv_get(v, (n + 1ull) * sizeof *no), left = 0; uint64_t at = (uint64_t)l + 1; WJBuf say = {0};
    for (uint32_t k = 0; k < n; k++, at = wj_next(j, at)) {
        const DvObj *o = j->node[at].t == WJ_INT && j->node[at].v.i > 0 ? dv_no(&v->f, (uint64_t)j->node[at].v.i) : NULL; if (!o || !dv_seen(v, o, NULL)) return DQ_NO(q, VU_E_NOTFOUND, "an object that is to go is not there");
        no[k] = o->no; if ((rc = dv_own(v, o, q->err, q->errlen))) return rc;
    }
    for (uint32_t k = 0; !anyway && k < v->f.n; k++) {
        const DvObj *o = &v->f.o[k]; int goes = 0; for (uint32_t z = 0; z < n; z++) goes |= no[z] == o->no;
        if (goes || !dv_names(v, o, no, n)) continue;
        if (dv_seen(v, o, NULL)) vu_f(&say, "%s%s %u '%.60s'", say.n ? ", " : "", dv_kind[o->kind], o->no, o->name); else vu_f(&say, "%sone that you may not read", say.n ? ", " : "");
    }
    if (say.n) { wjb_put(&say, "", 1); rc = DQ_NO(q, VU_E_CONFLICT, "still named by %s. 'anyway' takes it away all the same", (const char *)say.p); free(say.p); return rc; }
    dq_edit(q, 0); for (uint32_t k = 0; k < v->f.n; k++) { int goes = 0; for (uint32_t z = 0; z < n; z++) goes |= no[z] == v->f.o[k].no; if (!goes) v->f.o[left++] = v->f.o[k]; } v->f.n = left;
    if ((rc = dq_write(q))) return rc;
    vu_f(q->out, "{\"revision\":%llu}", VU_U(v->f.rev)); return VU_OK;
}
static int dq_uses(DvQ *q, int64_t no) {
    Dv *v = &q->v; const DvObj *x = no > 0 ? dv_no(&v->f, (uint64_t)no) : NULL; int some = 0; if (!x || !dv_seen(v, x, NULL)) return DQ_NO(q, VU_E_NOTFOUND, "there is no object %lld", (long long)no);
    const uint32_t one = x->no; vu_f(q->out, "{\"revision\":%llu,\"uses\":[", VU_U(v->f.rev));
    for (uint32_t k = 0; k < v->f.n; k++) { const DvObj *o = &v->f.o[k]; if (o->no == one || !dv_names(v, o, &one, 1) || !dv_seen(v, o, NULL)) continue; dq_obj(q->out, some++ ? ",{" : "{", o->no, o->kind, o->name); vu_s(q->out, "}"); }
    vu_s(q->out, "]}"); return VU_OK;
}
static int dq_rename(DvQ *q, int64_t no, char *table, char *column, char *to) {
    Dv *v = &q->v; DvWalk w; DvNew r; int rc = VU_OK, some = 0; memset(&w, 0, sizeof w); memset(&r, 0, sizeof r); w.v = v; w.see = dr_see; w.ctx = &r; const DvObj *x = NULL;
    if (!to || !*to || strlen(to) > 1000 || !wj_utf8((const uint8_t *)to, strlen(to))) return DQ_NO(q, VU_E_ARG, "'to' is the new name, 1 to 1000 bytes of UTF-8");
    if ((no > 0) == (table != NULL) || (column && !table)) return DQ_NO(q, VU_E_ARG, "'number' says which object, or 'table' (and 'column') which table");
    if (!table) {
        if (!(x = dv_no(&v->f, (uint64_t)no)) || !dv_seen(v, x, NULL)) return DQ_NO(q, VU_E_NOTFOUND, "there is no object %lld", (long long)no);
        if (x->kind == DV_TABLE) return DQ_NO(q, VU_E_ARG, "a table is renamed in the data first, then here with 'table' and 'to'");
        if (x->kind == DV_DATASET) return DQ_NO(q, VU_E_ARG, "the name of this object is fixed: what people read is its 'title'");
        for (uint32_t k = 0; k < v->f.n; k++) { const DvObj *y = &v->f.o[k]; if (y != x && (dv_named(x->kind) ? dv_named(y->kind) && !strcasecmp(y->name, to) : y->kind == x->kind && !strcmp(y->name, to))) return DQ_NO(q, VU_E_EXISTS, "the name '%.60s' is taken already (%s)", y->name, dv_kind[y->kind]); }
        if (dv_named(x->kind)) {
            if (!dv_name_ok(to)) return DQ_NO(q, VU_E_ARG, "'%.60s' can be no name of a %s: letters, digits, _ and ., not a digit first, at most 100 bytes", to, dv_kind[x->kind]);
            const DvObj *b = strcasecmp(to, x->name) ? dv_bare(v, to) : NULL; if (b) return DQ_NO(q, VU_E_EXISTS, "a formula of the %s '%.60s' means a column by '%.60s': write it as [%.60s] there first, or take another name", dv_kind[b->kind], b->name, to, to);
            w.sum = x->no; w.n1 = to; r.old = x->name;
        }
        no = x->no;
    } else {
        const DvTab *t = dv_tab(v, column ? table : to); if (!t) return DQ_NO(q, VU_E_NOTFOUND, "the data has no table '%.60s': it gets its new name there first", column ? table : to);
        if (column && dv_col(t, to) < 0) return DQ_NO(q, VU_E_NOTFOUND, "the table '%.60s' has no column '%.60s': it gets its new name there first", table, to);
        if (column ? dv_col(t, column) >= 0 : dv_tab(v, table) != NULL) return DQ_NO(q, VU_E_CONFLICT, "the data still has '%.60s'", column ? column : table);
        for (uint32_t k = 0; !column && k < v->f.n; k++) if (v->f.o[k].kind == DV_TABLE && !strcmp(v->f.o[k].name, to)) return DQ_NO(q, VU_E_EXISTS, "the table '%.60s' is described already", to);
        w.t0 = table; w.t1 = column ? table : to; w.c0 = column; w.c1 = column ? to : NULL;
    }
    dq_edit(q, 0); uint8_t *hit = (uint8_t *)dv_get(v, v->f.n + 1ull); DvObj *next = (DvObj *)dv_get(v, (v->f.n + 1ull) * sizeof *next); if (v->f.n) memcpy(next, v->f.o, v->f.n * sizeof *next);
    for (uint32_t k = 0; k < v->f.n && !rc; k++) {                    /* all are read with the old names: the new ones wait in next */
        const DvObj *o = &v->f.o[k]; DvObj *n = &next[k]; WJDoc j; wj_init(&j); if (wj_parse(&j, (const uint8_t *)o->text, o->ntext)) { wj_free(&j); continue; }
        r.rep = (char **)dv_get(v, (j.nnode + 1) * sizeof *r.rep); r.any = r.formula = 0; r.no = NULL; dw_go(&w, o, &j);
        if (r.any) { WJBuf b = {0}; dv_dump(&j, 0, r.rep, &b); if (b.n > DV_TEXT) { free(b.p); rc = DQ_NO(q, VU_E_LIMIT, "the text of the %s '%.60s' would be larger than 1 MiB", dv_kind[o->kind], o->name); } else { n->ntext = (uint32_t)b.n; n->text = dv_keep(v, &b); } hit[k] = r.formula ? 3 : 1; }
        if (r.no && !rc) rc = DQ_NO(q, VU_E_EXISTS, "%s '%.60s': %s", dv_kind[o->kind], o->name, r.no);
        if ((x && o->no == (uint32_t)no) || (!column && table && o->kind == DV_TABLE && !strcmp(o->name, table))) { n->name = to; n->nname = (uint32_t)strlen(to); hit[k] |= 1; }
        wj_free(&j);
        if (!rc && hit[k]) rc = dv_own(v, o, q->err, q->errlen);
    }
    if (rc) return rc;
    v->f.o = next; int any = 0; for (uint32_t k = 0; k < v->f.n; k++) any |= hit[k] && !dq_same(&next[k], &q->old.o[k]);
    for (uint32_t k = 0; k < v->f.n; k++) if (hit[k] && (rc = dv_own(v, &next[k], q->err, q->errlen))) return rc;
    if (any && (rc = dq_write(q))) return rc;
    vu_f(q->out, "{\"revision\":%llu,\"changed\":[", VU_U(v->f.rev)); for (uint32_t k = 0; k < v->f.n; k++) if (hit[k]) { dq_obj(q->out, some++ ? ",{" : "{", next[k].no, next[k].kind, next[k].name); vu_s(q->out, hit[k] & 2 ? ",\"formula\":true}" : ",\"formula\":false}"); }
    vu_s(q->out, "]}"); return VU_OK;
}

#include "run.c"

/* a file that only its owner can read gets no descriptions that everybody can read */
static int dv_closed(const char *path, char *err, size_t errlen) {
    VHead h; if (vfi_protected(path, NULL) == 1 || (hdr_head(path, &h) > 0 && h.flags & VCOL_F_ENC)) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: it is encrypted, and summaries and pages beside it would not be", path);
    vt_code = 0; return VU_OK;
}
static int dq_go(DvQ *q, int guard) {
    static const char *const doing[] = {"list", "get", "uses", "save", "drop", "rename", "run"}, *const known[] = {"do check", "do number", "do number", "do revision objects belongs", "do revision numbers anyway belongs", "do revision number table column to belongs", "do page block sheet text choices inputs marks start count"};
    const WJDoc *j = q->j; Dv *v = &q->v; Vdb *d = v->d; char *w = dv_member(v, j, 0, "do"); int k = 0, rc; while (w && k < 7 && strcmp(doing[k], w)) k++;
    if (!w || k == 7) return DQ_NO(q, VU_E_ARG, "'do' is list, get, uses, save, drop, rename or run");
    uint64_t at = 1; for (uint64_t z = 0; z < j->node[0].n; z += 2, at = wj_next(j, wj_next(j, at))) { const char *t = (const char *)j->text + j->node[at].v.s.a; const uint64_t n = j->node[at].v.s.b; int hit = 0; for (const char *p = known[k]; *p;) { const char *e = strchr(p, ' '); const size_t m = e ? (size_t)(e - p) : strlen(p); hit |= m == n && !memcmp(p, t, m); p += m + (e != NULL); } if (!hit) return DQ_NO(q, VU_E_ARG, "'%.*s' is not known here", (int)(n > 60 ? 60 : n), t); }
    const int64_t rev = vu_get(j, 0, "revision"), no = vu_get(j, 0, "number"), check = vu_get(j, 0, "check"), belongs = vu_get(j, 0, "belongs"), any = vu_get(j, 0, "anyway"); const int change = k > 2 && k < 6; static const char *const names[] = {"table", "column", "to"}; char *name[3];
    for (int z = 0; z < 3; z++) { const int64_t x = vu_get(j, 0, names[z]); if (!(name[z] = dv_str(v, j, x)) ? x >= 0 : strlen(name[z]) != j->node[x].v.s.b) return DQ_NO(q, VU_E_ARG, "'%s' is a text without zero bytes", names[z]); }
    if (no >= 0 && (j->node[no].t != WJ_INT || j->node[no].v.i < 1)) return DQ_NO(q, VU_E_ARG, "'number' is the number of an object");
    if ((k == 1 || k == 2) && no < 0) return DQ_NO(q, VU_E_ARG, "'number' is missing");
    if (change && (rev < 0 || j->node[rev].t != WJ_INT || j->node[rev].v.i < 0)) return DQ_NO(q, VU_E_ARG, "'revision' is missing: that of the state that was looked at, 0 when there was none");
    if (change && ((guard & 2) || qv_shut(d))) return DQ_NO(q, VU_E_PERM, "nothing may be changed here");
    if (change && d->in) return DQ_NO(q, VU_E_UNSUPPORTED, "summaries and pages are not changed inside a transaction");
    if (change && may_go(d->file, VCOL_MAY_WRITE, q->err, q->errlen)) return VU_E_PERM;
    if (change && !d->plain && (rc = vrep_may_write(d->file, q->err, q->errlen))) return rc;      /* a replica gets them from the primary */
    if ((rc = dv_closed(d->file, q->err, q->errlen)) || (rc = rg_need(d, NULL, NULL, RG_ANY, q->err, q->errlen))) return rc;
    W5Lock l = {-1, -1}; q->file = dv_path(d->file); char *was = NULL;
    if (change && (rc = vcf_lock(q->file, &l, q->err, q->errlen))) { free(q->file); return rc; }
    if (!d->plain) rc = qv_of(d, &q->of, q->err, q->errlen); else hdr_of_path(d->file, &q->of);      /* behind the lock: a copy has its own uid only now */
    V9Stat st; if (!rc && change && v9_stat(d->file, &st)) rc = vu_fail(q->err, q->errlen, VU_E_CONFLICT, "%s: it got another name meanwhile, or is gone", d->file);      /* nothing is left where nobody looks for it */
    if (!rc && !(rc = dv_read(q->file, change, &q->old, q->err, q->errlen))) {
        static const uint8_t zero[16]; v->f = q->old; const int fits = !q->old.have || d->plain || !memcmp(q->old.of.id, zero, 16) ? 1 : qv_fits(d, &q->old.of, q->err, q->errlen); if (fits < 0) rc = fits; q->other = !fits;
        for (uint32_t z = 0; z < v->f.n; z++) if (v->f.o[z].kind == DV_DATASET && v->f.o[z].form == 1 && !d->plain) {      /* it says which database it is about */
            WJDoc i; wj_init(&i); const int64_t r = wj_parse(&i, (const uint8_t *)v->f.o[z].text, v->f.o[z].ntext); char *db = r < 0 ? NULL : dv_member(v, &i, r, "database"); wj_free(&i);
            if (db && (!d->use || strcmp(db, d->use))) { was = v9_strdup(d->use ? d->use : ""); rc = vdb_use(d, db, q->err, q->errlen); }
        }
        if (!rc && change) {
            if ((uint64_t)j->node[rev].v.i != v->f.rev) rc = DQ_NO(q, VU_E_CONFLICT, "the summaries and pages were changed meanwhile: they are at revision %llu, not %lld", VU_U(v->f.rev), (long long)j->node[rev].v.i);
            else if (v->f.newer) rc = DQ_NO(q, VU_E_UNSUPPORTED, "%s: made by a newer Vcol, it can be read here and not be changed", q->file);
            else if (q->other && !(belongs >= 0 && j->node[belongs].t == WJ_TRUE)) rc = DQ_NO(q, VU_E_UNSUPPORTED, "%s was made for another data file: 'belongs' says that it is about this one", q->file);
        }
        if (!rc) rc = dv_tabs(v, q->err, q->errlen);
        char e[300]; if (!rc) { v->all = !rg_need(d, d->use, NULL, RG_SELECT, e, sizeof e); vt_code = 0; }
        if (!rc) rc = k == 0 ? dq_list(q, check >= 0 && j->node[check].t == WJ_TRUE) : k == 1 ? dq_get(q, j->node[no].v.i) : k == 2 ? dq_uses(q, j->node[no].v.i) : k == 3 ? dq_save(q, vu_get(j, 0, "objects")) : k == 4 ? dq_drop(q, vu_get(j, 0, "numbers"), any >= 0 && j->node[any].t == WJ_TRUE)
            : k == 6 ? dq_run(q, vu_get(j, 0, "page"), vu_get(j, 0, "block"), vu_get(j, 0, "sheet"), vu_get(j, 0, "text"), vu_get(j, 0, "choices"), vu_get(j, 0, "inputs"), vu_get(j, 0, "marks"), vu_get(j, 0, "start"), vu_get(j, 0, "count"))
            : dq_rename(q, no < 0 ? 0 : j->node[no].v.i, name[0], name[1], name[2]);
        if (was && *was) { char x[300]; (void)vdb_use(d, was, x, sizeof x); }
        free(was);
    }
    if (change) w5box_unlock(&l);
    dv_free(&q->old); free(q->file); return rc;
}
int vcol_dataset_at(Vdb *d, int guard, const char *ask, WJBuf *out, char *err, size_t errlen) {
    VD_BEGIN(d); if (!ask || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    const uint64_t n = strnlen(ask, DV_ROOM * 2ull + 1), was = out->n; if (n > DV_ROOM * 2ull) return vu_fail(err, errlen, VU_E_LIMIT, "a question about summaries and pages can have 40 MiB");
    WJDoc j; DvQ q; wj_init(&j); memset(&q, 0, sizeof q); q.v.d = d; q.j = &j; q.out = out; q.err = err; q.errlen = errlen; int rc;
    if (wj_parse(&j, (const uint8_t *)ask, n) || j.node[0].t != WJ_OBJ) rc = vu_fail(err, errlen, VU_E_ARG, "a JSON object with 'do' was expected"); else rc = dq_go(&q, guard);
    if (rc) out->n = was; else if (err && errlen) *err = 0;
    dv_end(&q.v); wj_free(&j); vt_code = 0; return rc > 0 ? VU_E_OTHER : rc;
}
int vcol_dataset(const char *path, const char *ask, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; Vdb *d = NULL; VdbOpt o; char x[300]; if (!path || !ask || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    int rc = dv_closed(path, err, errlen); if (rc) return rc;
    memset(&o, 0, sizeof o); o.read_only = 1; if ((rc = vdb_open(path, &o, &d, err, errlen))) return rc;
    rc = vcol_dataset_at(d, 0, ask, out, err, errlen); (void)vdb_close(d, x, sizeof x); return rc;
}
