/* bonds.c: securities and their coupons, bills, discounts and the French ways of writing off, as a spreadsheet has them. Part of exec.c, which includes it behind stats.c.
 * basis: how days are counted. 0: 30/360 (US), 1: actual/actual, 2: actual/360, 3: actual/365, 4: 30/360 (European) */
#ifndef VCOL_EXEC_H
typedef int vdb_bonds_part_of_vcol_c;
#else

static int64_t xb_days(int64_t x, int64_t y, int basis) { return basis == 0 || basis == 4 ? xl_days30(x, y, basis == 4, 1) : y - x; }
static int64_t xb_add(int64_t day, int months, int end) {             /* end: from the end of a month to the end of a month */
    int32_t y; uint8_t m, d;
    w5tt_civil_from_days(day, &y, &m, &d);
    int64_t k = (int64_t)y * 12 + m - 1 + months; const int64_t yy = xt_floor(k, 12); const int mm = (int)(k - yy * 12) + 1, last = xt_month_days((int32_t)yy, mm);
    return w5tt_days_from_civil((int32_t)yy, mm, end || d > last ? last : d);
}
static int xb_is_end(int64_t day) { int32_t y; uint8_t m, d; w5tt_civil_from_days(day, &y, &m, &d); return d == xt_month_days(y, m); }
/* the coupons around a day: *before <= day < *next; -> how many there are after it, up to the last one */
static double xb_coupons(int64_t day, int64_t last, int freq, int64_t *before, int64_t *next) {
    const int step = 12 / freq, end = xb_is_end(last); double n = 0; int64_t k = (last - day) / (31 * step);      /* so many at least lie between them */
    if (k < 0) k = 0;
    while (xb_add(last, (int)(-k * step), end) > day) k++;
    n = (double)k;
    *before = xb_add(last, (int)(-k * step), end); *next = xb_add(last, (int)(-(k - 1) * step), end);
    return n;
}
static double xb_period(int64_t before, int64_t next, int freq, int basis) { return basis == 1 ? (double)(next - before) : basis == 3 ? 365.0 / freq : 360.0 / freq; }
/* What lies between two days, in periods of the coupon that begin at a first day and go forward (a last period of an odd length). Excel measures them by their real length whatever the basis, and does not go from
 * the end of a month to the end of a month here */
static double xb_ahead(int64_t first, int freq, int64_t from, int64_t to, int basis, int what) {      /* what: 0 the whole of it, 1 up to the settlement, 2 from there on */
    double s = 0;
    for (int64_t a = first, b; a < to; a = b) {
        b = xb_add(a, 12 / freq, 0);
        const int64_t x = a > from ? a : from, y = b < to ? b : to; const double len = basis ? (double)xb_days(a, b, basis) : (double)xl_days30(a, b, 0, 2);
        if (y > x) s += what == 1 && y == b && b < to ? 1 : (!what && basis == 0 ? (double)xl_days30(x, y, 0, 2) : (double)xb_days(x, y, basis)) / len;
    }
    return s;
}
/* the same for a first period of an odd length: backwards from the first coupon */
static double xb_behind(int64_t first, int freq, int64_t from, int64_t to, int basis, double len, int all) {      /* all: a whole period is 1, whatever its days */
    double s = 0;
    for (int64_t b = first, a; b > from; b = a) {
        a = xb_add(b, -12 / freq, 0);
        const int64_t x = a > from ? a : from, y = b < to ? b : to; const double l = basis == 1 ? (double)(b - a) : len;
        if (y > x) s += all && y == b && x == a ? 1 : (double)xb_days(x, y, basis) / l;
    }
    return s;
}
/* whole periods between the settlement and the first coupon, as Excel counts them: forward from the settlement, from the end of its month when the coupons are paid at the end of one */
static double xb_whole(int64_t settle, int64_t first, int freq) {
    int32_t y; uint8_t m, d; double n = 0; int end = xb_is_end(first);
    w5tt_civil_from_days(first, &y, &m, &d);
    if (!end && m != 2 && d > 28) end = xb_is_end(settle);
    int64_t at = end ? xb_add(settle, 0, 1) : settle; if (settle < at) n++;
    for (at = xb_add(at, 12 / freq, end); at < first; at = xb_add(at, 12 / freq, end)) n++;
    return n;
}
/* the price for a yield. first: the part of a coupon that is paid first, skip: whole periods before it */
static double xb_price(double rate, double yld, double red, int freq, double n, double part, double first, double skip, double had) {
    const double c = 100 * rate / freq, q = 1 + yld / freq; double s = 0;
    if (n == 1 && !skip) return (red + c * first) / (1 + part * yld / freq) - c * had;
    for (double k = 1; k < n; k++) s += c / pow(q, k + skip + part);
    return red / pow(q, n - 1 + skip + part) + c * first / pow(q, skip + part) + s - c * had;
}
static double xb_yield(double rate, double price, double red, int freq, double n, double part, double first, double skip, double had) {
    double lo = -0.99 * freq, hi = 1;
    if (n == 1 && !skip) { const double c = rate / freq, a = red / 100 + c * first, b = price / 100 + had * c; return (a - b) / b * freq / part; }
    while (xb_price(rate, hi, red, freq, n, part, first, skip, had) > price) { lo = hi; hi *= 2; if (hi > 1e12) return NAN; }
    for (int k = 0; k < 200 && hi - lo > 1e-16 * (1 + fabs(lo)); k++) { const double m = (lo + hi) / 2; if (xb_price(rate, m, red, freq, n, part, first, skip, had) > price) lo = m; else hi = m; }
    return (lo + hi) / 2;
}
enum { XB_BS, XB_DAYS, XB_NC, XB_NCD, XB_NUM, XB_PCD, XB_PRICE, XB_YIELD, XB_DUR, XB_MDUR, XB_ACC, XB_ACCM, XB_DISC, XB_INTR, XB_RECV, XB_PDISC, XB_YDISC, XB_PMAT, XB_YMAT, XB_TEQ, XB_TPR, XB_TYL, XB_OFP, XB_OFY, XB_OLP, XB_OLY, XB_LINC, XB_DEGRC };
static int xb_bond(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    /* what the arguments are: d a day, f a number, F coupons in a year, b the basis */
    static const char *const args[] = {"ddFb", "ddFb", "ddFb", "ddFb", "ddFb", "ddFb", "ddfffFb", "ddfffFb", "ddffFb", "ddffFb", "dddffFbf", "ddffb", "ddffb", "ddffb", "ddffb", "ddffb", "ddffb", "dddffb", "dddffb", "ddf", "ddf", "ddf", "ddddfffFb", "ddddfffFb", "dddfffFb", "dddfffFb", "fddfffb", "fddfffb"};
    int64_t d[4] = {0}, before = 0, next = 0; double f[4] = {0}, z = NAN; int nd = 0, nf = 0, freq = 1, basis = 0;
    for (uint32_t k = 0; k < n; k++) {
        double v; const char t = args[how][k];
        if (t == 'd') { if (a[k].t == XV_NULL) { *o = xv_null(); return 0; } if (xl_day_of(c, &a[k], &d[nd++])) return -1; continue; }
        if (xl_float(c, &a[k], &v)) return -1;
        if (t == 'f') { if (nf < 4) f[nf++] = v; }
        else if (t == 'F') { freq = (int)(v >= 0 && v < 13 ? v : 0); if (freq != 1 && freq != 2 && freq != 4) return x_no(c, VU_E_DATA, "there are 1, 2 or 4 coupons in a year"); }
        else { basis = (int)(v > -1 && v < 9 ? v : 9); if (basis > 4) return x_no(c, VU_E_DATA, "the day count is 0, 1, 2, 3 or 4"); }
    }
    if (how != XB_ACC && how < XB_LINC && d[0] >= d[1]) return x_no(c, VU_E_DATA, "the settlement must be before the maturity");
    if (llabs(d[0]) > 40000000 || llabs(d[1]) > 40000000 || d[1] - d[0] > 366 * 1000) return x_no(c, VU_E_DATA, "the dates are out of range");
    const double frac = xl_yearpart(d[0], d[1], basis);
    if (how <= XB_MDUR) {
        const double num = xb_coupons(d[0], d[1], freq, &before, &next), len = xb_period(before, next, freq, basis), had = (double)xb_days(before, d[0], basis), part = (len - had) / len;
        switch (how) {
        case XB_BS: z = had; break; case XB_NUM: z = num; break;
        case XB_NC: z = basis ? (double)xb_days(d[0], next, basis) : (double)xl_days30(before, next, 0, 2) - had; break;
        case XB_DAYS:                                                 /* actual days: the period of a security that ends where the way back from the maturity has led, without regard to ends of months */
            if (basis == 1) { int64_t last = d[1], q; while ((q = xb_add(last, -12 / freq, 0)) > d[0]) last = q; xb_coupons(d[0], last, freq, &before, &next); z = (double)(next - before); } else z = len;
            break;
        case XB_NCD: *o = xl_date_of(next); return 0; case XB_PCD: *o = xl_date_of(before); return 0;
        case XB_PRICE: if (f[0] < 0 || f[1] < 0 || f[2] <= 0) return x_no(c, VU_E_DATA, "rates are 0 or more, the redemption above 0"); z = xb_price(f[0], f[1], f[2], freq, num, part, 1, 0, had / len); break;
        case XB_YIELD: if (f[0] < 0 || f[1] <= 0 || f[2] <= 0) return x_no(c, VU_E_DATA, "the rate is 0 or more, price and redemption above 0"); z = xb_yield(f[0], f[1], f[2], freq, num, part, 1, 0, had / len); break;
        default: {
            const double cp = 100 * f[0] / freq, q = 1 + f[1] / freq; double p = 0, s = 0;
            if (f[0] < 0 || f[1] < 0) return x_no(c, VU_E_DATA, "rates are 0 or more");
            for (double k = 1; k <= num; k++) { const double w = (cp + (k == num ? 100 : 0)) / pow(q, k - 1 + part); p += w; s += w * (k - 1 + part); }
            z = s / p / freq; if (how == XB_MDUR) z /= q;
        }
        }
        return xl_give(c, z, o);
    }
    switch (how) {
    case XB_ACC: {                                                    /* issue, first coupon, settlement, rate, par, .., 0: whole periods before the last one do not count */
        const int step = 12 / freq, end = xb_is_end(d[1]), all = n < 8 || a[7].t == XV_NULL || f[2] != 0; const int64_t start = xb_add(d[1], -step, end); int64_t at = start;
        if (d[0] >= d[2] || f[0] <= 0 || f[1] <= 0) return x_no(c, VU_E_DATA, "the issue must be before the settlement, rate and par above 0");
        if (d[2] > d[1] && all) { at = d[1]; for (int64_t q; (q = xb_add(at, step, end)) < d[2]; at = q) {} }
        double s = (double)xb_days(d[0] > at ? d[0] : at, d[2], basis) / xb_period(start, d[1], freq, basis);
        for (int64_t b = at, q; b > d[0]; b = q) {
            q = xb_add(b, -step, end);
            if (d[0] <= q) s += all; else s += (double)xb_days(d[0], b, basis) / (basis == 0 ? (double)xl_days30(q, b, 0, 2) : basis == 4 ? (double)xl_days30(q, b, 1, 1) : xb_period(q, b, freq, basis));
        }
        z = f[1] * f[0] / freq * s; break;
    }
    case XB_ACCM: z = f[1] * f[0] * frac; break;
    case XB_DISC: z = (f[1] - f[0]) / f[1] / frac; break;
    case XB_INTR: z = (f[1] - f[0]) / f[0] / frac; break;
    case XB_RECV: z = f[0] / (1 - f[1] * frac); break;
    case XB_PDISC: z = f[1] * (1 - f[0] * frac); break;
    case XB_YDISC: z = (f[1] - f[0]) / f[0] / frac; break;
    case XB_PMAT: case XB_YMAT: {                                     /* settlement, maturity, issue */
        const double is = xl_yearpart(d[2], d[0], basis), im = basis == 1 ? is * (double)(d[1] - d[2]) / (double)(d[0] - d[2]) : xl_yearpart(d[2], d[1], basis), sm = im - is;      /* one length of the year for all three */
        z = how == XB_PMAT ? (1 + im * f[0]) / (1 + sm * f[1]) * 100 - is * f[0] * 100 : ((1 + im * f[0]) / (f[1] / 100 + is * f[0]) - 1) / sm; break;
    }
    case XB_TEQ: case XB_TPR: case XB_TYL: {
        const double t = (double)(d[1] - d[0]);
        if (d[1] > xb_add(d[0], 12, 0) || f[0] <= 0) return x_no(c, VU_E_DATA, "a bill runs for a year at most, and its rate or price is above 0");
        if (how == XB_TPR) z = 100 * (1 - f[0] * t / 360); else if (how == XB_TYL) z = (100 - f[0]) / f[0] * 360 / t;
        else if (t <= 182) z = 365 * f[0] / (360 - f[0] * t); else { const double p = 1 - f[0] * t / 360, w = t / (t == 366 ? 366 : 365); z = 2 * (sqrt(w * w - (2 * w - 1) * (1 - 1 / p)) - w) / (2 * w - 1); }
        if (z < 0) z = NAN;
        break;
    }
    case XB_OFP: case XB_OFY: {                                       /* settlement, maturity, issue, first coupon */
        if (!(d[2] < d[0] && d[0] < d[3] && d[3] < d[1])) return x_no(c, VU_E_DATA, "the order must be issue, settlement, first coupon, maturity");
        const double num = xb_coupons(d[0], d[3], freq, &before, &next), len = xb_period(before, next, freq, basis), first = (double)xb_days(d[2], d[3], basis); double after, part, had, one, skip = 0; int64_t x, y;
        after = xb_coupons(d[3], d[1], freq, &x, &y) + 1; (void)num;
        if (first < len) { part = (double)xb_days(d[0], d[3], basis) / len; had = (double)xb_days(d[2], d[0], basis) / len; one = first / len; }
        else {
            one = xb_behind(d[3], freq, d[2], d[3], basis, len, 1); had = xb_behind(d[3], freq, d[2], d[0], basis, len, 0); skip = xb_whole(d[0], d[3], freq);
            part = (basis == 2 || basis == 3 ? (double)(next - d[0]) : len - (double)xb_days(before, d[0], basis)) / len;
        }
        z = how == XB_OFP ? xb_price(f[0], f[1], f[2], freq, after, part, one, skip, had) : xb_yield(f[0], f[1], f[2], freq, after, part, one, skip, had); break;
    }
    case XB_OLP: case XB_OLY: {                                       /* settlement, maturity, last interest */
        if (!(d[2] < d[0])) return x_no(c, VU_E_DATA, "the last interest must be before the settlement");
        const double all = xb_ahead(d[2], freq, d[2], d[1], basis, 0), had = xb_ahead(d[2], freq, d[2], d[0], basis, 1), rest = xb_ahead(d[2], freq, d[0], d[1], basis, 2), cp = 100 * f[0] / freq;
        z = how == XB_OLP ? (f[2] + all * cp) / (rest * f[1] / freq + 1) - had * cp : ((f[2] + all * cp) / (f[1] + had * cp) - 1) * freq / rest; break;
    }
    default: {                                                        /* cost, bought, end of the first year, salvage, period, rate */
        double cost = f[0], rate = f[3], years = xl_cut(1 / rate), life = ceil(years); const double salvage = f[1], period = trunc(f[2]); int32_t y; uint8_t m, q;
        if (cost < 0 || rate <= 0 || period < 0 || d[0] > d[1] || salvage > cost || basis == 2) return x_no(c, VU_E_DATA, "there is no result for these numbers");
        if (how != XB_LINC && (years <= 3 || (years >= 4 && years < 5))) return x_no(c, VU_E_DATA, "AMORDEGRC knows no rate for a life of %g years", years);
        if (cost == salvage || period > life + (how == XB_LINC)) { z = 0; break; }
        w5tt_civil_from_days(d[0], &y, &m, &q);
        const double year = basis == 1 ? xt_month_days(y, 2) == 29 ? 366 : 365 : basis == 3 ? 365 : 360; int64_t day[2];
        for (int k = 0; k < 2; k++) { int32_t yy; uint8_t mm, dd; day[k] = d[k]; w5tt_civil_from_days(d[k], &yy, &mm, &dd); if ((basis == 1 || basis == 3) && mm == 2 && dd == 29) day[k]--; }
        const double by = how == XB_LINC ? 1 : life >= 3 && life <= 4 ? 1.5 : life >= 5 && life <= 6 ? 2 : life > 6 ? 2.5 : 1, each = rate * by;
        double first = (double)xb_days(day[0], day[1], basis) / year * each * cost; if (first == 0) first = cost * each; else life++;
        if (first > cost - salvage) first = cost - salvage;
        if (how == XB_LINC) { double rest = cost - salvage - first; z = first; for (double k = 1; k <= period; k++) { z = fmin(cost * rate, rest); if (z < 0) z = 0; rest -= z; } break; }
        z = first = floor(xl_cut(first + 0.5)); double left = cost - first, r = each;
        for (double k = 1; k <= period; k++) { const int half = life - (k + 1) == 2; z = left < salvage ? 0 : half ? left / 2 : r * left; if (half) r = 1; left -= z; }
        z = floor(xl_cut(z + 0.5));
    }
    }
    return xl_give(c, z, o);
}

#define X_BOND_FNS \
    {"xl_coupdaybs", 3, 4, 0, XB_BS, xb_bond}, {"xl_coupdays", 3, 4, 0, XB_DAYS, xb_bond}, {"xl_coupdaysnc", 3, 4, 0, XB_NC, xb_bond}, {"xl_coupncd", 3, 4, 0, XB_NCD, xb_bond}, {"xl_coupnum", 3, 4, 0, XB_NUM, xb_bond}, {"xl_couppcd", 3, 4, 0, XB_PCD, xb_bond}, \
    {"xl_price", 6, 7, 0, XB_PRICE, xb_bond}, {"xl_yield", 6, 7, 0, XB_YIELD, xb_bond}, {"xl_duration", 5, 6, 0, XB_DUR, xb_bond}, {"xl_mduration", 5, 6, 0, XB_MDUR, xb_bond}, {"xl_accrint", 6, 8, 0, XB_ACC, xb_bond}, {"xl_accrintm", 4, 5, 0, XB_ACCM, xb_bond}, \
    {"xl_disc", 4, 5, 0, XB_DISC, xb_bond}, {"xl_intrate", 4, 5, 0, XB_INTR, xb_bond}, {"xl_received", 4, 5, 0, XB_RECV, xb_bond}, {"xl_pricedisc", 4, 5, 0, XB_PDISC, xb_bond}, {"xl_yielddisc", 4, 5, 0, XB_YDISC, xb_bond}, {"xl_pricemat", 5, 6, 0, XB_PMAT, xb_bond}, {"xl_yieldmat", 5, 6, 0, XB_YMAT, xb_bond}, \
    {"xl_tbilleq", 3, 3, 0, XB_TEQ, xb_bond}, {"xl_tbillprice", 3, 3, 0, XB_TPR, xb_bond}, {"xl_tbillyield", 3, 3, 0, XB_TYL, xb_bond}, {"xl_oddfprice", 8, 9, 0, XB_OFP, xb_bond}, {"xl_oddfyield", 8, 9, 0, XB_OFY, xb_bond}, {"xl_oddlprice", 7, 8, 0, XB_OLP, xb_bond}, {"xl_oddlyield", 7, 8, 0, XB_OLY, xb_bond}, \
    {"xl_amorlinc", 6, 7, 0, XB_LINC, xb_bond}, {"xl_amordegrc", 6, 7, 0, XB_DEGRC, xb_bond},
#endif
