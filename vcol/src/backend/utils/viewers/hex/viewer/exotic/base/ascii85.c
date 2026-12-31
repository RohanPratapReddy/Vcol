/* ascii85.c: as Adobe has it, between <~ and ~>, z for four zero bytes */
static const char *hx_ascii85_put(const uint8_t *p, uint64_t n, WJBuf *o) { vu_s(o, "<~"); hx_85_put(p, n, NULL, 1, o); vu_s(o, "~>"); return NULL; }
static const char *hx_ascii85_get(const uint8_t *s, uint64_t n, WJBuf *o) {      /* also without the marks */
    while (n && mdm_blank(*s)) { s++; n--; }
    while (n && mdm_blank(s[n - 1])) n--;
    if (n > 1 && s[0] == '<' && s[1] == '~') { s += 2; n -= 2; }
    if (n > 1 && s[n - 1] == '>' && s[n - 2] == '~') n -= 2;
    return hx_85_get(s, n, NULL, 1, o);
}
