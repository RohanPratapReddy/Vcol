/* kernels/kernel.h: the loops that Vcol spends its time in, once in plain C and again for processors that can do many values at a time. Part of vcol.c.
 *
 * Every version gives the same bytes; plain C is the judge (tests/kernels.c). The rules:
 * - the caller has checked everything. Files from strangers reach these functions, so each comment says how far it reads and writes, and no version goes further
 * - no memory is taken, nothing is locked, no error comes back
 * - data may lie at any address */
#ifndef VCOL_KERNELS_KERNEL_H
#define VCOL_KERNELS_KERNEL_H
#include <stdint.h>
#include <string.h>

/* numbers as the digits of words in a base (codec/program.c, RADIX): n numbers below base, each of them in a word of bits bits (at most 63), top = base^each; x / base = (x * mul >> 64) >> shift */
typedef struct { uint64_t base, n, words, top, mul; unsigned each, bits, shift; } Radix;
typedef struct {
    const char *name;
    /* the rows first + i with lo <= x[i] <= lo + span, rising -> how many. Signed and unsigned are the same here: the difference to lo wraps around. x: n numbers. out: room for n + 8 */
    uint64_t (*range8)(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, uint8_t lo, uint8_t span);
    uint64_t (*range16)(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, uint16_t lo, uint16_t span);
    uint64_t (*range32)(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, uint32_t lo, uint32_t span);
    uint64_t (*range64)(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, uint64_t lo, uint64_t span);
    /* the same with lo <= x[i] <= hi; NaN is never inside */
    uint64_t (*rangef4)(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, float lo, float hi);
    uint64_t (*rangef8)(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, double lo, double hi);
    /* the rows whose number of w bytes (1, 2, 4) is below nyes and has yes[number] = 1; yes holds 0 and 1 */
    uint64_t (*mark)(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, unsigned w, const uint8_t *yes, uint64_t nyes);
    /* out[j * w + k] = plane[k][j]. Bit k of same: plane[k] is one byte for all j. w: 1 to 255. out: n * w bytes, planes: n bytes */
    void (*planes)(uint8_t *out, const uint8_t *const *plane, uint32_t same, uint64_t n, uint32_t w);
    /* n numbers (a multiple of 8) of `bits` bits (1 to 8 * w) as numbers of w bytes (1, 2, 4, 8). Reads up to 9 bytes behind the last number */
    void (*bits)(uint8_t *out, const uint8_t *in, uint64_t n, unsigned bits, unsigned w);
    /* q->each numbers of w bytes from each of `words` words that begin with the first bit of in -> not 0: a word is not below q->top. Every number fits w bytes. Reads up to 9 bytes behind the last
     * word, writes up to 3 numbers behind the last one */
    uint64_t (*radix)(uint8_t *out, const uint8_t *in, uint64_t words, const Radix *q, unsigned w);
    /* out[0] = first, out[i + 1] = out[i] + d[i], in numbers of w bytes. d: n differences of dw bytes, zig: 0, -1, 1, -2 ... as 0, 1, 2, 3. out: n + 1 numbers */
    void (*sums)(uint8_t *out, const uint8_t *d, uint64_t n, uint64_t first, unsigned w, unsigned dw, int zig);
    /* n rows of texts, one after another: row i is value x[i] (a number of w bytes: 1, 2, 4) of a table, value k is data[offsets[k] .. offsets[k + 1]); a row with valid 0 is empty (valid
     * NULL: none). The first begins at out + at; ends[i]: where row i ends -> where the last ends. Reads up to 32 bytes behind the last value of the table, writes up to 32 behind the
     * last byte of the rows */
    uint64_t (*texts)(uint8_t *out, uint64_t at, uint64_t *ends, const uint64_t *offsets, const uint8_t *data, const uint8_t *x, unsigned w, const uint8_t *valid, uint64_t n);
    /* 1: before <= x[0] <= x[1] ... Then every x[i] becomes x[i] - minus. 0: they do not rise, or one is 2^63 or more, and x holds nothing of use */
    int (*ends)(uint64_t *x, uint64_t n, uint64_t before, uint64_t minus);
    /* n signed numbers of 8 bytes / by as floating point numbers of w bytes (8 or 4: the quotient rounded once more) */
    void (*scale)(uint8_t *out, const uint8_t *x, uint64_t n, double by, unsigned w);
    /* the reverse: out[i] = the whole number nearest to x[i] * by, 0 when that is not below 2^53 (numbers of w bytes, 4 or 8, to signed ones of 8) -> how many x[i] are not
     * out[i] / by in every bit */
    uint64_t (*unscale)(uint8_t *out, const uint8_t *x, uint64_t n, double by, unsigned w);
    /* m values of w bytes (1, 2, 4, 8), value j as often as length j says (l bytes: 1, 2, 4), one after another. end: where the last one ends; nothing is written behind it */
    void (*runs)(uint8_t *out, const uint8_t *end, const uint8_t *x, const uint8_t *len, uint64_t m, unsigned w, unsigned l);
    /* loops.h; w: bytes of a number, 1, 2, 4, 8. No output lies on an input */
    void (*add)(uint8_t *out, const uint8_t *x, uint64_t n, unsigned w, uint64_t c);                         /* x[i] + c, wrapping */
    void (*patch)(uint8_t *out, const uint8_t *x, const uint8_t *d, uint64_t n, unsigned w, unsigned dw, uint64_t step);      /* x[i] + step * d[i]; d is signed, of dw bytes */
    void (*times)(uint8_t *out, const uint8_t *x, const uint8_t *d, uint64_t n, unsigned w, unsigned dw);                     /* x[i] * d[i] */
    void (*resize)(uint8_t *out, unsigned to, const uint8_t *x, uint64_t n, unsigned w);                     /* the lowest `to` bytes of unsigned numbers, or zeros in front of them */
    void (*minmax)(const uint8_t *x, uint64_t n, unsigned w, int sign, uint64_t *lo, uint64_t *hi);          /* n > 0. With sign the numbers are signed, and so are lo and hi */
    uint64_t (*deltas)(uint8_t *out, const uint8_t *x, uint64_t n, unsigned w, int zig);                     /* out[i] = x[i + 1] - x[i], n - 1 of them, zig: 0, -1, 1 ... as 0, 1, 2 -> the largest */
    uint64_t (*turns)(const uint8_t *x, uint64_t n, unsigned w);                                             /* how many numbers differ from the one before */
    uint64_t (*total)(const uint8_t *x, uint64_t n, unsigned w);                                             /* the sum of unsigned numbers of 1, 2 or 4 bytes */
    uint64_t (*nonzero)(const uint8_t *x, uint64_t n, unsigned w);
    /* texts. breaks: how many of the bytes x[0 .. n) end a line: a 10, or a 13 without a 10 behind it. Reads x[n] as well.
     * pair: the first i < n with x[i] == a and x[i + gap] == b, or n. Reads x[0 .. n) and x[gap .. gap + n) */
    uint64_t (*breaks)(const uint8_t *x, uint64_t n);
    uint64_t (*pair)(const uint8_t *x, uint64_t n, uint8_t a, uint8_t b, uint64_t gap);
    /* sounds. steps: q[i] = x[i] * by + 0.4054 without what is behind the point, for numbers from 0 to less than 2^31. dot2: out[0] = the sum of x[i] * a[i], out[1] = of x[i] * b[i], in 16 sums that
     * are put together at the end, so that it is the same everywhere */
    void (*steps)(int32_t *q, const double *x, uint64_t n, double by);
    void (*dot2)(float out[2], const float *x, const float *a, const float *b, uint64_t n);
    /* smallest and largest of n floating point numbers of w bytes (4, 8), without NaN: none are INFINITY and -INFINITY. Of 0 and -0 the first counts */
    void (*minmaxf)(const uint8_t *x, uint64_t n, unsigned w, double *lo, double *hi);
    /* out[i] = x[i * step]. Reads nothing behind x[(n - 1) * step] */
    void (*pick)(uint8_t *out, const uint8_t *x, uint64_t n, uint32_t step);
    /* count[b] += how often byte b is there */
    void (*count)(uint32_t count[256], const uint8_t *x, uint64_t n);
    /* the reverse of bits: the lowest `bits` bits (1 to 63) of n numbers of w bytes, one behind the other. out: (n * bits + 7) / 8 bytes */
    void (*pack)(uint8_t *out, const uint8_t *x, uint64_t n, unsigned bits, unsigned w);
    /* wave.h. mix: out[i] = the sum over k < m (even, up to 512) of c[k] * wave k at i, i < n (4 or a multiple of 8). pairs holds for k = 0, 2, 4 ...: n times (wave k, wave k + 1).
     * It is computed modulo 2^32; no wave value or c is -2^15 */
    void (*mix)(int32_t *out, const int16_t *pairs, const int16_t *c, uint64_t m, uint64_t n);
    int (*wave)(int32_t *z, const int32_t *q, const int16_t *pairs, const int16_t *across, unsigned n, unsigned top);
    void (*overlap)(int32_t *out, const int32_t *al, const int32_t *ah, const int32_t *bl, const int32_t *bh, uint64_t n);
    void (*samples)(uint8_t *out, const int32_t *x, uint64_t n, unsigned w, int sign);
    void (*colors)(int32_t *s, uint64_t n);
    /* sums of numbers with a fraction, always added in the order of k: the same bits from every version.
     * axpy: y[k] += w * x[k]. dots: out[a] = the sum of x[k] * rows[a * n + k], k < n.
     * nearest: which of count rows, times the number that suits it best, is nearest to d, over the places k with mask[k] (NULL: all). The first with a smaller sum of squares than *err:
     * its place, with *err and *coef set; count: none. Rows of zeros are not asked; both 0: no numbers below 0 */
    void (*axpy)(double *y, const double *x, double w, uint64_t n);
    void (*dots)(double *out, const double *x, const double *rows, uint64_t count, uint64_t n);
    uint64_t (*nearest)(const double *d, const uint8_t *mask, const float *rows, uint64_t count, uint64_t n, int both, double *err, double *coef);
    /* out[k] ^= product[x[k]]: a row of an error correction. product: every byte times one factor in GF(256), so product[a ^ b] == product[a] ^ product[b] */
    void (*correct)(uint8_t *out, const uint8_t *x, const uint8_t *product, uint64_t n);
    /* predicted numbers (w 1 or 2 bytes) back in place, from number i on, near (3 or 4) at a time: x[i] += guess, mode 3 Paeth, 4 median of (left, above, left + above - corner), modulo
     * 2^(8w). i >= near + far. Returns where it stopped: at i when it has nothing for this, and always before n; the caller goes on from there */
    uint64_t (*pixels)(uint8_t *x, uint64_t i, uint64_t n, int mode, uint32_t near, uint32_t far, unsigned w);
    /* 1: these bytes are UTF-8 */
    int (*utf8)(const uint8_t *s, uint64_t n);
} VKernels;

static inline const VKernels *vk(void);                                    /* the versions for this processor, chosen once. VCOL_KERNELS=plain, sse2, avx2, avx512, neon: these, if it has them */
static inline const VKernels *vk_named(const char *name);                  /* NULL: not known, or the processor does not have them */
#endif
