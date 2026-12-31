/* ascii.c: one byte, 0x00 to 0x7F */
static void hx_ascii_get(const uint8_t *p, uint64_t n, HxChar *c) { if (n && *p < 0x80) hx_is(c, 1, *p); else hx_bad(c, 1, "above 0x7F"); }
static int hx_ascii_put(uint32_t cp, uint8_t *o) { *o = (uint8_t)cp; return cp < 0x80; }
/* the names of what cannot be seen */
static const char *hx_control(uint32_t c) {
    static const char *const low[] = {"NUL null", "SOH start of heading", "STX start of text", "ETX end of text", "EOT end of transmission", "ENQ enquiry", "ACK acknowledge", "BEL bell", "BS backspace", "HT tab", "LF line feed", "VT vertical tab", "FF form feed", "CR carriage return", "SO shift out", "SI shift in",
        "DLE data link escape", "DC1 device control 1", "DC2 device control 2", "DC3 device control 3", "DC4 device control 4", "NAK negative acknowledge", "SYN synchronous idle", "ETB end of block", "CAN cancel", "EM end of medium", "SUB substitute", "ESC escape", "FS file separator", "GS group separator", "RS record separator", "US unit separator", "SP space"};
    return c <= 32 ? low[c] : c == 127 ? "DEL delete" : c == 0x85 ? "NEL next line" : c == 0xA0 ? "NBSP space that does not break" : c >= 128 && c < 160 ? "a control character" : c == 0xFEFF ? "byte order mark" : NULL;
}
