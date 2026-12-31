/* editor.c: changes of a text and how it is saved. Part of vcol.c, through ../text.c */

/* UTF-8 as the file has it: its line ends, its encoding */
static int vtx_encode(const VcolText *v, const uint8_t *s, uint64_t n, WJBuf *o, char *err, size_t errlen) {
    for (uint64_t k = 0; k < n;) {
        uint64_t z = k, at = 0; uint32_t c = 0;
        while (z < n && s[z] != '\n' && s[z] != '\r') z++;
        if (z > k && hx_from_text(v->e, s + k, z - k, o, &at)) { mdv_cp(s + k + at, z - k - at, &c); return vu_fail(err, errlen, VU_E_DATA, "the file is in %s, which does not have the character U+%04X. Saved once with as utf-8 it can take every character", v->e->name, c); }
        if (z < n) { if (v->ends) wjb_put(o, v->cr, v->unit); if (v->ends != 2) wjb_put(o, v->nl, v->unit); z += s[z] == '\r' && z + 1 < n && s[z + 1] == '\n' ? 2 : 1; }
        k = z;
    }
    return VU_OK;
}
static void vtx_times(VcolText *v) { const int64_t now = (int64_t)sys_mono_ms(); v->last_ms = now; if (v->b->saved == (int64_t)v->b->done) v->first_ms = 0; else if (!v->first_ms) v->first_ms = now; }
static int vtx_is(VcolText *v, uint64_t at, const uint8_t *unit) { uint8_t b[4]; char no[8]; return at + v->unit <= v->b->size && !hxe_read(v->b, at, b, v->unit, no, sizeof no) && !memcmp(b, unit, v->unit); }
static int vtx_change(VcolText *v, LpOpt *q, WJBuf *o) {
    const int64_t x = ov_get(&q->d, q->x, "changes"); const int typed = lp_flag(q, "typed"); char *err = q->err; const size_t errlen = q->errlen; int rc = q->rc ? q->rc : hxe_may(v->b, err, errlen); HxeTry t; uint64_t end = v->mark;
    if (rc) return rc;
    if (x < 0 || q->d.node[x].t != WJ_ARR || !q->d.node[x].n) return lp_bad(q, "changes", "a list of changes");
    const uint32_t m = q->d.node[x].n; const int64_t now = (int64_t)sys_mono_ms(); uint64_t at = (uint64_t)x + 1;
    hxe_try(v->b, &t);
    for (uint32_t k = 0; k < m && !rc; k++, at = wj_next(&q->d, at)) {
        uint64_t p[2], a = 0, z = 0, l = 0; WJBuf w = {NULL, 0, 0}; const uint32_t u = v->unit;
        if (q->d.node[at].t != WJ_OBJ) { rc = lp_bad(q, "changes", "a list of {from, to, text}"); break; }
        if ((rc = lp_known(q, (int64_t)at, " from to text "))) break;
        if (!vtx_pos(q, (int64_t)at, "from", p)) { rc = q->rc ? q->rc : lp_bad(q, "from", "there"); break; }
        if ((rc = vtx_place(v, p[0], p[1], &a, err, errlen))) break;
        z = a; if (vtx_pos(q, (int64_t)at, "to", p)) rc = vtx_place(v, p[0], p[1], &z, err, errlen); else rc = q->rc;
        const uint8_t *s = rc ? NULL : mde_given(q, (int64_t)at, "text", &l);
        if (rc || (rc = q->rc)) break;
        if (z < a) { rc = lp_bad(q, "to", "behind 'from'"); break; }
        rc = vtx_encode(v, s, l, &w, err, errlen);
        /* a lone \r and a \n that come to stand side by side would be one line end where there were two */
        const int lone = !rc && a >= (uint64_t)v->mark + u && vtx_is(v, a - u, v->cr) && !vtx_is(v, a, v->nl);
        if (lone && (w.n ? w.n >= u && !memcmp(w.p, v->nl, u) : z > a && vtx_is(v, z, v->nl))) { WJBuf y = {NULL, 0, 0}; if (v->ends) wjb_put(&y, v->cr, u); wjb_put(&y, v->nl, u); if (w.n) wjb_put(&y, w.p, w.n); free(w.p); w = y; a -= u; }
        if (!rc && w.n >= u && !memcmp(w.p + w.n - u, v->cr, u) && vtx_is(v, z, v->nl)) wjb_put(&w, v->nl, u);
        if (!rc && v->b->added.n + w.n > HXE_ADDED) rc = vu_fail(err, errlen, VU_E_LIMIT, "more than %u MB were typed or pasted: save first", HXE_ADDED >> 20);
        else if (!rc && v->b->nstep >= HXE_STEPS) rc = vu_fail(err, errlen, VU_E_LIMIT, "too many changes: save first");
        if (!rc && (z > a || w.n)) hxe_do(v->b, a, z - a, w.p, w.n, typed && m == 1 && !(l && (memchr(s, '\n', (size_t)l) || memchr(s, '\r', (size_t)l))), now);
        end = a + w.n; free(w.p);
    }
    if ((rc = hxe_tried(v->b, &t, rc))) return rc;
    vtx_times(v); return vtx_say(v, "at", end, o, err, errlen);
}

/* ---------------------------------------------------------------- replacing */

typedef struct { const VcolText *v; const uint8_t *with; uint64_t nwith; int regex; HxeHit *h; uint32_t n, cap; WJBuf text; uint64_t last; } VtxPut;
static int vtx_put_one(void *ctx, const VtxWin *w, const MCaps *m, char *err, size_t errlen) {
    VtxPut *p = (VtxPut *)ctx; HxeHit h = {w->base + vtx_spot(w, m->at[0]), (uint64_t)vtx_spot(w, m->at[1]) - vtx_spot(w, m->at[0]), 0, p->text.n};
    if (p->n >= HXE_STEPS) return vu_fail(err, errlen, VU_E_LIMIT, "there are more than %u of them", HXE_STEPS);
    if (p->regex) {
        WJBuf t = {NULL, 0, 0};
        for (uint64_t k = 0; k < p->nwith; k++) {
            const uint8_t c = p->with[k], d = k + 1 < p->nwith ? p->with[k + 1] : 0; const int g = c != '\\' ? -1 : d == '&' ? 0 : d >= '0' && d <= '9' ? d - '0' : -1;
            if (g < 0) { if (c == '\\' && (d == '\\' || d == 'n' || d == 't')) { k++; wjb_put(&t, d == 'n' ? "\n" : d == 't' ? "\t" : "\\", 1); } else wjb_put(&t, &c, 1); continue; }
            if (m->at[2 * g] != UINT32_MAX && m->at[2 * g + 1] != UINT32_MAX && m->at[2 * g + 1] > m->at[2 * g]) wjb_put(&t, w->u.p + m->at[2 * g], m->at[2 * g + 1] - m->at[2 * g]);
            k++;
        }
        h.from = p->text.n; const int rc = vtx_encode(p->v, t.p, t.n, &p->text, err, errlen); free(t.p); h.len = p->text.n - h.from;
        if (rc) return rc;
        if (p->text.n > HXE_ADDED) return vu_fail(err, errlen, VU_E_LIMIT, "it would be more than %u MB of new text", HXE_ADDED >> 20);
    }
    if (p->n == p->cap) { p->cap = p->cap ? 2 * p->cap : 1024; p->h = (HxeHit *)edit_xrealloc(p->h, (size_t)p->cap * sizeof *p->h); }
    p->h[p->n++] = h; p->last = h.at + h.n; return 0;
}
static int vtx_replace(VcolText *v, LpOpt *q, WJBuf *o) {
    VtxWant x; VtxPut p; uint64_t a, z, next; HxeTry t; int rc = hxe_may(v->b, q->err, q->errlen); memset(&p, 0, sizeof p);
    if (rc) return rc;
    p.v = v; p.regex = lp_flag(q, "regex"); p.with = mde_given(q, q->x, "with", &p.nwith);
    if (!q->rc && !p.with) lp_bad(q, "with", "there (it may be empty)");
    if (q->rc || (rc = vtx_range(v, q, &a, &z)) || (rc = vtx_want(q, &x))) return q->rc ? q->rc : rc;
    if (!p.regex) rc = vtx_encode(v, p.with, p.nwith, &p.text, q->err, q->errlen);      /* it is there once, and every place points to it */
    if (!rc) rc = vtx_each(v, &x, a, z, UINT64_MAX, vtx_put_one, &p, &p.last, &next, q->err, q->errlen);
    while (!rc && p.n && p.h[p.n - 1].at + p.h[p.n - 1].n > z) p.n--;      /* it reaches beyond the place where to stop */
    if (!rc && v->b->added.n + p.text.n > HXE_ADDED) rc = vu_fail(q->err, q->errlen, VU_E_LIMIT, "more than %u MB were typed or pasted: save first", HXE_ADDED >> 20);
    if (!rc && p.n) { hxe_try(v->b, &t); hxe_many(v->b, p.h, p.n, p.text.p, p.text.n, (int64_t)sys_mono_ms()); rc = hxe_tried(v->b, &t, rc); vtx_times(v); }
    if (!rc) { const HxeStep *s = p.n ? &v->b->step[v->b->done - 1] : NULL; vu_f(o, "\"n\":%u,", p.n); rc = vtx_say(v, "at", s ? s->at + s->in : a, o, q->err, q->errlen); }
    free(p.h); free(p.text.p); vtx_want_free(&x); return rc;
}

/* ---------------------------------------------------------------- saving, and what may change on the way into the file */

typedef struct { HxeVia via; const VcolText *v; const HxEnc *to; int ends, trim, last, any; uint8_t mark[8], nl[4], cr[4]; uint32_t nmark, skip; int begun, ended; uint8_t rest[16]; uint32_t nrest; WJBuf blank; uint64_t at; } VtxVia;      /* ends -1: as they are */
static int vtx_via(HxeVia *via, const uint8_t *p, uint64_t n, int last, WJBuf *o, char *err, size_t errlen) {
    VtxVia *w = (VtxVia *)via; const VcolText *v = w->v; const uint32_t u = v->unit; const int same = w->to == v->e; WJBuf t = {NULL, 0, 0}; uint64_t k = 0; int rc = VU_OK;
    if (!w->begun) { w->begun = 1; k = w->skip; w->at = k; if (w->nmark) wjb_put(o, w->mark, w->nmark); }
    if (w->nrest) { wjb_put(&t, w->rest, w->nrest); if (n) wjb_put(&t, p, n); p = t.p; n = t.n; w->nrest = 0; }
    while (k < n && !rc) {
        if (!last && n - k < 16) { w->nrest = (uint32_t)(n - k); memcpy(w->rest, p + k, w->nrest); break; }      /* a character may go on in the next piece */
        const int two = n - k >= 2 * (uint64_t)u && !memcmp(p + k, v->cr, u) && !memcmp(p + k + u, v->nl, u), end = two || vtx_end_at(v, p + k, n - k); const uint64_t l = two ? 2 * (uint64_t)u : u;
        if (end) {
            const int kind = w->ends >= 0 ? w->ends : two ? 1 : !memcmp(p + k, v->cr, u) ? 2 : 0;
            w->blank.n = 0; if (kind) wjb_put(o, w->cr, w->to->unit);
            if (kind != 2) wjb_put(o, w->nl, w->to->unit);
            k += l; w->at += l; w->ended = 1; w->any = 1; continue;
        }
        const HxChar c = hx_next(v->e, p + k, n - k); const int blank = w->trim && !c.why && (c.cp == ' ' || c.cp == '\t'); WJBuf *to = blank ? &w->blank : o;
        if (!blank && w->blank.n) { wjb_put(o, w->blank.p, w->blank.n); w->blank.n = 0; }
        if (same) wjb_put(to, p + k, c.n);
        else if (c.why) rc = vu_fail(err, errlen, VU_E_DATA, "byte %llu is no character in %s, so it cannot be written in %s. Nothing was saved", VU_U(w->at), v->e->name, w->to->name);
        else for (int i = 0; i < 2 && !rc; i++) {
            const uint32_t cp = i ? c.cp2 : c.cp; uint8_t b[8]; const int m = i && !cp ? 0 : w->to->put(cp, b);
            if (m) wjb_put(to, b, (uint64_t)m); else if (!i || cp) rc = vu_fail(err, errlen, VU_E_DATA, "%s does not have the character U+%04X (at byte %llu). Nothing was saved", w->to->name, cp, VU_U(w->at));
        }
        k += c.n; w->at += c.n; w->ended = 0; w->any = 1;
    }
    if (!rc && last) {
        const int kind = w->ends >= 0 ? w->ends : v->ends; w->blank.n = 0;
        if (w->last && w->any && !w->ended) { if (kind) wjb_put(o, w->cr, w->to->unit); if (kind != 2) wjb_put(o, w->nl, w->to->unit); }
    }
    free(t.p); return rc;
}
static int vtx_save(VcolText *v, LpOpt *q) {
    static const char *const kind[] = {"lf", "crlf", "cr"}; const char *as = lp_text(q, "as"), *ends = lp_text(q, "ends"), *name = as ? hx_name(as) : v->e->name; VtxVia w; memset(&w, 0, sizeof w);
    w.via.more = vtx_via; w.v = v; w.trim = lp_flag(q, "trim"); w.last = lp_flag(q, "last"); w.ends = -1; w.skip = v->mark;
    const int given = lp_get(q, q->x, "mark") != NULL, want = lp_flag(q, "mark");
    if (!q->rc && !name) lp_bad(q, "as", "an encoding that can be written");
    if (!q->rc && ends) { for (w.ends = 0; w.ends < 3 && strcmp(ends, kind[w.ends]); w.ends++) {} if (w.ends == 3) lp_bad(q, "ends", "lf, crlf or cr"); }
    if (q->rc) return q->rc;
    w.to = hx_enc_find(name); const int other = w.to != v->e, wide = w.to->unit > 1, mark = given ? want : other ? wide : v->mark > 0;
    if (mark && !(w.nmark = hx_mark_put(name, w.mark)) && given) return lp_bad(q, "mark", "possible in this encoding");
    if (other) { w.to->put('\n', w.nl); w.to->put('\r', w.cr); if (!strncmp(name, "ebcdic", 6)) w.nl[0] = 0x15; } else { memcpy(w.nl, v->nl, 4); memcpy(w.cr, v->cr, 4); }
    const int through = other || w.trim || w.last || w.ends >= 0 || (w.nmark > 0) != (v->mark > 0);
    v->b->via = through ? &w.via : NULL; int rc = hxe_save(v->b, q); v->b->via = NULL; free(w.blank.p);
    if (!rc) { v->first_ms = 0; if (through) rc = vtx_begin(v, name, q->err, q->errlen); }
    return rc;
}
