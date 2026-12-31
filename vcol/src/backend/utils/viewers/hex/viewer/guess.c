/* guess.c: whole texts between UTF-8 and the other encodings, for the parts that show text (../../md, ../../text), and which encoding a file may be in. Part of vcol.c, through ../hex.c
 *
 * A mark at the beginning says it for certain, and so does UTF-8 with other characters than those of ASCII. Everything else is a guess, and is called one: a file does not say it, and many bytes are a text in several encodings. */

static const char *hx_name(const char *as) { const HxEnc *e = hx_enc_find(as); return e && e->get ? e->name : NULL; }      /* NULL: there is none, or it is none for whole files */
/* the mark at the beginning -> the encoding, NULL: there is none */
static const char *hx_mark(const uint8_t *p, uint64_t n, uint32_t *l) {
    static const struct { const char *b; uint32_t n; const char *as; } m[] = {{"\xFF\xFE\0\0", 4, "utf-32le"}, {"\0\0\xFE\xFF", 4, "utf-32be"}, {"\xEF\xBB\xBF", 3, "utf-8"}, {"\xFF\xFE", 2, "utf-16le"}, {"\xFE\xFF", 2, "utf-16be"}, {"\x84\x31\x95\x33", 4, "gb18030"}};
    for (size_t k = 0; k < sizeof m / sizeof *m; k++) if (n >= m[k].n && !memcmp(p, m[k].b, m[k].n) && !(k == 0 && n % 4)) { *l = m[k].n; return m[k].as; }
    *l = 0; return NULL;
}
static uint32_t hx_mark_put(const char *as, uint8_t o[8]) { const HxEnc *e = hx_enc_find(as); return e && e->put && (!strncmp(as, "utf-", 4) || !strcmp(as, "gb18030")) ? (uint32_t)e->put(0xFEFF, o) : 0; }      /* 0: this encoding has none */
/* -> the first byte that is no character (or is a zero), -1: there is none. as: a name of hx_name */
static int64_t hx_to_utf8(const char *as, const uint8_t *p, uint64_t n, WJBuf *o) {
    const HxEnc *e = hx_enc_find(as); int64_t wrong = -1;
    for (uint64_t k = 0; e && k < n;) { const HxChar c = hx_next(e, p + k, n - k); if (wrong < 0 && (c.why || !c.cp)) wrong = (int64_t)k; mdv_put(o, c.cp ? c.cp : 0xFFFD); if (c.cp2) mdv_put(o, c.cp2); k += c.n; }
    return wrong;
}
static int hx_of_utf8(const char *as, const uint8_t *p, uint64_t n, WJBuf *o, char *err, size_t errlen) {
    const HxEnc *e = hx_enc_find(as); uint64_t at = 0; uint32_t c = 0;
    if (!e || !hx_from_text(e, p, n, o, &at)) return VU_OK;
    mdv_cp(p + at, n - at, &c); return vu_fail(err, errlen, VU_E_DATA, "%s does not have the character U+%04X. In utf-8 it can be written", as, c);
}

typedef struct { const char *as; int sure, text; uint32_t mark; const char *also[6]; uint32_t nalso; } HxGuess;      /* text 0: this is no text at all. also: what it could be as well */
typedef struct { uint64_t chars, high, beside, kana, hangul, low, wrong; } HxSeen;
static HxSeen hx_seen(const HxEnc *e, const uint8_t *p, uint64_t n, int whole, uint64_t most) {      /* whole: the text ends with these bytes. most: with more wrong places than that the rest does not matter */
    HxSeen s = {0, 0, 0, 0, 0, 0, 0}; int was = 0;
    for (uint64_t k = 0; k < n;) {
        const HxChar c = hx_next(e, p + k, n - k); const int high = p[k] >= 0x80;
        if (c.why && !whole && n - k < 8) break;
        s.chars++; s.wrong += c.why != NULL; if (s.wrong > most) break;
        if (high) { s.high++; s.beside += was != 0; s.kana += c.cp >= 0x3040 && c.cp < 0x3100; s.hangul += c.cp >= 0xAC00 && c.cp < 0xD7A4; s.low += c.n > 1 && p[k + 1] < 0x80; }
        was = high; k += c.n;
    }
    return s;
}
static void hx_guess(const uint8_t *p, uint64_t n, int whole, HxGuess *g) {      /* p: the beginning of a file, some hundred KB */
    static const char *const asian[] = {"shift-jis", "euc-kr", "gb18030", "big5"};
    uint64_t zero[4] = {0, 0, 0, 0}, control = 0, high = 0, blank = 0, forty = 0, letter = 0; memset(g, 0, sizeof *g); g->text = 1;
    if ((g->as = hx_mark(p, n, &g->mark)) != NULL) { g->sure = 1; return; }
    uint32_t many[256] = {0}; vk()->count(many, p, n);
    for (uint32_t c = 1; c < 256; c++) {
        if (c < 32 && !(c >= 7 && c <= 13) && c != 26 && c != 27) control += many[c];
        if (c >= 0x80) high += many[c];
        if ((c >= 0x81 && c <= 0xA9) || (c >= 0xC1 && c <= 0xE9) || c >= 0xF0) letter += many[c];
    }
    blank = many[' ']; forty = many[0x40]; if (many[0]) for (uint64_t k = 0; k < n; k++) zero[k % 4] += !p[k];
    const uint64_t zeros = zero[0] + zero[1] + zero[2] + zero[3], quarter = n / 4;
    if (zeros) {                                                      /* letters of Europe in wide characters: every second byte, or three of four, are zeros */
        const uint64_t even = zero[0] + zero[2], odd = zero[1] + zero[3];
        if (n % 4 == 0 && quarter && zero[3] == quarter && zero[2] * 10 > quarter * 9 && zero[0] * 10 < quarter) g->as = "utf-32le";
        else if (n % 4 == 0 && quarter && zero[0] == quarter && zero[1] * 10 > quarter * 9 && zero[3] * 10 < quarter) g->as = "utf-32be";
        else if (odd * 10 > n * 3 && even * 50 < n) g->as = "utf-16le"; else if (even * 10 > n * 3 && odd * 50 < n) g->as = "utf-16be";
        if (g->as) { const HxSeen s = hx_seen(hx_enc_find(g->as), p, n, whole, 0); if (!s.wrong) return; g->as = NULL; }
    }
    if (forty * 20 > n && blank * 100 < n && letter * 10 > n * 4 && !zeros) { g->as = "ebcdic-037"; g->also[g->nalso++] = "ebcdic-1047"; return; }      /* its blank is 0x40, its letters lie high */
    if ((zeros + control) * 1000 > n * 3) { g->text = 0; g->as = "iso-8859-1"; return; }
    uint64_t m = n; if (!whole) { while (m && n - m < 3 && (p[m - 1] & 0xC0) == 0x80) m--; if (m && p[m - 1] >= 0xC0) m--; }      /* a last letter that may go on behind these bytes */
    if (!high || vk()->utf8(p, n) || (m < n && vk()->utf8(p, m))) { g->as = "utf-8"; g->sure = high > 0; return; }
    const HxSeen u = hx_seen(hx_enc_find("utf-8"), p, n, whole, high / 50);
    if (!u.wrong) { g->as = "utf-8"; g->sure = high > 0; return; }
    if (u.high > 20 && u.wrong * 50 < u.high) { g->as = "utf-8"; return; }      /* UTF-8 with some broken places */
    for (int k = 0; k < 4; k++) {
        const HxSeen s = hx_seen(hx_enc_find(asian[k]), p, n, whole, 0);
        if (s.wrong || !s.high) continue;
        const int close = s.beside * 10 >= s.high * 6;                /* in these scripts such characters stand side by side; é and ü stand between letters */
        const int fits = close && (k == 0 ? s.kana * 10 >= s.high : k == 1 ? s.hangul * 100 >= s.high * 95 : k == 2 ? !s.low : s.low > 0);
        if (fits && !g->as) g->as = asian[k]; else if (g->nalso < 6) g->also[g->nalso++] = asian[k];
    }
    if (g->as) { if (g->nalso < 6) g->also[g->nalso++] = "windows-1252"; } else g->as = "windows-1252";
}
static const char *hx_may_be(const uint8_t *p, uint64_t n) { HxGuess g; const uint64_t m = n < 1u << 20 ? n : 1u << 20; hx_guess(p, m, m == n, &g); return g.text ? g.as : NULL; }      /* NULL: this is no text */
