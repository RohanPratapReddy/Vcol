/* codec/card.c: the last steps of a chunk for a graphics card: see card.h. Part of vcol.c, after program.c. */

static uint8_t *card_room(CardStage *s, uint64_t n, uint64_t *at) {                 /* n bytes in the stage, and 80 behind them that may be read, besides room for the list; NULL: full */
    const uint64_t from = up(s->used, 16);
    if (from > s->cap || n > s->cap - from || s->cap - from - n < 80 + s->list) return NULL;
    s->used = from + n;
    *at = s->at + from;
    return s->p + from;
}
static uint64_t card_put(CardStage *s, const void *p, uint64_t n) {                 /* -> where it will lie on the card, 0: full */
    uint64_t at = 0;
    uint8_t *o = card_room(s, n, &at);
    if (o) memcpy(o, p, n);
    return at;
}

/* From the end: a quotient or a table, an addition, running sums, then planes, bits or runs. A step is left to the card when nobody else reads what it gives */
static void card_plan(V5File *f, const uint8_t *g, uint64_t bytes, uint8_t *want, const uint8_t *uses, CardPlan *q) {
    int from[256], mine[8], n = 0, i = -1;
    unsigned w = 0, reg = 0;                               /* the numbers that the steps so far start from: their bytes and register */
    double up_bytes = 0;                                   /* for each of them */
    memset(from, -1, sizeof from);
    for (unsigned k = 0; k < g[0]; k++) if (want[k]) { const Ins x = ins_at(g, k); if (x.op == V5_EMIT) reg = x.a; else from[x.out] = (int)k; }
#define BACK() (uses[reg] == 1 && from[reg] >= 0 ? from[reg] : -1)
#define OP(k) (i >= 0 ? ins_at(g, (unsigned)i).op == (k) : 0)
    i = BACK();
    if (OP(V5_DICT)) {
        const Ins x = ins_at(g, (unsigned)i);
        char e[8];
        const v5f_Model *m = model(f, x.arg, e, sizeof e);
        const uint64_t tw = m ? v5f_r32(m->data) : 0, count = m ? v5f_r32(m->data + 4) : 0;
        if (!width_ok((uint32_t)tw) || tw <= (count <= 256 ? 1u : count <= 65536 ? 2u : 4u) || tw * count > bytes / 4) return;
        q->steps = 1; q->kind = CELL_NUMBERS; q->reg = x.a; q->sw = x.b; q->w = (uint8_t)tw; q->table = x.arg + 1;
        want[i] = 0;
        reg = x.a; i = BACK();
        if (OP(V5_RUNS)) {                                 /* runs of indices */
            const Ins y = ins_at(g, (unsigned)i);
            if ((y.arg & 255) == x.b) { q->steps = 2; q->kind = CELL_RUNS; q->reg = y.a; q->len = y.b; q->dw = (uint8_t)(y.arg >> 8); want[i] = 0; }
        }
        return;
    }
    if (OP(V5_SCALE)) { const Ins x = ins_at(g, (unsigned)i); mine[n++] = i; q->scale = (uint8_t)(x.b + 1); q->w = (uint8_t)x.arg; w = 8; reg = x.a; i = BACK(); }
    if (OP(V5_ADD)) {
        const Ins x = ins_at(g, (unsigned)i);
        if (!w || w == x.arg) { mine[n++] = i; q->add = 1; q->plus = x.b; w = x.arg; reg = x.a; i = BACK(); }
    }
    if (OP(V5_DELTA)) {
        const Ins x = ins_at(g, (unsigned)i);
        if (!w || w == (x.arg & 255)) { mine[n++] = i; q->sums = (uint8_t)(x.arg & 255); q->dw = (uint8_t)(x.arg >> 8 & 255); q->zig = x.arg >> 16 != 0; q->first = x.a; if (!q->w) q->w = q->sums; w = q->dw; reg = x.b; i = BACK(); }
    }
    q->kind = CELL_NUMBERS; q->reg = (uint8_t)reg; q->sw = (uint8_t)w; up_bytes = w;
    if (OP(V5_PLANES)) {
        const Ins x = ins_at(g, (unsigned)i);
        if (width_ok(x.b) && (!w || w == x.b)) {
            mine[n++] = i; q->kind = CELL_PLANES; q->planes = q->sw = x.b; q->reg = x.a; w = x.b; up_bytes = 0;
            for (unsigned k = 0; k < x.b; k++) up_bytes += from[x.a + k] < 0 || ins_at(g, (unsigned)from[x.a + k]).op != V5_CONST;
        }
    } else if (OP(V5_BITS)) {
        const Ins x = ins_at(g, (unsigned)i);
        if (!w || w == x.arg) { mine[n++] = i; q->kind = CELL_BITS; q->bits = x.b; q->sw = (uint8_t)x.arg; q->reg = x.a; w = x.arg; up_bytes = x.b / 8.0; }
    } else if (OP(V5_RUNS)) {
        const Ins x = ins_at(g, (unsigned)i);
        if (!q->sums && (!w || w == (x.arg & 255))) { mine[n++] = i; q->kind = CELL_RUNS; q->sw = (uint8_t)(x.arg & 255); q->len = x.b; q->dw = (uint8_t)(x.arg >> 8); q->reg = x.a; w = q->sw; up_bytes = 0; }
    }
#undef BACK
#undef OP
    if (!q->w) q->w = (uint8_t)w;
    if (!n || up_bytes * 5 > q->w * 4.0) { memset(q, 0, sizeof *q); return; }        /* the same bytes would travel: the processor is fast enough */
    for (int k = 0; k < n; k++) want[mine[k]] = 0;
    q->steps = (uint8_t)n;
}

/* the steps before are done: r. Everything the kernel relies on is checked here -> 0, or CARD_NO, also for a chunk that is wrong */
static int card_take(V5File *f, const CardPlan *q, const Reg *r, uint64_t bytes) {
    static const double p10[19] = {1, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18};
    CardStage *s = f->card;
    const Reg *a = &r[q->reg];
    const uint64_t used = s->used, n = bytes / q->w, groups = (n + CELL_GROUP - 1) / CELL_GROUP, m = q->sums ? n - 1 : n;      /* m: numbers of the source */
    const uint32_t ntables = s->ntables;
    CardCell c = {0};
    uint8_t *tmp = NULL; uint64_t cap = 0, at = 0;
    if (!n || n > UINT32_MAX || bytes % q->w || s->ncells == CARD_CELLS) return CARD_NO;
#define NO do { step_give(f, tmp, cap); s->used = used; s->ntables = ntables; return CARD_NO; } while (0)
#define PUT(to, p, len) do { if (!((to) = card_put(s, p, len))) NO; } while (0)
    s->list = (s->ncells + 1) * sizeof(CardCell) + 4 * (s->groups + groups) + 2 * (80 + 16);      /* what card_close will need */
    c.out = s->out; c.n = (uint32_t)n; c.group = s->groups; c.kind = q->kind; c.w = q->w; c.sw = q->sw; c.bits = q->bits;
    const uint8_t *packed = NULL;
    if (q->table) {                                        /* the indices as small as they can be, all inside the table */
        const v5f_Model *t = &f->models[q->table - 1];
        const uint32_t count = v5f_r32(t->data + 4);
        uint64_t lo = 0, hi = 0;
        const uint64_t have = q->kind == CELL_RUNS ? count_of(a->n, q->sw) : n;
        if (a->rep || !have || have == UINT64_MAX || a->n != have * q->sw) NO;
        vk()->minmax(a->p, have, q->sw, 0, &lo, &hi);
        if (hi >= count) NO;
        const unsigned small = hi < 256 ? 1 : hi < 65536 ? 2 : 4;
        if (q->kind == CELL_NUMBERS) {
            c.sw = small < q->sw ? small : q->sw;
            uint8_t *o = card_room(s, n * c.sw, &at);
            if (!o) NO;
            if (small < q->sw) vk()->resize(o, small, a->p, n, q->sw); else memcpy(o, a->p, a->n);
            c.src[0] = at;
        }
        for (uint32_t k = 0; k < s->ntables; k++) if (s->table[k].model == q->table) c.table = s->table[k].at;
        if (!c.table) {
            PUT(c.table, t->data + 8, (uint64_t)count * q->w);
            if (s->ntables < CARD_TABLES) { s->table[s->ntables].model = q->table; s->table[s->ntables++].at = c.table; }
        }
    }
    if (q->kind == CELL_PLANES) {
        int some = 0;
        for (unsigned k = 0; k < q->planes; k++) {
            if (a[k].rep) { if (a[k].n != 1) NO; c.fixed |= (uint64_t)a[k].p[0] << (8 * k); continue; }
            if (a[k].n != m) NO;
            if (m) PUT(c.src[k], a[k].p, m);
            some = 1;
        }
        if (!some) NO;
    } else if (q->kind == CELL_BITS) {
        if (a->rep || !a->n || a->p[0] > 7 || (a->n == 1 && a->p[0]) || 8 * (a->n - 1) - a->p[0] != m * q->bits) NO;
        uint8_t *o = card_room(s, a->n - 1, &at);
        if (!o) NO;
        memcpy(o, a->p + 1, a->n - 1);
        c.src[0] = at; packed = o;
    } else if (q->kind == CELL_RUNS) {
        const Reg *l = &r[q->len];
        const uint64_t runs = count_of(a->n, q->sw);
        if (a->rep || l->rep || !runs || runs == UINT64_MAX || count_of(l->n, q->dw) != runs || vk()->total(l->p, runs, q->dw) != n) NO;
        PUT(c.src[0], a->p, a->n);
        uint8_t *ends = card_room(s, runs * 4, &at);
        if (!ends) NO;
        c.src[1] = at;
        uint8_t *base = card_room(s, (groups + 1) * 8, &at);
        if (!base) NO;
        c.base = at;
        uint64_t end = 0, of = 0;                          /* the run that number 256 * of lies in */
        for (uint64_t k = 0; k < runs; k++) {
            end += rn(l->p + k * q->dw, q->dw);
            wn(ends + 4 * k, end, 4);
            for (; of < groups && of * CELL_GROUP < end; of++) wn(base + 8 * of, k, 8);
        }
        wn(base + 8 * groups, runs - 1, 8);
    } else if (!q->table) {
        if (a->rep || a->n != m * q->sw) NO;
        if (m) PUT(c.src[0], a->p, a->n);
    }
    if (q->sums) {                                         /* where each group begins: the processor adds up once, which is quick in its cache */
        const Reg *first = &r[q->first];
        if (first->rep || first->n != q->sums) NO;
        const uint64_t dbytes = q->kind == CELL_NUMBERS ? 0 : up(m, 8) * q->dw + 64;
        if (!(tmp = step_take(f, n * q->sums + 64 + dbytes, &cap))) NO;
        uint8_t *all = tmp + dbytes;
        const uint8_t *d = tmp;
        if (q->kind == CELL_NUMBERS) d = a->p;
        else if (q->kind == CELL_BITS) vk()->bits(tmp, packed, up(m, 8), q->bits, q->dw);
        else {
            const uint8_t *of[8]; uint32_t same = 0;
            for (unsigned k = 0; k < q->planes; k++) { of[k] = a[k].p; if (a[k].rep) same |= 1u << k; }
            vk()->planes(tmp, of, same, m, q->planes);
        }
        vk()->sums(all, d, m, rn(first->p, q->sums), q->sums, q->dw, q->zig);
        uint8_t *base = card_room(s, groups * 8, &at);
        if (!base) NO;
        for (uint64_t k = 0; k < groups; k++) wn(base + 8 * k, rn(all + k * CELL_GROUP * q->sums, q->sums), 8);
        c.base = at; c.sums = 1; c.zig = q->zig;
        step_give(f, tmp, cap); tmp = NULL; cap = 0;
    }
    if (q->add) {
        const Reg *b = &r[q->plus];
        const unsigned w = q->sums ? q->sums : q->sw;
        if (b->n != w) NO;
        c.add = rn(b->p, w);
    }
    if (q->scale) c.by = p10[q->scale - 1];
#undef PUT
#undef NO
    s->cell[s->ncells++] = c;
    s->groups += (uint32_t)groups;
    s->took = 1;
    return 0;
}
/* the list of the chunks behind their bytes: then the stage can go up. cells, which: for nv_cells -> 0, -1: no room (card_need says how much there has to be) */
static uint64_t card_need(uint64_t bytes, uint64_t chunks) { return bytes + chunks * (sizeof(CardCell) + 12 * 96) + bytes / CELL_GROUP * 12 + 4096; }
static int card_close(CardStage *s, uint64_t *cells, uint64_t *which) {
    uint64_t at = 0;
    s->list = 0;
    if (!(*cells = card_put(s, s->cell, s->ncells * sizeof(CardCell)))) return -1;
    uint8_t *w = card_room(s, 4ull * s->groups, &at);
    if (!w) return -1;
    *which = at;
    for (uint32_t k = 0; k < s->ncells; k++) for (uint32_t j = s->cell[k].group, e = j + (s->cell[k].n + CELL_GROUP - 1) / CELL_GROUP; j < e; j++) wn(w + 4ull * j, k, 4);
    return 0;
}
static void card_clear(CardStage *s) { s->used = s->list = 0; s->ncells = s->groups = s->ntables = 0; s->on = s->took = 0; }
