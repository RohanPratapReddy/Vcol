/* html.c: text with &#x20AC; and names. The bytes have to be UTF-8; the names are those that the Markdown viewer knows */
static const char *hx_html_put(const uint8_t *p, uint64_t n, WJBuf *o) {
    if (!wj_utf8(p, n)) return "the bytes are no UTF-8";
    for (uint64_t k = 0; k < n;) { uint32_t c = 0; const uint64_t l = mdv_cp(p + k, n - k, &c); if (c < 0x80 && (c > 31 || c == '\n' || c == '\r' || c == '\t') && c != 127) mdv_html(o, p + k, 1); else vu_f(o, "&#x%X;", c); k += l; }
    return NULL;
}
static const char *hx_html_get(const uint8_t *s, uint64_t n, WJBuf *o) {      /* a name that is not known stays as it stands, as in a browser */
    for (uint64_t k = 0; k < n;) { uint32_t c = 0; const uint32_t l = s[k] == '&' ? mdv_entity(s + k, n - k, &c) : 0; if (l) { mdv_put(o, c); k += l; } else { wjb_put(o, s + k, 1); k++; } }
    return NULL;
}
