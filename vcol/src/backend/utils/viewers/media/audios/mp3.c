/* mp3.c: writes MP3 (MPEG 1, layer III). Part of ../media.c
 *
 * Own code after ISO 11172-3; the last patents on it ended in 2017. The transform, the quantiser and the choice of the code tables are those of the standard; the tables themselves are read out of the ones that the decoder
 * has (db/exec/codecs/sound_tables.h). Kept simple on purpose: a constant number of bits, long windows only, every frame complete in itself (nothing is borrowed from the frames before). So it needs some more bits than
 * the best writers for the same quality: 192 kbit/s and more are meant for it. */
typedef struct { uint8_t len[16][16]; uint16_t code[16][16]; } MpwBook;
typedef struct {
    MpwBook book[32]; uint8_t flen[2][16], fcode[2][16];              /* the pairs; the fours of 0 and 1 */
    double fine[320], window[512], cos32[32][64], cos18[18][36], sine[36], cs[8], ca[8];
    double x[2][512], sub[2][18][32]; uint32_t rate, sr, kbps, ch, edge[23];      /* x: the last 512 samples, the newest first; sub: what the half before left */
    uint64_t cost[17][256]; double pow43[8207];                       /* cost: of a pair whose larger number is at most the first index (16: any), y << 4 | x: bits in up to three tables at once, 20 bits each. pow43: k ^ (4 / 3) */
} Mpw;
typedef struct { int32_t q[576]; uint8_t factor[22]; uint32_t gain, sfc, big, ones, c1, r0, r1, table[3], bits, head; } MpwPart;      /* bits: with the factors; head: of these */

static const uint8_t mpw_may[16][3] = {{0}, {1, 0, 0}, {2, 3, 0}, {5, 6, 0}, {7, 8, 9}, {7, 8, 9}, {10, 11, 12}, {10, 11, 12}, {13, 15, 0}, {13, 15, 0}, {13, 15, 0}, {13, 15, 0}, {13, 15, 0}, {13, 15, 0}, {13, 15, 0}, {13, 15, 0}};
static void mpw_walk(MpwBook *b, const int16_t *tab, uint32_t code, uint32_t have, uint32_t w, int32_t base) {      /* the decoder looks up some bits at a time; here all its ways are gone once */
    for (uint32_t k = 0; k < 1u << w; k++) {
        const int32_t leaf = tab[base + (int32_t)k]; if (leaf < 0) { mpw_walk(b, tab, code << w | k, have + w, (uint32_t)leaf & 7u, -(leaf >> 3)); continue; }
        const uint32_t l = (uint32_t)leaf >> 8, x = (uint32_t)leaf & 15, y = (uint32_t)leaf >> 4 & 15; b->len[x][y] = (uint8_t)(have + l); b->code[x][y] = (uint16_t)((code << w | k) >> (w - l));
    }
}
static Mpw *mpw_new(uint32_t rate, uint32_t kbps, uint32_t ch) {
    static const double alias[8] = {-0.6, -0.535, -0.33, -0.185, -0.095, -0.041, -0.0142, -0.0037}; Mpw *m = (Mpw *)edit_xcalloc(sizeof *m); m->rate = rate; m->kbps = kbps; m->ch = ch; m->sr = rate == 44100 ? 5 : rate == 48000 ? 6 : 7;
    for (uint32_t t = 1; t < 32; t++) if (t != 4 && t != 14) mpw_walk(&m->book[t], xkm_tabs + xkm_at[t], 0, 0, 5, 0);
    for (int c = 0; c < 2; c++) {
        const uint8_t *book = c ? xkm_tab33 : xkm_tab32;
        for (uint32_t k = 0; k < 16; k++) { const uint32_t leaf = book[k]; if (leaf & 8) { const uint32_t l = leaf & 7; m->flen[c][leaf >> 4] = (uint8_t)l; m->fcode[c][leaf >> 4] = (uint8_t)(k >> (4 - l)); continue; } const uint32_t w = leaf & 3; for (uint32_t i = 0; i < 1u << w; i++) { const uint32_t e = book[(leaf >> 3) + i], l = e & 7; m->flen[c][e >> 4] = (uint8_t)l; m->fcode[c][e >> 4] = (uint8_t)((k << w | i) >> (4 + w - l)); } }
    }
    for (uint32_t t = 0; t < 17; t++) for (uint32_t k = 0; k < 256; k++) {
        const uint32_t x = k & 15, y = k >> 4, sign = (x > 0) + (y > 0); uint64_t v = 0;
        for (int i = 0; i < 3; i++) if (t < 16) { if (mpw_may[t][i]) v |= (uint64_t)(m->book[mpw_may[t][i]].len[x][y] + sign) << (20 * i); } else v |= (uint64_t)(i < 2 ? m->book[i ? 24 : 16].len[x][y] + sign : (uint32_t)(x > 14) + (y > 14)) << (20 * i);
        m->cost[t][k] = v;
    }
    for (int k = 0; k < 320; k++) m->fine[k] = pow(2, -0.1875 * (k - 64 - 210));
    for (int k = 0; k < 8207; k++) m->pow43[k] = k * cbrt(k);
    for (int i = 0; i < 512; i++) m->window[i] = xkm_window[i < 256 ? 256 - i : i - 256] / 65536.0 / 32 * (i >> 6 & 1 ? -1 : 1);
    for (int i = 0; i < 32; i++) for (int k = 0; k < 64; k++) m->cos32[i][k] = cos((2 * i + 1) * (k - 16) * XK_PI / 64);
    for (int k = 0; k < 18; k++) for (int i = 0; i < 36; i++) m->cos18[k][i] = cos(XK_PI / 72 * (2 * i + 19) * (2 * k + 1)) / 9;
    for (int i = 0; i < 36; i++) m->sine[i] = sin(XK_PI / 36 * (i + 0.5));
    for (int i = 0; i < 8; i++) { const double r = sqrt(1 + alias[i] * alias[i]); m->cs[i] = 1 / r; m->ca[i] = alias[i] / r; }
    for (uint32_t k = 0, at = 0; k < 22; k++) { m->edge[k] = at; at += xkm_long[m->sr][k]; m->edge[k + 1] = at; }
    return m;
}
/* 576 samples of a channel -> 576 numbers, from low to high */
static void mpw_transform(Mpw *m, uint32_t c, const float *in, uint32_t step, double *o) {
    double now[18][32];
    for (int t = 0; t < 18; t++) {
        memmove(m->x[c] + 32, m->x[c], 480 * sizeof(double)); for (int i = 0; i < 32; i++) m->x[c][31 - i] = in[(size_t)(32 * t + i) * step];
        double y[64]; for (int i = 0; i < 64; i++) { y[i] = 0; for (int k = i; k < 512; k += 64) y[i] += m->window[k] * m->x[c][k]; }
        for (int i = 0; i < 32; i++) { double s = 0; for (int k = 0; k < 64; k++) s += m->cos32[i][k] * y[k]; now[t][i] = (t & 1) && (i & 1) ? -s : s; }
    }
    for (int b = 0; b < 32; b++) {
        double z[36]; for (int i = 0; i < 18; i++) { z[i] = m->sub[c][i][b] * m->sine[i]; z[18 + i] = now[i][b] * m->sine[18 + i]; }
        for (int k = 0; k < 18; k++) { double s = 0; for (int i = 0; i < 36; i++) s += z[i] * m->cos18[k][i]; o[18 * b + k] = s; }
        if (b) for (int i = 0; i < 8; i++) { double *u = &o[18 * b - 1 - i], *d = &o[18 * b + i]; const double a = *u, e = *d; *u = a * m->cs[i] + e * m->ca[i]; *d = e * m->cs[i] - a * m->ca[i]; }
    }
    memcpy(m->sub[c], now, sizeof now);
}

/* ---- numbers into bits */
static uint32_t mpw_pairs(const Mpw *m, const uint8_t *pair, const int32_t *q, uint32_t from, uint32_t to, uint32_t *table) {      /* the cheapest table for these; *table 0: they are all 0. pair: for every second number k, k + 1 and k, at most 15 each */
    int32_t top = 0; for (uint32_t k = from; k < to; k++) top = q[k] > top ? q[k] : top;
    *table = 0; if (!top) return 0;
    const uint64_t *cost = m->cost[top > 15 ? 16 : top]; uint64_t sum = 0; for (uint32_t k = from / 2; k < to / 2; k++) sum += cost[pair[k]];
    uint32_t n[3], best = UINT32_MAX; for (int i = 0; i < 3; i++) n[i] = (uint32_t)(sum >> (20 * i)) & 0xFFFFF;
    if (top <= 15) { for (int i = 0; i < 3; i++) if (mpw_may[top][i] && n[i] < best) { best = n[i]; *table = mpw_may[top][i]; } return best; }
    for (uint32_t i = 0; i < 2; i++) { uint32_t t = 16 + 8 * i; const uint32_t end = t + 8; while (t < end && top - 15 >= 1 << xkm_linbits[t]) t++; if (t < end && n[i] + n[2] * xkm_linbits[t] < best) { best = n[i] + n[2] * xkm_linbits[t]; *table = t; } }
    return best;
}
static uint32_t mpw_count(const Mpw *m, MpwPart *g) {                  /* the numbers are without their signs here */
    uint8_t pair[288]; for (uint32_t k = 0; k < 288; k++) { const int32_t x = g->q[2 * k], y = g->q[2 * k + 1]; pair[k] = (uint8_t)((x < 15 ? x : 15) | (y < 15 ? y : 15) << 4); }
    uint32_t end = 576; while (end > 1 && !g->q[end - 1] && !g->q[end - 2]) end -= 2;
    uint32_t big = end; while (big > 3 && (g->q[big - 1] | g->q[big - 2] | g->q[big - 3] | g->q[big - 4]) < 2) big -= 4;
    uint32_t f[2] = {0, 0}; for (uint32_t k = big; k < end; k += 4) { uint32_t v = 0, s = 0; for (uint32_t i = 0; i < 4; i++) { v = v << 1 | (g->q[k + i] != 0); s += g->q[k + i] != 0; } f[0] += m->flen[0][v] + s; f[1] += m->flen[1][v] + s; }
    g->big = big; g->ones = end; g->c1 = f[1] < f[0]; uint32_t bands = 0; while (bands < 22 && m->edge[bands] < big) bands++;
    uint32_t a = bands / 3, b = bands / 4; a = a < 1 ? 1 : a > 16 ? 16 : a; b = b < 1 ? 1 : b > 8 ? 8 : b; if (a + b > 21) b = 21 - a;
    g->r0 = a - 1; g->r1 = b - 1; const uint32_t e0 = m->edge[a] < big ? m->edge[a] : big, e1 = m->edge[a + b] < big ? m->edge[a + b] : big;
    return f[g->c1] + mpw_pairs(m, pair, g->q, 0, e0, &g->table[0]) + mpw_pairs(m, pair, g->q, e0, e1, &g->table[1]) + mpw_pairs(m, pair, g->q, e1, big, &g->table[2]);
}
static uint32_t mpw_try(const Mpw *m, const double *a34, const double *high, MpwPart *g, uint32_t gain) {      /* with steps of 2 ^ (gain / 4); UINT32_MAX: a number is too large for the tables. high: the largest of each band */
    g->gain = gain; double by[22];
    for (uint32_t b = 0; b < 22; b++) { by[b] = m->fine[(int)gain - 2 * g->factor[b] + 64]; if (high[b] * by[b] + 0.4054 > 8206) return UINT32_MAX; }
    for (uint32_t b = 0; b < 22; b++) vk()->steps(g->q + m->edge[b], a34 + m->edge[b], m->edge[b + 1] - m->edge[b], by[b]);
    return mpw_count(m, g);
}
/* one half of a channel into at most `room` bits. The factors lift bands in which the error could be heard: there the steps get finer, and coarser everywhere else, until that helps no more */
static void mpw_fit(const Mpw *m, const double *x, uint32_t room, MpwPart *best) {
    double x34[576], high[22], heard[22], peak = 0, least = INFINITY; MpwPart g; memset(best, 0, sizeof *best); memset(&g, 0, sizeof g); best->gain = 210;
    for (uint32_t k = 0; k < 576; k++) { const double a = fabs(x[k]); peak = fmax(peak, a); x34[k] = sqrt(a * sqrt(a)); }
    if (peak < 1e-7) return;
    for (uint32_t b = 0; b < 22; b++) { high[b] = 0; for (uint32_t k = m->edge[b]; k < m->edge[b + 1]; k++) if (x34[k] > high[b]) high[b] = x34[k]; }
    uint32_t was = 255;
    for (uint32_t b = 0; b < 22; b++) { double e = 0; for (uint32_t k = m->edge[b]; k < m->edge[b + 1]; k++) e += x[k] * x[k]; heard[b] = e / (m->edge[b + 1] - m->edge[b]); }
    { double t[22]; for (uint32_t b = 0; b < 22; b++) { double e = heard[b]; if (b) e = fmax(e, heard[b - 1] * 0.15); if (b + 1 < 22) e = fmax(e, heard[b + 1] * 0.02); t[b] = fmax(e * (b < 11 ? 0.006 : 0.02), 1e-11); } memcpy(heard, t, sizeof t); }      /* what may be wrong in a band: 22 decibels below it, 17 in the upper ones; louder neighbours cover more */
    for (uint32_t turn = 0; turn < 24; turn++) {
        uint32_t one = 0, two = 0, sfc = 16; for (uint32_t b = 0; b < 21; b++) { if (b < 11) { if (g.factor[b] > one) one = g.factor[b]; } else if (g.factor[b] > two) two = g.factor[b]; }
        uint32_t cost = UINT32_MAX; for (uint32_t k = 0; k < 16; k++) { const uint32_t v = xkm_scfc[k], l1 = v >> 2, l2 = v & 3; if (one < 1u << l1 && two < 1u << l2 && 11 * l1 + 10 * l2 < cost) { cost = 11 * l1 + 10 * l2; sfc = k; } }
        if (sfc == 16 || cost >= room) break;
        uint32_t lo = 0, hi = 255;
        if (was < 255) {                                              /* it is seldom far from the one of the turn before */
            const uint32_t from = was; int down = mpw_try(m, x34, high, &g, from) <= room - cost; if (down) hi = from; else lo = from + 1;
            for (uint32_t by = 1; lo < hi; by *= 2) { const uint32_t at = down ? (from > by ? from - by : 0) : from + by; if (at >= hi && !down) break; const int fits = mpw_try(m, x34, high, &g, at) <= room - cost; if (fits) hi = at; else lo = at + 1; if (fits != down) break; }
        }
        while (lo < hi) { const uint32_t mid = (lo + hi) / 2; if (mpw_try(m, x34, high, &g, mid) > room - cost) lo = mid + 1; else hi = mid; }      /* the finest steps that fit */
        was = lo;
        const uint32_t n = mpw_try(m, x34, high, &g, lo); if (n > room - cost) break;
        g.sfc = sfc; g.head = cost; g.bits = n + cost; double worst = 0, over = 0; uint32_t bad = 0, full = 0; uint8_t next[22]; memcpy(next, g.factor, sizeof next);
        double wrong[22]; for (uint32_t b = 0; b < 22; b++) { double e = 0; const double step = pow(2, ((double)lo - 210 - 2.0 * g.factor[b]) / 4); for (uint32_t k = m->edge[b]; k < m->edge[b + 1]; k++) { const double d = fabs(x[k]) - m->pow43[g.q[k]] * step; e += d * d; } wrong[b] = e / (m->edge[b + 1] - m->edge[b]) / heard[b]; if (b < 21) worst = fmax(worst, wrong[b]); if (wrong[b] > 1) over += log10(wrong[b]); }
        if (over < least) { least = over; *best = g; }
        for (uint32_t b = 0; b < 21; b++) if (wrong[b] > 1 && wrong[b] >= worst * 0.5) { bad++; if (next[b] >= (b < 11 ? 15 : 7)) full = 1; else next[b]++; }
        if (!bad || full) break;
        memcpy(g.factor, next, sizeof next);
    }
    for (uint32_t k = 0; k < 576; k++) if (x[k] < 0) best->q[k] = -best->q[k];
}
static void mpw_say(const Mpw *m, const MpwPart *g, XfoOut *w) {
    const uint32_t v = xkm_scfc[g->sfc]; if (g->bits) for (uint32_t b = 0; b < 21; b++) xfo_tell(w, g->factor[b], (int)(b < 11 ? v >> 2 : v & 3));
    const uint32_t e0 = m->edge[g->r0 + 1], e1 = m->edge[g->r0 + g->r1 + 2];
    for (uint32_t k = 0; k < g->big; k += 2) {
        const uint32_t t = g->table[k < e0 ? 0 : k < e1 ? 1 : 2], x = (uint32_t)abs(g->q[k]), y = (uint32_t)abs(g->q[k + 1]), a = x > 15 ? 15 : x, b = y > 15 ? 15 : y; if (!t) continue;
        xfo_tell(w, m->book[t].code[a][b], m->book[t].len[a][b]); if (a == 15 && xkm_linbits[t]) xfo_tell(w, x - 15, xkm_linbits[t]);
        if (x) xfo_tell(w, g->q[k] < 0, 1);
        if (b == 15 && xkm_linbits[t]) xfo_tell(w, y - 15, xkm_linbits[t]);
        if (y) xfo_tell(w, g->q[k + 1] < 0, 1);
    }
    for (uint32_t k = g->big; k < g->ones; k += 4) { uint32_t f = 0; for (uint32_t i = 0; i < 4; i++) f = f << 1 | (g->q[k + i] != 0); xfo_tell(w, m->fcode[g->c1][f], m->flen[g->c1][f]); for (uint32_t i = 0; i < 4; i++) if (g->q[k + i]) xfo_tell(w, g->q[k + i] < 0, 1); }
}
static uint32_t mpw_len(const Mpw *m, uint64_t frame, int *pad) {     /* bytes of this frame: one more now and then, so that the mean is right */
    const uint64_t all = 144000ull * m->kbps, a = (frame + 1) * (all % m->rate) / m->rate, b = frame * (all % m->rate) / m->rate; *pad = a > b; return (uint32_t)(all / m->rate) + (uint32_t)*pad;
}
static void mpw_head(const Mpw *m, int pad, int joint, XfoOut *w) {
    static const uint16_t kbps[15] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320}; uint32_t k = 1; while (k < 14 && kbps[k] < m->kbps) k++;
    xfo_tell(w, 0xFFFB, 16); xfo_tell(w, k, 4); xfo_tell(w, m->rate == 44100 ? 0 : m->rate == 48000 ? 1 : 2, 2); xfo_tell(w, (uint64_t)pad, 1); xfo_tell(w, 0, 1); xfo_tell(w, m->ch == 1 ? 3 : 1, 2); xfo_tell(w, joint ? 2 : 0, 2); xfo_tell(w, 4, 4);      /* original */
}
/* 1152 moments -> a frame. in: channel after channel for each moment */
static void mpw_frame(Mpw *m, uint64_t no, const float *in, XfoOut *w) {
    int pad; const uint32_t len = mpw_len(m, no, &pad), side = m->ch == 1 ? 17 : 32; uint32_t room = len * 8 - 32 - side * 8; MpwPart g[2][2]; double x[2][2][576], mid = 0, dif = 0; w->n = 0; w->acc = 0; w->have = 0;
    for (uint32_t q = 0; q < 2; q++) for (uint32_t c = 0; c < m->ch; c++) mpw_transform(m, c, in + (size_t)q * 576 * m->ch + c, m->ch, x[q][c]);
    if (m->ch == 2) for (uint32_t q = 0; q < 2; q++) for (uint32_t k = 0; k < 576; k++) { const double a = x[q][0][k] + x[q][1][k], b = x[q][0][k] - x[q][1][k]; mid += a * a; dif += b * b; }
    const int joint = m->ch == 2 && (dif < 0.1 * mid || mid < 0.1 * dif); if (joint) for (uint32_t q = 0; q < 2; q++) for (uint32_t k = 0; k < 576; k++) { const double a = x[q][0][k], b = x[q][1][k]; x[q][0][k] = (a + b) * 0.70710678118654752; x[q][1][k] = (a - b) * 0.70710678118654752; }
    double need[2][2], all = 0; for (uint32_t q = 0; q < 2; q++) for (uint32_t c = 0; c < m->ch; c++) { double e = 0; for (uint32_t k = 0; k < 576; k++) e += log2(1 + fabs(x[q][c][k]) * 4096); need[q][c] = e + 200; all += need[q][c]; }
    for (uint32_t q = 0; q < 2; q++) for (uint32_t c = 0; c < m->ch; c++) { uint32_t give = (uint32_t)(room * (need[q][c] / all)); if (give > 4095) give = 4095; mpw_fit(m, x[q][c], give, &g[q][c]); room -= g[q][c].bits; all -= need[q][c]; }
    mpw_head(m, pad, joint, w); xfo_tell(w, 0, 9); xfo_tell(w, 0, m->ch == 1 ? 5 : 3); xfo_tell(w, 0, (int)(4 * m->ch));
    for (uint32_t q = 0; q < 2; q++) for (uint32_t c = 0; c < m->ch; c++) { const MpwPart *r = &g[q][c]; xfo_tell(w, r->bits, 12); xfo_tell(w, r->big / 2, 9); xfo_tell(w, r->gain, 8); xfo_tell(w, r->sfc, 4); xfo_tell(w, 0, 1); for (int i = 0; i < 3; i++) xfo_tell(w, r->table[i], 5); xfo_tell(w, r->r0, 4); xfo_tell(w, r->r1, 3); xfo_tell(w, 0, 2); xfo_tell(w, r->c1, 1); }
    for (uint32_t q = 0; q < 2; q++) for (uint32_t c = 0; c < m->ch; c++) mpw_say(m, &g[q][c], w);
    if (w->have) xfo_tell(w, 0, 8 - w->have);
    while (w->n < len && !w->bad) xfo_tell(w, 0, 8);
}
/* the first frame holds no sound: how long the file is, and how much was added at both ends (as LAME writes it, and most players read it) */
static void mpw_info(const Mpw *m, uint64_t frames, uint64_t bytes, uint32_t front, uint32_t back, uint8_t *o) {
    int pad; const uint32_t len = mpw_len(m, 0, &pad), at = 4 + (m->ch == 1 ? 17 : 32); XfoOut w; memset(&w, 0, sizeof w); memset(o, 0, len); mpw_head(m, pad, 0, &w); if (!w.bad) memcpy(o, w.p, 4);
    free(w.p); uint8_t *q = o + at; memcpy(q, "Info\0\0\0\x0F", 8); xg_put32(q + 8, (uint32_t)frames); xg_put32(q + 12, (uint32_t)(bytes > 0xFFFFFFFF ? 0xFFFFFFFF : bytes)); for (int k = 0; k < 100; k++) q[16 + k] = (uint8_t)(k * 256 / 100);
    memcpy(q + 120, "Vcol     ", 9); q[129] = 1; q[141] = (uint8_t)(front >> 4); q[142] = (uint8_t)(front << 4 | back >> 8); q[143] = (uint8_t)back;
}
