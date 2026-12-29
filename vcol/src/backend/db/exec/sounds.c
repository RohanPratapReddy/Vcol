/* sounds.c: functions for sounds. exec.c includes it. A WAV file comes back as a WAV file with 32-bit floating point samples, a list of samples as a list. Where hertz or seconds count, the rate must be known:
 * audio(samples, rate) makes a file of a list. */
#ifndef VCOL_DB_H
typedef int vdb_sounds_part_of_vcol_c;
#else

#define XH_PI 3.14159265358979323846
static int xo_make(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XSnd s; int64_t r; (void)n; (void)how; if (xg_sound(c, a, 0, &s) || xq_int(c, &a[1], 1, 10000000, &r)) return -1;
    s.rate = (double)r; return xg_wav_out(c, &s, 32, o);
}

/* ---------------------------------------------------------------- filters: chains of second order (b0 b1 b2 a1 a2, a0 = 1) */

typedef struct { double b0, b1, b2, a1, a2; } XoStep;
static void xo_run(XSnd *s, const XoStep *f, uint32_t many) {
    for (uint32_t k = 0; k < many; k++) for (uint32_t q = 0; q < s->ch; q++) { double x1 = 0, x2 = 0; for (uint64_t i = q; i < s->n * s->ch; i += s->ch) { const double x = s->v[i], y = f[k].b0 * x + x1; x1 = f[k].b1 * x - f[k].a1 * y + x2; x2 = f[k].b2 * x - f[k].a2 * y; s->v[i] = y; } }
}
static XoStep xo_step(double b0, double b1, double b2, double a0, double a1, double a2) { return (XoStep){b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0}; }
/* Butterworth of any order as steps -> how many */
static uint32_t xo_butter(double hz, double rate, int order, int high, XoStep *f) {
    const double k = tan(XH_PI * hz / rate); uint32_t m = 0;
    for (int i = 0; i < order / 2; i++) { const double q = 2 * sin(XH_PI * (2 * i + 1) / (2 * order)); f[m++] = high ? xo_step(1, -2, 1, 1 + q * k + k * k, 2 * (k * k - 1), 1 - q * k + k * k) : xo_step(k * k, 2 * k * k, k * k, 1 + q * k + k * k, 2 * (k * k - 1), 1 - q * k + k * k); }
    if (order & 1) f[m++] = high ? xo_step(1, -1, 0, 1 + k, k - 1, 0) : xo_step(k, k, 0, 1 + k, k - 1, 0);
    return m;
}
enum { XH_LOW, XH_HIGH, XH_BAND, XH_NOTCH, XH_EQ };
static int xo_filter(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XSnd s; double v[3] = {0}; int64_t order = 4; XoStep f[16];
    if (xg_sound(c, a, 1, &s)) return -1;
    const double half = s.rate / 2;
    if (how == XH_EQ) {                                              /* [[hertz, decibel, q], ..]: each lifts or lowers what lies around it */
        XTen t; if (xq_two(c, &a[1], &t)) return -1;
        if (t.shape[1] < 2 || t.shape[1] > 3) return x_no(c, VU_E_DATA, "EQ needs a list of [hertz, decibel] or [hertz, decibel, q]");
        for (uint32_t k = 0; k < t.shape[0]; k++) { const double *p = t.v + (uint64_t)k * t.shape[1], q = t.shape[1] == 3 ? p[2] : 1; if (!(p[0] > 0 && p[0] < half && q > 0 && fabs(p[1]) <= 60)) return x_no(c, VU_E_DATA, "a band lies between 0 and %g hertz, with at most 60 decibel", half); const double A = pow(10, p[1] / 40), w = 2 * XH_PI * p[0] / s.rate, al = sin(w) / (2 * q); f[0] = xo_step(1 + al * A, -2 * cos(w), 1 - al * A, 1 + al / A, -2 * cos(w), 1 - al / A); xo_run(&s, f, 1); }
        return xg_play(c, &s, o);
    }
    if (xl_float(c, &a[1], &v[0]) || (how == XH_BAND && xl_float(c, &a[2], &v[1]))) return -1;
    if (!(v[0] > 0 && v[0] < half) || (how == XH_BAND && !(v[1] > v[0] && v[1] < half))) return x_no(c, VU_E_DATA, "a frequency between 0 and %g hertz was expected", half);
    if (how == XH_NOTCH) { double q = 30; if (n > 2 && xl_float(c, &a[2], &q)) return -1; if (!(q > 0)) return x_no(c, VU_E_DATA, "q is a number above 0"); const double w = 2 * XH_PI * v[0] / s.rate, al = tan(w / q / 2) ; f[0] = xo_step(1, -2 * cos(w), 1, 1 + al, -2 * cos(w), 1 - al); xo_run(&s, f, 1); return xg_play(c, &s, o); }
    const uint32_t last = how == XH_BAND ? 3 : 2; if (n > last && xq_int(c, &a[last], 1, 16, &order)) return -1;
    xo_run(&s, f, xo_butter(v[0], s.rate, (int)order, how != XH_LOW, f)); if (how == XH_BAND) xo_run(&s, f, xo_butter(v[1], s.rate, (int)order, 0, f));
    return xg_play(c, &s, o);
}

/* ---------------------------------------------------------------- loudness, length, rate */

/* LUFS as ITU-R BS.1770 has it: weighted as we hear, in pieces of 0.4 s, without the silent ones. NAN: silence */
static int xo_loud(XCtx *c, const XSnd *in, double *lufs) {
    XSnd s; if (xg_wave(c, in->n, in->ch, in, &s)) return -1; memcpy(s.v, in->v, (size_t)(in->n * in->ch) * 8);
    XoStep f[2]; const double r = s.rate, k1 = tan(XH_PI * 1681.974450955533 / r), vh = pow(10, 3.999843853973347 / 20), vb = pow(vh, 0.4996667741545416), q1 = 0.7071752369554196, d = 1 + k1 / q1 + k1 * k1, k2 = tan(XH_PI * 38.13547087602444 / r), q2 = 0.5003270373238773, e = 1 + k2 / q2 + k2 * k2;
    f[0] = xo_step(vh + vb * k1 / q1 + k1 * k1, 2 * (k1 * k1 - vh), vh - vb * k1 / q1 + k1 * k1, d, 2 * (k1 * k1 - 1), 1 - k1 / q1 + k1 * k1); f[1] = (XoStep){1, -2, 1, 2 * (k2 * k2 - 1) / e, (1 - k2 / q2 + k2 * k2) / e}; xo_run(&s, f, 2);
    uint64_t len = (uint64_t)(0.4 * r + 0.5), hop = (uint64_t)(0.1 * r + 0.5), m; if (!hop) hop = 1; if (len > s.n) len = s.n; m = (s.n - len) / hop + 1;
    double *z = (double *)xm_get(c->mem, m * 8), gate = pow(10, (-70 + 0.691) / 10), sum = 0; uint64_t have = 0; if (!z) return x_big(c);
    for (uint64_t k = 0; k < m; k++) { double p = 0; for (uint32_t q = 0; q < s.ch; q++) { double w = 0; for (uint64_t i = 0; i < len; i++) { const double x = s.v[(k * hop + i) * s.ch + q]; w += x * x; } p += (s.ch >= 5 && (q == s.ch - 1 || q == s.ch - 2) ? 1.41 : s.ch == 6 && q == 3 ? 0 : 1) * w / (double)len; } z[k] = p; }      /* the places behind count more, the one for the bass not at all */
    for (int turn = 0; turn < 2; turn++) { sum = 0; have = 0; for (uint64_t k = 0; k < m; k++) if (z[k] > gate) { sum += z[k]; have++; } if (!have) break; gate = fmax(gate, sum / (double)have * 0.1); }
    *lufs = have ? -0.691 + 10 * log10(sum / (double)have) : NAN; return 0;
}
static double xo_bessel0(double x) { double s = 1, t = 1; for (int k = 1; k < 60 && t > 1e-18 * s; k++) { t *= x / 2 / k * (x / 2 / k); s += t; } return s; }
/* to another rate: every new sample from 32 old ones on each side (more when the rate falls), weighted with a sinc under a Kaiser window. The length: n * to / from */
static int xo_rate(XCtx *c, const XSnd *s, double to, XSnd *o) {
    const double by = to / s->rate, cut = by < 1 ? by * 0.97 : 0.97, half = 32 / (by < 1 ? by : 1); const uint64_t m = (uint64_t)ceil((double)s->n * by - 1e-9);
    if (xg_wave(c, m ? m : 1, s->ch, s, o)) return -1;
    enum { FINE = 512 }; const uint64_t T = (uint64_t)ceil(half) * FINE + 2; double *w = (double *)xm_get(c->mem, T * 8); if (!w) return x_big(c);
    const double norm = xo_bessel0(9); for (uint64_t k = 0; k < T; k++) { const double x = (double)k / FINE, r = x / half; w[k] = r >= 1 ? 0 : (x == 0 ? cut : sin(XH_PI * cut * x) / (XH_PI * x)) * xo_bessel0(9 * sqrt(1 - r * r)) / norm; }
    for (uint64_t k = 0; k < o->n; k++) {
        const double at = (double)k / by; int64_t lo = (int64_t)ceil(at - half), hi = (int64_t)floor(at + half); if (lo < 0) lo = 0; if (hi >= (int64_t)s->n) hi = (int64_t)s->n - 1;
        for (int64_t i = lo; i <= hi; i++) { const double x = fabs(at - (double)i) * FINE; const uint64_t q = (uint64_t)x; const double f = x - (double)q, g = q + 1 < T ? w[q] * (1 - f) + w[q + 1] * f : 0; for (uint32_t z = 0; z < s->ch; z++) o->v[k * s->ch + z] += g * s->v[(uint64_t)i * s->ch + z]; }
    }
    o->rate = to; return 0;
}

/* ---------------------------------------------------------------- pieces and their frequencies */

static int xo_window(XCtx *c, const XVal *a, uint32_t n, double **w) {
    char t[16] = "hann"; if (a && xi_word(c, a, t)) return -1;
    if (!(*w = (double *)xm_get(c->mem, (uint64_t)n * 8 + 8))) return x_big(c);
    const int k = !strcmp(t, "hann") ? 0 : !strcmp(t, "hamming") ? 1 : !strcmp(t, "blackman") ? 2 : !strcmp(t, "rect") ? 3 : -1; if (k < 0) return x_no(c, VU_E_DATA, "'%s' is none of hann, hamming, blackman, rect", t);
    for (uint32_t i = 0; i < n; i++) { const double u = 2 * XH_PI * i / n; (*w)[i] = k == 0 ? 0.5 - 0.5 * cos(u) : k == 1 ? 0.54 - 0.46 * cos(u) : k == 2 ? 0.42 - 0.5 * cos(u) + 0.08 * cos(2 * u) : 1; }
    return 0;
}
/* pieces of n samples of one channel, hop apart, the first one around sample 0 (the sound goes on mirrored): n / 2 + 1 frequencies for each. re, im: [pieces][n / 2 + 1] */
static int xo_pieces(XCtx *c, const double *x, uint64_t len, uint32_t ch, uint32_t n, uint32_t hop, const double *w, uint64_t *pieces, double **re, double **im) {
    const uint64_t m = len / hop + 1; const uint32_t bins = n / 2 + 1; double *t = (double *)xm_get(c->mem, (uint64_t)n * 16), *u = t + n;
    if (m > XG_MOST / bins) return x_no(c, VU_E_LIMIT, "too many pieces: the step is too small for this sound");
    if (!t || !(*re = (double *)xm_get(c->mem, m * bins * 8)) || !(*im = (double *)xm_get(c->mem, m * bins * 8))) return x_big(c);
    for (uint64_t k = 0; k < m; k++) { for (uint32_t i = 0; i < n; i++) { t[i] = x[(uint64_t)xi_mirror((int64_t)(k * hop) + i - n / 2, (int64_t)len) * ch] * w[i]; u[i] = 0; } xq_fft(t, u, n, 0); memcpy(*re + k * bins, t, bins * 8); memcpy(*im + k * bins, u, bins * 8); }
    *pieces = m; return 0;
}
static int xo_join(XCtx *c, const double *re, const double *im, uint64_t m, uint32_t n, uint32_t hop, const double *w, uint64_t len, double *out, uint32_t ch) {      /* back: added up, each place divided by the windows that lay on it */
    const uint32_t bins = n / 2 + 1; const uint64_t all = m * hop + n; double *t = (double *)xm_get(c->mem, (uint64_t)n * 16), *u = t + n, *s = (double *)xm_get(c->mem, all * 16), *d = s + all; if (!t || !s) return x_big(c);
    memset(s, 0, (size_t)all * 16);
    for (uint64_t k = 0; k < m; k++) { for (uint32_t i = 0; i < n; i++) { const uint32_t j = i < bins ? i : n - i; t[i] = re[k * bins + j]; u[i] = i < bins ? im[k * bins + j] : -im[k * bins + j]; } xq_fft(t, u, n, 1); for (uint32_t i = 0; i < n; i++) { s[k * hop + i] += t[i] * w[i]; d[k * hop + i] += w[i] * w[i]; } }
    for (uint64_t i = 0; i < len; i++) { const uint64_t p = i + n / 2; out[i * ch] = p < all && d[p] > 1e-10 ? s[p] / d[p] : 0; }
    return 0;
}
/* longer or shorter, as high as before: the pieces are put together at other distances, the phases of every frequency go on */
static int xo_stretch(XCtx *c, const XSnd *s, double factor, XSnd *o) {
    const uint32_t n = s->rate > 0 && s->rate < 16000 ? 1024 : 2048, hop = n / 4, bins = n / 2 + 1; double *w, *re, *im, *a, *b; uint64_t m; const uint64_t len = (uint64_t)fmax(1, floor((double)s->n / factor + 0.5)), out = len / hop + 1;
    if (xg_wave(c, len, s->ch, s, o) || xo_window(c, NULL, n, &w)) return -1;
    if (out > XG_MOST / bins) return x_no(c, VU_E_LIMIT, "the sound would be too long");
    if (!(a = (double *)xm_get(c->mem, out * bins * 8)) || !(b = (double *)xm_get(c->mem, out * bins * 8))) return x_big(c);
    double *ph = (double *)xm_get(c->mem, (uint64_t)bins * 24), *mag = ph + bins, *go = mag + bins; if (!ph) return x_big(c);
    for (uint32_t q = 0; q < s->ch; q++) {
        if (xo_pieces(c, s->v + q, s->n, s->ch, n, hop, w, &m, &re, &im)) return -1;
        for (uint64_t k = 0; k < out; k++) {
            const double at = (double)k * factor; uint64_t i = (uint64_t)at; if (i >= m) i = m - 1; const uint64_t j = i + 1 < m ? i + 1 : i; const double f = at - floor(at);
            const double *r1 = re + i * bins, *i1 = im + i * bins, *r2 = re + j * bins, *i2 = im + j * bins;
            for (uint32_t z = 0; z < bins; z++) { mag[z] = hypot(r1[z], i1[z]) * (1 - f) + hypot(r2[z], i2[z]) * f; const double w0 = 2 * XH_PI * hop * z / n, d = atan2(i2[z], r2[z]) - atan2(i1[z], r1[z]) - w0; go[z] = w0 + d - 2 * XH_PI * nearbyint(d / (2 * XH_PI)); }
            /* the places around a peak belong to one tone: they keep the distances of their phases to it, else they would put each other out */
            for (uint32_t from = 0, top = 0; from < bins; from = top) {
                uint32_t p = from, next = bins;
                while (p + 1 < bins && mag[p + 1] > mag[p]) p++;      /* up to the peak, then down to the valley behind it */
                for (next = p; next + 1 < bins && mag[next + 1] <= mag[next]; next++) {}
                top = next + 1 < bins ? next : bins; if (top <= from) top = from + 1;
                const double turn = k ? ph[p] - atan2(i1[p], r1[p]) : 0;
                for (uint32_t z = from; z < top; z++) { const double t = atan2(i1[z], r1[z]) + turn; a[k * bins + z] = mag[z] * cos(t); b[k * bins + z] = mag[z] * sin(t); ph[z] = t + go[z]; }
            }
        }
        if (xo_join(c, a, b, out, n, hop, w, len, o->v + q, s->ch)) return -1;
    }
    return 0;
}
enum { XH_SAMPLES, XH_GAIN, XH_NORMAL, XH_RESAMPLE, XH_STRETCH, XH_PITCH, XH_DENOISE, XH_TRIM, XH_CONCAT, XH_MONO, XH_LOUDNESS, XH_PEAKS };
static int xo_change(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XSnd s, r, t; double v[2] = {0};
    const int need = how == XH_NORMAL || how == XH_RESAMPLE || how == XH_LOUDNESS || (how == XH_TRIM) || ((how == XH_SAMPLES) && n > 1);
    if (xg_sound(c, a, need, &s) || (how != XH_CONCAT && how != XH_DENOISE && xi_more(c, a, n, 1, v, 2))) return -1;
    switch (how) {
    case XH_SAMPLES: case XH_TRIM: {                                 /* from, to in seconds */
        double lo = 0, hi = (double)s.n; if (n > 1) lo = floor(xl_cut(v[0] * s.rate)); if (n > 2 && a[2].t != XV_NULL) hi = floor(xl_cut(v[1] * s.rate));
        if (lo < 0) lo = 0;
        if (hi > (double)s.n) hi = (double)s.n;
        if (!(lo < hi)) return x_no(c, VU_E_DATA, "nothing of the sound lies there: it is %g seconds long", s.rate > 0 ? (double)s.n / s.rate : 0);
        s.v += (uint64_t)lo * s.ch; s.n = (uint64_t)(hi - lo); if (how == XH_SAMPLES) { s.file = 0; s.flat = s.ch == 1; }
        return xg_play(c, &s, o);
    }
    case XH_GAIN: { const double g = pow(10, v[0] / 20); for (uint64_t k = 0; k < s.n * s.ch; k++) s.v[k] *= g; return xg_play(c, &s, o); }
    case XH_LOUDNESS: { double l; if (xo_loud(c, &s, &l)) return -1; if (isnan(l)) { *o = xv_null(); return 0; } return xl_give(c, l, o); }
    case XH_NORMAL: { double l, g, top = 0; if (n < 2) v[0] = -14; if (xo_loud(c, &s, &l)) return -1; if (isnan(l)) return xg_play(c, &s, o); g = pow(10, (v[0] - l) / 20); for (uint64_t k = 0; k < s.n * s.ch; k++) top = fmax(top, fabs(s.v[k])); if (top * g > 1) g = 1 / top; for (uint64_t k = 0; k < s.n * s.ch; k++) s.v[k] *= g; return xg_play(c, &s, o); }      /* never louder than a file can hold */
    case XH_RESAMPLE: if (!(v[0] >= 1 && v[0] <= 10000000)) return x_no(c, VU_E_DATA, "a rate from 1 to 10000000 was expected"); if (v[0] == s.rate) return xg_play(c, &s, o); if (xo_rate(c, &s, trunc(v[0]), &r)) return -1; return xg_play(c, &r, o);
    case XH_STRETCH: if (!(v[0] >= 0.05 && v[0] <= 20)) return x_no(c, VU_E_DATA, "a factor from 0.05 to 20 was expected: 2 is twice as fast"); if (xo_stretch(c, &s, v[0], &r)) return -1; return xg_play(c, &r, o);
    case XH_PITCH: {
        if (!(fabs(v[0]) <= 48)) return x_no(c, VU_E_DATA, "at most 48 semitones up or down");
        const double by = pow(2, v[0] / 12), rate = s.rate > 0 ? s.rate : 44100, had = s.rate; if (xo_stretch(c, &s, 1 / by, &r)) return -1;
        r.rate = rate * by; if (xo_rate(c, &r, rate, &t)) return -1;
        t.rate = had; if (t.n > s.n) t.n = s.n;
        return xg_play(c, &t, o);
    }
    case XH_CONCAT: {
        uint64_t all = s.n, at = 0; XSnd *q = (XSnd *)xm_get(c->mem, n * sizeof *q); if (!q) return x_big(c); q[0] = s;
        for (uint32_t k = 1; k < n; k++) { if (xg_sound(c, &a[k], 0, &q[k])) return -1; if (q[k].ch != s.ch || q[k].rate != s.rate) return x_no(c, VU_E_DATA, "the sounds have different rates or channels"); all += q[k].n; }
        if (xg_wave(c, all, s.ch, &s, &r)) return -1;
        for (uint32_t k = 0; k < n; k++) { memcpy(r.v + at, q[k].v, (size_t)(q[k].n * s.ch) * 8); at += q[k].n * s.ch; } return xg_play(c, &r, o);
    }
    case XH_MONO: if (xg_wave(c, s.n, 1, &s, &r)) return -1; r.flat = 1; for (uint64_t k = 0; k < s.n; k++) { for (uint32_t q = 0; q < s.ch; q++) r.v[k] += s.v[k * s.ch + q]; r.v[k] /= s.ch; } return xg_play(c, &r, o);
    case XH_PEAKS: {                                                 /* for drawing: [lowest, highest] of so many parts (200), over all channels */
        XTen p; uint64_t m = n > 1 ? (uint64_t)fmax(1, fmin(v[0], 1e6)) : 200; if (m > s.n) m = s.n; if (xq_mat(c, (uint32_t)m, 2, &p)) return -1;
        for (uint64_t k = 0; k < m; k++) { const uint64_t x = (uint64_t)((unsigned __int128)s.n * k / m) * s.ch, y = (uint64_t)((unsigned __int128)s.n * (k + 1) / m) * s.ch; double lo = s.v[x], hi = lo; for (uint64_t i = x; i < y; i++) { if (s.v[i] < lo) lo = s.v[i]; if (s.v[i] > hi) hi = s.v[i]; } p.v[2 * k] = nearbyint(lo * 1e5) / 1e5; p.v[2 * k + 1] = nearbyint(hi * 1e5) / 1e5; }
        return xq_out(c, &p, o);
    }
    default: {                                                       /* what is as strong as the noise goes: the noise is a sound of its own, or the quietest tenth of this one */
        const uint32_t N = 1024, hop = 256, bins = N / 2 + 1; double *w, *re, *im, *nr, *ni, *level = (double *)xm_get(c->mem, (uint64_t)bins * 8); uint64_t m, z; XSnd p = s;
        if (!level) return x_big(c);
        if (n > 1 && xg_sound(c, &a[1], 0, &p)) return -1;
        if (xo_window(c, NULL, N, &w) || xg_wave(c, s.n, s.ch, &s, &r)) return -1;
        for (uint32_t q = 0; q < s.ch; q++) {
            if (xo_pieces(c, s.v + q, s.n, s.ch, N, hop, w, &m, &re, &im) || xo_pieces(c, p.v + (q < p.ch ? q : 0), p.n, p.ch, N, hop, w, &z, &nr, &ni)) return -1;
            double *e = (double *)xm_get(c->mem, z * 16), edge = INFINITY; if (!e) return x_big(c);
            for (uint64_t k = 0; k < z; k++) { double x = 0; for (uint32_t i = 0; i < bins; i++) x += nr[k * bins + i] * nr[k * bins + i] + ni[k * bins + i] * ni[k * bins + i]; e[k] = e[z + k] = x; }
            if (n < 2) { qsort(e + z, (size_t)z, 8, xs_up); edge = e[z + z / 10]; }
            for (uint32_t i = 0; i < bins; i++) { double x = 0; uint64_t many = 0; for (uint64_t k = 0; k < z; k++) if (e[k] <= edge) { x += nr[k * bins + i] * nr[k * bins + i] + ni[k * bins + i] * ni[k * bins + i]; many++; } level[i] = many ? x / (double)many : 0; }
            for (uint64_t k = 0; k < m; k++) for (uint32_t i = 0; i < bins; i++) { double *x = &re[k * bins + i], *y = &im[k * bins + i]; const double pw = *x * *x + *y * *y, g = pw > 0 ? fmax(0.05, 1 - 2 * level[i] / pw) : 0; *x *= g; *y *= g; }
            if (xo_join(c, re, im, m, N, hop, w, s.n, r.v + q, s.ch)) return -1;
        }
        return xg_play(c, &r, o);
    }
    }
}
static double xo_mel(double hz) { return hz < 1000 ? hz * 3 / 200 : 15 + log(hz / 1000) * 27 / log(6.4); }      /* as Slaney has it: a line to 1000 hertz, then a logarithm */
static double xo_hz(double mel) { return mel < 15 ? mel * 200 / 3 : 1000 * exp((mel - 15) * log(6.4) / 27); }
enum { XH_STFT, XH_ISTFT, XH_SPEC, XH_MELS, XH_MFCC };
static int xo_spectra(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* the channels are added up. Lines: pieces, columns: frequencies */
    int64_t N = 2048, hop = 0, k = how == XH_MFCC ? 13 : 128; double *w, *re, *im; uint64_t m; XSnd s; XTen t, u;
    if (how == XH_ISTFT) {                                           /* the result of STFT, its step [, window [, length]] */
        if (xq_in(c, a, &t) || xq_int(c, &a[1], 1, 1 << 20, &hop)) return -1;
        if (t.nd != 2 || !t.im || t.shape[1] < 2) return x_no(c, VU_E_DATA, "a result of STFT was expected");
        N = 2 * ((int64_t)t.shape[1] - 1); if (hop > N) return x_no(c, VU_E_DATA, "the step is longer than the pieces");
        int64_t len = ((int64_t)t.shape[0] - 1) * hop; if (n > 3 && xq_int(c, &a[3], 1, len + hop - 1, &len)) return -1;
        if (len < 1) len = hop;
        if (xo_window(c, n > 2 && a[2].t != XV_NULL ? &a[2] : NULL, (uint32_t)N, &w) || xq_line(c, (uint64_t)len, 0, &u) || xo_join(c, t.v, t.im, t.shape[0], (uint32_t)N, (uint32_t)hop, w, (uint64_t)len, u.v, 1)) return -1;
        xq_calm(&u); return xq_out(c, &u, o);
    }
    if (xg_sound(c, a, how >= XH_MELS, &s)) return -1;
    if (s.ch > 1) { XSnd r; if (xg_wave(c, s.n, 1, &s, &r)) return -1; for (uint64_t i = 0; i < s.n; i++) { for (uint32_t q = 0; q < s.ch; q++) r.v[i] += s.v[i * s.ch + q]; r.v[i] /= s.ch; } s = r; }
    uint32_t at = 1; if (how >= XH_MELS && n > at && a[at].t != XV_NULL && xq_int(c, &a[at], 1, 1024, &k)) return -1;
    if (how >= XH_MELS) at++;
    if (n > at && a[at].t != XV_NULL && xq_int(c, &a[at], 2, 1 << 20, &N)) return -1;
    at++; hop = N / 4 ? N / 4 : 1; if (n > at && a[at].t != XV_NULL && xq_int(c, &a[at], 1, 1 << 20, &hop)) return -1;
    at++; if (N & 1) return x_no(c, VU_E_DATA, "the length of the pieces is an even number");
    const uint32_t bins = (uint32_t)N / 2 + 1; if (xo_window(c, n > at && a[at].t != XV_NULL ? &a[at] : NULL, (uint32_t)N, &w) || xo_pieces(c, s.v, s.n, 1, (uint32_t)N, (uint32_t)hop, w, &m, &re, &im) || xq_mat(c, (uint32_t)m, bins, &t)) return -1;
    if (how == XH_STFT) { t.v = re; t.im = im; xq_calm(&t); return xq_out(c, &t, o); }
    if (how == XH_SPEC) { for (uint64_t i = 0; i < t.n; i++) t.v[i] = hypot(re[i], im[i]); xq_calm(&t); return xq_out(c, &t, o); }
    const uint32_t mels = how == XH_MFCC ? k > 128 ? (uint32_t)k : 128 : (uint32_t)k; if (xq_mat(c, (uint32_t)m, mels, &u)) return -1;
    const double top = xo_mel(s.rate / 2);
    for (uint32_t q = 0; q < mels; q++) {                            /* triangles that overlap, each with the same area */
        const double lo = xo_hz(top * q / (mels + 1)), mid = xo_hz(top * (q + 1) / (mels + 1)), hi = xo_hz(top * (q + 2) / (mels + 1));
        for (uint32_t z = 0; z < bins; z++) { const double f = z * s.rate / (double)N, g = fmin((f - lo) / (mid - lo), (hi - f) / (hi - mid)); if (g <= 0) continue; for (uint64_t i = 0; i < m; i++) { const double x = re[i * bins + z], y = im[i * bins + z]; u.v[i * mels + q] += g * 2 / (hi - lo) * (x * x + y * y); } }
    }
    if (how == XH_MELS) return xq_out(c, &u, o);
    double most = -INFINITY; for (uint64_t i = 0; i < u.n; i++) { u.v[i] = 10 * log10(fmax(u.v[i], 1e-10)); most = fmax(most, u.v[i]); }
    if (xq_mat(c, (uint32_t)m, (uint32_t)k, &t)) return -1;
    for (uint64_t i = 0; i < m; i++) for (uint32_t q = 0; q < (uint32_t)k; q++) { double x = 0; for (uint32_t z = 0; z < mels; z++) x += fmax(u.v[i * mels + z], most - 80) * cos(XH_PI * q * (2 * z + 1) / (2.0 * mels)); t.v[i * (uint64_t)k + q] = x * sqrt((q ? 2.0 : 1.0) / mels); }
    return xq_out(c, &t, o);
}

#define X_SOUND_FNS \
    {"audio", 2, 2, 0, 0, xo_make}, {"audio_lowpass", 2, 3, 0, XH_LOW, xo_filter}, {"audio_highpass", 2, 3, 0, XH_HIGH, xo_filter}, {"audio_bandpass", 3, 4, 0, XH_BAND, xo_filter}, {"audio_notch", 2, 3, 0, XH_NOTCH, xo_filter}, {"audio_eq", 2, 2, 0, XH_EQ, xo_filter}, \
    {"audio_samples", 1, 3, 1, XH_SAMPLES, xo_change}, {"audio_gain", 2, 2, 0, XH_GAIN, xo_change}, {"audio_normalize", 1, 2, 0, XH_NORMAL, xo_change}, {"audio_loudness", 1, 1, 0, XH_LOUDNESS, xo_change}, {"audio_resample", 2, 2, 0, XH_RESAMPLE, xo_change}, {"audio_time_stretch", 2, 2, 0, XH_STRETCH, xo_change}, \
    {"audio_pitch_shift", 2, 2, 0, XH_PITCH, xo_change}, {"audio_denoise", 1, 2, 0, XH_DENOISE, xo_change}, {"audio_trim", 2, 3, 0, XH_TRIM, xo_change}, {"audio_concat", 1, -1, 0, XH_CONCAT, xo_change}, {"audio_mono", 1, 1, 0, XH_MONO, xo_change}, {"audio_peaks", 1, 2, 0, XH_PEAKS, xo_change}, \
    {"audio_stft", 1, 4, 1, XH_STFT, xo_spectra}, {"audio_istft", 2, 4, 1, XH_ISTFT, xo_spectra}, {"audio_spectrogram", 1, 4, 1, XH_SPEC, xo_spectra}, {"audio_mel_spectrogram", 1, 4, 1, XH_MELS, xo_spectra}, {"audio_mfcc", 1, 4, 1, XH_MFCC, xo_spectra},
#endif
