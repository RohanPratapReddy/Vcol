/* editor.c: changes of a Word file. Part of vcol.c, through ../docx.c
 *
 * Every change is one step: some neighbours below one node go, others, made from new XML, come in their place. The names of tags are written with the prefix w, so a file that calls them otherwise can only be looked at. */

typedef struct { const char *name; char *xml; } DxeProp;              /* xml NULL: it goes */
typedef struct { DxeProp p[24]; uint32_t n; } DxeSet;
typedef struct {
    const DxxTree *t; WJBuf *o; uint64_t at, lo, hi, a, z; const uint8_t *in; uint64_t nin; int put;      /* at: the place now. lo..hi stays, a..z goes, `in` comes at a. put: it is there already */
    const DxeSet *set; uint64_t sa, sz; int open; uint32_t run;       /* the set holds for sa..sz. open 1: a run is open, 2: one with the set */
} DxeCut;

static const char *const dxe_rpr[] = {"rStyle", "rFonts", "b", "bCs", "i", "iCs", "caps", "smallCaps", "strike", "dstrike", "outline", "shadow", "emboss", "imprint", "noProof", "snapToGrid", "vanish", "webHidden", "color", "spacing", "w", "kern", "position", "sz", "szCs", "highlight", "u", "effect", "bdr", "shd", "fitText", "vertAlign", "rtl", "cs", "em", "lang", "eastAsianLayout", "specVanish", "oMath", "rPrChange", NULL};
static const char *const dxe_ppr[] = {"pStyle", "keepNext", "keepLines", "pageBreakBefore", "framePr", "widowControl", "numPr", "suppressLineNumbers", "pBdr", "shd", "tabs", "suppressAutoHyphens", "kinsoku", "wordWrap", "overflowPunct", "topLinePunct", "autoSpaceDE", "autoSpaceDN", "bidi", "adjustRightInd", "snapToGrid", "spacing", "ind", "contextualSpacing", "mirrorIndents", "suppressOverlap", "jc", "textDirection", "textAlignment", "textboxTightWrap", "outlineLvl", "divId", "cnfStyle", "rPr", "sectPr", "pPrChange", NULL};
static void dxe_set_free(DxeSet *s) { for (uint32_t k = 0; k < s->n; k++) free(s->p[k].xml); memset(s, 0, sizeof *s); }
static void dxe_add(DxeSet *s, const char *name, const char *xml) { for (uint32_t k = 0; k < s->n; k++) if (!strcmp(s->p[k].name, name)) { free(s->p[k].xml); s->p[k].xml = xml ? vu_dup(xml, strlen(xml)) : NULL; return; } if (s->n < sizeof s->p / sizeof *s->p) { s->p[s->n].name = name; s->p[s->n++].xml = xml ? vu_dup(xml, strlen(xml)) : NULL; } }
/* <w:rPr> or <w:pPr>: the old one with the set in it, in the order that the schema wants. Nothing when it would be empty */
static void dxe_props(const DxxTree *t, uint32_t pr, const char *tag, const char *const *order, const DxeSet *s, WJBuf *o) {
    WJBuf b = {NULL, 0, 0}; uint32_t done = 0;
#define DXE_RANK(k, test) for (k = 0; order[k] && !(test); k++) {}
    for (uint32_t c = pr ? t->x[pr].first : 0;; c = t->x[c].next) {
        size_t here = SIZE_MAX, r; int gone = 0;
        if (c && !t->x[c].nm) continue;
        if (c) DXE_RANK(here, dxx_is(t, c, order[here]));
        for (;;) {                                                    /* what has to stand before this one, the first of the order first */
            uint32_t best = UINT32_MAX; size_t rank = here;
            for (uint32_t k = 0; s && k < s->n; k++) if (!(done >> k & 1)) { DXE_RANK(r, !strcmp(s->p[k].name, order[r])); if (r < rank || (!c && best == UINT32_MAX)) { rank = r; best = k; } }
            if (best == UINT32_MAX) break;
            done |= 1u << best; if (s->p[best].xml) vu_s(&b, s->p[best].xml);
        }
        if (!c) break;
        for (uint32_t k = 0; s && k < s->n; k++) gone |= dxx_is(t, c, s->p[k].name);
        if (!gone) dxx_put(t, c, &b);
    }
    if (b.n) { vu_f(o, "<w:%s>", tag); wjb_put(o, b.p, b.n); vu_f(o, "</w:%s>", tag); }
    free(b.p);
}
static int dxe_holds(const DxxTree *t, uint32_t k) { static const char *const w[] = {"hyperlink", "ins", "moveTo", "smartTag", "sdt", "sdtContent", "fldSimple", "customXml", "dir", "bdo"}; for (size_t i = 0; i < sizeof w / sizeof *w; i++) if (dxx_is(t, k, w[i])) return 1; return 0; }
/* how a child of a run counts: 2 text, 1 one place, 0 none */
static int dxe_kind(const DxxTree *t, uint32_t k) {
    static const char *const one[] = {"tab", "ptab", "br", "cr", "noBreakHyphen", "softHyphen", "sym", "drawing", "pict", "object", "AlternateContent", "footnoteReference", "endnoteReference"};
    if (dxx_is(t, k, "t")) return 2;
    for (size_t i = 0; i < sizeof one / sizeof *one; i++) if (dxx_is(t, k, one[i])) return 1;
    return 0;
}
static void dxe_flat(const DxxTree *t, uint32_t x, WJBuf *o) {        /* the words, everything else as U+FFFC: places count in this */
    for (uint32_t k = t->x[x].first; k; k = t->x[k].next) {
        if (dxx_is(t, k, "r")) {
            for (uint32_t c = t->x[k].first; c; c = t->x[c].next) { const int kind = dxe_kind(t, c); if (kind == 2) dxx_words(t, c, o); else if (kind) vu_s(o, dxx_is(t, c, "tab") || dxx_is(t, c, "ptab") ? "\t" : (dxx_is(t, c, "br") && !dxx_raw(t, c, "type", &(uint64_t){0})) || dxx_is(t, c, "cr") ? "\n" : "\xEF\xBF\xBC"); }
        } else if (dxx_is(t, k, "oMath") || dxx_is(t, k, "oMathPara")) vu_s(o, "\xEF\xBF\xBC");
        else if (dxe_holds(t, k)) dxe_flat(t, k, o);
    }
}
static uint64_t dxe_units(const uint8_t *p, uint64_t n) { uint64_t u = 0; for (uint64_t k = 0; k < n; k++) u += (p[k] & 0xC0) != 0x80 ? 1u + (p[k] >= 0xF0) : 0u; return u; }
static uint64_t dxe_len(const DxxTree *t, uint32_t x) { WJBuf w = {NULL, 0, 0}; dxe_flat(t, x, &w); const uint64_t u = dxe_units(w.p, w.n); free(w.p); return u; }

static void dxe_close(DxeCut *e) { if (e->open) vu_s(e->o, "</w:r>"); e->open = 0; }
static void dxe_open(DxeCut *e, uint32_t run, int styled) {
    if (e->open && e->run == run && e->open == 1 + styled) return;
    dxe_close(e); e->open = 1 + styled; e->run = run; vu_s(e->o, "<w:r>"); dxe_props(e->t, run ? dxx_child(e->t, run, "rPr") : 0, "rPr", dxe_rpr, styled ? e->set : NULL, e->o);
}
static void dxe_words(WJBuf *o, const uint8_t *p, uint64_t n) {       /* inside of a run; a tab and a line break are parts of their own */
    for (uint64_t k = 0; k < n;) {
        uint64_t z = k; while (z < n && p[z] != '\t' && p[z] != '\n' && p[z] != '\r') z++;
        if (z > k) { vu_s(o, "<w:t xml:space=\"preserve\">"); dxx_text(o, p + k, z - k); vu_s(o, "</w:t>"); }
        if (z < n) { vu_s(o, p[z] == '\t' ? "<w:tab/>" : "<w:br/>"); if (p[z] == '\r' && z + 1 < n && p[z + 1] == '\n') z++; z++; }
        k = z;
    }
}
static int dxe_styled(const DxeCut *e, uint64_t u) { return e->set && u >= e->sa && u < e->sz; }
static int dxe_stays(const DxeCut *e, uint64_t u) { return u >= e->lo && u < e->hi && !(u >= e->a && u < e->z); }
static void dxe_put(DxeCut *e, uint32_t run) { if (e->put) return; e->put = 1; if (e->nin) { dxe_open(e, run, 0); dxe_words(e->o, e->in, e->nin); } }
static void dxe_run(DxeCut *e, uint32_t x) {
    const DxxTree *t = e->t;
    for (uint32_t k = t->x[x].first; k; k = t->x[k].next) {
        const int kind = dxx_is(t, k, "rPr") || !t->x[k].nm ? -1 : dxe_kind(t, k);
        if (kind < 0 || dxx_is(t, k, "lastRenderedPageBreak")) continue;
        if (!kind) { if (e->at >= e->lo && e->at < e->hi) { dxe_open(e, x, dxe_styled(e, e->at)); dxx_put(t, k, e->o); } continue; }
        WJBuf w = {NULL, 0, 0}; uint64_t from = 0;
        if (kind == 2) dxx_words(t, k, &w); else vu_s(&w, " ");
        for (uint64_t i = 0; i < w.n;) {                              /* stretches that are treated alike */
            const uint64_t u0 = e->at; const int stays = dxe_stays(e, u0), styled = dxe_styled(e, u0);
            if (u0 == e->a && (e->z > e->a || !(e->a && e->open))) dxe_put(e, x);      /* what comes in the place of something looks like it, else like what stands before it */
            from = i;
            do { uint32_t c = 0; i += mdv_cp(w.p + i, w.n - i, &c); e->at += c > 0xFFFF ? 2 : 1; } while (i < w.n && dxe_stays(e, e->at) == stays && dxe_styled(e, e->at) == styled && e->at != e->a);
            if (stays) { dxe_open(e, x, styled); if (kind == 2) dxe_words(e->o, w.p + from, i - from); else dxx_put(t, k, e->o); }
            if (e->at == e->a && e->z == e->a) dxe_put(e, x);
        }
        free(w.p);
    }
    dxe_close(e);
}
static void dxe_inline(DxeCut *e, uint32_t x) {
    const DxxTree *t = e->t;
    for (uint32_t k = t->x[x].first; k; k = t->x[k].next) {
        if (dxx_is(t, k, "pPr")) continue;
        if (dxx_is(t, k, "r")) { dxe_run(e, k); continue; }
        if (dxx_is(t, k, "oMath") || dxx_is(t, k, "oMathPara")) { if (e->at == e->a && !e->put) { dxe_put(e, 0); dxe_close(e); } if (dxe_stays(e, e->at)) dxx_put(t, k, e->o); e->at++; continue; }
        const uint64_t l = dxe_holds(t, k) ? dxe_len(t, k) : 0, from = e->at; int any = 0;
        if (!l) { if (e->at >= e->lo && e->at < e->hi && !dxx_is(t, k, "proofErr")) dxx_put(t, k, e->o); continue; }
        const uint64_t a = from > e->lo ? from : e->lo, z = from + l < e->hi ? from + l : e->hi; any = a < z && !(e->a <= a && e->z >= z);
        if (!any && !(e->nin && !e->put && e->a >= from && e->a < from + l)) { e->at += l; continue; }      /* nothing of it stays */
        wjb_put(e->o, t->t.p + t->x[k].at, t->x[k].in - t->x[k].at); dxe_inline(e, k); wjb_put(e->o, t->t.p + t->x[k].back, t->x[k].z - t->x[k].back);
    }
}
/* a paragraph anew. first: with its section break, if it has one; set: for its own properties */
static void dxe_para(DxeCut *e, uint32_t p, int section, const DxeSet *set) {
    const DxxTree *t = e->t; const uint32_t pr = dxx_child(t, p, "pPr"); DxeSet own; memset(&own, 0, sizeof own);
    for (uint32_t k = 0; set && k < set->n; k++) dxe_add(&own, set->p[k].name, set->p[k].xml);
    if (!section) dxe_add(&own, "sectPr", NULL);
    vu_s(e->o, "<w:p>"); dxe_props(t, pr, "pPr", dxe_ppr, &own, e->o); dxe_inline(e, p);
    if (!e->put && e->nin) { e->put = 1; vu_s(e->o, "<w:r>"); dxe_props(t, pr ? dxx_child(t, pr, "rPr") : 0, "rPr", dxe_rpr, NULL, e->o); dxe_words(e->o, e->in, e->nin); vu_s(e->o, "</w:r>"); }
    vu_s(e->o, "</w:p>"); dxe_set_free(&own);
}
static DxeCut dxe_cut(const DxxTree *t, WJBuf *o) { DxeCut e; memset(&e, 0, sizeof e); e.t = t; e.o = o; e.hi = UINT64_MAX; e.a = e.z = UINT64_MAX; e.put = 1; return e; }

/* ================================================================ steps */

static void dxe_hang(DxxTree *t, const DxStep *s, uint32_t first, uint32_t last) {
    if (s->prev) t->x[s->prev].next = first ? first : s->next; else t->x[s->up].first = first ? first : s->next;
    if (s->next) t->x[s->next].prev = last ? last : s->prev; else t->x[s->up].last = last ? last : s->prev;
    if (!first) return;
    t->x[first].prev = s->prev; t->x[last].next = s->next; for (uint32_t k = first;; k = t->x[k].next) { t->x[k].up = s->up; if (k == last) break; }
}
/* first..last (0: none, then behind prev) below up make place for what xml says */
static int dxe_swap(VcolPaper *v, uint32_t up, uint32_t prev, uint32_t first, uint32_t last, const WJBuf *xml, char *err, size_t errlen) {
    DxxTree *t = &v->main.x; const uint64_t at = t->t.n; DxStep s; memset(&s, 0, sizeof s);
    s.up = up; s.oldfirst = first; s.oldlast = last; s.prev = first ? t->x[first].prev : prev; s.next = first ? t->x[last].next : prev ? t->x[prev].next : t->x[up].first;
    if (at + xml->n > UINT32_MAX - 1024) return vu_fail(err, errlen, VU_E_LIMIT, "too many changes: save first");
    if (xml->n) {
        const uint32_t was = t->n, hold = dxx_new(t, 0); wjb_put(&t->t, xml->p, xml->n); const char *why = dxx_read(t, at, hold);
        if (why) { t->n = was; t->t.n = at; return vu_fail(err, errlen, VU_E_OTHER, "the new part cannot be read again: %s", why); }
        s.newfirst = t->x[hold].first; s.newlast = t->x[hold].last;
    }
    if (v->saved > (int64_t)v->done) v->saved = -1;
    v->nstep = v->done;                                               /* what was taken back is gone */
    if (v->nstep == v->cstep) { v->cstep = v->cstep ? 2 * v->cstep : 64; v->step = (DxStep *)edit_xrealloc(v->step, (size_t)v->cstep * sizeof *v->step); }
    v->step[v->nstep++] = s; v->done = v->nstep; dxe_hang(t, &s, s.newfirst, s.newlast); dxx_mark(t, up); return VU_OK;
}
static uint32_t dxe_outer(const DxxTree *t, uint32_t x) { uint32_t top = 0; for (uint32_t k = x; k; k = t->x[k].up) if (dxx_is(t, k, "p") || dxx_is(t, k, "tbl")) top = k; return top; }      /* the block of the document itself in which x lies */
static int dxe_block(const DxxTree *t, uint32_t k) { return dxx_is(t, k, "p") || dxx_is(t, k, "tbl"); }
static void dxe_list_out(const DxxTree *t, uint32_t first, uint32_t last, WJBuf *o) { int any = 0; for (uint32_t k = first; k; k = t->x[k].next) { if (dxe_block(t, k)) vu_f(o, any++ ? ",%u" : "%u", k); if (k == last) break; } }
static uint32_t dxe_last(const DxxTree *t, uint32_t k) { for (; k; k = t->x[k].prev) { if (dxe_block(t, k)) return k; const uint32_t in = t->x[k].first ? dxe_last(t, t->x[k].last) : 0; if (in) return in; } return 0; }      /* the last block among k and those before it */
static uint32_t dxe_before(const DxxTree *t, uint32_t up, uint32_t prev) { uint32_t b = dxe_last(t, prev); for (uint32_t k = up; !b && k && !dxx_is(t, k, "body"); k = t->x[k].up) b = dxe_last(t, t->x[k].prev); return b; }      /* also when it lies in a frame around blocks, or outside of the one that this is in */
static void dxe_answer(VcolPaper *v, const DxStep *s, int back, WJBuf *o) {      /* what went and what came, for whoever shows it */
    const DxxTree *t = &v->main.x; const uint32_t outer = dxe_outer(t, s->up), gf = back ? s->newfirst : s->oldfirst, gl = back ? s->newlast : s->oldlast, nf = back ? s->oldfirst : s->newfirst, nl = back ? s->oldlast : s->newlast; const uint32_t before = outer ? dxe_before(t, t->x[outer].up, t->x[outer].prev) : dxe_before(t, s->up, s->prev); DxLabels l; dxv_labels(v, &l); DxJ j = {v, &v->main, &l, o, 0};
    vu_s(o, "\"gone\":["); if (outer) vu_f(o, "%u", outer); else dxe_list_out(t, gf, gl, o);
    vu_s(o, "],\"blocks\":[");
    if (outer) { if (dxx_is(t, outer, "p")) dxj_para(&j, outer); else dxj_table(&j, outer); }
    else { int any = 0; for (uint32_t k = nf; k; k = t->x[k].next) { if (dxe_block(t, k)) { if (any++) vu_s(o, ","); if (dxx_is(t, k, "p")) dxj_para(&j, k); else dxj_table(&j, k); } if (k == nl) break; } }
    vu_f(o, "],\"after\":%u,\"now\":[", before); dxe_list_out(t, nf, nl, o); vu_s(o, "],"); free(l.l); free(l.t.p);
}
static int dxe_back(VcolPaper *v, int again, WJBuf *o, char *err, size_t errlen) {
    if (again ? v->done == v->nstep : !v->done) return vu_fail(err, errlen, VU_E_NOTFOUND, again ? "nothing was taken back" : "there is nothing to take back");
    const DxStep *s = &v->step[again ? v->done : v->done - 1];
    if (again) { dxe_hang(&v->main.x, s, s->newfirst, s->newlast); v->done++; } else { dxe_hang(&v->main.x, s, s->oldfirst, s->oldlast); v->done--; }
    dxe_answer(v, s, !again, o); return VU_OK;
}

/* ================================================================ lists: their numbers are defined in a part of their own */

static int dxe_into(VcolPaper *v, const char *part, const char *end, const char *what, char *err, size_t errlen) {      /* `what` before the closing tag */
    DxzPart *a = dxz_find(&v->z, part); WJBuf o = {NULL, 0, 0}; uint64_t at = UINT64_MAX; const size_t l = strlen(end); const int rc = a ? dxz_read(&v->z, a, err, errlen) : vu_fail(err, errlen, VU_E_DATA, "%s: this part is missing", part);
    if (rc) return rc;
    for (uint64_t k = 0; k + l <= a->own.n; k++) if (!memcmp(a->own.p + k, end, l)) at = k;
    if (at == UINT64_MAX) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: it is written in a way that is not changed here", part);
    wjb_put(&o, a->own.p, at); vu_s(&o, what); wjb_put(&o, a->own.p + at, a->own.n - at); dxz_set(&v->z, part, &o); return VU_OK;
}
#define DXE_W "http://schemas.openxmlformats.org/wordprocessingml/2006/main"
#define DXE_R "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
#define DXE_CT "application/vnd.openxmlformats-officedocument.wordprocessingml."
#define DXE_XML "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
static int dxe_list(VcolPaper *v, int bullet, uint32_t *id, char *err, size_t errlen) {      /* a new list */
    uint32_t no = 0, abst = 0; WJBuf o = {NULL, 0, 0}, def = {NULL, 0, 0}; int rc;
    if (!v->numpart) {
        char *dir = dxr_path(v->mainpart, "numbering.xml"), *rels = dxr_name(v->mainpart), t[400]; uint32_t k = 1; char rid[24];
        do snprintf(rid, sizeof rid, "rIdVcol%u", k++); while (dxr_id(&v->main.rel, rid));
        snprintf(t, sizeof t, "<Override PartName=\"/%s\" ContentType=\"" DXE_CT "numbering+xml\"/>", dir); rc = dxz_find(&v->z, dir) ? vu_fail(err, errlen, VU_E_DATA, "%s: this part is there, but nothing points to it", dir) : strlen(dir) > 200 ? VU_E_LIMIT : dxe_into(v, "[Content_Types].xml", "</Types>", t, err, errlen);
        if (!rc) { snprintf(t, sizeof t, "<Relationship Id=\"%s\" Type=\"" DXE_R "/numbering\" Target=\"numbering.xml\"/>", rid); rc = dxe_into(v, rels, "</Relationships>", t, err, errlen); }
        free(rels); if (rc) { free(dir); return rc; }
        vu_s(&o, DXE_XML "<w:numbering xmlns:w=\"" DXE_W "\"></w:numbering>"); dxz_set(&v->z, dir, &o); v->numpart = dir;
        if ((rc = dxx_part(v, dir, &v->numbers, err, errlen))) return rc;
    }
    const DxxTree *t = &v->numbers; const uint32_t root = t->n ? dxx_top(t, "numbering") : 0;
    if (!root || t->x[root].nm != 11 || memcmp(t->t.p + t->x[root].name, "w:numbering", 11)) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: it is written in a way that is not changed here", v->numpart);
    for (uint32_t k = t->x[root].first; k; k = t->x[k].next) { const int64_t a = dxx_is(t, k, "num") ? dxx_int(t, k, "numId", 0) : 0, b = dxx_is(t, k, "abstractNum") ? dxx_int(t, k, "abstractNumId", 0) + 1 : 0; if (a > no) no = (uint32_t)a; if (b > abst) abst = (uint32_t)b; }
    no++; vu_f(&def, "<w:abstractNum w:abstractNumId=\"%u\"><w:multiLevelType w:val=\"hybridMultilevel\"/>", abst);
    for (int d = 0; d < DXV_LEVELS; d++) {
        static const char *const fmt[] = {"decimal", "lowerLetter", "lowerRoman"}, *const dot[] = {"•", "◦", "▪"};
        vu_f(&def, "<w:lvl w:ilvl=\"%d\"><w:start w:val=\"1\"/><w:numFmt w:val=\"%s\"/>", d, bullet ? "bullet" : fmt[d % 3]); if (bullet) vu_f(&def, "<w:lvlText w:val=\"%s\"/>", dot[d % 3]); else vu_f(&def, "<w:lvlText w:val=\"%%%d.\"/>", d + 1);
        vu_f(&def, "<w:lvlJc w:val=\"left\"/><w:pPr><w:ind w:left=\"%d\" w:hanging=\"360\"/></w:pPr></w:lvl>", 720 * (d + 1));
    }
    vu_s(&def, "</w:abstractNum>"); memset(&o, 0, sizeof o);
    /* all definitions stand before all lists that use them */
    wjb_put(&o, t->t.p, t->x[root].back == t->x[root].z ? t->x[root].in - 2 : t->x[root].in); if (t->x[root].back == t->x[root].z) vu_s(&o, ">");
    int put = 0;
    for (uint32_t k = t->x[root].first; k; k = t->x[k].next) { if (!put && (dxx_is(t, k, "num") || dxx_is(t, k, "numIdMacAtCleanup"))) { put = 1; wjb_put(&o, def.p, def.n); } if (dxx_is(t, k, "numIdMacAtCleanup")) vu_f(&o, "<w:num w:numId=\"%u\"><w:abstractNumId w:val=\"%u\"/></w:num>", no, abst), put = 2; dxx_put(t, k, &o); }
    if (!put) wjb_put(&o, def.p, def.n);
    if (put < 2) vu_f(&o, "<w:num w:numId=\"%u\"><w:abstractNumId w:val=\"%u\"/></w:num>", no, abst);
    vu_s(&o, "</w:numbering>"); free(def.p); dxz_set(&v->z, v->numpart, &o); dxx_free(&v->numbers);
    if ((rc = dxx_part(v, v->numpart, &v->numbers, err, errlen))) return rc;
    dxv_lists(v); *id = no; return VU_OK;
}

/* ================================================================ what is asked for */

static int dxe_may(const VcolPaper *v, char *err, size_t errlen) { return v->why ? vu_fail(err, errlen, VU_E_PERM, "%s: %s", v->path, v->why) : v->change ? VU_OK : vu_fail(err, errlen, VU_E_PERM, "%s: it was opened to look at only", v->path); }
static int dxe_there(const DxxTree *t, uint32_t x) { for (uint32_t k = x; k; k = t->x[k].up) { const uint32_t p = t->x[k].prev; if (p ? t->x[p].next != k : t->x[t->x[k].up].first != k) return 0; if (dxx_is(t, k, "Fallback")) return 0; } return 1; }      /* it hangs in the document, and was not replaced */
static uint32_t dxe_given(VcolPaper *v, LpOpt *q, const char *key, const char *kind) {      /* a block by its number; 0: q->rc */
    const DxxTree *t = &v->main.x; const int64_t x = lp_in(q, q->x, key, 0, 1, UINT32_MAX);
    if (q->rc) return 0;
    if (x < 1 || (uint64_t)x >= t->n || !(kind ? dxx_is(t, (uint32_t)x, kind) : dxe_block(t, (uint32_t)x)) || !dxe_there(t, (uint32_t)x)) { lp_bad(q, key, kind && !strcmp(kind, "tbl") ? "the number of a table that is there" : kind ? "the number of a paragraph that is there" : "the number of a block that is there"); return 0; }
    return (uint32_t)x;
}
static int dxe_span(const DxxTree *t, LpOpt *q, uint32_t p, uint64_t *a, uint64_t *z) {      /* at, n: whole characters of this paragraph */
    WJBuf w = {NULL, 0, 0}; uint64_t u = 0, k = 0; int hit = 0; dxe_flat(t, p, &w); const int64_t at = lp_in(q, q->x, "at", 0, 0, INT64_MAX / 2), n = lp_in(q, q->x, "n", 0, 0, INT64_MAX / 2);
    *a = (uint64_t)at; *z = (uint64_t)(at + n);
    for (;;) { if (u == *a) hit |= 1; if (u == *z) hit |= 2; if (k >= w.n) break; uint32_t c = 0; k += mdv_cp(w.p + k, w.n - k, &c); u += c > 0xFFFF ? 2 : 1; }
    free(w.p); return q->rc ? q->rc : hit != 3 ? vu_fail(q->err, q->errlen, VU_E_ARG, "at, n: the paragraph has no such place (it has %llu)", VU_U(u)) : VU_OK;
}
static const char *dxe_style(const VcolPaper *v, LpOpt *q, const char *want, int kind) { for (int by = 0; want && by < 2; by++) for (uint32_t k = 0; k < v->nstyle; k++) if (v->style[k].kind == kind && !(by ? strcasecmp(v->style[k].name, want) : strcmp(v->style[k].id, want))) return v->style[k].id; lp_bad(q, "style", "a style of this file ('styles' names them)"); return ""; }
static void dxe_val(DxeSet *s, const char *name, const char *val) { WJBuf o = {NULL, 0, 0}; vu_f(&o, "<w:%s w:val=\"", name); dxx_text(&o, (const uint8_t *)val, strlen(val)); vu_s(&o, "\"/>"); wjb_put(&o, "", 1); dxe_add(s, name, (const char *)o.p); free(o.p); }
static int dxe_looks(const VcolPaper *v, LpOpt *q, int64_t x, DxeSet *s) {      /* the set of `look` as properties of a run */
    static const struct { const char *key, *name; } flag[] = {{"b", "b"}, {"i", "i"}, {"s", "strike"}, {"caps", "caps"}, {"small", "smallCaps"}};
    if (x < 0 || q->d.node[x].t != WJ_OBJ) return lp_bad(q, "set", "an object");
    if (lp_known(q, x, " b i u s up down caps small font size colour mark style ")) return q->rc;
#define DXE_KEY(key) (ov_get(&q->d, x, key))
#define DXE_NULL(k) (q->d.node[k].t == WJ_NULL)
#define DXE_TRUE(k) (q->d.node[k].t == WJ_TRUE)
    for (size_t i = 0; i < sizeof flag / sizeof *flag; i++) { const int64_t k = DXE_KEY(flag[i].key); if (k < 0) continue; if (DXE_NULL(k)) dxe_add(s, flag[i].name, NULL); else dxe_val(s, flag[i].name, DXE_TRUE(k) ? "1" : "0"); }
    int64_t k = DXE_KEY("u"); if (k >= 0) { if (DXE_NULL(k)) dxe_add(s, "u", NULL); else dxe_val(s, "u", DXE_TRUE(k) ? "single" : "none"); }
    if ((k = DXE_KEY("up")) >= 0) { if (DXE_TRUE(k)) dxe_val(s, "vertAlign", "superscript"); else dxe_add(s, "vertAlign", NULL); }
    if ((k = DXE_KEY("down")) >= 0) { if (DXE_TRUE(k)) dxe_val(s, "vertAlign", "subscript"); else if (DXE_KEY("up") < 0) dxe_add(s, "vertAlign", NULL); }
    if ((k = DXE_KEY("size")) >= 0) {
        const WJNode *a = &q->d.node[k]; const double d = a->t == WJ_INT ? (double)a->v.i : a->t == WJ_FLOAT ? a->v.f : 0; char t[24];
        if (DXE_NULL(k)) { dxe_add(s, "sz", NULL); dxe_add(s, "szCs", NULL); } else if (!(d >= 1 && d <= 1638)) lp_bad(q, "size", "between 1 and 1638 points"); else { snprintf(t, sizeof t, "%d", (int)(2 * d + 0.5)); dxe_val(s, "sz", t); dxe_val(s, "szCs", t); }
    }
    if ((k = DXE_KEY("font")) >= 0) {
        if (DXE_NULL(k)) dxe_add(s, "rFonts", NULL);
        else { const char *f = lp_node_text(q, &q->d.node[k], "font"); if (f && (!*f || strlen(f) > 60)) lp_bad(q, "font", "a name of a font"); if (!q->rc) { WJBuf o = {NULL, 0, 0}; static const char *const at[] = {"<w:rFonts w:ascii=\"", "\" w:hAnsi=\"", "\" w:cs=\""}; for (int i = 0; i < 3; i++) { vu_s(&o, at[i]); dxx_text(&o, (const uint8_t *)f, strlen(f)); } vu_s(&o, "\"/>"); wjb_put(&o, "", 1); dxe_add(s, "rFonts", (const char *)o.p); free(o.p); } }
    }
    if ((k = DXE_KEY("colour")) >= 0) { if (DXE_NULL(k)) dxe_add(s, "color", NULL); else { const char *c = lp_node_text(q, &q->d.node[k], "colour"); int ok = c && strlen(c) == 6; for (int i = 0; ok && i < 6; i++) ok = hx_digit((uint8_t)c[i]) >= 0; if (!ok) lp_bad(q, "colour", "RRGGBB"); else dxe_val(s, "color", c); } }
    if ((k = DXE_KEY("mark")) >= 0) { if (DXE_NULL(k)) dxe_add(s, "highlight", NULL); else { const char *c = lp_node_text(q, &q->d.node[k], "mark"); size_t i = 0; while (c && i < DXV_MARKS && strcmp(c, dxv_mark[i].name)) i++; if (!c || i == DXV_MARKS) lp_bad(q, "mark", "one of the colours of Word's marker (yellow, green, cyan ..)"); else dxe_val(s, "highlight", c); } }
    if ((k = DXE_KEY("style")) >= 0) { if (DXE_NULL(k)) dxe_add(s, "rStyle", NULL); else { const char *c = lp_node_text(q, &q->d.node[k], "style"); if (c) dxe_val(s, "rStyle", dxe_style(v, q, c, 'c')); } }
    if (!q->rc && !s->n) lp_bad(q, "set", "something to set");
    return q->rc;
}
static int32_t dxe_pt(LpOpt *q, int64_t x, const char *key, int32_t was) {      /* points as twentieths */
    const int64_t k = ov_get(&q->d, x, key); if (k < 0) return was;
    const WJNode *a = &q->d.node[k]; const double d = a->t == WJ_INT ? (double)a->v.i : a->t == WJ_FLOAT ? a->v.f : 0;
    if (a->t == WJ_NULL) return INT32_MIN;
    if ((a->t != WJ_INT && a->t != WJ_FLOAT) || !(d >= -1584 && d <= 1584)) { lp_bad(q, key, "a length in points"); return was; }
    return (int32_t)lround(20 * d);
}
static int dxe_paras(VcolPaper *v, LpOpt *q, uint32_t p, int64_t x, DxeSet *s) {      /* the set of `para` */
    const DxxTree *t = &v->main.x; const uint32_t pr = dxx_child(t, p, "pPr"), ind = pr ? dxx_child(t, pr, "ind") : 0, sp = pr ? dxx_child(t, pr, "spacing") : 0, np = pr ? dxx_child(t, pr, "numPr") : 0; int64_t k; WJBuf o = {NULL, 0, 0};
    if (x < 0 || q->d.node[x].t != WJ_OBJ) return lp_bad(q, "set", "an object");
    if (lp_known(q, x, " style align left right first before after line list depth break ")) return q->rc;
    if ((k = DXE_KEY("style")) >= 0) { if (DXE_NULL(k)) dxe_add(s, "pStyle", NULL); else { const char *c = lp_node_text(q, &q->d.node[k], "style"); if (c) dxe_val(s, "pStyle", dxe_style(v, q, c, 'p')); } }
    if ((k = DXE_KEY("align")) >= 0) { if (DXE_NULL(k)) dxe_add(s, "jc", NULL); else { const char *c = lp_node_text(q, &q->d.node[k], "align"); if (!c || (strcmp(c, "left") && strcmp(c, "center") && strcmp(c, "right") && strcmp(c, "both"))) lp_bad(q, "align", "left, center, right or both"); else dxe_val(s, "jc", c); } }
    if (DXE_KEY("left") >= 0 || DXE_KEY("right") >= 0 || DXE_KEY("first") >= 0) {
        int32_t f = dxv_len(t, ind, "firstLine", NULL, INT32_MIN); const int32_t h = dxv_len(t, ind, "hanging", NULL, INT32_MIN); if (h != INT32_MIN) f = -h;
        const int32_t l = dxe_pt(q, x, "left", dxv_len(t, ind, "left", "start", INT32_MIN)), r = dxe_pt(q, x, "right", dxv_len(t, ind, "right", "end", INT32_MIN)); f = dxe_pt(q, x, "first", f);
        vu_s(&o, "<w:ind"); if (l != INT32_MIN) { vu_f(&o, " w:left=\"%d\"", l); } if (r != INT32_MIN) { vu_f(&o, " w:right=\"%d\"", r); } if (f != INT32_MIN) { vu_f(&o, f < 0 ? " w:hanging=\"%d\"" : " w:firstLine=\"%d\"", abs(f)); }
        const int none = o.n == 6; vu_s(&o, "/>"); wjb_put(&o, "", 1); dxe_add(s, "ind", none ? NULL : (const char *)o.p); o.n = 0;
    }
    if (DXE_KEY("before") >= 0 || DXE_KEY("after") >= 0 || DXE_KEY("line") >= 0) {
        const int32_t b = dxe_pt(q, x, "before", dxv_len(t, sp, "before", NULL, INT32_MIN)), a = dxe_pt(q, x, "after", dxv_len(t, sp, "after", NULL, INT32_MIN)); int32_t l = dxv_len(t, sp, "line", NULL, INT32_MIN); char *rule = dxx_attr(t, sp, "lineRule");
        if ((k = DXE_KEY("line")) >= 0) { const WJNode *w = &q->d.node[k]; const double d = w->t == WJ_INT ? (double)w->v.i : w->t == WJ_FLOAT ? w->v.f : 0; free(rule); rule = NULL; if (w->t == WJ_NULL) l = INT32_MIN; else if (!(d >= 0.1 && d <= 20)) lp_bad(q, "line", "a number of lines, like 1.5"); else l = (int32_t)lround(240 * d); }
        vu_s(&o, "<w:spacing"); if (b != INT32_MIN && b >= 0) { vu_f(&o, " w:before=\"%d\"", b); } if (a != INT32_MIN && a >= 0) { vu_f(&o, " w:after=\"%d\"", a); }
        if (l != INT32_MIN) vu_f(&o, " w:line=\"%d\" w:lineRule=\"%s\"", l, rule && (!strcmp(rule, "exact") || !strcmp(rule, "atLeast")) ? rule : "auto");
        const int none = o.n == 10; vu_s(&o, "/>"); wjb_put(&o, "", 1); dxe_add(s, "spacing", none ? NULL : (const char *)o.p); o.n = 0; free(rule);
    }
    if ((k = DXE_KEY("break")) >= 0) dxe_add(s, "pageBreakBefore", DXE_TRUE(k) ? "<w:pageBreakBefore/>" : NULL);
    const int64_t li = DXE_KEY("list"); const int64_t given = lp_in(q, x, "depth", -1, 0, DXV_LEVELS - 1); DxPara now; const DxStyle *st; dxv_of(v, t, p, &now, NULL, &st);
    if (!q->rc && (li >= 0 || given >= 0)) {
        uint32_t id = np && dxx_child(t, np, "numId") ? (uint32_t)dxx_int(t, dxx_child(t, np, "numId"), "val", 0) : now.num; const uint32_t depth = given >= 0 ? (uint32_t)given : now.depth;
        if (li >= 0) {
            const char *c = DXE_NULL(li) ? NULL : lp_node_text(q, &q->d.node[li], "list"); const int bullet = c && !strcmp(c, "bullet");
            if (!DXE_NULL(li) && (!c || (!bullet && strcmp(c, "number")))) lp_bad(q, "list", "bullet, number or null");
            id = 0;
            if (c && !q->rc) {                                        /* the list of the paragraph before it goes on */
                uint32_t b = t->x[p].prev; while (b && !dxe_block(t, b)) b = t->x[b].prev;
                if (b && dxx_is(t, b, "p")) { DxPara w; dxv_of(v, t, b, &w, NULL, &st); const DxNum *n = dxv_num(v, w.num); if (n && (n->level[w.depth].fmt == '.') == bullet) id = w.num; }
                if (!id && (q->rc = dxe_list(v, bullet, &id, q->err, q->errlen))) { free(o.p); return q->rc; }
            }
        } else if (!id) lp_bad(q, "depth", "possible: the paragraph is in no list");
        vu_f(&o, "<w:numPr><w:ilvl w:val=\"%u\"/><w:numId w:val=\"%u\"/></w:numPr>", id ? depth : 0, id); wjb_put(&o, "", 1); dxe_add(s, "numPr", id || now.num ? (const char *)o.p : NULL);      /* 0: none, also when the style has one */
        if (li >= 0 && ind && DXE_KEY("left") < 0) dxe_add(s, "ind", NULL);
    }
    free(o.p); if (!q->rc && !s->n) lp_bad(q, "set", "something to set");
    return q->rc;
}
static void dxe_empty(const DxxTree *t, uint32_t p, WJBuf *o) { DxeCut e = dxe_cut(t, o); e.hi = 0; dxe_para(&e, p, 0, NULL); }      /* its properties without its text */
static int dxe_row(VcolPaper *v, LpOpt *q, WJBuf *o) {
    const DxxTree *t = &v->main.x; const uint32_t x = dxe_given(v, q, "block", "tbl"); const int64_t no = lp_in(q, q->x, "row", -1, 0, 1 << 20); const char *what = lp_text(q, "what"); uint32_t r = 0, rows = 0; int rc;
    if (!q->rc && (!what || (strcmp(what, "add") && strcmp(what, "drop")))) lp_bad(q, "what", "add or drop");
    for (uint32_t k = x ? t->x[x].first : 0; k; k = t->x[k].next) if (dxx_is(t, k, "tr") && rows++ == (uint32_t)no) r = k;
    if (!q->rc && (no < 0 || !r)) lp_bad(q, "row", "a row of this table");
    if (q->rc) return q->rc;
    if (!strcmp(what, "drop")) {
        if (rows == 1) return vu_fail(q->err, q->errlen, VU_E_ARG, "it is the only row: drop the table");
        for (uint32_t c = t->x[r].first; c; c = t->x[c].next) if (dxx_is(t, c, "tc") && dxx_path(t, c, "tcPr", "vMerge") && !dxv_goes_on(t, c)) return vu_fail(q->err, q->errlen, VU_E_ARG, "a cell of this row reaches into the next one");
        rc = dxe_swap(v, x, 0, r, r, &(WJBuf){NULL, 0, 0}, q->err, q->errlen);
    } else {
        WJBuf w = {NULL, 0, 0}; const uint32_t pr = dxx_child(t, r, "trPr"); DxeSet s; memset(&s, 0, sizeof s); dxe_add(&s, "vMerge", NULL); static const char *const none[] = {NULL};
        vu_s(&w, "<w:tr>"); if (pr) dxx_put(t, pr, &w);
        for (uint32_t c = t->x[r].first; c; c = t->x[c].next) if (dxx_is(t, c, "tc")) { const uint32_t p = dxx_child(t, c, "p"); vu_s(&w, "<w:tc>"); dxe_props(t, dxx_child(t, c, "tcPr"), "tcPr", none, &s, &w); if (p) dxe_empty(t, p, &w); else vu_s(&w, "<w:p/>"); vu_s(&w, "</w:tc>"); }
        vu_s(&w, "</w:tr>"); rc = dxe_swap(v, x, r, 0, 0, &w, q->err, q->errlen); free(w.p); dxe_set_free(&s);
    }
    if (!rc) dxe_answer(v, &v->step[v->done - 1], 0, o);
    return rc;
}
static int dxe_new(VcolPaper *v, LpOpt *q, WJBuf *o) {                /* add */
    const DxxTree *t = &v->main.x; const uint32_t x = dxe_given(v, q, "block", NULL); const char *where = lp_text(q, "where"), *kind = lp_text(q, "kind"), *style = lp_text(q, "style"); uint64_t n = 0, nt = 0; const uint8_t *text = mde_given(q, q->x, "text", &n), *tex = mde_given(q, q->x, "tex", &nt); const int64_t rows = lp_in(q, q->x, "rows", 2, 1, 1000), cols = lp_in(q, q->x, "cols", 2, 1, 63); WJBuf w = {NULL, 0, 0}; int rc;
    if (!kind) kind = "para";
    if (!q->rc && where && strcmp(where, "before") && strcmp(where, "after")) lp_bad(q, "where", "before or after");
    if (q->rc) return q->rc;
    const int before = where && !strcmp(where, "before"); const uint32_t next = before ? x : t->x[x].next;
    if (!strcmp(kind, "para")) { vu_s(&w, "<w:p>"); if (style) { vu_s(&w, "<w:pPr><w:pStyle w:val=\""); const char *id = dxe_style(v, q, style, 'p'); dxx_text(&w, (const uint8_t *)id, strlen(id)); vu_s(&w, "\"/></w:pPr>"); } if (n) { vu_s(&w, "<w:r>"); dxe_words(&w, text, n); vu_s(&w, "</w:r>"); } vu_s(&w, "</w:p>"); }
    else if (!strcmp(kind, "break")) vu_s(&w, "<w:p><w:r><w:br w:type=\"page\"/></w:r></w:p>");
    else if (!strcmp(kind, "formula")) {
        if (!tex) lp_bad(q, "tex", "there"); else { vu_s(&w, "<w:p><m:oMathPara xmlns:m=\"http://schemas.openxmlformats.org/officeDocument/2006/math\">"); const char *why = dxm_omml(tex, nt, &w); vu_s(&w, "</m:oMathPara></w:p>"); if (why) q->rc = vu_fail(q->err, q->errlen, VU_E_DATA, "the formula: %s", why); }
    } else if (!strcmp(kind, "table")) {
        const uint32_t s = dxx_child(t, dxv_body(t), "sectPr"), z = s ? dxx_child(t, s, "pgSz") : 0, m = s ? dxx_child(t, s, "pgMar") : 0; int64_t wide = (dxx_int(t, z, "w", 11906) - dxx_int(t, m, "left", 1440) - dxx_int(t, m, "right", 1440)) / cols; if (wide < 200) wide = 200;
        static const char *const side[] = {"top", "left", "bottom", "right", "insideH", "insideV"};
        vu_s(&w, "<w:tbl><w:tblPr><w:tblW w:w=\"0\" w:type=\"auto\"/><w:tblBorders>"); for (int k = 0; k < 6; k++) vu_f(&w, "<w:%s w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>", side[k]);
        vu_s(&w, "</w:tblBorders></w:tblPr><w:tblGrid>"); for (int64_t c = 0; c < cols; c++) vu_f(&w, "<w:gridCol w:w=\"%lld\"/>", (long long)wide);
        vu_s(&w, "</w:tblGrid>"); for (int64_t r = 0; r < rows; r++) { vu_s(&w, "<w:tr>"); for (int64_t c = 0; c < cols; c++) vu_f(&w, "<w:tc><w:tcPr><w:tcW w:w=\"%lld\" w:type=\"dxa\"/></w:tcPr><w:p/></w:tc>", (long long)wide); vu_s(&w, "</w:tr>"); }
        vu_s(&w, "</w:tbl>"); uint32_t b = next; while (b && !dxe_block(t, b)) b = t->x[b].next;
        if (!b || dxx_is(t, b, "tbl")) vu_s(&w, "<w:p/>");              /* Word wants a paragraph behind a table, and two of them would grow together */
    } else lp_bad(q, "kind", "para, table, break or formula");
    rc = q->rc; if (!rc) rc = dxe_swap(v, t->x[x].up, before ? t->x[x].prev : x, 0, 0, &w, q->err, q->errlen);
    if (!rc) dxe_answer(v, &v->step[v->done - 1], 0, o);
    free(w.p); return rc;
}
enum { DXE_CHANGE, DXE_LOOK, DXE_PARA, DXE_SPLIT, DXE_JOIN, DXE_DROP };
static int dxe_do(VcolPaper *v, LpOpt *q, int what, WJBuf *o) {
    const DxxTree *t = &v->main.x; const uint32_t p = dxe_given(v, q, "block", what == DXE_DROP ? NULL : "p"); uint64_t a = 0, z = 0; WJBuf w = {NULL, 0, 0}; DxeSet s; int rc = q->rc; uint32_t last = p; memset(&s, 0, sizeof s);
    if (rc || ((what == DXE_CHANGE || what == DXE_LOOK || what == DXE_SPLIT) && (rc = dxe_span(t, q, p, &a, &z)))) return rc;
    const uint32_t pr = dxx_is(t, p, "p") ? dxx_child(t, p, "pPr") : 0, section = pr ? dxx_child(t, pr, "sectPr") : 0; DxeCut e = dxe_cut(t, &w);
    switch (what) {
    case DXE_CHANGE: { uint64_t n = 0; const uint8_t *text = mde_given(q, q->x, "text", &n); if ((rc = q->rc)) break; e.a = a; e.z = z; e.in = text; e.nin = n; e.put = 0; dxe_para(&e, p, 1, NULL); break; }
    case DXE_LOOK: if (!(rc = dxe_looks(v, q, ov_get(&q->d, q->x, "set"), &s))) { if (z == a) rc = lp_bad(q, "n", "more than 0"); e.set = &s; e.sa = a; e.sz = z; dxe_para(&e, p, 1, NULL); } break;
    case DXE_PARA: if (!(rc = dxe_paras(v, q, p, ov_get(&q->d, q->x, "set"), &s))) dxe_para(&e, p, 1, &s); break;
    case DXE_SPLIT: { e.hi = a; dxe_para(&e, p, 0, NULL); DxeCut f = dxe_cut(t, &w); f.lo = a; dxe_para(&f, p, 1, NULL); break; }
    case DXE_JOIN: {
        uint32_t b = t->x[p].next; while (b && !dxe_block(t, b)) b = t->x[b].next;
        if (!b || !dxx_is(t, b, "p")) { rc = vu_fail(q->err, q->errlen, VU_E_NOTFOUND, "no paragraph stands directly behind it"); break; }
        if (section) { rc = vu_fail(q->err, q->errlen, VU_E_ARG, "a section ends with this paragraph"); break; }
        last = b; const uint32_t r2 = dxx_child(t, b, "pPr"), sec = r2 ? dxx_child(t, r2, "sectPr") : 0; WJBuf x = {NULL, 0, 0};
        if (sec) { dxx_put(t, sec, &x); wjb_put(&x, "", 1); dxe_add(&s, "sectPr", (const char *)x.p); free(x.p); }      /* its section break stays */
        dxe_para(&e, p, 1, &s); w.n -= 6; DxeCut f = dxe_cut(t, &w); dxe_inline(&f, b); vu_s(&w, "</w:p>"); break;      /* 6: </w:p> */
    }
    default: {
        if (section) { rc = vu_fail(q->err, q->errlen, VU_E_ARG, "a section ends with this paragraph: it cannot go"); break; }
        uint32_t others = 0; for (uint32_t k = t->x[t->x[p].up].first; k; k = t->x[k].next) others += k != p && dxx_is(t, k, "p");
        uint32_t up = t->x[p].prev, down = t->x[p].next; while (up && !dxe_block(t, up)) up = t->x[up].prev;
        while (down && !dxe_block(t, down)) down = t->x[down].next;
        if (up && dxx_is(t, up, "tbl") && (!down || dxx_is(t, down, "tbl")) && dxx_is(t, p, "p")) others = 0;      /* what stands between two tables, or behind the last one, has to stay */
        if (!others) { if (dxx_is(t, p, "p")) dxe_empty(t, p, &w); else vu_s(&w, "<w:p/>"); }      /* a cell, and the document, have to have one */
    }
    }
    if (!rc) rc = dxe_swap(v, t->x[p].up, 0, p, last, &w, q->err, q->errlen);
    if (!rc) dxe_answer(v, &v->step[v->done - 1], 0, o);
    free(w.p); dxe_set_free(&s); return rc;
}
static int dxe_save(VcolPaper *v, LpOpt *q) {
    WJBuf x = {NULL, 0, 0}, o = {NULL, 0, 0}; int rc = dxe_may(v, q->err, q->errlen);
    if (rc) return rc;
    if (v->sig && !lp_flag(q, "anyway")) return q->rc ? q->rc : vu_fail(q->err, q->errlen, VU_E_CONFLICT, "%s: it is signed. Saved with 'anyway', the signature is no longer valid", v->path);
    if (v->main.x.x[0].changed) { dxx_put(&v->main.x, 0, &x); dxz_set(&v->z, v->mainpart, &x); }
    if (!(rc = dxz_write(&v->z, &o, q->err, q->errlen))) rc = mde_put(&v->path, &v->file, &v->fresh, q, 0, o.p, o.n);
    if (!rc) v->saved = (int64_t)v->done;
    free(o.p); return rc;
}
