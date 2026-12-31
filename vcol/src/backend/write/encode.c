/* write/encode.c: the encoder: stored columns to partition blocks, programs and models. Part of vcol.c, which includes it. */

/* The version 5 encoder: stored columns -> partition blocks, programs and models (SPEC.md 19.8). Every chunk is a few streams and a program; the candidate
 * programs of a chunk are priced as stored bytes / read speed + decode time and the cheapest is kept. The plans are searched on samples of a few chunks, then
 * tried on every chunk. Codecs with loss are in w5loss.c, related columns in w5rel.c, the file in w5file.c. */

#define LONG 28

int w5_lossy(W5Enc *e, W5Col *c, W5A data, const W5Cut *cuts, uint64_t ncuts, double share, W5Asm **out);       /* w5loss.c */

/* ================================================================================================ models */

W5Model *w5_model_new(uint32_t kind, const uint8_t *raw, uint64_t len, int32_t no) {
    W5Model *m = (W5Model *)w5_zalloc(sizeof *m);
    m->kind = kind; m->no = no; m->len = len; m->z19len = -1;
    m->raw = (uint8_t *)w5_alloc(len);
    if (len) memcpy(m->raw, raw, len);
    pthread_mutex_init(&m->lock, NULL);
    return m;
}
void w5_model_free(W5Model *m) {
    if (!m) return;
    if (m->words) v5_words_close((V5Splitter *)m->words);
    free(m->raw); free(m->z19);
    pthread_mutex_destroy(&m->lock);
    free(m);
}
static inline int64_t zlen(const uint8_t *p, uint64_t n, int level, const uint8_t *d, uint64_t dl) {
    uint64_t cap = n + n / 128 + 1024;
    uint8_t *z = (uint8_t *)w5_alloc(cap);
    int64_t k = v5_zstd(z, cap, p, n, level, d, dl);
    free(z);
    if (k < 0) { fputs("vcol writer: compression failed\n", stderr); abort(); }
    return k;
}
static inline void small_make(W5Model *m) {
    VCOL_LOCK(&m->lock, "model");
    if (m->z19len < 0) {
        uint64_t cap = m->len + m->len / 128 + 1024;
        m->z19 = (uint8_t *)w5_alloc(cap);
        m->z19len = v5_zstd(m->z19, cap, m->raw, m->len, m->level ? m->level : 19, NULL, 0);
        if (m->z19len < 0) { fputs("vcol writer: compression failed\n", stderr); abort(); }
    }
    VCOL_UNLOCK(&m->lock);
}
uint64_t w5_small(W5Model *m) { small_make(m); return (uint64_t)m->z19len; }
const uint8_t *w5_small_bytes(W5Model *m) { small_make(m); return m->z19; }

#ifndef SAME_LEVEL
#define SAME_LEVEL 7                                                 /* zstd level of the lists and dictionaries of a small blob (table/parts.c). They are few bytes of it, and 19 took most of the time */
#endif
W5Model *w5_model(W5Enc *e, uint32_t kind, const uint8_t *raw, uint64_t len) {
    VCOL_LOCK(&e->mlock, "models");
    for (uint32_t k = 0; k < e->nmodels; k++) {
        W5Model *m = e->models[k];
        if (m->kind == kind && m->len == len && !memcmp(m->raw, raw, len)) { VCOL_UNLOCK(&e->mlock); return m; }
    }
    if (e->nmodels == e->capmodels) { e->capmodels = e->capmodels * 2 + 8; e->models = (W5Model **)w5_realloc(e->models, e->capmodels * sizeof *e->models); }
    W5Model *m = w5_model_new(kind, raw, len, (int32_t)e->nmodels);
    if (e->same) m->level = SAME_LEVEL;
    e->models[e->nmodels++] = m;
    VCOL_UNLOCK(&e->mlock);
    return m;
}

W5Col *w5_col(W5Enc *e, int32_t i) { return i >= 0 ? &e->cols[i] : e->other[~i]; }

static inline int64_t prod_shape(const W5Col *c) { int64_t p = 1; for (uint32_t k = 0; k < c->nshape; k++) p *= c->shape[k]; return p; }
static inline uint64_t width_of(const W5Col *c) { int64_t w = (int64_t)c->data.w * prod_shape(c); return w > 1 ? (uint64_t)w : 1; }
static inline uint64_t row_items(const W5Col *c) { uint64_t p = 1; for (uint32_t k = 0; k < c->ndims; k++) p *= c->dims[k]; return p; }
/* rows [a, b) of a column's data */
static inline W5A rows_of_col(const W5Col *c, uint64_t a, uint64_t b) { uint64_t r = row_items(c); return w5a(c->data.p + a * r * c->data.w, (b - a) * r, c->data.w, c->data.k); }

/* ================================================================================================ the encoder */

W5Enc *w5_enc_new(W5Col *cols, uint32_t ncols, W5Space *spaces, uint32_t nspaces, const W5Opt *o, int levels, uint64_t partition_rows) {
    W5Enc *e = (W5Enc *)w5_zalloc(sizeof *e);
    e->cols = cols; e->ncols = ncols; e->spaces = spaces; e->nspaces = nspaces;
    e->opt = *o; e->fast = *o;
    e->fast_is_opt = o->level <= 6;
    if (!e->fast_is_opt) e->fast.level = 6;
    e->simple = e->fast; e->simple.optimize = 0;
    e->levels = levels; e->partition_rows = partition_rows;
    pthread_mutex_init(&e->mlock, NULL);
    w5_plans_init(&e->plans);
    e->sure = (uint8_t *)w5_zalloc(ncols + 1);
    e->other = (W5Col **)w5_zalloc((ncols + 1) * sizeof *e->other);
    for (uint32_t i = 0; i < ncols; i++) {
        W5Col *c = &cols[i];
        c->rows = spaces[c->space].rows;
        c->model = NULL;
        c->stages = 1;
        c->channels = (c->dtype == 0xE1 && c->nshape == 3) || (c->dtype == 0xE2 && c->nshape == 4) || (c->dtype == 0xE3 && c->nshape >= 1);
    }
    return e;
}
void w5_enc_free(W5Enc *e) {
    if (!e) return;
    for (uint32_t k = 0; k < e->nmodels; k++) w5_model_free(e->models[k]);
    free(e->models);
    for (uint32_t k = 0; k < e->nparts; k++) {
        W5Part *p = &e->parts[k];
        free(p->cols);
        for (uint32_t j = 0; j < p->nprogs; j++) free(p->progs[j]);
        free(p->progs); free(p->proglen);
        w5buf_free(&p->body);
    }
    free(e->parts);
    for (uint32_t i = 0; i < e->ncols; i++) free(e->other[i]);
    free(e->other);
    free(e->sure);
    w5_plans_free(&e->plans);
    pthread_mutex_destroy(&e->mlock);
    free(e);
}

/* ================================================================================================ models that a whole column shares */

typedef struct { int has; uint32_t kind; uint8_t *raw; uint64_t len; double size; } Trained;

static Trained train_sizes(W5Enc *e, W5Col *c, const W5Cut *cuts, uint64_t ncuts);

/* stored bytes of some chunks, with a dictionary or without: every chunk by itself, so the sum is the same with any number of threads */
typedef struct { const uint8_t *p; const W5Cut *some; int level; const uint8_t *d; uint64_t dn; uint64_t *z; } SomeLen;
static void some_len(uint64_t k, void *ctx) {
    SomeLen *j = (SomeLen *)ctx;
    const uint64_t n = j->some[k].b - j->some[k].a, z = (uint64_t)zlen(j->p + j->some[k].a, n, j->level, j->d, j->dn);
    j->z[k] = n < z ? n : z;
}
static uint64_t some_sum(const W5Opt *o, const uint8_t *p, const W5Cut *some, uint64_t n, const uint8_t *d, uint64_t dn) {
    SomeLen j = {p, some, o->level, d, dn, (uint64_t *)w5_alloc((n + 1) * 8)};
    uint64_t sum = 0;
    w5_map(threads_for(o->threads), n, some_len, &j);
    for (uint64_t k = 0; k < n; k++) sum += j.z[k];
    free(j.z);
    return sum;
}
static inline Trained train(W5Enc *e, W5Col *c, const W5Cut *cuts, uint64_t ncuts) {
    Trained t = {0, 0, NULL, 0, 0};
    const W5Opt *o = &e->opt;
    if (c->plain) return t;
    if ((c->dtype == 0xE1 || c->dtype == 0xE2 || c->dtype == 0xE3 || c->dtype == 0xE5) && o->optimize && o->level >= 0 && !c->quality && (c->data.k == 'i' || c->data.k == 'u') &&
        c->data.w <= 2 && w5a_bytes(c->data) >= 1u << 14)
        return train_sizes(e, c, cuts, ncuts);
    if (o->level < 0 || c->data.w != 1 || c->ndims != 0 || c->quality || c->rows < 1u << 15) return t;
    uint64_t many = ncuts / 4 < 6 ? 6 : ncuts / 4 < 24 ? ncuts / 4 : 24;      /* a look at a part: for a small image 24 would be all of it, and the look would take longer than the work */
    uint64_t step = ncuts / many > 1 ? ncuts / many : 1, nsome = (ncuts + step - 1) / step;
    W5Cut *some = (W5Cut *)w5_alloc(nsome * sizeof *some);
    for (uint64_t k = 0; k < nsome; k++) some[k] = cuts[k * step];
    double parts = (double)ncuts / (double)nsome;
    const uint64_t sum = some_sum(o, c->data.p, some, nsome, NULL, 0);
    double now = (double)sum * parts;
    t.size = now;
    if (c->rows < 1u << 17) { free(some); return t; }
    if (!o->optimize) {                                          /* when even the text just before a chunk does not help, no dictionary will */
        uint64_t with = 0, without = 0;
        for (uint64_t k = 1; k < nsome && k < 4; k++) {
            uint64_t an = some[k - 1].b - some[k - 1].a, before = an < 1u << 15 ? an : 1u << 15;
            with += (uint64_t)zlen(c->data.p + some[k].a, some[k].b - some[k].a, o->level, c->data.p + some[k - 1].b - before, before);
        }
        for (uint64_t k = 1; k < nsome && k < 4; k++) without += (uint64_t)zlen(c->data.p + some[k].a, some[k].b - some[k].a, o->level, NULL, 0);
        if ((double)with > .985 * (double)without) { free(some); return t; }
    }
    /* candidates: (kind, raw, size) */
    uint32_t kinds[2]; uint8_t *raws[2]; uint64_t lens[2]; double sizes[2]; int nf = 0;
    uint64_t npieces = 0;
    for (uint64_t k = 0; k < nsome; k++) npieces += (some[k].b - some[k].a + 4095) / 4096;
    if (npieces >= 16) {
        uint64_t *psz = (uint64_t *)w5_alloc(npieces * 8), tot = 0, j = 0;
        for (uint64_t k = 0; k < nsome; k++) for (uint64_t a = some[k].a; a < some[k].b; a += 4096) { uint64_t n = some[k].b - a < 4096 ? some[k].b - a : 4096; psz[j++] = n; tot += n; }
        uint8_t *all = (uint8_t *)w5_alloc(tot), *at = all;
        for (uint64_t k = 0; k < nsome; k++) { memcpy(at, c->data.p + some[k].a, some[k].b - some[k].a); at += some[k].b - some[k].a; }
        uint8_t *d = (uint8_t *)w5_alloc(1u << 15);
        int64_t dn = v5_train(d, 1u << 15, all, psz, (uint32_t)npieces);
        free(all); free(psz);
        if (dn > 0) {
            const uint64_t s2 = some_sum(o, c->data.p, some, nsome, d, (uint64_t)dn);
            kinds[nf] = W5M_ZDICT; raws[nf] = d; lens[nf] = (uint64_t)dn; sizes[nf] = (double)s2 * parts; nf++;
        } else free(d);
    }
    if (o->optimize) {
        uint32_t *counts = (uint32_t *)w5_zalloc(65536 * 4);
        for (uint64_t k = 0; k < ncuts; k++) v5_markov_table(c->data.p + cuts[k].a, cuts[k].b - cuts[k].a, counts);
        uint8_t *tab = (uint8_t *)w5_zalloc(131072);
        v5_markov_norm(counts, tab);
        free(counts);
        uint64_t s2 = 0; int all = 1;
        for (uint64_t k = 0; k < nsome && all; k++) {
            uint64_t n = some[k].b - some[k].a, cap = 2 * n + 2048;
            uint8_t *z = (uint8_t *)w5_alloc(cap);
            int64_t got = v5_markov(z, cap, c->data.p + some[k].a, n, tab);
            free(z);
            if (got <= 0) all = 0; else s2 += (uint64_t)got;
        }
        if (all) { kinds[nf] = W5M_MARKOV; raws[nf] = tab; lens[nf] = 131072; sizes[nf] = (double)s2 * parts; nf++; }
        else free(tab);
    }
    free(some);
    int pick = -1; double pk = 0;
    for (int k = 0; k < nf; k++) {                                /* sorted by size + model at level 19, the first */
        double v = sizes[k] + (double)zlen(raws[k], lens[k], 19, NULL, 0);
        if (pick < 0 || v < pk) { pick = k; pk = v; }
    }
    if (pick >= 0) {
        double size = sizes[pick] + 1.1 * (double)zlen(raws[pick], lens[pick], 19, NULL, 0) + 256;
        if (size < .99 * now) {
            t.has = 1; t.kind = kinds[pick]; t.raw = raws[pick]; t.len = lens[pick]; t.size = size;
            for (int k = 0; k < nf; k++) if (k != pick) free(raws[k]);
            return t;
        }
    }
    for (int k = 0; k < nf; k++) free(raws[k]);
    return t;
}

/* pictures, film and sound: the best way to guess, and one table of chances for all chunks. The way is kept in c->recipe */
static inline int coded_stream(W5Name way, int k) { return k == 0 || (k == 1 && way.id != P_FILTER); }
static inline Trained train_sizes(W5Enc *e, W5Col *c, const W5Cut *cuts, uint64_t ncuts) {
    Trained t = {0, 0, NULL, 0, 0};
    const W5Opt *o = &e->opt;
    uint32_t ns = c->nshape;
    int64_t near = c->channels ? c->shape[ns - 1] : 1;
    int64_t line = 1;
    if (c->dtype == 0xE2 && ns > 2) for (uint32_t k = 2; k < ns; k++) line *= c->shape[k];
    else if (c->dtype == 0xE1) for (uint32_t k = 1; k < ns; k++) line *= c->shape[k];
    else line = ns ? c->shape[ns - 1] : 1;
    W5Name ways[8]; int nw = 0;
    uint8_t head[16] = {0};
    if (c->dtype == 0xE3) {
        if (c->data.k != 'i' || c->data.w != 2 || near > 15) return t;
        ways[nw++] = w5_name(P_PREDICT, 1, (int)near, (int)near);
        ways[nw++] = w5_name(P_FILTER, 8, 0, 0); ways[nw++] = w5_name(P_FILTER, 16, 0, 0); ways[nw++] = w5_name(P_FILTER, 32, 0, 0);
        head[0] = 2; head[1] = 2; head[2] = (uint8_t)near;
    } else if (near < 16 && near < line && line < 1 << 24) {
        ways[nw++] = w5_name(P_PREDICT, 4, (int)near, (int)line);
        head[0] = 1; head[1] = c->data.w; head[2] = (uint8_t)near;
        uint32_t l32 = (uint32_t)line; memcpy(head + 4, &l32, 4);
        if (c->dtype == 0xE2 && ns > 2) { ways[nw++] = w5_name(P_FRAMES, 0, 0, 0); ways[nw++] = w5_name(P_MOTION, 16, 0, 0); ways[nw++] = w5_name(P_MOTION, 8, 0, 0); }
        if (c->channels && (near == 3 || near == 4)) {          /* ("green", way) for every way, then the first way alone */
            W5Name all[8]; int na = 0;
            for (int k = 0; k < nw; k++) { W5Name x = ways[k]; x.in = x.id; x.id = P_GREEN; all[na++] = x; }
            all[na++] = ways[0];
            memcpy(ways, all, na * sizeof *ways); nw = na;
        }
    } else return t;
    W5Env env = {o, &e->plans, c, 1, 0};
    uint64_t step = ncuts / 6 > 1 ? ncuts / 6 : 1, nsome = (ncuts + step - 1) / step;
    double best_size = -1; int best_way = -1, best_many = 0, best_every = 0; uint8_t *best_raw = NULL; uint64_t best_len = 0;
    for (int wi = 0; wi < nw; wi++) {
        W5Name way = ways[wi];
        /* the streams of every sample chunk */
        W5Step *st = (W5Step *)w5_zalloc(nsome * sizeof *st);
        int okall = 1;
        for (uint64_t q = 0; q < nsome && okall; q++) {
            W5Env ev = env;
            W5A x = rows_of_col(c, cuts[q * step].a, cuts[q * step].b);
            x.k = c->data.k;
            if (!w5_step(&ev, way, x, 1, &st[q])) okall = 0;
        }
        if (!okall) { for (uint64_t q = 0; q < nsome; q++) w5_step_free(&st[q]); free(st); continue; }
        uint32_t *counts = (uint32_t *)w5_zalloc(65536 * 4);
        for (uint64_t q = 0; q < nsome; q++) for (int k = 0; k < st[q].nsub; k++) if (coded_stream(way, k)) v5_sizes_count(st[q].sub[k].p, st[q].sub[k].n, head, counts);
        uint8_t *raw = (uint8_t *)w5_alloc(16 + 1024 + 4096);
        int64_t rn = v5_sizes_model(counts, head, (double)ncuts / (double)nsome, raw);
        free(counts);
        if (rn < 0) { fputs("vcol writer: counting failed\n", stderr); abort(); }
        uint64_t size = 0; int every = 0, many = 1;
        for (uint64_t q = 0; q < nsome; q++) {
            if (st[q].nsub > every) every = st[q].nsub;
            if (st[q].nsub > 1 && coded_stream(way, 1)) many = 2;
            for (int k = 0; k < st[q].nsub; k++) {
                W5A y = st[q].sub[k];
                if (!y.n) continue;
                if (coded_stream(way, k)) {
                    uint64_t cap = 2 * w5a_bytes(y) + 2048;
                    uint8_t *z = (uint8_t *)w5_alloc(cap);
                    int64_t g = v5_sizes(z, cap, y.p, y.n, raw, (uint64_t)rn);
                    free(z);
                    size += g > 0 ? (uint64_t)g : w5a_bytes(y);
                } else size += st[q].list[k] ? w5a_bytes(y) : (uint64_t)zlen(y.p, w5a_bytes(y), 3, NULL, 0);
            }
        }
        for (uint64_t q = 0; q < nsome; q++) w5_step_free(&st[q]);
        free(st);
        if (best_way < 0 || (double)size < best_size) {
            free(best_raw);
            best_size = (double)size; best_way = wi; best_raw = raw; best_len = (uint64_t)rn; best_many = many; best_every = every;
        } else free(raw);
    }
    if (best_way < 0) return t;
    W5Name way = ways[best_way];
    if (step > 1) {                                               /* the table from more chunks */
        uint64_t s2 = ncuts / 64 > 1 ? ncuts / 64 : 1, nmore = (ncuts + s2 - 1) / s2;
        uint32_t *counts = (uint32_t *)w5_zalloc(65536 * 4);
        for (uint64_t q = 0; q < nmore; q++) {
            W5Step s;
            W5Env ev = env;
            W5A x = rows_of_col(c, cuts[q * s2].a, cuts[q * s2].b);
            if (w5_step(&ev, way, x, 1, &s)) for (int k = 0; k < s.nsub; k++) if (coded_stream(way, k)) v5_sizes_count(s.sub[k].p, s.sub[k].n, head, counts);
            w5_step_free(&s);
        }
        int64_t rn = v5_sizes_model(counts, head, (double)ncuts / (double)nmore, best_raw);
        free(counts);
        if (rn < 0) { fputs("vcol writer: counting failed\n", stderr); abort(); }
        best_len = (uint64_t)rn;
    }
    const W5Plan *sub[8];
    for (int k = 0; k < best_every; k++) sub[k] = w5_plan0(&e->plans, k < best_many ? P_MODEL : P_PACK);
    c->recipe = w5_plan(&e->plans, way, (uint32_t)best_every, sub);
    t.has = 1; t.kind = W5M_SIZES; t.raw = best_raw; t.len = best_len; t.size = best_size * (double)ncuts / (double)nsome;
    return t;
}

/* ================================================================================================ vocabularies */

/* about `most` bytes of texts of a units column, whole rows from places all over it: pieces as (start, length) */
typedef struct { const uint8_t *p; uint64_t n; } Piece;
typedef struct { Piece *p; uint64_t n, cap; } Pieces;
static inline void pieces_put(Pieces *s, const uint8_t *p, uint64_t n) {
    if (s->n == s->cap) { s->cap = s->cap * 2 + 64; s->p = (Piece *)w5_realloc(s->p, s->cap * sizeof *s->p); }
    s->p[s->n].p = p; s->p[s->n].n = n; s->n++;
}
static inline void rows_of(W5Enc *e, W5Col *c, uint64_t most, Pieces *out) {
    uint32_t ec = e->spaces[c->space].ends;
    uint64_t one = c->rows;
    const uint64_t *ends = ec != W5_NONE ? (const uint64_t *)e->cols[ec].data.p : &one;
    uint64_t n = ec != W5_NONE ? e->cols[ec].data.n : 1;
    uint64_t places = c->rows <= most ? 1 : (n < 64 ? n : 64);
    for (uint64_t k = 0; k < places; k++) {
        uint64_t at = k * n / places, stop = (k + 1) * n / places;
        uint64_t a = at ? ends[at - 1] : 0;
        uint64_t want = a + (most / places > 1 ? most / places : 1);
        uint64_t lo = 0, hi = n;                                  /* searchsorted right */
        while (lo < hi) { uint64_t mid = (lo + hi) / 2; if (ends[mid] <= want) lo = mid + 1; else hi = mid; }
        uint64_t j = lo < stop ? lo : stop;
        if (j < at + 1) j = at + 1;
        uint64_t b = ends[j - 1];
        if (b - a > 2 * most) { b = a + most; j = at + 1; }
        uint64_t prev = 0;
        for (uint64_t r = at; r < j; r++) {
            uint64_t end = ends[r] - a < b - a ? ends[r] - a : b - a;
            if (end > prev) pieces_put(out, c->data.p + a + prev, end - prev);
            prev = end;
        }
    }
}
static inline uint64_t text_chunk(W5Enc *e, W5Col *c) {
    return e->opt.cut ? e->opt.chunk_bytes : !e->opt.optimize ? 1u << 14 : c->rows <= 1u << 20 ? 1u << 20 : 1u << 17;
}

/* texts back to back with their ends */
static inline uint8_t *joined(const Pieces *s, uint64_t **ends) {
    uint64_t t = 0;
    for (uint64_t k = 0; k < s->n; k++) t += s->p[k].n;
    uint8_t *b = (uint8_t *)w5_alloc(t), *at = b;
    *ends = (uint64_t *)w5_alloc((s->n + 1) * 8);
    t = 0;
    for (uint64_t k = 0; k < s->n; k++) { memcpy(at, s->p[k].p, s->p[k].n); at += s->p[k].n; t += s->p[k].n; (*ends)[k] = t; }
    return b;
}
static inline uint8_t *learn_words(const Pieces *rows, double share, const uint8_t seen[256], int threads, W5Model **given, const double *parts, uint32_t ngiven, uint64_t *len) {
    uint64_t *ends;
    uint8_t *text = joined(rows, &ends), *out = NULL;
    const uint8_t *ms[64]; uint64_t sz[64];
    for (uint32_t k = 0; k < ngiven; k++) { ms[k] = given[k]->raw; sz[k] = given[k]->len; }
    int64_t n = v5_words_learn(text, ends, rows->n, share, seen, 1u << 16, threads, ms, sz, parts, ngiven, &out);
    free(text); free(ends);
    if (n < 0) { fputs("vcol writer: learning a vocabulary failed\n", stderr); abort(); }
    if (!n) { v5_free(out); return NULL; }
    uint8_t *r = (uint8_t *)w5_alloc((size_t)n);
    memcpy(r, out, (size_t)n);
    v5_free(out);
    *len = (uint64_t)n;
    return r;
}
static inline uint8_t *recount(const uint8_t *raw, uint64_t rl, const Pieces *pieces, double share, uint32_t classes, int threads, uint64_t *len) {
    uint64_t *ends;
    uint8_t *text = joined(pieces, &ends), *out = NULL;
    int64_t n = v5_words_count(raw, rl, text, ends, pieces->n, share, classes, threads, &out);
    free(text); free(ends);
    if (n < 0) { fputs("vcol writer: learning a vocabulary failed\n", stderr); abort(); }
    uint8_t *r;
    if (!n) { v5_free(out); r = (uint8_t *)w5_alloc(rl); memcpy(r, raw, rl); *len = rl; return r; }
    r = (uint8_t *)w5_alloc((size_t)n);
    memcpy(r, out, (size_t)n);
    v5_free(out);
    *len = (uint64_t)n;
    return r;
}
static inline int64_t words_code_len(W5Model *m, const uint8_t *b, uint64_t n, uint16_t **ids_out, int64_t *nids) {
    VCOL_LOCK(&m->lock, "model");
    if (!m->words) m->words = v5_words_open(m->raw, m->len);
    VCOL_UNLOCK(&m->lock);
    if (!m->words) { fputs("vcol writer: opening a vocabulary failed\n", stderr); abort(); }
    uint16_t *ids = (uint16_t *)w5_alloc(2 * n + 2);
    int64_t k = v5_words_split((V5Splitter *)m->words, b, n, ids);
    if (k < 0) { free(ids); return -1; }
    uint64_t cap = 36 + 4 * (uint64_t)k;
    uint8_t *z = (uint8_t *)w5_alloc(cap);
    int64_t got = v5_words_code((V5Splitter *)m->words, ids, (uint64_t)k, z, cap);
    free(z);
    if (ids_out) { *ids_out = ids; *nids = k; } else free(ids);
    return got;
}

/* a group of columns that a vocabulary is learned from: single (one column), several (all texts), an old one of the file, or a known one */
enum { G_COLS, G_OLD, G_KNOWN };
typedef struct {
    int kind; int32_t ids[64]; uint32_t nids; uint32_t no;
    int has; W5Model *m; double cost; int isnew; Pieces pieces; double share;
} Made;
typedef struct {
    W5Enc *e; int deep; uint64_t most; uint8_t (*seen)[256]; uint32_t *texts; uint32_t ntexts; double *now;
    Pieces *rest; uint64_t *taken; uint32_t *slot;                 /* slot[i]: place of column i in texts */
    Made *made; int per_heavy;
} Voc;

static inline int heavy(Voc *v, Made *g) {
    if (g->kind != G_COLS) return 0;
    uint64_t r = 0;
    for (uint32_t k = 0; k < g->nids; k++) r += v->e->cols[g->ids[k]].rows;
    return r >= 1u << 18;
}
static inline void made_of(Voc *v, Made *g, uint8_t *raw, uint64_t len, Pieces pieces, double share, int threads) {
    
    if (!raw) { g->has = 0; free(pieces.p); return; }
    if (v->deep) {
        uint64_t nl;
        uint8_t *r = recount(raw, len, &pieces, share, 1, threads, &nl);
        free(raw);
        g->m = w5_model_new(W5M_WORDS, r, nl, -1);
        free(r);
        g->cost = (double)(w5_small(g->m) + 64);
        g->has = 1; g->isnew = 1; g->pieces = pieces; g->share = share;
        return;
    }
    uint64_t tot = 0;
    for (uint64_t k = 0; k < pieces.n; k++) tot += pieces.p[k].n;
    double uses = (double)tot * share / 4.5;
    uint32_t k = 8;
    if (share > 1 && v->ntexts > 1) {
        uint64_t nl;
        uint8_t *r = recount(raw, len, &pieces, share, 1, threads, &nl);
        free(raw);
        raw = r; len = nl;
    }
    while (k < 128 && 50.0 * k * k < uses) k *= 2;
    g->m = w5_model_new(W5M_WORDS, raw, len, -1);
    free(raw);
    g->cost = (double)((int64_t)(.85 * (double)zlen(g->m->raw, g->m->len, 3, NULL, 0) + .7 * k * k) + 64);
    g->has = 1; g->isnew = 1; g->pieces = pieces; g->share = share;
}
static inline void learn(Voc *v, Made *g, int threads, W5Model **given, const double *parts, uint32_t ngiven) {
    W5Enc *e = v->e;
    uint8_t seen[256] = {0};
    for (uint32_t k = 0; k < g->nids; k++) for (int b = 0; b < 256; b++) seen[b] |= v->seen[v->slot[g->ids[k]]][b];
    uint64_t rowsum = 0;
    for (uint32_t k = 0; k < g->nids; k++) rowsum += e->cols[g->ids[k]].rows;
    if (v->deep) {
        Pieces raw = {0};
        uint64_t taken = 0;
        for (uint32_t k = 0; k < g->nids; k++) {
            Pieces *r = &v->rest[v->slot[g->ids[k]]];
            for (uint64_t j = 0; j < r->n; j++) pieces_put(&raw, r->p[j].p, r->p[j].n);
            taken += v->taken[v->slot[g->ids[k]]];
        }
        uint64_t len = 0;
        uint8_t *m = learn_words(&raw, (double)rowsum / (double)taken, seen, threads, given, parts, ngiven, &len);
        made_of(v, g, m, len, raw, 1, threads);
        return;
    }
    Pieces rows = {0};
    for (uint32_t k = 0; k < g->nids; k++) {
        W5Col *c = &e->cols[g->ids[k]];
        uint64_t want = (uint64_t)((double)v->most * (ngiven ? 2 : 1) * (double)c->rows / (double)rowsum);
        rows_of(e, c, want > 1u << 14 ? want : 1u << 14, &rows);
    }
    uint64_t tot = 0;
    for (uint64_t k = 0; k < rows.n; k++) tot += rows.p[k].n;
    uint64_t len = 0;
    uint8_t *m = learn_words(&rows, (double)rowsum / (double)(tot > 1 ? tot : 1), seen, threads, given, parts, ngiven, &len);
    free(rows.p);
    uint64_t n = 1u << 14, step = rowsum / (1u << 22) > 1 ? rowsum / (1u << 22) : 1;
    Pieces pieces = {0};
    for (uint32_t k = 0; k < g->nids; k++) {
        W5Col *c = &e->cols[g->ids[k]];
        for (uint64_t a = 0; a < c->rows; a += n * step) pieces_put(&pieces, c->data.p + a, c->rows - a < n ? c->rows - a : n);
    }
    made_of(v, g, m, len, pieces, (double)step, threads);
}

typedef struct { Voc *v; Made *g; uint32_t i; double out; } SizeJob;
static inline double voc_size(Voc *v, Made *g, uint32_t i) {
    W5Enc *e = v->e;
    W5Col *c = &e->cols[i];
    uint64_t n = text_chunk(e, c);
    uint64_t chunks = (c->rows + n - 1) / n, d = (1u << 20) / n > 4 ? (1u << 20) / n : 4, step = chunks / d > 1 ? chunks / d : 1;
    double total = 0;
    uint64_t seen = 0;
    for (uint64_t a = 0; a < c->rows; a += n * step) {
        const uint8_t *b = c->data.p + a;
        uint64_t bn = c->rows - a < n ? c->rows - a : n;
        seen += bn;
        W5A q[4];
        int haveq = v->deep && w5_lz(b, bn, LONG, q);
        uint8_t *lit = NULL;
        if (haveq && q[1].n) {
            b = q[0].p; bn = q[0].n;
            for (int k = 1; k < 4; k++) total += (double)zlen(q[k].p, w5a_bytes(q[k]), 19, NULL, 0);
            lit = q[0].own; q[0].own = NULL;
        }
        if (haveq) for (int k = 0; k < 4; k++) w5a_free(&q[k]);
        uint16_t *ids = NULL; int64_t nids = 0;
        int64_t z = words_code_len(g->m, b, bn, v->deep ? &ids : NULL, &nids);
        if (z < 0) { total += (double)(zlen(b, bn, e->opt.level, NULL, 0) + 16); free(lit); continue; }
        if (v->deep) { int64_t zz = zlen((const uint8_t *)ids, 2 * (uint64_t)nids, 19, NULL, 0); total += (double)((z < zz ? z : zz) + 16); free(ids); }
        else total += (double)(z + 16);
        free(lit);
    }
    return total * (g->isnew ? (v->deep ? .87 : .85) : 1) * (double)c->rows / (double)seen;
}
static inline void size_job(uint64_t k, void *p) { SizeJob *j = &((SizeJob *)p)[k]; j->out = voc_size(j->v, j->g, j->i); }

typedef struct { Voc *v; Made **gs; int threads_heavy; } LearnJobs;
static inline void learn_job(uint64_t k, void *p) {
    LearnJobs *j = (LearnJobs *)p;
    learn(j->v, j->gs[k], heavy(j->v, j->gs[k]) ? j->threads_heavy : 1, NULL, NULL, 0);
}
typedef struct { Voc *v; Made **gs; int threads_heavy; } FinishJobs;
static inline void finish_job(uint64_t k, void *p) {
    FinishJobs *j = (FinishJobs *)p;
    Made *g = j->gs[k];
    if (!g->isnew) return;
    uint64_t nl;
    uint8_t *r = recount(g->m->raw, g->m->len, &g->pieces, g->share, 128, heavy(j->v, g) ? j->threads_heavy : 1, &nl);
    W5Model *m = w5_model_new(W5M_WORDS, r, nl, -1);
    free(r);
    g->m = m;                                                      /* the old one stays in made for the record; freed below */
}
static inline int cmp_rows_desc(const void *a, const void *b, void *ctx) {
    W5Enc *e = (W5Enc *)ctx;
    const Made *x = *(Made *const *)a, *y = *(Made *const *)b;
    uint64_t rx = e->cols[x->ids[0]].rows, ry = e->cols[y->ids[0]].rows;
    return rx > ry ? -1 : rx < ry ? 1 : 0;
}
static inline void stable_sort(Made **g, uint32_t n, W5Enc *e) {
    for (uint32_t i = 1; i < n; i++) { Made *t = g[i]; uint32_t j = i; while (j > 0 && cmp_rows_desc(&g[j - 1], &t, e) > 0) { g[j] = g[j - 1]; j--; } g[j] = t; }
}

typedef struct { int32_t i; W5Model *m; } Word;
static inline Word *vocabularies(W5Enc *e, const Trained *trained, uint32_t *nwords) {
    *nwords = 0;
    W5Model *old[64]; uint32_t nold = 0;
    for (uint32_t k = 0; k < e->nmodels && nold < 64; k++) if (e->models[k]->kind == W5M_WORDS) old[nold++] = e->models[k];
    W5Model *known[64]; uint32_t nknown = 0;
    for (uint32_t k = 0; k < e->nknown && nknown < 64; k++) {
        int dup = 0;
        for (uint32_t j = 0; j < nold; j++) dup |= old[j]->len == e->known_len[k] && !memcmp(old[j]->raw, e->known[k], e->known_len[k]);
        for (uint32_t j = 0; j < nknown; j++) dup |= known[j]->len == e->known_len[k] && !memcmp(known[j]->raw, e->known[k], e->known_len[k]);
        if (!dup) known[nknown++] = w5_model_new(W5M_WORDS, e->known[k], e->known_len[k], -1);
    }
    if (!e->opt.words && !nold && !nknown) return NULL;
    int deep = e->opt.optimize;
    uint32_t *texts = (uint32_t *)w5_alloc(e->ncols * 4), nt = 0;
    double *now = (double *)w5_alloc(e->ncols * sizeof *now);
    for (uint32_t i = 0; i < e->ncols; i++) {
        W5Col *c = &e->cols[i];
        if (c->plain || c->role != 3 || !c->has_data || c->data.w != 1 || c->data.k != 'u' || c->ndims || c->quality || e->opt.level < 0 || !c->rows) continue;
        uint64_t step = c->rows / 4096 > 1 ? c->rows / 4096 : 1, n = 0, good = 0;
        for (uint64_t k = 0; k < c->rows; k += step) { uint8_t b = c->data.p[k]; n++; good += (b >= 32 && b != 127) || (b >= 9 && b <= 13); }
        if ((double)good / (double)n < .95) continue;
        if (c->rows < 1u << 15) {
            if (nold && !c->model) {                               /* a small change: the vocabulary that the file has already is one more way to write it */
                uint64_t bn = c->rows < 4096 ? c->rows : 4096;
                int64_t best = -1; uint32_t bk = 0;
                for (uint32_t k = 0; k < nold; k++) {
                    int64_t z = words_code_len(old[k], c->data.p, bn, NULL, NULL);
                    if (z >= 0 && (best < 0 || z < best)) { best = z; bk = k; }
                }
                if (best >= 0) c->model = old[bk];
            }
            continue;
        }
        double t = trained[i].size;
        if (1.4 * t < (double)c->rows && (double)c->rows < 20 * t) { now[nt] = t; texts[nt++] = i; }
    }
    if (!nt) { free(texts); free(now); for (uint32_t k = 0; k < nknown; k++) w5_model_free(known[k]); return NULL; }
    Voc v;
    memset(&v, 0, sizeof v);
    v.e = e; v.deep = deep; v.most = deep ? 1u << 23 : 1u << 21; v.texts = texts; v.ntexts = nt; v.now = now;
    v.seen = (uint8_t (*)[256])w5_zalloc(nt * 256);
    v.slot = (uint32_t *)w5_alloc(e->ncols * 4);
    for (uint32_t k = 0; k < nt; k++) {
        v.slot[texts[k]] = k;
        W5Col *c = &e->cols[texts[k]];
        for (int b = 0; b < 256; b++) v.seen[k][b] = b == 9 || b == 10 || b == 13 || (b >= 32 && b < 127);
        for (uint64_t r = 0; r < c->rows; r++) v.seen[k][c->data.p[r]] = 1;
    }
    v.rest = (Pieces *)w5_zalloc(nt * sizeof *v.rest);
    v.taken = (uint64_t *)w5_zalloc(nt * 8);
    uint8_t **litbufs = NULL; uint64_t nlit = 0;
    if (deep && e->opt.words) {
        uint64_t all = 0;
        for (uint32_t k = 0; k < nt; k++) all += e->cols[texts[k]].rows;
        for (uint32_t k = 0; k < nt; k++) {
            W5Col *c = &e->cols[texts[k]];
            uint64_t n = text_chunk(e, c), step = all / v.most > 1 ? all / v.most : 1;
            for (uint64_t a = 0; a < c->rows; a += n * step) {
                uint64_t bn = c->rows - a < n ? c->rows - a : n;
                v.taken[k] += bn;
                W5A q[4];
                if (!w5_lz(c->data.p + a, bn, LONG, q)) { fputs("vcol writer: no memory for copies\n", stderr); abort(); }
                litbufs = (uint8_t **)w5_realloc(litbufs, (nlit + 1) * sizeof *litbufs);
                litbufs[nlit++] = q[0].own;
                for (uint64_t x = 0; x < q[0].n; x += 1u << 14) pieces_put(&v.rest[k], q[0].p + x, q[0].n - x < 1u << 14 ? q[0].n - x : 1u << 14);
                q[0].own = NULL;
                for (int j = 1; j < 4; j++) w5a_free(&q[j]);
            }
        }
    }
    /* the groups */
    uint32_t nmade = 0, capm = nt + 1 + nold + nknown + 1;
    Made *made = (Made *)w5_zalloc(capm * sizeof *made);
    Made **singles = (Made **)w5_alloc((nt + 1) * sizeof *singles);
    if (e->opt.words) for (uint32_t k = 0; k < nt; k++) { Made *g = &made[nmade++]; g->kind = G_COLS; g->ids[0] = (int32_t)texts[k]; g->nids = 1; singles[k] = g; }
    Made *multi = NULL;
    if (e->opt.words && nt > 1 && nt <= 64) { multi = &made[nmade++]; multi->kind = G_COLS; multi->nids = nt; for (uint32_t k = 0; k < nt; k++) multi->ids[k] = (int32_t)texts[k]; }
    uint32_t nsingle = e->opt.words ? nt : 0;
    Made **order = (Made **)w5_alloc((nsingle + 1) * sizeof *order);
    for (uint32_t k = 0; k < nsingle; k++) order[k] = singles[k];
    stable_sort(order, nsingle, e);
    int heavies = 0;
    for (uint32_t k = 0; k < nsingle; k++) heavies += heavy(&v, order[k]);
    int div = heavies < 2 ? heavies : 2; if (div < 1) div = 1;
    LearnJobs lj = {&v, order, (e->opt.threads + div - 1) / div};
    w5_map(e->opt.threads, nsingle, learn_job, &lj);
    if (multi) {
        W5Model *own[64]; double parts[64]; uint32_t no = 0;
        uint64_t rowsum = 0;
        for (uint32_t k = 0; k < nt; k++) rowsum += e->cols[texts[k]].rows;
        for (uint32_t k = 0; k < nt; k++) if (singles[k]->has) { own[no] = singles[k]->m; parts[no] = (double)e->cols[texts[k]].rows / (double)rowsum; no++; }
        if (no > 1) learn(&v, multi, e->opt.threads, deep ? NULL : own, deep ? NULL : parts, deep ? 0 : no);
        else multi->has = 0;
    }
    for (uint32_t k = 0; k < nold; k++) { Made *g = &made[nmade++]; g->kind = G_OLD; g->no = k; g->has = 1; g->m = old[k]; g->cost = 0; }
    for (uint32_t k = 0; k < nknown; k++) { Made *g = &made[nmade++]; g->kind = G_KNOWN; g->no = k; g->has = 1; g->m = known[k]; g->cost = (double)(zlen(known[k]->raw, known[k]->len, 19, NULL, 0) + 64); }
    /* made in the order of the dict: singles as learned (sorted), the group of all, old, known */
    Made **morder = (Made **)w5_alloc((nmade + 1) * sizeof *morder);
    uint32_t nm = 0;
    for (uint32_t k = 0; k < nsingle; k++) morder[nm++] = order[k];
    if (multi) morder[nm++] = multi;
    for (uint32_t k = 0; k < nmade; k++) if (made[k].kind != G_COLS) morder[nm++] = &made[k];
    /* ways: (group, column) */
    uint32_t nways = 0;
    SizeJob *ways = (SizeJob *)w5_zalloc((nm * nt + 1) * sizeof *ways);
    for (uint32_t k = 0; k < nm; k++) {
        Made *g = morder[k];
        if (!g->has) continue;
        if (g->kind != G_COLS || g->nids > 1) { for (uint32_t t = 0; t < nt; t++) { ways[nways].v = &v; ways[nways].g = g; ways[nways].i = texts[t]; nways++; } }
        else { ways[nways].v = &v; ways[nways].g = g; ways[nways].i = (uint32_t)g->ids[0]; nways++; }
    }
    w5_map(e->opt.threads, nways, size_job, ways);
    /* the choice */
    int have_best = 0; double best_total = 0;
    Made **pick = (Made **)w5_zalloc(nt * sizeof *pick), **bestpick = (Made **)w5_zalloc(nt * sizeof *bestpick);
    for (int ci = -1; ci < 1; ci++) {
        Made *common = ci < 0 ? NULL : multi && multi->has ? multi : NULL;
        if (ci >= 0 && !common) continue;
        double total = common ? common->cost : 0;
        for (uint32_t t = 0; t < nt; t++) {
            double bv = now[t] * .99; Made *bg = NULL;
            for (uint32_t w = 0; w < nways; w++) {
                Made *g = ways[w].g;
                if (ways[w].i != texts[t]) continue;
                if (!(g->kind == G_COLS && g->nids == 1) && g != common && g->kind == G_COLS) continue;
                double val = ways[w].out + (g == common ? 0 : g->cost);
                if (val < bv) { bv = val; bg = g; }
            }
            total += bv;
            pick[t] = bg;
        }
        if (common && !deep) { uint32_t cnt = 0; for (uint32_t t = 0; t < nt; t++) cnt += pick[t] == common; if (cnt < 2) continue; }
        if (!have_best || total < best_total) { have_best = 1; best_total = total; memcpy(bestpick, pick, nt * sizeof *pick); }
    }
    /* finish the chosen ones: chances and classes */
    Made **taken = (Made **)w5_alloc((nt + 1) * sizeof *taken);
    uint32_t ntaken = 0;
    for (uint32_t t = 0; t < nt; t++) {
        Made *g = bestpick[t];
        if (!g) continue;
        int dup = 0;
        for (uint32_t k = 0; k < ntaken; k++) dup |= taken[k] == g;
        if (!dup) taken[ntaken++] = g;
    }
    W5Model **before = (W5Model **)w5_alloc((ntaken + 1) * sizeof *before);
    for (uint32_t k = 0; k < ntaken; k++) before[k] = taken[k]->m;
    heavies = 0;
    for (uint32_t k = 0; k < ntaken; k++) heavies += heavy(&v, taken[k]);
    div = heavies < 2 ? heavies : 2; if (div < 1) div = 1;
    FinishJobs fj = {&v, taken, (e->opt.threads + div - 1) / div};
    w5_map(e->opt.threads, ntaken, finish_job, &fj);
    if (e->opt.level >= 0) for (uint32_t k = 0; k < ntaken; k++) w5_small(taken[k]->m);
    if (!deep)
        for (uint32_t k = 0; k < ntaken; k++) {                    /* where a vocabulary wins by far, the columns are not written without it as well */
            Made *g = taken[k];
            double sum = 0, base = 0; int all = 1;
            for (uint32_t t = 0; t < nt; t++) {
                if (bestpick[t] != g) continue;
                double d = 0;
                for (uint32_t w = 0; w < nways; w++) if (ways[w].g == g && ways[w].i == texts[t]) d = ways[w].out;
                sum += d; base += now[t];
                all &= d < .85 * now[t];
            }
            if (g->cost + sum < .85 * base && all) for (uint32_t t = 0; t < nt; t++) if (bestpick[t] == g) e->sure[texts[t]] = 1;
        }
    Word *out = (Word *)w5_alloc((nt + 1) * sizeof *out);
    for (uint32_t t = 0; t < nt; t++) if (bestpick[t]) { out[*nwords].i = (int32_t)texts[t]; out[*nwords].m = bestpick[t]->m; (*nwords)++; }
    /* free what is not handed out: models of groups that were not chosen, the ones that finish replaced */
    for (uint32_t k = 0; k < ntaken; k++) if (taken[k]->isnew && before[k] != taken[k]->m) w5_model_free(before[k]);
    for (uint32_t k = 0; k < nmade; k++) {
        Made *g = &made[k];
        int chosen = 0;
        for (uint32_t j = 0; j < ntaken; j++) chosen |= taken[j] == g;
        if (g->kind == G_COLS && g->has && !chosen) w5_model_free(g->m);
        if (g->kind == G_KNOWN && !chosen) w5_model_free(g->m);
        free(g->pieces.p);
    }
    for (uint32_t k = 0; k < nt; k++) free(v.rest[k].p);
    for (uint64_t k = 0; k < nlit; k++) free(litbufs[k]);
    free(litbufs); free(v.rest); free(v.taken); free(v.seen); free(v.slot);
    free(made); free(singles); free(order); free(morder); free(ways); free(pick); free(bestpick); free(taken); free(before);
    free(texts); free(now);
    return out;
}

/* ================================================================================================ chunks */

typedef struct { int a, g; W5Cut *cuts; uint64_t n; } Cuts;
typedef struct { W5Enc *e; W5A x; uint64_t ri, first, rows; int g; uint64_t *pairs; int64_t *sizes; } CutJob;
static inline void cut_size(uint64_t k, void *p) {
    CutJob *j = (CutJob *)p;
    uint64_t i = j->pairs[2 * k], jj = j->pairs[2 * k + 1];
    uint64_t a = (j->first + (i << j->g)) * j->ri, b = (j->first + ((jj << j->g) < j->rows ? (jj << j->g) : j->rows)) * j->ri;
    W5A x = j->x;
    uint64_t n = (b - a) * x.w;
    uint8_t *buf = (uint8_t *)w5_alloc(n);
    if (x.w == 1) memcpy(buf, x.p + a, n);
    else for (int byte = 0; byte < x.w; byte++) for (uint64_t r = 0; r < b - a; r++) buf[byte * (b - a) + r] = x.p[(a + r) * x.w + byte];
    j->sizes[k] = zlen(buf, n, 1, NULL, 0) + 24;
    free(buf);
}
typedef struct { W5A x; uint64_t ri; const W5Cut *cuts; int level; int64_t *out; } RealJob;
static inline void real_size(uint64_t k, void *p) { RealJob *j = (RealJob *)p; j->out[k] = zlen(j->x.p + j->cuts[k].a * j->ri * j->x.w, (j->cuts[k].b - j->cuts[k].a) * j->ri * j->x.w, j->level, NULL, 0) + 24; }

static inline Cuts cuts_of(W5Enc *e, W5Col *c, W5A data, uint64_t first, uint64_t rows) {
    Cuts out = {0, 0, NULL, 0};
    uint64_t width = width_of(c);
    int worded = c->model && c->model->kind == W5M_WORDS && c->rows >= 1u << 15;
    uint64_t want_bytes = worded ? text_chunk(e, c) : e->opt.chunk_bytes;
    if (!worded && !e->opt.cut && c->role == W5R_UNITS && c->data.w == 1) {
        if (c->rows >= (1u << 20) && want_bytes < (1u << 20)) want_bytes = 1u << 20;
        else if (c->rows >= (1u << 19) && want_bytes < (1u << 19)) want_bytes = 1u << 19;
    }
    uint64_t want = want_bytes / width;
    int bl = 0; while (want >> bl) bl++;
    int a = bl - 1; if (a > 20) a = 20; if (a < 0) a = 0;
    if (!worded && e->opt.optimize && width <= 256 && !c->quality) {
        uint64_t q = (1u << 16) / width; int ql = 0; while (q >> ql) ql++;
        int g = ql - 1; if (g > 16) g = 16; if (g < 8) g = 8;
        uint64_t n = (rows + (1ull << g) - 1) >> g;
        if (2 < n && n <= 4096) {
            uint64_t m1 = (1u << 20) / (width << g);
            uint64_t most = m1 < 16 ? m1 : 16; if (most > n) most = n; if (most < 1) most = 1;
            uint64_t npairs = 0;
            for (uint64_t j = 1; j <= n; j++) npairs += j - (j > most ? j - most : 0);
            CutJob cj = {e, data, row_items(c), first, rows, g, (uint64_t *)w5_alloc(npairs * 16), (int64_t *)w5_alloc(npairs * 8)};
            uint64_t k = 0;
            for (uint64_t j = 1; j <= n; j++) for (uint64_t i = j > most ? j - most : 0; i < j; i++) { cj.pairs[2 * k] = i; cj.pairs[2 * k + 1] = j; k++; }
            w5_map(e->opt.threads, npairs, cut_size, &cj);
            int64_t *best = (int64_t *)w5_alloc((n + 1) * 8);
            uint64_t *back = (uint64_t *)w5_zalloc((n + 1) * 8);
            best[0] = 0;
            for (uint64_t j = 1; j <= n; j++) best[j] = -1;
            k = 0;
            for (uint64_t j = 1; j <= n; j++)
                for (uint64_t i = j > most ? j - most : 0; i < j; i++, k++) {
                    int64_t v = best[i] + cj.sizes[k];
                    if (best[j] < 0 || v < best[j]) { best[j] = v; back[j] = i; }
                }
            uint64_t *ends = (uint64_t *)w5_alloc((n + 1) * 8), ne = 0;
            for (uint64_t j = n; j; j = back[j]) ends[ne++] = j;
            W5Cut *found = (W5Cut *)w5_alloc(ne * sizeof *found);
            uint64_t prev = 0;
            for (uint64_t t = 0; t < ne; t++) {
                uint64_t j = ends[ne - 1 - t];
                found[t].a = first + (prev << g); found[t].b = first + ((j << g) < rows ? (j << g) : rows);
                prev = j;
            }
            free(ends); free(best); free(back); free(cj.pairs); free(cj.sizes);
            uint64_t nwhole = (rows + (1ull << a) - 1) >> a;
            if (ne > nwhole) {                                     /* a fast level does not see what repeats far away */
                W5Cut *whole = (W5Cut *)w5_alloc((nwhole + 1) * sizeof *whole);
                for (uint64_t t = 0; t < nwhole; t++) { whole[t].a = first + (t << a); whole[t].b = first + ((t + 1) << a < rows ? (t + 1) << a : rows); }
                if (data.w == 1) {
                    int64_t *s1 = (int64_t *)w5_alloc(nwhole * 8), *s2 = (int64_t *)w5_alloc(ne * 8);
                    RealJob r1 = {data, row_items(c), whole, e->fast.level, s1}, r2 = {data, row_items(c), found, e->fast.level, s2};
                    w5_map(e->opt.threads, nwhole, real_size, &r1);
                    w5_map(e->opt.threads, ne, real_size, &r2);
                    int64_t t1 = 0, t2 = 0;
                    for (uint64_t t = 0; t < nwhole; t++) t1 += s1[t];
                    for (uint64_t t = 0; t < ne; t++) t2 += s2[t];
                    free(s1); free(s2);
                    if (t1 < t2) { free(found); out.a = a; out.g = 0; out.cuts = whole; out.n = nwhole; return out; }
                }
                free(whole);
            }
            out.a = 0; out.g = g; out.cuts = found; out.n = ne;
            /* all of one length that is a power of two, the last one at most as long: no row map is needed */
            const uint64_t len = ne > 1 ? found[0].b - found[0].a : rows;
            int by = 0;
            while (1ull << by < len) by++;
            int even = by <= 20 && (ne == 1 || 1ull << by == len);
            for (uint64_t t = 0; t < ne && even; t++) even = found[t].a == first + (t << by) && (t + 1 == ne || found[t].b == found[t].a + len);
            if (even && found[ne - 1].b - found[ne - 1].a <= 1ull << by) { out.a = by; out.g = 0; }
            return out;
        }
    }
    uint64_t nc = (rows + (1ull << a) - 1) >> a;
    out.a = a; out.g = 0; out.n = nc;
    out.cuts = (W5Cut *)w5_alloc((nc + 1) * sizeof *out.cuts);
    for (uint64_t t = 0; t < nc; t++) { out.cuts[t].a = first + (t << a); out.cuts[t].b = first + (((t + 1) << a) < rows ? ((t + 1) << a) : rows); }
    return out;
}

/* ================================================================================================ plans of a column, programs of a chunk */

typedef struct { const W5Plan **plans; uint32_t nplans; int has_usual; double usual; int done; } Ranking;

/* What the first blob of a cluster found, for the blobs behind it. Only the choice is handed on: which columns are related, which have a table of their own, and the plans that won. No value, table
 * or dictionary goes from one blob to another: each is a whole image, and what does not suit it is searched again (chunk_of, "unlike the samples"). Written by one encoder, then only read. */
#define SAME_PLANS 4
typedef struct { uint32_t dtype, parent; uint8_t role, k, ndims, related, trained; uint8_t w; uint32_t n; const W5Plan *plan[SAME_PLANS]; double usual; } SameCol;
typedef struct { int kind; int32_t y; uint32_t n; int32_t ids[12]; } SameRel;      /* 0 sum, 1 product: y from ids; 2: ids stand together, or one of them has a list of values */
typedef struct EncSame { int made; uint32_t ncols, nrel; SameCol *c; SameRel *rel; W5PlanTab plans; } EncSame;
static _Thread_local EncSame *enc_same;                              /* of the encoder that this thread runs next */
static void same_init(EncSame *s) { memset(s, 0, sizeof *s); w5_plans_init(&s->plans); }
static void same_free(EncSame *s) { free(s->c); free(s->rel); w5_plans_free(&s->plans); }
static const W5Plan *plan_copy(W5PlanTab *t, const W5Plan *p) {
    const W5Plan *sub[8];
    for (uint32_t k = 0; k < p->nsub; k++) sub[k] = plan_copy(t, p->sub[k]);
    return w5_plan(t, p->name, p->nsub, sub);
}
static void same_begin(W5Enc *e) {
    EncSame *s = enc_same;
    e->same = NULL; e->lead = 0;
    if (!s || e->opt.optimize || e->opt.level < 0) return;           /* who asks for the smallest file gets the whole search in every blob */
    if (!s->made) {
        s->ncols = e->ncols; s->c = (SameCol *)w5_zalloc((e->ncols + 1ull) * sizeof *s->c);
        for (uint32_t i = 0; i < e->ncols; i++) { const W5Col *c = &e->cols[i]; s->c[i] = (SameCol){.dtype = c->dtype, .parent = c->parent, .role = c->role, .k = (uint8_t)c->data.k, .w = (uint8_t)c->data.w, .ndims = (uint8_t)c->ndims}; }
        e->same = s; e->lead = 1;
        return;
    }
    if (s->ncols != e->ncols) return;
    for (uint32_t i = 0; i < e->ncols; i++) if (s->c[i].dtype != e->cols[i].dtype || s->c[i].parent != e->cols[i].parent || s->c[i].role != e->cols[i].role) return;      /* other arrays (nulls only here, ..): all of it is searched */
    e->same = s;
}
static void same_put(W5Enc *e, int kind, int32_t y, const int32_t *ids, uint32_t n) {
    EncSame *s = e->same;
    if (n > 12) return;
    s->rel = (SameRel *)w5_realloc(s->rel, (s->nrel + 1ull) * sizeof *s->rel);
    SameRel *r = &s->rel[s->nrel++];
    *r = (SameRel){.kind = kind, .y = y, .n = n}; memcpy(r->ids, ids, n * sizeof *ids);
}
static int same_look(const W5Enc *e, uint32_t i) { return !e->same || e->lead || e->same->c[i].related; }
static int same_train(const W5Enc *e, uint64_t i) { return !e->same || e->lead || e->same->c[i].trained; }
static void same_take(W5Enc *e, int32_t i, const W5Col *c, const Ranking *rk) {
    SameCol *s = &e->same->c[i];
    if (c->model || c->quality || !rk->has_usual) return;
    for (uint32_t k = 0; k < rk->nplans && k < SAME_PLANS; k++) s->plan[s->n++] = plan_copy(&e->same->plans, rk->plans[k]);
    s->usual = rk->usual;
}
static int same_give(W5Enc *e, int32_t i, const W5Col *c, Ranking *rk) {
    const SameCol *s = &e->same->c[i];
    if (!s->n || c->model || c->quality || s->k != (uint8_t)c->data.k || s->w != (uint8_t)c->data.w) return 0;
    rk->plans = (const W5Plan **)w5_alloc(SAME_PLANS * sizeof *rk->plans);
    for (uint32_t k = 0; k < s->n; k++) rk->plans[k] = plan_copy(&e->plans, s->plan[k]);
    rk->nplans = s->n; rk->has_usual = 1; rk->usual = s->usual; rk->done = 1;
    return 1;
}
typedef struct { const W5Plan *p; uint64_t k; W5Asm *s; } Done;
typedef struct { Done *d; uint64_t n; } DoneSet;

static inline W5A fetch(W5Col *c, W5A leaf, int shared, W5Cut q) {
    if (shared) return w5a(leaf.p + q.a * leaf.w, q.b - q.a, leaf.w, leaf.k);
    return rows_of_col(c, q.a, q.b);
}
static inline uint64_t fetch_rowlen(W5Col *c, int shared) { return shared ? 1 : row_items(c); }

W5Asm *w5_attempt(W5Enc *e, const W5Plan *plan, W5A x, W5Col *c, double share, const W5Opt *opt) {
    if (!opt) opt = &e->fast;
    if (plan->name.id != P_LEAF && plan->name.id != P_PACK && plan->name.id != P_RAW && w5_late(&e->opt)) return NULL;     /* out of time */
    W5Asm *s = w5asm_new(opt, share);
    W5Env env = {opt, &e->plans, c, 0, 0};
    int64_t r = w5_build(s, plan, x, &env, 0);
    if (r < 0 || !w5fits(s)) { w5asm_free(s); return NULL; }
    s->out = (uint32_t)r;
    return s;
}

typedef struct { W5Enc *e; W5Col *c; W5A leaf; int shared; const W5Cut *cuts; uint64_t *some; double share; const W5Plan ***got; uint32_t *ngot; } LookJob;
static inline void look_job(uint64_t k, void *p) {
    LookJob *j = (LookJob *)p;
    W5Enc *e = j->e;
    const W5Opt *o = &e->opt;
    W5A x = fetch(j->c, j->leaf, j->shared, j->cuts[j->some[k]]);
    uint64_t row = fetch_rowlen(j->c, j->shared);
    int multi = !j->shared && j->c && j->c->ndims > 0;
    uint64_t n = o->sample / x.w, alt = multi && j->c->dtype != 0xE2 ? 4 * row : row;
    if (alt > n) n = alt;
    if (n > x.n) n = x.n;
    W5Search *s = w5_search(&e->plans, o, j->shared ? NULL : j->c, j->share, 0);
    W5Way ways[40];
    int nw = w5_all(s, w5a(x.p, n, x.w, x.k), o->level >= 0 ? o->depth : 0, 0, 1, ways, 40);
    w5_search_free(s);
    int keep = o->optimize ? 6 : 3;
    if (nw > keep) nw = keep;
    const W5Plan **got = (const W5Plan **)w5_alloc(8 * sizeof *got);
    uint32_t ng = 0;
    for (int t = 0; t < nw; t++) got[ng++] = ways[t].plan;
    if (o->optimize && o->level >= 0) {
        s = w5_search(&e->plans, &e->simple, j->shared ? NULL : j->c, j->share, 0);
        nw = w5_all(s, w5a(x.p, n, x.w, x.k), 1, 0, 1, ways, 40);
        w5_search_free(s);
        for (int t = 0; t < nw && t < 2; t++) got[ng++] = ways[t].plan;
    }
    j->got[k] = got;
    j->ngot[k] = ng;
}
typedef struct { W5Enc *e; W5Col *c; W5A leaf; int shared; const W5Cut *cuts; double share; const W5Plan **pl; uint64_t *ks; W5Asm **out; } VoteJob;
static inline void vote_job(uint64_t k, void *p) {
    VoteJob *j = (VoteJob *)p;
    j->out[k] = w5_attempt(j->e, j->pl[k], fetch(j->c, j->leaf, j->shared, j->cuts[j->ks[k]]), j->shared ? NULL : j->c, j->share, NULL);
}
static inline void put_plan(const W5Plan ***list, uint32_t *n, uint32_t *cap, const W5Plan *p) {
    for (uint32_t k = 0; k < *n; k++) if ((*list)[k] == p) return;
    if (*n == *cap) { *cap = *cap * 2 + 8; *list = (const W5Plan **)w5_realloc(*list, *cap * sizeof **list); }
    (*list)[(*n)++] = p;
}

/* the plans worth trying on every chunk: searched on samples of a few chunks, then tried on the whole chunks */
static inline void plans_of(W5Enc *e, W5Col *c, W5A leaf, int shared, const W5Cut *cuts, uint64_t ncuts, double share, Ranking *rk, DoneSet *done) {
    const W5Opt *o = &e->opt;
    uint64_t some[8]; uint32_t ns = 0;
    uint64_t cand[8]; uint32_t nc = 0;
    if (ncuts < 8 || !o->optimize) { cand[nc++] = 0; cand[nc++] = ncuts / 2; cand[nc++] = ncuts - 1; }
    else for (int k = 0; k < 6; k++) cand[nc++] = (uint64_t)k * (ncuts - 1) / 5;
    for (uint32_t k = 0; k < nc; k++) {                            /* sorted set */
        int dup = 0;
        for (uint32_t j = 0; j < ns; j++) dup |= some[j] == cand[k];
        if (!dup) some[ns++] = cand[k];
    }
    for (uint32_t i = 1; i < ns; i++) { uint64_t t = some[i]; uint32_t j = i; while (j > 0 && some[j - 1] > t) { some[j] = some[j - 1]; j--; } some[j] = t; }
    W5Col *cc = shared ? NULL : c;
    LookJob lj = {e, c, leaf, shared, cuts, some, share, (const W5Plan ***)w5_zalloc(ns * sizeof(void *)), (uint32_t *)w5_zalloc(ns * 4)};
    w5_map(o->threads, ns, look_job, &lj);
    const W5Plan **found = NULL; uint32_t nf = 0, capf = 0;
    for (uint32_t k = 0; k < ns; k++) { for (uint32_t t = 0; t < lj.ngot[k]; t++) put_plan(&found, &nf, &capf, lj.got[k][t]); free(lj.got[k]); }
    free(lj.got); free(lj.ngot);
    if (cc && cc->model) {
        put_plan(&found, &nf, &capf, cc->model->kind == W5M_SIZES ? cc->recipe : w5_plan0(&e->plans, P_MODEL));
        if (cc->model->kind == W5M_WORDS && o->optimize) {
            const W5Plan *pack = w5_plan0(&e->plans, P_PACK);
            put_plan(&found, &nf, &capf, w5_plan(&e->plans, w5_name(P_TOKENS, 0, 0, 0), 1, &pack));
            put_plan(&found, &nf, &capf, w5_plan0(&e->plans, P_LONG));
        }
    }
    int tables = cc && cc->model && cc->model->kind == W5M_SIZES;
    if ((ncuts == 1 && !tables) || nf == 1) { rk->plans = found; rk->nplans = nf; rk->has_usual = 0; rk->done = 1; return; }
    uint64_t npairs = (uint64_t)nf * ns;
    VoteJob vj = {e, c, leaf, shared, cuts, share, (const W5Plan **)w5_alloc(npairs * sizeof(void *)), (uint64_t *)w5_alloc(npairs * 8), (W5Asm **)w5_zalloc(npairs * sizeof(void *))};
    for (uint32_t p = 0; p < nf; p++) for (uint32_t k = 0; k < ns; k++) { vj.pl[p * ns + k] = found[p]; vj.ks[p * ns + k] = some[k]; }
    w5_map(o->threads, npairs, vote_job, &vj);
    double *votes = (double *)w5_alloc(npairs * sizeof *votes);
    uint8_t *alive = (uint8_t *)w5_alloc(nf);
    memset(alive, 1, nf);
    for (uint64_t q = 0; q < npairs; q++) votes[q] = vj.out[q] ? w5cost(vj.out[q]) : 1e30;
    done->d = (Done *)w5_alloc(npairs * sizeof *done->d);
    done->n = npairs;
    for (uint64_t q = 0; q < npairs; q++) { done->d[q].p = vj.pl[q]; done->d[q].k = vj.ks[q]; done->d[q].s = vj.out[q]; }
    if (tables && nf > 1) {                                        /* the tables are paid once: the chunks together have to save more than that */
        int r = -1;
        for (uint32_t p = 0; p < nf; p++) if (found[p] == cc->recipe) r = (int)p;
        double low = 0; int have = 0;
        for (uint32_t p = 0; p < nf; p++) {
            if ((int)p == r) continue;
            double t = 0;
            for (uint32_t k = 0; k < ns; k++) t += votes[p * ns + k];
            if (!have || t < low) { low = t; have = 1; }
        }
        if (r >= 0) {
            double mine = 0;
            for (uint32_t k = 0; k < ns; k++) mine += votes[r * ns + k];
            double saved = low - mine;
            if (saved / o->ns_byte * (double)ncuts / (double)ns < 1.1 * (double)w5_small(cc->model) + 128) alive[r] = 0;
        }
    }
    double *sum = (double *)w5_alloc(nf * sizeof *sum);
    for (uint32_t p = 0; p < nf; p++) { sum[p] = 0; for (uint32_t k = 0; k < ns; k++) sum[p] += votes[p * ns + k]; }
    uint32_t *rank = (uint32_t *)w5_alloc(nf * 4), nr = 0;
    for (uint32_t p = 0; p < nf; p++) if (alive[p]) rank[nr++] = p;
    for (uint32_t i = 1; i < nr; i++) { uint32_t t = rank[i], j = i; while (j > 0 && sum[rank[j - 1]] > sum[t]) { rank[j] = rank[j - 1]; j--; } rank[j] = t; }
    uint8_t *wins = (uint8_t *)w5_zalloc(nf);
    for (uint32_t k = 0; k < ns; k++) {
        int b = -1;
        for (uint32_t p = 0; p < nf; p++) if (alive[p] && (b < 0 || votes[p * ns + k] < votes[b * ns + k])) b = (int)p;
        if (b >= 0) wins[b] = 1;
    }
    double low = sum[rank[0]];
    uint32_t top = o->optimize ? 6 : (o->level <= 1 ? 1 : 3);
    const W5Plan **keep = (const W5Plan **)w5_alloc((top + 1) * sizeof *keep);
    uint32_t nk = 0;
    for (uint32_t i = 0; i < nr && i < top; i++) {
        uint32_t p = rank[i];
        if (wins[p] || i == 0 || (o->optimize && sum[p] < 1.02 * low)) keep[nk++] = found[p];
    }
    if (!o->optimize && nr >= 2 && nk > 1) {
        uint32_t best_wins = 0;
        for (uint32_t k = 0; k < ns; k++) {
            int b = -1;
            for (uint32_t p = 0; p < nf; p++) if (alive[p] && (b < 0 || votes[p * ns + k] < votes[b * ns + k])) b = (int)p;
            if (b == (int)rank[0]) best_wins++;
        }
        if (best_wins == ns || sum[rank[0]] * 1.03 < sum[rank[1]]) nk = 1;
    }
    double size = 0, mins = 0;
    for (uint32_t k = 0; k < ns; k++) {
        W5A x = fetch(c, leaf, shared, cuts[some[k]]);
        uint64_t nb = w5a_bytes(x);
        size += (double)(nb > 1 ? nb : 1);
    }
    for (uint32_t k = 0; k < ns; k++) {
        double m = 0; int have = 0;
        for (uint32_t p = 0; p < nf; p++) if (alive[p] && (!have || votes[p * ns + k] < m)) { m = votes[p * ns + k]; have = 1; }
        mins += m;
    }
    rk->plans = keep; rk->nplans = nk; rk->has_usual = 1; rk->usual = mins / size; rk->done = 1;
    free(found); free(votes); free(alive); free(sum); free(rank); free(wins); free(vj.pl); free(vj.ks); free(vj.out);
}

static inline W5Asm *raw_asm(const W5Opt *o, double share, W5A x) {
    W5Asm *s = w5asm_new(o, share);
    s->out = w5load(s, x.p, w5a_bytes(x));
    return s;
}

/* the cheapest program of one chunk. Every program made here goes into made[]; all but the winner are freed at the end */
typedef struct { W5Asm **a; uint32_t n, cap; } Made2;
static inline W5Asm *keep_(Made2 *m, W5Asm *s) { if (!s) return NULL; if (m->n == m->cap) { m->cap = m->cap * 2 + 8; m->a = (W5Asm **)w5_realloc(m->a, m->cap * sizeof *m->a); } m->a[m->n++] = s; return s; }
/* won: for the blobs behind this one, what was best here and what came near */
static inline W5Asm *chunk_of(W5Enc *e, W5A x, W5Col *c, const Ranking *rk, double share, DoneSet *done, uint64_t k, Ranking *won) {
    const W5Opt *o = &e->opt;
    if (!x.n) { W5Asm *s = w5asm_new(o, share); s->out = w5load(s, NULL, 0); return s; }
    if (w5_late(o)) {                                                 /* out of time: the leaf coders, or the bytes as they are */
        W5Asm *s = o->level >= 0 ? w5_attempt(e, w5_plan0(&e->plans, x.w == 1 ? P_LEAF : P_PACK), x, c, share, o) : NULL;
        if (s && w5cost(s) <= (double)(w5a_bytes(x) + o->lw) * o->ns_byte - 16 * share * o->ns_byte) return s;
        w5asm_free(s);
        return raw_asm(o, share, x);
    }
    Made2 made = {NULL, 0, 0};
    W5Asm **tries = (W5Asm **)w5_zalloc((rk->nplans + 1) * sizeof *tries);
    const W5Plan **tp = (const W5Plan **)w5_zalloc((rk->nplans + 1) * sizeof *tp);
    uint32_t nt = 0;
    if (rk->nplans > 1 || e->fast_is_opt)
        for (uint32_t p = 0; p < rk->nplans; p++) {
            W5Asm *s = NULL; int found = 0;
            for (uint64_t q = 0; q < done->n; q++) if (done->d[q].p == rk->plans[p] && done->d[q].k == k) { s = done->d[q].s; done->d[q].s = NULL; found = 1; break; }
            if (!found) s = w5_attempt(e, rk->plans[p], x, c, share, NULL);
            if (keep_(&made, s)) { tries[nt] = s; tp[nt] = rk->plans[p]; nt++; }
        }
    W5Asm *top = NULL; const W5Plan *best = NULL;
    if (nt) { uint32_t b = 0; for (uint32_t t = 1; t < nt; t++) if (w5cost(tries[t]) < w5cost(tries[b])) b = t; top = tries[b]; best = tp[b]; }
    else best = rk->nplans == 1 ? rk->plans[0] : NULL;
    if (won && top) {
        won->plans[won->nplans++] = best; won->usual = w5cost(top) / (double)w5a_bytes(x); won->has_usual = 1;
        int32_t b = -1;
        for (uint32_t t = 0; t < nt; t++) if (tp[t] != best && w5cost(tries[t]) < 1.05 * w5cost(top) && (b < 0 || w5cost(tries[t]) < w5cost(tries[b]))) b = (int32_t)t;
        if (b >= 0) won->plans[won->nplans++] = tp[b];
    }
    if (!top && best && rk->has_usual) top = keep_(&made, w5_attempt(e, best, x, c, share, NULL));
    if (rk->has_usual && o->level >= 0 && (!top || w5cost(top) > 1.25 * rk->usual * (double)w5a_bytes(x) + 2000 * o->ns_byte / 10)) {     /* unlike the samples */
        uint64_t row = c && c->ndims ? row_items(c) : 1;
        uint64_t n = o->sample / x.w; if (row > n) n = row; if (n > x.n) n = x.n;
        W5Search *s = w5_search(&e->plans, o, c, share, 0);
        W5Way ways[40];
        int nw = w5_all(s, w5a(x.p, n, x.w, x.k), o->depth, 0, 1, ways, 40);
        w5_search_free(s);
        for (int t = 0; t < nw && t < 2; t++) {
            int known = 0;
            for (uint32_t p = 0; p < rk->nplans; p++) known |= rk->plans[p] == ways[t].plan;
            W5Asm *a = known ? NULL : keep_(&made, w5_attempt(e, ways[t].plan, x, c, share, NULL));
            if (a && (!top || w5cost(a) < w5cost(top))) { top = a; best = ways[t].plan; }
        }
    }
    if (!e->fast_is_opt && best) {                                  /* those that come near may win at the real level */
        const W5Plan *close[3]; int nc = 0;
        close[nc++] = best;
        uint32_t *ord = (uint32_t *)w5_alloc((nt + 1) * 4);
        for (uint32_t t = 0; t < nt; t++) ord[t] = t;
        for (uint32_t i = 1; i < nt; i++) { uint32_t t = ord[i], j = i; while (j > 0 && w5cost(tries[ord[j - 1]]) > w5cost(tries[t])) { ord[j] = ord[j - 1]; j--; } ord[j] = t; }
        uint32_t taken = 0;
        for (uint32_t i = 0; i < nt && taken < 2; i++) if (tp[ord[i]] != best && w5cost(tries[ord[i]]) < 1.1 * w5cost(top)) { close[nc++] = tp[ord[i]]; taken++; }
        free(ord);
        W5Asm *got[3];
        for (int t = 0; t < nc; t++) got[t] = keep_(&made, w5_attempt(e, close[t], x, c, share, o));
        for (int t = 0; t < nc; t++) if (got[t] && (!top || w5cost(got[t]) < w5cost(top))) top = got[t];
    }
    if (top && best && x.k == 'u' && best->name.id != P_FIRST && (o->level > 1 || o->optimize)) {      /* numbers by first appearance: only the first chunks have new ones, and the samples may have missed them */
        const W5Plan *sub[2] = {best, w5_plan0(&e->plans, P_RAW)};
        W5Asm *a = keep_(&made, w5_attempt(e, w5_plan(&e->plans, w5_name(P_FIRST, 1, 0, 0), 2, sub), x, c, share, o));
        if (a && w5cost(a) + 8 * (1 - share) * (double)a->nins * o->ns_byte < w5cost(top)) top = a;      /* a program for these chunks alone */
    }
    if (o->exact && o->level >= 0) {
        W5Search *s = w5_search(&e->plans, o, c, share, 1);
        W5Way ways[40];
        int nw = w5_all(s, x, o->depth, 0, 1, ways, 40);
        w5_search_free(s);
        for (int t = 0; t < nw; t++) {
            W5Asm *a = keep_(&made, w5_attempt(e, ways[t].plan, x, c, share, o));
            if (!a) continue;
            int known = 0;
            for (uint32_t p = 0; p < rk->nplans; p++) known |= rk->plans[p] == ways[t].plan;
            double extra = known ? 0 : 8 * (1 - share) * (double)a->nins * o->ns_byte;      /* a program for this chunk alone is paid in full */
            if (!top || w5cost(a) + extra < w5cost(top)) top = a;
            break;
        }
    }
    if (won && !won->nplans && best && top) { won->plans[won->nplans++] = best; won->usual = w5cost(top) / (double)w5a_bytes(x); won->has_usual = 1; }
    double rawcost = (double)(w5a_bytes(x) + o->lw) * o->ns_byte;
    if (!top || rawcost < w5cost(top) - 16 * share * o->ns_byte) top = keep_(&made, raw_asm(o, share, x));
    for (uint32_t t = 0; t < made.n; t++) if (made.a[t] != top) w5asm_free(made.a[t]);
    free(made.a); free(tries); free(tp);
    return top;
}

/* ================================================================================================ programs of a chunk -> bytes */

static inline int is_two(int c) {
    return c == V5_ADD || c == V5_DELTA || c == V5_RUNS || c == V5_SPARSE || c == V5_ATOMS || c == V5_PATCH || c == V5_PATCHIN || c == V5_JOIN || c == V5_MOTION ||
           c == V5_FILTER || c == V5_TIMES || c == V5_FIRST;
}
/* one program from the finished Asms of one chunk -> bytes (malloc), first stream of every group; -1: too large */
static inline int64_t program(W5Asm **parts, uint32_t np, int lw, uint8_t **out, uint32_t **first_out, uint32_t *nfirst) {
    W5Buf ins = {0};
    uint32_t *first = (uint32_t *)w5_alloc(256 * 4), nf = 0, regs = 0, streams = 0, nins = 0;
    for (uint32_t k = 0; k < np; k++) {
        W5Asm *s = parts[k];
        w5tidy(s);
        if (s->has_groups) for (uint32_t g = 0; g < s->ngroups; g++) { if (nf < 256) first[nf] = streams + s->groups[g]; nf++; }
        else if (s->nst) { if (nf < 256) first[nf] = streams; nf++; }
        for (uint32_t i = 0; i < s->nins; i++) {
            W5Ins q = s->ins[i];
            int c = q.c;
            uint32_t o = c != V5_EMIT ? q.o + regs : 0, a = c == V5_LOAD || c == V5_CONST ? q.a : q.a + regs, b = is_two(c) ? q.b + regs : q.b;
            uint8_t rec[8] = {(uint8_t)c, (uint8_t)o, (uint8_t)a, (uint8_t)b};
            memcpy(rec + 4, &q.g, 4);
            w5buf_put(&ins, rec, 8);
            nins++;
        }
        regs += s->regs;
        streams += s->nst;
    }
    if (!nf) first[nf++] = 0;                                      /* a column of constants has no group */
    if (regs > 256 || nins > 255 || streams > 255 || nf > 255) { free(first); w5buf_free(&ins); return -1; }
    W5Buf b = {0};
    uint8_t head[4] = {(uint8_t)nins, (uint8_t)streams, (uint8_t)nf, (uint8_t)lw};
    w5buf_put(&b, head, 4);
    for (uint32_t k = 0; k < nf; k++) w5buf_u8(&b, (uint8_t)first[k]);
    w5buf_pad(&b, 8);
    w5buf_put(&b, ins.p, ins.n);
    w5buf_free(&ins);
    *out = b.p;
    if (first_out) *first_out = first; else free(first);
    if (nfirst) *nfirst = nf;
    return (int64_t)b.n;
}

/* ================================================================================================ partitions */

static inline W5Asm *filled(const W5Opt *o, W5A x, W5Asm *s, double share) {
    if (!x.n) return s;
    for (uint64_t k = 1; k < x.n; k++) if (memcmp(x.p + k * x.w, x.p, x.w)) return s;
    w5asm_free(s);
    s = w5asm_new(o, share);
    uint32_t n = (uint32_t)x.n;
    uint32_t a = w5load(s, x.p, x.w), b = w5load(s, (const uint8_t *)&n, 4);
    s->out = w5op(s, V5_RUNS, a, b, x.w | 4 << 8, (double)w5a_bytes(x));
    return s;
}

typedef struct { W5Enc *e; W5Col *c; W5A leaf; int shared; const W5Cut *cuts; const Ranking *rk; double share; DoneSet *done; W5Asm **out; Ranking *won; } ChunkJob;
/* a chunk of a list that says how something is undone: its bytes as they are; of whole numbers the front bytes that are 0 in every one are left out. Nothing is tried, and no coder runs */
static inline W5Asm *plain_of(W5Enc *e, W5A x, double share) {
    uint64_t top = 0;
    if (x.k != 'u' || x.w < 2 || x.n < 2) return raw_asm(&e->opt, share, x);
    for (uint64_t k = 0; k < x.n; k++) top |= w5a_u(x, k);
    int need = 1;
    while (need < x.w && top >> 8 * need) need++;
    if (need == x.w) return raw_asm(&e->opt, share, x);
    W5Asm *s = w5asm_new(&e->opt, share);
    uint32_t r[8];
    uint8_t *b = (uint8_t *)w5_alloc(x.n);
    for (int k = 0; k < x.w; k++) {
        if (k >= need) { r[k] = w5op(s, V5_CONST, 0, 0, 0, 0); continue; }
        vk()->pick(b, x.p + k, x.n, (uint32_t)x.w);
        r[k] = w5load(s, b, x.n);
    }
    free(b);
    s->out = w5op(s, V5_PLANES, w5beside(s, r, (uint32_t)x.w), (uint32_t)x.w, 0, (double)w5a_bytes(x));
    return s;
}
static inline void chunk_job(uint64_t k, void *p) {
    ChunkJob *j = (ChunkJob *)p;
    if (j->c && j->c->plain) { j->out[k] = plain_of(j->e, fetch(j->c, j->leaf, j->shared, j->cuts[k]), j->share); return; }
    j->out[k] = chunk_of(j->e, fetch(j->c, j->leaf, j->shared, j->cuts[k]), j->shared ? NULL : j->c, j->rk, j->share, j->done, k, j->won);
}

typedef struct { const uint8_t *p; uint64_t n; uint32_t count; uint32_t first; } ProgKey;
static inline int cmp_common(const void *x, const void *y, void *up) { const ProgKey *u = (const ProgKey *)up; const uint32_t a = *(const uint32_t *)x, b = *(const uint32_t *)y; return u[a].count != u[b].count ? (u[a].count > u[b].count ? -1 : 1) : (a > b) - (a < b); }
static inline void few_programs(W5Enc *e, W5Work *w, W5Fam *fam) {
    uint64_t n = w->ncuts;
    uint8_t **keys = (uint8_t **)w5_alloc(n * sizeof *keys);
    int64_t *len = (int64_t *)w5_alloc(n * 8);
    for (uint64_t k = 0; k < n; k++) len[k] = program(w->chunks[k], w->nchunk[k], 4, &keys[k], NULL, NULL);
    ProgKey *u = (ProgKey *)w5_alloc((n + 1) * sizeof *u);
    uint32_t nu = 0;
    uint32_t *of = (uint32_t *)w5_alloc(n * 4);
    W5Map had; w5map_init(&had);
    for (uint64_t k = 0; k < n; k++) {
        if (len[k] < 0) { fputs("vcol writer: a program is too long\n", stderr); abort(); }
        const uint32_t j = (uint32_t)w5map_put(&had, keys[k], (uint64_t)len[k], NULL);
        if (j == nu) { u[nu].p = keys[k]; u[nu].n = (uint64_t)len[k]; u[nu].count = 0; u[nu].first = (uint32_t)k; nu++; }
        u[j].count++;
        of[k] = j;
    }
    if (nu > 255) {
        uint8_t *keep = (uint8_t *)w5_zalloc(nu);                  /* most_common(254): by count, then by first appearance */
        uint32_t *ord = (uint32_t *)w5_alloc(nu * 4);
        for (uint32_t j = 0; j < nu; j++) ord[j] = j;
        v9_qsort_r(ord, nu, 4, cmp_common, u);
        for (uint32_t i = 0; i < 254; i++) keep[ord[i]] = 1;
        double share = 1.0 / (double)n;
        for (uint64_t k = 0; k < n; k++) {
            if (keep[of[k]]) continue;
            for (uint32_t t = 0; t < w->nchunk[k]; t++) w5asm_free(w->chunks[k][t]);
            if (fam) { w->chunks[k][0] = w5_fam_plain(fam, w->cuts[k].a, w->cuts[k].b, &e->opt, share); w->nchunk[k] = 1; continue; }
            for (uint32_t t = 0; t < w->nids; t++) {
                int32_t i = w->ids[t];
                W5Col *c = w5_col(e, i);
                W5Asm *s = raw_asm(&e->opt, share, rows_of_col(c, w->cuts[k].a, w->cuts[k].b));
                w5emit(s, s->out, (uint32_t)(i >= 0 ? i : ~i));
                w->chunks[k][t] = s;
            }
            w->nchunk[k] = w->nids;
        }
        free(keep); free(ord);
    }
    for (uint64_t k = 0; k < n; k++) free(keys[k]);
    free(keys); free(len); free(u); free(of); w5map_free(&had);
}

static inline void partition(W5Enc *e, W5Set *set, uint64_t first, uint64_t rows, Ranking *ranking, W5Work *w) {
    W5Fam *fam = set->fam;
    uint32_t ncol = set->nids;
    memset(w, 0, sizeof *w);
    w->ids = (int32_t *)w5_alloc(ncol * 4);
    memcpy(w->ids, set->ids, ncol * 4);
    w->nids = ncol; w->first = first; w->rows = rows;
    W5Col *lead = w5_col(e, set->ids[0]);
    W5Col tmp;
    W5A thin_owned = {0};
    Cuts cu;
    if (fam) {                                                     /* sums work on 8 bytes a row: more rows than the caches hold make every one of them slow */
        uint32_t t = 0;
        for (uint32_t k = 1; k < fam->nleaves; k++) if (fam->leaves[k].w < fam->leaves[t].w) t = k;
        memset(&tmp, 0, sizeof tmp);
        tmp.dtype = 0x52;
        W5A thin = fam->leaves[t];
        if (fam->full && thin.w < 4 && !e->opt.optimize) { thin_owned = w5a_cast(thin, 4, 'u'); thin = thin_owned; }
        tmp.data = thin; tmp.has_data = 1;
        lead = &tmp;
    }
    if (ncol > 1 && !fam) {                                        /* unlike columns that are read together: one row per chunk */
        cu.a = 0; cu.g = 0; cu.n = rows;
        cu.cuts = (W5Cut *)w5_alloc((rows + 1) * sizeof *cu.cuts);
        for (uint64_t k = 0; k < rows; k++) { cu.cuts[k].a = first + k; cu.cuts[k].b = first + k + 1; }
    } else cu = cuts_of(e, lead, lead->data, first, rows);
    w5a_free(&thin_owned);
    w->a = cu.a; w->g = cu.g; w->cuts = cu.cuts; w->ncuts = cu.n;
    uint64_t nc = cu.n;
    double share = 1.0 / (double)nc;
    w->chunks = (W5Asm ***)w5_alloc(nc * sizeof *w->chunks);
    w->nchunk = (uint32_t *)w5_zalloc(nc * 4);
    uint32_t per = fam ? 1 : ncol;
    for (uint64_t k = 0; k < nc; k++) w->chunks[k] = (W5Asm **)w5_zalloc((per + 1) * sizeof(W5Asm *));
    uint32_t nj = fam ? fam->nleaves : ncol;
    W5Asm ***made = fam ? (W5Asm ***)w5_alloc(nc * sizeof *made) : NULL;
    if (fam) for (uint64_t k = 0; k < nc; k++) made[k] = (W5Asm **)w5_zalloc((nj + 1) * sizeof(W5Asm *));
    for (uint32_t j = 0; j < nj; j++) {
        W5Col *c = fam ? NULL : w5_col(e, set->ids[j]);
        W5A leaf = fam ? fam->leaves[j] : w5a(NULL, 0, 1, 'u');
        W5Asm **lossy = NULL;
        if (c && c->quality) { lossy = (W5Asm **)w5_zalloc(nc * sizeof *lossy); w5_lossy(e, c, c->data, cu.cuts, nc, share, lossy); }
        DoneSet done = {NULL, 0};
        const int mine = e->same && c && set->ids[j] >= 0;
        if (!ranking[j].done && !(c && c->plain) && !(mine && !e->lead && same_give(e, set->ids[j], c, &ranking[j]))) plans_of(e, c, leaf, fam != NULL, cu.cuts, nc, share, &ranking[j], &done);
        Ranking rk = ranking[j];
        if (fam && fam->nleaves > 2 && rk.has_usual && rk.nplans > 1) rk.nplans = 1;      /* the programs of the arrays multiply: few kinds of each */
        W5Asm **got = (W5Asm **)w5_zalloc(nc * sizeof *got);
        const W5Plan *best[2]; Ranking won = {best, 0, 0, 0, 0};
        const int tell = mine && e->lead && !e->same->c[set->ids[j]].n;
        ChunkJob cj = {e, c, leaf, fam != NULL, cu.cuts, &rk, share, &done, got, tell && !rk.has_usual && nc == 1 ? &won : NULL};
        w5_map(e->opt.threads, nc, chunk_job, &cj);
        if (tell) same_take(e, set->ids[j], c, cj.won ? &won : &rk);
        for (uint64_t q = 0; q < done.n; q++) w5asm_free(done.d[q].s);
        free(done.d);
        for (uint64_t k = 0; k < nc; k++) {
            W5Asm *s = got[k], *best = lossy ? lossy[k] : NULL;
            if (best && w5bytes(best) < w5bytes(s)) { w5asm_free(s); s = best; }      /* loss is accepted only to save space: size decides */
            else if (best) w5asm_free(best);
            if (fam) made[k][j] = fam->full ? filled(&e->opt, fetch(NULL, leaf, 1, cu.cuts[k]), s, share) : s;
            else {
                w5emit(s, s->out, (uint32_t)(set->ids[j] >= 0 ? set->ids[j] : ~set->ids[j]));
                w->chunks[k][w->nchunk[k]++] = s;
            }
        }
        free(got); free(lossy);
    }
    if (fam) {
        for (uint64_t k = 0; k < nc; k++) {
            W5Cut q = cu.cuts[k];
            W5Asm *s = w5_fam_program(fam, made[k], nj, &e->opt, share, q.b - q.a);
            for (uint32_t tries = 0; !w5fits(s) && tries < nj; tries++) {      /* too long for one program: the longest part in a simpler way, then as it is */
                uint32_t j = 0;
                for (uint32_t t = 1; t < nj; t++) if (made[k][t]->nins > made[k][j]->nins) j = t;
                W5A x = fetch(NULL, fam->leaves[j], 1, q);
                W5Asm *t = w5_attempt(e, w5_plan0(&e->plans, P_PLANES), x, NULL, share, &e->opt);
                if (!t || t->nins >= made[k][j]->nins) { w5asm_free(t); t = raw_asm(&e->opt, share, x); }
                w5asm_free(made[k][j]);
                made[k][j] = fam->full ? filled(&e->opt, x, t, share) : t;
                w5asm_free(s);
                s = w5_fam_program(fam, made[k], nj, &e->opt, share, q.b - q.a);
            }
            if (!w5fits(s)) { w5asm_free(s); s = w5_fam_plain(fam, q.a, q.b, &e->opt, share); }
            for (uint32_t j = 0; j < nj; j++) w5asm_free(made[k][j]);
            free(made[k]);
            w->chunks[k][0] = s; w->nchunk[k] = 1;
        }
        free(made);
    }
    few_programs(e, w, fam);
}

/* ================================================================================================ level tables, blocks */

static inline void zones(const W5Enc *e, const W5Work *w, int levels, W5Buf *out) {
    const int32_t *ids = w->ids;
    uint32_t n = w->nids;
    uint64_t nc = w->ncuts;
    if (!e->levels || (nc == 1 && e->cols[ids[0]].rows == w->cuts[0].b - w->cuts[0].a) || (n > 1 && nc == 1)) return;
    int all30 = 1, allrole = 1;
    for (uint32_t k = 0; k < n; k++) {
        W5Col *c = &e->cols[ids[k]];
        if (c->ndims || c->elem == 0x61) return;
        all30 &= c->elem == 0x30;
        allrole &= c->role != 0 && c->role != 4;
    }
    if (all30 || allrole) return;
    w5buf_u8(out, (uint8_t)n);
    uint8_t z[7] = {0};
    w5buf_put(out, z, 7);
    for (uint32_t k = 0; k < n; k++) w5buf_u32(out, (uint32_t)ids[k]);
    w5buf_pad(out, 8);
    /* per column, per level: lo and hi as 8 bytes */
    uint64_t **lo = (uint64_t **)w5_alloc(n * (levels - 1) * sizeof *lo), **hi = (uint64_t **)w5_alloc(n * (levels - 1) * sizeof *hi);
    uint64_t *cnt = (uint64_t *)w5_alloc((levels - 1) * 8);
    for (uint32_t k = 0; k < n; k++) {
        W5Col *c = &e->cols[ids[k]];
        W5A x = c->data;
        uint64_t m = nc;
        uint64_t *l = (uint64_t *)w5_alloc(m * 8), *h = (uint64_t *)w5_alloc(m * 8);
        for (uint64_t q = 0; q < nc; q++) {
            uint64_t a = w->cuts[q].a, b = w->cuts[q].b;
            if (x.k == 'f') {
                double mn = INFINITY, mx = -INFINITY; int any = 0;
                if (x.w >= 4) vk()->minmaxf(x.p + a * x.w, b - a, x.w, &mn, &mx);
                else for (uint64_t r = a; r < b; r++) { double v = w5a_f(x, r); if (isnan(v)) continue; if (!any || v < mn) mn = v; if (!any || v > mx) mx = v; any = 1; }
                memcpy(&l[q], &mn, 8); memcpy(&h[q], &mx, 8);
            } else vk()->minmax(x.p + a * x.w, b - a, x.w, x.k == 'i', &l[q], &h[q]);
        }
        lo[k * (levels - 1)] = l; hi[k * (levels - 1)] = h; cnt[0] = m;
        for (int lv = 1; lv < levels - 1; lv++) {
            uint64_t mm = (m + 255) / 256;
            uint64_t *l2 = (uint64_t *)w5_alloc(mm * 8), *h2 = (uint64_t *)w5_alloc(mm * 8);
            for (uint64_t g = 0; g < mm; g++) {
                for (uint64_t r = g * 256; r < m && r < g * 256 + 256; r++) {
                    if (x.k == 'f') {
                        double a1, b1, a2, b2; memcpy(&a1, &l[r], 8); memcpy(&b1, &h[r], 8);
                        if (r == g * 256) { a2 = a1; b2 = b1; } else { memcpy(&a2, &l2[g], 8); memcpy(&b2, &h2[g], 8); a2 = a1 < a2 ? a1 : a2; b2 = b1 > b2 ? b1 : b2; }
                        memcpy(&l2[g], &a2, 8); memcpy(&h2[g], &b2, 8);
                    } else if (x.k == 'i') {
                        int64_t a1 = (int64_t)l[r], b1 = (int64_t)h[r];
                        if (r == g * 256 || a1 < (int64_t)l2[g]) l2[g] = (uint64_t)a1;
                        if (r == g * 256 || b1 > (int64_t)h2[g]) h2[g] = (uint64_t)b1;
                    } else {
                        if (r == g * 256 || l[r] < l2[g]) l2[g] = l[r];
                        if (r == g * 256 || h[r] > h2[g]) h2[g] = h[r];
                    }
                }
            }
            lo[k * (levels - 1) + lv] = l2; hi[k * (levels - 1) + lv] = h2; cnt[lv] = mm;
            l = l2; h = h2; m = mm;
        }
    }
    for (int lv = levels - 2; lv >= 0; lv--)
        for (uint32_t k = 0; k < n; k++)
            for (uint64_t q = 0; q < cnt[lv]; q++) { w5buf_u64(out, lo[k * (levels - 1) + lv][q]); w5buf_u64(out, hi[k * (levels - 1) + lv][q]); }
    for (uint32_t k = 0; k < n * (uint32_t)(levels - 1); k++) { free(lo[k]); free(hi[k]); }
    free(lo); free(hi); free(cnt);
}

static inline void lay(W5Part *p, const W5Work *w, uint8_t **blob_bytes, uint64_t *blob_len, const uint8_t *progno, uint64_t n, int su, W5Buf *tables) {
    int levels = 2;
    while ((n - 1) >> 8 * (levels - 1)) levels++;
    uint64_t zoned = tables->n;
    W5Buf rowmap = {0};
    if (w->g) {
        uint64_t total = 0;
        for (uint64_t k = 0; k < n; k++) total += (w->cuts[k].b - w->cuts[k].a + (1ull << w->g) - 1) >> w->g;
        uint32_t *of = (uint32_t *)w5_alloc((total + 1) * 4);
        uint64_t j = 0;
        for (uint64_t k = 0; k < n; k++) { uint64_t m = (w->cuts[k].b - w->cuts[k].a + (1ull << w->g) - 1) >> w->g; for (uint64_t t = 0; t < m; t++) of[j++] = (uint32_t)k; }
        for (uint64_t k = 0; k < total; k += 256) {
            w5buf_u32(&rowmap, of[k]);
            uint64_t before = rowmap.n;
            for (uint64_t t = k; t < total && t < k + 256; t++) w5buf_u8(&rowmap, (uint8_t)(of[t] - of[k]));
            while (rowmap.n - before < 256) w5buf_u8(&rowmap, 0);
        }
        w5buf_pad(&rowmap, 8);
        free(of);
    }
    uint64_t *size = (uint64_t *)w5_alloc(n * 8);
    for (uint64_t k = 0; k < n; k++) size[k] = ((blob_len[k] + (1ull << su) - 1) >> su << su) >> su;
    int many = p->nprogs > 1;
    int ow = 1;
    for (uint64_t k = 0; k < n; k += 256) {
        uint64_t s = 0;
        for (uint64_t t = k; t < n && t < k + 256; t++) s += size[t];
        int d = s < 256 ? 1 : s < 65536 ? 2 : s < 1ull << 24 ? 3 : 4;
        if (d > ow) ow = d;
    }
    W5Buf table = {0};
    uint64_t base = 0;
    for (uint64_t k = 0; k < n; k += 256) {
        w5buf_u64(&table, base);
        uint64_t end = 0;
        for (uint64_t t = k; t < n && t < k + 256; t++) { end += size[t]; w5buf_put(&table, &end, ow); }
        if (many) for (uint64_t t = k; t < n && t < k + 256; t++) w5buf_u8(&table, progno[t]);
        base += end << su;
    }
    uint64_t at = zoned + rowmap.n;
    W5Buf *body = &p->body;
    w5buf_put(body, tables->p, tables->n);
    w5buf_put(body, rowmap.p, rowmap.n);
    w5buf_put(body, table.p, table.n);
    w5buf_pad(body, 64);
    uint64_t front = body->n, sum = 0;
    for (uint64_t k = 0; k < n; k++) {
        w5buf_put(body, blob_bytes[k], blob_len[k]);
        sum += blob_len[k];
        if (su && blob_len[k] % 64) { uint8_t z[64] = {0}; w5buf_put(body, z, 64 - blob_len[k] % 64); }
    }
    uint64_t tail = (64 - (front + (su ? base : sum)) % 64) % 64;
    { uint8_t z[64] = {0}; w5buf_put(body, z, tail); }
    p->levels = levels; p->n = n; p->ow = ow; p->su = su;
    p->flags = many | (w->g ? 2 : 0) | (zoned ? 4 : 0);
    p->rowmap = zoned; p->table = at; p->blobs = front;
    w5buf_free(&rowmap); w5buf_free(&table);
    free(size);
}

static inline void block(const W5Enc *e, const W5Work *w, W5Part *p) {
    memset(p, 0, sizeof *p);
    uint64_t most = 0;
    for (uint64_t k = 0; k < w->ncuts; k++) for (uint32_t t = 0; t < w->nchunk[k]; t++) for (uint32_t s = 0; s < w->chunks[k][t]->nst; s++) if (w->chunks[k][t]->st[s].n > most) most = w->chunks[k][t]->st[s].n;
    int lw = w5_digits(most, 4);
    uint64_t n = w->ncuts;
    uint8_t **blob = (uint8_t **)w5_alloc(n * sizeof *blob);
    uint64_t *blen = (uint64_t *)w5_alloc(n * 8);
    uint8_t *progno = (uint8_t *)w5_alloc(n + 1);
    p->progs = (uint8_t **)w5_alloc(256 * sizeof *p->progs);
    p->proglen = (uint16_t *)w5_alloc(256 * 2);
    for (uint64_t k = 0; k < n; k++) {
        uint8_t *prog; uint32_t *starts, ns;
        int64_t pl = program(w->chunks[k], w->nchunk[k], lw, &prog, &starts, &ns);
        if (pl < 0) { fputs("vcol writer: a program is too long\n", stderr); abort(); }
        uint32_t j = 0;
        for (; j < p->nprogs; j++) if (p->proglen[j] == pl && !memcmp(p->progs[j], prog, (size_t)pl)) break;
        if (j == p->nprogs) {
            if (p->nprogs >= 255) { fputs("vcol writer: too many kinds of chunks in one partition\n", stderr); abort(); }
            p->progs[j] = prog; p->proglen[j] = (uint16_t)pl; p->nprogs++;
        } else free(prog);
        progno[k] = (uint8_t)j;
        /* streams of all parts */
        uint32_t total = 0;
        for (uint32_t s = 0; s < w->nchunk[k]; s++) total += w->chunks[k][s]->nst;
        W5Stream **z = (W5Stream **)w5_alloc((total + 1) * sizeof *z);
        uint32_t m = 0;
        for (uint32_t s = 0; s < w->nchunk[k]; s++) for (uint32_t t = 0; t < w->chunks[k][s]->nst; t++) z[m++] = &w->chunks[k][s]->st[t];
        W5Buf head = {0};
        if (w->g) w5buf_u32(&head, (uint32_t)(w->cuts[k].a - w->first));
        for (uint32_t t = 0; t < m; t++) w5buf_put(&head, &z[t]->n, lw);
        W5Buf b = {0};
        for (uint32_t g = 0; g < ns; g++) {
            uint32_t from = starts[g], to = g + 1 < ns ? starts[g + 1] : m;
            uint32_t c = v5_crc(0, head.p, head.n);
            for (uint32_t t = from; t < to && t < m; t++) c = v5_crc(c, z[t]->p, z[t]->n);
            w5buf_u32(&b, c);
        }
        w5buf_put(&b, head.p, head.n);
        for (uint32_t t = 0; t < m; t++) w5buf_put(&b, z[t]->p, z[t]->n);
        blob[k] = b.p; blen[k] = b.n;
        w5buf_free(&head);
        free(z); free(starts);
    }
    int su = 0;                                                    /* as the Python writer: never more than 4096 pieces, so never shifted */
    int levels = 2;
    while ((n - 1) >> 8 * (levels - 1)) levels++;
    W5Buf tables = {0};
    zones(e, w, levels, &tables);
    p->cols = (uint32_t *)w5_alloc(w->nids * 4);
    for (uint32_t t = 0; t < w->nids; t++) p->cols[t] = (uint32_t)w->ids[t];
    p->ncols = w->nids; p->first = w->first; p->rows = w->rows; p->chunk = w->a; p->grain = w->g;
    lay(p, w, blob, blen, progno, n, su, &tables);
    for (uint64_t k = 0; k < n; k++) free(blob[k]);
    free(blob); free(blen); free(progno);
    w5buf_free(&tables);
}

typedef struct { const W5Enc *e; W5Work *works; V9Share *share; uint64_t n; } Blocks;
static void block_job(uint64_t i, void *ctx) {
    const Blocks *b = (const Blocks *)ctx;
    W5Work *w = &b->works[i];
    block(b->e, w, &b->e->parts[i]);
    for (uint64_t k = 0; k < w->ncuts; k++) { for (uint32_t j = 0; j < w->nchunk[k]; j++) w5asm_free(w->chunks[k][j]); free(w->chunks[k]); }
    free(w->chunks); free(w->nchunk); free(w->cuts); free(w->ids);
    v9_share_add(b->share, 25, b->n);
}

/* partitions of one small chunk over the same rows become one partition: a tiny table is read with one fetch and has one block */
static inline uint32_t together(W5Enc *e, W5Work *works, uint32_t n) {
    typedef struct { uint32_t space; uint64_t first, rows; int32_t into; uint32_t regs, ins; } G;
    G *gs = (G *)w5_alloc((n + 1) * sizeof *gs);
    uint32_t ng = 0, out = 0;
    W5Work *res = (W5Work *)w5_zalloc((n + 1) * sizeof *res);
    for (uint32_t i = 0; i < n; i++) {
        W5Work *w = &works[i];
        uint64_t bytes = 0;
        if (w->ncuts == 1) for (uint32_t t = 0; t < w->nchunk[0]; t++) bytes += w5bytes(w->chunks[0][t]);
        int small = w->ncuts == 1 && !w->g && w->rows <= 4096 && w->rows == e->cols[w->ids[0]].rows && bytes <= 4096;
        if (!small) { res[out++] = *w; continue; }
        uint32_t space = e->cols[w->ids[0]].space;
        uint32_t regs = 0, ins = 0;
        for (uint32_t t = 0; t < w->nchunk[0]; t++) { regs += w->chunks[0][t]->regs; ins += w->chunks[0][t]->nins; }
        int32_t g = -1;
        for (uint32_t k = 0; k < ng; k++) {
            if (gs[k].space != space || gs[k].first != w->first || gs[k].rows != w->rows) continue;
            W5Work *r = &res[gs[k].into];
            if (gs[k].regs + regs < 240 && gs[k].ins + ins < 240 && r->nids + w->nids < 100) { g = (int32_t)k; break; }
        }
        if (g < 0) {
            g = (int32_t)ng;
            gs[ng].space = space; gs[ng].first = w->first; gs[ng].rows = w->rows; gs[ng].into = (int32_t)out; gs[ng].regs = 0; gs[ng].ins = 0; ng++;
            W5Work *r = &res[out++];
            memset(r, 0, sizeof *r);
            r->first = w->first; r->rows = w->rows; r->a = 0; r->g = 0;
            r->cuts = (W5Cut *)w5_alloc(sizeof *r->cuts); r->cuts[0].a = w->first; r->cuts[0].b = w->first + w->rows; r->ncuts = 1;
            r->chunks = (W5Asm ***)w5_alloc(sizeof *r->chunks); r->chunks[0] = NULL; r->nchunk = (uint32_t *)w5_zalloc(4);
            r->ids = NULL;
        }
        W5Work *r = &res[gs[g].into];
        r->ids = (int32_t *)w5_realloc(r->ids, (r->nids + w->nids) * 4);
        memcpy(r->ids + r->nids, w->ids, w->nids * 4);
        r->nids += w->nids;
        r->chunks[0] = (W5Asm **)w5_realloc(r->chunks[0], (r->nchunk[0] + w->nchunk[0] + 1) * sizeof(W5Asm *));
        for (uint32_t t = 0; t < w->nchunk[0]; t++) { w5tidy(w->chunks[0][t]); r->chunks[0][r->nchunk[0]++] = w->chunks[0][t]; }
        gs[g].regs += regs; gs[g].ins += ins;
        if (w->a > r->a) r->a = w->a;
        free(w->ids); free(w->cuts); free(w->chunks[0]); free(w->chunks); free(w->nchunk);
    }
    for (uint32_t i = 0; i < out; i++) {                           /* the ids of a group sorted */
        W5Work *r = &res[i];
        for (uint32_t a = 1; a < r->nids; a++) { int32_t t = r->ids[a]; uint32_t b = a; while (b > 0 && r->ids[b - 1] > t) { r->ids[b] = r->ids[b - 1]; b--; } r->ids[b] = t; }
    }
    memcpy(works, res, out * sizeof *res);
    free(res); free(gs);
    return out;
}

/* ================================================================================================ run */

typedef struct { uint32_t set; uint64_t at, n; } enc_Job;
typedef struct { W5Enc *e; W5Set *sets; Ranking **rankings; enc_Job *jobs; W5Work *out; V9Share *share; uint64_t n; } PartJobs;
static inline void part_job(uint64_t k, void *p) {
    PartJobs *j = (PartJobs *)p;
    enc_Job q = j->jobs[k];
    partition(j->e, &j->sets[q.set], q.at, q.n, j->rankings[q.set], &j->out[k]);
    v9_share_add(j->share, 60, j->n);
}
typedef struct { W5Enc *e; Trained *t; } TrainJob;
static inline void train_job(uint64_t i, void *p) {
    TrainJob *j = (TrainJob *)p;
    W5Col *c = &j->e->cols[i];
    if (!c->has_data || !c->rows || !same_train(j->e, i)) return;
    uint64_t n = j->e->opt.chunk_bytes > 1 ? j->e->opt.chunk_bytes : 1, nc = (c->rows + n - 1) / n;
    W5Cut *cuts = (W5Cut *)w5_alloc((nc + 1) * sizeof *cuts);
    for (uint64_t k = 0; k < nc; k++) { cuts[k].a = k * n; cuts[k].b = (k + 1) * n < c->rows ? (k + 1) * n : c->rows; }
    j->t[i] = train(j->e, c, cuts, nc);
    free(cuts);
}
static inline int loses(W5Enc *e, W5Set *s) { for (uint32_t k = 0; k < s->nids; k++) if (w5_col(e, s->ids[k])->quality) return 1; return 0; }

static inline void forget(W5Enc *e, uint32_t before, W5Work *works, uint32_t nw) {
    uint8_t *used = (uint8_t *)w5_zalloc(e->nmodels + 1);
    for (uint32_t k = 0; k < before && k < e->nmodels; k++) used[k] = 1;
#define USES(c) ((c) == V5_ZSTD || (c) == V5_GSRVQ ? 1 : 0)
#define MODELLED(c) ((c) == V5_ZSTD || (c) == V5_GSRVQ || (c) == V5_DICT || (c) == V5_MARKOV || (c) == V5_WAVE || (c) == V5_ATOMS || (c) == V5_TOKENS || (c) == V5_SYMBOLS || (c) == V5_SIZES)
    for (uint32_t i = 0; i < nw; i++) for (uint64_t k = 0; k < works[i].ncuts; k++) for (uint32_t t = 0; t < works[i].nchunk[k]; t++) {
        W5Asm *s = works[i].chunks[k][t];
        for (uint32_t q = 0; q < s->nins; q++) {
            int c = s->ins[q].c;
            if (!MODELLED(c)) continue;
            int64_t m = (int64_t)s->ins[q].g - USES(c);
            if (m >= 0 && (uint64_t)m < e->nmodels) used[m] = 1;
        }
    }
    uint32_t left = 0;
    for (uint32_t k = 0; k < e->nmodels; k++) left += used[k];
    if (left == e->nmodels) { free(used); return; }
    uint32_t *nw_ = (uint32_t *)w5_alloc((e->nmodels + 1) * 4);
    uint32_t j = 0;
    for (uint32_t k = 0; k < e->nmodels; k++) if (used[k]) nw_[k] = j++;
    for (uint32_t i = 0; i < nw; i++) for (uint64_t k = 0; k < works[i].ncuts; k++) for (uint32_t t = 0; t < works[i].nchunk[k]; t++) {
        W5Asm *s = works[i].chunks[k][t];
        for (uint32_t q = 0; q < s->nins; q++) {
            int c = s->ins[q].c;
            if (!MODELLED(c)) continue;
            uint32_t u = USES(c);
            if (s->ins[q].g >= u) s->ins[q].g = nw_[s->ins[q].g - u] + u;
        }
    }
    W5Model **keep = (W5Model **)w5_alloc((left + 1) * sizeof *keep);
    j = 0;
    for (uint32_t k = 0; k < e->nmodels; k++) { if (used[k]) { e->models[k]->no = (int32_t)j; keep[j++] = e->models[k]; } else w5_model_free(e->models[k]); }
    memcpy(e->models, keep, left * sizeof *keep);
    e->nmodels = left;
    free(keep); free(nw_); free(used);
#undef USES
#undef MODELLED
}

static inline int cmp_job(const enc_Job *a, const enc_Job *b) { if (a->set != b->set) return a->set < b->set ? -1 : 1; if (a->at != b->at) return a->at < b->at ? -1 : 1; return a->n < b->n ? -1 : a->n > b->n; }

/* safe files: every column by itself, cut into chunks of equal rows, each chunk the plain bytes */
static int enc_run_safe(W5Enc *e) {
    uint32_t n = 0, cap = 0;
    W5Work *works = NULL;
    for (uint32_t i = 0; i < e->ncols; i++) {
        W5Col *c = &e->cols[i];
        if (!c->has_data || !c->rows) continue;
        uint64_t width = w5a_bytes(c->data) / c->rows, lim = (1ull << 30) / width, size = e->partition_rows;
        int a = 0;
        while (a < 24 && width << (a + 1) <= e->opt.chunk_bytes) a++;
        if (size >= 1u << 20 || size > lim) size = lim;                 /* asked for less than the usual size: taken as it is */
        for (uint64_t at = 0; at < c->rows; at += size) {
            if (n == cap) { cap = cap * 2 + 16; works = (W5Work *)w5_realloc(works, cap * sizeof *works); }
            W5Work *w = &works[n++];
            memset(w, 0, sizeof *w);
            w->ids = (int32_t *)w5_alloc(4); w->ids[0] = (int32_t)i; w->nids = 1;
            w->first = at; w->rows = c->rows - at < size ? c->rows - at : size;
            w->ncuts = ((w->rows - 1) >> a) + 1;
            w->a = a;
            w->cuts = (W5Cut *)w5_alloc(w->ncuts * sizeof *w->cuts);
            w->chunks = (W5Asm ***)w5_alloc(w->ncuts * sizeof *w->chunks);
            w->nchunk = (uint32_t *)w5_alloc(w->ncuts * 4);
            for (uint64_t k = 0; k < w->ncuts; k++) {
                uint64_t x = at + (k << a), y = k + 1 == w->ncuts ? at + w->rows : x + (1ull << a);
                w->cuts[k].a = x; w->cuts[k].b = y;
                w->chunks[k] = (W5Asm **)w5_alloc(2 * sizeof(W5Asm *));
                W5Asm *s = raw_asm(&e->opt, 0, rows_of_col(c, x, y));
                w5emit(s, s->out, i);
                w->chunks[k][0] = s; w->nchunk[k] = 1;
            }
        }
    }
    works = (W5Work *)w5_realloc(works, (n + 1) * sizeof *works);
    n = together(e, works, n);
    e->parts = (W5Part *)w5_zalloc((n + 1) * sizeof *e->parts);
    for (uint32_t i = 0; i < n; i++) {
        W5Work *w = &works[i];
        block(e, w, &e->parts[i]);
        e->nparts++;
        for (uint64_t k = 0; k < w->ncuts; k++) { for (uint32_t j = 0; j < w->nchunk[k]; j++) w5asm_free(w->chunks[k][j]); free(w->chunks[k]); }
        free(w->chunks); free(w->nchunk); free(w->cuts); free(w->ids);
    }
    free(works);
    return 0;
}
static int enc_run(W5Enc *e, V9Share *share) {
    if (e->opt.safe) return enc_run_safe(e);
    same_begin(e);
    Trained *trained = (Trained *)w5_zalloc((e->ncols + 1) * sizeof *trained);
    TrainJob tj = {e, trained};
    w5_map(e->opt.threads, e->ncols, train_job, &tj);
    v9_share_add(share, 5, 1);
    uint32_t before = e->nmodels, nsets = 0;
    W5Set *sets = w5_related(e, &nsets);
    if (e->lead) {
        for (uint32_t i = 0; i < e->ncols; i++) e->same->c[i].trained = (uint8_t)(trained[i].has != 0);
        for (uint32_t s = 0; s < nsets; s++) if (sets[s].fam) for (uint32_t k = 0; k < sets[s].nids; k++) if (sets[s].ids[k] >= 0) e->same->c[sets[s].ids[k]].related = 1;
    }
    uint32_t nwords = 0;
    Word *words = vocabularies(e, trained, &nwords);
    uint32_t nother = 0;
    int32_t *others = (int32_t *)w5_alloc((e->ncols + 1) * 4);
    v9_share_add(share, 10, 1);
    for (uint32_t s = 0; s < nsets; s++) {
        if (sets[s].fam || sets[s].nids != 1) continue;
        int32_t i = sets[s].ids[0];
        W5Model *wm = NULL;
        for (uint32_t k = 0; k < nwords; k++) if (words[k].i == i) wm = words[k].m;
        if (wm) {                                                  /* also written without it: what is really smaller stays */
            if (!e->sure[i]) {
                W5Col *c = (W5Col *)w5_alloc(sizeof *c);
                *c = e->cols[i];
                c->model = trained[i].has ? w5_model(e, trained[i].kind, trained[i].raw, trained[i].len) : NULL;
                e->other[i] = c;
                others[nother++] = i;
            }
            e->cols[i].model = w5_model(e, W5M_WORDS, wm->raw, wm->len);
        } else if (trained[i].has) e->cols[i].model = w5_model(e, trained[i].kind, trained[i].raw, trained[i].len);
    }
    /* the vocabularies were copied into the encoder's models */
    for (uint32_t k = 0; k < nwords; k++) {
        int dup = 0;
        for (uint32_t j = 0; j < k; j++) dup |= words[j].m == words[k].m;
        int mine = 1;
        for (uint32_t j = 0; j < e->nmodels; j++) if (e->models[j] == words[k].m) mine = 0;
        if (!dup && mine) w5_model_free(words[k].m);
    }
    free(words);
    for (uint32_t i = 0; i < e->ncols; i++) free(trained[i].raw);
    free(trained);
    /* sets of the copies without vocabulary */
    sets = (W5Set *)w5_realloc(sets, (nsets + nother + 1) * sizeof *sets);
    for (uint32_t k = 0; k < nother; k++) { W5Set *s = &sets[nsets++]; s->ids = (int32_t *)w5_alloc(4); s->ids[0] = ~others[k]; s->nids = 1; s->fam = NULL; }
    Ranking **rankings = (Ranking **)w5_alloc(nsets * sizeof *rankings);
    for (uint32_t s = 0; s < nsets; s++) rankings[s] = (Ranking *)w5_zalloc((sets[s].fam ? sets[s].fam->nleaves : sets[s].nids) * sizeof(Ranking) + sizeof(Ranking));
    enc_Job *first = (enc_Job *)w5_alloc((nsets + 1) * sizeof *first), *rest = NULL;
    uint64_t nrest = 0;
    for (uint32_t s = 0; s < nsets; s++) {
        W5Col *lead = w5_col(e, sets[s].ids[0]);
        uint64_t width = 0;
        if (!sets[s].fam) for (uint32_t k = 0; k < sets[s].nids; k++) width += width_of(w5_col(e, sets[s].ids[k]));
        else width = 1;
        uint64_t lim = (1ull << 30) / (width > 1 ? width : 1), size = e->partition_rows < lim ? e->partition_rows : lim;
        if (size < 1) size = 1;
        for (uint64_t a = 0; a < lead->rows; a += size) {
            enc_Job q = {s, a, lead->rows - a < size ? lead->rows - a : size};
            if (!a) first[s] = q;
            else { rest = (enc_Job *)w5_realloc(rest, (nrest + 1) * sizeof *rest); rest[nrest++] = q; }
        }
    }
    uint64_t total = nsets + nrest;
    enc_Job *all = (enc_Job *)w5_alloc((total + 1) * sizeof *all);
    W5Work *works = (W5Work *)w5_zalloc((total + 1) * sizeof *works);
    uint64_t nall = 0;
    for (int pass = 0; pass < 2; pass++) {
        enc_Job *jobs = pass ? rest : first;
        uint64_t nj = pass ? nrest : nsets;
        enc_Job *free_ = (enc_Job *)w5_alloc((nj + 1) * sizeof *free_), *lossy = (enc_Job *)w5_alloc((nj + 1) * sizeof *lossy);
        uint64_t nf = 0, nl = 0;
        for (uint64_t k = 0; k < nj; k++) { if (loses(e, &sets[jobs[k].set])) lossy[nl++] = jobs[k]; else free_[nf++] = jobs[k]; }
        for (uint64_t k = 0; k < nl; k++) { all[nall] = lossy[k]; partition(e, &sets[lossy[k].set], lossy[k].at, lossy[k].n, rankings[lossy[k].set], &works[nall]); nall++; }
        PartJobs pj = {e, sets, rankings, free_, works + nall, share, total};
        w5_map(e->opt.threads, nf, part_job, &pj);
        for (uint64_t k = 0; k < nf; k++) all[nall++] = free_[k];
        free(free_); free(lossy);
    }
    /* settle: every column with a vocabulary was written with and without it */
    if (nother) {
        int64_t *size = (int64_t *)w5_zalloc((2 * e->ncols + 2) * 8);       /* size[i] for i >= 0 at i, for ~i at ncols + i */
        for (uint64_t q = 0; q < nall; q++) {
            W5Set *s = &sets[all[q].set];
            if (s->fam) continue;
            int32_t i = s->ids[0];
            int64_t t = 0;
            for (uint64_t k = 0; k < works[q].ncuts; k++) for (uint32_t j = 0; j < works[q].nchunk[k]; j++) { W5Asm *a = works[q].chunks[k][j]; t += 5 + 2 * (int64_t)a->nst + (int64_t)w5bytes(a); }
            size[i >= 0 ? (uint32_t)i : e->ncols + (uint32_t)~i] += t;
        }
        uint8_t *keep = (uint8_t *)w5_zalloc(e->ncols + 1);
        /* per vocabulary model: the columns that use it, what each saves */
        for (uint32_t k = 0; k < nother; k++) {
            int32_t i = others[k];
            W5Model *m = e->cols[i].model;
            double sum = 0;
            for (uint32_t j = 0; j < nother; j++) {
                int32_t i2 = others[j];
                if (e->cols[i2].model != m) continue;
                W5Col *o = e->other[i2];
                int64_t v = size[e->ncols + i2] + (o->model ? (int64_t)w5_small(o->model) + 64 : 0) - size[i2];
                if (v > 0) sum += (double)v;
            }
            double cost = m->no >= (int32_t)before ? (double)(w5_small(m) + 64) : 0;
            W5Col *o = e->other[i];
            int64_t v = size[e->ncols + i] + (o->model ? (int64_t)w5_small(o->model) + 64 : 0) - size[i];
            if (sum > cost && v > 0) keep[i] = 1;
        }
        uint64_t nk = 0;
        for (uint64_t q = 0; q < nall; q++) {
            W5Set *s = &sets[all[q].set];
            int32_t i = s->ids[0];
            int isother = i >= 0 && !s->fam && e->other[i];
            if (i >= 0 && (!isother || keep[i])) { all[nk] = all[q]; works[nk++] = works[q]; continue; }
            if (i < 0 && !keep[~i]) {
                uint32_t place = 0;                                /* the set of the column itself */
                for (uint32_t t = 0; t < nsets; t++) if (!sets[t].fam && sets[t].nids == 1 && sets[t].ids[0] == ~i) { place = t; break; }
                works[q].ids[0] = ~i;
                all[q].set = place;
                all[nk] = all[q]; works[nk++] = works[q];
                continue;
            }
            /* dropped */
            for (uint64_t k = 0; k < works[q].ncuts; k++) { for (uint32_t j = 0; j < works[q].nchunk[k]; j++) w5asm_free(works[q].chunks[k][j]); free(works[q].chunks[k]); }
            free(works[q].chunks); free(works[q].nchunk); free(works[q].cuts); free(works[q].ids);
        }
        nall = nk;
        free(keep); free(size);
    }
    forget(e, before, works, (uint32_t)nall);
    /* in the order of (set, first row, rows) */
    for (uint64_t i = 1; i < nall; i++) {
        enc_Job tq = all[i]; W5Work tw = works[i]; uint64_t j = i;
        while (j > 0 && cmp_job(&all[j - 1], &tq) > 0) { all[j] = all[j - 1]; works[j] = works[j - 1]; j--; }
        all[j] = tq; works[j] = tw;
    }
    uint32_t nw = together(e, works, (uint32_t)nall);
    e->parts = (W5Part *)w5_zalloc((nw + 1) * sizeof *e->parts);
    for (uint32_t i = 0; i < nw; i++) {                            /* the stages a column needs, in all its partitions */
        const W5Work *w = &works[i];
        for (uint64_t k = 0; k < w->ncuts; k++) for (uint32_t t = 0; t < w->nids; t++) for (uint32_t s = 0; s < w->nchunk[k]; s++) e->cols[w->ids[t]].stages |= w->chunks[k][s]->stages;
    }
    Blocks blocks_of = {e, works, share, nw};
    uint8_t none[32]; v9_sha256(none, 0, none);                        /* OpenSSL sets itself up in this thread: what a helper sets up is not freed at the end of the program */
    w5_map(e->opt.threads, nw, block_job, &blocks_of);
    e->nparts = nw;
    for (uint32_t s = 0; s < nsets; s++) {
        uint32_t nr = sets[s].fam ? sets[s].fam->nleaves : sets[s].nids;
        for (uint32_t k = 0; k < nr; k++) free(rankings[s][k].plans);
        free(rankings[s]);
        free(sets[s].ids);
        if (sets[s].fam) { w5_fam_free(sets[s].fam); free(sets[s].fam); }
    }
    free(rankings); free(sets); free(first); free(rest); free(all); free(works); free(others);
    if (e->lead) e->same->made = 1;
    return 0;
}
int w5_enc_run(W5Enc *e) {                                           /* a step of its own, or the share of a larger one */
    V9Share *const given = v9_share, mine = {0}; V9Part step;
    v9_share = NULL;
    if (!given) { v9_part_begin(&step, "packing", 1u << 20); if (step.w) { mine.p = &step; mine.all = step.total; } }
    const int rc = enc_run(e, given ? given : &mine);
    if (!given) { v9_share_end(&mine); v9_part_end(&step); }
    v9_share = given;
    return rc;
}
#undef LONG
#undef USES
#undef MODELLED
