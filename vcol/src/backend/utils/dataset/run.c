/* run.c: {"do": "run"}: the data of a block of a page. Summaries, links, choices, inputs and marks become requests to the engine (utils/blocks/blocks.c) here, never in the page that shows them: SPEC-DVCOL 6.
 * Part of dataset.c. The engine gets no names of files, and asks with the rights of whoever asks */

typedef struct { const char *t0, *c0, *t1, *c1; int key; } DrLink;    /* each row of t0 has at most one in t1, where c1 equals c0. key: the database itself says so */
typedef struct { uint32_t id; const char *table, *col, *kind, *name; char *when, *prev, *why; int blank, mark, reached; } DrPick;      /* when: the condition, NULL: nothing is chosen. prev: that of the period before. mark: 1 filter, 2 part */
typedef struct { DvQ *q; Dv *v; char *params; DrLink *l; uint32_t nl; DrPick *p; uint32_t np; int links; char why[600]; } DvRun;
typedef struct { WJDoc j; char **rep; DvRun *r; int bad; } DrObj;     /* an object, with summaries as the engine takes them in rep */

#define DR_BAD(r_, ...) vu_fail((r_)->q->err, (r_)->q->errlen, __VA_ARGS__)

/* {"summary": 5} -> {"formula", "name"}; table: over which rows. NULL: said */
static char *dr_sum(DvRun *r, uint64_t no, const char *as, char **table) {
    Dv *v = r->v; const DvObj *o = dv_no(&v->f, no); char why[400]; WJBuf b = {0};
    if (!o || o->kind != DV_SUMMARY || o->form != 1 || !dv_seen(v, o, NULL)) { DR_BAD(r, VU_E_NOTFOUND, "there is no summary %llu", VU_U(no)); return NULL; }
    char *f = dv_whole(v, o, 1, why, sizeof why); if (!f) { DR_BAD(r, VU_E_ARG, "the summary '%.60s': %s", o->name, why); return NULL; }
    if (table) *table = dq_table(v, o);
    vu_s(&b, "{\"formula\":"); vu_q(&b, f); vu_s(&b, ",\"name\":"); vu_q(&b, as ? as : o->name); vu_s(&b, "}"); return dv_keep(v, &b);
}
static void dr_take(DvWalk *w, int what, int64_t x) {
    DrObj *o = (DrObj *)w->ctx; if (what != DW_SUMVALUE || o->bad) return;
    const int64_t s = vu_get(w->j, x, "summary"); if (dw_t(w, s) != WJ_INT || !(o->rep[x] = dr_sum(o->r, (uint64_t)w->j->node[s].v.i, dv_member(w->v, w->j, x, "name"), NULL))) o->bad = 1;
}
static int dr_open(DvRun *r, const DvObj *o, DrObj *out) {            /* only what may be seen of it */
    WJBuf t = {0}; memset(out, 0, sizeof *out); wj_init(&out->j); out->r = r;
    if (!dv_seen(r->v, o, &t)) { free(t.p); return DR_BAD(r, VU_E_NOTFOUND, "there is no object %u", o->no); }
    wjb_put(&t, "", 1); const uint64_t n = t.n - 1; char *text = dv_keep(r->v, &t);      /* it stays: the nodes point into it */
    if (wj_parse(&out->j, (const uint8_t *)text, n)) return DR_BAD(r, VU_E_CORRUPT, "the object %u is no JSON", o->no);
    out->rep = (char **)dv_get(r->v, (out->j.nnode + 1) * sizeof *out->rep);
    DvWalk w; memset(&w, 0, sizeof w); w.v = r->v; w.see = dr_take; w.ctx = out; dw_go(&w, o, &out->j);
    return out->bad ? vu_classify(0, r->q->err) : VU_OK;
}

/* ================================================================ inputs */

static int dr_inputs(DvRun *r, int64_t given) {
    Dv *v = r->v; const WJDoc *g = r->q->j; WJBuf w = {0}; int some = 0, rc = VU_OK; uint32_t used = 0;
    if (given >= 0 && g->node[given].t != WJ_OBJ) return DR_BAD(r, VU_E_ARG, "'inputs' is an object: name -> value");
    vu_s(&w, "{");
    for (uint32_t k = 0; k < v->f.n && !rc; k++) {
        const DvObj *o = &v->f.o[k]; if (o->kind != DV_INPUT || o->form != 1) continue;
        WJDoc j; wj_init(&j); int64_t x = -1; const int64_t top = wj_parse(&j, (const uint8_t *)o->text, o->ntext), old = top < 0 ? -1 : vu_get(&j, top, "value"); const WJDoc *from = &j;
        if (given >= 0) { uint64_t at = (uint64_t)given + 1; for (uint64_t z = 0; z < g->node[given].n; z += 2) { const uint64_t val = wj_next(g, at); if (g->node[at].v.s.b == o->nname && !strncasecmp((const char *)g->text + g->node[at].v.s.a, o->name, o->nname)) { x = (int64_t)val; from = g; used++; } at = wj_next(g, val); } }
        if (x < 0) x = old;
        if (x >= 0 && old >= 0) {
            DvWalk a, b; memset(&a, 0, sizeof a); memset(&b, 0, sizeof b); a.v = b.v = v; a.j = from; b.j = &j;
            const int64_t lo = vu_get(&j, top, "min"), hi = vu_get(&j, top, "max"), l = vu_get(&j, top, "values");
            if (!dw_plain(&a, x) || dw_num(&a, x) != dw_num(&b, old) || dw_yes(&a, x) != dw_yes(&b, old)) rc = DR_BAD(r, VU_E_ARG, "the input '%.60s' takes %s", o->name, dw_num(&b, old) ? "a number" : dw_yes(&b, old) ? "true or false" : "a text");
            else if (dw_num(&a, x) && ((dw_num(&b, lo) && dw_f(&a, x) < dw_f(&b, lo)) || (dw_num(&b, hi) && dw_f(&a, x) > dw_f(&b, hi)))) rc = DR_BAD(r, VU_E_ARG, "the input '%.60s' is outside of 'min' and 'max'", o->name);
            else {
                WJBuf p = {0}, q = {0}; wj_dump(from, (uint64_t)x, 0, &p);
                if (l >= 0) { int in = 0; DW_EACH(&b, l, e) { q.n = 0; wj_dump(&j, e, 0, &q); in |= (p.n == q.n && !memcmp(p.p, q.p, (size_t)p.n)) || (dw_num(&a, x) && dw_num(&b, (int64_t)e) && dw_f(&a, x) == dw_f(&b, (int64_t)e)); } if (!in) rc = DR_BAD(r, VU_E_ARG, "the input '%.60s' is none of its values", o->name); }
                if (some++) vu_s(&w, ",");
                vu_q(&w, o->name); vu_s(&w, ":"); wjb_put(&w, p.p, p.n); free(p.p); free(q.p);
            }
        }
        wj_free(&j);
    }
    if (!rc && given >= 0 && used != g->node[given].n / 2) rc = DR_BAD(r, VU_E_ARG, "'inputs' names one that is not there, or one twice");
    vu_s(&w, "}"); r->params = dv_keep(v, &w); return rc;
}

/* ================================================================ links */

static void dr_link(DvRun *r, const char *t0, const char *c0, const char *t1, const char *c1, int key) {
    if (!t0 || !c0 || !t1 || !c1) return;
    for (uint32_t k = 0; k < r->nl; k++) if (!strcmp(r->l[k].t0, t0) && !strcmp(r->l[k].c0, c0) && (r->l[k].key || !strcmp(r->l[k].t1, t1))) return;      /* known; and what the database says counts */
    if (!(r->nl % 64)) { DrLink *l = (DrLink *)dv_get(r->v, (r->nl + 64ull) * sizeof *l); if (r->nl) memcpy(l, r->l, r->nl * sizeof *l); r->l = l; }
    r->l[r->nl++] = (DrLink){t0, c0, t1, c1, key};
}
static void dr_links(DvRun *r) {
    Dv *v = r->v; char e[300]; if (r->links) return;
    r->links = 1;
    for (uint32_t k = 0; k < v->ntab && !v->d->plain; k++) {
        VdbBlock b; memset(&b, 0, sizeof b); if (vdb_block(v->d, v->tab[k].name, &b, e, sizeof e)) continue;      /* no right to see it: then no way goes over it */
        WJDoc j; wj_init(&j); DvWalk w; memset(&w, 0, sizeof w); w.v = v; w.j = &j;
        if (b.body && !wj_parse(&j, (const uint8_t *)b.body, b.len) && j.node[0].t == WJ_OBJ) {
            const int64_t f = vu_get(&j, 0, "foreign"); DW_EACH(&w, f, x) {
                const int64_t c = vu_get(&j, (int64_t)x, "columns"), t = vu_get(&j, (int64_t)x, "table"), to = vu_get(&j, (int64_t)x, "to"); const char *other = dv_str(v, &j, t);
                if (dw_t(&w, t) == WJ_INT) for (uint32_t z = 0; z < v->ntab; z++) if ((int64_t)v->tab[z].no == j.node[t].v.i) other = v->tab[z].name;
                if (dw_t(&w, c) == WJ_ARR && j.node[c].n == 1 && dw_t(&w, to) == WJ_ARR && j.node[to].n == 1) dr_link(r, v->tab[k].name, dv_str(v, &j, c + 1), other, dv_str(v, &j, to + 1), 1);
            }
        }
        wj_free(&j); vdb_block_free(&b);
    }
    vt_code = 0;
    for (uint32_t k = 0; k < v->f.n; k++) {
        const DvObj *o = &v->f.o[k]; if (o->kind != DV_LINK || o->form != 1 || !dv_seen(v, o, NULL)) continue;
        WJDoc j; wj_init(&j);
        if (!wj_parse(&j, (const uint8_t *)o->text, o->ntext)) {
            const int64_t a = vu_get(&j, 0, "from"), b = vu_get(&j, 0, "to");
            if (a >= 0 && b >= 0 && j.node[a].t == WJ_ARR && j.node[a].n == 2 && j.node[b].t == WJ_ARR && j.node[b].n == 2) dr_link(r, dv_str(v, &j, a + 1), dv_str(v, &j, (int64_t)wj_next(&j, (uint64_t)a + 1)), dv_str(v, &j, b + 1), dv_str(v, &j, (int64_t)wj_next(&j, (uint64_t)b + 1)), 0);
        }
        wj_free(&j);
    }
}
/* how many ways of exactly so many links there are, up to 2; the first one into way */
static int dr_ways(const DvRun *r, const char *from, const char *to, int left, uint32_t *way, int *budget) {
    int n = 0;
    for (uint32_t k = 0; k < r->nl && n < 2; k++) {
        if (strcmp(r->l[k].t0, from) || --*budget < 0) continue;
        uint32_t rest[4] = {0}; const int m = left == 1 ? !strcmp(r->l[k].t1, to) : dr_ways(r, r->l[k].t1, to, left - 1, rest, budget);
        if (m && !n) { way[0] = k; for (int z = 1; z < left; z++) way[z] = rest[z - 1]; }
        n += m;
    }
    return n;
}
/* the condition of p for the rows of table. NULL: it does not reach it, and p->why says so */
static char *dr_reach(DvRun *r, DrPick *p, const char *table, const char *when) {
    Dv *v = r->v; if (!strcmp(p->table, table)) return dv_dup(v, when, strlen(when));
    dr_links(r); uint32_t way[4]; int len = 0, n = 0, budget = 100000; WJBuf w = {0};
    while (!n && len < 4) n = dr_ways(r, table, p->table, ++len, way, &budget);
    if (n != 1) { if (n) vu_f(&w, "%s reaches %s in two ways", table, p->table); else vu_f(&w, "no link leads from %s to %s", table, p->table); wjb_put(&w, "", 1); p->why = dv_keep(v, &w); return NULL; }
    char *x = dv_dup(v, when, strlen(when));
    for (int k = len; k--;) {
        const DrLink *l = &r->l[way[k]]; if (p->blank) vu_s(&w, "{\"any\":[");
        for (int none = 0; none <= p->blank; none++) { vu_s(&w, none ? ",{\"column\":" : "{\"column\":"); vu_q(&w, l->c0); vu_s(&w, ",\"is\":\"linked\",\"table\":"); vu_q(&w, l->t1); vu_s(&w, ",\"to\":"); vu_q(&w, l->c1); if (none) vu_s(&w, ",\"none\":true}"); else { vu_s(&w, ",\"where\":"); vu_s(&w, x); vu_s(&w, "}"); } }
        if (p->blank) vu_s(&w, "]}");
        x = dv_keep(v, &w);
    }
    return x;
}

/* ================================================================ choices and marks */

static int dr_day(const char *s, int64_t *day) { int y, m, d, n = 0; if (!s || sscanf(s, "%4d-%2d-%2d%n", &y, &m, &d, &n) != 3 || n < 8 || (s[n] && s[n] != 'T' && s[n] != ' ') || m < 1 || m > 12 || d < 1 || d > 31) return 0; *day = w5tt_days_from_civil(y, (unsigned)m, (unsigned)d); int32_t y2; uint8_t m2, d2; w5tt_civil_from_days(*day, &y2, &m2, &d2); return y2 == y && m2 == m && d2 == d; }
static void dr_days(char o[16], int64_t day) { int32_t y; uint8_t m, d; w5tt_civil_from_days(day, &y, &m, &d); snprintf(o, 16, "%04d-%02u-%02u", (int)(y % 10000), m, d); }
static int64_t dr_months(int64_t day, int n) {                        /* the same day n months later, or the last one of that month */
    int32_t y; uint8_t m, d; w5tt_civil_from_days(day, &y, &m, &d); const int64_t at = (int64_t)y * 12 + m - 1 + n, y1 = at >= 0 ? at / 12 : -((11 - at) / 12); const unsigned m1 = (unsigned)(at - y1 * 12) + 1;
    const int64_t a = w5tt_days_from_civil((int32_t)y1, m1, 1), z = w5tt_days_from_civil((int32_t)(m1 == 12 ? y1 + 1 : y1), m1 == 12 ? 1 : m1 + 1, 1); return a + d - 1 < z ? a + d - 1 : z - 1;
}
static int64_t dr_begin(int64_t day, const char *unit) {              /* the first day of its week, month, quarter, year */
    int32_t y; uint8_t m, d; w5tt_civil_from_days(day, &y, &m, &d);
    if (!strcmp(unit, "week")) return day - (day % 7 + 10) % 7;       /* Monday */
    return !strcmp(unit, "month") ? w5tt_days_from_civil(y, m, 1) : !strcmp(unit, "quarter") ? w5tt_days_from_civil(y, (unsigned)(m - 1) / 3 * 3 + 1, 1) : !strcmp(unit, "year") ? w5tt_days_from_civil(y, 1, 1) : day;
}
static int64_t dr_later(int64_t day, const char *unit, int n) { return !strcmp(unit, "week") ? day + 7 * n : !strcmp(unit, "month") ? dr_months(day, n) : !strcmp(unit, "quarter") ? dr_months(day, 3 * n) : !strcmp(unit, "year") ? dr_months(day, 12 * n) : day + n; }
static void dr_between(WJBuf *w, const char *col, int64_t a, int64_t z) { char p[16], q[16]; dr_days(p, a); dr_days(q, z); vu_s(w, "{\"column\":"); vu_q(w, col); vu_f(w, ",\"is\":\"between\",\"from\":\"%s\",\"to\":\"%s\"}", p, q); }
/* the period before a chosen one. 0: there is none */
static int dr_before(DvRun *r, const char *name, int64_t count, const char *from, const char *to, int64_t *a, int64_t *z) {
    int64_t t = 0;
    if (!name) {
        if (!dr_day(from, a) || !dr_day(to, z) || *z < *a) return 0;
        if (dr_begin(*a, "month") == *a && dr_begin(*z + 1, "month") == *z + 1) { int n = 0; while (dr_months(*a, n) <= *z && n < 12000) n++; *z = *a - 1; *a = dr_months(*a, -n); return 1; }      /* whole months: March and February are not equally long */
        const int64_t n = *z - *a + 1; *a -= n; *z -= n; return 1;
    }
    VdbResult *q = NULL; char e[200]; int ok = 0; if (!vdb_exec(r->v->d, "SELECT current_date::text", NULL, 0, NULL, &q, e, sizeof e) && vdb_result_rows(q)) { const VdbCell *c = vdb_result_cell(q, 0, 0); if (c && c->p && c->n >= 10) { char s[16]; snprintf(s, sizeof s, "%.10s", c->p); ok = dr_day(s, &t); } }
    vdb_result_free(q); vt_code = 0; if (!ok) return 0;
    if (!strcmp(name, "today") || !strcmp(name, "yesterday") || !strcmp(name, "tomorrow")) { *a = *z = t + (*name == 'y' ? -1 : name[2] == 'm') - 1; return 1; }
    if (!strcmp(name, "last_days") || !strcmp(name, "next_days")) { if (count < 1) count = 7; if (count > 1000000) count = 1000000; const int64_t from_ = *name == 'l' ? t - count + 1 : t + 1; *a = from_ - count; *z = from_ - 1; return 1; }
    if (!strcmp(name, "year_to_date")) { *a = dr_later(dr_begin(t, "year"), "year", -1); *z = dr_later(t, "year", -1); return 1; }
    const int k = !strncmp(name, "this_", 5) ? 0 : !strncmp(name, "last_", 5) ? -1 : !strncmp(name, "next_", 5) ? 1 : 9; if (k == 9) return 0;      /* "march" is in every year */
    *a = dr_later(dr_begin(t, name + 5), name + 5, k - 1); *z = dr_later(*a, name + 5, 1) - 1; return 1;
}
/* what is chosen, as a condition of the engine. x: the value in j; none: when stays NULL */
static int dr_when(DvRun *r, DrPick *p, const WJDoc *j, int64_t x) {
    Dv *v = r->v; DvWalk w; WJBuf o = {0}; memset(&w, 0, sizeof w); w.v = v; w.j = j; const int t = dw_t(&w, x); char id[24]; snprintf(id, sizeof id, "%s", p->name);
#define NOT_SO(what_) do { free(o.p); return DR_BAD(r, VU_E_ARG, "choice %s: %s", id, what_); } while (0)
    p->when = NULL; p->blank = 0; if (x < 0 || t == WJ_NULL) return VU_OK;
    vu_s(&o, "{\"column\":"); vu_q(&o, p->col);
    if (!strcmp(p->kind, "list") || !strcmp(p->kind, "buttons")) {
        if (t != WJ_ARR) NOT_SO("a list of values was expected");
        if (!j->node[x].n) { free(o.p); return VU_OK; }                /* nothing is chosen: all rows. To the engine it would be none */
        DW_EACH(&w, x, e) { const int nul = dw_t(&w, (int64_t)e) == WJ_NULL; if (!nul && !dw_plain(&w, (int64_t)e)) NOT_SO("a list of values was expected"); p->blank |= nul || (dw_t(&w, (int64_t)e) == WJ_STR && !j->node[e].v.s.b); }
        vu_s(&o, ",\"is\":\"in\",\"values\":"); wj_dump(j, (uint64_t)x, 0, &o);
    } else if (!strcmp(p->kind, "search")) {
        if (t != WJ_STR) NOT_SO("a text was expected");
        if (!j->node[x].v.s.b) { free(o.p); return VU_OK; }
        vu_s(&o, ",\"is\":\"contains\",\"value\":"); wj_dump(j, (uint64_t)x, 0, &o);
    } else {
        if (t != WJ_OBJ) NOT_SO("an object with 'from' and 'to' was expected");
        const int64_t val = vu_get(j, x, "value"), n = vu_get(j, x, "count"); int64_t a = vu_get(j, x, "from"), z = vu_get(j, x, "to"), d0, d1; if (dw_t(&w, a) == WJ_NULL) a = -1; if (dw_t(&w, z) == WJ_NULL) z = -1;
        if (val >= 0 && !strcmp(p->kind, "period")) {
            char *name = dv_str(v, j, val); Bl b; char e[200] = ""; memset(&b, 0, sizeof b); b.err = e; b.errlen = sizeof e; b.step = -1; const int known = name && bl_period(&b, "x", name, 1) != NULL; bl_clear(&b); vt_code = 0; if (!known) NOT_SO("there is no such period");
            if (n >= 0 && (dw_t(&w, n) != WJ_INT || j->node[n].v.i < 1)) NOT_SO("'count' is a number from 1");
            vu_s(&o, ",\"is\":\"period\",\"value\":"); vu_q(&o, name); if (n >= 0) vu_f(&o, ",\"count\":%lld", (long long)j->node[n].v.i);
            if (dr_before(r, name, n >= 0 ? j->node[n].v.i : 7, NULL, NULL, &d0, &d1)) { WJBuf q = {0}; dr_between(&q, p->col, d0, d1); p->prev = dv_keep(v, &q); }
        } else {
            if (a < 0 && z < 0) { free(o.p); return VU_OK; }
            if ((a >= 0 && !dw_plain(&w, a)) || (z >= 0 && !dw_plain(&w, z))) NOT_SO("'from' and 'to' are values");
            vu_s(&o, a >= 0 && z >= 0 ? ",\"is\":\"between\",\"from\":" : a >= 0 ? ",\"is\":\"at_least\",\"value\":" : ",\"is\":\"at_most\",\"value\":"); wj_dump(j, (uint64_t)(a >= 0 ? a : z), 0, &o);
            if (a >= 0 && z >= 0) { vu_s(&o, ",\"to\":"); wj_dump(j, (uint64_t)z, 0, &o); char *f = dv_str(v, j, a), *g = dv_str(v, j, z); if (f && g && dr_before(r, NULL, 0, f, g, &d0, &d1)) { WJBuf q = {0}; dr_between(&q, p->col, d0, d1); p->prev = dv_keep(v, &q); } }
        }
    }
#undef NOT_SO
    vu_s(&o, "}"); p->when = dv_keep(v, &o); return VU_OK;
}
static DrPick *dr_pick(DvRun *r) { if (!(r->np % 64)) { DrPick *p = (DrPick *)dv_get(r->v, (r->np + 64ull) * sizeof *p); if (r->np) memcpy(p, r->p, r->np * sizeof *p); r->p = p; } return &r->p[r->np++]; }
static int dr_far(Dv *v, const WJDoc *j, int64_t x, const char **t, const char **c) { if (x < 0 || j->node[x].t != WJ_ARR || j->node[x].n != 2) return 0; *t = dv_str(v, j, x + 1); *c = dv_str(v, j, (int64_t)wj_next(j, (uint64_t)x + 1)); return *t && *c && dv_col(dv_tab(v, *t), *c) >= 0; }
/* the choices of a page. page 0: the own one, else another one, of which those for all pages count */
static int dr_choices(DvRun *r, const WJDoc *j, uint32_t page, int64_t given, uint32_t *used) {
    Dv *v = r->v; const WJDoc *g = r->q->j; DvWalk w; memset(&w, 0, sizeof w); w.v = v; w.j = j; int rc = VU_OK; const int64_t l = vu_get(j, 0, "choices"); if (l >= 0 && j->node[l].t != WJ_ARR) return VU_OK;
    DW_EACH(&w, l, c) {
        if (rc || dw_t(&w, (int64_t)c) != WJ_OBJ) continue;
        const int64_t id = vu_get(j, (int64_t)c, "id"); char *kind = dv_member(v, j, (int64_t)c, "kind"), *on = dv_member(v, j, (int64_t)c, "pages"); const char *t, *col; if (dw_t(&w, id) != WJ_INT || !kind || (page && (!on || strcmp(on, "all")))) continue;
        if (!dr_far(v, j, vu_get(j, (int64_t)c, "column"), &t, &col)) continue;      /* hidden, or the column is gone: `list` with "check" says it */
        if (page) { int own = 0; for (uint32_t k = 0; k < r->np; k++) own |= !strcmp(r->p[k].table, t) && !strcmp(r->p[k].col, col) && !strcmp(r->p[k].kind, kind); if (own) continue; }      /* the page has this choice itself */
        char key[40]; if (page) snprintf(key, sizeof key, "%u.%lld", page, (long long)j->node[id].v.i); else snprintf(key, sizeof key, "%lld", (long long)j->node[id].v.i);
        DrPick *p = dr_pick(r); p->id = page ? 0 : (uint32_t)j->node[id].v.i; p->table = t; p->col = col; p->kind = kind; p->name = dv_dup(v, key, strlen(key));
        const int64_t x = given < 0 ? -1 : vu_get(g, given, key); if (x >= 0) (*used)++;
        rc = x >= 0 ? dr_when(r, p, g, x) : dr_when(r, p, j, vu_get(j, (int64_t)c, "start"));
    }
    return rc;
}
/* marks that were chosen in other blocks: [{"block": 4, "column": ["sales", "day"], "unit": "month", "value": "2026-03-01"}], with "step" for classes of numbers */
static int dr_marks(DvRun *r, int64_t l, int64_t self, int mode) {
    Dv *v = r->v; const WJDoc *g = r->q->j; DvWalk w; memset(&w, 0, sizeof w); w.v = v; w.j = g; if (l < 0) return VU_OK;
    if (g->node[l].t != WJ_ARR) return DR_BAD(r, VU_E_ARG, "'marks' is a list");
    DW_EACH(&w, l, m) {
        const char *t, *c; if (dw_t(&w, (int64_t)m) != WJ_OBJ) return DR_BAD(r, VU_E_ARG, "a mark is an object with 'block', 'column' and 'value'");
        const int64_t b = vu_get(g, (int64_t)m, "block"), x = vu_get(g, (int64_t)m, "value"), step = vu_get(g, (int64_t)m, "step"); char *unit = dv_member(v, g, (int64_t)m, "unit");
        if (dw_t(&w, b) != WJ_INT || x < 0 || (!dw_plain(&w, x) && dw_t(&w, x) != WJ_NULL)) return DR_BAD(r, VU_E_ARG, "a mark is an object with 'block', 'column' and 'value'");
        if (!dr_far(v, g, vu_get(g, (int64_t)m, "column"), &t, &c)) return DR_BAD(r, VU_E_ARG, "a mark: there is no such column");
        if (!mode || g->node[b].v.i == self) continue;                /* a block shows its own mark itself */
        WJBuf o = {0}; DrPick p; memset(&p, 0, sizeof p); p.table = t; p.col = c; p.kind = "mark"; p.mark = mode; { char key[40]; snprintf(key, sizeof key, "%lld", (long long)g->node[b].v.i); p.name = dv_dup(v, key, strlen(key)); }
        char *s = dv_str(v, g, x); int64_t d = 0; p.blank = dw_t(&w, x) == WJ_NULL || (s && !*s);
        if (p.blank || (!unit && step < 0)) { vu_s(&o, "{\"column\":"); vu_q(&o, c); vu_s(&o, ",\"is\":\"in\",\"values\":["); wj_dump(g, (uint64_t)x, 0, &o); vu_s(&o, "]}"); }
        else if (!unit) { if (!dw_num(&w, x) || !dw_num(&w, step)) return DR_BAD(r, VU_E_ARG, "a mark with 'step' has a number"); char hi[40]; *xq_put(hi, dw_f(&w, x) + dw_f(&w, step)) = 0; vu_s(&o, "{\"all\":[{\"column\":"); vu_q(&o, c); vu_s(&o, ",\"is\":\"at_least\",\"value\":"); wj_dump(g, (uint64_t)x, 0, &o); vu_s(&o, "},{\"column\":"); vu_q(&o, c); vu_f(&o, ",\"is\":\"less\",\"value\":%s}]}", hi); }
        else {
            size_t k = 0; while (k < sizeof bl_units / sizeof *bl_units && strcmp(bl_units[k], unit)) k++; if (k == sizeof bl_units / sizeof *bl_units) return DR_BAD(r, VU_E_ARG, "there is no unit '%.40s'", unit);
            if (k < 5) { if (!dr_day(s, &d)) return DR_BAD(r, VU_E_ARG, "a mark with 'unit' has a date"); d = dr_begin(d, unit); dr_between(&o, c, d, dr_later(d, unit, 1) - 1); }
            else if (k < 7) { char f[40]; int h, mi = 0; if (!dr_day(s, &d) || strlen(s) < 13 || sscanf(s + 11, "%2d:%2d", &h, &mi) < 1) return DR_BAD(r, VU_E_ARG, "a mark with 'unit' has a time"); snprintf(f, sizeof f, k == 5 ? "%.13s:" : "%.16s:", s); f[10] = ' '; vu_s(&o, "{\"all\":[{\"column\":"); vu_q(&o, c); vu_f(&o, ",\"is\":\"at_least\",\"value\":\"%s%s\"},{\"column\":", f, k == 5 ? "00:00" : "00"); vu_q(&o, c); vu_f(&o, ",\"is\":\"at_most\",\"value\":\"%s%s\"}]}", f, k == 5 ? "59:59.999999" : "59.999999"); }
            else { if (!dw_num(&w, x)) return DR_BAD(r, VU_E_ARG, "a mark with this 'unit' has a number"); WJBuf f = {0}; vu_s(&f, k == 7 ? "=MONTH(" : k == 8 ? "=WEEKDAY(" : k == 9 ? "=DAY(" : "=HOUR("); dt_col(&f, c, 0); vu_f(&f, ")=%d", (int)dw_f(&w, x)); vu_s(&o, "{\"formula\":"); vu_q(&o, dv_keep(v, &f)); vu_s(&o, "}"); }
        }
        p.when = dv_keep(v, &o); *dr_pick(r) = p;
    }
    return VU_OK;
}

/* ================================================================ requests */

enum { DR_PART = 1, DR_PREV = 2 };                                    /* with the marks of which a block shows its part; the period before the chosen one */
/* [ the choices as a step, the steps of the block ]: choices are about the rows as they are in the file */
static char *dr_steps(DvRun *r, const char *table, const DrObj *o, int64_t steps, int how, const char *more, int *parts) {
    Dv *v = r->v; WJBuf w = {0}; int some = 0, any = 0; vu_s(&w, "["); DrPick *prev = NULL;
    if (how & DR_PREV) for (uint32_t k = 0; k < r->np && !prev; k++) if (r->p[k].prev && dr_reach(r, &r->p[k], table, r->p[k].prev)) prev = &r->p[k];
    for (uint32_t k = 0; k < r->np; k++) {
        DrPick *p = &r->p[k]; if (!p->when || (p->mark == 2 && !(how & DR_PART) && !parts)) continue;
        char *x = dr_reach(r, p, table, p == prev ? p->prev : p->when); if (!x) continue;
        p->reached = 1; if (p->mark == 2) { if (parts) (*parts)++; if (!(how & DR_PART)) continue; }
        vu_s(&w, any++ ? "," : "{\"do\":\"filter\",\"where\":["); vu_s(&w, x);
    }
    if (any) { vu_s(&w, "]}"); some = 1; }
    if (o && steps >= 0) { DvWalk e; memset(&e, 0, sizeof e); e.v = v; e.j = &o->j; DW_EACH(&e, steps, x) { if (some++) vu_s(&w, ","); dv_dump(&o->j, x, o->rep, &w); } }
    if (more) { if (some) vu_s(&w, ","); vu_s(&w, more); }
    vu_s(&w, "]"); return dv_keep(v, &w);
}
static int dr_ask(DvRun *r, const char *table, const char *steps, const char *what, const char *params, WJBuf *out) {
    WJBuf q = {0}; if (wk_stopped()) return DR_BAD(r, WK_GONE, "cancelled");
    vu_s(&q, "{\"table\":"); vu_q(&q, table); vu_s(&q, ",\"memory\":256,\"parameters\":"); vu_s(&q, params ? params : r->params); vu_s(&q, ",\"steps\":"); vu_s(&q, steps ? steps : "[]"); vu_s(&q, ","); vu_s(&q, what); vu_s(&q, "}");
    const int was = vfc_stored; vfc_stored = 1;                           /* what a page says comes from its file */
    const int rc = vcol_blocks_at(r->v->d, 3, (const char *)q.p, q.n, out, r->q->err, r->q->errlen); vfc_stored = was; free(q.p); return rc;
}
/* one member of an answer, as it stands there; also of an object in it */
static char *dr_of(Dv *v, const WJBuf *a, const char *key) { WJDoc j; wj_init(&j); char *t = NULL; const int64_t r = wj_parse(&j, a->p, a->n), x = r < 0 ? -1 : vu_get(&j, r, key); if (x >= 0) { WJBuf w = {0}; wj_dump(&j, (uint64_t)x, 0, &w); t = dv_keep(v, &w); } wj_free(&j); return t; }
/* the value of a summary over the rows that the choices leave */
static int dr_value(DvRun *r, uint64_t no, int how, const char *more, char **value) {
    char *table = NULL, *s = dr_sum(r, no, NULL, &table); if (!s) return vu_classify(0, r->q->err);
    WJBuf w = {0}, a = {0}; vu_s(&w, "\"do\":\"chart\",\"chart\":{\"kind\":\"kpi\",\"y\":"); vu_s(&w, s); vu_s(&w, "}"); const int rc = dr_ask(r, table, dr_steps(r, table, NULL, -1, how, more, NULL), dv_keep(r->v, &w), NULL, &a);
    if (!rc && !(*value = dr_of(r->v, &a, "value"))) *value = dv_dup(r->v, "null", 4);
    free(a.p); return rc;
}
static double dr_num(const char *t) { char *e; const double x = t ? strtod(t, &e) : NAN; return t && *t && !*e ? x : NAN; }

/* the points of a part on the axis of the whole: the same places, null where the part has nothing. What the whole keeps as "Other" is that of the part, too */
static int dr_fit(DvRun *r, const WJBuf *whole, const WJBuf *part, WJBuf *out) {
    WJDoc a, b; wj_init(&a); wj_init(&b); int done = 0; const int64_t p = wj_parse(&a, whole->p, whole->n), q = p < 0 ? -1 : wj_parse(&b, part->p, part->n); if (q < 0) goto out;
    char *kind = dv_member(r->v, &a, 0, "kind"); DvWalk w, z; memset(&w, 0, sizeof w); memset(&z, 0, sizeof z); w.v = z.v = r->v; w.j = &a; z.j = &b;
    const int64_t ea = vu_get(&a, 0, "edges"), eb = vu_get(&b, 0, "edges"), ca = vu_get(&a, 0, "counts"), cb = vu_get(&b, 0, "counts"), st = vu_get(&a, 0, "step");
    if (kind && !strcmp(kind, "histogram") && dw_t(&w, ea) == WJ_ARR && dw_t(&z, eb) == WJ_ARR && dw_num(&w, st)) {
        const uint64_t n = a.node[ca].n, m = b.node[cb].n; const int64_t off = n && m ? llround((dw_f(&z, eb + 1) - dw_f(&w, ea + 1)) / dw_f(&w, st)) : 0;
        vu_s(out, "{\"kind\":\"histogram\",\"step\":"); wj_dump(&a, (uint64_t)st, 0, out); vu_s(out, ",\"edges\":"); wj_dump(&a, (uint64_t)ea, 0, out); vu_s(out, ",\"counts\":[");
        for (uint64_t k = 0; k < n; k++) { const int64_t at = (int64_t)k - off; if (k) vu_s(out, ","); if (at >= 0 && at < (int64_t)m) wj_dump(&b, (uint64_t)cb + 1 + (uint64_t)at, 0, out); else vu_s(out, "0"); }      /* numbers: one node each */
        vu_s(out, "]}"); done = 1; goto out;
    }
    const int64_t xa = vu_get(&a, vu_get(&a, 0, "x"), "values"), xb = vu_get(&b, vu_get(&b, 0, "x"), "values"), sa = vu_get(&a, 0, "series"), sb = vu_get(&b, 0, "series"); if (dw_t(&w, xa) != WJ_ARR || dw_t(&z, xb) != WJ_ARR || dw_t(&w, sa) != WJ_ARR || dw_t(&z, sb) != WJ_ARR || !strcmp(kind, "waterfall")) goto out;
    W5Map xs, ns; w5map_init(&xs); w5map_init(&ns); WJBuf t = {0}; int fresh; const uint64_t n = a.node[xa].n, m = b.node[xb].n, s = a.node[sa].n; int64_t other = -1; double *v = (double *)calloc(n * s + 1, sizeof *v); uint8_t *have = (uint8_t *)calloc(n * s + 1, 1); uint64_t *to = (uint64_t *)calloc(m + 1, sizeof *to), k = 0;
    if (v && have && to) {
        DW_EACH(&w, xa, x) { t.n = 0; wj_dump(&a, x, 0, &t); w5map_put(&xs, t.p, t.n, &fresh); if (++k == n && (!strcmp(kind, "pie") || !strcmp(kind, "treemap")) && t.n == 7 && !memcmp(t.p, "\"Other\"", 7)) other = (int64_t)n - 1; }
        k = 0; DW_EACH(&z, xb, x) { t.n = 0; wj_dump(&b, x, 0, &t); const int64_t at = w5map_get(&xs, t.p, t.n); to[k++] = at >= 0 ? (uint64_t)at : other >= 0 ? (uint64_t)other : UINT64_MAX; }
        DW_EACH(&w, sa, x) { t.n = 0; wj_dump(&a, (uint64_t)vu_get(&a, (int64_t)x, "name"), 0, &t); w5map_put(&ns, t.p, t.n, &fresh); }
        DW_EACH(&z, sb, x) { t.n = 0; wj_dump(&b, (uint64_t)vu_get(&b, (int64_t)x, "name"), 0, &t); const int64_t at = w5map_get(&ns, t.p, t.n); if (at < 0) continue; k = 0; DW_EACH(&z, vu_get(&b, (int64_t)x, "values"), e) { const uint64_t c = k < m ? to[k++] : UINT64_MAX; if (c == UINT64_MAX || !dw_num(&z, (int64_t)e)) continue; v[(uint64_t)at * n + c] += dw_f(&z, (int64_t)e); have[(uint64_t)at * n + c] = 1; } }
        vu_s(out, "{\"kind\":"); vu_q(out, kind); vu_s(out, ",\"x\":"); wj_dump(&a, (uint64_t)vu_get(&a, 0, "x"), 0, out); vu_s(out, ",\"series\":["); uint64_t at = 0;
        DW_EACH(&w, sa, x) { vu_s(out, at ? ",{\"name\":" : "{\"name\":"); wj_dump(&a, (uint64_t)vu_get(&a, (int64_t)x, "name"), 0, out); vu_s(out, ",\"values\":["); for (uint64_t c = 0; c < n; c++) { if (c) vu_s(out, ","); if (have[at * n + c]) bl_num(out, v[at * n + c]); else vu_s(out, "null"); } vu_s(out, "]}"); at++; }
        vu_s(out, "]}"); done = 1;
    }
    free(v); free(have); free(to); free(t.p); w5map_free(&xs); w5map_free(&ns);
out:
    wj_free(&a); wj_free(&b); return done;
}

/* ================================================================ blocks */

static char *dr_group(DvRun *r, const DrObj *o, int64_t down, int64_t across, int64_t values) {
    DvWalk w; memset(&w, 0, sizeof w); w.v = r->v; w.j = &o->j; WJBuf q = {0}; int some = 0; vu_s(&q, "{\"do\":\"group\",\"by\":["); if (down >= 0) dj_list(&w, &q, down, o->rep, &some, 0); if (across >= 0) dj_list(&w, &q, across, o->rep, &some, 0);
    vu_s(&q, "],\"values\":["); some = 0; dj_list(&w, &q, values, o->rep, &some, 1); vu_s(&q, "]}"); return dv_keep(r->v, &q);
}
static int dr_rows(DvRun *r, const char *table, const char *steps, const char *formats, uint64_t start, uint64_t count, int total, WJBuf *out) {
    WJBuf w = {0}; vu_f(&w, "\"do\":\"run\",\"start\":%llu,\"count\":%llu", VU_U(start), VU_U(count)); if (total) vu_s(&w, ",\"total\":true"); if (formats) { vu_s(&w, ",\"formats\":"); vu_s(&w, formats); } return dr_ask(r, table, steps, dv_keep(r->v, &w), NULL, out);
}
static char *dr_text(DvRun *r, const DrObj *o, int64_t x) { if (x < 0) return NULL; WJBuf w = {0}; dv_dump(&o->j, (uint64_t)x, o->rep, &w); return dv_keep(r->v, &w); }
static int dr_sheet(DvRun *r, uint64_t no, uint64_t start, uint64_t count, int how, WJBuf *out, int *parts, const char **about) {
    const DvObj *s = dv_no(&r->v->f, no); DrObj o; if (!s || s->kind != DV_SHEET || s->form != 1) return DR_BAD(r, VU_E_NOTFOUND, "there is no sheet %llu", VU_U(no));
    int rc = dr_open(r, s, &o); char *t = rc ? NULL : dv_member(r->v, &o.j, 0, "table"); if (!rc && !t) rc = DR_BAD(r, VU_E_ARG, "the sheet has no table"); if (about) *about = t;
    if (!rc) rc = dr_rows(r, t, dr_steps(r, t, &o, vu_get(&o.j, 0, "steps"), how, NULL, parts), dr_text(r, &o, vu_get(&o.j, 0, "formats")), start, count, 1, out);
    wj_free(&o.j); return rc;
}
static int dr_chart(DvRun *r, DrObj *o, int64_t b, const char *table, WJBuf *out, WJBuf *part) {
    Dv *v = r->v; const int64_t c = vu_get(&o->j, b, "chart"), steps = vu_get(&o->j, b, "steps"); int parts = 0, rc; WJBuf w = {0}; if (c < 0 || o->j.node[c].t != WJ_OBJ) return DR_BAD(r, VU_E_ARG, "the block has no chart");
    vu_s(&w, "\"do\":\"chart\",\"chart\":"); vu_s(&w, dr_text(r, o, c)); if ((rc = dr_ask(r, table, dr_steps(r, table, o, steps, 0, NULL, &parts), dv_keep(v, &w), NULL, out)) || !parts) return rc;
    /* the same classes, and nothing thrown together that the whole shows */
    char *kind = dv_member(v, &o->j, c, "kind"), *step = kind && !strcmp(kind, "histogram") ? dr_of(v, out, "step") : NULL; const char *more = step ? "step" : kind && (!strcmp(kind, "scatter") || !strcmp(kind, "bubble")) ? NULL : "limit";
    if (more) { uint64_t at = (uint64_t)c + 1; for (uint64_t k = 0; k < o->j.node[c].n; k += 2) { if (o->j.node[at].v.s.b == strlen(more) && !memcmp(o->j.text + o->j.node[at].v.s.a, more, strlen(more))) o->rep[at] = dv_dup(v, "", 0); at = wj_next(&o->j, wj_next(&o->j, at)); } }
    char *t = dr_text(r, o, c); const size_t n = strlen(t); vu_s(&w, "\"do\":\"chart\",\"chart\":"); wjb_put(&w, t, n - 1); if (more) vu_f(&w, "%s\"%s\":%s", n > 2 ? "," : "", more, step ? step : "200000"); vu_s(&w, "}");
    WJBuf a = {0}; if (!(rc = dr_ask(r, table, dr_steps(r, table, o, steps, DR_PART, NULL, NULL), dv_keep(v, &w), NULL, &a)) && !dr_fit(r, out, &a, part)) wjb_put(part, a.p, a.n);
    free(a.p); return rc;
}
static int dr_number(DvRun *r, DrObj *o, int64_t b, WJBuf *out, WJBuf *part, const char **about) {
    Dv *v = r->v; const int64_t s = vu_get(&o->j, b, "summary"), cmp = vu_get(&o->j, b, "compare"); if (s < 0 || o->j.node[s].t != WJ_INT) return DR_BAD(r, VU_E_ARG, "the block has no summary");
    const uint64_t no = (uint64_t)o->j.node[s].v.i; char *x = NULL, *y = NULL, *word = dv_str(v, &o->j, cmp), *table = NULL, *sum = dr_sum(r, no, NULL, &table); int parts = 0, rc; if (!sum) return vu_classify(0, r->q->err);
    *about = table; (void)dr_steps(r, table, NULL, -1, 0, NULL, &parts); if ((rc = dr_value(r, no, 0, NULL, &x))) return rc;
    vu_s(out, "{\"value\":"); vu_s(out, x);
    if (cmp >= 0) {
        const int before = word && !strcmp(word, "before"); int is = !before; for (uint32_t k = 0; before && k < r->np; k++) is |= r->p[k].prev && dr_reach(r, &r->p[k], table, r->p[k].prev) != NULL;
        if (!is) vu_s(out, ",\"compare\":null,\"change\":null,\"why\":\"no period is chosen that has one before it\"");
        else {
            WJBuf w = {0}; if (!before) { vu_s(&w, "{\"do\":\"filter\",\"where\":"); vu_s(&w, dr_text(r, o, cmp)); vu_s(&w, "}"); }
            if ((rc = dr_value(r, no, before ? DR_PREV : 0, before ? NULL : dv_keep(v, &w), &y))) return rc;
            const double p = dr_num(x), q = dr_num(y); vu_s(out, ",\"compare\":"); vu_s(out, y); vu_s(out, ",\"change\":"); bl_num(out, q != 0 ? p / q - 1 : NAN);
        }
    }
    char *unit = dv_member(v, &o->j, b, "line"), *date = dv_member(v, &o->j, b, "date");
    if (unit && date) { WJBuf w = {0}; vu_s(&w, "\"do\":\"chart\",\"chart\":{\"kind\":\"line\",\"x\":{\"column\":"); vu_q(&w, date); vu_s(&w, ",\"unit\":"); vu_q(&w, unit); vu_s(&w, "},\"y\":"); vu_s(&w, sum); vu_s(&w, "}"); vu_s(out, ",\"line\":"); if ((rc = dr_ask(r, table, dr_steps(r, table, NULL, -1, 0, NULL, NULL), dv_keep(v, &w), NULL, out))) return rc; }
    vu_s(out, "}");
    if (parts) { if ((rc = dr_value(r, no, DR_PART, NULL, &x))) return rc; vu_s(part, "{\"value\":"); vu_s(part, x); vu_s(part, "}"); }
    return VU_OK;
}
/* sums are worked out from the rows, never from the cells: a price per piece cannot be added up */
static int dr_cross(DvRun *r, DrObj *o, int64_t b, const char *table, uint64_t start, uint64_t count, int how, WJBuf *out, int *parts) {
    const int64_t down = vu_get(&o->j, b, "down"), across = vu_get(&o->j, b, "across"), val = vu_get(&o->j, b, "values"), st = vu_get(&o->j, b, "steps"), tot = vu_get(&o->j, b, "totals"); if (down < 0 || across < 0 || val < 0) return DR_BAD(r, VU_E_ARG, "a cross table needs 'down', 'across' and 'values'");
    WJBuf a = {0}; int rc = dr_rows(r, table, dr_steps(r, table, o, st, how, dr_group(r, o, -1, across, val), parts), NULL, 0, 200, 0, &a); char *more = rc ? NULL : dr_of(r->v, &a, "more");
    if (!rc && more && !strcmp(more, "true")) rc = DR_BAD(r, VU_E_LIMIT, "more than 200 values across: group them, or choose fewer");
    if (!rc) { vu_s(out, "{\"across\":"); wjb_put(out, a.p, a.n); vu_s(out, ",\"cells\":"); rc = dr_rows(r, table, dr_steps(r, table, o, st, how, dr_group(r, o, down, across, val), NULL), NULL, 0, 200000, 0, out); }
    if (!rc) { vu_s(out, ",\"down\":"); rc = dr_rows(r, table, dr_steps(r, table, o, st, how, dr_group(r, o, down, -1, val), NULL), NULL, start, count, 1, out); }
    if (!rc && tot >= 0 && o->j.node[tot].t == WJ_TRUE) { vu_s(out, ",\"all\":"); rc = dr_rows(r, table, dr_steps(r, table, o, st, how, dr_group(r, o, -1, -1, val), NULL), NULL, 0, 1, 0, out); }
    vu_s(out, "}"); free(a.p); return rc;
}
static int dr_lines(DvRun *r, DrObj *o, int64_t b, WJBuf *out) {
    Dv *v = r->v; const int64_t l = vu_get(&o->j, b, "lines"); DvWalk w; memset(&w, 0, sizeof w); w.v = v; w.j = &o->j; const uint64_t most = l < 0 ? 0 : o->j.node[l].n; const char **name = (const char **)dv_get(v, (most + 1) * sizeof *name), *any = NULL; uint8_t *bad = (uint8_t *)dv_get(v, most + 1); uint32_t n = 0;
    WJBuf p = {0}; wjb_put(&p, r->params, strlen(r->params) - 1); for (uint32_t k = 0; k < v->ntab && !any; k++) if (dv_may(v, v->tab[k].name, RG_SELECT)) any = v->tab[k].name;
    vu_s(out, "{\"lines\":[");
    DW_EACH(&w, l, xu) {
        const int64_t x = (int64_t)xu, s = vu_get(&o->j, x, "summary"), val = vu_get(&o->j, x, "value"); char *nm = dv_member(v, &o->j, x, "name"), *f = dv_member(v, &o->j, x, "formula"), *is = NULL, why[600] = ""; if (!nm) continue;
        if (wk_stopped()) { free(p.p); return DR_BAD(r, WK_GONE, "cancelled"); }
        if (val >= 0) is = dr_text(r, o, val);
        else if (s >= 0 && o->j.node[s].t == WJ_INT) { if (dr_value(r, (uint64_t)o->j.node[s].v.i, 0, NULL, &is)) snprintf(why, sizeof why, "%s", r->q->err ? r->q->err : "it cannot be worked out"); }
        else if (f) {
            DvToks t; char e[300]; if (dv_tokens(v, f, &t, e, sizeof e)) snprintf(why, sizeof why, "%s", e);
            for (uint32_t k = 0; k < t.n && !*why; k++) for (uint32_t z = 0; z < n; z++) if (!strcasecmp(name[z], t.t[k].name) && bad[z]) snprintf(why, sizeof why, "'%.60s' above has no value", name[z]);
            if (!*why && !any) snprintf(why, sizeof why, "there is no table that may be read");
            if (!*why) { WJBuf q = {0}, a = {0}, all = {0}; vu_s(&q, "\"do\":\"value\",\"formula\":"); vu_q(&q, f); wjb_put(&all, p.p, p.n); vu_s(&all, "}"); if (dr_ask(r, any, NULL, dv_keep(v, &q), dv_keep(v, &all), &a)) snprintf(why, sizeof why, "%s", r->q->err ? r->q->err : "it cannot be worked out"); else is = dr_of(v, &a, "value"); free(a.p); }
            if (is && *is == '{') { WJBuf q = {is ? (uint8_t *)is : NULL, strlen(is), 0}; char *t1 = dr_of(v, &q, "error"); snprintf(why, sizeof why, "%s", t1 ? t1 : "it gives no value"); is = NULL; }
        } else snprintf(why, sizeof why, "the line has no formula");
        vt_code = 0; vu_s(out, n ? ",{\"name\":" : "{\"name\":"); vu_q(out, nm); vu_s(out, ",\"value\":"); vu_s(out, is ? is : "null"); if (!is) { vu_s(out, ",\"error\":"); vu_q(out, *why ? why : "it gives no value"); } vu_s(out, "}");
        if (is) { vu_s(&p, p.n > 1 ? "," : ""); vu_q(&p, nm); vu_s(&p, ":"); vu_s(&p, is); }
        name[n] = nm; bad[n++] = !is;
    }
    vu_s(out, "]}"); free(p.p); if (r->q->err && r->q->errlen) *r->q->err = 0;
    return VU_OK;
}
static int dr_whatif(DvRun *r, DrObj *o, int64_t b, WJBuf *out, const char **about) {
    Dv *v = r->v; const int64_t of = vu_get(&o->j, b, "of"); static const char *const side[] = {"rows", "columns"}, *const take[] = {"values", "from", "to", "step"}; WJBuf w = {0}; if (of < 0 || o->j.node[of].t != WJ_INT) return DR_BAD(r, VU_E_ARG, "'of' is a summary");
    char *table = NULL, *s = dr_sum(r, (uint64_t)o->j.node[of].v.i, NULL, &table); if (!s) return vu_classify(0, r->q->err); 
    *about = table; vu_s(&w, "\"do\":\"whatif\",\"of\":"); vu_s(&w, s);
    for (int k = 0; k < 2; k++) {
        const int64_t a = vu_get(&o->j, b, side[k]), i = vu_get(&o->j, a, "input"); if (a < 0) continue;
        const DvObj *in = i >= 0 && o->j.node[i].t == WJ_INT ? dv_no(&v->f, (uint64_t)o->j.node[i].v.i) : NULL; if (!in || in->kind != DV_INPUT) { free(w.p); return DR_BAD(r, VU_E_NOTFOUND, "'%s': there is no such input", side[k]); }
        vu_f(&w, ",\"%s\":{\"parameter\":", side[k]); vu_q(&w, in->name); for (int z = 0; z < 4; z++) { const int64_t x = vu_get(&o->j, a, take[z]); if (x >= 0) { vu_f(&w, ",\"%s\":", take[z]); wj_dump(&o->j, (uint64_t)x, 0, &w); } } vu_s(&w, "}");
    }
    return dr_ask(r, table, dr_steps(r, table, NULL, -1, 0, NULL, NULL), dv_keep(v, &w), NULL, out);
}
static int dr_words(DvRun *r, DrObj *o, int64_t b, WJBuf *out) {      /* the values that the text names */
    Dv *v = r->v; char *t = dv_member(v, &o->j, b, "text"); DvToks q; int some = 0; dv_braces(v, t ? t : "", &q); vu_s(out, "{\"values\":{"); WJBuf p = {(uint8_t *)r->params, strlen(r->params), 0};
    for (uint32_t k = 0; k < q.n; k++) {
        const DvObj *x = dv_value(&v->f, q.t[k].name); char *is = NULL; int twice = 0; for (uint32_t z = 0; z < k; z++) twice |= !strcmp(q.t[z].name, q.t[k].name); if (twice) continue;
        if (x && x->kind == DV_INPUT) is = dr_of(v, &p, x->name); else if (x && dr_value(r, x->no, 0, NULL, &is) == WK_GONE) return WK_GONE;
        if (some++) vu_s(out, ",");
        vu_q(out, q.t[k].name); vu_s(out, ":"); vu_s(out, is ? is : "null");
    }
    vt_code = 0; if (r->q->err && r->q->errlen) *r->q->err = 0; vu_s(out, "}}"); return VU_OK;
}
static int dr_picture(DvRun *r, DrObj *o, int64_t b, const char *table, WJBuf *out) {
    const int64_t row = vu_get(&o->j, b, "row"); char *c = dv_member(r->v, &o->j, b, "column"); DvWalk e; memset(&e, 0, sizeof e); e.v = r->v; e.j = &o->j; WJBuf w = {0}; int some = 0; if (!c || dw_t(&e, row) != WJ_OBJ || !o->j.node[row].n) return DR_BAD(r, VU_E_ARG, "a picture needs 'column' and 'row'");
    vu_s(&w, "[{\"do\":\"filter\",\"where\":["); DW_OBJ(&e, row, k, x) { vu_s(&w, some++ ? ",{\"column\":" : "{\"column\":"); wj_dump(&o->j, k, 0, &w); vu_s(&w, ",\"is\":\"in\",\"values\":["); wj_dump(&o->j, x, 0, &w); vu_s(&w, "]}"); }      /* it is one row, whatever is chosen elsewhere */
    vu_s(&w, "]},{\"do\":\"select\",\"columns\":["); vu_q(&w, c); vu_s(&w, "]}]"); return dr_rows(r, table, dv_keep(r->v, &w), NULL, 0, 1, 0, out);
}
static int dq_run(DvQ *q, int64_t page, int64_t block, int64_t sheet, int64_t text, int64_t choices, int64_t inputs, int64_t marks, int64_t from, int64_t many) {
    Dv *v = &q->v; const WJDoc *g = q->j; DvRun r; DrObj o; memset(&r, 0, sizeof r); r.q = q; r.v = v; char x[200]; const char *about = NULL; int rc, mine = 0; WJBuf a = {0}, part = {0}; uint32_t used = 0; memset(&o, 0, sizeof o); wj_init(&o.j);
    if ((from >= 0 && (g->node[from].t != WJ_INT || g->node[from].v.i < 0)) || (many >= 0 && (g->node[many].t != WJ_INT || g->node[many].v.i < 1 || g->node[many].v.i > 100000))) return DQ_NO(q, VU_E_ARG, "'start' is a number from 0, 'count' one from 1 to 100000");
    const uint64_t start = from < 0 ? 0 : (uint64_t)g->node[from].v.i, count = many < 0 ? 0 : (uint64_t)g->node[many].v.i;
    if ((sheet >= 0) == (page >= 0 || text >= 0) || (page >= 0 && text >= 0) || (sheet < 0) != (block >= 0)) return DQ_NO(q, VU_E_ARG, "'run' takes 'page' (or 'text', one that is not saved yet) and 'block', or 'sheet'");
    if ((sheet >= 0 && g->node[sheet].t != WJ_INT) || (page >= 0 && g->node[page].t != WJ_INT) || (block >= 0 && g->node[block].t != WJ_INT) || (choices >= 0 && g->node[choices].t != WJ_OBJ)) return DQ_NO(q, VU_E_ARG, "'page', 'block' and 'sheet' are numbers, 'choices' is an object: id -> what is chosen");
    if (!v->d->in) mine = !vdb_begin(v->d, 0, x, sizeof x);           /* all of it about the same state */
    if ((rc = dr_inputs(&r, inputs))) goto out;
    if (sheet >= 0) { vu_f(&a, "%s", ""); rc = dr_sheet(&r, (uint64_t)g->node[sheet].v.i, start, count ? count : 100, 0, &a, NULL, &about); if (!rc) { vu_f(q->out, "{\"revision\":%llu,\"sheet\":%lld,\"answer\":", VU_U(v->f.rev), (long long)g->node[sheet].v.i); wjb_put(q->out, a.p, a.n); vu_s(q->out, "}"); } goto out; }
    DvObj fresh, *at = page >= 0 ? dv_no(&v->f, (uint64_t)g->node[page].v.i) : &fresh; memset(&fresh, 0, sizeof fresh);
    if (text >= 0) { WJBuf t = {0}; wj_dump(g, (uint64_t)text, 0, &t); fresh.ntext = (uint32_t)t.n; fresh.text = dv_keep(v, &t); fresh.kind = DV_PAGE; fresh.form = 1; fresh.name = (char *)""; }
    if (!at || at->kind != DV_PAGE || at->form != 1) { rc = DQ_NO(q, VU_E_NOTFOUND, "there is no page %lld", (long long)(page >= 0 ? g->node[page].v.i : 0)); goto out; }
    if ((rc = dr_open(&r, at, &o))) goto out;
    int64_t b = -1; { DvWalk w; memset(&w, 0, sizeof w); w.v = v; w.j = &o.j; const int64_t rows = vu_get(&o.j, 0, "rows"); if (dw_t(&w, rows) == WJ_ARR) DW_EACH(&w, rows, l) if (dw_t(&w, (int64_t)l) == WJ_ARR) DW_EACH(&w, (int64_t)l, k) { const int64_t i = dw_t(&w, (int64_t)k) == WJ_OBJ ? vu_get(&o.j, (int64_t)k, "id") : -1; if (dw_t(&w, i) == WJ_INT && o.j.node[i].v.i == g->node[block].v.i) b = (int64_t)k; } }
    char *kind = b < 0 ? NULL : dv_member(v, &o.j, b, "kind"), *table = b < 0 ? NULL : dv_member(v, &o.j, b, "table"), *mode = b < 0 ? NULL : dv_member(v, &o.j, b, "marks"); if (!kind || !strcmp(kind, "hidden")) { rc = DQ_NO(q, VU_E_NOTFOUND, "the page has no block %lld", (long long)g->node[block].v.i); goto out; }
    if ((rc = dr_choices(&r, &o.j, 0, choices, &used))) goto out;
    for (uint32_t k = 0; k < v->f.n && !rc; k++) { const DvObj *p = &v->f.o[k]; if (p->kind != DV_PAGE || p->form != 1 || p == at || !strstr(p->text, "\"all\"")) continue; WJBuf t = {0}; WJDoc j; wj_init(&j); if (dv_seen(v, p, &t) && !wj_parse(&j, t.p, t.n)) rc = dr_choices(&r, &j, p->no, choices, &used); wj_free(&j); free(t.p); }
    if (!rc && choices >= 0 && used != g->node[choices].n / 2) rc = DQ_NO(q, VU_E_ARG, "'choices' names one that this page does not have");
    if (!rc) rc = dr_marks(&r, marks, g->node[block].v.i, mode && !strcmp(mode, "stay") ? 0 : mode && !strcmp(mode, "filter") ? 1 : 2);
    if (rc) goto out;
    { DvWalk w; memset(&w, 0, sizeof w); w.v = v; w.j = &o.j; const int64_t l = vu_get(&o.j, b, "without"); DW_EACH(&w, l, e) { if (dw_t(&w, (int64_t)e) != WJ_INT) continue; for (uint32_t k = 0; k < r.np; k++) if (r.p[k].id && !r.p[k].mark && r.p[k].id == o.j.node[e].v.i) r.p[k].when = r.p[k].prev = NULL; } }
    int parts = 0; about = table;
    if ((!strcmp(kind, "chart") || !strcmp(kind, "cross") || !strcmp(kind, "picture")) && !table) rc = DQ_NO(q, VU_E_ARG, "the block has no table");
    else if (!strcmp(kind, "number")) rc = dr_number(&r, &o, b, &a, &part, &about);
    else if (!strcmp(kind, "chart")) rc = dr_chart(&r, &o, b, table, &a, &part);
    else if (!strcmp(kind, "sheet")) {
        const int64_t s = vu_get(&o.j, b, "sheet"), c = vu_get(&o.j, b, "count"); const uint64_t n = count ? count : c >= 0 && o.j.node[c].t == WJ_INT && o.j.node[c].v.i > 0 && o.j.node[c].v.i <= 100000 ? (uint64_t)o.j.node[c].v.i : 10; const uint64_t no = s >= 0 && o.j.node[s].t == WJ_INT ? (uint64_t)o.j.node[s].v.i : 0;
        rc = dr_sheet(&r, no, start, n, 0, &a, &parts, &about); if (!rc && parts) rc = dr_sheet(&r, no, start, n, DR_PART, &part, NULL, NULL);
    } else if (!strcmp(kind, "cross")) { rc = dr_cross(&r, &o, b, table, start, count ? count : 1000, 0, &a, &parts); if (!rc && parts) rc = dr_cross(&r, &o, b, table, start, count ? count : 1000, DR_PART, &part, NULL); }
    else if (!strcmp(kind, "calculation")) rc = dr_lines(&r, &o, b, &a);
    else if (!strcmp(kind, "whatif")) rc = dr_whatif(&r, &o, b, &a, &about);
    else if (!strcmp(kind, "text")) rc = dr_words(&r, &o, b, &a);
    else if (!strcmp(kind, "picture")) rc = dr_picture(&r, &o, b, table, &a);
    else if (!strcmp(kind, "input")) { const int64_t i = vu_get(&o.j, b, "input"); const DvObj *in = i >= 0 && o.j.node[i].t == WJ_INT ? dv_no(&v->f, (uint64_t)o.j.node[i].v.i) : NULL; if (!in || in->kind != DV_INPUT) rc = DQ_NO(q, VU_E_NOTFOUND, "there is no such input"); else { WJBuf p = {(uint8_t *)r.params, strlen(r.params), 0}; char *is = dr_of(v, &p, in->name); vu_s(&a, "{\"name\":"); vu_q(&a, in->name); vu_s(&a, ",\"value\":"); vu_s(&a, is ? is : "null"); vu_s(&a, "}"); } }
    else if (!strcmp(kind, "line")) vu_s(&a, "{}");
    else rc = DQ_NO(q, VU_E_UNSUPPORTED, "there is no block '%.40s' here", kind);
    if (rc) goto out;
    vu_f(q->out, "{\"revision\":%llu,\"block\":%lld,\"kind\":", VU_U(v->f.rev), (long long)g->node[block].v.i); vu_q(q->out, kind); vu_s(q->out, ",\"answer\":"); wjb_put(q->out, a.p, a.n);
    if (part.n) { vu_s(q->out, ",\"part\":"); wjb_put(q->out, part.p, part.n); }
    vu_s(q->out, ",\"not_reached\":["); int some = 0; const int data = strcmp(kind, "line") && strcmp(kind, "input") && strcmp(kind, "picture");
    for (uint32_t k = 0; k < r.np && data; k++) { const DrPick *p = &r.p[k]; if (!p->when || p->reached || !p->why) continue; vu_s(q->out, some++ ? ",{" : "{"); vu_s(q->out, p->mark ? "\"mark\":" : "\"choice\":"); vu_q(q->out, p->name); vu_s(q->out, ",\"why\":"); vu_q(q->out, p->why); vu_s(q->out, "}"); }
    vu_s(q->out, "]}");
out:
    if (mine) (void)vdb_rollback(v->d, NULL, x, sizeof x);
    free(a.p); free(part.p); wj_free(&o.j); return rc;
}
