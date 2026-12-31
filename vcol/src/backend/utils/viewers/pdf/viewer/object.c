/* object.c: the values of a PDF, where they stand in the file, how they are packed and locked. Part of vcol.c, through ../pdf.c. The file may come from anybody: every place is checked, nothing is followed for ever */
#include "viewer.h"

static void *pdm(PdArena *m, size_t n) {                              /* zeroed */
    n = (n + 15) & ~(size_t)15;
    if (!m->b || m->b->n - m->b->at < n) { const size_t room = n > 65536 ? n : 65536; PdBlock *b = (PdBlock *)edit_xmalloc(sizeof *b + room); b->next = m->b; b->n = room; b->at = 0; m->b = b; }
    uint8_t *p = (uint8_t *)(m->b + 1) + m->b->at; m->b->at += n; memset(p, 0, n); return p;
}
static void pdm_free(PdArena *m) { while (m->b) { PdBlock *b = m->b; m->b = b->next; free(b); } }
static const uint8_t *pdm_copy(PdArena *m, const void *p, uint64_t n) { uint8_t *o = (uint8_t *)pdm(m, (size_t)n + 1); if (n) memcpy(o, p, (size_t)n); return o; }

/* ================================================================ values */

static int pdl_white(uint8_t c) { return c == 32 || (c >= 9 && c <= 13 && c != 11) || !c; }
static int pdl_apart(uint8_t c) { return pdl_white(c) || strchr("()<>[]{}/%", c) != NULL; }
static void pdl_skip(PdLex *l) { while (l->at < l->n) { const uint8_t c = l->p[l->at]; if (pdl_white(c)) l->at++; else if (c == '%') { while (l->at < l->n && l->p[l->at] != '\n' && l->p[l->at] != '\r') l->at++; } else return; } }
static int pdl_says(const PdLex *l, const char *w) { const size_t n = strlen(w); return l->n - l->at >= n && !memcmp(l->p + l->at, w, n) && (l->at + n == l->n || pdl_apart(l->p[l->at + n])); }
static void pdl_string(PdLex *l, PdV *o) {                            /* behind ( */
    WJBuf b = {NULL, 0, 0}; int deep = 1;
    while (l->at < l->n) {
        uint8_t c = l->p[l->at++];
        if (c == '(') deep++; else if (c == ')' && !--deep) break;
        if (c == '\\' && l->at < l->n) {
            c = l->p[l->at++];
            if (c >= '0' && c <= '7') { uint32_t v = (uint32_t)c - '0'; for (int k = 0; k < 2 && l->at < l->n && l->p[l->at] >= '0' && l->p[l->at] <= '7'; k++) v = v * 8 + l->p[l->at++] - '0'; c = (uint8_t)v; }
            else if (c == '\n') continue;
            else if (c == '\r') { if (l->at < l->n && l->p[l->at] == '\n') l->at++; continue; }
            else c = c == 'n' ? '\n' : c == 'r' ? '\r' : c == 't' ? '\t' : c == 'b' ? '\b' : c == 'f' ? '\f' : c;
        } else if (c == '\r') { c = '\n'; if (l->at < l->n && l->p[l->at] == '\n') l->at++; }
        wjb_put(&b, &c, 1);
    }
    o->kind = PD_STR; o->n = (uint32_t)b.n; o->s = pdm_copy(l->m, b.p, b.n); free(b.p);
}
static void pdl_hex(PdLex *l, PdV *o) {                               /* behind < */
    WJBuf b = {NULL, 0, 0}; int half = -1;
    while (l->at < l->n && l->p[l->at] != '>') { const int d = hx_digit(l->p[l->at++]); if (d < 0) continue; if (half < 0) half = d; else { const uint8_t c = (uint8_t)(half << 4 | d); wjb_put(&b, &c, 1); half = -1; } }
    if (half >= 0) { const uint8_t c = (uint8_t)(half << 4); wjb_put(&b, &c, 1); }
    if (l->at < l->n) l->at++;
    o->kind = PD_STR; o->n = (uint32_t)b.n; o->s = pdm_copy(l->m, b.p, b.n); free(b.p);
}
static void pdl_name(PdLex *l, PdV *o) {                              /* behind / */
    const uint64_t from = l->at; int odd = 0; while (l->at < l->n && !pdl_apart(l->p[l->at])) odd |= l->p[l->at++] == '#';
    o->kind = PD_NAME; o->n = (uint32_t)(l->at - from); o->s = l->p + from;
    if (odd) { uint8_t *w = (uint8_t *)pdm(l->m, o->n + 1u); uint32_t n = 0; for (uint32_t k = 0; k < o->n; k++) { if (o->s[k] == '#' && k + 2 < o->n && hx_digit(o->s[k + 1]) >= 0 && hx_digit(o->s[k + 2]) >= 0) { w[n++] = (uint8_t)(hx_digit(o->s[k + 1]) << 4 | hx_digit(o->s[k + 2])); k += 2; } else w[n++] = o->s[k]; } o->s = w; o->n = n; }
}
static int pdl_number(PdLex *l, PdV *o) {
    uint64_t k = l->at; int minus = 0, dot = 0, digits = 0; double v = 0, part = 1; int64_t i = 0;
    while (k < l->n && (l->p[k] == '+' || l->p[k] == '-')) { minus |= l->p[k] == '-'; k++; }
    for (; k < l->n; k++) { const uint8_t c = l->p[k]; if (c == '.' && !dot) { dot = 1; continue; } if (!mdm_digit(c)) break; digits++; if (dot) v += (c - '0') * (part /= 10); else { v = v * 10 + (c - '0'); if (i < INT64_MAX / 20) i = i * 10 + (c - '0'); } }
    if (!digits && !dot) return 0;
    while (k < l->n && !pdl_apart(l->p[k])) k++;                      /* 1.2.3 and 5-3, which some programs write */
    l->at = k; o->kind = dot ? PD_REAL : PD_INT; o->i = minus ? -i : i; o->f = minus ? -v : v; return 1;
}
static int pdl_value(PdLex *l, PdV *o) {                              /* the next one; 0: there is none. What is no value (obj, Tj, ]) is a WORD */
    memset(o, 0, sizeof *o); pdl_skip(l);
    if (l->at >= l->n) return 0;
    const uint8_t c = l->p[l->at];
    if (c == '(') { l->at++; pdl_string(l, o); return 1; }
    if (c == '/') { l->at++; pdl_name(l, o); return 1; }
    const int dict = c == '<' && l->at + 1 < l->n && l->p[l->at + 1] == '<';
    if (c == '<' && !dict) { l->at++; pdl_hex(l, o); return 1; }
    if (c == '[' || dict) {
        PdV *a = NULL; uint32_t n = 0, cap = 0; l->at += dict ? 2 : 1;
        if (++l->deep > PD_DEEP) { l->at = l->n; l->deep--; return 0; }
        for (;;) {
            PdV x;
            if (!pdl_value(l, &x)) break;
            if (x.kind == PD_WORD) { if (x.n == 1 && *x.s == ']') { if (!dict) break; continue; } if (x.n == 2 && !memcmp(x.s, ">>", 2)) { if (!dict) l->at -= 2; break; } if ((x.n == 6 && !memcmp(x.s, "endobj", 6)) || (x.n == 6 && !memcmp(x.s, "stream", 6))) { l->at -= 6; break; } if (dict && !(n & 1)) continue; memset(&x, 0, sizeof x); }
            if (dict && !(n & 1) && x.kind != PD_NAME) continue;
            if (n == cap) { cap = cap ? 2 * cap : 16; a = (PdV *)edit_xrealloc(a, (size_t)cap * sizeof *a); }
            a[n++] = x;
        }
        l->deep--; o->kind = dict ? PD_DICT : PD_ARR; o->n = dict ? n / 2 : n; o->a = (PdV *)pdm(l->m, ((size_t)n + 1) * sizeof *a); if (n) memcpy(o->a, a, (size_t)n * sizeof *a);
        free(a); return 1;
    }
    if (mdm_digit(c) || c == '+' || c == '-' || c == '.') {
        if (pdl_number(l, o)) {
            if (l->refs && o->kind == PD_INT && o->i >= 0) {          /* 12 0 R */
                PdLex k = *l; PdV g; pdl_skip(&k);
                if (k.at < k.n && mdm_digit(k.p[k.at]) && pdl_number(&k, &g) && g.kind == PD_INT) { pdl_skip(&k); if (pdl_says(&k, "R")) { l->at = k.at + 1; o->kind = PD_REF; o->gen = (uint32_t)g.i; } }
            }
            return 1;
        }
    }
    const uint64_t from = l->at;
    if (c == '>' && l->at + 1 < l->n && l->p[l->at + 1] == '>') l->at += 2; else if (pdl_apart(c)) l->at++; else while (l->at < l->n && !pdl_apart(l->p[l->at])) l->at++;
    o->kind = PD_WORD; o->s = l->p + from; o->n = (uint32_t)(l->at - from);
    if (o->n == 4 && !memcmp(o->s, "true", 4)) { o->kind = PD_BOOL; o->i = 1; } else if (o->n == 5 && !memcmp(o->s, "false", 5)) o->kind = PD_BOOL; else if (o->n == 4 && !memcmp(o->s, "null", 4)) o->kind = PD_NULL;
    return 1;
}
static uint64_t pd_seek(const uint8_t *p, uint64_t n, uint64_t at, const char *w) {      /* the next place of w; UINT64_MAX */
    const size_t l = strlen(w);
    while (at + l <= n) { const uint8_t *e = (const uint8_t *)memchr(p + at, *w, (size_t)(n - at - l + 1)); if (!e) break; at = (uint64_t)(e - p); if (!memcmp(e, w, l)) return at; at++; }
    return UINT64_MAX;
}
static int pd_is(const PdV *x, const char *name) { return (x->kind == PD_NAME || x->kind == PD_WORD) && x->n == strlen(name) && !memcmp(x->s, name, x->n); }
static const PdV *pd_raw(const PdV *d, const char *key) { if (d->kind == PD_DICT || d->kind == PD_STREAM) for (uint32_t k = 0; k < d->n; k++) if (pd_is(&d->a[2 * k], key)) return &d->a[2 * k + 1]; return &pd_none; }
static const PdV *pd_obj(VcolPdf *v, int64_t no);
static const PdV *pd_see(VcolPdf *v, const PdV *x) { for (int k = 0; x->kind == PD_REF; k++) { if (k > 30) return &pd_none; x = pd_obj(v, x->i); } return x; }      /* never NULL */
static const PdV *pd_get(VcolPdf *v, const PdV *d, const char *key) { return pd_see(v, pd_raw(d, key)); }
static const PdV *pd_at(VcolPdf *v, const PdV *a, uint32_t k) { return a->kind == PD_ARR && k < a->n ? pd_see(v, &a->a[k]) : &pd_none; }
static double pd_num(const PdV *x, double none) { return x->kind == PD_INT || x->kind == PD_REAL ? x->f : none; }
static int64_t pd_int(const PdV *x, int64_t none) { return x->kind == PD_INT ? x->i : x->kind == PD_REAL && fabs(x->f) < 1e15 ? (int64_t)x->f : none; }
static int pd_true(const PdV *x) { return x->kind == PD_BOOL && x->i; }
static int pd_dict(const PdV *x) { return x->kind == PD_DICT || x->kind == PD_STREAM; }
static uint32_t pd_nums(VcolPdf *v, const PdV *a, double *o, uint32_t most) { uint32_t k = 0; if (a->kind != PD_ARR) return 0; for (; k < a->n && k < most; k++) o[k] = pd_num(pd_at(v, a, k), 0); return k; }

/* ================================================================ locked files */

static void pdk_rc4(const uint8_t *key, uint32_t nk, const uint8_t *p, uint64_t n, uint8_t *o) {
    uint8_t s[256], t; uint32_t i = 0, j = 0; for (int k = 0; k < 256; k++) s[k] = (uint8_t)k;
    for (uint32_t k = 0; k < 256; k++) { j = (j + s[k] + key[k % nk]) & 255; t = s[k]; s[k] = s[j]; s[j] = t; }
    j = 0; for (uint64_t k = 0; k < n; k++) { i = (i + 1) & 255; j = (j + s[i]) & 255; t = s[i]; s[i] = s[j]; s[j] = t; o[k] = p[k] ^ s[(s[i] + s[j]) & 255]; }
}
static int pdk_aes(const uint8_t *key, uint32_t nk, const uint8_t iv[16], const uint8_t *p, uint64_t n, int on, uint8_t *o) {      /* whole blocks, no filling. on 1: lock */
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new(); int l = 0; const int ok = c && n < INT32_MAX && EVP_CipherInit_ex(c, nk == 32 ? EVP_aes_256_cbc() : EVP_aes_128_cbc(), NULL, key, iv, on) == 1 && EVP_CIPHER_CTX_set_padding(c, 0) == 1 && EVP_CipherUpdate(c, o, &l, p, (int)n) == 1;
    EVP_CIPHER_CTX_free(c); return ok ? 0 : -1;
}
static const uint8_t pdk_fill[32] = {0x28, 0xBF, 0x4E, 0x5E, 0x4E, 0x75, 0x8A, 0x41, 0x64, 0x00, 0x4E, 0x56, 0xFF, 0xFA, 0x01, 0x08, 0x2E, 0x2E, 0x00, 0xB6, 0xD0, 0x68, 0x3E, 0x80, 0x2F, 0x0C, 0xA9, 0xFE, 0x64, 0x53, 0x69, 0x7A};
static void pdk_padded(const uint8_t *w, size_t n, uint8_t o[32]) { if (n > 32) n = 32; memcpy(o, w, n); memcpy(o + n, pdk_fill, 32 - n); }
static void pdk_old_key(const PdLock *l, const uint8_t w[32], const PdV *O, uint32_t rights, const PdV *id, uint8_t key[16]) {
    uint8_t b[32 + 32 + 4 + 256 + 4]; uint32_t n = 64; const uint32_t ni = id->kind == PD_STR ? id->n > 256 ? 256 : id->n : 0; memcpy(b, w, 32); memcpy(b + 32, O->s, 32);
    for (int k = 0; k < 4; k++) b[n++] = (uint8_t)(rights >> 8 * k);
    if (ni) memcpy(b + n, id->s, ni);
    n += ni; if (l->r >= 4 && !l->meta) { memset(b + n, 0xFF, 4); n += 4; }
    xh_md5(b, n, key); if (l->r >= 3) for (int k = 0; k < 50; k++) { uint8_t t[16]; memcpy(t, key, 16); xh_md5(t, l->nkey, key); }
}
static int pdk_old_fits(const PdLock *l, const uint8_t *key, const PdV *U, const PdV *id) {
    uint8_t b[32 + 256], o[32], x[16]; const uint32_t ni = id->kind == PD_STR ? id->n > 256 ? 256 : id->n : 0;
    if (l->r == 2) { pdk_rc4(key, l->nkey, pdk_fill, 32, o); return !memcmp(o, U->s, 32); }
    memcpy(b, pdk_fill, 32); if (ni) memcpy(b + 32, id->s, ni);
    xh_md5(b, 32 + ni, o); for (int k = 0; k < 20; k++) { for (uint32_t i = 0; i < l->nkey; i++) x[i] = key[i] ^ (uint8_t)k; uint8_t t[16]; memcpy(t, o, 16); pdk_rc4(x, l->nkey, t, 16, o); }
    return !memcmp(o, U->s, 16);
}
static int pdk_hash(int r, const uint8_t *w, size_t nw, const uint8_t *salt, const uint8_t *more, uint8_t k[64]) {      /* of revisions 5 and 6. more: 48 bytes, or NULL */
    uint8_t b[127 + 64 + 48]; size_t n = nw, nk = 32; const size_t nm = more ? 48 : 0; memcpy(b, w, nw); memcpy(b + n, salt, 8); n += 8; if (more) { memcpy(b + n, more, 48); n += 48; }
    v9_sha256(b, n, k); if (r < 6) return 0;
    const size_t most = 64 * sizeof b; uint8_t *one = (uint8_t *)edit_xmalloc(2 * most), *e = one + most; int rc = 0;
    for (int i = 0, last = 0; i < 64 || last > i - 32; i++) {
        const size_t each = nw + nk + nm; uint32_t sum = 0; unsigned int got = 0;
        for (int c = 0; c < 64; c++) { uint8_t *q = one + (size_t)c * each; memcpy(q, w, nw); memcpy(q + nw, k, nk); if (nm) memcpy(q + nw + nk, more, nm); }
        if ((rc = pdk_aes(k, 16, k + 16, one, 64 * each, 1, e))) break;
        for (int c = 0; c < 16; c++) sum += e[c];
        last = e[64 * each - 1]; if (EVP_Digest(e, 64 * each, k, &got, sum % 3 == 0 ? EVP_sha256() : sum % 3 == 1 ? EVP_sha384() : EVP_sha512(), NULL) != 1) { rc = -1; break; }
        nk = got;
    }
    free(one); return rc;
}
static char pdk_way(VcolPdf *v, const PdV *e, const char *which) {    /* how strings, or streams, are locked in version 4 and 5 */
    const PdV *name = pd_get(v, e, which), *cf = pd_get(v, e, "CF"); if (name->kind != PD_NAME || pd_is(name, "Identity") || cf->kind != PD_DICT) return 0;
    for (uint32_t k = 0; k < cf->n; k++) if (cf->a[2 * k].n == name->n && !memcmp(cf->a[2 * k].s, name->s, name->n)) { const PdV *m = pd_get(v, pd_see(v, &cf->a[2 * k + 1]), "CFM"); return pd_is(m, "V2") ? 'r' : pd_is(m, "AESV2") ? 'a' : pd_is(m, "AESV3") ? 'A' : 0; }
    return 0;
}
static int pdk_open(VcolPdf *v, const char *password, char *err, size_t errlen) {
    const PdV *raw = pd_raw(v->trailer, "Encrypt"), *e = pd_see(v, raw), *O = pd_get(v, e, "O"), *U = pd_get(v, e, "U"), *id = pd_at(v, pd_get(v, v->trailer, "ID"), 0); PdLock *l = &v->lock; const uint8_t *w = (const uint8_t *)(password ? password : ""); size_t nw = strlen((const char *)w); int fits = 0;
    if (e->kind != PD_DICT) return VU_OK;
    v->lockno = raw->kind == PD_REF ? raw->i : -1; const int64_t ver = pd_int(pd_get(v, e, "V"), 0), bits = pd_int(pd_get(v, e, "Length"), 40); const PdV *meta = pd_get(v, e, "EncryptMetadata"); l->r = (int)pd_int(pd_get(v, e, "R"), 0); l->meta = meta->kind != PD_BOOL || meta->i;
    if (!pd_is(pd_get(v, e, "Filter"), "Standard") || ver < 1 || ver > 5 || ver == 3 || l->r < 2 || l->r > 6) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: it is locked in a way that is not known here", v->path);
    if (O->kind != PD_STR || U->kind != PD_STR || O->n < (ver == 5 ? 48u : 32u) || U->n < (ver == 5 ? 48u : 32u)) return vu_fail(err, errlen, VU_E_DATA, "%s: its lock is damaged", v->path);
    if (ver < 4) { l->stm = l->str = 'r'; l->nkey = ver == 1 ? 5 : bits >= 40 && bits <= 128 ? (uint32_t)bits / 8 : 5; } else { l->stm = pdk_way(v, e, "StmF"); l->str = pdk_way(v, e, "StrF"); l->nkey = ver == 5 ? 32 : 16; }
    if (ver == 5) {
        const PdV *OE = pd_get(v, e, "OE"), *UE = pd_get(v, e, "UE"); uint8_t k[64]; const uint8_t zero[16] = {0}; if (nw > 127) nw = 127;
        if (OE->kind != PD_STR || UE->kind != PD_STR || OE->n < 32 || UE->n < 32) return vu_fail(err, errlen, VU_E_DATA, "%s: its lock is damaged", v->path);
        for (int own = 0; own < 2 && !fits; own++) { const PdV *a = own ? O : U; if (pdk_hash(l->r, w, nw, a->s + 32, own ? U->s : NULL, k) || memcmp(k, a->s, 32)) continue; fits = !pdk_hash(l->r, w, nw, a->s + 40, own ? U->s : NULL, k) && !pdk_aes(k, 32, zero, own ? OE->s : UE->s, 32, 0, l->key); }
    } else {
        uint8_t p[32], t[32]; const uint32_t rights = (uint32_t)pd_int(pd_get(v, e, "P"), 0); pdk_padded(w, nw, p); pdk_old_key(l, p, O, rights, id, l->key); fits = pdk_old_fits(l, l->key, U, id);
        if (!fits) {                                                  /* the password of the owner opens the one of the user */
            uint8_t k[16], x[16]; xh_md5(p, 32, k); if (l->r >= 3) for (int i = 0; i < 50; i++) { uint8_t q[16]; memcpy(q, k, 16); xh_md5(q, 16, k); }
            memcpy(t, O->s, 32); for (int i = l->r >= 3 ? 19 : 0; i >= 0; i--) { uint8_t q[32]; memcpy(q, t, 32); for (uint32_t c = 0; c < l->nkey; c++) x[c] = k[c] ^ (uint8_t)i; pdk_rc4(x, l->nkey, q, 32, t); }
            pdk_old_key(l, t, O, rights, id, l->key); fits = pdk_old_fits(l, l->key, U, id);
        }
    }
    if (!fits) return vu_fail(err, errlen, VU_E_PERM, password && *password ? "%s: the password is not right" : "%s: it is protected by a password", v->path);
    l->on = 1; return VU_OK;
}
static uint64_t pdk_plain(const PdLock *l, char how, int64_t no, uint32_t gen, const uint8_t *p, uint64_t n, uint8_t *o) {      /* o: room for n bytes. -> how many it are */
    uint8_t b[32 + 9], key[16]; const uint8_t *k = l->key; uint32_t nk = 32;
    if (!how) { if (n) memcpy(o, p, (size_t)n); return n; }
    if (how != 'A') { uint32_t m = l->nkey; memcpy(b, l->key, m); for (int i = 0; i < 3; i++) b[m++] = (uint8_t)(no >> 8 * i); b[m++] = (uint8_t)gen; b[m++] = (uint8_t)(gen >> 8); if (how == 'a') { memcpy(b + m, "sAlT", 4); m += 4; } xh_md5(b, m, key); k = key; nk = l->nkey + 5 > 16 ? 16 : l->nkey + 5; }
    if (how == 'r') { pdk_rc4(k, nk, p, n, o); return n; }
    if (n < 32) return 0;
    uint64_t m = (n - 16) & ~15ull; if (pdk_aes(k, nk, p, p + 16, m, 0, o)) return 0;
    return o[m - 1] && o[m - 1] <= 16 ? m - o[m - 1] : m;
}
static void pdk_strings(VcolPdf *v, PdV *x, int64_t no, uint32_t gen) {
    if (x->kind == PD_STR) { uint8_t *o = (uint8_t *)pdm(&v->mem, x->n + 1u); x->n = (uint32_t)pdk_plain(&v->lock, v->lock.str, no, gen, x->s, x->n, o); x->s = o; }
    else if (x->kind == PD_ARR || x->kind == PD_DICT) for (uint32_t k = 0; k < x->n * (x->kind == PD_DICT ? 2 : 1); k++) pdk_strings(v, &x->a[k], no, gen);
}

/* ================================================================ how streams are packed */

static int pdf_flate(const uint8_t *p, uint64_t n, WJBuf *o) {        /* what comes out before it breaks is kept */
    for (int raw = 0; raw < 2; raw++) {
        z_stream z; uint8_t *b = (uint8_t *)edit_xmalloc(65536); int rc; memset(&z, 0, sizeof z); o->n = 0;
        if (inflateInit2(&z, raw ? -MAX_WBITS : MAX_WBITS) != Z_OK) { free(b); return -1; }
        z.next_in = (Bytef *)(uintptr_t)(raw && n > 2 ? p + 2 : p); z.avail_in = (uInt)(raw && n > 2 ? n - 2 : n);
        do { z.next_out = b; z.avail_out = 65536; rc = inflate(&z, Z_NO_FLUSH); if (z.avail_out < 65536) wjb_put(o, b, 65536 - z.avail_out); } while (rc == Z_OK && o->n < PD_UNPACKED && (z.avail_in || !z.avail_out));
        inflateEnd(&z); free(b); if (o->n || rc == Z_STREAM_END) return 0;
    }
    return -1;
}
static void pdf_a85(const uint8_t *p, uint64_t n, WJBuf *o) {
    uint32_t v = 0; int have = 0;
    for (uint64_t k = 0; k < n && p[k] != '~'; k++) {
        if (p[k] == 'z' && !have) { wjb_put(o, "\0\0\0\0", 4); continue; }
        if (p[k] < '!' || p[k] > 'u') continue;
        v = v * 85 + (p[k] - 33u); if (++have == 5) { const uint8_t b[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v}; wjb_put(o, b, 4); v = 0; have = 0; }
    }
    if (have > 1) { for (int k = have; k < 5; k++) v = v * 85 + 84; const uint8_t b[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v}; wjb_put(o, b, (uint64_t)have - 1); }
}
static int pdf_grown(uint64_t (*how)(const uint8_t *, uint64_t, uint8_t *, uint64_t), const uint8_t *p, uint64_t n, WJBuf *o) {      /* for those that have to be told how much it will be */
    for (uint64_t room = n * 4 + 4096;; room *= 4) { if (room > PD_UNPACKED) room = PD_UNPACKED; uint8_t *b = (uint8_t *)malloc((size_t)room); if (!b) return -1; const uint64_t m = how(p, n, b, room); if (m < room || room == PD_UNPACKED) { wjb_put(o, b, m); free(b); return 0; } free(b); }
}
static int pdf_predict(VcolPdf *v, const PdV *parm, WJBuf *t) {
    const int64_t how = pd_int(pd_get(v, parm, "Predictor"), 1), col = pd_int(pd_get(v, parm, "Columns"), 1), ch = pd_int(pd_get(v, parm, "Colors"), 1), bits = pd_int(pd_get(v, parm, "BitsPerComponent"), 8);
    if (how < 2) return 0;
    if (col < 1 || col > 1 << 26 || ch < 1 || ch > 32 || (bits != 1 && bits != 2 && bits != 4 && bits != 8 && bits != 16)) return -1;
    const uint64_t line = ((uint64_t)(col * ch * bits) + 7) / 8; const uint32_t bpp = (uint32_t)(ch * bits + 7) / 8;
    if (how == 2) {
        for (uint64_t y = 0; y + line <= t->n; y += line) { uint8_t *d = t->p + y; if (bits == 8) for (uint64_t k = bpp; k < line; k++) d[k] = (uint8_t)(d[k] + d[k - bpp]); else if (bits == 16) for (uint64_t k = bpp; k + 1 < line; k += 2) { const uint32_t s = ((uint32_t)d[k] << 8 | d[k + 1]) + ((uint32_t)d[k - bpp] << 8 | d[k - bpp + 1]); d[k] = (uint8_t)(s >> 8); d[k + 1] = (uint8_t)s; } else return -1; }
        return 0;
    }
    if (t->n % (line + 1)) { const uint8_t zero[64] = {0}; for (uint64_t miss = line + 1 - t->n % (line + 1); miss;) { const uint64_t m = miss > 64 ? 64 : miss; wjb_put(t, zero, m); miss -= m; } }      /* the last line is cut */
    const uint64_t h = t->n / (line + 1); if (h > UINT32_MAX || (h && xg_unfilter(t->p, line, (uint32_t)h, bpp))) return -1;
    for (uint64_t y = 0; y < h; y++) memmove(t->p + y * line, t->p + y * (line + 1) + 1, (size_t)line);
    t->n = h * line; return 0;
}
/* the bytes of a stream. left: the packing that is not undone here (a picture), or NULL */
static int pd_data(VcolPdf *v, const PdV *x, WJBuf *o, const PdV **left) {
    const PdV *f = pd_get(v, x, "Filter"), *parms = pd_get(v, x, "DecodeParms"); WJBuf t = {NULL, 0, 0}; int rc = 0, plain = 0;
    if (f->kind == PD_NULL) f = pd_get(v, x, "F");                    /* as it is called in a page */
    if (parms->kind == PD_NULL) parms = pd_get(v, x, "DP");
    if (left) *left = NULL;
    if (x->kind != PD_STREAM) return -1;
    const uint32_t many = f->kind == PD_ARR ? f->n : f->kind == PD_NAME;
    for (uint32_t k = 0; k < many; k++) plain |= pd_is(f->kind == PD_ARR ? pd_at(v, f, k) : f, "Crypt");
    if (v->lock.on && !x->own && !plain && !pd_is(pd_get(v, x, "Type"), "XRef") && !(pd_is(pd_get(v, x, "Type"), "Metadata") && !v->lock.meta)) { uint8_t *b = (uint8_t *)edit_xmalloc((size_t)x->len + 1); wjb_put(&t, b, pdk_plain(&v->lock, v->lock.stm, x->i, x->gen, x->s, x->len, b)); free(b); } else if (x->len) wjb_put(&t, x->s, x->len);
    for (uint32_t k = 0; k < many && !rc; k++) {
        const PdV *w = f->kind == PD_ARR ? pd_at(v, f, k) : f, *parm = parms->kind == PD_ARR ? pd_at(v, parms, k) : parms; WJBuf u = {NULL, 0, 0}; const uint8_t *p = t.p ? t.p : (const uint8_t *)"";
        if (pd_is(w, "Crypt")) continue;
        if (pd_is(w, "FlateDecode") || pd_is(w, "Fl")) { rc = pdf_flate(p, t.n, &u); if (!rc) rc = pdf_predict(v, parm, &u); }
        else if (pd_is(w, "LZWDecode") || pd_is(w, "LZW")) { rc = pd_int(pd_get(v, parm, "EarlyChange"), 1) ? pdf_grown(xfo_lzw, p, t.n, &u) : -1; if (!rc) rc = pdf_predict(v, parm, &u); }
        else if (pd_is(w, "RunLengthDecode") || pd_is(w, "RL")) rc = pdf_grown(xfo_packbits, p, t.n, &u);
        else if (pd_is(w, "ASCII85Decode") || pd_is(w, "A85")) pdf_a85(p, t.n, &u);
        else if (pd_is(w, "ASCIIHexDecode") || pd_is(w, "AHx")) { PdArena m = {NULL}; PdLex l = {p, t.n, 0, &m, 0, 0}; PdV s; memset(&s, 0, sizeof s); pdl_hex(&l, &s); wjb_put(&u, s.s, s.n); pdm_free(&m); }
        else { if (left) *left = w; else rc = -1; break; }
        free(t.p); t = u;
    }
    if (rc) { free(t.p); return rc; }
    free(o->p); *o = t; if (!o->p) wjb_put(o, "", 0);
    return 0;
}

/* ================================================================ objects, and the table that says where they are */

static int pd_load(VcolPdf *v, uint64_t at, int64_t no, PdV *x) {     /* "12 0 obj ..". no -1: any */
    PdLex l = {v->p, v->n, at, &v->mem, 0, 0}; PdV a, g, w;
    if (at >= v->n || !pdl_value(&l, &a) || !pdl_value(&l, &g) || !pdl_value(&l, &w) || a.kind != PD_INT || g.kind != PD_INT || !pd_is(&w, "obj") || (no >= 0 && a.i != no)) return -1;
    l.refs = 1; if (!pdl_value(&l, x)) return -1;
    if (x->kind == PD_WORD) memset(x, 0, sizeof *x);                  /* endobj: it is empty */
    if (v->lock.on && a.i != v->lockno) pdk_strings(v, x, a.i, (uint32_t)g.i);
    pdl_skip(&l);
    if (x->kind == PD_DICT && l.n - l.at > 6 && !memcmp(l.p + l.at, "stream", 6)) {
        uint64_t from = l.at + 6; if (from < l.n && l.p[from] == '\r') from++;
        if (from < l.n && l.p[from] == '\n') from++;
        const int64_t len = pd_int(pd_get(v, x, "Length"), -1); uint64_t n = 0; int ok = len >= 0 && (uint64_t)len <= v->n - from;
        if (ok) { PdLex e = l; e.at = from + (uint64_t)len; while (e.at < e.n && pdl_white(e.p[e.at])) e.at++; ok = e.n - e.at >= 9 && !memcmp(e.p + e.at, "endstream", 9); n = (uint64_t)len; }
        if (!ok) { uint64_t z = pd_seek(v->p, v->n, from, "endstream"); if (z == UINT64_MAX) z = v->n; if (z > from && v->p[z - 1] == '\n') z--; if (z > from && v->p[z - 1] == '\r') z--; n = z - from; }
        x->kind = PD_STREAM; x->s = v->p + from; x->len = n; x->i = a.i; x->gen = (uint32_t)g.i;
    }
    return 0;
}
static PdPack *pd_pack(VcolPdf *v, int64_t no) {                      /* a stream with objects in it */
    for (PdPack *k = v->pack; k; k = k->next) if (k->no == no) return k;
    const PdV *x = pd_obj(v, no); PdPack *a = (PdPack *)pdm(&v->mem, sizeof *a); a->no = no; a->next = v->pack; v->pack = a;
    if (x->kind == PD_STREAM && !pd_data(v, x, &a->t, NULL)) { const int64_t n = pd_int(pd_get(v, x, "N"), 0), f = pd_int(pd_get(v, x, "First"), 0); if (n > 0 && f > 0 && (uint64_t)f <= a->t.n && (uint64_t)n <= a->t.n) { a->n = (uint32_t)n; a->first = (uint64_t)f; } }
    return a;
}
static int pd_unpack(VcolPdf *v, int64_t in, int64_t no, PdV *x) {
    PdPack *a = pd_pack(v, in); PdLex l = {a->t.p, a->first, 0, &v->mem, 0, 0}; PdV i, at;
    for (uint32_t k = 0; k < a->n; k++) { if (!pdl_value(&l, &i) || !pdl_value(&l, &at) || at.kind != PD_INT || at.i < 0) return -1; if (i.i != no) continue; if ((uint64_t)at.i >= a->t.n - a->first) return -1; PdLex o = {a->t.p, a->t.n, a->first + (uint64_t)at.i, &v->mem, 1, 0}; return pdl_value(&o, x) ? 0 : -1; }
    return -1;
}
static void pd_rebuild(VcolPdf *v);
static const PdV *pd_obj(VcolPdf *v, int64_t no) {
    if (no <= 0 || no >= v->nobj) return &pd_none;
    if (v->obj[no].v) return v->obj[no].v;
    if (v->obj[no].busy || !v->obj[no].kind) return &pd_none;
    PdV *x = (PdV *)pdm(&v->mem, sizeof *x); const PdObj a = v->obj[no]; v->obj[no].busy = 1; const int bad = a.kind == 1 ? pd_load(v, a.at, no, x) : pd_unpack(v, (int64_t)a.at, no, x); v->obj[no].busy = 0;
    if (bad) { memset(x, 0, sizeof *x); if (!v->repaired && a.kind == 1) { pd_rebuild(v); if (v->obj[no].kind) return pd_obj(v, no); } }
    v->obj[no].v = v->obj[no].was = x; return x;
}
static int pd_room(VcolPdf *v, int64_t no) {
    if (no < 0 || no >= PD_OBJECTS || (uint64_t)no > v->n + 100000) return -1;
    if (no >= v->cobj) { int64_t c = v->cobj ? v->cobj : 1024; while (c <= no) c *= 2; v->obj = (PdObj *)edit_xrealloc(v->obj, (size_t)c * sizeof *v->obj); memset(v->obj + v->cobj, 0, (size_t)(c - v->cobj) * sizeof *v->obj); v->cobj = c; }
    if (no >= v->nobj) v->nobj = no + 1;
    return 0;
}
static void pd_entry(VcolPdf *v, int64_t no, int kind, uint64_t at, uint32_t gen) { if (pd_room(v, no) || v->obj[no].set) return; PdObj *a = &v->obj[no]; a->set = 1; a->kind = (uint8_t)kind; a->at = at; a->gen = gen; }      /* the newest table is read first, and counts */
static int pd_table(VcolPdf *v, uint64_t at, const PdV **trailer) {   /* one section */
    PdLex l = {v->p, v->n, at, &v->mem, 0, 0}; PdV *d = (PdV *)pdm(&v->mem, sizeof *d); pdl_skip(&l);
    if (pdl_says(&l, "xref")) {
        l.at += 4;
        for (;;) {
            PdV a, b;
            if (!pdl_value(&l, &a)) return -1;
            if (pd_is(&a, "trailer")) break;
            if (!pdl_value(&l, &b) || a.kind != PD_INT || b.kind != PD_INT || b.i < 0) return -1;
            for (int64_t k = 0; k < b.i; k++) { PdV o, g, w; if (!pdl_value(&l, &o) || !pdl_value(&l, &g) || !pdl_value(&l, &w) || o.kind != PD_INT || g.kind != PD_INT || w.kind != PD_WORD) return -1; const int is = pd_is(&w, "n"); if (!k && a.i == 1 && !is && !o.i && g.i == 65535) a.i = 0; pd_entry(v, a.i + k, is && o.i > 0, (uint64_t)o.i, (uint32_t)g.i); }      /* some begin with 1 and mean 0 */
        }
        l.refs = 1; if (!pdl_value(&l, d) || d->kind != PD_DICT) return -1;
        *trailer = d; return 0;
    }
    if (pd_load(v, l.at, -1, d) || d->kind != PD_STREAM || !pd_is(pd_get(v, d, "Type"), "XRef")) return -1;
    WJBuf t = {NULL, 0, 0}; double w[3] = {0, 0, 0}; const PdV *ix = pd_get(v, d, "Index"); uint64_t q = 0; if (pd_nums(v, pd_get(v, d, "W"), w, 3) < 3 || w[0] < 0 || w[1] < 0 || w[2] < 0 || w[0] > 8 || w[1] > 8 || w[2] > 8 || pd_data(v, d, &t, NULL)) { free(t.p); return -1; }
    const uint32_t each = (uint32_t)(w[0] + w[1] + w[2]);
    for (uint32_t k = 0; each && k < (ix->kind == PD_ARR ? ix->n / 2 : 1); k++) {
        const int64_t from = ix->kind == PD_ARR ? pd_int(pd_at(v, ix, 2 * k), 0) : 0, many = ix->kind == PD_ARR ? pd_int(pd_at(v, ix, 2 * k + 1), 0) : pd_int(pd_get(v, d, "Size"), 0);
        for (int64_t i = 0; i < many && q + each <= t.n; i++) { uint64_t f[3] = {w[0] > 0 ? 0 : 1, 0, 0}; for (int c = 0; c < 3; c++) for (int b = 0; b < (int)w[c]; b++) f[c] = f[c] << 8 | t.p[q++]; pd_entry(v, from + i, f[0] == 1 ? 1 : f[0] == 2 ? 2 : 0, f[1], f[0] == 1 ? (uint32_t)f[2] : 0); }
    }
    free(t.p); *trailer = d; return 0;
}
static int pd_tables(VcolPdf *v) {
    uint64_t at = UINT64_MAX; for (uint64_t k = v->n > 4096 ? v->n - 4096 : 0; (k = pd_seek(v->p, v->n, k, "startxref")) != UINT64_MAX; k++) at = k;
    if (at == UINT64_MAX) return -1;
    PdLex l = {v->p, v->n, at + 9, &v->mem, 0, 0}; PdV s; if (!pdl_value(&l, &s) || s.kind != PD_INT || s.i < 0) return -1;
    v->start = (uint64_t)s.i; at = v->start;
    for (int turn = 0; turn < 2000; turn++) {
        const PdV *t = NULL, *more; if (at >= v->n || pd_table(v, at, &t)) return -1;
        if (!v->trailer) { v->trailer = t; v->xstream = t->kind == PD_STREAM; }
        if (t->kind == PD_DICT && (more = pd_raw(t, "XRefStm"))->kind == PD_INT && more->i > 0) { const PdV *u; if (pd_table(v, (uint64_t)more->i, &u)) return -1; }
        const int64_t prev = pd_int(pd_raw(t, "Prev"), -1); if (prev < 0 || (uint64_t)prev == at) return 0;
        at = (uint64_t)prev;
    }
    return -1;
}
static void pd_rebuild(VcolPdf *v) {                                  /* the table is wrong or gone: look for the objects themselves */
    v->repaired = 1; const PdV *trailer = NULL; for (int64_t k = 0; k < v->nobj; k++) if (!v->obj[k].v) { v->obj[k].kind = v->obj[k].set = 0; }
    for (uint64_t k = 0; (k = pd_seek(v->p, v->n, k, "obj")) != UINT64_MAX; k += 3) {
        uint64_t a = k; int64_t no = 0; if (!a || !pdl_white(v->p[a - 1])) continue;
        while (a && pdl_white(v->p[a - 1])) a--;
        const uint64_t g = a; while (a && mdm_digit(v->p[a - 1])) a--;
        if (a == g || !a || !pdl_white(v->p[a - 1])) continue;
        while (a && pdl_white(v->p[a - 1])) a--;
        const uint64_t e = a; while (a && mdm_digit(v->p[a - 1]) && e - a < 10) a--;
        if (a == e) continue;
        for (uint64_t i = a; i < e; i++) no = no * 10 + v->p[i] - '0';
        if (!pd_room(v, no) && no) { v->obj[no].kind = 1; v->obj[no].at = a; v->obj[no].gen = 0; }      /* the last one counts */
    }
    for (uint64_t k = 0; (k = pd_seek(v->p, v->n, k, "trailer")) != UINT64_MAX; k += 7) { PdLex l = {v->p, v->n, k + 7, &v->mem, 1, 0}; PdV *d = (PdV *)pdm(&v->mem, sizeof *d); if (pdl_value(&l, d) && d->kind == PD_DICT && pd_raw(d, "Root")->kind == PD_REF) trailer = d; }
    const int64_t many = v->nobj;
    for (int64_t k = 1; k < many; k++) {
        if (v->obj[k].kind != 1) continue;
        PdV x; if (pd_load(v, v->obj[k].at, k, &x) || !pd_dict(&x)) continue;
        const PdV *t = pd_raw(&x, "Type");
        if (pd_is(t, "XRef") && !trailer && pd_raw(&x, "Root")->kind == PD_REF) { PdV *d = (PdV *)pdm(&v->mem, sizeof *d); *d = x; trailer = d; }
        if (pd_is(t, "Catalog") && !trailer) { PdV *d = (PdV *)pdm(&v->mem, sizeof *d); d->kind = PD_DICT; d->n = 1; d->a = (PdV *)pdm(&v->mem, 2 * sizeof *d); d->a[0].kind = PD_NAME; d->a[0].s = (const uint8_t *)"Root"; d->a[0].n = 4; d->a[1].kind = PD_REF; d->a[1].i = k; trailer = d; }
        if (pd_is(t, "ObjStm")) { PdPack *a = pd_pack(v, k); PdLex l = {a->t.p, a->first, 0, &v->mem, 0, 0}; PdV i, at; for (uint32_t c = 0; c < a->n && pdl_value(&l, &i) && pdl_value(&l, &at); c++) if (i.kind == PD_INT && i.i > 0 && !pd_room(v, i.i) && !v->obj[i.i].kind) { v->obj[i.i].kind = 2; v->obj[i.i].at = (uint64_t)k; } }
    }
    if (trailer) v->trailer = trailer; else if (!v->trailer) v->trailer = &pd_none;
}

/* ================================================================ pages, and texts */

static void pd_leaf(VcolPdf *v, int64_t no, const PdV *d, const PdV *const have[4]) {      /* have: Resources, MediaBox, CropBox, Rotate from above */
    PdPage p; double m[4] = {0, 0, 612, 792}, c[4]; memset(&p, 0, sizeof p); p.no = no; p.d = d; p.res = have[0];
    if (pd_nums(v, have[1], m, 4) < 4 || m[0] == m[2] || m[1] == m[3]) { m[0] = m[1] = 0; m[2] = 612; m[3] = 792; }
    if (pd_nums(v, have[2], c, 4) < 4) memcpy(c, m, sizeof c);
    for (int k = 0; k < 2; k++) { double t; if (m[k] > m[k + 2]) { t = m[k]; m[k] = m[k + 2]; m[k + 2] = t; } if (c[k] > c[k + 2]) { t = c[k]; c[k] = c[k + 2]; c[k + 2] = t; } p.box[k] = fmax(m[k], c[k]); p.box[k + 2] = fmin(m[k + 2], c[k + 2]); if (p.box[k] >= p.box[k + 2]) { p.box[k] = m[k]; p.box[k + 2] = m[k + 2]; } }
    p.turn = (int)((pd_int(have[3], 0) % 360 + 360) % 360 / 90); p.unit = pd_num(pd_get(v, d, "UserUnit"), 1); if (!(p.unit > 0 && p.unit < 1000)) p.unit = 1;
    if (!(v->npage & (v->npage + 1)) || !v->page) v->page = (PdPage *)edit_xrealloc(v->page, (2 * (size_t)v->npage + 2) * sizeof *v->page);
    v->page[v->npage++] = p;
}
static void pd_branch(VcolPdf *v, const PdV *raw, const PdV *const up[4], int deep, uint32_t *seen) {
    static const char *const key[4] = {"Resources", "MediaBox", "CropBox", "Rotate"}; const PdV *d = pd_see(v, raw), *kids = pd_get(v, d, "Kids"), *have[4];
    if (!pd_dict(d) || deep > 50 || ++*seen > 2 * PD_PAGES || v->npage >= PD_PAGES) return;
    for (int k = 0; k < 4; k++) { have[k] = pd_get(v, d, key[k]); if (have[k]->kind == PD_NULL) have[k] = up[k]; }
    if (kids->kind == PD_ARR) for (uint32_t k = 0; k < kids->n; k++) pd_branch(v, &kids->a[k], have, deep + 1, seen); else pd_leaf(v, raw->kind == PD_REF ? raw->i : 0, d, have);
}
static void pd_pages(VcolPdf *v) { const PdV *const none[4] = {&pd_none, &pd_none, &pd_none, &pd_none}; uint32_t seen = 0; free(v->page); v->page = NULL; v->npage = 0; pd_branch(v, pd_raw(pd_get(v, v->trailer, "Root"), "Pages"), none, 0, &seen); }
static uint32_t pd_page_of(const VcolPdf *v, const PdV *raw) { if (raw->kind == PD_REF) for (uint32_t k = 0; k < v->npage; k++) if (v->page[k].no == raw->i) return k + 1; return raw->kind == PD_INT && raw->i >= 0 && raw->i < v->npage ? (uint32_t)raw->i + 1 : 0; }

/* codes 0x80 .. 0x9F of the encoding of Windows, 0x80 .. 0xFF of the old Mac */
static const uint16_t pdt_win[32] = {0x20AC, 0x2022, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x2022, 0x017D, 0x2022, 0x2022, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x2022, 0x017E, 0x0178};
static const char pdt_mac[] = "ÄÅÇÉÑÖÜáàâäãåçéèêëíìîïñóòôöõúùûü†°¢£§•¶ß®©™´¨≠ÆØ∞±≤≥¥µ∂∑∏π∫ªºΩæø¿¡¬√ƒ≈∆«»…\xC2\xA0ÀÃÕŒœ–—“”‘’÷◊ÿŸ⁄¤‹›ﬁﬂ‡·‚„‰ÂÊÁËÈÍÎÏÌÓÔ\xEF\xA3\xBFÒÚÛÙıˆ˜¯˘˙˚¸˝˛ˇ";
static uint32_t pdt_nth(const char *s, uint32_t k) { uint32_t c = 0; uint64_t at = 0; const uint64_t n = strlen(s); for (uint32_t i = 0; i <= k; i++) { if (at >= n) return 0; at += mdv_cp((const uint8_t *)s + at, n - at, &c); } return c; }
/* a text for people, as UTF-8: it is UTF-16, UTF-8, or nearly Latin-1 */
static void pd_text(const PdV *x, WJBuf *o) {
    if (x->kind != PD_STR && x->kind != PD_NAME) return;
    if (x->n >= 2 && ((x->s[0] == 0xFE && x->s[1] == 0xFF) || (x->s[0] == 0xFF && x->s[1] == 0xFE))) { hx_to_utf8(x->s[0] == 0xFE ? "utf-16be" : "utf-16le", x->s + 2, (x->n - 2) & ~1u, o); return; }
    if (x->n >= 3 && !memcmp(x->s, "\xEF\xBB\xBF", 3)) { for (uint64_t k = 3; k < x->n;) { uint32_t c = 0; k += mdv_cp(x->s + k, x->n - k, &c); mdv_put(o, c); } return; }
    static const uint16_t low[8] = {0x02D8, 0x02C7, 0x02C6, 0x02D9, 0x02DD, 0x02DB, 0x02DA, 0x02DC}, high[33] = {0x2022, 0x2020, 0x2021, 0x2026, 0x2014, 0x2013, 0x0192, 0x2044, 0x2039, 0x203A, 0x2212, 0x2030, 0x201E, 0x201C, 0x201D, 0x2018, 0x2019, 0x201A, 0x2122, 0xFB01, 0xFB02, 0x0141, 0x0152, 0x0160, 0x0178, 0x017D, 0x0131, 0x0142, 0x0153, 0x0161, 0x017E, 0xFFFD, 0x20AC};
    for (uint32_t k = 0; k < x->n; k++) { const uint8_t c = x->s[k]; mdv_put(o, c >= 0x18 && c < 0x20 ? low[c - 0x18] : c >= 0x80 && c <= 0xA0 ? high[c - 0x80] : c == '\r' ? '\n' : c); }
}
static void pd_quote(const PdV *x, WJBuf *o) { WJBuf t = {NULL, 0, 0}; pd_text(x, &t); wj_quote(t.p ? t.p : (const uint8_t *)"", t.n, 0, o); free(t.p); }
