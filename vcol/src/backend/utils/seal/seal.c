/* seal.c: seals behind files (seal.h; design: .dmp/.seal/seal-design.md, whose sections are named below). Part of vcol.c, which includes it after the archive.
 *
 *     content | SIG5 (if any) | seal area | FEC5 (if any)            seal area = HID5 (if hidden), SPG5 pages, SEL5; a new seal stands behind the old one, and its area begins where that one began
 *
 * What is proven is the statement of 256 bytes in SEL5. It names the end of the content, its last 72 bytes and the root page of the index; the index names every byte of the content by
 * SHA-256. The size, the places of the repair bytes, the digest and the salt in the first 320 bytes are taken as zero, for they change without a new seal.
 *
 * TWO THINGS ARE NOT AS IN THE DESIGN. The last 24 bytes of SEL5 also hold its own length (where the design has a zero), or a reader could not find its beginning. And the index does not
 * name each header, list and page, but the whole content in pieces of 1 MiB, whatever it is: nothing can be forgotten, at 64 bytes for each piece, and every kind of file is compared while it
 * is read (8a) and can have its structure hidden (level 2).
 *
 * Numbers are little-endian and copied as they are, like everywhere in Vcol. The parts: 1 bytes and hashes, 2 keys, 3 slots, 4 the content and its index, 5 the seal block,
 * 6 .vcolx, 7 known seals, 8 checking, 8a reading through a seal, 8b what a change knows, 9 sealing, 10 taking it off, 11 sets, 11a sets read through their seal, 12 changing with the key. */
#include "seal.h"
#ifdef VSL_LIBS_C                                                     /* by itself this file is empty */
#if defined(__aarch64__) && defined(__linux__)
#include <sys/auxv.h>
#endif

#define VSL_PIECE (1u << 20)
#define VSL_READERS_MS 5000                                          /* so long hiding waits for those who read the file */
#define VSL_ENTRIES 64u                                               /* on a page of the index */
#define VSL_LEVELS 6
#define VSL_FRAMES_KEY (1ull << 20)                                   /* frames under one key: 64 GiB */
enum { VSL_FOOT = 72, VSL_LEAST = VCOL_HDR_LEAST };                              /* a footer; the smallest header */
enum { VSL_ST = 256, VSL_FIXED = 280, VSL_PAGE = 8, VSL_ENT = 64, VSL_PW_HEAD = 40, VSL_PW_SLOT = 88, VSL_WRAP = 48, VSL_X_HEAD = 88, VSL_X_AT = VCOL_HDR_PREFIX_LEN, VSL_X_MOST = 16384 };
enum { VSL_K_PAGE = 0, VSL_K_BYTES = 2, VSL_K_HIDDEN = 4 };          /* 1 and 3 were in an earlier draft */
enum { VSL_F_HIDDEN = 1, VSL_F_SET = 2 };                             /* byte 17 of a statement */
enum { VSL_HID_HEAD = 56, VSL_HID_ONE = 32, VSL_HID_TAG = 16, VSL_LIST = 40 };
enum { VSL_P_HMAC = 1, VSL_P_DSA65 = 2, VSL_P_DSA87 = 3 };
static const uint8_t vsl_start[16] = "vcol-seal-v1";                  /* and four zero bytes */
static const uint8_t vsl_none[32];

/* ================================================================ 1. bytes and hashes */

static inline uint64_t vsl_up8(uint64_t n) { return (n + 7) & ~7ull; }
static void vsl_pad(WJBuf *b) { static const uint8_t z[8]; if (b->n % 8) wjb_put(b, z, 8 - b->n % 8); }

/* memory for secrets: on pages of its own, not in core dumps and not written to swap where the system allows it */
static size_t vsl_room(size_t n) { const size_t p = (size_t)v9_pagesize(); return (n + p - 1) / p * p; }
static void *vsl_secret(size_t n) {
    const size_t all = vsl_room(n);
    void *p = v9_aligned_calloc((size_t)v9_pagesize(), all);
    if (!p) return NULL;
#ifdef _WIN32
    VirtualLock(p, all);
#else
    if (mlock(p, all)) {}                                             /* a limit of the system: then it can be swapped out */
#ifdef MADV_DONTDUMP
    if (madvise(p, all, MADV_DONTDUMP)) {}
#endif
#endif
    return p;
}
static void vsl_secret_free(void *p, size_t n) {
    if (!p) return;
    const size_t all = vsl_room(n);
    OPENSSL_cleanse(p, all);
#ifdef _WIN32
    VirtualUnlock(p, all);
#else
#ifdef MADV_DODUMP
    if (madvise(p, all, MADV_DODUMP)) {}
#endif
    munlock(p, all);
#endif
    v9_aligned_free(p);
}

/* HKDF-SHA256 with one block of output */
static int vsl_hkdf(const uint8_t *salt, int saltlen, const uint8_t secret[32], const uint8_t *info, size_t n, uint8_t out[32]) {
    uint8_t prk[32], m[80];
    unsigned l = 32;
    if (n >= sizeof m) return -1;
    memcpy(m, info, n); m[n] = 1;
    const int ok = HMAC(EVP_sha256(), salt, saltlen, secret, 32, prk, &l) && HMAC(EVP_sha256(), prk, 32, m, n + 1, out, &l);
    OPENSSL_cleanse(prk, sizeof prk);
    return ok ? 0 : -1;
}
/* ChaCha20-Poly1305, n bytes in and out. enc: tag is written, else compared: -1 when it is wrong */
static int vsl_aead(int enc, const uint8_t key[32], const uint8_t nonce[12], const uint8_t *more, size_t nmore, const uint8_t *in, size_t n, uint8_t *out, uint8_t tag[16]) {
    int l, e;
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    int ok = c && EVP_CipherInit_ex(c, EVP_chacha20_poly1305(), NULL, key, nonce, enc) == 1 && EVP_CipherUpdate(c, NULL, &l, more, (int)nmore) == 1;
    if (ok && !enc) ok = EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_TAG, 16, tag) == 1;
    ok = ok && EVP_CipherUpdate(c, out, &l, in, (int)n) == 1 && EVP_CipherFinal_ex(c, out + l, &e) == 1;
    if (ok && enc) ok = EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_GET_TAG, 16, tag) == 1;
    EVP_CIPHER_CTX_free(c);
    if (!ok && !enc) OPENSSL_cleanse(out, n);
    return ok ? 0 : -1;
}
/* the same under a key that is used once, so with the nonce zero. enc: n bytes -> n + 16; else n + 16 bytes at in -> n */
static int vsl_wrap(int enc, const uint8_t key[32], const uint8_t *more, size_t nmore, const uint8_t *in, size_t n, uint8_t *out) {
    static const uint8_t nonce[12];
    uint8_t tag[16];
    if (!enc) memcpy(tag, in + n, 16);
    if (vsl_aead(enc, key, nonce, more, nmore, in, n, out, tag)) return -1;
    if (enc) memcpy(out + n, tag, 16);
    return 0;
}

/* ================================================================ 2. keys (6.1, 6.4) */

enum { VSL_PASSWORD = 1, VSL_PUBLIC = 2, VSL_PRIVATE = 3 };
enum { VSL_PW_MOST = 1024, VSL_SEEDS = VSL_DSA_SEED + VSL_KEM_SEED };
struct VslKey {
    int kind, strong;
    uint32_t pwn; uint8_t pw[VSL_PW_MOST];
    uint8_t seeds[VSL_SEEDS];                                         /* ML-DSA, then ML-KEM. The large private keys are made from them when they are needed */
    uint8_t fp[32]; char hex[65];
    uint8_t dsa[VSL_DSA87_PK], kem[VSL_KEM1024_PK];                   /* the public keys */
};
static size_t vsl_dsa_pk(int strong) { return strong ? VSL_DSA87_PK : VSL_DSA65_PK; }
static size_t vsl_kem_pk(int strong) { return strong ? VSL_KEM1024_PK : VSL_KEM768_PK; }
static size_t vsl_dsa_sig(int strong) { return strong ? VSL_DSA87_SIG : VSL_DSA65_SIG; }
static size_t vsl_kem_ct(int strong) { return strong ? VSL_KEM1024_CT : VSL_KEM768_CT; }
static const char *vsl_dsa_name(int strong) { return strong ? "ml-dsa-87" : "ml-dsa-65"; }
static const char *vsl_kem_name(int strong) { return strong ? "ml-kem-1024" : "ml-kem-768"; }

static void vsl_fingerprint(VslKey *k) {                              /* the names with their closing zero bytes, so that nothing can move from one field into the next */
    Sha s;
    sha_init_big(&s);
    sha_update(&s, (const uint8_t *)"vcol-key-v1", 12);
    sha_update(&s, (const uint8_t *)vsl_dsa_name(k->strong), strlen(vsl_dsa_name(k->strong)) + 1);
    sha_update(&s, (const uint8_t *)vsl_kem_name(k->strong), strlen(vsl_kem_name(k->strong)) + 1);
    sha_update(&s, k->dsa, vsl_dsa_pk(k->strong)); sha_update(&s, k->kem, vsl_kem_pk(k->strong));
    sha_final(&s, k->fp);
    hex(k->fp, 32, k->hex);
}
/* the public keys of k->seeds */
static int vsl_expand(VslKey *k) {
    const size_t n = VSL_DSA87_SK + VSL_KEM1024_SK;                   /* room for the larger ones */
    uint8_t *sk = (uint8_t *)vsl_secret(n);
    if (!sk) return -1;
    const int bad = k->strong ? vsl_mldsa87_keypair_internal(k->dsa, sk, k->seeds) || vsl_mlkem1024_keypair_derand(k->kem, sk + VSL_DSA87_SK, k->seeds + VSL_DSA_SEED)
                              : vsl_mldsa65_keypair_internal(k->dsa, sk, k->seeds) || vsl_mlkem768_keypair_derand(k->kem, sk + VSL_DSA87_SK, k->seeds + VSL_DSA_SEED);
    vsl_secret_free(sk, n);
    if (bad) return -1;
    vsl_fingerprint(k);
    return 0;
}
/* over the 256 bytes of a statement, with fresh random numbers */
static int vsl_sign(const VslKey *k, const uint8_t st[VSL_ST], uint8_t *sig) {
    uint8_t pk[VSL_DSA87_PK], *sk = (uint8_t *)vsl_secret(VSL_DSA87_SK);
    if (!sk) return -1;
    int bad = k->strong ? vsl_mldsa87_keypair_internal(pk, sk, k->seeds) : vsl_mldsa65_keypair_internal(pk, sk, k->seeds);
    if (!bad) bad = k->strong ? vsl_mldsa87_signature(sig, st, VSL_ST, vsl_start, 12, sk) : vsl_mldsa65_signature(sig, st, VSL_ST, vsl_start, 12, sk);
    vsl_secret_free(sk, VSL_DSA87_SK);
    return bad ? -1 : 0;
}
static int vsl_signed(const VslKey *k, const uint8_t st[VSL_ST], const uint8_t *sig) {      /* 1: right */
    return !(k->strong ? vsl_mldsa87_verify(sig, st, VSL_ST, vsl_start, 12, k->dsa) : vsl_mldsa65_verify(sig, st, VSL_ST, vsl_start, 12, k->dsa));
}

/* ---- a password slot (6.2): 40 bytes that say how, then what is wrapped with 16 bytes of tag */
static int vsl_argon(const VslKey *k, const uint8_t h[VSL_PW_HEAD], uint8_t out[32]) {      /* ARGON2_OK, or its error */
    argon2_context c;
    memset(&c, 0, sizeof c);
    c.out = out; c.outlen = 32;
    c.pwd = (uint8_t *)(uintptr_t)k->pw; c.pwdlen = k->pwn;
    c.salt = (uint8_t *)(uintptr_t)(h + 24); c.saltlen = 16;
    c.m_cost = v5f_r32(h + 8); c.t_cost = v5f_r32(h + 12); c.lanes = c.threads = v5f_r32(h + 16);
    c.version = h[3]; c.flags = ARGON2_DEFAULT_FLAGS;
    int rc = vsl_argon2_ctx(&c, h[2] == 1 ? Argon2_d : Argon2_id);
    if (rc == ARGON2_THREAD_FAIL) { c.threads = 1; rc = vsl_argon2_ctx(&c, h[2] == 1 ? Argon2_d : Argon2_id); }
    return rc;
}
static int vsl_pw_close(const VslKey *k, int argon_d, const uint8_t *in, size_t n, WJBuf *out, uint32_t *kib, char *err, size_t errlen) {
    uint8_t h[VSL_PW_HEAD] = {1, 0, (uint8_t)(argon_d ? 1 : 2), 0x13}, kek[32], w[VSL_SEEDS + 16];
    uint32_t m = v9_avail_mem() < 512ull << 20 ? 64u << 10 : 256u << 10;
    if (n > VSL_SEEDS || v9_random_bytes(h + 24, 16)) return vu_fail(err, errlen, VU_E_OTHER, "the system gives no random numbers");
    wn(h + 12, 3, 4); wn(h + 16, 4, 4);
    int rc;
    for (;; m = 64u << 10) {
        wn(h + 8, m, 4);
        rc = vsl_argon(k, h, kek);
        if (rc != ARGON2_MEMORY_ALLOCATION_ERROR || m == 64u << 10) break;
    }
    if (rc != ARGON2_OK || vsl_wrap(1, kek, h, sizeof h, in, n, w)) rc = vu_fail(err, errlen, VU_E_OTHER, "the password cannot be worked into a key: %s", rc == ARGON2_MEMORY_ALLOCATION_ERROR ? "not enough memory" : "Argon2 or the cipher failed");
    else { wjb_put(out, h, sizeof h); wjb_put(out, w, n + 16); if (kib) *kib = m; rc = VU_OK; }
    OPENSSL_cleanse(kek, sizeof kek);
    return rc;
}
/* the numbers come from the file: compared with limits before any memory is taken. VU_E_PERM: another password, or the slot was changed: nobody can tell which */
static int vsl_pw_open(const VslKey *k, const uint8_t *h, size_t n, uint64_t most, uint8_t *out, char *err, size_t errlen) {
    const uint64_t m = v5f_r32(h + 8), t = v5f_r32(h + 12), l = v5f_r32(h + 16), top = most ? most : 1u << 20;
    uint8_t kek[32];
    if (v5f_r16(h) != 1 || (h[2] != 1 && h[2] != 2) || h[3] != 0x13 || v5f_r32(h + 4) || v5f_r32(h + 20) || !t || !l || m < 8 * l) return vu_fail(err, errlen, VU_E_CORRUPT, "seal: a password slot that makes no sense");
    if (m > top || t > 10 || l > 16 || m * t > 4 * top)
        return vu_fail(err, errlen, VU_E_LIMIT, "seal: its password asks for %llu MiB of memory, %llu passes and %llu lanes; allowed are %llu MiB, 10 and 16 (--argon-max)", VU_U(m >> 10), VU_U(t), VU_U(l), VU_U(top >> 10));
    const int a = vsl_argon(k, h, kek);
    if (a != ARGON2_OK) return vu_fail(err, errlen, a == ARGON2_MEMORY_ALLOCATION_ERROR ? VU_E_LIMIT : VU_E_OTHER, "seal: the password cannot be tried: %s", a == ARGON2_MEMORY_ALLOCATION_ERROR ? "not enough memory" : "Argon2 failed");
    const int bad = vsl_wrap(0, kek, h, VSL_PW_HEAD, h + VSL_PW_HEAD, n, out);
    OPENSSL_cleanse(kek, sizeof kek);
    return bad ? vu_fail(err, errlen, VU_E_PERM, "seal: the password does not fit, or its slot was changed") : VU_OK;
}

/* ---- key files */
static void vsl_line_put(WJBuf *b, const char *name, const uint8_t *p, size_t n) {
    const size_t room = (n + 2) / 3 * 4 + 1;
    unsigned char *t = (unsigned char *)edit_xcalloc(room);
    const int l = EVP_EncodeBlock(t, p, (int)n);
    wjb_put(b, name, strlen(name)); wjb_put(b, ": ", 2); wjb_put(b, t, (uint64_t)l); wjb_put(b, "\n", 1);
    OPENSSL_cleanse(t, room);
    free(t);
}
/* the next line has to be "name: value". -> where the value is, *n its length; NULL: it is another line */
static const char *vsl_line(const char **at, const char *end, const char *name, size_t *n) {
    const size_t l = strlen(name);
    const char *p = *at, *e = p < end ? (const char *)memchr(p, '\n', (size_t)(end - p)) : NULL;
    if (!e || (size_t)(e - p) < l + 2 || memcmp(p, name, l) || memcmp(p + l, ": ", 2)) return NULL;
    *at = e + 1;
    *n = (size_t)(e - p) - l - 2;
    return p + l + 2;
}
/* -> how many bytes, -1: no base64, or more than cap */
static int64_t vsl_unbase(const char *s, size_t n, uint8_t *out, size_t cap) {
    if (!n || n % 4 || n > 8192) return -1;
    for (size_t k = 0; k < n; k++) {
        const char c = s[k];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '/' || (c == '=' && k + 2 >= n))) return -1;
    }
    const size_t cut = (size_t)(s[n - 1] == '=') + (s[n - 1] == '=' && s[n - 2] == '='), have = n / 4 * 3 - cut;
    if (have > cap || (s[n - 2] == '=' && s[n - 1] != '=')) return -1;
    unsigned char t[8192 / 4 * 3 + 4];
    const int l = EVP_DecodeBlock(t, (const unsigned char *)s, (int)n);
    if (l == (int)(n / 4 * 3)) memcpy(out, t, have);
    OPENSSL_cleanse(t, sizeof t);
    return l == (int)(n / 4 * 3) ? (int64_t)have : -1;
}
int vsl_key_is(const char *path) {
    uint8_t t[11];
    int fd = path ? v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY) : -1, yes = 0;
    if (fd < 0) return 0;
    yes = read_full(fd, t, sizeof t, 0) == (int64_t)sizeof t && !memcmp(t, "vcol-key 1\n", sizeof t);
    v9_close_fd(fd);
    return yes;
}
static VslKey *vsl_key_new(int kind) { VslKey *k = (VslKey *)vsl_secret(sizeof *k); if (k) k->kind = kind; return k; }
void vsl_key_free(VslKey *k) { vsl_secret_free(k, sizeof *k); }
int vsl_key_private(const VslKey *k) { return k && k->kind != VSL_PUBLIC; }
int vsl_key_password(VslKey **k, const char *password, char *err, size_t errlen) {
    VU_ERR;
    if (!k) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    *k = NULL;
    const size_t n = password ? strlen(password) : 0;
    if (!n || n > VSL_PW_MOST) return vu_fail(err, errlen, VU_E_ARG, "a password has 1 to %d bytes", VSL_PW_MOST);
    VslKey *q = vsl_key_new(VSL_PASSWORD);
    if (!q) return vu_fail(err, errlen, VU_E_OTHER, "out of memory");
    memcpy(q->pw, password, n); q->pwn = (uint32_t)n;
    *k = q;
    return VU_OK;
}
int vsl_key_read(VslKey **out, const char *path, const char *password, char *err, size_t errlen) {
    VU_ERR;
    if (!out || !path) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    *out = NULL;
    uint64_t len = 0;
    uint8_t *b = sf_load(path, 32768, &len, err, errlen);
    if (!b) return vu_classify(0, err);
    VslKey *k = NULL, *pw = NULL;
    const char *at = (const char *)b, *end = at + len, *v;
    size_t n = 0;
    int rc = VU_E_CORRUPT;
    if (len < 11 || memcmp(b, "vcol-key 1\n", 11)) { rc = vu_fail(err, errlen, VU_E_ARG, "%s: this is no key that can seal (vcol keygen NAME --pq makes a pair; keys for Ed25519 only sign)", path); goto out; }
    at += 11;
    if (!(k = vsl_key_new(VSL_PUBLIC))) { rc = vu_fail(err, errlen, VU_E_OTHER, "out of memory"); goto out; }
    if (!(v = vsl_line(&at, end, "sign", &n))) goto bad;
    k->strong = n == strlen(vsl_dsa_name(1)) && !memcmp(v, vsl_dsa_name(1), n);
    if (n != strlen(vsl_dsa_name(k->strong)) || memcmp(v, vsl_dsa_name(k->strong), n)) goto bad;
    if (!(v = vsl_line(&at, end, "kem", &n)) || n != strlen(vsl_kem_name(k->strong)) || memcmp(v, vsl_kem_name(k->strong), n)) goto bad;
    if ((v = vsl_line(&at, end, "seeds", &n))) {
        uint8_t t[VSL_PW_HEAD + VSL_SEEDS + 16];
        const int64_t have = vsl_unbase(v, n, t, sizeof t);
        rc = VU_OK;
        k->kind = VSL_PRIVATE;
        if (have == VSL_SEEDS) memcpy(k->seeds, t, VSL_SEEDS);
        else if (have != (int64_t)sizeof t) rc = VU_E_CORRUPT;
        else if (!password) rc = vu_fail(err, errlen, VU_E_PERM, "%s: this key has a password", path);
        else if (!(rc = vsl_key_password(&pw, password, err, errlen)) && (rc = vsl_pw_open(pw, t, VSL_SEEDS, 0, k->seeds, err, errlen)) == VU_E_PERM) vu_fail(err, errlen, VU_E_PERM, "%s: another password", path);
        OPENSSL_cleanse(t, sizeof t);
        if (rc == VU_E_CORRUPT) goto bad;
        if (rc) goto out;
        if (vsl_expand(k)) { rc = vu_fail(err, errlen, VU_E_OTHER, "%s: the key cannot be worked out", path); goto out; }
    } else {
        if (!(v = vsl_line(&at, end, "sign-key", &n)) || vsl_unbase(v, n, k->dsa, sizeof k->dsa) != (int64_t)vsl_dsa_pk(k->strong)) goto bad;
        if (!(v = vsl_line(&at, end, "kem-key", &n)) || vsl_unbase(v, n, k->kem, sizeof k->kem) != (int64_t)vsl_kem_pk(k->strong)) goto bad;
        if (k->strong ? vsl_mlkem1024_check_pk(k->kem) : vsl_mlkem768_check_pk(k->kem)) goto bad;
        vsl_fingerprint(k);
    }
    if (!(v = vsl_line(&at, end, "fingerprint", &n)) || n != 64 || memcmp(v, k->hex, 64) || at != end) goto bad;      /* also when a line of another key was put in */
    *out = k; k = NULL;
    rc = VU_OK;
    goto out;
bad:
    rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: a damaged key file", path);
out:
    vsl_key_free(pw); vsl_key_free(k);
    OPENSSL_cleanse(b, (size_t)len);
    free(b);
    return rc;
}
static int vsl_key_write(const char *path, int mode, const WJBuf *b, char *err, size_t errlen) {      /* never over a file that exists */
    int fd = v9_open(path, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, mode), rc = VU_OK;
    if (fd < 0) return VU_SYS(path);
    if (wall(fd, b->p, b->n, 0) || v9_fsync(fd)) rc = VU_SYS(path);
    if (v9_close_fd(fd) && !rc) rc = VU_SYS(path);
    if (rc) v9_unlink(path);
    return rc;
}
int vsl_keygen(const char *priv, const char *pub, const char *password, int strong, char fp[65], char *err, size_t errlen) {
    VU_ERR;
    if (!priv || !pub) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    strong = strong != 0;
    VslKey *k = vsl_key_new(VSL_PRIVATE), *pw = NULL;
    WJBuf a = {NULL, 0, 0}, b = {NULL, 0, 0}, w = {NULL, 0, 0};
    char head[96];
    int rc = VU_OK;
    if (!k) return vu_fail(err, errlen, VU_E_OTHER, "out of memory");
    k->strong = strong;
    if (v9_random_bytes(k->seeds, sizeof k->seeds) || vsl_expand(k)) { rc = vu_fail(err, errlen, VU_E_OTHER, "no keys can be made: no random numbers or no memory"); goto out; }
    const int n = snprintf(head, sizeof head, "vcol-key 1\nsign: %s\nkem: %s\n", vsl_dsa_name(strong), vsl_kem_name(strong));
    wjb_put(&a, head, (uint64_t)n); wjb_put(&b, head, (uint64_t)n);
    if (password) {
        if ((rc = vsl_key_password(&pw, password, err, errlen)) || (rc = vsl_pw_close(pw, 0, k->seeds, sizeof k->seeds, &w, NULL, err, errlen))) goto out;
        vsl_line_put(&a, "seeds", w.p, (size_t)w.n);
    } else vsl_line_put(&a, "seeds", k->seeds, sizeof k->seeds);
    vsl_line_put(&b, "sign-key", k->dsa, vsl_dsa_pk(strong)); vsl_line_put(&b, "kem-key", k->kem, vsl_kem_pk(strong));
    for (int q = 0; q < 2; q++) { WJBuf *t = q ? &b : &a; wjb_put(t, "fingerprint: ", 13); wjb_put(t, k->hex, 64); wjb_put(t, "\n", 1); }
    if ((rc = vsl_key_write(priv, 0600, &a, err, errlen))) goto out;
    if ((rc = vsl_key_write(pub, 0644, &b, err, errlen))) { v9_unlink(priv); goto out; }      /* it was made here, a moment ago */
    if (fp) memcpy(fp, k->hex, 65);
out:
    if (a.p) OPENSSL_cleanse(a.p, (size_t)a.n);
    free(a.p); free(b.p); free(w.p);
    vsl_key_free(pw); vsl_key_free(k);
    return rc;
}

/* ================================================================ 3. slots: the secret S for each one who may have it (6.2, 6.3) */

static int vsl_kem_key(const uint8_t shared[32], const uint8_t *ct, size_t n, const uint8_t fp[32], uint8_t kek[32]) {
    uint8_t salt[32], info[48];
    v9_sha256(ct, n, salt);
    memcpy(info, "vcol-seal-v1 kem", 16); memcpy(info + 16, fp, 32);
    return vsl_hkdf(salt, 32, shared, info, sizeof info, kek);
}
void vsl_wipe(void *p, size_t n) { OPENSSL_cleanse(p, n); }
size_t vsl_key_kem(const VslKey *k, const uint8_t **pk) { *pk = k->kem; return k->kind == VSL_PASSWORD ? 0 : vsl_kem_pk(k->strong); }
static int vsl_give_key(const uint8_t shared[32], const uint8_t *ct, size_t nct, const uint8_t *pk, size_t npk, uint8_t kek[32]) {
    uint8_t salt[32], info[54]; v9_sha256(ct, nct, salt); memcpy(info, "vcol-given-secret-v1", 20); info[20] = info[21] = 0; v9_sha256(pk, npk, info + 22);
    return vsl_hkdf(salt, 32, shared, info, sizeof info, kek);
}
int vsl_give(const uint8_t *pk, size_t npk, const char *what, const uint8_t secret[32], WJBuf *out) {
    const int strong = npk == VSL_KEM1024_PK; const size_t cn = vsl_kem_ct(strong); uint8_t b[VSL_KEM1024_CT + 48], ss[32], kek[32]; if (npk != vsl_kem_pk(strong)) return -1;
    const int bad = (strong ? vsl_mlkem1024_enc(b, ss, pk) : vsl_mlkem768_enc(b, ss, pk)) || vsl_give_key(ss, b, cn, pk, npk, kek) || vsl_wrap(1, kek, (const uint8_t *)what, strlen(what), secret, 32, b + cn);
    OPENSSL_cleanse(ss, sizeof ss); OPENSSL_cleanse(kek, sizeof kek); if (!bad) wjb_put(out, b, cn + 48);
    return bad ? -1 : 0;
}
int vsl_given(const VslKey *k, const char *what, const uint8_t *p, size_t n, uint8_t secret[32]) {
    const size_t cn = vsl_kem_ct(k->strong); if (k->kind != VSL_PRIVATE || n != cn + 48) return -1;
    uint8_t pk[VSL_KEM1024_PK], ss[32], kek[32], *sk = (uint8_t *)vsl_secret(VSL_KEM1024_SK); const uint8_t *seed = k->seeds + VSL_DSA_SEED; if (!sk) return -1;
    int bad = k->strong ? vsl_mlkem1024_keypair_derand(pk, sk, seed) || vsl_mlkem1024_dec(ss, p, sk) : vsl_mlkem768_keypair_derand(pk, sk, seed) || vsl_mlkem768_dec(ss, p, sk);
    bad = bad || vsl_give_key(ss, p, cn, k->kem, vsl_kem_pk(k->strong), kek) || vsl_wrap(0, kek, (const uint8_t *)what, strlen(what), p + cn, 32, secret);
    vsl_secret_free(sk, VSL_KEM1024_SK); OPENSSL_cleanse(ss, sizeof ss); OPENSSL_cleanse(kek, sizeof kek);
    return bad ? -1 : 0;
}
/* 12 random bytes, the text with zeros up to a multiple of 64, 16 bytes of proof */
int vsl_text_shut(const uint8_t secret[32], const char *what, const char *text, WJBuf *out) {
    const size_t n = strlen(text), m = (n / 64 + 1) * 64; uint8_t *b = (uint8_t *)edit_xcalloc(m + 28), *t = (uint8_t *)edit_xcalloc(m); memcpy(t, text, n);
    const int bad = v9_random_bytes(b, 12) || vsl_aead(1, secret, b, (const uint8_t *)what, strlen(what), t, m, b + 12, b + 12 + m); if (!bad) wjb_put(out, b, m + 28);
    OPENSSL_cleanse(t, m); free(t); free(b);
    return bad ? -1 : 0;
}
char *vsl_text_open(const uint8_t secret[32], const char *what, const uint8_t *p, size_t n) {
    if (n < 92 || (n - 28) % 64) return NULL;
    const size_t m = n - 28; uint8_t tag[16]; char *t = (char *)edit_xcalloc(m + 1); memcpy(tag, p + 12 + m, 16);
    if (!vsl_aead(0, secret, p, (const uint8_t *)what, strlen(what), p + 12, m, (uint8_t *)t, tag)) return t;
    free(t); return NULL;
}
static int vsl_slots_make(const VslSeal *o, const uint8_t S[32], WJBuf *out, uint32_t *n, uint32_t *kib, char *err, size_t errlen) {
    int rc = VU_OK;
    for (uint32_t q = 0; q < o->nkeys && !rc; q++) if (o->keys[q]->kind == VSL_PASSWORD) { rc = vsl_pw_close(o->keys[q], o->argon_d, S, 32, out, kib, err, errlen); ++*n; }
    for (uint32_t q = 0; q < o->nto && !rc; q++, ++*n) {
        const VslKey *k = o->to[q];
        const size_t cn = vsl_kem_ct(k->strong);
        uint8_t h[40] = {(uint8_t)(k->strong ? 3 : 2)}, ct[VSL_KEM1024_CT], ss[32], kek[32], w[VSL_WRAP];
        memcpy(h + 8, k->fp, 32);
        if ((k->strong ? vsl_mlkem1024_enc(ct, ss, k->kem) : vsl_mlkem768_enc(ct, ss, k->kem)) || vsl_kem_key(ss, ct, cn, k->fp, kek) || vsl_wrap(1, kek, h, sizeof h, S, 32, w))
            rc = vu_fail(err, errlen, VU_E_OTHER, "nothing can be encrypted for %s", k->hex);
        else { wjb_put(out, h, sizeof h); wjb_put(out, ct, cn); wjb_put(out, w, sizeof w); }
        OPENSSL_cleanse(ss, sizeof ss); OPENSSL_cleanse(kek, sizeof kek);
    }
    return rc;
}
/* length of the slot at p, 0: none that is known */
static size_t vsl_slot(const uint8_t *p, uint64_t left) {
    const unsigned kind = left >= 8 ? v5f_r16(p) : 0;
    const size_t n = kind == 1 ? VSL_PW_SLOT : kind == 2 ? 40 + VSL_KEM768_CT + VSL_WRAP : kind == 3 ? 40 + VSL_KEM1024_CT + VSL_WRAP : 0;
    return n <= left ? n : 0;
}
static int vsl_slots_ok(const uint8_t *p, uint64_t n, unsigned count, int *kem, uint32_t *kib) {      /* 1: the form is right */
    unsigned pw = 0;
    *kem = 0; *kib = 0;
    for (unsigned q = 0; q < count; q++) {
        const size_t l = vsl_slot(p, n);
        if (!l) return 0;
        if (v5f_r16(p) == 1) { if (!pw++) *kib = v5f_r32(p + 8); } else { *kem = 1; if (v5f_r16(p + 2) || v5f_r32(p + 4)) return 0; }
        p += l; n -= l;
    }
    return !n && pw <= 4;
}
/* S by the first key that opens a slot. *by: that key. VU_E_PERM: none does */
static int vsl_slots_open(const uint8_t *slots, uint64_t n, unsigned count, const VslKey *const *keys, uint32_t nkeys, uint64_t argon, uint8_t S[32], const VslKey **by, char *err, size_t errlen) {
    int any = 0;
    for (uint32_t q = 0; q < nkeys; q++) {
        const VslKey *k = keys[q];
        const uint8_t *p = slots;
        uint64_t left = n;
        if (k->kind == VSL_PUBLIC) continue;
        for (unsigned j = 0; j < count; j++) {
            const size_t l = vsl_slot(p, left);
            if (k->kind == VSL_PASSWORD && v5f_r16(p) == 1) {
                const int rc = vsl_pw_open(k, p, 32, argon, S, err, errlen);
                if (!rc) { *by = k; return VU_OK; }
                if (rc != VU_E_PERM) return rc;
                any = 1;
            } else if (k->kind == VSL_PRIVATE && v5f_r16(p) == (k->strong ? 3 : 2) && !memcmp(p + 8, k->fp, 32)) {
                const size_t cn = vsl_kem_ct(k->strong);
                uint8_t pk[VSL_KEM1024_PK], ss[32], kek[32], *sk = (uint8_t *)vsl_secret(VSL_KEM1024_SK);
                if (!sk) return vu_fail(err, errlen, VU_E_OTHER, "out of memory");
                const uint8_t *seed = k->seeds + VSL_DSA_SEED;
                int bad = k->strong ? vsl_mlkem1024_keypair_derand(pk, sk, seed) || vsl_mlkem1024_dec(ss, p + 40, sk) : vsl_mlkem768_keypair_derand(pk, sk, seed) || vsl_mlkem768_dec(ss, p + 40, sk);
                bad = bad || vsl_kem_key(ss, p + 40, cn, k->fp, kek) || vsl_wrap(0, kek, p, 40, p + 40 + cn, 32, S);
                vsl_secret_free(sk, VSL_KEM1024_SK);
                OPENSSL_cleanse(ss, sizeof ss); OPENSSL_cleanse(kek, sizeof kek);
                if (bad) return vu_fail(err, errlen, VU_E_CORRUPT, "seal: the slot of %s was changed", k->hex);
                *by = k;
                return VU_OK;
            }
            p += l; left -= l;
        }
    }
    return vu_fail(err, errlen, VU_E_PERM, any ? "seal: the password does not fit, or its slot was changed" : "seal: none of the keys opens it");
}

/* ================================================================ 6a. .vcolx, version 2: reading (13) */

typedef struct {
    int fd, cipher; uint8_t *head; uint32_t L, slotn; unsigned nslots;
    uint8_t salt[32], S[32], more[32];
    EVP_CIPHER_CTX *c; uint64_t key;                                  /* which key c has, UINT64_MAX: none */
    uint64_t frames, size, now; uint8_t *in, *plain; uint32_t have;
    const VslKey *by;                                                 /* the key that opened it */
} VslX;
static int vsl_x_key(EVP_CIPHER_CTX *c, int enc, int cipher, const uint8_t S[32], const uint8_t salt[32], uint64_t j) {
    uint8_t info[26], key[32];
    memcpy(info, "vcol-seal-v2 data", 17); info[17] = (uint8_t)cipher; memcpy(info + 18, &j, 8);
    const int ok = !vsl_hkdf(salt, 32, S, info, sizeof info, key) && EVP_CipherInit_ex(c, cipher == VSL_AES ? EVP_aes_256_gcm() : EVP_chacha20_poly1305(), NULL, key, NULL, enc) == 1;
    OPENSSL_cleanse(key, sizeof key);
    return ok ? 0 : -1;
}
/* frame k. enc: n bytes -> n + 16, else back. The frame number counts through the whole file and the salt is new for every file, so no nonce comes twice under one key */
static int vsl_x_frame(EVP_CIPHER_CTX *c, int enc, const uint8_t more[32], uint64_t k, int last, const uint8_t *in, uint32_t n, uint8_t *out) {
    uint8_t nonce[12] = {0};
    int l, e;
    memcpy(nonce, &k, 8); nonce[8] = last != 0;
    int ok = EVP_CipherInit_ex(c, NULL, NULL, NULL, nonce, enc) == 1 && EVP_CipherUpdate(c, NULL, &l, more, 32) == 1;
    if (ok && !enc) ok = EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_TAG, SEAL_TAG, (void *)(uintptr_t)(in + n)) == 1;
    ok = ok && EVP_CipherUpdate(c, out, &l, in, (int)n) == 1 && EVP_CipherFinal_ex(c, out + l, &e) == 1;
    if (ok && enc) ok = EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_GET_TAG, SEAL_TAG, out + n) == 1;
    if (!ok && !enc) OPENSSL_cleanse(out, n);
    return ok ? 0 : -1;
}
static void vsl_x_close(VslX *x) {
    if (!x) return;
    if (x->fd >= 0) v9_close_fd(x->fd);
    EVP_CIPHER_CTX_free(x->c);
    if (x->plain) OPENSSL_cleanse(x->plain, SEAL_FRAME);
    free(x->in); free(x->plain); free(x->head);
    vsl_secret_free(x, sizeof *x);
}
static int vsl_x_load(VslX *x, uint64_t k) {
    if (x->have && x->now == k) return 0;
    x->have = 0;
    const uint64_t want = k + 1 < x->frames ? SEAL_FRAME : x->size - k * SEAL_FRAME;
    if (x->key != k / VSL_FRAMES_KEY) { if (vsl_x_key(x->c, 0, x->cipher, x->S, x->salt, k / VSL_FRAMES_KEY)) return -1; x->key = k / VSL_FRAMES_KEY; }
    if (read_full(x->fd, x->in, want + SEAL_TAG, VSL_X_AT + x->L + k * (SEAL_FRAME + SEAL_TAG)) != (int64_t)(want + SEAL_TAG) || vsl_x_frame(x->c, 0, x->more, k, k + 1 == x->frames, x->in, (uint32_t)want, x->plain)) return -1;
    x->now = k; x->have = (uint32_t)want;
    return 0;
}
static int64_t vsl_x_pread(VslX *x, uint8_t *out, uint64_t n, uint64_t off) {      /* may give fewer bytes than asked for */
    if (off >= x->size) return 0;
    if (vsl_x_load(x, off / SEAL_FRAME)) return -1;
    const uint64_t skip = off % SEAL_FRAME;
    if (n > x->have - skip) n = x->have - skip;
    memcpy(out, x->plain + skip, (size_t)n);
    return (int64_t)n;
}
/* what every frame is bound to: the prefix and the head as they stand */
static void vsl_x_more(const uint8_t prefix[VSL_X_AT], const uint8_t *head, uint32_t L, uint8_t out[32]) {
    Sha s;
    sha_init_big(&s);
    sha_update(&s, prefix, VSL_X_AT); sha_update(&s, head, L);
    sha_final(&s, out);
}
/* 0: no encrypted file, else its version */
static int vsl_x_is(const char *path) {
    uint8_t t[VSL_X_AT + 10];
    int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY), v = 0;
    if (fd < 0) return 0;
    if (read_full(fd, t, sizeof t, 0) == (int64_t)sizeof t) v = seal_version(t, sizeof t);
    v9_close_fd(fd);
    return v;
}
/* only the head, or with keys everything up to the last frame, which proves the length */
static int vsl_x_open(const char *path, int head_only, const VslOpen *o, VslX **out, char *err, size_t errlen) {
    VslX *x = (VslX *)vsl_secret(sizeof *x);
    V9Stat st;
    uint8_t first[VSL_X_AT + VSL_X_HEAD], check[32];
    const uint8_t *h = first + VSL_X_AT;                              /* before it the prefix of every Vcol file */
    int rc = VU_OK, kem;
    uint32_t kib;
    if (!x) return vu_fail(err, errlen, VU_E_OTHER, "out of memory");
    x->key = UINT64_MAX;
    x->fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (x->fd < 0 || v9_fstat(x->fd, &st)) { rc = VU_SYS(path); goto bad; }
    const uint64_t raw = (uint64_t)st.st_size, full = SEAL_FRAME + SEAL_TAG;
    if (!V9_ISREG(st.st_mode) || read_full(x->fd, first, sizeof first, 0) != (int64_t)sizeof first || seal_version(first, sizeof first) != 2) { rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: no encrypted Vcol file of version 2", path); goto bad; }
    x->cipher = h[10]; x->L = v5f_r32(h + 12); x->nslots = v5f_r32(h + 80);
    if (x->cipher != VSL_CHACHA && x->cipher != VSL_AES) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: encrypted with a cipher that this version does not know", path); goto bad; }
    if (h[11] != 16 || x->L % 8 || x->L <= VSL_X_HEAD || x->L > VSL_X_MOST || !x->nslots || x->nslots > 8 || v5f_r32(h + 84) || raw <= VSL_X_AT + x->L + SEAL_TAG || (raw - VSL_X_AT - x->L - 1) % full < SEAL_TAG || hdr_size_wrong(first, raw)) goto torn;
    x->slotn = x->L - VSL_X_HEAD;
    x->head = (uint8_t *)edit_xcalloc(x->L);
    if (read_full(x->fd, x->head, x->L, VSL_X_AT) != (int64_t)x->L || memcmp(x->head, h, VSL_X_HEAD)) goto torn;
    if (!vsl_slots_ok(x->head + VSL_X_HEAD, x->slotn, x->nslots, &kem, &kib)) goto torn;
    const uint64_t body = raw - VSL_X_AT - x->L;
    x->frames = (body + full - 1) / full; x->size = body - SEAL_TAG * x->frames;
    memcpy(x->salt, h + 16, 32);
    vsl_x_more(first, x->head, x->L, x->more);
    if (head_only) { *out = x; return VU_OK; }
    rc = VU_E_PERM;
    if (o->nown) rc = vsl_slots_open(x->head + VSL_X_HEAD, x->slotn, x->nslots, o->own, o->nown, o->argon_max_kib, x->S, &x->by, err, errlen);
    if (rc == VU_E_PERM) rc = vsl_slots_open(x->head + VSL_X_HEAD, x->slotn, x->nslots, o->keys, o->nkeys, o->argon_max_kib, x->S, &x->by, err, errlen);
    if (rc) goto bad;
    x->in = (uint8_t *)edit_xmalloc(SEAL_FRAME + SEAL_TAG); x->plain = (uint8_t *)edit_xmalloc(SEAL_FRAME);
    if (seal_key(x->S, x->salt, "vcol-seal-v1 check", check) || CRYPTO_memcmp(check, h + 48, 32)) goto torn;
    if (!(x->c = EVP_CIPHER_CTX_new()) || vsl_x_load(x, x->frames - 1)) goto torn;
    *out = x;
    return VU_OK;
torn:
    rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: encryption: it was changed or cut off", path);
bad:
    vsl_x_close(x);
    return rc;
}

/* ================================================================ 4. the content and its index (4) */

/* where bytes come from: a file, mapped when that works, or what is in a .vcolx */
typedef struct { int fd; const uint8_t *map; VslX *x; uint64_t size; } VslSrc;
static void vsl_src_close(VslSrc *s) {
    if (s->map) v9_munmap((void *)(uintptr_t)s->map, (size_t)s->size);
    if (s->fd >= 0) v9_close_fd(s->fd);
    s->map = NULL; s->fd = -1;
}
static int vsl_src_open(VslSrc *s, const char *path, char *err, size_t errlen) {
    V9Stat st;
    memset(s, 0, sizeof *s);
    s->fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (s->fd < 0) return VU_SYS(path);
    if (v9_fstat(s->fd, &st)) { const int rc = VU_SYS(path); vsl_src_close(s); return rc; }
    if (!V9_ISREG(st.st_mode)) { vsl_src_close(s); return vu_fail(err, errlen, VU_E_ARG, "%s: not a file", path); }
    s->size = (uint64_t)st.st_size;
#ifndef __SANITIZE_ADDRESS__                                          /* as in v5_open */
    if (s->size && s->size <= SIZE_MAX && !v9_get_no_mmap()) s->map = (const uint8_t *)v9_mmap_ro(s->fd, 0, (size_t)s->size);
#endif
    return VU_OK;
}
static int vsl_read(const VslSrc *s, uint64_t off, uint64_t n, uint8_t *out) {      /* all of it, or -1. Never from the mapping: what is hashed and then used has to be a copy */
    if (off > s->size || n > s->size - off) return -1;
    if (!s->x && s->fd < 0) { if (!s->map) return -1; memcpy(out, s->map + off, (size_t)n); return 0; }      /* an image in memory (vsl_shut): nobody else can change it */
    if (!s->x) return read_full(s->fd, out, n, off) == (int64_t)n ? 0 : -1;
    while (n) {
        const int64_t k = vsl_x_pread(s->x, out, n, off);
        if (k <= 0) return -1;
        out += k; off += (uint64_t)k; n -= (uint64_t)k;
    }
    return 0;
}
/* what a seal does not cover in the first bytes: their digest (made of the rest), the size, the places of repair bytes, and a salt */
static void vsl_blank(uint8_t *h, uint64_t n) { if (n >= VCOL_HDR_FIRST && vcol_hdr_prefix_ok(h)) hdr_blank(h, 1); }
/* as the first bytes of a file of `size` bytes without repair bytes and without a seal. Of a lookup file they stay as they are */
static void vsl_bare(uint8_t *h, uint64_t n, uint64_t size) { if (n >= VCOL_HDR_FIRST && vcol_hdr_prefix_ok(h) && !hdr_grows(h)) hdr_size_put(h, size); }

typedef struct { uint64_t end, last; int kind; uint8_t tail[72], sig[32]; } VslWhat;      /* end: of the content, last: without SIG5 */
/* kind: 0, or what a proven statement says of a content whose end is encrypted */
static int vsl_what(const VslSrc *s, uint64_t end, int kind, VslWhat *w, char *err, size_t errlen) {
    const uint64_t n = end < SIG5_MOST ? end : SIG5_MOST;
    memset(w, 0, sizeof *w);
    w->end = w->last = end;
    if (end % 8 || end < VSL_LEAST + VSL_FOOT) return vu_fail(err, errlen, VU_E_CORRUPT, "seal: this is no whole Vcol file");
    uint8_t *t = (uint8_t *)edit_xmalloc((size_t)n);
    int rc = VU_OK;
    if (vsl_read(s, end - n, n, t)) rc = vu_fail(err, errlen, VU_E_IO, "seal: the end of the file cannot be read");
    else {
        const int64_t l = sig5_len(t, n);
        if (l < 0 || (l > 0 && end - (uint64_t)l < VSL_LEAST + VSL_FOOT)) rc = vu_fail(err, errlen, VU_E_CORRUPT, "seal: a damaged signature behind the content");
        else if (l) { v9_sha256(t + n - (uint64_t)l, (uint64_t)l, w->sig); w->last = end - (uint64_t)l; }
    }
    free(t);
    if (rc) return rc;
    if (vsl_read(s, w->last - 72, 72, w->tail)) return vu_fail(err, errlen, VU_E_IO, "seal: the end of the file cannot be read");
    if (kind) w->kind = kind;
    else if (!memcmp(w->tail, "VCLF", 4) && !memcmp(w->tail + 64, "FLCVFCLV", 8)) w->kind = VSL_IMAGE;
    else if (w->last == end && !memcmp(w->tail, "VCLT", 4) && !memcmp(w->tail + 64, "TRLCVCLV", 8)) w->kind = v5f_r16(w->tail + 4) == 5 ? VSL_DB : VSL_BOX;
    else return vu_fail(err, errlen, VU_E_CORRUPT, "seal: the content does not end like a Vcol file");
    return VU_OK;
}

/* ---- the index (4.3): the whole content in pieces of 1 MiB, whatever it is, so nothing in it can be forgotten */
typedef struct { uint64_t off, len, more; uint32_t kind; uint8_t h[32]; } VslEnt;
typedef struct { const VslSrc *s; const VslEnt *e; uint8_t *out; int bad; V9Part tell; } VslPieces;
static void vsl_piece_job(uint64_t k, void *ctx) {
    VslPieces *j = (VslPieces *)ctx;
    const VslEnt *e = &j->e[k];
    if (j->s->map && e->off && e->off <= j->s->size && e->len <= j->s->size - e->off) { v9_sha256(j->s->map + e->off, e->len, j->out + 32 * k); v9_part_add(&j->tell, e->len); return; }
    uint8_t *b = (uint8_t *)malloc((size_t)e->len + 1);
    if (!b || vsl_read(j->s, e->off, e->len, b)) v9_atomic_store_i32(&j->bad, 1);
    else { if (!e->off) vsl_blank(b, e->len); v9_sha256(b, e->len, j->out + 32 * k); }
    free(b); v9_part_add(&j->tell, e->len);
}
static int vsl_pieces(const VslSrc *s, const VslEnt *e, uint64_t n, uint8_t *out) {      /* the hashes of n pieces */
    VslPieces j = {.s = s, .e = e, .out = out};
    uint64_t all = 0; for (uint64_t k = 0; k < n; k++) all += e[k].len;
    v9_part_begin(&j.tell, "checking", all);
    w5_map(s->x || n < 2 ? 1 : threads_for(0), n, vsl_piece_job, &j);
    v9_part_end(&j.tell);
    return j.bad ? -1 : 0;
}
static VslEnt *vsl_cover(uint64_t last, uint64_t *n) {                /* entries for a content of `last` bytes, without hashes */
    *n = (last + VSL_PIECE - 1) / VSL_PIECE;
    VslEnt *e = (VslEnt *)edit_xcalloc((size_t)(*n + 1) * sizeof *e);      /* + 1: for the one of HID5 */
    for (uint64_t k = 0; k < *n; k++) { e[k].kind = VSL_K_BYTES; e[k].off = k * VSL_PIECE; e[k].len = k + 1 < *n ? VSL_PIECE : last - e[k].off; }
    return e;
}
static int vsl_covers(const VslEnt *e, uint64_t n, uint64_t last) {   /* 1: these are the entries of a content of `last` bytes */
    uint64_t at = 0;
    for (uint64_t k = 0; k < n; k++) {
        if (e[k].kind != VSL_K_BYTES || e[k].off != at || e[k].more || e[k].len != (last - at < VSL_PIECE ? last - at : VSL_PIECE)) return 0;
        at += e[k].len;
    }
    return at == last && n;
}
static void vsl_page_put(WJBuf *b, const VslEnt *e, uint32_t n) {
    uint8_t h[VSL_PAGE] = {'S', 'P', 'G', '5', 1, 0, (uint8_t)n, 0};
    wjb_put(b, h, sizeof h);
    for (uint32_t k = 0; k < n; k++) {
        uint8_t x[VSL_ENT] = {0};
        wn(x, e[k].off, 8); wn(x + 8, e[k].len, 8); wn(x + 16, e[k].kind, 4); wn(x + 24, e[k].more, 8); memcpy(x + 32, e[k].h, 32);
        wjb_put(b, x, sizeof x);
    }
}
/* lower pages go into area, which will stand at `at` in the file; root is left for the seal block. e is written over */
static void vsl_index_put(WJBuf *area, uint64_t at, VslEnt *e, uint64_t n, WJBuf *root) {
    while (n > VSL_ENTRIES) {
        uint64_t m = 0;
        for (uint64_t k = 0; k < n; k += VSL_ENTRIES, m++) {
            const uint32_t c = n - k < VSL_ENTRIES ? (uint32_t)(n - k) : VSL_ENTRIES;
            const uint64_t from = area->n;
            VslEnt up = {.off = at + from, .kind = VSL_K_PAGE, .more = e[k].kind == VSL_K_PAGE ? e[k].more : e[k].off};
            vsl_page_put(area, e + k, c);
            up.len = area->n - from;
            v9_sha256(area->p + from, up.len, up.h);
            e[m] = up;                                                /* m <= k: this place has been written out */
        }
        n = m;
    }
    vsl_page_put(root, e, (uint32_t)n);
}
static int vsl_page_get(const uint8_t *b, uint64_t n, VslEnt **e, uint64_t *have, uint64_t *cap) {      /* appends its entries. -1: no page */
    if (n < VSL_PAGE + VSL_ENT || memcmp(b, "SPG5\1\0", 6)) return -1;
    const uint32_t c = v5f_r16(b + 6);
    if (!c || c > VSL_ENTRIES || n != VSL_PAGE + VSL_ENT * (uint64_t)c) return -1;
    if (*have + c > *cap) { *cap = (*have + c) * 2; VslEnt *g = (VslEnt *)realloc(*e, (size_t)*cap * sizeof **e); if (!g) return -1; *e = g; }
    for (uint32_t k = 0; k < c; k++) {
        const uint8_t *x = b + VSL_PAGE + VSL_ENT * k;
        VslEnt *q = &(*e)[*have];
        q->off = r64(x); q->len = r64(x + 8); q->kind = v5f_r32(x + 16); q->more = r64(x + 24); memcpy(q->h, x + 32, 32);
        if (v5f_r32(x + 20) || !q->len || (*have && q->off <= q[-1].off)) return -1;
        ++*have;
    }
    return 0;
}

/* ================================================================ 5. the seal block (5) */

typedef struct {
    uint8_t *b; uint64_t n;                                           /* SEL5, NULL: the file has no seal */
    uint64_t end, at, all;                                            /* end of the content; where SEL5 begins; end of the area */
    const uint8_t *st, *attr, *slots, *proofs, *root;
    uint32_t an, sn, pn, rn, kib; unsigned nproofs, nslots; int kem;
} VslSeen;
static void vsl_seen_free(VslSeen *z) { free(z->b); z->b = NULL; }
/* the next proof -> its length with everything, 0: malformed */
static uint64_t vsl_proof(const uint8_t *p, uint64_t left, unsigned *alg, uint32_t *n) {
    if (left < 40) return 0;
    *alg = v5f_r16(p); *n = v5f_r32(p + 4);
    const uint64_t all = 40 + vsl_up8(*n);
    if (v5f_r16(p + 2) || !*n || all > left || !zero(p + 40 + *n, all - 40 - *n)) return 0;
    return (*alg == VSL_P_HMAC && *n != 32) || (*alg == VSL_P_DSA65 && *n != VSL_DSA65_SIG) || (*alg == VSL_P_DSA87 && *n != VSL_DSA87_SIG) ? 0 : all;
}
/* z->b, z->n: statement, lengths and the four parts, without what stands behind them. root: the longest one allowed. 1: the form is right */
static int vsl_parts(VslSeen *z, uint64_t root) {
    const uint8_t *b = z->b;
    if (z->n < VSL_FIXED || memcmp(b, "SEL5\1\0", 6) || memcmp(b + 8, vsl_start, 16)) return 0;
    z->nproofs = b[6]; z->nslots = b[7];
    z->an = v5f_r32(b + 264); z->sn = v5f_r32(b + 268); z->pn = v5f_r32(b + 272); z->rn = v5f_r32(b + 276);
    if (z->an > 4096 || z->sn > 65536 || z->pn > 65536 || z->rn > root || z->nproofs > 8 || z->nslots > 8) return 0;
    if (VSL_FIXED + vsl_up8(z->an) + vsl_up8(z->sn) + vsl_up8(z->pn) + vsl_up8(z->rn) != z->n) return 0;
    z->st = b + 8; z->attr = b + VSL_FIXED; z->slots = z->attr + vsl_up8(z->an); z->proofs = z->slots + vsl_up8(z->sn); z->root = z->proofs + vsl_up8(z->pn);
    if (!sig5_names(z->attr, z->an) || !vsl_slots_ok(z->slots, z->sn, z->nslots, &z->kem, &z->kib)) return 0;
    if (!zero(z->attr + z->an, vsl_up8(z->an) - z->an) || !zero(z->slots + z->sn, vsl_up8(z->sn) - z->sn) || !zero(z->proofs + z->pn, vsl_up8(z->pn) - z->pn) || !zero(z->root + z->rn, vsl_up8(z->rn) - z->rn)) return 0;
    if (z->st[18] || z->st[19] || v5f_r32(z->st + 20)) return 0;
    uint64_t left = z->pn;
    const uint8_t *p = z->proofs;
    for (unsigned k = 0; k < z->nproofs; k++) {
        unsigned alg; uint32_t l;
        const uint64_t q = vsl_proof(p, left, &alg, &l);
        if (!q) return 0;
        p += q; left -= q;
    }
    return !left;
}
/* end: without the repair bytes. Only the form of the block is looked at */
static int vsl_seen(const VslSrc *s, uint64_t end, VslSeen *z, char *err, size_t errlen) {
    uint8_t t[SEAL5_TAIL];
    uint64_t area = 0, n;
    memset(z, 0, sizeof *z);
    z->end = z->all = end;
    if (end < sizeof t || vsl_read(s, end - sizeof t, sizeof t, t) || memcmp(t + 16, "5LES5LES", 8)) return VU_OK;
    if (!(n = seal5_tail(t, end, &area))) goto bad;
    z->b = (uint8_t *)edit_xmalloc((size_t)n); z->n = n - SEAL5_TAIL;
    z->end = end - area; z->at = end - n;
    const uint8_t *b = z->b;
    if (vsl_read(s, z->at, n, z->b) || !seal5_head(b, z->end) || r64(b + n - 24) != area || v5f_r32(b + n - 12) != n || (!SUMS_OFF && v5_crc(0, b, n - 16) != v5f_r32(b + n - 16)) || memcmp(b + n - 8, "5LES5LES", 8)) goto bad;
    if (vsl_parts(z, VSL_PAGE + VSL_ENT * VSL_ENTRIES)) return VU_OK;
bad:
    vsl_seen_free(z);
    return vu_fail(err, errlen, VU_E_CORRUPT, "seal: the seal block is damaged or was changed");
}
static void vsl_say(const VslSeen *z, int level, VslInfo *i) {        /* what the block says, proven or not */
    memset(i, 0, sizeof *i);
    if (!z->b) return;
    i->sealed = 1; i->level = level == 1 && (z->st[17] & VSL_F_HIDDEN) ? 2 : level; i->kind = z->st[16];
    i->number = r64(z->st + 24); i->time = (int64_t)r64(z->st + 32); memcpy(i->id, z->st + 48, 16);
    i->argon_kib = z->kib; i->nproofs = z->nproofs;
    memcpy(i->attributes, z->attr, z->an);
    const uint8_t *p = z->proofs;
    uint64_t left = z->pn;
    for (unsigned k = 0; k < z->nproofs; k++) {
        unsigned alg; uint32_t l;
        const uint64_t q = vsl_proof(p, left, &alg, &l);
        if (alg == VSL_P_HMAC) memcpy(i->fp[k], "password", 9); else hex(p + 8, 32, i->fp[k]);
        p += q; left -= q;
    }
}
static int vsl_mac(const uint8_t S[32], const uint8_t st[VSL_ST], uint8_t out[32]) {
    uint8_t k[32];
    unsigned l = 32;
    const int ok = !vsl_hkdf(st + 48, 16, S, (const uint8_t *)"vcol-seal-v1 mac", 16, k) && HMAC(EVP_sha256(), k, 32, st, VSL_ST, out, &l);
    OPENSSL_cleanse(k, sizeof k);
    return ok ? 0 : -1;
}
/* THE PROOF over the statement: before it nothing else of the file is believed. S: known already (level 3), or NULL. Every proof by one of the keys has to be right, and one has to be there.
 * VU_E_PERM: none of the keys has sealed it; VU_E_CORRUPT: a proof is wrong */
static int vsl_prove(const VslSeen *z, const uint8_t *S, const VslKey *const *keys, uint32_t nkeys, uint64_t argon, VslInfo *i, char *err, size_t errlen) {
    uint8_t own[32], m[32];
    char why[300] = "seal: none of the keys has sealed it";
    int asks = 0, rc = VU_OK;
    const VslKey *by = NULL;
    for (uint32_t q = 0; q < nkeys; q++) asks |= keys[q]->kind == VSL_PASSWORD;
    if (z->kem) S = NULL;                                             /* everybody could have made such a file with the public key: only signatures count */
    else if (!S && asks && z->nslots) {
        rc = vsl_slots_open(z->slots, z->sn, z->nslots, keys, nkeys, argon, own, &by, why, sizeof why);
        if (rc && rc != VU_E_PERM) { vu_fail(err, errlen, rc, "%s", why); goto out; }
        if (!rc) S = own;
        rc = VU_OK;
    }
    const uint8_t *p = z->proofs;
    uint64_t left = z->pn;
    for (unsigned k = 0; k < z->nproofs && !rc; k++) {
        unsigned alg; uint32_t l;
        const uint64_t n = vsl_proof(p, left, &alg, &l);
        const char *who = NULL;
        int good = 0;
        if (alg == VSL_P_HMAC && S && asks) { who = "password"; good = !vsl_mac(S, z->st, m) && !CRYPTO_memcmp(m, p + 40, 32) && !memcmp(p + 8, vsl_none, 32); }
        for (uint32_t q = 0; q < nkeys && !who; q++)
            if (keys[q]->kind != VSL_PASSWORD && alg == (keys[q]->strong ? VSL_P_DSA87 : VSL_P_DSA65) && !memcmp(p + 8, keys[q]->fp, 32)) { who = keys[q]->hex; good = vsl_signed(keys[q], z->st, p + 40); }
        if (who && !good) rc = vu_fail(err, errlen, VU_E_CORRUPT, "seal: the proof of %s is wrong: the seal was changed", who);
        else if (who && !i->proven) { i->proven = 1; snprintf(i->who, sizeof i->who, "%s", who); }
        p += n; left -= n;
    }
    if (rc) i->proven = 0;
    else if (!i->proven) rc = vu_fail(err, errlen, VU_E_PERM, "%s", !z->nproofs ? "seal: there is no proof in it" : why);
out:
    OPENSSL_cleanse(own, sizeof own);
    return rc;
}
/* what the proven statement says about the block itself and about the end of the content */
static const char *vsl_bound_parts(const VslSeen *z) {               /* NULL: names and slots are those that were sealed */
    uint8_t h[32];
    v9_sha256(z->attr, z->an, h); if (memcmp(h, z->st + 192, 32)) return "the names in the seal";
    if (z->sn) v9_sha256(z->slots, z->sn, h); else memset(h, 0, 32);
    return memcmp(h, z->st + 160, 32) ? "a slot" : NULL;
}
static int vsl_bound(const VslSrc *s, const VslSeen *z, VslWhat *w, char *err, size_t errlen) {
    uint8_t h[32];
    if (z->st[17] & ~3 || z->st[16] < VSL_IMAGE || z->st[16] > VSL_DB) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "seal: made by a later version");
    const int rc = vsl_what(s, z->end, z->st[17] & VSL_F_HIDDEN ? z->st[16] : 0, w, err, errlen);
    if (rc) return rc;
    const char *what = vsl_bound_parts(z);
    v9_sha256(z->root, z->rn, h); if (memcmp(h, z->st + 96, 32)) what = "the index";
    if (memcmp(w->sig, z->st + 128, 32)) what = "the signature inside";
    v9_sha256(w->tail, 72, h); if (memcmp(h, z->st + 64, 32) || w->kind != z->st[16]) what = "the end of the content";
    return what ? vu_fail(err, errlen, VU_E_CORRUPT, "seal: %s was changed", what) : VU_OK;
}
static int vsl_index_get(const VslSrc *s, const VslSeen *z, VslEnt **out, uint64_t *n, char *err, size_t errlen) {
    VslEnt *e = NULL;
    uint64_t have = 0, cap = 0;
    int bad = vsl_page_get(z->root, z->rn, &e, &have, &cap);
    for (int level = 1; !bad && e[0].kind == VSL_K_PAGE; level++) {
        VslEnt *e2 = NULL;
        uint64_t h2 = 0, c2 = 0;
        uint8_t page[VSL_PAGE + VSL_ENT * VSL_ENTRIES], d[32];
        bad = level >= VSL_LEVELS;
        for (uint64_t k = 0; k < have && !bad; k++) {
            const uint64_t first = h2;
            bad = e[k].kind != VSL_K_PAGE || e[k].off < z->end || e[k].off >= z->at || e[k].len > z->at - e[k].off || e[k].len > sizeof page || vsl_read(s, e[k].off, e[k].len, page);
            if (!bad) { v9_sha256(page, e[k].len, d); bad = memcmp(d, e[k].h, 32) || vsl_page_get(page, e[k].len, &e2, &h2, &c2); }
            if (!bad) bad = (e2[first].kind == VSL_K_PAGE ? e2[first].more : e2[first].off) != e[k].more;
        }
        free(e);
        e = e2; have = h2; cap = c2;
        bad = bad || !have;
    }
    if (bad) { free(e); return vu_fail(err, errlen, VU_E_CORRUPT, "seal: a page of its index was changed"); }
    *out = e; *n = have;
    return VU_OK;
}

/* ================================================================ 7. known seals (9) */

enum { VSL_TEST, VSL_PUT, VSL_DROP };
static char *vsl_known_file(int make, char *err, size_t errlen) {
    char *d = NULL;
    if (vos_dir(VOS_CONFIG, make, &d, err, errlen)) return NULL;
    char *f = vu_join(d, "/known_seals");
    free(d);
    return f;
}
/* lines: id, number, who, path. TEST: i against what is noted; a higher number is noted, for the proof has been checked by now */
static int vsl_known(const char *path, const VslInfo *i, int what, char *err, size_t errlen) {
    char full[PATH_MAX], id[33] = "", e[300];
    char *file = vsl_known_file(what == VSL_PUT, e, sizeof e);
    V9Stat st;
    if (!file) return what == VSL_TEST ? VU_OK : vu_fail(err, errlen, vu_classify(0, e), "%s", e);
    const int there = !v9_stat(file, &st);
    if (!there && what != VSL_PUT) { free(file); return what == VSL_TEST ? VU_OK : vu_fail(err, errlen, VU_E_NOTFOUND, "%s: no seal of it is known", path); }
    if (!v9_realpath(path, full)) { const int rc = VU_SYS(path); free(file); return rc; }
    if (strchr(full, '\n')) { free(file); return what == VSL_TEST ? VU_OK : vu_fail(err, errlen, VU_E_ARG, "a path with a line break cannot be noted"); }
    W5Lock l = {-1, -1};
    if (what != VSL_TEST && lock_name(file, &l, err, errlen)) { free(file); return vu_classify(0, err); }
    uint64_t len = 0;
    uint8_t *b = there ? sf_load(file, 16u << 20, &len, err, errlen) : NULL;
    WJBuf out = {NULL, 0, 0};
    int rc = there && !b ? vu_classify(0, err) : VU_OK, found = 0, newer = 0;
    if (i) hex(i->id, 16, id);
    for (uint64_t at = 0; b && !rc && at < len;) {
        const char *q = (const char *)b + at, *z = (const char *)memchr(q, '\n', (size_t)(len - at));
        if (!z) break;
        char has[33], who[65];
        unsigned long long no;
        char line[128];
        int used = 0;
        const size_t n = (size_t)(z - q);
        memcpy(line, q, n < 127 ? n : 127); line[n < 127 ? n : 127] = 0;      /* what stands before the path is shorter */
        at += n + 1;
        if (sscanf(line, "%32s %llu %64s %n", has, &no, who, &used) != 3 || !used || n - (size_t)used != strlen(full) || memcmp(q + used, full, strlen(full))) { wjb_put(&out, q, n + 1); continue; }
        found = 1;
        if (what != VSL_TEST) continue;                               /* left out: written anew, or forgotten */
        if (!i->sealed) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: it had a seal by %s, and now it has none (vcol check --forget when that is right)", path, who);
        else if (strcmp(has, id) || strcmp(who, i->who)) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: it had another seal, by %s (vcol check --forget when that is right)", path, who);
        else if (i->number < no) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: an older state: seal %llu, and seal %llu was seen already", path, VU_U(i->number), no);
        else newer = i->number > no;
    }
    if (!rc && what == VSL_DROP && !found) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s: no seal of it is known", path);
    if (!rc && what != VSL_TEST) {
        if (what == VSL_PUT) {
            char t[160];
            const int n = snprintf(t, sizeof t, "%s %llu %s ", id, VU_U(i->number), i->who);
            wjb_put(&out, t, (uint64_t)n); wjb_put(&out, full, strlen(full)); wjb_put(&out, "\n", 1);
        }
        NewFile w;
        if (new_file(&w, file, 0600, err, errlen) || new_done(&w, out.n ? new_put(&w, out.p, out.n) != 0 : 0, err, errlen)) rc = vu_classify(0, err);
    }
    if (l.mutex >= 0) w5box_unlock(&l);
    free(out.p); free(b); free(file);
    return !rc && newer ? vsl_known(path, i, VSL_PUT, err, errlen) : rc;
}
int vsl_forget(const char *path, char *err, size_t errlen) { VU_ERR; return path ? vsl_known(path, NULL, VSL_DROP, err, errlen) : vu_fail(err, errlen, VU_E_ARG, "invalid argument"); }

/* ================================================================ 8. checking (8) */

static int vsl_changed(const char *what, char *err, size_t errlen) { return vu_fail(err, errlen, VU_E_CORRUPT, "seal: %s changed since it was sealed", what); }
static int vsl_check_pieces(const VslSrc *s, const VslWhat *w, const VslEnt *e, uint64_t n, int quick, VslInfo *i, char *err, size_t errlen) {
    if (!vsl_covers(e, n, w->last)) return vsl_changed("the index was", err, errlen);
    i->whole = !quick || n < 3;
    const VslEnt two[2] = {e[0], e[n - 1]}, *q = i->whole ? e : two;
    const uint64_t m = i->whole ? n : 2;
    uint8_t *h = (uint8_t *)edit_xmalloc((size_t)(32 * m));
    int rc = vsl_pieces(s, q, m, h) ? vu_fail(err, errlen, VU_E_IO, "seal: the content cannot be read") : VU_OK;
    for (uint64_t k = 0; k < m && !rc; k++) if (memcmp(h + 32 * k, q[k].h, 32)) rc = vu_fail(err, errlen, VU_E_CORRUPT, "seal: something between byte %llu and byte %llu was changed since it was sealed", VU_U(q[k].off), VU_U(q[k].off + q[k].len));
    free(h);
    return rc;
}
/* the last entry of a file whose structure is hidden (12): where HID5 stands. *b: that, free() */
static int vsl_hidden_get(const VslSrc *s, const VslSeen *z, const VslEnt *e, uint8_t **b, char *err, size_t errlen) {
    uint8_t h[32];
    *b = NULL;
    if (e->kind != VSL_K_HIDDEN || e->more || e->off < z->end || e->off >= z->at || e->len > z->at - e->off || e->len > SIZE_MAX - 1) return vsl_changed("the index was", err, errlen);
    if (!(*b = (uint8_t *)malloc((size_t)e->len + 1))) return vu_fail(err, errlen, VU_E_OTHER, "out of memory");
    if (vsl_read(s, e->off, e->len, *b)) return vu_fail(err, errlen, VU_E_IO, "seal: the list of hidden pieces cannot be read");
    v9_sha256(*b, e->len, h);
    return memcmp(h, e->h, 32) ? vsl_changed("the list of hidden pieces was", err, errlen) : VU_OK;
}
/* everything of section 8.1, in its order. z: read by vsl_seen. want: SHA-256 of the statement as the lookup file of its set has proven it, or NULL: the file has its own proof */
static int vsl_judge(const VslSrc *s, const VslSeen *z, const uint8_t *S, const uint8_t *want, const VslOpen *o, VslInfo *i, char *err, size_t errlen) {
    VslWhat w;
    VslEnt *e = NULL;
    uint64_t n = 0;
    uint8_t h[32], *hid = NULL;
    int rc;
    const int hidden = z->st[17] & VSL_F_HIDDEN;
    if (want) { v9_sha256(z->st, VSL_ST, h); rc = memcmp(h, want, 32) ? vsl_changed("this file is not the one that was sealed with the set: it was", err, errlen) : VU_OK; }
    else if (z->st[17] & VSL_F_SET) return vu_fail(err, errlen, VU_E_PERM, "seal: its proof is in the lookup file of its set: check that one (*%s)", PLK_EXT);
    else rc = vsl_prove(z, S, o->keys, o->nkeys, o->argon_max_kib, i, err, errlen);
    if (!rc) rc = vsl_bound(s, z, &w, err, errlen);
    if (!rc) rc = vsl_index_get(s, z, &e, &n, err, errlen);
    if (!rc && hidden) rc = n < 2 ? vsl_changed("the index was", err, errlen) : vsl_hidden_get(s, z, &e[--n], &hid, err, errlen);
    if (!rc) rc = vsl_check_pieces(s, &w, e, n, o->quick, i, err, errlen);      /* also without the key that opens it: the pieces are hashed as they stand on the disk */
    free(hid); free(e);
    if (rc) i->proven = i->whole = 0;
    return rc;
}
/* -> where its value begins in the lines name=value, *n its length; NULL: it has none */
static const char *vsl_attr(const char *lines, const char *name, size_t *n) {
    const size_t l = strlen(name);
    for (const char *p = lines, *e; *p; p = e + 1) {
        if (!(e = strchr(p, '\n'))) return NULL;
        if ((size_t)(e - p) > l && !memcmp(p, name, l) && p[l] == '=') { *n = (size_t)(e - p) - l - 1; return p + l + 1; }
    }
    return NULL;
}
static int vsl_meant(const VslKey *by, const VslInfo *i, char *err, size_t errlen) {      /* by: the key that opened a slot. Its owner is one of those whom the sealer has named */
    if (by->kind != VSL_PRIVATE) return VU_OK;
    size_t n = 0;
    const char *to = vsl_attr(i->attributes, "to", &n);
    for (size_t k = 0; to && k + 64 <= n; k += 65) if (!memcmp(to + k, by->hex, 64)) return VU_OK;
    return vu_fail(err, errlen, VU_E_CORRUPT, "seal: it was sealed for somebody else, who has passed it on");
}
static int vsl_x_bound(const VslX *x, const VslSeen *z, const VslInfo *i, char *err, size_t errlen) {      /* what was signed is what was encrypted, and for the one who opened it */
    if (z->sn != x->slotn || z->nslots != x->nslots || memcmp(z->slots, x->head + VSL_X_HEAD, x->slotn)) return vu_fail(err, errlen, VU_E_CORRUPT, "seal: the slots outside are not those that were sealed");
    return vsl_meant(x->by, i, err, errlen);
}
static int vsl_open_ok(const VslOpen *o, char *err, size_t errlen) {
    if (!o || o->nkeys > 64 || o->nown > 64 || (o->nkeys && !o->keys) || (o->nown && !o->own)) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    for (uint32_t k = 0; k < o->nkeys; k++) if (!o->keys[k]) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    for (uint32_t k = 0; k < o->nown; k++) if (!o->own[k]) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    return VU_OK;
}
/* ================================================================ 8a. the view: a content read through its seal (8, 12, 13)
 *
 * What a reader asks for comes out of here, and nothing of a piece comes out before all of the piece was compared; what is hidden in it is decrypted after that. Bytes are copied, hashed and
 * handed out from the same memory, so nobody can change them in between. A view has a name (utils/os/vfile.h), and whoever opens that name reads through it: tables, containers, databases and
 * archives, from a sealed file, a hidden one or a .vcolx. Several threads may read; two of them may do the same piece twice, but none waits for the hash of another. */

#define VSL_HELD 32
typedef struct {
    VslSrc s; VslX *x;                                                /* its own */
    uint64_t end;                                                     /* of the content, without a signature behind it */
    uint8_t *sig; uint64_t nsig;                                      /* that one, for a file of a set, whose row in the lookup file counts it. NULL: it is not shown */
    VslEnt *e; uint64_t n;                                            /* the pieces that cover it */
    uint8_t *hid; uint64_t nr;                                        /* HID5, or NULL: nothing is hidden */
    uint8_t *key, first[32], own[VCOL_HDR_BLOCK]; uint32_t nown;      /* what opens the hidden regions; hidden: the first bytes as they were before, but for the size */
    pthread_mutex_t mu, xmu;                                          /* the pieces that are held; x has memory for one frame */
    struct { uint64_t at, len, used; uint8_t *b; } held[VSL_HELD]; uint64_t clock;      /* pieces that were compared; len 0: none */
} VslView;
static void vsl_view_free(void *ctx) {
    VslView *v = (VslView *)ctx;
    if (!v) return;
    for (int k = 0; k < VSL_HELD; k++) { if (v->held[k].b && (v->hid || v->x)) OPENSSL_cleanse(v->held[k].b, (size_t)v->held[k].len); free(v->held[k].b); }
    free(v->e); free(v->hid); free(v->sig);
    vsl_secret_free(v->key, 32);
    vsl_src_close(&v->s);
    vsl_x_close(v->x);
    pthread_mutex_destroy(&v->mu); pthread_mutex_destroy(&v->xmu);
    free(v);
}

/* ---- the hidden structure: HID5 is "HID5", 1 u16, 0 u16, number of regions u32, 0 u32, 0 u64, salt; then for each region off u64, len u64, tag; then the first 256 bytes as they were, encrypted
 * like a region with the next number and the place 0, and their tag. A region lies in one piece, behind the prefix. The prefix that stands in the file says only that the structure is hidden, what
 * may be done with it and that it grows; every region is bound to its digest */
static int vsl_hid_key(const uint8_t S[32], const uint8_t salt[32], uint8_t key[32]) { return vsl_hkdf(salt, 32, S, (const uint8_t *)"vcol-seal-v1 structure", 22, key); }
static int vsl_hid_region(int enc, const uint8_t key[32], uint64_t k, uint64_t off, uint64_t len, const uint8_t first[32], const uint8_t *in, uint8_t *out, uint8_t tag[16]) {
    uint8_t nonce[12] = {0}, more[56];
    memcpy(nonce, &k, 8);
    memcpy(more, &k, 8); memcpy(more + 8, &off, 8); memcpy(more + 16, &len, 8); memcpy(more + 24, first, 32);
    return len > VSL_PIECE ? -1 : vsl_aead(enc, key, nonce, more, sizeof more, in, (size_t)len, out, tag);
}
/* form 1: the prefix of the file stands behind the list; form 2: its prefix and its identity, for those outside have a uid of their own */
static uint32_t vsl_hid_own(const uint8_t *b) { return b[4] == 2 ? VCOL_HDR_BLOCK : VCOL_HDR_PREFIX_LEN; }
static int vsl_hid_ok(const uint8_t *b, uint64_t n, uint64_t end) {   /* 1: its form is right for a content of end bytes */
    const uint64_t count = n >= VSL_HID_HEAD ? v5f_r32(b + 8) : 0;
    if (n < VSL_HID_HEAD || (memcmp(b, "HID5\1\0\0\0", 8) && memcmp(b, "HID5\2\0\0\0", 8)) || v5f_r32(b + 12) || r64(b + 16) || !count || n != VSL_HID_HEAD + VSL_HID_ONE * count + vsl_hid_own(b) + VSL_HID_TAG) return 0;
    uint64_t at = vsl_hid_own(b);
    for (uint64_t k = 0; k < count; k++) {
        const uint8_t *x = b + VSL_HID_HEAD + VSL_HID_ONE * k;
        const uint64_t off = r64(x), len = r64(x + 8);
        if (off < at || off > end || !len || len > end - off || off / VSL_PIECE != (off + len - 1) / VSL_PIECE) return 0;
        at = off + len;
    }
    return 1;
}
/* piece k into b, which has VSL_PIECE + 32 bytes. -1 with the reason in vfi_why */
static int vsl_view_load(VslView *v, uint64_t k, uint8_t *b) {
    const VslEnt *e = &v->e[k];
    uint8_t h[32], was[VCOL_HDR_FIRST];
    if (v->x) pthread_mutex_lock(&v->xmu);
    const int bad = vsl_read(&v->s, e->off, e->len, b);
    if (v->x) pthread_mutex_unlock(&v->xmu);
    if (bad) { vfi_why_set(v->x ? "encryption: a frame was changed" : "cannot read the file"); return -1; }
    const int first = !k && e->len >= sizeof was;
    if (first) { memcpy(was, b, sizeof was); vsl_blank(b, e->len); }
    v9_sha256(b, e->len, h);
    if (memcmp(h, e->h, 32)) {
        char t[160];
        snprintf(t, sizeof t, "seal: something between byte %llu and byte %llu was changed since it was sealed", VU_U(e->off), VU_U(e->off + e->len));
        vfi_why_set(t);
        return -1;
    }
    if (first) {                                                      /* as it was, but with the size of what is seen here, and without the way to repair bytes */
        memcpy(b, was, sizeof was);
        if (v->hid) memcpy(b, v->own, v->nown);
        vsl_bare(b, e->len, v->end + v->nsig);
    }
    if (!v->hid) return 0;
    uint64_t lo = 0, hi = v->nr;                                      /* the first region at or behind the beginning of the piece */
    while (lo < hi) { const uint64_t m = (lo + hi) / 2; if (r64(v->hid + VSL_HID_HEAD + VSL_HID_ONE * m) < e->off) lo = m + 1; else hi = m; }
    uint8_t *plain = NULL;
    int rc = 0;
    for (; lo < v->nr && !rc; lo++) {
        const uint8_t *x = v->hid + VSL_HID_HEAD + VSL_HID_ONE * lo;
        const uint64_t off = r64(x), len = r64(x + 8);
        uint8_t tag[16];
        if (off >= e->off + e->len) break;
        memcpy(tag, x + 16, 16);
        if (!plain && !(plain = (uint8_t *)malloc(VSL_PIECE + 32))) { vfi_why_set("out of memory"); return -1; }
        if (vsl_hid_region(0, v->key, lo, off, len, v->first, b + (off - e->off), plain, tag)) { vfi_why_set("seal: a hidden piece was changed since it was sealed"); rc = -1; break; }
        memcpy(b + (off - e->off), plain, (size_t)len);
    }
    if (plain) OPENSSL_cleanse(plain, VSL_PIECE + 32);
    free(plain);
    return rc;
}
static int64_t vsl_view_pread(void *ctx, void *out, size_t n, uint64_t off) {      /* for VfiIo: may give fewer bytes than asked for */
    VslView *v = (VslView *)ctx;
    if (off >= v->end) {
        if (off - v->end >= v->nsig) return 0;
        if (n > v->nsig - (off - v->end)) n = (size_t)(v->nsig - (off - v->end));
        memcpy(out, v->sig + (off - v->end), n);
        return (int64_t)n;
    }
    const uint64_t k = off / VSL_PIECE, at = k * VSL_PIECE, skip = off - at;
    const VslEnt *e = &v->e[k];
    if (n > e->len - skip) n = (size_t)(e->len - skip);
    pthread_mutex_lock(&v->mu);
    for (int j = 0; j < VSL_HELD; j++)
        if (v->held[j].len && v->held[j].at == at) { v->held[j].used = ++v->clock; memcpy(out, v->held[j].b + skip, n); pthread_mutex_unlock(&v->mu); return (int64_t)n; }
    pthread_mutex_unlock(&v->mu);
    uint8_t *b = (uint8_t *)malloc(VSL_PIECE + 32);
    if (!b) { vfi_why_set("out of memory"); return -1; }
    if (vsl_view_load(v, k, b)) { if (v->hid || v->x) OPENSSL_cleanse(b, (size_t)e->len); free(b); return -1; }
    memcpy(out, b + skip, n);
    pthread_mutex_lock(&v->mu);
    int j = 0;
    for (int q = 1; q < VSL_HELD; q++) if (v->held[q].used < v->held[j].used) j = q;      /* the one that was not used for longest */
    uint8_t *old = v->held[j].b;
    const uint64_t len = v->held[j].len;
    v->held[j].b = b; v->held[j].at = at; v->held[j].len = e->len; v->held[j].used = ++v->clock;
    pthread_mutex_unlock(&v->mu);
    if (old && (v->hid || v->x)) OPENSSL_cleanse(old, (size_t)len);
    free(old);
    return (int64_t)n;
}
/* what the regions are bound to, and the first bytes as they were */
static int vsl_hid_prefix(VslView *v, char *err, size_t errlen) {
    uint8_t h[VCOL_HDR_BLOCK], tag[16];
    v->nown = vsl_hid_own(v->hid);
    const uint8_t *x = v->hid + VSL_HID_HEAD + VSL_HID_ONE * v->nr;
    if (vsl_read(&v->s, 0, sizeof h, h)) return vu_fail(err, errlen, VU_E_IO, "seal: the content cannot be read");
    if (!vcol_hdr_prefix_ok(h) || hdr_enc(h) != VCOL_F_ENC_PLAN) return vsl_changed("the first bytes were", err, errlen);
    hdr_digest(h, vcol_hdr_at(h), v->first);
    memcpy(tag, x + v->nown, 16);
    if (vcol_hdr_ident(h) != (v->nown == VCOL_HDR_BLOCK) || vsl_hid_region(0, v->key, v->nr, 0, v->nown, v->first, x, v->own, tag) || !vcol_hdr_prefix_ok(v->own) || vcol_hdr_more(v->own) != vcol_hdr_more(h)) return vsl_changed("the first bytes were", err, errlen);
    return VU_OK;
}
/* the view of a content whose seal vsl_judge has found right. s and x go over to it, also when it fails. S: opens the hidden structure */
static int vsl_view_new(VslSrc *s, VslX **x, const VslSeen *z, const uint8_t *S, VslView **out, char *err, size_t errlen) {
    VslWhat w;
    VslView *v = (VslView *)edit_xcalloc(sizeof *v);
    pthread_mutex_init(&v->mu, NULL); pthread_mutex_init(&v->xmu, NULL);
    v->s = *s;
    s->fd = -1; s->map = NULL; s->x = NULL;
    if (x) { v->x = *x; *x = NULL; }
    int rc = vsl_bound(&v->s, z, &w, err, errlen);                    /* again, from what is read now: the pieces have to be those of this statement */
    if (!rc) rc = vsl_index_get(&v->s, z, &v->e, &v->n, err, errlen);
    if (!rc && (z->st[17] & VSL_F_HIDDEN)) {
        if (v->n < 2) rc = vsl_changed("the index was", err, errlen);
        else rc = vsl_hidden_get(&v->s, z, &v->e[--v->n], &v->hid, err, errlen);
        if (!rc && !vsl_hid_ok(v->hid, v->e[v->n].len, w.last)) rc = vsl_changed("the list of hidden pieces was", err, errlen);
        if (!rc && (!S || !(v->key = (uint8_t *)vsl_secret(32)) || vsl_hid_key(S, v->hid + 24, v->key))) rc = vu_fail(err, errlen, VU_E_OTHER, "seal: no key for the structure");
        if (!rc) { v->nr = v5f_r32(v->hid + 8); rc = vsl_hid_prefix(v, err, errlen); }
    }
    if (!rc && !vsl_covers(v->e, v->n, w.last)) rc = vsl_changed("the index was", err, errlen);
    if (rc) { vsl_view_free(v); return rc; }
    v->end = w.last;
    *out = v;
    return VU_OK;
}
static int vsl_view_name(const char *path, VslView *v, char **name, char *err, size_t errlen) {      /* takes v over */
    const VfiIo io = {vsl_view_pread, vsl_view_free, v, v->end + v->nsig, NULL};
    if (!vfi_mount(path, &io, name)) return VU_OK;
    const int rc = VU_SYS(path);
    vsl_view_free(v);
    return rc;
}
/* S of a hidden structure, from the slots of its seal; free with vsl_secret_free(S, 32) */
static int vsl_hid_secret(const VslSeen *z, const VslOpen *o, const VslInfo *i, uint8_t **S, char *err, size_t errlen) {
    const VslKey *by = NULL;
    *S = (uint8_t *)vsl_secret(32);
    if (!*S) return vu_fail(err, errlen, VU_E_OTHER, "out of memory");
    int rc = VU_E_PERM;
    if (o->nown) rc = vsl_slots_open(z->slots, z->sn, z->nslots, o->own, o->nown, o->argon_max_kib, *S, &by, err, errlen);
    if (rc == VU_E_PERM) rc = vsl_slots_open(z->slots, z->sn, z->nslots, o->keys, o->nkeys, o->argon_max_kib, *S, &by, err, errlen);
    return rc ? rc : vsl_meant(by, i, err, errlen);
}
/* a file of a set shows its signature too. After vsl_view_new */
static int vsl_view_sig(VslView *v, const VslSeen *z, char *err, size_t errlen) {
    const uint64_t n = z->end - v->end;
    uint8_t h[32];
    if (!n) return VU_OK;
    if (n > SIG5_MOST || !(v->sig = (uint8_t *)malloc((size_t)n))) return vu_fail(err, errlen, VU_E_OTHER, "out of memory");
    if (vsl_read(&v->s, v->end, n, v->sig)) return vu_fail(err, errlen, VU_E_IO, "seal: the signature inside cannot be read");
    v9_sha256(v->sig, n, h);
    if (memcmp(h, z->st + 128, 32)) return vsl_changed("the signature inside was", err, errlen);
    v->nsig = n;
    return VU_OK;
}
/* do its tables open? name: a view */
static int vsl_opens(const char *name, int kind, char *err, size_t errlen) {
    if (kind == VSL_DB) {
        const VdbOpt vo = {.read_only = 1};
        Vdb *d = NULL;
        char e[8];
        const int rc = vdb_open(name, &vo, &d, err, errlen);
        if (!rc) vdb_close(d, e, sizeof e);
        return rc ? VU_E_CORRUPT : VU_OK;
    }
    W5Many *s = w5set_open(name, 2, err, errlen);
    if (!s) return VU_E_CORRUPT;
    w5set_close(s);
    return VU_OK;
}

/* what the caller wants besides a right proof, and the list of known seals */
static int vsl_asked(const char *path, const VslOpen *o, const VslInfo *i, char *err, size_t errlen) {
    if (o->file) { size_t n = 0; const char *f = vsl_attr(i->attributes, "file", &n); if (!f || n != strlen(o->file) || memcmp(f, o->file, n)) return vu_fail(err, errlen, VU_E_CORRUPT, "seal: it was sealed for another name"); }
    if (i->number < o->min_number) return vu_fail(err, errlen, VU_E_CORRUPT, "seal: an older state: number %llu, wanted is %llu or higher", VU_U(i->number), VU_U(o->min_number));
    const int rc = vsl_known(path, i, VSL_TEST, err, errlen);
    return !rc && o->remember ? vsl_known(path, i, VSL_PUT, err, errlen) : rc;
}
/* a change with the key that did not end is taken back; one that is under way, or that this user may not take back, stays: what is read then is the state before it (utils/os/vfile.h) */
static int vsl_mend(const char *path, char *err, size_t errlen) {
    const int rc = vun_mend(path, err, errlen);
    if (rc == VU_E_BUSY && err && errlen) err[0] = 0;
    return rc < 0 && rc != VU_E_BUSY ? rc : VU_OK;
}
/* name: NULL, or the file gets a name under which everything is read through its seal; then only the proof, the index and two pieces are compared here, the rest when it is read */
static int vsl_set_check(const char *path, const VslOpen *o, char **name, VslInfo *i, char *err, size_t errlen);
static int vsl_check_go(const char *path, const VslOpen *o, VslInfo *i, char **name, char *err, size_t errlen) {
    VslSrc s = {-1, NULL, NULL, 0};
    VslX *x = NULL;
    VslSeen z = {0};
    VslView *view = NULL;
    uint8_t *S = NULL;
    int rc = vsl_mend(path, err, errlen);
    if (rc) return rc;
    const int v = vsl_x_is(path);
    if (v == 1) return vu_fail(err, errlen, VU_E_ARG, "%s: encrypted with a secret file, which has no seal inside (vcol unseal --secret-file)", path);
    if (v) { if ((rc = vsl_x_open(path, 0, o, &x, err, errlen))) return rc; s.x = x; s.size = x->size; }
    else if ((rc = vsl_src_open(&s, path, err, errlen))) return rc;
    rc = vsl_seen(&s, x ? s.size : w5_fec_logical_end_fd(s.fd, s.size), &z, err, errlen);
    if (!rc) vsl_say(&z, x ? 3 : 1, i);
    if (!rc && !z.b) {
        if (!x) rc = vsl_known(path, i, VSL_TEST, err, errlen);       /* it had one? */
        if (!rc) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: %s", path, x ? "there is no seal in it" : "it has no seal");
    }
    if (!rc) {
        VslOpen q = *o;
        if (name) q.quick = 1;
        rc = vsl_judge(&s, &z, x ? x->S : NULL, NULL, &q, i, err, errlen);
    }
    if (!rc && x) rc = vsl_x_bound(x, &z, i, err, errlen);
    if (!rc) rc = vsl_asked(path, o, i, err, errlen);
    const int hidden = !rc && (z.st[17] & VSL_F_HIDDEN);
    if (!rc && (name || (o->quick && !hidden))) {                     /* quick: its tables are opened, and so compared. Of a hidden one only who has the key can say that */
        const int kind = i->kind;
        char *own = NULL;
        if (hidden) rc = vsl_hid_secret(&z, o, i, &S, err, errlen);
        if (!rc) rc = vsl_view_new(&s, &x, &z, S, &view, err, errlen);
        if (!rc) rc = vsl_view_name(path, view, name ? name : &own, err, errlen);
        if (!rc && own) { rc = vsl_opens(own, kind, err, errlen); vfi_unmount(own); }
        free(own);
    }
    if (rc) { i->proven = i->whole = 0; vfi_clean(err); }
    vsl_secret_free(S, 32);
    vsl_seen_free(&z);
    vsl_src_close(&s);
    vsl_x_close(x);
    return rc;
}
int vsl_check(const char *path, const VslOpen *o, VslInfo *out, char *err, size_t errlen) {
    VU_ERR;
    VslInfo i;
    memset(&i, 0, sizeof i);
    int rc = !path || vt_is(path) ? vu_fail(err, errlen, VU_E_ARG, "a path of a file is needed, not a table inside one") : vsl_open_ok(o, err, errlen);
    if (!rc && !o->nkeys) rc = vu_fail(err, errlen, VU_E_ARG, "sealed by whom? A password or a public key is needed");
    if (!rc) rc = plk_is_name(path) ? vsl_set_check(path, o, NULL, &i, err, errlen) : vsl_check_go(path, o, &i, NULL, err, errlen);
    if (out) *out = i;
    if (rc == VU_E_CORRUPT && vlog_audit_on()) vaud_call("file.seal_wrong", VCOL_SUB_SEAL, path, 0, rc);
    return rc;
}
int vsl_mount(const char *path, const VslOpen *o, char **name, VslInfo *info, char *err, size_t errlen) {
    VU_ERR;
    VslInfo i;
    memset(&i, 0, sizeof i);
    if (!path || !name || vt_is(path)) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    *name = NULL;
    VlogHook c_ = vlog_in(-1, VCOL_SUB_SEAL, err, errlen);
    int rc = vsl_open_ok(o, err, errlen);
    if (!rc && !o->nkeys) rc = vu_fail(err, errlen, VU_E_ARG, "sealed by whom? A password or a public key is needed");
    if (!rc) rc = plk_is_name(path) ? vsl_set_check(path, o, name, &i, err, errlen) : vsl_check_go(path, o, &i, name, err, errlen);
    if (info) *info = i;
    if (rc == VU_E_CORRUPT && vlog_audit_on()) vaud_call("file.seal_wrong", VCOL_SUB_SEAL, path, 0, rc);
    VLOG_DONE(c_, rc, path, 0);
    return rc;
}
void vsl_unmount(char *name) { if (name) vfi_unmount(name); free(name); }
int vsl_open(const char *path, const VslOpen *o, int profile, W5Many **out, VslInfo *info, char *err, size_t errlen) {
    VU_ERR;
    if (!out || !path) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    *out = NULL;
    char *file = vt_file(path), *name = NULL;                         /* path itself, unless it is the address of a table */
    int rc = vsl_mount(file, o, &name, info, err, errlen);
    if (!rc) {
        char *at = vu_join(name, path + strlen(file));
        if ((*out = w5set_open(at, profile, err, errlen))) (*out)->mount = name;      /* w5set_close takes it away */
        else { rc = vu_classify(0, err); vfi_clean(err); vsl_unmount(name); if (info) info->proven = 0; }
        free(at);
    }
    free(file);
    return rc;
}
int vsl_info(const char *path, VslInfo *out, char *err, size_t errlen) {
    VU_ERR;
    if (!path || !out || vt_is(path)) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    memset(out, 0, sizeof *out);
    if (vsl_x_is(path) == 2) {                                        /* who sealed it is inside */
        VslX *x = NULL;
        const int rc = vsl_x_open(path, 1, NULL, &x, err, errlen);
        if (rc) return rc;
        out->sealed = 1; out->level = 3;
        if (plk_is_name(path)) { out->level = 2; out->kind = VSL_LOOKUP; }
        vsl_x_close(x);
        return VU_OK;
    }
    if (plk_is_name(path)) {
        Plk *p = NULL;
        VslSeen q = {0};
        int r = plk_open(path, 0, &p, err, errlen);
        if (r) return r;
        const uint8_t *b = plk_seal(p, &q.n, &q.end, NULL);
        if (b) {
            q.b = (uint8_t *)edit_xmalloc((size_t)q.n);
            memcpy(q.b, b, (size_t)q.n);
            if (vsl_parts(&q, UINT32_MAX)) vsl_say(&q, 1, out);
            else r = vu_fail(err, errlen, VU_E_CORRUPT, "seal: the seal in the lookup file is damaged or was changed");
            vsl_seen_free(&q);
        }
        plk_close(p);
        return r;
    }
    VslSrc s;
    VslSeen z;
    int rc = vsl_src_open(&s, path, err, errlen);
    if (rc) return rc;
    if (!(rc = vsl_seen(&s, w5_fec_logical_end_fd(s.fd, s.size), &z, err, errlen))) vsl_say(&z, 1, out);
    vsl_seen_free(&z);
    vsl_src_close(&s);
    return rc;
}

/* ================================================================ 8b. what a change knows of a file (7): its index from before
 *
 * A change reads nothing of the content but what its commands read. Whatever they read, or write over, is compared with the old index first, each piece once (vun_watch), so nothing that was
 * tampered with gets into the new state. A piece that nobody wrote to keeps its old hash without being read: if somebody else has changed it, the new seal does not fit it either. */

typedef struct { char *path; uint64_t no; VslEnt *e; uint64_t n; int raw, pct, bad; uint8_t *done; pthread_mutex_t mu; } VslKeep;      /* no: its number in a set. pct: the repair bytes it had. done: compared */
typedef struct { VslKeep **k; uint64_t n, cap; VunChange *u; } VslKeeps;
static void vsl_keeps_free(VslKeeps *q) {
    for (uint64_t j = 0; j < q->n; j++) { VslKeep *k = q->k[j]; pthread_mutex_destroy(&k->mu); free(k->path); free(k->e); free(k->done); free(k); }
    free(q->k);
    memset(q, 0, sizeof *q);
}
static int vsl_keep_ask(void *ctx, int fd, uint64_t off, uint64_t n) {      /* for vun_watch */
    VslKeep *k = (VslKeep *)ctx;
    const uint64_t last = k->e[k->n - 1].off + k->e[k->n - 1].len, stop = off < last && n < last - off ? off + n : last;
    uint8_t *b = NULL, h[32];
    int bad = 0;
    if (off >= last) return 0;                                        /* behind the content: the old seal, or what was appended */
    for (uint64_t q = off / VSL_PIECE; q * VSL_PIECE < stop && !bad; q++) {
        const VslEnt *e = &k->e[q];
        pthread_mutex_lock(&k->mu);
        int done = k->done[q];
        pthread_mutex_unlock(&k->mu);
        if (done) continue;
        if (!b && !(b = (uint8_t *)malloc(VSL_PIECE))) { vfi_why_set("out of memory"); return -1; }
        uint64_t have = 0;
        while (have < e->len) {
            const int64_t g = vfi_plain_pread(fd, b + have, (size_t)(e->len - have), e->off + have);
            if (g < 0 && errno == EINTR) continue;
            if (g <= 0) break;
            have += (uint64_t)g;
        }
        if (have == e->len) { if (!q) vsl_blank(b, e->len); v9_sha256(b, e->len, h); }
        pthread_mutex_lock(&k->mu);
        if (!k->done[q]) {                                            /* else another thread was faster, and may have written to it since */
            if (have == e->len && !memcmp(h, e->h, 32)) k->done[q] = 1; else bad = k->bad = 1;
        }
        pthread_mutex_unlock(&k->mu);
        if (bad) {
            char t[160];
            snprintf(t, sizeof t, "seal: something between byte %llu and byte %llu was changed since it was sealed", VU_U(e->off), VU_U(e->off + e->len));
            vfi_why_set(t);
        }
    }
    free(b);
    return bad ? -1 : 0;
}
/* from here on the file is watched. s, z: its seal, which was found right just now; the journal has the file */
static int vsl_keep_take(const VslSrc *s, const VslSeen *z, const char *path, uint64_t no, VslKeeps *q, VslKeep **out, char *err, size_t errlen) {
    VslEnt *e = NULL;
    uint64_t n = 0;
    const int raw = z->st[17] & VSL_F_HIDDEN, rc = vsl_index_get(s, z, &e, &n, err, errlen);
    if (rc) return rc;
    if (raw && n) n--;
    if (!n || e[0].off || e[n - 1].kind != VSL_K_BYTES || !vsl_covers(e, n, e[n - 1].off + e[n - 1].len)) { free(e); return vsl_changed("the index was", err, errlen); }
    VslKeep *k = (VslKeep *)edit_xcalloc(sizeof *k);
    k->path = v9_strdup(path); k->no = no; k->e = e; k->n = n; k->raw = raw; k->pct = z->st[16] == VSL_DB ? 0 : w5_fec_pct(path);
    k->done = (uint8_t *)edit_xcalloc((size_t)n);
    pthread_mutex_init(&k->mu, NULL);
    if (q->n == q->cap) { q->cap = q->cap * 2 + 8; q->k = (VslKeep **)conv_xrealloc(q->k, (size_t)q->cap * sizeof *q->k); }
    q->k[q->n++] = k;                                                 /* in rising order of no */
    if (vun_watch(q->u, path, vsl_keep_ask, k)) return vu_fail(err, errlen, VU_E_CONFLICT, "%s: it changed at the same time", path);
    if (out) *out = k;
    return VU_OK;
}
static const VslKeep *vsl_keep_of(const VslKeeps *q, uint64_t no, const char *path) {      /* NULL: nothing is known of it, so all of it is read */
    uint64_t lo = 0, hi = q ? q->n : 0;
    while (lo < hi) { const uint64_t m = (lo + hi) / 2; if (q->k[m]->no < no) lo = m + 1; else hi = m; }
    return q && lo < q->n && q->k[lo]->no == no && !strcmp(q->k[lo]->path, path) ? q->k[lo] : NULL;
}
/* e: the pieces of the content as it is now. Those that nobody has touched get their hash from before. -> a byte for each, 1: it has it; free() */
static uint8_t *vsl_keep_same(const VslKeeps *q, const VslKeep *k, VslEnt *e, uint64_t n, int raw) {
    uint8_t *d = (uint8_t *)edit_xcalloc((size_t)n + 1);
    const int none = !k || k->raw != (raw != 0) || vun_dirty(q->u, k->path, VSL_PIECE, d, n);
    for (uint64_t j = 0; j < n; j++) {
        d[j] = !none && !d[j] && j < k->n && k->e[j].len == e[j].len;
        if (d[j]) memcpy(e[j].h, k->e[j].h, 32);
    }
    return d;
}
static int vsl_keeps_right(const VslKeeps *q, char *err, size_t errlen) {      /* also when the one who read a wrong piece has said nothing about it */
    int bad = 0;
    for (uint64_t j = 0; j < q->n && !bad; j++) { pthread_mutex_lock(&q->k[j]->mu); bad = q->k[j]->bad; pthread_mutex_unlock(&q->k[j]->mu); if (bad) vu_fail(err, errlen, VU_E_CORRUPT, "%s: seal: a piece that the change has read was not as it was sealed", q->k[j]->path); }
    return bad ? VU_E_CORRUPT : VU_OK;
}

/* ================================================================ 9. sealing */

/* nothing damaged is sealed: every value is read, every rule of a database, every file of an archive. The caller has the lock. name: the file, or a view of it; last: where the content ends */
static int vsl_sound(const char *name, int kind, uint64_t last, char *err, size_t errlen) {
    if (kind == VSL_IMAGE) {                                          /* with its end: a signature inside may stand behind it */
        V5File *f = v5_open(name, 0, last, 2 | V5_KNOWS, err, errlen);
        const int bad = !f || v5_verify(f, err, errlen);
        v5_close(f);
        return bad ? VU_E_CORRUPT : VU_OK;
    }
    if (kind != VSL_DB) {
        VuReport r;
        memset(&r, 0, sizeof r);
        const int rc = vu_validate(name, NULL, NULL, &r, err, errlen);
        const int ok = !rc && r.ok;
        if (!rc && !ok) vu_fail(err, errlen, VU_E_CORRUPT, "%s: it is damaged, and is not sealed so: %.*s", name, (int)(r.json.n < 300 ? r.json.n : 300), r.json.p ? (const char *)r.json.p : "");
        if (!rc) vu_report_free(&r);
        return rc ? rc : ok ? VU_OK : VU_E_CORRUPT;
    }
    if (vr_verify(name, NULL, NULL, NULL, err, errlen)) return VU_E_CORRUPT;
    const VdbOpt vo = {.read_only = 1};
    Vdb *d = NULL;
    WJBuf b = {NULL, 0, 0};
    char e[8];
    int rc = vdb_open(name, &vo, &d, err, errlen);
    if (rc) return rc;
    const int64_t n = vdb_verify(d, NULL, &b, err, errlen);
    if (n < 0) rc = (int)n;
    else if (n) rc = vu_fail(err, errlen, VU_E_DATA, "%s: %llu rows break a rule, so it is not sealed (vcol verify shows them)", name, VU_U(n));
    free(b.p);
    vdb_close(d, e, sizeof e);
    if (!rc && vac_is(name)) {
        const VacOpen vo2 = {.idle_ms = UINT32_MAX};
        Vac *a = NULL;
        if (!(rc = vac_open(name, &vo2, &a, err, errlen))) { rc = vac_test(a, NULL, NULL, NULL, err, errlen); vac_close(a, e, sizeof e); }
    }
    return rc;
}
/* SEL5 without what stands behind it. st has everything but the hashes of slots and names, which are filled in here; no keys in o: no proof, no slots */
static int vsl_make(const VslSeal *o, const uint8_t S[32], uint8_t st[VSL_ST], const WJBuf *root, WJBuf *b, uint32_t *kib, char *err, size_t errlen) {
    WJBuf slots = {NULL, 0, 0}, proofs = {NULL, 0, 0}, attr = {NULL, 0, 0};
    uint32_t nslots = 0, nproofs = 0;
    int hmac = 0, rc = vsl_slots_make(o, S, &slots, &nslots, kib, err, errlen);
    if (rc) goto out;
    if (o->file) { wjb_put(&attr, "file=", 5); wjb_put(&attr, o->file, strlen(o->file)); wjb_put(&attr, "\n", 1); }
    if (o->note) { wjb_put(&attr, "note=", 5); wjb_put(&attr, o->note, strlen(o->note)); wjb_put(&attr, "\n", 1); }
    for (uint32_t k = 0; k < o->nto; k++) { wjb_put(&attr, k ? "," : "to=", k ? 1 : 3); wjb_put(&attr, o->to[k]->hex, 64); }
    if (o->nto) wjb_put(&attr, "\n", 1);
    if (slots.n) v9_sha256(slots.p, slots.n, st + 160);
    v9_sha256(attr.n ? attr.p : (const uint8_t *)"", attr.n, st + 192);
    for (uint32_t k = 0; k < o->nkeys && !rc; k++) {
        const VslKey *q = o->keys[k];
        uint8_t h[40] = {0}, sig[VSL_DSA87_SIG];
        size_t l = 32;
        if (q->kind == VSL_PASSWORD) {
            if (hmac || o->nto) continue;                             /* one for all passwords, for they share S; none when a receiver has S as well */
            hmac = 1; h[0] = VSL_P_HMAC;
            if (vsl_mac(S, st, sig)) rc = VU_E_OTHER;
        } else {
            l = vsl_dsa_sig(q->strong); h[0] = q->strong ? VSL_P_DSA87 : VSL_P_DSA65; memcpy(h + 8, q->fp, 32);
            if (vsl_sign(q, st, sig) || !vsl_signed(q, st, sig)) rc = VU_E_OTHER;      /* tried at once: a fault in the memory would give away the key or a seal that is worth nothing */
        }
        if (rc) { vu_fail(err, errlen, rc, "seal: the proof cannot be made"); break; }
        wn(h + 4, l, 4); wjb_put(&proofs, h, sizeof h); wjb_put(&proofs, sig, l); vsl_pad(&proofs);
        nproofs++;
    }
    if (rc) goto out;
    uint8_t h[VSL_FIXED] = {'S', 'E', 'L', '5', 1, 0, (uint8_t)nproofs, (uint8_t)nslots};
    memcpy(h + 8, st, VSL_ST);
    wn(h + 264, attr.n, 4); wn(h + 268, slots.n, 4); wn(h + 272, proofs.n, 4); wn(h + 276, root->n, 4);
    wjb_put(b, h, sizeof h);
    const WJBuf *const part[4] = {&attr, &slots, &proofs, root};
    for (int k = 0; k < 4; k++) { if (part[k]->n) wjb_put(b, part[k]->p, part[k]->n); vsl_pad(b); }      /* everything in b begins at a multiple of 8 */
out:
    free(slots.p); free(proofs.p); free(attr.p);
    return rc;
}
/* before the content w gets its seal. What was sealed and then changed with the key has been compared where it was read, and the commands have written whole values: its tables have to open */
static int vsl_fit(const char *path, const VslWhat *w, const VslKeep *k, char *err, size_t errlen) {
    return k ? vsl_opens(path, w->kind, err, errlen) : vsl_sound(path, w->kind, w->last, err, errlen);
}
/* what is special about one seal. keep: what is known of the file from before the change, or NULL; keeps: of all files of the change. hid: HID5, and e, n: the pieces of the content as it stands on the disk. place: the file is changed where it stands, under the journal of a change; pct: the
 * repair bytes that it had before that change */
typedef struct { uint64_t number; uint8_t id[16]; const uint8_t *part; int bare, place, pct; const WJBuf *hid; const VslEnt *e; uint64_t n; const VslKeeps *keeps; const VslKeep *keep; } VslMake;
static void vsl_statement(uint8_t st[VSL_ST], int kind, int flags, const VslMake *m) {
    memset(st, 0, VSL_ST);
    memcpy(st, vsl_start, 16); st[16] = (uint8_t)kind; st[17] = (uint8_t)flags;
    wn(st + 24, m->number, 8); wn(st + 32, (uint64_t)vu_now_ms(), 8); memcpy(st + 48, m->id, 16);
}
/* the seal area for the content that w names, as it will stand at `at` */
static int vsl_area(const VslSrc *s, const VslWhat *w, uint64_t at, const VslMake *m, const uint8_t S[32], const VslSeal *o, WJBuf *b, uint32_t *kib, char *err, size_t errlen) {
    static const VslSeal none;
    WJBuf root = {NULL, 0, 0};
    uint64_t n = 0;
    int rc = VU_OK;
    VslEnt *e = vsl_cover(w->last, &n);
    if (m->hid) {
        memcpy(e, m->e, (size_t)n * sizeof *e);
        e[n].kind = VSL_K_HIDDEN; e[n].off = at; e[n].len = m->hid->n;
        v9_sha256(m->hid->p, m->hid->n, e[n].h);
        n++;
        wjb_put(b, m->hid->p, m->hid->n); vsl_pad(b);
    } else {
        uint8_t *h = (uint8_t *)edit_xmalloc((size_t)(32 * n)), *same = vsl_keep_same(m->keeps, m->keep, e, n, 0);
        VslEnt *f = (VslEnt *)edit_xmalloc((size_t)n * sizeof *f);     /* those that have to be read */
        uint64_t c = 0;
        for (uint64_t k = 0; k < n; k++) if (!same[k]) f[c++] = e[k];
        if (c && vsl_pieces(s, f, c, h)) rc = vu_fail(err, errlen, VU_E_IO, "seal: the content cannot be read: %s", vfi_why());
        for (uint64_t k = 0, j = 0; k < n; k++) if (!same[k]) memcpy(e[k].h, h + 32 * j++, 32);
        free(h); free(f); free(same);
    }
    if (rc) goto out;
    vsl_index_put(b, at, e, n, &root);
    const uint64_t from = b->n;
    uint8_t st[VSL_ST], t[SEAL5_TAIL] = {0};
    vsl_statement(st, w->kind, (m->hid ? VSL_F_HIDDEN : 0) | (m->bare ? VSL_F_SET : 0), m);
    wn(st + 40, w->end, 8);
    v9_sha256(w->tail, 72, st + 64); v9_sha256(root.p, root.n, st + 96); memcpy(st + 128, w->sig, 32);
    if (m->part) memcpy(st + 224, m->part, 32);
    if ((rc = vsl_make(m->bare ? &none : o, S, st, &root, b, kib, err, errlen))) goto out;
    const uint64_t len = b->n - from + sizeof t;
    if (len > 262144) { rc = vu_fail(err, errlen, VU_E_LIMIT, "seal: the seal block becomes too large"); goto out; }
    wn(t, at - w->end + b->n + sizeof t, 8);
    wjb_put(b, t, 8);
    wn(t + 8, v5_crc(0, b->p + from, len - 16), 4); wn(t + 12, len, 4); memcpy(t + 16, "5LES5LES", 8);
    wjb_put(b, t + 8, 16);
out:
    free(root.p); free(e);
    return rc;
}

/* ---- level 1: behind the content. raw: end of the content with an old seal, without repair bytes. The file is in its old state until all of it is on the disk (7.2). had: repair bytes that it
 * is to have again, in per cent, though it has none now */
static int vsl_put(const char *path, int kind, const uint8_t tail[72], uint64_t raw, int had, const WJBuf *b, char *err, size_t errlen) {
    const int has = kind == VSL_DB ? 0 : w5_fec_pct(path), pct = kind == VSL_DB ? 0 : has ? has : had;
    int rc = VU_OK, left = 0, fd = v9_open(path, (O_RDWR | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return VU_SYS(path);
    if (kind == VSL_DB ? vr_note_put(path, raw, box_g64(tail + 16)) != 0 : mark_begin_as(path, VCK_PROTECT) < 0) { rc = VU_SYS(path); v9_close_fd(fd); return rc; }
    FecKept *kept = has ? fec_keep(path) : NULL;                      /* the content stays as it is */
    if ((has && v9_ftruncate(fd, raw)) || wall(fd, b->p, b->n, raw) || v9_fsync(fd)) {
        rc = VU_SYS(path);
        left = v9_ftruncate(fd, raw) || v9_fsync(fd);
    }
    if (kind != VSL_DB && !pct && !left && hdr_fit(fd) && !rc) rc = VU_SYS(path);      /* the size in the prefix. New repair bytes do that themselves */
    v9_close_fd(fd);
    if (left) { fec_keep_free(kept); return rc; }                     /* a part of a seal stands there: the note says so, and who changes the file next cuts it off */
    if (pct) {                                                        /* also when it failed: the file had some */
        char e[300] = "";
        if (fec_again(path, (uint8_t)pct, kept, raw, e, sizeof e) && !rc) rc = vu_fail(err, errlen, VU_E_IO, "%s: sealed, but its repair bytes could not be made again: %s", path, e);
    }
    fec_keep_free(kept);
    if (kind == VSL_DB) vr_note_done(path); else mark_end();
    return rc;
}

/* ---- level 3: content and seal area, encrypted, into a new file */
static int vsl_aes_fast(void) {                                       /* the processor has instructions for AES and for the checksum of GCM */
#if defined(__x86_64__) && defined(_MSC_VER)                          /* as in kernels/router/chip.c, which has the header for it */
    int r[4];
    __cpuid(r, 1);
    return (r[2] >> 25 & 1) && (r[2] >> 1 & 1);
#elif defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
    return __builtin_cpu_supports("aes") && __builtin_cpu_supports("pclmul");
#elif defined(__APPLE__) && defined(__aarch64__)
    return 1;
#elif defined(__aarch64__) && defined(__linux__)
    return (getauxval(AT_HWCAP) >> 3 & 3) == 3;                       /* HWCAP_AES, HWCAP_PMULL */
#else
    return 0;
#endif
}
/* sel: the block that was made a moment ago: its slots are those of the head. area: what comes behind the first `end` bytes of s, NULL: nothing */
static int vsl_x_write(const VslSrc *s, uint64_t end, const WJBuf *area, const uint8_t *sel, const uint8_t S[32], const VslSeal *o, const char *to, int mode, char *err, size_t errlen) {
    const uint8_t *slots = sel + VSL_FIXED + vsl_up8(v5f_r32(sel + 264));
    const uint32_t sn = v5f_r32(sel + 268), L = VSL_X_HEAD + sn;
    const int cipher = o->cipher ? o->cipher : vsl_aes_fast() ? VSL_AES : VSL_CHACHA;
    const uint64_t total = end + (area ? area->n : 0);
    if (L > VSL_X_MOST || L % 8) return vu_fail(err, errlen, VU_E_LIMIT, "seal: too many receivers");
    uint8_t *head = (uint8_t *)edit_xcalloc(L), *in = (uint8_t *)edit_xmalloc(SEAL_FRAME), *out = (uint8_t *)edit_xmalloc(SEAL_FRAME + SEAL_TAG), more[32], prefix[VSL_X_AT];
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    NewFile w;
    int rc = VU_OK, bad = 0;
    memcpy(head, "VCOLSEAL\2", 9); head[10] = (uint8_t)cipher; head[11] = 16; wn(head + 12, L, 4); wn(head + 80, sel[7], 4); memcpy(head + VSL_X_HEAD, slots, sn);
    if (!c || v9_random_bytes(head + 16, 32) || seal_key(S, head + 16, "vcol-seal-v1 check", head + 48)) { rc = vu_fail(err, errlen, VU_E_OTHER, "it cannot be encrypted"); goto out; }
    if (vsl_read(s, 0, sizeof prefix, in)) { rc = vu_fail(err, errlen, VU_E_IO, "seal: the content cannot be read"); goto out; }
    seal_prefix(prefix, in, VSL_X_AT + L + total + SEAL_TAG * ((total + SEAL_FRAME - 1) / SEAL_FRAME));
    vsl_x_more(prefix, head, L, more);
    if (new_file(&w, to, mode, err, errlen)) { rc = vu_classify(0, err); goto out; }
    bad = new_put(&w, prefix, sizeof prefix) || new_put(&w, head, L);
    for (uint64_t at = 0, k = 0; at < total && !bad; k++) {
        const uint32_t n = total - at < SEAL_FRAME ? (uint32_t)(total - at) : SEAL_FRAME;
        const uint64_t a = at >= end ? 0 : end - at < n ? end - at : n;
        if (a && vsl_read(s, at, a, in)) { rc = vu_fail(err, errlen, VU_E_IO, "seal: the content cannot be read"); bad = 2; break; }
        if (a < n) memcpy(in + a, area->p + (at + a - end), n - a);
        if (!at) vsl_bare(in, a, total);                             /* the file inside says its own size, with its seal. Neither digest nor seal covers that */
        if ((!(k % VSL_FRAMES_KEY) && vsl_x_key(c, 1, cipher, S, head + 16, k / VSL_FRAMES_KEY)) || vsl_x_frame(c, 1, more, k, at + n == total, in, n, out)) { rc = vu_fail(err, errlen, VU_E_OTHER, "it cannot be encrypted"); bad = 2; break; }
        bad = new_put(&w, out, n + SEAL_TAG) != 0;
        at += n;
    }
    if (new_done(&w, bad, err, errlen) && !rc) rc = vu_classify(0, err);
out:
    EVP_CIPHER_CTX_free(c);
    OPENSSL_cleanse(in, SEAL_FRAME);
    free(head); free(in); free(out);
    return rc;
}

static void vsl_now(const WJBuf *b, uint32_t kib, int level, VslInfo *now);
/* an image that was never on the disk, into a .vcolx. Only encrypted bytes are written, and `to` is the old file or the whole new one */
int vsl_shut(const uint8_t *image, uint64_t n, const VslSeal *o, uint64_t number, const uint8_t id[16], const char *to, char *err, size_t errlen) {
    VU_ERR;
    VslSrc s = {-1, image, NULL, n};
    VslMake m;
    VslWhat w;
    WJBuf b = {NULL, 0, 0};
    uint32_t kib = 0;
    if (!image || !o || !to || !number || !o->nkeys) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    memset(&m, 0, sizeof m);
    m.number = number; memcpy(m.id, id, 16);
    uint8_t *S = (uint8_t *)vsl_secret(32);
    int rc = !S || v9_random_bytes(S, 32) ? vu_fail(err, errlen, VU_E_OTHER, "no memory or no random numbers") : vsl_what(&s, n, 0, &w, err, errlen);
    if (!rc) rc = vsl_area(&s, &w, n, &m, S, o, &b, &kib, err, errlen);
    if (!rc) rc = vsl_x_write(&s, n, &b, b.p + b.n - v5f_r32(b.p + b.n - 12), S, o, to, 0600, err, errlen);
    if (!rc) {
        VslInfo now;
        char e[300];
        memset(&now, 0, sizeof now);
        vsl_now(&b, kib, 3, &now);
        (void)vsl_known(to, &now, VSL_PUT, e, sizeof e);              /* an older copy of the file is then refused on this computer. The file is written: that this list cannot be is no error of it */
        if (o->now) *o->now = now;
    }
    vsl_secret_free(S, 32);
    free(b.p);
    return rc;
}

/* ---- level 2 (12): everything but the data of the chunks is encrypted in its place. The chunks stay as they are: packed, and of no use to who does not know what they are */
static int vsl_copy_out(const VslSrc *s, uint64_t end, const char *out, int mode, char *err, size_t errlen);
typedef struct { uint64_t a, z; } VslSpan;
typedef struct { VslSpan *p; uint64_t n, cap; } VslSpans;
static int vsl_span_order(const void *x, const void *y) { const VslSpan *a = (const VslSpan *)x, *b = (const VslSpan *)y; return a->a < b->a ? -1 : a->a > b->a; }
static int vsl_span_image(VslSpans *l, const VslSrc *s, uint64_t off, uint64_t len, char *err, size_t errlen) {      /* the data of its chunks */
    V5File *f = v5_open_part(s->fd, s->map, s->size, off, len, 2 | V5_KNOWS, err, errlen);
    if (!f) return VU_E_CORRUPT;
    for (uint32_t k = 0; k < f->np; k++) {
        const v5f_Part *p = &f->parts[k];
        if (p->blobs >= p->len) continue;
        if (l->n == l->cap) { l->cap = l->cap * 2 + 64; l->p = (VslSpan *)conv_xrealloc(l->p, (size_t)l->cap * sizeof *l->p); }
        l->p[l->n++] = (VslSpan){off + p->off + p->blobs, off + p->off + p->len};
    }
    v5_close(f);
    return VU_OK;
}
/* of all images that the content names. What it does not name (what was deleted, lists, pages) is encrypted with the rest: nothing is forgotten in the open */
static int vsl_spans(const char *path, const VslSrc *s, const VslWhat *w, VslSpans *l, char *err, size_t errlen) {
    int rc = VU_OK;
    if (w->kind == VSL_IMAGE) rc = vsl_span_image(l, s, 0, w->last, err, errlen);
    else if (w->kind == VSL_BOX) {
        W5Trailer t;
        if (w5box_trailer(path, &t, err, errlen)) return VU_E_CORRUPT;
        for (uint32_t k = 0; k < t.nseg && !rc; k++) rc = vsl_span_image(l, s, t.seg[k].off, t.seg[k].len, err, errlen);
        w5box_trailer_free(&t);
    } else {
        VReg *r = vr_load(path, 0, err, errlen);
        if (!r) return vu_classify(0, err);
        if (!(rc = vr_all(r, 1, err, errlen)))
            for (uint32_t d = 0; d < r->ndb; d++) for (uint32_t t = 0; t < r->db[d].nt; t++) for (uint32_t k = 0; k < r->db[d].t[t].nseg && !rc; k++) {
                const W5Seg *g = &r->db[d].t[t].seg[k];
                rc = g->reserved ? vu_fail(err, errlen, VU_E_CONFLICT, "%s: it changed while it was being cleaned: begin again", path) : vsl_span_image(l, s, g->off, g->len, err, errlen);
            }
        vr_free(r);
    }
    if (rc) return rc;
    if (l->n) qsort(l->p, (size_t)l->n, sizeof *l->p, vsl_span_order);
    for (uint64_t k = 0; k < l->n; k++) if (l->p[k].z > w->last || (k && l->p[k].a < l->p[k - 1].z)) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: two chunks lie in the same place", path);
    return VU_OK;
}
/* the file without a seal and without repair bytes, in its place, with its seal at the end. The caller sees to it that this can be taken back (a journal, or it is a copy). A file of a set keeps
 * its salt and its partition id readable (bytes 256 .. 320): they say to which set it belongs and which number it has, and nothing else. w: becomes what stands on
 * the disk; area: as in vsl_area */
static int vsl_hide(const char *path, VslWhat *w, VslMake *m, const uint8_t S[32], const VslSeal *o, WJBuf *area, uint32_t *kib, char *err, size_t errlen) {
    uint32_t nown = VCOL_HDR_PREFIX_LEN;
    uint8_t salt[32], first[32], own[VCOL_HDR_BLOCK], *key = (uint8_t *)vsl_secret(32), *b = NULL, *out = NULL;
    uint64_t n = 0, nr = 0, span = 0, at = 0;
    VslEnt *e = NULL;
    uint8_t *same = NULL;
    VslSpans l = {NULL, 0, 0};
    WJBuf hid = {NULL, 0, 0};
    VslSrc s;
    int fd = -1, rc = vsl_src_open(&s, path, err, errlen);
    if (rc) { vsl_secret_free(key, 32); return rc; }
    if ((rc = vsl_spans(path, &s, w, &l, err, errlen))) goto out;
    if (s.map) { v9_munmap((void *)(uintptr_t)s.map, (size_t)s.size); s.map = NULL; }      /* it is written to now */
    if (!key || v9_random_bytes(salt, 32) || vsl_hid_key(S, salt, key)) { rc = vu_fail(err, errlen, VU_E_OTHER, "seal: no key for the structure"); goto out; }
    if ((fd = v9_open(path, (O_RDWR | O_CLOEXEC) | O_BINARY)) < 0) { rc = VU_SYS(path); goto out; }
    uint8_t h[VSL_HID_HEAD] = {'H', 'I', 'D', '5', 1};
    memcpy(h + 24, salt, 32);
    wjb_put(&hid, h, sizeof h);
    e = vsl_cover(w->last, &n);
    same = vsl_keep_same(m->keeps, m->keep, e, n, 1);
    b = (uint8_t *)edit_xmalloc(VSL_PIECE + 32); out = (uint8_t *)edit_xmalloc(VSL_PIECE + 32);
    for (uint64_t k = 0; k < n && !rc; k++) {
        const uint64_t off = e[k].off, stop = off + e[k].len;
        if (k && same[k]) {                                           /* nothing but data of chunks, and nobody has touched it: it has its hash */
            uint64_t a = at, j = span;
            while (a < stop) {
                while (j < l.n && l.p[j].z <= a) j++;
                if (j == l.n || l.p[j].a > a) break;
                a = l.p[j].z;
            }
            if (a >= stop) { at = a; span = j; continue; }
        }
        if (vsl_read(&s, off, e[k].len, b)) { rc = vu_fail(err, errlen, VU_E_IO, "seal: the content cannot be read: %s", vfi_why()); break; }
        if (!k) {                                                     /* the prefix that everybody can read says less from now on; the old one goes to the list of the hidden pieces */
            at = vcol_hdr_at(b);
            if (vcol_hdr_ident(b)) nown = VCOL_HDR_BLOCK;
            memcpy(own, b, nown);
            memset(own + VCOL_OFF_SIZE, 0, 8); memset(own + VCOL_OFF_HDR_ECC, 0, 48);
            b[VCOL_OFF_FLAGS] = (uint8_t)((b[VCOL_OFF_FLAGS] & ~VCOL_F_ENC) | VCOL_F_ENC_PLAN);
            memset(b + VCOL_OFF_TYPES, 0, VCOL_HDR_PREFIX_LEN - VCOL_OFF_TYPES);
            if (vcol_hdr_ident(b)) { memset(b + VCOL_OFF_UID, 0, VCOL_UID_LEN); if (hdr_uid_make(b, at)) { rc = vu_fail(err, errlen, VU_E_IO, "no random bytes"); break; } }      /* the first hash of a file tells something about what was in it: outside stands another uid */
            hdr_digest(b, at, first);
            memcpy(b + VCOL_OFF_HDR_SHA, first, sizeof first);
            if (wall(fd, b, at, 0)) { rc = VU_SYS(path); break; }
        }
        while (at < stop && !rc) {                                    /* what is no data of a chunk, one region after the other */
            while (span < l.n && l.p[span].z <= at) span++;
            if (span < l.n && l.p[span].a <= at) { at = l.p[span].z; continue; }
            const uint64_t to = span < l.n && l.p[span].a < stop ? l.p[span].a : stop, len = to - at;
            uint8_t x[VSL_HID_ONE] = {0};
            wn(x, at, 8); wn(x + 8, len, 8);
            if (nr == UINT32_MAX || hid.n + sizeof x > 1ull << 30) rc = vu_fail(err, errlen, VU_E_LIMIT, "seal: too many pieces to hide");
            else if (vsl_hid_region(1, key, nr, at, len, first, b + (at - off), out, x + 16)) rc = vu_fail(err, errlen, VU_E_OTHER, "it cannot be encrypted");
            else if (wall(fd, out, len, at)) rc = VU_SYS(path);
            else { memcpy(b + (at - off), out, (size_t)len); wjb_put(&hid, x, sizeof x); nr++; }
            at = to;
        }
        if (!k) vsl_blank(b, e[k].len);
        v9_sha256(b, e[k].len, e[k].h);
    }
    if (rc) goto out;
    {
        uint8_t x[VCOL_HDR_BLOCK + VSL_HID_TAG];
        if (nown == VCOL_HDR_BLOCK) hid.p[4] = 2;
        if (vsl_hid_region(1, key, nr, 0, nown, first, own, x, x + nown)) { rc = vu_fail(err, errlen, VU_E_OTHER, "it cannot be encrypted"); goto out; }
        wjb_put(&hid, x, nown + VSL_HID_TAG);
    }
    wn(hid.p + 8, nr, 4);
    if (vsl_read(&s, w->last - 72, 72, w->tail)) { rc = vu_fail(err, errlen, VU_E_IO, "seal: the content cannot be read"); goto out; }
    m->hid = &hid; m->e = e; m->n = n;
    rc = vsl_area(&s, w, w->end, m, S, o, area, kib, err, errlen);
    m->hid = NULL; m->e = NULL;
    if (!rc && (wall(fd, area->p, area->n, w->end) || hdr_fit(fd) || v9_fsync(fd))) rc = VU_SYS(path);
out:
    if (fd >= 0) v9_close_fd(fd);
    vsl_src_close(&s);
    if (b) OPENSSL_cleanse(b, VSL_PIECE + 32);
    free(b); free(out); free(e); free(l.p); free(hid.p); free(same);
    vsl_secret_free(key, 32);
    return rc;
}
/* what was written is read back: every byte against its seal, then every value through the view. few: only the ends and what it takes to open its tables */
static int vsl_hide_try(const char *path, const uint8_t S[32], int few, char *err, size_t errlen) {
    const VslOpen all = {.quick = few};
    VslSrc s;
    VslSeen z = {0};
    VslInfo i;
    VslView *v = NULL;
    uint8_t want[32];
    char *name = NULL;
    memset(&i, 0, sizeof i);
    int rc = vsl_src_open(&s, path, err, errlen);
    if (rc) return rc;
    if (!(rc = vsl_seen(&s, s.size, &z, err, errlen)) && !z.b) rc = vu_fail(err, errlen, VU_E_IO, "seal: what was written is not there");
    if (!rc) { v9_sha256(z.st, VSL_ST, want); rc = vsl_judge(&s, &z, NULL, want, &all, &i, err, errlen); }
    if (!rc) rc = vsl_view_new(&s, NULL, &z, S, &v, err, errlen);
    if (!rc) { const uint64_t end = v->end; if (!(rc = vsl_view_name(path, v, &name, err, errlen))) rc = few ? vsl_opens(name, z.st[16], err, errlen) : vsl_sound(name, z.st[16], end, err, errlen); }
    vsl_unmount(name);
    vfi_clean(err);
    vsl_seen_free(&z);
    vsl_src_close(&s);
    return rc;
}
/* 1: nobody has this file open (sys_alone); the caller has it neither. Who has it now gets some seconds to finish: most readers are done by then, and a copy costs more. 0: somebody still has it,
 * or the system cannot say. The clean-up of this program and what it keeps open for speed do not wait for themselves: they were told of the writer when it took its lock */
static int vsl_unread(const char *path) {
    const double end = mono_now() + VSL_READERS_MS / 1000.0;
    for (int k = 0;; k++) {
        const int alone = sys_alone(path);
        if (alone) return alone > 0;
        if (mono_now() >= end || (lock_stop && __atomic_load_n(lock_stop, __ATOMIC_RELAXED))) return 0;
        v9_sleep_ms(k < 10 ? 5 : 50);
    }
}
/* ---- a file whose old seal and repair bytes are off, hidden under the journal of a change. Who opens it from now on sees the state before (utils/os/vfile.h). Who had it open already may have it
 * mapped, and must not see it change under their eyes: then the new form is made in a copy, which takes the name. pct: the repair bytes that it is to have */
static int vsl_hide_put(const char *path, VslWhat *w, VslMake *m, const uint8_t S[32], const VslSeal *o, int pct, WJBuf *area, uint32_t *kib, char *err, size_t errlen) {
    char *tmp = NULL;
    int rc = VU_OK;
    vun_secret();
    if (!m->place && !vsl_unread(path)) {
        VslSrc s;
        if (!(tmp = tmp_name(path, "change"))) return vu_fail(err, errlen, VU_E_OTHER, "no random bytes for a file name");
        if (!(rc = vsl_src_open(&s, path, err, errlen))) { rc = vsl_copy_out(&s, w->end, tmp, mode_of(path), err, errlen); vsl_src_close(&s); }
    }
    const char *at = tmp ? tmp : path;
    if (!rc) rc = vsl_hide(at, w, m, S, o, area, kib, err, errlen);
    if (!rc) rc = vsl_hide_try(at, S, m->keep != NULL, err, errlen);
    if (!rc && pct && fec_add_held(at, (uint8_t)pct, err, errlen)) rc = VU_E_IO;
    if (tmp) {
        if (!rc && rename_held(tmp, path)) rc = VU_SYS(path);
        if (!rc) { char *d = vu_dir_of(path); v9_fsync_dir(d); free(d); }
        cv_sweep(tmp);
        if (rc) v9_unlink(tmp);
        free(tmp);
    }
    return rc;
}
/* the other way: the file as it was before it was hidden, in its place, under a journal. v: its view, freed here. known: what the change knows of it, or NULL */
static int vsl_reveal(const char *path, VslView *v, uint64_t end, VslKeep *known, char *err, size_t errlen) {
    uint8_t *b = (uint8_t *)edit_xmalloc(VSL_PIECE + 32), own[VCOL_HDR_BLOCK]; const uint32_t nown = v->nown;
    int rc = VU_OK, fd = v9_open(path, (O_RDWR | O_CLOEXEC) | O_BINARY);
    if (fd < 0) rc = VU_SYS(path);
    memcpy(own, v->own, sizeof own);
    for (uint64_t q = 0; known && q < v->nr; q++) { const uint64_t j = r64(v->hid + VSL_HID_HEAD + VSL_HID_ONE * q) / VSL_PIECE; if (j < known->n) known->done[j] = 1; }      /* the view compares these; nobody else is at the file yet */
    for (uint64_t q = 0, k = 0, have = UINT64_MAX; q < v->nr && !rc; q++) {
        const uint8_t *x = v->hid + VSL_HID_HEAD + VSL_HID_ONE * q;
        const uint64_t off = r64(x), len = r64(x + 8);
        k = off / VSL_PIECE;
        if (k != have) { if (vsl_view_load(v, k, b)) { rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s", vfi_why()); break; } have = k; }      /* read before anything of this piece is written */
        if (wall(fd, b + (off - v->e[k].off), len, off)) rc = VU_SYS(path);
    }
    vsl_view_free(v);
    if (!rc && (wall(fd, own, nown, 0) || v9_ftruncate(fd, end) || hdr_fit(fd) || v9_fsync(fd))) rc = VU_SYS(path);      /* the salt behind the prefix is that of now */
    if (fd >= 0) v9_close_fd(fd);
    OPENSSL_cleanse(b, VSL_PIECE + 32);
    free(b);
    return rc;
}

/* the seal goes, and with it what stands behind the content. back: repair bytes that were there are made again; else the file has none and says so */
static int vsl_cut(const char *path, int db, uint64_t end, int back, char *err, size_t errlen) {
    const int pct = db ? 0 : w5_fec_pct(path);
    if (!db && mark_begin_as(path, VCK_PROTECT) < 0) return VU_SYS(path);
    FecKept *had = pct && back ? fec_keep(path) : NULL;
    int rc = VU_OK, fd = v9_open(path, (O_RDWR | O_CLOEXEC) | O_BINARY);
    if (fd < 0 || v9_ftruncate(fd, end)) rc = VU_SYS(path);           /* one step: the seal is there or it is not */
    if (!rc && !db && !(pct && back) && hdr_fit(fd)) rc = VU_SYS(path);      /* the prefix gives the size without the seal, and no repair bytes any more */
    if (!rc && v9_fsync(fd)) rc = VU_SYS(path);
    if (fd >= 0) v9_close_fd(fd);
    if (pct && back && !rc && fec_again(path, (uint8_t)pct, had, end, err, errlen)) rc = VU_E_IO;
    fec_keep_free(had);
    if (!db) {
        mark_end();
        if (pct && !back) { char no[300]; vck_done(path, no, sizeof no); }      /* they are gone on purpose: the journal of the change has them */
    }
    return rc;
}

/* ---- the journal of a change that is made to a file where it stands (utils/os/vfile.h) */
/* the file and what lies beside it and says something about its state. The caller has its lock, so <file>.lock is there */
static int vsl_guard(VunChange *u, const char *path, char *err, size_t errlen) {
    static const char *const by[] = {".lock", ".commit", ".wal", ".wal.new", ".ckpt", ".ckpt.new"};
    if (!u) return VU_OK;                                             /* in the change that is open already */
    int rc = vun_file(u, path, 1, err, errlen);
    for (size_t k = 0; k < sizeof by / sizeof *by && !rc; k++) {
#ifndef _WIN32
        if (k == 1) continue;                                         /* only there the mark has a file of its own */
#endif
        char *p = vu_join(path, by[k]);
        rc = vun_file(u, p, 0, err, errlen);
        free(p);
    }
    return rc;
}
/* *u: NULL when such a change is open already: then its owner takes back or keeps */
static int vsl_journal(const char *path, VunChange **u, char *err, size_t errlen) {
    *u = NULL;
    if (vun_open()) return vun_has(path) ? VU_OK : vu_fail(err, errlen, VU_E_BUSY, "%s: this program is changing another sealed file: one at a time", path);
    return vun_begin(path, u, err, errlen);
}
static int vsl_journal_end(VunChange *u, int rc, char *err, size_t errlen) {
    if (!u) return rc;
    if (!rc) return vun_commit(u, err, errlen);
    char e[300] = "";
    if (vun_rollback(u, e, sizeof e)) VCOL_LOG_ERROR(VCOL_SUB_SEAL, "a change could not be taken back now, and will be when the file is opened next: %s", e);
    return rc;
}

static int vsl_seal_ok(const char *path, const VslSeal *o, char *err, size_t errlen) {
    if (!path || !o || vt_is(path)) return vu_fail(err, errlen, VU_E_ARG, "a path of a file is needed, not a table inside one");
    const int hide = o->level == 3, set = plk_is_name(path);
    if (set && o->level > 2) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: a set is sealed in its place; --hide-structure hides its lookup file and the structure of its files", path);
    if (o->each && o->level == 2) return vu_fail(err, errlen, VU_E_ARG, "the files of a hidden set have one proof, in its lookup file: they cannot be checked alone (--each)");
    if (o->each && !set) return vu_fail(err, errlen, VU_E_ARG, "a proof in each file (--each) is for a set, by the name of its lookup file (*%s)", PLK_EXT);
    if (o->level < 0 || o->level > 3 || o->cipher < VSL_AUTO || o->cipher > VSL_AES || (hide && !o->out) || (!hide && o->out)) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    if (!o->nkeys || !o->keys || (o->nto && !o->to)) return vu_fail(err, errlen, VU_E_ARG, "sealed by whom? A password or a private key is needed");
    if (o->nkeys > 8 || o->nto > 8) return vu_fail(err, errlen, VU_E_LIMIT, "a seal has at most 8 keys and 8 receivers");
    if (o->nto && o->level < 2) return vu_fail(err, errlen, VU_E_ARG, "a seal alone hides nothing, so it is for nobody in particular: receivers belong to --hide and --hide-structure");
    uint32_t pw = 0, priv = 0;
    for (uint32_t k = 0; k < o->nkeys; k++) {
        const VslKey *q = o->keys[k];
        if (!q || q->kind == VSL_PUBLIC) return vu_fail(err, errlen, VU_E_ARG, "a public key only checks: the private one seals");
        if (q->kind == VSL_PASSWORD) { pw++; if (q->pwn < 8) return vu_fail(err, errlen, VU_E_ARG, "a password for a seal has 8 bytes or more: whoever has the file can try as many as they like"); }
        else priv++;
        for (uint32_t j = 0; j < k; j++) if (q->kind == VSL_PRIVATE && o->keys[j]->kind == VSL_PRIVATE && !memcmp(q->fp, o->keys[j]->fp, 32)) return vu_fail(err, errlen, VU_E_ARG, "the same key twice");
    }
    if (pw > 4 || pw + o->nto > 8) return vu_fail(err, errlen, VU_E_LIMIT, "a seal has at most 4 passwords, and 8 passwords and receivers together");
    for (uint32_t k = 0; k < o->nto; k++) if (!o->to[k] || o->to[k]->kind == VSL_PASSWORD) return vu_fail(err, errlen, VU_E_ARG, "a receiver is a public key");
    if (o->nto && !priv) return vu_fail(err, errlen, VU_E_ARG, "everybody can encrypt for a receiver, who has to know from whom it comes: a private key is needed too");
    if (o->level > 1 && !pw && !o->nto) return vu_fail(err, errlen, VU_E_ARG, "hidden for whom? A password or a receiver is needed");
    size_t n = o->nto * 65 + 16;
    for (int k = 0; k < 2; k++) {
        const char *t = k ? o->note : o->file;
        if (!t) continue;
        WJBuf b = {NULL, 0, 0};
        wjb_put(&b, "x=", 2); wjb_put(&b, t, strlen(t)); wjb_put(&b, "\n", 1);
        const int ok = !strchr(t, '\n') && b.n < 4096 && sig5_names(b.p, b.n);
        n += (size_t)b.n + 8;
        free(b.p);
        if (!ok) return vu_fail(err, errlen, VU_E_ARG, "a name or a note in a seal is one line of UTF-8 without control characters");
    }
    if (n > 4096) return vu_fail(err, errlen, VU_E_LIMIT, "names, note and receivers have more than 4096 bytes together");
    V9Stat st;
    if (v9_stat(path, &st)) return VU_SYS(path);                      /* no lock file for something that is not there */
    if (!V9_ISREG(st.st_mode)) return vu_fail(err, errlen, VU_E_ARG, "%s: not a file", path);
    if (set) return VU_OK;
    if (vsl_x_is(path)) return vu_fail(err, errlen, VU_E_ARG, "%s: it is encrypted already", path);
    if (cln_of_set(path)) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: a file of a set: seal the set, by the name of its lookup file (*%s)", path, PLK_EXT);
    if (hide && !strcmp(path, o->out)) return vu_fail(err, errlen, VU_E_ARG, "the new file needs another name");
    if (hide && vcol_name_free(o->out, err, errlen)) return VU_E_ARG;
    if (hide && !o->replace && vu_exists(o->out) == 1) return vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", o->out);
    return VU_OK;
}
static int vsl_lock(const char *path, int db, W5Lock *l, char *err, size_t errlen) {
    l->fd = l->mutex = -1;
    seal_pass++;
    int rc = db ? vt_take_lock(path, l, err, errlen) : lock_both(path, l, LOCK_MS, err, errlen);
    seal_pass--;
    if (rc) l->fd = l->mutex = -1;
    return !rc ? VU_OK : db ? rc : vu_classify(0, err);
}
/* the state has to be the last thing in the file, but for the seal */
static int vsl_whole(const char *path, const VslSrc *s, int db, const VslSeen *z, char *err, size_t errlen) {
    if (!db) return VU_OK;                                            /* the lock has cut off what a dead writer left */
    const uint64_t end = vr_end(s->fd, path);
    return end == z->end && s->size == z->all ? VU_OK : vu_fail(err, errlen, VU_E_CORRUPT, "%s: a commit did not end: vcol repair --fix first", path);
}
/* the new seal in b, for the caller */
static void vsl_now(const WJBuf *b, uint32_t kib, int level, VslInfo *now) {
    VslSeen q = {0};
    if (!now) return;
    q.b = b->p + b->n - v5f_r32(b->p + b->n - 12);
    q.st = q.b + 8; q.attr = q.b + VSL_FIXED; q.an = v5f_r32(q.b + 264); q.pn = v5f_r32(q.b + 272); q.nproofs = q.b[6]; q.kib = kib;
    q.proofs = q.attr + vsl_up8(q.an) + vsl_up8(v5f_r32(q.b + 268));
    vsl_say(&q, level, now);                                          /* q.b is part of b */
    now->proven = now->whole = 1;
    snprintf(now->who, sizeof now->who, "%s", now->fp[0]);
}
/* as: NULL, or number and id that a seal without a predecessor in the file is to have, and how it is made */
static int vsl_again(const char *path, const VslSeal *o, char *err, size_t errlen);
static int vsl_seal_go(const char *path, const VslSeal *o, const VslMake *as, char *err, size_t errlen) {
    if (seal_hides(path)) return o->level == 2 ? vsl_again(path, o, err, errlen) : vu_fail(err, errlen, VU_E_CONFLICT, "%s: its structure is hidden: take the seal off with vcol unseal, and seal it again", path);
    const int db = vr_is(path), had = db ? vr_sealed(path) : seal_there(path);
    uint8_t *S = NULL;
    VslMake m;
    memset(&m, 0, sizeof m);
    m.number = 1;
    VslSrc s = {-1, NULL, NULL, 0};
    VslSeen z = {0};
    VslWhat w;
    VslInfo i;
    WJBuf b = {NULL, 0, 0};
    W5Lock l;
    int rc;
    uint32_t kib = 0;
    if (!had && (rc = cln_before(path, err, errlen))) return rc;      /* deleted and replaced values must not go out with it; the WAL of a database goes into it */
    if ((rc = vsl_lock(path, db, &l, err, errlen))) return rc;
    if (cln_waits(path, err, errlen) > 0) rc = had ? vu_fail(err, errlen, VU_E_CONFLICT, "%s: old values wait in it: take the seal off, vcol fold, and seal it again", path) : vu_fail(err, errlen, VU_E_CONFLICT, "%s: it changed while it was being cleaned: begin again", path);
    if (!rc && db && (rc = vr_waits(path, err, errlen)) > 0) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: it changed while it was being cleaned: begin again", path);
    if (rc || (rc = vsl_src_open(&s, path, err, errlen))) goto out;
    if ((rc = vsl_seen(&s, w5_fec_logical_end_fd(s.fd, s.size), &z, err, errlen)) || (rc = vsl_whole(path, &s, db, &z, err, errlen))) goto out;
    vsl_say(&z, 1, &i);
    if (as) { m = *as; m.keep = vsl_keep_of(m.keeps, 0, path); }
    if (z.b) {
        const VslOpen q = {.keys = o->keys, .nkeys = o->nkeys};
        if ((rc = vsl_judge(&s, &z, NULL, NULL, &q, &i, err, errlen))) {
            if (rc == VU_E_PERM) vu_fail(err, errlen, rc, "%s: it has a seal by somebody else, or with another password: vcol unseal takes it off", path);
            goto out;
        }
        memcpy(m.id, i.id, 16);
        if ((m.number = i.number + 1) == 0) { rc = vu_fail(err, errlen, VU_E_LIMIT, "seal: no higher number is left"); goto out; }
    } else if (!as && v9_random_bytes(m.id, 16)) { rc = vu_fail(err, errlen, VU_E_OTHER, "the system gives no random numbers"); goto out; }
    if (o->was && !m.place) *o->was = i;
    if ((rc = vsl_what(&s, z.end, 0, &w, err, errlen)) || (!z.b && (rc = vsl_fit(path, &w, m.keep, err, errlen)))) goto out;      /* a sealed one was compared just now, every byte */
    if (!(S = (uint8_t *)vsl_secret(32)) || v9_random_bytes(S, 32)) { rc = vu_fail(err, errlen, VU_E_OTHER, "no memory or no random numbers"); goto out; }      /* new with every seal: an old password opens nothing new */
    const int hide = o->level == 3;
    if (o->level == 2) {
        /* in its place: the journal has the old form of what is hidden, which is little, and not of the data of the chunks. In a change it is there already, and the seal and the repair bytes are off */
        const int has = w.kind == VSL_DB ? 0 : w5_fec_pct(path), pct = has ? has : m.pct;
        VunChange *u = NULL;
        vsl_src_close(&s);
        if (!m.place && !(rc = vsl_journal(path, &u, err, errlen)) && !(rc = vsl_guard(u, path, err, errlen))) rc = vsl_cut(path, db, z.end, 0, err, errlen);
        if (!rc) rc = vsl_hide_put(path, &w, &m, S, o, pct, &b, &kib, err, errlen);
        rc = vsl_journal_end(u, rc, err, errlen);
        if (!rc) vsl_now(&b, kib, 1, o->now);
        goto out;
    }
    if ((rc = vsl_area(&s, &w, hide ? z.end : z.all, &m, S, o, &b, &kib, err, errlen))) goto out;
    if (hide) rc = vsl_x_write(&s, z.end, &b, b.p + b.n - v5f_r32(b.p + b.n - 12), S, o, o->out, 0600, err, errlen);
    else {
        const uint64_t raw = z.all;
        vsl_src_close(&s);                                            /* Windows does not cut off what is mapped */
        rc = vsl_put(path, w.kind, w.tail, raw, m.pct, &b, err, errlen);
    }
    if (!rc) vsl_now(&b, kib, hide ? 3 : 1, o->now);
out:
    vsl_src_close(&s);
    vsl_seen_free(&z);
    vsl_secret_free(S, 32);
    free(b.p);
    w5box_unlock(&l);
    return rc;
}
static int vsl_set_seal(const char *path, const VslSeal *o, char *err, size_t errlen);
int vsl_seal(const char *path, const VslSeal *o, char *err, size_t errlen) {
    VU_ERR;
    VlogHook c_ = vlog_in(-1, VCOL_SUB_SEAL, err, errlen);
    int rc_ = vsl_seal_ok(path, o, err, errlen);
    if (!rc_ && !o->out) rc_ = name_change(path, err, errlen);
    if (!rc_) rc_ = plk_is_name(path) ? vsl_set_seal(path, o, err, errlen) : vsl_seal_go(path, o, NULL, err, errlen);
    VLOG_DONE(c_, rc_, path, 0);
    return rc_;
}

/* ================================================================ 10. taking it off */

static int vsl_copy_out(const VslSrc *s, uint64_t end, const char *out, int mode, char *err, size_t errlen) {
    NewFile w;
    uint8_t *b = (uint8_t *)edit_xmalloc(VSL_PIECE);
    int bad = 0, rc = VU_OK;
    if (new_file(&w, out, mode, err, errlen)) { free(b); return vu_classify(0, err); }
    for (uint64_t at = 0; at < end && !bad;) {
        const uint64_t n = end - at < VSL_PIECE ? end - at : VSL_PIECE;
        if (vsl_read(s, at, n, b)) { rc = vu_fail(err, errlen, s->x ? VU_E_CORRUPT : VU_E_IO, s->x ? "encryption: a frame was changed" : "seal: the content cannot be read"); bad = 2; break; }
        if (!at) vsl_bare(b, n, end);
        bad = new_put(&w, b, n) != 0;
        at += n;
    }
    if (new_done(&w, bad, err, errlen) && !rc) rc = vu_classify(0, err);
    if (s->x) OPENSSL_cleanse(b, VSL_PIECE);
    free(b);
    return rc;
}
/* the content as the view has it, every piece compared, and what stands behind it up to `end` (a signature, which the statement names) */
static int vsl_view_out(VslView *v, uint64_t end, const char *out, int mode, char *err, size_t errlen) {
    NewFile w;
    uint8_t *b = (uint8_t *)edit_xmalloc(VSL_PIECE);
    int bad = 0, rc = VU_OK;
    if (new_file(&w, out, mode, err, errlen)) { free(b); return vu_classify(0, err); }
    for (uint64_t at = 0; at < end && !bad;) {
        int64_t n = (int64_t)(end - at < VSL_PIECE ? end - at : VSL_PIECE);
        if (at < v->end) n = vsl_view_pread(v, b, (size_t)n, at);
        else if (vsl_read(&v->s, at, (uint64_t)n, b)) { vfi_why_set("seal: the content cannot be read"); n = -1; }
        if (n <= 0) { rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s", vfi_why()); bad = 2; break; }
        if (!at) vsl_bare(b, (uint64_t)n, end);                       /* with a signature behind it, which a view may not show */
        bad = new_put(&w, b, (uint64_t)n) != 0;
        at += (uint64_t)n;
    }
    if (new_done(&w, bad, err, errlen) && !rc) rc = vu_classify(0, err);
    OPENSSL_cleanse(b, VSL_PIECE);
    free(b);
    return rc;
}
static int vsl_unseal_x(const char *path, const char *out, const VslOpen *o, VslInfo *i, char *err, size_t errlen) {
    VslX *x = NULL;
    VslSeen z = {0};
    VslView *v = NULL;
    int rc = vsl_x_open(path, 0, o, &x, err, errlen);
    if (rc) return rc;
    VslSrc s = {-1, NULL, x, x->size};
    if (!(rc = vsl_seen(&s, s.size, &z, err, errlen)) && !z.b) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: there is no seal in it", path);
    if (!rc) {
        vsl_say(&z, 3, i);
        if (z.kem && !o->nkeys) rc = vu_fail(err, errlen, VU_E_ARG, "%s: whose seal must be in it? The public key of the sender is needed (--from)", path);
        else {
            VslOpen q = *o;
            if (!q.nkeys) { q.keys = q.own; q.nkeys = q.nown; }       /* a password is both */
            q.quick = 1;                                              /* the view compares every piece that goes out */
            rc = vsl_judge(&s, &z, x->S, NULL, &q, i, err, errlen);
        }
    }
    if (!rc) rc = vsl_x_bound(x, &z, i, err, errlen);
    if (!rc) rc = vsl_view_new(&s, &x, &z, NULL, &v, err, errlen);
    if (!rc) { rc = vsl_view_out(v, z.end, out, 0600, err, errlen); vsl_view_free(v); i->whole = !rc; }
    if (rc) i->proven = 0;
    vsl_seen_free(&z);
    vsl_x_close(x);
    return rc;
}
static int vsl_unseal_go(const char *path, const char *out, const VslOpen *o, int force, int replace, VslInfo *i, char *err, size_t errlen) {
    V9Stat st;
    if (v9_stat(path, &st)) return VU_SYS(path);
    const int v = vsl_x_is(path);
    if (v == 1) return vu_fail(err, errlen, VU_E_ARG, "%s: encrypted with a secret file (vcol unseal --secret-file)", path);
    if (v && !out) return vu_fail(err, errlen, VU_E_ARG, "%s: it is encrypted: a name for the new file is needed", path);
    if (out && !strcmp(out, path)) return vu_fail(err, errlen, VU_E_ARG, "the new file needs another name");
    if (out && vcol_name_free(out, err, errlen)) return VU_E_ARG;
    if (out && !replace && vu_exists(out) == 1) return vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", out);
    if (v) return vsl_unseal_x(path, out, o, i, err, errlen);
    const int db = vr_is(path);
    VslSrc s = {-1, NULL, NULL, 0};
    VslSeen z = {0};
    W5Lock l;
    int rc = vsl_lock(path, db, &l, err, errlen);
    if (rc || (rc = vsl_src_open(&s, path, err, errlen))) { if (l.mutex >= 0) w5box_unlock(&l); return rc; }
    const uint64_t end = w5_fec_logical_end_fd(s.fd, s.size), content = w5_content_end_fd(s.fd, s.size);
    rc = vsl_seen(&s, end, &z, err, errlen);
    if (rc == VU_E_CORRUPT && force && content != end) {              /* the block is damaged, but where the content ends it still says: or nobody could ever repair or change this file */
        z.end = content;
        i->sealed = i->level = 1;
        rc = VU_OK;
    } else if (rc) goto out;
    else if (!z.b) { rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s: it has no seal", path); goto out; }
    else vsl_say(&z, 1, i);
    if (!force) {
        VslOpen q = *o;
        q.quick = 1;                                                  /* what is taken off is the seal: whether each value is right, vsl_check says */
        if ((rc = vsl_judge(&s, &z, NULL, NULL, &q, i, err, errlen))) goto out;
    }
    if (z.b && (z.st[17] & VSL_F_HIDDEN)) {
        VslView *w = NULL;
        uint8_t *S = NULL;
        if (force) { rc = vu_fail(err, errlen, VU_E_PERM, "%s: its structure is hidden: without the key nothing is left when the seal goes", path); goto out; }
        if (!(rc = vsl_hid_secret(&z, o, i, &S, err, errlen))) rc = vsl_view_new(&s, NULL, &z, S, &w, err, errlen);
        vsl_secret_free(S, 32);
        if (rc) goto out;
        const int pct = w5_fec_pct(path);
        if (out) { rc = vsl_view_out(w, z.end, out, mode_of(path), err, errlen); vsl_view_free(w); }
        else {
            VunChange *u = NULL;
            rc = vsl_journal(path, &u, err, errlen);
            if (!rc) rc = vsl_guard(u, path, err, errlen);
            if (rc) vsl_view_free(w); else rc = vsl_reveal(path, w, z.end, NULL, err, errlen);
            if (!rc) rc = vsl_sound(path, z.st[16], z.end, err, errlen);      /* is it right? Else the hidden one comes back */
            if (!rc && pct && z.st[16] != VSL_DB && fec_add_held(path, (uint8_t)pct, err, errlen)) rc = VU_E_IO;
            rc = vsl_journal_end(u, rc, err, errlen);
            if (!rc) { char e[300]; vsl_known(path, NULL, VSL_DROP, e, sizeof e); }
        }
    } else if (out) rc = vsl_copy_out(&s, z.end, out, mode_of(path), err, errlen);
    else {
        vsl_src_close(&s);
        rc = vsl_cut(path, db, z.end, 1, err, errlen);
        if (!rc && !force) { char e[300]; vsl_known(path, NULL, VSL_DROP, e, sizeof e); }      /* it had one, and it was taken off on purpose */
    }
out:
    vsl_src_close(&s);
    vsl_seen_free(&z);
    w5box_unlock(&l);
    return rc;
}
static int vsl_set_unseal(const char *path, const char *out, const VslOpen *o, int force, VslInfo *i, char *err, size_t errlen);
int vsl_unseal(const char *path, const char *out, const VslOpen *o, int force, int replace, VslInfo *was, char *err, size_t errlen) {
    VU_ERR;
    static const VslOpen none;
    VslInfo i;
    memset(&i, 0, sizeof i);
    if (!o) o = &none;
    VlogHook c_ = vlog_in(-1, VCOL_SUB_SEAL, err, errlen);
    int rc_ = !path || vt_is(path) ? vu_fail(err, errlen, VU_E_ARG, "a path of a file is needed, not a table inside one") : vsl_open_ok(o, err, errlen);
    if (!rc_ && !force && !o->nkeys && !o->nown) rc_ = vu_fail(err, errlen, VU_E_ARG, "a password or a key is needed");
    if (!rc_ && !out) rc_ = name_change(path, err, errlen);
    if (!rc_) rc_ = plk_is_name(path) ? vsl_set_unseal(path, out, o, force, &i, err, errlen) : vsl_unseal_go(path, out, o, force, replace, &i, err, errlen);
    if (was) *was = i;
    VLOG_DONE(c_, rc_, path, 0);
    return rc_;
}

/* ================================================================ 11. sets (10): the files of a table in partitions and their lookup file
 *
 * One proof for all: the seal in the last record of the lookup file (kind VSL_LOOKUP) names its base, all records before it, and the statement of every file by SHA-256. A file has an index of
 * its own behind its content and no proof (VSL_F_SET), or with `each` one of its own. The list stands where a file has the root page: 40 bytes for each file, its number u64 and the hash. */

static int vsl_set_row(const PlkFile *r) { return !(r->flags & (PLK_FILE_REMOVED | PLK_FILE_COPY)); }      /* 1: a file that is read */
static int vsl_set_lost(const VptSet *s, uint64_t k, int code, char *err, size_t errlen) {
    const PlkFile *r = vpt_frows(s, NULL);
    const uint8_t *nm = NULL;
    if (r[k].name_len) plk_text(s->p, r[k].name_off, r[k].name_len, &nm);
    return vu_fail(err, errlen, code, "%s: file %llu, last known as '%.*s', %s", s->lku, VU_U(k), nm ? (int)r[k].name_len : 0, nm ? (const char *)nm : "",
                   s->f[k].state == VPT_F_MISSING ? "is missing" : s->f[k].state == VPT_F_AHEAD ? "went on without the lookup file" : "is not in the state that the lookup file knows");
}
/* the seal of the lookup file: form, proof, what it is about. S: when it is known already, or NULL. z->b: free with vsl_seen_free */
static int vsl_set_proof(const Plk *p, const VslOpen *o, const uint8_t *S, VslSeen *z, VslInfo *i, char *err, size_t errlen) {
    uint8_t before[32], h[32];
    uint64_t n = 0, at = 0;
    const PlkHead *hd = plk_head(p);
    const uint8_t *b = plk_seal(p, &n, &at, before);
    memset(z, 0, sizeof *z);
    if (!b) return VU_OK;
    z->b = (uint8_t *)edit_xmalloc((size_t)n); z->n = n; z->end = z->at = at;
    memcpy(z->b, b, (size_t)n);
    if (!vsl_parts(z, UINT32_MAX) || z->rn % VSL_LIST) { vsl_seen_free(z); return vu_fail(err, errlen, VU_E_CORRUPT, "seal: the seal in the lookup file is damaged or was changed"); }
    vsl_say(z, 1, i);
    if (!o) return VU_OK;                                             /* taken off by force */
    const int rc = vsl_prove(z, S, o->keys, o->nkeys, o->argon_max_kib, i, err, errlen);
    if (rc) return rc;
    const uint8_t *st = z->st;
    if (st[16] != VSL_LOOKUP || st[17] & ~VSL_F_HIDDEN) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "seal: made by a later version, or for something else");
    const char *what = vsl_bound_parts(z);
    v9_sha256(z->root, z->rn, h); if (memcmp(h, st + 128, 32)) what = "the list of files";
    if (memcmp(hd->sha, st + 96, 32)) what = "the lookup file";
    if (memcmp(before, st + 64, 32) || r64(st + 40) != at || memcmp(hd->set, st + 224, 16) || r64(st + 240) + 1 != hd->state || r64(st + 248)) what = "the log of the lookup file";
    if (what) { i->proven = 0; return vu_fail(err, errlen, VU_E_CORRUPT, "seal: %s was changed", what); }
    return VU_OK;
}
/* the name on the disk of a file of a set, which may be read through its seal under another one; free() */
static char *vsl_disk_name(const char *path) { return vu_dup(path, strcspn(path, (const char[]){VFI_MARK, 0})); }
/* the files against the list, which was proven. keeps: NULL, or they are watched from here on */
static int vsl_set_files(VptSet *s, const VslSeen *z, const VslOpen *o, VslKeeps *keeps, char *err, size_t errlen) {
    uint64_t nf, k = 0;
    const PlkFile *r = vpt_frows(s, &nf);
    const uint64_t count = z->rn / VSL_LIST;
    int rc = VU_OK;
    char e[400];
    for (uint64_t q = 0; q < nf && !rc; q++) {
        if (!vsl_set_row(&r[q])) continue;
        const uint8_t *x = z->root + VSL_LIST * k;
        if (k >= count || r64(x) != q) return vsl_changed("the list of files was", err, errlen);
        k++;
        if (q >= s->nf || s->f[q].state != VPT_F_GOOD || !s->f[q].path) return vsl_set_lost(s, q, VU_E_CORRUPT, err, errlen);
        char *path = vsl_disk_name(s->f[q].path);
        VslSrc c;
        VslSeen y = {0};
        VslInfo i;
        memset(&i, 0, sizeof i);
        if ((rc = vsl_src_open(&c, path, err, errlen))) { free(path); break; }
        if (!(rc = vsl_seen(&c, w5_fec_logical_end_fd(c.fd, c.size), &y, e, sizeof e))) {
            if (!y.b) rc = vu_fail(e, sizeof e, VU_E_CORRUPT, "seal: it has none, though the set was sealed");
            else if (memcmp(y.st + 224, r[q].id, 32) || y.end != r[q].end || (y.st[17] ^ z->st[17]) & VSL_F_HIDDEN) rc = vu_fail(e, sizeof e, VU_E_CORRUPT, "seal: it is another file, or in another state, than the lookup file says");
            else rc = vsl_judge(&c, &y, NULL, x + 8, o, &i, e, sizeof e);
        }
        if (!rc && keeps) rc = vsl_keep_take(&c, &y, path, q, keeps, NULL, e, sizeof e);
        if (rc) vu_fail(err, errlen, rc, "%s: %s", path, e);
        vsl_seen_free(&y);
        vsl_src_close(&c);
        free(path);
    }
    return rc || k == count ? rc : vsl_changed("the list of files was", err, errlen);
}

/* ================================================================ 11a. a set read through its seal
 *
 * The lookup file is held in memory from the moment in which its proof was found right, so what was proven is what is read. It gets a name (utils/os/vfile.h), and whoever opens the set by that
 * name (vpt_open) asks it for every file that it finds: those whose statement is on the proven list get names as well, under which each piece is compared and what is hidden is decrypted.
 *
 * A HIDDEN SET (level 2): every file has its structure hidden, all with one secret S, and the lookup file is encrypted as a whole, in the form of a .vcolx of version 2 whose content is the
 * lookup file with its seal at the end. The slots for S stand in its head. The rows in it speak of the files as they are read, not as they stand on the disk. */

typedef struct { uint8_t *b; uint64_t n; uint8_t S[32]; WJBuf list; char **name; uint32_t nname; pthread_mutex_t mu; } VslSetView;      /* b: the lookup file. list: of its files. name: those that were given out */
static int64_t vsl_sv_pread(void *ctx, void *out, size_t n, uint64_t off) {
    const VslSetView *q = (const VslSetView *)ctx;
    if (off >= q->n) return 0;
    if (n > q->n - off) n = (size_t)(q->n - off);
    memcpy(out, q->b + off, n);
    return (int64_t)n;
}
static void vsl_sv_free(void *ctx) {
    VslSetView *q = (VslSetView *)ctx;
    for (uint32_t k = 0; k < q->nname; k++) { vfi_unmount(q->name[k]); free(q->name[k]); }
    if (q->b) OPENSSL_cleanse(q->b, (size_t)q->n);
    free(q->b); free(q->list.p); free(q->name);
    pthread_mutex_destroy(&q->mu);
    vsl_secret_free(q, sizeof *q);
}
static int vsl_sv_member(void *ctx, const char *path, char **name) {      /* a file that is not on the list is left as it is: the set does not know its key then */
    static const VslOpen few = {.quick = 1};
    VslSetView *q = (VslSetView *)ctx;
    VslSrc s;
    VslSeen z = {0};
    VslInfo i;
    VslView *v = NULL;
    uint8_t h[32];
    char e[400] = "";
    if (vfi_is(path) || vsl_src_open(&s, path, e, sizeof e)) return 0;
    int rc = vsl_seen(&s, w5_fec_logical_end_fd(s.fd, s.size), &z, e, sizeof e), on = 0;
    if (!rc && z.b) {
        v9_sha256(z.st, VSL_ST, h);
        for (uint64_t k = 0; k < q->list.n && !on; k += VSL_LIST) on = !memcmp(q->list.p + k + 8, h, 32);
    }
    memset(&i, 0, sizeof i);
    if (on) {
        if (!(rc = vsl_judge(&s, &z, NULL, h, &few, &i, e, sizeof e)) && !(rc = vsl_view_new(&s, NULL, &z, q->S, &v, e, sizeof e))) {
            if ((rc = vsl_view_sig(v, &z, e, sizeof e))) vsl_view_free(v); else rc = vsl_view_name(path, v, name, e, sizeof e);
        }
        if (rc) VCOL_LOG_WARN(VCOL_SUB_SEAL, "%s: %s", path, e);
    }
    vsl_seen_free(&z);
    vsl_src_close(&s);
    if (!on || rc) return 0;
    pthread_mutex_lock(&q->mu);
    q->name = (char **)conv_xrealloc(q->name, ((size_t)q->nname + 1) * sizeof *q->name);
    q->name[q->nname++] = v9_strdup(*name);
    pthread_mutex_unlock(&q->mu);
    return 1;
}
/* *name: for vpt_open, until vfi_unmount. *z: the seal, proven; vsl_seen_free. S: gets the secret of a hidden set (32 bytes), or NULL */
static int vsl_set_mount(const char *path, const VslOpen *o, char **name, uint8_t *S, VslSeen *z, VslInfo *i, char *err, size_t errlen) {
    VslX *x = NULL;
    VslSrc s = {-1, NULL, NULL, 0};
    Plk *p = NULL;
    *name = NULL;
    memset(z, 0, sizeof *z);
    const int v = vsl_x_is(path);
    if (v == 1) return vu_fail(err, errlen, VU_E_ARG, "%s: encrypted with a secret file (vcol unseal --secret-file)", path);
    int rc = v ? vsl_x_open(path, 0, o, &x, err, errlen) : vsl_src_open(&s, path, err, errlen);
    if (rc) return rc;
    VslSetView *q = (VslSetView *)vsl_secret(sizeof *q);
    if (!q) { vsl_src_close(&s); vsl_x_close(x); return vu_fail(err, errlen, VU_E_OTHER, "out of memory"); }
    pthread_mutex_init(&q->mu, NULL);
    if (x) { s.x = x; s.size = x->size; memcpy(q->S, x->S, 32); if (S) memcpy(S, x->S, 32); }
    q->n = s.size;
    if (s.size > SIZE_MAX - 1 || !(q->b = (uint8_t *)malloc((size_t)s.size + 1))) rc = vu_fail(err, errlen, VU_E_LIMIT, "%s: not enough memory for the lookup file", path);
    else if (vsl_read(&s, 0, s.size, q->b)) rc = vu_fail(err, errlen, x ? VU_E_CORRUPT : VU_E_IO, "%s: %s", path, x ? "encryption: a frame was changed" : "it cannot be read");
    const VfiIo io = {vsl_sv_pread, vsl_sv_free, q, q->n, vsl_sv_member};
    if (!rc && vfi_mount(path, &io, name)) rc = VU_SYS(path);
    if (rc) { vsl_sv_free(q); goto out; }                             /* from here on it belongs to the name */
    if ((rc = plk_open(*name, 0, &p, err, errlen))) goto out;
    VslOpen how = *o;
    if (!how.nkeys) { how.keys = how.own; how.nkeys = how.nown; }     /* a password is both */
    if ((rc = vsl_set_proof(p, &how, x ? x->S : NULL, z, i, err, errlen))) goto out;
    if (!z->b) {
        if (!x) rc = vsl_known(path, i, VSL_TEST, err, errlen);
        if (!rc) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: the set has no seal, or it was changed after it was sealed", path);
    } else if ((z->st[17] & VSL_F_HIDDEN) != (x ? VSL_F_HIDDEN : 0)) rc = vu_fail(err, errlen, VU_E_CORRUPT, "seal: the lookup file is not in the form in which it was sealed");
    else if (x) rc = vsl_x_bound(x, z, i, err, errlen);
    if (!rc) wjb_put(&q->list, z->root, z->rn);
out:
    if (p) plk_close(p);
    if (rc) {
        i->proven = 0;
        vsl_seen_free(z);
        if (*name) vfi_unmount(*name);
        free(*name);
        *name = NULL;
        vfi_clean(err);
    }
    s.x = NULL;
    vsl_src_close(&s);
    vsl_x_close(x);
    return rc;
}
/* name: NULL, or the set gets a name for vpt_open, and what its files hold is compared when it is read */
static int vsl_set_check(const char *path, const VslOpen *o, char **name, VslInfo *i, char *err, size_t errlen) {
    VptSet *s = NULL;
    VslSeen z = {0};
    VslOpen q = *o;
    char *own = NULL;
    int rc = vsl_mend(path, err, errlen);
    if (rc) return rc;
    if (name) q.quick = 1;
    if (!(rc = vsl_set_mount(path, o, &own, NULL, &z, i, err, errlen)) && !(rc = vsl_asked(path, o, i, err, errlen)) && !(rc = vpt_open(own, NULL, &s, err, errlen))) rc = vsl_set_files(s, &z, &q, NULL, err, errlen);
    if (rc) i->proven = i->whole = 0; else i->whole = !q.quick;
    vpt_close(s);
    vsl_seen_free(&z);
    if (!rc && name) *name = own;
    else { if (own) vfi_unmount(own); free(own); }
    vfi_clean(err);
    return rc;
}

/* one file of a set without the seal that it has: one without a proof is what is left of an earlier try or belonged to the seal of the set, and one with a proof goes when one of the keys fits.
 * The repair bytes go with it, or because its structure will be hidden: *pct says what it had */
static int vsl_set_bare(const char *path, int hide, const VslSeal *o, int *pct, char *err, size_t errlen) {
    const int db = vr_is(path);
    VslSrc s = {-1, NULL, NULL, 0};
    VslSeen z = {0};
    W5Lock l;
    int rc = vsl_lock(path, db, &l, err, errlen);
    if (rc) return rc;
    if ((rc = vsl_src_open(&s, path, err, errlen)) || (rc = vsl_seen(&s, w5_fec_logical_end_fd(s.fd, s.size), &z, err, errlen)) || (rc = vsl_whole(path, &s, db, &z, err, errlen))) goto out;
    if (z.b && z.nproofs) {
        const VslOpen q = {.keys = o->keys, .nkeys = o->nkeys, .quick = 1};
        VslInfo i;
        memset(&i, 0, sizeof i);
        if ((rc = vsl_judge(&s, &z, NULL, NULL, &q, &i, err, errlen))) goto out;
    }
    const int has = db ? 0 : w5_fec_pct(path);
    vsl_src_close(&s);                                                /* Windows does not cut off what is mapped */
    if (z.b || (hide && has)) {
        if ((rc = vsl_cut(path, db, z.end, 0, err, errlen))) goto out;
        if (has) *pct = has;
        if (seal_there(path)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: there is a seal behind its seal", path);
    }
out:
    vsl_src_close(&s);
    vsl_seen_free(&z);
    w5box_unlock(&l);
    return rc;
}
/* it gets its index, and with o->each its own proof; hide: its structure is hidden with S. list: gets its 40 bytes */
static int vsl_set_put(const char *path, uint64_t k, const VslMake *as, const VslSeal *o, int hide, const uint8_t *S, int pct, WJBuf *list, char *err, size_t errlen) {
    const int db = vr_is(path);
    VslSrc s = {-1, NULL, NULL, 0};
    VslMake m = *as;
    VslWhat w;
    WJBuf b = {NULL, 0, 0};
    W5Lock l;
    uint8_t x[VSL_LIST];
    uint32_t kib = 0;
    int rc = vsl_lock(path, db, &l, err, errlen);
    if (rc) return rc;
    m.keep = vsl_keep_of(m.keeps, k, path);
    if ((rc = vsl_src_open(&s, path, err, errlen))) goto out;
    if ((rc = vsl_what(&s, w5_fec_logical_end_fd(s.fd, s.size), 0, &w, err, errlen)) || (rc = vsl_fit(path, &w, m.keep, err, errlen))) goto out;
    if (hide) {
        vsl_src_close(&s);
        if (w.last != w.end) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: it has a signature inside: a file of a hidden set cannot have one", path);
        else rc = vsl_hide_put(path, &w, &m, S, o, pct, &b, &kib, err, errlen);
    } else if (!(rc = vsl_area(&s, &w, w.end, &m, S, o, &b, &kib, err, errlen))) {
        vsl_src_close(&s);
        rc = vsl_put(path, w.kind, w.tail, w.end, pct, &b, err, errlen);
    }
    if (rc) goto out;
    memcpy(x, &k, 8);
    v9_sha256(b.p + b.n - v5f_r32(b.p + b.n - 12) + 8, VSL_ST, x + 8);
    wjb_put(list, x, sizeof x);
out:
    vsl_src_close(&s);
    free(b.p);
    w5box_unlock(&l);
    return rc;
}
/* the rows of all files as they are now, in one record. It ends the seal that there was. The content of no file may have changed */
static int vsl_set_rows(VptSet *s, char *err, size_t errlen) {
    uint64_t nf;
    const PlkFile *r = vpt_frows(s, &nf);
    const PlkHead *h = plk_head(s->p);
    PlkLog l;
    int rc = VU_OK;
    plk_log_init(&l);
    plk_log_head(&l, h->next_part, h->limit_bytes, h->limit_rows);    /* as it is: so that there is a record in any case */
    for (uint64_t k = 0; k < nf && k < s->nf && !rc; k++) {
        if (!vsl_set_row(&r[k]) || s->f[k].state != VPT_F_GOOD || !s->f[k].path) continue;
        PlkFile q = r[k];
        if ((rc = vpt_facts(s->f[k].path, &q, err, errlen))) break;
        if (memcmp(q.hash, r[k].hash, 32) || memcmp(q.end_hash, r[k].end_hash, 32)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: it was changed at the same time", s->f[k].path);
        else if (q.size != r[k].size || q.end != r[k].end) { q.state = h->state + 1; q.time = vu_now_ms(); plk_log_put(&l, PLK_SEC_FILES, k, &q, sizeof q); }
    }
    if (rc) { plk_log_free(&l); return rc; }
    return vpt_commit(s, &l, err, errlen);
}
/* the lookup file, sealed and closed, becomes an encrypted one under the same name. sel: the block with its seal, whose slots open it */
static int vsl_set_shut(const char *path, const VslSeal *o, const uint8_t S[32], const WJBuf *sel, char *err, size_t errlen) {
    VslSrc s;
    int rc = vsl_src_open(&s, path, err, errlen);
    if (rc) return rc;
    if (s.map) { v9_munmap((void *)(uintptr_t)s.map, (size_t)s.size); s.map = NULL; }      /* it is replaced now */
    rc = vsl_x_write(&s, s.size, NULL, sel->p, S, o, path, mode_of(path), err, errlen);
    vsl_src_close(&s);
    if (!rc) { char *d = vu_dir_of(path); v9_fsync_dir(d); free(d); }
    return rc;
}
static int vsl_set_seal_go(const char *path, const VslSeal *o, const VslMake *as, char *err, size_t errlen) {
    const VptOpen how = {VPT_WRITE, 0};
    const int hide = o->level == 2;
    VptSet *s = NULL;
    VslSeen z = {0};
    VslInfo i;
    VslMake m;
    WJBuf list = {NULL, 0, 0}, b = {NULL, 0, 0};
    uint8_t *S = NULL, st[VSL_ST];
    int *pct = NULL;
    uint64_t nf;
    uint32_t kib = 0;
    memset(&i, 0, sizeof i); memset(&m, 0, sizeof m);
    seal_pass++;                                                      /* the lock of the set and those of its files, one after the other */
    const VslOpen q = {.keys = o->keys, .nkeys = o->nkeys};
    int rc = vpt_open(path, NULL, &s, err, errlen);                   /* only to read: what opens it for writing may put something into the log, and that ends the seal */
    if (rc) goto out;
    if ((rc = vsl_set_proof(s->p, &q, NULL, &z, &i, err, errlen))) { if (rc == VU_E_PERM) vu_fail(err, errlen, rc, "%s: it has a seal by somebody else, or with another password: vcol unseal takes it off", path); goto out; }
    vpt_close(s); s = NULL;
    if ((rc = vpt_open(path, &how, &s, err, errlen))) goto out;
    if (z.b) {
        if ((rc = vsl_set_files(s, &z, &q, NULL, err, errlen))) goto out;      /* under the lock of the set. Nothing that was changed gets a new seal */
        memcpy(m.id, i.id, 16);
        m.number = i.number + 1;
    } else if (as) m = *as;
    else { m.number = 1; if (v9_random_bytes(m.id, 16)) { rc = vu_fail(err, errlen, VU_E_OTHER, "the system gives no random numbers"); goto out; } }
    if (o->was && !m.place) *o->was = i;
    if ((rc = vpt_clean(s, err, errlen))) goto out;                   /* old values must not go out with it */
    const PlkFile *r = vpt_frows(s, &nf);
    if (plk_head(s->p)->old && !plk_rotation(s->p, 0, NULL, NULL, NULL) && ((rc = vsl_set_rows(s, err, errlen)))) goto out;      /* the seal is over a lookup file of today */
    r = vpt_frows(s, &nf);
    if (plk_rotation(s->p, 0, NULL, NULL, NULL)) { rc = vu_fail(err, errlen, VU_E_BUSY, "%s: a file is getting a new salt and is not here: nothing was sealed", path); goto out; }
    for (uint64_t k = 0; k < nf && !rc; k++) {
        if (vsl_set_row(&r[k])) { if (k >= s->nf || s->f[k].state != VPT_F_GOOD || !s->f[k].path) rc = vsl_set_lost(s, k, VU_E_NOTFOUND, err, errlen); }
        else if (hide && k < s->nf && s->f[k].path && (r[k].flags & PLK_FILE_COPY)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: a copy of a file of the set, which would stay readable: move it away first", s->f[k].path);
    }
    if (rc) goto out;
    if (!(S = (uint8_t *)vsl_secret(32)) || v9_random_bytes(S, 32)) { rc = vu_fail(err, errlen, VU_E_OTHER, "no memory or no random numbers"); goto out; }      /* one for all: with each it goes into the slots of every file */
    if (z.b && (rc = vsl_set_rows(s, err, errlen))) goto out;         /* the old seal ends before the first file changes */
    m.bare = !o->each;
    r = vpt_frows(s, &nf);
    pct = (int *)edit_xcalloc((size_t)(nf + 1) * sizeof *pct);
    for (uint64_t k = 0; k < nf; k++) {
        if (!vsl_set_row(&r[k])) continue;
        vpt_drop(&s->f[k]);                                           /* its handles: Windows does not cut off what is mapped */
        const VslKeep *known = vsl_keep_of(m.keeps, k, s->f[k].path);
        if (known) pct[k] = known->pct;
        if ((rc = vsl_set_bare(s->f[k].path, hide, o, &pct[k], err, errlen))) goto out;      /* the journal takes back what the others lost */
    }
    if (hide) {                                                       /* their rows while they can be read: as they will be read through the seal */
        if ((rc = vsl_set_rows(s, err, errlen))) goto out;
        r = vpt_frows(s, &nf);
    }
    for (uint64_t k = 0; k < nf; k++) {
        if (!vsl_set_row(&r[k])) continue;
        m.part = r[k].id;
        if ((rc = vsl_set_put(s->f[k].path, k, &m, o, hide, S, pct[k], &list, err, errlen))) goto out;
    }
    if (list.n > UINT32_MAX) { rc = vu_fail(err, errlen, VU_E_LIMIT, "%s: too many files for one seal", path); goto out; }
    if (!hide && (rc = vsl_set_rows(s, err, errlen))) goto out;
    const PlkHead *h = plk_head(s->p);
    m.part = NULL;
    vsl_statement(st, VSL_LOOKUP, hide ? VSL_F_HIDDEN : 0, &m);
    wn(st + 40, plk_size(s->p), 8);                                   /* where the record with the seal will begin */
    plk_chain_now(s->p, st + 64);
    memcpy(st + 96, h->sha, 32);
    v9_sha256(list.n ? list.p : (const uint8_t *)"", list.n, st + 128);
    memcpy(st + 224, h->set, 16); wn(st + 240, h->state, 8);
    if ((rc = vsl_make(o, S, st, &list, &b, &kib, err, errlen))) goto out;
    PlkLog l;
    plk_log_init(&l);
    if (plk_log_seal(&l, b.p, b.n)) { plk_log_free(&l); rc = vu_fail(err, errlen, VU_E_LIMIT, "%s: too many files for one seal", path); goto out; }
    if ((rc = plk_commit(s->p, &l, err, errlen))) goto out;
    if (o->now) {
        vsl_seen_free(&z);
        const VslOpen back = {.keys = o->keys, .nkeys = o->nkeys};
        rc = vsl_set_proof(s->p, &back, o->nto ? NULL : S, &z, o->now, err, errlen);      /* what stands there now, with its proof */
        o->now->argon_kib = kib; o->now->whole = !rc;
    }
    if (!rc && hide) { vpt_close(s); s = NULL; rc = vsl_set_shut(path, o, S, &b, err, errlen); }      /* the journal keeps other writers away */
out:
    vpt_close(s);
    seal_pass--;
    vsl_seen_free(&z);
    vsl_secret_free(S, 32);
    free(list.p); free(b.p); free(pct);
    return rc;
}
/* back: the repair bytes of its files are made again; else the caller does it, when they have their new seal */
static int vsl_set_unseal_go(const char *path, const VslOpen *o, int force, int back, VslInfo *i, char *err, size_t errlen) {
    const VptOpen how = {VPT_WRITE, 0};
    VptSet *s = NULL;
    VslSeen z = {0};
    uint64_t off = 0;
    seal_pass++;
    int had = 0, rc = vpt_open(path, NULL, &s, err, errlen);          /* as in vsl_set_seal: the proof first */
    if (!rc) {
        had = plk_seal(s->p, NULL, NULL, NULL) != NULL;
        rc = vsl_set_proof(s->p, force ? NULL : o, NULL, &z, i, err, errlen);
        if (rc == VU_E_CORRUPT && force) rc = VU_OK;                  /* damaged: it ends with the next record all the same */
    }
    if (!rc && !had && !force) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s: the set has no seal (--force takes off what an interrupted seal left on its files)", path);
    vpt_close(s); s = NULL;
    if (!rc) rc = vpt_open(path, &how, &s, err, errlen);
    for (uint64_t k = 0; !rc && k < s->nf; k++) {                     /* the files first */
        const PlkFile *r = vpt_frows(s, NULL);
        if (!vsl_set_row(&r[k]) || s->f[k].state != VPT_F_GOOD || !s->f[k].path) continue;
        const char *f = s->f[k].path;
        const int db = vr_is(f);
        VslSrc c;
        W5Lock l;
        vpt_drop(&s->f[k]);
        if ((rc = vsl_lock(f, db, &l, err, errlen))) break;
        if (!(rc = vsl_src_open(&c, f, err, errlen))) {
            const uint64_t end = w5_fec_logical_end_fd(c.fd, c.size), content = w5_content_end_fd(c.fd, c.size);
            vsl_src_close(&c);
            if (content != end && !(rc = vsl_cut(f, db, content, back, err, errlen))) off++;
        }
        w5box_unlock(&l);
    }
    if (!rc && (had || off)) rc = vsl_set_rows(s, err, errlen);
    vpt_close(s);
    seal_pass--;
    vsl_seen_free(&z);
    return rc;
}

/* ---- all of a set or nothing: the lookup file and every file of it stand in one journal while its seal is made or taken off, so a crash leaves the seal that there was, not a set without one.
 * The order is that of the lock of the set, then one file after the other: a writer that is at work is waited for, and one that comes later finds the journal and is told BUSY */
static int vsl_set_guard(VunChange *u, const char *path, const char *name, char *err, size_t errlen) {      /* name: path, or the one under which it is read through its seal */
    VptSet *s = NULL;
    W5Lock l;
    if (lock_name(path, &l, err, errlen)) return vu_classify(0, err);
    int rc = vsl_guard(u, path, err, errlen);
    if (!rc) rc = vpt_open(name, NULL, &s, err, errlen);
    for (uint64_t k = 0; !rc && k < s->nf; k++) {
        const PlkFile *r = vpt_frows(s, NULL);
        W5Lock m;
        if (!vsl_set_row(&r[k]) || s->f[k].state != VPT_F_GOOD || !s->f[k].path) continue;
        char *f = vsl_disk_name(s->f[k].path);
        if (!(rc = vsl_lock(f, vr_is(f), &m, err, errlen))) { rc = vsl_guard(u, f, err, errlen); w5box_unlock(&m); }
        free(f);
    }
    vpt_close(s);
    w5box_unlock(&l);
    return rc;
}
/* one file of a hidden set, in its place. x: its row on the proven list */
static int vsl_set_reveal_one(const char *path, uint64_t k, const uint8_t *x, const uint8_t S[32], VslKeeps *keeps, char *err, size_t errlen) {
    VslSrc s = {-1, NULL, NULL, 0};
    VslSeen z = {0};
    VslView *v = NULL;
    W5Lock l;
    uint8_t h[32];
    int rc = vsl_lock(path, vr_is(path), &l, err, errlen);            /* as for every hidden file: that it is a database is seen when it is open */
    if (rc) return rc;
    if ((rc = vsl_src_open(&s, path, err, errlen)) || (rc = vsl_seen(&s, w5_fec_logical_end_fd(s.fd, s.size), &z, err, errlen))) goto out;
    if (z.b) v9_sha256(z.st, VSL_ST, h);
    if (!z.b || memcmp(h, x + 8, 32)) { rc = vsl_changed("this file is not the one that was sealed with the set: it was", err, errlen); goto out; }
    if ((rc = vsl_view_new(&s, NULL, &z, S, &v, err, errlen))) goto out;
    VslKeep *known = NULL;
    for (uint64_t j = 0; keeps && j < keeps->n && !known; j++) if (keeps->k[j]->no == k) known = keeps->k[j];
    const int kind = z.st[16], pct = kind == VSL_DB ? 0 : w5_fec_pct(path);
    if ((rc = vsl_reveal(path, v, z.end, known, err, errlen)) || keeps) goto out;
    if (!(rc = vsl_sound(path, kind, z.end, err, errlen)) && pct && fec_add_held(path, (uint8_t)pct, err, errlen)) rc = VU_E_IO;
out:
    vsl_seen_free(&z);
    vsl_src_close(&s);
    w5box_unlock(&l);
    return rc;
}
/* a hidden set becomes one that is only sealed at its lookup file, whose files have no seal: vsl_set_unseal_go takes the rest off. All of it under the journal u, which gets its files here. keeps:
 * NULL, or it is changed and sealed again: then its files are watched, and their repair bytes are left for later */
static int vsl_set_reveal(VunChange *u, const char *path, const VslOpen *o, VslKeeps *keeps, VslInfo *i, char *err, size_t errlen) {
    const VslOpen q = {.quick = 1};
    VptSet *s = NULL;
    VslSeen z = {0};
    char *name = NULL;
    uint8_t *S = (uint8_t *)vsl_secret(32);
    if (!S) return vu_fail(err, errlen, VU_E_OTHER, "out of memory");
    int rc = vsl_set_mount(path, o, &name, S, &z, i, err, errlen);
    if (rc) { vsl_secret_free(S, 32); return rc; }
    if ((rc = vsl_set_guard(u, path, name, err, errlen)) || (rc = vpt_open(name, NULL, &s, err, errlen)) || (rc = vsl_set_files(s, &z, &q, keeps, err, errlen))) goto out;
    for (uint64_t k = 0; k < z.rn / VSL_LIST && !rc; k++) {           /* every one of them is there and right: that was looked at just now */
        const uint8_t *x = z.root + VSL_LIST * k;
        char *f = vsl_disk_name(s->f[r64(x)].path);
        rc = vsl_set_reveal_one(f, r64(x), x, S, keeps, err, errlen);
        free(f);
    }
    if (!rc) {
        VslSrc c;
        if (!(rc = vsl_src_open(&c, name, err, errlen))) { rc = vsl_copy_out(&c, c.size, path, mode_of(path), err, errlen); vsl_src_close(&c); }
        if (!rc) { char *d = vu_dir_of(path); v9_fsync_dir(d); free(d); }
    }
out:
    vpt_close(s);
    vsl_seen_free(&z);
    vfi_unmount(name);
    free(name);
    vsl_secret_free(S, 32);
    vfi_clean(err);
    return rc;
}
static int vsl_set_seal(const char *path, const VslSeal *o, char *err, size_t errlen) {
    VunChange *u = NULL;
    int rc = vsl_mend(path, err, errlen);
    if (rc) return rc;
    if (vsl_x_is(path)) return o->level == 2 ? vsl_again(path, o, err, errlen) : vu_fail(err, errlen, VU_E_CONFLICT, "%s: its structure is hidden: take the seal off with vcol unseal, and seal it again", path);
    if ((rc = vsl_journal(path, &u, err, errlen))) return rc;
    if (!(rc = u ? vsl_set_guard(u, path, path, err, errlen) : VU_OK)) rc = vsl_set_seal_go(path, o, NULL, err, errlen);
    return vsl_journal_end(u, rc, err, errlen);
}
static int vsl_set_unseal(const char *path, const char *out, const VslOpen *o, int force, VslInfo *i, char *err, size_t errlen) {
    VunChange *u = NULL;
    if (out) return vu_fail(err, errlen, VU_E_ARG, "%s: the seal of a set is taken off in its place: one name", path);
    int rc = vsl_mend(path, err, errlen);
    if (rc) return rc;
    const int hidden = vsl_x_is(path);
    if (hidden && force) return vu_fail(err, errlen, VU_E_PERM, "%s: its structure is hidden: without the key nothing is left when the seal goes", path);
    if ((rc = vsl_journal(path, &u, err, errlen))) return rc;
    if (hidden) {
        VslInfo j;
        memset(&j, 0, sizeof j);
        if (!(rc = vsl_set_reveal(u, path, o, NULL, i, err, errlen))) rc = vsl_set_unseal_go(path, o, 1, 1, &j, err, errlen);      /* it was proven just now */
    } else if (!(rc = u ? vsl_set_guard(u, path, path, err, errlen) : VU_OK)) rc = vsl_set_unseal_go(path, o, force, 1, i, err, errlen);
    rc = vsl_journal_end(u, rc, err, errlen);
    if (!rc && !force) { char e[300]; vsl_known(path, NULL, VSL_DROP, e, sizeof e); }
    return rc;
}

/* ================================================================ 12. changing a sealed file with the key (7)
 *
 * The file is changed where it stands. Its seal goes off (and what is hidden is decrypted), every command works on it as on any other file, and at the end it gets a seal with the next number. All
 * the time the old bytes that are written over stand in a journal beside it (utils/os/vfile.h): when the change is not kept, or the program or the system dies, they come back, and with them the old
 * seal, which then fits again. So the price is the space of what changes, not of the file, and the time of what is read and written, not of the file (8b); repair bytes are the exception, for they
 * are made from all of it. Other programs that want to change the file meanwhile are told BUSY; whoever reads or checks it sees the state before, with its seal, until the change is finished. */
struct VslChange { char *path; VunChange *u; uint64_t touched; int set, level, again; VslKeeps keeps; VslMake m; VslSeal o; char *file, *note; };
static char *vsl_attr_of(const char *lines, const char *name) { size_t n = 0; const char *p = vsl_attr(lines, name, &n); return p ? vu_dup(p, n) : NULL; }
static void vsl_change_free(VslChange *c) {
    if (!c) return;
    free(c->path); free(c->file); free(c->note);
    vsl_keeps_free(&c->keeps);                                        /* the journal is gone by now, and nobody asks them any more */
    free(c);
}
/* one file: its proof, its index and its ends are checked, then its seal goes off. The rest is compared when it is touched */
static int vsl_change_one(VslChange *c, const VslOpen *q, VslInfo *i, char *err, size_t errlen) {
    const char *path = c->path;
    const int db = vr_is(path);
    VslSrc s = {-1, NULL, NULL, 0};
    VslSeen z = {0};
    VslView *v = NULL;
    uint8_t *S = NULL;
    W5Lock l;
    int rc = vsl_lock(path, db, &l, err, errlen);
    if (rc) return rc;
    if ((rc = vsl_src_open(&s, path, err, errlen)) || (rc = vsl_seen(&s, w5_fec_logical_end_fd(s.fd, s.size), &z, err, errlen)) || (rc = vsl_whole(path, &s, db, &z, err, errlen))) goto out;
    if (!z.b) { rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s: it has no seal: change it as any other file", path); goto out; }
    vsl_say(&z, 1, i);
    if ((rc = vsl_judge(&s, &z, NULL, NULL, q, i, err, errlen))) goto out;
    c->level = i->level;
    c->m.pct = db ? 0 : w5_fec_pct(path);
    if (c->level == 1) { c->o.to = NULL; c->o.nto = 0; }
    if (z.kem && !c->o.nto) { rc = vu_fail(err, errlen, VU_E_ARG, "%s: it was hidden for receivers, whose public keys are needed to hide it again", path); goto out; }
    if (c->level == 2 && ((rc = vsl_hid_secret(&z, q, i, &S, err, errlen)) || (rc = vsl_view_new(&s, NULL, &z, S, &v, err, errlen)))) goto out;
    VslKeep *known = NULL;
    if (s.fd < 0 && (rc = vsl_src_open(&s, path, err, errlen))) goto out;      /* the view has taken the other one over */
    if ((rc = vun_begin(path, &c->u, err, errlen)) || (rc = vsl_guard(c->u, path, err, errlen))) goto out;
    c->keeps.u = c->u;
    if ((rc = vsl_keep_take(&s, &z, path, 0, &c->keeps, &known, err, errlen))) goto out;
    vsl_src_close(&s);
    if (v) { VslView *t = v; v = NULL; rc = vsl_reveal(path, t, z.end, known, err, errlen); }
    else rc = vsl_cut(path, db, z.end, 0, err, errlen);
out:
    vsl_view_free(v);
    vsl_secret_free(S, 32);
    vsl_seen_free(&z);
    vsl_src_close(&s);
    w5box_unlock(&l);
    return rc;
}
int vsl_change_begin(const char *path, const VslSeal *o, VslChange **out, char *err, size_t errlen) {
    VU_ERR;
    if (!out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    *out = NULL;
    VslSeal ask = o ? *o : (VslSeal){0};
    if (ask.level != 0 || ask.out) return vu_fail(err, errlen, VU_E_ARG, "a changed file is sealed as it was before: no level, no other name");
    ask.nto = 0;                                                      /* judged below, when the level is known */
    int rc = o ? vsl_seal_ok(path, &ask, err, errlen) : vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    if (rc) return rc;
    if (vun_open()) return vu_fail(err, errlen, VU_E_BUSY, "%s: this program is changing another sealed file: one at a time", path);
    VslChange *c = (VslChange *)edit_xcalloc(sizeof *c);
    VslInfo i;
    const VslOpen q = {.keys = o->keys, .nkeys = o->nkeys, .own = o->keys, .nown = o->nkeys, .quick = 1};
    memset(&i, 0, sizeof i);
    c->path = v9_strdup(path); c->o = *o; c->set = plk_is_name(path); c->m.place = 1; c->m.keeps = &c->keeps;
    if (c->set) {
        if ((rc = vsl_mend(path, err, errlen))) goto bad;
        VslInfo j;
        VptSet *t = NULL;
        VslSeen z = {0};
        size_t n = 0;
        memset(&j, 0, sizeof j);
        c->level = vsl_x_is(path) ? 2 : 1;
        if ((rc = vsl_set_check(path, &q, NULL, &i, err, errlen))) goto bad;
        if (c->level == 1) { c->o.to = NULL; c->o.nto = 0; }
        else if (!c->o.nto && vsl_attr(i.attributes, "to", &n)) { rc = vu_fail(err, errlen, VU_E_ARG, "%s: it was hidden for receivers, whose public keys are needed to hide it again", path); goto bad; }
        if ((rc = vun_begin(path, &c->u, err, errlen))) goto bad;
        c->keeps.u = c->u;
        if (c->level == 2) rc = vsl_set_reveal(c->u, path, &q, &c->keeps, &i, err, errlen);
        else if (!(rc = vsl_set_guard(c->u, path, path, err, errlen)) && !(rc = vpt_open(path, NULL, &t, err, errlen))) {
            VslInfo f;
            char e[300];
            for (uint64_t k = 0; k < t->nf; k++) if (t->f[k].state == VPT_F_GOOD && t->f[k].path && !vsl_info(t->f[k].path, &f, e, sizeof e) && f.sealed) { c->o.each = f.nproofs > 0; break; }      /* had the files proofs of their own? */
            if (!(rc = vsl_set_proof(t->p, &q, NULL, &z, &i, err, errlen)) && !z.b) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: it changed at the same time", path);
            if (!rc) rc = vsl_set_files(t, &z, &q, &c->keeps, err, errlen);      /* again, now that nobody else changes it, and from here on they are watched */
            vsl_seen_free(&z);
            vpt_close(t);
        }
        if (!rc) rc = vsl_set_unseal_go(path, &q, 1, 0, &j, err, errlen);
    } else rc = vsl_change_one(c, &q, &i, err, errlen);
    if (rc) goto bad;
    c->touched = vun_touched(c->u);
    memcpy(c->m.id, i.id, 16);
    if ((c->m.number = i.number + 1) == 0) { rc = vu_fail(err, errlen, VU_E_LIMIT, "seal: no higher number is left"); goto bad; }
    if (!o->file) c->o.file = c->file = vsl_attr_of(i.attributes, "file");      /* as they were, unless there are new ones */
    if (!o->note) c->o.note = c->note = vsl_attr_of(i.attributes, "note");
    if (o->was) *o->was = i;
    *out = c;
    return VU_OK;
bad:
    rc = vsl_journal_end(c->u, rc, err, errlen);
    vsl_change_free(c);
    return rc;
}
int vsl_change_end(VslChange *c, int keep, char *err, size_t errlen) {
    VU_ERR;
    if (!c) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    int rc = VU_OK;
    VlogHook c_ = vlog_in(-1, VCOL_SUB_SEAL, err, errlen);
    if (keep && vun_touched(c->u) == c->touched && !c->again) {       /* nothing was done to it: the old seal comes back and is as good as before */
        if (c->o.now) memset(c->o.now, 0, sizeof *c->o.now);
        keep = 0;
    }
    if (!keep) rc = vun_rollback(c->u, err, errlen);
    else if ((rc = vsl_keeps_right(&c->keeps, err, errlen))) {
        if (c->o.now) memset(c->o.now, 0, sizeof *c->o.now);
        rc = vsl_journal_end(c->u, rc, err, errlen);
    } else {
        c->o.level = c->level;
        if (c->set) rc = vsl_set_seal_go(c->path, &c->o, &c->m, err, errlen);
        else if (!(rc = vsl_seal_ok(c->path, &c->o, err, errlen))) rc = vsl_seal_go(c->path, &c->o, &c->m, err, errlen);
        if (rc && c->o.now) memset(c->o.now, 0, sizeof *c->o.now);
        rc = vsl_journal_end(c->u, rc, err, errlen);
    }
    VLOG_DONE(c_, rc, c->path, 0);
    vsl_change_free(c);
    return rc;
}
/* a hidden file is sealed again, with other receivers, another note or a new password beside the old one */
static int vsl_again(const char *path, const VslSeal *o, char *err, size_t errlen) {
    VslChange *c = NULL;
    VslSeal q = *o;
    q.level = 0;
    const int rc = vsl_change_begin(path, &q, &c, err, errlen);
    if (rc) return rc;
    c->again = 1;
    return vsl_change_end(c, 1, err, errlen);
}

#undef VSL_HELD
#undef VSL_PIECE
#undef VSL_ENTRIES
#undef VSL_LEVELS
#undef VSL_FRAMES_KEY
#endif
