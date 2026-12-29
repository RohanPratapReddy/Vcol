/* The libraries in src/backend/utils/seal (ML-KEM, ML-DSA, Argon2) against the official values in seal_values.txt, and what those cannot show: random keys that work, and
 * forgeries that do not. seal_libs FILE. STATE: written 2026-12-26, never compiled. It includes the libraries itself, so it needs of Vcol only vcol.h. */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <openssl/sha.h>
#include "../backend/utils/seal/libs.c"

static uint64_t checks, failed; static long line;
#define OK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL line %ld of the values, %s:%d: %s\n", line, __FILE__, __LINE__, what); } } while (0)

typedef struct { uint8_t *p; size_t n; } Bytes;
static Bytes unhex(char *s) {                                        /* in place */
    Bytes b = {(uint8_t *)s, 0};
    const size_t n = strlen(s);
    if (!strcmp(s, "-")) return b;
    if (n & 1) { printf("line %ld: half a byte\n", line); exit(2); }
    for (size_t i = 0; i < n; i += 2) {
        const char two[3] = {s[i], s[i + 1], 0}; char *end;
        const unsigned long v = strtoul(two, &end, 16);
        if (*end) { printf("line %ld: not hex\n", line); exit(2); }
        b.p[b.n++] = (uint8_t)v;
    }
    return b;
}
static int same(const uint8_t *p, size_t n, Bytes want) { return n == want.n && !memcmp(p, want.p, n); }
static int same_hash(const uint8_t *p, size_t n, Bytes want) { uint8_t h[32]; SHA256(p, n, h); return same(h, 32, want); }

typedef struct {
    int set; size_t pk, sk, ct;
    int (*gen)(uint8_t *, uint8_t *, const uint8_t *), (*make)(uint8_t *, uint8_t *), (*enc_with)(uint8_t *, uint8_t *, const uint8_t *, const uint8_t *);
    int (*enc)(uint8_t *, uint8_t *, const uint8_t *), (*dec)(uint8_t *, const uint8_t *, const uint8_t *), (*good_pk)(const uint8_t *), (*good_sk)(const uint8_t *);
} Kem;
static const Kem kems[2] = {
#define KEM(S) {S, VSL_KEM##S##_PK, VSL_KEM##S##_SK, VSL_KEM##S##_CT, vsl_mlkem##S##_keypair_derand, vsl_mlkem##S##_keypair, vsl_mlkem##S##_enc_derand, \
                vsl_mlkem##S##_enc, vsl_mlkem##S##_dec, vsl_mlkem##S##_check_pk, vsl_mlkem##S##_check_sk}
    KEM(768), KEM(1024)
};
typedef struct {
    int set; size_t pk, sk, sig;
    int (*gen)(uint8_t *, uint8_t *, const uint8_t *), (*make)(uint8_t *, uint8_t *);
    int (*sign_with)(uint8_t *, const uint8_t *, size_t, const uint8_t *, size_t, const uint8_t *, const uint8_t *, int);
    int (*sign)(uint8_t *, const uint8_t *, size_t, const uint8_t *, size_t, const uint8_t *), (*verify)(const uint8_t *, const uint8_t *, size_t, const uint8_t *, size_t, const uint8_t *);
    size_t (*prefix)(uint8_t *, const uint8_t *, size_t, const uint8_t *, size_t, int);
} Dsa;
static const Dsa dsas[2] = {
#define DSA(S) {S, VSL_DSA##S##_PK, VSL_DSA##S##_SK, VSL_DSA##S##_SIG, vsl_mldsa##S##_keypair_internal, vsl_mldsa##S##_keypair, vsl_mldsa##S##_signature_internal, \
                vsl_mldsa##S##_signature, vsl_mldsa##S##_verify, vsl_mldsa##S##_prepare_domain_separation_prefix}
    DSA(65), DSA(87)
};
/* as large as the largest */
static uint8_t pk[VSL_DSA87_PK], sk[VSL_DSA87_SK], ct[VSL_KEM1024_CT], sig[VSL_DSA87_SIG], ss[32], ss2[32];

static int argon2(argon2_type type, uint32_t m, uint32_t t, uint32_t p, Bytes pwd, Bytes salt, Bytes secret, Bytes ad, uint8_t *tag, uint32_t ntag) {
    argon2_context c;
    memset(&c, 0, sizeof c);
    c.out = tag; c.outlen = ntag; c.pwd = pwd.p; c.pwdlen = (uint32_t)pwd.n; c.salt = salt.p; c.saltlen = (uint32_t)salt.n;
    c.secret = secret.p; c.secretlen = (uint32_t)secret.n; c.ad = ad.p; c.adlen = (uint32_t)ad.n;
    c.t_cost = t; c.m_cost = m; c.lanes = c.threads = p; c.version = ARGON2_VERSION_13; c.flags = ARGON2_DEFAULT_FLAGS;
    return vsl_argon2_ctx(&c, type);
}

static void official(char **w, int n) {
    const char *what = w[0];
#define NEED(k) if (n != (k)) { printf("line %ld: %d words\n", line, n); exit(2); }
    if (!strcmp(what, "argon2")) {
        NEED(10)
        const argon2_type type = !strcmp(w[1], "d") ? Argon2_d : !strcmp(w[1], "i") ? Argon2_i : Argon2_id;
        const Bytes tag = unhex(w[9]); uint8_t got[64];
        if (tag.n > sizeof got) exit(2);
        OK(argon2(type, (uint32_t)atoi(w[2]), (uint32_t)atoi(w[3]), (uint32_t)atoi(w[4]), unhex(w[5]), unhex(w[6]), unhex(w[7]), unhex(w[8]), got, (uint32_t)tag.n) == ARGON2_OK, "argon2");
        OK(same(got, tag.n, tag), "the tag of argon2");
        return;
    }
    if (n < 4) NEED(4)
    const int set = atoi(w[1]);
    Bytes a[8] = {{0, 0}};
    for (int i = 2; i < n && i < 8; i++) a[i] = strcmp(w[i], "0") && strcmp(w[i], "1") ? unhex(w[i]) : (Bytes){NULL, 0};
    const int good = w[n - 1][0] == '1' && !w[n - 1][1];
    for (int i = 0; i < 2; i++) {
        const Kem *k = &kems[i];
        if (k->set != set) continue;
        if (!strcmp(what, "kemgen")) {
            NEED(6)
            uint8_t seed[64];
            if (a[2].n != 32 || a[3].n != 32) exit(2);
            memcpy(seed, a[2].p, 32); memcpy(seed + 32, a[3].p, 32);
            OK(!k->gen(pk, sk, seed), "make keys"); OK(same_hash(pk, k->pk, a[4]), "public key"); OK(same_hash(sk, k->sk, a[5]), "secret key");
        } else if (!strcmp(what, "kemenc")) {
            NEED(6)
            OK(a[2].n == k->pk && a[3].n == 32, "lengths");
            OK(!k->enc_with(ct, ss, a[2].p, a[3].p), "enclose"); OK(same_hash(ct, k->ct, a[4]), "ciphertext"); OK(same(ss, 32, a[5]), "secret");
        } else if (!strcmp(what, "kemdec")) {
            NEED(5)
            OK(a[2].n == k->sk && a[3].n == k->ct, "lengths");
            OK(!k->dec(ss, a[3].p, a[2].p), "open"); OK(same(ss, 32, a[4]), "secret, also of a forged ciphertext");
        } else if (!strcmp(what, "kempk")) { NEED(4) OK(a[2].n == k->pk && (k->good_pk(a[2].p) == 0) == good, "check of a public key"); }
        else if (!strcmp(what, "kemsk")) { NEED(4) OK(a[2].n == k->sk && (k->good_sk(a[2].p) == 0) == good, "check of a secret key"); }
        else break;
        return;
    }
    for (int i = 0; i < 2; i++) {
        const Dsa *d = &dsas[i];
        if (d->set != set) continue;
        if (!strcmp(what, "dsagen")) {
            NEED(5)
            OK(a[2].n == 32 && !d->gen(pk, sk, a[2].p), "make keys"); OK(same_hash(pk, d->pk, a[3]), "public key"); OK(same_hash(sk, d->sk, a[4]), "secret key");
        } else if (!strcmp(what, "dsasign")) {
            NEED(7)
            uint8_t pre[VSL_DSA_PREFIX];
            const size_t npre = d->prefix(pre, NULL, 0, a[4].p, a[4].n, 0);
            OK(a[2].n == d->sk && a[5].n == 32 && npre == 2 + a[4].n, "lengths");
            OK(!d->sign_with(sig, a[3].p, a[3].n, pre, npre, a[5].p, a[2].p, 0), "sign"); OK(same_hash(sig, d->sig, a[6]), "signature");
        } else if (!strcmp(what, "dsaver")) {
            NEED(7)
            OK(a[2].n == d->pk && a[5].n == d->sig && (d->verify(a[5].p, a[3].p, a[3].n, a[4].p, a[4].n, a[2].p) == 0) == good, good ? "a genuine signature is refused" : "a forged signature is taken");
        } else break;
        return;
    }
    printf("line %ld: unknown test %s %s\n", line, what, w[1]); exit(2);
}

/* keys from the random numbers of the system; one bit changed at many places */
static void own(void) {
    static const uint8_t ctx[] = "vcol-seal-v1", other[] = "vcol-seal-v2"; uint8_t m[256];
    line = 0;
    OK(!v9_random_bytes(m, sizeof m), "random numbers");
    for (int i = 0; i < 2; i++) {
        const Kem *k = &kems[i];
        OK(!k->make(pk, sk) && !k->good_pk(pk) && !k->good_sk(sk), "keys"); OK(!k->enc(ct, ss, pk) && !k->dec(ss2, ct, sk) && !memcmp(ss, ss2, 32), "there and back");
        for (size_t at = 0; at < k->ct; at += 37) { ct[at] ^= 1; OK(!k->dec(ss2, ct, sk) && memcmp(ss, ss2, 32), "a changed ciphertext gives the secret"); ct[at] ^= 1; }
        const Dsa *d = &dsas[i];
        OK(!d->make(pk, sk), "keys"); OK(!d->sign(sig, m, sizeof m, ctx, sizeof ctx - 1, sk), "sign"); OK(!d->verify(sig, m, sizeof m, ctx, sizeof ctx - 1, pk), "verify");
        for (size_t at = 0; at < d->sig; at += 37) { sig[at] ^= 1; OK(d->verify(sig, m, sizeof m, ctx, sizeof ctx - 1, pk), "a changed signature is taken"); sig[at] ^= 1; }
        for (size_t at = 0; at < sizeof m; at += 37) { m[at] ^= 1; OK(d->verify(sig, m, sizeof m, ctx, sizeof ctx - 1, pk), "a changed message is taken"); m[at] ^= 1; }
        OK(d->verify(sig, m, sizeof m, other, sizeof other - 1, pk), "another context is taken"); OK(d->verify(sig, m, sizeof m - 1, ctx, sizeof ctx - 1, pk), "a shorter message is taken");
    }
    const Bytes salt = {m, 16}, none = {NULL, 0}; uint8_t pwd[] = "password", t1[32], t2[32];
    const Bytes p1 = {pwd, 8}, p2 = {pwd, 7};
    OK(argon2(Argon2_id, 1024, 1, 2, p1, salt, none, none, t1, 32) == ARGON2_OK && argon2(Argon2_id, 1024, 1, 2, p2, salt, none, none, t2, 32) == ARGON2_OK && memcmp(t1, t2, 32), "another password gives another key");
    OK(argon2(Argon2_id, 4, 1, 1, p1, salt, none, none, t1, 32) != ARGON2_OK, "too little memory is refused");
}

int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "seal_libs FILE (src/tests/seal_values.txt)\n"); return 2; }
    FILE *f = fopen(argv[1], "rb");
    static char text[1 << 16];
    if (!f) { perror(argv[1]); return 2; }
    uint64_t tests = 0;
    while (fgets(text, sizeof text, f)) {
        char *w[12]; int n = 0;
        line++;
        if (!strchr(text, '\n')) { printf("line %ld is too long\n", line); return 2; }
        if (text[0] == '#') continue;
        for (char *p = strtok(text, " \r\n"); p && n < 12; p = strtok(NULL, " \r\n")) w[n++] = p;
        if (n) { official(w, n); tests++; }
    }
    if (ferror(f) || !tests) { printf("no values in %s\n", argv[1]); return 2; }
    fclose(f);
    own();
    printf("%llu official values, %llu checks, %llu failed\n", (unsigned long long)tests, (unsigned long long)checks, (unsigned long long)failed);
    return failed != 0;
}
