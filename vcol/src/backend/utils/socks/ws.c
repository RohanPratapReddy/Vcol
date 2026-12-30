/* ws.c: a WebSocket (RFC 6455), the side of the server, for pages in a browser. Everything here comes from outside: the head of a request has at most 8 KiB, a length is compared before memory is
 * taken, only binary frames count, those of a client have to be masked, there are no extensions. Nothing is believed about who it is: that is the work of what stands above it. */
#ifdef VCOL_UTILS_INSIDE
#define WSK_HEAD 8192
#define WSK_ROOM 10                                                   /* so many bytes stand free before a message, for the head of its frame: it goes out without a copy */

/* ---- the head of a request */
typedef struct { char method[8], path[4096], host[128], origin[256], key[32], protocol[64]; int upgrade, version; } WskAsk;
static int wsk_has(const char *v, size_t n, const char *word) {       /* one of the words between commas */
    const size_t m = strlen(word);
    for (size_t k = 0; k < n;) {
        while (k < n && (v[k] == ' ' || v[k] == '\t' || v[k] == ',')) k++;
        size_t e = k; while (e < n && v[e] != ',') e++;
        size_t z = e; while (z > k && (v[z - 1] == ' ' || v[z - 1] == '\t')) z--;
        if (z - k == m && !strncasecmp(v + k, word, m)) return 1;
        k = e;
    }
    return 0;
}
static int wsk_put(char *to, size_t room, const char *p, size_t n) { if (*to || !n || n >= room) return -1; memcpy(to, p, n); to[n] = 0; return 0; }      /* twice is an error: two readers could take different ones */
/* p: the head with the empty line at its end. 0, or -1: this is no request, or one with something in it that could be read in two ways */
static int wsk_parse(const char *p, size_t n, WskAsk *a) {
    int up = 0, con = 0; size_t at = 0;
    memset(a, 0, sizeof *a);
    for (int line = 0; ; line++) {
        size_t e = at; while (e + 1 < n && !(p[e] == '\r' && p[e + 1] == '\n')) { if ((uint8_t)p[e] < 32 && p[e] != '\t') return -1; if ((uint8_t)p[e] > 126) return -1; e++; }
        if (e + 1 >= n) return -1;
        const char *s = p + at; const size_t l = e - at; at = e + 2;
        if (!line) {
            const char *b = (const char *)memchr(s, ' ', l), *c = b ? (const char *)memchr(b + 1, ' ', l - (size_t)(b + 1 - s)) : NULL;
            if (!c || (size_t)(s + l - c) != 9 || memcmp(c, " HTTP/1.1", 9) || wsk_put(a->method, sizeof a->method, s, (size_t)(b - s)) || b[1] != '/' || wsk_put(a->path, sizeof a->path, b + 1, (size_t)(c - b - 1))) return -1;
            continue;
        }
        if (!l) return at == n ? (a->upgrade = up && con, 0) : -1;    /* nothing may follow: a page that asks has to wait for the answer */
        const char *c = (const char *)memchr(s, ':', l);
        if (!c || c == s || *s == ' ' || *s == '\t' || c[-1] == ' ' || c[-1] == '\t') return -1;
        const size_t m = (size_t)(c - s); const char *v = c + 1; size_t k = l - m - 1;
        while (k && (*v == ' ' || *v == '\t')) { v++; k--; }
        while (k && (v[k - 1] == ' ' || v[k - 1] == '\t')) k--;
#define WSK_IS(name) (m == sizeof name - 1 && !strncasecmp(s, name, m))
        if (WSK_IS("host")) { if (wsk_put(a->host, sizeof a->host, v, k)) return -1; }
        else if (WSK_IS("origin")) { if (wsk_put(a->origin, sizeof a->origin, v, k)) return -1; }
        else if (WSK_IS("sec-websocket-key")) { if (wsk_put(a->key, sizeof a->key, v, k)) return -1; }
        else if (WSK_IS("sec-websocket-protocol")) { if (wsk_put(a->protocol, sizeof a->protocol, v, k)) return -1; }
        else if (WSK_IS("sec-websocket-version")) { if (a->version || k != 2 || memcmp(v, "13", 2)) return -1; a->version = 13; }
        else if (WSK_IS("upgrade")) up |= wsk_has(v, k, "websocket");
        else if (WSK_IS("connection")) con |= wsk_has(v, k, "upgrade");
        else if (WSK_IS("transfer-encoding") || (WSK_IS("content-length") && !(k == 1 && *v == '0'))) return -1;      /* no request here has a body */
#undef WSK_IS
    }
}
/* until: for all of it. 0, -1: gone, too long, too late, or no request */
static int wsk_hear_head(VsoFd fd, WskAsk *a, uint64_t until) {
    char p[WSK_HEAD]; size_t n = 0;
    while (n < sizeof p) {
        const int64_t k = vso_tcp_read(fd, p + n, sizeof p - n, until);
        if (k <= 0) return -1;
        const size_t was = n > 3 ? n - 3 : 0; n += (size_t)k;
        for (size_t z = was; z + 4 <= n; z++) if (!memcmp(p + z, "\r\n\r\n", 4)) return z + 4 == n ? wsk_parse(p, n, a) : -1;
    }
    return -1;
}

/* ---- SHA-1 and base64: only for the answer to the browser, which proves nothing but that a WebSocket is spoken here */
static void wsk_sha1(const uint8_t *p, size_t n, uint8_t out[20]) {   /* n: 119 at most */
    uint8_t b[128] = {0}; uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0}; const size_t all = n + 9 <= 64 ? 64 : 128;
    memcpy(b, p, n); b[n] = 0x80; for (int k = 0; k < 4; k++) b[all - 1 - (size_t)k] = (uint8_t)((uint64_t)n * 8 >> 8 * k);
    for (size_t at = 0; at < all; at += 64) {
        uint32_t w[80], x[5]; memcpy(x, h, sizeof x);
        for (int k = 0; k < 16; k++) w[k] = (uint32_t)b[at + 4 * (size_t)k] << 24 | (uint32_t)b[at + 4 * (size_t)k + 1] << 16 | (uint32_t)b[at + 4 * (size_t)k + 2] << 8 | b[at + 4 * (size_t)k + 3];
        for (int k = 16; k < 80; k++) { const uint32_t v = w[k - 3] ^ w[k - 8] ^ w[k - 14] ^ w[k - 16]; w[k] = v << 1 | v >> 31; }
        for (int k = 0; k < 80; k++) {
            const uint32_t f = k < 20 ? (x[1] & x[2]) | (~x[1] & x[3]) : k < 40 || k >= 60 ? x[1] ^ x[2] ^ x[3] : (x[1] & x[2]) | (x[1] & x[3]) | (x[2] & x[3]);
            const uint32_t t = (x[0] << 5 | x[0] >> 27) + f + x[4] + w[k] + (k < 20 ? 0x5A827999u : k < 40 ? 0x6ED9EBA1u : k < 60 ? 0x8F1BBCDCu : 0xCA62C1D6u);
            x[4] = x[3]; x[3] = x[2]; x[2] = x[1] << 30 | x[1] >> 2; x[1] = x[0]; x[0] = t;
        }
        for (int k = 0; k < 5; k++) h[k] += x[k];
    }
    for (int k = 0; k < 20; k++) out[k] = (uint8_t)(h[k / 4] >> (24 - 8 * (k % 4)));
}
static void wsk_accept(const char *key, char out[29]) {
    static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char b[80]; uint8_t h[21] = {0};
    const int n = snprintf(b, sizeof b, "%.31s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", key);
    wsk_sha1((const uint8_t *)b, (size_t)n, h);
    for (int k = 0; k < 7; k++) { const uint32_t v = (uint32_t)h[3 * k] << 16 | (uint32_t)h[3 * k + 1] << 8 | h[3 * k + 2]; for (int z = 0; z < 4; z++) out[4 * k + z] = t[v >> (18 - 6 * z) & 63]; }
    out[27] = '='; out[28] = 0;
}

/* ---- frames */
typedef struct { int fin, op; uint64_t len; uint8_t mask[4]; } WskFrame;
/* the head of a frame of a client: how many bytes it has, 0: not all of them are there yet, -1: it breaks the rules */
static int wsk_frame(const uint8_t *p, size_t n, WskFrame *f) {
    if (n < 2) return 0;
    const int small = p[1] & 127, more = small == 126 ? 2 : small == 127 ? 8 : 0;
    f->fin = p[0] >> 7; f->op = p[0] & 15; f->len = (uint64_t)small;
    if (p[0] & 0x70 || !(p[1] & 128) || !(f->op <= 2 || (f->op >= 8 && f->op <= 10))) return -1;
    if (f->op >= 8 && (!f->fin || small > 125)) return -1;
    if (n < (size_t)(6 + more)) return 0;
    if (more) { f->len = 0; for (int k = 0; k < more; k++) f->len = f->len << 8 | p[2 + k]; if (f->len < (more == 2 ? 126u : 65536u) || f->len >> 63) return -1; }
    memcpy(f->mask, p + 2 + more, 4);
    return 6 + more;
}
typedef struct {
    VsoFd fd; pthread_mutex_t w;                                      /* w: writing. Pongs come from the thread that reads */
    uint8_t buf[16384]; size_t at, n;
    uint64_t left; WskFrame f; uint32_t turn; int in;                 /* left: of the frame that is being read; in: inside a message */
    uint64_t heard;                                                   /* when the last byte came */
    int gone;
} Wsk;
/* the page that asked becomes a WebSocket. Who it is was looked at before */
static int wsk_begin(Wsk *w, VsoFd fd, const WskAsk *a, const char *protocol) {
    char ok[29], t[320];
    memset(w, 0, sizeof *w); w->fd = fd; w->heard = sys_mono_ms();
    if (!a->upgrade || a->version != 13 || strlen(a->key) != 24 || strcmp(a->method, "GET")) return -1;
    if (protocol && !wsk_has(a->protocol, strlen(a->protocol), protocol)) return -1;
    wsk_accept(a->key, ok);
    const int n = snprintf(t, sizeof t, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n%s%s%s\r\n", ok, protocol ? "Sec-WebSocket-Protocol: " : "", protocol ? protocol : "", protocol ? "\r\n" : "");
    if (vso_tcp_write(fd, t, (size_t)n, 10000)) return -1;
    pthread_mutex_init(&w->w, NULL);
    return 0;
}
static void wsk_end(Wsk *w) { pthread_mutex_destroy(&w->w); }
/* p: WSK_ROOM free bytes, then the n that are sent */
static int wsk_send(Wsk *w, int op, uint8_t *p, uint64_t n) {
    uint8_t *h = p + WSK_ROOM; int k;
    if (n < 126) { h -= k = 2; h[1] = (uint8_t)n; }
    else if (n < 65536) { h -= k = 4; h[1] = 126; h[2] = (uint8_t)(n >> 8); h[3] = (uint8_t)n; }
    else { h -= k = 10; h[1] = 127; for (int z = 0; z < 8; z++) h[2 + z] = (uint8_t)(n >> (56 - 8 * z)); }
    h[0] = (uint8_t)(128 | op);
    pthread_mutex_lock(&w->w);
    int rc = w->gone ? -1 : vso_tcp_write(w->fd, h, (size_t)n + (size_t)k, 10000);
    if (rc || op == 8) w->gone = 1;                                   /* half a frame may be out: nothing more can follow it */
    pthread_mutex_unlock(&w->w);
    return rc;
}
static void wsk_close(Wsk *w, int why) { uint8_t b[WSK_ROOM + 2]; b[WSK_ROOM] = (uint8_t)(why >> 8); b[WSK_ROOM + 1] = (uint8_t)why; (void)wsk_send(w, 8, b, 2); }
static int wsk_ping(Wsk *w) { uint8_t b[WSK_ROOM]; return wsk_send(w, 9, b, 0); }
static int64_t wsk_more(Wsk *w, uint64_t until) {
    if (w->at) { memmove(w->buf, w->buf + w->at, w->n - w->at); w->n -= w->at; w->at = 0; }
    const int64_t k = vso_tcp_read(w->fd, w->buf + w->n, sizeof w->buf - w->n, until);
    if (k > 0) { w->n += (size_t)k; w->heard = sys_mono_ms(); }
    return k;
}
/* up to n bytes of a message; *end: with them it is whole. VSO_CLOSED, VSO_AGAIN: nothing until then, and one can go on later; VSO_FAILED: also when a rule was broken */
static int64_t wsk_read(Wsk *w, uint8_t *p, size_t n, int *end, uint64_t until) {
    int64_t k;
    *end = 0;
    for (;;) {
        if (w->left) {
            if (w->at == w->n && (k = wsk_more(w, until)) <= 0) return k;
            size_t m = w->n - w->at; if (m > w->left) m = (size_t)w->left;
            if (m > n) m = n;
            const uint8_t *q = w->buf + w->at; size_t z = 0;
            for (; z < m && w->turn & 3; z++) p[z] = q[z] ^ w->f.mask[w->turn++ & 3];
            uint32_t four; memcpy(&four, w->f.mask, 4); const uint64_t eight = (uint64_t)four << 32 | four;
            for (; z + 8 <= m; z += 8) { uint64_t v; memcpy(&v, q + z, 8); v ^= eight; memcpy(p + z, &v, 8); }
            for (; z < m; z++) p[z] = q[z] ^ w->f.mask[w->turn++ & 3];
            w->at += m; w->left -= m;
            if (!w->left && w->f.fin) { *end = 1; w->in = 0; }
            return (int64_t)m;
        }
        WskFrame f; const int h = wsk_frame(w->buf + w->at, w->n - w->at, &f);
        if (h < 0 || (h && f.op < 8 && (f.op == 1 || (f.op == 0) != w->in))) { wsk_close(w, h > 0 && f.op == 1 ? 1003 : 1002); return VSO_FAILED; }
        if (!h || (f.op >= 8 && w->n - w->at < (size_t)h + f.len)) { if ((k = wsk_more(w, until)) <= 0) return k; continue; }
        w->at += (size_t)h;
        if (f.op < 8) { w->f = f; w->turn = 0; w->left = f.len; w->in = 1; if (!f.len && f.fin) { w->in = 0; *end = 1; return 0; } continue; }
        uint8_t b[WSK_ROOM + 125];
        for (size_t z = 0; z < f.len; z++) b[WSK_ROOM + z] = w->buf[w->at + z] ^ f.mask[z & 3];
        w->at += (size_t)f.len;
        if (f.op == 8) { wsk_close(w, 1000); return VSO_CLOSED; }
        if (f.op == 9 && wsk_send(w, 10, b, f.len)) return VSO_FAILED;
    }
}
/* one whole message behind what is in o, most bytes at most; what has come of it stays in o when it returns VSO_AGAIN. 1: it is whole */
static int64_t wsk_message(Wsk *w, WJBuf *o, uint64_t most, uint64_t until) {
    for (;;) {
        uint8_t p[16384]; int end;
        const int64_t k = wsk_read(w, p, sizeof p, &end, until);
        if (k < 0 || (!k && !end)) return k;
        if (o->n + (uint64_t)k > most) { wsk_close(w, 1009); return VSO_FAILED; }
        wjb_put(o, p, (uint64_t)k);
        if (end) return 1;
    }
}
#endif
