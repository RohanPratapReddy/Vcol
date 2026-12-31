/* euc_kr.c: one or two bytes, tables.h. With the additions of Windows-949 */
static void hx_euckr_get(const uint8_t *p, uint64_t n, HxChar *c) { if (*p < 0x80) hx_is(c, 1, *p); else hx_pair(HXT_EUC_KR, p, n, c); }
static int hx_euckr_put(uint32_t cp, uint8_t *o) { if (cp < 0x80) { *o = (uint8_t)cp; return 1; } return hx_pair_put(HXT_EUC_KR, cp, o); }
