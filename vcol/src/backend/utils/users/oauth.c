/* oauth.c: signing in at a provider, see oauth.h. Part of vcol.c, after utils/socks/tcp.c */
#ifndef VCOL_UTILS_INSIDE
typedef int voa_part_of_vcol_c;
#else
#include "oauth.h"
#include <openssl/err.h>
#define VOA_MOST (1u << 20)                                           /* bytes of an answer */
#define VOA_MS 15000

/* ================================================================ libssl, found when it is needed */

typedef void (*VoaFn)(void);
static struct {
    int ok;
    const void *(*method)(void); void *(*ctx)(const void *); void (*ctx_free)(void *); int (*paths)(void *); void (*verify)(void *, int, void *); long (*ctx_ctrl)(void *, int, long, void *);
    void *(*make)(void *); void (*drop)(void *); int (*fd)(void *, int); int (*host)(void *, const char *); long (*ctrl)(void *, int, long, void *);
    int (*connect)(void *); int (*read)(void *, void *, int); int (*write)(void *, const void *, int); int (*error)(const void *, int); long (*result)(const void *);
    int (*store)(void *, const char *);
} voa;
static pthread_once_t voa_once = PTHREAD_ONCE_INIT;
static void voa_find(void) {
#ifdef _WIN32
    void *h = (void *)LoadLibraryExA("libssl-3-x64.dll", NULL, 0x1000);      /* the folder of the program and that of the system */
#elif defined(__APPLE__)
    void *h = v9_dlopen("/opt/homebrew/opt/openssl@3/lib/libssl.3.dylib");
    if (!h) h = v9_dlopen("/usr/local/opt/openssl@3/lib/libssl.3.dylib");
#else
    void *h = v9_dlopen("libssl.so.3");
#endif
    if (!h) return;
#define VOA_GET(field, symbol) do { VoaFn fn = (VoaFn)v9_dlsym(h, symbol); memcpy(&voa.field, &fn, sizeof fn); } while (0)
    VOA_GET(method, "TLS_client_method"); VOA_GET(ctx, "SSL_CTX_new"); VOA_GET(ctx_free, "SSL_CTX_free"); VOA_GET(paths, "SSL_CTX_set_default_verify_paths"); VOA_GET(verify, "SSL_CTX_set_verify");
    VOA_GET(ctx_ctrl, "SSL_CTX_ctrl"); VOA_GET(make, "SSL_new"); VOA_GET(drop, "SSL_free"); VOA_GET(fd, "SSL_set_fd"); VOA_GET(host, "SSL_set1_host"); VOA_GET(ctrl, "SSL_ctrl"); VOA_GET(connect, "SSL_connect");
    VOA_GET(read, "SSL_read"); VOA_GET(write, "SSL_write"); VOA_GET(error, "SSL_get_error"); VOA_GET(result, "SSL_get_verify_result"); VOA_GET(store, "SSL_CTX_load_verify_store");
#undef VOA_GET
    voa.ok = voa.method && voa.ctx && voa.ctx_free && voa.paths && voa.verify && voa.ctx_ctrl && voa.make && voa.drop && voa.fd && voa.host && voa.ctrl && voa.connect && voa.read && voa.write && voa.error && voa.result;
}
enum { VOA_VERIFY_PEER = 1, VOA_WANT_READ = 2, VOA_WANT_WRITE = 3, VOA_ZERO_RETURN = 6, VOA_CTRL_HOSTNAME = 55, VOA_CTRL_MIN_PROTO = 123, VOA_TLS12 = 0x0303 };      /* of <openssl/ssl.h> 3 */
typedef struct { void *ctx, *ssl; VsoFd fd; uint64_t until; } VoaTls;
/* after a call that returned r: 1: do it again, 0: the other side has ended it properly, -1 */
static int voa_again(VoaTls *t, int r) {
    const int e = voa.error(t->ssl, r);
    if (e == VOA_ZERO_RETURN) return 0;
    if (e != VOA_WANT_READ && e != VOA_WANT_WRITE) return -1;
    return vso_ready(t->fd, e == VOA_WANT_READ ? POLLIN : POLLOUT, t->until) == 1 ? 1 : -1;
}
static void voa_close(VoaTls *t) { if (t->ssl) voa.drop(t->ssl); if (t->ctx) voa.ctx_free(t->ctx); if (t->fd != VSO_NOFD) vso_fd_close(t->fd); }
static int voa_open(VoaTls *t, const char *host, const char *port, char *err, size_t errlen) {
    char at[300];
    memset(t, 0, sizeof *t); t->fd = VSO_NOFD; t->until = sys_mono_ms() + VOA_MS;
    pthread_once(&voa_once, voa_find);
    if (!voa.ok) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "signing in at a provider needs libssl of OpenSSL 3, which is not on this computer");
    snprintf(at, sizeof at, "%s:%s", host, port);
    int rc = vso_tcp_connect(at, t->until, &t->fd, err, errlen), r;
    if (rc) return rc;
    t->ctx = voa.ctx(voa.method());
    if (!t->ctx || voa.ctx_ctrl(t->ctx, VOA_CTRL_MIN_PROTO, VOA_TLS12, NULL) != 1) return vu_fail(err, errlen, VU_E_OTHER, "TLS cannot be used");
    (void)voa.paths(t->ctx);                                          /* without any it trusts nobody, and says so below */
#ifdef _WIN32
    if (voa.store) (void)voa.store(t->ctx, "org.openssl.winstore://");
#endif
    voa.verify(t->ctx, VOA_VERIFY_PEER, NULL);
    t->ssl = voa.make(t->ctx);
    char name[256];
    snprintf(name, sizeof name, "%s", host);
    if (!t->ssl || voa.host(t->ssl, name) != 1 || voa.ctrl(t->ssl, VOA_CTRL_HOSTNAME, 0, name) != 1 || voa.fd(t->ssl, (int)t->fd) != 1) return vu_fail(err, errlen, VU_E_OTHER, "TLS cannot be used");
    while ((r = voa.connect(t->ssl)) != 1) {
        ERR_clear_error();
        if (voa_again(t, r) != 1) return vu_fail(err, errlen, VU_E_IO, voa.result(t->ssl) ? "%s: its certificate is not trusted here (%ld)" : "%s: no TLS connection", host, voa.result(t->ssl));
    }
    return voa.result(t->ssl) ? vu_fail(err, errlen, VU_E_PERM, "%s: its certificate is not trusted here", host) : VU_OK;
}

/* ================================================================ one question over HTTPS */

/* https://HOST[:PORT]/PATH, nothing else in front of the path */
static int voa_url(const char *url, char host[256], char port[6], const char **path) {
    if (strncmp(url, "https://", 8)) return -1;
    const char *h = url + 8;
    const size_t n = strcspn(h, "/?#"), m = strcspn(h, ":/?#");
    if (!m || m > 255 || strcspn(h, "@[") < n) return -1;
    for (const char *p = url; *p; p++) if ((uint8_t)*p <= 32 || (uint8_t)*p > 126 || *p == '"' || *p == '<' || *p == '>' || *p == '\\') return -1;
    memcpy(host, h, m); host[m] = 0; strcpy(port, "443");
    if (m < n) { if (n - m - 1 < 1 || n - m - 1 > 5 || strspn(h + m + 1, "0123456789") < n - m - 1) return -1; memcpy(port, h + m + 1, n - m - 1); port[n - m - 1] = 0; }
    *path = h[n] ? h + n : "/";
    return h[n] == '#' || h[n] == '?' ? -1 : 0;
}
static const char *voa_head(const char *h, const char *name) {        /* the value of a header; h: the lines, each ended by \r\n, with a 0 behind them */
    const size_t n = strlen(name);
    while ((h = strstr(h, "\r\n"))) { h += 2; if (!strncasecmp(h, name, n) && h[n] == ':') { h += n + 1; return h + strspn(h, " \t"); } }
    return NULL;
}
static int voa_chunks(WJBuf *b) {                                     /* taken together where they stand. -1: they are wrong */
    uint64_t from = 0, to = 0;
    for (;;) {
        uint64_t n = 0;
        int k = 0;
        for (; from < b->n && isxdigit(b->p[from]) && k < 7; from++, k++) n = n * 16 + (uint64_t)(b->p[from] <= '9' ? b->p[from] - '0' : (b->p[from] | 32) - 'a' + 10);
        if (!k) return -1;
        while (from < b->n && b->p[from] != '\n') from++;             /* what may stand behind the number */
        if (++from > b->n) return -1;
        if (!n) { b->n = to; return 0; }
        if (n > b->n - from || b->n - from - n < 2) return -1;
        memmove(b->p + to, b->p + from, (size_t)n);
        to += n; from += n + 2;
    }
}
/* body NULL: GET. out: the content of the answer, with a 0 behind it. *status: its number */
static int voa_ask(const char *url, const char *body, int *status, WJBuf *out, char *err, size_t errlen) {
    char host[256], port[6];
    const char *path;
    VoaTls t;
    WJBuf q = {NULL, 0, 0};
    out->n = 0;
    if (voa_url(url, host, port, &path)) return vu_fail(err, errlen, VU_E_ARG, "the provider names an address that is no https://host/path");
    int rc = voa_open(&t, host, port, err, errlen), r = 0;
    vu_f(&q, "%s %s HTTP/1.1\r\nHost: %s%s%s\r\nUser-Agent: vcol\r\nAccept: application/json\r\nAccept-Encoding: identity\r\nConnection: close\r\n", body ? "POST" : "GET", path, host, strcmp(port, "443") ? ":" : "", strcmp(port, "443") ? port : "");
    if (body) vu_f(&q, "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: %llu\r\n", VU_U(strlen(body)));
    vu_s(&q, "\r\n"); if (body) vu_s(&q, body);
    for (uint64_t at = 0; !rc && at < q.n;) {
        r = voa.write(t.ssl, q.p + at, (int)(q.n - at));
        if (r > 0) at += (uint64_t)r; else { ERR_clear_error(); if (voa_again(&t, r) != 1) rc = vu_fail(err, errlen, VU_E_IO, "%s: the connection broke", host); }
    }
    while (!rc) {
        uint8_t p[8192];
        r = voa.read(t.ssl, p, sizeof p);
        if (r > 0) { if (out->n + (uint64_t)r > VOA_MOST) rc = vu_fail(err, errlen, VU_E_LIMIT, "%s: its answer is too long", host); else wjb_put(out, p, (uint64_t)r); continue; }
        ERR_clear_error();
        if ((r = voa_again(&t, r)) != 1) break;                       /* 0: all of it; -1: many servers just cut it. The length below tells */
    }
    voa_close(&t);
    OPENSSL_cleanse(q.p, (size_t)q.n); free(q.p);
    if (rc) return rc;
    wjb_put(out, "", 1); out->n--;
    char *end = strstr((char *)out->p, "\r\n\r\n");
    int no = 0;
    if (!end || sscanf((char *)out->p, "HTTP/1.%*d %3d", &no) != 1) return vu_fail(err, errlen, VU_E_IO, "%s: no answer of HTTP", host);
    end[2] = 0;
    const char *len = voa_head((char *)out->p, "content-length"), *how = voa_head((char *)out->p, "transfer-encoding");
    const uint64_t head = (uint64_t)(end + 4 - (char *)out->p), have = out->n - head, want = len ? strtoull(len, NULL, 10) : have;
    const int chunks = how && !strncasecmp(how, "chunked", 7);
    *status = no;
    memmove(out->p, out->p + head, (size_t)have); out->n = have;
    if (chunks ? voa_chunks(out) : have < want) return vu_fail(err, errlen, VU_E_IO, "%s: its answer is not whole", host);
    if (!chunks) out->n = want;
    out->p[out->n] = 0;
    return VU_OK;
}

/* ================================================================ OpenID Connect */

static void voa_pct(WJBuf *o, const char *s) { for (; *s; s++) if (isalnum((unsigned char)*s) || strchr("-._~", *s)) wjb_put(o, s, 1); else vu_f(o, "%%%02X", (unsigned)(uint8_t)*s); }
static void voa_field(WJBuf *o, const char *name, const char *value) { vu_f(o, "%s%s=", o->n && o->p[o->n - 1] != '?' ? "&" : "", name); voa_pct(o, value); }
static void voa_b64(const uint8_t *p, size_t n, char *to) {           /* for addresses, without = */
    static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    for (size_t k = 0; k < n; k += 3) {
        const uint32_t v = (uint32_t)p[k] << 16 | (k + 1 < n ? (uint32_t)p[k + 1] << 8 : 0) | (k + 2 < n ? p[k + 2] : 0);
        *to++ = t[v >> 18]; *to++ = t[v >> 12 & 63]; if (k + 1 < n) *to++ = t[v >> 6 & 63]; if (k + 2 < n) *to++ = t[v & 63];
    }
    *to = 0;
}
static int voa_unb64(const char *s, size_t n, WJBuf *o) {
    uint32_t v = 0;
    int bits = 0;
    if (n % 4 == 1) return -1;
    for (size_t k = 0; k < n; k++) {
        const int c = (unsigned char)s[k], x = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '-' ? 62 : c == '_' ? 63 : -1;
        if (x < 0) return -1;
        v = v << 6 | (uint32_t)x; bits += 6;
        if (bits >= 8) { bits -= 8; const uint8_t b = (uint8_t)(v >> bits); wjb_put(o, &b, 1); }
    }
    return 0;
}
static char *voa_text(const WJDoc *d, int64_t x, const char *key) { char *s = vj_dup(d, ov_get(d, x, key)); if (s && (!*s || strlen(s) > 4000)) { free(s); s = NULL; } return s; }
static int voa_random(char to[65]) {
    uint8_t r[32];
    if (v9_random_bytes(r, sizeof r)) return -1;
    for (int k = 0; k < 32; k++) snprintf(to + 2 * k, 3, "%02x", r[k]);
    OPENSSL_cleanse(r, sizeof r);
    return 0;
}
void voa_end(VoaFlow *f) { free(f->token); OPENSSL_cleanse(f, sizeof *f); }
int voa_begin(const VucProvider *v, const char *back, VoaFlow *f, char **url, char *err, size_t errlen) {
    VU_ERR;
    WJBuf a = {NULL, 0, 0}, u = {NULL, 0, 0};
    WJDoc d;
    char *issuer = NULL, *page = NULL, *token = NULL, host[256], port[6];
    const char *path;
    int status = 0;
    memset(f, 0, sizeof *f); *url = NULL;
    size_t n = strlen(v->issuer);
    while (n && v->issuer[n - 1] == '/') n--;
    wjb_put(&u, v->issuer, n); vu_s(&u, "/.well-known/openid-configuration"); wjb_put(&u, "", 1);
    int rc = voa_ask((const char *)u.p, NULL, &status, &a, err, errlen);
    wj_init(&d);
    if (!rc) {
        const int64_t x = wj_parse(&d, a.p, a.n);
        if (status != 200 || x < 0 || d.node[x].t != WJ_OBJ) rc = vu_fail(err, errlen, VU_E_DATA, "%s: it does not say how to sign in there (HTTP %d)", v->name, status);
        else {
            issuer = voa_text(&d, x, "issuer"); page = voa_text(&d, x, "authorization_endpoint"); token = voa_text(&d, x, "token_endpoint");
            if (!issuer || strcmp(issuer, v->issuer)) rc = vu_fail(err, errlen, VU_E_DATA, "%s: it calls itself '%s', and not '%s' as it stands here", v->name, issuer ? issuer : "", v->issuer);
            else if (!page || !token || voa_url(token, host, port, &path) || strncmp(page, "https://", 8) || strchr(page, '#')) rc = vu_fail(err, errlen, VU_E_DATA, "%s: its addresses make no sense", v->name);
        }
    }
    for (const char *p = page; !rc && *p; p++) if ((uint8_t)*p <= 32 || (uint8_t)*p > 126 || strchr("\"<>\\", *p)) rc = vu_fail(err, errlen, VU_E_DATA, "%s: its addresses make no sense", v->name);
    if (!rc && (voa_random(f->state) || voa_random(f->nonce) || voa_random(f->verifier))) rc = vu_fail(err, errlen, VU_E_OTHER, "the system gives no random numbers");
    if (!rc) {
        uint8_t h[32];
        char challenge[48];
        sha256((const uint8_t *)f->verifier, strlen(f->verifier), h); voa_b64(h, 32, challenge);
        snprintf(f->provider, sizeof f->provider, "%s", v->name); snprintf(f->back, sizeof f->back, "%s", back);
        f->token = token; token = NULL;
        u.n = 0; vu_s(&u, page); if (!strchr(page, '?')) vu_s(&u, "?");
        voa_field(&u, "response_type", "code"); voa_field(&u, "client_id", v->client_id); voa_field(&u, "redirect_uri", f->back); voa_field(&u, "scope", "openid"); voa_field(&u, "state", f->state);
        voa_field(&u, "nonce", f->nonce); voa_field(&u, "code_challenge", challenge); voa_field(&u, "code_challenge_method", "S256"); wjb_put(&u, "", 1);
        *url = vu_dup((const char *)u.p, (size_t)u.n - 1);
    }
    wj_free(&d);
    free(issuer); free(page); free(token); free(a.p); free(u.p);
    return rc;
}
/* is the token made for this program? */
static int voa_audience(const WJDoc *d, int64_t x, const char *id) {
    const int64_t a = ov_get(d, x, "aud"), z = ov_get(d, x, "azp");
    if (z >= 0 && !ov_is(d, z, id)) return 0;
    if (a < 0) return 0;
    if (d->node[a].t == WJ_STR) return ov_is(d, a, id);
    if (d->node[a].t != WJ_ARR || (d->node[a].n > 1 && z < 0)) return 0;      /* for several: then it has to say to whom it was given */
    uint64_t at = (uint64_t)a + 1;
    int yes = 0;
    for (uint32_t k = 0; k < d->node[a].n; k++, at = wj_next(d, at)) yes |= ov_is(d, (int64_t)at, id);
    return yes;
}
int voa_finish(const VucProvider *v, const VoaFlow *f, const char *code, char subject[256], char *err, size_t errlen) {
    VU_ERR;
    WJBuf q = {NULL, 0, 0}, a = {NULL, 0, 0}, p = {NULL, 0, 0};
    WJDoc d, t;
    int status = 0;
    char *id = NULL, *sub = NULL;
    subject[0] = 0;
    if (!f->token || strcmp(f->provider, v->name)) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    voa_field(&q, "grant_type", "authorization_code"); voa_field(&q, "code", code); voa_field(&q, "redirect_uri", f->back); voa_field(&q, "client_id", v->client_id);
    voa_field(&q, "code_verifier", f->verifier); if (*v->client_secret) voa_field(&q, "client_secret", v->client_secret);
    wjb_put(&q, "", 1);
    int rc = voa_ask(f->token, (const char *)q.p, &status, &a, err, errlen);
    wj_init(&d); wj_init(&t);
    if (!rc) {
        const int64_t x = wj_parse(&d, a.p, a.n);
        id = x < 0 || d.node[x].t != WJ_OBJ ? NULL : vj_dup(&d, ov_get(&d, x, "id_token"));
        const char *one = id ? strchr(id, '.') : NULL, *two = one ? strchr(one + 1, '.') : NULL;
        if (status != 200 || !two || strchr(two + 1, '.')) rc = vu_fail(err, errlen, VU_E_PERM, "%s: it gave no proof of who you are (HTTP %d)", v->name, status);
        else if (voa_unb64(one + 1, (size_t)(two - one - 1), &p)) rc = vu_fail(err, errlen, VU_E_PERM, "%s: its proof cannot be read", v->name);
    }
    if (!rc) {
        const int64_t x = wj_parse(&t, p.p, p.n), now = vu_now_ms() / 1000;
        const int64_t end = x < 0 || t.node[x].t != WJ_OBJ ? -1 : ov_get(&t, x, "exp"), born = end < 0 ? -1 : ov_get(&t, x, "iat");
        const char *no = NULL;
        if (end < 0) no = "it cannot be read";
        else if (!ov_is(&t, ov_get(&t, x, "iss"), v->issuer)) no = "it is of somebody else";
        else if (!voa_audience(&t, x, v->client_id)) no = "it was made for another program";
        else if (!ov_is(&t, ov_get(&t, x, "nonce"), f->nonce)) no = "it belongs to another attempt";
        else if (t.node[end].t != WJ_INT || t.node[end].v.i < now - 60) no = "it is too old, or the clock of this computer is wrong";
        else if (born < 0 || t.node[born].t != WJ_INT || t.node[born].v.i > now + 300) no = "it is of the future, or the clock of this computer is wrong";
        else if (!(sub = vj_dup(&t, ov_get(&t, x, "sub"))) || !*sub || strlen(sub) > 255 || strchr(sub, ' ')) no = "it does not say who you are";
        if (no) rc = vu_fail(err, errlen, VU_E_PERM, "%s: its proof does not count: %s", v->name, no); else snprintf(subject, 256, "%s", sub);
    }
    wj_free(&d); wj_free(&t);
    if (id) { OPENSSL_cleanse(id, strlen(id)); free(id); }
    if (q.p) OPENSSL_cleanse(q.p, (size_t)q.n);
    if (a.p) OPENSSL_cleanse(a.p, (size_t)a.n);
    if (p.p) OPENSSL_cleanse(p.p, (size_t)p.n);
    free(sub); free(q.p); free(a.p); free(p.p);
    return rc;
}
#endif
