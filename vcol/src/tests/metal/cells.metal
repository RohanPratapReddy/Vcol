/* The steps of kernels/gpu/nvidia/cells_device.h for Apple's Metal: the same jobs (CardCell in kernels/gpu/gpu.h), the same bytes. A trial, not part of the library.
 * Addresses are offsets: sources, tables and the list lie in one buffer, results in another. Metal has no double: quotients are made with whole numbers.
 * Nothing is checked here, the processor has done it. */
#include <metal_stdlib>
using namespace metal;
struct CardCell { ulong to, src[8], fixed, base, add, table, by; uint n, group, kind, bits, sw, w, sums, zig; };
struct Push { ulong cells, which; };

static ulong number(device const uchar *p, ulong i, uint w) {
    if (w == 8) return ((device const ulong *)p)[i];
    if (w == 4) return ((device const uint *)p)[i];
    if (w == 2) return ((device const ushort *)p)[i];
    return p[i];
}
static ulong source(device const uchar *s, device const CardCell &c, uint i, uint g) {
    if (c.kind == 0) {
        ulong v = c.fixed;
        for (uint b = 0; b < c.sw; b++) if (c.src[b] != 0) v |= (ulong)s[c.src[b] + i] << (8 * b);
        return v;
    }
    if (c.kind == 1) {
        const ulong at = (ulong)i * c.bits;
        device const uchar *p = s + c.src[0] + at / 8;
        const uint sh = (uint)(at & 7), bytes = (sh + c.bits + 7) / 8;
        ulong v = 0;
        for (uint b = 0; b < bytes && b < 8; b++) v |= (ulong)p[b] << (8 * b);
        v >>= sh;
        if (bytes == 9) v |= (ulong)p[8] << (64 - sh);
        return c.bits == 64 ? v : v & (((ulong)1 << c.bits) - 1);
    }
    if (c.kind == 3) {
        device const ulong *base = (device const ulong *)(s + c.base);
        device const uint *ends = (device const uint *)(s + c.src[1]);
        uint lo = (uint)base[g], hi = (uint)base[g + 1];
        while (lo < hi) { const uint mid = (lo + hi) / 2; if (ends[mid] > i) hi = mid; else lo = mid + 1; }
        return number(s + c.src[0], lo, c.sw);
    }
    return number(s + c.src[0], i, c.sw);
}
/* m / 2^drop, rounded to the nearest, half to even; more: something lies below m */
static ulong near(ulong m, uint drop, bool more) {
    const ulong low = m & (((ulong)1 << drop) - 1), half_ = (ulong)1 << (drop - 1), q = m >> drop;
    return q + (low > half_ || (low == half_ && (more || (q & 1))) ? 1 : 0);
}
/* (double)v / by as C computes it; by: the bits of a double, a whole number from 1 to 10^18. w 4: that as float */
static ulong quotient(ulong v, ulong by, uint w) {
    if (v == 0) return 0;
    const bool minus = (v >> 63) != 0;
    if (minus) v = 0 - v;
    const uint high = (uint)(v >> 32);
    int e = high ? 63 - (int)clz(high) : 31 - (int)clz((uint)v);
    ulong a = e <= 52 ? v << (52 - e) : near(v, (uint)(e - 52), false);
    if (a >> 53) { a >>= 1; e++; }
    const ulong one = (ulong)1 << 52, b = (by & (one - 1)) | one;
    ulong q = a >= b ? 1 : 0, r = a - (a >= b ? b : 0);
    for (int k = 0; k < 5; k++) { r <<= 11; const ulong d = r / b; r -= d * b; q = q << 11 | d; }        /* 55 bits behind the point */
    int x = e - ((int)(by >> 52 & 2047) - 1023);
    uint cut = 3;
    if (!(q >> 55)) { cut = 2; x--; }
    ulong m = near(q, cut, r != 0);
    if (m >> 53) { m >>= 1; x++; }
    if (w == 8) return (minus ? (ulong)1 << 63 : 0) | (ulong)(x + 1023) << 52 | (m & (one - 1));
    ulong f = near(m, 29, false);
    if (f >> 24) { f >>= 1; x++; }
    return (minus ? (ulong)1 << 31 : 0) | (ulong)(x + 127) << 23 | (f & 0x7fffff);
}
kernel void vcol_cells(device const uchar *s [[buffer(0)]], device uchar *out [[buffer(1)]], constant Push &push [[buffer(2)]], threadgroup ulong *sum [[threadgroup(0)]],
                       uint group [[threadgroup_position_in_grid]], uint t [[thread_position_in_threadgroup]]) {
    device const CardCell &c = ((device const CardCell *)(s + push.cells))[((device const uint *)(s + push.which))[group]];
    const uint g = group - c.group, i = g * 256 + t, n = c.n, w = c.w;
    ulong v = 0;
    if (!c.sums) { if (i < n) v = source(s, c, i, g); }
    else {
        if (t == 0) v = ((device const ulong *)(s + c.base))[g];
        else if (i < n) { v = source(s, c, i - 1, g); if (c.zig) v = (v >> 1) ^ (0 - (v & 1)); }
        sum[t] = v;
        for (uint d = 1, from = 0; d < 256; d *= 2, from ^= 256) {
            threadgroup_barrier(mem_flags::mem_threadgroup);
            sum[(from ^ 256) + t] = sum[from + t] + (t >= d ? sum[from + t - d] : 0);
        }
        threadgroup_barrier(mem_flags::mem_threadgroup);
        v = sum[t];
    }
    if (i >= n) return;
    v += c.add;
    if (c.table != 0) v = number(s + c.table, v, w);
    else if (c.by != 0) v = quotient(v, c.by, w);
    device uchar *o = out + c.to;
    if (w == 8) ((device ulong *)o)[i] = v;
    else if (w == 4) ((device uint *)o)[i] = (uint)v;
    else if (w == 2) ((device ushort *)o)[i] = (ushort)v;
    else o[i] = (uchar)v;
}
