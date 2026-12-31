/* parse.c: a pattern becomes a tree. Part of ../regex.c */
enum { RGN_EMPTY, RGN_SET, RGN_CAT, RGN_ALT, RGN_REP, RGN_GROUP, RGN_LOOK, RGN_HIT, RGN_REF, RGN_AROUND, RGN_ATOMIC };
enum { RGL_BEGIN, RGL_END, RGL_LINE, RGL_LINE_END, RGL_LINE_CR, RGL_LINE_END_CR, RGL_WORD, RGL_NO_WORD, RGL_WORD_BEGIN, RGL_WORD_END, RGL_APART, RGL_BEHIND, RGL_NOT_BEHIND, RGL_AHEAD, RGL_NOT_AHEAD, RGL_BIT, RGL_NO_BIT, RGL_ATOMIC };
#define RGX_INF UINT32_MAX
#define RGX_REPEAT 1000000u                                           /* {n} at most */
#define RGX_DEEP 200                                                  /* ( in ( in ( .. */
#define RGX_PATTERN (1u << 20)                                        /* bytes of a pattern */
#define RGX_SETS 6000u                                                /* different sets of characters in a pattern */
#define RGX_GROUPS 1000u
typedef struct { uint8_t t, lazy; uint32_t a, kid, next, min, max; } RgxNode;      /* a: the set, the number of the group, of the look or of the pattern. kid 0: none.
                                                                       * REF: a the group, min: 1 case does not count, 2 only in ASCII. AROUND: a look at more than one character: a its kind, min its number (rich.c), max: it has groups */
typedef struct { uint32_t at, n; } RgxSpan;                           /* a set: ranges in `range` */
typedef struct {
    const uint8_t *p, *e, *begin; uint32_t flags; int deep; VcolRegexErr *err; int bad;
    RgxNode *node; uint32_t n, cap;
    uint32_t (*range)[2]; uint32_t nrange, crange; RgxSpan *set; uint32_t nset, cset, *hash, chash;
    char **name; uint32_t ngroup, cname, group0; int refs;              /* group0: groups of the patterns before this one */
} RgxParse;

static uint32_t rgx_fail(RgxParse *q, int code, const uint8_t *at, const char *why) {
    if (!q->bad) { q->bad = code; if (q->err) { q->err->code = code; q->err->at = (uint32_t)(at - q->begin); snprintf(q->err->text, sizeof q->err->text, "%s", why); } }
    q->p = q->e; return 0;
}
static uint32_t rgx_node(RgxParse *q, int t, uint32_t a, uint32_t kid) {
    if (q->n == q->cap) { q->cap = q->cap ? 2 * q->cap : 64; q->node = (RgxNode *)edit_xrealloc(q->node, (size_t)q->cap * sizeof *q->node); }
    q->node[q->n] = (RgxNode){(uint8_t)t, 0, a, kid, 0, 1, 1}; return q->n++;
}
static int rgx_is_bytes(const RgxParse *q) { return (q->flags & (VCOL_RX_BYTES | VCOL_RX_HEX)) != 0; }
static uint32_t rgx_intern(RgxParse *q, const RgxSet *s) {            /* the same set is there once */
    uint64_t h = 1469598103934665603ull; for (uint32_t k = 0; k < s->n; k++) { h = (h ^ s->r[k][0]) * 1099511628211ull; h = (h ^ s->r[k][1]) * 1099511628211ull; }
    if (2 * (q->nset + 1) > q->chash) {
        const uint32_t had = q->chash; uint32_t *old = q->hash; q->chash = had ? 2 * had : 256; q->hash = (uint32_t *)edit_xcalloc((size_t)q->chash * 4);
        for (uint32_t k = 0; k < had; k++) if (old[k]) {
            const RgxSpan *a = &q->set[old[k] - 1]; uint64_t g = 1469598103934665603ull;
            for (uint32_t i = 0; i < a->n; i++) { g = (g ^ q->range[a->at + i][0]) * 1099511628211ull; g = (g ^ q->range[a->at + i][1]) * 1099511628211ull; }
            uint32_t i = (uint32_t)(g ^ g >> 32) & (q->chash - 1); while (q->hash[i]) i = (i + 1) & (q->chash - 1);
            q->hash[i] = old[k];
        }
        free(old);
    }
    uint32_t i = (uint32_t)(h ^ h >> 32) & (q->chash - 1);
    for (; q->hash[i]; i = (i + 1) & (q->chash - 1)) { const RgxSpan *a = &q->set[q->hash[i] - 1]; if (a->n == s->n && (!s->n || !memcmp(q->range + a->at, s->r, (size_t)s->n * sizeof *s->r))) return q->hash[i] - 1; }
    if (q->nset >= RGX_SETS) return rgx_fail(q, VCOL_RX_LARGE, q->p, "the pattern is too large: too many different sets of characters");
    if (q->nset == q->cset) { q->cset = q->cset ? 2 * q->cset : 32; q->set = (RgxSpan *)edit_xrealloc(q->set, (size_t)q->cset * sizeof *q->set); }
    if (q->nrange + s->n > q->crange) { q->crange = 2 * (q->nrange + s->n) + 64; q->range = (uint32_t(*)[2])edit_xrealloc(q->range, (size_t)q->crange * sizeof *q->range); }
    if (s->n) memcpy(q->range + q->nrange, s->r, (size_t)s->n * sizeof *s->r);
    q->set[q->nset] = (RgxSpan){q->nrange, s->n}; q->nrange += s->n; q->hash[i] = ++q->nset; return q->nset - 1;
}
/* s becomes a node and is freed. ready: capital and small letters were looked at already */
static uint32_t rgx_set_node(RgxParse *q, RgxSet *s, int ready) {
    if ((q->flags & VCOL_RX_NOCASE) && !ready) rgx_set_nocase(s, (q->flags & VCOL_RX_ASCII) || rgx_is_bytes(q));
    rgx_set_tidy(s); const uint32_t k = rgx_node(q, RGN_SET, rgx_intern(q, s), 0); free(s->r); memset(s, 0, sizeof *s); return k;
}
static uint32_t rgx_char_node(RgxParse *q, uint32_t c, int byte) {    /* byte: it is one, not a character */
    RgxSet s = {NULL, 0, 0};
    if (!rgx_is_bytes(q) || c < 128 || byte) { rgx_set_add(&s, c, c); return rgx_set_node(q, &s, 0); }
    uint8_t u[4]; const uint32_t n = rgx_put(0, c, u); uint32_t first = 0, last = 0;
    for (uint32_t k = 0; k < n; k++) { rgx_set_add(&s, u[k], u[k]); const uint32_t x = rgx_set_node(q, &s, 1); if (last) q->node[last].next = x; else first = x; last = x; }
    return rgx_node(q, RGN_CAT, 0, first);
}
static uint32_t rgx_take(RgxParse *q) {                               /* the next character of the pattern */
    uint32_t c = 0, w = 0;
    if (q->p >= q->e) return 0;
    c = rgx_get_utf8(q->p, (uint64_t)(q->e - q->p), &w);
    if (c >= RGX_ODD) { rgx_fail(q, VCOL_RX_BAD, q->p, "the pattern is no UTF-8"); return 0; }
    q->p += w; return c;
}
static int rgx_at(const RgxParse *q, const char *s) { const size_t n = strlen(s); return (size_t)(q->e - q->p) >= n && !memcmp(q->p, s, n); }
static int rgx_digit(int c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static void rgx_blanks(RgxParse *q) {
    if (q->flags & VCOL_RX_HEX) { while (q->p < q->e && strchr(" \t\r\n,", *q->p) && *q->p) q->p++; return; }
    if (q->flags & VCOL_RX_SPACED) while (q->p < q->e) {
        if (strchr(" \t\r\n\v\f", *q->p) && *q->p) q->p++; else if (*q->p == '#') while (q->p < q->e && *q->p != '\n') q->p++; else break;
    }
}
static void rgx_hex_blanks(RgxParse *q) { if (q->flags & (VCOL_RX_HEX | VCOL_RX_SPACED)) rgx_blanks(q); }

/* \d \w \s \h \v and their opposites. 0: c is none of them */
static int rgx_short(RgxParse *q, uint32_t c, RgxSet *s) {
    const int ascii = (q->flags & VCOL_RX_ASCII) || rgx_is_bytes(q), l = (int)c | 32;
    if (!strchr("dDwWsShHvV", (int)c) || c > 127 || !c) return 0;
    switch (l) {
    case 'd': if (ascii) rgx_set_add(s, '0', '9'); else (void)rgx_set_named(s, "nd"); break;
    case 'w': if (ascii) { rgx_set_add(s, '0', '9'); rgx_set_add(s, 'A', 'Z'); rgx_set_add(s, '_', '_'); rgx_set_add(s, 'a', 'z'); } else (void)rgx_set_named(s, "word"); break;
    case 's': if (ascii) { rgx_set_add(s, 9, 13); rgx_set_add(s, ' ', ' '); } else (void)rgx_set_named(s, "whitespace"); break;
    case 'h': rgx_set_add(s, 9, 9); rgx_set_add(s, 32, 32); if (!ascii) { rgx_set_add(s, 0xA0, 0xA0); rgx_set_add(s, 0x1680, 0x1680); rgx_set_add(s, 0x180E, 0x180E); rgx_set_add(s, 0x2000, 0x200A); rgx_set_add(s, 0x202F, 0x202F); rgx_set_add(s, 0x205F, 0x205F); rgx_set_add(s, 0x3000, 0x3000); } break;
    default: rgx_set_add(s, 10, 13); if (!ascii) { rgx_set_add(s, 0x85, 0x85); rgx_set_add(s, 0x2028, 0x2029); } break;
    }
    rgx_set_tidy(s); if (c != (uint32_t)l) rgx_set_not(s, rgx_is_bytes(q));
    return 1;
}
static int rgx_property(RgxParse *q, int not, RgxSet *s) {            /* behind \p or \P */
    const uint8_t *at = q->p; char t[48]; uint32_t n = 0;
    if (rgx_is_bytes(q)) { rgx_fail(q, VCOL_RX_CANNOT, at, "bytes have no properties of Unicode"); return 0; }
    if (q->p < q->e && *q->p == '{') {
        q->p++; if (q->p < q->e && *q->p == '^') { not = !not; q->p++; }
        for (; q->p < q->e && *q->p != '}'; q->p++) {
            const uint8_t c = *q->p;
            if (c == '=' || c == ':') { t[n] = 0; if (strcmp(t, "script") && strcmp(t, "sc") && strcmp(t, "gc") && strcmp(t, "generalcategory")) { rgx_fail(q, VCOL_RX_BAD, at, "only categories and scripts of Unicode are known here"); return 0; } n = 0; continue; }
            if (c == ' ' || c == '_' || c == '-') continue;
            if (n + 1 >= sizeof t) break;
            t[n++] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
        }
        if (q->p >= q->e || *q->p != '}') { rgx_fail(q, VCOL_RX_BAD, at, "} is missing"); return 0; }
        q->p++;
    } else if (q->p < q->e) t[n++] = (char)(*q->p | 32), q->p++;
    t[n] = 0;
    if (!n || !rgx_set_named(s, t)) { rgx_fail(q, VCOL_RX_BAD, at, "Unicode has no category and no script with this name"); return 0; }
    if (not) rgx_set_not(s, 0);
    return 1;
}
/* one character behind a backslash. *byte: it was written as \xHH */
static uint32_t rgx_escape(RgxParse *q, int in_set, int *byte) {
    const uint8_t *at = q->p - 1; const uint32_t c = rgx_take(q); *byte = 0;
    switch (c) {
    case 'n': return '\n'; case 't': return '\t'; case 'r': return '\r'; case 'f': return '\f'; case 'a': return 7; case 'e': return 27; case '0': return 0;
    case 'v': return '\v';
    case 'x': case 'u': case 'U': {
        uint32_t v = 0, k = 0, most = c == 'x' ? 2 : c == 'u' ? 4 : 8; const int open = q->p < q->e && *q->p == '{';
        if (open) { q->p++; most = 8; }
        for (; q->p < q->e && k < most && rgx_digit(*q->p) >= 0; k++) v = v << 4 | (uint32_t)rgx_digit(*q->p++);
        if (!k || (!open && k < most) || (open && (q->p >= q->e || *q->p++ != '}')) || v > RGX_TOP || (v >= 0xD800 && v < 0xE000)) { rgx_fail(q, VCOL_RX_BAD, at, "\\xHH, \\uHHHH or \\x{H..} with the number of a character"); return 0; }
        *byte = c == 'x' && v < 256; return v; }
    default:
        if (q->bad) return 0;
        if (c >= '1' && c <= '9') { rgx_fail(q, VCOL_RX_CANNOT, at, "inside [ ] no group can be meant"); return 0; }
        if (c == 'Z') { rgx_fail(q, VCOL_RX_CANNOT, at, "\\Z is not known here. The end of the text is \\z, and \\n?\\z takes a last line end too"); return 0; }
        if (c < 128 && (isalnum((int)c) || !c)) { rgx_fail(q, VCOL_RX_BAD, at, in_set ? "this escape is not known inside [ ]" : "this escape is not known"); return 0; }
        return c;
    }
}
static void rgx_no_line(const RgxParse *q, RgxSet *s) { if (q->flags & VCOL_RX_ONE_LINE) { uint32_t nl[1][2] = {{'\n', '\n'}}; const RgxSet b = {nl, 1, 1}; rgx_set_cut(s, &b, 1); } }

/* behind [ : the set. said: \n stands in it by itself */
static void rgx_class(RgxParse *q, RgxSet *out, int *said) {
    const uint8_t *open = q->p - 1; const int bytes = rgx_is_bytes(q), hex = (q->flags & VCOL_RX_HEX) != 0; int not = 0, first = 1, op = 0; RgxSet left = {NULL, 0, 0}, s = {NULL, 0, 0};
    if (++q->deep > RGX_DEEP) { rgx_fail(q, VCOL_RX_LARGE, open, "nested too deep"); return; }
    if (q->p < q->e && *q->p == '^') { not = 1; q->p++; }
    for (;; first = 0) {
        rgx_hex_blanks(q);
        if (q->p >= q->e) { rgx_fail(q, VCOL_RX_BAD, open, "] is missing"); break; }
        const uint8_t c0 = *q->p; const int end = c0 == ']' && !first, next = q->e - q->p > 1 && q->p[1] == c0 && !hex ? c0 == '&' ? 1 : c0 == '-' ? 2 : c0 == '~' ? 3 : 0 : 0;
        if (end || (next && !first)) {
            if ((q->flags & VCOL_RX_NOCASE)) rgx_set_nocase(&s, (q->flags & VCOL_RX_ASCII) || bytes); else rgx_set_tidy(&s);
            if (op == 1) rgx_set_cut(&left, &s, 0); else if (op == 2) rgx_set_cut(&left, &s, 1);
            else if (op == 3) { RgxSet both = {NULL, 0, 0}; rgx_set_join(&both, &left); rgx_set_cut(&both, &s, 0); rgx_set_join(&left, &s); rgx_set_cut(&left, &both, 1); free(both.r); }
            else rgx_set_join(&left, &s);
            s.n = 0; op = next; q->p += end ? 1 : 2; if (end) break;
            continue;
        }
        const uint8_t *at = q->p; uint32_t a = 0, b; int byte = 0, one = 1;
        if (hex) {
            const int h = rgx_digit(c0), l = q->e - q->p > 1 ? rgx_digit(q->p[1]) : -1;
            if (h < 0 || l < 0) { rgx_fail(q, VCOL_RX_BAD, at, "bytes in [ ] are written with two digits: [30-39 41]"); break; }
            a = (uint32_t)(h << 4 | l); q->p += 2;
        } else if (rgx_at(q, "[:")) {
            static const struct { const char *name, *set; } posix[] = {{"alnum", "09AZaz"}, {"alpha", "AZaz"}, {"ascii", "\1\x7f"}, {"blank", "\t\t  "}, {"cntrl", "\1\x1f\x7f\x7f"}, {"digit", "09"}, {"graph", "!~"}, {"lower", "az"},
                {"print", " ~"}, {"punct", "!/:@[`{~"}, {"space", "\t\r  "}, {"upper", "AZ"}, {"word", "09AZ__az"}, {"xdigit", "09AFaf"}};
            int no = 0; const uint8_t *z; q->p += 2; if (q->p < q->e && *q->p == '^') { no = 1; q->p++; }
            for (z = q->p; z < q->e && *z != ':'; z++) { }
            uint32_t k = 0; const size_t n = (size_t)(z - q->p); while (k < 14 && (strlen(posix[k].name) != n || memcmp(posix[k].name, q->p, n))) k++;
            if (k == 14 || q->e - z < 2 || z[1] != ']') { rgx_fail(q, VCOL_RX_BAD, at, "[:alpha:], digit, alnum, upper, lower, space, blank, punct, print, graph, cntrl, xdigit, word or ascii"); break; }
            RgxSet t = {NULL, 0, 0}; for (const char *x = posix[k].set; *x; x += 2) rgx_set_add(&t, (uint8_t)x[0], (uint8_t)x[1]);
            if (k == 2 || k == 4) rgx_set_add(&t, 0, 1);
            rgx_set_tidy(&t); if (no) rgx_set_not(&t, bytes);
            rgx_set_join(&s, &t); free(t.r); q->p = z + 2; one = 0;
        } else if (c0 == '[') { RgxSet t = {NULL, 0, 0}; q->p++; rgx_class(q, &t, said); rgx_set_join(&s, &t); free(t.r); one = 0; }
        else {
            a = rgx_take(q);
            if (a == '\\') {
                const uint32_t n = q->p < q->e ? *q->p : 0; RgxSet t = {NULL, 0, 0};
                if (n == 'p' || n == 'P') { q->p++; if (rgx_property(q, n == 'P', &t)) rgx_set_join(&s, &t); one = 0; }
                else if (n == 'b') { q->p++; a = 8; }
                else if (rgx_short(q, n, &t)) { q->p++; rgx_set_join(&s, &t); one = 0; }
                else a = rgx_escape(q, 1, &byte);
                free(t.r);
            }
        }
        if (q->bad) break;
        if (!one) continue;
        b = a;
        if (q->e - q->p > 1 && *q->p == '-' && q->p[1] != ']' && (hex || q->p[1] != '-')) {
            q->p++;
            if (hex) { const int h = rgx_digit(*q->p), l = q->e - q->p > 1 ? rgx_digit(q->p[1]) : -1; if (h < 0 || l < 0) { rgx_fail(q, VCOL_RX_BAD, at, "bytes in [ ] are written with two digits: [30-39 41]"); break; } b = (uint32_t)(h << 4 | l); q->p += 2; }
            else { b = rgx_take(q); if (b == '\\') { if (q->p < q->e && rgx_short(q, *q->p, &s)) { rgx_fail(q, VCOL_RX_BAD, at, "a range ends with a character"); break; } b = rgx_escape(q, 1, &byte); } }
            if (q->bad) break;
            if (b < a) { rgx_fail(q, VCOL_RX_BAD, at, "the range goes backwards"); break; }
        }
        if (bytes && b > 255) { rgx_fail(q, VCOL_RX_CANNOT, at, "in a search for bytes, [ ] holds only bytes: ASCII and \\xHH"); break; }
        if (bytes && !byte && !hex && b > 127) { rgx_fail(q, VCOL_RX_CANNOT, at, "in a search for bytes, [ ] holds only bytes: ASCII and \\xHH"); break; }
        if (a <= '\n' && b >= '\n' && !not) *said = 1;
        if (!bytes && a < 0xD800 && b > 0xDFFF) { rgx_set_add(&s, a, 0xD7FF); rgx_set_add(&s, 0xE000, b); } else rgx_set_add(&s, a, b);
    }
    q->deep--; free(s.r);
    if (not) rgx_set_not(&left, bytes);
    free(out->r); *out = left;
}

static uint32_t rgx_alt(RgxParse *q);
static uint32_t rgx_look(RgxParse *q, int kind, uint32_t set) { const uint32_t k = rgx_node(q, RGN_LOOK, (uint32_t)kind, 0); q->node[k].min = set; return k; }
static uint32_t rgx_word_set(RgxParse *q) { RgxSet s = {NULL, 0, 0}; (void)rgx_short(q, 'w', &s); const uint32_t k = rgx_intern(q, &s); free(s.r); return k; }
static uint32_t rgx_single(const RgxParse *q, uint32_t k) {           /* the node of the one set that k is, 0: it is more */
    while ((q->node[k].t == RGN_CAT || q->node[k].t == RGN_ALT) && q->node[k].kid && !q->node[q->node[k].kid].next) k = q->node[k].kid;
    return q->node[k].t == RGN_SET ? k : 0;
}
static void rgx_flags(RgxParse *q, const uint8_t *at, int c, int on) {
    static const struct { char c; uint32_t f; } all[] = {{'i', VCOL_RX_NOCASE}, {'m', VCOL_RX_LINES}, {'s', VCOL_RX_DOTALL}, {'x', VCOL_RX_SPACED}, {'a', VCOL_RX_ASCII}, {'U', VCOL_RX_SHORT}};
    if (c == 'u') { c = 'a'; on = !on; }
    for (uint32_t k = 0; k < sizeof all / sizeof *all; k++) if (all[k].c == c) { if (on) q->flags |= all[k].f; else q->flags &= ~all[k].f; return; }
    rgx_fail(q, VCOL_RX_BAD, at, "behind (? stands : = ! <= <! > <name> P<name> or one of the letters i m s x a u U");
}
/* the group that is meant: a number, -2 (the one before the last), or a name; up to `end`, 0: digits only. 0: wrong */
static uint32_t rgx_ref(RgxParse *q, const uint8_t *at, char end) {
    const uint8_t *a = q->p; uint64_t v = 0; int back = 0;
    if (end) { while (q->p < q->e && *q->p != (uint8_t)end) q->p++; if (q->p >= q->e || q->p == a) return rgx_fail(q, VCOL_RX_BAD, at, "the group that is meant: \\1, \\k<name>, \\g{1}, \\g{-1} or (?P=name)"); }
    else { if (q->p < q->e && *q->p == '-') q->p++; while (q->p < q->e && isdigit(*q->p) && q->p - a < 5) q->p++; }
    const uint8_t *z = q->p; if (end) q->p++;
    if (*a == '-' && z - a > 1) { back = 1; a++; }
    int digits = a < z; for (const uint8_t *p = a; p < z; p++) if (!isdigit(*p) || z - a > 5) digits = 0; else v = 10 * v + (uint64_t)(*p - '0');
    uint32_t g = 0;
    if (digits) { if (back) g = v && v <= q->ngroup - q->group0 ? q->ngroup + 1 - (uint32_t)v : 0; else if (v && v <= RGX_GROUPS) g = q->group0 + (uint32_t)v; }
    else if (!back) for (uint32_t k = q->group0 + 1; k <= q->ngroup; k++) if (q->name[k] && strlen(q->name[k]) == (size_t)(z - a) && !memcmp(q->name[k], a, (size_t)(z - a))) g = k;
    if (!g) return rgx_fail(q, VCOL_RX_BAD, at, "there is no such group in front of it");
    const uint32_t k = rgx_node(q, RGN_REF, g, 0); q->node[k].min = !(q->flags & VCOL_RX_NOCASE) ? 0 : (q->flags & VCOL_RX_ASCII) || rgx_is_bytes(q) ? 3 : 1; q->node[k].max = (uint32_t)(at - q->begin); q->refs = 1; return k;
}
static uint32_t rgx_group(RgxParse *q) {                              /* behind ( */
    int atomic = 0; const uint8_t *open = q->p - 1; const uint32_t had = q->flags; uint32_t no = 0, kind = 0;
    if (q->p < q->e && *q->p == '?' && !(q->flags & VCOL_RX_HEX)) {
        q->p++;
        if (rgx_at(q, "#")) { while (q->p < q->e && *q->p != ')') q->p++; if (q->p >= q->e) return rgx_fail(q, VCOL_RX_BAD, open, ") is missing"); q->p++; return rgx_node(q, RGN_EMPTY, 0, 0); }
        if (rgx_at(q, ":")) q->p++;
        else if (rgx_at(q, "<=")) { q->p += 2; kind = RGL_BEHIND; } else if (rgx_at(q, "<!")) { q->p += 2; kind = RGL_NOT_BEHIND; }
        else if (rgx_at(q, "=")) { q->p++; kind = RGL_AHEAD; } else if (rgx_at(q, "!")) { q->p++; kind = RGL_NOT_AHEAD; }
        else if (rgx_at(q, ">")) { q->p++; atomic = 1; }
        else if (rgx_at(q, "P=")) { q->p += 2; return rgx_ref(q, open, ')'); }
        else if (rgx_at(q, "(") || rgx_at(q, "R") || rgx_at(q, "|") || rgx_at(q, "&") || rgx_at(q, "P>"))
            return rgx_fail(q, VCOL_RX_CANNOT, open, "conditions, recursion and calls of groups are not possible");
        else if (rgx_at(q, "<") || rgx_at(q, "P<") || rgx_at(q, "'")) {
            const uint8_t z = *q->p == '\'' ? '\'' : '>', *a; q->p += *q->p == 'P' ? 2 : 1; a = q->p;
            while (q->p < q->e && (isalnum(*q->p) || *q->p == '_') && *q->p < 128) q->p++;
            const size_t n = (size_t)(q->p - a);
            if (q->p >= q->e || *q->p != z || !n || n > 64 || isdigit(*a)) return rgx_fail(q, VCOL_RX_BAD, a, "the name of a group: letters, digits and _, at most 64");
            for (uint32_t k = 1; k <= q->ngroup; k++) if (q->name[k] && strlen(q->name[k]) == n && !memcmp(q->name[k], a, n)) return rgx_fail(q, VCOL_RX_BAD, a, "there is a group with this name already");
            q->p++; no = q->ngroup + 1; if (no >= q->cname) { q->cname = 2 * q->cname + 8; q->name = (char **)edit_xrealloc(q->name, q->cname * sizeof *q->name); }
            char *t = (char *)edit_xmalloc(n + 1); memcpy(t, a, n); t[n] = 0; q->name[no] = t; q->ngroup = no;
        } else {
            int on = 1, some = 0;
            for (; q->p < q->e && *q->p != ')' && *q->p != ':' && !q->bad; q->p++) { if (*q->p == '-' && on) { on = 0; continue; } rgx_flags(q, q->p, *q->p, on); some = 1; }
            if (q->bad) return 0;
            if (q->p >= q->e || !some) return rgx_fail(q, VCOL_RX_BAD, open, ") is missing");
            if (*q->p++ == ')') return rgx_node(q, RGN_EMPTY, 0, 0);  /* it holds for the rest of the group around it, which takes it back */
        }
    } else {
        no = q->ngroup + 1; if (no >= q->cname) { q->cname = 2 * q->cname + 8; q->name = (char **)edit_xrealloc(q->name, q->cname * sizeof *q->name); }
        q->name[no] = NULL; q->ngroup = no;
    }
    if (q->ngroup > RGX_GROUPS) return rgx_fail(q, VCOL_RX_LARGE, open, "too many groups");
    if (++q->deep > RGX_DEEP) return rgx_fail(q, VCOL_RX_LARGE, open, "nested too deep");
    uint32_t k = rgx_alt(q); q->deep--;
    if (q->bad) return 0;
    if (q->p >= q->e || *q->p != ')') return rgx_fail(q, VCOL_RX_BAD, open, ") is missing");
    q->p++; q->flags = had;
    if (no) return rgx_node(q, RGN_GROUP, no, k);
    if (kind) {
        const uint32_t one = rgx_single(q, k);
        if (!one) return rgx_node(q, RGN_AROUND, kind, k);
        return rgx_look(q, (int)kind, q->node[one].a);
    }
    return rgx_node(q, atomic ? RGN_ATOMIC : RGN_CAT, 0, k);
}
/* 0: nothing here. *fixed: it cannot be repeated */
static uint32_t rgx_atom(RgxParse *q, int *fixed) {
    *fixed = 0; rgx_blanks(q);
    if (q->p >= q->e || *q->p == '|' || *q->p == ')') return 0;
    const uint8_t *at = q->p; RgxSet s = {NULL, 0, 0}; const int bytes = rgx_is_bytes(q); int said = 0, byte = 0;
    if (q->flags & VCOL_RX_HEX) {
        const int c = *q->p++;
        if (c == '(') return rgx_group(q);
        if (c == '.') { rgx_set_add(&s, 0, 255); return rgx_set_node(q, &s, 1); }
        if (c == '[') { rgx_class(q, &s, &said); return rgx_set_node(q, &s, 1); }
        const int d = q->p < q->e ? *q->p : 0, h = rgx_digit(c), l = rgx_digit(d);
        if ((h < 0 && c != '?') || (l < 0 && d != '?')) return rgx_fail(q, VCOL_RX_BAD, at, "a byte has two digits from 0 to F, or ? for any digit");
        q->p++;
        if (h < 0) for (uint32_t k = 0; k < 16; k++) rgx_set_add(&s, l < 0 ? k << 4 : k << 4 | (uint32_t)l, l < 0 ? k << 4 | 15 : k << 4 | (uint32_t)l);
        else rgx_set_add(&s, (uint32_t)(h << 4 | (l < 0 ? 0 : l)), (uint32_t)(h << 4 | (l < 0 ? 15 : l)));
        return rgx_set_node(q, &s, 1);
    }
    uint32_t c = rgx_take(q);
    switch (c) {
    case '(': { const uint32_t n = q->n; const uint32_t k = rgx_group(q); if (!q->bad && k == n && q->node[k].t == RGN_EMPTY) *fixed = 1; else if (!q->bad && (q->node[k].t == RGN_LOOK || q->node[k].t == RGN_AROUND)) *fixed = 1; return k; }
    case '[': rgx_class(q, &s, &said); if (q->bad) { free(s.r); return 0; } if (!said) rgx_no_line(q, &s); return rgx_set_node(q, &s, 1);
    case '.':
        if (!(q->flags & VCOL_RX_DOTALL)) { rgx_set_add(&s, '\n', '\n'); if (q->flags & VCOL_RX_CRLF) rgx_set_add(&s, '\r', '\r'); }
        rgx_set_tidy(&s); rgx_set_not(&s, bytes); rgx_no_line(q, &s); return rgx_set_node(q, &s, 1);
    case '^': *fixed = 1; return rgx_look(q, q->flags & VCOL_RX_LINES ? q->flags & VCOL_RX_CRLF ? RGL_LINE_CR : RGL_LINE : RGL_BEGIN, 0);
    case '$': *fixed = 1; return rgx_look(q, q->flags & VCOL_RX_LINES ? q->flags & VCOL_RX_CRLF ? RGL_LINE_END_CR : RGL_LINE_END : RGL_END, 0);
    case '*': case '+': case '?': return rgx_fail(q, VCOL_RX_BAD, at, "there is nothing in front of it to repeat");
    case '\\': break;
    default: return q->bad ? 0 : rgx_char_node(q, c, 0);
    }
    if (q->p >= q->e) return rgx_fail(q, VCOL_RX_BAD, at, "nothing stands behind the \\");
    c = *q->p;
    if (c == 'Q') {                                                   /* \Q..\E */
        uint32_t first = 0, last = 0; q->p++;
        while (q->p < q->e && !rgx_at(q, "\\E")) { const uint32_t k = rgx_char_node(q, rgx_take(q), 0); if (q->bad) return 0; if (last) q->node[last].next = k; else first = k; last = k; }
        if (q->p < q->e) q->p += 2;
        return first ? rgx_node(q, RGN_CAT, 0, first) : rgx_node(q, RGN_EMPTY, 0, 0);
    }
    if (c == 'E') { q->p++; *fixed = 1; return rgx_node(q, RGN_EMPTY, 0, 0); }
    if (c == 'p' || c == 'P') { q->p++; if (!rgx_property(q, c == 'P', &s)) { free(s.r); return 0; } rgx_no_line(q, &s); return rgx_set_node(q, &s, c == 'P'); }
    if (c == 'N') { q->p++; rgx_set_add(&s, '\n', '\n'); rgx_set_not(&s, bytes); return rgx_set_node(q, &s, 1); }
    if (c == 'R') {                                                   /* \r\n, or one of the others */
        q->p++; const uint32_t a = rgx_char_node(q, '\r', 0), b = rgx_char_node(q, '\n', 0); q->node[a].next = b; const uint32_t two = rgx_node(q, RGN_CAT, 0, a);
        rgx_set_add(&s, 10, 13); if (!bytes) { rgx_set_add(&s, 0x85, 0x85); rgx_set_add(&s, 0x2028, 0x2029); }
        const uint32_t one = rgx_set_node(q, &s, 1); q->node[two].next = one; return rgx_node(q, RGN_ALT, 0, two);
    }
    if (c == 'X' || c == 'G' || c == 'K') { return rgx_fail(q, VCOL_RX_CANNOT, at, "\\X, \\G and \\K are not possible here"); }
    if (c >= '1' && c <= '9') return rgx_ref(q, at, 0);
    if (c == 'k' || c == 'g') { q->p++; const int d = q->p < q->e ? *q->p : 0, open = d == '{' || d == '<' || d == '\''; if (open) q->p++; else if (c == 'k') return rgx_fail(q, VCOL_RX_BAD, at, "behind \\k stands <name>"); return rgx_ref(q, at, d == '{' ? '}' : d == '<' ? '>' : open ? '\'' : 0); }
    if (c == 'A' || c == 'z') { q->p++; *fixed = 1; return rgx_look(q, c == 'A' ? RGL_BEGIN : RGL_END, 0); }
    if (c == 'b' || c == 'B') {
        q->p++; *fixed = 1; int kind = c == 'B' ? RGL_NO_WORD : RGL_WORD;
        if (c == 'b' && rgx_at(q, "{start}")) { q->p += 7; kind = RGL_WORD_BEGIN; } else if (c == 'b' && rgx_at(q, "{end}")) { q->p += 5; kind = RGL_WORD_END; }
        return rgx_look(q, kind, rgx_word_set(q));
    }
    if (rgx_short(q, c, &s)) { q->p++; rgx_no_line(q, &s); return rgx_set_node(q, &s, 1); }
    c = rgx_escape(q, 0, &byte); return q->bad ? 0 : rgx_char_node(q, c, byte && bytes);
}
/* a repeat behind an atom. 0: there is none */
static int rgx_repeat(RgxParse *q, uint32_t *min, uint32_t *max) {
    rgx_hex_blanks(q); if (q->p >= q->e) return 0;
    const uint8_t *at = q->p;
    if (*at == '*') { q->p++; *min = 0; *max = RGX_INF; return 1; }
    if (*at == '+') { q->p++; *min = 1; *max = RGX_INF; return 1; }
    if (*at == '?' && !(q->flags & VCOL_RX_HEX)) { q->p++; *min = 0; *max = 1; return 1; }
    if (*at != '{') return 0;
    uint64_t v[2] = {0, 0}; int n[2] = {0, 0}, k = 0; const uint8_t *p = at + 1;
    for (; p < q->e && *p != '}'; p++) {
        if (*p == ' ') continue;
        if ((*p == ',' || (*p == '-' && (q->flags & VCOL_RX_HEX))) && !k) { k = 1; continue; }
        if (!isdigit(*p)) break;
        v[k] = v[k] * 10 + (uint64_t)(*p - '0'); n[k]++; if (v[k] > RGX_REPEAT) { rgx_fail(q, VCOL_RX_LARGE, at, "at most 1000000 times"); return 0; }
    }
    if (p >= q->e || *p != '}' || (!n[0] && !n[1])) { rgx_fail(q, VCOL_RX_BAD, at, "{n}, {n,} or {n,m}. The sign { itself is \\{"); return 0; }
    *min = (uint32_t)v[0]; *max = !k ? (uint32_t)v[0] : n[1] ? (uint32_t)v[1] : RGX_INF; q->p = p + 1;
    if (*max < *min) { rgx_fail(q, VCOL_RX_BAD, at, "the second number is smaller than the first"); return 0; }
    return 1;
}
static uint32_t rgx_cat(RgxParse *q) {
    uint32_t first = 0, last = 0;
    while (!q->bad) {
        int fixed = 0; uint32_t k = rgx_atom(q, &fixed), min, max;
        if (q->bad || !k) break;
        const uint8_t *r = q->p;
        if (rgx_repeat(q, &min, &max)) {
            if (fixed) return rgx_fail(q, VCOL_RX_BAD, r, "what stands in front of it has no length and cannot be repeated");
            int lazy = (q->flags & VCOL_RX_HEX) != 0, keep = 0;
            if (!lazy && q->p < q->e && *q->p == '?') { lazy = 1; q->p++; }
            else if (!lazy && q->p < q->e && *q->p == '+') { keep = 1; q->p++; }      /* what it took it keeps */
            if ((q->flags & VCOL_RX_SHORT) && !keep) lazy = !lazy;
            k = rgx_node(q, RGN_REP, 0, k); q->node[k].min = min; q->node[k].max = max; q->node[k].lazy = (uint8_t)lazy; if (keep) k = rgx_node(q, RGN_ATOMIC, 0, k);
            const uint8_t *two = q->p; uint32_t a, b; if (rgx_repeat(q, &a, &b)) return rgx_fail(q, VCOL_RX_BAD, two, "it is repeated already. (?: ) around it repeats it once more");
        }
        if (q->bad) return 0;
        if (last) q->node[last].next = k; else first = k;
        last = k;
    }
    return q->bad ? 0 : first ? rgx_node(q, RGN_CAT, 0, first) : rgx_node(q, RGN_EMPTY, 0, 0);
}
/* a|b. One character or another is one set */
static uint32_t rgx_alt(RgxParse *q) {
    uint32_t first = rgx_cat(q), last = first; int all = 1;
    if (q->bad || q->p >= q->e || *q->p != '|') return first;
    while (!q->bad && q->p < q->e && *q->p == '|') { q->p++; const uint32_t k = rgx_cat(q); if (q->bad) return 0; q->node[last].next = k; last = k; }
    if (q->bad) return 0;
    for (uint32_t k = first; k && all; k = q->node[k].next) if (!rgx_single(q, k)) all = 0;
    if (all) {
        RgxSet s = {NULL, 0, 0}; for (uint32_t k = first; k; k = q->node[k].next) { const RgxSpan *a = &q->set[q->node[rgx_single(q, k)].a]; for (uint32_t i = 0; i < a->n; i++) rgx_set_add(&s, q->range[a->at + i][0], q->range[a->at + i][1]); }
        return rgx_set_node(q, &s, 1);
    }
    return rgx_node(q, RGN_ALT, 0, first);
}
static uint32_t rgx_plain(RgxParse *q) {
    uint32_t first = 0, last = 0; const int raw = rgx_is_bytes(q);
    while (q->p < q->e && !q->bad) { const uint32_t c = raw ? *q->p++ : rgx_take(q), k = q->bad ? 0 : rgx_char_node(q, c, raw); if (last) q->node[last].next = k; else first = k; last = k; }
    return first ? rgx_node(q, RGN_CAT, 0, first) : rgx_node(q, RGN_EMPTY, 0, 0);
}
/* one of the patterns, with a look around it when only words count, and what says that it was found */
static uint32_t rgx_whole(RgxParse *q, const char *s, uint64_t n, uint32_t flags, uint32_t which) {
    q->begin = q->p = (const uint8_t *)s; q->e = q->p + n; q->flags = flags; q->deep = 0; q->group0 = q->ngroup; const uint32_t mine = q->n;
    if (n > RGX_PATTERN) return rgx_fail(q, VCOL_RX_LARGE, q->p, "the pattern is longer than 1 MiB");
    uint32_t k = flags & VCOL_RX_PLAIN ? rgx_plain(q) : rgx_alt(q);
    if (!q->bad && q->p < q->e) return rgx_fail(q, VCOL_RX_BAD, q->p, "( is missing for this )");
    if (q->bad) return 0;
    for (uint32_t i = mine; q->refs && i < q->n; i++) if (q->node[i].t == RGN_REF && q->node[i].a > q->ngroup) return rgx_fail(q, VCOL_RX_BAD, q->begin + q->node[i].max, "there is no such group in the pattern");
    k = rgx_node(q, RGN_CAT, 0, k); const uint32_t end = rgx_node(q, RGN_HIT, which, 0); uint32_t first = k; q->flags = flags;
    if (flags & VCOL_RX_WORD) { const uint32_t w = rgx_word_set(q), a = rgx_look(q, RGL_APART, w), z = rgx_look(q, RGL_APART, w); q->node[a].next = k; q->node[k].next = z; q->node[z].next = end; first = a; }
    else q->node[k].next = end;
    return rgx_node(q, RGN_CAT, 0, first);
}
