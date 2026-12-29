/* kernels/cpu/wave.h: back from the frequencies of pictures and sound (SPEC: spectrum tables) to values, in whole numbers. Included several times, as loops.h; V(mix) is there
 * already, by hand where the processor has an instruction for sums of two products of 16 bits. Part of vcol.c. */

/* one block of n x n (4 to 32); q: rows of frequencies, those from top on are 0, all within 16 bits. across[y * n + k]: wave k at place y; pairs: waves k and k + 1 side by side.
 * The caller knows that the sums fit into 32 bits. 0: a value between the two steps has more than 16 bits, z holds nothing of use */
static int V(wave)(int32_t *restrict z, const int32_t *restrict q, const int16_t *pairs, const int16_t *across, unsigned n, unsigned top) {
    int16_t two[32 * 32], w[32 * 32]; int32_t t[32]; uint32_t far = 0;
    top = (top + 1) & ~1u;
    for (unsigned k = 0; k < top; k += 2) for (unsigned u = 0; u < n; u++) { two[k * n + 2 * u] = (int16_t)q[k * n + u]; two[k * n + 2 * u + 1] = (int16_t)q[(k + 1) * n + u]; }
    for (unsigned y = 0; y < n; y++) {
        V(mix)(t, two, across + y * n, top, n);
        for (unsigned u = 0; u < n; u++) { const int32_t v = (t[u] + 512) >> 10; far |= (uint32_t)v + 32768; w[y * n + u] = (int16_t)v; }
    }
    if (far >> 16) return 0;
    for (unsigned y = 0; y < n; y++) V(mix)(z + y * n, pairs, w + y * n, n, n);
    for (unsigned x = 0; x < n * n; x++) z[x] = (z[x] + (1 << 18)) >> 19;
    return 1;
}
/* out[x] = (al + bl + 4096 * (ah + bh) + 32768) >> 16: the second half of one block of sound and the first half of the next, each as two sums */
static void V(overlap)(int32_t *restrict out, const int32_t *al, const int32_t *ah, const int32_t *bl, const int32_t *bh, uint64_t n) {
    for (uint64_t x = 0; x < n; x++) out[x] = (ah[x] + bh[x] + ((al[x] + bl[x] + 32768) >> 12)) >> 4;
}
/* whole numbers as samples: 8 or 16 bits, the nearest that there is; without a sign their middle is 0 */
static void V(samples)(uint8_t *restrict out, const int32_t *restrict x, uint64_t n, unsigned w, int sign) {
    if (w == 1 && !sign) for (uint64_t k = 0; k < n; k++) { const int32_t v = x[k] + 128; out[k] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }
    else if (w == 1) for (uint64_t k = 0; k < n; k++) { const int32_t v = x[k]; out[k] = (uint8_t)(v < -128 ? -128 : v > 127 ? 127 : v); }
    else { const int32_t mid = sign ? 0 : 32768, lo = mid - 32768, hi = mid + 32767; for (uint64_t k = 0; k < n; k++) { const int32_t v = x[k] + mid; const uint16_t u = (uint16_t)(v < lo ? lo : v > hi ? hi : v); memcpy(out + 2 * k, &u, 2); } }
}
/* n pixels: Y Co Cg -> R G B, in place. No value is beyond 2^28 */
static void V(colors)(int32_t *s, uint64_t n) {
    for (uint64_t i = 0; i < 3 * n; i += 3) { const int32_t a = s[i] - (s[i + 2] >> 1), g = s[i + 2] + a, b = a - (s[i + 1] >> 1); s[i] = b + s[i + 1]; s[i + 1] = g; s[i + 2] = b; }
}
static void V(waves)(VKernels *k) { k->mix = V(mix); k->wave = V(wave); k->overlap = V(overlap); k->samples = V(samples); k->colors = V(colors); }
