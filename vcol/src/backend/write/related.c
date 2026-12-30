/* write/related.c: related columns: which are stored together, and how one follows from another. Part of vcol.c, which includes it. */

/* Which columns of a version 5 file are stored together (SPEC.md 19.8, *Related columns*). A reader needs none of it.
 * Every column stands alone: its unique values and a number per row, or the values as they are. No column is ever looked up through the numbers of another one.
 * Beside that, where it costs less:
 *   joint    few combinations of some columns occur: one number per combination, in the order in which they first appear in the table. Every column of it has a list of its own
 *   formula  a number is the sum of other columns, or the product of two: nothing is stored for it, or the difference as an array of its own
 * Both start from the values of the rows, before anything is compressed.
 * Cost = what a full read takes + what reading one column takes, every column as likely as any other; optimize counts only the bytes. */

#define MOST_IDS (1u << 20)
#define JOINT 65536                                                /* different values of a column, and combinations */
#define LEAVES 10
typedef __int128 i128;

static inline int32_t uf_find(int32_t *home, int32_t v) { while (home[v] != v) v = home[v] = home[home[v]]; return v; }      /* each one on the way then stands closer to the end */

/* a sum that keeps what each addition rounds away (Neumaier 1974) */
double w5_sum_of(const double *a, uint64_t n) {
    double sum = 0, lost = 0;
    for (uint64_t k = 0; k < n; k++) {
        const double t = sum + a[k];
        lost += fabs(sum) >= fabs(a[k]) ? (sum - t) + a[k] : (a[k] - t) + sum;
        sum = t;
    }
    return isfinite(sum) ? sum + lost : sum;
}

typedef struct { uint64_t *u; uint64_t nu; uint32_t *inv; uint64_t n; } Distinct;      /* sorted distinct values, the number of each row */
static inline void distinct_free(Distinct *d) { free(d->u); free(d->inv); d->u = NULL; d->inv = NULL; }
static inline int rel_cmp_u64(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }
static inline Distinct distinct(const uint64_t *x, uint64_t n) {
    Distinct d = {NULL, 0, (uint32_t *)w5_alloc(n * 4 + 4), n};
    uint64_t top = 0;
    for (uint64_t k = 0; k < n; k++) if (x[k] > top) top = x[k];
    if (top < (1u << 16 > 2 * n ? 1u << 16 : 2 * n) && top < 1ull << 32) {
        uint32_t *num = (uint32_t *)w5_alloc((top + 1) * 4);
        uint8_t *seen = (uint8_t *)w5_zalloc(top + 1);
        for (uint64_t k = 0; k < n; k++) seen[x[k]] = 1;
        uint64_t m = 0;
        for (uint64_t v = 0; v <= top; v++) if (seen[v]) m++;
        d.u = (uint64_t *)w5_alloc((m + 1) * 8);
        for (uint64_t v = 0; v <= top; v++) if (seen[v]) { num[v] = (uint32_t)d.nu; d.u[d.nu++] = v; }
        for (uint64_t k = 0; k < n; k++) d.inv[k] = num[x[k]];
        free(num); free(seen);
        return d;
    }
    if (n >= 4096 && n < UINT32_MAX) {                               /* sorted by 11 bits at a time, row numbers along: no comparisons */
        typedef struct { uint64_t v; uint32_t row; } Item;
        uint64_t any = 0;
        for (uint64_t k = 1; k < n; k++) any |= x[k] ^ x[0];
        Item *a = (Item *)w5_alloc(n * sizeof *a), *b = (Item *)w5_alloc(n * sizeof *b);
        for (uint64_t k = 0; k < n; k++) { a[k].v = x[k]; a[k].row = (uint32_t)k; }
        for (int sh = 0; sh < 64; sh += 11) {
            if (!(any >> sh & 2047)) continue;                       /* these bits are the same in all rows */
            uint32_t at[2048] = {0}, sum = 0;
            for (uint64_t k = 0; k < n; k++) at[a[k].v >> sh & 2047]++;
            for (int q = 0; q < 2048; q++) { uint32_t c = at[q]; at[q] = sum; sum += c; }
            for (uint64_t k = 0; k < n; k++) b[at[a[k].v >> sh & 2047]++] = a[k];
            Item *t = a; a = b; b = t;
        }
        free(b);
        uint64_t nu = 0;
        for (uint64_t k = 0; k < n; k++) nu += !k || a[k].v != a[k - 1].v;
        d.u = (uint64_t *)w5_alloc(nu * 8 + 8);
        for (uint64_t k = 0; k < n; k++) { if (!k || a[k].v != a[k - 1].v) d.u[d.nu++] = a[k].v; d.inv[a[k].row] = (uint32_t)(d.nu - 1); }
        free(a);
        return d;
    }
    uint64_t *s = (uint64_t *)w5_alloc(n * 8 + 8);
    memcpy(s, x, n * 8);
    qsort(s, n, 8, rel_cmp_u64);
    uint64_t m = 0;
    for (uint64_t k = 0; k < n; k++) if (!k || s[k] != s[k - 1]) s[m++] = s[k];
    d.u = s; d.nu = m;
    for (uint64_t k = 0; k < n; k++) {
        uint64_t lo = 0, hi = m;
        while (lo < hi) { uint64_t mid = (lo + hi) / 2; if (s[mid] < x[k]) lo = mid + 1; else hi = mid; }
        d.inv[k] = (uint32_t)lo;
    }
    return d;
}
/* the bits of a column's rows as unsigned numbers */
static inline uint64_t *rel_bits_of(W5A x) { uint64_t *o = (uint64_t *)w5_alloc(x.n * 8 + 8); vk()->resize((uint8_t *)o, 8, x.p, x.n, (unsigned)x.w); return o; }

/* row numbers from a few places, whole stretches; NULL: all rows */
static inline uint64_t *blocks(uint64_t rows, uint64_t most, uint64_t *n) {
    if (rows <= most) { *n = rows; return NULL; }
    uint64_t m = most / 4;
    uint64_t *o = (uint64_t *)w5_alloc(4 * m * 8);
    for (int k = 0; k < 4; k++) { uint64_t a = (uint64_t)k * (rows - m) / 3; for (uint64_t j = 0; j < m; j++) o[k * m + j] = a + j; }
    *n = 4 * m;
    return o;
}

/* signed numbers in the smallest width (not wider than they are) */
static inline W5A narrow(const int64_t *r, uint64_t n, int width) {
    int64_t lo = 0, hi = 0;
    for (uint64_t k = 0; k < n; k++) { if (!k || r[k] < lo) lo = r[k]; if (!k || r[k] > hi) hi = r[k]; }
    int w = 8;
    for (int t = 1; t <= 8; t *= 2) if (-((i128)1 << (8 * t - 1)) <= lo && (i128)hi < (i128)1 << (8 * t - 1)) { w = t; break; }
    if (w > width) w = width;
    W5A o = w5a_new(n, w, 'i');
    for (uint64_t k = 0; k < n; k++) w5a_set(o, k, (uint64_t)r[k]);
    return o;
}

/* (k, numbers) with x = numbers / 10^k exactly */
typedef struct { int ok, k; W5A v; } Whole;
static inline Whole whole(W5A x) {
    Whole o = {0, 0, {0}};
    if (x.k != 'f') {
        if (x.w != 4 && x.w != 8) return o;
        o.ok = 1; o.v = w5a(x.p, x.n, x.w, 'i');
        return o;
    }
    if (x.w < 4) return o;
    uint64_t step = x.n / 512 > 1 ? x.n / 512 : 1;
    int64_t *y = (int64_t *)w5_alloc(x.n * 8 + 8);
    for (int k = 0; k < 7; k++) {
        double p = pow(10.0, k);
        int good = 1;
        if (x.n >= 512) {                                            /* a few first, then all: no number may be 2^50 or more */
            for (uint64_t i = 0; i < x.n && good; i += step) { int64_t v; good = !vk()->unscale((uint8_t *)&v, x.p + i * x.w, 1, p, (unsigned)x.w); }
            uint64_t lo, hi;
            if (good && !vk()->unscale((uint8_t *)y, x.p, x.n, p, (unsigned)x.w)) {
                vk()->minmax((const uint8_t *)y, x.n, 8, 1, &lo, &hi);
                if ((int64_t)lo > -(1ll << 50) && (int64_t)hi < 1ll << 50) { o.ok = 1; o.k = k; o.v = w5a_new(x.n, 8, 'i'); memcpy(o.v.p, y, x.n * 8); free(y); return o; }
            }
            good = 1;                                                /* the loop says why: the next k, or none */
        }
        for (int part = 0; part < 2 && good; part++) {
            uint64_t st = part ? 1 : step, m = 0;
            for (uint64_t i = 0; i < x.n; i += st, m++) {
                double v = rint(w5a_f(x, i) * p);
                if (!(fabs(v) < 1125899906842624.0)) { free(y); return o; }      /* NaN too */
                int64_t iv = (int64_t)v;
                double back = (double)iv / p;
                uint64_t a = x.w == 8 ? 0 : 0;
                (void)a;
                int same;
                if (x.w == 8) { uint64_t b1, b2; double xv = w5a_f(x, i); memcpy(&b1, &back, 8); memcpy(&b2, &xv, 8); same = b1 == b2; }
                else { float bf = (float)back; uint32_t b1, b2; memcpy(&b1, &bf, 4); b2 = (uint32_t)w5a_u(x, i); same = b1 == b2; }
                if (!same) { good = 0; break; }
                if (part) y[m] = iv;
            }
        }
        if (good) { o.ok = 1; o.k = k; o.v = w5a_new(x.n, 8, 'i'); memcpy(o.v.p, y, x.n * 8); free(y); return o; }
    }
    free(y);
    return o;
}
static inline int whole_any(W5A v) { for (uint64_t k = 0; k < v.n; k++) if (w5a_u(v, k)) return 1; return 0; }

/* ================================================================================================ a family: one program, several columns */

static inline uint32_t fam_leaf(W5Fam *f, W5A x) {                         /* takes x */
    f->leaves = (W5A *)w5_realloc(f->leaves, (f->nleaves + 1) * sizeof *f->leaves);
    if (!x.own) x = w5a_copy(x);
    f->leaves[f->nleaves] = x;
    return f->nleaves++;
}
static inline int32_t fam_op(W5Fam *f, int code, int32_t a, int32_t b, uint32_t arg, W5Model *m, double size) {
    f->ops = (W5FamOp *)w5_realloc(f->ops, (f->nops + 1) * sizeof *f->ops);
    W5FamOp o = {(uint8_t)code, a, b, arg, m, size};
    f->ops[f->nops] = o;
    return (int32_t)(W5_OP | f->nops++);
}
static inline void fam_give(W5Fam *f, int32_t reg, uint32_t col) {
    f->gives = w5_realloc(f->gives, (f->ngives + 1) * sizeof *f->gives);
    f->gives[f->ngives].reg = reg; f->gives[f->ngives].col = col;
    f->ngives++;
}
void w5_fam_free(W5Fam *f) {
    for (uint32_t k = 0; k < f->nleaves; k++) w5a_free(&f->leaves[k]);
    free(f->leaves); free(f->ops); free(f->gives);
}
static inline int rel_is_two(int c) {
    return c == V5_ADD || c == V5_DELTA || c == V5_RUNS || c == V5_SPARSE || c == V5_ATOMS || c == V5_PATCH || c == V5_PATCHIN || c == V5_JOIN || c == V5_MOTION ||
           c == V5_FILTER || c == V5_TIMES || c == V5_FIRST;
}
static inline uint32_t ref(const uint32_t *regs, uint32_t nparts, int32_t r) { return r & W5_OP ? regs[nparts + (r & ~W5_OP)] : regs[r]; }

W5Asm *w5_fam_program(const W5Fam *f, W5Asm **parts, uint32_t np, const W5Opt *o, double share, uint64_t rows) {
    W5Asm *s = w5asm_new(o, share);
    uint32_t *regs = (uint32_t *)w5_alloc((np + f->nops + 1) * 4), nr = 0;
    s->has_groups = 1;
    s->groups = (uint32_t *)w5_alloc((np + 1) * 4);
    for (uint32_t k = 0; k < np; k++) {
        W5Asm *p = parts[k];
        uint32_t at = s->regs;
        if (p->nst) s->groups[s->ngroups++] = s->nst;
        for (uint32_t i = 0; i < p->nins; i++) {
            W5Ins q = p->ins[i];
            q.o += at;
            if (q.c != V5_LOAD && q.c != V5_CONST) q.a += at;
            if (rel_is_two(q.c)) q.b += at;
            if (s->nins == s->capins) { s->capins = s->capins * 2 + 16; s->ins = (W5Ins *)w5_realloc(s->ins, s->capins * sizeof *s->ins); }
            s->ins[s->nins++] = q;
        }
        for (uint32_t t = 0; t < p->nst; t++) {                     /* the streams only: their LOADs came with the instructions */
            if (s->nst == s->capst) { s->capst = s->capst * 2 + 8; s->st = (W5Stream *)w5_realloc(s->st, s->capst * sizeof *s->st); }
            W5Stream q = {(uint8_t *)w5_alloc(p->st[t].n + 1), p->st[t].n, 1};
            if (q.n) memcpy(q.p, p->st[t].p, q.n);
            s->st[s->nst++] = q;
        }
        s->regs += p->regs;
        s->ns += p->ns;
        s->stages |= p->stages;
        regs[nr++] = p->out + at;
    }
    for (uint32_t k = 0; k < f->nops; k++) {
        const W5FamOp *q = &f->ops[k];
        uint32_t a = ref(regs, np, q->a), b = rel_is_two(q->code) ? ref(regs, np, q->b) : (uint32_t)q->b;
        regs[nr++] = w5op(s, q->code, a, b, q->m ? (uint32_t)q->m->no : q->arg, q->size * (double)rows);
    }
    for (uint32_t k = 0; k < f->ngives; k++) w5emit(s, ref(regs, np, f->gives[k].reg), f->gives[k].col);
    free(regs);
    return s;
}
W5Asm *w5_fam_plain(const W5Fam *f, uint64_t a, uint64_t b, const W5Opt *o, double share) {
    W5Asm **parts = (W5Asm **)w5_alloc((f->nleaves + 1) * sizeof *parts);
    for (uint32_t k = 0; k < f->nleaves; k++) {
        parts[k] = w5asm_new(o, share);
        W5A x = f->leaves[k];
        parts[k]->out = w5load(parts[k], x.p + a * x.w, (b - a) * x.w);
    }
    W5Asm *s = w5_fam_program(f, parts, f->nleaves, o, share, b - a);
    for (uint32_t k = 0; k < f->nleaves; k++) w5asm_free(parts[k]);
    free(parts);
    return s;
}

/* whether the program gives back every column, bit for bit: a mistake here may cost space, never a value */
static inline int holds(const W5Fam *f, W5Col *cols, const int32_t *ids, uint32_t nids) {
    uint32_t n = f->nleaves + f->nops;
    W5A *regs = (W5A *)w5_zalloc((n + 1) * sizeof *regs);
    for (uint32_t k = 0; k < f->nleaves; k++) regs[k] = w5a(f->leaves[k].p, f->leaves[k].n, f->leaves[k].w, f->leaves[k].k);
#define REG(r) ((r) & W5_OP ? regs[f->nleaves + ((r) & ~W5_OP)] : regs[(r)])
    for (uint32_t k = 0; k < f->nops; k++) {
        const W5FamOp *q = &f->ops[k];
        W5A x = REG(q->a), y;
        if (q->code == V5_DICT) {
            uint32_t w, m;
            memcpy(&w, q->m->raw, 4); memcpy(&m, q->m->raw + 4, 4);
            y = w5a_new(x.n, (int)w, 'u');
            uint32_t at[1024];
            for (uint64_t i = 0; i < x.n; i += 1024) {              /* the numbers by the thousand in one width, then a loop for each width of the values */
                const uint64_t k = x.n - i < 1024 ? x.n - i : 1024;
                vk()->resize((uint8_t *)at, 4, x.p + i * x.w, k, (unsigned)x.w);
                for (uint64_t t = 0; t < k; t++) if (at[t] >= m) at[t] = 0;
#define EACH(W) for (uint64_t t = 0; t < k; t++) memcpy(y.p + (i + t) * W, q->m->raw + 8 + (uint64_t)at[t] * W, W);
                switch (w) { case 1: EACH(1) break; case 2: EACH(2) break; case 4: EACH(4) break; case 8: EACH(8) break; default: EACH(w) }
#undef EACH
            }
        } else if (q->code == V5_PLANES) {
            const W5A hi = REG(q->a + 1);
            y = w5a_new(x.n, 2, 'u');
            for (uint64_t i = 0; i < x.n; i++) { y.p[2 * i] = x.p[i]; y.p[2 * i + 1] = hi.p[i]; }
        } else if (q->code == V5_SCALE) {
            int fw = (int)q->arg, kk = q->b;
            y = w5a_new(x.n, fw, 'f');
            double p = pow(10.0, kk);
            for (uint64_t i = 0; i < x.n; i++) {
                int64_t v; memcpy(&v, x.p + 8 * i, 8);
                double d = (double)v / p;
                if (fw == 8) memcpy(y.p + 8 * i, &d, 8); else { float fl = (float)d; memcpy(y.p + 4 * i, &fl, 4); }
            }
        } else {
            W5A d = REG(q->b);
            y = w5a_new(x.n, x.w, 'u');
            uint64_t mul = q->arg >> 16;
            for (uint64_t i = 0; i < x.n; i++) {
                uint64_t a = w5a_u(x, i), b = (uint64_t)w5a_i(w5a(d.p, d.n, d.w, 'i'), i);
                w5a_set(y, i, q->code == V5_TIMES ? a * b : a + b * mul);
            }
        }
        regs[f->nleaves + k] = y;
    }
    int ok = f->ngives == nids;
    if (ok) {                                                      /* every column once */
        uint8_t *seen = (uint8_t *)w5_zalloc(nids);
        for (uint32_t k = 0; k < f->ngives && ok; k++) {
            int found = -1;
            for (uint32_t j = 0; j < nids; j++) if ((uint32_t)ids[j] == f->gives[k].col) found = (int)j;
            if (found < 0 || seen[found]) ok = 0; else seen[found] = 1;
        }
        free(seen);
    }
    for (uint32_t k = 0; k < f->ngives && ok; k++) {
        W5A r = REG(f->gives[k].reg);
        W5Col *c = &cols[f->gives[k].col];
        ok = w5a_bytes(r) == w5a_bytes(c->data) && !memcmp(r.p, c->data.p, w5a_bytes(r));
    }
#undef REG
    for (uint32_t k = 0; k < f->nops; k++) w5a_free(&regs[f->nleaves + k]);
    free(regs);
    return ok;
}

/* ================================================================================================ the groups of one row space */

typedef struct {
    W5Enc *enc; W5Col *cols; int32_t *ids; uint32_t nids; uint64_t rows; double fetch;
    W5Opt opt; double ns;
    uint64_t *pick; uint64_t npick;
    Distinct *found; uint8_t *has;                                 /* by column */
    double *plain, *coded, *alone, *told;                                 /* as it is, as numbers with a list of values, the cheaper of the two; told: the price of the numbers of combinations that this column tells, for 1, 2 and 4 bytes */
    uint32_t ncols;
} Rel;

static inline W5A take_rows(W5A x, const uint64_t *pick, uint64_t n) {
    if (!pick) return w5a(x.p, x.n, x.w, x.k);
    W5A y = w5a_new(n, x.w, x.k);
    for (uint64_t k = 0; k < n; k++) memcpy(y.p + k * x.w, x.p + pick[k] * x.w, x.w);
    return y;
}
/* what storing x takes, from stretches of it */
static inline double price(Rel *r, W5A x, W5Col *c) {
    W5A part = take_rows(x, r->pick, r->npick);
    W5Search *s = w5_search(&r->enc->plans, &r->opt, c, 0, 0);
    W5Way w[40];
    w5_all(s, part, 1, 0, 1, w, 40);
    w5_search_free(s);
    double v = w[0].cost * (double)r->rows / (double)(part.n > 1 ? part.n : 1);
    w5a_free(&part);
    return v;
}
static inline int64_t zlen3(const uint8_t *p, uint64_t n) {
    uint64_t cap = n + n / 128 + 1024;
    uint8_t *z = (uint8_t *)w5_alloc(cap);
    int64_t k = v5_zstd(z, cap, p, n, 3, NULL, 0);
    free(z);
    return k;
}
/* what the values take as digits (codec/program.c, RADIX), if that is less than z */
static inline int64_t digits_or(int64_t z, W5A x) {
    Radix q;
    const uint64_t top = (x.w == 1 || x.w == 2 || x.w == 4 || x.w == 8) && x.n > 64 ? umax(as_u(x)) : 0;
    return top && top < 1ull << 31 && !radix_best(&q, top + 1, x.n, 63) && (int64_t)radix_len(&q) < z ? (int64_t)radix_len(&q) : z;
}
static inline double table_cost(Rel *r, const uint8_t *b, uint64_t n, int w) {
    const int64_t z = digits_or(zlen3(b, n), w5a(b, n / (uint64_t)w, w, 'u'));
    return (double)(((uint64_t)z < n ? (uint64_t)z : n) + 72) * r->ns;
}
static inline double more(Rel *r, double after, double before) { return r->fetch * (after - before > 0 ? after - before : 0.0); }

static inline int width(Rel *r, int32_t i) { return w5_digits(r->found[i].nu - 1, 4); }
static inline int dense(Rel *r, int32_t i) { W5Col *c = &r->cols[i]; return c->data.w == width(r, i) && r->found[i].u[r->found[i].nu - 1] == r->found[i].nu - 1; }

/* the time to look the values of column i up in its list: half of the usual, such a list lies in the cache */
static inline double look_ns(const Rel *r, int32_t i) { return .5 * W5_NS[V5_DICT] * (double)r->rows * (double)r->cols[i].data.w; }

typedef struct { Rel *r; } NumJob;
static inline void numbers_job(uint64_t k, void *p) {
    Rel *r = (Rel *)p;
    int32_t i = r->ids[k];
    W5Col *c = &r->cols[i];
    uint64_t step = r->rows / 4096 > 1 ? r->rows / 4096 : 1, n = 0;
    uint64_t *probe = (uint64_t *)w5_alloc((r->rows / step + 2) * 8);
    for (uint64_t j = 0; j < r->rows; j += step) probe[n++] = w5a_u(c->data, j);
    qsort(probe, n, 8, rel_cmp_u64);
    uint64_t m = 0;
    for (uint64_t j = 0; j < n; j++) m += !j || probe[j] != probe[j - 1];
    free(probe);
    if ((double)m > .995 * (double)n) return;
    uint64_t *raw = rel_bits_of(c->data);
    Distinct d = distinct(raw, c->data.n);
    free(raw);
    double lim = .6 * (double)r->rows;
    if (1 < d.nu && d.nu <= MOST_IDS && (double)d.nu <= lim) { r->found[i] = d; r->has[i] = 1; }
    else distinct_free(&d);
}
static inline void plain_job(uint64_t k, void *p) { Rel *r = (Rel *)p; int32_t i = r->ids[k]; r->plain[i] = price(r, r->cols[i].data, &r->cols[i]); }
static inline W5A numbers_as(Rel *r, int32_t i, int w) {
    W5A x = w5a_new(r->found[i].n, w, 'u');
    vk()->resize(x.p, (unsigned)w, (const uint8_t *)r->found[i].inv, x.n, 4);
    return x;
}
static inline W5A values_bytes(Rel *r, int32_t i) {                         /* the distinct values in the column's type */
    W5Col *c = &r->cols[i];
    W5A v = w5a_new(r->found[i].nu, c->data.w, c->data.k);
    for (uint64_t k = 0; k < v.n; k++) w5a_set(v, k, r->found[i].u[k]);
    return v;
}
static inline void coded_job(uint64_t k, void *p) {
    Rel *r = (Rel *)p;
    int32_t i = r->ids[k];
    if (!r->has[i]) return;
    if (dense(r, i)) { r->coded[i] = r->plain[i]; return; }
    W5A x = numbers_as(r, i, width(r, i)), v = values_bytes(r, i);
    r->coded[i] = price(r, x, NULL) + table_cost(r, v.p, w5a_bytes(v), v.w) + look_ns(r, i);
    w5a_free(&x); w5a_free(&v);
}

/* ---- joint numbers */

/* numbers for keys in the order in which they first appear: m keys below top -> the number of each, u = the keys by number. One look per key into a table, or into a hash table where the keys are too far apart */
typedef struct { uint64_t *u; uint32_t *at; uint64_t nu, cap, mask; } FirstSeen;
static inline void seen_grow(FirstSeen *h) {
    h->mask = h->mask * 2 + 1;
    free(h->at);
    h->at = (uint32_t *)w5_zalloc((h->mask + 1) * 4);
    for (uint64_t k = 0; k < h->nu; k++) {
        uint64_t p = h->u[k] * 0x9E3779B97F4A7C15ull >> 20 & h->mask;
        while (h->at[p]) p = (p + 1) & h->mask;
        h->at[p] = (uint32_t)k + 1;
    }
}
static inline uint32_t seen_new(FirstSeen *h, uint64_t key) {
    if (h->nu == h->cap) { h->cap *= 2; h->u = (uint64_t *)w5_realloc(h->u, h->cap * 8); }
    h->u[h->nu] = key;
    return (uint32_t)++h->nu;
}
static inline Distinct first_seen(const uint64_t *t, uint64_t m, i128 top) {
    Distinct d = {NULL, 0, (uint32_t *)w5_alloc(m * 4 + 4), m};
    FirstSeen h = {(uint64_t *)w5_alloc(1024 * 8), NULL, 0, 1024, 0};
    if (top <= (i128)(2 * m + 65536)) {
        h.at = (uint32_t *)w5_zalloc((uint64_t)top * 4 + 4);
        for (uint64_t j = 0; j < m; j++) {
            uint32_t *q = &h.at[t[j]];
            if (!*q) *q = seen_new(&h, t[j]);
            d.inv[j] = *q - 1;
        }
    } else {
        h.mask = 4095;
        h.at = (uint32_t *)w5_zalloc((h.mask + 1) * 4);
        for (uint64_t j = 0; j < m; j++) {
            uint64_t p = t[j] * 0x9E3779B97F4A7C15ull >> 20 & h.mask;
            while (h.at[p] && h.u[h.at[p] - 1] != t[j]) p = (p + 1) & h.mask;
            if (h.at[p]) { d.inv[j] = h.at[p] - 1; continue; }
            d.inv[j] = seen_new(&h, t[j]) - 1;
            h.at[p] = (uint32_t)h.nu;
            if (2 * h.nu > h.mask) seen_grow(&h);
        }
    }
    free(h.at);
    d.u = h.u; d.nu = h.nu;
    return d;
}
typedef struct { uint64_t u; uint32_t was; int rare; } Combo;
static inline int combo_cmp(const void *a, const void *b) {
    const Combo *x = (const Combo *)a, *y = (const Combo *)b;
    return x->rare != y->rare ? x->rare - y->rare : x->u < y->u ? -1 : x->u > y->u;
}
/* The combinations of the rows from .. to into h, one hash table for each part of the table; inv: the number of every row in this part. Ends early where there are more than most */
static inline void joint_part(const Rel *r, const int32_t *sub, uint32_t n, uint64_t from, uint64_t to, uint64_t most, FirstSeen *h, uint32_t *inv) {
    uint64_t t[2048];
    *h = (FirstSeen){(uint64_t *)w5_alloc(4096 * 8), (uint32_t *)w5_zalloc(65536 * 4), 0, 4096, 65535};
    for (uint64_t i = from; i < to && h->nu <= most; i += 2048) {
        const uint64_t m = to - i < 2048 ? to - i : 2048;
        memset(t, 0, sizeof t);
        for (uint32_t k = 0; k < n; k++) {
            const uint64_t len = r->found[sub[k]].nu;
            const uint32_t *x = r->found[sub[k]].inv + i;
            for (uint64_t j = 0; j < m; j++) t[j] = t[j] * len + x[j];
        }
        for (uint64_t j = 0; j < m; j++) {
            uint64_t p = t[j] * 0x9E3779B97F4A7C15ull >> 20 & h->mask;
            while (h->at[p] && h->u[h->at[p] - 1] != t[j]) p = (p + 1) & h->mask;
            if (inv) inv[i + j] = h->at[p] ? h->at[p] - 1 : (uint32_t)h->nu;
            if (h->at[p]) continue;
            h->at[p] = seen_new(h, t[j]);
            if (2 * h->nu > h->mask) seen_grow(h);
        }
    }
}
enum { JOINT_PART = 1 << 17 };                                      /* rows of a part. The parts are put together in their order, so the numbers are the same for any number of threads */
typedef struct { const Rel *r; const int32_t *sub; uint32_t n; uint64_t most; uint32_t *inv; FirstSeen *part; uint32_t **to; } PartsJob;
static inline void joint_part_job(uint64_t k, void *p) {
    const PartsJob *j = (const PartsJob *)p;
    const uint64_t from = k * JOINT_PART, to = from + JOINT_PART < j->r->rows ? from + JOINT_PART : j->r->rows;
    joint_part(j->r, j->sub, j->n, from, to, j->most, &j->part[k], j->inv);
}
static inline void joint_renumber_job(uint64_t k, void *p) {
    const PartsJob *j = (const PartsJob *)p;
    const uint64_t from = k * JOINT_PART, to = from + JOINT_PART < j->r->rows ? from + JOINT_PART : j->r->rows;
    const uint32_t *now = j->to[k];
    for (uint64_t i = from; i < to; i++) j->inv[i] = now[j->inv[i]];
}
/* all rows: the combinations by first appearance, and with inv the number of every row. More than most: only that there are too many */
static inline FirstSeen joint_rows(const Rel *r, const int32_t *sub, uint32_t n, uint64_t most, uint32_t *inv) {
    const uint64_t np = (r->rows + JOINT_PART - 1) / JOINT_PART;
    if (np < 2) { FirstSeen h; joint_part(r, sub, n, 0, r->rows, most, &h, inv); return h; }
    PartsJob j = {r, sub, n, most, inv, (FirstSeen *)w5_zalloc(np * sizeof *j.part), (uint32_t **)w5_zalloc(np * sizeof *j.to)};
    w5_map(r->opt.threads, np, joint_part_job, &j);
    FirstSeen all = j.part[0];                                       /* the first part has its numbers already */
    for (uint64_t k = 1; k < np; k++) {
        const FirstSeen *h = &j.part[k];
        if (all.nu <= most && h->nu > most) all.nu = h->nu;
        if (all.nu <= most && inv) j.to[k] = (uint32_t *)w5_alloc(h->nu * 4 + 4);
        for (uint64_t q = 0; q < h->nu && all.nu <= most; q++) {
            uint64_t p = h->u[q] * 0x9E3779B97F4A7C15ull >> 20 & all.mask;
            while (all.at[p] && all.u[all.at[p] - 1] != h->u[q]) p = (p + 1) & all.mask;
            const int old = all.at[p] != 0;
            if (!old) all.at[p] = seen_new(&all, h->u[q]);
            if (inv) j.to[k][q] = all.at[p] - 1;
            if (!old && 2 * all.nu > all.mask) seen_grow(&all);
        }
        free(h->u); free(h->at);
    }
    if (inv && all.nu <= most) {
        j.to[0] = (uint32_t *)w5_alloc(all.nu * 4 + 4);
        for (uint64_t q = 0; q < all.nu; q++) j.to[0][q] = (uint32_t)q;
        w5_map(r->opt.threads, np, joint_renumber_job, &j);
    }
    for (uint64_t k = 0; k < np; k++) free(j.to[k]);
    free(j.part); free(j.to);
    return all;
}
/* Does the last column alone tell the combination in every row? Then there are as many combinations as it has values, and no hash table is needed to count or to number them. -> for every value of it what
 * the others hold, or NULL; order: its values as they first appear */
typedef struct { const Rel *r; const int32_t *sub; uint32_t n; const uint64_t *with; uint64_t from; int other; uint32_t *inv; const uint32_t *to; } ToldJob;
static inline void told_job(uint64_t k, void *p) {
    ToldJob *j = (ToldJob *)p;
    const uint32_t last = j->n - 1, *a = j->r->found[j->sub[last]].inv;
    uint64_t i = k * JOINT_PART, t[2048];
    const uint64_t to = i + JOINT_PART < j->r->rows ? i + JOINT_PART : j->r->rows;
    if (j->inv) { for (; i < to; i++) j->inv[i] = j->to[a[i]]; return; }
    if (i < j->from) i = j->from;
    for (; i < to && !__atomic_load_n(&j->other, __ATOMIC_RELAXED); i += 2048) {
        const uint64_t m = to - i < 2048 ? to - i : 2048;
        uint64_t bad = 0;
        memset(t, 0, sizeof t);
        for (uint32_t c = 0; c < last; c++) {
            const uint64_t len = j->r->found[j->sub[c]].nu;
            const uint32_t *x = j->r->found[j->sub[c]].inv + i;
            for (uint64_t q = 0; q < m; q++) t[q] = t[q] * len + x[q];
        }
        for (uint64_t q = 0; q < m; q++) bad |= t[q] ^ j->with[a[i + q]];
        if (bad) __atomic_store_n(&j->other, 1, __ATOMIC_RELAXED);
    }
}
static inline uint64_t *told_by_last(const Rel *r, const int32_t *sub, uint32_t n, uint32_t *order) {
    const uint64_t nu = r->found[sub[n - 1]].nu;
    const uint32_t *a = r->found[sub[n - 1]].inv;
    uint64_t *with = (uint64_t *)w5_alloc(nu * 8 + 8), some = 0, i = 0;
    memset(with, 255, nu * 8);
    for (; i < r->rows && some < nu; i++) {                          /* up to the row where the last of its values appears */
        uint64_t t = 0;
        for (uint32_t c = 0; c + 1 < n; c++) t = t * r->found[sub[c]].nu + r->found[sub[c]].inv[i];
        if (with[a[i]] == UINT64_MAX) { with[a[i]] = t; if (order) order[some] = a[i]; some++; }
        else if (with[a[i]] != t) { free(with); return NULL; }
    }
    ToldJob j = {r, sub, n, with, i, 0, NULL, NULL};
    w5_map(r->opt.threads, (r->rows + JOINT_PART - 1) / JOINT_PART, told_job, &j);
    if (j.other) { free(with); return NULL; }
    return with;
}
/* One number per combination of the columns sub, as they first appear in the table: no column gives the number */
static inline Distinct joint(Rel *r, const int32_t *sub, uint32_t n, const uint64_t *take, uint64_t ntake) {
    const uint64_t m = take ? ntake : r->rows;
    if (!take) {
        const uint64_t nu = r->found[sub[n - 1]].nu;
        uint32_t *order = (uint32_t *)w5_alloc(nu * 4 + 4);
        uint64_t *with = told_by_last(r, sub, n, order);
        if (with) {
            Distinct d = {(uint64_t *)w5_alloc(nu * 8 + 8), nu, (uint32_t *)w5_alloc(m * 4 + 4), m};
            uint32_t *now = (uint32_t *)w5_alloc(nu * 4 + 4);
            for (uint64_t q = 0; q < nu; q++) { d.u[q] = with[order[q]] * nu + order[q]; now[order[q]] = (uint32_t)q; }
            ToldJob j = {r, sub, n, with, 0, 0, d.inv, now};
            w5_map(r->opt.threads, (m + JOINT_PART - 1) / JOINT_PART, told_job, &j);
            free(now); free(with); free(order);
            return d;
        }
        free(order);
    }
    if (!take && m > JOINT_PART) {
        Distinct d = {NULL, 0, (uint32_t *)w5_alloc(m * 4 + 4), m};
        FirstSeen h = joint_rows(r, sub, n, m, d.inv);
        free(h.at);
        d.u = h.u; d.nu = h.nu;
        return d;
    }
    uint64_t *t = (uint64_t *)w5_zalloc(m * 8 + 8);
    i128 top = 1;
    for (uint32_t k = 0; k < n; k++) {
        const uint64_t len = r->found[sub[k]].nu;
        const uint32_t *x = r->found[sub[k]].inv;
        top *= len;
        if (take) for (uint64_t j = 0; j < m; j++) t[j] = t[j] * len + x[take[j]];
        else for (uint64_t j = 0; j < m; j++) t[j] = t[j] * len + x[j];
    }
    Distinct d = first_seen(t, m, top);
    free(t);
    return d;
}
/* the same combinations by value: first those that are not rare, then the rare ones (less than half as often as the mean), both in the order of the values, that of the first column first */
static inline Distinct joint_by_value(const Distinct *d) {
    Distinct o = {(uint64_t *)w5_alloc(d->nu * 8 + 8), d->nu, (uint32_t *)w5_alloc(d->n * 4 + 4), d->n};
    uint32_t *now = (uint32_t *)w5_zalloc(d->nu * 4 + 4);
    Combo *c = (Combo *)w5_alloc(d->nu * sizeof *c + 1);
    for (uint64_t j = 0; j < d->n; j++) now[d->inv[j]]++;
    for (uint64_t q = 0; q < d->nu; q++) { c[q].u = d->u[q]; c[q].was = (uint32_t)q; c[q].rare = 2 * (uint64_t)now[q] * d->nu < d->n; }
    qsort(c, d->nu, sizeof *c, combo_cmp);
    for (uint64_t q = 0; q < d->nu; q++) { o.u[q] = c[q].u; now[c[q].was] = (uint32_t)q; }
    for (uint64_t j = 0; j < d->n; j++) o.inv[j] = now[d->inv[j]];
    free(now); free(c);
    return o;
}
/* how many combinations all rows have, from those in the sample: as many more as the column with the most values has more values in all rows. A first guess, which can be far too low */
static inline double all_of_them(const Rel *r, const int32_t *sub, uint32_t n, uint64_t in_sample, int *told) {
    double most = (double)in_sample;
    *told = r->found[sub[n - 1]].nu == in_sample;                    /* in the sample the last column tells the combination */
    if (!r->pick) return most;
    for (uint32_t k = 0; k < n; k++) {
        const Distinct *f = &r->found[sub[k]];
        uint8_t *seen = (uint8_t *)w5_zalloc(f->nu + 1);
        uint64_t some = 0;
        for (uint64_t j = 0; j < r->npick; j++) { uint8_t *s = &seen[f->inv[r->pick[j]]]; some += !*s; *s = 1; }
        free(seen);
        if (k == n - 1) *told = some == in_sample;
        const double v = (double)in_sample * (double)f->nu / (double)(some ? some : 1);
        if (v > most) most = v;
    }
    return most;
}
/* and counted: one pass that ends where there are too many */
static inline uint64_t joint_count(const Rel *r, const int32_t *sub, uint32_t n) {
    uint64_t *with = told_by_last(r, sub, n, NULL);
    if (with) { free(with); return r->found[sub[n - 1]].nu; }
    FirstSeen h = joint_rows(r, sub, n, JOINT, NULL);
    free(h.u); free(h.at);
    return h.nu;
}

/* the values of column sub[k] in every combination, as the file holds them: what the lists take, together */
static inline W5A joint_list(Rel *r, const Distinct *d, const int32_t *sub, uint32_t n, uint32_t k) {
    const Distinct *f = &r->found[sub[k]];
    const W5Col *c = &r->cols[sub[k]];
    uint64_t below = 1;
    for (uint32_t q = k + 1; q < n; q++) below *= r->found[sub[q]].nu;
    W5A v = w5a_new(d->nu, c->data.w, c->data.k);
    for (uint64_t q = 0; q < d->nu; q++) w5a_set(v, q, f->u[d->u[q] / below % f->nu]);
    return v;
}
static inline double joint_lists(Rel *r, const Distinct *d, const int32_t *sub, uint32_t n, double *each) {
    double v = 0;
    for (uint32_t k = 0; k < n; k++) {
        W5A x = joint_list(r, d, sub, n, k);
        const uint64_t len = w5a_bytes(x);
        const int64_t z = digits_or(zlen3(x.p, len), x);
        const double one = ((double)((uint64_t)z < len ? (uint64_t)z : len) + 72) * r->ns;
        if (each) each[k] = one;
        v += one;
        w5a_free(&x);
    }
    return v;
}
/* The combinations may stand in the order of their values, the column with the fewest first, so that their lists become runs and rising numbers. Only where no column alone tells the combination:
 * there this number would be that column's own number under another name (.dmp/design/related-columns.md) */
static inline int may_sort(const Rel *r, const int32_t *sub, uint32_t n, double many) {
    for (uint32_t k = 0; k < n; k++) if (many < 2 * (double)r->found[sub[k]].nu) return 0;
    return 1;
}
static inline void fewest_first(const Rel *r, int32_t *sub, uint32_t n) {
    for (uint32_t a = 1; a < n; a++) {
        const int32_t t = sub[a];
        uint32_t b = a;
        while (b && r->found[sub[b - 1]].nu > r->found[t].nu) { sub[b] = sub[b - 1]; b--; }
        sub[b] = t;
    }
}

typedef struct { uint32_t n; int32_t ids[LEAVES + 1]; Distinct d; } Unit;      /* d: the combinations of all rows, once they are made */
typedef struct { Rel *r; uint64_t n; Unit *subs; double *out; uint8_t *ok; } PriceJob;
static inline double price_numbers(Rel *r, const Distinct *d, double many, uint64_t rows) {
    const int w = w5_digits((uint64_t)many - 1, 4);
    const uint64_t n = r->pick && d->n > r->npick ? r->npick : d->n;
    W5A x = w5a_new(n, w, 'u');
    if (n == d->n) vk()->resize(x.p, (unsigned)w, (const uint8_t *)d->inv, n, 4);
    else for (uint64_t k = 0; k < n; k++) w5a_set(x, k, d->inv[r->pick[k]]);
    W5Search *s = w5_search(&r->enc->plans, &r->opt, NULL, 0, 0);
    W5Way ways[40];
    w5_all(s, x, 1, 0, 1, ways, 40);
    w5_search_free(s);
    w5a_free(&x);
    return ways[0].cost * (double)rows / (double)(n ? n : 1);
}
static inline int price_sub(Rel *r, const int32_t *of, uint32_t n, double *out) {
    i128 tot = 1;
    int32_t sub[LEAVES + 1];
    memcpy(sub, of, n * 4);
    fewest_first(r, sub, n);
    for (uint32_t k = 0; k < n; k++) tot *= r->found[sub[k]].nu;
    if (tot >= (i128)1 << 62) return 0;
    Distinct d = joint(r, sub, n, r->pick, r->npick);
    int ok = 0, told;
    double many = all_of_them(r, sub, n, d.nu, &told), alone = 0, each[LEAVES + 1], v = 0;
    for (uint32_t k = 0; k < n; k++) alone += r->alone[sub[k]];
    int wide = 0;
    for (int counted = !r->pick; many <= JOINT && many * 2 < (double)r->rows; counted = 1) {
        const int w = w5_digits((uint64_t)many - 1, 4);
        if (!wide) joint_lists(r, &d, sub, n, each);
        if (w != wide) {                                             /* where the last column tells the combination, the numbers are the same with any others: priced once */
            double *known = &r->told[3 * (size_t)sub[n - 1] + (w > 1) + (w > 2)];
            if (told) __atomic_load(known, &v, __ATOMIC_RELAXED); else v = 0;
            if (v <= 0) { v = price_numbers(r, &d, many, r->rows); if (told) __atomic_store(known, &v, __ATOMIC_RELAXED); }
        }
        wide = w;
        double m = 0, lists = 0;
        for (uint32_t k = 0; k < n; k++) {
            const double list = (each[k] - 72 * r->ns) * many / (double)d.nu + 72 * r->ns;
            lists += list;
            m += more(r, v + list, r->alone[sub[k]]);              /* one column alone: the numbers and its own list */
        }
        *out = v + lists + m;
        ok = counted;
        if (counted || *out >= 1.02 * alone) break;
        many = (double)joint_count(r, sub, n);                     /* it would pay: now for certain */
    }
    distinct_free(&d);
    return ok;
}
static inline void price_job(uint64_t k, void *p) { PriceJob *j = (PriceJob *)p; j->ok[k] = (uint8_t)price_sub(j->r, j->subs[k].ids, j->subs[k].n, &j->out[k]); }

static inline double entropy(const uint32_t *x, uint64_t n, uint64_t top) {
    uint64_t *c = (uint64_t *)w5_zalloc((top + 1) * 8);
    for (uint64_t k = 0; k < n; k++) c[x[k]]++;
    double *f = (double *)w5_alloc((top + 1) * sizeof *f);
    uint64_t m = 0;
    for (uint64_t v = 0; v <= top; v++) if (c[v]) { double q = (double)c[v] / (double)n; f[m++] = q * log2(q); }
    double h = -w5_sum_of(f, m);
    free(c); free(f);
    return h;
}

typedef struct { double gain; int32_t i, j; } Gain;
static inline int cmp_gain_desc(const void *a, const void *b) {
    const Gain *x = (const Gain *)a, *y = (const Gain *)b;
    if (x->gain != y->gain) return x->gain > y->gain ? -1 : 1;
    if (x->i != y->i) return x->i > y->i ? -1 : 1;
    return x->j > y->j ? -1 : x->j < y->j;
}

/* which pairs of columns go together more often than by chance */
typedef struct { Rel *r; const int32_t *ids; uint32_t nids, **x; const double *h; const uint64_t *seen; uint64_t nx; uint8_t *ok; } PairJob;
static inline void rel_pair_job(uint64_t a, void *p) {
    PairJob *j = (PairJob *)p;
    const uint64_t nx = j->nx;
    uint64_t *key = (uint64_t *)w5_alloc(nx * 8 + 8);
    double *f = (double *)w5_alloc(nx * sizeof *f + 8);
    for (uint32_t b = (uint32_t)a + 1; b < j->nids; b++) {
        const uint64_t lb = j->r->found[j->ids[b]].nu;
        const double hm = j->h[a] < j->h[b] ? j->h[a] : j->h[b];
        if (hm * (double)j->r->rows < 512) continue;
        for (uint64_t k = 0; k < nx; k++) key[k] = (uint64_t)j->x[a][k] * lb + j->x[b][k];
        Distinct d = first_seen(key, nx, (i128)j->r->found[j->ids[a]].nu * lb);
        const uint64_t m = d.nu;
        for (uint64_t k = 0; k < m; k++) d.u[k] = 0;
        for (uint64_t k = 0; k < nx; k++) d.u[d.inv[k]]++;
        for (uint64_t k = 0; k < m; k++) { const double q = (double)d.u[k] / (double)nx; f[k] = q * log2(q); }
        distinct_free(&d);
        const double fr = (double)((j->seen[a] - 1) * (j->seen[b] - 1)) / (1.39 * (double)nx), half = .5 * hm;
        const double mi = j->h[a] + j->h[b] + w5_sum_of(f, m) - (fr < half ? fr : half);
        j->ok[a * j->nids + b] = mi * (double)j->r->rows / 8 > 64 && mi > .02 * (j->h[a] + j->h[b]);
    }
    free(key); free(f);
}

/* splits columns with few values into sets with one number per combination -> units */
static inline Unit *rel_together(Rel *r, const int32_t *ids, uint32_t nids, uint32_t *nout) {
    uint64_t n = r->pick ? r->npick : r->rows, look = nids > 128 ? 2048 : 8192, step = n / look > 1 ? n / look : 1;
    uint64_t nx = (n + step - 1) / step;
    uint32_t **x = (uint32_t **)w5_alloc(nids * sizeof *x);
    double *h = (double *)w5_alloc(nids * sizeof *h);
    uint64_t *seen = (uint64_t *)w5_zalloc(nids * 8);
    for (uint32_t k = 0; k < nids; k++) {
        x[k] = (uint32_t *)w5_alloc(nx * 4 + 4);
        uint64_t m = 0, tp = 0;
        for (uint64_t j = 0; j < n; j += step) { uint32_t v = r->found[ids[k]].inv[r->pick ? r->pick[j] : j]; x[k][m++] = v; if (v > tp) tp = v; }
        h[k] = entropy(x[k], nx, tp);
        uint8_t *is = (uint8_t *)w5_zalloc(tp + 1);
        for (uint64_t j = 0; j < nx; j++) { seen[k] += !is[x[k][j]]; is[x[k][j]] = 1; }
        free(is);
    }
    uint8_t *go = (uint8_t *)w5_zalloc((uint64_t)nids * nids + 1);
    PairJob look_at = {r, ids, nids, x, h, seen, nx, go};
    w5_map(r->opt.threads, nids, rel_pair_job, &look_at);
    uint64_t np = 0;
    for (uint64_t k = 0; k < (uint64_t)nids * nids; k++) np += go[k];
    Gain *pairs = (Gain *)w5_alloc((np + 1) * sizeof *pairs);
    np = 0;
    for (uint32_t a = 0; a < nids; a++) for (uint32_t b = a + 1; b < nids; b++) if (go[(uint64_t)a * nids + b]) { pairs[np].gain = 0; pairs[np].i = ids[a]; pairs[np].j = ids[b]; np++; }
    free(go);
    PriceJob pj = {r, np, (Unit *)w5_alloc((np + 1) * sizeof(Unit)), (double *)w5_alloc((np + 1) * 8), (uint8_t *)w5_zalloc(np + 1)};
    for (uint64_t k = 0; k < np; k++) { pj.subs[k].n = 2; pj.subs[k].ids[0] = pairs[k].i; pj.subs[k].ids[1] = pairs[k].j; }
    w5_map(r->opt.threads, np, price_job, &pj);
    /* memo of priced sets: the pairs */
    Gain *gains = (Gain *)w5_alloc((np + 1) * sizeof *gains);
    uint64_t ng = 0;
    for (uint64_t k = 0; k < np; k++) {
        int32_t i = pairs[k].i, j = pairs[k].j;
        if (pj.ok[k] && pj.out[k] < .98 * (r->alone[i] + r->alone[j])) { gains[ng].gain = r->alone[i] + r->alone[j] - pj.out[k]; gains[ng].i = i; gains[ng].j = j; ng++; }
    }
    qsort(gains, ng, sizeof *gains, cmp_gain_desc);
    /* of[i]: the part column i is in; parts are lists */
    uint32_t *of = (uint32_t *)w5_alloc(r->ncols * 4 + 4);
    int32_t (*part)[LEAVES + 1] = (int32_t (*)[LEAVES + 1])w5_alloc((nids + 1) * sizeof *part);
    uint32_t *plen = (uint32_t *)w5_alloc((nids + 1) * 4);
    for (uint32_t k = 0; k < nids; k++) { of[ids[k]] = k; part[k][0] = ids[k]; plen[k] = 1; }
    for (uint64_t g = 0; g < ng; g++) {
        uint32_t pi = of[gains[g].i], pjj = of[gains[g].j];
        if (pi != pjj && plen[pi] + plen[pjj] <= LEAVES) {
            for (uint32_t t = 0; t < plen[pjj]; t++) { part[pi][plen[pi]++] = part[pjj][t]; }
            for (uint32_t t = 0; t < plen[pjj]; t++) of[part[pjj][t]] = pi;
            plen[pjj] = 0;
        }
    }
    Unit *out = (Unit *)w5_alloc((nids + 1) * sizeof *out * 4);
    uint32_t no = 0;
    uint8_t *done = (uint8_t *)w5_zalloc(nids + 1);
    for (uint32_t k = 0; k < nids; k++) {
        uint32_t p = of[ids[k]];
        if (done[p]) continue;
        done[p] = 1;
        int32_t pt[LEAVES + 1];
        uint32_t pn = plen[p];
        memcpy(pt, part[p], pn * 4);
        for (uint32_t a = 1; a < pn; a++) { int32_t t = pt[a]; uint32_t b = a; while (b > 0 && pt[b - 1] > t) { pt[b] = pt[b - 1]; b--; } pt[b] = t; }
        if (pn == 1) { out[no].n = 1; out[no].ids[0] = pt[0]; no++; continue; }
        uint32_t full = (1u << pn) - 1;
        /* sets that hang together */
        uint8_t *linked = (uint8_t *)w5_zalloc(full + 1);
        for (uint32_t m = 1; m <= full; m++) {
            if (!(m & (m - 1))) continue;
            uint32_t got = 0, todo[LEAVES + 1], nt = 0, first = (uint32_t)v9_ctz32(m);
            got = 1u << first; todo[nt++] = first;
            while (nt) {
                uint32_t a = todo[--nt];
                for (uint32_t b = 0; b < pn; b++) {
                    if (!(m >> b & 1) || got >> b & 1) continue;
                    int near = 0;
                    for (uint64_t g = 0; g < ng && !near; g++) near = (gains[g].i == pt[a] && gains[g].j == pt[b]) || (gains[g].i == pt[b] && gains[g].j == pt[a]);
                    if (near) { got |= 1u << b; todo[nt++] = b; }
                }
            }
            linked[m] = got == m;
        }
        double *cost = (double *)w5_alloc((full + 1) * sizeof *cost);
        uint8_t *has = (uint8_t *)w5_zalloc(full + 1);
        uint32_t *corder = (uint32_t *)w5_alloc((full + 1) * 4), nco = 0;          /* the order the dict has */
        for (uint32_t t = 0; t < pn; t++) { cost[1u << t] = r->alone[pt[t]]; has[1u << t] = 1; corder[nco++] = 1u << t; }
        for (uint32_t size = 2; size <= pn; size++) {
            uint32_t *now = (uint32_t *)w5_alloc((full + 1) * 4), nn = 0;
            for (uint32_t m = 1; m <= full; m++) {
                if (!(m & (m - 1)) || !linked[m] || (uint32_t)v9_popcount32(m) != size) continue;
                int ok = size == 2;
                for (uint32_t t = 0; t < pn && !ok; t++) if (m >> t & 1) ok = has[m & ~(1u << t)];
                if (ok) now[nn++] = m;
            }
            PriceJob q = {r, nn, (Unit *)w5_alloc((nn + 1) * sizeof(Unit)), (double *)w5_alloc((nn + 1) * 8), (uint8_t *)w5_zalloc(nn + 1)};
            for (uint32_t t = 0; t < nn; t++) { q.subs[t].n = 0; for (uint32_t b = 0; b < pn; b++) if (now[t] >> b & 1) q.subs[t].ids[q.subs[t].n++] = pt[b]; }
            if (size > 2) w5_map(r->opt.threads, nn, price_job, &q);
            else for (uint32_t t = 0; t < nn; t++) for (uint64_t g = 0; g < np && !q.ok[t]; g++)      /* the pairs have their price already */
                if (pj.ok[g] && ((pairs[g].i == q.subs[t].ids[0] && pairs[g].j == q.subs[t].ids[1]) || (pairs[g].i == q.subs[t].ids[1] && pairs[g].j == q.subs[t].ids[0]))) { q.out[t] = pj.out[g]; q.ok[t] = 1; }
            for (uint32_t t = 0; t < nn; t++) {
                double s = 0;
                for (uint32_t b = 0; b < q.subs[t].n; b++) s += r->alone[q.subs[t].ids[b]];
                if (q.ok[t] && q.out[t] < 1.02 * s) { cost[now[t]] = q.out[t]; has[now[t]] = 1; corder[nco++] = now[t]; }
            }
            free(q.subs); free(q.out); free(q.ok); free(now);
        }
        double *best = (double *)w5_alloc((full + 1) * sizeof *best);
        uint32_t *bm = (uint32_t *)w5_alloc((full + 1) * 4);
        best[0] = 0; bm[0] = 0;
        for (uint32_t mask = 1; mask <= full; mask++) {
            uint32_t low = mask & -mask;
            int have = 0;
            for (uint32_t t = 0; t < nco; t++) {
                uint32_t m = corder[t];
                if ((m & -m) != low || (m & ~mask)) continue;
                double v = cost[m] + best[mask ^ m];
                if (!have || v < best[mask] || (v == best[mask] && m < bm[mask])) { best[mask] = v; bm[mask] = m; have = 1; }
            }
        }
        for (uint32_t mask = full; mask; mask ^= bm[mask]) {
            uint32_t m = bm[mask];
            out[no].n = 0;
            for (uint32_t b = 0; b < pn; b++) if (m >> b & 1) out[no].ids[out[no].n++] = pt[b];
            no++;
            if (!m) break;
        }
        free(linked); free(cost); free(has); free(corder); free(best); free(bm);
    }
    for (uint32_t k = 0; k < nids; k++) free(x[k]);
    free(x); free(h); free(seen); free(pairs); free(pj.subs); free(pj.out); free(pj.ok); free(gains); free(of); free(part); free(plen); free(done);
    *nout = no;
    return out;
}

/* ---- formulas */

typedef struct { int kind; int32_t y, terms[LEAVES]; uint32_t nterms; int k[LEAVES + 1]; int32_t kcol[LEAVES + 1]; uint32_t nk; W5A rest; double cost; } Way;     /* kind 0 sum, 1 product */
typedef struct { int key_kind; int32_t key; double v; } ReadItem;      /* 0: what column key is stored as, 2: the difference of the formula of key */
typedef struct { ReadItem *it; uint32_t n; } Reads;
static inline void reads_put(Reads *r, int kind, int32_t key, double v) {
    for (uint32_t k = 0; k < r->n; k++) if (r->it[k].key_kind == kind && r->it[k].key == key) { r->it[k].v = v; return; }
    r->it = (ReadItem *)w5_realloc(r->it, (r->n + 1) * sizeof *r->it);
    r->it[r->n].key_kind = kind; r->it[r->n].key = key; r->it[r->n].v = v;
    r->n++;
}
static inline double reads_sum(const Reads *r) { double s = 0; for (uint32_t k = 0; k < r->n; k++) s += r->it[k].v; return s; }

static inline double rel_spread(const int64_t *r, uint64_t n) {                /* mean of log2(1 + |r - median|) */
    int64_t *s = (int64_t *)w5_alloc(n * 8 + 8);
    memcpy(s, r, n * 8);
    for (uint64_t i = 1; i < n; i++) { (void)0; }
    /* sort */
    int cmp_i64(const void *a, const void *b);
    qsort(s, n, 8, cmp_i64);
    double med = n % 2 ? (double)s[n / 2] : ((double)s[n / 2 - 1] + (double)s[n / 2]) / 2;
    free(s);
    double *f = (double *)w5_alloc(n * 8 + 8);
    for (uint64_t i = 0; i < n; i++) f[i] = log2(1.0 + fabs((double)r[i] - med));
    double m = w5_sum_of(f, n) / (double)n;
    free(f);
    return m;
}
int cmp_i64(const void *a, const void *b) { int64_t x = *(const int64_t *)a, y = *(const int64_t *)b; return x < y ? -1 : x > y; }

typedef struct {
    Rel *r; Whole *got; uint8_t *isgot; int64_t **small; uint64_t nsmall;
    int32_t *chosen_kind; W5A *chosen_rest; int32_t (*chosen_terms)[LEAVES]; uint32_t *chosen_n;
    int *scale; uint8_t *scaled;
} Form;

static inline int64_t imax_abs(const int64_t *x, uint64_t n) { i128 m = 0; for (uint64_t k = 0; k < n; k++) { i128 v = x[k] < 0 ? -(i128)x[k] : x[k]; if (v > m) m = v; } return m > INT64_MAX ? INT64_MAX : (int64_t)m; }
static inline double fmax_abs_f8(W5A v) { double m = 0; for (uint64_t k = 0; k < v.n; k++) { double d = fabs((double)w5a_i(v, k)); if (d > m) m = d; } return m; }
static inline int64_t ipow10(int k) { int64_t p = 1; while (k-- > 0) p *= 10; return p; }

typedef struct { Form *F; int32_t *free_; uint32_t nfree; int32_t *gids; uint32_t ngids; Way **ways; uint32_t *nways; } SearchJob;
static inline void search_job(uint64_t q, void *p) {
    SearchJob *j = (SearchJob *)p;
    Form *F = j->F;
    int32_t y = j->free_[q];
    j->ways[q] = NULL; j->nways[q] = 0;
    int ky = F->got[y].k;
    uint64_t n = F->nsmall;
    int32_t others[256]; uint32_t no = 0;
    int topk = ky;
    for (uint32_t t = 0; t < j->ngids; t++) {
        int32_t i = j->gids[t];
        if (i == y || F->got[i].v.w != F->got[y].v.w || F->got[i].k > ky + 2 || imax_abs(F->small[i], n) >= 1ll << 53) continue;
        if (no < 256) others[no++] = i;
        if (F->got[i].k > topk) topk = F->got[i].k;
    }
    int64_t smax = F->small[y][0];
    for (uint64_t k = 1; k < n; k++) if (F->small[y][k] > smax) smax = F->small[y][k];
    if ((smax < 0 ? -(i128)smax : smax) >= (i128)1 << 62 || !no) return;
    int64_t **base = (int64_t **)w5_zalloc(no * sizeof *base);
    for (uint32_t t = 0; t < no; t++) {
        int32_t i = others[t];
        int k = F->got[i].k;
        if (topk > k && (double)imax_abs(F->small[i], n) * pow(10.0, topk - k) < 4611686018427387904.0) {
            base[t] = (int64_t *)w5_alloc(n * 8);
            int64_t m = ipow10(topk - k);
            for (uint64_t s = 0; s < n; s++) base[t][s] = (int64_t)((uint64_t)F->small[i][s] * (uint64_t)m);
        } else if (topk == k) { base[t] = (int64_t *)w5_alloc(n * 8); memcpy(base[t], F->small[i], n * 8); }
    }
    int64_t *r = NULL;
    if (topk > ky && (double)imax_abs(F->small[y], n) * pow(10.0, topk - ky) < 4611686018427387904.0) {
        r = (int64_t *)w5_alloc(n * 8);
        int64_t m = ipow10(topk - ky);
        for (uint64_t s = 0; s < n; s++) r[s] = (int64_t)((uint64_t)F->small[y][s] * (uint64_t)m);
    } else if (topk == ky) { r = (int64_t *)w5_alloc(n * 8); memcpy(r, F->small[y], n * 8); }
    if (!r) { for (uint32_t t = 0; t < no; t++) free(base[t]); free(base); return; }
    int32_t terms[LEAVES]; uint32_t nt = 0;
    double now = rel_spread(r, n), whole_ = now;
    int64_t *tmp = (int64_t *)w5_alloc(n * 8);
    while (nt < LEAVES - 1) {
        double bv = now; int32_t bj = -1; uint32_t bt = 0;
        for (uint32_t t = 0; t < no; t++) {
            if (!base[t]) continue;
            int used = 0;
            for (uint32_t u = 0; u < nt; u++) used |= terms[u] == others[t];
            if (used) continue;
            for (uint64_t s = 0; s < n; s++) tmp[s] = (int64_t)((uint64_t)r[s] - (uint64_t)base[t][s]);
            double v = rel_spread(tmp, n);
            if (bj < 0 || v < bv || (v == bv && others[t] < bj)) { bv = v; bj = others[t]; bt = t; }
        }
        if (bj < 0 || bv > now - .08) break;
        now = bv;
        terms[nt++] = bj;
        for (uint64_t s = 0; s < n; s++) r[s] = (int64_t)((uint64_t)r[s] - (uint64_t)base[bt][s]);
    }
    if (nt && now < .9 * whole_) {
        Way *w = (Way *)w5_zalloc(sizeof *w);
        w->kind = 0; w->y = y; w->nterms = nt;
        memcpy(w->terms, terms, nt * 4);
        j->ways[q] = w; j->nways[q] = 1;
    }
    free(tmp); free(r);
    for (uint32_t t = 0; t < no; t++) free(base[t]);
    free(base);
}

/* numbers of column i in the scale 10^k */
static inline W5A scaled_numbers(Form *F, int32_t i, int k) {
    W5A v = F->got[i].v;
    if (k == F->got[i].k) return w5a_copy(v);
    W5A o = w5a_new(v.n, v.w, 'i');
    uint64_t m = (uint64_t)ipow10(k - F->got[i].k);
    for (uint64_t s = 0; s < v.n; s++) w5a_set(o, s, (uint64_t)w5a_i(v, s) * m);
    return o;
}

typedef struct { Form *F; Way *ways; uint32_t n; uint8_t *ok; } SolveJob;
static inline void solve_job(uint64_t q, void *p) {
    SolveJob *j = (SolveJob *)p;
    Form *F = j->F;
    Rel *r = F->r;
    Way *w = &j->ways[q];
    int32_t y = w->y;
    j->ok[q] = 0;
    W5Col *cols = r->cols;
    int ky;
    if (w->kind == 1) {
        w->nk = 0;
        int s = 0;
        for (uint32_t t = 0; t < w->nterms; t++) { w->kcol[w->nk] = w->terms[t]; w->k[w->nk++] = F->got[w->terms[t]].k; s += F->got[w->terms[t]].k; }
        w->kcol[w->nk] = y; w->k[w->nk++] = s;
        if (s && cols[y].data.k != 'f') return;
        ky = s;
    } else {
        int top = F->got[y].k;
        for (uint32_t t = 0; t < w->nterms; t++) if (F->got[w->terms[t]].k > top) top = F->got[w->terms[t]].k;
        int32_t real[LEAVES]; uint32_t nr = 0;
        for (uint32_t t = 0; t < w->nterms; t++) if (cols[w->terms[t]].data.k == 'f') real[nr++] = w->terms[t];
        if (top && (top > 4 || !nr || cols[y].data.k != 'f'))
            if (nr < w->nterms || cols[y].data.k != 'f') return;
        int32_t terms[LEAVES]; uint32_t nt = 0;
        for (uint32_t t = 0; t < nr; t++) terms[nt++] = real[t];
        for (uint32_t t = 0; t < w->nterms; t++) if (cols[w->terms[t]].data.k != 'f') terms[nt++] = w->terms[t];
        memcpy(w->terms, terms, nt * 4);
        w->nk = 0;
        w->kcol[w->nk] = y; w->k[w->nk++] = cols[y].data.k == 'f' ? top : 0;
        for (uint32_t t = 0; t < nt; t++) {
            int32_t i = terms[t];
            int dup = 0;
            for (uint32_t u = 0; u < w->nk; u++) dup |= w->kcol[u] == i;
            if (!dup) { w->kcol[w->nk] = i; w->k[w->nk++] = cols[i].data.k == 'f' ? top : 0; }
        }
        ky = w->k[0];
    }
    for (uint32_t t = 0; t < w->nk; t++) {
        int32_t i = w->kcol[t];
        double lim = cols[i].data.k == 'f' ? 9007199254740992.0 : 9223372036854775808.0;
        if (fmax_abs_f8(F->got[i].v) * pow(10.0, w->k[t] - F->got[i].k) >= lim) return;
    }
    W5A ry = scaled_numbers(F, y, ky);
    uint64_t n = ry.n;
    int64_t *res = (int64_t *)w5_zalloc(n * 8 + 8);
    uint64_t mask = ry.w == 8 ? ~0ull : (1ull << 8 * ry.w) - 1;
    if (w->kind == 1) {
        int k0 = 0, k1 = 0;
        for (uint32_t t = 0; t < w->nk; t++) { if (w->kcol[t] == w->terms[0]) k0 = w->k[t]; if (w->kcol[t] == w->terms[1]) k1 = w->k[t]; }
        W5A a = scaled_numbers(F, w->terms[0], k0), b = scaled_numbers(F, w->terms[1], k1);
        int wd = a.w > b.w ? a.w : b.w;
        uint64_t pm = wd == 8 ? ~0ull : (1ull << 8 * wd) - 1;
        int rw = ry.w > wd ? ry.w : wd;
        uint64_t rm = rw == 8 ? ~0ull : (1ull << 8 * rw) - 1;
        for (uint64_t s = 0; s < n; s++) {
            uint64_t pr = ((uint64_t)w5a_i(a, s) * (uint64_t)w5a_i(b, s)) & pm;
            int64_t prs = wd == 8 ? (int64_t)pr : wd == 4 ? (int32_t)pr : (int64_t)pr;
            uint64_t d = ((uint64_t)w5a_i(ry, s) - (uint64_t)prs) & rm;
            res[s] = rw == 8 ? (int64_t)d : rw == 4 ? (int32_t)d : (int64_t)d;
        }
        w5a_free(&a); w5a_free(&b);
        (void)mask;
    } else {
        for (uint64_t s = 0; s < n; s++) res[s] = w5a_i(ry, s);
        for (uint32_t t = 0; t < w->nterms; t++) {
            int32_t i = w->terms[t];
            int ki = 0;
            for (uint32_t u = 0; u < w->nk; u++) if (w->kcol[u] == i) ki = w->k[u];
            W5A x = scaled_numbers(F, i, ki);
            uint64_t m = (uint64_t)ipow10(ky - ki);
            for (uint64_t s = 0; s < n; s++) {
                uint64_t d = ((uint64_t)res[s] - (uint64_t)w5a_i(x, s) * m) & mask;
                res[s] = ry.w == 8 ? (int64_t)d : (int32_t)d;
            }
            w5a_free(&x);
        }
    }
    int rw = ry.w;
    w5a_free(&ry);
    w->rest = narrow(res, n, rw);
    int any = 0;
    for (uint64_t s = 0; s < n && !any; s++) any = res[s] != 0;
    free(res);
    if (any && (W5_WITHOUT & W5_NO_DIFFERENCE)) return;
    w->cost = any ? price(r, w->rest, NULL) : 0.0;
    j->ok[q] = 1;
}

typedef struct { int32_t y; int kind; int32_t terms[LEAVES]; uint32_t n; W5A rest; } Formula;
typedef struct { Formula *f; uint32_t n; int *scale_k; uint8_t *scaled; W5A *scale_v; } Formulas;

typedef struct { Rel *r; int32_t *ids; Whole *out; } WJ;
static inline void wj(uint64_t k, void *p) { WJ *j = (WJ *)p; j->out[k] = whole(j->r->cols[j->ids[k]].data); }

static inline int rel_above(Formulas *fs, int32_t i, int32_t y) {              /* y is i or below a formula of i */
    if (i == y) return 1;
    for (uint32_t t = 0; t < fs->n; t++) if (fs->f[t].y == i) { for (uint32_t u = 0; u < fs->f[t].n; u++) if (rel_above(fs, fs->f[t].terms[u], y)) return 1; }
    return 0;
}

static inline Formulas formulas(Rel *r, Reads *needs) {
    Formulas fs = {NULL, 0, (int *)w5_zalloc(r->ncols * sizeof(int) + 4), (uint8_t *)w5_zalloc(r->ncols + 1), (W5A *)w5_zalloc((r->ncols + 1) * sizeof(W5A))};
    W5Col *cols = r->cols;
    int32_t *ids = (int32_t *)w5_alloc(r->nids * 4 + 4);
    uint32_t ni = 0;
    for (uint32_t k = 0; k < r->nids; k++) {
        W5Col *c = &cols[r->ids[k]];
        uint32_t e = c->elem;
        if ((e == 0x42 || e == 0x43 || e == 0x52 || e == 0x53 || e == 0x62 || e == 0x63) && (c->role == 0 || c->role == 6)) ids[ni++] = r->ids[k];
    }
    const EncSame *given = r->enc->same && !r->enc->lead ? r->enc->same : NULL;      /* the first blob of the cluster found them: they are only tried */
    uint32_t mine = 0;
    for (uint32_t t = 0; given && t < given->nrel; t++) for (uint32_t k = 0; k < ni; k++) mine += given->rel[t].kind < 2 && given->rel[t].y == ids[k];
    if (ni < 2 || ni > 200 || (given && !mine)) { free(ids); return fs; }
    double *now = (double *)w5_alloc(r->ncols * sizeof *now + 8);
    for (uint32_t k = 0; k < ni; k++) now[ids[k]] = r->alone[ids[k]];
    int32_t *freec = (int32_t *)w5_alloc(ni * 4 + 4);
    uint32_t nf = 0;
    for (uint32_t k = 0; k < ni; k++) if (now[ids[k]] > 256 * r->ns) freec[nf++] = ids[k];
    WJ wjob = {r, ids, (Whole *)w5_zalloc(ni * sizeof(Whole))};
    w5_map(r->opt.threads, ni, wj, &wjob);
    Form F;
    memset(&F, 0, sizeof F);
    F.r = r;
    F.got = (Whole *)w5_zalloc(r->ncols * sizeof(Whole) + sizeof(Whole));
    F.isgot = (uint8_t *)w5_zalloc(r->ncols + 1);
    int32_t *gids = (int32_t *)w5_alloc(ni * 4 + 4);
    uint32_t ng = 0;
    for (uint32_t k = 0; k < ni; k++) {
        if (wjob.out[k].ok && whole_any(wjob.out[k].v)) { F.got[ids[k]] = wjob.out[k]; F.isgot[ids[k]] = 1; gids[ng++] = ids[k]; }
        else if (wjob.out[k].ok) w5a_free(&wjob.out[k].v);
    }
    free(wjob.out);
    uint64_t nat;
    uint64_t *at = blocks(r->rows, 4096, &nat);
    F.nsmall = nat;
    F.small = (int64_t **)w5_zalloc(r->ncols * sizeof(int64_t *) + 8);
    for (uint32_t t = 0; t < ng; t++) {
        int32_t i = gids[t];
        F.small[i] = (int64_t *)w5_alloc(nat * 8 + 8);
        for (uint64_t k = 0; k < nat; k++) F.small[i][k] = w5a_i(F.got[i].v, at ? at[k] : k);
    }
    free(at);
    /* products: y = x_i * x_j nearly everywhere */
    Way *ways = NULL; uint32_t nw = 0;
    for (uint32_t t = 0; given && t < given->nrel; t++) {
        const SameRel *g = &given->rel[t];
        if (g->kind > 1 || !F.isgot[g->y]) continue;
        const Whole *y = &F.got[g->y]; int fits = g->n > 0 && g->n < LEAVES, k = 0;
        for (uint32_t u = 0; u < g->n && fits; u++) { const Whole *x = &F.got[g->ids[u]]; fits = F.isgot[g->ids[u]] && x->v.w == y->v.w && (g->kind || x->k <= y->k + 2); k += x->k; }
        if (fits && g->kind) fits = g->n == 2 && k >= y->k && imax_abs(F.small[g->ids[0]], nat) < 1ll << 31 && imax_abs(F.small[g->ids[1]], nat) < 1ll << 31 && (double)imax_abs(F.small[g->y], nat) * pow(10.0, k - y->k) < 9007199254740992.0;
        else if (fits) { fits = imax_abs(F.small[g->y], nat) < 1ll << 62; for (uint32_t u = 0; u < g->n && fits; u++) fits = imax_abs(F.small[g->ids[u]], nat) < 1ll << 53; }
        if (!fits) continue;
        ways = (Way *)w5_realloc(ways, (nw + 1) * sizeof *ways);
        memset(&ways[nw], 0, sizeof *ways);
        ways[nw].kind = g->kind; ways[nw].y = g->y; ways[nw].nterms = g->n; memcpy(ways[nw].terms, g->ids, g->n * sizeof *g->ids);
        nw++;
    }
    if (!given) {
        int32_t js[60]; uint32_t nj = 0;
        for (uint32_t t = 0; t < ng && nj < 60; t++) {
            int32_t j = gids[t];
            uint64_t m = nat < 512 ? nat : 512;
            int differ = 0;
            for (uint64_t k = 1; k < m && !differ; k++) differ = F.small[j][k] != F.small[j][0];
            if (differ && imax_abs(F.small[j], nat) < 1ll << 31) js[nj++] = j;
        }
        uint64_t step = nat / 64 > 1 ? nat / 64 : 1;
        uint64_t nl = 0;
        for (uint64_t k = 0; k < nat && nl < 64; k += step) nl++;
        int32_t *prod_of = (int32_t *)w5_alloc(r->ncols * 8 + 8);
        uint8_t *in_out = (uint8_t *)w5_zalloc(r->ncols + 1);
        int32_t *outorder = (int32_t *)w5_alloc(r->ncols * 4 + 4);
        uint32_t nout = 0;
        int64_t *pv = (int64_t *)w5_alloc(nl * 8 + 8), *vv = (int64_t *)w5_alloc(nl * 8 + 8);
        for (uint32_t a = 0; a < nj; a++)
            for (uint32_t b = a + 1; b < nj; b++) {
                int32_t i = js[a], j = js[b];
                if (F.got[i].v.w != F.got[j].v.w) continue;
                int kk = F.got[i].k + F.got[j].k;
                for (uint64_t t = 0; t < nl; t++) pv[t] = (int64_t)((uint64_t)F.small[i][t * step] * (uint64_t)F.small[j][t * step]);
                for (uint32_t t = 0; t < nf; t++) {
                    int32_t y = freec[t];
                    if (!F.isgot[y] || y == i || y == j || in_out[y] || F.got[y].v.w != F.got[i].v.w || kk < F.got[y].k) continue;
                    if (!((double)imax_abs(F.small[y], nat) * pow(10.0, kk - F.got[y].k) < 9007199254740992.0)) continue;
                    uint64_t m = (uint64_t)ipow10(kk - F.got[y].k), eq = 0, nz = 0;
                    for (uint64_t q = 0; q < nl; q++) { vv[q] = (int64_t)((uint64_t)F.small[y][q * step] * m); eq += pv[q] == vv[q]; nz += vv[q] != 0; }
                    if ((double)eq > .8 * (double)nl && (double)nz > .3 * (double)nl) { in_out[y] = 1; prod_of[2 * y] = i; prod_of[2 * y + 1] = j; outorder[nout++] = y; }
                }
            }
        for (uint32_t t = 0; t < nout; t++) {
            int32_t y = outorder[t];
            ways = (Way *)w5_realloc(ways, (nw + 1) * sizeof *ways);
            memset(&ways[nw], 0, sizeof *ways);
            ways[nw].kind = 1; ways[nw].y = y; ways[nw].nterms = 2; ways[nw].terms[0] = prod_of[2 * y]; ways[nw].terms[1] = prod_of[2 * y + 1];
            nw++;
        }
        free(prod_of); free(in_out); free(outorder); free(pv); free(vv);
    }
    if (!given) {   /* sums, for every free column that has whole numbers */
        int32_t *fy = (int32_t *)w5_alloc(nf * 4 + 4);
        uint32_t nfy = 0;
        for (uint32_t t = 0; t < nf; t++) if (F.isgot[freec[t]]) fy[nfy++] = freec[t];
        SearchJob sj = {&F, fy, nfy, gids, ng, (Way **)w5_zalloc((nfy + 1) * sizeof(Way *)), (uint32_t *)w5_zalloc((nfy + 1) * 4)};
        w5_map(r->opt.threads, nfy, search_job, &sj);
        for (uint32_t t = 0; t < nfy; t++) if (sj.nways[t]) { ways = (Way *)w5_realloc(ways, (nw + 1) * sizeof *ways); ways[nw++] = *sj.ways[t]; free(sj.ways[t]); }
        free(sj.ways); free(sj.nways); free(fy);
    }
    SolveJob so = {&F, ways, nw, (uint8_t *)w5_zalloc(nw + 1)};
    w5_map(r->opt.threads, nw, solve_job, &so);
    /* reads: copies of needs */
    Reads *reads = (Reads *)w5_zalloc((r->ncols + 1) * sizeof *reads);
    for (uint32_t i = 0; i < r->ncols; i++) for (uint32_t k = 0; k < needs[i].n; k++) reads_put(&reads[i], needs[i].it[k].key_kind, needs[i].it[k].key, needs[i].it[k].v);
    int *scale = (int *)w5_alloc((r->ncols + 1) * sizeof(int));
    uint8_t *hasscale = (uint8_t *)w5_zalloc(r->ncols + 1);
    uint8_t *chosen = (uint8_t *)w5_zalloc(r->ncols + 1);
    for (;;) {
        int found = 0; double bg = 0; uint32_t bw = 0; Reads bread = {NULL, 0};
        for (uint32_t q = 0; q < nw; q++) {
            if (!so.ok[q]) continue;
            Way *w = &ways[q];
            int32_t y = w->y;
            if (chosen[y]) continue;
            int bad = 0;
            for (uint32_t t = 0; t < w->nterms && !bad; t++) bad = rel_above(&fs, w->terms[t], y);
            for (uint32_t t = 0; t < w->nk && !bad; t++) bad = hasscale[w->kcol[t]] && scale[w->kcol[t]] != w->k[t];
            if (bad) continue;
            Reads read = {NULL, 0};
            for (uint32_t t = 0; t < w->nterms; t++) { Reads *src = &reads[w->terms[t]]; for (uint32_t u = 0; u < src->n; u++) reads_put(&read, src->it[u].key_kind, src->it[u].key, src->it[u].v); }
            if (read.n + 1 > LEAVES) { free(read.it); continue; }
            if (w->cost) reads_put(&read, 2, y, w->cost);
            double g = now[y] - w->cost - (double)(r->rows * (uint64_t)F.got[y].v.w) * W5_NS[V5_PATCH] * (double)w->nterms - more(r, reads_sum(&read), reads_sum(&reads[y]));
            if (g > .03 * r->alone[y] + 128 * r->ns && (!found || g > bg)) { free(bread.it); found = 1; bg = g; bw = q; bread = read; }
            else free(read.it);
        }
        if (!found) break;
        Way *w = &ways[bw];
        chosen[w->y] = 1;
        fs.f = (Formula *)w5_realloc(fs.f, (fs.n + 1) * sizeof *fs.f);
        Formula *f = &fs.f[fs.n++];
        f->y = w->y; f->kind = w->kind; f->n = w->nterms;
        memcpy(f->terms, w->terms, w->nterms * 4);
        f->rest = w->rest; w->rest.own = NULL;
        free(reads[w->y].it);
        reads[w->y] = bread;
        for (uint32_t t = 0; t < w->nk; t++) { scale[w->kcol[t]] = w->k[t]; hasscale[w->kcol[t]] = 1; }
    }
    for (uint32_t i = 0; i < r->ncols; i++) if (hasscale[i]) { fs.scaled[i] = 1; fs.scale_k[i] = scale[i]; fs.scale_v[i] = scaled_numbers(&F, (int32_t)i, scale[i]); }
    for (uint32_t q = 0; q < nw; q++) w5a_free(&ways[q].rest);
    free(ways); free(so.ok);
    for (uint32_t i = 0; i < r->ncols; i++) { free(reads[i].it); free(F.small[i]); if (F.isgot[i]) w5a_free(&F.got[i].v); }
    free(reads); free(scale); free(hasscale); free(chosen); free(F.small); free(F.got); free(F.isgot); free(gids); free(freec); free(now); free(ids);
    return fs;
}

/* ---- families */

typedef struct { Rel *r; W5Fam *f; Formulas *fs; int32_t *value; } Fb;
static inline int formula_of(Formulas *fs, int32_t i) { for (uint32_t t = 0; t < fs->n; t++) if (fs->f[t].y == i) return (int)t; return -1; }

static inline int32_t look_up(Fb *b, int32_t reg, int w, W5A values) {
    if (b->r->enc->opt.optimize && values.w == 2 && values.n >= 512) {      /* only bytes count: the low and the high bytes as two lists, where these are smaller */
        W5A half[2];
        double apart = 0;
        for (int k = 0; k < 2; k++) {
            half[k] = w5a_new(values.n, 1, 'u');
            vk()->pick(half[k].p, values.p + k, values.n, 2);
            apart += table_cost(b->r, half[k].p, values.n, 1);
        }
        int32_t out = -1;
        if (apart < .97 * table_cost(b->r, values.p, w5a_bytes(values), values.w) - 256 * b->r->ns) {
            const int32_t low = look_up(b, reg, w, half[0]), high = look_up(b, reg, w, half[1]);
            if (high == low + 1) out = fam_op(b->f, V5_PLANES, low, 2, 0, NULL, 2);
        }
        w5a_free(&half[0]); w5a_free(&half[1]);
        if (out >= 0) return out;
    }
    uint32_t len = (uint32_t)values.n, iw = values.w;
    uint8_t *raw = (uint8_t *)w5_alloc(8 + w5a_bytes(values));
    memcpy(raw, &iw, 4); memcpy(raw + 4, &len, 4);
    memcpy(raw + 8, values.p, w5a_bytes(values));
    W5Model *m = w5_model(b->r->enc, W5M_VALUES, raw, 8 + w5a_bytes(values));
    free(raw);
    return fam_op(b->f, V5_DICT, reg, w, 0, m, values.w);
}
static inline void give(Fb *b, int32_t i, int32_t reg) {
    b->value[i] = reg;
    W5Col *c = &b->r->cols[i];
    if (b->fs->scaled[i] && c->data.k == 'f') reg = fam_op(b->f, V5_SCALE, reg, b->fs->scale_k[i], c->data.w, NULL, c->data.w);
    fam_give(b->f, reg, (uint32_t)i);
}
/* the distinct values of a column in the form its register has */
static inline W5A values_of(Fb *b, int32_t i) {
    Rel *r = b->r;
    if (!b->fs->scaled[i]) return values_bytes(r, i);
    W5A sv = b->fs->scale_v[i];
    W5A x = w5a_new(r->found[i].nu, sv.w, sv.k);
    for (uint64_t k = 0; k < r->found[i].n; k++) memcpy(x.p + (uint64_t)r->found[i].inv[k] * sv.w, sv.p + k * sv.w, sv.w);
    return x;
}
static inline W5A pick_values(W5A v, const uint32_t *at, uint64_t n) {
    W5A o = w5a_new(n, v.w, v.k);
    for (uint64_t k = 0; k < n; k++) memcpy(o.p + k * v.w, v.p + (uint64_t)at[k] * v.w, v.w);
    return o;
}
static inline int32_t single(Fb *b, int32_t i) {
    if (b->value[i] != -1) return b->value[i];
    W5Col *c = &b->r->cols[i];
    int t = formula_of(b->fs, i);
    if (t < 0) {
        W5A leaf = b->fs->scaled[i] ? w5a_copy(b->fs->scale_v[i]) : w5a_copy(c->data);
        leaf.k = b->fs->scaled[i] ? leaf.k : 'u';
        give(b, i, (int32_t)fam_leaf(b->f, leaf));
        return b->value[i];
    }
    Formula *f = &b->fs->f[t];
    int32_t regs[LEAVES];
    for (uint32_t k = 0; k < f->n; k++) regs[k] = single(b, f->terms[k]);
    int w = b->fs->scale_v[i].w;
    int32_t rr = f->kind == 1 ? fam_op(b->f, V5_TIMES, regs[0], regs[1], (uint32_t)(w | w << 8), NULL, w) : regs[0];
    if (f->kind == 0)
        for (uint32_t k = 1; k < f->n; k++) {
            int32_t j = f->terms[k];
            rr = fam_op(b->f, V5_PATCH, rr, regs[k], (uint32_t)(w | w << 8 | ipow10(b->fs->scale_k[i] - b->fs->scale_k[j]) << 16), NULL, w);
        }
    int any = 0;
    for (uint64_t k = 0; k < f->rest.n && !any; k++) any = w5a_u(f->rest, k) != 0;
    if (any) rr = fam_op(b->f, V5_PATCH, rr, (int32_t)fam_leaf(b->f, w5a_copy(f->rest)), (uint32_t)(w | f->rest.w << 8 | 1 << 16), NULL, w);
    give(b, i, rr);
    return b->value[i];
}

/* the price of two orders of the same combinations: of the numbers, and of the lists */
typedef struct { Rel *r; const Unit *of; const Distinct *d[2]; double cost[4]; } OrderJob;
static inline void order_job(uint64_t k, void *p) {
    OrderJob *j = (OrderJob *)p;
    const Distinct *d = j->d[k / 2];
    j->cost[k] = k % 2 ? joint_lists(j->r, d, j->of->ids, j->of->n, NULL) : price_numbers(j->r, d, (double)d->nu, j->r->rows);
}
static inline W5Fam *family(Rel *r, const int32_t *ids, uint32_t nids, Unit *units, uint32_t nunits, Formulas *fs) {
    W5Fam *f = (W5Fam *)w5_zalloc(sizeof *f);
    Fb b = {r, f, fs, (int32_t *)w5_alloc((r->ncols + 1) * 4)};
    for (uint32_t k = 0; k < r->ncols; k++) b.value[k] = -1;
    for (uint32_t k = 0; k < nids; k++) if (formula_of(fs, ids[k]) >= 0) f->full = 1;
    for (uint32_t u = 0; u < nunits; u++) {
        Unit *m = &units[u];
        if (m->n == 1) {
            int32_t i = m->ids[0];
            int w = width(r, i);
            int32_t rr = (int32_t)fam_leaf(f, numbers_as(r, i, w));
            if (dense(r, i) && !fs->scaled[i]) give(&b, i, rr);
            else { W5A v = values_of(&b, i); give(&b, i, look_up(&b, rr, w, v)); w5a_free(&v); }
            continue;
        }
        Distinct d = m->d;
        if (may_sort(r, m->ids, m->n, (double)d.nu)) {
            Distinct s = joint_by_value(&d);
            OrderJob o = {r, m, {&d, &s}, {0}};
            w5_map(r->opt.threads, 4, order_job, &o);
            const double a = o.cost[0] + o.cost[1], v = o.cost[2] + o.cost[3];
            if (v < a) { distinct_free(&d); d = s; } else distinct_free(&s);
        }
        int w = w5_digits(d.nu - 1, 4);
        W5A inv = w5a_new(d.n, w, 'u');
        vk()->resize(inv.p, (unsigned)w, (const uint8_t *)d.inv, d.n, 4);
        int32_t rr = (int32_t)fam_leaf(f, inv);
        uint32_t **at = (uint32_t **)w5_alloc(m->n * sizeof *at);
        uint64_t *t = (uint64_t *)w5_alloc(d.nu * 8 + 8);
        memcpy(t, d.u, d.nu * 8);
        for (int k = (int)m->n - 1; k >= 0; k--) {
            uint64_t len = r->found[m->ids[k]].nu;
            at[k] = (uint32_t *)w5_alloc(d.nu * 4 + 4);
            for (uint64_t q = 0; q < d.nu; q++) { at[k][q] = (uint32_t)(t[q] % len); t[q] /= len; }
        }
        free(t);
        for (uint32_t k = 0; k < m->n; k++) {
            int32_t i = m->ids[k];
            W5A v = values_of(&b, i), pv = pick_values(v, at[k], d.nu);
            give(&b, i, look_up(&b, rr, w, pv));
            w5a_free(&v); w5a_free(&pv);
        }
        for (uint32_t k = 0; k < m->n; k++) free(at[k]);
        free(at);
        distinct_free(&d);
    }
    for (uint32_t k = 0; k < nids; k++) single(&b, ids[k]);
    free(b.value);
    return f;
}

/* With `optimize` the steps go deeper than the quick prices above can tell. So what joint would save is computed once more with these steps, on many rows: of(k) = the numbers of set k, or a column alone */
typedef struct { Rel *r; const Unit *set; int32_t col; const uint64_t *pick; uint64_t npick; double cost; } Deep;
static inline double deep_price(const Deep *j, W5A x) {
    Rel *r = j->r;
    W5A part = take_rows(x, j->pick, j->npick);
    W5Search *s = w5_search(&r->enc->plans, &r->enc->opt, NULL, 0, 0);
    W5Way w[40];
    w5_all(s, part, r->enc->opt.depth, 0, 1, w, 40);
    w5_search_free(s);
    const double v = w[0].cost * (double)r->rows / (double)part.n;
    w5a_free(&part);
    return v;
}
static inline void deep_job(uint64_t k, void *p) {
    Deep *j = &((Deep *)p)[k];
    Rel *r = j->r;
    if (j->set) {
        Unit u = *j->set;
        fewest_first(r, u.ids, u.n);
        Distinct d = joint(r, u.ids, u.n, NULL, 0);
        W5A x = w5a_new(d.n, w5_digits(d.nu - 1, 4), 'u');
        vk()->resize(x.p, x.w, (const uint8_t *)d.inv, d.n, 4);
        j->cost = deep_price(j, x) + joint_lists(r, &d, u.ids, u.n, NULL);
        w5a_free(&x);
        distinct_free(&d);
        return;
    }
    const int32_t i = j->col;
    j->cost = deep_price(j, r->cols[i].data);
    if (r->cols[i].data.w == 1 || dense(r, i)) return;
    W5A x = numbers_as(r, i, width(r, i)), v = values_bytes(r, i);
    const double c = deep_price(j, x) + table_cost(r, v.p, w5a_bytes(v), v.w);
    if (c < j->cost) j->cost = c;
    w5a_free(&x); w5a_free(&v);
}
/* sets that columns alone beat come apart */
static inline void look_deeper(Rel *r, Unit *sets, uint32_t n) {
    uint32_t nj = 0;
    for (uint32_t k = 0; k < n; k++) if (sets[k].n > 1) nj += 1 + sets[k].n;
    if (!nj || w5_late(&r->enc->opt)) return;
    Deep *j = (Deep *)w5_zalloc(nj * sizeof *j);
    uint64_t np = 0, *pick = blocks(r->rows, 1u << 17, &np);
    nj = 0;
    for (uint32_t k = 0; k < n; k++) {
        if (sets[k].n < 2) continue;
        j[nj].set = &sets[k]; nj++;
        for (uint32_t t = 0; t < sets[k].n; t++) j[nj++].col = sets[k].ids[t];
    }
    for (uint32_t k = 0; k < nj; k++) { j[k].r = r; j[k].pick = pick; j[k].npick = np; }
    w5_map(r->opt.threads, nj, deep_job, j);
    nj = 0;
    for (uint32_t k = 0; k < n; k++) {
        if (sets[k].n < 2) continue;
        const double one = j[nj++].cost;
        double all = 0;
        for (uint32_t t = 0; t < sets[k].n; t++) all += j[nj++].cost;
        if (all < one) sets[k].n = 1;
    }
    free(pick); free(j);
}

/* the combinations of all rows. The sample may have promised too few: then the columns stay alone */
typedef struct { Rel *r; Unit *sets; } JoinedJob;
static inline void joined_job(uint64_t k, void *p) {
    JoinedJob *j = (JoinedJob *)p;
    Unit *u = &j->sets[k];
    memset(&u->d, 0, sizeof u->d);
    if (u->n < 2) return;
    fewest_first(j->r, u->ids, u->n);
    u->d = joint(j->r, u->ids, u->n, NULL, 0);
    if (u->d.nu > JOINT || u->d.nu * 2 >= j->r->rows) { distinct_free(&u->d); u->n = 1; }
}

static inline W5Set *rel_groups(Rel *r, uint32_t *nout) {
    W5Col *cols = r->cols;
    W5Set *out = NULL;
    uint32_t no = 0;
    r->found = (Distinct *)w5_zalloc((r->ncols + 1) * sizeof *r->found);
    r->has = (uint8_t *)w5_zalloc(r->ncols + 1);
    r->plain = (double *)w5_zalloc((r->ncols + 1) * 8);
    r->coded = (double *)w5_zalloc((r->ncols + 1) * 8);
    r->alone = (double *)w5_zalloc((r->ncols + 1) * 8);
    r->told = (double *)w5_zalloc((r->ncols + 1) * 24);
    w5_map(r->opt.threads, r->nids, numbers_job, r);
    const EncSame *given = r->enc->same && !r->enc->lead ? r->enc->same : NULL;
    if (!given) { w5_map(r->opt.threads, r->nids, plain_job, r); w5_map(r->opt.threads, r->nids, coded_job, r); }
    for (uint32_t t = 0; given && t < given->nrel; t++) for (uint32_t k = 0; k < r->nids; k++) if (given->rel[t].kind < 2 && given->rel[t].y == r->ids[k]) plain_job(k, r);      /* is the formula still worth it? */
    Reads *needs = (Reads *)w5_zalloc((r->ncols + 1) * sizeof *needs);      /* which stored arrays a column is read from */
    uint8_t *out_f = (uint8_t *)w5_zalloc(r->ncols + 1);                    /* a formula gives this column */
    for (uint32_t k = 0; k < r->nids; k++) {
        int32_t i = r->ids[k];
        r->alone[i] = !given && r->has[i] && cols[i].data.w > 1 ? (r->plain[i] < r->coded[i] ? r->plain[i] : r->coded[i]) : r->plain[i];
        reads_put(&needs[i], 0, i, r->alone[i]);
    }
    Formulas fs = formulas(r, needs);
    for (uint32_t t = 0; t < fs.n; t++) out_f[fs.f[t].y] = 1;
    int32_t *roots = (int32_t *)w5_alloc(r->nids * 4 + 4), *few = (int32_t *)w5_alloc(r->nids * 4 + 4);
    uint32_t nroots = 0, nfew = 0;
    for (uint32_t k = 0; k < r->nids; k++) { int32_t i = r->ids[k]; if (!out_f[i]) roots[nroots++] = i; }
    for (uint32_t k = 0; k < nroots; k++) if (r->has[roots[k]] && r->found[roots[k]].nu <= JOINT) few[nfew++] = roots[k];
    uint32_t nsets = 0;
    Unit *sets;
    if (given) {
        sets = (Unit *)w5_alloc((given->nrel + 1ull) * sizeof *sets);
        for (uint32_t t = 0; t < given->nrel; t++) {
            Unit *u = &sets[nsets]; u->n = 0;
            for (uint32_t q = 0; given->rel[t].kind == 2 && given->rel[t].n > 1 && q < given->rel[t].n; q++) for (uint32_t k = 0; k < nfew; k++) if (few[k] == given->rel[t].ids[q]) u->ids[u->n++] = few[k];
            nsets += u->n > 1;
        }
    } else if (nfew > 1 && !(W5_WITHOUT & W5_NO_JOINT)) sets = rel_together(r, few, nfew, &nsets);
    else { sets = (Unit *)w5_alloc((nfew + 1) * sizeof *sets); for (uint32_t k = 0; k < nfew; k++) { sets[k].n = 1; sets[k].ids[0] = few[k]; } nsets = nfew; }
    if (r->enc->opt.optimize) look_deeper(r, sets, nsets);
    JoinedJob joined_of = {r, sets};
    w5_map(r->opt.threads, nsets, joined_job, &joined_of);
    int fits = 1;
    for (uint32_t k = 0; given && k < nsets; k++) fits &= sets[k].n > 1;
    if (!fits) {                                                     /* columns that stood together in the first blob do not here: this one looks for itself */
        for (uint32_t k = 0; k < nsets; k++) distinct_free(&sets[k].d);
        free(sets); nsets = 0; given = NULL;
        w5_map(r->opt.threads, r->nids, plain_job, r); w5_map(r->opt.threads, r->nids, coded_job, r);
        for (uint32_t k = 0; k < r->nids; k++) { const int32_t i = r->ids[k]; r->alone[i] = r->has[i] && cols[i].data.w > 1 && r->coded[i] < r->plain[i] ? r->coded[i] : r->plain[i]; }
        sets = nfew > 1 && !(W5_WITHOUT & W5_NO_JOINT) ? rel_together(r, few, nfew, &nsets) : (Unit *)w5_zalloc(sizeof *sets);
        joined_of.sets = sets;
        w5_map(r->opt.threads, nsets, joined_job, &joined_of);
    }
    Unit *units = (Unit *)w5_alloc((nsets + nroots + 1) * sizeof *units);
    uint32_t nu = 0;
    uint8_t *taken = (uint8_t *)w5_zalloc(r->ncols + 1);
    for (uint32_t k = 0; k < nsets; k++) if (sets[k].n > 1) { units[nu++] = sets[k]; for (uint32_t t = 0; t < sets[k].n; t++) taken[sets[k].ids[t]] = 1; }
    for (uint32_t k = 0; k < nroots; k++) {
        int32_t i = roots[k];
        int listed = !given && r->coded[i] < .98 * r->plain[i];
        for (uint32_t t = 0; given && t < given->nrel; t++) listed |= given->rel[t].kind == 2 && given->rel[t].n == 1 && given->rel[t].ids[0] == i;
        if (!taken[i] && r->has[i] && listed && cols[i].data.w > 1 && !dense(r, i)) { units[nu].n = 1; units[nu].ids[0] = i; nu++; }
    }
    if (r->enc->same && r->enc->lead) {
        for (uint32_t t = 0; t < fs.n; t++) same_put(r->enc, fs.f[t].kind, fs.f[t].y, fs.f[t].terms, fs.f[t].n);
        for (uint32_t u = 0; u < nu; u++) same_put(r->enc, 2, -1, units[u].ids, units[u].n);
    }
    /* what hangs together is one family */
    int32_t *home = (int32_t *)w5_alloc((r->ncols + 1) * 4);
    for (uint32_t k = 0; k < r->ncols; k++) home[k] = (int32_t)k;
#define FIND(x) uf_find(home, (x))
    for (uint32_t u = 0; u < nu; u++) for (uint32_t t = 1; t < units[u].n; t++) home[FIND(units[u].ids[t])] = FIND(units[u].ids[0]);
    for (uint32_t t = 0; t < fs.n; t++) for (uint32_t k = 0; k < fs.f[t].n; k++) home[FIND(fs.f[t].terms[k])] = FIND(fs.f[t].y);
    /* members in the order of their first column */
    int32_t *rootof = (int32_t *)w5_alloc(r->nids * 4 + 4), *rootorder = (int32_t *)w5_alloc(r->nids * 4 + 4);
    uint32_t nro = 0, *place = (uint32_t *)w5_zalloc((r->ncols + 1) * 4), *size = (uint32_t *)w5_zalloc((r->nids + 1) * 4);      /* place: of a family in rootorder, + 1 */
    for (uint32_t k = 0; k < r->nids; k++) {
        int32_t h = FIND(r->ids[k]);
        rootof[k] = h;
        if (!place[h]) { rootorder[nro++] = h; place[h] = nro; }
        size[place[h] - 1]++;
    }
    int32_t **members = (int32_t **)w5_alloc((nro + 1) * sizeof *members);
    uint32_t *many = (uint32_t *)w5_zalloc((nro + 1) * 4), *mhead = (uint32_t *)w5_zalloc((nro + 1) * 4), *mnext = (uint32_t *)w5_alloc((nu + 1) * 4);      /* the units of every family as a list, in their order; + 1, 0: the end */
    for (uint32_t g = 0; g < nro; g++) members[g] = (int32_t *)w5_alloc(size[g] * 4 + 4);
    for (uint32_t k = 0; k < r->nids; k++) { const uint32_t g = place[rootof[k]] - 1; members[g][many[g]++] = r->ids[k]; }
    for (uint32_t u = nu; u-- > 0;) { const uint32_t g = place[FIND(units[u].ids[0])] - 1; mnext[u] = mhead[g]; mhead[g] = u + 1; }
#undef FIND
    for (uint32_t g = 0; g < nro; g++) {
        int32_t *mem = members[g];
        const uint32_t nm = many[g];
        uint32_t nmine = 0;
        for (uint32_t u = mhead[g]; u; u = mnext[u - 1]) nmine++;
        Unit *mine = (Unit *)w5_alloc((nmine + 1) * sizeof *mine);
        nmine = 0;
        for (uint32_t u = mhead[g]; u; u = mnext[u - 1]) mine[nmine++] = units[u - 1];
        if (nm == 1 && !nmine) {
            out = (W5Set *)w5_realloc(out, (no + 1) * sizeof *out);
            out[no].ids = mem; out[no].nids = 1; out[no].fam = NULL; no++;
            free(mine);
            continue;
        }
        W5Fam *f = family(r, mem, nm, mine, nmine, &fs);
        free(mine);
        int fits;                                                    /* a program has 250 steps: hundreds of columns that hang on one are more than that */
        { W5Asm *s = w5_fam_plain(f, 0, 1, &r->opt, 1.0); fits = w5fits(s); w5asm_free(s); }
        if (fits && holds(f, cols, mem, nm)) {
            out = (W5Set *)w5_realloc(out, (no + 1) * sizeof *out);
            out[no].ids = mem; out[no].nids = nm; out[no].fam = f; no++;
        } else {
            if (fits) fputs("vcol writer: related columns did not give back their values and are stored one by one; please report this\n", stderr);
            w5_fam_free(f); free(f);
            for (uint32_t k = 0; k < nm; k++) {
                out = (W5Set *)w5_realloc(out, (no + 1) * sizeof *out);
                out[no].ids = (int32_t *)w5_alloc(4); out[no].ids[0] = mem[k]; out[no].nids = 1; out[no].fam = NULL; no++;
            }
            free(mem);
        }
    }
    free(place); free(size); free(members); free(many); free(mhead); free(mnext);
    /* free */
    for (uint32_t i = 0; i < r->ncols; i++) {
        distinct_free(&r->found[i]);
        free(needs[i].it);
        if (fs.scaled[i]) w5a_free(&fs.scale_v[i]);
    }
    for (uint32_t t = 0; t < fs.n; t++) w5a_free(&fs.f[t].rest);
    free(fs.f); free(fs.scale_k); free(fs.scaled); free(fs.scale_v);
    free(r->found); free(r->has); free(r->plain); free(r->coded); free(r->alone); free(r->told);
    free(out_f); free(needs); free(roots); free(few); free(sets); free(units); free(taken); free(home); free(rootof); free(rootorder);
    *nout = no;
    return out;
}

/* the columns of every partition -> sets, by the first column */
W5Set *w5_related(W5Enc *e, uint32_t *nsets) {
    W5Set *out = NULL;
    uint32_t no = 0;
    uint64_t *small = (uint64_t *)w5_zalloc((e->nspaces + 1) * 8);
    for (uint32_t i = 0; i < e->ncols; i++) if (e->cols[i].has_data && !e->cols[i].ndims) small[e->cols[i].space]++;
    uint8_t *taken = (uint8_t *)w5_zalloc(e->ncols + 1);
    int32_t **by = (int32_t **)w5_zalloc((e->nspaces + 1) * sizeof *by);
    uint32_t *nby = (uint32_t *)w5_zalloc((e->nspaces + 1) * 4), *sorder = (uint32_t *)w5_alloc((e->nspaces + 1) * 4), ns = 0;
    for (uint32_t i = 0; i < e->ncols; i++) {
        W5Col *c = &e->cols[i];
        if (!c->has_data || !c->rows || taken[i]) continue;
        if (c->beside >= 0) {
            taken[c->beside] = 1;
            out = (W5Set *)w5_realloc(out, (no + 1) * sizeof *out);
            out[no].ids = (int32_t *)w5_alloc(8); out[no].ids[0] = (int32_t)i; out[no].ids[1] = c->beside; out[no].nids = 2; out[no].fam = NULL; no++;
        } else if (!c->plain && same_look(e, i) && !c->ndims && c->rows >= 2048 && e->opt.level >= 2 && !c->quality && c->role != 2 && c->role != 3 && (c->data.k == 'i' || c->data.k == 'u' || c->data.k == 'f') &&
                   (c->data.w > 1 || small[c->space] > 1)) {
            if (!nby[c->space]) sorder[ns++] = c->space;
            by[c->space] = (int32_t *)w5_realloc(by[c->space], (nby[c->space] + 1) * 4);
            by[c->space][nby[c->space]++] = (int32_t)i;
        } else {
            out = (W5Set *)w5_realloc(out, (no + 1) * sizeof *out);
            out[no].ids = (int32_t *)w5_alloc(4); out[no].ids[0] = (int32_t)i; out[no].nids = 1; out[no].fam = NULL; no++;
        }
    }
    uint32_t top = 0;
    for (uint32_t i = 0; i < e->ncols; i++) top += e->cols[i].parent == W5_NONE;
    double fetch = e->opt.optimize ? 0.0 : 1.0 / (double)(top > 1 ? top : 1);
    for (uint32_t s = 0; s < ns; s++) {
        uint32_t sp = sorder[s];
        int32_t *ids = by[sp];
        uint32_t n = nby[sp];
        if (n > 1 || e->cols[ids[0]].data.w > 1) {
            Rel r;
            memset(&r, 0, sizeof r);
            r.enc = e; r.cols = e->cols; r.ids = ids; r.nids = n; r.rows = e->spaces[sp].rows; r.fetch = fetch; r.ncols = e->ncols;
            r.opt = e->opt;
            r.opt.level = r.opt.level < 3 ? r.opt.level : 3;
            r.opt.depth = 1; r.opt.optimize = 0; r.opt.sample = 1u << 14;
            r.ns = r.opt.ns_byte;
            r.pick = blocks(r.rows, r.opt.optimize ? (1u << 15) : (1u << 14), &r.npick);
            uint32_t got = 0;
            W5Set *g = rel_groups(&r, &got);
            free(r.pick);
            out = (W5Set *)w5_realloc(out, (no + got + 1) * sizeof *out);
            memcpy(out + no, g, got * sizeof *g);
            no += got;
            free(g);
        } else {
            out = (W5Set *)w5_realloc(out, (no + 1) * sizeof *out);
            out[no].ids = (int32_t *)w5_alloc(n * 4); memcpy(out[no].ids, ids, n * 4); out[no].nids = n; out[no].fam = NULL; no++;
        }
        free(ids);
    }
    /* sorted by the first column, stable */
    for (uint32_t a = 1; a < no; a++) { W5Set t = out[a]; uint32_t b = a; while (b > 0 && out[b - 1].ids[0] > t.ids[0]) { out[b] = out[b - 1]; b--; } out[b] = t; }
    free(small); free(taken); free(by); free(nby); free(sorder);
    *nsets = no;
    return out;
}
#undef MOST_IDS
#undef JOINT
#undef LEAVES
#undef REG
#undef FIND
