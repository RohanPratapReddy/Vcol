/* nosql.c: see nosql.h. BSON, Extended JSON and the Redis protocol, read and written. db.c includes this file; compiled by itself it is empty. */
#ifndef VCOL_UTILS_INSIDE
typedef int vdb_nosql_part_of_vcol_c;
#else
#include "nosql.h"

/* ================================================================ 1. BSON */

#define BS_DEEP 200
#define BS_MAX (16u << 20)                                            /* what MongoDB takes as one document */

/* ---- Decimal128: sign, 34 digits, a power of ten; text by the rules of its specification */
static void bs_dec_text(uint64_t lo, uint64_t hi, WJBuf *o) {
    if (hi >> 63) vu_s(o, "-");
    int64_t e; unsigned __int128 c;
    if ((hi >> 61 & 3) == 3) {
        if ((hi >> 58 & 31) == 30) { vu_s(o, "Infinity"); return; }
        if ((hi >> 58 & 31) == 31) { if (hi >> 63) o->n--; vu_s(o, "NaN"); return; }
        e = (int64_t)(hi >> 47 & 0x3FFF); c = 0;                     /* more than 34 digits: counts as zero */
    } else { e = (int64_t)(hi >> 49 & 0x3FFF); c = (unsigned __int128)(hi & ((1ull << 49) - 1)) << 64 | lo; }
    e -= 6176;
    char d[48]; int n = 0;
    do { d[n++] = (char)('0' + (int)(c % 10)); c /= 10; } while (c);
    if (n > 34) { d[0] = '0'; n = 1; }
    for (int k = 0; k < n / 2; k++) { char x = d[k]; d[k] = d[n - 1 - k]; d[n - 1 - k] = x; }
    int64_t top = e + n - 1;
    if (e > 0 || top < -6) { wjb_put(o, d, 1); if (n > 1) { vu_s(o, "."); wjb_put(o, d + 1, (uint64_t)n - 1); } vu_f(o, "E%+lld", (long long)top); }
    else if (!e) wjb_put(o, d, (uint64_t)n);
    else if (n > -e) { wjb_put(o, d, (uint64_t)(n + e)); vu_s(o, "."); wjb_put(o, d + n + e, (uint64_t)-e); }
    else { vu_s(o, "0."); for (int64_t k = n; k < -e; k++) vu_s(o, "0"); wjb_put(o, d, (uint64_t)n); }
}
static int bs_dec_parse(const uint8_t *p, uint64_t n, uint64_t *lo, uint64_t *hi) {
    uint64_t i = 0, sign = 0; int any = 0, dot = 0, nd = 0; int64_t e = 0;
    unsigned __int128 c = 0;
    if (n && (p[0] == '-' || p[0] == '+')) sign = p[i++] == '-' ? 1ull << 63 : 0;
    *lo = 0;
    if (ieq(p + i, n - i, "nan")) { *hi = 31ull << 58; return 0; }
    if (ieq(p + i, n - i, "inf") || ieq(p + i, n - i, "infinity")) { *hi = sign | 30ull << 58; return 0; }
    for (; i < n; i++) {
        if (p[i] == '.' && !dot) { dot = 1; continue; }
        if (p[i] < '0' || p[i] > '9') break;
        any = 1;
        if (nd == 34) { if (p[i] != '0') return -1; if (!dot) e++; continue; }      /* zeros behind the last digit that fits */
        c = c * 10 + (unsigned)(p[i] - '0');
        if (c) nd++;
        if (dot) e--;
    }
    if (!any) return -1;
    if (i < n) {
        int64_t x = 0; int neg = 0, had = 0;
        if ((p[i] | 32) != 'e') return -1;
        i++;
        if (i < n && (p[i] == '-' || p[i] == '+')) neg = p[i++] == '-';
        for (; i < n && p[i] >= '0' && p[i] <= '9' && x < 100000; i++) { x = x * 10 + p[i] - '0'; had = 1; }
        if (i != n || !had) return -1;
        e += neg ? -x : x;
    }
    while (e > 6111 && c && nd < 34) { c *= 10; nd++; e--; }
    while (e < -6176 && c && c % 10 == 0) { c /= 10; e++; }
    if (!c) e = e > 6111 ? 6111 : e < -6176 ? -6176 : e;
    if (e > 6111 || e < -6176) return -1;
    *lo = (uint64_t)c; *hi = sign | (uint64_t)(e + 6176) << 49 | (uint64_t)(c >> 64);
    return 0;
}
static int cv_unb64(const uint8_t *p, uint64_t n, WJBuf *o) {
    uint32_t v = 0; int have = 0;
    while (n && p[n - 1] == '=') n--;
    for (uint64_t k = 0; k < n; k++) {
        int c = p[k], x = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' || c == '-' ? 62 : c == '/' || c == '_' ? 63 : -1;
        if (x < 0) return -1;
        v = v << 6 | (uint32_t)x; have += 6;
        if (have >= 8) { have -= 8; uint8_t b = (uint8_t)(v >> have); wjb_put(o, &b, 1); }
    }
    return have >= 6 ? -1 : 0;
}

/* ---- BSON -> Extended JSON */
typedef struct { const uint8_t *p; uint64_t n, at; const char *why; } Bs;
static int bs_no(Bs *b, const char *why) { if (!b->why) b->why = why; return -1; }
static const uint8_t *bs_take(Bs *b, uint64_t n) { if (n > b->n - b->at) { bs_no(b, "it is cut short"); return NULL; } const uint8_t *p = b->p + b->at; b->at += n; return p; }
static int bs_cstr(Bs *b, WJBuf *o) { const uint8_t *p = b->p + b->at, *e = (const uint8_t *)memchr(p, 0, (size_t)(b->n - b->at)); if (!e) return bs_no(b, "a name without an end"); if (!wj_utf8(p, (uint64_t)(e - p))) return bs_no(b, "a name that is not UTF-8"); wj_quote(p, (uint64_t)(e - p), 0, o); b->at += (uint64_t)(e - p) + 1; return 0; }
static int bs_str(Bs *b, WJBuf *o) {
    const uint8_t *l = bs_take(b, 4), *p;
    if (!l) return -1;
    uint32_t n = box_g32(l);
    if (!n || !(p = bs_take(b, n)) || p[n - 1]) return bs_no(b, "a text without an end");
    if (!wj_utf8(p, n - 1)) return bs_no(b, "a text that is not UTF-8");
    wj_quote(p, n - 1, 0, o);
    return 0;
}
static int bs_json(Bs *b, int arr, int deep, uint64_t skip_id, WJBuf *o, WJBuf *id);
static int bs_value(Bs *b, int t, int deep, WJBuf *o) {
    const uint8_t *p;
    switch (t) {
    case 1: { if (!(p = bs_take(b, 8))) return -1; uint64_t u = box_g64(p); double d; memcpy(&d, &u, 8); vu_s(o, "{\"$numberDouble\":\""); wj_float(d, o); vu_s(o, "\"}"); return 0; }
    case 2: return bs_str(b, o);
    case 3: case 4: return bs_json(b, t == 4, deep + 1, 0, o, NULL);
    case 5: {
        if (!(p = bs_take(b, 5))) return -1;
        uint32_t n = box_g32(p); int sub = p[4];
        if (!(p = bs_take(b, n))) return -1;
        if (sub == 2) { if (n < 4 || box_g32(p) != n - 4) return bs_no(b, "bytes of the old kind with a wrong length"); p += 4; n -= 4; }
        vu_s(o, "{\"$binary\":{\"base64\":"); b64(p, n, o); vu_f(o, ",\"subType\":\"%02x\"}}", sub);
        return 0;
    }
    case 6: vu_s(o, "{\"$undefined\":true}"); return 0;
    case 7: { char h[25]; if (!(p = bs_take(b, 12))) return -1; for (int k = 0; k < 12; k++) snprintf(h + 2 * k, 3, "%02x", p[k]); vu_f(o, "{\"$oid\":\"%s\"}", h); return 0; }
    case 8: if (!(p = bs_take(b, 1))) return -1; if (*p > 1) return bs_no(b, "a truth value that is neither"); vu_s(o, *p ? "true" : "false"); return 0;
    case 9: if (!(p = bs_take(b, 8))) return -1; vu_f(o, "{\"$date\":{\"$numberLong\":\"%lld\"}}", (long long)box_g64(p)); return 0;
    case 10: vu_s(o, "null"); return 0;
    case 11: vu_s(o, "{\"$regularExpression\":{\"pattern\":"); if (bs_cstr(b, o)) return -1; vu_s(o, ",\"options\":"); if (bs_cstr(b, o)) return -1; vu_s(o, "}}"); return 0;
    case 12: vu_s(o, "{\"$dbPointer\":{\"$ref\":"); if (bs_str(b, o)) return -1; vu_s(o, ",\"$id\":"); if (bs_value(b, 7, deep, o)) return -1; vu_s(o, "}}"); return 0;
    case 13: vu_s(o, "{\"$code\":"); if (bs_str(b, o)) return -1; vu_s(o, "}"); return 0;
    case 14: vu_s(o, "{\"$symbol\":"); if (bs_str(b, o)) return -1; vu_s(o, "}"); return 0;
    case 15: if (!bs_take(b, 4)) return -1; vu_s(o, "{\"$code\":"); if (bs_str(b, o)) return -1; vu_s(o, ",\"$scope\":"); if (bs_json(b, 0, deep + 1, 0, o, NULL)) return -1; vu_s(o, "}"); return 0;
    case 16: if (!(p = bs_take(b, 4))) return -1; vu_f(o, "{\"$numberInt\":\"%d\"}", (int)box_g32(p)); return 0;
    case 17: if (!(p = bs_take(b, 8))) return -1; vu_f(o, "{\"$timestamp\":{\"t\":%u,\"i\":%u}}", box_g32(p + 4), box_g32(p)); return 0;
    case 18: if (!(p = bs_take(b, 8))) return -1; vu_f(o, "{\"$numberLong\":\"%lld\"}", (long long)box_g64(p)); return 0;
    case 19: if (!(p = bs_take(b, 16))) return -1; vu_s(o, "{\"$numberDecimal\":\""); bs_dec_text(box_g64(p), box_g64(p + 8), o); vu_s(o, "\"}"); return 0;
    case 255: vu_s(o, "{\"$minKey\":1}"); return 0;
    case 127: vu_s(o, "{\"$maxKey\":1}"); return 0;
    }
    return bs_no(b, "a value of a kind that is not known here");
}
static int bs_json(Bs *b, int arr, int deep, uint64_t skip_id, WJBuf *o, WJBuf *id) {      /* skip_id: the field _id goes to id */
    uint64_t from = b->at; const uint8_t *p = bs_take(b, 4);
    if (!p || deep > BS_DEEP) return bs_no(b, "documents inside documents, too many");
    uint32_t n = box_g32(p), k = 0;
    if (n < 5 || n > b->n - from) return bs_no(b, "a wrong length");
    vu_s(o, arr ? "[" : "{");
    for (;;) {
        if (!(p = bs_take(b, 1))) return -1;
        int t = *p;
        if (!t) break;
        WJBuf *to = o;
        if (skip_id && !id->n && b->n - b->at > 4 && !memcmp(b->p + b->at, "_id", 4)) { b->at += 4; to = id; }
        else {
            if (k++) vu_s(o, ",");
            if (arr) { const uint8_t *e = (const uint8_t *)memchr(b->p + b->at, 0, (size_t)(b->n - b->at)); if (!e) return bs_no(b, "a name without an end"); b->at = (uint64_t)(e - b->p) + 1; }
            else { if (bs_cstr(b, o)) return -1; vu_s(o, ":"); }
        }
        if (bs_value(b, t, deep, to)) return -1;
    }
    if (b->at != from + n) return bs_no(b, "a wrong length");
    vu_s(o, arr ? "]" : "}");
    return 0;
}
int vdb_bson_to_json(const void *p, uint64_t n, WJBuf *o, char *err, size_t errlen) {
    VU_ERR;
    if (!p || !o) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    Bs b = {(const uint8_t *)p, n, 0, NULL};
    WJBuf t = {0};
    int bad = bs_json(&b, 0, 0, 0, &t, NULL) || b.at != n;
    if (!bad) wjb_put(o, t.p, t.n);
    free(t.p);
    return bad ? vu_fail(err, errlen, VU_E_DATA, "this is no BSON document: %s", b.why ? b.why : "there is more behind it") : VU_OK;
}

/* ---- Extended JSON -> BSON */
static inline void box_p32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static inline void box_p64(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }
static void bs_p32(WJBuf *o, uint32_t v) { uint8_t b[4]; box_p32(b, v); wjb_put(o, b, 4); }
static void bs_p64(WJBuf *o, uint64_t v) { uint8_t b[8]; box_p64(b, v); wjb_put(o, b, 8); }
static int bs_text(const WJDoc *d, int64_t x, const uint8_t **p, uint64_t *n) { if (x < 0 || d->node[x].t != WJ_STR) return -1; *p = d->text + d->node[x].v.s.a; *n = d->node[x].v.s.b; return 0; }
static int bs_put_str(const WJDoc *d, int64_t x, WJBuf *o) { const uint8_t *p; uint64_t n; if (bs_text(d, x, &p, &n) || n > INT32_MAX - 1) return -1; bs_p32(o, (uint32_t)n + 1); wjb_put(o, p, n); wjb_put(o, "", 1); return 0; }
static int bs_put_cstr(const WJDoc *d, int64_t x, WJBuf *o) { const uint8_t *p; uint64_t n; if (bs_text(d, x, &p, &n) || memchr(p, 0, (size_t)n)) return -1; wjb_put(o, p, n); wjb_put(o, "", 1); return 0; }
static int bs_put_oid(const WJDoc *d, int64_t x, WJBuf *o) { const uint8_t *p; uint64_t n; return bs_text(d, x, &p, &n) || n != 24 ? -1 : cv_unhex(p, n, o); }
static int bs_doc(const WJDoc *d, uint64_t x, int deep, const WJDoc *idd, int64_t id, WJBuf *o);
/* the value behind o; its type, or -1 */
static int bs_put(const WJDoc *d, uint64_t x, int deep, WJBuf *o) {
    const WJNode *q = &d->node[x];
    const uint8_t *p; uint64_t n; int64_t i = 0, y; double f;
    if (deep > BS_DEEP) return -1;
    switch (q->t) {
    case WJ_NULL: return 10;
    case WJ_TRUE: case WJ_FALSE: wjb_put(o, q->t == WJ_TRUE ? "\1" : "\0", 1); return 8;
    case WJ_INT: if (q->v.i >= INT32_MIN && q->v.i <= INT32_MAX) { bs_p32(o, (uint32_t)(int32_t)q->v.i); return 16; } bs_p64(o, (uint64_t)q->v.i); return 18;
    case WJ_FLOAT: { uint64_t u; f = q->v.f; memcpy(&u, &f, 8); bs_p64(o, u); return 1; }
    case WJ_BIG: { uint64_t lo, hi; if (bs_dec_parse(d->text + q->v.s.a, q->v.s.b, &lo, &hi)) return -1; bs_p64(o, lo); bs_p64(o, hi); return 19; }
    case WJ_STR: return bs_put_str(d, (int64_t)x, o) ? -1 : 2;
    case WJ_ARR: {
        uint64_t at = o->n, c = x + 1; char name[16];
        bs_p32(o, 0);
        for (uint32_t k = 0; k < q->n; k++, c = wj_next(d, c)) {
            uint64_t ty = o->n;
            wjb_put(o, "", 1);
            snprintf(name, sizeof name, "%u", k); wjb_put(o, name, strlen(name) + 1);
            int t = bs_put(d, c, deep + 1, o);
            if (t < 0) return -1;
            o->p[ty] = (uint8_t)t;
        }
        wjb_put(o, "", 1);
        if (o->n - at > INT32_MAX) return -1;
        box_p32(o->p + at, (uint32_t)(o->n - at));
        return 4;
    }
    default: break;
    }
    if (q->n == 1 || q->n == 2) {                                    /* {"$..": ..}: a type that JSON does not have */
        int64_t s = (int64_t)x;
        if (q->n == 1) {
            if (!bs_text(d, ov_get(d, s, "$numberInt"), &p, &n)) { if (!as_int(p, n, &i) || i < INT32_MIN || i > INT32_MAX) return -1; bs_p32(o, (uint32_t)(int32_t)i); return 16; }
            if (!bs_text(d, ov_get(d, s, "$numberLong"), &p, &n)) { if (!as_int(p, n, &i)) return -1; bs_p64(o, (uint64_t)i); return 18; }
            if (!bs_text(d, ov_get(d, s, "$numberDouble"), &p, &n)) {
                uint64_t u;
                f = 0;
                if (ieq(p, n, "nan")) f = NAN; else if (ieq(p, n, "infinity")) f = INFINITY; else if (ieq(p, n, "-infinity")) f = -INFINITY; else if (!as_float(p, n, &f)) return -1;
                memcpy(&u, &f, 8); bs_p64(o, u);
                return 1;
            }
            if (!bs_text(d, ov_get(d, s, "$numberDecimal"), &p, &n)) { uint64_t lo, hi; if (bs_dec_parse(p, n, &lo, &hi)) return -1; bs_p64(o, lo); bs_p64(o, hi); return 19; }
            if ((y = ov_get(d, s, "$oid")) >= 0) return bs_put_oid(d, y, o) ? -1 : 7;
            if ((y = ov_get(d, s, "$date")) >= 0) {
                int ok = 0; const uint8_t *z; uint64_t m;
                if (d->node[y].t == WJ_INT) { bs_p64(o, (uint64_t)d->node[y].v.i); return 9; }
                if (!bs_text(d, ov_get(d, y, "$numberLong"), &z, &m)) { if (!as_int(z, m, &i)) return -1; bs_p64(o, (uint64_t)i); return 9; }
                if (bs_text(d, y, &z, &m)) return -1;                /* 2024-05-01T10:00:00.5Z, or with +01:00 */
                WJBuf t = {0};
                if (!cv_utc(z, m, 7, &t)) i = w5_parse_datetime(t.p, t.n, 7, &ok);
                free(t.p);
                if (!ok) return -1;
                bs_p64(o, (uint64_t)i);
                return 9;
            }
            if ((y = ov_get(d, s, "$regularExpression")) >= 0) return bs_put_cstr(d, ov_get(d, y, "pattern"), o) || bs_put_cstr(d, ov_get(d, y, "options"), o) ? -1 : 11;
            if ((y = ov_get(d, s, "$dbPointer")) >= 0) return bs_put_str(d, ov_get(d, y, "$ref"), o) || bs_put_oid(d, ov_get(d, ov_get(d, y, "$id"), "$oid"), o) ? -1 : 12;
            if ((y = ov_get(d, s, "$timestamp")) >= 0) { int64_t t = vj_int(d, y, "t", -1); i = vj_int(d, y, "i", -1); if (t < 0 || i < 0 || t > UINT32_MAX || i > UINT32_MAX) return -1; bs_p32(o, (uint32_t)i); bs_p32(o, (uint32_t)t); return 17; }
            if ((y = ov_get(d, s, "$symbol")) >= 0) return bs_put_str(d, y, o) ? -1 : 14;
            if ((y = ov_get(d, s, "$code")) >= 0) return bs_put_str(d, y, o) ? -1 : 13;
            if (ov_get(d, s, "$undefined") >= 0) return 6;
            if (ov_get(d, s, "$minKey") >= 0) return 255;
            if (ov_get(d, s, "$maxKey") >= 0) return 127;
        }
        if ((y = ov_get(d, s, "$binary")) >= 0) {                    /* also the older {"$binary":"..","$type":"00"} */
            int old = d->node[y].t == WJ_STR; const uint8_t *z; uint64_t m; int64_t sub = 0;
            WJBuf t = {0};
            if (bs_text(d, old ? y : ov_get(d, y, "base64"), &p, &n) || bs_text(d, old ? ov_get(d, s, "$type") : ov_get(d, y, "subType"), &z, &m) || !m || m > 2 || cv_unb64(p, n, &t)) { free(t.p); return -1; }
            for (uint64_t k = 0; k < m; k++) { if (!isxdigit(z[k])) { free(t.p); return -1; } sub = sub << 4 | hexv(z[k]); }
            if (t.n > INT32_MAX - 4) { free(t.p); return -1; }
            uint8_t sb = (uint8_t)sub;
            bs_p32(o, (uint32_t)t.n + (sub == 2 ? 4 : 0)); wjb_put(o, &sb, 1); if (sub == 2) bs_p32(o, (uint32_t)t.n); wjb_put(o, t.p, t.n);
            free(t.p);
            return 5;
        }
        if (q->n == 2 && (y = ov_get(d, s, "$code")) >= 0 && (i = ov_get(d, s, "$scope")) >= 0) {
            uint64_t at = o->n;
            bs_p32(o, 0);
            if (bs_put_str(d, y, o) || d->node[i].t != WJ_OBJ || bs_doc(d, (uint64_t)i, deep + 1, NULL, -1, o)) return -1;
            box_p32(o->p + at, (uint32_t)(o->n - at));
            return 15;
        }
    }
    return bs_doc(d, x, deep, NULL, -1, o) ? -1 : 3;
}
static int bs_doc(const WJDoc *d, uint64_t x, int deep, const WJDoc *idd, int64_t id, WJBuf *o) {      /* id: goes first, as _id */
    uint64_t at = o->n, *kk, *vv; int rc = 0;
    bs_p32(o, 0);
    if (id >= 0) { uint64_t ty = o->n; wjb_put(o, "\0_id", 5); int t = bs_put(idd, (uint64_t)id, deep + 1, o); if (t < 0) return -1; o->p[ty] = (uint8_t)t; }
    uint32_t n = wj_items(d, x, &kk, &vv);
    for (uint32_t k = 0; k < n && !rc; k++) {
        uint64_t ty = o->n;
        wjb_put(o, "", 1);
        int t = bs_put_cstr(d, (int64_t)kk[k], o) ? -1 : bs_put(d, vv[k], deep + 1, o);
        if (t < 0) rc = -1; else o->p[ty] = (uint8_t)t;
    }
    free(kk); free(vv);
    wjb_put(o, "", 1);
    if (o->n - at > INT32_MAX) rc = -1;
    if (!rc) box_p32(o->p + at, (uint32_t)(o->n - at));
    return rc;
}
int vdb_json_to_bson(const char *json, uint64_t n, WJBuf *o, char *err, size_t errlen) {
    VU_ERR;
    if (!json || !o) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    WJDoc d; wj_init(&d);
    WJBuf t = {0};
    int64_t x = wj_parse(&d, (const uint8_t *)json, n);
    int rc = x < 0 || d.node[x].t != WJ_OBJ ? vu_fail(err, errlen, VU_E_DATA, "this is no JSON object") : bs_doc(&d, (uint64_t)x, 0, NULL, -1, &t) ? vu_fail(err, errlen, VU_E_DATA, "this document has a value that BSON cannot hold") : VU_OK;
    if (!rc) wjb_put(o, t.p, t.n);
    free(t.p); wj_free(&d);
    return rc;
}

/* ================================================================ 2. reading collections */

static CvTab *mg_tab(Cv *c, const char *name) {
    if (c->pass != 1) return cv_tab(c, name);
    CvTab *t = cv_new_tab(c, name);
    if (!t) return NULL;
    t->form = VDB_NOSQL;
    CvCol *k = cv_new_col(t, "_id", "text", 0);
    k->as = v9_strdup("extjson"); k->not_null = 1;                   /* the JSON of the value: "5" and 5 are two keys */
    cv_new_col(t, "doc", "json", 0);
    vu_s(&t->key, "[\"_id\"]");
    return t;
}
static int mg_row(Cv *c, CvTab *t, const WJBuf *id, const WJBuf *doc) {
    if (t->skip) { t->rows += c->pass == 1; return VU_OK; }
    int rc = cv_cell(c, t, &t->c[0], id->n ? CV_TEXT : CV_NULL, id->p, id->n);
    if (c->pass == 1 && !id->n && !t->c[0].nulled++) t->c[0].first_null = t->rows;
    if (!rc) rc = cv_cell(c, t, &t->c[1], CV_TEXT, doc->p, doc->n);
    return rc ? rc : cv_row_done(c, t);
}
static int mg_bson(Cv *c, const char *path, const char *name) {
    CvIn in;
    int rc = cv_open(&in, path, c->err, c->errlen);
    if (rc) return rc;
    CvTab *t = mg_tab(c, name);
    WJBuf b = {0}, doc = {0}, id = {0};
    if (!t) rc = VU_E_DATA;
    while (!rc && cv_peek(&in, 0) >= 0) {
        uint8_t h[4];
        uint64_t row = c->pass == 1 ? t->rows : t->again;
        b.n = doc.n = id.n = 0;
        if (cv_read(&in, h, 4)) { rc = CV_NO(VU_E_CORRUPT, "%s: it ends inside document %llu", path, VU_U(row)); break; }
        uint32_t n = box_g32(h);
        if (n < 5 || n > (64u << 20)) { rc = CV_NO(VU_E_CORRUPT, "%s: document %llu has a wrong length", path, VU_U(row)); break; }
        wjb_put(&b, h, 4);
        while (b.n < n) {                                            /* in pieces, so that a wrong length takes no memory */
            if (cv_peek(&in, 0) < 0) break;
            uint64_t k = in.n - in.at < n - b.n ? in.n - in.at : n - b.n;
            wjb_put(&b, in.p + in.at, k); in.at += k; in.total += k;
        }
        Bs s = {b.p, b.n, 0, NULL};
        if (b.n < n) rc = CV_NO(VU_E_CORRUPT, "%s: it ends inside document %llu", path, VU_U(row));
        else if (bs_json(&s, 0, 0, 1, &doc, &id)) rc = CV_NO(VU_E_DATA, "%s: document %llu: %s", path, VU_U(row), s.why ? s.why : "it cannot be read");
        else rc = mg_row(c, t, &id, &doc);
    }
    if (!rc && in.bad) rc = CV_NO(VU_E_CORRUPT, "%s: the compressed dump is damaged or cut short", path);
    free(b.p); free(doc.p); free(id.p);
    cv_close(&in);
    return rc;
}
static int mg_json(Cv *c, const char *path, const char *name) {      /* mongoexport: one document per line, or all of them in a list */
    CvIn in;
    int rc = cv_open(&in, path, c->err, c->errlen), ch;
    if (rc) return rc;
    CvTab *t = mg_tab(c, name);
    WJBuf b = {0}, doc = {0}, id = {0};
    if (!t) rc = VU_E_DATA;
    int bom = cv_peek(&in, 0) == 0xEF && cv_peek(&in, 1) == 0xBB && cv_peek(&in, 2) == 0xBF;
    for (int k = 0; k < 3 * bom; k++) cv_get(&in);
    while (!rc) {
        while ((ch = cv_peek(&in, 0)) >= 0 && (isspace(ch) || ch == ',' || ch == '[' || ch == ']')) cv_get(&in);
        if (ch < 0) break;
        uint64_t row = c->pass == 1 ? t->rows : t->again;
        int deep = 0, str = 0;
        b.n = doc.n = id.n = 0;
        while ((ch = cv_get(&in)) >= 0) {                            /* one object, as far as its brackets go */
            uint8_t x = (uint8_t)ch;
            wjb_put(&b, &x, 1);
            if (b.n > c->max_value) { rc = CV_NO(VU_E_LIMIT, "%s: document %llu has more than %llu bytes", path, VU_U(row), VU_U(c->max_value)); break; }
            if (str) { if (ch == '\\') { if ((ch = cv_get(&in)) < 0) break; x = (uint8_t)ch; wjb_put(&b, &x, 1); } else if (ch == '"') str = 0; continue; }
            if (ch == '"') str = 1; else if (ch == '{' || ch == '[') deep++; else if ((ch == '}' || ch == ']') && --deep <= 0) break;
            if (!deep) break;
        }
        if (rc) break;
        WJDoc d; wj_init(&d);
        int64_t x = wj_parse(&d, b.p, b.n), i = ov_get(&d, x, "_id");
        if (x < 0 || d.node[x].t != WJ_OBJ) rc = CV_NO(VU_E_DATA, "%s: document %llu is no JSON object", path, VU_U(row));
        else {
            uint64_t *kk, *vv; uint32_t n = wj_items(&d, (uint64_t)x, &kk, &vv), had = 0;
            if (i >= 0) wj_dump(&d, (uint64_t)i, 0, &id);
            vu_s(&doc, "{");
            for (uint32_t k = 0; k < n; k++) { if ((int64_t)vv[k] == i) continue; if (had++) vu_s(&doc, ","); wj_dump(&d, kk[k], 0, &doc); vu_s(&doc, ":"); wj_dump(&d, vv[k], 0, &doc); }
            vu_s(&doc, "}");
            free(kk); free(vv);
            rc = mg_row(c, t, &id, &doc);
        }
        wj_free(&d);
    }
    if (!rc && in.bad) rc = CV_NO(VU_E_CORRUPT, "%s: the compressed dump is damaged or cut short", path);
    free(b.p); free(doc.p); free(id.p);
    cv_close(&in);
    return rc;
}
static int mg_ends(const char *s, const char *e) { size_t a = strlen(s), b = strlen(e); return a > b && !strcmp(s + a - b, e); }
static char *mg_plain(const char *file) {                            /* orders%2F2024.bson.gz -> orders/2024; NULL: no such file */
    size_t n = strlen(file);
    if (mg_ends(file, ".gz")) n -= 3;
    if (n < 6 || strncmp(file + n - 5, ".bson", 5)) return NULL;
    n -= 5;
    char *o = (char *)edit_xmalloc(n + 1); size_t m = 0;
    for (size_t k = 0; k < n; k++) { if (file[k] == '%' && k + 2 < n && isxdigit((uint8_t)file[k + 1]) && isxdigit((uint8_t)file[k + 2])) { o[m++] = (char)(hexv((uint8_t)file[k + 1]) << 4 | hexv((uint8_t)file[k + 2])); k += 2; } else o[m++] = file[k]; }
    o[m] = 0;
    return o;
}
static void mg_meta(Cv *c, CvTab *t, const char *dir, const char *file) {      /* <name>.metadata.json: options and indexes */
    size_t n = strlen(file) - (mg_ends(file, ".gz") ? 3 : 0) - 5;
    char *stem = vu_dup(file, n), *m = vu_join(stem, ".metadata.json"), *p = vu_path(dir, m), *z = vu_join(p, ".gz"), e[200];
    V9Stat st; CvIn in; WJBuf b = {0};
    const char *use = !v9_stat(p, &st) ? p : !v9_stat(z, &st) ? z : NULL;
    if (use && !cv_open(&in, use, e, sizeof e)) {
        int ch;
        while (b.n < (16u << 20) && (ch = cv_get(&in)) >= 0) { uint8_t x = (uint8_t)ch; wjb_put(&b, &x, 1); }
        cv_close(&in);
        WJDoc d; wj_init(&d);
        int64_t x = b.n ? wj_parse(&d, b.p, b.n) : -1, ix = ov_get(&d, x, "indexes");
        if (x >= 0) { vu_s(&t->note, "\"metadata\":"); wj_dump(&d, (uint64_t)x, 0, &t->note); }
        else cv_lost(t, "the metadata file cannot be read", use, strlen(use));
        if (ix >= 0 && d.node[ix].t == WJ_ARR) {
            uint64_t k = (uint64_t)ix + 1;
            for (uint32_t q = 0; q < d.node[ix].n; q++, k = wj_next(&d, k)) {
                if (ov_is(&d, ov_get(&d, (int64_t)k, "name"), "_id_")) continue;
                WJBuf o = {0};
                int64_t u = ov_get(&d, (int64_t)k, "unique");
                wj_dump(&d, k, 0, &o);
                if (t->index.n) vu_s(&t->index, ",");               /* the commands of MongoDB keep to the unique ones; the others are only known by name */
                wjb_put(&t->index, o.p, o.n);
                if (u < 0 || d.node[u].t != WJ_TRUE) cv_lost(t, "an index: it is known by name, but not built", (const char *)o.p, o.n);
                free(o.p);
            }
        }
        wj_free(&d);
    }
    (void)c;
    free(b.p); free(stem); free(m); free(p); free(z);
}
static int mg_folder(Cv *c, const char *dir, const char *db, int top, uint32_t *found) {
    char **f; uint32_t n;
    int rc = vu_names(dir, &f, &n, c->err, c->errlen);
    if (rc) return rc;
    for (uint32_t k = 0; k < n && !rc; k++) {
        char *p = vu_path(dir, f[k]), *name = mg_plain(f[k]);
        if (name && !(top && !strcmp(name, "oplog"))) {
            ++*found;
            cv_db(c, db);
            int sys = !strncmp(name, "system.", 7);                  /* users, roles, views: not data of the application */
            if (sys && !(c->o->ntables && cv_wanted(c, name))) { if (c->pass == 1) { c->nother++; vu_f(&c->other, "-- collection %s: a part of the server, left out\n", name); } }
            else {
                rc = mg_bson(c, p, name);
                CvTab *t = rc ? NULL : cv_tab(c, name);
                if (t && c->pass == 1 && !t->skip) mg_meta(c, t, dir, f[k]);
            }
        } else if (name && c->pass == 1) { c->nother++; vu_s(&c->other, "-- oplog.bson: changes made while the dump ran, left out\n"); }
        else if (!name && top) {
            char **g, e[200]; uint32_t m;
            if (!vu_names(p, &g, &m, e, sizeof e)) {                 /* a folder: a database */
                for (uint32_t q = 0; q < m; q++) free(g[q]);
                free(g);
                int own = !strcmp(f[k], "admin") || !strcmp(f[k], "config") || !strcmp(f[k], "local");
                if (own && !c->o->ntables) { if (c->pass == 1) { c->nother++; vu_f(&c->other, "-- database %s: a part of the server, left out\n", f[k]); } }
                else rc = mg_folder(c, p, f[k], 0, found);
            }
        }
        free(p); free(name);
    }
    for (uint32_t k = 0; k < n; k++) free(f[k]);
    free(f);
    return rc;
}
static int mg_pass(Cv *c, const char *path) {
    char **f, e[200]; uint32_t n, found = 0;
    if (!vu_names(path, &f, &n, e, sizeof e)) {
        for (uint32_t k = 0; k < n; k++) free(f[k]);
        free(f);
        int rc = mg_folder(c, path, c->deflt, 1, &found);
        return rc ? rc : found ? VU_OK : CV_NO(VU_E_UNSUPPORTED, "%s: this folder holds no .bson files of mongodump", path);
    }
    const char *a = strrchr(path, '/');
    a = a ? a + 1 : path;
    char *name = mg_plain(a);
    int rc, bson = name != NULL;
    if (!name) { char *x = mg_ends(a, ".gz") || mg_ends(a, ".zst") ? vd_stem(a) : v9_strdup(a); name = vd_stem(x); free(x); }
    cv_db(c, c->deflt);
    rc = bson ? mg_bson(c, path, name) : mg_json(c, path, name);
    if (!rc && bson && c->pass == 1) { char *d = vu_dir_of(path); CvTab *t = cv_tab(c, name); if (t && !t->skip) mg_meta(c, t, d, a); free(d); }
    free(name);
    return rc;
}

/* ================================================================ 3. Redis */

enum { RD_NONE, RD_STRING, RD_LIST, RD_SET, RD_ZSET, RD_HASH, RD_STREAM };
static const char *const rd_word[] = {"none", "string", "list", "set", "zset", "hash", "stream"};
typedef struct { WJBuf a, b; double s; int dead; } RdItem;            /* a: member, field, id; b: value; s: score */
typedef struct { WJBuf key, str; int db, type; int64_t exp; RdItem *it; uint64_t from, n, cap, live; W5Map m; } RdKey;      /* exp: ms, or INT64_MIN. m: member -> item, for sets, sorted sets and hashes */
typedef struct { Cv *c; RdKey *k; uint64_t nk, kcap; W5Map names; int db, multi; int64_t now; WJBuf *arg; uint32_t argc, acap; uint64_t ncmd, expired; } Rd;
#define RD_NO(code, ...) vu_fail(r->c->err, r->c->errlen, (code), __VA_ARGS__)

static void rd_clear(RdKey *k) {
    for (uint64_t q = 0; q < k->n; q++) { free(k->it[k->from + q].a.p); free(k->it[k->from + q].b.p); }
    free(k->it); free(k->str.p); w5map_free(&k->m);
    memset(&k->str, 0, sizeof k->str);
    k->it = NULL; k->from = k->n = k->cap = k->live = 0; k->type = RD_NONE; k->exp = INT64_MIN;
}
static void rd_free(Rd *r) {
    for (uint64_t k = 0; k < r->nk; k++) { rd_clear(&r->k[k]); free(r->k[k].key.p); }
    for (uint32_t k = 0; k < r->acap; k++) free(r->arg[k].p);
    free(r->k); free(r->arg); w5map_free(&r->names);
}
static RdKey *rd_key(Rd *r, const WJBuf *name, int make) {           /* the pointer lasts until the next key is made */
    WJBuf t = {0}; int added = 0;
    bs_p32(&t, (uint32_t)r->db); wjb_put(&t, name->p, name->n);
    int64_t at = make ? (int64_t)w5map_put(&r->names, t.p, t.n, &added) : w5map_get(&r->names, t.p, t.n);
    free(t.p);
    if (at < 0) return NULL;
    if (added) {
        if (r->nk == r->kcap) r->k = (RdKey *)conv_xrealloc(r->k, (size_t)(r->kcap = r->kcap * 2 + 256) * sizeof *r->k);
        RdKey *k = &r->k[r->nk++];
        memset(k, 0, sizeof *k);
        wjb_put(&k->key, name->p, name->n); k->db = r->db; k->exp = INT64_MIN;
    }
    return &r->k[at];
}
static RdKey *rd_typed(Rd *r, const WJBuf *name, int type) {         /* made when it is not there; NULL: it is of another type */
    RdKey *k = rd_key(r, name, 1);
    if (k->type == RD_NONE) { rd_clear(k); k->type = type; if (type >= RD_SET && type <= RD_HASH) w5map_init(&k->m); }
    return k->type == type ? k : NULL;
}
static void rd_set(WJBuf *to, const WJBuf *v) { to->n = 0; wjb_put(to, v->p, v->n); }
static RdItem *rd_push(RdKey *k, int left) {
    if (left && !k->from) {                                          /* room in front, as much as there is behind */
        uint64_t gap = k->n + 8;
        RdItem *n = (RdItem *)edit_xmalloc((size_t)(gap + k->n + 8) * sizeof *n);
        if (k->n) memcpy(n + gap, k->it, (size_t)k->n * sizeof *n);
        free(k->it); k->it = n; k->from = gap; k->cap = gap + k->n + 8;
    }
    if (!left && k->from + k->n == k->cap) k->it = (RdItem *)conv_xrealloc(k->it, (size_t)(k->cap = k->cap * 2 + 8) * sizeof *k->it);
    RdItem *i = left ? &k->it[--k->from] : &k->it[k->from + k->n];
    memset(i, 0, sizeof *i);
    k->n++; k->live++;
    return i;
}
static RdItem *rd_member(RdKey *k, const WJBuf *m, int make, int *is_new) {
    int added = 0;
    int64_t at = make ? (int64_t)w5map_put(&k->m, m->p, m->n, &added) : w5map_get(&k->m, m->p, m->n);
    if (is_new) *is_new = 0;
    if (at < 0) return NULL;
    if (added) { RdItem *i = rd_push(k, 0); rd_set(&i->a, m); if (is_new) *is_new = 1; return i; }
    RdItem *i = &k->it[k->from + (uint64_t)at];
    if (!i->dead) return i;
    if (!make) return NULL;
    i->dead = 0; i->s = 0; i->b.n = 0; k->live++;
    if (is_new) *is_new = 1;
    return i;
}
static void rd_out(RdKey *k, RdItem *i) { i->dead = 1; if (!--k->live) rd_clear(k); }
static void rd_cut(RdKey *k, uint64_t at, uint64_t n) {              /* items at .. at + n of a list or stream */
    RdItem *i = k->it + k->from + at;
    for (uint64_t q = 0; q < n; q++) { free(i[q].a.p); free(i[q].b.p); }
    if (!at) k->from += n; else memmove(i, i + n, (size_t)(k->n - at - n) * sizeof *i);
    k->n -= n; k->live -= n;
    if (!k->n) rd_clear(k);
}
static int rd_num(const WJBuf *a, int64_t *v) { return as_int(a->p, a->n, v); }
static int rd_score(const WJBuf *a, double *v) { if (ieq(a->p, a->n, "inf") || ieq(a->p, a->n, "+inf")) { *v = INFINITY; return 1; } if (ieq(a->p, a->n, "-inf")) { *v = -INFINITY; return 1; } return as_float(a->p, a->n, v); }
static void rd_lost(Rd *r, const char *what) {
    Cv *c = r->c;
    if (c->pass != 1) return;
    c->nother++;
    vu_s(&c->other, "-- "); vu_s(&c->other, what); vu_s(&c->other, ":");
    for (uint32_t k = 0; k < r->argc && k < 6; k++) { vu_s(&c->other, " "); uint64_t n = r->arg[k].n > 60 ? 60 : r->arg[k].n; if (wj_utf8(r->arg[k].p, n)) wj_quote(r->arg[k].p, n, 0, &c->other); else vu_s(&c->other, "?"); }
    vu_s(&c->other, "\n");
}
/* one command, as the server wrote it down after it had worked */
static int rd_run(Rd *r) {
    WJBuf *a = r->arg; uint32_t n = r->argc;
    char w[24];
    RdKey *k = NULL; int64_t v = 0, z = 0; double f;
    if (a[0].n >= sizeof w) goto unknown;
    for (uint64_t q = 0; q < a[0].n; q++) w[q] = (char)tolower(a[0].p[q]);
    w[a[0].n] = 0;
#define IS(x) (!strcmp(w, x))
#define WRONG goto wrong
#define TYPED(t) do { if (n < 2 || !(k = rd_typed(r, &a[1], (t)))) WRONG; } while (0)
    if (IS("select")) { if (n != 2 || !rd_num(&a[1], &v) || v < 0 || v > 1 << 20) WRONG; r->db = (int)v; return VU_OK; }
    if (IS("multi")) { r->multi = 1; return VU_OK; }
    if (IS("exec")) { r->multi = 0; return VU_OK; }
    if (IS("ping") || IS("replconf") || IS("publish") || IS("spublish")) return VU_OK;
    if (IS("flushall") || IS("flushdb")) { for (uint64_t q = 0; q < r->nk; q++) if (IS("flushall") || r->k[q].db == r->db) rd_clear(&r->k[q]); return VU_OK; }
    if (IS("set") || IS("setnx") || IS("getset")) {
        if (n < 3) WRONG;
        int keep = 0; int64_t exp = INT64_MIN;
        for (uint32_t q = 3; q < n; q++) {
            int px = ieq(a[q].p, a[q].n, "px"), ex = ieq(a[q].p, a[q].n, "ex"), pat = ieq(a[q].p, a[q].n, "pxat"), eat = ieq(a[q].p, a[q].n, "exat");
            if (ieq(a[q].p, a[q].n, "keepttl")) keep = 1;
            if (!(px || ex || pat || eat)) continue;
            if (++q >= n || !rd_num(&a[q], &v) || v < 0 || v > INT64_MAX / 2000) WRONG;
            if (ex || eat) v *= 1000;
            if (px || ex) { if (!r->now) { rd_lost(r, "an expiry counted from a moment that the file does not say"); continue; } v += r->now; }
            exp = v;
        }
        k = rd_key(r, &a[1], 1);
        if (keep) exp = k->exp;
        rd_clear(k); k->type = RD_STRING; k->exp = exp; rd_set(&k->str, &a[2]);
        return VU_OK;
    }
    if (IS("setex") || IS("psetex")) {
        if (n != 4 || !rd_num(&a[2], &v) || v < 0 || v > INT64_MAX / 2000) WRONG;
        k = rd_key(r, &a[1], 1); rd_clear(k); k->type = RD_STRING; rd_set(&k->str, &a[3]);
        if (r->now) k->exp = r->now + v * (IS("setex") ? 1000 : 1); else rd_lost(r, "an expiry counted from a moment that the file does not say");
        return VU_OK;
    }
    if (IS("mset") || IS("msetnx")) { if (n < 3 || n % 2 == 0) WRONG; for (uint32_t q = 1; q < n; q += 2) { k = rd_key(r, &a[q], 1); rd_clear(k); k->type = RD_STRING; rd_set(&k->str, &a[q + 1]); } return VU_OK; }
    if (IS("append")) { if (n != 3) WRONG; TYPED(RD_STRING); if (k->str.n + a[2].n > r->c->max_value) WRONG; wjb_put(&k->str, a[2].p, a[2].n); return VU_OK; }
    if (IS("setrange")) {
        if (n != 4 || !rd_num(&a[2], &v) || v < 0 || (uint64_t)v > r->c->max_value - a[3].n) WRONG;
        if (!a[3].n) return VU_OK;
        TYPED(RD_STRING);
        while (k->str.n < (uint64_t)v + a[3].n) { static const uint8_t zero[256]; uint64_t m = (uint64_t)v + a[3].n - k->str.n; wjb_put(&k->str, zero, m > 256 ? 256 : m); }
        memcpy(k->str.p + v, a[3].p, (size_t)a[3].n);
        return VU_OK;
    }
    if (IS("incr") || IS("decr") || IS("incrby") || IS("decrby")) {
        z = 1;
        if (n != (w[4] ? 3u : 2u) || (n == 3 && !rd_num(&a[2], &z))) WRONG;
        TYPED(RD_STRING);
        if (k->str.n && !rd_num(&k->str, &v)) WRONG;
        if (w[0] == 'd' ? __builtin_sub_overflow(v, z, &v) : __builtin_add_overflow(v, z, &v)) WRONG;
        k->str.n = 0; vu_f(&k->str, "%lld", (long long)v);
        return VU_OK;
    }
    if (IS("del") || IS("unlink")) { for (uint32_t q = 1; q < n; q++) if ((k = rd_key(r, &a[q], 0))) rd_clear(k); return VU_OK; }
    if (IS("rename") || IS("renamenx")) {
        if (n != 3) WRONG;
        if (a[1].n == a[2].n && !memcmp(a[1].p, a[2].p, (size_t)a[1].n)) return VU_OK;
        RdKey *to = rd_key(r, &a[2], 1);
        if (!(k = rd_key(r, &a[1], 0)) || !k->type) WRONG;
        rd_clear(to);
        WJBuf name = to->key; int db = to->db;
        *to = *k; to->key = name; to->db = db;
        name = k->key; db = k->db;
        memset(k, 0, sizeof *k); k->key = name; k->db = db; k->exp = INT64_MIN;
        return VU_OK;
    }
    if (IS("persist") || IS("expire") || IS("pexpire") || IS("expireat") || IS("pexpireat")) {
        if (n < 2 || (!IS("persist") && (n < 3 || !rd_num(&a[2], &v) || v > INT64_MAX / 2000 || v < INT64_MIN / 2000))) WRONG;
        if (!(k = rd_key(r, &a[1], 0)) || !k->type) return VU_OK;
        if (IS("persist")) { k->exp = INT64_MIN; return VU_OK; }
        if (IS("expire") || IS("expireat")) v *= 1000;
        if (IS("expire") || IS("pexpire")) { if (!r->now) { rd_lost(r, "an expiry counted from a moment that the file does not say"); return VU_OK; } v += r->now; }
        k->exp = v;
        return VU_OK;
    }
    if (IS("hset") || IS("hmset") || IS("hsetnx")) { if (n < 4 || n % 2) WRONG; TYPED(RD_HASH); for (uint32_t q = 2; q < n; q += 2) rd_set(&rd_member(k, &a[q], 1, NULL)->b, &a[q + 1]); return VU_OK; }
    if (IS("hincrby")) {
        if (n != 4 || !rd_num(&a[3], &z)) WRONG;
        TYPED(RD_HASH);
        RdItem *i = rd_member(k, &a[2], 1, NULL);
        if ((i->b.n && !rd_num(&i->b, &v)) || __builtin_add_overflow(v, z, &v)) WRONG;
        i->b.n = 0; vu_f(&i->b, "%lld", (long long)v);
        return VU_OK;
    }
    if (IS("sadd")) { if (n < 3) WRONG; TYPED(RD_SET); for (uint32_t q = 2; q < n; q++) rd_member(k, &a[q], 1, NULL); return VU_OK; }
    if (IS("hdel") || IS("srem") || IS("zrem")) {
        int t = w[0] == 'h' ? RD_HASH : w[0] == 's' ? RD_SET : RD_ZSET;
        if (n < 3) WRONG;
        if (!(k = rd_key(r, &a[1], 0)) || !k->type) return VU_OK;
        if (k->type != t) WRONG;
        for (uint32_t q = 2; q < n && k->type == t; q++) { RdItem *i = rd_member(k, &a[q], 0, NULL); if (i) rd_out(k, i); }
        return VU_OK;
    }
    if (IS("smove")) {
        if (n != 4) WRONG;
        RdKey *to = rd_typed(r, &a[2], RD_SET);
        k = rd_key(r, &a[1], 0);
        RdItem *i = to && k && k->type == RD_SET ? rd_member(k, &a[3], 0, NULL) : NULL;
        if (!i) WRONG;
        if (k != to) { rd_member(to, &a[3], 1, NULL); rd_out(k, i); }
        return VU_OK;
    }
    if (IS("zadd") || IS("zincrby")) {
        int nx = 0, xx = 0, gt = 0, lt = 0, incr = IS("zincrby"); uint32_t q = 2;
        for (; !incr && q < n; q++) { if (ieq(a[q].p, a[q].n, "nx")) nx = 1; else if (ieq(a[q].p, a[q].n, "xx")) xx = 1; else if (ieq(a[q].p, a[q].n, "gt")) gt = 1; else if (ieq(a[q].p, a[q].n, "lt")) lt = 1; else if (!ieq(a[q].p, a[q].n, "ch") && !ieq(a[q].p, a[q].n, "incr")) break; else incr |= (a[q].p[0] | 32) == 'i'; }
        if (q >= n || (n - q) % 2) WRONG;
        TYPED(RD_ZSET);
        for (; q < n; q += 2) {
            int fresh;
            if (!rd_score(&a[q], &f)) WRONG;
            if (xx && !rd_member(k, &a[q + 1], 0, NULL)) continue;
            RdItem *i = rd_member(k, &a[q + 1], 1, &fresh);
            if (incr && !fresh) f += i->s;
            if (fresh || (!nx && (!gt || f > i->s) && (!lt || f < i->s))) i->s = f;
        }
        if (!k->live) rd_clear(k);
        return VU_OK;
    }
    if (IS("rpush") || IS("lpush") || IS("rpushx") || IS("lpushx")) { if (n < 3) WRONG; TYPED(RD_LIST); for (uint32_t q = 2; q < n; q++) rd_set(&rd_push(k, w[0] == 'l')->a, &a[q]); return VU_OK; }
    if (IS("lpop") || IS("rpop") || IS("lset") || IS("ltrim") || IS("lrem") || IS("linsert") || IS("rpoplpush") || IS("lmove")) {
        if (n < 2 || !(k = rd_key(r, &a[1], 0)) || k->type != RD_LIST) { if (IS("ltrim") || IS("lrem")) return VU_OK; WRONG; }
        if (IS("lpop") || IS("rpop")) { v = 1; if (n > 3 || (n == 3 && (!rd_num(&a[2], &v) || v < 0))) WRONG; if ((uint64_t)v > k->n) v = (int64_t)k->n; if (v) rd_cut(k, w[0] == 'l' ? 0 : k->n - (uint64_t)v, (uint64_t)v); return VU_OK; }
        if (IS("lset")) { if (n != 4 || !rd_num(&a[2], &v)) WRONG; if (v < 0) v += (int64_t)k->n; if (v < 0 || (uint64_t)v >= k->n) WRONG; rd_set(&k->it[k->from + (uint64_t)v].a, &a[3]); return VU_OK; }
        if (IS("ltrim")) {
            if (n != 4 || !rd_num(&a[2], &v) || !rd_num(&a[3], &z)) WRONG;
            int64_t m = (int64_t)k->n;
            if (v < 0) v = v + m < 0 ? 0 : v + m;
            if (z < 0) z += m;
            if (z >= m) z = m - 1;
            if (v > z) { rd_clear(k); return VU_OK; }
            if (z + 1 < m) rd_cut(k, (uint64_t)z + 1, (uint64_t)(m - z - 1));
            if (v) rd_cut(k, 0, (uint64_t)v);
            return VU_OK;
        }
        if (IS("lrem")) {
            if (n != 4 || !rd_num(&a[2], &v) || v == INT64_MIN) WRONG;
            uint64_t most = v ? (uint64_t)(v < 0 ? -v : v) : UINT64_MAX;
            for (uint64_t at = v < 0 ? k->n : 0; most && k->type == RD_LIST;) {
                if (v < 0 ? !at : at >= k->n) break;
                if (v < 0) at--;
                RdItem *i = &k->it[k->from + at];
                int same = i->a.n == a[3].n && !memcmp(i->a.p, a[3].p, (size_t)a[3].n);
                if (same) { rd_cut(k, at, 1); most--; } else if (v >= 0) at++;
            }
            return VU_OK;
        }
        if (IS("linsert")) {
            if (n != 5) WRONG;
            uint64_t at = 0;
            while (at < k->n && !(k->it[k->from + at].a.n == a[3].n && !memcmp(k->it[k->from + at].a.p, a[3].p, (size_t)a[3].n))) at++;
            if (at == k->n) return VU_OK;
            if (ieq(a[2].p, a[2].n, "after")) at++;
            rd_push(k, 0);
            RdItem *i = &k->it[k->from + at];
            memmove(i + 1, i, (size_t)(k->n - 1 - at) * sizeof *i);
            memset(i, 0, sizeof *i); rd_set(&i->a, &a[4]);
            return VU_OK;
        }
        int from_left = 0, to_left = 1;
        if (n != (IS("lmove") ? 5u : 3u)) WRONG;
        if (IS("lmove")) { from_left = ieq(a[3].p, a[3].n, "left"); to_left = ieq(a[4].p, a[4].n, "left"); }
        WJBuf item = {0};
        rd_set(&item, &k->it[k->from + (from_left ? 0 : k->n - 1)].a);
        int64_t exp = k->exp;
        rd_cut(k, from_left ? 0 : k->n - 1, 1);
        k = rd_typed(r, &a[2], RD_LIST);
        if (k && a[1].n == a[2].n && !memcmp(a[1].p, a[2].p, (size_t)a[1].n)) k->exp = exp;      /* one list turned round: it was never gone */
        if (k) rd_set(&rd_push(k, to_left)->a, &item);
        free(item.p);
        if (!k) WRONG;
        return VU_OK;
    }
    if (IS("xadd")) {
        uint32_t q = 2;
        int trim = 0;
        TYPED(RD_STREAM);
        for (; q < n; q++) {
            if (ieq(a[q].p, a[q].n, "nomkstream") || ieq(a[q].p, a[q].n, "keepref") || ieq(a[q].p, a[q].n, "delref") || ieq(a[q].p, a[q].n, "acked")) continue;
            if (ieq(a[q].p, a[q].n, "limit")) { q++; continue; }
            if (ieq(a[q].p, a[q].n, "maxlen") || ieq(a[q].p, a[q].n, "minid")) { if (q + 1 < n && ieq(a[q + 1].p, a[q + 1].n, "=")) q++; else if (q + 1 < n && ieq(a[q + 1].p, a[q + 1].n, "~")) WRONG; if (++q >= n || (a[q - 1].p[0] | 32) == 'i') WRONG; if (!rd_num(&a[q], &z) || z < 0) WRONG; trim = 1; continue; }
            break;
        }
        if (q >= n || (n - q) % 2 == 0 || (a[q].n && a[q].p[a[q].n - 1] == '*')) WRONG;
        RdItem *i = rd_push(k, 0);
        rd_set(&i->a, &a[q]);
        for (q++; q < n; q++) { bs_p64(&i->b, a[q].n); wjb_put(&i->b, a[q].p, a[q].n); }      /* fields and values, each behind its length */
        if (trim && k->n > (uint64_t)z) rd_cut(k, 0, k->n - (uint64_t)z);
        return VU_OK;
    }
    if (IS("xdel")) {
        if (n < 3 || !(k = rd_key(r, &a[1], 0)) || k->type != RD_STREAM) WRONG;
        for (uint32_t q = 2; q < n; q++) for (uint64_t at = 0; k->type && at < k->n; at++) if (k->it[k->from + at].a.n == a[q].n && !memcmp(k->it[k->from + at].a.p, a[q].p, (size_t)a[q].n)) { rd_cut(k, at, 1); break; }
        return VU_OK;
    }
    if (IS("xgroup") || IS("xsetid") || IS("xclaim") || IS("xack") || IS("xautoclaim") || IS("xreadgroup") || IS("function") || IS("script")) { rd_lost(r, "not carried over"); return VU_OK; }
unknown:
    return RD_NO(VU_E_UNSUPPORTED, "command %llu, '%.*s', is not known here. BGREWRITEAOF, with aof-use-rdb-preamble set to no, makes a file of simple commands", VU_U(r->ncmd), (int)(a[0].n > 30 ? 30 : a[0].n), a[0].p);
wrong:
    return RD_NO(VU_E_DATA, "command %llu, '%s', does not fit what came before it", VU_U(r->ncmd), w);
#undef IS
#undef WRONG
#undef TYPED
}
static int rd_line(CvIn *in, char sign, int64_t *v) {                /* *3\r\n */
    char b[24]; int n = 0, c = cv_get(in);
    if (c != sign) return -1;
    while ((c = cv_get(in)) >= 0 && c != '\r') { if (n == 23) return -1; b[n++] = (char)c; }
    return c != '\r' || cv_get(in) != '\n' || !n || !as_int((const uint8_t *)b, (uint64_t)n, v) ? -1 : 0;
}
static int rd_read(Rd *r, const char *path) {
    CvIn in;
    int rc = cv_open(&in, path, r->c->err, r->c->errlen);
    if (rc) return rc;
    while (!rc && cv_peek(&in, 0) >= 0) {
        int64_t n, m;
        r->ncmd++;
        if (cv_peek(&in, 0) == '#') {                                /* #TS:1700000000: when the next commands ran */
            char b[40]; int k = 0, c;
            while ((c = cv_get(&in)) >= 0 && c != '\n') if (k < 39 && c != '\r') b[k++] = (char)c;
            b[k] = 0;
            if (k > 4 && !strncmp(b, "#TS:", 4) && as_int((const uint8_t *)b + 4, (uint64_t)k - 4, &n) && n > 0 && n < INT64_MAX / 2000) r->now = n * 1000;
            r->ncmd--;
            continue;
        }
        if (rd_line(&in, '*', &n) || n < 1 || n > (64 << 20)) { rc = RD_NO(VU_E_CORRUPT, "%s: command %llu cannot be read (byte %llu)", path, VU_U(r->ncmd), VU_U(in.total)); break; }
        r->argc = 0;
        for (int64_t k = 0; k < n && !rc; k++) {
            if (r->argc == r->acap) { uint32_t c = r->acap * 2 + 16; r->arg = (WJBuf *)conv_xrealloc(r->arg, (size_t)c * sizeof *r->arg); memset(r->arg + r->acap, 0, (size_t)(c - r->acap) * sizeof *r->arg); r->acap = c; }
            WJBuf *a = &r->arg[r->argc++];
            a->n = 0;
            if (rd_line(&in, '$', &m) || m < 0) { rc = RD_NO(VU_E_CORRUPT, "%s: command %llu cannot be read (byte %llu)", path, VU_U(r->ncmd), VU_U(in.total)); break; }
            if ((uint64_t)m > r->c->max_value) { rc = RD_NO(VU_E_LIMIT, "%s: command %llu has a value of %lld bytes", path, VU_U(r->ncmd), (long long)m); break; }
            while (a->n < (uint64_t)m && cv_peek(&in, 0) >= 0) { uint64_t t = in.n - in.at < (uint64_t)m - a->n ? in.n - in.at : (uint64_t)m - a->n; wjb_put(a, in.p + in.at, t); in.at += t; in.total += t; }
            if (a->n < (uint64_t)m || cv_get(&in) != '\r' || cv_get(&in) != '\n') rc = RD_NO(VU_E_CORRUPT, "%s: it ends inside command %llu (redis-check-aof --fix cuts such a file)", path, VU_U(r->ncmd));
            wjb_put(a, "", 1); a->n--;                               /* never NULL */
        }
        if (!rc) rc = rd_run(r);
    }
    if (!rc && r->multi) rc = RD_NO(VU_E_CORRUPT, "%s: it ends inside a transaction (redis-check-aof --fix cuts such a file)", path);
    if (!rc && in.bad) rc = RD_NO(VU_E_CORRUPT, "%s: the compressed file is damaged or cut short", path);
    cv_close(&in);
    return rc;
}
static void rd_json(const uint8_t *p, uint64_t n, WJBuf *o) { if (wj_utf8(p, n)) { wj_quote(p, n, 0, o); return; } vu_s(o, "{\"$b64\":"); b64(p, n, o); vu_s(o, "}"); }
static void rd_value(const RdKey *k, WJBuf *o) {
    int first = 1, pairs = 0;
    if (k->type == RD_STRING) { rd_json(k->str.p ? k->str.p : (const uint8_t *)"", k->str.n, o); return; }
    if (k->type == RD_HASH) for (uint64_t q = 0; q < k->n; q++) if (!k->it[k->from + q].dead && !wj_utf8(k->it[k->from + q].a.p, k->it[k->from + q].a.n)) pairs = 1;
    int obj = k->type == RD_HASH && !pairs;
    vu_s(o, obj ? "{" : "[");
    for (uint64_t q = 0; q < k->n; q++) {
        const RdItem *i = &k->it[k->from + q];
        if (i->dead) continue;
        if (!first) vu_s(o, ",");
        first = 0;
        if (k->type == RD_LIST || k->type == RD_SET) { rd_json(i->a.p, i->a.n, o); continue; }
        if (!obj) vu_s(o, "[");
        rd_json(i->a.p, i->a.n, o);
        vu_s(o, obj ? ":" : ",");
        if (k->type == RD_HASH) rd_json(i->b.p ? i->b.p : (const uint8_t *)"", i->b.n, o);
        else if (k->type == RD_ZSET) { if (isfinite(i->s)) wj_float(i->s, o); else vu_s(o, i->s < 0 ? "\"-inf\"" : "\"inf\""); }
        else { vu_s(o, "["); for (uint64_t at = 0; at < i->b.n;) { uint64_t m = box_g64(i->b.p + at); if (at) vu_s(o, ","); rd_json(i->b.p + at + 8, m, o); at += 8 + m; } vu_s(o, "]"); }
        if (!obj) vu_s(o, "]");
    }
    vu_s(o, obj ? "}" : "]");
}
/* key, type, expires, value of every key that is left. A key that is not UTF-8 is written as {"$b64":".."}, and so is one that looks like that */
static int rd_pass(Rd *r) {
    Cv *c = r->c;
    int rc = VU_OK;
    WJBuf name = {0}, v = {0}, e = {0};
    int64_t now = vu_now_ms();
    if (c->pass == 1) r->now = now; else now = r->now;               /* both passes leave out the same keys */
    for (uint64_t q = 0; q < r->nk && !rc; q++) {
        const RdKey *k = &r->k[q];
        char db[24];
        if (!k->type) continue;
        if (k->exp != INT64_MIN && k->exp <= now) { r->expired += c->pass == 1; continue; }
        snprintf(db, sizeof db, "db%d", k->db);
        if (!c->db || strcmp(c->db, db)) cv_db(c, db);
        CvTab *t = cv_tab(c, "keys");
        if (!t) {
            if (!(t = cv_new_tab(c, "keys"))) { rc = VU_E_DATA; break; }
            t->form = VDB_NOSQL;
            CvCol *x = cv_new_col(t, "key", "text", 0); x->not_null = 1;
            x = cv_new_col(t, "type", "nominal", 0); x->how = CC_LABEL; x->not_null = 1;
            for (int z = RD_STRING; z <= RD_STREAM; z++) cv_level(x, rd_word[z]);
            cv_new_col(t, "expires", "datetime", 7);
            x = cv_new_col(t, "value", "json", 0); x->as = v9_strdup("redis");
            vu_s(&t->key, "[\"key\"]");
        }
        name.n = v.n = e.n = 0;
        if (!wj_utf8(k->key.p, k->key.n) || (k->key.n > 8 && !memcmp(k->key.p, "{\"$b64\":", 8))) { vu_s(&name, "{\"$b64\":"); b64(k->key.p, k->key.n, &name); vu_s(&name, "}"); } else wjb_put(&name, k->key.p, k->key.n);
        rd_value(k, &v);
        if (k->exp != INT64_MIN) w5_iso(k->exp, 7, &e);
        if (t->skip) { t->rows += c->pass == 1; continue; }
        if ((rc = cv_cell(c, t, &t->c[0], CV_TEXT, name.p ? name.p : (const uint8_t *)"", name.n)) || (rc = cv_cell(c, t, &t->c[1], CV_TEXT, (const uint8_t *)rd_word[k->type], strlen(rd_word[k->type])))
            || (rc = cv_cell(c, t, &t->c[2], e.n ? CV_TEXT : CV_NULL, e.p, e.n)) || (rc = cv_cell(c, t, &t->c[3], CV_TEXT, v.p, v.n))) break;
        rc = cv_row_done(c, t);
    }
    if (c->pass == 1 && r->expired) { c->nother++; vu_f(&c->other, "-- %llu keys had expired and were left out\n", VU_U(r->expired)); }
    free(name.p); free(v.p); free(e.p);
    return rc;
}

/* ================================================================ 4. the way out */

typedef struct { CvOut *c; const CvOutTab *t; char **as; int shape; FILE *f; WJBuf b, row, v; uint64_t at, cut, left; const char *key; int64_t now; } NsOut;      /* shape 1: the table came from there and goes back as it was */

/* one cell as Extended JSON */
static int ns_cell(NsOut *s, const W5In *in, uint32_t at, uint64_t r, WJBuf *o) {
    CvOut *c = s->c;
    const uint8_t *p; uint64_t n;
    const char *as = s->as[at];
    s->v.n = 0;
    if (in->kind == W5I_NUMBERS && in->nk != 'b') {
        if (vu_cell_text(in, r, &s->v, &p, &n)) goto no;
        int64_t i;
        if (in->nk == 'f') { VCell v; WJBuf t = {0}; vc_cell(in, r, &t, &v); free(t.p); vu_s(o, "{\"$numberDouble\":\""); wj_float(v.f, o); vu_s(o, "\"}"); return VU_OK; }
        if (!strcmp(s->t->c.f[at].type, "decimal") || !as_int(p, n, &i)) vu_s(o, "{\"$numberDecimal\":\""); else vu_s(o, in->nw <= 4 && i <= INT32_MAX ? "{\"$numberInt\":\"" : "{\"$numberLong\":\"");
        wjb_put(o, p, n); vu_s(o, "\"}");
        return VU_OK;
    }
    if (in->kind == W5I_DATETIME) {
        int ok = 0;
        w5_iso(((const int64_t *)in->values)[r], in->unit, &s->v);
        int64_t ms = w5_parse_datetime(s->v.p, s->v.n, 7, &ok);
        if (!ok) goto no;
        if (in->unit > 7 && ((const int64_t *)in->values)[r] % (in->unit == 8 ? 1000 : 1000000)) { if (!s->cut++ && c->o->strict) return vu_fail(c->err, c->errlen, VU_E_DATA, "table '%s', column '%s': dates there have milliseconds only", s->t->name, s->t->c.f[at].name); }
        vu_f(o, "{\"$date\":{\"$numberLong\":\"%lld\"}}", (long long)ms);
        return VU_OK;
    }
    if (as && !strcmp(as, "decimal")) { if (vu_cell_text(in, r, &s->v, &p, &n)) goto no; uint64_t lo, hi; if (!bs_dec_parse(p, n, &lo, &hi)) { vu_s(o, "{\"$numberDecimal\":\""); wjb_put(o, p, n); vu_s(o, "\"}"); return VU_OK; } wj_quote(p, n, 0, o); return VU_OK; }
    if (in->kind == W5I_FILES || (as && !strcmp(as, "bytes") && in->kind == W5I_ARRAY && in->arr.ek == 'u' && in->arr.ew == 1)) {
        if (in->kind == W5I_FILES) { if (vu_cell_text(in, r, &s->v, &p, &n)) goto no; }
        else { p = (const uint8_t *)in->arr.data; n = in->arr.shapes ? in->arr.shapes[0] : in->arr.shape[0]; if (!in->arr.shapes) p += n * r; }      /* a varying one comes as a row alone */
        vu_s(o, "{\"$binary\":{\"base64\":"); b64(p, n, o); vu_s(o, ",\"subType\":\"00\"}}");
        return VU_OK;
    }
    if (!vu_cell_json(in, r, o)) return VU_OK;
no:
    return vu_fail(c->err, c->errlen, VU_E_UNSUPPORTED, "table '%s', column '%s': a value of this kind cannot be written there", s->t->name, s->t->c.f[at].name);
}
/* row r of a column whose rows differ in size, alone. start: where its values begin; it moves on */
static W5In ns_alone(const W5In *in, uint64_t r, uint64_t *start, uint64_t *at) {
    W5In one = *in;
    *at = r;
    if (in->kind != W5I_ARRAY || !in->arr.shapes) return one;
    uint64_t size = 1;
    for (uint32_t z = 0; z < in->arr.ndim; z++) size *= in->arr.shapes[r * in->arr.ndim + z];
    one.rows = 1; one.valid = in->valid ? in->valid + r : NULL; one.arr.shapes = in->arr.shapes + r * in->arr.ndim; one.arr.data = (const uint8_t *)in->arr.data + *start;
    if (!vu_null(in, r)) *start += size * (uint64_t)in->arr.ew;
    *at = 0;
    return one;
}
static int ns_put(NsOut *s, int all) { if (!s->b.n || (!all && s->b.n < (1u << 20))) return VU_OK; int bad = fwrite(s->b.p, 1, (size_t)s->b.n, s->f) != s->b.n; s->b.n = 0; return bad ? vu_fail(s->c->err, s->c->errlen, VU_E_IO, "the dump cannot be written: %s", strerror(errno)) : VU_OK; }
static int mg_out_rows(void *ctx, const W5In *in, uint32_t n, uint64_t rows) {
    NsOut *s = (NsOut *)ctx; CvOut *c = s->c;
    uint64_t *start = (uint64_t *)edit_xcalloc(((size_t)n + 1) * 8);
    int rc = VU_OK;
    WJBuf id = {0};
    for (uint64_t r = 0; r < rows && !rc; r++, s->at++) {
        s->row.n = id.n = 0;
        if (s->shape) {
            const uint8_t *p; uint64_t m;
            s->v.n = 0;
            if (!vu_null(&in[0], r)) { if (vu_cell_text(&in[0], r, &s->v, &p, &m)) rc = -1; else wjb_put(&id, p, m); }
            s->v.n = 0;
            if (!rc && !vu_null(&in[1], r)) { if (vu_cell_text(&in[1], r, &s->v, &p, &m)) rc = -1; else wjb_put(&s->row, p, m); } else vu_s(&s->row, "{}");
            if (rc) rc = vu_fail(c->err, c->errlen, VU_E_DATA, "table '%s', row %llu cannot be read", s->t->name, VU_U(s->at));
        } else {
            int any = 0;
            vu_s(&s->row, "{");
            for (uint32_t k = 0; k < n && !rc; k++) {
                uint64_t at;
                int null = vu_null(&in[k], r);
                W5In one = ns_alone(&in[k], r, &start[k], &at);
                if (any++) vu_s(&s->row, ",");
                vu_q(&s->row, s->t->c.f[k].name); vu_s(&s->row, ":");
                if (null) vu_s(&s->row, "null"); else rc = ns_cell(s, &one, k, at, &s->row);
            }
            vu_s(&s->row, "}");
        }
        if (rc) break;
        WJDoc d, i; wj_init(&d); wj_init(&i);
        int64_t x = wj_parse(&d, s->row.p, s->row.n), y = id.n ? wj_parse(&i, id.p, id.n) : -1;
        uint64_t from = s->b.n;
        if (x < 0 || d.node[x].t != WJ_OBJ || (id.n && y < 0) || bs_doc(&d, (uint64_t)x, 0, &i, y, &s->b)) rc = vu_fail(c->err, c->errlen, VU_E_DATA, "table '%s', row %llu has a value that BSON cannot hold", s->t->name, VU_U(s->at));
        else if (s->b.n - from > BS_MAX) rc = vu_fail(c->err, c->errlen, VU_E_LIMIT, "table '%s', row %llu: MongoDB takes no document of more than 16 MiB", s->t->name, VU_U(s->at));
        wj_free(&d); wj_free(&i);
        if (!rc) rc = ns_put(s, 0);
    }
    free(start); free(id.p);
    return rc;
}
static void rd_put(WJBuf *o, const void *p, uint64_t n) { vu_f(o, "$%llu\r\n", VU_U(n)); wjb_put(o, p, n); vu_s(o, "\r\n"); }
static void rd_puts(WJBuf *o, const char *s) { rd_put(o, s, strlen(s)); }
static int rd_raw(const WJDoc *d, uint64_t x, WJBuf *o) {            /* a text, {"$b64":..}, or anything else as its JSON */
    const uint8_t *p; uint64_t n; int64_t b = d->node[x].t == WJ_OBJ && d->node[x].n == 1 ? ov_get(d, (int64_t)x, "$b64") : -1;
    o->n = 0;
    if (!bs_text(d, (int64_t)x, &p, &n)) { wjb_put(o, p, n); return 0; }
    if (!bs_text(d, b, &p, &n)) return cv_unb64(p, n, o);
    wj_dump(d, x, 0, o);
    return 0;
}
#define RD_AT_ONCE 256
/* one key back: type and value as rd_value wrote them */
static int rd_back(const WJBuf *key, int type, const WJDoc *d, uint64_t x, WJBuf *o, WJBuf *t) {
    const WJNode *v = &d->node[x];
    static const char *const cmd[] = {"", "SET", "RPUSH", "SADD", "ZADD", "HSET", "XADD"};
    if (type == RD_STRING) { if (rd_raw(d, x, t)) return -1; vu_s(o, "*3\r\n"); rd_puts(o, "SET"); rd_put(o, key->p, key->n); rd_put(o, t->p, t->n); return 0; }
    uint64_t *kk = NULL, *vv = NULL, c = x + 1; uint32_t n = v->n; int rc = 0, obj = v->t == WJ_OBJ;
    if (obj && type != RD_HASH) return -1;
    if (!obj && v->t != WJ_ARR) return -1;
    if (obj) n = wj_items(d, x, &kk, &vv);
    uint32_t per = type == RD_HASH || type == RD_ZSET ? 2 : 1;
    for (uint32_t k = 0; k < n && !rc; k++, c = obj ? c : wj_next(d, c)) {
        if (type == RD_STREAM) {
            const WJNode *i = &d->node[c];
            uint64_t f = i->t == WJ_ARR && i->n == 2 ? wj_next(d, c + 1) : 0, q = f + 1;
            if (!f || d->node[f].t != WJ_ARR || rd_raw(d, c + 1, t)) { rc = -1; break; }
            vu_f(o, "*%u\r\n", 3 + d->node[f].n); rd_puts(o, "XADD"); rd_put(o, key->p, key->n); rd_put(o, t->p, t->n);
            for (uint32_t z = 0; z < d->node[f].n && !rc; z++, q = wj_next(d, q)) { if (rd_raw(d, q, t)) rc = -1; rd_put(o, t->p, t->n); }
            continue;
        }
        if (k % RD_AT_ONCE == 0) { uint32_t m = n - k < RD_AT_ONCE ? n - k : RD_AT_ONCE; vu_f(o, "*%u\r\n", 2 + m * per); rd_puts(o, cmd[type]); rd_put(o, key->p, key->n); }
        if (per == 1) { if (rd_raw(d, c, t)) rc = -1; rd_put(o, t->p, t->n); continue; }
        if (!obj && (d->node[c].t != WJ_ARR || d->node[c].n != 2)) { rc = -1; break; }
        uint64_t a = obj ? kk[k] : c + 1, b = obj ? vv[k] : wj_next(d, c + 1);
        for (int z = 0; z < 2 && !rc; z++) { if (rd_raw(d, (z == 0) == (type == RD_HASH) ? a : b, t)) rc = -1; rd_put(o, t->p, t->n); }      /* ZADD wants the score first */
    }
    free(kk); free(vv);
    return rc;
}
static int rd_out_rows(void *ctx, const W5In *in, uint32_t n, uint64_t rows) {
    NsOut *s = (NsOut *)ctx; CvOut *c = s->c;
    uint64_t *start = (uint64_t *)edit_xcalloc(((size_t)n + 1) * 8);
    WJBuf key = {0}, t = {0};
    int rc = VU_OK;
    for (uint64_t r = 0; r < rows && !rc; r++, s->at++) {
        const uint8_t *p; uint64_t m; int64_t exp = INT64_MIN;
        key.n = 0; s->v.n = 0;
        if (s->shape) {
            int type = RD_NONE;
            if (!vu_null(&in[2], r)) { exp = ((const int64_t *)in[2].values)[r]; if (exp <= s->now) { s->left++; continue; } }
            if (vu_null(&in[0], r) || vu_null(&in[1], r) || vu_null(&in[3], r) || vu_cell_text(&in[1], r, &s->v, &p, &m)) { rc = -1; goto bad; }
            for (int q = RD_STRING; q <= RD_STREAM; q++) if (m == strlen(rd_word[q]) && !memcmp(p, rd_word[q], (size_t)m)) type = q;
            s->v.n = 0;
            if (!type || vu_cell_text(&in[0], r, &s->v, &p, &m)) { rc = -1; goto bad; }
            WJDoc d; wj_init(&d);
            if (m > 8 && !memcmp(p, "{\"$b64\":", 8)) { int64_t x = wj_parse(&d, p, m); if (x < 0 || rd_raw(&d, (uint64_t)x, &key)) rc = -1; wj_free(&d); wj_init(&d); } else wjb_put(&key, p, m);
            s->v.n = 0;
            if (!rc) { int64_t x = vu_cell_text(&in[3], r, &s->v, &p, &m) ? -1 : wj_parse(&d, p, m); if (x < 0 || rd_back(&key, type, &d, (uint64_t)x, &s->b, &t)) rc = -1; }
            wj_free(&d);
        } else {                                                     /* any other table: a hash for each row */
            int64_t at = s->key ? vu_schema_find(&s->t->c, s->key, strlen(s->key)) : -1;
            uint32_t have = 0;
            vu_s(&key, s->t->name); vu_s(&key, ":");
            if (at >= 0 && !vu_null(&in[at], r) && !vu_cell_text(&in[at], r, &s->v, &p, &m)) wjb_put(&key, p, m); else vu_f(&key, "%llu", VU_U(s->at));
            for (uint32_t k = 0; k < n; k++) have += !vu_null(&in[k], r);
            if (have) { vu_f(&s->b, "*%u\r\n", 2 + 2 * have); rd_puts(&s->b, "HSET"); rd_put(&s->b, key.p, key.n); }
            for (uint32_t k = 0; k < n && !rc; k++) {
                uint64_t w; int null = vu_null(&in[k], r);
                W5In one = ns_alone(&in[k], r, &start[k], &w);
                if (null) continue;
                rd_puts(&s->b, s->t->c.f[k].name);
                s->v.n = 0;
                if (one.kind == W5I_ARRAY && s->as[k] && !strcmp(s->as[k], "bytes") && one.arr.ek == 'u' && one.arr.ew == 1) { m = one.arr.shapes ? one.arr.shapes[0] : one.arr.shape[0]; p = (const uint8_t *)one.arr.data + (one.arr.shapes ? 0 : m * w); }
                else if (vu_cell_text(&one, w, &s->v, &p, &m)) { s->v.n = 0; if (vu_cell_json(&one, w, &s->v)) rc = -1; p = s->v.p; m = s->v.n; }
                if (!rc) rd_put(&s->b, p, m);
            }
        }
bad:
        if (rc) { rc = vu_fail(c->err, c->errlen, VU_E_DATA, "table '%s', row %llu cannot be written for Redis", s->t->name, VU_U(s->at)); break; }
        if (exp != INT64_MIN) { char num[24]; snprintf(num, sizeof num, "%lld", (long long)exp); vu_s(&s->b, "*3\r\n"); rd_puts(&s->b, "PEXPIREAT"); rd_put(&s->b, key.p, key.n); rd_puts(&s->b, num); }
        rc = ns_put(s, 0);
    }
    free(start); free(key.p); free(t.p);
    return rc;
}
static char *mg_file(const char *name) {                             /* a name that cannot lead out of the folder */
    WJBuf o = {0};
    for (const char *p = name; *p; p++) { uint8_t c = (uint8_t)*p; if (c < 32 || c == 127 || strchr("/\\%:*?\"<>|", c) || (c == '.' && p == name)) vu_f(&o, "%%%02X", c); else wjb_put(&o, p, 1); }
    wjb_put(&o, "", 1);
    return (char *)o.p;
}
/* one database. dir, made: only MongoDB, which writes a folder; made: every file and folder that came to be, in order */
static int ns_export(CvOut *c, const char *database, const char *dir, VNames *made) {
    char *err = c->err; size_t errlen = c->errlen;
    int rc = VU_OK, mongo = c->kind == VDB_MONGO;
    char *sub = NULL;
    if (mongo) {
        char *f = mg_file(database);
        sub = vu_path(dir, f);
        free(f);
        if (!(rc = vu_mkdirs(sub, err, errlen))) vn_add(made, sub);
    } else {
        char num[24]; int64_t no = 0;
        WJBuf o = {0};
        if (strncmp(database, "db", 2) || !as_int((const uint8_t *)database + 2, strlen(database + 2), &no) || no < 0) no = 0;
        snprintf(num, sizeof num, "%lld", (long long)no);
        vu_s(&o, "*2\r\n"); rd_puts(&o, "SELECT"); rd_puts(&o, num);
        if (fwrite(o.p, 1, (size_t)o.n, c->f) != o.n) rc = VU_SYS("the dump");
        free(o.p);
    }
    for (uint32_t k = 0; k < c->b->nt && !rc; k++) {
        VrTab *t = &c->b->t[k];
        CvOutTab o = {0};
        VRules *r;
        if (t->parent != VR_NONE) continue;
        if ((rc = vt_rules(c->r, t, &r, err, errlen))) break;
        int want = !c->o->ntables;
        for (uint32_t q = 0; q < c->o->ntables; q++) want |= !strcmp(c->o->tables[q], t->name);
        if (!want) continue;
        if ((rc = vt_fields(c->v->file, c->r, c->b, t, &o.c, err, errlen))) break;
        o.name = t->name; o.r = r; o.no = t->no;
        NsOut s = {.c = c, .t = &o, .f = c->f, .now = vu_now_ms()};
        s.as = (char **)edit_xcalloc(((size_t)o.c.n + 1) * sizeof *s.as);
        for (uint32_t q = 0; q < o.c.n; q++) s.as[q] = cv_rule_text(r, o.c.f[q].name, "as");
        if (r->has_key && r->uniq[0].n == 1) s.key = r->uniq[0].c[0];
        if (mongo) s.shape = o.c.n == 2 && !strcmp(o.c.f[0].name, "_id") && s.as[0] && !strcmp(s.as[0], "extjson") && !strcmp(o.c.f[1].name, "doc") && !strcmp(o.c.f[1].type, "json");
        else s.shape = o.c.n == 4 && !strcmp(o.c.f[0].name, "key") && !strcmp(o.c.f[1].name, "type") && !strcmp(o.c.f[2].name, "expires") && !strcmp(o.c.f[2].type, "datetime") && o.c.f[2].unit == 7 && !strcmp(o.c.f[3].name, "value") && s.as[3] && !strcmp(s.as[3], "redis");
        if (mongo) {
            char *f = mg_file(t->name), *a = vu_path(sub, f), *p = vu_join(a, ".bson"), *m = vu_join(a, ".metadata.json"), e[200];
            WJBuf note = {0}, meta = {0};
            WJDoc d; wj_init(&d);
            int64_t x = vdb_note_get(c->v, t->name, &note, NULL, e, sizeof e) == 1 ? ov_get(&d, wj_parse(&d, note.p, note.n), "metadata") : -1;
            int64_t ap = ov_get(&r->d, r->root, "app"), ix = ov_get(&r->d, ap, "indexes"), va = ov_get(&r->d, ap, "validator");
            if (ix >= 0 || va >= 0) {                                /* what the commands of MongoDB have made */
                vu_s(&meta, "{\"options\":{"); if (va >= 0) { vu_s(&meta, "\"validator\":"); wj_dump(&r->d, (uint64_t)va, 0, &meta); }
                vu_s(&meta, "},\"indexes\":[{\"v\":{\"$numberInt\":\"2\"},\"key\":{\"_id\":{\"$numberInt\":\"1\"}},\"name\":\"_id_\"}");
                if (ix >= 0 && r->d.node[ix].t == WJ_ARR) { uint64_t e = (uint64_t)ix + 1; for (uint32_t q = 0; q < r->d.node[ix].n; q++, e = wj_next(&r->d, e)) { vu_s(&meta, ","); wj_dump(&r->d, e, 0, &meta); } }
                vu_s(&meta, "],\"collectionName\":"); vu_q(&meta, t->name); vu_s(&meta, ",\"type\":\"collection\"}");
            }
            else if (x >= 0) wj_dump(&d, (uint64_t)x, 0, &meta);
            else { vu_s(&meta, "{\"options\":{},\"indexes\":[{\"v\":{\"$numberInt\":\"2\"},\"key\":{\"_id\":{\"$numberInt\":\"1\"}},\"name\":\"_id_\"}],\"collectionName\":"); vu_q(&meta, t->name); vu_s(&meta, ",\"type\":\"collection\"}"); }
            wj_free(&d); free(note.p);
            vn_add(made, m); rc = cv_write_file(m, meta.p, meta.n, err, errlen);
            if (!rc) { vn_add(made, p); if (!(s.f = fopen(p, "wb"))) rc = VU_SYS(p); }
            free(meta.p); free(f); free(a); free(p); free(m);
        }
        if (!rc) rc = cv_rows(c, t, mongo ? mg_out_rows : rd_out_rows, &s);
        if (!rc) rc = ns_put(&s, 1);
        if (mongo && s.f && fclose(s.f) && !rc) rc = VU_SYS("the dump");
        char num[60];
        if (s.cut) { snprintf(num, sizeof num, "%llu values", VU_U(s.cut)); cv_out_lost(c, t->name, "dates were cut to milliseconds", num); }
        if (s.left) { snprintf(num, sizeof num, "%llu keys", VU_U(s.left)); cv_out_lost(c, t->name, "keys that have expired were left out", num); }
        if (!s.shape && !mongo) cv_out_lost(c, t->name, "written as one hash per row: types, nulls and rules are not kept", "");
        else if (!s.shape && (r->nuniq || r->nchk || r->nfk)) cv_out_lost(c, t->name, "keys, checks and foreign keys have no place there", "");
        for (uint32_t q = 0; q < o.c.n; q++) free(s.as[q]);
        free(s.as); free(s.b.p); free(s.row.p); free(s.v.p); vu_schema_free(&o.c);
    }
    free(sub);
    return rc;
}
#endif
