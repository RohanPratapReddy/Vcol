/* run.c: the search. Part of ../regex.c
 *
 * One step (rgx_step) takes all places of the program that are open at once over one character, in the order of what is preferred; so the time is bounded by text times pattern, whatever they are. Two things use it:
 *   the automaton (rgx_go, rgx_back)     remembers which set of open places follows on which, so that a character costs one look into a table. It fills as the text comes, is never larger than RGX_CACHE, and gives up when a text
 *                                        and a pattern make ever new sets;
 *   the plain walk (rgx_walk)            then, for groups, and to say which of many patterns it was.
 * The automaton finds the end of a hit forward, then its begin backward from there, never further back than the last place where nothing was open. */

typedef struct { uint32_t pc, c, len, step; uint64_t start, last; } RgxEnt;      /* an open place. At a COUNT with c > 0: len of them, with c, c - 1, .. taken. Their hits began at start .. last: at the same place (step 0), or each a character later */
typedef struct { uint32_t pc, slot; uint64_t old; } RgxTodo;          /* slot UINT32_MAX: go to pc; else: put the old value back */
typedef struct { RgxEnt *p; uint32_t n, cap; uint64_t *row; uint64_t crow; } RgxList;
typedef struct {
    const VcolRegex *re; const VcolRegexText *t;
    RgxList cur, next; uint32_t *seen, gen; RgxTodo *todo; uint32_t ctodo;
    int starts, slots, all, full; uint64_t most, *now, *best;         /* starts: where hits began counts. slots: numbers per row, 0: none. all: a hit ends nothing */
    int hit; uint64_t hit_start; uint32_t hit_which;
    const uint64_t *bits; uint64_t nbits;                             /* rich.c: for each look nbits words: at which places it is true */
} RgxSim;
typedef struct { uint32_t pc, c, len; } RgxKey;
typedef struct { uint32_t at, n, side, hash; int open; } RgxState;    /* open: hits may still begin */
typedef struct {
    const RgxProg *g; int back; uint32_t *tr, ctr; RgxState *st; uint32_t n, cap; RgxKey *key; uint32_t nkey, ckey, *hash, chash, *start;
    uint64_t since, built; int slow, off, every; uint64_t rest;       /* off: given up, for `rest` more bytes. every: it is asked at every place whether a hit ends there, wherever it began (rich.c) */
} RgxDfa;
struct VcolRegexRun {
    const VcolRegex *re; RgxSim sim; RgxDfa go, back;
    const uint8_t *lit_p; uint64_t lit_n, lit_at, lit_go; uint32_t lit_tries, first_tries; uint64_t lit_gain, first_gain; int no_lit, no_first;
    struct RgxRich *rich;                                             /* rich.c */
};
#ifndef RGX_CACHE
#define RGX_CACHE (4u << 20)                                          /* bytes of the table, for each direction */
#endif
#define RGX_HITS 0x80000000u                                          /* in the table: a hit ends in front of this character */
#define RGX_STOP 0x40000000u                                          /* the next state is the dead one or one where nothing is open */
#define RGX_NEW 0xFFFFFFFFu
#define RGX_ID 0x3FFFFFFFu
#define RGX_FALL (-1)

/* ---------------------------------------------------------------- one step */
static uint64_t rgx_after(const RgxSim *m, uint64_t at) { uint32_t w = 1; if (at < m->t->n) (void)rgx_get(m->re->enc, m->t->p + at, m->t->n - at, &w); return at + w; }
static RgxEnt *rgx_room(RgxSim *m) {
    RgxList *l = &m->next;
    if (l->n == l->cap) { l->cap = l->cap ? 2 * l->cap : 64; l->p = (RgxEnt *)edit_xrealloc(l->p, (size_t)l->cap * sizeof *l->p); }
    if (m->slots) {
        const uint64_t need = ((uint64_t)l->n + 1) * (uint64_t)m->slots; if (need > m->most) { m->full = 1; return NULL; }
        if (need > l->crow) { l->crow = 2 * need + 256; l->row = (uint64_t *)edit_xrealloc(l->row, (size_t)l->crow * 8); }
        memcpy(l->row + need - (uint64_t)m->slots, m->now, (size_t)m->slots * 8);
    }
    return &l->p[l->n++];
}
static void rgx_open(RgxSim *m, uint32_t pc, uint64_t start) { RgxEnt *e = rgx_room(m); if (e) *e = (RgxEnt){pc, 0, 1, 0, start, start}; }
/* `len` places at the counter pc, the first with c taken. Joined with the ones before them when they follow on them */
static void rgx_counted(RgxSim *m, uint32_t pc, uint32_t c, uint32_t len, uint32_t step, uint64_t start, uint64_t last) {
    if (!m->slots && m->next.n) {
        RgxEnt *b = &m->next.p[m->next.n - 1];
        if (b->pc == pc && b->c && b->c - b->len == c) {              /* b ends with c + 1 */
            if (!m->starts) { b->len += len; return; }
            uint32_t s = 2; if (start == b->last) s = 0; else if (start == rgx_after(m, b->last)) s = 1;
            if (s < 2 && (b->len == 1 || b->step == s) && (len == 1 || step == s)) { b->step = s; b->len += len; b->last = last; return; }
        }
    }
    RgxEnt *e = rgx_room(m); if (e) *e = (RgxEnt){pc, c, len, len > 1 ? step : 0, start, last};
}
/* everything that can be reached from pc without taking a character. 1: a hit, and what is less preferred is over */
static int rgx_explore(RgxSim *m, const RgxProg *g, int back, uint32_t pc0, uint64_t start, uint64_t pos, uint32_t left, uint32_t right) {
    uint32_t n = 0; m->todo[n++] = (RgxTodo){pc0, UINT32_MAX, 0};
    while (n) {
        const RgxTodo d = m->todo[--n];
        if (d.slot != UINT32_MAX) { m->now[d.slot] = d.old; continue; }
        uint32_t pc = d.pc;
        for (;;) {
            if (m->seen[pc] == m->gen) break;
            m->seen[pc] = m->gen; const RgxIns *i = &g->i[pc];
            if (i->op == RGO_SET) { if (rgx_in(m->re, i->set, right)) rgx_open(m, pc + 1, start); break; }
            if (i->op == RGO_COUNT) { if (rgx_in(m->re, i->set, right)) rgx_counted(m, pc, 1, 1, 0, start, start); break; }
            if (i->op == RGO_SPLIT) { m->todo[n++] = (RgxTodo){i->y, UINT32_MAX, 0}; pc = i->x; continue; }
            if (i->op == RGO_JUMP) { pc = i->x; continue; }
            if (i->op == RGO_SAVE) { if (m->slots && i->x < (uint32_t)m->slots) { m->todo[n++] = (RgxTodo){0, i->x, m->now[i->x]}; m->now[i->x] = pos; } pc++; continue; }
            if (i->op == RGO_LOOK) { if (i->kind >= RGL_BIT ? (int)(m->bits[i->x * m->nbits + (pos >> 6)] >> (pos & 63) & 1) != (i->kind == RGL_BIT) : !(back ? rgx_looks(m->re, i, right, left) : rgx_looks(m->re, i, left, right))) break; pc++; continue; }
            m->hit = 1; m->hit_start = start; m->hit_which = i->x; if (m->slots) memcpy(m->best, m->now, (size_t)m->slots * 8);
            if (m->all) break;
            return 1;
        }
    }
    return 0;
}
/* cur -> next over the character `right` at pos, behind `left`. begin: a hit may begin here. m->hit: one ends here */
static void rgx_step(RgxSim *m, const RgxProg *g, int back, uint32_t left, uint32_t right, int begin, uint64_t pos) {
    m->next.n = 0; m->hit = 0; if (!++m->gen) { memset(m->seen, 0, (size_t)g->n * 4); m->gen = 1; }
    for (uint32_t k = 0; k < m->cur.n && !m->full; k++) {
        const RgxEnt e = m->cur.p[k];
        if (m->slots) memcpy(m->now, m->cur.row + (uint64_t)k * (uint64_t)m->slots, (size_t)m->slots * 8);
        if (!e.c) { if (rgx_explore(m, g, back, e.pc, e.start, pos, left, right)) return; continue; }
        const RgxIns *i = &g->i[e.pc]; const int on = rgx_in(m->re, i->set, right); uint32_t c = e.c, len = e.len; uint64_t start = e.start;
        if (c >= i->x && m->seen[e.pc + 1] != m->gen) {               /* the first one may go on behind the counter; for the others somebody is there already */
            const int stay = on && c < i->y;
            if (stay && !i->lazy) rgx_counted(m, e.pc, c + 1, 1, 0, start, start);
            if (rgx_explore(m, g, back, e.pc + 1, start, pos, left, right)) return;
            if (stay && i->lazy) rgx_counted(m, e.pc, c + 1, 1, 0, start, start);
            c--; len--; if (len && e.step && m->starts) start = rgx_after(m, start);
        } else if (c >= i->y) { c--; len--; if (len && e.step && m->starts) start = rgx_after(m, start); }
        if (len && on) rgx_counted(m, e.pc, c + 1, len, e.step, start, e.last);
    }
    if (begin && !m->full) { if (m->slots) for (int k = 0; k < m->slots; k++) m->now[k] = UINT64_MAX; (void)rgx_explore(m, g, back, 0, pos, pos, left, right); }
}
static void rgx_swap(RgxSim *m) { const RgxList l = m->cur; m->cur = m->next; m->next = l; }

/* ---------------------------------------------------------------- characters as classes */
#define RGX_END 0xFFFFFFFEu                                           /* the text goes on, but not here */
static uint32_t rgx_right(const VcolRegex *re, const VcolRegexText *t, uint64_t p, uint32_t *w) {
    *w = 0; if (p >= t->n) return t->more ? RGX_END : re->nclass;
    const uint32_t c = rgx_get(re->enc, t->p + p, t->n - p, w);
    return c == RGX_CUT && t->more ? RGX_END : rgx_class_of(re, c);
}
static uint32_t rgx_left(const VcolRegex *re, const VcolRegexText *t, uint64_t p, uint32_t *w) {
    if (p) return rgx_class_of(re, rgx_get_back(re->enc, t->p, p, w));
    *w = 0; return t->before < 0 ? re->nclass : rgx_class_of(re, re->enc == 1 ? (uint32_t)t->before & 255 : (uint32_t)t->before);
}
static uint64_t rgx_whole_char(const VcolRegex *re, const VcolRegexText *t, uint64_t from, uint64_t p) {      /* p, or the begin of the character that it lies in; not before from */
    if (!re->enc) { for (int k = 0; k < 3 && p > from && p < t->n && (t->p[p] & 0xC0) == 0x80; k++) p--; return p; }
    if (re->enc > 1 && p > from) { if ((p - from) & 1) p--; if (p >= from + 2 && p + 1 < t->n && (t->p[p + (re->enc == 2)] & 0xFC) == 0xDC) p -= 2; }
    return p;
}

/* ---------------------------------------------------------------- the automaton */
static void rgx_dfa_clear(RgxDfa *d, const VcolRegex *re) {
    d->n = 1; d->nkey = 0; memset(d->st, 0, sizeof *d->st); if (d->hash) memset(d->hash, 0, (size_t)d->chash * 4);
    for (uint32_t k = 0; k < re->nclass + 2; k++) d->start[k] = RGX_NEW;
    for (uint32_t k = 0; k < re->stride; k++) d->tr[k] = RGX_STOP;    /* 0: the dead one */
}
static void rgx_dfa_init(RgxDfa *d, const VcolRegex *re, const RgxProg *g, int back, int every) {
    d->g = g; d->back = back; d->every = every; if (re->nclass > 1500 && !every) { d->off = 2; return; }
    d->cap = 16; d->st = (RgxState *)edit_xmalloc(d->cap * sizeof *d->st); d->ctr = d->cap * re->stride; d->tr = (uint32_t *)edit_xmalloc((size_t)d->ctr * 4);
    d->chash = 64; d->hash = (uint32_t *)edit_xcalloc((size_t)d->chash * 4); d->start = (uint32_t *)edit_xmalloc(((size_t)re->nclass + 2) * 4); rgx_dfa_clear(d, re);
}
static void rgx_dfa_free(RgxDfa *d) { free(d->tr); free(d->st); free(d->key); free(d->hash); free(d->start); }
/* the state for the places in l -> as in the table, without RGX_HITS. *cleared: all others are gone */
static uint32_t rgx_dfa_state(RgxDfa *d, const VcolRegex *re, const RgxList *l, int open, uint32_t side, int *cleared) {
    if (!l->n && !open) return RGX_STOP;
    uint32_t h = 2166136261u ^ side * 31u ^ (uint32_t)open; for (uint32_t k = 0; k < l->n; k++) { h = (h ^ l->p[k].pc) * 16777619u; h = (h ^ l->p[k].c) * 16777619u; h = (h ^ l->p[k].len) * 16777619u; }
    h ^= h >> 15; const uint32_t flag = l->n ? 0 : RGX_STOP;
    for (uint32_t i = h & (d->chash - 1); d->hash[i]; i = (i + 1) & (d->chash - 1)) {
        const RgxState *s = &d->st[d->hash[i]]; if (s->hash != h || s->n != l->n || s->side != side || s->open != open) continue;
        uint32_t k = 0; while (k < l->n && d->key[s->at + k].pc == l->p[k].pc && d->key[s->at + k].c == l->p[k].c && d->key[s->at + k].len == l->p[k].len) k++;
        if (k == l->n) return d->hash[i] * re->stride | flag;
    }
    if (((uint64_t)d->n + 1) * re->stride * 4 + ((uint64_t)d->nkey + l->n) * sizeof(RgxKey) > RGX_CACHE && d->n > 4) { rgx_dfa_clear(d, re); *cleared = 1; }
    if (d->n == d->cap) { d->cap *= 2; d->st = (RgxState *)edit_xrealloc(d->st, (size_t)d->cap * sizeof *d->st); }
    if ((uint64_t)(d->n + 1) * re->stride > d->ctr) { d->ctr *= 2; d->tr = (uint32_t *)edit_xrealloc(d->tr, (size_t)d->ctr * 4); }
    if (d->nkey + l->n > d->ckey) { d->ckey = 2 * (d->nkey + l->n) + 64; d->key = (RgxKey *)edit_xrealloc(d->key, (size_t)d->ckey * sizeof *d->key); }
    if (2 * (d->n + 1) > d->chash) {
        d->chash *= 2; free(d->hash); d->hash = (uint32_t *)edit_xcalloc((size_t)d->chash * 4);
        for (uint32_t k = 1; k < d->n; k++) { uint32_t i = d->st[k].hash & (d->chash - 1); while (d->hash[i]) i = (i + 1) & (d->chash - 1); d->hash[i] = k; }
    }
    const uint32_t id = d->n++; d->st[id] = (RgxState){d->nkey, l->n, side, h, open};
    for (uint32_t k = 0; k < l->n; k++) d->key[d->nkey++] = (RgxKey){l->p[k].pc, l->p[k].c, l->p[k].len};
    memset(d->tr + (size_t)id * re->stride, 255, (size_t)re->stride * 4);
    uint32_t i = h & (d->chash - 1); while (d->hash[i]) i = (i + 1) & (d->chash - 1);
    d->hash[i] = id; return id * re->stride | flag;
}
static uint32_t rgx_side(const VcolRegex *re, uint32_t cls) { return re->looks ? re->side[cls] : 0; }
static uint32_t rgx_dfa_start(VcolRegexRun *r, RgxDfa *d, uint32_t left) {
    const VcolRegex *re = r->re; const uint32_t side = rgx_side(re, left); if (d->start[side] != RGX_NEW) return d->start[side];
    RgxSim *m = &r->sim; int cleared = 0; m->next.n = 0; if (d->back && !d->every) { const int s = m->slots; m->slots = 0; rgx_open(m, 0, 0); m->slots = s; }
    const uint32_t v = rgx_dfa_state(d, re, &m->next, !d->back || d->every, side, &cleared); return d->start[side] = v;
}
/* the way from state v over the class. RGX_NEW: given up */
static uint32_t rgx_dfa_make(VcolRegexRun *r, RgxDfa *d, uint32_t v, uint32_t cls, uint64_t pos) {
    const VcolRegex *re = r->re; RgxSim *m = &r->sim; const RgxState s = d->st[(v & RGX_ID) / re->stride]; int cleared = 0;
    if (m->cur.cap < s.n) { m->cur.cap = s.n + 64; m->cur.p = (RgxEnt *)edit_xrealloc(m->cur.p, (size_t)m->cur.cap * sizeof *m->cur.p); }
    for (uint32_t k = 0; k < s.n; k++) m->cur.p[k] = (RgxEnt){d->key[s.at + k].pc, d->key[s.at + k].c, d->key[s.at + k].len, 0, 0, 0};
    m->cur.n = s.n; m->starts = 0; m->slots = 0; m->all = d->back || d->every; d->built++;
    rgx_step(m, d->g, d->back, s.side, cls, s.open, 0);
    const int hit = m->hit; uint32_t to = cls == re->nclass ? RGX_STOP : rgx_dfa_state(d, re, &m->next, s.open && (d->every || !hit), rgx_side(re, cls), &cleared);
    to |= hit ? RGX_HITS : 0;
    if (!cleared) { d->tr[(v & RGX_ID) + cls] = to; return to; }
    const uint64_t went = pos > d->since ? pos - d->since : d->since - pos; d->since = pos; d->slow = went < 10 * d->built ? d->slow + 1 : 0; d->built = 0;
    if (d->slow >= 3 && !d->every) { d->slow = 0; d->off = 1; d->rest = 1u << 20; return RGX_NEW; }
    return to;
}
static int rgx_dfa_on(RgxDfa *d) { return !d->off; }
static void rgx_dfa_rest(RgxDfa *d, uint64_t bytes) { if (d->off == 1) { if (d->rest > bytes) d->rest -= bytes; else d->off = 0; } }

/* Nothing is open at p: the first place from p on where a hit can begin. -> 0: go on at *to, or VCOL_RX_NONE (as -2), or VCOL_RX_MORE with *to */
#define RGX_NOTHING (-2)
static int rgx_skip(VcolRegexRun *r, const VcolRegexText *t, uint64_t p, uint64_t *to) {
    const VcolRegex *re = r->re; *to = p;
    if (re->has_lit && !r->no_lit) {
        if (r->lit_p != t->p || r->lit_n != t->n || r->lit_at < p || r->lit_go > p) {
            uint64_t q = p;
            for (;;) { q = rgx_lit_find(&re->lit, t->p, q, t->n); if (q == UINT64_MAX || re->enc < 2 || !((q - p) & 1)) break; q++; }
            r->lit_p = t->p; r->lit_n = t->n; r->lit_at = q; uint64_t b = p; const uint64_t end = q == UINT64_MAX ? t->n >= re->lit.n - 1 ? t->n - (re->lit.n - 1) : 0 : q;
            if (re->lit_before != UINT64_MAX) { b = end > re->lit_before ? end - re->lit_before : 0; if (b < p) b = p; b = rgx_whole_char(re, t, p, b); }
            else if (re->in_line && re->enc < 2 && end > p) b = p + rgx_line_begin(t->p + p, end - p);
            r->lit_go = b;
            if (q != UINT64_MAX) { r->lit_tries++; r->lit_gain += q - p; if (r->lit_tries >= 256 && r->lit_gain < 16ull * r->lit_tries) r->no_lit = 1; }
        }
        if (r->lit_at == UINT64_MAX) { *to = r->lit_go > p ? r->lit_go : p; return t->more ? VCOL_RX_MORE : RGX_NOTHING; }
        if (r->lit_go > p) *to = r->lit_go;
        return 0;
    }
    if (re->has_first && !r->no_first) {
        const uint64_t q = rgx_span_find(re, t->p, p, t->n); r->first_tries++; r->first_gain += q - p; *to = q;
        if (r->first_tries >= 256 && r->first_gain < 12ull * r->first_tries) r->no_first = 1;
        if (q >= t->n) return t->more ? VCOL_RX_MORE : RGX_NOTHING;
    }
    return 0;
}

/* where the hit that ends at `end` begins, not before `low`. UINT64_MAX: the automaton has given up */
static uint64_t rgx_back(VcolRegexRun *r, const VcolRegexText *t, uint64_t end, uint64_t low) {
    const VcolRegex *re = r->re; RgxDfa *d = &r->back; uint64_t p = end, best = UINT64_MAX; uint32_t w;
    if (!rgx_dfa_on(d)) { rgx_dfa_rest(d, end - low); return UINT64_MAX; }
    uint32_t c = rgx_right(re, t, end, &w), v = rgx_dfa_start(r, d, c == RGX_END ? re->nclass : c);
    for (;;) {
        if (re->enc < 2) {
            const uint32_t *tr = d->tr; const uint16_t *lo = re->low; uint32_t st = v & RGX_ID;
            while (p > low && (c = lo[t->p[p - 1]]) != 0xFFFF) { const uint32_t x = tr[st + c]; if (x >= RGX_STOP) break; st = x; p--; }
            v = st;
        }
        c = rgx_left(re, t, p, &w); uint32_t x = d->tr[(v & RGX_ID) + c];
        if (x == RGX_NEW && (x = rgx_dfa_make(r, d, v, c, p)) == RGX_NEW) return UINT64_MAX;
        if (x & RGX_HITS) best = p;
        if (p <= low || !(x & RGX_ID) || !w) return best;
        v = x; p -= w;
    }
}
static int rgx_walk(VcolRegexRun *r, const VcolRegexText *t, uint64_t from, int only, VcolRegexHit *h);
static int rgx_find(VcolRegexRun *r, const VcolRegexText *t, uint64_t from, int only, VcolRegexHit *h);

static int rgx_go(VcolRegexRun *r, const VcolRegexText *t, uint64_t from, int only, VcolRegexHit *h) {
    const VcolRegex *re = r->re; RgxDfa *d = &r->go; uint64_t p = from, quiet = from, end = 0, low = 0; uint32_t w, c; int found = 0;
    uint32_t v = rgx_dfa_start(r, d, re->looks ? rgx_left(re, t, p, &w) : 0);
    for (;;) {
        if (!found && (v & RGX_STOP)) {                               /* nothing is open */
            uint64_t q; const int s = rgx_skip(r, t, p, &q); quiet = q;
            if (s == RGX_NOTHING) return VCOL_RX_NONE;
            if (s) { h->again = q; return VCOL_RX_MORE; }
            if (q > p) { p = q; if (re->looks) v = rgx_dfa_start(r, d, rgx_left(re, t, p, &w)); }
        }
        if (re->enc < 2) {                                            /* the way of nearly all characters */
            const uint32_t *tr = d->tr; const uint16_t *lo = re->low; const uint8_t *s = t->p + p, *e = t->p + t->n; uint32_t st = v & RGX_ID;
            if (!found && (!re->has_lit || r->no_lit) && (!re->has_first || r->no_first)) {      /* nothing to skip with: the state in which nothing is open is one like the others */
                const uint8_t *q0 = t->p + quiet; if (v & RGX_STOP) q0 = s;
                while (s < e && (c = lo[*s]) != 0xFFFF) {
                    const uint32_t x = tr[st + c]; if (x >= RGX_STOP) { if (x >= RGX_HITS || !(x & RGX_ID)) break; q0 = s + 1; }
                    v = x; st = x & RGX_ID; s++;
                }
                quiet = (uint64_t)(q0 - t->p);
            } else {
                if (v & RGX_STOP) { while (s < e && (c = lo[*s]) != 0xFFFF && tr[st + c] == v) s++; quiet = (uint64_t)(s - t->p); if (s < e && (c = lo[*s]) != 0xFFFF && tr[st + c] < RGX_STOP) { st = tr[st + c]; s++; v = st; } }
                if (!(v & RGX_STOP)) {
                    while (s < e && (c = lo[*s]) != 0xFFFF) { const uint32_t x = tr[st + c]; if (x >= RGX_STOP) break; st = x; s++; }
                    v = st;
                }
            }
            p = (uint64_t)(s - t->p);
        }
        c = rgx_right(re, t, p, &w); if (v & RGX_STOP && !found) quiet = p;
        if (c == RGX_END) { h->again = found ? low : quiet; return VCOL_RX_MORE; }
        uint32_t x = d->tr[(v & RGX_ID) + c];
        if (x == RGX_NEW && (x = rgx_dfa_make(r, d, v, c, p)) == RGX_NEW) return rgx_walk(r, t, found ? low : quiet, only, h);
        if (x & RGX_HITS) { end = p; if (!found) { found = 1; low = quiet; } if (only) return VCOL_RX_HIT; }
        if (c == re->nclass || !(x & RGX_ID)) break;
        v = x & ~RGX_HITS; p += w;
    }
    if (!found) return VCOL_RX_NONE;
    const uint64_t start = low == end ? end : rgx_back(r, t, end, low);
    if (start == UINT64_MAX) return rgx_walk(r, t, low, 0, h);
    h->from = start; h->to = end; h->which = 0;
    return re->npattern > 1 ? rgx_walk(r, t, start, 0, h) : VCOL_RX_HIT;
}
/* the same, character by character */
static int rgx_walk(VcolRegexRun *r, const VcolRegexText *t, uint64_t from, int only, VcolRegexHit *h) {
    const VcolRegex *re = r->re; RgxSim *m = &r->sim; uint64_t p = from, quiet = from; uint32_t w, left = rgx_left(re, t, p, &w); int found = 0;
    m->t = t; m->starts = 1; m->slots = 0; m->all = 0; m->full = 0; m->cur.n = 0;
    for (;;) {
        if (!m->cur.n) {
            if (found) break;
            uint64_t q; const int s = rgx_skip(r, t, p, &q); quiet = q;
            if (s == RGX_NOTHING) return VCOL_RX_NONE;
            if (s) { h->again = q; return VCOL_RX_MORE; }
            if (q > p) { p = q; left = rgx_left(re, t, p, &w); }
        }
        const uint32_t c = rgx_right(re, t, p, &w);
        if (c == RGX_END) { h->again = found ? h->from : m->cur.n ? m->cur.p[0].start : quiet; return VCOL_RX_MORE; }
        rgx_step(m, &re->go, 0, left, c, !found, p);
        if (m->hit) { found = 1; h->from = m->hit_start; h->to = p; h->which = m->hit_which; if (only) return VCOL_RX_HIT; }
        if (c == re->nclass) break;
        rgx_swap(m); left = c; p += w;
    }
    rgx_dfa_rest(&r->go, p - from);
    return found ? VCOL_RX_HIT : VCOL_RX_NONE;
}
#include "rich.c"
static int rgx_find(VcolRegexRun *r, const VcolRegexText *t, uint64_t from, int only, VcolRegexHit *h) {
    const VcolRegex *re = r->re; h->from = h->to = h->again = from; h->which = 0; r->sim.t = t;
    if (from > t->n) return VCOL_RX_NONE;
    if (re->simple) {
        const int no = r->no_lit; r->no_lit = 0; uint64_t q; const int s = rgx_skip(r, t, from, &q); r->no_lit = no;
        if (s == RGX_NOTHING) return VCOL_RX_NONE;
        if (s) { h->again = q; return VCOL_RX_MORE; }
        h->from = r->lit_at; h->to = h->from + re->lit.n; return VCOL_RX_HIT;
    }
    if (re->rich) return rgx_rich(r, t, from, only, h);
    return rgx_dfa_on(&r->go) ? rgx_go(r, t, from, only, h) : rgx_walk(r, t, from, only, h);
}

/* ---------------------------------------------------------------- what others call */
VcolRegexRun *vcol_regex_run(const VcolRegex *re) {
    VcolRegexRun *r = (VcolRegexRun *)edit_xcalloc(sizeof *r); r->re = re; uint32_t n = re->go.n > re->back.n ? re->go.n : re->back.n; for (uint32_t k = 0; k < re->naround; k++) if (re->around[k].p.n > n) n = re->around[k].p.n;
    r->sim.re = re; r->sim.seen = (uint32_t *)edit_xcalloc((size_t)n * 4); r->sim.todo = (RgxTodo *)edit_xmalloc(((size_t)n * 2 + 8) * sizeof *r->sim.todo);
    if (re->rich) rgx_rich_new(r); else if (!re->simple) { rgx_dfa_init(&r->go, re, &re->go, 0, 0); rgx_dfa_init(&r->back, re, &re->back, 1, 0); }
    return r;
}
void vcol_regex_run_free(VcolRegexRun *r) {
    if (!r) return;
    free(r->sim.cur.p); free(r->sim.cur.row); free(r->sim.next.p); free(r->sim.next.row); free(r->sim.seen); free(r->sim.todo); free(r->sim.now); free(r->sim.best); rgx_dfa_free(&r->go); rgx_dfa_free(&r->back); if (r->rich) rgx_rich_free(r); free(r);
}
int vcol_regex_find(VcolRegexRun *r, const VcolRegexText *t, uint64_t from, VcolRegexHit *hit) { rgx_fresh(r); return rgx_find(r, t, from, 0, hit); }
int vcol_regex_is(VcolRegexRun *r, const uint8_t *p, uint64_t n) { const VcolRegexText t = {p, n, -1, 0}; VcolRegexHit h; rgx_fresh(r); return rgx_find(r, &t, 0, 1, &h); }      /* VCOL_RX_MORE cannot come */
/* the search goes on in the same text: what is known about its bytes stays */
static int rgx_next_at(VcolRegexRun *r, const VcolRegexText *t, uint64_t at, int step, uint64_t last, VcolRegexHit *hit) {      /* step: not at `at`, a character later. last: where an empty hit does not count */
    for (;;) {
        if (step) { uint32_t w; const uint32_t c = rgx_right(r->re, t, at, &w); if (c == RGX_END) { hit->again = at; return VCOL_RX_MORE; } if (!w) return VCOL_RX_NONE; at += w; }
        const int rc = rgx_find(r, t, at, 0, hit);
        if (rc != VCOL_RX_HIT || hit->to > hit->from || hit->to != last) return rc;
        at = last; step = 1;                                          /* an empty one right behind the last hit */
    }
}
static int rgx_next(VcolRegexRun *r, const VcolRegexText *t, VcolRegexHit *hit) { const uint64_t last = hit->to; return rgx_next_at(r, t, last == UINT64_MAX ? 0 : last, last != UINT64_MAX && hit->from == last, last, hit); }
int vcol_regex_next(VcolRegexRun *r, const VcolRegexText *t, VcolRegexHit *hit) { if (hit->to == UINT64_MAX) rgx_fresh(r); return rgx_next(r, t, hit); }
int vcol_regex_parts(VcolRegexRun *r, const VcolRegexText *t, const VcolRegexHit *hit, uint64_t *at) {
    const VcolRegex *re = r->re; RgxSim *m = &r->sim; const uint32_t n = 2 * (re->ngroup + 1); uint64_t p = hit->from; uint32_t w, left;
    for (uint32_t k = 0; k < n; k++) at[k] = UINT64_MAX;
    at[0] = hit->from; at[1] = hit->to; if (!re->ngroup) return 0;
    if (re->rich) return rgx_rich_parts(r, t, hit, at);
    if (!m->now) { m->now = (uint64_t *)edit_xmalloc((size_t)n * 8); m->best = (uint64_t *)edit_xmalloc((size_t)n * 8); }
    m->t = t; m->starts = 1; m->slots = (int)n; m->all = 0; m->full = 0; m->most = 32u << 20; m->cur.n = 0; left = rgx_left(re, t, p, &w); int found = 0;
    for (int first = 1; first || m->cur.n; first = 0) {
        const uint32_t c = rgx_right(re, t, p, &w); if (c == RGX_END) break;
        rgx_step(m, &re->go, 0, left, c, first, p);
        if (m->full) break;
        if (m->hit) { found = 1; memcpy(at + 2, m->best + 2, (size_t)(n - 2) * 8); }
        if (c == re->nclass || p >= hit->to) break;                   /* what comes behind the end cannot be this hit */
        rgx_swap(m); left = c; p += w;
    }
    m->slots = 0; return m->full || !found ? -1 : 0;
}
uint64_t vcol_regex_rows(VcolRegexRun *r, const uint8_t *p, const uint64_t *ends, uint64_t rows, const uint8_t *valid, uint8_t *yes) {
    const VcolRegex *re = r->re; uint64_t some = 0; memset(yes, 0, (size_t)rows);
    if (!rows) return 0;
    if (re->has_lit && re->enc < 2) {                                 /* all texts lie behind each other: the bytes are looked for in all of them at once */
        const uint64_t n = ends[rows - 1]; uint64_t k = 0, at = 0;
        while (k < rows && (at = rgx_lit_find(&re->lit, p, at, n)) != UINT64_MAX) {
            if (ends[k] <= at) { uint64_t a = k, step = 1; while (a + step < rows && ends[a + step] <= at) { a += step; step *= 2; } uint64_t z = a + step < rows ? a + step : rows - 1; while (a + 1 < z) { const uint64_t h = a + (z - a) / 2; if (ends[h] <= at) a = h; else z = h; } k = z; }
            const uint64_t from = k ? ends[k - 1] : 0;
            if (at + re->lit.n > ends[k]) { at++; continue; }         /* it lies over the border */
            if (!valid || valid[k]) { const int is = re->simple ? 1 : vcol_regex_is(r, p + from, ends[k] - from); yes[k] = is == 1 ? 1 : is ? 2 : 0; some += is == 1; }
            at = ends[k++];
        }
        return some;
    }
    for (uint64_t k = 0; k < rows; k++) { const uint64_t a = k ? ends[k - 1] : 0; if (!valid || valid[k]) { const int is = vcol_regex_is(r, p + a, ends[k] - a); yes[k] = is == 1 ? 1 : is ? 2 : 0; some += is == 1; } }
    return some;
}
const char *vcol_regex_replace(const VcolRegex *re, const uint8_t *text, const uint64_t *at, const char *with, uint64_t n, void (*put)(void *who, const uint8_t *p, uint64_t n), void *who) {
    const char *p = with, *e = with + n, *plain = with;
    while (p < e) {
        if (*p != '$' && *p != '\\') { p++; continue; }
        if (p > plain) put(who, (const uint8_t *)plain, (uint64_t)(p - plain));
        const char sign = *p++; int64_t g = -1;
        if (p >= e) return "a $ or \\ at the end: written twice it stands for itself";
        if (*p == sign) { put(who, (const uint8_t *)p, 1); plain = ++p; continue; }
        if (sign == '\\' && (*p == 'n' || *p == 't' || *p == 'r')) { put(who, (const uint8_t *)(*p == 'n' ? "\n" : *p == 't' ? "\t" : "\r"), 1); plain = ++p; continue; }
        if (sign == '\\' && *p == '&') { g = 0; p++; }
        else if (*p >= '0' && *p <= '9') { g = *p++ - '0'; if (sign == '$') while (p < e && *p >= '0' && *p <= '9' && 10 * g + *p - '0' <= (int64_t)re->ngroup) g = 10 * g + *p++ - '0'; }
        else if (sign == '$' && *p == '{') {
            const char *a = ++p; while (p < e && *p != '}') p++;
            if (p >= e) return "} is missing";
            int digits = p > a; for (const char *q = a; q < p; q++) if (*q < '0' || *q > '9') digits = 0;
            if (digits && p - a < 6) { g = 0; for (const char *q = a; q < p; q++) g = 10 * g + *q - '0'; } else g = vcol_regex_group(re, a, (size_t)(p - a));
            p++;
        } else return "behind $ stands the number of a group or {name}; $$ is the sign itself, \\\\ the other one";
        if (g < 0 || g > (int64_t)re->ngroup) return "there is no such group in the pattern";
        if (at[2 * g] != UINT64_MAX && at[2 * g + 1] != UINT64_MAX && at[2 * g + 1] > at[2 * g]) put(who, text + at[2 * g], at[2 * g + 1] - at[2 * g]);
        plain = p;
    }
    if (p > plain) put(who, (const uint8_t *)plain, (uint64_t)(p - plain));
    return NULL;
}
