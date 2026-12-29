/* bytes.c: texts as sheets for East Asia count them: a wide letter is two bytes, any other one. LENB, LEFTB, RIGHTB, MIDB; ASC and DBCS between narrow and wide letters; BAHTTEXT; VALUETOTEXT.
 * exec.c includes it behind cells.c. */
#ifndef VCOL_H
typedef int vcol_exec_bytes_part_of_vcol_c;
#else

static uint32_t xe_code(const uint8_t *p, uint64_t n, uint64_t i, uint64_t *next) {
    *next = xu_next(p, n, i); const uint64_t k = *next - i; const uint8_t a = p[i];
    return k == 1 ? a : k == 2 ? (a & 31u) << 6 | (p[i + 1] & 63u) : k == 3 ? (a & 15u) << 12 | (p[i + 1] & 63u) << 6 | (p[i + 2] & 63u) : (a & 7u) << 18 | (p[i + 1] & 63u) << 12 | (p[i + 2] & 63u) << 6 | (p[i + 3] & 63u);
}
static void xe_put(WJBuf *b, uint32_t u) {
    uint8_t t[3]; int n = 1;
    if (u < 0x80) t[0] = (uint8_t)u; else if (u < 0x800) { t[0] = (uint8_t)(0xC0 | u >> 6); t[1] = (uint8_t)(0x80 | (u & 63)); n = 2; } else { t[0] = (uint8_t)(0xE0 | u >> 12); t[1] = (uint8_t)(0x80 | (u >> 6 & 63)); t[2] = (uint8_t)(0x80 | (u & 63)); n = 3; }
    wjb_put(b, t, (uint64_t)n);
}
static uint32_t xe_wide(uint32_t u) { return (u >= 0x1100 && u <= 0x115F) || (u >= 0x2E80 && u <= 0xA4CF) || (u >= 0xAC00 && u <= 0xD7A3) || (u >= 0xF900 && u <= 0xFAFF) || (u >= 0xFE30 && u <= 0xFE6F) || (u >= 0xFF01 && u <= 0xFF60) || (u >= 0xFFE0 && u <= 0xFFE6) || u >= 0x20000 ? 2 : 1; }
static int xe_part(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* 0 LENB, 1 LEFTB, 2 RIGHTB, 3 MIDB. Half a wide letter is left out */
    XVal t; double f[2] = {1, 0}; uint64_t all = 0, next;
    for (uint32_t k = 1; k < n && k < 3; k++) if (xl_float(c, &a[k], &f[k - 1])) return -1;
    if (xl_plain(c, a, &t)) return -1;
    for (uint64_t i = 0; i < t.n; i = next) all += xe_wide(xe_code(t.v.p, t.n, i, &next));
    if (!how) { *o = xv_int((int64_t)all); return 0; }
    double from = how == 3 ? trunc(f[0]) - 1 : 0, many = trunc(how == 3 ? f[1] : f[0]);
    if (!(from >= 0) || !(many >= 0)) return x_no(c, VU_E_DATA, "a place is 1 or more, and a length 0 or more");
    if (how == 2) from = (double)all > many ? (double)all - many : 0;
    uint64_t at = 0, x = t.n, y = t.n; int open = 0;
    for (uint64_t i = 0; i < t.n; i = next) {
        const uint32_t w = xe_wide(xe_code(t.v.p, t.n, i, &next));
        if (!open && (double)at >= from) { x = i; open = 1; }
        if (open && (double)(at + w) > from + many) { y = i; break; }
        at += w;
    }
    return xv_copy(c, XV_TEXT, t.v.p + x, y > x ? y - x : 0, o);
}
/* U+FF61 .. U+FF9F, the narrow signs and katakana, as wide ones */
static const uint16_t xe_kana[63] = {0x3002, 0x300C, 0x300D, 0x3001, 0x30FB, 0x30F2, 0x30A1, 0x30A3, 0x30A5, 0x30A7, 0x30A9, 0x30E3, 0x30E5, 0x30E7, 0x30C3, 0x30FC, 0x30A2, 0x30A4, 0x30A6, 0x30A8, 0x30AA, 0x30AB, 0x30AD, 0x30AF, 0x30B1, 0x30B3, 0x30B5, 0x30B7, 0x30B9, 0x30BB, 0x30BD, 0x30BF,
    0x30C1, 0x30C4, 0x30C6, 0x30C8, 0x30CA, 0x30CB, 0x30CC, 0x30CD, 0x30CE, 0x30CF, 0x30D2, 0x30D5, 0x30D8, 0x30DB, 0x30DE, 0x30DF, 0x30E0, 0x30E1, 0x30E2, 0x30E4, 0x30E6, 0x30E8, 0x30E9, 0x30EA, 0x30EB, 0x30EC, 0x30ED, 0x30EF, 0x30F3, 0x309B, 0x309C};
static uint32_t xe_voice(uint32_t u, int half) { return !half ? u == 0x30A6 ? 0x30F4 : (u >= 0x30AB && u <= 0x30C1 && (u & 1)) || u == 0x30C4 || u == 0x30C6 || u == 0x30C8 || (u >= 0x30CF && u <= 0x30DB && u % 3 == 0) ? u + 1 : 0 : u >= 0x30CF && u <= 0x30DB && u % 3 == 0 ? u + 2 : 0; }      /* with the marks of ga and pa */
static int xe_turn(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* 0 ASC, 1 DBCS */
    XVal t; WJBuf b = {0}; uint64_t next, z; (void)n;
    if (xl_plain(c, a, &t)) return -1;
    for (uint64_t i = 0; i < t.n; i = next) {
        uint32_t u = xe_code(t.v.p, t.n, i, &next), v = 0; int hit = 0;
        if (how) {
            if (u == 32) u = 0x3000; else if (u > 32 && u < 127) u += 0xFEE0;
            else if (u >= 0xFF61 && u <= 0xFF9F) { u = xe_kana[u - 0xFF61]; const uint32_t m = next < t.n ? xe_code(t.v.p, t.n, next, &z) : 0; if ((m == 0xFF9E || m == 0xFF9F) && (v = xe_voice(u, m == 0xFF9F))) { u = v; next = z; } }
        } else if (u == 0x3000) u = 32;
        else if (u >= 0xFF01 && u <= 0xFF5E) u -= 0xFEE0;
        else if (u >= 0x3001 && u <= 0x30FC) for (uint32_t k = 0; k < 63 && !hit; k++) for (int m = 0; m < 3 && !hit; m++) { v = m ? xe_voice(xe_kana[k], m == 2) : xe_kana[k]; if (v == u) { hit = 1; xe_put(&b, 0xFF61 + k); if (m) xe_put(&b, m == 1 ? 0xFF9E : 0xFF9F); } }
        if (hit) continue;
        if (u < 0x10000) xe_put(&b, u); else wjb_put(&b, t.v.p + i, next - i);
    }
    return xv_buf(c, XV_TEXT, &b, o);
}
/* ---- an amount in Thai: groups of six digits, each with the word for a million behind it but the last */
static void xe_thai(uint64_t v, WJBuf *b) {
    static const char *const digit[] = {"", "หนึ่ง", "สอง", "สาม", "สี่", "ห้า", "หก", "เจ็ด", "แปด", "เก้า"}, *const place[] = {"", "สิบ", "ร้อย", "พัน", "หมื่น", "แสน"};
    if (v >= 1000000) { xe_thai(v / 1000000, b); vu_s(b, "ล้าน"); }
    const int more = v >= 10; uint32_t m = (uint32_t)(v % 1000000), ten = 100000;
    for (int k = 5; k >= 0; k--, ten /= 10) { const uint32_t d = m / ten % 10; if (!d) continue; vu_s(b, k == 1 && d == 1 ? "" : k == 1 && d == 2 ? "ยี่" : !k && d == 1 && more ? "เอ็ด" : digit[d]); vu_s(b, place[k]); }
}
static int xe_baht(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    double f; WJBuf b = {0}; (void)n; (void)how;
    if (xl_float(c, a, &f)) return -1;
    if (!(fabs(f) < 9e13)) return x_no(c, VU_E_DATA, "the amount is too large");
    const uint64_t s = (uint64_t)floor(xl_cut(fabs(f) * 100) + 0.5);
    if (f < 0 && s) vu_s(&b, "ลบ");
    if (s >= 100 || !s) { if (s) xe_thai(s / 100, &b); else vu_s(&b, "ศูนย์"); vu_s(&b, "บาท"); }
    if (s % 100) { xe_thai(s % 100, &b); vu_s(&b, "สตางค์"); } else vu_s(&b, "ถ้วน");
    return xv_buf(c, XV_TEXT, &b, o);
}
static int xe_astext(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {     /* VALUETOTEXT(value, strict): texts in " " */
    double f = 0; XVal t; WJBuf b = {0}; (void)how;
    if (n > 1 && xl_float(c, &a[1], &f)) return -1;
    if (xl_general(c, a, 1, 0, &t)) return -1;
    if (!f || a->t != XV_TEXT) { *o = t; return 0; }
    vu_s(&b, "\""); for (uint64_t k = 0; k < t.n; k++) { if (t.v.p[k] == '"') vu_s(&b, "\""); wjb_put(&b, t.v.p + k, 1); } vu_s(&b, "\"");
    return xv_buf(c, XV_TEXT, &b, o);
}
#define X_BYTE_FNS \
    {"xl_lenb", 1, 1, 0, 0, xe_part}, {"xl_leftb", 2, 2, 0, 1, xe_part}, {"xl_rightb", 2, 2, 0, 2, xe_part}, {"xl_midb", 3, 3, 0, 3, xe_part}, {"xl_asc", 1, 1, 0, 0, xe_turn}, {"xl_dbcs", 1, 1, 0, 1, xe_turn}, \
    {"xl_bahttext", 1, 1, 0, 0, xe_baht}, {"xl_valuetotext", 1, 2, 1, 0, xe_astext},
#endif
