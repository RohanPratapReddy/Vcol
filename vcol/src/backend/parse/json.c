/* parse/json.c: JSON text to flat nodes and back. Part of vcol.c, which includes it. */

/* JSON text <-> flat nodes, see w5json.h. */

static inline void *wj_grow(void *p, uint64_t *cap, uint64_t need, size_t size) {
    if (need <= *cap) return p;
    uint64_t c = *cap ? *cap : 64;
    while (c < need) c *= 2;
    void *q = realloc(p, c * size);
    if (!q) { fputs("vcol: out of memory\n", stderr); abort(); }
    *cap = c;
    return q;
}
void wj_init(WJDoc *d) { memset(d, 0, sizeof *d); }
void wj_free(WJDoc *d) { free(d->node); free(d->text); wj_init(d); }
void wj_clear(WJDoc *d) { d->nnode = d->ntext = 0; d->err[0] = 0; }
void wjb_put(WJBuf *b, const void *p, uint64_t n) {
    if (n > (uint64_t)PTRDIFF_MAX - b->n - 1) { fputs("vcol: out of memory\n", stderr); abort(); }      /* a length that was computed wrong must not wrap */
    if (b->n + n + 1 > b->cap) b->p = (uint8_t *)wj_grow(b->p, &b->cap, b->n + n + 1, 1);
    if (n) memcpy(b->p + b->n, p, n);
    b->n += n;
}
/* whole numbers as text, without a format to be read: they are most of what CSV, JSON, Excel and dumps consist of */
static const char wj_pairs[] = "00010203040506070809101112131415161718192021222324252627282930313233343536373839404142434445464748495051525354555657585960616263646566676869707172737475767778798081828384858687888990919293949596979899";
void wj_uint(uint64_t v, WJBuf *o) {
    char t[20]; int n = 20;
    while (v >= 100) { const uint64_t q = v / 100; n -= 2; memcpy(t + n, wj_pairs + 2 * (v - 100 * q), 2); v = q; }
    if (v >= 10) { n -= 2; memcpy(t + n, wj_pairs + 2 * v, 2); } else t[--n] = (char)('0' + v);
    wjb_put(o, t + n, (uint64_t)(20 - n));
}
void wj_int(int64_t v, WJBuf *o) { if (v < 0) wjb_put(o, "-", 1); wj_uint(v < 0 ? 0 - (uint64_t)v : (uint64_t)v, o); }
static inline uint64_t add(WJDoc *d, uint8_t t) {
    d->node = (WJNode *)wj_grow(d->node, &d->cap, d->nnode + 1, sizeof *d->node);
    WJNode *q = &d->node[d->nnode];
    memset(q, 0, sizeof *q);
    q->t = t;
    q->end = d->nnode + 1;
    return d->nnode++;
}
static inline uint64_t text(WJDoc *d, const void *p, uint64_t n) {
    d->text = (uint8_t *)wj_grow(d->text, &d->tcap, d->ntext + n + 1, 1);
    if (n) memcpy(d->text + d->ntext, p, n);
    d->ntext += n;
    return d->ntext - n;
}
uint64_t wj_next(const WJDoc *d, uint64_t i) { return d->node[i].end; }

/* ---------------------------------------------------------------- parsing */

typedef struct { WJDoc *d; const uint8_t *p, *e; int depth; } P;
static inline int wj_fail(P *s, const char *what) {
    if (!s->d->err[0]) snprintf(s->d->err, sizeof s->d->err, "JSON: %s", what);
    return -1;
}
static inline void space(P *s) { while (s->p < s->e && (*s->p == ' ' || *s->p == '\t' || *s->p == '\n' || *s->p == '\r')) s->p++; }
static inline void utf8_put(WJDoc *d, uint32_t c) {
    uint8_t b[4]; int n;
    if (c < 0x80) { b[0] = (uint8_t)c; n = 1; }
    else if (c < 0x800) { b[0] = (uint8_t)(0xC0 | c >> 6); b[1] = (uint8_t)(0x80 | (c & 63)); n = 2; }
    else if (c < 0x10000) { b[0] = (uint8_t)(0xE0 | c >> 12); b[1] = (uint8_t)(0x80 | (c >> 6 & 63)); b[2] = (uint8_t)(0x80 | (c & 63)); n = 3; }
    else { b[0] = (uint8_t)(0xF0 | c >> 18); b[1] = (uint8_t)(0x80 | (c >> 12 & 63)); b[2] = (uint8_t)(0x80 | (c >> 6 & 63)); b[3] = (uint8_t)(0x80 | (c & 63)); n = 4; }
    text(d, b, n);
}
static inline int hex4(P *s, uint32_t *c) {
    if (s->e - s->p < 4) return -1;
    uint32_t v = 0;
    for (int k = 0; k < 4; k++) {
        uint8_t h = *s->p++;
        v = v << 4 | (uint32_t)(h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : h >= 'A' && h <= 'F' ? h - 'A' + 10 : 99);
        if (v > 0xFFFF) return -1;
    }
    *c = v;
    return 0;
}
/* the length of a valid UTF-8 sequence at p (no surrogates, shortest form), 0: not valid */
static inline int seq(const uint8_t *p, const uint8_t *e) {
    uint8_t c = *p;
    if (c < 0x80) return 1;
    int n = c >= 0xC2 && c <= 0xDF ? 2 : c >= 0xE0 && c <= 0xEF ? 3 : c >= 0xF0 && c <= 0xF4 ? 4 : 0;
    if (!n || e - p < n) return 0;
    for (int k = 1; k < n; k++) if ((p[k] & 0xC0) != 0x80) return 0;
    if (c == 0xE0 && p[1] < 0xA0) return 0;
    if (c == 0xED && p[1] >= 0xA0) return 0;
    if (c == 0xF0 && p[1] < 0x90) return 0;
    if (c == 0xF4 && p[1] >= 0x90) return 0;
    return n;
}
int wj_utf8(const uint8_t *s, uint64_t n) { return vk()->utf8(s, n); }
int wj_lone(const uint8_t *s, uint64_t n) { for (uint64_t i = 0; i + 1 < n; i++) if (s[i] == 0xED && s[i + 1] >= 0xA0) return 1; return 0; }

static inline int string(P *s, uint64_t *a, uint64_t *b) {
    s->p++;                                                           /* the quote */
    uint64_t start = s->d->ntext;
    for (;;) {
        const uint8_t *q = s->p;
        while (q < s->e && *q != '"' && *q != '\\' && *q >= 0x20 && *q < 0x80) q++;
        if (q > s->p) { text(s->d, s->p, (uint64_t)(q - s->p)); s->p = q; }
        if (s->p >= s->e) return wj_fail(s, "unterminated string");
        uint8_t c = *s->p;
        if (c == '"') { s->p++; break; }
        if (c < 0x20) return wj_fail(s, "control character in a string");
        if (c >= 0x80) {
            int k = seq(s->p, s->e);
            if (!k) return wj_fail(s, "text is not UTF-8");
            text(s->d, s->p, (uint64_t)k);
            s->p += k;
            continue;
        }
        s->p++;                                                       /* backslash */
        if (s->p >= s->e) return wj_fail(s, "unterminated string");
        c = *s->p++;
        uint32_t u;
        switch (c) {
        case '"': case '\\': case '/': text(s->d, &c, 1); break;
        case 'b': utf8_put(s->d, 8); break;
        case 'f': utf8_put(s->d, 12); break;
        case 'n': utf8_put(s->d, 10); break;
        case 'r': utf8_put(s->d, 13); break;
        case 't': utf8_put(s->d, 9); break;
        case 'u':
            if (hex4(s, &u)) return wj_fail(s, "bad \\u escape");
            if (u >= 0xD800 && u < 0xDC00 && s->e - s->p >= 6 && s->p[0] == '\\' && s->p[1] == 'u') {
                const uint8_t *keep = s->p;
                uint32_t lo;
                s->p += 2;
                if (!hex4(s, &lo) && lo >= 0xDC00 && lo < 0xE000) { utf8_put(s->d, 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00)); break; }
                s->p = keep;
            }
            utf8_put(s->d, u);                                        /* a lone surrogate stays, as in Python */
            break;
        default: return wj_fail(s, "bad escape");
        }
    }
    *a = start;
    *b = s->d->ntext - start;
    return 0;
}
/* [-]digits[.digits], the way nearly all numbers are written: exact, because a whole number below 2^53 and a power of ten up to 10^22 are doubles, and one division rounds once.
 * 0: something else, or too long: strtod knows */
static inline int float_plain(const uint8_t *p, uint64_t n, double *v) {
    static const double ten[23] = {1, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
    const int neg = n && *p == '-';
    uint64_t m = 0, k = (uint64_t)neg, point = n;
    if (n - k < 1 || n - k > 19) return 0;
    for (; k < n; k++) { const uint8_t c = (uint8_t)(p[k] - '0'); if (c < 10) m = m * 10 + c; else if (p[k] == '.' && point == n) point = k; else return 0; }
    if (m > 1ull << 53 || (point < n && n - (uint64_t)neg == 1)) return 0;
    const double x = (double)m / ten[point < n ? n - point - 1 : 0];
    *v = neg ? -x : x;
    return 1;
}
static inline int number(P *s, uint64_t at) {
    const uint8_t *q = s->p;
    int neg = 0, real = 0;
    static const struct { const char *w; double v; } odd[] = {{"NaN", NAN}, {"Infinity", INFINITY}, {"-Infinity", -INFINITY}};
    for (int k = 0; s->d->loose && k < 3; k++) { const size_t n = strlen(odd[k].w); if ((size_t)(s->e - q) >= n && !memcmp(q, odd[k].w, n)) { s->d->node[at].t = WJ_FLOAT; s->d->node[at].v.f = odd[k].v; s->p += n; return 0; } }
    if (q < s->e && *q == '-') { q++; neg = 1; }
    if (q >= s->e || *q < '0' || *q > '9') return wj_fail(s, "bad value");
    if (*q == '0') q++; else while (q < s->e && *q >= '0' && *q <= '9') q++;
    if (q < s->e && *q == '.') { q++; if (q >= s->e || *q < '0' || *q > '9') return wj_fail(s, "bad number"); while (q < s->e && *q >= '0' && *q <= '9') q++; real = 1; }
    if (q < s->e && (*q == 'e' || *q == 'E')) {
        q++;
        if (q < s->e && (*q == '+' || *q == '-')) q++;
        if (q >= s->e || *q < '0' || *q > '9') return wj_fail(s, "bad number");
        while (q < s->e && *q >= '0' && *q <= '9') q++;
        real = 1;
    }
    char tmp[64], *big = NULL, *t = tmp;
    uint64_t len = (uint64_t)(q - s->p);
    if (len >= sizeof tmp) t = big = (char *)malloc(len + 1);
    if (!t) return wj_fail(s, "out of memory");
    memcpy(t, s->p, len); t[len] = 0;
    WJNode *nd = &s->d->node[at];
    if (real) { nd->t = WJ_FLOAT; if (!float_plain(s->p, len, &nd->v.f)) nd->v.f = strtod(t, NULL); }
    else {
        uint64_t m = 0; int over = 0;
        for (const char *c = t + neg; *c; c++) { if (m > (UINT64_MAX - 9) / 10) { over = 1; break; } m = m * 10 + (uint64_t)(*c - '0'); }
        if (!over && (neg ? m <= 1ull << 63 : m < 1ull << 63)) { nd->t = WJ_INT; nd->v.i = neg ? (int64_t)(0 - m) : (int64_t)m; }
        else { nd->t = WJ_BIG; nd->v.s.a = text(s->d, t, len); nd->v.s.b = len; }
    }
    free(big);
    s->p = q;
    return 0;
}
static inline int wj_key(P *s) {
    space(s);
    if (s->p >= s->e || *s->p != '"') return wj_fail(s, "a key must be a string");
    uint64_t k = add(s->d, WJ_STR), a, b;
    if (string(s, &a, &b)) return -1;
    s->d->node[k].v.s.a = a; s->d->node[k].v.s.b = b;
    space(s);
    if (s->p >= s->e || *s->p != ':') return wj_fail(s, "missing ':'");
    s->p++;
    return 0;
}
/* no call of itself: while a list or an object is open, its end holds the number of the one around it */
static inline int wj_value(P *s) {
    uint64_t up = UINT64_MAX;
    const int most = s->d->deep ? s->d->deep : 1000;
    for (;;) {
        space(s);
        if (s->p >= s->e) return wj_fail(s, "missing value");
        if (s->depth >= most) return wj_fail(s, "nested too deep");
        const uint8_t c = *s->p;
        if (c == '{' || c == '[') {
            const int obj = c == '{';
            const uint64_t at = add(s->d, obj ? WJ_OBJ : WJ_ARR);
            s->d->node[at].n = 0;
            s->p++;
            space(s);
            if (s->p < s->e && *s->p == (obj ? '}' : ']')) { s->p++; s->d->node[at].end = s->d->nnode; }
            else {
                s->d->node[at].end = up; up = at; s->depth++;
                if (obj && wj_key(s)) return -1;
                continue;
            }
        } else if (c == '"') {
            const uint64_t at = add(s->d, WJ_STR);
            uint64_t a, b;
            if (string(s, &a, &b)) return -1;
            s->d->node[at].v.s.a = a; s->d->node[at].v.s.b = b;
        } else if (s->e - s->p >= 4 && !memcmp(s->p, "null", 4)) { add(s->d, WJ_NULL); s->p += 4; }
        else if (s->e - s->p >= 4 && !memcmp(s->p, "true", 4)) { add(s->d, WJ_TRUE); s->p += 4; }
        else if (s->e - s->p >= 5 && !memcmp(s->p, "false", 5)) { add(s->d, WJ_FALSE); s->p += 5; }
        else { const uint64_t at = add(s->d, WJ_NULL); if (number(s, at)) return -1; }
        for (;;) {                                                    /* a value is complete: the next one, or the end of what is around it */
            if (up == UINT64_MAX) return 0;
            WJNode *q = &s->d->node[up];
            const int obj = q->t == WJ_OBJ;
            q->n += obj ? 2 : 1;
            space(s);
            if (s->p < s->e && *s->p == ',') { s->p++; if (obj && wj_key(s)) return -1; break; }
            if (s->p >= s->e || *s->p != (obj ? '}' : ']')) return wj_fail(s, obj ? "missing ',' or '}'" : "missing ',' or ']'");
            s->p++; s->depth--;
            const uint64_t around = q->end;
            q->end = s->d->nnode; up = around;
        }
    }
}
int64_t wj_parse(WJDoc *d, const uint8_t *p, uint64_t n) {
    P s = {d, p, p + n, 0};
    uint64_t at = d->nnode;
    d->err[0] = 0;
    if (n >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF) s.p += 3;          /* a byte order mark */
    if (wj_value(&s)) { d->nnode = at; return -1; }
    space(&s);
    if (s.p != s.e) { wj_fail(&s, "more after the value"); d->nnode = at; return -1; }
    return (int64_t)at;
}

/* ---------------------------------------------------------------- objects as dicts */

static inline uint64_t khash(const uint8_t *p, uint64_t n) { uint64_t h = 1469598103934665603ull; for (uint64_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull; return h; }
uint32_t wj_items(const WJDoc *d, uint64_t obj, uint64_t **keys, uint64_t **vals) {
    uint32_t n = d->node[obj].n / 2, m = 0;
    *keys = (uint64_t *)malloc((n + 1) * 8);
    *vals = (uint64_t *)malloc((n + 1) * 8);
    if (!*keys || !*vals) { fputs("vcol: out of memory\n", stderr); abort(); }
    uint64_t size = 16;
    while (size < 2ull * n) size *= 2;
    uint32_t *tab = n > 8 ? (uint32_t *)calloc(size, 4) : NULL;
    uint64_t i = obj + 1;
    for (uint32_t k = 0; k < n; k++) {
        uint64_t key = i, val = i + 1;
        i = d->node[val].end;
        const uint8_t *kp = d->text + d->node[key].v.s.a;
        uint64_t kn = d->node[key].v.s.b;
        int64_t same = -1;
        if (tab) {
            uint64_t at = khash(kp, kn) & (size - 1);
            for (; tab[at]; at = (at + 1) & (size - 1)) {
                uint32_t j = tab[at] - 1;
                const WJNode *q = &d->node[(*keys)[j]];
                if (q->v.s.b == kn && !memcmp(d->text + q->v.s.a, kp, kn)) { same = j; break; }
            }
            if (same < 0) tab[at] = m + 1;
        } else
            for (uint32_t j = 0; j < m && same < 0; j++) { const WJNode *q = &d->node[(*keys)[j]]; if (q->v.s.b == kn && !memcmp(d->text + q->v.s.a, kp, kn)) same = j; }
        if (same >= 0) (*vals)[same] = val;
        else { (*keys)[m] = key; (*vals)[m] = val; m++; }
    }
    free(tab);
    return m;
}

/* ---------------------------------------------------------------- writing */

int wj_quote(const uint8_t *k, uint64_t n, int ascii, WJBuf *b) {
    static const char hex[] = "0123456789abcdef";
    b->p = (uint8_t *)wj_grow(b->p, &b->cap, b->n + 12 * n + 3, 1);
    uint8_t *o = b->p + b->n;
    *o++ = '"';
    for (uint64_t i = 0; i < n;) {
        uint32_t c = k[i];
        unsigned more = c < 0x80 ? 0 : c >> 5 == 6 ? 1 : c >> 4 == 14 ? 2 : c >> 3 == 30 ? 3 : 9;
        if (more > n - i - 1) return -1;
        const uint8_t *start = k + i;
        i++;
        if (more) { c &= 0x3Fu >> more; for (unsigned j = 0; j < more; j++) c = c << 6 | (k[i++] & 63); }
        const char *two = c == '"' ? "\\\"" : c == '\\' ? "\\\\" : c == '\n' ? "\\n" : c == '\r' ? "\\r" : c == '\t' ? "\\t" : c == '\f' ? "\\f" : c == '\b' ? "\\b" : NULL;
        if (two) { *o++ = (uint8_t)two[0]; *o++ = (uint8_t)two[1]; continue; }
        if (c >= 32 && c < 127) { *o++ = (uint8_t)c; continue; }
        int surrogate = c >= 0xD800 && c < 0xE000;
        if (!ascii && c >= 0x80) {
            if (surrogate) return -1;                                 /* Python could not encode it as UTF-8 */
            memcpy(o, start, more + 1); o += more + 1;
            continue;
        }
        uint32_t u[2] = {c, 0};
        unsigned parts = 1;
        if (c > 0xFFFF) { u[0] = 0xD800 + ((c - 0x10000) >> 10); u[1] = 0xDC00 + ((c - 0x10000) & 1023); parts = 2; }
        for (unsigned j = 0; j < parts; j++) { *o++ = '\\'; *o++ = 'u'; for (int q = 12; q >= 0; q -= 4) *o++ = (uint8_t)hex[u[j] >> q & 15]; }
    }
    *o++ = '"';
    b->n = (uint64_t)(o - b->p);
    return 0;
}
/* The fewest digits that give x back, the nearest of those: dg without zeros at the end, and the decimal exponent of the first one. x is positive and finite.
 * From 1e-11 to 1e17 in whole numbers without any rounding: x = m * 2^q, and x * 10^s = m * 5^s * 2^(q + s) has 17 digits before the point */
static int float_digits(double x, char dg[24], int *e) {
    uint64_t u;
    memcpy(&u, &x, 8);
    const int be = (int)(u >> 52);
    const uint64_t frac = u & ((1ull << 52) - 1);
    if (x >= 1e-11 && x < 1e17 && frac) {                             /* frac 0: the doubles below are nearer than those above, which the long way knows */
        const uint64_t m = frac | 1ull << 52, e16 = 10000000000000000ull;
        const int q = be - 1075;
        int s = 16 - (int)floor((be - 1023) * 0.30102999566398120);  /* one too many at times */
        for (int turn = 0; turn < 3 && s >= 0 && s <= 27; turn++) {
            uint64_t five = 1;
            for (int k = 0; k < s; k++) five *= 5;                    /* 5^27 < 2^63 */
            unsigned __int128 p = (unsigned __int128)m * five * 2, h = five;      /* twice x * 10^s, and what lies between x and the middle to the next double, in 1/2^t */
            int t = 1 - q - s;
            if (t < 1) { p <<= 1 - t; h <<= 1 - t; t = 1; }
            const uint64_t d = (uint64_t)(p >> t);
            if (d >= 10 * e16) { s--; continue; }
            if (d < e16) { s++; continue; }
            const unsigned __int128 one = (unsigned __int128)1 << t, rest = p & (one - 1);
            uint64_t r = 0;
            for (uint32_t unit = 100; unit; unit /= 10) {             /* 15 digits, 16, 17. Whatever 15 digits give back has no shorter or other form */
                const uint64_t low = d % unit, half = unit / 2;
                int up;
                r = d / unit;
                if (unit > 1) up = low > half || (low == half && rest) || (low == half && !rest && r & 1); else up = rest > one / 2 || (rest == one / 2 && r & 1);
                r = (r + (uint64_t)up) * unit;
                if (unit == 1) break;
                const unsigned __int128 v = (unsigned __int128)r << t, off = v > p ? v - p : p - v;
                if (off < h || (off == h && !(m & 1))) break;
            }
            int n = 0, z = 0;
            char w[24];
            while (r % 10 == 0) { r /= 10; z++; }
            for (; r; r /= 10) w[n++] = (char)('0' + r % 10);
            for (int k = 0; k < n; k++) dg[k] = w[n - 1 - k];
            *e = n + z - 1 - s;
            return n;
        }
    }
    char t[40];
    for (int p = x < 1e-300 ? 1 : 15; p <= 17; p++) { snprintf(t, sizeof t, "%.*e", p - 1, x); if (strtod(t, NULL) == x) break; }
    int nd = 0;
    const char *c = t;
    for (; *c && *c != 'e'; c++) if (*c >= '0' && *c <= '9') dg[nd++] = *c;
    *e = atoi(c + 1);
    while (nd > 1 && dg[nd - 1] == '0') nd--;
    return nd;
}
void wj_float(double x, WJBuf *out) {
    if (isnan(x)) { wjb_put(out, "NaN", 3); return; }
    if (isinf(x)) { if (x < 0) wjb_put(out, "-Infinity", 9); else wjb_put(out, "Infinity", 8); return; }
    if (x == 0) { if (signbit(x)) wjb_put(out, "-0.0", 4); else wjb_put(out, "0.0", 3); return; }
    char dg[24] = "0";
    int e;
    const int neg = x < 0, nd = float_digits(fabs(x), dg, &e);
    char o[48]; int n = 0;
    if (neg) o[n++] = '-';
    if (e >= -4 && e < 16) {
        if (e < 0) { o[n++] = '0'; o[n++] = '.'; for (int k = 0; k < -e - 1; k++) o[n++] = '0'; for (int k = 0; k < nd; k++) o[n++] = dg[k]; }
        else {
            for (int k = 0; k <= e; k++) o[n++] = k < nd ? dg[k] : '0';
            o[n++] = '.';
            if (nd > e + 1) for (int k = e + 1; k < nd; k++) o[n++] = dg[k]; else o[n++] = '0';
        }
    } else {
        o[n++] = dg[0];
        if (nd > 1) { o[n++] = '.'; for (int k = 1; k < nd; k++) o[n++] = dg[k]; }
        n += snprintf(o + n, sizeof o - n, "e%c%02d", e < 0 ? '-' : '+', e < 0 ? -e : e);
    }
    wjb_put(out, o, (uint64_t)n);
}
static int wj_out(const WJDoc *d, uint64_t i, int ascii, WJBuf *out, int depth) {
    if (depth > 1000) return -1;
    const WJNode *q = &d->node[i];
    switch (q->t) {
    case WJ_NULL: wjb_put(out, "null", 4); return 0;
    case WJ_FALSE: wjb_put(out, "false", 5); return 0;
    case WJ_TRUE: wjb_put(out, "true", 4); return 0;
    case WJ_INT: wj_int(q->v.i, out); return 0;
    case WJ_BIG: wjb_put(out, d->text + q->v.s.a, q->v.s.b); return 0;
    case WJ_FLOAT: if (!d->loose && !isfinite(q->v.f)) return -1; wj_float(q->v.f, out); return 0;          /* allow_nan=False */
    case WJ_STR: return wj_quote(d->text + q->v.s.a, q->v.s.b, ascii, out);
    case WJ_ARR: {
        wjb_put(out, "[", 1);
        uint64_t c = i + 1;
        for (uint32_t k = 0; k < q->n; k++) { if (k) wjb_put(out, ",", 1); if (wj_out(d, c, ascii, out, depth + 1)) return -1; c = d->node[c].end; }
        wjb_put(out, "]", 1);
        return 0;
    }
    case WJ_OBJ: {
        uint64_t *keys, *vals;
        uint32_t m = wj_items(d, i, &keys, &vals);
        int rc = 0;
        wjb_put(out, "{", 1);
        for (uint32_t k = 0; k < m && !rc; k++) {
            if (k) wjb_put(out, ",", 1);
            rc = wj_quote(d->text + d->node[keys[k]].v.s.a, d->node[keys[k]].v.s.b, ascii, out);
            wjb_put(out, ":", 1);
            if (!rc) rc = wj_out(d, vals[k], ascii, out, depth + 1);
        }
        wjb_put(out, "}", 1);
        free(keys); free(vals);
        return rc;
    }
    }
    return -1;
}
int wj_dump(const WJDoc *d, uint64_t i, int ascii, WJBuf *out) { return wj_out(d, i, ascii, out, 0); }
