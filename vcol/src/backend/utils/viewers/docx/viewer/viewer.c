/* viewer.c: how paragraphs look, their numbers, and the whole as JSON. HTML and text for a terminal are made from that JSON, so all three always say the same. Part of vcol.c, through ../docx.c */

static const struct { const char *name; uint32_t rgb; } dxv_mark[] = {{"none", 0}, {"yellow", 0xFFFF00}, {"green", 0x00FF00}, {"cyan", 0x00FFFF}, {"magenta", 0xFF00FF}, {"blue", 0x0000FF}, {"red", 0xFF0000}, {"darkBlue", 0x000080}, {"darkCyan", 0x008080}, {"darkGreen", 0x008000}, {"darkMagenta", 0x800080}, {"darkRed", 0x800000}, {"darkYellow", 0x808000}, {"darkGray", 0x808080}, {"lightGray", 0xC0C0C0}, {"black", 0x000000}, {"white", 0xFFFFFF}};
#define DXV_MARKS (sizeof dxv_mark / sizeof *dxv_mark)
static uint32_t dxv_rgb(const DxxTree *t, uint32_t x, const char *name) {
    uint64_t n = 0; const uint8_t *p = dxx_raw(t, x, name, &n); uint32_t v = 0;
    if (!p || n != 6) return DXV_NONE;
    for (int k = 0; k < 6; k++) { const int d = hx_digit(p[k]); if (d < 0) return DXV_NONE; v = v << 4 | (uint32_t)d; }
    return v;
}
static void dxv_look(const DxxTree *t, uint32_t pr, DxLook *l) {      /* what a <w:rPr> says, on top of what holds already */
    for (uint32_t k = pr ? t->x[pr].first : 0; k; k = t->x[k].next) {
        if (dxx_is(t, k, "b")) l->b = (int8_t)dxx_on(t, k); else if (dxx_is(t, k, "i")) l->i = (int8_t)dxx_on(t, k); else if (dxx_is(t, k, "u")) l->u = (int8_t)dxx_on(t, k); else if (dxx_is(t, k, "strike") || dxx_is(t, k, "dstrike")) l->s = (int8_t)dxx_on(t, k);
        else if (dxx_is(t, k, "caps")) l->caps = (int8_t)dxx_on(t, k); else if (dxx_is(t, k, "smallCaps")) l->small = (int8_t)dxx_on(t, k); else if (dxx_is(t, k, "vanish")) l->hide = (int8_t)dxx_on(t, k);
        else if (dxx_is(t, k, "vertAlign")) l->up = dxx_says(t, k, "val", "superscript") ? 1 : dxx_says(t, k, "val", "subscript") ? -1 : 0;
        else if (dxx_is(t, k, "sz")) { const int64_t v = dxx_int(t, k, "val", 0); if (v > 0 && v < 4000) l->size = (uint32_t)v; }
        else if (dxx_is(t, k, "color")) l->colour = dxv_rgb(t, k, "val");
        else if (dxx_is(t, k, "shd")) l->fill = dxv_rgb(t, k, "fill");
        else if (dxx_is(t, k, "highlight")) { l->mark = 0; for (size_t i = 0; i < DXV_MARKS; i++) if (dxx_says(t, k, "val", dxv_mark[i].name)) l->mark = (uint8_t)i; }
        else if (dxx_is(t, k, "rFonts")) { char *f = dxx_attr(t, k, "ascii"); if (!f) f = dxx_attr(t, k, "hAnsi"); if (f) snprintf(l->font, sizeof l->font, "%s", f); free(f); }
    }
}
static int32_t dxv_len(const DxxTree *t, uint32_t x, const char *a, const char *b, int32_t was) { int64_t v = dxx_int(t, x, a, INT64_MIN); if (v == INT64_MIN && b) v = dxx_int(t, x, b, INT64_MIN); return v == INT64_MIN || v > 100000 || v < -100000 ? was : (int32_t)v; }
static void dxv_para(const DxxTree *t, uint32_t pr, DxPara *a) {      /* likewise a <w:pPr> */
    for (uint32_t k = pr ? t->x[pr].first : 0; k; k = t->x[k].next) {
        if (dxx_is(t, k, "jc")) a->align = dxx_says(t, k, "val", "center") ? 1 : dxx_says(t, k, "val", "right") || dxx_says(t, k, "val", "end") ? 2 : dxx_says(t, k, "val", "both") || dxx_says(t, k, "val", "distribute") ? 3 : 0;
        else if (dxx_is(t, k, "ind")) { a->left = dxv_len(t, k, "left", "start", a->left); a->right = dxv_len(t, k, "right", "end", a->right); a->first = dxv_len(t, k, "firstLine", NULL, a->first); const int32_t h = dxv_len(t, k, "hanging", NULL, INT32_MIN); if (h != INT32_MIN) a->first = -h; }
        else if (dxx_is(t, k, "spacing")) { a->before = dxv_len(t, k, "before", NULL, a->before); a->after = dxv_len(t, k, "after", NULL, a->after); const int32_t l = dxv_len(t, k, "line", NULL, INT32_MIN); if (l != INT32_MIN) { a->line = l; a->linekind = dxx_says(t, k, "lineRule", "exact") ? 2 : dxx_says(t, k, "lineRule", "atLeast") ? 1 : 0; } }
        else if (dxx_is(t, k, "shd")) a->fill = dxv_rgb(t, k, "fill"); else if (dxx_is(t, k, "pBdr")) a->rule = t->x[k].first != 0; else if (dxx_is(t, k, "pageBreakBefore")) a->page = (uint8_t)dxx_on(t, k);
        else if (dxx_is(t, k, "outlineLvl")) a->outline = (int)dxx_int(t, k, "val", 9);
        else if (dxx_is(t, k, "numPr")) { const uint32_t d = dxx_child(t, k, "ilvl"), n = dxx_child(t, k, "numId"); if (d) a->depth = (uint32_t)dxx_int(t, d, "val", 0); if (n) a->num = (uint32_t)dxx_int(t, n, "val", 0); if (a->depth >= DXV_LEVELS) a->depth = 0; }
    }
}
static const DxStyle *dxv_style(const VcolPaper *v, const char *id, int kind) { for (uint32_t k = 0; k < v->nstyle; k++) if (v->style[k].kind == kind && (id ? !strcmp(v->style[k].id, id) : v->style[k].first)) return &v->style[k]; return NULL; }
static void dxv_styled(const VcolPaper *v, const DxStyle *s, DxLook *l, DxPara *p, int deep) {      /* first what it is based on */
    if (!s || deep > 20) return;
    if (s->based) dxv_styled(v, dxv_style(v, s->based, s->kind), l, p, deep + 1);
    if (p) dxv_para(&v->styles, dxx_child(&v->styles, s->node, "pPr"), p);
    if (l) dxv_look(&v->styles, dxx_child(&v->styles, s->node, "rPr"), l);
}
static void dxv_styles(VcolPaper *v) {
    const DxxTree *t = &v->styles; const uint32_t root = t->n ? dxx_top(t, "styles") : 0, def = root ? dxx_child(t, root, "docDefaults") : 0; uint32_t n = 0;
    memset(&v->look0, 0, sizeof v->look0); memset(&v->para0, 0, sizeof v->para0); v->look0.colour = v->look0.fill = v->para0.fill = DXV_NONE; v->look0.size = 20; v->para0.outline = 9; v->para0.line = 240;
    for (uint32_t k = root ? t->x[root].first : 0; k; k = t->x[k].next) n += dxx_is(t, k, "style") != 0;
    v->style = (DxStyle *)edit_xcalloc(((size_t)n + 1) * sizeof *v->style);
    for (uint32_t k = root ? t->x[root].first : 0; k; k = t->x[k].next) if (dxx_is(t, k, "style")) {
        const uint32_t name = dxx_child(t, k, "name"), based = dxx_child(t, k, "basedOn"); DxStyle s = {dxx_attr(t, k, "styleId"), name ? dxx_attr(t, name, "val") : NULL, based ? dxx_attr(t, based, "val") : NULL, dxx_says(t, k, "type", "paragraph") ? 'p' : dxx_says(t, k, "type", "character") ? 'c' : 't', dxx_says(t, k, "default", "1") || dxx_says(t, k, "default", "true"), k};
        if (!s.id) { free(s.name); free(s.based); continue; }
        if (!s.name) s.name = vu_dup(s.id, strlen(s.id));
        v->style[v->nstyle++] = s;
    }
    if (def) { const uint32_t r = dxx_path(t, def, "rPrDefault", "rPr"), p = dxx_path(t, def, "pPrDefault", "pPr"); dxv_look(t, r, &v->look0); dxv_para(t, p, &v->para0); }
}

/* ================================================================ lists */

static void dxv_level(const DxxTree *t, uint32_t k, DxLevel *l) {
    static const struct { const char *name; char f; } fmt[] = {{"decimal", '1'}, {"lowerLetter", 'a'}, {"upperLetter", 'A'}, {"lowerRoman", 'i'}, {"upperRoman", 'I'}, {"bullet", '.'}, {"decimalZero", '0'}, {"none", '-'}, {"ordinal", '1'}};
    const uint32_t s = dxx_child(t, k, "start"), f = dxx_child(t, k, "numFmt"), w = dxx_child(t, k, "lvlText"), ind = dxx_path(t, k, "pPr", "ind"); char *x = w ? dxx_attr(t, w, "val") : NULL;
    l->has = 1; l->start = s ? (uint32_t)dxx_int(t, s, "val", 1) : 1; l->fmt = '1';
    for (size_t i = 0; f && i < sizeof fmt / sizeof *fmt; i++) if (dxx_says(t, f, "val", fmt[i].name)) l->fmt = fmt[i].f;
    snprintf(l->text, sizeof l->text, "%s", x ? x : ""); while (!wj_utf8((const uint8_t *)l->text, strlen(l->text))) l->text[strlen(l->text) - 1] = 0;      /* it was cut */
    if (ind) { l->left = dxv_len(t, ind, "left", "start", 0); l->first = dxv_len(t, ind, "firstLine", NULL, 0); const int32_t h = dxv_len(t, ind, "hanging", NULL, INT32_MIN); if (h != INT32_MIN) l->first = -h; }
    free(x);
}
static void dxv_lists(VcolPaper *v) {
    const DxxTree *t = &v->numbers; const uint32_t root = t->n ? dxx_top(t, "numbering") : 0; uint32_t n = 0;
    for (uint32_t k = root ? t->x[root].first : 0; k; k = t->x[k].next) n += dxx_is(t, k, "num") != 0;
    free(v->num); v->num = (DxNum *)edit_xcalloc(((size_t)n + 1) * sizeof *v->num); v->nnum = 0;
    for (uint32_t k = root ? t->x[root].first : 0; k; k = t->x[k].next) if (dxx_is(t, k, "num")) {
        DxNum *a = &v->num[v->nnum++]; const uint32_t to = dxx_child(t, k, "abstractNumId"); a->id = (uint32_t)dxx_int(t, k, "numId", 0); a->abst = to ? (uint32_t)dxx_int(t, to, "val", 0) : 0;
        for (uint32_t b = t->x[root].first; b; b = t->x[b].next) if (dxx_is(t, b, "abstractNum") && dxx_int(t, b, "abstractNumId", -1) == a->abst) for (uint32_t l = t->x[b].first; l; l = t->x[l].next) if (dxx_is(t, l, "lvl")) { const int64_t d = dxx_int(t, l, "ilvl", 0); if (d >= 0 && d < DXV_LEVELS) dxv_level(t, l, &a->level[d]); }
        for (uint32_t l = t->x[k].first; l; l = t->x[l].next) if (dxx_is(t, l, "lvlOverride")) {
            const int64_t d = dxx_int(t, l, "ilvl", 0); const uint32_t own = dxx_child(t, l, "lvl"), start = dxx_child(t, l, "startOverride");
            if (d < 0 || d >= DXV_LEVELS) continue;
            if (own) dxv_level(t, own, &a->level[d]);
            if (start) { a->level[d].start = (uint32_t)dxx_int(t, start, "val", 1); a->level[d].has = 2; }      /* it counts for itself */
        }
    }
}
static DxNum *dxv_num(const VcolPaper *v, uint32_t id) { for (uint32_t k = 0; id && k < v->nnum; k++) if (v->num[k].id == id) return &v->num[k]; return NULL; }
static void dxv_number(uint64_t n, char f, WJBuf *o) {
    if (f == 'a' || f == 'A') { if (n) for (uint64_t k = 0; k <= (n - 1) / 26 && k < 40; k++) { const char c = (char)(f + (n - 1) % 26); wjb_put(o, &c, 1); } return; }      /* z, aa, bb */
    if (f == 'i' || f == 'I') { static const struct { uint32_t v; const char *s, *l; } r[] = {{1000, "m", "M"}, {900, "cm", "CM"}, {500, "d", "D"}, {400, "cd", "CD"}, {100, "c", "C"}, {90, "xc", "XC"}, {50, "l", "L"}, {40, "xl", "XL"}, {10, "x", "X"}, {9, "ix", "IX"}, {5, "v", "V"}, {4, "iv", "IV"}, {1, "i", "I"}}; if (n < 10000) { for (int k = 0; k < 13; k++) while (n >= r[k].v) { vu_s(o, f == 'i' ? r[k].s : r[k].l); n -= r[k].v; } return; } }
    vu_f(o, f == '0' ? "%02llu" : "%llu", VU_U(n));
}
typedef struct { uint32_t node, at, n; } DxLabel;
typedef struct { DxLabel *l; uint32_t n, cap, cur; WJBuf t; } DxLabels;
static void dxv_label(VcolPaper *v, uint32_t num, uint32_t depth, WJBuf *o) {      /* the next number of this list */
    DxNum *a = dxv_num(v, num), *own = a; int apart = 0;
    if (!a) return;
    for (int d = 0; d < DXV_LEVELS; d++) apart |= a->level[d].has == 2;
    if (!apart) for (uint32_t k = 0; k < v->nnum; k++) if (v->num[k].abst == a->abst) { own = &v->num[k]; break; }      /* lists of the same kind go on counting */
    const DxLevel *l = &a->level[depth];
    for (uint32_t d = 0; d <= depth; d++) if (!(own->seen >> d & 1)) { own->count[d] = a->level[d].start; own->seen |= 1u << d; if (d == depth) own->count[d]--; }
    own->count[depth]++; own->seen &= (2u << depth) - 1;
    if (l->fmt == '-') return;
    if (l->fmt == '.') { uint32_t c = 0; const size_t n = strlen(l->text); if (n) mdv_cp((const uint8_t *)l->text, n, &c); vu_s(o, !n ? "" : c == 0xF0A7 || c == 0xA7 ? "▪" : (c >= 0xF000 && c < 0xF100) || c == 0xB7 ? "•" : c == 'o' ? "◦" : l->text); return; }      /* signs of Symbol and Wingdings mean another letter elsewhere */
    for (const char *s = l->text; *s; s++) if (*s == '%' && s[1] >= '1' && s[1] <= '9') { const int d = *++s - '1'; dxv_number(own->count[d], a->level[d].fmt == '.' ? '1' : a->level[d].fmt, o); } else wjb_put(o, s, 1);
}
static uint32_t dxv_after(const DxxTree *t, uint32_t k, uint32_t top, int in) {      /* the next node in the order of the text. in 0: not into this one */
    if (in && t->x[k].first) return t->x[k].first;
    while (k && k != top && !t->x[k].next) k = t->x[k].up;
    return !k || k == top ? 0 : t->x[k].next;
}
static void dxv_of(const VcolPaper *v, const DxxTree *t, uint32_t p, DxPara *a, DxLook *l, const DxStyle **s) {      /* a paragraph: its style, then what it says itself */
    const uint32_t pr = dxx_child(t, p, "pPr"), ps = pr ? dxx_child(t, pr, "pStyle") : 0; char *id = ps ? dxx_attr(t, ps, "val") : NULL; DxPara own;
    *a = v->para0; if (l) *l = v->look0;
    *s = dxv_style(v, id, 'p'); if (!*s) *s = dxv_style(v, NULL, 'p');
    dxv_styled(v, *s, l, a, 0); own = *a; dxv_para(t, pr, &own);
    if (own.num) { const DxNum *n = dxv_num(v, own.num); if (n && n->level[own.depth].has) { a->left = n->level[own.depth].left; a->first = n->level[own.depth].first; } a->num = own.num; a->depth = own.depth; }      /* the list stands between the two */
    dxv_para(t, pr, a); free(id);
}
static void dxv_labels(VcolPaper *v, DxLabels *o) {
    const DxxTree *t = &v->main.x; memset(o, 0, sizeof *o);
    for (uint32_t k = 0; k < v->nnum; k++) { memset(v->num[k].count, 0, sizeof v->num[k].count); v->num[k].seen = 0; }
    for (uint32_t k = t->x[0].first; k;) {
        const int skip = dxx_is(t, k, "Fallback");
        if (!skip && dxx_is(t, k, "p")) {
            DxPara a; const DxStyle *s; dxv_of(v, t, k, &a, NULL, &s);
            if (a.num) { DxLabel x = {k, (uint32_t)o->t.n, 0}; dxv_label(v, a.num, a.depth, &o->t); x.n = (uint32_t)o->t.n - x.at; if (o->n == o->cap) { o->cap = o->cap ? 2 * o->cap : 64; o->l = (DxLabel *)edit_xrealloc(o->l, (size_t)o->cap * sizeof *o->l); } o->l[o->n++] = x; }
        }
        k = dxv_after(t, k, 0, !skip);
    }
}
static const DxLabel *dxv_labelled(DxLabels *l, uint32_t node) { for (uint32_t k = 0; k < l->n; k++) { const uint32_t i = (l->cur + k) % l->n; if (l->l[i].node == node) { l->cur = i; return &l->l[i]; } } return NULL; }

/* ================================================================ JSON */

typedef struct { VcolPaper *v; const DxDoc *d; DxLabels *labels; WJBuf *o; int deep; } DxJ;
typedef struct { DxLook l; WJBuf t; char *link; int ins, del, any; } DxRun;      /* text that looks the same is one run. any: something was written already */
static void dxj_num(WJBuf *o, const char *key, double v) { vu_f(o, ",\"%s\":%.10g", key, v); }
static void dxj_rgb(WJBuf *o, const char *key, uint32_t c) { if (c != DXV_NONE) vu_f(o, ",\"%s\":\"%06X\"", key, c); }
static void dxj_flush(DxJ *j, DxRun *r) {
    WJBuf *o = j->o; const DxLook *l = &r->l;
    if (!r->t.n) return;
    vu_s(o, r->any++ ? ",{\"text\":" : "{\"text\":"); wj_quote(r->t.p, r->t.n, 0, o); r->t.n = 0;
    if (l->b) { vu_s(o, ",\"b\":true"); } if (l->i) { vu_s(o, ",\"i\":true"); } if (l->u) { vu_s(o, ",\"u\":true"); } if (l->s) { vu_s(o, ",\"s\":true"); }
    if (l->up) vu_s(o, l->up > 0 ? ",\"up\":true" : ",\"down\":true");
    if (l->caps) { vu_s(o, ",\"caps\":true"); } if (l->small) { vu_s(o, ",\"small\":true"); } if (l->hide) { vu_s(o, ",\"hidden\":true"); }
    if (*l->font) { vu_s(o, ",\"font\":"); vu_q(o, l->font); }
    dxj_num(o, "size", l->size / 2.0); dxj_rgb(o, "colour", l->colour); dxj_rgb(o, "fill", l->fill);
    if (l->mark) { vu_s(o, ",\"mark\":"); vu_q(o, dxv_mark[l->mark].name); }
    if (r->link) { vu_s(o, ",\"link\":"); vu_q(o, r->link); }
    vu_s(o, r->ins ? ",\"ins\":true" : ""); vu_s(o, r->del ? ",\"del\":true}" : "}");
}
static void dxj_blocks(DxJ *j, uint32_t up);
static void dxj_open(DxJ *j, DxRun *r) { dxj_flush(j, r); if (r->any++) vu_s(j->o, ","); }
static void dxj_text(DxJ *j, DxRun *r, const DxLook *l, const char *p, uint64_t n) { if (r->t.n && memcmp(l, &r->l, sizeof *l)) dxj_flush(j, r); r->l = *l; if (n) wjb_put(&r->t, p, n); }
static void dxj_picture(DxJ *j, DxRun *r, uint32_t k) {               /* a drawing, or the older kind */
    const DxxTree *t = &j->d->x; const uint32_t box = dxx_deep(t, k, "txbxContent"), blip = dxx_deep(t, k, "blip"), old = dxx_deep(t, k, "imagedata"), size = dxx_deep(t, k, "extent"), pr = dxx_deep(t, k, "docPr"); WJBuf *o = j->o;
    char *id = blip ? dxx_attr(t, blip, "embed") : old ? dxx_attr(t, old, "id") : NULL; const DxRel *rel = dxr_id(&j->d->rel, id);
    dxj_open(j, r);
    if (rel) {
        char *alt = pr ? dxx_attr(t, pr, "descr") : NULL;
        vu_s(o, rel->outside ? "{\"picture\":null,\"outside\":" : "{\"picture\":"); vu_q(o, rel->to);
        if (size) { dxj_num(o, "w", (double)dxx_int(t, size, "cx", 0) / 12700); dxj_num(o, "h", (double)dxx_int(t, size, "cy", 0) / 12700); }
        if (alt && *alt) { vu_s(o, ",\"alt\":"); vu_q(o, alt); }
        vu_s(o, "}"); free(alt);
    } else if (box && j->deep < 20) { vu_s(o, "{\"box\":["); j->deep++; dxj_blocks(j, box); j->deep--; vu_s(o, "]}"); }
    else vu_s(o, dxx_deep(t, k, "chart") ? "{\"other\":\"chart\"}" : dxx_deep(t, k, "relIds") ? "{\"other\":\"diagram\"}" : "{\"other\":\"drawing\"}");
    free(id);
}
static void dxj_run(DxJ *j, DxRun *r, uint32_t x, const DxLook *base) {
    const DxxTree *t = &j->d->x; const uint32_t pr = dxx_child(t, x, "rPr"), rs = pr ? dxx_child(t, pr, "rStyle") : 0; DxLook l = *base;
    if (rs) { char *id = dxx_attr(t, rs, "val"); if (id) dxv_styled(j->v, dxv_style(j->v, id, 'c'), &l, NULL, 0); free(id); }
    dxv_look(t, pr, &l);
    for (uint32_t k = t->x[x].first; k; k = t->x[k].next) {
        if (dxx_is(t, k, "t") || dxx_is(t, k, "delText")) { WJBuf w = {NULL, 0, 0}; dxx_words(t, k, &w); dxj_text(j, r, &l, (const char *)w.p, w.n); free(w.p); }
        else if (dxx_is(t, k, "tab") || dxx_is(t, k, "ptab")) dxj_text(j, r, &l, "\t", 1);
        else if (dxx_is(t, k, "br") && (dxx_says(t, k, "type", "page") || dxx_says(t, k, "type", "column"))) { dxj_open(j, r); vu_s(j->o, dxx_says(t, k, "type", "page") ? "{\"break\":\"page\"}" : "{\"break\":\"column\"}"); }
        else if (dxx_is(t, k, "br") || dxx_is(t, k, "cr")) dxj_text(j, r, &l, "\n", 1);
        else if (dxx_is(t, k, "noBreakHyphen")) dxj_text(j, r, &l, "\xE2\x80\x91", 3); else if (dxx_is(t, k, "softHyphen")) dxj_text(j, r, &l, "\xC2\xAD", 2);
        else if (dxx_is(t, k, "sym")) { uint64_t n = 0; const uint8_t *p = dxx_raw(t, k, "char", &n); uint32_t c = 0; WJBuf w = {NULL, 0, 0}; for (uint64_t i = 0; i < n && i < 6; i++) { const int d = hx_digit(p[i]); c = c << 4 | (uint32_t)(d < 0 ? 0 : d); } mdv_put(&w, c ? c : 0xFFFD); dxj_text(j, r, &l, (const char *)w.p, w.n); free(w.p); }
        else if (dxx_is(t, k, "drawing") || dxx_is(t, k, "pict") || dxx_is(t, k, "object")) dxj_picture(j, r, k);
        else if (dxx_is(t, k, "AlternateContent")) { const uint32_t c = dxx_child(t, k, "Choice"); dxj_picture(j, r, c ? c : k); }
        else if (dxx_is(t, k, "footnoteReference") || dxx_is(t, k, "endnoteReference")) { dxj_open(j, r); vu_f(j->o, "{\"note\":\"%s%lld\"}", dxx_is(t, k, "endnoteReference") ? "e" : "f", (long long)dxx_int(t, k, "id", 0)); }
        else if (dxx_is(t, k, "commentReference")) { dxj_flush(j, r); if (r->any++) vu_s(j->o, ","); vu_f(j->o, "{\"comment\":%lld}", (long long)dxx_int(t, k, "id", 0)); }
    }
}
static void dxj_inline(DxJ *j, DxRun *r, uint32_t x, const DxLook *base) {      /* what lies in a paragraph */
    const DxxTree *t = &j->d->x;
    for (uint32_t k = t->x[x].first; k; k = t->x[k].next) {
        if (dxx_is(t, k, "r")) dxj_run(j, r, k, base);
        else if (dxx_is(t, k, "hyperlink")) {
            char *id = dxx_attr(t, k, "id"), *in = dxx_attr(t, k, "anchor"), *was = r->link; const DxRel *rel = dxr_id(&j->d->rel, id);
            dxj_flush(j, r); r->link = rel ? vu_dup(rel->to, strlen(rel->to)) : in ? vu_join("#", in) : NULL; dxj_inline(j, r, k, base); dxj_flush(j, r); free(r->link); r->link = was; free(id); free(in);
        } else if (dxx_is(t, k, "ins") || dxx_is(t, k, "moveTo")) { dxj_flush(j, r); r->ins++; dxj_inline(j, r, k, base); dxj_flush(j, r); r->ins--; }
        else if (dxx_is(t, k, "del") || dxx_is(t, k, "moveFrom")) { dxj_flush(j, r); r->del++; dxj_inline(j, r, k, base); dxj_flush(j, r); r->del--; }
        else if (dxx_is(t, k, "smartTag") || dxx_is(t, k, "sdt") || dxx_is(t, k, "sdtContent") || dxx_is(t, k, "fldSimple") || dxx_is(t, k, "customXml") || dxx_is(t, k, "dir") || dxx_is(t, k, "bdo")) dxj_inline(j, r, k, base);
        else if (dxx_is(t, k, "oMath") || dxx_is(t, k, "oMathPara")) { WJBuf w = {NULL, 0, 0}; const int block = dxx_is(t, k, "oMathPara"); dxm_tex(t, k, 0, &w); dxj_open(j, r); vu_s(j->o, "{\"tex\":"); wj_quote(w.p ? w.p : (const uint8_t *)"", w.n, 0, j->o); vu_s(j->o, block ? ",\"block\":true}" : "}"); free(w.p); }
    }
}
static void dxj_para(DxJ *j, uint32_t p) {
    static const char *const align[] = {"left", "center", "right", "both"}; const DxxTree *t = &j->d->x; WJBuf *o = j->o; DxPara a; DxRun r; const DxStyle *s; DxLook l; memset(&r, 0, sizeof r); memset(&l, 0, sizeof l); dxv_of(j->v, t, p, &a, &l, &s);
    const uint32_t pr = dxx_child(t, p, "pPr"); const DxLabel *n = j->labels ? dxv_labelled(j->labels, p) : NULL;
    vu_f(o, "{\"block\":%u,\"p\":[", j->d == &j->v->main ? p : 0); dxj_inline(j, &r, p, &l); dxj_flush(j, &r); free(r.t.p); vu_s(o, "]");
    if (s) { vu_s(o, ",\"style\":"); vu_q(o, s->name); }
    if (a.outline >= 0 && a.outline < 9) vu_f(o, ",\"level\":%d", a.outline + 1);
    if (a.align) vu_f(o, ",\"align\":\"%s\"", align[a.align]);
    if (n) { vu_s(o, ",\"list\":"); wj_quote(j->labels->t.p ? j->labels->t.p + n->at : (const uint8_t *)"", n->n, 0, o); vu_f(o, ",\"depth\":%u", a.depth); }
    if (a.left) { dxj_num(o, "left", a.left / 20.0); } if (a.right) { dxj_num(o, "right", a.right / 20.0); } if (a.first) { dxj_num(o, "first", a.first / 20.0); }
    if (a.before) { dxj_num(o, "before", a.before / 20.0); } if (a.after) { dxj_num(o, "after", a.after / 20.0); }
    if (a.linekind) { dxj_num(o, "lineheight", a.line / 20.0); } else if (a.line != 240) dxj_num(o, "line", a.line / 240.0);
    dxj_rgb(o, "fill", a.fill); if (a.rule) { vu_s(o, ",\"rule\":true"); } if (a.page) { vu_s(o, ",\"break\":true"); }
    vu_s(o, pr && dxx_child(t, pr, "sectPr") ? ",\"section\":true}" : "}");
}
static uint32_t dxv_span(const DxxTree *t, uint32_t cell) { const uint32_t s = dxx_path(t, cell, "tcPr", "gridSpan"); const int64_t v = s ? dxx_int(t, s, "val", 1) : 1; return v < 1 || v > 1000 ? 1 : (uint32_t)v; }
static uint32_t dxv_cell_at(const DxxTree *t, uint32_t row, uint32_t col) { uint32_t c = 0; const uint32_t g = dxx_path(t, row, "trPr", "gridBefore"); if (g) c = (uint32_t)dxx_int(t, g, "val", 0); for (uint32_t k = t->x[row].first; k; k = t->x[k].next) if (dxx_is(t, k, "tc")) { if (c == col) return k; c += dxv_span(t, k); } return 0; }
static int dxv_goes_on(const DxxTree *t, uint32_t cell) { const uint32_t m = cell ? dxx_path(t, cell, "tcPr", "vMerge") : 0; return m && !dxx_says(t, m, "val", "restart"); }      /* it belongs to the one above */
static void dxj_table(DxJ *j, uint32_t x) {
    const DxxTree *t = &j->d->x; WJBuf *o = j->o; const uint32_t grid = dxx_child(t, x, "tblGrid"), pr = dxx_child(t, x, "tblPr"), st = pr ? dxx_child(t, pr, "tblStyle") : 0; int any = 0;
    vu_f(o, "{\"block\":%u,\"table\":[", j->d == &j->v->main ? x : 0);
    for (uint32_t r = t->x[x].first; r; r = t->x[r].next) if (dxx_is(t, r, "tr")) {
        const uint32_t g = dxx_path(t, r, "trPr", "gridBefore"); uint32_t col = g ? (uint32_t)dxx_int(t, g, "val", 0) : 0; int cells = 0;
        vu_s(o, any++ ? ",{\"cells\":[" : "{\"cells\":[");
        for (uint32_t c = t->x[r].first; c; c = t->x[c].next) if (dxx_is(t, c, "tc")) {
            const uint32_t span = dxv_span(t, c), at = col, fill = dxx_path(t, c, "tcPr", "shd"); col += span; uint32_t down = 1;
            if (dxv_goes_on(t, c)) continue;
            if (dxx_path(t, c, "tcPr", "vMerge")) for (uint32_t b = t->x[r].next; b; b = t->x[b].next) if (dxx_is(t, b, "tr")) { if (!dxv_goes_on(t, dxv_cell_at(t, b, at))) break; down++; }
            vu_f(o, cells++ ? ",{\"span\":%u,\"down\":%u" : "{\"span\":%u,\"down\":%u", span, down); if (fill) dxj_rgb(o, "fill", dxv_rgb(t, fill, "fill"));
            vu_s(o, ",\"blocks\":["); if (j->deep < 40) { j->deep++; dxj_blocks(j, c); j->deep--; } vu_s(o, "]}");
        }
        vu_s(o, "]}");
    }
    vu_s(o, "],\"grid\":["); any = 0; for (uint32_t k = grid ? t->x[grid].first : 0; k; k = t->x[k].next) if (dxx_is(t, k, "gridCol")) vu_f(o, any++ ? ",%.10g" : "%.10g", (double)dxx_int(t, k, "w", 0) / 20);
    vu_s(o, (pr && dxx_child(t, pr, "tblBorders")) || (st && !dxx_says(t, st, "val", "TableNormal")) ? "],\"rule\":true}" : "]}");
}
static void dxj_blocks(DxJ *j, uint32_t up) {                         /* a comma stands before each one but the first in its list */
    const DxxTree *t = &j->d->x;
    for (uint32_t k = t->x[up].first; k; k = t->x[k].next) {
        const int p = dxx_is(t, k, "p"), table = dxx_is(t, k, "tbl");
        if (p || table) { if (j->o->n && j->o->p[j->o->n - 1] != '[') vu_s(j->o, ","); if (p) dxj_para(j, k); else dxj_table(j, k); }
        else if (dxx_is(t, k, "sdt") || dxx_is(t, k, "sdtContent") || dxx_is(t, k, "customXml") || dxx_is(t, k, "ins") || dxx_is(t, k, "moveTo")) dxj_blocks(j, k);
        else if (dxx_is(t, k, "AlternateContent")) { const uint32_t c = dxx_child(t, k, "Choice"); if (c) dxj_blocks(j, c); }
    }
}
static uint32_t dxv_body(const DxxTree *t) { return t->n ? dxx_child(t, dxx_top(t, "document"), "body") : 0; }
static void dxj_page(const VcolPaper *v, WJBuf *o) {
    const DxxTree *t = &v->main.x; const uint32_t body = dxv_body(t), s = body ? dxx_child(t, body, "sectPr") : 0, z = s ? dxx_child(t, s, "pgSz") : 0, m = s ? dxx_child(t, s, "pgMar") : 0;
    vu_f(o, "{\"w\":%.10g,\"h\":%.10g,\"top\":%.10g,\"right\":%.10g,\"bottom\":%.10g,\"left\":%.10g}", (double)dxx_int(t, z, "w", 11906) / 20, (double)dxx_int(t, z, "h", 16838) / 20, (double)dxx_int(t, m, "top", 1440) / 20, (double)dxx_int(t, m, "right", 1440) / 20, (double)dxx_int(t, m, "bottom", 1440) / 20, (double)dxx_int(t, m, "left", 1440) / 20);
}
static void dxj_notes(DxJ *j, const DxDoc *d, const char *root, const char *item, const char *lead, WJBuf *o, int *any) {
    const uint32_t r = d->x.n ? dxx_child(&d->x, 0, root) : 0; j->d = d;
    for (uint32_t k = r ? d->x.x[r].first : 0; k; k = d->x.x[k].next) if (dxx_is(&d->x, k, item) && !dxx_raw(&d->x, k, "type", &(uint64_t){0})) {      /* with a type: the line above the notes */
        char *who = dxx_attr(&d->x, k, "author"), *when = dxx_attr(&d->x, k, "date");
        vu_f(o, (*any)++ ? ",{\"id\":\"%s%lld\"" : "{\"id\":\"%s%lld\"", lead, (long long)dxx_int(&d->x, k, "id", 0)); if (who) { vu_s(o, ",\"author\":"); vu_q(o, who); } if (when) { vu_s(o, ",\"date\":"); vu_q(o, when); }
        vu_s(o, ",\"blocks\":["); dxj_blocks(j, k); vu_s(o, "]}"); free(who); free(when);
    }
}
static void dxj_tree(VcolPaper *v, WJBuf *o) {
    DxLabels l; dxv_labels(v, &l); DxJ j = {v, &v->main, &l, o, 0}; const uint32_t body = dxv_body(&v->main.x); int any = 0;
    vu_s(o, "{\"page\":"); dxj_page(v, o); vu_s(o, ",\"blocks\":["); if (body) dxj_blocks(&j, body); j.labels = NULL;
    vu_s(o, "],\"heads\":["); for (uint32_t k = 0; k < v->nhead; k++) { vu_s(o, k ? ",[" : "["); j.d = &v->head[k]; if (j.d->x.n && j.d->x.x[0].last) dxj_blocks(&j, dxx_top(&j.d->x, "hdr")); vu_s(o, "]"); }
    vu_s(o, "],\"feet\":["); for (uint32_t k = 0; k < v->nfoot; k++) { vu_s(o, k ? ",[" : "["); j.d = &v->foot[k]; if (j.d->x.n && j.d->x.x[0].last) dxj_blocks(&j, dxx_top(&j.d->x, "ftr")); vu_s(o, "]"); }
    vu_s(o, "],\"notes\":["); dxj_notes(&j, &v->notes, "footnotes", "footnote", "f", o, &any); dxj_notes(&j, &v->ends, "endnotes", "endnote", "e", o, &any); any = 0;
    vu_s(o, "],\"comments\":["); dxj_notes(&j, &v->comments, "comments", "comment", "", o, &any); vu_s(o, "]}"); free(l.l); free(l.t.p);
}

/* ================================================================ from that JSON: a page, or text */

static const char *dxh_type(const uint8_t *p, uint64_t n) {           /* what a browser can show, by its first bytes */
    return n > 8 && !memcmp(p, "\x89PNG", 4) ? "image/png" : n > 3 && !memcmp(p, "\xFF\xD8\xFF", 3) ? "image/jpeg" : n > 6 && !memcmp(p, "GIF8", 4) ? "image/gif" : n > 12 && !memcmp(p, "RIFF", 4) && !memcmp(p + 8, "WEBP", 4) ? "image/webp" : n > 2 && !memcmp(p, "BM", 2) ? "image/bmp" : NULL;
}
typedef struct { VcolPaper *v; WJDoc d; WJBuf *o; int html, colour; uint32_t wide; } DxH;
static int64_t dxh_get(const DxH *h, int64_t x, const char *key) { return ov_get(&h->d, x, key); }
static int dxh_on(const DxH *h, int64_t x, const char *key) { const int64_t k = dxh_get(h, x, key); return k >= 0 && h->d.node[k].t == WJ_TRUE; }
static double dxh_num(const DxH *h, int64_t x, const char *key, double none) { const int64_t k = dxh_get(h, x, key); return k < 0 ? none : h->d.node[k].t == WJ_INT ? (double)h->d.node[k].v.i : h->d.node[k].t == WJ_FLOAT ? h->d.node[k].v.f : none; }
static const uint8_t *dxh_str(const DxH *h, int64_t x, const char *key, uint64_t *n) { const int64_t k = dxh_get(h, x, key); *n = 0; if (k < 0 || h->d.node[k].t != WJ_STR) return NULL; *n = h->d.node[k].v.s.b; return h->d.text + h->d.node[k].v.s.a; }
static void dxh_style(DxH *h, int64_t x, const char *key, const char *css) { uint64_t n; const uint8_t *p = dxh_str(h, x, key, &n); if (p) { vu_s(h->o, css); mdv_html(h->o, p, n); vu_s(h->o, ";"); } }
static void dxh_len(DxH *h, int64_t x, const char *key, const char *css) { const double v = dxh_num(h, x, key, 0); if (v != 0) vu_f(h->o, "%s%.10gpt;", css, v); }
static void dxh_blocks(DxH *h, int64_t list);
static void dxh_math(DxH *h, const uint8_t *s, uint64_t n, int block) {
    MdmTree m; MdmMacros own; memset(&own, 0, sizeof own); mdm_macros_add(&own, s, n); mdm_macros_done(&own); mdm_read(s, n, &own, &m); if (h->html) mdm_mathml(&m, block, 0, h->o); else mdm_flat(&m, m.root, h->o); mdm_free(&m); mdm_macros_free(&own);
}
static void dxh_runs(DxH *h, int64_t list) {
    uint64_t k = (uint64_t)list + 1; WJBuf *o = h->o;
    for (uint32_t i = 0; i < h->d.node[list].n; i++, k = wj_next(&h->d, k)) {
        const int64_t x = (int64_t)k; uint64_t n = 0, l = 0; const uint8_t *p = dxh_str(h, x, "text", &n), *u;
        if (p) {
            if (dxh_on(h, x, "hidden") || (dxh_on(h, x, "del") && !h->html)) continue;
            if (!h->html) { const int b = h->colour && dxh_on(h, x, "b"), it = h->colour && dxh_on(h, x, "i"), un = h->colour && dxh_on(h, x, "u"); if (b) { vu_s(o, "\x1b[1m"); } if (it) { vu_s(o, "\x1b[3m"); } if (un) { vu_s(o, "\x1b[4m"); } for (uint64_t c = 0; c < n; c++) if (p[c] >= 32 || p[c] == '\n' || p[c] == '\t') wjb_put(o, p + c, 1); if (b || it || un) vu_s(o, "\x1b[0m"); continue; }
            u = dxh_str(h, x, "link", &l); const char kind = u ? mdv_kind_of(u, l) : 0; const int link = u && (kind == 'w' || kind == 'm');      /* no files, no scripts */
            if (link) { vu_s(o, "<a rel=\"noopener noreferrer\" href=\""); mdv_html(o, u, l); vu_s(o, "\">"); }
            vu_s(o, "<span style=\""); if (dxh_on(h, x, "b")) { vu_s(o, "font-weight:bold;"); } if (dxh_on(h, x, "i")) { vu_s(o, "font-style:italic;"); }
            const int un = dxh_on(h, x, "u") || dxh_on(h, x, "ins"), st = dxh_on(h, x, "s") || dxh_on(h, x, "del"); if (un || st) vu_f(o, "text-decoration:%s%s;", un ? "underline " : "", st ? "line-through" : "");
            if (dxh_on(h, x, "up")) { vu_s(o, "vertical-align:super;font-size:smaller;"); } else if (dxh_on(h, x, "down")) vu_s(o, "vertical-align:sub;font-size:smaller;"); else dxh_len(h, x, "size", "font-size:");
            if (dxh_on(h, x, "caps")) { vu_s(o, "text-transform:uppercase;"); } if (dxh_on(h, x, "small")) { vu_s(o, "font-variant:small-caps;"); }
            uint64_t fn; const uint8_t *f = dxh_str(h, x, "font", &fn); if (f && !memchr(f, '\'', (size_t)fn) && !memchr(f, '\\', (size_t)fn)) { vu_s(o, "font-family:'"); mdv_html(o, f, fn); vu_s(o, "';"); }
            dxh_style(h, x, "colour", "color:#"); dxh_style(h, x, "fill", "background:#"); uint64_t mn; const uint8_t *m = dxh_str(h, x, "mark", &mn); for (size_t c = 1; m && c < DXV_MARKS; c++) if (strlen(dxv_mark[c].name) == mn && !memcmp(dxv_mark[c].name, m, (size_t)mn)) vu_f(o, "background:#%06X;", dxv_mark[c].rgb);
            vu_s(o, "\">"); mdv_html(o, p, n); vu_s(o, link ? "</span></a>" : "</span>"); continue;
        }
        if ((p = dxh_str(h, x, "tex", &n)) != NULL) { dxh_math(h, p, n, dxh_on(h, x, "block")); continue; }
        if ((p = dxh_str(h, x, "note", &n)) != NULL) { vu_s(o, h->html ? "<sup>" : "["); mdv_html(o, p + 1, n - 1); vu_s(o, h->html ? "</sup>" : "]"); continue; }
        if (dxh_get(h, x, "break") >= 0) { vu_s(o, h->html ? "<br style=\"break-after:page\">" : "\n"); continue; }
        const int64_t box = dxh_get(h, x, "box"); if (box >= 0) { if (h->html) vu_s(o, "<span style=\"display:inline-block;border:1px solid #999;padding:4pt\">"); dxh_blocks(h, box); if (h->html) vu_s(o, "</span>"); continue; }
        if (dxh_get(h, x, "picture") >= 0) {
            char *part = (p = dxh_str(h, x, "picture", &n)) != NULL ? vu_dup(p, (size_t)n) : NULL; DxzPart *a = part ? dxz_find(&h->v->z, part) : NULL; char no[200]; const uint8_t *alt = dxh_str(h, x, "alt", &l);
            const char *type = h->html && a && !dxz_read(&h->v->z, a, no, sizeof no) ? dxh_type(a->own.p, a->own.n) : NULL;
            if (type) { vu_f(o, "<img style=\"width:%.10gpt;max-width:100%%\" alt=\"", dxh_num(h, x, "w", 200)); if (alt) mdv_html(o, alt, l); vu_f(o, "\" src=\"data:%s;base64,", type); cl_b64(a->own.p, a->own.n, o); vu_s(o, "\">"); }
            else { vu_s(o, "[picture"); if (alt) { vu_s(o, ": "); mdv_html(o, alt, l); } vu_s(o, "]"); }
            free(part); continue;
        }
        if ((p = dxh_str(h, x, "other", &n)) != NULL) { vu_s(o, "["); mdv_html(o, p, n); vu_s(o, "]"); }
    }
}
static void dxh_wrap(DxH *h, const WJBuf *t, uint32_t in, WJBuf *o) {      /* lines of a terminal; escapes take no place */
    uint64_t k = 0, col = in, word = 0, w = 0; int esc = 0;
#define DXH_WORD do { if (k > word) { if (col > in && col + w > h->wide) { vu_s(o, "\n"); for (uint32_t z = 0; z < in; z++) vu_s(o, " "); col = in; } wjb_put(o, t->p + word, k - word); col += w; } w = 0; } while (0)
    while (k < t->n) {
        uint32_t c = 0; const uint64_t l = mdv_cp(t->p + k, t->n - k, &c);
        if (esc) { if (c == 'm') esc = 0; k += l; continue; }
        if (c == 27) { esc = 1; k += l; continue; }
        if (c == ' ' || c == '\t' || c == '\n') { DXH_WORD; if (c == '\n') { vu_s(o, "\n"); for (uint32_t z = 0; z < in; z++) vu_s(o, " "); col = in; } else if (col < h->wide) { vu_s(o, c == '\t' ? "    " : " "); col += c == '\t' ? 4 : 1; } k += l; word = k; continue; }
        w += (uint64_t)mdv_cols(c); k += l;
    }
    DXH_WORD;
}
static void dxh_block(DxH *h, int64_t x) {
    WJBuf *o = h->o; const int64_t p = dxh_get(h, x, "p"), rows = dxh_get(h, x, "table"); const int rule = dxh_on(h, x, "rule"); uint64_t n = 0;
    if (p >= 0) {
        const int level = (int)dxh_num(h, x, "level", 0); const uint8_t *list = dxh_str(h, x, "list", &n);
        if (!h->html) {
            WJBuf t = {NULL, 0, 0}; const uint32_t in = list ? 2 + 2 * (uint32_t)dxh_num(h, x, "depth", 0) : 0; h->o = &t; dxh_runs(h, p); h->o = o;
            for (uint32_t z = 0; z < in; z++) vu_s(o, " ");
            if (level && h->colour) vu_s(o, "\x1b[1;36m");
            if (list && n) { wjb_put(o, list, n); vu_s(o, " "); }
            dxh_wrap(h, &t, in + (uint32_t)(n ? mdv_wide(list, n) + 1 : 0), o); vu_s(o, level && h->colour ? "\x1b[0m\n" : "\n"); free(t.p); return;
        }
        if (level) vu_f(o, "<h%d style=\"", level > 6 ? 6 : level); else vu_s(o, "<p style=\"");
        dxh_style(h, x, "align", "text-align:"); dxh_len(h, x, "left", "margin-left:"); dxh_len(h, x, "right", "margin-right:"); dxh_len(h, x, "first", "text-indent:"); dxh_len(h, x, "before", "margin-top:"); dxh_len(h, x, "after", "margin-bottom:"); dxh_len(h, x, "lineheight", "line-height:");
        if (dxh_num(h, x, "line", 0) > 0) { vu_f(o, "line-height:%.10g;", 1.2 * dxh_num(h, x, "line", 1)); } dxh_style(h, x, "fill", "background:#"); if (rule) { vu_s(o, "border:1px solid;"); } if (dxh_on(h, x, "break")) { vu_s(o, "break-before:page;"); }
        vu_s(o, "\">"); if (list) { mdv_html(o, list, n); vu_s(o, "\xE2\x80\x82"); } dxh_runs(h, p); if (!h->d.node[p].n) vu_s(o, "<br>");
        if (level) vu_f(o, "</h%d>\n", level > 6 ? 6 : level); else vu_s(o, "</p>\n");
        return;
    }
    if (rows < 0) return;
    if (h->html) vu_s(o, rule ? "<table class=\"rule\">" : "<table>");
    uint64_t r = (uint64_t)rows + 1;
    for (uint32_t i = 0; i < h->d.node[rows].n; i++, r = wj_next(&h->d, r)) {
        const int64_t cells = dxh_get(h, (int64_t)r, "cells"); uint64_t c = (uint64_t)cells + 1;
        if (h->html) vu_s(o, "<tr>");
        for (uint32_t k = 0; k < h->d.node[cells].n; k++, c = wj_next(&h->d, c)) {
            const int64_t in = dxh_get(h, (int64_t)c, "blocks");
            if (h->html) { vu_f(o, "<td colspan=\"%d\" rowspan=\"%d\" style=\"", (int)dxh_num(h, (int64_t)c, "span", 1), (int)dxh_num(h, (int64_t)c, "down", 1)); dxh_style(h, (int64_t)c, "fill", "background:#"); vu_s(o, "\">"); dxh_blocks(h, in); vu_s(o, "</td>"); continue; }
            WJBuf t = {NULL, 0, 0}; const uint32_t wide = h->wide; h->o = &t; h->wide = UINT32_MAX; dxh_blocks(h, in); h->wide = wide; h->o = o; vu_s(o, k ? " | " : "| ");      /* a cell in one line */
            while (t.n && t.p[t.n - 1] == '\n') t.n--;
            for (uint64_t z = 0; z < t.n; z++) wjb_put(o, t.p[z] == '\n' ? " " : (const char *)t.p + z, 1);
            free(t.p);
        }
        vu_s(o, h->html ? "</tr>\n" : " |\n");
    }
    if (h->html) vu_s(o, "</table>\n");
}
static void dxh_blocks(DxH *h, int64_t list) { uint64_t k = (uint64_t)list + 1; for (uint32_t i = 0; i < h->d.node[list].n; i++, k = wj_next(&h->d, k)) dxh_block(h, (int64_t)k); }
/* html 1: a page. 0: for a terminal, or with wide UINT32_MAX only the words */
static int dxh_make(VcolPaper *v, int html, const char *title, uint32_t wide, int colour, WJBuf *o, char *err, size_t errlen) {
    WJBuf t = {NULL, 0, 0}; DxH h; int rc = VU_OK; memset(&h, 0, sizeof h); h.v = v; h.o = o; h.html = html; h.wide = wide; h.colour = colour; dxj_tree(v, &t); wj_init(&h.d);
    const int64_t x = wj_parse(&h.d, t.p, t.n), notes = x < 0 ? -1 : dxh_get(&h, x, "notes");
    if (x < 0) rc = vu_fail(err, errlen, VU_E_DATA, "it cannot be shown: %s", h.d.err);
    else {
        if (html) {
            const int64_t p = dxh_get(&h, x, "page");
            vu_s(o, "<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\"><meta http-equiv=\"Content-Security-Policy\" content=\"default-src 'none'; img-src data:; style-src 'unsafe-inline'\"><title>"); if (title) mdv_html(o, (const uint8_t *)title, strlen(title));
            vu_s(o, "</title><style>p,h1,h2,h3,h4,h5,h6{margin:0;font-weight:normal;white-space:pre-wrap;min-height:1em}"); vu_f(o, "body{max-width:%.10gpt;margin:2em auto;padding:0 1em;overflow-wrap:break-word}", dxh_num(&h, p, "w", 595) - dxh_num(&h, p, "left", 72) - dxh_num(&h, p, "right", 72));
            vu_s(o, "table{border-collapse:collapse;margin:.5em 0}td{padding:2pt 5pt;vertical-align:top}.rule td{border:1px solid #888}</style></head><body>\n");
        }
        dxh_blocks(&h, dxh_get(&h, x, "blocks"));
        if (h.d.node[notes].n) {
            uint64_t k = (uint64_t)notes + 1; vu_s(o, html ? "<hr>\n" : "\n");
            for (uint32_t i = 0; i < h.d.node[notes].n; i++, k = wj_next(&h.d, k)) { uint64_t n; const uint8_t *id = dxh_str(&h, (int64_t)k, "id", &n); vu_s(o, html ? "<div><sup>" : "["); if (n) wjb_put(o, id + 1, n - 1); vu_s(o, html ? "</sup>" : "] "); dxh_blocks(&h, dxh_get(&h, (int64_t)k, "blocks")); vu_s(o, html ? "</div>\n" : ""); }
        }
        if (html) vu_s(o, "</body></html>\n");
    }
    wj_free(&h.d); free(t.p); return rc;
}
