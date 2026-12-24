/* write/lossy.c: codecs with a quality limit (SPEC 19.9). Part of vcol.c, which includes it. */

/* The codecs of a version 5 file that may lose (SPEC.md 19.9): a column with a quality limit may be stored by
 *   GSRVQ  the tensor codec, one codebook for all chunks of one shape, or one per chunk
 *   WAVE   DCT of pictures and frames, MDCT of sound, with one table of steps for the column
 *   ATOMS  rows as sums of a few atoms of a learned table
 *   rounded  floats rounded to the widest decimal step that keeps the limit
 * Every chunk is decoded again and checked against the limit (mean squared error <= target^2); loss is taken only where it saves bytes.
 * The linear algebra here is plain C: the results are close to, not the same bits as, the numpy version this replaces. */

static inline uint64_t loss_row_items(const W5Col *c) { uint64_t p = 1; for (uint32_t k = 0; k < c->ndims; k++) p *= c->dims[k]; return p; }
static inline W5A rows_at(const W5Col *c, W5A d, W5Cut q) { uint64_t r = loss_row_items(c); return w5a(d.p + q.a * r * d.w, (q.b - q.a) * r, d.w, d.k); }
static inline double fval(W5A x, uint64_t k) { return x.k == 'f' ? w5a_f(x, k) : x.k == 'i' ? (double)w5a_i(x, k) : (double)w5a_u(x, k); }

/* floats of the column's type from whole numbers / 10^k */
static inline void put_scaled(W5A y, uint64_t k, double ints, int digits) {
    double v = ints / pow(10.0, digits) + 0.0;
    if (y.w == 8) memcpy(y.p + 8 * k, &v, 8);
    else if (y.w == 4) { float f = (float)v + 0.0f; memcpy(y.p + 4 * k, &f, 4); }
    else { _Float16 h = (_Float16)v; h = h + (_Float16)0; memcpy(y.p + 2 * k, &h, 2); }
}

static inline int within(W5A x, W5A y, const W5Col *c) {
    if (x.n != y.n) return 0;
    double *d = (double *)w5_alloc(x.n * 8 + 8);
    for (uint64_t k = 0; k < x.n; k++) { double t = fval(x, k) - fval(y, k); if (!isfinite(t)) { free(d); return 0; } d[k] = t * t; }
    double m = x.n ? w5_np_sum(d, x.n) / (double)x.n : 0.0;
    free(d);
    return m <= c->target * c->target;
}

/* a list of numbers inside a lossy program: the cheapest of the three best plans -> register */
static inline uint32_t numbers(W5Enc *e, W5Asm *s, W5A x, double share, int depth) {
    const W5Opt *o = &e->opt;
    uint64_t n = o->sample / x.w; if (n < 1) n = 1; if (n > x.n) n = x.n;
    W5Search *se = w5_search(&e->plans, o, NULL, share, 0);
    W5Way ways[40];
    int nw = w5_all(se, w5a(x.p, n, x.w, x.k), depth, 1, 1, ways, 40);
    w5_search_free(se);
    const W5Plan *best = NULL; double bc = 0;
    for (int t = 0; t < nw && t < 3; t++) {
        W5Asm *a = w5asm_new(o, share);
        W5Env env = {o, &e->plans, NULL, 0, 0};
        if (w5_build(a, ways[t].plan, x, &env, 1) >= 0 && (!best || w5cost(a) < bc)) { best = ways[t].plan; bc = w5cost(a); }
        w5asm_free(a);
    }
    W5Env env = {o, &e->plans, NULL, 0, 0};
    int64_t r = best ? w5_build(s, best, x, &env, 1) : -1;
    if (r < 0) r = w5load(s, x.p, w5a_bytes(x));
    return (uint32_t)r;
}

/* ================================================================================================ small linear algebra */

/* A x = b for a small k x k system, Gauss with row pivots; a and b are overwritten */
static inline void solve_small(double *a, double *b, int k) {
    for (int c = 0; c < k; c++) {
        int p = c;
        for (int r = c + 1; r < k; r++) if (fabs(a[r * k + c]) > fabs(a[p * k + c])) p = r;
        if (p != c) { for (int j = 0; j < k; j++) { double t = a[c * k + j]; a[c * k + j] = a[p * k + j]; a[p * k + j] = t; } double t = b[c]; b[c] = b[p]; b[p] = t; }
        double d = a[c * k + c];
        if (d == 0) d = 1e-300;
        for (int r = c + 1; r < k; r++) {
            double f = a[r * k + c] / d;
            for (int j = c; j < k; j++) a[r * k + j] -= f * a[c * k + j];
            b[r] -= f * b[c];
        }
    }
    for (int c = k - 1; c >= 0; c--) {
        double s = b[c];
        for (int j = c + 1; j < k; j++) s -= a[c * k + j] * b[j];
        double d = a[c * k + c];
        b[c] = s / (d == 0 ? 1e-300 : d);
    }
}
/* A X = B for symmetric positive A (n x n) and m right sides (B n x m, row-major), Cholesky; B becomes X. 0: A is not positive */
static inline int cholesky_solve(double *a, double *b, int n, uint64_t m) {
    for (int j = 0; j < n; j++) {
        double s = a[j * n + j];
        for (int k = 0; k < j; k++) s -= a[j * n + k] * a[j * n + k];
        if (!(s > 0)) return 0;
        a[j * n + j] = sqrt(s);
        for (int i = j + 1; i < n; i++) {
            double t = a[i * n + j];
            for (int k = 0; k < j; k++) t -= a[i * n + k] * a[j * n + k];
            a[i * n + j] = t / a[j * n + j];
        }
    }
    for (uint64_t c = 0; c < m; c++) {
        for (int i = 0; i < n; i++) { double t = b[i * m + c]; for (int k = 0; k < i; k++) t -= a[i * n + k] * b[k * m + c]; b[i * m + c] = t / a[i * n + i]; }
        for (int i = n - 1; i >= 0; i--) { double t = b[i * m + c]; for (int k = i + 1; k < n; k++) t -= a[k * n + i] * b[k * m + c]; b[i * m + c] = t / a[i * n + i]; }
    }
    return 1;
}
/* eigenvectors of a symmetric n x n matrix by Jacobi rotations, largest eigenvalue first: vec column j (vec[i*n+j]) for val[j] */
static inline void eigen(double *a, int n, double *val, double *vec) {
    for (int i = 0; i < n; i++) for (int j = 0; j < n; j++) vec[i * n + j] = i == j;
    for (int sweep = 0; sweep < 60; sweep++) {
        double off = 0, all = 0;
        for (int i = 0; i < n; i++) for (int j = 0; j < n; j++) { all += a[i * n + j] * a[i * n + j]; if (i != j) off += a[i * n + j] * a[i * n + j]; }
        if (off <= 1e-28 * all || off == 0) break;
        for (int p = 0; p < n; p++)
            for (int q = p + 1; q < n; q++) {
                double apq = a[p * n + q];
                if (fabs(apq) < 1e-300) continue;
                double th = (a[q * n + q] - a[p * n + p]) / (2 * apq);
                double t = (th >= 0 ? 1.0 : -1.0) / (fabs(th) + sqrt(th * th + 1));
                double c = 1 / sqrt(t * t + 1), s = t * c;
                for (int k = 0; k < n; k++) { double akp = a[k * n + p], akq = a[k * n + q]; a[k * n + p] = c * akp - s * akq; a[k * n + q] = s * akp + c * akq; }
                for (int k = 0; k < n; k++) { double apk = a[p * n + k], aqk = a[q * n + k]; a[p * n + k] = c * apk - s * aqk; a[q * n + k] = s * apk + c * aqk; }
                for (int k = 0; k < n; k++) { double vkp = vec[k * n + p], vkq = vec[k * n + q]; vec[k * n + p] = c * vkp - s * vkq; vec[k * n + q] = s * vkp + c * vkq; }
            }
    }
    for (int i = 0; i < n; i++) val[i] = a[i * n + i];
    for (int i = 1; i < n; i++) {                                     /* largest first, columns along */
        int j = i;
        while (j > 0 && val[j - 1] < val[j]) {
            double t = val[j]; val[j] = val[j - 1]; val[j - 1] = t;
            for (int k = 0; k < n; k++) { double u = vec[k * n + j]; vec[k * n + j] = vec[k * n + j - 1]; vec[k * n + j - 1] = u; }
            j--;
        }
    }
}
/* the r leading right singular vectors of x (m x n, row-major) -> out (r x n): block power steps on x^T x with Gram-Schmidt */
static inline int right_vectors(const double *x, uint64_t m, uint64_t n, int r, double *out) {
    if ((uint64_t)r > n) r = (int)n;
    if ((uint64_t)r > m) r = (int)m;
    uint64_t seed = 0x9E3779B97F4A7C15ull;
    for (uint64_t k = 0; k < (uint64_t)r * n; k++) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; out[k] = (double)(seed >> 11) / 9007199254740992.0 - .5; }
    double *t = (double *)w5_alloc(m * r * sizeof *t + 8);
    for (int it = 0; it < 12; it++) {
        for (uint64_t i = 0; i < m; i++) for (int j = 0; j < r; j++) { double s = 0; for (uint64_t k = 0; k < n; k++) s += x[i * n + k] * out[j * n + k]; t[i * r + j] = s; }
        memset(out, 0, (uint64_t)r * n * sizeof *out);
        for (uint64_t i = 0; i < m; i++) for (int j = 0; j < r; j++) { double v = t[i * r + j]; if (v) for (uint64_t k = 0; k < n; k++) out[j * n + k] += v * x[i * n + k]; }
        for (int j = 0; j < r; j++) {
            for (int q = 0; q < j; q++) { double d = 0; for (uint64_t k = 0; k < n; k++) d += out[j * n + k] * out[q * n + k]; for (uint64_t k = 0; k < n; k++) out[j * n + k] -= d * out[q * n + k]; }
            double s = 0; for (uint64_t k = 0; k < n; k++) s += out[j * n + k] * out[j * n + k];
            s = sqrt(s);
            if (s > 0) for (uint64_t k = 0; k < n; k++) out[j * n + k] /= s;
        }
    }
    free(t);
    return r;
}

/* ================================================================================================ pursuit: rows as sums of a few atoms */

typedef struct { int ids[8]; double w[8]; double score; } loss_Cand;
/* x: rows (m x size), atoms (count x size), g = atoms atoms^T. ids (m x terms) u8, w (m x terms) */
typedef struct { const double *x, *atoms, *g; uint64_t m, size; int count, terms; uint8_t *ids; double *w; } Pursue;
static inline void solve_cand(const Pursue *p, const double *dots, loss_Cand *c, int k) {
    double a[64] = {0}, b[8] = {0};
    for (int i = 0; i < k; i++) { for (int j = 0; j < k; j++) a[i * k + j] = p->g[c->ids[i] * p->count + c->ids[j]] + (i == j ? 1e-9 : 0); b[i] = dots[c->ids[i]]; }
    double bb[8]; memcpy(bb, b, sizeof bb);
    solve_small(a, b, k);
    double s = 0;
    for (int i = 0; i < k; i++) { c->w[i] = b[i]; s += b[i] * bb[i]; }
    c->score = s;
}
static inline void top_by_abs(const double *v, int n, int k, int *out) {      /* the k largest |v|, largest first, lower index on ties */
    for (int t = 0; t < k; t++) out[t] = -1;
    for (int i = 0; i < n; i++) {
        double a = fabs(v[i]);
        int t = k;
        while (t > 0 && (out[t - 1] < 0 || fabs(v[out[t - 1]]) < a)) t--;
        if (t >= k) continue;
        for (int u = k - 1; u > t; u--) out[u] = out[u - 1];
        out[t] = i;
    }
}
static inline void pursue_row(uint64_t r, void *pp) {
    const Pursue *p = (const Pursue *)pp;
    int n = p->count, beam = n < 3 ? n : 3, terms = p->terms < n ? p->terms : n;
    double *dots = (double *)w5_zalloc(n * sizeof *dots), *left = (double *)w5_alloc(n * sizeof *left);
    const double *x = p->x + r * p->size;
    for (int a = 0; a < n; a++) { double s = 0; for (uint64_t k = 0; k < p->size; k++) s += x[k] * p->atoms[a * p->size + k]; dots[a] = s; }
    loss_Cand now[3], next[9];
    int top[3];
    top_by_abs(dots, n, beam, top);
    int nn = beam;
    for (int b = 0; b < beam; b++) { now[b].ids[0] = top[b]; solve_cand(p, dots, &now[b], 1); }
    for (int k = 1; k < terms; k++) {
        int nx = 0;
        for (int b = 0; b < nn; b++) {
            for (int a = 0; a < n; a++) { double s = dots[a]; for (int i = 0; i < k; i++) s -= now[b].w[i] * p->g[now[b].ids[i] * n + a]; left[a] = s; }
            for (int i = 0; i < k; i++) left[now[b].ids[i]] = 0;
            int more[3];
            top_by_abs(left, n, beam, more);
            for (int t = 0; t < beam; t++) {
                loss_Cand c = now[b];
                c.ids[k] = more[t];
                solve_cand(p, dots, &c, k + 1);
                for (int i = 0; i < k; i++) if (c.ids[i] == c.ids[k]) c.score = -1;
                next[nx++] = c;
            }
        }
        for (int i = 1; i < nx; i++) { loss_Cand c = next[i]; int j = i; while (j > 0 && next[j - 1].score < c.score) { next[j] = next[j - 1]; j--; } next[j] = c; }
        nn = nx < beam ? nx : beam;
        memcpy(now, next, nn * sizeof *now);
    }
    int best = 0;
    for (int b = 1; b < nn; b++) if (now[b].score > now[best].score) best = b;
    for (int i = 0; i < p->terms; i++) { p->ids[r * p->terms + i] = (uint8_t)(i < terms ? now[best].ids[i] : now[best].ids[0]); p->w[r * p->terms + i] = i < terms ? now[best].w[i] : 0; }
    free(dots); free(left);
}
static inline void pursue(int threads, const double *x, uint64_t m, uint64_t size, const double *atoms, int count, int terms, uint8_t *ids, double *w) {
    double *g = (double *)w5_alloc((uint64_t)count * count * sizeof *g);
    for (int a = 0; a < count; a++) for (int b = 0; b <= a; b++) { double s = 0; for (uint64_t k = 0; k < size; k++) s += atoms[a * size + k] * atoms[b * size + k]; g[a * count + b] = g[b * count + a] = s; }
    Pursue p = {x, atoms, g, m, size, count, terms, ids, w};
    w5_map(threads, m, pursue_row, &p);
    free(g);
}

/* ================================================================================================ atom tables in their forms */

typedef struct { uint8_t *p; uint64_t n; } Raw;
static inline void head(W5Buf *b, int form, int order, int terms, uint32_t n, const uint32_t *shape, int nshape, uint32_t r) {
    uint8_t h[4] = {(uint8_t)form, (uint8_t)order, 1, (uint8_t)terms};
    w5buf_put(b, h, 4);
    w5buf_put(b, &n, 4);
    for (int k = 0; k < 4; k++) { uint32_t s = k < order && k < nshape ? shape[k] : 0; w5buf_put(b, &s, 4); }
    w5buf_put(b, &r, 4);
}
static inline int near_(const float *atoms, const double *y, uint32_t n, uint64_t size, double room) {
    for (uint32_t i = 0; i < n; i++) {
        double *d = (double *)w5_alloc(size * 8);
        for (uint64_t k = 0; k < size; k++) { double t = y[i * size + k] - atoms[i * size + k]; d[k] = t * t; }
        double e = sqrt(w5_np_sum(d, size) / (double)size);
        free(d);
        if (!(e <= room * .2)) return 0;
    }
    return 1;
}
static inline void put_f4(W5Buf *b, double v) { float f = (float)v; w5buf_put(b, &f, 4); }
static inline Raw *shrink(const float *atoms, uint32_t n, const uint32_t *shape, int nshape, int terms, double room, int *nout) {
    uint64_t size = 1;
    for (int k = 0; k < nshape; k++) size *= shape[k];
    Raw *out = (Raw *)w5_zalloc(4 * sizeof *out);
    int no = 0;
    {
        W5Buf b = {0};
        head(&b, 1, nshape, terms, n, shape, nshape, 0);
        w5buf_put(&b, atoms, n * size * 4);
        out[no].p = b.p; out[no].n = b.n; no++;
    }
    double *y = (double *)w5_alloc(n * size * sizeof *y);
    if (nshape == 2 && (shape[0] < shape[1] ? shape[0] : shape[1]) > 1) {
        uint32_t a = shape[0], c = shape[1], lo = a < c ? a : c;
        double *u = (double *)w5_alloc((uint64_t)n * a * a * 8), *s = (double *)w5_alloc((uint64_t)n * a * 8), *vt = (double *)w5_zalloc((uint64_t)n * a * c * 8);
        double *m = (double *)w5_alloc((uint64_t)a * a * 8);
        for (uint32_t i = 0; i < n; i++) {
            const float *A = atoms + i * size;
            for (uint32_t p = 0; p < a; p++) for (uint32_t q = 0; q < a; q++) { double t = 0; for (uint32_t j = 0; j < c; j++) t += (double)A[p * c + j] * A[q * c + j]; m[p * a + q] = t; }
            eigen(m, (int)a, s + (uint64_t)i * a, u + (uint64_t)i * a * a);
            for (uint32_t r = 0; r < a; r++) {
                double sv = s[(uint64_t)i * a + r] > 0 ? sqrt(s[(uint64_t)i * a + r]) : 0;
                s[(uint64_t)i * a + r] = sv;
                for (uint32_t j = 0; j < c; j++) {
                    double t = 0;
                    for (uint32_t p = 0; p < a; p++) t += (double)A[p * c + j] * u[(uint64_t)i * a * a + p * a + r];
                    vt[(uint64_t)i * a * c + r * c + j] = sv > 0 ? t / sv : 0;
                }
            }
        }
        for (uint32_t r = 1; r <= lo / 2; r++) {
            if ((uint64_t)r * (a + c) >= size) break;
            for (uint32_t i = 0; i < n; i++)
                for (uint32_t p = 0; p < a; p++)
                    for (uint32_t j = 0; j < c; j++) {
                        double t = 0;
                        for (uint32_t q = 0; q < r; q++) t += u[(uint64_t)i * a * a + p * a + q] * s[(uint64_t)i * a + q] * vt[(uint64_t)i * a * c + q * c + j];
                        y[i * size + p * c + j] = t;
                    }
            if (near_(atoms, y, n, size, room)) {
                W5Buf b = {0};
                head(&b, 2, 2, terms, n, shape, nshape, r);
                for (uint32_t i = 0; i < n; i++)
                    for (uint32_t q = 0; q < r; q++) {
                        for (uint32_t p = 0; p < a; p++) put_f4(&b, u[(uint64_t)i * a * a + p * a + q] * s[(uint64_t)i * a + q]);
                        for (uint32_t j = 0; j < c; j++) put_f4(&b, vt[(uint64_t)i * a * c + q * c + j]);
                    }
                out[no].p = b.p; out[no].n = b.n; no++;
                break;
            }
        }
        free(u); free(s); free(vt); free(m);
    }
    if (nshape > 2) {                                                  /* Tucker factors: the leading left vectors of every unfolding */
        int order = nshape;
        double **f = (double **)w5_alloc(order * sizeof *f);
        for (int k = 0; k < order; k++) {
            uint32_t d = shape[k];
            uint64_t rest = size / d, before = 1;
            for (int t = 0; t < k; t++) before *= shape[t];
            uint64_t after = rest / before;
            f[k] = (double *)w5_alloc((uint64_t)n * d * d * 8);
            double *m = (double *)w5_alloc((uint64_t)d * d * 8), *val = (double *)w5_alloc(d * 8);
            for (uint32_t i = 0; i < n; i++) {
                const float *A = atoms + i * size;
                for (uint32_t p = 0; p < d; p++)
                    for (uint32_t q = 0; q < d; q++) {
                        double t = 0;
                        for (uint64_t bi = 0; bi < before; bi++) for (uint64_t ai = 0; ai < after; ai++) t += (double)A[(bi * d + p) * after + ai] * A[(bi * d + q) * after + ai];
                        m[p * d + q] = t;
                    }
                eigen(m, (int)d, val, f[k] + (uint64_t)i * d * d);
            }
            free(m); free(val);
        }
        uint32_t least = shape[0];
        for (int k = 1; k < order; k++) if (shape[k] < least) least = shape[k];
        if (least > 8) least = 8;
        double *core = (double *)w5_alloc(size * 8), *tmp = (double *)w5_alloc(size * 8);
        double *cores = (double *)w5_alloc((uint64_t)n * size * 8);
        for (uint32_t r = 1; r <= least; r++) {
            uint64_t rk = 1, rs = 0;
            for (int k = 0; k < order; k++) { rk *= r; rs += (uint64_t)r * shape[k]; }
            if (rk + rs >= size) break;
            for (uint32_t i = 0; i < n; i++) {
                uint32_t dims[4];
                for (int k = 0; k < order; k++) dims[k] = shape[k];
                for (uint64_t q = 0; q < size; q++) core[q] = atoms[i * size + q];
                for (int pass = 0; pass < 2; pass++)                    /* project on the factors, then back */
                    for (int k = 0; k < order; k++) {
                        uint64_t before = 1, after = 1;
                        for (int t = 0; t < k; t++) before *= dims[t];
                        for (int t = k + 1; t < order; t++) after *= dims[t];
                        uint32_t din = dims[k], dout = pass ? shape[k] : r;
                        const double *u = f[k] + (uint64_t)i * shape[k] * shape[k];
                        for (uint64_t bi = 0; bi < before; bi++)
                            for (uint32_t o = 0; o < dout; o++)
                                for (uint64_t ai = 0; ai < after; ai++) {
                                    double t = 0;
                                    for (uint32_t p = 0; p < din; p++) t += (pass ? u[o * shape[k] + p] : u[p * shape[k] + o]) * core[(bi * din + p) * after + ai];
                                    tmp[(bi * dout + o) * after + ai] = t;
                                }
                        dims[k] = dout;
                        double *sw = core; core = tmp; tmp = sw;
                        if (!pass && k == order - 1) memcpy(cores + i * size, core, rk * 8);
                    }
                memcpy(y + i * size, core, size * 8);
            }
            if (near_(atoms, y, n, size, room)) {
                W5Buf b = {0};
                head(&b, 3, order, terms, n, shape, nshape, r);
                for (uint32_t i = 0; i < n; i++) {
                    for (uint64_t q = 0; q < rk; q++) put_f4(&b, cores[i * size + q]);
                    for (int k = 0; k < order; k++) for (uint32_t p = 0; p < shape[k]; p++) for (uint32_t q = 0; q < r; q++) put_f4(&b, f[k][(uint64_t)i * shape[k] * shape[k] + p * shape[k] + q]);
                }
                out[no].p = b.p; out[no].n = b.n; no++;
                break;
            }
        }
        for (int k = 0; k < order; k++) free(f[k]);
        free(f); free(core); free(tmp); free(cores);
    }
    uint64_t rs[3] = {size / 16, size / 8, size / 4};
    for (int t = 0; t < 3; t++) {
        uint64_t r = rs[t];
        if (!r) continue;
        uint32_t *at = (uint32_t *)w5_alloc(n * r * 4);
        for (uint32_t i = 0; i < n; i++) {
            const float *A = atoms + i * size;
            uint32_t *o = at + i * r;
            uint64_t m = 0;
            for (uint64_t k = 0; k < size; k++) {                      /* the r largest |values|, kept in order of place */
                float v = fabsf(A[k]);
                if (m < r) { o[m++] = (uint32_t)k; continue; }
                uint64_t lo = 0;
                for (uint64_t j = 1; j < r; j++) if (fabsf(A[o[j]]) < fabsf(A[o[lo]])) lo = j;
                if (v > fabsf(A[o[lo]])) { memmove(o + lo, o + lo + 1, (r - lo - 1) * 4); o[r - 1] = (uint32_t)k; }
            }
            for (uint64_t k = 0; k < size; k++) y[i * size + k] = 0;
            for (uint64_t j = 0; j < r; j++) y[i * size + o[j]] = A[o[j]];
        }
        if (near_(atoms, y, n, size, room)) {
            W5Buf b = {0};
            head(&b, 4, nshape, terms, n, shape, nshape, (uint32_t)r);
            for (uint32_t i = 0; i < n; i++) for (uint64_t j = 0; j < r; j++) { w5buf_put(&b, &at[i * r + j], 4); w5buf_put(&b, &atoms[i * size + at[i * r + j]], 4); }
            out[no].p = b.p; out[no].n = b.n; no++;
            free(at);
            break;
        }
        free(at);
    }
    free(y);
    for (int i = 1; i < no; i++) { Raw t = out[i]; int j = i; while (j > 0 && out[j - 1].n > t.n) { out[j] = out[j - 1]; j--; } out[j] = t; }
    *nout = no;
    return out;
}

/* ================================================================================================ the makers: (model or none, Asm per chunk) */

typedef struct { W5Model *m; uint32_t kind; uint8_t *raw; uint64_t len; W5Asm **got; } Found;
typedef struct { W5Enc *e; W5Col *c; W5A data; const W5Cut *cuts; uint64_t ncuts; double share; int digits; W5Asm **got; void *more; } loss_Ctx;

/* ---- rounded */
static inline void rounded_one(uint64_t j, void *p) {
    loss_Ctx *x = (loss_Ctx *)p;
    W5A a = rows_at(x->c, x->data, x->cuts[j]);
    double top = 0, pk = pow(10.0, x->digits);
    for (uint64_t k = 0; k < a.n; k++) { double v = w5a_f(a, k); if (!isfinite(v)) return; if (fabs(v) > top) top = fabs(v); }
    if (top * pk >= 4503599627370496.0) return;
    W5A y = w5a_new(a.n, a.w, 'f');
    for (uint64_t k = 0; k < a.n; k++) put_scaled(y, k, rint(w5a_f(a, k) * pk), x->digits);
    if (within(a, y, x->c)) {
        W5Asm *s = w5asm_new(&x->e->opt, x->share);
        s->out = numbers(x->e, s, y, x->share, 2);
        x->got[j] = s;
    }
    w5a_free(&y);
}
static inline int rounded(loss_Ctx *x, Found *f) {
    if (x->data.k != 'f') return 0;
    int k;
    for (k = 0; k < 16; k++) if (pow(10.0, -k) <= x->c->target * sqrt(12.0) * 1.05) break;
    if (k == 16) return 0;
    x->digits = k;
    x->got = f->got = (W5Asm **)w5_zalloc(x->ncuts * sizeof *f->got);
    w5_map(x->e->opt.threads, x->ncuts, rounded_one, x);
    return 1;
}

/* ---- waves */
typedef struct { int sound, n, ch, color, mid; uint64_t h, w; double *basis; uint32_t *scan; int nscan; uint8_t *raw; uint64_t rawlen; uint16_t *steps; } Wave;
/* coefficients [ch][nscan][blocks] of rows a */
static inline double *forward(const Wave *v, W5A a, uint64_t rows, uint64_t *nblocks) {
    int n = v->n, ch = v->ch;
    uint64_t items = a.n / ch;
    int64_t *q = (int64_t *)w5_alloc(a.n * 8 + 8);
    for (uint64_t i = 0; i < items; i++) {
        int64_t t[64];
        for (int c = 0; c < ch; c++) t[c] = (a.k == 'u' ? (int64_t)w5a_u(a, i * ch + c) : w5a_i(a, i * ch + c)) - v->mid;
        if (v->color) {
            int64_t co = t[0] - t[2], tt = t[2] + (co >> 1), cg = t[1] - tt;
            t[0] = tt + (cg >> 1); t[1] = co; t[2] = cg;
        }
        for (int c = 0; c < ch; c++) q[i * ch + c] = t[c];
    }
    double *out;
    if (v->sound) {
        uint64_t per = v->h / n + 1;
        *nblocks = rows * per;
        out = (double *)w5_zalloc((uint64_t)ch * n * *nblocks * 8 + 8);
        for (int c = 0; c < ch; c++)
            for (uint64_t r = 0; r < rows; r++)
                for (uint64_t b = 0; b < per; b++) {
                    double s2[1024];
                    for (int t = 0; t < 2 * n; t++) {                 /* [previous stretch | this stretch], zeros beyond the ends */
                        int64_t blk = (int64_t)b - 1 + (t >= n);
                        int tt = t % n;
                        s2[t] = blk < 0 || (uint64_t)blk >= v->h / n ? 0.0 : (double)q[((r * v->h) + (uint64_t)blk * n + tt) * ch + c];
                    }
                    for (int k = 0; k < n; k++) {
                        double s = 0;
                        for (int t = 0; t < 2 * n; t++) s += s2[t] * v->basis[k * 2 * n + t];
                        out[((uint64_t)c * n + k) * *nblocks + r * per + b] = s;
                    }
                }
    } else {
        uint64_t hb = v->h / n, wb = v->w / n;
        *nblocks = rows * hb * wb;
        out = (double *)w5_zalloc((uint64_t)ch * n * n * *nblocks * 8 + 8);
        double blk[64], tmp[64];
        for (int c = 0; c < ch; c++)
            for (uint64_t r = 0; r < rows; r++)
                for (uint64_t by = 0; by < hb; by++)
                    for (uint64_t bx = 0; bx < wb; bx++) {
                        uint64_t B = (r * hb + by) * wb + bx;
                        for (int y = 0; y < n; y++) for (int x = 0; x < n; x++) blk[y * n + x] = (double)q[((r * v->h + by * n + y) * v->w + bx * n + x) * ch + c];
                        for (int k = 0; k < n; k++) for (int x = 0; x < n; x++) { double s = 0; for (int y = 0; y < n; y++) s += v->basis[k * n + y] * blk[y * n + x]; tmp[k * n + x] = s; }
                        for (int k = 0; k < n; k++) for (int l = 0; l < n; l++) { double s = 0; for (int x = 0; x < n; x++) s += tmp[k * n + x] * v->basis[l * n + x]; blk[k * n + l] = s; }
                        for (int t = 0; t < v->nscan; t++) out[((uint64_t)c * v->nscan + t) * *nblocks + B] = blk[v->scan[t]];
                    }
    }
    free(q);
    return out;
}
static inline void wave_table(Wave *v, double qv, int elem) {
    static const double gc[3] = {1.7320508075688772, 0.7071067811865476, 0.8660254037844386};
    free(v->raw); free(v->steps);
    v->steps = (uint16_t *)w5_alloc(v->ch * 2);
    for (int c = 0; c < v->ch; c++) { double s = rint(8 * qv / (v->color ? gc[c] : 1.0)); v->steps[c] = (uint16_t)(s < 1 ? 1 : s > 65535 ? 65535 : s); }
    v->rawlen = 16 + (uint64_t)v->ch * v->nscan * 2;
    v->raw = (uint8_t *)w5_zalloc(v->rawlen);
    int lg = 0; while ((1 << (lg + 1)) <= v->n) lg++;
    v->raw[0] = (uint8_t)(v->sound ? 2 : 1); v->raw[1] = (uint8_t)lg; v->raw[2] = (uint8_t)elem; v->raw[3] = (uint8_t)v->ch;
    uint16_t h16 = (uint16_t)v->h, w16 = (uint16_t)v->w;
    memcpy(v->raw + 4, &h16, 2); memcpy(v->raw + 6, &w16, 2);
    v->raw[8] = (uint8_t)v->color;
    for (int c = 0; c < v->ch; c++) for (int t = 0; t < v->nscan; t++) memcpy(v->raw + 16 + ((uint64_t)c * v->nscan + t) * 2, &v->steps[c], 2);
}
static inline int16_t *quantized(const Wave *v, const double *f, uint64_t blocks) {
    uint64_t per = (uint64_t)v->nscan * blocks;
    int16_t *z = (int16_t *)w5_alloc(v->ch * per * 2 + 2);
    for (int c = 0; c < v->ch; c++)
        for (uint64_t k = 0; k < per; k++) {
            double t = rint(f[c * per + k] * 8 / (double)v->steps[c]);
            z[c * per + k] = (int16_t)(t < -32768 ? -32768 : t > 32767 ? 32767 : t);
        }
    return z;
}
static inline int wave_back(const Wave *v, const int16_t *z, uint64_t rows, W5A a, W5A *y) {
    *y = w5a_new(a.n, a.w, a.k);
    if (v5_wave(v->raw, v->rawlen, (const uint8_t *)z, rows, y->p, w5a_bytes(a))) { w5a_free(y); return 0; }
    return 1;
}
typedef struct { Wave *v; double **spec; uint64_t *blocks; W5A *some; uint64_t *rows; int nsome; } WaveSome;
static inline void waves_one(uint64_t j, void *p) {
    loss_Ctx *x = (loss_Ctx *)p;
    Wave *v = (Wave *)x->more;
    W5A a = rows_at(x->c, x->data, x->cuts[j]);
    uint64_t rows = x->cuts[j].b - x->cuts[j].a, blocks;
    double *f = forward(v, a, rows, &blocks);
    int16_t *z = quantized(v, f, blocks);
    free(f);
    W5A y;
    if (wave_back(v, z, rows, a, &y)) {
        if (within(a, y, x->c)) {
            W5Asm *s = w5asm_new(&x->e->opt, x->share);
            uint32_t r = numbers(x->e, s, w5a(z, (uint64_t)v->ch * v->nscan * blocks, 2, 'i'), x->share, 1);
            s->out = w5op(s, V5_WAVE, r, 0, 0, (double)w5a_bytes(a));
            x->got[j] = s;
        }
        w5a_free(&y);
    }
    free(z);
}
static inline int waves(loss_Ctx *x, Found *fd) {
    W5Col *c = x->c;
    uint32_t e = c->elem;
    if ((e != 0x40 && e != 0x41 && e != 0x50 && e != 0x51) || c->dtype < 0xE1 || c->dtype > 0xE3 || !c->nshape) return 0;
    Wave v;
    memset(&v, 0, sizeof v);
    v.sound = c->dtype == 0xE3;
    const int64_t *sh = (const int64_t *)NULL;
    (void)sh;
    if (v.sound) {
        v.h = (uint64_t)c->shape[0]; v.w = 0; v.ch = c->nshape > 1 ? (int)c->shape[1] : 1;
        v.n = !(v.h % 256) ? 256 : !(v.h % 64) ? 64 : 0;
    } else {
        v.ch = c->channels ? (int)c->shape[c->nshape - 1] : 1;
        int ns = c->channels ? (int)c->nshape - 1 : (int)c->nshape;
        if (ns < 1) return 0;
        v.h = 1;
        for (int k = 0; k < ns - 1; k++) v.h *= (uint64_t)c->shape[k];
        v.w = (uint64_t)c->shape[ns - 1];
        v.n = ns > 1 && !(c->shape[ns - 2] % 8) && !(v.w % 8) ? 8 : 0;
    }
    if (!v.n || v.h > 65535 || v.w > 65535 || v.ch > 64 || v.ch < 1) return 0;
    v.color = v.ch == 3 && !v.sound;
    v.mid = e == 0x50 ? 128 : e == 0x51 ? 32768 : 0;
    int n = v.n;
    if (v.sound) {
        v.basis = (double *)w5_alloc((uint64_t)n * 2 * n * 8);
        for (int k = 0; k < n; k++) for (int t = 0; t < 2 * n; t++) v.basis[k * 2 * n + t] = sqrt(2.0 / n) * sin(M_PI * (2 * t + 1) / (4.0 * n)) * cos(M_PI * (2 * t + 1 + n) * (2 * k + 1) / (4.0 * n));
        v.nscan = n;
        v.scan = (uint32_t *)w5_alloc(n * 4);
        for (int k = 0; k < n; k++) v.scan[k] = (uint32_t)k;
    } else {
        v.basis = (double *)w5_alloc((uint64_t)n * n * 8);
        for (int k = 0; k < n; k++) for (int t = 0; t < n; t++) v.basis[k * n + t] = sqrt((k ? 2.0 : 1.0) / n) * cos(M_PI * (2 * t + 1) * k / (2.0 * n));
        v.scan = (uint32_t *)w5_alloc(n * n * 4);
        for (int d = 0; d < 2 * n - 1; d++) for (int y = 0; y < n; y++) if (0 <= d - y && d - y < n) v.scan[v.nscan++] = (uint32_t)(y * n + d - y);
    }
    uint64_t pick[3] = {0, x->ncuts / 2, x->ncuts - 1};
    int np = 0;
    uint64_t some[3];
    for (int t = 0; t < 3; t++) { int dup = 0; for (int u = 0; u < np; u++) dup |= some[u] == pick[t]; if (!dup) some[np++] = pick[t]; }
    for (int i = 1; i < np; i++) { uint64_t t = some[i]; int j = i; while (j > 0 && some[j - 1] > t) { some[j] = some[j - 1]; j--; } some[j] = t; }
    double *spec[3]; uint64_t blocks[3];
    for (int t = 0; t < np; t++) spec[t] = forward(&v, rows_at(c, x->data, x->cuts[some[t]]), x->cuts[some[t]].b - x->cuts[some[t]].a, &blocks[t]);
    double lo = 0.0, hi = 64.0 * (c->target > .02 ? c->target : .02);
    for (int it = 0; it < 14; it++) {
        double q = (lo + hi) / 2;
        wave_table(&v, q, (int)e);
        int good = 1;
        for (int t = 0; t < np && good; t++) {
            W5A a = rows_at(c, x->data, x->cuts[some[t]]), y;
            int16_t *z = quantized(&v, spec[t], blocks[t]);
            good = wave_back(&v, z, x->cuts[some[t]].b - x->cuts[some[t]].a, a, &y) && within(a, y, c);
            if (y.own || y.p) w5a_free(&y);
            free(z);
        }
        if (good) lo = q; else hi = q;
    }
    for (int t = 0; t < np; t++) free(spec[t]);
    int ok = lo > 0;
    if (ok) {
        wave_table(&v, lo * .97, (int)e);                              /* a little room for the chunks that were not looked at */
        x->more = &v;
        x->got = fd->got = (W5Asm **)w5_zalloc(x->ncuts * sizeof *fd->got);
        w5_map(x->e->opt.threads, x->ncuts, waves_one, x);
        fd->kind = W5M_WAVE; fd->raw = v.raw; fd->len = v.rawlen; v.raw = NULL;
    }
    free(v.basis); free(v.scan); free(v.raw); free(v.steps);
    return ok;
}

/* ---- sums of atoms */
typedef struct { const uint8_t *raw; uint64_t rawlen; const double *table; int count, terms, digits; uint64_t size; } Sums;
static inline void sums_one(uint64_t j, void *p) {
    loss_Ctx *x = (loss_Ctx *)p;
    Sums *u = (Sums *)x->more;
    W5A a = rows_at(x->c, x->data, x->cuts[j]);
    uint64_t rows = a.n / u->size;
    double *f = (double *)w5_alloc(a.n * 8 + 8);
    for (uint64_t k = 0; k < a.n; k++) { f[k] = w5a_f(a, k); if (!isfinite(f[k])) { free(f); return; } }
    uint8_t *ids = (uint8_t *)w5_alloc(rows * u->terms + 1);
    double *w = (double *)w5_alloc(rows * u->terms * 8 + 8);
    pursue(1, f, rows, u->size, u->table, u->count, u->terms, ids, w);
    free(f);
    W5A wf = w5a_new(rows * u->terms, 4, 'f');
    for (uint64_t k = 0; k < wf.n; k++) put_scaled(wf, k, rint(w[k] * pow(10.0, u->digits)), u->digits);
    free(w);
    W5A y = w5a_new(a.n, 4, 'f');
    if (!v5_atoms(u->raw, u->rawlen, ids, wf.p, rows, y.p, w5a_bytes(a)) && within(a, y, x->c)) {
        W5Asm *s = w5asm_new(&x->e->opt, x->share);
        uint32_t r = numbers(x->e, s, w5a(ids, rows * u->terms, 1, 'u'), x->share, 1);
        uint32_t q = numbers(x->e, s, wf, x->share, 1);
        s->out = w5op(s, V5_ATOMS, r, q, 0, (double)w5a_bytes(a));
        x->got[j] = s;
    }
    w5a_free(&y); w5a_free(&wf); free(ids);
}
static inline int sums(loss_Ctx *x, Found *fd) {
    W5Col *c = x->c;
    uint64_t size = 1;
    for (uint32_t k = 0; k < c->nshape; k++) size *= (uint64_t)c->shape[k];
    if (x->data.k != 'f' || x->data.w != 4 || c->ndims < 1 || size < 4 || size > 4096 || c->rows < 256 || c->nshape > 4 || loss_row_items(c) != size) return 0;
    int threads = x->e->opt.threads;
    uint64_t pick[3] = {0, x->ncuts / 2, x->ncuts - 1}, some[3];
    int np = 0;
    for (int t = 0; t < 3; t++) { int dup = 0; for (int u = 0; u < np; u++) dup |= some[u] == pick[t]; if (!dup) some[np++] = pick[t]; }
    for (int i = 1; i < np; i++) { uint64_t t = some[i]; int j = i; while (j > 0 && some[j - 1] > t) { some[j] = some[j - 1]; j--; } some[j] = t; }
    uint64_t total = 0;
    for (int t = 0; t < np; t++) total += x->cuts[some[t]].b - x->cuts[some[t]].a;
    uint64_t step = total / 2048 > 1 ? total / 2048 : 1, m = (total + step - 1) / step;
    double *X = (double *)w5_alloc(m * size * 8 + 8);
    uint64_t at = 0, got = 0;
    int any = 0;
    for (int t = 0; t < np; t++)
        for (uint64_t r = x->cuts[some[t]].a; r < x->cuts[some[t]].b; r++, at++) {
            if (at % step) continue;
            for (uint64_t k = 0; k < size; k++) { double v = w5a_f(x->data, r * size + k); if (!isfinite(v)) { free(X); return 0; } any |= v != 0; X[got * size + k] = v; }
            got++;
        }
    m = got;
    if (!any || m < 4) { free(X); return 0; }                     /* not one atom for four rows */
    int count = (int)(m / 4 < 256 ? m / 4 : 256);
    double *atoms = (double *)w5_alloc((uint64_t)count * size * 8);
    int nb = right_vectors(X, m < 1024 ? m : 1024, size, count / 4, atoms);
    uint64_t *perm = (uint64_t *)w5_alloc(m * 8), seed = 0x2545F4914F6CDD1Dull;
    for (uint64_t k = 0; k < m; k++) perm[k] = k;
    for (uint64_t k = m - 1; k > 0; k--) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; uint64_t j = seed % (k + 1), t = perm[k]; perm[k] = perm[j]; perm[j] = t; }
    for (int a = nb; a < count; a++) memcpy(atoms + (uint64_t)a * size, X + perm[a - nb] * size, size * 8);
    free(perm);
    for (int a = 0; a < count; a++) { double s = 0; for (uint64_t k = 0; k < size; k++) s += atoms[a * size + k] * atoms[a * size + k]; s = sqrt(s); if (s < 1e-30) s = 1e-30; for (uint64_t k = 0; k < size; k++) atoms[a * size + k] /= s; }
    double limit = c->target * .98;
    int terms = 0;
    static const int tries[6] = {1, 2, 3, 4, 6, 8};
    uint8_t *ids = (uint8_t *)w5_alloc(m * 8);
    double *w = (double *)w5_alloc(m * 8 * 8), *A = (double *)w5_alloc((uint64_t)count * count * 8), *B = (double *)w5_alloc((uint64_t)count * size * 8);
    for (int ti = 0; ti < 6 && !terms; ti++) {
        int t = tries[ti];
        for (int it = 0; it < 4; it++) {                              /* fit the atoms to the picks, then pick again */
            pursue(threads, X, m, size, atoms, count, t, ids, w);
            memset(A, 0, (uint64_t)count * count * 8);
            memset(B, 0, (uint64_t)count * size * 8);
            for (uint64_t r = 0; r < m; r++)
                for (int i = 0; i < t; i++) {
                    int a = ids[r * t + i];
                    double wi = w[r * t + i];
                    for (int j = 0; j < t; j++) A[a * count + ids[r * t + j]] += wi * w[r * t + j];
                    for (uint64_t k = 0; k < size; k++) B[a * size + k] += wi * X[r * size + k];
                }
            for (int a = 0; a < count; a++) A[a * count + a] += 1e-9;
            if (!cholesky_solve(A, B, count, size)) break;
            for (int a = 0; a < count; a++) {
                double s = 0;
                for (uint64_t k = 0; k < size; k++) s += B[a * size + k] * B[a * size + k];
                s = sqrt(s);
                if (s > 1e-12) for (uint64_t k = 0; k < size; k++) atoms[a * size + k] = B[a * size + k] / s;
            }
        }
        pursue(threads, X, m, size, atoms, count, t, ids, w);
        double *d = (double *)w5_alloc(m * size * 8);
        for (uint64_t r = 0; r < m; r++)
            for (uint64_t k = 0; k < size; k++) {
                double s = 0;
                for (int i = 0; i < t; i++) s += w[r * t + i] * atoms[ids[r * t + i] * size + k];
                d[r * size + k] = (s - X[r * size + k]) * (s - X[r * size + k]);
            }
        if (sqrt(w5_np_sum(d, m * size) / (double)(m * size)) <= limit * .95) terms = t;
        free(d);
    }
    free(A); free(B);
    int ok = 0;
    if (terms) {
        uint8_t used[256] = {0};
        for (uint64_t k = 0; k < m * terms; k++) used[ids[k]] = 1;
        int kept = 0;
        for (int a = 0; a < count; a++) if (used[a]) memmove(atoms + (uint64_t)kept++ * size, atoms + (uint64_t)a * size, size * 8);
        count = kept;
        double most = 0;
        for (uint64_t r = 0; r < m; r++) { double s = 0; for (int i = 0; i < terms; i++) s += fabs(w[r * terms + i]); if (s > most) most = s; }
        if (count >= terms) {
            float *af = (float *)w5_alloc((uint64_t)count * size * 4);
            for (uint64_t k = 0; k < (uint64_t)count * size; k++) af[k] = (float)atoms[k];
            uint32_t shape[4];
            for (uint32_t k = 0; k < c->nshape; k++) shape[k] = (uint32_t)c->shape[k];
            int nraw = 0;
            Raw *raws = shrink(af, (uint32_t)count, shape, (int)c->nshape, terms, limit / (most + 1e-30), &nraw);
            free(af);
            int digits = (int)ceil(-log10(limit / 4 + 1e-30));
            digits = digits < 0 ? 0 : digits > 9 ? 9 : digits;
            uint8_t *tid = (uint8_t *)w5_alloc((uint64_t)count * terms);
            float *tw = (float *)w5_zalloc((uint64_t)count * terms * 4);
            for (int a = 0; a < count; a++) for (int i = 0; i < terms; i++) { tid[a * terms + i] = (uint8_t)a; tw[a * terms + i] = i == 0; }
            float *tf = (float *)w5_alloc((uint64_t)count * size * 4);
            double *table = (double *)w5_alloc((uint64_t)count * size * 8);
            for (int r = 0; r < nraw && !ok; r++) {
                if (v5_atoms(raws[r].p, raws[r].n, tid, (const uint8_t *)tw, (uint64_t)count, (uint8_t *)tf, (uint64_t)count * size * 4)) continue;
                for (uint64_t k = 0; k < (uint64_t)count * size; k++) table[k] = tf[k];
                Sums u = {raws[r].p, raws[r].n, table, count, terms, digits, size};
                x->more = &u;
                W5Asm **g = (W5Asm **)w5_zalloc(x->ncuts * sizeof *g);
                x->got = g;
                w5_map(threads, x->ncuts, sums_one, x);
                uint64_t n = 0;
                for (uint64_t j = 0; j < x->ncuts; j++) n += g[j] != NULL;
                if ((double)n >= .9 * (double)x->ncuts) {
                    fd->got = g; fd->kind = W5M_ATOMS; fd->raw = raws[r].p; fd->len = raws[r].n; raws[r].p = NULL; ok = 1;
                } else {
                    for (uint64_t j = 0; j < x->ncuts; j++) if (g[j]) w5asm_free(g[j]);
                    free(g);
                }
            }
            for (int r = 0; r < nraw; r++) free(raws[r].p);
            free(raws); free(tid); free(tw); free(tf); free(table);
        }
    }
    free(X); free(atoms); free(ids); free(w);
    return ok;
}

/* ---- the tensor codec */
typedef struct { loss_Ctx *x; uint64_t *rest; uint8_t **pay; int64_t *len; } TensorJob;
static inline void shape_of(W5Col *c, uint64_t rows, uint64_t *shape, uint32_t *rank) {
    shape[0] = rows;
    if (!c->ndims) { shape[1] = 1; *rank = 2; return; }
    for (uint32_t k = 0; k < c->ndims; k++) shape[k + 1] = c->dims[k];
    *rank = c->ndims + 1;
}
static inline void tensor_one(uint64_t k, void *p) {
    TensorJob *j = (TensorJob *)p;
    loss_Ctx *x = j->x;
    W5Cut q = x->cuts[j->rest[k]];
    W5A a = rows_at(x->c, x->data, q);
    uint64_t shape[10]; uint32_t rank;
    shape_of(x->c, q.b - q.a, shape, &rank);
    uint8_t *out = NULL;
    j->len[k] = v5_tensor(a.p, x->c->elem, rank, shape, x->c->target, x->e->opt.level, &out);
    j->pay[k] = j->len[k] >= 0 ? out : NULL;
}
static inline W5Asm *coded_asm(loss_Ctx *x, uint64_t k, const uint8_t *z, uint64_t n, uint32_t arg) {
    W5Asm *s = w5asm_new(&x->e->opt, x->share);
    uint32_t r = numbers(x->e, s, w5a((uint8_t *)z, n, 1, 'u'), x->share, 1);      /* the payload goes through the router like any bytes */
    W5A a = rows_at(x->c, x->data, x->cuts[k]);
    s->out = w5op(s, V5_GSRVQ, r, 0, arg, (double)w5a_bytes(a));
    return s;
}

static inline uint64_t streams_len(const W5Asm *s) { return w5bytes(s); }

/* the chunks of one codebook archive: its head is the model, every chunk keeps its payload. 1: some chunk has one */
static inline int set_found(loss_Ctx *x, const uint8_t *arc, int64_t an, const uint8_t *ok, const uint64_t *full, uint64_t nfull, Found *f) {
    uint8_t *hd = NULL;
    int64_t hn = v5_tensor_part(arc, (uint64_t)an, -1, &hd);
    int some = 0;
    if (hn >= 0) {
        f->got = (W5Asm **)w5_zalloc(x->ncuts * sizeof *f->got);
        for (uint64_t t = 0; t < nfull; t++) {
            if (!ok[t]) continue;
            uint8_t *pz = NULL;
            int64_t pn = v5_tensor_part(arc, (uint64_t)an, (int64_t)t, &pz);
            if (pn >= 0) { f->got[full[t]] = coded_asm(x, full[t], pz, (uint64_t)pn, 0); some = 1; }
            v5_free(pz);
        }
        if (some) { f->kind = W5M_TENSOR; f->raw = (uint8_t *)w5_alloc((uint64_t)hn + 1); memcpy(f->raw, hd, (uint64_t)hn); f->len = (uint64_t)hn; }
        else { free(f->got); f->got = NULL; }
    }
    v5_free(hd);
    return some;
}

int w5_lossy(W5Enc *e, W5Col *c, W5A data, const W5Cut *cuts, uint64_t ncuts, double share, W5Asm **out) {
    const W5Opt *o = &e->opt;
    if (w5_late(o)) return 0;                                          /* out of time: stored without loss */
    loss_Ctx x = {e, c, data, cuts, ncuts, share, 0, NULL, NULL};
    Found found[7];
    int nf = 0;
    memset(found, 0, sizeof found);
    uint64_t *full = (uint64_t *)w5_alloc(ncuts * 8 + 8), nfull = 0;
    for (uint64_t k = 0; k < ncuts; k++) if (cuts[k].b - cuts[k].a == cuts[0].b - cuts[0].a) full[nfull++] = k;
    if (!(data.k == 'f' && data.w == 2)) {
        if (nfull > 1) {
            uint64_t rows = cuts[0].b - cuts[0].a, one = rows * loss_row_items(c) * data.w;
            uint8_t *all = (uint8_t *)w5_alloc(nfull * one + 1);
            for (uint64_t t = 0; t < nfull; t++) memcpy(all + t * one, rows_at(c, data, cuts[full[t]]).p, one);
            uint64_t shape[10]; uint32_t rank;
            shape_of(c, rows, shape, &rank);
            uint8_t *ok = (uint8_t *)w5_zalloc(nfull), *arc = NULL;
            int64_t an = v5_tensor_set(all, c->elem, rank, shape, (uint32_t)nfull, c->target, o->level, ok, &arc);
            free(all);
            if (an >= 0) {
                if (set_found(&x, arc, an, ok, full, nfull, &found[nf])) nf++;
                uint8_t *raw = NULL;                                       /* the same blocks in raw frames: the coders of the file work on them */
                int64_t rn = v5_tensor_raw(arc, (uint64_t)an, &raw);
                if (rn >= 0 && set_found(&x, raw, rn, ok, full, nfull, &found[nf])) nf++;
                v5_free(raw);
            }
            v5_free(arc);
            free(ok);
        }
        uint64_t *rest = (uint64_t *)w5_alloc(ncuts * 8 + 8), nrest = 0;
        uint8_t *isfull = (uint8_t *)w5_zalloc(ncuts + 1);
        for (uint64_t t = 0; t < nfull; t++) isfull[full[t]] = 1;
        for (uint64_t k = 0; k < ncuts; k++) if (ncuts < 4 || !isfull[k]) rest[nrest++] = k;
        free(isfull);
        TensorJob tj = {&x, rest, (uint8_t **)w5_zalloc((nrest + 1) * sizeof(uint8_t *)), (int64_t *)w5_zalloc((nrest + 1) * 8)};
        w5_map(o->threads, nrest, tensor_one, &tj);
        Found *f = &found[nf], *g = &found[nf + 1];                       /* as the codec wrote them, and in raw frames */
        f->got = (W5Asm **)w5_zalloc(ncuts * sizeof *f->got);
        g->got = (W5Asm **)w5_zalloc(ncuts * sizeof *g->got);
        int some = 0, rsome = 0;
        for (uint64_t t = 0; t < nrest; t++) {
            if (tj.pay[t]) {
                f->got[rest[t]] = coded_asm(&x, rest[t], tj.pay[t], (uint64_t)tj.len[t], 0); some = 1;
                uint8_t *raw = NULL;
                int64_t rn = v5_tensor_raw(tj.pay[t], (uint64_t)tj.len[t], &raw);
                if (rn >= 0) { g->got[rest[t]] = coded_asm(&x, rest[t], raw, (uint64_t)rn, 0); rsome = 1; }
                v5_free(raw);
            }
            v5_free(tj.pay[t]);
        }
        if (some && rsome) nf += 2;                                        /* a raw one only comes with the other */
        else {
            free(g->got); memset(g, 0, sizeof *g);
            if (some) nf++; else { free(f->got); memset(f, 0, sizeof *f); }
        }
        free(tj.pay); free(tj.len); free(rest);
        if (waves(&x, &found[nf])) nf++;
        if (sums(&x, &found[nf])) nf++;
        if (rounded(&x, &found[nf])) nf++;
    }
    free(full);
    /* the choice of makers with the fewest bytes, their tables included */
    int level = o->level > 0 ? o->level : 1;
    uint64_t *plain = (uint64_t *)w5_alloc(ncuts * 8 + 8), psum = 0;
    for (uint64_t k = 0; k < ncuts; k++) {
        W5A a = rows_at(c, data, cuts[k]);
        uint64_t n = w5a_bytes(a), cap = n + n / 128 + 1024;
        uint8_t *z = (uint8_t *)w5_alloc(cap);
        int64_t zn = v5_zstd(z, cap, a.p, n, level, NULL, 0);
        free(z);
        plain[k] = zn < 0 ? n : (uint64_t)zn;
        psum += plain[k];
    }
    uint64_t mz[7] = {0};
    for (int j = 0; j < nf; j++)
        if (found[j].raw) {
            uint64_t cap = found[j].len + found[j].len / 128 + 1024;
            uint8_t *z = (uint8_t *)w5_alloc(cap);
            int64_t zn = v5_zstd(z, cap, found[j].raw, found[j].len, 3, NULL, 0);
            free(z);
            mz[j] = (zn < 0 ? found[j].len : (uint64_t)zn) + 64;
        }
    int have = 0, bestpick = 0;
    uint64_t best = 0;
    for (int pick = 1; pick < 1 << nf; pick++) {
        uint64_t total = 0;
        for (uint64_t k = 0; k < ncuts; k++) {
            uint64_t s = 0; int any = 0;
            for (int j = 0; j < nf; j++) if (pick >> j & 1 && found[j].got[k] && (!any || streams_len(found[j].got[k]) < s)) { s = streams_len(found[j].got[k]); any = 1; }
            total += any ? s : plain[k];
        }
        for (int j = 0; j < nf; j++) if (pick >> j & 1) total += mz[j];
        if (!have || total < best) { best = total; bestpick = pick; have = 1; }
    }
    int took = 0;
    if (have && best < psum) {
        uint32_t no[7] = {0};
        for (int j = 0; j < nf; j++) if (bestpick >> j & 1 && found[j].raw) no[j] = (uint32_t)w5_model(e, found[j].kind, found[j].raw, found[j].len)->no;
        for (uint64_t k = 0; k < ncuts; k++) {
            int bj = -1; uint64_t s = 0;
            for (int j = 0; j < nf; j++) if (bestpick >> j & 1 && found[j].got[k] && (bj < 0 || streams_len(found[j].got[k]) < s)) { s = streams_len(found[j].got[k]); bj = j; }
            if (bj < 0) continue;
            W5Asm *a = found[bj].got[k];
            found[bj].got[k] = NULL;
            if (found[bj].raw)
                for (uint32_t i = 0; i < a->nins; i++) {
                    uint8_t op = a->ins[i].c;
                    if (op == V5_GSRVQ || op == V5_WAVE || op == V5_ATOMS) a->ins[i].g = no[bj] + (op == V5_GSRVQ);
                }
            out[k] = a;
            took = 1;
        }
    }
    for (int j = 0; j < nf; j++) {
        for (uint64_t k = 0; k < ncuts; k++) if (found[j].got[k]) w5asm_free(found[j].got[k]);
        free(found[j].got); free(found[j].raw);
    }
    free(plain);
    return took;
}
