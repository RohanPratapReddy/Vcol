/* codec/jpeg.c: JPEG files, smaller and back byte for byte (SPEC 19.14). Part of vcol.c, which includes it. */

/* ================================================================================================ JPEG files, smaller and back byte for byte (SPEC.md 19.14)
 * The Huffman codes of a JPEG file are undone, its coefficients are guessed from the blocks around them and range coded; the headers go through zstd. Reading makes
 * the coefficients again and writes the same Huffman codes. The writer keeps this form only after it got the very same file back. Whole numbers only. */
enum { JP_COMPS = 4, JP_BLOCKS = 1 << 21 };                          /* at most 2^21 blocks: 134 million coefficients, 256 MiB */
typedef struct { uint8_t len[256], val[256]; uint16_t code[256], look[256]; int32_t top[18], shift[17]; int n; } JpHuff;
typedef struct { int id, h, v, tq; uint32_t w, rows, sw, srows; int16_t *co; } JpComp;      /* w x rows blocks are kept; sw x srows of them are in a scan of this component alone */
typedef struct { int nc, comp[4], td[4], ta[4], ss, se, ah, al; } JpScan;
typedef struct {
    int nc, prog, hm, vm, precise; uint32_t mx, my, every;           /* every: blocks between restart marks */
    uint32_t blocks;
    JpComp c[JP_COMPS]; JpHuff dc[4], ac[4]; uint16_t q[4][64];
} Jpeg;
static const uint8_t jp_zig[64] = {0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
                                   35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
static void jp_free(Jpeg *j) { if (j) for (int k = 0; k < JP_COMPS; k++) free(j->c[k].co); free(j); }

/* ---- markers. -> the marker at *at (fill bytes skipped), its data d[*from .. *to), *at behind it; 0: nothing more; -1: not a JPEG */
static int jp_marker(const uint8_t *d, uint64_t n, uint64_t *at, uint64_t *from, uint64_t *to) {
    uint64_t p = *at;
    if (p == n) return 0;
    if (d[p] != 0xFF) return -1;
    while (p < n && d[p] == 0xFF) p++;
    if (p == n) return -1;
    int m = d[p++];
    *from = *to = p;
    if (m == 0 || m == 1 || (m >= 0xD0 && m <= 0xD7)) return -1;
    if (m != 0xD8 && m != 0xD9) {
        if (n - p < 2) return -1;
        uint32_t len = (uint32_t)d[p] << 8 | d[p + 1];
        if (len < 2 || len > n - p) return -1;
        *from = p + 2; *to = p + len;
        p += len;
    }
    *at = p;
    return m;
}
static int jp_huff(JpHuff *h, const uint8_t *bits, const uint8_t *val, int n) {
    memset(h, 0, sizeof *h);
    uint32_t code = 0; int k = 0;
    for (int l = 1; l <= 16; l++, code <<= 1) {
        h->shift[l] = k - (int32_t)code;
        for (int z = 0; z < bits[l - 1]; z++, k++, code++) {
            if (code >= 1u << l || h->len[val[k]]) return -1;
            h->val[k] = val[k]; h->code[val[k]] = (uint16_t)code; h->len[val[k]] = (uint8_t)l;
            if (l <= 8) for (uint32_t x = 0; x < 1u << (8 - l); x++) h->look[(code << (8 - l)) + x] = (uint16_t)(l << 8 | val[k]);
        }
        h->top[l] = (int32_t)code;                                   /* codes of l bits are below this */
    }
    h->n = n;
    return 0;
}
/* tables and sizes; first: also the frame, else frames are skipped. 0, or -1: not of a kind that is done here */
static int jp_tables(Jpeg *j, int m, const uint8_t *d, uint64_t n, int first) {
    if (m == 0xC4) {
        while (n) {
            if (n < 17 || (d[0] >> 4) > 1 || (d[0] & 15) > 3) return -1;
            int s = 0;
            for (int k = 1; k <= 16; k++) s += d[k];
            if (s > 256 || (uint64_t)s + 17 > n || jp_huff((d[0] >> 4 ? j->ac : j->dc) + (d[0] & 15), d + 1, d + 17, s)) return -1;
            d += 17 + s; n -= 17 + (uint64_t)s;
        }
    } else if (m == 0xDB) {
        while (n) {
            int w = d[0] >> 4, t = d[0] & 15;
            if (w > 1 || t > 3 || n < 1 + 64u * (unsigned)(w + 1)) return -1;
            for (int k = 0; k < 64; k++) j->q[t][jp_zig[k]] = (uint16_t)(w ? d[1 + 2 * k] << 8 | d[2 + 2 * k] : d[1 + k]);
            d += 1 + 64 * (w + 1); n -= 1 + 64u * (unsigned)(w + 1);
        }
    } else if (m == 0xDD) {
        if (n != 2) return -1;
        j->every = (uint32_t)d[0] << 8 | d[1];
    } else if (m == 0xC0 || m == 0xC1 || m == 0xC2) {
        if (!first) return 0;
        if (j->nc || n < 6 || d[0] != 8 || !d[5] || d[5] > 4 || n != 6 + 3u * d[5]) return -1;
        uint32_t y = (uint32_t)d[1] << 8 | d[2], x = (uint32_t)d[3] << 8 | d[4];
        if (!x || !y) return -1;
        j->prog = m == 0xC2;
        j->nc = d[5];
        for (int k = 0; k < j->nc; k++) {
            JpComp *c = &j->c[k];
            c->id = d[6 + 3 * k]; c->h = d[7 + 3 * k] >> 4; c->v = d[7 + 3 * k] & 15; c->tq = d[8 + 3 * k];
            if (!c->h || c->h > 4 || !c->v || c->v > 4 || c->tq > 3) return -1;
            for (int z = 0; z < k; z++) if (j->c[z].id == c->id) return -1;
            if (c->h > j->hm) j->hm = c->h;
            if (c->v > j->vm) j->vm = c->v;
        }
        j->mx = (x + 8u * (unsigned)j->hm - 1) / (8u * (unsigned)j->hm); j->my = (y + 8u * (unsigned)j->vm - 1) / (8u * (unsigned)j->vm);
        uint64_t all = 0;
        for (int k = 0; k < j->nc; k++) {
            JpComp *c = &j->c[k];
            c->w = j->mx * (unsigned)c->h; c->rows = j->my * (unsigned)c->v;
            c->sw = ((x * (unsigned)c->h + (unsigned)j->hm - 1) / (unsigned)j->hm + 7) / 8; c->srows = ((y * (unsigned)c->v + (unsigned)j->vm - 1) / (unsigned)j->vm + 7) / 8;
            all += (uint64_t)c->w * c->rows;
        }
        if (all > JP_BLOCKS) return -1;
        j->blocks = (uint32_t)all;
    } else if (m >= 0xC3 && m <= 0xCF && m != 0xC8) return -1;       /* arithmetic codes, lossless, 12 bits: left as they are */
    return 0;
}
static int jp_scan_head(const Jpeg *j, const uint8_t *d, uint64_t n, JpScan *s) {
    if (!j->nc || n < 1 || !d[0] || d[0] > j->nc || n != 4 + 2u * d[0]) return -1;
    s->nc = d[0];
    for (int k = 0; k < s->nc; k++) {
        s->comp[k] = -1;
        for (int z = 0; z < j->nc; z++) if (j->c[z].id == d[1 + 2 * k]) s->comp[k] = z;
        for (int z = 0; z < k; z++) if (s->comp[z] == s->comp[k]) return -1;
        s->td[k] = d[2 + 2 * k] >> 4; s->ta[k] = d[2 + 2 * k] & 15;
        if (s->comp[k] < 0 || s->td[k] > 3 || s->ta[k] > 3) return -1;
    }
    d += 1 + 2 * s->nc;
    s->ss = d[0]; s->se = d[1]; s->ah = d[2] >> 4; s->al = d[2] & 15;
    if (!j->prog) return s->ss == 0 && s->se == 63 && !d[2] ? 0 : -1;
    return s->se > 63 || s->ss > s->se || s->al > 13 || (s->ah && s->ah != s->al + 1) || (!s->ss && s->se) || (s->ss && s->nc != 1) ? -1 : 0;
}

/* ---- the bits of a scan, both ways */
typedef struct { const uint8_t *p, *end; uint64_t acc; int n, over; } JpIn;
typedef struct { uint8_t *p, *end; uint64_t acc; int n, bad; } JpOut;
static inline void jp_fill(JpIn *b) {
    while (b->n <= 56) {
        unsigned x = 0;
        if (b->p < b->end && (b->p[0] != 0xFF || (b->p + 1 < b->end && !b->p[1]))) { x = b->p[0]; b->p += x == 0xFF ? 2 : 1; }
        else b->over += 8;                                           /* a mark or the end: zeros */
        b->acc |= (uint64_t)x << (56 - b->n); b->n += 8;
    }
}
static inline uint32_t jp_get(JpIn *b, int n) { if (!n) return 0; if (b->n < n) jp_fill(b); uint32_t v = (uint32_t)(b->acc >> (64 - n)); b->acc <<= n; b->n -= n; return v; }
static inline int jp_sym(JpIn *b, const JpHuff *h) {
    if (b->n < 16) jp_fill(b);
    unsigned x = h->look[b->acc >> 56];
    if (x) { b->acc <<= x >> 8; b->n -= (int)(x >> 8); return (int)(x & 255); }
    for (int l = 9; l <= 16; l++) { int32_t c = (int32_t)(b->acc >> (64 - l)); if (c < h->top[l]) { b->acc <<= l; b->n -= l; return h->val[(c + h->shift[l]) & 255]; } }
    return -1;
}
static inline void jp_put(JpOut *o, uint32_t v, int n) {
    o->acc = o->acc << n | v; o->n += n;
    while (o->n >= 8) {
        uint8_t x = (uint8_t)(o->acc >> (o->n - 8));
        if (o->end - o->p < 2) { o->bad = 1; o->n = 0; return; }
        *o->p++ = x; if (x == 0xFF) *o->p++ = 0;
        o->n -= 8;
    }
}
static inline void jp_code(JpOut *o, const JpHuff *h, int s) { if (!h->len[s]) { o->bad = 1; return; } jp_put(o, h->code[s], h->len[s]); }
static inline int jp_bits(uint32_t v) { return v ? 32 - __builtin_clz(v) : 0; }
static inline int32_t jp_signed(uint32_t v, int n) { return n && v < 1u << (n - 1) ? (int32_t)v - (1 << n) + 1 : (int32_t)v; }
typedef struct { uint32_t run, nb; uint8_t bit[1100]; const JpHuff *h; } JpEob;      /* progressive: blocks that end here, and their waiting correction bits */
static void jp_eob(JpOut *o, JpEob *e) {
    if (e->run) { int n = jp_bits(e->run) - 1; jp_code(o, e->h, n << 4); if (n) jp_put(o, e->run & ((1u << n) - 1), n); e->run = 0; }
    for (uint32_t k = 0; k < e->nb; k++) jp_put(o, e->bit[k], 1);
    e->nb = 0;
}
static int jp_block_in(JpIn *b, const Jpeg *j, const JpScan *s, int k, int16_t *co, int32_t *pred, uint32_t *run) {
    const JpHuff *dc = &j->dc[s->td[k]], *ac = &j->ac[s->ta[k]];
    int at = s->ss;
    if (!at) {
        if (s->ah) { if (jp_get(b, 1)) co[0] = (int16_t)(co[0] | 1 << s->al); return 0; }
        int n = jp_sym(b, dc);
        if (n < 0 || n > 15) return -1;
        *pred += jp_signed(jp_get(b, n), n);
        if (*pred < -32768 || *pred > 32767) return -1;
        int32_t v = *pred * (1 << s->al);
        if (v < -8191 || v > 8191) return -1;
        co[0] = (int16_t)v;
        if (j->prog) return 0;
        at = 1;
    }
    if (!s->ah) {
        if (*run) { --*run; return 0; }
        for (; at <= s->se; at++) {
            int x = jp_sym(b, ac);
            if (x < 0) return -1;
            int r = x >> 4, n = x & 15;
            if (!n) {
                if (r == 15) { at += 15; continue; }
                if (!j->prog && r) return -1;
                *run = (1u << r) - 1 + (r ? jp_get(b, r) : 0);
                return 0;
            }
            at += r;
            if (at > s->se) return -1;
            int32_t v = jp_signed(jp_get(b, n), n) * (1 << s->al);
            if (v < -2047 || v > 2047) return -1;
            co[jp_zig[at]] = (int16_t)v;
        }
        return at == s->se + 1 ? 0 : -1;
    }
    int up = 1 << s->al;                                             /* a second look at coefficients: one more bit of each */
#define JP_FIX(p) do { if (jp_get(b, 1)) *(p) = (int16_t)(*(p) > 0 ? *(p) + up : *(p) - up); if (*(p) > 2047 || *(p) < -2047) return -1; } while (0)
    if (!*run) for (; at <= s->se; at++) {
        int x = jp_sym(b, ac), v = 0;
        if (x < 0 || (x & 15) > 1) return -1;
        int r = x >> 4;
        if (x & 15) v = jp_get(b, 1) ? up : -up;
        else if (r < 15) { *run = (1u << r) + (r ? jp_get(b, r) : 0); break; }
        for (; at <= s->se; at++) {
            int16_t *p = &co[jp_zig[at]];
            if (*p) JP_FIX(p); else if (!r--) break;
        }
        if (v) { if (at > s->se || v > 2047 || v < -2047) return -1; co[jp_zig[at]] = (int16_t)v; }
    }
    if (*run) { for (; at <= s->se; at++) { int16_t *p = &co[jp_zig[at]]; if (*p) JP_FIX(p); } --*run; }
    return 0;
}
static void jp_block_out(JpOut *o, const Jpeg *j, const JpScan *s, int k, const int16_t *co, int32_t *pred, JpEob *e) {
    const JpHuff *dc = &j->dc[s->td[k]], *ac = &j->ac[s->ta[k]];
    int at = s->ss, zeros = 0;
    if (!at) {
        int32_t v = co[0] >> s->al;
        if (s->ah) { jp_put(o, (uint32_t)v & 1, 1); return; }
        int32_t d = v - *pred; int n = jp_bits((uint32_t)(d < 0 ? -d : d));
        *pred = v;
        jp_code(o, dc, n);
        if (n) jp_put(o, (uint32_t)(d < 0 ? d + (1 << n) - 1 : d), n);
        if (j->prog) return;
        at = 1;
    }
    e->h = ac;
    if (!s->ah) {
        for (; at <= s->se; at++) {
            int v = co[jp_zig[at]], a = (v < 0 ? -v : v) >> s->al;
            if (!a) { zeros++; continue; }
            jp_eob(o, e);
            for (; zeros > 15; zeros -= 16) jp_code(o, ac, 0xF0);
            int n = jp_bits((uint32_t)a);
            jp_code(o, ac, zeros << 4 | n);
            jp_put(o, (uint32_t)(v < 0 ? (1 << n) - 1 - a : a), n);
            zeros = 0;
        }
        if (zeros) { if (!j->prog) jp_code(o, ac, 0); else if (++e->run == 0x7FFF) jp_eob(o, e); }
        return;
    }
    int last = 0; uint32_t from = e->nb, nb = 0;                     /* last: the last coefficient that is new in this scan */
    for (int z = at; z <= s->se; z++) { int v = co[jp_zig[z]]; if ((v < 0 ? -v : v) >> s->al == 1) last = z; }
    for (; at <= s->se; at++) {
        int v = co[jp_zig[at]], a = (v < 0 ? -v : v) >> s->al;
        if (!a) { zeros++; continue; }
        while (zeros > 15 && at <= last) {
            e->nb = from; jp_eob(o, e); jp_code(o, ac, 0xF0); zeros -= 16;
            for (uint32_t z = 0; z < nb; z++) jp_put(o, e->bit[from + z], 1);
            from = nb = 0;
        }
        if (a > 1) { e->bit[from + nb++] = a & 1; continue; }
        e->nb = from; jp_eob(o, e); jp_code(o, ac, zeros << 4 | 1); jp_put(o, v > 0, 1);
        for (uint32_t z = 0; z < nb; z++) jp_put(o, e->bit[from + z], 1);
        from = nb = 0; zeros = 0;
    }
    e->nb = from + nb;
    if (zeros || nb) { if (++e->run == 0x7FFF || e->nb > 937) jp_eob(o, e); }
}
/* one scan: from its bits into the coefficients (b), or back (o). pad: the bit that fills the last byte; -1: not known yet */
static int jp_scan(Jpeg *j, const JpScan *s, JpIn *b, JpOut *o, int *pad) {
    int32_t pred[4] = {0}; uint32_t run = 0;
    JpEob *e = o ? (JpEob *)calloc(1, sizeof *e) : NULL;
    if (o && !e) return -1;
    const JpComp *one = &j->c[s->comp[0]];
    uint32_t units = s->nc == 1 ? one->sw * one->srows : j->mx * j->my, mark = 0;
    int bad = 0;
    for (uint32_t u = 0; u <= units && !bad; u++) {
        if (u == units || (j->every && u && u % j->every == 0)) {    /* fill the byte; a restart mark */
            if (b) {
                int have = b->n & 7, x = have ? (int)(b->acc >> (64 - have)) : 0;
                if (have && *pad < 0) *pad = x & 1;
                jp_fill(b);
                if (run || b->n < b->over || b->n - b->over > 7) bad = 1;      /* nothing but the filled byte may be left */
                if (u < units && !bad) { if (b->end - b->p < 2 || b->p[0] != 0xFF || b->p[1] != 0xD0 + (mark & 7)) bad = 1; else b->p += 2; }
                b->acc = 0; b->n = b->over = 0;
            } else {
                jp_eob(o, e);
                if (o->n) jp_put(o, *pad ? (1u << (8 - o->n)) - 1 : 0, 8 - o->n);
                o->acc = 0;
                if (u < units) { if (o->end - o->p < 2) o->bad = 1; else { *o->p++ = 0xFF; *o->p++ = (uint8_t)(0xD0 + (mark & 7)); } }
            }
            mark++;
            memset(pred, 0, sizeof pred);
            if (u == units) break;
        }
        for (int k = 0; k < s->nc && !bad; k++) {
            const JpComp *c = &j->c[s->comp[k]];
            int h = s->nc == 1 ? 1 : c->h, v = s->nc == 1 ? 1 : c->v; uint32_t line = s->nc == 1 ? c->sw : j->mx, x = u % line * (unsigned)h, y = u / line * (unsigned)v;
            for (int z = 0; z < h * v && !bad; z++) {
                int16_t *co = c->co + 64 * ((uint64_t)(y + (unsigned)(z / h)) * c->w + x + (unsigned)(z % h));
                if (b) bad = jp_block_in(b, j, s, k, co, &pred[k], &run) != 0 || b->over > b->n; else jp_block_out(o, j, s, k, co, &pred[k], e);
            }
        }
        if (o && o->bad) bad = 1;
    }
    free(e);
    return bad ? -1 : 0;
}

/* ---- the model: every yes/no question about a coefficient is guessed by several counters, mixed by two small networks, then range coded */
enum { JP_CTX = 6, JP_IN = JP_CTX + 1, JP_SLOTS = 1 << 18, JP_SIGN = 15 };
typedef struct {
    int enc, bad; uint8_t *p, *end; const uint8_t *r, *rend; uint32_t lo, hi, x;
    int16_t stretch[4096]; uint16_t squash[4096]; int32_t rate[256];
    void *own; uint32_t *t, *at[JP_CTX];                                        /* the counters (stored xor 2^31: fresh memory is an even chance), and those of the question being asked */
    int32_t w1[2][66][64][JP_IN];      /* by coefficient (64, 65: the two kinds of counts) and question */
    uint32_t low[2][64][16][8], flat[2][64][16];
} JpModel;
static JpModel *jp_model(void) {
    JpModel *m = (JpModel *)calloc(1, sizeof *m);
    if (!m) return NULL;
    m->own = calloc(JP_CTX * (size_t)JP_SLOTS + 16, 4);
    if (!m->own) { free(m); return NULL; }
    m->t = (uint32_t *)(((uintptr_t)m->own + 63) & ~(uintptr_t)63);       /* 16 counters fill one cache line */
    tx_curves(m->squash, m->stretch, m->rate);
    for (int32_t *p = &m->w1[0][0][0][0]; p < &m->w1[0][0][0][0] + sizeof m->w1 / 4; p++) *p = 10000;
    m->hi = 0xFFFFFFFFu;
    return m;
}
static void jp_model_free(JpModel *m) { if (m) { free(m->own); free(m); } }
static inline int jp_sq(const JpModel *m, int x) { return m->squash[x + 2048]; }      /* x: -2047 .. 2047 */
static inline int jp_code1(JpModel *m, uint32_t p, int bit) {         /* p: the chance of a 1 in 1/65536 */
    uint32_t mid = m->lo + (uint32_t)(((uint64_t)(m->hi - m->lo) * p) >> 16);
    if (!m->enc) bit = m->x <= mid;
    if (bit) m->hi = mid; else m->lo = mid + 1;
    while (!((m->lo ^ m->hi) >> 24)) {
        if (m->enc) { if (m->p < m->end) *m->p++ = (uint8_t)(m->hi >> 24); else m->bad = 1; }
        else { m->x = m->x << 8 | (m->r < m->rend ? *m->r : 0); if (m->r - m->rend < 8) m->r++; }
        m->lo <<= 8; m->hi = m->hi << 8 | 255;
    }
    return bit;
}
static inline void jp_learn(uint32_t *c, int bit, const int32_t *rate, uint32_t limit) {      /* shifts round down */
    uint32_t v = *c ^ 1u << 31, n = v & 1023; int32_t p = (int32_t)(v >> 10);
    p += (int32_t)(((int64_t)((bit << 22) - bit - p) * rate[n]) >> 16);
    *c = ((uint32_t)p << 10 | (n + (n < limit))) ^ 1u << 31;
}
static inline int jp_one(JpModel *m, uint32_t *c, int bit) {
    uint32_t p = (*c ^ 1u << 31) >> 16;
    bit = jp_code1(m, p < 64 ? 64 : p > 65472 ? 65472 : p, bit);
    jp_learn(c, bit, m->rate, 250);
    return bit;
}
static inline int jp_mix(JpModel *m, int node, int32_t *w, int bit) {
    int32_t in[JP_IN];
    int64_t s = 0;
    for (int k = 0; k < JP_CTX; k++) in[k] = m->stretch[(m->at[k][node] ^ 1u << 31) >> 20];
    in[JP_CTX] = 256;
    for (int k = 0; k < JP_IN; k++) s += (int64_t)in[k] * w[k];
    s >>= 16;
    int p = jp_sq(m, s > 2047 ? 2047 : s < -2047 ? -2047 : (int)s);
    bit = jp_code1(m, (uint32_t)(p < 1 ? 1 : p) * 16, bit);
    int e = ((bit << 12) - p) * 12;
    for (int k = 0; k < JP_IN; k++) w[k] += (in[k] * e + 8192) >> 14;
    for (int k = 0; k < JP_CTX; k++) jp_learn(&m->at[k][node], bit, m->rate, 250);
    return bit;
}
/* counter group k for what is known (a: below 2^28); room: 16 or 64 questions */
static inline void jp_ctx(JpModel *m, int k, uint32_t a, uint32_t room) {
    a = (a + 1) * 0x9E3779B1u; a ^= a >> 15; a *= 0x85EBCA77u; a ^= a >> 13;
    m->at[k] = m->t + (size_t)k * JP_SLOTS + (a & (JP_SLOTS - room));
    V9_PREFETCH(m->at[k]);
}
static inline uint32_t jp_level(int64_t v) {                          /* 0 .. 15: 0 to 4 as they are, then two steps for every power of two */
    if (v < 0) v = -v;
    if (v < 5) return (uint32_t)v;
    if (v > 127) return 15;
    int n = jp_bits((uint32_t)v);
    return (uint32_t)(2 * n - 1) + ((uint32_t)v >> (n - 2) & 1);
}
static inline uint32_t jp_sgn(int64_t v) { return v < 0 ? 1 : v > 0 ? 2 : 0; }
/* a number: how many bits it has (asked one by one), its sign, the bits below the first */
static inline int jp_number(JpModel *m, int cls, int pos, int most, int val) {
    int a = val < 0 ? -val : val, n = m->enc ? jp_bits((uint32_t)a) : 0, k = 0;
    while (k < most && jp_mix(m, k, m->w1[cls][pos][k], k < n)) k++;
    if (!k) return 0;
    int neg = jp_mix(m, JP_SIGN, m->w1[cls][pos][JP_SIGN], val < 0), got = 1;
    for (int b = k - 2; b >= 0; b--) got = got << 1 | jp_one(m, k - 2 - b < 3 ? &m->low[cls][pos][k][got & 7] : &m->flat[cls][pos][b], a >> b & 1);
    return neg ? -got : got;
}
/* a count of `bits` bits, high bit first */
static inline int jp_count(JpModel *m, int cls, int pos, int bits, int val) {
    int x = 1;
    for (int b = bits - 1; b >= 0; b--) x = x << 1 | jp_mix(m, x, m->w1[cls][pos][x], val >> b & 1);
    return x - (1 << bits);
}
static inline int jp_abs(int v) { return v < 0 ? -v : v; }
static const int32_t jp_cos[8] = {5793, 8035, 7568, 6811, 5793, 4551, 3135, 1598};      /* 8192 cos(k pi / 16), the first / sqrt 2 */
/* coefficient b[0] of a line of 8 (step apart), so that the edge to the block with the line n is smooth: both sides of the edge have the same value */
static inline int jp_smooth(const int16_t *b, const int16_t *n, const uint16_t *q, int step) {
    int64_t s = (int64_t)jp_cos[0] * n[0] * q[0];
    for (int u = 1; u < 8; u++) { int64_t c = (int64_t)jp_cos[u] * q[u * step]; s += (u & 1 ? -c : c) * n[u * step] - c * b[u * step]; }
    int64_t d = (int64_t)jp_cos[0] * (q[0] ? q[0] : 1);
    s = (s + (s < 0 ? -d / 2 : d / 2)) / d;
    return s > 8191 ? 8191 : s < -8191 ? -8191 : (int)s;
}
static void jp_blocks(JpModel *m, Jpeg *j) {
    uint8_t *cnt[JP_COMPS] = {0}; int16_t *off[JP_COMPS] = {0};       /* of every block: coefficients that are not 0 away from the edges; how wrong the guess of the mean was */
    static const int16_t none[64];
    for (int ci = 0; ci < j->nc && !m->bad; ci++) {
        const JpComp *c = &j->c[ci], *o = ci == 2 ? &j->c[1] : NULL;  /* the second colour looks at the first */
        int cls = ci == 1 || ci == 2;
        if (o && (o->w != c->w || o->rows != c->rows)) o = NULL;
        const uint16_t *q = j->q[c->tq];
        uint64_t all = (uint64_t)c->w * c->rows;
        cnt[ci] = (uint8_t *)calloc(all, 1); off[ci] = (int16_t *)calloc(all, 2);
        if (!cnt[ci] || !off[ci]) { m->bad = 1; break; }
        for (uint64_t at = 0; at < all && !m->bad; at++) {
            uint64_t w = c->w; int x = at % w != 0, y = at >= w, r = y && at % w + 1 < w;
            int16_t *b = c->co + 64 * at, *e = off[ci] + at; uint8_t *z = cnt[ci] + at;
            const int16_t *A = y ? b - 64 * w : none, *L = x ? b - 64 : none, *D = x && y ? A - 64 : none, *R = r ? A + 64 : none, *O = o ? o->co + 64 * at : none;
            int na = y ? *(z - w) : x ? z[-1] : 0, nl = x ? z[-1] : na, around = (na + nl + 1) / 2, no = o ? cnt[1][at] + 1 : 0, n = 0;
            int16_t t[64] = {0};                                     /* writing: the block; b fills up as it does when reading, so both know the same */
            if (m->enc) { memcpy(t, b, sizeof t); memset(b, 0, sizeof t); for (int p = 9; p < 64; p++) n += (p & 7) && t[p]; }
            uint32_t id = (uint32_t)(cls << 7 | 1 << 6);
            int nd = x && y ? *(z - w - 1) : around, nr = r ? *(z - w + 1) : around;
            jp_ctx(m, 0, id | (uint32_t)around << 8, 64);
            jp_ctx(m, 1, id | jp_level(na) << 8 | jp_level(nl) << 12 | 1u << 24, 64);
            jp_ctx(m, 2, id | (uint32_t)((na + nl + nd + nr + 2) / 4) << 8 | (uint32_t)(o ? jp_level(no) : 0) << 16 | 2u << 24, 64);
            jp_ctx(m, 3, id | (uint32_t)no << 8 | jp_level(around) << 16 | 3u << 24, 64);
            jp_ctx(m, 4, id | (uint32_t)nl << 8 | 4u << 24, 64);
            jp_ctx(m, 5, id | (uint32_t)na << 8 | 5u << 24, 64);
            n = jp_count(m, cls, 64, 6, n);
            if (n > 49) { m->bad = 1; break; }
            *z = (uint8_t)n;
            int left = n; uint32_t full = jp_level(n);
            for (int k = 1; k < 64 && left; k++) {
                int p = jp_zig[k];
                if (p < 8 || !(p & 7)) continue;
                int a = jp_abs(A[p]), l = jp_abs(L[p]), near = (13 * (a + l) + 6 * (jp_abs(D[p]) + jp_abs(R[p])) + 8) / 16;
                int up = p > 15 ? jp_abs(b[p - 8]) : 0, side = (p & 7) > 1 ? jp_abs(b[p - 1]) : 0, corner = p > 15 && (p & 7) > 1 ? jp_abs(b[p - 9]) : 0;
                int in = 2 * (up + side) + corner, more = (p > 23 ? jp_abs(b[p - 16]) : 0) + ((p & 7) > 2 ? jp_abs(b[p - 2]) : 0) + (p > 15 && (p & 7) < 7 ? jp_abs(b[p - 7]) : 0) + (p < 56 && (p & 7) > 1 ? jp_abs(b[p + 7]) : 0);
                int beyond = (p < 56 ? jp_abs(A[p + 8]) + jp_abs(L[p + 8]) : 0) + ((p & 7) < 7 ? jp_abs(A[p + 1]) + jp_abs(L[p + 1]) : 0) + jp_abs(A[p - 8]) + jp_abs(L[p - 8]) + jp_abs(A[p - 1]) + jp_abs(L[p - 1]);
                uint32_t i = (uint32_t)(cls << 6 | p), ln = jp_level(left);
                jp_ctx(m, 0, i | jp_level(near) << 8 | ln << 12, 16);
                jp_ctx(m, 1, i | jp_level(in) << 8 | ln << 12 | jp_level(more) << 16 | 1u << 24, 16);
                jp_ctx(m, 2, i | jp_level(a) << 8 | jp_level(l) << 12 | jp_level(jp_abs(D[p]) + jp_abs(R[p])) << 16 | 2u << 24, 16);
                jp_ctx(m, 3, i | (uint32_t)left << 8 | full << 16 | 3u << 24, 16);
                jp_ctx(m, 4, i | (o ? jp_level(O[p]) : jp_level(beyond)) << 8 | jp_level(near + in) << 12 | jp_sgn(O[p]) << 16 | 4u << 24, 16);
                jp_ctx(m, 5, i | jp_level(beyond + in + more + near) << 8 | jp_level(around) << 12 | ln << 16 | 5u << 24, 16);
                b[p] = (int16_t)jp_number(m, cls, p, 11, t[p]);
                left -= b[p] != 0;
            }
            if (left) { m->bad = 1; break; }
            for (int way = 0; way < 2; way++) {                       /* the first row, then the first column */
                int step = way ? 8 : 1, other = way ? 1 : 8, ne = 0, ea = 0, el = 0, eo = 0;
                const int16_t *N = way ? L : A; int have = way ? x : y;
                for (int k = step; k < 8 * step; k += step) { ne += t[k] != 0; ea += A[k] != 0; el += L[k] != 0; eo += O[k] != 0; }
                id = (uint32_t)(cls << 7 | 1 << 6 | 1 << 5 | way);
                jp_ctx(m, 0, id | (uint32_t)(ea << 3 | el) << 8, 16);
                jp_ctx(m, 1, id | (uint32_t)n << 8 | 1u << 24, 16);
                jp_ctx(m, 2, id | (uint32_t)(ea + el) << 8 | full << 12 | 2u << 24, 16);
                jp_ctx(m, 3, id | (uint32_t)eo << 8 | full << 12 | 3u << 24, 16);
                int got = 0; if (way) for (int k = 1; k < 8; k++) got += b[k] != 0;
                jp_ctx(m, 4, id | (uint32_t)got << 8 | full << 12 | 4u << 24, 16);
                jp_ctx(m, 5, id | (uint32_t)got << 8 | (uint32_t)(way ? el : ea) << 12 | jp_level(n) << 16 | 5u << 24, 16);
                ne = jp_count(m, cls, 65, 3, ne);
                left = ne;
                for (int k = 1; k < 8 && left; k++) {
                    int p = k * step, g = have ? jp_smooth(b + p, N + p, q + p, other) : 0;
                    int near = (13 * (jp_abs(A[p]) + jp_abs(L[p])) + 6 * (jp_abs(D[p]) + jp_abs(R[p])) + 8) / 16, before = k > 1 ? jp_abs(b[p - step]) : 0, in = jp_abs(b[p + other]) + before, fine = jp_abs(g) > 40 ? 40 + (int)jp_level(g) : jp_abs(g);
                    uint32_t i = (uint32_t)(cls << 6 | p), s = jp_sgn(g), l = (uint32_t)left;
                    jp_ctx(m, 0, i | jp_level(g) << 8 | l << 12 | s << 16, 16);
                    jp_ctx(m, 1, i | jp_level(near) << 8 | l << 12 | 1u << 24, 16);
                    jp_ctx(m, 2, i | jp_level(g) << 8 | jp_level(in) << 12 | s << 16 | 2u << 24, 16);
                    jp_ctx(m, 3, i | l << 8 | full << 12 | jp_level(jp_abs(A[p]) + jp_abs(L[p])) << 16 | 3u << 24, 16);
                    jp_ctx(m, 4, i | jp_level(o ? O[p] : near + in) << 8 | jp_level(g) << 12 | jp_sgn(O[p]) << 16 | s << 18 | 4u << 24, 16);
                    jp_ctx(m, 5, i | (uint32_t)fine << 8 | s << 14 | jp_level(near) << 16 | 5u << 24, 16);
                    b[p] = (int16_t)jp_number(m, cls, p, 11, t[p]);
                    left -= b[p] != 0;
                }
                if (left) { m->bad = 1; break; }
            }
            if (m->bad) break;
            /* the mean, last */
            int ga = y ? jp_smooth(b, A, q, 8) : 0, gl = x ? jp_smooth(b, L, q, 1) : ga, wide, g, wa = y ? *(e - w) : 0, wl = x ? e[-1] : 0, wo = o ? off[1][at] : 0;
            if (!y) ga = gl;
            g = (ga + gl) / 2; wide = jp_abs(ga - gl);
            uint32_t i = (uint32_t)(cls << 6);
            jp_ctx(m, 0, i | jp_level(wide) << 8 | full << 12, 16);
            jp_ctx(m, 1, i | jp_level(wa) << 8 | jp_level(wl) << 12 | jp_sgn(wa) << 16 | jp_sgn(wl) << 18 | 1u << 24, 16);
            jp_ctx(m, 2, i | jp_level(wide) << 8 | jp_level(jp_abs(wa) + jp_abs(wl)) << 12 | 2u << 24, 16);
            jp_ctx(m, 3, i | jp_level(wo) << 8 | jp_sgn(wo) << 12 | jp_level(wide) << 16 | 3u << 24, 16);
            jp_ctx(m, 4, i | (uint32_t)n << 8 | 4u << 24, 16);
            jp_ctx(m, 5, i | jp_level(jp_abs(b[1]) + jp_abs(b[8])) << 8 | jp_level(wide) << 12 | jp_sgn(ga - gl) << 16 | 5u << 24, 16);
            int d = jp_number(m, cls, 0, 15, t[0] - g);
            if (d > 16382 || d < -16382) { m->bad = 1; break; }
            b[0] = (int16_t)(g + d); *e = (int16_t)d;
        }
    }
    for (int k = 0; k < JP_COMPS; k++) { free(cnt[k]); free(off[k]); }
}

/* ---- the stored form: 'J', bit 0: what fills the last byte of a scan; then sizes as varints: of the file, of the headers, of the packed headers; the packed headers
 * (all of the file but the bits of its scans, zstd after jp_dict), the coded coefficients */
enum { JP_DICT = 51 * 128 + 416 };
static void jp_dict(uint8_t *d) {                                     /* the tables most files have */
    static const uint8_t y[64] = {16, 11, 12, 14, 12, 10, 16, 14, 13, 14, 18, 17, 16, 19, 24, 40, 26, 24, 22, 22, 24, 49, 35, 37, 29, 40, 58, 51, 61, 60, 57, 51, 56, 55, 64, 72, 92, 78, 64, 68, 87, 69, 55, 56, 80, 109, 81, 87, 95, 98, 103, 104, 103, 62, 77, 113, 121, 112, 100, 120, 92, 101, 103, 99};
    static const uint8_t c[64] = {17, 18, 18, 24, 21, 24, 47, 26, 26, 47, 99, 66, 56, 66, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99};
    static const uint8_t codes[416] = {
        0, 0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 16, 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 125, 1, 2, 3, 0, 4, 17, 5, 18, 33, 49, 65, 6, 19, 81, 97, 7, 34, 113, 20, 50, 129, 145, 161, 8, 35, 66, 177, 193, 21, 82, 209, 240, 36, 51, 98, 114, 130, 9, 10, 22, 23, 24, 25, 26, 37, 38, 39, 40, 41, 42, 52, 53, 54, 55, 56, 57, 58, 67, 68, 69, 70, 71, 72, 73, 74, 83, 84, 85, 86, 87, 88, 89, 90, 99, 100, 101, 102, 103, 104, 105, 106, 115, 116, 117, 118, 119, 120, 121, 122, 131, 132, 133, 134, 135, 136, 137, 138, 146, 147, 148, 149, 150, 151, 152, 153, 154, 162, 163, 164, 165, 166, 167, 168, 169, 170, 178, 179, 180, 181, 182, 183, 184, 185, 186, 194, 195, 196, 197, 198, 199, 200, 201, 202, 210, 211, 212, 213, 214, 215, 216, 217, 218, 225, 226, 227, 228, 229, 230, 231, 232, 233, 234, 241, 242, 243, 244, 245, 246, 247, 248, 249, 250, 1, 0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 17, 0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 119, 0, 1, 2, 3, 17, 4, 5, 33, 49, 6, 18, 65, 81, 7, 97, 113, 19, 34, 50, 129, 8, 20, 66, 145, 161, 177, 193, 9, 35, 51, 82, 240, 21, 98, 114, 209, 10, 22, 36, 52, 225, 37, 241, 23, 24, 25, 26, 38, 39, 40, 41, 42, 53, 54, 55, 56, 57, 58, 67, 68, 69, 70, 71, 72, 73, 74, 83, 84, 85, 86, 87, 88, 89, 90, 99, 100, 101, 102, 103, 104, 105, 106, 115, 116, 117, 118, 119, 120, 121, 122, 130, 131, 132, 133, 134, 135, 136, 137, 138, 146, 147, 148, 149, 150, 151, 152, 153, 154, 162, 163, 164, 165, 166, 167, 168, 169, 170, 178, 179, 180, 181, 182, 183, 184, 185, 186, 194, 195, 196, 197, 198, 199, 200, 201, 202, 210, 211, 212, 213, 214, 215, 216, 217, 218, 226, 227, 228, 229, 230, 231, 232, 233, 234, 242, 243, 244, 245, 246, 247, 248, 249, 250};
    for (int k = 0; k < 51; k++) for (int z = 0; z < 128; z++) {      /* the tables of quality 50 .. 100 */
        int v = ((z < 64 ? y[z] : c[z - 64]) * (200 - 2 * (50 + k)) + 50) / 100;
        *d++ = (uint8_t)(v < 1 ? 1 : v > 255 ? 255 : v);
    }
    memcpy(d, codes, sizeof codes);
}
static inline int jp_varint(const uint8_t **p, const uint8_t *end, uint64_t *v) {
    *v = 0;
    for (int s = 0; s < 35; s += 7) { if (*p == end) return -1; uint8_t x = *(*p)++; *v |= (uint64_t)(x & 127) << s; if (x < 128) return 0; }
    return -1;
}
static int jp_planes(Jpeg *j) { for (int k = 0; k < j->nc; k++) if (!(j->c[k].co = (int16_t *)calloc((size_t)j->c[k].w * j->c[k].rows, 128))) return -1; return j->nc ? 0 : -1; }
/* the frame and all tables of the headers: what the model needs. The tables are read again, in turn, for the scans */
static Jpeg *jp_head(const uint8_t *h, uint64_t n) {
    Jpeg *j = (Jpeg *)calloc(1, sizeof *j);
    uint64_t at = 0, from, to; int m;
    if (!j) return NULL;
    while ((m = jp_marker(h, n, &at, &from, &to)) > 0 && m != 0xD9) if (jp_tables(j, m, h + from, to - from, 1)) { m = -1; break; }
    if (m < 0 || jp_planes(j)) { jp_free(j); return NULL; }
    return j;
}
/* the headers and the coefficients -> the file. 0: exactly n bytes */
static int jp_write(Jpeg *j, const uint8_t *h, uint64_t hn, int pad, uint8_t *out, uint64_t n) {
    uint64_t at = 0, from, to, done = 0; int m;
    JpOut o = {out, out + n, 0, 0, 0};
    j->every = 0; memset(j->dc, 0, sizeof j->dc); memset(j->ac, 0, sizeof j->ac);
    while ((m = jp_marker(h, hn, &at, &from, &to)) > 0) {
        if (m == 0xD9) at = hn;
        if (at - done > (uint64_t)(o.end - o.p)) return -1;
        memcpy(o.p, h + done, at - done); o.p += at - done; done = at;
        if (m == 0xD9) break;
        if (jp_tables(j, m, h + from, to - from, 0)) return -1;
        JpScan s;
        if (m == 0xDA && (jp_scan_head(j, h + from, to - from, &s) || jp_scan(j, &s, NULL, &o, &pad))) return -1;
    }
    return m >= 0 && o.p == o.end ? 0 : -1;
}
int w5_jpeg_size(const uint8_t *p, uint64_t n, uint64_t *size) { const uint8_t *at = p + 2; return n < 5 || p[0] != 'J' || p[1] > 1 || jp_varint(&at, p + n, size) || *size > 1u << 30 ? -1 : 0; }
int w5_jpeg_unpack(const uint8_t *p, uint64_t n, uint8_t *out, uint64_t size) {
    const uint8_t *at = p + 2, *end = p + n;
    uint64_t want, hn, hz;
    if (w5_jpeg_size(p, n, &want) || want != size || jp_varint(&at, end, &want) || jp_varint(&at, end, &hn) || jp_varint(&at, end, &hz) || hn > size || hz > (uint64_t)(end - at)) return -1;
    uint8_t *h = (uint8_t *)malloc(hn + 1), *dict = (uint8_t *)malloc(JP_DICT);
    ZSTD_DCtx *dc = ZSTD_createDCtx();
    Jpeg *j = NULL; JpModel *m = NULL; int rc = -1;
    if (!h || !dict || !dc) goto out;
    jp_dict(dict);
    if (ZSTD_decompress_usingDict(dc, h, hn, at, hz, dict, JP_DICT) != hn) goto out;
    at += hz;
    if (!(j = jp_head(h, hn)) || j->blocks > 4096 + 64 * size || !(m = jp_model())) goto out;
    m->r = at; m->rend = end;
    for (int k = 0; k < 4; k++) { m->x = m->x << 8 | (m->r < end ? *m->r : 0); m->r++; }
    jp_blocks(m, j);
    if (!m->bad && m->r == end) rc = jp_write(j, h, hn, p[1], out, size);
out:
    free(h); free(dict); ZSTD_freeDCtx(dc); jp_free(j); jp_model_free(m);
    return rc;
}
/* a JPEG file -> its smaller form in *out (malloc); -1: not a JPEG of the kinds done here, damaged, or not smaller */
int64_t w5_jpeg_pack(const uint8_t *src, uint64_t n, uint8_t **out) {
    *out = NULL;
    if (n < 128 || n > 1u << 30 || src[0] != 0xFF || src[1] != 0xD8) return -1;
    uint8_t *h = (uint8_t *)malloc(n), *dict = (uint8_t *)malloc(JP_DICT), *z = (uint8_t *)malloc(n), *back = NULL;
    Jpeg *j = (Jpeg *)calloc(1, sizeof *j); JpModel *m = NULL;
    uint64_t at = 0, from, to, hn = 0, done = 0; int k, pad = -1; int64_t rc = -1;
    if (!h || !dict || !z || !j) goto out;
    while ((k = jp_marker(src, n, &at, &from, &to)) > 0) {
        if (k == 0xD9) at = n;
        memcpy(h + hn, src + done, at - done); hn += at - done; done = at;
        if (k == 0xD9) break;
        int had = j->nc;
        if ((had && k >= 0xC0 && k <= 0xC2) || jp_tables(j, k, src + from, to - from, 1)) goto out;
        if (!had && j->nc && (j->blocks > 4096 + 64 * n || jp_planes(j))) goto out;
        if (k != 0xDA) continue;
        JpScan s; JpIn b = {src + at, src + n, 0, 0, 0};
        if (jp_scan_head(j, src + from, to - from, &s) || jp_scan(j, &s, &b, NULL, &pad)) goto out;
        done = at = (uint64_t)(b.p - src);
    }
    if (k < 0 || !j->nc || !(m = jp_model())) goto out;
    z[0] = 'J'; z[1] = (uint8_t)(pad != 0);
    uint64_t o = 2, v[3] = {n, hn, 0};
    jp_dict(dict);
    uint64_t zc = ZSTD_compressBound(hn);
    uint8_t *hz = (uint8_t *)malloc(zc);
    if (!hz) goto out;
    int64_t hs = v5_zstd(hz, zc, h, hn, 19, dict, JP_DICT);
    if (hs < 0 || (uint64_t)hs + 32 > n) { free(hz); goto out; }
    v[2] = (uint64_t)hs;
    for (int q = 0; q < 3; q++) { uint64_t x = v[q]; for (; x > 127; x >>= 7) z[o++] = (uint8_t)(x | 128); z[o++] = (uint8_t)x; }
    memcpy(z + o, hz, (size_t)hs); o += (uint64_t)hs; free(hz);
    m->enc = 1; m->p = z + o; m->end = z + n - 4;
    jp_blocks(m, j);
    if (m->bad) goto out;
    for (int q = 0; q < 4; q++) { *m->p++ = (uint8_t)(m->hi >> 24); m->hi <<= 8; }
    o = (uint64_t)(m->p - z);
    jp_model_free(m); m = NULL; jp_free(j); j = NULL;
    if (!(back = (uint8_t *)malloc(n)) || w5_jpeg_unpack(z, o, back, n) || memcmp(back, src, n)) goto out;      /* the proof */
    *out = z; z = NULL; rc = (int64_t)o;
out:
    free(h); free(dict); free(z); free(back); jp_free(j); jp_model_free(m);
    return rc;
}

int v5o_range(const uint8_t *p, uint64_t len, unsigned back, uint8_t *out, uint64_t n) {
    if (len < 5 || p[0]) return -1;
    uint32_t tables = back ? 256 : 1, range = 0xFFFFFFFFu, code = (uint32_t)p[1] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 8 | p[4];
    uint16_t *pr = (uint16_t *)malloc(tables * 256 * sizeof *pr); const uint8_t *end = p + len;
    if (!pr) return -1;
    for (uint32_t k = 0; k < tables * 256; k++) pr[k] = 1024;
    p += 5;
    for (uint64_t i = 0; i < n; i++) {
        uint16_t *t = pr + 256 * (back && i >= back ? out[i - back] : 0); unsigned s = 1;
        while (s < 256) {
            uint32_t bound = (range >> 11) * t[s];
            if (code < bound) { range = bound; t[s] = (uint16_t)(t[s] + ((2048 - t[s]) >> 4)); s = 2 * s; }
            else { range -= bound; code -= bound; t[s] = (uint16_t)(t[s] - (t[s] >> 4)); s = 2 * s + 1; }
            if (range < TOP) { if (p == end) { free(pr); return -1; } range <<= 8; code = code << 8 | *p++; }
        }
        out[i] = (uint8_t)s;
    }
    free(pr);
    return p == end && !code ? 0 : -1;
}
typedef struct { uint64_t low; uint32_t range; uint8_t cache; uint64_t pending; uint8_t *o, *end; } Rc;
static inline int shift_low(Rc *r) {
    if ((uint32_t)r->low < 0xFF000000u || r->low >> 32) {
        if ((uint64_t)(r->end - r->o) < r->pending) return -1;
        uint8_t c = r->cache;
        while (r->pending) { *r->o++ = (uint8_t)(c + (uint8_t)(r->low >> 32)); c = 0xFF; r->pending--; }
        r->cache = (uint8_t)(r->low >> 24);
    }
    r->pending++;
    r->low = (r->low & 0x00FFFFFF) << 8;
    return 0;
}
int64_t v5_range(uint8_t *dst, size_t cap, const uint8_t *src, size_t n, unsigned back) {
    if (!n || n > 32u << 20 || cap < 16 || back > 255) return -1;
    uint32_t tables = back ? 256 : 1; uint16_t *pr = (uint16_t *)malloc(tables * 256 * sizeof *pr);
    Rc r = {0, 0xFFFFFFFFu, 0, 1, dst + 4, dst + cap};
    int bad = !pr;
    for (uint32_t k = 0; pr && k < tables * 256; k++) pr[k] = 1024;
    w32(dst, (uint32_t)n);
    for (size_t i = 0; !bad && i < n; i++) {
        uint16_t *t = pr + 256 * (back && i >= back ? src[i - back] : 0); unsigned s = 1;
        for (int b = 7; b >= 0 && !bad; b--) {
            uint32_t bound = (r.range >> 11) * t[s]; unsigned v = src[i] >> b & 1;
            if (!v) { r.range = bound; t[s] = (uint16_t)(t[s] + ((2048 - t[s]) >> 4)); }
            else { r.low += bound; r.range -= bound; t[s] = (uint16_t)(t[s] - (t[s] >> 4)); }
            s = 2 * s + v;
            if (r.range < TOP) { r.range <<= 8; bad = shift_low(&r); }
        }
    }
    for (int k = 0; k < 5 && !bad; k++) bad = shift_low(&r);
    free(pr);
    return bad ? -1 : r.o - dst;
}

/* ------------------------------------------------------------------ copies: literals and earlier output */

int64_t v5o_copy_size(const uint8_t *const r[4], const uint64_t n[4], const unsigned w[3], uint64_t max) {
    uint64_t m = n[1] / w[0], lits = 0, size = n[0];
    if (n[1] % w[0] || n[2] != m * w[1] || n[3] != m * w[2] || size > max) return -1;
    for (uint64_t i = 0; i < m; i++) {
        lits += rw(r[1] + i * w[0], w[0]); size += rw(r[2] + i * w[1], w[1]);
        if (lits > n[0] || size > max) return -1;
    }
    return (int64_t)size;
}
int v5o_copy(const uint8_t *const r[4], const uint64_t n[4], const unsigned w[3], uint8_t *out, uint64_t size) {
    const uint8_t *lit = r[0]; uint8_t *o = out; uint32_t last[3] = {1, 4, 8};
    uint64_t m = n[1] / w[0];
    for (uint64_t i = 0; i < m; i++) {                                    /* v5o_copy_size has checked all sums */
        uint32_t l = rw(r[1] + i * w[0], w[0]), k = rw(r[2] + i * w[1], w[1]), c = rw(r[3] + i * w[2], w[2]), d = c < 3 ? last[c] : c - 2;
        if (l) { memcpy(o, lit, l); o += l; lit += l; }
        if (c) { if (c != 1) last[2] = last[1]; last[1] = last[0]; last[0] = d; }
        if (d > (uint64_t)(o - out)) return -1;
        if (d >= k) { if (k) memcpy(o, o - d, k); o += k; }
        else for (; k; k--, o++) *o = o[-(ptrdiff_t)d];
    }
    uint64_t rest = (uint64_t)(r[0] + n[0] - lit);
    if (rest) memcpy(o, lit, rest);
    return (uint64_t)(o - out) + rest == size ? 0 : -1;
}

/* The parse: the cheapest way through the text, forward over all positions, over the matches that hash chains find and the three recent distances.
 * Prices are bits from the byte statistics of the pass before, because the four outputs are entropy coded byte plane by byte plane. */
typedef struct { float cost; uint32_t from, len, code, run, last[3]; } ops_Node;
typedef struct { float lit[256], ll[2][256], ml[2][256], d[4][256]; } ops_Price;
static inline void bits_of(const uint32_t *c, float *out) {
    double t = 0; for (int k = 0; k < 256; k++) t += c[k] + .05;
    for (int k = 0; k < 256; k++) out[k] = (float)(log2(t) - log2(c[k] + .05)) * 1.0f + .02f;
}
static inline float p2(const float t[2][256], uint32_t v) { if (v > 65535) v = 65535; return t[0][v & 255] + t[1][v >> 8]; }
static inline float p4(const float t[4][256], uint32_t v) { return t[0][v & 255] + t[1][v >> 8 & 255] + t[2][v >> 16 & 255] + t[3][v >> 24]; }
/* how many places repeat 4 bytes seen before (the last place with the same hash). Without repeats no search for copies can win */
uint64_t v5_repeats(const uint8_t *s, uint64_t n) {
    enum { LOG = 16 };
    uint32_t *tab = (uint32_t *)malloc((1u << LOG) * 4); uint64_t hits = 0;
    if (!tab || n < 8) { free(tab); return n; }
    uint32_t fill = ~r32(s);
    for (uint32_t k = 0; k < 1u << LOG; k++) tab[k] = fill;
    for (uint64_t i = 0; i + 4 <= n; i++) { uint32_t v = r32(s + i), h = v * 2654435761u >> (32 - LOG); hits += tab[h] == v; tab[h] = v; }
    free(tab);
    return hits;
}
int v5_lz(const uint8_t *s, uint32_t n, uint8_t *lit, uint32_t *ll, uint32_t *ml, uint32_t *dc, uint32_t counts[2]) {
    enum { LOG = 16, DEPTH = 24, MIN = 4, LONG = 96 };
    if (!n || n > 16u << 20 || v5_repeats(s, n) < n / 512 + 1) return -1;
    ops_Node *v = (ops_Node *)malloc((n + 1ull) * sizeof *v); int32_t *head = (int32_t *)malloc((1u << LOG) * 4), *prev = (int32_t *)malloc(n * 4ull); ops_Price *p = (ops_Price *)malloc(sizeof *p);
    uint32_t *c = (uint32_t *)malloc(9 * 256 * 4);
    if (!v || !head || !prev || !p || !c) { free(v); free(head); free(prev); free(p); free(c); return -1; }
    memset(c, 0, 9 * 256 * 4);
    for (uint32_t i = 0; i < n; i++) c[s[i]]++;
    bits_of(c, p->lit);
    for (int k = 0; k < 256; k++) {                                       /* a first guess: short is cheap */
        p->ll[0][k] = p->ml[0][k] = 2 + .5f * log2f(k + 1.f); p->ll[1][k] = p->ml[1][k] = k ? 8 : .1f;
        p->d[0][k] = k < 3 ? 2 : 7; p->d[1][k] = 5; p->d[2][k] = k ? 6 : 1; p->d[3][k] = k ? 8 : .1f;
    }
    for (int pass = 0; pass < (n > 65536 ? 2 : 3); pass++) {
        memset(head, 0xFF, (1u << LOG) * 4);
        for (uint32_t i = 0; i <= n; i++) v[i].cost = 1e30f;
        memset(&v[0], 0, sizeof v[0]); v[0].last[0] = 1; v[0].last[1] = 4; v[0].last[2] = 8;
        for (uint32_t i = 0; i < n; i++) {
            const ops_Node a = v[i];
            float t = a.cost + p->lit[s[i]];
            if (t < v[i + 1].cost) { v[i + 1] = a; v[i + 1].cost = t; v[i + 1].from = i; v[i + 1].len = 0; v[i + 1].run = a.run + 1; }
            uint32_t most = n - i, best = MIN - 1; float base = a.cost + p2(p->ll, a.run);
            int32_t at = -1; unsigned tries = DEPTH; float least = 1e30f; uint32_t reach = 0;      /* every length up to reach is already served for least or less */
            if (most >= 4) { uint32_t h = r32(s + i) * 2654435761u >> (32 - LOG); at = head[h]; prev[i] = head[h]; head[h] = (int32_t)i; }
            for (int k = -3; k < 0 || (at >= 0 && tries--); k++) {
                uint32_t d = k < 0 ? a.last[k + 3] : i - (uint32_t)at, m = 0, code = k < 0 ? (uint32_t)(k + 3) : d + 2;
                if (k >= 0) at = prev[at];
                if (d > i || (k >= 0 && (best >= most || s[i + best] != s[i - d + best]))) continue;
                while (m < most && s[i + m] == s[i - d + m]) m++;
                if (m < (k < 0 ? 2u : best + 1)) continue;
                float q = base + p4(p->d, code);
                uint32_t l = 2;
                if (q >= least && l <= reach) l = reach + 1;
                if (m > reach && m <= LONG) { least = q; reach = m; }
                if (m > LONG) l = m;                                      /* a long match is taken whole */
                for (; l <= m; l++) {
                    float w = q + p2(p->ml, l); ops_Node *b = &v[i + l];
                    if (w < b->cost) {
                        b->cost = w; b->from = i; b->len = l; b->code = code; b->run = 0;
                        memcpy(b->last, a.last, sizeof a.last);
                        if (code) { if (code != 1) b->last[2] = b->last[1]; b->last[1] = b->last[0]; b->last[0] = d; }
                    }
                }
                if (m > best) best = m;
            }
            if (best > LONG) {                                            /* long enough: take it and go on behind it */
                uint32_t to = i + best;
                for (uint32_t k = i + 1; k < to && n - k >= 4; k++) { uint32_t h = r32(s + k) * 2654435761u >> (32 - LOG); prev[k] = head[h]; head[h] = (int32_t)k; }
                i = to - 1;
            }
        }
        uint32_t m = 0, lits = 0;                                         /* walk back, then turn round */
        for (uint32_t i = n; i; i = v[i].from) if (v[i].len) m++; else lits++;
        counts[0] = lits; counts[1] = m;
        uint32_t i = n, j = m, o = lits;
        for (uint32_t k = 0; k < m; k++) ll[k] = 0;
        while (i) { const ops_Node *b = &v[i]; if (b->len) { j--; ml[j] = b->len; dc[j] = b->code; ll[j] = v[b->from].run; } else lit[--o] = s[i - 1]; i = b->from; }
        memset(c, 0, 9 * 256 * 4);
        for (uint32_t k = 0; k < lits; k++) c[lit[k]]++;
        for (uint32_t k = 0; k < m; k++) {
            uint32_t a = ll[k] > 65535 ? 65535 : ll[k], b = ml[k] > 65535 ? 65535 : ml[k];
            c[256 + (a & 255)]++; c[512 + (a >> 8)]++; c[768 + (b & 255)]++; c[1024 + (b >> 8)]++;
            for (int q = 0; q < 4; q++) c[1280 + 256 * q + (dc[k] >> (8 * q) & 255)]++;
        }
        bits_of(c, p->lit); bits_of(c + 256, p->ll[0]); bits_of(c + 512, p->ll[1]); bits_of(c + 768, p->ml[0]); bits_of(c + 1024, p->ml[1]);
        for (int q = 0; q < 4; q++) bits_of(c + 1280 + 256 * q, p->d[q]);
    }
    free(v); free(head); free(prev); free(p); free(c);
    return 0;
}

/* ------------------------------------------------------------------ atoms: rows = sums of weighted atoms */

static inline uint32_t form_len(const uint8_t *m, uint64_t len, uint64_t *need) {    /* bytes of one atom */
    uint32_t form = m[0], order = m[1]; uint64_t size = 1, sum = 0, d;
    for (uint32_t k = 0; k < 4; k++) { d = r32(m + 8 + 4 * k); if (k < order ? !d || d > 1u << 24 || size > (1u << 24) / d : d != 0) return 0; if (k < order) { size *= d; sum += d; } }
    uint64_t r = r32(m + 24); *need = size;
    if (form == 1) return r ? 0 : (uint32_t)(4 * size);
    if (!r || r > 4096) return 0;
    if (form == 2) return r * sum > 1u << 24 ? 0 : (uint32_t)(4 * r * sum);       /* r x (factor 1, factor 2 ..) */
    if (form == 4) return (uint32_t)(8 * r);                                       /* r x (position, value) */
    uint64_t core = 1;
    if (form != 3 || r > 64) return 0;
    for (uint32_t k = 0; k < order; k++) core *= r;                                /* core r^order, then a factor dim x r per axis */
    (void)len;
    return core + r * sum > 1u << 24 ? 0 : (uint32_t)(4 * (core + r * sum));
}
int v5o_atoms_open(const uint8_t *m, uint64_t len, uint64_t max, V5Atoms *a) {
    uint64_t size = 0;
    if (len < 28 || m[0] < 1 || m[0] > 4 || m[1] < 1 || m[1] > 4 || !(m[2] == 1 || m[2] == 2) || !m[3]) return -1;
    uint64_t one = form_len(m, len, &size), n = r32(m + 4), r = r32(m + 24);
    if (!one || !n || n > 65536 || n * one != len - 28 || n * size * 4 > max) return -1;
    a->form = m[0]; a->order = m[1]; a->idw = m[2]; a->terms = m[3]; a->count = (uint32_t)n; a->size = (uint32_t)size;
    for (int k = 0; k < 4; k++) a->dim[k] = r32(m + 8 + 4 * k);
    if (n * size * r > 1ull << 32) return -1;
    if (!(a->table = (float *)calloc(n * size, 4))) return -1;
    for (uint64_t i = 0; i < n; i++) {
        const uint8_t *p = m + 28 + i * one; float *t = a->table + i * size;
        if (a->form == 1) { for (uint64_t k = 0; k < size; k++) t[k] = rf(p + 4 * k); continue; }
        if (a->form == 4) {
            for (uint64_t k = 0, next = 0; k < r; k++) { uint32_t at = r32(p + 8 * k); if (at >= size || at < next) { free(a->table); a->table = NULL; return -1; } t[at] = rf(p + 8 * k + 4); next = at + 1ull; }
            continue;
        }
        uint64_t cells = a->form == 2 ? r : 1, sum = 0; uint32_t x[4] = {0};
        for (uint32_t k = 0; k < a->order; k++) { if (a->form == 3) cells *= r; sum += a->dim[k]; }
        if (cells * size > 1ull << 28) { free(a->table); a->table = NULL; return -1; }
        for (uint64_t k = 0; k < size; k++) {                             /* products left to right, sums in order, all in f8 */
            double v = 0;
            for (uint64_t c = 0; c < cells; c++) {
                double q; uint64_t at = 0;
                if (a->form == 2) { q = rf(p + 4 * (c * sum + x[0])); at = a->dim[0]; for (uint32_t j = 1; j < a->order; j++) { q *= rf(p + 4 * (c * sum + at + x[j])); at += a->dim[j]; } }
                else {
                    uint64_t pick[4], y = c;
                    for (uint32_t j = a->order; j--;) { pick[j] = y % r; y /= r; }
                    q = rf(p + 4 * c); at = cells;
                    for (uint32_t j = 0; j < a->order; j++) { q *= rf(p + 4 * (at + x[j] * r + pick[j])); at += a->dim[j] * r; }
                }
                v += q;
            }
            t[k] = (float)v;
            for (uint32_t j = a->order; j--;) { if (++x[j] < a->dim[j]) break; x[j] = 0; }
        }
    }
    return 0;
}
int v5o_atoms(const V5Atoms *a, const uint8_t *ids, const uint8_t *weights, uint64_t rows, uint8_t *out) {
    double *sum = (double *)malloc(a->size * sizeof *sum);
    if (!sum) return -1;
    for (uint64_t i = 0; i < rows; i++, ids += a->terms * a->idw, weights += 4ull * a->terms, out += 4ull * a->size) {
        memset(sum, 0, a->size * sizeof *sum);
        for (uint32_t k = 0; k < a->terms; k++) {
            uint32_t id = rw(ids + k * a->idw, a->idw); double w = rf(weights + 4 * k);
            if (id >= a->count) { free(sum); return -1; }
            const float *t = a->table + (uint64_t)id * a->size;
            for (uint32_t j = 0; j < a->size; j++) sum[j] += w * t[j];
        }
        for (uint32_t j = 0; j < a->size; j++) { float f = (float)sum[j]; uint32_t u; memcpy(&u, &f, 4); if (f != f) u = 0x7FC00000; w32(out + 4 * j, u); }
    }
    free(sum);
    return 0;
}
int v5_atoms(const uint8_t *m, uint64_t mlen, const uint8_t *ids, const uint8_t *weights, uint64_t rows, uint8_t *out, uint64_t cap) {
    V5Atoms a;
    if (v5o_atoms_open(m, mlen, 1u << 30, &a)) return -1;
    int rc = cap == rows * 4 * a.size ? v5o_atoms(&a, ids, weights, rows, out) : -1;
    free(a.table);
    return rc;
}

/* ------------------------------------------------------------------ waves: whole number DCT (pictures) and MDCT (sound) */

#define PI 3.14159265358979323846
/* the same waves as numbers of 16 bits, as the kernels take them, and how far their 32 bits reach. With B the largest value of a wave (at most 8192 * sqrt(2 / n)):
 * - pictures: when the sizes of all frequencies of a block sum up to L, the first step stays below L * B, the second below L * B / 1024 * B + n * B + 2^18. limit is the L for which
 *   both are below 2^31; larger blocks are computed in 64 bits
 * - sound: a frequency q (up to 2^24) is q / 4096, rounded down, and what is left. Both sums stay below 4096 * M, M the largest sum of the sizes of all waves at one place, and two of
 *   them are added. limit 0: M is too large for that (it is not, for any n; then 64 bits do it) */
static inline int wave_quick(V5Wave *t) {
    const uint64_t n = t->n, wide = t->mode == 1 ? n : 2 * n; int64_t most = 1, sum = 0;
    t->pairs = (int16_t *)malloc(n * wide * 2); t->across = (int16_t *)malloc(n * n * 2);
    if (!t->pairs || !t->across) return -1;
    for (uint64_t k = 0; k < n; k++) for (uint64_t x = 0; x < wide; x++) {
        const int32_t v = t->basis[k * wide + x];
        if (v > most) most = v; else if (-(int64_t)v > most) most = -(int64_t)v;
        t->pairs[k / 2 * 2 * wide + 2 * x + k % 2] = (int16_t)v;
        if (x < n) t->across[x * n + k] = (int16_t)v;
    }
    for (uint64_t x = 0; x < wide; x++) { int64_t s = 0; for (uint64_t k = 0; k < n; k++) s += t->basis[k * wide + x] < 0 ? -(int64_t)t->basis[k * wide + x] : t->basis[k * wide + x]; if (s > sum) sum = s; }
    if (t->mode == 1) { const int64_t a = ((1ll << 31) - 1024) / most, b = (1ll << 30) / most * 1024 / most; t->limit = (uint32_t)(a < b ? a : b); }
    else t->limit = 2 * 4096 * sum + (1 << 20) < 1ll << 31;
    if (most > 8192) t->limit = 0;
    return 0;
}
int v5o_wave_open(const uint8_t *m, uint64_t len, uint64_t max, V5Wave *t) {
    memset(t, 0, sizeof *t);
    if (len < 16 || m[0] < 1 || m[0] > 2 || m[1] < 2 || m[1] > 9 || !m[3] || m[8] > 1) return -1;
    for (int k = 9; k < 16; k++) if (m[k]) return -1;
    t->mode = m[0]; t->n = 1u << m[1]; t->elem = m[2]; t->ch = m[3]; t->h = r16(m + 4); t->w = r16(m + 6); t->color = m[8]; t->steps = m + 16;
    uint64_t n = t->n, per = t->mode == 1 ? n * n : n;
    unsigned es = t->elem == 0x50 || t->elem == 0x40 ? 1 : t->elem == 0x51 || t->elem == 0x41 ? 2 : 0;
    if (!es || !t->h || t->h % n || (t->mode == 1 ? n > 32 || !t->w || t->w % n : t->w != 0) || (t->color && t->ch != 3) || len != 16 + 2 * per * t->ch) return -1;
    uint64_t line = (uint64_t)t->h * (t->mode == 1 ? t->w : 1) * t->ch;
    t->bytes = line * es; t->coefs = t->mode == 1 ? line : line + n * t->ch;
    if (line * 4 > max) return -1;
    for (uint64_t k = 0; k < per * t->ch; k++) if (!r16(t->steps + 2 * k)) return -1;
    t->basis = (int32_t *)malloc(n * 2 * n * 4); t->scan = (uint16_t *)malloc(per * 2);
    if (!t->basis || !t->scan) { v5o_wave_close(t); return -1; }
    if (t->mode == 1) {                                                   /* basis[k][x]; the scan goes along the diagonals */
        for (uint64_t k = 0; k < n; k++) for (uint64_t x = 0; x < n; x++) t->basis[k * n + x] = (int32_t)floor(8192 * sqrt((k ? 2.0 : 1.0) / (double)n) * cos(PI * (double)((2 * x + 1) * k % (4 * n)) / (double)(2 * n)) + .5);
        uint64_t o = 0;
        for (uint64_t d = 0; d < 2 * n - 1; d++) for (uint64_t y = 0; y < n; y++) if (d >= y && d - y < n) t->scan[o++] = (uint16_t)(y * n + d - y);
    } else for (uint64_t k = 0; k < n; k++) for (uint64_t x = 0; x < 2 * n; x++)
        t->basis[k * 2 * n + x] = (int32_t)floor(8192 * sqrt(2.0 / (double)n) * sin(PI * (double)(2 * x + 1) / (double)(4 * n)) * cos(PI * (double)((2 * x + 1 + n) * (2 * k + 1) % (8 * n)) / (double)(4 * n)) + .5);
    return wave_quick(t);
}
void v5o_wave_close(V5Wave *t) { free(t->basis); free(t->scan); free(t->pairs); free(t->across); t->basis = NULL; t->scan = NULL; t->pairs = t->across = NULL; }

/* a block of a picture in 64 bits, for frequencies that are too large for the kernel */
static void wave_wide(const V5Wave *t, int32_t *out, const int32_t *q, uint64_t top) {
    const uint64_t n = t->n; int64_t tmp[32 * 32] = {0};
    for (uint64_t k = 0; k < top; k++) for (uint64_t y = 0; y < n; y++) { const int64_t w = t->basis[k * n + y]; for (uint64_t u = 0; u < n; u++) tmp[y * n + u] += w * q[k * n + u]; }
    for (uint64_t y = 0; y < n; y++) {
        int64_t z[32]; for (uint64_t x = 0; x < n; x++) z[x] = 1 << 18;
        for (uint64_t u = 0; u < n; u++) { const int64_t w = (tmp[y * n + u] + 512) >> 10; if (w) for (uint64_t x = 0; x < n; x++) z[x] += w * t->basis[u * n + x]; }
        for (uint64_t x = 0; x < n; x++) { const int64_t v = z[x] >> 19; out[y * n + x] = (int32_t)(v > 1 << 28 ? 1 << 28 : v < -(1 << 28) ? -(1 << 28) : v); }
    }
}
/* coefs: i2, [channel][place in the scan][block], the blocks of all rows in order. They are taken for WAVE_SOME blocks at a time: neighbours lie side by side, and are often all 0 */
enum { WAVE_SOME = 16 };
int v5o_wave(const V5Wave *t, const uint8_t *c, uint64_t rows, uint8_t *out) {
    const VKernels *K = vk();
    const uint64_t n = t->n, ch = t->ch, per = t->mode == 1 ? n * n : n, blocks = rows * t->coefs / ch / per, line = t->bytes / (t->elem & 1 ? 2 : 1) * rows;
    int32_t *const q = (int32_t *)malloc((per * WAVE_SOME + 10 * n) * 4), *s = (int32_t *)malloc((line ? line : 1) * 4);      /* per block: its frequencies. Sound: sums of two blocks and their overlap */
    int32_t z[32 * 32], *lo = q + per * WAVE_SOME, *hi = lo + 2 * n, *lo0 = hi + 2 * n, *hi0 = lo0 + 2 * n; int32_t *const both = hi0 + 2 * n;
    int64_t *wide = t->mode == 2 && !t->limit ? (int64_t *)malloc(2 * n * 8) : NULL;
    int rc = -1;
    if (!q || !s || (t->mode == 2 && !t->limit && !wide)) goto end;
    for (uint64_t p = 0; p < ch; p++) {
        const uint8_t *cp = c + 2 * p * per * blocks, *st = t->steps + 2 * p * per;
        for (uint64_t b0 = 0; b0 < blocks; b0 += WAVE_SOME) {
            const uint64_t some = blocks - b0 < WAVE_SOME ? blocks - b0 : WAVE_SOME;
            uint64_t top[WAVE_SOME] = {0}, sum[WAVE_SOME] = {0}, big[WAVE_SOME] = {0};      /* rows of the block above top are empty: most blocks need few sums */
            memset(q, 0, per * WAVE_SOME * 4);
            for (uint64_t k = 0; k < per; k++) {
                const uint8_t *x = cp + 2 * (k * blocks + b0); uint64_t any = 0, u;
                if (some == WAVE_SOME) for (unsigned w = 0; w < 2 * WAVE_SOME; w += 8) { memcpy(&u, x + w, 8); any |= u; } else any = 1;
                if (!any) continue;
                const uint64_t to = t->mode == 1 ? t->scan[k] : k; const int32_t step = (int32_t)r16(st + 2 * k);
                for (uint64_t b = 0; b < some; b++) {
                    int64_t v = (int16_t)(uint16_t)(x[2 * b] | x[2 * b + 1] << 8);
                    if (!v) continue;
                    v *= step; if (v > 1 << 24 || v < -(1 << 24)) goto end;
                    q[b * per + to] = (int32_t)v; { const uint64_t a = (uint64_t)(v < 0 ? -v : v); sum[b] += a; if (a > big[b]) big[b] = a; } if (to / n + 1 > top[b]) top[b] = to / n + 1;
                }
            }
            for (uint64_t g = 0; g < some; g++) {
                const uint64_t b = b0 + g; const int32_t *f = q + g * per;
                if (t->mode == 1) {
                    const uint64_t hb = t->h / n, wb = t->w / n, row = b / (hb * wb), by = b / wb % hb, bx = b % wb;
                    int32_t *to = s + ((row * t->h + by * n) * t->w + bx * n) * ch + p;
                    if (sum[g] > t->limit || big[g] > 32767 || !K->wave(z, f, t->pairs, t->across, (unsigned)n, (unsigned)top[g])) wave_wide(t, z, f, top[g]);
                    for (uint64_t y = 0; y < n; y++, to += t->w * ch) for (uint64_t x = 0; x < n; x++) to[x * ch] = z[y * n + x];
                    continue;
                }
                const uint64_t each = t->h / n + 1, row = b / each, j = b % each;      /* h / n + 1 blocks per row; a block gives half of two stretches */
                int32_t *to = s + (row * t->h + (j - 1) * n) * ch + p;
                if (t->limit) {
                    int16_t a[512], h[512];
                    for (uint64_t k = 0; k < n; k++) { a[k] = (int16_t)(f[k] & 4095); h[k] = (int16_t)(f[k] >> 12); }
                    K->mix(lo, t->pairs, a, n, 2 * n); K->mix(hi, t->pairs, h, n, 2 * n);
                    if (j) { K->overlap(both, lo0 + n, hi0 + n, lo, hi, n); for (uint64_t x = 0; x < n; x++) to[x * ch] = both[x]; }
                    int32_t *l1 = lo, *h1 = hi; lo = lo0; hi = hi0; lo0 = l1; hi0 = h1;
                } else {
                    int64_t *half = wide + n;
                    memset(wide, 0, n * 8); if (!j) memset(half, 0, n * 8);
                    for (uint64_t k = 0; k < n; k++) if (f[k]) { const int32_t *a = t->basis + k * 2 * n; for (uint64_t x = 0; x < n; x++) { half[x] += (int64_t)f[k] * a[x]; wide[x] += (int64_t)f[k] * a[n + x]; } }
                    if (j) for (uint64_t x = 0; x < n; x++) { const int64_t v = (half[x] + 32768) >> 16; to[x * ch] = (int32_t)(v > 1 << 28 ? 1 << 28 : v < -(1 << 28) ? -(1 << 28) : v); }
                    memcpy(half, wide, n * 8);
                }
            }
        }
    }
    if (t->color) K->colors(s, line / 3);                               /* Y Co Cg -> R G B */
    K->samples(out, s, line, t->elem & 1 ? 2 : 1, t->elem < 0x50);
    rc = 0;
end:
    free(q); free(s); free(wide);
    return rc;
}
int v5_wave(const uint8_t *m, uint64_t mlen, const uint8_t *coefs, uint64_t rows, uint8_t *out, uint64_t cap) {
    V5Wave t;
    if (v5o_wave_open(m, mlen, 1u << 30, &t)) { v5o_wave_close(&t); return -1; }
    int rc = cap == rows * t.bytes ? v5o_wave(&t, coefs, rows, out) : -1;
    v5o_wave_close(&t);
    return rc;
}

/* ------------------------------------------------------------------ motion: blocks of the frame before */

typedef struct { uint32_t w, h, px, size, block, cols, rows; uint64_t line, frame, frames, blocks; } Frames;     /* px: values per pixel */
static inline int frames_of(Frames *f, uint64_t n, uint64_t nv, uint32_t arg) {
    f->w = arg & 8191; f->h = arg >> 13 & 8191; f->px = (arg >> 26 & 3) + 1; f->size = (arg >> 28 & 1) + 1; f->block = arg >> 29 & 1 ? 16 : 8;
    if (!f->w || !f->h || arg >> 30) return -1;
    f->cols = (f->w + f->block - 1) / f->block; f->rows = (f->h + f->block - 1) / f->block;
    f->line = (uint64_t)f->w * f->px * f->size; f->frame = f->line * f->h; f->blocks = (uint64_t)f->cols * f->rows;
    if (!n || n % f->frame) return -1;
    f->frames = n / f->frame;
    return nv == 2 * f->blocks * (f->frames - 1) ? 0 : -1;
}
static inline void ops_add8(uint8_t *o, const uint8_t *a, const uint8_t *b, uint32_t n) {
    uint32_t k = 0;
#ifdef __SSE2__
    for (; k + 16 <= n; k += 16) _mm_storeu_si128((__m128i *)(void *)(o + k), _mm_add_epi8(_mm_loadu_si128((const __m128i *)(const void *)(a + k)), _mm_loadu_si128((const __m128i *)(const void *)(b + k))));
#endif
    for (; k < n; k++) o[k] = (uint8_t)(a[k] + b[k]);
}
static inline void sub8(uint8_t *o, const uint8_t *a, const uint8_t *b, uint32_t n) {
    uint32_t k = 0;
#ifdef __SSE2__
    for (; k + 16 <= n; k += 16) _mm_storeu_si128((__m128i *)(void *)(o + k), _mm_sub_epi8(_mm_loadu_si128((const __m128i *)(const void *)(a + k)), _mm_loadu_si128((const __m128i *)(const void *)(b + k))));
#endif
    for (; k < n; k++) o[k] = (uint8_t)(a[k] - b[k]);
}
static inline void ops_add16(uint8_t *o, const uint8_t *a, const uint8_t *b, uint32_t n) { for (uint32_t k = 0; k < n; k++) { uint16_t x, y; memcpy(&x, a + 2 * k, 2); memcpy(&y, b + 2 * k, 2); x = (uint16_t)(x + y); memcpy(o + 2 * k, &x, 2); } }
static inline void sub16(uint8_t *o, const uint8_t *a, const uint8_t *b, uint32_t n) { for (uint32_t k = 0; k < n; k++) { uint16_t x, y; memcpy(&x, a + 2 * k, 2); memcpy(&y, b + 2 * k, 2); x = (uint16_t)(x - y); memcpy(o + 2 * k, &x, 2); } }
static inline void block_of(const Frames *f, uint32_t y, uint32_t x, uint32_t *bh, uint32_t *bw) {
    *bh = f->h - y < f->block ? f->h - y : f->block; *bw = f->w - x < f->block ? f->w - x : f->block;
}
/* the moved block in the frame old; where it leaves the frame the nearest pixel stands in, then it is put together in room */
static inline const uint8_t *moved_block(const Frames *f, const uint8_t *old, uint32_t y, uint32_t x, int dy, int dx, uint32_t bh, uint32_t bw, uint8_t room[16 * 16 * 8], uint64_t *line) {
    int64_t top = (int64_t)y + dy, left = (int64_t)x + dx; uint32_t px = f->px * f->size;
    *line = f->line;
    if (top >= 0 && left >= 0 && top + bh <= f->h && left + bw <= f->w) return old + (uint64_t)top * f->line + (uint64_t)left * px;
    *line = 16 * px;
    for (uint32_t r = 0; r < bh; r++) for (uint32_t c = 0; c < bw; c++) {
        int64_t v = top + r, u = left + c;
        v = v < 0 ? 0 : v >= f->h ? f->h - 1 : v; u = u < 0 ? 0 : u >= f->w ? f->w - 1 : u;
        memcpy(room + r * *line + c * px, old + (uint64_t)v * f->line + (uint64_t)u * px, px);
    }
    return room;
}

int v5o_motion(uint8_t *out, const uint8_t *in, uint64_t n, const uint8_t *vec, uint64_t nv, uint32_t arg) {
    Frames f; uint32_t bh, bw; uint8_t room[16 * 16 * 8];
    if (frames_of(&f, n, nv, arg)) return -1;
    memcpy(out, in, f.frame);
    const int8_t *dy = (const int8_t *)vec, *dx = dy + nv / 2;
    uint64_t px = (uint64_t)f.px * f.size;
    for (uint64_t t = 1; t < f.frames; t++) {
        uint8_t *o = out + t * f.frame; const uint8_t *d = in + t * f.frame;
        for (uint32_t y = 0; y < f.h; y += f.block) for (uint32_t x = 0, next; x < f.w; x = next, dy++, dx++) {
            block_of(&f, y, x, &bh, &bw);
            next = x + f.block;
            if ((int64_t)y + *dy >= 0 && (int64_t)y + *dy + bh <= f.h && (int64_t)x + *dx >= 0)      /* blocks with one vector are one piece */
                while (next < f.w && dy[1] == *dy && dx[1] == *dx && (int64_t)(next + f.block < f.w ? next + f.block : f.w) + *dx <= f.w) { next += f.block; bw = (next < f.w ? next : f.w) - x; dy++; dx++; }
            uint64_t at = y * f.line + x * px, line;
            const uint8_t *b = moved_block(&f, o - f.frame, y, x, *dy, *dx, bh, bw, room, &line);
            for (uint32_t k = 0; k < bh; k++) (f.size == 1 ? ops_add8 : ops_add16)(o + at + k * f.line, d + at + k * f.line, b + k * line, bw * f.px);
        }
    }
    return 0;
}

static inline uint32_t away(const Frames *f, const uint8_t *a, const uint8_t *b, uint64_t line, uint32_t bh, uint32_t bw, uint32_t stop) {     /* sum of the differences, or something >= stop */
    uint32_t s = 0, n = bw * f->px;
    for (uint32_t k = 0; k < bh && s < stop; k++, a += f->line, b += line) {
        if (f->size == 1) {
            uint32_t r = 0, i = 0;
#ifdef __SSE2__
            __m128i t = _mm_setzero_si128();
            for (; i + 16 <= n; i += 16) t = _mm_add_epi64(t, _mm_sad_epu8(_mm_loadu_si128((const __m128i *)(const void *)(a + i)), _mm_loadu_si128((const __m128i *)(const void *)(b + i))));
            r = (uint32_t)_mm_cvtsi128_si32(t) + (uint32_t)_mm_cvtsi128_si32(_mm_srli_si128(t, 8));
#endif
            for (; i < n; i++) r += (uint32_t)abs(a[i] - b[i]);
            s += r;
        }
        else for (uint32_t i = 0; i < n; i++) { uint16_t x, y; memcpy(&x, a + 2 * i, 2); memcpy(&y, b + 2 * i, 2); int q = (int16_t)(x - y); s += (uint32_t)abs(q); }
    }
    return s;
}
typedef struct { const Frames *f; const uint8_t *now, *old; uint32_t y, x, bh, bw, best; int dy, dx; } Look;
static inline int look(Look *q, int dy, int dx, uint32_t toll) {
    uint8_t room[16 * 16 * 8]; uint64_t line;
    if (dy < -127 || dy > 127 || dx < -127 || dx > 127 || (dy == q->dy && dx == q->dx) || toll >= q->best) return 0;
    uint64_t px = (uint64_t)q->f->px * q->f->size;
    const uint8_t *old = moved_block(q->f, q->old, q->y, q->x, dy, dx, q->bh, q->bw, room, &line);
    uint32_t s = toll + away(q->f, q->now + q->y * q->f->line + q->x * px, old, line, q->bh, q->bw, q->best - toll);
    if (s >= q->best) return 0;
    q->best = s; q->dy = dy; q->dx = dx;
    return 1;
}
static inline void look_at(Look *q, const Frames *f, const uint8_t *now, uint32_t y, uint32_t x) {
    uint64_t at = y * f->line + (uint64_t)x * f->px * f->size;
    q->f = f; q->now = now; q->old = now - f->frame; q->y = y; q->x = x; q->dy = q->dx = 0;
    block_of(f, y, x, &q->bh, &q->bw);
    q->best = away(f, now + at, now - f->frame + at, f->line, q->bh, q->bw, UINT32_MAX);
}

int64_t v5_motion(const uint8_t *src, uint64_t n, uint32_t arg, uint8_t *vec, uint64_t nv, uint8_t *out) {
    enum { TRIES = 12, AWAY = 24 };                                  /* a few blocks of every frame are searched on all places, the others start from what those found */
    Frames f; int64_t moved = 0; int ly[TRIES], lx[TRIES]; unsigned nl = 0, tired = 0;      /* what moved in the frame before */
    if (frames_of(&f, n, nv, arg)) return -1;
    memcpy(out, src, f.frame);
    int8_t *vy = (int8_t *)vec, *vx = vy + nv / 2;
    uint64_t px = (uint64_t)f.px * f.size;
    for (uint64_t t = 1; t < f.frames; t++, vy += f.blocks, vx += f.blocks) {
        const uint8_t *now = src + t * f.frame; uint8_t *o = out + t * f.frame;
        int cy[TRIES] = {0}, cx[TRIES] = {0}; unsigned nc = 0;
        for (unsigned k = 0; k < TRIES && k < f.blocks; k++) {
            uint64_t b = (2 * k + 1) * f.blocks / (2 * (f.blocks < TRIES ? f.blocks : TRIES)); Look q;
            look_at(&q, &f, now, (uint32_t)(b / f.cols) * f.block, (uint32_t)(b % f.cols) * f.block);
            uint32_t noise = q.bh * q.bw * f.px;
            if (q.best <= noise) continue;                        /* one step per value is noise */
            uint32_t still = q.best;
            for (unsigned j = 0; j < nl; j++) look(&q, ly[j], lx[j], 0);
            if (q.best > still / 2 && (tired < 2 * TRIES || t % 8 == 0)) { for (int dy = -AWAY; dy <= AWAY; dy++) for (int dx = -AWAY; dx <= AWAY; dx++) look(&q, dy, dx, 0); tired = q.best > still / 4 * 3 ? tired + 1 : 0; }      /* noise: nothing is found, look again only now and then */
            unsigned j = 0;
            while (j < nc && (cy[j] != q.dy || cx[j] != q.dx)) j++;
            if (j == nc && (q.dy || q.dx)) { cy[nc] = q.dy; cx[nc++] = q.dx; }
        }
        memcpy(ly, cy, sizeof cy); memcpy(lx, cx, sizeof cx); nl = nc;
        for (uint64_t b = 0; b < f.blocks; b++) {
            uint32_t r = (uint32_t)(b / f.cols), c = (uint32_t)(b % f.cols); Look q;
            look_at(&q, &f, now, r * f.block, c * f.block);
            uint32_t toll = q.bh * q.bw * f.px / 16 + 4;          /* a vector that differs from its neighbours costs bytes */
            if (q.best > toll) {
                if (c) look(&q, vy[b - 1], vx[b - 1], toll / 2);
                if (r) look(&q, vy[b - f.cols], vx[b - f.cols], toll / 2);
                if (t > 1) look(&q, vy[(int64_t)b - (int64_t)f.blocks], vx[(int64_t)b - (int64_t)f.blocks], toll / 2);
                for (unsigned j = 0; j < nc; j++) look(&q, cy[j], cx[j], toll);
                for (int step = 4; step; step /= 2)
                    for (int go = 1, left = 16; go && left; left--) {
                        int y = q.dy, x = q.dx;
                        go = look(&q, y - step, x, toll) | look(&q, y + step, x, toll) | look(&q, y, x - step, toll) | look(&q, y, x + step, toll);
                    }
            }
            vy[b] = (int8_t)q.dy; vx[b] = (int8_t)q.dx; moved += q.dy || q.dx;
            uint64_t at = q.y * f.line + q.x * px;
            uint8_t room[16 * 16 * 8]; uint64_t line;
            const uint8_t *old = moved_block(&f, now - f.frame, q.y, q.x, q.dy, q.dx, q.bh, q.bw, room, &line);
            for (uint32_t k = 0; k < q.bh; k++) (f.size == 1 ? sub8 : sub16)(o + at + k * f.line, now + at + k * f.line, old + k * line, q.bw * f.px);
        }
    }
    return moved;
}

/* ------------------------------------------------------------------ differences and the sizes around them */

#define MAPS 1024
static inline uint32_t top_bit(uint32_t v) { return 31u - (uint32_t)v9_clz32(v); }                          /* v > 0 */
static inline uint32_t bits_in(uint32_t v) { return top_bit(2 * v + 1); }
static inline uint32_t halves(uint32_t v) { if (v < 2) return v; uint32_t n = top_bit(v); v = 2 * n + (v >> (n - 1) & 1); return v < 31 ? v : 31; }         /* two steps per doubling */
static inline uint32_t quarters(uint32_t v) { if (v < 4) return v; uint32_t n = top_bit(v); return 4 * (n - 1) + (v >> (n - 2) & 3); }                     /* four */
/* u: sizes of the differences so far (2 x size, minus 1 when below zero), with far + near zeros before the first */
static inline uint32_t around(const uint16_t *u, uint32_t ch, uint32_t near, uint32_t far) {
    const uint16_t *up = u - far;
    uint32_t s = 2u * *(u - near) + 2u * *up + *(up - near) + up[near];
    return (ch < 3 ? ch : 3) << 8 | halves(s) << 3 | (ch ? (bits_in(u[-1]) < 7 ? bits_in(u[-1]) : 7) : 0);
}
static inline uint32_t before(uint32_t mean, uint32_t last) {
    int r = (int)bits_in(last) - (int)bits_in(mean >> 4) + 4;
    return quarters(mean) << 3 | (uint32_t)(r < 0 ? 0 : r > 7 ? 7 : r);
}
static inline uint32_t token(uint32_t u, uint32_t *raw) { if (u < 16) { *raw = 0; return u; } uint32_t n = top_bit(u); *raw = n - 2; return 16 + 4 * (n - 4) + (u >> (n - 2) & 3); }
static inline uint32_t size_of(const uint8_t *p, uint64_t i, uint32_t w) {        /* value i -> its size number */
    if (w == 1) { uint32_t v = p[i]; return (v << 1 ^ (0u - (v >> 7))) & 255; }
    uint32_t v = r16(p + 2 * i); return (v << 1 ^ (0u - (v >> 15))) & 65535;
}
static inline int head_of(const uint8_t *m, V5Sizes *t) {
    t->form = m[0]; t->width = m[1]; t->near = m[2]; t->far = r32(m + 4); t->tables = r32(m + 8); t->symbols = t->width == 1 ? 32 : 64;
    return (t->form != 1 && t->form != 2) || (t->width != 1 && t->width != 2) || !t->near || t->near > 15 || m[3] || r32(m + 12) ||
        (t->form == 1 ? t->far <= t->near || t->far >> 24 : t->far != 0) ? -1 : 0;
}
int v5o_sizes_open(const uint8_t *m, uint64_t len, V5Sizes *t) {
    memset(t, 0, sizeof *t);
    if (len < 16 + MAPS || head_of(m, t) || !t->tables || t->tables > 64 || len != 16 + MAPS + (uint64_t)t->tables * t->symbols) return -1;
    t->map = m + 16;
    for (uint32_t k = 0; k < MAPS; k++) if (t->map[k] >= t->tables) return -1;
    if (!(t->slot = (uint32_t *)malloc(4096ull * 4 * t->tables))) return -1;
    for (uint32_t j = 0; j < t->tables; j++) {
        uint32_t f[64], *s = t->slot + 4096 * j;
        if (v5w_shares(m + 16 + MAPS + j * t->symbols, t->symbols, 12, f)) { v5o_sizes_close(t); return -1; }
        for (uint32_t k = 0; k < t->symbols; k++) for (uint32_t q = 0; q < f[k]; q++) *s++ = k | (f[k] - 1) << 6 | q << 18;
    }
    return 0;
}
void v5o_sizes_close(V5Sizes *t) { free(t->slot); t->slot = NULL; }

/* Four lanes: lane j holds the values from j * quarter on, the last one also the rest, and has a state of its own. What stands around a value counts only inside of its lane, so the lanes run side by side */
static inline uint64_t quarter(uint64_t n, uint32_t near) { return n / 4 / near * near; }
typedef struct { uint32_t x[4], mean[4], last[4]; uint64_t i; const uint8_t *w; } Quick;
typedef struct { uint32_t x, ch, mean[15], last[15]; uint16_t *u; uint8_t *out; } Lane;
/* one value of a lane; big numbers have their last bits as they are. more: 1 takes a word without a look at the end */
#define WORD(quick) if (quick) { uint32_t more = s < 1u << 16; s = s << (16 * more) | (r16(w) & (0u - more)); w += 2 * more; } else if (s < 1u << 16) { if (w == end) goto bad; s = s << 16 | r16(w); w += 2; }
#define VALUE(quick) { \
        uint32_t c = form == 1 ? around(l->u, l->ch, near, far) : before(l->mean[l->ch], l->last[l->ch]), s = l->x, e = t->slot[4096u * t->map[c] + (s & 4095)], v = e & 63; \
        s = ((e >> 6 & 4095) + 1) * (s >> 12) + (e >> 18); \
        WORD(quick) \
        if (form == 2 || v >= 16) {                                                  /* sound: large ones are common and come at random */ \
            uint32_t big = v >= 16, raw = big ? (v - 16) / 4 + 2 : 0; \
            v = big ? (4 + (v & 3)) << raw : v; v |= s & ((1u << raw) - 1); s >>= raw; \
            WORD(quick) \
        } \
        l->x = s; \
        if (form == 1) *l->u++ = (uint16_t)v; else { l->mean[l->ch] += v - (l->mean[l->ch] >> 4); l->last[l->ch] = v; } \
        v = v >> 1 ^ (0u - (v & 1)); \
        *l->out++ = (uint8_t)v; if (width == 2) *l->out++ = (uint8_t)(v >> 8); \
        if (++l->ch == near) l->ch = 0; \
    }
static inline int sizes_body(const V5Sizes *t, const uint8_t *p, uint64_t len, uint8_t *out, uint64_t n, uint32_t form, uint32_t width, uint32_t near, const Quick *z, uint8_t *const *us) {      /* z: what the quick loop has done already, us: its size numbers */
    const uint32_t far = t->far; const uint8_t *w = z->w, *end = p + len; uint16_t *room = NULL; Lane lane[4], *l; uint64_t q = quarter(n, near), i = z->i;
    memset(lane, 0, sizeof lane);
    if (form == 1 && !(room = (uint16_t *)calloc(n + 4ull * (far + near), 2))) return -1;
    for (unsigned k = 0; k < 4; k++) {
        if ((lane[k].x = i ? z->x[k] : r32(p + 4 * k)) < 1u << 16) goto bad;
        lane[k].out = out + (k * q + i) * width; lane[k].mean[0] = z->mean[k]; lane[k].last[0] = z->last[k];      /* i > 0: one channel, or whole pixels */
        if (room) lane[k].u = room + k * q + (k + 1ull) * (far + near) + i;
        if (room && us) for (uint64_t d = 1; d <= far + near && d <= i; d++) lane[k].u[-(int64_t)d] = us[k][i - d];
    }
    for (; i < q && end - w >= 16; i++) { l = lane; VALUE(1) l++; VALUE(1) l++; VALUE(1) l++; VALUE(1) }
    for (; i < q; i++) for (l = lane; l < lane + 4; l++) VALUE(0)
    for (l = lane + 3, i = 4 * q; i < n; i++) VALUE(0)
    for (unsigned k = 0; k < 4; k++) if (lane[k].x != 1u << 16) goto bad;
    free(room);
    return w == end ? 0 : -1;
bad:
    free(room);
    return -1;
}
#undef VALUE
#undef WORD
/* The same for the usual kinds, with everything in registers. They stop early, at a whole number of pixels, and the general loop does the rest */
#define WORD s_more = s < 1u << 16; s = s << (16 * s_more) | (r16(w) & (0u - s_more)); w += 2 * s_more;
#define BYTE(K, C) { \
        const uint8_t *u = u##K + i + C; uint32_t s = x##K, e = slot[base[(C < 3 ? C : 3) << 8 | level[2 * (u[-near] + u[-far]) + u[-far - near] + u[-far + near]] | (C ? small[u[-1]] : 0)] + (s & 4095)], v = e & 63, s_more; \
        s = ((e >> 6 & 4095) + 1) * (s >> 12) + (e >> 18); WORD \
        if (v >= 16) { uint32_t raw = (v >> 2) - 2; v = (4 + (v & 3)) << raw | (s & ((1u << raw) - 1)); s >>= raw; WORD } \
        x##K = s; u##K[i + C] = (uint8_t)v; o##K[i + C] = (uint8_t)(v >> 1 ^ (0u - (v & 1))); \
    }
#define PIXEL(C) BYTE(0, C) BYTE(1, C) BYTE(2, C) BYTE(3, C)
static V9_ALWAYS_INLINE void quick_bytes(const uint32_t *slot, const uint32_t *base, const uint8_t *level, const uint8_t *small, Quick *z, const uint8_t *end, uint8_t *const us[4], uint8_t *out, uint64_t q, int64_t near, int64_t far) {
    uint32_t x0 = z->x[0], x1 = z->x[1], x2 = z->x[2], x3 = z->x[3]; const uint8_t *w = z->w; uint64_t i = 0;
    uint8_t *u0 = us[0], *u1 = us[1], *u2 = us[2], *u3 = us[3], *o0 = out, *o1 = out + q, *o2 = out + 2 * q, *o3 = out + 3 * q;
    for (; i < q && end - w >= 64; i += (uint64_t)near) {                           /* a pixel takes at most 4 x 4 words */
        PIXEL(0)
        if (near > 1) { PIXEL(1) PIXEL(2) }
        if (near > 3) { PIXEL(3) }
    }
    z->x[0] = x0; z->x[1] = x1; z->x[2] = x2; z->x[3] = x3; z->w = w; z->i = i;
}
#define SOUND(K) { \
        uint32_t s = x##K, e = slot[base[before(m##K, l##K)] + (s & 4095)], v = e & 63, s_more, big = v >= 16, raw; \
        s = ((e >> 6 & 4095) + 1) * (s >> 12) + (e >> 18); WORD \
        raw = big ? (v >> 2) - 2 : 0; v = big ? (4 + (v & 3)) << raw : v; v |= s & ((1u << raw) - 1); s >>= raw; WORD \
        x##K = s; m##K += v - (m##K >> 4); l##K = v; v = v >> 1 ^ (0u - (v & 1)); \
        uint16_t y = (uint16_t)v; memcpy(out + 2 * (K * q + i), &y, 2); \
    }
static inline void quick_sound(const uint32_t *slot, const uint32_t *base, Quick *z, const uint8_t *end, uint8_t *out, uint64_t q) {
    uint32_t x0 = z->x[0], x1 = z->x[1], x2 = z->x[2], x3 = z->x[3], m0 = 0, m1 = 0, m2 = 0, m3 = 0, l0 = 0, l1 = 0, l2 = 0, l3 = 0; const uint8_t *w = z->w; uint64_t i = 0;
    for (; i < q && end - w >= 16; i++) { SOUND(0) SOUND(1) SOUND(2) SOUND(3) }
    Quick y = {{x0, x1, x2, x3}, {m0, m1, m2, m3}, {l0, l1, l2, l3}, i, w};
    *z = y;
}
#undef SOUND
#undef PIXEL
#undef BYTE
#undef WORD
static inline int general(const V5Sizes *t, const uint8_t *p, uint64_t len, uint8_t *out, uint64_t n) {
    Quick z = {{0}, {0}, {0}, 0, p + 16};
    if (t->form == 1) return sizes_body(t, p, len, out, n, 1, t->width, t->near, &z, NULL);
    return sizes_body(t, p, len, out, n, 2, t->width, t->near, &z, NULL);
}
int v5o_sizes(const V5Sizes *t, const uint8_t *p, uint64_t len, uint8_t *out, uint64_t n) {
    if (len < 16 || len % 2) return -1;
    uint64_t q = quarter(n, t->near), edge = (uint64_t)t->far + t->near; Quick z = {{0}, {0}, {0}, 0, p + 16};
    uint32_t base[MAPS];
    if (q < 64 || (t->form == 1 ? t->width != 1 || (t->near != 1 && t->near != 3 && t->near != 4) : t->width != 2 || t->near != 1)) return general(t, p, len, out, n);
    for (int k = 0; k < 4; k++) if ((z.x[k] = r32(p + 4 * k)) < 1u << 16) return -1;
    for (uint32_t k = 0; k < MAPS; k++) base[k] = 4096u * t->map[k];
    if (t->form == 2) { quick_sound(t->slot, base, &z, p + len, out, q); return sizes_body(t, p, len, out, n, 2, 2, 1, &z, NULL); }
    uint8_t level[1536], small[256], *room = (uint8_t *)calloc(4, q + edge), *u[4];
    if (!room) return -1;
    for (uint32_t k = 0; k < 1536; k++) level[k] = (uint8_t)(halves(k) << 3);
    for (uint32_t k = 0; k < 256; k++) small[k] = (uint8_t)(bits_in(k) < 7 ? bits_in(k) : 7);
    for (unsigned k = 0; k < 4; k++) u[k] = room + k * (q + edge) + edge;
    if (t->near == 1) quick_bytes(t->slot, base, level, small, &z, p + len, u, out, q, 1, t->far);
    else if (t->near == 3) quick_bytes(t->slot, base, level, small, &z, p + len, u, out, q, 3, t->far);
    else quick_bytes(t->slot, base, level, small, &z, p + len, u, out, q, 4, t->far);
    int bad = sizes_body(t, p, len, out, n, 1, 1, t->near, &z, u);
    free(room);
    return bad;
}

/* per value: where its chances stand and its size number. -1: no memory */
static inline int places(const uint8_t *src, uint64_t n, const V5Sizes *t, uint16_t *at, uint16_t *size) {
    uint32_t near = t->near, far = t->far; uint64_t q = quarter(n, near); uint16_t *room = NULL;
    if (t->form == 1 && !(room = (uint16_t *)malloc((n + far + near) * 2))) return -1;
    for (unsigned k = 0; k < 4; k++) {
        uint32_t mean[15] = {0}, last[15] = {0}, ch = 0; uint16_t *u = room ? room + far + near : NULL;
        if (u) memset(room, 0, (far + near) * 2ull);
        for (uint64_t i = k * q, to = k == 3 ? n : i + q; i < to; i++) {
            uint32_t v = size_of(src, i, t->width);
            at[i] = (uint16_t)(u ? around(u, ch, near, far) : before(mean[ch], last[ch])); size[i] = (uint16_t)v;
            if (u) *u++ = (uint16_t)v; else { mean[ch] += v - (mean[ch] >> 4); last[ch] = v; }
            if (++ch == near) ch = 0;
        }
    }
    free(room);
    return 0;
}
int v5_sizes_count(const uint8_t *src, uint64_t n, const uint8_t head[16], uint32_t *counts) {
    V5Sizes t; uint16_t *at = (uint16_t *)malloc(n * 4 + 4); uint32_t raw;
    int bad = !at || head_of(head, &t) || places(src, n, &t, at, at + n);
    for (uint64_t i = 0; !bad && i < n; i++) counts[64 * at[i] + token(at[n + i], &raw)]++;
    free(at);
    return bad ? -1 : 0;
}
static inline double ops_part_of(double c) { return c > 0 ? c * log2(c) : 0; }
static inline double apart(const double *a, const double *b, uint32_t s) {                /* bits that one table for both costs more than two */
    double x = 0, y = 0, d = 0;
    for (uint32_t k = 0; k < s; k++) { if (a[k] > 0 && b[k] > 0) d += ops_part_of(a[k]) + ops_part_of(b[k]) - ops_part_of(a[k] + b[k]); x += a[k]; y += b[k]; }
    return d + ops_part_of(x + y) - ops_part_of(x) - ops_part_of(y);
}
/* starts with one table per place that occurs and puts the two together that lose least, until a table is worth its bytes */
int64_t v5_sizes_model(const uint32_t *counts, const uint8_t head[16], double share, uint8_t *out) {
    V5Sizes t; uint32_t many = 0, id[MAPS], of[MAPS], near[MAPS]; int64_t size = -1;
    double *c = (double *)malloc(MAPS * 64 * sizeof(double)), *gap = NULL, *least = (double *)malloc(MAPS * sizeof(double));
    if (!c || !least || head_of(head, &t)) goto done;
    const uint32_t S = t.symbols;
    for (uint32_t k = 0; k < MAPS; k++) {
        double sum = 0;
        for (uint32_t j = 0; j < S; j++) sum += c[64 * many + j] = counts[64 * k + j];
        of[k] = MAPS;
        if (sum > 0) { id[many] = k; of[k] = many++; }
    }
    if (!many) { for (uint32_t j = 0; j < S; j++) c[j] = 1; id[0] = 0; of[0] = 0; many = 1; }
    if (!(gap = (double *)malloc((size_t)many * many * sizeof(double)))) goto done;
#define GAP(i, j) gap[(size_t)(i) * many + (j)]
    for (uint32_t i = 0; i < many; i++) for (uint32_t j = 0; j < i; j++) GAP(i, j) = GAP(j, i) = apart(c + 64 * i, c + 64 * j, S);
    for (uint32_t i = 0; i < many; i++) { least[i] = 1e300; near[i] = i; for (uint32_t j = 0; j < many; j++) if (j != i && GAP(i, j) < least[i]) { least[i] = GAP(i, j); near[i] = j; } }
    for (uint32_t left = many; left > 1; left--) {
        uint32_t a = many;
        for (uint32_t i = 0; i < many; i++) if (id[i] < MAPS && (a == many || least[i] < least[a])) a = i;
        if (left <= 64 && least[a] * share > 4.5 * S) break;
        uint32_t b = near[a];
        if (b < a) { uint32_t q = a; a = b; b = q; }
        for (uint32_t j = 0; j < S; j++) c[64 * a + j] += c[64 * b + j];
        id[b] = MAPS;
        for (uint32_t k = 0; k < MAPS; k++) if (of[k] == b) of[k] = a;
        for (uint32_t i = 0; i < many; i++) if (i != a && id[i] < MAPS) GAP(i, a) = GAP(a, i) = apart(c + 64 * i, c + 64 * a, S);
        for (uint32_t i = 0; i < many; i++) {
            if (id[i] == MAPS) continue;
            if (i == a || near[i] == a || near[i] == b) { least[i] = 1e300; near[i] = i; for (uint32_t j = 0; j < many; j++) if (j != i && id[j] < MAPS && GAP(i, j) < least[i]) { least[i] = GAP(i, j); near[i] = j; } }
            else if (GAP(i, a) < least[i]) { least[i] = GAP(i, a); near[i] = a; }
        }
    }
    uint32_t tables = 0;
    for (uint32_t i = 0; i < many; i++) if (id[i] < MAPS) {
        double top = 0; uint8_t *q = out + 16 + MAPS + tables * S;
        for (uint32_t j = 0; j < S; j++) if (c[64 * i + j] > top) top = c[64 * i + j];
        for (uint32_t j = 0; j < S; j++) q[j] = c[64 * i + j] > 0 ? v5w_code_of(c[64 * i + j] / top) : 0;
        near[i] = tables++;
    }
    memcpy(out, head, 16); w32(out + 8, tables);
    for (uint32_t k = 0; k < MAPS; k++) {                                       /* a place that did not occur gets the table of the next one like it */
        uint32_t at = of[k];
        for (uint32_t d = 8; at == MAPS && d < MAPS; d += 8) { if (d <= k && of[k - d] < MAPS) at = of[k - d]; else if (k + d < MAPS) at = of[k + d]; }
        for (uint32_t d = 1; at == MAPS; d++) { if (d <= k && of[k - d] < MAPS) at = of[k - d]; else if (k + d < MAPS) at = of[k + d]; }
        out[16 + k] = (uint8_t)near[at];
    }
    size = 16 + MAPS + (int64_t)tables * S;
done:
    free(c); free(gap); free(least);
    return size;
}
int64_t v5_sizes(uint8_t *dst, size_t cap, const uint8_t *src, uint64_t n, const uint8_t *model, uint64_t mlen) {
    V5Sizes t; uint32_t x[4] = {1u << 16, 1u << 16, 1u << 16, 1u << 16}, *f = NULL; uint16_t *at = NULL; size_t to = cap; int64_t size = -1;
    if (!n || n >= 1u << 31 || cap < 64 || v5o_sizes_open(model, mlen, &t)) return -1;
    at = (uint16_t *)malloc(n * 4); f = (uint32_t *)malloc(64ull * 8 * t.tables);
    if (!at || !f || places(src, n, &t, at, at + n)) goto done;
    for (uint32_t j = 0; j < t.tables; j++) { uint32_t *q = f + 128 * j, sum = 0; v5w_shares(model + 16 + MAPS + j * t.symbols, t.symbols, 12, q); for (uint32_t k = 0; k < t.symbols; k++) { q[64 + k] = sum; sum += q[k]; } }
    uint64_t part = quarter(n, t.near);
    for (uint64_t j = n; j--;) {                                              /* the order of the reader, backwards */
        uint64_t i = j < 4 * part ? (j & 3) * part + j / 4 : j; unsigned lane = j < 4 * part ? (unsigned)(j & 3) : 3;
        uint32_t raw, k = token(at[n + i], &raw), s = x[lane], *q = f + 128 * t.map[at[i]];
        if (to < 24) goto done;
        if (raw) { if (s >> (32 - raw)) { to -= 2; dst[to] = (uint8_t)s; dst[to + 1] = (uint8_t)(s >> 8); s >>= 16; } s = s << raw | (at[n + i] & ((1u << raw) - 1)); }
        if (s >= (uint64_t)q[k] << 20) { to -= 2; dst[to] = (uint8_t)s; dst[to + 1] = (uint8_t)(s >> 8); s >>= 16; }
        x[lane] = (s / q[k] << 12) + s % q[k] + q[64 + k];
    }
    memmove(dst + 20, dst + to, cap - to);
    w32(dst, (uint32_t)n);
    for (int k = 0; k < 4; k++) w32(dst + 4 + 4 * k, x[k]);
    size = (int64_t)(20 + cap - to);
done:
    free(at); free(f); v5o_sizes_close(&t);
    return size;
}

/* ------------------------------------------------------------------ sound: a guess from the samples before */

typedef struct { uint32_t order, ch, shift, block; uint64_t rows, blocks; } Filter;
static inline int filter_of(Filter *f, uint64_t n, uint64_t nc, uint32_t arg) {                /* n, nc: bytes */
    f->order = arg & 255; f->ch = arg >> 8 & 255; f->shift = arg >> 16 & 255; f->block = arg >> 24;
    if (!f->order || f->order > 32 || !f->ch || f->ch > 15 || !f->shift || f->shift > 15 || f->block < 8 || f->block > 20 || n % (2 * f->ch)) return -1;
    f->rows = n / 2 / f->ch; f->blocks = (f->rows + (1ull << f->block) - 1) >> f->block;
    return nc == 2ull * f->ch * f->order * f->blocks ? 0 : -1;
}
static inline uint32_t guess_of(const int16_t *x, const int16_t *c, uint32_t order) {        /* x: the newest sample last; c: for the oldest first. Modulo 2^32 */
    uint32_t s = 0, k = 0;
#ifdef __SSE2__
    __m128i v = _mm_setzero_si128();
    for (; k + 8 <= order; k += 8) v = _mm_add_epi32(v, _mm_madd_epi16(_mm_loadu_si128((const __m128i *)(const void *)(x + k)), _mm_loadu_si128((const __m128i *)(const void *)(c + k))));
    v = _mm_add_epi32(v, _mm_srli_si128(v, 8)); v = _mm_add_epi32(v, _mm_srli_si128(v, 4)); s = (uint32_t)_mm_cvtsi128_si32(v);
#endif
    for (; k < order; k++) s += (uint32_t)((int32_t)x[k] * c[k]);
    return s;
}
static inline void turned(const uint8_t *coefs, uint32_t order, int16_t *c) { for (uint32_t k = 0; k < order; k++) c[order - 1 - k] = (int16_t)r16(coefs + 2 * k); }
/* back 1: out = in + guess from out; 0: out = in - guess from in */
static inline int filter(uint8_t *out, const uint8_t *in, const uint8_t *coefs, const Filter *f, int back) {
    int16_t *x = (int16_t *)malloc((f->rows + f->order + 1) * 2), c[32];
    if (!x) return -1;
    for (uint32_t ch = 0; ch < f->ch; ch++) {
        memset(x, 0, f->order * 2ull);
#ifdef __SSE2__
        if (back && (f->order == 8 || f->order == 16 || f->order == 32)) {       /* the last samples stay in registers: reading what was just written would wait */
            __m128i h[5], k[4], half = _mm_set1_epi32(1 << (f->shift - 1)), by = _mm_cvtsi32_si128((int)f->shift); unsigned many = f->order / 8;
            for (unsigned j = 0; j < 5; j++) h[j] = _mm_setzero_si128();
            for (unsigned j = 0; j < 4; j++) k[j] = h[j];
            for (uint64_t i = 0; i < f->rows; i++) {
                if (!(i & ((1ull << f->block) - 1))) { turned(coefs + 2 * f->order * (ch * f->blocks + (i >> f->block)), f->order, c); for (unsigned j = 0; j < many; j++) k[j] = _mm_loadu_si128((const __m128i *)(const void *)(c + 8 * j)); }
                __m128i v = _mm_madd_epi16(h[0], k[0]);
                for (unsigned j = 1; j < many; j++) v = _mm_add_epi32(v, _mm_madd_epi16(h[j], k[j]));
                v = _mm_add_epi32(v, _mm_srli_si128(v, 8)); v = _mm_add_epi32(v, _mm_srli_si128(v, 4));
                uint32_t r = r16(in + 2 * (i * f->ch + ch)) + (uint32_t)_mm_cvtsi128_si32(_mm_sra_epi32(_mm_add_epi32(v, half), by));
                h[many] = _mm_cvtsi32_si128((int)(r & 0xFFFF));
                for (unsigned j = 0; j < many; j++) h[j] = _mm_or_si128(_mm_srli_si128(h[j], 2), _mm_slli_si128(h[j + 1], 14));
                out[2 * (i * f->ch + ch)] = (uint8_t)r; out[2 * (i * f->ch + ch) + 1] = (uint8_t)(r >> 8);
            }
            continue;
        }
#endif
        for (uint64_t i = 0; i < f->rows; i++) {
            if (!(i & ((1ull << f->block) - 1))) turned(coefs + 2 * f->order * (ch * f->blocks + (i >> f->block)), f->order, c);
            uint32_t g = guess_of(x + i, c, f->order) + (1u << (f->shift - 1)), v = r16(in + 2 * (i * f->ch + ch)), r;
            g = g >> f->shift | (g >> 31 ? ~0u << (32 - f->shift) : 0);
            r = back ? v + g : v - g;
            x[i + f->order] = (int16_t)(back ? r : v);
            out[2 * (i * f->ch + ch)] = (uint8_t)r; out[2 * (i * f->ch + ch) + 1] = (uint8_t)(r >> 8);
        }
    }
    free(x);
    return 0;
}
int v5o_filter(uint8_t *out, const uint8_t *in, uint64_t n, const uint8_t *coefs, uint64_t nc, uint32_t arg) {
    Filter f;
    return filter_of(&f, n, nc, arg) ? -1 : filter(out, in, coefs, &f, 1);
}
/* least squares per block: sums in whole numbers, so that every machine starts from the same ones */
int v5_filter(const uint8_t *src, uint64_t n, uint32_t arg, uint8_t *coefs, uint8_t *out) {
    Filter f;
    uint64_t rows = (arg >> 8 & 255) ? n / 2 / (arg >> 8 & 255) : 0, blocks = arg >> 24 < 32 ? (rows + (1ull << (arg >> 24)) - 1) >> (arg >> 24) : 0;
    if (filter_of(&f, n, 2ull * (arg >> 8 & 255) * (arg & 255) * blocks, arg)) return -1;
    uint32_t p = f.order;
    for (uint32_t ch = 0; ch < f.ch; ch++) for (uint64_t b = 0; b < f.blocks; b++) {
        double m[32][33], q[32]; int64_t s[33][33] = {{0}}; uint64_t from = b << f.block, to = from + (1ull << f.block) < f.rows ? from + (1ull << f.block) : f.rows;
        for (uint64_t i = from; i < to; i++) {
            int32_t v[33];
            for (uint32_t k = 0; k <= p; k++) v[k] = i >= k ? (int16_t)r16(src + 2 * ((i - k) * f.ch + ch)) : 0;
            for (uint32_t j = 0; j <= p; j++) for (uint32_t k = 0; k <= j; k++) s[j][k] += (int64_t)v[j] * v[k];
        }
        uint8_t *o = coefs + 2 * p * (ch * f.blocks + b); int ok = 1;
        for (uint32_t j = 0; j < p; j++) for (uint32_t k = 0; k <= j; k++) m[j][k] = (double)s[j + 1][k + 1];
        for (uint32_t j = 0; j < p; j++) { m[j][j] += m[j][j] * 1e-9 + (double)(to - from); q[j] = (double)s[j + 1][0]; }
        for (uint32_t j = 0; ok && j < p; j++) {                              /* Cholesky */
            for (uint32_t k = 0; k <= j; k++) { double v = m[j][k]; for (uint32_t i = 0; i < k; i++) v -= m[j][i] * m[k][i]; if (j == k) { if (!(v > 0)) { ok = 0; break; } m[j][j] = sqrt(v); } else m[j][k] = v / m[k][k]; }
            for (uint32_t k = 0; ok && k < j; k++) q[j] -= m[j][k] * q[k];
            if (ok) q[j] /= m[j][j];
        }
        for (uint32_t j = p; ok && j--;) { for (uint32_t k = j + 1; k < p; k++) q[j] -= m[k][j] * q[k]; q[j] /= m[j][j]; }
        for (uint32_t k = 0; k < p; k++) {
            double v = ok ? floor(q[k] * (1 << f.shift) + .5) : k ? 0 : 1 << f.shift;
            int32_t c = v > 32767 ? 32767 : v < -32768 ? -32768 : (int32_t)v;
            o[2 * k] = (uint8_t)c; o[2 * k + 1] = (uint8_t)((uint32_t)c >> 8);
        }
    }
    return filter(out, src, coefs, &f, 0);
}

/* ------------------------------------------------------------------ colours: red and blue as differences to green, around the middle of the range */

static inline int green(const uint8_t *x, uint64_t n, uint32_t arg, uint8_t *o, int back) {
    uint32_t w = arg & 255, ch = arg >> 8;
    if ((w != 1 && w != 2) || (ch != 3 && ch != 4) || n % (w * ch)) return -1;
#define GREEN(T, half, CH) for (uint64_t i = 0; i < n / sizeof(T); i += CH) { T v[4]; memcpy(v, x + i * sizeof(T), CH * sizeof(T)); \
        v[0] = (T)(back ? v[0] + v[1] - half : v[0] - v[1] + half); v[2] = (T)(back ? v[2] + v[1] - half : v[2] - v[1] + half); memcpy(o + i * sizeof(T), v, CH * sizeof(T)); }
    if (back && w == 1 && n >= ch) {                                           /* both colours of a pixel in one number; -128 is +128 here */
        uint64_t i = 0;
        for (; i + 4 <= n; i += ch) {
            uint32_t v = r32(x + i); v = (v & 0x00FF00FF) + (v >> 8 & 255) * 0x10001u + 0x00800080;
            o[i] = (uint8_t)v; o[i + 2] = (uint8_t)(v >> 16);
        }
        x += i; o += i; n -= i;
    }
    if (w == 1) { if (ch == 3) GREEN(uint8_t, 128, 3) else GREEN(uint8_t, 128, 4) }
    else { if (ch == 3) GREEN(uint16_t, 32768, 3) else GREEN(uint16_t, 32768, 4) }
    return 0;
}
int v5o_green(uint8_t *x, uint64_t n, uint32_t arg) { return green(x, n, arg, x, 1); }
int v5_green(const uint8_t *src, uint64_t n, uint32_t arg, uint8_t *out) { return green(src, n, arg, out, 0); }
#undef BEGIN
#undef TAKE
#undef STEP
#undef ROUND
#undef FINISH
#undef PI
#undef MAPS
#undef WORD
#undef VALUE
#undef BYTE
#undef PIXEL
#undef SOUND
#undef GAP
#undef GREEN
