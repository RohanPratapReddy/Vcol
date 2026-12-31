/* doubt.c: part of use.c. What may be wrong in a table: found by counting, shown with its rows, and only mended when somebody says so. And pages that were made for another file: what they need, and what of it is
 * here. part.c: a smaller file with only what some pages need */

/* ---- one question to the data. The text of s and its values are gone afterwards */
static void wu_par(WuSql *s, const char *t) {                         /* a text as a value of the command */
    if (s->n == s->cap) { s->cap = s->cap ? 2 * s->cap : 16; s->c = (VdbCell *)conv_xrealloc(s->c, s->cap * sizeof *s->c); s->own = (char **)conv_xrealloc(s->own, s->cap * sizeof *s->own); }
    VdbCell *c = &s->c[s->n]; memset(c, 0, sizeof *c); c->type = VDB_T_TEXT; c->n = strlen(t); s->own[s->n] = vu_dup(t, c->n); c->p = s->own[s->n]; vu_f(&s->s, "$%u", ++s->n);
}
static int wu_sql_ask(const WuAsk *q, const WuData *o, WuSql *s, VdbResult **r) {
    wjb_put(&s->s, "", 1); *r = NULL; vdb_limits(o->d, WAP_MEM, q->stop); const int rc = vdb_query(o->d, (const char *)s->s.p, s->c, s->n, r, WU_ERR(q)); vdb_limits(o->d, 0, q->stop); wu_sql_end(s); return rc;
}
static uint64_t wu_count(VdbResult *r, uint32_t c) { const VdbCell *v = vdb_result_cell(r, 0, c); return v && v->type == VDB_T_INT && v->i > 0 ? (uint64_t)v->i : 0; }
static int wu_float(VdbResult *r, uint32_t c, double *f) { const VdbCell *v = vdb_result_cell(r, 0, c); if (!v || (v->type != VDB_T_INT && v->type != VDB_T_FLOAT)) return 0; *f = v->type == VDB_T_INT ? (double)v->i : v->f; return isfinite(*f) != 0; }
static char *wu_cell_text(VdbResult *r, uint64_t row, uint32_t c) { const VdbCell *v = vdb_result_cell(r, row, c); return v && v->type == VDB_T_TEXT ? vu_dup(v->p, v->n) : NULL; }

/* ---- the findings */
#define WU_SPACES "'^ | $|  '"
#define WU_DAYS "'^[0-9]{4}-[0-9]{2}-[0-9]{2}([T ][0-9:.]+)?$'"
enum { WU_FORMS = 200, WU_NAMED = 100 };                              /* other ways to write a value that are mended at once; values that a condition names */
typedef struct { const WuAsk *q; WuData *o; const char *table; WJBuf *out; uint32_t n; VNames fine; } WuFind;
/* the beginning of one finding: what, a column, a title, rows. note as printf */
__attribute__((format(printf, 6, 7))) static void wu_find(WuFind *f, const char *what, const char *col, const char *title, uint64_t rows, const char *note, ...) {
    char t[400]; va_list a; va_start(a, note); vsnprintf(t, sizeof t, note, a); va_end(a); WJBuf id = {NULL, 0, 0}; vu_s(&id, what); vu_s(&id, ":"); vu_s(&id, col); wjb_put(&id, "", 1);
    vu_s(f->out, f->n++ ? ",{" : "{"); wu_q(f->out, "id", (const char *)id.p); wu_q(f->out, "column", *col ? col : "all columns"); wu_q(f->out, "title", title); wu_n(f->out, "rows", rows); wu_q(f->out, "note", t); free(id.p);
}
static void wu_cond(WJBuf *w, const char *col, const char *is) { vu_s(w, "{\"column\":"); vu_q(w, col); vu_s(w, ",\"is\":"); vu_q(w, is); }
/* the values that stand in the column under this condition, each once: at most `most`, *more: there are others */
static int wu_some(const WuFind *f, const char *col, const char *when, uint32_t most, VNames *n, int *more) {
    WuSql s; VdbResult *r; memset(&s, 0, sizeof s); vu_s(&s.s, "SELECT DISTINCT "); wu_name(&s.s, col); vu_s(&s.s, " FROM "); wu_name(&s.s, f->table); vu_s(&s.s, " WHERE "); vu_s(&s.s, when); vu_f(&s.s, " LIMIT %u", most + 1);
    const int rc = wu_sql_ask(f->q, f->o, &s, &r); const uint64_t m = rc ? 0 : vdb_result_rows(r); *more = m > most; for (uint64_t k = 0; k < m && k < most; k++) { char *t = wu_cell_text(r, k, 0); if (t) vn_add(n, t); free(t); }
    vdb_result_free(r); return rc;
}
static void wu_words_in(WJBuf *w, const char *col, const VNames *n) { wu_cond(w, col, "in"); vu_s(w, ",\"match_case\":true,\"values\":["); for (uint32_t k = 0; k < n->n; k++) { if (k) vu_s(w, ","); vu_q(w, n->c[k]); } vu_s(w, "]}"); }
static void wu_pair(WJBuf *w, int *some, const char *a, const char *b) { vu_s(w, (*some)++ ? ",[" : "["); vu_q(w, a); vu_s(w, ","); vu_q(w, b); vu_s(w, "]"); }

/* a value that is written in several ways, all but the most frequent one: was[k] becomes now[k]. many: more than can be named */
typedef struct { char **was, **now; uint64_t rows; uint32_t n; int many; } WuForms;
static void wu_forms_end(WuForms *f) { for (uint32_t k = 0; k < f->n; k++) { free(f->was[k]); free(f->now[k]); } free(f->was); free(f->now); memset(f, 0, sizeof *f); }
static int wu_forms(const WuAsk *q, WuData *o, const char *table, const char *col, WuForms *f) {
    WuSql s; VdbResult *r; memset(&s, 0, sizeof s); memset(f, 0, sizeof *f); f->was = (char **)edit_xcalloc(WU_FORMS * sizeof *f->was); f->now = (char **)edit_xcalloc(WU_FORMS * sizeof *f->now);
    vu_s(&s.s, "SELECT v, n, l FROM (SELECT v, n, l, count(*) OVER (PARTITION BY l) AS m FROM (SELECT "); wu_name(&s.s, col); vu_s(&s.s, " AS v, count(*) AS n, xl_lower("); wu_name(&s.s, col); vu_s(&s.s, ") AS l FROM "); wu_name(&s.s, table); vu_s(&s.s, " WHERE "); wu_name(&s.s, col);
    vu_s(&s.s, " <> '' GROUP BY "); wu_name(&s.s, col); vu_s(&s.s, ") AS a) AS b WHERE m > 1 ORDER BY l, n DESC, v");
    const int rc = wu_sql_ask(q, o, &s, &r); const uint64_t m = rc ? 0 : vdb_result_rows(r); char *key = NULL, *main = NULL;
    for (uint64_t k = 0; k < m; k++) {
        char *l = wu_cell_text(r, k, 2), *v = wu_cell_text(r, k, 0); const VdbCell *c = vdb_result_cell(r, k, 1); const uint64_t n = c && c->type == VDB_T_INT ? (uint64_t)c->i : 0;
        if (!l || !v) { free(l); free(v); continue; }
        if (!key || strcmp(key, l)) { free(key); free(main); key = l; main = v; continue; }      /* the first one of its kind is the most frequent */
        f->rows += n; if (f->n == WU_FORMS) { f->many = 1; free(v); } else { f->was[f->n] = v; f->now[f->n++] = vu_dup(main, strlen(main)); }
        free(l);
    }
    free(key); free(main); vdb_result_free(r); return rc;
}

/* numbers that a column of texts holds, and days: a word like 007 is no number, and nobody wants to lose its zeros */
static void wu_is_number(WJBuf *w, const char *c) { vu_s(w, "(regexp_like("); wu_name(w, c); vu_s(w, ", '[0-9]') AND NOT regexp_like("); wu_name(w, c); vu_s(w, ", '^\\s*[-+]?0[0-9]') AND try("); wu_name(w, c); vu_s(w, "::double precision) IS NOT NULL)"); }
static void wu_is_day(WJBuf *w, const char *c) { vu_s(w, "(regexp_like("); wu_name(w, c); vu_s(w, ", " WU_DAYS ") AND try("); wu_name(w, c); vu_s(w, "::timestamp) IS NOT NULL)"); }
static void wu_filter(WJBuf *w) { vu_s(w, ", count(*) FILTER (WHERE "); }

/* a column where nearly all values are of one kind, or all of them although it holds texts */
static int wu_kept_as(WuFind *f, const char *c, uint64_t there, uint64_t is, int day, int whole) {
    const char *what = day ? "date" : "number"; char id[20], title[80]; if (!is || is < there - there / 10) return VU_OK;
    WJBuf when = {NULL, 0, 0}, w = {NULL, 0, 0}; VNames n; memset(&n, 0, sizeof n); int more = 0, some = 0; const int all = is == there; void (*say)(WJBuf *, const char *) = day ? wu_is_day : wu_is_number;
    if (!all) { wu_name(&when, c); vu_s(&when, " <> '' AND NOT coalesce("); } say(&when, c); if (!all) vu_s(&when, ", false)"); wjb_put(&when, "", 1);
    int rc = wu_some(f, c, (const char *)when.p, all ? 3 : WU_NAMED, &n, &more);
    if (!rc) {
        snprintf(id, sizeof id, "%s%s", all ? "" : "not", what); snprintf(title, sizeof title, all ? "%ss kept as text" : "Not a %s, as the others are", what); if (all) title[0] = (char)(title[0] - 32);
        if (all) wu_find(f, id, c, title, is, "all of them read as %ss, and sort and add up only when they are", what); else wu_find(f, id, c, title, there - is, "%llu others are %ss%s", VU_U(is), what, more ? ". Not all of these values can be shown at once" : "");
        vu_s(f->out, ",\"where\":"); if (all) { wu_cond(f->out, c, "not_blank"); vu_s(f->out, "}"); } else wu_words_in(f->out, c, &n);
        vu_s(f->out, ",\"now\":["); for (uint32_t k = 0; k < n.n && k < 3; k++) wu_pair(f->out, &some, n.c[k], all ? day ? whole ? "a day" : "a day with its time" : "a number" : day ? "no date" : "no number"); vu_s(f->out, "]");
        if (all) { vu_s(&w, day ? whole ? "date" : "datetime" : "number"); wjb_put(&w, "", 1); vu_s(f->out, day ? ",\"fix\":{\"word\":\"Make them dates\",\"steps\":[{\"do\":\"convert\",\"columns\":[" : ",\"fix\":{\"word\":\"Make them numbers\",\"steps\":[{\"do\":\"convert\",\"columns\":["); vu_q(f->out, c); vu_s(f->out, "],\"to\":"); vu_q(f->out, (const char *)w.p); vu_s(f->out, "}]}"); }
        vu_s(f->out, "}");
    }
    free(when.p); free(w.p); vnames_free(&n); return rc;
}
static int wu_check_text(WuFind *f, const char *c, uint64_t rows, VdbResult *r, uint32_t at, uint32_t clean[4]) {
    const uint64_t blank = wu_count(r, at), spaces = wu_count(r, at + 1), num = wu_count(r, at + 2), day = wu_count(r, at + 3), forms = wu_count(r, at + 4), time = wu_count(r, at + 5), there = rows - blank; int rc = VU_OK, some = 0, more = 0; if (!there) return VU_OK;
    if (spaces) {
        VNames n; memset(&n, 0, sizeof n); WJBuf when = {NULL, 0, 0}; vu_s(&when, "regexp_like("); wu_name(&when, c); vu_s(&when, ", " WU_SPACES ")"); wjb_put(&when, "", 1);
        if (!(rc = wu_some(f, c, (const char *)when.p, 3, &n, &more))) {
            wu_find(f, "spaces", c, "Blanks that nobody sees", spaces, "in front, behind, or more than one between two words"); vu_s(f->out, ",\"where\":"); wu_cond(f->out, c, "regex"); vu_s(f->out, ",\"value\":\"^ | $|  \"},\"now\":[");
            for (uint32_t k = 0; k < n.n; k++) { char *t = vu_dup(n.c[k], strlen(n.c[k])), *o = t; for (const char *p = t; *p; p++) if (*p != ' ' || (o > t && o[-1] != ' ')) *o++ = *p; if (o > t && o[-1] == ' ') o--; *o = 0; wu_pair(f->out, &some, n.c[k], t); free(t); }
            vu_s(f->out, "],\"fix\":{\"word\":\"Take them away\",\"steps\":[{\"do\":\"clean\",\"how\":\"trim\",\"columns\":["); vu_q(f->out, c); vu_s(f->out, "]}]}}");
        }
        free(when.p); vnames_free(&n);
    } else clean[0]++;
    if (!rc && forms) {
        WuForms w; if (!(rc = wu_forms(f->q, f->o, f->table, c, &w)) && w.rows) {
            VNames n; memset(&n, 0, sizeof n); for (uint32_t k = 0; k < w.n; k++) vn_add(&n, w.was[k]); some = 0;
            wu_find(f, "case", c, "The same in other capitals", w.rows, w.many ? "more than %u of them: too many to mend at once" : "%u ways to write what mostly is written in another one", w.many ? (unsigned)WU_FORMS : w.n); vu_s(f->out, ",\"where\":"); wu_words_in(f->out, c, &n);
            vu_s(f->out, ",\"now\":["); for (uint32_t k = 0; k < w.n && k < 5; k++) wu_pair(f->out, &some, w.was[k], w.now[k]); vu_s(f->out, "]");
            if (!w.many) { vu_s(f->out, ",\"fix\":{\"word\":\"Write them alike\",\"steps\":["); for (uint32_t k = 0; k < w.n; k++) { vu_s(f->out, k ? ",{\"do\":\"replace\",\"columns\":[" : "{\"do\":\"replace\",\"columns\":["); vu_q(f->out, c); vu_s(f->out, "],\"old\":"); vu_q(f->out, w.was[k]); vu_s(f->out, ",\"new\":"); vu_q(f->out, w.now[k]); vu_s(f->out, ",\"whole\":true,\"match_case\":true}"); } vu_s(f->out, "]}"); }
            vu_s(f->out, "}"); vnames_free(&n);
        }
        wu_forms_end(&w);
    } else if (!rc) clean[1]++;
    const uint32_t was = f->n; if (!rc && there >= 3 && num) rc = wu_kept_as(f, c, there, num, 0, 0); if (!rc && there >= 3 && day) rc = wu_kept_as(f, c, there, day, 1, !time); if (f->n == was) clean[2]++;
    return rc;
}
static int wu_check_number(WuFind *f, const char *c, VdbResult *r, uint32_t at, uint32_t clean[4]) {
    double a, b, lo, hi; if (!wu_float(r, at + 1, &a) || !wu_float(r, at + 2, &b) || !wu_float(r, at + 3, &lo) || !wu_float(r, at + 4, &hi)) return VU_OK;
    const double w = 3 * (b - a), low = a - w, top = b + w; if (!(w > 0) || !isfinite(w) || (lo >= low && hi <= top)) { clean[3]++; return VU_OK; }      /* three times the width of the middle half away from it */
    char x[40], y[40]; snprintf(x, sizeof x, "%.12g", low); snprintf(y, sizeof y, "%.12g", top); WuSql s; VdbResult *n; memset(&s, 0, sizeof s); vu_s(&s.s, "SELECT count(*) FROM "); wu_name(&s.s, f->table); vu_s(&s.s, " WHERE "); wu_name(&s.s, c); vu_f(&s.s, " < %s OR ", x); wu_name(&s.s, c); vu_f(&s.s, " > %s", y);
    const int rc = wu_sql_ask(f->q, f->o, &s, &n); const uint64_t many = rc ? 0 : wu_count(n, 0); vdb_result_free(n); if (rc) return rc;
    if (!many) { clean[3]++; return VU_OK; }
    wu_find(f, "far", c, "Far from the others", many, lo < low && hi > top ? "less than %s or more than %s. Half of all values lie between %.12g and %.12g" : lo < low ? "less than %s%.0s. Half of all values lie between %.12g and %.12g" : "%.0smore than %s. Half of all values lie between %.12g and %.12g", x, y, a, b);
    vu_s(f->out, ",\"where\":"); if (lo < low && hi > top) vu_s(f->out, "{\"any\":["); if (lo < low) { wu_cond(f->out, c, "less"); vu_f(f->out, ",\"value\":%s}", x); } if (lo < low && hi > top) vu_s(f->out, ","); if (hi > top) { wu_cond(f->out, c, "greater"); vu_f(f->out, ",\"value\":%s}", y); } if (lo < low && hi > top) vu_s(f->out, "]}");
    vu_s(f->out, "}"); return VU_OK;
}
/* rows that are there more than once, as the step "unique" sees them */
static int wu_check_twice(WuFind *f, const VNames *cols, char *const *type, uint64_t rows) {
    const WuAsk *q = f->q; WJBuf w = {NULL, 0, 0}; WJDoc d; int64_t x = -1; vu_s(&w, "{\"do\":\"run\",\"count\":0,\"total\":true"); wu_q(&w, "table", f->table); vu_s(&w, ",\"steps\":[{\"do\":\"unique\"}]"); int rc = wu_engine(q, f->o, &w, &d, NULL, &x); const uint64_t once = rc ? 0 : (uint64_t)vj_int(&d, x, "total", (int64_t)rows); wj_free(&d);
    if (rc) { free(w.p); const int gone = q->err && rc != VU_E_LIMIT && rc != VU_E_UNSUPPORTED && rc != VU_E_ARG; if (gone || wu_left(q)) return rc; *q->err = 0; vt_code = 0; vn_add(&f->fine, rc == VU_E_LIMIT ? "Not looked at: rows that are there twice, the table is too large for it" : "Not looked at: rows that are there twice, a column holds what cannot be compared"); return VU_OK; }
    if (once >= rows) { vn_add(&f->fine, "No row is there twice"); free(w.p); return VU_OK; }
    wu_find(f, "twice", "", "Rows that are there twice", rows - once, "each of them is a copy of another row, whatever the capitals");
    /* a condition names the first ones by their values */
    w.n = 0; vu_s(&w, "{\"do\":\"run\",\"count\":20"); wu_q(&w, "table", f->table); vu_s(&w, ",\"steps\":["); int text = 0;
    for (uint32_t k = 0; k < cols->n; k++) if (type[k] && !strcmp(type[k], "text")) { vu_s(&w, text++ ? "," : "{\"do\":\"clean\",\"how\":\"lower\",\"columns\":["); vu_q(&w, cols->c[k]); }
    vu_s(&w, text ? "]},{\"do\":\"group\",\"by\":[" : "{\"do\":\"group\",\"by\":["); for (uint32_t k = 0; k < cols->n; k++) { if (k) vu_s(&w, ","); vu_q(&w, cols->c[k]); } char name[24] = "copies"; while (vn_has(cols, name)) strcat(name, "_");
    WJBuf rows_of = {NULL, 0, 0}; vu_s(&rows_of, "ROWS("); dt_col(&rows_of, cols->c[0], 0); vu_s(&rows_of, ")"); wjb_put(&rows_of, "", 1); vu_s(&w, "],\"values\":[{"); wu_q(&w, "formula", (const char *)rows_of.p); free(rows_of.p); vu_s(&w, ",\"name\":"); vu_q(&w, name); vu_s(&w, "}]},{\"do\":\"filter\",\"where\":"); wu_cond(&w, name, "greater"); vu_s(&w, ",\"value\":1}}]"); int64_t l = -1; rc = wu_engine(q, f->o, &w, &d, "rows", &l);
    if (!rc) {
        uint64_t at = (uint64_t)l + 1; const uint32_t n = d.node[l].n; vu_s(f->out, ",\"where\":{\"any\":[");
        for (uint32_t k = 0; k < n; k++, at = wj_next(&d, at)) { uint64_t v = at + 1; vu_s(f->out, k ? ",{\"all\":[" : "{\"all\":["); for (uint32_t c = 0; c < cols->n; c++, v = wj_next(&d, v)) { if (c) vu_s(f->out, ","); const int none = d.node[v].t == WJ_NULL; wu_cond(f->out, cols->c[c], none ? "blank" : "equals"); if (!none) { vu_s(f->out, ",\"value\":"); wj_dump(&d, v, 0, f->out); } vu_s(f->out, "}"); } vu_s(f->out, "]}"); }
        vu_s(f->out, "]},\"fix\":{\"word\":\"Keep one of each\",\"steps\":[{\"do\":\"unique\"}]}}");
    }
    wj_free(&d); free(w.p); return rc;
}
static int wu_check(const WuAsk *q, WJBuf *out) {
    WuData o; char *table = NULL; int rc = wu_open(q, 0, &o, &table); if (rc) { free(table); return rc; }
    WuFind f; memset(&f, 0, sizeof f); f.q = q; f.o = &o; f.table = table; f.out = out; const int64_t tab = wu_listed(&o, table); const uint64_t rows = (uint64_t)vj_int(&o.j, tab, "rows", 0);
    WJBuf w = {NULL, 0, 0}; WJDoc d; int64_t l = -1; vu_s(&w, "{\"do\":\"columns\""); wu_q(&w, "table", table); rc = wu_engine(q, &o, &w, &d, "columns", &l); free(w.p); const uint32_t n = rc ? 0 : d.node[l].n;
    VNames cols; memset(&cols, 0, sizeof cols); char **type = (char **)edit_xcalloc((n + 1ull) * sizeof *type); uint64_t at = (uint64_t)l + 1; for (uint32_t k = 0; k < n; k++, at = wj_next(&d, at)) { char *c = vj_dup(&d, ov_get(&d, (int64_t)at, "name")); vn_add(&cols, c ? c : ""); free(c); type[k] = vj_dup(&d, ov_get(&d, (int64_t)at, "type")); }
    wj_free(&d); vu_s(out, "{"); wu_n(out, "rows", rows); wu_n(out, "columns", n); vu_s(out, ",\"findings\":["); uint32_t full = 0, clean[4] = {0, 0, 0, 0}, days = 0, late = 0, texts = 0, nums = 0;
    if (!rc && rows && n) rc = wu_check_twice(&f, &cols, type, rows);
    for (uint32_t k = 0; k < n && !rc && rows; k++) {
        wu_tell((void *)(uintptr_t)q, k + 1, n + 1ull); if ((rc = wu_left(q))) break;
        const char *c = cols.c[k], *t = type[k] ? type[k] : ""; const int text = !strcmp(t, "text"), num = !strcmp(t, "number"), day = !strcmp(t, "date") || !strcmp(t, "datetime"); WuSql s; VdbResult *r; memset(&s, 0, sizeof s);
        vu_s(&s.s, "SELECT count(*) FILTER (WHERE "); wu_name(&s.s, c); vu_s(&s.s, " IS NULL"); if (text) { vu_s(&s.s, " OR "); wu_name(&s.s, c); vu_s(&s.s, " = ''"); } vu_s(&s.s, ")");
        if (text) {
            wu_filter(&s.s); vu_s(&s.s, "regexp_like("); wu_name(&s.s, c); vu_s(&s.s, ", " WU_SPACES "))"); wu_filter(&s.s); wu_is_number(&s.s, c); vu_s(&s.s, ")"); wu_filter(&s.s); wu_is_day(&s.s, c); vu_s(&s.s, ")");
            vu_s(&s.s, ", count(DISTINCT "); wu_name(&s.s, c); vu_s(&s.s, ") - count(DISTINCT xl_lower("); wu_name(&s.s, c); vu_s(&s.s, "))"); wu_filter(&s.s); vu_s(&s.s, "length("); wu_name(&s.s, c); vu_s(&s.s, ") > 10)");
        } else if (num) { for (int z = 0; z < 2; z++) { vu_s(&s.s, z ? ", percentile_cont(0.75) WITHIN GROUP (ORDER BY " : ", percentile_cont(0.25) WITHIN GROUP (ORDER BY "); wu_name(&s.s, c); vu_s(&s.s, "::double precision)"); } vu_s(&s.s, ", min("); wu_name(&s.s, c); vu_s(&s.s, "::double precision), max("); wu_name(&s.s, c); vu_s(&s.s, "::double precision)"); }
        else if (day) { wu_filter(&s.s); wu_name(&s.s, c); vu_s(&s.s, " < DATE '1900-01-01')"); wu_filter(&s.s); wu_name(&s.s, c); vu_s(&s.s, " >= DATE '2100-01-01')"); }
        vu_s(&s.s, " FROM "); wu_name(&s.s, table); if ((rc = wu_sql_ask(q, &o, &s, &r))) { vdb_result_free(r); break; }
        const uint64_t blank = wu_count(r, 0);
        if (blank) { const int all = blank == rows; char a[40], b[40]; int some = 0; wu_find(&f, "empty", c, all ? "Nothing in it" : blank * 2 > rows ? "Many empty cells" : "Empty cells", blank, "%llu of %llu have no value", VU_U(blank), VU_U(rows)); vu_s(out, ",\"where\":"); wu_cond(out, c, "blank"); snprintf(a, sizeof a, "%llu", VU_U(rows - blank)); snprintf(b, sizeof b, "%llu", VU_U(blank)); vu_s(out, "},\"now\":["); wu_pair(out, &some, "with a value", a); wu_pair(out, &some, "empty", b); vu_s(out, "]}"); }
        else full++;
        if (text) { texts++; rc = wu_check_text(&f, c, rows, r, 0, clean); }
        else if (num) { nums++; rc = wu_check_number(&f, c, r, 0, clean); }
        else if (day) {
            days++; const uint64_t a = wu_count(r, 1), z = wu_count(r, 2);
            if (a + z) { late++; wu_find(&f, "time", c, "Far in the past or the future", a + z, "%llu before 1900, %llu from 2100 on: often a wrong digit", VU_U(a), VU_U(z)); vu_s(out, ",\"where\":{\"any\":["); wu_cond(out, c, "less"); vu_s(out, ",\"value\":\"1900-01-01\"},"); wu_cond(out, c, "at_least"); vu_s(out, ",\"value\":\"2100-01-01\"}]}}"); }
        }
        vdb_result_free(r);
    }
    /* a key that only the pages know: the data does not look after it */
    if (!rc && rows) {
        const int64_t rules = ov_get(&o.j, tab, "rules"), key = rules < 0 ? -1 : ov_get(&o.j, rules, "key"); VNames kc; memset(&kc, 0, sizeof kc); int kept = key >= 0 && o.j.node[key].t == WJ_ARR && o.j.node[key].n; Dv v; memset(&v, 0, sizeof v); v.d = o.d; char *p = dv_path(o.path), e[300];
        if (kept) vn_add(&f.fine, "Every key is there once: the data looks after it");
        else if (!dv_read(p, 1, &v.f, e, sizeof e)) for (uint32_t k = 0; k < v.f.n; k++) if (v.f.o[k].kind == DV_TABLE && v.f.o[k].form == 1 && !strcmp(v.f.o[k].name, table)) { WJDoc j; wj_init(&j); const int64_t a = wj_parse(&j, (const uint8_t *)v.f.o[k].text, v.f.o[k].ntext), y = a < 0 ? -1 : vu_get(&j, a, "key"); uint64_t z = (uint64_t)y + 1; for (uint64_t i = 0; y >= 0 && j.node[y].t == WJ_ARR && i < j.node[y].n; i++, z = wj_next(&j, z)) { char *c = vj_dup(&j, (int64_t)z); if (c && vn_has(&cols, c)) vn_add(&kc, c); free(c); } wj_free(&j); }
        vt_code = 0; dv_free(&v.f); dv_end(&v); free(p);
        if (kc.n == 1) {
            WuSql s; VdbResult *r; memset(&s, 0, sizeof s); vu_s(&s.s, "SELECT count("); wu_name(&s.s, kc.c[0]); vu_s(&s.s, "), count(DISTINCT "); wu_name(&s.s, kc.c[0]); vu_s(&s.s, ") FROM "); wu_name(&s.s, table); rc = wu_sql_ask(q, &o, &s, &r); const uint64_t a = rc ? 0 : wu_count(r, 0), b = rc ? 0 : wu_count(r, 1); vdb_result_free(r);
            if (a > b) { wu_find(&f, "key", kc.c[0], "The key is there more than once", a - b, "the pages take it for the name of one row, and find several"); vu_s(out, ",\"where\":"); wu_cond(out, kc.c[0], "duplicate"); vu_s(out, "}}"); } else if (!rc) vn_add(&f.fine, "Every key is there once");
        }
        vnames_free(&kc);
    }
    vu_s(out, "],\"fine\":[");
    if (rows && full == n) vn_add(&f.fine, "No cell is empty");
    if (texts && clean[0] == texts) vn_add(&f.fine, "No text has blanks that nobody sees");
    if (texts && clean[1] == texts) vn_add(&f.fine, "No text is written in several ways");
    if (texts && clean[2] == texts) vn_add(&f.fine, "No number and no date is kept as text");
    if (nums && clean[3] == nums) vn_add(&f.fine, "No number lies far from the others");
    if (days && !late) vn_add(&f.fine, "All dates lie between 1900 and 2100");
    for (uint32_t k = 0; k < f.fine.n; k++) { if (k) vu_s(out, ","); vu_q(out, f.fine.c[k]); }
    vu_s(out, "]}"); for (uint32_t k = 0; k < n; k++) free(type[k]);
    free(type); vnames_free(&cols); vnames_free(&f.fine); wu_data_end(&o); free(table); return rc;
}

/* ---- mending. Nothing is taken from the page but which finding: what it means is found again here */
static int wu_plain_op(const WuAsk *q, const WuData *o, const char *table, W5Op *op, const char *etag) {      /* one change of a plain file that nobody else changed since */
    char now[80]; int rc = vu_etag(o->path, 0, now, WU_ERR(q)); if (rc) return rc; if (strcmp(now, etag)) return vu_fail(WU_ERR(q), VU_E_CONFLICT, "somebody changed the file meanwhile. Nothing was changed: check it again");
    W5Write *w = w5_change_options(0, NULL, NULL, 0, NULL); if (!w) return vu_fail(WU_ERR(q), VU_E_OTHER, "no memory");
    char *at = wu_plain_at(o, o->path, table); if (w5_apply(at, op, 1, w, WU_ERR(q))) rc = vpt_w5(q->err, VU_E_DATA); free(at); free(w); return rc;
}
static int wu_mend_text(const WuAsk *q, WuData *o, const char *table, const char *col, const WuForms *f, const char *etag, uint64_t *rows) {      /* f NULL: the blanks */
    WuSql s; int rc; memset(&s, 0, sizeof s); vu_s(&s.s, o->plain ? "SELECT CASE WHEN " : "UPDATE "); if (!o->plain) { wu_name(&s.s, table); vu_s(&s.s, " SET "); wu_name(&s.s, col); vu_s(&s.s, " = "); }
    for (int turn = o->plain ? 0 : 1; turn < 3; turn++) {              /* which rows, what it becomes, which rows */
        if (turn == 2) vu_s(&s.s, o->plain ? " END FROM " : " WHERE ");
        if (turn == 2 && o->plain) { wu_name(&s.s, table); break; }
        if (turn == 1 && o->plain) vu_s(&s.s, " THEN ");
        if (turn == 1) { if (!f) { vu_s(&s.s, "xl_trim("); wu_name(&s.s, col); vu_s(&s.s, ")"); } else { vu_s(&s.s, "CASE "); wu_name(&s.s, col); for (uint32_t k = 0; k < f->n; k++) { vu_s(&s.s, " WHEN "); wu_par(&s, f->was[k]); vu_s(&s.s, " THEN "); wu_par(&s, f->now[k]); } vu_s(&s.s, " END"); } continue; }
        if (!f) { vu_s(&s.s, "regexp_like("); wu_name(&s.s, col); vu_s(&s.s, ", " WU_SPACES ")"); } else { wu_name(&s.s, col); vu_s(&s.s, " IN ("); for (uint32_t k = 0; k < f->n; k++) { if (k) vu_s(&s.s, ", "); wu_par(&s, f->was[k]); } vu_s(&s.s, ")"); }
    }
    VdbResult *r = NULL;
    if (!o->plain) { wjb_put(&s.s, "", 1); rc = vdb_exec(o->d, (const char *)s.s.p, s.c, s.n, NULL, &r, WU_ERR(q)); if (!rc) *rows = vdb_result_changed(r); wu_sql_end(&s); vdb_result_free(r); return rc; }
    if ((rc = wu_sql_ask(q, o, &s, &r))) { vdb_result_free(r); return rc; }
    const uint64_t n = vdb_result_rows(r); WuCol c; memset(&c, 0, sizeof c); c.name = vu_dup(col, strlen(col)); uint64_t *no = NULL, cap = 0;
    for (uint64_t k = 0; k < n; k++) { const VdbCell *v = vdb_result_cell(r, k, 0); if (!v || v->type != VDB_T_TEXT) continue; if (c.n == cap) { cap = cap ? 2 * cap : 256; no = (uint64_t *)conv_xrealloc(no, (size_t)cap * 8); } no[c.n] = k; wu_col_put(&c, v->p, v->n, 1); }
    vdb_result_free(r); *rows = c.n;
    if (c.n) { VuSchema t; VuBatch b; char *at = wu_plain_at(o, o->path, table); memset(&t, 0, sizeof t); if (!(rc = wu_schema(q, o, at, table, &t)) && !(rc = wu_fit(q, &c, 1, &t, &b))) { W5Op op; memset(&op, 0, sizeof op); op.op = W5OP_UPDATE; op.rows = no; op.nrows = c.n; op.in = b.in; op.ncols = 1; rc = wu_plain_op(q, o, table, &op, etag); vu_batch_free(&b); } vu_schema_free(&t); free(at); }
    free(no); wu_col_end(&c); return rc;
}
static int wu_mend_twice(const WuAsk *q, WuData *o, const char *table, const char *etag, uint64_t *rows) {      /* the first one of each stays */
    WJBuf w = {NULL, 0, 0}, key = {NULL, 0, 0}; WJDoc d; int64_t l = -1; vu_s(&w, "{\"do\":\"columns\""); wu_q(&w, "table", table); int rc = wu_engine(q, o, &w, &d, "columns", &l); free(w.p); WuSql s; memset(&s, 0, sizeof s); vu_s(&s.s, "SELECT "); uint64_t at = (uint64_t)l + 1; const uint32_t nc = rc ? 0 : d.node[l].n;
    for (uint32_t k = 0; k < nc; k++, at = wj_next(&d, at)) { char *c = vj_dup(&d, ov_get(&d, (int64_t)at, "name")), *t = vj_dup(&d, ov_get(&d, (int64_t)at, "type")); const int text = t && !strcmp(t, "text"); if (k) vu_s(&s.s, ", "); if (text) vu_s(&s.s, "xl_lower("); wu_name(&s.s, c ? c : ""); vu_s(&s.s, text ? ")" : "::text"); free(c); free(t); }
    wj_free(&d); vu_s(&s.s, " FROM "); wu_name(&s.s, table); VdbResult *r = NULL; if (rc) wu_sql_end(&s); else rc = wu_sql_ask(q, o, &s, &r);
    uint64_t *no = NULL, n = 0, cap = 0; const uint64_t m = rc ? 0 : vdb_result_rows(r); W5Map map; w5map_init(&map);
    for (uint64_t k = 0; k < m && !rc; k++) {
        key.n = 0; for (uint32_t c = 0; c < nc; c++) { const VdbCell *v = vdb_result_cell(r, k, c); const uint64_t len = v && v->type != VDB_T_NULL ? v->n : UINT64_MAX; wjb_put(&key, &len, 8); if (len != UINT64_MAX && len) wjb_put(&key, v->p, len); }
        int fresh = 0; (void)w5map_put(&map, key.p, key.n, &fresh); if (!fresh) { if (n == cap) { cap = cap ? 2 * cap : 256; no = (uint64_t *)conv_xrealloc(no, (size_t)cap * 8); } no[n++] = k; }
        if (!(k % 65536)) { wu_tell((void *)(uintptr_t)q, k, m); rc = wu_left(q); }
    }
    vdb_result_free(r); *rows = n;
    if (!rc && n) { W5Op op; memset(&op, 0, sizeof op); op.op = W5OP_DELETE; op.rows = no; op.nrows = n; rc = o->plain ? wu_plain_op(q, o, table, &op, etag) : vdb_change(o->d, table, &op, 1, WU_ERR(q)); }
    w5map_free(&map); free(key.p); free(no); return rc;
}
static int wu_mend_it(const WuAsk *q, WJBuf *out) {
    char *id = wu_text(q, "id"), *table = NULL; char *col = id ? strchr(id, ':') : NULL; WuData o; uint64_t rows = 0; if (col) *col++ = 0;
    static const char *const ways[] = {"spaces", "case", "number", "date", "twice"}; int way = 0; while (col && way < 5 && strcmp(ways[way], id)) way++;
    int rc = !col || way == 5 || (way < 4 && !*col) ? vu_fail(WU_ERR(q), VU_E_ARG, "nothing here can mend that by itself") : wu_yes(q, "also") ? vu_fail(WU_ERR(q), VU_E_UNSUPPORTED, "new rows are not mended by themselves") : VU_OK;
    if (rc || (rc = wu_open(q, 1, &o, &table))) { free(id); free(table); return rc; }
    const int64_t tab = wu_listed(&o, table); char etag[80] = "", type[12] = ""; int bad = 0;
    if (o.plain) rc = vu_etag(o.path, 0, etag, WU_ERR(q)); else if (way != 2 && way != 3) rc = vdb_begin(o.d, 1, WU_ERR(q));
    if (!rc && way == 4 && !o.plain && vj_int(&o.j, tab, "partitions", 0) > 0) rc = vu_fail(WU_ERR(q), VU_E_UNSUPPORTED, "its rows lie in parts: take the step in a sheet, and make a table of it");
    if (!rc && way == 0) rc = wu_mend_text(q, &o, table, col, NULL, etag, &rows);
    if (!rc && way == 1) { WuForms f; if (!(rc = wu_forms(q, &o, table, col, &f)) && f.many) rc = vu_fail(WU_ERR(q), VU_E_LIMIT, "more than %d ways to write something: too many at once", WU_FORMS); if (!rc && f.n) rc = wu_mend_text(q, &o, table, col, &f, etag, &rows); wu_forms_end(&f); }
    if (!rc && (way == 2 || way == 3)) {                              /* the column gets the type that all of its values have */
        WuSql s; VdbResult *r; memset(&s, 0, sizeof s); vu_s(&s.s, "SELECT count(*) FILTER (WHERE "); wu_name(&s.s, col); vu_s(&s.s, " <> '')"); wu_filter(&s.s); if (way == 2) wu_is_number(&s.s, col); else wu_is_day(&s.s, col); vu_s(&s.s, ")"); wu_filter(&s.s); vu_s(&s.s, "length("); wu_name(&s.s, col); vu_s(&s.s, ") > 10)"); wu_filter(&s.s); wu_name(&s.s, col); vu_s(&s.s, " = '') FROM "); wu_name(&s.s, table);
        if (!(rc = wu_sql_ask(q, &o, &s, &r))) { rows = wu_count(r, 0); bad = rows != wu_count(r, 1); snprintf(type, sizeof type, "%s", way == 2 ? "number" : wu_count(r, 2) ? "datetime" : "date"); if (!bad && wu_count(r, 3)) rc = vu_fail(WU_ERR(q), VU_E_DATA, "some cells hold a text without letters, which is no %s: empty them first", way == 2 ? "number" : "date"); } vdb_result_free(r);
        if (!rc && bad) rc = vu_fail(WU_ERR(q), VU_E_CONFLICT, "not all of them are %ss any more: check it again", way == 2 ? "number" : "date");
    }
    if (!rc && way == 4) rc = wu_mend_twice(q, &o, table, etag, &rows);
    if (!rc && !o.plain && way != 2 && way != 3) rc = vdb_commit(o.d, WU_ERR(q));
    char *db = o.plain || !o.d->use ? NULL : vu_dup(o.d->use, strlen(o.d->use)); wu_data_end(&o);
    if (!rc && *type) {
        WuAsk z = wu_twin(q); WJBuf w = {NULL, 0, 0}, none = {NULL, 0, 0}; vu_s(&w, "{\"do\":\"column\",\"what\":\"type\""); wu_q(&w, "table", table); wu_q(&w, "column", col); wu_q(&w, "type", type); if (db) wu_q(&w, "database", db); vu_s(&w, "}"); wj_init(&z.d); z.x = wj_parse(&z.d, w.p, w.n); char what[] = "column"; z.what = what; rc = wu_column(&z, &none); wj_free(&z.d); free(w.p); free(none.p);
    }
    if (!rc) { vu_s(out, "{"); wu_n(out, "rows", rows); vu_s(out, "}"); }
    free(db); free(id); free(table); return rc;
}
