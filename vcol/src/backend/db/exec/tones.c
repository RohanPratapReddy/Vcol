/* tones.c: what can be heard in sounds (loudness, tone, beat, harmony) and effects on them. exec.c includes it behind vision.c.
 * Written from the formulas in .dmp/design/media-math.md, which names the papers. Features have a line for every piece; pieces lie around k * step samples, as in AUDIO.STFT. */
#ifndef VCOL_EXEC_H
typedef int vdb_tones_part_of_vcol_c;
#else

static int xto_mono(XCtx *c, const XVal *a, int need, XSnd *s) {
    XSnd r = {0}; if (xg_sound(c, a, need, s)) return -1;
    if (s->ch == 1) return 0;
    if (xg_wave(c, s->n, 1, s, &r)) return -1;
    for (uint64_t k = 0; k < s->n; k++) { for (uint32_t q = 0; q < s->ch; q++) r.v[k] += s->v[k * s->ch + q]; r.v[k] /= s->ch; }
    *s = r; s->flat = 1; return 0;
}
static int xto_new(XCtx *c, double seconds, double rate, uint32_t ch, XSnd *o) {      /* a silent file */
    const XSnd as = {.file = 1}; if (!(rate >= 1 && rate <= 1e7) || !(seconds > 0 && seconds <= 1e6)) return x_no(c, VU_E_DATA, "a sound needs a length above 0 and a rate from 1 to 10000000");
    if (xg_wave(c, (uint64_t)fmax(1, nearbyint(seconds * rate)), ch, &as, o)) return -1;
    o->rate = nearbyint(rate); return 0;
}
static double xto_db(double x) { return 20 * log10(fmax(x, 1e-10)); }
/* the triangles of the mel scale, [mels][n / 2 + 1], each with the same area */
static double *xto_bank(XCtx *c, double rate, uint32_t n, uint32_t mels) {
    const uint32_t bins = n / 2 + 1; const double top = xo_mel(rate / 2); double *f = xla_room(c, (uint64_t)mels * bins); if (!f) return NULL;
    for (uint32_t q = 0; q < mels; q++) { const double lo = xo_hz(top * q / (mels + 1)), mid = xo_hz(top * (q + 1) / (mels + 1)), hi = xo_hz(top * (q + 2) / (mels + 1)); for (uint32_t z = 0; z < bins; z++) { const double h = z * rate / n, g = fmin((h - lo) / (mid - lo), (hi - h) / (hi - mid)); if (g > 0) f[(uint64_t)q * bins + z] = g * 2 / (hi - lo); } }
    return f;
}
/* how much louder every piece is than the one before it, over 128 bands in decibel: high where a tone begins */
static int xto_onset(XCtx *c, const XSnd *s, uint32_t hop, double **env, uint64_t *m) {
    const uint32_t N = 2048, bins = N / 2 + 1, M = 128; double *w, *re, *im, *f = xto_bank(c, s->rate, N, M), top = -INFINITY; if (!f || xo_window(c, NULL, N, &w) || xo_pieces(c, s->v, s->n, 1, N, hop, w, m, &re, &im)) return -1;
    double *e = xla_room(c, *m * M); if (!e || !(*env = xla_room(c, *m + 1))) return -1;
    for (uint64_t k = 0; k < *m; k++) for (uint32_t z = 0; z < bins; z++) re[k * bins + z] = re[k * bins + z] * re[k * bins + z] + im[k * bins + z] * im[k * bins + z];
    for (uint32_t q = 0; q < M; q++) for (uint32_t z = 0; z < bins; z++) { const double g = f[(uint64_t)q * bins + z]; if (g > 0) for (uint64_t k = 0; k < *m; k++) e[k * M + q] += g * re[k * bins + z]; }
    for (uint64_t k = 0; k < *m * M; k++) { e[k] = 10 * log10(fmax(e[k], 1e-10)); top = fmax(top, e[k]); }
    for (uint64_t k = 0; k < *m * M; k++) e[k] = fmax(e[k], top - 80);
    for (uint64_t k = 1; k < *m; k++) for (uint32_t q = 0; q < M; q++) (*env)[k] += fmax(0, e[k * M + q] - e[(k - 1) * M + q]) / M;
    return 0;
}
/* the speed at which it repeats itself best; what lies far from 120 beats in a minute counts less. 0: none */
static int xto_tempo(XCtx *c, const double *env, uint64_t m, double fps, double *bpm) {
    double mean = 0, best = 0; for (uint64_t k = 0; k < m; k++) mean += env[k] / (double)m;
    const uint64_t lo = (uint64_t)fmax(1, floor(fps * 60 / 320)), hi = (uint64_t)fmin((double)m - 1, ceil(fps * 60 / 30)); uint64_t at = 0; double *r = xla_room(c, hi + 2); *bpm = 0; if (!r) return -1;
    if (m < 4 || hi <= lo) return 0;
    for (uint64_t l = lo > 1 ? lo - 1 : 1; l <= hi; l++) { double s = 0; for (uint64_t k = l; k < m; k++) s += (env[k] - mean) * (env[k - l] - mean); r[l] = s / (double)m; }
    for (uint64_t l = lo; l <= hi; l++) { const double p = log2(60 * fps / (double)l / 120), x = r[l] * exp(-0.5 * p * p); if (x > best) { best = x; at = l; } }
    if (!at) return 0;
    double lag = (double)at; if (at > lo && at < hi) { const double d = r[at - 1] - 2 * r[at] + r[at + 1]; if (d < 0) lag += fmax(-0.5, fmin(0.5, 0.5 * (r[at - 1] - r[at + 1]) / d)); }      /* the top of the parabola through three */
    *bpm = 60 * fps / lag; return 0;
}

enum { XTO_RMS, XTO_ZERO, XTO_CENTRE, XTO_WIDTH, XTO_ROLL, XTO_FLAT, XTO_CONTRAST, XTO_CHROMA, XTO_NET, XTO_STRENGTH, XTO_ONSETS, XTO_TEMPO, XTO_BEATS, XTO_PITCH, XTO_CQT };
static int xto_hear(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XSnd s = {0}; int64_t N = 2048, hop = 512; double u = 0, v = 0; XTen t = {0}; uint64_t m = 0; XEA_NULL(o)
    if (xto_mono(c, a, how >= XTO_CENTRE && how != XTO_FLAT, &s)) return -1;
    if (how == XTO_STRENGTH || how == XTO_ONSETS || how == XTO_TEMPO || how == XTO_BEATS) {
        double *env, bpm = 0; if (xea_whole(c, a, n, 1, 512, 16, 65536, &hop) || (how == XTO_ONSETS && xea_num(c, a, n, 2, 0.07, &u)) || (how == XTO_BEATS && xea_num(c, a, n, 2, 0, &bpm)) || xto_onset(c, &s, (uint32_t)hop, &env, &m)) return -1;
        const double fps = s.rate / (double)hop; uint64_t have = 0;
        if (how == XTO_STRENGTH) { t.nd = 1; t.shape[0] = (uint32_t)m; t.n = m; t.v = env; return xq_out(c, &t, o); }
        if (xq_line(c, m, 0, &t)) return -1;
        if (how == XTO_ONSETS) {                                     /* the highest for 30 ms, above the mean of 100 ms on both sides, 30 ms behind the last one */
            double top = 0; for (uint64_t k = 0; k < m; k++) top = fmax(top, env[k]);
            const int64_t near_by = (int64_t)fmax(1, floor(0.03 * fps)), wide = (int64_t)fmax(1, floor(0.1 * fps)); int64_t last = -near_by - 1;
            for (int64_t k = 0; k < (int64_t)m && top > 0; k++) {
                double mean = 0; int64_t many = 0; int ok = env[k] > 0; for (int64_t q = k - near_by; q <= k + 1 && ok; q++) if (q >= 0 && q < (int64_t)m) ok = env[q] <= env[k];
                for (int64_t q = k - wide; q <= k + wide; q++) if (q >= 0 && q < (int64_t)m) { mean += env[q]; many++; }
                if (ok && env[k] / top >= mean / (double)many / top + u && k - last > near_by) { t.v[have++] = (double)k / fps; last = k; }
            }
        } else {
            if (bpm <= 0 && xto_tempo(c, env, m, fps, &bpm)) return -1;
            if (how == XTO_TEMPO) { if (bpm <= 0) { *o = xv_null(); return 0; } return xl_give(c, bpm, o); }
            const double p = bpm > 0 ? 60 * fps / bpm : 0; double sd = 0, mean = 0; if (p >= 2 && p < (double)m) {      /* Ellis: a chain of strong places whose distances are near to one beat */
                double *local = xla_room(c, 2 * m), *sum = local + m, *tops = xla_room(c, m); int64_t *from = (int64_t *)xm_get(c->mem, m * 8), at = -1; uint64_t many = 0; if (!local || !tops || !from) return c->code ? -1 : x_big(c);
                for (uint64_t k = 0; k < m; k++) mean += env[k] / (double)m;
                for (uint64_t k = 0; k < m; k++) sd += (env[k] - mean) * (env[k] - mean) / (double)m;
                sd = sd > 0 ? sqrt(sd) : 1; const int64_t R = (int64_t)p;
                for (int64_t k = 0; k < (int64_t)m; k++) for (int64_t q = -R; q <= R; q++) if (k + q >= 0 && k + q < (int64_t)m) { const double x = 32 * (double)q / p; local[k] += env[k + q] / sd * exp(-0.5 * x * x); }
                for (int64_t k = 0; k < (int64_t)m; k++) { double best = -INFINITY; from[k] = -1; for (int64_t q = k - (int64_t)nearbyint(2 * p); q <= k - (int64_t)fmax(1, nearbyint(p / 2)); q++) { if (q < 0) continue; const double x = log((double)(k - q) / p), y = sum[q] - 100 * x * x; if (y > best) { best = y; from[k] = q; } } if (best > 0) sum[k] = local[k] + best; else { sum[k] = local[k]; from[k] = -1; } }
                for (uint64_t k = 1; k + 1 < m; k++) if (sum[k] > sum[k - 1] && sum[k] >= sum[k + 1]) tops[many++] = sum[k];
                if (many) { qsort(tops, (size_t)many, 8, xs_up); const double half = tops[many / 2] / 2; for (uint64_t k = 1; k + 1 < m; k++) if (sum[k] > sum[k - 1] && sum[k] >= sum[k + 1] && sum[k] > half) at = (int64_t)k; }
                for (; at >= 0; at = from[at]) t.v[have++] = (double)at / fps;
                for (uint64_t k = 0; k < have / 2; k++) { const double x = t.v[k]; t.v[k] = t.v[have - 1 - k]; t.v[have - 1 - k] = x; }
            }
        }
        t.n = have; t.shape[0] = (uint32_t)have; return xq_out(c, &t, o);
    }
    if (how == XTO_PITCH) {                                          /* lowest, highest hertz, step, how unlike a period may be (0.1): de Cheveigne and Kawahara's YIN. A gap: no tone */
        double thr; if (xea_num(c, a, n, 1, 65, &u) || xea_num(c, a, n, 2, 2093, &v) || xea_whole(c, a, n, 3, 512, 1, 1 << 20, &hop) || xea_num(c, a, n, 4, 0.1, &thr)) return -1;
        if (!(u >= 1 && v > u && v <= s.rate / 2)) return x_no(c, VU_E_DATA, "a lowest and a highest tone between 1 and %g hertz were expected", s.rate / 2);
        uint32_t W = 256; const double most = s.rate / u + 2; if (most > 1e6) return x_no(c, VU_E_LIMIT, "the lowest tone is too low for this rate");
        while (W < most * 1.5) W *= 2;
        const uint32_t F = 4 * W, lo = (uint32_t)fmax(2, floor(s.rate / v)), hi = (uint32_t)most; double *x = xla_room(c, 6 * (uint64_t)F), *xi = x + F, *y = xi + F, *yi = y + F, *d = yi + F, *e = d + F; if (!x) return -1;
        m = s.n / (uint64_t)hop + 1; if (xq_line(c, m, 0, &t)) return -1;
        for (uint64_t k = 0; k < m; k++) {                           /* W samples against the same moved by up to hi: the products by Fourier, the squares by sums */
            memset(x, 0, (size_t)F * 32); e[0] = 0;
            for (uint32_t i = 0; i < 2 * W; i++) { const double z = s.v[xi_mirror((int64_t)(k * (uint64_t)hop) + i - W, (int64_t)s.n)]; y[i] = z; if (i < W) x[i] = z; e[i + 1] = e[i] + z * z; }
            xq_fft(x, xi, F, 0); xq_fft(y, yi, F, 0);
            for (uint32_t i = 0; i < F; i++) { const double p = x[i] * y[i] + xi[i] * yi[i], q = x[i] * yi[i] - xi[i] * y[i]; x[i] = p; xi[i] = q; }
            xq_fft(x, xi, F, 1); double sum = 0; d[0] = 1; t.v[k] = NAN; if (e[W] < 1e-9 * W) continue;
            for (uint32_t l = 1; l <= hi; l++) { const double z = fmax(0, e[W] + e[W + l] - e[l] - 2 * x[l]); sum += z; d[l] = sum > 0 ? z * l / sum : 1; }
            for (uint32_t l = lo; l < hi; l++) if (d[l] < thr) {
                while (l + 1 < hi && d[l + 1] < d[l]) l++;
                const double z = d[l - 1] - 2 * d[l] + d[l + 1], by = z > 0 ? fmax(-0.5, fmin(0.5, 0.5 * (d[l - 1] - d[l + 1]) / z)) : 0; t.v[k] = s.rate / (l + by); break;
            }
        }
        return xq_out(c, &t, o);
    }
    if (how == XTO_CQT) {                                            /* lowest hertz, tones, tones in an octave, step: every tone measured over the same number of its waves */
        int64_t bins, per; if (xea_num(c, a, n, 1, 32.70319566257483, &u) || xea_whole(c, a, n, 2, 84, 1, 1024, &bins) || xea_whole(c, a, n, 3, 12, 1, 192, &per) || xea_whole(c, a, n, 4, 512, 1, 1 << 20, &hop)) return -1;
        if (!(u > 0) || u * pow(2, (double)(bins - 1) / (double)per) >= s.rate / 2) return x_no(c, VU_E_DATA, "the highest of these tones is not below %g hertz", s.rate / 2);
        const double Q = 1 / (pow(2, 1 / (double)per) - 1); m = s.n / (uint64_t)hop + 1; if (xq_mat(c, (uint32_t)m, (uint32_t)bins, &t)) return -1;
        if (Q * s.rate / u > 1e7 || Q * s.rate / u / (1 - pow(2, -1 / (double)per)) * (double)m > 5e10) return x_no(c, VU_E_LIMIT, "too much work: a larger step or a higher lowest tone is needed");
        for (uint32_t b = 0; b < (uint32_t)bins; b++) {
            const double f = u * pow(2, b / (double)per); const uint32_t L = (uint32_t)fmax(1, ceil(Q * s.rate / f)); double *co = xla_room(c, 2 * (uint64_t)L), *si = co + L, sum = 0; if (!co) return -1;
            for (uint32_t i = 0; i < L; i++) { const double w = 0.5 - 0.5 * cos(2 * XH_PI * (i + 0.5) / L), z = 2 * XH_PI * f / s.rate * i; co[i] = w * cos(z); si[i] = w * sin(z); sum += w; }
            for (uint64_t k = 0; k < m; k++) { double re = 0, im = 0; const int64_t at = (int64_t)(k * (uint64_t)hop) - L / 2; const uint32_t from = at < 0 ? (uint32_t)-at : 0; for (uint32_t i = from; i < L && at + i < (int64_t)s.n; i++) { const double z = s.v[at + i]; re += z * co[i]; im += z * si[i]; } t.v[k * (uint64_t)bins + b] = hypot(re, im) / sum; }
        }
        return xq_out(c, &t, o);
    }
    if (xea_whole(c, a, n, 1, 2048, 2, 1 << 20, &N) || xea_whole(c, a, n, 2, N / 4 ? N / 4 : 1, 1, 1 << 20, &hop) || xea_num(c, a, n, 3, 0.85, &u)) return -1;
    if (N & 1) return x_no(c, VU_E_DATA, "the length of the pieces is an even number");
    if (how == XTO_RMS || how == XTO_ZERO) {
        m = s.n / (uint64_t)hop + 1; if ((double)m * (double)N > 5e10) return x_no(c, VU_E_LIMIT, "the step is too small for this sound");
        if (xq_line(c, m, 0, &t)) return -1;
        for (uint64_t k = 0; k < m; k++) {                           /* silent, or standing still, before and behind the sound */
            double z = 0; const int64_t from = (int64_t)(k * (uint64_t)hop) - N / 2;
            for (int64_t i = from < 0 ? 0 : from; i < from + N && i < (int64_t)s.n; i++) { if (how == XTO_RMS) z += s.v[i] * s.v[i]; else if (i > 0) z += (s.v[i] < 0) != (s.v[i - 1] < 0); }
            t.v[k] = how == XTO_RMS ? sqrt(z / (double)N) : z / (double)N;
        }
        return xq_out(c, &t, o);
    }
    double *w, *re, *im; const uint32_t bins = (uint32_t)N / 2 + 1; if (xo_window(c, NULL, (uint32_t)N, &w) || xo_pieces(c, s.v, s.n, 1, (uint32_t)N, (uint32_t)hop, w, &m, &re, &im)) return -1;
    for (uint64_t k = 0; k < m * bins; k++) re[k] = hypot(re[k], im[k]);
    const uint32_t cols = how == XTO_CONTRAST ? 7 : how == XTO_CHROMA ? 12 : how == XTO_NET ? 6 : 1; if (cols > 1 ? xq_mat(c, (uint32_t)m, cols, &t) : xq_line(c, m, 0, &t)) return -1;
    if (how == XTO_ROLL && !(u > 0 && u <= 1)) return x_no(c, VU_E_DATA, "a share above 0 and up to 1 was expected");
    double *z = xla_room(c, bins); if (!z) return -1;
    for (uint64_t k = 0; k < m; k++) {
        const double *p = re + k * bins, hz = s.rate / (double)N; double *d = t.v + k * cols, sum = 0, x = 0; for (uint32_t b = 0; b < bins; b++) { sum += p[b]; x += p[b] * b * hz; }
        switch (how) {
        case XTO_CENTRE: d[0] = sum > 0 ? x / sum : 0; break;
        case XTO_WIDTH: { const double mid = sum > 0 ? x / sum : 0; double y = 0; for (uint32_t b = 0; b < bins; b++) y += p[b] * (b * hz - mid) * (b * hz - mid); d[0] = sum > 0 ? sqrt(y / sum) : 0; break; }
        case XTO_ROLL: { double y = 0; uint32_t b = 0; for (; b < bins; b++) { y += p[b]; if (y >= u * sum) break; } d[0] = (b < bins ? b : bins - 1) * hz; break; }
        case XTO_FLAT: { double l = 0, y = 0; for (uint32_t b = 0; b < bins; b++) { const double q = fmax(1e-10, p[b] * p[b]); l += log(q); y += q; } d[0] = exp(l / bins) / (y / bins); break; }
        case XTO_CONTRAST:                                           /* seven bands, an octave each from 200 hertz: how far the loudest fiftieth lies above the quietest */
            for (uint32_t q = 0; q < 7; q++) {
                const uint32_t lo = q ? (uint32_t)ceil(200 * pow(2, q - 1.0) / hz) : 0, hi = q == 6 ? bins : (uint32_t)fmin(bins, ceil(200 * pow(2, q) / hz)); if (lo >= hi) continue;
                const uint32_t many = hi - lo, few = many < 50 ? 1 : many / 50; double top = 0, low = 0; memcpy(z, p + lo, (size_t)many * 8); qsort(z, many, 8, xs_up);
                for (uint32_t i = 0; i < few; i++) { low += z[i] / few; top += z[many - 1 - i] / few; }
                d[q] = xto_db(top) - xto_db(low);
            }
            break;
        default: {                                                   /* C, C sharp, .. B: what sounds in all octaves, the strongest is 1; NET: where fifths and thirds point to */
            double h[12] = {0}, top = 0, all = 0; for (uint32_t b = 1; b < bins; b++) { const double f = b * hz; if (f < 27.5 || f > 5000) continue; const double note = 12 * log2(f / 440) + 69, at = floor(note), g = note - at; const int q = (int)at % 12; h[q] += p[b] * p[b] * (1 - g); h[(q + 1) % 12] += p[b] * p[b] * g; }
            for (int q = 0; q < 12; q++) { top = fmax(top, h[q]); all += h[q]; }
            if (how == XTO_CHROMA) { for (int q = 0; q < 12; q++) d[q] = top > 1e-20 ? h[q] / top : 0; break; }
            static const double turn[3] = {7.0 / 6, 3.0 / 2, 2.0 / 3}, r[3] = {1, 1, 0.5}; for (int q = 0; q < 12; q++) for (int e = 0; e < 3; e++) { const double y = all > 1e-20 ? h[q] / all * r[e] : 0; d[2 * e] += y * sin(turn[e] * XH_PI * q); d[2 * e + 1] += y * cos(turn[e] * XH_PI * q); }
        }
        }
    }
    xq_calm(&t); return xq_out(c, &t, o);
}

/* ---------------------------------------------------------------- taken apart, put together, numbers */

enum { XTO_HARMONIC, XTO_PERCUSSIVE, XTO_GRIFFIN, XTO_DELTA, XTO_TODB, XTO_FROMDB, XTO_BANK, XTO_DTW, XTO_SNR, XTO_SDR, XTO_CREST, XTO_PEAK, XTO_QUIET, XTO_LOUD };
static int xto_numbers(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XSnd s = {0}, r = {0}; XTen t = {0}, x = {0}; double u, v, *w, *re, *im; int64_t i, j; uint64_t m; XEA_NULL(o)
    switch (how) {
    case XTO_HARMONIC: case XTO_PERCUSSIVE: {                        /* tones are lines along the time, blows lines across it: the middle one of 31 neighbours in each direction says which it is */
        const uint32_t N = 2048, hop = 512, bins = N / 2 + 1; const int64_t R = 15; if (xg_sound(c, a, 0, &s) || xea_num(c, a, n, 1, 1, &u) || xo_window(c, NULL, N, &w) || xg_wave(c, s.n, s.ch, &s, &r)) return -1;
        if (!(u >= 1)) return x_no(c, VU_E_DATA, "the margin is a number from 1");
        for (uint32_t q = 0; q < s.ch; q++) {
            if (xo_pieces(c, s.v + q, s.n, s.ch, N, hop, w, &m, &re, &im)) return -1;
            double *p = xla_room(c, m * bins), box[31]; if (!p) return -1;
            for (uint64_t k = 0; k < m * bins; k++) p[k] = hypot(re[k], im[k]);
            for (int64_t k = 0; k < (int64_t)m; k++) for (int64_t b = 0; b < bins; b++) {
                for (int64_t e = -R; e <= R; e++) box[e + R] = p[(uint64_t)xi_mirror(k + e, (int64_t)m) * bins + (uint64_t)b];
                double h = xi_middle(box, 31); for (int64_t e = -R; e <= R; e++) box[e + R] = p[(uint64_t)k * bins + (uint64_t)xi_mirror(b + e, bins)];
                double l = xi_middle(box, 31); if (how == XTO_HARMONIC) l *= u; else h *= u;
                const double all = h * h + l * l, g = all > 1e-30 ? (how == XTO_HARMONIC ? h * h : l * l) / all : 0.5; const uint64_t at = (uint64_t)k * bins + (uint64_t)b; re[at] *= g; im[at] *= g;
            }
            if (xo_join(c, re, im, m, N, hop, w, s.n, r.v + q, s.ch)) return -1;
        }
        return xg_play(c, &r, o);
    }
    case XTO_GRIFFIN: {                                              /* how strong every frequency is, step, turns (32), rate: the phases are looked for until they fit together (with a push, Perraudin) */
        if (xq_two(c, a, &t) || xq_int(c, &a[1], 1, 1 << 20, &i) || xea_whole(c, a, n, 2, 32, 1, 1000, &j) || xea_num(c, a, n, 3, 0, &u)) return -1;
        m = t.shape[0]; const uint32_t bins = t.shape[1], N = 2 * (bins - 1), hop = (uint32_t)i; if (bins < 2 || hop > N) return x_no(c, VU_E_DATA, "a result of SPECTROGRAM and its step were expected");
        for (uint64_t k = 0; k < t.n; k++) if (!(t.v[k] >= 0) || isinf(t.v[k])) return x_no(c, VU_E_DATA, "the strengths are numbers from 0");
        const uint64_t len = m > 1 ? (m - 1) * hop : hop; const XSnd as = {.file = u > 0, .flat = 1}; double *pr = xla_room(c, 2 * t.n), *pi = pr + t.n; if (!pr || xo_window(c, NULL, N, &w) || xg_wave(c, len, 1, &as, &s)) return -1;
        s.rate = u; double *ar = xla_room(c, 2 * t.n), *ai = ar + t.n; if (!ar) return -1;
        uint64_t seed = 88172645463325252u; for (uint64_t k = 0; k < t.n; k++) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; const double q = (double)(seed >> 11) / 9007199254740992.0 * 2 * XH_PI; ar[k] = t.v[k] * cos(q); ai[k] = t.v[k] * sin(q); }
        double *tr = (double *)xm_get(c->mem, (uint64_t)N * 16), *ti = tr + N, *sum = xla_room(c, 2 * (m * hop + N)), *d = sum + m * hop + N; if (!tr || !sum) return c->code ? -1 : x_big(c);
        for (int64_t turn = 0; turn < j; turn++) {                   /* as xo_join and xo_pieces, but always in the same room */
            memset(sum, 0, (size_t)(m * hop + N) * 16);
            for (uint64_t k = 0; k < m; k++) { for (uint32_t q = 0; q < N; q++) { const uint32_t b = q < bins ? q : N - q; tr[q] = ar[k * bins + b]; ti[q] = q < bins ? ai[k * bins + b] : -ai[k * bins + b]; } ti[0] = ti[N / 2] = 0; xq_fft(tr, ti, N, 1); for (uint32_t q = 0; q < N; q++) { sum[k * hop + q] += tr[q] * w[q]; d[k * hop + q] += w[q] * w[q]; } }
            for (uint64_t k = 0; k < len; k++) s.v[k] = d[k + N / 2] > 1e-10 ? sum[k + N / 2] / d[k + N / 2] : 0;
            if (turn + 1 == j) break;
            for (uint64_t k = 0; k < m; k++) {
                for (uint32_t q = 0; q < N; q++) { tr[q] = s.v[xi_mirror((int64_t)(k * hop) + q - N / 2, (int64_t)len)] * w[q]; ti[q] = 0; }
                xq_fft(tr, ti, N, 0);
                for (uint32_t b = 0; b < bins; b++) { const uint64_t at = k * bins + b; const double p = turn ? tr[b] + 0.99 * (tr[b] - pr[at]) : tr[b], q = turn ? ti[b] + 0.99 * (ti[b] - pi[at]) : ti[b], l = hypot(p, q); pr[at] = tr[b]; pi[at] = ti[b]; ar[at] = l > 1e-16 ? t.v[at] * p / l : t.v[at]; ai[at] = l > 1e-16 ? t.v[at] * q / l : 0; }
            }
        }
        return xg_play(c, &s, o);
    }
    case XTO_DELTA: {                                                /* the slope of the best line through 9 pieces */
        if (xq_real(c, a, &t) || xea_whole(c, a, n, 1, 9, 3, 1001, &i)) return -1;
        if (t.nd != 1 && t.nd != 2) return x_no(c, VU_E_DATA, "numbers by piece (and feature) were expected");
        if (xq_like(c, &t, &x)) return -1;
        const int64_t R = i / 2, M = t.shape[0]; const uint32_t cols = t.nd == 2 ? t.shape[1] : 1; double all = 0; for (int64_t k = -R; k <= R; k++) all += (double)(k * k);
        for (int64_t k = 0; k < M; k++) for (int64_t q = 1; q <= R; q++) for (uint32_t e = 0; e < cols; e++) x.v[(uint64_t)k * cols + e] += (double)q * (t.v[(uint64_t)(k + q < M ? k + q : M - 1) * cols + e] - t.v[(uint64_t)(k > q ? k - q : 0) * cols + e]) / all;
        return xq_out(c, &x, o);
    }
    case XTO_TODB: case XTO_FROMDB: {                                /* 1 is 0 decibel; TO: nothing lies more than 80 below the loudest */
        if (xq_real(c, a, &t) || xea_num(c, a, n, 1, 1, &u) || xea_num(c, a, n, 2, 80, &v)) return -1;
        if (!(u > 0)) return x_no(c, VU_E_DATA, "what counts as 0 decibel is above 0");
        double top = -INFINITY; if (xq_like(c, &t, &x)) return -1;
        for (uint64_t k = 0; k < t.n; k++) { x.v[k] = how == XTO_TODB ? isnan(t.v[k]) ? NAN : xto_db(fabs(t.v[k]) / u) : u * pow(10, t.v[k] / 20); if (x.v[k] > top) top = x.v[k]; }
        if (how == XTO_TODB) for (uint64_t k = 0; k < t.n; k++) if (x.v[k] < top - v) x.v[k] = top - v;
        return xq_out(c, &x, o);
    }
    case XTO_BANK: {                                                 /* rate, length of the pieces, bands */
        if (xl_float(c, a, &u) || xea_whole(c, a, n, 1, 2048, 2, 1 << 20, &i) || xea_whole(c, a, n, 2, 128, 1, 1024, &j)) return -1;
        if (!(u >= 1 && u <= 1e7) || (i & 1)) return x_no(c, VU_E_DATA, "a rate and an even length of the pieces were expected");
        double *f = xto_bank(c, u, (uint32_t)i, (uint32_t)j); if (!f) return -1;
        return xvi_table(c, f, (uint32_t)j, (uint32_t)i / 2 + 1, o);
    }
    case XTO_DTW: {                                                  /* two rows of numbers, or of vectors, laid on each other so that they fit best */
        if (xq_real(c, a, &t) || xq_real(c, &a[1], &x)) return -1;
        if (t.nd < 1 || t.nd > 2 || x.nd != t.nd || !t.n || !x.n || (t.nd == 2 && t.shape[1] != x.shape[1])) return x_no(c, VU_E_DATA, "two lists of numbers, or of equally long vectors, were expected");
        const uint64_t A = t.shape[0], B = x.shape[0]; const uint32_t cols = t.nd == 2 ? t.shape[1] : 1; if ((double)A * (double)B > 5e7) return x_no(c, VU_E_LIMIT, "the two are too long: take every tenth of them");
        double *D = xla_room(c, 2 * B); uint8_t *way = (uint8_t *)xm_get(c->mem, A * B); if (!D || !way) return c->code ? -1 : x_big(c);
        double *last = D, *now = D + B, dist; for (uint64_t p = 0; p < A; p++) {
            for (uint64_t q = 0; q < B; q++) { double e = 0; for (uint32_t k = 0; k < cols; k++) { const double y = t.v[p * cols + k] - x.v[q * cols + k]; e += y * y; } double best = p || q ? INFINITY : 0; uint8_t from = 0; if (p && q) { best = last[q - 1]; from = 3; } if (p && last[q] < best) { best = last[q]; from = 1; } if (q && now[q - 1] < best) { best = now[q - 1]; from = 2; } now[q] = best + sqrt(e); way[p * B + q] = from; }
            double *k = last; last = now; now = k;
        }
        dist = last[B - 1]; if (!isfinite(dist)) return x_no(c, VU_E_DATA, "the lists have gaps");
        uint64_t p = A - 1, q = B - 1, many = 0; uint32_t *at = (uint32_t *)xm_get(c->mem, (A + B) * 8); if (!at) return x_big(c);
        for (;;) { at[2 * many] = (uint32_t)p; at[2 * many + 1] = (uint32_t)q; many++; const uint8_t f = way[p * B + q]; if (!f) break; p -= f & 1; q -= f >> 1; }
        WJBuf b = {0}; vu_s(&b, "{"); xta_num(&b, "distance", dist); xta_key(&b, "path"); vu_s(&b, "["); while (many) { many--; char s2[48]; snprintf(s2, sizeof s2, "[%u,%u]%s", at[2 * many], at[2 * many + 1], many ? "," : ""); vu_s(&b, s2); }
        vu_s(&b, "]}"); return xv_buf(c, XV_JSON, &b, o);
    }
    case XTO_SNR: case XTO_SDR: {                                    /* the right one, the other one: in decibel; SDR: however loud the other one is */
        if (xto_mono(c, a, 0, &s) || xto_mono(c, &a[1], 0, &r)) return -1;
        if (s.n != r.n) return x_no(c, VU_E_DATA, "the two sounds have different lengths");
        double ss = 0, sr = 0, e = 0, ms = 0, mr = 0; for (uint64_t k = 0; how == XTO_SDR && k < s.n; k++) { ms += s.v[k] / (double)s.n; mr += r.v[k] / (double)s.n; }
        for (uint64_t k = 0; k < s.n; k++) { const double p = s.v[k] - ms, q = r.v[k] - mr; ss += p * p; sr += p * q; }
        const double g = how == XTO_SDR ? ss > 0 ? sr / ss : 0 : 1; for (uint64_t k = 0; k < s.n; k++) { const double y = r.v[k] - mr - g * (s.v[k] - ms); e += y * y; }
        if (ss <= 0 || g == 0 || e <= 0) { *o = xv_null(); return 0; }
        return xl_give(c, 10 * log10(g * g * ss / e), o);
    }
    case XTO_CREST: case XTO_PEAK: {                                 /* the highest sample: against the mean strength, or against a full scale */
        if (xg_sound(c, a, 0, &s)) return -1;
        double top = 0, e = 0; for (uint64_t k = 0; k < s.n * s.ch; k++) { top = fmax(top, fabs(s.v[k])); e += s.v[k] * s.v[k]; }
        if (top <= 0) { *o = xv_null(); return 0; }
        return xl_give(c, how == XTO_PEAK ? 20 * log10(top) : 20 * log10(top / sqrt(e / (double)(s.n * s.ch))), o);
    }
    default: {                                                       /* [[from, to], ..] in seconds: what is quieter than -40 decibel for half a second, or what is left between */
        if (xto_mono(c, a, 1, &s) || xea_num(c, a, n, 1, -40, &u) || xea_num(c, a, n, 2, 0.5, &v)) return -1;
        const uint64_t each = (uint64_t)fmax(1, nearbyint(s.rate / 100)), parts = (s.n + each - 1) / each; const double least = pow(10, u / 10); if (xq_mat(c, (uint32_t)(parts + 1), 2, &t)) return -1;
        uint64_t have = 0, from = 0, end = 0; int in = 0;            /* end: up to where it has been loud */
        for (uint64_t k = 0; k <= parts; k++) {
            int quiet = 0; if (k < parts) { double e = 0; const uint64_t lo = k * each, hi = lo + each < s.n ? lo + each : s.n; for (uint64_t q = lo; q < hi; q++) e += s.v[q] * s.v[q]; quiet = e / (double)(hi - lo) < least; }
            if (quiet && !in) { in = 1; from = k; }
            if (quiet || !in) continue;
            in = 0; const uint64_t lo = from * each, hi = k < parts ? k * each : s.n; if ((double)(hi - lo) < v * s.rate) continue;
            if (how == XTO_QUIET) { t.v[2 * have] = (double)lo / s.rate; t.v[2 * have + 1] = (double)hi / s.rate; have++; } else if (lo > end) { t.v[2 * have] = (double)end / s.rate; t.v[2 * have + 1] = (double)lo / s.rate; have++; }
            end = hi;
        }
        if (how == XTO_LOUD && end < s.n) { t.v[2 * have] = (double)end / s.rate; t.v[2 * have + 1] = (double)s.n / s.rate; have++; }
        t.shape[0] = (uint32_t)have; t.n = 2 * have; return xq_out(c, &t, o);
    }
    }
}

/* ---------------------------------------------------------------- effects */

/* heard again a little later, by a time that swings: base + depth * sin; all in seconds */
static int xto_swing(XCtx *c, XSnd *s, double base, double depth, double hz, double back, double dry, double wet) {
    const uint64_t L = (uint64_t)ceil((base + depth) * s->rate) + 3; double *line = xla_room(c, L * s->ch); if (!line) return -1;
    for (uint64_t k = 0; k < s->n; k++) {
        const double late = fmax(0, (base + depth * sin(2 * XH_PI * hz * (double)k / s->rate)) * s->rate - 1), f = late - floor(late); const uint64_t i = (k + 2 * L - (uint64_t)late - 1) % L, j = (i + L - 1) % L;      /* line[k - 1 - late] */
        for (uint32_t q = 0; q < s->ch; q++) { double *x = &s->v[k * s->ch + q]; const double y = line[i * s->ch + q] * (1 - f) + line[j * s->ch + q] * f; line[k % L * s->ch + q] = *x + back * y; *x = dry * *x + wet * y; }
    }
    return 0;
}
enum { XTO_PRE, XTO_DE, XTO_MU, XTO_UNMU, XTO_FADE, XTO_REVERSE, XTO_REPEAT, XTO_PAN, XTO_CHANNEL, XTO_STRIP, XTO_COMPRESS, XTO_LIMIT, XTO_GATE, XTO_ECHO, XTO_REVERB, XTO_CHORUS, XTO_FLANGER, XTO_PHASER, XTO_TREMOLO, XTO_VIBRATO, XTO_DRIVE, XTO_BASS, XTO_TREBLE, XTO_DC };
static int xto_effect(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XSnd s = {0}, r = {0}; double v[4] = {0}, w; int64_t i; int way; XoStep f; XEA_NULL(o)
    if (xg_sound(c, a, how == XTO_FADE || (how >= XTO_STRIP && how != XTO_DRIVE && how != XTO_DC), &s)) return -1;
    const uint64_t all = s.n * s.ch;
    switch (how) {
    case XTO_PRE: case XTO_DE:
        if (xea_num(c, a, n, 1, 0.97, &w)) return -1;
        if (!(fabs(w) < 1)) return x_no(c, VU_E_DATA, "a number between -1 and 1 was expected");
        f = how == XTO_PRE ? xo_step(1, -w, 0, 1, 0, 0) : xo_step(1, 0, 0, 1, -w, 0); xo_run(&s, &f, 1); break;
    case XTO_MU: case XTO_UNMU: {                                    /* as telephones have it: whole numbers from 0, small steps for what is quiet */
        if (xea_whole(c, a, n, 1, 256, 2, 65536, &i)) return -1;
        const double mu = (double)i - 1; for (uint64_t k = 0; k < all; k++) { double x = s.v[k]; if (how == XTO_MU) { x = fmax(-1, fmin(1, x)); s.v[k] = floor((copysign(log1p(mu * fabs(x)) / log1p(mu), x) + 1) / 2 * mu + 0.5); } else { x = 2 * x / mu - 1; s.v[k] = copysign(expm1(fabs(x) * log1p(mu)) / mu, x); } }
        s.file = 0; s.flat = s.ch == 1; break;
    }
    case XTO_FADE: {                                                 /* seconds from the beginning, seconds to the end */
        if (xea_num(c, a, n, 1, 0, &v[0]) || xea_num(c, a, n, 2, 0, &v[1]) || xea_word(c, a, n, 3, " linear sine log ", 0, &way)) return -1;
        for (int e = 0; e < 2; e++) { const double m = fmin((double)s.n, floor(v[e] * s.rate)); for (uint64_t k = 0; m > 0 && k < (uint64_t)m; k++) { const double x = (double)k / m, g = way == 0 ? x : way == 1 ? sin(x * XH_PI / 2) : k ? pow(10, 3 * (x - 1)) : 0; double *p = s.v + (e ? s.n - 1 - k : k) * s.ch; for (uint32_t q = 0; q < s.ch; q++) p[q] *= g; } }
        break;
    }
    case XTO_REVERSE: for (uint64_t k = 0; k < s.n / 2; k++) for (uint32_t q = 0; q < s.ch; q++) { double *x = &s.v[k * s.ch + q], *y = &s.v[(s.n - 1 - k) * s.ch + q]; w = *x; *x = *y; *y = w; } break;
    case XTO_REPEAT:
        if (xq_int(c, &a[1], 1, 1000000, &i)) return -1;
        if ((double)s.n * (double)i > 1e15 || xg_wave(c, s.n * (uint64_t)i, s.ch, &s, &r)) return c->code ? -1 : x_big(c);
        for (int64_t k = 0; k < i; k++) memcpy(r.v + (uint64_t)k * all, s.v, (size_t)all * 8);
        return xg_play(c, &r, o);
    case XTO_PAN:                                                    /* -1 left .. 1 right; the strength of both together stays */
        if (xl_float(c, &a[1], &w)) return -1;
        if (!(fabs(w) <= 1) || s.ch > 2) return x_no(c, VU_E_DATA, "one or two channels, and a place from -1 (left) to 1 (right), were expected");
        if (xg_wave(c, s.n, 2, &s, &r)) return -1;
        r.flat = 0; for (uint64_t k = 0; k < s.n; k++) { const double *p = s.v + k * s.ch, x = (w + 1) * XH_PI / 4, by = s.ch == 2 ? sqrt(2) : 1; r.v[2 * k] = p[0] * cos(x) * by; r.v[2 * k + 1] = p[s.ch - 1] * sin(x) * by; }
        return xg_play(c, &r, o);
    case XTO_CHANNEL:
        if (xq_int(c, &a[1], 0, (int64_t)s.ch - 1, &i) || xg_wave(c, s.n, 1, &s, &r)) return -1;
        r.flat = 1; for (uint64_t k = 0; k < s.n; k++) r.v[k] = s.v[k * s.ch + (uint64_t)i];
        return xg_play(c, &r, o);
    case XTO_STRIP: {                                                /* the silence at both ends goes, in steps of a hundredth of a second */
        if (xea_num(c, a, n, 1, -60, &w)) return -1;
        const uint64_t each = (uint64_t)fmax(1, nearbyint(s.rate / 100)); const double least = pow(10, w / 20); uint64_t lo = s.n, hi = 0;
        for (uint64_t k = 0; k < all; k++) if (fabs(s.v[k]) >= least) { if (lo == s.n) lo = k / s.ch; hi = k / s.ch + 1; }
        if (lo >= hi) { *o = xv_null(); return 0; }
        lo = lo / each * each; hi = (hi + each - 1) / each * each; if (hi > s.n) hi = s.n;
        s.v += lo * s.ch; s.n = hi - lo; break;
    }
    case XTO_COMPRESS: case XTO_LIMIT: case XTO_GATE: {              /* threshold in decibel; ratio; attack and release in milliseconds; louder afterwards by so much */
        double ratio = INFINITY, up = 0, down = 50, more = 0; uint32_t at = 2; if (xea_num(c, a, n, 1, how == XTO_LIMIT ? -1 : how == XTO_GATE ? -40 : -20, &v[0])) return -1;
        if (how == XTO_COMPRESS && xea_num(c, a, n, at++, 4, &ratio)) return -1;
        if (how != XTO_LIMIT && xea_num(c, a, n, at++, how == XTO_GATE ? 1 : 5, &up)) return -1;
        if (xea_num(c, a, n, at++, 50, &down) || (how == XTO_COMPRESS && xea_num(c, a, n, at, 0, &more))) return -1;
        if (!(ratio >= 1 && up >= 0 && down >= 0)) return x_no(c, VU_E_DATA, "a ratio from 1, and times from 0, were expected");
        const double ka = up > 0 ? exp(-1000 / (up * s.rate)) : 0, kr = down > 0 ? exp(-1000 / (down * s.rate)) : 0; double g = 0, open = 0, level = 0;
        for (uint64_t k = 0; k < s.n; k++) {
            double *p = s.v + k * s.ch, x = 0; for (uint32_t q = 0; q < s.ch; q++) x = fmax(x, fabs(p[q]));
            if (how == XTO_GATE) { level = fmax(x, level * kr); const double to = xto_db(level) >= v[0]; open = to + (open - to) * (to > open ? ka : kr); w = open; }
            else { const double over = xto_db(x) - v[0], to = over > 0 ? over * (1 - 1 / ratio) : 0; g = to + (g - to) * (to > g ? ka : kr); w = pow(10, (more - g) / 20); }      /* the limiter reacts at once: nothing gets over it */
            for (uint32_t q = 0; q < s.ch; q++) p[q] *= w;
        }
        break;
    }
    case XTO_ECHO: {                                                 /* seconds, how much of it comes back, each time again */
        if (xea_num(c, a, n, 1, 0.3, &v[0]) || xea_num(c, a, n, 2, 0.4, &v[1])) return -1;
        const double late = nearbyint(v[0] * s.rate); if (!(late >= 1 && late < 1e9 && fabs(v[1]) < 1)) return x_no(c, VU_E_DATA, "a time above 0, and a share below 1, were expected");
        const double tail = v[1] == 0 ? 0 : fmin(50, ceil(log(0.001) / log(fabs(v[1])))); if (xg_wave(c, s.n + (uint64_t)(late * tail), s.ch, &s, &r)) return -1;      /* until it is 60 decibel quieter */
        memcpy(r.v, s.v, (size_t)all * 8); for (uint64_t k = (uint64_t)late * s.ch; k < r.n * r.ch; k++) r.v[k] += v[1] * r.v[k - (uint64_t)late * s.ch];
        return xg_play(c, &r, o);
    }
    case XTO_REVERB: {                                               /* how large the room is, how soft its walls, how much of it is heard, all 0 .. 1: eight combs side by side, then four all-passes (Schroeder, Moorer) */
        static const uint16_t comb[8] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617}, pass[4] = {556, 441, 341, 225}; if (xea_num(c, a, n, 1, 0.5, &v[0]) || xea_num(c, a, n, 2, 0.5, &v[1]) || xea_num(c, a, n, 3, 0.33, &v[2])) return -1;
        for (int k = 0; k < 3; k++) if (!(v[k] >= 0 && v[k] <= 1)) return x_no(c, VU_E_DATA, "numbers from 0 to 1 were expected");
        const double back = 0.7 + 0.28 * v[0], soft = 0.4 * v[1], by = s.rate / 44100; if (xg_wave(c, s.n + (uint64_t)(s.rate * (0.5 + 2.5 * v[0])), s.ch, &s, &r)) return -1;
        double *x = xla_room(c, r.n); if (!x) return -1;
        for (uint32_t q = 0; q < s.ch; q++) {
            double *out = xla_room(c, r.n); if (!out) return -1;
            for (uint64_t k = 0; k < r.n; k++) x[k] = k < s.n ? s.v[k * s.ch + q] * 0.015 : 0;
            for (int e = 0; e < 8; e++) { const uint64_t L = (uint64_t)fmax(1, (comb[e] + 23.0 * (q & 1)) * by); double *line = xla_room(c, L), low = 0; if (!line) return -1; for (uint64_t k = 0, at = 0; k < r.n; k++) { const double y = line[at]; out[k] += y; low = y * (1 - soft) + low * soft; line[at] = x[k] + low * back; if (++at == L) at = 0; } }
            for (int e = 0; e < 4; e++) { const uint64_t L = (uint64_t)fmax(1, (pass[e] + 23.0 * (q & 1)) * by); double *line = xla_room(c, L); if (!line) return -1; for (uint64_t k = 0, at = 0; k < r.n; k++) { const double y = line[at], z = out[k]; line[at] = z + 0.5 * y; out[k] = y - z; if (++at == L) at = 0; } }
            for (uint64_t k = 0; k < r.n; k++) r.v[k * s.ch + q] = 3 * v[2] * out[k] + (k < s.n ? (1 - v[2]) * s.v[k * s.ch + q] : 0);
        }
        return xg_play(c, &r, o);
    }
    case XTO_CHORUS: case XTO_FLANGER: case XTO_VIBRATO: {           /* how often in a second, by how many milliseconds, how much of it */
        const int vib = how == XTO_VIBRATO, fl = how == XTO_FLANGER; if (xea_num(c, a, n, 1, vib ? 5 : fl ? 0.5 : 1.5, &v[0]) || xea_num(c, a, n, 2, vib ? 1 : 2, &v[1]) || (!vib && xea_num(c, a, n, 3, 0.5, &v[2]))) return -1;
        if (!(v[0] >= 0 && v[1] >= 0 && v[1] <= 1000 && v[2] >= 0 && v[2] <= 1)) return x_no(c, VU_E_DATA, "a speed from 0, up to 1000 milliseconds, and a share from 0 to 1 were expected");
        const double depth = v[1] / 1000; if (xto_swing(c, &s, how == XTO_CHORUS ? 0.02 + depth : depth + 0.0005, depth, v[0], fl ? 0.5 : 0, vib ? 0 : 1 - v[2] / 2, vib ? 1 : v[2] / 2)) return -1;
        break;
    }
    case XTO_PHASER: {                                               /* four all-passes whose middle swings between 300 and 3000 hertz */
        if (xea_num(c, a, n, 1, 0.5, &v[0]) || xea_num(c, a, n, 2, 0.5, &v[1])) return -1;
        if (!(v[0] >= 0 && v[1] >= 0 && v[1] <= 1)) return x_no(c, VU_E_DATA, "a speed from 0, and a share from 0 to 1, were expected");
        double *m = xla_room(c, 8 * (uint64_t)s.ch); if (!m) return -1;
        for (uint64_t k = 0; k < s.n; k++) { const double hz = fmin(s.rate * 0.45, 300 * pow(10, 0.5 - 0.5 * cos(2 * XH_PI * v[0] * (double)k / s.rate))), z = tan(XH_PI * hz / s.rate), g = (z - 1) / (z + 1); for (uint32_t q = 0; q < s.ch; q++) { double *x = &s.v[k * s.ch + q], y = *x; for (int e = 0; e < 4; e++) { double *p = m + 8 * (uint64_t)q + 2 * e; const double t = g * y + p[0] - g * p[1]; p[0] = y; p[1] = t; y = t; } *x = *x * (1 - v[1] / 2) + y * v[1] / 2; } }
        break;
    }
    case XTO_TREMOLO:
        if (xea_num(c, a, n, 1, 5, &v[0]) || xea_num(c, a, n, 2, 0.5, &v[1])) return -1;
        if (!(v[0] >= 0 && v[1] >= 0 && v[1] <= 1)) return x_no(c, VU_E_DATA, "a speed from 0, and a share from 0 to 1, were expected");
        for (uint64_t k = 0; k < s.n; k++) { w = 1 - v[1] * (0.5 - 0.5 * cos(2 * XH_PI * v[0] * (double)k / s.rate)); for (uint32_t q = 0; q < s.ch; q++) s.v[k * s.ch + q] *= w; }
        break;
    case XTO_DRIVE:
        if (xea_num(c, a, n, 1, 20, &v[0])) return -1;
        w = pow(10, v[0] / 20); for (uint64_t k = 0; k < all; k++) { const double x = fmax(-1, fmin(1, s.v[k] * w)); s.v[k] = (x - x * x * x / 3) * 1.5; }
        break;
    case XTO_BASS: case XTO_TREBLE: {                                /* a shelf: all below (above) a frequency by so many decibel */
        if (xl_float(c, &a[1], &v[0]) || xea_num(c, a, n, 2, how == XTO_BASS ? 100 : 3000, &v[1])) return -1;
        if (!(v[1] > 0 && v[1] < s.rate / 2 && fabs(v[0]) <= 60)) return x_no(c, VU_E_DATA, "at most 60 decibel, at a frequency between 0 and %g hertz", s.rate / 2);
        const double A = pow(10, v[0] / 40), z = 2 * XH_PI * v[1] / s.rate, co = (how == XTO_BASS ? 1 : -1) * cos(z), q = sin(z) * sqrt(2 * A), up = A + 1, dn = A - 1, g = how == XTO_BASS ? 1 : -1;      /* the high one is the low one with the circle turned round */
        f = xo_step(A * (up - dn * co + q), g * 2 * A * (dn - up * co), A * (up - dn * co - q), up + dn * co + q, -g * 2 * (dn + up * co), up + dn * co - q); xo_run(&s, &f, 1); break;
    }
    default: for (uint32_t q = 0; q < s.ch; q++) { w = 0; for (uint64_t k = 0; k < s.n; k++) w += s.v[k * s.ch + q] / (double)s.n; for (uint64_t k = 0; k < s.n; k++) s.v[k * s.ch + q] -= w; }
    }
    return xg_play(c, &s, o);
}

/* ---------------------------------------------------------------- several sounds; sounds out of nothing */

enum { XTO_CROSS, XTO_OVER, XTO_MERGE };
static int xto_several(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XSnd s = {0}, t = {0}, r = {0}; double u, v; XEA_NULL(o)
    if (xg_sound(c, a, how != XTO_MERGE, &s)) return -1;
    if (how == XTO_MERGE) {                                          /* the channels of all side by side; what is shorter is silent at the end */
        XSnd *q = (XSnd *)xm_get(c->mem, n * sizeof *q); uint64_t most = s.n, ch = s.ch, at = 0; if (!q) return x_big(c);
        q[0] = s; for (uint32_t k = 1; k < n; k++) { if (xg_sound(c, &a[k], 0, &q[k])) return -1; if (q[k].rate != s.rate) return x_no(c, VU_E_DATA, "the sounds have different rates"); if (q[k].n > most) most = q[k].n; ch += q[k].ch; }
        if (ch > 256) return x_no(c, VU_E_LIMIT, "at most 256 channels");
        if (xg_wave(c, most, (uint32_t)ch, &s, &r)) return -1;
        r.flat = 0; for (uint32_t k = 0; k < n; k++) { for (uint64_t i = 0; i < q[k].n; i++) for (uint32_t e = 0; e < q[k].ch; e++) r.v[i * ch + at + e] = q[k].v[i * q[k].ch + e]; at += q[k].ch; }
        return xg_play(c, &r, o);
    }
    if (xg_sound(c, &a[1], 1, &t) || xea_num(c, a, n, 2, how == XTO_CROSS ? 1 : 0, &u) || xea_num(c, a, n, 3, 0, &v)) return -1;
    if (t.ch != s.ch || t.rate != s.rate) return x_no(c, VU_E_DATA, "the sounds have different rates or channels");
    if (!(u >= 0 && u * s.rate < 1e15)) return x_no(c, VU_E_DATA, "a time from 0 was expected");
    uint64_t at = (uint64_t)nearbyint(u * s.rate); const double g = how == XTO_OVER ? pow(10, v / 20) : 1; uint64_t mix = 0;
    if (how == XTO_CROSS) { mix = at > s.n ? s.n : at; if (mix > t.n) mix = t.n; at = s.n - mix; }
    const uint64_t len = at + t.n > s.n ? at + t.n : s.n; if (xg_wave(c, len, s.ch, &s, &r)) return -1;
    memcpy(r.v, s.v, (size_t)(s.n * s.ch) * 8);
    for (uint64_t k = 0; k < mix; k++) { const double x = cos(((double)k + 0.5) / (double)mix * XH_PI / 2); for (uint32_t q = 0; q < s.ch; q++) r.v[(at + k) * s.ch + q] *= x; }      /* the strength of both together stays */
    for (uint64_t k = 0; k < t.n; k++) { const double x = k < mix ? sin(((double)k + 0.5) / (double)mix * XH_PI / 2) : g; for (uint32_t q = 0; q < s.ch; q++) r.v[(at + k) * s.ch + q] += x * t.v[k * s.ch + q]; }
    return xg_play(c, &r, o);
}
enum { XTO_SILENCE, XTO_TONE, XTO_CHIRP, XTO_NOISE };
static double xto_gauss(uint64_t *s) { double u[2]; for (int k = 0; k < 2; k++) { *s ^= *s << 13; *s ^= *s >> 7; *s ^= *s << 17; u[k] = ((double)(*s >> 11) + 0.5) / 9007199254740992.0; } return sqrt(-2 * log(u[0])) * cos(2 * XH_PI * u[1]); }
static int xto_make(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XSnd s = {0}; double u = 0, v = 0, len, rate, amp = 0.5; int way = 0; int64_t i = 1; uint32_t at = how == XTO_TONE ? 1 : how == XTO_CHIRP ? 2 : 0; XEA_NULL(o)
    if ((at && xl_float(c, a, &u)) || (at > 1 && xl_float(c, &a[1], &v)) || xl_float(c, &a[at], &len) || xea_num(c, a, n, at + 1, 44100, &rate)) return -1;
    if (how == XTO_SILENCE && xea_whole(c, a, n, 2, 1, 1, 64, &i)) return -1;
    if (xto_new(c, len, rate, (uint32_t)i, &s)) return -1;
    const double T = (double)s.n / s.rate; at += 2;
    switch (how) {
    case XTO_SILENCE: break;
    case XTO_TONE:
        if (xea_word(c, a, n, at, " sine square saw triangle ", 0, &way) || xea_num(c, a, n, at + 1, 0.5, &amp)) return -1;
        if (!(u > 0 && u < s.rate / 2)) return x_no(c, VU_E_DATA, "a frequency between 0 and %g hertz was expected", s.rate / 2);
        for (uint64_t k = 0; k < s.n; k++) { const double p = u * (double)k / s.rate, x = p - floor(p); s.v[k] = amp * (way == 0 ? sin(2 * XH_PI * x) : way == 1 ? (x < 0.5 ? 1 : -1) : way == 2 ? 2 * x - 1 : x < 0.25 ? 4 * x : x < 0.75 ? 2 - 4 * x : 4 * x - 4); }
        break;
    case XTO_CHIRP:
        if (xea_word(c, a, n, at, " linear log ", 0, &way) || xea_num(c, a, n, at + 1, 0.5, &amp)) return -1;
        if (!(u > 0 && v > 0 && u <= s.rate / 2 && v <= s.rate / 2)) return x_no(c, VU_E_DATA, "frequencies between 0 and %g hertz were expected", s.rate / 2);
        for (uint64_t k = 0; k < s.n; k++) { const double t = (double)k / s.rate, p = way && u != v ? u * T / log(v / u) * (pow(v / u, t / T) - 1) : u * t + (v - u) / (2 * T) * t * t; s.v[k] = amp * sin(2 * XH_PI * (p - floor(p))); }
        break;
    default: {                                                       /* white: all frequencies alike; pink: every octave alike; brown: added up */
        if (xea_word(c, a, n, at, " white pink brown ", 0, &way) || xea_num(c, a, n, at + 1, 0.1, &amp) || xea_whole(c, a, n, at + 2, 1, 0, INT64_MAX, &i)) return -1;
        uint64_t seed = (uint64_t)i * 0x9E3779B97F4A7C15u + 0x2545F4914F6CDD1Du; double x[4] = {0}, y[4] = {0}, e = 0; if (!seed) seed = 1;
        for (uint64_t k = 0; k < s.n; k++) {
            for (int q = 3; q; q--) { x[q] = x[q - 1]; y[q] = y[q - 1]; }
            x[0] = xto_gauss(&seed); y[0] = way == 0 ? x[0] : way == 1 ? 0.049922035 * x[0] - 0.095993537 * x[1] + 0.050612699 * x[2] - 0.004408786 * x[3] + 2.494956002 * y[1] - 2.017265875 * y[2] + 0.522189400 * y[3] : 0.998 * y[1] + x[0]; s.v[k] = y[0]; e += y[0] * y[0];
        }
        e = sqrt(e / (double)s.n); for (uint64_t k = 0; k < s.n && e > 0; k++) s.v[k] *= amp / e;      /* amp is its mean strength */
    }
    }
    return xg_play(c, &s, o);
}

/* ---------------------------------------------------------------- the names of tones */

enum { XTO_MIDI, XTO_OFMIDI, XTO_NOTE, XTO_OFNOTE, XTO_MEL, XTO_OFMEL };
static int xto_name(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    static const char *const names[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"}; static const int8_t steps[7] = {9, 11, 0, 2, 4, 5, 7}; double x; XVal t; (void)n;
    if (how == XTO_OFNOTE) {                                         /* C4, F#3, Bb-1 */
        if (x_text(c, a, &t)) return -1;
        uint64_t k = 1; const int up = t.n ? t.v.p[0] & ~32 : 0; if (up < 'A' || up > 'G') return x_no(c, VU_E_DATA, "'%.*s' is no tone such as A4 or F#3", (int)(t.n < 20 ? t.n : 20), (const char *)t.v.p);
        int note = steps[up - 'A'], oct = 0, minus = 0, some = 0; for (; k < t.n && (t.v.p[k] == '#' || t.v.p[k] == 'b'); k++) note += t.v.p[k] == '#' ? 1 : -1;
        if (k < t.n && t.v.p[k] == '-') { minus = 1; k++; }
        for (; k < t.n && t.v.p[k] >= '0' && t.v.p[k] <= '9' && some < 3; k++, some++) oct = 10 * oct + (t.v.p[k] - '0');
        if (k != t.n) return x_no(c, VU_E_DATA, "'%.*s' is no tone such as A4 or F#3", (int)(t.n < 20 ? t.n : 20), (const char *)t.v.p);
        note += 12 * ((some ? minus ? -oct : oct : 4) + 1); return xl_give(c, 440 * pow(2, (note - 69) / 12.0), o);
    }
    if (xl_float(c, a, &x)) return -1;
    if (how == XTO_OFMIDI) return xl_give(c, 440 * pow(2, (x - 69) / 12), o);
    if (how == XTO_OFMEL) return xl_give(c, xo_hz(x), o);
    if (how == XTO_MEL && x >= 0) return xl_give(c, xo_mel(x), o);
    if (!(x > 0)) return x_no(c, VU_E_DATA, "a frequency above 0 was expected");
    const double m = 12 * log2(x / 440) + 69; if (how == XTO_MIDI) return xl_give(c, m, o);
    const double near_by = nearbyint(m); char s[24]; if (!(fabs(near_by) < 10000)) return x_no(c, VU_E_DATA, "there is no name for this tone");
    const int k = (int)near_by, oct = (int)floor(k / 12.0); snprintf(s, sizeof s, "%s%d", names[k - 12 * oct], oct - 1); return xv_copy(c, XV_TEXT, s, strlen(s), o);
}

#define X_TONE_FNS \
    {"audio_rms", 1, 3, 1, XTO_RMS, xto_hear}, {"audio_zero_crossings", 1, 3, 1, XTO_ZERO, xto_hear}, {"audio_centroid", 1, 3, 1, XTO_CENTRE, xto_hear}, {"audio_bandwidth", 1, 3, 1, XTO_WIDTH, xto_hear}, {"audio_rolloff", 1, 4, 1, XTO_ROLL, xto_hear}, {"audio_flatness", 1, 3, 1, XTO_FLAT, xto_hear}, {"audio_contrast", 1, 3, 1, XTO_CONTRAST, xto_hear}, \
    {"audio_chroma", 1, 3, 1, XTO_CHROMA, xto_hear}, {"audio_tonnetz", 1, 3, 1, XTO_NET, xto_hear}, {"audio_onset_strength", 1, 2, 1, XTO_STRENGTH, xto_hear}, {"audio_onsets", 1, 3, 1, XTO_ONSETS, xto_hear}, {"audio_tempo", 1, 2, 1, XTO_TEMPO, xto_hear}, {"audio_beats", 1, 3, 1, XTO_BEATS, xto_hear}, {"audio_pitch", 1, 5, 1, XTO_PITCH, xto_hear}, {"audio_cqt", 1, 5, 1, XTO_CQT, xto_hear}, \
    {"audio_harmonic", 1, 2, 1, XTO_HARMONIC, xto_numbers}, {"audio_percussive", 1, 2, 1, XTO_PERCUSSIVE, xto_numbers}, {"audio_griffin_lim", 2, 4, 1, XTO_GRIFFIN, xto_numbers}, {"audio_delta", 1, 2, 1, XTO_DELTA, xto_numbers}, {"audio_to_db", 1, 3, 1, XTO_TODB, xto_numbers}, {"audio_from_db", 1, 2, 1, XTO_FROMDB, xto_numbers}, {"audio_mel_filters", 1, 3, 1, XTO_BANK, xto_numbers}, \
    {"audio_dtw", 2, 2, 0, XTO_DTW, xto_numbers}, {"audio_snr", 2, 2, 0, XTO_SNR, xto_numbers}, {"audio_si_sdr", 2, 2, 0, XTO_SDR, xto_numbers}, {"audio_crest", 1, 1, 1, XTO_CREST, xto_numbers}, {"audio_peak_db", 1, 1, 1, XTO_PEAK, xto_numbers}, {"audio_find_silence", 1, 3, 1, XTO_QUIET, xto_numbers}, {"audio_split", 1, 3, 1, XTO_LOUD, xto_numbers}, \
    {"audio_preemphasis", 1, 2, 1, XTO_PRE, xto_effect}, {"audio_deemphasis", 1, 2, 1, XTO_DE, xto_effect}, {"audio_mulaw_encode", 1, 2, 1, XTO_MU, xto_effect}, {"audio_mulaw_decode", 1, 2, 1, XTO_UNMU, xto_effect}, {"audio_fade", 1, 4, 1, XTO_FADE, xto_effect}, {"audio_reverse", 1, 1, 1, XTO_REVERSE, xto_effect}, {"audio_repeat", 2, 2, 0, XTO_REPEAT, xto_effect}, \
    {"audio_pan", 2, 2, 0, XTO_PAN, xto_effect}, {"audio_channel", 2, 2, 0, XTO_CHANNEL, xto_effect}, {"audio_strip", 1, 2, 1, XTO_STRIP, xto_effect}, {"audio_compress", 1, 6, 1, XTO_COMPRESS, xto_effect}, {"audio_limit", 1, 3, 1, XTO_LIMIT, xto_effect}, {"audio_gate", 1, 4, 1, XTO_GATE, xto_effect}, {"audio_echo", 1, 3, 1, XTO_ECHO, xto_effect}, {"audio_reverb", 1, 4, 1, XTO_REVERB, xto_effect}, \
    {"audio_chorus", 1, 4, 1, XTO_CHORUS, xto_effect}, {"audio_flanger", 1, 4, 1, XTO_FLANGER, xto_effect}, {"audio_phaser", 1, 3, 1, XTO_PHASER, xto_effect}, {"audio_tremolo", 1, 3, 1, XTO_TREMOLO, xto_effect}, {"audio_vibrato", 1, 3, 1, XTO_VIBRATO, xto_effect}, {"audio_overdrive", 1, 2, 1, XTO_DRIVE, xto_effect}, {"audio_bass", 2, 3, 1, XTO_BASS, xto_effect}, {"audio_treble", 2, 3, 1, XTO_TREBLE, xto_effect}, {"audio_remove_dc", 1, 1, 1, XTO_DC, xto_effect}, \
    {"audio_crossfade", 2, 3, 1, XTO_CROSS, xto_several}, {"audio_overlay", 2, 4, 1, XTO_OVER, xto_several}, {"audio_merge_channels", 1, -1, 0, XTO_MERGE, xto_several}, {"audio_silence", 1, 3, 1, XTO_SILENCE, xto_make}, {"audio_tone", 2, 5, 1, XTO_TONE, xto_make}, {"audio_chirp", 3, 6, 1, XTO_CHIRP, xto_make}, {"audio_noise", 1, 5, 1, XTO_NOISE, xto_make}, \
    {"hz_to_midi", 1, 1, 0, XTO_MIDI, xto_name}, {"midi_to_hz", 1, 1, 0, XTO_OFMIDI, xto_name}, {"hz_to_note", 1, 1, 0, XTO_NOTE, xto_name}, {"note_to_hz", 1, 1, 0, XTO_OFNOTE, xto_name}, {"hz_to_mel", 1, 1, 0, XTO_MEL, xto_name}, {"mel_to_hz", 1, 1, 0, XTO_OFMEL, xto_name},
#endif
