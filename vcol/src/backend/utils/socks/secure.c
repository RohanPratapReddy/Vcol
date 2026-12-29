/* secure.c: a VsoLink (socks.h): who is there, and encryption. Protocol "vcol-net 1"; numbers are little-endian.
 *
 *     1  client -> server   "VCOLNET1", flags (1: AES wanted), 0, 32 random bytes, X25519, ML-KEM-768 public key                 1264 bytes
 *     2  server -> client   "VCOLNET1", flags (1: AES taken), 0, 32 random bytes, X25519, ML-KEM-768 ciphertext                  1168 bytes
 *        secret = HMAC(SHA-256(name, 1, 2), ML-KEM secret | X25519 secret); all keys below come from it by HMAC with a label and what was said so far
 *     3  server -> client   encrypted: its public keys, a signature (ML-DSA) and a MAC over everything so far
 *     4  client -> server   the same of the client, sent only after 3 was found right: a stranger learns nothing about the client
 *        two new keys, one for each direction, that depend on 1 to 4
 *     then records: 4 bytes length of what follows (authenticated as well), up to 64 KiB encrypted, 16 bytes tag. The nonce is the number of the record under this key, so nothing can be left out, sent
 *     twice or in another order. After 2^20 records a new key is made from the old one, which is wiped.
 *
 * Long keys are named by the signature context "vcol-net-v1"; a signature for a seal ("vcol-seal-v1") never fits here, nor the other way round. */
#ifdef VCOL_UTILS_INSIDE
enum { VSO_HEAD = 80, VSO_HELLO = VSO_HEAD + VSL_KEM768_PK, VSO_REPLY = VSO_HEAD + VSL_KEM768_CT, VSO_REC = 65536, VSO_REC_ALL = VSO_REC + 20, VSO_BATCH = 4, VSO_ID = 8 + VSL_DSA87_PK + VSL_KEM1024_PK };
#define VSO_REKEY (1u << 20)
#define VSO_WRITE_MS 60000
static const uint8_t vso_ctx[12] = "vcol-net-v1";

typedef struct { EVP_CIPHER_CTX *c; uint8_t key[32]; uint64_t n; int aes, enc; } VsoWay;
struct VsoLink {
    VsoFd fd;
    VsoWay in, out;
    char peer[65];
    uint8_t *buf; size_t at, end;                                     /* what has come and is not decrypted yet */
    const uint8_t *p; size_t left;                                    /* the record that is being handed out; it stands in buf */
    uint8_t *obuf;
    int rbroken, ended, wbroken;                                             /* reading, writing: each belongs to the thread that does it */
};

static int vso_label(const uint8_t key[32], const char *label, const uint8_t th[32], uint8_t out[32]) {
    uint8_t m[48];
    const size_t n = strlen(label);
    unsigned l = 32;
    if (n > 15) return -1;
    memset(m, 0, sizeof m);
    memcpy(m, label, n); memcpy(m + 16, th, 32);
    return HMAC(EVP_sha256(), key, 32, m, sizeof m, out, &l) ? 0 : -1;
}
static void vso_mix(char role, const uint8_t before[32], const void *p, size_t n, uint8_t out[32]) {      /* everything so far, and this */
    Sha s;
    const uint8_t r = (uint8_t)role;
    sha_init_big(&s);
    sha_update(&s, &r, 1); sha_update(&s, before, 32); sha_update(&s, (const uint8_t *)p, n);
    sha_final(&s, out);
}

/* ---- records */
static int vso_way_key(VsoWay *w, const uint8_t key[32]) {
    memcpy(w->key, key, 32);
    w->n = 0;
    return EVP_CipherInit_ex(w->c, w->aes ? EVP_aes_256_gcm() : EVP_chacha20_poly1305(), NULL, w->key, NULL, w->enc) == 1 ? 0 : -1;
}
static int vso_way_run(VsoWay *w, const uint8_t len[4], uint8_t *p, size_t n, uint8_t tag[16]) {      /* in place */
    uint8_t nonce[12] = {0};
    int l, e;
    if (w->n == VSO_REKEY) {
        static const uint8_t none[32];
        uint8_t k[32];
        const int bad = vso_label(w->key, "next key", none, k) || vso_way_key(w, k);
        OPENSSL_cleanse(k, sizeof k);
        if (bad) return -1;
    }
    memcpy(nonce + 4, &w->n, 8);
    w->n++;
    if (EVP_CipherInit_ex(w->c, NULL, NULL, NULL, nonce, w->enc) != 1 || EVP_CipherUpdate(w->c, NULL, &l, len, 4) != 1) return -1;
    if (!w->enc && EVP_CIPHER_CTX_ctrl(w->c, EVP_CTRL_AEAD_SET_TAG, 16, tag) != 1) return -1;
    if (EVP_CipherUpdate(w->c, p, &l, p, (int)n) != 1 || EVP_CipherFinal_ex(w->c, p + l, &e) != 1) { OPENSSL_cleanse(p, n); return -1; }
    return !w->enc || EVP_CIPHER_CTX_ctrl(w->c, EVP_CTRL_AEAD_GET_TAG, 16, tag) == 1 ? 0 : -1;
}
/* a and b one after the other, in as few records as possible */
static int vso_link_send(VsoLink *l, const void *a, size_t na, const void *b, size_t nb) {
    const uint8_t *p = (const uint8_t *)a, *q = (const uint8_t *)b;
    if (l->wbroken) return -1;
    while (na || nb) {
        size_t at = 0;
        for (int k = 0; k < VSO_BATCH && (na || nb); k++) {
            uint8_t *r = l->obuf + at;
            const size_t x = na < VSO_REC ? na : VSO_REC, y = nb < VSO_REC - x ? nb : VSO_REC - x;
            const uint32_t n = (uint32_t)(x + y + 16);
            memcpy(r, &n, 4);
            if (x) memcpy(r + 4, p, x);
            if (y) memcpy(r + 4 + x, q, y);
            p += x; na -= x;
            if (y) q += y;
            nb -= y;
            if (vso_way_run(&l->out, r, r + 4, x + y, r + 4 + x + y)) { l->wbroken = 1; return -1; }
            at += 4 + n;
        }
        if (vso_tcp_write(l->fd, l->obuf, at, VSO_WRITE_MS)) { l->wbroken = 1; return -1; }
    }
    return 0;
}
/* the next record -> 1 with p and left; VSO_CLOSED, VSO_AGAIN, VSO_FAILED. Only when left is 0 */
static int vso_link_next(VsoLink *l, uint64_t until) {
    if (l->rbroken) return VSO_FAILED;
    for (;;) {
        const size_t have = l->end - l->at;
        size_t want = 4;
        if (have >= 4) {
            uint32_t n;
            memcpy(&n, l->buf + l->at, 4);
            if (n < 17 || n > VSO_REC + 16) break;
            want = 4 + (size_t)n;
            if (have >= want) {
                uint8_t *r = l->buf + l->at;
                if (vso_way_run(&l->in, r, r + 4, n - 16, r + 4 + n - 16)) break;
                l->p = r + 4; l->left = n - 16; l->at += want;
                return 1;
            }
        }
        if (l->at && VSO_BATCH * VSO_REC_ALL - l->at < want) { memmove(l->buf, l->buf + l->at, have); l->at = 0; l->end = have; }
        if (!have) l->at = l->end = 0;
        const int64_t k = vso_tcp_read(l->fd, l->buf + l->end, VSO_BATCH * VSO_REC_ALL - l->end, until);
        if (k == VSO_AGAIN || (k == VSO_CLOSED && !have)) return (int)k;
        if (k <= 0) { l->ended = 1; break; }
        l->end += (size_t)k;
    }
    l->rbroken = 1;
    return VSO_FAILED;
}
int64_t vso_link_read(void *link, void *p, size_t n) {
    VsoLink *l = (VsoLink *)link;
    if (!l->left) { const int r = vso_link_next(l, sys_mono_ms() + 1000); if (r <= 0) return r; }
    if (n > l->left) n = l->left;
    memcpy(p, l->p, n);
    l->p += n; l->left -= n;
    return (int64_t)n;
}
int64_t vso_link_write(void *link, const void *p, size_t n) { return vso_link_send((VsoLink *)link, p, n, NULL, 0) ? VSO_FAILED : (int64_t)n; }
const char *vso_link_peer(const VsoLink *l) { return l->peer; }
void vso_link_close(void *link) {
    VsoLink *l = (VsoLink *)link;
    if (!l) return;
    if (l->fd != VSO_NOFD) vso_fd_close(l->fd);
    EVP_CIPHER_CTX_free(l->in.c); EVP_CIPHER_CTX_free(l->out.c);
    if (l->buf) OPENSSL_cleanse(l->buf, VSO_BATCH * VSO_REC_ALL);
    free(l->buf); free(l->obuf);
    vsl_secret_free(l, sizeof *l);
}
static VsoLink *vso_link_new(VsoFd fd) {                              /* takes fd, also when it fails */
    VsoLink *l = (VsoLink *)vsl_secret(sizeof *l);
    if (!l) { vso_fd_close(fd); return NULL; }
    l->fd = fd; l->out.enc = 1;
    l->in.c = EVP_CIPHER_CTX_new(); l->out.c = EVP_CIPHER_CTX_new();
    l->buf = (uint8_t *)malloc(VSO_BATCH * VSO_REC_ALL); l->obuf = (uint8_t *)malloc(VSO_BATCH * VSO_REC_ALL);
    if (!l->in.c || !l->out.c || !l->buf || !l->obuf) { vso_link_close(l); return NULL; }
    return l;
}

/* ---- the beginning */
static int vso_exact(VsoFd fd, uint8_t *p, size_t n, uint64_t until) {      /* not a byte more: what follows is encrypted */
    while (n) { const int64_t k = vso_tcp_read(fd, p, n, until); if (k <= 0) return -1; p += k; n -= (size_t)k; }
    return 0;
}
static EVP_PKEY *vso_x_new(uint8_t pub[32]) {
    EVP_PKEY *k = NULL;
    size_t n = 32;
    EVP_PKEY_CTX *c = EVP_PKEY_CTX_new_id(EVP_PKEY_X25519, NULL);
    if (!c || EVP_PKEY_keygen_init(c) != 1 || EVP_PKEY_keygen(c, &k) != 1 || EVP_PKEY_get_raw_public_key(k, pub, &n) != 1 || n != 32) { EVP_PKEY_free(k); k = NULL; }
    EVP_PKEY_CTX_free(c);
    return k;
}
static int vso_x_secret(EVP_PKEY *own, const uint8_t pub[32], uint8_t out[32]) {      /* a point that would give zero is refused by EVP_PKEY_derive */
    EVP_PKEY *his = EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, NULL, pub, 32);
    EVP_PKEY_CTX *c = his ? EVP_PKEY_CTX_new(own, NULL) : NULL;
    size_t n = 32;
    const int ok = c && EVP_PKEY_derive_init(c) == 1 && EVP_PKEY_derive_set_peer(c, his) == 1 && EVP_PKEY_derive(c, out, &n) == 1 && n == 32;
    EVP_PKEY_CTX_free(c); EVP_PKEY_free(his);
    return ok ? 0 : -1;
}
static int vso_sign(const VslKey *k, char role, const uint8_t th[32], uint8_t *sig) {
    uint8_t m[33], pk[VSL_DSA87_PK], *sk = (uint8_t *)vsl_secret(VSL_DSA87_SK);
    if (!sk) return -1;
    m[0] = (uint8_t)role; memcpy(m + 1, th, 32);
    int bad = k->strong ? vsl_mldsa87_keypair_internal(pk, sk, k->seeds) : vsl_mldsa65_keypair_internal(pk, sk, k->seeds);
    if (!bad) bad = k->strong ? vsl_mldsa87_signature(sig, m, sizeof m, vso_ctx, 11, sk) : vsl_mldsa65_signature(sig, m, sizeof m, vso_ctx, 11, sk);
    vsl_secret_free(sk, VSL_DSA87_SK);
    return bad ? -1 : 0;
}
static int vso_signed(const VslKey *k, char role, const uint8_t th[32], const uint8_t *sig) {      /* 1: right */
    uint8_t m[33];
    m[0] = (uint8_t)role; memcpy(m + 1, th, 32);
    return !(k->strong ? vsl_mldsa87_verify(sig, m, sizeof m, vso_ctx, 11, k->dsa) : vsl_mldsa65_verify(sig, m, sizeof m, vso_ctx, 11, k->dsa));
}
/* messages 3 and 4. role: 's' or 'c'; the signature is over th with the public keys, the MAC over that with the signature. th goes on */
static int vso_id_send(VsoLink *l, const VslKey *k, char role, const uint8_t hs[32], const uint8_t t1[32], uint8_t th[32]) {
    uint8_t *m = (uint8_t *)calloc(1, VSO_ID + VSL_DSA87_SIG + 32), fk[32];
    const uint32_t strong = (uint32_t)k->strong;
    const size_t a = vsl_dsa_pk(k->strong), b = vsl_kem_pk(k->strong), s = vsl_dsa_sig(k->strong), id = 8 + a + b;
    unsigned n = 32;
    if (!m) return -1;
    memcpy(m, &strong, 4); memcpy(m + 8, k->dsa, a); memcpy(m + 8 + a, k->kem, b);
    vso_mix(role, th, m, id, th);
    int bad = vso_sign(k, role, th, m + id);
    if (!bad) { vso_mix(role, th, m + id, s, th); bad = vso_label(hs, role == 's' ? "server mac" : "client mac", t1, fk) || !HMAC(EVP_sha256(), fk, 32, th, 32, m + id + s, &n); }
    if (!bad) bad = vso_link_send(l, m, id + s + 32, NULL, 0);
    OPENSSL_cleanse(fk, sizeof fk);
    free(m);
    return bad ? -1 : 0;
}
static int vso_id_get(VsoLink *l, char role, const uint8_t hs[32], const uint8_t t1[32], uint8_t th[32], uint64_t until) {      /* l->peer is proven when it returns 0. -2: he went instead; -3: the connection broke, or it took too long */
    uint8_t mac[32], fk[32];
    uint32_t w[2];
    unsigned n = 32;
    const int r = vso_link_next(l, until);
    if (r != 1) return r == VSO_CLOSED ? -2 : r == VSO_AGAIN || l->ended ? -3 : -1;
    const uint8_t *m = l->p;
    const size_t got = l->left;
    l->left = 0;
    if (got < 8) return -1;
    memcpy(w, m, 8);
    if (w[0] > 1 || w[1]) return -1;
    const int strong = (int)w[0];
    const size_t a = vsl_dsa_pk(strong), b = vsl_kem_pk(strong), s = vsl_dsa_sig(strong), id = 8 + a + b;
    if (got != id + s + 32) return -1;
    VslKey *k = vsl_key_new(VSL_PUBLIC);
    if (!k) return -1;
    k->strong = strong;
    memcpy(k->dsa, m + 8, a); memcpy(k->kem, m + 8 + a, b);
    vsl_fingerprint(k);
    vso_mix(role, th, m, id, th);
    int bad = !vso_signed(k, role, th, m + id);
    vso_mix(role, th, m + id, s, th);
    bad = bad || vso_label(hs, role == 's' ? "server mac" : "client mac", t1, fk) || !HMAC(EVP_sha256(), fk, 32, th, 32, mac, &n) || CRYPTO_memcmp(mac, m + id + s, 32);
    if (!bad) memcpy(l->peer, k->hex, 65);
    OPENSSL_cleanse(fk, sizeof fk);
    vsl_key_free(k);
    return bad ? -1 : 0;
}
static int vso_keys(VsoLink *l, int server, const uint8_t from[32], const char *c, const char *s, const uint8_t th[32]) {
    uint8_t a[32], b[32];
    const int bad = vso_label(from, c, th, a) || vso_label(from, s, th, b) || vso_way_key(server ? &l->in : &l->out, a) || vso_way_key(server ? &l->out : &l->in, b);
    OPENSSL_cleanse(a, sizeof a); OPENSSL_cleanse(b, sizeof b);
    return bad ? -1 : 0;
}
/* want: the fingerprint the server must have (client), NULL: this is the server. A message names the reason only as far as it is known */
static int vso_begin(VsoLink *l, const VslKey *key, const char *want, uint64_t until, char *err, size_t errlen) {
    typedef struct { uint8_t ksk[VSL_KEM768_SK], ss[64], hs[32]; } Tmp;
    const int server = !want;
    uint8_t hello[VSO_HELLO], reply[VSO_REPLY], t1[32], th[32];
    Tmp *t = (Tmp *)vsl_secret(sizeof *t);
    EVP_PKEY *x = NULL;
    uint32_t w[2] = {0, 0};
    unsigned n = 32;
    int rc = VU_OK, r;
    if (!t) return vu_fail(err, errlen, VU_E_OTHER, "out of memory");
    memset(hello, 0, sizeof hello); memset(reply, 0, sizeof reply);
    uint8_t *mine = server ? reply : hello;
    if (!key || key->kind != VSL_PRIVATE) { rc = vu_fail(err, errlen, VU_E_ARG, "a private key is needed (vcol keygen NAME --pq)"); goto out; }
    memcpy(mine, "VCOLNET1", 8);
    if (v9_random_bytes(mine + 16, 32) || !(x = vso_x_new(mine + 48))) goto broken;
    if (!server) {
        w[0] = (uint32_t)vsl_aes_fast();
        memcpy(hello + 8, w, 8);
        if (vsl_mlkem768_keypair(hello + VSO_HEAD, t->ksk)) goto broken;
        if (vso_tcp_write(l->fd, hello, sizeof hello, VSO_WRITE_MS) || vso_exact(l->fd, reply, sizeof reply, until)) { rc = vu_fail(err, errlen, VU_E_IO, "no vcol server answers there, or it has no room now"); goto out; }
        if (memcmp(reply, "VCOLNET1", 8)) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "what answers there is no vcol server of this version"); goto out; }
        memcpy(w, reply + 8, 8);
        if (w[0] > 1 || w[1]) goto wrong;
        if (vso_x_secret(x, reply + 48, t->ss + 32) || vsl_mlkem768_dec(t->ss, reply + VSO_HEAD, t->ksk)) goto wrong;
    } else {
        if (vso_exact(l->fd, hello, sizeof hello, until) || memcmp(hello, "VCOLNET1", 8)) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "it does not speak this protocol"); goto out; }
        memcpy(w, hello + 8, 8);
        if (w[0] > 1 || w[1]) goto wrong;
        w[0] = w[0] && vsl_aes_fast();                                /* AES only when both have it in the processor */
        memcpy(reply + 8, w, 8);
        if (vsl_mlkem768_enc(reply + VSO_HEAD, t->ss, hello + VSO_HEAD) || vso_x_secret(x, hello + 48, t->ss + 32)) goto wrong;      /* also a public key that is none */
        if (vso_tcp_write(l->fd, reply, sizeof reply, 10000)) { rc = vu_fail(err, errlen, VU_E_IO, "it has gone"); goto out; }
    }
    l->in.aes = l->out.aes = (int)w[0];
    vso_mix('1', vsl_none, hello, sizeof hello, t1);
    vso_mix('2', t1, reply, sizeof reply, t1);
    if (!HMAC(EVP_sha256(), t1, 32, t->ss, 64, t->hs, &n) || vso_keys(l, server, t->hs, "client hello", "server hello", t1)) goto broken;
    memcpy(th, t1, 32);
    if (server) {
        if (vso_id_send(l, key, 's', t->hs, t1, th)) { rc = vu_fail(err, errlen, VU_E_IO, "it has gone"); goto out; }
        if ((r = vso_id_get(l, 'c', t->hs, t1, th, until))) {
            if (r == -2) rc = vu_fail(err, errlen, VU_E_PERM, "it went when it saw the key of this server"); else if (r == -3) rc = vu_fail(err, errlen, VU_E_IO, "it has gone"); else goto wrong;
            goto out;
        }
    } else {
        if ((r = vso_id_get(l, 's', t->hs, t1, th, until))) {
            if (r > -2) goto wrong;
            rc = vu_fail(err, errlen, VU_E_IO, "the connection broke before the server had said who it is"); goto out;      /* no proof was wrong: it can be tried again */
        }
        if (strcmp(l->peer, want)) { rc = vu_fail(err, errlen, VU_E_PERM, "ANOTHER SERVER answers there: its key is %s, not the one that was named. Nothing was sent", l->peer); goto out; }
        if (vso_id_send(l, key, 'c', t->hs, t1, th)) { rc = vu_fail(err, errlen, VU_E_IO, "the server has gone"); goto out; }
    }
    if (vso_keys(l, server, t->hs, "client data", "server data", th)) goto broken;
    goto out;
wrong:
    rc = vu_fail(err, errlen, VU_E_PERM, "the other side could not prove who it is, or somebody on the way changed something");
    goto out;
broken:
    rc = vu_fail(err, errlen, VU_E_OTHER, "no connection can be made: no random numbers, no memory, or the library for encryption fails");
out:
    EVP_PKEY_free(x);
    vsl_secret_free(t, sizeof *t);
    return rc;
}
int vso_link_open(const char *address, const VslKey *key, const char *server, uint32_t ms, VsoLink **out, char *err, size_t errlen) {
    VU_ERR;
    VsoFd fd;
    VsoLink *l;
    const uint64_t until = sys_mono_ms() + (ms ? ms : 15000);
    if (!out || !address || !key || !server || strlen(server) != 64) return vu_fail(err, errlen, VU_E_ARG, "an address, a private key and the key of the server are needed");
    *out = NULL;
    int rc = vso_tcp_connect(address, until, &fd, err, errlen);
    if (rc) return rc;
    if (!(l = vso_link_new(fd))) return vu_fail(err, errlen, VU_E_OTHER, "out of memory");
    if ((rc = vso_begin(l, key, server, until, err, errlen))) { vso_link_close(l); return rc; }
    *out = l;
    return VU_OK;
}

/* ---- names of keys */
int vso_who(const char *text, char fp[65], char *err, size_t errlen) {
    VU_ERR;
    if (!text || !*text) return vu_fail(err, errlen, VU_E_ARG, "the key of the other side is missing: a file NAME.pub, or its fingerprint");
    if (strlen(text) == 64 && strspn(text, "0123456789abcdef") == 64) { memcpy(fp, text, 65); return VU_OK; }
    VslKey *k = NULL;
    const int rc = vsl_key_read(&k, text, NULL, err, errlen);
    if (!rc) memcpy(fp, k->hex, 65);
    vsl_key_free(k);
    return rc;
}
#endif
