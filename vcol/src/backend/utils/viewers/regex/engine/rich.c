/* rich.c: looks at more than one character, \1, (?> ) and *+. Part of run.c
 *
 * A look, (?=..) (?!..) (?<=..) (?<!..), is a pattern of its own. It goes once over the text (behind: forward, ahead: backward) and leaves a bit for each place: is it true there? So looks cost text times pattern, like all else, and
 * the search then only asks for the bit.
 *
 * With \1 no such bound is known to anybody. Those patterns, and (?> ) and *+, are tried from one place after the other. What was tried once at a place, with the same groups, is remembered and not tried again; and there is a number
 * of steps, RGX_TRIES and RGX_GRANT more for each character. When they are used up the search ends with VCOL_RX_LIMIT: it says that it does not know, instead of running for hours.
 *
 * Both begin only where the loose pattern (without the looks, and with anything in the place of \1) says that a hit could begin: that one runs at the full speed of the automaton. */
#ifndef RGX_TRIES
#define RGX_TRIES (1ll << 24)                                          /* less than a second */
#endif
#define RGX_GRANT 64
#define RGX_MEMO (1u << 21)                                           /* entries of 16 bytes, at most */
typedef struct { uint32_t pc, n; uint8_t kind; uint64_t pos, old; } RgxWay;      /* kind 0: go on at pc, 1: put old back into slot pc, 2: a repeat gives one back, 3: a repeat takes one more */
typedef struct { uint64_t a, b; } RgxSeen;
struct RgxRich {
    uint64_t *bits, cbits, nbits; const uint8_t *p, *bits_p; uint64_t n, bits_n; RgxDfa *look; VcolRegexRun *loose; uint64_t tries, gain, spent; int no_loose;
    RgxWay *way; uint32_t nway, cway; uint64_t *slot; RgxSeen *seen; uint32_t cseen, nseen; uint64_t id; int64_t left;
};

/* ---------------------------------------------------------------- made once */
static int rgx_no_ends(const RgxParse *q) {                           /* 1: no set of the pattern has \n */
    for (uint32_t k = 0; k < q->n; k++) if (q->node[k].t == RGN_SET) { const RgxSpan *s = &q->set[q->node[k].a]; for (uint32_t i = 0; i < s->n; i++) if (q->range[s->at + i][0] <= '\n' && q->range[s->at + i][1] >= '\n') return 0; }
    return 1;
}
/* numbers the looks, inner ones first. What k has in it: 1 something that needs trying, 2 groups, 4 looks at more than one character, 8: they are too many or too large */
static int rgx_number(VcolRegex *re, RgxParse *q, uint32_t k) {
    int in = 0; const uint8_t t = q->node[k].t; for (uint32_t c = q->node[k].kid; c; c = q->node[c].next) in |= rgx_number(re, q, c);
    if (t == RGN_REF || t == RGN_ATOMIC) return in | 1;
    if (t == RGN_GROUP) return in | 2;
    if (t != RGN_AROUND) return in;
    RgxNode *a = &q->node[k]; const int behind = a->a == RGL_BEHIND || a->a == RGL_NOT_BEHIND; const uint64_t w = rgx_widest(q, re->enc, a->kid);
    a->max = (in & 2) != 0; a->min = RGX_INF; if (behind) re->behind = rgx_plus_n(re->behind, w); else re->ahead = rgx_plus_n(re->ahead, w);
    if (in & 1) return in | 4;
    if (re->naround == RGX_LOOKS) return in | 8;
    a->min = re->naround; const uint32_t body = a->kid; RgxAround *o = &re->around[re->naround++]; o->behind = behind; o->nested = (in & 4) != 0;
    const uint32_t end = rgx_node(q, RGN_HIT, 0, 0), top = rgx_node(q, RGN_CAT, 0, body); q->node[body].next = end;      /* a body stands alone, so its next is free */
    const int ok = rgx_program(q, top, !behind, RGX_STRICT, 0, &o->p); q->node[body].next = 0; return in | 4 | (ok ? 0 : 8);
}
static void rgx_dirty(VcolRegex *re) {
    const RgxProg *g = &re->go; re->dirty = (uint8_t *)edit_xcalloc((size_t)g->n + 1);
    for (int more = 1; more; ) {
        more = 0;
        for (uint32_t k = g->n; k-- > 0; ) {
            if (re->dirty[k]) continue;
            const RgxIns *i = &g->i[k]; const int on = i->op != RGO_JUMP && i->op != RGO_SPLIT && i->op != RGO_HIT;
            if (i->op == RGO_REF || (on && re->dirty[k + 1]) || ((i->op == RGO_SPLIT || i->op == RGO_JUMP || i->op == RGO_SUB) && re->dirty[i->x]) || (i->op == RGO_SPLIT && re->dirty[i->y])) re->dirty[k] = 1, more = 1;
        }
    }
}
static int rgx_rich_make(VcolRegex *re, RgxParse *q, uint32_t top, uint32_t any) {
    int some = 0; for (uint32_t k = 1; k < q->n && !some; k++) some = q->node[k].t == RGN_REF || q->node[k].t == RGN_AROUND || q->node[k].t == RGN_ATOMIC;
    if (!some) return 0;
    re->rich = 1; re->around = (RgxAround *)edit_xcalloc(RGX_LOOKS * sizeof *re->around); const int in = rgx_number(re, q, top); if (in & 8) return -1;
    re->hard = in & 1; VcolRegex *l = re->loose = (VcolRegex *)edit_xcalloc(sizeof *l); l->enc = re->enc; l->flags = re->flags; l->npattern = 1;
    if (!rgx_program(q, top, 0, re->hard ? RGX_FULL : RGX_STRICT, any, &re->go) || (!re->hard && !rgx_program(q, top, 0, RGX_FULL, any, &re->full))) return -1;
    if (!rgx_program(q, top, 0, RGX_LOOSE, any, &l->go) || !rgx_program(q, top, 1, RGX_LOOSE, any, &l->back)) return -1;
    if (re->hard) {
        rgx_dirty(re); uint8_t *is = (uint8_t *)edit_xcalloc((size_t)q->ngroup + 1); re->ref = (uint32_t *)edit_xmalloc(((size_t)q->ngroup + 1) * 4);
        for (uint32_t k = 0; k < re->go.n; k++) if (re->go.i[k].op == RGO_REF && !is[re->go.i[k].x]) { is[re->go.i[k].x] = 1; re->ref[re->nref++] = re->go.i[k].x; }
        free(is);
    }
    return 1;
}
static void rgx_rich_new(VcolRegexRun *r) {
    const VcolRegex *re = r->re; struct RgxRich *z = r->rich = (struct RgxRich *)edit_xcalloc(sizeof *z); z->left = RGX_TRIES; z->id = 1; z->loose = vcol_regex_run(re->loose);
    z->look = (RgxDfa *)edit_xcalloc((re->naround + 1) * sizeof *z->look); z->slot = (uint64_t *)edit_xmalloc(((size_t)re->ngroup + 1) * 16);
    for (uint32_t k = 0; k < re->naround; k++) if (!re->around[k].nested) rgx_dfa_init(&z->look[k], re, &re->around[k].p, !re->around[k].behind, 1);
}
static void rgx_rich_free(VcolRegexRun *r) {
    struct RgxRich *z = r->rich; for (uint32_t k = 0; k < r->re->naround; k++) rgx_dfa_free(&z->look[k]);
    vcol_regex_run_free(z->loose); free(z->bits); free(z->look); free(z->way); free(z->slot); free(z->seen); free(z);
}
/* another text: nothing that is known about the last one counts */
static void rgx_fresh(VcolRegexRun *r) {
    r->lit_p = NULL; struct RgxRich *z = r->rich; if (!z) return;
    z->p = z->bits_p = NULL; z->id++; rgx_fresh(z->loose);
    if (z->nseen > 512) { free(z->seen); z->seen = NULL; z->cseen = z->nseen = 0; }
    if (z->cbits > 1u << 17) { free(z->bits); z->bits = NULL; z->cbits = 0; }
}

/* ---------------------------------------------------------------- looks: a bit for each place */
static void rgx_bits(VcolRegexRun *r, const VcolRegexText *t0) {
    const VcolRegex *re = r->re; struct RgxRich *z = r->rich; RgxSim *m = &r->sim; if (!re->naround || (z->bits_p == t0->p && z->bits_n == t0->n && t0->p)) return;
    VcolRegexText t = *t0; t.more = 0; z->nbits = (t.n >> 6) + 1; const uint64_t need = z->nbits * re->naround; if (need > z->cbits) { free(z->bits); z->bits = (uint64_t *)edit_xmalloc((size_t)need * 8); z->cbits = need; }
    memset(z->bits, 0, (size_t)need * 8); z->bits_p = t.p; z->bits_n = t.n; m->bits = z->bits; m->nbits = z->nbits; m->t = &t; m->full = 0;
    for (uint32_t k = 0; k < re->naround; k++) {
        const RgxAround *a = &re->around[k]; RgxDfa *d = &z->look[k]; uint64_t *o = z->bits + k * z->nbits, p = a->behind ? 0 : t.n; uint32_t w, side = a->behind ? rgx_left(re, &t, p, &w) : rgx_right(re, &t, p, &w);
        if (a->nested) {                                              /* the automaton knows characters only, no bits */
            m->starts = 0; m->slots = 0; m->all = 1; m->cur.n = 0;
            for (;;) {
                const uint32_t c = a->behind ? rgx_right(re, &t, p, &w) : rgx_left(re, &t, p, &w); rgx_step(m, &a->p, !a->behind, side, c, 1, p);
                if (m->hit) o[p >> 6] |= 1ull << (p & 63);
                if (!w) break;
                rgx_swap(m); side = c; p = a->behind ? p + w : p - w;
            }
            continue;
        }
        uint32_t v = rgx_dfa_start(r, d, side);
        for (;;) {
            const uint32_t c = a->behind ? rgx_right(re, &t, p, &w) : rgx_left(re, &t, p, &w); uint32_t x = d->tr[(v & RGX_ID) + c]; if (x == RGX_NEW) x = rgx_dfa_make(r, d, v, c, p);
            if (x & RGX_HITS) o[p >> 6] |= 1ull << (p & 63);
            if (!w) break;
            v = x; p = a->behind ? p + w : p - w;
        }
    }
    m->t = t0;
}
/* up to where is everything decided, when the text goes on */
static uint64_t rgx_sure(const VcolRegex *re, const VcolRegexText *t) {
    if (!t->more) return t->n;
    uint64_t a = 0, b = 0; if (re->ahead < t->n && re->ahead + 8 < t->n) a = t->n - re->ahead - 8;
    if (re->in_line == 1) { b = t->n; while (b && t->p[b - 1] != '\n') b--; }      /* no look goes over the end of a line */
    return a > b ? a : b;
}
/* nothing is open at p: as rgx_skip */
static int rgx_lead(VcolRegexRun *r, const VcolRegexText *t, uint64_t p, uint64_t *to) {
    struct RgxRich *z = r->rich; if (z->no_loose) return rgx_skip(r, t, p, to);
    VcolRegexHit h; const int f = rgx_find(z->loose, t, p, 0, &h); if (f == VCOL_RX_NONE) { *to = p; return RGX_NOTHING; }
    *to = f == VCOL_RX_HIT ? h.from : h.again; z->tries++; z->gain += *to - p; z->spent += (f == VCOL_RX_HIT ? h.to : t->n) - p;
    if (z->tries >= 64 && 4 * z->gain < z->spent + 16 * z->tries) z->no_loose = 1;      /* it fits nearly everywhere */
    return 0;
}

/* ---------------------------------------------------------------- without \1: the plain walk of run.c, with bits */
static int rgx_rich_walk(VcolRegexRun *r, const VcolRegexText *t, uint64_t from, int only, VcolRegexHit *h) {
    const VcolRegex *re = r->re; RgxSim *m = &r->sim; const uint64_t sure = rgx_sure(re, t); uint64_t p = from, quiet = from; uint32_t w, left = rgx_left(re, t, p, &w); int found = 0; m->cur.n = 0;
    for (;;) {
        if (!m->cur.n) {
            if (found) break;
            uint64_t q; const int s = rgx_lead(r, t, p, &q); quiet = q;
            if (s == RGX_NOTHING) return VCOL_RX_NONE;
            if (s) { h->again = q; return VCOL_RX_MORE; }
            if (q > p) { p = q; left = rgx_left(re, t, p, &w); }
            if (t->more && p >= sure) { h->again = p; return VCOL_RX_MORE; }
            rgx_bits(r, t); m->t = t; m->starts = 1; m->slots = 0; m->all = 0; m->full = 0; m->cur.n = 0; m->bits = r->rich->bits; m->nbits = r->rich->nbits;
        }
        const uint32_t c = t->more && p >= sure ? RGX_END : rgx_right(re, t, p, &w);
        if (c == RGX_END) { h->again = found ? h->from : m->cur.n ? m->cur.p[0].start : quiet; return VCOL_RX_MORE; }
        rgx_step(m, &re->go, 0, left, c, !found, p);
        if (m->hit) { found = 1; h->from = m->hit_start; h->to = p; h->which = m->hit_which; if (only) return VCOL_RX_HIT; }
        if (c == re->nclass) break;
        rgx_swap(m); left = c; p += w;
    }
    return found ? VCOL_RX_HIT : VCOL_RX_NONE;
}

/* ---------------------------------------------------------------- one try from one place */
typedef struct { const RgxProg *g; const VcolRegexText *t; uint64_t sure; uint32_t which; } RgxTry;
static uint32_t rgx_near(const VcolRegex *re, const RgxTry *y, uint64_t p, uint32_t *w) { if (y->t->more && p >= y->sure) { *w = 0; return RGX_END; } return rgx_right(re, y->t, p, w); }
static uint64_t rgx_mix(uint64_t h, uint64_t v) { h = (h ^ v) * 0x9E3779B97F4A7C15ull; return h ^ h >> 29; }
/* 1: this step was tried at this place already, by the same try, with the same groups. As far as it can matter: a step from which no \1 is reached does not ask for groups */
static int rgx_seen(VcolRegexRun *r, uint64_t id, uint32_t pc, uint64_t pos) {
    const VcolRegex *re = r->re; struct RgxRich *z = r->rich; uint64_t a = rgx_mix(rgx_mix(rgx_mix(0x243F6A8885A308D3ull, id), pc), pos), b = rgx_mix(rgx_mix(rgx_mix(0x13198A2E03707344ull, pos), id), pc);
    if (re->hard && re->dirty[pc]) for (uint32_t k = 0; k < re->nref; k++) for (int j = 0; j < 2; j++) { const uint64_t v = z->slot[2 * re->ref[k] + (uint32_t)j]; a = rgx_mix(a, v); b = rgx_mix(b, v + 1); }
    b ^= b >> 32; a |= 1;
    z->left -= 3; if (2 * (z->nseen + 1) > z->cseen) {
        if (z->cseen >= RGX_MEMO) { memset(z->seen, 0, z->cseen * sizeof *z->seen); z->nseen = 0; }      /* it only costs time to forget */
        else {
            const uint32_t had = z->cseen; RgxSeen *old = z->seen; z->cseen = had ? 2 * had : 256; z->seen = (RgxSeen *)edit_xcalloc(z->cseen * sizeof *z->seen);
            for (uint32_t k = 0; k < had; k++) if (old[k].a) { uint32_t i = (uint32_t)old[k].b & (z->cseen - 1); while (z->seen[i].a) i = (i + 1) & (z->cseen - 1); z->seen[i] = old[k]; }
            free(old);
        }
    }
    uint32_t i = (uint32_t)b & (z->cseen - 1); for (; z->seen[i].a; i = (i + 1) & (z->cseen - 1)) if (z->seen[i].a == a && z->seen[i].b == b) return 1;
    z->seen[i] = (RgxSeen){a, b}; z->nseen++; return 0;
}
static void rgx_way(struct RgxRich *z, RgxWay w) { if (z->nway == z->cway) { z->cway = z->cway ? 2 * z->cway : 64; z->way = (RgxWay *)edit_xrealloc(z->way, (size_t)z->cway * sizeof *z->way); } z->way[z->nway++] = w; }
static int rgx_alike(const VcolRegex *re, uint32_t a, uint32_t b, int ascii) {      /* but for capital and small */
    if (a == b) return 1;
    if (a < 128 && b < 128) return (a | 32) == (b | 32) && (a | 32) >= 'a' && (a | 32) <= 'z';
    if (ascii || re->enc == 1 || a >= RGX_ODD || b >= RGX_ODD) return 0;
    RgxSet s = {NULL, 0, 0}; int yes = 0; rgx_set_add(&s, a, a); rgx_set_nocase(&s, 0); for (uint32_t k = 0; k < s.n; k++) yes |= s.r[k][0] <= b && b <= s.r[k][1]; free(s.r); return yes;
}
/* the group again at *pos -> 1 (*pos is behind it), 0, or VCOL_RX_MORE */
static int rgx_again(VcolRegexRun *r, const RgxTry *y, const RgxIns *i, uint64_t *pos) {
    const VcolRegex *re = r->re; struct RgxRich *z = r->rich; const VcolRegexText *t = y->t; uint64_t a = z->slot[2 * i->x], p = *pos; const uint64_t e = z->slot[2 * i->x + 1]; if (a == UINT64_MAX || e == UINT64_MAX || e < a) return 0;
    if (!i->y) {
        const uint64_t n = e - a, top = t->more ? y->sure : t->n, there = top > p ? top - p : 0, k = n < there ? n : there; z->left -= (int64_t)(k >> 5);
        if (k && memcmp(t->p + a, t->p + p, (size_t)k)) return 0;
        if (k < n) return t->more ? VCOL_RX_MORE : 0;
        *pos = p + n; return 1;
    }
    while (a < e) {
        uint32_t v, w; if (t->more && p >= y->sure) return VCOL_RX_MORE;
        if (p >= t->n) return 0;
        const uint32_t c = rgx_get(re->enc, t->p + a, t->n - a, &v), d = rgx_get(re->enc, t->p + p, t->n - p, &w); if (c != d) z->left -= 32;
        z->left--; if (!rgx_alike(re, c, d, (i->y & 2) != 0)) return 0;
        a += v; p += w;
    }
    *pos = p; return 1;
}
/* from step pc at pos. id: of this try; stop: where a look behind has to end, else UINT64_MAX -> 1 (*end; the groups are in z->slot), 0, VCOL_RX_MORE, VCOL_RX_LIMIT */
static int rgx_try(VcolRegexRun *r, RgxTry *y, uint32_t pc, uint64_t pos, uint64_t id, uint64_t stop, uint64_t *end) {
    const VcolRegex *re = r->re; struct RgxRich *z = r->rich; const uint32_t base = z->nway; uint32_t w;
    for (;;) {
        const RgxIns *i = &y->g->i[pc]; int on = 0; if (--z->left < 0) return VCOL_RX_LIMIT;      /* on: it goes on; else: back to the last way that is left */
        switch (i->op) {
        case RGO_SET: { const uint32_t c = rgx_near(re, y, pos, &w); if (c == RGX_END) return VCOL_RX_MORE; if (rgx_in(re, i->set, c)) { on = 1; pos += w; pc++; } break; }
        case RGO_COUNT: {
            if (rgx_seen(r, id, pc, pos)) break;
            uint32_t n = 0; const uint32_t most = i->lazy ? i->x : i->y;
            while (n < most) { const uint32_t c = rgx_near(re, y, pos, &w); if (c == RGX_END) return VCOL_RX_MORE; if (!rgx_in(re, i->set, c)) break; n++; pos += w; }
            z->left -= n >> 1; if (n < i->x) break;
            if (i->lazy ? n < i->y : n > i->x) rgx_way(z, (RgxWay){pc, n, i->lazy ? 3 : 2, pos, 0});
            on = 1; pc++; break; }
        case RGO_SPLIT: if (rgx_seen(r, id, pc, pos)) break; rgx_way(z, (RgxWay){i->y, 0, 0, pos, 0}); pc = i->x; on = 1; break;
        case RGO_JUMP: pc = i->x; on = 1; break;
        case RGO_SAVE: rgx_way(z, (RgxWay){i->x, 0, 1, 0, z->slot[i->x]}); z->slot[i->x] = pos; pc++; on = 1; break;
        case RGO_LOOK: {
            const uint32_t c = rgx_near(re, y, pos, &w); if (c == RGX_END) return VCOL_RX_MORE;
            on = i->kind >= RGL_BIT ? (int)(z->bits[i->x * z->nbits + (pos >> 6)] >> (pos & 63) & 1) == (i->kind == RGL_BIT) : rgx_looks(re, i, rgx_left(re, y->t, pos, &w), c); pc++; break; }
        case RGO_REF: { const int k = rgx_again(r, y, i, &pos); if (k > 1) return k; on = k; pc++; break; }
        case RGO_SUB: {
            if (rgx_seen(r, id, pc, pos)) break;
            const uint32_t had = z->nway; uint64_t e = pos; int k = 0; const int no = i->kind == RGL_NOT_AHEAD || i->kind == RGL_NOT_BEHIND;
            if (i->kind == RGL_BEHIND || i->kind == RGL_NOT_BEHIND) {
                uint64_t p = pos; uint32_t n = 0; int there = 1;
                while (n < i->y && there) { if (!p) there = 0; else { (void)rgx_get_back(re->enc, y->t->p, p, &w); p -= w; n++; } }
                while (there && !k) {
                    k = rgx_try(r, y, pc + 1, p, ++z->id, pos, &e); if (k || n >= i->set || !p) break;
                    (void)rgx_get_back(re->enc, y->t->p, p, &w); p -= w; n++;
                }
            } else k = rgx_try(r, y, pc + 1, pos, ++z->id, UINT64_MAX, &e);
            if (k < 0 || k > 1) return k;
            if (k && no) while (z->nway > had) { const RgxWay x = z->way[--z->nway]; z->slot[x.pc] = x.old; }      /* only groups are left there */
            on = k != no; if (i->kind == RGL_ATOMIC) pos = e;
            pc = i->x; break; }
        case RGO_OUT: case RGO_HIT: {
            if (stop != UINT64_MAX && pos != stop) break;
            uint32_t n = base; for (uint32_t k = base; k < z->nway; k++) if (z->way[k].kind == 1) z->way[n++] = z->way[k];      /* nobody comes back into it, but what it did to groups can still be taken back */
            z->nway = n; *end = pos; if (i->op == RGO_HIT) y->which = i->x;
            return 1; }
        default: break;
        }
        while (!on) {
            if (z->nway == base) return 0;
            RgxWay *a = &z->way[z->nway - 1]; z->left--;
            if (a->kind == 1) { z->slot[a->pc] = a->old; z->nway--; continue; }
            if (!a->kind) { pc = a->pc; pos = a->pos; z->nway--; break; }
            const RgxIns *j = &y->g->i[a->pc];
            if (a->kind == 2) { (void)rgx_get_back(re->enc, y->t->p, a->pos, &w); a->pos -= w; a->n--; pos = a->pos; pc = a->pc + 1; if (a->n == j->x) z->nway--; break; }
            const uint32_t c = rgx_near(re, y, a->pos, &w); if (c == RGX_END) return VCOL_RX_MORE;
            if (!rgx_in(re, j->set, c)) { z->nway--; continue; }
            a->pos += w; a->n++; pos = a->pos; pc = a->pc + 1; if (a->n == j->y) z->nway--;
            break;
        }
    }
}
static int rgx_hard(VcolRegexRun *r, const VcolRegexText *t, uint64_t from, VcolRegexHit *h) {
    const VcolRegex *re = r->re; struct RgxRich *z = r->rich; uint64_t p = from; RgxTry y = {&re->go, t, rgx_sure(re, t), 0}; uint32_t w;
    if (z->p != t->p || z->n != t->n || !t->p) { z->p = t->p; z->n = t->n; z->id++; }
    const uint64_t id = ++z->id; z->left += RGX_GRANT;
    for (;;) {
        uint64_t q; const int s = rgx_lead(r, t, p, &q); if (s == RGX_NOTHING) return VCOL_RX_NONE;
        if (s || (t->more && q >= y.sure)) { h->again = q; return VCOL_RX_MORE; }
        z->left += (int64_t)(q - p + 1) * RGX_GRANT; if (z->left > RGX_TRIES) z->left = RGX_TRIES;
        p = q; rgx_bits(r, t); z->nway = 0; for (uint32_t k = 0; k < 2 * (re->ngroup + 1); k++) z->slot[k] = UINT64_MAX;
        uint64_t end = p; const int k = rgx_try(r, &y, 0, p, id, UINT64_MAX, &end); z->nway = 0;
        if (k == 1) { h->from = p; h->to = end; h->which = y.which; return VCOL_RX_HIT; }
        if (k == VCOL_RX_MORE) { h->again = p; return k; }
        if (k) { z->left = RGX_TRIES >> 4; h->again = p; return VCOL_RX_LIMIT; }      /* a little is left for the next text */
        (void)rgx_right(re, t, p, &w); if (!w) return VCOL_RX_NONE;
        p += w;
    }
}
static int rgx_rich(VcolRegexRun *r, const VcolRegexText *t, uint64_t from, int only, VcolRegexHit *h) { return r->re->hard ? rgx_hard(r, t, from, h) : rgx_rich_walk(r, t, from, only, h); }
static int rgx_rich_parts(VcolRegexRun *r, const VcolRegexText *t, const VcolRegexHit *hit, uint64_t *at) {
    const VcolRegex *re = r->re; struct RgxRich *z = r->rich; RgxTry y = {re->hard ? &re->go : &re->full, t, rgx_sure(re, t), 0}; uint64_t end = 0; const int64_t left = z->left; z->left = RGX_TRIES;
    rgx_bits(r, t); z->nway = 0; for (uint32_t k = 0; k < 2 * (re->ngroup + 1); k++) z->slot[k] = UINT64_MAX;
    const int k = rgx_try(r, &y, 0, hit->from, ++z->id, UINT64_MAX, &end); z->nway = 0; z->left = left; if (k != 1 || end != hit->to) return -1;
    memcpy(at + 2, z->slot + 2, (size_t)re->ngroup * 16); return 0;
}
