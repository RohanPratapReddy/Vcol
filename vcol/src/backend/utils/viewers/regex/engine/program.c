/* program.c: the tree becomes a program, once forward and once backward, and the characters become classes: two characters that no set of the pattern tells apart are one. Part of ../regex.c
 *
 * A repeat of one character, {2,1000000}, is one step with a counter, so it costs nothing, however large the numbers are. A repeat of more than that is written out, up to RGX_STEPS steps. */
enum { RGO_SET, RGO_COUNT, RGO_SPLIT, RGO_JUMP, RGO_SAVE, RGO_LOOK, RGO_HIT, RGO_REF, RGO_SUB, RGO_OUT };
#define RGX_STEPS 60000u
typedef struct { uint8_t op, lazy, kind; uint32_t x, y, set; } RgxIns; /* SET: set, then the next step. COUNT: set, x .. y times (x >= 1). SPLIT: x is tried first. SAVE: x. LOOK: kind, set; RGL_BIT, RGL_NO_BIT: x: which look of rich.c. HIT: x: which pattern.
                                                                       * REF: the group x again, y as RgxNode.min. SUB: what stands up to OUT is matched by itself, x: the step behind OUT; kind: RGL_ATOMIC or a look, y .. set: characters that a look behind can have */
typedef struct { RgxIns *i; uint32_t n, cap; } RgxProg;
#define RGX_LIT 64
typedef struct { uint8_t b[RGX_LIT], fold[RGX_LIT]; uint32_t n, i1, i2; } RgxLit;      /* bytes that have to be there. fold: 32 where a letter is meant, capital or small; b is the small one then */

static uint32_t rgx_rare(uint8_t b);                                  /* skip.c */
static void rgx_lit_pick(RgxLit *l);

#define RGX_LOOKS 32
typedef struct { RgxProg p; int behind, nested; } RgxAround;          /* a look at more than one character. nested: there are others in it */
struct VcolRegex {
    int rich, hard; RgxProg full; VcolRegex *loose;                   /* rich.c. rich: there are looks at more than one character, or hard: \\1 (?> ) *+. full: with groups inside of looks. loose: a pattern that fits wherever this one does, and more */
    RgxAround *around; uint32_t naround, *ref, nref; uint8_t *dirty; uint64_t ahead, behind;      /* ref: the groups that a \\1 means. dirty: steps from which one can be reached. ahead, behind: so many bytes looks go over a hit */
    int enc, in_line, looks, simple;                          /* looks: the program has steps that look at both sides. simple: the bytes of `lit` are the whole pattern */
    uint32_t flags, ngroup, npattern; char **name;
    RgxProg go, back;
    uint32_t nset, nclass, stride, words; uint64_t *member;           /* member: per set a bit for each class. Class nclass: the edge of the text, nclass + 1: no character */
    uint16_t low[256], *page, (*block)[256]; uint32_t nblock;         /* the class of a byte below 128 (or of every byte); 0xFFFF: look into the page */
    uint32_t *side;                                                   /* classes that look the same from the other side of a place: the first one of them */
    RgxLit lit; uint64_t lit_before; int has_lit;                     /* so many bytes may stand between the begin of a hit and lit. UINT64_MAX: any number */
    uint8_t first[256]; int has_first; uint32_t nspan; uint8_t span[4][2];      /* with which bytes a hit can begin, and the same as ranges if there are at most 4 */
};

/* ---------------------------------------------------------------- classes */
static uint32_t rgx_class_of(const VcolRegex *re, uint32_t c) {
    if (c >= RGX_ODD) return re->nclass + 1;
    if (re->enc == 1 || c < 128) return re->low[c & 255];
    return re->block[re->page[c >> 8]][c & 255];
}
static int rgx_in(const VcolRegex *re, uint32_t set, uint32_t class_) { return (int)(re->member[(size_t)set * re->words + (class_ >> 6)] >> (class_ & 63) & 1); }
static int rgx_u32_cmp(const void *a, const void *b) { const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return x < y ? -1 : x > y; }
typedef struct { uint32_t cls, seg; } RgxPair;
static int rgx_classes(VcolRegex *re, const RgxParse *q) {            /* 0: too many */
    uint32_t *cut = (uint32_t *)edit_xmalloc(((size_t)q->nrange * 2 + 8) * 4), n = 0, m = 0; const uint32_t top = re->enc == 1 ? 256 : RGX_TOP + 1;
    cut[n++] = 0; if (re->enc != 1) { cut[n++] = 128; }
    for (uint32_t s = 0; s < q->nset; s++) for (uint32_t k = 0; k < q->set[s].n; k++) { const uint32_t *r = q->range[q->set[s].at + k]; cut[n++] = r[0]; if (r[1] + 1 < top) cut[n++] = r[1] + 1; }
    qsort(cut, n, 4, rgx_u32_cmp); for (uint32_t k = 0; k < n; k++) if (!m || cut[k] != cut[m - 1]) cut[m++] = cut[k];
    n = m;                                                            /* stretches cut[k] .. cut[k + 1] - 1 that no set divides */
    uint32_t *cls = (uint32_t *)edit_xcalloc((size_t)n * 4), nc = 1, *twin = NULL, ctwin = 0;
    for (uint32_t s = 0; s < q->nset; s++) {                          /* each set divides the classes in which it has only a part */
        uint32_t *in = (uint32_t *)edit_xcalloc((size_t)nc * 2 * 4), *out = in + nc;
        if (nc > ctwin) { ctwin = 2 * nc; twin = (uint32_t *)edit_xrealloc(twin, (size_t)ctwin * 4); }
        for (int pass = 0; pass < 2; pass++) {
            uint32_t r = 0; const RgxSpan *a = &q->set[s];
            for (uint32_t k = 0; k < n; k++) {
                while (r < a->n && q->range[a->at + r][1] < cut[k]) r++;
                const int has = r < a->n && q->range[a->at + r][0] <= cut[k]; const uint32_t c = cls[k];
                if (!pass) { if (has) in[c]++; else out[c]++; } else if (has && c < nc && twin[c]) cls[k] = twin[c];
            }
            if (!pass) { uint32_t now = nc; for (uint32_t c = 0; c < nc; c++) twin[c] = in[c] && out[c] ? now++ : 0; if (now == nc) break; m = now; } else nc = m;
        }
        free(in);
        if (nc > 60000) { free(twin); free(cls); free(cut); return 0; }
    }
    free(twin);
    re->nclass = nc; re->nset = q->nset; re->words = (nc + 2 + 63) / 64; re->member = (uint64_t *)edit_xcalloc((size_t)(q->nset ? q->nset : 1) * re->words * 8);
    for (uint32_t s = 0; s < q->nset; s++) { uint32_t r = 0; const RgxSpan *a = &q->set[s]; for (uint32_t k = 0; k < n; k++) { while (r < a->n && q->range[a->at + r][1] < cut[k]) r++; if (r < a->n && q->range[a->at + r][0] <= cut[k]) re->member[(size_t)s * re->words + (cls[k] >> 6)] |= 1ull << (cls[k] & 63); } }
    memset(re->low, 255, sizeof re->low);
    for (uint32_t k = 0; k < n && cut[k] < 256; k++) { const uint32_t end = k + 1 < n ? cut[k + 1] : top; for (uint32_t c = cut[k]; c < end && c < (re->enc == 1 ? 256u : 128u); c++) re->low[c] = (uint16_t)cls[k]; }
    if (re->enc != 1) {                                               /* pages of 256 characters; those with one class only are there once */
        uint32_t cap = 16, *same = (uint32_t *)edit_xcalloc((size_t)nc * 4), k = 0; re->page = (uint16_t *)edit_xmalloc(0x1100 * 2); re->block = (uint16_t(*)[256])edit_xmalloc(cap * sizeof *re->block);
        for (uint32_t g = 0; g < 0x1100; g++) {
            const uint32_t a = g << 8, z = a + 255; while (k + 1 < n && cut[k + 1] <= a) k++;
            const int one = k + 1 >= n || cut[k + 1] > z;
            if (one && same[cls[k]]) { re->page[g] = (uint16_t)(same[cls[k]] - 1); continue; }
            if (re->nblock == cap) { cap *= 2; re->block = (uint16_t(*)[256])edit_xrealloc(re->block, cap * sizeof *re->block); }
            uint32_t j = k; for (uint32_t c = a; c <= z; c++) { while (j + 1 < n && cut[j + 1] <= c) j++; re->block[re->nblock][c - a] = (uint16_t)cls[j]; }
            re->page[g] = (uint16_t)re->nblock++; if (one) same[cls[k]] = re->nblock;
        }
        free(same);
    }
    free(cls); free(cut); re->stride = 1; while (re->stride < nc + 2) re->stride *= 2;
    return 1;
}

/* ---------------------------------------------------------------- steps */
enum { RGX_STRICT, RGX_LOOSE, RGX_FULL };
typedef struct { const RgxParse *q; RgxProg *o; int back, large, mode; uint32_t any; } RgxEmit;      /* any: the set that stands for a \1 in the loose one */
static uint32_t rgx_put_ins(RgxEmit *e, int op, uint32_t x, uint32_t y, uint32_t set) {
    RgxProg *o = e->o; if (o->n >= RGX_STEPS) { e->large = 1; return 0; }
    if (o->n == o->cap) { o->cap = o->cap ? 2 * o->cap : 64; o->i = (RgxIns *)edit_xrealloc(o->i, (size_t)o->cap * sizeof *o->i); }
    o->i[o->n] = (RgxIns){(uint8_t)op, 0, 0, x, y, set}; return o->n++;
}
static int rgx_nullable(const RgxParse *q, uint32_t k) {
    const RgxNode *a = &q->node[k];
    switch (a->t) {
    case RGN_SET: return 0;
    case RGN_CAT: for (uint32_t c = a->kid; c; c = q->node[c].next) if (!rgx_nullable(q, c)) return 0; return 1;
    case RGN_ALT: for (uint32_t c = a->kid; c; c = q->node[c].next) if (rgx_nullable(q, c)) return 1; return 0;
    case RGN_REP: return !a->min || rgx_nullable(q, a->kid);
    case RGN_GROUP: case RGN_ATOMIC: return rgx_nullable(q, a->kid);
    default: return 1;
    }
}
static void rgx_emit(RgxEmit *e, uint32_t k);
static uint32_t rgx_split(RgxEmit *e, int lazy) { const uint32_t s = rgx_put_ins(e, RGO_SPLIT, 0, 0, 0); if (!e->large) e->o->i[s].lazy = (uint8_t)lazy; return s; }
/* the way into the body and the one around it */
static void rgx_ways(RgxEmit *e, uint32_t s, uint32_t in, uint32_t out) { if (e->large) return; RgxIns *i = &e->o->i[s]; i->x = i->lazy ? out : in; i->y = i->lazy ? in : out; }
static void rgx_count(RgxEmit *e, uint32_t set, uint32_t min, uint32_t max, int lazy) { const uint32_t s = rgx_put_ins(e, RGO_COUNT, min, max, set); if (!e->large) e->o->i[s].lazy = (uint8_t)lazy; }
static void rgx_plus(RgxEmit *e, uint32_t k, int lazy) { const uint32_t at = e->o->n; rgx_emit(e, k); const uint32_t s = rgx_split(e, lazy); rgx_ways(e, s, at, e->o->n); }
static void rgx_star(RgxEmit *e, uint32_t k, int lazy) {
    const uint32_t s = rgx_split(e, lazy);
    if (rgx_nullable(e->q, k)) { rgx_plus(e, k, lazy); rgx_ways(e, s, s + 1, e->o->n); return; }      /* (?:e+)?: a turn that takes nothing does not begin another */
    rgx_emit(e, k); rgx_put_ins(e, RGO_JUMP, s, 0, 0); rgx_ways(e, s, s + 1, e->o->n);
}
static void rgx_rep(RgxEmit *e, const RgxNode *a) {
    const uint32_t one = rgx_single(e->q, a->kid), min = a->min, max = a->max; const int lazy = a->lazy;
    if (!max) return;
    if (max == RGX_INF) {
        if (!min) { rgx_star(e, a->kid, lazy); return; }
        if (one && min > 1) rgx_count(e, e->q->node[one].a, min - 1, min - 1, lazy); else for (uint32_t k = 1; k < min && !e->large; k++) { const uint32_t begin = e->o->n; rgx_emit(e, a->kid); if (e->o->n == begin) return; }
        rgx_plus(e, a->kid, lazy); return;
    }
    if (one && max > 1) {
        if (!min) { const uint32_t s = rgx_split(e, lazy); rgx_count(e, e->q->node[one].a, 1, max, lazy); rgx_ways(e, s, s + 1, e->o->n); } else rgx_count(e, e->q->node[one].a, min, max, lazy);
        return;
    }
    for (uint32_t k = 0; k < min && !e->large; k++) { const uint32_t begin = e->o->n; rgx_emit(e, a->kid); if (e->o->n == begin) return; }      /* there is nothing in it: a million times nothing */
    if (max > min) {
        uint32_t *s = (uint32_t *)edit_xmalloc((size_t)(max - min) * 4), n = 0;
        for (uint32_t k = min; k < max && !e->large; k++) { s[n++] = rgx_split(e, lazy); rgx_emit(e, a->kid); }
        for (uint32_t k = 0; k < n; k++) rgx_ways(e, s[k], s[k] + 1, e->o->n);
        free(s);
    }
}
static void rgx_chars(const RgxParse *q, uint32_t k, uint64_t *lo, uint64_t *hi);
static void rgx_emit(RgxEmit *e, uint32_t k) {
    const RgxNode a = e->q->node[k];
    if (e->large) return;
    switch (a.t) {
    case RGN_SET: rgx_put_ins(e, RGO_SET, 0, 0, a.a); break;
    case RGN_CAT: {
        if (!e->back) { for (uint32_t c = a.kid; c; c = e->q->node[c].next) rgx_emit(e, c); break; }
        uint32_t n = 0; for (uint32_t c = a.kid; c; c = e->q->node[c].next) n++;
        uint32_t *l = (uint32_t *)edit_xmalloc(((size_t)n + 1) * 4), i = 0, hit = 0; for (uint32_t c = a.kid; c; c = e->q->node[c].next) { if (e->q->node[c].t == RGN_HIT) hit = c; else l[i++] = c; }
        while (i) rgx_emit(e, l[--i]);
        free(l); if (hit) rgx_emit(e, hit);
        break; }
    case RGN_ALT: {
        uint32_t last = UINT32_MAX;                                   /* the jumps to the end, as a chain */
        for (uint32_t c = a.kid; c; c = e->q->node[c].next) {
            if (!e->q->node[c].next) { rgx_emit(e, c); break; }
            const uint32_t s = rgx_split(e, 0); rgx_emit(e, c); last = rgx_put_ins(e, RGO_JUMP, last, 0, 0); rgx_ways(e, s, s + 1, e->o->n);
            if (e->large) return;
        }
        while (last != UINT32_MAX) { const uint32_t b = e->o->i[last].x; e->o->i[last].x = e->o->n; last = b; }
        break; }
    case RGN_REP: rgx_rep(e, &a); break;
    case RGN_GROUP: if (!e->back && e->mode != RGX_LOOSE) rgx_put_ins(e, RGO_SAVE, 2 * a.a, 0, 0); rgx_emit(e, a.kid); if (!e->back && e->mode != RGX_LOOSE) rgx_put_ins(e, RGO_SAVE, 2 * a.a + 1, 0, 0); break;
    case RGN_LOOK: { const uint32_t s = rgx_put_ins(e, RGO_LOOK, 0, 0, a.min); if (!e->large) e->o->i[s].kind = (uint8_t)a.a; break; }
    case RGN_HIT: rgx_put_ins(e, RGO_HIT, a.a, 0, 0); break;
    case RGN_REF:
        if (e->mode != RGX_LOOSE) { rgx_put_ins(e, RGO_REF, a.a, a.min, 0); break; }
        { const uint32_t s = rgx_split(e, 0); rgx_put_ins(e, RGO_SET, 0, 0, e->any); rgx_put_ins(e, RGO_JUMP, s, 0, 0); rgx_ways(e, s, s + 1, e->o->n); } break;
    case RGN_ATOMIC: case RGN_AROUND: {
        const int no = a.a == RGL_NOT_BEHIND || a.a == RGL_NOT_AHEAD, look = a.t == RGN_AROUND;
        if (e->mode == RGX_LOOSE) { if (!look) rgx_emit(e, a.kid); break; }
        if (look && a.min != RGX_INF && (e->mode == RGX_STRICT || no || !a.max)) { const uint32_t s = rgx_put_ins(e, RGO_LOOK, a.min, 0, 0); if (!e->large) e->o->i[s].kind = no ? RGL_NO_BIT : RGL_BIT; break; }
        uint64_t lo = 0, hi = 0; if (look) rgx_chars(e->q, a.kid, &lo, &hi);
        const uint32_t s = rgx_put_ins(e, RGO_SUB, 0, lo < RGX_INF ? (uint32_t)lo : RGX_INF, hi < RGX_INF ? (uint32_t)hi : RGX_INF); if (e->large) break;
        e->o->i[s].kind = (uint8_t)(look ? a.a : RGL_ATOMIC); rgx_emit(e, a.kid); rgx_put_ins(e, RGO_OUT, 0, 0, 0); if (!e->large) e->o->i[s].x = e->o->n;
        break; }
    default: break;
    }
}
static int rgx_program(const RgxParse *q, uint32_t top, int back, int mode, uint32_t any, RgxProg *o) { RgxEmit e = {q, o, back, 0, mode, any}; rgx_emit(&e, top); return !e.large; }

/* ---------------------------------------------------------------- what stands on both sides of a place */
static int rgx_looks(const VcolRegex *re, const RgxIns *i, uint32_t left, uint32_t right) {
    const uint32_t edge = re->nclass, nl = re->low['\n'], cr = re->low['\r'];      /* \n and \r have classes of their own when a look needs them (rgx_make) */
    switch (i->kind) {
    case RGL_BEGIN: return left == edge;
    case RGL_END: return right == edge;
    case RGL_LINE: return left == edge || left == nl;
    case RGL_LINE_END: return right == edge || right == nl;
    case RGL_LINE_CR: return left == edge || left == nl || (left == cr && right != nl);
    case RGL_LINE_END_CR: return right == edge || right == cr || (right == nl && left != cr);
    case RGL_WORD: return rgx_in(re, i->set, left) != rgx_in(re, i->set, right);
    case RGL_NO_WORD: return rgx_in(re, i->set, left) == rgx_in(re, i->set, right);
    case RGL_WORD_BEGIN: return !rgx_in(re, i->set, left) && rgx_in(re, i->set, right);
    case RGL_WORD_END: return rgx_in(re, i->set, left) && !rgx_in(re, i->set, right);
    case RGL_APART: return !(rgx_in(re, i->set, left) && rgx_in(re, i->set, right));
    case RGL_BEHIND: return rgx_in(re, i->set, left);
    case RGL_NOT_BEHIND: return !rgx_in(re, i->set, left);
    case RGL_AHEAD: return rgx_in(re, i->set, right);
    default: return !rgx_in(re, i->set, right);
    }
}
static void rgx_sides(VcolRegex *re) {                                /* classes between which no look tells a difference */
    const uint32_t n = re->nclass + 2; re->side = (uint32_t *)edit_xcalloc((size_t)n * 4); uint32_t nl = 0;
    for (uint32_t g = 0; g <= re->naround; g++) { const RgxProg *o = g ? &re->around[g - 1].p : &re->go; for (uint32_t k = 0; k < o->n; k++) if (o->i[k].op == RGO_LOOK && o->i[k].kind < RGL_BIT) nl++; }
    re->looks = nl > 0; if (!nl) return;
    uint64_t *sig = (uint64_t *)edit_xcalloc((size_t)n * 8);
    for (uint32_t g = 0; g <= re->naround; g++) for (uint32_t k = 0; k < (g ? re->around[g - 1].p.n : re->go.n); k++) {
        const RgxIns *i = g ? &re->around[g - 1].p.i[k] : &re->go.i[k]; if (i->op != RGO_LOOK || i->kind >= RGL_BIT) continue;
        for (uint32_t c = 0; c < n; c++) {
            const uint64_t v = i->kind < RGL_WORD ? (c == re->nclass) + 2u * (c == re->low['\n']) + 4u * (c == re->low['\r']) : (uint64_t)rgx_in(re, i->set, c) + 8;
            sig[c] = (sig[c] ^ (v + 1)) * 1099511628211ull; sig[c] ^= sig[c] >> 29;
        }
    }
    for (uint32_t c = 0; c < n; c++) { uint32_t d = 0; while (sig[d] != sig[c]) d++; re->side[c] = d; }
    free(sig);
}

/* ---------------------------------------------------------------- bytes that every hit has */
static uint64_t rgx_plus_n(uint64_t a, uint64_t b) { return a == UINT64_MAX || b == UINT64_MAX || a + b < a ? UINT64_MAX : a + b; }
static uint64_t rgx_widest(const RgxParse *q, int enc, uint32_t k) {  /* bytes, at most */
    const RgxNode *a = &q->node[k]; uint64_t w = 0;
    switch (a->t) {
    case RGN_SET: { if (enc == 1) return 1; const RgxSpan *s = &q->set[a->a]; const uint32_t top = s->n ? q->range[s->at + s->n - 1][1] : 0; if (enc) return top > 0xFFFF ? 4 : 2; return top < 0x80 ? 1 : top < 0x800 ? 2 : top < 0x10000 ? 3 : 4; }
    case RGN_CAT: for (uint32_t c = a->kid; c; c = q->node[c].next) w = rgx_plus_n(w, rgx_widest(q, enc, c)); return w;
    case RGN_ALT: for (uint32_t c = a->kid; c; c = q->node[c].next) { const uint64_t v = rgx_widest(q, enc, c); if (v > w) w = v; } return w;
    case RGN_GROUP: case RGN_ATOMIC: return rgx_widest(q, enc, a->kid);
    case RGN_REF: return UINT64_MAX;
    case RGN_REP: w = rgx_widest(q, enc, a->kid); return !w || !a->max ? 0 : a->max == RGX_INF || w == UINT64_MAX || w > UINT64_MAX / a->max ? UINT64_MAX : w * a->max;
    default: return 0;
    }
}
static void rgx_chars(const RgxParse *q, uint32_t k, uint64_t *lo, uint64_t *hi) {      /* characters, at least and at most */
    const RgxNode *a = &q->node[k]; uint64_t l, h; *lo = *hi = 0;
    switch (a->t) {
    case RGN_SET: *lo = *hi = 1; break;
    case RGN_CAT: for (uint32_t c = a->kid; c; c = q->node[c].next) { rgx_chars(q, c, &l, &h); *lo += l; *hi = rgx_plus_n(*hi, h); } break;
    case RGN_ALT: *lo = UINT64_MAX; for (uint32_t c = a->kid; c; c = q->node[c].next) { rgx_chars(q, c, &l, &h); if (l < *lo) *lo = l; if (h > *hi) *hi = h; } break;
    case RGN_GROUP: case RGN_ATOMIC: rgx_chars(q, a->kid, lo, hi); break;
    case RGN_REF: *hi = UINT64_MAX; break;
    case RGN_REP: rgx_chars(q, a->kid, &l, &h); *lo = l * a->min; *hi = !h || !a->max ? 0 : a->max == RGX_INF || h > UINT64_MAX / a->max ? UINT64_MAX : h * a->max; break;
    default: break;
    }
    if (*lo > RGX_INF) *lo = RGX_INF;
}
typedef struct { const RgxParse *q; int enc; RgxLit now, best; uint64_t before, best_before, at; int broken, all; } RgxLits;      /* before: of `now`, at: where the walk is. all: nothing but these bytes was met */
static uint32_t rgx_lit_worth(const RgxLit *l, uint64_t before) { uint32_t v = 0; for (uint32_t k = 0; k < l->n; k++) v += rgx_rare(l->b[k]) + (l->fold[k] ? 0 : 1) + 2; return before == UINT64_MAX ? v / 4 : before > 64 ? v / 2 : v; }
static void rgx_lit_end(RgxLits *s) {
    if (s->now.n && rgx_lit_worth(&s->now, s->before) > rgx_lit_worth(&s->best, s->best_before)) { s->best = s->now; s->best_before = s->before; }
    s->now.n = 0; s->before = s->at;
}
static void rgx_lit_walk(RgxLits *s, uint32_t k) {
    const RgxNode *a = &s->q->node[k];
    switch (a->t) {
    case RGN_SET: {
        const RgxSpan *v = &s->q->set[a->a]; const uint32_t *r = v->n ? s->q->range[v->at] : NULL; uint32_t c = 0; int fold = 0, good = 0; uint8_t u[4];
        if (v->n == 1 && r[0] == r[1]) { c = r[0]; good = 1; }
        else if (v->n == 2 && r[0] == r[1] && r[2] == r[3] && r[0] >= 'A' && r[0] <= 'Z' && r[2] == r[0] + 32) { c = r[2]; fold = 1; good = 1; }
        const uint32_t n = good ? rgx_put(s->enc, c, u) : 0;
        if (!good) { s->at = rgx_plus_n(s->at, rgx_widest(s->q, s->enc, k)); rgx_lit_end(s); s->all = 0; break; }
        if (s->now.n + n > RGX_LIT) { rgx_lit_end(s); s->all = 0; }
        for (uint32_t i = 0; i < n; i++) { s->now.b[s->now.n] = u[i]; s->now.fold[s->now.n++] = fold && (n == 1 || u[i]) ? 32 : 0; }
        s->at = rgx_plus_n(s->at, n); break; }
    case RGN_CAT: for (uint32_t c = a->kid; c; c = s->q->node[c].next) rgx_lit_walk(s, c); break;
    case RGN_GROUP: case RGN_ATOMIC: rgx_lit_walk(s, a->kid); s->all = 0; break;      /* the groups have to be found too */
    case RGN_REF: s->all = 0; s->at = UINT64_MAX; rgx_lit_end(s); break;
    case RGN_REP:
        s->all = 0; rgx_lit_end(s);
        if (a->min) {                                                 /* its first turn has to be there */
            const uint64_t at = s->at; rgx_lit_walk(s, a->kid); rgx_lit_end(s); s->at = at;
        }
        s->at = rgx_plus_n(s->at, rgx_widest(s->q, s->enc, k)); rgx_lit_end(s); break;
    case RGN_ALT: s->all = 0; s->at = rgx_plus_n(s->at, rgx_widest(s->q, s->enc, k)); rgx_lit_end(s); break;
    case RGN_LOOK: case RGN_AROUND: s->all = 0; break;
    default: break;
    }
}
static void rgx_lits(VcolRegex *re, const RgxParse *q, uint32_t top) {
    RgxLits s; memset(&s, 0, sizeof s); s.q = q; s.enc = re->enc; s.all = 1; rgx_lit_walk(&s, top); const int whole = s.all && s.now.n; rgx_lit_end(&s);
    if (!s.best.n) return;
    if (!whole && re->enc < 2 && s.best.n == 1 && rgx_rare(s.best.b[0]) < 3) return;      /* a blank or an e is everywhere */
    if (!whole && re->enc >= 2 && s.best.n == 2 && rgx_rare(s.best.b[re->enc == 3]) < 3) return;
    re->lit = s.best; re->lit_before = s.best_before; re->has_lit = 1; re->simple = whole && re->npattern == 1; rgx_lit_pick(&re->lit);
}
/* with which bytes a hit can begin. A look is taken as true */
static void rgx_firsts(VcolRegex *re) {
    const uint32_t nc = re->nclass; uint8_t *yes = (uint8_t *)edit_xcalloc(nc), *seen = (uint8_t *)edit_xcalloc(re->go.n); uint32_t *stack = (uint32_t *)edit_xmalloc(((size_t)re->go.n + 2) * 2 * 4), n = 0; int empty = 0;
    stack[n++] = 0;
    while (n) {
        const uint32_t pc = stack[--n]; if (seen[pc]) continue;
        seen[pc] = 1; const RgxIns *i = &re->go.i[pc];
        switch (i->op) {
        case RGO_SET: case RGO_COUNT: for (uint32_t c = 0; c < nc; c++) if (rgx_in(re, i->set, c)) yes[c] = 1; break;
        case RGO_SPLIT: stack[n++] = i->x; stack[n++] = i->y; break;
        case RGO_JUMP: stack[n++] = i->x; break;
        case RGO_HIT: case RGO_REF: empty = 1; break;
        case RGO_SUB: stack[n++] = i->kind == RGL_ATOMIC ? pc + 1 : i->x; break;
        default: stack[n++] = pc + 1; break;
        }
    }
    if (!empty && re->enc < 2) {
        uint8_t high = 0; if (!re->enc) for (uint32_t b = 0; b < re->nblock && !high; b++) for (uint32_t c = b == re->page[0] ? 128 : 0; c < 256; c++) if (yes[re->block[b][c]]) high = 1;
        uint32_t some = 0, spans = 0; for (uint32_t b = 0; b < 256; b++) { re->first[b] = re->enc == 1 || b < 128 ? yes[re->low[b]] : high; some += re->first[b]; }
        for (uint32_t b = 0; b < 256 && spans <= 4; b++) if (re->first[b] && (!b || !re->first[b - 1])) { uint32_t z = b; while (z < 255 && re->first[z + 1]) z++; if (spans < 4) { re->span[spans][0] = (uint8_t)b; re->span[spans][1] = (uint8_t)(z - b); } spans++; }
        re->nspan = spans <= 4 ? spans : 0; re->has_first = some < 200;
    }
    free(yes); free(seen); free(stack);
}
