/* excel.c: the rows of a query as an Excel file, with the conditional formats of a sheet ("do": "excel" in blocks.h). A rule that Excel can work out itself becomes one of its own rules and goes on
 * working when cells change there. For any other the cells for which it holds now are named. Part of blocks.c */

/* what is known of the columns that are written. odd: BX_ of its values, which decide whether a condition means the same in Excel */
enum { BX_NONE = 1, BX_TEXT = 2, BX_OLD = 4, BX_ODD = 8, BX_MOST = 8000, BX_AREAS = 500 };      /* cells without a value; numbers that are texts there, being too long; dates before 1900; texts that are empty or look like numbers; bytes of a formula; areas of one entry */
typedef struct { Bl *b; VdbResult *r; BlCol *c; uint32_t nc; uint8_t *odd; uint64_t rows; WJBuf hex; char num[64]; } BxSheet;

static int64_t bx_days(int y, int m, int d) { y -= m <= 2; const int64_t e = (y >= 0 ? y : y - 399) / 400; const int64_t yo = y - e * 400, dy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1; return e * 146097 + yo * 365 + yo / 4 - yo / 100 + dy - 719468; }      /* since 1970 */
/* "2024-05-06", perhaps with " 07:08:09.123" -> 1; 2: with a time. Anything else, a time zone as well: 0 */
static int bx_date(const char *p, uint64_t n, int64_t *day, int64_t *ms) {
    char t[40]; int y, m, d, h, i, s, len = 0; if (n < 10 || n >= sizeof t) return 0; memcpy(t, p, n); t[n] = 0; *ms = 0;
    if (sscanf(t, "%4d-%2d-%2d%n", &y, &m, &d, &len) != 3 || len != 10 || m < 1 || m > 12 || d < 1 || d > 31) return 0;
    *day = bx_days(y, m, d); if (!t[10]) return 1;
    len = 0; if ((t[10] != ' ' && t[10] != 'T') || sscanf(t + 11, "%2d:%2d:%2d%n", &h, &i, &s, &len) != 3 || len != 8 || h > 23 || i > 59 || s > 59 || h < 0 || i < 0 || s < 0) return 0;
    *ms = ((h * 60ll + i) * 60 + s) * 1000; const char *f = t + 19; if (!*f) return 2;
    if (*f++ != '.' || !*f || strspn(f, "0123456789") != strlen(f)) return 0;
    for (int k = 0, by = 100; f[k]; k++, by /= 10) { if (k > 2 && f[k] != '0') return 0; *ms += (f[k] - '0') * by; }      /* finer than Excel keeps it: a text */
    return 2;
}
static int bx_value(void *arg, uint64_t row, uint32_t col, W5XlCell *o) {
    BxSheet *s = (BxSheet *)arg; const VdbCell *c = vdb_result_cell(s->r, row, col); if (!c) return -1; o->t = 0; o->p = (const uint8_t *)c->p; o->n = c->n;
    switch (c->type) {
    case VDB_T_NULL: s->odd[col] |= BX_NONE; return 0;
    case VDB_T_BOOL: o->t = 'b'; o->n = c->i != 0; return 0;
    case VDB_T_INT: o->t = 'n'; o->p = (const uint8_t *)s->num; o->n = (uint64_t)snprintf(s->num, sizeof s->num, "%lld", (long long)c->i); break;
    case VDB_T_FLOAT: if (!isfinite(c->f)) { o->t = 'e'; s->odd[col] |= BX_NONE; return 0; } s->hex.n = 0; wj_float(c->f, &s->hex); o->t = 'n'; o->p = s->hex.p; o->n = s->hex.n; return 0;
    case VDB_T_DECIMAL: o->t = 'n'; break;
    case VDB_T_DATE: { const int k = bx_date(c->p, c->n, &o->day, &o->ms); if (k && o->day >= -25567 && o->day <= 2932896) { o->t = k == 1 ? 'd' : 't'; if (o->day < -25508) s->odd[col] |= BX_OLD; } else { o->t = 's'; s->odd[col] |= BX_OLD; } return 0; }
    case VDB_T_BYTES: s->hex.n = 0; for (uint64_t k = 0; k < c->n && k < 40000; k++) { static const char h[] = "0123456789abcdef"; const char t[2] = {h[(uint8_t)c->p[k] >> 4], h[c->p[k] & 15]}; wjb_put(&s->hex, t, 2); } o->t = 's'; o->p = s->hex.p; o->n = s->hex.n; return 0;
    default: { double x; o->t = 's'; if (!c->n || (c->n < 40 && c->p[0] < 'A' && bl_number(bl_dup(s->b, c->p, c->n), &x))) s->odd[col] |= BX_ODD; return 0; }
    }
    if (xl_digits(o->p, o->n) > 15) { o->t = 's'; s->odd[col] |= BX_TEXT; }
    return 0;
}

/* ---------------------------------------------------------------- a condition as a formula of Excel, for the row 2. 1: written, 0: it would not mean the same there */

static int bx_quote(WJBuf *w, const char *t) {                       /* a text in a formula: at most 255 characters */
    if (strlen(t) > 255) return 0;
    vu_s(w, "\""); for (; *t; t++) { if ((uint8_t)*t < 32) return 0; if (*t == '"') vu_s(w, "\""); wjb_put(w, t, 1); } vu_s(w, "\""); return 1;
}
static int bx_day(WJBuf *w, const char *t, int more) {               /* a whole day from 1900-03-01 on, before which Excel counts one that never was */
    int64_t d, ms; char q[40]; if (strlen(t) != 10 || bx_date(t, 10, &d, &ms) != 1 || d < -25508 || d > 2932895) return 0;
    snprintf(q, sizeof q, more ? "DATE(%d,%d,%d)+1" : "DATE(%d,%d,%d)", atoi(t), atoi(t + 5), atoi(t + 8)); vu_s(w, q); return 1;
}
static int bx_col(const BxSheet *s, const char *name, char x[16]) {  /* "$C2" */
    const int k = name ? bl_col(s->c, s->nc, name) : -1; if (k < 0) return -1;
    char l[8]; xl_letters((uint32_t)k, l); snprintf(x, 16, "$%s2", l); return k;
}
static int bx_period(WJBuf *w, const char *x, const char *t, uint64_t n) {
    static const char *const units[] = {"day", "week", "month", "quarter", "year"}, *const months[] = {"january", "february", "march", "april", "may", "june", "july", "august", "september", "october", "november", "december"};
    int k = 9, u = 0; if (!strcmp(t, "today")) k = 0; else if (!strcmp(t, "yesterday")) k = -1; else if (!strcmp(t, "tomorrow")) k = 1;
    else if (!strncmp(t, "this_", 5) || !strncmp(t, "last_", 5) || !strncmp(t, "next_", 5)) for (int i = 1; i < 5; i++) if (!strcmp(t + 5, units[i])) { u = i; k = *t == 't' ? 0 : *t == 'l' ? -1 : 1; }
    char lo[120], hi[120]; const unsigned m = n > 1000000 ? 1000000 : (unsigned)n;
    if (k < 9) for (int i = 0; i < 2; i++) {
        char *o = i ? hi : lo; const int z = k + i;
        if (u == 0) snprintf(o, 120, "TODAY()%+d", z); else if (u == 1) snprintf(o, 120, "TODAY()-WEEKDAY(TODAY(),3)%+d", z * 7); else if (u == 2) snprintf(o, 120, "DATE(YEAR(TODAY()),MONTH(TODAY())%+d,1)", z);      /* a week begins on Monday */
        else if (u == 3) snprintf(o, 120, "DATE(YEAR(TODAY()),INT((MONTH(TODAY())-1)/3)*3%+d,1)", 1 + z * 3); else snprintf(o, 120, "DATE(YEAR(TODAY())%+d,1,1)", z);
    } else if (!strcmp(t, "year_to_date")) { strcpy(lo, "DATE(YEAR(TODAY()),1,1)"); strcpy(hi, "TODAY()+1"); }
    else if (!strcmp(t, "last_days")) { snprintf(lo, sizeof lo, "TODAY()-%u", m ? m - 1 : 0); strcpy(hi, "TODAY()+1"); }
    else if (!strcmp(t, "next_days")) { strcpy(lo, "TODAY()+1"); snprintf(hi, sizeof hi, "TODAY()+%u", m + 1); }
    else {
        if (t[0] == 'q' && t[1] >= '1' && t[1] <= '4' && !t[2]) { bl_f(w, "AND(ISNUMBER(%s),INT((MONTH(%s)+2)/3)=%u)", x, x, (unsigned)(t[1] - '0')); return 1; }
        for (uint32_t i = 0; i < 12; i++) if (!strcmp(t, months[i])) { bl_f(w, "AND(ISNUMBER(%s),MONTH(%s)=%u)", x, x, i + 1); return 1; }
        return 0;
    }
    bl_f(w, "AND(ISNUMBER(%s),%s>=%s,%s<%s)", x, x, lo, x, hi); return 1;
}
/* {"column", "is", ..}, as bl_one has it. An empty cell counts as 0 in a comparison of Excel, so every one asks first whether there is a number */
static int bx_one(BxSheet *s, int64_t o, WJBuf *w) {
    Bl *b = s->b; char x[16], z[40]; const int k = bx_col(s, bo_str(b, o, "column"), x); if (k < 0) return 0;      /* a column that is not in the file */
    const char *is = bo_str(b, o, "is"); if (!is) is = "equals"; const char c = s->c[k].cls, day = c == 'd' || c == 'm'; const int as = bo_flag(b, o, "match_case", 0), wrong = s->odd[k] & (BX_TEXT | BX_OLD); double v;
    const char *t = bl_said(b, bo_get(b, o, "value"));
    if (!strcmp(is, "blank") || !strcmp(is, "not_blank") || (t && !*t && (!strcmp(is, "equals") || !strcmp(is, "not_equals")))) { bl_f(w, !strncmp(is, "not_", 4) ? "LEN(%s)>0" : "LEN(%s)=0", x); return 1; }
    const int not = !strncmp(is, "not_", 4); if (not) is += 4;
    const uint64_t was = w->n; int ok = 0; if (not) vu_s(w, "NOT("); if (wrong) return 0;
    static const char *const ops[][2] = {{"equals", "="}, {"greater", ">"}, {"at_least", ">="}, {"less", "<"}, {"at_most", "<="}}; const char *op = NULL; for (size_t i = 0; i < 5; i++) if (!strcmp(is, ops[i][0])) op = ops[i][1];
    if (op) {
        if (!t) return 0;
        if (c == 'n' && bl_number(t, &v)) { *xq_put(z, v) = 0; bl_f(w, "AND(ISNUMBER(%s),%s%s%s)", x, x, op, z); ok = 1; }
        else if (day) {
            bl_f(w, "AND(ISNUMBER(%s),%s", x, x);
            if (*op == '=') { vu_s(w, ">="); ok = bx_day(w, t, 0); bl_f(w, ",%s<", x); ok = ok && bx_day(w, t, 1); }      /* a whole day */
            else { const int next = !strcmp(op, ">") || !strcmp(op, "<="); vu_s(w, *op == '>' ? ">=" : "<"); ok = bx_day(w, t, next); }
            vu_s(w, ")");
        } else if (c == 'b' && *op == '=' && (!strcasecmp(t, "true") || !strcasecmp(t, "false"))) { bl_f(w, "AND(ISLOGICAL(%s),%s=%s)", x, x, (*t | 32) == 't' ? "TRUE" : "FALSE"); ok = 1; }
        else if (c == 't' && *op == '=') { if (as) { bl_f(w, "EXACT(%s,", x); ok = bx_quote(w, t); vu_s(w, ")"); } else { bl_f(w, "%s=", x); ok = bx_quote(w, t); } }
    } else if (!strcmp(is, "between")) {
        const char *p = bl_said(b, bo_get(b, o, "from")), *q = bl_said(b, bo_get(b, o, "to")); double u; if (!p || !q) return 0;
        if (c == 'n' && bl_number(p, &v) && bl_number(q, &u)) { char y[40]; *xq_put(z, v) = 0; *xq_put(y, u) = 0; bl_f(w, "AND(ISNUMBER(%s),%s>=%s,%s<=%s)", x, x, z, x, y); ok = 1; }
        else if (day) { bl_f(w, "AND(ISNUMBER(%s),%s>=", x, x); ok = bx_day(w, p, 0); bl_f(w, ",%s<", x); ok = ok && bx_day(w, q, 1); vu_s(w, ")"); }
    } else if (!strcmp(is, "in")) {
        const int64_t l = bo_get(b, o, "values"); if (l < 0) return 0;
        const uint32_t n = bo_len(b, l); if (!n || n > 200 || !strchr("ntd", c)) return 0;
        vu_s(w, "OR(FALSE"); ok = 1;
        for (uint32_t i = 0; i < n && ok; i++) {
            const char *u = bl_said(b, bo_at(b, l, i)); if (!*u) { bl_f(w, ",LEN(%s)=0", x); continue; }
            if (c == 't') { if (as) { bl_f(w, ",EXACT(%s,", x); ok = bx_quote(w, u); vu_s(w, ")"); } else { bl_f(w, ",%s=", x); ok = bx_quote(w, u); } }
            else if (c == 'n') { if (bl_number(u, &v)) { *xq_put(z, v) = 0; bl_f(w, ",AND(ISNUMBER(%s),%s=%s)", x, x, z); } }
            else { bl_f(w, ",AND(ISNUMBER(%s),%s=", x, x); ok = bx_day(w, u, 0); vu_s(w, ")"); }
        }
        vu_s(w, ")");
    } else if ((!strcmp(is, "true") || !strcmp(is, "false")) && c == 'b') { bl_f(w, "AND(ISLOGICAL(%s),%s=%s)", x, x, *is == 't' ? "TRUE" : "FALSE"); ok = 1; }
    else if (!strcmp(is, "period") && day && t) ok = bx_period(w, x, t, bo_count(b, o, "count", 7));
    else if (c == 't' && t && *t) {
        if (!strcmp(is, "contains")) {
            WJBuf e = {0}; if (!as) for (const char *p = t; *p; p++) { if (strchr("*?~", *p)) vu_s(&e, "~"); wjb_put(&e, p, 1); }
            bl_f(w, as ? "ISNUMBER(FIND(" : "ISNUMBER(SEARCH("); ok = bx_quote(w, as ? t : bl_keep(b, &e)); bl_f(w, ",%s))", x);
        } else if (!strcmp(is, "begins") || !strcmp(is, "ends")) {
            const char *f = *is == 'b' ? "LEFT" : "RIGHT"; bl_f(w, as ? "EXACT(%s(%s,LEN(" : "%s(%s,LEN(", f, x); ok = bx_quote(w, t); vu_s(w, as ? "))," : "))="); ok = ok && bx_quote(w, t); if (as) vu_s(w, ")");
        }
    }
    if (not) vu_s(w, ")");
    if (!ok) w->n = was;
    return ok;
}
/* a formula: the part of the language that is the same in both, with values of known types and no empty cells. -> its type (n t b d), 0: something else is in it */
static char bx_node(BxSheet *s, const BlNode *n, int deep, WJBuf *w) {
    static const struct { const char *name, *args; char gives; } known[] = {{"AND", "b*", 'b'}, {"OR", "b*", 'b'}, {"NOT", "b", 'b'}, {"ABS", "n", 'n'}, {"INT", "n", 'n'}, {"ROUND", "nn", 'n'}, {"MOD", "nn", 'n'}, {"SQRT", "n", 'n'}, {"LEN", "t", 'n'}, {"UPPER", "t", 't'},
        {"LOWER", "t", 't'}, {"LEFT", "tn", 't'}, {"RIGHT", "tn", 't'}, {"MID", "tnn", 't'}, {"YEAR", "d", 'n'}, {"MONTH", "d", 'n'}, {"DAY", "d", 'n'}, {"TODAY", "", 'd'}};
    Bl *b = s->b; char x[16]; if (deep > 40 || w->n > BX_MOST) return 0;
    switch (n->op) {
    case BN_NUM: vu_s(w, n->s); return 'n';
    case BN_TEXT: return bx_quote(w, n->s) ? 't' : 0;
    case BN_BOOL: vu_s(w, n->row ? "TRUE" : "FALSE"); return 'b';
    case BN_NAME: for (uint32_t k = 0; k < b->npar; k++) if (!strcasecmp(b->par[k].name, n->s)) { const BlNode *p = b->par[k].text ? bl_parse(b, b->par[k].text) : NULL; if (!p) return 0; vu_s(w, "("); const char t = bx_node(s, p, deep + 1, w); vu_s(w, ")"); return t; }      /* falls through */
    case BN_COL: { if (n->tab) return 0; const int k = bx_col(s, n->s, x); if (k < 0 || s->odd[k] & (BX_NONE | BX_TEXT | BX_OLD) || !strchr("ntbdm", s->c[k].cls)) return 0; vu_s(w, x); return s->c[k].cls == 'm' ? 'd' : s->c[k].cls; }
    case BN_NEG: vu_s(w, "(-"); if (bx_node(s, n->a[0], deep + 1, w) != 'n') return 0; vu_s(w, ")"); return 'n';
    case BN_PCT: vu_s(w, "("); if (bx_node(s, n->a[0], deep + 1, w) != 'n') return 0; vu_s(w, "%)"); return 'n';
    case BN_BIN: {
        static const char ops[] = "+-*/&=!<>lg"; static const char *const as[] = {"+", "-", "*", "/", "&", "=", "<>", "<", ">", "<=", ">="}; const char *at = n->sign ? strchr(ops, n->sign) : NULL; if (!at) return 0;
        const int k = (int)(at - ops); vu_s(w, "("); const char l = bx_node(s, n->a[0], deep + 1, w); if (!l) return 0; vu_s(w, as[k]); const char r = bx_node(s, n->a[1], deep + 1, w); vu_s(w, ")"); if (!r || l != r) return 0;
        if (k < 4) return l == 'n' ? 'n' : 0;
        if (k == 4) return l == 't' ? 't' : 0;
        return k < 7 || l == 'n' || l == 'd' ? 'b' : 0;               /* the order of texts is another one in Excel */
    }
    case BN_CALL: {
        size_t k = 0; const size_t m = sizeof known / sizeof *known; while (k < m && n->fn && strcmp(known[k].name, n->fn->name)) k++;
        if (k == m || !n->fn) return 0;
        const char *a = known[k].args; const int many = *a && a[1] == '*'; if (many ? !n->na : n->na != strlen(a)) return 0;
        vu_s(w, known[k].name); vu_s(w, "("); for (uint32_t i = 0; i < n->na; i++) { if (i) vu_s(w, ","); if (bx_node(s, n->a[i], deep + 1, w) != a[many ? 0 : i]) return 0; } vu_s(w, ")"); return known[k].gives;
    }
    default: return 0;
    }
}
static int bx_when(BxSheet *s, int64_t o, int deep, WJBuf *w) {
    Bl *b = s->b; if (o < 0 || deep > 20 || w->n > BX_MOST) return 0;
    const char *f = bo_is(b, o, WJ_STR) ? bo_text(b, o) : bo_str(b, o, "formula");
    if (f) { const BlNode *n = bl_parse(b, f); BlEnv v; memset(&v, 0, sizeof v); return n && !bl_takes(b, n, &v) && !bl_lists(b, n, &v) && bx_node(s, n, 0, w) == 'b'; }
    int64_t l = bo_is(b, o, WJ_ARR) ? o : bo_get(b, o, "all"); int or = 0; if (l < 0) { l = bo_get(b, o, "any"); or = l >= 0; }
    if (l >= 0) { const uint32_t n = bo_len(b, l); if (n > 200) return 0; if (!n) { vu_s(w, or ? "FALSE" : "TRUE"); return 1; } vu_s(w, or ? "OR(" : "AND("); for (uint32_t k = 0; k < n; k++) { if (k) vu_s(w, ","); if (!bx_when(s, bo_at(b, l, k), deep + 1, w)) return 0; } vu_s(w, ")"); return 1; }
    if ((l = bo_get(b, o, "not")) >= 0) { vu_s(w, "NOT("); if (!bx_when(s, l, deep + 1, w)) return 0; vu_s(w, ")"); return 1; }
    return bx_one(s, o, w);
}

/* ---------------------------------------------------------------- how cells look */

static int bx_color(Bl *b, int64_t v, char o[9]) {                   /* "#RRGGBB" or "#RGB" -> "FFRRGGBB" */
    const char *t = bo_text(b, v); if (!t || *t++ != '#' || strspn(t, "0123456789abcdefABCDEF") != strlen(t)) return 0;
    const size_t n = strlen(t); if (n != 6 && n != 3) return 0; o[0] = o[1] = 'F'; for (int k = 0; k < 6; k++) o[2 + k] = (char)toupper((uint8_t)t[n == 6 ? k : k / 2]); o[8] = 0; return 1;
}
/* the colours and letters of a rule as <dxf>. A style that says nothing: red as Excel has it. *left: the first name that means nothing here */
static void bx_dxf(Bl *b, int64_t st, WJBuf *w, const char **left) {
    char fill[9] = "", color[9] = ""; int on[4] = {0}, any = 0; static const char *const names[] = {"bold", "italic", "strike", "underline"}; const uint64_t end = st >= 0 && bo_is(b, st, WJ_OBJ) ? b->o->node[st].end : 0;
    for (uint64_t at = (uint64_t)st + 1; at < end; at = wj_next(b->o, at + 1)) {
        const char *key = bl_dup(b, (const char *)b->o->text + b->o->node[at].v.s.a, b->o->node[at].v.s.b); const int64_t v = (int64_t)at + 1; int ok = 0; if (!key) return;
        if (!strcmp(key, "fill") || !strcmp(key, "background")) ok = bx_color(b, v, fill); else if (!strcmp(key, "color")) ok = bx_color(b, v, color); else for (int i = 0; i < 4; i++) if (!strcmp(key, names[i])) { on[i] = b->o->node[v].t == WJ_TRUE; ok = 1; }
        any |= ok; if (!ok && !*left) *left = key;
    }
    if (!any) { strcpy(fill, "FFFFC7CE"); strcpy(color, "FF9C0006"); }
    vu_s(w, "<dxf>"); if (on[0] || on[1] || on[2] || on[3] || *color) { vu_s(w, "<font>"); if (on[0]) vu_s(w, "<b/>"); if (on[1]) vu_s(w, "<i/>"); if (on[2]) vu_s(w, "<strike/>"); if (on[3]) vu_s(w, "<u/>"); if (*color) bl_f(w, "<color rgb=\"%s\"/>", color); vu_s(w, "</font>"); }
    if (*fill) bl_f(w, "<fill><patternFill patternType=\"solid\"><fgColor rgb=\"%s\"/><bgColor rgb=\"%s\"/></patternFill></fill>", fill, fill);
    vu_s(w, "</dxf>");
}
static void bx_look(Bl *b, const char *kind, int64_t st, int below, WJBuf *w) {      /* scale, bar and icons. below: there are negative values */
    if (st >= 0 && !bo_is(b, st, WJ_OBJ)) st = -1;
    if (*kind == 's') {
        char c[3][9] = {"FFF8696B", "FFFFEB84", "FF63BE7B"}; uint32_t n = 3; const int64_t l = bo_get(b, st, "colors"); const uint32_t m = bo_len(b, l);
        if (m == 2 || m == 3) { char t[3][9]; int ok = 1; for (uint32_t k = 0; k < m; k++) ok &= bx_color(b, bo_at(b, l, k), t[k]); if (ok) { memcpy(c, t, m * sizeof *t); n = m; } }
        bl_f(w, "<colorScale><cfvo type=\"min\"/>%s<cfvo type=\"max\"/>", n == 3 ? "<cfvo type=\"percent\" val=\"50\"/>" : ""); for (uint32_t k = 0; k < n; k++) bl_f(w, "<color rgb=\"%s\"/>", c[k]); vu_s(w, "</colorScale>");
    } else if (*kind == 'b') {
        char c[9] = "FF638EC6"; (void)bx_color(b, bo_get(b, st, "color"), c); bl_f(w, below ? "<dataBar><cfvo type=\"min\"/><cfvo type=\"max\"/><color rgb=\"%s\"/></dataBar>" : "<dataBar><cfvo type=\"num\" val=\"0\"/><cfvo type=\"max\"/><color rgb=\"%s\"/></dataBar>", c);
    } else {
        static const char *const sets[] = {"3TrafficLights1", "3Arrows", "3ArrowsGray", "3Flags", "3TrafficLights2", "3Signs", "3Symbols", "3Symbols2", "4Arrows", "4ArrowsGray", "4RedToBlack", "4Rating", "4TrafficLights", "5Arrows", "5ArrowsGray", "5Rating", "5Quarters"};
        const char *t = st >= 0 ? bo_str(b, st, "set") : NULL, *set = sets[0]; for (size_t k = 0; t && k < sizeof sets / sizeof *sets; k++) if (!strcmp(sets[k], t)) set = sets[k];
        const int n = *set - '0'; bl_f(w, "<iconSet iconSet=\"%s\"%s>", set, st >= 0 && bo_flag(b, st, "reverse", 0) ? " reverse=\"1\"" : ""); for (int k = 0; k < n; k++) bl_f(w, "<cfvo type=\"percent\" val=\"%u\"/>", (unsigned)((k * 100 + n / 2) / n)); vu_s(w, "</iconSet>");
    }
}

/* ---------------------------------------------------------------- the rules of the file */

static void bx_area(WJBuf *w, uint32_t c0, uint32_t c1, uint64_t r0, uint64_t r1) { char a[8], z[8], t[80]; xl_letters(c0, a); xl_letters(c1, z); snprintf(t, sizeof t, c0 == c1 && r0 == r1 ? "%s%llu" : "%s%llu:%s%llu", a, (unsigned long long)r0, z, (unsigned long long)r1); if (w->n && w->p[w->n - 1] != '"') vu_s(w, " "); vu_s(w, t); }
/* one rule for these columns (yes: a byte for each): text is what stands in its element, more its attributes */
static void bx_rule(W5Xlsx *x, const uint8_t *yes, uint32_t nc, uint64_t r0, uint64_t r1, const char *type, const char *more, const char *text) {
    WJBuf w = {0}; char t[60]; vu_s(&w, "<conditionalFormatting sqref=\""); for (uint32_t c = 0, e; c < nc; c = e) { e = c + 1; while (e < nc && yes[e] == yes[c]) e++; if (yes[c]) bx_area(&w, c, e - 1, r0, r1); }
    snprintf(t, sizeof t, "\"><cfRule type=\"%s\" priority=\"%u\"", type, ++x->nrule); vu_s(&w, t); vu_s(&w, more); if (*text) { vu_s(&w, ">"); vu_s(&w, text); vu_s(&w, "</cfRule></conditionalFormatting>"); } else vu_s(&w, "/></conditionalFormatting>"); conv_put(&x->rules, w.p, w.n); free(w.p);
}
/* rules that look at the whole column, when it is the one that is coloured: Excel has them as they are */
static int bx_own(BxSheet *s, int64_t o, const uint8_t *yes, WJBuf *more, const char **type) {
    Bl *b = s->b; if (!bo_is(b, o, WJ_OBJ)) return 0;
    const char *is = bo_str(b, o, "is"), *cn = bo_str(b, o, "column"); const int k = cn ? bl_col(s->c, s->nc, cn) : -1; if (!is || k < 0 || s->odd[k] & (BX_TEXT | BX_OLD)) return 0;
    for (uint32_t c = 0; c < s->nc; c++) if (yes[c] != (c == (uint32_t)k)) return 0;
    const int num = strchr("ndm", s->c[k].cls) != NULL; const uint64_t n = bo_count(b, o, "count", 10); const int pc = bo_flag(b, o, "percent", 0);
    if (num && (!strcmp(is, "top") || !strcmp(is, "bottom")) && n && n <= (pc ? 100u : 1000u)) { *type = "top10"; bl_f(more, " rank=\"%u\"%s%s", (unsigned)n, pc ? " percent=\"1\"" : "", *is == 'b' ? " bottom=\"1\"" : ""); return 1; }
    if (num && (!strcmp(is, "above_average") || !strcmp(is, "below_average"))) { *type = "aboveAverage"; if (*is == 'b') vu_s(more, " aboveAverage=\"0\""); return 1; }
    if ((num || (s->c[k].cls == 't' && !(s->odd[k] & BX_ODD))) && (!strcmp(is, "duplicate") || !strcmp(is, "single"))) { *type = *is == 'd' ? "duplicateValues" : "uniqueValues"; return 1; }
    return 0;
}
static int bx_format(BxSheet *s, W5Xlsx *x, const BlLook *l, uint32_t m, uint32_t at, WJBuf *out) {      /* format l[at].of, which has the entries from at on. -> behind them, -1 */
    Bl *b = s->b; uint32_t e = at; while (e < m && l[e].of == l[at].of) e++;
    const int64_t o = bo_at(b, bo_get(b, 0, "formats"), l[at].of); const uint32_t from = s->nc; uint8_t *yes = (uint8_t *)bl_get(b, s->nc + 1ull); const char *left = NULL; int live = 1; uint64_t areas = 0, cells = 0; if (b->bad) return -1;
    for (uint32_t k = at; k < e; k++) if (!l[k].col) memset(yes, 1, s->nc); else { const int c = bl_col(s->c, s->nc, l[k].col); if (c >= 0) yes[c] = 1; }
    if (!l[at].rule) for (uint32_t k = at; k < e && s->rows; k++) {   /* each column by itself: its own smallest and largest value */
        const int c = bl_col(s->c, s->nc, l[k].col); if (c < 0) continue;
        uint8_t *one = (uint8_t *)bl_get(b, s->nc + 1ull); if (b->bad) return -1; one[c] = 1; int below = 0; double part;
        if (*l[k].kind == 'b') for (uint64_t r = 0; r < s->rows && !below; r++) { const VdbCell *q = vdb_result_cell(s->r, r, from + k); if (!q) return -1; part = bl_float(q); below = part < 0; }
        WJBuf w = {0}; bx_look(b, l[k].kind, l[k].style, below, &w); wjb_put(&w, "", 1); bx_rule(x, one, s->nc, 2, s->rows + 1, *l[k].kind == 's' ? "colorScale" : *l[k].kind == 'b' ? "dataBar" : "iconSet", "", (const char *)w.p); free(w.p);
    } else if (l[at].rule) {
        WJBuf dxf = {0}, more = {0}, f = {0}; const char *type = "expression"; char t[60]; const int64_t q = bo_get(b, o, "where"); bx_dxf(b, l[at].style, &dxf, &left); conv_put(&x->looks, dxf.p, dxf.n); free(dxf.p);
        snprintf(t, sizeof t, " dxfId=\"%u\"%s", x->nlook++, l[at].stop ? " stopIfTrue=\"1\"" : ""); vu_s(&more, t);
        const int own = bx_own(s, q, yes, &more, &type); live = own;
        if (!own) { vu_s(&f, "="); live = bx_when(s, q, 0, &f) && f.n <= BX_MOST; wjb_put(&f, "", 1); }
        wjb_put(&more, "", 1);
        if (live && s->rows) {
            conv_Buf z = {0}; if (!own) { conv_put(&z, "<formula>", 9); (void)xl_quote(&z, f.p + 1, strlen((const char *)f.p) - 1, 0, UINT32_MAX); conv_put(&z, "</formula>", 10); } conv_put(&z, "", 1);
            bx_rule(x, yes, s->nc, 2, s->rows + 1, type, (const char *)more.p, (const char *)z.p); free(z.p);
        } else if (!live) {                                          /* the cells for which it holds now */
            WJBuf w = {0}; uint32_t n = 0; uint64_t r = 0;
            while (r < s->rows) {
                const VdbCell *c = vdb_result_cell(s->r, r, from + at); if (!c) { free(w.p); free(more.p); free(f.p); return -1; }
                if (c->type == VDB_T_NULL || !c->i) { r++; continue; }
                const uint64_t r0 = r; for (r++; r < s->rows; r++) { if (!(c = vdb_result_cell(s->r, r, from + at))) { free(w.p); free(more.p); free(f.p); return -1; } if (c->type == VDB_T_NULL || !c->i) break; }
                cells += r - r0;
                for (uint32_t a = 0, z; a < s->nc; a = z) { z = a + 1; while (z < s->nc && yes[z] == yes[a]) z++; if (!yes[a]) continue; if (!n++) vu_s(&w, "<conditionalFormatting sqref=\""); bx_area(&w, a, z - 1, r0 + 2, r + 1); areas++; }
                if (n < BX_AREAS && r < s->rows) continue;
                if (n) { snprintf(t, sizeof t, "\"><cfRule type=\"expression\" priority=\"%u\"", ++x->nrule); vu_s(&w, t); vu_s(&w, (const char *)more.p); vu_s(&w, "><formula>TRUE</formula></cfRule></conditionalFormatting>"); conv_put(&x->rules, w.p, w.n); w.n = 0; n = 0; }
            }
            if (n) { snprintf(t, sizeof t, "\"><cfRule type=\"expression\" priority=\"%u\"", ++x->nrule); vu_s(&w, t); vu_s(&w, (const char *)more.p); vu_s(&w, "><formula>TRUE</formula></cfRule></conditionalFormatting>"); conv_put(&x->rules, w.p, w.n); }
            free(w.p);
        }
        free(more.p); free(f.p);
    }
    char t[100]; snprintf(t, sizeof t, "%s{\"format\":%u,\"kind\":", at ? "," : "", l[at].of); vu_s(out, t); vu_q(out, l[at].kind); vu_s(out, live ? ",\"live\":true" : ",\"live\":false"); if (!live) { snprintf(t, sizeof t, ",\"rows\":%llu,\"areas\":%llu", (unsigned long long)cells, (unsigned long long)areas); vu_s(out, t); }
    if (left) { vu_s(out, ",\"unknown\":"); vu_q(out, left); } vu_s(out, "}"); return (int)e;
}
static void bl_excel(Bl *b, const char *table, WJBuf *out) {
    const char *to = bo_str(b, 0, "to"), *name = bo_str(b, 0, "name"); 
    if (b->guard) { bl_no(b, b->guard & 1 ? "an Excel file is only written where the program itself runs" : "this task may not change anything, and an Excel file is a new file"); return; }
    if (!to || !*to) { bl_no(b, "'to' is missing: the name of the new Excel file"); return; }
    if (bo_get(b, 0, "start") >= 0 || bo_get(b, 0, "count") >= 0) { bl_no(b, "an Excel file takes all rows: the step limit leaves some out"); return; }
    const int64_t fmt = bo_get(b, 0, "formats"); BlLook *look = NULL; const uint32_t looks = fmt >= 0 ? bl_looks(b, fmt, &look) : 0; if (b->bad) return;
    if (b->limit.n) bl_push(b);
    { char t[40]; snprintf(t, sizeof t, " LIMIT %d", XL_ROWS); vu_s(&b->limit, t); }      /* one more than a sheet takes below the names */
    BxSheet s; memset(&s, 0, sizeof s); s.b = b; s.c = (BlCol *)bl_get(b, (b->n + 1ull) * sizeof *s.c); s.odd = (uint8_t *)bl_get(b, b->n + 1ull); const char **names = (const char **)bl_get(b, (b->n + 1ull) * sizeof *names); if (b->bad) return;
    for (uint32_t k = 0; k < b->n; k++) if (!b->c[k].hide && *b->c[k].name != BL_LOOK) { names[s.nc] = b->c[k].name; s.c[s.nc++] = b->c[k]; }
    WJBuf q = {0}; bl_select(b, &q, 0); if (!(s.r = bl_ask(b, &q))) return;
    s.rows = vdb_result_rows(s.r); VuStage g; W5Xlsx *x = NULL; int rc = VU_OK, staged = 0;
    if (s.rows >= XL_ROWS) { bl_no(b, "a sheet of Excel takes 1048575 rows below the names, and there are more: filter them, or export without formats"); vdb_result_free(s.r); return; }
    if (vdb_result_cols(s.r) != s.nc + looks) rc = vu_fail(b->err, b->errlen, VU_E_OTHER, "the query has other columns than it should");
    if (!rc && !(rc = vu_stage_open(to, &g, b->err, b->errlen))) staged = 1;
    if (!rc && !(x = w5_xlsx_new(g.tmp, NULL, bo_flag(b, 0, "cut", 0), b->err, b->errlen))) rc = vu_classify(0, b->err);
    if (!rc && w5_xlsx_cells(x, name && *name ? name : table, names, s.nc, s.rows, bx_value, &s, b->err, b->errlen)) rc = b->err && *b->err ? vu_classify(0, b->err) : vu_fail(b->err, b->errlen, VU_E_LIMIT, "out of memory");
    char t[80]; const uint64_t was = out->n;
    if (!rc) { vu_s(out, "{\"to\":"); vu_q(out, to); snprintf(t, sizeof t, ",\"rows\":%llu,\"columns\":%u,\"formats\":[", (unsigned long long)s.rows, s.nc); vu_s(out, t); }
    for (uint32_t k = 0; !rc && k < looks;) { const int n = bx_format(&s, x, look, looks, k, out); if (n < 0) rc = b->bad ? b->bad : vu_fail(b->err, b->errlen, VU_E_LIMIT, "out of memory"); else k = (uint32_t)n; }
    vu_s(out, "]}");
    if (x) { const int z = w5_xlsx_end(x, !rc, b->err, b->errlen); if (z && !rc) rc = vu_classify(0, b->err); }
    if (staged) { if (rc) vu_stage_abort(&g); else rc = vu_stage_commit(&g, bo_flag(b, 0, "replace", 0) ? VU_REPLACE : VU_CREATE, NULL, b->err, b->errlen); }
    if (rc) { out->n = was; b->bad = rc; }
    vdb_result_free(s.r); free(s.hex.p);
}
