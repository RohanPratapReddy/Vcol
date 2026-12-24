/* write/plan.c: programs under construction and the search for the cheapest plan (SPEC 19.8). Part of vcol.c, which includes it. */

/* Programs under construction, plans, the steps that turn an array into simpler arrays, and the search for the cheapest plan (SPEC.md 19.8).
 * A plan is a tree: a step name and one plan for every array the step gives; its leaves are "leaf" (bytes) and "pack" (wider numbers as one byte string).
 * Cost of a program = (stored bytes + 2 per stream + the program's share) x ns per byte + decode time. */

/* ================================================================================================ programs */

W5Asm *w5asm_new(const W5Opt *o, double share) {
    W5Asm *s = (W5Asm *)w5_zalloc(sizeof *s);
    s->opt = o;
    s->share = share;
    return s;
}
void w5asm_free(W5Asm *s) {
    if (!s) return;
    for (uint32_t k = 0; k < s->nst; k++) if (s->st[k].own) free(s->st[k].p);
    free(s->st);
    free(s->ins);
    free(s->groups);
    free(s);
}
static inline void put_ins(W5Asm *s, W5Ins i) {
    if (s->nins == s->capins) { s->capins = s->capins * 2 + 16; s->ins = (W5Ins *)w5_realloc(s->ins, s->capins * sizeof *s->ins); }
    s->ins[s->nins++] = i;
}
static inline uint32_t stage_of(int code) {
    switch (code) {
    case V5_SIZES: return 0x10; case V5_SYMBOLS: return 0x80; case V5_ZSTD: return 0x20; case V5_COPY: return 0x20; case V5_HUFFMAN: return 0x08;
    case V5_ANS: return 0x80; case V5_MARKOV: return 0x10; case V5_RANGE: return 0x10; case V5_LZMA: return 0x30; case V5_TEXT: return 0x10; case V5_GSRVQ: return 0x02; case V5_ATOMS: return 0x04; case V5_PATCH: return 0x40;
    default: return 0;
    }
}
uint32_t w5op(W5Asm *s, int code, uint32_t a, uint32_t b, uint32_t arg, double size) {
    uint32_t r = s->regs++;
    W5Ins i = {(uint8_t)code, r, a, b, arg};
    put_ins(s, i);
    s->ns += W5_NS[code] * size;
    s->stages |= stage_of(code);
    return r;
}
static inline void put_stream(W5Asm *s, uint8_t *p, uint64_t n, int own) {
    if (s->nst == s->capst) { s->capst = s->capst * 2 + 8; s->st = (W5Stream *)w5_realloc(s->st, s->capst * sizeof *s->st); }
    s->st[s->nst].p = p; s->st[s->nst].n = n; s->st[s->nst].own = own;
    s->nst++;
}
uint32_t w5load_own(W5Asm *s, uint8_t *p, uint64_t n) { put_stream(s, p, n, 1); return w5op(s, V5_LOAD, 0, 0, 0, 0); }
uint32_t w5load(W5Asm *s, const uint8_t *p, uint64_t n) {
    uint8_t *q = (uint8_t *)w5_alloc(n);
    if (n) memcpy(q, p, n);
    return w5load_own(s, q, n);
}
void w5emit(W5Asm *s, uint32_t reg, uint32_t col) { W5Ins i = {V5_EMIT, 0, reg, 0, col}; put_ins(s, i); }
uint64_t w5bytes(const W5Asm *s) { uint64_t t = 0; for (uint32_t k = 0; k < s->nst; k++) t += s->st[k].n; return t; }
double w5cost(const W5Asm *s) {
    return ((double)(w5bytes(s) + (uint64_t)s->opt->lw * s->nst) + 8 * s->share * (double)s->nins) * s->opt->ns_byte + s->ns;
}

uint32_t w5leaf(W5Asm *s, W5A x, int full, int step, int at) {
    uint64_t n = w5a_bytes(x) / step;
    if (!n) return w5load(s, NULL, 0);
    if (n <= 16) {
        uint8_t b[16];
        for (uint64_t k = 0; k < n; k++) b[k] = x.p[at + k * step];
        int same = 1;
        for (uint64_t k = 1; k < n; k++) same &= b[k] == b[0];
        return !full && same ? w5op(s, V5_CONST, 0, 0, b[0], 0) : w5load(s, b, n);
    }
    const W5Opt *o = s->opt;
    uint64_t cap = 3 * n + 2048;
    uint8_t *z = (uint8_t *)w5_alloc(cap);
    int code = 0;
    int64_t k = v5_pack(z, cap, x.p + at, n, step, o->level, o->ns_byte, W5_NS, (full ? 0 : 1) | (o->level >= 2 ? 2 : 0) | (o->optimize && o->level > 6 && !w5_late(o) ? 4 : 0), &code);      /* LZMA: where chunks are written at the real level */
    if (k < 0) { free(z); k = 0; code = V5_LOAD; }                 /* no memory for a coder: as it is */
    if (code == V5_CONST) { uint8_t c = z[0]; free(z); return w5op(s, V5_CONST, 0, 0, c, 0); }
    /* the slow text model, only where the asked read speed pays for it: bytes to fetch + time to decode, by read_speed also when size is optimized */
    if ((code == V5_ZSTD || code == V5_LZMA) && step == 1 && n >= 4096 && n <= 1u << 23 && .3 * (double)k * o->read_ns > (W5_NS[V5_TEXT] - W5_NS[code]) * (double)n && !w5_late(o)) {
        uint8_t *t = (uint8_t *)w5_alloc((size_t)k + 16);
        uint32_t arg;
        int64_t m = v5_text_pack(t, (size_t)k + 8, x.p + at, n, &arg);
        if (m > 0 && (double)m * o->read_ns + W5_NS[V5_TEXT] * (double)n < (double)k * o->read_ns + W5_NS[code] * (double)n) { free(z); z = t; k = m; code = V5_TEXT; }
        else free(t);
    }
    z = (uint8_t *)w5_realloc(z, (size_t)k);
    if (code == V5_LOAD) return w5load_own(s, z, (uint64_t)k);
    uint32_t r = w5load_own(s, z, (uint64_t)k);
    return w5op(s, code, r, 0, code == V5_LZMA ? v5_lzma_arg((size_t)n) : code == V5_TEXT ? v5_text_arg((size_t)n) : 0, (double)n);
}

uint32_t w5beside(W5Asm *s, const uint32_t *regs, uint32_t n) {
    uint32_t first = s->regs;
    s->regs += n;
    for (uint32_t i = 0; i < s->nins; i++) {
        if (s->ins[i].c == V5_EMIT) continue;
        for (uint32_t k = 0; k < n; k++) if (s->ins[i].o == regs[k]) { s->ins[i].o = first + k; break; }
    }
    return first;
}
static inline int two(int c) {
    return c == V5_ADD || c == V5_DELTA || c == V5_RUNS || c == V5_SPARSE || c == V5_ATOMS || c == V5_PATCH || c == V5_PATCHIN || c == V5_JOIN || c == V5_MOTION ||
           c == V5_FILTER || c == V5_TIMES;
}
void w5tidy(W5Asm *s) {
    uint32_t most = 0;
    for (uint32_t i = 0; i < s->nins; i++) if (s->ins[i].c != V5_EMIT && s->ins[i].o + 1 > most) most = s->ins[i].o + 1;
    uint32_t *nw = (uint32_t *)w5_alloc((most + 1) * sizeof *nw);
    uint8_t *used = (uint8_t *)w5_zalloc(most + 1);
    for (uint32_t i = 0; i < s->nins; i++) if (s->ins[i].c != V5_EMIT) used[s->ins[i].o] = 1;
    uint32_t k = 0;
    for (uint32_t r = 0; r < most; r++) if (used[r]) nw[r] = k++;
    for (uint32_t i = 0; i < s->nins; i++) {
        W5Ins *q = &s->ins[i];
        int c = q->c;
        q->o = c != V5_EMIT ? nw[q->o] : 0;
        if (c != V5_LOAD && c != V5_CONST) q->a = nw[q->a];
        if (two(c)) q->b = nw[q->b];
    }
    s->regs = k;
    free(nw);
    free(used);
}
int w5fits(const W5Asm *s) {
    if (s->nins > 250 || s->nst > 250) return 0;
    uint8_t seen[256] = {0};
    uint32_t distinct = 0;
    for (uint32_t i = 0; i < s->nins; i++) {
        uint32_t o = s->ins[i].o;
        if (o >= 256) { /* more than 255 different numbers can only come with more instructions than fit */
            /* count it as distinct; there are at most 250 instructions, so the set has at most 250 members anyway */
            distinct++;
            continue;
        }
        if (!seen[o]) { seen[o] = 1; distinct++; }
    }
    return distinct <= 255;
}

/* ================================================================================================ plans */

W5Name w5_name(int id, int a0, int a1, int a2) { W5Name n; memset(&n, 0, sizeof n); n.id = (uint8_t)id; n.a[0] = a0; n.a[1] = a1; n.a[2] = a2; return n; }
static inline int same_name(W5Name a, W5Name b) { return a.id == b.id && a.in == b.in && a.a[0] == b.a[0] && a.a[1] == b.a[1] && a.a[2] == b.a[2]; }

const W5Plan *w5_plan(W5PlanTab *t, W5Name name, uint32_t nsub, const W5Plan *const *sub) {
    uint64_t h = 1469598103934665603ull;
    const uint8_t *nb = (const uint8_t *)&name;
    for (size_t k = 0; k < sizeof name; k++) h = (h ^ nb[k]) * 1099511628211ull;
    for (uint32_t k = 0; k < nsub; k++) h = (h ^ (uint64_t)(uintptr_t)sub[k]) * 1099511628211ull;
    h ^= nsub;
    VCOL_LOCK(&t->lock, "plans");
    uint64_t slot = h & (W5_PLAN_SLOTS - 1);
    for (W5Plan *p = t->slot[slot]; p; p = p->next)
        if (p->hash == h && p->nsub == nsub && same_name(p->name, name) && (!nsub || !memcmp(p->sub, sub, nsub * sizeof *sub))) { VCOL_UNLOCK(&t->lock); return p; }
    W5Plan *p = (W5Plan *)w5_zalloc(sizeof *p);
    p->name = name; p->nsub = nsub; p->hash = h;
    for (uint32_t k = 0; k < nsub; k++) p->sub[k] = sub[k];
    p->next = t->slot[slot];
    t->slot[slot] = p;
    VCOL_UNLOCK(&t->lock);
    return p;
}
const W5Plan *w5_plan0(W5PlanTab *t, int id) { return w5_plan(t, w5_name(id, 0, 0, 0), 0, NULL); }
void w5_plans_init(W5PlanTab *t) { memset(t, 0, sizeof *t); pthread_mutex_init(&t->lock, NULL); }
void w5_plans_free(W5PlanTab *t) {
    for (int k = 0; k < W5_PLAN_SLOTS; k++) for (W5Plan *p = t->slot[k], *n; p; p = n) { n = p->next; free(p); }
    pthread_mutex_destroy(&t->lock);
}

/* ================================================================================================ numbers */

typedef __int128 i128;
static inline i128 val(W5A x, uint64_t k) { return x.k == 'u' ? (i128)w5a_u(x, k) : (i128)w5a_i(x, k); }
/* a loop over all values with their width known to the compiler: T is the unsigned type, S the signed one */
#define W5_BY_WIDTH(w, LOOP) switch (w) { case 1: LOOP(uint8_t, int8_t) break; case 2: LOOP(uint16_t, int16_t) break; case 4: LOOP(uint32_t, int32_t) break; default: LOOP(uint64_t, int64_t) }
static inline void range_of(W5A x, i128 *lo, i128 *hi) {
    if (x.n && (x.k == 'i' || x.k == 'u')) {
#define LOOP(T, S) { T v; memcpy(&v, x.p, sizeof v); \
        if (x.k == 'i') { S a = (S)v, b = a; for (uint64_t k = 0; k < x.n; k++) { S s; memcpy(&s, x.p + k * sizeof s, sizeof s); if (s < a) a = s; if (s > b) b = s; } *lo = a; *hi = b; } \
        else { T a = v, b = v; for (uint64_t k = 0; k < x.n; k++) { T s; memcpy(&s, x.p + k * sizeof s, sizeof s); if (s < a) a = s; if (s > b) b = s; } *lo = a; *hi = b; } }
        W5_BY_WIDTH(x.w, LOOP)
#undef LOOP
        return;
    }
    *lo = *hi = 0;
    for (uint64_t k = 0; k < x.n; k++) { i128 v = val(x, k); if (!k || v < *lo) *lo = v; if (!k || v > *hi) *hi = v; }
}
static inline int bitlen(i128 v) { if (v < 0) v = -v; int b = 0; while (v) { b++; v >>= 1; } return b; }
static inline uint64_t plan_mask_of(i128 v, int w) { uint64_t u = (uint64_t)v; return w == 8 ? u : u & ((1ull << 8 * w) - 1); }
static inline int64_t prod(const uint32_t *s, uint32_t a, uint32_t b) { int64_t p = 1; for (uint32_t k = a; k < b; k++) p *= s[k]; return p; }

/* x - lo, wrapping, as unsigned numbers of x's width */
static inline W5A minus(W5A x, i128 lo) {
    W5A y = w5a_new(x.n, x.w, 'u');
    uint64_t m = plan_mask_of(lo, x.w);
#define LOOP(T, S) for (uint64_t k = 0; k < x.n; k++) { T v; memcpy(&v, x.p + k * sizeof v, sizeof v); v = (T)(v - (T)m); memcpy(y.p + k * sizeof v, &v, sizeof v); }
    W5_BY_WIDTH(x.w, LOOP)
#undef LOOP
    return y;
}
static inline W5A as_u(W5A x) { W5A y = x; y.own = NULL; y.k = 'u'; return y; }
static inline W5A narrowed(W5A x, int w) {
    W5A y = w5a_new(x.n, w, 'u');
#define TO(T, U) for (uint64_t k = 0; k < x.n; k++) { T v; memcpy(&v, x.p + k * sizeof v, sizeof v); U u = (U)v; memcpy(y.p + k * sizeof u, &u, sizeof u); }
#define LOOP(T, S) switch (w) { case 1: TO(T, uint8_t) break; case 2: TO(T, uint16_t) break; case 4: TO(T, uint32_t) break; default: TO(T, uint64_t) }
    W5_BY_WIDTH(x.w, LOOP)
#undef LOOP
#undef TO
    return y;
}
static inline uint64_t umax(W5A x) {
    uint64_t m = 0;
#define LOOP(T, S) { T a = 0; for (uint64_t k = 0; k < x.n; k++) { T v; memcpy(&v, x.p + k * sizeof v, sizeof v); if (v > a) a = v; } m = a; }
    W5_BY_WIDTH(x.w, LOOP)
#undef LOOP
    return m;
}
static inline W5A take(W5A x, const uint64_t *at, uint64_t n) {
    W5A y = w5a_new(n, x.w, x.k);
    for (uint64_t k = 0; k < n; k++) memcpy(y.p + k * x.w, x.p + at[k] * x.w, x.w);
    return y;
}
static inline uint64_t gcd64(uint64_t a, uint64_t b) { while (b) { uint64_t t = a % b; a = b; b = t; } return a; }
static inline double scaled1(double v, int k) { return v / pow(10.0, k); }
static inline int feq(double a, double b, int w) {                            /* a == b in the float type of width w */
    if (w == 8) return a == b;
    if (w == 4) return (float)a == (float)b;
    return (_Float16)a == (_Float16)b;
}
static inline uint64_t as_bits(double v, int w) {                            /* a double in the float type of width w */
    if (w == 8) { uint64_t u; memcpy(&u, &v, 8); return u; }
    if (w == 4) { float f = (float)v; uint32_t u; memcpy(&u, &f, 4); return u; }
    _Float16 h = (_Float16)v; uint16_t u; memcpy(&u, &h, 2); return u;
}

/* ================================================================================================ steps */

static inline void sub_add(W5Step *o, W5A a, int full) { o->sub[o->nsub] = a; o->full[o->nsub] = full; o->nsub++; }
void w5_step_free(W5Step *s) {
    for (int k = 0; k < s->nsub; k++) w5a_free(&s->sub[k]);
    for (int k = 0; k < 2; k++) { free(s->own[k]); s->own[k] = NULL; }
    w5a_free(&s->keep);
    s->nsub = 0;
}

static inline int s_planes(W5Env *e, W5A x, int full, W5Step *o) {
    int w = x.w;
    if (w == 1) return 0;
    if (e->deep)
        for (int k = 0; k < w; k++) {
            W5A b = w5a_new(x.n, 1, 'u');
            for (uint64_t i = 0; i < x.n; i++) b.p[i] = x.p[i * w + k];
            sub_add(o, b, k == 0 && full);
        }
    o->ns = W5_NS[V5_PLANES] * (double)w5a_bytes(x);
    return 1;
}

static inline int s_base(W5Env *e, W5A x, int full, W5Step *o) {
    (void)e;
    int w = x.w;
    i128 lo, hi;
    range_of(x, &lo, &hi);
    i128 ahi = hi < 0 ? -hi : hi, alo = lo < 0 ? -lo : lo;
    if (!lo || lo == hi || ((bitlen(hi - lo) + 7) / 8 >= w && bitlen(hi - lo) + 3 > bitlen(ahi > alo ? ahi : alo))) return 0;
    sub_add(o, minus(x, lo), full);
    o->v[0] = (int64_t)plan_mask_of(lo, w);
    o->ns = W5_NS[V5_ADD] * (double)w5a_bytes(x);
    return 1;
}

static inline int s_bits(W5Env *e, W5A x, int full, W5Step *o) {
    (void)full;
    int w = x.w;
    i128 lo, hi;
    range_of(x, &lo, &hi);
    int bits = bitlen(hi - lo);
    double slow = w == 1 ? 3 : w == 2 ? 2.5 : w == 4 ? 1.8 : 1;
    if (lo > 0 && bitlen(hi) == bits) lo = 0;
    if (!bits || bits >= 8 * w || x.n < 9) return 0;
    o->v[0] = (int64_t)plan_mask_of(lo, w); o->v[1] = lo != 0; o->v[2] = bits;
    double nb = (double)w5a_bytes(x);
    o->ns = W5_NS[V5_BITS] * slow * nb + (lo ? W5_NS[V5_ADD] * nb : 0) + e->opt->ns_byte * ((double)((uint64_t)bits * x.n) / 8 + 1);
    o->keep = minus(x, lo);
    return 1;
}

static inline int s_delta(W5Env *e, W5A x, int full, W5Step *o, int zig) {
    (void)full;
    int w = x.w;
    uint64_t n = x.n;
    if (n < 3) return 0;
    if (!zig) {
        if (x.k == 'i' || x.k == 'u') {
#define UP(T) for (uint64_t k = 1; k < n; k++) { T a, b; memcpy(&a, x.p + (k - 1) * sizeof a, sizeof a); memcpy(&b, x.p + k * sizeof b, sizeof b); if (b < a) return 0; }
#define LOOP(T, S) { if (x.k == 'i') { UP(S) } else { UP(T) } }
            W5_BY_WIDTH(w, LOOP)
#undef LOOP
#undef UP
        } else for (uint64_t k = 1; k < n; k++) if (val(x, k) < val(x, k - 1)) return 0;
    }
    W5A d = w5a_new(n - 1, w, 'u');
    uint64_t top = 0;
#define LOOP(T, S) { T most = 0, a, b; memcpy(&a, x.p, sizeof a); \
        for (uint64_t k = 1; k < n; k++) { memcpy(&b, x.p + k * sizeof b, sizeof b); T v = (T)(b - a); a = b; if (zig) v = (T)((T)(v << 1) ^ (T)((S)v >> (8 * sizeof v - 1))); memcpy(d.p + (k - 1) * sizeof v, &v, sizeof v); if (v > most) most = v; } top = most; }
    W5_BY_WIDTH(w, LOOP)
#undef LOOP
    int dw = w5_digits(top, 8);
    if (dw >= w && w > 1) { w5a_free(&d); return 0; }
    sub_add(o, dw == w ? d : narrowed(d, dw), 1);
    if (dw != w) w5a_free(&d);
    o->v[0] = (int64_t)w5a_u(x, 0); o->v[1] = w | dw << 8 | zig << 16;
    o->ns = W5_NS[V5_DELTA] * (double)w5a_bytes(x) + w * e->opt->ns_byte;
    return 1;
}

static inline int s_step(W5Env *e, W5A x, int full, W5Step *o) {
    (void)e; (void)full;
    int w = x.w;
    i128 lo, hi;
    if (w == 1 || x.n < 64) return 0;
    range_of(x, &lo, &hi);
    if (lo == hi) return 0;
    W5A off = minus(x, lo);
    uint64_t g = 0;
    for (uint64_t k = 0; k < 64; k++) g = gcd64(g, w5a_u(off, k));
    if (g == 1) { w5a_free(&off); return 0; }
    g = 0;
    for (uint64_t k = 0; k < off.n; k++) g = gcd64(g, w5a_u(off, k));
    if (g > 65535) { uint64_t d = 65535; while (g % d) d--; g = d; }
    if (g < 2) { w5a_free(&off); return 0; }
    uint64_t top = 0;
    for (uint64_t k = 0; k < off.n; k++) { uint64_t v = w5a_u(off, k) / g; w5a_set(off, k, v); if (v > top) top = v; }
    int dw = w5_digits(2 * top + 1, 8);
    if (dw > w) { w5a_free(&off); return 0; }
    W5A y = dw == w ? off : narrowed(off, dw);
    if (dw != w) w5a_free(&off);
    sub_add(o, y, 1);
    o->v[0] = (int64_t)plan_mask_of(lo, w); o->v[1] = w | dw << 8 | (int64_t)g << 16;
    o->ns = (W5_NS[V5_PATCH] + W5_NS[V5_RUNS]) * (double)w5a_bytes(x);
    return 1;
}

static inline int s_runs(W5Env *e, W5A x, int full, W5Step *o) {
    (void)e; (void)full;
    uint64_t n = x.n, turns = 0;
    for (uint64_t k = 1; k < n; k++) turns += memcmp(x.p + k * x.w, x.p + (k - 1) * x.w, x.w) != 0;
    if (turns >= n / 4 || !turns) return 0;
    uint64_t *at = (uint64_t *)w5_alloc((turns + 1) * 8), m = 0;
    at[m++] = 0;
    for (uint64_t k = 1; k < n; k++) if (memcmp(x.p + k * x.w, x.p + (k - 1) * x.w, x.w)) at[m++] = k;
    uint64_t top = 0;
    for (uint64_t k = 0; k < m; k++) { uint64_t l = (k + 1 < m ? at[k + 1] : n) - at[k]; if (l > top) top = l; }
    int lw = w5_digits(top, 4);
    W5A ln = w5a_new(m, lw, 'u');
    for (uint64_t k = 0; k < m; k++) w5a_set(ln, k, (k + 1 < m ? at[k + 1] : n) - at[k]);
    sub_add(o, take(x, at, m), 1);
    sub_add(o, ln, 1);
    free(at);
    o->v[0] = x.w | lw << 8;
    o->ns = W5_NS[V5_RUNS] * (double)w5a_bytes(x);
    return 1;
}

static inline int s_sparse(W5Env *e, W5A x, int full, W5Step *o) {
    (void)e; (void)full;
    uint64_t n = x.n, m = 0;
    for (uint64_t k = 0; k < n; k++) m += w5a_u(x, k) != 0;
    if (m > n / 4 || !m) return 0;
    uint64_t *at = (uint64_t *)w5_alloc(m * 8), j = 0, top = 0;
    for (uint64_t k = 0; k < n; k++) if (w5a_u(x, k)) at[j++] = k;
    for (uint64_t k = 0; k <= m; k++) { uint64_t g = (k < m ? at[k] : n) - (k ? at[k - 1] + 1 : 0); if (g > top) top = g; }
    int gw = w5_digits(top, 4);
    W5A gaps = w5a_new(m + 1, gw, 'u');
    for (uint64_t k = 0; k <= m; k++) w5a_set(gaps, k, (k < m ? at[k] : n) - (k ? at[k - 1] + 1 : 0));
    sub_add(o, take(x, at, m), 1);
    sub_add(o, gaps, 1);
    free(at);
    o->v[0] = x.w | gw << 8;
    o->ns = W5_NS[V5_SPARSE] * (double)w5a_bytes(x);
    return 1;
}

/* y with the exact values of x at the places `at` */
static inline void patched(W5Step *o, W5A x, W5A y, const uint64_t *at, uint64_t m) {
    sub_add(o, y, 1);
    W5A a = w5a_new(m, 4, 'u');
    for (uint64_t k = 0; k < m; k++) w5a_set(a, k, at[k]);
    sub_add(o, a, 1);
    W5A v = take(as_u(x), at, m);
    v.k = 'u';
    sub_add(o, v, 1);
}

static inline int cmp_i128(const void *a, const void *b) { i128 x = *(const i128 *)a, y = *(const i128 *)b; return x < y ? -1 : x > y; }
static inline int s_outliers(W5Env *e, W5A x, int full, W5Step *o) {
    (void)e; (void)full;
    uint64_t n = x.n;
    if (n < 256 || x.w == 1) return 0;
    uint64_t k = n / 64 > 1 ? n / 64 : 1;
    i128 *s = (i128 *)w5_alloc(n * sizeof *s);
    for (uint64_t i = 0; i < n; i++) s[i] = val(x, i);
    qsort(s, n, sizeof *s, cmp_i128);
    i128 lo = s[k], hi = s[n - 1 - k], a = s[0], b = s[n - 1];
    free(s);
    if ((bitlen(hi - lo) + 7) / 8 >= (bitlen(b - a) + 7) / 8) return 0;
    uint64_t m = 0;
    for (uint64_t i = 0; i < n; i++) { i128 v = val(x, i); m += v < lo || v > hi; }
    uint64_t *at = (uint64_t *)w5_alloc((m + 1) * 8), j = 0;
    W5A y = w5a_copy(x);
    for (uint64_t i = 0; i < n; i++) { i128 v = val(x, i); if (v < lo || v > hi) { at[j++] = i; w5a_set(y, i, (uint64_t)lo); } }
    patched(o, x, y, at, m);
    free(at);
    o->v[0] = 0;                                                   /* no step before PATCHIN */
    o->ns = W5_NS[V5_PATCHIN] * (double)w5a_bytes(x);
    return 1;
}

static inline int s_scale(W5Env *e, W5A x, int full, W5Step *o) {
    (void)e;
    if (x.w < 4) return 0;
    uint64_t n = x.n, step = n / 256 > 1 ? n / 256 : 1, nf = 0;
    double *f = (double *)w5_alloc(((n + step - 1) / step + 1) * sizeof *f);
    for (uint64_t i = 0; i < n; i += step) { double v = w5a_f(x, i); if (isfinite(v)) f[nf++] = v; }
    uint64_t nfew = nf < 12 ? nf : 12;
    int k = 0, found = 0;
    for (k = 0; k < 10; k++) {
        double p = pow(10.0, k);
        if (!nfew) continue;
        uint64_t hit = 0;
        for (uint64_t i = 0; i < nfew; i++) hit += feq(scaled1(rint(f[i] * p), k), f[i], x.w);
        if (!((double)hit / (double)nfew >= .8)) continue;
        hit = 0;
        for (uint64_t i = 0; i < nf; i++) hit += feq(scaled1(rint(f[i] * p), k), f[i], x.w);
        if ((double)hit / (double)nf >= .95) { found = 1; break; }
    }
    free(f);
    if (!found) return 0;
    double p = pow(10.0, k);
    W5A ints = w5a_new(n, 8, 'i');
    for (uint64_t i = 0; i < n; i++) {
        double v = w5a_f(x, i);
        double r = rint((isfinite(v) ? v : 0.0) * p);
        if (fabs(r) >= 9007199254740992.0) r = 0;
        w5a_set(ints, i, (uint64_t)(int64_t)r);
    }
    uint64_t m = 0;
    for (uint64_t i = 0; i < n; i++) m += as_bits(scaled1((double)(int64_t)w5a_u(ints, i), k), x.w) != w5a_u(x, i);
    o->v[0] = k; o->v[1] = x.w;
    if (!m) {
        sub_add(o, ints, full);
        o->v[2] = 0;
        o->ns = W5_NS[V5_SCALE] * (double)w5a_bytes(x);
        return 1;
    }
    if (m > n / 16) { w5a_free(&ints); return 0; }
    uint64_t *at = (uint64_t *)w5_alloc(m * 8), j = 0;
    for (uint64_t i = 0; i < n; i++) if (as_bits(scaled1((double)(int64_t)w5a_u(ints, i), k), x.w) != w5a_u(x, i)) at[j++] = i;
    uint64_t fill = at[0] ? w5a_u(ints, at[0] - 1) : 0;
    for (uint64_t i = 0; i < m; i++) w5a_set(ints, at[i], fill);
    patched(o, x, ints, at, m);
    free(at);
    o->v[2] = 1;
    o->ns = (W5_NS[V5_SCALE] + W5_NS[V5_PATCHIN]) * (double)w5a_bytes(x);
    return 1;
}

/* the four lists of a parse with copies, or 0 */
int w5_lz(const uint8_t *b, uint64_t n, uint32_t least, W5A out[4]) {
    if (n >= 1ull << 32) return 0;
    uint8_t *lit = (uint8_t *)w5_alloc(n + 1);
    uint32_t *seq[3], count[2] = {0, 0};
    for (int k = 0; k < 3; k++) seq[k] = (uint32_t *)w5_alloc(4 * n + 4);
    int bad = least ? v5_long(b, (uint32_t)n, least, lit, seq[0], seq[1], seq[2], count) : v5_lz(b, (uint32_t)n, lit, seq[0], seq[1], seq[2], count);
    if (bad) { free(lit); for (int k = 0; k < 3; k++) free(seq[k]); return 0; }
    out[0] = w5a(lit, count[0], 1, 'u'); out[0].own = lit;
    for (int k = 0; k < 3; k++) { out[k + 1] = w5a(seq[k], count[1], 4, 'u'); out[k + 1].own = (uint8_t *)seq[k]; }
    return 1;
}

static inline int s_copy(W5Env *e, W5A x, int full, W5Step *o) {
    (void)e; (void)full;
    if (x.n * x.w < 64 || w5a_bytes(x) > 1u << 20) return 0;
    W5A q[4];
    if (!w5_lz(x.p, w5a_bytes(x), 0, q)) return 0;
    if (!q[1].n) { for (int k = 0; k < 4; k++) w5a_free(&q[k]); return 0; }
    int w[3];
    sub_add(o, q[0], 1);
    for (int k = 0; k < 3; k++) {
        w[k] = w5_digits(umax(q[k + 1]), 4);
        sub_add(o, narrowed(q[k + 1], w[k]), 1);
        w5a_free(&q[k + 1]);
    }
    o->v[0] = w[0] | w[1] << 8 | w[2] << 16;
    o->ns = W5_NS[V5_COPY] * (double)w5a_bytes(x);
    return 1;
}

static inline W5A unpredict(W5A u, int mode, uint32_t near, uint32_t far) {
    W5A y = w5a_new(u.n, u.w, 'u');
    v5_unpredict(y.p, u.p, u.n, mode, near, far, u.w);
    return y;
}

static inline int s_frames(W5Env *e, W5A x, int full, W5Step *o) {
    (void)full;
    W5Col *c = e->col;
    if (!c || c->dtype != 0xE2 || c->nshape < 3) return 0;
    int64_t f = prod(c->shape, 1, c->nshape);
    if ((int64_t)x.n <= f) return 0;
    int64_t near = c->nshape == 4 ? c->shape[3] : 1, line = near * c->shape[2];
    if (near > 15 || line <= near || f >= 1 << 24) return 0;
    W5A head = w5a(x.p, (uint64_t)f, x.w, 'u');
    sub_add(o, unpredict(head, 3, (uint32_t)near, (uint32_t)line), 1);
    W5A d = w5a_new(x.n - f, x.w, 'u');
    for (uint64_t k = f; k < x.n; k++) {
        uint64_t v = w5a_u(x, k) - w5a_u(x, k - f);
        w5a_set(d, k - f, v);
    }
    sub_add(o, d, 1);
    o->v[0] = near; o->v[1] = line; o->v[2] = f;
    double nb = (double)w5a_bytes(x);
    o->ns = (W5_NS[V5_JOIN] + .5 * W5_NS[V5_PREDICT]) * nb + 3 * W5_NS[V5_PREDICT] * (double)f * x.w;
    return 1;
}

static inline int s_motion(W5Env *e, W5A x, int full, W5Step *o, int block) {
    (void)full;
    W5Col *c = e->col;
    if (!c || c->dtype != 0xE2 || (c->nshape != 3 && c->nshape != 4) || x.w > 2) return 0;
    int64_t f = prod(c->shape, 1, c->nshape);
    if ((int64_t)x.n < 2 * f || x.n % f) return 0;
    int64_t near = c->nshape == 4 ? c->shape[3] : 1, h = c->shape[1], w = c->shape[2];
    if (!(1 <= near && near <= 4) || h > 8191 || w > 8191 || (h < w ? h : w) < 2 * block) return 0;
    uint32_t arg = (uint32_t)(w | h << 13 | (near - 1) << 26 | (int64_t)(x.w - 1) << 28 | (int64_t)(block == 16) << 29);
    uint64_t nv = 2 * (x.n / f - 1) * ((h + block - 1) / block) * ((w + block - 1) / block);
    W5A vec = w5a_new(nv, 1, 'i'), d = w5a_new(x.n, x.w, 'u');
    if (v5_motion(x.p, w5a_bytes(x), arg, vec.p, nv, d.p) <= 0) { w5a_free(&vec); w5a_free(&d); return 0; }
    W5A head = w5a(x.p, (uint64_t)f, x.w, 'u');
    sub_add(o, unpredict(head, 3, (uint32_t)near, (uint32_t)(near * w)), 1);
    W5A rest = w5a_new(x.n - f, x.w, 'u');
    memcpy(rest.p, d.p + f * x.w, (x.n - f) * x.w);
    w5a_free(&d);
    sub_add(o, rest, 1);
    sub_add(o, vec, 1);
    o->v[0] = near; o->v[1] = near * w; o->v[2] = f; o->v[3] = arg;
    double nb = (double)w5a_bytes(x);
    o->ns = (W5_NS[V5_JOIN] + W5_NS[V5_MOTION]) * nb + 3 * W5_NS[V5_PREDICT] * (double)f * x.w;
    return 1;
}

static inline int s_predict(W5Env *e, W5A x, int full, W5Step *o, int mode, int near, int far) {
    (void)e; (void)full;
    if ((int64_t)x.n <= far) return 0;
    double nb = (double)w5a_bytes(x);
    double cost = nb * (mode == 3 && x.w == 1 && (near == 3 || near == 4) ? 1.2 : mode == 3 ? 2.2 : .7);
    sub_add(o, unpredict(as_u(x), mode, near, far), 1);
    o->v[0] = mode | near << 4; o->v[1] = x.w | far << 8;
    memcpy(&o->v[2], &cost, 8);
    o->ns = W5_NS[V5_PREDICT] * cost;
    return 1;
}

static inline int s_filter(W5Env *e, W5A x, int full, W5Step *o, int order) {
    (void)full;
    W5Col *c = e->col;
    uint64_t n = c && c->channels ? c->shape[c->nshape - 1] : 1;
    if (x.w != 2 || x.k != 'i' || n > 15 || x.n % n || x.n < 64 * n) return 0;
    uint32_t arg = (uint32_t)order | (uint32_t)n << 8 | 12u << 16 | 12u << 24;
    uint64_t blocks = (((x.n / n) + 4095) / 4096 * 4096) >> 12;
    W5A d = w5a_new(x.n, 2, 'u'), coefs = w5a_new(n * order * blocks, 2, 'i');
    if (v5_filter(x.p, w5a_bytes(x), arg, coefs.p, d.p)) { w5a_free(&d); w5a_free(&coefs); return 0; }
    sub_add(o, d, 1);
    sub_add(o, coefs, 1);
    o->v[0] = arg;
    o->ns = W5_NS[V5_FILTER] * (double)w5a_bytes(x);
    return 1;
}

static inline int s_green(W5Env *e, W5A x, int full, W5Step *o) {
    W5Col *c = e->col;
    if (!c || !c->channels) return 0;
    uint32_t ch = c->shape[c->nshape - 1];
    if ((ch != 3 && ch != 4) || x.w > 2 || x.n % ch) return 0;
    W5A g = w5a_new(x.n, x.w, 'u');
    if (v5_green(x.p, w5a_bytes(x), x.w | ch << 8, g.p)) { w5a_free(&g); return 0; }
    W5Name in = w5_name(o->name.in, o->name.a[0], o->name.a[1], o->name.a[2]);
    W5Step inner;
    memset(&inner, 0, sizeof inner);
    inner.name = in;
    int ok = w5_step(e, in, g, full, &inner);
    w5a_free(&g);
    if (!ok) return 0;
    for (int k = 0; k < inner.nsub; k++) { o->sub[k] = inner.sub[k]; o->full[k] = inner.full[k]; }
    o->nsub = inner.nsub;
    memcpy(o->v, inner.v, sizeof o->v);
    o->v[5] = x.w | ch << 8;
    o->ns = inner.ns + W5_NS[V5_GREEN] * (double)w5a_bytes(x);
    return 1;
}

static int step1(W5Env *e, W5Name name, W5A x, int full, W5Step *o);
int w5_step(W5Env *e, W5Name name, W5A x, int full, W5Step *o) {
    memset(o, 0, sizeof *o);
    o->name = name;
    e->full = full;
    int ok = step1(e, name, x, full, o);
    o->v[4] = (int64_t)w5a_bytes(x);
    return ok;
}
static inline int step1(W5Env *e, W5Name name, W5A x, int full, W5Step *o) {
    switch (name.id) {
    case P_PLANES: return s_planes(e, x, full, o);
    case P_BASE: return s_base(e, x, full, o);
    case P_BITS: return s_bits(e, x, full, o);
    case P_DELTA: return s_delta(e, x, full, o, 0);
    case P_ZIGZAG: return s_delta(e, x, full, o, 1);
    case P_STEP: return s_step(e, x, full, o);
    case P_RUNS: return s_runs(e, x, full, o);
    case P_SPARSE: return s_sparse(e, x, full, o);
    case P_OUTLIERS: return s_outliers(e, x, full, o);
    case P_SCALE: return s_scale(e, x, full, o);
    case P_COPY: return s_copy(e, x, full, o);
    case P_FRAMES: return s_frames(e, x, full, o);
    case P_MOTION: return s_motion(e, x, full, o, name.a[0]);
    case P_PREDICT: return s_predict(e, x, full, o, name.a[0], name.a[1], name.a[2]);
    case P_GREEN: return s_green(e, x, full, o);
    case P_FILTER: return s_filter(e, x, full, o, name.a[0]);
    }
    return 0;
}

/* the instructions of a step, its arrays in registers r -> the register of x */
static inline uint32_t emit_named(W5Asm *s, const W5Step *t, int id, const uint32_t *r) {
    const int64_t *v = t->v;
    switch (id) {
    case P_BASE: { uint64_t lo = (uint64_t)v[0]; uint32_t b = w5load(s, (const uint8_t *)&lo, t->sub[0].w); return w5op(s, V5_ADD, r[0], b, t->sub[0].w, (double)v[4]); }
    case P_DELTA: case P_ZIGZAG: {
        int w = (int)(v[1] & 255);
        uint64_t first = (uint64_t)v[0];
        uint32_t a = w5load(s, (const uint8_t *)&first, w);
        return w5op(s, V5_DELTA, a, r[0], (uint32_t)v[1], (double)v[4]);
    }
    case P_STEP: {
        int w = (int)(v[1] & 255);
        uint64_t lo = (uint64_t)v[0];
        uint32_t n = (uint32_t)(v[4] / w);
        uint32_t a = w5load(s, (const uint8_t *)&lo, w), b = w5load(s, (const uint8_t *)&n, 4);
        double nb = (double)v[4];
        uint32_t q = w5op(s, V5_RUNS, a, b, w | 4 << 8, nb);
        return w5op(s, V5_PATCH, q, r[0], (uint32_t)v[1], nb);
    }
    case P_RUNS: case P_SPARSE: return w5op(s, id == P_RUNS ? V5_RUNS : V5_SPARSE, r[0], r[1], (uint32_t)v[0], (double)v[4]);
    case P_OUTLIERS: {
        uint32_t b = w5beside(s, r + 1, 2);
        return w5op(s, V5_PATCHIN, r[0], b, t->sub[2].w, (double)v[4]);
    }
    case P_SCALE: {
        int k = (int)v[0], w = (int)v[1];
        double nb = (double)v[4];
        uint32_t a = w5op(s, V5_SCALE, r[0], k, w, nb);
        if (!v[2]) return a;
        uint32_t b = w5beside(s, r + 1, 2);
        return w5op(s, V5_PATCHIN, a, b, w, nb);
    }
    case P_COPY: { uint32_t b = w5beside(s, r, 4); return w5op(s, V5_COPY, b, 0, (uint32_t)v[0], (double)v[4]); }
    case P_FRAMES: {
        int64_t near = v[0], line = v[1], f = v[2];
        int w = t->sub[0].w;
        uint32_t a = w5op(s, V5_PREDICT, r[0], 3 | near << 4, (uint32_t)(w | line << 8), (double)(f * w * 3));
        double nb = (double)v[4];
        uint32_t j = w5op(s, V5_JOIN, a, r[1], 0, nb);
        return w5op(s, V5_PREDICT, j, 2 | 1 << 4, (uint32_t)(w | f << 8), nb * .5);
    }
    case P_MOTION: {
        int64_t near = v[0], line = v[1], f = v[2];
        int w = t->sub[0].w;
        uint32_t a = w5op(s, V5_PREDICT, r[0], 3 | near << 4, (uint32_t)(w | line << 8), (double)(f * w * 3));
        double nb = (double)v[4];
        uint32_t j = w5op(s, V5_JOIN, a, r[1], 0, nb);
        return w5op(s, V5_MOTION, j, r[2], (uint32_t)v[3], nb);
    }
    case P_PREDICT: { double cost; memcpy(&cost, &v[2], 8); return w5op(s, V5_PREDICT, r[0], (uint32_t)v[0], (uint32_t)v[1], cost); }
    case P_FILTER: return w5op(s, V5_FILTER, r[0], r[1], (uint32_t)v[0], (double)v[4]);
    }
    return 0;
}
uint32_t w5_step_emit(W5Asm *s, const W5Step *t, const uint32_t *r) {
    if (t->name.id == P_GREEN) {
        uint32_t a = emit_named(s, t, t->name.in, r);
        return w5op(s, V5_GREEN, a, 0, (uint32_t)t->v[5], (double)t->v[4]);
    }
    if (t->name.id == P_BITS) return 0;                            /* see emit_bits */
    return emit_named(s, t, t->name.id, r);
}
/* bits has no arrays of its own: the packed bits are made when it is written */
static inline uint32_t emit_bits(W5Asm *s, const W5Step *t, W5A x) {
    int w = x.w, bits = (int)t->v[2];
    double slow = w == 1 ? 3 : w == 2 ? 2.5 : w == 4 ? 1.8 : 1;
    W5A off = t->keep;
    uint64_t nbits = (uint64_t)bits * x.n, len = 1 + (nbits + 7) / 8;
    uint8_t *b = (uint8_t *)w5_zalloc(len);
    b[0] = (uint8_t)((8 - nbits % 8) % 8);
    uint64_t have = 0, at = 1, low = bits < 64 ? (1ull << bits) - 1 : UINT64_MAX;
    unsigned __int128 acc = 0;                                       /* the bits not written yet, the first one lowest */
    for (uint64_t k = 0; k < x.n; k++) {
        acc |= (unsigned __int128)(w5a_u(off, k) & low) << have; have += (uint64_t)bits;
        if (have >= 64) { uint64_t u = (uint64_t)acc; memcpy(b + at, &u, 8); at += 8; acc >>= 64; have -= 64; }
    }
    for (; at < len; at++, acc >>= 8) b[at] = (uint8_t)acc;
    uint32_t q = w5op(s, V5_BITS, w5load_own(s, b, len), bits, w, (double)w5a_bytes(x) * slow);
    if (t->v[1]) { uint64_t lo = (uint64_t)t->v[0]; uint32_t c = w5load(s, (const uint8_t *)&lo, w); return w5op(s, V5_ADD, q, c, w, (double)w5a_bytes(x)); }
    return q;
}

/* ================================================================================================ which steps to try */

int w5_choices(W5Env *e, W5A x, int top, W5Name *out) {
    int n = 0;
    W5Col *c = e->col;
    char kind = x.k;
    if (x.w > 1) out[n++] = w5_name(P_PLANES, 0, 0, 0);
    if (top && c && c->nshape) {
        const uint32_t *s = c->shape;
        uint32_t ns = c->nshape;
        int64_t near = c->channels ? s[ns - 1] : 1;
        int64_t line = c->dtype == 0xE1 ? prod(s, 1, ns) : c->dtype == 0xE2 && ns > 2 ? prod(s, 2, ns) : ns > 1 && !c->channels ? s[ns - 1] : prod(s, 0, ns);
        int64_t row = prod(s, 0, ns);
        int64_t m[5][3] = {{1, near, near > 1 ? near : 1}, {2, near, line}, {3, near, line}, {2, near, row}, {2, near, prod(s, 1, ns)}};
        int many = c->dtype == 0xE2 ? 5 : 4;
        for (int k = 0; k < many; k++) {
            int64_t mm = m[k][0], nn = m[k][1], f = m[k][2];
            if (!(0 < nn && nn < 16 && f < 1 << 24 && (mm == 1 || f > nn))) continue;
            W5Name p = w5_name(P_PREDICT, (int)mm, (int)nn, (int)f);
            int seen = 0;
            for (int j = 0; j < n; j++) seen |= same_name(out[j], p);
            if (!seen) out[n++] = p;
        }
        if (near < 16 && near < line && line < 1 << 24 && x.w <= 2) {
            out[n++] = w5_name(P_PREDICT, 4, (int)near, (int)line);
            if (c->channels && (near == 3 || near == 4) && c->dtype != 0xE3) {
                for (int mode = 3; mode <= 4; mode++) { W5Name g = w5_name(P_GREEN, (int)mode, (int)near, (int)line); g.in = P_PREDICT; out[n++] = g; }
            }
        }
        if (c->dtype == 0xE3 && kind == 'i' && x.w == 2) out[n++] = w5_name(P_FILTER, 16, 0, 0);
        if (c->dtype == 0xE2) {
            out[n++] = w5_name(P_FRAMES, 0, 0, 0);
            out[n++] = w5_name(P_MOTION, 16, 0, 0);
            if (e->deep) out[n++] = w5_name(P_MOTION, 8, 0, 0);
        }
    } else if (top && c && c->dtype == 0xE3) {
        out[n++] = w5_name(P_PREDICT, 1, 1, 1);
        if (kind == 'i' && x.w == 2) out[n++] = w5_name(P_FILTER, 16, 0, 0);
    }
    int copy = e->deep && (top || x.w == 1);
    if (e->opt->level <= 1 && !e->opt->optimize) {
        if (kind == 'f') { out[n++] = w5_name(P_RUNS, 0, 0, 0); }
        else { out[n++] = w5_name(P_DELTA, 0, 0, 0); out[n++] = w5_name(P_RUNS, 0, 0, 0); out[n++] = w5_name(P_BITS, 0, 0, 0); }
        return n;
    }
    if (kind == 'f') {
        out[n++] = w5_name(P_SCALE, 0, 0, 0); out[n++] = w5_name(P_RUNS, 0, 0, 0); out[n++] = w5_name(P_SPARSE, 0, 0, 0);
    } else {
        static const int ids[] = {P_BASE, P_STEP, P_DELTA, P_ZIGZAG, P_RUNS, P_SPARSE, P_OUTLIERS, P_BITS};
        for (int k = 0; k < 8; k++) out[n++] = w5_name(ids[k], 0, 0, 0);
    }
    if (copy) out[n++] = w5_name(P_COPY, 0, 0, 0);
    return n;
}

/* ================================================================================================ building a plan */

static int64_t build_coder(W5Asm *s, const W5Plan *plan, W5A x, W5Env *e, int full);

int64_t w5_build(W5Asm *s, const W5Plan *plan, W5A x, W5Env *e, int full) {
    int id = plan->name.id;
    if (id == P_LEAF || id == P_PACK) return w5leaf(s, x, full, 1, 0);
    if (id == P_RAW) return w5load(s, x.p, w5a_bytes(x));
    if (id == P_MODEL || id == P_RANGE || id == P_TOKENS || id == P_LONG) return build_coder(s, plan, x, e, full);
    if (id == P_PLANES && plan->nsub == 0) {
        int w = x.w;
        if (w == 1) return w5leaf(s, x, full, 1, 0);
        uint32_t r[8];
        for (int k = 0; k < w; k++) r[k] = w5leaf(s, x, full && !k, w, k);
        return w5op(s, V5_PLANES, w5beside(s, r, w), w, 0, (double)w5a_bytes(x));
    }
    if (x.n < 2) return -1;
    int deep = e->deep;
    e->deep = id == P_PLANES;
    W5Step t;
    int ok = w5_step(e, plan->name, x, full, &t);
    e->deep = deep;
    if (!ok) { w5_step_free(&t); return -1; }
    if (id == P_BITS) {
        if (plan->nsub != 0) { w5_step_free(&t); return -1; }
        uint32_t r = emit_bits(s, &t, x);
        w5_step_free(&t);
        return r;
    }
    uint32_t regs[8];
    uint32_t n = plan->nsub < (uint32_t)t.nsub ? plan->nsub : (uint32_t)t.nsub;
    for (uint32_t k = 0; k < n; k++) {
        int64_t r = w5_build(s, plan->sub[k], t.sub[k], e, t.full[k]);
        if (r < 0) { w5_step_free(&t); return -1; }
        regs[k] = (uint32_t)r;
    }
    if (n != (uint32_t)t.nsub) { w5_step_free(&t); return -1; }
    uint32_t out;
    if (id == P_PLANES) out = w5op(s, V5_PLANES, w5beside(s, regs, n), x.w, 0, (double)w5a_bytes(x));
    else out = w5_step_emit(s, &t, regs);
    w5_step_free(&t);
    return out;
}

static inline void *words_of(W5Model *m) {
    VCOL_LOCK(&m->lock, "model");
    if (!m->words) m->words = v5_words_open(m->raw, m->len);
    VCOL_UNLOCK(&m->lock);
    return m->words;
}

static inline int64_t build_coder(W5Asm *s, const W5Plan *plan, W5A x, W5Env *e, int full) {
    const W5Opt *o = e->opt;
    uint64_t nb = w5a_bytes(x);
    int id = plan->name.id;
    (void)full;
    if (!nb) return -1;
    if (id == P_RANGE) {
        uint64_t cap = nb * 2 + 2048;
        uint8_t *z = (uint8_t *)w5_alloc(cap);
        int64_t k = v5_range(z, cap, x.p, nb, (unsigned)plan->name.a[0]);
        if (k <= 0) { free(z); return -1; }
        return w5op(s, V5_RANGE, w5load_own(s, (uint8_t *)w5_realloc(z, (size_t)k), (uint64_t)k), 0, (uint32_t)plan->name.a[0], (double)nb);
    }
    W5Model *m = e->col ? e->col->model : NULL;
    if (!m) return -1;
    if (m->kind == W5M_SIZES) {
        if (id != P_MODEL || x.w != m->raw[1]) return -1;
        uint64_t cap = nb * 2 + 2048;
        uint8_t *z = (uint8_t *)w5_alloc(cap);
        int64_t k = v5_sizes(z, cap, x.p, x.n, m->raw, m->len);
        if (k <= 0) { free(z); return -1; }
        return w5op(s, V5_SIZES, w5load_own(s, (uint8_t *)w5_realloc(z, (size_t)k), (uint64_t)k), 0, (uint32_t)m->no, (double)nb);
    }
    if (id == P_LONG) {
        W5A q[4];
        if (m->kind != W5M_WORDS || !w5_lz(x.p, nb, 28, q)) return -1;
        if (!q[1].n || !q[0].n) { for (int k = 0; k < 4; k++) w5a_free(&q[k]); return -1; }
        int w[3];
        uint32_t regs[8];
        int64_t r0 = build_coder(s, w5_plan0(e->plans, P_MODEL), q[0], e, 1);
        if (r0 < 0) { for (int k = 0; k < 4; k++) w5a_free(&q[k]); return -1; }
        regs[0] = (uint32_t)r0;
        for (int k = 0; k < 3; k++) {
            w[k] = w5_digits(umax(q[k + 1]), 4);
            W5A v = narrowed(q[k + 1], w[k]);
            regs[k + 1] = w5leaf(s, v, 1, 1, 0);
            w5a_free(&v);
        }
        for (int k = 0; k < 4; k++) w5a_free(&q[k]);
        return w5op(s, V5_COPY, w5beside(s, regs, 4), 0, w[0] | w[1] << 8 | w[2] << 16, (double)nb);
    }
    if (m->kind == W5M_WORDS) {
        void *sp = words_of(m);
        if (!sp) return -1;
        uint16_t *ids = (uint16_t *)w5_alloc(2 * nb + 2);
        int64_t n = v5_words_split((V5Splitter *)sp, x.p, nb, ids);
        if (n < 0) { free(ids); return -1; }
        int64_t r;
        if (id == P_MODEL) {
            uint64_t cap = 36 + 4 * (uint64_t)n;
            uint8_t *z = (uint8_t *)w5_alloc(cap);
            int64_t k = v5_words_code((V5Splitter *)sp, ids, (uint64_t)n, z, cap);
            r = w5op(s, V5_SYMBOLS, w5load_own(s, (uint8_t *)w5_realloc(z, (size_t)k), (uint64_t)k), 0, (uint32_t)m->no, (double)(2 * n));
        } else
            r = w5_build(s, plan->sub[0], w5a(ids, (uint64_t)n, 2, 'u'), e, 1);
        free(ids);
        if (r < 0) return -1;
        return w5op(s, V5_TOKENS, (uint32_t)r, 2, (uint32_t)m->no, (double)nb);
    }
    if (id != P_MODEL) return -1;
    uint64_t cap = nb + nb / 128 + 1024;
    if (m->kind != W5M_ZDICT) cap = nb * 2 + 2048;
    uint8_t *z = (uint8_t *)w5_alloc(cap);
    int64_t k = m->kind == W5M_ZDICT ? v5_zstd(z, cap, x.p, nb, o->level, m->raw, m->len) : v5_markov(z, cap, x.p, nb, m->raw);
    if (m->kind == W5M_ZDICT && k < 0) { free(z); return -1; }
    if (m->kind != W5M_ZDICT && k <= 0) { free(z); return -1; }
    uint32_t r = w5load_own(s, (uint8_t *)w5_realloc(z, (size_t)k), (uint64_t)k);
    return m->kind == W5M_ZDICT ? w5op(s, V5_ZSTD, r, 0, (uint32_t)m->no + 1, (double)nb) : w5op(s, V5_MARKOV, r, 0, (uint32_t)m->no, (double)nb);
}

/* ================================================================================================ the search */

typedef struct { uint64_t h[2], n; uint8_t w, depth, full; char k; W5Way way; } Memo;
struct W5Search {
    W5PlanTab *plans; W5Opt opt; W5Env e; double share; int exact;
    Memo *memo; uint64_t nmemo, cap;
};

W5Search *w5_search(W5PlanTab *plans, const W5Opt *o, W5Col *col, double share, int exact) {
    W5Search *s = (W5Search *)w5_zalloc(sizeof *s);
    s->plans = plans;
    s->opt = *o;
    if (!exact && s->opt.level > 6) s->opt.level = 6;              /* sizes are compared at a faster level; the chunks are written at the real one */
    s->e.opt = &s->opt;
    s->e.plans = plans;
    s->e.col = col;
    s->e.deep = exact ? 1 : o->optimize;
    s->share = share;
    s->exact = exact;
    s->cap = 64;
    s->memo = (Memo *)w5_zalloc(s->cap * sizeof *s->memo);
    return s;
}
void w5_search_free(W5Search *s) { if (s) { free(s->memo); free(s); } }

static inline void sort_ways(W5Way *w, int n) {                            /* stable, cheapest first */
    for (int i = 1; i < n; i++) {
        W5Way t = w[i];
        int j = i - 1;
        while (j >= 0 && w[j].cost > t.cost) { w[j + 1] = w[j]; j--; }
        w[j + 1] = t;
    }
}

static W5Way best_of(W5Search *s, W5A x, int depth, int full);

static inline W5Way leaf_way(W5Search *s, W5A x, int full) {
    W5Asm *a = w5asm_new(&s->opt, s->share);
    w5leaf(a, x, full, 1, 0);
    W5Way best = {w5cost(a), w5_plan0(s->plans, x.w == 1 ? P_LEAF : P_PACK)};
    w5asm_free(a);
    W5Col *c = s->e.col;
    if (s->e.deep && x.w == 1 && x.n >= 64 && s->opt.level >= 0 && !w5_late(&s->opt)) {
        int backs[3] = {0, 1, 0}, nb = 2;
        if (c && c->channels && 1 < c->shape[c->nshape - 1] && c->shape[c->nshape - 1] < 256) backs[nb++] = (int)c->shape[c->nshape - 1];
        for (int k = 0; k < nb; k++) {
            a = w5asm_new(&s->opt, s->share);
            const W5Plan *p = w5_plan(s->plans, w5_name(P_RANGE, backs[k], 0, 0), 0, NULL);
            if (w5_build(a, p, x, &s->e, 0) >= 0) {
                double cost = w5cost(a);
                if (cost < best.cost) { best.cost = cost; best.plan = p; }
            }
            w5asm_free(a);
        }
    }
    return best;
}

static inline double planes_cost(W5Search *s, W5A x, int full) {
    W5Asm *a = w5asm_new(&s->opt, s->share);
    w5_build(a, w5_plan0(s->plans, P_PLANES), x, &s->e, full);
    double c = w5cost(a);
    w5asm_free(a);
    return c;
}

static inline int all_search(W5Search *s, W5A x, int depth, int full, int top, W5Way *out) {
    int n = 0;
    out[n++] = leaf_way(s, x, full);
    if (w5_late(&s->opt)) return n;                                    /* out of time: the leaf coders only */
    double least = out[0].cost;
    const W5Plan *planes = w5_plan0(s->plans, P_PLANES);
    if (s->opt.level < 0) {
        out[n].cost = planes_cost(s, x, full); out[n].plan = planes; n++;
        sort_ways(out, n);
        return n;
    }
    W5Name names[32];
    int nn = x.n > 2 ? w5_choices(&s->e, x, top, names) : 0;
    for (int i = 0; i < nn; i++) {
        int deep = s->e.deep;
        if (names[i].id == P_PLANES && (!deep || depth < 1)) {
            out[n].cost = planes_cost(s, x, full); out[n].plan = planes;
            if (out[n].cost < least) least = out[n].cost;
            n++;
            continue;
        }
        if (depth < 1) continue;
        W5Step t;
        if (!w5_step(&s->e, names[i], x, full, &t)) { w5_step_free(&t); continue; }
        double cost = t.ns + (s->opt.lw + 16 * s->share) * s->opt.ns_byte;
        const W5Plan *sub[8];
        int done = 1, ns = t.nsub;
        for (int k = 0; k < ns; k++) {
            if (cost >= least * 1.3) { done = 0; break; }
            W5Way w = best_of(s, t.sub[k], depth - 1, t.full[k]);
            cost += w.cost;
            sub[k] = w.plan;
        }
        if (done) {
            out[n].cost = cost; out[n].plan = w5_plan(s->plans, names[i], ns, sub);
            if (cost < least) least = cost;
            n++;
        }
        w5_step_free(&t);
    }
    sort_ways(out, n);
    return n;
}

static inline int all_exact(W5Search *s, W5A x, int depth, int full, int top, W5Way *out) {
    int n = 0;
    out[n++] = leaf_way(s, x, full);
    const W5Plan *planes = w5_plan0(s->plans, P_PLANES);
    W5Name names[32];
    int nn = x.n > 2 && s->opt.level >= 0 ? w5_choices(&s->e, x, top, names) : 0;
    for (int i = 0; i < nn; i++) {
        if (names[i].id == P_PLANES) { out[n].cost = planes_cost(s, x, full); out[n].plan = planes; n++; }
        W5Step t;
        if (depth <= 0) continue;
        if (!w5_step(&s->e, names[i], x, full, &t)) { w5_step_free(&t); continue; }
        double least = out[0].cost;
        for (int k = 1; k < n; k++) if (out[k].cost < least) least = out[k].cost;
        W5Asm *a = w5asm_new(&s->opt, s->share);                     /* the step alone: its instructions, its own small streams, its time */
        int ns = t.nsub;
        a->regs = (uint32_t)ns;
        if (names[i].id == P_PLANES) w5op(a, V5_PLANES, 0, x.w, x.w, (double)w5a_bytes(x));
        else if (names[i].id == P_BITS) emit_bits(a, &t, x);
        else { uint32_t r[8] = {0, 1, 2, 3, 4, 5, 6, 7}; w5_step_emit(a, &t, r); }
        double cost = w5cost(a);
        w5asm_free(a);
        const W5Plan *sub[8];
        int done = 1;
        for (int k = 0; k < ns; k++) {
            if (cost >= least) { done = 0; break; }
            W5Way w = best_of(s, t.sub[k], depth - 1, t.full[k]);
            cost += w.cost;
            sub[k] = w.plan;
        }
        if (done) { out[n].cost = cost; out[n].plan = w5_plan(s->plans, names[i], ns, sub); n++; }
        w5_step_free(&t);
    }
    sort_ways(out, n);
    return n;
}

int w5_all(W5Search *s, W5A x, int depth, int full, int top, W5Way *out, int cap) {
    W5Way tmp[40];
    int n = s->exact ? all_exact(s, x, depth, full, top, tmp) : all_search(s, x, depth, full, top, tmp);
    if (n > cap) n = cap;
    memcpy(out, tmp, n * sizeof *out);
    return n;
}

static inline W5Way best_of(W5Search *s, W5A x, int depth, int full) {
    if (!x.n && !s->exact) { W5Way w = {s->opt.lw * s->opt.ns_byte, w5_plan0(s->plans, P_LEAF)}; return w; }
    if (!s->exact && w5a_bytes(x) > 2 * s->opt.sample) {           /* long: pieces from four places stand for the whole */
        uint64_t n = s->opt.sample / x.w / 4;
        W5A part = w5a_new(4 * n, x.w, x.k);
        for (int k = 0; k < 4; k++) memcpy(part.p + k * n * x.w, x.p + (k * (x.n - n) / 3) * x.w, n * x.w);
        W5Way w = best_of(s, part, depth, full);
        w.cost = w.cost * (double)x.n / (double)part.n;
        w5a_free(&part);
        return w;
    }
    uint64_t h[2];
    w5_hash128(x.p, w5a_bytes(x), h);
    for (uint64_t i = 0; i < s->nmemo; i++) {
        Memo *m = &s->memo[i];
        if (m->h[0] == h[0] && m->h[1] == h[1] && m->n == x.n && m->w == x.w && m->k == x.k && m->depth == depth && m->full == full) return m->way;
    }
    W5Way out[40];
    int n = s->exact ? all_exact(s, x, depth, full, 0, out) : all_search(s, x, depth, full, 0, out);
    (void)n;
    if (s->nmemo == s->cap) { s->cap *= 2; s->memo = (Memo *)w5_realloc(s->memo, s->cap * sizeof *s->memo); }
    Memo m = {{h[0], h[1]}, x.n, x.w, (uint8_t)depth, (uint8_t)full, x.k, out[0]};
    s->memo[s->nmemo++] = m;
    return out[0];
}
