/* kernels/cpu/loops.h: kernels that a compiler can do many values of at a time by itself, when it is told to try. Included several times: V(name) names the functions of one version,
 * and what is set around the #include says for which processor. Part of vcol.c. */

#define BY_WIDTH_(w, LOOP) do { if ((w) == 1) LOOP(uint8_t, int8_t) else if ((w) == 2) LOOP(uint16_t, int16_t) else if ((w) == 4) LOOP(uint32_t, int32_t) else LOOP(uint64_t, int64_t) } while (0)
#define GET(T, name, p, k) T name; memcpy(&name, (p) + (k) * sizeof(T), sizeof(T))
#define PUT(p, k, v) memcpy((p) + (k) * sizeof(v), &(v), sizeof(v))

static void V(add)(uint8_t *restrict o, const uint8_t *restrict x, uint64_t n, unsigned w, uint64_t c) {
#define LOOP(T, S) { const T q = (T)c; for (uint64_t k = 0; k < n; k++) { GET(T, v, x, k); v = (T)(v + q); PUT(o, k, v); } }
    BY_WIDTH_(w, LOOP);
#undef LOOP
}
/* 1u keeps products of short numbers unsigned */
#define WITH(T, D, value) { for (uint64_t k = 0; k < n; k++) { GET(T, a, x, k); GET(D, d, y, k); T v = (T)(value); PUT(o, k, v); } }
#define ANY_D(T, value) { if (dw == 1) WITH(T, int8_t, value) else if (dw == 2) WITH(T, int16_t, value) else if (dw == 4) WITH(T, int32_t, value) else WITH(T, int64_t, value) }
static void V(patch)(uint8_t *restrict o, const uint8_t *restrict x, const uint8_t *restrict y, uint64_t n, unsigned w, unsigned dw, uint64_t step) {
#define LOOP(T, S) { const T q = (T)step; ANY_D(T, a + 1u * q * (T)d) }
    BY_WIDTH_(w, LOOP);
#undef LOOP
}
static void V(times)(uint8_t *restrict o, const uint8_t *restrict x, const uint8_t *restrict y, uint64_t n, unsigned w, unsigned dw) {
#define LOOP(T, S) ANY_D(T, 1u * a * (T)d)
    BY_WIDTH_(w, LOOP);
#undef LOOP
}
#undef ANY_D
#undef WITH
static void V(resize)(uint8_t *restrict o, unsigned to, const uint8_t *restrict x, uint64_t n, unsigned w) {
#define TO(T, U) { for (uint64_t k = 0; k < n; k++) { GET(T, v, x, k); U u = (U)v; PUT(o, k, u); } }
#define LOOP(T, S) { if (to == 1) TO(T, uint8_t) else if (to == 2) TO(T, uint16_t) else if (to == 4) TO(T, uint32_t) else TO(T, uint64_t) }
    BY_WIDTH_(w, LOOP);
#undef LOOP
#undef TO
}
static void V(minmax)(const uint8_t *x, uint64_t n, unsigned w, int sign, uint64_t *lo, uint64_t *hi) {
#define MM(T) { GET(T, a, x, 0); T b = a; for (uint64_t k = 0; k < n; k++) { GET(T, v, x, k); a = v < a ? v : a; b = v > b ? v : b; } *lo = (uint64_t)a; *hi = (uint64_t)b; }
#define LOOP(T, S) { if (sign) MM(S) else MM(T) }
    BY_WIDTH_(w, LOOP);
#undef LOOP
#undef MM
}
static uint64_t V(deltas)(uint8_t *restrict o, const uint8_t *restrict x, uint64_t n, unsigned w, int zig) {
    uint64_t top = 0;
#define LOOP(T, S) { T most = 0; \
        if (zig) for (uint64_t k = 0; k + 1 < n; k++) { GET(T, a, x, k); GET(T, b, x, k + 1); T v = (T)(b - a); v = (T)((T)(v << 1) ^ (T)((S)v >> (8 * sizeof v - 1))); PUT(o, k, v); most = v > most ? v : most; } \
        else for (uint64_t k = 0; k + 1 < n; k++) { GET(T, a, x, k); GET(T, b, x, k + 1); T v = (T)(b - a); PUT(o, k, v); most = v > most ? v : most; } \
        top = most; }
    BY_WIDTH_(w, LOOP);
#undef LOOP
    return top;
}
/* in pieces of 128: their sum fits into the narrowest type, and the compiler counts in it */
static uint64_t V(turns)(const uint8_t *x, uint64_t n, unsigned w) {
    uint64_t m = 0;
#define LOOP(T, S) { for (uint64_t k = 1; k < n;) { const uint64_t e = n - k < 128 ? n : k + 128; T s = 0; for (; k < e; k++) { GET(T, a, x, k - 1); GET(T, b, x, k); s = (T)(s + (a != b)); } m += s; } }
    BY_WIDTH_(w, LOOP);
#undef LOOP
    return m;
}
static uint64_t V(nonzero)(const uint8_t *x, uint64_t n, unsigned w) {
    uint64_t m = 0;
#define LOOP(T, S) { for (uint64_t k = 0; k < n;) { const uint64_t e = n - k < 128 ? n : k + 128; T s = 0; for (; k < e; k++) { GET(T, a, x, k); s = (T)(s + (a != 0)); } m += s; } }
    BY_WIDTH_(w, LOOP);
#undef LOOP
    return m;
}
static uint64_t V(total)(const uint8_t *x, uint64_t n, unsigned w) {
    uint64_t m = 0;
#define SUM(T) for (uint64_t k = 0; k < n;) { const uint64_t e = sizeof(T) < 4 && n - k > 4096 ? k + 4096 : sizeof(T) < 4 ? n : k; uint32_t s = 0; for (; k < e; k++) { GET(T, a, x, k); s += a; } m += s; \
        if (sizeof(T) == 4) for (; k < n; k++) { GET(T, a, x, k); m += a; } }
    if (w == 1) SUM(uint8_t) else if (w == 2) SUM(uint16_t) else SUM(uint32_t)
#undef SUM
    return m;
}
static void V(axpy)(double *restrict y, const double *restrict x, double w, uint64_t n) { for (uint64_t k = 0; k < n; k++) y[k] += w * x[k]; }
static void V(loops)(VKernels *k) { k->axpy = V(axpy); k->total = V(total); k->add = V(add); k->patch = V(patch); k->times = V(times); k->resize = V(resize); k->minmax = V(minmax); k->deltas = V(deltas); k->turns = V(turns); k->nonzero = V(nonzero); }
#undef BY_WIDTH_
#undef GET
#undef PUT
