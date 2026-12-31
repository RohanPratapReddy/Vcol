/* find.c: searching in a text, and replacing. Part of vcol.c, through ../text.c
 *
 * The text is looked at in windows of about a megabyte that begin with a line, as UTF-8 with LF, with a list that says for each of its bytes where it stands in the file (none as long as that is the same place). A hit begins in the window and may reach 64 KB beyond it. */

typedef struct { WJBuf text; MRe *re; char *pattern; int fold, word; } VtxWant;
typedef struct { WJBuf u; uint32_t *map; uint64_t cmap, base, cut; uint32_t cutu; int moved; } VtxWin;      /* hits begin before `cut`, in u before cutu */
typedef int (*VtxHit)(void *ctx, const VtxWin *w, const MCaps *m, char *err, size_t errlen);      /* 1: enough */

static uint32_t vtx_fold(uint32_t c) {                                /* the small letter */
    if (c < 128) return c >= 'A' && c <= 'Z' ? c + 32 : c;
    if (c < 0x100) return c >= 0xC0 && c <= 0xDE && c != 0xD7 ? c + 32 : c;
    if (c < 0x180) return c == 0x130 ? 'i' : c == 0x178 ? 0xFF : (c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E) ? c + (c & 1) : c == 0x131 || c == 0x138 || c == 0x149 || c == 0x17F ? c : c | 1;
    if (c >= 0x386 && c <= 0x3C2) return c == 0x386 ? 0x3AC : c >= 0x388 && c <= 0x38A ? c + 37 : c == 0x38C ? 0x3CC : c == 0x38E || c == 0x38F ? c + 63 : c >= 0x391 && c <= 0x3AB && c != 0x3A2 ? c + 32 : c == 0x3C2 ? 0x3C3 : c;
    if (c >= 0x400 && c < 0x410) return c + 80;
    if (c >= 0x410 && c < 0x430) return c + 32;
    if ((c >= 0x460 && c <= 0x481) || (c >= 0x48A && c <= 0x4BF) || (c >= 0x4D0 && c <= 0x52F) || (c >= 0x1E00 && c <= 0x1E95) || (c >= 0x1EA0 && c <= 0x1EFF)) return c | 1;
    if (c >= 0x4C1 && c <= 0x4CE) return c + (c & 1);
    if (c >= 0x531 && c <= 0x556) return c + 48;
    return c >= 0xFF21 && c <= 0xFF3A ? c + 32 : c;
}
static void vtx_want_free(VtxWant *w) { mr_free(w->re); free(w->pattern); free(w->text.p); memset(w, 0, sizeof *w); }
static int vtx_want(LpOpt *q, VtxWant *w) {
    uint64_t n = 0; const uint8_t *s = mde_given(q, q->x, "find", &n); const int sized = lp_flag(q, "case"), regex = lp_flag(q, "regex"); const char *why = "";
    memset(w, 0, sizeof *w); w->word = lp_flag(q, "word");
    if (!q->rc && !n) lp_bad(q, "find", "a text to look for");
    if (!q->rc && n > (regex ? 10000u : 4096u)) lp_bad(q, "find", "at most 4096 bytes long");
    if (q->rc) return q->rc;
    if (regex) {
        w->pattern = vu_dup(s, (size_t)n);
        if (!(w->re = mr_make(w->pattern, (uint32_t)n, sized ? "m" : "im", &why))) { vtx_want_free(w); return vu_fail(q->err, q->errlen, VU_E_DATA, "the pattern: %s", why); }
        return VU_OK;
    }
    w->fold = !sized;
    for (uint64_t k = 0; k < n;) {
        uint32_t c = 0; k += mdv_cp(s + k, n - k, &c);
        if (c == '\r') { if (k < n && s[k] == '\n') continue; c = '\n'; }
        mdv_put(&w->text, w->fold ? vtx_fold(c) : c);
    }
    return VU_OK;
}
static uint32_t vtx_spot(const VtxWin *w, uint64_t i) { return w->moved ? w->map[i] : (uint32_t)i; }      /* byte i of u in the window of the file */
/* n more bytes of u stand at k in the file: one after another, or as one character that takes l bytes there. The list begins when the first of them stands elsewhere than in u */
static void vtx_map(VtxWin *w, uint64_t from, uint64_t k, uint64_t l) {
    const uint64_t n = w->u.n; if (!w->moved && from == k && (!l || n - from == l)) return;
    if (n + 1 > w->cmap) { w->cmap = 2 * n + 4096; w->map = (uint32_t *)edit_xrealloc(w->map, (size_t)w->cmap * sizeof *w->map); }
    if (!w->moved) { w->moved = 1; for (uint64_t i = 0; i < from; i++) w->map[i] = (uint32_t)i; }
    if (l) for (uint64_t i = from; i < n; i++) w->map[i] = (uint32_t)k; else for (uint64_t i = from; i < n; i++) w->map[i] = (uint32_t)(k + i - from);
}
/* how many of p[0 .. n) are the same bytes in u: no \r, whole characters, and with fold only ASCII, of which the letters become small afterwards. *odd: as far as this was looked at in vain */
static uint64_t vtx_plain(const uint8_t *p, uint64_t n, int fold, uint64_t *odd) {
    uint64_t m = n, k = 0;
    if (!fold && !*odd) {
        if (m > 4096) m = 4096;
        const uint8_t *cr = (const uint8_t *)memchr(p, '\r', (size_t)m); if (cr) m = (uint64_t)(cr - p);
        uint64_t t = m; while (t && m - t < 3 && (p[t - 1] & 0xC0) == 0x80) t--;      /* the last character may be cut off */
        if (t && p[t - 1] >= 0xC0 && t - 1 + (p[t - 1] >= 0xF0 ? 4u : p[t - 1] >= 0xE0 ? 3u : 2u) > m) m = t - 1;
        if (vk()->utf8(p, m)) return m;
        *odd = m;
    }
    if (!fold && *odd < m) m = *odd;
    for (uint64_t a; m - k >= 8; k += 8) { memcpy(&a, p + k, 8); const uint64_t r = a ^ 0x0D0D0D0D0D0D0D0Dull; if ((a | (r - 0x0101010101010101ull)) & 0x8080808080808080ull) break; }
    while (k < m && p[k] < 0x80 && p[k] != '\r') k++;
    return k;
}
static int vtx_win(VcolText *v, uint64_t base, uint64_t cut, int fold, VtxWin *w, char *err, size_t errlen) {
    const uint64_t rest = v->b->size - cut, all = cut - base + (rest < VTX_BLOCK ? rest : VTX_BLOCK); const int whole = base + all == v->b->size; uint8_t *p = (uint8_t *)edit_xmalloc((size_t)all + 1); uint64_t k = 0;
    const int rc = hxe_read(v->b, base, p, all, err, errlen); w->u.n = 0; w->base = base; w->cut = cut; w->cutu = UINT32_MAX; w->moved = 0;
    const int easy = v->unit == 1 && v->nl[0] == 10 && v->cr[0] == 13 && !strcmp(v->e->name, "utf-8"); uint64_t odd = 0, odd_to = 0;
    while (!rc && k < all && (whole || all - k >= 8)) {
        if (easy) {
            odd = odd_to > k ? odd_to - k : 0; const uint64_t was = odd, m = vtx_plain(p + k, whole ? all - k : all - k - 7, fold, &odd), at = w->u.n; if (!was && odd) odd_to = k + odd;
            if (m) {
                if (w->cutu == UINT32_MAX && base + k + m > cut) { uint64_t c = cut > base + k ? cut - base - k : 0; while (c < m && (p[k + c] & 0xC0) == 0x80) c++; if (c < m) w->cutu = (uint32_t)(at + c); }
                wjb_put(&w->u, p + k, m); if (fold) { uint8_t *s = w->u.p + at; for (uint64_t i = 0; i < m; i++) s[i] = (uint8_t)(s[i] + 32 * ((uint8_t)(s[i] - 'A') < 26)); }
                vtx_map(w, at, k, 0); k += m; continue;
            }
        }
        const int end = vtx_end_at(v, p + k, all - k); HxChar c = hx_next(v->e, p + k, all - k); const uint32_t from = (uint32_t)w->u.n; uint64_t l = c.n;
        if (end) { c.cp = '\n'; c.cp2 = 0; l = v->unit; } else if (all - k >= 2 * (uint64_t)v->unit && !memcmp(p + k, v->cr, v->unit)) { c.cp = '\n'; c.cp2 = 0; l = 2 * (uint64_t)v->unit; }      /* \r\n */
        if (w->cutu == UINT32_MAX && base + k >= cut) w->cutu = from;
        mdv_put(&w->u, fold ? vtx_fold(c.cp) : c.cp); if (c.cp2) mdv_put(&w->u, c.cp2);
        vtx_map(w, from, k, l); k += l;
    }
    if (w->moved) w->map[w->u.n] = (uint32_t)k;
    if (w->cutu == UINT32_MAX) w->cutu = (uint32_t)w->u.n;
    free(p); return rc;
}
static int vtx_wordy(const VtxWin *w, uint64_t k) { const uint8_t c = w->u.p[k]; return mdv_alnum(c) || c == '_' || c >= 0x80; }
/* every hit that begins at `from` or later and before the cut. -> 1: enough, 0, or an error */
static int vtx_hits(const VtxWin *w, const VtxWant *x, uint32_t from, VtxHit hit, void *ctx, char *err, size_t errlen) {
    const uint32_t n = (uint32_t)w->u.n; MCaps m;
    while (from < w->cutu) {
        if (x->re) { if (!mr_span(x->re, (const char *)w->u.p, n, from, &m)) return 0; }
        else {
            const uint32_t l = (uint32_t)x->text.n; const uint8_t *e = NULL, *t = x->text.p;
            for (uint32_t k = from; !e && n >= l && k <= n - l; k++) { const uint32_t all = n - l + 1 - k; k += (uint32_t)vk()->pair(w->u.p + k, all, t[0], t[l - 1], l - 1); if (k > n - l) return 0; if (l < 3 || !memcmp(w->u.p + k, t, l)) e = w->u.p + k; }
            if (!e) return 0;
            memset(&m, 255, sizeof m); m.at[0] = (uint32_t)(e - w->u.p); m.at[1] = m.at[0] + l;
        }
        const uint32_t a = m.at[0], z = m.at[1];
        if (a >= w->cutu) return 0;
        const int apart = !x->word || (!(a && vtx_wordy(w, a - 1) && vtx_wordy(w, a)) && !(z < n && z && vtx_wordy(w, z) && vtx_wordy(w, z - 1)));
        if (z > a && apart) { const int rc = hit(ctx, w, &m, err, errlen); if (rc) return rc; from = z; }      /* an empty hit is none */
        else { from = a + 1; while (from < n && (w->u.p[from] & 0xC0) == 0x80) from++; }
    }
    return 0;
}
static uint32_t vtx_in_win(const VtxWin *w, uint64_t at) {            /* the first byte of u that stands there or later */
    uint32_t a = 0, z = (uint32_t)w->u.n; const uint64_t want = at > w->base ? at - w->base : 0;
    while (a < z) { const uint32_t h = a + (z - a) / 2; if (vtx_spot(w, h) < want) a = h + 1; else z = h; }
    return a;
}
typedef struct { uint64_t a, z; int one; } VtxOne;
static int vtx_one(void *ctx, const VtxWin *w, const MCaps *m, char *err, size_t errlen) { VtxOne *o = (VtxOne *)ctx; (void)err; (void)errlen; o->a = w->base + vtx_spot(w, m->at[0]); o->z = w->base + vtx_spot(w, m->at[1]); return o->one; }
/* forward from `at`, hits that begin before `stop`. *next: how far it came, stop: finished. A hit that ends in the next window is not looked at twice: last says where the last one ended */
static int vtx_each(VcolText *v, const VtxWant *x, uint64_t at, uint64_t stop, uint64_t most, VtxHit hit, void *ctx, const uint64_t *last, uint64_t *next, char *err, size_t errlen) {
    VtxWin w; uint64_t base = at, cut = 0; int rc; memset(&w, 0, sizeof w);
    rc = at < stop ? vtx_back(v, at, &base, err, errlen) : 0; *next = at < stop ? at : stop;
    while (!rc && *next < stop && most) {
        if (stop - base <= HXE_BLOCK) cut = stop; else { if ((rc = vtx_back(v, base + HXE_BLOCK, &cut, err, errlen))) break; if (cut <= base) cut = base + HXE_BLOCK; }
        if ((rc = vtx_win(v, base, cut, x->fold, &w, err, errlen))) break;
        if ((rc = vtx_hits(&w, x, vtx_in_win(&w, *next), hit, ctx, err, errlen))) break;
        most -= most < cut - base ? most : cut - base; base = *next = cut; if (last && *last > *next) *next = *last < stop ? *last : stop;
        if (*next > base) rc = vtx_back(v, *next, &base, err, errlen);
    }
    free(w.u.p); free(w.map); return rc;
}
static int vtx_pos(LpOpt *q, int64_t obj, const char *key, uint64_t p[2]) {      /* [line, column]. 0: it is not there, or wrong: q->rc */
    const int64_t x = ov_get(&q->d, obj, key);
    if (x < 0 || q->d.node[x].t == WJ_NULL) return 0;
    const WJNode *a = &q->d.node[x];
    if (a->t != WJ_ARR || a->n != 2 || a[1].t != WJ_INT || a[2].t != WJ_INT || a[1].v.i < 1 || a[2].v.i < 0) { lp_bad(q, key, "[line, column]"); return 0; }
    p[0] = (uint64_t)a[1].v.i; p[1] = (uint64_t)a[2].v.i; return 1;
}
static int vtx_range(VcolText *v, LpOpt *q, uint64_t *a, uint64_t *z) {      /* from, to: what is left out is the beginning or the end */
    uint64_t p[2]; *a = v->mark; *z = v->b->size;
    if (vtx_pos(q, q->x, "from", p)) q->rc = vtx_place(v, p[0], p[1], a, q->err, q->errlen);
    if (!q->rc && vtx_pos(q, q->x, "to", p)) q->rc = vtx_place(v, p[0], p[1], z, q->err, q->errlen);
    if (!q->rc && *z < *a) lp_bad(q, "to", "behind 'from'");
    return q->rc;
}
static int vtx_say(VcolText *v, const char *key, uint64_t at, WJBuf *o, char *err, size_t errlen) { VtxPos p; const int rc = vtx_where(v, at, &p, err, errlen); if (!rc) vu_f(o, "\"%s\":[%llu,%llu]", key, VU_U(p.line), VU_U(p.col)); return rc; }
static int vtx_find(VcolText *v, LpOpt *q, WJBuf *o) {
    VtxWant x; VtxOne hit = {UINT64_MAX, 0, 1}; const int back = lp_flag(q, "back"); uint64_t most = (uint64_t)lp_in(q, q->x, "most", 64 << 20, 1, INT64_MAX), p[2], at = back ? v->b->size : v->mark, next = 0; int rc = vtx_want(q, &x), done;
    if (rc) return rc;
    if (vtx_pos(q, q->x, "from", p)) rc = vtx_place(v, p[0], p[1], &at, q->err, q->errlen); else rc = q->rc;
    if (!rc && !back) { rc = vtx_each(v, &x, at, v->b->size, most, vtx_one, &hit, NULL, &next, q->err, q->errlen); done = next >= v->b->size; if (rc == 1) rc = VU_OK; }
    else {                                                            /* the last one of the window before `at`, then of the one before that */
        VtxWin w; memset(&w, 0, sizeof w); hit.one = 0; next = at;
        while (!rc && next > v->mark && most && hit.a == UINT64_MAX) {
            uint64_t base; const uint64_t lo = next - v->mark > HXE_BLOCK ? next - HXE_BLOCK : v->mark;
            if ((rc = vtx_back(v, lo, &base, q->err, q->errlen)) || (rc = vtx_win(v, base, next, x.fold, &w, q->err, q->errlen)) || (rc = vtx_hits(&w, &x, 0, vtx_one, &hit, q->err, q->errlen))) break;
            most -= most < next - base ? most : next - base; next = base;
        }
        done = next <= v->mark; free(w.u.p); free(w.map);
    }
    vtx_want_free(&x);
    if (rc) return rc;
    if (hit.a != UINT64_MAX) { vu_s(o, "{"); if (!(rc = vtx_say(v, "from", hit.a, o, q->err, q->errlen))) { vu_s(o, ","); rc = vtx_say(v, "to", hit.z, o, q->err, q->errlen); } vu_s(o, ","); if (!rc) rc = vtx_say(v, "next", back ? hit.a : hit.z, o, q->err, q->errlen); vu_s(o, "}"); }
    else if (done) vu_s(o, "{\"from\":null,\"to\":null,\"next\":null}");
    else { vu_s(o, "{\"from\":null,\"to\":null,"); rc = vtx_say(v, "next", next, o, q->err, q->errlen); vu_s(o, "}"); }
    return rc;
}
