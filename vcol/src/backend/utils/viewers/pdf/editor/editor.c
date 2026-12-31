/* editor.c: the simple changes: marks, notes, letters and lines on a page, fields, and the order of the pages. Part of vcol.c, through ../pdf.c. The text that a page has cannot be edited: for that there are other programs, see ../../linker.c
 *
 * A changed object is a new value in the place of the old one; both stay in memory, so taking back is putting back. Saved is the old file, byte by byte, and behind it the changed objects with a table of their own. */

static int pde_may(const VcolPdf *v, char *err, size_t errlen) { return !v->change ? vu_fail(err, errlen, VU_E_PERM, "%s: it was opened only to look at it", v->path) : v->why ? vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: %s", v->path, v->why) : VU_OK; }
static int64_t pde_new(VcolPdf *v) { const int64_t no = v->nobj; return pd_room(v, no) ? 0 : no; }
static void pde_put(VcolPdf *v, int64_t no, const PdV *x) {
    (void)pd_obj(v, no); PdObj *o = &v->obj[no]; if (v->nstep == v->cstep) { v->cstep = v->cstep ? 2 * v->cstep : 64; v->step = (PdStep *)edit_xrealloc(v->step, v->cstep * sizeof *v->step); }
    v->step[v->nstep++] = (PdStep){no, o->v, x, v->group}; v->done = v->nstep; o->v = x;
}
static void pde_begin(VcolPdf *v) { if (v->saved > (int64_t)v->done) v->saved = -1; v->nstep = v->done; v->group++; }
static int pde_back(VcolPdf *v, int again) {
    if (again ? v->done == v->nstep : !v->done) return 0;
    const uint32_t g = v->step[again ? v->done : v->done - 1].group;
    if (again) while (v->done < v->nstep && v->step[v->done].group == g) { v->obj[v->step[v->done].no].v = v->step[v->done].now; v->done++; } else while (v->done && v->step[v->done - 1].group == g) { v->done--; v->obj[v->step[v->done].no].v = v->step[v->done].old; }
    pd_pages(v); return 1;
}
static void pde_wrong(VcolPdf *v) { while (v->done && v->step[v->done - 1].group == v->group) { v->done--; v->obj[v->step[v->done].no].v = v->step[v->done].old; } v->nstep = v->done; pd_pages(v); }      /* half of it was done */

/* ---------------------------------------------------------------- values */
static void pde_string(const uint8_t *p, uint64_t n, WJBuf *o) {      /* UTF-8 -> a text of PDF */
    int plain = 1; for (uint64_t k = 0; k < n; k++) plain &= p[k] >= 32 && p[k] < 127;
    if (plain) { vu_s(o, "("); for (uint64_t k = 0; k < n; k++) { if (strchr("()\\", p[k])) vu_s(o, "\\"); wjb_put(o, p + k, 1); } vu_s(o, ")"); return; }
    vu_s(o, "<FEFF"); for (uint64_t k = 0; k < n;) { uint32_t c = 0; k += mdv_cp(p + k, n - k, &c); if (c > 0xFFFF) vu_f(o, "%04X%04X", 0xD800 + ((c - 0x10000) >> 10), 0xDC00 + ((c - 0x10000) & 1023)); else vu_f(o, "%04X", c); }
    vu_s(o, ">");
}
static void pde_write(const PdV *x, WJBuf *o) {
    char t[64];
    switch (x->kind) {
    case PD_BOOL: vu_s(o, x->i ? "true" : "false"); break;
    case PD_INT: vu_f(o, "%lld", (long long)x->i); break;
    case PD_REAL: { snprintf(t, sizeof t, "%.8f", x->f > 1e15 || x->f < -1e15 || !isfinite(x->f) ? 0.0 : x->f); size_t n = strlen(t); while (t[n - 1] == '0') n--; if (t[n - 1] == '.') n--; wjb_put(o, t, n); break; }
    case PD_STR: { int odd = 0; for (uint32_t k = 0; k < x->n; k++) odd += x->s[k] < 32 || x->s[k] > 126; if (odd > (int)(x->n / 8)) { vu_s(o, "<"); hx_hex(x->s, x->n, "", "", 0, o); vu_s(o, ">"); break; } vu_s(o, "("); for (uint32_t k = 0; k < x->n; k++) { if (x->s[k] < 32 || x->s[k] > 126) { vu_f(o, "\\%03o", x->s[k]); continue; } if (strchr("()\\", x->s[k])) vu_s(o, "\\"); wjb_put(o, x->s + k, 1); } vu_s(o, ")"); break; }
    case PD_NAME: vu_s(o, "/"); for (uint32_t k = 0; k < x->n; k++) if (x->s[k] <= 32 || x->s[k] > 126 || x->s[k] == '#' || pdl_apart(x->s[k])) vu_f(o, "#%02X", x->s[k]); else wjb_put(o, x->s + k, 1); break;
    case PD_ARR: vu_s(o, "["); for (uint32_t k = 0; k < x->n; k++) { if (k) vu_s(o, " "); pde_write(&x->a[k], o); } vu_s(o, "]"); break;
    case PD_DICT: case PD_STREAM: vu_s(o, "<<"); for (uint32_t k = 0; k < x->n; k++) { if (x->kind == PD_STREAM && pd_is(&x->a[2 * k], "Length")) continue; pde_write(&x->a[2 * k], o); vu_s(o, " "); pde_write(&x->a[2 * k + 1], o); } if (x->kind == PD_STREAM) vu_f(o, "/Length %llu", VU_U(x->len)); vu_s(o, ">>"); if (x->kind == PD_STREAM) { vu_s(o, "\nstream\n"); if (x->len) wjb_put(o, x->s, x->len); vu_s(o, "\nendstream"); } break;
    case PD_REF: vu_f(o, "%lld %u R", (long long)x->i, x->gen); break;
    default: vu_s(o, "null"); break;
    }
}
static PdV *pde_parse(VcolPdf *v, WJBuf *t) { const uint8_t *p = pdm_copy(&v->mem, t->p, t->n); PdLex l = {p, t->n, 0, &v->mem, 1, 0}; PdV *x = (PdV *)pdm(&v->mem, sizeof *x); pdl_value(&l, x); free(t->p); memset(t, 0, sizeof *t); return x; }      /* what was just written here */
static PdV *pde_stream(VcolPdf *v, WJBuf *dict, WJBuf *body) { PdV *x = pde_parse(v, dict); x->kind = PD_STREAM; x->own = 1; x->s = pdm_copy(&v->mem, body->p, body->n); x->len = body->n; free(body->p); memset(body, 0, sizeof *body); return x; }
static PdV pde_ref(const VcolPdf *v, int64_t no) { PdV r; memset(&r, 0, sizeof r); r.kind = PD_REF; r.i = no; r.gen = v->obj[no].kind == 1 ? v->obj[no].gen : 0; return r; }
static PdV pde_int(int64_t i) { PdV r; memset(&r, 0, sizeof r); r.kind = PD_INT; r.i = i; r.f = (double)i; return r; }
static const PdV *pde_with(VcolPdf *v, const PdV *d, const char *key, const PdV *val) {      /* the same dictionary with another value; val NULL: without */
    PdV *x = (PdV *)pdm(&v->mem, sizeof *x); *x = *d; if (!pd_dict(d)) { memset(x, 0, sizeof *x); x->kind = PD_DICT; }
    x->a = (PdV *)pdm(&v->mem, (2 * (size_t)x->n + 2) * sizeof *x); uint32_t n = 0; for (uint32_t k = 0; k < x->n; k++) if (!pd_is(&d->a[2 * k], key)) { x->a[2 * n] = d->a[2 * k]; x->a[2 * n + 1] = d->a[2 * k + 1]; n++; }
    if (val && val->kind != PD_NULL) { memset(&x->a[2 * n], 0, sizeof *x); x->a[2 * n].kind = PD_NAME; x->a[2 * n].n = (uint32_t)strlen(key); x->a[2 * n].s = pdm_copy(&v->mem, key, strlen(key)); x->a[2 * n + 1] = *val; n++; }
    x->n = n; return x;
}
static const PdV *pde_list(VcolPdf *v, const PdV *a, int64_t drop, int64_t near, int after, int64_t add) {      /* references: without `drop`, with `add` beside `near` (0: at the end) */
    PdV *x = (PdV *)pdm(&v->mem, sizeof *x); x->kind = PD_ARR; const uint32_t m = a->kind == PD_ARR ? a->n : 0; x->a = (PdV *)pdm(&v->mem, ((size_t)m + 2) * sizeof *x); int gone = 0, put = !add;
    for (uint32_t k = 0; k < m; k++) {
        const int here = !put && near && a->a[k].kind == PD_REF && a->a[k].i == near; if (here && !after) { x->a[x->n++] = pde_ref(v, add); put = 1; }
        if (drop && !gone && a->a[k].kind == PD_REF && a->a[k].i == drop) gone = 1; else x->a[x->n++] = a->a[k];
        if (here && after) { x->a[x->n++] = pde_ref(v, add); put = 1; }
    }
    if (!put) x->a[x->n++] = pde_ref(v, add);
    return x;
}
static void pde_when(WJBuf *o) { const time_t t = time(NULL); struct tm g; memset(&g, 0, sizeof g);
#ifdef _WIN32
    gmtime_s(&g, &t);
#else
    gmtime_r(&t, &g);
#endif
    char s[40]; strftime(s, sizeof s, "(D:%Y%m%d%H%M%SZ)", &g); vu_s(o, s);
}

/* ---------------------------------------------------------------- what is put on a page */
static void pde_annots(VcolPdf *v, const PdPage *p, int64_t drop, int64_t add) {
    const PdV *raw = pd_raw(p->d, "Annots"), *a = pde_list(v, pd_see(v, raw), drop, 0, 0, add); if (raw->kind == PD_REF) pde_put(v, raw->i, a); else pde_put(v, p->no, pde_with(v, p->d, "Annots", a));
}
/* letters that the encoding of Windows has -> their codes; the place of the first one that it has not, or UINT64_MAX */
static uint64_t pde_codes(const uint8_t *p, uint64_t n, WJBuf *o) {
    for (uint64_t k = 0; k < n;) { uint32_t c = 0; const uint64_t at = k; k += mdv_cp(p + k, n - k, &c); uint8_t b = 0; if (c == '\t') c = ' '; if (c == '\n' || (c >= 32 && c < 127) || (c >= 160 && c < 256)) b = (uint8_t)c; else if (c == '\r') continue; else for (int i = 0; i < 32; i++) if (pdt_win[i] == c && (c != 0x2022 || i == 21)) b = (uint8_t)(128 + i); if (!b) return at; wjb_put(o, &b, 1); }
    return UINT64_MAX;
}
static double pde_wide(const uint8_t *p, uint64_t n, double size) { static const PdFont sans; double w = 0; for (uint64_t k = 0; k < n; k++) w += pdw_usual(&sans, pdn_win(p[k])); return w * size / 1000; }
/* codes -> the letters of an appearance in a box w x h, broken between words. where: 0 left, 1 middle, 2 right. one: a single line, in the middle of the height */
static void pde_letters(const uint8_t *p, uint64_t n, double w, double h, double size, int where, int one, const char *colour, WJBuf *o) {
    double y = one ? (h - size) / 2 + 0.22 * size : h - 2 - 0.8 * size; vu_s(o, "/Tx BMC q BT "); vu_s(o, colour); vu_f(o, " /Helv %.4g Tf", size);
    for (uint64_t k = 0; k <= n;) {
        uint64_t e = k, last = 0; while (e < n && p[e] != '\n') { if (!one && e > k && pde_wide(p + k, e + 1 - k, size) > w - 4) break; if (p[e] == ' ') last = e; e++; }
        uint64_t next = e + 1; if (e < n && p[e] != '\n') { if (last > k) { e = last; next = last + 1; } else next = e; }      /* a word that is wider than the box is cut */
        const double wide = pde_wide(p + k, e - k, size), x = where == 1 ? (w - wide) / 2 : where == 2 ? w - 2 - wide : 2; vu_f(o, " 1 0 0 1 %.4f %.4f Tm <", x, y); hx_hex(p + k, e - k, "", "", 0, o); vu_s(o, "> Tj"); y -= 1.2 * size; k = next; if (one || y < -size) break;
    }
    vu_s(o, " ET Q EMC");
}
#define PDE_HELV "/Resources<</Font<</Helv<</Type/Font/Subtype/Type1/BaseFont/Helvetica/Encoding/WinAnsiEncoding>>>>>>"
static void pde_form(int turn, double w, double h, WJBuf *o) {        /* a drawing that stands upright also on a turned page */
    static const char *const m[] = {"1 0 0 1 0 0", "0 1 -1 0 0 0", "-1 0 0 -1 0 0", "0 -1 1 0 0 0"}; vu_f(o, "<</Type/XObject/Subtype/Form/BBox[0 0 %.4f %.4f]/Matrix[%s]", w, h, m[turn & 3]);
}
static int pde_colour(LpOpt *q, const char *none, double c[3]) {
    const char *s = lp_text(q, "colour"); if (!s) s = none;
    if (*s == '#') s++;
    int ok = strlen(s) == 6; for (int k = 0; ok && k < 6; k++) ok = hx_digit((uint8_t)s[k]) >= 0;
    if (!ok) return lp_bad(q, "colour", "a colour like FFCC00");
    for (int k = 0; k < 3; k++) c[k] = (hx_digit((uint8_t)s[2 * k]) * 16 + hx_digit((uint8_t)s[2 * k + 1])) / 255.0;
    return q->rc;
}
static double pde_number(LpOpt *q, const char *key, double none, double least, double most) {
    const WJNode *b = lp_get(q, q->x, key); if (!b) { if (isnan(none)) lp_bad(q, key, "a number"); return none; }
    const double x = b->t == WJ_INT ? (double)b->v.i : b->t == WJ_FLOAT ? b->v.f : NAN; if (!(x >= least && x <= most)) { lp_bad(q, key, "a number in its range"); return 0; } return x;
}
static double *pde_points(LpOpt *q, const char *key, uint32_t least, uint32_t step, uint32_t **ends, uint32_t *lists) {      /* [[x,y,..],..] */
    const int64_t x = ov_get(&q->d, q->x, key); double *o = NULL; uint32_t n = 0, cap = 0; const uint32_t m = x >= 0 && q->d.node[x].t == WJ_ARR ? q->d.node[x].n : 0; *ends = NULL; *lists = 0; if (!m) { lp_bad(q, key, "a list of lists of numbers"); return NULL; }
    *ends = (uint32_t *)edit_xmalloc((size_t)m * sizeof **ends); uint64_t at = (uint64_t)x + 1;
    for (uint32_t k = 0; k < m && !q->rc; k++, at = wj_next(&q->d, at)) {
        const WJNode *a = &q->d.node[at]; uint64_t i = at + 1; if (a->t != WJ_ARR || a->n < least || a->n % step || n + a->n > 1000000) { lp_bad(q, key, "a list of lists of numbers"); break; }
        for (uint32_t j = 0; j < a->n; j++, i = wj_next(&q->d, i)) { const WJNode *b = &q->d.node[i]; const double f = b->t == WJ_INT ? (double)b->v.i : b->t == WJ_FLOAT ? b->v.f : NAN; if (!(fabs(f) < 1e6)) { lp_bad(q, key, "a list of lists of numbers"); break; } if (n == cap) { cap = cap ? 2 * cap : 256; o = (double *)edit_xrealloc(o, cap * sizeof *o); } o[n++] = f; }
        (*ends)[(*lists)++] = n;
    }
    if (q->rc) { free(o); free(*ends); *ends = NULL; return NULL; }
    return o;
}
static const PdPage *pde_page(VcolPdf *v, LpOpt *q) { const int64_t n = lp_in(q, q->x, "page", 0, 1, v->npage); if (!q->rc && !n) lp_bad(q, "page", "a page of this file"); if (q->rc) return NULL; if (!v->page[n - 1].no) { q->rc = vu_fail(q->err, q->errlen, VU_E_UNSUPPORTED, "page %lld is written in a way that cannot be changed here", (long long)n); return NULL; } return &v->page[n - 1]; }
static void pde_head(VcolPdf *v, const PdPage *p, const char *kind, const double r[4], const double c[3], const uint8_t *text, uint64_t n, int64_t look, int64_t no, WJBuf *o) {      /* the beginning of a note; its last >> is still to come */
    vu_f(o, "<</Type/Annot/Subtype/%s/F 4/P %lld %u R/Rect[%.4f %.4f %.4f %.4f]", kind, (long long)p->no, v->obj[p->no].gen, r[0], r[1], r[2], r[3]); vu_f(o, "/C[%.4g %.4g %.4g]/AP<</N %lld 0 R>>/NM(vcol-%lld-%llx)/M", c[0], c[1], c[2], (long long)look, (long long)no, (unsigned long long)time(NULL)); pde_when(o);
    vu_s(o, "/Contents"); pde_string(text ? text : (const uint8_t *)"", n, o);
}
static int pde_two(VcolPdf *v, LpOpt *q, int64_t *no, int64_t *look) { *no = pde_new(v); *look = pde_new(v); return *no && *look ? VU_OK : (q->rc = vu_fail(q->err, q->errlen, VU_E_LIMIT, "there are too many objects in this file")); }
static void pde_bounds(const double *p, uint32_t n, double by, double r[4]) { r[0] = r[1] = 1e30; r[2] = r[3] = -1e30; for (uint32_t k = 0; k + 1 < n; k += 2) { r[0] = fmin(r[0], p[k] - by); r[2] = fmax(r[2], p[k] + by); r[1] = fmin(r[1], p[k + 1] - by); r[3] = fmax(r[3], p[k + 1] + by); } }
static int pde_lines(VcolPdf *v, LpOpt *q, int ink, WJBuf *said) {    /* mark, ink */
    const PdPage *p = pde_page(v, q); const char *kind = ink ? NULL : lp_text(q, "kind"); double c[3], m[6], back[6], w, h, r[4]; uint32_t *ends = NULL, lists = 0; int64_t no, look; uint64_t nt = 0; const uint8_t *text = ink ? NULL : mde_given(q, q->x, "text", &nt); const double thick = ink ? pde_number(q, "width", 2, 0.1, 100) : 0; if (!p || q->rc) return q->rc;
    const int how = !kind || !strcmp(kind, "highlight") ? 0 : !strcmp(kind, "underline") ? 1 : !strcmp(kind, "strike") ? 2 : -1; if (how < 0) return lp_bad(q, "kind", "highlight, underline or strike");
    if (pde_colour(q, ink ? "2040C0" : how ? "D02020" : "FFE066", c)) return q->rc;
    double *a = pde_points(q, ink ? "lines" : "quads", ink ? 4 : 8, ink ? 2 : 8, &ends, &lists); if (!a) return q->rc;
    pd_view(p, m, &w, &h); if (pdx_inverse(m, back) || pde_two(v, q, &no, &look)) { free(a); free(ends); return q->rc ? q->rc : vu_fail(q->err, q->errlen, VU_E_DATA, "this page has no size"); }
    const uint32_t n = ends[lists - 1]; for (uint32_t k = 0; k + 1 < n; k += 2) pdx_at(back, a[k], a[k + 1], &a[k], &a[k + 1]);
    pde_bounds(a, n, ink ? thick : 1, r); WJBuf t = {NULL, 0, 0}, d = {NULL, 0, 0};
    if (ink) { vu_f(&t, "%.4g %.4g %.4g RG %.4g w 1 J 1 j", c[0], c[1], c[2], thick); for (uint32_t k = 0, i = 0; k < lists; k++) for (int first = 1; i < ends[k]; i += 2, first = 0) { vu_f(&t, first ? " %.4f %.4f m" : " %.4f %.4f l", a[i], a[i + 1]); if (i + 2 == ends[k]) vu_s(&t, " S"); } }
    else {
        vu_f(&t, how ? "%.4g %.4g %.4g RG" : "/G gs %.4g %.4g %.4g rg", c[0], c[1], c[2]);
        for (uint32_t k = 0; k < n; k += 8) {
            const double *z = a + k; if (!how) { vu_f(&t, " %.4f %.4f m %.4f %.4f l", z[0], z[1], z[2], z[3]); vu_f(&t, " %.4f %.4f l %.4f %.4f l f", z[6], z[7], z[4], z[5]); continue; }
            const double e = how == 1 ? 0.12 : 0.42, high = hypot(z[0] - z[4], z[1] - z[5]); vu_f(&t, " %.4g w %.4f %.4f m", fmax(0.5, high * 0.06), z[4] + e * (z[0] - z[4]), z[5] + e * (z[1] - z[5])); vu_f(&t, " %.4f %.4f l S", z[6] + e * (z[2] - z[6]), z[7] + e * (z[3] - z[7]));
        }
    }
    vu_f(&d, "<</Type/XObject/Subtype/Form/BBox[%.4f %.4f %.4f %.4f]", r[0], r[1], r[2], r[3]); vu_s(&d, how || ink ? "/Resources<<>>>>" : "/Group<</S/Transparency>>/Resources<</ExtGState<</G<</BM/Multiply>>>>>>>>"); pde_put(v, look, pde_stream(v, &d, &t));
    static const char *const name[] = {"Highlight", "Underline", "StrikeOut"}; pde_head(v, p, ink ? "Ink" : name[how], r, c, text, nt, look, no, &d);
    if (ink) { vu_f(&d, "/BS<</W %.4g>>/InkList[", thick); for (uint32_t k = 0, i = 0; k < lists; k++) { vu_s(&d, "["); for (; i < ends[k]; i++) pdq_num(&d, a[i], 4); vu_s(&d, "]"); } vu_s(&d, "]>>"); } else { vu_s(&d, "/QuadPoints["); for (uint32_t k = 0; k < n; k++) pdq_num(&d, a[k], 4); vu_s(&d, "]>>"); }
    pde_put(v, no, pde_parse(v, &d)); pde_annots(v, p, 0, no); free(a); free(ends); vu_f(said, "\"id\":%lld,", (long long)no); return VU_OK;
}
static int pde_look_text(VcolPdf *v, LpOpt *q, int64_t look, int turn, double w, double h, double size, const char *colour, const uint8_t *text, uint64_t n) {      /* of letters on the page */
    WJBuf code = {NULL, 0, 0}, t = {NULL, 0, 0}, d = {NULL, 0, 0}; const uint64_t bad = pde_codes(text, n, &code); if (bad != UINT64_MAX) { free(code.p); return q->rc = vu_fail(q->err, q->errlen, VU_E_UNSUPPORTED, "text: the letter at byte %llu is none of the western languages. 'note' takes every letter", VU_U(bad)); }
    pde_letters(code.p ? code.p : (const uint8_t *)"", code.n, w, h, size, 0, 0, colour, &t); pde_form(turn, w, h, &d); vu_s(&d, PDE_HELV ">>"); pde_put(v, look, pde_stream(v, &d, &t)); free(code.p); return VU_OK;
}
static int pde_place(VcolPdf *v, LpOpt *q, int letters, WJBuf *said) {      /* note, write */
    const PdPage *p = pde_page(v, q); double c[3], m[6], back[6], pw, ph; const double x = pde_number(q, "x", NAN, -1e5, 1e5), y = pde_number(q, "y", NAN, -1e5, 1e5), w = letters ? pde_number(q, "w", 200, 4, 1e5) : 20, h = letters ? pde_number(q, "h", 40, 4, 1e5) : 20, size = letters ? pde_number(q, "size", 12, 2, 1000) : 0; uint64_t n = 0; const uint8_t *text = mde_given(q, q->x, "text", &n); int64_t no, look; char colour[80];
    if (!p || q->rc || pde_colour(q, letters ? "000000" : "FFD54A", c)) return q->rc;
    if (!n) return lp_bad(q, "text", "a text");
    pd_view(p, m, &pw, &ph); if (pdx_inverse(m, back)) return vu_fail(q->err, q->errlen, VU_E_DATA, "this page has no size");
    if (pde_two(v, q, &no, &look)) return q->rc;
    double r[4] = {x, y, x + w, y + h}, z[4]; pdx_at(back, r[0], r[1], &z[0], &z[1]); pdx_at(back, r[2], r[3], &z[2], &z[3]); r[0] = fmin(z[0], z[2]); r[1] = fmin(z[1], z[3]); r[2] = fmax(z[0], z[2]); r[3] = fmax(z[1], z[3]); const double unit = p->unit; WJBuf d = {NULL, 0, 0};
    if (letters) { snprintf(colour, sizeof colour, "%.4g %.4g %.4g rg", c[0], c[1], c[2]); if (pde_look_text(v, q, look, p->turn, w / unit, h / unit, size / unit, colour, text, n)) return q->rc; pde_head(v, p, "FreeText", r, c, text, n, look, no, &d); vu_f(&d, "/DA(/Helv %.4g Tf %s)/BS<</W 0>>/IT/FreeTextTypeWriter>>", size / unit, colour); }
    else { WJBuf t = {NULL, 0, 0}; vu_f(&t, "%.4g %.4g %.4g rg 0.3 G 1 w 1 3 18 16 re B 0.3 g", c[0], c[1], c[2]); vu_s(&t, " 5 14 10 1 re 5 10.5 10 1 re 5 7 6 1 re f"); pde_form(p->turn, 20, 20, &d); vu_s(&d, "/Resources<<>>>>"); pde_put(v, look, pde_stream(v, &d, &t)); pde_head(v, p, "Text", r, c, text, n, look, no, &d); vu_s(&d, "/Name/Note>>"); }
    pde_put(v, no, pde_parse(v, &d)); pde_annots(v, p, 0, no); vu_f(said, "\"id\":%lld,", (long long)no); return VU_OK;
}
static const PdV *pde_find(VcolPdf *v, LpOpt *q, int widget, const PdPage **page) {      /* the one that id names; page: where it is */
    const int64_t id = lp_in(q, q->x, "id", 0, 1, INT64_MAX); if (q->rc) return NULL;
    for (uint32_t p = 0; id && p < v->npage; p++) { const PdV *a = pd_get(v, v->page[p].d, "Annots"); for (uint32_t k = 0; a->kind == PD_ARR && k < a->n; k++) if (a->a[k].kind == PD_REF && a->a[k].i == id) { const PdV *x = pd_at(v, a, k), *t = pd_get(v, x, "Subtype"); if (!pd_dict(x) || pd_is(t, "Widget") != widget || pd_is(t, "Link") || pd_is(t, "Popup")) break; *page = &v->page[p]; return x; } }
    lp_bad(q, "id", widget ? "a field of this file" : "a note of this file"); return NULL;
}
static int pde_edit(VcolPdf *v, LpOpt *q) {
    const PdPage *p; const int64_t id = lp_in(q, q->x, "id", 0, 1, INT64_MAX); uint64_t n = 0; const uint8_t *text = mde_given(q, q->x, "text", &n); const PdV *an = pde_find(v, q, 0, &p); WJBuf t = {NULL, 0, 0}; if (!an) return q->rc;
    if (!text) return lp_bad(q, "text", "a text");
    pde_string(text, n, &t); const PdV *now = pde_with(v, an, "Contents", pde_parse(v, &t)); pde_when(&t); now = pde_with(v, now, "M", pde_parse(v, &t)); now = pde_with(v, now, "RC", NULL);
    if (pd_is(pd_get(v, an, "Subtype"), "FreeText")) {                /* here the text is what is seen */
        const PdV *da = pd_get(v, an, "DA"); double r[4] = {0, 0, 0, 0}, size = 12, f[4] = {0}; char colour[80] = "0 g"; PdLex l = {da->s, da->kind == PD_STR ? da->n : 0, 0, &v->mem, 0, 0}; PdV w; int k = 0;
        while (pdl_value(&l, &w)) { if (w.kind == PD_INT || w.kind == PD_REAL) { if (k == 4) { memmove(f, f + 1, 3 * sizeof *f); k = 3; } f[k++] = w.f; continue; } if (pd_is(&w, "Tf") && k) size = f[k - 1]; else if (pd_is(&w, "rg") && k >= 3) snprintf(colour, sizeof colour, "%.4g %.4g %.4g rg", f[k - 3], f[k - 2], f[k - 1]); else if (pd_is(&w, "g") && k) snprintf(colour, sizeof colour, "%.4g g", f[k - 1]); k = 0; }
        if (!(size >= 1 && size < 1000)) size = 12;
        pd_nums(v, pd_get(v, an, "Rect"), r, 4); double wide = fabs(r[2] - r[0]), high = fabs(r[3] - r[1]); if (p->turn & 1) { const double x = wide; wide = high; high = x; }
        const int64_t look = pde_new(v); if (!look) return vu_fail(q->err, q->errlen, VU_E_LIMIT, "there are too many objects in this file");
        if (pde_look_text(v, q, look, p->turn, wide, high, size, colour, text, n)) return q->rc;
        vu_f(&t, "<</N %lld 0 R>>", (long long)look); now = pde_with(v, now, "AP", pde_parse(v, &t));
    }
    pde_put(v, id, now); return VU_OK;
}
static int pde_drop(VcolPdf *v, LpOpt *q) {
    const PdPage *p; const int64_t id = lp_in(q, q->x, "id", 0, 1, INT64_MAX); const PdV *an = pde_find(v, q, 0, &p); if (!an) return q->rc;
    if (!p->no) return vu_fail(q->err, q->errlen, VU_E_UNSUPPORTED, "this page is written in a way that cannot be changed here");
    const uint32_t at = (uint32_t)(p - v->page); const PdV *pop = pd_raw(an, "Popup"); pde_annots(v, p, id, 0); if (pop->kind == PD_REF) { pd_pages(v); if (at < v->npage) pde_annots(v, &v->page[at], pop->i, 0); } return VU_OK;      /* and the window that belongs to it */
}

/* ---------------------------------------------------------------- fields */
static int pde_fill(VcolPdf *v, LpOpt *q) {
    const PdPage *p; const int64_t id = lp_in(q, q->x, "id", 0, 1, INT64_MAX); const PdV *an = pde_find(v, q, 1, &p); const WJNode *val = lp_get(q, q->x, "value"); int64_t ff, top = id; WJBuf t = {NULL, 0, 0}; if (!an) return q->rc;
    const char *kind = pdj_kind(v, an, &ff); const PdV *root = pd_get(v, v->trailer, "Root"), *rawform = pd_raw(root, "AcroForm"), *form = pd_see(v, rawform), *d = an; if (!val || !kind) return lp_bad(q, "value", "a value for this field");
    if (pd_get(v, form, "XFA")->kind != PD_NULL) return vu_fail(q->err, q->errlen, VU_E_UNSUPPORTED, "this form is of the kind XFA, which has its values in a second place as well: another program has to fill it");
    if (ff & 1) return vu_fail(q->err, q->errlen, VU_E_PERM, "this field may only be read");
    if (*kind == 's' || *kind == 'b') return vu_fail(q->err, q->errlen, VU_E_UNSUPPORTED, *kind == 's' ? "signing is not possible here" : "a button has no value");
    for (int k = 0; k < 30 && pd_raw(d, "T")->kind == PD_NULL && pd_raw(d, "Parent")->kind == PD_REF; k++) { top = pd_raw(d, "Parent")->i; d = pd_obj(v, top); }      /* the field itself; an is one of the places where it is shown */
    const PdV *kids = pd_get(v, d, "Kids"); const int alone = top == id || kids->kind != PD_ARR;
    if (*kind == 'r' || !strcmp(kind, "check")) {
        if (val->t != WJ_TRUE && val->t != WJ_FALSE) return lp_bad(q, "value", "true or false");
        const PdV *on = pdj_on(v, an); if (on->kind != PD_NAME) return vu_fail(q->err, q->errlen, VU_E_UNSUPPORTED, "this field does not say how it looks when it is ticked");
        if (val->t == WJ_FALSE && *kind == 'r' && ff & 0x4000) return vu_fail(q->err, q->errlen, VU_E_ARG, "one of these must be chosen: tick another one");
        PdV off; memset(&off, 0, sizeof off); off.kind = PD_NAME; off.s = (const uint8_t *)"Off"; off.n = 3; const PdV *now = val->t == WJ_TRUE ? on : &off;
        if (alone) { pde_put(v, id, pde_with(v, pde_with(v, an, "V", now), "AS", now)); return VU_OK; }
        pde_put(v, top, pde_with(v, d, "V", now));
        for (uint32_t k = 0; k < kids->n; k++) { const PdV *one = pd_at(v, kids, k), *its = pdj_on(v, one); if (kids->a[k].kind != PD_REF || !pd_dict(one)) continue; const int same = val->t == WJ_TRUE && its->kind == PD_NAME && its->n == on->n && !memcmp(its->s, on->s, on->n) && (*kind != 'r' || ff & 0x2000000 || kids->a[k].i == id); pde_put(v, kids->a[k].i, pde_with(v, one, "AS", same ? on : &off)); }
        return VU_OK;
    }
    uint64_t n = 0; const uint8_t *s = mde_given(q, q->x, "value", &n), *shown = s; uint64_t ns = n; const int choice = *kind == 'c'; WJBuf label = {NULL, 0, 0}; if (!s || q->rc) return q->rc ? q->rc : lp_bad(q, "value", "a text");
    if (choice) {
        const PdV *opt = pdj_up(v, an, "Opt"); int fits = 0;
        for (uint32_t k = 0; opt->kind == PD_ARR && k < opt->n && !fits; k++) { const PdV *x = pd_at(v, opt, k); WJBuf a = {NULL, 0, 0}; pd_text(x->kind == PD_ARR ? pd_at(v, x, 0) : x, &a); if (a.n == n && (!n || !memcmp(a.p, s, (size_t)n))) { fits = 1; pd_text(x->kind == PD_ARR ? pd_at(v, x, 1) : x, &label); shown = label.p ? label.p : (const uint8_t *)""; ns = label.n; } free(a.p); }
        if (!fits && !(ff & 0x20000 && ff & 0x40000)) { free(label.p); return lp_bad(q, "value", "one of the options of this field"); }
    } else { const int64_t most = pd_int(pdj_up(v, an, "MaxLen"), 0); int64_t have = 0; for (uint64_t k = 0; k < n; have++) { uint32_t c = 0; k += mdv_cp(s + k, n - k, &c); } if (most > 0 && have > most) return vu_fail(q->err, q->errlen, VU_E_ARG, "this field takes at most %lld letters", (long long)most); if (!(ff & 0x1000) && memchr(s, '\n', (size_t)n)) return vu_fail(q->err, q->errlen, VU_E_ARG, "this field has only one line"); }
    pde_string(s, n, &t); const PdV *now = pde_with(v, pde_with(v, pde_with(v, d, "V", pde_parse(v, &t)), "RV", NULL), "I", NULL); pde_put(v, top, now);
    WJBuf code = {NULL, 0, 0}; const int drawn = pde_codes(shown, ns, &code) == UINT64_MAX && !(choice && !(ff & 0x20000)) && !(ff & 0x1000000); if (ff & 0x2000 && !choice) for (uint64_t k = 0; k < code.n; k++) code.p[k] = '*';
    for (uint32_t k = 0; drawn && k < (alone ? 1 : kids->n); k++) {
        const int64_t no = alone ? id : kids->a[k].kind == PD_REF ? kids->a[k].i : 0; const PdV *w = no ? pd_obj(v, no) : &pd_none; double r[4]; if (!pd_dict(w) || pd_nums(v, pd_get(v, w, "Rect"), r, 4) < 4) continue;
        const PdV *da = pdj_up(v, w, "DA"); if (da->kind == PD_NULL) da = pd_get(v, form, "DA"); double size = 0, f[4] = {0}; char colour[80] = "0 g"; PdLex l = {da->s, da->kind == PD_STR ? da->n : 0, 0, &v->mem, 0, 0}; PdV x; int i = 0;
        while (pdl_value(&l, &x)) { if (x.kind == PD_INT || x.kind == PD_REAL) { if (i == 4) { memmove(f, f + 1, 3 * sizeof *f); i = 3; } f[i++] = x.f; continue; } if (pd_is(&x, "Tf") && i) size = f[i - 1]; else if (pd_is(&x, "rg") && i >= 3) snprintf(colour, sizeof colour, "%.4g %.4g %.4g rg", f[i - 3], f[i - 2], f[i - 1]); else if (pd_is(&x, "g") && i) snprintf(colour, sizeof colour, "%.4g g", f[i - 1]); i = 0; }
        const int turn = (int)((pd_int(pd_get(v, pd_get(v, w, "MK"), "R"), 0) % 360 + 360) % 360 / 90); double wide = fabs(r[2] - r[0]), high = fabs(r[3] - r[1]); if (turn & 1) { const double y = wide; wide = high; high = y; }
        const int lines = !choice && ff & 0x1000; if (!(size > 0 && size < 1000)) { size = lines ? 12 : fmin(12, fmax(4, high * 0.7)); const double need = lines ? 0 : pde_wide(code.p, code.n, size); if (need > wide - 4 && need > 0) size = fmax(4, size * (wide - 4) / need); }
        const int64_t look = pde_new(v); if (!look) break;
        WJBuf b = {NULL, 0, 0}, h = {NULL, 0, 0}; pde_letters(code.p ? code.p : (const uint8_t *)"", code.n, wide, high, size, (int)pd_int(pdj_up(v, w, "Q"), 0), !lines, colour, &b); pde_form(turn, wide, high, &h); vu_s(&h, PDE_HELV ">>"); pde_put(v, look, pde_stream(v, &h, &b)); vu_f(&h, "<</N %lld 0 R>>", (long long)look); pde_put(v, no, pde_with(v, w, "AP", pde_parse(v, &h)));
    }
    if (!drawn && pd_dict(form)) { PdV yes; memset(&yes, 0, sizeof yes); yes.kind = PD_BOOL; yes.i = 1; const PdV *f = pde_with(v, form, "NeedAppearances", &yes), *rr = pd_raw(v->trailer, "Root"); if (rawform->kind == PD_REF) pde_put(v, rawform->i, f); else if (rr->kind == PD_REF) pde_put(v, rr->i, pde_with(v, root, "AcroForm", f)); }      /* other programs draw it then */
    free(code.p); free(label.p); return VU_OK;
}

/* ---------------------------------------------------------------- pages */
static void pde_count(VcolPdf *v, int64_t no, int by) {               /* in all branches above */
    for (int k = 0; k < 50 && no; k++) { const PdV *d = pd_obj(v, no), *up = pd_raw(d, "Parent"); const PdV c = pde_int(pd_int(pd_get(v, d, "Count"), 0) + by); pde_put(v, no, pde_with(v, d, "Count", &c)); no = up->kind == PD_REF ? up->i : 0; }
}
static int pde_out(VcolPdf *v, const PdPage *p) { const PdV *up = pd_raw(p->d, "Parent"); if (up->kind != PD_REF) return -1; const PdV *d = pd_obj(v, up->i); pde_put(v, up->i, pde_with(v, d, "Kids", pde_list(v, pd_get(v, d, "Kids"), p->no, 0, 0, 0))); pde_count(v, up->i, -1); return 0; }
static int pde_into(VcolPdf *v, const PdPage *near, int after, int64_t no, const PdV *d) {
    const PdV *up = pd_raw(near->d, "Parent"); if (up->kind != PD_REF) return -1;
    const PdV *b = pd_obj(v, up->i); pde_put(v, no, pde_with(v, d, "Parent", up)); pde_put(v, up->i, pde_with(v, b, "Kids", pde_list(v, pd_get(v, b, "Kids"), 0, near->no, after, no))); pde_count(v, up->i, 1); return 0;
}
static int pde_pages(VcolPdf *v, LpOpt *q, char how) {                /* t turn, r remove, m move, b blank */
    static const char bad[] = "the pages of this file are written in a way that cannot be changed here"; const int64_t to = how == 'm' ? lp_in(q, q->x, "to", 0, 1, v->npage) : 0, by = how == 't' ? lp_in(q, q->x, "by", 90, 90, 270) : 0, behind = how == 'b' ? lp_in(q, q->x, "page", v->npage, 0, v->npage) : 0; if (q->rc) return q->rc;
    if (how == 'b') {
        const PdPage near = v->page[behind ? behind - 1 : 0]; const int64_t no = pde_new(v); WJBuf t = {NULL, 0, 0}; if (!no || !near.no) return vu_fail(q->err, q->errlen, VU_E_UNSUPPORTED, "%s", bad);
        vu_f(&t, "<</Type/Page/MediaBox[%.4f %.4f %.4f %.4f]/Resources<<>>", near.box[0], near.box[1], near.box[2], near.box[3]); vu_f(&t, "/Rotate %d>>", near.turn * 90); return pde_into(v, &near, behind > 0, no, pde_parse(v, &t)) ? vu_fail(q->err, q->errlen, VU_E_UNSUPPORTED, "%s", bad) : VU_OK;
    }
    const PdPage *at = pde_page(v, q); if (!at) return q->rc;
    const PdPage p = *at; const uint32_t i = (uint32_t)(at - v->page) + 1;
    if (how == 't') { if (by % 90) return lp_bad(q, "by", "90, 180 or 270"); const PdV r = pde_int((p.turn * 90 + by) % 360); pde_put(v, p.no, pde_with(v, p.d, "Rotate", &r)); return VU_OK; }
    if (how == 'r') { if (v->npage < 2) return vu_fail(q->err, q->errlen, VU_E_ARG, "the last page cannot be removed"); return pde_out(v, &p) ? vu_fail(q->err, q->errlen, VU_E_UNSUPPORTED, "%s", bad) : VU_OK; }
    if (!to) return lp_bad(q, "to", "a page of this file");
    if ((uint32_t)to == i) return VU_OK;
    PdPage near = v->page[to - 1]; static const char *const key[] = {"Resources", "MediaBox", "CropBox", "Rotate"}; const PdV *d = p.d; for (int k = 0; k < 4; k++) if (pd_raw(d, key[k])->kind == PD_NULL) { const PdV *x = pdj_up(v, d, key[k]); if (x->kind != PD_NULL) d = pde_with(v, d, key[k], x); }      /* what it had from the branch that it leaves */
    if (!near.no || near.no == p.no || pde_out(v, &p)) return vu_fail(q->err, q->errlen, VU_E_UNSUPPORTED, "%s", bad);
    near.d = pd_obj(v, near.no); return pde_into(v, &near, (uint32_t)to > i, p.no, d) ? vu_fail(q->err, q->errlen, VU_E_UNSUPPORTED, "%s", bad) : VU_OK;
}

/* ---------------------------------------------------------------- saving */
static int pde_save(VcolPdf *v, LpOpt *q) {
    WJBuf o = {NULL, 0, 0}; int64_t n = 0, *no = NULL; uint64_t *at = NULL; const uint64_t skip = v->nall - v->n; if (q->rc) return q->rc;
    if (v->sig && !lp_flag(q, "anyway")) return vu_fail(q->err, q->errlen, VU_E_CONFLICT, "%s: it is signed. After this change the signature covers only the older state. 'anyway' saves it", v->path);
    wjb_put(&o, v->all, v->nall); no = (int64_t *)edit_xmalloc(((size_t)v->nobj + 2) * sizeof *no); at = (uint64_t *)edit_xmalloc(((size_t)v->nobj + 2) * sizeof *at); if (o.p[o.n - 1] != '\n') vu_s(&o, "\n");
    for (int64_t k = 1; k < v->nobj; k++) { const PdObj *a = &v->obj[k]; if (!a->v || a->v == a->was) continue; no[n] = k; at[n++] = o.n - skip; vu_f(&o, "%lld %u obj\n", (long long)k, a->kind == 1 ? a->gen : 0); pde_write(a->v, &o); vu_s(&o, "\nendobj\n"); }
    if (n) {
        const PdV *t = v->trailer; const uint64_t here = o.n - skip; const int64_t own = v->nobj; int64_t size = v->nobj; uint8_t sum[16]; xh_md5(o.p + v->nall, o.n - v->nall, sum); if (v->xstream) { no[n] = own; at[n++] = here; size++; }
        WJBuf d = {NULL, 0, 0}, x = {NULL, 0, 0}; vu_f(&d, "/Size %lld/Prev %llu", (long long)size, VU_U(v->start)); static const char *const keep[] = {"Root", "Info"}; for (int k = 0; k < 2; k++) { const PdV *y = pd_raw(t, keep[k]); if (y->kind != PD_NULL) { vu_f(&d, "/%s ", keep[k]); pde_write(y, &d); } }
        const PdV *id = pd_get(v, t, "ID"); if (id->kind == PD_ARR && id->n == 2) { vu_s(&d, "/ID["); pde_write(pd_at(v, id, 0), &d); vu_s(&d, "<"); hx_hex(sum, 16, "", "", 0, &d); vu_s(&d, ">]"); }
        if (v->xstream) {                                             /* a table like the one that the file has */
            vu_f(&o, "%lld 0 obj\n<</Type/XRef/W[1 8 2]", (long long)own); wjb_put(&o, d.p, d.n); vu_s(&o, "/Index[");
            for (int64_t k = 0; k < n;) { int64_t e = k + 1; while (e < n && no[e] == no[e - 1] + 1) e++; vu_f(&o, " %lld %lld", (long long)no[k], (long long)(e - k)); k = e; }
            for (int64_t k = 0; k < n; k++) { uint8_t b[11]; const uint32_t g = no[k] != own && v->obj[no[k]].kind == 1 ? v->obj[no[k]].gen : 0; b[0] = 1; hx_store(at[k], 8, 1, b + 1); hx_store(g, 2, 1, b + 9); wjb_put(&x, b, 11); }
            vu_f(&o, "]/Length %llu>>\nstream\n", VU_U(x.n)); wjb_put(&o, x.p, x.n); vu_s(&o, "\nendstream\nendobj\n");
        } else {
            vu_s(&o, "xref\n0 1\n0000000000 65535 f\r\n"); for (int64_t k = 0; k < n;) { int64_t e = k + 1; while (e < n && no[e] == no[e - 1] + 1) e++; vu_f(&o, "%lld %lld\n", (long long)no[k], (long long)(e - k)); for (; k < e; k++) vu_f(&o, "%010llu %05u n\r\n", VU_U(at[k]), v->obj[no[k]].kind == 1 ? v->obj[no[k]].gen : 0); }
            vu_s(&o, "trailer\n<<"); wjb_put(&o, d.p, d.n); vu_s(&o, ">>\n");
        }
        vu_f(&o, "startxref\n%llu\n%%%%EOF\n", VU_U(here)); free(d.p); free(x.p);
    } else o.n = v->nall;                                             /* nothing is changed: the same bytes */
    int fresh = 0; const int rc = mde_put(&v->path, &v->file, &fresh, q, 0, o.p, o.n); free(no); free(at); free(o.p); if (!rc) v->saved = v->done; return rc;
}
