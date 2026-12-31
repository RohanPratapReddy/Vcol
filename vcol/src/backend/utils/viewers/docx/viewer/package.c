/* package.c: the ZIP archive and the XML in it. Part of vcol.c, through ../docx.c. The file may come from anybody: every offset is checked, no document types, no entities but the five of XML, a limit for everything */
#include "viewer.h"

static uint32_t dxz_u(const uint8_t *p, int w) { uint32_t v = 0; for (int k = w - 1; k >= 0; k--) v = v << 8 | p[k]; return v; }
static void dxz_free(DxzFile *z) { for (uint32_t k = 0; k < z->np; k++) { free(z->part[k].name); free(z->part[k].own.p); } free(z->part); free(z->file); memset(z, 0, sizeof *z); }
static int dxz_open(DxzFile *z, const char *path, char *err, size_t errlen) {      /* z->file, z->n are there */
    const uint8_t *p = z->file; const uint64_t n = z->n; uint64_t at = UINT64_MAX;
#define DXZ_NO(what) return vu_fail(err, errlen, VU_E_DATA, "%s: %s", path, what)
    if (n >= 8 && !memcmp(p, "\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8)) DXZ_NO("it is protected by a password, or an old .doc file. Word can save it as .docx without a password");
    if (n < 22 || memcmp(p, "PK", 2)) DXZ_NO("this is no Word file (.docx)");
    for (uint64_t k = n - 22, back = 0; back <= 65535; k--, back++) { if (!memcmp(p + k, "PK\5\6", 4)) { at = k; break; } if (!k) break; }
    if (at == UINT64_MAX) DXZ_NO("it is cut off: the list of its parts is missing");
    const uint32_t m = dxz_u(p + at + 10, 2); uint64_t d = dxz_u(p + at + 16, 4);
    if (m == DXZ_PARTS || d == UINT32_MAX) DXZ_NO("files of more than 4 GB are not read");
    z->part = (DxzPart *)edit_xcalloc(((size_t)m + 1) * sizeof *z->part); z->cp = m + 1;
    for (uint32_t k = 0; k < m; k++) {
        if (d + 46 > at || memcmp(p + d, "PK\1\2", 4)) DXZ_NO("it is damaged: the list of its parts ends too early");
        const uint32_t nl = dxz_u(p + d + 28, 2); const uint64_t next = d + 46 + nl + dxz_u(p + d + 30, 2) + dxz_u(p + d + 32, 2), from = dxz_u(p + d + 42, 4), packed = dxz_u(p + d + 20, 4); DxzPart *a = &z->part[z->np];
        if (next > at || memchr(p + d + 46, 0, nl)) DXZ_NO("it is damaged: the list of its parts makes no sense");
        a->flags = (uint16_t)dxz_u(p + d + 8, 2); a->how = (uint16_t)dxz_u(p + d + 10, 2); a->time = dxz_u(p + d + 12, 4); a->crc = dxz_u(p + d + 16, 4); a->size = dxz_u(p + d + 24, 4);
        if (a->flags & 1) DXZ_NO("a part of it is protected by a password");
        if (from + 30 > n || memcmp(p + from, "PK\3\4", 4)) DXZ_NO("it is damaged: a part is not where it should be");
        const uint64_t data = from + 30 + dxz_u(p + from + 26, 2) + dxz_u(p + from + 28, 2);
        if (data > n || packed > n - data) DXZ_NO("it is cut off: a part ends behind the file");
        a->name = vu_dup(p + d + 46, nl); a->p = p + data; a->n = packed; z->np++; d = next;
    }
    return VU_OK;
}
static DxzPart *dxz_find(DxzFile *z, const char *name) { for (uint32_t k = 0; name && k < z->np; k++) if (!strcasecmp(z->part[k].name, name)) return &z->part[k]; return NULL; }
static int dxz_read(DxzFile *z, DxzPart *a, char *err, size_t errlen) {      /* into a->own */
    if (a->own.p || a->changed) return VU_OK;
    if (a->size > VCOL_PAPER_ROOM || z->out + a->size > 2ull * VCOL_PAPER_ROOM) return vu_fail(err, errlen, VU_E_LIMIT, "%s: it unpacks to more than is read", a->name);
    uint8_t *o = (uint8_t *)malloc((size_t)a->size + 1); int ok = o != NULL;
    if (!ok) return vu_fail(err, errlen, VU_E_FULL, "out of memory");
    if (a->how == 0) { ok = a->n == a->size; if (ok && a->n) memcpy(o, a->p, (size_t)a->n); }
    else if (a->how == 8) {
        z_stream s; memset(&s, 0, sizeof s); ok = inflateInit2(&s, -MAX_WBITS) == Z_OK;
        if (ok) { s.next_in = (Bytef *)(uintptr_t)a->p; s.avail_in = (uInt)a->n; s.next_out = o; s.avail_out = (uInt)a->size + 1; ok = inflate(&s, Z_FINISH) == Z_STREAM_END && s.total_out == a->size; inflateEnd(&s); }
    } else ok = 0;
    if (ok) ok = (uint32_t)crc32(crc32(0, NULL, 0), o, (uInt)a->size) == a->crc;
    if (!ok) { free(o); return vu_fail(err, errlen, VU_E_CORRUPT, "%s: this part is damaged, or packed in an unknown way", a->name); }
    o[a->size] = 0; a->own.p = o; a->own.n = a->size; a->own.cap = a->size + 1; z->out += a->size; return VU_OK;
}
static void dxz_set(DxzFile *z, const char *name, WJBuf *t) {         /* t is taken over */
    DxzPart *a = dxz_find(z, name);
    if (!a) {
        if (z->np == z->cp) { z->cp = z->cp ? 2 * z->cp : 16; z->part = (DxzPart *)edit_xrealloc(z->part, (size_t)z->cp * sizeof *z->part); }
        a = &z->part[z->np++]; memset(a, 0, sizeof *a); a->name = vu_dup(name, strlen(name)); a->time = 0x00210000;      /* 1980-01-01: ZIP knows nothing earlier */
    }
    free(a->own.p); a->own = *t; a->changed = 1; memset(t, 0, sizeof *t);
}
static void dxz_le(WJBuf *o, uint64_t v, int w) { uint8_t b[8]; for (int k = 0; k < w; k++) b[k] = (uint8_t)(v >> 8 * k); wjb_put(o, b, (uint64_t)w); }
/* the whole archive anew: parts that were not changed go over as they are packed */
static int dxz_write(DxzFile *z, WJBuf *o, char *err, size_t errlen) {
    WJBuf dir = {NULL, 0, 0}; int rc = VU_OK; uint32_t n = 0;
    for (uint32_t k = 0; k < z->np && !rc; k++) {
        const DxzPart *a = &z->part[k]; const uint32_t nl = (uint32_t)strlen(a->name); const uint8_t *p = a->p; uint64_t packed = a->n, size = a->size; uint32_t crc = a->crc; uint16_t how = a->how; uint8_t *own = NULL;
        if (a->changed) {
            z_stream s; memset(&s, 0, sizeof s); size = a->own.n; crc = (uint32_t)crc32(crc32(0, NULL, 0), a->own.p, (uInt)size); how = 8;
            if (size > VCOL_PAPER_ROOM || deflateInit2(&s, 6, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) { rc = vu_fail(err, errlen, VU_E_LIMIT, "%s: it is too large", a->name); break; }
            const uLong room = deflateBound(&s, (uLong)size); own = (uint8_t *)edit_xmalloc(room); s.next_in = a->own.p; s.avail_in = (uInt)size; s.next_out = own; s.avail_out = (uInt)room;
            if (deflate(&s, Z_FINISH) != Z_STREAM_END) rc = vu_fail(err, errlen, VU_E_OTHER, "%s: it could not be packed", a->name);
            packed = s.total_out; deflateEnd(&s); p = own;
        }
        const uint64_t at = o->n; const uint16_t flags = a->flags & 0x0800;      /* the name is UTF-8. A size behind the data is not needed: it stands in front here */
        if (!rc && at + packed > UINT32_MAX - (1u << 20)) rc = vu_fail(err, errlen, VU_E_LIMIT, "the file would be larger than 4 GB");
        if (!rc) {
            dxz_le(o, 0x04034B50, 4); dxz_le(o, 20, 2); dxz_le(o, flags, 2); dxz_le(o, how, 2); dxz_le(o, a->time, 4); dxz_le(o, crc, 4); dxz_le(o, packed, 4); dxz_le(o, size, 4); dxz_le(o, nl, 2); dxz_le(o, 0, 2); wjb_put(o, a->name, nl); if (packed) wjb_put(o, p, packed);
            dxz_le(&dir, 0x02014B50, 4); dxz_le(&dir, 20, 2); dxz_le(&dir, 20, 2); dxz_le(&dir, flags, 2); dxz_le(&dir, how, 2); dxz_le(&dir, a->time, 4); dxz_le(&dir, crc, 4); dxz_le(&dir, packed, 4); dxz_le(&dir, size, 4); dxz_le(&dir, nl, 2);
            dxz_le(&dir, 0, 6); dxz_le(&dir, 0, 2); dxz_le(&dir, 0, 4); dxz_le(&dir, at, 4); wjb_put(&dir, a->name, nl); n++;
        }
        free(own);
    }
    if (!rc) { const uint64_t at = o->n; if (dir.n) wjb_put(o, dir.p, dir.n); dxz_le(o, 0x06054B50, 4); dxz_le(o, 0, 4); dxz_le(o, n, 2); dxz_le(o, n, 2); dxz_le(o, dir.n, 4); dxz_le(o, at, 4); dxz_le(o, 0, 2); }
    free(dir.p); return rc;
}

/* ================================================================ XML */

static uint32_t dxx_new(DxxTree *t, uint32_t up) {
    if (t->n == t->cap) { t->cap = t->cap ? 2 * t->cap : 1024; t->x = (DxxNode *)edit_xrealloc(t->x, (size_t)t->cap * sizeof *t->x); }
    memset(&t->x[t->n], 0, sizeof *t->x); t->x[t->n].up = up; return t->n++;
}
static void dxx_hang(DxxTree *t, uint32_t up, uint32_t k) { DxxNode *a = &t->x[up]; t->x[k].prev = a->last; t->x[k].next = 0; if (a->last) t->x[a->last].next = k; else a->first = k; a->last = k; t->x[k].up = up; }
static void dxx_free(DxxTree *t) { free(t->t.p); free(t->x); memset(t, 0, sizeof *t); }
/* the text from `at` on becomes nodes below `up`. -> what is wrong */
static const char *dxx_read(DxxTree *t, uint64_t at, uint32_t up) {
    uint64_t k = at; const uint64_t n = t->t.n; uint32_t in = up; int deep = 0;
    while (k < n) {
        const uint8_t *p = t->t.p;
        if (t->n > DXX_NODES) return "it has too many parts";
        if (p[k] != '<') {
            const uint8_t *e = (const uint8_t *)memchr(p + k, '<', (size_t)(n - k)); const uint64_t z = e ? (uint64_t)(e - p) : n; const uint32_t x = dxx_new(t, in);
            t->x[x].at = t->x[x].in = k; t->x[x].back = t->x[x].z = z; dxx_hang(t, in, x); k = z; continue;
        }
        const char *stop = n - k > 3 && !memcmp(p + k, "<!--", 4) ? "-->" : n - k > 8 && !memcmp(p + k, "<![CDATA[", 9) ? "]]>" : n - k > 1 && p[k + 1] == '?' ? "?>" : NULL;
        if (stop) {                                                   /* it stays as it is, and means nothing here but for CDATA, which Word never writes */
            const size_t l = strlen(stop); uint64_t z = k + 2;
            while (z + l <= n && memcmp(p + z, stop, l)) z++;
            if (z + l > n) return "it ends in the middle";
            if (*stop == ']') return "it has text in a form that no Word file has";
            const uint32_t x = dxx_new(t, in); t->x[x].at = k; t->x[x].in = t->x[x].back = t->x[x].z = z + l; dxx_hang(t, in, x); k = z + l; continue;
        }
        if (n - k > 1 && p[k + 1] == '!') return "it has a document type, which no Word file has";
        uint64_t z = k + 1; uint8_t q = 0;
        for (; z < n; z++) { if (q) { if (p[z] == q) q = 0; } else if (p[z] == '"' || p[z] == '\'') q = p[z]; else if (p[z] == '>') break; }
        if (z >= n) return "it ends in the middle";
        if (p[k + 1] == '/') {
            if (in == up) return "a tag is closed that was not opened";
            const DxxNode *a = &t->x[in]; const uint64_t nm = a->nm;
            if (z - k < 2 + nm || memcmp(p + k + 2, p + a->name, (size_t)nm) || (z - k > 2 + nm && p[k + 2 + nm] > ' ')) return "its tags are not closed in order";
            t->x[in].back = k; t->x[in].z = z + 1; in = t->x[in].up; deep--; k = z + 1; continue;
        }
        const int self = p[z - 1] == '/'; uint64_t e = k + 1; const uint32_t x = dxx_new(t, in);
        while (e < z && p[e] > ' ' && p[e] != '/') e++;
        if (e == k + 1 || e - k - 1 > 200 || k + 1 > UINT32_MAX) return "a tag has no name";
        t->x[x].at = k; t->x[x].name = (uint32_t)(k + 1); t->x[x].nm = (uint16_t)(e - k - 1); t->x[x].in = t->x[x].back = t->x[x].z = z + 1; dxx_hang(t, in, x);
        if (!self) { if (++deep > DXX_DEEP) return "its parts lie too deep in each other"; in = x; }
        k = z + 1;
    }
    return in == up ? NULL : "it ends in the middle";
}
static int dxx_is(const DxxTree *t, uint32_t x, const char *name) {   /* without the prefix */
    const DxxNode *a = &t->x[x]; const uint8_t *p = t->t.p + a->name; uint32_t n = a->nm, k = 0; const size_t l = strlen(name);
    if (!n) return 0;
    while (k < n && p[k] != ':') k++;
    if (k < n) { p += k + 1; n -= k + 1; }
    return n == l && !memcmp(p, name, l);
}
static uint32_t dxx_child(const DxxTree *t, uint32_t x, const char *name) { for (uint32_t k = x ? t->x[x].first : 0; k; k = t->x[k].next) if (dxx_is(t, k, name)) return k; return 0; }
static uint32_t dxx_top(const DxxTree *t, const char *name) { for (uint32_t k = t->n ? t->x[0].first : 0; k; k = t->x[k].next) if (dxx_is(t, k, name)) return k; return 0; }      /* the outermost element. 0 is what holds it, and everywhere else "there is none" */
static uint32_t dxx_path(const DxxTree *t, uint32_t x, const char *a, const char *b) { const uint32_t k = dxx_child(t, x, a); return k ? dxx_child(t, k, b) : 0; }
static uint32_t dxx_deep(const DxxTree *t, uint32_t x, const char *name) {      /* the first one anywhere below x */
    for (uint32_t k = t->x[x].first; k;) { if (dxx_is(t, k, name)) return k; if (t->x[k].first) { k = t->x[k].first; continue; } while (k && k != x && !t->x[k].next) k = t->x[k].up; if (!k || k == x) return 0; k = t->x[k].next; }
    return 0;
}
/* the value of an attribute as it is written, found without its prefix; NULL: there is none */
static const uint8_t *dxx_raw(const DxxTree *t, uint32_t x, const char *name, uint64_t *n) {
    if (!x || !t->x[x].nm) return NULL;
    const uint8_t *p = t->t.p + t->x[x].name + t->x[x].nm, *e = t->t.p + t->x[x].in - 1; const size_t l = strlen(name);
    while (p < e) {
        while (p < e && (*p <= ' ' || *p == '/')) p++;
        const uint8_t *a = p; while (p < e && *p != '=' && *p > ' ') { if (*p == ':') a = p + 1; p++; }
        const uint64_t m = (uint64_t)(p - a);
        while (p < e && *p != '"' && *p != '\'') p++;
        if (p >= e) return NULL;
        const uint8_t q = *p++, *v = p; while (p < e && *p != q) p++;
        if (m == l && !memcmp(a, name, l)) { *n = (uint64_t)(p - v); return v; }
        p++;
    }
    return NULL;
}
static void dxx_plain(const uint8_t *p, uint64_t n, WJBuf *o) {       /* &amp; and so on become what they mean */
    static const struct { const char *w; char c; } known[] = {{"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}};
    for (uint64_t k = 0; k < n;) {
        const uint8_t *a = (const uint8_t *)memchr(p + k, '&', (size_t)(n - k)); const uint64_t z = a ? (uint64_t)(a - p) : n;
        if (z > k) wjb_put(o, p + k, z - k);
        if (!a) return;
        uint64_t e = z + 1; while (e < n && e < z + 12 && p[e] != ';') e++;
        int done = 0; const uint64_t m = e - z - 1;
        if (e < n && p[e] == ';') {
            for (int i = 0; i < 5 && !done; i++) if (m == strlen(known[i].w) && !memcmp(p + z + 1, known[i].w, (size_t)m)) { wjb_put(o, &known[i].c, 1); done = 1; }
            if (!done && m > 1 && p[z + 1] == '#') {
                const int hex = p[z + 2] == 'x'; uint32_t v = 0; done = 1;
                for (uint64_t i = z + 2 + (uint64_t)hex; i < e && done; i++) { const int d = hx_digit(p[i]); if (d < 0 || (!hex && d > 9) || v > 0x10FFFF) done = 0; else v = v * (hex ? 16u : 10u) + (uint32_t)d; }
                if (done) mdv_put(o, v);
            }
        }
        if (done) k = e + 1; else { wjb_put(o, "&", 1); k = z + 1; }
    }
}
static char *dxx_attr(const DxxTree *t, uint32_t x, const char *name) { uint64_t n = 0; const uint8_t *p = dxx_raw(t, x, name, &n); WJBuf o = {NULL, 0, 0}; if (!p) return NULL; dxx_plain(p, n, &o); wjb_put(&o, "", 1); return (char *)o.p; }      /* free() it */
static int dxx_says(const DxxTree *t, uint32_t x, const char *name, const char *what) { uint64_t n = 0; const uint8_t *p = dxx_raw(t, x, name, &n); return p && n == strlen(what) && !memcmp(p, what, (size_t)n); }
static int64_t dxx_int(const DxxTree *t, uint32_t x, const char *name, int64_t none) {
    uint64_t n = 0, k = 0; const uint8_t *p = dxx_raw(t, x, name, &n); int64_t v = 0; int minus = 0;
    if (!p || !n) return none;
    if (*p == '-') { minus = 1; k = 1; }
    if (k == n || !mdm_digit(p[k])) return none;
    for (; k < n && mdm_digit(p[k]) && v < 1000000000000; k++) v = v * 10 + p[k] - '0';      /* 12.5pt, as the strict form has it, counts as 12 */
    return minus ? -v : v;
}
static int dxx_on(const DxxTree *t, uint32_t x) { uint64_t n = 0; const uint8_t *p = dxx_raw(t, x, "val", &n); return !p || !((n == 1 && *p == '0') || (n == 5 && !memcmp(p, "false", 5)) || (n == 3 && !memcmp(p, "off", 3)) || (n == 4 && !memcmp(p, "none", 4))); }
static void dxx_words(const DxxTree *t, uint32_t x, WJBuf *o) { for (uint32_t k = t->x[x].first; k; k = t->x[k].next) if (!t->x[k].nm && t->x[k].at == t->x[k].in) dxx_plain(t->t.p + t->x[k].at, t->x[k].z - t->x[k].at, o); }      /* the text directly in x; no comments */
static void dxx_put(const DxxTree *t, uint32_t x, WJBuf *o) {         /* a node as XML */
    const DxxNode *a = &t->x[x];
    if (!a->changed) { if (a->z > a->at) wjb_put(o, t->t.p + a->at, a->z - a->at); return; }
    if (x) {
        if (a->back == a->z && a->first) { WJBuf name = {NULL, 0, 0}; wjb_put(o, t->t.p + a->at, a->in - a->at - 2); vu_s(o, ">"); for (uint32_t k = a->first; k; k = t->x[k].next) dxx_put(t, k, o); wjb_put(&name, t->t.p + a->name, a->nm); vu_s(o, "</"); wjb_put(o, name.p, name.n); vu_s(o, ">"); free(name.p); return; }      /* <x/> got something in it */
        wjb_put(o, t->t.p + a->at, a->in - a->at);
    }
    for (uint32_t k = a->first; k; k = t->x[k].next) dxx_put(t, k, o);
    if (x && a->z > a->back) wjb_put(o, t->t.p + a->back, a->z - a->back);
}
static void dxx_mark(DxxTree *t, uint32_t x) { for (;; x = t->x[x].up) { t->x[x].changed = 1; if (!x) return; } }      /* from here up, nothing may be copied whole */
static void dxx_text(WJBuf *o, const uint8_t *p, uint64_t n) {        /* as XML text. Characters that XML cannot hold go */
    for (uint64_t k = 0; k < n;) {
        uint32_t c = 0; const uint64_t l = mdv_cp(p + k, n - k, &c);
        if (c == '&') vu_s(o, "&amp;"); else if (c == '<') vu_s(o, "&lt;"); else if (c == '>') vu_s(o, "&gt;"); else if (c == '"') vu_s(o, "&quot;"); else if ((c >= 32 && c != 0xFFFE && c != 0xFFFF) || c == '\t') wjb_put(o, p + k, l);
        k += l;
    }
}
static int dxx_part(VcolPaper *v, const char *name, DxxTree *t, char *err, size_t errlen) {      /* a part as a tree. Nothing when it is not there */
    DxzPart *a = dxz_find(&v->z, name); int rc; const char *why;
    if (!a) return VU_OK;
    if ((rc = dxz_read(&v->z, a, err, errlen))) return rc;
    if (a->own.n > 1 && ((a->own.p[0] == 0xFF && a->own.p[1] == 0xFE) || (a->own.p[0] == 0xFE && a->own.p[1] == 0xFF))) hx_to_utf8(a->own.p[0] == 0xFF ? "utf-16le" : "utf-16be", a->own.p + 2, a->own.n - 2, &t->t);
    else if (a->own.n) wjb_put(&t->t, a->own.p, a->own.n);
    if (t->t.n > 3 && !memcmp(t->t.p, "\xEF\xBB\xBF", 3)) { t->t.n -= 3; memmove(t->t.p, t->t.p + 3, (size_t)t->t.n); }
    if (!wj_utf8(t->t.p ? t->t.p : (const uint8_t *)"", t->t.n)) return vu_fail(err, errlen, VU_E_DATA, "%s: %s: this is no text in UTF-8", v->path, name);
    dxx_new(t, 0); why = dxx_read(t, 0, 0); t->x[0].z = t->t.n;
    return why ? vu_fail(err, errlen, VU_E_DATA, "%s: %s: %s", v->path, name, why) : VU_OK;
}

/* ================================================================ what a part points to */

static char *dxr_path(const char *base, const char *to) {             /* word/document.xml, media/a.png -> word/media/a.png */
    char *o = (char *)edit_xmalloc(strlen(base) + strlen(to) + 2); const char *cut = strrchr(base, '/'); size_t n = 0;
    if (*to == '/') to++; else if (cut) { n = (size_t)(cut - base) + 1; memcpy(o, base, n); }
    while (*to) {
        const size_t m = strcspn(to, "/");
        if (m == 2 && !memcmp(to, "..", 2)) { if (n) n--; while (n && o[n - 1] != '/') n--; } else if (m && !(m == 1 && *to == '.')) { memcpy(o + n, to, m); n += m; if (to[m]) o[n++] = '/'; }
        to += m; if (*to) to++;
    }
    o[n] = 0; return o;
}
static char *dxr_name(const char *of) { const char *cut = strrchr(of, '/'); const size_t d = cut ? (size_t)(cut - of) + 1 : 0; char *o = (char *)edit_xmalloc(strlen(of) + 16); memcpy(o, of, d); memcpy(o + d, "_rels/", 6); snprintf(o + d + 6, strlen(of) - d + 10, "%s.rels", of + d); return o; }
static void dxr_free(DxRels *r) { for (uint32_t k = 0; k < r->n; k++) { free(r->r[k].id); free(r->r[k].type); free(r->r[k].to); } free(r->r); memset(r, 0, sizeof *r); }
static int dxr_read(VcolPaper *v, const char *of, DxRels *r, char *err, size_t errlen) {
    DxxTree t; char *name = dxr_name(of); memset(&t, 0, sizeof t); const int rc = dxx_part(v, name, &t, err, errlen); free(name);
    const uint32_t root = !rc && t.n ? dxx_top(&t, "Relationships") : 0; uint32_t n = 0;
    for (uint32_t k = root ? t.x[root].first : 0; k; k = t.x[k].next) n++;
    r->r = (DxRel *)edit_xcalloc(((size_t)n + 1) * sizeof *r->r);
    for (uint32_t k = root ? t.x[root].first : 0; k; k = t.x[k].next) {
        char *id = dxx_attr(&t, k, "Id"), *type = dxx_attr(&t, k, "Type"), *to = dxx_attr(&t, k, "Target"); const int out = dxx_says(&t, k, "TargetMode", "External");
        if (!id || !type || !to) { free(id); free(type); free(to); continue; }
        const char *last = strrchr(type, '/'); DxRel x = {id, vu_dup(last ? last + 1 : type, strlen(last ? last + 1 : type)), out ? vu_dup(to, strlen(to)) : dxr_path(of, to), out};
        free(type); free(to); r->r[r->n++] = x;
    }
    dxx_free(&t); return rc;
}
static const DxRel *dxr_id(const DxRels *r, const char *id) { for (uint32_t k = 0; id && k < r->n; k++) if (!strcmp(r->r[k].id, id)) return &r->r[k]; return NULL; }
static const DxRel *dxr_type(const DxRels *r, const char *type) { for (uint32_t k = 0; k < r->n; k++) if (!strcmp(r->r[k].type, type) && !r->r[k].outside) return &r->r[k]; return NULL; }
