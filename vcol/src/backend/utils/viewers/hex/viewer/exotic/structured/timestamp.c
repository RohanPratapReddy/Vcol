/* timestamp.c: numbers that may be a time. Always UTC, and only the years 1 to 9999 */
static void hx_day(int64_t days, int64_t *y, uint32_t *m, uint32_t *d) {      /* days since 1970-01-01, the calendar of today for all times: counted in 400 years that begin in March */
    const int64_t z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097; const uint32_t of = (uint32_t)(z - era * 146097), yr = (of - of / 1460 + of / 36524 - of / 146096) / 365, dy = of - (365 * yr + yr / 4 - yr / 100), mp = (5 * dy + 2) / 153;
    *d = dy - (153 * mp + 2) / 5 + 1; *m = mp < 10 ? mp + 3 : mp - 9; *y = (int64_t)yr + era * 400 + (*m <= 2);
}
static void hx_when(int64_t s, uint32_t part, int digits, WJBuf *o) {
    int64_t y; uint32_t m, d;
    if (s < -62135596800 || s > 253402300799) { vu_s(o, "out of range"); return; }
    int64_t day = s / 86400, r = s % 86400; if (r < 0) { r += 86400; day--; }
    hx_day(day, &y, &m, &d); vu_f(o, "%04d-%02u-%02u %02d:%02d:%02d", (int)y, m, d, (int)(r / 3600), (int)(r / 60 % 60), (int)(r % 60));
    if (digits) vu_f(o, ".%0*u", digits, part);
    vu_s(o, " UTC");
}
static void hx_dos(uint32_t t, uint32_t d, WJBuf *o) {                /* two numbers of 16 bits: time, date. In steps of two seconds, without a zone */
    static const uint8_t days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31}; const uint32_t y = 1980 + (d >> 9), m = d >> 5 & 15, k = d & 31, h = t >> 11, i = t >> 5 & 63, s = (t & 31) * 2;
    if (!m || m > 12 || !k || k > days[m - 1] + (uint32_t)(m == 2 && y % 4 == 0 && y != 2100) || h > 23 || i > 59 || s > 59) { vu_s(o, "ERR: no such date or time"); return; }
    vu_f(o, "%04u-%02u-%02u %02u:%02u:%02u, no zone", y, m, k, h, i, s);
}
/* type: what `change` and `make` call it */
static const struct { const char *name, *type; uint8_t n; } hx_time[] = {{"unix seconds, 32 bits", "unix32", 4}, {"unix seconds, 64 bits", "unix64", 8}, {"unix milliseconds", "unixms", 8}, {"windows FILETIME", "filetime", 8}, {"dos time and date", "dos", 4}, {"dos date", "dosdate", 2}, {"dos time", "dostime", 2}, {"OLE date", "ole", 8}};
#define HX_TIMES (sizeof hx_time / sizeof *hx_time)
static void hx_time_text(size_t k, const uint8_t *p, int be, WJBuf *o) {
    const uint64_t v = hx_load(p, hx_time[k].n, be);
    if (k == 0) hx_when((int64_t)(int32_t)(uint32_t)v, 0, 0, o);
    else if (k == 1) hx_when((int64_t)v, 0, 0, o);
    else if (k == 2) { const int64_t ms = (int64_t)v, r = ms % 1000, s = ms / 1000 - (r < 0); hx_when(s, (uint32_t)(r < 0 ? r + 1000 : r), 3, o); }
    else if (k == 3) hx_when((int64_t)(v / 10000000) - 11644473600, (uint32_t)(v % 10000000), 7, o);
    else if (k == 4) hx_dos((uint32_t)hx_load(p, 2, be), (uint32_t)hx_load(p + 2, 2, be), o);
    else if (k < 7) { WJBuf t = {NULL, 0, 0}; hx_dos(k == 5 ? 0 : (uint32_t)v, k == 5 ? (uint32_t)v : 0x21, &t); const char *s = (const char *)t.p; if (*s == 'E') vu_s(o, k == 5 ? "ERR: no such date" : "ERR: no such time"); else wjb_put(o, k == 5 ? s : s + 11, k == 5 ? 10 : 8); free(t.p); }      /* 0x21: some valid date */
    else {                                                            /* days since 1899-12-30, the part behind the point is the time also when they are negative */
        const double d = hx_unpack(v, 'f'); if (!isfinite(d) || fabs(d) > 3000000) { vu_s(o, "out of range"); return; }
        const double whole = trunc(d); const int64_t ms = (int64_t)llround(fabs(d - whole) * 86400000); WJBuf t = {NULL, 0, 0};
        hx_when(((int64_t)whole - 25569) * 86400 + ms / 1000, (uint32_t)(ms % 1000), 3, &t); const uint64_t zone = t.n > 4 && !memcmp(t.p + t.n - 4, " UTC", 4) ? 4 : 0; wjb_put(o, t.p, t.n - zone); if (zone) vu_s(o, ", no zone"); free(t.p);
    }
}
static int64_t hx_days(int64_t y, uint32_t m, uint32_t d) { y -= m <= 2; const int64_t era = (y >= 0 ? y : y - 399) / 400; const uint32_t yr = (uint32_t)(y - era * 400), dy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1; return era * 146097 + (int64_t)(yr * 365 + yr / 4 - yr / 100 + dy) - 719468; }
/* 2026-12-30 14:05:09.25, as somebody types it, the parts behind the date may be missing; for a DOS time only 14:05:09 */
static const char *hx_time_read(size_t k, const char *s, int be, WJBuf *o) {
    static const char bad[] = "this is no date or time, like 2026-12-30 14:05:09"; unsigned y = 1980, m = 1, d = 1, h = 0, i = 0, c = 0; int at = 0; uint32_t part = 0; int64_t q; uint32_t m2, d2; uint8_t b[8];
    if (k != 6) { if (sscanf(s, "%4u-%2u-%2u%n", &y, &m, &d, &at) != 3) return bad; s += at; if (*s == 'T') s++; else while (*s == ' ') s++; }
    if (*s) { at = 0; if (sscanf(s, "%2u:%2u%n", &h, &i, &at) != 2) return bad; s += at; if (*s == ':') { at = 0; if (sscanf(s, ":%2u%n", &c, &at) != 1) return bad; s += at; } if (*s == '.') { uint32_t w = 1000000; for (s++; mdm_digit((uint8_t)*s); s++) { part += w * (uint32_t)(*s - '0'); w /= 10; } } } else if (k == 6) return bad;      /* parts of a second in steps of 100 ns */
    while (*s == ' ') s++;
    if (*s == 'Z') s++; else if (!strncmp(s, "UTC", 3)) s += 3;
    if (*s) return bad;
    if (!y || !m || m > 12 || !d || h > 23 || i > 59 || c > 59) return "there is no such date or time";
    const int64_t day = hx_days(y, m, d), sec = day * 86400 + h * 3600 + i * 60 + c; hx_day(day, &q, &m2, &d2); if (m2 != m || d2 != d) return "there is no such date or time";
    if (k == 0) { if (sec < INT32_MIN || sec > INT32_MAX) return "this time does not fit into 32 bits"; hx_store((uint64_t)sec, 4, be, b); }
    else if (k == 1) hx_store((uint64_t)sec, 8, be, b); else if (k == 2) hx_store((uint64_t)(sec * 1000 + part / 10000), 8, be, b);
    else if (k == 3) { if (sec < -11644473600) return "FILETIME begins with the year 1601"; hx_store((uint64_t)(sec + 11644473600) * 10000000 + part, 8, be, b); }
    else if (k < 7) {
        if (y < 1980 || y > 2107) return "a DOS date lies between 1980 and 2107";
        const uint32_t t = h << 11 | i << 5 | c / 2, w = (y - 1980) << 9 | m << 5 | d; if (k == 4) { hx_store(t, 2, be, b); hx_store(w, 2, be, b + 2); } else hx_store(k == 5 ? w : t, 2, be, b);
    } else { const double days = (double)(day + 25569), of = ((double)(h * 3600 + i * 60 + c) + part / 1e7) / 86400; hx_store(hx_pack(days < 0 ? days - of : days + of, 'f'), 8, be, b); }
    wjb_put(o, b, hx_time[k].n); return NULL;
}
/* a value of a type that has a name -> its bytes. known 0: there is no such type */
static const char *hx_typed(const char *type, const char *s, WJBuf *o, int *known) {
    int be = 0; uint64_t v = 0; uint8_t b[8]; const HxNum *k = hx_num_find(type, &be); const char *why; size_t n = strlen(type); *known = 1;
    if (k) { if (!(why = hx_num_read(k, s, &v))) { hx_store(v, k->n, be, b); wjb_put(o, b, k->n); } return why; }
    if (!strcmp(type, "leb128") || !strcmp(type, "uleb128")) { const int sign = *type == 'l'; if (!(why = hx_num_read(hx_num_find(sign ? "i64" : "u64", &be), s, &v))) hx_leb_put(v, sign, o); return why; }
    if (!strcmp(type, "bits")) { uint32_t have = 0, w = 0; if (s[0] == '0' && s[1] == 'b') s += 2; for (; *s; s++) { if (*s == ' ' || *s == '_') continue; if (*s != '0' && *s != '1') return "bits are 0 and 1"; w = w << 1 | (uint32_t)(*s - '0'); if (++have == 8) { b[0] = (uint8_t)w; wjb_put(o, b, 1); have = w = 0; } } return have ? "eight bits make a byte" : NULL; }
    if (n > 2 && (!strcmp(type + n - 2, "le") || !strcmp(type + n - 2, "be"))) { be = type[n - 2] == 'b'; n -= 2; }
    for (size_t i = 0; i < HX_TIMES; i++) if (strlen(hx_time[i].type) == n && !memcmp(hx_time[i].type, type, n)) return hx_time_read(i, s, be, o);
    *known = 0; return NULL;
}
