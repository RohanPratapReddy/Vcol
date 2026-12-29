/* kernels/cpu/arm/arm.c: NEON. Part of vcol.c, which includes it; empty for other processors. What loops.h holds needs nothing here: compilers use NEON for plain C. */
#ifdef VK_ARM
#include <arm_neon.h>
#define LOADN(p) vld1q_u8((const uint8_t *)(p))
#define SAVEN(p, x) vst1q_u8((uint8_t *)(p), x)
#define AS8(x) vreinterpretq_u8_u64(x)

/* ---- digit planes to numbers */
static void planes_neon(uint8_t *out, const uint8_t *const *plane, uint32_t same, uint64_t n, uint32_t w) {
    if (w != 2 && w != 4 && w != 8) { planes_c(out, plane, same, n, w); return; }
    uint64_t j = 0;
    uint8x16_t c[8];
    for (uint32_t k = 0; k < w; k++) c[k] = vdupq_n_u8(same >> k & 1 ? plane[k][0] : 0);
#define P(k) (same >> (k) & 1 ? c[k] : LOADN(plane[k] + j))
    if (w == 2) for (; j + 16 <= n; j += 16) { const uint8x16x2_t v = {{P(0), P(1)}}; vst2q_u8(out + 2 * j, v); }
    else if (w == 4) for (; j + 16 <= n; j += 16) { const uint8x16x4_t v = {{P(0), P(1), P(2), P(3)}}; vst4q_u8(out + 4 * j, v); }
    else for (; j + 16 <= n; j += 16) {
        const uint8x16_t p0 = P(0), p1 = P(1), p2 = P(2), p3 = P(3), p4 = P(4), p5 = P(5), p6 = P(6), p7 = P(7);
        const uint8x16x4_t l = {{vzip1q_u8(p0, p4), vzip1q_u8(p1, p5), vzip1q_u8(p2, p6), vzip1q_u8(p3, p7)}}, h = {{vzip2q_u8(p0, p4), vzip2q_u8(p1, p5), vzip2q_u8(p2, p6), vzip2q_u8(p3, p7)}};
        vst4q_u8(out + 8 * j, l); vst4q_u8(out + 8 * j + 64, h);
    }
#undef P
    for (; j < n; j++) for (uint32_t k = 0; k < w; k++) out[j * w + k] = plane[k][same >> k & 1 ? 0 : j];
}

/* ---- packed numbers: a shuffle brings each one to a lane of its own, then it is shifted. A group is 8 numbers in `bits` bytes. Loads of 16 bytes stop where they would go
   further behind the numbers than 9 bytes; plain C does the rest */
static void bits_neon(uint8_t *out, const uint8_t *in, uint64_t n, unsigned bits, unsigned w) {
    const uint64_t end = n / 8 * bits + 9;                           /* readable bytes */
    uint64_t i = 0, at = 0;
    if (bits <= 25) {
        const unsigned half = 4 * bits / 8, more = 4 * bits % 8;
        uint8_t sh[2][16]; int32_t by[2][4];
        for (unsigned k = 0; k < 8; k++) { const unsigned b = k < 4 ? k * bits : more + (k - 4) * bits; by[k / 4][k % 4] = -(int32_t)(b % 8); for (unsigned q = 0; q < 4; q++) sh[k / 4][4 * (k % 4) + q] = (uint8_t)(b / 8 + q); }
        const uint8x16_t s0 = LOADN(sh[0]), s1 = LOADN(sh[1]);
        const int32x4_t b0 = vld1q_s32(by[0]), b1 = vld1q_s32(by[1]);
        const uint32x4_t mask = vdupq_n_u32((1u << bits) - 1);
        for (; i + 8 <= n && at + half + 16 <= end; i += 8, at += bits) {
            const uint32x4_t lo = vandq_u32(vshlq_u32(vreinterpretq_u32_u8(vqtbl1q_u8(LOADN(in + at), s0)), b0), mask), hi = vandq_u32(vshlq_u32(vreinterpretq_u32_u8(vqtbl1q_u8(LOADN(in + at + half), s1)), b1), mask);
            if (w == 4) { SAVEN(out + 4 * i, vreinterpretq_u8_u32(lo)); SAVEN(out + 4 * i + 16, vreinterpretq_u8_u32(hi)); }
            else if (w == 8) {
                SAVEN(out + 8 * i, AS8(vmovl_u32(vget_low_u32(lo)))); SAVEN(out + 8 * i + 16, AS8(vmovl_high_u32(lo)));
                SAVEN(out + 8 * i + 32, AS8(vmovl_u32(vget_low_u32(hi)))); SAVEN(out + 8 * i + 48, AS8(vmovl_high_u32(hi)));
            } else { const uint16x8_t s = vuzp1q_u16(vreinterpretq_u16_u32(lo), vreinterpretq_u16_u32(hi)); if (w == 2) SAVEN(out + 2 * i, vreinterpretq_u8_u16(s)); else vst1_u8(out + i, vmovn_u16(s)); }
        }
    } else if (bits <= 57) {
        uint8_t sh[4][16]; int64_t by[4][2]; uint64_t base[4];
        for (unsigned k = 0; k < 8; k++) {
            const unsigned p = k / 2, b = k * bits - p * 2 * bits / 8 * 8;      /* counted from the first byte of its pair */
            base[p] = p * 2 * bits / 8; by[p][k % 2] = -(int64_t)(b % 8);
            for (unsigned q = 0; q < 8; q++) sh[p][8 * (k % 2) + q] = (uint8_t)(b / 8 + q);
        }
        const uint64x2_t mask = vdupq_n_u64((1ull << bits) - 1);
        for (; i + 8 <= n && at + base[3] + 16 <= end; i += 8, at += bits) for (unsigned z = 0; z < 4; z++) {
            const uint64x2_t v = vandq_u64(vshlq_u64(vreinterpretq_u64_u8(vqtbl1q_u8(LOADN(in + at + base[z]), LOADN(sh[z]))), vld1q_s64(by[z])), mask);
            if (w == 8) SAVEN(out + 8 * i + 16 * z, AS8(v)); else vst1_u8(out + 4 * i + 8 * z, vreinterpret_u8_u32(vmovn_u64(v)));
        }
    }
    bits_c(out + i * w, in + at, n - i, bits, w);
}

/* ---- differences to values */
static void sums_neon(uint8_t *out, const uint8_t *d, uint64_t n, uint64_t first, unsigned w, unsigned dw, int zig) {
    uint64_t i = 0, last = first;
    memcpy(out, &first, w);
    if (w == 4 && dw <= 4) {
        const uint32x4_t zero = vdupq_n_u32(0), one = vdupq_n_u32(1);
        uint32x4_t c = vdupq_n_u32((uint32_t)first);
        for (; i + 4 <= n; i += 4) {
            uint32x4_t x;
            if (dw == 1) { uint32_t q; memcpy(&q, d + i, 4); x = vmovl_u16(vget_low_u16(vmovl_u8(vcreate_u8(q)))); }
            else x = dw == 2 ? vmovl_u16(vreinterpret_u16_u8(vld1_u8(d + 2 * i))) : vreinterpretq_u32_u8(LOADN(d + 4 * i));
            if (zig) x = veorq_u32(vshrq_n_u32(x, 1), vsubq_u32(zero, vandq_u32(x, one)));
            x = vaddq_u32(x, vextq_u32(zero, x, 3));
            x = vaddq_u32(vaddq_u32(x, vextq_u32(zero, x, 2)), c);
            SAVEN(out + 4 * (i + 1), vreinterpretq_u8_u32(x));
            c = vdupq_laneq_u32(x, 3);
        }
        last = vgetq_lane_u32(c, 0);
    }
    sums_c(out + i * w, d + i * dw, n - i, last, w, dw, zig);
}

/* ---- values between two limits: 8 answers at a time become the places of the ones among them */
static inline uint64_t put8_neon(uint64_t *out, uint64_t m, uint64_t row, unsigned bits) {
    const uint64x2_t base = vdupq_n_u64(row);
    const uint16x8_t p = vmovl_u8(vld1_u8(vk_places[bits]));
    const uint32x4_t a = vmovl_u16(vget_low_u16(p)), b = vmovl_high_u16(p);
    vst1q_u64(out + m, vaddw_u32(base, vget_low_u32(a))); vst1q_u64(out + m + 2, vaddw_high_u32(base, a));
    vst1q_u64(out + m + 4, vaddw_u32(base, vget_low_u32(b))); vst1q_u64(out + m + 6, vaddw_high_u32(base, b));
    return m + (uint64_t)__builtin_popcount(bits);
}
static const uint8_t vk_bit8[16] = {1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128};
static const uint16_t vk_bit16[8] = {1, 2, 4, 8, 16, 32, 64, 128};
/* answers are all ones or all zeros; eight of them, 16 bits wide, become a byte */
#define EIGHT(x) vaddvq_u16(vandq_u16(x, b16))
static uint64_t range8_neon(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, uint8_t lo, uint8_t span) {
    uint64_t m = 0, i = 0;
    const uint8x16_t l = vdupq_n_u8(lo), s = vdupq_n_u8(span), b8 = LOADN(vk_bit8);
    for (; i + 16 <= n; i += 16) {
        const uint8x16_t in = vandq_u8(vcleq_u8(vsubq_u8(LOADN(x + i), l), s), b8);
        const unsigned a = vaddv_u8(vget_low_u8(in)), b = vaddv_u8(vget_high_u8(in));
        if (a) m = put8_neon(out, m, first + i, a);
        if (b) m = put8_neon(out, m, first + i + 8, b);
    }
    return m + range8_c(out + m, x + i, n - i, first + i, lo, span);
}
static uint64_t range16_neon(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, uint16_t lo, uint16_t span) {
    uint64_t m = 0, i = 0;
    const uint16x8_t l = vdupq_n_u16(lo), s = vdupq_n_u16(span), b16 = vld1q_u16(vk_bit16);
    for (; i + 8 <= n; i += 8) { const unsigned k = EIGHT(vcleq_u16(vsubq_u16(vreinterpretq_u16_u8(LOADN(x + 2 * i)), l), s)); if (k) m = put8_neon(out, m, first + i, k); }
    return m + range16_c(out + m, x + 2 * i, n - i, first + i, lo, span);
}
#define PAIR32(a, b) vuzp1q_u16(vreinterpretq_u16_u32(a), vreinterpretq_u16_u32(b))
#define PAIR64(a, b) vuzp1q_u32(vreinterpretq_u32_u64(a), vreinterpretq_u32_u64(b))
static uint64_t range32_neon(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, uint32_t lo, uint32_t span) {
    uint64_t m = 0, i = 0;
    const uint32x4_t l = vdupq_n_u32(lo), s = vdupq_n_u32(span); const uint16x8_t b16 = vld1q_u16(vk_bit16);
#define IN(at) vcleq_u32(vsubq_u32(vreinterpretq_u32_u8(LOADN(x + 4 * (at))), l), s)
    for (; i + 8 <= n; i += 8) { const unsigned k = EIGHT(PAIR32(IN(i), IN(i + 4))); if (k) m = put8_neon(out, m, first + i, k); }
#undef IN
    return m + range32_c(out + m, x + 4 * i, n - i, first + i, lo, span);
}
static uint64_t range64_neon(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, uint64_t lo, uint64_t span) {
    uint64_t m = 0, i = 0;
    const uint64x2_t l = vdupq_n_u64(lo), s = vdupq_n_u64(span); const uint16x8_t b16 = vld1q_u16(vk_bit16);
#define IN(at) vcleq_u64(vsubq_u64(vreinterpretq_u64_u8(LOADN(x + 8 * (at))), l), s)
    for (; i + 8 <= n; i += 8) { const unsigned k = EIGHT(PAIR32(PAIR64(IN(i), IN(i + 2)), PAIR64(IN(i + 4), IN(i + 6)))); if (k) m = put8_neon(out, m, first + i, k); }
#undef IN
    return m + range64_c(out + m, x + 8 * i, n - i, first + i, lo, span);
}
static uint64_t rangef4_neon(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, float lo, float hi) {
    uint64_t m = 0, i = 0;
    const float32x4_t l = vdupq_n_f32(lo), h = vdupq_n_f32(hi); const uint16x8_t b16 = vld1q_u16(vk_bit16);
    for (; i + 8 <= n; i += 8) {
        const float32x4_t a = vreinterpretq_f32_u8(LOADN(x + 4 * i)), b = vreinterpretq_f32_u8(LOADN(x + 4 * i + 16));
        const unsigned k = EIGHT(PAIR32(vandq_u32(vcgeq_f32(a, l), vcleq_f32(a, h)), vandq_u32(vcgeq_f32(b, l), vcleq_f32(b, h))));
        if (k) m = put8_neon(out, m, first + i, k);
    }
    return m + rangef4_c(out + m, x + 4 * i, n - i, first + i, lo, hi);
}
static uint64_t rangef8_neon(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, double lo, double hi) {
    uint64_t m = 0, i = 0;
    const float64x2_t l = vdupq_n_f64(lo), h = vdupq_n_f64(hi); const uint16x8_t b16 = vld1q_u16(vk_bit16);
    for (; i + 8 <= n; i += 8) {
        uint64x2_t v[4];
        for (int q = 0; q < 4; q++) { const float64x2_t a = vreinterpretq_f64_u8(LOADN(x + 8 * i + 16 * q)); v[q] = vandq_u64(vcgeq_f64(a, l), vcleq_f64(a, h)); }
        const unsigned k = EIGHT(PAIR32(PAIR64(v[0], v[1]), PAIR64(v[2], v[3])));
        if (k) m = put8_neon(out, m, first + i, k);
    }
    return m + rangef8_c(out + m, x + 8 * i, n - i, first + i, lo, hi);
}
#undef PAIR32
#undef PAIR64
#undef EIGHT

/* ---- where texts end */
static int ends_neon(uint64_t *x, uint64_t n, uint64_t before, uint64_t minus) {
    uint64_t i = 0;
    uint64x2_t bad = vdupq_n_u64(0), last = vdupq_n_u64(before);
    const uint64x2_t m = vdupq_n_u64(minus);
    for (; i + 2 <= n; i += 2) {
        const uint64x2_t v = vld1q_u64(x + i);
        bad = vorrq_u64(bad, vorrq_u64(vcgtq_u64(vextq_u64(last, v, 1), v), v));
        vst1q_u64(x + i, vsubq_u64(v, m));
        last = v;
    }
    if ((vgetq_lane_u64(bad, 0) | vgetq_lane_u64(bad, 1)) >> 63) return 0;
    return ends_c(x + i, n - i, i ? x[i - 1] + minus : before, minus);
}

/* ---- whole numbers to parts of ten: the processor turns 8 byte numbers into doubles as C does */
static void scale_neon(uint8_t *out, const uint8_t *x, uint64_t n, double by, unsigned w) {
    const float64x2_t d = vdupq_n_f64(by);
    uint64_t i = 0;
    for (; i + 2 <= n; i += 2) {
        const float64x2_t q = vdivq_f64(vcvtq_f64_s64(vreinterpretq_s64_u8(LOADN(x + 8 * i))), d);
        if (w == 8) SAVEN(out + 8 * i, vreinterpretq_u8_f64(q)); else vst1_u8(out + 4 * i, vreinterpret_u8_f32(vcvt_f32_f64(q)));
    }
    scale_c(out + i * w, x + 8 * i, n - i, by, w);
}

static uint64_t unscale_neon(uint8_t *out, const uint8_t *x, uint64_t n, double by, unsigned w) {
    const float64x2_t d = vdupq_n_f64(by), most = vdupq_n_f64(9007199254740992.0);
    uint64_t i = 0, bad = 0;
    for (; i + 2 <= n; i += 2) {
        const float64x2_t v = w == 8 ? vreinterpretq_f64_u8(LOADN(x + 8 * i)) : vcvt_f64_f32(vreinterpret_f32_u8(vld1_u8(x + 4 * i))), r = vrndiq_f64(vmulq_f64(v, d));
        const int64x2_t q = vcvtq_s64_f64(vreinterpretq_f64_u64(vandq_u64(vreinterpretq_u64_f64(r), vcltq_f64(vabsq_f64(r), most))));
        const float64x2_t back = vdivq_f64(vcvtq_f64_s64(q), d);
        SAVEN(out + 8 * i, vreinterpretq_u8_s64(q));
        if (w == 8) { const uint64x2_t same = vceqq_u64(vreinterpretq_u64_f64(back), vreinterpretq_u64_u8(LOADN(x + 8 * i))); bad += 2 - (vgetq_lane_u64(same, 0) & 1) - (vgetq_lane_u64(same, 1) & 1); }
        else { const uint32x2_t same = vceq_u32(vreinterpret_u32_f32(vcvt_f32_f64(back)), vreinterpret_u32_u8(vld1_u8(x + 4 * i))); bad += 2 - (vget_lane_u32(same, 0) & 1) - (vget_lane_u32(same, 1) & 1); }
    }
    return bad + unscale_c(out + 8 * i, x + i * w, n - i, by, w);
}

/* ---- runs: always whole registers, the next run overwrites what was too much. The last ones, where that would be behind the end, by plain C */
static void runs_neon(uint8_t *out, const uint8_t *end, const uint8_t *x, const uint8_t *len, uint64_t m, unsigned w, unsigned l) {
    uint64_t j = 0;
#define RUNS(T, SET) for (; j < m; j++) { \
        T v; memcpy(&v, x + j * sizeof v, sizeof v); \
        const uint64_t n = len_at(len, j, l) * sizeof v; const uint8x16_t a = SET; uint8_t *const to = out + n; \
        if ((uint64_t)(end - out) < n + 16) break; \
        do { SAVEN(out, a); out += 16; } while (out < to); \
        out = to; }
    if (w == 1) RUNS(uint8_t, vdupq_n_u8(v)) else if (w == 2) RUNS(uint16_t, vreinterpretq_u8_u16(vdupq_n_u16(v))) else if (w == 4) RUNS(uint32_t, vreinterpretq_u8_u32(vdupq_n_u32(v))) else RUNS(uint64_t, AS8(vdupq_n_u64(v)))
#undef RUNS
    runs_c(out, end, x + j * w, len + j * l, m - j, w, l);
}

/* ---- UTF-8: utf8.h says how it works */
static int utf8_neon(const uint8_t *s, uint64_t n) {
    UTF8_TABLES
    const uint8x16_t a = LOADN(t1), b = LOADN(t2), c = LOADN(t3), low = vdupq_n_u8(15);
    uint8x16_t before = vdupq_n_u8(0), bad = before;
    uint8_t rest[16] = {0};
    int was = 1;                                                     /* the 16 bytes before are ASCII */
    for (uint64_t i = 0;; i += 16) {
        if (was) {                                                   /* ASCII only: 64 bytes at a time. What came before is as good as a zero then */
            const uint64_t from = i;
            for (; n - i >= 64; i += 64) if (vmaxvq_u8(vorrq_u8(vorrq_u8(LOADN(s + i), LOADN(s + i + 16)), vorrq_u8(LOADN(s + i + 32), LOADN(s + i + 48)))) >= 0x80) break;
            if (i != from) before = vdupq_n_u8(0);
        }
        const int last = n - i < 16;
        if (last && n - i) memcpy(rest, s + i, (size_t)(n - i));     /* zeros behind the end: a character that is cut off meets them */
        const uint8x16_t x = last ? LOADN(rest) : LOADN(s + i);
        const int ascii = vmaxvq_u8(x) < 0x80;
        if (!(ascii && was)) {
            const uint8x16_t p1 = vextq_u8(before, x, 15), p2 = vextq_u8(before, x, 14), p3 = vextq_u8(before, x, 13);
            const uint8x16_t odd = vandq_u8(vandq_u8(vqtbl1q_u8(a, vshrq_n_u8(p1, 4)), vqtbl1q_u8(b, vandq_u8(p1, low))), vqtbl1q_u8(c, vshrq_n_u8(x, 4)));
            const uint8x16_t must = vorrq_u8(vqsubq_u8(p2, vdupq_n_u8(0xE0 - 0x80)), vqsubq_u8(p3, vdupq_n_u8(0xF0 - 0x80)));
            bad = vorrq_u8(bad, veorq_u8(vandq_u8(must, vdupq_n_u8(0x80)), odd));
            if (vmaxvq_u8(bad)) return 0;
        }
        before = x; was = ascii;
        if (last) return 1;
    }
}

/* ---- one byte of every number */
static void pick_neon(uint8_t *out, const uint8_t *x, uint64_t n, uint32_t step) {
    uint64_t i = 0;                                                  /* not the last number: what lies behind its byte may not be there */
    if (step == 2) for (; i + 16 < n; i += 16, x += 32) SAVEN(out + i, vld2q_u8(x).val[0]);
    else if (step == 4) for (; i + 16 < n; i += 16, x += 64) SAVEN(out + i, vld4q_u8(x).val[0]);
    else if (step == 8) for (; i + 16 < n; i += 16, x += 128) SAVEN(out + i, vuzp1q_u8(vld4q_u8(x).val[0], vld4q_u8(x + 64).val[0]));
    for (; i < n; i++, x += step) out[i] = *x;
}

/* ---- smallest and largest. A comparison with NaN says no and keeps what is there; 0 and -0 are equal in it, so then plain C decides */
static void minmaxf_neon(const uint8_t *x, uint64_t n, unsigned w, double *lo, double *hi) {
    double a = INFINITY, b = -INFINITY, c, d; uint64_t i = 0;
    if (w == 8) {
        float64x2_t l = vdupq_n_f64(INFINITY), h = vdupq_n_f64(-INFINITY);
        for (; i + 2 <= n; i += 2) { const float64x2_t v = vreinterpretq_f64_u8(LOADN(x + 8 * i)); l = vbslq_f64(vcltq_f64(v, l), v, l); h = vbslq_f64(vcgtq_f64(v, h), v, h); }
        double t[2]; vst1q_f64(t, l); a = t[0] < t[1] ? t[0] : t[1]; vst1q_f64(t, h); b = t[0] > t[1] ? t[0] : t[1];
    } else {
        float32x4_t l = vdupq_n_f32(INFINITY), h = vdupq_n_f32(-INFINITY);
        for (; i + 4 <= n; i += 4) { const float32x4_t v = vreinterpretq_f32_u8(LOADN(x + 4 * i)); l = vbslq_f32(vcltq_f32(v, l), v, l); h = vbslq_f32(vcgtq_f32(v, h), v, h); }
        float t[4]; vst1q_f32(t, l); for (int k = 0; k < 4; k++) a = t[k] < a ? t[k] : a;
        vst1q_f32(t, h); for (int k = 0; k < 4; k++) b = t[k] > b ? t[k] : b;
    }
    minmaxf_c(x + i * w, n - i, w, &c, &d);
    a = c < a ? c : a; b = d > b ? d : b;
    if (a == 0 || b == 0) minmaxf_c(x, n, w, &a, &b);
    *lo = a; *hi = b;
}

/* ---- sums of numbers with a fraction, as in intel.c: eight rows next to each other, two in a register */
static void dots_neon(double *out, const double *x, const double *rows, uint64_t count, uint64_t n) {
    uint64_t a = 0;
    for (; a + 8 <= count; a += 8) {
        float64x2_t s[4] = {vdupq_n_f64(0), vdupq_n_f64(0), vdupq_n_f64(0), vdupq_n_f64(0)}; const double *p = rows + a * n; uint64_t k = 0;
        for (; k + 2 <= n; k += 2) for (unsigned g = 0; g < 4; g++) {
            const float64x2_t u = vld1q_f64(p + 2 * g * n + k), v = vld1q_f64(p + (2 * g + 1) * n + k);
            s[g] = vaddq_f64(s[g], vmulq_n_f64(vzip1q_f64(u, v), x[k])); s[g] = vaddq_f64(s[g], vmulq_n_f64(vzip2q_f64(u, v), x[k + 1]));
        }
        if (k < n) for (unsigned g = 0; g < 4; g++) s[g] = vaddq_f64(s[g], vmulq_n_f64(vcombine_f64(vld1_f64(p + 2 * g * n + k), vld1_f64(p + (2 * g + 1) * n + k)), x[k]));
        for (unsigned g = 0; g < 4; g++) vst1q_f64(out + a + 2 * g, s[g]);
    }
    if (a < count) dots_c(out + a, x, rows + a * n, count - a, n);
}
static uint64_t nearest_neon(const double *d, const uint8_t *mask, const float *rows, uint64_t count, uint64_t n, int both, double *err, double *coef) {
    uint64_t best = count, a = 0; const float64x2_t zero = vdupq_n_f64(0);
#define PLACES(DO) do { uint64_t k = 0; \
    for (; k + 2 <= n; k += 2) { const int m0 = !mask || mask[k], m1 = !mask || mask[k + 1]; \
        for (unsigned g = 0; g < 4; g++) { const float *p = rows + (a + 2 * g) * n + k; const float32x2_t u = vld1_f32(p), v = vld1_f32(p + n); \
            if (m0) DO(g, k, vcvt_f64_f32(vzip1_f32(u, v))); if (m1) DO(g, k + 1, vcvt_f64_f32(vzip2_f32(u, v))); } } \
    if (k < n && (!mask || mask[k])) for (unsigned g = 0; g < 4; g++) { const float *p = rows + (a + 2 * g) * n + k; DO(g, k, vcvt_f64_f32(vset_lane_f32(p[n], vdup_n_f32(p[0]), 1))); } } while (0)
#define FIRST(g, k, v) { const float64x2_t c = v; dot[g] = vaddq_f64(dot[g], vmulq_n_f64(c, d[k])); own[g] = vaddq_f64(own[g], vmulq_f64(c, c)); }
#define SECOND(g, k, v) { const float64x2_t e = vsubq_f64(vdupq_n_f64(d[k]), vmulq_f64(by[g], v)); sum[g] = vaddq_f64(sum[g], vmulq_f64(e, e)); }
    for (; a + 8 <= count; a += 8) {
        float64x2_t dot[4] = {zero, zero, zero, zero}, own[4] = {zero, zero, zero, zero}, sum[4] = {zero, zero, zero, zero}, by[4];
        PLACES(FIRST);
        for (unsigned g = 0; g < 4; g++) { by[g] = vdivq_f64(dot[g], own[g]); if (!both) by[g] = vbslq_f64(vcltq_f64(by[g], zero), zero, by[g]); }
        PLACES(SECOND);
        for (unsigned g = 0; g < 4; g++) {
            double o[2], s[2], c[2]; vst1q_f64(o, own[g]); vst1q_f64(s, sum[g]); vst1q_f64(c, by[g]);
            for (unsigned i = 0; i < 2; i++) if (!(o[i] <= 1e-18) && s[i] < *err) { *err = s[i]; *coef = c[i]; best = a + 2 * g + i; }
        }
    }
#undef PLACES
#undef FIRST
#undef SECOND
    if (a < count) { const uint64_t b = nearest_c(d, mask, rows + a * n, count - a, n, both, err, coef); if (b < count - a) best = a + b; }
    return best;
}

/* ---- pictures with 8 or 16 bits: the numbers of one pixel at once, as in intel.c */
static inline __attribute__((always_inline)) int32x4_t pixel_neon(const uint8_t *p, const unsigned w) {
    if (w == 2) { uint16x4_t v = vdup_n_u16(0); memcpy(&v, p, 8); return vreinterpretq_s32_u32(vmovl_u16(v)); }
    uint32_t t; memcpy(&t, p, 4); return vreinterpretq_s32_u32(vmovl_u16(vget_low_u16(vmovl_u8(vcreate_u8(t)))));
}
static inline __attribute__((always_inline)) uint64_t pixels_of(uint8_t *x, uint64_t i, uint64_t n, const int mode, const uint32_t near, uint32_t far, const unsigned w) {
    const int32x4_t low = vdupq_n_s32(w == 2 ? 65535 : 255); int32x4_t a = pixel_neon(x + w * (i - near), w), d = pixel_neon(x + w * (i - near - far), w);
    for (; i + 4 <= n; i += near) {
        const int32x4_t b = pixel_neon(x + w * (i - far), w), s = vsubq_s32(vaddq_s32(a, b), d); int32x4_t g;
        if (mode == 4) g = vmaxq_s32(vminq_s32(a, b), vminq_s32(vmaxq_s32(a, b), s));
        else {
            const int32x4_t pa = vabdq_s32(b, d), pb = vabdq_s32(a, d), pc = vabdq_s32(vandq_s32(s, low), d);
            g = vbslq_s32(vorrq_u32(vcgtq_s32(pa, pb), vcgtq_s32(pa, pc)), vbslq_s32(vcgtq_s32(pb, pc), d, b), a);
        }
        a = vandq_s32(vaddq_s32(pixel_neon(x + w * i, w), g), low); d = b;
        const uint16x4_t v = vmovn_u32(vreinterpretq_u32_s32(a));
        const uint64_t all = w == 2 ? vget_lane_u64(vreinterpret_u64_u16(v), 0) : vget_lane_u64(vreinterpret_u64_u8(vmovn_u16(vcombine_u16(v, v))), 0);
        memcpy(x + w * i, &all, near * w);
    }
    return i;
}
static uint64_t pixels_neon(uint8_t *x, uint64_t i, uint64_t n, int mode, uint32_t near, uint32_t far, unsigned w) {
    if (w > 2 || far < near + 4 || i + 4 > n) return i;
#define PIXELS(m, q) (w == 1 ? pixels_of(x, i, n, m, q, far, 1) : pixels_of(x, i, n, m, q, far, 2))
    return near == 3 ? mode == 3 ? PIXELS(3, 3) : PIXELS(4, 3) : mode == 3 ? PIXELS(3, 4) : PIXELS(4, 4);
#undef PIXELS
}

/* ---- error correction, as in intel.c */
static void correct_neon(uint8_t *out, const uint8_t *x, const uint8_t *product, uint64_t n) {
    uint8_t up[16]; for (unsigned k = 0; k < 16; k++) up[k] = product[k << 4];
    const uint8x16_t lo = vld1q_u8(product), hi = vld1q_u8(up), half = vdupq_n_u8(15); uint64_t k = 0;
    for (; k + 16 <= n; k += 16) { const uint8x16_t v = vld1q_u8(x + k); vst1q_u8(out + k, veorq_u8(vld1q_u8(out + k), veorq_u8(vqtbl1q_u8(lo, vandq_u8(v, half)), vqtbl1q_u8(hi, vshrq_n_u8(v, 4))))); }
    correct_c(out + k, x + k, product, n - k);
}

/* ---- waves, as in intel.c */
static void mix_neon(int32_t *out, const int16_t *pairs, const int16_t *c, uint64_t m, uint64_t n) {
    uint16_t at[256]; unsigned some = 0; uint64_t i = 0;
    for (uint64_t k = 0; k < m; k += 2) { at[some] = (uint16_t)k; some += (c[k] | c[k + 1]) != 0; }
#define SUM(q) { const int16x8x2_t v = vld2q_s16(p + 16 * (q)); l##q = vmlal_n_s16(vmlal_n_s16(l##q, vget_low_s16(v.val[0]), a), vget_low_s16(v.val[1]), b); h##q = vmlal_n_s16(vmlal_n_s16(h##q, vget_high_s16(v.val[0]), a), vget_high_s16(v.val[1]), b); }
    for (; i + 16 <= n; i += 16) {
        int32x4_t l0 = vdupq_n_s32(0), h0 = l0, l1 = l0, h1 = l0;
        for (unsigned k = 0; k < some; k++) { const int16_t *p = pairs + at[k] * n + 2 * i; const int16_t a = c[at[k]], b = c[at[k] + 1]; SUM(0) SUM(1) }
        vst1q_s32(out + i, l0); vst1q_s32(out + i + 4, h0); vst1q_s32(out + i + 8, l1); vst1q_s32(out + i + 12, h1);
    }
    for (; i + 8 <= n; i += 8) {
        int32x4_t l0 = vdupq_n_s32(0), h0 = l0;
        for (unsigned k = 0; k < some; k++) { const int16_t *p = pairs + at[k] * n + 2 * i; const int16_t a = c[at[k]], b = c[at[k] + 1]; SUM(0) }
        vst1q_s32(out + i, l0); vst1q_s32(out + i + 4, h0);
    }
#undef SUM
    if (i < n) {
        int32x4_t s = vdupq_n_s32(0);
        for (unsigned k = 0; k < some; k++) { const int16x4x2_t v = vld2_s16(pairs + at[k] * n + 2 * i); s = vmlal_n_s16(vmlal_n_s16(s, v.val[0], c[at[k]]), v.val[1], c[at[k] + 1]); }
        vst1q_s32(out + i, s);
    }
}
#ifndef __clang__
#pragma GCC push_options
#pragma GCC optimize("O3")
#endif
#define V(name) name##_neon
#include "../wave.h"
#undef V
#ifndef __clang__
#pragma GCC pop_options
#endif

static void vk_neon(VKernels *k) {
    k->pixels = pixels_neon; k->correct = correct_neon; k->dots = dots_neon; k->nearest = nearest_neon;
    k->name = "neon"; k->planes = planes_neon; k->bits = bits_neon; k->sums = sums_neon; k->utf8 = utf8_neon; k->scale = scale_neon; k->runs = runs_neon; k->unscale = unscale_neon; k->pick = pick_neon; k->minmaxf = minmaxf_neon;
    k->range8 = range8_neon; k->range16 = range16_neon; k->range32 = range32_neon; k->rangef4 = rangef4_neon;
#ifdef __APPLE__
    k->range64 = range64_neon; k->rangef8 = rangef8_neon; k->wave = wave_neon;      /* two numbers in a register: on other processors (measured: Neoverse) slower than plain C as soon as many rows fit */
    (void)waves_neon; (void)ends_neon;                                              /* measured on an M processor: plain C is as fast or faster, twice as fast for ends */
#else
    k->ends = ends_neon;
    (void)range64_neon; (void)rangef8_neon; (void)waves_neon;
#endif
}
#undef LOADN
#undef SAVEN
#undef AS8
#endif
