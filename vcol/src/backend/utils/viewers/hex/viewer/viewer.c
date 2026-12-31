/* viewer.c: see viewer.h. Part of vcol.c, through ../hex.c */

static const HxEnc hx_enc[] = {
    {"ascii", 1, 1, hx_ascii_get, hx_ascii_put, 0}, {"iso-8859-1", 1, 1, hx_latin1_get, hx_latin1_put, 0}, {"windows-1252", 1, 1, hx_win1252_get, hx_win1252_put, 0}, {"ebcdic-037", 1, 1, hx_037_get, hx_037_put, 0}, {"ebcdic-1047", 1, 1, hx_1047_get, hx_1047_put, 0},
    {"utf-8", 1, 0, hx_utf8_get, hx_utf8_put, 'u'}, {"utf-16le", 2, 0, hx_utf16le_get, hx_utf16le_put, 'w'}, {"utf-16be", 2, 0, hx_utf16be_get, hx_utf16be_put, 'w'}, {"utf-32le", 4, 0, hx_utf32le_get, hx_utf32le_put, 0}, {"utf-32be", 4, 0, hx_utf32be_get, hx_utf32be_put, 0},
    {"shift-jis", 1, 0, hx_sjis_get, hx_sjis_put, 'd'}, {"euc-kr", 1, 0, hx_euckr_get, hx_euckr_put, 'd'}, {"gb18030", 1, 0, hx_gb_get, hx_gb_put, 'd'}, {"big5", 1, 0, hx_big5_get, hx_big5_put, 'd'},
    {"cesu-8", 1, 0, hx_cesu8_get, hx_halves_put, 'u'}, {"mutf-8", 1, 0, hx_mutf8_get, hx_mutf8_put, 'u'}, {"utf-7", 1, 0, NULL, NULL, 0}};
#define HX_ENCS (sizeof hx_enc / sizeof *hx_enc)
static const HxForm hx_form[] = {{"hex", hx_hex_put, hx_hex_get}, {"hex-small", hx_small_put, hx_hex_get}, {"hex-spaced", hx_spaced_put, hx_hex_get}, {"c", hx_c_put, hx_hex_get}, {"escaped", hx_escaped_put, hx_hex_get}, {"base64", hx_base64_put, hx_base64_get}, {"base32", hx_base32_put, hx_base32_get},
    {"base58", hx_base58_put, hx_base58_get}, {"ascii85", hx_ascii85_put, hx_ascii85_get}, {"base85", hx_base85_put, hx_base85_get}, {"percent", hx_percent_put, hx_percent_get}, {"html", hx_html_put, hx_html_get}, {"quoted-printable", hx_quoted_put, hx_quoted_get}};
#define HX_FORMS (sizeof hx_form / sizeof *hx_form)
static const HxEnc *hx_enc_find(const char *name) { for (size_t k = 0; k < HX_ENCS; k++) if (!strcmp(name, hx_enc[k].name)) return &hx_enc[k]; return NULL; }
static const HxForm *hx_form_find(const char *name) { for (size_t k = 0; k < HX_FORMS; k++) if (!strcmp(name, hx_form[k].name)) return &hx_form[k]; return NULL; }
static HxChar hx_next(const HxEnc *e, const uint8_t *p, uint64_t n) { HxChar c = {0, 0, 1, NULL}; e->get(p, n, &c); return c; }

/* bytes -> UTF-8, each wrong stretch as U+FFFD. -> how many of them */
static uint32_t hx_text(const HxEnc *e, const uint8_t *p, uint64_t n, WJBuf *o) {
    uint32_t wrong = 0;
    if (!e->get) return hx_utf7_read(p, n, o);
    for (uint64_t k = 0; k < n;) { const HxChar c = hx_next(e, p + k, n - k); wrong += c.why != NULL; mdv_put(o, c.cp); if (c.cp2) mdv_put(o, c.cp2); k += c.n; }
    return wrong;
}
/* UTF-8 -> bytes. -> what is wrong; then *at is the place of the character that cannot be written */
static const char *hx_from_text(const HxEnc *e, const uint8_t *s, uint64_t n, WJBuf *o, uint64_t *at) {
    if (!e->put) { hx_utf7_write(s, n, o); return NULL; }
    for (uint64_t k = 0; k < n;) {
        uint32_t c = 0; uint8_t b[8]; const uint64_t l = mdv_cp(s + k, n - k, &c); const int m = e->put(c, b);
        if (!m) { *at = k; return "a character that this encoding does not have"; }
        wjb_put(o, b, (uint64_t)m); k += l;
    }
    return NULL;
}

/* ================================================================ the window */

/* p printable, s blank, z zero, c control, x: no character of this encoding, or none that can be seen */
static char hx_kind(const HxChar *c) { return c->why ? 'x' : !c->cp ? 'z' : c->cp == ' ' ? 's' : c->cp < 32 || (c->cp >= 127 && c->cp < 161) ? 'c' : c->cp == 0xAD ? 'x' : 'p'; }
static void hx_rows(const HxEnc *e, const uint8_t *p, uint64_t n, WJBuf *o) {      /* one sign per byte in all three, so that the columns stay */
    WJBuf t = {NULL, 0, 0}, k = {NULL, 0, 0};
    for (uint64_t i = 0; i < n; i++) { const HxChar c = hx_next(e, p + i, 1); const char s = hx_kind(&c); wjb_put(&k, &s, 1); if (s == 'p') mdv_put(&t, c.cp); else vu_s(&t, s == 's' ? " " : "."); }
    vu_s(o, "\"hex\":\""); hx_hex(p, n, "", "", 0, o); vu_s(o, "\",\"text\":"); wj_quote(t.p ? t.p : (const uint8_t *)"", t.n, 0, o); vu_s(o, ",\"kinds\":\""); if (n) wjb_put(o, k.p, k.n); vu_s(o, "\"");
    free(t.p); free(k.p);
}
/* characters of any length: [[n,"text"],[n,null,"why"],[n,"two characters","pair"]]: each character of a text has n bytes. p[from..to) are to be shown, up to n they may be read. -> where it ended */
static uint64_t hx_chars(const HxEnc *e, const uint8_t *p, uint64_t from, uint64_t to, uint64_t n, WJBuf *o) {
    WJBuf t = {NULL, 0, 0}; uint32_t run = 0; int any = 0; uint64_t k = from;
    vu_s(o, "[");
    for (;;) {
        const int more = k < to; const HxChar c = more ? hx_next(e, p + k, n - k) : (HxChar){0, 0, 0, NULL}; const int plain = more && !c.why && !c.cp2;
        if (run && !(plain && c.n == run)) { vu_f(o, any++ ? ",[%u," : "[%u,", run); wj_quote(t.p, t.n, 0, o); vu_s(o, "]"); t.n = 0; run = 0; }
        if (!more) break;
        if (plain) { run = c.n; mdv_put(&t, c.cp); }
        else if (c.why) { vu_f(o, any++ ? ",[%u,null," : "[%u,null,", c.n); vu_q(o, c.why); vu_s(o, "]"); }
        else { WJBuf w = {NULL, 0, 0}; mdv_put(&w, c.cp); mdv_put(&w, c.cp2); vu_f(o, any++ ? ",[%u," : "[%u,", c.n); wj_quote(w.p, w.n, 0, o); vu_s(o, ",\"pair\"]"); free(w.p); }
        k += c.n;
    }
    vu_s(o, "]"); free(t.p); return k;
}
#define HX_BACK 4096
/* p[at] is where somebody wants to begin, before it lies what comes before. -> the beginning of the character there. *sure 0: it may be another one */
static uint64_t hx_start(const HxEnc *e, const uint8_t *p, uint64_t at, uint64_t n, int whole, int *sure) {      /* whole: p[0] is the beginning of the file */
    uint64_t k = at; *sure = 1;
    if (at >= n) return at;
    if (e->back == 'w') { if (at > 1) { const HxChar c = hx_next(e, p + at - 2, n - at + 2); if (!c.why && c.n == 4) return at - 2; } return at; }
    if (e->back == 'u') {
        for (int i = 0; i < 5 && k; i++) {                            /* at most six bytes, two halves of three */
            k--;
            if ((p[k] & 0xC0) == 0x80) continue;
            const HxChar c = hx_next(e, p + k, n - k);
            if (!c.why && k + c.n > at) return k;
            if (k + 3 <= at) break;
        }
        return at;
    }
    if (e->back != 'd') return at;
    while (k && p[k - 1] >= 0x30) k--;                                /* such a byte is never a part of another character */
    if (!k && !whole) *sure = 0;
    while (k < at) { const HxChar c = hx_next(e, p + k, n - k); if (k + c.n > at) break; k += c.n; }
    return k;
}

/* ================================================================ the inspector */

static void hx_value(WJBuf *o, int any, const char *name, const char *type, uint32_t n, const WJBuf t[2], const char *const note[2]) {
    static const char *const side[] = {"le", "be"};
    vu_s(o, any ? ",{\"name\":" : "{\"name\":"); vu_q(o, name); vu_s(o, ",\"type\":"); vu_q(o, type); vu_f(o, ",\"n\":%u", n);
    for (int k = 0; k < 2; k++) { vu_f(o, ",\"%s\":", side[k]); if (t[k].n) wj_quote(t[k].p, t[k].n, 0, o); else vu_s(o, "null"); if (note[k]) { vu_f(o, ",\"%s_note\":", side[k]); vu_q(o, note[k]); } }
    vu_s(o, "}");
}
/* a whole number as a place in the file: counted from its beginning, and from here */
static void hx_place(const char *side, uint64_t v, int minus, uint64_t at, uint64_t size, WJBuf *o) {
    const int away = minus ? 0 - v <= at : v <= size - at; vu_f(o, ",\"%s_to\":[", side); if (!minus && v <= size) vu_f(o, "%llu,", VU_U(v)); else vu_s(o, "null,"); if (away) vu_f(o, "%llu]", VU_U(at + v)); else vu_s(o, "null]");
}
static void hx_first(const char *as, int any, const uint8_t *p, uint64_t n, WJBuf *o) {      /* the first character in an encoding */
    const HxChar c = hx_next(hx_enc_find(as), p, n); vu_f(o, any ? ",{\"as\":\"%s\",\"n\":%u" : "{\"as\":\"%s\",\"n\":%u", as, c.n);
    if (c.why) { vu_s(o, ",\"text\":null,\"why\":"); vu_q(o, c.why); } else { WJBuf t = {NULL, 0, 0}; mdv_put(&t, c.cp); vu_s(o, ",\"text\":"); wj_quote(t.p, t.n, 0, o); vu_f(o, ",\"code\":\"U+%04X\"", c.cp); free(t.p); }
    vu_s(o, "}");
}
/* what stands at p, which is byte `at` of a file with `size`; size UINT64_MAX: of no file. null: there are not enough bytes */
static void hx_inspect(const uint8_t *p, uint64_t n, uint64_t at, uint64_t size, WJBuf *o) {
    const char *note[2] = {NULL, NULL}; const HxEnc *e = hx_enc_find("utf-8");
    vu_s(o, "\"numbers\":[");
    for (size_t k = 0; k < HX_NUMS; k++) {
        WJBuf t[2] = {{NULL, 0, 0}, {NULL, 0, 0}}; note[0] = note[1] = NULL;
        for (int be = 0; be < 2 && hx_num[k].n <= n; be++) hx_num_text(&hx_num[k], hx_load(p, hx_num[k].n, be), &t[be], &note[be]);
        hx_value(o, k > 0, hx_num[k].name, hx_num[k].name, hx_num[k].n, t, note); free(t[0].p); free(t[1].p);
        if (hx_num[k].kind != 'i' && hx_num[k].kind != 'u') continue;
        o->n--;                                                       /* the bracket: a whole number also as hexadecimal, and where it points to */
        for (int be = 0; be < 2 && hx_num[k].n <= n; be++) {
            const uint64_t v = hx_load(p, hx_num[k].n, be); const int bits = 8 * hx_num[k].n, minus = hx_num[k].kind == 'i' && v >> (bits - 1) & 1;
            vu_f(o, ",\"%s_hex\":\"%0*llX\"", be ? "be" : "le", bits / 4, VU_U(v)); if (size != UINT64_MAX) hx_place(be ? "be" : "le", minus && bits < 64 ? v | UINT64_MAX << bits : v, minus, at, size, o);
        }
        vu_s(o, "}");
    }
    for (int sign = 1; sign >= 0; sign--) {                           /* as long as its own bytes say; it has no order */
        uint64_t v = 0; const int l = hx_leb_get(p, n, sign, &v); const char *const name = sign ? "leb128" : "uleb128"; vu_f(o, ",{\"name\":\"%s\",\"type\":\"%s\",\"n\":%d", name, name, l > 0 ? l : 0);
        if (l > 0) { if (sign) vu_f(o, ",\"value\":\"%lld\"", (long long)(int64_t)v); else vu_f(o, ",\"value\":\"%llu\"", VU_U(v)); vu_f(o, ",\"hex\":\"%llX\"", VU_U(v)); if (size != UINT64_MAX) hx_place("value", v, sign && v >> 63, at, size, o); } else { vu_s(o, ",\"value\":null,\"why\":"); vu_q(o, l ? "more than 64 bits" : HX_CUT); }
        vu_s(o, "}");
    }
    vu_s(o, "],\"times\":["); note[0] = note[1] = NULL;
    for (size_t k = 0; k < HX_TIMES; k++) {
        WJBuf t[2] = {{NULL, 0, 0}, {NULL, 0, 0}};
        for (int be = 0; be < 2 && hx_time[k].n <= n; be++) hx_time_text(k, p, be, &t[be]);
        hx_value(o, k > 0, hx_time[k].name, hx_time[k].type, hx_time[k].n, t, note); free(t[0].p); free(t[1].p);
    }
    vu_s(o, "],\"bits\":");
    if (!n) { vu_s(o, "null,\"characters\":[],\"character\":null"); return; }
    vu_s(o, "\""); hx_bits(*p, o); vu_s(o, "\",\"byte\":"); if (hx_control(*p) && *p < 128) vu_q(o, hx_control(*p)); else vu_s(o, "null");
    static const char *const as[] = {"utf-8", "windows-1252", "utf-16le", "utf-16be"}; vu_s(o, ",\"characters\":["); for (int k = 0; k < 4; k++) hx_first(as[k], k, p, n, o);
    const HxChar c = hx_next(e, p, n);
    vu_f(o, "],\"character\":{\"n\":%u", c.n);
    if (c.why) { vu_s(o, ",\"why\":"); vu_q(o, c.why); }
    else {
        WJBuf t = {NULL, 0, 0}; mdv_put(&t, c.cp);
        vu_f(o, ",\"code\":\"U+%04X\",\"text\":", c.cp); wj_quote(t.p, t.n, 0, o); vu_s(o, ",\"utf8\":\""); hx_hex(t.p, t.n, "", " ", 0, o); vu_s(o, "\""); free(t.p);
        if (hx_control(c.cp)) { vu_s(o, ",\"name\":"); vu_q(o, hx_control(c.cp)); }
    }
    vu_s(o, "}");
}
static void hx_texts(const HxEnc *only, const uint8_t *p, uint64_t n, WJBuf *o) {      /* the same bytes in one encoding, or in all */
    int any = 0;
    vu_s(o, "[");
    for (size_t k = 0; k < HX_ENCS; k++) {
        WJBuf t = {NULL, 0, 0};
        if (only && only != &hx_enc[k]) continue;
        const uint32_t wrong = hx_text(&hx_enc[k], p, n, &t);
        vu_s(o, any++ ? ",{\"as\":" : "{\"as\":"); vu_q(o, hx_enc[k].name); vu_s(o, ",\"text\":"); wj_quote(t.p ? t.p : (const uint8_t *)"", t.n, 0, o); vu_f(o, ",\"wrong\":%u}", wrong); free(t.p);
    }
    vu_s(o, "]");
}

/* ================================================================ for a terminal */

/* 00000100  4D 5A 90 00 ..  ..  |MZ..|   */
static void hx_show(const HxEnc *e, const uint8_t *p, uint64_t n, uint64_t at, uint32_t row, int digits, int colour, WJBuf *o) {
    for (uint64_t k = 0; k < n; k += row) {
        const uint32_t have = n - k < row ? (uint32_t)(n - k) : row; char set = 0;
        vu_f(o, "%0*llX ", digits, VU_U(at + k));
        for (int half = 0; half < 2; half++) {                        /* the bytes, then the text */
            if (half) vu_s(o, "  |");
            for (uint32_t i = 0; i < (half ? have : row); i++) {
                if (!half && i % 8 == 0) vu_s(o, " ");
                if (i >= have) { vu_s(o, i + 1 < row ? "   " : "  "); continue; }
                const HxChar c = hx_next(e, p + k + i, 1); const char s = hx_kind(&c);
                if (colour && s != set) { vu_s(o, s == 'p' ? "\x1b[0m" : s == 's' || s == 'c' ? "\x1b[0;36m" : s == 'z' ? "\x1b[0;2m" : "\x1b[0;33m"); set = s; }
                if (!half) { hx_hex(p + k + i, 1, "", "", 0, o); if (i + 1 < row) vu_s(o, " "); }
                else if (s == 'p') mdv_put(o, c.cp); else vu_s(o, s == 's' ? " " : ".");
            }
            if (colour && set) { vu_s(o, "\x1b[0m"); set = 0; }
        }
        vu_s(o, "|\n");
    }
}
