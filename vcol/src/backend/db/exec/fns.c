/* fns.c: more functions of SQL: dates and intervals, texts and patterns, hashes, JSON, vectors. Part of exec.c, which includes it after its own functions and before x_eval. */
#ifndef VCOL_EXEC_H
typedef int vdb_fns_part_of_vcol_c;
#else

/* ================================================================ intervals and dates */

/* an interval: months, days and microseconds, which cannot be turned into each other: v.i = microseconds, n = months << 32 | days (both int32) */
#define XT_DAY 86400000000LL
static XVal xt_span(int64_t months, int64_t days, int64_t us) { XVal v = xv_null(); v.t = XV_SPAN; v.v.i = us; v.n = (uint64_t)(uint32_t)(int32_t)months << 32 | (uint32_t)(int32_t)days; return v; }
static int64_t xt_months(const XVal *a) { return (int32_t)(uint32_t)(a->n >> 32); }
static int64_t xt_days(const XVal *a) { return (int32_t)(uint32_t)a->n; }
static int xt_make(XCtx *c, __int128 m, __int128 d, __int128 us, XVal *o) {
    if (m > INT32_MAX || m < INT32_MIN || d > INT32_MAX || d < INT32_MIN || us > INT64_MAX || us < INT64_MIN) return x_no(c, VU_E_DATA, "the interval is out of range");
    *o = xt_span((int64_t)m, (int64_t)d, (int64_t)us); return 0;
}
static int xt_cmp(const XVal *a, const XVal *b) {                     /* for the order a month has 30 days, a day 24 hours */
    const __int128 x = ((__int128)xt_months(a) * 30 + xt_days(a)) * XT_DAY + a->v.i, y = ((__int128)xt_months(b) * 30 + xt_days(b)) * XT_DAY + b->v.i;
    return x < y ? -1 : x > y;
}
static void xt_text(const XVal *a, WJBuf *b) {                        /* 1 year 2 months -3 days 04:05:06.5 */
    const int64_t m = xt_months(a), d = xt_days(a), y = m / 12, mo = m % 12; uint64_t us = a->v.i < 0 ? -(uint64_t)a->v.i : (uint64_t)a->v.i;
    if (y) vu_f(b, "%lld year%s", (long long)y, y == 1 ? "" : "s");
    if (mo) vu_f(b, "%s%lld month%s", b->n ? " " : "", (long long)mo, mo == 1 ? "" : "s");
    if (d) vu_f(b, "%s%lld day%s", b->n ? " " : "", (long long)d, d == 1 ? "" : "s");
    if (us || !b->n) {
        vu_f(b, "%s%s%02llu:%02llu:%02llu", b->n ? " " : "", a->v.i < 0 ? "-" : "", VU_U(us / 3600000000ull), VU_U(us / 60000000ull % 60), VU_U(us / 1000000ull % 60));
        if (us % 1000000) { vu_f(b, ".%06llu", VU_U(us % 1000000)); while (b->p[b->n - 1] == '0') b->n--; }
    }
}
/* the units, by any of their names. us: of one of them; or months, or days */
enum { XU_US, XU_MS, XU_SEC, XU_MIN, XU_HOUR, XU_DAY, XU_WEEK, XU_MONTH, XU_QUARTER, XU_YEAR, XU_DECADE, XU_CENTURY, XU_MILL, XU_DOW, XU_ISODOW, XU_DOY, XU_ISOYEAR, XU_EPOCH, XU_NONE };
static int xt_unit(const uint8_t *p, uint64_t n) {
    static const struct { const char *n; int u; } w[] = {{"microsecond", XU_US}, {"us", XU_US}, {"millisecond", XU_MS}, {"ms", XU_MS}, {"second", XU_SEC}, {"sec", XU_SEC}, {"s", XU_SEC}, {"minute", XU_MIN}, {"min", XU_MIN}, {"hour", XU_HOUR}, {"hr", XU_HOUR}, {"h", XU_HOUR},
        {"day", XU_DAY}, {"d", XU_DAY}, {"week", XU_WEEK}, {"w", XU_WEEK}, {"month", XU_MONTH}, {"mon", XU_MONTH}, {"quarter", XU_QUARTER}, {"year", XU_YEAR}, {"y", XU_YEAR}, {"decade", XU_DECADE}, {"century", XU_CENTURY}, {"centurie", XU_CENTURY}, {"millennium", XU_MILL},
        {"dow", XU_DOW}, {"isodow", XU_ISODOW}, {"doy", XU_DOY}, {"isoyear", XU_ISOYEAR}, {"epoch", XU_EPOCH}};
    for (int cut = 0; cut < 2; cut++) { if (cut && !(n > 2 && (p[n - 1] | 32) == 's')) break; for (size_t k = 0; k < sizeof w / sizeof *w; k++) if (ieq(p, n - (uint64_t)cut, w[k].n)) return w[k].u; }
    return XU_NONE;
}
static int xt_add_unit(int u, double v, double *m, double *d, double *us) {      /* a part of a month goes into days, one of a day into hours */
    static const double month[] = {[XU_MONTH] = 1, [XU_QUARTER] = 3, [XU_YEAR] = 12, [XU_DECADE] = 120, [XU_CENTURY] = 1200, [XU_MILL] = 12000}, part[] = {1, 1e3, 1e6, 6e7, 3.6e9};
    if (u > XU_MILL) return 0;
    if (u <= XU_HOUR) { *us += v * part[u]; return 1; }
    if (u <= XU_WEEK) { double x = v * (u == XU_WEEK ? 7 : 1), w = trunc(x); *d += w; *us += rint((x - w) * (double)XT_DAY); return 1; }
    double x = v * month[u], w = trunc(x), y = (x - w) * 30, z = trunc(y);
    if (u != XU_MONTH) { w = rint(x); y = z = 0; }                     /* 1.5 years are 18 months */
    *m += w; *d += z; *us += rint((y - z) * (double)XT_DAY);
    return 1;
}
/* '1 day 2 hours', '-1 year', '04:05:06.5', '1-2' (years-months), 'P1Y2M3DT4H5M6S'. unit: what a number alone counts, XU_NONE: nothing */
static int xt_read(const uint8_t *s, uint64_t n, int unit, double *m, double *d, double *us) {
    char *z = vu_dup(s, (size_t)n), *p = z, *e; int some = 0, ok = 1;
    *m = *d = *us = 0;
    while (isspace((uint8_t)*p)) p++;
    if ((*p | 32) == 'p' && (isdigit((uint8_t)p[1]) || p[1] == '-' || (p[1] | 32) == 't')) {
        int time = 0; p++;
        while (*p && ok) {
            if ((*p | 32) == 't') { time = 1; p++; continue; }
            double v = strtod(p, &e); if (e == p) { ok = 0; break; }
            const int c = *e | 32; p = *e ? e + 1 : e;
            ok = xt_add_unit(time ? c == 'h' ? XU_HOUR : c == 'm' ? XU_MIN : c == 's' ? XU_SEC : XU_NONE : c == 'y' ? XU_YEAR : c == 'm' ? XU_MONTH : c == 'w' ? XU_WEEK : c == 'd' ? XU_DAY : XU_NONE, v, m, d, us); some = 1;
        }
    } else while (ok) {
        while (isspace((uint8_t)*p) || *p == ',') p++;
        if (!*p) break;
        if (some && !strncasecmp(p, "ago", 3) && !p[3]) { *m = -*m; *d = -*d; *us = -*us; break; }
        const int neg = *p == '-'; char *q = p; if (*q == '-' || *q == '+') q++;
        if (!isdigit((uint8_t)*q) && *q != '.') { ok = 0; break; }
        double v = strtod(q, &e);
        if (*e == ':') {                                              /* h:m[:s] */
            double h = v, mi = strtod(e + 1, &e), se = 0; if (*e == ':') se = strtod(e + 1, &e);
            if (mi >= 60 || se >= 61) ok = 0;
            v = h * 3.6e9 + mi * 6e7 + rint(se * 1e6); *us += neg ? -v : v; some = 1; p = e; continue;
        }
        if (*e == '-' && isdigit((uint8_t)e[1])) { double mo = strtod(e + 1, &e); v = v * 12 + mo; *m += neg ? -v : v; some = 1; p = e; if (mo > 11) ok = 0; continue; }
        while (isspace((uint8_t)*e)) e++;
        char *w = e; while (isalpha((uint8_t)*e)) e++;
        const int u = e > w && strncasecmp(w, "ago", (size_t)(e - w)) ? xt_unit((const uint8_t *)w, (uint64_t)(e - w)) : unit;
        if (e > w && !strncasecmp(w, "ago", (size_t)(e - w))) e = w;
        ok = u != XU_NONE && xt_add_unit(u, neg ? -v : v, m, d, us); some = 1; p = e;
    }
    free(z);
    return ok && some;
}
static int xt_cast(XCtx *c, const XVal *a, int unit, XVal *o) {       /* anything -> interval */
    double m, d, us; XVal t;
    if (a->t == XV_SPAN) { *o = *a; return 0; }
    if (x_text(c, a, &t)) return -1;
    if (a->t == XV_DATE || !xt_read(t.v.p, t.n, unit, &m, &d, &us)) return x_no(c, VU_E_DATA, "'%.*s' is not an interval", (int)(t.n < 60 ? t.n : 60), (const char *)t.v.p);
    if (!(fabs(m) < 2e9 && fabs(d) < 2e9 && fabs(us) < 9.2e18)) return x_no(c, VU_E_DATA, "the interval is out of range");
    return xt_make(c, (__int128)m, (__int128)d, (__int128)rint(us), o);
}
static int xt_us(XCtx *c, const XVal *a, int64_t *us) {               /* a date or time in microseconds */
    *us = 0;
    XVal t;
    if (x_cast(c, a, XV_DATE, 8, &t)) return -1;
    if (t.v.i == INT64_MIN) return x_no(c, VU_E_DATA, "a date was expected");
    *us = t.v.i; return 0;
}
static XVal xt_when(int64_t us) { XVal v = xv_null(); v.t = XV_DATE; v.sc = 8; v.v.i = us; return v; }
static int64_t xt_floor(int64_t a, int64_t b) { return a / b - (a % b < 0); }
static int xt_month_days(int64_t y, int m) { static const uint8_t n[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31}; return m == 2 && !(y % 4) && (y % 100 || !(y % 400)) ? 29 : n[m - 1]; }
static int xt_shift(XCtx *c, int64_t us, const XVal *span, int sign, int64_t *o) {      /* months first (31 January + 1 month: the last of February), then days, then time */
    int64_t day = xt_floor(us, XT_DAY), rest = us - day * XT_DAY; const int64_t mo = sign * xt_months(span);
    if (mo) {
        int32_t y; uint8_t m, d; w5tt_civil_from_days(day, &y, &m, &d);
        const int64_t all = (int64_t)y * 12 + m - 1 + mo, yy = xt_floor(all, 12); const int mm = (int)(all - yy * 12) + 1, most = xt_month_days(yy, mm);
        if (yy < -290000 || yy > 290000) return x_no(c, VU_E_DATA, "the date is out of range");
        day = w5tt_days_from_civil((int32_t)yy, (unsigned)mm, d > most ? (unsigned)most : d);
    }
    const __int128 v = ((__int128)day + sign * xt_days(span)) * XT_DAY + rest + (__int128)sign * span->v.i;
    if (v > INT64_MAX || v <= INT64_MIN) return x_no(c, VU_E_DATA, "the date is out of range");
    *o = (int64_t)v; return 0;
}
/* + - * / with a date or an interval on one side. 1: it was none of these */
static int xt_math(XCtx *c, int op, const XVal *a, const XVal *b, XVal *o) {
    const int da = a->t == XV_DATE, db = b->t == XV_DATE, sa = a->t == XV_SPAN, sb = b->t == XV_SPAN; int64_t x, y; XVal t;
    if (!da && !db && !sa && !sb) return 1;
    if (sa && sb && (op == XO_ADD || op == XO_SUB)) { const int s = op == XO_ADD ? 1 : -1; return xt_make(c, (__int128)xt_months(a) + s * xt_months(b), (__int128)xt_days(a) + s * xt_days(b), (__int128)a->v.i + (__int128)s * b->v.i, o); }
    if ((sa && op == XO_ADD && b->t == XV_TEXT) || (sa && op == XO_SUB && b->t == XV_TEXT)) { if (xt_cast(c, b, XU_NONE, &t)) return -1; return xt_math(c, op, a, &t, o); }
    if (((sa && (op == XO_MUL || op == XO_DIV) && xv_isnum(b)) || (sb && op == XO_MUL && xv_isnum(a)))) {
        const XVal *s = sa ? a : b, *n = sa ? b : a; double f = xv_f(n), m, d, us; if (op == XO_DIV) { if (f == 0) return x_no(c, VU_E_DATA, "division by zero"); f = 1 / f; }
        m = (double)xt_months(s) * f; double mw = trunc(m); d = (double)xt_days(s) * f + rint((m - mw) * 30 * 1e6) / 1e6; double dw = trunc(d); us = (double)s->v.i * f + rint((d - dw) * (double)XT_DAY);
        if (!(fabs(mw) < 2e9 && fabs(dw) < 2e9 && fabs(us) < 9.2e18)) return x_no(c, VU_E_DATA, "the interval is out of range");
        return xt_make(c, (__int128)mw, (__int128)dw, (__int128)rint(us), o);
    }
    if (da && op == XO_SUB && (db || (b->t == XV_TEXT && b->n && isdigit(b->v.p[0]) && b->n >= 10 && b->v.p[4] == '-'))) {
        const int sc = db ? b->sc : b->n > 10 ? 8 : 3;
        if (xt_us(c, a, &x) || xt_us(c, b, &y)) return -1;
        if (a->sc <= 3 && sc <= 3) { *o = xv_int((x - y) / XT_DAY); return 0; }
        const __int128 v = (__int128)x - y; return xt_make(c, 0, v / XT_DAY, v % XT_DAY, o);
    }
    if ((da && (op == XO_ADD || op == XO_SUB)) || (db && op == XO_ADD)) {
        const XVal *w = da ? a : b, *s = da ? b : a;
        if (xt_us(c, w, &x)) return -1;
        if (s->t == XV_INT && w->sc <= 3) { if (s->v.i > 200000000 || s->v.i < -200000000) return x_no(c, VU_E_DATA, "the date is out of range"); t = xt_span(0, s->v.i, 0); if (xt_shift(c, x, &t, op == XO_SUB ? -1 : 1, &y)) return -1; const XVal v = xt_when(y); return x_cast(c, &v, XV_DATE, 3, o); }
        if (s->t == XV_TEXT) { if (xt_cast(c, s, XU_NONE, &t)) return -1; s = &t; }
        if (s->t == XV_SPAN) { if (xt_shift(c, x, s, op == XO_SUB ? -1 : 1, &y)) return -1; *o = xt_when(y); return 0; }
    }
    return x_no(c, VU_E_DATA, "this cannot be calculated with a date or an interval");
}
static int xf_age(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* age(a, b): years, months, days and time from b to a */
    int64_t x, y; (void)how; XVal now = xt_when(xt_floor(c->now_us, XT_DAY) * XT_DAY);
    if (xt_us(c, n > 1 ? a : &now, &x) || xt_us(c, n > 1 ? &a[1] : a, &y)) return -1;
    const int neg = x < y; if (neg) { int64_t t = x; x = y; y = t; }
    int64_t dx = xt_floor(x, XT_DAY), dy = xt_floor(y, XT_DAY), us = (x - dx * XT_DAY) - (y - dy * XT_DAY); int32_t ya, yb; uint8_t ma, mb, da, db;
    w5tt_civil_from_days(dx, &ya, &ma, &da); w5tt_civil_from_days(dy, &yb, &mb, &db);
    int64_t m = ((int64_t)ya - yb) * 12 + ma - mb, d = (int64_t)da - db;
    if (us < 0) { us += XT_DAY; d--; }
    if (d < 0) { m--; d += xt_month_days(yb, mb); }
    *o = neg ? xt_span(-m, -d, -us) : xt_span(m, d, us);
    return 0;
}
static void xt_iso_week(int64_t day, int64_t *year, int *week) { int32_t y; uint8_t m, d; const int64_t th = day + 3 - ((day % 7 + 10) % 7); w5tt_civil_from_days(th, &y, &m, &d); *year = y; *week = (int)((th - w5tt_days_from_civil(y, 1, 1)) / 7) + 1; }      /* the week belongs to the year of its Thursday. 1970-01-01 was one */
static int xf_part(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {     /* date_part('year', x), extract(year from x) */
    XVal u; int64_t us; (void)n; (void)how;
    if (x_text(c, a, &u)) return -1;
    const int k = xt_unit(u.v.p, u.n);
    if (a[1].t == XV_SPAN) {
        const XVal *s = &a[1]; const int64_t m = xt_months(s), d = xt_days(s), t = s->v.i;
        switch (k) {
        case XU_YEAR: *o = xv_int(m / 12); return 0; case XU_MONTH: *o = xv_int(m % 12); return 0; case XU_DAY: *o = xv_int(d); return 0; case XU_HOUR: *o = xv_int(t / 3600000000LL); return 0; case XU_MIN: *o = xv_int(t / 60000000 % 60); return 0;
        case XU_SEC: *o = xv_dec(t % 60000000, 6); return 0; case XU_MS: *o = xv_dec(t % 60000000, 3); return 0; case XU_US: *o = xv_int(t % 60000000); return 0;
        case XU_EPOCH: *o = xv_dec(((__int128)(m / 12) * 31557600 + (__int128)(m % 12) * 2592000 + (__int128)d * 86400) * 1000000 + t, 6); return 0;
        default: return x_no(c, VU_E_DATA, "an interval has no part '%.*s'", (int)(u.n < 40 ? u.n : 40), (const char *)u.v.p);
        }
    }
    if (xt_us(c, &a[1], &us)) return -1;
    const int64_t day = xt_floor(us, XT_DAY), t = us - day * XT_DAY; int32_t y; uint8_t m, d; int64_t iy; int iw; w5tt_civil_from_days(day, &y, &m, &d); xt_iso_week(day, &iy, &iw);
    const int dow = (int)(((day % 7) + 11) % 7);
    switch (k) {
    case XU_YEAR: *o = xv_int(y); break; case XU_MONTH: *o = xv_int(m); break; case XU_DAY: *o = xv_int(d); break; case XU_HOUR: *o = xv_int(t / 3600000000LL); break; case XU_MIN: *o = xv_int(t / 60000000 % 60); break;
    case XU_SEC: *o = xv_dec(t % 60000000, 6); break; case XU_MS: *o = xv_dec(t % 60000000, 3); break; case XU_US: *o = xv_int(t % 60000000); break;
    case XU_QUARTER: *o = xv_int((m + 2) / 3); break; case XU_WEEK: *o = xv_int(iw); break; case XU_ISOYEAR: *o = xv_int(iy); break; case XU_DOW: *o = xv_int(dow); break; case XU_ISODOW: *o = xv_int(dow ? dow : 7); break;
    case XU_DOY: *o = xv_int(day - w5tt_days_from_civil(y, 1, 1) + 1); break; case XU_DECADE: *o = xv_int(xt_floor(y, 10)); break; case XU_CENTURY: *o = xv_int(y > 0 ? (y + 99) / 100 : y / 100 - 1); break; case XU_MILL: *o = xv_int(y > 0 ? (y + 999) / 1000 : y / 1000 - 1); break;
    case XU_EPOCH: *o = xv_dec(us, 6); break;
    default: return x_no(c, VU_E_DATA, "a date has no part '%.*s'", (int)(u.n < 40 ? u.n : 40), (const char *)u.v.p);
    }
    return 0;
}
static int xf_field(XCtx *c, const XVal *a, uint32_t n, int unit, XVal *o) {      /* year(x), month(x) .. */
    static const char *const w[] = {[XU_YEAR] = "year", [XU_MONTH] = "month", [XU_DAY] = "day", [XU_HOUR] = "hour", [XU_MIN] = "minute", [XU_SEC] = "second", [XU_QUARTER] = "quarter", [XU_WEEK] = "week", [XU_DOW] = "dow", [XU_DOY] = "doy", [XU_EPOCH] = "epoch"};
    const XVal v[2] = {xv_bytes(XV_TEXT, w[unit], strlen(w[unit])), a[0]};
    return xf_part(c, v, n + 1, 0, o);
}
static int xf_dtrunc(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {   /* date_trunc('month', x) */
    XVal u; int64_t us; (void)n; (void)how;
    if (x_text(c, a, &u)) return -1;
    const int k = xt_unit(u.v.p, u.n); static const int64_t per[] = {1, 1000, 1000000, 60000000, 3600000000LL};
    if (a[1].t == XV_SPAN) {
        int64_t m = xt_months(&a[1]), d = xt_days(&a[1]), t = a[1].v.i;
        if (k <= XU_HOUR) t -= t % per[k]; else if (k == XU_DAY) t = 0; else if (k == XU_MONTH) d = t = 0; else if (k == XU_QUARTER) { m -= m % 3; d = t = 0; } else if (k == XU_YEAR) { m -= m % 12; d = t = 0; } else return x_no(c, VU_E_DATA, "an interval cannot be cut to '%.*s'", (int)(u.n < 40 ? u.n : 40), (const char *)u.v.p);
        *o = xt_span(m, d, t); return 0;
    }
    if (xt_us(c, &a[1], &us)) return -1;
    if (k <= XU_HOUR) { *o = xt_when(xt_floor(us, per[k]) * per[k]); return 0; }
    int64_t day = xt_floor(us, XT_DAY); int32_t y; uint8_t m, d; w5tt_civil_from_days(day, &y, &m, &d);
    switch (k) {
    case XU_DAY: break; case XU_WEEK: day -= (day % 7 + 10) % 7; break; case XU_MONTH: day -= d - 1; break; case XU_QUARTER: day = w5tt_days_from_civil(y, (unsigned)((m - 1) / 3 * 3 + 1), 1); break; case XU_YEAR: day = w5tt_days_from_civil(y, 1, 1); break;
    case XU_DECADE: day = w5tt_days_from_civil((int32_t)(xt_floor(y, 10) * 10), 1, 1); break; case XU_CENTURY: day = w5tt_days_from_civil((int32_t)(xt_floor(y - 1, 100) * 100 + 1), 1, 1); break; case XU_MILL: day = w5tt_days_from_civil((int32_t)(xt_floor(y - 1, 1000) * 1000 + 1), 1, 1); break;
    default: return x_no(c, VU_E_DATA, "a date cannot be cut to '%.*s'", (int)(u.n < 40 ? u.n : 40), (const char *)u.v.p);
    }
    *o = xt_when(day * XT_DAY);
    return 0;
}
static const char *const xt_mon[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"}, *const xt_wd[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
enum { TF_NONE, TF_YYYY, TF_YY, TF_MONTH, TF_MON, TF_MM, TF_DAY, TF_DY, TF_DDD, TF_DD, TF_D, TF_IYYY, TF_IW, TF_WW, TF_Q, TF_HH24, TF_HH12, TF_MI, TF_SSSS, TF_SS, TF_MS, TF_US, TF_AM };
static int xt_token(const char *p, uint64_t n, int *len) {
    static const struct { const char *w; int t; } w[] = {{"YYYY", TF_YYYY}, {"YY", TF_YY}, {"MONTH", TF_MONTH}, {"MON", TF_MON}, {"MM", TF_MM}, {"DAY", TF_DAY}, {"DY", TF_DY}, {"DDD", TF_DDD}, {"DD", TF_DD}, {"D", TF_D}, {"IYYY", TF_IYYY}, {"IW", TF_IW}, {"WW", TF_WW}, {"Q", TF_Q},
        {"HH24", TF_HH24}, {"HH12", TF_HH12}, {"HH", TF_HH12}, {"MI", TF_MI}, {"SSSS", TF_SSSS}, {"SS", TF_SS}, {"MS", TF_MS}, {"US", TF_US}, {"AM", TF_AM}, {"PM", TF_AM}};
    for (size_t k = 0; k < sizeof w / sizeof *w; k++) { *len = (int)strlen(w[k].w); if (n >= (uint64_t)*len && !strncasecmp(p, w[k].w, (size_t)*len)) return w[k].t; }
    return TF_NONE;
}
static void xt_word(WJBuf *b, const char *w, int cut, const char *as, int pad) {      /* in the case the pattern has: MON, Mon, mon */
    char t[16]; snprintf(t, sizeof t, "%.*s", cut ? cut : 15, w); const int up = isupper((uint8_t)as[0]) && isupper((uint8_t)as[1]), low = islower((uint8_t)as[0]);
    for (char *z = t; *z; z++) *z = (char)(up ? toupper((uint8_t)*z) : low ? tolower((uint8_t)*z) : *z);
    vu_f(b, "%-*s", pad, t);
}
static int xt_numfmt(XCtx *c, const XVal *a, const char *f, uint64_t n, XVal *o) {      /* to_char of a number: 9 0 . , S MI FM, other characters as they are */
    int before = 0, after = 0, dot = 0, zero = -1, fm = 0, sign = 0; uint64_t k; XVal x, d;
    for (k = 0; k < n; k++) {
        if (n - k >= 2 && !strncasecmp(f + k, "FM", 2)) { fm = 1; k++; } else if (n - k >= 2 && !strncasecmp(f + k, "MI", 2)) { sign = 2; k++; } else if ((f[k] | 32) == 's') sign = 1;
        else if (f[k] == '9' || f[k] == '0') { if (f[k] == '0' && zero < 0 && !dot) zero = before; if (dot) after++; else before++; } else if (f[k] == '.' || (f[k] | 32) == 'd') dot = 1;
    }
    if (before + after > 36) return x_no(c, VU_E_DATA, "the pattern has too many digits");
    if (xv_num(c, a, &x) || x_cast(c, &x, XV_DEC, after, &d)) return -1;
    char dig[48]; __int128 v = d.v.d; const int neg = v < 0; if (neg) v = -v; int m = before + after; dig[m] = 0;
    for (int z = m; z-- > 0;) { dig[z] = (char)('0' + (int)(v % 10)); v /= 10; }
    const int big = v != 0; int first = 0; while (first < before - 1 && dig[first] == '0' && (zero < 0 || first < zero)) first++;
    if (before && dig[first] == '0' && zero < 0 && after && first == before - 1) first = before;
    WJBuf b = {0}; int at = 0, seen = 0, put = 0; dot = 0;
    if (!sign && !fm && !neg) vu_s(&b, " ");
    for (k = 0; k < n; k++) {
        if (n - k >= 2 && !strncasecmp(f + k, "FM", 2)) { k++; continue; }
        if (n - k >= 2 && !strncasecmp(f + k, "MI", 2)) { vu_s(&b, neg ? "-" : fm ? "" : " "); k++; continue; }
        if ((f[k] | 32) == 's') { vu_s(&b, neg ? "-" : "+"); continue; }
        if (f[k] == '9' || f[k] == '0') {
            const int i = at++; if (big) { vu_s(&b, "#"); continue; }
            if (dot || i >= first) { if (!put && neg && !sign) vu_s(&b, "-"); put = 1; if (!(dot && fm && f[k] == '9' && strspn(dig + i, "0") == strlen(dig + i))) wjb_put(&b, dig + i, 1); seen = 1; } else if (!fm) vu_s(&b, " ");
        } else if (f[k] == '.' || (f[k] | 32) == 'd') { if (!put && neg && !sign) vu_s(&b, "-"); put = 1; vu_s(&b, "."); dot = 1; }
        else if (f[k] == ',' || (f[k] | 32) == 'g') { if (seen) vu_s(&b, ","); else if (!fm) vu_s(&b, " "); }
        else wjb_put(&b, f + k, 1);
    }
    return xv_buf(c, XV_TEXT, &b, o);
}
static int xf_tochar(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XVal f; int64_t us; (void)n; (void)how; WJBuf b = {0};
    if (x_text(c, &a[1], &f)) return -1;
    const char *p = (const char *)f.v.p; int len;
    if (xv_isnum(a) && a->t != XV_BOOL) return xt_numfmt(c, a, p, f.n, o);
    int64_t mo = 0; const int span = a->t == XV_SPAN;
    if (span) { us = a->v.i + xt_days(a) * XT_DAY; mo = xt_months(a); } else if (xt_us(c, a, &us)) return -1;
    const int64_t day = xt_floor(us, XT_DAY), t = us - day * XT_DAY; int32_t y; uint8_t m, d; int64_t iy; int iw; w5tt_civil_from_days(day, &y, &m, &d); xt_iso_week(day, &iy, &iw);
    if (span) { y = (int32_t)(mo / 12); m = (uint8_t)(llabs(mo) % 12); d = (uint8_t)xt_days(a); }
    const int dow = (int)(((day % 7) + 11) % 7), doy = (int)(day - w5tt_days_from_civil(y, 1, 1)) + 1; int64_t h = span ? a->v.i / 3600000000LL : t / 3600000000LL; const int64_t s = (span ? llabs(a->v.i) : t);
    for (uint64_t k = 0; k < f.n;) {
        if (p[k] == '"') { for (k++; k < f.n && p[k] != '"'; k++) wjb_put(&b, p + k, 1); k++; continue; }
        const int fm = f.n - k >= 2 && !strncasecmp(p + k, "FM", 2); if (fm) k += 2;
        const int w = fm ? 1 : 2, tk = xt_token(p + k, f.n - k, &len);
        switch (tk) {
        case TF_YYYY: vu_f(&b, "%0*d", fm ? 1 : 4, y); break; case TF_YY: vu_f(&b, "%0*d", w, ((y % 100) + 100) % 100); break; case TF_IYYY: vu_f(&b, "%0*lld", fm ? 1 : 4, (long long)iy); break;
        case TF_MM: vu_f(&b, "%0*d", w, m); break; case TF_MONTH: xt_word(&b, xt_mon[(m + 11) % 12], 0, p + k, fm ? 0 : 9); break; case TF_MON: xt_word(&b, xt_mon[(m + 11) % 12], 3, p + k, 0); break;
        case TF_DD: vu_f(&b, "%0*d", w, d); break; case TF_DDD: vu_f(&b, "%0*d", fm ? 1 : 3, doy); break; case TF_D: vu_f(&b, "%d", dow + 1); break; case TF_DAY: xt_word(&b, xt_wd[dow], 0, p + k, fm ? 0 : 9); break; case TF_DY: xt_word(&b, xt_wd[dow], 3, p + k, 0); break;
        case TF_Q: vu_f(&b, "%d", (m + 2) / 3); break; case TF_WW: vu_f(&b, "%0*d", w, (doy - 1) / 7 + 1); break; case TF_IW: vu_f(&b, "%0*d", w, iw); break;
        case TF_HH24: vu_f(&b, "%0*lld", w, (long long)h); break; case TF_HH12: vu_f(&b, "%0*lld", w, (long long)((h + 11) % 12 + 1)); break; case TF_MI: vu_f(&b, "%0*lld", w, (long long)(s / 60000000 % 60)); break;
        case TF_SS: vu_f(&b, "%0*lld", w, (long long)(s / 1000000 % 60)); break; case TF_SSSS: vu_f(&b, "%lld", (long long)(s / 1000000)); break; case TF_MS: vu_f(&b, "%03lld", (long long)(s / 1000 % 1000)); break; case TF_US: vu_f(&b, "%06lld", (long long)(s % 1000000)); break;
        case TF_AM: vu_s(&b, islower((uint8_t)p[k]) ? (h % 24 < 12 ? "am" : "pm") : h % 24 < 12 ? "AM" : "PM"); break;
        default: wjb_put(&b, p + k, 1); len = 1;
        }
        k += (uint64_t)len;
    }
    return xv_buf(c, XV_TEXT, &b, o);
}
static int xf_todate(XCtx *c, const XVal *a, uint32_t n, int unit, XVal *o) {      /* to_date(text, pattern), to_timestamp(text, pattern), to_timestamp(seconds) */
    XVal s, f;
    if (n == 1) {
        if (unit == 3 || (!xv_isnum(a))) return x_cast(c, a, XV_DATE, unit, o);
        if (a->t == XV_FLOAT) { if (!(fabs(a->v.f) < 9e12)) return x_no(c, VU_E_DATA, "the date is out of range"); *o = xt_when((int64_t)rint(a->v.f * 1e6)); return 0; }
        XVal d; if (x_cast(c, a, XV_DEC, 6, &d)) return -1; if (d.v.d > INT64_MAX || d.v.d <= INT64_MIN) return x_no(c, VU_E_DATA, "the date is out of range"); *o = xt_when((int64_t)d.v.d); return 0;
    }
    if (x_text(c, a, &s) || x_text(c, &a[1], &f)) return -1;
    const char *p = (const char *)f.v.p, *t = (const char *)s.v.p, *e = t + s.n; int64_t y = 1970, mo = 1, d = 1, h = 0, mi = 0, se = 0, us = 0, doy = 0; int pm = -1, twelve = 0, len;
    for (uint64_t k = 0; k < f.n;) {
        if (f.n - k >= 2 && !strncasecmp(p + k, "FM", 2)) { k += 2; continue; }
        const int tk = xt_token(p + k, f.n - k, &len);
        if (tk == TF_NONE) { const int c0 = p[k++]; if (isspace((uint8_t)c0)) { while (t < e && isspace((uint8_t)*t)) t++; } else if (t < e && (*t == c0 || (!isalnum((uint8_t)*t) && !isalnum((uint8_t)c0)))) t++; continue; }
        k += (uint64_t)len;
        while (t < e && isspace((uint8_t)*t)) t++;
        if (tk == TF_MONTH || tk == TF_MON) { int z = 0; for (; z < 12; z++) { size_t l = strlen(xt_mon[z]); if ((size_t)(e - t) >= l && !strncasecmp(t, xt_mon[z], l)) { t += l; break; } if (e - t >= 3 && !strncasecmp(t, xt_mon[z], 3)) { t += 3; break; } } if (z == 12) goto wrong; mo = z + 1; continue; }
        if (tk == TF_DAY || tk == TF_DY) { while (t < e && isalpha((uint8_t)*t)) t++; continue; }
        if (tk == TF_AM) { if (e - t < 2 || (t[1] | 32) != 'm') goto wrong; pm = (*t | 32) == 'p'; t += 2; continue; }
        const int next = k < f.n ? xt_token(p + k, f.n - k, &len) : TF_NONE, most = tk == TF_YYYY ? (next ? 4 : 9) : tk == TF_DDD || tk == TF_MS ? 3 : tk == TF_US ? 6 : tk == TF_SSSS ? 5 : 2; int m = 0; int64_t v = 0;
        while (t < e && isdigit((uint8_t)*t) && m < most) { v = v * 10 + (*t++ - '0'); m++; }
        if (!m) goto wrong;
        switch (tk) {
        case TF_YYYY: y = v; break; case TF_YY: y = v + (v < 70 ? 2000 : 1900); break; case TF_MM: mo = v; break; case TF_DD: d = v; break; case TF_DDD: doy = v; break; case TF_HH24: h = v; break; case TF_HH12: h = v; twelve = 1; break;
        case TF_MI: mi = v; break; case TF_SS: se = v; break; case TF_SSSS: h = v / 3600; mi = v / 60 % 60; se = v % 60; break; case TF_MS: while (m++ < 3) v *= 10; us = v * 1000; break; case TF_US: while (m++ < 6) v *= 10; us = v; break;
        default: return x_no(c, VU_E_UNSUPPORTED, "this part of the pattern can be written, but not read");
        }
    }
    if (twelve) { if (h < 1 || h > 12) goto wrong; h = h % 12 + (pm > 0 ? 12 : 0); }
    if (y < -200000 || y > 200000 || mo < 1 || mo > 12 || d < 1 || d > xt_month_days(y, (int)mo) || h > 23 || mi > 59 || se > 60) goto wrong;
    { int64_t day = w5tt_days_from_civil((int32_t)y, (unsigned)mo, (unsigned)d); if (doy) day = w5tt_days_from_civil((int32_t)y, 1, 1) + doy - 1; const XVal v = xt_when(day * XT_DAY + ((h * 60 + mi) * 60 + se) * 1000000 + us); if (unit == 3) return x_cast(c, &v, XV_DATE, 3, o); *o = v; return 0; }
wrong:
    return x_no(c, VU_E_DATA, "'%.*s' does not fit the pattern '%.*s'", (int)(s.n < 60 ? s.n : 60), (const char *)s.v.p, (int)(f.n < 60 ? f.n : 60), p);
}
static int xf_mkdate(XCtx *c, const XVal *a, uint32_t n, int unit, XVal *o) {      /* make_date(y, m, d), make_timestamp(y, m, d, h, mi, s) */
    int64_t v[5] = {0}; double s = 0; XVal t;
    for (uint32_t k = 0; k < n && k < 5; k++) if (xs_int(c, &a[k], &v[k])) return -1;
    if (n > 5) { if (xv_num(c, &a[5], &t)) return -1; s = xv_f(&t); }
    if (v[0] < -200000 || v[0] > 200000 || v[1] < 1 || v[1] > 12 || v[2] < 1 || v[2] > xt_month_days(v[0], (int)v[1]) || v[3] < 0 || v[3] > 23 || v[4] < 0 || v[4] > 59 || !(s >= 0 && s < 61)) return x_no(c, VU_E_DATA, "there is no such date");
    t = xt_when(w5tt_days_from_civil((int32_t)v[0], (unsigned)v[1], (unsigned)v[2]) * XT_DAY + (v[3] * 60 + v[4]) * 60000000 + (int64_t)rint(s * 1e6));
    if (unit == 3) return x_cast(c, &t, XV_DATE, 3, o);
    *o = t; return 0;
}
static int xf_lastday(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) { int64_t us; int32_t y; uint8_t m, d; (void)n; (void)how; if (xt_us(c, a, &us)) return -1; w5tt_civil_from_days(xt_floor(us, XT_DAY), &y, &m, &d); const XVal t = xt_when(w5tt_days_from_civil(y, m, (unsigned)xt_month_days(y, m)) * XT_DAY); return x_cast(c, &t, XV_DATE, 3, o); }
static int xf_dateadd(XCtx *c, const XVal *a, uint32_t n, int op, XVal *o) { XVal t = a[0]; (void)n; if (t.t == XV_TEXT && x_cast(c, a, XV_DATE, a->n > 10 ? 8 : 3, &t)) return -1; const int r = xt_math(c, op, &t, &a[1], o); return r == 1 ? x_no(c, VU_E_DATA, "a date and an interval were expected") : r; }
static int xf_datediff(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) { int64_t x, y; (void)n; (void)how; if (xt_us(c, a, &x) || xt_us(c, &a[1], &y)) return -1; *o = xv_int(xt_floor(x, XT_DAY) - xt_floor(y, XT_DAY)); return 0; }
static int xf_clock(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) { (void)c; (void)a; (void)n; (void)how; *o = xt_when(vu_now_ms() * 1000); return 0; }      /* the time now, not that of the command */
static int xf_zone(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {     /* x AT TIME ZONE '+02:00': times are kept in UTC; names of zones would need tables that change every year */
    XVal z; int64_t us; int h = 0, m = 0, k = 0; (void)n; (void)how;
    if (x_text(c, &a[1], &z) || xt_us(c, a, &us)) return -1;
    char t[12]; snprintf(t, sizeof t, "%.*s", (int)(z.n < 11 ? z.n : 11), (const char *)z.v.p);
    if (strcasecmp(t, "utc") && strcasecmp(t, "z") && strcasecmp(t, "gmt")) { if ((*t != '+' && *t != '-') || sscanf(t + 1, "%2d:%2d%n", &h, &m, &k) < 1 || h > 14 || m > 59) return x_no(c, VU_E_UNSUPPORTED, "a time zone is written as 'UTC' or '+02:00'"); }
    const int64_t by = (h * 60LL + m) * 60000000; *o = xt_when(*t == '-' ? us - by : us + by);
    return 0;
}

/* ================================================================ texts, patterns, hashes */

static int xf_pad(XCtx *c, const XVal *a, uint32_t n, int right, XVal *o) {
    XVal t[3]; int64_t want; t[2] = xv_bytes(XV_TEXT, " ", 1);
    if (x_text(c, a, &t[0]) || xs_int(c, &a[1], &want) || (n > 2 && x_text(c, &a[2], &t[2]))) return -1;
    int64_t have = (int64_t)xu_len(t[0].v.p, t[0].n); if (want < 0) want = 0;
    if (want <= have || !t[2].n) { const uint64_t e = xs_at(&t[0], want); *o = xv_bytes(XV_TEXT, t[0].v.p, want < have ? e : t[0].n); return 0; }
    if (want > 1 << 28) return x_no(c, VU_E_LIMIT, "the text would be longer than 256 million characters");
    WJBuf b = {0}; if (right) wjb_put(&b, t[0].v.p, t[0].n);
    for (uint64_t k = 0; have < want; have++) { const uint64_t e = xu_next(t[2].v.p, t[2].n, k); wjb_put(&b, t[2].v.p + k, e - k); k = e >= t[2].n ? 0 : e; }
    if (!right) wjb_put(&b, t[0].v.p, t[0].n);
    return xv_buf(c, XV_TEXT, &b, o);
}
static int xf_split(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {    /* split_part(text, separator, 2); -1: the last */
    XVal t[2]; int64_t k; uint64_t at = 0, m = 1, z; (void)n; (void)how;
    if (xs_texts(c, a, 2, t) || xs_int(c, &a[2], &k)) return -1;
    if (!k) return x_no(c, VU_E_DATA, "split_part: parts are counted from 1");
    if (!t[1].n) { *o = k == 1 || k == -1 ? t[0] : xv_bytes(XV_TEXT, "", 0); return 0; }
    if (k < 0) { while ((z = xs_find(&t[0], &t[1], at)) != UINT64_MAX) { m++; at = z + t[1].n; } k += (int64_t)m + 1; at = 0; if (k < 1) { *o = xv_bytes(XV_TEXT, "", 0); return 0; } }
    while (--k && (z = xs_find(&t[0], &t[1], at)) != UINT64_MAX) at = z + t[1].n;
    if (k) { *o = xv_bytes(XV_TEXT, "", 0); return 0; }
    z = xs_find(&t[0], &t[1], at); *o = xv_bytes(XV_TEXT, t[0].v.p + at, (z == UINT64_MAX ? t[0].n : z) - at);
    return 0;
}
static int xf_initcap(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) { XVal t; int in = 0; (void)n; (void)how; if (x_text(c, a, &t) || xv_copy(c, XV_TEXT, t.v.p, t.n, o)) return -1; uint8_t *p = (uint8_t *)(uintptr_t)o->v.p; for (uint64_t k = 0; k < o->n; k++) { const int w = isalnum(p[k]) || p[k] >= 128; if (p[k] < 128) p[k] = (uint8_t)(in ? tolower(p[k]) : toupper(p[k])); in = w; } return 0; }
static int xf_translate(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XVal t[3]; WJBuf b = {0}; (void)how;
    if (xs_texts(c, a, n, t)) return -1;
    for (uint64_t k = 0, e; k < t[0].n; k = e) {
        e = xu_next(t[0].v.p, t[0].n, k); int64_t no = 0, hit = -1;
        for (uint64_t z = 0, y; z < t[1].n; z = y, no++) { y = xu_next(t[1].v.p, t[1].n, z); if (y - z == e - k && !memcmp(t[1].v.p + z, t[0].v.p + k, (size_t)(e - k))) { hit = no; break; } }
        if (hit < 0) { wjb_put(&b, t[0].v.p + k, e - k); continue; }
        const uint64_t z = xs_at(&t[2], hit); if (z < t[2].n) wjb_put(&b, t[2].v.p + z, xu_next(t[2].v.p, t[2].n, z) - z);
    }
    return xv_buf(c, XV_TEXT, &b, o);
}
static int xf_ascii(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) { XVal t; (void)n; (void)how; if (x_text(c, a, &t)) return -1; const char *p = (const char *)t.v.p; *o = xv_int(t.n ? mr_cp(&p, p + t.n) : 0); return 0; }
static int xf_chr(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) { int64_t v; WJBuf b = {0}; (void)n; (void)how; if (xs_int(c, a, &v)) return -1; if (v < 1 || v > 0x10ffff || (v >= 0xd800 && v < 0xe000)) return x_no(c, VU_E_DATA, "%lld is no character", (long long)v); uint8_t u[4]; int m = v < 0x80 ? 1 : v < 0x800 ? 2 : v < 0x10000 ? 3 : 4; static const uint8_t lead[] = {0, 0, 0xc0, 0xe0, 0xf0}; for (int k = m; k-- > 1; v >>= 6) u[k] = (uint8_t)(0x80 | (v & 63)); u[0] = (uint8_t)(m == 1 ? v : lead[m] | v); wjb_put(&b, u, (uint64_t)m); return xv_buf(c, XV_TEXT, &b, o); }
static int xf_edge(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {     /* 0 starts_with, 1 ends_with, 2 contains */
    XVal t[2]; if (xs_texts(c, a, n, t)) return -1;
    *o = xv_bool(how == 2 ? xs_find(&t[0], &t[1], 0) != UINT64_MAX : t[1].n <= t[0].n && !memcmp(t[0].v.p + (how ? t[0].n - t[1].n : 0), t[1].v.p, (size_t)t[1].n)); return 0;
}
static int xf_overlay(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {  /* overlay(text, new, from, count) */
    XVal t[2]; int64_t from, m; WJBuf b = {0}; (void)how;
    if (xs_texts(c, a, 2, t) || xs_int(c, &a[2], &from)) return -1;
    m = (int64_t)xu_len(t[1].v.p, t[1].n); if (n > 3 && xs_int(c, &a[3], &m)) return -1;
    if (from < 1 || m < 0) return x_no(c, VU_E_DATA, "overlay: a place from 1 on and a count that is not negative are needed");
    const uint64_t x = xs_at(&t[0], from - 1), y = m > INT64_MAX - from ? t[0].n : xs_at(&t[0], from - 1 + m);
    wjb_put(&b, t[0].v.p, x); wjb_put(&b, t[1].v.p, t[1].n); wjb_put(&b, t[0].v.p + y, t[0].n - y); return xv_buf(c, XV_TEXT, &b, o);
}
static int xf_quote(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {    /* '..' for a value, ".." for a name; quote_nullable */
    XVal t; WJBuf b = {0}; const char q = how == 1 ? '"' : '\''; (void)n;
    if (a->t == XV_NULL) { *o = how == 2 ? xv_bytes(XV_TEXT, "NULL", 4) : xv_null(); return 0; }
    if (x_text(c, a, &t)) return -1;
    if (how == 1) { int plain = t.n && !isdigit(t.v.p[0]); for (uint64_t k = 0; k < t.n; k++) plain &= islower(t.v.p[k]) || isdigit(t.v.p[k]) || t.v.p[k] == '_'; if (plain) { *o = t; return 0; } }
    wjb_put(&b, &q, 1); for (uint64_t k = 0; k < t.n; k++) { if (t.v.p[k] == (uint8_t)q) wjb_put(&b, &q, 1); wjb_put(&b, t.v.p + k, 1); } wjb_put(&b, &q, 1);
    return xv_buf(c, XV_TEXT, &b, o);
}
static int xf_format(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {   /* format('%s of %I: %L', ..) */
    XVal t, v; WJBuf b = {0}; uint32_t next = 1; (void)how;
    if (a->t == XV_NULL) { *o = xv_null(); return 0; }
    if (x_text(c, a, &t)) return -1;
    for (uint64_t k = 0; k < t.n; k++) {
        if (t.v.p[k] != '%') { wjb_put(&b, t.v.p + k, 1); continue; }
        if (++k >= t.n) break;
        if (t.v.p[k] == '%') { vu_s(&b, "%"); continue; }
        uint64_t z = k; uint32_t no = 0; while (z < t.n && isdigit(t.v.p[z]) && no < 1000) no = no * 10 + t.v.p[z++] - '0'; if (z > k && z < t.n && t.v.p[z] == '$') { next = no; k = z + 1; }
        const int f = k < t.n ? t.v.p[k] : 0;
        if (f != 's' && f != 'I' && f != 'L') { free(b.p); return x_no(c, VU_E_DATA, "format: %%s, %%I, %%L or %%%% was expected"); }
        if (!next || next >= n) { free(b.p); return x_no(c, VU_E_DATA, "format: there are too few values"); }
        const XVal *x = &a[next++];
        if (f == 's') { if (x->t == XV_NULL) continue; if (x_text(c, x, &v)) { free(b.p); return -1; } } else { if (x->t == XV_NULL && f == 'I') { free(b.p); return x_no(c, VU_E_DATA, "format: a name cannot be null"); } if (xf_quote(c, x, 1, f == 'I' ? 1 : 2, &v)) { free(b.p); return -1; } }
        wjb_put(&b, v.v.p, v.n);
    }
    return xv_buf(c, XV_TEXT, &b, o);
}
static void xh_md5(const uint8_t *p, uint64_t n, uint8_t out[16]) {
    static const uint8_t r[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}}; uint32_t h[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476}, w[16], tab[64];
    for (int k = 0; k < 64; k++) tab[k] = (uint32_t)(int64_t)(fabs(sin(k + 1)) * 4294967296.0);
    const uint64_t all = (n + 8) / 64 + 1;
    for (uint64_t b = 0; b < all; b++) {
        uint8_t t[64]; const uint64_t at = b * 64, have = at < n ? (n - at < 64 ? n - at : 64) : 0;
        memset(t, 0, 64); if (have) memcpy(t, p + at, (size_t)have);
        if (have < 64 && at <= n) t[have] = 0x80;
        if (b == all - 1) for (int k = 0; k < 8; k++) t[56 + k] = (uint8_t)(n * 8 >> (8 * k));
        for (int k = 0; k < 16; k++) w[k] = (uint32_t)t[4 * k] | (uint32_t)t[4 * k + 1] << 8 | (uint32_t)t[4 * k + 2] << 16 | (uint32_t)t[4 * k + 3] << 24;
        uint32_t a = h[0], x = h[1], c = h[2], d = h[3];
        for (int k = 0; k < 64; k++) {
            const int q = k / 16; uint32_t f = !q ? (x & c) | (~x & d) : q == 1 ? (d & x) | (~d & c) : q == 2 ? x ^ c ^ d : c ^ (x | ~d); const int g = !q ? k : q == 1 ? (5 * k + 1) % 16 : q == 2 ? (3 * k + 5) % 16 : 7 * k % 16;
            f += a + tab[k] + w[g]; a = d; d = c; c = x; x += f << r[q][k % 4] | f >> (32 - r[q][k % 4]);
        }
        h[0] += a; h[1] += x; h[2] += c; h[3] += d;
    }
    for (int k = 0; k < 16; k++) out[k] = (uint8_t)(h[k / 4] >> (8 * (k % 4)));
}
static int xh_bytes(XCtx *c, const XVal *a, XVal *t) { if (xv_long(a)) { *t = *a; return 0; } return x_text(c, a, t); }
static int xf_hash(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {     /* 0 md5 as hexadecimal text, 1 sha256 as bytes */
    XVal t; uint8_t h[32]; WJBuf b = {0}; (void)n;
    if (xh_bytes(c, a, &t)) return -1;
    if (how) { v9_sha256(t.v.p, t.n, h); return xv_copy(c, XV_BYTES, h, 32, o); }
    xh_md5(t.v.p, t.n, h); for (int k = 0; k < 16; k++) vu_f(&b, "%02x", h[k]);
    return xv_buf(c, XV_TEXT, &b, o);
}
static int xf_code(XCtx *c, const XVal *a, uint32_t n, int back, XVal *o) {    /* encode(bytes, 'hex' | 'base64'), decode(text, ..) */
    XVal t, f; WJBuf b = {0}; (void)n;
    if (xh_bytes(c, a, &t) || x_text(c, &a[1], &f)) return -1;
    const int hex = ieq(f.v.p, f.n, "hex");
    if (!hex && !ieq(f.v.p, f.n, "base64")) return x_no(c, VU_E_DATA, "encode, decode: hex or base64");
    if (!back) { if (hex) for (uint64_t k = 0; k < t.n; k++) vu_f(&b, "%02x", t.v.p[k]); else b64(t.v.p, t.n, &b); return xv_buf(c, XV_TEXT, &b, o); }
    uint32_t w = 0; int bits = 0; const int by = hex ? 4 : 6;
    for (uint64_t k = 0; k < t.n; k++) {
        const int z = t.v.p[k]; int v = hex ? (isxdigit(z) ? (isdigit(z) ? z - '0' : (z | 32) - 'a' + 10) : -1) : isupper(z) ? z - 'A' : islower(z) ? z - 'a' + 26 : isdigit(z) ? z - '0' + 52 : z == '+' || z == '-' ? 62 : z == '/' || z == '_' ? 63 : -1;
        if (isspace(z) || (!hex && z == '=')) continue;
        if (v < 0) { free(b.p); return x_no(c, VU_E_DATA, "decode: the text is not %s", hex ? "hexadecimal" : "base64"); }
        w = w << by | (uint32_t)v; bits += by; if (bits >= 8) { bits -= 8; const uint8_t u = (uint8_t)(w >> bits); wjb_put(&b, &u, 1); }
    }
    if (hex && bits) { free(b.p); return x_no(c, VU_E_DATA, "decode: half a byte is left over"); }
    return xv_buf(c, XV_BYTES, &b, o);
}
static int xf_base(XCtx *c, const XVal *a, uint32_t n, int base, XVal *o) { int64_t v; char t[72]; int k = 71; (void)n; if (xs_int(c, a, &v)) return -1; uint64_t u = (uint64_t)v; t[k] = 0; do t[--k] = "0123456789abcdef"[u % (unsigned)base]; while (u /= (unsigned)base); return xv_copy(c, XV_TEXT, t + k, (uint64_t)(71 - k), o); }
static int xf_uuid(XCtx *c, const XVal *a, uint32_t n, int seven, XVal *o) {   /* 4: chance alone; 7: begins with the time, so new ones sort last */
    uint8_t u[16]; WJBuf b = {0}; (void)a; (void)n;
    if (v9_random_bytes(u, 16)) return x_no(c, VU_E_OTHER, "no random bytes");
    if (seven) { const uint64_t ms = (uint64_t)vu_now_ms(); for (int k = 0; k < 6; k++) u[k] = (uint8_t)(ms >> (8 * (5 - k))); }
    u[6] = (uint8_t)((u[6] & 15) | (seven ? 0x70 : 0x40)); u[8] = (uint8_t)((u[8] & 63) | 128);
    for (int k = 0; k < 16; k++) vu_f(&b, k == 4 || k == 6 || k == 8 || k == 10 ? "-%02x" : "%02x", u[k]);
    return xv_buf(c, XV_TEXT, &b, o);
}
/* the pattern of the last call stays: it is mostly the same one for every row */
typedef struct { MRe *re; char *text; uint64_t n; char opt[8]; } XPat;
static __thread XPat xr_kept;
static const MRe *xr_make(XCtx *c, const XVal *p, const char *opt) {
    XPat *k = &xr_kept; const char *why = "";
    if (k->re && k->n == p->n && !strcmp(k->opt, opt) && !memcmp(k->text, p->v.p, (size_t)p->n)) return k->re;
    mr_free(k->re); free(k->text); k->re = NULL; k->text = vu_dup(p->v.p, (size_t)p->n); k->n = p->n; snprintf(k->opt, sizeof k->opt, "%s", opt);      /* the pattern reads its text only while it is made */
    if (p->n > 100000) { x_no(c, VU_E_LIMIT, "the pattern is too long"); return NULL; }
    if (!(k->re = mr_make(k->text, (uint32_t)p->n, k->opt, &why))) x_no(c, VU_E_DATA, "the pattern '%.*s': %s", (int)(p->n < 60 ? p->n : 60), (const char *)p->v.p, why);
    return k->re;
}
static void (*x_done_more)(void);                                    /* sql/query.c: the processes of functions of add-ons end with the command */
void x_done(void) { if (x_done_more) x_done_more(); mr_free(xr_kept.re); free(xr_kept.text); memset(&xr_kept, 0, sizeof xr_kept); }
static int xr_flags(XCtx *c, const XVal *f, char opt[8], int *all) { size_t n = 0; *all = 0; for (uint64_t k = 0; f && k < f->n; k++) { const char x = (char)f->v.p[k]; if (x == 'g') *all = 1; else if (strchr("imsx", x) && n < 7) opt[n++] = x; else if (x != 'c' && x != 'n') return x_no(c, VU_E_DATA, "a flag of a pattern is g, i, m, s or x"); } opt[n] = 0; return 0; }
static int xr_two(XCtx *c, const XVal *a, XVal *t) { if (xs_texts(c, a, 2, t)) return -1; return t[0].n >= UINT32_MAX ? x_no(c, VU_E_LIMIT, "the text is too long for a pattern") : 0; }
static int xf_match(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {    /* how 1: letters of both sizes are the same. regexp_like(text, pattern, flags), ~ */
    XVal t[3]; char opt[8] = ""; int all; const MRe *r;
    if (xr_two(c, a, t) || (n > 2 && (x_text(c, &a[2], &t[2]) || xr_flags(c, &t[2], opt, &all)))) return -1;
    if (how && !strchr(opt, 'i') && strlen(opt) < 7) strcat(opt, "i");
    if (!(r = xr_make(c, &t[1], opt))) return -1;
    *o = xv_bool(mr_find(r, (const char *)t[0].v.p, (uint32_t)t[0].n)); return 0;
}
static int xf_similar(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {  /* SIMILAR TO: % and _ as in LIKE, | * + ? { } ( ) [ ] as in patterns, for the whole text */
    XVal t[2], p; WJBuf b = {0}; const MRe *r; (void)n; (void)how; int in = 0;
    if (xr_two(c, a, t)) return -1;
    vu_s(&b, "^(");
    for (uint64_t k = 0; k < t[1].n; k++) {
        const uint8_t x = t[1].v.p[k];
        if (x == '\\' && k + 1 < t[1].n) { if (!isalnum(t[1].v.p[k + 1])) vu_s(&b, "\\"); wjb_put(&b, t[1].v.p + ++k, 1); continue; }
        if (x == '[') in = 1; else if (x == ']') in = 0;
        if (!in && x == '%') vu_s(&b, ".*"); else if (!in && x == '_') vu_s(&b, "."); else { if (!in && (x == '.' || x == '^' || x == '$')) vu_s(&b, "\\"); wjb_put(&b, &x, 1); }
    }
    vu_s(&b, ")$");
    if (xv_buf(c, XV_TEXT, &b, &p) || !(r = xr_make(c, &p, "s"))) return -1;
    *o = xv_bool(mr_find(r, (const char *)t[0].v.p, (uint32_t)t[0].n)); return 0;
}
static int xf_rfind(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o);
static int xf_rsub(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {     /* regexp_replace(text, pattern, new, flags): \1 .. \9 and \& stand for what was found. Without g only the first. how 1: a fifth argument says which one, below 0 from the end, 0: all */
    XVal t[4]; char opt[8] = ""; int all = 0; const MRe *r; WJBuf b = {0}; MCaps m; int64_t which = 0, hit = 0;
    if (xr_two(c, a, t) || x_text(c, &a[2], &t[2]) || (n > 3 && (x_text(c, &a[3], &t[3]) || xr_flags(c, &t[3], opt, &all))) || !(r = xr_make(c, &t[1], opt))) return -1;
    const char *s = (const char *)t[0].v.p; const uint32_t len = (uint32_t)t[0].n; uint32_t at = 0, from = 0;
    if (how) { XVal q, w[2] = {t[0], t[1]}; if (xs_int(c, &a[4], &which)) return -1; if (which < 0) { XVal u[3] = {w[0], w[1], t[3]}; if (xf_rfind(c, u, 3, 2, &q)) return -1; which += q.v.i + 1; if (which < 1) { *o = t[0]; return 0; } } all = 1; }
    while (from <= len && mr_span(r, s, len, from, &m)) {
        wjb_put(&b, s + at, m.at[0] - at);
        if (which && ++hit != which) wjb_put(&b, s + m.at[0], m.at[1] - m.at[0]);
        else for (uint64_t k = 0; k < t[2].n; k++) {
            const uint8_t x = t[2].v.p[k], y = k + 1 < t[2].n ? t[2].v.p[k + 1] : 0; const int g = x == '\\' && y == '&' ? 0 : x == '\\' && y >= '0' && y <= '9' ? y - '0' : -1;
            if (g >= 0) { if (m.at[2 * g] != UINT32_MAX && m.at[2 * g + 1] != UINT32_MAX) wjb_put(&b, s + m.at[2 * g], m.at[2 * g + 1] - m.at[2 * g]); k++; } else { if (x == '\\' && y == '\\') k++; wjb_put(&b, &x, 1); }
        }
        at = m.at[1]; if (c->mem->max && b.n > c->mem->max) { free(b.p); return x_big(c); }
        if (!all) break;
        from = m.at[1] > m.at[0] ? m.at[1] : (uint32_t)xu_next((const uint8_t *)s, len, m.at[1]);
        if (m.at[1] == m.at[0] && m.at[1] >= len) break;
    }
    wjb_put(&b, s + at, len - at);
    return xv_buf(c, XV_TEXT, &b, o);
}
static int xf_rfind(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {    /* 0 regexp_substr(text, pattern, flags), 1 regexp_match: a list with the groups, 2 regexp_count, 3 regexp_instr, 4 regexp_matches: a list of lists, 5 regexp_split: a list, 6 all that was found */
    XVal t[3]; char opt[8] = ""; int all = 0; const MRe *r; WJBuf b = {0}; MCaps m;
    if (xr_two(c, a, t) || (n > 2 && (x_text(c, &a[2], &t[2]) || xr_flags(c, &t[2], opt, &all))) || !(r = xr_make(c, &t[1], opt))) return -1;
    const char *s = (const char *)t[0].v.p; const uint32_t len = (uint32_t)t[0].n; uint32_t from = 0, at = 0; int64_t hits = 0;
    const int one = how == 0 || how == 1 || how == 3;
    if (how >= 4) vu_s(&b, "[");
    while (from <= len && mr_span(r, s, len, from, &m)) {
        const uint32_t ng = r->ngroup < MR_GROUPS - 1 ? r->ngroup : MR_GROUPS - 1;
        if (how == 0) { *o = xv_bytes(XV_TEXT, s + m.at[0], m.at[1] - m.at[0]); return 0; }
        if (how == 3) { *o = xv_int((int64_t)xu_len((const uint8_t *)s, m.at[0]) + 1); return 0; }
        if (how == 6) { if (hits) vu_s(&b, ","); wj_quote((const uint8_t *)s + m.at[0], m.at[1] - m.at[0], 0, &b); }
        if (how == 1 || how == 4) { if (hits) vu_s(&b, ","); vu_s(&b, "["); for (uint32_t g = ng ? 1 : 0; g <= ng; g++) { if (g > 1) vu_s(&b, ","); if (m.at[2 * g] == UINT32_MAX || m.at[2 * g + 1] == UINT32_MAX) vu_s(&b, "null"); else wj_quote((const uint8_t *)s + m.at[2 * g], m.at[2 * g + 1] - m.at[2 * g], 0, &b); } vu_s(&b, "]"); }
        hits++;
        if (one) return xv_buf(c, XV_JSON, &b, o);
        const int empty = m.at[1] == m.at[0];
        if (how == 5 && !(empty && (m.at[0] == 0 || m.at[0] >= len))) { if (b.n > 1) vu_s(&b, ","); wj_quote((const uint8_t *)s + at, m.at[0] - at, 0, &b); at = m.at[1]; }
        if (empty && m.at[1] >= len) break;
        from = empty ? (uint32_t)xu_next((const uint8_t *)s, len, m.at[1]) : m.at[1];
    }
    if (how == 2) { *o = xv_int(hits); return 0; }
    if (how == 3) { *o = xv_int(0); return 0; }
    if (one) { free(b.p); *o = xv_null(); return 0; }
    if (how == 5) { if (b.n > 1) vu_s(&b, ","); wj_quote((const uint8_t *)s + at, len - at, 0, &b); }
    if (how == 6 && !hits) { free(b.p); *o = xv_null(); return 0; }
    vu_s(&b, "]");
    return xv_buf(c, XV_JSON, &b, o);
}

/* ================================================================ JSON */

static int xj_put(XCtx *c, const XVal *a, WJBuf *b) { XVal t; if (a->t == XV_NULL) { vu_s(b, "null"); return 0; } if (a->t == XV_TEXT) return wj_quote(a->v.p, a->n, 0, b) ? x_no(c, VU_E_DATA, "the text is not UTF-8") : 0; if (x_cast(c, a, XV_JSON, 0, &t)) return -1; wjb_put(b, t.v.p, t.n); return 0; }
static int xf_jmake(XCtx *c, const XVal *a, uint32_t n, int obj, XVal *o) {    /* json_build_array(..), json_build_object(name, value, ..) */
    WJBuf b = {0}; XVal t;
    if (obj && n % 2) return x_no(c, VU_E_ARG, "json_build_object needs a value for every name");
    vu_s(&b, obj ? "{" : "[");
    for (uint32_t k = 0; k < n; k++) {
        if (k) vu_s(&b, obj && k % 2 ? ":" : ",");
        if (obj && !(k % 2)) { if (a[k].t == XV_NULL || x_text(c, &a[k], &t)) { free(b.p); return a[k].t == XV_NULL ? x_no(c, VU_E_DATA, "a name in JSON cannot be null") : -1; } if (wj_quote(t.v.p, t.n, 0, &b)) { free(b.p); return x_no(c, VU_E_DATA, "the text is not UTF-8"); } }
        else if (xj_put(c, &a[k], &b)) { free(b.p); return -1; }
    }
    vu_s(&b, obj ? "}" : "]");
    return xv_buf(c, XV_JSON, &b, o);
}
static int xf_tojson(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) { WJBuf b = {0}; (void)n; (void)how; if (xj_put(c, a, &b)) { free(b.p); return -1; } return xv_buf(c, XV_JSON, &b, o); }
static int xj_open(XCtx *c, const XVal *a, WJDoc *d, int64_t *x) { wj_init(d); if (!xv_long(a)) { wj_free(d); return x_no(c, VU_E_DATA, "a document was expected"); } if ((*x = wj_parse(d, a->v.p, a->n)) < 0) { wj_free(d); return x_no(c, VU_E_DATA, "the text is not JSON"); } return 0; }
/* a path: $.a.b[0]."with space"[last], or a.b without the $; {a,b,0} as in the #> of others */
typedef struct { const char *k; uint32_t n; int64_t at; int idx; } XStep;
enum { XJ_DEEP = 64 };
static int xj_path(XCtx *c, const XVal *p, XStep *s, uint32_t *n) {
    const char *z = (const char *)p->v.p, *e = z + p->n; *n = 0;
    if (z < e && *z == '{') {                                         /* a number is a place in a list or the name of a member */
        for (z++, e--; z < e && *e == '}' && *n < XJ_DEEP; ++*n) {
            const char *q = z; while (q < e && *q != ',') q++;
            XStep *x = &s[*n]; memset(x, 0, sizeof *x); x->k = z; x->n = (uint32_t)(q - z); char t[24]; snprintf(t, sizeof t, "%.*s", (int)(x->n < 23 ? x->n : 23), z); char *y; x->at = strtoll(t, &y, 10); x->idx = y > t && !*y ? 2 : 0;
            z = q < e ? q + 1 : q;
        }
        if (z < e) goto wrong;
        return 0;
    }
    if (z < e && *z == '$') z++;
    while (z < e) {
        if (*n == XJ_DEEP) return x_no(c, VU_E_LIMIT, "a path has at most %d steps", XJ_DEEP);
        XStep *x = &s[*n]; memset(x, 0, sizeof *x);
        if (*z == '[') { char *q; if (e - z > 5 && !strncmp(z + 1, "last]", 5)) { x->at = -1; z += 6; } else { char t[24]; snprintf(t, sizeof t, "%.*s", (int)(e - z - 1 < 23 ? e - z - 1 : 23), z + 1); x->at = strtoll(t, &q, 10); if (q == t || *q != ']') goto wrong; z += 2 + (q - t); } x->idx = 1; ++*n; continue; }
        if (*z == '.') z++;
        if (z < e && *z == '"') { const char *q = memchr(z + 1, '"', (size_t)(e - z - 1)); if (!q) goto wrong; x->k = z + 1; x->n = (uint32_t)(q - z - 1); z = q + 1; }
        else { const char *q = z; while (q < e && *q != '.' && *q != '[') q++; if (q == z) goto wrong; x->k = z; x->n = (uint32_t)(q - z); z = q; }
        if (x->n == 1 && *x->k == '*') return x_no(c, VU_E_UNSUPPORTED, "* in a path is not supported: use json_each");
        ++*n;
    }
    return 0;
wrong:
    return x_no(c, VU_E_DATA, "'%.*s' is not a path such as $.a.b[0]", (int)(p->n < 60 ? p->n : 60), (const char *)p->v.p);
}
static uint32_t xj_count(const WJNode *n) { return n->t == WJ_OBJ ? n->n / 2 : n->n; }      /* n of an object counts names and values */
static int64_t xj_step(const WJDoc *d, int64_t x, const XStep *s) {    /* -1: it is not there */
    const WJNode *n = &d->node[x]; uint64_t q = (uint64_t)x + 1; int64_t hit = -1;
    if (s->idx == 1 || (s->idx && n->t == WJ_ARR)) { int64_t at = s->at < 0 ? s->at + n->n : s->at; if (n->t != WJ_ARR || at < 0 || at >= (int64_t)n->n) return -1; while (at--) q = wj_next(d, q); return (int64_t)q; }
    if (n->t != WJ_OBJ) return -1;
    for (uint32_t k = 0; k < xj_count(n); k++) { const WJNode *w = &d->node[q]; const uint64_t v = wj_next(d, q); if (w->v.s.b == s->n && !memcmp(d->text + w->v.s.a, s->k, s->n)) hit = (int64_t)v; q = wj_next(d, v); }      /* of names that stand twice the last one counts */
    return hit;
}
static int xj_give(XCtx *c, const WJDoc *d, int64_t v, int text, XVal *o) {
    WJBuf b = {0}; *o = xv_null(); if (text) v = x_plain(d, v);
    if (v < 0 || (text && d->node[v].t == WJ_NULL)) return 0;
    if (text && d->node[v].t == WJ_STR) return xv_copy(c, XV_TEXT, d->text + d->node[v].v.s.a, d->node[v].v.s.b, o);
    if (wj_dump(d, (uint64_t)v, 0, &b)) { free(b.p); return x_no(c, VU_E_DATA, "a value of the document cannot be written as JSON"); }
    return xv_buf(c, text ? XV_TEXT : XV_JSON, &b, o);
}
static int xf_jget(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {     /* 0 json_extract, 1 json_value (as text), 2 json_exists, 3 json_typeof, 4 json_length. With one or more paths; several of json_extract: a list */
    WJDoc d; int64_t x; XStep s[XJ_DEEP]; XVal p; uint32_t m; WJBuf b = {0}; int rc = 0;
    if (xj_open(c, a, &d, &x)) return -1;
    if (!how && n > 2) vu_s(&b, "[");
    for (uint32_t k = 1; !k || k < (n < 2 ? 2 : n); k++) {
        int64_t v = x; m = 0;
        if (n > 1 && ((rc = x_text(c, &a[k], &p)) || (rc = xj_path(c, &p, s, &m)))) break;
        for (uint32_t z = 0; z < m && v >= 0; z++) v = xj_step(&d, v, &s[z]);
        if (how == 2) *o = xv_bool(v >= 0);
        else if (how == 3) { static const char *const w[] = {"null", "boolean", "boolean", "number", "number", "number", "string", "array", "object"}; *o = v < 0 ? xv_null() : xv_bytes(XV_TEXT, w[d.node[v].t], strlen(w[d.node[v].t])); }
        else if (how == 4) *o = v < 0 ? xv_null() : xv_int(d.node[v].t == WJ_ARR || d.node[v].t == WJ_OBJ ? xj_count(&d.node[v]) : 1);
        else if (n > 2 && !how) { if (b.n > 1) vu_s(&b, ","); if (v < 0) vu_s(&b, "null"); else wj_dump(&d, (uint64_t)v, 0, &b); }
        else rc = xj_give(c, &d, v, how == 1, o);
        if (how || n < 3) break;
    }
    if (!rc && b.n) { vu_s(&b, "]"); rc = xv_buf(c, XV_JSON, &b, o); }
    free(b.p); wj_free(&d);
    return rc;
}
/* the document again with a change at a path. how: 0 set, 1 only where nothing is (insert), 2 only where something is (replace), 3 take out, 4 behind the end of a list (append) */
static int xj_edit(const WJDoc *d, int64_t x, const XStep *s, uint32_t n, int how, const WJBuf *v, WJBuf *b) {
    const WJNode *w = &d->node[x]; uint64_t q = (uint64_t)x + 1; uint32_t put = 0; int hit = 0;
    if (!n) {
        if (how == 4) { if (w->t != WJ_ARR) return wj_dump(d, (uint64_t)x, 0, b); vu_s(b, "["); for (uint32_t k = 0; k < w->n; k++, q = wj_next(d, q)) { wj_dump(d, q, 0, b); vu_s(b, ","); } wjb_put(b, v->p, v->n); vu_s(b, "]"); return 0; }
        if (how == 1) return wj_dump(d, (uint64_t)x, 0, b);
        wjb_put(b, v->p, v->n); return 0;
    }
    const int64_t to = xj_step(d, x, s); const int gone = how == 3 && n == 1;
    if (to < 0 && (how >= 2 || n > 1 || (s->idx ? w->t != WJ_ARR : w->t != WJ_OBJ))) return wj_dump(d, (uint64_t)x, 0, b);
    if (w->t != WJ_ARR && w->t != WJ_OBJ) return wj_dump(d, (uint64_t)x, 0, b);
    vu_s(b, w->t == WJ_OBJ ? "{" : "[");
    for (uint32_t k = 0; k < xj_count(w); k++) {
        const uint64_t key = q; if (w->t == WJ_OBJ) q = wj_next(d, q);
        hit = (int64_t)q == to;
        if (!(hit && gone)) { if (put++) vu_s(b, ","); if (w->t == WJ_OBJ) { wj_dump(d, key, 0, b); vu_s(b, ":"); } if (hit) xj_edit(d, (int64_t)q, s + 1, n - 1, how, v, b); else wj_dump(d, q, 0, b); }
        q = wj_next(d, q);
    }
    if (to < 0) { if (put) vu_s(b, ","); if (w->t == WJ_OBJ) { wj_quote((const uint8_t *)s->k, s->n, 0, b); vu_s(b, ":"); } wjb_put(b, v->p, v->n); }
    vu_s(b, w->t == WJ_OBJ ? "}" : "]");
    return 0;
}
static int xf_jset(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {     /* json_set(doc, path, value, path, value ..), json_remove(doc, path ..) */
    XVal cur = a[0], p; const uint32_t by = how == 3 ? 1 : 2;
    if (n < 2 || (n - 1) % by) return x_no(c, VU_E_ARG, "a document, then paths%s are needed", how == 3 ? "" : ", each with a value");
    for (uint32_t k = 0; k < n; k++) if (a[k].t == XV_NULL && (k == 0 || (k - 1) % by == 0)) { *o = xv_null(); return 0; }
    for (uint32_t k = 1; k < n; k += by) {
        WJDoc d; int64_t x; XStep s[XJ_DEEP]; uint32_t m; WJBuf v = {0}, b = {0}; int rc = 0;
        if (xj_open(c, &cur, &d, &x)) return -1;
        if ((rc = x_text(c, &a[k], &p)) || (rc = xj_path(c, &p, s, &m)) || (by == 2 && (rc = xj_put(c, &a[k + 1], &v)))) { free(v.p); wj_free(&d); return rc; }
        if (how == 3 && !m) { free(v.p); wj_free(&d); return x_no(c, VU_E_DATA, "the whole document cannot be taken out of itself"); }
        xj_edit(&d, x, s, m, how, &v, &b); free(v.p); wj_free(&d);
        if (xv_buf(c, XV_JSON, &b, &cur)) return -1;
    }
    *o = cur; return 0;
}
static void xj_val(const WJDoc *d, int64_t x, XVal *o) {              /* a value without parts as SQL has it; text points into the document */
    const WJNode *n = &d->node[x];
    *o = n->t == WJ_TRUE || n->t == WJ_FALSE ? xv_bool(n->t == WJ_TRUE) : n->t == WJ_INT ? xv_int(n->v.i) : n->t == WJ_FLOAT ? xv_float(n->v.f) : n->t == WJ_STR ? xv_bytes(XV_TEXT, d->text + n->v.s.a, n->v.s.b) : xv_null();
    if (n->t == WJ_BIG && !xv_number(d->text + n->v.s.a, n->v.s.b, 1, o)) *o = xv_null();
}
static int xf_among(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {    /* op, all, value, list: value = ANY (list) */
    WJDoc d; int64_t x; int r, open = 0, rc = 0; const int op = (int)a[0].v.i, all = a[1].v.i != 0; (void)n; (void)how;
    if (a[2].t == XV_NULL || a[3].t == XV_NULL) { *o = xv_null(); return 0; }
    if (xj_open(c, &a[3], &d, &x)) return -1;
    if (d.node[x].t != WJ_ARR) { wj_free(&d); return x_no(c, VU_E_DATA, "ANY and ALL need a list or a subquery"); }
    *o = xv_bool(all); uint64_t q = (uint64_t)x + 1;
    for (uint32_t k = 0; k < d.node[x].n && !rc; k++, q = wj_next(&d, q)) {
        XVal v, w; WJBuf b = {0}; xj_val(&d, (int64_t)q, &v);
        if (d.node[q].t >= WJ_ARR) { wj_dump(&d, q, 0, &b); if (xv_buf(c, XV_JSON, &b, &v)) { rc = -1; break; } } else if (v.t == XV_TEXT && a[2].t != XV_TEXT) { if (xv_copy(c, XV_TEXT, v.v.p, v.n, &w)) { rc = -1; break; } v = w; }
        if (v.t == XV_NULL) { open = 1; continue; }
        if (x_cmp(c, &a[2], &v, &r)) { rc = -1; break; }
        const int is = op == XO_EQ ? !r : op == XO_NE ? r != 0 : op == XO_LT ? r < 0 : op == XO_LE ? r <= 0 : op == XO_GT ? r > 0 : r >= 0;
        if (is != all) { *o = xv_bool(!all); wj_free(&d); return 0; }
    }
    if (open) *o = xv_null();
    wj_free(&d); return rc;
}
static void xj_merge(const WJDoc *d, int64_t x, const WJDoc *e, int64_t y, int deep, WJBuf *b) {      /* deep: RFC 7396, where null takes a member out; else the members of the second one win */
    const WJNode *w = &d->node[x < 0 ? 0 : x], *v = &e->node[y]; uint32_t put = 0;
    if (v->t != WJ_OBJ || (!deep && (x < 0 || w->t != WJ_OBJ))) { wj_dump(e, (uint64_t)y, 0, b); return; }
    vu_s(b, "{");
    if (x >= 0 && w->t == WJ_OBJ) for (uint64_t q = (uint64_t)x + 1, k = 0; k < xj_count(w); k++) {
        const XStep s = {(const char *)d->text + d->node[q].v.s.a, (uint32_t)d->node[q].v.s.b, 0, 0}; const uint64_t val = wj_next(d, q); const int64_t hit = xj_step(e, y, &s);
        if (!(deep && hit >= 0 && e->node[hit].t == WJ_NULL)) { if (put++) vu_s(b, ","); wj_dump(d, q, 0, b); vu_s(b, ":"); if (hit < 0) wj_dump(d, val, 0, b); else if (deep) xj_merge(d, (int64_t)val, e, hit, 1, b); else wj_dump(e, (uint64_t)hit, 0, b); }
        q = wj_next(d, val);
    }
    for (uint64_t q = (uint64_t)y + 1, k = 0; k < xj_count(v); k++) {
        const XStep s = {(const char *)e->text + e->node[q].v.s.a, (uint32_t)e->node[q].v.s.b, 0, 0}; const uint64_t val = wj_next(e, q);
        if ((x < 0 || w->t != WJ_OBJ || xj_step(d, x, &s) < 0) && !(deep && e->node[val].t == WJ_NULL)) { if (put++) vu_s(b, ","); wj_dump(e, q, 0, b); vu_s(b, ":"); if (deep) xj_merge(d, -1, e, (int64_t)val, 1, b); else wj_dump(e, val, 0, b); }
        q = wj_next(e, val);
    }
    vu_s(b, "}");
}
static int xj_two(XCtx *c, const XVal *a, WJDoc *d, int64_t *x, WJDoc *e, int64_t *y) { if (xj_open(c, a, d, x)) return -1; if (xj_open(c, &a[1], e, y)) { wj_free(d); return -1; } return 0; }
static int xf_jmerge(XCtx *c, const XVal *a, uint32_t n, int deep, XVal *o) {
    WJDoc d, e; int64_t x, y; WJBuf b = {0}; (void)n; if (xj_two(c, a, &d, &x, &e, &y)) return -1;
    xj_merge(&d, x, &e, y, deep, &b); wj_free(&d); wj_free(&e); return xv_buf(c, XV_JSON, &b, o);
}
static int xf_jcat(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {     /* a || b of two documents: members together, lists behind each other; anything else counts as a list with one value */
    WJDoc d[2]; int64_t x[2]; WJBuf b = {0}; uint32_t put = 0; (void)n; (void)how;
    if (xj_two(c, a, &d[0], &x[0], &d[1], &x[1])) return -1;
    if (d[0].node[x[0]].t == WJ_OBJ && d[1].node[x[1]].t == WJ_OBJ) xj_merge(&d[0], x[0], &d[1], x[1], 0, &b);
    else {
        vu_s(&b, "[");
        for (int k = 0; k < 2; k++) { const WJNode *w = &d[k].node[x[k]]; if (w->t != WJ_ARR) { if (put++) vu_s(&b, ","); wj_dump(&d[k], (uint64_t)x[k], 0, &b); continue; } uint64_t q = (uint64_t)x[k] + 1; for (uint32_t z = 0; z < w->n; z++, q = wj_next(&d[k], q)) { if (put++) vu_s(&b, ","); wj_dump(&d[k], q, 0, &b); } }
        vu_s(&b, "]");
    }
    wj_free(&d[0]); wj_free(&d[1]);
    return xv_buf(c, XV_JSON, &b, o);
}
static int xj_same(const WJDoc *d, int64_t x, const WJDoc *e, int64_t y) {      /* two values without parts */
    const WJNode *u = &d->node[x], *v = &e->node[y];
    if ((u->t == WJ_INT || u->t == WJ_FLOAT) && (v->t == WJ_INT || v->t == WJ_FLOAT)) return u->t == WJ_INT && v->t == WJ_INT ? u->v.i == v->v.i : (u->t == WJ_INT ? (double)u->v.i : u->v.f) == (v->t == WJ_INT ? (double)v->v.i : v->v.f);
    if (u->t != v->t) return 0;
    return u->t <= WJ_TRUE || (u->v.s.b == v->v.s.b && !memcmp(d->text + u->v.s.a, e->text + v->v.s.a, (size_t)v->v.s.b));
}
static int xj_holds(const WJDoc *d, int64_t x, const WJDoc *e, int64_t y) {      /* everything of y is in x */
    const WJNode *u = &d->node[x], *v = &e->node[y]; uint64_t q = (uint64_t)y + 1;
    if (v->t == WJ_OBJ) { if (u->t != WJ_OBJ) return 0; for (uint32_t k = 0; k < xj_count(v); k++) { const XStep s = {(const char *)e->text + e->node[q].v.s.a, (uint32_t)e->node[q].v.s.b, 0, 0}; q = wj_next(e, q); const int64_t w = xj_step(d, x, &s); if (w < 0 || !xj_holds(d, w, e, (int64_t)q)) return 0; q = wj_next(e, q); } return 1; }
    if (v->t == WJ_ARR) { if (u->t != WJ_ARR) return 0; for (uint32_t k = 0; k < v->n; k++, q = wj_next(e, q)) { int hit = 0; uint64_t p = (uint64_t)x + 1; for (uint32_t z = 0; z < u->n && !hit; z++, p = wj_next(d, p)) hit = xj_holds(d, (int64_t)p, e, (int64_t)q); if (!hit) return 0; } return 1; }
    return u->t != WJ_OBJ && u->t != WJ_ARR && xj_same(d, x, e, y);
}
static int xf_jholds(XCtx *c, const XVal *a, uint32_t n, int turned, XVal *o) {      /* a @> b, b <@ a, json_contains(a, b): also one value in a list */
    WJDoc d, e; int64_t x, y; (void)n; const XVal v[2] = {a[turned], a[!turned]}; if (xj_two(c, v, &d, &x, &e, &y)) return -1;
    int r = xj_holds(&d, x, &e, y);
    if (!r && d.node[x].t == WJ_ARR && e.node[y].t != WJ_ARR && e.node[y].t != WJ_OBJ) { uint64_t p = (uint64_t)x + 1; for (uint32_t z = 0; z < d.node[x].n && !r; z++, p = wj_next(&d, p)) r = xj_holds(&d, (int64_t)p, &e, y); }
    *o = xv_bool(r); wj_free(&d); wj_free(&e); return 0;
}
static int xf_jkeys(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {    /* 0 json_keys: a list of the names, 1 json_valid, 2 json_has(doc, name) */
    WJDoc d; int64_t x; WJBuf b = {0}; XVal t;
    if (how == 1) { wj_init(&d); *o = xv_bool(xv_long(a) && wj_parse(&d, a->v.p, a->n) >= 0); wj_free(&d); return 0; }
    if (n > 1 && x_text(c, &a[1], &t)) return -1;
    if (xj_open(c, a, &d, &x)) return -1;
    if (how == 2) { const XStep s = {(const char *)t.v.p, (uint32_t)t.n, 0, 0}; *o = xv_bool(xj_step(&d, x, &s) >= 0); wj_free(&d); return 0; }
    if (d.node[x].t != WJ_OBJ) { wj_free(&d); *o = xv_null(); return 0; }
    vu_s(&b, "["); for (uint64_t q = (uint64_t)x + 1, k = 0; k < xj_count(&d.node[x]); k++) { if (k) vu_s(&b, ","); wj_dump(&d, q, 0, &b); q = wj_next(&d, wj_next(&d, q)); } vu_s(&b, "]"); wj_free(&d);
    return xv_buf(c, XV_JSON, &b, o);
}

/* ================================================================ vectors, more numbers */

static int xv_vec(XCtx *c, const XVal *a, double **v, uint32_t *n) {   /* [1, 2.5] as text or JSON; bytes: float32. free v */
    WJDoc d; int64_t x;
    if (a->t == XV_BYTES) { if (a->n % 4) return x_no(c, VU_E_DATA, "a vector was expected"); *n = (uint32_t)(a->n / 4); *v = (double *)edit_xmalloc((size_t)*n * 8 + 8); for (uint32_t k = 0; k < *n; k++) { float f; memcpy(&f, a->v.p + 4 * (size_t)k, 4); (*v)[k] = f; } return 0; }
    if (xj_open(c, a, &d, &x)) return -1;
    int ok = d.node[x].t == WJ_ARR; *n = ok ? d.node[x].n : 0; *v = (double *)edit_xmalloc((size_t)*n * 8 + 8);
    for (uint32_t k = 0; ok && k < *n; k++) { const WJNode *w = &d.node[x + 1 + k]; if (w->t == WJ_INT) (*v)[k] = (double)w->v.i; else if (w->t == WJ_FLOAT) (*v)[k] = w->v.f; else ok = 0; }
    wj_free(&d);
    if (!ok) { free(*v); return x_no(c, VU_E_DATA, "a vector, a list of numbers, was expected"); }
    return 0;
}
static int xf_vec(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* 0 l2, 1 l1, 2 cosine distance, 3 inner product, 4 norm, 5 number of places */
    double *x, *y = NULL, s = 0, p = 0, q = 0; uint32_t m, k = 0;
    if (xv_vec(c, a, &x, &m)) return -1;
    if (n > 1) { if (xv_vec(c, &a[1], &y, &k)) { free(x); return -1; } if (k != m) { free(x); free(y); return x_no(c, VU_E_DATA, "the vectors have %u and %u numbers", m, k); } }
    for (k = 0; k < m; k++) { const double u = x[k], v = y ? y[k] : 0; if (!how) s += (u - v) * (u - v); else if (how == 1) s += fabs(u - v); else s += u * v; p += u * u; q += v * v; }
    free(x); free(y);
    if (how == 5) { *o = xv_int(m); return 0; }
    if (how == 2 && (p == 0 || q == 0)) { *o = xv_null(); return 0; }
    *o = xv_float(!how ? sqrt(s) : how == 2 ? 1 - s / sqrt(p * q) : how == 4 ? sqrt(p) : s);
    return 0;
}
static int xf_real2(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XVal x = xv_int(0), y = x; double f = 0, r = 0;
    if ((n && xv_num(c, a, &x)) || (n > 1 && xv_num(c, &a[1], &y))) return -1;
    f = xv_f(&x);
    switch (how) {
    case 0: r = asin(f); break; case 1: r = acos(f); break; case 2: r = atan(f); break; case 3: r = sinh(f); break; case 4: r = cosh(f); break; case 5: r = tanh(f); break; case 6: r = asinh(f); break; case 7: r = acosh(f); break; case 8: r = atanh(f); break;
    case 9: r = cbrt(f); break; case 10: r = f * 180 / M_PI; break; case 11: r = f * M_PI / 180; break; case 12: r = M_PI; break; case 13: r = n > 1 ? log(xv_f(&y)) / log(f) : log10(f); break; case 14: r = 1 / tan(f); break;
    default: { uint64_t u; if (v9_random_bytes((uint8_t *)&u, 8)) return x_no(c, VU_E_OTHER, "no random bytes"); r = (double)(u >> 11) * 0x1p-53; }
    }
    if (isnan(r) && !isnan(f)) return x_no(c, VU_E_DATA, "the function has no result for this number");
    *o = xv_float(r); return 0;
}
static int xf_whole(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {    /* 0 gcd, 1 lcm, 2 factorial, 3 bit_count, 4 & 5 | 6 # 7 << 8 >> 9 ~ */
    int64_t x, y = 0; if (xs_int(c, a, &x) || (n > 1 && xs_int(c, &a[1], &y))) return -1;
    uint64_t u = x < 0 ? -(uint64_t)x : (uint64_t)x, v = y < 0 ? -(uint64_t)y : (uint64_t)y;
    switch (how) {
    case 0: case 1: { uint64_t p = u, q = v; while (q) { const uint64_t t = p % q; p = q; q = t; } if (how) { __int128 l = p ? (__int128)(u / p) * v : 0; if (l > INT64_MAX) return x_no(c, VU_E_DATA, "the result is out of range for a whole number"); *o = xv_int((int64_t)l); } else { if (p > INT64_MAX) return x_no(c, VU_E_DATA, "the result is out of range for a whole number"); *o = xv_int((int64_t)p); } return 0; }
    case 2: { if (x < 0 || x > 33) return x_no(c, VU_E_DATA, "factorial takes 0 to 33"); __int128 f = 1; for (int64_t k = 2; k <= x; k++) f *= k; *o = f > INT64_MAX ? xv_dec(f, 0) : xv_int((int64_t)f); return 0; }
    case 3: *o = xv_int(__builtin_popcountll((uint64_t)x)); return 0; case 4: *o = xv_int(x & y); return 0; case 5: *o = xv_int(x | y); return 0; case 6: *o = xv_int(x ^ y); return 0;
    case 7: *o = xv_int(y < 0 || y > 63 ? 0 : (int64_t)((uint64_t)x << y)); return 0; case 8: *o = xv_int(y < 0 || y > 63 ? (x < 0 ? -1 : 0) : x >> y); return 0; default: *o = xv_int(~x); return 0;
    }
}
static int xf_bucket(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {   /* width_bucket(x, low, high, count) */
    XVal t[3]; int64_t m; (void)n; (void)how; for (int k = 0; k < 3; k++) if (xv_num(c, &a[k], &t[k])) return -1;
    if (xs_int(c, &a[3], &m)) return -1;
    const double x = xv_f(&t[0]), l = xv_f(&t[1]), h = xv_f(&t[2]); if (m < 1 || !(l != h)) return x_no(c, VU_E_DATA, "width_bucket needs two different borders and at least one part");
    const double f = (x - l) / (h - l); *o = xv_int(f < 0 ? 0 : f >= 1 ? m + 1 : (int64_t)(f * (double)m) + 1); return 0;
}
static int xf_typeof(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) { static const char *const w[] = {"null", "boolean", "bigint", "double precision", "numeric", "timestamp", "text", "bytea", "json", "interval"}; (void)c; (void)n; (void)how; const char *t = a->t == XV_DATE && a->sc <= 3 ? "date" : w[a->t]; *o = xv_bytes(XV_TEXT, t, strlen(t)); return 0; }
static int xf_release(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) { (void)c; (void)a; (void)n; (void)how; *o = xv_bytes(XV_TEXT, "vcol " VCOL_RELEASE, sizeof "vcol " VCOL_RELEASE - 1); return 0; }
static int xf_iif(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) { XVal t = xv_bool(0); (void)n; (void)how; if (a->t != XV_NULL && x_cast(c, a, XV_BOOL, 0, &t)) return -1; *o = t.v.i ? a[1] : a[2]; return 0; }
static int xf_nulls(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) { int64_t m = 0; (void)c; for (uint32_t k = 0; k < n; k++) m += (a[k].t == XV_NULL) == how; *o = xv_int(m); return 0; }

static int xf_grouping(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* a[0]: which values of GROUP BY are missing; the others: which ones are asked for */
    int64_t m = 0; (void)how;
    if (!n || a[0].t != XV_INT) return x_no(c, VU_E_ARG, "GROUPING() needs GROUP BY");
    for (uint32_t k = 1; k < n; k++) m = m << 1 | (a[0].v.i >> a[k].v.i & 1);
    *o = xv_int(m); return 0;
}
static int xf_user(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) { (void)c; (void)a; (void)n; (void)how; *o = xv_null(); return 0; }
static int xf_dbname(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) { (void)c; (void)a; (void)n; (void)how; *o = xv_null(); return 0; }      /* put in when the names are resolved */
#define X_MORE_FNS \
    {"age", 1, 2, 0, 0, xf_age}, {"date_part", 2, 2, 0, 0, xf_part}, {"extract", 2, 2, 0, 0, xf_part}, {"date_trunc", 2, 2, 0, 0, xf_dtrunc}, {"to_char", 2, 2, 0, 0, xf_tochar}, {"to_date", 1, 2, 0, 3, xf_todate}, {"to_timestamp", 1, 2, 0, 8, xf_todate}, \
    {"make_date", 3, 3, 0, 3, xf_mkdate}, {"make_timestamp", 6, 6, 0, 8, xf_mkdate}, {"last_day", 1, 1, 0, 0, xf_lastday}, {"datediff", 2, 2, 0, 0, xf_datediff}, {"grouping", 1, 60, 1, 0, xf_grouping}, {"date_add", 2, 2, 0, XO_ADD, xf_dateadd}, {"date_sub", 2, 2, 0, XO_SUB, xf_dateadd}, {"among a list", 4, 4, 1, 0, xf_among}, {"similar to", 2, 2, 0, 0, xf_similar}, {"json_concat", 2, 2, 0, 0, xf_jcat}, {"current_database", 0, 0, 1, 0, xf_dbname}, {"current_user", 0, 0, 1, 0, xf_user}, {"session_user", 0, 0, 1, 0, xf_user}, {"clock_timestamp", 0, 0, 1, 0, xf_clock}, {"timezone", 2, 2, 0, 0, xf_zone}, \
    {"year", 1, 1, 0, XU_YEAR, xf_field}, {"month", 1, 1, 0, XU_MONTH, xf_field}, {"day", 1, 1, 0, XU_DAY, xf_field}, {"hour", 1, 1, 0, XU_HOUR, xf_field}, {"minute", 1, 1, 0, XU_MIN, xf_field}, {"second", 1, 1, 0, XU_SEC, xf_field}, {"quarter", 1, 1, 0, XU_QUARTER, xf_field}, {"week", 1, 1, 0, XU_WEEK, xf_field}, {"dayofweek", 1, 1, 0, XU_DOW, xf_field}, {"dayofyear", 1, 1, 0, XU_DOY, xf_field}, {"unix_timestamp", 1, 1, 0, XU_EPOCH, xf_field}, \
    {"lpad", 2, 3, 0, 0, xf_pad}, {"rpad", 2, 3, 0, 1, xf_pad}, {"split_part", 3, 3, 0, 0, xf_split}, {"initcap", 1, 1, 0, 0, xf_initcap}, {"translate", 3, 3, 0, 0, xf_translate}, {"ascii", 1, 1, 0, 0, xf_ascii}, {"unicode", 1, 1, 0, 0, xf_ascii}, {"chr", 1, 1, 0, 0, xf_chr}, \
    {"starts_with", 2, 2, 0, 0, xf_edge}, {"ends_with", 2, 2, 0, 1, xf_edge}, {"contains", 2, 2, 0, 2, xf_edge}, {"overlay", 3, 4, 0, 0, xf_overlay}, {"position", 2, 2, 0, 1, xf_pos}, {"bit_length", 1, 1, 0, 8, xf_len}, \
    {"quote_literal", 1, 1, 0, 0, xf_quote}, {"quote_ident", 1, 1, 0, 1, xf_quote}, {"quote_nullable", 1, 1, 1, 2, xf_quote}, {"format", 1, -1, 1, 0, xf_format}, {"md5", 1, 1, 0, 0, xf_hash}, {"sha256", 1, 1, 0, 1, xf_hash}, {"encode", 2, 2, 0, 0, xf_code}, {"decode", 2, 2, 0, 1, xf_code}, \
    {"to_hex", 1, 1, 0, 16, xf_base}, {"to_oct", 1, 1, 0, 8, xf_base}, {"to_bin", 1, 1, 0, 2, xf_base}, {"uuid", 0, 0, 1, 0, xf_uuid}, {"gen_random_uuid", 0, 0, 1, 0, xf_uuid}, {"uuidv4", 0, 0, 1, 0, xf_uuid}, {"uuidv7", 0, 0, 1, 1, xf_uuid}, \
    {"regexp_like", 2, 3, 0, 0, xf_match}, {"regexp_ilike", 2, 2, 0, 1, xf_match}, {"regexp_replace", 3, 4, 0, 0, xf_rsub}, {"xl_rsub", 5, 5, 0, 1, xf_rsub}, {"regexp_substr", 2, 3, 0, 0, xf_rfind}, {"regexp_match", 2, 3, 0, 1, xf_rfind}, {"regexp_count", 2, 3, 0, 2, xf_rfind}, {"regexp_instr", 2, 3, 0, 3, xf_rfind}, {"regexp_matches", 2, 3, 0, 4, xf_rfind}, {"regexp_split", 2, 3, 0, 5, xf_rfind}, {"xl_rall", 2, 3, 0, 6, xf_rfind}, \
    {"json_build_array", 0, -1, 1, 0, xf_jmake}, {"json_array", 0, -1, 1, 0, xf_jmake}, {"json_build_object", 0, -1, 1, 1, xf_jmake}, {"json_object", 0, -1, 1, 1, xf_jmake}, {"to_json", 1, 1, 1, 0, xf_tojson}, {"json_extract", 1, -1, 0, 0, xf_jget}, {"json_value", 1, 2, 0, 1, xf_jget}, {"json_exists", 1, 2, 0, 2, xf_jget}, {"json_typeof", 1, 2, 0, 3, xf_jget}, {"json_type", 1, 2, 0, 3, xf_jget}, {"json_length", 1, 2, 0, 4, xf_jget}, {"json_array_length", 1, 2, 0, 4, xf_jget}, \
    {"json_set", 3, -1, 1, 0, xf_jset}, {"json_insert", 3, -1, 1, 1, xf_jset}, {"json_replace", 3, -1, 1, 2, xf_jset}, {"json_remove", 2, -1, 1, 3, xf_jset}, {"json_append", 3, -1, 1, 4, xf_jset}, {"json_merge", 2, 2, 0, 0, xf_jmerge}, {"json_merge_patch", 2, 2, 0, 1, xf_jmerge}, {"json_patch", 2, 2, 0, 1, xf_jmerge}, {"json_contains", 2, 2, 0, 0, xf_jholds}, {"json_within", 2, 2, 0, 1, xf_jholds}, {"json_keys", 1, 1, 0, 0, xf_jkeys}, {"json_valid", 1, 1, 0, 1, xf_jkeys}, {"json_has", 2, 2, 0, 2, xf_jkeys}, \
    {"l2_distance", 2, 2, 0, 0, xf_vec}, {"l1_distance", 2, 2, 0, 1, xf_vec}, {"cosine_distance", 2, 2, 0, 2, xf_vec}, {"inner_product", 2, 2, 0, 3, xf_vec}, {"vector_norm", 1, 1, 0, 4, xf_vec}, {"vector_dims", 1, 1, 0, 5, xf_vec}, \
    {"asin", 1, 1, 0, 0, xf_real2}, {"acos", 1, 1, 0, 1, xf_real2}, {"atan", 1, 1, 0, 2, xf_real2}, {"sinh", 1, 1, 0, 3, xf_real2}, {"cosh", 1, 1, 0, 4, xf_real2}, {"tanh", 1, 1, 0, 5, xf_real2}, {"asinh", 1, 1, 0, 6, xf_real2}, {"acosh", 1, 1, 0, 7, xf_real2}, {"atanh", 1, 1, 0, 8, xf_real2}, \
    {"cbrt", 1, 1, 0, 9, xf_real2}, {"degrees", 1, 1, 0, 10, xf_real2}, {"radians", 1, 1, 0, 11, xf_real2}, {"pi", 0, 0, 1, 12, xf_real2}, {"log", 1, 2, 0, 13, xf_real2}, {"cot", 1, 1, 0, 14, xf_real2}, {"random", 0, 0, 1, 15, xf_real2}, \
    {"gcd", 2, 2, 0, 0, xf_whole}, {"lcm", 2, 2, 0, 1, xf_whole}, {"factorial", 1, 1, 0, 2, xf_whole}, {"bit_count", 1, 1, 0, 3, xf_whole}, {"bitand", 2, 2, 0, 4, xf_whole}, {"bitor", 2, 2, 0, 5, xf_whole}, {"bitxor", 2, 2, 0, 6, xf_whole}, {"shift_left", 2, 2, 0, 7, xf_whole}, {"shift_right", 2, 2, 0, 8, xf_whole}, {"bitnot", 1, 1, 0, 9, xf_whole}, {"div", 2, 2, 0, XO_IDIV, xf_mod}, {"width_bucket", 4, 4, 0, 0, xf_bucket}, \
    {"typeof", 1, 1, 1, 0, xf_typeof}, {"version", 0, 0, 1, 0, xf_release}, {"if", 3, 3, 1, 0, xf_iif}, {"iif", 3, 3, 1, 0, xf_iif}, {"num_nulls", 1, -1, 1, 1, xf_nulls}, {"num_nonnulls", 1, -1, 1, 0, xf_nulls},
#endif
