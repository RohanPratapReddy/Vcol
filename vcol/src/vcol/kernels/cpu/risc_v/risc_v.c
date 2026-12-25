/* kernels/cpu/risc_v/risc_v.c: see risc_v.h. Every loop asks how many numbers fit (vsetvl), so there is no rest to do one by one. Loads and stores are of the size of a number only
 * where the plain code has aligned ones too: elsewhere they are of bytes. Part of vcol.c. */
#ifdef VK_RISCV
#include <riscv_vector.h>
#define RVV __attribute__((target("arch=+v")))

/* numbers at any address: loaded as bytes */
#define AS_8(L, v) (v)
#define AS_16(L, v) __riscv_vreinterpret_v_u8m##L##_u16m##L(v)
#define AS_32(L, v) __riscv_vreinterpret_v_u8m##L##_u32m##L(v)
#define AS_64(L, v) __riscv_vreinterpret_v_u8m##L##_u64m##L(v)
#define BYTES_8(v) (v)
#define BYTES_16(v) __riscv_vreinterpret_v_u16m1_u8m1(v)
#define BYTES_32(v) __riscv_vreinterpret_v_u32m1_u8m1(v)
#define BYTES_64(v) __riscv_vreinterpret_v_u64m1_u8m1(v)
#define NUMBERS(S, L, p, vl) AS_##S(L, __riscv_vle8_v_u8m##L((p), (vl) * (S / 8)))
#define RANGE(T, S, L, B) RVV static uint64_t range##S##_rvv(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, T lo, T span) { \
    uint64_t m = 0; \
    for (size_t vl; n; n -= vl, x += vl * sizeof(T), first += vl) { \
        vl = __riscv_vsetvl_e##S##m##L(n); \
        const vbool##B##_t in = __riscv_vmsleu_vx_u##S##m##L##_b##B(__riscv_vsub_vx_u##S##m##L(NUMBERS(S, L, x, vl), lo, vl), span, vl); \
        const size_t k = __riscv_vcpop_m_b##B(in, vl); \
        if (k) __riscv_vse64_v_u64m8(out + m, __riscv_vcompress_vm_u64m8(__riscv_vadd_vx_u64m8(__riscv_vid_v_u64m8(vl), first, vl), in, vl), k); \
        m += k; \
    } \
    return m; }
RANGE(uint8_t, 8, 1, 8)
RANGE(uint16_t, 16, 2, 8)
RANGE(uint32_t, 32, 4, 8)
RANGE(uint64_t, 64, 8, 8)
#undef RANGE
#define RANGE(T, S, L, B, name) RVV static uint64_t name##_rvv(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, T lo, T hi) { \
    uint64_t m = 0; \
    for (size_t vl; n; n -= vl, x += vl * sizeof(T), first += vl) { \
        vl = __riscv_vsetvl_e##S##m##L(n); \
        const vfloat##S##m##L##_t v = __riscv_vreinterpret_v_u##S##m##L##_f##S##m##L(NUMBERS(S, L, x, vl)); \
        const vbool##B##_t in = __riscv_vmand_mm_b##B(__riscv_vmfge_vf_f##S##m##L##_b##B(v, lo, vl), __riscv_vmfle_vf_f##S##m##L##_b##B(v, hi, vl), vl); \
        const size_t k = __riscv_vcpop_m_b##B(in, vl); \
        if (k) __riscv_vse64_v_u64m8(out + m, __riscv_vcompress_vm_u64m8(__riscv_vadd_vx_u64m8(__riscv_vid_v_u64m8(vl), first, vl), in, vl), k); \
        m += k; \
    } \
    return m; }
RANGE(float, 32, 4, 8, rangef4)
RANGE(double, 64, 8, 8, rangef8)
#undef RANGE

/* planes of bytes to numbers: two planes become numbers of 2 bytes (low + 255 * high + high), two of those one of 4, and so on. Not with stores of several registers: in a function
 * that alone has the vector extension, gcc 15 sets only the first register of such a group */
#define PLANE(k) (same >> (k) & 1 ? __riscv_vmv_v_x_u8m1(plane[k][0], vl) : __riscv_vle8_v_u8m1(plane[k] + at, vl))
RVV static inline vuint16m2_t pair_rvv(vuint8m1_t low, vuint8m1_t high, size_t vl) { return __riscv_vwmaccu_vx_u16m2(__riscv_vwaddu_vv_u16m2(low, high, vl), 255, high, vl); }
RVV static inline vuint32m4_t four_rvv(vuint16m2_t low, vuint16m2_t high, size_t vl) { return __riscv_vwmaccu_vx_u32m4(__riscv_vwaddu_vv_u32m4(low, high, vl), 65535, high, vl); }
RVV static void planes_rvv(uint8_t *out, const uint8_t *const *plane, uint32_t same, uint64_t n, uint32_t w) {
    if (w != 2 && w != 4 && w != 8) { planes_c(out, plane, same, n, w); return; }
    size_t vl;
    for (uint64_t at = 0; at < n; at += vl, out += vl * w) {
        vl = __riscv_vsetvl_e8m1(n - at);
        const vuint16m2_t a = pair_rvv(PLANE(0), PLANE(1), vl);
        if (w == 2) { __riscv_vse8_v_u8m2(out, __riscv_vreinterpret_v_u16m2_u8m2(a), 2 * vl); continue; }
        const vuint32m4_t b = four_rvv(a, pair_rvv(PLANE(2), PLANE(3), vl), vl);
        if (w == 4) { __riscv_vse8_v_u8m4(out, __riscv_vreinterpret_v_u32m4_u8m4(b), 4 * vl); continue; }
        const vuint32m4_t c = four_rvv(pair_rvv(PLANE(4), PLANE(5), vl), pair_rvv(PLANE(6), PLANE(7), vl), vl);
        const vuint64m8_t d = __riscv_vwmaccu_vx_u64m8(__riscv_vwaddu_vv_u64m8(b, c, vl), 0xFFFFFFFFu, c, vl);
        __riscv_vse8_v_u8m8(out, __riscv_vreinterpret_v_u64m8_u8m8(d), 8 * vl);
    }
}
#undef PLANE

/* 8 packed numbers are `bits` whole bytes. Each gets the 8 bytes from its first one on, then a shift and a mask; what lies behind the bytes read falls to the mask */
RVV static void bits_rvv(uint8_t *out, const uint8_t *in, uint64_t n, unsigned bits, unsigned w) {
    uint64_t i = 0;
    if (bits <= 57) {
        uint8_t from[64]; uint64_t by[8];
        for (unsigned k = 0; k < 8; k++) { by[k] = k * bits & 7; for (unsigned b = 0; b < 8; b++) from[8 * k + b] = (uint8_t)(k * bits / 8 + b); }
        const vuint8m4_t places = __riscv_vle8_v_u8m4(from, 64); const vuint64m4_t shift = __riscv_vle64_v_u64m4(by, 8);
        const uint64_t mask = (1ull << bits) - 1;
        for (; i + 8 <= n; i += 8, in += bits) {
            const vuint8m4_t bytes = __riscv_vle8_v_u8m4_tu(__riscv_vmv_v_x_u8m4(0, 64), in, bits);
            const vuint64m4_t v = __riscv_vand_vx_u64m4(__riscv_vsrl_vv_u64m4(__riscv_vreinterpret_v_u8m4_u64m4(__riscv_vrgather_vv_u8m4(bytes, places, 64)), shift, 8), mask, 8);
            if (w == 8) { __riscv_vse8_v_u8m4(out + 8 * i, __riscv_vreinterpret_v_u64m4_u8m4(v), 64); continue; }
            const vuint32m2_t v4 = __riscv_vncvt_x_x_w_u32m2(v, 8);
            if (w == 4) { __riscv_vse8_v_u8m2(out + 4 * i, __riscv_vreinterpret_v_u32m2_u8m2(v4), 32); continue; }
            const vuint16m1_t v2 = __riscv_vncvt_x_x_w_u16m1(v4, 8);
            if (w == 2) __riscv_vse8_v_u8m1(out + 2 * i, __riscv_vreinterpret_v_u16m1_u8m1(v2), 16); else __riscv_vse8_v_u8mf2(out + i, __riscv_vncvt_x_x_w_u8mf2(v2, 8), 8);
        }
    }
    if (i < n) bits_c(out + i * w, in, n - i, bits, w);
}

/* sums: every number plus the one before, then plus the two, four ... before; then the last sum of the round before to all */
#define SUM_LOOP(T, S, LOAD) for (size_t vl; n; n -= vl, d += vl * dw, o += vl * sizeof(T)) { \
        vl = __riscv_vsetvl_e##S##m1(n); vuint##S##m1_t v = LOAD; \
        if (zig) v = __riscv_vxor_vv_u##S##m1(__riscv_vsrl_vx_u##S##m1(v, 1, vl), __riscv_vrsub_vx_u##S##m1(__riscv_vand_vx_u##S##m1(v, 1, vl), 0, vl), vl); \
        for (size_t k = 1; k < vl; k *= 2) v = __riscv_vadd_vv_u##S##m1(v, __riscv_vslideup_vx_u##S##m1(__riscv_vmv_v_x_u##S##m1(0, vl), v, k, vl), vl); \
        v = __riscv_vadd_vx_u##S##m1(v, last, vl); \
        __riscv_vse8_v_u8m1(o, BYTES_##S(v), vl * sizeof(T)); \
        memcpy(&last, o + (vl - 1) * sizeof(T), sizeof(T)); }
RVV static void sums_rvv(uint8_t *o, const uint8_t *d, uint64_t n, uint64_t first, unsigned w, unsigned dw, int zig) {
#define START(T) T last = (T)first; memcpy(o, &last, sizeof(T)); o += sizeof(T);
#define HALF(S, D, p) __riscv_vreinterpret_v_u8mf2_u##D##mf2(__riscv_vle8_v_u8mf2(p, vl * (D / 8)))
    if (w == 1 && dw == 1) { START(uint8_t) SUM_LOOP(uint8_t, 8, __riscv_vle8_v_u8m1(d, vl)) }
    else if (w == 2 && dw == 1) { START(uint16_t) SUM_LOOP(uint16_t, 16, __riscv_vzext_vf2_u16m1(__riscv_vle8_v_u8mf2(d, vl), vl)) }
    else if (w == 2 && dw == 2) { START(uint16_t) SUM_LOOP(uint16_t, 16, NUMBERS(16, 1, d, vl)) }
    else if (w == 4 && dw == 1) { START(uint32_t) SUM_LOOP(uint32_t, 32, __riscv_vzext_vf4_u32m1(__riscv_vle8_v_u8mf4(d, vl), vl)) }
    else if (w == 4 && dw == 2) { START(uint32_t) SUM_LOOP(uint32_t, 32, __riscv_vzext_vf2_u32m1(HALF(32, 16, d), vl)) }
    else if (w == 4 && dw == 4) { START(uint32_t) SUM_LOOP(uint32_t, 32, NUMBERS(32, 1, d, vl)) }
    else if (w == 8 && dw == 1) { START(uint64_t) SUM_LOOP(uint64_t, 64, __riscv_vzext_vf8_u64m1(__riscv_vle8_v_u8mf8(d, vl), vl)) }
    else if (w == 8 && dw == 2) { START(uint64_t) SUM_LOOP(uint64_t, 64, __riscv_vzext_vf4_u64m1(__riscv_vreinterpret_v_u8mf4_u16mf4(__riscv_vle8_v_u8mf4(d, 2 * vl)), vl)) }
    else if (w == 8 && dw == 4) { START(uint64_t) SUM_LOOP(uint64_t, 64, __riscv_vzext_vf2_u64m1(HALF(64, 32, d), vl)) }
    else if (w == 8 && dw == 8) { START(uint64_t) SUM_LOOP(uint64_t, 64, NUMBERS(64, 1, d, vl)) }
    else sums_c(o, d, n, first, w, dw, zig);
#undef START
#undef HALF
}
#undef SUM_LOOP
#undef NUMBERS
#undef AS_8
#undef AS_16
#undef AS_32
#undef AS_64
#undef BYTES_8
#undef BYTES_16
#undef BYTES_32
#undef BYTES_64

/* error correction, as in intel.c: two tables of 16 */
RVV static void correct_rvv(uint8_t *out, const uint8_t *x, const uint8_t *product, uint64_t n) {
    uint8_t up[16]; for (unsigned k = 0; k < 16; k++) up[k] = product[k << 4];
    const vuint8m1_t lo = __riscv_vle8_v_u8m1(product, 16), hi = __riscv_vle8_v_u8m1(up, 16);
    for (size_t vl; n; n -= vl, x += vl, out += vl) {
        vl = __riscv_vsetvl_e8m1(n); const vuint8m1_t v = __riscv_vle8_v_u8m1(x, vl);
        const vuint8m1_t p = __riscv_vxor_vv_u8m1(__riscv_vrgather_vv_u8m1(lo, __riscv_vand_vx_u8m1(v, 15, vl), vl), __riscv_vrgather_vv_u8m1(hi, __riscv_vsrl_vx_u8m1(v, 4, vl), vl), vl);
        __riscv_vse8_v_u8m1(out, __riscv_vxor_vv_u8m1(__riscv_vle8_v_u8m1(out, vl), p, vl), vl);
    }
}

static void vk_rvv(VKernels *k) {
    k->name = "rvv"; k->range8 = range8_rvv; k->range16 = range16_rvv; k->range32 = range32_rvv; k->range64 = range64_rvv; k->rangef4 = rangef4_rvv; k->rangef8 = rangef8_rvv;
    k->planes = planes_rvv; k->bits = bits_rvv; k->sums = sums_rvv; k->correct = correct_rvv;
}
#undef RVV
#endif
