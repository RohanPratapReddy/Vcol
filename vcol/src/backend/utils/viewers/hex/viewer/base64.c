/* base64.c: RFC 4648. The work itself is done by what Vcol has already (db/nosql) */
static const char *hx_base64_put(const uint8_t *p, uint64_t n, WJBuf *o) { cl_b64(p, n, o); return NULL; }
/* white space is left out, for all notations of this kind. -> without = at the end */
static void hx_dense(const uint8_t *s, uint64_t n, WJBuf *o) { wjb_put(o, "", 0); for (uint64_t k = 0; k < n; k++) if (!mdm_blank(s[k])) wjb_put(o, s + k, 1); while (o->n && o->p[o->n - 1] == '=') o->n--; }
static const char *hx_base64_get(const uint8_t *s, uint64_t n, WJBuf *o) {
    WJBuf t = {NULL, 0, 0}; hx_dense(s, n, &t);
    const int bad = t.n % 4 == 1 || cv_unb64(t.p, t.n, o);
    free(t.p); return bad ? "this is no Base64" : NULL;
}
