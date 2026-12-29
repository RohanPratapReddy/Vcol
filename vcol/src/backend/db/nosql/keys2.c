/* keys2.c: part of keys.c, which includes it: fields with a time of their own, places, counting without keeping, the longest common text, values as one packet, two databases changing places. */
#ifndef VCOL_DB_H
typedef int vdb_keys2_part_of_vcol_c;
#else

/* ================================================================ 1. fields of a hash that go by themselves. s of a field: when, in ms; 0: it stays. v->timed: how many have one */

static void rv_until(RV *v, uint32_t i, int64_t at) { v->timed += (at != 0) - (v->it[i].s != 0); v->it[i].s = (double)at; }
/* what a command about fields begins with: [NX|XX|GT|LT], [EX n | .. | PERSIST | KEEPTTL], [FNX|FXX], FIELDS n f.. ; k: the first field */
typedef struct { int nx, xx, gt, lt, fnx, fxx, keep, persist, has; int64_t exp; uint32_t k, n; } RFld;
static int rq_fields(RQ *q, uint32_t k, uint32_t per, RFld *f) {
    int64_t n; memset(f, 0, sizeof *f); f->exp = INT64_MIN;
    for (; k < q->n && !ra_is(q->a[k], "fields"); k++) {
        const RA a = q->a[k];
        if (ra_is(a, "nx")) f->nx = 1; else if (ra_is(a, "xx")) f->xx = 1; else if (ra_is(a, "gt")) f->gt = 1; else if (ra_is(a, "lt")) f->lt = 1; else if (ra_is(a, "fnx")) f->fnx = 1; else if (ra_is(a, "fxx")) f->fxx = 1;
        else if (ra_is(a, "keepttl")) f->keep = 1; else if (ra_is(a, "persist")) f->persist = 1;
        else if ((ra_is(a, "ex") || ra_is(a, "px") || ra_is(a, "exat") || ra_is(a, "pxat")) && k + 1 < q->n && !f->has) { f->has = 1; if (rq_exp(q, a, q->a[++k], &f->exp)) return -1; }
        else { ro_err(q, "ERR unknown argument: %.*s", (int)(a.n < 40 ? a.n : 40), (const char *)a.p); return -1; }
    }
    if (f->nx + f->xx + f->gt + f->lt > 1) { ro_err(q, "ERR NX, XX, GT, and LT options at the same time are not compatible"); return -1; }
    if (f->fnx && f->fxx) { ro_err(q, "ERR Only one of FXX or FNX arguments can be specified"); return -1; }
    if (f->keep + f->persist + f->has > 1) { ro_err(q, "%s", RE_SYN); return -1; }
    if (k + 1 >= q->n) { ro_err(q, "ERR Mandatory argument FIELDS is missing or not at the right position"); return -1; }
    if (!rx_int(q->a[k + 1].p, q->a[k + 1].n, &n) || n < 1) { ro_err(q, "ERR invalid number of fields"); return -1; }
    if (n > UINT32_MAX / 4 || q->n - k - 2 != per * (uint32_t)n) { ro_err(q, "ERR The `numfields` parameter must match the number of arguments"); return -1; }
    f->k = k + 2; f->n = (uint32_t)n;
    return 0;
}
static void rc_hexpire(RQ *q) {                                      /* HEXPIRE, HPEXPIRE, HEXPIREAT, HPEXPIREAT key when [NX|XX|GT|LT] FIELDS n f.. -> of each: -2 no field, 0 not so, 1 set, 2 gone at once */
    const int p = tolower(q->a[0].p[1]) == 'p', at = tolower(q->a[0].p[q->a[0].n - 1]) == 't'; int64_t t; RFld f; int did = 0;
    if (ra_int(q, q->a[2], &t) || rq_fields(q, 3, 1, &f)) return;
    if (f.has || f.keep || f.persist || f.fnx || f.fxx) { ro_err(q, "%s", RE_SYN); return; }
    if (t < 0 || t > (p ? 1ll << 46 : (1ll << 46) / 1000)) { ro_err(q, "ERR invalid expire time in '%s' command", q->cmd); return; }
    if (!p) t *= 1000;
    if (!at) { if (!q->now) { ro_err(q, "ERR an expiry counted from a moment that the file does not say"); return; } t += q->now; }
    if (!t) t = 1;
    RV *v = kv(q, q->a[1], RD_HASH); if (q->bad) return;
    ro_a(q, f.n);
    for (uint32_t k = f.k; k < q->n; k++) {
        const int64_t i = v ? rv_find(v, q->a[k].p, q->a[k].n) : -1; if (i < 0) { ro_i(q, -2); continue; }
        const int64_t had = (int64_t)v->it[i].s;
        if ((f.nx && had) || (f.xx && !had) || (f.gt && (!had || t <= had)) || (f.lt && had && t >= had)) { ro_i(q, 0); continue; }
        did = 1; if (q->now && t <= q->now) { rv_del(v, (uint32_t)i); ro_i(q, 2); } else { rv_until(v, (uint32_t)i, t); ro_i(q, 1); }
    }
    if (did) kt(q, q->a[1]);
}
static void rc_httl(RQ *q) {                                         /* HTTL, HPTTL, HEXPIRETIME, HPEXPIRETIME, HPERSIST key FIELDS n f.. */
    const int p = !strncmp(q->cmd, "hp", 2) && strcmp(q->cmd, "hpersist"), at = strstr(q->cmd, "time") != NULL, off = !strcmp(q->cmd, "hpersist"); RFld f; int did = 0;
    if (!ra_is(q->a[2], "fields")) { ro_err(q, "ERR Mandatory argument FIELDS is missing or not at the right position"); return; }
    if (rq_fields(q, 2, 1, &f)) return;
    RV *v = kv(q, q->a[1], RD_HASH); if (q->bad) return;
    ro_a(q, f.n);
    for (uint32_t k = f.k; k < q->n; k++) {
        const int64_t i = v ? rv_find(v, q->a[k].p, q->a[k].n) : -1, had = i < 0 ? 0 : (int64_t)v->it[i].s;
        if (i < 0 || !had) ro_i(q, i < 0 ? -2 : -1);
        else if (off) { rv_until(v, (uint32_t)i, 0); did = 1; ro_i(q, 1); }
        else { const int64_t t = at ? had : had - q->now; ro_i(q, p ? t : (t + 999) / 1000); }
    }
    if (did) kt(q, q->a[1]);
}
static void rc_hgetex(RQ *q) {                                       /* HGETEX key [EX n | PX n | EXAT n | PXAT n | PERSIST] FIELDS n f.. */
    RFld f; int did = 0; if (rq_fields(q, 2, 1, &f)) return;
    if (f.nx || f.xx || f.gt || f.lt || f.fnx || f.fxx || f.keep) { ro_err(q, "%s", RE_SYN); return; }
    RV *v = kv(q, q->a[1], RD_HASH); if (q->bad) return;
    ro_a(q, f.n);
    for (uint32_t k = f.k; k < q->n; k++) {
        const int64_t i = v ? rv_find(v, q->a[k].p, q->a[k].n) : -1; if (i < 0) { ro_nil(q); continue; }
        ro_b(q, v->it[i].b, v->it[i].bn);
        if (f.persist && v->it[i].s != 0) { rv_until(v, (uint32_t)i, 0); did = 1; }
        if (f.has) { did = 1; if (q->now && f.exp <= q->now) rv_del(v, (uint32_t)i); else rv_until(v, (uint32_t)i, f.exp); }
    }
    if (did) kt(q, q->a[1]);
}
static void rc_hsetex(RQ *q) {                                       /* HSETEX key [FNX|FXX] [EX n | PX n | EXAT n | PXAT n | KEEPTTL] FIELDS n f v .. */
    RFld f; if (rq_fields(q, 2, 2, &f)) return;
    if (f.nx || f.xx || f.gt || f.lt || f.persist) { ro_err(q, "%s", RE_SYN); return; }
    RV *v = kv(q, q->a[1], RD_HASH); if (q->bad) return;
    if (f.fnx || f.fxx) for (uint32_t z = f.k; z < q->n; z += 2) if ((v && rv_find(v, q->a[z].p, q->a[z].n) >= 0) != f.fxx) { ro_i(q, 0); return; }
    v = km(q, q->a[1], RD_HASH); const int late = f.has && q->now && f.exp <= q->now;
    for (uint32_t z = f.k; z < q->n; z += 2) { const int64_t i = rv_hset(v, q->a[z].p, q->a[z].n, q->a[z + 1].p, q->a[z + 1].n); if (late) rv_del(v, (uint32_t)i); else if (!f.keep) rv_until(v, (uint32_t)i, f.has ? f.exp : 0); }
    kt(q, q->a[1]); ro_i(q, 1);
}

/* ================================================================ 2. places: a sorted set, the score is 26 bits of the longitude and of the latitude, one by one */

#define RG_LAT 85.05112878
static uint64_t rg_mix(uint64_t x) { x &= 0xFFFFFFFF; x = (x | x << 16) & 0x0000FFFF0000FFFFull; x = (x | x << 8) & 0x00FF00FF00FF00FFull; x = (x | x << 4) & 0x0F0F0F0F0F0F0F0Full; x = (x | x << 2) & 0x3333333333333333ull; return (x | x << 1) & 0x5555555555555555ull; }
static uint64_t rg_part(uint64_t x) { x &= 0x5555555555555555ull; x = (x | x >> 1) & 0x3333333333333333ull; x = (x | x >> 2) & 0x0F0F0F0F0F0F0F0Full; x = (x | x >> 4) & 0x00FF00FF00FF00FFull; x = (x | x >> 8) & 0x0000FFFF0000FFFFull; return (x | x >> 16) & 0xFFFFFFFF; }
static uint64_t rg_code(double lon, double lat, double most) { uint64_t a = (uint64_t)((lat + most) / (2 * most) * (1 << 26)), b = (uint64_t)((lon + 180) / 360 * (1 << 26)); const uint64_t top = (1 << 26) - 1; if (a > top) a = top; if (b > top) b = top; return rg_mix(a) | rg_mix(b) << 1; }
static void rg_place(double s, double *lon, double *lat) { const uint64_t c = (uint64_t)s, a = rg_part(c), b = rg_part(c >> 1); *lat = ((double)a + 0.5) / (1 << 26) * (2 * RG_LAT) - RG_LAT; *lon = ((double)b + 0.5) / (1 << 26) * 360 - 180; if (*lat > RG_LAT) *lat = RG_LAT; }
static double rg_far(double x, double y, double a, double b) { const double f = 3.14159265358979323846 / 180, p = sin((b - y) * f / 2), l = sin((a - x) * f / 2), h = p * p + cos(y * f) * cos(b * f) * l * l; return 2 * 6372797.560856 * asin(sqrt(h > 1 ? 1 : h)); }
static int rg_unit(RQ *q, RA a, double *u) { *u = ra_is(a, "m") ? 1 : ra_is(a, "km") ? 1000 : ra_is(a, "ft") ? 0.3048 : ra_is(a, "mi") ? 1609.34 : 0; if (*u > 0) return 0; ro_err(q, "ERR unsupported unit provided. please use M, KM, FT, MI"); return -1; }
static int rg_pos(RQ *q, RA a, RA b, double *lon, double *lat) {
    if (ra_num(a, lon) || ra_num(b, lat)) { ro_err(q, "%s", RE_FLT); return -1; }
    if (!(fabs(*lon) <= 180) || !(fabs(*lat) <= RG_LAT)) { ro_err(q, "ERR invalid longitude,latitude pair %f,%f", *lon, *lat); return -1; }
    return 0;
}
static void ro_dist(RQ *q, double x) { char t[64]; snprintf(t, sizeof t, "%.4f", x); ro_z(q, t); }
static void ro_place(RQ *q, double s) { double a, b; char t[64]; rg_place(s, &a, &b); ro_a(q, 2); snprintf(t, sizeof t, "%.17g", a); if (ro_3(q)) vu_f(q->o, ",%s\r\n", t); else ro_z(q, t); snprintf(t, sizeof t, "%.17g", b); if (ro_3(q)) vu_f(q->o, ",%s\r\n", t); else ro_z(q, t); }
static void rc_geoadd(RQ *q) {                                       /* GEOADD key [NX|XX] [CH] lon lat member .. */
    int nx = 0, xx = 0, ch = 0; uint32_t k = 2; int64_t add = 0, mod = 0; double a, b;
    for (; k < q->n; k++) if (ra_is(q->a[k], "nx")) nx = 1; else if (ra_is(q->a[k], "xx")) xx = 1; else if (ra_is(q->a[k], "ch")) ch = 1; else break;
    if ((nx && xx) || k == q->n || (q->n - k) % 3) { ro_err(q, "%s", RE_SYN); return; }
    for (uint32_t z = k; z < q->n; z += 3) if (rg_pos(q, q->a[z], q->a[z + 1], &a, &b)) return;
    RV *v = kv(q, q->a[1], RD_ZSET); if (q->bad) return;
    if (!v && xx) { ro_i(q, 0); return; }
    v = km(q, q->a[1], RD_ZSET);
    for (; k < q->n; k += 3) {
        const RA m = q->a[k + 2]; const int64_t i = rv_find(v, m.p, m.n); ra_num(q->a[k], &a); ra_num(q->a[k + 1], &b); const double s = (double)rg_code(a, b, RG_LAT);
        if (i < 0) { if (!xx) { rv_zadd(v, m.p, m.n, s); add++; } } else if (!nx && v->it[i].s != s) { rv_score(v, (uint32_t)i, s); mod++; }
    }
    if (add + mod) kt(q, q->a[1]);
    ro_i(q, add + (ch ? mod : 0));
}
static void rc_geopos(RQ *q) {                                       /* GEOPOS, GEOHASH key member .. */
    static const char to[] = "0123456789bcdefghjkmnpqrstuvwxyz"; const int hash = !strcmp(q->cmd, "geohash"); RV *v = kv(q, q->a[1], RD_ZSET); if (q->bad) return;
    ro_a(q, q->n - 2);
    for (uint32_t k = 2; k < q->n; k++) {
        const int64_t i = v ? rv_find(v, q->a[k].p, q->a[k].n) : -1; if (i < 0) { if (hash) ro_nil(q); else ro_none(q); continue; }
        if (!hash) { ro_place(q, v->it[i].s); continue; }
        double a, b; char t[12]; rg_place(v->it[i].s, &a, &b); const uint64_t c = rg_code(a, b, 90);      /* the usual text goes from -90 to 90 */
        for (int z = 0; z < 11; z++) t[z] = z == 10 ? '0' : to[(c >> (52 - 5 * (z + 1))) & 31];
        t[11] = 0; ro_z(q, t);
    }
}
static void rc_geodist(RQ *q) {
    double u = 1, a, b, c, d; if (q->n > 5) { ro_err(q, "%s", RE_SYN); return; }
    if (q->n == 5 && rg_unit(q, q->a[4], &u)) return;
    RV *v = kv(q, q->a[1], RD_ZSET); if (q->bad) return;
    const int64_t x = v ? rv_find(v, q->a[2].p, q->a[2].n) : -1, y = v ? rv_find(v, q->a[3].p, q->a[3].n) : -1; if (x < 0 || y < 0) { ro_nil(q); return; }
    rg_place(v->it[x].s, &a, &b); rg_place(v->it[y].s, &c, &d); ro_dist(q, rg_far(a, b, c, d) / u);
}
typedef struct { uint32_t i; double d; } RNear;
static int rn_two(const void *a, const void *b) { const RNear *x = (const RNear *)a, *y = (const RNear *)b; return x->d < y->d ? -1 : x->d > y->d ? 1 : (x->i > y->i) - (x->i < y->i); }
/* GEOSEARCH key FROMMEMBER m | FROMLONLAT x y  BYRADIUS r unit | BYBOX w h unit [ASC|DESC] [COUNT n [ANY]] [WITHCOORD] [WITHDIST] [WITHHASH]
 * GEOSEARCHSTORE to key .. [STOREDIST]
 * GEORADIUS key x y r unit .., GEORADIUSBYMEMBER key m r unit ..: the older words for the same, with [STORE to] [STOREDIST to] */
static void rc_geosearch(RQ *q) {
    const int old = !strncmp(q->cmd, "georadius", 9), bym = !strncmp(q->cmd, "georadiusbymember", 17), ro = strstr(q->cmd, "_ro") != NULL, into = !strcmp(q->cmd, "geosearchstore"); uint32_t k = into ? 3 : 2; const RA key = q->a[into ? 2 : 1]; RA to = q->a[1], mem = {NULL, 0};
    int from = 0, by = 0, asc = 0, any = 0, wc = 0, wd = 0, wh = 0, sd = 0, st = into; int64_t most = 0; double x = 0, y = 0, r = 0, h = 0, u = 1;
    if (old) {
        if (bym) { mem = q->a[k++]; from = 1; } else { if (q->n < 6) { ro_err(q, "ERR wrong number of arguments for '%s' command", q->cmd); return; } if (rg_pos(q, q->a[k], q->a[k + 1], &x, &y)) return; k += 2; from = 2; }
        if (ra_num(q->a[k], &r)) { ro_err(q, "ERR need numeric radius"); return; }
        if (rg_unit(q, q->a[k + 1], &u)) return;
        k += 2; by = 1;
    }
    for (; k < q->n; k++) {
        const RA a = q->a[k]; const uint32_t left = q->n - k - 1;
        if (!old && ra_is(a, "frommember") && left && !from) { mem = q->a[++k]; from = 1; }
        else if (!old && ra_is(a, "fromlonlat") && left > 1 && !from) { if (rg_pos(q, q->a[k + 1], q->a[k + 2], &x, &y)) return; k += 2; from = 2; }
        else if (!old && ra_is(a, "byradius") && left > 1 && !by) { if (ra_num(q->a[k + 1], &r)) { ro_err(q, "ERR need numeric radius"); return; } if (rg_unit(q, q->a[k + 2], &u)) return; k += 2; by = 1; }
        else if (!old && ra_is(a, "bybox") && left > 2 && !by) { if (ra_num(q->a[k + 1], &r) || ra_num(q->a[k + 2], &h)) { ro_err(q, "ERR need numeric width and height"); return; } if (rg_unit(q, q->a[k + 3], &u)) return; k += 3; by = 2; }
        else if (ra_is(a, "asc")) asc = 1; else if (ra_is(a, "desc")) asc = -1;
        else if (ra_is(a, "count") && left) { if (ra_int(q, q->a[++k], &most)) return; if (most < 1) { ro_err(q, "ERR COUNT must be > 0"); return; } if (k + 1 < q->n && ra_is(q->a[k + 1], "any")) { any = 1; k++; } }
        else if (ra_is(a, "withcoord")) wc = 1; else if (ra_is(a, "withdist")) wd = 1; else if (ra_is(a, "withhash")) wh = 1;
        else if (into && ra_is(a, "storedist")) sd = 1;
        else if (old && !ro && left && (ra_is(a, "store") || ra_is(a, "storedist"))) { sd = ra_is(a, "storedist"); to = q->a[++k]; st = 1; }
        else { ro_err(q, "%s", RE_SYN); return; }
    }
    if (!from) { ro_err(q, "ERR exactly one of FROMMEMBER or FROMLONLAT can be specified for %s", q->cmd); return; }
    if (!by) { ro_err(q, "ERR exactly one of BYRADIUS and BYBOX can be specified for %s", q->cmd); return; }
    if (r < 0 || h < 0) { ro_err(q, "ERR radius cannot be negative"); return; }
    if (st && (wc || wd || wh)) { ro_err(q, "ERR %s is not compatible with WITHDIST, WITHHASH and WITHCOORD options", q->cmd); return; }
    RV *v = kv(q, key, RD_ZSET); if (q->bad) return;
    if (from == 1 && v) { const int64_t i = rv_find(v, mem.p, mem.n); if (i < 0) { ro_err(q, "ERR could not decode requested zset member"); return; } rg_place(v->it[i].s, &x, &y); }
    uint32_t n = 0; RNear *w = (RNear *)edit_xmalloc(((size_t)(v ? v->n : 0) + 1) * sizeof *w);
    for (uint32_t i = 0; v && i < v->n && !(any && n == (uint64_t)most); i++) {
        double a, b; if (!(v->it[i].s >= 0 && v->it[i].s < 4503599627370496.0)) continue;
        rg_place(v->it[i].s, &a, &b); const double d = rg_far(x, y, a, b);
        if (by == 1 ? d > r * u : rg_far(x, b, a, b) > r * u / 2 || rg_far(x, y, x, b) > h * u / 2) continue;
        w[n].i = i; w[n++].d = d;
    }
    if (asc || (most && !any)) qsort(w, n, sizeof *w, rn_two);
    if (asc < 0) for (uint32_t a = 0; a < n / 2; a++) { RNear t = w[a]; w[a] = w[n - 1 - a]; w[n - 1 - a] = t; }
    if (most && n > most) n = (uint32_t)most;
    if (st) { RV *o = rv_new(RD_ZSET); for (uint32_t i = 0; i < n; i++) { const RI *e = &v->it[w[i].i]; rv_zadd(o, e->a.p, e->a.n, sd ? w[i].d / u : e->s); } kp(q, q->db, to, o, INT64_MIN); ro_i(q, n); }
    else {
        ro_a(q, n);
        for (uint32_t i = 0; i < n; i++) { const RI *e = &v->it[w[i].i]; if (wc + wd + wh) ro_a(q, (uint64_t)(1 + wc + wd + wh)); ro_b(q, e->a.p, e->a.n); if (wd) ro_dist(q, w[i].d / u); if (wh) ro_i(q, (int64_t)e->s); if (wc) ro_place(q, e->s); }
    }
    free(w);
}

/* ================================================================ 3. how many different ones there were, without keeping them: 16384 registers of 6 bits behind a mark. About 0.8 % off */

enum { RP_BITS = 14, RP_N = 1 << RP_BITS, RP_HEAD = 5, RP_SIZE = RP_HEAD + RP_N * 6 / 8 };
static const uint8_t rp_mark[RP_HEAD] = {'V', 'H', 'L', 'L', 1};
static int rp_get(const uint8_t *p, uint32_t k) { const uint32_t b = k * 6, i = b >> 3, s = b & 7; const uint32_t w = p[i] | (s > 2 ? (uint32_t)p[i + 1] << 8 : 0); return (int)(w >> s & 63); }
static void rp_put(uint8_t *p, uint32_t k, int v) { const uint32_t b = k * 6, i = b >> 3, s = b & 7; p[i] = (uint8_t)((p[i] & ~(63u << s)) | (uint32_t)v << s); if (s > 2) p[i + 1] = (uint8_t)((p[i + 1] & ~(63u >> (8 - s))) | (uint32_t)v >> (8 - s)); }
static int rp_ok(RQ *q, const RV *v) { if (!v || (v->str.n == RP_SIZE && !memcmp(v->str.p, rp_mark, RP_HEAD))) return 1; ro_err(q, "WRONGTYPE Key is not a valid HyperLogLog string value."); return 0; }
static RV *rp_new(void) { RV *v = rv_new(RD_STRING); static const uint8_t z[1024]; wjb_put(&v->str, rp_mark, RP_HEAD); while (v->str.n < RP_SIZE) wjb_put(&v->str, z, RP_SIZE - v->str.n < sizeof z ? RP_SIZE - v->str.n : sizeof z); return v; }
static double rp_count(const uint8_t *reg) {                          /* O. Ertl, "New cardinality estimation algorithms for HyperLogLog sketches" */
    uint32_t c[64] = {0}; const int most = 64 - RP_BITS; const double m = RP_N; for (uint32_t k = 0; k < RP_N; k++) c[reg[k]]++;
    double x = 1 - c[most + 1] / m, y = 1, z = 0, was;
    if (x != 0 && x != 1) { z = 1 - x; do { x = sqrt(x); was = z; y *= 0.5; z -= (1 - x) * (1 - x) * y; } while (was != z); z /= 3; }
    z *= m;
    for (int k = most; k >= 1; k--) z = 0.5 * (z + c[k]);
    x = c[0] / m; double s = x; y = 1;
    if (x == 1) return 0;
    do { x *= x; was = s; s += x * y; y += y; } while (was != s);
    return 0.721347520444481703680 * m * m / (z + m * s);
}
static void rc_pfadd(RQ *q) {
    RV *v = kv(q, q->a[1], RD_STRING); if (q->bad || !rp_ok(q, v)) return;
    int did = !v; if (!v) { const RK *k = rk_of(q, q->db, q->a[1]); (void)k; kp(q, q->db, q->a[1], rp_new(), INT64_MIN); v = kv(q, q->a[1], RD_STRING); }
    for (uint32_t k = 2; k < q->n; k++) {
        uint64_t h; w5_blake2b((uint8_t *)&h, 8, NULL, 0, q->a[k].p, q->a[k].n); h = box_g64((const uint8_t *)&h);
        const uint32_t at = (uint32_t)(h & (RP_N - 1)); h = h >> RP_BITS | 1ull << (64 - RP_BITS); const int z = __builtin_ctzll(h) + 1;
        if (z > rp_get(v->str.p + RP_HEAD, at)) { rp_put(v->str.p + RP_HEAD, at, z); did = 1; }
    }
    if (did) kt(q, q->a[1]);
    ro_i(q, did);
}
static void rc_pfcount(RQ *q) {                                      /* PFCOUNT key .. ; PFMERGE to key .. */
    const int merge = !strcmp(q->cmd, "pfmerge"); uint8_t *reg = (uint8_t *)edit_xcalloc(RP_N);
    for (uint32_t k = 1; k < q->n; k++) { const RV *v = kv(q, q->a[k], RD_STRING); if (q->bad || !rp_ok(q, v)) { free(reg); return; } for (uint32_t z = 0; v && z < RP_N; z++) { const int x = rp_get(v->str.p + RP_HEAD, z); if (x > reg[z]) reg[z] = (uint8_t)x; } }
    if (!merge) ro_i(q, llround(rp_count(reg)));
    else { RV *v = rp_new(); for (uint32_t z = 0; z < RP_N; z++) rp_put(v->str.p + RP_HEAD, z, reg[z]); const RK *k = rk_of(q, q->db, q->a[1]); kp(q, q->db, q->a[1], v, k ? k->exp : INT64_MIN); ro_s(q, "OK"); }
    free(reg);
}

/* ================================================================ 4. LCS, DUMP, RESTORE, SWAPDB */

static void rc_lcs(RQ *q) {                                          /* LCS key key [LEN] [IDX] [MINMATCHLEN n] [WITHMATCHLEN] */
    int len = 0, idx = 0, with = 0; int64_t least = 0;
    for (uint32_t k = 3; k < q->n; k++) { if (ra_is(q->a[k], "len")) len = 1; else if (ra_is(q->a[k], "idx")) idx = 1; else if (ra_is(q->a[k], "withmatchlen")) with = 1; else if (ra_is(q->a[k], "minmatchlen") && k + 1 < q->n) { if (ra_int(q, q->a[++k], &least)) return; } else { ro_err(q, "%s", RE_SYN); return; } }
    if (len && idx) { ro_err(q, "ERR If you want both the length and indexes, please just use IDX."); return; }
    const RV *x = kv(q, q->a[1], RD_STRING); if (q->bad) return;
    const RV *y = kv(q, q->a[2], RD_STRING); if (q->bad) return;
    uint64_t n, m; const uint8_t *a = rs_str(x, &n), *b = rs_str(y, &m);
    if ((n + 1) * (m + 1) > (64ull << 20) || n > 1 << 26 || m > 1 << 26) { ro_err(q, "ERR the texts are too long: the product of their lengths can be 67108864"); return; }
    uint32_t *t = (uint32_t *)edit_xcalloc((size_t)((n + 1) * (m + 1)) * 4);
#define LC(i, j) t[(i) * (m + 1) + (j)]
    for (uint64_t i = 1; i <= n; i++) for (uint64_t j = 1; j <= m; j++) LC(i, j) = a[i - 1] == b[j - 1] ? LC(i - 1, j - 1) + 1 : LC(i - 1, j) > LC(i, j - 1) ? LC(i - 1, j) : LC(i, j - 1);
    const uint32_t all = LC(n, m); uint32_t left = all; uint8_t *o = (uint8_t *)edit_xmalloc((size_t)all + 1); uint64_t at = 0, runs = 0, i = n, j = m, run = 0;
    if (len) { ro_i(q, all); free(t); free(o); return; }
    if (idx) { ro_m(q, 2); ro_z(q, "matches"); at = q->o->n; }
    while (i && j) {
        const int same = a[i - 1] == b[j - 1]; if (same) { o[--left] = a[i - 1]; run++; i--; j--; }
        if (run && (!i || !j || !same || a[i - 1] != b[j - 1])) { if (idx && run >= (uint64_t)(least > 0 ? least : 0)) { ro_a(q, with ? 3 : 2); ro_a(q, 2); ro_i(q, (int64_t)i); ro_i(q, (int64_t)(i + run - 1)); ro_a(q, 2); ro_i(q, (int64_t)j); ro_i(q, (int64_t)(j + run - 1)); if (with) ro_i(q, (int64_t)run); runs++; } run = 0; }
        if (!same) { if (LC(i - 1, j) > LC(i, j - 1)) i--; else j--; }
    }
#undef LC
    if (idx) { ro_len(q, at, '*', runs); ro_z(q, "len"); ro_i(q, all); } else ro_b(q, o, all);
    free(t); free(o);
}
/* a packet: "VKEY1", the kind, the value as JSON, 8 bytes that prove it whole */
static void rc_dump(RQ *q) {
    const RV *v = kv(q, q->a[1], 0); if (q->bad) return;
    if (!v) { ro_nil(q); return; }
    WJBuf b = {0}; uint8_t h[8]; vu_s(&b, "VKEY1"); wjb_put(&b, &(uint8_t){(uint8_t)v->type}, 1); rv_json(v, &b); w5_blake2b(h, 8, NULL, 0, b.p, b.n); wjb_put(&b, h, 8); ro_b(q, b.p, b.n); free(b.p);
}
static void rc_restore(RQ *q) {                                      /* RESTORE key ttl packet [REPLACE] [ABSTTL] [IDLETIME n] [FREQ n] */
    int rep = 0, abs1 = 0; int64_t ttl, z; const RA p = q->a[3]; uint8_t h[8];
    for (uint32_t k = 4; k < q->n; k++) { if (ra_is(q->a[k], "replace")) rep = 1; else if (ra_is(q->a[k], "absttl")) abs1 = 1; else if ((ra_is(q->a[k], "idletime") || ra_is(q->a[k], "freq")) && k + 1 < q->n) { if (ra_int(q, q->a[++k], &z)) return; } else { ro_err(q, "%s", RE_SYN); return; } }
    if (ra_int(q, q->a[2], &ttl)) return;
    if (ttl < 0 || ttl > INT64_MAX / 2) { ro_err(q, "ERR Invalid TTL value, must be >= 0"); return; }
    if (!rep && rk_of(q, q->db, q->a[1])) { ro_err(q, "BUSYKEY Target key name already exists."); return; }
    if (p.n >= 14) w5_blake2b(h, 8, NULL, 0, p.p, p.n - 8);
    if (p.n < 14 || memcmp(p.p, "VKEY1", 5) || memcmp(h, p.p + p.n - 8, 8) || p.p[5] < RD_STRING || p.p[5] > RD_STREAM) { ro_err(q, "ERR DUMP payload version or checksum are wrong"); return; }
    RV *v = rv_new(p.p[5]); if (rv_read(v, p.p + 6, p.n - 14) || rv_none(v)) { rv_free(v); ro_err(q, "ERR Bad data format"); return; }
    if (ttl && !abs1) ttl += q->now;
    if (ttl && ttl <= q->now) { rv_free(v); kd(q, q->a[1]); } else kp(q, q->db, q->a[1], v, ttl ? ttl : INT64_MIN);
    ro_s(q, "OK");
}
typedef struct { ROwn k; RV *v; int64_t exp; } RHeld;
static RHeld *rd_take(RQ *q, int no, uint32_t *n) {                  /* all keys of a database, out of it */
    RD *d = rs_db(q->st, no); RHeld *h; *n = 0;
    for (uint32_t k = 0; k < d->n; k++) if (!rk_val(q, d, &d->k[k])) return NULL;
    h = (RHeld *)edit_xmalloc(((size_t)d->n + 1) * sizeof *h);
    for (uint32_t k = 0; k < d->n; k++) { RK *e = &d->k[k]; if (rk_late(q, e)) continue; h[(*n)++] = (RHeld){{rb_dup(e->k.p, e->k.n), e->k.n}, e->v, e->exp}; e->v = NULL; }
    return h;
}
static void rc_swapdb(RQ *q) {
    int no[2]; uint32_t n[2] = {0, 0}; RHeld *h[2] = {NULL, NULL}; const int me = q->db->no;
    if (rq_dbno(q, q->a[1], &no[0]) || rq_dbno(q, q->a[2], &no[1])) return;
    if (no[0] == no[1]) { ro_s(q, "OK"); return; }
    if (!rq_other(q, no[0]) || !rq_other(q, no[1])) return;
    for (int z = 0; z < 2; z++) { RD *d = rs_db(q->st, no[z]); for (uint32_t k = 0; k < d->n; k++) if (!rk_val(q, d, &d->k[k])) return; }      /* all is read before anything is moved */
    for (int z = 0; z < 2; z++) h[z] = rd_take(q, no[z], &n[z]);
    for (int z = 0; z < 2; z++) {
        RD *d = rs_db(q->st, no[z]); const uint32_t o = !z; for (uint32_t k = d->n; k-- > 0;) { rq_touch(q, d, (RA){d->k[k].k.p, d->k[k].k.n}); rk_drop_at(q->st, d, k, 1); }
        for (uint32_t k = 0; k < n[o]; k++) { kp(q, d, (RA){h[o][k].k.p, h[o][k].k.n}, h[o][k].v, h[o][k].exp); free(h[o][k].k.p); }
        free(h[o]);
    }
    if (!q->st->due) q->st->due = q->now + 1000;
    q->db = rs_db(q->st, me); ro_s(q, "OK");
}
#endif
