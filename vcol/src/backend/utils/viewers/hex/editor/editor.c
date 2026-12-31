/* editor.c: see editor.h. Part of vcol.c, through ../hex.c, behind the Markdown editor, whose functions for files it uses */

/* ================================================================ reading through the pieces */

static uint32_t hxe_piece(VcolBytes *v, uint64_t at, uint64_t *in) {  /* the piece in which `at` lies; at the end: npiece */
    uint32_t i = at >= v->cat ? v->ci : 0; uint64_t from = at >= v->cat ? v->cat : 0;
    while (i < v->npiece && at - from >= v->piece[i].n) from += v->piece[i++].n;
    v->ci = i; v->cat = from; *in = at - from; return i;
}
static int hxe_read(VcolBytes *v, uint64_t at, uint8_t *p, uint64_t n, char *err, size_t errlen) {      /* exactly n bytes, all of them are there */
    uint64_t in;
    if (at > v->size || n > v->size - at) return vu_fail(err, errlen, VU_E_ARG, "there is nothing any more");
    for (uint32_t i = hxe_piece(v, at, &in); n; i++, in = 0) {
        const HxePiece *a = &v->piece[i]; const uint64_t have = a->n - in, take = have < n ? have : n;
        if (a->added) memcpy(p, v->added.p + a->at + in, (size_t)take);
        else for (uint64_t k = 0; k < take;) {
            const int64_t r = v9_pread(v->fd, p + k, (size_t)(take - k > 1u << 30 ? 1u << 30 : take - k), a->at + in + k);
            if (r < 0 && errno == EINTR) continue;
            if (r < 0) return VU_SYS(v->path);
            if (!r) return vu_fail(err, errlen, VU_E_CONFLICT, "%s: somebody else made the file shorter", v->path);
            k += (uint64_t)r;
        }
        p += take; n -= take;
    }
    return VU_OK;
}

/* ================================================================ changes */

static void hxe_put_pieces(VcolBytes *v, uint32_t i, uint32_t gone, const HxePiece *p, uint32_t n) {
    const uint32_t all = v->npiece - gone + n;
    if (all >= v->cpiece) { v->cpiece = all + all / 2 + 16; v->piece = (HxePiece *)edit_xrealloc(v->piece, (size_t)v->cpiece * sizeof *v->piece); }
    if (gone != n) memmove(v->piece + i + n, v->piece + i + gone, (size_t)(v->npiece - i - gone) * sizeof *v->piece);
    if (n) memcpy(v->piece + i, p, (size_t)n * sizeof *p);
    v->npiece = all; v->ci = 0; v->cat = 0;
    hx_sum_end(&v->sum); free(v->even); v->even = NULL;               /* a checksum or entropy that is being made is one of other bytes */
}
static void hxe_step_free(HxeStep *s) { free(s->more); free(s->many); }
static void hxe_moved(VcolBytes *v, int after, uint64_t at, uint64_t out, uint64_t in) { if (v->moved) v->moved(v->who, after, at, out, in); }
static void hxe_do(VcolBytes *v, uint64_t at, uint64_t gone, const uint8_t *p, uint64_t n, int typed, int64_t now) {      /* the place is checked, and steps that were taken back are gone */
    HxeStep s; uint64_t in, off; HxeStep *l = v->done ? &v->step[v->done - 1] : NULL; memset(&s, 0, sizeof s); hxe_moved(v, 0, at, gone, n);
    const uint32_t i = hxe_piece(v, at, &in); const HxePiece first = i < v->npiece ? v->piece[i] : (HxePiece){0, 0, 0}; const uint32_t j = hxe_piece(v, at + gone, &off);
    s.i = i; s.at = at; s.out = gone; s.in = n; s.ms = now; s.typed = typed;
    if (!in && i && n) {                                              /* typed behind what was typed: one piece */
        const HxePiece q = v->piece[i - 1];
        if (q.added && q.at + q.n == v->added.n) { s.i--; s.now[s.nnew] = q; s.now[s.nnew++].n += n; }
    }
    if (in) { s.now[s.nnew] = first; s.now[s.nnew++].n = in; }
    if (n && !(s.i < i)) { const HxePiece q = {1, v->added.n, n}; s.now[s.nnew++] = q; }
    if (off) { HxePiece q = v->piece[j]; q.at += off; q.n -= off; s.now[s.nnew++] = q; }
    s.nold = j - s.i + (off > 0);
    if (s.nold > 4) { s.more = (HxePiece *)edit_xmalloc((size_t)s.nold * sizeof *s.more); memcpy(s.more, v->piece + s.i, (size_t)s.nold * sizeof *s.more); } else memcpy(s.old, v->piece + s.i, (size_t)s.nold * sizeof *s.old);
    s.group = l && typed && l->typed && now >= l->ms && now - l->ms < HXE_TYPING && (l->at + l->in == at || at + gone == l->at) && v->saved != (int64_t)v->done ? l->group : v->group;
    if (n) wjb_put(&v->added, p, n);
    if (v->nstep == v->cstep) { v->cstep = v->cstep ? 2 * v->cstep : 64; v->step = (HxeStep *)edit_xrealloc(v->step, (size_t)v->cstep * sizeof *v->step); }
    v->step[v->nstep++] = s; v->done = v->nstep; v->size = v->size - gone + n;
    hxe_put_pieces(v, s.i, s.nold, s.now, s.nnew); hxe_moved(v, 1, at, gone, n);
}
/* many places at once, as one step: in order, none in another. p: the text that the hits point into */
static void hxe_many(VcolBytes *v, const HxeHit *h, uint32_t nh, const uint8_t *p, uint64_t n, int64_t now) {
    HxeStep s; uint64_t off, come, base = v->added.n; const uint64_t at = h[0].at, stop = h[nh - 1].at + h[nh - 1].n, out = stop - at; memset(&s, 0, sizeof s); come = out;
    for (uint32_t k = 0; k < nh; k++) come = come - h[k].n + h[k].len;
    hxe_moved(v, 0, at, out, come);
    uint32_t i = hxe_piece(v, at, &off), cap = 2 * nh + 16; HxePiece *o = (HxePiece *)edit_xmalloc((size_t)cap * sizeof *o); uint64_t here = at;
    s.i = i; s.at = at; s.out = out; s.in = come; s.ms = now; s.group = v->group;
    if (off) { o[s.nnew] = v->piece[i]; o[s.nnew++].n = off; }
    for (uint32_t k = 0; k <= nh; k++) {                              /* what stays before this hit, then the new bytes, then over the old ones */
        const uint64_t to = k < nh ? h[k].at : stop;
        for (int keep = 1; keep >= 0; keep--) {
            const uint64_t until = keep ? to : k < nh ? to + h[k].n : to;
            while (here < until) {
                const HxePiece q = v->piece[i]; const uint64_t l = q.n - off < until - here ? q.n - off : until - here;
                if (keep) { if (s.nnew + 3 > cap) { cap *= 2; o = (HxePiece *)edit_xrealloc(o, (size_t)cap * sizeof *o); } const HxePiece t = {q.added, q.at + off, l}; o[s.nnew++] = t; }
                here += l; off += l; if (off == q.n) { i++; off = 0; }
            }
            if (keep && k < nh && h[k].len) { if (s.nnew + 3 > cap) { cap *= 2; o = (HxePiece *)edit_xrealloc(o, (size_t)cap * sizeof *o); } const HxePiece t = {1, base + h[k].from, h[k].len}; o[s.nnew++] = t; }
        }
    }
    if (off) { HxePiece q = v->piece[i]; q.at += off; q.n -= off; o[s.nnew++] = q; }
    s.nold = i - s.i + (off > 0);
    if (s.nold > 4) { s.more = (HxePiece *)edit_xmalloc((size_t)s.nold * sizeof *s.more); memcpy(s.more, v->piece + s.i, (size_t)s.nold * sizeof *s.more); } else if (s.nold) memcpy(s.old, v->piece + s.i, (size_t)s.nold * sizeof *s.old);
    if (s.nnew > 4) s.many = o; else { if (s.nnew) memcpy(s.now, o, (size_t)s.nnew * sizeof *o); free(o); }
    if (n) wjb_put(&v->added, p, n);
    if (v->nstep == v->cstep) { v->cstep = v->cstep ? 2 * v->cstep : 64; v->step = (HxeStep *)edit_xrealloc(v->step, (size_t)v->cstep * sizeof *v->step); }
    v->step[v->nstep++] = s; v->done = v->nstep; v->size = v->size - out + come;
    hxe_put_pieces(v, s.i, s.nold, s.many ? s.many : s.now, s.nnew); hxe_moved(v, 1, at, out, come);
}
static void hxe_turn(VcolBytes *v, const HxeStep *s, int again) {     /* one step back, or once more */
    const uint64_t out = again ? s->out : s->in, in = again ? s->in : s->out;
    hxe_moved(v, 0, s->at, out, in);
    if (again) { hxe_put_pieces(v, s->i, s->nold, s->many ? s->many : s->now, s->nnew); v->done++; } else { hxe_put_pieces(v, s->i, s->nnew, s->more ? s->more : s->old, s->nold); v->done--; }
    v->size = v->size - out + in; hxe_moved(v, 1, s->at, out, in);
}
static int hxe_back(VcolBytes *v, int again, uint64_t *at, uint64_t *n) {
    if (again ? v->done == v->nstep : !v->done) return 0;
    const uint64_t g = v->step[again ? v->done : v->done - 1].group; uint64_t a = UINT64_MAX, z = 0;
    while (again ? v->done < v->nstep && v->step[v->done].group == g : v->done && v->step[v->done - 1].group == g) {
        const HxeStep *s = &v->step[again ? v->done : v->done - 1]; const uint64_t l = again ? s->in : s->out;
        hxe_turn(v, s, again); if (s->at < a) a = s->at; if (s->at + l > z) z = s->at + l;
    }
    if (z > v->size) z = v->size;
    v->step[v->done ? v->done - 1 : 0].typed = 0; *at = a; *n = z > a ? z - a : 0; return 1;
}
static int hxe_may(const VcolBytes *v, char *err, size_t errlen) {
    if (v->own) return vu_fail(err, errlen, VU_E_PERM, "%s: this is a file of Vcol. A byte changed by hand would break it, so it can only be looked at here", v->path);
    return v->change ? VU_OK : vu_fail(err, errlen, VU_E_PERM, "%s: it was opened to look at only", v->path);
}
/* bytes in one of the ways to say them: "hex", "text" with "as" (an encoding or a notation, utf-8 if nothing is said), "value" with "type" (u32be). 0 with q->rc 0: none of them is there */
static int hx_given(LpOpt *q, int64_t obj, WJBuf *o) {
    uint64_t nh = 0, nt = 0, at = 0; const uint8_t *h = mde_given(q, obj, "hex", &nh), *t = mde_given(q, obj, "text", &nt); const WJNode *val = lp_get(q, obj, "value"), *as = lp_get(q, obj, "as"), *type = lp_get(q, obj, "type");
    const char *name = as ? lp_node_text(q, as, "as") : NULL, *kind = type ? lp_node_text(q, type, "type") : NULL, *why = NULL;
    if (q->rc) return 0;
    if ((h != NULL) + (t != NULL) + (val != NULL) > 1) { q->rc = vu_fail(q->err, q->errlen, VU_E_ARG, "one of hex, text and value, not several"); return 0; }
    if ((as && !t) || (type && !val)) { q->rc = vu_fail(q->err, q->errlen, VU_E_ARG, "'as' goes with a text, 'type' with a value"); return 0; }
    if (h) why = hx_hex_get(h, nh, o);
    else if (t) {
        const HxEnc *e = hx_enc_find(name ? name : "utf-8"); const HxForm *f = name && !e ? hx_form_find(name) : NULL;
        if (!e && !f) { lp_bad(q, "as", "an encoding or a notation that 'views' names"); return 0; }
        why = e ? hx_from_text(e, t, nt, o, &at) : f->get(t, nt, o);
        if (why && e) { q->rc = vu_fail(q->err, q->errlen, VU_E_DATA, "%s: %s, at byte %llu of the text", name ? name : "utf-8", why, VU_U(at)); return 0; }
    } else if (val) {
        char num[32]; const char *s = NULL; int known = 0;
        if (val->t == WJ_INT) { snprintf(num, sizeof num, "%lld", (long long)val->v.i); s = num; } else s = lp_node_text(q, val, "value");      /* longer ones and fractions as text, so that nothing is rounded on the way */
        if (!s) return 0;
        if (kind) why = hx_typed(kind, s, o, &known);
        if (!known) { lp_bad(q, "type", "a number like u8, i16le, u32be, f64le, leb128, uleb128, bits, or a time like unix32le, filetime, ole, dos"); return 0; }
    } else return 0;
    if (why) { q->rc = vu_fail(q->err, q->errlen, VU_E_ARG, "%s", why); return 0; }
    return 1;
}
static int hxe_look(VcolBytes *v, HxeLook *l, char *err, size_t errlen);
/* Several changes, all of them or none. What was taken back before waits aside until all are done */
static void hxe_try(VcolBytes *v, HxeTry *t) {
    t->was = v->done; t->nold = v->nstep - v->done; t->saved = v->saved; t->added = v->added.n; t->old = t->nold ? (HxeStep *)edit_xmalloc((size_t)t->nold * sizeof *t->old) : NULL;
    if (t->nold) memcpy(t->old, v->step + v->done, (size_t)t->nold * sizeof *t->old);
    v->nstep = v->done; v->group++; if (t->saved > (int64_t)t->was) v->saved = -1;
}
static int hxe_tried(VcolBytes *v, HxeTry *t, int rc) {
    if (rc || (t->nold && v->done == t->was)) {                       /* wrong, or nothing was changed */
        while (v->done > t->was) { HxeStep *s = &v->step[v->done - 1]; hxe_turn(v, s, 0); hxe_step_free(s); }
        if (t->nold) memcpy(v->step + t->was, t->old, (size_t)t->nold * sizeof *t->old);
        v->nstep = t->was + t->nold; v->saved = t->saved; v->added.n = t->added; free(t->old); return rc;
    }
    for (uint32_t k = 0; k < t->nold; k++) hxe_step_free(&t->old[k]);
    free(t->old); return VU_OK;
}
static int hxe_change(VcolBytes *v, LpOpt *q) {
    const int64_t x = ov_get(&q->d, q->x, "changes"); const int typed = lp_flag(q, "typed"), insert = lp_flag(q, "insert"); int rc = hxe_may(v, q->err, q->errlen);
    if (rc || q->rc) return rc ? rc : q->rc;
    if (x < 0 || q->d.node[x].t != WJ_ARR || !q->d.node[x].n) return lp_bad(q, "changes", "a list of changes");
    if (!v->was.known && !v->nstep && v->fsize <= HXE_LOOK && (rc = hxe_look(v, &v->was, q->err, q->errlen))) return rc;
    const uint32_t m = q->d.node[x].n; const int64_t now = (int64_t)sys_mono_ms(); uint64_t at = (uint64_t)x + 1; HxeTry t;
    hxe_try(v, &t);
    for (uint32_t k = 0; k < m && !rc; k++, at = wj_next(&q->d, at)) {
        WJBuf b = {NULL, 0, 0};
        if (q->d.node[at].t != WJ_OBJ) { rc = lp_bad(q, "changes", "a list of {at, n, hex | text | value}"); break; }
        if ((rc = lp_known(q, (int64_t)at, " at n hex text as value type "))) break;
        const int64_t from = lp_in(q, (int64_t)at, "at", -1, 0, INT64_MAX), given = lp_in(q, (int64_t)at, "n", -1, 0, INT64_MAX);
        hx_given(q, (int64_t)at, &b);
        const uint64_t place = (uint64_t)from; uint64_t n = given < 0 ? b.n : (uint64_t)given;
        if (q->rc) rc = q->rc;
        else if (from < 0 || place > v->size) rc = vu_fail(q->err, q->errlen, VU_E_ARG, "change %u: there is no such place", k + 1);
        else {
            if (given < 0 && insert && n > v->size - place) n = v->size - place;      /* over the end */
            if (n > v->size - place) rc = vu_fail(q->err, q->errlen, VU_E_ARG, "change %u: it reaches beyond the end; 'insert' allows that the file becomes longer", k + 1);
            else if (n != b.n && !insert) rc = vu_fail(q->err, q->errlen, VU_E_ARG, "change %u: %llu bytes in the place of %llu would move everything behind them; 'insert' allows it", k + 1, VU_U(b.n), VU_U(n));
            else if (v->added.n + b.n > HXE_ADDED) rc = vu_fail(q->err, q->errlen, VU_E_LIMIT, "more than %u MB were typed or pasted: save first", HXE_ADDED >> 20);
            else if (v->nstep >= HXE_STEPS) rc = vu_fail(q->err, q->errlen, VU_E_LIMIT, "too many changes: save first");
            else if (n || b.n) hxe_do(v, place, n, b.p, b.n, typed && m == 1, now);
        }
        free(b.p);
    }
    return hxe_tried(v, &t, rc);
}

/* ================================================================ before saving: is something lost that nobody meant? */

static int hxe_look(VcolBytes *v, HxeLook *l, char *err, size_t errlen) {
    uint8_t *p = (uint8_t *)edit_xmalloc(HXE_BLOCK + 8); uint32_t have = 0; int cr = 0, rc = VU_OK;
    memset(l, 0, sizeof *l); l->utf8 = 1;
    for (uint64_t at = 0; at < v->size && !rc;) {
        const uint64_t n = v->size - at < HXE_BLOCK ? v->size - at : HXE_BLOCK;
        if ((rc = hxe_read(v, at, p + have, n, err, errlen))) break;
        if (!at) l->mark = n > 2 && !memcmp(p, "\xEF\xBB\xBF", 3);
        for (uint64_t k = have; k < have + n; k++) { if (p[k] == '\n') { if (cr) { l->crlf++; l->cr--; } else l->lf++; } else if (p[k] == '\r') l->cr++; cr = p[k] == '\r'; }
        at += n;
        uint64_t all = have + n, end = all; uint32_t i = 1;           /* a character that goes on in the next block waits */
        while (at < v->size && i < 4 && i <= all) { const uint8_t c = p[all - i]; if ((c & 0xC0) == 0x80) { i++; continue; } if (c >= 0xC0 && (c >= 0xF0 ? 4u : c >= 0xE0 ? 3u : 2u) > i) end = all - i; break; }
        if (l->utf8 && !wj_utf8(p, end)) l->utf8 = 0;
        have = (uint32_t)(all - end); memmove(p, p + end, have);
    }
    free(p); l->known = !rc; return rc;
}
static int hxe_mixed(const HxeLook *l) { return (l->lf != 0) + (l->crlf != 0) + (l->cr != 0) > 1; }
static int hxe_check(VcolBytes *v, WJBuf *o, char *err, size_t errlen) {
    HxeLook now; const int can = v->was.known && v->size <= HXE_LOOK; int any = 0, rc;
    if (can && (rc = hxe_look(v, &now, err, errlen))) return rc;
    vu_s(o, can || v->saved == (int64_t)v->done ? "{\"checked\":true,\"warnings\":[" : "{\"checked\":false,\"warnings\":[");
    if (can) {
        if (v->was.utf8 && !now.utf8) vu_s(o, any++ ? "," : ""), vu_q(o, "it was text in UTF-8 and is not any more");
        if (v->was.mark != now.mark) vu_s(o, any++ ? "," : ""), vu_q(o, now.mark ? "a byte order mark has come to the beginning" : "the byte order mark at the beginning is gone");
        if (v->was.utf8 && now.utf8 && !hxe_mixed(&v->was) && hxe_mixed(&now)) vu_s(o, any++ ? "," : ""), vu_q(o, "the line ends are of several kinds now");
    }
    vu_s(o, "]}"); return VU_OK;
}

/* ================================================================ the file */

static int hxe_own(const uint8_t *p, uint64_t n) {                    /* a file that Vcol made, by its first bytes and not by its name */
    static const char *const first[] = {"VCOLPROT", "VCOLBOX1", "VCOLPLN1", "vcol.ptn.lku", "vcol.ver.lku"};
    if (n >= VCOL_HDR_MAGIC_LEN && vcol_hdr_magic_ok(p)) return 1;
    for (size_t k = 0; k < sizeof first / sizeof *first; k++) if (n >= strlen(first[k]) && !memcmp(p, first[k], strlen(first[k]))) return 1;
    return 0;
}
static int hxe_open(VcolBytes *v, char *err, size_t errlen) {         /* v->path: without links */
    V9Stat st; uint8_t head[128];
    if (v9_stat(v->path, &st)) return VU_SYS(v->path);
    if (!V9_ISREG(st.st_mode)) return vu_fail(err, errlen, VU_E_ARG, "%s: this is no ordinary file", v->path);      /* before it is opened: a pipe would wait, a device would do something */
    if ((v->fd = v9_open(v->path, (O_RDONLY | O_CLOEXEC) | O_BINARY)) < 0) return VU_SYS(v->path);
    int rc = v9_fstat(v->fd, &st) ? VU_SYS(v->path) : !V9_ISREG(st.st_mode) ? vu_fail(err, errlen, VU_E_ARG, "%s: this is no ordinary file", v->path) : VU_OK;
    if (!rc) {
        const HxePiece all = {0, 0, (uint64_t)st.st_size};
        v->file = mde_file(&st); v->size = v->fsize = (uint64_t)st.st_size; v->npiece = 0; hxe_put_pieces(v, 0, 0, &all, v->size > 0);
        const uint64_t n = v->size < sizeof head ? v->size : sizeof head;
        if (!(rc = hxe_read(v, 0, head, n, err, errlen))) v->own = hxe_own(head, n);
    }
    if (rc) { v9_close_fd(v->fd); v->fd = -1; }
    return rc;
}
static void hxe_forget(VcolBytes *v) { for (uint32_t k = 0; k < v->nstep; k++) hxe_step_free(&v->step[k]); v->nstep = v->done = 0; v->saved = 0; v->added.n = v->told = 0; }
/* the bytes as they are now into a file beside, then in the place of the old one. old: whose place it takes, NULL: none. like: whose owner and rights it gets, NULL: those of a new file */
static int hxe_write(VcolBytes *v, const char *path, const V9Stat *old, const V9Stat *like, char *err, size_t errlen) {
    VuStage s; const uint64_t room = cln_space(path);
    if (room < v->size || room - v->size < 1u << 20) return vu_fail(err, errlen, VU_E_FULL, "%s: a second copy of %llu bytes is needed for a moment, and there is no room for it on the disk", path, VU_U(v->size));
    int rc = vu_stage_open(path, &s, err, errlen);
    if (rc) return rc;
    const int fd = v9_open(s.tmp, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, like ? 0600 : 0644);
    if (fd < 0) rc = VU_SYS(s.tmp);
    else {
        uint8_t *p = (uint8_t *)edit_xmalloc(HXE_BLOCK); WJBuf o = {NULL, 0, 0}; uint64_t at = 0, to = 0;
#ifndef _WIN32
        if (like) {
            unsigned m = (unsigned)like->st_mode & 0777u;
            if (fchown(fd, like->st_uid, like->st_gid) && fchown(fd, (uid_t)-1, like->st_gid)) m &= ~070u;
            if (fchmod(fd, (mode_t)m)) rc = VU_SYS(s.tmp);
        }
#endif
        while (!rc && (at < v->size || (v->via && !to && !at))) {
            const uint64_t n = v->size - at < HXE_BLOCK ? v->size - at : HXE_BLOCK; const int none = !v->size;
            if (n && (rc = hxe_read(v, at, p, n, err, errlen))) break;
            at += n; o.n = 0;
            if (v->via && (rc = v->via->more(v->via, p, n, at == v->size, &o, err, errlen))) break;
            const uint8_t *w = v->via ? o.p : p; const uint64_t l = v->via ? o.n : n;
            if (l && wall(fd, w, l, to)) rc = VU_SYS(s.tmp);
            to += l; if (none) break;
        }
        free(p); free(o.p);
        if (v9_close_fd(fd) && !rc) rc = VU_SYS(s.tmp);
    }
    if (!rc && old) {                                                 /* it took a while: is the old one still what it was? */
        V9Stat st; const MdeFile a = mde_file(old);
        if (v9_stat(path, &st)) rc = VU_SYS(path); else { const MdeFile b = mde_file(&st); if (mde_other(&a, &b)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: somebody else changed it while it was saved. Nothing was written", path); }
    }
    if (rc) { vu_stage_abort(&s); return rc; }
    return vu_commit(&s, old ? VU_REPLACE : VU_CREATE, NULL, 1, err, errlen);
}
static int hxe_backup(const char *real, const V9Stat *old, int replace, char *err, size_t errlen) {      /* NAME.bak: the file as it lies there */
    VcolBytes c; V9Stat st; W5Lock l = {-1, -1}; memset(&c, 0, sizeof c); c.path = (char *)(uintptr_t)real; c.fd = -1;
    char *bak = vu_join(real, ".bak"); int rc = hxe_open(&c, err, errlen);
    if (!rc && lock_name(bak, &l, err, errlen)) { rc = vu_classify(0, err); if (!rc) rc = VU_E_IO; }
    else if (!rc) {
        const int there = !v9_stat(bak, &st);
        if (there && !replace) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already. 'replace' takes its place", bak);
        else if (there && !V9_ISREG(st.st_mode)) rc = vu_fail(err, errlen, VU_E_ARG, "%s: this is no ordinary file", bak);
        else rc = hxe_write(&c, bak, there ? &st : NULL, old, err, errlen);      /* a copy is not open to more people than the file */
        w5box_unlock(&l);
    }
    if (c.fd >= 0) v9_close_fd(c.fd);
    free(c.piece); free(bak); return rc;
}
static int hxe_save(VcolBytes *v, LpOpt *q) {
    char *err = q->err, *real; const size_t errlen = q->errlen; const char *path = lp_text(q, "path"); V9Stat st; W5Lock l = {-1, -1}; memset(&st, 0, sizeof st);
    const int backup = lp_flag(q, "backup"), replace = lp_flag(q, "replace"), links = lp_flag(q, "links"), anyway = lp_flag(q, "anyway"); int rc = q->rc;
    if (!rc && path && !*path) rc = lp_bad(q, "path", "a name");
    if (rc || (rc = hxe_may(v, err, errlen))) return rc;
    if (!(real = mde_real(path ? path : v->path))) { if (errno != ENOENT) return VU_SYS(path ? path : v->path); real = vu_dup(path ? path : v->path, strlen(path ? path : v->path)); }
    const int own = !strcmp(real, v->path);
    if (lock_name(real, &l, err, errlen)) { rc = vu_classify(0, err); free(real); return rc ? rc : VU_E_IO; }
    const int there = !v9_stat(real, &st);
    if (!there && errno != ENOENT) rc = VU_SYS(real);
    else if (there && !V9_ISREG(st.st_mode)) rc = vu_fail(err, errlen, VU_E_ARG, "%s: this is no ordinary file", real);
    else if (there && !(st.st_mode & 0222)) rc = vu_fail(err, errlen, VU_E_PERM, "%s: it may only be read", real);
    else if (own && !anyway) {
        const MdeFile now = mde_file(&st);
        if (v->fresh) { if (there) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: somebody else has made it meanwhile. 'anyway' takes its place", real); }
        else if (!there) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: it is gone. 'anyway' makes it again", real);
        else if (mde_other(&now, &v->file)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: somebody else changed it since it was opened. Save under another name, or with 'anyway'", real);
    } else if (there && !own && !replace) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", real);
#ifndef _WIN32
    const int names = there && st.st_nlink > 1;
    if (!rc && names && !links) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: the file has %llu names. Saved with 'links', only this one gets the new bytes", real, VU_U(st.st_nlink));
#else
    const int names = 0; (void)links;
#endif
    if (!rc && there && !own) {                                       /* bytes from here never take the place of a file of Vcol */
        uint8_t head[128]; const int fd = v9_open(real, (O_RDONLY | O_CLOEXEC) | O_BINARY); const int64_t n = fd < 0 ? -1 : v9_pread(fd, head, sizeof head, 0);
        if (n < 0) rc = VU_SYS(real); else if (hxe_own(head, (uint64_t)n)) rc = vu_fail(err, errlen, VU_E_PERM, "%s: this is a file of Vcol, it is not replaced", real);
        if (fd >= 0) v9_close_fd(fd);
    }
    if (!rc && there && backup) rc = hxe_backup(real, &st, replace, err, errlen);
    if (!rc) rc = hxe_write(v, real, there ? &st : NULL, there ? &st : NULL, err, errlen);
    if (!rc) {
        char *full = mde_real(real); char no[8];
        free(v->path); v->path = full ? full : real; if (full) free(real);
        real = NULL; v->fresh = 0;
        /* The old bytes stay open: so the pieces still fit, and changes can be taken back beyond saving. Not for large files, whose place on the disk would stay used, and not when others may still write into them */
        if (v->fsize <= HXE_KEEP && !names && !v->via) { v->saved = (int64_t)v->done; if (!v9_stat(v->path, &st)) v->file = mde_file(&st); }
        else { if (v->fd >= 0) { v9_close_fd(v->fd); } v->fd = -1; hxe_forget(v); rc = hxe_open(v, err, errlen); }
        memset(&v->was, 0, sizeof v->was); v->told = v->added.n;
        if (!rc && v->size <= HXE_LOOK) (void)!hxe_look(v, &v->was, no, sizeof no);      /* what the next warnings compare with */
    }
    w5box_unlock(&l); free(real); return rc;
}
static void hxe_state(VcolBytes *v, WJBuf *o) {
    V9Stat st; int outside = !v->fresh; const int changed = v->saved != (int64_t)v->done;
    if (!v->fresh && !v9_stat(v->path, &st)) { const MdeFile f = mde_file(&st); outside = mde_other(&f, &v->file); }
    vu_s(o, "{\"path\":"); wj_quote((const uint8_t *)v->path, strlen(v->path), 0, o);
    vu_f(o, ",\"size\":%llu,\"change\":%s,\"own\":%s,\"changed\":%s,\"undo\":%s,\"redo\":%s,\"outside\":%s}", VU_U(v->size), v->change && !v->own ? "true" : "false", v->own ? "true" : "false", changed ? "true" : "false", v->done ? "true" : "false", v->done < v->nstep ? "true" : "false", outside ? "true" : "false");
}
static void hxe_new(VcolBytes *v, uint64_t at, uint64_t n, WJBuf *o) {      /* the stretches of a window that were typed since the file was opened or saved: [[at,n],..] */
    uint64_t in; int any = 0; const uint64_t end = at + n;
    vu_s(o, "[");
    for (uint32_t i = hxe_piece(v, at, &in); i < v->npiece && at < end; i++, in = 0) { const uint64_t l = v->piece[i].n - in, k = l < end - at ? l : end - at, a = v->piece[i].at + in, old = a < v->told ? v->told - a : 0; if (v->piece[i].added && old < k) vu_f(o, any++ ? ",[%llu,%llu]" : "[%llu,%llu]", VU_U(at + old), VU_U(k - old)); at += k; }
    vu_s(o, "]");
}
