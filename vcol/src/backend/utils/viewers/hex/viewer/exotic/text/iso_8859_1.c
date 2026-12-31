/* iso_8859_1.c: the byte is the character; 0x80 to 0x9F are control characters. The nine of the Euro are only in Windows-1252 */
static void hx_latin1_get(const uint8_t *p, uint64_t n, HxChar *c) { (void)n; hx_is(c, 1, *p); }
static int hx_latin1_put(uint32_t cp, uint8_t *o) { *o = (uint8_t)cp; return cp < 0x100; }
