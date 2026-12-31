/* tables.c: see tables.h. The image is part of the program, as constant data: the system maps it, loads the pages that are touched and shares them between all that run it */
#include "tables.h"
#include "../../../tables/tables_data.h"                               /* made together with tables/characters.vtab, the same bytes */

static const HxtImage hxt_own = {hxt_data, 0}, *hxt_now = &hxt_own;
static const HxtImage *hxt_image(void) { return __atomic_load_n(&hxt_now, __ATOMIC_ACQUIRE); }
static uint32_t hxt_16(const HxtImage *t, uint64_t at) { const uint16_t v = t->v[at / 2]; return t->swap ? (uint16_t)(v >> 8 | v << 8) : v; }      /* at: bytes */
static uint32_t hxt_32(const HxtImage *t, uint64_t at) { return hxt_16(t, at) | hxt_16(t, at + 2) << 16; }
static HxtHead hxt_head(const HxtImage *t, int k) {
    const uint64_t h = 64 + 64 * (uint64_t)k; const uint32_t l = hxt_16(t, h + 16), s = hxt_16(t, h + 18);
    const HxtHead r = {(uint8_t)l, (uint8_t)(l >> 8), (uint8_t)s, (uint8_t)(s >> 8), hxt_32(t, h + 24), hxt_32(t, h + 32), hxt_32(t, h + 36), hxt_32(t, h + 40), hxt_32(t, h + 44), hxt_32(t, h + 48), hxt_32(t, h + 52)};
    return r;
}
/* the character of two bytes, 0: none. Beyond 10FFFF: two of them */
static uint32_t hxt_get(int k, uint8_t lead, uint8_t second) {
    const HxtImage *t = hxt_image(); const HxtHead h = hxt_head(t, k);
    if (lead < h.l0 || lead > h.l1 || second < h.t0 || second > h.t1) return 0;
    const uint32_t c = hxt_16(t, h.array + 2ull * ((uint32_t)(lead - h.l0) * (uint32_t)(h.t1 - h.t0 + 1) + (uint32_t)(second - h.t0))), code = (uint32_t)lead << 8 | second;
    if (c || k != HXT_BIG5) return c;
    uint32_t a = 0, b = h.nlist;
    while (a < b) { const uint32_t m = (a + b) / 2; if (hxt_32(t, h.list + 8ull * m) < code) a = m + 1; else b = m; }
    return a < h.nlist && hxt_32(t, h.list + 8ull * a) == code ? hxt_32(t, h.list + 8ull * a + 4) : 0;
}
static uint32_t hxt_put(int k, uint32_t c) {                          /* its two bytes, 0: it has none */
    const HxtImage *t = hxt_image(); const HxtHead h = hxt_head(t, k);
    if (c > 0xFFFF) { for (uint32_t i = 0; k == HXT_BIG5 && i < h.nlist; i++) if (hxt_32(t, h.list + 8ull * i + 4) == c) return hxt_32(t, h.list + 8ull * i); return 0; }
    uint32_t at = h.slots ? (uint32_t)((uint64_t)(uint32_t)(c * h.mult) * h.slots >> 32) : 0;
    for (uint32_t i = 0; i <= h.most && i < h.slots; i++) {
        const uint32_t code = hxt_16(t, h.map + 4ull * at + 2);
        if (!code) return 0;
        if (hxt_16(t, h.map + 4ull * at) == c) return code;
        if (++at == h.slots) at = 0;
    }
    return 0;
}
/* a stretch of GB18030: place (a number of a four byte character) -> character, or back. UINT32_MAX: none */
static uint32_t hxt_stretch(uint32_t x, int back) {
    const HxtImage *t = hxt_image(); const HxtHead h = hxt_head(t, HXT_GB18030); const uint64_t key = back ? 4 : 0; uint32_t a = 0, b = h.nlist;
    while (a < b) { const uint32_t m = (a + b) / 2; if (hxt_32(t, h.list + 8ull * m + key) <= x) a = m + 1; else b = m; }
    return a ? x - hxt_32(t, h.list + 8ull * (a - 1) + key) + hxt_32(t, h.list + 8ull * (a - 1) + 4 - key) : UINT32_MAX;
}
/* is it whole, and does nothing in it lead outside? crc: of the bytes behind the first 64, as they lie there. -> what is wrong */
static const char *hxt_wrong(const HxtImage *t, uint64_t size, uint32_t crc) {
    static const char *const name[] = {"shift-jis", "euc-kr", "gb18030", "big5"};
    if (size < 64 + 64 * HXT_ALL || size % 64 || size > 1u << 30 || hxt_32(t, 0) != 0x42415456 || hxt_32(t, 4) != 1 || hxt_32(t, 8) != HXT_ALL || hxt_32(t, 16) != size || hxt_32(t, 20)) return "this is no VTAB of version 1 with these four tables";
    if (hxt_32(t, 24) != crc) return "its checksum is wrong";
    for (int k = 0; k < HXT_ALL; k++) {
        const HxtHead h = hxt_head(t, k); const uint64_t at = 64 + 64 * (uint64_t)k; const size_t n = strlen(name[k]);
        for (size_t i = 0; i <= n; i++) if ((uint8_t)(hxt_16(t, at + (i & ~(size_t)1)) >> (i & 1 ? 8 : 0)) != (uint8_t)name[k][i]) return "its tables have other names";
        if (h.l0 > h.l1 || h.t0 > h.t1 || hxt_32(t, at + 28) != (uint32_t)(h.l1 - h.l0 + 1) * (uint32_t)(h.t1 - h.t0 + 1) || (h.array | h.map | h.list) & 3) return "the size of an array is wrong";
        if (h.array + 2ull * hxt_32(t, at + 28) > size || h.map + 4ull * h.slots > size || h.list + 8ull * h.nlist > size || (uint64_t)h.slots >= 1u << 20) return "a table reaches beyond the end";
    }
    return NULL;
}
