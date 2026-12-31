/* viewer.c: a page, its texts, links, fields and notes as JSON. Part of vcol.c, through ../pdf.c */

static const PdV *pdj_up(VcolPdf *v, const PdV *d, const char *key) { for (int k = 0; k < 30 && pd_dict(d); k++) { const PdV *x = pd_get(v, d, key); if (x->kind != PD_NULL) return x; d = pd_get(v, d, "Parent"); } return &pd_none; }      /* what a field has from those above it */
static void pdj_rect(VcolPdf *v, const PdPage *p, const PdV *an, double o[4]) {      /* x, y, w, h as it is shown */
    double r[4] = {0, 0, 0, 0}, m[6], w, h, x0, y0, x1, y1; pd_nums(v, pd_get(v, an, "Rect"), r, 4); pd_view(p, m, &w, &h); pdx_at(m, r[0], r[1], &x0, &y0); pdx_at(m, r[2], r[3], &x1, &y1); o[0] = fmin(x0, x1); o[1] = fmin(y0, y1); o[2] = fabs(x1 - x0); o[3] = fabs(y1 - y0);
}
static void pdj_place(VcolPdf *v, const PdPage *p, const PdV *an, WJBuf *o) { double r[4]; pdj_rect(v, p, an, r); vu_f(o, "\"x\":%.2f,\"y\":%.2f,\"w\":%.2f,\"h\":%.2f", r[0], r[1], r[2], r[3]); }

/* ---------------------------------------------------------------- where something leads to */
static const PdV *pdj_named(VcolPdf *v, const PdV *node, const PdV *name, int deep) {      /* a tree of names */
    const PdV *a = pd_get(v, node, "Names"), *kids = pd_get(v, node, "Kids"); if (deep > 20) return &pd_none;
    for (uint32_t k = 0; a->kind == PD_ARR && k + 1 < a->n; k += 2) { const PdV *x = pd_at(v, a, k); if (x->kind == PD_STR && x->n == name->n && !memcmp(x->s, name->s, x->n)) return pd_at(v, a, k + 1); }
    for (uint32_t k = 0; kids->kind == PD_ARR && k < kids->n; k++) {
        const PdV *y = pd_at(v, kids, k), *lim = pd_get(v, y, "Limits"), *lo = pd_at(v, lim, 0), *hi = pd_at(v, lim, 1);
        if (lo->kind == PD_STR && hi->kind == PD_STR) { const int a0 = memcmp(name->s, lo->s, name->n < lo->n ? name->n : lo->n), a1 = memcmp(name->s, hi->s, name->n < hi->n ? name->n : hi->n); if (a0 < 0 || (!a0 && name->n < lo->n) || a1 > 0 || (!a1 && name->n > hi->n)) continue; }
        const PdV *r = pdj_named(v, y, name, deep + 1); if (r->kind != PD_NULL) return r;
    }
    return &pd_none;
}
static uint32_t pdj_dest(VcolPdf *v, const PdV *x) {                  /* -> a page, 0: none */
    const PdV *root = pd_get(v, v->trailer, "Root");
    if (x->kind == PD_NAME) { const PdV *d = pd_get(v, root, "Dests"), *y = &pd_none; for (uint32_t k = 0; d->kind == PD_DICT && k < d->n; k++) if (d->a[2 * k].n == x->n && !memcmp(d->a[2 * k].s, x->s, x->n)) y = pd_see(v, &d->a[2 * k + 1]); x = y; } else if (x->kind == PD_STR) x = pdj_named(v, pd_get(v, pd_get(v, root, "Names"), "Dests"), x, 0);
    if (x->kind == PD_DICT) x = pd_get(v, x, "D");
    return x->kind == PD_ARR && x->n ? pd_page_of(v, &x->a[0]) : 0;
}
static int pdj_leads(VcolPdf *v, const PdV *d, WJBuf *o) {            /* "page" or "url": only what a browser may open, nothing that runs or starts something. 0: neither */
    const PdV *a = pd_get(v, d, "A"), *to = pd_get(v, d, "Dest"); if (pd_is(pd_get(v, a, "S"), "GoTo")) to = pd_get(v, a, "D");
    const uint32_t page = pdj_dest(v, to); if (page) { vu_f(o, "\"page\":%u", page); return 1; }
    const PdV *u = pd_get(v, a, "URI"); if (!pd_is(pd_get(v, a, "S"), "URI") || u->kind != PD_STR) return 0;
    if (!(u->n > 7 && !strncasecmp((const char *)u->s, "http://", 7)) && !(u->n > 8 && !strncasecmp((const char *)u->s, "https://", 8)) && !(u->n > 7 && !strncasecmp((const char *)u->s, "mailto:", 7))) return 0;
    vu_s(o, "\"url\":"); pd_quote(u, o); return 1;
}
static void pdj_outline(VcolPdf *v, WJBuf *o) {
    struct { const PdV *x; } up[32]; int deep = 0; uint32_t n = 0; const PdV *x = pd_get(v, pd_get(v, pd_get(v, v->trailer, "Root"), "Outlines"), "First"); vu_s(o, "[");
    while (n < 100000 && (pd_dict(x) || deep)) {
        if (!pd_dict(x)) { x = pd_get(v, up[--deep].x, "Next"); continue; }
        vu_s(o, n++ ? ",{\"title\":" : "{\"title\":"); pd_quote(pd_get(v, x, "Title"), o); vu_f(o, ",\"depth\":%d,", deep); if (!pdj_leads(v, x, o)) vu_s(o, "\"page\":null");
        vu_s(o, "}"); const PdV *in = pd_get(v, x, "First"); if (pd_dict(in) && deep < 32) { up[deep++].x = x; x = in; } else x = pd_get(v, x, "Next");
    }
    vu_s(o, "]");
}

/* ---------------------------------------------------------------- fields and notes */
static const PdV *pdj_on(VcolPdf *v, const PdV *an) { const PdV *n = pd_get(v, pd_get(v, an, "AP"), "N"); if (n->kind == PD_DICT) for (uint32_t k = 0; k < n->n; k++) if (!pd_is(&n->a[2 * k], "Off")) return &n->a[2 * k]; return &pd_none; }      /* what the state is called in which it is ticked */
static const char *pdj_kind(VcolPdf *v, const PdV *an, int64_t *flags) {
    const PdV *t = pdj_up(v, an, "FT"); *flags = pd_int(pdj_up(v, an, "Ff"), 0);
    return pd_is(t, "Tx") ? "text" : pd_is(t, "Ch") ? "choice" : pd_is(t, "Sig") ? "sign" : pd_is(t, "Btn") ? *flags & 0x10000 ? "button" : *flags & 0x8000 ? "radio" : "check" : NULL;
}
static void pdj_name(VcolPdf *v, const PdV *d, int deep, WJBuf *o) { if (!pd_dict(d) || deep > 30) return; pdj_name(v, pd_get(v, d, "Parent"), deep + 1, o); const PdV *t = pd_get(v, d, "T"); if (t->kind == PD_STR) { if (o->n) vu_s(o, "."); pd_text(t, o); } }
static void pdj_fields(VcolPdf *v, uint32_t from, uint32_t to, WJBuf *o) {
    int any = 0; vu_s(o, "[");
    for (uint32_t p = from; p < to; p++) {
        const PdV *all = pd_get(v, v->page[p].d, "Annots");
        for (uint32_t k = 0; all->kind == PD_ARR && k < all->n; k++) {
            const PdV *an = pd_at(v, all, k); int64_t ff; const char *kind = pd_is(pd_get(v, an, "Subtype"), "Widget") ? pdj_kind(v, an, &ff) : NULL; if (!kind || all->a[k].kind != PD_REF || (pd_int(pd_get(v, an, "F"), 0) & 2)) continue;
            WJBuf name = {NULL, 0, 0}; pdj_name(v, an, 0, &name); vu_f(o, any++ ? ",{\"id\":%lld,\"name\":" : "{\"id\":%lld,\"name\":", (long long)all->a[k].i); wj_quote(name.p ? name.p : (const uint8_t *)"", name.n, 0, o); free(name.p);
            vu_f(o, ",\"kind\":\"%s\",\"page\":%u,", kind, p + 1); pdj_place(v, &v->page[p], an, o); const PdV *val = pdj_up(v, an, "V"), *opt = pdj_up(v, an, "Opt"); vu_s(o, ",\"value\":");
            if (*kind == 'r' || !strcmp(kind, "check")) vu_s(o, pd_get(v, an, "AS")->kind == PD_NAME && !pd_is(pd_get(v, an, "AS"), "Off") ? "true" : "false");
            else if (*kind == 's') vu_s(o, pd_dict(val) ? "true" : "false");
            else if (val->kind == PD_ARR) { vu_s(o, "["); for (uint32_t i = 0; i < val->n; i++) { if (i) vu_s(o, ","); pd_quote(pd_at(v, val, i), o); } vu_s(o, "]"); }
            else if (val->kind == PD_STREAM) { WJBuf t = {NULL, 0, 0}; if (pd_data(v, val, &t, NULL) || t.n > 1u << 24) t.n = 0; PdV s; memset(&s, 0, sizeof s); s.kind = PD_STR; s.s = t.p; s.n = (uint32_t)t.n; pd_quote(&s, o); free(t.p); } else pd_quote(val, o);
            vu_s(o, ",\"options\":"); if (*kind == 'c' && opt->kind == PD_ARR && !strcmp(kind, "choice")) { vu_s(o, "["); for (uint32_t i = 0; i < opt->n; i++) { const PdV *x = pd_at(v, opt, i); if (i) vu_s(o, ","); vu_s(o, "["); pd_quote(x->kind == PD_ARR ? pd_at(v, x, 0) : x, o); vu_s(o, ","); pd_quote(x->kind == PD_ARR ? pd_at(v, x, 1) : x, o); vu_s(o, "]"); } vu_s(o, "]"); } else vu_s(o, "null");      /* [value, what is shown] */
            vu_f(o, ",\"readonly\":%s,\"lines\":%s,\"most\":%lld}", ff & 1 ? "true" : "false", *kind == 't' && ff & 0x1000 ? "true" : "false", (long long)pd_int(pdj_up(v, an, "MaxLen"), 0));
        }
    }
    vu_s(o, "]");
}
static int pdj_mine(VcolPdf *v, const PdV *an) { const PdV *n = pd_get(v, an, "NM"); return n->kind == PD_STR && n->n > 5 && !memcmp(n->s, "vcol-", 5); }
static void pdj_notes(VcolPdf *v, uint32_t from, uint32_t to, WJBuf *o) {
    int any = 0; vu_s(o, "[");
    for (uint32_t p = from; p < to; p++) {
        const PdV *all = pd_get(v, v->page[p].d, "Annots");
        for (uint32_t k = 0; all->kind == PD_ARR && k < all->n; k++) {
            const PdV *an = pd_at(v, all, k), *kind = pd_get(v, an, "Subtype"), *when = pd_get(v, an, "M"); if (kind->kind != PD_NAME || pd_is(kind, "Widget") || pd_is(kind, "Link") || pd_is(kind, "Popup") || (pd_int(pd_get(v, an, "F"), 0) & 2)) continue;
            vu_s(o, any++ ? ",{\"id\":" : "{\"id\":"); if (all->a[k].kind == PD_REF) vu_f(o, "%lld", (long long)all->a[k].i); else vu_s(o, "null");
            vu_s(o, ",\"kind\":"); pd_quote(kind, o); vu_f(o, ",\"page\":%u,", p + 1); pdj_place(v, &v->page[p], an, o); vu_s(o, ",\"text\":"); pd_quote(pd_get(v, an, "Contents"), o); vu_s(o, ",\"author\":"); pd_quote(pd_get(v, an, "T"), o); vu_s(o, ",\"date\":");
            if (when->kind == PD_STR && when->n >= 16 && when->s[0] == 'D') vu_f(o, "\"%.4s-%.2s-%.2s %.2s:%.2s\"", when->s + 2, when->s + 6, when->s + 8, when->s + 10, when->s + 12); else vu_s(o, "null");
            vu_f(o, ",\"mine\":%s}", pdj_mine(v, an) ? "true" : "false");
        }
    }
    vu_s(o, "]");
}

/* ---------------------------------------------------------------- the page */
static void pdj_said(const PdDraw *d, uint32_t from, uint32_t to, WJBuf *o) { for (uint32_t k = from; k < to; k++) { const PdChar *c = &d->ch[k]; if (k > from && c->gap) vu_s(o, c->gap == 2 ? "\n" : " "); wjb_put(o, d->text.p + c->at, c->n); } }
static uint32_t pdj_end(const PdDraw *d, uint32_t k) { for (k++; k < d->nch && d->ch[k].gap != 2; k++) {} return k; }      /* where the line of letter k ends */
static void pdj_spans(const PdDraw *d, WJBuf *o) {
    vu_s(o, "[");
    for (uint32_t k = 0, any = 0; k < d->nch;) {
        const uint32_t e = pdj_end(d, k); const PdChar *a = &d->ch[k], *z = &d->ch[e - 1]; WJBuf t = {NULL, 0, 0}; const double dx = z->x + z->dx - a->x, dy = z->y + z->dy - a->y, w = hypot(dx, dy); pdj_said(d, k, e, &t);
        vu_s(o, any++ ? ",{\"text\":" : "{\"text\":"); wj_quote(t.p ? t.p : (const uint8_t *)"", t.n, 0, o); vu_f(o, ",\"x\":%.2f,\"y\":%.2f,\"w\":%.2f,\"h\":%.2f,\"angle\":%.1f}", a->x, a->y, w, a->up, w > 0 ? atan2(dy, dx) * 180 / M_PI : 0.0); free(t.p); k = e;
    }
    vu_s(o, "]");
}
static void pdj_page(VcolPdf *v, uint32_t no, WJBuf *o) {             /* no: from 0 */
    static const char *const miss[] = {"JPEG 2000", "JBIG2", "fax", "shading", "picture"}; const PdPage *p = &v->page[no]; PdDraw d; WJBuf s = {NULL, 0, 0}; pd_draw(v, p, 0, &d); int any = 0;
    vu_f(&s, "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%.6g\" height=\"%.6g\" viewBox=\"0 0 %.6g %.6g\"><defs>", d.w, d.h, d.w, d.h); if (d.defs.n) wjb_put(&s, d.defs.p, d.defs.n);
    vu_f(&s, "</defs><rect width=\"%.6g\" height=\"%.6g\" fill=\"#fff\"/>\n", d.w, d.h); if (d.body.n) wjb_put(&s, d.body.p, d.body.n);
    vu_s(&s, "</svg>"); vu_f(o, "{\"page\":%u,\"w\":%.2f,\"h\":%.2f,\"cut\":%s,\"svg\":", no + 1, d.w, d.h, d.too ? "true" : "false"); wj_quote(s.p, s.n, 0, o); free(s.p); vu_s(o, ",\"spans\":"); pdj_spans(&d, o); vu_s(o, ",\"links\":[");
    const PdV *all = pd_get(v, p->d, "Annots"); for (uint32_t k = 0; all->kind == PD_ARR && k < all->n; k++) { const PdV *an = pd_at(v, all, k); WJBuf t = {NULL, 0, 0}; if (pd_is(pd_get(v, an, "Subtype"), "Link") && pdj_leads(v, an, &t)) { vu_s(o, any++ ? ",{" : "{"); pdj_place(v, p, an, o); vu_s(o, ","); wjb_put(o, t.p, t.n); vu_s(o, "}"); } free(t.p); }
    vu_s(o, "],\"fields\":"); pdj_fields(v, no, no + 1, o); vu_s(o, ",\"notes\":"); pdj_notes(v, no, no + 1, o); vu_s(o, ",\"missing\":["); any = 0;
    for (int k = 0; k < 5; k++) if (d.missing >> k & 1) { vu_s(o, any++ ? "," : ""); vu_q(o, miss[k]); }
    vu_s(o, "]}"); pd_drawn(&d);
}
static void pdj_text(VcolPdf *v, uint32_t from, uint32_t to, WJBuf *o) { WJBuf t = {NULL, 0, 0}; for (uint32_t p = from; p < to && t.n < PD_UNPACKED; p++) { PdDraw d; pd_draw(v, &v->page[p], 1, &d); if (p > from) vu_s(&t, "\n\f"); pdj_said(&d, 0, d.nch, &t); pd_drawn(&d); } vu_s(o, "{\"text\":"); wj_quote(t.p ? t.p : (const uint8_t *)"", t.n, 0, o); vu_s(o, "}"); free(t.p); }
static void pdj_quads(const PdDraw *d, uint32_t from, uint32_t to, WJBuf *o) {      /* letters from..to, a quad per line */
    vu_s(o, "["); int any = 0;
    for (uint32_t k = from; k < to;) {
        uint32_t e = pdj_end(d, k); if (e > to) e = to;
        const PdChar *a = &d->ch[k], *z = &d->ch[e - 1]; const double x1 = z->x + z->dx, y1 = z->y + z->dy, l = hypot(x1 - a->x, y1 - a->y), ux = l > 0 ? (x1 - a->x) / l : 1, uy = l > 0 ? (y1 - a->y) / l : 0, hx = uy * a->up, hy = -ux * a->up;      /* h: upwards from the baseline */
        vu_f(o, any++ ? ",[%.2f,%.2f,%.2f,%.2f," : "[%.2f,%.2f,%.2f,%.2f,", a->x + 0.8 * hx, a->y + 0.8 * hy, x1 + 0.8 * hx, y1 + 0.8 * hy); vu_f(o, "%.2f,%.2f,%.2f,%.2f]", a->x - 0.2 * hx, a->y - 0.2 * hy, x1 - 0.2 * hx, y1 - 0.2 * hy); k = e;
    }
    vu_s(o, "]");
}
static int pdj_find(VcolPdf *v, LpOpt *q, uint32_t from, uint32_t to, WJBuf *o) {
    uint64_t n = 0; const uint8_t *s = mde_given(q, q->x, "find", &n); const int sized = lp_flag(q, "case"); WJBuf want = {NULL, 0, 0}; uint32_t hits = 0;
    if (!q->rc && !n) lp_bad(q, "find", "a text to look for");
    if (q->rc) return q->rc;
    for (uint64_t k = 0; k < n;) { uint32_t c = 0; k += mdv_cp(s + k, n - k, &c); mdv_put(&want, sized ? c : vtx_fold(c)); }
    vu_s(o, "[");
    for (uint32_t p = from; p < to && hits < 10000; p++) {
        PdDraw d; WJBuf t = {NULL, 0, 0}; pd_draw(v, &v->page[p], 1, &d); uint32_t *of = NULL; uint64_t cof = 0;      /* of: which letter a byte belongs to. A new line counts as a blank */
        for (uint32_t k = 0; k < d.nch; k++) {
            const PdChar *c = &d.ch[k]; const uint64_t had = t.n; if (k && c->gap) vu_s(&t, " ");
            for (uint64_t i = 0; i < c->n;) { uint32_t x = 0; i += mdv_cp(d.text.p + c->at + i, c->n - i, &x); mdv_put(&t, sized ? x : vtx_fold(x)); }
            if (t.n > cof) { cof = 2 * t.n + 256; of = (uint32_t *)edit_xrealloc(of, cof * sizeof *of); }
            for (uint64_t i = had; i < t.n; i++) of[i] = k;
        }
        for (uint64_t i = 0; i + want.n <= t.n && hits < 10000;) {
            const uint8_t *e = (const uint8_t *)memchr(t.p + i, want.p[0], (size_t)(t.n - i - want.n + 1)); if (!e) break;
            i = (uint64_t)(e - t.p); if (memcmp(e, want.p, (size_t)want.n)) { i++; continue; }
            const uint32_t a = of[i], z = of[i + want.n - 1] + 1; vu_f(o, hits++ ? ",{\"page\":%u,\"at\":%u,\"n\":%u,\"quads\":" : "{\"page\":%u,\"at\":%u,\"n\":%u,\"quads\":", p + 1, a, z - a); pdj_quads(&d, a, z, o); vu_s(o, "}"); i += want.n;
        }
        free(of); free(t.p); pd_drawn(&d);
    }
    vu_s(o, "]"); free(want.p); return VU_OK;
}
