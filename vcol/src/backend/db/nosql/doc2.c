/* doc2.c: part of doc.c, which includes it: more stages, window functions, operators and tests of documents; explain, bulkWrite and views. */
#ifndef VCOL_DB_H
typedef int vdb_doc2_part_of_vcol_c;
#else

/* ================================================================ 1. operators */

enum { X_SIN, X_COS, X_TAN, X_ASIN, X_ACOS, X_ATAN, X_ATAN2, X_SINH, X_COSH, X_TANH, X_ASINH, X_ACOSH, X_ATANH, X_RAD, X_DEG, X_BAND, X_BOR, X_BXOR, X_BNOT, X_SDP, X_SDS, X_BINSZ, X_DOCSZ, X_TSS, X_TSI,      /* values that were worked out */
       X_FIND, X_FINDALL, X_UNSETF, X_FROMPARTS, X_TOPARTS, X_TRUNC, X_FIRSTN, X_LASTN, X_MAXN, X_MINN, X_MEDIAN, X_PCT };      /* these read their fields */
static const struct { const char *n; int op, lo, hi; } mx_op[] = {
    {"$sin", X_SIN, 1, 1}, {"$cos", X_COS, 1, 1}, {"$tan", X_TAN, 1, 1}, {"$asin", X_ASIN, 1, 1}, {"$acos", X_ACOS, 1, 1}, {"$atan", X_ATAN, 1, 1}, {"$atan2", X_ATAN2, 2, 2}, {"$sinh", X_SINH, 1, 1}, {"$cosh", X_COSH, 1, 1}, {"$tanh", X_TANH, 1, 1}, {"$asinh", X_ASINH, 1, 1}, {"$acosh", X_ACOSH, 1, 1}, {"$atanh", X_ATANH, 1, 1},
    {"$degreesToRadians", X_RAD, 1, 1}, {"$radiansToDegrees", X_DEG, 1, 1}, {"$bitAnd", X_BAND, 0, 1000}, {"$bitOr", X_BOR, 0, 1000}, {"$bitXor", X_BXOR, 0, 1000}, {"$bitNot", X_BNOT, 1, 1}, {"$stdDevPop", X_SDP, 0, 1000}, {"$stdDevSamp", X_SDS, 0, 1000}, {"$binarySize", X_BINSZ, 1, 1}, {"$bsonSize", X_DOCSZ, 1, 1}, {"$tsSecond", X_TSS, 1, 1}, {"$tsIncrement", X_TSI, 1, 1},
    {"$regexFind", X_FIND, -1, 0}, {"$regexFindAll", X_FINDALL, -1, 0}, {"$unsetField", X_UNSETF, -1, 0}, {"$dateFromParts", X_FROMPARTS, -1, 0}, {"$dateToParts", X_TOPARTS, -1, 0}, {"$dateTrunc", X_TRUNC, -1, 0}, {"$firstN", X_FIRSTN, -1, 0}, {"$lastN", X_LASTN, -1, 0}, {"$maxN", X_MAXN, -1, 0}, {"$minN", X_MINN, -1, 0}, {"$median", X_MEDIAN, -1, 0}, {"$percentile", X_PCT, -1, 0}};

static int mx_zone(MQ *q, const MV *v, int64_t *ms) {                 /* UTC, GMT, +02:00, -0330, +05. Names of places need tables that change every year: not known here */
    int64_t h = 0, m = 0; int s; *ms = 0;
    if (mv_nil(v)) return VU_OK;
    if (v->t != M_STR) return MQ_NO(VU_E_ARG, "a time zone has to be a string");
    const char *p = v->u.s; uint32_t n = v->n;
    if ((n == 3 && (!memcmp(p, "UTC", 3) || !memcmp(p, "GMT", 3))) || (n == 1 && *p == 'Z')) return VU_OK;
    s = *p == '-' ? -1 : 1;
    const int c = n == 6 && p[3] == ':';
    if ((*p != '+' && *p != '-') || !(n == 3 || n == 5 || c)) return MQ_NO(VU_E_UNSUPPORTED, "time zones are UTC or a distance such as +02:00, not '%.*s'", (int)(n < 40 ? n : 40), p);
    for (uint32_t k = 1; k < n; k++) if (!isdigit((uint8_t)p[k]) && !(c && k == 3)) return MQ_NO(VU_E_ARG, "'%.*s' is no time zone", (int)n, p);
    h = (p[1] - '0') * 10 + p[2] - '0'; if (n > 3) m = (p[n - 2] - '0') * 10 + p[n - 1] - '0';
    *ms = s * (h * 60 + m) * 60000;
    return VU_OK;
}
static int64_t mx_civil(int64_t y, int64_t mo, int64_t d, int64_t h, int64_t mi, int64_t s, int64_t ms) { mo--; y += floordiv(mo, 12); mo -= floordiv(mo, 12) * 12; return ((days_from_civil(y, (unsigned)mo + 1, 1) + d - 1) * 86400 + h * 3600 + mi * 60 + s) * 1000 + ms; }
/* the date n units further; ms as me_unit gives it: below 0 so many months */
static int64_t mx_later(int64_t t, int64_t ms, int64_t n) {
    if (ms > 0) return t + ms * n;
    int64_t y; unsigned m, d; const int64_t days = floordiv(t, 86400000), rest = t - days * 86400000; days_civil(days, &y, &m, &d);
    int64_t mo = y * 12 + m - 1 - ms * n; y = floordiv(mo, 12); mo -= y * 12; const int64_t len = days_from_civil(mo == 11 ? y + 1 : y, mo == 11 ? 1 : (unsigned)mo + 2, 1) - days_from_civil(y, (unsigned)mo + 1, 1);
    return (days_from_civil(y, (unsigned)mo + 1, 1) + (d > len ? len : d) - 1) * 86400000 + rest;
}
static int mx_pct(MQ *q, const MV *a, const MV *p, int one, MV *o) { /* of numbers: the value below which so much of them lies; one that is there. Others are passed over */
    uint32_t n; MV s = mv(M_ARR), r = mv(M_ARR);
    for (uint32_t k = 0; k < a->n; k++) if (mv_num(&a->u.v[k]) && !isnan(mv_d(&a->u.v[k]))) if (!mv_push(q, &s, mv_f(mv_d(&a->u.v[k])))) return MQ_BIG();
    n = s.n; me_sort(s.u.v, n, NULL, 1);
    for (uint32_t k = 0; k < (one ? 1 : p->n); k++) { const double w = one ? 0.5 : mv_num(&p->u.v[k]) ? mv_d(&p->u.v[k]) : -1; if (!(w >= 0 && w <= 1)) return MQ_NO(VU_E_ARG, "$percentile: p is a list of numbers from 0 to 1"); int64_t at = (int64_t)ceil(w * n) - 1; if (at < 0) at = 0; if (!mv_push(q, &r, n ? s.u.v[at] : mv(M_NULL))) return MQ_BIG(); }
    *o = one ? r.u.v[0] : r;
    return VU_OK;
}
static int mx_find(MQ *q, int all, const MV *e, MV *o) {
    MV a, c, x, *lit = mv_at(e, "regex"); MCaps at; const char *why = ""; int rc; uint32_t from = 0;
    if ((rc = me_field(q, e, "input", &a, 1)) || (rc = me_field(q, e, "options", &c, 0)) || (rc = me_field(q, e, "regex", &x, 1))) return rc;
    *o = mv(all ? M_ARR : M_NULL);
    if (mv_nil(&a) || mv_nil(&x)) return VU_OK;
    if ((rc = me_wants(q, e, &a, M_STR))) return rc;
    if (x.t != M_RE && x.t != M_STR) return MQ_NO(VU_E_ARG, "%.*s: regex has to be a pattern", (int)e->kn, e->k);
    const char *opt = c.t == M_STR ? c.u.s : x.t == M_RE ? x.o : NULL; MRe *r = lit->re, *mine = NULL;
    if (!r) {
        if (!(r = mr_make(x.u.s, x.n, opt, &why))) return MQ_NO(VU_E_ARG, "the pattern '%.*s': %s", (int)(x.n < 60 ? x.n : 60), x.u.s, why);
        if (lit->t == M_RE || (lit->t == M_STR && lit->n && *lit->u.s != '$' && (!mv_at(e, "options") || (mv_at(e, "options")->t == M_STR && *mv_at(e, "options")->u.s != '$')))) { mr_all = (MRe **)conv_xrealloc(mr_all, ((size_t)mr_n + 1) * sizeof *mr_all); mr_all[mr_n++] = lit->re = r; } else mine = r;      /* the same one for every document, or one of its own */
    }
    while (!rc && from <= a.n && mr_span(r, a.u.s, a.n, from, &at)) {
        MV m = mv(M_OBJ), g = mv(M_ARR);
        for (uint32_t k = 1; k <= r->ngroup && k < MR_GROUPS; k++) if (!mv_push(q, &g, at.at[2 * k] == UINT32_MAX || at.at[2 * k + 1] == UINT32_MAX ? mv(M_NULL) : mv_s(a.u.s + at.at[2 * k], at.at[2 * k + 1] - at.at[2 * k]))) rc = MQ_BIG();
        if (!rc && (!mv_setz(q, &m, "match", mv_s(a.u.s + at.at[0], at.at[1] - at.at[0])) || !mv_setz(q, &m, "idx", mv_i(me_cps(a.u.s, at.at[0]))) || !mv_setz(q, &m, "captures", g))) rc = MQ_BIG();
        if (!rc && !all) { *o = m; break; }
        if (!rc && !mv_push(q, o, m)) rc = MQ_BIG();
        from = at.at[1]; if (at.at[1] == at.at[0]) { from++; while (from < a.n && ((uint8_t)a.u.s[from] & 0xc0) == 0x80) from++; }
    }
    if (mine) mr_free(mine);
    return rc;
}
static int mx_part(MQ *q, const MV *e, const char *k, int64_t none, int64_t *o) { MV v; int rc = me_field(q, e, k, &v, 0); *o = none; if (rc || v.t == M_GONE) return rc; return mv_whole(&v, o) && llabs(*o) < 1000000000000ll ? VU_OK : MQ_NO(VU_E_ARG, "%.*s: '%s' has to be a whole number", (int)e->kn, e->k, k); }
static int mx_own(MQ *q, int op, const MV *e, MV *o) {
    MV a, b, c; int rc; int64_t off, n;
    switch (op) {
    case X_FIND: case X_FINDALL: return mx_find(q, op == X_FINDALL, e, o);
    case X_UNSETF: {
        const MV *f = mv_at(e, "field"); if (f && f->t == M_OBJ && f->n == 1 && mv_is(&f->u.v[0], "$literal")) f = &f->u.v[0];
        if (!f || f->t != M_STR) return MQ_NO(VU_E_ARG, "$unsetField needs the name of a field");
        if ((rc = me_field(q, e, "input", &a, 1))) return rc;
        if (mv_nil(&a)) { *o = mv(M_NULL); return VU_OK; }
        if ((rc = me_wants(q, e, &a, M_OBJ)) || (rc = mv_copy(q, &a, o))) return rc;
        MV *w = mv_get(o, f->u.s, f->n); if (w) mv_drop(o, w);
        return VU_OK;
    }
    case X_FROMPARTS: {
        int64_t y, mo, d, h, mi, s, ms; const int iso = mv_at(e, "isoWeekYear") != NULL;
        if ((rc = me_field(q, e, "timezone", &c, 0)) || (rc = mx_zone(q, &c, &off)) || (rc = mx_part(q, e, iso ? "isoWeekYear" : "year", 0, &y)) || (rc = mx_part(q, e, iso ? "isoWeek" : "month", 1, &mo)) || (rc = mx_part(q, e, iso ? "isoDayOfWeek" : "day", 1, &d)) || (rc = mx_part(q, e, "hour", 0, &h)) || (rc = mx_part(q, e, "minute", 0, &mi)) || (rc = mx_part(q, e, "second", 0, &s)) || (rc = mx_part(q, e, "millisecond", 0, &ms))) return rc;
        if (y < 1 || y > 9999) return MQ_NO(VU_E_ARG, "$dateFromParts needs a year from 1 to 9999");
        *o = mv(M_DATE);
        if (iso) { const int64_t j4 = days_from_civil(y, 1, 4), mon = j4 - ((j4 + 3) % 7 + 7) % 7; o->u.i = ((mon + (mo - 1) * 7 + d - 1) * 86400 + h * 3600 + mi * 60 + s) * 1000 + ms; } else o->u.i = mx_civil(y, mo, d, h, mi, s, ms);
        o->u.i -= off;
        return VU_OK;
    }
    case X_TOPARTS: {
        struct tm t; int ms, y, w; MV p[9]; static const char *const k1[] = {"year", "month", "day", "hour", "minute", "second", "millisecond"}, *const k2[] = {"isoWeekYear", "isoWeek", "isoDayOfWeek", "hour", "minute", "second", "millisecond"};
        if ((rc = me_field(q, e, "date", &a, 1)) || (rc = me_field(q, e, "timezone", &c, 0)) || (rc = mx_zone(q, &c, &off)) || (rc = me_field(q, e, "iso8601", &b, 0))) return rc;
        if (mv_nil(&a)) { *o = mv(M_NULL); return VU_OK; }
        if ((rc = me_conv(q, M_DATE, &a, &a))) return rc;
        a.u.i += off; if ((rc = me_date(q, &a, &t, &ms))) return rc;
        const int iso = !mv_nil(&b) && mv_true(&b); me_week(&t, &y, &w);
        p[0] = mv_i(iso ? y : t.tm_year); p[1] = mv_i(iso ? w : t.tm_mon); p[2] = mv_i(iso ? (t.tm_wday ? t.tm_wday : 7) : t.tm_mday); p[3] = mv_i(t.tm_hour); p[4] = mv_i(t.tm_min); p[5] = mv_i(t.tm_sec); p[6] = mv_i(ms);
        *o = mv(M_OBJ); for (int k = 0; k < 7; k++) if (!mv_setz(q, o, (iso ? k2 : k1)[k], p[k])) return MQ_BIG();
        return VU_OK;
    }
    case X_TRUNC: {
        int64_t unit, bin, first = 0; static const char *const wd[] = {"sunday", "monday", "tuesday", "wednesday", "thursday", "friday", "saturday"}; MV w;
        if ((rc = me_field(q, e, "date", &a, 1)) || (rc = me_field(q, e, "unit", &b, 1)) || (rc = mx_part(q, e, "binSize", 1, &bin)) || (rc = me_field(q, e, "timezone", &c, 0)) || (rc = mx_zone(q, &c, &off)) || (rc = me_field(q, e, "startOfWeek", &w, 0))) return rc;
        if (mv_nil(&a) || mv_nil(&b)) { *o = mv(M_NULL); return VU_OK; }
        if (!me_unit(&b, &unit) || bin < 1) return MQ_NO(VU_E_ARG, "$dateTrunc needs a unit, and a binSize above 0");
        if (w.t == M_STR) { while (first < 7 && strncasecmp(w.u.s, wd[first], w.n > 2 ? w.n : 3)) first++; if (first == 7) return MQ_NO(VU_E_ARG, "'%.*s' is no day of the week", (int)w.n, w.u.s); }
        if ((rc = me_conv(q, M_DATE, &a, &a))) return rc;
        int64_t t = a.u.i + off, base = 946684800000ll;               /* 2000-01-01, a Saturday */
        *o = mv(M_DATE);
        if (unit == 604800000) base += (first + 1) % 7 * 86400000;
        if (unit > 0) { const int64_t s = unit * bin; o->u.i = base + floordiv(t - base, s) * s - off; return VU_OK; }
        int64_t y; unsigned m, d; days_civil(floordiv(t, 86400000), &y, &m, &d); const int64_t s = -unit * bin, mo = floordiv((y - 2000) * 12 + m - 1, s) * s;
        o->u.i = mx_civil(2000, mo + 1, 1, 0, 0, 0, 0) - off;
        return VU_OK;
    }
    case X_MEDIAN: case X_PCT:
        if ((rc = me_field(q, e, "input", &a, 1)) || (rc = me_field(q, e, "p", &b, op == X_PCT))) return rc;
        if (op == X_PCT && (b.t != M_ARR || !b.n)) return MQ_NO(VU_E_ARG, "$percentile needs p: [0.5, ..]");
        if (a.t != M_ARR) { c = mv(M_ARR); if (!mv_push(q, &c, a)) return MQ_BIG(); a = c; }
        return mx_pct(q, &a, &b, op == X_MEDIAN, o);
    default:
        if ((rc = me_field(q, e, "input", &a, 1)) || (rc = me_field(q, e, "n", &b, 1))) return rc;
        if ((rc = me_wants(q, e, &a, M_ARR))) return rc;
        if (!mv_whole(&b, &n) || n < 1) return MQ_NO(VU_E_ARG, "%.*s: n has to be a whole number above 0", (int)e->kn, e->k);
        *o = mv(M_ARR);
        if (op == X_FIRSTN || op == X_LASTN) { const uint32_t m = n < a.n ? (uint32_t)n : a.n; o->u.v = a.u.v + (op == X_LASTN ? a.n - m : 0); o->n = m; return VU_OK; }
        for (uint32_t k = 0; k < a.n; k++) if (!mv_nil(&a.u.v[k]) && !mv_push(q, o, a.u.v[k])) return MQ_BIG();
        me_sort(o->u.v, o->n, NULL, op == X_MINN); if (o->n > n) o->n = (uint32_t)n;
        return VU_OK;
    }
}
static int mx_do(MQ *q, int op, const MV *e, const MV *a, uint32_t n, MV *o) {
    *o = mv(M_NULL);
    if (op == X_SDP || op == X_SDS) { const MV *v = a; uint32_t m = n; double c = 0, mean = 0, m2 = 0; if (n == 1 && a->t == M_ARR) { v = a->u.v; m = a->n; } for (uint32_t k = 0; k < m; k++) if (mv_num(&v[k])) { const double x = mv_d(&v[k]), d = x - mean; mean += d / ++c; m2 += d * (x - mean); } if (c > (op == X_SDS)) *o = mv_f(sqrt(m2 / (c - (op == X_SDS)))); return VU_OK; }
    if (op >= X_BAND && op <= X_BNOT) {
        int64_t r = op == X_BAND ? -1 : 0; int wide = 0;
        for (uint32_t k = 0; k < n; k++) { if (mv_nil(&a[k])) return VU_OK; if (a[k].t != M_INT && a[k].t != M_LONG) return MQ_NO(VU_E_DATA, "%.*s only supports int and long, not %s", (int)e->kn, e->k, mv_type(&a[k])); wide |= a[k].t == M_LONG; const int64_t x = a[k].u.i; r = op == X_BAND ? r & x : op == X_BOR ? r | x : op == X_BXOR ? r ^ x : ~x; }
        *o = mv_l(r); if (!wide) o->t = M_INT;
        return VU_OK;
    }
    if (mv_nil(&a[0]) || (n > 1 && mv_nil(&a[1]))) return VU_OK;
    if (op == X_BINSZ) { if (a->t == M_STR) { *o = mv_i(a->n); return VU_OK; } if (a->t != M_BIN) return MQ_NO(VU_E_DATA, "$binarySize needs a string or binary data"); uint32_t p = 0; while (p < 2 && a->n > p && a->u.s[a->n - 1 - p] == '=') p++; *o = mv_i(a->n / 4 * 3 - p); return VU_OK; }
    if (op == X_DOCSZ) { int rc = me_wants(q, e, a, M_OBJ); if (rc) return rc; WJBuf b = {0}; mv_put(&b, a); *o = mv_i((int64_t)b.n); free(b.p); return VU_OK; }      /* as it is kept here, as text */
    if (op == X_TSS || op == X_TSI) { if (a->t != M_TS) return MQ_NO(VU_E_DATA, "%.*s needs a timestamp", (int)e->kn, e->k); *o = mv_l(op == X_TSS ? (int64_t)((uint64_t)a->u.i >> 32) : (int64_t)(uint32_t)a->u.i); return VU_OK; }
    for (uint32_t k = 0; k < n; k++) if (!mv_num(&a[k])) return MQ_NO(VU_E_DATA, "%.*s only supports numeric types, not %s", (int)e->kn, e->k, mv_type(&a[k]));
    const double x = mv_d(&a[0]), y = n > 1 ? mv_d(&a[1]) : 0; double r = 0;
    if (((op == X_ASIN || op == X_ACOS || op == X_ATANH) && fabs(x) > 1) || (op == X_ACOSH && x < 1) || (op <= X_TAN && isinf(x))) return MQ_NO(VU_E_DATA, "%.*s is not defined for %g", (int)e->kn, e->k, x);
    switch (op) {
    case X_SIN: r = sin(x); break; case X_COS: r = cos(x); break; case X_TAN: r = tan(x); break; case X_ASIN: r = asin(x); break; case X_ACOS: r = acos(x); break; case X_ATAN: r = atan(x); break; case X_ATAN2: r = atan2(x, y); break;
    case X_SINH: r = sinh(x); break; case X_COSH: r = cosh(x); break; case X_TANH: r = tanh(x); break; case X_ASINH: r = asinh(x); break; case X_ACOSH: r = acosh(x); break; case X_ATANH: r = atanh(x); break;
    case X_RAD: r = x * (3.14159265358979323846 / 180); break; default: r = x * (180 / 3.14159265358979323846);
    }
    *o = mv_f(r);
    return VU_OK;
}
static int mx_eval(MQ *q, const MV *a, MV *o, int *hit) {             /* an operator that doc.c does not have */
    if (mv_is(a, "$meta")) { *hit = 1; return mx_meta(q, a, o); }
    for (size_t z = 0; z < sizeof mx_op / sizeof *mx_op; z++) if (mv_is(a, mx_op[z].n)) {
        *hit = 1; int rc = VU_OK;
        if (mx_op[z].lo < 0) return a->t == M_OBJ ? mx_own(q, mx_op[z].op, a, o) : MQ_NO(VU_E_ARG, "%s needs an object", mx_op[z].n);
        const uint32_t n = a->t == M_ARR ? a->n : 1; const MV *arg = a->t == M_ARR ? a->u.v : a; MV *v = mv_list(q, n);
        if ((int)n < mx_op[z].lo || (int)n > mx_op[z].hi) return MQ_NO(VU_E_ARG, "Expression %s takes %d arguments. %u were passed in.", mx_op[z].n, mx_op[z].hi, n);
        if (!v) return MQ_BIG();
        for (uint32_t y = 0; y < n && !rc; y++) rc = me_eval(q, &arg[y], &v[y]);
        return rc ? rc : mx_do(q, mx_op[z].op, a, v, n, o);
    }
    return VU_OK;
}
/* $dateFromString with a format */
static int mx_read(MQ *q, const MV *s, const MV *f, int64_t off, MV *o) {
    int64_t y = 1970, mo = 1, d = 1, h = 0, mi = 0, se = 0, ms = 0, yd = 0; uint32_t at = 0;
    for (uint32_t k = 0; k < f->n; k++) {
        const char c = f->u.s[k]; int most = 2; int64_t v = 0, *to = NULL; uint32_t was;
        if (c != '%' || k + 1 == f->n) { if (at >= s->n || s->u.s[at] != c) goto no; at++; continue; }
        switch (f->u.s[++k]) {
        case 'Y': most = 4; to = &y; break; case 'm': to = &mo; break; case 'd': to = &d; break; case 'H': to = &h; break; case 'M': to = &mi; break; case 'S': to = &se; break; case 'L': most = 3; to = &ms; break; case 'j': most = 3; to = &yd; break;
        case 'z': { uint32_t n = 0; while (at + n < s->n && (isdigit((uint8_t)s->u.s[at + n]) || strchr("+-:Z", s->u.s[at + n]))) n++; const MV z = mv_s(s->u.s + at, n); int rc = mx_zone(q, &z, &off); if (rc) return rc; at += n; continue; }
        case '%': if (at >= s->n || s->u.s[at++] != '%') goto no; continue;
        default: return MQ_NO(VU_E_ARG, "$dateFromString: the format '%%%c' is not known", f->u.s[k]);
        }
        for (was = at; at < s->n && (int)(at - was) < most && isdigit((uint8_t)s->u.s[at]); at++) v = v * 10 + s->u.s[at] - '0';
        if (at == was) goto no;
        if (f->u.s[k] == 'L') for (uint32_t z = at - was; z < 3; z++) v *= 10;
        *to = v;
    }
    if (at != s->n || mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || se > 60) goto no;
    if (yd) { mo = 1; d = yd; }
    *o = mv(M_DATE); o->u.i = mx_civil(y, mo, d, h, mi, se, ms) - off;
    return VU_OK;
no: return MQ_NO(VU_E_DATA, "'%.*s' does not have the format '%.*s'", (int)(s->n < 60 ? s->n : 60), s->u.s, (int)(f->n < 60 ? f->n : 60), f->u.s);
}

/* ================================================================ 2. tests: schemas, places, words */

static int mx_bad(MQ *q, const MV *a) { MQ_NO(VU_E_ARG, "$jsonSchema: '%.*s' is not said well, or not known", (int)a->kn, a->k); return -1; }
static int mx_schema(MQ *q, const MV *v, const MV *s) {               /* 1 it fits, 0, -1 */
    static const char *const said[] = {"title", "description", "$comment", "default", "examples", "$schema", "id", "exclusiveMinimum", "exclusiveMaximum", "additionalItems", "patternProperties"}; int64_t i; int r;
    if (s->t != M_OBJ) { MQ_NO(VU_E_ARG, "$jsonSchema needs an object"); return -1; }
    if (++q->deep > 200) { q->deep--; MQ_NO(VU_E_LIMIT, "the schema is nested too deep"); return -1; }
    int ok = 1;
    for (uint32_t k = 0; k < s->n && ok > 0; k++) {
        const MV *a = &s->u.v[k]; int is = 0;
        for (size_t z = 0; z < sizeof said / sizeof *said; z++) is |= mv_is(a, said[z]);
        if (mv_is(a, "bsonType") || mv_is(a, "type")) {
            const MV *l = a->t == M_ARR ? a->u.v : a; ok = 0;
            for (uint32_t z = 0; z < (a->t == M_ARR ? a->n : 1) && !ok; z++) { MV t = l[z]; int64_t w; if (t.t == M_STR && t.n == 7 && !memcmp(t.u.s, "boolean", 7)) t = mv_z("bool"); if (t.t == M_STR && t.n == 7 && !memcmp(t.u.s, "integer", 7)) { ok = mv_num(v) && mv_whole(v, &w); continue; } ok = mm_type(q, v, &t); }
        } else if (mv_is(a, "enum")) { if (a->t != M_ARR) ok = mx_bad(q, a); else ok = me_has(a, v); }
        else if (mv_is(a, "allOf") || mv_is(a, "anyOf") || mv_is(a, "oneOf")) { uint32_t n = 0; if (a->t != M_ARR || !a->n) { ok = mx_bad(q, a); break; } for (uint32_t z = 0; z < a->n; z++) { if ((r = mx_schema(q, v, &a->u.v[z])) < 0) { ok = -1; break; } n += (uint32_t)r; } if (ok > 0) ok = mv_is(a, "allOf") ? n == a->n : mv_is(a, "anyOf") ? n > 0 : n == 1; }
        else if (mv_is(a, "not")) { r = mx_schema(q, v, a); ok = r < 0 ? r : !r; }
        else if (mv_is(a, "required")) { if (a->t != M_ARR || !a->n) { ok = mx_bad(q, a); break; } for (uint32_t z = 0; z < a->n && ok && v->t == M_OBJ; z++) ok = a->u.v[z].t == M_STR && mv_get(v, a->u.v[z].u.s, a->u.v[z].n) != NULL; }
        else if (mv_is(a, "properties")) { if (a->t != M_OBJ) { ok = mx_bad(q, a); break; } static const MV none = {0}; for (uint32_t z = 0; z < a->n && ok > 0; z++) { const MV *w = v->t == M_OBJ ? mv_get(v, a->u.v[z].k, a->u.v[z].kn) : NULL; r = mx_schema(q, w ? w : &none, &a->u.v[z]); if (r < 0 || w) ok = r; } }      /* tried in any case: a schema that is wrong is told at once */
        else if (mv_is(a, "additionalProperties")) {
            const MV *pr = mv_at(s, "properties"), *pp = mv_at(s, "patternProperties"); const int no = a->t == M_BOOL && !a->u.i;
            for (uint32_t z = 0; z < v->n && ok > 0 && v->t == M_OBJ; z++) {
                const MV *f = &v->u.v[z]; int known = pr && pr->t == M_OBJ && mv_get(pr, f->k, f->kn);
                for (uint32_t y = 0; pp && pp->t == M_OBJ && y < pp->n && !known; y++) { MV re = mv_s(pp->u.v[y].k, pp->u.v[y].kn), nm = mv_s(f->k, f->kn); const char *why; MRe *m = mr_make(re.u.s, re.n, NULL, &why); if (!m) { ok = mx_bad(q, pp); break; } known = mr_find(m, nm.u.s, nm.n); mr_free(m); }
                if (!known && ok > 0) ok = no ? 0 : a->t == M_OBJ ? mx_schema(q, f, a) : 1;
            }
        } else if (mv_is(a, "items")) { if (a->t != M_OBJ && a->t != M_ARR) { ok = mx_bad(q, a); break; } const MV *more = mv_at(s, "additionalItems"); for (uint32_t z = 0; z < v->n && ok > 0 && v->t == M_ARR; z++) ok = a->t == M_OBJ ? mx_schema(q, &v->u.v[z], a) : z < a->n ? mx_schema(q, &v->u.v[z], &a->u.v[z]) : !more ? 1 : more->t == M_OBJ ? mx_schema(q, &v->u.v[z], more) : mv_true(more); }
        else if (mv_is(a, "uniqueItems")) { for (uint32_t z = 0; z < v->n && ok && v->t == M_ARR && mv_true(a); z++) for (uint32_t y = 0; y < z && ok; y++) ok = mv_cmp(&v->u.v[z], &v->u.v[y]) != 0; }
        else if (mv_is(a, "minimum") || mv_is(a, "maximum")) { if (!mv_num(a)) { ok = mx_bad(q, a); break; } const MV *ex = mv_at(s, mv_is(a, "minimum") ? "exclusiveMinimum" : "exclusiveMaximum"); if (mv_num(v)) { int c = mv_cmp(v, a); if (mv_is(a, "maximum")) c = -c; ok = ex && mv_true(ex) ? c > 0 : c >= 0; } }
        else if (mv_is(a, "multipleOf")) { if (!mv_num(a) || mv_d(a) <= 0) { ok = mx_bad(q, a); break; } if (mv_num(v)) { const double x = mv_d(v) / mv_d(a); ok = fabs(x - nearbyint(x)) < 1e-9; } }
        else if (mv_is(a, "pattern")) { if (a->t != M_STR) { ok = mx_bad(q, a); break; } MV e = mv_s("", 0); r = mr_match(q, a, NULL, v->t == M_STR ? v : &e); ok = r < 0 || v->t == M_STR ? r : 1; }
        else if (mv_is(a, "minLength") || mv_is(a, "maxLength") || mv_is(a, "minItems") || mv_is(a, "maxItems") || mv_is(a, "minProperties") || mv_is(a, "maxProperties")) {
            if (!mv_whole(a, &i) || i < 0) { ok = mx_bad(q, a); break; }
            const int t = a->k[3] == 'L' ? M_STR : a->k[3] == 'I' ? M_ARR : M_OBJ; if (v->t == t) { const int64_t n = t == M_STR ? me_cps(v->u.s, v->n) : v->n; ok = a->k[1] == 'i' ? n >= i : n <= i; }
        } else if (mv_is(a, "dependencies")) { if (a->t != M_OBJ) { ok = mx_bad(q, a); break; } for (uint32_t z = 0; z < a->n && ok > 0 && v->t == M_OBJ; z++) { const MV *w = &a->u.v[z]; if (!mv_get(v, w->k, w->kn)) continue; if (w->t == M_ARR) for (uint32_t y = 0; y < w->n && ok; y++) ok = w->u.v[y].t == M_STR && mv_get(v, w->u.v[y].u.s, w->u.v[y].n); else ok = mx_schema(q, v, w); } }
        else if (!is) ok = mx_bad(q, a);
    }
    q->deep--;
    return ok;
}

static int mx_point(const MV *v, double *x, double *y) {              /* {type: "Point", coordinates: [x, y]}, [x, y], {lng: x, lat: y} */
    const MV *c = v->t == M_OBJ ? mv_at(v, "coordinates") : NULL;
    if (c) { const MV *t = mv_at(v, "type"); if (!t || t->t != M_STR || strcmp(t->u.s, "Point")) return 0; v = c; }
    if ((v->t != M_ARR && v->t != M_OBJ) || v->n < 2 || !mv_num(&v->u.v[0]) || !mv_num(&v->u.v[1])) return 0;
    *x = mv_d(&v->u.v[0]); *y = mv_d(&v->u.v[1]);
    return 1;
}
static double mx_far(double x, double y, double a, double b) {        /* radians on a sphere */
    const double f = 3.14159265358979323846 / 180, p = sin((b - y) * f / 2), l = sin((a - x) * f / 2); const double h = p * p + cos(y * f) * cos(b * f) * l * l;
    return 2 * asin(sqrt(h > 1 ? 1 : h));
}
static int mx_ring(MQ *q, const MV *r, double x, double y) {          /* its edges are straight lines between degrees; a point on an edge is inside */
    int in = 0;
    if (r->t != M_ARR || r->n < 3) { MQ_NO(VU_E_ARG, "a polygon needs at least three points"); return -1; }
    for (uint32_t k = 0, j = r->n - 1; k < r->n; j = k++) {
        double a, b, c, d; if (!mx_point(&r->u.v[k], &a, &b) || !mx_point(&r->u.v[j], &c, &d)) { MQ_NO(VU_E_ARG, "a polygon is made of points [x, y]"); return -1; }
        if ((x - a) * (d - b) == (y - b) * (c - a) && x >= fmin(a, c) && x <= fmax(a, c) && y >= fmin(b, d) && y <= fmax(b, d)) return 1;
        if ((b > y) != (d > y) && x < (c - a) * (y - b) / (d - b) + a) in = !in;
    }
    return in;
}
static int mx_poly(MQ *q, const MV *p, double x, double y) { if (p->t != M_ARR || !p->n) { MQ_NO(VU_E_ARG, "a polygon needs its rings"); return -1; } for (uint32_t k = 0; k < p->n; k++) { const int r = mx_ring(q, &p->u.v[k], x, y); if (r < 0) return r; if (r != !k) return 0; } return 1; }
typedef struct { MQ *q; const MV *a; int hit; } MNear;
static void mx_place(void *own, const MV *v) {
    MNear *n = (MNear *)own; MQ *q = n->q; const MV *g = &n->a->u.v[0]; double x, y, a, b; int r = 0;
    if (n->hit) return;
    const int is = mx_point(v, &x, &y); if (!is) { x = y = 0; }      /* the place that is asked for is tested in any case */
    if (mv_is(g, "$geometry")) {
        const MV *t = g->t == M_OBJ ? mv_at(g, "type") : NULL, *c = g->t == M_OBJ ? mv_at(g, "coordinates") : NULL;
        if (t && c && t->t == M_STR && !strcmp(t->u.s, "Polygon")) r = mx_poly(q, c, x, y);
        else if (t && c && c->t == M_ARR && t->t == M_STR && !strcmp(t->u.s, "MultiPolygon")) for (uint32_t k = 0; k < c->n && !r; k++) r = mx_poly(q, &c->u.v[k], x, y);
        else { MQ_NO(VU_E_UNSUPPORTED, "$geometry: Polygon and MultiPolygon are known"); r = -1; }
    } else if (mv_is(g, "$box")) { if (g->t != M_ARR || g->n != 2 || !mx_point(&g->u.v[0], &a, &b)) r = -2; else { double c, d; r = mx_point(&g->u.v[1], &c, &d) ? x >= fmin(a, c) && x <= fmax(a, c) && y >= fmin(b, d) && y <= fmax(b, d) : -2; } }
    else if (mv_is(g, "$center") || mv_is(g, "$centerSphere")) { if (g->t != M_ARR || g->n != 2 || !mx_point(&g->u.v[0], &a, &b) || !mv_num(&g->u.v[1])) r = -2; else r = (mv_is(g, "$center") ? hypot(x - a, y - b) : mx_far(x, y, a, b)) <= mv_d(&g->u.v[1]); }
    else if (mv_is(g, "$polygon")) r = mx_ring(q, g, x, y);
    else r = -2;
    if (r == -2) { MQ_NO(VU_E_ARG, "$geoWithin needs $geometry, $box, $polygon, $center or $centerSphere"); r = -1; }
    n->hit = r < 0 ? r : is && r;
}
static int mx_test(MQ *q, const MV *v, const char *path, const MV *a) {      /* an operator that mm_ops does not know. -2: nor is it here */
    if (mv_is(a, "$geoWithin") || mv_is(a, "$geoIntersects")) { if (a->t != M_OBJ || a->n != 1) { MQ_NO(VU_E_ARG, "%.*s needs one shape", (int)a->kn, a->k); return -1; } MNear n = {q, a, 0}; mg_values(v, path, mx_place, &n); return n.hit; }      /* what stands in a document is a point: to be in it and to touch it are the same */
    if (mv_is(a, "$near") || mv_is(a, "$nearSphere")) { MQ_NO(VU_E_UNSUPPORTED, "%.*s: use the stage $geoNear, which also gives the distance", (int)a->kn, a->k); return -1; }
    return -2;
}
typedef struct { const char *w; uint32_t n; int hit, exact; } MWord;
static int mx_low(int c) { return c < 128 ? tolower(c) : c; }
static void mx_words(const MV *v, MWord *w, uint32_t n) {             /* in all texts of a document */
    if (v->t == M_OBJ || v->t == M_ARR) { for (uint32_t k = 0; k < v->n; k++) mx_words(&v->u.v[k], w, n); return; }
    if (v->t != M_STR) return;
#define MW_IN(c) (isalnum((uint8_t)(c)) || (uint8_t)(c) >= 128 || (c) == '_')
    for (uint32_t z = 0; z < n; z++) for (uint32_t k = 0; !w[z].hit && k + w[z].n <= v->n; k++) {
        uint32_t y = 0; if (k && MW_IN(v->u.s[k - 1]) && MW_IN(*w[z].w)) continue;
        while (y < w[z].n && (w[z].exact ? v->u.s[k + y] == w[z].w[y] : mx_low((uint8_t)v->u.s[k + y]) == mx_low((uint8_t)w[z].w[y]))) y++;
        if (y == w[z].n && (k + y == v->n || !MW_IN(v->u.s[k + y]) || !MW_IN(w[z].w[y - 1]))) w[z].hit = 1;
    }
}
static int mx_text(MQ *q, const MV *v, const MV *a) {                 /* {$search: 'one "two words" -without'}: any of the words, all of the phrases, none with a - */
    const MV *s = a->t == M_OBJ ? mv_at(a, "$search") : NULL, *cs = a->t == M_OBJ ? mv_at(a, "$caseSensitive") : NULL; MWord w[64]; int kind[64], any = 0, words = 0; uint32_t n = 0;
    if (!s || s->t != M_STR) { MQ_NO(VU_E_ARG, "$text needs $search"); return -1; }
    for (uint32_t k = 0; k < s->n;) {
        int no = 0, ph = 0; while (k < s->n && !MW_IN(s->u.s[k]) && s->u.s[k] != '"' && s->u.s[k] != '-') k++;
        if (k < s->n && s->u.s[k] == '-') { no = !k || s->u.s[k - 1] == ' '; k++; }
        if (k < s->n && s->u.s[k] == '"') { ph = 1; k++; }
        const uint32_t at = k; while (k < s->n && (ph ? s->u.s[k] != '"' : MW_IN(s->u.s[k]))) k++;
        if (k > at) { if (n == 64) { MQ_NO(VU_E_LIMIT, "$text: at most 64 words"); return -1; } w[n] = (MWord){s->u.s + at, k - at, 0, cs && mv_true(cs)}; kind[n++] = no ? 2 : ph; }
        if (ph) k++;
    }
    mx_words(v, w, n);
    for (uint32_t k = 0; k < n; k++) { if ((kind[k] == 1 && !w[k].hit) || (kind[k] == 2 && w[k].hit)) return 0; if (!kind[k]) { words = 1; any |= w[k].hit; } else if (kind[k] == 1) any = 1; }
    return words || n ? any : 0;
}
static int mx_top(MQ *q, const MV *v, const MV *a) {                  /* a test of the whole document that mm_doc does not know. -2: nor is it here */
    if (mv_is(a, "$jsonSchema")) return mx_schema(q, v, a);
    if (mv_is(a, "$text")) return mx_text(q, v, a);
    if (mv_is(a, "$sampleRate")) { uint64_t z = 0; if (!mv_num(a) || mv_d(a) < 0 || mv_d(a) > 1) { MQ_NO(VU_E_ARG, "$sampleRate goes from 0 to 1"); return -1; } v9_random_bytes(&z, 8); return (double)(z >> 11) / 9007199254740992.0 < mv_d(a); }
    return -2;
}

/* ================================================================ 3. accumulators and window functions */

enum { G_MORE = 100, G_MAXN, G_MINN, G_TOP, G_TOPN, G_BOTTOM, G_BOTTOMN, G_MEDIAN, G_PCT, G_COVP, G_COVS };      /* they keep the values, and look at them in the end */
static int mx_agg(MQ *q, MAgg *g) {                                   /* g->arg is {$name: ..}. 0: not known here */
    static const struct { const char *n; int k; } w[] = {{"$maxN", G_MAXN}, {"$minN", G_MINN}, {"$top", G_TOP}, {"$topN", G_TOPN}, {"$bottom", G_BOTTOM}, {"$bottomN", G_BOTTOMN}, {"$median", G_MEDIAN}, {"$percentile", G_PCT}, {"$covariancePop", G_COVP}, {"$covarianceSamp", G_COVS}};
    const MV *a = g->arg;
    for (size_t z = 0; z < sizeof w / sizeof *w; z++) if (mv_is(a, w[z].n)) {
        g->k = w[z].k; g->spec = a;
        if (g->k >= G_COVP) return a->t == M_ARR && a->n == 2 ? 1 : (MQ_NO(VU_E_ARG, "%s needs two values", w[z].n), -1);
        const int sorted = g->k >= G_TOP && g->k <= G_BOTTOMN; const MV *by = a->t == M_OBJ ? mv_at(a, "sortBy") : NULL;
        if (a->t != M_OBJ || !(g->arg = mv_at(a, sorted ? "output" : "input")) || (sorted && (!by || by->t != M_OBJ || !by->n))) { MQ_NO(VU_E_ARG, sorted ? "%s needs output and sortBy" : "%s needs input", w[z].n); return -1; }
        if ((g->k <= G_MINN || g->k == G_TOPN || g->k == G_BOTTOMN) && !(g->cnt = mv_at(a, "n"))) { MQ_NO(VU_E_ARG, "%s needs n", w[z].n); return -1; }
        if (g->k == G_PCT && (!mv_at(a, "p") || mv_at(a, "p")->t != M_ARR || !mv_at(a, "p")->n)) { MQ_NO(VU_E_ARG, "$percentile needs p: [0.5, ..]"); return -1; }
        return 1;
    }
    return 0;
}
static int mx_acc(MQ *q, const MAgg *g, MAcc *a, const MV *doc, const MV *v) {
    if (!a->n++) a->v = mv(M_ARR);
    if (g->k >= G_TOP && g->k <= G_BOTTOMN) { MV e = mv(M_OBJ); if (!mv_setz(q, &e, "s", *doc) || !mv_setz(q, &e, "o", v->t == M_GONE ? mv(M_NULL) : *v) || !mv_push(q, &a->v, e)) return MQ_BIG(); return VU_OK; }
    if (mv_nil(v)) return VU_OK;
    return mv_push(q, &a->v, *v) ? VU_OK : MQ_BIG();
}
static int mx_acc_end(MQ *q, const MAgg *g, const MAcc *a, MV *o) {
    MV l = a->n ? a->v : mv(M_ARR), s;
    if (g->k == G_MEDIAN || g->k == G_PCT) return mx_pct(q, &l, mv_at(g->spec, "p"), g->k == G_MEDIAN, o);
    if (g->k >= G_COVP) {
        double n = 0, mx = 0, my = 0, c = 0; *o = mv(M_NULL);
        for (uint32_t k = 0; k < l.n; k++) { const MV *p = &l.u.v[k]; if (p->t != M_ARR || p->n != 2 || !mv_num(&p->u.v[0]) || !mv_num(&p->u.v[1])) continue; const double x = mv_d(&p->u.v[0]), y = mv_d(&p->u.v[1]), d = x - mx; mx += d / ++n; my += (y - my) / n; c += d * (y - my); }
        if (n > (g->k == G_COVS)) *o = mv_f(c / (n - (g->k == G_COVS)));
        return VU_OK;
    }
    s = mv(M_ARR); if (l.n && !(s.u.v = mv_list(q, l.n))) return MQ_BIG();
    if (l.n) memcpy(s.u.v, l.u.v, l.n * sizeof(MV));
    s.n = l.n; *o = mv(M_ARR);
    if (g->k <= G_MINN) { me_sort(s.u.v, s.n, NULL, g->k == G_MINN); if (s.n > a->most) s.n = (uint32_t)a->most; *o = s; return VU_OK; }
    const MV *by = mv_at(g->spec, "sortBy"); MV *w = mv_list(q, by->n); if (!w) return MQ_BIG();
    for (uint32_t k = 0; k < by->n; k++) { char *z = (char *)xm_get(q->m, by->u.v[k].kn + 3ull); if (!z) return MQ_BIG(); memcpy(z, "s.", 2); memcpy(z + 2, by->u.v[k].k, by->u.v[k].kn); z[by->u.v[k].kn + 2] = 0; w[k] = by->u.v[k]; w[k].k = z; w[k].kn = by->u.v[k].kn + 2; if (!mv_num(&w[k])) return MQ_NO(VU_E_ARG, "sortBy needs 1 or -1"); }
    me_sort(s.u.v, s.n, w, by->n);
    const int one = g->k == G_TOP || g->k == G_BOTTOM; const uint32_t n = one ? 1 : a->most < s.n ? (uint32_t)a->most : s.n, from = g->k >= G_BOTTOM && s.n > n ? s.n - n : 0;
    if (one) { *o = s.n ? *mv_at(&s.u.v[from], "o") : mv(M_NULL); return VU_OK; }
    for (uint32_t k = 0; k < n; k++) if (!mv_push(q, o, *mv_at(&s.u.v[from + k], "o"))) return MQ_BIG();
    return VU_OK;
}

static int mx_window(const MV *fn) { return mv_is(fn, "$expMovingAvg") ? 5 : mv_is(fn, "$derivative") ? 6 : mv_is(fn, "$integral") ? 7 : mv_is(fn, "$locf") ? 8 : mv_is(fn, "$linearFill") ? 9 : 0; }
static int mx_at(MQ *q, const MV *doc, const MV *sort, double *o) {   /* where a document stands on the line it is sorted by */
    MV v; int rc = me_path(q, doc, sort->u.v[0].k, &v); if (rc) return rc;
    if (v.t == M_DATE) *o = (double)v.u.i; else if (mv_num(&v)) *o = mv_d(&v); else return MQ_NO(VU_E_DATA, "$setWindowFields: '%s' has to be a number or a date in every document", sort->u.v[0].k);
    return VU_OK;
}
static int mx_slide(MQ *q, int kind, const MV *fn, const MV *sort, const MV *v, uint64_t n, uint64_t k, int64_t from, int64_t to, MWin *w, MV *x) {
    MV a; int rc; const MV *in = kind >= 8 ? fn : fn->t == M_OBJ ? mv_at(fn, "input") : NULL, *u = fn->t == M_OBJ ? mv_at(fn, "unit") : NULL; int64_t unit = 1;
    *x = mv(M_NULL);
    if (!in) return MQ_NO(VU_E_ARG, "%.*s needs input", (int)fn->kn, fn->k);
    if (kind == 5) {
        const MV *nn = mv_at(fn, "N"), *al = mv_at(fn, "alpha"); const double f = nn && mv_num(nn) ? 2 / (mv_d(nn) + 1) : al && mv_num(al) ? mv_d(al) : -1;
        if (!(f > 0 && f <= 1) || !nn == !al) return MQ_NO(VU_E_ARG, "$expMovingAvg needs N, or alpha between 0 and 1");
        if ((rc = me_root(q, &v[k], in, &a))) return rc;
        if (mv_num(&a)) { w->ema = w->any ? mv_d(&a) * f + w->ema * (1 - f) : mv_d(&a); w->any = 1; }
        if (w->any) *x = mv_f(w->ema);
        return VU_OK;
    }
    if (kind == 8) { if ((rc = me_root(q, &v[k], in, &a))) return rc; if (!mv_nil(&a)) { w->last = a; w->any = 1; } if (w->any) *x = w->last; return VU_OK; }
    if (!sort || sort->n != 1) return MQ_NO(VU_E_ARG, "%.*s needs sortBy with one field", (int)fn->kn, fn->k);
    if (kind == 9) {                                                  /* last: the one before; next: where the one after was found */
        if ((rc = me_root(q, &v[k], in, &a))) return rc;
        if (!mv_nil(&a)) { if (!mv_num(&a)) return MQ_NO(VU_E_DATA, "$linearFill needs numbers"); *x = w->last = a; w->any = 1; w->ema = (double)k; return VU_OK; }
        if (!w->any) return VU_OK;
        if (w->next <= k) { for (w->next = k + 1; w->next < n; w->next++) { if ((rc = me_root(q, &v[w->next], in, &a))) return rc; if (!mv_nil(&a)) break; } }
        if (w->next >= n) return VU_OK;
        double p, r, s; if ((rc = me_root(q, &v[w->next], in, &a)) || (rc = mx_at(q, &v[(uint64_t)w->ema], sort, &p)) || (rc = mx_at(q, &v[w->next], sort, &r)) || (rc = mx_at(q, &v[k], sort, &s))) return rc;
        *x = mv_f(mv_d(&w->last) + (r > p ? (mv_d(&a) - mv_d(&w->last)) * (s - p) / (r - p) : 0));
        return VU_OK;
    }
    if (u && (!me_unit(u, &unit) || unit < 0)) return MQ_NO(VU_E_ARG, "%.*s: the unit is week, day, hour, minute, second or millisecond", (int)fn->kn, fn->k);
    if (to < from || (kind == 6 && to == from)) return VU_OK;
    double sum = 0, p = 0, y = 0;
    for (int64_t z = from; z <= to; z++) {
        if (kind == 6 && z != from && z != to) continue;
        double at; if ((rc = me_root(q, &v[z], in, &a)) || (rc = mx_at(q, &v[z], sort, &at))) return rc;
        if (!mv_num(&a)) return kind == 6 ? VU_OK : MQ_NO(VU_E_DATA, "$integral needs numbers");
        if (z != from) { if (kind == 6) { if (at == p) return MQ_NO(VU_E_DATA, "$derivative: two documents stand at the same place"); sum = (mv_d(&a) - y) / ((at - p) / (double)unit); } else sum += (mv_d(&a) + y) / 2 * (at - p) / (double)unit; }
        p = at; y = mv_d(&a);
    }
    *x = mv_f(sum);
    return VU_OK;
}
/* window: {range: [lo, hi], unit}: the documents whose place on the line lies so far before and behind. Both ends only go forward */
static int mx_range(MQ *q, const MV *win, const MV *sort, const MV *v, uint64_t n, uint64_t k, int64_t *from, int64_t *to) {
    const MV *r = mv_at(win, "range"), *u = mv_at(win, "unit"); int64_t unit = 0; double at, x; int rc;
    if (r->t != M_ARR || r->n != 2 || !sort || sort->n != 1 || mv_d(&sort->u.v[0]) < 0) return MQ_NO(VU_E_ARG, "a window by range needs [from, to] and sortBy with one field that goes up");
    if (u && !me_unit(u, &unit)) return MQ_NO(VU_E_ARG, "this unit is not known");
    if ((rc = mx_at(q, &v[k], sort, &at))) return rc;
    for (int e = 0; e < 2; e++) {
        const MV *b = &r->u.v[e]; double lim; int64_t *o = e ? to : from;
        if (b->t == M_STR && !strcmp(b->u.s, "unbounded")) { *o = e ? (int64_t)n - 1 : 0; continue; }
        if (b->t == M_STR && !strcmp(b->u.s, "current")) lim = at;
        else if (!mv_num(b)) return MQ_NO(VU_E_ARG, "a window goes from and to a number, 'current' or 'unbounded'");
        else if (unit) { int64_t i; if (!mv_whole(b, &i)) return MQ_NO(VU_E_ARG, "with a unit a window has whole ends"); lim = (double)mx_later((int64_t)at, unit, i); } else lim = at + mv_d(b);
        if (!e) for (;; ++*o) { if (*o >= (int64_t)n) break; if ((rc = mx_at(q, &v[*o], sort, &x))) return rc; if (x >= lim) break; }
        else for (;; ++*o) { if (*o + 1 >= (int64_t)n) break; if ((rc = mx_at(q, &v[*o + 1], sort, &x))) return rc; if (x > lim) break; }
    }
    return VU_OK;
}

/* ================================================================ 4. stages */

static MV mx_one(MQ *q, const char *k, MV v, int *bad) { MV o = mv(M_OBJ); *bad |= !mv_setz(q, &o, k, v); return o; }
static int mx_redact(MQ *q, const MV *v, const MV *e, MV *o) {
    MVar root = {"ROOT", 4, *v, q->vars}; MV r; int rc; q->vars = &root; rc = me_eval(q, e, &r); q->vars = root.up;
    if (rc) return rc;
    if (r.t != M_STR || r.n != 2 || *r.u.s != 1) return MQ_NO(VU_E_DATA, "$redact must resolve to $$DESCEND, $$PRUNE or $$KEEP");
    if (r.u.s[1] == 'p') { *o = mv(M_GONE); return VU_OK; }
    if (r.u.s[1] == 'k') { *o = *v; return VU_OK; }
    *o = mv(M_OBJ);
    for (uint32_t k = 0; k < v->n; k++) {
        const MV *f = &v->u.v[k]; MV w = *f;
        if (f->t == M_OBJ) { if ((rc = mx_redact(q, f, e, &w))) return rc; }
        else if (f->t == M_ARR) { w = mv(M_ARR); for (uint32_t z = 0; z < f->n; z++) { MV y = f->u.v[z]; if (y.t == M_OBJ && (rc = mx_redact(q, &f->u.v[z], e, &y))) return rc; if (y.t != M_GONE && !mv_push(q, &w, y)) return MQ_BIG(); } }
        if (w.t != M_GONE && !mv_set(q, o, f->k, f->kn, w)) return MQ_BIG();
    }
    return VU_OK;
}
static int mx_buckets(MQ *q, const MV *st, MDocs *d) {                /* $bucketAuto: about as many documents in each; equal values stay together */
    const MV *by = mv_at(st, "groupBy"), *nb = mv_at(st, "buckets"), *out = mv_at(st, "output"); int64_t want; int rc = VU_OK, bad = 0; uint32_t na = 1; MAgg one, *g = &one; MDocs r = {0};
    if (!by || !nb || !mv_whole(nb, &want) || want < 1) return MQ_NO(VU_E_ARG, "$bucketAuto needs groupBy and buckets above 0");
    if (mv_at(st, "granularity")) return MQ_NO(VU_E_UNSUPPORTED, "$bucketAuto: granularity is not supported");
    memset(&one, 0, sizeof one); one.name = "count"; one.nn = 5; one.k = G_COUNT;
    if (out) { if (!(g = (MAgg *)xm_get(q->m, (out->n + 1ull) * sizeof *g))) return MQ_BIG(); for (na = 0; na < out->n; na++) if ((rc = ma_read(q, &out->u.v[na], &g[na]))) return rc; }
    MV *w = mv_list(q, d->n), key = mv_i(1); if (!w) return MQ_BIG(); key.k = "v"; key.kn = 1;
    for (uint64_t k = 0; k < d->n; k++) { MV v; if ((rc = me_root(q, &d->v[k], by, &v))) return rc; if (v.t == M_GONE) v.t = M_NULL; w[k] = mx_one(q, "v", v, &bad); bad |= !mv_setz(q, &w[k], "d", d->v[k]); if (bad) return MQ_BIG(); }
    me_sort(w, d->n, &key, 1);
    const double size = (double)d->n / (double)want;
    for (uint64_t lo = 0, no = 1, hi; lo < d->n && !rc; lo = hi, no++) {
        hi = (uint64_t)llround(size * (double)no); if (hi <= lo) hi = lo + 1;
        if (hi > d->n || (int64_t)no >= want) hi = d->n;
        while (hi < d->n && !mv_cmp(mv_at(&w[hi - 1], "v"), mv_at(&w[hi], "v"))) hi++;
        MAcc *a = (MAcc *)xm_get(q->m, (na + 1ull) * sizeof *a); W5Map seen; if (!a) return MQ_BIG();
        memset(a, 0, na * sizeof *a); w5map_init(&seen);
        for (uint64_t k = lo; k < hi && !rc; k++) for (uint32_t z = 0; z < na && !rc; z++) rc = ma_add(q, &g[z], &a[z], mv_at(&w[k], "d"), &seen, z);
        w5map_free(&seen);
        MV id = mx_one(q, "min", *mv_at(&w[lo], "v"), &bad), o, v; bad |= !mv_setz(q, &id, "max", *mv_at(&w[hi < d->n ? hi : hi - 1], "v")); o = mx_one(q, "_id", id, &bad);
        for (uint32_t z = 0; z < na && !rc; z++) if (!(rc = ma_end(q, &g[z], &a[z], &v))) bad |= !mv_set(q, &o, g[z].name, g[z].nn, v);
        if (bad) return MQ_BIG();
        if (!rc) rc = md_add(q, &r, &o);
    }
    if (!rc) *d = r;
    return rc;
}
static int mx_graph(MQ *q, const MV *st, MDocs *d) {                  /* $graphLookup */
    const MV *from = mv_at(st, "from"), *start = mv_at(st, "startWith"), *cf = mv_at(st, "connectFromField"), *ct = mv_at(st, "connectToField"), *as = mv_at(st, "as"), *md = mv_at(st, "maxDepth"), *df = mv_at(st, "depthField"), *lim = mv_at(st, "restrictSearchWithMatch"); int64_t most = INT64_MAX; MDocs all = {0}; int rc;
    if (!from || from->t != M_STR || !start || !cf || cf->t != M_STR || !ct || ct->t != M_STR || !as || as->t != M_STR || (df && df->t != M_STR) || (lim && lim->t != M_OBJ)) return MQ_NO(VU_E_ARG, "$graphLookup needs from, startWith, connectFromField, connectToField and as");
    if (md && (!mv_whole(md, &most) || most < 0)) return MQ_NO(VU_E_ARG, "$graphLookup: maxDepth cannot be negative");
    if ((rc = mc_docs(q, from->u.s, lim, UINT64_MAX, 0, &all))) return rc;
    W5Map m; w5map_init(&m); MLook l; memset(&l, 0, sizeof l); l.m = &m; l.mark = (uint32_t *)edit_xcalloc((size_t)all.n * 4 + 4);
    for (uint64_t k = 0; k < all.n; k++) { l.at = (uint32_t)k; mg_values(&all.v[k], ct->u.s, ml_put, &l); }
    for (uint64_t k = 0; k < d->n && !rc; k++) {
        MV v, r = mv(M_ARR), o; uint64_t lo = 0;
        if ((rc = qr_stop(q->r)) || (rc = me_root(q, &d->v[k], start, &v))) break;
        l.nhit = 0; l.at = (uint32_t)k + 1;
        if (v.t == M_ARR) for (uint32_t z = 0; z < v.n; z++) ml_get(&l, &v.u.v[z]); else if (v.t != M_GONE) ml_get(&l, &v);
        for (int64_t deep = 0; lo < l.nhit && !rc; deep++) {
            const uint64_t hi = l.nhit;
            for (; lo < hi && !rc; lo++) {
                MV w = all.v[l.hit[lo]]; const MV *src = &all.v[l.hit[lo]];
                if (df) { if ((rc = mv_copy(q, src, &w))) break; if (!mv_set(q, &w, df->u.s, df->n, mv_l(deep))) { rc = MQ_BIG(); break; } }
                if (!mv_push(q, &r, w)) { rc = MQ_BIG(); break; }
                if (deep < most) mg_values(src, cf->u.s, ml_get, &l);
            }
        }
        if (rc || (rc = mv_copy(q, &d->v[k], &o))) break;
        MU u = {q, NULL, -1, 1}; MUp e = {"$set", as->u.s, as->n, &r, {0}};
        if (!(rc = mu_go(&u, &o, e.path, &e, 0))) { o.k = NULL; o.kn = 0; d->v[k] = o; }
    }
    w5map_free(&m); free(l.b.p); free(l.next); free(l.doc); free(l.head); free(l.hit); free(l.mark);
    return rc;
}
static int mx_by(MQ *q, const MV *st, MV *o) {                        /* partitionBy, or partitionByFields: [a, b] */
    const MV *p = mv_at(st, "partitionBy"), *f = mv_at(st, "partitionByFields"); *o = mv(M_GONE);
    if (p) { *o = *p; return VU_OK; }
    if (!f) return VU_OK;
    if (f->t != M_ARR) return MQ_NO(VU_E_ARG, "partitionByFields needs an array");
    *o = mv(M_ARR);
    for (uint32_t k = 0; k < f->n; k++) { if (f->u.v[k].t != M_STR) return MQ_NO(VU_E_ARG, "partitionByFields needs the names of fields"); char *z = (char *)xm_get(q->m, f->u.v[k].n + 2ull); if (!z) return MQ_BIG(); *z = '$'; memcpy(z + 1, f->u.v[k].u.s, f->u.v[k].n + 1ull); if (!mv_push(q, o, mv_s(z, f->u.v[k].n + 1ull))) return MQ_BIG(); }
    return VU_OK;
}
static int mx_fill(MQ *q, const MV *st, MDocs *d) {
    const MV *out = mv_at(st, "output"), *sort = mv_at(st, "sortBy"); MV by, w = mv(M_OBJ), wo = mv(M_OBJ), set = mv(M_OBJ); int rc, bad = 0;
    if (!out || out->t != M_OBJ || !out->n) return MQ_NO(VU_E_ARG, "$fill needs output");
    if ((rc = mx_by(q, st, &by))) return rc;
    for (uint32_t k = 0; k < out->n; k++) {
        const MV *f = &out->u.v[k], *m = f->t == M_OBJ ? mv_at(f, "method") : NULL, *v = f->t == M_OBJ ? mv_at(f, "value") : NULL; char *z = (char *)xm_get(q->m, f->kn + 2ull);
        if (!z) return MQ_BIG();
        *z = '$'; memcpy(z + 1, f->k, f->kn); z[f->kn + 1] = 0;
        if (v) { MV l = mv(M_ARR); bad |= !mv_push(q, &l, mv_s(z, f->kn + 1ull)) || !mv_push(q, &l, *v); bad |= !mv_set(q, &set, f->k, f->kn, mx_one(q, "$ifNull", l, &bad)); }
        else if (m && m->t == M_STR && (!strcmp(m->u.s, "locf") || !strcmp(m->u.s, "linear"))) { if (!sort) return MQ_NO(VU_E_ARG, "$fill: a method needs sortBy"); bad |= !mv_set(q, &wo, f->k, f->kn, mx_one(q, m->u.s[1] == 'o' ? "$locf" : "$linearFill", mv_s(z, f->kn + 1ull), &bad)); }
        else return MQ_NO(VU_E_ARG, "$fill: '%.*s' needs a value, or the method 'linear' or 'locf'", (int)f->kn, f->k);
    }
    if (by.t != M_GONE) bad |= !mv_setz(q, &w, "partitionBy", by);
    if (sort) bad |= !mv_setz(q, &w, "sortBy", *sort);
    bad |= !mv_setz(q, &w, "output", wo);
    if (bad) return MQ_BIG();
    if (wo.n && (rc = mg_windows(q, &w, d))) return rc;
    if (set.n) { set.k = "$set"; set.kn = 4; rc = mg_stage(q, &set, d, 0); }
    return rc;
}
static int mx_dense(MQ *q, const MV *st, MDocs *d) {                  /* $densify */
    const MV *f = mv_at(st, "field"), *rg = mv_at(st, "range"), *step = rg && rg->t == M_OBJ ? mv_at(rg, "step") : NULL, *bo = step ? mv_at(rg, "bounds") : NULL, *u = step ? mv_at(rg, "unit") : NULL, *pf = mv_at(st, "partitionByFields"); MV by; int rc, bad = 0, date = u != NULL; int64_t unit = 0, si = 0; double lo = 0, hi = 0; MDocs r = {0}; uint64_t made = 0;
    if (!f || f->t != M_STR || !step || !bo || !mv_num(step) || mv_d(step) <= 0) return MQ_NO(VU_E_ARG, "$densify needs field and range: {step, bounds}, and a unit for dates");
    if (u && (!me_unit(u, &unit) || !mv_whole(step, &si))) return MQ_NO(VU_E_ARG, "$densify: a date goes by a known unit and a whole step");
    const int full = bo->t == M_STR && !strcmp(bo->u.s, "full"), part = bo->t == M_STR && !strcmp(bo->u.s, "partition");
    if (!full && !part && (bo->t != M_ARR || bo->n != 2 || mv_cmp(&bo->u.v[0], &bo->u.v[1]) > 0)) return MQ_NO(VU_E_ARG, "$densify: bounds are 'full', 'partition' or [from, to]");
    if ((rc = mx_by(q, st, &by))) return rc;
    if (by.t == M_GONE) by = mv(M_NULL);
    MV *w = mv_list(q, d->n), key[2]; if (!w) return MQ_BIG(); uint64_t n = 0; int any = 0;
    for (uint64_t k = 0; k < d->n; k++) {
        MV p, v; if ((rc = me_path(q, &d->v[k], f->u.s, &v))) return rc;
        if (mv_nil(&v)) { if ((rc = md_add(q, &r, &d->v[k]))) return rc; continue; }      /* they stay as they are */
        if (date ? v.t != M_DATE : !mv_num(&v)) return MQ_NO(VU_E_DATA, "$densify: '%s' has to be %s", f->u.s, date ? "a date" : "a number, or a date with a unit");
        if ((rc = me_root(q, &d->v[k], &by, &p))) return rc;
        if (p.t == M_GONE) p.t = M_NULL;
        const double x = date ? (double)v.u.i : mv_d(&v); if (!any++ || x < lo) lo = x; if (any == 1 || x > hi) hi = x;
        w[n] = mx_one(q, "p", p, &bad); bad |= !mv_setz(q, &w[n], "v", v) || !mv_setz(q, &w[n], "d", d->v[k]); n++; if (bad) return MQ_BIG();
    }
    key[0] = mv_i(1); key[0].k = "p"; key[0].kn = 1; key[1] = mv_i(1); key[1].k = "v"; key[1].kn = 1; me_sort(w, n, key, 2);
    if (bo->t == M_ARR) { for (int e = 0; e < 2; e++) if (date ? bo->u.v[e].t != M_DATE : !mv_num(&bo->u.v[e])) return MQ_NO(VU_E_ARG, "$densify: the bounds have to be of the kind of the field"); lo = date ? (double)bo->u.v[0].u.i : mv_d(&bo->u.v[0]); hi = date ? (double)bo->u.v[1].u.i : mv_d(&bo->u.v[1]); }
    const int whole = !date && step->t != M_DOUBLE && step->t != M_DEC;
    for (uint64_t a = 0, z; (a < n || (!n && !a)) && !rc; a = z) {
        for (z = a + 1; z < n && !mv_cmp(mv_at(&w[a], "p"), mv_at(&w[z], "p")); z++) {}
        if (!n) { if (bo->t != M_ARR) break; }
#define MX_V(no) (date ? (double)mv_at(&w[no], "v")->u.i : mv_d(mv_at(&w[no], "v")))
        const double from = part && n ? MX_V(a) : lo, to = part && n ? MX_V(z - 1) : hi; uint64_t at = a;
        for (uint64_t k = 0; !rc; k++) {
            const double g = date ? (double)mx_later((int64_t)from, unit, si * (int64_t)k) : from + mv_d(step) * (double)k;
            const int end = bo->t == M_ARR ? g >= to : g > to;
            while (at < z && at < n && (end || MX_V(at) < g) && !rc) rc = md_add(q, &r, mv_at(&w[at++], "d"));
            if (end || rc) break;
            if (at < z && at < n && MX_V(at) == g) { while (at < z && MX_V(at) == g && !rc) rc = md_add(q, &r, mv_at(&w[at++], "d")); continue; }
            if (++made > 500000) return MQ_NO(VU_E_LIMIT, "$densify would make more than 500000 documents");
            MV o = mv(M_OBJ), v = mv(M_DATE); MU un = {q, NULL, -1, 1};
            for (uint32_t y = 0; n && pf && y < pf->n && !rc; y++) { const MV *pv = &mv_at(&w[a], "p")->u.v[y]; MUp e = {"$set", pf->u.v[y].u.s, pf->u.v[y].n, pv, {0}}; if (pv->t != M_NULL) rc = mu_go(&un, &o, e.path, &e, 0); }
            if (date) v.u.i = (int64_t)g; else v = whole && g == floor(g) && fabs(g) < 9e15 ? mv_i((int64_t)g) : mv_f(g);
            MUp e = {"$set", f->u.s, f->n, &v, {0}}; if (!rc && !(rc = mu_go(&un, &o, e.path, &e, 0))) rc = md_add(q, &r, &o);
            if (!(k & 1023) && !rc) rc = qr_stop(q->r);
        }
    }
    if (!rc) *d = r;
    return rc;
}
static int mx_near(MQ *q, const MV *st, MDocs *d) {                   /* $geoNear: distances in meters for a GeoJSON point, in radians for a pair with spherical, else as they are */
    const MV *near = mv_at(st, "near"), *df = mv_at(st, "distanceField"), *key = mv_at(st, "key"), *sp = mv_at(st, "spherical"), *hi = mv_at(st, "maxDistance"), *lo = mv_at(st, "minDistance"), *mu = mv_at(st, "distanceMultiplier"), *qu = mv_at(st, "query"), *il = mv_at(st, "includeLocs"); double x, y, a, b; uint64_t n = 0; int rc = VU_OK;
    if (!near || !mx_point(near, &x, &y) || !df || df->t != M_STR) return MQ_NO(VU_E_ARG, "$geoNear needs near, a point, and distanceField");
    if (!key || key->t != M_STR) return MQ_NO(VU_E_ARG, "$geoNear needs key, the field in which the places are: there are no indexes to find it");
    const int earth = near->t == M_OBJ && mv_at(near, "coordinates"), ball = earth || (sp && mv_true(sp)); MU u = {q, NULL, -1, 1};
    for (uint64_t k = 0; k < d->n && !rc; k++) {
        MV v, o, w; int hit = 1;
        if (qu && qu->t == M_OBJ && (hit = mm_doc(q, &d->v[k], qu)) < 0) return VU_E_ARG;
        if (!hit || (rc = me_path(q, &d->v[k], key->u.s, &v)) || !mx_point(&v, &a, &b)) continue;
        const double far = ball ? mx_far(x, y, a, b) * (earth ? 6378100 : 1) : hypot(x - a, y - b);
        if ((hi && mv_num(hi) && far > mv_d(hi)) || (lo && mv_num(lo) && far < mv_d(lo))) continue;
        w = mv_f(far * (mu && mv_num(mu) ? mv_d(mu) : 1)); MUp e = {"$set", df->u.s, df->n, &w, {0}};
        if ((rc = mv_copy(q, &d->v[k], &o)) || (rc = mu_go(&u, &o, e.path, &e, 0))) break;
        if (il && il->t == M_STR) { MUp f = {"$set", il->u.s, il->n, &v, {0}}; if ((rc = mu_go(&u, &o, f.path, &f, 0))) break; }
        o.k = NULL; o.kn = 0; d->v[n++] = o;
    }
    d->n = n; MV by = mv_i(1); by.k = df->u.s; by.kn = df->n; if (!rc) me_sort(d->v, d->n, &by, 1);
    return rc;
}
static int mx_stage(MQ *q, const MV *st, MDocs *d, int *hit) {
    const int g = MS("$graphLookup") ? 1 : MS("$bucketAuto") ? 2 : MS("$densify") ? 3 : MS("$fill") ? 4 : MS("$geoNear") ? 5 : 0; int rc = VU_OK;
    *hit = 1;
    if (g) return st->t != M_OBJ ? MQ_NO(VU_E_ARG, "%.*s needs an object", (int)st->kn, st->k) : g == 1 ? mx_graph(q, st, d) : g == 2 ? mx_buckets(q, st, d) : g == 3 ? mx_dense(q, st, d) : g == 4 ? mx_fill(q, st, d) : mx_near(q, st, d);
    if (MS("$redact")) {
        MVar a = {"DESCEND", 7, mv_s("\1d", 2), q->vars}, b = {"PRUNE", 5, mv_s("\1p", 2), &a}, c = {"KEEP", 4, mv_s("\1k", 2), &b}; uint64_t n = 0; q->vars = &c;
        for (uint64_t k = 0; k < d->n && !rc; k++) { MV w; if (!(k & 1023) && (rc = qr_stop(q->r))) break; if (!(rc = mx_redact(q, &d->v[k], st, &w)) && w.t != M_GONE) { w.k = NULL; w.kn = 0; d->v[n++] = w; } }
        q->vars = a.up; d->n = n;
        return rc;
    }
    *hit = 0;
    return VU_OK;
}

/* ================================================================ 5. views, explain, bulkWrite */

/* a view of documents: {"on":collection,"pipeline":[..]} beside those of SQL. 1: there is one, and d has its documents; 0: none */
static int mx_view(MQ *q, const char *name, const MV *f, uint64_t most, MDocs *d) {
    WJBuf had = {0}; MV v; int rc = qm_note(q->r, "views", name, NULL, 0, 0, &had);
    if (rc || !had.n) { free(had.p); if (rc) { q->r->err[0] = 0; vt_code = 0; } return 0; }
    rc = mv_parse(q, had.p, had.n, &v); free(had.p);
    if (rc) return rc;
    const MV *on = v.t == M_OBJ ? mv_at(&v, "on") : NULL, *p = on ? mv_at(&v, "pipeline") : NULL; uint64_t n = 0;
    if (!on || !p || on->t != M_STR || p->t != M_ARR) return MQ_NO(VU_E_UNSUPPORTED, "'%s' is a view of SQL: it is read with SELECT", name);
    if (++q->deep > 50) { q->deep--; return MQ_NO(VU_E_ARG, "views of views, too many: '%s'", name); }
    MVar *was = q->vars; q->vars = NULL;
    if (!(rc = mc_docs(q, on->u.s, NULL, UINT64_MAX, 0, d))) rc = mg_run(q, p, 0, d, 0);
    q->vars = was; q->deep--;
    if (rc) return rc;
    for (uint64_t k = 0; k < d->n && n < most; k++) { const int hit = f && f->n ? mm_doc(q, &d->v[k], f) : 1; if (hit < 0) return VU_E_ARG; if (hit) d->v[n++] = d->v[k]; }
    d->n = n;
    return 1;
}
static int mx_view_make(MQ *q, const char *name, const MV *on, const MV *pipe) {
    char e[300]; MV v = mv(M_OBJ), none = mv(M_ARR); WJBuf b = {0}; int rc, bad = 0;
    if (on->t != M_STR || !on->n || (pipe && pipe->t != M_ARR)) return MQ_NO(VU_E_ARG, "a view needs viewOn and a pipeline");
    if (vdb_rows(q->r->d, name, e, sizeof e) >= 0) return MQ_NO(VU_E_EXISTS, "Collection %s already exists.", name);
    vt_code = 0; rc = qm_note(q->r, "views", name, NULL, 0, 0, &b); const int is = b.n != 0; free(b.p); memset(&b, 0, sizeof b);
    if (rc || is) return rc ? rc : MQ_NO(VU_E_EXISTS, "the view '%s' is there already", name);
    if (pipe) {                                                       /* without documents: is it well said? $lookup reads: that needs a transaction */
        MDocs d = {0}; if ((rc = vdb_begin(q->r->d, 0, q->r->err, q->r->errlen))) return rc;
        rc = mg_run(q, pipe, 0, &d, 0); vdb_rollback(q->r->d, NULL, e, sizeof e);
        if (rc) return rc;
    }
    bad = !mv_setz(q, &v, "on", *on) || !mv_setz(q, &v, "pipeline", pipe ? *pipe : none); if (bad) return MQ_BIG();
    mv_put(&b, &v); rc = qm_note(q->r, "views", name, (const char *)b.p, b.n, 0, NULL); free(b.p);
    return rc;
}
/* {explain: {find: ..}, verbosity: "executionStats"} */
#include "find.c"
static int mx_explain(MQ *q, const MV *cmd, MV *o) {
    const MV *c = &cmd->u.v[0], *c0 = c->t == M_OBJ && c->n ? &c->u.v[0] : NULL, *vb = mv_at(cmd, "verbosity"), *f, *p; MV plan = mv(M_OBJ), l = mv(M_ARR), r = mv(M_OBJ), ex = mv(M_OBJ); int bad = 0, rc; static const char *const k[] = {"verbosity", NULL};
    if ((rc = mr_known(q, cmd, k))) return rc;
    if (!c0 || (!MC("find") && !MC("aggregate") && !MC("count") && !MC("distinct"))) return MQ_NO(VU_E_ARG, "explain needs a command that reads: find, aggregate, count or distinct");
    f = mv_at(c, MC("find") ? "filter" : "query"); p = mv_at(c, "pipeline");
    if (p && p->t == M_ARR && p->n && p->u.v[0].t == M_OBJ && p->u.v[0].n && mv_is(&p->u.v[0].u.v[0], "$match")) f = &p->u.v[0].u.v[0];
    if (c0->t == M_STR) {
        char e[300]; const int64_t n = vdb_rows(q->r->d, c0->u.s, e, sizeof e); const int id = f && f->t == M_OBJ && mc_id_eq(f) != NULL;
        bad |= !mv_setz(q, &plan, "collection", *c0) || !mv_setz(q, &plan, "documents", mv_l(n < 0 ? 0 : n)) || !mv_setz(q, &plan, "access", mv_z(n < 0 ? "a view, or nothing" : id ? "found by _id" : "all documents are read")); if (f) bad |= !mv_setz(q, &plan, "filter", *f);
    }
    if (p && p->t == M_ARR) for (uint32_t z = 0; z < p->n; z++) if (p->u.v[z].t == M_OBJ && p->u.v[z].n) bad |= !mv_push(q, &l, mv_s(p->u.v[z].u.v[0].k, p->u.v[z].u.v[0].kn));
    if (MC("find")) { static const char *const w[] = {"sort", "skip", "limit", "projection"}; for (int z = 0; z < 4; z++) if (mv_at(c, w[z])) bad |= !mv_push(q, &l, mv_z(w[z])); }
    bad |= !mv_setz(q, &plan, "stages", l) || !mv_setz(q, o, "queryPlanner", plan);
    if (bad) return MQ_BIG();
    if (vb && vb->t == M_STR && !strcmp(vb->u.s, "queryPlanner")) return VU_OK;
    const MV *last = p && p->t == M_ARR && p->n && p->u.v[p->n - 1].t == M_OBJ && p->u.v[p->n - 1].n ? &p->u.v[p->n - 1].u.v[0] : NULL; if (last && (mv_is(last, "$out") || mv_is(last, "$merge"))) return VU_OK;      /* this one would write */
    const double was = mono_now(); if ((rc = mc_read(q, c, &r))) return rc;
    const MV *cu = mv_at(&r, "cursor"), *fb = cu ? mv_at(cu, "firstBatch") : mv_at(&r, "values"), *cn = mv_at(&r, "n");
    if (!mv_setz(q, &ex, "nReturned", fb ? mv_l(fb->n) : cn ? *cn : mv_l(0)) || !mv_setz(q, &ex, "executionTimeMillis", mv_f((mono_now() - was) * 1000)) || !mv_setz(q, o, "executionStats", ex)) return MQ_BIG();
    return VU_OK;
}
/* {bulkWrite: 1, ops: [{insert: 0, document: ..}, {update: 0, filter: .., updateMods: ..}, {delete: 0, filter: ..}], nsInfo: [{ns: "db.collection"}]}: each number names one of nsInfo. The transaction is one for all */
static int mx_bulk(MQ *q, const MV *cmd, MV *o) {
    static const char *const k[] = {"ops", "nsInfo", "ordered", "let", "errorsOnly", NULL}; const MV *ops = mv_at(cmd, "ops"), *ns = mv_at(cmd, "nsInfo"), *or1 = mv_at(cmd, "ordered"), *eo = mv_at(cmd, "errorsOnly"); const int ordered = !or1 || mv_true(or1); int rc, stop = 0; int64_t sum[6] = {0}; MV l = mv(M_ARR); const char *use = q->r->d->use;
    static const char *const names[] = {"nErrors", "nInserted", "nMatched", "nModified", "nUpserted", "nDeleted"};
    if ((rc = mr_known(q, cmd, k)) || (rc = mr_let(q, cmd))) return rc;
    if (!ops || ops->t != M_ARR || !ops->n || !ns || ns->t != M_ARR || !ns->n) return MQ_NO(VU_E_ARG, "bulkWrite needs ops and nsInfo");
    for (uint32_t z = 0; z < ops->n && !rc && !stop; z++) {
        const MV *x = &ops->u.v[z], *c0 = x->t == M_OBJ && x->n ? &x->u.v[0] : NULL, *nm; int64_t at; MV c = mv(M_OBJ), s = mv(M_OBJ), a = mv(M_ARR), r = mv(M_OBJ), one = mv(M_OBJ); int bad = 0;
        const int kind = !c0 ? 0 : MC("insert") ? 1 : MC("update") ? 2 : MC("delete") ? 3 : 0;
        if (!kind || !mv_whole(c0, &at) || at < 0 || at >= ns->n || ns->u.v[at].t != M_OBJ || !(nm = mv_at(&ns->u.v[at], "ns")) || nm->t != M_STR) return MQ_NO(VU_E_ARG, "bulkWrite: operation %u needs insert, update or delete with a number of nsInfo", z);
        const char *dot = strchr(nm->u.s, '.');
        if (!dot || !use || strlen(use) != (size_t)(dot - nm->u.s) || memcmp(use, nm->u.s, strlen(use))) return MQ_NO(VU_E_UNSUPPORTED, "bulkWrite: all collections have to be of the database '%s'", use ? use : "");
        const MV *f = mv_at(x, "filter"), *um = mv_at(x, "updateMods"), *dc = mv_at(x, "document"), *mu = mv_at(x, "multi"), *us = mv_at(x, "upsert"), *af = mv_at(x, "arrayFilters");
        if ((kind == 1 && (!dc || dc->t != M_OBJ)) || (kind > 1 && (!f || f->t != M_OBJ)) || (kind == 2 && !um)) return MQ_NO(VU_E_ARG, "bulkWrite: operation %u needs %s", z, kind == 1 ? "document" : kind == 2 ? "filter and updateMods" : "filter");
        if (kind == 1) bad |= !mv_push(q, &a, *dc);
        else { bad |= !mv_setz(q, &s, "q", *f); if (kind == 2) { bad |= !mv_setz(q, &s, "u", *um); if (mu) bad |= !mv_setz(q, &s, "multi", *mu); if (us) bad |= !mv_setz(q, &s, "upsert", *us); if (af) bad |= !mv_setz(q, &s, "arrayFilters", *af); } else bad |= !mv_setz(q, &s, "limit", mv_i(!(mu && mv_true(mu)))); bad |= !mv_push(q, &a, s); }
        bad |= !mv_set(q, &c, c0->k, c0->kn, mv_z(dot + 1)) || !mv_setz(q, &c, kind == 1 ? "documents" : kind == 2 ? "updates" : "deletes", a);
        if (bad) return MQ_BIG();
        int again = -1; MVar *was = q->vars; rc = mc_change(q, &c, &r, &again); q->vars = was;
        if (rc == VU_E_NOTFOUND && kind > 1) { rc = VU_OK; q->r->err[0] = 0; vt_code = 0; r = mv(M_OBJ); }
        if (rc) return rc;
        const MV *n = mv_at(&r, "n"), *nmod = mv_at(&r, "nModified"), *up = mv_at(&r, "upserted"), *we = mv_at(&r, "writeErrors"); const int64_t cnt = n ? (int64_t)mv_d(n) : 0; const int ups = up && up->t == M_ARR && up->n, err = we && we->t == M_ARR && we->n;
        sum[0] += err; sum[kind == 1 ? 1 : kind == 2 ? 2 : 5] += cnt - (kind == 2 && ups); sum[3] += nmod ? (int64_t)mv_d(nmod) : 0; sum[4] += ups;
        bad = !mv_setz(q, &one, "ok", mv_f(!err)) || !mv_setz(q, &one, "idx", mv_i(z)) || !mv_setz(q, &one, "n", mv_i(cnt)); if (nmod) bad |= !mv_setz(q, &one, "nModified", *nmod);
        if (ups) { MV u = mv(M_OBJ); bad |= !mv_setz(q, &u, "_id", *mv_at(&up->u.v[0], "_id")) || !mv_setz(q, &one, "upserted", u); }
        if (err) { const MV *co = mv_at(&we->u.v[0], "code"), *em = mv_at(&we->u.v[0], "errmsg"); if (co) bad |= !mv_setz(q, &one, "code", *co); if (em) bad |= !mv_setz(q, &one, "errmsg", *em); stop = ordered; }
        if (!(eo && mv_true(eo)) || err) bad |= !mv_push(q, &l, one);
        if (bad) return MQ_BIG();
    }
    if ((rc = mr_cursor(q, o, "$cmd.bulkWrite", l.u.v, l.n))) return rc;
    for (int z = 0; z < 6; z++) MO_SET(names[z], mv_i(sum[z]));
    return VU_OK;
}
#endif
