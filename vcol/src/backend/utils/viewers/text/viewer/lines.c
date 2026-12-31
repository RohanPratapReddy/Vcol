/* lines.c: where lines begin. Part of vcol.c, through ../text.c */
#include "viewer.h"

static int vtx_end_at(const VcolText *v, const uint8_t *p, uint64_t n) {      /* p[0..n): does a line end with the unit here? \r\n ends with its \n */
    const uint32_t u = v->unit;
    if (u == 1) return *p == v->nl[0] || (*p == v->cr[0] && !(n > 1 && p[1] == v->nl[0]));
    return n >= u && (!memcmp(p, v->nl, u) || (!memcmp(p, v->cr, u) && !(n >= 2 * (uint64_t)u && !memcmp(p + u, v->nl, u))));
}
/* the ends in from..to. want > 0: only up to that one, *where is the byte behind it */
static int vtx_count(VcolText *v, uint64_t from, uint64_t to, uint64_t want, uint64_t *where, uint64_t *got, char *err, size_t errlen) {
    const uint32_t u = v->unit; uint8_t *p = (uint8_t *)edit_xmalloc(VTX_STEP + 8); uint64_t n = 0, step = want ? 1024 : VTX_STEP; int rc = VU_OK, done = 0;      /* the next line is mostly near */
    for (uint64_t at = from; at < to && !done;) {
        const uint64_t l = to - at < step ? to - at : step, rest = v->b->size - at - l, all = l + (rest < u ? rest : u);
        if ((rc = hxe_read(v->b, at, p, all, err, errlen))) break;
        uint64_t k = 0; if (u == 1 && v->nl[0] == 10 && v->cr[0] == 13) { if (all == l) p[l] = 0; while (k < l) { const uint64_t m = want && l - k > 512 ? 512 : l - k, c = vk()->breaks(p + k, m); if (want && n + c >= want) break; n += c; k += m; } }
        for (; k < l; k += u) if (vtx_end_at(v, p + k, all - k) && ++n == want) { *where = at + k + u; done = 1; break; }
        at += l; if (step < VTX_STEP) step *= 4;
    }
    free(p); *got = n; return rc;
}
static void vtx_push(VcolText *v, uint64_t at, uint64_t ends) {
    if (v->nm == v->cm) { v->cm = v->cm ? 2 * v->cm : 64; v->m = (VtxMark *)edit_xrealloc(v->m, (size_t)v->cm * sizeof *v->m); }
    const VtxMark x = {at, ends}; v->m[v->nm++] = x;
}
/* counts on until this byte and so many ends are reached, at most `most` bytes */
static int vtx_reach(VcolText *v, uint64_t byte, uint64_t ends, uint64_t most, char *err, size_t errlen) {
    for (;;) {
        const VtxMark l = v->m[v->nm - 1]; uint64_t n = VTX_STEP - l.at % VTX_STEP, got = 0;
        if (l.at >= v->b->size || !most || (l.at >= byte && l.ends >= ends)) return VU_OK;
        n -= n % v->unit; if (!n) n = v->unit;
        if (n > v->b->size - l.at) n = v->b->size - l.at;
        const int rc = vtx_count(v, l.at, l.at + n, 0, NULL, &got, err, errlen);
        if (rc) return rc;
        vtx_push(v, l.at + n, l.ends + got); most -= most < n ? most : n;
    }
}
static int vtx_line_at(VcolText *v, uint64_t line, uint64_t *at, char *err, size_t errlen) {      /* where it begins */
    const uint64_t want = line - 1; uint64_t got = 0, where = 0; int rc;
    *at = v->mark;
    if (!want) return VU_OK;
    if ((rc = vtx_reach(v, 0, want, UINT64_MAX, err, errlen))) return rc;
    if (v->m[v->nm - 1].ends < want) return vu_fail(err, errlen, VU_E_NOTFOUND, "the text has %llu lines, no line %llu", VU_U(v->m[v->nm - 1].ends + 1), VU_U(line));
    uint32_t a = 0, z = v->nm;                                        /* the last one with fewer ends */
    while (z - a > 1) { const uint32_t h = a + (z - a) / 2; if (v->m[h].ends < want) a = h; else z = h; }
    if ((rc = vtx_count(v, v->m[a].at, v->b->size, want - v->m[a].ends, &where, &got, err, errlen))) return rc;
    *at = where; return VU_OK;
}
static int vtx_line_of(VcolText *v, uint64_t at, uint64_t *line, char *err, size_t errlen) {
    uint64_t got = 0; int rc = vtx_reach(v, at, 0, UINT64_MAX, err, errlen);
    if (rc) return rc;
    uint32_t a = 0, z = v->nm;
    while (z - a > 1) { const uint32_t h = a + (z - a) / 2; if (v->m[h].at <= at) a = h; else z = h; }
    rc = vtx_count(v, v->m[a].at, at, 0, NULL, &got, err, errlen); *line = v->m[a].ends + got + 1; return rc;
}
/* the hex editor calls it before and after bytes are changed */
static void vtx_moved(void *who, int after, uint64_t at, uint64_t out, uint64_t in) {
    VcolText *v = (VcolText *)who; char no[8]; const uint64_t from = at >= (uint64_t)v->mark + v->unit ? at - v->unit : at; uint64_t now = 0; uint32_t k, j;      /* the unit before it as well: a \r there may get or lose its \n */
    if (!after) {
        v->trusted = at + out <= v->m[v->nm - 1].at && out <= VTX_FAR && in <= VTX_FAR && !vtx_count(v, from, at + out, 0, NULL, &v->was, no, sizeof no);
        if (at < v->last.at || !v->last.col) v->last.line = 0;
        return;
    }
    if (v->trusted && vtx_count(v, from, at + in, 0, NULL, &now, no, sizeof no)) v->trusted = 0;
    for (k = j = 1; k < v->nm; k++) {
        VtxMark x = v->m[k];
        if (x.at > from) { if (!v->trusted) break; if (x.at < at + out) continue; x.at = x.at - out + in; x.ends = x.ends - v->was + now; }
        v->m[j++] = x;
    }
    v->nm = j;
}

/* ================================================================ columns */

static uint32_t vtx_units(const HxChar *c) { return (c->cp > 0xFFFF ? 2u : 1u) + (c->cp2 ? 1u : 0u); }
/* from p on, within its line, until column or byte is reached. o: the characters as UTF-8, or NULL. *wrong: bytes that are none. -> where it stopped is in p; *over 1: the line ends there */
static int vtx_walk(VcolText *v, VtxPos *p, uint64_t col, uint64_t byte, WJBuf *o, uint32_t *wrong, int *over, char *err, size_t errlen) {
    uint8_t *b = (uint8_t *)edit_xmalloc(VTX_BLOCK + 8); int rc = VU_OK; uint64_t size = p->col ? VTX_BLOCK : 1024;      /* most lines are short */
    *over = 0;
    while (!*over && p->col < col && p->at < byte) {
        const uint64_t rest = v->b->size - p->at, l = rest < size ? rest : size, all = l + (rest - l < 8 ? rest - l : 8);
        if (!rest) { *over = 1; break; }
        if ((rc = hxe_read(v->b, p->at, b, all, err, errlen))) break;
        uint64_t k = 0;
        while (k < l && p->col < col && p->at + k < byte) {
            if (vtx_end_at(v, b + k, all - k) || (all - k >= v->unit && !memcmp(b + k, v->cr, v->unit))) { *over = 1; break; }      /* also the \r of a \r\n */
            const HxChar c = hx_next(v->e, b + k, all - k);
            if (o) { mdv_put(o, c.cp); if (c.cp2) mdv_put(o, c.cp2); }
            if (wrong) *wrong += c.why != NULL;
            p->col += vtx_units(&c); k += c.n;
        }
        p->at += k; size = VTX_BLOCK;
    }
    if (!rc && p->at >= v->b->size) *over = 1;
    free(b); return rc;
}
static int vtx_place(VcolText *v, uint64_t line, uint64_t col, uint64_t *at, char *err, size_t errlen) {
    VtxPos p = v->last; int rc, over;
    if (p.line != line || p.col > col) { p.line = line; p.col = 0; if ((rc = vtx_line_at(v, line, &p.at, err, errlen))) return rc; }
    if ((rc = vtx_walk(v, &p, col, UINT64_MAX, NULL, NULL, &over, err, errlen))) return rc;
    if (p.col != col) return vu_fail(err, errlen, VU_E_ARG, "line %llu has no column %llu", VU_U(line), VU_U(col));
    v->last = p; *at = p.at; return VU_OK;
}
static int vtx_where(VcolText *v, uint64_t at, VtxPos *o, char *err, size_t errlen) {      /* at: the beginning of a character */
    VtxPos p = {0, 0, 0}; int rc = vtx_line_of(v, at, &p.line, err, errlen), over;
    if (rc) return rc;
    if (v->last.line == p.line && v->last.at <= at) p = v->last; else if ((rc = vtx_line_at(v, p.line, &p.at, err, errlen))) return rc;
    if ((rc = vtx_walk(v, &p, UINT64_MAX, at, NULL, NULL, &over, err, errlen))) return rc;
    v->last = *o = p; return VU_OK;
}
/* the beginning of the line in which `at` lies, or of a character not far before it when the line is a long one */
static int vtx_back(VcolText *v, uint64_t at, uint64_t *start, char *err, size_t errlen) {
    uint8_t *p; const uint64_t l = at - v->mark < VTX_BLOCK ? at - v->mark : VTX_BLOCK, lo = at - l, rest = v->b->size - at, all = l + (rest < 8 ? rest : 8); uint64_t k = l; int rc;
    *start = v->mark; if (!l) return VU_OK;
    p = (uint8_t *)edit_xmalloc((size_t)all + 8);
    if (!(rc = hxe_read(v->b, lo, p, all, err, errlen))) {
        while (k >= v->unit && !vtx_end_at(v, p + k - v->unit, all - k + v->unit)) k -= v->unit;
        if (k >= v->unit) *start = lo + k;
        else if (lo > v->mark) {
            k = 0;
            if (v->e->back == 'u') while (k < l && k < 8 && (p[k] & 0xC0) == 0x80) k++;
            else if (v->e->back == 'w') { const HxChar c = hx_next(v->e, p, all); if (c.why && l >= 2) k = 2; }
            else if (v->e->back == 'd') { while (k < l && p[k] >= 0x30) k++; k = k < l ? k + 1 : 0; }
            *start = lo + k;
        }
    }
    free(p); return rc;
}
