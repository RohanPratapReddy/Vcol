/* viewer.c: see viewer.h. Part of vcol.c, through ../md.c. Written after the public description of CommonMark; no code of other programs */
#include "viewer.h"

/* ================================================================ nodes and characters */

static uint32_t mdv_new(MdvDoc *d, int kind) {
    if (d->n == d->cap) { d->cap = d->cap ? 2 * d->cap : 256; d->node = (MdvNode *)edit_xrealloc(d->node, d->cap * sizeof *d->node); }
    if (d->n >= MDV_NODES) d->why = "too many pieces in one text";    /* the caller stops before the next line or block */
    memset(&d->node[d->n], 0, sizeof *d->node); d->node[d->n].kind = (uint8_t)kind;
    return d->n++;
}
static void mdv_add(MdvDoc *d, uint32_t to, uint32_t x) {
    MdvNode *t = &d->node[to];
    d->node[x].prev = t->last; d->node[x].next = 0;
    if (t->last) d->node[t->last].next = x; else t->first = x;
    t->last = x;
}
static uint32_t mdv_keep(MdvDoc *d, const void *p, uint64_t n) { const uint32_t at = (uint32_t)d->text.n; wjb_put(&d->text, p, n); return at; }      /* p does not lie in d->text */
static int mdv_ws(uint8_t c) { return c == ' ' || c == '\t' || c == '\n'; }
static int mdv_punct(uint8_t c) { return (c >= 33 && c <= 47) || (c >= 58 && c <= 64) || (c >= 91 && c <= 96) || (c >= 123 && c <= 126); }
static int mdv_alnum(uint8_t c) { return mdm_alpha(c) || mdm_digit(c); }
static int mdv_wspace(uint32_t c) { return c == 0 || c == ' ' || (c >= 9 && c <= 13) || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) || c == 0x202F || c == 0x205F || c == 0x3000; }
static int mdv_wpunct(uint32_t c) {                                   /* punctuation and symbols: the ranges that matter beside a * or _ */
    return c < 128 ? mdv_punct((uint8_t)c) : (c >= 0xA1 && c <= 0xBF && c != 0xAA && c != 0xAD && c != 0xB2 && c != 0xB3 && c != 0xB5 && c != 0xB9 && c != 0xBA && c != 0xBC && c != 0xBD && c != 0xBE) || c == 0xD7 || c == 0xF7 || (c >= 0x2010 && c <= 0x2027) || (c >= 0x2030 && c <= 0x205E) ||
           (c >= 0x20A0 && c <= 0x20C0) || (c >= 0x2190 && c <= 0x23FF) || (c >= 0x2500 && c <= 0x2775) || (c >= 0x2794 && c <= 0x2BFF) || (c >= 0x2E00 && c <= 0x2E5D) || (c >= 0x3001 && c <= 0x3003) || (c >= 0x3008 && c <= 0x3020) || c == 0x30FB || (c >= 0xFF01 && c <= 0xFF0F) ||
           (c >= 0xFF1A && c <= 0xFF20) || (c >= 0xFF3B && c <= 0xFF40) || (c >= 0xFF5B && c <= 0xFF65) || (c >= 0x1F300 && c <= 0x1FAFF);
}

/* names of characters: those of HTML 4. The list of HTML 5 has 2,125; what is not in here stays as it was written */
static const char mdv_latin[] = "nbsp iexcl cent pound curren yen brvbar sect uml copy ordf laquo not shy reg macr deg plusmn sup2 sup3 acute micro para middot cedil sup1 ordm raquo frac14 frac12 frac34 iquest Agrave Aacute Acirc Atilde Auml Aring AElig Ccedil Egrave Eacute Ecirc Euml Igrave Iacute Icirc Iuml "
    "ETH Ntilde Ograve Oacute Ocirc Otilde Ouml times Oslash Ugrave Uacute Ucirc Uuml Yacute THORN szlig agrave aacute acirc atilde auml aring aelig ccedil egrave eacute ecirc euml igrave iacute icirc iuml eth ntilde ograve oacute ocirc otilde ouml divide oslash ugrave uacute ucirc uuml yacute thorn yuml ";
static const struct { const char *name; uint32_t c; } mdv_named[] = {{"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", 39}, {"OElig", 0x152}, {"oelig", 0x153}, {"Scaron", 0x160}, {"scaron", 0x161}, {"Yuml", 0x178}, {"fnof", 0x192}, {"circ", 0x2C6}, {"tilde", 0x2DC},
    {"Alpha", 0x391}, {"Beta", 0x392}, {"Gamma", 0x393}, {"Delta", 0x394}, {"Epsilon", 0x395}, {"Zeta", 0x396}, {"Eta", 0x397}, {"Theta", 0x398}, {"Iota", 0x399}, {"Kappa", 0x39A}, {"Lambda", 0x39B}, {"Mu", 0x39C}, {"Nu", 0x39D}, {"Xi", 0x39E}, {"Omicron", 0x39F}, {"Pi", 0x3A0},
    {"Rho", 0x3A1}, {"Sigma", 0x3A3}, {"Tau", 0x3A4}, {"Upsilon", 0x3A5}, {"Phi", 0x3A6}, {"Chi", 0x3A7}, {"Psi", 0x3A8}, {"Omega", 0x3A9}, {"alpha", 0x3B1}, {"beta", 0x3B2}, {"gamma", 0x3B3}, {"delta", 0x3B4}, {"epsilon", 0x3B5}, {"zeta", 0x3B6}, {"eta", 0x3B7}, {"theta", 0x3B8},
    {"iota", 0x3B9}, {"kappa", 0x3BA}, {"lambda", 0x3BB}, {"mu", 0x3BC}, {"nu", 0x3BD}, {"xi", 0x3BE}, {"omicron", 0x3BF}, {"pi", 0x3C0}, {"rho", 0x3C1}, {"sigmaf", 0x3C2}, {"sigma", 0x3C3}, {"tau", 0x3C4}, {"upsilon", 0x3C5}, {"phi", 0x3C6}, {"chi", 0x3C7}, {"psi", 0x3C8},
    {"omega", 0x3C9}, {"thetasym", 0x3D1}, {"upsih", 0x3D2}, {"piv", 0x3D6}, {"ensp", 0x2002}, {"emsp", 0x2003}, {"thinsp", 0x2009}, {"zwnj", 0x200C}, {"zwj", 0x200D}, {"lrm", 0x200E}, {"rlm", 0x200F}, {"ndash", 0x2013}, {"mdash", 0x2014}, {"lsquo", 0x2018}, {"rsquo", 0x2019},
    {"sbquo", 0x201A}, {"ldquo", 0x201C}, {"rdquo", 0x201D}, {"bdquo", 0x201E}, {"dagger", 0x2020}, {"Dagger", 0x2021}, {"bull", 0x2022}, {"hellip", 0x2026}, {"permil", 0x2030}, {"prime", 0x2032}, {"Prime", 0x2033}, {"lsaquo", 0x2039}, {"rsaquo", 0x203A}, {"oline", 0x203E},
    {"frasl", 0x2044}, {"euro", 0x20AC}, {"image", 0x2111}, {"weierp", 0x2118}, {"real", 0x211C}, {"trade", 0x2122}, {"alefsym", 0x2135}, {"larr", 0x2190}, {"uarr", 0x2191}, {"rarr", 0x2192}, {"darr", 0x2193}, {"harr", 0x2194}, {"crarr", 0x21B5}, {"lArr", 0x21D0}, {"uArr", 0x21D1},
    {"rArr", 0x21D2}, {"dArr", 0x21D3}, {"hArr", 0x21D4}, {"forall", 0x2200}, {"part", 0x2202}, {"exist", 0x2203}, {"empty", 0x2205}, {"nabla", 0x2207}, {"isin", 0x2208}, {"notin", 0x2209}, {"ni", 0x220B}, {"prod", 0x220F}, {"sum", 0x2211}, {"minus", 0x2212}, {"lowast", 0x2217},
    {"radic", 0x221A}, {"prop", 0x221D}, {"infin", 0x221E}, {"ang", 0x2220}, {"and", 0x2227}, {"or", 0x2228}, {"cap", 0x2229}, {"cup", 0x222A}, {"int", 0x222B}, {"there4", 0x2234}, {"sim", 0x223C}, {"cong", 0x2245}, {"asymp", 0x2248}, {"ne", 0x2260}, {"equiv", 0x2261}, {"le", 0x2264},
    {"ge", 0x2265}, {"sub", 0x2282}, {"sup", 0x2283}, {"nsub", 0x2284}, {"sube", 0x2286}, {"supe", 0x2287}, {"oplus", 0x2295}, {"otimes", 0x2297}, {"perp", 0x22A5}, {"sdot", 0x22C5}, {"lceil", 0x2308}, {"rceil", 0x2309}, {"lfloor", 0x230A}, {"rfloor", 0x230B}, {"lang", 0x27E8},
    {"rang", 0x27E9}, {"loz", 0x25CA}, {"spades", 0x2660}, {"clubs", 0x2663}, {"hearts", 0x2665}, {"diams", 0x2666}};
/* s[0] is &. -> bytes, 0: it is just that sign */
static uint32_t mdv_entity(const uint8_t *s, uint64_t n, uint32_t *c) {
    uint32_t k = 1, v = 0, d = 0;
    if (n > 2 && s[1] == '#') {
        const int hex = s[2] == 'x' || s[2] == 'X'; const uint32_t most = hex ? 6 : 7;
        for (k = hex ? 3 : 2; k < n && d <= most; k++, d++) { const uint8_t q = s[k]; if (mdm_digit(q)) v = v * (hex ? 16 : 10) + q - '0'; else if (hex && (q | 32) >= 'a' && (q | 32) <= 'f') v = v * 16 + (uint32_t)(q | 32) - 'a' + 10; else break; }
        if (!d || d > most || k >= n || s[k] != ';') return 0;
        *c = !v || v > 0x10FFFF || (v >= 0xD800 && v < 0xE000) ? 0xFFFD : v; return k + 1;
    }
    while (k < n && k < 12 && mdv_alnum(s[k])) k++;
    if (k == 1 || k >= n || s[k] != ';') return 0;
    for (size_t i = 0; i < sizeof mdv_named / sizeof *mdv_named; i++) if (mdm_is(s + 1, k - 1, mdv_named[i].name)) { *c = mdv_named[i].c; return k + 1; }
    v = 160;
    for (const char *p = mdv_latin; *p; v++) { const char *e = strchr(p, ' '); if ((size_t)(e - p) == k - 1 && !memcmp(p, s + 1, k - 1)) { *c = v; return k + 1; } p = e + 1; }
    return 0;
}
/* the text without its backslashes, names of characters replaced, into d->text. s does not lie there */
static void mdv_plain(MdvDoc *d, const uint8_t *s, uint64_t n, uint32_t *at, uint32_t *len) {
    *at = (uint32_t)d->text.n;
    for (uint64_t k = 0; k < n;) {
        uint32_t c = 0, l;
        if (s[k] == '\\' && k + 1 < n && mdv_punct(s[k + 1])) { wjb_put(&d->text, s + k + 1, 1); k += 2; }
        else if (s[k] == '&' && (l = mdv_entity(s + k, n - k, &c))) { mdv_put(&d->text, c); k += l; }
        else { uint64_t z = k + 1; while (z < n && s[z] != '\\' && s[z] != '&') z++; wjb_put(&d->text, s + k, z - k); k = z; }
    }
    *len = (uint32_t)d->text.n - *at;
}
/* a label as it is compared: without blanks at the ends, one blank for many, without large letters */
static void mdv_label(const uint8_t *s, uint64_t n, WJBuf *o) {
    int gap = 0; const uint64_t from = o->n;
    for (uint64_t k = 0; k < n;) {
        uint32_t c; k += mdv_cp(s + k, n - k, &c);
        if (c == ' ' || c == '\t' || c == '\n') { gap = 1; continue; }
        if (gap && o->n > from) wjb_put(o, " ", 1);
        gap = 0;
        if (c == 0xDF || c == 0x1E9E) { vu_s(o, "ss"); continue; }
        if ((c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7) || (c >= 0x391 && c <= 0x3AB) || (c >= 0x410 && c <= 0x42F)) c += 32;
        else if (c >= 0x400 && c <= 0x40F) c += 80; else if (c == 0x3C2) c = 0x3C3; else if (c == 0x386) c = 0x3AC; else if (c >= 0x388 && c <= 0x38A) c += 37; else if (c == 0x38C) c = 0x3CC; else if (c == 0x38E || c == 0x38F) c += 63; else if (c == 0x178) c = 0xFF;
        else if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177) || (c >= 0x460 && c <= 0x481) || (c >= 0x1E00 && c <= 0x1E95) || (c >= 0x1EA0 && c <= 0x1EFF)) c |= 1; else if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) c += c & 1;
        mdv_put(o, c);
    }
}

/* ================================================================ pieces that both steps need */

/* the address of a link. *a, *b: it, as it is written. -> behind it, 0: there is none */
static uint64_t mdv_target(const uint8_t *s, uint64_t n, uint64_t at, uint64_t *a, uint64_t *b) {
    uint32_t deep = 0; uint64_t z = at;
    if (at < n && s[at] == '<') {
        for (z = at + 1; z < n && s[z] != '>'; z++) { if (s[z] == '\n' || s[z] == '<') return 0; if (s[z] == '\\' && z + 1 < n && s[z + 1] != '\n') z++; }
        if (z >= n) return 0;
        *a = at + 1; *b = z; return z + 1;
    }
    for (; z < n && s[z] > 32 && s[z] != 127; z++) {
        if (s[z] == '\\' && z + 1 < n && mdv_punct(s[z + 1])) z++;
        else if (s[z] == '(') { if (++deep > 32) return 0; } else if (s[z] == ')' && !deep--) { deep = 0; break; }
    }
    if (deep || z == at) return 0;
    *a = at; *b = z; return z;
}
static uint64_t mdv_title(const uint8_t *s, uint64_t n, uint64_t at, uint64_t *a, uint64_t *b) {
    if (at >= n || (s[at] != '"' && s[at] != '\'' && s[at] != '(')) return 0;
    const uint8_t end = s[at] == '(' ? ')' : s[at];
    for (uint64_t z = at + 1; z < n; z++) { if (s[z] == '\\' && z + 1 < n) { z++; continue; } if (s[z] == end) { *a = at + 1; *b = z; return z + 1; } if (end == ')' && s[z] == '(') return 0; }
    return 0;
}
/* s[at] is [. -> the place of its ], 0: this is no label */
static uint64_t mdv_label_end(const uint8_t *s, uint64_t n, uint64_t at) {
    int some = 0;
    for (uint64_t z = at + 1; z < n && z < at + 1001; z++) { if (s[z] == ']') return some ? z : 0; if (s[z] == '[') return 0; if (!mdv_ws(s[z])) some = 1; if (s[z] == '\\' && z + 1 < n) z++; }
    return 0;
}
/* s[0] is <. An HTML tag -> its bytes, 0: it is none */
static uint64_t mdv_tag(const uint8_t *s, uint64_t n) {
    uint64_t k = 1; const int end = n > 1 && s[1] == '/';
    k += (uint64_t)end;
    if (k >= n || !mdm_alpha(s[k])) return 0;
    while (k < n && (mdv_alnum(s[k]) || s[k] == '-')) k++;
    for (;;) {
        const uint64_t had = k;
        while (k < n && mdv_ws(s[k])) k++;
        if (k >= n) return 0;
        if (s[k] == '>') return k + 1;
        if (end) return 0;
        if (s[k] == '/') return k + 1 < n && s[k + 1] == '>' ? k + 2 : 0;
        if (k == had || !(mdm_alpha(s[k]) || s[k] == '_' || s[k] == ':')) return 0;
        while (k < n && (mdv_alnum(s[k]) || (s[k] && strchr("_.:-", s[k])))) k++;
        uint64_t q = k;
        while (q < n && mdv_ws(s[q])) q++;
        if (q >= n || s[q] != '=') continue;
        for (q++; q < n && mdv_ws(s[q]);) q++;
        if (q >= n) return 0;
        if (s[q] == '"' || s[q] == '\'') { const uint8_t *e = (const uint8_t *)memchr(s + q + 1, s[q], (size_t)(n - q - 1)); if (!e) return 0; k = (uint64_t)(e - s) + 1; continue; }
        for (k = q; k < n && !mdv_ws(s[k]) && !(s[k] && strchr("\"'=<>`", s[k]));) k++;
        if (k == q) return 0;
    }
}

/* ================================================================ the first step: lines to blocks */

typedef struct {
    MdvDoc *d; const uint8_t *l; uint32_t ln, off, col, some, somecol, indent, line; int part, blank, gap;      /* the line; where in it; the first character that is no blank. gap: the line before was empty */
    uint32_t open[MDV_DEEP + 8], pad[MDV_DEEP + 8], nopen;            /* the blocks that go on, each in the one before it; pad: how far the text of an item is moved in */
    WJBuf cur;                                                        /* the text of the last one */
    uint8_t fence; uint32_t fences, moved; int html;
} MdvP;
#define MDV_K(p, x) ((p)->d->node[x].kind)
#define MDV_TOP(p) ((p)->open[(p)->nopen - 1])
static void mdv_look(MdvP *p) {
    uint32_t k = p->off, c = p->col;
    while (k < p->ln && (p->l[k] == ' ' || p->l[k] == '\t')) { c += p->l[k] == '\t' ? 4 - c % 4 : 1; k++; }
    p->some = k; p->somecol = c; p->indent = c - p->col; p->blank = k >= p->ln;
}
static void mdv_go(MdvP *p, uint32_t n, int cols) {                   /* n bytes, or n places on the screen: then perhaps only a part of a tab */
    while (n && p->off < p->ln) {
        if (p->l[p->off] != '\t') { p->part = 0; p->off++; p->col++; n--; continue; }
        const uint32_t to = 4 - p->col % 4;
        if (!cols) { p->part = 0; p->col += to; p->off++; n--; continue; }
        const uint32_t by = to < n ? to : n;
        p->part = to > n; p->col += by; n -= by; if (!p->part) p->off++;
    }
}
static void mdv_take(MdvP *p) {                                       /* the rest of the line */
    if (p->part) { p->off++; for (uint32_t k = 4 - p->col % 4; k; k--) wjb_put(&p->cur, " ", 1); p->part = 0; }
    if (p->off < p->ln) wjb_put(&p->cur, p->l + p->off, p->ln - p->off);
    wjb_put(&p->cur, "\n", 1);
}
/* [name]: address "title" at the beginning of a paragraph -> its bytes, 0: it is none */
static uint64_t mdv_define(MdvDoc *d, const uint8_t *s, uint64_t n) {
    uint64_t z, a = 0, b = 0, ta = 0, tb = 0, k, e;
    if (!n || *s != '[' || !(z = mdv_label_end(s, n, 0)) || z + 1 >= n || s[z + 1] != ':') return 0;
    for (k = z + 2, e = 0; k < n && mdv_ws(s[k]); k++) if (s[k] == '\n' && ++e > 1) return 0;
    if (!(k = mdv_target(s, n, k, &a, &b))) return 0;
    for (e = k; e < n && (s[e] == ' ' || s[e] == '\t');) e++;
    const uint64_t line = e >= n ? n : s[e] == '\n' ? e + 1 : 0;      /* the end, when there is no title */
    uint64_t t = e; while (t < n && mdv_ws(s[t])) t++;
    uint64_t end = line;
    if (t > k && (t = mdv_title(s, n, t, &ta, &tb))) { while (t < n && (s[t] == ' ' || s[t] == '\t')) t++; if (t >= n || s[t] == '\n') end = t >= n ? n : t + 1; else ta = tb = 0; }
    if (!end) return 0;
    if (d->nref == d->cref) { d->cref = d->cref ? 2 * d->cref : 32; d->ref = (MdvRef *)edit_xrealloc(d->ref, d->cref * sizeof *d->ref); }
    MdvRef r; memset(&r, 0, sizeof r); r.no = d->nref;
    r.name = (uint32_t)d->text.n; mdv_label(s + 1, z - 1, &d->text); r.nname = (uint32_t)d->text.n - r.name;
    mdv_plain(d, s + a, b - a, &r.at, &r.n); mdv_plain(d, s + ta, tb - ta, &r.at2, &r.n2);
    d->ref[d->nref++] = r;
    return end;
}
static void mdv_defines(MdvP *p) {                                    /* they leave the paragraph */
    uint64_t at = 0, l;
    while (at < p->cur.n && (l = mdv_define(p->d, p->cur.p + at, p->cur.n - at))) at += l;
    if (at) { memmove(p->cur.p, p->cur.p + at, (size_t)(p->cur.n - at)); p->cur.n -= at; }
}
static void mdv_trim(WJBuf *b) { while (b->n && mdv_ws(b->p[b->n - 1])) b->n--; }
static void mdv_shut(MdvP *p) {                                       /* the last block ends */
    const uint32_t x = MDV_TOP(p); MdvDoc *d = p->d; const int kind = MDV_K(p, x);
    p->nopen--;
    if (kind == MDV_PARA) { mdv_defines(p); mdv_trim(&p->cur); if (!p->cur.n) { d->node[x].kind = MDV_GONE; return; } }
    else if (kind == MDV_CODE && !d->node[x].a) {                     /* empty lines at its end do not belong to it */
        uint64_t n = p->cur.n;
        while (n) { uint64_t k = n - 1; while (k && p->cur.p[k - 1] != '\n') k--; uint64_t q = k; while (q < n && mdv_ws(p->cur.p[q])) q++; if (q < n) break; n = k; }
        p->cur.n = n;
    } else if (kind == MDV_MATH) mdv_trim(&p->cur);
    else if (kind != MDV_CODE && kind != MDV_HTML) return;
    d->node[x].n = (uint32_t)p->cur.n; d->node[x].at = mdv_keep(d, p->cur.p, p->cur.n); p->cur.n = 0;
    if (kind == MDV_CODE && mdm_is(d->text.p + d->node[x].at2, d->node[x].n2, "math")) d->node[x].kind = MDV_MATH;
}
static int mdv_holds(int outer, int kind) { return outer == MDV_LIST ? kind == MDV_ITEM : (outer == MDV_DOC || outer == MDV_QUOTE || outer == MDV_ITEM || outer == MDV_NOTE) && kind != MDV_ITEM; }
static uint32_t mdv_begin(MdvP *p, int kind) {
    MdvDoc *d = p->d;
    while (p->nopen > 1 && !mdv_holds(MDV_K(p, MDV_TOP(p)), kind)) mdv_shut(p);
    const uint32_t up = MDV_TOP(p), x = mdv_new(d, kind);
    if (p->gap && d->node[up].first) { if (kind == MDV_ITEM) d->node[up].b = 1; else if (d->node[up].kind == MDV_ITEM) d->node[p->open[p->nopen - 2]].b = 1; }      /* an empty line between items, or in one */
    mdv_add(d, up, x); d->node[x].line = d->node[x].end = p->line;
    p->pad[p->nopen] = 0; p->open[p->nopen++] = x; p->cur.n = 0;
    return x;
}

static int mdv_starts(const uint8_t *s, uint64_t n, const char *t) {  /* without looking at large letters; t is small */
    const size_t m = strlen(t);
    if (n < m) return 0;
    for (size_t k = 0; k < m; k++) if ((s[k] >= 'A' && s[k] <= 'Z' ? s[k] + 32 : s[k]) != (uint8_t)t[k]) return 0;
    return 1;
}
static int mdv_has(const uint8_t *s, uint64_t n, const char *t) { for (uint64_t k = 0; k < n; k++) if ((s[k] | 32) == ((uint8_t)*t | 32) && mdv_starts(s + k, n - k, t)) return 1; return 0; }
static int mdv_html_kind(const uint8_t *s, uint64_t n, int para) {    /* the seven kinds of CommonMark, 0: no HTML */
    static const char *const raw[] = {"script", "pre", "style", "textarea"};
    static const char names[] = " address article aside base basefont blockquote body caption center col colgroup dd details dialog dir div dl dt fieldset figcaption figure footer form frame frameset h1 h2 h3 h4 h5 h6 head header hr html iframe legend li link main menu menuitem nav noframes ol optgroup option p param search section summary table tbody td tfoot th thead title tr track ul ";
    if (n < 2 || *s != '<') return 0;
    for (size_t k = 0; k < 4; k++) { const uint64_t l = 1 + strlen(raw[k]); if (mdv_starts(s + 1, n - 1, raw[k]) && (l >= n || s[l] == ' ' || s[l] == '\t' || s[l] == '>')) return 1; }
    if (mdv_starts(s, n, "<!--")) return 2;
    if (s[1] == '?') return 3;
    if (mdv_starts(s, n, "<![cdata[")) return 5;
    if (s[1] == '!' && n > 2 && mdm_alpha(s[2])) return 4;
    const uint64_t from = s[1] == '/' ? 2 : 1; uint64_t z = from; char w[16] = " ";
    while (z < n && z < from + 12 && mdv_alnum(s[z])) { w[z - from + 1] = (char)(s[z] >= 'A' && s[z] <= 'Z' ? s[z] + 32 : s[z]); z++; }
    w[z - from + 1] = ' ';
    if (z > from && strstr(names, w) && (z >= n || s[z] == ' ' || s[z] == '\t' || s[z] == '>' || (s[z] == '/' && z + 1 < n && s[z + 1] == '>'))) return 6;
    if (para || !(z = mdv_tag(s, n))) return 0;
    while (z < n && mdv_ws(s[z])) z++;
    return z >= n ? 7 : 0;
}
static int mdv_html_ends(int kind, const uint8_t *s, uint64_t n) {
    switch (kind) {
    case 1: return mdv_has(s, n, "</script>") || mdv_has(s, n, "</pre>") || mdv_has(s, n, "</style>") || mdv_has(s, n, "</textarea>");
    case 2: return mdv_has(s, n, "-->");
    case 3: return mdv_has(s, n, "?>");
    case 4: return mdv_has(s, n, ">");
    case 5: return mdv_has(s, n, "]]>");
    default: return 0;
    }
}
/* the next cell of a line of a table: at 0 the first one. -> 0: no more */
static int mdv_cell(const uint8_t *s, uint64_t n, uint64_t *at, uint64_t *a, uint64_t *b) {
    uint64_t z = *at;
    if (!z) { while (z < n && mdv_ws(s[z])) z++; if (z < n && s[z] == '|') z++; }
    while (n && mdv_ws(s[n - 1])) n--;
    if (z >= n) return 0;
    for (*a = z; z < n && s[z] != '|'; z++) if (s[z] == '\\' && z + 1 < n) z++;
    if (z > n) z = n;
    *b = z; *at = z + 1;
    while (*a < *b && mdv_ws(s[*a])) (*a)++;
    while (*b > *a && mdv_ws(s[*b - 1])) (*b)--;
    return 1;
}
static uint32_t mdv_columns(const uint8_t *s, uint64_t n, WJBuf *how) {      /* |:--|--:| -> one letter per column, 0: this is no such line */
    uint64_t at = 0, a = 0, b = 0; uint32_t c = 0; int bar = 0;
    for (uint64_t k = 0; k < n; k++) { if (s[k] == '|') bar = 1; else if (s[k] != '-' && s[k] != ':' && !mdv_ws(s[k])) return 0; }
    how->n = 0;
    while (mdv_cell(s, n, &at, &a, &b)) {
        const int l = a < b && s[a] == ':', r = b > a + 1 && s[b - 1] == ':';
        a += (uint64_t)l; b -= (uint64_t)r;
        if (a >= b) return 0;
        for (; a < b; a++) if (s[a] != '-') return 0;
        wjb_put(how, l && r ? "c" : l ? "l" : r ? "r" : "-", 1); c++;
    }
    return bar || (c && how->p[0] != '-') ? c : 0;                    /* a line of --- alone belongs to a heading */
}
static void mdv_row(MdvP *p, uint32_t table, const uint8_t *s, uint64_t n, uint32_t line, int head) {
    MdvDoc *d = p->d; const uint32_t r = mdv_new(d, MDV_ROW), cols = d->node[table].n; uint64_t at = 0, a = 0, b = 0; uint32_t c = 0;
    mdv_add(d, table, r); d->node[r].line = d->node[r].end = line; d->node[r].b = (uint8_t)head;
    for (; c < cols && !d->why && mdv_cell(s, n, &at, &a, &b); c++) {
        const uint32_t x = mdv_new(d, MDV_CELL); const uint8_t how = d->text.p[d->node[table].at + c];
        mdv_add(d, r, x); d->node[x].line = d->node[x].end = line; d->node[x].b = (uint8_t)head; d->node[x].a = how == '-' ? 0 : how; d->node[x].at = (uint32_t)d->text.n;
        for (; a < b; a++) if (s[a] != '\\' || a + 1 >= b || s[a + 1] != '|') wjb_put(&d->text, s + a, 1);      /* \| is a line in a cell */
        d->node[x].n = (uint32_t)d->text.n - d->node[x].at;
    }
}
/* a sign of a list. -> its bytes, 0: none */
static uint32_t mdv_bullet(const uint8_t *s, uint32_t n, int para, uint8_t *sign, uint32_t *first) {
    uint32_t k = 0, v = 0;
    if (n && (*s == '-' || *s == '+' || *s == '*')) { *sign = *s; k = 1; }
    else { while (k < n && k < 9 && mdm_digit(s[k])) v = v * 10 + s[k++] - '0'; if (!k || k >= n || (s[k] != '.' && s[k] != ')')) return 0; *sign = s[k++]; if (para && v != 1) return 0; }
    if (k < n && s[k] != ' ' && s[k] != '\t') return 0;
    if (para) { uint32_t z = k; while (z < n && mdv_ws(s[z])) z++; if (z >= n) return 0; }      /* an empty item does not end a paragraph */
    *first = v; return k;
}
static int mdv_rule(const uint8_t *s, uint32_t n) { uint32_t c = 0; if (!n || (*s != '-' && *s != '_' && *s != '*')) return 0; for (uint32_t k = 0; k < n; k++) if (s[k] == *s) c++; else if (!mdv_ws(s[k])) return 0; return c > 2; }
static uint32_t mdv_run(const uint8_t *s, uint32_t n, uint8_t c) { uint32_t k = 0; while (k < n && s[k] == c) k++; return k; }

/* the blocks that are open, as far as this line belongs to them. -> how many; 0: the line is used up */
static uint32_t mdv_goes_on(MdvP *p) {
    MdvDoc *d = p->d; uint32_t m = 1;
    for (; m < p->nopen; m++) {
        const uint32_t x = p->open[m]; const uint8_t *q; uint32_t n; int ok = 0;
        mdv_look(p); q = p->l + p->some; n = p->ln - p->some;
        switch (d->node[x].kind) {
        case MDV_QUOTE: if ((ok = p->indent < 4 && n && *q == '>')) { mdv_go(p, p->some - p->off + 1, 0); if (p->off < p->ln && (p->l[p->off] == ' ' || p->l[p->off] == '\t')) mdv_go(p, 1, 1); } break;
        case MDV_LIST: ok = 1; break;
        case MDV_ITEM: if (p->indent >= p->pad[m] && !p->blank) { ok = 1; mdv_go(p, p->pad[m], 1); } else if (p->blank && d->node[x].first) { ok = 1; if (p->indent >= p->pad[m]) mdv_go(p, p->pad[m], 1); else mdv_go(p, p->some - p->off, 0); } break;
        case MDV_NOTE: if (p->indent >= 4) { ok = 1; mdv_go(p, 4, 1); } else if (p->blank) { ok = d->node[x].first != 0; mdv_go(p, p->some - p->off, 0); } break;
        case MDV_CODE:
            if (!d->node[x].a) { if (p->indent >= 4) { ok = 1; mdv_go(p, 4, 1); } else if (p->blank) { ok = 1; mdv_go(p, p->some - p->off, 0); } break; }
            if (p->indent < 4 && n && *q == p->fence) { uint32_t k = mdv_run(q, n, p->fence); if (k >= p->fences) { while (k < n && mdv_ws(q[k])) k++; if (k >= n) { d->node[x].end = p->line; mdv_shut(p); return 0; } } }
            for (uint32_t k = p->moved; k && p->off < p->ln && (p->l[p->off] == ' ' || p->l[p->off] == '\t'); k--) mdv_go(p, 1, 1);
            ok = 1; break;
        case MDV_HTML: ok = !p->blank || p->html < 6; break;
        case MDV_MATH: {                                              /* until $$ at the end of a line, or an empty line: so a $$ too many does not swallow the rest of the text */
            uint32_t z = n;
            while (z && mdv_ws(q[z - 1])) z--;
            if (z > 1 && q[z - 1] == '$' && q[z - 2] == '$' && !(z > 2 && q[z - 3] == '\\')) { wjb_put(&p->cur, q, z - 2); d->node[x].end = p->line; mdv_shut(p); return 0; }
            ok = !p->blank; break;
        }
        case MDV_PARA: case MDV_TABLE: ok = !p->blank; break;
        default: break;
        }
        if (!ok) break;
    }
    return m;
}
static void mdv_line(MdvP *p) {
    MdvDoc *d = p->d; int fresh = 0, used = 0;
    p->off = p->col = 0; p->part = 0;
    const uint32_t m = mdv_goes_on(p);
    if (!m) { p->gap = 0; for (uint32_t k = 0; k < p->nopen; k++) d->node[p->open[k]].end = p->line; return; }
    int all = m == p->nopen; const int lazy = MDV_K(p, MDV_TOP(p)) == MDV_PARA; uint32_t c = p->open[m - 1];
    /* what begins here */
    for (;;) {
        const int k = MDV_K(p, c), para = k == MDV_PARA; const uint8_t *q; uint32_t n, l, first = 0; uint8_t sign = 0;
        if (k == MDV_CODE || k == MDV_HTML || k == MDV_MATH) break;
        mdv_look(p); q = p->l + p->some; n = p->ln - p->some;
#define MDV_FROM() do { if (!all) { while (p->nopen > m) mdv_shut(p); all = 1; } fresh = 1; } while (0)
        if (p->indent > 3) {
            if (p->blank || (lazy && !fresh)) break;
            MDV_FROM(); mdv_begin(p, MDV_CODE); mdv_go(p, 4, 1); c = MDV_TOP(p); break;
        }
        if (p->blank) break;
        const int deep = p->nopen >= MDV_DEEP;                        /* no more blocks in each other: the rest is text */
        if (*q == '>' && !deep) { MDV_FROM(); mdv_go(p, p->some - p->off + 1, 0); if (p->off < p->ln && (p->l[p->off] == ' ' || p->l[p->off] == '\t')) mdv_go(p, 1, 1); c = mdv_begin(p, MDV_QUOTE); continue; }
        if (*q == '#' && (l = mdv_run(q, n, '#')) < 7 && (l == n || mdv_ws(q[l]))) {
            uint32_t a = l, b = n, z;
            MDV_FROM(); const uint32_t x = mdv_begin(p, MDV_HEAD);
            while (a < b && mdv_ws(q[a])) a++;
            while (b > a && mdv_ws(q[b - 1])) b--;
            for (z = b; z > a && q[z - 1] == '#';) z--;
            if (z == a || (z < b && mdv_ws(q[z - 1]))) { b = z; while (b > a && mdv_ws(q[b - 1])) b--; }      /* # like this # */
            d->node[x].a = (uint8_t)l; d->node[x].n = b - a; d->node[x].at = mdv_keep(d, q + a, b - a); p->nopen--; used = 1; break;
        }
        if ((*q == '`' || *q == '~') && (l = mdv_run(q, n, *q)) > 2 && (*q == '~' || !memchr(q + l, '`', n - l))) {
            uint32_t a = l, b = n;
            MDV_FROM(); const uint32_t x = mdv_begin(p, MDV_CODE);
            while (a < b && mdv_ws(q[a])) a++;
            while (b > a && mdv_ws(q[b - 1])) b--;
            uint32_t at, len; mdv_plain(d, q + a, b - a, &at, &len);
            d->node[x].a = 1; d->node[x].at2 = at; d->node[x].n2 = len; p->fence = *q; p->fences = l; p->moved = p->indent; used = 1; break;
        }
        if (n > 1 && *q == '$' && q[1] == '$') {
            uint32_t z = n, e = 2;
            while (z && mdv_ws(q[z - 1])) z--;
            while (e + 1 < z && !(q[e] == '$' && q[e + 1] == '$')) e += q[e] == '\\' ? 2 : 1;
            const int here = e + 1 < z;                               /* another $$ in the same line */
            if (z == 2 || !here || (e + 2 == z && e > 2)) {
                MDV_FROM(); const uint32_t x = mdv_begin(p, MDV_MATH);
                if (here) { d->node[x].n = e - 2; d->node[x].at = mdv_keep(d, q + 2, e - 2); p->nopen--; } else if (z > 2) { wjb_put(&p->cur, q + 2, z - 2); wjb_put(&p->cur, "\n", 1); }
                used = 1; break;
            }
        }
        if (*q == '<' && (l = (uint32_t)mdv_html_kind(q, n, para || (lazy && !fresh)))) { MDV_FROM(); mdv_begin(p, MDV_HTML); p->html = (int)l; c = MDV_TOP(p); break; }
        if (para && (*q == '=' || *q == '-') && (l = mdv_run(q, n, *q))) {
            uint32_t z = l;
            while (z < n && mdv_ws(q[z])) z++;
            if (z >= n) {
                mdv_defines(p);
                if (p->cur.n) { mdv_trim(&p->cur); d->node[c].kind = MDV_HEAD; d->node[c].a = *q == '=' ? 1 : 2; d->node[c].n = (uint32_t)p->cur.n; d->node[c].at = mdv_keep(d, p->cur.p, p->cur.n); d->node[c].end = p->line; p->cur.n = 0; p->nopen--; used = 1; break; }
            }
        }
        if (para && (*q == '|' || *q == '-' || *q == ':')) {
            WJBuf how = {NULL, 0, 0}; const uint32_t cols = mdv_columns(q, n, &how); uint64_t from = p->cur.n ? p->cur.n - 1 : 0, at = 0, a, b; uint32_t have = 0;
            while (from && p->cur.p[from - 1] != '\n') from--;
            if (cols && p->cur.n) while (have <= cols && mdv_cell(p->cur.p + from, p->cur.n - 1 - from, &at, &a, &b)) have++;
            if (cols && have == cols) {                               /* the last line of the paragraph was the head of a table */
                const uint64_t len = p->cur.n - 1 - from; char *head = vu_dup(p->cur.p + from, (size_t)len);
                p->cur.n = from; d->node[c].end = p->line > 1 ? p->line - 2 : 0; mdv_shut(p); p->gap = 0;
                const uint32_t x = mdv_begin(p, MDV_TABLE); d->node[x].line = p->line - 1; d->node[x].n = cols; d->node[x].at = mdv_keep(d, how.p, how.n);
                mdv_row(p, x, (const uint8_t *)head, len, p->line - 1, 1); free(head); free(how.p); used = 1; break;
            }
            free(how.p);
        }
        if (mdv_rule(q, n)) { MDV_FROM(); mdv_begin(p, MDV_RULE); p->nopen--; used = 1; break; }
        if (n > 4 && *q == '[' && q[1] == '^' && !deep) {
            const uint64_t z = mdv_label_end(q, n, 0);
            if (z > 2 && z + 1 < n && q[z + 1] == ':' && !memchr(q, ' ', (size_t)z)) {
                MDV_FROM(); const uint32_t x = mdv_begin(p, MDV_NOTE); const uint32_t at = (uint32_t)d->text.n; mdv_label(q + 2, z - 2, &d->text);
                d->node[x].at2 = at; d->node[x].n2 = (uint32_t)d->text.n - at; mdv_go(p, p->some - p->off + (uint32_t)z + 2, 0); c = x;
                if (d->nnote == d->cnote) { d->cnote = d->cnote ? 2 * d->cnote : 16; d->note = (uint32_t *)edit_xrealloc(d->note, d->cnote * sizeof *d->note); }
                d->note[d->nnote++] = x; continue;
            }
        }
        if (!deep && (l = mdv_bullet(q, n, para, &sign, &first))) {
            const uint32_t in = p->indent; uint32_t w = 0;
            MDV_FROM();
            mdv_go(p, p->some - p->off + l, 0);
            const uint32_t off = p->off, col = p->col; const int part = p->part;
            while (w < 5 && p->off < p->ln && (p->l[p->off] == ' ' || p->l[p->off] == '\t')) { mdv_go(p, 1, 1); w++; }
            mdv_look(p);
            if (w > 4 || !w || p->blank) { p->off = off; p->col = col; p->part = part; if (w) mdv_go(p, 1, 1); w = 1; }
            while (MDV_K(p, MDV_TOP(p)) == MDV_PARA || MDV_K(p, MDV_TOP(p)) == MDV_TABLE) mdv_shut(p);
            uint32_t list = MDV_TOP(p);
            if (MDV_K(p, list) != MDV_LIST || d->node[list].a != sign) { if (MDV_K(p, list) == MDV_LIST) mdv_shut(p); list = mdv_begin(p, MDV_LIST); d->node[list].a = sign; d->node[list].num = first; }
            c = mdv_begin(p, MDV_ITEM); p->pad[p->nopen - 1] = in + l + w; continue;
        }
        break;
#undef MDV_FROM
    }
    /* the text of the line */
    mdv_look(p);
    if (!used) {
        if (!all && !fresh && !p->blank && lazy) { mdv_go(p, p->some - p->off, 0); mdv_take(p); }      /* a paragraph goes on without the > of its quote */
        else {
            if (!all) while (p->nopen > m) mdv_shut(p);
            const uint32_t x = MDV_TOP(p); const int k = MDV_K(p, x);
            if (k == MDV_CODE || k == MDV_MATH) mdv_take(p);
            else if (k == MDV_HTML) { const uint32_t from = p->off; mdv_take(p); if (mdv_html_ends(p->html, p->l + from, p->ln - from)) { d->node[x].end = p->line; mdv_shut(p); } }
            else if (k == MDV_TABLE) mdv_row(p, x, p->l + p->some, p->ln - p->some, p->line, 0);
            else if (!p->blank) { if (k != MDV_PARA) mdv_begin(p, MDV_PARA); mdv_go(p, p->some - p->off, 0); mdv_take(p); }
        }
    }
    const uint32_t t = MDV_TOP(p); const int k = MDV_K(p, t);
    p->gap = !used && p->blank && MDV_K(p, c) != MDV_QUOTE && !(MDV_K(p, c) == MDV_CODE && d->node[c].a) && !(MDV_K(p, c) == MDV_ITEM && !d->node[c].first && d->node[c].line == p->line);
    if (!p->blank || used || k == MDV_HTML || k == MDV_MATH || (k == MDV_CODE && d->node[t].a)) for (uint32_t i = 0; i < p->nopen; i++) d->node[p->open[i]].end = p->line;
}

/* ================================================================ the second step: what stands in a block */

typedef struct { uint32_t node, n, left; uint8_t ch, can; int32_t prev, next; } MdvDelim;      /* a run of * _ or ~. can 1: open, 2: close */
typedef struct { uint32_t node, at; int32_t delim; uint8_t pic, live, holds; } MdvBracket;
enum { MDV_NO_ONE = 1, MDV_NO_TWO = 2, MDV_NO_ROUND = 4, MDV_NO_SQUARE = 8, MDV_NO_NOTE = 16, MDV_NO_ASK = 32, MDV_NO_BANG = 64, MDV_NO_CDATA = 128 };      /* no end of this kind follows any more */
typedef struct {
    MdvDoc *d; const uint8_t *s; uint32_t n, at, base, leaf, glue; int cell; uint32_t no, tick[81]; int ticks;
    MdvDelim *dl; int32_t ndl, cdl, last; MdvBracket *br; uint32_t nbr, cbr; WJBuf src, name; uint64_t spent, room;
} MdvI;
static uint32_t mdv_inline(MdvI *p, int kind) { const uint32_t x = mdv_new(p->d, kind); mdv_add(p->d, p->leaf, x); p->glue = 0; return x; }
static uint32_t mdv_piece(MdvI *p, uint32_t a, uint32_t b) { const uint32_t x = mdv_inline(p, MDV_TEXT); p->d->node[x].at = p->base + a; p->d->node[x].n = b - a; return x; }
static void mdv_text(MdvI *p, uint32_t a, uint32_t b) {
    if (a >= b) return;
    MdvNode *g = p->glue ? &p->d->node[p->glue] : NULL;
    if (g && g->at + g->n == p->base + a) { g->n += b - a; return; }
    const uint32_t x = mdv_piece(p, a, b); p->glue = x;
}
/* the pieces between a and b (0: to the end) go into a new one of that kind. 0: they are too deep in each other */
static uint32_t mdv_wrap(MdvI *p, uint32_t a, uint32_t b, int kind) {
    MdvDoc *d = p->d; uint8_t high = 0; const uint32_t from = d->node[a].next, to = b ? d->node[b].prev : d->node[p->leaf].last; const int some = from && from != b;
    if (some) for (uint32_t k = from; k; k = k == to ? 0 : d->node[k].next) if (d->node[k].high > high) high = d->node[k].high;
    if (high >= MDV_DEEP) return 0;
    const uint32_t x = mdv_new(d, kind); MdvNode *n = &d->node[x];
    n->high = (uint8_t)(high + 1); n->prev = a; n->next = b;
    if (some) { n->first = from; n->last = to; d->node[from].prev = 0; d->node[to].next = 0; }
    d->node[a].next = x; if (b) d->node[b].prev = x; else d->node[p->leaf].last = x;
    return x;
}
static void mdv_delim_drop(MdvI *p, int32_t k) { MdvDelim *x = &p->dl[k]; if (x->prev >= 0) p->dl[x->prev].next = x->next; if (x->next >= 0) p->dl[x->next].prev = x->prev; else p->last = x->prev; }
static void mdv_emphasis(MdvI *p, int32_t bottom) {                   /* all runs behind `bottom` find each other, and are gone */
    int32_t low[2][2][3], wave[3], c = p->last;
    for (int k = 0; k < 12; k++) low[k / 6][k / 3 % 2][k % 3] = bottom;
    for (int k = 0; k < 3; k++) wave[k] = bottom;
    if (c <= bottom) return;
    while (p->dl[c].prev > bottom) c = p->dl[c].prev;
    while (c >= 0) {
        MdvDelim *x = &p->dl[c]; const int32_t after = x->next; int32_t o = x->prev; int found = 0;
        if (!(x->can & 2)) { c = after; continue; }
        int32_t *l = x->ch == '~' ? &wave[x->n] : &low[x->ch == '_'][x->can & 1][x->n % 3];
        for (; o > *l && o > bottom; o = p->dl[o].prev) {
            const MdvDelim *y = &p->dl[o];
            if (y->ch != x->ch || !(y->can & 1)) continue;
            if (x->ch == '~' ? y->n == x->n : !((x->can & 1 || y->can & 2) && (x->n % 3 || y->n % 3) && !((x->n + y->n) % 3))) { found = 1; break; }
        }
        if (found) {
            MdvDelim *y = &p->dl[o]; const uint32_t use = x->ch == '~' ? x->n : x->left > 1 && y->left > 1 ? 2 : 1;
            if (mdv_wrap(p, y->node, x->node, x->ch == '~' ? MDV_STRIKE : use == 2 ? MDV_STRONG : MDV_EM)) {
                y->next = c; x->prev = o;
                p->d->node[y->node].n -= use; p->d->node[x->node].at += use; p->d->node[x->node].n -= use; x->left -= use; y->left -= use;
                if (!y->left) mdv_delim_drop(p, o);
                if (!x->left) { mdv_delim_drop(p, c); c = after; }
                continue;
            }
        } else *l = x->prev;
        if (found || !(x->can & 1)) mdv_delim_drop(p, c);
        c = after;
    }
    p->last = bottom; p->ndl = bottom + 1;
    if (bottom >= 0) p->dl[bottom].next = -1;
}
static uint32_t mdv_before(const MdvI *p, uint32_t at) { uint32_t c = 0, k = at; if (!at) return 0; do k--; while (k && (p->s[k] & 0xC0) == 0x80); mdv_cp(p->s + k, at - k, &c); return c; }
static void mdv_mark_run(MdvI *p) {
    const uint8_t ch = p->s[p->at]; const uint32_t n = mdv_run(p->s + p->at, p->n - p->at, ch), a = p->at, b = a + n; uint32_t before = mdv_before(p, a), after = 0;
    if (b < p->n) mdv_cp(p->s + b, p->n - b, &after);
    const int ws = mdv_wspace(before), wa = mdv_wspace(after), pb = mdv_wpunct(before), pa = mdv_wpunct(after), left = !wa && (!pa || ws || pb), right = !ws && (!pb || wa || pa);
    p->at = b;
    if (ch == '~' && n > 2) { mdv_text(p, a, b); return; }
    const uint32_t x = mdv_piece(p, a, b); const int open = ch == '_' ? left && (!right || pb) : left, close = ch == '_' ? right && (!left || pa) : right;
    p->glue = 0;
    if (!open && !close) return;
    if (p->ndl == p->cdl) { p->cdl = p->cdl ? 2 * p->cdl : 32; p->dl = (MdvDelim *)edit_xrealloc(p->dl, (size_t)p->cdl * sizeof *p->dl); }
    const MdvDelim q = {x, n, n, ch, (uint8_t)(open | close << 1), p->last, -1};
    if (p->last >= 0) p->dl[p->last].next = p->ndl;
    p->dl[p->ndl] = q; p->last = p->ndl++;
}
static void mdv_code(MdvI *p) {                                       /* `..` */
    const uint32_t from = p->at, n = mdv_run(p->s + from, p->n - from, '`'); uint32_t z = from + n; MdvDoc *d = p->d;
    p->at = z;
    if (!p->ticks) { p->ticks = 1; memset(p->tick, 0, sizeof p->tick); for (uint32_t k = z; k < p->n;) { if (p->s[k] != '`') { k++; continue; } const uint32_t l = mdv_run(p->s + k, p->n - k, '`'); if (l < 81) p->tick[l] = k; k += l; } }      /* where the last run of each length is */
    if (n > 80 || p->tick[n] < z) { mdv_text(p, from, z); return; }
    while (z < p->n) { if (p->s[z] != '`') { z++; continue; } const uint32_t l = mdv_run(p->s + z, p->n - z, '`'); if (l == n) break; z += l; }
    uint32_t a = from + n, b = z; int some = 0;
    p->at = z + n;
    for (uint32_t k = a; k < b && !some; k++) some = p->s[k] != ' ' && p->s[k] != '\n';
    if (some && b - a > 1 && (p->s[a] == ' ' || p->s[a] == '\n') && (p->s[b - 1] == ' ' || p->s[b - 1] == '\n')) { a++; b--; }
    const uint32_t x = mdv_inline(p, MDV_SPAN); d->node[x].at = p->base + a; d->node[x].n = b - a;
    if (memchr(p->s + a, '\n', b - a)) { d->node[x].at = mdv_keep(d, p->s + a, b - a); for (uint32_t k = 0; k < b - a; k++) if (d->text.p[d->node[x].at + k] == '\n') d->text.p[d->node[x].at + k] = ' '; }
}
static void mdv_formula(MdvI *p, uint32_t a, uint32_t b, uint32_t end, int block) { const uint32_t x = mdv_inline(p, MDV_FORMULA); p->d->node[x].at = p->base + a; p->d->node[x].n = b - a; p->d->node[x].a = (uint8_t)(block && !p->cell); p->at = end; }
static int mdv_dollar(MdvI *p) {
    const uint8_t *s = p->s; const uint32_t at = p->at, n = p->n; const int two = at + 1 < n && s[at + 1] == '$'; const uint32_t no = two ? MDV_NO_TWO : MDV_NO_ONE, a = at + (two ? 2 : 1);
    if (p->no & no || a >= n) return 0;
    if (!two && mdv_ws(s[a])) return 0;                               /* $ 5 */
    for (uint32_t k = a; k < n; k++) {
        if (s[k] == '\\') { k++; continue; }
        if (s[k] != '$') continue;
        if (two) { if (k + 1 < n && s[k + 1] == '$') { if (k == a) return 0; mdv_formula(p, a, k, k + 2, 1); return 1; } continue; }
        if (mdv_ws(s[k - 1]) || (k + 1 < n && mdm_digit(s[k + 1]))) continue;      /* $5 and $10 */
        mdv_formula(p, a, k, k + 1, 0); return 1;
    }
    p->no |= no; return 0;
}
static int mdv_slash(MdvI *p, uint8_t end) {                          /* \( .. \), \[ .. \] */
    const uint32_t no = end == ')' ? MDV_NO_ROUND : MDV_NO_SQUARE, a = p->at + 2;
    if (p->no & no) return 0;
    for (uint32_t k = a; k + 1 < p->n; k++) if (p->s[k] == '\\') { if (p->s[k + 1] == end) { if (k == a) return 0; mdv_formula(p, a, k, k + 2, end == ']'); return 1; } k++; }
    p->no |= no; return 0;
}
static uint32_t mdv_find_end(MdvI *p, uint32_t from, const char *t, uint32_t no) {      /* behind t; when it does not come any more, nobody searches again */
    const size_t m = strlen(t);
    if (p->no & no) return 0;
    for (uint32_t k = from; k + m <= p->n; k++) { const uint8_t *e = (const uint8_t *)memchr(p->s + k, *t, p->n - k); if (!e) break; k = (uint32_t)(e - p->s); if (k + m <= p->n && !memcmp(e, t, m)) return k + (uint32_t)m; }
    p->no |= no; return 0;
}
static uint32_t mdv_address(MdvI *p, const char *lead, uint32_t a, uint32_t b, int bare) {      /* a link that shows itself */
    MdvDoc *d = p->d; const uint32_t x = mdv_inline(p, MDV_LINK), t = mdv_new(d, MDV_TEXT); const uint32_t at = (uint32_t)d->text.n;
    vu_s(&d->text, lead); wjb_put(&d->text, p->s + a, b - a);
    d->node[x].at2 = at; d->node[x].n2 = (uint32_t)d->text.n - at; d->node[x].b = (uint8_t)bare; d->node[x].high = 1; d->node[t].at = p->base + a; d->node[t].n = b - a; mdv_add(d, x, t);
    return x;
}
static void mdv_angle(MdvI *p) {                                      /* <address>, or a tag */
    const uint8_t *s = p->s + p->at; const uint32_t n = p->n - p->at, from = p->at; uint32_t k = 1, z = 0;
    if (n > 1 && mdm_alpha(s[1])) {
        while (k < n && k < 34 && (mdv_alnum(s[k]) || s[k] == '+' || s[k] == '.' || s[k] == '-')) k++;
        if (k > 2 && k < n && s[k] == ':') { while (k < n && s[k] > 32 && s[k] != '<' && s[k] != '>') k++; if (k < n && s[k] == '>') { mdv_address(p, "", from + 1, from + k, 0); p->at = from + k + 1; return; } }
    }
    if (n > 1 && (mdv_alnum(s[1]) || strchr(".!#$%&'*+/=?^_`{|}~-", s[1])) && s[1]) {      /* <somebody@example.org> */
        uint32_t dot = 0;
        for (k = 1; k < n && (mdv_alnum(s[k]) || (s[k] && strchr(".!#$%&'*+/=?^_`{|}~-", s[k])));) k++;
        if (k < n && s[k] == '@') {
            for (dot = ++k; k < n && (mdv_alnum(s[k]) || s[k] == '-' || s[k] == '.'); k++) if (s[k] == '.') { if (k == dot || s[k - 1] == '-') break; dot = k + 1; } else if (k == dot && s[k] == '-') break;
            if (k < n && s[k] == '>' && k > dot && s[k - 1] != '-') { mdv_address(p, "mailto:", from + 1, from + k, 0); p->at = from + k + 1; return; }
        }
    }
    if (n > 3 && s[1] == '!') {
        if (s[2] == '-' && s[3] == '-') { z = n > 4 && s[4] == '>' ? from + 5 : n > 5 && s[4] == '-' && s[5] == '>' ? from + 6 : mdv_find_end(p, from + 4, "-->", MDV_NO_NOTE); }
        else if (n > 8 && !memcmp(s, "<![CDATA[", 9)) z = mdv_find_end(p, from + 9, "]]>", MDV_NO_CDATA);
        else if (mdm_alpha(s[2])) z = mdv_find_end(p, from + 2, ">", MDV_NO_BANG);
    } else if (n > 1 && s[1] == '?') z = mdv_find_end(p, from + 2, "?>", MDV_NO_ASK);
    else if ((k = (uint32_t)mdv_tag(s, n))) z = from + k;
    if (!z) { p->at++; mdv_text(p, from, from + 1); return; }
    const uint32_t x = mdv_inline(p, MDV_TAG); p->d->node[x].at = p->base + from; p->d->node[x].n = z - from; p->at = z;
}
/* http://, https:// or www. without brackets -> its end, 0: none */
static uint32_t mdv_bare(const MdvI *p, uint32_t at) {
    const uint8_t *s = p->s + at; const uint32_t n = p->n - at; uint32_t k = 0, dots = 0, low = 0, back = 0;
    if (at && !mdv_ws(s[-1]) && !strchr("*_~(\"'", s[-1])) return 0;
    if (n > 4 && !memcmp(s, "www.", 4)) k = 4; else if (n > 7 && !memcmp(s, "http://", 7)) k = 7; else if (n > 8 && !memcmp(s, "https://", 8)) k = 8; else return 0;
    const int www = k == 4; const uint32_t host = k;
    if (!mdv_alnum(s[k]) && s[k] < 0x80) return 0;
    for (; k < n && (mdv_alnum(s[k]) || s[k] == '-' || s[k] == '_' || s[k] == '.' || s[k] >= 0x80); k++) if (s[k] == '.') { dots++; back = low; low = 0; } else if (s[k] == '_') low = 1;      /* no _ in the last two parts of the name */
    if ((!dots && !www && !(k - host == 9 && !memcmp(s + host, "localhost", 9))) || low || back) return 0;
    while (k < n && !mdv_ws(s[k]) && s[k] != '<') k++;
    int64_t round = 0;
    for (uint32_t i = 0; i < k; i++) round += s[i] == ')' ? 1 : s[i] == '(' ? -1 : 0;
    for (;;) {                                                        /* the end of a sentence does not belong to it */
        const uint8_t c = s[k - 1];
        if (strchr("?!.,:*_~'\"", c)) { k--; continue; }
        if (c == ')' && round > 0) { k--; round--; continue; }
        if (c == ';') { uint32_t e = k - 1; while (e && mdv_alnum(s[e - 1])) e--; if (e && e < k - 1 && s[e - 1] == '&') { k = e - 1; continue; } }
        break;
    }
    return k > host ? at + k : 0;
}
static const MdvRef *mdv_ref(MdvI *p, uint32_t a, uint32_t b) {
    MdvDoc *d = p->d; uint32_t l = 0, h = d->nref;
    if (!h || b - a > 999) return NULL;
    p->name.n = 0; mdv_label(p->s + a, b - a, &p->name);
    if (!p->name.n) return NULL;
    while (l < h) {
        const uint32_t m = (l + h) / 2; const MdvRef *r = &d->ref[m]; const uint64_t w = r->nname < p->name.n ? r->nname : p->name.n; const int c = memcmp(d->text.p + r->name, p->name.p, (size_t)w);
        if (c < 0 || (!c && r->nname < p->name.n)) l = m + 1; else h = m;
    }
    const MdvRef *r = l < d->nref ? &d->ref[l] : NULL;
    if (!r || r->nname != p->name.n || memcmp(d->text.p + r->name, p->name.p, (size_t)r->nname)) return NULL;
    if ((p->spent += (uint64_t)r->n + r->n2) > p->room) return NULL;      /* one long address, named ten thousand times */
    return r;
}
static void mdv_bracket(MdvI *p) {                                    /* ] */
    MdvDoc *d = p->d; const uint8_t *s = p->s; const uint32_t at = p->at++; uint32_t url = 0, nurl = 0, title = 0, ntitle = 0, end = 0;
    if (!p->nbr) { mdv_text(p, at, at + 1); return; }
    const MdvBracket b = p->br[--p->nbr];
    if (!b.live) { mdv_text(p, at, at + 1); return; }
    if (at + 1 < p->n && s[at + 1] == '(') {
        uint64_t k = at + 2, a = 0, z = 0, ta = 0, tb = 0, e;
        while (k < p->n && mdv_ws(s[k])) k++;
        if (k < p->n && s[k] != ')') {
            e = mdv_target(s, p->n, k, &a, &z);
            if (e) { k = e; while (k < p->n && mdv_ws(s[k])) k++; if (k > e && (e = mdv_title(s, p->n, k, &ta, &tb))) { k = e; while (k < p->n && mdv_ws(s[k])) k++; } } else k = p->n;
        }
        if (k < p->n && s[k] == ')') { end = (uint32_t)k + 1; mdv_plain(d, s + a, z - a, &url, &nurl); mdv_plain(d, s + ta, tb - ta, &title, &ntitle); }
    }
    if (!end) {
        const MdvRef *r = NULL; uint32_t z = at + 1;
        if (z < p->n && s[z] == '[') { const uint32_t e = (uint32_t)mdv_label_end(s, p->n, z); if (e) { r = mdv_ref(p, z + 1, e); z = e + 1; } else if (z + 1 < p->n && s[z + 1] == ']') { if (!b.holds) r = mdv_ref(p, b.at, at); z += 2; } else if (!b.holds) r = mdv_ref(p, b.at, at); }
        else if (!b.holds) r = mdv_ref(p, b.at, at);
        if (r) { end = z; url = r->at; nurl = r->n; title = r->at2; ntitle = r->n2; }
    }
    const uint32_t x = end ? mdv_wrap(p, b.node, 0, b.pic ? MDV_PICTURE : MDV_LINK) : 0;
    if (!x) { if (p->nbr) p->br[p->nbr - 1].holds = 1; mdv_text(p, at, at + 1); return; }
    MdvNode *n = &d->node[x]; n->at2 = url; n->n2 = nurl; n->at3 = title; n->n3 = ntitle; d->node[b.node].n = 0; p->at = end;
    {                                                                 /* emphasis inside it is settled now */
        const uint32_t leaf = p->leaf; p->leaf = x; mdv_emphasis(p, b.delim); p->leaf = leaf;
    }
    if (!b.pic) {
        for (uint32_t k = d->node[x].first; k; k = d->node[k].next) if (d->node[k].kind == MDV_LINK && d->node[k].b) { MdvNode *q = &d->node[k]; const MdvNode t = d->node[q->first]; q->kind = MDV_TEXT; q->at = t.at; q->n = t.n; q->first = q->last = 0; }      /* no link in a link */
        for (uint32_t k = p->nbr; k--;) if (!p->br[k].pic) { if (!p->br[k].live) break; p->br[k].live = 0; }
    }
    if (p->nbr) p->br[p->nbr - 1].holds = 1;
    p->glue = 0;
}
static uint32_t mdv_note_of(const MdvDoc *d, const uint8_t *p, uint64_t n) {      /* the node of a note, 0: there is none */
    uint32_t l = 0, h = d->nnote;
    while (l < h) { const uint32_t m = (l + h) / 2; const MdvNode *x = &d->node[d->note[m]]; const uint64_t w = x->n2 < n ? x->n2 : n; const int c = w ? memcmp(d->text.p + x->at2, p, (size_t)w) : 0; if (c < 0 || (!c && x->n2 < n)) l = m + 1; else h = m; }
    if (l >= d->nnote) return 0;
    const MdvNode *x = &d->node[d->note[l]];
    return x->n2 == n && (!n || !memcmp(d->text.p + x->at2, p, (size_t)n)) ? d->note[l] : 0;
}
static void mdv_words_of(MdvI *p, uint32_t leaf) {
    MdvDoc *d = p->d; const uint32_t base = d->node[leaf].at; const uint8_t *s;
    p->src.n = 0; wjb_put(&p->src, d->text.p + base, d->node[leaf].n);
    p->s = s = p->src.p; p->n = d->node[leaf].n; p->base = base; p->leaf = leaf; p->at = p->glue = p->no = 0; p->ticks = 0; p->ndl = 0; p->last = -1; p->nbr = 0; p->cell = d->node[leaf].kind == MDV_CELL;
    while (p->at < p->n && !d->why) {
        const uint32_t from = p->at; uint32_t k = from, c = 0, l;
        for (; k < p->n; k++) { const uint8_t q = s[k]; if (q == 'h' || q == 'w') { if (!p->nbr && mdv_bare(p, k)) break; } else if (q == '\n' || q == '`' || q == '$' || q == '\\' || q == '&' || q == '<' || q == '*' || q == '_' || q == '~' || q == '[' || q == ']' || (q == '!' && k + 1 < p->n && s[k + 1] == '[')) break; }
        if (k > from) { mdv_text(p, from, k); p->at = k; continue; }
        switch (s[k]) {
        case 'h': case 'w': l = mdv_bare(p, k); mdv_address(p, s[k] == 'w' ? "http://" : "", k, l, 1); p->at = l; break;
        case '\n': {
            uint32_t b = 0;
            while (b < k && s[k - 1 - b] == ' ') b++;
            if (p->glue) { MdvNode *g = &d->node[p->glue]; for (uint32_t i = 0; i < b && g->n; i++) g->n--; }
            mdv_inline(p, b > 1 ? MDV_BREAK : MDV_SOFT);
            for (p->at = k + 1; p->at < p->n && (s[p->at] == ' ' || s[p->at] == '\t');) p->at++;
            break;
        }
        case '`': mdv_code(p); break;
        case '$': if (!mdv_dollar(p)) { l = k + 1 < p->n && s[k + 1] == '$' ? 2 : 1; mdv_text(p, k, k + l); p->at = k + l; } break;
        case '\\':
            if (k + 1 < p->n && (s[k + 1] == '(' || s[k + 1] == '[') && mdv_slash(p, s[k + 1] == '(' ? ')' : ']')) break;
            if (k + 1 < p->n && s[k + 1] == '\n') { mdv_inline(p, MDV_BREAK); for (p->at = k + 2; p->at < p->n && (s[p->at] == ' ' || s[p->at] == '\t');) p->at++; break; }
            if (k + 1 < p->n && mdv_punct(s[k + 1])) { mdv_text(p, k + 1, k + 2); p->at = k + 2; break; }
            mdv_text(p, k, k + 1); p->at = k + 1; break;
        case '&':
            if ((l = mdv_entity(s + k, p->n - k, &c))) { const uint32_t x = mdv_inline(p, MDV_TEXT); d->node[x].at = (uint32_t)d->text.n; mdv_put(&d->text, c); d->node[x].n = (uint32_t)d->text.n - d->node[x].at; p->at = k + l; }
            else { mdv_text(p, k, k + 1); p->at = k + 1; }
            break;
        case '<': mdv_angle(p); break;
        case '*': case '_': case '~': mdv_mark_run(p); break;
        case ']': mdv_bracket(p); break;
        default: {                                                    /* [ or ![ */
            const int pic = s[k] == '!'; uint32_t e, x;
            if (!pic && d->nnote && k + 2 < p->n && s[k + 1] == '^' && (e = (uint32_t)mdv_label_end(s, p->n, k)) > k + 2 && !memchr(s + k, ' ', e - k)) {
                p->name.n = 0; mdv_label(s + k + 2, e - k - 2, &p->name);
                if ((x = mdv_note_of(d, p->name.p, p->name.n))) { if (!d->node[x].num) d->node[x].num = ++d->shown; const uint32_t m = mdv_inline(p, MDV_MARK); d->node[m].num = d->node[x].num; d->node[m].at2 = d->node[x].at2; d->node[m].n2 = d->node[x].n2; p->at = e + 1; break; }
            }
            x = mdv_piece(p, k, k + (pic ? 2 : 1)); p->glue = 0; p->at = k + (pic ? 2 : 1);
            if (p->nbr) p->br[p->nbr - 1].holds = 1;
            if (p->nbr == p->cbr) { p->cbr = p->cbr ? 2 * p->cbr : 16; p->br = (MdvBracket *)edit_xrealloc(p->br, p->cbr * sizeof *p->br); }
            const MdvBracket b = {x, p->at, p->last, (uint8_t)pic, 1, 0}; p->br[p->nbr++] = b;
        }
        }
    }
    mdv_emphasis(p, -1);
}

/* ================================================================ the whole text */

static int mdv_order(const uint8_t *t, uint32_t a, uint32_t na, uint32_t b, uint32_t nb) { const uint32_t m = na < nb ? na : nb; const int c = m ? memcmp(t + a, t + b, m) : 0; return c ? c : (na > nb) - (na < nb); }
/* sorts numbers of nodes by a text of theirs; equal ones stay in the order of the text. which 2: at2, 3: at3 */
static void mdv_sort(const MdvDoc *d, uint32_t *v, uint32_t n, int which) {
    uint32_t *b = (uint32_t *)edit_xmalloc((size_t)n * sizeof *b), *a = v; const uint8_t *t = d->text.p;
    for (uint64_t w = 1; w < n; w *= 2) {
        for (uint64_t k = 0; k < n; k += 2 * w) {
            uint64_t i = k, j = k + w < n ? k + w : n, o = k; const uint64_t p = j, q = k + 2 * w < n ? k + 2 * w : n;
            while (o < q) { int first = j >= q; if (!first && i < p) { const MdvNode *x = &d->node[a[i]], *y = &d->node[a[j]]; first = (which == 2 ? mdv_order(t, x->at2, x->n2, y->at2, y->n2) : mdv_order(t, x->at3, x->n3, y->at3, y->n3)) <= 0; } b[o++] = first ? a[i++] : a[j++]; }
        }
        uint32_t *s = a; a = b; b = s;
    }
    if (a != v) { memcpy(v, a, (size_t)n * sizeof *v); free(a); } else free(b);
}
static void mdv_sort_refs(MdvDoc *d) {
    MdvRef *a = d->ref, *b; const uint32_t n = d->nref; const uint8_t *t = d->text.p;
    if (n < 2) return;
    b = (MdvRef *)edit_xmalloc((size_t)n * sizeof *b);
    for (uint64_t w = 1; w < n; w *= 2) {
        for (uint64_t k = 0; k < n; k += 2 * w) { uint64_t i = k, j = k + w < n ? k + w : n, o = k; const uint64_t p = j, q = k + 2 * w < n ? k + 2 * w : n; while (o < q) b[o++] = j >= q || (i < p && mdv_order(t, a[i].name, a[i].nname, a[j].name, a[j].nname) <= 0) ? a[i++] : a[j++]; }
        MdvRef *s = a; a = b; b = s;
    }
    free(b); d->ref = a; d->cref = n;
}
static void mdv_mix(uint64_t *h, const void *p, uint64_t n) { const uint8_t *q = (const uint8_t *)p; uint64_t v = *h ^ n * 0x9E3779B97F4A7C15ull; for (uint64_t k = 0; k < n; k++) v = (v ^ q[k]) * 0x100000001B3ull; *h = v ^ v >> 29; }
static void mdv_said(const MdvDoc *d, uint32_t x, WJBuf *o) {         /* the words of a block, without what they look like */
    for (uint32_t k = d->node[x].first; k; k = d->node[k].next) {
        const MdvNode *a = &d->node[k];
        if (a->kind == MDV_TEXT || a->kind == MDV_SPAN || a->kind == MDV_FORMULA) wjb_put(o, d->text.p + a->at, a->n); else if (a->kind == MDV_SOFT || a->kind == MDV_BREAK) wjb_put(o, " ", 1); else if (a->first) mdv_said(d, k, o);
    }
}
static void mdv_places(MdvDoc *d, uint32_t blocks) {                  /* names that links to headings can use: "My title" is #my-title, the second one #my-title-1 */
    uint32_t n = 0, c = 0, *v = NULL; WJBuf b = {NULL, 0, 0};
    for (uint32_t x = 1; x < blocks; x++) {
        if (d->node[x].kind != MDV_HEAD) continue;
        const uint32_t at = (uint32_t)d->text.n; WJBuf low = {NULL, 0, 0};
        b.n = 0; mdv_said(d, x, &b); mdv_label(b.p, b.n, &low);
        for (uint64_t k = 0; k < low.n;) { uint32_t q; k += mdv_cp(low.p + k, low.n - k, &q); if (q == ' ') vu_s(&d->text, "-"); else if (q == '-' || q == '_' || !mdv_wpunct(q)) mdv_put(&d->text, q); }
        free(low.p); d->node[x].at3 = at; d->node[x].n3 = (uint32_t)d->text.n - at;
        if (n == c) { c = c ? 2 * c : 32; v = (uint32_t *)edit_xrealloc(v, (size_t)c * sizeof *v); }
        v[n++] = x;
    }
    if (n > 1) {
        mdv_sort(d, v, n, 3);
        for (uint32_t k = 1; k < n; k++) { const MdvNode *p = &d->node[v[k - 1]]; MdvNode *q = &d->node[v[k]]; if (mdv_order(d->text.p, p->at3, p->n3, q->at3, q->n3)) continue; q->num = p->num + 1; mdv_mix(&d->defs, d->text.p + q->at3, q->n3); }
    }
    free(v); free(b.p);
}
static void mdv_tasks(MdvDoc *d, uint32_t x) {                        /* - [ ] and - [x]: at the beginning of the first paragraph of an item */
    const uint32_t k = d->node[x].first; MdvNode *p = &d->node[k];
    if (!k || p->kind != MDV_PARA || p->n < 4) return;
    const uint8_t *s = d->text.p + p->at;
    if (*s != '[' || s[2] != ']' || !mdv_ws(s[3]) || (s[1] != ' ' && s[1] != 'x' && s[1] != 'X')) return;
    d->node[x].a = s[1] == ' ' ? 1 : 2; p->at += 4; p->n -= 4;
}
static void mdv_free(MdvDoc *d) { free(d->node); free(d->text.p); free(d->ref); free(d->note); mdm_macros_free(&d->own); memset(d, 0, sizeof *d); }
/* s: valid UTF-8 without a mark at its beginning. d is empty */
static int mdv_read(const uint8_t *s, uint64_t n, MdvDoc *d, char *err, size_t errlen) {
    MdvP p; WJBuf clean = {NULL, 0, 0};
    memset(d, 0, sizeof *d); memset(&p, 0, sizeof p); d->defs = 0xCBF29CE484222325ull;
    if (n > VCOL_NOTE_ROOM) return vu_fail(err, errlen, VU_E_LIMIT, "the text is longer than %u MB", VCOL_NOTE_ROOM >> 20);
    if (n && memchr(s, 0, (size_t)n)) {                               /* a zero byte is no character */
        for (uint64_t k = 0; k < n;) { const uint8_t *z = (const uint8_t *)memchr(s + k, 0, (size_t)(n - k)); const uint64_t e = z ? (uint64_t)(z - s) : n; wjb_put(&clean, s + k, e - k); if (z) vu_s(&clean, "\xEF\xBF\xBD"); k = e + 1; }
        s = clean.p; n = clean.n;
    }
    p.d = d; mdv_new(d, MDV_DOC); p.nopen = 1; d->node[0].line = 1;
    for (uint64_t k = 0; k < n && !d->why;) {
        uint64_t z = k;
        while (z < n && s[z] != '\n' && s[z] != '\r') z++;
        p.l = s + k; p.ln = (uint32_t)(z - k); p.line++; mdv_line(&p);
        k = z + (z + 1 < n && s[z] == '\r' && s[z + 1] == '\n' ? 2 : 1);
    }
    while (p.nopen > 1) mdv_shut(&p);
    free(p.cur.p); free(clean.p); d->lines = p.line;
    const uint32_t blocks = d->n;
    mdv_sort_refs(d);
    if (d->nnote > 1) mdv_sort(d, d->note, d->nnote, 2);
    MdvI q; memset(&q, 0, sizeof q); q.d = d; q.room = n < 100000 ? 100000 : n;
    for (uint32_t x = 1; x < blocks && !d->why; x++) if (d->node[x].kind == MDV_ITEM) mdv_tasks(d, x);
    for (uint32_t x = 1; x < blocks && !d->why; x++) { const int k = d->node[x].kind; if (k == MDV_PARA || k == MDV_HEAD || k == MDV_CELL) mdv_words_of(&q, x); }
    free(q.dl); free(q.br); free(q.src.p); free(q.name.p);
    if (d->text.n > UINT32_MAX - VCOL_NOTE_ROOM) d->why = "too much text";
    if (d->why) { const char *why = d->why; mdv_free(d); return vu_fail(err, errlen, VU_E_LIMIT, "%s", why); }
    for (uint32_t x = 1; x < d->n; x++) if (d->node[x].kind == MDV_FORMULA || d->node[x].kind == MDV_MATH) mdm_macros_add(&d->own, d->text.p + d->node[x].at, d->node[x].n);
    mdm_macros_done(&d->own);
    mdv_places(d, blocks);
    for (uint32_t k = 0; k < d->nref; k++) { const MdvRef *r = &d->ref[k]; mdv_mix(&d->defs, d->text.p + r->name, r->nname); mdv_mix(&d->defs, d->text.p + r->at, r->n); mdv_mix(&d->defs, d->text.p + r->at2, r->n2); }
    for (uint32_t k = 0; k < d->nnote; k++) { const MdvNode *a = &d->node[d->note[k]]; mdv_mix(&d->defs, d->text.p + a->at2, a->n2); mdv_mix(&d->defs, &a->num, sizeof a->num); }
    for (uint32_t k = 0; k < d->own.n; k++) { const MdmMacro *m = &d->own.m[k]; mdv_mix(&d->defs, d->own.text.p + m->name, m->nname); mdv_mix(&d->defs, d->own.text.p + m->body, m->nbody); mdv_mix(&d->defs, &m->args, sizeof m->args); }
    return VU_OK;
}

/* ================================================================ addresses */

/* w: http or https, m: mailto, p: a place in this text, f: a file beside it, 0: it is only shown. What is not known here is never made a link: javascript:, data:, file:, network folders, /absolute */
static char mdv_kind_of(const uint8_t *s, uint64_t n) {
    uint64_t k = 0;
    if (!n) return 0;
    for (uint64_t i = 0; i < n; i++) if (s[i] < 32 || s[i] == 127 || s[i] == '\\') return 0;
    if (*s == '#') return 'p';
    if (*s == '/' || *s == ' ') return 0;
    while (k < n && s[k] != ':' && s[k] != '/' && s[k] != '?' && s[k] != '#') k++;
    if (k == n || s[k] != ':') return 'f';
    if ((mdv_starts(s, n, "http://") && n > 7) || (mdv_starts(s, n, "https://") && n > 8)) return 'w';
    return mdv_starts(s, n, "mailto:") ? 'm' : 0;
}
static void mdv_href(const uint8_t *s, uint64_t n, WJBuf *o) {        /* as the value of an attribute */
    for (uint64_t k = 0; k < n; k++) { if (s[k] <= 32 || s[k] == '"' || s[k] == '<' || s[k] == '>' || s[k] == '`' || s[k] == 127) vu_f(o, "%%%02X", s[k]); else mdv_html(o, s + k, 1); }
}

/* ================================================================ as JSON, for windows and pages */

#define MDV_OUT (128u << 20)                                          /* when so much has been written, formulas are only shown as they were typed */
static void mdv_formula_json(const MdvDoc *d, const MdvNode *a, int block, WJBuf *o) {
    const uint8_t *s = d->text.p + a->at; MdmTree t;
    vu_s(o, "\"tex\":"); wj_quote(s, a->n, 0, o);
    if (o->n > MDV_OUT) { vu_s(o, ",\"why\":\"too many formulas\""); return; }
    mdm_read(s, a->n, &d->own, &t); vu_s(o, ",\"ml\":"); mdm_mathml(&t, block, 1, o);
    if (t.why) { vu_s(o, ",\"why\":"); vu_q(o, t.why); }
    mdm_free(&t);
}
static void mdv_quoted(const MdvDoc *d, uint32_t at, uint32_t n, WJBuf *o) { wj_quote(n ? d->text.p + at : (const uint8_t *)"", n, 0, o); }
static void mdv_place(const MdvDoc *d, const MdvNode *a, WJBuf *o) { vu_s(o, "n-"); wjb_put(o, d->text.p + a->at3, a->n3); if (a->num) vu_f(o, "-%u", a->num); }      /* n-: a heading "window" must not take a name that a page uses itself */
static void mdv_json_words(const MdvDoc *d, uint32_t x, WJBuf *o) {
    static const char *const name[] = {[MDV_EM] = "em", [MDV_STRONG] = "strong", [MDV_STRIKE] = "strike", [MDV_LINK] = "link", [MDV_PICTURE] = "picture"}; WJBuf t = {NULL, 0, 0}; int any = 0;
    vu_s(o, "[");
    for (uint32_t k = d->node[x].first; k; k = d->node[k].next) {
        const MdvNode *a = &d->node[k];
        if (a->kind == MDV_TEXT || a->kind == MDV_SOFT) { if (a->kind == MDV_SOFT) vu_s(&t, "\n"); else if (a->n) wjb_put(&t, d->text.p + a->at, a->n); if (a->next) continue; }
        if (t.n) { vu_s(o, any++ ? "," : ""); wj_quote(t.p, t.n, 0, o); t.n = 0; }
        if (a->kind == MDV_TEXT || a->kind == MDV_SOFT) continue;
        vu_s(o, any++ ? ",{\"k\":\"" : "{\"k\":\"");
        switch (a->kind) {
        case MDV_BREAK: vu_s(o, "break\""); break;
        case MDV_SPAN: vu_s(o, "code\",\"text\":"); mdv_quoted(d, a->at, a->n, o); break;
        case MDV_TAG: vu_s(o, "tag\",\"text\":"); mdv_quoted(d, a->at, a->n, o); break;
        case MDV_FORMULA: vu_s(o, a->a ? "math\",\"block\":true," : "math\","); mdv_formula_json(d, a, a->a, o); break;
        case MDV_MARK: vu_f(o, "mark\",\"note\":%u", a->num); break;
        default:
            vu_s(o, name[a->kind]); vu_s(o, "\"");
            if (a->kind == MDV_LINK || a->kind == MDV_PICTURE) {
                const char c = mdv_kind_of(d->text.p + a->at2, a->n2);
                vu_s(o, ",\"url\":"); mdv_quoted(d, a->at2, a->n2, o); vu_s(o, ",\"to\":"); vu_s(o, c == 'w' ? "\"web\"" : c == 'm' ? "\"mail\"" : c == 'p' ? "\"place\"" : c == 'f' ? "\"file\"" : "null");
                if (a->n3) { vu_s(o, ",\"title\":"); mdv_quoted(d, a->at3, a->n3, o); }
                if (a->kind == MDV_PICTURE) { WJBuf w = {NULL, 0, 0}; mdv_said(d, k, &w); vu_s(o, ",\"text\":"); wj_quote(w.p ? w.p : (const uint8_t *)"", w.n, 0, o); free(w.p); break; }
            }
            vu_s(o, ",\"in\":"); mdv_json_words(d, k, o);
        }
        vu_s(o, "}");
    }
    free(t.p); vu_s(o, "]");
}
static void mdv_json_block(const MdvDoc *d, uint32_t x, WJBuf *o);
static void mdv_json_blocks(const MdvDoc *d, uint32_t x, WJBuf *o) {
    int any = 0;
    vu_s(o, "[");
    for (uint32_t k = d->node[x].first; k; k = d->node[k].next) if (d->node[k].kind != MDV_GONE && d->node[k].kind != MDV_NOTE) { vu_s(o, any++ ? "," : ""); mdv_json_block(d, k, o); }
    vu_s(o, "]");
}
static void mdv_json_block(const MdvDoc *d, uint32_t x, WJBuf *o) {
    static const char *const name[] = {[MDV_QUOTE] = "quote", [MDV_LIST] = "list", [MDV_ITEM] = "item", [MDV_PARA] = "text", [MDV_HEAD] = "head", [MDV_CODE] = "code", [MDV_HTML] = "html", [MDV_RULE] = "rule", [MDV_TABLE] = "table", [MDV_ROW] = "row", [MDV_CELL] = "cell", [MDV_MATH] = "math", [MDV_NOTE] = "note"};
    const MdvNode *a = &d->node[x];
    vu_f(o, "{\"k\":\"%s\",\"from\":%u,\"to\":%u", name[a->kind], a->line, a->end);
    switch (a->kind) {
    case MDV_HEAD: vu_f(o, ",\"level\":%u,\"id\":", a->a); { WJBuf p = {NULL, 0, 0}; mdv_place(d, a, &p); wj_quote(p.p, p.n, 0, o); free(p.p); } vu_s(o, ",\"in\":"); mdv_json_words(d, x, o); break;
    case MDV_PARA: case MDV_CELL: if (a->kind == MDV_CELL && a->a) vu_f(o, ",\"side\":\"%c\"", a->a); vu_s(o, ",\"in\":"); mdv_json_words(d, x, o); break;
    case MDV_CODE: vu_s(o, ",\"word\":"); mdv_quoted(d, a->at2, a->n2, o); vu_s(o, ",\"text\":"); mdv_quoted(d, a->at, a->n, o); break;
    case MDV_HTML: vu_s(o, ",\"text\":"); mdv_quoted(d, a->at, a->n, o); break;
    case MDV_MATH: vu_s(o, ",\"block\":true,"); mdv_formula_json(d, a, 1, o); break;
    case MDV_LIST: if (a->a == '.' || a->a == ')') vu_f(o, ",\"first\":%u", a->num); vu_s(o, a->b ? ",\"loose\":true" : ""); vu_s(o, ",\"in\":"); mdv_json_blocks(d, x, o); break;
    case MDV_ITEM: if (a->a) vu_s(o, a->a == 2 ? ",\"done\":true" : ",\"done\":false"); vu_s(o, ",\"in\":"); mdv_json_blocks(d, x, o); break;
    case MDV_ROW: vu_s(o, a->b ? ",\"head\":true" : ""); vu_s(o, ",\"in\":"); mdv_json_blocks(d, x, o); break;
    case MDV_NOTE: vu_f(o, ",\"number\":%u,\"in\":", a->num); mdv_json_blocks(d, x, o); break;
    case MDV_RULE: break;
    default: vu_s(o, ",\"in\":"); mdv_json_blocks(d, x, o);
    }
    vu_s(o, "}");
}
static uint32_t *mdv_shown(const MdvDoc *d) {                         /* the notes that somebody points at, by their number; free() */
    uint32_t *v = (uint32_t *)edit_xcalloc(((size_t)d->shown + 1) * sizeof *v);
    for (uint32_t k = 0; k < d->nnote; k++) if (d->node[d->note[k]].num) v[d->node[d->note[k]].num] = d->note[k];
    return v;
}
static void mdv_json_notes(const MdvDoc *d, WJBuf *o) {
    uint32_t *v = mdv_shown(d);
    vu_s(o, "[");
    for (uint32_t k = 1; k <= d->shown; k++) { vu_s(o, k > 1 ? "," : ""); mdv_json_block(d, v[k], o); }
    vu_s(o, "]"); free(v);
}

/* ================================================================ as HTML: one page without scripts */

static const char mdv_style[] = "body{max-width:48rem;margin:2rem auto;padding:0 1rem;font:1rem/1.6 system-ui,sans-serif;color:#1c1c1c;background:#fff}h1,h2,h3,h4,h5,h6{line-height:1.25}pre,code{font-family:ui-monospace,monospace;font-size:.9em;background:#f3f3f3;border-radius:4px}code{padding:.1em .3em}"
    "pre{padding:.8rem;overflow:auto}pre code{padding:0;background:none}pre.html{border-left:3px solid #bbb}blockquote{margin-left:0;padding-left:1rem;border-left:3px solid #ccc;color:#555}table{border-collapse:collapse}td,th{border:1px solid #ccc;padding:.3rem .6rem}img{max-width:100%}"
    "math{font-size:1.1em}math[display=block]{overflow-x:auto;overflow-y:hidden;padding:.2rem 0}.md-left{text-align:left}.md-right{text-align:right}.md-small{font-size:.75em}.md-aligned>mtr>mtd{padding-left:0;padding-right:.2em}.md-box{border:1px solid;padding:.2em .4em}.md-bad{color:#b00020;font-family:ui-monospace,monospace}"
    ".md-bold{font-weight:bold}.md-italic{font-style:italic}.md-type{font-family:ui-monospace,monospace}.l{text-align:left}.c{text-align:center}.r{text-align:right}.task{list-style:none;margin-left:-1.4em}@media(prefers-color-scheme:dark){body{color:#ddd;background:#181818}pre,code{background:#262626}td,th{border-color:#444}blockquote{color:#aaa;border-color:#444}a{color:#8ab4f8}}";
static void mdv_formula_html(const MdvDoc *d, const MdvNode *a, int block, WJBuf *o) {
    MdmTree t; const uint8_t *s = d->text.p + a->at;
    if (o->n > MDV_OUT) { vu_s(o, "<code>"); mdv_html(o, s, a->n); vu_s(o, "</code>"); return; }
    mdm_read(s, a->n, &d->own, &t); mdm_mathml(&t, block, 0, o); mdm_free(&t);
}
static void mdv_html_words(const MdvDoc *d, uint32_t x, WJBuf *o) {
    static const char *const tag[] = {[MDV_EM] = "em", [MDV_STRONG] = "strong", [MDV_STRIKE] = "del"};
    for (uint32_t k = d->node[x].first; k; k = d->node[k].next) {
        const MdvNode *a = &d->node[k]; const uint8_t *u = d->text.p + a->at2; const char to = a->kind == MDV_LINK || a->kind == MDV_PICTURE ? mdv_kind_of(u, a->n2) : 0;
        switch (a->kind) {
        case MDV_TEXT: case MDV_TAG: if (a->n) mdv_html(o, d->text.p + a->at, a->n); break;
        case MDV_SOFT: vu_s(o, "\n"); break;
        case MDV_BREAK: vu_s(o, "<br>\n"); break;
        case MDV_SPAN: vu_s(o, "<code>"); mdv_html(o, d->text.p + a->at, a->n); vu_s(o, "</code>"); break;
        case MDV_FORMULA: mdv_formula_html(d, a, a->a, o); break;
        case MDV_MARK: vu_f(o, "<sup><a href=\"#note-%u\">%u</a></sup>", a->num, a->num); break;
        case MDV_LINK:
            if (!to) { mdv_html_words(d, k, o); break; }
            vu_s(o, "<a href=\""); if (to == 'p') { vu_s(o, "#n-"); mdv_href(u + 1, a->n2 - 1, o); } else mdv_href(u, a->n2, o);
            if (a->n3) { vu_s(o, "\" title=\""); mdv_html(o, d->text.p + a->at3, a->n3); }
            vu_s(o, to == 'w' ? "\" rel=\"noreferrer noopener\">" : "\">"); mdv_html_words(d, k, o); vu_s(o, "</a>"); break;
        case MDV_PICTURE: {
            WJBuf w = {NULL, 0, 0}; mdv_said(d, k, &w);
            if (to == 'f') { vu_s(o, "<img src=\""); mdv_href(u, a->n2, o); vu_s(o, "\" alt=\""); mdv_html(o, w.p, w.n); vu_s(o, "\">"); }
            else { vu_s(o, "["); mdv_html(o, w.p, w.n); vu_s(o, w.n ? ": " : ""); mdv_html(o, u, a->n2); vu_s(o, "]"); }      /* a picture from outside is not fetched */
            free(w.p); break;
        }
        default: vu_f(o, "<%s>", tag[a->kind]); mdv_html_words(d, k, o); vu_f(o, "</%s>", tag[a->kind]);
        }
    }
}
static void mdv_html_blocks(const MdvDoc *d, uint32_t x, int tight, WJBuf *o) {
    for (uint32_t k = d->node[x].first; k; k = d->node[k].next) {
        const MdvNode *a = &d->node[k]; const uint8_t *s = d->text.p + a->at;
        switch (a->kind) {
        case MDV_PARA: vu_s(o, tight ? "" : "<p>"); mdv_html_words(d, k, o); vu_s(o, tight ? a->next ? "\n" : "" : "</p>\n"); break;
        case MDV_HEAD: { WJBuf p = {NULL, 0, 0}; mdv_place(d, a, &p); vu_f(o, "<h%u id=\"", a->a); mdv_html(o, p.p, p.n); vu_s(o, "\">"); free(p.p); mdv_html_words(d, k, o); vu_f(o, "</h%u>\n", a->a); break; }
        case MDV_QUOTE: vu_s(o, "<blockquote>\n"); mdv_html_blocks(d, k, 0, o); vu_s(o, "</blockquote>\n"); break;
        case MDV_LIST: {
            const int num = a->a == '.' || a->a == ')';
            if (num && a->num != 1) vu_f(o, "<ol start=\"%u\">\n", a->num); else vu_s(o, num ? "<ol>\n" : "<ul>\n");
            for (uint32_t i = a->first; i; i = d->node[i].next) { const int t = d->node[i].a; vu_s(o, t ? t == 2 ? "<li class=\"task\"><input type=\"checkbox\" checked disabled> " : "<li class=\"task\"><input type=\"checkbox\" disabled> " : "<li>"); mdv_html_blocks(d, i, !a->b, o); vu_s(o, "</li>\n"); }
            vu_s(o, num ? "</ol>\n" : "</ul>\n"); break;
        }
        case MDV_CODE: vu_s(o, "<pre><code>"); mdv_html(o, s, a->n); vu_s(o, "</code></pre>\n"); break;
        case MDV_HTML: vu_s(o, "<pre class=\"html\"><code>"); mdv_html(o, s, a->n); vu_s(o, "</code></pre>\n"); break;
        case MDV_RULE: vu_s(o, "<hr>\n"); break;
        case MDV_MATH: mdv_formula_html(d, a, 1, o); vu_s(o, "\n"); break;
        case MDV_TABLE:
            vu_s(o, "<table>\n");
            for (uint32_t r = a->first; r; r = d->node[r].next) {
                const char *tag = d->node[r].b ? "th" : "td";
                vu_s(o, "<tr>");
                for (uint32_t c = d->node[r].first; c; c = d->node[c].next) { if (d->node[c].a) vu_f(o, "<%s class=\"%c\">", tag, d->node[c].a); else vu_f(o, "<%s>", tag); mdv_html_words(d, c, o); vu_f(o, "</%s>", tag); }
                vu_s(o, "</tr>\n");
            }
            vu_s(o, "</table>\n"); break;
        default: break;                                               /* GONE, NOTE */
        }
    }
}
static void mdv_page(const MdvDoc *d, const char *title, WJBuf *o) {
    uint32_t *v = mdv_shown(d); WJBuf t = {NULL, 0, 0};
    if (title) vu_s(&t, title); else for (uint32_t k = d->node[0].first; k && !t.n; k = d->node[k].next) if (d->node[k].kind == MDV_HEAD) mdv_said(d, k, &t);
    vu_s(o, "<!DOCTYPE html>\n<html>\n<head>\n<meta charset=\"utf-8\">\n<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">\n<meta http-equiv=\"Content-Security-Policy\" content=\"default-src 'none'; img-src 'self' file:; style-src 'unsafe-inline'\">\n<title>");
    mdv_html(o, t.p, t.n); vu_s(o, "</title>\n<style>"); vu_s(o, mdv_style); vu_s(o, "</style>\n</head>\n<body>\n"); mdv_html_blocks(d, 0, 0, o);
    if (d->shown) { vu_s(o, "<hr>\n<ol>\n"); for (uint32_t k = 1; k <= d->shown; k++) { vu_f(o, "<li id=\"note-%u\">", k); mdv_html_blocks(d, v[k], 0, o); vu_s(o, "</li>\n"); } vu_s(o, "</ol>\n"); }
    vu_s(o, "</body>\n</html>\n"); free(v); free(t.p);
}

/* ================================================================ for a terminal */

enum { MDV_S_BOLD = 1, MDV_S_ITALIC = 2, MDV_S_LINE = 4, MDV_S_CROSS = 8, MDV_S_CODE = 16, MDV_S_LINK = 32, MDV_S_DIM = 64 };
typedef struct { const MdvDoc *d; WJBuf *o, word, lead; uint64_t wide, col, words; uint32_t style, set; int colour, gap, begun, flat; } MdvT;      /* word: what is not written yet, words: its places. lead: what stands before every line. flat: all in one line */
static void mdv_t_set(MdvT *t, WJBuf *o, uint32_t s) {
    static const char *const code[] = {";1", ";3", ";4", ";9", ";36", ";34", ";2"};
    if (!t->colour || s == t->set) return;
    vu_s(o, "\x1b[0"); for (int k = 0; k < 7; k++) if (s >> k & 1) vu_s(o, code[k]);
    vu_s(o, "m"); t->set = s;
}
static void mdv_t_line(MdvT *t) { if (!t->begun) { wjb_put(t->o, t->lead.p, t->lead.n); t->col = mdv_wide(t->lead.p, t->lead.n); t->begun = 1; } }
static void mdv_t_end(MdvT *t) { vu_s(t->o, "\n"); t->begun = t->gap = 0; t->col = 0; }
static void mdv_t_flush(MdvT *t) {                                    /* the word goes into this line, or into the next one */
    if (!t->words) { t->word.n = 0; t->set = 0; return; }
    mdv_t_set(t, &t->word, 0);                                        /* each word begins and ends its own look: a new line can come between any two */
    if (t->begun && !t->flat && t->col + (uint64_t)t->gap + t->words > t->wide && t->col > mdv_wide(t->lead.p, t->lead.n)) mdv_t_end(t);
    mdv_t_line(t);
    if (t->gap) { vu_s(t->o, " "); t->col++; t->gap = 0; }
    wjb_put(t->o, t->word.p, t->word.n); t->col += t->words; t->word.n = 0; t->words = 0;
}
static void mdv_t_put(MdvT *t, const uint8_t *p, uint64_t n, int breaks) {
    for (uint64_t k = 0; k < n;) {
        uint32_t c; const uint64_t at = k; char b[16]; k += mdv_cp(p + k, n - k, &c);
        if (breaks && (c == ' ' || c == '\t' || c == '\n')) { mdv_t_flush(t); if (t->begun) t->gap = t->col > mdv_wide(t->lead.p, t->lead.n); continue; }
        if (!t->words) { t->word.n = 0; t->set = 0; }
        mdv_t_set(t, &t->word, t->style);
        if (c < 32 || (c >= 127 && c < 160)) { mdv_put(&t->word, c < 32 ? 0x2400 + c : 0x2421); t->words++; }      /* nothing in a file moves the cursor or changes the terminal */
        else if (c == 0x061C || c == 0x200E || c == 0x200F || (c >= 0x202A && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069)) { snprintf(b, sizeof b, "<U+%04X>", c); vu_s(&t->word, b); t->words += strlen(b); }      /* they would turn the order of what follows */
        else { wjb_put(&t->word, p + at, k - at); t->words += (uint64_t)mdv_cols(c); }
    }
}
static void mdv_t_words(MdvT *t, uint32_t x) {
    const MdvDoc *d = t->d;
    for (uint32_t k = d->node[x].first; k; k = d->node[k].next) {
        const MdvNode *a = &d->node[k]; const uint32_t had = t->style; char b[24];
        switch (a->kind) {
        case MDV_TEXT: if (a->n) mdv_t_put(t, d->text.p + a->at, a->n, 1); break;
        case MDV_SOFT: mdv_t_put(t, (const uint8_t *)" ", 1, 1); break;
        case MDV_BREAK: mdv_t_flush(t); if (t->flat) t->gap = 1; else if (t->begun) mdv_t_end(t); break;
        case MDV_SPAN: t->style |= MDV_S_CODE; mdv_t_put(t, d->text.p + a->at, a->n, 1); t->style = had; break;
        case MDV_TAG: t->style |= MDV_S_DIM; mdv_t_put(t, d->text.p + a->at, a->n, 1); t->style = had; break;
        case MDV_FORMULA: { MdmTree m; WJBuf w = {NULL, 0, 0}; mdm_read(d->text.p + a->at, a->n, &d->own, &m); mdm_flat(&m, m.root, &w); mdm_free(&m); mdv_t_put(t, w.p, w.n, 1); free(w.p); break; }
        case MDV_MARK: snprintf(b, sizeof b, "[%u]", a->num); t->style |= MDV_S_DIM; mdv_t_put(t, (const uint8_t *)b, strlen(b), 0); t->style = had; break;
        case MDV_PICTURE: t->style |= MDV_S_DIM; mdv_t_put(t, (const uint8_t *)"[picture: ", 10, 1); mdv_t_words(t, k); mdv_t_put(t, (const uint8_t *)" ", 1, 1); mdv_t_put(t, d->text.p + a->at2, a->n2, 1); mdv_t_put(t, (const uint8_t *)"]", 1, 1); t->style = had; break;
        case MDV_LINK: {                                              /* where it goes is always to be seen */
            const MdvNode *f = a->first ? &d->node[a->first] : NULL; const int same = f && !f->next && f->kind == MDV_TEXT && f->n <= a->n2 && !memcmp(d->text.p + f->at, d->text.p + a->at2 + a->n2 - f->n, f->n) && (f->n == a->n2 || a->b || mdv_starts(d->text.p + a->at2, a->n2, "mailto:"));
            t->style |= MDV_S_LINE | MDV_S_LINK; mdv_t_words(t, k); t->style = had;
            if (!same) { t->style |= MDV_S_DIM; mdv_t_put(t, (const uint8_t *)" (", 2, 1); mdv_t_put(t, d->text.p + a->at2, a->n2, 1); mdv_t_put(t, (const uint8_t *)")", 1, 1); t->style = had; }
            break;
        }
        default: t->style |= a->kind == MDV_STRONG ? MDV_S_BOLD : a->kind == MDV_EM ? MDV_S_ITALIC : MDV_S_CROSS; mdv_t_words(t, k); t->style = had;
        }
    }
}
static void mdv_t_done(MdvT *t) { mdv_t_flush(t); if (t->begun) mdv_t_end(t); }
static void mdv_t_raw(MdvT *t, const uint8_t *p, uint64_t n) {        /* lines as they are */
    for (uint64_t k = 0; k < n;) {
        const uint8_t *e = (const uint8_t *)memchr(p + k, '\n', (size_t)(n - k)); const uint64_t z = e ? (uint64_t)(e - p) : n; const int flat = t->flat;
        mdv_t_line(t); vu_s(t->o, "  "); t->flat = 1; for (uint64_t i = k; i < z;) { uint64_t q = i; while (q < z && p[q] != '\t') q++; mdv_t_put(t, p + i, q - i, 0); if (q < z) { mdv_t_put(t, (const uint8_t *)"    ", 4, 0); q++; } i = q; } mdv_t_flush(t); t->flat = flat; mdv_t_end(t); k = z + 1;
    }
}
static void mdv_t_empty(MdvT *t) { uint64_t n = t->lead.n; while (n && t->lead.p[n - 1] == ' ') n--; wjb_put(t->o, t->lead.p, n); vu_s(t->o, "\n"); }
static void mdv_t_table(MdvT *t, uint32_t x) {
    const MdvDoc *d = t->d; const uint32_t cols = d->node[x].n; uint64_t rows = 0, all = 0, *w = (uint64_t *)edit_xcalloc(((size_t)cols + 1) * sizeof *w); uint32_t c; int fits = 1;
    for (uint32_t r = d->node[x].first; r; r = d->node[r].next) rows++;
    for (int turn = 0; turn < 2; turn++) {                            /* first the widths, then the lines */
        for (uint32_t r = d->node[x].first; r; r = d->node[r].next) {
            if (turn) mdv_t_line(t);
            c = 0;
            for (uint32_t k = d->node[r].first; k; k = d->node[k].next, c++) {
                WJBuf b = {NULL, 0, 0}; MdvT u; memset(&u, 0, sizeof u); u.d = d; u.o = &b; u.wide = UINT64_MAX / 2; u.flat = 1; u.colour = t->colour && turn; if (d->node[r].b) u.style = MDV_S_BOLD;
                mdv_t_words(&u, k); mdv_t_flush(&u);
                if (!turn) { if (u.col > w[c]) w[c] = u.col; }
                else {
                    const uint64_t room = fits && w[c] > u.col ? w[c] - u.col : 0, l = d->node[k].a == 'r' ? room : d->node[k].a == 'c' ? room / 2 : 0;
                    if (c) vu_s(t->o, " │ ");
                    mdm_fill(t->o, " ", l); wjb_put(t->o, b.p, b.n); if (c + 1 < cols) mdm_fill(t->o, " ", room - l);
                }
                free(b.p); free(u.word.p);
            }
            if (turn) { mdv_t_end(t); if (d->node[r].b) { mdv_t_line(t); for (c = 0; c < cols; c++) { if (c) vu_s(t->o, "─┼─"); mdm_fill(t->o, "─", fits ? w[c] : 1); } mdv_t_end(t); } }
        }
        for (c = 0; !turn && c < cols; c++) { if (w[c] > 1000) w[c] = 1000; all += w[c]; }
        if (!turn && all * rows > 16000000) fits = 0;                  /* so many blanks nobody needs */
    }
    free(w);
}
static void mdv_t_blocks(MdvT *t, uint32_t x, int tight) {
    const MdvDoc *d = t->d; int any = 0;
    for (uint32_t k = d->node[x].first; k; k = d->node[k].next) {
        const MdvNode *a = &d->node[k]; const uint64_t had = t->lead.n; const uint32_t style = t->style;
        if (a->kind == MDV_GONE || a->kind == MDV_NOTE) continue;
        if (any++ && !tight) mdv_t_empty(t);
        switch (a->kind) {
        case MDV_PARA: mdv_t_words(t, k); mdv_t_done(t); break;
        case MDV_HEAD: t->style |= MDV_S_BOLD | (a->a < 3 ? MDV_S_LINE : 0); if (!t->colour) { char h[8] = "######"; h[a->a] = 0; mdv_t_put(t, (const uint8_t *)h, a->a, 0); mdv_t_put(t, (const uint8_t *)" ", 1, 1); } mdv_t_words(t, k); t->style = style; mdv_t_done(t); break;
        case MDV_QUOTE: vu_s(&t->lead, "│ "); mdv_t_blocks(t, k, 0); t->lead.n = had; break;
        case MDV_LIST: {
            uint64_t no = a->num;
            for (uint32_t i = a->first; i; i = d->node[i].next, no++) {
                char b[40]; const int done = d->node[i].a; const char *box = done == 2 ? "[x] " : done ? "[ ] " : "";
                if (a->a == '.' || a->a == ')') snprintf(b, sizeof b, "%llu%c %s", VU_U(no), a->a, box); else snprintf(b, sizeof b, "• %s", box);
                if (i != a->first && a->b) mdv_t_empty(t);
                mdv_t_line(t); vu_s(t->o, b); const uint64_t in = mdv_wide((const uint8_t *)b, strlen(b)); mdm_fill(&t->lead, " ", in); t->col += in;
                mdv_t_blocks(t, i, !a->b); if (t->begun) mdv_t_end(t);
                t->lead.n = had;
            }
            break;
        }
        case MDV_CODE: t->style |= MDV_S_CODE; mdv_t_raw(t, d->text.p + a->at, a->n); t->style = style; break;
        case MDV_HTML: t->style |= MDV_S_DIM; mdv_t_raw(t, d->text.p + a->at, a->n); t->style = style; break;
        case MDV_RULE: mdv_t_line(t); mdm_fill(t->o, "─", t->wide > t->col ? t->wide - t->col < 1000 ? t->wide - t->col : 1000 : 1); mdv_t_end(t); break;
        case MDV_MATH: { MdmTree m; WJBuf w = {NULL, 0, 0}; mdm_read(d->text.p + a->at, a->n, &d->own, &m); mdm_lines(&m, t->wide > 2 ? t->wide - 2 : 0, &w); mdm_free(&m); mdv_t_raw(t, w.p, w.n); free(w.p); break; }
        case MDV_TABLE: mdv_t_table(t, k); break;
        default: break;
        }
    }
}
static void mdv_show(const MdvDoc *d, uint32_t wide, int colour, WJBuf *o) {
    MdvT t; uint32_t *v = mdv_shown(d); char b[32];
    memset(&t, 0, sizeof t); t.d = d; t.o = o; t.wide = wide < 20 ? 20 : wide; t.colour = colour;
    mdv_t_blocks(&t, 0, 0);
    if (d->shown) { mdv_t_empty(&t); mdm_fill(o, "─", 10); vu_s(o, "\n"); }
    for (uint32_t k = 1; k <= d->shown; k++) { snprintf(b, sizeof b, "[%u] ", k); mdv_t_line(&t); vu_s(o, b); t.col += strlen(b); t.lead.n = 0; mdm_fill(&t.lead, " ", strlen(b)); mdv_t_blocks(&t, v[k], 0); if (t.begun) mdv_t_end(&t); t.lead.n = 0; }
    free(v); free(t.word.p); free(t.lead.p);
}
