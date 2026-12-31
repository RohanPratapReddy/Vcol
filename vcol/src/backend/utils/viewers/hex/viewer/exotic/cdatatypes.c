/* cdatatypes.c: whole numbers and floats, in either order. The bytes are put together one by one: no pointer is ever turned into one of another type */
static const HxNum hx_num[] = {{"i8", 1, 'i'}, {"u8", 1, 'u'}, {"i16", 2, 'i'}, {"u16", 2, 'u'}, {"i24", 3, 'i'}, {"u24", 3, 'u'}, {"i32", 4, 'i'}, {"u32", 4, 'u'}, {"i64", 8, 'i'}, {"u64", 8, 'u'}, {"f16", 2, 'h'}, {"bf16", 2, 'b'}, {"f32", 4, 's'}, {"f64", 8, 'f'}};
#define HX_NUMS (sizeof hx_num / sizeof *hx_num)

static uint64_t hx_load(const uint8_t *p, uint32_t n, int be) { uint64_t v = 0; for (uint32_t k = 0; k < n; k++) v = v << 8 | p[be ? k : n - 1 - k]; return v; }
static void hx_store(uint64_t v, uint32_t n, int be, uint8_t *o) { for (uint32_t k = 0; k < n; k++) o[be ? n - 1 - k : k] = (uint8_t)(v >> 8 * k); }
/* floats by hand: e bits of the exponent, m of the fraction */
static void hx_shape(char kind, int *e, int *m) { *e = kind == 'h' ? 5 : kind == 'f' ? 11 : 8; *m = kind == 'h' ? 10 : kind == 'b' ? 7 : kind == 's' ? 23 : 52; }
static double hx_unpack(uint64_t v, char kind) {
    int e, m; hx_shape(kind, &e, &m);
    const uint64_t f = v & ((1ull << m) - 1); const int x = (int)(v >> m & ((1u << e) - 1)), top = (1 << e) - 1, bias = top >> 1; const double sign = v >> (e + m) & 1 ? -1.0 : 1.0;
    if (x == top) return f ? (double)NAN : sign * (double)INFINITY;
    return sign * (x ? ldexp((double)(f | 1ull << m), x - bias - m) : ldexp((double)f, 1 - bias - m));
}
static uint64_t hx_pack(double d, char kind) {                        /* the nearest one; of two, the even one */
    int e, m, x; hx_shape(kind, &e, &m);
    const uint64_t sign = (uint64_t)(signbit(d) != 0) << (e + m), inf = ((1ull << e) - 1) << m; const int bias = (1 << (e - 1)) - 1; const double a = fabs(d);
    if (isnan(d)) return inf | 1ull << (m - 1);
    if (a == 0) return sign;
    if (isinf(d)) return sign | inf;
    (void)frexp(a, &x); x--;
    if (x > bias) return sign | inf;
    if (x < 1 - bias) x = 1 - bias;
    const uint64_t r = (uint64_t)nearbyint(ldexp(a, m - x)), v = r < 1ull << m ? r : ((uint64_t)(x + bias) << m) + (r - (1ull << m));      /* rounded up, it is by itself the next power */
    return sign | (v > inf ? inf : v);
}
static void hx_float_text(uint64_t v, char kind, WJBuf *o, const char **note) {      /* the shortest text that gives the same bits again */
    int e, m; hx_shape(kind, &e, &m); const double d = hx_unpack(v, kind); char t[48];
    const uint64_t rest = v & ((1ull << (e + m)) - 1);
    if (isnan(d)) { vu_f(o, "NaN (0x%0*llX)", (e + m + 1) / 4, VU_U(v)); return; }
    if (isinf(d)) { vu_s(o, d < 0 ? "-Inf" : "+Inf"); return; }
    if (!rest) { vu_s(o, v ? "-0" : "0"); return; }
    if (rest < 1ull << m) *note = "subnormal";
    for (int k = 1; k < 18; k++) { snprintf(t, sizeof t, "%.*g", k, d); if (hx_pack(strtod(t, NULL), kind) == v) break; }
    vu_s(o, t);
}
static void hx_num_text(const HxNum *k, uint64_t v, WJBuf *o, const char **note) {
    if (k->kind == 'u') vu_f(o, "%llu", VU_U(v));
    else if (k->kind == 'i') { const int up = 64 - 8 * k->n; const int64_t s = up ? (int64_t)((v ^ 1ull << (8 * k->n - 1)) - (1ull << (8 * k->n - 1))) : (int64_t)v; vu_f(o, "%lld", (long long)s); }
    else hx_float_text(v, k->kind, o, note);
}
static const HxNum *hx_num_find(const char *name, int *be) {          /* u32, u32le, u32be */
    size_t n = strlen(name); *be = 0;
    if (n > 2 && (!strcmp(name + n - 2, "le") || !strcmp(name + n - 2, "be"))) { *be = name[n - 2] == 'b'; n -= 2; }
    for (size_t k = 0; k < HX_NUMS; k++) if (strlen(hx_num[k].name) == n && !memcmp(hx_num[k].name, name, n)) return &hx_num[k];
    return NULL;
}
static const char *hx_num_read(const HxNum *k, const char *t, uint64_t *v) {      /* a number as somebody types it, also 0x.. */
    char *end = NULL; const uint32_t bits = 8u * k->n;
    while (*t == ' ') t++;
    if (!*t) return "a number is missing";
    errno = 0;
    if (k->kind == 'i' || k->kind == 'u') {
        const int minus = *t == '-', hex = t[minus] == '0' && (t[minus + 1] | 32) == 'x'; if (*t == '+' || (minus && t[1] == '-') || t[minus] == ' ') return "this is no whole number";
        const unsigned long long a = strtoull(t + minus, &end, hex ? 16 : 10);
        while (end && *end == ' ') end++;
        if (!end || end == t + minus || *end) return "this is no whole number";
        const uint64_t top = bits == 64 ? UINT64_MAX : (1ull << bits) - 1;
        if (errno || a > top || (k->kind == 'u' && minus && a) || (k->kind == 'i' && (minus ? a > 1ull << (bits - 1) : !hex && a >= 1ull << (bits - 1)))) return "the number does not fit";      /* 0xFF for i8 is its bits */
        *v = (minus ? 0 - (uint64_t)a : (uint64_t)a) & top; return NULL;
    }
    const double d = strtod(t, &end);
    while (*end == ' ') end++;
    if (end == t || *end) return "this is no number";
    *v = hx_pack(d, k->kind);
    return isfinite(d) ? isinf(hx_unpack(*v, k->kind)) ? "the number is too large" : NULL : errno == ERANGE ? "the number is too large" : NULL;
}
/* LEB128: seven bits per byte, the lowest first; the highest bit says that another byte follows. -> bytes, 0: it is cut off, -1: more than 64 bits */
static int hx_leb_get(const uint8_t *p, uint64_t n, int sign, uint64_t *v) {
    uint64_t r = 0;
    for (uint32_t k = 0; k < 10; k++) {
        if (k >= n) return 0;
        const uint8_t b = p[k];
        if (k == 9 && b != 0 && !(b == 1 && !sign) && !(b == 0x7F && sign)) return -1;
        r |= (uint64_t)(b & 127) << (7 * k);
        if (!(b & 128)) { if (sign && b & 64 && k < 9) r |= UINT64_MAX << (7 * (k + 1)); *v = r; return (int)k + 1; }
    }
    return -1;
}
static void hx_leb_put(uint64_t v, int sign, WJBuf *o) {              /* as short as it can be */
    for (;;) {
        const uint8_t b = (uint8_t)(v & 127); const uint64_t rest = sign && v >> 63 ? v >> 7 | UINT64_MAX << 57 : v >> 7;
        const int last = sign ? (rest == 0 && !(b & 64)) || (rest == UINT64_MAX && b & 64) : rest == 0; const uint8_t c = (uint8_t)(last ? b : b | 128); wjb_put(o, &c, 1);
        if (last) return;
        v = rest;
    }
}
