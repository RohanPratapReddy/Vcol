/* Multi-rank sparse tensor dictionary learning (MRTD).
 *
 * A tensor is cut into blocks over its last (up to) three axes. A block is approximated by k rank-1 terms
 *     X ~ sum_t  c_t * D0[i_t] (x) D1[j_t] (x) D2[k_t]
 * with one small dictionary of unit vectors per mode (CP-like atoms, shared by all blocks). The terms are chosen by orthogonal
 * matching pursuit over the Kronecker dictionary; k differs per block and is as small as the error bound allows. The mode
 * dictionaries start as overcomplete DCTs and are refined by alternating rank-1 atom updates. A block that has no low-rank
 * structure is cheaper as plain quantised values, so each block takes whichever of the two is estimated smaller.
 *
 * Guarantee: every block has RMSE <= tol over its real (not padding) elements. A block that the terms cannot bring under the
 * bound, or that holds non-finite values, is stored verbatim.
 *
 * Archive (little endian): "MRT1" | u8 dtype | u8 rank | u16 kmax | u32 blocks_per_chunk | u16 B[3] | u16 K[3] | f64 step |
 * f64 tol | u64 shape[rank] | u32 dict_len | u32 nchunks | u64 chunk_len[nchunks] | zstd(int16 dictionaries) | chunks.
 * A chunk is u32 len[4] and four entropy blobs (entropy.c, each with the coder that suits it): counts, indices, coefficients,
 * verbatim blocks. Decoded and joined they read: u8 count[nb] (255 = verbatim, 250..254 = M quantised values instead of terms, five step sizes) | u8 i0[T] | u8 i1[T] | u8 i2[T] | T zigzag varints (round(c/step)) |
 * the verbatim blocks. Chunks are independent, so a slice reads only the chunks it touches. */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <zstd.h>
#include "entropy.h"

#define API __attribute__((visibility("default")))
#define MRTD_OK 0
#define MRTD_ARG (-1)
#define MRTD_MEM (-2)
#define MRTD_FORMAT (-3)
#define MAXR 8
#define MAXB 256          /* per mode block size */
#define MAXM 1024         /* elements per block */
#define MAXK 64           /* atoms per mode */
#define MAXT 249          /* terms per block */
#define DIRECT_FIRST 250  /* 250..254: values quantised with step DIRECT_STEP[count - 250] * tol, no terms */
static const double DIRECT_STEP[5] = {2.0, 2.3, 2.6, 2.9, 3.2}; /* 2.0 is always inside the bound (up to dtype rounding) */
#define RAW 255
#define CHUNK_BLOCKS 256
#define MAXBLOCKS (1ull << 26)

static const uint8_t DSIZE[12] = {2, 0, 4, 8, 1, 2, 4, 8, 1, 2, 4, 8}; /* codes of vcol/gsrvq.py; bf16 not taken */

static double get_val(const uint8_t *p, int dtype) {
    switch (dtype) {
    case 0: { uint16_t h; memcpy(&h, p, 2); int e = (h >> 10) & 31, m = h & 1023; double v = e == 0 ? ldexp(m, -24) : e == 31 ? (m ? NAN : INFINITY) : ldexp(m + 1024, e - 25); return h >> 15 ? -v : v; }
    case 2: { float f; memcpy(&f, p, 4); return f; }
    case 3: { double f; memcpy(&f, p, 8); return f; }
    case 4: return *(const int8_t *)p;
    case 5: { int16_t x; memcpy(&x, p, 2); return x; }
    case 6: { int32_t x; memcpy(&x, p, 4); return x; }
    case 7: { int64_t x; memcpy(&x, p, 8); return (double)x; }
    case 8: return *p;
    case 9: { uint16_t x; memcpy(&x, p, 2); return x; }
    case 10: { uint32_t x; memcpy(&x, p, 4); return x; }
    default: { uint64_t x; memcpy(&x, p, 8); return (double)x; }
    }
}

static double clampd(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; } /* NaN stays NaN */

/* store v as dtype: integers are rounded and clamped */
static void put_val(uint8_t *p, int dtype, double v) {
    if (dtype >= 4 && !(v == v)) v = 0;
    switch (dtype) {
    case 0: {
        uint16_t h = v < 0 || (v == 0 && signbit(v)) ? 0x8000 : 0; double a = fabs(v); int e;
        if (!(a == a)) h = 0x7e00;
        else if (a >= 65520) h |= 0x7c00;
        else if (a >= ldexp(1, -14)) { double f = frexp(a, &e); int m = (int)nearbyint((f * 2 - 1) * 1024); e -= 1; if (m == 1024) { m = 0; e++; } h |= (uint16_t)(((e + 15) << 10) | m); }
        else h |= (uint16_t)nearbyint(ldexp(a, 24));
        memcpy(p, &h, 2); break; }
    case 2: { float f = (float)v; memcpy(p, &f, 4); break; }
    case 3: memcpy(p, &v, 8); break;
    case 4: *(int8_t *)p = (int8_t)nearbyint(clampd(v, -128, 127)); break;
    case 5: { int16_t x = (int16_t)nearbyint(clampd(v, INT16_MIN, INT16_MAX)); memcpy(p, &x, 2); break; }
    case 6: { int32_t x = (int32_t)nearbyint(clampd(v, INT32_MIN, INT32_MAX)); memcpy(p, &x, 4); break; }
    case 7: { int64_t x = v >= 9223372036854775807.0 ? INT64_MAX : (int64_t)nearbyint(clampd(v, -9223372036854775808.0, 9223372036854775807.0)); memcpy(p, &x, 8); break; }
    case 8: *p = (uint8_t)nearbyint(clampd(v, 0, 255)); break;
    case 9: { uint16_t x = (uint16_t)nearbyint(clampd(v, 0, UINT16_MAX)); memcpy(p, &x, 2); break; }
    case 10: { uint32_t x = (uint32_t)nearbyint(clampd(v, 0, UINT32_MAX)); memcpy(p, &x, 4); break; }
    default: { uint64_t x = v >= 18446744073709551615.0 ? UINT64_MAX : (uint64_t)nearbyint(clampd(v, 0, 18446744073709551615.0)); memcpy(p, &x, 8); break; }
    }
}

typedef struct {
    int dtype, rank, es, kmax, M, K3;      /* M elements per block, K3 = K0*K1*K2 */
    int B[3], K[3];
    uint64_t shape[MAXR], grid[MAXR], stride[MAXR], nelem, nblocks;
    uint32_t per_chunk;
    double step, tol;
    double D[3][MAXK * MAXB];              /* K[n] x B[n], one atom per row */
    double G[3][MAXK * MAXK];              /* D D^T */
} Model;

static int geometry(Model *m) {
    int lead = m->rank > 3 ? m->rank - 3 : 0;
    m->M = m->B[0] * m->B[1] * m->B[2];
    m->K3 = m->K[0] * m->K[1] * m->K[2];
    m->nelem = m->nblocks = 1;
    for (int d = m->rank - 1; d >= 0; d--) {
        uint64_t s = m->shape[d], b = d >= lead ? (uint64_t)m->B[3 - m->rank + d] : 1;
        if (s == 0) return MRTD_FORMAT;
        m->stride[d] = m->nelem;
        if (__builtin_mul_overflow(m->nelem, s, &m->nelem) || m->nelem > (1ull << 36)) return MRTD_FORMAT;
        m->grid[d] = (s - 1) / b + 1;
        m->nblocks *= m->grid[d];
    }
    return m->nblocks > MAXBLOCKS ? MRTD_FORMAT : MRTD_OK;
}

static int block_dim(const Model *m, int d) { int a = 3 - m->rank + d; return a >= 0 ? m->B[a] : 1; }

/* element offsets in the tensor of the M block positions; -1 = padding. Returns the number of real elements */
static int block_map(const Model *m, uint64_t block, int64_t *off) {
    uint64_t base[MAXR] = {0};
    for (int d = m->rank - 1; d >= 0; d--) { base[d] = (block % m->grid[d]) * (uint64_t)block_dim(m, d); block /= m->grid[d]; }
    int valid = 0;
    for (int p = 0; p < m->M; p++) {
        int rest = p; int64_t at = 0;
        for (int d = m->rank - 1; d >= 0 && at >= 0; d--) {
            int b = block_dim(m, d), j = rest % b; rest /= b;
            if (base[d] + j >= m->shape[d]) at = -1; else at += (int64_t)((base[d] + j) * m->stride[d]);
        }
        off[p] = at; valid += at >= 0;
    }
    return valid;
}

/* the block as doubles; padding repeats the last real value along the last axis, so edges stay easy to code */
static void block_load(const Model *m, const uint8_t *data, const int64_t *off, double *x, int *finite) {
    double last = 0; *finite = 1;
    for (int p = 0; p < m->M; p++) {
        if (off[p] >= 0) { last = get_val(data + (size_t)off[p] * m->es, m->dtype); if (!isfinite(last)) *finite = 0; }
        x[p] = last;
    }
}

static void grams(Model *m) {
    for (int n = 0; n < 3; n++)
        for (int i = 0; i < m->K[n]; i++)
            for (int j = 0; j < m->K[n]; j++) {
                double s = 0;
                for (int b = 0; b < m->B[n]; b++) s += m->D[n][i * m->B[n] + b] * m->D[n][j * m->B[n] + b];
                m->G[n][i * m->K[n] + j] = s;
            }
}

/* C[i,j,k] = <x, D0[i] x D1[j] x D2[k]>, contracting one mode at a time */
static void correlate(const Model *m, const double *x, double *out, double *w1, double *w2) {
    int B0 = m->B[0], B1 = m->B[1], B2 = m->B[2], K0 = m->K[0], K1 = m->K[1], K2 = m->K[2];
    for (int a = 0; a < B0; a++)
        for (int b = 0; b < B1; b++)
            for (int k = 0; k < K2; k++) {
                const double *row = x + (size_t)(a * B1 + b) * B2, *d = m->D[2] + k * B2;
                double s = 0; for (int c = 0; c < B2; c++) s += row[c] * d[c];
                w1[(a * B1 + b) * K2 + k] = s;
            }
    for (int a = 0; a < B0; a++)
        for (int j = 0; j < K1; j++) {
            double *to = w2 + (size_t)(a * K1 + j) * K2; memset(to, 0, (size_t)K2 * sizeof(double));
            for (int b = 0; b < B1; b++) { double v = m->D[1][j * B1 + b]; const double *from = w1 + (size_t)(a * B1 + b) * K2; for (int k = 0; k < K2; k++) to[k] += v * from[k]; }
        }
    for (int i = 0; i < K0; i++) {
        double *to = out + (size_t)i * K1 * K2; memset(to, 0, (size_t)K1 * K2 * sizeof(double));
        for (int a = 0; a < B0; a++) { double v = m->D[0][i * B0 + a]; const double *from = w2 + (size_t)a * K1 * K2; for (int q = 0; q < K1 * K2; q++) to[q] += v * from[q]; }
    }
}

static void add_term(const Model *m, double *x, double c, int i, int j, int k) {
    const double *u = m->D[0] + i * m->B[0], *v = m->D[1] + j * m->B[1], *w = m->D[2] + k * m->B[2];
    for (int a = 0; a < m->B[0]; a++)
        for (int b = 0; b < m->B[1]; b++) {
            double s = c * u[a] * v[b], *row = x + (size_t)(a * m->B[1] + b) * m->B[2];
            for (int q = 0; q < m->B[2]; q++) row[q] += s * w[q];
        }
}

typedef struct {
    double *C0, *C, *w1, *w2, *L;          /* L: MAXT x MAXT Cholesky factor of the support's Gram matrix */
    uint8_t *used;
} Work;

static void work_free(Work *w) { free(w->C0); free(w->C); free(w->w1); free(w->w2); free(w->L); free(w->used); }
static int work_init(Work *w) {
    size_t n = (size_t)MAXK * MAXK * MAXK;
    w->C0 = malloc(n * sizeof(double)); w->C = malloc(n * sizeof(double));
    w->w1 = malloc((size_t)MAXM * MAXK * sizeof(double)); w->w2 = malloc((size_t)MAXB * MAXK * MAXK * sizeof(double));   /* B0 x K1 x K2 */
    w->L = malloc((size_t)MAXT * MAXT * sizeof(double)); w->used = malloc(n);
    return w->C0 && w->C && w->w1 && w->w2 && w->L && w->used ? MRTD_OK : MRTD_MEM;
}

/* orthogonal matching pursuit: adds terms until the residual energy plus the expected quantisation noise fits the budget */
static int omp(const Model *m, Work *w, const double *x, double budget, int kmax, uint8_t *idx[3], double *coef) {
    int K1 = m->K[1], K2 = m->K[2], k = 0;
    double energy = 0, c0s[MAXT], y[MAXT];
    for (int p = 0; p < m->M; p++) energy += x[p] * x[p];
    if (energy <= budget) return 0;
    correlate(m, x, w->C0, w->w1, w->w2);
    memcpy(w->C, w->C0, (size_t)m->K3 * sizeof(double));
    memset(w->used, 0, (size_t)m->K3);
    while (k < kmax) {
        int best = -1; double bv = 0;
        for (int q = 0; q < m->K3; q++) if (!w->used[q] && fabs(w->C[q]) > bv) { bv = fabs(w->C[q]); best = q; }
        if (best < 0 || bv <= 1e-12) break;
        w->used[best] = 1;
        int i = best / (K1 * K2), j = best / K2 % K1, l = best % K2;
        double *row = w->L + (size_t)k * MAXT, diag = m->G[0][i * m->K[0] + i] * m->G[1][j * K1 + j] * m->G[2][l * K2 + l];
        for (int t = 0; t < k; t++) {
            double g = m->G[0][i * m->K[0] + idx[0][t]] * m->G[1][j * K1 + idx[1][t]] * m->G[2][l * K2 + idx[2][t]];
            for (int s = 0; s < t; s++) g -= row[s] * w->L[(size_t)t * MAXT + s];
            row[t] = g / w->L[(size_t)t * MAXT + t];
            diag -= row[t] * row[t];
        }
        if (diag <= 1e-7) continue;          /* numerically dependent on the support: never pick it again */
        row[k] = sqrt(diag);
        idx[0][k] = (uint8_t)i; idx[1][k] = (uint8_t)j; idx[2][k] = (uint8_t)l; c0s[k] = w->C0[best]; k++;
        for (int t = 0; t < k; t++) { double s = c0s[t]; for (int u = 0; u < t; u++) s -= w->L[(size_t)t * MAXT + u] * y[u]; y[t] = s / w->L[(size_t)t * MAXT + t]; }
        for (int t = k - 1; t >= 0; t--) { double s = y[t]; for (int u = t + 1; u < k; u++) s -= w->L[(size_t)u * MAXT + t] * coef[u]; coef[t] = s / w->L[(size_t)t * MAXT + t]; }
        double fit = 0; for (int t = 0; t < k; t++) fit += coef[t] * c0s[t];
        if (energy - fit + k * m->step * m->step / 12.0 <= budget) break;
        memcpy(w->C, w->C0, (size_t)m->K3 * sizeof(double));
        for (int t = 0; t < k; t++)
            for (int a = 0; a < m->K[0]; a++)
                for (int b = 0; b < K1; b++) {
                    double s = coef[t] * m->G[0][a * m->K[0] + idx[0][t]] * m->G[1][b * K1 + idx[1][t]];
                    double *to = w->C + (size_t)(a * K1 + b) * K2; const double *g = m->G[2] + (size_t)idx[2][t] * K2;
                    for (int c = 0; c < K2; c++) to[c] -= s * g[c];
                }
    }
    return k;
}

/* overcomplete DCT: atom 0 is the constant, the rest sweep the frequencies */
static void dct_init(Model *m) {
    for (int n = 0; n < 3; n++)
        for (int k = 0; k < m->K[n]; k++) {
            double *d = m->D[n] + k * m->B[n], mean = 0, norm = 0;
            for (int b = 0; b < m->B[n]; b++) { d[b] = cos(M_PI * (b + 0.5) * k / m->K[n]); mean += d[b]; }
            mean /= m->B[n];
            for (int b = 0; b < m->B[n]; b++) { if (k) d[b] -= mean; norm += d[b] * d[b]; }
            norm = sqrt(norm);
            if (norm < 1e-9) { memset(d, 0, (size_t)m->B[n] * sizeof(double)); d[k % m->B[n]] = 1; continue; }
            for (int b = 0; b < m->B[n]; b++) d[b] /= norm;
        }
    grams(m);
}

#define TRAIN_BLOCKS 1024
#define TRAIN_TERMS 16

/* alternate: sparse code a sample of blocks, then refit every atom of every mode against the residual that still includes it */
static int train(Model *m, Work *w, const uint8_t *data, int iters) {
    uint64_t ns = m->nblocks < TRAIN_BLOCKS ? m->nblocks : TRAIN_BLOCKS;
    double *X = malloc(ns * m->M * sizeof(double)), *R = malloc(ns * m->M * sizeof(double)), *coef = malloc(ns * TRAIN_TERMS * sizeof(double));
    uint8_t *ix = malloc(ns * TRAIN_TERMS * 3), *cnt = malloc(ns);
    int rc = X && R && coef && ix && cnt ? MRTD_OK : MRTD_MEM;
    int64_t off[MAXM]; uint64_t got = 0;
    for (uint64_t s = 0; rc == MRTD_OK && s < ns; s++) {
        int finite, valid = block_map(m, s * m->nblocks / ns, off);
        block_load(m, data, off, X + got * m->M, &finite);
        if (finite && valid) got++;
    }
    int kt = m->kmax < TRAIN_TERMS ? m->kmax : TRAIN_TERMS;
    for (int it = 0; rc == MRTD_OK && got && it < iters; it++) {
        uint64_t worst = 0; double worst_e = -1;
        for (uint64_t s = 0; s < got; s++) {
            uint8_t *id[3] = {ix + s * TRAIN_TERMS * 3, ix + s * TRAIN_TERMS * 3 + TRAIN_TERMS, ix + s * TRAIN_TERMS * 3 + 2 * TRAIN_TERMS};
            double *c = coef + s * TRAIN_TERMS, *r = R + s * m->M, e = 0;
            cnt[s] = (uint8_t)omp(m, w, X + s * m->M, m->tol * m->tol * m->M, kt, id, c);
            memcpy(r, X + s * m->M, (size_t)m->M * sizeof(double));
            for (int t = 0; t < cnt[s]; t++) add_term(m, r, -c[t], id[0][t], id[1][t], id[2][t]);
            for (int p = 0; p < m->M; p++) e += r[p] * r[p];
            if (e > worst_e) { worst_e = e; worst = s; }
        }
        for (int n = 0; n < 3; n++) {
            if (m->B[n] == 1) continue;
            int o1 = n == 0 ? 1 : 0, o2 = n == 2 ? 1 : 2;
            int stride[3] = {m->B[1] * m->B[2], m->B[2], 1};
            for (int a = 0; a < m->K[n]; a++) {
                double sum[MAXB] = {0}, old[MAXB], *d = m->D[n] + a * m->B[n], norm = 0;
                memcpy(old, d, (size_t)m->B[n] * sizeof(double));
                int uses = 0;
                for (uint64_t s = 0; s < got; s++)
                    for (int t = 0; t < cnt[s]; t++) {
                        uint8_t *id = ix + s * TRAIN_TERMS * 3;
                        if (id[n * TRAIN_TERMS + t] != a) continue;
                        const double *u = m->D[o1] + id[o1 * TRAIN_TERMS + t] * m->B[o1], *v = m->D[o2] + id[o2 * TRAIN_TERMS + t] * m->B[o2], *r = R + s * m->M;
                        double c = coef[s * TRAIN_TERMS + t], uu = 0, vv = 0;
                        for (int i = 0; i < m->B[o1]; i++) uu += u[i] * u[i];
                        for (int i = 0; i < m->B[o2]; i++) vv += v[i] * v[i];
                        for (int b = 0; b < m->B[n]; b++) {
                            double z = 0;
                            for (int i = 0; i < m->B[o1]; i++) for (int j = 0; j < m->B[o2]; j++) z += r[b * stride[n] + i * stride[o1] + j * stride[o2]] * u[i] * v[j];
                            sum[b] += c * (z + c * old[b] * uu * vv);
                        }
                        uses++;
                    }
                for (int b = 0; b < m->B[n]; b++) norm += sum[b] * sum[b];
                norm = sqrt(norm);
                if (!uses || norm < 1e-12) {         /* unused atom: take the strongest fibre of the worst block */
                    const double *r = R + worst * m->M; double best = 0; int at = 0;
                    for (int p = 0; p < m->M; p++) if (fabs(r[p]) > best) { best = fabs(r[p]); at = p; }
                    int b0 = at / stride[n] % m->B[n], base = at - b0 * stride[n];
                    norm = 0;
                    for (int b = 0; b < m->B[n]; b++) { sum[b] = r[base + b * stride[n]]; norm += sum[b] * sum[b]; }
                    norm = sqrt(norm); worst = (worst + 97) % got;
                    if (norm < 1e-12) continue;
                    for (int b = 0; b < m->B[n]; b++) d[b] = sum[b] / norm;
                    continue;
                }
                for (int b = 0; b < m->B[n]; b++) d[b] = sum[b] / norm;
                for (uint64_t s = 0; s < got; s++)
                    for (int t = 0; t < cnt[s]; t++) {
                        uint8_t *id = ix + s * TRAIN_TERMS * 3;
                        if (id[n * TRAIN_TERMS + t] != a) continue;
                        const double *u = m->D[o1] + id[o1 * TRAIN_TERMS + t] * m->B[o1], *v = m->D[o2] + id[o2 * TRAIN_TERMS + t] * m->B[o2];
                        double c = coef[s * TRAIN_TERMS + t], *r = R + s * m->M;
                        for (int b = 0; b < m->B[n]; b++)
                            for (int i = 0; i < m->B[o1]; i++)
                                for (int j = 0; j < m->B[o2]; j++) r[b * stride[n] + i * stride[o1] + j * stride[o2]] += c * (old[b] - d[b]) * u[i] * v[j];
                    }
            }
        }
        grams(m);
    }
    free(X); free(R); free(coef); free(ix); free(cnt);
    return rc;
}

/* the decoded block in the tensor's dtype, M values; the encoder checks the bound on exactly these bytes */
static void reconstruct(const Model *m, int k, uint8_t *const idx[3], const int32_t *q, double *x, uint8_t *out) {
    memset(x, 0, (size_t)m->M * sizeof(double));
    for (int t = 0; t < k; t++) add_term(m, x, q[t] * m->step, idx[0][t], idx[1][t], idx[2][t]);
    for (int p = 0; p < m->M; p++) put_val(out + (size_t)p * m->es, m->dtype, x[p]);
}

typedef struct { uint8_t *p; size_t n, cap; } Buf;
static int buf_add(Buf *b, const void *src, size_t n) {
    if (b->n + n > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 4096; while (cap < b->n + n) cap *= 2;
        uint8_t *p = realloc(b->p, cap); if (!p) return MRTD_MEM;
        b->p = p; b->cap = cap;
    }
    if (n) memcpy(b->p + b->n, src, n);
    b->n += n; return MRTD_OK;
}

static double direct_step(const Model *m, int mode) { return DIRECT_STEP[mode - DIRECT_FIRST] * m->tol; }

static int put_varint(Buf *b, int32_t q) {
    uint32_t z = ((uint32_t)q << 1) ^ (uint32_t)(q >> 31); uint8_t v[5]; int len = 0;
    do { v[len] = z & 127; z >>= 7; if (z) v[len] |= 128; len++; } while (z);
    return buf_add(b, v, (size_t)len);
}

/* rough size in bits of one coded value */
static double cost_bits(int32_t q) { return q == 0 ? 1.0 : 2.0 * log2(fabs((double)q) + 1) + 2.0; }

/* code one block: counts, indices, coefficients or the verbatim values go to the chunk's streams */
static int encode_block(const Model *m, Work *w, const uint8_t *data, uint64_t block, Buf s[6]) {
    int64_t off[MAXM]; double x[MAXM], coef[MAXT], tmp[MAXM]; int32_t q[MAXT], dq[MAXM];
    uint8_t ib[3][MAXT], *idx[3] = {ib[0], ib[1], ib[2]}, rec[MAXM * 8];
    int finite, valid = block_map(m, block, off);
    block_load(m, data, off, x, &finite);
    double limit = m->tol * m->tol * valid;
    /* plain quantisation first: it is the cost the terms have to beat */
    int direct = 0; double direct_cost = 8.0 * m->M * m->es;
    for (int mode = DIRECT_FIRST + 4; finite && !direct && mode >= DIRECT_FIRST; mode--) {   /* widest step that holds */
        double step = direct_step(m, mode), bits = 0, err = 0;
        int p = 0;
        for (; p < m->M; p++) {
            double v = nearbyint(x[p] / step);
            if (fabs(v) > 1e9) break;
            dq[p] = (int32_t)v; bits += cost_bits(dq[p]);
            put_val(rec + (size_t)p * m->es, m->dtype, dq[p] * step);
            if (off[p] >= 0) { double e = get_val(rec + (size_t)p * m->es, m->dtype) - get_val(data + (size_t)off[p] * m->es, m->dtype); err += e * e; }
        }
        if (p == m->M && err <= limit && bits < direct_cost) { direct = mode; direct_cost = bits; }
    }
    double term_bits = log2((double)m->K[0]) + log2((double)m->K[1]) + log2((double)m->K[2]) + 6.0;
    int kmax = (int)(direct_cost / term_bits) + 1; if (kmax > m->kmax) kmax = m->kmax;
    double budget = m->tol * m->tol * m->M;
    for (int attempt = 0; finite && attempt < 3; attempt++, budget *= 0.6) {
        int k = omp(m, w, x, budget, kmax, idx, coef), n = 0; double bits = 0;
        for (int t = 0; t < k; t++) {
            double v = nearbyint(coef[t] / m->step);
            if (fabs(v) > 1e9) { n = -1; break; }
            if (v != 0) { ib[0][n] = ib[0][t]; ib[1][n] = ib[1][t]; ib[2][n] = ib[2][t]; q[n++] = (int32_t)v; bits += term_bits - 6.0 + cost_bits((int32_t)v); }
        }
        if (n < 0 || bits >= direct_cost) break;
        reconstruct(m, n, idx, q, tmp, rec);
        double err = 0;
        for (int p = 0; p < m->M; p++) if (off[p] >= 0) { double e = get_val(rec + (size_t)p * m->es, m->dtype) - get_val(data + (size_t)off[p] * m->es, m->dtype); err += e * e; }
        if (!(err <= limit)) { if (k == kmax) break; continue; }
        uint8_t c = (uint8_t)n;
        int rc = buf_add(&s[0], &c, 1);
        for (int d = 0; d < 3 && !rc; d++) rc = buf_add(&s[1 + d], ib[d], (size_t)n);
        for (int t = 0; t < n && !rc; t++) rc = put_varint(&s[4], q[t]);
        return rc;
    }
    if (direct) {
        uint8_t c = (uint8_t)direct;
        int rc = buf_add(&s[0], &c, 1);
        double step = direct_step(m, direct);
        for (int p = 0; p < m->M && !rc; p++) rc = put_varint(&s[4], (int32_t)nearbyint(x[p] / step));
        return rc;
    }
    uint8_t c = RAW, zero[8] = {0};
    int rc = buf_add(&s[0], &c, 1);
    for (int p = 0; p < m->M && !rc; p++) rc = buf_add(&s[5], off[p] >= 0 ? data + (size_t)off[p] * m->es : zero, (size_t)m->es);
    return rc;
}

static void wr(uint8_t **p, const void *v, size_t n) { memcpy(*p, v, n); *p += n; }

API void mrtd_free(void *p) { free(p); }

/* tol = RMSE bound, > 0. block/atoms: 3 entries for the last three axes (0 = default). iters: dictionary updates */
API int mrtd_encode(const void *data, size_t nbytes, int dtype, int rank, const uint64_t *shape, double tol,
                    const int *block, const int *atoms, int iters, int level, int coder, uint8_t **out, size_t *out_len) {
    if (!data || !shape || !out || !out_len || dtype < 0 || dtype > 11 || !DSIZE[dtype] || rank < 1 || rank > MAXR || !(tol > 0) || !isfinite(tol) || coder < VENT_AUTO || coder > VENT_PALETTE) return MRTD_ARG;
    Model *m = calloc(1, sizeof(*m));
    if (!m) return MRTD_MEM;
    m->dtype = dtype; m->rank = rank; m->es = DSIZE[dtype]; m->tol = tol; m->step = 2.0 * tol;
    memcpy(m->shape, shape, (size_t)rank * 8);
    int rc = MRTD_OK, modes = rank < 3 ? rank : 3;
    static const int DEF[3][3] = {{1, 1, 64}, {1, 16, 16}, {4, 8, 8}};
    for (int n = 0; n < 3; n++) {
        int d = rank - 3 + n, b = block && block[n] > 0 ? block[n] : DEF[modes - 1][n];
        if (d < 0) b = 1;
        else if ((uint64_t)b > shape[d]) b = (int)shape[d];
        int k = atoms && atoms[n] > 0 ? atoms[n] : 2 * b;
        if (b < 1 || b > MAXB) rc = MRTD_ARG;
        m->B[n] = b; m->K[n] = b == 1 ? 1 : k > MAXK ? MAXK : k;
    }
    if (!rc && (long)m->B[0] * m->B[1] * m->B[2] > MAXM) rc = MRTD_ARG;
    if (!rc) rc = geometry(m) ? MRTD_ARG : MRTD_OK;
    if (!rc && m->nelem * (uint64_t)m->es != nbytes) rc = MRTD_ARG;
    Work w = {0}; Buf body = {0}, s[6] = {{0}};
    uint64_t *lens = NULL; uint32_t nchunks = 0; uint8_t *dictz = NULL; size_t dictz_len = 0;
    if (!rc) {
        /* a term costs about 3 index bytes and 1-2 coefficient bytes: past this many a verbatim block is smaller */
        long k = (long)m->M * m->es / 4; m->kmax = k > MAXT ? MAXT : k < 1 ? 1 : (int)k; if (m->kmax > m->M) m->kmax = m->M;
        m->per_chunk = CHUNK_BLOCKS;
        rc = work_init(&w);
    }
    if (!rc) { dct_init(m); rc = train(m, &w, data, iters < 0 ? 6 : iters > 50 ? 50 : iters); }
    int zl = level <= 0 ? 9 : level > 19 ? 19 : level;
    if (!rc) {  /* quantise the dictionaries first: every block is coded against exactly what the reader will see */
        Buf dict = {0};
        for (int n = 0; n < 3 && !rc; n++)
            for (int i = 0; i < m->K[n] * m->B[n] && !rc; i++) {
                int16_t v = (int16_t)nearbyint(clampd(m->D[n][i], -1, 1) * 32767); m->D[n][i] = v / 32767.0;
                rc = buf_add(&dict, &v, 2);
            }
        grams(m);
        if (!rc && !(dictz = malloc(ZSTD_compressBound(dict.n)))) rc = MRTD_MEM;
        if (!rc) { dictz_len = ZSTD_compress(dictz, ZSTD_compressBound(dict.n), dict.p, dict.n, zl); if (ZSTD_isError(dictz_len)) rc = MRTD_MEM; }
        free(dict.p);
    }
    if (!rc) {
        nchunks = (uint32_t)((m->nblocks + m->per_chunk - 1) / m->per_chunk);
        if (!(lens = malloc((size_t)nchunks * 8))) rc = MRTD_MEM;
    }
    for (uint32_t c = 0; !rc && c < nchunks; c++) {
        for (int i = 0; i < 6; i++) s[i].n = 0;
        for (uint64_t b = (uint64_t)c * m->per_chunk; !rc && b < m->nblocks && b < (uint64_t)(c + 1) * m->per_chunk; b++)
            rc = encode_block(m, &w, data, b, s);
        if (!rc) rc = buf_add(&s[1], s[2].p, s[2].n);          /* the three index streams share one coder */
        if (!rc) rc = buf_add(&s[1], s[3].p, s[3].n);
        if (rc) break;
        const Buf *part[4] = {&s[0], &s[1], &s[4], &s[5]};
        uint8_t *blob[4] = {NULL}; size_t bn[4] = {0}; uint32_t head[4];
        for (int i = 0; !rc && i < 4; i++) {
            if (vent_compress(part[i]->p, part[i]->n, coder, zl, &blob[i], &bn[i]) != VENT_OK) rc = MRTD_MEM;
            head[i] = (uint32_t)bn[i];
        }
        size_t before = body.n;
        if (!rc) rc = buf_add(&body, head, sizeof(head));
        for (int i = 0; i < 4; i++) { if (!rc) rc = buf_add(&body, blob[i], bn[i]); free(blob[i]); }
        lens[c] = body.n - before;
    }
    if (!rc) {
        size_t head = 4 + 1 + 1 + 2 + 4 + 12 + 16 + (size_t)rank * 8 + 8 + (size_t)nchunks * 8, total = head + dictz_len + body.n;
        uint8_t *a = malloc(total), *p = a;
        if (!a) rc = MRTD_MEM;
        else {
            uint8_t u8[2] = {(uint8_t)dtype, (uint8_t)rank}; uint16_t km = (uint16_t)m->kmax, v16; uint32_t dl = (uint32_t)dictz_len;
            wr(&p, "MRT1", 4); wr(&p, u8, 2); wr(&p, &km, 2); wr(&p, &m->per_chunk, 4);
            for (int n = 0; n < 3; n++) { v16 = (uint16_t)m->B[n]; wr(&p, &v16, 2); }
            for (int n = 0; n < 3; n++) { v16 = (uint16_t)m->K[n]; wr(&p, &v16, 2); }
            wr(&p, &m->step, 8); wr(&p, &m->tol, 8); wr(&p, m->shape, (size_t)rank * 8);
            wr(&p, &dl, 4); wr(&p, &nchunks, 4); wr(&p, lens, (size_t)nchunks * 8);
            wr(&p, dictz, dictz_len); if (body.n) wr(&p, body.p, body.n);
            *out = a; *out_len = total;
        }
    }
    for (int i = 0; i < 6; i++) free(s[i].p);
    free(body.p); free(lens); free(dictz); work_free(&w); free(m);
    return rc;
}

typedef struct {
    Model m;
    const uint8_t *buf;
    uint32_t nchunks;
    uint64_t *at;          /* nchunks + 1 offsets into buf */
} Reader;

static void reader_free(Reader *r) { if (r) { free(r->at); free(r); } }

static int reader_open(const uint8_t *buf, size_t len, Reader **out) {
    const size_t fixed = 4 + 1 + 1 + 2 + 4 + 12 + 16;
    if (!buf || len < fixed || memcmp(buf, "MRT1", 4)) return MRTD_FORMAT;
    Reader *r = calloc(1, sizeof(*r));
    if (!r) return MRTD_MEM;
    Model *m = &r->m; uint16_t v16; uint32_t dict_len = 0; const uint8_t *p = buf + 4;
    m->dtype = p[0]; m->rank = p[1]; p += 2;
    memcpy(&v16, p, 2); m->kmax = v16; p += 2;
    memcpy(&m->per_chunk, p, 4); p += 4;
    for (int n = 0; n < 3; n++) { memcpy(&v16, p, 2); m->B[n] = v16; p += 2; }
    for (int n = 0; n < 3; n++) { memcpy(&v16, p, 2); m->K[n] = v16; p += 2; }
    memcpy(&m->step, p, 8); p += 8; memcpy(&m->tol, p, 8); p += 8;
    int rc = m->dtype > 11 || !DSIZE[m->dtype] || m->rank < 1 || m->rank > MAXR || m->kmax < 1 || m->kmax > MAXT ||
             m->per_chunk < 1 || m->per_chunk > CHUNK_BLOCKS || !(m->step > 0) || !isfinite(m->step) ? MRTD_FORMAT : MRTD_OK;
    for (int n = 0; n < 3 && !rc; n++) if (m->B[n] < 1 || m->B[n] > MAXB || m->K[n] < 1 || m->K[n] > MAXK) rc = MRTD_FORMAT;
    if (!rc && ((long)m->B[0] * m->B[1] * m->B[2] > MAXM || len - fixed < (size_t)m->rank * 8 + 8)) rc = MRTD_FORMAT;
    if (!rc) {
        m->es = DSIZE[m->dtype];
        memcpy(m->shape, p, (size_t)m->rank * 8); p += (size_t)m->rank * 8;
        memcpy(&dict_len, p, 4); memcpy(&r->nchunks, p + 4, 4); p += 8;
        rc = geometry(m);
    }
    if (!rc && (r->nchunks != (m->nblocks + m->per_chunk - 1) / m->per_chunk || r->nchunks > (size_t)(buf + len - p) / 8)) rc = MRTD_FORMAT;
    if (!rc && !(r->at = malloc(((size_t)r->nchunks + 1) * 8))) rc = MRTD_MEM;
    if (!rc) {
        const uint8_t *lens = p; p += (size_t)r->nchunks * 8;
        if (dict_len > (size_t)(buf + len - p)) rc = MRTD_FORMAT;
        else {
            r->at[0] = (uint64_t)(p - buf) + dict_len;
            for (uint32_t c = 0; c < r->nchunks && !rc; c++) {
                uint64_t n; memcpy(&n, lens + 8 * (size_t)c, 8);
                if (n > len - r->at[c]) rc = MRTD_FORMAT; else r->at[c + 1] = r->at[c] + n;
            }
            if (!rc && r->at[r->nchunks] != len) rc = MRTD_FORMAT;   /* no bytes after the last chunk */
        }
    }
    if (!rc) {
        int16_t raw[3 * MAXK * MAXB]; size_t want = 0;
        for (int n = 0; n < 3; n++) want += (size_t)m->K[n] * m->B[n] * 2;
        if (ZSTD_getFrameContentSize(p, dict_len) != want || ZSTD_decompress(raw, sizeof(raw), p, dict_len) != want) rc = MRTD_FORMAT;
        else for (int n = 0, o = 0; n < 3; n++) for (int i = 0; i < m->K[n] * m->B[n]; i++) m->D[n][i] = raw[o++] / 32767.0;
    }
    r->buf = buf;
    if (rc) { reader_free(r); return rc; }
    *out = r;
    return MRTD_OK;
}

typedef struct {
    uint8_t *raw; const uint8_t *cnt, *idx[3], *coef, *end, *verbatim;
    uint32_t nb, id;
    uint32_t term[CHUNK_BLOCKS], vb[CHUNK_BLOCKS];   /* first term and verbatim ordinal of each block */
    size_t coef_at[CHUNK_BLOCKS];
} Chunk;

static int chunk_load(const Reader *r, uint32_t id, Chunk *c) {
    const Model *m = &r->m;
    free(c->raw); c->raw = NULL; c->id = UINT32_MAX;
    const uint8_t *src = r->buf + r->at[id]; size_t n = (size_t)(r->at[id + 1] - r->at[id]);
    uint64_t left = m->nblocks - (uint64_t)id * m->per_chunk;
    c->nb = left < m->per_chunk ? (uint32_t)left : m->per_chunk;
    size_t most = (size_t)c->nb * (1 + (size_t)m->M * 8 + (size_t)m->kmax * 8), size = 0;
    uint32_t len[4]; uint64_t part[4];
    if (n < sizeof(len)) return MRTD_FORMAT;
    memcpy(len, src, sizeof(len));
    const uint8_t *at = src + sizeof(len); size_t left_bytes = n - sizeof(len);
    for (int i = 0; i < 4; i++) {
        if (len[i] > left_bytes || vent_size(at, len[i], &part[i]) != VENT_OK || part[i] > most - size) return MRTD_FORMAT;
        size += (size_t)part[i]; at += len[i]; left_bytes -= len[i];
    }
    if (left_bytes || size < c->nb || part[0] != c->nb) return MRTD_FORMAT;
    if (!(c->raw = malloc(size))) return MRTD_MEM;
    at = src + sizeof(len);
    for (size_t i = 0, to = 0; i < 4; to += (size_t)part[i], at += len[i], i++)
        if (vent_decompress(at, len[i], c->raw + to, (size_t)part[i]) != VENT_OK) return MRTD_FORMAT;
    size_t T = 0, V = 0, block_bytes = (size_t)m->M * m->es;
    c->cnt = c->raw;
    for (uint32_t b = 0; b < c->nb; b++) {
        c->term[b] = (uint32_t)T; c->vb[b] = (uint32_t)V;
        if (c->cnt[b] == RAW) V++;
        else if (c->cnt[b] >= DIRECT_FIRST) continue;
        else if (c->cnt[b] > m->kmax) return MRTD_FORMAT;
        else T += c->cnt[b];
    }
    if (V * block_bytes > size - c->nb || 3 * T > size - c->nb - V * block_bytes) return MRTD_FORMAT;
    for (int d = 0; d < 3; d++) {
        c->idx[d] = c->raw + c->nb + (size_t)d * T;
        for (size_t t = 0; t < T; t++) if (c->idx[d][t] >= m->K[d]) return MRTD_FORMAT;
    }
    c->coef = c->raw + c->nb + 3 * T; c->end = c->raw + size - V * block_bytes; c->verbatim = c->end;
    const uint8_t *p = c->coef;
    for (uint32_t b = 0; b < c->nb; b++) {
        c->coef_at[b] = (size_t)(p - c->coef);
        int nv = c->cnt[b] == RAW ? 0 : c->cnt[b] >= DIRECT_FIRST ? m->M : c->cnt[b];
        for (int t = 0; t < nv; t++) {
            int len = 0;
            do { if (p >= c->end || len == 5) return MRTD_FORMAT; len++; } while (*p++ & 128);
        }
    }
    if (p != c->end) return MRTD_FORMAT;
    c->id = id;
    return MRTD_OK;
}

static int32_t get_varint(const uint8_t **p) { /* chunk_load has checked every length */
    uint32_t z = 0; int shift = 0;
    do { z |= (uint32_t)(**p & 127) << shift; shift += 7; } while (*(*p)++ & 128);
    return (int32_t)(z >> 1) ^ -(int32_t)(z & 1);
}

static void decode_block(const Model *m, const Chunk *c, uint32_t b, double *x, uint8_t *out) {
    if (c->cnt[b] == RAW) { memcpy(out, c->verbatim + (size_t)c->vb[b] * m->M * m->es, (size_t)m->M * m->es); return; }
    const uint8_t *p = c->coef + c->coef_at[b];
    if (c->cnt[b] >= DIRECT_FIRST) {
        double step = direct_step(m, c->cnt[b]);
        for (int e = 0; e < m->M; e++) put_val(out + (size_t)e * m->es, m->dtype, get_varint(&p) * step);
        return;
    }
    uint8_t *idx[3] = {(uint8_t *)c->idx[0] + c->term[b], (uint8_t *)c->idx[1] + c->term[b], (uint8_t *)c->idx[2] + c->term[b]};
    int32_t q[MAXT];
    for (int t = 0; t < c->cnt[b]; t++) q[t] = get_varint(&p);
    reconstruct(m, c->cnt[b], idx, q, x, out);
}

API int mrtd_info(const uint8_t *buf, size_t len, int *dtype, int *rank, uint64_t *shape8, double *tol) {
    Reader *r = NULL;
    int rc = reader_open(buf, len, &r);
    if (rc) return rc;
    *dtype = r->m.dtype; *rank = r->m.rank; *tol = r->m.tol;
    for (int d = 0; d < MAXR; d++) shape8[d] = d < r->m.rank ? r->m.shape[d] : 0;
    reader_free(r);
    return MRTD_OK;
}

/* the box [start, start + count) into out (row major, count[] shaped); only the chunks it touches are decompressed */
API int mrtd_read(const uint8_t *buf, size_t len, const uint64_t *start, const uint64_t *count, void *out, size_t out_nbytes) {
    Reader *r = NULL;
    int rc = reader_open(buf, len, &r);
    if (rc) return rc;
    const Model *m = &r->m;
    uint64_t ostride[MAXR], lo[MAXR], hi[MAXR], g[MAXR], total = 1, nb = 1;
    for (int d = m->rank - 1; d >= 0 && !rc; d--) {
        if (count[d] == 0 || start[d] >= m->shape[d] || count[d] > m->shape[d] - start[d]) { rc = MRTD_ARG; break; }
        ostride[d] = total; total *= count[d];
        lo[d] = start[d] / block_dim(m, d); hi[d] = (start[d] + count[d] - 1) / block_dim(m, d);
        g[d] = lo[d]; nb *= hi[d] - lo[d] + 1;
    }
    if (!rc && total * (uint64_t)m->es != out_nbytes) rc = MRTD_ARG;
    Chunk *c = rc ? NULL : calloc(1, sizeof(*c));
    if (!rc && !c) rc = MRTD_MEM;
    if (c) c->id = UINT32_MAX;
    int64_t off[MAXM]; double x[MAXM]; uint8_t tmp[MAXM * 8];
    for (uint64_t it = 0; !rc && it < nb; it++) {
        uint64_t block = 0;
        for (int d = 0; d < m->rank; d++) block = block * m->grid[d] + g[d];
        uint32_t id = (uint32_t)(block / m->per_chunk);
        if (c->id != id) rc = chunk_load(r, id, c);
        if (rc) break;
        decode_block(m, c, (uint32_t)(block % m->per_chunk), x, tmp);
        block_map(m, block, off);
        for (int p = 0; p < m->M; p++) {
            if (off[p] < 0) continue;
            uint64_t rest = (uint64_t)off[p], to = 0; int inside = 1;
            for (int d = 0; d < m->rank; d++) {
                uint64_t i = rest / m->stride[d]; rest %= m->stride[d];
                if (i < start[d] || i - start[d] >= count[d]) { inside = 0; break; }
                to += (i - start[d]) * ostride[d];
            }
            if (inside) memcpy((uint8_t *)out + to * m->es, tmp + (size_t)p * m->es, (size_t)m->es);
        }
        for (int d = m->rank - 1; d >= 0; d--) { if (g[d] < hi[d]) { g[d]++; break; } g[d] = lo[d]; }
    }
    if (c) { free(c->raw); free(c); }
    reader_free(r);
    return rc;
}
