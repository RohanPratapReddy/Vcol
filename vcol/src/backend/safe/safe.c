/* safe/safe.c: files from others: signatures, safe files, encryption (.dmp/SPEC-SAFE.md). Part of vcol.c, which includes it. */

/* Detached signatures: who made a file, not only that it is intact (Ed25519, RFC 8032, through OpenSSL).
 * The signature covers "vcol-sig-v1\0" + sha256(file) + len(file) as u64 little endian, and is kept next to the file as FILE.sig, plain text:
 *     vcol-signature 1 / algorithm: ed25519 / size: N / sha256: HEX / key: FINGERPRINT / signature: BASE64
 * The fingerprint is the SHA-256 of the raw 32-byte public key, in hex. Keys are PEM files (PKCS#8 private, encrypted when a password is given; SPKI public). */

#define MAX_SIG 4096
static const uint8_t PREFIX[12] = "vcol-sig-v1";                     /* with its closing zero byte */

static inline int sign_fail(char *err, size_t errlen, const char *f, ...) {
    va_list a;
    va_start(a, f);
    if (err && errlen) vsnprintf(err, errlen, f, a);
    va_end(a);
    return -1;
}
static inline void hex(const uint8_t *p, int n, char *o) { for (int k = 0; k < n; k++) sprintf(o + 2 * k, "%02x", p[k]); }

static inline int fingerprint(EVP_PKEY *k, char out[65]) {
    uint8_t raw[32], d[32];
    size_t n = 32;
    unsigned dl;
    if (EVP_PKEY_get_raw_public_key(k, raw, &n) != 1 || n != 32) return -1;
    if (EVP_Digest(raw, 32, d, &dl, EVP_sha256(), NULL) != 1) return -1;
    hex(d, 32, out);
    return 0;
}
static inline EVP_PKEY *load(const char *path, int private_, const char *password, char *err, size_t errlen) {
    FILE *f = v9_fopen(path, "rb");
    if (!f) { sign_fail(err, errlen, "%s: %s", path, strerror(errno)); return NULL; }
    EVP_PKEY *k = private_ ? PEM_read_PrivateKey(f, NULL, NULL, (void *)(password ? password : "")) : PEM_read_PUBKEY(f, NULL, NULL, NULL);
    fclose(f);
    if (!k) { sign_fail(err, errlen, "%s: not a readable %s key (or a wrong password)", path, private_ ? "private" : "public"); return NULL; }
    if (EVP_PKEY_id(k) != EVP_PKEY_ED25519) { EVP_PKEY_free(k); sign_fail(err, errlen, "the key is not an Ed25519 %s key", private_ ? "private" : "public"); return NULL; }
    return k;
}

int w5_keygen(const char *priv, const char *pub, const char *password, char fp[65], char *err, size_t errlen) {
    EVP_PKEY *k = NULL;
    EVP_PKEY_CTX *c = EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, NULL);
    if (!c || EVP_PKEY_keygen_init(c) != 1 || EVP_PKEY_keygen(c, &k) != 1) { EVP_PKEY_CTX_free(c); return sign_fail(err, errlen, "cannot make a key"); }
    EVP_PKEY_CTX_free(c);
    int rc = -1;
    int fd = v9_open(priv, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600);
    if (fd < 0) { sign_fail(err, errlen, "%s: %s", priv, strerror(errno)); goto out; }
    FILE *f = fdopen(fd, "wb");
    int ok = password && *password ? PEM_write_PKCS8PrivateKey(f, k, EVP_aes_256_cbc(), NULL, 0, NULL, (void *)password) : PEM_write_PKCS8PrivateKey(f, k, NULL, NULL, 0, NULL, NULL);
    if (fclose(f) || !ok) { sign_fail(err, errlen, "%s: cannot write the key", priv); goto out; }
    fd = v9_open(pub, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0644);
    if (fd < 0) { sign_fail(err, errlen, "%s: %s", pub, strerror(errno)); goto out; }
    f = fdopen(fd, "wb");
    ok = PEM_write_PUBKEY(f, k);
    if (fclose(f) || !ok) { sign_fail(err, errlen, "%s: cannot write the key", pub); goto out; }
    rc = fingerprint(k, fp) ? sign_fail(err, errlen, "cannot read the public key") : 0;
out:
    EVP_PKEY_free(k);
    return rc;
}

/* SHA-256 and size of a file, or of bytes in memory */
static inline int sign_hash(const uint8_t *p, uint64_t n, uint8_t d[32]) {
    EVP_MD_CTX *c = EVP_MD_CTX_new();
    int ok = c && EVP_DigestInit_ex(c, EVP_sha256(), NULL) == 1;
    V9Part tell; v9_part_begin(&tell, "checking", n);
    while (ok && n) { size_t k = n > (1u << 24) ? 1u << 24 : n; ok = EVP_DigestUpdate(c, p, k) == 1; p += k; n -= k; v9_part_add(&tell, k); }
    v9_part_end(&tell);
    unsigned dl;
    ok = ok && EVP_DigestFinal_ex(c, d, &dl) == 1;
    EVP_MD_CTX_free(c);
    return ok ? 0 : -1;
}
static inline int hash_file(const char *path, uint8_t d[32], uint64_t *size, char *err, size_t errlen) {
    int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return sign_fail(err, errlen, "%s: %s", path, strerror(errno));
    V9Stat st;
    v9_fstat(fd, &st);
    *size = (uint64_t)st.st_size;
    const uint8_t *p = *size ? (const uint8_t *)v9_mmap_ro(fd, 0, *size) : (const uint8_t *)"";
    if (!p) { v9_close_fd(fd); return sign_fail(err, errlen, "%s: %s", path, strerror(errno)); }
    int rc = sign_hash(p, *size, d);
    if (*size) v9_munmap((void *)p, *size);
    v9_close_fd(fd);
    return rc ? sign_fail(err, errlen, "cannot hash %s", path) : 0;
}
static inline void message(const uint8_t d[32], uint64_t size, uint8_t m[52]) { memcpy(m, PREFIX, 12); memcpy(m + 12, d, 32); memcpy(m + 44, &size, 8); }

static int w5_sign_go(const char *path, const char *key, const char *sig_path, const char *password, char *out_path, size_t outlen, char *err, size_t errlen) {
    EVP_PKEY *k = load(key, 1, password, err, errlen);
    if (!k) return -1;
    uint8_t d[32], m[52], sig[64];
    uint64_t size = 0;
    char fp[65], dh[65];
    size_t sl = 64;
    int rc = -1;
    if (hash_file(path, d, &size, err, errlen)) goto out;
    message(d, size, m);
    EVP_MD_CTX *c = EVP_MD_CTX_new();
    int ok = c && EVP_DigestSignInit(c, NULL, NULL, NULL, k) == 1 && EVP_DigestSign(c, sig, &sl, m, 52) == 1 && sl == 64;
    EVP_MD_CTX_free(c);
    if (!ok || fingerprint(k, fp)) { sign_fail(err, errlen, "cannot sign"); goto out; }
    hex(d, 32, dh);
    unsigned char b64[100];
    EVP_EncodeBlock(b64, sig, 64);
    char text[512];
    int tl = snprintf(text, sizeof text, "vcol-signature 1\nalgorithm: ed25519\nsize: %llu\nsha256: %s\nkey: %s\nsignature: %s\n", (unsigned long long)size, dh, fp, b64);
    snprintf(out_path, outlen, "%s%s", sig_path ? sig_path : path, sig_path ? "" : ".sig");
    char tmp[4200];
    uint8_t rnd[6];
    if (v9_random_bytes(rnd, 6) != 0) { sign_fail(err, errlen, "no random bytes"); goto out; }
    snprintf(tmp, sizeof tmp, "%s.tmp-%02x%02x%02x%02x%02x%02x", out_path, rnd[0], rnd[1], rnd[2], rnd[3], rnd[4], rnd[5]);
    vos_made(tmp);
    int fd = v9_open(tmp, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0644);
    if (fd < 0) { sign_fail(err, errlen, "%s: %s", tmp, strerror(errno)); goto out; }
    if (v9_write(fd, text, (size_t)tl) != tl || v9_fsync(fd)) { v9_close_fd(fd); v9_unlink(tmp); sign_fail(err, errlen, "%s: %s", tmp, strerror(errno)); goto out; }
    v9_close_fd(fd);
    if (v9_rename_replace(tmp, out_path)) { v9_unlink(tmp); sign_fail(err, errlen, "%s: %s", out_path, strerror(errno)); goto out; }
    rc = 0;
out:
    EVP_PKEY_free(k);
    return rc;
}
int w5_sign(const char *path, const char *key, const char *sig_path, const char *password, char *out_path, size_t outlen, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(-1, VCOL_SUB_SIGN, err, errlen);
    int rc_ = cln_before(path, err, errlen) ? -1 : w5_sign_go(path, key, sig_path, password, out_path, outlen, err, errlen);      /* old values go first: afterwards the signature would not fit any more */
    VLOG_DONE(c_, rc_, path, 0);
    return rc_;
}

static inline int unhex(const char *s, size_t n, uint8_t *o) {
    for (size_t k = 0; k < n / 2; k++) {
        int v = 0;
        for (int j = 0; j < 2; j++) {
            char c = s[2 * k + j];
            int x = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (x < 0) return -1;
            v = v * 16 + x;
        }
        o[k] = (uint8_t)v;
    }
    return 0;
}
/* the fields of a signature file; 0 or -1 */
static inline int parse(const char *t, size_t n, uint64_t *size, uint8_t d[32], char key[65], uint8_t sig[64], char *err, size_t errlen) {
    if (n > MAX_SIG) return sign_fail(err, errlen, "signature file is too large");
    for (size_t k = 0; k < n; k++) if ((unsigned char)t[k] > 127) return sign_fail(err, errlen, "signature file is not ASCII text");
    if (!n || t[n - 1] != '\n' || n < 17 || memcmp(t, "vcol-signature 1\n", 17)) return sign_fail(err, errlen, "not a vcol signature file (version 1)");
    static const char *names[5] = {"algorithm", "size", "sha256", "key", "signature"};
    const char *val[5] = {0};
    size_t vl[5] = {0};
    for (size_t at = 17; at < n;) {
        const char *e = memchr(t + at, '\n', n - at), *s = v9_memmem(t + at, (size_t)(e - (t + at)), ": ", 2);
        if (!s) return sign_fail(err, errlen, "malformed signature file");
        int f = -1;
        for (int k = 0; k < 5; k++) if ((size_t)(s - (t + at)) == strlen(names[k]) && !memcmp(t + at, names[k], strlen(names[k]))) f = k;
        if (f < 0 || val[f]) return sign_fail(err, errlen, "malformed signature file");
        val[f] = s + 2; vl[f] = (size_t)(e - (s + 2));
        at = (size_t)(e - t) + 1;
    }
    for (int k = 0; k < 5; k++) if (!val[k]) return sign_fail(err, errlen, "malformed signature file or an unsupported algorithm");
    if (vl[0] != 7 || memcmp(val[0], "ed25519", 7)) return sign_fail(err, errlen, "malformed signature file or an unsupported algorithm");
    if (!vl[1] || vl[1] > 20) return sign_fail(err, errlen, "malformed signature file");
    *size = 0;
    for (size_t k = 0; k < vl[1]; k++) { if (val[1][k] < '0' || val[1][k] > '9') return sign_fail(err, errlen, "malformed signature file"); *size = *size * 10 + (uint64_t)(val[1][k] - '0'); }
    if (vl[2] != 64 || unhex(val[2], 64, d) || vl[3] != 64 || vl[4] != 88) return sign_fail(err, errlen, "malformed signature file");
    memcpy(key, val[3], 64); key[64] = 0;
    uint8_t b[66];
    if (EVP_DecodeBlock(b, (const unsigned char *)val[4], 88) != 66 || val[4][86] != '=' || val[4][87] != '=') return sign_fail(err, errlen, "malformed signature file");
    memcpy(sig, b, 64);
    return 0;
}
static inline int check(const uint8_t d[32], uint64_t size, const char *sig_path, const char *pub, char fp[65], char *err, size_t errlen) {
    char text[MAX_SIG + 2];
    const int fd = v9_open(sig_path, (O_RDONLY | O_CLOEXEC) | O_BINARY);      /* it may lie in Config.vcol */
    if (fd < 0) return sign_fail(err, errlen, "%s: %s", sig_path, strerror(errno));
    const int64_t have = v9_pread(fd, text, MAX_SIG + 1, 0);
    const size_t n = have > 0 ? (size_t)have : 0;
    v9_close_fd(fd);
    uint64_t s_size = 0;
    uint8_t s_d[32], sig[64], m[52];
    char s_key[65];
    if (parse(text, n, &s_size, s_d, s_key, sig, err, errlen)) return -1;
    EVP_PKEY *k = load(pub, 0, NULL, err, errlen);
    if (!k) return -1;
    int rc = -1;
    if (fingerprint(k, fp)) { sign_fail(err, errlen, "cannot read the public key"); goto out; }
    if (strcmp(s_key, fp)) { sign_fail(err, errlen, "the signature was made with another key (%s), not %s", s_key, fp); goto out; }
    if (s_size != size || memcmp(s_d, d, 32)) { sign_fail(err, errlen, "the file is not the one that was signed (it was changed, or this is another file)"); goto out; }
    message(d, size, m);
    EVP_MD_CTX *c = EVP_MD_CTX_new();
    int ok = c && EVP_DigestVerifyInit(c, NULL, NULL, NULL, k) == 1 && EVP_DigestVerify(c, sig, 64, m, 52) == 1;
    EVP_MD_CTX_free(c);
    rc = ok ? 0 : sign_fail(err, errlen, "the signature does not verify");
out:
    EVP_PKEY_free(k);
    return rc;
}
static inline void sig_of(const char *path, const char *sig_path, char *o, size_t n) { snprintf(o, n, "%s%s", sig_path ? sig_path : path, sig_path ? "" : ".sig"); }

static int w5_check_sig_go(const char *path, const char *pub, const char *sig_path, char fp[65], char *err, size_t errlen) {
    uint8_t d[32];
    uint64_t size = 0;
    char sp[4200];
    sig_of(path, sig_path, sp, sizeof sp);
    if (hash_file(path, d, &size, err, errlen)) return -1;
    return check(d, size, sp, pub, fp, err, errlen);
}
int w5_check_sig(const char *path, const char *pub, const char *sig_path, char fp[65], char *err, size_t errlen) {
    VlogHook c_ = vlog_in(-1, VCOL_SUB_SIGN, err, errlen);
    int rc_ = w5_check_sig_go(path, pub, sig_path, fp, err, errlen);
    VLOG_DONE(c_, rc_, path, 0);
    return rc_;
}
uint8_t *w5_read_verified(const char *path, const char *pub, const char *sig_path, uint64_t *n, char *err, size_t errlen) {
    char sp[4200], fp[65];
    sig_of(path, sig_path, sp, sizeof sp);
    int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) { sign_fail(err, errlen, "%s: %s", path, strerror(errno)); return NULL; }
    V9Stat st;
    v9_fstat(fd, &st);
    uint64_t size = (uint64_t)st.st_size, got = 0;
    uint8_t *b = (uint8_t *)malloc(size + 1);
    if (!b) { v9_close_fd(fd); sign_fail(err, errlen, "out of memory"); return NULL; }
    while (got < size) { int64_t k = v9_pread(fd, b + got, (size_t)(size - got), got); if (k <= 0) { if (k < 0 && errno == EINTR) continue; break; } got += (uint64_t)k; }
    v9_close_fd(fd);
    uint8_t d[32];
    if (got != size || sign_hash(b, size, d) || check(d, size, sp, pub, fp, err, errlen)) { if (got != size) sign_fail(err, errlen, "%s: short read", path); free(b); return NULL; }
    *n = size;
    return b;
}
#undef MAX_SIG

/* Safe files (.dmp/SPEC-SAFE.md): files of which every value is stored as it is, so that nothing has to be decoded. The rules S1 .. S16 are named in the messages.
 * w5set_open_safe reads the file into memory of its own, checks all of it there and gives out values of that copy only. */

#define SF_PARTS 65536u
#define SF_CHUNKS (1u << 24)
#define SF_CHUNK (16ull << 20)
#define SF_TAIL 4096u
#define SF_FILE (4ull << 30)
#define SF_COLS 65536u
static int sf_no(char *err, size_t errlen, const char *f, ...) __attribute__((format(printf, 3, 4)));
static int sf_no(char *err, size_t errlen, const char *f, ...) {
    va_list a;
    va_start(a, f);
    if (err && errlen) { int k = snprintf(err, errlen, "not a safe file: "); if (k > 0 && (size_t)k < errlen) vsnprintf(err + k, errlen - (size_t)k, f, a); }
    va_end(a);
    return -1;
}
#define SF_NEED(ok, ...) do { if (!(ok)) return sf_no(err, errlen, __VA_ARGS__); } while (0)
static int sf_num(uint32_t d) { return (d >= 0x40 && d <= 0x43) || (d >= 0x50 && d <= 0x53) || (d >= 0x61 && d <= 0x63); }
static int sf_strings(const V5Col *c) { return (c->dtype == 0x90 || c->dtype == W5T_VCOL || (c->dtype >= 0xE1 && c->dtype <= 0xE3)) && !c->elem; }      /* text and files: rows of any length */
enum { SF_VALID = 0, SF_ENDS = 1, SF_BYTES = 2 };

/* structure only: header, metadata, programs. kids: 3 numbers per column, its validity, ends and bytes (V5_NONE) */
static int sf_rules(const V5File *f, const VuLimits *lim, uint32_t **kids, char *err, size_t errlen) {
    const uint8_t *h = f->fixed + VCOL_B_BODY, *md = f->head + f->hlen + 72;      /* h: the body of the header */
    *kids = NULL;
    SF_NEED(f->nc <= (lim && lim->max_columns ? lim->max_columns : SF_COLS), "limit: %u columns", f->nc);
    SF_NEED(f->np <= SF_PARTS, "limit: %u partitions", f->np);
    SF_NEED(!lim || !lim->max_rows || f->rows <= lim->max_rows, "limit: %llu rows", (unsigned long long)f->rows);
    SF_NEED(!f->ntab, "S7: a table list");
    SF_NEED(!f->content, "S7: a collection of documents");
    uint32_t nmeta = v5f_r16(md + 6), id = nmeta == 4 ? v5f_r32(md + 16 + 96) : 0;
    SF_NEED(nmeta == 3 || (nmeta == 4 && id == 6), "S7: a metadata part that is not allowed");
    if (nmeta == 4) {
        const uint8_t *x = f->extra[1];
        const uint32_t n = v5f_r32(x + 4);                            /* check_records was here: every record lies in the part */
        int seen[2] = {0, 0}, ids = 0;
        SF_NEED(n <= 4, "S8: an extension that is not allowed");
        for (uint32_t k = 0; k < n; k++) {                            /* vcol.hashes first, then what a partition file says about itself */
            const uint8_t *q = x + 16 + 24 * k, *heap = x + 16 + 24 * n, *nm = heap + v5f_r32(q + 8);
            const uint32_t flags = v5f_r32(q + 4), nl = v5f_r32(q + 12);
            const int table = nl == 15;
            SF_NEED(v5f_r32(q) == V5_NONE, "S8: an extension that is not allowed");
            if (!k && nl == 11 && flags == 2 && !memcmp(nm, "vcol.hashes", 11)) continue;
            if (flags == 2 && rowids_raw(nm, nl, v5f_r32(q + 20)) && !ids) { ids = 1; continue; }
            SF_NEED(!flags && part_ext(nm, nl, heap + v5f_r32(q + 16), v5f_r32(q + 20)) && !seen[table], "S8: an extension that is not allowed");
            seen[table] = 1;
        }
    }
    const uint8_t *cm = md + r64(md + 16 + 32 + 8);
    uint64_t cml = r64(md + 16 + 32 + 16), run = 40ull * f->nc;
    for (uint32_t i = 0; i < f->nc; i++) {
        uint64_t xo = v5f_r32(cm + 40ull * i + 32), xl = v5f_r32(cm + 40ull * i + 36);
        SF_NEED(xo == (xl ? run : 0), "S9: the extras of column %u are out of place", i);
        run += xl;
    }
    SF_NEED(run == cml, "S9: bytes behind the extras");
    SF_NEED(!f->nm, "S10: models");
    uint32_t *kid = (uint32_t *)malloc((3ull * f->nc + 1) * 4);
    SF_NEED(kid != NULL, "out of memory");
    *kids = kid;
    memset(kid, 0xFF, 12ull * f->nc);
    int keyed = 0;
    uint64_t decoded = 0;
    uint8_t *used = (uint8_t *)calloc(f->ns + 1, 1);                  /* row spaces of bytes, each for one column */
    SF_NEED(used != NULL, "out of memory");
#define SF_COL(ok, ...) do { if (!(ok)) { free(used); return sf_no(err, errlen, __VA_ARGS__); } } while (0)
    for (uint32_t i = 0; i < f->nc; i++) {
        const V5Col *c = &f->cols[i].c;
        SF_COL(c->stages == 1, "S12: column %u is compressed", i);
        SF_COL(!c->quality && !c->order && !v5f_r32(cm + 40ull * i + 20), "3: column %u has an order or a loss", i);
        SF_COL(!c->width || !c->rows || c->parts, "3: column %u: its rows are not stored", i);
        SF_COL(c->extra_len - 4u * c->rank <= SF_TAIL, "limit: the description of column %u is too long", i);
        uint32_t tail = c->extra_len - 4u * c->rank;
        decoded = c->width && c->rows > UINT64_MAX / 2 / c->width ? UINT64_MAX / 2 : decoded + c->rows * c->width < decoded ? UINT64_MAX / 2 : decoded + c->rows * c->width;
        if (c->role == 0) {
            SF_COL(c->parent == V5_NONE && !c->space, "3: column %u is part of another one", i);
            SF_COL(!memchr(c->name, 0, c->name_len), "S15: a zero byte in the name of column %u", i);
            if (sf_strings(c)) SF_COL(!c->rank && !tail && !c->parts, "3: column %u: a text with something of its own", i);
            else if (c->dtype >= 0xE1 && c->dtype <= 0xE6) {
                uint32_t d = c->dtype, r = c->rank;
                SF_COL(sf_num(c->elem) && !tail, "3: column %u: arrays of another kind", i);
                SF_COL(d == 0xE1 ? r == 2 || r == 3 : d == 0xE2 ? r == 4 : d == 0xE3 ? r == 1 || r == 2 : d == 0xE4 ? r == 1 : d == 0xE5 ? r == 2 : r >= 1, "3: column %u: wrong number of dimensions", i);
                SF_COL(c->width, "3: column %u: an axis of length 0", i);
            } else if (c->dtype >= 0xC0004000u) SF_COL(c->elem == 0x43 && !c->rank && !tail, "3: column %u: not a plain decimal", i);
            else {
                SF_COL((sf_num(c->dtype) || c->dtype == 0x30 || (c->dtype >= 0x70 && c->dtype <= 0x72)) && c->elem == c->dtype && !c->rank, "3: column %u: a type that is not allowed", i);
                if (tail) {
                    static const char *const u[] = {"Y", "M", "W", "D", "h", "m", "s", "ms", "us", "ns"};
                    int ok = 0;
                    for (int k = 0; k < 10 && c->dtype == 0x43; k++) { char t[40]; int n = snprintf(t, sizeof t, "{\"datetime\": \"%s\"}", u[k]); ok |= tail == (uint32_t)n && !memcmp(c->extra, t, tail); }
                    SF_COL(ok, "3: column %u: a description that is not allowed", i);
                }
            }
        } else {
            SF_COL(c->parent != V5_NONE && c->name[0] == 0, "S15: column %u has a role, but is not hidden under another one", i);
            const V5Col *p = &f->cols[c->parent].c;
            int what = c->role == 1 ? SF_VALID : c->role == 2 ? SF_ENDS : c->role == 3 ? SF_BYTES : -1;
            SF_COL(what >= 0 && p->role == 0, "3: column %u: a role that is not allowed", i);
            SF_COL(c->elem == c->dtype && !c->rank && !tail && !c->nulls, "3: column %u: not a plain part of a column", i);
            SF_COL(kid[3 * c->parent + what] == V5_NONE, "3: column %u: a second part of one kind", i);
            kid[3 * c->parent + what] = i;
            if (what == SF_VALID) { keyed = 1; SF_COL(c->dtype == 0x50 && !c->space, "3: column %u: a bad validity column", i); }
            else {
                SF_COL(sf_strings(p), "3: column %u: ends or bytes of a column that has none", i);
                if (what == SF_ENDS) SF_COL(c->dtype == 0x53 && !c->space, "3: column %u: bad ends", i);
                else { SF_COL(c->dtype == 0x50 && c->space && !used[c->space], "3: column %u: bad bytes", i); used[c->space] = 1; }
            }
        }
    }
    for (uint32_t i = 0; i < f->nc; i++) {
        const V5Col *c = &f->cols[i].c;
        if (c->role) continue;
        uint32_t *k = kid + 3ull * i;
        int dt = c->dtype == 0x43 && c->extra_len;
        SF_COL(!dt || k[SF_VALID] == V5_NONE, "3: column %u: a time with a validity column", i);
        SF_COL(dt || !c->nulls == (k[SF_VALID] == V5_NONE), "3: column %u: the number of nulls does not fit", i);
        if (!sf_strings(c)) continue;
        SF_COL(k[SF_ENDS] != V5_NONE && k[SF_BYTES] != V5_NONE, "3: column %u: a text without ends or bytes", i);
        const uint8_t *s = f->spaces + 24ull * f->cols[k[SF_BYTES]].c.space;
        SF_COL(!v5f_r32(s + 4) && v5f_r32(s + 16) == k[SF_ENDS], "3: column %u: its bytes are not those of its ends", i);
    }
    for (uint32_t s = 1; s < f->ns; s++) SF_COL(used[s], "3: a row space without a use");
    free(used);
#undef SF_COL
    SF_NEED(!lim || !lim->max_decoded || decoded <= lim->max_decoded, "limit: %llu bytes of values", (unsigned long long)decoded);
    SF_NEED(h[34] == keyed && zero(h + 35, 33), "S11: special values that are not allowed");
    uint64_t chunks = 0;
    for (uint32_t i = 0; i < f->np; i++) {
        const v5f_Part *p = &f->parts[i];
        uint32_t n = p->ncols;
        SF_NEED(p->nprog == 1 && !(p->flags & 3) && !p->su, "S13: partition %u is not plain", i);
        SF_NEED((chunks += p->nchunks) <= SF_CHUNKS, "limit: too many chunks");
        const uint8_t *g = f->pa + v5f_r32(f->master + 32 + 80ull * i + 24);
        uint32_t len = v5f_r16(g), at = (uint32_t)up(4 + n, 8);
        g += 8;
        SF_NEED(n <= 127 && len == at + 16 * n && g[0] == 2 * n && g[1] == n && g[2] == n && (g[3] == 1 || g[3] == 2 || g[3] == 4) && zero(g + 4 + n, at - 4 - n), "S14: the program of partition %u", i);
        for (uint32_t k = 0; k < n; k++) {
            uint8_t want[16] = {V5_LOAD, (uint8_t)k, 0, 0, 0, 0, 0, 0, V5_EMIT, 0, (uint8_t)k, 0};
            wn(want + 12, p->cols[k], 4);
            SF_NEED(g[4 + k] == k && !memcmp(g + at + 16 * k, want, 16), "S14: the program of partition %u", i);
            uint64_t w = f->cols[p->cols[k]].c.width, rows = p->chunk < 32 && 1ull << p->chunk < p->rows ? 1ull << p->chunk : p->rows;
            SF_NEED(w <= SF_CHUNK && rows <= SF_CHUNK / w, "limit: a chunk of partition %u is too large", i);
        }
    }
    return 0;
}

/* bytes a .. b of chunk q within its partition's block; the tables were loaded */
static void sf_chunk(const v5f_Part *p, uint32_t q, uint64_t *a, uint64_t *b) {
    const uint8_t *nd = p->tables + p->table + (q >> 8) * node_size(p);
    uint32_t j = q & 255;
    *a = p->blobs + r64(nd) + (j ? rn(nd + 8 + (uint64_t)(j - 1) * p->ow, p->ow) : 0);
    *b = p->blobs + r64(nd) + rn(nd + 8 + (uint64_t)j * p->ow, p->ow);
}
static uint64_t sf_rows(const v5f_Part *p, uint32_t q) { return q + 1 == p->nchunks ? p->rows - ((uint64_t)q << p->chunk) : 1ull << p->chunk; }
static uint32_t sf_lw(const V5File *f, const v5f_Part *p) { (void)f; return p->prog[0][3]; }
/* one chunk, bytes b .. b + len: the lengths are those that follow from the rows, the checksums are right */
static int sf_chunk_ok(const V5File *f, const v5f_Part *p, uint32_t q, const uint8_t *b, uint64_t len, char *err, size_t errlen) {
    uint32_t n = p->ncols, lw = sf_lw(f, p);
    uint64_t rows = sf_rows(p, q), at = (4ull + lw) * n;
    SF_NEED(len >= at, "2.1: a chunk is too short");
    uint32_t c0 = v5_crc(0, b + 4ull * n, (uint64_t)lw * n);
    for (uint32_t k = 0; k < n; k++) {
        uint64_t w = rows * f->cols[p->cols[k]].c.width;
        SF_NEED(rn(b + 4ull * n + (uint64_t)lw * k, lw) == w && w <= len - at, "2.1: a chunk does not hold its rows");
        SF_NEED(SUMS_OFF || v5_crc(c0, b + at, w) == v5f_r32(b + 4ull * k), "chunk CRC mismatch");
        at += w;
    }
    SF_NEED(at == len, "2.1: a chunk does not hold its rows");
    return 0;
}
/* smallest and largest value of m elements as 8 byte bounds. 0: only NaN */
static int sf_range(uint32_t e, const uint8_t *p, uint64_t m, uint8_t lo[8], uint8_t hi[8]) {
#define SF_INT(T, W) do { T l, h; memcpy(&l, p, sizeof l); h = l; for (uint64_t i = 1; i < m; i++) { T v; memcpy(&v, p + i * sizeof v, sizeof v); if (v < l) l = v; if (v > h) h = v; } W a = l, b = h; memcpy(lo, &a, 8); memcpy(hi, &b, 8); return 1; } while (0)
#define SF_FLT(T) do { double l = 0, h = 0; int any = 0; for (uint64_t i = 0; i < m; i++) { T v; memcpy(&v, p + i * sizeof v, sizeof v); if (v != v) continue; if (!any) { l = h = v; any = 1; } else { if (v < l) l = v; if (v > h) h = v; } } memcpy(lo, &l, 8); memcpy(hi, &h, 8); return any; } while (0)
    switch (e) {
    case 0x40: SF_INT(int8_t, int64_t); case 0x41: SF_INT(int16_t, int64_t); case 0x42: SF_INT(int32_t, int64_t); case 0x43: SF_INT(int64_t, int64_t);
    case 0x62: SF_FLT(float); case 0x63: SF_FLT(double);
    case 0x51: case 0x71: SF_INT(uint16_t, uint64_t); case 0x52: case 0x72: SF_INT(uint32_t, uint64_t); case 0x53: SF_INT(uint64_t, uint64_t);
    default: SF_INT(uint8_t, uint64_t);
    }
#undef SF_INT
#undef SF_FLT
}
static int sf_le(uint32_t e, const uint8_t *a, const uint8_t *b) {                  /* a bound that is NaN holds nothing */
    double x, y;
    if (e >> 4 != 6) return !above(e, a, b);
    memcpy(&x, a, 8); memcpy(&y, b, 8);
    return x <= y;
}
/* the level table of a partition: every value lies between the bounds of its chunk, and these inside those above */
static int sf_levels(const V5File *f, const v5f_Part *p, const uint8_t *block, char *err, size_t errlen) {
    const uint8_t *t = p->tables;
    uint32_t n = p->ncols, lw = sf_lw(f, p);
    SF_NEED(t[0] == n && zero(t + 1, 7) && zero(t + 8 + 4ull * n, up(4ull * n, 8) - 4ull * n), "bad level table");
    uint64_t at = 8 + up(4ull * n, 8), leaf = 0;
    for (uint32_t k = 0; k < n; k++) { const V5Col *c = &f->cols[p->cols[k]].c; SF_NEED(v5f_r32(t + 8 + 4 * k) == p->cols[k] && c->elem != 0x61 && !c->rank, "bad level table"); }
    uint64_t prev = 0;
    for (unsigned l = p->levels - 1u; l; l--) {
        uint64_t m = nodes_at(p->nchunks, l);
        for (uint32_t k = 0; prev && k < n; k++) {
            uint32_t e = f->cols[p->cols[k]].c.elem;
            const uint8_t *here = t + at + 16 * m * k, *top = t + prev + 16 * nodes_at(p->nchunks, l + 1) * k;
            for (uint64_t i = 0; i < m; i++) SF_NEED(sf_le(e, top + 16 * (i >> 8), here + 16 * i) && sf_le(e, here + 16 * i + 8, top + 16 * (i >> 8) + 8), "a level table does not hold what is below it");
        }
        prev = leaf = at; at += 16 * m * n;
    }
    for (uint32_t q = 0; q < p->nchunks; q++) {
        uint64_t a, b, rows = sf_rows(p, q);
        sf_chunk(p, q, &a, &b);
        a += (4ull + lw) * n;
        for (uint32_t k = 0; k < n; k++) {
            const V5Col *c = &f->cols[p->cols[k]].c; uint8_t lo[8], hi[8];
            const uint8_t *z = t + leaf + 16ull * p->nchunks * k + 16ull * q;
            if (sf_range(c->elem, block + a, rows, lo, hi)) SF_NEED(sf_le(c->elem, z, lo) && sf_le(c->elem, hi, z + 8), "a value is outside of its level table");
            a += rows * c->width;
        }
    }
    return 0;
}

/* rows of a column from row on, up to the end of the chunk: where they lie in the checked copy */
typedef struct { const V5File *f; const v5f_Col *c; uint32_t col, k; } SfCur;
static const uint8_t *sf_at(SfCur *u, uint64_t row, uint64_t *n) {
    while (row >= u->f->parts[u->c->plist[u->k]].first + u->f->parts[u->c->plist[u->k]].rows) u->k++;
    const v5f_Part *p = &u->f->parts[u->c->plist[u->k]];
    uint64_t x = row - p->first, a, b;
    uint32_t q = (uint32_t)(x >> p->chunk);
    sf_chunk(p, q, &a, &b);
    a += (4ull + sf_lw(u->f, p)) * p->ncols;
    uint64_t rows = sf_rows(p, q), in = x - ((uint64_t)q << p->chunk);
    for (uint32_t t = 0; p->cols[t] != u->col; t++) a += rows * u->f->cols[p->cols[t]].c.width;
    *n = rows - in;
    return u->f->mem + p->off + a + in * u->c->c.width;
}
static SfCur sf_cur(const V5File *f, uint32_t col) { SfCur u = {f, &f->cols[col], col, 0}; return u; }
static int sf_finite(uint32_t e, const uint8_t *p, uint64_t n) {
    if (e == 0x61) for (uint64_t i = 0; i < n; i++) { if ((p[2 * i + 1] & 0x7C) == 0x7C) return 0; }
    else if (e == 0x62) for (uint64_t i = 0; i < n; i++) { if ((v5f_r32(p + 4 * i) & 0x7F800000u) == 0x7F800000u) return 0; }
    else if (e == 0x63) for (uint64_t i = 0; i < n; i++) if ((r64(p + 8 * i) & 0x7FF0000000000000ull) == 0x7FF0000000000000ull) return 0;
    return 1;
}
/* a text cut into pieces at any byte: keep holds the start of a character that goes on in the next piece */
typedef struct { uint8_t keep[4]; unsigned n; } SfUtf;
static int sf_utf8(SfUtf *u, const uint8_t *p, uint64_t n) {
    while (u->n && n) {
        unsigned want = u->keep[0] >= 0xF0 ? 4 : u->keep[0] >= 0xE0 ? 3 : 2;
        if (u->n > 3) return 0;                                        /* never: n stays below want */
        u->keep[u->n++] = *p++; n--;
        if (u->n == want) { if (!wj_utf8(u->keep, want)) return 0; u->n = 0; }
    }
    unsigned back = 0;
    for (unsigned k = 1; k <= 3 && k <= n; k++) {
        uint8_t c = p[n - k];
        if ((c & 0xC0) == 0x80) continue;
        if (c >= 0xC0 && k < (c >= 0xF0 ? 4u : c >= 0xE0 ? 3u : 2u)) back = k;
        break;
    }
    if (!wj_utf8(p, n - back)) return 0;
    if (back) { memcpy(u->keep, p + n - back, back); u->n = back; }
    return 1;
}
/* what S 3 asks of the values of one column */
static int sf_values(const V5File *f, uint32_t i, const uint32_t *kid, int no_nan, char *err, size_t errlen) {
    const V5Col *c = &f->cols[i].c;
    uint64_t rows = c->rows, nulls = 0, n, m;
    int text = sf_strings(c), nm = (int)(c->name_len > 100 ? 100 : c->name_len);
#define SF_VAL(ok, msg) SF_NEED(ok, "column '%.*s': %s", nm, c->name, msg)
    int has = kid[SF_VALID] != V5_NONE;
    SfCur cv = sf_cur(f, has ? kid[SF_VALID] : i), cx = sf_cur(f, text ? kid[SF_ENDS] : i);
    uint64_t prev = 0, w = f->cols[cx.col].c.width;
    int dt = c->dtype == 0x43 && c->extra_len;
    for (uint64_t r = 0; r < rows; r += n) {
        const uint8_t *x = sf_at(&cx, r, &n), *v = NULL;
        if (has) { v = sf_at(&cv, r, &m); if (m < n) n = m; }
        for (uint64_t k = 0; v && k < n; k++) {
            SF_VAL(v[k] <= 1, "a validity byte is not 0 or 1");
            if (v[k]) continue;
            nulls++;
            if (!text) SF_VAL(zero(x + k * w, w), "a value under a null");
        }
        if (text) for (uint64_t k = 0; k < n; k++) {
            uint64_t e = r64(x + 8 * k);
            SF_VAL(e >= prev, "ends that fall");
            SF_VAL(!v || v[k] || e == prev, "a value under a null");
            SF_VAL(e - prev <= SF_CHUNK, "a row is larger than 16 MiB");
            prev = e;
        }
        else if (c->dtype == 0x30) { uint8_t any = 0; for (uint64_t k = 0; k < n; k++) any |= x[k]; SF_VAL(any <= 1, "a bool that is not 0 or 1"); }
        else if (c->dtype == 0x70) { uint8_t any = 0; for (uint64_t k = 0; k < n; k++) any |= x[k]; SF_VAL(any < 0x80, "not a character"); }
        else if (c->dtype == 0x71 || c->dtype == 0x72) for (uint64_t k = 0; k < n; k++) { uint64_t q = rn(x + k * w, (unsigned)w); SF_VAL(q <= 0x10FFFF && (q < 0xD800 || q > 0xDFFF), "not a character"); }
        else if (dt) for (uint64_t k = 0; k < n; k++) nulls += r64(x + 8 * k) == 1ull << 63;
        if (no_nan && c->elem >= 0x61 && c->elem <= 0x63) SF_VAL(sf_finite(c->elem, x, n * (w / elem_size(c->elem))), "NaN or an infinity");
    }
    SF_VAL(nulls == c->nulls, "another number of nulls than its description says");
    if (!text) return 0;
    uint32_t b = kid[SF_BYTES];
    uint64_t total = f->cols[b].c.rows, r = 0, left = 0;
    SF_VAL(prev == total, "the last end is not the number of bytes");
    if (c->dtype != 0x90 || !total) return 0;
    SfCur cb = sf_cur(f, b), ce = sf_cur(f, kid[SF_ENDS]);
    SfUtf u = {{0}, 0};
    const uint8_t *e = NULL;
    for (uint64_t at = 0; at < total; at += n) {                       /* the text is UTF-8 as a whole, and no row starts inside a character */
        const uint8_t *p = sf_at(&cb, at, &n);
        SF_VAL(sf_utf8(&u, p, n), "text that is not UTF-8");
        for (;;) {
            if (!left) { if (r == rows) break; e = sf_at(&ce, r, &left); }
            uint64_t z = r64(e);
            if (z >= at + n) break;
            SF_VAL((p[z - at] & 0xC0) != 0x80, "text that is not UTF-8");
            e += 8; left--; r++;
        }
    }
    SF_VAL(!u.n, "text that is not UTF-8");
#undef SF_VAL
    return 0;
}

typedef struct { V5File *f; const uint32_t *kids; int no_nan; pthread_mutex_t lock; uint64_t first; int bad; char err[256]; } SfJob;
static void sf_job(uint64_t k, void *ctx) {                             /* 0: the digest of all data; then the partitions; then the columns */
    SfJob *j = (SfJob *)ctx;
    V5File *f = j->f;
    char e[256] = "";
    int rc = 0;
    uint8_t dg[32];
    if (!k) {                                                             /* version 6: open_common compared it */
        if (!SUMS_OFF && f->ver < 6) { v9_sha256(f->mem + f->dstart, f->len - 72 - f->dstart, dg); if (memcmp(dg, f->fixed + VCOL_B_DATA_SHA, 32)) rc = sf_no(e, sizeof e, "data digest mismatch"); }
    } else if (k <= f->np) {
        const v5f_Part *p = &f->parts[k - 1];
        const uint8_t *b = f->mem + p->off;
        uint64_t x = p->blobs, y = 0, te = p->table + (uint64_t)(p->nchunks / 256) * node_size(p) + (p->nchunks % 256 ? 8 + (uint64_t)(p->nchunks % 256) * p->ow : 0);
        if (!SUMS_OFF) { if (part_digest(f, p, b, dg) || memcmp(dg, f->master + 32 + 80 * (k - 1) + 48, 32)) rc = sf_no(e, sizeof e, "partition digest mismatch"); }
        for (uint32_t q = 0; q < p->nchunks && !rc; q++) { sf_chunk(p, q, &x, &y); rc = sf_chunk_ok(f, p, q, b + x, y - x, e, sizeof e); }
        if (!rc && (!zero(b + te, p->blobs - te) || !zero(b + y, p->len - y))) rc = sf_no(e, sizeof e, "S16: padding that is not zero");
        if (!rc && p->flags & 4) rc = sf_levels(f, p, b, e, sizeof e);
    }
    if (rc) { VCOL_LOCK(&j->lock, "safe jobs"); if (!j->bad || k < j->first) { j->bad = 1; j->first = k; memcpy(j->err, e, sizeof e); } VCOL_UNLOCK(&j->lock); }
}
static void sf_col_job(uint64_t k, void *ctx) {
    SfJob *j = (SfJob *)ctx;
    char e[256] = "";
    if (j->f->cols[k].c.role || !sf_values(j->f, (uint32_t)k, j->kids + 3 * k, j->no_nan, e, sizeof e)) return;
    VCOL_LOCK(&j->lock, "safe jobs"); if (!j->bad || k < j->first) { j->bad = 1; j->first = k; memcpy(j->err, e, sizeof e); } VCOL_UNLOCK(&j->lock);
}
/* vcol.hashes, when it is there: every hash is that of its bytes. In version 6 they are the leaves of the partitions, so those of a partition also give its digest */
static int sf_hashes(V5File *f, char *err, size_t errlen) {
    const uint8_t *md = f->head + f->hlen + 72, *x = f->extra[1], *r, *mt = f->master;
    if (v5f_r16(md + 6) != 4 || v5f_r32(x + 28) != 11) return 0;      /* sf_rules: it is the first record, or not there */
    r = x + 16 + 24ull * v5f_r32(x + 4) + 11;
    uint64_t len = v5f_r32(x + 36), next = 0, start = 48 + 16ull * f->np;
    uint8_t dg[32];
    if (len < start || memcmp(r, f->ver > 5 ? "HSH5\2\1\0" : "HSH5\1\1\0", 8) || v5f_r32(r + 8) != f->np || v5f_r32(r + 12)) return sf_no(err, errlen, "vcol.hashes: bad head");
    for (uint32_t i = 0; i < f->np; i++) {
        const uint8_t *q = r + 48 + 16ull * i;
        uint64_t n = 1 + (q[12] > 16 ? 0 : dig_groups(f->parts[i].nchunks, q[12]));
        if (q[12] > 16 || (f->ver > 5 && q[12] != f->parts[i].group) || q[13] || q[14] || q[15] || r64(q) != next || v5f_r32(q + 8) != n) return sf_no(err, errlen, "vcol.hashes: bad number of hashes");
        next += n;
    }
    if (len != start + 32 * next) return sf_no(err, errlen, "vcol.hashes: bad length");
    if (SUMS_OFF) return 0;
    if (f->ver > 5) {
        sha_tag(SHA_LEAF, f->mem + r64(mt + 16), r64(mt + 24), dg);
        if (memcmp(dg, r + 16, 32)) return sf_no(err, errlen, "vcol.hashes: the programs");
        for (uint32_t i = 0; i < f->np; i++) {                              /* the leaves themselves are compared through the digest of the partition */
            sha_tag(SHA_PART, r + start + 32 * r64(r + 48 + 16ull * i), 32 * (uint64_t)v5f_r32(r + 48 + 16ull * i + 8), dg);
            if (memcmp(dg, mt + 32 + 80ull * i + 48, 32)) return sf_no(err, errlen, "vcol.hashes: a partition");
        }
        return 0;
    }
    v9_sha256(f->mem + r64(mt + 16), r64(mt + 24), dg);
    if (memcmp(dg, r + 16, 32)) return sf_no(err, errlen, "vcol.hashes: the programs");
    for (uint32_t i = 0; i < f->np; i++) {
        const v5f_Part *p = &f->parts[i];
        const uint8_t *b = f->mem + p->off, *h = r + start + 32 * r64(r + 48 + 16ull * i);
        int s = r[48 + 16ull * i + 12];
        uint64_t groups = dig_groups(p->nchunks, (unsigned)s), at = p->blobs, x0, x1;
        v9_sha256(b, p->blobs, dg);
        if (memcmp(dg, h, 32)) return sf_no(err, errlen, "vcol.hashes: a partition");
        for (uint64_t g = 0; g < groups; g++) {
            if (g + 1 == groups) x0 = p->len; else sf_chunk(p, (uint32_t)((g + 1) << s), &x0, &x1);
            if (x0 < at || x0 > p->len) return sf_no(err, errlen, "vcol.hashes: a group");
            v9_sha256(b + at, x0 - at, dg);
            if (memcmp(dg, h + 32 * (1 + g), 32)) return sf_no(err, errlen, "vcol.hashes: a group");
            at = x0;
        }
    }
    return 0;
}
/* all bytes and values of a file in memory whose structure is right */
static int sf_all(V5File *f, const uint32_t *kids, int no_nan, char *err, size_t errlen) {
    const int threads = f->len < 1u << 20 ? 1 : threads_for(0);
    SfJob j = {.f = f, .kids = kids, .no_nan = no_nan};
    for (uint32_t i = 0; i < f->np; i++) if (load_tables(f, &f->parts[i], err, errlen)) return -1;
    if (sf_hashes(f, err, errlen)) return -1;
    pthread_mutex_init(&j.lock, NULL);
    w5_map(threads, f->np + 1ull, sf_job, &j);
    if (!j.bad) w5_map(threads, f->nc, sf_col_job, &j);
    pthread_mutex_destroy(&j.lock);
    if (j.bad && err && errlen) snprintf(err, errlen, "%s", j.err);
    return j.bad ? -1 : 0;
}

/* a file whole into memory of our own */
static uint8_t *sf_load(const char *path, uint64_t most, uint64_t *len, char *err, size_t errlen) {
    int fd = v9_open(path, (O_RDONLY | O_CLOEXEC | O_NONBLOCK) | O_BINARY);      /* a pipe of that name does not hold us up */
    V9Stat st;
    if (fd < 0) { box_fail(err, errlen, "%s: %s", path, strerror(errno)); return NULL; }
    uint8_t *b = NULL;
    if (v9_fstat(fd, &st) || !V9_ISREG(st.st_mode) || st.st_size < 0) box_fail(err, errlen, "%s: not a regular file", path);
    else if ((uint64_t)st.st_size > most) box_fail(err, errlen, "limit: %s has %llu bytes, allowed are %llu", path, (unsigned long long)st.st_size, (unsigned long long)most);
    else if (!(b = (uint8_t *)malloc(st.st_size ? (size_t)st.st_size : 1))) box_fail(err, errlen, "out of memory");
    else if (fec_read_all(fd, b, (uint64_t)st.st_size, 0)) { box_fail(err, errlen, "%s: cannot be read, or became shorter", path); free(b); b = NULL; }
    v9_close_fd(fd);
    if (b) *len = (uint64_t)st.st_size;
    return b;
}
static int vu_schema_of(W5Many *s, VuSchema *out, char *err, size_t errlen);      /* utils.c */
static int sf_schema(W5Many *s, const VuSchema *want, char *err, size_t errlen) {
    VuSchema got;
    if (vu_schema_of(s, &got, err, errlen)) return -1;
    int rc = 0;
    if (got.n != want->n) rc = box_fail(err, errlen, "schema: the file has %u columns, expected %u", got.n, want->n);
    for (uint32_t k = 0; k < want->n && !rc; k++) {
        const VuField *w = &want->f[k];
        int64_t at = vu_schema_find(&got, w->name, w->name_len);
        if (at < 0) { rc = box_fail(err, errlen, "schema: there is no column '%.*s'", (int)w->name_len, w->name); break; }
        const VuField *g = &got.f[at];
        int dt = !strcmp(w->type, "datetime");
        if (strcmp(g->type, w->type) || (dt && g->unit != w->unit) || (!strcmp(w->type, "decimal") && g->places != w->places)) rc = box_fail(err, errlen, "schema: column '%.*s' is %s, expected %s", (int)w->name_len, w->name, g->type, w->type);
        else if (!w->nullable && g->nullable && !dt) rc = box_fail(err, errlen, "schema: column '%.*s' has nulls", (int)w->name_len, w->name);
    }
    vu_schema_free(&got);
    return rc;
}
/* one image that is ours as a table. It has no path: nothing is ever read from the disk again */
static W5Many *sf_table(W5R *r, int profile) {
    W5Many *s = (W5Many *)box_xcalloc(sizeof *s);
    s->profile = profile; s->rfd = -1;
    s->ngroups = 1;
    s->gf = (W5R ***)box_xcalloc(sizeof *s->gf); s->gfirst = (uint64_t **)box_xcalloc(sizeof *s->gfirst); s->gn = (uint32_t *)box_xcalloc(sizeof *s->gn);
    s->gf[0] = (W5R **)box_xcalloc(sizeof *s->gf[0]); s->gfirst[0] = (uint64_t *)box_xcalloc(16);
    s->gf[0][0] = r; s->gfirst[0][1] = w5r_rows(r); s->gn[0] = 1; s->f = s->gf[0]; s->first = s->gfirst[0]; s->n = 1;
    s->rows = s->prows = w5r_rows(r);
    w5set_build_colmap(s);
    return s;
}
/* ---- the signature inside, SIG5 (SPEC-SAFE.md 6.1) */
#define SIG5_LIST 104u
#define SIG5_MOST (24 + 4096 + 8 * 104 + 24)
/* length of the block at the end of a file, 0: there is none, -1: a bad one */
static int64_t sig5_len(const uint8_t *b, uint64_t len) {
    if (len < 24 || memcmp(b + len - 8, "5GIS5GIS", 8)) return 0;
    uint64_t n = r64(b + len - 24);
    return n < 24 + 104 + 24 || n > SIG5_MOST || n % 8 || n >= len ? -1 : (int64_t)n;
}
static int sig5_names(const uint8_t *a, uint64_t n) {                  /* lines name=value in rising order, UTF-8 without control characters */
    if (!n) return 1;
    if (a[n - 1] != '\n' || !wj_utf8(a, n)) return 0;
    const uint8_t *was = NULL; uint64_t wn = 0;
    for (uint64_t at = 0; at < n;) {
        const uint8_t *l = a + at, *e = (const uint8_t *)memchr(l, '\n', n - at), *q = (const uint8_t *)memchr(l, '=', (size_t)(e - l));
        if (!q || q == l) return 0;
        for (const uint8_t *x = l; x < e; x++) if (*x < 32 || *x == 127 || (*x == 0xC2 && x[1] >= 0x80 && x[1] < 0xA0)) return 0;
        uint64_t k = (uint64_t)(q - l), m = k < wn ? k : wn;
        int c = was ? memcmp(was, l, m) : -1;
        if (c > 0 || (!c && wn >= k)) return 0;
        was = l; wn = k; at = (uint64_t)(e - a) + 1;
    }
    return 1;
}
/* version 3: the header as in its own digest (hdr_digest in codec/header.c: sizes, places of repair bytes and a salt count as zero, permissions and types do not) */
static void sig5_message(const uint8_t *b, uint64_t image, const uint8_t *at, uint64_t an, const uint8_t id[32], uint8_t m[152]) {
    static const uint8_t one[4] = {1};
    memcpy(m, "vcol-sig-v3", 12); memcpy(m + 12, one, 4); memcpy(m + 16, &image, 8);
    hdr_digest(b, r64(b + vcol_hdr_at(b) + VCOL_B_HLEN), m + 24);
    v9_sha256(at, an, m + 56); memcpy(m + 88, id, 32); v9_sha256(b + image - 72, 72, m + 120);
}
/* the form of a block, and that the signature of one trusted key in it is right; every trusted one that is there must be. For the tests of the rules in C, and before a
 * signature is added (nkeys 0). A file that is opened is judged by the reader in Rust */
static int sig5_check(const uint8_t *b, uint64_t len, const char *const *keys, uint32_t nkeys, char fp[65], char *err, size_t errlen) {
    int64_t bl = sig5_len(b, len);
    if (bl <= 0) return box_fail(err, errlen, bl ? "signature: a block of a wrong length" : "signature: the file has none");
    uint64_t image = len - (uint64_t)bl, n, an;
    const uint8_t *s = b + image;
    n = v5f_r16(s + 6); an = v5f_r32(s + 16);
    if (memcmp(s, "SIG5\1\0", 6) || !n || n > 8 || r64(s + 8) != image || an > 4096 || v5f_r32(s + 20) || (uint64_t)bl != 24 + up8(an) + 104 * n + 24 || v5f_r32(s + bl - 12) ||
        v5_crc(0, s, (uint64_t)bl - 16) != v5f_r32(s + bl - 16) || !zero(s + 24 + an, up8(an) - an) || !sig5_names(s + 24, an) || image < VCOL_HDR_LEAST + VCOL_STAMP_LEN + FOOT || !vcol_hdr_prefix_ok(b) || r64(b + vcol_hdr_at(b) + VCOL_B_HLEN) > image - FOOT || r64(b + vcol_hdr_at(b) + VCOL_B_HLEN) < vcol_hdr_at(b))
        return box_fail(err, errlen, "signature: a malformed block");
    int found = 0;
    for (uint64_t k = 0; k < n; k++) {
        const uint8_t *e = s + 24 + up8(an) + 104 * k;
        if (v5f_r16(e + 96) != 1 || !zero(e + 98, 6) || (k && memcmp(e - 104, e, 32) >= 0)) return box_fail(err, errlen, "signature: a malformed block");
        char id[65]; hex(e, 32, id);
        for (uint32_t j = 0; j < nkeys; j++) {
            char f[65]; EVP_PKEY *p = load(keys[j], 0, NULL, err, errlen);
            if (!p) return -1;
            int mine = !fingerprint(p, f) && !strcmp(f, id), ok = 1;
            if (mine) {
                uint8_t m[152]; EVP_MD_CTX *c = EVP_MD_CTX_new();
                sig5_message(b, image, s + 24, an, e, m);
                ok = c && EVP_DigestVerifyInit(c, NULL, NULL, NULL, p) == 1 && EVP_DigestVerify(c, e + 32, 64, m, 152) == 1;
                EVP_MD_CTX_free(c);
                if (ok && !found && fp) memcpy(fp, id, 65);
                found = 1;
            }
            EVP_PKEY_free(p);
            if (!ok) return box_fail(err, errlen, "signature: it does not verify");
        }
    }
    return !nkeys || found ? 0 : box_fail(err, errlen, "signature: the file is not signed by a key that is trusted");
}

/* a new file in the place of path, on the disk before it gets its name */
typedef struct { int fd; char tmp[4200]; const char *path; } NewFile;
static int new_file(NewFile *o, const char *path, int mode, char *err, size_t errlen) {
    uint8_t q[8];
    if (vcol_name_free(path, err, errlen)) return -1;
    if (v9_random_bytes(q, 8)) return box_fail(err, errlen, "no random bytes");
    o->path = path;
    if ((size_t)snprintf(o->tmp, sizeof o->tmp, "%s.tmp-%02x%02x%02x%02x%02x%02x%02x%02x", path, q[0], q[1], q[2], q[3], q[4], q[5], q[6], q[7]) >= sizeof o->tmp) return box_fail(err, errlen, "the path is too long");
    vos_made(o->tmp);
    o->fd = v9_open(o->tmp, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, mode);
    return o->fd < 0 ? box_fail(err, errlen, "%s: %s", o->tmp, strerror(errno)) : 0;
}
static int new_put(NewFile *o, const uint8_t *p, uint64_t n) {
    while (n) {
        int64_t k = v9_write(o->fd, p, (size_t)(n > (1u << 30) ? 1u << 30 : n));
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return -1;
        p += k; n -= (uint64_t)k;
    }
    return 0;
}
static int new_done(NewFile *o, int bad, char *err, size_t errlen) {     /* bad: errno says why, or err is written already */
    int why = errno, said = bad > 1;
    if (!bad && v9_fsync(o->fd)) { bad = 1; why = errno; }
    if (v9_close_fd(o->fd) && !bad) { bad = 1; why = errno; }
    if (!bad && v9_rename_replace(o->tmp, o->path)) { bad = 1; why = errno; }
    if (!bad) return 0;
    v9_unlink(o->tmp);
    return said ? -1 : box_fail(err, errlen, "%s: %s", o->path, strerror(why ? why : EIO));
}
static uint8_t *sf_load(const char *path, uint64_t most, uint64_t *len, char *err, size_t errlen);
static int mode_of(const char *path) {                                  /* the permissions of a file that is replaced stay as they are */
#ifdef _WIN32
    (void)path; return 0644;
#else
    struct stat st; return stat(path, &st) ? 0644 : (int)(st.st_mode & 0777);
#endif
}

static int sig5_by(const void *a, const void *b) { return memcmp(a, b, 32); }
static int w5_sign_inside_go(const char *path, const char *key, const char *password, const char *file, const char *when, int64_t version, char fp[65], char *err, size_t errlen) {
    if (err && errlen) err[0] = 0;
    char now[32], line[4200] = "";
    if (when && !strcmp(when, "now")) {
        time_t t = time(NULL); struct tm g;
#ifdef _WIN32
        gmtime_s(&g, &t);
#else
        gmtime_r(&t, &g);
#endif
        strftime(now, sizeof now, "%Y-%m-%dT%H:%M:%SZ", &g); when = now;
    }
    if (when) {
        static const char form[] = "dddd-dd-ddTdd:dd:ddZ";
        int ok = strlen(when) == 20;
        for (int k = 0; ok && k < 20; k++) ok = form[k] == 'd' ? when[k] >= '0' && when[k] <= '9' : when[k] == form[k];
        if (!ok) return box_fail(err, errlen, "time is written as YYYY-MM-DDTHH:MM:SSZ");
    }
    uint8_t block[SIG5_MOST] = {0}, *at = block + 24;
    uint64_t an = 0, len = 0, n = 0;
    int l = 0;
    if (file) l += snprintf(line + l, sizeof line - (size_t)l, "file=%s\n", file);
    if (when && l < 4096) l += snprintf(line + l, sizeof line - (size_t)l, "time=%s\n", when);
    if (version >= 0 && l < 4096) l += snprintf(line + l, sizeof line - (size_t)l, "version=%lld\n", (long long)version);
    if (l > 4096 || !sig5_names((const uint8_t *)line, (uint64_t)l) || (file && strchr(file, '\n'))) return box_fail(err, errlen, "a signed name is too long or has control characters");
    an = (uint64_t)l; memcpy(at, line, an);
    /* only a file that the safe reader accepts is signed */
    W5SafeOpt o = {.limits = {.max_file_bytes = 1ull << 40}};
    W5Many *s = w5set_open_safe(path, &o, NULL, err, errlen);
    if (!s) return -1;
    w5set_close(s);
    EVP_PKEY *k = load(key, 1, password, err, errlen);
    if (!k) return -1;
    int rc = -1;
    uint8_t *b = sf_load(path, 1ull << 40, &len, err, errlen), id[32], raw[32], m[152];
    size_t rl = 32, sl = 64;
    char f[65];
    if (!b) goto out;
    if (w5_fec_logical_end_buf(b, len) != len) { box_fail(err, errlen, "the file has repair bytes: sign it first, then make them (they stand behind a signature)"); goto out; }
    int64_t bl = sig5_len(b, len);
    uint64_t image = len;
    uint8_t had[8][104];
    if (bl) {
        if (sig5_check(b, len, NULL, 0, NULL, err, errlen)) goto out;
        image = len - (uint64_t)bl;
        const uint8_t *q = b + image; uint64_t qn = v5f_r32(q + 16);
        if (an && (an != qn || memcmp(at, q + 24, an))) { box_fail(err, errlen, "the file is signed with another name, time or version: take these signatures off first, or give none"); goto out; }
        memset(at, 0, an); memcpy(at, q + 24, qn); an = qn;
        n = v5f_r16(q + 6); memcpy(had, q + 24 + up8(qn), 104 * n);
    }
    if (EVP_PKEY_get_raw_public_key(k, raw, &rl) != 1 || rl != 32 || fingerprint(k, f)) { box_fail(err, errlen, "cannot read the public key"); goto out; }
    v9_sha256(raw, 32, id);
    uint64_t me = 0;
    while (me < n && memcmp(had[me], id, 32)) me++;                      /* the same key again: its signature is replaced */
    if (me == 8) { box_fail(err, errlen, "a file has at most 8 signatures"); goto out; }
    memset(had[me], 0, 104); memcpy(had[me], id, 32); had[me][96] = 1;
    if (me == n) n++;
    sig5_message(b, image, at, an, id, m);
    EVP_MD_CTX *c = EVP_MD_CTX_new();
    int ok = c && EVP_DigestSignInit(c, NULL, NULL, NULL, k) == 1 && EVP_DigestSign(c, had[me] + 32, &sl, m, 152) == 1 && sl == 64;
    EVP_MD_CTX_free(c);
    if (!ok) { box_fail(err, errlen, "cannot sign"); goto out; }
    qsort(had, n, 104, sig5_by);
    uint64_t total = 24 + up8(an) + 104 * n + 24; uint32_t v;
    memcpy(block, "SIG5\1", 5); block[6] = (uint8_t)n; memcpy(block + 8, &image, 8); v = (uint32_t)an; memcpy(block + 16, &v, 4);
    memcpy(block + 24 + up8(an), had, 104 * n);
    memcpy(block + total - 24, &total, 8); v = v5_crc(0, block, total - 16); memcpy(block + total - 16, &v, 4); memcpy(block + total - 8, "5GIS5GIS", 8);
    if (!hdr_grows(b)) hdr_size_put(b, image + total);                /* the size in the prefix is that of the whole file; the signature does not cover it */
    NewFile w;
    if (new_file(&w, path, mode_of(path), err, errlen)) goto out;
    rc = new_done(&w, new_put(&w, b, image) || new_put(&w, block, total), err, errlen);
    if (!rc && fp) memcpy(fp, f, 65);
out:
    EVP_PKEY_free(k); free(b);
    return rc;
}
int w5_sign_inside(const char *path, const char *key, const char *password, const char *file, const char *when, int64_t version, char fp[65], char *err, size_t errlen) {
    VlogHook c_ = vlog_in(-1, VCOL_SUB_SIGN, err, errlen);
    int rc_ = cln_before(path, err, errlen) ? -1 : w5_sign_inside_go(path, key, password, file, when, version, fp, err, errlen);
    VLOG_DONE(c_, rc_, path, 0);
    return rc_;
}
static int w5_sign_remove_go(const char *path, char *err, size_t errlen) {
    uint64_t len;
    if (err && errlen) err[0] = 0;
    uint8_t *b = sf_load(path, 1ull << 40, &len, err, errlen);
    if (!b) return -1;
    int rc = sig5_check(b, len, NULL, 0, NULL, err, errlen);
    if (!rc && !hdr_grows(b)) hdr_size_put(b, len - (uint64_t)sig5_len(b, len));
    NewFile w;
    if (!rc && !(rc = new_file(&w, path, mode_of(path), err, errlen))) rc = new_done(&w, new_put(&w, b, len - (uint64_t)sig5_len(b, len)), err, errlen);
    free(b);
    return rc;
}
int w5_sign_remove(const char *path, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(-1, VCOL_SUB_SIGN, err, errlen);
    int rc_ = w5_sign_remove_go(path, err, errlen);
    VLOG_DONE(c_, rc_, path, 0);
    return rc_;
}

/* ---- encrypted files, .vcolx (SPEC-SAFE.md 7) */
#define SEAL_AT VCOL_HDR_PREFIX_LEN                                    /* before it the prefix of every Vcol file, which says that everything is encrypted, how long the file is and what may be done with it */
#define SEAL_HEAD (SEAL_AT + 80)
#define SEAL_FRAME 65536u
#define SEAL_TAG 16u
static const uint8_t seal_start[16] = "VCOLSEAL\1\0\1\20\0\0\0";
/* the prefix of an encrypted file of `size` bytes. of: that of the file inside, whose permissions stay readable; nothing else of it does */
static void seal_prefix(uint8_t out[VCOL_HDR_PREFIX_LEN], const uint8_t of[VCOL_HDR_PREFIX_LEN], uint64_t size) {
    uint8_t h[VCOL_HDR_FIRST];
    VHead k = hdr_plain;
    if (vcol_hdr_prefix_ok(of)) k.may = of[VCOL_OFF_MAY];
    hdr_new(h, &k);
    h[VCOL_OFF_FLAGS] |= VCOL_F_ENC_ALL;
    hdr_size_put(h, size);
    hdr_digest(h, VCOL_HDR_PREFIX_LEN, h + VCOL_OFF_HDR_SHA);
    memcpy(out, h, VCOL_HDR_PREFIX_LEN);
}
/* 0: these are not the first n bytes of an encrypted file, else its version. More than that is not known before a key fits */
static int seal_version(const uint8_t *b, uint64_t n) {
    return n >= SEAL_AT + 10 && vcol_hdr_prefix_ok(b) && hdr_enc(b) == VCOL_F_ENC_ALL && !memcmp(b + SEAL_AT, "VCOLSEAL", 8) ? v5f_r16(b + SEAL_AT + 8) : 0;
}
typedef struct { int fd; uint8_t head[SEAL_HEAD]; EVP_CIPHER_CTX *c; uint64_t frames, size, now; uint8_t *in, *plain; uint32_t have; } Sealed;
static int seal_key(const uint8_t secret[32], const uint8_t salt[32], const char *what, uint8_t out[32]) {     /* HKDF-SHA256, one block of output */
    uint8_t prk[32], info[32]; unsigned n = 32; size_t l = strlen(what);
    memcpy(info, what, l); info[l] = 1;
    int ok = HMAC(EVP_sha256(), salt, 32, secret, 32, prk, &n) && HMAC(EVP_sha256(), prk, 32, info, l + 1, out, &n);
    OPENSSL_cleanse(prk, 32);
    return ok ? 0 : -1;
}
/* one frame; enc: n bytes of text -> n + 16, else back. -1: the tag is wrong */
static int seal_frame(EVP_CIPHER_CTX *c, int enc, const uint8_t head[SEAL_HEAD], uint64_t k, int last, const uint8_t *in, uint32_t n, uint8_t *out) {
    uint8_t nonce[12] = {0}; int l, e;
    memcpy(nonce, &k, 8); nonce[8] = last != 0;
    if (EVP_CipherInit_ex(c, NULL, NULL, NULL, nonce, enc) != 1 || EVP_CipherUpdate(c, NULL, &l, head, SEAL_HEAD) != 1) return -1;
    if (!enc && EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_TAG, SEAL_TAG, (void *)(uintptr_t)(in + n)) != 1) return -1;
    if (EVP_CipherUpdate(c, out, &l, in, (int)n) != 1 || EVP_CipherFinal_ex(c, out + l, &e) != 1) return -1;
    return enc && EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_GET_TAG, SEAL_TAG, out + n) != 1 ? -1 : 0;
}
static EVP_CIPHER_CTX *seal_cipher(const uint8_t secret[32], const uint8_t salt[32], int enc) {
    uint8_t key[32];
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    if (c && (seal_key(secret, salt, "vcol-seal-v1 data", key) || EVP_CipherInit_ex(c, EVP_chacha20_poly1305(), NULL, key, NULL, enc) != 1)) { EVP_CIPHER_CTX_free(c); c = NULL; }
    OPENSSL_cleanse(key, 32);
    return c;
}
static int64_t read_full(int fd, uint8_t *p, uint64_t n, uint64_t off) {     /* fewer only at the end of the file */
    uint64_t at = 0;
    while (at < n) {
        int64_t k = v9_pread(fd, p + at, (size_t)(n - at), off + at);
        if (k < 0 && errno == EINTR) continue;
        if (k < 0) return -1;
        if (!k) break;
        at += (uint64_t)k;
    }
    return (int64_t)at;
}
static void sealed_close(void *ctx) {
    Sealed *s = (Sealed *)ctx;
    if (!s) return;
    if (s->fd >= 0) v9_close_fd(s->fd);
    EVP_CIPHER_CTX_free(s->c);
    if (s->plain) OPENSSL_cleanse(s->plain, SEAL_FRAME);
    free(s->in); free(s->plain); free(s);
}
static int sealed_frame(Sealed *s, uint64_t k) {
    if (s->have && s->now == k) return 0;
    s->have = 0;
    int64_t n = read_full(s->fd, s->in, SEAL_FRAME + SEAL_TAG, SEAL_HEAD + k * (SEAL_FRAME + SEAL_TAG));
    uint64_t want = k + 1 < s->frames ? SEAL_FRAME : s->size - k * SEAL_FRAME;
    if (n < 0 || (uint64_t)n != want + SEAL_TAG || seal_frame(s->c, 0, s->head, k, k + 1 == s->frames, s->in, (uint32_t)want, s->plain)) return -1;
    s->now = k; s->have = (uint32_t)want;
    return 0;
}
static Sealed *sealed_open(const char *path, const uint8_t secret[32], char *err, size_t errlen) {
    Sealed *s = (Sealed *)calloc(1, sizeof *s);
    V9Stat st; uint8_t check[32];
    const char *why = "out of memory";
    if (!s || !(s->in = (uint8_t *)malloc(SEAL_FRAME + SEAL_TAG)) || !(s->plain = (uint8_t *)malloc(SEAL_FRAME))) goto bad;
    s->fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (s->fd < 0 || v9_fstat(s->fd, &st)) { why = strerror(errno); goto bad; }
    why = "encryption: not an encrypted vcol file, or of a version that is not known";
    if (!V9_ISREG(st.st_mode) || st.st_size <= SEAL_HEAD + (int64_t)SEAL_TAG || read_full(s->fd, s->head, SEAL_HEAD, 0) != SEAL_HEAD || !seal_version(s->head, SEAL_HEAD) || memcmp(s->head + SEAL_AT, seal_start, 16)) goto bad;
    uint64_t body = (uint64_t)st.st_size - SEAL_HEAD, full = SEAL_FRAME + SEAL_TAG;
    if ((body - 1) % full < SEAL_TAG || hdr_size_wrong(s->head, (uint64_t)st.st_size)) { why = "encryption: a wrong length"; goto bad; }
    s->frames = (body + full - 1) / full; s->size = body - SEAL_TAG * s->frames;
    if (seal_key(secret, s->head + SEAL_AT + 16, "vcol-seal-v1 check", check) || CRYPTO_memcmp(check, s->head + SEAL_AT + 48, 32)) { why = "encryption: another key"; goto bad; }
    if (!(s->c = seal_cipher(secret, s->head + SEAL_AT + 16, 0)) || sealed_frame(s, s->frames - 1)) { why = "encryption: a frame was changed"; goto bad; }      /* the last one proves the length */
    return s;
bad:
    box_fail(err, errlen, "%s: %s", path, why);
    sealed_close(s);
    return NULL;
}
static int64_t sealed_pread(void *ctx, void *out, size_t n, uint64_t off) {
    Sealed *s = (Sealed *)ctx;
    if (off >= s->size) return 0;
    v5_io_why[0] = 0;
    if (sealed_frame(s, off / SEAL_FRAME)) { snprintf(v5_io_why, sizeof v5_io_why, "encryption: a frame was changed"); return -1; }
    uint64_t skip = off % SEAL_FRAME, k = s->have - skip;
    if (k > n) k = n;
    memcpy(out, s->plain + skip, (size_t)k);
    return (int64_t)k;
}
static int read_sealed_end(Sealed *s, uint8_t end[8]) {
    for (int64_t at = 0, k; at < 8; at += k) if ((k = sealed_pread(s, end + at, (size_t)(8 - at), s->size - 8 + (uint64_t)at)) <= 0) return -1;
    return 0;
}
static uint64_t sealed_size(void *ctx) { return ((Sealed *)ctx)->size; }

static int w5_seal_go(const char *path, const char *out, const uint8_t secret[32], char *err, size_t errlen) {
    if (err && errlen) err[0] = 0;
    uint8_t head[SEAL_HEAD], *in = (uint8_t *)malloc(2 * SEAL_FRAME), *z = (uint8_t *)malloc(SEAL_FRAME + SEAL_TAG);
    EVP_CIPHER_CTX *c = NULL;
    NewFile w;
    int rc = -1, fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) { box_fail(err, errlen, "%s: %s", path, strerror(errno)); goto out; }
    memcpy(head + SEAL_AT, seal_start, 16);
    if (!in || !z || v9_random_bytes(head + SEAL_AT + 16, 32) || seal_key(secret, head + SEAL_AT + 16, "vcol-seal-v1 check", head + SEAL_AT + 48) || !(c = seal_cipher(secret, head + SEAL_AT + 16, 1))) { box_fail(err, errlen, "cannot encrypt"); goto out; }
    int64_t have = read_full(fd, in, SEAL_FRAME, 0);
    if (have <= 0) { box_fail(err, errlen, "%s: %s", path, have ? strerror(errno) : "an empty file"); goto out; }
    V9Stat st;
    if (v9_fstat(fd, &st) || (uint64_t)st.st_size < VCOL_HDR_PREFIX_LEN || have < (int64_t)VCOL_HDR_PREFIX_LEN) { box_fail(err, errlen, "%s: no Vcol file", path); goto out; }
    const uint64_t all = (uint64_t)st.st_size;
    seal_prefix(head, in, SEAL_HEAD + all + SEAL_TAG * ((all + SEAL_FRAME - 1) / SEAL_FRAME));
    uint64_t done = 0;
    if (new_file(&w, out, 0600, err, errlen)) goto out;
    int bad = new_put(&w, head, SEAL_HEAD);
    for (uint64_t k = 0; !bad && have > 0; k++) {                       /* one frame ahead, to know which is the last */
        int64_t next = have == SEAL_FRAME ? read_full(fd, in + SEAL_FRAME, SEAL_FRAME, (k + 1) * SEAL_FRAME) : 0;
        if (next < 0) { bad = 1; break; }
        if (seal_frame(c, 1, head, k, !next, in, (uint32_t)have, z)) { box_fail(err, errlen, "cannot encrypt"); bad = 2; break; }
        bad = new_put(&w, z, (uint64_t)have + SEAL_TAG);
        done += (uint64_t)have;
        memcpy(in, in + SEAL_FRAME, (size_t)next); have = next;
    }
    if (!bad && done != all) { box_fail(err, errlen, "%s: it changed while it was read: begin again", path); bad = 2; }
    rc = new_done(&w, bad < 0 ? 1 : bad, err, errlen);
out:
    if (fd >= 0) v9_close_fd(fd);
    EVP_CIPHER_CTX_free(c);
    if (in) OPENSSL_cleanse(in, 2 * SEAL_FRAME);
    free(in); free(z);
    return rc;
}
int w5_seal(const char *path, const char *out, const uint8_t secret[32], char *err, size_t errlen) {
    VlogHook c_ = vlog_in(-1, VCOL_SUB_SEAL, err, errlen);
    int rc_ = cln_before(path, err, errlen) ? -1 : w5_seal_go(path, out, secret, err, errlen);
    VLOG_DONE(c_, rc_, path, 0);
    return rc_;
}
static int w5_unseal_go(const char *path, const char *out, const uint8_t secret[32], char *err, size_t errlen) {
    if (err && errlen) err[0] = 0;
    Sealed *s = sealed_open(path, secret, err, errlen);
    if (!s) return -1;
    NewFile w;
    int rc = new_file(&w, out, 0600, err, errlen);
    if (!rc) {
        int bad = 0;
        for (uint64_t k = 0; k < s->frames && !bad; k++) {
            if (sealed_frame(s, k)) { box_fail(err, errlen, "%s: encryption: a frame was changed", path); bad = 2; }
            else bad = new_put(&w, s->plain, s->have) ? 1 : 0;
        }
        rc = new_done(&w, bad, err, errlen);
    }
    sealed_close(s);
    return rc;
}
int w5_unseal(const char *path, const char *out, const uint8_t secret[32], char *err, size_t errlen) {
    VlogHook c_ = vlog_in(-1, VCOL_SUB_SEAL, err, errlen);
    int rc_ = w5_unseal_go(path, out, secret, err, errlen);
    VLOG_DONE(c_, rc_, path, 0);
    return rc_;
}
W5Many *w5set_open_sealed(const char *path, const uint8_t secret[32], int profile, char *err, size_t errlen) {
    if (err && errlen) err[0] = 0;
    Sealed *s = sealed_open(path, secret, err, errlen);
    if (!s) return NULL;
    uint8_t end[8];
    if (s->size < 8 || read_sealed_end(s, end) || !memcmp(end, "TRLCVCLV", 8)) { sealed_close(s); box_fail(err, errlen, "%s: a table with changes or a database, encrypted: decrypt it into a file first (w5_unseal)", path); return NULL; }
    W5IO io = {.pread = sealed_pread, .size = sealed_size, .close = sealed_close, .ctx = s};
    W5R *r = w5r_open_io(&io, 0, s->size, profile, err, errlen);          /* closes io when it fails */
    return r ? sf_table(r, profile) : NULL;
}

/* ---- the reader in Rust sees the bytes before any code here does. Only SHA-256 and CRC-32 come from here, for their speed: they read the bytes as numbers and nothing else */
static void sf_hash(int tag, const uint8_t *p, size_t n, uint8_t out[32]) { if (tag < 0) v9_sha256(p, n, out); else sha_tag((uint8_t)tag, p, n, out); }
static uint32_t sf_crc(uint32_t start, const uint8_t *p, size_t n) { return v5_crc(start, p, n); }
#ifndef VCOL_SAFE_RUST
static int sf_none(char *err, size_t errlen) { return box_fail(err, errlen, "this library was built without the safe reader in Rust, so it opens no files from others"); }
int vcol_safe_check(const uint8_t *p, size_t n, const VcolSafeOpt *o, VcolSafeFound *found, char *err, size_t errlen) { (void)p; (void)n; (void)o; (void)found; return sf_none(err, errlen); }
int64_t vcol_safe_unseal(const uint8_t *p, size_t n, const uint8_t *secret, uint8_t *out, char *err, size_t errlen) { (void)p; (void)n; (void)secret; (void)out; return sf_none(err, errlen); }
int64_t vcol_safe_unseal_with(const uint8_t *p, size_t n, const VcolSafeOpt *o, uint8_t *out, char *err, size_t errlen) { (void)p; (void)n; (void)o; (void)out; return sf_none(err, errlen); }
int64_t vcol_safe_reveal(const uint8_t *p, size_t n, const VcolSafeOpt *o, uint8_t *out, VcolSafeFound *found, char *err, size_t errlen) { (void)p; (void)n; (void)o; (void)out; (void)found; return sf_none(err, errlen); }
VcolSafeParts *vcol_safe_parts_open(const char *path, const VcolSafeOpt *o, VcolSafeFound *found, char *err, size_t errlen) { (void)path; (void)o; (void)found; sf_none(err, errlen); return NULL; }
int vcol_safe_parts_table(const VcolSafeParts *f, uint64_t k, uint64_t *rows, uint64_t *columns, char *name, size_t room) { (void)f; (void)k; (void)rows; (void)columns; (void)name; (void)room; return 1; }
int vcol_safe_parts_read(const VcolSafeParts *f, void *out, size_t n, uint64_t off, char *err, size_t errlen) { (void)f; (void)out; (void)n; (void)off; return sf_none(err, errlen); }
void vcol_safe_parts_close(VcolSafeParts *f) { (void)f; }
int vcol_lepton_here(void) { return 0; }
uint64_t vcol_lepton_pack(const uint8_t *p, uint64_t n, uint8_t *out) { (void)p; (void)n; (void)out; return 0; }
int vcol_lepton_unpack(const uint8_t *p, uint64_t n, uint8_t *out, uint64_t size) { (void)p; (void)n; (void)out; (void)size; return -1; }
int vcol_safe_programs(const uint8_t *p, size_t n, uint8_t digest[32], char *err, size_t errlen) { (void)p; (void)n; (void)digest; return sf_none(err, errlen); }
int vcol_safe_dataset(const uint8_t *p, size_t n, uint8_t digest[32], char *err, size_t errlen) { (void)p; (void)n; (void)digest; return sf_none(err, errlen); }
int vcol_safe_here(void) { return 0; }
int vcol_safe_config(VcolSafeRead read, void *ctx, uint64_t size, VcolSafeConfig *out, char *err, size_t errlen) { (void)read; (void)ctx; (void)size; (void)out; return sf_none(err, errlen); }
int vcol_safe_list(const uint8_t *p, size_t n, uint64_t files, uint64_t low, uint64_t end, int package, char *err, size_t errlen) { (void)p; (void)n; (void)files; (void)low; (void)end; (void)package; return sf_none(err, errlen); }
int vcol_safe_package(VcolSafeRead read, void *ctx, uint64_t size, VcolSafePackage *out, char *err, size_t errlen) { (void)read; (void)ctx; (void)size; (void)out; return sf_none(err, errlen); }
int vcol_safe_part(VcolSafeRead read, void *ctx, uint64_t size, VcolSafePart *out, char *err, size_t errlen) { (void)read; (void)ctx; (void)size; (void)out; return sf_none(err, errlen); }
#endif
static void sf_opt(VcolSafeOpt *q, const W5SafeOpt *o, uint64_t len) {
    *q = (VcolSafeOpt){.max_file_bytes = o->limits.max_file_bytes ? o->limits.max_file_bytes : len, .max_rows = o->limits.max_rows, .max_columns = o->limits.max_columns, .max_decoded = o->limits.max_decoded,
                       .no_nan = o->no_nan != 0, .hasher = sf_hash, .crc = sf_crc};
}
static void sf_seal_opt(VcolSafeOpt *q, const W5SafeOpt *o, char **text) {
    q->seal_keys = (const char *const *)text; q->nseal_keys = o->nseal_keys;
    q->seal_password = (const uint8_t *)o->seal_password; q->seal_password_len = o->seal_password ? strlen(o->seal_password) : 0;
    q->need_seal = o->need_seal != 0; q->min_seal = o->min_seal; q->seal_set = o->seal_set; q->trust_sealed = o->trust_sealed != 0;
}
static void sf_texts_free(char **text, uint32_t n) { for (uint32_t k = 0; text && k < n; k++) if (text[k]) { OPENSSL_cleanse(text[k], strlen(text[k])); free(text[k]); } free(text); }
static char **sf_texts(const W5SafeOpt *o, char *err, size_t errlen) {      /* the key files as they are: only the reader in Rust reads what is in them */
    char **t = (char **)calloc((size_t)o->nseal_keys + 1, sizeof *t);
    if (!t) { box_fail(err, errlen, "out of memory"); return NULL; }
    for (uint32_t k = 0; k < o->nseal_keys; k++) {
        uint64_t n = 0;
        uint8_t *b = sf_load(o->seal_keys[k], 32768, &n, err, errlen);
        if (b) t[k] = (char *)malloc((size_t)n + 1);
        if (b && t[k]) { memcpy(t[k], b, (size_t)n); t[k][n] = 0; }
        if (b) OPENSSL_cleanse(b, (size_t)n);
        free(b);
        if (!t[k]) { if (b) box_fail(err, errlen, "out of memory"); sf_texts_free(t, o->nseal_keys); return NULL; }
    }
    return t;
}
/* are the segments of this table in the safe class? 1: yes, 2: and they have vcol.hashes. Of every group the first and the last one are asked: whoever adds a segment of another kind adds it at the end */
static int sf_is(W5Many *s) {
    char e[300];
    int hashes = 1;
    for (uint32_t g = 0; g < s->ngroups; g++) for (int last = 0; last < 2; last++) {
        uint32_t *kids = NULL, k = 0;
        while (last && k + 1 < s->gn[g]) k++;
        W5R *r = w5set_at(s, g, k, e, sizeof e);
        const int bad = !r || sf_rules(w5r_core(r), NULL, &kids, e, sizeof e);
        free(kids);
        if (bad) return 0;
        int has = 0;
        for (uint32_t q = 0; q < w5r_next(r); q++) {
            const uint8_t *nm, *dt; uint32_t nl; int64_t c; int cr, fo; uint64_t dl;
            w5r_ext(r, q, &nm, &nl, &c, &cr, &fo, &dt, &dl);
            has |= nl == 11 && !memcmp(nm, "vcol.hashes", 11);
        }
        hashes &= has;
    }
    return 1 + hashes;
}
/* what is common to both ways: the rules in C, as a second look, and the table. here: the function in the place of the reader in Rust says that it checked nothing (that of
 * tests/safe.c, which tests the rules in C), so all of it is checked here. Closes f when it fails */
static W5Many *sf_made(V5File *f, const W5SafeOpt *o, int here, char *err, size_t errlen) {
    uint32_t *kids = NULL;
    const uint8_t *h = f->head + VCOL_OFF_HDR_ECC;                    /* S3 is not in sf_rules: the writers ask that one about files that have repair bytes */
    int bad = r64(h + 8) || r64(h + 24) || r64(h + 40) ? sf_no(err, errlen, "S3: the pointers to error correction are not zero") : 0;
    bad = bad || sf_rules(f, &o->limits, &kids, err, errlen) || (here && sf_all(f, kids, o->no_nan, err, errlen));      /* the same bytes in the same memory: once is enough */
    free(kids);
    if (bad) { v5_close(f); return NULL; }
    W5R *r = opened(f, -1, err, errlen);
    if (!r) return NULL;
    r->judge = !f->mem;
    W5Many *s = sf_table(r, 0);
    if (o->schema && sf_schema(s, o->schema, err, errlen)) { w5set_close(s); return NULL; }
    return s;
}
static W5Many *sf_whole(uint8_t *b, uint64_t len, const W5SafeOpt *o, const VcolSafeOpt *q, const char *path, VcolSafeFound *found, char *err, size_t errlen) {
    char e[300] = "";
    int here;
    const uint64_t end = w5_fec_logical_end_buf(b, len), at = w5_seal_start_buf(b, end);      /* repair bytes stand behind everything else */
    const uint64_t all = len;
    const int fixed = end != len;
    if (at < end && b[end - v5f_r32(b + end - 12) + 25] & 1) {      /* its structure is hidden: the readable form is another one */
        uint8_t *plain = (uint8_t *)malloc((size_t)len + 1);
        const int64_t n = plain ? vcol_safe_reveal(b, (size_t)len, q, plain, found, e, sizeof e) : -1;
        free(b);
        if (n < 0) { free(plain); box_fail(err, errlen, "%s", e[0] ? e : "out of memory"); return NULL; }
        b = plain; len = (uint64_t)n;
        here = 0;
    } else here = vcol_safe_check(b, (size_t)len, q, found, e, sizeof e);
    if (here != 0 && here != 1) { free(b); box_fail(err, errlen, "%s", e[0] ? e : "not a safe file"); return NULL; }
    if (here && (q->nseal_keys || q->seal_password || q->need_seal || q->seal_set)) { free(b); box_fail(err, errlen, "sealed: this build has no part in Rust, which checks the seal (vcol check does it too)"); return NULL; }
    if (here && fixed) len = end;                                     /* only the tests of the rules in C come here */
    if (here && w5_seal_start_buf(b, len) != len) { free(b); box_fail(err, errlen, "sealed: this build has no part in Rust, which checks the seal (vcol check does it too)"); return NULL; }
    if (here) {
        int64_t bl = sig5_len(b, len);
        if (bl < 0 || (bl && sig5_check(b, len, q->sig ? NULL : o->keys, q->sig ? 0 : o->nkeys, found->key, err, errlen))) { free(b); if (bl < 0) box_fail(err, errlen, "signature: a block of a wrong length"); return NULL; }
        if (q->sig) {
            uint8_t d[32]; char sp[4200], one[300], first[300] = ""; uint32_t k = 0;
            v9_sha256(b, len, d); sig_of(path ? path : "", o->sig_path, sp, sizeof sp);
            for (; k < o->nkeys && check(d, len, sp, o->keys[k], found->key, one, sizeof one); k++) if (!first[0] || strstr(first, "with another key")) memcpy(first, one, sizeof first);
            if (k == o->nkeys) { free(b); box_fail(err, errlen, "%s", first); return NULL; }
        } else if (o->nkeys && !bl) { free(b); box_fail(err, errlen, "signature: the file has none"); return NULL; }
        found->image = len - (uint64_t)bl;
    }
    len = found->image;
    if (len >= 72 && !memcmp(b + len - 8, "TRLCVCLV", 8)) { sf_no(err, errlen, "S1: a table with changes or a database; compact it or write it again"); free(b); return NULL; }
    if (len >= 72 && !memcmp(b + len - 8, "CEFVCEFV", 8)) { sf_no(err, errlen, "S1: an error correction block behind another one"); free(b); return NULL; }
    if (len >= VCOL_HDR_PREFIX_LEN && !hdr_grows(b)) {
        const char *no = here && (all >= VCOL_HDR_LEAST) ? hdr_size_wrong(b, all) : NULL;      /* the reader in Rust has done that */
        if (no) { sf_no(err, errlen, "S3: %s", no); free(b); return NULL; }
        hdr_size_put(b, len);                                         /* the repair bytes and the signature are off: nobody needs them any more */
    }
    V5File *f = (V5File *)calloc(1, sizeof *f);
    if (!f) { free(b); box_fail(err, errlen, "out of memory"); return NULL; }
    f->owned = b; f->mem = b; f->len = len; f->fd = -1;
    return (f = open_common(f, 0 | V5_KNOWS, err, errlen)) ? sf_made(f, o, here, err, errlen) : NULL;
}
static W5Many *w5set_open_safe_buf_go(uint8_t *b, uint64_t len, const W5SafeOpt *o, char *err, size_t errlen) {
    static const W5SafeOpt none;
    VcolSafeOpt q; VcolSafeFound found = {0};
    if (!o) o = &none;
    if (err && errlen) err[0] = 0;
    if (o->nkeys || o->keys || o->sig_path || o->secret || o->file || o->min_version || o->attributes || o->nseal_keys || o->seal_password || o->need_seal || o->min_seal || o->sealed_by || o->seal_set || o->trust_sealed) { free(b); box_fail(err, errlen, "keys and secrets are for w5set_open_safe"); return NULL; }
    sf_opt(&q, o, len);
    return sf_whole(b, len, o, &q, NULL, &found, err, errlen);
}
W5Many *w5set_open_safe_buf(uint8_t *b, uint64_t len, const W5SafeOpt *o, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_OPEN_SAFE, VCOL_SUB_SAFE, err, errlen);
    W5Many *s_ = w5set_open_safe_buf_go(b, len, o, err, errlen);
    VLOG_DONE(c_, s_ ? 0 : -1, NULL, w5set_rows(s_));
    return s_;
}

static char *vu_join(const char *a, const char *b);
static char *vt_file(const char *path);
/* a file that is read in parts: C asks, the reader in Rust hands over what it has checked */
typedef struct { VcolSafeParts *f; uint64_t size; } SfParts;
static int64_t sf_parts_pread(void *ctx, void *out, size_t n, uint64_t off) {
    v5_io_why[0] = 0;
    return vcol_safe_parts_read(((SfParts *)ctx)->f, out, n, off, v5_io_why, sizeof v5_io_why) ? -1 : (int64_t)n;
}
static uint64_t sf_parts_size(void *ctx) { return ((SfParts *)ctx)->size; }
static void sf_parts_close(void *ctx) { vcol_safe_parts_close(((SfParts *)ctx)->f); free(ctx); }
static int64_t sf_view_pread(void *ctx, void *out, size_t n, uint64_t off) {      /* for a mount: several threads, and n may go beyond the end */
    const SfParts *c = (const SfParts *)ctx;
    char e[300] = "";
    if (off >= c->size) return 0;
    if (n > c->size - off) n = (size_t)(c->size - off);
    if (!vcol_safe_parts_read(c->f, out, n, off, e, sizeof e)) return (int64_t)n;
    vfi_why_set(e[0] ? e : "it cannot be read");
    return -1;
}
/* a database or a table with changes, whose segments are all in the safe class (found->judged), or a file that only its seal speaks for (o->trust_sealed): the readers in C open it under a name of
 * its own, and every byte they get was judged, or compared, by the one in Rust. c goes over to it */
static W5Many *sf_trusted(const char *file, const char *address, SfParts *c, const W5SafeOpt *o, char *err, size_t errlen) {
    const VfiIo io = {sf_view_pread, sf_parts_close, c, c->size, NULL};
    char *name = NULL;
    if (vfi_mount(file, &io, &name)) { sf_parts_close(c); box_fail(err, errlen, "%s: %s", file, strerror(errno)); return NULL; }
    char *at = vu_join(name, address + strlen(file));                 /* with the names of database and table, if there are any */
    W5Many *s = w5set_open(at, 2, err, errlen);
    free(at);
    if (s) s->mount = name;                                           /* w5set_close takes it away */
    else { vfi_clean(err); vfi_unmount(name); free(name); return NULL; }
    if ((o->limits.max_rows && w5set_rows(s) > o->limits.max_rows) || (o->limits.max_columns && w5set_ncols(s) > o->limits.max_columns)) { w5set_close(s); box_fail(err, errlen, "limit: too many rows or columns"); return NULL; }
    if (o->schema && sf_schema(s, o->schema, err, errlen)) { w5set_close(s); return NULL; }
    return s;
}

/* the end of a database or of a table with changes: then it is not loaded, however large it is. Only a hint: nothing is believed because of it */
static int sf_many(const char *path) {
    uint8_t t[8];
    V9Stat st;
    const int fd = v9_open(path, (O_RDONLY | O_CLOEXEC | O_NONBLOCK) | O_BINARY);
    if (fd < 0) return 0;
    int yes = 0;
    if (!v9_fstat(fd, &st) && V9_ISREG(st.st_mode) && st.st_size >= 72) {
        const uint64_t end = w5_content_end_fd(fd, (uint64_t)st.st_size);
        yes = end >= 72 && v9_pread(fd, t, 8, end - 8) == 8 && !memcmp(t, "TRLCVCLV", 8);
    }
    v9_close_fd(fd);
    return yes;
}
/* safe/box.c */
static int bx_may(const W5SafeOpt *o);
static W5Many *bx_open(const char *path, const W5SafeOpt *o, char fp[65], char *err, size_t errlen);
/* the public keys that may have signed it, 32 bytes each: raw has room for them */
static int sf_sign_keys(const W5SafeOpt *o, uint8_t *raw, char *err, size_t errlen) {
    for (uint32_t k = 0; k < o->nkeys; k++) {
        size_t n = 32; EVP_PKEY *p = load(o->keys[k], 0, NULL, err, errlen);
        int ok = p && EVP_PKEY_get_raw_public_key(p, raw + 32ull * k, &n) == 1 && n == 32;
        EVP_PKEY_free(p);
        if (!ok) { if (p) box_fail(err, errlen, "%s: cannot read the public key", o->keys[k]); return -1; }
    }
    return 0;
}
/* what was found out about a file goes to whoever asked for it */
static void sf_tell(const W5SafeOpt *o, const VcolSafeFound *found, char fp[65]) {
    if (fp) memcpy(fp, found->key, 65);
    if (o->sealed_by) memcpy(o->sealed_by, found->seal_by, 65);
    if (o->attributes) { memcpy(o->attributes, found->attributes, found->nattributes); o->attributes[found->nattributes] = 0; }
}
static W5Many *w5set_open_safe_go(const char *path, const W5SafeOpt *o, char fp[65], char *err, size_t errlen) {
    static const W5SafeOpt none;
    char own[512];
    if (!err || !errlen) { err = own; errlen = sizeof own; }
    if (!o) o = &none;
    if (fp) fp[0] = 0;
    if (o->attributes) o->attributes[0] = 0;
    if (o->sealed_by) o->sealed_by[0] = 0;
    if (err && errlen) err[0] = 0;
    if (!o->nkeys && (o->keys || o->sig_path || o->file || o->min_version)) { box_fail(err, errlen, "a signature means nothing without a key that is trusted"); return NULL; }
    W5Many *s = NULL;
    VcolSafeOpt q; VcolSafeFound *found = (VcolSafeFound *)calloc(1, sizeof *found);
    uint8_t *raw = (uint8_t *)malloc(32ull * o->nkeys + 1), *text = NULL;
    uint64_t len = 0;
    char **keys = NULL;
    int box = vt_is(path) || (!o->sig_path && sf_many(path));         /* more than one image: a database, a table with changes */
    const int hidden = !box && !o->parts && !o->trust_sealed && seal_hides(path) > 1;      /* nobody can see yet what it is: if it has many images, it is not loaded either */
    if (!found || !raw) { box_fail(err, errlen, "out of memory"); goto out; }
    if ((o->nseal_keys && !o->seal_keys) || o->nseal_keys > 64) { box_fail(err, errlen, "invalid argument"); goto out; }
    if ((o->trust_sealed || o->seal_set) && !o->nseal_keys && !o->seal_password) { box_fail(err, errlen, "a seal means nothing without a key or a password that is trusted"); goto out; }
    if (!(keys = sf_texts(o, err, errlen))) goto out;
    if (sf_sign_keys(o, raw, err, errlen)) goto out;
again:
    if ((o->parts || o->trust_sealed || box || hidden) && !o->sig_path) {
        char e[300] = "", *file = o->trust_sealed || box ? vt_file(path) : v9_strdup(path);
        sf_opt(&q, o, SF_FILE);                                      /* for one image, also of a file with many */
        sf_seal_opt(&q, o, keys);
        q.keys = raw; q.nkeys = o->nkeys; q.secret = o->secret; q.file = o->file; q.version = o->min_version ? o->min_version + 1 : 0;
        VcolSafeParts *f = vcol_safe_parts_open(file, &q, found, e, sizeof e);
        if (hidden && !box && (!f || !found->kind)) { vcol_safe_parts_close(f); free(file); memset(found, 0, sizeof *found); goto whole; }      /* one image, or an error that is found there too */
        if (f) {
            SfParts *c = (SfParts *)malloc(sizeof *c);
            if (!c) { free(file); vcol_safe_parts_close(f); box_fail(err, errlen, "out of memory"); goto out; }
            *c = (SfParts){f, found->image};
            if (found->kind) { s = sf_trusted(file, path, c, o, err, errlen); free(file); goto done; }
            free(file);
            if (vt_is(path)) { sf_parts_close(c); box_fail(err, errlen, "%s: it holds one table and no databases", path); goto out; }
            W5IO io = {.pread = sf_parts_pread, .size = sf_parts_size, .close = sf_parts_close, .ctx = c};
            V5File *v = v5_open_io(&io, 0, found->image, 0 | V5_KNOWS, err, errlen);
            if (v) s = sf_made(v, o, 0, err, errlen);
            goto done;
        }
        free(file);
        if (box || !strstr(e, "it has no vcol.hashes")) { box_fail(err, errlen, "%s", e[0] ? e : "not a safe file"); goto out; }
    }
whole:;
    if (vt_is(path)) { box_fail(err, errlen, "not a safe file: a table of a database, whose signature stands in a file of its own"); goto out; }      /* the locked process takes it */
    uint8_t *b = sf_load(path, o->limits.max_file_bytes ? o->limits.max_file_bytes : SF_FILE, &len, err, errlen);
    if (!b) goto out;
    if (o->secret) {
        char e[300] = "";
        uint8_t *plain = (uint8_t *)malloc(len + 1);
        int64_t n = plain ? vcol_safe_unseal(b, (size_t)len, o->secret, plain, e, sizeof e) : -1;
        free(b);
        if (n < 0) { free(plain); box_fail(err, errlen, "%s", e[0] ? e : "out of memory"); goto out; }
        b = plain; len = (uint64_t)n;
    } else if (seal_version(b, len) == 2) {
        char e[300] = "";
        uint8_t *plain = (uint8_t *)malloc(len + 1);
        sf_opt(&q, o, len); sf_seal_opt(&q, o, keys);
        int64_t n = plain ? vcol_safe_unseal_with(b, (size_t)len, &q, plain, e, sizeof e) : -1;
        free(b);
        if (n < 0) { free(plain); box_fail(err, errlen, "%s", e[0] ? e : "out of memory"); goto out; }
        b = plain; len = (uint64_t)n;
    }
    sf_opt(&q, o, len); sf_seal_opt(&q, o, keys);
    if (o->nkeys) {
        q.keys = raw; q.nkeys = o->nkeys; q.file = o->file; q.version = o->min_version ? o->min_version + 1 : 0;
        if (o->sig_path || !sig5_len(b, w5_content_end_buf(b, len))) {
            char sp[4200]; sig_of(path, o->sig_path, sp, sizeof sp);
            if (!(text = sf_load(sp, 4096, &q.sig_len, err, errlen))) { free(b); goto out; }
            q.sig = text;
        }
    }
    char why[400] = "";
    s = sf_whole(b, len, o, &q, path, found, why, sizeof why);
    if (!s && !o->sig_path && strstr(why, "S1: a table with changes or a database")) { box = 1; free(text); text = NULL; memset(found, 0, sizeof *found); goto again; }
    if (!s) box_fail(err, errlen, "%s", why);
done:
    if (s) sf_tell(o, found, fp);
out:
    sf_texts_free(keys, o->nseal_keys);
    free(raw); free(text); free(found);
    if (!s && !o->trust_sealed && strstr(err, "not a safe file: ") && bx_may(o)) return bx_open(path, o, fp, err, errlen);      /* what is packed is unpacked elsewhere, and judged then */
    return s;
}
W5Many *w5set_open_safe(const char *path, const W5SafeOpt *o, char fp[65], char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_OPEN_SAFE, VCOL_SUB_SAFE, err, errlen);
    W5Many *s_ = w5set_open_safe_go(path, o, fp, err, errlen);
    VLOG_DONE(c_, s_ ? 0 : -1, path, w5set_rows(s_));
    return s_;
}
