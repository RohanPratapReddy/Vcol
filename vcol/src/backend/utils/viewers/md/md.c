/* md.c: see md.h. Part of vcol.c, which includes it behind utils/cleanup/cleanup.c, porting/tools/logs/logs.c (options) and utils/versioning */
#include "md.h"

/* ================================================================ characters, for all parts */

/* the character at p, n > 0 -> its bytes. A wrong byte is one U+FFFD */
static uint64_t mdv_cp(const uint8_t *p, uint64_t n, uint32_t *c) {
    const uint32_t a = p[0]; const uint64_t l = a < 0x80 ? 1 : a >= 0xC2 && a < 0xE0 ? 2 : a >= 0xE0 && a < 0xF0 ? 3 : a >= 0xF0 && a < 0xF5 ? 4 : 0;
    if (l == 1) { *c = a; return 1; }
    *c = 0xFFFD;
    if (!l || l > n) return 1;
    uint32_t v = a & (0x7Fu >> l);
    for (uint64_t k = 1; k < l; k++) { if ((p[k] & 0xC0) != 0x80) return 1; v = v << 6 | (p[k] & 0x3Fu); }
    if ((l == 3 && (v < 0x800 || (v >= 0xD800 && v < 0xE000))) || (l == 4 && (v < 0x10000 || v > 0x10FFFF))) return 1;
    *c = v; return l;
}
static void mdv_put(WJBuf *o, uint32_t c) {
    uint8_t b[4]; uint64_t n;
    if (c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)) c = 0xFFFD;
    if (c < 0x80) { b[0] = (uint8_t)c; n = 1; }
    else if (c < 0x800) { b[0] = (uint8_t)(0xC0 | c >> 6); b[1] = (uint8_t)(0x80 | (c & 63)); n = 2; }
    else if (c < 0x10000) { b[0] = (uint8_t)(0xE0 | c >> 12); b[1] = (uint8_t)(0x80 | (c >> 6 & 63)); b[2] = (uint8_t)(0x80 | (c & 63)); n = 3; }
    else { b[0] = (uint8_t)(0xF0 | c >> 18); b[1] = (uint8_t)(0x80 | (c >> 12 & 63)); b[2] = (uint8_t)(0x80 | (c >> 6 & 63)); b[3] = (uint8_t)(0x80 | (c & 63)); n = 4; }
    wjb_put(o, b, n);
}
static void mdv_html(WJBuf *o, const uint8_t *p, uint64_t n) {        /* as text, and as the value of an attribute */
    uint64_t from = 0;
    for (uint64_t k = 0; k < n; k++) {
        const char *t = p[k] == '&' ? "&amp;" : p[k] == '<' ? "&lt;" : p[k] == '>' ? "&gt;" : p[k] == '"' ? "&quot;" : p[k] == '\'' ? "&#39;" : NULL;
        if (t) { wjb_put(o, p + from, k - from); vu_s(o, t); from = k + 1; }
    }
    if (from < n) wjb_put(o, p + from, n - from);
}
static int mdv_cols(uint32_t c) {                                     /* places in a terminal */
    if (c < 0x300) return c ? 1 : 0;
    if (c <= 0x36F || (c >= 0x483 && c <= 0x489) || (c >= 0x591 && c <= 0x5BD) || (c >= 0x610 && c <= 0x61A) || (c >= 0x64B && c <= 0x65F) || (c >= 0x6D6 && c <= 0x6DC) || (c >= 0x900 && c <= 0x902) || c == 0x93C || (c >= 0x941 && c <= 0x948) || c == 0x94D || c == 0xE31 || (c >= 0xE34 && c <= 0xE3A) ||
        (c >= 0xE47 && c <= 0xE4E) || (c >= 0x1AB0 && c <= 0x1AFF) || (c >= 0x1DC0 && c <= 0x1DFF) || (c >= 0x200B && c <= 0x200D) || (c >= 0x2060 && c <= 0x2064) || (c >= 0x20D0 && c <= 0x20FF) || (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0xFE20 && c <= 0xFE2F) || c == 0xFEFF || (c >= 0xE0100 && c <= 0xE01EF)) return 0;
    return (c >= 0x1100 && c <= 0x115F) || (c >= 0x2E80 && c <= 0xA4CF && c != 0x303F) || (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE30 && c <= 0xFE6F) || (c >= 0xFF01 && c <= 0xFF60) || (c >= 0xFFE0 && c <= 0xFFE6) || (c >= 0x1F300 && c <= 0x1F64F) || (c >= 0x1F680 && c <= 0x1F6FF) ||
           (c >= 0x1F900 && c <= 0x1FAFF) || (c >= 0x20000 && c <= 0x3FFFD) ? 2 : 1;
}
static uint64_t mdv_wide(const uint8_t *p, uint64_t n) { uint64_t w = 0; for (uint64_t k = 0; k < n;) { uint32_t c = 0; k += mdv_cp(p + k, n - k, &c); w += (uint64_t)mdv_cols(c); } return w; }

#include "viewer/math.c"
#include "viewer/viewer.c"
#include "editor/linear.c"
#include "editor/editor.c"

/* ================================================================ what there is to insert: the groups that Word has. @: something is typed there */

static const struct { const char *group, *name, *tex; } mdn_kind[] = {
    {"fraction", "stacked", "\\frac{@}{@}"}, {"fraction", "slanted", "\\sfrac{@}{@}"}, {"fraction", "in a line", "@/@"}, {"fraction", "small", "\\tfrac{@}{@}"}, {"fraction", "derivative", "\\frac{d@}{d@}"}, {"fraction", "partial derivative", "\\frac{\\partial @}{\\partial @}"},
    {"script", "above", "@^{@}"}, {"script", "below", "@_{@}"}, {"script", "both", "@_{@}^{@}"}, {"script", "before", "{}_{@}^{@}@"},
    {"radical", "square root", "\\sqrt{@}"}, {"radical", "with a degree", "\\sqrt[@]{@}"}, {"radical", "third root", "\\sqrt[3]{@}"},
    {"integral", "integral", "\\int @\\,d@"}, {"integral", "with limits", "\\int_{@}^{@} @\\,d@"}, {"integral", "double", "\\iint_{@} @"}, {"integral", "triple", "\\iiint_{@} @"}, {"integral", "closed curve", "\\oint_{@} @"}, {"integral", "closed surface", "\\oiint_{@} @"},
    {"large operator", "sum", "\\sum_{@}^{@} @"}, {"large operator", "sum over a set", "\\sum_{@} @"}, {"large operator", "product", "\\prod_{@}^{@} @"}, {"large operator", "coproduct", "\\coprod_{@}^{@} @"}, {"large operator", "union", "\\bigcup_{@}^{@} @"}, {"large operator", "intersection", "\\bigcap_{@}^{@} @"},
    {"large operator", "or", "\\bigvee_{@} @"}, {"large operator", "and", "\\bigwedge_{@} @"},
    {"bracket", "round", "\\left( @ \\right)"}, {"bracket", "square", "\\left[ @ \\right]"}, {"bracket", "curly", "\\left\\{ @ \\right\\}"}, {"bracket", "angle", "\\left\\langle @ \\right\\rangle"}, {"bracket", "rounded down", "\\left\\lfloor @ \\right\\rfloor"}, {"bracket", "rounded up", "\\left\\lceil @ \\right\\rceil"},
    {"bracket", "absolute value", "\\left| @ \\right|"}, {"bracket", "norm", "\\left\\| @ \\right\\|"}, {"bracket", "cases", "\\begin{cases} @ & @ \\\\ @ & @ \\end{cases}"}, {"bracket", "binomial", "\\binom{@}{@}"},
    {"function", "sine", "\\sin @"}, {"function", "cosine", "\\cos @"}, {"function", "tangent", "\\tan @"}, {"function", "inverse sine", "\\sin^{-1} @"}, {"function", "hyperbolic sine", "\\sinh @"}, {"function", "exponential", "\\exp @"}, {"function", "with a name of your own", "\\operatorname{@} @"},
    {"accent", "hat", "\\hat{@}"}, {"accent", "bar", "\\bar{@}"}, {"accent", "vector", "\\vec{@}"}, {"accent", "dot", "\\dot{@}"}, {"accent", "two dots", "\\ddot{@}"}, {"accent", "tilde", "\\tilde{@}"}, {"accent", "line above", "\\overline{@}"}, {"accent", "line below", "\\underline{@}"},
    {"accent", "bracket above", "\\overbrace{@}^{@}"}, {"accent", "bracket below", "\\underbrace{@}_{@}"}, {"accent", "box", "\\boxed{@}"},
    {"limit and log", "logarithm", "\\log_{@} @"}, {"limit and log", "natural logarithm", "\\ln @"}, {"limit and log", "limit", "\\lim_{@ \\to @} @"}, {"limit and log", "minimum", "\\min_{@} @"}, {"limit and log", "maximum", "\\max_{@} @"},
    {"operator", "is defined as", "\\coloneqq "}, {"operator", "equal by definition", "\\eqdef "}, {"operator", "text above equals", "\\overset{@}{=}"}, {"operator", "arrow with text", "\\xrightarrow{@}"}, {"operator", "arrow with text above and below", "\\xrightarrow[@]{@}"}, {"operator", "yields both ways", "\\xrightleftharpoons{@}"},
    {"matrix", "2 by 2", "\\begin{matrix} @ & @ \\\\ @ & @ \\end{matrix}"}, {"matrix", "round brackets", "\\begin{pmatrix} @ & @ \\\\ @ & @ \\end{pmatrix}"}, {"matrix", "square brackets", "\\begin{bmatrix} @ & @ \\\\ @ & @ \\end{bmatrix}"}, {"matrix", "determinant", "\\begin{vmatrix} @ & @ \\\\ @ & @ \\end{vmatrix}"},
    {"matrix", "3 by 3", "\\begin{pmatrix} @ & @ & @ \\\\ @ & @ & @ \\\\ @ & @ & @ \\end{pmatrix}"}, {"matrix", "column", "\\begin{pmatrix} @ \\\\ @ \\end{pmatrix}"}, {"matrix", "with dots", "\\begin{pmatrix} @ & \\cdots & @ \\\\ \\vdots & \\ddots & \\vdots \\\\ @ & \\cdots & @ \\end{pmatrix}"},
    {"matrix", "lines aligned", "\\begin{aligned} @ &= @ \\\\ @ &= @ \\end{aligned}"}};
static void mdn_kinds(WJBuf *o) {
    const char *last = "";
    vu_s(o, "[");
    for (size_t k = 0; k < sizeof mdn_kind / sizeof *mdn_kind; k++) {
        WJBuf at = {NULL, 0, 0}; uint32_t n = 0;
        if (strcmp(last, mdn_kind[k].group)) { vu_s(o, k ? "]},{\"group\":" : "{\"group\":"); last = mdn_kind[k].group; vu_q(o, last); vu_s(o, ",\"items\":["); } else vu_s(o, ",");
        vu_s(o, "{\"name\":"); vu_q(o, mdn_kind[k].name); vu_s(o, ",\"tex\":\"");
        for (const char *s = mdn_kind[k].tex; *s; s++) if (*s == '@') vu_f(&at, at.n ? ",%u" : "%u", n); else { if (*s == '\\') vu_s(o, "\\"); wjb_put(o, s, 1); n++; }
        vu_s(o, "\",\"places\":["); if (at.n) wjb_put(o, at.p, at.n); vu_s(o, "]}"); free(at.p);
    }
    vu_s(o, "]}]");
}
static const struct { char key; const char *name; } mdn_group[] = {{'g', "greek"}, {'o', "operators"}, {'r', "relations"}, {'n', "negated"}, {'w', "arrows"}, {'l', "letters"}, {'b', "large"}, {'i', "integrals"}, {'d', "brackets"}, {'y', "geometry"}, {'f', "functions"}, {'x', "dots"}};
static int mdn_signs(LpOpt *q, WJBuf *o) {
    const char *find = lp_text(q, "find"), *group = lp_text(q, "group"); size_t g = 0; int any = 0; const size_t groups = sizeof mdn_group / sizeof *mdn_group;
    while (group && g < groups && strcmp(group, mdn_group[g].name)) g++;
    if (group && g == groups) lp_bad(q, "group", "greek, operators, relations, negated, arrows, letters, large, integrals, brackets, geometry, functions or dots");
    if (q->rc) return q->rc;
    if (find && *find == '\\') find++;
    vu_s(o, "[");
    for (size_t k = 0; k < MDM_SIGNS; k++) {
        const MdmSign *s = &mdm_sign[k]; size_t i = 0;
        if ((group && s->group != mdn_group[g].key) || (find && strncmp(s->name, find, strlen(find)))) continue;
        while (i + 1 < groups && mdn_group[i].key != s->group) i++;
        vu_s(o, any++ ? ",{\"name\":" : "{\"name\":"); vu_q(o, s->name); vu_s(o, ",\"sign\":"); vu_q(o, s->c); vu_s(o, ",\"group\":"); vu_q(o, mdn_group[i].name); vu_s(o, "}");
    }
    vu_s(o, "]"); return VU_OK;
}

/* ================================================================ from outside */

static void mdn_why(const char *why, WJBuf *o) { vu_s(o, ",\"why\":"); if (why) vu_q(o, why); else vu_s(o, "null"); vu_s(o, "}"); }
static int mdn_plain(LpOpt *q, const char *what, VcolNote *v, WJBuf *o) {      /* tree, html, show: of a text, or of an open file */
    MdvDoc d; uint64_t n = 0; const uint8_t *s = v ? v->text : mde_given(q, q->x, "text", &n); const char *title = lp_text(q, "title"); const int colour = lp_flag(q, "colour"); const uint32_t wide = (uint32_t)lp_in(q, q->x, "width", 80, 20, 10000);
    if (v) n = v->n;
    if (!q->rc && !v && !s) lp_bad(q, "text", "there, and no file is open");
    if (q->rc || (q->rc = mdv_read(s, n, &d, q->err, q->errlen))) return q->rc;
    if (!strcmp(what, "tree")) { vu_s(o, "{\"blocks\":"); mdv_json_blocks(&d, 0, o); mdv_json_tail(&d, o); }
    else {
        WJBuf t = {NULL, 0, 0}; const int html = !strcmp(what, "html");
        if (html) mdv_page(&d, title, &t); else mdv_show(&d, wide, colour, &t);
        vu_s(o, html ? "{\"html\":" : "{\"text\":"); wj_quote(t.p ? t.p : (const uint8_t *)"", t.n, 0, o); vu_s(o, "}"); free(t.p);
    }
    mdv_free(&d); return VU_OK;
}
static int mdn_formula(LpOpt *q, int linear, WJBuf *o) {
    uint64_t n; const uint8_t *s = mde_given(q, q->x, linear ? "text" : "tex", &n); const int block = lp_flag(q, "block"); WJBuf t = {NULL, 0, 0};
    if (!q->rc && !s) lp_bad(q, linear ? "text" : "tex", "there");
    if (q->rc) return q->rc;
    if (linear) { const char *why = mdl_tex(s, n, &t); vu_s(o, "{\"tex\":"); wj_quote(t.p ? t.p : (const uint8_t *)"", t.n, 0, o); mdn_why(why, o); }
    else {
        MdmTree m; MdmMacros own; memset(&own, 0, sizeof own); mdm_macros_add(&own, s, n); mdm_macros_done(&own); mdm_read(s, n, &own, &m);
        mdm_flat(&m, m.root, &t); vu_s(o, "{\"ml\":"); mdm_mathml(&m, block, 1, o); vu_s(o, ",\"line\":"); wj_quote(t.p ? t.p : (const uint8_t *)"", t.n, 0, o); mdn_why(m.why, o); mdm_free(&m); mdm_macros_free(&own);
    }
    free(t.p); return VU_OK;
}
static VcolNote *mdn_new(const char *path, int change) { VcolNote *v = (VcolNote *)edit_xcalloc(sizeof *v); v->path = vu_dup(path, strlen(path)); v->change = v->may = change; v->wrong = -1; v->cap = 256; v->text = (uint8_t *)edit_xmalloc(256); return v; }
static int mdn_load(const char *path, int change, const char *as, VcolNote **out, char *err, size_t errlen) {
    V9Stat st, now; uint8_t *p = NULL; uint64_t n = 0; char *real; *out = NULL;
    if (!(real = mde_real(path))) return VU_SYS(path);
    int rc = v9_stat(real, &st) ? VU_SYS(path) : !V9_ISREG(st.st_mode) ? vu_fail(err, errlen, VU_E_ARG, "%s: this is no file", path) : vu_get_file(real, VCOL_NOTE_ROOM, &p, &n, err, errlen);
    if (!rc && v9_stat(real, &now)) rc = VU_SYS(path);
    if (!rc) { const MdeFile a = mde_file(&st), b = mde_file(&now); if (mde_other(&a, &b)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: it was changed while it was read", path); }
    if (rc) { free(p); free(real); return rc; }
    VcolNote *v = mdn_new(real, change != 0); free(v->text); free(real);
    v->text = p; v->n = n; v->cap = n + 1; v->file = mde_file(&st); v->may = change != 0; mde_look(v, as); *out = v; return VU_OK;
}
int vcol_note_open(const char *path, int change, VcolNote **out, char *err, size_t errlen) { VU_ERR; if (!path || !*path || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument"); return mdn_load(path, change, NULL, out, err, errlen); }
int vcol_note_new(const char *path, VcolNote **out, char *err, size_t errlen) {
    VU_ERR; if (!path || !*path || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    V9Stat st; *out = NULL;
    if (!v9_stat(path, &st)) return vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", path);
    if (errno != ENOENT) return VU_SYS(path);
    *out = mdn_new(path, 1); (*out)->fresh = 1; return VU_OK;
}
static void mdn_empty(VcolNote *v) { for (uint64_t k = 0; k < v->nstep; k++) mde_step_free(&v->step[k]); free(v->step); free(v->seen); free(v->text); free(v->path); }
void vcol_note_close(VcolNote *v) { if (v) { mdn_empty(v); free(v); } }
static int mdn_again(VcolNote *v, LpOpt *q) {                         /* the same file in another encoding */
    const char *want = lp_text(q, "as"), *as = want ? hx_name(want) : NULL; VcolNote *w;
    if (q->rc) return q->rc;
    if (!as) return lp_bad(q, "as", "an encoding for whole files");
    if (v->fresh || v->saved != (int64_t)v->done) return vu_fail(q->err, q->errlen, VU_E_CONFLICT, "%s: something in it is not saved yet", v->path);
    const int rc = mdn_load(v->path, v->may, as, &w, q->err, q->errlen);
    if (rc) return rc;
    mdn_empty(v); *v = *w; free(w); return VU_OK;
}
int vcol_note(VcolNote *v, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; if (!out || !ask) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    static const char *const word[] = {"tree", "html", "show", "math", "signs", "kinds", "linear", "state", "text", "change", "undo", "redo", "tick", "save", "beside", "read"};
    static const char *const with[] = {" do text after ", " do text title ", " do text width colour ", " do tex block ", " do find group ", " do ", " do text ", " do ", " do ", " do units changes typed ", " do units ", " do units ", " do line ", " do path backup replace links anyway as ", " do url ", " do as "};
    enum { MDN_TREE, MDN_HTML, MDN_SHOW, MDN_MATH, MDN_SIGNS, MDN_KINDS, MDN_LINEAR, MDN_STATE, MDN_TEXT, MDN_CHANGE, MDN_UNDO, MDN_REDO, MDN_TICK, MDN_SAVE, MDN_BESIDE, MDN_READ, MDN_WORDS };
    LpOpt q; const uint64_t had = out->n; int k = 0, rc = lp_open(&q, ask, n, " do text after title width colour tex block find group units changes typed line path backup replace links anyway url as ", err, errlen); const char *what = rc ? NULL : lp_text(&q, "do");
    if (!rc && !(rc = q.rc)) {
        while (what && k < MDN_WORDS && strcmp(what, word[k])) k++;
        if (!what || k == MDN_WORDS) rc = lp_bad(&q, "do", "tree, html, show, math, signs, kinds, linear, state, text, change, undo, redo, tick, save, beside or read");
        else if (!(rc = lp_known(&q, q.x, with[k]))) {
            if (k >= MDN_STATE && !v) rc = vu_fail(err, errlen, VU_E_ARG, "%s: no file is open", what);
            else if (v && (k <= MDN_SHOW) && lp_get(&q, q.x, "text")) rc = vu_fail(err, errlen, VU_E_ARG, "%s: a text and an open file; one of them", what);
            else switch (k) {
            case MDN_TREE: {
                const int after = lp_flag(&q, "after"); rc = q.rc;
                if (!rc && after && !v) rc = vu_fail(err, errlen, VU_E_ARG, "after: no file is open");
                if (!rc) rc = v ? mde_tree(v, after, out, err, errlen) : mdn_plain(&q, what, NULL, out);
                break;
            }
            case MDN_HTML: case MDN_SHOW: rc = mdn_plain(&q, what, v, out); break;
            case MDN_MATH: case MDN_LINEAR: rc = mdn_formula(&q, k == MDN_LINEAR, out); break;
            case MDN_SIGNS: rc = mdn_signs(&q, out); break;
            case MDN_KINDS: mdn_kinds(out); break;
            case MDN_STATE: mde_state(v, out); break;
            case MDN_TEXT: mde_text(v, out); break;
            case MDN_UNDO: case MDN_REDO: {
                uint64_t at = 0, l = 0; const int bytes = mde_in_bytes(&q);
                if ((rc = q.rc) || (rc = mde_may(v, err, errlen))) break;
                if (!mde_back(v, k == MDN_REDO, &at, &l)) { rc = vu_fail(err, errlen, VU_E_NOTFOUND, k == MDN_REDO ? "nothing was taken back" : "there is nothing to take back"); break; }
                const uint64_t a = mde_unit(v, bytes, at), z = mde_unit(v, bytes, at + l); vu_f(out, "{\"at\":%llu,\"n\":%llu}", VU_U(a), VU_U(z - a)); break;
            }
            case MDN_BESIDE: { uint64_t l; const uint8_t *u = mde_given(&q, q.x, "url", &l); rc = q.rc ? q.rc : !u ? lp_bad(&q, "url", "there") : mde_beside(v, u, l, out, err, errlen); break; }
            default: {                                                /* change, tick, read, save: the answer is the state after it */
                if (k == MDN_TICK) { const int64_t line = lp_in(&q, q.x, "line", 0, 1, UINT32_MAX); rc = q.rc ? q.rc : mde_tick(v, (uint32_t)line, err, errlen); } else rc = k == MDN_SAVE ? mde_save(v, &q) : k == MDN_READ ? mdn_again(v, &q) : mde_change(v, &q);
                if (!rc) mde_state(v, out);
            }
            }
        }
    }
    if (rc) out->n = had;                                             /* no half answers */
    lp_close(&q); return rc;
}
