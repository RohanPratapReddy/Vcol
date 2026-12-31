/* font.c: letters of a PDF: which glyph a code means, how wide it is, its outline as a path of SVG, and which character it stands for. Part of vcol.c, through ../pdf.c. After the published descriptions of TrueType, CFF, Type 1 and Type 2 */

/* the names of glyphs: first those that CFF counts, in its order (0 .. 228), then others that are met */
static const struct { const char *name; uint16_t u; } pdn_name[] = {
    {".notdef", 0}, {"space", 32}, {"exclam", 33}, {"quotedbl", 34}, {"numbersign", 35}, {"dollar", 36}, {"percent", 37}, {"ampersand", 38}, {"quoteright", 0x2019}, {"parenleft", 40}, {"parenright", 41}, {"asterisk", 42}, {"plus", 43}, {"comma", 44}, {"hyphen", 45}, {"period", 46}, {"slash", 47},
    {"zero", 48}, {"one", 49}, {"two", 50}, {"three", 51}, {"four", 52}, {"five", 53}, {"six", 54}, {"seven", 55}, {"eight", 56}, {"nine", 57}, {"colon", 58}, {"semicolon", 59}, {"less", 60}, {"equal", 61}, {"greater", 62}, {"question", 63}, {"at", 64},
    {"A", 65}, {"B", 66}, {"C", 67}, {"D", 68}, {"E", 69}, {"F", 70}, {"G", 71}, {"H", 72}, {"I", 73}, {"J", 74}, {"K", 75}, {"L", 76}, {"M", 77}, {"N", 78}, {"O", 79}, {"P", 80}, {"Q", 81}, {"R", 82}, {"S", 83}, {"T", 84}, {"U", 85}, {"V", 86}, {"W", 87}, {"X", 88}, {"Y", 89}, {"Z", 90},
    {"bracketleft", 91}, {"backslash", 92}, {"bracketright", 93}, {"asciicircum", 94}, {"underscore", 95}, {"quoteleft", 0x2018},
    {"a", 97}, {"b", 98}, {"c", 99}, {"d", 100}, {"e", 101}, {"f", 102}, {"g", 103}, {"h", 104}, {"i", 105}, {"j", 106}, {"k", 107}, {"l", 108}, {"m", 109}, {"n", 110}, {"o", 111}, {"p", 112}, {"q", 113}, {"r", 114}, {"s", 115}, {"t", 116}, {"u", 117}, {"v", 118}, {"w", 119}, {"x", 120}, {"y", 121}, {"z", 122},
    {"braceleft", 123}, {"bar", 124}, {"braceright", 125}, {"asciitilde", 126}, {"exclamdown", 0xA1}, {"cent", 0xA2}, {"sterling", 0xA3}, {"fraction", 0x2044}, {"yen", 0xA5}, {"florin", 0x192}, {"section", 0xA7}, {"currency", 0xA4}, {"quotesingle", 39}, {"quotedblleft", 0x201C}, {"guillemotleft", 0xAB}, {"guilsinglleft", 0x2039}, {"guilsinglright", 0x203A}, {"fi", 0xFB01}, {"fl", 0xFB02},
    {"endash", 0x2013}, {"dagger", 0x2020}, {"daggerdbl", 0x2021}, {"periodcentered", 0xB7}, {"paragraph", 0xB6}, {"bullet", 0x2022}, {"quotesinglbase", 0x201A}, {"quotedblbase", 0x201E}, {"quotedblright", 0x201D}, {"guillemotright", 0xBB}, {"ellipsis", 0x2026}, {"perthousand", 0x2030}, {"questiondown", 0xBF},
    {"grave", 0x60}, {"acute", 0xB4}, {"circumflex", 0x2C6}, {"tilde", 0x2DC}, {"macron", 0xAF}, {"breve", 0x2D8}, {"dotaccent", 0x2D9}, {"dieresis", 0xA8}, {"ring", 0x2DA}, {"cedilla", 0xB8}, {"hungarumlaut", 0x2DD}, {"ogonek", 0x2DB}, {"caron", 0x2C7}, {"emdash", 0x2014},
    {"AE", 0xC6}, {"ordfeminine", 0xAA}, {"Lslash", 0x141}, {"Oslash", 0xD8}, {"OE", 0x152}, {"ordmasculine", 0xBA}, {"ae", 0xE6}, {"dotlessi", 0x131}, {"lslash", 0x142}, {"oslash", 0xF8}, {"oe", 0x153}, {"germandbls", 0xDF},
    {"onesuperior", 0xB9}, {"logicalnot", 0xAC}, {"mu", 0xB5}, {"trademark", 0x2122}, {"Eth", 0xD0}, {"onehalf", 0xBD}, {"plusminus", 0xB1}, {"Thorn", 0xDE}, {"onequarter", 0xBC}, {"divide", 0xF7}, {"brokenbar", 0xA6}, {"degree", 0xB0}, {"thorn", 0xFE}, {"threequarters", 0xBE}, {"twosuperior", 0xB2}, {"registered", 0xAE}, {"minus", 0x2212}, {"eth", 0xF0}, {"multiply", 0xD7}, {"threesuperior", 0xB3}, {"copyright", 0xA9},
    {"Aacute", 0xC1}, {"Acircumflex", 0xC2}, {"Adieresis", 0xC4}, {"Agrave", 0xC0}, {"Aring", 0xC5}, {"Atilde", 0xC3}, {"Ccedilla", 0xC7}, {"Eacute", 0xC9}, {"Ecircumflex", 0xCA}, {"Edieresis", 0xCB}, {"Egrave", 0xC8}, {"Iacute", 0xCD}, {"Icircumflex", 0xCE}, {"Idieresis", 0xCF}, {"Igrave", 0xCC}, {"Ntilde", 0xD1}, {"Oacute", 0xD3}, {"Ocircumflex", 0xD4}, {"Odieresis", 0xD6}, {"Ograve", 0xD2}, {"Otilde", 0xD5}, {"Scaron", 0x160}, {"Uacute", 0xDA}, {"Ucircumflex", 0xDB}, {"Udieresis", 0xDC}, {"Ugrave", 0xD9}, {"Yacute", 0xDD}, {"Ydieresis", 0x178}, {"Zcaron", 0x17D},
    {"aacute", 0xE1}, {"acircumflex", 0xE2}, {"adieresis", 0xE4}, {"agrave", 0xE0}, {"aring", 0xE5}, {"atilde", 0xE3}, {"ccedilla", 0xE7}, {"eacute", 0xE9}, {"ecircumflex", 0xEA}, {"edieresis", 0xEB}, {"egrave", 0xE8}, {"iacute", 0xED}, {"icircumflex", 0xEE}, {"idieresis", 0xEF}, {"igrave", 0xEC}, {"ntilde", 0xF1}, {"oacute", 0xF3}, {"ocircumflex", 0xF4}, {"odieresis", 0xF6}, {"ograve", 0xF2}, {"otilde", 0xF5}, {"scaron", 0x161}, {"uacute", 0xFA}, {"ucircumflex", 0xFB}, {"udieresis", 0xFC}, {"ugrave", 0xF9}, {"yacute", 0xFD}, {"ydieresis", 0xFF}, {"zcaron", 0x17E},
    {"Euro", 0x20AC}, {"ff", 0xFB00}, {"ffi", 0xFB03}, {"ffl", 0xFB04}, {"nbspace", 0xA0}, {"sfthyphen", 0xAD}, {"middot", 0xB7}, {"overscore", 0xAF}, {"Abreve", 0x102}, {"abreve", 0x103}, {"Aogonek", 0x104}, {"aogonek", 0x105}, {"Cacute", 0x106}, {"cacute", 0x107}, {"Ccaron", 0x10C}, {"ccaron", 0x10D}, {"Dcaron", 0x10E}, {"dcaron", 0x10F}, {"Dcroat", 0x110}, {"dcroat", 0x111}, {"Eogonek", 0x118}, {"eogonek", 0x119}, {"Ecaron", 0x11A}, {"ecaron", 0x11B}, {"Gbreve", 0x11E}, {"gbreve", 0x11F}, {"Idotaccent", 0x130},
    {"Nacute", 0x143}, {"nacute", 0x144}, {"Ncaron", 0x147}, {"ncaron", 0x148}, {"Ohungarumlaut", 0x150}, {"ohungarumlaut", 0x151}, {"Rcaron", 0x158}, {"rcaron", 0x159}, {"Sacute", 0x15A}, {"sacute", 0x15B}, {"Scedilla", 0x15E}, {"scedilla", 0x15F}, {"Tcaron", 0x164}, {"tcaron", 0x165}, {"Uring", 0x16E}, {"uring", 0x16F}, {"Uhungarumlaut", 0x170}, {"uhungarumlaut", 0x171}, {"Zacute", 0x179}, {"zacute", 0x17A}, {"Zdotaccent", 0x17B}, {"zdotaccent", 0x17C},
    {"Alpha", 0x391}, {"Beta", 0x392}, {"Gamma", 0x393}, {"Delta", 0x394}, {"Epsilon", 0x395}, {"Zeta", 0x396}, {"Eta", 0x397}, {"Theta", 0x398}, {"Iota", 0x399}, {"Kappa", 0x39A}, {"Lambda", 0x39B}, {"Mu", 0x39C}, {"Nu", 0x39D}, {"Xi", 0x39E}, {"Omicron", 0x39F}, {"Pi", 0x3A0}, {"Rho", 0x3A1}, {"Sigma", 0x3A3}, {"Tau", 0x3A4}, {"Upsilon", 0x3A5}, {"Phi", 0x3A6}, {"Chi", 0x3A7}, {"Psi", 0x3A8}, {"Omega", 0x3A9},
    {"alpha", 0x3B1}, {"beta", 0x3B2}, {"gamma", 0x3B3}, {"delta", 0x3B4}, {"epsilon", 0x3B5}, {"zeta", 0x3B6}, {"eta", 0x3B7}, {"theta", 0x3B8}, {"iota", 0x3B9}, {"kappa", 0x3BA}, {"lambda", 0x3BB}, {"nu", 0x3BD}, {"xi", 0x3BE}, {"omicron", 0x3BF}, {"pi", 0x3C0}, {"rho", 0x3C1}, {"sigma1", 0x3C2}, {"sigma", 0x3C3}, {"tau", 0x3C4}, {"upsilon", 0x3C5}, {"phi", 0x3C6}, {"chi", 0x3C7}, {"psi", 0x3C8}, {"omega", 0x3C9}, {"theta1", 0x3D1}, {"phi1", 0x3D5}, {"omega1", 0x3D6}, {"epsilon1", 0x3F5}, {"Upsilon1", 0x3D2},
    {"universal", 0x2200}, {"existential", 0x2203}, {"partialdiff", 0x2202}, {"emptyset", 0x2205}, {"gradient", 0x2207}, {"element", 0x2208}, {"notelement", 0x2209}, {"suchthat", 0x220B}, {"product", 0x220F}, {"summation", 0x2211}, {"asteriskmath", 0x2217}, {"radical", 0x221A}, {"proportional", 0x221D}, {"infinity", 0x221E}, {"angle", 0x2220}, {"logicaland", 0x2227}, {"logicalor", 0x2228}, {"intersection", 0x2229}, {"union", 0x222A}, {"integral", 0x222B}, {"therefore", 0x2234}, {"similar", 0x223C}, {"congruent", 0x2245}, {"approxequal", 0x2248}, {"notequal", 0x2260}, {"equivalence", 0x2261}, {"lessequal", 0x2264}, {"greaterequal", 0x2265}, {"propersubset", 0x2282}, {"propersuperset", 0x2283}, {"reflexsubset", 0x2286}, {"reflexsuperset", 0x2287}, {"circleplus", 0x2295}, {"circlemultiply", 0x2297}, {"perpendicular", 0x22A5}, {"dotmath", 0x22C5},
    {"arrowleft", 0x2190}, {"arrowup", 0x2191}, {"arrowright", 0x2192}, {"arrowdown", 0x2193}, {"arrowboth", 0x2194}, {"arrowdblleft", 0x21D0}, {"arrowdblright", 0x21D2}, {"arrowdblboth", 0x21D4}, {"lozenge", 0x25CA}, {"minute", 0x2032}, {"second", 0x2033}, {"prime", 0x2032}, {"aleph", 0x2135}, {"weierstrass", 0x2118}, {"Ifraktur", 0x2111}, {"Rfraktur", 0x211C}, {"angleleft", 0x27E8}, {"angleright", 0x27E9}, {"club", 0x2663}, {"diamond", 0x2666}, {"heart", 0x2665}, {"spade", 0x2660}, {"dotlessj", 0x237}, {"ell", 0x2113}, {"openbullet", 0x25E6}, {"square", 0x25A1}, {"filledbox", 0x25A0}, {"H22073", 0x25A1}, {"H18533", 0x25A0}};
#define PDN_ALL (sizeof pdn_name / sizeof *pdn_name)
#define PDN_CFF 229
#define PDN_STRINGS 391                                               /* CFF has so many of its own; those from 229 on are of rare expert fonts, and are met by number only */
static uint32_t pdn_unicode(const char *s) {
    if (!s || !strcmp(s, ".notdef")) return 0;
    for (size_t k = 1; k < PDN_ALL; k++) if (!strcmp(s, pdn_name[k].name)) return pdn_name[k].u;
    const char *hex = !strncmp(s, "uni", 3) && strlen(s) >= 7 ? s + 3 : *s == 'u' && strlen(s) >= 5 && strlen(s) <= 7 ? s + 1 : NULL;
    if (hex) { uint32_t v = 0; const size_t most = hex == s + 3 ? 4 : 6; size_t k = 0; for (; hex[k] && k < most; k++) { const int d = hx_digit((uint8_t)hex[k]); if (d < 0) break; v = v << 4 | (uint32_t)d; } if (k >= 4 && v < 0x110000 && !(v >= 0xD800 && v < 0xE000)) return v; }
    const char *dot = strchr(s, '.'); if (dot && dot > s && dot - s < 60) { char t[64]; memcpy(t, s, (size_t)(dot - s)); t[dot - s] = 0; return pdn_unicode(t); }      /* a.sc */
    return 0;
}
static const char *pdn_named(uint32_t u) { for (size_t k = 1; k < PDN_ALL; k++) if (pdn_name[k].u == u) return pdn_name[k].name; return NULL; }
static uint32_t pdn_standard(uint32_t c) {                            /* StandardEncoding: code -> place in pdn_name */
    static const uint8_t from[] = {161, 177, 182, 191, 193, 202, 205, 225, 227, 232, 241, 245, 248}, to[] = {175, 180, 189, 191, 200, 203, 208, 225, 227, 235, 241, 245, 251}, first[] = {96, 111, 115, 123, 124, 132, 134, 138, 139, 140, 144, 145, 146};
    if (c >= 32 && c < 127) return c - 31;
    for (size_t k = 0; k < sizeof from; k++) if (c >= from[k] && c <= to[k]) return first[k] + c - from[k];
    return 0;
}
static uint32_t pdn_win(uint32_t c) { return c < 32 ? 0 : c == 127 ? 0x2022 : c >= 128 && c < 160 ? pdt_win[c - 128] : c == 160 ? 32 : c == 173 ? 45 : c; }
static uint32_t pdn_mac(uint32_t c) { return c < 32 || c == 127 ? 0 : c < 128 ? c : c == 202 ? 32 : pdt_nth(pdt_mac, c - 128); }
static uint32_t pdn_symbol(uint32_t c) {
    static const char low[] = " !∀#∃%&∋()∗+,−./0123456789:;<=>?≅ΑΒΧΔΕΦΓΗΙϑΚΛΜΝΟΠΘΡΣΤΥςΩΞΨΖ[∴]⊥_‾αβχδεφγηιϕκλμνοπθρστυϖωξψζ{|}∼", high[] = "€ϒ′≤⁄∞ƒ♣♦♥♠↔←↑→↓°±″≥×∝∂•÷≠≡≈…⏐⎯↵ℵℑℜ℘⊗⊕∅∩∪⊃⊇⊄⊂⊆∈∉∠∇®©™∏√⋅¬∧∨⇔⇐⇑⇒⇓◊⟨®©™∑⎛⎜⎝⎡⎢⎣⎧⎨⎩⎪";
    return c >= 32 && c < 127 ? pdt_nth(low, c - 32) : c >= 160 && c < 240 ? pdt_nth(high, c - 160) : c == 241 ? 0x27E9 : c == 242 ? 0x222B : 0;
}
static uint32_t pdn_dingbat(uint32_t c) {
    static const uint16_t odd[][2] = {{0x25, 0x260E}, {0x2A, 0x261B}, {0x2B, 0x261E}, {0x48, 0x2605}, {0x6C, 0x25CF}, {0x6E, 0x25A0}, {0x73, 0x25B2}, {0x74, 0x25BC}, {0x75, 0x25C6}, {0x77, 0x25D7}, {0xA8, 0x2663}, {0xA9, 0x2666}, {0xAA, 0x2665}, {0xAB, 0x2660}, {0xD5, 0x2192}, {0xD6, 0x2194}, {0xD7, 0x2195}};
    for (size_t k = 0; k < sizeof odd / sizeof *odd; k++) if (odd[k][0] == c) return odd[k][1];
    return c == 32 ? 32 : c > 32 && c < 127 ? 0x2701 + c - 0x21 : c >= 0xA1 && c < 0xA8 ? 0x2761 + c - 0xA1 : c >= 0xAC && c < 0xB6 ? 0x2460 + c - 0xAC : c >= 0xB6 && c < 0xD5 ? 0x2776 + c - 0xB6 : c >= 0xD8 && c < 0xFF ? 0x2798 + c - 0xD8 : 0;
}

/* how wide the letters 32 .. 126 of the usual fonts are, which a file may leave out */
static const uint16_t pdw_sans[95] = {278, 278, 355, 556, 556, 889, 667, 191, 333, 333, 389, 584, 278, 333, 278, 278, 556, 556, 556, 556, 556, 556, 556, 556, 556, 556, 278, 278, 584, 584, 584, 556, 1015, 667, 667, 722, 722, 667, 611, 778, 722, 278, 500, 667, 556, 833, 722, 778, 667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611, 278, 278, 278, 469, 556, 333, 556, 556, 500, 556, 556, 278, 556, 556, 222, 222, 500, 222, 833, 556, 556, 556, 556, 333, 500, 278, 556, 500, 722, 500, 500, 500, 334, 260, 334, 584};
static const uint16_t pdw_sans_b[95] = {278, 333, 474, 556, 556, 889, 722, 238, 333, 333, 389, 584, 278, 333, 278, 278, 556, 556, 556, 556, 556, 556, 556, 556, 556, 556, 333, 333, 584, 584, 584, 611, 975, 722, 722, 722, 722, 667, 611, 778, 722, 278, 556, 722, 611, 833, 722, 778, 667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611, 333, 278, 333, 584, 556, 333, 556, 611, 556, 611, 556, 333, 611, 611, 278, 278, 556, 278, 889, 611, 611, 611, 611, 389, 556, 333, 611, 556, 778, 556, 556, 500, 389, 280, 389, 584};
static const uint16_t pdw_serif[95] = {250, 333, 408, 500, 500, 833, 778, 180, 333, 333, 500, 564, 250, 333, 250, 278, 500, 500, 500, 500, 500, 500, 500, 500, 500, 500, 278, 278, 564, 564, 564, 444, 921, 722, 667, 667, 722, 611, 556, 722, 722, 333, 389, 722, 611, 889, 722, 722, 556, 722, 667, 556, 611, 722, 722, 944, 722, 722, 611, 333, 278, 333, 469, 500, 333, 444, 500, 444, 500, 444, 333, 500, 500, 278, 278, 500, 278, 778, 500, 500, 500, 500, 333, 389, 278, 500, 500, 722, 500, 500, 444, 480, 200, 480, 541};
static const uint16_t pdw_serif_b[95] = {250, 333, 555, 500, 500, 1000, 833, 278, 333, 333, 500, 570, 250, 333, 250, 278, 500, 500, 500, 500, 500, 500, 500, 500, 500, 500, 333, 333, 570, 570, 570, 500, 930, 722, 667, 722, 722, 667, 611, 778, 778, 389, 500, 778, 667, 944, 722, 778, 611, 778, 722, 556, 667, 722, 722, 1000, 722, 722, 667, 333, 278, 333, 581, 500, 333, 500, 556, 444, 556, 444, 333, 500, 556, 278, 333, 556, 278, 833, 556, 500, 556, 556, 444, 389, 333, 556, 500, 722, 500, 500, 444, 394, 220, 394, 520};
static const uint16_t pdw_serif_i[95] = {250, 333, 420, 500, 500, 833, 778, 214, 333, 333, 500, 675, 250, 333, 250, 278, 500, 500, 500, 500, 500, 500, 500, 500, 500, 500, 333, 333, 675, 675, 675, 500, 920, 611, 611, 667, 722, 611, 611, 722, 722, 333, 444, 667, 556, 833, 667, 722, 611, 722, 611, 500, 556, 722, 611, 833, 611, 556, 556, 389, 278, 389, 422, 500, 333, 500, 500, 444, 500, 444, 278, 500, 500, 278, 278, 444, 278, 722, 500, 500, 500, 500, 389, 389, 278, 500, 444, 667, 444, 444, 389, 400, 275, 400, 541};
static double pdw_usual(const PdFont *f, uint32_t u) {
    static const char plain[] = "AAAAAAACEEEEIIIIDNOOOOO*OUUUUYPsaaaaaaaceeeeiiiidnooooo/ouuuuypy";      /* 0xC0 .. 0xFF without their accents */
    if (f->mono) return 600;
    if (u >= 0xC0 && u <= 0xFF) u = (uint8_t)plain[u - 0xC0];
    if (u == 0x2018 || u == 0x2019 || u == 0x201A) return f->serif ? 333 : f->bold ? 278 : 222;
    if (u == 0x2013) { return f->serif ? 500 : 556; } if (u == 0x2014) { return 1000; } if (u == 0x2022) { return 350; }
    if (u < 32 || u > 126) return f->serif ? 500 : 556;
    return (!f->serif ? f->bold ? pdw_sans_b : pdw_sans : f->bold ? pdw_serif_b : f->italic ? pdw_serif_i : pdw_serif)[u - 32];
}

/* ================================================================ code maps */

static uint32_t pdc_code(const PdV *x) { uint32_t c = 0; for (uint32_t k = 0; k < x->n && k < 4; k++) c = c << 8 | x->s[k]; return c; }
static PdRange *pdc_add(PdMap *m, uint8_t w, uint32_t lo, uint32_t hi, uint32_t to) { if (m->n == m->cap) { m->cap = m->cap ? 2 * m->cap : 256; m->r = (PdRange *)edit_xrealloc(m->r, (size_t)m->cap * sizeof *m->r); } PdRange *r = &m->r[m->n++]; memset(r, 0, sizeof *r); r->w = w; r->lo = lo; r->hi = hi; r->to = to; return r; }
static void pdc_text(PdMap *m, uint8_t w, uint32_t lo, uint32_t hi, const PdV *to) {      /* UTF-16 */
    if (to->kind != PD_STR || to->n < 1) return;
    const uint32_t c = to->n == 1 ? to->s[0] : (uint32_t)to->s[0] << 8 | to->s[1];
    if (to->n <= 2 && !(c >= 0xD800 && c < 0xE000)) { pdc_add(m, w, lo, hi, c); return; }
    for (uint32_t k = lo; k <= hi && k - lo < 256 && to->n <= 128; k++) { uint8_t b[128]; const uint32_t n = to->n & ~1u; const uint64_t at = m->text.n; memcpy(b, to->s, n); if (!n) return; b[n - 1] = (uint8_t)(b[n - 1] + (k - lo)); hx_to_utf8("utf-16be", b, n, &m->text); PdRange *r = pdc_add(m, w, k, k, 0); r->at = (uint32_t)at; r->n = (uint32_t)(m->text.n - at); if (k == UINT32_MAX) return; }
}
static int pdc_cmp(const void *a, const void *b) { const PdRange *x = (const PdRange *)a, *y = (const PdRange *)b; return x->w != y->w ? (x->w < y->w ? -1 : 1) : x->lo != y->lo ? (x->lo < y->lo ? -1 : 1) : 0; }
static void pdc_read(const WJBuf *t, PdMap *m) {
    PdArena mem = {NULL}; PdLex l = {t->p, t->n, 0, &mem, 0, 0}; PdV x, y, z; int how = 0;      /* 1 codespace, 2 cidrange, 3 cidchar, 4 bfrange, 5 bfchar */
    while (pdl_value(&l, &x) && m->n < 2000000) {
        if (x.kind == PD_WORD) { how = pd_is(&x, "begincodespacerange") ? 1 : pd_is(&x, "begincidrange") ? 2 : pd_is(&x, "begincidchar") ? 3 : pd_is(&x, "beginbfrange") ? 4 : pd_is(&x, "beginbfchar") ? 5 : 0; continue; }
        if (!how || x.kind != PD_STR || !x.n || x.n > 4) continue;
        const uint8_t w = (uint8_t)x.n; const uint32_t lo = pdc_code(&x);
        if (!pdl_value(&l, &y)) break;
        if (how == 1) { if (y.kind == PD_STR && y.n == w && m->nspace < 64) { m->space[m->nspace].w = w; memcpy(m->space[m->nspace].lo, x.s, w); memcpy(m->space[m->nspace++].hi, y.s, w); } continue; }
        if (how == 3) { if (y.kind == PD_INT) pdc_add(m, w, lo, lo, (uint32_t)y.i); continue; }
        if (how == 5) { pdc_text(m, w, lo, lo, &y); continue; }
        if (!pdl_value(&l, &z)) break;
        const uint32_t hi = pdc_code(&y); if (y.kind != PD_STR || hi < lo) continue;
        if (how == 2) { if (z.kind == PD_INT) pdc_add(m, w, lo, hi, (uint32_t)z.i); }
        else if (z.kind == PD_ARR) { for (uint32_t k = 0; k < z.n && k <= hi - lo; k++) pdc_text(m, w, lo + k, lo + k, &z.a[k]); } else pdc_text(m, w, lo, hi, &z);
    }
    if (m->n) qsort(m->r, m->n, sizeof *m->r, pdc_cmp);
    pdm_free(&mem);
}
static const PdRange *pdc_find(const PdMap *m, uint8_t w, uint32_t c) {      /* w 0: of any length */
    if (!w) { for (uint8_t k = 1; k < 5; k++) { const PdRange *r = pdc_find(m, k, c); if (r) return r; } return NULL; }
    uint32_t a = 0, b = m->n; while (a < b) { const uint32_t k = (a + b) / 2; const PdRange *r = &m->r[k]; if (r->w < w || (r->w == w && r->lo <= c)) a = k + 1; else b = k; }
    return a && m->r[a - 1].w == w && c <= m->r[a - 1].hi ? &m->r[a - 1] : NULL;
}

/* ================================================================ outlines */

static void pdq_num(WJBuf *o, double x, int digits) {                 /* a blank, and a number without needless zeros */
    char t[64]; if (!isfinite(x)) { x = 0; } if (x > 1e9) { x = 1e9; } if (x < -1e9) { x = -1e9; }
    int n = snprintf(t, sizeof t, " %.*f", digits, x); if (digits) { while (n > 2 && t[n - 1] == '0') n--; if (t[n - 1] == '.') n--; }
    if (n == 3 && !memcmp(t, " -0", 3)) { t[1] = '0'; n = 2; }
    wjb_put(o, t, (uint64_t)n);
}
typedef struct { WJBuf *o; double x, y; int open; } PdPen;
static void pdq_to(PdPen *p, char c, const double *v, int n) { wjb_put(p->o, &c, 1); for (int k = 0; k < n; k++) pdq_num(p->o, v[k], 2); p->x = v[n - 2]; p->y = v[n - 1]; }
static void pdq_close(PdPen *p) { if (p->open) vu_s(p->o, "Z"); p->open = 0; }
static void pdq_move(PdPen *p, double x, double y) { pdq_close(p); p->x = x; p->y = y; }
static void pdq_begin(PdPen *p) { if (!p->open) { const double v[2] = {p->x, p->y}; pdq_to(p, 'M', v, 2); p->open = 1; } }
static void pdq_line(PdPen *p, double dx, double dy) { pdq_begin(p); const double v[2] = {p->x + dx, p->y + dy}; pdq_to(p, 'L', v, 2); }
static void pdq_curve(PdPen *p, const double *d) { pdq_begin(p); double v[6]; v[0] = p->x + d[0]; v[1] = p->y + d[1]; v[2] = v[0] + d[2]; v[3] = v[1] + d[3]; v[4] = v[2] + d[4]; v[5] = v[3] + d[5]; pdq_to(p, 'C', v, 6); }

/* ---------------------------------------------------------------- TrueType */
static uint32_t pdg_16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }
static int32_t pdg_s16(const uint8_t *p) { return (int16_t)pdg_16(p); }
static uint32_t pdg_32(const uint8_t *p) { return pdg_16(p) << 16 | pdg_16(p + 2); }
static const uint8_t *pdg_table(const WJBuf *f, const char *tag, uint64_t *n) {
    if (f->n < 12) return NULL;
    const uint64_t base = !memcmp(f->p, "ttcf", 4) && f->n > 16 && pdg_32(f->p + 12) < f->n - 12 ? pdg_32(f->p + 12) : 0; const uint32_t many = pdg_16(f->p + base + 4);
    for (uint32_t k = 0; k < many && base + 28 + 16 * (uint64_t)k <= f->n; k++) { const uint8_t *e = f->p + base + 12 + 16 * (uint64_t)k; const uint64_t at = pdg_32(e + 8), l = pdg_32(e + 12); if (!memcmp(e, tag, 4)) { if (at >= f->n) return NULL; *n = l < f->n - at ? l : f->n - at; return f->p + at; } }
    return NULL;
}
static void pdg_glyf(const PdFont *f, uint32_t g, const double m[6], int deep, WJBuf *o) {
    const uint32_t w = f->longloca ? 4 : 2; if (deep > 6 || ((uint64_t)g + 2) * w > f->nloca) return;
    const uint64_t a = f->longloca ? pdg_32(f->loca + 4ull * g) : 2ull * pdg_16(f->loca + 2ull * g), z = f->longloca ? pdg_32(f->loca + 4ull * g + 4) : 2ull * pdg_16(f->loca + 2ull * g + 2);
    if (z <= a + 10 || z > f->nglyf) return;
    const uint8_t *p = f->glyf + a, *e = f->glyf + z; const int32_t many = pdg_s16(p); p += 10;
    if (many < 0) {
        for (uint32_t flags = 32; flags & 32 && e - p >= 4;) {        /* glyphs made of others */
            flags = pdg_16(p); const uint32_t sub = pdg_16(p + 2); double t[6] = {1, 0, 0, 1, 0, 0}, r[6]; p += 4;
            const int need = (flags & 1 ? 4 : 2) + (flags & 8 ? 2 : flags & 64 ? 4 : flags & 128 ? 8 : 0); if (e - p < need) return;
            if (flags & 1) { if (flags & 2) { t[4] = pdg_s16(p); t[5] = pdg_s16(p + 2); } p += 4; } else { if (flags & 2) { t[4] = (int8_t)p[0]; t[5] = (int8_t)p[1]; } p += 2; }
            if (flags & 8) { t[0] = t[3] = pdg_s16(p) / 16384.0; p += 2; } else if (flags & 64) { t[0] = pdg_s16(p) / 16384.0; t[3] = pdg_s16(p + 2) / 16384.0; p += 4; } else if (flags & 128) { for (int k = 0; k < 4; k++) t[k] = pdg_s16(p + 2 * k) / 16384.0; p += 8; }
            r[0] = t[0] * m[0] + t[1] * m[2]; r[1] = t[0] * m[1] + t[1] * m[3]; r[2] = t[2] * m[0] + t[3] * m[2]; r[3] = t[2] * m[1] + t[3] * m[3]; r[4] = t[4] * m[0] + t[5] * m[2] + m[4]; r[5] = t[4] * m[1] + t[5] * m[3] + m[5];
            pdg_glyf(f, sub, r, deep + 1, o); if (o->n > 4u << 20) return;
        }
        return;
    }
    if (e - p < 2 * many + 2 || !many) return;
    const uint8_t *ends = p; const uint32_t n = pdg_16(ends + 2 * (many - 1)) + 1; p += 2 * many; const uint32_t skip = pdg_16(p); p += 2; if (e - p < (int64_t)skip) return;
    p += skip; uint8_t *fl = (uint8_t *)edit_xmalloc(n); double *x = (double *)edit_xmalloc(2 * (size_t)n * sizeof *x), *y = x + n; int ok = 1; int32_t v = 0;
    for (uint32_t k = 0; k < n && ok;) { if (p >= e) { ok = 0; break; } const uint8_t c = *p++; uint32_t r = 1; if (c & 8) { if (p >= e) { ok = 0; break; } r += *p++; } while (r-- && k < n) fl[k++] = c; }
    for (uint32_t k = 0; k < n && ok; k++) { if (fl[k] & 2) { if (p >= e) { ok = 0; break; } v += fl[k] & 16 ? *p : -(int32_t)*p; p++; } else if (!(fl[k] & 16)) { if (e - p < 2) { ok = 0; break; } v += pdg_s16(p); p += 2; } x[k] = v; }
    v = 0;
    for (uint32_t k = 0; k < n && ok; k++) { if (fl[k] & 4) { if (p >= e) { ok = 0; break; } v += fl[k] & 32 ? *p : -(int32_t)*p; p++; } else if (!(fl[k] & 32)) { if (e - p < 2) { ok = 0; break; } v += pdg_s16(p); p += 2; } y[k] = v; }
    for (uint32_t k = 0; k < n && ok; k++) { const double q = x[k]; x[k] = q * m[0] + y[k] * m[2] + m[4]; y[k] = q * m[1] + y[k] * m[3] + m[5]; }
    PdPen pen = {o, 0, 0, 0}; uint32_t from = 0;
    for (int32_t c = 0; c < many && ok; c++) {
        const uint32_t to = pdg_16(ends + 2 * c), l = to - from + 1; if (to < from || to >= n) break;
        if (l > 1) {                                                  /* between two points off the line lies one on it, in the middle */
            const uint32_t on0 = fl[from] & 1 ? from : UINT32_MAX, last = to; double sx, sy, v4[4];
            if (on0 != UINT32_MAX) { sx = x[from]; sy = y[from]; } else if (fl[last] & 1) { sx = x[last]; sy = y[last]; } else { sx = (x[from] + x[last]) / 2; sy = (y[from] + y[last]) / 2; }
            pdq_move(&pen, sx, sy); pdq_begin(&pen);
            for (uint32_t k = on0 != UINT32_MAX ? 1 : 0; k < l; k++) {
                const uint32_t i = from + k, j = from + (k + 1) % l;
                if (fl[i] & 1) { v4[0] = x[i]; v4[1] = y[i]; pdq_to(&pen, 'L', v4, 2); continue; }
                v4[0] = x[i]; v4[1] = y[i]; if (k + 1 == l) { v4[2] = sx; v4[3] = sy; } else if (fl[j] & 1) { v4[2] = x[j]; v4[3] = y[j]; k++; } else { v4[2] = (x[i] + x[j]) / 2; v4[3] = (y[i] + y[j]) / 2; }
                pdq_to(&pen, 'Q', v4, 4);
            }
            pdq_close(&pen);
        }
        from = to + 1;
    }
    free(fl); free(x);
}
static uint32_t pdg_cmap(const PdFont *f, int platform, int encoding, uint32_t c) {
    uint64_t n = 0; const uint8_t *p = pdg_table(&f->file, "cmap", &n), *t = NULL; uint64_t l = 0; if (!p || n < 4) return 0;
    for (uint32_t k = 0; k < pdg_16(p + 2) && 12 + 8 * (uint64_t)k <= n; k++) { const uint8_t *e = p + 4 + 8 * (uint64_t)k; const uint32_t pl = pdg_16(e), en = pdg_16(e + 2), at = pdg_32(e + 4); if (at + 8ull <= n && (platform < 0 ? pl == 0 || (pl == 3 && (en == 1 || en == 10)) : pl == (uint32_t)platform && en == (uint32_t)encoding)) { t = p + at; l = n - at; if (pdg_16(t) == 12) break; } }
    if (!t) return 0;
    switch (pdg_16(t)) {
    case 0: return c < 256 && l >= 262 ? t[6 + c] : 0;
    case 6: { const uint32_t a = l >= 10 ? pdg_16(t + 6) : 0, m = l >= 10 ? pdg_16(t + 8) : 0; return c >= a && c - a < m && 12 + 2ull * (c - a) <= l ? pdg_16(t + 10 + 2 * (c - a)) : 0; }
    case 12: if (l >= 16) { const uint32_t m = pdg_32(t + 12); for (uint32_t k = 0; k < m && 28 + 12 * (uint64_t)k <= l; k++) { const uint8_t *g = t + 16 + 12 * (uint64_t)k; if (c >= pdg_32(g) && c <= pdg_32(g + 4)) return pdg_32(g + 8) + c - pdg_32(g); } } return 0;
    case 4: if (l >= 16 && c < 65536) {
        const uint64_t s = pdg_16(t + 6); if (16 + 4 * s > l) return 0;
        for (uint64_t k = 0; k < s; k += 2) {
            const uint32_t to = pdg_16(t + 14 + k), a = pdg_16(t + 16 + s + k), d = pdg_16(t + 16 + 2 * s + k), r = pdg_16(t + 16 + 3 * s + k); if (c > to) continue;
            if (c < a) return 0;
            if (!r) return (c + d) & 0xFFFF;
            const uint64_t at = 16 + 3 * s + k + r + 2 * (uint64_t)(c - a); if (at + 2 > l) return 0;
            const uint32_t g = pdg_16(t + at); return g ? (g + d) & 0xFFFF : 0;
        }
    } return 0;
    default: return 0;
    }
}
static uint32_t pdg_post(const PdFont *f, const char *name) {         /* by the name that the font itself gives a glyph */
    uint64_t n = 0; const uint8_t *p = pdg_table(&f->file, "post", &n); if (!name || !p || n < 34 || pdg_32(p) != 0x20000) return 0;
    const uint32_t many = pdg_16(p + 32); uint64_t at = 34 + 2ull * many; uint32_t no = 0; const size_t l = strlen(name);
    for (; at < n; no++) { const uint32_t m = p[at]; if (at + 1 + m > n) break; if (m == l && !memcmp(p + at + 1, name, l)) { for (uint32_t g = 0; g < many && 36 + 2ull * g <= n; g++) if (pdg_16(p + 34 + 2ull * g) == 258 + no) return g; return 0; } at += 1 + m; }
    return 0;
}
static int pdg_truetype(PdFont *f) {
    uint64_t nh = 0, nm = 0; const uint8_t *head = pdg_table(&f->file, "head", &nh), *maxp = pdg_table(&f->file, "maxp", &nm); f->loca = pdg_table(&f->file, "loca", &f->nloca); f->glyf = pdg_table(&f->file, "glyf", &f->nglyf);
    if (!head || nh < 54 || !f->loca || !f->glyf) return -1;
    const uint32_t em = pdg_16(head + 18); f->longloca = pdg_16(head + 50) != 0; f->glyphs = maxp && nm >= 6 ? pdg_16(maxp + 4) : (uint32_t)(f->nloca / (f->longloca ? 4 : 2)); f->unit[0] = f->unit[3] = 1.0 / (em ? em : 1000); return 0;
}

/* ---------------------------------------------------------------- CFF, and the glyphs of Type 2 */
static int pdg_index(const uint8_t *p, const uint8_t *end, PdIndex *x, const uint8_t **next) {
    memset(x, 0, sizeof *x); if (end - p < 2) return -1;
    x->n = pdg_16(p); if (!x->n) { *next = p + 2; return 0; }
    if (end - p < 3 || (x->size = p[2]) < 1 || x->size > 4 || (uint64_t)(end - p) < 3 + ((uint64_t)x->n + 1) * (uint64_t)x->size) return -1;
    x->off = p + 3; x->data = x->off + ((uint64_t)x->n + 1) * (uint64_t)x->size - 1; x->end = end; uint32_t z = 0; for (int k = 0; k < x->size; k++) z = z << 8 | x->off[(uint64_t)x->n * (uint64_t)x->size + (uint64_t)k];
    if (z < 1 || z > (uint64_t)(end - x->data)) return -1;
    *next = x->data + z; return 0;
}
static const uint8_t *pdg_item(const PdIndex *x, uint32_t k, uint32_t *n) {
    uint32_t a = 0, z = 0; *n = 0; if (k >= x->n) return NULL;
    for (int i = 0; i < x->size; i++) { a = a << 8 | x->off[(uint64_t)k * (uint64_t)x->size + (uint64_t)i]; z = z << 8 | x->off[((uint64_t)k + 1) * (uint64_t)x->size + (uint64_t)i]; }
    if (a < 1 || z < a || z > (uint64_t)(x->end - x->data)) return NULL;
    *n = z - a; return x->data + a;
}
static uint32_t pdg_entry(const uint8_t *p, uint32_t n, int op, double *v, uint32_t most) {      /* an entry of a DICT; 12 7 is 0xC07 -> how many numbers */
    double a[48]; uint32_t m = 0;
    for (uint32_t k = 0; k < n;) {
        const uint8_t c = p[k++];
        if (c <= 21) { int o = c; if (c == 12) { if (k >= n) return 0; o = 0xC00 | p[k++]; } if (o == op) { if (m > most) m = most; memcpy(v, a, m * sizeof *a); return m; } m = 0; continue; }
        double x = 0;
        if (c == 28 && k + 2 <= n) { x = pdg_s16(p + k); k += 2; } else if (c == 29 && k + 4 <= n) { x = (int32_t)pdg_32(p + k); k += 4; } else if (c >= 32 && c <= 246) x = c - 139; else if (c >= 247 && c <= 250 && k < n) x = (c - 247) * 256 + p[k++] + 108; else if (c >= 251 && c <= 254 && k < n) x = -(c - 251) * 256 - p[k++] - 108;
        else if (c == 30) { char t[40]; uint32_t q = 0; int stop = 0; while (k < n && !stop) { const uint8_t b = p[k++]; for (int h = 0; h < 2 && !stop; h++) { const int d = h ? b & 15 : b >> 4; if (d == 15) { stop = 1; continue; } if (q < 36) { if (d < 10) t[q++] = (char)('0' + d); else if (d == 10) t[q++] = '.'; else if (d == 11) t[q++] = 'E'; else if (d == 12) { t[q++] = 'E'; t[q++] = '-'; } else if (d == 14) t[q++] = '-'; } } } t[q] = 0; x = strtod(t, NULL); }
        if (m < 48) a[m++] = x;
    }
    return 0;
}
static int pdg_cff(PdFont *f) {
    const uint8_t *p = f->file.p, *end = p + f->file.n, *at, *top; PdIndex names, tops; uint32_t n = 0; double v[6];
    if (f->file.n < 4 || p[2] > f->file.n) return -1;
    if (pdg_index(p + p[2], end, &names, &at) || pdg_index(at, end, &tops, &at) || pdg_index(at, end, &f->strings, &at) || pdg_index(at, end, &f->gsub, &at) || !(top = pdg_item(&tops, 0, &n))) return -1;
    f->end = end; if (pdg_entry(top, n, 17, v, 1) != 1 || v[0] < 4 || v[0] >= (double)f->file.n || pdg_index(p + (uint64_t)v[0], end, &f->chars, &at) || !f->chars.n) return -1;
    f->glyphs = f->chars.n; f->cid = pdg_entry(top, n, 0xC1E, v, 3) == 3; if (pdg_entry(top, n, 0xC07, v, 6) == 6 && v[0] != 0) memcpy(f->unit, v, sizeof f->unit); else f->unit[0] = f->unit[3] = 0.001;
    PdIndex fonts; memset(&fonts, 0, sizeof fonts); f->nfd = 1;
    if (f->cid) { if (pdg_entry(top, n, 0xC24, v, 1) != 1 || v[0] < 4 || v[0] >= (double)f->file.n || pdg_index(p + (uint64_t)v[0], end, &fonts, &at) || !fonts.n || fonts.n > 256) return -1; f->nfd = fonts.n; if (pdg_entry(top, n, 0xC25, v, 1) == 1 && v[0] > 3 && v[0] < (double)f->file.n) f->fdsel = p + (uint64_t)v[0]; }
    f->sub = (PdIndex *)pdm(&f->mem, f->nfd * sizeof *f->sub);
    for (uint32_t k = 0; k < f->nfd; k++) {
        uint32_t m = n; const uint8_t *d = f->cid ? pdg_item(&fonts, k, &m) : top; double w[2], s; if (!d || pdg_entry(d, m, 18, w, 2) != 2 || w[0] < 0 || w[1] < 0 || w[0] + w[1] > (double)f->file.n) continue;
        if (f->cid && !k && pdg_entry(d, m, 0xC07, v, 6) == 6 && v[0] != 0) { if (pdg_entry(top, n, 0xC07, w + 0, 0) || f->unit[0] >= 0.5) f->unit[0] *= v[0], f->unit[3] *= v[3]; else memcpy(f->unit, v, sizeof f->unit); (void)pdg_entry(d, m, 18, w, 2); }
        if (pdg_entry(p + (uint64_t)w[1], (uint32_t)w[0], 19, &s, 1) == 1 && s > 0 && w[1] + s < (double)f->file.n && pdg_index(p + (uint64_t)(w[1] + s), end, &f->sub[k], &at)) memset(&f->sub[k], 0, sizeof f->sub[k]);
    }
    f->set = (uint16_t *)pdm(&f->mem, (f->glyphs + 1) * sizeof *f->set); const uint32_t have = pdg_entry(top, n, 15, v, 1); const uint32_t where = have && v[0] >= 0 && v[0] < (double)f->file.n ? (uint32_t)v[0] : 0;
    if (where <= 2) { for (uint32_t k = 0; k < f->glyphs; k++) f->set[k] = (uint16_t)(k < PDN_CFF || f->cid ? k : 0); return 0; }
    at = p + where; const uint8_t how = *at++;
    for (uint32_t g = 1; g < f->glyphs;) { if (how == 0) { if (end - at < 2) break; f->set[g++] = (uint16_t)pdg_16(at); at += 2; continue; } if (end - at < (how == 1 ? 3 : 4)) break; uint32_t s = pdg_16(at), m = how == 1 ? at[2] : pdg_16(at + 2); at += how == 1 ? 3 : 4; for (m++; m && g < f->glyphs; m--) f->set[g++] = (uint16_t)s++; }
    return 0;
}
static int pdg_set_name(const PdFont *f, uint32_t g, char *o, size_t room) {      /* what glyph g is called */
    const uint32_t s = f->set[g], own = s >= PDN_STRINGS ? s - PDN_STRINGS : 0; uint32_t n = 0; if (s < PDN_CFF) { snprintf(o, room, "%s", pdn_name[s].name); return 1; }
    const uint8_t *p = s >= PDN_STRINGS ? pdg_item(&f->strings, own, &n) : NULL; if (!p || n >= room) return 0;
    memcpy(o, p, n); o[n] = 0; return 1;
}
static uint32_t pdg_by_name(const PdFont *f, const char *name) { char t[128]; for (uint32_t g = 0; name && f->set && g < f->glyphs; g++) if (pdg_set_name(f, g, t, sizeof t) && !strcmp(t, name)) return g; return 0; }
static uint32_t pdg_fd(const PdFont *f, uint32_t g) {
    const uint8_t *p = f->fdsel; if (!p || p >= f->end) return 0;
    if (*p == 0) return (uint64_t)(f->end - p) > 1ull + g && p[1 + g] < f->nfd ? p[1 + g] : 0;
    if (*p == 3 && f->end - p >= 5) for (uint32_t k = 0, m = pdg_16(p + 1); k < m && 8ull + 3ull * k <= (uint64_t)(f->end - p); k++) if (g >= pdg_16(p + 3 + 3 * k) && g < pdg_16(p + 6 + 3 * k)) return p[5 + 3 * k] < f->nfd ? p[5 + 3 * k] : 0;
    return 0;
}
typedef struct { const PdFont *f; const PdIndex *sub; PdPen pen; double v[64]; uint32_t n, hints, work; int wide, deep; } PdT2;
static int pdg_t2(PdT2 *t, const uint8_t *p, uint32_t n);
static void pdg_glyph2(const PdFont *f, uint32_t g, double x, double y, int deep, WJBuf *o) { uint32_t n = 0; const uint8_t *p = pdg_item(&f->chars, g, &n); PdT2 t; memset(&t, 0, sizeof t); t.f = f; t.sub = &f->sub[pdg_fd(f, g)]; t.pen.o = o; t.pen.x = x; t.pen.y = y; t.deep = deep; if (p) (void)pdg_t2(&t, p, n); pdq_close(&t.pen); }
static void pdg_drop(PdT2 *t, uint32_t want) { if (!t->wide) { if (t->n > want) { memmove(t->v, t->v + 1, (t->n - 1) * sizeof *t->v); t->n--; } t->wide = 1; } }      /* in front of the first operator may stand a width */
static int pdg_t2(PdT2 *t, const uint8_t *p, uint32_t n) {            /* 1: the glyph is finished */
    double *v = t->v;
    for (uint32_t k = 0; k < n;) {
        const uint8_t c = p[k++]; if (++t->work > 200000 || t->pen.o->n > 4u << 20) return 1;
        if (c >= 32 || c == 28) {
            double x;
            if (c == 28) { if (k + 2 > n) return 1; x = pdg_s16(p + k); k += 2; } else if (c <= 246) x = c - 139; else if (c < 255) { if (k >= n) return 1; x = c <= 250 ? (c - 247) * 256 + p[k] + 108 : -(c - 251) * 256 - p[k] - 108; k++; } else { if (k + 4 > n) return 1; x = (int32_t)pdg_32(p + k) / 65536.0; k += 4; }
            if (t->n < 64) v[t->n++] = x;
            continue;
        }
        const uint32_t m = t->n; uint32_t i = 0;
        switch (c) {
        case 1: case 3: case 18: case 23: pdg_drop(t, m & ~1u); t->hints += t->n / 2; break;
        case 19: case 20: pdg_drop(t, m & ~1u); t->hints += t->n / 2; k += (t->hints + 7) / 8; break;
        case 21: pdg_drop(t, 2); if (t->n >= 2) pdq_move(&t->pen, t->pen.x + v[0], t->pen.y + v[1]); break;
        case 22: pdg_drop(t, 1); if (t->n) pdq_move(&t->pen, t->pen.x + v[0], t->pen.y); break;
        case 4: pdg_drop(t, 1); if (t->n) pdq_move(&t->pen, t->pen.x, t->pen.y + v[0]); break;
        case 5: for (; i + 2 <= m; i += 2) pdq_line(&t->pen, v[i], v[i + 1]); break;
        case 6: case 7: for (; i < m; i++) { if ((i & 1) == (c == 6 ? 0u : 1u)) pdq_line(&t->pen, v[i], 0); else pdq_line(&t->pen, 0, v[i]); } break;
        case 8: for (; i + 6 <= m; i += 6) pdq_curve(&t->pen, v + i); break;
        case 24: for (; i + 8 <= m; i += 6) pdq_curve(&t->pen, v + i); if (i + 2 <= m) pdq_line(&t->pen, v[i], v[i + 1]); break;
        case 25: for (; i + 8 <= m; i += 2) pdq_line(&t->pen, v[i], v[i + 1]); if (i + 6 <= m) pdq_curve(&t->pen, v + i); break;
        case 26: { double d = 0; if (m & 1) d = v[i++]; for (; i + 4 <= m; i += 4) { const double q[6] = {d, v[i], v[i + 1], v[i + 2], 0, v[i + 3]}; pdq_curve(&t->pen, q); d = 0; } break; }
        case 27: { double d = 0; if (m & 1) d = v[i++]; for (; i + 4 <= m; i += 4) { const double q[6] = {v[i], d, v[i + 1], v[i + 2], v[i + 3], 0}; pdq_curve(&t->pen, q); d = 0; } break; }
        case 30: case 31: { int level = c == 31; for (; i + 4 <= m; i += 4, level = !level) { const double last = m - i == 5 ? v[i + 4] : 0; if (level) { const double q[6] = {v[i], 0, v[i + 1], v[i + 2], last, v[i + 3]}; pdq_curve(&t->pen, q); } else { const double q[6] = {0, v[i], v[i + 1], v[i + 2], v[i + 3], last}; pdq_curve(&t->pen, q); } } break; }
        case 10: case 29: {
            const PdIndex *x = c == 10 ? t->sub : &t->f->gsub; uint32_t l = 0; if (!m || t->deep > 10) return 1;
            const double no = v[--t->n] + (x->n < 1240 ? 107 : x->n < 33900 ? 1131 : 32768); const uint8_t *q = no >= 0 && no < x->n ? pdg_item(x, (uint32_t)no, &l) : NULL; if (!q) return 1;
            t->deep++; const int done = pdg_t2(t, q, l); t->deep--; if (done) return 1;
            continue;
        }
        case 11: return 0;
        case 14: pdg_drop(t, m >= 4 ? 4 : 0); pdq_close(&t->pen); if (t->n >= 4 && t->deep < 10) { char nm[2][40]; for (int w = 0; w < 2; w++) snprintf(nm[w], 40, "%s", pdn_name[pdn_standard((uint32_t)fabs(v[2 + w]) & 255)].name); pdg_glyph2(t->f, pdg_by_name(t->f, nm[0]), 0, 0, 10, t->pen.o); pdg_glyph2(t->f, pdg_by_name(t->f, nm[1]), v[0], v[1], 10, t->pen.o); } return 1;      /* a letter and its accent */
        case 12: {
            if (k >= n) return 1;
            const uint8_t e = p[k++];
            if (e == 34 && m >= 7) { const double a[6] = {v[0], 0, v[1], v[2], v[3], 0}, b[6] = {v[4], 0, v[5], -v[2], v[6], 0}; pdq_curve(&t->pen, a); pdq_curve(&t->pen, b); }
            else if (e == 35 && m >= 12) { pdq_curve(&t->pen, v); pdq_curve(&t->pen, v + 6); }
            else if (e == 36 && m >= 9) { const double a[6] = {v[0], v[1], v[2], v[3], v[4], 0}, b[6] = {v[5], 0, v[6], v[7], v[8], -(v[1] + v[3] + v[7])}; pdq_curve(&t->pen, a); pdq_curve(&t->pen, b); }
            else if (e == 37 && m >= 11) { const double dx = v[0] + v[2] + v[4] + v[6] + v[8], dy = v[1] + v[3] + v[5] + v[7] + v[9]; const int flat = fabs(dx) > fabs(dy); const double b[6] = {v[6], v[7], v[8], v[9], flat ? v[10] : -dx, flat ? -dy : v[10]}; pdq_curve(&t->pen, v); pdq_curve(&t->pen, b); }
            break;
        }
        default: break;
        }
        t->n = 0;
    }
    return 0;
}

/* ---------------------------------------------------------------- Type 1 */
static void pdg_unlock(const uint8_t *p, uint64_t n, uint16_t r, uint32_t skip, uint8_t *o) { for (uint64_t k = 0; k < n; k++) { const uint8_t c = p[k]; if (k >= skip) o[k - skip] = (uint8_t)(c ^ (r >> 8)); r = (uint16_t)((c + r) * 52845u + 22719u); } }
static uint64_t pdg_after(const uint8_t *p, uint64_t n, uint64_t at, const char *w) { const uint64_t k = pd_seek(p, n, at, w); return k == UINT64_MAX ? k : k + strlen(w); }
static int pdg_type1(PdFont *f) {
    WJBuf t = {NULL, 0, 0}; const uint8_t *p = f->file.p; uint64_t n = f->file.n, k = 0;
    if (n > 6 && p[0] == 0x80) { while (k + 6 <= n && p[k] == 0x80 && p[k + 1] != 3) { const uint64_t l = (uint64_t)p[k + 2] | (uint64_t)p[k + 3] << 8 | (uint64_t)p[k + 4] << 16 | (uint64_t)p[k + 5] << 24; k += 6; if (l > n - k) break; wjb_put(&t, p + k, l); k += l; } free(f->file.p); f->file = t; memset(&t, 0, sizeof t); p = f->file.p; n = f->file.n; }      /* as Windows keeps it */
    uint64_t e = pdg_after(p, n, 0, "eexec"); if (e == UINT64_MAX || n - e < 8) return -1;
    while (e < n && pdl_white(p[e])) e++;
    int hex = n - e > 4; for (uint64_t i = e; i < e + 4 && i < n; i++) hex &= hx_digit(p[i]) >= 0;
    uint8_t *raw = (uint8_t *)edit_xmalloc((size_t)(n - e) + 1); uint64_t nr = 0;
    if (hex) { int half = -1; for (uint64_t i = e; i < n; i++) { const int d = hx_digit(p[i]); if (d < 0) continue; if (half < 0) half = d; else { raw[nr++] = (uint8_t)(half << 4 | d); half = -1; } } } else { memcpy(raw, p + e, (size_t)(n - e)); nr = n - e; }
    if (nr < 5) { free(raw); return -1; }
    uint8_t *q = (uint8_t *)pdm(&f->mem, (size_t)nr + 1); pdg_unlock(raw, nr, 55665, 4, q); nr -= 4; free(raw);
    const uint64_t m = pdg_after(p, e, 0, "/FontMatrix"); PdArena mem = {NULL}; PdLex l = {p, e, m == UINT64_MAX ? e : m, &mem, 0, 0}; PdV x; f->unit[0] = f->unit[3] = 0.001;
    if (pdl_value(&l, &x) && x.kind == PD_ARR && x.n >= 6 && pd_num(&x.a[0], 0) != 0) for (int i = 0; i < 6; i++) f->unit[i] = pd_num(&x.a[i], 0);
    const uint64_t en = pdg_after(p, e, 0, "/Encoding");              /* dup 65 /A put */
    if (en != UINT64_MAX) { l.at = en; if (pdl_value(&l, &x) && !pd_is(&x, "StandardEncoding")) while (pdl_value(&l, &x) && !pd_is(&x, "def") && !pd_is(&x, "readonly")) if (pd_is(&x, "dup")) { PdV c, g; if (!pdl_value(&l, &c) || !pdl_value(&l, &g)) break; if (c.kind == PD_INT && c.i >= 0 && c.i < 256 && g.kind == PD_NAME) f->name[c.i] = (const char *)pdm_copy(&f->mem, g.s, g.n); } }
    uint32_t skip = 4; const uint64_t iv = pdg_after(q, nr, 0, "/lenIV"); l.p = q; l.n = nr; if (iv != UINT64_MAX) { l.at = iv; if (pdl_value(&l, &x) && x.kind == PD_INT && x.i >= 0 && x.i < 64) skip = (uint32_t)x.i; }
    const uint64_t cs = pdg_after(q, nr, 0, "/CharStrings"), su = pdg_after(q, nr, 0, "/Subrs"); if (cs == UINT64_MAX) { pdm_free(&mem); return -1; }
    for (int part = 0; part < 2; part++) {                            /* first the routines, then the glyphs: a name or number, how long, RD, one blank, the bytes */
        uint32_t cap = 0; if ((l.at = part ? cs : su) == UINT64_MAX || !pdl_value(&l, &x) || x.kind != PD_INT || x.i < 0 || x.i > 100000) continue;
        cap = (uint32_t)x.i + 1; PdChars *o = (PdChars *)pdm(&f->mem, cap * sizeof *o); uint32_t have = 0;
        while (l.at < nr && pdl_value(&l, &x)) {
            PdV no, len, rd; const char *name = NULL; uint32_t i = have;
            if (part ? pd_is(&x, "end") && have : pd_is(&x, "ND") || pd_is(&x, "|-") || pd_is(&x, "def")) break;
            if (part) { if (x.kind != PD_NAME) continue; name = (const char *)pdm_copy(&f->mem, x.s, x.n); if (i >= cap) break; }
            else { if (!pd_is(&x, "dup")) continue; if (!pdl_value(&l, &no) || no.kind != PD_INT || no.i < 0 || no.i >= cap) break; i = (uint32_t)no.i; }
            if (!pdl_value(&l, &len) || len.kind != PD_INT || !pdl_value(&l, &rd) || rd.kind != PD_WORD || len.i < 0 || l.at >= nr || (uint64_t)len.i > nr - l.at - 1) break;
            uint8_t *b = (uint8_t *)pdm(&f->mem, (size_t)len.i + 1); pdg_unlock(q + l.at + 1, (uint64_t)len.i, 4330, skip, b); l.at += 1 + (uint64_t)len.i; o[i].name = name; o[i].p = b; o[i].n = (uint32_t)len.i > skip ? (uint32_t)len.i - skip : 0;
            have = i + 1 > have ? i + 1 : have;
        }
        if (part) { f->t1 = o; f->nt1 = have; } else { f->t1sub = o; f->nt1sub = have; }
    }
    pdm_free(&mem); f->glyphs = f->nt1; return f->nt1 ? 0 : -1;
}
static uint32_t pdg_named1(const PdFont *f, const char *name) { for (uint32_t k = 0; name && k < f->nt1; k++) if (f->t1[k].name && !strcmp(f->t1[k].name, name)) return k + 1; return 0; }      /* glyph k + 1; 0: none */
typedef struct { const PdFont *f; PdPen pen; double v[48], ps[32], flex[14], sx; uint32_t n, nps, nflex, work; int flexing, deep; } PdT1;
static int pdg_t1(PdT1 *t, const uint8_t *p, uint32_t n) {
    double *v = t->v;
    for (uint32_t k = 0; k < n;) {
        const uint8_t c = p[k++]; if (++t->work > 200000 || t->pen.o->n > 4u << 20) return 1;
        if (c >= 32) { double x; if (c <= 246) x = c - 139; else if (c < 255) { if (k >= n) return 1; x = c <= 250 ? (c - 247) * 256 + p[k] + 108 : -(c - 251) * 256 - p[k] - 108; k++; } else { if (k + 4 > n) return 1; x = (int32_t)pdg_32(p + k); k += 4; } if (t->n < 48) v[t->n++] = x; continue; }
        const uint32_t m = t->n; double mx = 0, my = 0; int move = 0;
        switch (c) {
        case 13: if (m >= 2) { t->sx = v[0]; t->pen.x += v[0]; } break;
        case 5: if (m >= 2) pdq_line(&t->pen, v[0], v[1]); break;
        case 6: if (m) pdq_line(&t->pen, v[0], 0); break;
        case 7: if (m) pdq_line(&t->pen, 0, v[0]); break;
        case 8: if (m >= 6) pdq_curve(&t->pen, v); break;
        case 30: if (m >= 4) { const double q[6] = {0, v[0], v[1], v[2], v[3], 0}; pdq_curve(&t->pen, q); } break;
        case 31: if (m >= 4) { const double q[6] = {v[0], 0, v[1], v[2], 0, v[3]}; pdq_curve(&t->pen, q); } break;
        case 9: pdq_close(&t->pen); break;
        case 21: if (m >= 2) { mx = v[0]; my = v[1]; move = 1; } break;
        case 22: if (m) { mx = v[0]; move = 1; } break;
        case 4: if (m) { my = v[0]; move = 1; } break;
        case 10: { const double no = m ? v[--t->n] : -1; if (no < 0 || no >= t->f->nt1sub || t->deep > 10) return 1; const PdChars *s = &t->f->t1sub[(uint32_t)no]; t->deep++; const int done = s->p ? pdg_t1(t, s->p, s->n) : 0; t->deep--; if (done) return 1; continue; }
        case 11: return 0;
        case 14: pdq_close(&t->pen); return 1;
        case 12: {
            if (k >= n) return 1;
            const uint8_t e = p[k++];
            if (e == 12 && m >= 2) { v[m - 2] = v[m - 1] != 0 ? v[m - 2] / v[m - 1] : 0; t->n--; continue; }
            if (e == 16 && m >= 2) {                                  /* routines of PostScript: 0 .. 2 draw a flat curve, 3 changes hints */
                const int what = (int)v[m - 1]; uint32_t args = v[m - 2] > 0 ? (uint32_t)v[m - 2] : 0; t->n = m - 2; if (args > t->n) args = t->n;
                t->nps = 0; for (uint32_t i = 0; i < args && i < 32; i++) t->ps[t->nps++] = v[t->n - 1 - i];
                t->n -= args;
                if (what == 1) { t->flexing = 1; t->nflex = 0; }
                else if (what == 0 && t->flexing) {
                    t->flexing = 0; if (t->nflex == 14) { double *q = t->flex; pdq_begin(&t->pen); pdq_to(&t->pen, 'C', q + 2, 6); pdq_to(&t->pen, 'C', q + 8, 6); }
                    t->ps[0] = t->pen.y; t->ps[1] = t->pen.x; t->nps = 2;      /* they are popped as x, y */
                    { const double x = t->ps[1]; t->ps[1] = t->ps[0]; t->ps[0] = x; }
                } else if (what == 3) { t->ps[0] = 3; t->nps = 1; }
                continue;
            }
            if (e == 17) { double x = 0; if (t->nps) { x = t->ps[0]; memmove(t->ps, t->ps + 1, --t->nps * sizeof *t->ps); } if (t->n < 48) v[t->n++] = x; continue; }
            if (e == 7 && m >= 4) { t->sx = v[0]; t->pen.x += v[0]; t->pen.y += v[1]; }
            if (e == 6 && m >= 5 && t->deep < 10) {                   /* a letter and its accent */
                const uint32_t a = pdg_named1(t->f, pdn_name[pdn_standard((uint32_t)fabs(v[3]) & 255)].name), b = pdg_named1(t->f, pdn_name[pdn_standard((uint32_t)fabs(v[4]) & 255)].name); const double ax = t->sx + v[1] - v[0], ay = v[2]; WJBuf *o = t->pen.o;
                for (int w = 0; w < 2; w++) { const uint32_t g = w ? b : a; if (!g) continue; PdT1 u; memset(&u, 0, sizeof u); u.f = t->f; u.deep = 10; u.pen.o = o; if (!w) { u.pen.x = ax; u.pen.y = ay; u.v[0] = 0; } (void)pdg_t1(&u, t->f->t1[g - 1].p, t->f->t1[g - 1].n); pdq_close(&u.pen); }
                return 1;
            }
            break;
        }
        default: break;
        }
        if (move) { if (t->flexing) { t->pen.x += mx; t->pen.y += my; if (t->nflex < 14) { t->flex[t->nflex++] = t->pen.x; t->flex[t->nflex++] = t->pen.y; } } else pdq_move(&t->pen, t->pen.x + mx, t->pen.y + my); }
        t->n = 0;
    }
    return 0;
}
static void pdg_outline(const PdFont *f, uint32_t g, WJBuf *o) {      /* in units of the font */
    if (f->prog == 't') { const double one[6] = {1, 0, 0, 1, 0, 0}; pdg_glyf(f, g, one, 0, o); }
    else if (f->prog == 'c') pdg_glyph2(f, g, 0, 0, 0, o);
    else if (f->prog == '1' && g && g <= f->nt1) { PdT1 t; memset(&t, 0, sizeof t); t.f = f; t.pen.o = o; (void)pdg_t1(&t, f->t1[g - 1].p, f->t1[g - 1].n); pdq_close(&t.pen); }
}

/* ================================================================ a font of the file */

static void pdf_font_free(PdFont *f) { free(f->cw); free(f->map.r); free(f->map.text.p); free(f->uc.r); free(f->uc.text.p); free(f->file.p); free(f->togid.p); pdm_free(&f->mem); free(f); }
static void pdf_program(VcolPdf *v, PdFont *f, const PdV *desc) {     /* its outlines, if they are in the file */
    static const char *const key[3] = {"FontFile", "FontFile2", "FontFile3"}; uint64_t n = 0; const uint8_t *c; const PdV *left;
    for (int k = 0; k < 3; k++) { const PdV *s = pd_get(v, desc, key[k]); if (s->kind == PD_STREAM && !pd_data(v, s, &f->file, &left) && !left) break; free(f->file.p); memset(&f->file, 0, sizeof f->file); }
    if (f->file.n < 8) return;
    const uint8_t *p = f->file.p;                                     /* by what it is, not by what it is called */
    if ((c = pdg_table(&f->file, "CFF ", &n)) != NULL && !memcmp(p, "OTTO", 4)) { WJBuf t = {NULL, 0, 0}; wjb_put(&t, c, n); free(f->file.p); f->file = t; f->prog = pdg_cff(f) ? 0 : 'c'; }
    else if (!memcmp(p, "\0\1\0\0", 4) || !memcmp(p, "true", 4) || !memcmp(p, "ttcf", 4)) f->prog = pdg_truetype(f) ? 0 : 't';
    else if (!memcmp(p, "%!", 2) || p[0] == 0x80) f->prog = pdg_type1(f) ? 0 : '1'; else if (p[0] == 1) f->prog = pdg_cff(f) ? 0 : 'c';
}
static int pdf_named(const PdV *x, const char *w) { const size_t l = strlen(w); if (x->kind == PD_NAME) for (uint32_t k = 0; k + l <= x->n; k++) if (!strncasecmp((const char *)x->s + k, w, l)) return 1; return 0; }
static void pdf_simple(VcolPdf *v, PdFont *f, const PdV *d, const PdV *desc) {
    const PdV *enc = pd_get(v, d, "Encoding"), *base = enc->kind == PD_NAME ? enc : pd_get(v, enc, "BaseEncoding"), *diff = pd_get(v, enc, "Differences"), *w = pd_get(v, d, "Widths"), *nm = pd_get(v, d, "BaseFont"); const int64_t flags = pd_int(pd_get(v, desc, "Flags"), 0), from = pd_int(pd_get(v, d, "FirstChar"), 0); const int symbolic = (flags & 4) != 0;
    const int greek = !f->prog && pdf_named(nm, "Symbol") && !pdf_named(nm, "Segoe"), ding = !f->prog && pdf_named(nm, "Dingbats"), win = pd_is(base, "WinAnsiEncoding"), mac = pd_is(base, "MacRomanEncoding"); const char *own[256] = {NULL}; int64_t at = 0; memcpy(own, f->name, sizeof own);
    if (f->prog == 'c' && !f->cid && !win && !mac) {                  /* the encoding that a CFF font has itself */
        uint32_t n = 0; PdIndex a, b; const uint8_t *p = f->file.p, *end = p + f->file.n, *next; double e = 0; const uint8_t *top = NULL; if (!pdg_index(p + p[2], end, &a, &next) && !pdg_index(next, end, &b, &next)) top = pdg_item(&b, 0, &n);
        if (top && pdg_entry(top, n, 16, &e, 1) == 1 && e > 1 && e + 2 < (double)f->file.n) { const uint8_t *q = p + (uint64_t)e, how = q[0] & 127; const uint32_t many = q[1]; uint32_t g = 1; q += 2; char t[128]; for (uint32_t k = 0; k < many; k++) { if (end - q < (how ? 2 : 1)) break; uint32_t c = q[0], more = how ? q[1] : 0; q += how ? 2 : 1; for (;; more--) { if (c < 256 && g < f->glyphs && pdg_set_name(f, g, t, sizeof t)) own[c] = (const char *)pdm_copy(&f->mem, t, strlen(t)); c++; g++; if (!more) break; } } }
    }
    for (uint32_t c = 0; c < 256; c++) {
        const uint32_t u = win ? pdn_win(c) : mac ? pdn_mac(c) : greek ? pdn_symbol(c) : ding ? pdn_dingbat(c) : 0; const uint32_t s = pdn_standard(c); f->name[c] = u ? pdn_named(u) : own[c] ? own[c] : s && !win && !mac && !greek && !ding ? pdn_name[s].name : NULL; f->uni[c] = u ? u : pdn_unicode(f->name[c]);
        if (win && c == 173) f->name[c] = "hyphen";
    }
    for (uint32_t k = 0; diff->kind == PD_ARR && k < diff->n; k++) { const PdV *x = pd_at(v, diff, k); if (x->kind == PD_INT) at = x->i; else if (x->kind == PD_NAME) { if (at >= 0 && at < 256) { f->name[at] = (const char *)pdm_copy(&f->mem, x->s, x->n); f->uni[at] = pdn_unicode(f->name[at]); } at++; } }
    const double none = pd_num(pd_get(v, desc, "MissingWidth"), 0);
    for (uint32_t c = 0; c < 256; c++) { const int64_t k = (int64_t)c - from; const int has = w->kind == PD_ARR && k >= 0 && k < w->n; f->w[c] = has ? pd_num(pd_at(v, w, (uint32_t)k), none) : w->kind == PD_ARR ? none : pdw_usual(f, f->uni[c]); }
    for (uint32_t c = 0; c < 256; c++) {
        uint32_t g = 0; const uint32_t u = f->uni[c];
        if (f->prog == 't') {
            if ((!symbolic || diff->kind == PD_ARR) && enc->kind != PD_NULL && u) { g = pdg_cmap(f, 3, 1, u); if (!g) g = pdg_cmap(f, -1, 0, u); if (!g) for (uint32_t m = 32; m < 256 && !g; m++) if (pdn_mac(m) == u) g = pdg_cmap(f, 1, 0, m); if (!g) g = pdg_post(f, f->name[c]); }
            if (!g) { g = pdg_cmap(f, 3, 0, c); } if (!g) { g = pdg_cmap(f, 3, 0, 0xF000 + c); } if (!g) { g = pdg_cmap(f, 1, 0, c); }
            if (!g && u) { g = pdg_cmap(f, 3, 1, u); } if (!g) { g = pdg_cmap(f, 3, 1, c); }
        } else if (f->prog == 'c') g = f->cid ? c : pdg_by_name(f, f->name[c]); else if (f->prog == '1') g = pdg_named1(f, f->name[c]);
        f->gid[c] = (uint16_t)(g < 65536 ? g : 0);
    }
}
static void pdf_wide(VcolPdf *v, PdFont *f, const PdV *d, const PdV *down) {      /* composite: codes of one to four bytes */
    const PdV *enc = pd_get(v, d, "Encoding"), *w = pd_get(v, down, "W"), *to = pd_get(v, down, "CIDToGIDMap"); WJBuf t = {NULL, 0, 0}; f->dw = pd_num(pd_get(v, down, "DW"), 1000);
    if (enc->kind == PD_STREAM) { if (!pd_data(v, enc, &t, NULL)) pdc_read(&t, &f->map); f->down = pd_int(pd_get(v, enc, "WMode"), 0) == 1; free(t.p); }
    else if (enc->kind == PD_NAME) { f->down = enc->n > 2 && enc->s[enc->n - 1] == 'V' && enc->s[enc->n - 2] == '-'; f->same = pdf_named(enc, "Identity"); f->wide = pdf_named(enc, "UCS2") || pdf_named(enc, "UTF16"); }
    if (to->kind == PD_STREAM && !pd_data(v, to, &f->togid, NULL)) f->hastogid = 1;
    for (uint32_t k = 0; w->kind == PD_ARR && k + 1 < w->n;) {
        const int64_t a = pd_int(pd_at(v, w, k), -1); const PdV *b = pd_at(v, w, k + 1); if (a < 0 || a > 65535) break;
        const int64_t z = b->kind == PD_ARR ? a + (int64_t)b->n - 1 : pd_int(b, -1); if (z > 65535 || (b->kind != PD_ARR && k + 2 >= w->n)) break;
        if (z >= a && (uint64_t)z >= f->ncw) { const uint32_t was = f->ncw; f->ncw = (uint32_t)z + 1; f->cw = (float *)edit_xrealloc(f->cw, f->ncw * sizeof *f->cw); for (uint32_t i = was; i < f->ncw; i++) f->cw[i] = (float)f->dw; }
        for (int64_t i = a; i <= z; i++) f->cw[i] = (float)pd_num(b->kind == PD_ARR ? pd_at(v, b, (uint32_t)(i - a)) : pd_at(v, w, k + 2), f->dw);
        k += b->kind == PD_ARR ? 2 : 3;
    }
}
static PdFont *pdf_font(VcolPdf *v, const PdV *d) {                   /* read once, then kept */
    for (PdFont *f = v->font; f; f = f->next) if (f->is == d) return f;
    if (!pd_dict(d)) return NULL;
    PdFont *f = (PdFont *)edit_xcalloc(sizeof *f); const PdV *kind = pd_get(v, d, "Subtype"), *down = pd_is(kind, "Type0") ? pd_at(v, pd_get(v, d, "DescendantFonts"), 0) : d, *desc = pd_get(v, down, "FontDescriptor"), *nm = pd_get(v, d, "BaseFont"), *uc = pd_get(v, d, "ToUnicode"); const int64_t flags = pd_int(pd_get(v, desc, "Flags"), 0); WJBuf t = {NULL, 0, 0};
    f->next = v->font; v->font = f; f->is = d; f->id = v->nfont++; f->unit[0] = f->unit[3] = 0.001; f->kind = pd_is(kind, "Type0") ? '0' : pd_is(kind, "Type3") ? '3' : '1';
    f->mono = (flags & 1) || pdf_named(nm, "Courier") || pdf_named(nm, "Mono"); f->serif = (flags & 2) || pdf_named(nm, "Times") || pdf_named(nm, "Serif") || pdf_named(nm, "Roman") || pdf_named(nm, "Georgia"); if (pdf_named(nm, "Sans") || pdf_named(nm, "Arial") || pdf_named(nm, "Helvetica")) f->serif = 0;
    f->bold = (flags & 0x40000) || pdf_named(nm, "Bold") || pdf_named(nm, "Black"); f->italic = (flags & 64) || pdf_named(nm, "Italic") || pdf_named(nm, "Oblique");
    if (uc->kind == PD_STREAM && !pd_data(v, uc, &t, NULL)) pdc_read(&t, &f->uc);
    free(t.p); if (f->kind != '3') pdf_program(v, f, desc);
    if (f->kind == '0') { pdf_wide(v, f, d, down); return f; }
    pdf_simple(v, f, d, desc);
    if (f->kind == '3') { double m[6]; if (pd_nums(v, pd_get(v, d, "FontMatrix"), m, 6) == 6) memcpy(f->unit, m, sizeof m); f->procs = pd_get(v, d, "CharProcs"); f->res = pd_get(v, d, "Resources"); }
    return f;
}
/* the next letter of a text: how many bytes it takes; cid: its number in the font */
static uint32_t pdf_next(const PdFont *f, const uint8_t *p, uint64_t n, uint32_t *code, uint32_t *cid) {
    if (f->kind != '0') { *code = *cid = p[0]; return 1; }
    uint32_t w = f->map.nspace ? 0 : n > 1 ? 2 : 1, least = 4, c = 0;
    for (uint32_t k = 0; k < f->map.nspace && !w; k++) { const uint32_t m = f->map.space[k].w; int in = m <= n; if (m < least) least = m; for (uint32_t i = 0; i < m && in; i++) in = p[i] >= f->map.space[k].lo[i] && p[i] <= f->map.space[k].hi[i]; if (in) w = m; }
    if (!w) w = least < n ? least : (uint32_t)n;
    for (uint32_t k = 0; k < w; k++) c = c << 8 | p[k];
    const PdRange *r = f->map.n ? pdc_find(&f->map, (uint8_t)w, c) : NULL; *code = c; *cid = r ? r->to + (c - r->lo) : f->map.n ? 0 : c; return w;
}
static double pdf_width(const PdFont *f, uint32_t cid) { return f->kind != '0' ? f->w[cid & 255] : cid < f->ncw ? (double)f->cw[cid] : f->dw; }
static uint32_t pdf_glyph(const PdFont *f, uint32_t code, uint32_t cid) {
    if (f->kind != '0') return f->gid[code & 255];
    if (f->prog == 't') { if (f->hastogid) return 2ull * cid + 2 <= f->togid.n ? pdg_16(f->togid.p + 2ull * cid) : 0; if (f->wide) { const uint32_t g = pdg_cmap(f, -1, 0, code); if (g) return g; } return cid; }
    if (f->prog == 'c' && f->cid) { if (cid < f->glyphs && f->set[cid] == cid) return cid; for (uint32_t g = 0; g < f->glyphs; g++) if (f->set[g] == cid) return g; return 0; }
    return cid;
}
static void pdf_said(const PdFont *f, uint32_t code, uint32_t w, WJBuf *o) {      /* the character, as UTF-8 */
    const PdRange *r = f->uc.n ? pdc_find(&f->uc, (uint8_t)w, code) : NULL; if (!r && f->uc.n) r = pdc_find(&f->uc, 0, code);
    if (r) { if (r->n) wjb_put(o, f->uc.text.p + r->at, r->n); else if (r->to + (code - r->lo) >= 32) mdv_put(o, r->to + (code - r->lo)); return; }
    if (f->kind != '0') { if (f->uni[code & 255]) mdv_put(o, f->uni[code & 255]); } else if (f->wide && code >= 32 && !(code >= 0xD800 && code < 0xE000)) mdv_put(o, code);
}
