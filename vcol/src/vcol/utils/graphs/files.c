/* utils/graphs/files.c: trees and graphs from the files of other programs, and back into them. Everything meets in the middle form of text.c (NjTree, NjGraph): a parser fills it, a printer
 * reads it, and none of them knows the layout. The files are data from others: no parser calls itself, counts that a file states are compared and never allocated, nothing is loaded from an
 * address, nothing is run. Part of vcol.c, after text.c.
 *   GraphML            primer of graphml.graphdrawing.org (2001 .. 2023), read 2026-12-24
 *   node-link JSON     networkx.readwrite.json_graph.node_link (main, 2026-12-24)
 *   Matrix Market      math.nist.gov/MatrixMarket/formats.html
 *   Newick             G. Olsen's grammar of 1990 and J. Felsenstein's page; NEXUS: its TREES block
 *   DOT                graphviz.org/doc/info/lang.html, only written */

typedef struct { const uint8_t *s; uint64_t n; const W5FileOpt *o; NjGraph g; NjTree t; NjInner about; NjPart row; WJBuf notes; uint64_t lost; char *err; size_t errlen; uint8_t *was; int hyper; WJBuf blob; uint64_t *blob_ends, nblob, capblob, blobs; uint8_t *blob_is; } NjFile;      /* row: data of the graph itself, one row for each; was: the directions before nf_unmix and nf_unwide; hyper: its edges are to have members */

/* what the other format has no place for: said, or with strict an error */
static int nf_note(NjFile *f, const char *fmt, ...) {
    char t[600];
    va_list v; va_start(v, fmt); vsnprintf(t, sizeof t, fmt, v); va_end(v);
    if (f->o->strict) return edit_fail(f->err, f->errlen, "%s", t);
    if (f->notes.n < 1 << 16) { wjb_put(&f->notes, t, strlen(t)); wjb_put(&f->notes, "\n", 1); }
    return 0;
}
#define NF_NO(...) return edit_fail(f->err, f->errlen, __VA_ARGS__)
static const char *nf_or(const char *a, const char *b) { return a && *a ? a : b; }
static int nf_is(const uint8_t *s, uint64_t n, const char *w) { return n == strlen(w) && !memcmp(s, w, n); }
static int nf_like(const uint8_t *s, uint64_t n, const char *w) { if (n != strlen(w)) return 0; for (uint64_t k = 0; k < n; k++) if ((s[k] >= 'A' && s[k] <= 'Z' ? s[k] + 32 : s[k]) != (uint8_t)w[k]) return 0; return 1; }
static char *nf_dup(const void *s, uint64_t n) { char *o = (char *)edit_xmalloc(n + 1); if (n) memcpy(o, s, n); o[n] = 0; return o; }
static int nf_space(uint8_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
static void nf_trim(const uint8_t **s, uint64_t *n) { while (*n && nf_space(**s)) { ++*s; --*n; } while (*n && nf_space((*s)[*n - 1])) --*n; }
static uint32_t nf_col(NjPart *p, const char *name) { return nj_named(p, name, strlen(name)); }
static void nf_text(NjPart *p, const char *name, const void *s, uint64_t n) { nj_set(p, nf_col(p, name), p->rows - 1, WJ_STR, 0, s, n); }
/* a whole number: 1, and as large as it wants to be. Its digits as JSON writes them in t when it is larger than 64 bits with a sign */
static int nf_whole(const uint8_t *s, uint64_t n, int64_t *v, WJBuf *t) {
    uint64_t k = n && (*s == '-' || *s == '+'), m = 0; const int neg = n && *s == '-';
    int over = 0;
    if (k == n) return 0;
    for (uint64_t q = k; q < n; q++) if (s[q] < '0' || s[q] > '9') return 0;
    while (k + 1 < n && s[k] == '0') k++;
    for (uint64_t q = k; q < n && !over; q++) { if (m > (UINT64_MAX - 9) / 10) over = 1; else m = m * 10 + (uint64_t)(s[q] - '0'); }
    t->n = 0;
    if (!over && (neg ? m <= 1ull << 63 : m < 1ull << 63)) { *v = neg ? (int64_t)(0 - m) : (int64_t)m; return 1; }
    if (neg) wjb_put(t, "-", 1);
    wjb_put(t, s + k, n - k);
    return 2;
}
static int nf_real(const uint8_t *s, uint64_t n, double *v) {
    char t[400], *e;
    static const char *const word[] = {"nan", "inf", "+inf", "-inf", "infinity", "+infinity", "-infinity"};
    for (int k = 0; k < 7; k++) if (nf_like(s, n, word[k])) { *v = k ? word[k][0] == '-' ? -INFINITY : INFINITY : NAN; return 1; }
    if (!n || n >= sizeof t) return 0;
    for (uint64_t k = 0; k < n; k++) if (!((s[k] >= '0' && s[k] <= '9') || s[k] == '.' || s[k] == 'e' || s[k] == 'E' || s[k] == '+' || s[k] == '-')) return 0;
    memcpy(t, s, n); t[n] = 0;
    *v = strtod(t, &e);
    return e == t + n;
}
/* a text of this type -> the cell of the last row. 'b' boolean, 'i' whole number, 'f' number, 'j' JSON, 'q' JSON of a text, 's' text. -1: it is none */
static int nf_put(NjPart *p, uint32_t k, uint64_t row, char type, const uint8_t *s, uint64_t n, WJBuf *tmp) {
    int64_t v = 0; double d; uint64_t a = 0;
    if (type == 's') { nj_set(p, k, row, WJ_STR, 0, s, n); return 0; }
    if (type == 'j' || type == 'q') {
        WJDoc doc; wj_init(&doc);
        const int64_t x = wj_parse(&doc, s, n);
        const int bad = x < 0 || (type == 'q' && doc.node[x].t != WJ_STR);
        if (!bad) {
            const WJNode *q = &doc.node[x];
            if (q->t == WJ_INT) memcpy(&a, &q->v.i, 8); else if (q->t == WJ_FLOAT) memcpy(&a, &q->v.f, 8);
            if (q->t == WJ_STR || q->t == WJ_BIG) nj_set(p, k, row, q->t, 0, doc.text + q->v.s.a, q->v.s.b);
            else if (q->t == WJ_ARR || q->t == WJ_OBJ) { tmp->n = 0; wj_dump(&doc, (uint64_t)x, 1, tmp); nj_set(p, k, row, WJ_OBJ, 0, tmp->p, tmp->n); }
            else nj_set(p, k, row, q->t, a, NULL, 0);
        }
        wj_free(&doc);
        return bad ? -1 : 0;
    }
    nf_trim(&s, &n);
    if (type == 'b') { const int y = nf_like(s, n, "true") || nf_is(s, n, "1"); if (!y && !nf_like(s, n, "false") && !nf_is(s, n, "0")) return -1; nj_set(p, k, row, y ? WJ_TRUE : WJ_FALSE, 0, NULL, 0); return 0; }
    if (type == 'i') { const int w = nf_whole(s, n, &v, tmp); if (!w) return -1; if (w == 1) nj_set(p, k, row, WJ_INT, (uint64_t)v, NULL, 0); else nj_set(p, k, row, WJ_BIG, 0, tmp->p, tmp->n); return 0; }
    if (!nf_real(s, n, &d)) return -1;
    memcpy(&a, &d, 8);
    nj_set(p, k, row, WJ_FLOAT, a, NULL, 0);
    return 0;
}
/* the cell as text: numbers, true and false as they are, a text without quotation marks, JSON as JSON */
static void nf_cell(const NjPart *p, NjCell e, WJBuf *o) { if (e.t == WJ_STR) wjb_put(o, p->text.p + e.a, e.b); else nj_json(p, e, o); }
static void nf_s(WJBuf *o, const char *s) { wjb_put(o, s, strlen(s)); }
static void nf_u(WJBuf *o, uint64_t v) { char t[24]; const int l = snprintf(t, sizeof t, "%llu", (unsigned long long)v); wjb_put(o, t, (uint64_t)l); }

/* ---------------------------------------------------------------- XML: a small reader. No document types, no entities but the five and numbers of characters */

enum { X_BAD = -1, X_END, X_OPEN, X_CLOSE, X_TEXT };
typedef struct { const uint8_t *name; uint64_t nl, a, b; } XAttr;      /* its value: b bytes at a in val */
typedef struct { const uint8_t *s; uint64_t n, at, from; const uint8_t *name; uint64_t nl; XAttr attr[64]; uint32_t nattr; int empty, rooted; WJBuf val; uint64_t *open, depth, cap; char *err; size_t errlen; } Xml;     /* open: place and length of the names that are not closed */
static int xml_bad(Xml *x, const char *what) {
    uint64_t line = 1;
    for (uint64_t k = 0; k < x->from && k < x->n; k++) line += x->s[k] == '\n';
    return edit_fail(x->err, x->errlen, "XML, line %llu: %s", (unsigned long long)line, what);
}
static int xml_name(uint8_t c, int first) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == ':' || c >= 0x80 || (!first && ((c >= '0' && c <= '9') || c == '-' || c == '.')); }
static int xml_char(uint64_t c) { return c == 9 || c == 10 || c == 13 || (c >= 0x20 && c < 0xD800) || (c >= 0xE000 && c < 0xFFFE) || (c >= 0x10000 && c < 0x110000); }
/* text between a and b with its references -> val. attr: spacing becomes blanks */
static int xml_value(Xml *x, uint64_t a, uint64_t b, int attr) {
    static const struct { const char *name; char c; } five[] = {{"lt", '<'}, {"gt", '>'}, {"amp", '&'}, {"quot", '"'}, {"apos", '\''}};
    while (a < b) {
        uint64_t q = a;
        while (q < b && x->s[q] != '&' && x->s[q] != '\r' && x->s[q] >= 0x20) q++;
        wjb_put(&x->val, x->s + a, q - a);
        if ((a = q) == b) break;
        const uint8_t c = x->s[a];
        if (c != '&') {
            if (c != '\r' && c != '\n' && c != '\t') return xml_bad(x, "a control character");
            if (c == '\r' && a + 1 < b && x->s[a + 1] == '\n') a++;    /* ends of lines are one character */
            wjb_put(&x->val, attr ? " " : c == '\t' ? "\t" : "\n", 1);
            a++;
            continue;
        }
        q = ++a;
        while (q < b && q - a < 12 && x->s[q] != ';') q++;
        if (q >= b || x->s[q] != ';') return xml_bad(x, "an & that is no reference");
        const uint64_t l = q - a;
        int k = 0;
        if (l > 1 && x->s[a] == '#') {
            const int hex = x->s[a + 1] == 'x';
            uint64_t v = 0;
            if (l == 1 + (uint64_t)hex) return xml_bad(x, "a reference without a number");
            for (uint64_t z = a + 1 + (uint64_t)hex; z < q; z++) {
                const uint8_t h = x->s[z];
                const int y = h >= '0' && h <= '9' ? h - '0' : hex && h >= 'a' && h <= 'f' ? h - 'a' + 10 : hex && h >= 'A' && h <= 'F' ? h - 'A' + 10 : -1;
                if (y < 0) return xml_bad(x, "a reference without a number");
                v = v * (hex ? 16 : 10) + (uint64_t)y;
            }
            if (!xml_char(v)) return xml_bad(x, "a reference to no character of XML");
            WJDoc d; wj_init(&d); utf8_put(&d, (uint32_t)v); wjb_put(&x->val, d.text, d.ntext); wj_free(&d);
        } else {
            while (k < 5 && !nf_is(x->s + a, l, five[k].name)) k++;
            if (k == 5) return xml_bad(x, "an entity that XML does not have by itself: files that define their own are not read");
            wjb_put(&x->val, &five[k].c, 1);
        }
        a = q + 1;
    }
    return 0;
}
static const uint8_t *xml_find(const Xml *x, uint64_t from, const char *w) { return from < x->n ? (const uint8_t *)v9_memmem(x->s + from, x->n - from, w, strlen(w)) : NULL; }
/* the next piece. X_TEXT: in val; X_OPEN: name and attr, then X_CLOSE comes also for <a/>. from .. at: where it stands */
static int xml_next(Xml *x) {
    for (;;) {
        x->val.n = 0; x->nattr = 0; x->from = x->at;
        if (x->empty) { x->empty = 0; x->depth--; return X_CLOSE; }
        if (x->at == x->n) {
            if (x->depth) return xml_bad(x, "it ends inside an element");
            return x->rooted ? X_END : xml_bad(x, "there is no element");
        }
        if (x->s[x->at] != '<') {
            const uint8_t *e = (const uint8_t *)memchr(x->s + x->at, '<', x->n - x->at);
            const uint64_t end = e ? (uint64_t)(e - x->s) : x->n;
            if (xml_value(x, x->at, end, 0)) return X_BAD;
            x->at = end;
            if (x->depth) return X_TEXT;
            for (uint64_t k = 0; k < x->val.n; k++) if (!nf_space(x->val.p[k])) return xml_bad(x, "text outside of the elements");
            continue;
        }
        const uint8_t *p = x->s + x->at; const uint64_t left = x->n - x->at;
        const uint8_t *e;
        if (left >= 4 && !memcmp(p, "<!--", 4)) { if (!(e = xml_find(x, x->at + 4, "-->"))) return xml_bad(x, "a comment without an end"); x->at = (uint64_t)(e - x->s) + 3; continue; }
        if (left >= 2 && p[1] == '?') { if (!(e = xml_find(x, x->at + 2, "?>"))) return xml_bad(x, "an instruction without an end"); x->at = (uint64_t)(e - x->s) + 2; continue; }
        if (left >= 9 && !memcmp(p, "<![CDATA[", 9)) {
            if (!x->depth || !(e = xml_find(x, x->at + 9, "]]>"))) return xml_bad(x, "a CDATA without an end, or outside of the elements");
            wjb_put(&x->val, p + 9, (uint64_t)(e - p) - 9); x->at = (uint64_t)(e - x->s) + 3;
            return X_TEXT;
        }
        if (left >= 9 && !memcmp(p, "<!DOCTYPE", 9)) {                   /* its name only: what it points to is never fetched, and definitions inside are not read */
            uint64_t q = x->at + 9;
            while (q < x->n && x->s[q] != '>' && x->s[q] != '[') q++;
            if (x->rooted || q == x->n || x->s[q] == '[') return xml_bad(x, "a document type with definitions of its own: such files are not read");
            x->at = q + 1;
            continue;
        }
        uint64_t q = x->at + 1;
        const int close = q < x->n && x->s[q] == '/';
        q += (uint64_t)close;
        const uint64_t name = q;
        if (q < x->n && xml_name(x->s[q], 1)) while (q < x->n && xml_name(x->s[q], 0)) q++;
        if (q == name) return xml_bad(x, "a < that begins no element");
        x->name = x->s + name; x->nl = q - name;
        if (close) {
            while (q < x->n && nf_space(x->s[q])) q++;
            if (q == x->n || x->s[q] != '>') return xml_bad(x, "an end tag without its end");
            if (!x->depth || x->open[2 * x->depth - 1] != x->nl || memcmp(x->s + x->open[2 * x->depth - 2], x->name, x->nl)) return xml_bad(x, "an end tag for another element");
            x->at = q + 1; x->depth--;
            return X_CLOSE;
        }
        if (!x->depth && x->rooted) return xml_bad(x, "a second element beside the first");
        for (;;) {
            const uint64_t was = q;
            while (q < x->n && nf_space(x->s[q])) q++;
            if (q == x->n) return xml_bad(x, "a tag without its end");
            if (x->s[q] == '>') { q++; break; }
            if (x->s[q] == '/') { if (q + 1 == x->n || x->s[q + 1] != '>') return xml_bad(x, "a tag without its end"); q += 2; x->empty = 1; break; }
            if (q == was || !xml_name(x->s[q], 1)) return xml_bad(x, "a tag with something that is no attribute");
            if (x->nattr == 64) return xml_bad(x, "more than 64 attributes");
            XAttr *t = &x->attr[x->nattr];
            t->name = x->s + q;
            while (q < x->n && xml_name(x->s[q], 0)) q++;
            t->nl = (uint64_t)(x->s + q - t->name);
            for (uint32_t z = 0; z < x->nattr; z++) if (x->attr[z].nl == t->nl && !memcmp(x->attr[z].name, t->name, t->nl)) return xml_bad(x, "an attribute twice");
            while (q < x->n && nf_space(x->s[q])) q++;
            if (q == x->n || x->s[q] != '=') return xml_bad(x, "an attribute without a value");
            q++;
            while (q < x->n && nf_space(x->s[q])) q++;
            if (q == x->n || (x->s[q] != '"' && x->s[q] != '\'')) return xml_bad(x, "an attribute without quotation marks");
            const uint8_t *end = (const uint8_t *)memchr(x->s + q + 1, x->s[q], x->n - q - 1);
            if (!end || memchr(x->s + q + 1, '<', (size_t)(end - (x->s + q + 1)))) return xml_bad(x, "an attribute without its end");
            t->a = x->val.n;
            if (xml_value(x, q + 1, (uint64_t)(end - x->s), 1)) return X_BAD;
            t->b = x->val.n - t->a; x->nattr++;
            q = (uint64_t)(end - x->s) + 1;
        }
        if (x->depth >= 100000) return xml_bad(x, "nested deeper than 100,000");
        if (x->depth == x->cap) { x->cap = x->cap * 2 + 32; x->open = (uint64_t *)nj_grow(x->open, x->cap * 16); }
        x->open[2 * x->depth] = name; x->open[2 * x->depth++ + 1] = x->nl;
        x->rooted = 1; x->at = q;
        return X_OPEN;
    }
}
/* names without the short name of their namespace */
static int xml_is(const Xml *x, const char *w) { const uint8_t *c = (const uint8_t *)memchr(x->name, ':', x->nl); const uint64_t s = c ? (uint64_t)(c + 1 - x->name) : 0; return nf_is(x->name + s, x->nl - s, w); }
static const XAttr *xml_attr(const Xml *x, const char *w) { for (uint32_t k = 0; k < x->nattr; k++) if (nf_is(x->attr[k].name, x->attr[k].nl, w)) return &x->attr[k]; return NULL; }
/* the text as UTF-8 without a mark at its start; other codings than UTF-8 and Latin-1 are refused */
static int xml_utf8(const uint8_t **s, uint64_t *n, WJBuf *own, char *err, size_t errlen) {
    if (*n >= 3 && !memcmp(*s, "\xEF\xBB\xBF", 3)) { *s += 3; *n -= 3; }
    const uint8_t *e = *n >= 5 && !memcmp(*s, "<?xml", 5) ? (const uint8_t *)v9_memmem(*s, *n < 400 ? *n : 400, "?>", 2) : NULL, *c = e ? (const uint8_t *)v9_memmem(*s, (size_t)(e - *s), "encoding", 8) : NULL;
    if (c) {
        for (c += 8; c < e && (nf_space(*c) || *c == '=' || *c == '"' || *c == '\''); c++) {}
        const uint8_t *z = c;
        while (z < e && *z != '"' && *z != '\'') z++;
        const uint64_t l = (uint64_t)(z - c);
        if (nf_like(c, l, "iso-8859-1") || nf_like(c, l, "latin1")) {
            for (uint64_t k = 0; k < *n; k++) { const uint8_t b = (*s)[k]; if (b < 0x80) wjb_put(own, &b, 1); else { const uint8_t two[2] = {(uint8_t)(0xC0 | b >> 6), (uint8_t)(0x80 | (b & 63))}; wjb_put(own, two, 2); } }
            *s = own->p; *n = own->n;
        } else if (!nf_like(c, l, "utf-8") && !nf_like(c, l, "utf8") && !nf_like(c, l, "us-ascii") && !nf_like(c, l, "ascii")) return edit_fail(err, errlen, "XML in the coding %.*s: only UTF-8 and ISO-8859-1 are read", (int)(l > 40 ? 40 : l), c);
    }
    return wj_utf8(*s, *n) ? 0 : edit_fail(err, errlen, "the text is not UTF-8");
}
static void xml_put(const uint8_t *s, uint64_t n, int attr, WJBuf *o) {
    for (uint64_t k = 0; k < n; k++) {
        const uint8_t c = s[k];
        const char *w = c == '<' ? "&lt;" : c == '>' ? "&gt;" : c == '&' ? "&amp;" : c == '\r' ? "&#13;" : attr && c == '"' ? "&quot;" : attr && c == '\n' ? "&#10;" : attr && c == '\t' ? "&#9;" : NULL;
        if (w) nf_s(o, w); else wjb_put(o, &c, 1);
    }
}
static int xml_can(const uint8_t *s, uint64_t n) {                      /* are these all characters of XML? */
    if (!wj_utf8(s, n)) return 0;
    for (uint64_t k = 0; k < n; k++) if ((s[k] < 0x20 && s[k] != 9 && s[k] != 10 && s[k] != 13) || (s[k] == 0xEF && s[k + 1] == 0xBF && s[k + 2] >= 0xBE)) return 0;
    return 1;
}

/* ---------------------------------------------------------------- GraphML */

typedef struct { char *id; int part; char type; uint32_t col; char *name, *dflt; uint64_t dlen; int has, raw; } GmKey;     /* part 0 .. 2 as in NjGraph, 3 the graph itself, 4 all of them: col is only for 0 .. 3 */
typedef struct { int what, part; uint64_t row; uint64_t edge0, node0; int way, mixed; int64_t base; } GmAt;           /* an element that is open */
enum { GM_FILE, GM_GRAPH, GM_NODE, GM_EDGE, GM_MEMBER };
typedef struct { NjFile *f; Xml x; GmKey *key; uint32_t nkey; GmAt *at; uint64_t depth, cap; WJBuf t, raw, ns; W5Map keys; } Gm;
static NjPart *gm_part(NjFile *f, int part) { return part == 3 ? &f->row : &f->g.p[part]; }
static void gm_name(NjPart *p, const GmKey *k, char type, const char *as, uint32_t *col) {
    *col = as ? nf_col(p, as) : nj_named(p, k->name, strlen(k->name));
    if (type && !p->f[*col].type[0]) { const char *t = type == 'j' ? "json" : type == 's' || type == 'q' ? "text" : ""; memcpy(p->f[*col].type, t, strlen(t) + 1); }
}
static int gm_text(Gm *g, const XAttr *a, char **to) { *to = nf_dup(g->x.val.p + a->a, a->b); return memchr(*to, 0, a->b) ? xml_bad(&g->x, "a name with a zero") : 0; }
/* the elements below are read to their end: text, or with elements inside the piece of XML itself */
static int gm_content(Gm *g, int *raw) {
    Xml *x = &g->x;
    const uint64_t depth = x->depth, from = x->at; const int empty = x->empty;
    g->t.n = 0; *raw = 0;
    for (;;) {
        const int e = xml_next(x);
        if (e < 0) return -1;
        if (e == X_TEXT) wjb_put(&g->t, x->val.p, x->val.n);
        if (e == X_OPEN) *raw = 1;
        if (e == X_CLOSE && x->depth < depth) break;
    }
    if (*raw && !empty) { g->t.n = 0; wjb_put(&g->t, x->s + from, x->from - from); }
    return 0;
}
static int gm_key(Gm *g) {
    static const struct { const char *name; char type; const char *w5; } types[] = {{"boolean", 'b', "bool"}, {"int", 'i', "i32"}, {"long", 'i', "i64"}, {"float", 'f', "f32"}, {"double", 'f', "f64"}, {"string", 's', "text"}};
    static const char *const own[] = {"bool", "i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64", "f32", "f64", "text", "json", "string"}; static const char ot[] = "biiiiiiiiffsjq";
    static const char *const dom[] = {"node", "edge", "endpoint", "graph", "all"}, *const plain[] = {"port", "hyperedge", "graphml"};
    Xml *x = &g->x;
    const XAttr *id = xml_attr(x, "id"), *fr = xml_attr(x, "for"), *nm = xml_attr(x, "attr.name"), *ty = xml_attr(x, "attr.type"), *vt = xml_attr(x, "vcol:type"), *as = xml_attr(x, "vcol:as");
    GmKey k = {.part = 4, .type = 's'}; const char *w5 = "";
    if (!id) return xml_bad(x, "a key without an id");
    if (fr) { int z = 0; while (z < 5 && !nf_is(x->val.p + fr->a, fr->b, dom[z])) z++; for (int q = 0; q < 3 && z == 5; q++) if (nf_is(x->val.p + fr->a, fr->b, plain[q])) z = q == 0 ? 6 : q == 1 ? 1 : 3; if (z == 5) return xml_bad(x, "a key for something that GraphML does not have"); k.part = z; }
    if (ty) { int z = 0; while (z < 6 && !nf_is(x->val.p + ty->a, ty->b, types[z].name)) z++; if (z == 6) return xml_bad(x, "a key with a type that is none of boolean, int, long, float, double, string"); k.type = types[z].type; w5 = types[z].w5; }
    if (vt) { int z = 0; while (z < 14 && !nf_is(x->val.p + vt->a, vt->b, own[z])) z++; if (z == 14) return xml_bad(x, "a key with a vcol:type that is none"); k.type = ot[z]; w5 = z == 13 ? "text" : own[z]; }
    if (gm_text(g, id, &k.id)) { free(k.id); return -1; }
    if (nm ? gm_text(g, nm, &k.name) : gm_text(g, id, &k.name)) { free(k.id); free(k.name); return -1; }
    int added = 0;
    w5map_put(&g->keys, (const uint8_t *)k.id, id->b, &added);
    g->key = (GmKey *)nj_grow(g->key, (g->nkey + 1ull) * sizeof *g->key);
    g->key[g->nkey++] = k;
    if (!added) return xml_bad(x, "two keys with one id");
    if (k.part < 4) {                                                   /* the column is there also when nobody has a value */
        NjPart *p = gm_part(g->f, k.part);
        const uint32_t was = p->n;
        GmKey *q = &g->key[g->nkey - 1];
        gm_name(p, q, 0, as && nf_is(x->val.p + as->a, as->b, "kind") ? "\1kind" : NULL, &q->col);
        if (q->col < was) return xml_bad(x, "two keys with one name for the same elements");
        memcpy(p->f[q->col].type, w5, strlen(w5) + 1);
    }
    for (;;) {
        const int e = xml_next(x);
        int raw;
        if (e < 0) return -1;
        if (e == X_CLOSE) return 0;
        if (e != X_OPEN) continue;
        const int d = xml_is(x, "default");
        if (gm_content(g, &raw)) return -1;
        if (!d) { if (nf_note(g->f, "the description of key '%s' is left out", k.id)) return -1; continue; }
        GmKey *q = &g->key[g->nkey - 1];
        if (raw || q->has) return xml_bad(x, "a default with elements, or a second one");
        q->has = 1; q->dflt = nf_dup(g->t.p, g->t.n); q->dlen = g->t.n;
        if (q->part == 4 && k.type != 's') return xml_bad(x, "a default for all kinds of elements has to be a text");
    }
}
static int gm_data(Gm *g, int part, uint64_t row) {
    Xml *x = &g->x;
    const XAttr *a = xml_attr(x, "key");
    if (!a) return xml_bad(x, "data without a key");
    const int64_t k = w5map_get(&g->keys, x->val.p + a->a, a->b);
    if (k < 0) return xml_bad(x, "data with a key that is not defined before it");
    GmKey *q = &g->key[k];
    int raw;
    if (gm_content(g, &raw)) return -1;
    NjPart *p = gm_part(g->f, part);
    uint32_t col = q->col;
    if (q->part != part) {
        if (q->part != 4) return xml_bad(x, "data with the key of other elements");
        gm_name(p, q, q->type, NULL, &col);
    }
    if (raw) {                                                          /* a piece of XML, for example of yEd: kept as text in a field of its own */
        WJBuf n = {0};
        nf_s(&n, "xml:"); nf_s(&n, q->name);
        col = nj_named(p, n.p, n.n);
        free(n.p);
    }
    if (nj_at(&p->f[col], row).t != WJ_NULL) return xml_bad(x, "data twice for one element");
    if (nf_put(p, col, row, raw ? 's' : q->type, g->t.p, g->t.n, &g->raw)) return xml_bad(x, "data that are not of the type of their key");
    return 0;
}
/* ports: [{"name": .., "ports": [..]}] as JSON */
static int gm_port(Gm *g, WJBuf *o) {
    Xml *x = &g->x;
    const uint64_t depth = x->depth;
    int e = X_OPEN;
    for (;;) {
        if (e < 0) return -1;
        if (e == X_OPEN) {
            const XAttr *a = xml_attr(x, "name");
            if (!xml_is(x, "port") || !a) return xml_bad(x, "a port without a name, or with something else than ports inside");
            if (o->n && (o->p[o->n - 1] == '}')) nf_s(o, ",");
            else if (o->n && o->p[o->n - 1] != '[') nf_s(o, ",\"ports\":[");
            nf_s(o, "{\"name\":"); wj_quote(x->val.p + a->a, a->b, 1, o);
        }
        if (e == X_TEXT) for (uint64_t k = 0; k < x->val.n; k++) if (!nf_space(x->val.p[k])) return xml_bad(x, "text in a port");
        if (e == X_CLOSE) { if (o->p[o->n - 1] == '}') nf_s(o, "]"); nf_s(o, "}"); if (x->depth < depth) return 0; }
        e = xml_next(x);
    }
}
static int gm_end(const XAttr *a, Gm *g, NjPart *p, const char *name) {
    if (!a) return 0;
    nj_set(p, nf_col(p, name), p->rows - 1, WJ_STR, 0, g->x.val.p + a->a, a->b);
    return 0;
}
/* numbers that stand for ids of another type: the exporter said so. All cells of the column from row a */
static int gm_numbers(NjPart *p, const char *name, uint64_t a, const char *cut) {
    WJBuf t = {0}, k = {0};
    int bad = 0;
    NjCol *c = nj_find(p, name);
    for (uint64_t r = a; c && r < c->n && !bad; r++) {
        const NjCell e = c->c[r];
        int64_t v;
        if (e.t != WJ_STR || e.b < strlen(cut) || memcmp(p->text.p + e.a, cut, strlen(cut))) { bad = e.t != WJ_NULL; continue; }
        k.n = 0; wjb_put(&k, p->text.p + e.a + strlen(cut), e.b - strlen(cut));
        const int w = nf_whole(k.p, k.n, &v, &t);
        if (w == 1) c->c[r] = (NjCell){WJ_INT, (uint64_t)v, 0};
        else if (w == 2) { c->c[r] = (NjCell){WJ_BIG, p->text.n, t.n}; wjb_put(&p->text, t.p, t.n); }
        else bad = 1;
    }
    if (c) { c->kinds = 0; for (uint64_t r = 0; r < c->n; r++) if (c->c[r].t != WJ_NULL) c->kinds |= 1u << c->c[r].t; }
    free(t.p); free(k.p);
    return bad;
}
static int gm_cut(NjPart *p, const char *name, uint64_t a, const char *cut) {
    NjCol *c = nj_find(p, name);
    const size_t l = strlen(cut);
    for (uint64_t r = a; c && r < c->n; r++) { NjCell *e = &c->c[r]; if (e->t == WJ_NULL) continue; if (e->t != WJ_STR || e->b < l || memcmp(p->text.p + e->a, cut, l)) return -1; e->a += l; e->b -= l; }
    return 0;
}
static int graphml_in(NjFile *f) {
    Gm g; memset(&g, 0, sizeof g); g.f = f; g.x.s = f->s; g.x.n = f->n; g.x.err = f->err; g.x.errlen = f->errlen; w5map_init(&g.keys);
    WJBuf own = {0};
    Xml *x = &g.x;
    int rc = -1;
    char ids = 0, eids = 0, cut[40] = "";
    uint64_t row0[3] = {0, 0, 0};
    for (int z = 0; z < 3; z++) f->g.p[z].marked = 1;
    if (xml_utf8(&x->s, &x->n, &own, f->err, f->errlen)) goto out;
    const int wide = v9_memmem(x->s, x->n, "<hyperedge", 10) || v9_memmem(x->s, x->n, ":hyperedge", 10) || v9_memmem(x->s, x->n, " vcol:hyper=\"true\"", 18);
    f->g.wide = wide;
    NjPart *V = &f->g.p[0], *E = &f->g.p[1], *M = &f->g.p[2];
#define GM_BAD(what) do { xml_bad(x, what); goto out; } while (0)
    for (;;) {
        const int e = xml_next(x);
        if (e < 0) goto out;
        if (e == X_END) break;
        GmAt *top = g.depth ? &g.at[g.depth - 1] : NULL;
        if (e == X_TEXT) { for (uint64_t k = 0; k < x->val.n; k++) if (!nf_space(x->val.p[k])) GM_BAD("text where GraphML has none"); continue; }
        if (e == X_CLOSE) {
            if (top->what == GM_EDGE && wide) {
                nj_edge_done(&f->g.inner);
            }
            if (top->what == GM_GRAPH && g.depth == 2) {               /* the outer graph is complete */
                char pre[42];
                snprintf(pre, sizeof pre, "%s%s", cut, ids == 'n' ? "n" : "");
                if (ids && (gm_numbers(V, "id", row0[0], pre) || gm_numbers(E, "source", row0[1], pre) || gm_numbers(E, "target", row0[1], pre) || gm_numbers(M, "node", row0[2], pre))) GM_BAD("ids that are not the numbers they should be");
                if (!ids && cut[0] && (gm_cut(V, "id", row0[0], cut) || gm_cut(E, "source", row0[1], cut) || gm_cut(E, "target", row0[1], cut) || gm_cut(M, "node", row0[2], cut))) GM_BAD("ids without the beginning they should have");
                if (ids == 'n') { NjCol *c = nj_find(V, "id"); for (uint64_t r = row0[0]; c && r < c->n; r++) { if (c->c[r].t != WJ_INT || c->c[r].a != r - row0[0]) GM_BAD("ids that are not the numbers of the nodes"); c->c[r] = (NjCell){WJ_NULL, 0, 0}; } if (c) { c->kinds = 0; for (uint64_t r = 0; r < c->n; r++) if (c->c[r].t != WJ_NULL) c->kinds |= 1u << c->c[r].t; } }
                if (cut[0] && gm_cut(E, "id", row0[1], cut)) GM_BAD("ids without the beginning they should have");
                if (eids && gm_numbers(E, "id", row0[1], "")) GM_BAD("ids of edges that are not the numbers they should be");
                for (uint32_t k = 0; k < g.nkey; k++) if (g.key[k].has && g.key[k].part == 3 && nj_at(&f->row.f[g.key[k].col], f->row.rows - 1).t == WJ_NULL && nf_put(&f->row, g.key[k].col, f->row.rows - 1, g.key[k].type, (const uint8_t *)g.key[k].dflt, g.key[k].dlen, &g.raw)) GM_BAD("a default that is not of the type of its key");
                nj_graph_row(&f->g, top->mixed ? W5G_MIXED : top->way);
                f->row.rows++;
            }
            g.depth--;
            continue;
        }
        if (!top && !xml_is(x, "graphml")) GM_BAD("this is no GraphML: its first element has another name");
        GmAt now = {.what = GM_FILE, .way = top ? top->way : 0};
        if (!top) {                                                     /* the short names that pieces of foreign XML inside need */
            for (uint32_t k = 0; k < x->nattr; k++) if (x->attr[k].nl > 6 && !memcmp(x->attr[k].name, "xmlns:", 6) && !nf_is(x->attr[k].name, x->attr[k].nl, "xmlns:xsi") && !nf_is(x->attr[k].name, x->attr[k].nl, "xmlns:vcol")) {
                nf_s(&g.ns, g.ns.n ? "," : "{"); wj_quote(x->attr[k].name + 6, x->attr[k].nl - 6, 1, &g.ns); nf_s(&g.ns, ":"); wj_quote(x->val.p + x->attr[k].a, x->attr[k].b, 1, &g.ns);
            }
            if (g.ns.n) nf_s(&g.ns, "}");
            f->row.rows = 1;
        } else if (top->what == GM_FILE && xml_is(x, "key")) { if (gm_key(&g)) goto out; continue; }
        else if (xml_is(x, "desc")) {
            int raw; const int part = top->what == GM_NODE ? 0 : top->what == GM_EDGE ? 1 : top->what == GM_MEMBER ? 2 : 3;
            const uint64_t r = part == 3 ? f->row.rows - 1 : top->row;
            if (gm_content(&g, &raw)) goto out;
            if ((top->what == GM_GRAPH && g.depth > 2) || raw) GM_BAD("a description of a graph inside a node, or one with elements: there is no place for it");
            NjPart *p = gm_part(f, part);
            const uint32_t c = nf_col(p, "desc");
            if (nj_at(&p->f[c], r).t != WJ_NULL) GM_BAD("two descriptions of one element");
            nj_set(p, c, r, WJ_STR, 0, g.t.p, g.t.n);
            continue;
        } else if (xml_is(x, "data")) {
            if (top->what == GM_GRAPH && g.depth > 2) GM_BAD("data of a graph inside a node: there is no place for them");
            if (gm_data(&g, top->what == GM_NODE ? 0 : top->what == GM_EDGE ? 1 : top->what == GM_MEMBER ? 2 : 3, top->what == GM_NODE || top->what == GM_EDGE || top->what == GM_MEMBER ? top->row : f->row.rows - 1)) goto out;
            continue;
        } else if (xml_is(x, "graph") && (top->what == GM_FILE || top->what == GM_NODE)) {
            const XAttr *a = xml_attr(x, "edgedefault"), *id = xml_attr(x, "id"), *vi = xml_attr(x, "vcol:ids"), *ve = xml_attr(x, "vcol:edgeids"), *vc = xml_attr(x, "vcol:prefix"), *vw = xml_attr(x, "vcol:directed");
            now.what = GM_GRAPH; now.row = top->what == GM_NODE ? top->row : UINT64_MAX;
            if (a && nf_is(x->val.p + a->a, a->b, "directed")) now.way = W5G_DIRECTED;
            else if (a && nf_is(x->val.p + a->a, a->b, "undirected")) now.way = W5G_UNDIRECTED;
            else if (a || !f->o->directed) GM_BAD("a graph has edgedefault=\"directed\" or \"undirected\"");
            else now.way = f->o->directed > 0 ? W5G_DIRECTED : W5G_UNDIRECTED;
            if (top->what == GM_FILE) {
                row0[0] = V->rows; row0[1] = E->rows; row0[2] = M->rows;
                ids = vi ? nf_is(x->val.p + vi->a, vi->b, "number") ? 'i' : nf_is(x->val.p + vi->a, vi->b, "none") ? 'n' : '?' : 0; eids = ve ? nf_is(x->val.p + ve->a, ve->b, "number") ? 'i' : '?' : 0;
                if (ids == '?' || eids == '?' || (vc && (vc->b >= sizeof cut || memchr(x->val.p + vc->a, 0, vc->b)))) GM_BAD("bad notes of Vcol about the ids");
                cut[0] = 0;
                if (vc) { memcpy(cut, x->val.p + vc->a, vc->b); cut[vc->b] = 0; }
                if (vw && nf_is(x->val.p + vw->a, vw->b, "mixed")) now.mixed = 1;
                if (id) nf_text(&f->row, "id", x->val.p + id->a, id->b);
                if (g.ns.n && f->g.rows == 0) nj_set(&f->row, nf_col(&f->row, "xml:ns"), f->row.rows - 1, WJ_OBJ, 0, g.ns.p, g.ns.n);
            } else if (id) nj_set(V, nf_col(V, "graph"), top->row, WJ_STR, 0, x->val.p + id->a, id->b);
        } else if (xml_is(x, "node") && top->what == GM_GRAPH) {
            const XAttr *a = xml_attr(x, "id");
            if (!a) GM_BAD("a node without an id");
            now.what = GM_NODE; now.row = V->rows++;
            nf_text(V, "\1id", x->val.p + a->a, a->b);
            if (top->row != UINT64_MAX) { WJBuf t = {0}; const NjCell o = nj_at(nj_find(V, "id"), top->row); wjb_put(&t, V->text.p + o.a, o.b); nf_text(V, "inside", t.p, t.n); free(t.p); }
        } else if (xml_is(x, "port") && top->what == GM_NODE) {
            WJBuf t = {0};
            const NjCell was = nj_at(&V->f[nf_col(V, "ports")], top->row);
            nf_s(&t, "[");
            if (was.t != WJ_NULL) wjb_put(&t, V->text.p + was.a + 1, was.b - 2);
            const int bad = gm_port(&g, &t);
            nf_s(&t, "]");
            if (!bad) nj_set(V, nf_col(V, "ports"), top->row, WJ_OBJ, 0, t.p, t.n);
            free(t.p);
            if (bad) goto out;
            continue;
        } else if ((xml_is(x, "edge") || xml_is(x, "hyperedge")) && top->what == GM_GRAPH) {
            const int hyper = xml_is(x, "hyperedge");
            const XAttr *s = xml_attr(x, "source"), *t = xml_attr(x, "target"), *d = xml_attr(x, "directed"), *vd = xml_attr(x, "vcol:directed"), *id = xml_attr(x, "id"), *sp = xml_attr(x, "sourceport"), *tp = xml_attr(x, "targetport");
            if (!hyper && (!s || !t)) GM_BAD("an edge without a source or a target");
            now.what = GM_EDGE; now.row = E->rows++;
            if (!d) d = vd;
            const int y = !d ? top->way == W5G_DIRECTED : nf_is(x->val.p + d->a, d->b, "true") ? 1 : nf_is(x->val.p + d->a, d->b, "false") ? 0 : 2;
            if (y == 2) GM_BAD("an edge is directed=\"true\" or \"false\"");
            now.way = y ? W5G_DIRECTED : W5G_UNDIRECTED;
            nj_set(E, nf_col(E, "\1directed"), now.row, y ? WJ_TRUE : WJ_FALSE, 0, NULL, 0);
            if (now.way != g.at[1].way) g.at[1].mixed = 1;
            if (id) nf_text(E, "\1id", x->val.p + id->a, id->b);
            if (top->row != UINT64_MAX) { WJBuf b = {0}; const NjCell o = nj_at(nj_find(V, "id"), top->row); wjb_put(&b, V->text.p + o.a, o.b); nf_text(E, "inside", b.p, b.n); free(b.p); }
            if (hyper) { if (s || t || sp || tp) GM_BAD("a hyperedge with a source or a target"); }
            else if (!wide) { gm_end(s, &g, E, "\1source"); gm_end(t, &g, E, "\1target"); gm_end(sp, &g, E, "sourceport"); gm_end(tp, &g, E, "targetport"); }
            else for (int z = 0; z < 2; z++) { M->rows++; gm_end(z ? t : s, &g, M, "\1node"); if (y) nf_text(M, "\1side", z ? "target" : "source", 6); gm_end(z ? tp : sp, &g, M, "port"); }
        } else if (xml_is(x, "endpoint") && top->what == GM_EDGE && wide) {
            const XAttr *n = xml_attr(x, "node"), *t = xml_attr(x, "type"), *po = xml_attr(x, "port"), *id = xml_attr(x, "id");
            if (!n) GM_BAD("an endpoint without a node");
            now.what = GM_MEMBER; now.row = M->rows++;
            gm_end(n, &g, M, "\1node"); gm_end(po, &g, M, "port"); gm_end(id, &g, M, "id");
            if (t && !nf_is(x->val.p + t->a, t->b, "undir")) {          /* the primer does not say from where in and out are seen. Here: from the edge */
                const int in = nf_is(x->val.p + t->a, t->b, "in");
                if (!in && !nf_is(x->val.p + t->a, t->b, "out")) GM_BAD("an endpoint has the type in, out or undir");
                nf_text(M, "\1side", in ? "source" : "target", 6);
                if (top->way != W5G_DIRECTED) { nj_set(E, nf_col(E, "\1directed"), top->row, WJ_TRUE, 0, NULL, 0); top->way = W5G_DIRECTED; g.at[1].mixed = 1; }
            }
        } else GM_BAD("an element that is not known here: nothing is skipped in silence");
        if (g.depth == g.cap) { g.cap = g.cap * 2 + 16; g.at = (GmAt *)nj_grow(g.at, g.cap * sizeof *g.at); }
        g.at[g.depth++] = now;
    }
    if (!f->g.rows) { edit_fail(f->err, f->errlen, "there is no graph in this file"); goto out; }
    if (nj_find(V, "id") && w5map_get(&V->names, (const uint8_t *)"inside", 6) >= 0 && nf_note(f, "graphs inside nodes: their nodes and edges stand beside the others, the field 'inside' names the node around them")) goto out;
    f->row.rows = f->g.rows;                                            /* data of the file itself after its last graph have no row */
    for (uint32_t k = 0; k < g.nkey; k++) if (g.key[k].has && g.key[k].part != 3) for (int z = 0; z < 3; z++) {
        if (g.key[k].part != 4 && g.key[k].part != z) continue;
        NjPart *p = &f->g.p[z];
        uint32_t col = g.key[k].col;
        if (g.key[k].part == 4) gm_name(p, &g.key[k], 's', NULL, &col);
        for (uint64_t r = 0; r < p->rows; r++) if (nj_at(&p->f[col], r).t == WJ_NULL && nf_put(p, col, r, g.key[k].type, (const uint8_t *)g.key[k].dflt, g.key[k].dlen, &g.raw)) { edit_fail(f->err, f->errlen, "key '%s': its default is not of its type", g.key[k].id); goto out; }
    }
    rc = 0;
#undef GM_BAD
out:
    for (uint32_t k = 0; k < g.nkey; k++) { free(g.key[k].id); free(g.key[k].name); free(g.key[k].dflt); }
    free(g.key); free(g.at); free(g.t.p); free(g.raw.p); free(g.ns.p); w5map_free(&g.keys); free(x->val.p); free(x->open); free(own.p);
    return rc;
}

/* ---------------------------------------------------------------- the middle form for printing: what has a meaning is found and marked; no `$` is left */

static void nf_rename(NjPart *p, const NjCol *c, const char *name) {
    NjCol *q = &p->f[c - p->f];
    free(q->name); q->nl = (uint32_t)strlen(name); q->name = (uint8_t *)nf_dup(name, q->nl);
}
static void nf_names(NjPart *p) {                                       /* the names changed: the map again */
    w5map_free(&p->names); w5map_init(&p->names);
    for (uint32_t k = 0; k < p->n; k++) { int added; w5map_put(&p->names, p->f[k].name, p->f[k].nl, &added); }
}
static int nf_mark(NjPart *p, const uint64_t *ends, uint64_t rows, const char *const *more, char *err, size_t errlen) {
    W5Keep k = {0}; const W5In *x;
    const int bad = nj_kind(p, &x, &k) || nj_id(p, ends, rows, &x, &k, err, errlen);
    w5b_keep_free(&k);
    if (bad) return -1;
    NjCol *kind = nj_find(p, "kind"), *id = nj_find(p, "id"), *other[4] = {0};
    for (int z = 0; more[z]; z++) other[z] = nj_find(p, more[z]);
    if (kind && kind->used) nf_rename(p, kind, "\1kind");
    if (id && id->used) nf_rename(p, id, "\1id");
    for (int z = 0; more[z]; z++) if (other[z]) { char t[20]; snprintf(t, sizeof t, "\1%s", more[z]); nf_rename(p, other[z], t); }
    for (uint32_t c = 0; c < p->n; c++) p->f[c].used = 0;
    p->marked = 1;
    nf_names(p);
    return 0;
}
static const NjCol *nf_field(const NjPart *p, const char *name) { for (uint32_t k = 0; k < p->n; k++) if (nf_is(p->f[k].name, p->f[k].nl, name)) return &p->f[k]; return NULL; }
/* the rows at[0 .. n) become the rows of p; UINT64_MAX: a new one without values */
static void nf_pick(NjPart *p, const uint64_t *at, uint64_t n) {
    for (uint32_t k = 0; k < p->n; k++) {
        NjCol *c = &p->f[k];
        NjCell *o = (NjCell *)nj_grow(NULL, (n + 1) * sizeof *o);
        c->kinds = 0;
        for (uint64_t r = 0; r < n; r++) { o[r] = at[r] == UINT64_MAX ? (NjCell){WJ_NULL, 0, 0} : nj_at(c, at[r]); if (o[r].t != WJ_NULL) c->kinds |= 1u << o[r].t; }
        free(c->c); c->c = o; c->n = n; c->cap = n + 1;
    }
    p->rows = n;
}
static void nf_copy(NjPart *to, uint32_t k, uint64_t row, const NjPart *from, NjCell e) {
    if (e.t == WJ_STR || e.t == WJ_BIG || e.t == WJ_OBJ) nj_set(to, k, row, e.t, 0, from->text.p + e.a, e.b); else nj_set(to, k, row, e.t, e.a, NULL, 0);
}
/* a cell of the same part: its text is there already */
static void nf_same(NjPart *p, uint32_t k, uint64_t row, NjCell e) {
    NjCol *c = &p->f[k];
    if (row >= c->cap) { c->cap = row * 2 + 16; c->c = (NjCell *)nj_grow(c->c, c->cap * sizeof *c->c); }
    while (c->n <= row) c->c[c->n++] = (NjCell){WJ_NULL, 0, 0};
    c->c[row] = e; if (e.t != WJ_NULL) c->kinds |= 1u << e.t;
}
typedef struct { uint64_t *v, n, cap; } NfList;
static void nf_add(NfList *l, uint64_t v) { if (l->n == l->cap) { l->cap = l->cap * 2 + 64; l->v = (uint64_t *)nj_grow(l->v, l->cap * 8); } l->v[l->n++] = v; }

/* a format without directions of single edges: an edge without direction stands there both ways, marked. nf_mix is the way back */
static void nf_unmix(NjGraph *g) {
    NjPart *E = &g->p[1];
    int any = 0;
    for (uint64_t r = 0; r < g->rows; r++) any |= g->way[r] == W5G_MIXED;
    if (!any) return;
    NfList at = {0}, twin = {0};
    for (uint64_t r = 0, e = 0; r < g->rows; r++) {
        for (; e < g->ends[1][r]; e++) {
            const int one = g->way[r] == W5G_MIXED && nj_at(nj_find(E, "directed"), e).t == WJ_FALSE;
            nf_add(&at, e); nf_add(&twin, one ? 1 : 0);
            if (one) { nf_add(&at, e); nf_add(&twin, 2); }
        }
        g->ends[1][r] = at.n;
        if (g->way[r] == W5G_MIXED) g->way[r] = W5G_DIRECTED;
    }
    nf_pick(E, at.v, at.n);
    const uint32_t m = nf_col(E, "vcol:directed"), t = nf_col(E, "vcol:twin");
    NjCol *s = nj_find(E, "source"), *d = nj_find(E, "target");
    for (uint64_t e = 0; e < at.n; e++) {
        if (twin.v[e]) nj_set(E, m, e, WJ_FALSE, 0, NULL, 0);
        if (twin.v[e] == 2) { nj_set(E, t, e, WJ_TRUE, 0, NULL, 0); const NjCell z = s->c[e]; s->c[e] = d->c[e]; d->c[e] = z; }
    }
    if (at.n) s->kinds = d->kinds = s->kinds | d->kinds;
    free(at.v); free(twin.v);
}
static void nf_drop(NjPart *p, const char *name) {
    for (uint32_t k = 0; k < p->n; k++) if (nf_is(p->f[k].name, p->f[k].nl, name)) { free(p->f[k].name); free(p->f[k].c); memmove(&p->f[k], &p->f[k + 1], (p->n - k - 1) * sizeof *p->f); p->n--; nf_names(p); return; }
}
static void nf_mix(NjGraph *g) {
    NjPart *E = &g->p[1];
    int mixed = nf_field(E, "vcol:directed") != NULL;
    for (uint64_t r = 0; r < g->rows; r++) mixed |= g->way[r] == W5G_MIXED;
    if (!mixed) return;
    NfList at = {0};
    const uint32_t own = nf_col(E, "\1directed");
    for (uint64_t r = 0, e = 0; r < g->rows; r++) {
        int any = 0;
        for (; e < g->ends[1][r]; e++) {
            if (nj_at(nf_field(E, "vcol:twin"), e).t == WJ_TRUE) continue;
            const int one = nj_at(nf_field(E, "vcol:directed"), e).t == WJ_FALSE || nj_at(&E->f[own], e).t == WJ_FALSE;
            nj_set(E, own, e, one ? WJ_FALSE : WJ_TRUE, 0, NULL, 0);
            any |= one; nf_add(&at, e);
        }
        if (any && g->way[r] == W5G_DIRECTED) g->way[r] = W5G_MIXED;
        g->ends[1][r] = at.n;
    }
    nf_pick(E, at.v, at.n);
    nf_drop(E, "vcol:directed"); nf_drop(E, "vcol:twin");
    free(at.v);
}
/* a format without edges of any number of nodes: such an edge becomes a marked node with one edge for each member. nf_wide is the way back */
static void nf_unwide(NjGraph *g) {
    if (g->wide != 1) return;
    NjPart *V = &g->p[0], *E = &g->p[1], *M = &g->p[2];
    NfList at = {0}, edge = {0};                                        /* the nodes, new ones among them; and which edge each new one is */
    uint64_t *home = (uint64_t *)nj_grow(NULL, (E->rows + 1) * 8), *start = (uint64_t *)nj_grow(NULL, (g->rows + 1) * 8);
    const NjCol *id = nj_find(V, "id");
    int ids = id != NULL;
    for (uint64_t r = 0; r < V->rows && ids; r++) ids = nj_at(id, r).t != WJ_NULL;
    for (uint64_t r = 0, a = 0, e = 0; r < g->rows; r++) {
        start[r] = at.n;
        for (; a < g->ends[0][r]; a++) { nf_add(&at, a); nf_add(&edge, UINT64_MAX); }
        for (; e < g->ends[1][r]; e++) { home[e] = at.n; nf_add(&at, UINT64_MAX); nf_add(&edge, e); }
        g->ends[0][r] = at.n;
    }
    nf_pick(V, at.v, at.n);
    const uint32_t mark = nf_col(V, "vcol:edge");
    for (uint64_t v = 0, r = 0; v < at.n; v++) {
        if (edge.v[v] == UINT64_MAX) continue;
        nj_set(V, mark, v, WJ_TRUE, 0, NULL, 0);
        while (g->ends[0][r] <= v) r++;
        if (ids) { char t[40]; const int l = snprintf(t, sizeof t, "vcol:edge:%llu", (unsigned long long)(v - start[r])); nj_set(V, nf_col(V, "\1id"), v, WJ_STR, 0, t, (uint64_t)l); }
        for (uint32_t k = 0; k < E->n; k++) {
            const NjCell c = nj_at(&E->f[k], edge.v[v]);
            char t[300];
            const int own = E->f[k].nl && E->f[k].name[0] == 1;        /* vcol:edge:id has a meaning, vcol:edge.id is a field */
            snprintf(t, sizeof t, "vcol:edge%c%.*s", own ? ':' : '.', (int)(E->f[k].nl > 250 ? 250 : E->f[k].nl) - own, E->f[k].name + own);
            const uint32_t to = nf_col(V, t);
            memcpy(V->f[to].type, E->f[k].type, 8);
            nf_copy(V, to, v, E, c);
        }
    }
    NjPart was = *M;                                                    /* the members are the edges now */
    memset(M, 0, sizeof *M); w5map_init(&M->names); M->marked = 1;
    const NjCol *n = nj_find(&was, "node");
    NjCell *node = (NjCell *)nj_grow(NULL, (was.rows + 1) * sizeof *node);
    for (uint64_t x = 0; x < was.rows; x++) node[x] = nj_at(n, x);
    NjCol *sd = nj_find(&was, "side"), *nn = nj_find(&was, "node");
    if (sd) nf_rename(&was, sd, "vcol:side");
    if (nn) nf_rename(&was, nn, "\1node");
    nf_names(&was);
    const uint32_t s = nf_col(&was, "\1source"), d = nf_col(&was, "\1target");
    const NjCol *sides = nf_field(&was, "vcol:side");
    for (uint64_t r = 0, e = 0, x = 0; r < g->rows; r++) {
        for (; e < g->ends[1][r]; e++) for (; x < g->inner.ends[e]; x++) {
            const NjCell y = nj_at(sides, x);
            const int out = y.t == WJ_STR && y.b && was.text.p[y.a] == 't';      /* the edge points to this member */
            nj_set(&was, out ? s : d, x, WJ_INT, home[e] - start[r], NULL, 0);      /* the ends are numbers here (nf_numbers), and the numbers of the other nodes stay */
            nf_same(&was, out ? d : s, x, node[x]);
        }
        g->ends[1][r] = x;
        if (g->way[r] == W5G_MIXED) g->way[r] = W5G_DIRECTED;           /* which edges have one stands in vcol:edge:directed */
    }
    nf_drop(&was, "\1node");
    nj_free(E); *E = was;
    free(g->inner.ends); g->inner.ends = NULL; g->inner.n = g->inner.cap = 0; g->wide = 0;
    free(node); free(home); free(start); free(at.v); free(edge.v);
}
/* back: every edge must go to or from exactly one marked node, else it stays as it is */
static int nf_wide(NjFile *f) {
    NjGraph *g = &f->g;
    NjPart *V = &g->p[0], *E = &g->p[1], *M = &g->p[2];
    const NjCol *mark = nf_field(V, "vcol:edge"), *id = nj_find(V, "id"), *s = nj_find(E, "source"), *d = nj_find(E, "target");
    if (g->wide == 1 || (!mark && (!f->hyper || E->rows))) return 0;
    WJBuf b = {0};
    int rc = -1;
    NfList nodes = {0}, edges = {0}, mem = {0}, ne = {0}, ee = {0}, me = {0};
    uint8_t *out = (uint8_t *)nj_grow(NULL, E->rows + 1);
    for (uint64_t r = 0, a = 0, e = 0; r < g->rows; r++) {
        const uint64_t n = g->ends[0][r] - a, m = g->ends[1][r] - e;
        W5Map map; w5map_init(&map);
        uint64_t *of = (uint64_t *)nj_grow(NULL, (n + 1) * 8), *cnt = (uint64_t *)nj_grow(NULL, (n + 2) * 8), *at = (uint64_t *)nj_grow(NULL, (m + 1) * 8);
        int ids = id != NULL, bad = 0, marked = 0;                      /* without ids the numbers of the others must not change */
        memset(cnt, 0, (n + 2) * 8);
        for (uint64_t v = 0; v < n && ids; v++) ids = nj_at(id, a + v).t != WJ_NULL;
        for (uint64_t v = 0; v < n && ids; v++) { int added; nj_key(V, id->c[a + v], &b); w5map_put(&map, b.p, b.n, &added); bad |= !added; }
        for (uint64_t x = 0; x < m && !bad; x++) {
            int64_t end[2];
            for (int z = 0; z < 2; z++) {
                const NjCell c = nj_at(z ? d : s, e + x);
                if (ids && c.t != WJ_NULL) { nj_key(E, c, &b); end[z] = w5map_get(&map, b.p, b.n); } else end[z] = !ids && c.t == WJ_INT && c.a < n ? (int64_t)c.a : -1;
            }
            const int p = end[0] >= 0 && nj_at(mark, a + (uint64_t)end[0]).t == WJ_TRUE, q = end[1] >= 0 && nj_at(mark, a + (uint64_t)end[1]).t == WJ_TRUE;
            bad = end[0] < 0 || end[1] < 0 || p == q;
            if (bad) break;
            out[e + x] = (uint8_t)p; of[0] = 0; cnt[(uint64_t)end[p ? 0 : 1] + 1]++; at[x] = (uint64_t)end[p ? 0 : 1];
        }
        if (!bad) {
            uint64_t *ord = (uint64_t *)nj_grow(NULL, (m + 1) * 8);
            for (uint64_t v = 0; v < n; v++) cnt[v + 1] += cnt[v];
            memcpy(of, cnt, n * 8);
            for (uint64_t x = 0; x < m; x++) ord[of[at[x]]++] = e + x;
            for (uint64_t v = 0; v < n; v++) {
                if (nj_at(mark, a + v).t != WJ_TRUE) { bad |= !ids && marked; nf_add(&nodes, a + v); continue; }
                marked = 1;
                nf_add(&edges, a + v);
                for (uint64_t x = cnt[v]; x < cnt[v + 1]; x++) nf_add(&mem, ord[x]);
                nf_add(&me, mem.n);
            }
            free(ord);
        }
        free(of); free(cnt); free(at); w5map_free(&map);
        if (bad) { rc = nf_note(f, "graph %llu: nodes with 'vcol:edge' that are no edges of Vcol any more: they stay nodes", (unsigned long long)r); goto out; }
        nf_add(&ne, nodes.n); nf_add(&ee, edges.n);
        a = g->ends[0][r]; e = g->ends[1][r];
    }
    nj_free(M); *M = *E;                                                /* the edges are members again, the marked nodes edges */
    memset(E, 0, sizeof *E); w5map_init(&E->names); E->marked = 1;
    {
        const uint32_t nk = nf_col(M, "\1node");
        for (uint64_t x = 0; x < M->rows; x++) nf_same(M, nk, x, nj_at(nj_find(M, out[x] ? "target" : "source"), x));
        const NjCol *side = nf_field(M, "vcol:side");
        if (side) { nf_rename(M, side, "\1side"); nf_names(M); }
        nf_drop(M, "\1source"); nf_drop(M, "\1target"); nf_drop(M, "\1directed");
        nf_pick(M, mem.v, mem.n);
    }
    E->rows = edges.n;
    for (uint32_t k = 0; k < V->n;) {
        NjCol *c = &V->f[k];
        if (c->nl < 10 || memcmp(c->name, "vcol:edge", 9)) { k++; continue; }
        char t[300];
        snprintf(t, sizeof t, "%s%.*s", c->name[9] == ':' ? "\1" : "", (int)(c->nl - 10), c->name + 10);
        const uint32_t to = nf_col(E, t);
        memcpy(E->f[to].type, c->type, 8);
        for (uint64_t x = 0; x < edges.n; x++) nf_copy(E, to, x, V, nj_at(c, edges.v[x]));
        snprintf(t, sizeof t, "%.*s", (int)c->nl, c->name);
        nf_drop(V, t);
    }
    nf_drop(V, "vcol:edge");
    nf_pick(V, nodes.v, nodes.n);
    memcpy(g->ends[0], ne.v, ne.n * 8); memcpy(g->ends[1], ee.v, ee.n * 8);
    for (uint64_t r = 0, x = 0; r < g->rows; r++) for (; x < g->ends[1][r]; x++) if (nj_at(nj_find(E, "directed"), x).t != WJ_NULL && g->way[r] == W5G_DIRECTED) g->way[r] = W5G_MIXED;
    free(g->inner.ends); g->inner.ends = me.v; g->inner.n = me.n; g->inner.cap = me.cap; me.v = NULL; g->wide = 1;
    rc = 0;
out:
    free(out); free(b.p); free(nodes.v); free(edges.v); free(mem.v); free(ne.v); free(ee.v); free(me.v);
    return rc;
}

/* the direction of edge e, and one end of it as text or number */
static int nf_way(const NjGraph *g, uint64_t r, uint64_t e) { return g->way[r] == W5G_DIRECTED || (g->way[r] == W5G_MIXED && nj_at(nj_find((NjPart *)&g->p[1], "directed"), e).t == WJ_TRUE); }
static int nf_text_col(const NjCol *c) { return NJ_ONLY(c, NJ_B(WJ_STR)) && strcmp(c->type, "json"); }
/* own ids: every node of the column has one */
static const NjCol *nf_ids(const NjGraph *g) {
    const NjPart *V = &g->p[0]; const NjCol *id = nj_find((NjPart *)V, "id");
    return id && nj_full(id, V->rows) ? id : NULL;
}
/* one end of an edge -> number of the node in its graph. Its cell is a number then */
static int nf_numbers(NjGraph *g, NjFile *f) {
    NjPart *V = &g->p[0], *P = &g->p[g->wide == 1 ? 2 : 1];
    const NjCol *id = nj_find(V, "id");
    NjCol *c[2] = {nj_find(P, g->wide == 1 ? "node" : "source"), g->wide == 1 ? NULL : nj_find(P, "target")};
    WJBuf b = {0};
    int bad = 0;
    for (uint64_t r = 0, a = 0, e = 0; r < g->rows && !bad; a = g->ends[0][r++]) {
        const uint64_t n = g->ends[0][r] - a, last = g->ends[1][r], to = g->wide == 1 ? last ? g->inner.ends[last - 1] : 0 : last;
        W5Map m; w5map_init(&m);
        int ids = id != NULL && n;
        for (uint64_t v = 0; v < n && ids; v++) ids = nj_at(id, a + v).t != WJ_NULL;
        for (uint64_t v = 0; v < n && ids; v++) { int added; nj_key(V, id->c[a + v], &b); w5map_put(&m, b.p, b.n, &added); }
        for (; e < to && !bad; e++) for (int z = 0; z < 2 && c[z] && !bad; z++) {
            NjCell x = nj_at(c[z], e);
            if (ids) { nj_key(P, x, &b); const int64_t v = w5map_get(&m, b.p, b.n); bad = v < 0; x = (NjCell){WJ_INT, (uint64_t)v, 0}; } else bad = x.t != WJ_INT || x.a >= n;
            if (!bad) c[z]->c[e] = x;
        }
        w5map_free(&m);
    }
    for (int z = 0; z < 2; z++) if (c[z]) c[z]->kinds = NJ_B(WJ_INT);
    free(b.p);
    if (bad) NF_NO("an edge without a node");
    return 0;
}

/* ---- GraphML */

/* the end of an element whose start tag ended at from: without anything inside it is one tag */
static void xml_end(WJBuf *o, uint64_t from, const char *end) { if (o->n == from) { o->n -= 2; nf_s(o, "/>\n"); } else nf_s(o, end); }
static const char *gm_types(const NjCol *c, const char **own) {
    static const struct { const char *w5, *gm; int plain; } t[] = {{"bool", "boolean", 1}, {"i32", "int", 1}, {"i64", "long", 1}, {"f32", "float", 1}, {"f64", "double", 1}, {"text", "string", 1}, {"i8", "int", 0}, {"i16", "int", 0}, {"u8", "int", 0}, {"u16", "int", 0}, {"u32", "long", 0}, {"u64", "long", 0}, {"json", "string", 0}};
    for (size_t k = 0; k < sizeof t / sizeof *t; k++) if (!strcmp(c->type, t[k].w5)) { *own = t[k].plain ? NULL : t[k].w5; return t[k].gm; }
    *own = NULL;
    return "string";
}
/* the type of every column is said, as nj_col would choose it */
static void nf_types(NjPart *p) {
    for (uint32_t k = 0; k < p->n; k++) {
        NjCol *c = &p->f[k]; uint64_t v; int fits = 1, exact = 1;
        const uint32_t b = c->kinds;
        if (c->type[0]) continue;
        if (b & NJ_B(WJ_BIG)) for (uint64_t r = 0; r < c->n && fits; r++) fits = c->c[r].t == WJ_NULL || nj_big(p, c->c[r], &v);
        if (b & NJ_B(WJ_FLOAT)) for (uint64_t r = 0; r < c->n && exact; r++) if (c->c[r].t == WJ_INT) { const int64_t x = (int64_t)c->c[r].a; exact = x >= -(1ll << 53) && x <= 1ll << 53; }
        strcpy(c->type, !b || b == NJ_B(WJ_STR) ? "text" : NJ_ONLY(c, NJ_B(WJ_TRUE) | NJ_B(WJ_FALSE)) ? "bool" : b == NJ_B(WJ_INT) ? "i64" : NJ_ONLY(c, NJ_B(WJ_INT) | NJ_B(WJ_BIG)) && fits ? "u64" : NJ_ONLY(c, NJ_B(WJ_FLOAT) | NJ_B(WJ_INT)) && exact ? "f64" : "json");
    }
}
static int xml_whole(const uint8_t *s, uint64_t n) {                    /* a piece of XML that can stand inside an element as it is */
    WJBuf t = {0}; char e[200]; Xml x; memset(&x, 0, sizeof x);
    int k;
    nf_s(&t, "<a>"); wjb_put(&t, s, n); nf_s(&t, "</a>");
    x.s = t.p; x.n = t.n; x.err = e; x.errlen = sizeof e;
    while ((k = xml_next(&x)) > X_END) {}
    free(t.p); free(x.val.p); free(x.open);
    return !k;
}
static void nf_float(double v, WJBuf *o) { if (isnan(v)) nf_s(o, "NaN"); else if (isinf(v)) nf_s(o, v < 0 ? "-INF" : "INF"); else wj_float(v, o); }
static int graphml_out(NjFile *f, WJBuf *o) {
    NjGraph *g = &f->g;
    static const char *const dom[] = {"node", "edge", "endpoint", "graph"};
    uint8_t *how[4] = {0};                                              /* 0: does not come here, 1: text, 2: a JSON text, 3: XML as it is, 4: an attribute of the edge, 5 the id of the graph, 6 ports */
    uint32_t base[4], next = 0;
    int rc = -1, foreign = nf_field(&f->row, "xml:ns") != NULL;
    WJBuf t = {0};
    const NjCol *ids = nf_ids(g);
    const int own = ids && !(ids->kinds & ~NJ_B(WJ_STR)), hyper = g->wide == 1;
    NjCol *eid = nj_find(&g->p[1], "id");
    if (!ids && nj_find(&g->p[0], "id") && nf_note(f, "ids that not every node has are written as a field")) return -1;
    nf_s(o, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<graphml xmlns=\"http://graphml.graphdrawing.org/xmlns\" xmlns:vcol=\"urn:vcol\"");
    if (foreign) {
        WJDoc d; wj_init(&d);
        const NjCell e = nj_at(nf_field(&f->row, "xml:ns"), 0);
        const int64_t x = e.t == WJ_OBJ ? wj_parse(&d, f->row.text.p + e.a, e.b) : -1;
        uint64_t *ks, *vs;
        foreign = x >= 0 && d.node[x].t == WJ_OBJ;
        const uint32_t n = foreign ? wj_items(&d, (uint64_t)x, &ks, &vs) : 0;
        for (uint32_t q = 0; q < n; q++) {
            const WJNode *k = &d.node[ks[q]], *v = &d.node[vs[q]];
            int ok = k->v.s.b > 0 && v->t == WJ_STR && xml_can(d.text + v->v.s.a, v->v.s.b);
            for (uint64_t z = 0; z < k->v.s.b && ok; z++) ok = xml_name(d.text[k->v.s.a + z], !z) && d.text[k->v.s.a + z] != ':';
            if (!ok) { foreign = 0; break; }
            nf_s(o, " xmlns:"); wjb_put(o, d.text + k->v.s.a, k->v.s.b); nf_s(o, "=\""); xml_put(d.text + v->v.s.a, v->v.s.b, 1, o); nf_s(o, "\"");
        }
        if (n || foreign) { free(ks); free(vs); }
        wj_free(&d);
    }
    nf_s(o, ">\n");
    for (int z = 0; z < 4; z++) {
        NjPart *p = gm_part(f, z);
        nf_types(p);
        how[z] = (uint8_t *)edit_xcalloc(p->n + 1ull);
        base[z] = next; next += p->n;
        for (uint32_t k = 0; k < p->n; k++) {
            NjCol *c = &p->f[k];
            const char *w5, *type = gm_types(c, &w5), *name = (const char *)c->name; uint32_t nl = c->nl;
            const int text = !strcmp(c->type, "text");
            int h = 1;
            if (c->nl && c->name[0] == 1) {
                if (nf_is(c->name + 1, c->nl - 1, "kind")) name++, nl--;
                else if (z == 0 && !ids && nf_is(c->name + 1, c->nl - 1, "id")) name++, nl--;
                else continue;
            } else if (z == 3 && text && nf_is(c->name, c->nl, "id")) h = 5;
            else if (z == 3 && nf_is(c->name, c->nl, "xml:ns") && foreign) continue;
            else if (((z == 1 && !hyper && (nf_is(c->name, c->nl, "sourceport") || nf_is(c->name, c->nl, "targetport"))) || (z == 2 && (nf_is(c->name, c->nl, "port") || nf_is(c->name, c->nl, "id")))) && text) h = 4;
            if (text) for (uint64_t r = 0; r < c->n && h != 2; r++) if (c->c[r].t == WJ_STR && !xml_can(p->text.p + c->c[r].a, c->c[r].b)) h = 2;
            if (foreign && h == 1 && text && c->nl > 4 && !memcmp(c->name, "xml:", 4)) { h = 3; for (uint64_t r = 0; r < c->n && h == 3; r++) if (c->c[r].t == WJ_STR && !xml_whole(p->text.p + c->c[r].a, c->c[r].b)) h = 1; if (h == 3) name += 4, nl -= 4; }
            how[z][k] = (uint8_t)h;
            if (h == 4 || h == 5) continue;
            if (!xml_can((const uint8_t *)name, nl)) { edit_fail(f->err, f->errlen, "a field has a name that XML cannot hold"); goto out; }
            nf_s(o, "  <key id=\"d"); nf_u(o, base[z] + k); nf_s(o, "\" for=\""); nf_s(o, dom[z]); nf_s(o, "\" attr.name=\""); xml_put((const uint8_t *)name, nl, 1, o); nf_s(o, "\" attr.type=\""); nf_s(o, type); nf_s(o, "\"");
            if (h == 2) w5 = "string";
            if (w5) { nf_s(o, " vcol:type=\""); nf_s(o, w5); nf_s(o, "\""); }
            if (c->nl && c->name[0] == 1 && nf_is(c->name + 1, c->nl - 1, "kind")) nf_s(o, " vcol:as=\"kind\"");
            nf_s(o, "/>\n");
        }
    }
#define GM_DATA(z, row, in) do { NjPart *p_ = gm_part(f, z); for (uint32_t k_ = 0; k_ < p_->n; k_++) { \
        const NjCell c_ = nj_at(&p_->f[k_], row); const int h_ = how[z][k_]; if (!h_ || h_ > 3 || c_.t == WJ_NULL) continue; \
        nf_s(o, in "<data key=\"d"); nf_u(o, base[z] + k_); nf_s(o, "\">"); \
        if (h_ == 3) wjb_put(o, p_->text.p + c_.a, c_.b); \
        else if (h_ == 2 || c_.t == WJ_OBJ || !strcmp(p_->f[k_].type, "json")) { t.n = 0; nj_json(p_, c_, &t); if (!xml_can(t.p, t.n)) { edit_fail(f->err, f->errlen, "a value that XML cannot hold"); goto out; } xml_put(t.p, t.n, 0, o); } \
        else if (c_.t == WJ_FLOAT) { double v_; memcpy(&v_, &c_.a, 8); nf_float(v_, o); } \
        else if (c_.t == WJ_STR) xml_put(p_->text.p + c_.a, c_.b, 0, o); else nj_json(p_, c_, o); \
        nf_s(o, "</data>\n"); } } while (0)
#define GM_ID(p_, c_, v_) do { const NjCell i_ = c_; if (many) { nf_u(o, r); nf_s(o, ":"); } if (!ids) { nf_s(o, "n"); nf_u(o, v_); } else { t.n = 0; nf_cell(p_, i_, &t); if (!xml_can(t.p, t.n)) { edit_fail(f->err, f->errlen, "an id that XML cannot hold"); goto out; } xml_put(t.p, t.n, 1, o); } } while (0)
#define GM_ATTR(p_, k_, row_, name_) do { const int64_t q_ = w5map_get(&(p_)->names, (const uint8_t *)k_, strlen(k_)); const NjCell c_ = q_ < 0 ? (NjCell){WJ_NULL, 0, 0} : nj_at(&(p_)->f[q_], row_); \
        if (c_.t == WJ_STR && how[(p_) - g->p][q_] == 4) { nf_s(o, " " name_ "=\""); xml_put((p_)->text.p + c_.a, c_.b, 1, o); nf_s(o, "\""); } } while (0)
    NjPart *V = &g->p[0], *E = &g->p[1], *M = &g->p[2];
    const int many = g->rows > 1, enumbers = eid && (eid->kinds & ~NJ_B(WJ_STR));
    for (uint64_t r = 0, a = 0, e = 0, x = 0; r < g->rows; a = g->ends[0][r++]) {
        const NjCol *gid = nf_field(&f->row, "id");
        const NjCell gi = gid && how[3][gid - f->row.f] == 5 ? nj_at(gid, r) : (NjCell){WJ_NULL, 0, 0};
        nf_s(o, "  <graph");
        if (gi.t == WJ_STR) { nf_s(o, " id=\""); xml_put(f->row.text.p + gi.a, gi.b, 1, o); nf_s(o, "\""); }
        nf_s(o, g->way[r] == W5G_UNDIRECTED ? " edgedefault=\"undirected\"" : " edgedefault=\"directed\"");
        if (g->way[r] == W5G_MIXED) nf_s(o, " vcol:directed=\"mixed\"");
        if (hyper) nf_s(o, " vcol:hyper=\"true\"");
        if (!own && (!ids || V->rows)) nf_s(o, ids ? " vcol:ids=\"number\"" : " vcol:ids=\"none\"");
        if (enumbers) nf_s(o, " vcol:edgeids=\"number\"");
        if (many) { nf_s(o, " vcol:prefix=\""); nf_u(o, r); nf_s(o, ":\""); }
        nf_s(o, ">\n");
        GM_DATA(3, r, "    ");
        for (uint64_t v = a; v < g->ends[0][r]; v++) {
            nf_s(o, "    <node id=\""); GM_ID(V, nj_at(ids, v), v - a); nf_s(o, "\">\n");
            const uint64_t from = o->n;
            GM_DATA(0, v, "      ");
            xml_end(o, from, "    </node>\n");
        }
        for (; e < g->ends[1][r]; e++) {
            const int dir = nf_way(g, r, e);
            nf_s(o, hyper ? "    <hyperedge" : "    <edge");
            if (eid && nj_at(eid, e).t != WJ_NULL) { t.n = 0; nf_cell(E, nj_at(eid, e), &t); if (!xml_can(t.p, t.n)) { edit_fail(f->err, f->errlen, "an id that XML cannot hold"); goto out; } nf_s(o, " id=\""); if (many) { nf_u(o, r); nf_s(o, ":"); } xml_put(t.p, t.n, 1, o); nf_s(o, "\""); }
            if (hyper) { if (dir != (g->way[r] != W5G_UNDIRECTED)) nf_s(o, dir ? " vcol:directed=\"true\"" : " vcol:directed=\"false\""); }
            else {
                const NjCell s = nj_at(nj_find(E, "source"), e), d = nj_at(nj_find(E, "target"), e);
                nf_s(o, " source=\""); GM_ID(V, nj_at(ids, a + s.a), s.a); nf_s(o, "\" target=\""); GM_ID(V, nj_at(ids, a + d.a), d.a); nf_s(o, "\"");
                if (g->way[r] == W5G_MIXED && !dir) nf_s(o, " directed=\"false\"");
                GM_ATTR(E, "sourceport", e, "sourceport"); GM_ATTR(E, "targetport", e, "targetport");
            }
            nf_s(o, ">\n");
            const uint64_t from = o->n;
            GM_DATA(1, e, "      ");
            for (; hyper && x < g->inner.ends[e]; x++) {
                const NjCell n = nj_at(nj_find(M, "node"), x), s = nj_at(nj_find(M, "side"), x);
                nf_s(o, "      <endpoint node=\""); GM_ID(V, nj_at(ids, a + n.a), n.a); nf_s(o, "\"");
                if (s.t == WJ_STR) nf_s(o, M->text.p[s.a] == 's' ? " type=\"in\"" : " type=\"out\"");
                GM_ATTR(M, "port", x, "port"); GM_ATTR(M, "id", x, "id");
                nf_s(o, ">\n");
                const uint64_t inner = o->n;
                GM_DATA(2, x, "        ");
                xml_end(o, inner, "      </endpoint>\n");
            }
            xml_end(o, from, hyper ? "    </hyperedge>\n" : "    </edge>\n");
        }
        nf_s(o, "  </graph>\n");
    }
    nf_s(o, "</graphml>\n");
    rc = 0;
out:
    for (int z = 0; z < 4; z++) free(how[z]);
    free(t.p);
    return rc;
}

/* ---- node-link JSON */

typedef struct { const char *nodes, *edges, *id, *source, *target; } NlNames;
static NlNames nl_names(const W5FileOpt *o) { return (NlNames){nf_or(o->nodes, "nodes"), nf_or(o->edges, "edges"), nf_or(o->id, "id"), nf_or(o->source, "source"), nf_or(o->target, "target")}; }
static int nl_row(NjPart *p, const WJDoc *d, uint64_t v, const char *const *is, const char *const *as, int n, int esc, WJBuf *b) {
    uint64_t *ks, *vs;
    if (d->node[v].t != WJ_OBJ) return -1;
    const uint32_t m = wj_items(d, v, &ks, &vs);
    p->rows++;
    for (uint32_t q = 0; q < m; q++) {
        const uint8_t *k = d->text + d->node[ks[q]].v.s.a; uint64_t kl = d->node[ks[q]].v.s.b;
        int z = 0;
        while (z < n && !nf_is(k, kl, is[z])) z++;
        if (z < n) { nj_put(p, (const uint8_t *)as[z], strlen(as[z]), d, vs[q]); continue; }
        b->n = 0; wjb_put(b, k, kl);
        if (esc && kl > 1 && *k == '$') { uint64_t c = 0; while (c < kl && k[c] == '$') c++; for (z = 0; z < n; z++) if (nf_is(k + c, kl - c, is[z])) break; if (z < n) { b->n = 0; wjb_put(b, k + 1, kl - 1); } }
        nj_put(p, b->p, b->n, d, vs[q]);
    }
    free(ks); free(vs);
    return 0;
}
static int nodelink_one(NjFile *f, const WJDoc *d, uint64_t v) {
    const NlNames w = nl_names(f->o);
    const char *const vis[] = {w.id, "kind"}, *const vas[] = {"\1id", "\1kind"}, *const eis[] = {w.source, w.target, "kind", w.id}, *const eas[] = {"\1source", "\1target", "\1kind", "\1id"};
    NjGraph *g = &f->g;
    uint64_t *ks, *vs, nodes = UINT64_MAX, edges = UINT64_MAX;
    WJBuf b = {0};
    int way = -1, esc = 0, none = 0, eids = 0, mixed = 0, rc = -1;
    const uint64_t row = g->rows, at = g->p[0].rows;
    if (d->node[v].t != WJ_OBJ) NF_NO("graph %llu: this is an object with %s and %s", (unsigned long long)row, w.nodes, w.edges);
    const uint32_t n = wj_items(d, v, &ks, &vs);
    f->row.rows = row + 1;
    for (int pass = 0; pass < 2; pass++) for (uint32_t q = 0; q < n; q++) {
        const uint8_t *k = d->text + d->node[ks[q]].v.s.a; const uint64_t kl = d->node[ks[q]].v.s.b, x = vs[q]; const uint8_t t = d->node[x].t;
        const int list = nf_is(k, kl, w.nodes) ? 1 : nf_is(k, kl, w.edges) ? 2 : !f->o->edges && nf_is(k, kl, "links") ? 3 : 0;
        if (list) { if (pass) continue; if (t != WJ_ARR) { edit_fail(f->err, f->errlen, "graph %llu: %.*s is a list", (unsigned long long)row, (int)kl, k); goto out; } if (list == 1) nodes = x; else if (edges == UINT64_MAX || list == 2) edges = x; continue; }
        if (nf_is(k, kl, "directed")) { if (t != WJ_TRUE && t != WJ_FALSE) { edit_fail(f->err, f->errlen, "graph %llu: directed is true or false", (unsigned long long)row); goto out; } way = t == WJ_TRUE ? W5G_DIRECTED : W5G_UNDIRECTED; continue; }
        if (nf_is(k, kl, "vcol") && t == WJ_OBJ) {
            uint64_t *a, *c; const uint32_t m = wj_items(d, x, &a, &c);
            for (uint32_t z = 0; z < m; z++) { const uint8_t *h = d->text + d->node[a[z]].v.s.a; const uint64_t hl = d->node[a[z]].v.s.b; const int y = d->node[c[z]].t == WJ_TRUE; if (nf_is(h, hl, "escaped")) esc = y; if (nf_is(h, hl, "numbered")) none = y; if (nf_is(h, hl, "edge ids")) eids = y; if (nf_is(h, hl, "mixed")) mixed = y; if (nf_is(h, hl, "hyper") && y) f->hyper = 1; }
            free(a); free(c);
            continue;
        }
        if (!pass) continue;
        if (nf_is(k, kl, "graph") && t == WJ_OBJ) {
            uint64_t *a, *c; const uint32_t m = wj_items(d, x, &a, &c);
            for (uint32_t z = 0; z < m; z++) nj_put(&f->row, d->text + d->node[a[z]].v.s.a, d->node[a[z]].v.s.b, d, c[z]);
            free(a); free(c);
        } else { b.n = 0; if (!nf_is(k, kl, "multigraph")) nf_s(&b, "file:"); wjb_put(&b, k, kl); nj_put(&f->row, b.p, b.n, d, x); }
    }
    if (nodes == UINT64_MAX || edges == UINT64_MAX) { edit_fail(f->err, f->errlen, "graph %llu: it has no '%s' or no '%s'", (unsigned long long)row, w.nodes, w.edges); goto out; }
    if (f->o->directed) way = f->o->directed > 0 ? W5G_DIRECTED : W5G_UNDIRECTED; else if (mixed) way = W5G_MIXED;
    if (way < 0) { way = W5G_UNDIRECTED; if (nf_note(f, "graph %llu does not say if it is directed: taken as undirected", (unsigned long long)row)) goto out; }
    for (uint64_t c = nodes + 1; c < d->node[nodes].end; c = wj_next(d, c)) if (nl_row(&g->p[0], d, c, vis, vas, 2, esc, &b)) { edit_fail(f->err, f->errlen, "graph %llu: every node is an object", (unsigned long long)row); goto out; }
    for (uint64_t c = edges + 1; c < d->node[edges].end; c = wj_next(d, c)) if (nl_row(&g->p[1], d, c, eis, eas, eids ? 4 : 3, esc, &b)) { edit_fail(f->err, f->errlen, "graph %llu: every edge is an object", (unsigned long long)row); goto out; }
    if (none) { NjCol *id = nj_find(&g->p[0], "id"); for (uint64_t r = at; id && r < id->n; r++) { if (id->c[r].t != WJ_INT || id->c[r].a != r - at) { edit_fail(f->err, f->errlen, "graph %llu: ids that are not the numbers of the nodes", (unsigned long long)row); goto out; } id->c[r] = (NjCell){WJ_NULL, 0, 0}; } }
    nj_graph_row(g, way);
    rc = 0;
out:
    free(ks); free(vs); free(b.p);
    return rc;
}
/* one JSON value, or one in each line. each(v): what is done with it */
static int nf_json(NjFile *f, int lists, int (*each)(NjFile *f, const WJDoc *d, uint64_t v)) {
    WJDoc d; wj_init(&d); d.loose = 1; d.deep = lists ? 0 : NJ_DEEP;
    int rc = -1;
    int64_t v = wj_parse(&d, f->s, f->n);
    if (v >= 0) {
        rc = 0;
        if (lists && d.node[v].t == WJ_ARR) { for (uint64_t c = (uint64_t)v + 1; c < d.node[v].end && !rc; c = wj_next(&d, c)) rc = each(f, &d, c); }
        else rc = each(f, &d, (uint64_t)v);
    } else {
        char first[200]; snprintf(first, sizeof first, "%s", d.err);
        uint64_t at = 0, n = 0;
        rc = 0;
        while (at < f->n && !rc) {
            const uint8_t *e = (const uint8_t *)memchr(f->s + at, '\n', f->n - at), *s = f->s + at;
            uint64_t l = (e ? (uint64_t)(e - f->s) : f->n) - at;
            at += l + 1;
            nf_trim(&s, &l);
            if (!l) continue;
            wj_clear(&d);
            if ((v = wj_parse(&d, s, l)) < 0) { rc = n ? edit_fail(f->err, f->errlen, "line %llu: %s", (unsigned long long)n + 1, d.err) : edit_fail(f->err, f->errlen, "%s", first); break; }
            rc = each(f, &d, (uint64_t)v); n++;
        }
        if (!rc && !n) rc = edit_fail(f->err, f->errlen, "%s", first);
    }
    wj_free(&d);
    return rc;
}
/* a \1kind that is no kind is a field again: nj_fields gives it its name back. ids that nobody has are no column */
static int nodelink_in(NjFile *f) {
    for (int z = 0; z < 3; z++) f->g.p[z].marked = 1;
    if (nf_json(f, 1, nodelink_one)) return -1;
    for (int z = 0; z < 2; z++) for (uint32_t k = 0; k < f->g.p[z].n; k++) { NjCol *c = &f->g.p[z].f[k]; c->kinds = 0; for (uint64_t r = 0; r < c->n; r++) if (c->c[r].t != WJ_NULL) c->kinds |= 1u << c->c[r].t; }
    if (nj_find(&f->g.p[0], "id") && !nj_find(&f->g.p[0], "id")->kinds) nf_drop(&f->g.p[0], "\1id");
    nf_mix(&f->g);
    return nf_wide(f);
}
/* is one of these names after its $ the name of a field? */
static int nl_taken(const NjPart *p, const char *const *w, int n) {
    for (uint32_t k = 0; k < p->n; k++) { const NjCol *c = &p->f[k]; uint32_t q = 0; while (q < c->nl && c->name[q] == '$') q++; for (int z = 0; z < n; z++) if (nf_is(c->name + q, c->nl - q, w[z])) return 1; }
    return 0;
}
static void nl_member(WJBuf *o, int *any, const uint8_t *name, uint64_t nl, const char *pre) { WJBuf t = {0}; nf_s(o, (*any)++ ? ", " : ""); nf_s(&t, pre); wjb_put(&t, name, nl); wj_quote(t.p, t.n, 1, o); nf_s(o, ": "); free(t.p); }
/* a field with one of the names by which Vcol knows its own marks again: left out where it is null */
static int nf_own(const NjCol *c) {
    static const char *const names[] = {"vcol:directed", "vcol:twin", "vcol:side", "vcol:edge"};
    for (int k = 0; k < 4; k++) if (c->nl == strlen(names[k]) && !memcmp(c->name, names[k], c->nl)) return 1;
    return c->nl > 10 && !memcmp(c->name, "vcol:edge", 9) && (c->name[9] == ':' || c->name[9] == '.');
}
static void nl_fields(WJBuf *o, int *any, const NjPart *p, uint64_t row, const char *const *w, int n) {
    for (uint32_t k = 0; k < p->n; k++) {
        const NjCol *c = &p->f[k]; uint32_t q = 0; int esc = 0;
        if (c->nl && c->name[0] == 1) continue;
        while (q < c->nl && c->name[q] == '$') q++;
        for (int z = 0; z < n; z++) esc |= nf_is(c->name + q, c->nl - q, w[z]);
        if (w && nj_at(c, row).t == WJ_NULL && nf_own(c)) continue;             /* trees (w NULL) have no such marks */
        nl_member(o, any, c->name, c->nl, esc ? "$" : "");
        if (nj_at(c, row).t == WJ_NULL) nf_s(o, "null"); else nj_json(p, nj_at(c, row), o);
    }
}
static int nf_again(const NjGraph *g, uint64_t r) {                     /* two edges between the same nodes */
    const NjCol *s = nj_find((NjPart *)&g->p[1], "source"), *d = nj_find((NjPart *)&g->p[1], "target");
    W5Map m; w5map_init(&m);
    int again = 0;
    for (uint64_t e = r ? g->ends[1][r - 1] : 0; e < g->ends[1][r] && !again; e++) {
        uint64_t two[2] = {s->c[e].a, d->c[e].a}; int added;
        if (g->way[r] == W5G_UNDIRECTED && two[0] > two[1]) { const uint64_t z = two[0]; two[0] = two[1]; two[1] = z; }
        w5map_put(&m, (const uint8_t *)two, 16, &added); again = !added;
    }
    w5map_free(&m);
    return again;
}
static int nodelink_out(NjFile *f, WJBuf *o) {
    NjGraph *g = &f->g;
    const NlNames w = nl_names(f->o);
    const char *const vis[] = {w.id, "kind"}, *const eis[] = {w.source, w.target, "kind", w.id};
    nf_unmix(g);
    NjPart *V = &g->p[0], *E = &g->p[1];
    const NjCol *id = nf_ids(g), *vk = nj_find(V, "kind"), *ek = nj_find(E, "kind"), *ei = nj_find(E, "id");
    const int ne = ei ? 4 : 3, esc = nl_taken(V, vis, 2) || nl_taken(E, eis, ne);
    if (!id && nj_find(V, "id") && nf_note(f, "ids that not every node has are left out: the nodes have numbers")) return -1;
    for (uint64_t r = 0, a = 0, e = 0; r < g->rows; a = g->ends[0][r++]) {
        const NjCol *mg = nf_field(&f->row, "multigraph");
        const NjCell m = nj_at(mg, r);
        int any = 0;
        nf_s(o, g->way[r] == W5G_UNDIRECTED ? "{\"directed\": false" : "{\"directed\": true");
        nf_s(o, (m.t == WJ_TRUE || m.t == WJ_FALSE ? m.t == WJ_TRUE : nf_again(g, r)) ? ", \"multigraph\": true" : ", \"multigraph\": false");
        const struct { int is; const char *name; } own[] = {{esc, "escaped"}, {!id, "numbered"}, {ei != NULL, "edge ids"}, {f->was[r] == W5G_MIXED, "mixed"}, {f->hyper, "hyper"}};
        for (int z = 0; z < 5; z++) if (own[z].is) { nf_s(o, any++ ? ", \"" : ", \"vcol\": {\""); nf_s(o, own[z].name); nf_s(o, "\": true"); }
        if (any) nf_s(o, "}");
        any = 0;
        nf_s(o, ", \"graph\": {");
        for (uint32_t k = 0; k < f->row.n; k++) { const NjCol *c = &f->row.f[k]; if ((c == mg && (m.t == WJ_TRUE || m.t == WJ_FALSE)) || nj_at(c, r).t == WJ_NULL) continue; nl_member(o, &any, c->name, c->nl, ""); nj_json(&f->row, nj_at(c, r), o); }
        nf_s(o, "}, "); wj_quote((const uint8_t *)w.nodes, strlen(w.nodes), 1, o); nf_s(o, ": [");
        for (uint64_t v = a; v < g->ends[0][r]; v++) {
            nf_s(o, v > a ? ", {" : "{"); any = 0;
            if (nj_at(vk, v).t != WJ_NULL) { nl_member(o, &any, (const uint8_t *)"kind", 4, ""); nj_json(V, nj_at(vk, v), o); }
            nl_fields(o, &any, V, v, vis, 2);
            nl_member(o, &any, (const uint8_t *)w.id, strlen(w.id), "");
            if (id) nj_json(V, nj_at(id, v), o); else nf_u(o, v - a);
            nf_s(o, "}");
        }
        nf_s(o, "], "); wj_quote((const uint8_t *)w.edges, strlen(w.edges), 1, o); nf_s(o, ": [");
        for (uint64_t e1 = e; e < g->ends[1][r]; e++) {
            nf_s(o, e > e1 ? ", {" : "{"); any = 0;
            if (ek) { nl_member(o, &any, (const uint8_t *)"kind", 4, ""); nj_json(E, nj_at(ek, e), o); }
            if (ei && nj_at(ei, e).t != WJ_NULL) { nl_member(o, &any, (const uint8_t *)w.id, strlen(w.id), ""); nj_json(E, nj_at(ei, e), o); }
            nl_fields(o, &any, E, e, eis, ne);
            for (int z = 0; z < 2; z++) { const uint64_t x = nj_at(nj_find(E, z ? "target" : "source"), e).a; nl_member(o, &any, (const uint8_t *)(z ? w.target : w.source), strlen(z ? w.target : w.source), ""); if (id) nj_json(V, nj_at(id, a + x), o); else nf_u(o, x); }
            nf_s(o, "}");
        }
        nf_s(o, "]}\n");
    }
    return 0;
}

/* ---- trees as nested objects */

static int nested_one(NjFile *f, const WJDoc *d, uint64_t v) {
    NjTree *t = &f->t;
    const uint64_t base = t->p.rows;
    int bad = 0;
    if (d->node[v].t == WJ_NULL) { nj_tree_row(t); f->row.rows++; return 0; }
    if (d->node[v].t == WJ_ARR) { t->many = 1; for (uint64_t c = v + 1; c < d->node[v].end && !bad; c = wj_next(d, c)) bad = nj_node(t, d, c, base, -1); } else bad = nj_node(t, d, v, base, -1);
    if (bad) NF_NO("tree %llu: a tree is an object with its fields and a list '%s' of others, or an array of them", (unsigned long long)t->rows, t->children);
    nj_tree_row(t); f->row.rows++;
    return 0;
}
static int nested_in(NjFile *f) { f->t.children = nf_or(f->o->children, "children"); return nf_json(f, 0, nested_one); }
/* the nodes stand depth first, parents before their children: what is open is a list */
static int nested_out(NjFile *f, WJBuf *o) {
    const NjTree *t = &f->t;
    const char *kids = nf_or(f->o->children, "children");
    const NjCol *kind = nj_find((NjPart *)&t->p, "kind"), *id = nj_find((NjPart *)&t->p, "id");
    NfList open = {0};
    if (nf_field(&t->p, kids)) NF_NO("'%s' is a field of these trees: the list of the children needs another name", kids);
    for (uint32_t k = 0; k < t->p.n; k++) if ((kind && nf_is(t->p.f[k].name, t->p.f[k].nl, "kind")) || (id && nf_is(t->p.f[k].name, t->p.f[k].nl, "id"))) NF_NO("the field '%.*s' has the name of the kind or the id of a node: this format cannot tell them apart", (int)t->p.f[k].nl, t->p.f[k].name);
    int had = 0;                                                        /* did the node before have fields? */
    for (uint64_t r = 0, a = 0; r < t->rows; a = t->ends[r++]) {
        if (t->many) nf_s(o, "[");
        for (uint64_t i = a; i < t->ends[r]; i++) {
            int any = 0, first = i == a || (open.n && open.v[open.n - 1] == i - 1);
            while (open.n && (int64_t)open.v[open.n - 1] - (int64_t)a != t->parent[i]) { nf_s(o, open.v[open.n - 1] == i - 1 ? "}" : "]}"); open.n--; first = 0; }
            if (first && i > a) { if (had) nf_s(o, ", "); wj_quote((const uint8_t *)kids, strlen(kids), 1, o); nf_s(o, ": ["); } else if (i > a) nf_s(o, ", ");
            nf_s(o, "{");
            if (kind) { nl_member(o, &any, (const uint8_t *)"kind", 4, ""); nj_json(&t->p, nj_at(kind, i), o); }
            if (id && nj_at(id, i).t != WJ_NULL) { nl_member(o, &any, (const uint8_t *)"id", 2, ""); nj_json(&t->p, nj_at(id, i), o); }
            nl_fields(o, &any, &t->p, i, NULL, 0);
            had = any;
            nf_add(&open, i);
        }
        for (; open.n; open.n--) nf_s(o, open.v[open.n - 1] == t->ends[r] - 1 ? "}" : "]}");
        if (t->many) nf_s(o, "]"); else if (t->ends[r] == a) nf_s(o, "null");
        nf_s(o, "\n");
    }
    free(open.v);
    return 0;
}

/* ---------------------------------------------------------------- Matrix Market: one entry of the matrix is one edge, from its row to its column */

static int mm_line(NjFile *f, uint64_t *at, const uint8_t **s, uint64_t *n) {
    if (*at >= f->n) return 0;
    const uint8_t *e = (const uint8_t *)memchr(f->s + *at, '\n', f->n - *at);
    *s = f->s + *at; *n = (e ? (uint64_t)(e - f->s) : f->n) - *at; *at += *n + 1;
    return 1;
}
static int mm_words(const uint8_t *s, uint64_t n, const uint8_t **w, uint64_t *l, int most) {
    int k = 0;
    for (uint64_t q = 0; q < n;) {
        while (q < n && nf_space(s[q])) q++;
        const uint64_t a = q;
        while (q < n && !nf_space(s[q])) q++;
        if (q > a) { if (k == most) return most + 1; w[k] = s + a; l[k++] = q - a; }
    }
    return k;
}
static int mtx_in(NjFile *f) {
    static const char *const field[] = {"real", "double", "integer", "pattern", "complex"}, *const sym[] = {"general", "symmetric", "skew-symmetric", "hermitian"};
    NjGraph *g = &f->g;
    NjPart *V = &g->p[0], *E = &g->p[1];
    const uint8_t *s, *w[8]; uint64_t n, l[8], at = 0, line = 1;
    WJBuf t = {0}, note = {0};
    int fi = 0, sy = 0, rc = -1, notes = 0; int64_t size[3], v;
    for (int z = 0; z < 3; z++) g->p[z].marked = 1;
    if (!mm_line(f, &at, &s, &n) || mm_words(s, n, w, l, 5) != 5 || !nf_like(w[0], l[0], "%%matrixmarket") || !nf_like(w[1], l[1], "matrix")) NF_NO("this is no Matrix Market file: its first line is '%%%%MatrixMarket matrix ..'");
    if (nf_like(w[2], l[2], "array")) NF_NO("a dense matrix (array) has an entry for every pair of nodes: that is a matrix column, not a graph");
    while (fi < 5 && !nf_like(w[3], l[3], field[fi])) fi++;
    while (sy < 4 && !nf_like(w[4], l[4], sym[sy])) sy++;
    if (!nf_like(w[2], l[2], "coordinate") || fi == 5 || sy == 4) NF_NO("line 1: coordinate, then real, integer, pattern or complex, then general, symmetric, skew-symmetric or hermitian");
    int k = 0;
    while (mm_line(f, &at, &s, &n)) {
        line++;
        if (n && *s == '%') { if (n > 1 && s[n - 1] == '\r') n--; if (notes++) wjb_put(&note, "\n", 1); wjb_put(&note, s + 1, n - 1); continue; }
        if ((k = mm_words(s, n, w, l, 3))) break;
    }
    if (k != 3) { edit_fail(f->err, f->errlen, "line %llu: rows, columns and entries of the matrix", (unsigned long long)line); goto out; }
    for (int z = 0; z < 3; z++) if (nf_whole(w[z], l[z], &size[z], &t) != 1 || size[z] < 0) { edit_fail(f->err, f->errlen, "line %llu: these are no sizes", (unsigned long long)line); goto out; }
    const int two = size[0] != size[1];                                 /* not square: rows and columns are different things */
    if (sy && two) { edit_fail(f->err, f->errlen, "a symmetric matrix is square"); goto out; }
    const uint64_t most = default_limit() / 64;
    if ((uint64_t)size[0] > most || (uint64_t)size[1] > most) { edit_fail(f->err, f->errlen, "the matrix has more rows or columns than the limit"); goto out; }
    V->rows = (uint64_t)size[0] + (two ? (uint64_t)size[1] : 0);
    if (two) { const uint32_t c = nf_col(V, "\1kind"); for (uint64_t r = 0; r < V->rows; r++) nj_set(V, c, r, WJ_STR, 0, r < (uint64_t)size[0] ? "row" : "column", r < (uint64_t)size[0] ? 3 : 6); }
    const uint32_t cs = nf_col(E, "\1source"), cd = nf_col(E, "\1target"), cw = fi == 3 ? 0 : nf_col(E, fi == 4 ? "real" : "weight"), ci = fi == 4 ? nf_col(E, "imag") : 0;
    if (fi != 3) strcpy(E->f[cw].type, fi == 2 ? "i64" : "f64");
    if (fi == 4) strcpy(E->f[ci].type, "f64");
    while (mm_line(f, &at, &s, &n)) {
        line++;
        const int m = mm_words(s, n, w, l, 4);
        if (!m || *w[0] == '%') continue;
        int64_t ij[2];
        if (m != (fi == 3 ? 2 : fi == 4 ? 4 : 3) || nf_whole(w[0], l[0], &ij[0], &t) != 1 || nf_whole(w[1], l[1], &ij[1], &t) != 1 || ij[0] < 1 || ij[0] > size[0] || ij[1] < 1 || ij[1] > size[1]) { edit_fail(f->err, f->errlen, "line %llu: row, column%s", (unsigned long long)line, fi == 3 ? ", within the size of the matrix" : " and value, within the size of the matrix"); goto out; }
        if (sy && ij[0] < ij[1]) { edit_fail(f->err, f->errlen, "line %llu: above the diagonal, where a symmetric matrix has no entries", (unsigned long long)line); goto out; }
        const uint64_t e = E->rows++;
        /* without direction the smaller number comes first */
        nj_set(E, cs, e, WJ_INT, (uint64_t)(sy ? ij[1] - 1 : ij[0] - 1), NULL, 0); nj_set(E, cd, e, WJ_INT, (uint64_t)(sy ? ij[0] - 1 : ij[1] - 1 + (two ? size[0] : 0)), NULL, 0);
        if (fi != 3 && nf_put(E, cw, e, fi == 2 ? 'i' : 'f', w[2], l[2], &t)) { edit_fail(f->err, f->errlen, "line %llu: this is no value", (unsigned long long)line); goto out; }
        if (fi == 4 && nf_put(E, ci, e, 'f', w[3], l[3], &t)) { edit_fail(f->err, f->errlen, "line %llu: this is no value", (unsigned long long)line); goto out; }
    }
    if (E->rows != (uint64_t)size[2]) { edit_fail(f->err, f->errlen, "%lld entries are promised and %llu are there", (long long)size[2], (unsigned long long)E->rows); goto out; }
    (void)v;
    f->row.rows = 1;
    if (sy > 1) nf_text(&f->row, "symmetry", sym[sy], strlen(sym[sy]));
    if (notes) nf_text(&f->row, "comment", note.p ? (const char *)note.p : "", note.n);
    nj_graph_row(g, sy ? W5G_UNDIRECTED : W5G_DIRECTED);
    rc = 0;
out:
    free(t.p); free(note.p);
    return rc;
}
static int nf_only(NjFile *f, const NjPart *p, const char *what, const NjCol *const *kept, int n) {      /* fields that have no place */
    WJBuf t = {0}; int m = 0, rc;
    for (uint32_t k = 0; k < p->n; k++) {
        const NjCol *c = &p->f[k]; int z = 0;
        const uint32_t own = c->nl && c->name[0] == 1;
        while (z < n && kept[z] != c) z++;
        if (z < n || !c->kinds || (own && !nf_is(c->name + 1, c->nl - 1, "id") && !nf_is(c->name + 1, c->nl - 1, "kind"))) continue;
        nf_s(&t, m++ ? ", " : ""); wjb_put(&t, c->name + own, c->nl - own);
    }
    rc = m ? nf_note(f, "%s: %.*s left out, this format has no place for %s", what, (int)(t.n > 300 ? 300 : t.n), (const char *)t.p, m > 1 ? "them" : "it") : 0;
    free(t.p);
    return rc;
}
static int nf_number_col(const NjPart *p, const NjCol *c) { (void)p; return c && c->kinds && NJ_ONLY(c, NJ_B(WJ_INT) | NJ_B(WJ_FLOAT)); }
static int mtx_out(NjFile *f, WJBuf *o) {
    NjGraph *g = &f->g;
    if (g->rows != 1) NF_NO("a Matrix Market file holds one matrix: choose one row");
    nf_unmix(g);
    NjPart *V = &g->p[0], *E = &g->p[1];
    const NjCol *w = nf_field(E, nf_or(f->o->weight, "weight")), *re = nf_field(E, "real"), *im = nf_field(E, "imag"), *kind = nj_find(V, "kind"), *s = nj_find(E, "source"), *d = nj_find(E, "target"), *sy = nf_field(&f->row, "symmetry"), *co = nf_field(&f->row, "comment");
    if (f->o->weight && !w) NF_NO("the edges have no field '%s'", f->o->weight);
    const int complex = !w && nf_number_col(E, re) && nf_number_col(E, im) && nj_full(re, E->rows) && nj_full(im, E->rows), sym = g->way[0] == W5G_UNDIRECTED;
    if (w && (!nf_number_col(E, w) || !nj_full(w, E->rows))) { if (f->o->weight || f->o->strict) NF_NO("'%.*s' is not a number on every edge", (int)w->nl, w->name); w = NULL; }
    if (!w && !complex && E->rows && nf_note(f, "the edges have no weight: a pattern without values")) return -1;
    /* rows and columns of a matrix that is not square */
    uint64_t rows = V->rows, cut = 0;
    if (kind && nj_full(kind, V->rows)) {
        while (cut < rows && kind->c[cut].b == 3 && !memcmp(V->text.p + kind->c[cut].a, "row", 3)) cut++;
        uint64_t r = cut;
        while (r < rows && kind->c[r].b == 6 && !memcmp(V->text.p + kind->c[r].a, "column", 6)) r++;
        if (r < rows) cut = 0;
        for (uint64_t e = 0; e < E->rows && cut; e++) if (s->c[e].a >= cut || d->c[e].a < cut) cut = 0;
        if (sym) cut = 0;
    }
    const int two = cut > 0;
    const NjCol *const ve[] = {w ? w : complex ? re : NULL, complex ? im : NULL}, *const vv[] = {two ? kind : NULL}, *const vr[] = {sy, co};
    if (nf_only(f, V, "nodes", vv, 1) || nf_only(f, E, "edges", ve, 2) || nf_only(f, &f->row, "the graph", vr, 2)) return -1;
    const NjCell sc = nj_at(sy, 0), cc = nj_at(co, 0);
    const int skew = sym && sc.t == WJ_STR && nf_is(f->row.text.p + sc.a, sc.b, "skew-symmetric"), her = sym && complex && sc.t == WJ_STR && nf_is(f->row.text.p + sc.a, sc.b, "hermitian");
    nf_s(o, "%%MatrixMarket matrix coordinate "); nf_s(o, w ? w->kinds == NJ_B(WJ_INT) ? "integer" : "real" : complex ? "complex" : "pattern"); nf_s(o, sym ? skew ? " skew-symmetric\n" : her ? " hermitian\n" : " symmetric\n" : " general\n");
    if (cc.t == WJ_STR) { nf_s(o, "%"); for (uint64_t k = 0; k < cc.b; k++) { const uint8_t c = f->row.text.p[cc.a + k]; wjb_put(o, &c, 1); if (c == '\n') nf_s(o, "%"); } nf_s(o, "\n"); }
    nf_u(o, two ? cut : rows); nf_s(o, " "); nf_u(o, two ? rows - cut : rows); nf_s(o, " "); nf_u(o, E->rows); nf_s(o, "\n");
    for (uint64_t e = 0; e < E->rows; e++) {
        uint64_t i = s->c[e].a, j = d->c[e].a;
        if (sym && i < j) { const uint64_t z = i; i = j; j = z; }
        nf_u(o, i + 1); nf_s(o, " "); nf_u(o, (two ? j - cut : j) + 1);
        const NjCol *const v[2] = {w ? w : complex ? re : NULL, complex ? im : NULL};
        for (int z = 0; z < 2; z++) if (v[z]) { const NjCell c = v[z]->c[e]; double x; memcpy(&x, &c.a, 8); nf_s(o, " "); if (c.t == WJ_FLOAT) nf_float(x, o); else nj_json(E, c, o); }
        nf_s(o, "\n");
    }
    return 0;
}

/* ---------------------------------------------------------------- Newick, and NEXUS around it */

typedef struct { NjFile *f; uint64_t at, end; const W5Map *names; WJBuf *to; const uint64_t *tends; WJBuf t; NfList up; } Nwk;     /* names: of a TRANSLATE, their long forms in to */
static int nwk_bad(Nwk *w, const char *what) {
    uint64_t line = 1;
    for (uint64_t k = 0; k < w->at && k < w->f->n; k++) line += w->f->s[k] == '\n';
    return edit_fail(w->f->err, w->f->errlen, "line %llu, tree %llu: %s", (unsigned long long)line, (unsigned long long)w->f->t.rows, what);
}
static int nwk_special(uint8_t c) { return c == '(' || c == ')' || c == '[' || c == ']' || c == ':' || c == ';' || c == ',' || c == '\'' || nf_space(c); }
/* spacing and [comments], which may hold others. note: gets their text */
static int nwk_skip(Nwk *w, WJBuf *note) {
    const uint8_t *s = w->f->s;
    while (w->at < w->end) {
        if (nf_space(s[w->at])) { w->at++; continue; }
        if (s[w->at] != '[') return 0;
        const uint64_t a = w->at + 1; uint64_t deep = 0, q = w->at;
        do { if (q == w->end) return nwk_bad(w, "a comment without an end"); deep += s[q] == '['; deep -= s[q] == ']'; q++; } while (deep);
        if (note) { if (note->n) wjb_put(note, "][", 2); wjb_put(note, s + a, q - 1 - a); }
        w->at = q;
    }
    return 0;
}
/* a name, with '' for ' inside quotation marks, _ for a blank outside. NEXUS words keep their _ */
static int nwk_name(Nwk *w, int word) {
    const uint8_t *s = w->f->s;
    w->t.n = 0;
    if (s[w->at] == '\'') {
        for (w->at++;; w->at++) {
            if (w->at >= w->end) return nwk_bad(w, "a quotation mark without the other one");
            if (s[w->at] == '\'') { if (w->at + 1 < w->end && s[w->at + 1] == '\'') w->at++; else break; }
            wjb_put(&w->t, s + w->at, 1);
        }
        w->at++;
        return 0;
    }
    while (w->at < w->end && !nwk_special(s[w->at]) && !(word && s[w->at] == '=')) { const uint8_t c = s[w->at++]; wjb_put(&w->t, !word && c == '_' ? (const uint8_t *)" " : &c, 1); }
    return w->t.n ? 0 : nwk_bad(w, "a sign that does not belong there");
}
static int nwk_tree(Nwk *w, WJBuf *before) {
    NjTree *t = &w->f->t; NjPart *p = &t->p;
    const uint8_t *s = w->f->s;
    const uint64_t base = p->rows;
    const uint32_t cn = nf_col(p, nf_or(w->f->o->name, "name")), cl = nf_col(p, nf_or(w->f->o->length, "length"));
    uint64_t last = UINT64_MAX;                                         /* the node that a length or a name belongs to */
    int want = 1, named = 0, longer = 0, rc = -1;                       /* want: a node has to come */
    WJBuf note = {0}, num = {0};
    if (cn == cl) return nwk_bad(w, "names and lengths need two fields");
    memcpy(p->f[cn].type, "text", 5); memcpy(p->f[cl].type, "f64", 4);
    w->up.n = 0;
#define NWK_NODE() do { last = nj_tree_node(t, w->up.n ? (int64_t)(w->up.v[w->up.n - 1] - base) : -1); named = longer = 0; want = 0; } while (0)
    if (nwk_skip(w, before)) goto out;
    for (;;) {
        note.n = 0;
        if (nwk_skip(w, &note)) goto out;
        if (note.n) { NjPart *q = last == UINT64_MAX || want ? NULL : p; if (q) { const uint32_t c = nf_col(p, "comment"); const NjCell was = nj_at(&p->f[c], last); WJBuf b = {0}; if (was.t == WJ_STR) { wjb_put(&b, p->text.p + was.a, was.b); wjb_put(&b, "][", 2); } wjb_put(&b, note.p, note.n); nj_set(p, c, last, WJ_STR, 0, b.p, b.n); free(b.p); } else if (nf_note(w->f, "a comment before a node is left out: [%.*s]", (int)(note.n > 60 ? 60 : note.n), note.p)) goto out; }
        if (w->at >= w->end) { nwk_bad(w, "a tree without its ;"); goto out; }
        const uint8_t c = s[w->at];
        if (c == '(') { if (!want) { nwk_bad(w, "a ( after a node"); goto out; } NWK_NODE(); nf_add(&w->up, last); want = 1; w->at++; }
        else if (c == ',' || c == ')') {
            if (!w->up.n) { nwk_bad(w, "a , or ) outside of the brackets"); goto out; }
            if (want) NWK_NODE();
            if (c == ',') want = 1; else { last = w->up.v[--w->up.n]; named = longer = 0; }
            w->at++;
        } else if (c == ';') {
            if (w->up.n) { nwk_bad(w, "a ( without its )"); goto out; }
            if (last == UINT64_MAX) { nwk_bad(w, "a ; without a tree"); goto out; }
            w->at++;
            break;
        } else if (c == ':') {
            if (want) NWK_NODE();
            if (longer++) { nwk_bad(w, "two lengths for one node"); goto out; }
            w->at++;
            if (nwk_skip(w, &note)) goto out;
            const uint64_t a = w->at;
            while (w->at < w->end && !nwk_special(s[w->at])) w->at++;
            if (nf_put(p, cl, last, 'f', s + a, w->at - a, &num)) { nwk_bad(w, "a length that is no number"); goto out; }
            if (note.n) nj_set(p, nf_col(p, "comment"), last, WJ_STR, 0, note.p, note.n);
        } else {
            if (want) NWK_NODE();
            if (named++ || longer) { nwk_bad(w, "two names for one node, or a name after its length"); goto out; }
            if (nwk_name(w, 0)) goto out;
            const int64_t k = w->names ? w5map_get(w->names, w->t.p ? w->t.p : (const uint8_t *)"", w->t.n) : -1;
            if (k >= 0) { const uint64_t a = k ? w->tends[k - 1] : 0; nj_set(p, cn, last, WJ_STR, 0, w->to->p + a, w->tends[k] - a); }
            else nj_set(p, cn, last, WJ_STR, 0, w->t.p, w->t.n);
        }
    }
#undef NWK_NODE
    nj_tree_row(t);
    rc = 0;
out:
    free(note.p); free(num.p);
    return rc;
}
/* what stands before a tree: [&R] rooted, [&U] not */
static void nwk_about(NjFile *f, const WJBuf *b, int rooted) {
    f->row.rows = f->t.rows;
    int r = rooted; uint64_t k = 0;
    if (b->n >= 2 && b->p[0] == '&' && (b->n == 2 || b->p[2] == ']')) { const uint8_t c = b->p[1] | 32; if (c == 'r') r = 1; else if (c == 'u') r = 0; if (c == 'r' || c == 'u') k = b->n == 2 ? 2 : 4; }
    if (r >= 0) nj_set(&f->row, nf_col(&f->row, "rooted"), f->row.rows - 1, r ? WJ_TRUE : WJ_FALSE, 0, NULL, 0);
    if (b->n > k) nf_text(&f->row, "comment", b->p + k, b->n - k);
}
static int newick_in(NjFile *f) {
    Nwk w = {.f = f, .end = f->n};
    WJBuf b = {0};
    int rc = -1;
    f->t.p.marked = 1;
    for (;;) {
        b.n = 0;
        if (nwk_skip(&w, &b)) goto out;
        if (w.at >= w.end) { if (b.n && nf_note(f, "a comment after the last tree is left out")) goto out; break; }
        if (nwk_tree(&w, &b)) goto out;
        nwk_about(f, &b, -1);
    }
    if (!f->t.rows) { nwk_bad(&w, "there is no tree"); goto out; }
    rc = 0;
out:
    free(b.p); free(w.t.p); free(w.up.v);
    return rc;
}
static int nex_end(Nwk *w) {                                            /* to the ; of a command, over names in quotation marks and comments */
    while (w->at < w->end) {
        const uint8_t c = w->f->s[w->at];
        if (c == ';') { w->at++; return 0; }
        if (c == '[') { if (nwk_skip(w, NULL)) return -1; }
        else if (c == '\'') { if (nwk_name(w, 1)) return -1; }
        else w->at++;
    }
    return nwk_bad(w, "a command without its ;");
}
static int nexus_in(NjFile *f) {
    Nwk w = {.f = f, .end = f->n};
    WJBuf b = {0}, to = {0}, name = {0}; NfList tends = {0}; W5Map m; w5map_init(&m);
    int rc = -1, in = 0;
    f->t.p.marked = 1;
    if (f->n < 6 || !nf_like(f->s, 6, "#nexus")) NF_NO("this is no NEXUS file: it begins with #NEXUS");
    w.at = 6;
#define NEX_BAD(what) do { nwk_bad(&w, what); goto out; } while (0)
    for (;;) {
        if (nwk_skip(&w, NULL)) goto out;
        if (w.at >= w.end) break;
        if (f->s[w.at] == ';') { w.at++; continue; }
        if (nwk_name(&w, 1)) goto out;
#define NEX_IS(x) nf_like(w.t.p, w.t.n, x)
        if (NEX_IS("begin")) {
            if (in) NEX_BAD("a block inside a block");
            if (nwk_skip(&w, NULL)) goto out;
            if (w.at >= w.end || nwk_name(&w, 1)) goto out;
            in = NEX_IS("trees") ? 1 : 2;
            if (in == 2 && nf_note(f, "the block %.*s is left out: only trees are read", (int)(w.t.n > 60 ? 60 : w.t.n), w.t.p)) goto out;
            if (nex_end(&w)) goto out;
            w5map_free(&m); w5map_init(&m); to.n = 0; tends.n = 0;
        } else if (NEX_IS("end") || NEX_IS("endblock")) { if (!in) NEX_BAD("an end without a begin"); in = 0; if (nex_end(&w)) goto out; }
        else if (in != 1) { if (!in) NEX_BAD("a command outside of the blocks"); if (nex_end(&w)) goto out; }
        else if (NEX_IS("translate")) {
            for (int first = 1;; first = 0) {
                if (nwk_skip(&w, NULL)) goto out;
                if (w.at < w.end && f->s[w.at] == ';') { w.at++; break; }                 /* some programs end the list with a , */
                (void)first;
                int added;
                if (w.at >= w.end || nwk_name(&w, 0)) goto out;
                w5map_put(&m, w.t.p ? w.t.p : (const uint8_t *)"", w.t.n, &added);
                if (!added) NEX_BAD("a short name twice in translate");
                if (nwk_skip(&w, NULL)) goto out;
                if (w.at >= w.end || nwk_name(&w, 0)) goto out;
                wjb_put(&to, w.t.p, w.t.n); nf_add(&tends, to.n);
                if (nwk_skip(&w, NULL)) goto out;
                if (w.at < w.end && f->s[w.at] == ',') w.at++; else if (w.at >= w.end || f->s[w.at] != ';') NEX_BAD("translate: short name, long name, a comma");
            }
        } else if (NEX_IS("tree") || NEX_IS("utree")) {
            const int un = NEX_IS("utree");
            if (nwk_skip(&w, NULL)) goto out;
            const int star = w.at < w.end && f->s[w.at] == '*';
            if (star) { w.at++; if (nwk_skip(&w, NULL)) goto out; }
            if (w.at >= w.end || nwk_name(&w, 1)) goto out;
            name.n = 0; wjb_put(&name, w.t.p, w.t.n);
            if (nwk_skip(&w, NULL)) goto out;
            if (w.at >= w.end || f->s[w.at] != '=') NEX_BAD("tree NAME = ..");
            w.at++; b.n = 0; w.names = &m; w.to = &to; w.tends = tends.v;
            if (nwk_tree(&w, &b)) goto out;
            nwk_about(f, &b, un ? 0 : -1);
            nf_text(&f->row, "name", name.p, name.n);
            if (star) nj_set(&f->row, nf_col(&f->row, "default"), f->row.rows - 1, WJ_TRUE, 0, NULL, 0);
        } else { if (nf_note(f, "the command %.*s in the block of trees is left out", (int)(w.t.n > 60 ? 60 : w.t.n), w.t.p) || nex_end(&w)) goto out; }
    }
    if (in) NEX_BAD("a block without its end");
    if (!f->t.rows) NEX_BAD("there is no tree");
    rc = 0;
#undef NEX_IS
#undef NEX_BAD
out:
    if (rc && !*f->err) nwk_bad(&w, "it ends too early");
    free(b.p); free(to.p); free(name.p); free(tends.v); free(w.t.p); free(w.up.v); w5map_free(&m);
    return rc;
}
static int nwk_put(NjFile *f, const uint8_t *s, uint64_t n, int word, WJBuf *o) {
    int plain = n > 0;
    if (!wj_utf8(s, n)) NF_NO("a name that is no text");
    for (uint64_t k = 0; k < n; k++) { if (s[k] == '\n' || s[k] == '\r' || s[k] < 0x20) NF_NO("a name with an end of line or a control character: Newick has none"); if (nwk_special(s[k]) || s[k] == '_' || (word && s[k] == '=')) plain = 0; }
    if (plain) { wjb_put(o, s, n); return 0; }
    nf_s(o, "'");
    for (uint64_t k = 0; k < n; k++) { if (s[k] == '\'') nf_s(o, "'"); wjb_put(o, s + k, 1); }
    nf_s(o, "'");
    return 0;
}
static int newick_print(NjFile *f, int nexus, WJBuf *o) {
    NjTree *t = &f->t; NjPart *p = &t->p;
    const NjCol *id = nj_find(p, "id"), *name = nf_field(p, nf_or(f->o->name, "name")), *len = nf_field(p, nf_or(f->o->length, "length")), *note = nf_field(p, "comment"), *an = nf_field(&f->row, "name"), *ar = nf_field(&f->row, "rooted"), *ac = nf_field(&f->row, "comment"), *ad = nf_field(&f->row, "default");
    WJBuf x = {0};
    NfList up = {0};
    int rc = -1;
    if ((f->o->name && !name) || (f->o->length && !len)) NF_NO("the nodes have no field '%s'", f->o->name && !name ? f->o->name : f->o->length);
    if (!name) name = id;
    if (name && (name->kinds & ~(NJ_B(WJ_STR) | NJ_B(WJ_INT) | NJ_B(WJ_BIG)))) NF_NO("the names of the nodes are neither texts nor whole numbers");
    if (len && !nf_number_col(p, len)) { if (f->o->length) NF_NO("'%s' is no number", f->o->length); if (len->kinds) len = NULL; }
    if (note && !nf_text_col(note)) note = NULL;
    for (uint64_t r = 0; note && r < note->n; r++) if (note->c[r].t == WJ_STR) { int64_t deep = 0; for (uint64_t k = 0; k < note->c[r].b && deep >= 0; k++) deep += p->text.p[note->c[r].a + k] == '[' ? 1 : p->text.p[note->c[r].a + k] == ']' ? -1 : 0; if (deep < -1 || deep > 0) { note = NULL; break; } }
    const NjCol *const kn[] = {name, len, note}, *const ka[] = {nexus ? an : NULL, ar, ac, nexus ? ad : NULL};
    if (nf_only(f, p, "nodes", kn, 3) || nf_only(f, &f->row, "the tree", ka, 4)) return -1;
    if (nexus) nf_s(o, "#NEXUS\nbegin trees;\n");
    for (uint64_t r = 0, a = 0; r < t->rows; a = t->ends[r++]) {
        const NjCell rt = nj_at(ar, r), co = nj_at(ac, r), nm = nj_at(an, r);
        if (t->ends[r] == a) { edit_fail(f->err, f->errlen, "row %llu: an empty tree has no form here", (unsigned long long)r); goto out; }
        if (nexus) { nf_s(o, nj_at(ad, r).t == WJ_TRUE ? "  tree * " : "  tree "); if (nm.t == WJ_STR && nm.b) { if (nwk_put(f, f->row.text.p + nm.a, nm.b, 1, o)) goto out; } else { nf_s(o, "tree"); nf_u(o, r + 1); } nf_s(o, " = "); }
        if (rt.t == WJ_TRUE || rt.t == WJ_FALSE) nf_s(o, rt.t == WJ_TRUE ? "[&R] " : "[&U] ");
        if (co.t == WJ_STR) { nf_s(o, "["); wjb_put(o, f->row.text.p + co.a, co.b); nf_s(o, "] "); }
        up.n = 0;
#define NWK_LABEL(i_) do { const NjCell n_ = nj_at(name, i_), l_ = nj_at(len, i_), c_ = nj_at(note, i_); \
            if (n_.t != WJ_NULL) { x.n = 0; nf_cell(p, n_, &x); if (nwk_put(f, x.p, x.n, 0, o)) goto out; } \
            if (c_.t == WJ_STR && l_.t == WJ_NULL) { nf_s(o, "["); wjb_put(o, p->text.p + c_.a, c_.b); nf_s(o, "]"); } \
            if (l_.t != WJ_NULL) { double v_; memcpy(&v_, &l_.a, 8); if (l_.t == WJ_FLOAT && !isfinite(v_)) { edit_fail(f->err, f->errlen, "a length that is no number"); goto out; } nf_s(o, ":"); nj_json(p, l_, o); if (c_.t == WJ_STR) { nf_s(o, "["); wjb_put(o, p->text.p + c_.a, c_.b); nf_s(o, "]"); } } } while (0)
        for (uint64_t i = a; i < t->ends[r]; i++) {
            if (i > a && t->parent[i] < 0) { edit_fail(f->err, f->errlen, "row %llu: a tree here has one root", (unsigned long long)r); goto out; }
            if (i > a && t->parent[i] != (int64_t)(i - 1 - a)) {       /* not the first child: close what is above */
                NWK_LABEL(i - 1);
                while (up.n && up.v[up.n - 1] != (uint64_t)t->parent[i] + a) { up.n--; nf_s(o, ")"); NWK_LABEL(up.v[up.n]); }
                nf_s(o, ",");
            } else if (i > a) { nf_s(o, "("); nf_add(&up, i - 1); }
        }
        NWK_LABEL(t->ends[r] - 1);
        while (up.n) { up.n--; nf_s(o, ")"); NWK_LABEL(up.v[up.n]); }
        nf_s(o, ";\n");
    }
    if (nexus) nf_s(o, "end;\n");
    rc = 0;
#undef NWK_LABEL
out:
    free(x.p); free(up.v);
    return rc;
}

/* ---------------------------------------------------------------- DOT, only written: what others draw */

static int dot_put(NjFile *f, const uint8_t *s, uint64_t n, WJBuf *o) {
    if (memchr(s ? s : (const uint8_t *)"", 0, n)) NF_NO("a text with a zero byte: DOT has none");
    nf_s(o, "\"");
    for (uint64_t k = 0; k < n; k++) nf_s(o, s[k] == '"' ? "\\\"" : s[k] == '\\' ? "\\\\" : (const char[]){(char)s[k], 0});
    nf_s(o, "\"");
    return 0;
}
static int dot_fields(NjFile *f, const NjPart *p, uint64_t row, int none, const char *id, WJBuf *o) {
    WJBuf t = {0};
    int any = 0, rc = 0;
    for (uint32_t k = 0; k < p->n && !rc; k++) {
        const NjCol *c = &p->f[k]; const NjCell e = nj_at(c, row); const uint32_t own = c->nl && c->name[0] == 1;
        if (e.t == WJ_NULL || (own && !nf_is(c->name + 1, c->nl - 1, "kind") && !(id && nf_is(c->name + 1, c->nl - 1, "id")))) continue;
        nf_s(o, any++ ? ", " : " [");
        t.n = 0; nf_cell(p, e, &t);
        rc = dot_put(f, c->name + own, c->nl - own, o);
        nf_s(o, "=");
        if (!rc) rc = dot_put(f, t.p, t.n, o);
    }
    if (none) nf_s(o, any++ ? ", dir=none" : " [dir=none");
    if (any) nf_s(o, "]");
    free(t.p);
    return rc;
}
static int dot_out(NjFile *f, int tree, WJBuf *o) {
    NjGraph *g = &f->g; NjTree *t = &f->t;
    NjPart *V = tree ? &t->p : &g->p[0], *E = &g->p[1];
    const uint64_t rows = tree ? t->rows : g->rows;
    const NjCol *id = tree ? nj_find(V, "id") : nf_ids(g);
    if (id && !nj_full(id, V->rows)) id = NULL;
    WJBuf x = {0};
    int rc = -1;
#define DOT_ID(v_) do { if (id) { x.n = 0; nf_cell(V, nj_at(id, a + (v_)), &x); if (dot_put(f, x.p, x.n, o)) goto out; } else nf_u(o, v_); } while (0)
    for (uint64_t r = 0, a = 0, e = 0; r < rows; a = tree ? t->ends[r] : g->ends[0][r], r++) {
        const int dir = tree || g->way[r] != W5G_UNDIRECTED;
        const uint64_t last = tree ? t->ends[r] : g->ends[0][r];
        nf_s(o, dir ? "digraph {\n" : "graph {\n");
        for (uint32_t k = 0; k < f->row.n; k++) { const NjCell c = nj_at(&f->row.f[k], r); if (c.t == WJ_NULL) continue; x.n = 0; nf_cell(&f->row, c, &x); nf_s(o, "  "); if (dot_put(f, f->row.f[k].name, f->row.f[k].nl, o)) goto out; nf_s(o, "="); if (dot_put(f, x.p, x.n, o)) goto out; nf_s(o, ";\n"); }
        for (uint64_t v = 0; v < last - a; v++) { nf_s(o, "  "); DOT_ID(v); if (dot_fields(f, V, a + v, 0, id ? NULL : "id", o)) goto out; nf_s(o, ";\n"); }
        if (tree) for (uint64_t v = 0; v < last - a; v++) { if (t->parent[a + v] < 0) continue; nf_s(o, "  "); DOT_ID((uint64_t)t->parent[a + v]); nf_s(o, " -> "); DOT_ID(v); nf_s(o, ";\n"); }
        else for (; e < g->ends[1][r]; e++) {
            nf_s(o, "  "); DOT_ID(nj_at(nj_find(E, "source"), e).a); nf_s(o, dir ? " -> " : " -- "); DOT_ID(nj_at(nj_find(E, "target"), e).a);
            if (dot_fields(f, E, e, dir && !nf_way(g, r, e), "id", o)) goto out;
            nf_s(o, ";\n");
        }
        nf_s(o, "}\n");
    }
    rc = 0;
#undef DOT_ID
out:
    free(x.p);
    return rc;
}

/* ---------------------------------------------------------------- tables: edges with two columns of ids, nodes with one, trees with the id of the parent */

static void csv_text(const NjPart *p, NjCell e, WJBuf *o) {
    WJBuf t = {0};
    if (e.t == WJ_NULL) return;
    nf_cell(p, e, &t);
    if (!t.n) nf_s(o, "\"\""); else csv_cell(o, t.p, t.n, 0);           /* a text without letters is no null */
    free(t.p);
}
/* the names of the fields with a comma before each, and one row of them */
static int csv_head(NjFile *f, const NjPart *p, const char *const *taken, int n, WJBuf *o) {
    for (uint32_t k = 0; k < p->n; k++) {
        const NjCol *c = &p->f[k];
        if (c->nl && c->name[0] == 1) continue;
        for (int z = 0; z < n; z++) if (nf_is(c->name, c->nl, taken[z])) NF_NO("the field '%s' has the name of a column that this table needs for itself", taken[z]);
        nf_s(o, ","); csv_cell(o, c->name, c->nl, 0);
    }
    return 0;
}
static void csv_row(const NjPart *p, uint64_t row, WJBuf *o) { for (uint32_t k = 0; k < p->n; k++) { if (p->f[k].nl && p->f[k].name[0] == 1) continue; nf_s(o, ","); csv_text(p, nj_at(&p->f[k], row), o); } }
static int table_out(NjFile *f, int which, WJBuf *o) {                  /* which 0: edges, 1: nodes, 2: a tree */
    NjGraph *g = &f->g; NjTree *t = &f->t;
    NjPart *V = which == 2 ? &t->p : &g->p[0], *E = &g->p[1];
    const char *is[5] = {nf_or(f->o->source, "source"), nf_or(f->o->target, "target")}; int n = 0;
    const NjCol *id = which == 2 ? nj_find(V, "id") : nf_ids(g), *kind = nj_find(which ? V : E, "kind"), *ei = which ? NULL : nj_find(E, "id");
    if ((which == 2 ? t->rows : g->rows) != 1) NF_NO("such a table holds one %s: choose one row", which == 2 ? "tree" : "graph");
    if (nf_only(f, &f->row, "the row", NULL, 0)) return -1;
    if (id && !nj_full(id, V->rows)) id = NULL;
    int mixed = 0;
    if (!which) { n = 2; mixed = g->way[0] == W5G_MIXED; if (kind) is[n++] = "kind"; if (ei) is[n++] = "id"; if (mixed) is[n++] = "directed"; }
    else { is[n++] = nf_or(f->o->id, "id"); if (which == 2) is[n++] = nf_or(f->o->parent, "parent"); if (kind) is[n++] = "kind"; }
    for (int z = 0; z < n; z++) { if (z) nf_s(o, ","); csv_cell(o, (const uint8_t *)is[z], strlen(is[z]), 0); }
    if (csv_head(f, which ? V : E, is, n, o)) return -1;
    nf_s(o, "\n");
#define CSV_ID(v_) do { if (id) csv_text(V, nj_at(id, v_), o); else nf_u(o, v_); } while (0)
    for (uint64_t r = 0; r < (which ? V->rows : E->rows); r++) {
        if (which) { CSV_ID(r); if (which == 2) { nf_s(o, ","); if (t->parent[r] >= 0) CSV_ID((uint64_t)t->parent[r]); } }
        else { CSV_ID(nj_at(nj_find(E, "source"), r).a); nf_s(o, ","); CSV_ID(nj_at(nj_find(E, "target"), r).a); }
        if (kind) { nf_s(o, ","); csv_text(which ? V : E, nj_at(kind, r), o); }
        if (ei) { nf_s(o, ","); csv_text(E, nj_at(ei, r), o); }
        if (mixed) nf_s(o, nf_way(g, 0, r) ? ",true" : ",false");
        csv_row(which ? V : E, r, o);
        nf_s(o, "\n");
    }
#undef CSV_ID
    if (which == 0 && nf_only(f, V, "nodes", (const NjCol *const[]){id}, 1)) return -1;
    return 0;
}

/* columns that a caller has read, from CSV, JSON lines or anywhere else, -> graphs and trees. The columns keep their types */
static const W5In *tb_col(const W5In *c, uint32_t n, const char *name) { for (uint32_t k = 0; k < n; k++) if (nf_is(c[k].name, c[k].name_len, name)) return &c[k]; return NULL; }
/* ids as whole numbers of 64 bits, or as texts when text is set or they are texts. -1: neither */
static int tb_ids(const W5In *c, int text, W5In *o, W5Keep *k) {
    *o = *c;
    if (c->kind == W5I_TEXT && c->ends && !c->text) return 0;
    if (c->kind != W5I_NUMBERS || (c->nk != 'i' && c->nk != 'u')) return -1;
    int64_t *v = (int64_t *)kalloc(k, c->rows * 8 + 8);
    int big = 0;
    for (uint64_t r = 0; r < c->rows; r++) { uint64_t u = 0; memcpy(&u, (const uint8_t *)c->values + r * (uint64_t)c->nw, (size_t)c->nw); if (c->nk == 'i' && c->nw < 8) { const uint64_t s = 1ull << (8 * c->nw - 1); u = (u ^ s) - s; } v[r] = (int64_t)u; big |= c->nk == 'u' && u >> 63; }
    o->values = v; o->nw = 8; if (!big) o->nk = 'i';
    if (!text) return 0;
    WJBuf t = {0}; uint64_t *e = (uint64_t *)kalloc(k, c->rows * 8 + 8);
    for (uint64_t r = 0; r < c->rows; r++) { char z[24]; const int l = o->nk == 'u' ? snprintf(z, sizeof z, "%llu", (unsigned long long)v[r]) : snprintf(z, sizeof z, "%lld", (long long)v[r]); if (!c->valid || c->valid[r]) wjb_put(&t, z, (uint64_t)l); e[r] = t.n; }
    memset(o, 0, sizeof *o); o->name = c->name; o->name_len = c->name_len; o->kind = W5I_TEXT; o->rows = c->rows; o->valid = c->valid; o->ends = e; o->bytes = (const uint8_t *)kdup(k, t.p, t.n);
    free(t.p);
    return 0;
}
static const uint8_t *tb_key(const W5In *c, uint64_t r, uint64_t *n) { if (c->kind == W5I_TEXT) { const uint64_t a = r ? c->ends[r - 1] : 0; *n = c->ends[r] - a; return *n ? c->bytes + a : (const uint8_t *)""; } *n = 8; return (const uint8_t *)c->values + 8 * r; }
static int tb_full(const W5In *c) { for (uint64_t r = 0; c->valid && r < c->rows; r++) if (!c->valid[r]) return 0; return 1; }
/* texts without gaps in a column "kind" are kinds */
static const W5In *tb_kind(const W5In *c, W5Keep *k) {
    if (!c || c->kind != W5I_TEXT || !tb_full(c)) return NULL;
    NjPart p; memset(&p, 0, sizeof p); w5map_init(&p.names);
    p.rows = c->rows;
    const uint32_t q = nf_col(&p, "kind");
    for (uint64_t r = 0; r < c->rows; r++) { uint64_t n; const uint8_t *s = tb_key(c, r, &n); nj_set(&p, q, r, WJ_STR, 0, s, n); }
    const W5In *o = c->rows ? nj_labels(&p, &p.f[q], c->rows, k) : NULL;
    nj_free(&p);
    return o;
}
static const W5In *tb_rest(const W5In *c, uint32_t n, const W5In *const *used, int m, uint32_t *many, W5Keep *k) {
    W5In *o = (W5In *)kalloc(k, (n + 1ull) * sizeof *o);
    *many = 0;
    for (uint32_t j = 0; j < n; j++) { int z = 0; while (z < m && used[z] != &c[j]) z++; if (z == m) o[(*many)++] = c[j]; }
    return o;
}
/* ids: texts for all when one of the columns is text */
static int tb_same(const W5In *const *c, int n, W5In *o, W5Keep *k, char *err, size_t errlen) {
    int text = 0;
    for (int z = 0; z < n; z++) if (c[z]) text |= c[z]->kind == W5I_TEXT;
    for (int z = 0; z < n; z++) if (c[z] && tb_ids(c[z], text, &o[z], k)) return edit_fail(err, errlen, "column '%.*s': ids are whole numbers or texts", (int)c[z]->name_len, c[z]->name);
    int u = 0;
    for (int z = 0; z < n; z++) u |= c[z] && o[z].kind == W5I_NUMBERS && o[z].nk == 'u';
    for (int z = 0; z < n && u; z++) if (c[z] && o[z].nk == 'i') return edit_fail(err, errlen, "ids larger than 9,223,372,036,854,775,807 beside ids with a sign: give them as texts");
    return 0;
}
int w5_graph_of_tables(const W5In *edges, uint32_t ne, const W5In *nodes, uint32_t nn, const W5FileOpt *opt, W5In *o, W5Keep *k, char *err, size_t errlen) {
    static const W5FileOpt none;
    const W5FileOpt *w = opt ? opt : &none;
    const W5In *s = tb_col(edges, ne, nf_or(w->source, "source")), *d = tb_col(edges, ne, nf_or(w->target, "target")), *id = nodes ? tb_col(nodes, nn, nf_or(w->id, "id")) : NULL, *dir = tb_col(edges, ne, "directed"), *kind = tb_col(edges, ne, "kind");
    if (!s || !d || s == d) return edit_fail(err, errlen, "edges need the columns '%s' and '%s'", nf_or(w->source, "source"), nf_or(w->target, "target"));
    if (nodes && !id) return edit_fail(err, errlen, "nodes need the column '%s'", nf_or(w->id, "id"));
    if (!tb_full(s) || !tb_full(d) || (id && !tb_full(id))) return edit_fail(err, errlen, "an edge without a source or a target, or a node without an id");
    const uint64_t m = s->rows;
    W5In key[3];
    const W5In *const all[3] = {s, d, id};
    if (tb_same(all, 3, key, k, err, errlen)) return -1;
    W5GraphIn *g = (W5GraphIn *)kalloc(k, sizeof *g); memset(g, 0, sizeof *g);
    int64_t *to[2]; for (int z = 0; z < 2; z++) to[z] = (int64_t *)kalloc(k, m * 8 + 8);
    W5Map map; w5map_init(&map);
    NfList first = {0};                                                 /* without a table of nodes: who appears is a node. 2 e + end: where */
    uint64_t *ends = (uint64_t *)kalloc(k, 16), count = 0;
    int rc = -1, added;
    if (id) for (uint64_t r = 0; r < id->rows; r++) { uint64_t n; const uint8_t *p = tb_key(&key[2], r, &n); w5map_put(&map, p, n, &added); if (!added) { edit_fail(err, errlen, "nodes, row %llu: another row has its id", (unsigned long long)r); goto out; } count++; }
    for (uint64_t e = 0; e < m; e++) for (int z = 0; z < 2; z++) {
        uint64_t n; const uint8_t *p = tb_key(&key[z], e, &n);
        if (id) { to[z][e] = w5map_get(&map, p, n); if (to[z][e] < 0) { edit_fail(err, errlen, "edges, row %llu: its %s is not in the table of nodes", (unsigned long long)e, z ? "target" : "source"); goto out; } continue; }
        to[z][e] = w5map_put(&map, p, n, &added);
        if (added) { nf_add(&first, 2 * e + (uint64_t)z); count++; }
    }
    if (id) {
        const W5In *nk = tb_col(nodes, nn, "kind");
        g->node_kind = nk == id ? NULL : tb_kind(nk, k);
        const W5In *const used[] = {id, g->node_kind ? nk : NULL};
        g->node_key = (const W5In *)kdup(k, &key[2], sizeof key[2]); g->node_fields = tb_rest(nodes, nn, used, 2, &g->n_node_fields, k);
    } else {
        W5In *q = (W5In *)kalloc(k, sizeof *q); *q = key[0]; q->rows = count; q->valid = NULL;
        if (q->kind == W5I_TEXT) {
            WJBuf t = {0}; uint64_t *e = (uint64_t *)kalloc(k, count * 8 + 8);
            for (uint64_t v = 0; v < count; v++) { uint64_t n; const uint8_t *p = tb_key(&key[first.v[v] & 1], first.v[v] >> 1, &n); wjb_put(&t, p, n); e[v] = t.n; }
            q->ends = e; q->bytes = (const uint8_t *)kdup(k, t.p, t.n); free(t.p);
        } else { int64_t *x = (int64_t *)kalloc(k, count * 8 + 8); for (uint64_t v = 0; v < count; v++) { uint64_t n; memcpy(&x[v], tb_key(&key[first.v[v] & 1], first.v[v] >> 1, &n), 8); } q->values = x; }
        g->node_key = q;
    }
    g->directed = w->directed < 0 ? W5G_UNDIRECTED : W5G_DIRECTED;
    if (dir && !w->directed && dir != s && dir != d && dir->kind == W5I_NUMBERS && dir->nk == 'b' && tb_full(dir)) { g->directed = W5G_MIXED; g->mixed = (const uint8_t *)dir->values; } else dir = NULL;
    g->edge_kind = kind == s || kind == d ? NULL : tb_kind(kind, k);
    {
        const W5In *ei = tb_col(edges, ne, "id"), *const used[] = {s, d, dir, g->edge_kind ? kind : NULL, NULL}; const W5In *u[5]; memcpy(u, used, sizeof u);
        W5In *x = (W5In *)kalloc(k, sizeof *x);
        if (ei && ei != s && ei != d && !tb_ids(ei, 0, x, k)) {        /* ids of edges only when no two are the same */
            W5Map z; w5map_init(&z); added = 1;
            for (uint64_t e = 0; e < m && added; e++) if (!x->valid || x->valid[e]) { uint64_t n; const uint8_t *p = tb_key(x, e, &n); w5map_put(&z, p, n, &added); }
            w5map_free(&z);
            if (added && m) { g->edge_key = x; u[4] = ei; }
        }
        g->edge_fields = tb_rest(edges, ne, u, 5, &g->n_edge_fields, k);
    }
    ends[0] = count; ends[1] = m;
    g->given = W5G_PAIRS; g->source = to[0]; g->target = to[1]; g->node_ends = ends; g->edge_ends = ends + 1;
    memset(o, 0, sizeof *o);
    o->kind = W5I_GRAPH; o->rows = 1; o->graph = g; o->name = (const uint8_t *)"graph"; o->name_len = 5;
    rc = 0;
out:
    free(first.v); w5map_free(&map);
    return rc;
}
int w5_tree_of_table(const W5In *cols, uint32_t n, const W5FileOpt *opt, W5In *o, W5Keep *k, char *err, size_t errlen) {
    static const W5FileOpt none;
    const W5FileOpt *w = opt ? opt : &none;
    const W5In *id = tb_col(cols, n, nf_or(w->id, "id")), *up = tb_col(cols, n, nf_or(w->parent, "parent")), *kind = tb_col(cols, n, "kind");
    if (!id || !up || id == up) return edit_fail(err, errlen, "a tree needs the columns '%s' and '%s'", nf_or(w->id, "id"), nf_or(w->parent, "parent"));
    if (!tb_full(id)) return edit_fail(err, errlen, "a node without an id");
    W5In key[2], gone;
    int empty = up->kind != W5I_NUMBERS || up->nk == 'i' || up->nk == 'u' ? 0 : 1;
    if (up->rows && !tb_full(up)) { empty = 1; for (uint64_t r = 0; r < up->rows && empty; r++) empty = up->valid && !up->valid[r]; }
    if (empty) { gone = *id; uint8_t *v = (uint8_t *)kalloc(k, id->rows + 1); memset(v, 0, id->rows + 1); gone.valid = v; for (uint64_t r = 0; r < up->rows; r++) if (!up->valid || up->valid[r]) return edit_fail(err, errlen, "'%s' is neither whole numbers nor texts", nf_or(w->parent, "parent")); }      /* one node, or only roots: a column without values has any type */
    const W5In *const all[2] = {id, empty ? &gone : up};
    if (tb_same(all, 2, key, k, err, errlen)) return -1;
    W5TreeIn *t = (W5TreeIn *)kalloc(k, sizeof *t); memset(t, 0, sizeof *t);
    int64_t *p = (int64_t *)kalloc(k, id->rows * 8 + 8);
    uint64_t *ends = (uint64_t *)kalloc(k, 8), roots = 0, l;
    W5Map map; w5map_init(&map);
    int rc = -1, added;
    for (uint64_t r = 0; r < id->rows; r++) { const uint8_t *s = tb_key(&key[0], r, &l); w5map_put(&map, s, l, &added); if (!added) { edit_fail(err, errlen, "row %llu: another row has its id", (unsigned long long)r); goto out; } }
    for (uint64_t r = 0; r < id->rows; r++) {
        if (key[1].valid && !key[1].valid[r]) { p[r] = -1; roots++; continue; }
        const uint8_t *s = tb_key(&key[1], r, &l);
        if ((p[r] = w5map_get(&map, s, l)) < 0) { edit_fail(err, errlen, "row %llu: its parent is no node", (unsigned long long)r); goto out; }
    }
    ends[0] = id->rows;
    t->kind = kind == id || kind == up ? NULL : tb_kind(kind, k);
    const W5In *const used[] = {id, up, t->kind ? kind : NULL};
    t->given = W5TREE_PARENT; t->parent = p; t->many = roots > 1; t->key = (const W5In *)kdup(k, &key[0], sizeof key[0]); t->fields = tb_rest(cols, n, used, 3, &t->nfields, k);
    memset(o, 0, sizeof *o);
    o->kind = W5I_TREE; o->rows = 1; o->ends = ends; o->tree = t; o->name = (const uint8_t *)"tree"; o->name_len = 4;
    rc = 0;
out:
    w5map_free(&map);
    return rc;
}

/* ---------------------------------------------------------------- from outside */

static const struct { const char *word, *end[4]; int tree; } NF[] = {{NULL, {NULL}, 0}, {"graphml", {".graphml", NULL}, 0}, {"node-link", {NULL}, 0}, {"mtx", {".mtx", NULL}, 0}, {"nested", {NULL}, 1}, {"newick", {".nwk", ".newick", ".tree", NULL}, 1},
    {"nexus", {".nex", ".nexus", ".nxs", NULL}, 1}, {"dot", {".dot", ".gv", NULL}, 2}, {"edges", {NULL}, 0}, {"nodes", {NULL}, 0}, {"parents", {NULL}, 1},
    {"objects", {NULL}, 0}, {"pickle", {".pkl", ".pickle", NULL}, 0}, {"marshal", {".pyc", NULL}, 0}, {"java", {".ser", NULL}, 0}, {"v8", {".v8", NULL}, 0}, {"gob", {".gob", NULL}, 0}};
static int so_in(NjFile *f, int format);                               /* utils/graphs/pickle.c */
int w5_file_format(const char *word, const char *path) {
    for (int k = 1; k <= W5FILE_GOB; k++) {
        if (word && !strcmp(word, NF[k].word)) return k;
        size_t n = !word && path ? strlen(path) : 0;
        if (n > 3 && !memcmp(path + n - 3, ".gz", 3)) n -= 3; else if (n > 4 && !memcmp(path + n - 4, ".zst", 4)) n -= 4;
        for (int z = 0; n && z < 4 && NF[k].end[z]; z++) { const size_t l = strlen(NF[k].end[z]); if (n > l && !memcmp(path + n - l, NF[k].end[z], l)) return k; }
    }
    return W5FILE_NONE;
}
int w5_file_is_tree(int format) { return format > 0 && format <= W5FILE_GOB ? NF[format].tree : 0; }
/* gzip and zstd around a text, up to the limit of memory */
static int nf_open(const uint8_t **s, uint64_t *n, WJBuf *own, char *err, size_t errlen) {
    const uint64_t most = default_limit() / 4;
    uint8_t *b = NULL;
    int rc = 0;
    if (*n >= 2 && (*s)[0] == 0x1F && (*s)[1] == 0x8B) {
        z_stream z; memset(&z, 0, sizeof z);
        if (inflateInit2(&z, 31) != Z_OK) return edit_fail(err, errlen, "gzip does not start");
        b = (uint8_t *)edit_xmalloc(1 << 20);
        const uint8_t *in = *s; uint64_t left = *n; int r = Z_OK;
        while (r != Z_STREAM_END || left || z.avail_in) {
            if (r == Z_STREAM_END) { if (inflateReset(&z) != Z_OK) break; r = Z_OK; }              /* files one after the other */
            if (!z.avail_in && left) { const uint32_t c = left > 1u << 30 ? 1u << 30 : (uint32_t)left; z.next_in = (Bytef *)(uintptr_t)in; z.avail_in = c; in += c; left -= c; }
            z.next_out = b; z.avail_out = 1 << 20;
            const uint32_t before = z.avail_in;
            r = inflate(&z, Z_NO_FLUSH);
            wjb_put(own, b, (1u << 20) - z.avail_out);
            if (own->n > most) { rc = edit_fail(err, errlen, "the text is larger than the limit"); break; }
            if ((r != Z_OK && r != Z_STREAM_END) || (r == Z_OK && before == z.avail_in && z.avail_out == 1 << 20)) { rc = edit_fail(err, errlen, "the gzip data are damaged or cut"); break; }
        }
        inflateEnd(&z);
    } else if (*n >= 4 && !memcmp(*s, "\x28\xB5\x2F\xFD", 4)) {
        ZSTD_DCtx *d = ZSTD_createDCtx();
        b = (uint8_t *)edit_xmalloc(1 << 20);
        ZSTD_inBuffer in = {*s, *n, 0};
        size_t r = 1;
        if (!d) rc = edit_fail(err, errlen, "zstd does not start");
        while (!rc && (in.pos < in.size || r)) {
            ZSTD_outBuffer o = {b, 1 << 20, 0};
            const size_t was = in.pos;
            r = ZSTD_decompressStream(d, &o, &in);
            if (ZSTD_isError(r) || (r && in.pos == was && !o.pos)) { rc = edit_fail(err, errlen, "the zstd data are damaged or cut"); break; }
            wjb_put(own, b, o.pos);
            if (own->n > most) rc = edit_fail(err, errlen, "the text is larger than the limit");
        }
        ZSTD_freeDCtx(d);
    } else return 0;
    free(b);
    *s = own->p ? own->p : (const uint8_t *)""; *n = own->n;
    return rc;
}
static void nf_begin(NjFile *f, const W5FileOpt *o, char *err, size_t errlen) {
    static const W5FileOpt none;
    memset(f, 0, sizeof *f); f->o = o ? o : &none; f->err = err; f->errlen = errlen;
    if (errlen) *err = 0;
    nj_graph_init(&f->g); w5map_init(&f->t.p.names); w5map_init(&f->row.names); f->row.marked = 1; f->t.children = "children";
}
static void nf_end(NjFile *f, char **notes) {
    if (notes) { *notes = NULL; if (f->notes.n) *notes = nf_dup(f->notes.p, f->notes.n); }
    nj_graph_free(&f->g); nj_tree_free(&f->t); nj_free(&f->row); free(f->notes.p); free(f->was); free(f->blob.p); free(f->blob_ends); free(f->blob_is);
}
int w5_graph_parse(int format, const uint8_t *text, uint64_t n, const W5FileOpt *opt, W5In *o, uint32_t *ncols, W5Keep *keep, char **notes, char *err, size_t errlen) {
    NjFile f; nf_begin(&f, opt, err, errlen);
    WJBuf own = {0};
    int rc = -1;
    *ncols = 0; memset(o, 0, 2 * sizeof *o);
    f.s = text; f.n = n;
    if (nf_open(&f.s, &f.n, &own, err, errlen)) goto out;
    if (format != W5FILE_GRAPHML && format < W5FILE_OBJECTS) { if (f.n >= 3 && !memcmp(f.s, "\xEF\xBB\xBF", 3)) { f.s += 3; f.n -= 3; } if (!wj_utf8(f.s, f.n)) { edit_fail(err, errlen, "the text is not UTF-8"); goto out; } }
    switch (format) {
    case W5FILE_GRAPHML: rc = graphml_in(&f); if (!rc) { nf_mix(&f.g); rc = nf_wide(&f); } break;
    case W5FILE_NODELINK: rc = nodelink_in(&f); break;
    case W5FILE_MTX: rc = mtx_in(&f); break;
    case W5FILE_NESTED: rc = nested_in(&f); break;
    case W5FILE_NEWICK: rc = newick_in(&f); break;
    case W5FILE_NEXUS: rc = nexus_in(&f); break;
    case W5FILE_OBJECTS: case W5FILE_PICKLE: case W5FILE_MARSHAL: case W5FILE_JAVA: case W5FILE_V8: case W5FILE_GOB: rc = so_in(&f, format); break;
    default: edit_fail(err, errlen, format == W5FILE_DOT ? "DOT files are written, not read" : "this is no format of a text with trees or graphs");
    }
    if (rc) goto out;
    const int tree = w5_file_is_tree(format);
    f.row.rows = tree ? f.t.rows : f.g.rows;
    if (f.g.wide < 0) f.g.wide = 0;
    if (tree ? nj_tree_done(&f.t, NULL, -1, &o[0], keep, err, errlen) : nj_graph_done(&f.g, NULL, -1, &o[0], keep, err, errlen)) { rc = -1; goto out; }
    if (f.blobs) {                                                      /* the bytes of arrays: a field of the nodes, stored as files are */
        W5GraphIn *g = (W5GraphIn *)(uintptr_t)o[0].graph; const uint32_t m = g->n_node_fields; const uint64_t nodes = f.nblob;
        W5In *x = (W5In *)kalloc(keep, (m + 1) * sizeof *x);
        if (m) memcpy(x, g->node_fields, m * sizeof *x);
        memset(&x[m], 0, sizeof *x);
        x[m].name = (const uint8_t *)"data"; x[m].name_len = 4; x[m].kind = W5I_FILES; x[m].arr.code = 0xE1; x[m].rows = nodes;
        x[m].bytes = (const uint8_t *)kdup(keep, f.blob.p ? (const void *)f.blob.p : "", f.blob.n); x[m].ends = (const uint64_t *)kdup(keep, f.blob_ends, nodes * 8); x[m].valid = (const uint8_t *)kdup(keep, f.blob_is, nodes);
        g->node_fields = x; g->n_node_fields = m + 1;
    }
    o[0].name = (const uint8_t *)(tree ? "tree" : "graph"); o[0].name_len = tree ? 4 : 5;
    *ncols = 1;
    if (f.row.n) {                                                      /* data of the graph itself: a column of JSON objects beside it */
        WJBuf t = {0}; uint64_t *ends = (uint64_t *)kalloc(keep, f.row.rows * 8 + 8);
        for (uint64_t r = 0; r < f.row.rows; r++) {
            int any = 0;
            nf_s(&t, "{");
            for (uint32_t k = 0; k < f.row.n; k++) if (nj_at(&f.row.f[k], r).t != WJ_NULL) { nl_member(&t, &any, f.row.f[k].name, f.row.f[k].nl, ""); nj_json(&f.row, nj_at(&f.row.f[k], r), &t); }
            nf_s(&t, "}"); ends[r] = t.n;
        }
        o[1].kind = W5I_DOCS; o[1].mode = 1; o[1].name = (const uint8_t *)"about"; o[1].name_len = 5; o[1].rows = f.row.rows; o[1].ends = ends; o[1].bytes = (const uint8_t *)kdup(keep, t.p, t.n);
        free(t.p);
        *ncols = 2;
    }
out:
    if (rc) *ncols = 0;
    free(own.p); nf_end(&f, notes);
    return rc;
}
/* the types of the fields of a stored column, as nj_type wants them: {"nodes.age": "i32"} */
static void nf_schema(W5R *r, uint32_t i, const char *part, NjPart *p) {
    static const struct { uint32_t d; const char *name; } t[] = {{0x40, "i8"}, {0x41, "i16"}, {0x42, "i32"}, {0x43, "i64"}, {0x50, "u8"}, {0x51, "u16"}, {0x52, "u32"}, {0x53, "u64"}, {0x62, "f32"}, {0x63, "f64"}, {W5T_TEXT, "text"}};
    (void)part;
    for (uint32_t q = r->kstart[i]; q < r->kstart[i + 1]; q++) {
        const uint32_t c = r->kids[q]; uint32_t nl;
        if (r->c[c].role != VALUES) continue;
        const uint8_t *nm = label_of(r, c, &nl);
        const int64_t at = w5map_get(&p->names, nm, nl);
        if (at < 0) continue;
        for (size_t z = 0; z < sizeof t / sizeof *t; z++) if (r->c[c].dtype == t[z].d) strcpy(p->f[at].type, t[z].name);
        if (strcmp(p->f[at].type, "text") && (p->f[at].kinds & (NJ_B(WJ_STR) | NJ_B(WJ_OBJ)))) p->f[at].type[0] = 0;          /* shown as something else */
        if (!strcmp(p->f[at].type, "text") && !NJ_ONLY(&p->f[at], NJ_B(WJ_STR))) p->f[at].type[0] = 0;
    }
}
int64_t w5_file_column(W5Many *s, int format, const char *name, char *err, size_t errlen) {
    const int want = w5_file_is_tree(format);
    int64_t c = -1;
    if (name) { if ((c = w5set_find_name(s, (const uint8_t *)name, strlen(name))) < 0) edit_fail(err, errlen, "there is no column '%s'", name); return c; }
    for (uint32_t k = 0; k < w5set_ncols(s); k++) {
        uint32_t lc; W5R *r = w5set_home(s, k, &lc);
        const uint32_t d = r ? w5r_dtype(r, lc) : 0;
        if (!((d == W5T_TREE && want) || (d == W5T_GRAPH && want != 1))) continue;
        if (c >= 0) return edit_fail(err, errlen, "several columns fit: name one of them");
        c = k;
    }
    if (c < 0) edit_fail(err, errlen, "there is no column with %s", want == 1 ? "trees" : want ? "trees or graphs" : "graphs");
    return c;
}
int w5_graph_print(int format, W5Many *s, uint32_t col, uint64_t row, uint64_t count, const W5FileOpt *opt, uint8_t **text, uint64_t *n, char **notes, char *err, size_t errlen) {
    static const char *const em[] = {"source", "target", "directed", NULL}, *const mm[] = {"node", "side", NULL}, *const no[] = {NULL};
    NjFile f; nf_begin(&f, opt, err, errlen);
    W5Val v; memset(&v, 0, sizeof v);
    WJBuf o = {0};
    int rc = -1, have = 0;
    *text = NULL; *n = 0;
    if (col >= w5set_ncols(s)) { edit_fail(err, errlen, "no such column"); goto out; }
    uint32_t lc; W5R *home = w5set_home(s, col, &lc);
    const uint32_t dt = home ? w5r_dtype(home, lc) : 0;
    const int tree = dt == W5T_TREE, want = w5_file_is_tree(format);
    if (dt != W5T_TREE && dt != W5T_GRAPH) { edit_fail(err, errlen, "this column holds neither trees nor graphs"); goto out; }
    if (format <= W5FILE_NONE || format > W5FILE_PARENTS || (want < 2 && want != tree)) { edit_fail(err, errlen, tree ? "trees are written as nested, newick, nexus, dot or parents" : "graphs are written as graphml, node-link, mtx, dot, edges or nodes"); goto out; }
    if (row > w5set_rows(s) || count > w5set_rows(s) - row) { edit_fail(err, errlen, "rows out of range"); goto out; }
    if (w5set_values(s, col, row, count, &v, err, errlen)) goto out;
    have = 1;
    for (uint64_t r = 0; v.valid && r < count; r++) if (!v.valid[r]) { edit_fail(err, errlen, "row %llu is null: it has no form here", (unsigned long long)(row + r)); goto out; }
    const W5In src = {.rows = count, .bytes = v.bytes, .ends = v.ends};
    if (tree) {
        char children[16];
        nj_longest(v.bytes, count ? v.ends[count - 1] : 0, "children", children);
        f.t.children = children;
        if (nj_tree_read(&src, &f.t, err, errlen) || nf_mark(&f.t.p, f.t.ends, f.t.rows, no, err, errlen)) goto out;
        nf_schema(home, home->named[lc], "nodes", &f.t.p);
    } else {
        if (nj_graph_read(&src, &f.g, err, errlen)) goto out;
        NjGraph *g = &f.g;
        for (int z = 0; z < 2; z++) nj_find(&g->p[1], em[z]);
        if (nf_mark(&g->p[0], g->ends[0], g->rows, no, err, errlen) || nf_mark(&g->p[1], g->ends[1], g->rows, g->wide == 1 ? em + 2 : em, err, errlen) || nf_mark(&g->p[2], NULL, 0, mm, err, errlen)) goto out;
        int mixed = 0; for (uint64_t r = 0; r < g->rows; r++) mixed |= g->way[r] == W5G_MIXED;
        NjCol *d = nj_find(&g->p[1], "directed");
        if (d && !mixed) { nf_rename(&g->p[1], d, "directed"); nf_names(&g->p[1]); }
        const uint32_t i = home->named[lc]; const int V = rd_kid(home, i, NODES), E = rd_kid(home, i, EDGES), M = E < 0 ? -1 : rd_kid(home, (uint32_t)E, MEMBERS);
        if (V >= 0) nf_schema(home, (uint32_t)V, "nodes", &g->p[0]);
        if (E >= 0) nf_schema(home, (uint32_t)E, "edges", &g->p[1]);
        if (M >= 0) nf_schema(home, (uint32_t)M, "members", &g->p[2]);
        if (nf_numbers(g, &f)) goto out;
        f.was = (uint8_t *)edit_xmalloc(g->rows + 1); if (g->rows) memcpy(f.was, g->way, g->rows);
        f.hyper = g->wide == 1;
        if (format != W5FILE_GRAPHML) nf_unwide(g);
    }
    f.row.rows = count;
    const int64_t about = w5set_find_name(s, (const uint8_t *)"about", 5);
    if (about >= 0) {
        w5v_free(&v); have = 0;
        if (w5set_values(s, (uint32_t)about, row, count, &v, err, errlen)) goto out;
        have = 1;
        WJDoc d; wj_init(&d); d.loose = 1;
        f.row.rows = 0;
        for (uint64_t r = 0; r < count; r++) {
            const uint64_t a = v.ends && r ? v.ends[r - 1] : 0;
            f.row.rows = r + 1;
            if (!v.json || !v.ends || (v.valid && !v.valid[r])) continue;
            wj_clear(&d);
            const int64_t x = wj_parse(&d, v.bytes + a, v.ends[r] - a);
            if (x < 0 || d.node[x].t != WJ_OBJ) continue;
            f.row.rows--; nj_row(&f.row, &d, (uint64_t)x, NULL, NULL);
        }
        wj_free(&d);
    }
    switch (format) {
    case W5FILE_GRAPHML: rc = graphml_out(&f, &o); break;
    case W5FILE_NODELINK: rc = nodelink_out(&f, &o); break;
    case W5FILE_MTX: rc = mtx_out(&f, &o); break;
    case W5FILE_NESTED: rc = f.row.n && nf_only(&f, &f.row, "the tree", NULL, 0) ? -1 : nested_out(&f, &o); break;
    case W5FILE_NEWICK: rc = newick_print(&f, 0, &o); break;
    case W5FILE_NEXUS: rc = newick_print(&f, 1, &o); break;
    case W5FILE_DOT: rc = dot_out(&f, tree, &o); break;
    default: rc = table_out(&f, format - W5FILE_EDGES, &o);
    }
    if (!rc) { wjb_put(&o, "", 0); *text = o.p; *n = o.n; o.p = NULL; }
out:
    if (have) w5v_free(&v);
    free(o.p); nf_end(&f, notes);
    return rc;
}
#undef NF_NO
#undef NJ_ONLY
#undef NJ_B
