/* cells.c: functions as a spreadsheet has them, where SQL has none or means something else by the name. utils/blocks turns formulas into calls of them; they can be called in SQL as well.
 * Part of exec.c, which includes it behind fns.c. Their names begin with xl_ */
#ifndef VCOL_EXEC_H
typedef int vdb_cells_part_of_vcol_c;
#else

/* ---- errors. try(x): null where x cannot be worked out. iferror(x, y): y there. iserror(x). A failure of the data only: no memory, or a stop by the caller, ends the command as ever */
static int xl_try(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) { (void)c; (void)n; *o = how == 2 || how >= 4 ? xv_bool(0) : *a; return 0; }      /* x_eval gets here only when nothing failed */
static int xl_none(XCtx *c, int yes) { c->none = yes; if (c->why) *c->why = yes; return yes; }      /* the error is one that says: not found. why: the same for whoever runs the query around it */
static int xl_na(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) { (void)a; (void)n; (void)how; (void)o; (void)x_no(c, VU_E_DATA, "nothing was found"); (void)xl_none(c, 1); return -1; }
static int xl_fails(XCtx *c) { if (c->code != VU_E_DATA) return 0; c->code = 0; (void)xl_none(c, 0); if (c->err && c->errlen) c->err[0] = 0; return 1; }

/* ---- values as a cell shows them */
static void xl_num(double f, WJBuf *b) {                              /* 15 digits, as a sheet has them; no .0 */
    char t[40];
    if (!isfinite(f)) { vu_s(b, isnan(f) ? "NaN" : f > 0 ? "Infinity" : "-Infinity"); return; }
    if (f == 0) { vu_s(b, "0"); return; }
    snprintf(t, sizeof t, "%.15g", f);
    for (char *p = t; *p; p++) if (*p == ',') *p = '.'; else if (*p == 'e') *p = 'E';
    vu_s(b, t);
}
static int xl_plain(XCtx *c, const XVal *a, XVal *o) {                /* null: "" */
    if (a->t == XV_NULL) return xv_copy(c, XV_TEXT, "", 0, o);
    if (a->t == XV_BOOL) return xv_copy(c, XV_TEXT, a->v.i ? "TRUE" : "FALSE", a->v.i ? 4 : 5, o);
    if (a->t == XV_FLOAT) { WJBuf b = {0}; xl_num(a->v.f, &b); return xv_buf(c, XV_TEXT, &b, o); }
    if (a->t == XV_DEC && a->sc) {                                    /* 2.50 is 2.5 */
        if (x_text(c, a, o)) return -1;
        while (o->n && o->v.p[o->n - 1] == '0') o->n--;
        if (o->n && o->v.p[o->n - 1] == '.') o->n--;
        return 0;
    }
    return x_text(c, a, o);
}
static int xl_general(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) { (void)n; (void)how; return xl_plain(c, a, o); }
static int xl_join(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* how 0: a & b & ..; 1: TEXTJOIN(between, skip empty ones, ..) */
    WJBuf b = {0}; XVal t, sep = xv_null(); int some = 0, skip = 0;
    if (how) { if (xl_plain(c, &a[0], &sep)) return -1; skip = a[1].t == XV_NULL ? 0 : a[1].t == XV_FLOAT ? a[1].v.f != 0 : a[1].v.i != 0; }
    for (uint32_t k = how ? 2 : 0; k < n; k++) {
        if (xl_plain(c, &a[k], &t)) { free(b.p); return -1; }
        if (how && skip && !t.n) continue;
        if (how && some++) wjb_put(&b, sep.v.p, sep.n);
        wjb_put(&b, t.v.p, t.n);
    }
    return xv_buf(c, XV_TEXT, &b, o);
}
/* a text a person typed -> a number: 1,234.50  (12)  15%  $ 3  1e5 */
static int xl_read(const uint8_t *p, uint64_t n, double *f) {
    char t[80]; uint64_t m = 0; int neg = 0, pct = 0, digits = 0; char *e;
    while (n && isspace(*p)) { p++; n--; }
    while (n && isspace(p[n - 1])) n--;
    if (n > 1 && *p == '(' && p[n - 1] == ')') { neg = 1; p++; n -= 2; }
    for (uint64_t k = 0; k < n; k++) {
        const uint8_t ch = p[k];
        if (isdigit(ch)) digits = 1;
        if (ch == ',' || ch == ' ' || ch == '_' || ch == '$') { if (ch == ',' && !digits) return -1; continue; }
        if (ch == 0xE2 && n - k > 2 && p[k + 1] == 0x82) { k += 2; continue; }      /* euro, rupee and their like */
        if (ch == 0xC2 && n - k > 1 && (p[k + 1] == 0xA3 || p[k + 1] == 0xA5 || p[k + 1] == 0xA0)) { k++; continue; }      /* pound, yen, a space that does not break */
        if (ch == '%') { pct++; continue; }
        if (pct || m + 1 >= sizeof t || !(isdigit(ch) || ch == '.' || ch == '-' || ch == '+' || ch == 'e' || ch == 'E')) return -1;
        t[m++] = (char)ch;
    }
    t[m] = 0;
    if (!digits) return -1;
    *f = strtod(t, &e);
    if (*e) return -1;
    while (pct-- > 0) *f /= 100;
    if (neg) *f = -*f;
    return 0;
}
static int xl_timevalue(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o);
/* a date as a person types it: 2026-3-4, 2026/3/4, 8/22/2011 (the month first), 22-MAY-2011, 22 May 2011, May 22, 2011, 22-May. what stands behind it: *rest. 1: it is one */
static int xl_dateread(XCtx *c, const uint8_t *p, uint64_t n, int64_t *day, uint64_t *rest) {
    static const char *const mon[] = {"january", "february", "march", "april", "may", "june", "july", "august", "september", "october", "november", "december"};
    int64_t v[3] = {0, 0, 0}, y, m, d; int len[3] = {0, 0, 0}, word = -1, k = 0; uint64_t i = 0; char sep = 0;
    while (i < n && p[i] == ' ') i++;
    for (; k < 3 && i < n; k++) {
        if (isdigit(p[i])) { for (; i < n && isdigit(p[i]) && len[k] < 5; i++, len[k]++) v[k] = v[k] * 10 + (p[i] - '0'); if (len[k] > 4) return 0; }
        else if (isalpha(p[i]) && word < 0) {
            uint64_t z = i; while (z < n && isalpha(p[z])) z++;
            for (int q = 0; q < 12; q++) if ((z - i == 3 || z - i == strlen(mon[q])) && !strncasecmp((const char *)p + i, mon[q], (size_t)(z - i))) v[k] = q + 1;
            if (!v[k]) return 0;
            word = k; i = z;
        } else break;
        if (k == 2 || i >= n) { k++; break; }
        if (p[i] == ',' && word == 0 && k == 1) { i++; while (i < n && p[i] == ' ') i++; continue; }
        const char ch = (char)p[i]; if (!strchr(word >= 0 || (i + 1 < n && isalpha(p[i + 1])) ? "-/ " : "-/", ch) || (sep && ch != sep && word < 0)) { k++; break; }
        if (i + 1 >= n || !isalnum(p[i + 1])) { k++; break; }
        sep = ch; i++;
    }
    if (k < 2 || (word < 0 && k < 3)) return 0;
    if (k == 2) { int32_t z; uint8_t a, b; if (len[word == 0 ? 1 : 0] > 2) return 0; w5tt_civil_from_days(xt_floor(c->now_us, XT_DAY), &z, &a, &b); y = z; m = v[word]; d = v[word == 0 ? 1 : 0]; }
    else if (word == 0) { m = v[0]; d = v[1]; y = v[2]; if (len[2] < 2) return 0; }
    else if (word == 1) { m = v[1]; if (len[0] > 2) { y = v[0]; d = v[2]; } else { d = v[0]; y = v[2]; if (len[2] < 2) return 0; } }
    else if (word == 2) return 0;
    else if (len[0] > 2) { y = v[0]; m = v[1]; d = v[2]; } else { if (sep != '/' && len[2] < 4) return 0; m = v[0]; d = v[1]; y = v[2]; }
    if (len[word < 0 ? len[0] > 2 ? 0 : 2 : word == 1 && len[0] > 2 ? 0 : 2] == 2 && k == 3) y += y < 30 ? 2000 : 1900;      /* two digits, as a sheet reads them */
    if (y < 1 || y > 9999 || m < 1 || m > 12 || d < 1 || d > xt_month_days((int32_t)y, (int)m)) return 0;
    *day = w5tt_days_from_civil((int32_t)y, (unsigned)m, 1) + d - 1; *rest = i; return 1;
}
/* a text of a date, a time or both -> the number of a sheet */
static int xl_clock(XCtx *c, const XVal *t, double *f) {
    int64_t day = 0; uint64_t i = 0; const int is = xl_dateread(c, t->v.p, t->n, &day, &i); XVal z, r;
    *f = is ? (double)(day + 25569) : 0; while (is && i < t->n && (t->v.p[i] == ' ' || t->v.p[i] == 'T')) i++;
    if (is && i == t->n) return 1;
    if (!is) { i = 0; if (!t->n || !isdigit(t->v.p[0])) return 0; const uint8_t *q = (const uint8_t *)memchr(t->v.p, ':', (size_t)t->n); if (!q || q - t->v.p > 5) return 0; }
    z = *t; z.v.p += i; z.n -= i; if (!isdigit(z.v.p[0])) return 0;
    if (xl_timevalue(c, &z, 1, 0, &r)) { if (c->code == VU_E_DATA) { c->code = 0; if (c->err && c->errlen) c->err[0] = 0; } return 0; }
    *f += r.v.f; return 1;
}
static int xl_value(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* how 0: VALUE, 1: N, where a text is 0 */
    double f; XVal t; (void)n;
    if (a->t == XV_NULL) { *o = xv_int(0); return 0; }
    if (a->t == XV_BOOL) { *o = xv_int(a->v.i); return 0; }
    if (xv_isnum(a)) { *o = *a; return 0; }
    if (a->t == XV_DATE) { int64_t us; if (xt_us(c, a, &us)) return -1; const int64_t d = us + 25569 * XT_DAY; *o = d % XT_DAY ? xv_float((double)d / (double)XT_DAY) : xv_int(d / XT_DAY); return 0; }      /* the number a sheet has for it: days since 30 December 1899 */
    if (how) { *o = xv_int(0); return 0; }
    if (x_text(c, a, &t)) return -1;
    if (xl_read(t.v.p, t.n, &f) && !xl_clock(c, &t, &f)) return c->code ? -1 : x_no(c, VU_E_DATA, "'%.*s' is not a number", (int)(t.n < 60 ? t.n : 60), (const char *)t.v.p);
    *o = fabs(f) < 9e15 && trunc(f) == f ? xv_int((int64_t)f) : xv_float(f);
    return 0;
}
/* the order of a sheet: numbers and dates, then texts without regard to capitals, then FALSE and TRUE; an empty cell is 0, "" or FALSE, as the other one needs it */
static int xl_class(const XVal *a) { return a->t == XV_NULL ? 0 : xv_isnum(a) && a->t != XV_BOOL ? 1 : a->t == XV_DATE || a->t == XV_SPAN ? 2 : a->t == XV_BOOL ? 4 : 3; }
static int xl_lower(XCtx *c, const XVal *a, XVal *o) { XVal t; return x_text(c, a, &t) || xl_case(c, &t, 1, 0, o); }
static int xl_compare(XCtx *c, const XVal *a, const XVal *b, int *r) {
    int x = xl_class(a), y = xl_class(b); XVal s, t;
    *r = 0;
    if (!x && !y) return 0;
    if (!x || !y) {
        const XVal *v = x ? a : b; const int k = x ? x : y; int z;
        z = k == 1 ? (xv_f(v) > 0) - (xv_f(v) < 0) : k == 3 ? v->n != 0 : k == 4 ? v->v.i != 0 : 1;
        *r = x ? z : -z;
        return 0;
    }
    if (x == 2 && y == 1 && !xl_value(c, a, 1, 0, &s)) { a = &s; x = 1; } else if (x == 1 && y == 2 && !xl_value(c, b, 1, 0, &t)) { b = &t; y = 1; }
    if (x == 2 && y == 3 && !x_cast(c, b, XV_DATE, 8, &t)) { b = &t; y = 2; } else if (x == 3 && y == 2 && !x_cast(c, a, XV_DATE, 8, &s)) { a = &s; x = 2; }
    if (c->code == VU_E_DATA) xl_fails(c);
    if (x != y) { *r = x < y ? -1 : 1; return 0; }
    if (x != 3) return x_cmp(c, a, b, r);
    if (xl_lower(c, a, &s) || xl_lower(c, b, &t)) return -1;
    *r = xc_bytes(&s, &t); *r = (*r > 0) - (*r < 0);
    return 0;
}
static int xl_cmp(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* how 0: -1, 0, 1. 1: EXACT */
    int r; XVal s, t; (void)n;
    if (how) { if (xl_plain(c, a, &s) || xl_plain(c, &a[1], &t)) return -1; *o = xv_bool(s.n == t.n && !memcmp(s.v.p, t.v.p, (size_t)s.n)); return 0; }
    if (xl_compare(c, a, &a[1], &r)) return -1;
    *o = xv_int(r); return 0;
}
/* ---- * ? ~ in a pattern */
static int xl_like(const uint8_t *s, uint64_t n, const uint8_t *p, uint64_t m, int front, uint64_t *used) {      /* front: the text may go on behind it; used: how much of it */
    uint64_t i = 0, j = 0, si = 0, sj = UINT64_MAX;
    for (;;) {
        if (j == m && (front || i == n)) { if (used) *used = i; return 1; }
        if (j < m && p[j] == '*') { sj = ++j; si = i; continue; }
        if (j < m && i < n) {
            if (p[j] == '?') { i = xu_next(s, n, i); j++; continue; }
            const uint64_t k = p[j] == '~' && j + 1 < m && strchr("*?~", p[j + 1]) ? j + 1 : j;
            if (p[k] == s[i]) { i++; j = k + 1; continue; }
        }
        if (sj == UINT64_MAX || si >= n) return 0;
        si = xu_next(s, n, si); i = si; j = sj;
    }
}
static int xl_match(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) { XVal t[2], u; (void)n; (void)how; if (xl_plain(c, a, &u) || xl_lower(c, &u, &t[0]) || xl_plain(c, &a[1], &u) || xl_lower(c, &u, &t[1])) return -1; *o = xv_bool(xl_like(t[0].v.p, t[0].n, t[1].v.p, t[1].n, 0, NULL)); return 0; }
static int xl_search(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* how 0: SEARCH with patterns and without regard to capitals, 1: FIND */
    XVal t[2], u; int64_t from = 1;
    if (n > 2 && xs_int(c, &a[2], &from)) return -1;
    for (int k = 0; k < 2; k++) if (xl_plain(c, &a[k], &u) || (how ? (t[k] = u, 0) : xl_lower(c, &u, &t[k]))) return -1;
    if (from > 0) for (uint64_t i = xs_at(&t[1], from - 1), at = (uint64_t)from; i <= t[1].n; i = xu_next(t[1].v.p, t[1].n, i), at++) {
        if (how ? t[1].n - i >= t[0].n && !memcmp(t[1].v.p + i, t[0].v.p, (size_t)t[0].n) : xl_like(t[1].v.p + i, t[1].n - i, t[0].v.p, t[0].n, 1, NULL)) { *o = xv_int((int64_t)at); return 0; }
        if (i == t[1].n) break;
    }
    return x_no(c, VU_E_DATA, "the text was not found");
}
static int xl_substitute(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* SUBSTITUTE(text, old, new, which of them) */
    XVal t[3]; int64_t which = 0, k = 0; WJBuf b = {0}; (void)how;
    if (n > 3 && xs_int(c, &a[3], &which)) return -1;
    for (int z = 0; z < 3; z++) if (xl_plain(c, &a[z], &t[z])) return -1;
    if (!t[1].n) { *o = t[0]; return 0; }
    for (uint64_t i = 0; i < t[0].n;) {
        if (t[0].n - i >= t[1].n && !memcmp(t[0].v.p + i, t[1].v.p, (size_t)t[1].n) && (++k == which || n < 4)) { wjb_put(&b, t[2].v.p, t[2].n); i += t[1].n; }
        else wjb_put(&b, t[0].v.p + i++, 1);
        if (c->mem->max && b.n > c->mem->max) { free(b.p); return x_big(c); }
    }
    return xv_buf(c, XV_TEXT, &b, o);
}
static int xl_around(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* TEXTBEFORE, TEXTAFTER(text, between, which: below 0 from the end, letters of both sizes are the same, the end of the text counts as well, what else) */
    XVal t[2], u[2]; int64_t which = 1, all = 0, k = 0, same = 0, end = 0;
    if ((n > 2 && xs_int(c, &a[2], &which)) || (n > 3 && xs_int(c, &a[3], &same)) || (n > 4 && xs_int(c, &a[4], &end)) || xl_plain(c, &a[0], &t[0]) || xl_plain(c, &a[1], &t[1])) return -1;
    if (!which) return x_no(c, VU_E_DATA, "the number of what stands between is not 0");
    if (!t[1].n) { *o = (which > 0) == !how ? xv_bytes(XV_TEXT, "", 0) : t[0]; return 0; }      /* nothing stands at both ends */
    u[0] = t[0]; u[1] = t[1];
    if (same) for (int z = 0; z < 2; z++) { XVal low; if (xl_case(c, &t[z], 1, 0, &low)) return -1; if (low.n == t[z].n) u[z] = low; }      /* the places are those of the text itself */
    const uint64_t len = u[0].n, m = u[1].n;
    for (uint64_t i = 0; i + m <= len; i++) if (!memcmp(u[0].v.p + i, u[1].v.p, (size_t)m)) { all++; i += m - 1; }
    if (which < 0) { if (end && which == -all - 1) { *o = how ? t[0] : xv_bytes(XV_TEXT, "", 0); return 0; } which += all + 1; }
    else if (end && which == all + 1) { *o = how ? xv_bytes(XV_TEXT, "", 0) : t[0]; return 0; }
    for (uint64_t i = 0; which > 0 && i + m <= len; i++) if (!memcmp(u[0].v.p + i, u[1].v.p, (size_t)m)) {
        if (++k == which) return how ? xv_copy(c, XV_TEXT, t[0].v.p + i + m, len - i - m, o) : xv_copy(c, XV_TEXT, t[0].v.p, i, o);
        i += m - 1;
    }
    if (n > 5) { *o = a[5]; return 0; }
    (void)xl_none(c, 1); return x_no(c, VU_E_DATA, "the text was not found");
}
static int xl_clean(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* 0: CLEAN; 1: TRIM, which also makes one space of several */
    XVal t; WJBuf b = {0}; (void)n;
    if (xl_plain(c, a, &t)) return -1;
    for (uint64_t i = 0; i < t.n; i++) { const uint8_t ch = t.v.p[i]; if (how ? ch == ' ' && (!b.n || b.p[b.n - 1] == ' ') : ch < 32) continue; wjb_put(&b, &ch, 1); }
    if (how && b.n && b.p[b.n - 1] == ' ') b.n--;
    return xv_buf(c, XV_TEXT, &b, o);
}
static int xl_float(XCtx *c, const XVal *a, double *f);
/* LEFT, RIGHT, MID, REPT, as strict as a sheet is; CHAR and CODE with the 256 letters of Windows */
static const uint16_t xl_windows[32] = {0x20AC, 0x81, 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021, 0x2C6, 0x2030, 0x160, 0x2039, 0x152, 0x8D, 0x17D, 0x8F, 0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x2DC, 0x2122, 0x161, 0x203A, 0x153, 0x9D, 0x17E, 0x178};
static int xl_part(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* 0 LEFT, 1 RIGHT, 2 MID, 3 REPT, 4 CHAR, 5 CODE */
    XVal t; double f[2] = {1, 0}; const uint32_t from = how == 4 ? 0 : 1;
    for (uint32_t k = from; k < n && k < from + 2; k++) { if (xl_float(c, &a[k], &f[k - from])) return -1; f[k - from] = trunc(f[k - from]); }
    if (how == 4) { if (!(f[0] >= 1 && f[0] <= 255)) return x_no(c, VU_E_DATA, "CHAR knows the letters 1 to 255: UNICHAR has all"); uint32_t u = (uint32_t)f[0]; if (u >= 128 && u < 160) u = xl_windows[u - 128]; const XVal v = xv_int(u); return xf_chr(c, &v, 1, 0, o); }
    if (xl_plain(c, a, &t)) return -1;
    if (how == 5) { if (!t.n) return x_no(c, VU_E_DATA, "CODE needs a letter"); XVal u; if (xf_ascii(c, &t, 1, 0, &u)) return -1; int64_t v = u.v.i; if (v > 127) { int64_t z = v >= 160 && v < 256 ? v : 63; for (int k = 0; k < 32; k++) if (xl_windows[k] == v) z = 128 + k; v = z; } *o = xv_int(v); return 0; }
    if (!(f[0] >= (how == 2)) || (how == 2 && !(f[1] >= 0))) return x_no(c, VU_E_DATA, "a place is 1 or more, and a length 0 or more");
    if (how == 3) { if (f[0] * (double)t.n > 32767 * 4.0) return x_no(c, VU_E_DATA, "the text becomes too long for a cell"); WJBuf b = {0}; for (double k = 0; k < f[0]; k++) wjb_put(&b, t.v.p, t.n); return xv_buf(c, XV_TEXT, &b, o); }
    const int64_t many = f[how == 2] > 1e15 ? (int64_t)1e15 : (int64_t)f[how == 2]; uint64_t x, y;
    if (how == 1) { uint64_t all = 0; for (uint64_t i = 0; i < t.n; i = xu_next(t.v.p, t.n, i)) all++; x = (uint64_t)many >= all ? 0 : xs_at(&t, (int64_t)(all - (uint64_t)many)); y = t.n; }
    else { x = how == 2 ? xs_at(&t, f[0] > 1e15 ? (int64_t)1e15 : (int64_t)f[0] - 1) : 0; if (x > t.n) x = t.n; const XVal r = xv_bytes(XV_TEXT, t.v.p + x, t.n - x); y = x + xs_at(&r, many); }
    return xv_copy(c, XV_TEXT, t.v.p + x, y - x, o);
}
static int xl_bitwise(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* 0 and, 1 or, 2 xor, 3 to the left, 4 to the right: whole numbers below 2^48; a shift below 0 goes the other way */
    double f, g; (void)n; if (xl_float(c, a, &f) || xl_float(c, &a[1], &g)) return -1;
    if (f < 0 || f != trunc(f) || f >= 281474976710656.0 || (how < 3 ? g < 0 || g != trunc(g) || g >= 281474976710656.0 : !(fabs(g) <= 53))) return x_no(c, VU_E_DATA, "bits belong to whole numbers from 0 to 2^48 - 1");
    const uint64_t x = (uint64_t)f; int s = how < 3 ? 0 : (int)trunc(g); if (how == 4) s = -s;
    const double r = how < 3 ? (double)(how == 0 ? x & (uint64_t)g : how == 1 ? x | (uint64_t)g : x ^ (uint64_t)g) : s >= 0 ? ldexp(f, s) : s > -64 ? (double)(x >> -s) : 0;
    if (r >= 281474976710656.0) return x_no(c, VU_E_DATA, "the result is above 2^48 - 1");
    *o = xv_int((int64_t)r); return 0;
}
static int xl_real(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* 0: a result, which must be a number; 1: ATAN2(x, y) */
    double f, g; XVal x; (void)n;
    if (!how) { if (a->t != XV_FLOAT) { *o = *a; return 0; } if (!isfinite(a->v.f)) return x_no(c, VU_E_DATA, "there is no result for these numbers"); *o = *a; return 0; }
    if (xv_num(c, a, &x)) return -1;
    f = xv_f(&x); if (xv_num(c, &a[1], &x)) return -1;
    g = xv_f(&x);
    if (f == 0 && g == 0) return x_no(c, VU_E_DATA, "a point at 0, 0 has no angle");
    *o = xv_float(atan2(g, f)); return 0;
}
static int xl_dollars(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* $2 in a new text, as a sheet writes it -> \2 */
    XVal t; WJBuf b = {0}; (void)n; (void)how; if (xl_plain(c, a, &t)) return -1;
    for (uint64_t k = 0; k < t.n; k++) { const char ch = (char)t.v.p[k]; if (ch == '\\') vu_s(&b, "\\\\"); else if (ch == '$' && k + 1 < t.n && isdigit(t.v.p[k + 1])) { k++; vu_f(&b, t.v.p[k] == '0' ? "\\&" : "\\%c", t.v.p[k]); } else wjb_put(&b, &ch, 1); }
    return xv_buf(c, XV_TEXT, &b, o);
}
/* ---- numbers */
/* a number as the functions of a sheet take one: a boolean is 1 or 0, nothing is 0, a text may hold one, a date is its day */
static int xl_float(XCtx *c, const XVal *a, double *f) {
    XVal x;
    if (a->t == XV_NULL) { *f = 0; return 0; }
    if (a->t == XV_BOOL) { *f = a->v.i != 0; return 0; }
    if (xl_value(c, a, 1, 0, &x)) return -1;
    if (x.t == XV_NULL) { *f = 0; return 0; }
    if (xv_num(c, &x, &x)) return -1;
    *f = xv_f(&x); return 0;
}
static int xl_two(XCtx *c, const XVal *a, uint32_t n, double *f, double *g, double other) {
    *g = other;
    return xl_float(c, a, f) || (n > 1 && xl_float(c, &a[1], g)) ? -1 : 0;
}
/* a result of 15 digits: 7 times 0.2 is 1.4 */
static int xl_give(XCtx *c, double f, XVal *o) { if (!isfinite(f)) return x_no(c, VU_E_DATA, "there is no result for these numbers"); char t[40]; snprintf(t, sizeof t, "%.15g", f); f = strtod(t, NULL); *o = fabs(f) < 9e15 && trunc(f) == f ? xv_int((int64_t)f) : xv_float(f); return 0; }
static double xl_cut(double f) { const double z = nearbyint(f); return fabs(f - z) < 1e-9 * (fabs(f) > 1 ? fabs(f) : 1) ? z : f; }      /* 0.1 + 0.2 is 0.3 here */
static int xl_round(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* 0 up (from zero), 1 down (to zero), 2 MROUND, 3 CEILING, 4 FLOOR, 5 EVEN, 6 ODD, 7 ROUND: a half goes from zero */
    double f, g;
    if (xl_two(c, a, n, &f, &g, how == 3 || how == 4 ? 1 : 0)) return -1;
    if (how < 2 || how == 7) {
        if (g > 300 || g < -300) return x_no(c, VU_E_DATA, "too many places");
        const double m = pow(10, fabs(trunc(g))), w = xl_cut(g < 0 ? f / m : f * m), x = how == 7 ? xl_cut(2 * w) / 2 : w, z = how == 7 ? (x < 0 ? -floor(-x + 0.5) : floor(x + 0.5)) : (how ? trunc(x) : x < 0 ? floor(x) : ceil(x));
        return xl_give(c, g < 0 ? z * m : z / m, o);
    }
    if (how >= 5) { double z = ceil(fabs(f)); if (how == 5) z += fmod(z, 2); else if (fmod(z, 2) == 0) z += 1; return xl_give(c, f < 0 ? -z : z, o); }
    if (g == 0) { *o = xv_int(0); return 0; }
    if (how == 2 && ((f > 0) != (g > 0)) && f != 0) return x_no(c, VU_E_DATA, "MROUND needs two numbers with the same sign");
    if ((how == 3 || how == 4) && f > 0 && g < 0) return x_no(c, VU_E_DATA, "a step below 0 needs a number below 0");
    const double q = xl_cut(f / g);
    return xl_give(c, (how == 2 ? floor(q + 0.5) : how == 3 ? (g > 0 ? ceil(q) : f > 0 ? floor(q) : ceil(q)) : (g > 0 ? floor(q) : f > 0 ? ceil(q) : floor(q))) * g, o);
}
static int xl_roman(XCtx *c, const XVal *a, uint32_t n, int back, XVal *o) {
    int64_t v = 0, form = 0; WJBuf b = {0};
    if (back) {
        XVal t; if (x_text(c, a, &t)) return -1;
        uint64_t i = 0; int neg = 0, last = 0; while (t.n && t.v.p[t.n - 1] == ' ') t.n--;
        while (i < t.n && t.v.p[i] == ' ') i++;
        if (i < t.n && t.v.p[i] == '-') { neg = 1; i++; }
        for (uint64_t k = t.n; k-- > i;) { static const char w[] = "IVXLCDM"; static const int u[] = {1, 5, 10, 50, 100, 500, 1000}; const char *q = t.v.p[k] ? strchr(w, toupper(t.v.p[k])) : NULL; if (!q) return x_no(c, VU_E_DATA, "this is no Roman number"); const int z = u[q - w]; if (z < last) v -= z; else { v += z; last = z; } }      /* also the short forms, such as IM */
        *o = xv_int(neg ? -v : v); return 0;
    }
    if (xs_int(c, a, &v)) return -1;
    if (n > 1) { if (a[1].t == XV_BOOL) form = a[1].v.i ? 0 : 4; else if (xs_int(c, &a[1], &form)) return -1; }
    if (v < 0 || v > 3999 || form < 0 || form > 4) return x_no(c, VU_E_DATA, "Roman numbers go from 0 to 3999, and their forms from 0 to 4");
    static const struct { int v, form; const char *w; } more[] = {{1000, 0, "M"}, {999, 4, "IM"}, {995, 3, "VM"}, {990, 2, "XM"}, {950, 1, "LM"}, {900, 0, "CM"}, {500, 0, "D"}, {499, 4, "ID"}, {495, 3, "VD"}, {490, 2, "XD"}, {450, 1, "LD"}, {400, 0, "CD"}, {100, 0, "C"}, {99, 4, "IC"}, {95, 1, "VC"}, {90, 0, "XC"}, {50, 0, "L"}, {49, 4, "IL"}, {45, 1, "VL"}, {40, 0, "XL"}, {10, 0, "X"}, {9, 0, "IX"}, {5, 0, "V"}, {4, 0, "IV"}, {1, 0, "I"}};
    for (size_t k = 0; k < sizeof more / sizeof *more; k++) if (more[k].form <= form) while (v >= more[k].v) { vu_s(&b, more[k].w); v -= more[k].v; }
    return xv_buf(c, XV_TEXT, &b, o);
}
static int xl_base(XCtx *c, const XVal *a, uint32_t n, int back, XVal *o) {      /* BASE(number, base, digits), DECIMAL(text, base) */
    int64_t v, base, least = 0; char t[72]; int at = 71;
    if (xs_int(c, &a[1], &base) || base < 2 || base > 36) return c->code ? -1 : x_no(c, VU_E_DATA, "a base goes from 2 to 36");
    if (back) { XVal s; char *e; if (x_text(c, a, &s)) return -1; snprintf(t, sizeof t, "%.*s", (int)(s.n < 70 ? s.n : 70), (const char *)s.v.p); errno = 0; v = strtoll(t, &e, (int)base); if (*e || e == t || errno) return x_no(c, VU_E_DATA, "'%s' is no number of this base", t); *o = xv_int(v); return 0; }
    if (xs_int(c, a, &v) || (n > 2 && xs_int(c, &a[2], &least))) return -1;
    if (v < 0 || least < 0 || least > 64) return x_no(c, VU_E_DATA, "BASE needs a number of at least 0, and at most 64 digits");
    t[at] = 0;
    do { t[--at] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ"[v % base]; v /= base; } while (v);
    while (71 - at < least) t[--at] = '0';
    return xv_copy(c, XV_TEXT, t + at, (uint64_t)(71 - at), o);
}
/* ---- dates */
static int xl_day_of(XCtx *c, const XVal *a, int64_t *day) {          /* a date, a text of one, or the number of a sheet */
    int64_t us; XVal t;
    if (xv_isnum(a)) { if (xv_num(c, a, &t)) return -1; const double f = floor(xv_f(&t)); if (!(fabs(f) < 1e8)) return x_no(c, VU_E_DATA, "this number is no date"); *day = (int64_t)f - 25569; return 0; }
    if (a->t == XV_TEXT) { uint64_t at; if (xl_dateread(c, a->v.p, a->n, day, &at)) return 0; }
    if (xt_us(c, a, &us)) return -1;
    *day = xt_floor(us, XT_DAY); return 0;
}
static XVal xl_date_of(int64_t day) { XVal v = xv_null(); v.t = XV_DATE; v.sc = 3; v.v.i = day; return v; }
static int xl_months(XCtx *c, const XVal *a, uint32_t n, int end, XVal *o) {      /* EDATE; end: EOMONTH */
    int64_t day, by, us; (void)n;
    if (xl_day_of(c, a, &day) || xs_int(c, &a[1], &by)) return -1;
    if (by > 1000000 || by < -1000000) return x_no(c, VU_E_DATA, "the date is out of range");
    const XVal s = xt_span(by, 0, 0);
    if (xt_shift(c, day * XT_DAY, &s, 1, &us)) return -1;
    day = xt_floor(us, XT_DAY);
    if (end) { int32_t y; uint8_t m, d; w5tt_civil_from_days(day, &y, &m, &d); day += xt_month_days(y, m) - d; }
    *o = xl_date_of(day); return 0;
}
static int xl_date(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* DATE(2026, 14, -3): months and days may go over; how 1: DATEVALUE */
    int64_t y, m, d; (void)n;
    if (how) { if (xl_day_of(c, a, &d)) return -1; *o = xl_date_of(d); return 0; }
    if (xs_int(c, a, &y) || xs_int(c, &a[1], &m) || xs_int(c, &a[2], &d)) return -1;
    if (y >= 0 && y < 1900) y += 1900;
    if (y > 9999 || y < 0 || llabs(m) > 100000 || llabs(d) > 10000000) return x_no(c, VU_E_DATA, "the date is out of range");
    m--; y += xt_floor(m, 12); m -= xt_floor(m, 12) * 12;
    *o = xl_date_of(w5tt_days_from_civil((int32_t)y, (unsigned)m + 1, 1) + d - 1); return 0;
}
static int xl_timevalue(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* "2:24 AM", "2011-08-22 18:35": the part of the day */
    XVal t; char s[80]; double v[3] = {0, 0, 0}; int k = 0; (void)n; (void)how;
    if (a->t == XV_DATE) { int64_t us; if (xt_us(c, a, &us)) return -1; us %= XT_DAY; *o = xv_float((double)(us < 0 ? us + XT_DAY : us) / (double)XT_DAY); return 0; }
    if (x_text(c, a, &t)) return -1;
    if (t.n < sizeof s) {
        memcpy(s, t.v.p, (size_t)t.n); s[t.n] = 0; char *p = strchr(s, ':');
        if (p) {
            while (p > s && isdigit((uint8_t)p[-1])) p--;
            for (; k < 3 && isdigit((uint8_t)*p); k++) { while (isdigit((uint8_t)*p)) v[k] = v[k] * 10 + (*p++ - '0'); if (k == 2 && *p == '.') { double q = 0.1; for (p++; isdigit((uint8_t)*p); p++, q /= 10) v[2] += (*p - '0') * q; } if (*p == ':' && k < 2) p++; else { k++; break; } }
            while (*p == ' ') p++;
            const int am = !strcasecmp(p, "AM") || !strcasecmp(p, "A"), pm = !strcasecmp(p, "PM") || !strcasecmp(p, "P");
            if (k >= 2 && v[1] < 60 && v[2] < 60 && (am || pm ? v[0] >= 1 && v[0] <= 12 : !*p && v[0] < 1e6)) { if (am || pm) v[0] = (v[0] == 12 ? 0 : v[0]) + (pm ? 12 : 0); const double d = (v[0] * 3600 + v[1] * 60 + v[2]) / 86400; *o = xv_float(d - floor(d)); return 0; }
        }
    }
    return x_no(c, VU_E_DATA, "'%.*s' is not a time", (int)(t.n < 60 ? t.n : 60), (const char *)t.v.p);
}
static int xl_weekday(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* 0: WEEKDAY(date, kind), 1: WEEKNUM(date, first day) */
    int64_t day, kind = 1;
    if (xl_day_of(c, a, &day) || (n > 1 && xs_int(c, &a[1], &kind))) return -1;
    const int mon = (int)((day % 7 + 10) % 7);                        /* Monday 0 .. Sunday 6 */
    if (how) {
        if (kind == 21) { int64_t y; int w; xt_iso_week(day, &y, &w); *o = xv_int(w); return 0; }
        const int first = kind == 2 || kind == 11 ? 0 : kind >= 12 && kind <= 17 ? (int)kind - 11 : 6;
        int32_t y; uint8_t m, d; w5tt_civil_from_days(day, &y, &m, &d);
        const int64_t j = w5tt_days_from_civil(y, 1, 1); const int jan = (int)((j % 7 + 10) % 7);
        *o = xv_int((day - j + (jan - first + 7) % 7) / 7 + 1); return 0;
    }
    if (kind == 1 || kind == 17) *o = xv_int((mon + 1) % 7 + 1); else if (kind == 2 || kind == 11) *o = xv_int(mon + 1); else if (kind == 3) *o = xv_int(mon);
    else if (kind >= 12 && kind <= 16) *o = xv_int((mon - (kind - 11) + 7) % 7 + 1); else return x_no(c, VU_E_DATA, "WEEKDAY does not know this kind of week");
    return 0;
}
/* working days before this one, since a Monday; free: a bit for every free day of the week, from Monday */
static int64_t xl_worked(int64_t day, uint32_t free_) { const int64_t w = xt_floor(day + 3, 7), r = day + 3 - w * 7; int64_t v = w * (7 - __builtin_popcount(free_)); for (int64_t k = 0; k < r; k++) v += !(free_ >> k & 1); return v; }
static int xl_works(int64_t day, uint32_t free_) { return !(free_ >> (day + 3 - xt_floor(day + 3, 7) * 7) & 1); }
static int xl_up64(const void *a, const void *b) { const int64_t x = *(const int64_t *)a, y = *(const int64_t *)b; return (x > y) - (x < y); }
static int xl_workdays(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* 0: NETWORKDAYS(from, to, holidays..), 1: WORKDAY(from, days, holidays..), 2, 3: with the kind of the weekend behind. A holiday: a date or a list of dates */
    int64_t x, y, by, h, *off = NULL; uint32_t free_ = 0x60, first = 2; uint64_t nf = 0, room = 0;
    if (xl_day_of(c, a, &x)) return -1;
    if (how >= 2) {                                                  /* 1: Saturday and Sunday, 2: Sunday and Monday .. 7; 11: only Sunday .. 17: only Saturday; or "0000011" from Monday */
        XVal t; first = 3;
        if (a[2].t != XV_NULL) {
            if (x_text(c, &a[2], &t)) return -1;
            if (t.n == 7 && strspn((const char *)t.v.p, "01") >= 7) { free_ = 0; for (int k = 0; k < 7; k++) free_ |= (uint32_t)(t.v.p[k] == '1') << k; }
            else { int64_t k; if (xs_int(c, &a[2], &k)) return -1; if (k >= 1 && k <= 7) free_ = 1u << (k + 4) % 7 | 1u << (k + 5) % 7; else if (k >= 11 && k <= 17) free_ = 1u << (k - 5) % 7; else return x_no(c, VU_E_DATA, "a weekend is 1 to 7, 11 to 17 or a text such as 0000011"); }
        }
        how -= 2;
    }
    if (free_ == 0x7f) { if (!how) { *o = xv_int(0); return 0; } return x_no(c, VU_E_DATA, "a week without working days"); }
    for (uint32_t k = first; k < n; k++) {
        WJDoc d; int64_t at = -1, many = 1; if (a[k].t == XV_NULL) continue;
        if (a[k].t == XV_JSON) { if (xj_open(c, &a[k], &d, &at)) return -1; if (d.node[at].t != WJ_ARR) { wj_free(&d); return x_no(c, VU_E_DATA, "holidays are a list of dates"); } many = d.node[at].n; }
        if (nf + (uint64_t)many > room) { int64_t *q = (int64_t *)xm_get(c->mem, (room = 2 * (nf + (uint64_t)many)) * 8); if (!q) { if (at >= 0) wj_free(&d); return x_big(c); } if (nf) memcpy(q, off, (size_t)nf * 8); off = q; }
        if (at < 0) { if (xl_day_of(c, &a[k], &h)) return -1; if (xl_works(h, free_)) off[nf++] = h; continue; }
        uint64_t q = (uint64_t)at + 1; for (int64_t z = 0; z < many; z++, q = wj_next(&d, q)) { XVal v; if (d.node[q].t == WJ_NULL) continue; xj_val(&d, (int64_t)q, &v); if (xl_day_of(c, &v, &h)) { wj_free(&d); return -1; } if (xl_works(h, free_)) off[nf++] = h; }
        wj_free(&d);
    }
    if (nf) { uint64_t m = 1; qsort(off, (size_t)nf, 8, xl_up64); for (uint64_t k = 1; k < nf; k++) if (off[k] != off[m - 1]) off[m++] = off[k]; nf = m; }
    if (!how) {
        if (xl_day_of(c, &a[1], &y)) return -1;
        const int neg = y < x; if (neg) { h = x; x = y; y = h; }
        int64_t v = xl_worked(y + 1, free_) - xl_worked(x, free_); for (uint64_t k = 0; k < nf; k++) v -= off[k] >= x && off[k] <= y;
        *o = xv_int(neg ? -v : v); return 0;
    }
    if (xs_int(c, &a[1], &by)) return -1;
    if (llabs(by) > 10000000) return x_no(c, VU_E_DATA, "the date is out of range");
    const int s = by < 0 ? -1 : 1; const int64_t per = 7 - __builtin_popcount(free_); int64_t left = llabs(by), to = x;
    while (left) {                                                   /* whole weeks, single days, and again for the holidays that were passed */
        const int64_t was = to, weeks = (left - 1) / per; to += s * weeks * 7; left -= weeks * per; while (left) { to += s; left -= xl_works(to, free_); }
        for (uint64_t k = 0; k < nf; k++) left += s > 0 ? off[k] > was && off[k] <= to : off[k] < was && off[k] >= to;
    }
    *o = xl_date_of(to); return 0;
}
/* days of months with 30 days. months: the end of February counts as a 30th as well, as in the counts of securities */
static int64_t xl_days30(int64_t x, int64_t y, int euro, int feb) {
    int32_t ya, yb; uint8_t ma, mb, da, db;
    w5tt_civil_from_days(x, &ya, &ma, &da); w5tt_civil_from_days(y, &yb, &mb, &db);
    int64_t a = da, b = db;
    if (euro) { if (a == 31) a = 30; if (b == 31) b = 30; }
    else {
        const int ea = ma == 2 && da == xt_month_days(ya, 2), eb = mb == 2 && db == xt_month_days(yb, 2);
        if ((feb && ea && eb) || (feb > 1 && eb)) b = 30;             /* feb 2: both days are treated alike */
        if (b == 31 && (a >= 30 || feb > 1 || (!feb && ea))) b = 30;
        if (ea || a == 31) a = 30;
    }
    return ((int64_t)yb - ya) * 360 + (mb - ma) * 30 + b - a;
}
static double xl_yearpart(int64_t x, int64_t y, int basis) {          /* the part of a year between two days */
    if (y < x) { const int64_t z = x; x = y; y = z; }
    if (basis == 0 || basis == 4) return (double)xl_days30(x, y, basis == 4, 1) / 360;
    if (basis != 1) return (double)(y - x) / (basis == 2 ? 360 : 365);
    int32_t ya, yb; uint8_t ma, mb, da, db;
    w5tt_civil_from_days(x, &ya, &ma, &da); w5tt_civil_from_days(y, &yb, &mb, &db);
    double len;
    if (yb == ya || (yb == ya + 1 && (mb < ma || (mb == ma && db <= da)))) {      /* a year at most: is a 29th of February in it? */
        len = 365;
        for (int32_t k = ya; k <= yb; k++) if (xt_month_days(k, 2) == 29) { const int64_t f = w5tt_days_from_civil(k, 2, 29); if (yb == ya || (f >= x && f <= y)) len = 366; }
    } else len = (double)(w5tt_days_from_civil(yb + 1, 1, 1) - w5tt_days_from_civil(ya, 1, 1)) / (yb - ya + 1);
    return (double)(y - x) / len;
}
static int xl_datedif(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* 0: DATEDIF(from, to, "y m d ym yd md"), 1: YEARFRAC(from, to, kind), 2: DAYS360(from, to, European), 3: DAYS(to, from) */
    int64_t x, y, kind = 0; int32_t ya, yb; uint8_t ma, mb, da, db;
    if (xl_day_of(c, a, &x) || xl_day_of(c, &a[1], &y)) return -1;
    if (how == 3) { *o = xv_int(x - y); return 0; }
    w5tt_civil_from_days(x, &ya, &ma, &da); w5tt_civil_from_days(y, &yb, &mb, &db);
    if (!how) {
        XVal t; char u[4];
        if (x_text(c, &a[2], &t)) return -1;
        snprintf(u, sizeof u, "%.*s", (int)(t.n < 3 ? t.n : 3), (const char *)t.v.p);
        if (y < x) return x_no(c, VU_E_DATA, "the first date must be the earlier one");
        const int64_t m = ((int64_t)yb - ya) * 12 + mb - ma - (db < da);
        if (!strcasecmp(u, "d")) *o = xv_int(y - x); else if (!strcasecmp(u, "m")) *o = xv_int(m); else if (!strcasecmp(u, "y")) *o = xv_int(m / 12); else if (!strcasecmp(u, "ym")) *o = xv_int(m % 12);
        else if (!strcasecmp(u, "md")) { int64_t z; const XVal s = xt_span(m, 0, 0); if (xt_shift(c, x * XT_DAY, &s, 1, &z)) return -1; *o = xv_int(y - xt_floor(z, XT_DAY)); }
        else if (!strcasecmp(u, "yd")) { int64_t z; const XVal s = xt_span(m / 12 * 12, 0, 0); if (xt_shift(c, x * XT_DAY, &s, 1, &z)) return -1; *o = xv_int(y - xt_floor(z, XT_DAY)); }
        else return x_no(c, VU_E_DATA, "DATEDIF knows the units y, m, d, ym, yd and md");
        return 0;
    }
    if (n > 2) { if (a[2].t == XV_BOOL) kind = a[2].v.i; else if (xs_int(c, &a[2], &kind)) return -1; }
    if (how == 1) { if (kind < 0 || kind > 4) return x_no(c, VU_E_DATA, "the day count is 0, 1, 2, 3 or 4"); *o = xv_float(xl_yearpart(x, y, (int)kind)); return 0; }
    *o = xv_int(xl_days30(x, y, kind != 0, 0)); return 0;
}
/* ---- loans and savings, with the signs of a sheet: what is paid is below 0 */
static double xl_pv_of(double r, double n, double pmt, double fv, double due) { if (r == 0) return -(fv + pmt * n); const double q = pow(1 + r, n); return -(fv + pmt * (1 + r * due) * (q - 1) / r) / q; }
static double xl_fv_of(double r, double n, double pmt, double pv, double due) { if (r == 0) return -(pv + pmt * n); const double q = pow(1 + r, n); return -(pv * q + pmt * (1 + r * due) * (q - 1) / r); }
static double xl_pmt_of(double r, double n, double pv, double fv, double due) { if (r == 0) return -(pv + fv) / n; const double q = pow(1 + r, n); return -(pv * q + fv) * r / ((1 + r * due) * (q - 1)); }
enum { XL_PV, XL_FV, XL_PMT, XL_NPER, XL_RATE, XL_IPMT, XL_PPMT, XL_SLN, XL_SYD, XL_DDB, XL_EFFECT, XL_NOMINAL, XL_RRI };
static int xl_money(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    double v[6] = {0}, z;
    for (uint32_t k = 0; k < n && k < 6; k++) if (xl_float(c, &a[k], &v[k])) return -1;
    switch (how) {
    case XL_PV: z = xl_pv_of(v[0], v[1], v[2], v[3], v[4]); break;
    case XL_FV: z = xl_fv_of(v[0], v[1], v[2], v[3], v[4]); break;
    case XL_PMT: z = xl_pmt_of(v[0], v[1], v[2], v[3], v[4]); break;
    case XL_NPER: { const double w = v[1] * (1 + v[0] * v[4]); z = v[0] == 0 ? -(v[2] + v[3]) / v[1] : log((w - v[3] * v[0]) / (w + v[2] * v[0])) / log1p(v[0]); break; }
    case XL_RATE: {                                                   /* v: nper, pmt, pv, fv, due, guess. The rate nearest to the guess: outwards in steps, then halving */
        const double guess = n > 5 && a[5].t != XV_NULL ? v[5] : 0.1; double w = 0.01; z = NAN;
#define XL_AT(r) (v[2] - xl_pv_of((r), v[0], v[1], v[3], v[4]))
        for (int k = 0; k < 200 && isnan(z); k++, w *= 1.15) for (int up = 1; up >= 0 && isnan(z); up--) {
            double lo = up ? guess : fmax(guess - w, -0.99999999), hi = up ? guess + w : guess;
            const double x = XL_AT(lo), y = XL_AT(hi); if (!isfinite(x) || !isfinite(y) || (x < 0) == (y < 0)) continue;
            for (int q = 0; q < 200 && hi - lo > 1e-15 * (1 + fabs(lo)); q++) { const double m = (lo + hi) / 2; if ((XL_AT(m) < 0) == (x < 0)) lo = m; else hi = m; }
            z = (lo + hi) / 2;
        }
        if (isnan(z)) return x_no(c, VU_E_DATA, "there is no rate for these payments");
        if (fabs(z) < 1e-14) z = 0;
        break;
    }
    case XL_IPMT: case XL_PPMT: {                                     /* rate, which, nper, pv, fv, due */
        if (v[1] < 1 || v[1] > v[2]) return x_no(c, VU_E_DATA, "there is no payment with this number");
        const double p = xl_pmt_of(v[0], v[2], v[3], v[4], v[5]); double i = v[5] != 0 && v[1] == 1 ? 0 : xl_fv_of(v[0], v[1] - 1, p, v[3], v[5]) * v[0];
        if (v[5] != 0 && v[1] != 1) i /= 1 + v[0];
        z = how == XL_IPMT ? i : p - i; break;
    }
    case XL_SLN: z = (v[0] - v[1]) / v[2]; break;
    case XL_SYD: z = (v[0] - v[1]) * (v[2] - v[3] + 1) * 2 / (v[2] * (v[2] + 1)); break;
    case XL_DDB: { const double f = (n > 4 ? v[4] : 2) / v[2]; double left = v[0], w = 0; if (v[3] > 1e6) return x_no(c, VU_E_DATA, "too many years"); for (double k = 0; k < v[3]; k++) { w = left * f; if (left - w < v[1]) w = left - v[1]; if (w < 0) w = 0; left -= w; } z = w; break; }
    case XL_EFFECT: z = pow(1 + v[0] / trunc(v[1]), trunc(v[1])) - 1; break;
    case XL_NOMINAL: z = (pow(1 + v[0], 1 / trunc(v[1])) - 1) * trunc(v[1]); break;
    default: z = pow(v[2] / v[1], 1 / v[0]) - 1;
    }
    if (!isfinite(z)) return x_no(c, VU_E_DATA, "there is no result for these numbers");
    *o = xv_float(z); return 0;
}
/* ---- TEXT(value, format) */
static int xl_is_date(const char *f, size_t n) {
    for (size_t k = 0; k < n; k++) {
        if (f[k] == '"') { while (++k < n && f[k] != '"') {} continue; }
        if (f[k] == '\\') { k++; continue; }
        if (strchr("yYdDhHsS", f[k])) return 1;
        if ((f[k] | 32) == 'm') return 1;
        if (strchr("0#", f[k])) return 0;
    }
    return 0;
}
static int xl_show_date(XCtx *c, const XVal *a, const char *f, size_t n, WJBuf *b) {
    int64_t us; XVal t; int32_t y; uint8_t m, d; int noon = 0, hour = 0;
    if (xv_isnum(a)) { if (xv_num(c, a, &t)) return -1; const double v = xv_f(&t); if (!(fabs(v) < 1e8)) return x_no(c, VU_E_DATA, "this number is no date"); us = (int64_t)rint((v - 25569) * 86400) * 1000000; }
    else if (xt_us(c, a, &us)) return -1;
    const int64_t day = xt_floor(us, XT_DAY), s = (us - day * XT_DAY) / 1000000; const int wd = (int)((day % 7 + 11) % 7);
    w5tt_civil_from_days(day, &y, &m, &d);
    for (size_t k = 0; k + 4 < n; k++) if (!strncasecmp(f + k, "am/pm", 5)) noon = 1;
    for (size_t k = 0; k < n;) {
        const char ch = (char)(f[k] | 32); size_t r = 1;
        if (f[k] == '"') { size_t e = k + 1; while (e < n && f[e] != '"') e++; wjb_put(b, f + k + 1, e - k - 1); k = e + 1; continue; }
        if (f[k] == '\\' && k + 1 < n) { wjb_put(b, f + k + 1, 1); k += 2; continue; }
        if (n - k >= 5 && !strncasecmp(f + k, "am/pm", 5)) { vu_s(b, s >= 43200 ? "PM" : "AM"); k += 5; continue; }
        while (k + r < n && (f[k + r] | 32) == ch) r++;
        switch (isalpha((uint8_t)f[k]) ? ch : 0) {
        case 'y': if (r > 2) vu_f(b, "%04d", y); else vu_f(b, "%02d", y % 100); break;
        case 'm': {
            int minute = hour;                                        /* behind an hour, or before seconds */
            for (size_t z = k + r; z < n && !minute; z++) { if ((f[z] | 32) == 's') minute = 1; if (isalpha((uint8_t)f[z])) break; }
            if (minute && r < 3) vu_f(b, r > 1 ? "%02d" : "%d", (int)(s / 60 % 60));
            else if (r > 4) wjb_put(b, xt_mon[m - 1], 1); else if (r == 4) vu_s(b, xt_mon[m - 1]); else if (r == 3) wjb_put(b, xt_mon[m - 1], 3); else vu_f(b, r > 1 ? "%02d" : "%d", (int)m);
            break;
        }
        case 'd': if (r > 3) vu_s(b, xt_wd[wd]); else if (r == 3) wjb_put(b, xt_wd[wd], 3); else vu_f(b, r > 1 ? "%02d" : "%d", (int)d); break;
        case 'h': { int h = (int)(s / 3600); if (noon) h = h % 12 ? h % 12 : 12; vu_f(b, r > 1 ? "%02d" : "%d", h); break; }
        case 's': vu_f(b, r > 1 ? "%02d" : "%d", (int)(s % 60)); break;
        default: wjb_put(b, f + k, r);
        }
        if (isalpha((uint8_t)f[k])) hour = ch == 'h';
        k += r;
    }
    return 0;
}
static int xl_show_num(XCtx *c, double v, const char *f, size_t n, int minus, WJBuf *b) {
    int least = 0, places = 0, needed = 0, group = 0, pct = 0, dot = 0, any = 0, expo = 0, scale = 0; size_t last = 0;
    for (size_t k = 0; k < n; k++) {
        if (f[k] == '"') { while (++k < n && f[k] != '"') {} continue; }
        if (f[k] == '\\' || f[k] == '_' || f[k] == '*') { k++; continue; }
        if ((f[k] | 32) == 'e' && k + 1 < n && (f[k + 1] == '+' || f[k + 1] == '-')) { expo = f[k + 1] == '+' ? 1 : 2; int z = 0; for (k += 2; k < n && f[k] == '0'; k++) z++; expo |= z << 2; k--; continue; }
        if (f[k] == '0' || f[k] == '#' || f[k] == '?') { any = 1; last = k; if (dot) { places++; if (f[k] == '0') needed = places; } else if (f[k] == '0') least++; }
        else if (f[k] == '.') dot = 1; else if (f[k] == '%') pct++;
    }
    for (size_t k = 0; k < n; k++) if (f[k] == ',' && any) { if (k < last) group = 1; else scale++; }
    for (size_t k = 1; k + 1 < n; k++) {                              /* # ?/?, # ??/??, # ?/8 */
        if (f[k] == '"') { while (++k < n && f[k] != '"') {} continue; }
        if (f[k] != '/' || !strchr("?#0", f[k - 1])) continue;
        size_t from = k, to = k + 1; while (from && strchr("?#0", f[from - 1])) from--; while (to < n && (strchr("?#", f[to]) || isdigit((uint8_t)f[to]))) to++;
        const int up = (int)(k - from), low = (int)(to - k - 1), fixed = f[k + 1] >= '1' && f[k + 1] <= '9' ? atoi(f + k + 1) : 0; size_t w = from; while (w && !strchr("?#0", f[w - 1])) w--;
        if (!low || low > 5) break;
        const int whole = w > 0, neg_ = v < 0; double x = fabs(v), big = whole ? floor(x) : 0; x -= big; double top = 0, best = 2, den = 1; const double most = fixed ? fixed : pow(10, low) - 1;
        for (double q = fixed ? fixed : 1; q <= most; q++) { const double z = floor(x * q + 0.5), miss = fabs(x - z / q); if (miss < best - 1e-12) { best = miss; top = z; den = q; } }
        if (whole && top == den) { big++; top = 0; }
        if (neg_ && minus && (big > 0 || top > 0)) wjb_put(b, "-", 1);
        if (whole) { size_t z = w; while (z && strchr("?#0,", f[z - 1])) z--; wjb_put(b, f, z); if (big > 0 || f[w - 1] == '0' || !(top > 0)) vu_f(b, "%.0f", big); wjb_put(b, f + w, from - w); } else wjb_put(b, f, from);
        if (whole && !(top > 0)) for (int z = 0; z < up + 1 + low; z++) wjb_put(b, " ", 1);
        else { char t[60]; int m = snprintf(t, sizeof t, "%.0f", top); for (; m < up; m++) wjb_put(b, f[from] == '0' ? "0" : f[from] == '?' ? " " : "", f[from] == '#' ? 0 : 1); vu_s(b, t); vu_s(b, "/"); m = snprintf(t, sizeof t, "%.0f", den); vu_s(b, t); for (; m < low && !fixed && f[k + 1] == '?'; m++) wjb_put(b, " ", 1); }
        wjb_put(b, f + to, n - to); return 0;
    }
    if (places > 30) return x_no(c, VU_E_DATA, "a format has at most 30 places");
    for (int k = 0; k < pct; k++) v *= 100;
    for (int k = 0; k < scale; k++) v /= 1000;
    const int neg = v < 0; if (neg) v = -v;
    int ex = 0; if (expo && v > 0) { ex = (int)floor(log10(v)); v /= pow(10, ex); const double p = pow(10, places); if (floor(v * p + 0.5) / p >= 10) { v /= 10; ex++; } }
    char t[400], out[600]; int m = 0;
    if (v < 1e15) { const double p = pow(10, places), w = v * p; if (w < 9e15) v = floor(xl_cut(w) + 0.5) / p; }      /* a half goes up, as in a sheet */
    snprintf(t, sizeof t, "%.*f", places, v);
    char *point = strpbrk(t, ".,"); if (point) *point++ = 0; const char *whole = t; while (*whole == '0') whole++;      /* 0 stands only where the format asks for it */
    int w = (int)strlen(whole), pad = least > w ? least - w : 0, len = w + pad, had = 0;
    int frac = places; if (point) while (frac > needed && point[frac - 1] == '0') frac--;
    if (neg && minus && (w || (point && strspn(point, "0") < strlen(point)))) wjb_put(b, "-", 1);
    for (int k = 0; k < len && m < 580; k++) { if (group && k && (len - k) % 3 == 0) out[m++] = ','; out[m++] = k < pad ? '0' : whole[k - pad]; }
    for (size_t k = 0; k < n; k++) {
        if (f[k] == '"') { const size_t e = k + 1; while (++k < n && f[k] != '"') {} wjb_put(b, f + e, k - e); continue; }
        if (f[k] == '\\' && k + 1 < n) { wjb_put(b, f + ++k, 1); continue; }
        if ((f[k] == '_' || f[k] == '*') && k + 1 < n) { if (f[k] == '_') wjb_put(b, " ", 1); k++; continue; }
        if (f[k] == '[') { while (k < n && f[k] != ']') k++; continue; }      /* [Red] */
        if (f[k] == '0' || f[k] == '#' || f[k] == '?' || (f[k] == '.' && any) || (f[k] == ',' && any)) {
            if (!had++) { wjb_put(b, out, (uint64_t)m); if (frac > 0) { wjb_put(b, ".", 1); wjb_put(b, point, (uint64_t)frac); } else if (dot && !places) wjb_put(b, ".", 1); }
            continue;
        }
        if (expo && (f[k] | 32) == 'e' && k + 1 < n && (f[k + 1] == '+' || f[k + 1] == '-')) { vu_f(b, "%c%s%0*d", f[k], ex < 0 ? "-" : (expo & 3) == 1 ? "+" : "", expo >> 2, abs(ex)); k++; while (k + 1 < n && f[k + 1] == '0') k++; continue; }
        wjb_put(b, f + k, 1);
    }
    return 0;
}
static int xl_encodeurl(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XVal t; WJBuf b = {0}; (void)n; (void)how; if (x_text(c, a, &t)) return -1;
    for (uint64_t k = 0; k < t.n; k++) { const uint8_t z = t.v.p[k]; if ((z >= '0' && z <= '9') || ((z | 32) >= 'a' && (z | 32) <= 'z') || (z && strchr("-_.~", z))) wjb_put(&b, &z, 1); else { char q[4]; snprintf(q, sizeof q, "%%%02X", z); wjb_put(&b, q, 3); } }
    return xv_buf(c, XV_TEXT, &b, o);
}
static int xl_text(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XVal t, x; WJBuf b = {0}; const char *part[4]; size_t len[4]; int np = 0, rc; (void)n; (void)how;
    if (xl_plain(c, &a[1], &t)) return -1;
    char *f = (char *)xm_get(c->mem, t.n + 1);
    if (!f) return x_big(c);
    memcpy(f, t.v.p, (size_t)t.n); f[t.n] = 0;
    if (!t.n) return xv_copy(c, XV_TEXT, "", 0, o);
    if (!strcasecmp(f, "general")) return xl_plain(c, a, o);
    const char *from = f; int quoted = 0;
    for (const char *p = f; ; p++) { if (*p == '"') quoted = !quoted; if (*p == '\\' && p[1]) { p++; continue; } if ((*p == ';' && !quoted) || !*p) { if (np < 4) { part[np] = from; len[np++] = (size_t)(p - from); } from = p + 1; } if (!*p) break; }
    int num = xv_isnum(a) && a->t != XV_BOOL; double v = 0;
    if (num) { if (xv_num(c, a, &x)) return -1; v = xv_f(&x); }
    if (a->t == XV_NULL) { num = 1; v = 0; }
    if (a->t == XV_TEXT) { double z; if (!xl_read(a->v.p, a->n, &z)) { num = 1; v = z; } }
    if (a->t == XV_DATE || (num && xl_is_date(part[0], len[0]))) {
        const XVal w = xv_float(v);
        if (a->t == XV_DATE && !xl_is_date(part[0], len[0])) { if (xl_value(c, a, 1, 0, &x)) return -1; rc = xl_show_num(c, xv_f(&x), part[0], len[0], 1, &b); } else rc = xl_show_date(c, a->t == XV_DATE ? a : &w, part[0], len[0], &b);
    } else if (num) { const int k = v < 0 && np > 1 && len[1] ? 1 : v == 0 && np > 2 ? 2 : 0; rc = xl_show_num(c, v, part[k], len[k], k == 0, &b); }
    else {                                                            /* a text: where @ stands in the last part */
        if (xl_plain(c, a, &x)) return -1;
        const int k = np == 4 ? 3 : 0; rc = 0;
        if (!memchr(part[k], '@', len[k])) { if (np < 4) wjb_put(&b, x.v.p, x.n); }
        else for (size_t z = 0; z < len[k]; z++) if (part[k][z] == '@') wjb_put(&b, x.v.p, x.n); else if (part[k][z] != '"') wjb_put(&b, part[k] + z, 1);
    }
    if (rc) { free(b.p); return -1; }
    return xv_buf(c, XV_TEXT, &b, o);
}

#define X_CELL_FNS \
    {"xl_left", 2, 2, 1, 0, xl_part}, {"xl_right", 2, 2, 1, 1, xl_part}, {"xl_mid", 3, 3, 1, 2, xl_part}, {"xl_rept", 2, 2, 1, 3, xl_part}, {"xl_char", 1, 1, 1, 4, xl_part}, {"xl_code", 1, 1, 1, 5, xl_part}, {"xl_bitand", 2, 2, 1, 0, xl_bitwise}, {"xl_bitor", 2, 2, 1, 1, xl_bitwise}, {"xl_bitxor", 2, 2, 1, 2, xl_bitwise}, {"xl_bitlshift", 2, 2, 1, 3, xl_bitwise}, {"xl_bitrshift", 2, 2, 1, 4, xl_bitwise}, \
    {"xl_real", 1, 1, 0, 0, xl_real}, {"xl_atan2", 2, 2, 0, 1, xl_real}, {"xl_dollars", 1, 1, 0, 0, xl_dollars}, {"iserr", 1, 1, 1, 5, xl_try}, \
    {"try", 1, 1, 1, 0, xl_try}, {"xl_na", 0, 0, 0, 0, xl_na}, {"iferror", 2, 2, 1, 1, xl_try}, {"iserror", 1, 1, 1, 2, xl_try}, {"ifna", 2, 2, 1, 3, xl_try}, {"isna", 1, 1, 1, 4, xl_try}, {"xl_timevalue", 1, 1, 0, 0, xl_timevalue}, \
    {"xl_general", 1, 1, 1, 0, xl_general}, {"xl_text", 2, 2, 1, 0, xl_text}, {"xl_encodeurl", 1, 1, 0, 0, xl_encodeurl}, {"xl_lower", 1, 1, 0, 0, xl_case}, {"xl_upper", 1, 1, 0, 1, xl_case}, {"xl_proper", 1, 1, 0, 2, xl_case}, {"xl_value", 1, 1, 1, 0, xl_value}, {"xl_n", 1, 1, 1, 1, xl_value}, {"xl_join", 1, -1, 1, 0, xl_join}, {"xl_textjoin", 3, -1, 1, 1, xl_join}, \
    {"xl_cmp", 2, 2, 1, 0, xl_cmp}, {"xl_exact", 2, 2, 1, 1, xl_cmp}, {"xl_match", 2, 2, 1, 0, xl_match}, {"xl_search", 2, 3, 0, 0, xl_search}, {"xl_find", 2, 3, 0, 1, xl_search}, \
    {"xl_substitute", 3, 4, 1, 0, xl_substitute}, {"xl_before", 2, 6, 0, 0, xl_around}, {"xl_after", 2, 6, 0, 1, xl_around}, {"xl_clean", 1, 1, 0, 0, xl_clean}, {"xl_trim", 1, 1, 0, 1, xl_clean}, \
    {"xl_roundup", 1, 2, 0, 0, xl_round}, {"xl_rounddown", 1, 2, 0, 1, xl_round}, {"xl_mround", 2, 2, 0, 2, xl_round}, {"xl_ceiling", 1, 2, 0, 3, xl_round}, {"xl_floor", 1, 2, 0, 4, xl_round}, {"xl_even", 1, 1, 0, 5, xl_round}, {"xl_odd", 1, 1, 0, 6, xl_round}, {"xl_round", 1, 2, 0, 7, xl_round}, \
    {"xl_roman", 1, 2, 1, 0, xl_roman}, {"xl_arabic", 1, 1, 0, 1, xl_roman}, {"xl_base", 2, 3, 0, 0, xl_base}, {"xl_decimal", 2, 2, 0, 1, xl_base}, \
    {"xl_edate", 2, 2, 0, 0, xl_months}, {"xl_eomonth", 2, 2, 0, 1, xl_months}, {"xl_date", 3, 3, 0, 0, xl_date}, {"xl_datevalue", 1, 1, 0, 1, xl_date}, {"xl_weekday", 1, 2, 0, 0, xl_weekday}, {"xl_weeknum", 1, 2, 0, 1, xl_weekday}, \
    {"xl_networkdays", 2, -1, 1, 0, xl_workdays}, {"xl_workday", 2, -1, 1, 1, xl_workdays}, {"xl_networkdays_intl", 2, -1, 1, 2, xl_workdays}, {"xl_workday_intl", 2, -1, 1, 3, xl_workdays}, {"xl_datedif", 3, 3, 0, 0, xl_datedif}, {"xl_yearfrac", 2, 3, 0, 1, xl_datedif}, {"xl_days360", 2, 3, 0, 2, xl_datedif}, {"xl_days", 2, 2, 0, 3, xl_datedif}, \
    {"xl_pv", 3, 5, 1, XL_PV, xl_money}, {"xl_fv", 3, 5, 1, XL_FV, xl_money}, {"xl_pmt", 3, 5, 1, XL_PMT, xl_money}, {"xl_nper", 3, 5, 1, XL_NPER, xl_money}, {"xl_rate", 3, 6, 1, XL_RATE, xl_money}, {"xl_ipmt", 4, 6, 1, XL_IPMT, xl_money}, {"xl_ppmt", 4, 6, 1, XL_PPMT, xl_money}, \
    {"xl_sln", 3, 3, 0, XL_SLN, xl_money}, {"xl_syd", 4, 4, 0, XL_SYD, xl_money}, {"xl_ddb", 4, 5, 0, XL_DDB, xl_money}, {"xl_effect", 2, 2, 0, XL_EFFECT, xl_money}, {"xl_nominal", 2, 2, 0, XL_NOMINAL, xl_money}, {"xl_rri", 3, 3, 0, XL_RRI, xl_money},
#endif
