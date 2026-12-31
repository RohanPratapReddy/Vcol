/* stages.c: a sound as it is after its changes, computed only for the moments that somebody asks for. Part of ../media.c. As with pictures (../images/stages.c), a change is one more stage and nothing is computed when it is made;
 * only `level` and `speed` listen to the whole sound once, to find how loud it is and where its waves fit together. */
enum { MDS_KEEP = 1, MDS_CUT, MDS_FADE, MDS_GAIN, MDS_MONO, MDS_BACK, MDS_RATE, MDS_SPEED, MDS_FIT };
typedef struct { int op; uint64_t n, a, b; uint32_t ch; double rate, by; int64_t *at; } MdsStage;      /* n ch rate: of what comes out. a, b: moments. at: for every hop of MDS_SPEED, where its window begins in what goes in */
typedef struct { const MdsPcm *pcm; const uint8_t *base; const MdsStage *s; uint32_t n; } MdsView;
enum { MDS_PIECE = 16384, MDS_WIN = 2048, MDS_HOP = 1024, MDS_SEEK = 512, MDS_TAPS = 24 };

static void mds_shape(const MdsView *v, uint32_t k, uint64_t *n, uint32_t *ch, double *rate) { *n = k ? v->s[k - 1].n : v->pcm->n; *ch = k ? v->s[k - 1].ch : v->pcm->ch; *rate = k ? v->s[k - 1].rate : v->pcm->rate; }
static int mds_read(const MdsView *v, uint32_t k, uint64_t at, uint64_t m, float *o);
/* the same where moments before the beginning and behind the end are asked for: silence */
static int mds_wide(const MdsView *v, uint32_t k, int64_t at, uint64_t m, float *o) {
    uint64_t n; uint32_t ch; double rate; mds_shape(v, k, &n, &ch, &rate); memset(o, 0, (size_t)m * ch * sizeof *o); const int64_t lo = at < 0 ? 0 : at, hi = at + (int64_t)m > (int64_t)n ? (int64_t)n : at + (int64_t)m; return lo >= hi ? 0 : mds_read(v, k, (uint64_t)lo, (uint64_t)(hi - lo), o + (size_t)(lo - at) * ch);
}
/* another rate: each new moment is a weighted sum of old ones, a sinc under a cosine window; when there are fewer of them, what is too high for them goes. The weights are kept for some places between two old moments; for
 * the others the sums of the two nearest places are mixed */
static int mds_rated(const MdsView *v, uint32_t k, const MdsStage *s, uint64_t at, uint64_t m, float *o) {
    const double step = s->by, wide = step > 1 ? step : 1, cut = 1 / wide; const uint32_t ch = s->ch; if (step > 4096) return -1;
    const uint32_t taps = (uint32_t)ceil(MDS_TAPS * wide), many = 2 * taps, fine = (uint32_t)ceil(512 * cut); float *f = (float *)malloc((size_t)(fine + 1) * many * sizeof *f); if (!f) return -1;
    for (uint32_t p = 0; p <= fine; p++) for (uint32_t i = 0; i < many; i++) { const double t = fabs((double)p / fine - ((double)i - taps + 1)) * cut; f[(size_t)p * many + i] = (float)(cut * (t < 1e-9 ? 1 : t >= MDS_TAPS ? 0 : sin(XK_PI * t) / (XK_PI * t) * (0.5 + 0.5 * cos(XK_PI * t / MDS_TAPS)))); }
    int rc = 0; const uint64_t each = (uint64_t)(65536 / wide) + 1;
    for (uint64_t from = 0; from < m && !rc; from += each) {
        const uint64_t now = m - from < each ? m - from : each; const int64_t lo = (int64_t)floor((double)(at + from) * step) - taps, hi = (int64_t)ceil((double)(at + from + now) * step) + taps + 1; const size_t len = (size_t)(hi - lo);
        float *in = (float *)malloc(len * ch * 2 * sizeof *in), *one = in ? in + len * ch : NULL; if (!in || mds_wide(v, k, lo, (uint64_t)len, in)) { free(in); rc = -1; break; }
        for (uint32_t c = 0; c < ch; c++) for (size_t i = 0; i < len; i++) one[c * len + i] = in[i * ch + c];
        for (uint64_t i = 0; i < now; i++) {
            const double x = (double)(at + from + i) * step, low = floor(x), t = (x - low) * fine; uint32_t p = (uint32_t)t; if (p >= fine) p = fine - 1; const float r = (float)(t - p), *w = f + (size_t)p * many; const size_t first = (size_t)((int64_t)low - taps + 1 - lo);
            for (uint32_t c = 0; c < ch; c++) { float two[2]; vk()->dot2(two, one + c * len + first, w, w + many, many); o[(from + i) * ch + c] = two[0] + (two[1] - two[0]) * r; }
        }
        free(in);
    }
    free(f); return rc;
}
/* faster or slower at the same pitch: windows of what goes in, put half over each other at the new distance; `at` says where each begins */
static double mds_window(uint32_t i) { const double s = sin(XK_PI * (i + 0.5) / MDS_WIN); return s * s; }
static int mds_sped(const MdsView *v, uint32_t k, const MdsStage *s, uint64_t at, uint64_t m, float *o) {
    const uint32_t ch = s->ch; const uint64_t hops = s->n / MDS_HOP + 2; float *w = (float *)malloc((size_t)MDS_WIN * ch * sizeof *w); if (!w) return -1;
    memset(o, 0, (size_t)m * ch * sizeof *o); int rc = 0;
    for (uint64_t h = at / MDS_HOP; h < hops && h * MDS_HOP < at + m + MDS_HOP && !rc; h++) {      /* window h lies from (h - 1) hops to (h + 1) hops */
        if ((rc = mds_wide(v, k, s->at[h], MDS_WIN, w))) break;
        const int64_t to = ((int64_t)h - 1) * MDS_HOP - (int64_t)at; for (uint32_t i = 0; i < MDS_WIN; i++) { const int64_t x = to + i; if (x < 0 || x >= (int64_t)m) continue; const float g = (float)mds_window(i); for (uint32_t c = 0; c < ch; c++) o[(size_t)x * ch + c] += g * w[(size_t)i * ch + c]; }
    }
    free(w); return rc;
}
static int mds_read(const MdsView *v, uint32_t k, uint64_t at, uint64_t m, float *o) {      /* at .. at + m lie in it. -1: no memory */
    if (!k) { mds_raw(v->pcm, v->base, at, m, o); return 0; }
    const MdsStage *s = &v->s[k - 1]; uint64_t n; uint32_t ch; double rate; mds_shape(v, k - 1, &n, &ch, &rate);
    switch (s->op) {
    case MDS_KEEP: return mds_read(v, k - 1, at + s->a, m, o);
    case MDS_CUT: { const uint64_t one = at < s->a ? s->a - at < m ? s->a - at : m : 0; if (one && mds_read(v, k - 1, at, one, o)) return -1; return one == m ? 0 : mds_read(v, k - 1, at + one + s->b - s->a, m - one, o + (size_t)one * ch); }
    case MDS_FIT: return mds_wide(v, k - 1, (int64_t)at, m, o);      /* as long as the film: silence behind its end */
    case MDS_RATE: return mds_rated(v, k - 1, s, at, m, o);
    case MDS_SPEED: return mds_sped(v, k - 1, s, at, m, o);
    case MDS_BACK:
        if (mds_read(v, k - 1, n - at - m, m, o)) return -1;
        for (uint64_t i = 0; i < m / 2; i++) for (uint32_t c = 0; c < ch; c++) { const float t = o[i * ch + c]; o[i * ch + c] = o[(m - 1 - i) * ch + c]; o[(m - 1 - i) * ch + c] = t; }
        return 0;
    case MDS_MONO: {
        float *in = (float *)malloc((size_t)m * ch * sizeof *in); if (!in || mds_read(v, k - 1, at, m, in)) { free(in); return -1; }
        for (uint64_t i = 0; i < m; i++) { double t = 0; for (uint32_t c = 0; c < ch; c++) t += in[i * ch + c]; o[i] = (float)(t / ch); }
        free(in); return 0;
    }
    default: break;
    }
    if (mds_read(v, k - 1, at, m, o)) return -1;
    for (uint64_t i = 0; i < m; i++) { double g = s->by; if (s->op == MDS_FADE) { const uint64_t x = at + i; g = 1; if (x < s->a) g = (double)x / (double)s->a; if (n - x <= s->b) g *= (double)(n - 1 - x) / (double)s->b; } for (uint32_t c = 0; c < ch; c++) o[i * ch + c] = (float)(o[i * ch + c] * g); }
    return 0;
}

/* how loud the whole is, as xo_loud in db/exec/sounds.c measures it (ITU-R BS.1770), without holding it. top: the loudest sample. NAN: silence */
static int mds_loud(const MdsView *v, uint32_t k, double *lufs, double *top) {
    uint64_t n; uint32_t ch; double r; mds_shape(v, k, &n, &ch, &r); const uint32_t hop = (uint32_t)(0.1 * r + 0.5) ? (uint32_t)(0.1 * r + 0.5) : 1; *top = 0; *lufs = NAN;
    const double k1 = tan(XK_PI * 1681.974450955533 / r), vh = pow(10, 3.999843853973347 / 20), vb = pow(vh, 0.4996667741545416), q1 = 0.7071752369554196, d = 1 + k1 / q1 + k1 * k1, k2 = tan(XK_PI * 38.13547087602444 / r), q2 = 0.5003270373238773, e = 1 + k2 / q2 + k2 * k2;
    const XoStep f[2] = {xo_step(vh + vb * k1 / q1 + k1 * k1, 2 * (k1 * k1 - vh), vh - vb * k1 / q1 + k1 * k1, d, 2 * (k1 * k1 - 1), 1 - k1 / q1 + k1 * k1), {1, -2, 1, 2 * (k2 * k2 - 1) / e, (1 - k2 / q2 + k2 * k2) / e}};
    const uint64_t hops = n / hop + 1; double *z = (double *)calloc((size_t)hops, sizeof *z), st[64][4]; float *b = (float *)malloc((size_t)MDS_PIECE * ch * sizeof *b); if (!z || !b) { free(z); free(b); return -1; }
    memset(st, 0, sizeof st);
    for (uint64_t at = 0; at < n; at += MDS_PIECE) {
        const uint64_t m = n - at < MDS_PIECE ? n - at : MDS_PIECE; if (mds_read(v, k, at, m, b)) { free(z); free(b); return -1; }
        for (uint64_t i = 0; i < m; i++) for (uint32_t c = 0; c < ch; c++) {
            double x = b[i * ch + c]; const double w = ch >= 5 && c + 2 >= ch ? 1.41 : ch == 6 && c == 3 ? 0 : 1; *top = fmax(*top, fabs(x));
            for (int q = 0; q < 2; q++) { double *y = &st[c][2 * q]; const double out = f[q].b0 * x + y[0]; y[0] = f[q].b1 * x - f[q].a1 * out + y[1]; y[1] = f[q].b2 * x - f[q].a2 * out; x = out; }
            z[(at + i) / hop] += w * x * x;
        }
    }
    double gate = pow(10, (-70 + 0.691) / 10); const uint64_t full = hops > 4 ? hops - 4 : 1; const double len = hops > 4 ? 4.0 * hop : (double)n;      /* pieces of 0.4 s, one every 0.1 s */
    for (int turn = 0; turn < 2; turn++) { double sum = 0; uint64_t have = 0; for (uint64_t i = 0; i < full; i++) { double p = 0; for (uint64_t q = 0; q < 4 && i + q < hops; q++) p += z[i + q]; p /= len; if (p > gate) { sum += p; have++; } } if (!have) { *lufs = NAN; break; } *lufs = -0.691 + 10 * log10(sum / (double)have); gate = fmax(gate, sum / (double)have * 0.1); }
    free(z); free(b); return 0;
}
/* where the windows of MDS_SPEED begin: near the place that the speed says, there where the wave goes on best from the window before */
static int mds_tempo(const MdsView *v, uint32_t k, MdsStage *s) {
    enum { SPAN = 2 * MDS_SEEK + MDS_HOP }; uint64_t n; uint32_t ch; double rate; mds_shape(v, k, &n, &ch, &rate); const uint64_t hops = s->n / MDS_HOP + 2; int rc = 0;
    int64_t *at = (int64_t *)malloc((size_t)hops * sizeof *at); float *a = (float *)malloc((size_t)MDS_HOP * ch * sizeof *a), *b = (float *)malloc((size_t)SPAN * ch * sizeof *b); double *x = (double *)malloc(MDS_HOP * sizeof *x), *y = (double *)malloc(SPAN * sizeof *y); if (!at || !a || !b || !x || !y) rc = -1;
    for (uint64_t h = 0; h < hops && !rc; h++) {
        const int64_t want = (int64_t)(((double)h - 1) * MDS_HOP * s->by); at[h] = want; if (!h || s->by == 1) continue;
        if (mds_wide(v, k, at[h - 1] + MDS_HOP, MDS_HOP, a) || mds_wide(v, k, want - MDS_SEEK, SPAN, b)) { rc = -1; break; }
        for (uint32_t i = 0; i < MDS_HOP; i++) { x[i] = 0; for (uint32_t c = 0; c < ch; c++) x[i] += a[(size_t)i * ch + c]; }
        for (uint32_t i = 0; i < SPAN; i++) { y[i] = 0; for (uint32_t c = 0; c < ch; c++) y[i] += b[(size_t)i * ch + c]; }
        double best = -INFINITY; int32_t by = 0;
        for (int turn = 0; turn < 2; turn++) {                        /* first roughly, then around the best one */
            const int32_t mid = by, lo = turn ? mid - 7 : -MDS_SEEK, hi = turn ? mid + 7 : MDS_SEEK, step = turn ? 1 : 8, skip = turn ? 1 : 4; if (turn) best = -INFINITY;
            for (int32_t o = lo; o <= hi; o += step) { if (o < -MDS_SEEK || o > MDS_SEEK) continue; const double *p = y + MDS_SEEK + o; double sum = 0, pow2 = 1e-9; for (int32_t i = 0; i < MDS_HOP; i += skip) { sum += x[i] * p[i]; pow2 += p[i] * p[i]; } const double q = sum / sqrt(pow2) - 1e-9 * abs(o); if (q > best) { best = q; by = o; } }
        }
        at[h] = want + by;
    }
    free(a); free(b); free(x); free(y); if (rc) free(at); else s->at = at;
    return rc;
}

/* a stage from what was asked, for what comes out of the first k. a: the values in the order of mds_jobs */
static int mds_moment(double s, double rate, uint64_t n, uint64_t *o) { const double x = s * rate + 0.5; if (!(x >= 0)) return -1; *o = x >= (double)n ? n : (uint64_t)x; return 0; }
static int mds_stage(LpOpt *q, const char *what, const XVal *a, const MdsView *v, uint32_t k, MdsStage *s) {
    char *err = q->err; const size_t errlen = q->errlen; uint64_t n; uint32_t ch; double rate; mds_shape(v, k, &n, &ch, &rate); memset(s, 0, sizeof *s); s->n = n; s->ch = ch; s->rate = rate; s->by = 1; const double x = mdi_n(&a[0]), y = mdi_n(&a[1]); const int second = a[1].t != XV_NULL;
    if (!strcmp(what, "keep") || !strcmp(what, "cut")) {
        if (mds_moment(x, rate, n, &s->a) || (second && mds_moment(y, rate, n, &s->b)) || (second && !(y > x))) return vu_fail(err, errlen, VU_E_ARG, "'from' and 'to' are seconds, and 'to' lies behind 'from'");
        if (!second) s->b = n;
        s->op = what[0] == 'k' ? MDS_KEEP : MDS_CUT; s->n = s->op == MDS_KEEP ? s->b - s->a : n - (s->b - s->a); if (!s->n) return vu_fail(err, errlen, VU_E_ARG, "nothing of the sound would be left; it is %.3f seconds long", (double)n / rate);
    } else if (!strcmp(what, "fade")) { s->op = MDS_FADE; if (mds_moment(x, rate, n, &s->a) || mds_moment(y, rate, n, &s->b)) return vu_fail(err, errlen, VU_E_ARG, "'in' and 'out' are seconds"); }
    else if (!strcmp(what, "gain")) { if (!(fabs(x) <= 120)) return lp_bad(q, "by", "-120 to 120 decibel"); s->op = MDS_GAIN; s->by = pow(10, x / 20); }
    else if (!strcmp(what, "level")) {
        double l, top; const double to = a[0].t == XV_NULL ? -14 : x; if (!(to >= -70 && to <= 0)) return lp_bad(q, "to", "-70 to 0 LUFS");
        if (mds_loud(v, k, &l, &top)) return vu_fail(err, errlen, VU_E_LIMIT, "out of memory");
        s->op = MDS_GAIN; if (!isnan(l)) { s->by = pow(10, (to - l) / 20); if (top > 0 && s->by * top > 0.999) s->by = 0.999 / top; }      /* never so loud that it is cut off */
    } else if (!strcmp(what, "mono")) { s->op = MDS_MONO; s->ch = 1; }
    else if (!strcmp(what, "backwards")) s->op = MDS_BACK;
    else if (!strcmp(what, "rate")) { if (!(x >= 1000 && x <= 768000 && x == trunc(x))) return lp_bad(q, "to", "1000 to 768000 samples in a second"); s->op = MDS_RATE; s->by = rate / x; s->rate = x; s->n = (uint64_t)((double)n / s->by + 0.5); if (!s->n) s->n = 1; }
    else if (!strcmp(what, "speed")) { if (!(x >= 0.1 && x <= 10)) return lp_bad(q, "by", "0.1 to 10"); s->op = MDS_SPEED; s->by = x; s->n = (uint64_t)((double)n / x + 0.5); if (!s->n) s->n = 1; if (mds_tempo(v, k, s)) return vu_fail(err, errlen, VU_E_LIMIT, "out of memory"); }
    else return vu_fail(err, errlen, VU_E_ARG, "'%s' is no change of a sound", what);
    return VU_OK;
}
