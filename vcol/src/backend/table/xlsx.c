/* table/xlsx.c: Excel files (.xlsx, .xlsm; ECMA-376) to the columns of a table, and tables to sheets of a new file. Part of vcol.c, which includes it.
 *
 * Reading: the file is a ZIP archive of XML. A sheet is unpacked piece by piece and never lies in memory as a whole; its cells become 9 bytes each. The file may come from anybody: no entities, no
 * document types, every offset is checked, and what unpacks to very much more than it was, or names cells far apart to use up memory, is refused.
 * The first row with something in it has the names. A column gets the type of its cells: whole numbers, numbers, logical, dates (numbers with a date format), else texts. Errors (#N/A ..) are nulls and are
 * counted. A formula gives the value that was stored for it.
 * Writing: the rows are written and packed in parts by all threads. Numbers of more than 15 digits, and times finer than a millisecond, are texts: a spreadsheet would change them without a word. */

enum { XL_ROWS = 1048576, XL_COLS = 16384, XL_TEXT = 32767, XL_TOKEN = 64 << 20, XL_PART = 4096 };
typedef struct { conv_Map m; const char *path; uint64_t dir; uint32_t n; char *err; size_t errlen; } XlZip;
typedef struct { const uint8_t *p; uint64_t n; int packed; } XlPart;
static inline uint32_t xl_u(const uint8_t *p, int w) { uint32_t v = 0; for (int k = w - 1; k >= 0; k--) v = v << 8 | p[k]; return v; }
static int xl_no(const XlZip *z, const char *what) { return conv_fail(z->err, z->errlen, "%s: %s", z->path, what); }

/* ---------------------------------------------------------------- the archive */

static int xl_open(XlZip *z, const char *path, char *err, size_t errlen) {
    memset(z, 0, sizeof *z); z->path = path; z->err = err; z->errlen = errlen;
    if (map(path, &z->m, err, errlen)) return -1;
    const uint8_t *p = z->m.p; const uint64_t n = z->m.n;
    if (n >= 8 && !memcmp(p, "\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8)) return xl_no(z, "it is protected by a password, or an old .xls file: save it as .xlsx without a password");
    if (n < 22 || memcmp(p, "PK", 2)) return xl_no(z, "it is not an Excel file (.xlsx)");
    for (uint64_t at = n - 22, back = 0; back <= 65535; at--, back++) {
        if (!memcmp(p + at, "PK\5\6", 4)) {
            z->n = xl_u(p + at + 10, 2); z->dir = xl_u(p + at + 16, 4);
            return z->dir == UINT32_MAX || z->n == 65535 ? xl_no(z, "files of more than 4 GB are not read") : z->dir >= n ? xl_no(z, "it is damaged: the list of its parts is not there") : 0;
        }
        if (!at) break;
    }
    return xl_no(z, "it is damaged or cut off: the list of its parts is not there");
}
static int xl_find(const XlZip *z, const char *name, XlPart *o) {     /* 1: there, 0: not, -1: damaged */
    const uint8_t *p = z->m.p; const uint64_t n = z->m.n; uint64_t at = z->dir; const size_t l = strlen(name);
    for (uint32_t k = 0; k < z->n; k++) {
        if (at + 46 > n || memcmp(p + at, "PK\1\2", 4)) return xl_no(z, "it is damaged: the list of its parts ends too early");
        const uint32_t nl = xl_u(p + at + 28, 2), how = xl_u(p + at + 10, 2); const uint64_t size = xl_u(p + at + 20, 4), from = xl_u(p + at + 42, 4), next = at + 46 + nl + xl_u(p + at + 30, 2) + xl_u(p + at + 32, 2);
        if (next > n) return xl_no(z, "it is damaged: the list of its parts ends too early");
        int same = nl == l; for (uint32_t c = 0; same && c < nl; c++) { const uint8_t a = p[at + 46 + c], b = (uint8_t)name[c]; same = (a >= 'A' && a <= 'Z' ? a | 32 : a) == (b >= 'A' && b <= 'Z' ? b | 32 : b); }
        if (same) {
            if (xl_u(p + at + 8, 2) & 1) return xl_no(z, "it is protected by a password");
            if (how != 0 && how != 8) return xl_no(z, "a part of it is packed in an unknown way");
            if (from + 30 > n || memcmp(p + from, "PK\3\4", 4)) return xl_no(z, "it is damaged: a part is not where it should be");
            const uint64_t data = from + 30 + xl_u(p + from + 26, 2) + xl_u(p + from + 28, 2);
            if (data > n || size > n - data) return xl_no(z, "it is damaged or cut off: a part ends after the file");
            o->p = p + data; o->n = size; o->packed = how == 8;
            return 1;
        }
        at = next;
    }
    return 0;
}

/* ---------------------------------------------------------------- XML, piece by piece */

typedef struct { const XlZip *z; XlPart src; z_stream s; int on, end; uint64_t out; uint8_t *b; uint64_t at, n, cap; } XlIn;
typedef struct { int kind, self; const uint8_t *name, *a; uint32_t nn; uint64_t na; } XlTok;      /* OPEN: a, na are its attributes; TEXT: the text; raw: nothing in it is written with & */
enum { XT_END, XT_OPEN, XT_CLOSE, XT_TEXT, XT_RAW };
static int xl_begin(XlIn *x, const XlZip *z, const XlPart *src) {
    memset(x, 0, sizeof *x); x->z = z; x->src = *src;
    if (src->packed) { if (inflateInit2(&x->s, -MAX_WBITS) != Z_OK) return xl_no(z, "there is not enough memory"); x->on = 1; }
    return 0;
}
static void xl_done(XlIn *x) { if (x->on) inflateEnd(&x->s); x->on = 0; free(x->b); x->b = NULL; }
static int xl_more(XlIn *x) {                                        /* 1: there is more behind what is still needed, 0: the end, -1 */
    if (x->end) return 0;
    if (x->at) { memmove(x->b, x->b + x->at, (size_t)(x->n - x->at)); x->n -= x->at; x->at = 0; }
    if (x->n > XL_TOKEN) return xl_no(x->z, "a single text in it has more than 64 MB");
    if (x->cap - x->n < x->n + (256u << 10)) { x->cap = x->n * 2 + (512u << 10); x->b = (uint8_t *)conv_xrealloc(x->b, (size_t)x->cap); }
    const uint64_t was = x->n, room = x->cap - x->n;
    if (!x->src.packed) { const uint64_t m = x->src.n < room ? x->src.n : room; memcpy(x->b + x->n, x->src.p, (size_t)m); x->src.p += m; x->src.n -= m; x->n += m; x->end = !x->src.n; }
    else {
        x->s.next_out = x->b + x->n; x->s.avail_out = (uInt)room;
        while (x->s.avail_out && !x->end) {
            if (!x->s.avail_in) { const uint64_t m = x->src.n < 1u << 30 ? x->src.n : 1u << 30; x->s.next_in = (Bytef *)(uintptr_t)x->src.p; x->s.avail_in = (uInt)m; x->src.p += m; x->src.n -= m; }
            const int rc = inflate(&x->s, Z_NO_FLUSH);
            if (rc == Z_STREAM_END) x->end = 1; else if (rc != Z_OK) return xl_no(x->z, "it is damaged: a part cannot be unpacked");
        }
        x->n = x->cap - x->s.avail_out;
    }
    x->out += x->n - was;
    if (x->out > 64u << 20 && x->src.packed && x->out / 250 > (uint64_t)x->s.total_in) return xl_no(x->z, "a part of it unpacks to more than 250 times its size: it is refused");
    return x->n > was || !x->end;
}
/* the next piece. What it points to lasts until the next call */
static int xl_next(XlIn *x, XlTok *t) {
    t->name = (const uint8_t *)""; t->nn = 0; t->self = 0;           /* a text has none */
    for (uint64_t seen = 0;;) {
        int rc = 0;
        const uint8_t *p = x->b + x->at; const uint64_t n = x->n - x->at;
        if (n && *p != '<') {
            const uint8_t *e = (const uint8_t *)memchr(p + seen, '<', (size_t)(n - seen));
            if (e) { t->kind = XT_TEXT; t->a = p; t->na = (uint64_t)(e - p); x->at += t->na; return 0; }
            seen = n;
        } else if (n >= 9 || (n && x->end)) {
            const char *stop = NULL; uint64_t skip = 2;
            if (n > 3 && !memcmp(p, "<!--", 4)) { stop = "-->"; skip = 4; } else if (n >= 9 && !memcmp(p, "<![CDATA[", 9)) { stop = "]]>"; skip = 9; } else if (n > 1 && p[1] == '?') stop = "?>"; else if (n > 1 && p[1] == '!') return xl_no(x->z, "it has a document type, which no Excel file has: it is refused");
            if (stop) {
                const size_t l = strlen(stop); const uint8_t *e = NULL;
                for (const uint8_t *q = p + (seen > skip + l ? seen - l : skip); !e && q + l <= p + n && (q = (const uint8_t *)memchr(q, stop[0], (size_t)(p + n - q))) != NULL; q++) if (q + l <= p + n && !memcmp(q, stop, l)) e = q;
                if (e) { x->at += (uint64_t)(e - p) + l; if (skip == 9) { t->kind = XT_RAW; t->a = p + 9; t->na = (uint64_t)(e - p) - 9; return 0; } seen = 0; continue; }
                seen = n;
            } else {
                uint64_t k = 1; uint8_t in = 0; for (; k < n; k++) { const uint8_t c = p[k]; if (in) { if (c == in) in = 0; } else if (c == '"' || c == '\'') in = c; else if (c == '>') break; }
                if (k < n) {
                    uint64_t a = 1, e = k; t->self = p[k - 1] == '/' && k > 1; t->kind = p[1] == '/' ? XT_CLOSE : XT_OPEN; if (t->kind == XT_CLOSE) { a = 2; t->self = 0; } else if (t->self) e--;
                    uint64_t q = a; while (q < e && p[q] > ' ') { if (p[q] == ':') a = q + 1; q++; }
                    t->name = p + a; t->nn = (uint32_t)(q - a); t->a = p + q; t->na = e - q; x->at += k + 1;
                    return 0;
                }
            }
        }
        if ((rc = xl_more(x)) < 0) return -1;
        if (!rc) { if (x->n > x->at && x->b[x->at] == '<') return xl_no(x->z, "it is damaged: a part ends in the middle"); t->kind = XT_END; return 0; }
    }
}
static int xl_is(const XlTok *t, const char *name) { const size_t n = strlen(name); return t->nn == n && !memcmp(t->name, name, n); }
static const uint8_t *xl_attr(const XlTok *t, const char *name, uint64_t *n) {      /* its text as it is written; a name with a prefix (r:id) is found without it */
    const uint8_t *p = t->a, *e = t->a + t->na; const size_t l = strlen(name);
    while (p < e) {
        while (p < e && *p <= ' ') p++;
        const uint8_t *a = p; while (p < e && *p != '=' && *p > ' ') { if (*p == ':') a = p + 1; p++; }
        const uint64_t m = (uint64_t)(p - a); while (p < e && *p != '"' && *p != '\'') p++;
        if (p >= e) return NULL;
        const uint8_t in = *p++, *v = p; while (p < e && *p != in) p++;
        if (m == l && !memcmp(a, name, l)) { *n = (uint64_t)(p - v); return v; }
        p++;
    }
    return NULL;
}
static void xl_char(conv_Buf *o, uint32_t c) {
    if (!c || c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)) c = 0xFFFD;
    uint8_t t[4]; const int n = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
    if (n == 1) t[0] = (uint8_t)c; else { for (int j = n - 1; j > 0; j--) { t[j] = (uint8_t)(0x80 | (c & 63)); c >>= 6; } t[0] = (uint8_t)((0xF00 >> n) | c); }
    conv_put(o, t, (uint64_t)n);
}
static int xl_hex(const uint8_t *p, uint32_t *v) { *v = 0; for (int k = 0; k < 4; k++) { const uint8_t c = p[k], l = c | 32; if (c >= '0' && c <= '9') *v = *v << 4 | (c - 48u); else if (l >= 'a' && l <= 'f') *v = *v << 4 | (l - 87u); else return 0; } return 1; }
static void xl_words(conv_Buf *o, const XlTok *t, int cell) {        /* &lt; &#10; and, in cells, _x000A_ become what they mean */
    const uint8_t *p = t->a, *e = p + t->na; const int raw = t->kind == XT_RAW;
    while (p < e) {
        const uint8_t *q = p; while (q < e && *q != '&' && *q != '_' && *q != '\r') q++;
        if (q > p) conv_put(o, p, (uint64_t)(q - p));
        if (q == e) return;
        p = q + 1;
        if (*q == '\r') { putc_(o, '\n'); if (p < e && *p == '\n') p++; continue; }      /* XML: every end of a line is one \n */
        if (*q == '_') {
            uint32_t v, w; if (!cell || e - q < 7 || q[1] != 'x' || q[6] != '_' || !xl_hex(q + 2, &v)) { putc_(o, '_'); continue; }
            p = q + 7;
            if (v >= 0xD800 && v < 0xDC00 && e - p >= 7 && p[0] == '_' && p[1] == 'x' && p[6] == '_' && xl_hex(p + 2, &w) && w >= 0xDC00 && w < 0xE000) { v = 0x10000 + ((v - 0xD800) << 10) + (w - 0xDC00); p += 7; }
            if (v) xl_char(o, v); else putc_(o, 0);
            continue;
        }
        const uint64_t room = (uint64_t)(e - p); const uint8_t *s = raw ? NULL : (const uint8_t *)memchr(p, ';', (size_t)(room < 12 ? room : 12)); const uint64_t m = s ? (uint64_t)(s - p) : 0;
        static const struct { const char *w; char c; } known[] = {{"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}};
        int done = 0;
        for (int k = 0; !done && k < 5; k++) if (m == strlen(known[k].w) && !memcmp(p, known[k].w, (size_t)m)) { putc_(o, (uint8_t)known[k].c); done = 1; }
        if (!done && m > 1 && *p == '#') {
            const int hex = p[1] == 'x'; uint64_t k = hex ? 2 : 1; uint32_t v = 0; done = m > k;
            for (; done && k < m; k++) { const uint8_t c = p[k], l = c | 32; const uint32_t d = c >= '0' && c <= '9' ? c - 48u : hex && l >= 'a' && l <= 'f' ? l - 87u : 99; if (d == 99 || v > 0x10FFFF) done = 0; else v = v * (hex ? 16 : 10) + d; }
            if (done) xl_char(o, v);
        }
        if (done) p = s + 1; else putc_(o, '&');
    }
}

/* ---------------------------------------------------------------- the workbook */

typedef struct { char *name, *id, *part; int hidden, grid; } XlSheet;
typedef struct { XlZip z; XlSheet *s; uint32_t n; int from1904; char *texts, *styles; uint8_t *date; uint32_t ndate; conv_Buf words, ends; uint64_t nwords; } XlBook;
static char *xl_copy(const XlTok *t, const char *attr) {              /* an attribute; NULL: not there */
    uint64_t n; const uint8_t *v = xl_attr(t, attr, &n); if (!v) return NULL;
    XlTok a = {.kind = XT_TEXT, .a = v, .na = n}; conv_Buf o = {0}; xl_words(&o, &a, 0); putc_(&o, 0); return (char *)o.p;
}
static char *xl_path(const char *base, const char *to) {              /* xl/workbook.xml, worksheets/sheet1.xml -> xl/worksheets/sheet1.xml */
    char *o = (char *)conv_xrealloc(NULL, strlen(base) + strlen(to) + 2); const char *cut = strrchr(base, '/'); size_t n = 0;
    if (*to == '/') to++; else if (cut) { n = (size_t)(cut - base) + 1; memcpy(o, base, n); }
    while (*to) {                                                     /* . and .. are places, not names */
        const size_t m = strcspn(to, "/");
        if (m == 2 && !memcmp(to, "..", 2)) { if (n) n--; while (n && o[n - 1] != '/') n--; } else if (m && !(m == 1 && *to == '.')) { memcpy(o + n, to, m); n += m; if (to[m]) o[n++] = '/'; }
        to += m; if (*to) to++;
    }
    o[n] = 0; return o;
}
static int xl_ends(const char *s, const char *with) { const size_t a = strlen(s), b = strlen(with); return a >= b && !strcmp(s + a - b, with); }
static void xl_close(XlBook *b) {
    for (uint32_t k = 0; k < b->n; k++) { free(b->s[k].name); free(b->s[k].id); free(b->s[k].part); }
    free(b->s); free(b->texts); free(b->styles); free(b->date); free(b->words.p); free(b->ends.p); conv_unmap(&b->z.m);
}
static int xl_rels(XlBook *b, const char *of, int main, char **found) {      /* what a part points to */
    const char *cut = strrchr(of, '/'); const size_t dir = cut ? (size_t)(cut - of) + 1 : 0; char *at = (char *)conv_xrealloc(NULL, strlen(of) + 20); XlPart part; XlIn x; XlTok t; int rc;
    memcpy(at, of, dir); sprintf(at + dir, "_rels/%s.rels", of + dir); rc = xl_find(&b->z, at, &part); free(at);
    if (rc <= 0) return rc;
    if ((rc = xl_begin(&x, &b->z, &part))) return rc;
    while (!(rc = xl_next(&x, &t)) && t.kind != XT_END) if (t.kind == XT_OPEN && xl_is(&t, "Relationship")) {
        char *id = xl_copy(&t, "Id"), *type = xl_copy(&t, "Type"), *to = xl_copy(&t, "Target");
        if (id && type && to) {
            if (main) { if (xl_ends(type, "/officeDocument") && !*found) *found = xl_path(of, to); }
            else if (xl_ends(type, "/sharedStrings") && !b->texts) b->texts = xl_path(of, to);
            else if (xl_ends(type, "/styles") && !b->styles) b->styles = xl_path(of, to);
            else for (uint32_t k = 0; k < b->n; k++) if (b->s[k].id && !strcmp(b->s[k].id, id) && !b->s[k].part) { b->s[k].part = xl_path(of, to); b->s[k].grid = xl_ends(type, "/worksheet"); }
        }
        free(id); free(type); free(to);
    }
    xl_done(&x); return rc;
}
static int xl_book(XlBook *b, const char *path, char *err, size_t errlen) {
    memset(b, 0, sizeof *b); XlPart part; XlIn x; XlTok t; char *at = NULL; int rc;
    if (xl_open(&b->z, path, err, errlen)) return -1;
    if ((rc = xl_rels(b, "", 1, &at)) < 0) { free(at); return rc; }
    if (!at) at = v9_strdup("xl/workbook.xml");
    if (xl_ends(at, ".bin")) { free(at); return xl_no(&b->z, "it is a binary workbook (.xlsb): save it as .xlsx"); }
    if ((rc = xl_find(&b->z, at, &part)) <= 0) { free(at); return rc ? rc : xl_no(&b->z, "it is not an Excel file: there is no workbook in it"); }
    if ((rc = xl_begin(&x, &b->z, &part))) { free(at); return rc; }
    while (!(rc = xl_next(&x, &t)) && t.kind != XT_END) if (t.kind == XT_OPEN) {
        uint64_t n; const uint8_t *v;
        if (xl_is(&t, "workbookPr") && (v = xl_attr(&t, "date1904", &n)) != NULL) b->from1904 = (n == 1 && *v == '1') || (n == 4 && !memcmp(v, "true", 4));
        if (xl_is(&t, "sheet")) {
            b->s = (XlSheet *)conv_xrealloc(b->s, (b->n + 1) * sizeof *b->s); XlSheet *s = &b->s[b->n++]; memset(s, 0, sizeof *s);
            s->name = xl_copy(&t, "name"); s->id = xl_copy(&t, "id"); if (!s->name) s->name = v9_strdup(""); v = xl_attr(&t, "state", &n); s->hidden = v && !(n == 7 && !memcmp(v, "visible", 7));
        }
    }
    xl_done(&x);
    if (!rc) rc = xl_rels(b, at, 0, NULL);
    free(at);
    return rc < 0 ? -1 : 0;
}
/* is it a date: 1, or a number like all others: 0. Hours counted beyond a day ([h]:mm) stay numbers of days */
static int xl_dated(const uint8_t *f, uint64_t n) {
    int yes = 0;
    for (uint64_t k = 0; k < n && f[k] != ';'; k++) {
        const uint8_t c = f[k], l = c | 32;
        if (c == '"') { k++; while (k < n && f[k] != '"') k++; }
        else if (c == '\\' || c == '_' || c == '*') k++;
        else if (c == '[') { const uint8_t q = k + 1 < n ? f[k + 1] | 32 : 0; uint64_t e = k + 1; while (e < n && f[e] != ']' && (f[e] | 32) == q) e++; if ((q == 'h' || q == 'm' || q == 's') && e < n && f[e] == ']') return 0; while (k < n && f[k] != ']') k++; }
        else if (l == 'y' || l == 'd' || l == 'h' || l == 's' || l == 'm') yes = 1;
        else if (l == 'g' && n - k >= 7 && ieq(f + k, 7, "general")) k += 6;
    }
    return yes;
}
static int xl_styles(XlBook *b) {
    XlPart part; XlIn x; XlTok t; int rc = b->styles ? xl_find(&b->z, b->styles, &part) : 0, in = 0; uint32_t *own = NULL, nown = 0;
    if (rc <= 0) return rc;
    if ((rc = xl_begin(&x, &b->z, &part))) return rc;
    while (!(rc = xl_next(&x, &t)) && t.kind != XT_END) {
        if (xl_is(&t, "cellXfs") && t.kind != XT_TEXT && t.kind != XT_RAW) in = t.kind == XT_OPEN && !t.self;
        if (t.kind != XT_OPEN || (!xl_is(&t, "numFmt") && !(in && xl_is(&t, "xf")))) continue;
        uint64_t n = 0; const uint8_t *v = xl_attr(&t, "numFmtId", &n); int64_t id = 0; if (v && (!as_int(v, n, &id) || id < 0 || id > 1 << 24)) id = 0;
        if (*t.name == 'n') { char *f = xl_copy(&t, "formatCode"); if (f && nown < 1u << 16) { own = (uint32_t *)conv_xrealloc(own, (nown + 1) * 4ull); own[nown++] = (uint32_t)id << 1 | (uint32_t)xl_dated((const uint8_t *)f, strlen(f)); } free(f); continue; }
        int d = (id >= 14 && id <= 22) || (id >= 27 && id <= 36) || id == 45 || id == 47 || (id >= 50 && id <= 58);
        for (uint32_t k = 0; k < nown; k++) if (own[k] >> 1 == (uint32_t)id) d = own[k] & 1;
        if (b->ndate < 1u << 20) { if (!b->ndate || (b->ndate >= 64 && !(b->ndate & (b->ndate - 1)))) b->date = (uint8_t *)conv_xrealloc(b->date, b->ndate ? b->ndate * 2ull : 64); b->date[b->ndate++] = (uint8_t)d; }
    }
    xl_done(&x); free(own); return rc;
}
static int xl_shared(XlBook *b) {                                    /* the texts that many cells share */
    XlPart part; XlIn x; XlTok t; int rc = b->texts ? xl_find(&b->z, b->texts, &part) : 0, in = 0, sound = 0;
    if (rc <= 0) return rc;
    if ((rc = xl_begin(&x, &b->z, &part))) return rc;
    while (!(rc = xl_next(&x, &t)) && t.kind != XT_END) {
        if (t.kind == XT_TEXT || t.kind == XT_RAW) { if (in && !sound) xl_words(&b->words, &t, 1); continue; }
        const int go = t.kind == XT_OPEN && !t.self;
        if (xl_is(&t, "t")) in = go; else if (xl_is(&t, "rPh")) sound = go;      /* how it is spoken is not part of it */
        else if (xl_is(&t, "si") && (t.kind == XT_CLOSE || t.self)) { conv_put(&b->ends, &b->words.n, 8); b->nwords++; in = sound = 0; }
    }
    xl_done(&x); return rc;
}

/* ---------------------------------------------------------------- the cells */

enum { XK_NONE, XK_INT, XK_FLOAT, XK_BOOL, XK_DATE, XK_TEXT, XK_WORD, XK_ERROR, XK_EMPTY };
typedef struct { uint64_t *v; uint8_t *k; uint64_t rows, cap; conv_Buf text; uint32_t kinds, at; } XlCol;      /* v: a number, the bits of one, a place in text (its length in 4 bytes, then the text), or the number of a shared text */
typedef struct { const XlBook *b; XlCol *c; uint32_t n; uint64_t base, rows, full, filled, errors; int names; W5In *out; W5Keep *keep; } XlGrid;
static int xl_put(XlGrid *g, uint64_t row, uint32_t col, int kind, uint64_t v) {
    if (g->base == UINT64_MAX) g->base = row;
    row -= g->base;
    if (col >= g->n) { const uint32_t m = col + 1 > g->n * 2 ? col + 1 : g->n * 2; g->c = (XlCol *)conv_xrealloc(g->c, m * sizeof *g->c); memset(g->c + g->n, 0, (m - g->n) * sizeof *g->c); for (; g->n < m; g->n++) g->c[g->n].at = g->n; }
    XlCol *c = &g->c[col];
    if (row >= c->rows) {
        g->full += row + 1 - c->rows;
        if (g->full > 20000000 && g->full / 64 > g->filled) return xl_no(&g->b->z, "a few cells are very far apart, and all between them would be nulls: delete what is far outside of the table");
        if (row >= c->cap) { c->cap = row + 1 > c->cap * 2 ? row + 64 : c->cap * 2; c->v = (uint64_t *)conv_xrealloc(c->v, (size_t)c->cap * 8); c->k = (uint8_t *)conv_xrealloc(c->k, (size_t)c->cap); }
        memset(c->k + c->rows, 0, (size_t)(row + 1 - c->rows)); c->rows = row + 1; if (c->rows > g->rows) g->rows = c->rows;
    }
    g->filled++; g->errors += kind == XK_ERROR; c->k[row] = (uint8_t)kind; c->v[row] = v; if (row || !g->names) c->kinds |= 1u << kind;
    return 0;
}
static int xl_words_at(const XlGrid *g, const XlCol *c, uint64_t r, const uint8_t **p, uint64_t *n) {      /* the text of a text cell */
    if (c->k[r] == XK_TEXT) { uint32_t l; memcpy(&l, c->text.p + c->v[r], 4); *p = c->text.p + c->v[r] + 4; *n = l; return 1; }
    if (c->k[r] == XK_WORD) { const uint64_t *e = (const uint64_t *)(const void *)g->b->ends.p, k = c->v[r], a = k ? e[k - 1] : 0; *p = g->b->words.p + a; *n = e[k] - a; return 1; }
    return 0;
}
static int64_t xl_ms(const XlGrid *g, double d) {                    /* a day number as milliseconds since 1970. In the calendar from 1900 there is a 29th of February 1900 that never was */
    const double day = g->b->from1904 ? d - 24107 : d < 60 ? d - 25568 : d - 25569; return (int64_t)llround(day * 86400000.0);
}
static double xl_bits(uint64_t v) { double d; memcpy(&d, &v, 8); return d; }
static void xl_as_text(const XlGrid *g, const XlCol *c, uint64_t r, WJBuf *o) {      /* any cell */
    const uint8_t *p; uint64_t n; char t[32];
    if (xl_words_at(g, c, r, &p, &n)) { wjb_put(o, p, n); return; }
    switch (c->k[r]) {
    case XK_INT: wjb_put(o, t, (uint64_t)snprintf(t, sizeof t, "%lld", (long long)c->v[r])); break;
    case XK_FLOAT: wj_float(xl_bits(c->v[r]), o); break;
    case XK_BOOL: vu_s(o, c->v[r] ? "TRUE" : "FALSE"); break;
    case XK_DATE: {
        const double d = xl_bits(c->v[r]); const int64_t ms = xl_ms(g, d);
        if (d < 1) { const int64_t x = (int64_t)llround(d * 86400000.0); wjb_put(o, t, (uint64_t)snprintf(t, sizeof t, "%02d:%02d:%02d", (int)(x / 3600000), (int)(x / 60000 % 60), (int)(x / 1000 % 60))); if (x % 1000) wjb_put(o, t, (uint64_t)snprintf(t, sizeof t, ".%03d", (int)(x % 1000))); }
        else if (ms % 86400000 == 0) w5_iso(ms / 86400000, 3, o); else if (ms % 1000 == 0) w5_iso(ms / 1000, 6, o); else w5_iso(ms, 7, o);
        break; }
    default: break;
    }
}
static void xl_column(uint64_t i, void *arg) {                        /* the cells of a column get their type */
    XlGrid *g = (XlGrid *)arg; XlCol *c = &g->c[i]; W5In *o = &g->out[i]; W5Keep *k = &g->keep[i];
    const uint64_t skip = g->names ? 1 : 0, n = g->rows - skip; const uint32_t num = 1u << XK_INT | 1u << XK_FLOAT, logical = 1u << XK_BOOL, date = 1u << XK_DATE, not = 1u << XK_ERROR | 1u << XK_EMPTY, has = c->kinds & ~not;
    if (c->rows < g->rows) { c->v = (uint64_t *)conv_xrealloc(c->v, (size_t)g->rows * 8); c->k = (uint8_t *)conv_xrealloc(c->k, (size_t)g->rows); memset(c->k + c->rows, 0, (size_t)(g->rows - c->rows)); c->rows = g->rows; }
    uint8_t *valid = (uint8_t *)conv_kalloc(k, (size_t)n + 1); int nulls = 0, times = 0; o->rows = n;
    const int texts = !has || ((has & ~num) && (has & ~logical) && (has & ~date));
    for (uint64_t r = 0; r < n; r++) { const uint8_t q = c->k[r + skip]; valid[r] = q != XK_NONE && q != XK_ERROR && (q != XK_EMPTY || (has && texts)); nulls |= !valid[r]; }
    if (has == date) { times = 1; for (uint64_t r = 0; times && r < n; r++) if (valid[r]) times = xl_bits(c->v[r + skip]) < 1; }
    o->valid = nulls ? valid : NULL;
    if (texts || times) {
        WJBuf t = {0}; uint64_t *e = (uint64_t *)conv_kalloc(k, (size_t)n * 8 + 8); o->kind = W5I_TEXT;
        for (uint64_t r = 0; r < n; r++) { if (valid[r]) xl_as_text(g, c, r + skip, &t); e[r] = t.n; }
        if (!t.p) t.p = (uint8_t *)conv_xrealloc(NULL, 1);
        o->bytes = (const uint8_t *)conv_kept(k, t.p); o->ends = e;
    } else if (has == date) {
        int64_t *d = (int64_t *)conv_kalloc(k, (size_t)n * 8 + 8), fine = 0, hours = 0; o->kind = W5I_DATETIME; o->valid = NULL;
        for (uint64_t r = 0; r < n; r++) { d[r] = valid[r] ? xl_ms(g, xl_bits(c->v[r + skip])) : INT64_MIN; if (valid[r]) { fine |= d[r] % 1000; hours |= d[r] % 86400000; } }
        o->unit = fine ? 7 : hours ? 6 : 3; if (!fine) for (uint64_t r = 0; r < n; r++) if (valid[r]) d[r] /= hours ? 1000 : 86400000;
        o->values = d;
    } else {
        const int whole = has == 1u << XK_INT, b = has == logical; o->kind = W5I_NUMBERS; o->nk = b ? 'b' : whole ? 'i' : 'f'; o->nw = b ? 1 : 8; uint8_t *d = (uint8_t *)conv_kalloc(k, (size_t)n * 8 + 8);
        for (uint64_t r = 0; r < n; r++) if (valid[r]) { uint64_t v = c->v[r + skip]; if (b) { d[r] = v != 0; continue; } if (!whole && c->k[r + skip] == XK_INT) { const double x = (double)(int64_t)v; memcpy(&v, &x, 8); } memcpy(d + 8 * r, &v, 8); }
        o->values = d;
    }
    free(c->v); c->v = NULL; free(c->text.p); c->text.p = NULL;      /* k: 0 where nothing was */
}
static void xl_letters(uint32_t c, char o[8]) { char t[8]; int n = 0; c++; while (c) { t[n++] = (char)('A' + (c - 1) % 26); c = (c - 1) / 26; } for (int k = 0; k < n; k++) o[k] = t[n - 1 - k]; o[n] = 0; }
static int xl_cells(XlIn *x, XlGrid *g) {
    const uint64_t all = x->src.n; uint64_t told = 0; V9Part tell; v9_part_begin(&tell, "reading", x->src.packed ? all : 0);
    const XlBook *b = g->b; XlTok t; conv_Buf w = {0}; uint64_t row = 0, col = 0; int rc, in = 0, words = 0, sound = 0, type = 'n', inside = 0; uint32_t style = 0;
    while (!(rc = xl_next(x, &t)) && t.kind != XT_END) {
        if (t.kind == XT_TEXT || t.kind == XT_RAW) { if (words && !sound) { if (type == 'n' && t.kind == XT_TEXT) conv_put(&w, t.a, t.na); else xl_words(&w, &t, type != 'n'); } continue; }
        const int go = t.kind == XT_OPEN; uint64_t n; const uint8_t *v; int64_t to;
        if (xl_is(&t, "row")) {
            if (!go) continue;
            if (x->s.total_in - told >= 65536) { v9_part_add(&tell, x->s.total_in - told); told = x->s.total_in; }
            if ((v = xl_attr(&t, "r", &n)) != NULL) { if (!as_int(v, n, &to) || to <= (int64_t)row || to > XL_ROWS) { rc = xl_no(&b->z, "it is damaged: the rows of the sheet are not in order"); break; } row = (uint64_t)to; }
            else if (++row > XL_ROWS) { rc = xl_no(&b->z, "it is damaged: a sheet has at most 1048576 rows"); break; }
            col = 0; inside = !t.self;
        } else if (xl_is(&t, "c")) {
            if (go) {
                if (!inside) continue;
                col++;
                if ((v = xl_attr(&t, "r", &n)) != NULL) { uint64_t q = 0, c = 0; while (q < n && q < 4 && (v[q] | 32) >= 'a' && (v[q] | 32) <= 'z') c = c * 26 + (v[q++] | 32u) - 96; if (!c || c > XL_COLS) { rc = xl_no(&b->z, "it is damaged: a cell has no place"); break; } col = c; }
                else if (col > XL_COLS) { rc = xl_no(&b->z, "it is damaged: a sheet has at most 16384 columns"); break; }
                type = 'n'; if ((v = xl_attr(&t, "t", &n)) != NULL && n) type = n == 1 ? *v : *v == 's' ? 'x' : *v == 'i' ? 'x' : 'n';      /* str, inlineStr */
                style = 0; if ((v = xl_attr(&t, "s", &n)) != NULL && as_int(v, n, &to) && to > 0 && to < INT32_MAX) style = (uint32_t)to;
                w.n = 0; in = !t.self; words = sound = 0;
                continue;
            }
            if (!in) continue;
            in = words = 0; int kind = XK_NONE; uint64_t bits = 0; int64_t i = 0; double d = 0;
            if (type == 'x' || type == 'd') {
                int ok = 0; const int unit = type == 'd' ? date_unit(w.p, w.n) : -1; int64_t ms = unit >= 0 ? w5_parse_datetime(w.p, w.n, 7, &ok) : 0;
                if (ok) { d = (double)ms / 86400000.0 + (b->from1904 ? 24107 : 25569); if (!b->from1904 && d < 61) d -= 1; kind = XK_DATE; memcpy(&bits, &d, 8); }
                else { kind = w.n ? XK_TEXT : XK_EMPTY; bits = 0; }
            } else if (type == 's') { if (!as_int(w.p, w.n, &i) || i < 0 || (uint64_t)i >= b->nwords) { rc = xl_no(&b->z, "it is damaged: a cell names a text that is not there"); break; } const uint64_t *e = (const uint64_t *)(const void *)b->ends.p; kind = e[i] == (i ? e[i - 1] : 0) ? XK_EMPTY : XK_WORD; bits = (uint64_t)i; }
            else if (type == 'e') kind = XK_ERROR;
            else if (type == 'b') { if (w.n) { kind = XK_BOOL; bits = *w.p == '1' || (*w.p | 32) == 't'; } }
            else if (w.n) {
                const int dated = style < b->ndate && b->date[style];
                if (as_int(w.p, w.n, &i)) { kind = XK_INT; bits = (uint64_t)i; d = (double)i; } else if (as_float(w.p, w.n, &d) && isfinite(d)) { kind = XK_FLOAT; memcpy(&bits, &d, 8); } else kind = XK_TEXT;
                if (dated && kind != XK_TEXT && d >= 0 && d < 2958466) { kind = XK_DATE; memcpy(&bits, &d, 8); }
            }
            if (kind == XK_NONE) continue;
            if (g->base == UINT64_MAX && (kind == XK_EMPTY || kind == XK_ERROR)) continue;      /* the table begins with something */
            if (xl_put(g, row, (uint32_t)col - 1, kind, bits)) { rc = -1; break; }
            if (kind == XK_TEXT) { XlCol *c = &g->c[col - 1]; const uint32_t l = (uint32_t)w.n; c->v[row - g->base] = c->text.n; conv_put(&c->text, &l, 4); conv_put(&c->text, w.p, l); }
        } else if (xl_is(&t, "v") || xl_is(&t, "t")) words = go && !t.self && in && (*t.name == 't' || type != 'i'); else if (xl_is(&t, "rPh")) sound = go && !t.self;
        else if (xl_is(&t, "sheetData") && (!go || t.self)) break;
    }
    v9_part_end(&tell); free(w.p); return rc;
}
static int xl_sheet_no(const XlBook *b, const char *want) {           /* its name, or its number from 1; NULL: the first one that can be seen */
    if (want && *want) {
        for (uint32_t k = 0; k < b->n; k++) if (!strcmp(b->s[k].name, want)) return (int)k;
        int64_t i; if (as_int((const uint8_t *)want, strlen(want), &i) && i > 0 && i <= (int64_t)b->n) return (int)i - 1;
        WJBuf o = {0}; for (uint32_t k = 0; k < b->n && k < 20; k++) { vu_s(&o, k ? ", '" : "'"); vu_s(&o, b->s[k].name); vu_s(&o, "'"); } wjb_put(&o, "", 1);
        conv_fail(b->z.err, b->z.errlen, "%s: there is no sheet '%s', only %.400s", b->z.path, want, (const char *)o.p); free(o.p); return -1;
    }
    for (int seen = 1; seen >= 0; seen--) for (uint32_t k = 0; k < b->n; k++) if (b->s[k].grid && (!b->s[k].hidden || !seen)) return (int)k;
    return xl_no(&b->z, "there is no sheet with cells in it");
}
static int w5_read_xlsx_go(const char *path, W5XlsxRead *how, W5In **cols, uint32_t *ncols, W5Keep *keep, char *err, size_t errlen) {
    XlBook b; XlPart part; XlIn x; W5XlsxRead none; memset(&none, 0, sizeof none); if (!how) how = &none; how->errors = 0;
    int rc = xl_book(&b, path, err, errlen), at = rc ? -1 : xl_sheet_no(&b, how->sheet); XlGrid g; memset(&g, 0, sizeof g); g.b = &b; g.base = UINT64_MAX; g.names = !how->no_names;
    if (at < 0) rc = -1;
    else if (!b.s[at].grid || !b.s[at].part) rc = conv_fail(err, errlen, "%s: '%s' is no sheet of cells", path, b.s[at].name);
    else if (!(rc = xl_find(&b.z, b.s[at].part, &part))) rc = xl_no(&b.z, "it is damaged: the sheet is not in it");
    else if (rc > 0 && !(rc = xl_styles(&b)) && !(rc = xl_shared(&b)) && !(rc = xl_begin(&x, &b.z, &part))) { rc = xl_cells(&x, &g); xl_done(&x); }
    if (!rc && !g.rows) rc = conv_fail(err, errlen, "%s: the sheet '%s' is empty", path, b.s[at].name);
    if (!rc) {
        uint32_t n = 0; W5Map names; memset(&names, 0, sizeof names); *cols = (W5In *)conv_kalloc(keep, g.n * sizeof **cols + 1);
        for (uint32_t k = 0; k < g.n; k++) if (g.c[k].rows) { const XlCol q = g.c[n]; g.c[n++] = g.c[k]; if (n <= k) g.c[k] = q; }      /* a column with nothing in it is left out */
        g.n = n; g.out = *cols; g.keep = (W5Keep *)conv_xrealloc(NULL, n * sizeof *g.keep); memset(g.keep, 0, n * sizeof *g.keep);
        for (uint32_t k = 0; k < n; k++) {
            WJBuf t = {0}; char l[8]; int added = 0; if (g.names && g.c[k].k[0]) xl_as_text(&g, &g.c[k], 0, &t);
            while (t.n && t.p[t.n - 1] <= ' ') t.n--;
            uint64_t f = 0; while (f < t.n && t.p[f] <= ' ') f++; if (f) memmove(t.p, t.p + f, (size_t)(t.n -= f));
            if (!t.n) { xl_letters(g.c[k].at, l); vu_s(&t, l); }
            const uint64_t was = t.n; for (uint32_t z = 2; (void)w5map_put(&names, t.p, t.n, &added), !added; z++) { char q[16]; t.n = was; wjb_put(&t, q, (uint64_t)snprintf(q, sizeof q, "_%u", z)); }      /* the same name twice */
            (*cols)[k].name = (const uint8_t *)conv_kept(keep, t.p); (*cols)[k].name_len = (uint32_t)t.n;
        }
        w5map_free(&names);
        w5_map(threads_for(0), n, xl_column, &g);
        for (uint32_t k = 0; k < n; k++) { for (uint32_t q = 0; q < g.keep[k].n; q++) conv_kept(keep, g.keep[k].p[q]); free(g.keep[k].p); }
        free(g.keep); *ncols = n; rc = (int)n; how->errors = g.errors;
    }
    for (uint32_t k = 0; k < g.n; k++) { free(g.c[k].v); free(g.c[k].k); free(g.c[k].text.p); }
    free(g.c); xl_close(&b);
    return rc;
}
int w5_read_xlsx(const char *path, W5XlsxRead *how, W5In **cols, uint32_t *ncols, W5Keep *keep, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_IMPORT, VCOL_SUB_IMPORT, err, errlen); int rc_ = w5_read_xlsx_go(path, how, cols, ncols, keep, err, errlen);
    VLOG_DONE(c_, rc_, path, rc_ > 0 ? (*cols)[0].rows : 0); return rc_;
}
int w5_xlsx_sheets(const char *path, WJBuf *out, char *err, size_t errlen) {
    XlBook b; int rc = xl_book(&b, path, err, errlen);
    if (!rc) { wjb_put(out, "[", 1); for (uint32_t k = 0; k < b.n; k++) { vu_s(out, k ? ",{\"name\":" : "{\"name\":"); wj_quote((const uint8_t *)b.s[k].name, strlen(b.s[k].name), 0, out); vu_s(out, b.s[k].hidden ? ",\"hidden\":true" : ",\"hidden\":false"); vu_s(out, b.s[k].grid ? ",\"cells\":true}" : ",\"cells\":false}"); } wjb_put(out, "]", 1); }
    xl_close(&b); return rc;
}

/* ---------------------------------------------------------------- writing */

typedef struct { char *name; uint32_t crc; uint64_t packed, size, at; } XlEntry;
typedef struct { conv_Buf xml, packed; uint32_t crc; uint64_t first, n; int bad; } XlJob;
struct W5Xlsx { FILE *f; char *path; int own, cut; uint64_t at; XlEntry *e; uint32_t n; char **sheet; uint32_t nsheet; char *name; char (*letter)[8]; uint32_t nc, part; uint64_t on, done; conv_Buf head; conv_Buf rules, looks; uint32_t nrule, nlook; };      /* name ..: the sheet that is open. rules: its conditional formats; looks: what they give, for the whole book */
enum { XL_LEVEL = 4 };
static int xw_put(W5Xlsx *x, const void *p, uint64_t n, char *err, size_t errlen) { if (n && fwrite(p, 1, (size_t)n, x->f) != n) return conv_fail(err, errlen, "%s: it cannot be written: %s", x->path, strerror(errno)); x->at += n; return 0; }
static void xw_u(uint8_t *p, uint64_t v, int w) { for (int k = 0; k < w; k++) p[k] = (uint8_t)(v >> 8 * k); }
/* the sizes of a part come behind it, so the file is written from front to back */
static int xw_begin(W5Xlsx *x, const char *name, char *err, size_t errlen) {
    x->e = (XlEntry *)conv_xrealloc(x->e, (x->n + 1) * sizeof *x->e); XlEntry *e = &x->e[x->n++]; memset(e, 0, sizeof *e); e->name = v9_strdup(name); e->at = x->at; e->crc = (uint32_t)crc32(0, NULL, 0);
    uint8_t h[30] = {'P', 'K', 3, 4, 20, 0, 8, 8, 8, 0, 0, 0, 0x21, 0}; xw_u(h + 26, strlen(name), 2);
    return xw_put(x, h, 30, err, errlen) || xw_put(x, name, strlen(name), err, errlen) ? -1 : 0;
}
static int xw_end(W5Xlsx *x, char *err, size_t errlen) {
    XlEntry *e = &x->e[x->n - 1]; uint8_t t[16] = {'P', 'K', 7, 8};
    if (xw_put(x, "\3\0", 2, err, errlen)) return -1;                 /* the last block, an empty one */
    e->packed += 2; xw_u(t + 4, e->crc, 4); xw_u(t + 8, e->packed, 4); xw_u(t + 12, e->size, 4);
    if (e->packed >= UINT32_MAX || e->size >= UINT32_MAX || x->at >= UINT32_MAX) return conv_fail(err, errlen, "%s: more than 4 GB do not fit into an Excel file: write fewer rows or columns", x->path);
    return xw_put(x, t, 16, err, errlen);
}
static void xl_pack(XlJob *j) {                                       /* a piece that others can follow: it ends at a whole byte */
    z_stream z; memset(&z, 0, sizeof z); j->packed.n = 0; j->crc = (uint32_t)crc32(0, NULL, 0); if (j->xml.n >= 1u << 30 || deflateInit2(&z, XL_LEVEL, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) { j->bad = 1; return; }
    const uint64_t cap = (uint64_t)deflateBound(&z, (uLong)j->xml.n) + 64; if (j->packed.cap < cap) { j->packed.cap = cap; j->packed.p = (uint8_t *)conv_xrealloc(j->packed.p, (size_t)cap); }
    z.next_in = j->xml.p; z.avail_in = (uInt)j->xml.n; z.next_out = j->packed.p; z.avail_out = (uInt)(j->packed.cap < UINT32_MAX ? j->packed.cap : UINT32_MAX);
    if (deflate(&z, Z_SYNC_FLUSH) != Z_OK || z.avail_in || !z.avail_out) j->bad = 1;
    j->packed.n = z.total_out; deflateEnd(&z); j->crc = (uint32_t)crc32(j->crc, j->xml.p, (uInt)j->xml.n);
}
static int xw_job(W5Xlsx *x, XlJob *j, char *err, size_t errlen) {
    XlEntry *e = &x->e[x->n - 1]; if (j->bad) return conv_fail(err, errlen, "%s: a part of the sheet could not be packed", x->path);
    if (!j->xml.n) return 0;
    e->crc = (uint32_t)crc32_combine(e->crc, j->crc, (z_off_t)j->xml.n); e->size += j->xml.n; e->packed += j->packed.n; return xw_put(x, j->packed.p, j->packed.n, err, errlen);
}
static int xw_text(W5Xlsx *x, const char *t, uint64_t n, char *err, size_t errlen) { XlJob j; memset(&j, 0, sizeof j); conv_put(&j.xml, t, n); xl_pack(&j); const int rc = xw_job(x, &j, err, errlen); free(j.xml.p); free(j.packed.p); return rc; }
static int xw_part(W5Xlsx *x, const char *name, const WJBuf *t, char *err, size_t errlen) { return xw_begin(x, name, err, errlen) || xw_text(x, (const char *)t->p, t->n, err, errlen) || xw_end(x, err, errlen) ? -1 : 0; }

/* a text in XML. cell: what XML cannot hold is _x0001_. most: UTF-16 units that are allowed; -1: there were more */
static int xl_quote(conv_Buf *o, const uint8_t *p, uint64_t n, int cell, uint32_t most) {
    uint64_t at = 0, units = 0;
    for (uint64_t k = 0; k < n;) {
        const uint8_t c = p[k]; uint32_t v = c; int l = 1, odd = 0; const char *is = NULL; char t[16];
        if (c >= 0x80) {
            l = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2; v = c & (0x7Fu >> l); int ok = c >= 0xC2 && c < 0xF5 && k + (uint64_t)l <= n; for (int q = 1; ok && q < l; q++) { ok = (p[k + (uint64_t)q] & 0xC0) == 0x80; v = v << 6 | (p[k + (uint64_t)q] & 63); }
            if (!ok || (l == 3 && (v < 0x800 || (v >= 0xD800 && v < 0xE000))) || (l == 4 && (v < 0x10000 || v > 0x10FFFF))) { l = 1; is = "\xEF\xBF\xBD"; } else odd = v == 0xFFFE || v == 0xFFFF;
        } else if (c == '&') is = "&amp;"; else if (c == '<') is = "&lt;"; else if (c == '>') is = "&gt;"; else if (c == '"' && !cell) is = "&quot;";
        else if (c < 32) odd = !cell || (c != '\n' && c != '\t');
        else if (c == '_' && cell && n - k >= 7 && p[k + 1] == 'x' && p[k + 6] == '_') { uint32_t h; if (xl_hex(p + k + 2, &h)) is = "_x005F_"; }
        units += l == 4 ? 2 : odd && cell ? 7 : 1;
        if (units > most) { conv_put(o, p + at, k - at); return -1; }
        if (odd) { if (cell) snprintf(t, sizeof t, "_x%04X_", v); else strcpy(t, " "); is = t; }
        if (is) { conv_put(o, p + at, k - at); conv_put(o, is, strlen(is)); at = k + (uint64_t)l; }
        k += (uint64_t)l;
    }
    conv_put(o, p + at, n - at); return 0;
}
static inline void xl_s(conv_Buf *o, const char *t) { conv_put(o, t, strlen(t)); }
typedef struct { const W5Val *v; const char (*letter)[8]; uint32_t nc; uint64_t row; XlJob *j; int cut; } XlRows;      /* row: of the sheet, for the first row of the values */
static void xl_cell(conv_Buf *o, const char *at, const char *row, const char *type, int style) {
    xl_s(o, "<c r=\""); xl_s(o, at); xl_s(o, row); if (style) { const char t[2] = {(char)('0' + style), 0}; xl_s(o, "\" s=\""); xl_s(o, t); } if (type) { xl_s(o, "\" t=\""); xl_s(o, type); } xl_s(o, type && *type == 'i' ? "\">" : "\"><v>");
}
static int xl_words_out(conv_Buf *o, const char *at, const char *row, const uint8_t *p, uint64_t n, int style, int cut) {
    const uint64_t was = o->n; const int space = n && (p[0] <= ' ' || p[n - 1] <= ' ' || memchr(p, '\n', (size_t)n) || memchr(p, ' ', (size_t)n));
    xl_cell(o, at, row, "inlineStr", style); xl_s(o, space ? "<is><t xml:space=\"preserve\">" : "<is><t>"); const int rc = xl_quote(o, p, n, 1, XL_TEXT); if (rc && !cut) { o->n = was; return -1; } xl_s(o, "</t></is></c>"); return 0;
}
static void xl_day(conv_Buf *o, const char *at, const char *row, int64_t day, int64_t ms, int only, WJBuf *t) {      /* 1900-01-01 to 9999-12-31. only: a day without a time */
    const int64_t serial = day + (day < -25508 ? 25568 : 25569); xl_cell(o, at, row, NULL, only ? 2 : ms % 1000 ? 4 : 3); t->n = 0; if (ms) wj_float((double)serial + (double)ms / 86400000.0, t); else wj_int(serial, t);
    conv_put(o, t->p, t->n); xl_s(o, "</v></c>");
}
static int xl_digits(const uint8_t *p, uint64_t n) { int d = 0, zero = 0; for (uint64_t k = 0; k < n && (p[k] | 32) != 'e'; k++) if (p[k] >= '0' && p[k] <= '9' && (d || p[k] != '0')) { zero = p[k] == '0' ? zero + 1 : 0; d++; } return d - zero; }      /* without zeros at both ends */
static void xl_rows(uint64_t i, void *arg) {
    XlRows *s = (XlRows *)arg; XlJob *j = &s->j[i]; conv_Buf *o = &j->xml; WJBuf t = {0}; WJDoc d; wj_init(&d); o->n = 0; j->bad = 0;
    for (uint64_t r = j->first; r < j->first + j->n; r++) {
        char row[24]; snprintf(row, sizeof row, "%llu", (unsigned long long)(s->row + r)); xl_s(o, "<row r=\""); xl_s(o, row); xl_s(o, "\">");
        for (uint32_t c = 0; c < s->nc; c++) {
            const W5Val *v = &s->v[c]; const char *at = s->letter[c]; const uint8_t *p = NULL; uint64_t n = 0; if (v->valid && !v->valid[r]) continue;
            t.n = 0;
            if (v->kind == W5V_DATETIME) {
                int64_t q; memcpy(&q, v->data + 8 * r, 8); if (q == INT64_MIN) continue;
                static const int64_t per[] = {0, 0, 0, 0, 3600, 60, 1, 1000, 1000000, 1000000000}; int64_t day = 0, ms = 0; int ok = v->unit >= 2;
                if (v->unit == 2) day = q > -10000000 && q < 10000000 ? q * 7 : INT32_MAX; else if (v->unit == 3) day = q;
                else if (ok) { const int64_t a = per[v->unit], u = v->unit <= 5 ? 86400 / a : 86400 * (v->unit == 6 ? 1 : a), left = q - floordiv(q, u) * u; day = floordiv(q, u); if (v->unit <= 5) ms = left * a * 1000; else if (v->unit == 6) ms = left * 1000; else { ok = left % (a / 1000) == 0; ms = left / (a / 1000); } }
                if (ok && day >= -25567 && day <= 2932896) {          /* 1900-01-01 to 9999-12-31 */
                    xl_day(o, at, row, day, ms, v->unit <= 3, &t); continue;
                }
                w5_iso(q, v->unit, &t); p = t.p; n = t.n;
            } else if (v->kind == W5V_BYTES && (v->dtype == W5T_BYTE || v->dtype == W5T_BYTES)) { w5v_hex(v, r, &t); p = t.p; n = t.n; }
            else if (v->kind == W5V_BYTES && !v->formats) { const uint64_t a = r ? v->ends[r - 1] : 0; p = v->bytes + a; n = v->ends[r] - a; }
            else if (v->kind == W5V_LABELS) { uint32_t l; memcpy(&l, v->data + 4 * r, 4); const uint64_t a = l ? v->lends[l - 1] : 0; p = v->lbytes + a; n = v->lends[l] - a; }
            else {
                if (w5v_json(v, r, 0, &t) || !t.n) continue;
                if (v->kind == W5V_NUMBERS || v->kind == W5V_DECIMAL) {
                    if (*t.p == 't' || *t.p == 'f') { xl_cell(o, at, row, "b", 0); xl_s(o, *t.p == 't' ? "1</v></c>" : "0</v></c>"); continue; }
                    const uint8_t q = t.p[t.p[0] == '-' && t.n > 1]; if (q < '0' || q > '9') { xl_cell(o, at, row, "e", 0); xl_s(o, "#NUM!</v></c>"); continue; }      /* no number: nan, inf */
                    if (v->k == 'f' || xl_digits(t.p, t.n) <= 15) { xl_cell(o, at, row, NULL, 0); conv_put(o, t.p, t.n); xl_s(o, "</v></c>"); continue; }
                } else if (*t.p == '"') { wj_clear(&d); const int64_t q = wj_parse(&d, t.p, t.n); if (q >= 0) { p = d.text + d.node[q].v.s.a; n = d.node[q].v.s.b; } }
                if (!p) { p = t.p; n = t.n; }
            }
            if (xl_words_out(o, at, row, p, n, 0, s->cut)) { j->bad = 2; j->first = r; j->n = c; goto out; }
        }
        xl_s(o, "</row>");
    }
    xl_pack(j);
out:
    free(t.p); wj_free(&d);
}
/* a name as Excel allows it: 31 characters, none of []:*?/\, not there yet */
static char *xl_sheet_name(const W5Xlsx *x, const char *want, uint32_t part) {
    char *o = (char *)conv_xrealloc(NULL, 200);
    for (uint32_t turn = part; ; turn++) {
        char end[16] = ""; if (turn > 1) snprintf(end, sizeof end, " (%u)", turn);
        uint32_t most = 31 - (uint32_t)strlen(end), units = 0, n = 0; const uint8_t *p = (const uint8_t *)want;
        while (*p && n < 150) { const int l = *p < 0x80 ? 1 : *p >= 0xF0 ? 4 : *p >= 0xE0 ? 3 : 2; units += l == 4 ? 2 : 1; if (units > most) break; for (int k = 0; k < l && *p; k++, p++) { const int odd = *p < 32 || strchr("[]:*?/\\", *p) || (*p == '\'' && (!n || !p[1])); o[n++] = (char)(odd ? '_' : *p); } }
        o[n] = 0; if (!n) strcpy(o, "Sheet"); if (!v9_strcasecmp(o, "history")) strcat(o, "_"); strcat(o, end);
        int there = 0; for (uint32_t k = 0; k < x->nsheet; k++) there |= !v9_strcasecmp(x->sheet[k], o);
        if (!there) return o;
        if (!turn) turn = 1;
    }
}
W5Xlsx *w5_xlsx_new(const char *path, FILE *f, int cut, char *err, size_t errlen) {
    if (!f && vcol_name_free(path, err, errlen)) return NULL;
    W5Xlsx *x = (W5Xlsx *)conv_xrealloc(NULL, sizeof *x); memset(x, 0, sizeof *x); x->path = v9_strdup(path); x->f = f; x->cut = cut;
    if (!f) { x->own = 1; if (!(x->f = v9_fopen(path, "wb"))) { conv_fail(err, errlen, "%s: %s", path, strerror(errno)); free(x->path); free(x); return NULL; } }
    return x;
}
static int xw_top(W5Xlsx *x, const char *want, uint32_t part, const conv_Buf *head, char *err, size_t errlen) {
    char name[60]; x->sheet = (char **)conv_xrealloc(x->sheet, (x->nsheet + 1) * sizeof *x->sheet); char *t = xl_sheet_name(x, want, part); x->sheet[x->nsheet++] = t;
    snprintf(name, sizeof name, "xl/worksheets/sheet%u.xml", x->nsheet); return xw_begin(x, name, err, errlen) || xw_text(x, (const char *)head->p, head->n, err, errlen) ? -1 : 0;
}
static int xw_foot(W5Xlsx *x, char *err, size_t errlen) { if (!x->on) return 0; char t[120]; snprintf(t, sizeof t, "</sheetData><autoFilter ref=\"A1:%s%llu\"/>", x->letter[x->nc - 1], (unsigned long long)x->on); x->on = 0;
    conv_Buf f = {0}; xl_s(&f, t); conv_put(&f, x->rules.p, x->rules.n); xl_s(&f, "</worksheet>"); x->rules.n = 0; x->nrule = 0; int rc = 0;
    for (uint64_t at = 0; at < f.n && !rc; at += 1u << 26) rc = xw_text(x, (const char *)f.p + at, f.n - at < 1u << 26 ? f.n - at : 1u << 26, err, errlen);
    free(f.p); return rc || xw_end(x, err, errlen) ? -1 : 0;
}
/* a new sheet: names, wide: of its columns */
static int xw_sheet(W5Xlsx *x, const char *name, uint32_t nc, const char *const *names, const uint32_t *len, const uint32_t *wide, char *err, size_t errlen) {
    if (xw_foot(x, err, errlen)) return -1;
    free(x->name); x->name = v9_strdup(name); x->letter = (char (*)[8])conv_xrealloc(x->letter, nc * sizeof *x->letter); x->nc = nc; x->part = 1; x->done = 0; x->head.n = 0;
    xl_s(&x->head, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><sheetViews><sheetView workbookViewId=\"0\"><pane ySplit=\"1\" topLeftCell=\"A2\" activePane=\"bottomLeft\" state=\"frozen\"/></sheetView></sheetViews><cols>");
    for (uint32_t c = 0; c < nc; c++) { char q[100]; conv_put(&x->head, q, (uint64_t)snprintf(q, sizeof q, "<col min=\"%u\" max=\"%u\" width=\"%u\" customWidth=\"1\"/>", c + 1, c + 1, (wide[c] > 60 ? 60 : wide[c]) + 3)); xl_letters(c, x->letter[c]); }
    xl_s(&x->head, "</cols><sheetData><row r=\"1\">");
    for (uint32_t c = 0; c < nc; c++) (void)xl_words_out(&x->head, x->letter[c], "1", (const uint8_t *)names[c], len[c], 1, 1);
    xl_s(&x->head, "</row>"); if (xw_top(x, name, 1, &x->head, err, errlen)) return -1;
    x->on = 1; return 0;
}
/* cells that come from anywhere, on a sheet of their own: at most XL_ROWS - 1 rows. t: 0 nothing, n a number as p has it, s a text, b yes or no (n), d a day, t a day with ms, e no number. get: called for one
 * row after the other, twice for the first ones; what p shows has to last until the next call */
typedef struct { char t; const uint8_t *p; uint64_t n; int64_t day, ms; } W5XlCell;
typedef int (*W5XlGet)(void *arg, uint64_t row, uint32_t col, W5XlCell *o);
static void xl_pack_all(uint64_t i, void *arg) { xl_pack((XlJob *)arg + i); }
static int w5_xlsx_cells(W5Xlsx *x, const char *name, const char *const *names, uint32_t nc, uint64_t rows, W5XlGet get, void *arg, char *err, size_t errlen) {
    if (!nc || nc > XL_COLS) return conv_fail(err, errlen, "%s: a sheet has 1 to 16384 columns, not %u", x->path, nc);
    if (rows >= XL_ROWS) return conv_fail(err, errlen, "%s: a sheet has at most 1048576 rows", x->path);
    uint32_t *len = (uint32_t *)conv_xrealloc(NULL, nc * 8ull), *wide = len + nc; int rc = 0; W5XlCell o; WJBuf t = {0};
    for (uint32_t c = 0; c < nc; c++) { len[c] = (uint32_t)strlen(names[c]); wide[c] = len[c] < 6 ? 6 : len[c]; }
    for (uint64_t r = 0; r < rows && r < 50 && !rc; r++) for (uint32_t c = 0; c < nc && !rc; c++) { o = (W5XlCell){0}; if (get(arg, r, c, &o)) { rc = conv_fail(err, errlen, "out of memory"); break; } const uint64_t n = o.t == 'd' ? 10 : o.t == 't' ? 19 : o.t == 'n' || o.t == 's' ? o.n : 5; if (n > wide[c]) wide[c] = n > 60 ? 60 : (uint32_t)n; }
    if (!rc) rc = xw_sheet(x, name, nc, names, len, wide, err, errlen);
    const int threads = threads_for(0); const uint32_t most = (uint32_t)threads * 2; XlJob *j = (XlJob *)calloc(most, sizeof *j); if (!j) abort();
    for (uint64_t r = 0; r < rows && !rc;) {
        uint32_t jobs = 0;
        for (; jobs < most && r < rows && !rc; jobs++) {
            conv_Buf *b = &j[jobs].xml; b->n = 0; j[jobs].bad = 0;
            for (uint32_t k = 0; k < XL_PART && r < rows && !rc; k++, r++) {
                char row[24]; snprintf(row, sizeof row, "%llu", (unsigned long long)(r + 2)); xl_s(b, "<row r=\""); xl_s(b, row); xl_s(b, "\">");
                for (uint32_t c = 0; c < nc && !rc; c++) {
                    const char *at = x->letter[c]; o = (W5XlCell){0}; if (get(arg, r, c, &o)) { rc = conv_fail(err, errlen, "out of memory"); break; }
                    if (o.t == 'n') { xl_cell(b, at, row, NULL, 0); conv_put(b, o.p, o.n); xl_s(b, "</v></c>"); }
                    else if (o.t == 'b') { xl_cell(b, at, row, "b", 0); xl_s(b, o.n ? "1</v></c>" : "0</v></c>"); }
                    else if (o.t == 'e') { xl_cell(b, at, row, "e", 0); xl_s(b, "#NUM!</v></c>"); }
                    else if (o.t == 'd' || o.t == 't') xl_day(b, at, row, o.day, o.ms, o.t == 'd', &t);
                    else if (o.t == 's' && xl_words_out(b, at, row, o.p, o.n, 0, x->cut)) rc = conv_fail(err, errlen, "row %llu of column '%s' has a text of more than 32767 characters, the most that a cell of Excel holds", (unsigned long long)r, names[c]);
                }
                xl_s(b, "</row>");
            }
        }
        if (!rc) { w5_map(threads, jobs, xl_pack_all, j); for (uint32_t q = 0; q < jobs && !rc; q++) rc = xw_job(x, &j[q], err, errlen); x->on = r + 1; }
    }
    for (uint32_t q = 0; q < most; q++) { free(j[q].xml.p); free(j[q].packed.p); }
    free(j); free(len); free(t.p); return rc;
}
static int w5_xlsx_sheet_go(W5Xlsx *x, const char *name, W5Many *s, const char *const *columns, uint32_t k, const uint64_t *rows, uint64_t m, int64_t limit, char *err, size_t errlen) {
    const uint32_t nc = columns ? k : w5set_ncols(s); uint64_t total = rows ? m : w5set_rows(s), n = 0; if (limit >= 0 && total > (uint64_t)limit) total = (uint64_t)limit;
    if (!nc || nc > XL_COLS) return conv_fail(err, errlen, "%s: a sheet has 1 to 16384 columns, not %u", x->path, nc);
    if (!name && (!x->on || nc != x->nc)) return conv_fail(err, errlen, "%s: more rows for a sheet need its columns", x->path);
    uint32_t *col = (uint32_t *)conv_xrealloc(NULL, nc * 4ull); for (uint32_t c = 0; c < nc; c++) { const int64_t i = columns ? w5set_find_col(s, (const uint8_t *)columns[c], (uint32_t)strlen(columns[c])) : (int64_t)c; if (i < 0) { free(col); return conv_fail(err, errlen, "no column '%s'", columns[c]); } col[c] = (uint32_t)i; }
    W5Val *v = (W5Val *)calloc(nc + 1ull, sizeof *v); WJBuf t = {0};
    const int threads = threads_for(0); const uint32_t most = (uint32_t)threads * 2; XlJob *j = (XlJob *)calloc(most, sizeof *j); W5ScanOpt so = {.cols = col, .nc = nc, .batch_bytes = 64ull << 20}; W5Scan *sc = total ? w5scan_open_opt(s, &so, err, errlen) : NULL;
    int rc = !v || !j ? conv_fail(err, errlen, "out of memory") : total && !sc ? -1 : 0, more = 0;
    if (sc) { sc->end = total; if (rows) { sc->ids = (uint64_t *)box_xmalloc(total * 8); memcpy(sc->ids, rows, total * 8); } }
    if (!rc && sc) more = w5scan_next(sc, v, &n, err, errlen);
    if (more < 0) rc = -1;
    if (!rc && name) {
        const char **nm = (const char **)conv_xrealloc(NULL, nc * sizeof *nm); uint32_t *len = (uint32_t *)conv_xrealloc(NULL, nc * 8ull), *wide = len + nc;
        for (uint32_t c = 0; c < nc; c++) {                           /* as wide as the name and the first values */
            uint32_t w = 0; nm[c] = (const char *)w5set_col_name(s, col[c], &w); len[c] = w; if (w < 6) w = 6;
            for (uint64_t r = 0; more == 1 && r < n && r < 50; r++) { t.n = 0; if (v[c].kind == W5V_DATETIME) t.n = v[c].unit <= 3 ? 10 : 19; else if (v[c].kind == W5V_NUMBERS || v[c].kind == W5V_LABELS || v[c].kind == W5V_DECIMAL || (v[c].kind == W5V_BYTES && !v[c].formats)) (void)w5v_json(&v[c], r, 0, &t); if (t.n > w) w = t.n > 60 ? 60 : (uint32_t)t.n; }
            wide[c] = w;
        }
        rc = xw_sheet(x, name, nc, nm, len, wide, err, errlen); free((void *)nm); free(len);
    }
    while (!rc && more == 1) {
        for (uint64_t at = 0; at < n && !rc;) {
            if (x->on == XL_ROWS) { if ((rc = xw_foot(x, err, errlen)) || (rc = xw_top(x, x->name, ++x->part, &x->head, err, errlen))) break; x->on = 1; }      /* the rest on one more sheet */
            uint64_t now = n - at < XL_ROWS - x->on ? n - at : XL_ROWS - x->on; uint32_t jobs = 0; if (now > (uint64_t)most * XL_PART) now = (uint64_t)most * XL_PART;
            for (uint64_t q = 0; q < now; q += XL_PART) { j[jobs].first = at + q; j[jobs++].n = now - q < XL_PART ? now - q : XL_PART; }
            XlRows a = {.v = v, .letter = (const char (*)[8])x->letter, .nc = nc, .row = x->on + 1 - at, .j = j, .cut = x->cut}; w5_map(threads, jobs, xl_rows, &a);
            for (uint32_t q = 0; q < jobs && !rc; q++) {
                if (j[q].bad == 2) { uint32_t l; const uint8_t *nm = w5set_col_name(s, col[j[q].n], &l); rc = conv_fail(err, errlen, "row %llu of column '%.*s' has a text of more than 32767 characters, the most that a cell of Excel holds", (unsigned long long)(x->done + j[q].first), (int)l, (const char *)nm); }
                else rc = xw_job(x, &j[q], err, errlen);
            }
            at += now; x->on += now; if (!rc && v9_step(x->done + at, total)) rc = conv_fail(err, errlen, "stopped");
        }
        x->done += n; for (uint32_t c = 0; c < nc; c++) w5v_free(&v[c]);
        if (!rc && (more = w5scan_next(sc, v, &n, err, errlen)) < 0) rc = -1;
    }
    for (uint32_t c = 0; v && more == 1 && c < nc; c++) w5v_free(&v[c]);
    for (uint32_t q = 0; j && q < most; q++) { free(j[q].xml.p); free(j[q].packed.p); }
    w5scan_close(sc); free(v); free(j); free(col); free(t.p); return rc;
}
int w5_xlsx_sheet(W5Xlsx *x, const char *name, W5Many *s, const char *const *columns, uint32_t k, const uint64_t *rows, uint64_t m, int64_t limit, char *err, size_t errlen) {
    VLOG_ENTER(s, "W5Many"); VlogHook c_ = vlog_in(VCOL_OP_EXPORT, VCOL_SUB_EXPORT, err, errlen); const int rc_ = w5_xlsx_sheet_go(x, name, s, columns, k, rows, m, limit, err, errlen);
    VLOG_DONE(c_, rc_, s ? s->path : NULL, 0); VLOG_LEAVE(s); return rc_;
}
#define XL_HEAD "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
#define XL_REL "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
#define XL_TYPE "application/vnd.openxmlformats-officedocument.spreadsheetml."
int w5_xlsx_end(W5Xlsx *x, int keep, char *err, size_t errlen) {
    if (!x) return 0;
    int rc = keep ? xw_foot(x, err, errlen) : -1; WJBuf b = {0}, r = {0}, c = {0}; char t[300];
    if (!rc && !x->nsheet) rc = conv_fail(err, errlen, "%s: a workbook needs a sheet", x->path);
    if (!rc) {
        vu_s(&b, XL_HEAD "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" xmlns:r=\"" XL_REL "\"><sheets>"); vu_s(&r, XL_HEAD "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">");
        vu_s(&c, XL_HEAD "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/><Override PartName=\"/xl/workbook.xml\" ContentType=\"" XL_TYPE "sheet.main+xml\"/><Override PartName=\"/xl/styles.xml\" ContentType=\"" XL_TYPE "styles+xml\"/>");
        for (uint32_t k = 0; k < x->nsheet; k++) {
            conv_Buf q = {0}; (void)xl_quote(&q, (const uint8_t *)x->sheet[k], strlen(x->sheet[k]), 0, UINT32_MAX); vu_s(&b, "<sheet name=\""); wjb_put(&b, q.p, q.n); free(q.p); snprintf(t, sizeof t, "\" sheetId=\"%u\" r:id=\"rId%u\"/>", k + 1, k + 1); vu_s(&b, t);
            snprintf(t, sizeof t, "<Relationship Id=\"rId%u\" Type=\"" XL_REL "/worksheet\" Target=\"worksheets/sheet%u.xml\"/>", k + 1, k + 1); vu_s(&r, t); snprintf(t, sizeof t, "<Override PartName=\"/xl/worksheets/sheet%u.xml\" ContentType=\"" XL_TYPE "worksheet+xml\"/>", k + 1); vu_s(&c, t);
        }
        vu_s(&b, "</sheets></workbook>"); snprintf(t, sizeof t, "<Relationship Id=\"rId%u\" Type=\"" XL_REL "/styles\" Target=\"styles.xml\"/></Relationships>", x->nsheet + 1); vu_s(&r, t); vu_s(&c, "</Types>");
        rc = xw_part(x, "xl/workbook.xml", &b, err, errlen); if (!rc) rc = xw_part(x, "xl/_rels/workbook.xml.rels", &r, err, errlen); if (!rc) rc = xw_part(x, "[Content_Types].xml", &c, err, errlen);
        r.n = 0; vu_s(&r, XL_HEAD "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"" XL_REL "/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>"); if (!rc) rc = xw_part(x, "_rels/.rels", &r, err, errlen);
        b.n = 0; vu_s(&b, XL_HEAD "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><numFmts count=\"3\"><numFmt numFmtId=\"164\" formatCode=\"yyyy\\-mm\\-dd\"/><numFmt numFmtId=\"165\" formatCode=\"yyyy\\-mm\\-dd hh:mm:ss\"/><numFmt numFmtId=\"166\" formatCode=\"yyyy\\-mm\\-dd hh:mm:ss.000\"/></numFmts>"
            "<fonts count=\"2\"><font><sz val=\"11\"/><name val=\"Calibri\"/></font><font><b/><sz val=\"11\"/><name val=\"Calibri\"/></font></fonts><fills count=\"2\"><fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill></fills><borders count=\"1\"><border><left/><right/><top/><bottom/><diagonal/></border></borders>"
            "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs><cellXfs count=\"5\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\"/><xf numFmtId=\"0\" fontId=\"1\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyFont=\"1\"/>");
        for (int k = 164; k < 167; k++) { snprintf(t, sizeof t, "<xf numFmtId=\"%d\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyNumberFormat=\"1\"/>", k); vu_s(&b, t); }
        vu_s(&b, "</cellXfs><cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles>"); if (x->nlook) { snprintf(t, sizeof t, "<dxfs count=\"%u\">", x->nlook); vu_s(&b, t); wjb_put(&b, x->looks.p, x->looks.n); vu_s(&b, "</dxfs>"); } vu_s(&b, "</styleSheet>"); if (!rc) rc = xw_part(x, "xl/styles.xml", &b, err, errlen);
        const uint64_t dir = x->at;
        for (uint32_t k = 0; k < x->n && !rc; k++) {
            const XlEntry *e = &x->e[k]; uint8_t h[46] = {'P', 'K', 1, 2, 20, 0, 20, 0, 8, 8, 8, 0, 0, 0, 0x21, 0}; xw_u(h + 16, e->crc, 4); xw_u(h + 20, e->packed, 4); xw_u(h + 24, e->size, 4); xw_u(h + 28, strlen(e->name), 2); xw_u(h + 42, e->at, 4);
            rc = xw_put(x, h, 46, err, errlen) || xw_put(x, e->name, strlen(e->name), err, errlen) ? -1 : 0;
        }
        uint8_t h[22] = {'P', 'K', 5, 6}; xw_u(h + 8, x->n, 2); xw_u(h + 10, x->n, 2); xw_u(h + 12, x->at - dir, 4); xw_u(h + 16, dir, 4);
        if (!rc && (x->n >= 65535 || x->at >= UINT32_MAX)) rc = conv_fail(err, errlen, "%s: more than 4 GB do not fit into an Excel file", x->path);
        if (!rc) rc = xw_put(x, h, 22, err, errlen);
        if (!rc && fflush(x->f)) rc = conv_fail(err, errlen, "%s: it cannot be written: %s", x->path, strerror(errno));
    }
    if (x->own && fclose(x->f) && !rc) rc = conv_fail(err, errlen, "%s: it cannot be written: %s", x->path, strerror(errno));
    for (uint32_t k = 0; k < x->n; k++) free(x->e[k].name);
    for (uint32_t k = 0; k < x->nsheet; k++) free(x->sheet[k]);
    free(x->e); free(x->sheet); free(x->path); free(x->name); free(x->letter); free(x->head.p); free(x->rules.p); free(x->looks.p); free(x); free(b.p); free(r.p); free(c.p); return keep ? rc : 0;
}
