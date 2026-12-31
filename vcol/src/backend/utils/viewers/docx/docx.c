/* docx.c: see docx.h. Part of vcol.c, which includes it behind utils/viewers/md/md.c (formulas, saving), hex/hex.c and text/text.c */
#include "docx.h"
#include "viewer/viewer.h"
#include "viewer/package.c"
#include "viewer/math.c"
#include "viewer/viewer.c"
#include "editor/editor.c"

static void dxd_free(DxDoc *d) { free(d->part); dxx_free(&d->x); dxr_free(&d->rel); }
void vcol_paper_close(VcolPaper *v) {
    if (!v) return;
    dxd_free(&v->main); dxd_free(&v->notes); dxd_free(&v->ends); dxd_free(&v->comments); for (uint32_t k = 0; k < v->nhead; k++) dxd_free(&v->head[k]);
    for (uint32_t k = 0; k < v->nfoot; k++) dxd_free(&v->foot[k]);
    for (uint32_t k = 0; k < v->nstyle; k++) { free(v->style[k].id); free(v->style[k].name); free(v->style[k].based); }
    free(v->head); free(v->foot); free(v->style); free(v->num); free(v->step); free(v->stylepart); free(v->numpart); free(v->mainpart); dxx_free(&v->styles); dxx_free(&v->numbers); dxz_free(&v->z); free(v->path); free(v);
}
static int dxd_open(VcolPaper *v, const char *part, DxDoc *d, char *err, size_t errlen) { d->part = vu_dup(part, strlen(part)); const int rc = dxx_part(v, part, &d->x, err, errlen); return rc ? rc : dxr_read(v, part, &d->rel, err, errlen); }
static int dxd_read(VcolPaper *v, char *err, size_t errlen) {         /* v->z.file, v->z.n are there */
    DxRels top; const DxRel *r; int rc = dxz_open(&v->z, v->path, err, errlen); memset(&top, 0, sizeof top);
    if (rc || (rc = dxr_read(v, "", &top, err, errlen))) { dxr_free(&top); return rc; }
    r = dxr_type(&top, "officeDocument"); v->mainpart = r ? vu_dup(r->to, strlen(r->to)) : vu_dup("word/document.xml", 17); dxr_free(&top);
    DxzPart *a = dxz_find(&v->z, v->mainpart);
    if (!a) return vu_fail(err, errlen, VU_E_DATA, "%s: this is no Word file: it has no document in it", v->path);
    if ((rc = dxd_open(v, v->mainpart, &v->main, err, errlen))) return rc;
    if (!dxv_body(&v->main.x)) return vu_fail(err, errlen, VU_E_DATA, "%s: this is no Word file, but another one of that family", v->path);
    const DxRels *m = &v->main.rel;
    if ((r = dxr_type(m, "styles")) != NULL) { v->stylepart = vu_dup(r->to, strlen(r->to)); if ((rc = dxx_part(v, r->to, &v->styles, err, errlen))) return rc; }
    if ((r = dxr_type(m, "numbering")) != NULL && dxz_find(&v->z, r->to)) { v->numpart = vu_dup(r->to, strlen(r->to)); if ((rc = dxx_part(v, r->to, &v->numbers, err, errlen))) return rc; }
    v->head = (DxDoc *)edit_xcalloc(((size_t)m->n + 1) * sizeof *v->head); v->foot = (DxDoc *)edit_xcalloc(((size_t)m->n + 1) * sizeof *v->foot);
    for (uint32_t k = 0; k < m->n && !rc; k++) {
        const DxRel *x = &m->r[k];
        if (x->outside) continue;
        if (!strcmp(x->type, "header")) rc = dxd_open(v, x->to, &v->head[v->nhead++], err, errlen); else if (!strcmp(x->type, "footer")) rc = dxd_open(v, x->to, &v->foot[v->nfoot++], err, errlen);
        else if (!strcmp(x->type, "footnotes") && !v->notes.part) rc = dxd_open(v, x->to, &v->notes, err, errlen); else if (!strcmp(x->type, "endnotes") && !v->ends.part) rc = dxd_open(v, x->to, &v->ends, err, errlen); else if (!strcmp(x->type, "comments") && !v->comments.part) rc = dxd_open(v, x->to, &v->comments, err, errlen);
        else if (!strcmp(x->type, "vbaProject")) v->macros = 1;
        else if (!strcmp(x->type, "settings")) { DxxTree t; memset(&t, 0, sizeof t); rc = dxx_part(v, x->to, &t, err, errlen); const uint32_t s = !rc && t.n ? dxx_child(&t, dxx_top(&t, "settings"), "documentProtection") : 0; if (s && (dxx_says(&t, s, "enforcement", "1") || dxx_says(&t, s, "enforcement", "true"))) v->why = "its author protected it against changes"; dxx_free(&t); }
    }
    if (rc) return rc;
    dxv_styles(v); dxv_lists(v);
    for (uint32_t k = 0; k < v->z.np; k++) if (!strncasecmp(v->z.part[k].name, "_xmlsignatures/", 15)) v->sig = 1;
    const DxxTree *t = &v->main.x; const uint32_t root = dxx_top(t, "document"), body = dxv_body(t);
    if (t->x[root].nm != 10 || memcmp(t->t.p + t->x[root].name, "w:document", 10) || memcmp(t->t.p + t->x[body].name, "w:body", 6) || (a->own.n > 1 && a->own.p[0] >= 0xFE)) v->why = "it is written in a way that is only read here";
    return VU_OK;
}
int vcol_paper_open(const char *path, int change, VcolPaper **out, char *err, size_t errlen) {
    VU_ERR; if (!path || !*path || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    V9Stat st, now; char *real; *out = NULL;
    if (!(real = mde_real(path))) return VU_SYS(path);
    VcolPaper *v = (VcolPaper *)edit_xcalloc(sizeof *v); v->path = real; v->change = change != 0;
    int rc = v9_stat(real, &st) ? VU_SYS(path) : !V9_ISREG(st.st_mode) ? vu_fail(err, errlen, VU_E_ARG, "%s: this is no file", path) : vu_get_file(real, VCOL_PAPER_ROOM, &v->z.file, &v->z.n, err, errlen);
    if (!rc && v9_stat(real, &now)) rc = VU_SYS(path);
    if (!rc) { const MdeFile a = mde_file(&st), b = mde_file(&now); v->file = a; if (mde_other(&a, &b)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: it was changed while it was read", path); }
    if (!rc) rc = dxd_read(v, err, errlen);
    if (rc) { vcol_paper_close(v); return rc; }
    *out = v; return VU_OK;
}
int vcol_paper_new(const char *path, VcolPaper **out, char *err, size_t errlen) {
    VU_ERR; if (!path || !*path || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    static const struct { const char *name, *text; } part[] = {
        {"[Content_Types].xml", DXE_XML "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/><Override PartName=\"/word/document.xml\" ContentType=\"" DXE_CT "document.main+xml\"/><Override PartName=\"/word/styles.xml\" ContentType=\"" DXE_CT "styles+xml\"/></Types>"},
        {"_rels/.rels", DXE_XML "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"" DXE_R "/officeDocument\" Target=\"word/document.xml\"/></Relationships>"},
        {"word/_rels/document.xml.rels", DXE_XML "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"" DXE_R "/styles\" Target=\"styles.xml\"/></Relationships>"},
        {"word/document.xml", DXE_XML "<w:document xmlns:w=\"" DXE_W "\" xmlns:r=\"" DXE_R "\"><w:body><w:p/><w:sectPr><w:pgSz w:w=\"11906\" w:h=\"16838\"/><w:pgMar w:top=\"1440\" w:right=\"1440\" w:bottom=\"1440\" w:left=\"1440\" w:header=\"708\" w:footer=\"708\" w:gutter=\"0\"/></w:sectPr></w:body></w:document>"}};
    static const struct { const char *id, *name; int size, before, bold; } head[] = {{"Title", "Title", 56, 0, 0}, {"Heading1", "heading 1", 32, 360, 1}, {"Heading2", "heading 2", 28, 240, 1}, {"Heading3", "heading 3", 24, 200, 1}, {"Heading4", "heading 4", 22, 160, 1}};
    V9Stat st; WJBuf s = {NULL, 0, 0}, z = {NULL, 0, 0}; *out = NULL;
    if (!v9_stat(path, &st)) return vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", path);
    if (errno != ENOENT) return VU_SYS(path);
    VcolPaper *v = (VcolPaper *)edit_xcalloc(sizeof *v); v->path = vu_dup(path, strlen(path)); v->change = v->fresh = 1; DxzFile f; memset(&f, 0, sizeof f);
    for (size_t k = 0; k < sizeof part / sizeof *part; k++) { WJBuf t = {NULL, 0, 0}; vu_s(&t, part[k].text); dxz_set(&f, part[k].name, &t); }
    vu_s(&s, DXE_XML "<w:styles xmlns:w=\"" DXE_W "\"><w:docDefaults><w:rPrDefault><w:rPr><w:rFonts w:ascii=\"Calibri\" w:hAnsi=\"Calibri\" w:cs=\"Calibri\"/><w:sz w:val=\"22\"/><w:szCs w:val=\"22\"/></w:rPr></w:rPrDefault><w:pPrDefault><w:pPr><w:spacing w:after=\"160\" w:line=\"259\" w:lineRule=\"auto\"/></w:pPr></w:pPrDefault></w:docDefaults><w:style w:type=\"paragraph\" w:default=\"1\" w:styleId=\"Normal\"><w:name w:val=\"Normal\"/></w:style>");
    for (int k = 0; k < 5; k++) { vu_f(&s, "<w:style w:type=\"paragraph\" w:styleId=\"%s\"><w:name w:val=\"%s\"/><w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:pPr>", head[k].id, head[k].name); if (k) vu_s(&s, "<w:keepNext/>"); vu_f(&s, "<w:spacing w:before=\"%d\" w:after=\"80\"/>", head[k].before); if (k) vu_f(&s, "<w:outlineLvl w:val=\"%d\"/>", k - 1); vu_s(&s, "</w:pPr><w:rPr>"); if (head[k].bold) vu_s(&s, "<w:b/>"); vu_f(&s, "<w:sz w:val=\"%d\"/></w:rPr></w:style>", head[k].size); }
    vu_s(&s, "</w:styles>"); dxz_set(&f, "word/styles.xml", &s);
    int rc = dxz_write(&f, &z, err, errlen); dxz_free(&f); v->z.file = z.p; v->z.n = z.n;
    if (!rc) rc = dxd_read(v, err, errlen);
    if (rc) { vcol_paper_close(v); return rc; }
    *out = v; return VU_OK;
}
static void dxd_says(VcolPaper *v, const char *part, const char *root, const char *name, const char *key, int number, WJBuf *o) {      /* one value of docProps */
    DxxTree t; char no[200]; memset(&t, 0, sizeof t); WJBuf w = {NULL, 0, 0}; const uint32_t k = !dxx_part(v, part, &t, no, sizeof no) && t.n ? dxx_path(&t, 0, root, name) : 0; if (k) dxx_words(&t, k, &w);
    int ok = w.n > 0; for (uint64_t i = 0; number && i < w.n; i++) ok &= mdm_digit(w.p[i]) && w.n < 16 && (w.p[0] != '0' || w.n == 1);
    vu_f(o, ",\"%s\":", key); if (!ok) vu_s(o, "null"); else if (number) wjb_put(o, w.p, w.n); else wj_quote(w.p, w.n, 0, o);
    free(w.p); dxx_free(&t);
}
static void dxd_state(VcolPaper *v, WJBuf *o) {
    V9Stat st; int outside = !v->fresh; const int may = v->change && !v->why;
    if (!v->fresh && !v9_stat(v->path, &st)) { const MdeFile f = mde_file(&st); outside = mde_other(&f, &v->file); }
    vu_s(o, "\"path\":"); wj_quote((const uint8_t *)v->path, strlen(v->path), 0, o); vu_f(o, ",\"change\":%s,\"why\":", may ? "true" : "false"); if (v->why) vu_q(o, v->why); else vu_s(o, "null");
    vu_f(o, ",\"changed\":%s,\"undo\":%s,\"redo\":%s,\"outside\":%s,\"new\":%s,\"signed\":%s,\"macros\":%s", v->saved != (int64_t)v->done ? "true" : "false", v->done ? "true" : "false", v->done < v->nstep ? "true" : "false", outside ? "true" : "false", v->fresh ? "true" : "false", v->sig ? "true" : "false", v->macros ? "true" : "false");
    dxd_says(v, "docProps/core.xml", "coreProperties", "title", "title", 0, o); dxd_says(v, "docProps/core.xml", "coreProperties", "creator", "author", 0, o); dxd_says(v, "docProps/app.xml", "Properties", "Words", "words", 1, o); dxd_says(v, "docProps/app.xml", "Properties", "Pages", "pages", 1, o);
}
static int dxd_picture(VcolPaper *v, LpOpt *q, WJBuf *o) {
    const char *part = lp_text(q, "part"); DxzPart *a = part ? dxz_find(&v->z, part) : NULL; int rc = q->rc;
    if (!rc && !a) rc = lp_bad(q, "part", "a part of this file");
    if (rc || (rc = dxz_read(&v->z, a, q->err, q->errlen))) return rc;
    const char *type = dxh_type(a->own.p, a->own.n);
    if (!type) { vu_s(o, "{\"type\":null,\"data\":null}"); return VU_OK; }
    vu_f(o, "{\"type\":\"%s\",\"data\":\"", type); cl_b64(a->own.p, a->own.n, o); vu_s(o, "\"}"); return VU_OK;
}
static int dxd_find(VcolPaper *v, LpOpt *q, WJBuf *o) {
    const DxxTree *t = &v->main.x; uint64_t n = 0; const uint8_t *s = mde_given(q, q->x, "find", &n); const int sized = lp_flag(q, "case"); WJBuf want = {NULL, 0, 0}, w = {NULL, 0, 0}, f = {NULL, 0, 0}; uint32_t hits = 0;
    if (!q->rc && !n) lp_bad(q, "find", "a text to look for");
    if (q->rc) return q->rc;
    for (uint64_t k = 0; k < n;) { uint32_t c = 0; k += mdv_cp(s + k, n - k, &c); mdv_put(&want, sized ? c : vtx_fold(c)); }
    const uint64_t units = dxe_units(want.p, want.n);
    vu_s(o, "[");
    for (uint32_t k = t->x[0].first; k && hits < 10000;) {
        const int skip = dxx_is(t, k, "Fallback");
        if (!skip && dxx_is(t, k, "p")) {
            w.n = f.n = 0; dxe_flat(t, k, &w); for (uint64_t i = 0; i < w.n;) { uint32_t c = 0; i += mdv_cp(w.p + i, w.n - i, &c); mdv_put(&f, sized ? c : vtx_fold(c)); }
            uint64_t from = 0, at = 0;
            for (uint64_t i = 0; i + want.n <= f.n && hits < 10000;) { const uint8_t *e = (const uint8_t *)memchr(f.p + i, want.p[0], (size_t)(f.n - i - want.n + 1)); if (!e) break; i = (uint64_t)(e - f.p); if (memcmp(e, want.p, (size_t)want.n)) { i++; continue; } at += dxe_units(f.p + from, i - from); from = i; vu_f(o, hits++ ? ",{\"block\":%u,\"at\":%llu,\"n\":%llu}" : "{\"block\":%u,\"at\":%llu,\"n\":%llu}", k, VU_U(at), VU_U(units)); i += want.n; }
        }
        k = dxv_after(t, k, 0, !skip);
    }
    vu_s(o, "]"); free(want.p); free(w.p); free(f.p); return VU_OK;
}
enum { DXJ_STATE, DXJ_TREE, DXJ_LABELS, DXJ_HTML, DXJ_SHOW, DXJ_TEXT, DXJ_PICTURE, DXJ_FIND, DXJ_STYLES, DXJ_CHANGE, DXJ_LOOK, DXJ_PARA, DXJ_SPLIT, DXJ_JOIN, DXJ_DROP, DXJ_ADD, DXJ_ROW, DXJ_UNDO, DXJ_REDO, DXJ_SAVE, DXJ_ALL };
static int dxd_run(VcolPaper *v, LpOpt *q, int k, WJBuf *o) {
    char *err = q->err; const size_t errlen = q->errlen; int rc = VU_OK;
    switch (k) {
    case DXJ_TREE: dxj_tree(v, o); return VU_OK;
    case DXJ_LABELS: { DxLabels l; dxv_labels(v, &l); vu_s(o, "["); for (uint32_t i = 0; i < l.n; i++) { vu_f(o, i ? ",[%u," : "[%u,", l.l[i].node); wj_quote(l.t.p ? l.t.p + l.l[i].at : (const uint8_t *)"", l.l[i].n, 0, o); vu_s(o, "]"); } vu_s(o, "]"); free(l.l); free(l.t.p); return VU_OK; }
    case DXJ_HTML: case DXJ_SHOW: case DXJ_TEXT: {
        const char *title = lp_text(q, "title"); const int colour = lp_flag(q, "colour"); const uint32_t wide = (uint32_t)lp_in(q, q->x, "width", 80, 20, 10000); WJBuf t = {NULL, 0, 0};
        if (q->rc) return q->rc;
        if (!(rc = dxh_make(v, k == DXJ_HTML, title, k == DXJ_TEXT ? UINT32_MAX : wide, colour, &t, err, errlen))) { vu_s(o, k == DXJ_HTML ? "{\"html\":" : "{\"text\":"); wj_quote(t.p ? t.p : (const uint8_t *)"", t.n, 0, o); vu_s(o, "}"); }
        free(t.p); return rc;
    }
    case DXJ_PICTURE: return dxd_picture(v, q, o);
    case DXJ_FIND: return dxd_find(v, q, o);
    case DXJ_STYLES: vu_s(o, "["); for (uint32_t i = 0; i < v->nstyle; i++) { vu_s(o, i ? ",{\"id\":" : "{\"id\":"); vu_q(o, v->style[i].id); vu_s(o, ",\"name\":"); vu_q(o, v->style[i].name); vu_f(o, ",\"kind\":\"%s\"}", v->style[i].kind == 'p' ? "paragraph" : v->style[i].kind == 'c' ? "text" : "other"); } vu_s(o, "]"); return VU_OK;
    default: break;
    }
    if (k != DXJ_STATE && (rc = dxe_may(v, err, errlen))) return rc;
    vu_s(o, "{");
    switch (k) {
    case DXJ_CHANGE: rc = dxe_do(v, q, DXE_CHANGE, o); break;
    case DXJ_LOOK: rc = dxe_do(v, q, DXE_LOOK, o); break;
    case DXJ_PARA: rc = dxe_do(v, q, DXE_PARA, o); break;
    case DXJ_SPLIT: rc = dxe_do(v, q, DXE_SPLIT, o); break;
    case DXJ_JOIN: rc = dxe_do(v, q, DXE_JOIN, o); break;
    case DXJ_DROP: rc = dxe_do(v, q, DXE_DROP, o); break;
    case DXJ_ADD: rc = dxe_new(v, q, o); break;
    case DXJ_ROW: rc = dxe_row(v, q, o); break;
    case DXJ_UNDO: case DXJ_REDO: rc = dxe_back(v, k == DXJ_REDO, o, err, errlen); break;
    case DXJ_SAVE: rc = dxe_save(v, q); break;
    default: break;
    }
    if (!rc) { dxd_state(v, o); vu_s(o, "}"); }
    return rc;
}
int vcol_paper(VcolPaper *v, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; if (!v || !out || !ask) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    static const struct { const char *name, *with; } job[DXJ_ALL] = {{"state", " do "}, {"tree", " do "}, {"labels", " do "}, {"html", " do title "}, {"show", " do width colour "}, {"text", " do "}, {"picture", " do part "}, {"find", " do find case "}, {"styles", " do "}, {"change", " do block at n text "}, {"look", " do block at n set "}, {"para", " do block set "},
        {"split", " do block at "}, {"join", " do block "}, {"drop", " do block "}, {"add", " do block where kind text style tex rows cols "}, {"row", " do block row what "}, {"undo", " do "}, {"redo", " do "}, {"save", " do path backup replace links anyway "}};
    LpOpt q; const uint64_t had = out->n; int k = 0, rc = lp_open(&q, ask, n, " do title width colour part find case block at n text set where kind style tex rows cols row what path backup replace links anyway ", err, errlen); const char *what = rc ? NULL : lp_text(&q, "do");
    if (!rc && !(rc = q.rc)) {
        while (what && k < DXJ_ALL && strcmp(what, job[k].name)) k++;
        if (!what || k == DXJ_ALL) rc = lp_bad(&q, "do", "state, tree, labels, html, show, text, picture, find, styles, change, look, para, split, join, drop, add, row, undo, redo or save"); else if (!(rc = lp_known(&q, q.x, job[k].with))) rc = dxd_run(v, &q, k, out);
    }
    if (rc) out->n = had;
    lp_close(&q); return rc;
}
