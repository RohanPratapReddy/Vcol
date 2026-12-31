/* pdf.c: see pdf.h. Part of vcol.c, which includes it behind md, hex, text and docx: texts, saving and hexadecimal are theirs */
#include "pdf.h"
#include "viewer/viewer.h"
#include "viewer/object.c"
#include "viewer/font.c"
#include "viewer/page.c"
#include "viewer/viewer.c"
#include "editor/editor.c"

void vcol_pdf_close(VcolPdf *v) {
    if (!v) return;
    while (v->font) { PdFont *f = v->font; v->font = f->next; pdf_font_free(f); }
    for (PdPack *k = v->pack; k; k = k->next) free(k->t.p);
    pdm_free(&v->mem); OPENSSL_cleanse(&v->lock, sizeof v->lock); free(v->obj); free(v->page); free(v->step); free(v->all); free(v->path); free(v);
}
static int pdd_read(VcolPdf *v, const char *password, char *err, size_t errlen) {
    const uint64_t at = pd_seek(v->all, v->nall < 1024 ? v->nall : 1024, 0, "%PDF-"); if (at == UINT64_MAX) return vu_fail(err, errlen, VU_E_DATA, "%s: this is no PDF file", v->path);
    v->p = v->all + at; v->n = v->nall - at; int rc = VU_OK;
    if (pd_tables(v) || !pd_dict(pd_get(v, v->trailer ? v->trailer : &pd_none, "Root"))) { v->trailer = NULL; for (int64_t k = 0; k < v->nobj; k++) v->obj[k].v = v->obj[k].was = NULL; pd_rebuild(v); }
    const PdV *lock = pd_raw(v->trailer, "Encrypt"); if (lock->kind != PD_NULL && (rc = pdk_open(v, password, err, errlen))) return rc;
    pd_pages(v); if (!v->npage && !v->repaired) { pd_rebuild(v); pd_pages(v); }
    if (!v->npage) return vu_fail(err, errlen, VU_E_DATA, "%s: there is no page in it that can be found", v->path);
    const int64_t size = pd_int(pd_get(v, v->trailer, "Size"), 0); if (size > v->nobj) (void)pd_room(v, size - 1);      /* numbers that the file calls its own */
    if (!v->nobj) (void)pd_room(v, 0);
    v->fobj = v->nobj; const PdV *form = pd_get(v, pd_get(v, v->trailer, "Root"), "AcroForm"); v->sig = (pd_int(pd_get(v, form, "SigFlags"), 0) & 1) != 0;
    if (v->lock.on) v->why = "it is protected: here it can only be looked at"; else if (v->repaired) v->why = "its list of objects is broken: here it can only be looked at"; else if (pd_raw(v->trailer, "Root")->kind != PD_REF) v->why = "it is written in a way that is only read here";
    return VU_OK;
}
int vcol_pdf_open(const char *path, const char *password, int change, VcolPdf **out, char *err, size_t errlen) {
    VU_ERR; if (!path || !*path || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    V9Stat st, now; char *real; *out = NULL; if (!(real = mde_real(path))) return VU_SYS(path);
    VcolPdf *v = (VcolPdf *)edit_xcalloc(sizeof *v); v->path = real; v->change = change != 0;
    int rc = v9_stat(real, &st) ? VU_SYS(path) : !V9_ISREG(st.st_mode) ? vu_fail(err, errlen, VU_E_ARG, "%s: this is no file", path) : vu_get_file(real, VCOL_PDF_ROOM, &v->all, &v->nall, err, errlen);
    if (!rc && v9_stat(real, &now)) rc = VU_SYS(path);
    if (!rc) { const MdeFile a = mde_file(&st), b = mde_file(&now); v->file = a; if (mde_other(&a, &b)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: it was changed while it was read", path); }
    if (!rc) rc = pdd_read(v, password, err, errlen);
    if (rc) { vcol_pdf_close(v); return rc; }
    *out = v; return VU_OK;
}
static void pdd_state(VcolPdf *v, WJBuf *o) {
    V9Stat st; int outside = 1; if (!v9_stat(v->path, &st)) { const MdeFile f = mde_file(&st); outside = mde_other(&f, &v->file); }
    const PdV *info = pd_get(v, v->trailer, "Info"), *form = pd_get(v, pd_get(v, v->trailer, "Root"), "AcroForm"); vu_s(o, "\"path\":"); wj_quote((const uint8_t *)v->path, strlen(v->path), 0, o); vu_f(o, ",\"change\":%s,\"why\":", v->change && !v->why ? "true" : "false"); if (v->why) vu_q(o, v->why); else vu_s(o, "null");
    vu_f(o, ",\"changed\":%s,\"undo\":%s,\"redo\":%s,\"outside\":%s,\"signed\":%s", v->saved != (int64_t)v->done ? "true" : "false", v->done ? "true" : "false", v->done < v->nstep ? "true" : "false", outside ? "true" : "false", v->sig ? "true" : "false");
    vu_f(o, ",\"locked\":%s,\"repaired\":%s,\"form\":%s,\"pages\":%u,\"title\":", v->lock.on ? "true" : "false", v->repaired ? "true" : "false", pd_dict(form) ? pd_get(v, form, "XFA")->kind != PD_NULL ? "\"xfa\"" : "true" : "false", v->npage); pd_quote(pd_get(v, info, "Title"), o); vu_s(o, ",\"author\":"); pd_quote(pd_get(v, info, "Author"), o);
    const uint32_t n = v->n >= 8 && mdm_digit(v->p[5]) && v->p[6] == '.' && mdm_digit(v->p[7]) ? 3 : 0; vu_s(o, ",\"version\":"); if (n) { vu_s(o, "\""); wjb_put(o, v->p + 5, n); vu_s(o, "\""); } else vu_s(o, "null");
}
enum { PDJ_STATE, PDJ_SIZES, PDJ_PAGE, PDJ_TEXT, PDJ_FIND, PDJ_OUTLINE, PDJ_FIELDS, PDJ_NOTES, PDJ_MARK, PDJ_NOTE, PDJ_WRITE, PDJ_INK, PDJ_EDIT, PDJ_DROP, PDJ_FILL, PDJ_TURN, PDJ_REMOVE, PDJ_MOVE, PDJ_BLANK, PDJ_UNDO, PDJ_REDO, PDJ_SAVE, PDJ_ALL };
static int pdd_run(VcolPdf *v, LpOpt *q, int k, WJBuf *o) {
    int rc = VU_OK; if (k == PDJ_SIZES) { vu_s(o, "["); for (uint32_t i = 0; i < v->npage; i++) { double m[6], w, h; pd_view(&v->page[i], m, &w, &h); vu_f(o, i ? ",[%.2f,%.2f]" : "[%.2f,%.2f]", w, h); } vu_s(o, "]"); return VU_OK; }
    if (k == PDJ_OUTLINE) { pdj_outline(v, o); return VU_OK; }
    if (k >= PDJ_PAGE && k <= PDJ_NOTES) {
        const uint32_t p = (uint32_t)lp_in(q, q->x, "page", 0, 1, v->npage), from = p ? p - 1 : 0, to = p ? p : v->npage; if (q->rc) return q->rc;
        if (k == PDJ_PAGE) pdj_page(v, from, o); else if (k == PDJ_TEXT) pdj_text(v, from, to, o); else if (k == PDJ_FIND) return pdj_find(v, q, from, to, o); else if (k == PDJ_FIELDS) pdj_fields(v, from, to, o); else pdj_notes(v, from, to, o);
        return VU_OK;
    }
    if (k != PDJ_STATE && (rc = pde_may(v, q->err, q->errlen))) return rc;
    vu_s(o, "{");
    if (k >= PDJ_MARK && k <= PDJ_BLANK) {
        pde_begin(v);
        switch (k) {
        case PDJ_MARK: case PDJ_INK: rc = pde_lines(v, q, k == PDJ_INK, o); break;
        case PDJ_NOTE: case PDJ_WRITE: rc = pde_place(v, q, k == PDJ_WRITE, o); break;
        case PDJ_EDIT: rc = pde_edit(v, q); break;
        case PDJ_DROP: rc = pde_drop(v, q); break;
        case PDJ_FILL: rc = pde_fill(v, q); break;
        default: rc = pde_pages(v, q, k == PDJ_TURN ? 't' : k == PDJ_REMOVE ? 'r' : k == PDJ_MOVE ? 'm' : 'b'); break;
        }
        if (rc) pde_wrong(v); else pd_pages(v);
    } else if (k == PDJ_UNDO || k == PDJ_REDO) { if (!pde_back(v, k == PDJ_REDO)) rc = vu_fail(q->err, q->errlen, VU_E_NOTFOUND, k == PDJ_REDO ? "nothing was taken back" : "there is nothing to take back"); } else if (k == PDJ_SAVE) rc = pde_save(v, q);
    if (!rc) { pdd_state(v, o); vu_s(o, "}"); }
    return rc;
}
int vcol_pdf(VcolPdf *v, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; if (!v || !out || !ask) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    static const struct { const char *name, *with; } job[PDJ_ALL] = {{"state", " do "}, {"sizes", " do "}, {"page", " do page "}, {"text", " do page "}, {"find", " do find case page "}, {"outline", " do "}, {"fields", " do page "}, {"notes", " do page "}, {"mark", " do page quads kind colour text "}, {"note", " do page x y text colour "}, {"write", " do page x y w h text size colour "},
        {"ink", " do page lines colour width "}, {"edit", " do id text "}, {"drop", " do id "}, {"fill", " do id value "}, {"turn", " do page by "}, {"remove", " do page "}, {"move", " do page to "}, {"blank", " do page "}, {"undo", " do "}, {"redo", " do "}, {"save", " do path backup replace links anyway "}};
    LpOpt q; const uint64_t had = out->n; int k = 0, rc = lp_open(&q, ask, n, " do page find case quads kind colour text x y w h size lines width id value by to path backup replace links anyway ", err, errlen); const char *what = rc ? NULL : lp_text(&q, "do");
    if (!rc && !(rc = q.rc)) {
        while (what && k < PDJ_ALL && strcmp(what, job[k].name)) k++;
        if (!what || k == PDJ_ALL) rc = lp_bad(&q, "do", "state, sizes, page, text, find, outline, fields, notes, mark, note, write, ink, edit, drop, fill, turn, remove, move, blank, undo, redo or save"); else if (!(rc = lp_known(&q, q.x, job[k].with))) rc = pdd_run(v, &q, k, out);
    }
    if (rc) out->n = had;
    lp_close(&q); return rc;
}
