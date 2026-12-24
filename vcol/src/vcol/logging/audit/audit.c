/* audit.c. An event:  {"seq":7,"time":"..","actor":"..","action":"..","resource":"..","outcome":"ok","meta":{..},"prev":"<64>","hash":"<64>"}
 * hash = SHA-256("vcol-audit-v1\0", prev as 32 bytes, the line up to ,"prev"). The end of a line has a fixed length and is found from behind, because meta may have a member
 * "prev" as well. The first event has "file":"<32>" behind seq, a random number of the file.
 * A mark:  {"mark":7,"time":"..","file":"<32>","hash":"<64>","key":"<64>","sig":"<128>"}      of event 7, not a part of the chain */
#include "audit.h"
#include "../data/data.h"
#include "../leaks/leak.h"                                       /* VCOL_FREE for what wjb_put made */
#include "../format/format.h"
#include "../sinks/sink.h"
#include <openssl/evp.h>
#include <openssl/pem.h>
#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif
#define VAUD_TAIL 149u                                                 /* ,"prev":"<64>","hash":"<64>"} */
#define VAUD_LINE (1u << 20)
#define VAUD_SIGNED 102u                                               /* 19 + 16 + 8 + 27 + 32 */

struct vcol_audit {
    pthread_mutex_t lock;
    int fd, lock_fd, broken, pid;
    char *path;
    uint64_t size, seq, marked, marked_ns;
    uint8_t hash[32], file[16];
    EVP_PKEY *key; char fp[65];
    WJBuf mark;                                                        /* the newest mark, with its line end */
};

static void vaud_hex(const uint8_t *p, size_t n, char *out) { for (size_t k = 0; k < n; k++) { out[2 * k] = "0123456789abcdef"[p[k] >> 4]; out[2 * k + 1] = "0123456789abcdef"[p[k] & 15]; } out[2 * n] = 0; }
static int vaud_unhex(const char *s, size_t n, uint8_t *out) {         /* only small letters: one value has one way to be written */
    for (size_t k = 0; k < 2 * n; k++) {
        int v = s[k] >= '0' && s[k] <= '9' ? s[k] - '0' : s[k] >= 'a' && s[k] <= 'f' ? s[k] - 'a' + 10 : -1;
        if (v < 0) return 0;
        if (k & 1) out[k / 2] = (uint8_t)(out[k / 2] | v); else out[k / 2] = (uint8_t)(v << 4);
    }
    return 1;
}
static EVP_PKEY *vaud_key(const char *path, int private_, const char *password, char fp[65], char *err, size_t errlen) {
    FILE *f = v9_fopen(path, "rb");
    if (!f) { int e = errno; vlog_say(err, errlen, 0, "%s: %s", path, strerror(e)); return NULL; }
    EVP_PKEY *k = private_ ? PEM_read_PrivateKey(f, NULL, NULL, (void *)(uintptr_t)(password ? password : "")) : PEM_read_PUBKEY(f, NULL, NULL, NULL);
    fclose(f);
    if (!k) { vlog_say(err, errlen, 0, "%s: not a readable %s key%s", path, private_ ? "private" : "public", private_ ? " (or a wrong password)" : ""); return NULL; }
    uint8_t raw[32], d[32];
    size_t n = 32;
    if (EVP_PKEY_id(k) != EVP_PKEY_ED25519 || EVP_PKEY_get_raw_public_key(k, raw, &n) != 1 || n != 32) { EVP_PKEY_free(k); vlog_say(err, errlen, 0, "%s: not an Ed25519 key", path); return NULL; }
    v9_sha256(raw, 32, d);
    vaud_hex(d, 32, fp);
    return k;
}
static void vaud_message(uint8_t m[VAUD_SIGNED], const uint8_t file[16], uint64_t seq, const char *time27, const uint8_t hash[32]) {
    memcpy(m, "vcol-audit-mark-v1", 19); memcpy(m + 19, file, 16);
    for (int k = 0; k < 8; k++) m[35 + k] = (uint8_t)(seq >> 8 * k);
    memcpy(m + 43, time27, 27); memcpy(m + 70, hash, 32);
}
static int vaud_hash(const uint8_t prev[32], const char *body, size_t n, uint8_t out[32]) {
    uint8_t *m = (uint8_t *)malloc(14 + 32 + n);
    if (!m) return -1;
    memcpy(m, "vcol-audit-v1", 14); memcpy(m + 14, prev, 32); memcpy(m + 46, body, n);
    v9_sha256(m, 46 + n, out);
    free(m);
    return 0;
}

/* ================================================================ 1. reading and checking */

typedef struct { EVP_PKEY *k; char fp[65]; } VaudKey;
typedef struct { const char *p, *end; int bad; } VaudAt;
static void vaud_lit(VaudAt *a, const char *s) { size_t n = strlen(s); if (a->bad || (size_t)(a->end - a->p) < n || memcmp(a->p, s, n)) { a->bad = 1; return; } a->p += n; }
static uint64_t vaud_num(VaudAt *a) {
    uint64_t v = 0;
    if (a->bad || a->p == a->end || *a->p < '1' || *a->p > '9') { a->bad = 1; return 0; }
    for (int k = 0; a->p < a->end && *a->p >= '0' && *a->p <= '9'; k++, a->p++) { if (k == 19) { a->bad = 1; return 0; } v = v * 10 + (uint64_t)(*a->p - '0'); }
    return v;
}
static const char *vaud_some(VaudAt *a, size_t n) { const char *p = a->p; if (a->bad || (size_t)(a->end - a->p) < n) { a->bad = 1; return NULL; } a->p += n; return p; }
static void vaud_bytes(VaudAt *a, uint8_t *out, size_t n) { const char *p = vaud_some(a, 2 * n); if (p && !vaud_unhex(p, n, out)) a->bad = 1; }

typedef struct { uint64_t seq, lines, whole, torn, marks, unknown, marked; uint8_t hash[32], file[16]; char why[120]; int bad, no_memory; } VaudScan;
static void vaud_line(VaudScan *s, const char *p, size_t n, const VaudKey *keys, uint32_t nkeys) {      /* without the line end */
    VaudAt a = {p, p + n, 0};
#define VAUD_BAD(...) do { snprintf(s->why, sizeof s->why, __VA_ARGS__); s->bad = 1; return; } while (0)
    if (n > 8 && !memcmp(p, "{\"mark\":", 8)) {
        uint8_t file[16], hash[32], key[32], sig[64], m[VAUD_SIGNED];
        vaud_lit(&a, "{\"mark\":"); uint64_t seq = vaud_num(&a);
        vaud_lit(&a, ",\"time\":\""); const char *t = vaud_some(&a, 27);
        vaud_lit(&a, "\",\"file\":\""); vaud_bytes(&a, file, 16);
        vaud_lit(&a, "\",\"hash\":\""); vaud_bytes(&a, hash, 32);
        vaud_lit(&a, "\",\"key\":\""); vaud_bytes(&a, key, 32);
        vaud_lit(&a, "\",\"sig\":\""); vaud_bytes(&a, sig, 64);
        vaud_lit(&a, "\"}");
        if (a.bad || a.p != a.end) VAUD_BAD("a mark that cannot be read");
        if (!s->seq || seq != s->seq || memcmp(hash, s->hash, 32) || memcmp(file, s->file, 16)) VAUD_BAD("a mark that does not belong to the events before it");
        char fp[65];
        vaud_hex(key, 32, fp);
        for (uint32_t k = 0; k < nkeys; k++) if (!strcmp(fp, keys[k].fp)) {
            vaud_message(m, file, seq, t, hash);
            EVP_MD_CTX *c = EVP_MD_CTX_new();
            int ok = c && EVP_DigestVerifyInit(c, NULL, NULL, NULL, keys[k].k) == 1 && EVP_DigestVerify(c, sig, 64, m, VAUD_SIGNED) == 1;
            EVP_MD_CTX_free(c);
            if (!ok) VAUD_BAD("the signature of a mark is wrong");
            s->marks++; s->marked = seq;
            return;
        }
        s->unknown++;
        return;
    }
    uint8_t prev[32], hash[32], want[32], file[16];
    vaud_lit(&a, "{\"seq\":"); uint64_t seq = vaud_num(&a);
    if (a.bad) VAUD_BAD("neither an event nor a mark");
    if (seq != s->seq + 1) VAUD_BAD("event %llu follows event %llu", (unsigned long long)seq, (unsigned long long)s->seq);
    if (seq == 1) { vaud_lit(&a, ",\"file\":\""); vaud_bytes(&a, file, 16); vaud_lit(&a, "\""); }
    vaud_lit(&a, ",\"time\":\"");
    if (a.bad || (size_t)(a.end - a.p) < VAUD_TAIL) VAUD_BAD("an event that cannot be read");
    size_t body = n - VAUD_TAIL;
    a.p = p + body;
    vaud_lit(&a, ",\"prev\":\""); vaud_bytes(&a, prev, 32); vaud_lit(&a, "\",\"hash\":\""); vaud_bytes(&a, hash, 32); vaud_lit(&a, "\"}");
    if (a.bad || a.p != a.end) VAUD_BAD("an event without its hashes");
    if (memcmp(prev, s->hash, 32)) VAUD_BAD("the event does not follow the one before it");
    if (vaud_hash(prev, p, body, want)) { s->no_memory = 1; return; }
    if (memcmp(want, hash, 32)) VAUD_BAD("the event was changed");
    if (seq == 1) memcpy(s->file, file, 16);
    s->seq = seq; memcpy(s->hash, hash, 32);
#undef VAUD_BAD
}
/* from the start of the file to its end or the first bad line. 0, or -1 with errno: it could not be read */
static int vaud_scan(int fd, const VaudKey *keys, uint32_t nkeys, VaudScan *s) {
    size_t cap = VAUD_LINE + 65536, have = 0;
    char *b = (char *)malloc(cap);
    memset(s, 0, sizeof *s);
    if (!b) { errno = ENOMEM; return -1; }
    for (;;) {
        int64_t r = v9_read(fd, b + have, cap - have);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) { int e = errno; free(b); errno = e; return -1; }
        if (!r) break;
        size_t from = 0;
        have += (size_t)r;
        for (char *e; (e = (char *)memchr(b + from, '\n', have - from)) != NULL;) {
            size_t n = (size_t)(e - (b + from));
            s->lines++;
            vaud_line(s, b + from, n, keys, nkeys);
            if (s->no_memory) { free(b); errno = ENOMEM; return -1; }
            if (s->bad) { free(b); return 0; }
            from += n + 1; s->whole += n + 1;
        }
        memmove(b, b + from, have - from); have -= from;
        if (have == cap) { s->lines++; s->bad = 1; snprintf(s->why, sizeof s->why, "a line longer than %u bytes", VAUD_LINE); break; }
    }
    s->torn = s->bad ? 0 : have;
    free(b);
    return 0;
}
int vcol_audit_verify(const char *path, const char *const *names, uint32_t n, vcol_audit_report *o, char *err, size_t errlen) {
    vcol_audit_report none;
    VaudScan s;
    int rc = 0;
    if (!o) o = &none;
    memset(o, 0, sizeof *o);
    if (!path || (n && !names)) return vlog_say(err, errlen, VU_E_ARG, "no file or no keys");
    VaudKey *k = (VaudKey *)calloc(n ? n : 1, sizeof *k);
    if (!k) return vlog_say(err, errlen, VU_E_OTHER, "out of memory");
    for (uint32_t q = 0; !rc && q < n; q++) if (!(k[q].k = vaud_key(names[q], 0, NULL, k[q].fp, err, errlen))) rc = VU_E_ARG;
    int fd = rc ? -1 : v9_open(path, O_RDONLY | O_CLOEXEC | O_BINARY);
    if (!rc && (fd < 0 || vaud_scan(fd, k, n, &s))) { int e = errno; rc = vlog_say(err, errlen, vu_classify(e, NULL), "%s: %s", path, strerror(e)); }
    if (!rc) {
        o->events = s.seq; o->marks = s.marks; o->unknown_marks = s.unknown; o->marked = s.marked; o->torn_bytes = s.torn;
        if (s.seq) vaud_hex(s.file, 16, o->file_id);
        if (s.bad) { o->bad_line = s.lines; memcpy(o->why, s.why, sizeof o->why); rc = vlog_say(err, errlen, VU_E_CORRUPT, "%s, line %llu: %s", path, (unsigned long long)s.lines, s.why); }
    }
    if (fd >= 0) v9_close_fd(fd);
    for (uint32_t q = 0; q < n; q++) EVP_PKEY_free(k[q].k);
    free(k);
    return rc;
}

/* ================================================================ 2. writing */

static void vaud_put(WJBuf *b, const char *s) { wjb_put(b, s, strlen(s)); }
static int vaud_quote(WJBuf *b, const char *s, size_t n) {
    char *t = n < VAUD_LINE ? (char *)malloc(6 * n + 2) : NULL;
    if (!t) return -1;
    wjb_put(b, t, vlog_json_quote(s, n, t, 6 * n + 2));
    free(t);
    return 0;
}
static int vaud_meta(WJBuf *b, const vcol_kv *kv, uint32_t n) {
    char t[48];
    vaud_put(b, "{");
    for (uint32_t k = 0; k < n; k++) {
        const char *key = kv[k].key ? kv[k].key : "", *s = kv[k].v.s;
        if (k) vaud_put(b, ",");
        if (vaud_quote(b, key, strlen(key))) return -1;
        vaud_put(b, ":");
        switch (kv[k].type) {
        case VCOL_KV_STR: case VCOL_KV_NAME: if (!s) vaud_put(b, "null"); else if (vaud_quote(b, s, strlen(s))) return -1; continue;
        case VCOL_KV_I64: snprintf(t, sizeof t, "%lld", (long long)kv[k].v.i); break;
        case VCOL_KV_U64: snprintf(t, sizeof t, "%llu", (unsigned long long)kv[k].v.u); break;
        case VCOL_KV_BOOL: snprintf(t, sizeof t, "%s", kv[k].v.b ? "true" : "false"); break;
        case VCOL_KV_F64:
            if (kv[k].v.d - kv[k].v.d != 0) { snprintf(t, sizeof t, "null"); break; }      /* JSON has no infinity */
            snprintf(t, sizeof t, "%.17g", kv[k].v.d);
            for (char *c = t; *c; c++) if (*c == ',') *c = '.';
            break;
        default: snprintf(t, sizeof t, "null");
        }
        vaud_put(b, t);
    }
    vaud_put(b, "}");
    return 0;
}
static int vaud_sign(vcol_audit *a, uint64_t seq, const uint8_t hash[32], WJBuf *out) {      /* a mark, with its line end */
    char time27[28], file[33], h[65], sig_hex[129], t[512];
    uint8_t m[VAUD_SIGNED], sig[64];
    size_t sl = 64;
    vcol_time_text(vlog_wall_ns(), time27);
    vaud_message(m, a->file, seq, time27, hash);
    EVP_MD_CTX *c = EVP_MD_CTX_new();
    int ok = c && EVP_DigestSignInit(c, NULL, NULL, NULL, a->key) == 1 && EVP_DigestSign(c, sig, &sl, m, VAUD_SIGNED) == 1 && sl == 64;
    EVP_MD_CTX_free(c);
    if (!ok) return -1;
    vaud_hex(a->file, 16, file); vaud_hex(hash, 32, h); vaud_hex(sig, 64, sig_hex);
    int n = snprintf(t, sizeof t, "{\"mark\":%llu,\"time\":\"%s\",\"file\":\"%s\",\"hash\":\"%s\",\"key\":\"%s\",\"sig\":\"%s\"}\n", (unsigned long long)seq, time27, file, h, a->fp, sig_hex);
    wjb_put(out, t, (uint64_t)n);
    return 0;
}
/* 0: on the disk. Else nothing of it stays in the file, or the handle is broken */
static int vaud_store(vcol_audit *a, const WJBuf *b, char *err, size_t errlen) {
    const uint8_t *p = b->p;
    uint64_t left = b->n;
    int e = 0;
    while (left && !e) {
        int64_t w = v9_write(a->fd, p, left);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) e = w < 0 && errno ? errno : EIO; else { p += w; left -= (uint64_t)w; }
    }
    if (!e && !v9_fsync(a->fd)) { a->size += b->n; return 0; }
    if (!e) { e = errno ? errno : EIO; a->broken = 1; }                /* after this the system may forget what it could not write and say that all is well */
    if (v9_ftruncate(a->fd, a->size)) a->broken = 1;
    return vlog_say(err, errlen, vu_classify(e, NULL), "the event is not in %s: %s", a->path, strerror(e));
}
static int vaud_ready(vcol_audit *a, char *err, size_t errlen) {
    if (a->pid != v9_getpid()) return vlog_say(err, errlen, VU_E_ARG, "this audit file was opened before a fork: only the parent writes to it");
    if (a->broken) return vlog_say(err, errlen, VU_E_IO, "%s takes no more events after a failed write: open it again", a->path);
    return 0;
}
static int vaud_event(vcol_audit *a, const char *actor, const char *action, const char *resource, int outcome, const vcol_kv *meta, uint32_t n, char *err, size_t errlen) {      /* under the lock */
    static const char *const outcomes[] = {"ok", "denied", "error"};
    WJBuf b = {NULL, 0, 0}, mark = {NULL, 0, 0};
    char t[128], hex[65];
    uint8_t hash[32];
    uint64_t seq = a->seq + 1;
    int rc = vaud_ready(a, err, errlen);
    if (rc) return rc;
    snprintf(t, sizeof t, "{\"seq\":%llu", (unsigned long long)seq); vaud_put(&b, t);
    if (seq == 1) { vaud_hex(a->file, 16, hex); vaud_put(&b, ",\"file\":\""); vaud_put(&b, hex); vaud_put(&b, "\""); }
    vcol_time_text(vlog_wall_ns(), hex);
    vaud_put(&b, ",\"time\":\""); vaud_put(&b, hex); vaud_put(&b, "\",\"actor\":");
    int bad = vaud_quote(&b, actor, strlen(actor));
    vaud_put(&b, ",\"action\":"); bad |= vaud_quote(&b, action, strlen(action));
    vaud_put(&b, ",\"resource\":"); bad |= vaud_quote(&b, resource, strlen(resource));
    vaud_put(&b, ",\"outcome\":\""); vaud_put(&b, outcomes[outcome]); vaud_put(&b, "\"");
    if (n) { vaud_put(&b, ",\"meta\":"); bad |= vaud_meta(&b, meta, n); }
    if (bad || b.n + VAUD_TAIL > VAUD_LINE) { VCOL_FREE(b.p); return vlog_say(err, errlen, VU_E_LIMIT, "an event has at most %u bytes", VAUD_LINE); }
    if (vaud_hash(a->hash, (const char *)b.p, (size_t)b.n, hash)) { VCOL_FREE(b.p); return vlog_say(err, errlen, VU_E_OTHER, "out of memory"); }
    vaud_hex(a->hash, 32, hex); vaud_put(&b, ",\"prev\":\""); vaud_put(&b, hex);
    vaud_hex(hash, 32, hex); vaud_put(&b, "\",\"hash\":\""); vaud_put(&b, hex); vaud_put(&b, "\"}\n");
    if (a->key && (seq - a->marked >= 100 || vlog_mono_ns() - a->marked_ns >= 60000000000ull) && !vaud_sign(a, seq, hash, &mark)) wjb_put(&b, mark.p, mark.n);      /* one write, one fsync */
    rc = vaud_store(a, &b, err, errlen);
    VCOL_FREE(b.p);
    if (rc) { VCOL_FREE(mark.p); return rc; }
    a->seq = seq; memcpy(a->hash, hash, 32);
    if (mark.n) { VCOL_FREE(a->mark.p); a->mark = mark; a->marked = seq; a->marked_ns = vlog_mono_ns(); } else VCOL_FREE(mark.p);
    return 0;
}
int vcol_audit_log(vcol_audit *a, const char *actor, const char *action, const char *resource, int outcome, const vcol_kv *meta, uint32_t n, char *err, size_t errlen) {
    if (!a || !actor || !*actor || !action || !*action || outcome < VCOL_AUDIT_OK || outcome > VCOL_AUDIT_ERROR || (n && !meta))
        return vlog_say(err, errlen, VU_E_ARG, "an event needs an actor, an action and an outcome");
    pthread_mutex_lock(&a->lock);
    int rc = vaud_event(a, actor, action, resource ? resource : "", outcome, meta, n, err, errlen);
    pthread_mutex_unlock(&a->lock);
    return rc;
}
static int vaud_mark(vcol_audit *a, char *err, size_t errlen) {        /* under the lock */
    WJBuf m = {NULL, 0, 0};
    if (!a->key || a->marked == a->seq) return 0;
    int rc = vaud_ready(a, err, errlen);
    if (!rc && vaud_sign(a, a->seq, a->hash, &m)) rc = vlog_say(err, errlen, VU_E_OTHER, "cannot sign");
    if (!rc) rc = vaud_store(a, &m, err, errlen);
    if (rc) { VCOL_FREE(m.p); return rc; }
    VCOL_FREE(a->mark.p);
    a->mark = m; a->marked = a->seq; a->marked_ns = vlog_mono_ns();
    return 0;
}
int vcol_audit_mark(vcol_audit *a, WJBuf *out, char *err, size_t errlen) {
    if (!a) return vlog_say(err, errlen, VU_E_ARG, "no audit file");
    if (!a->key) return vlog_say(err, errlen, VU_E_ARG, "%s was opened without a key", a->path);
    pthread_mutex_lock(&a->lock);
    int rc = vaud_mark(a, err, errlen);
    if (!rc && !a->mark.n && a->seq && vaud_sign(a, a->seq, a->hash, &a->mark)) rc = vlog_say(err, errlen, VU_E_OTHER, "cannot sign");      /* the last one is in the file from before */
    if (!rc && out && a->mark.n) wjb_put(out, a->mark.p, a->mark.n);
    pthread_mutex_unlock(&a->lock);
    return rc;
}
static void vaud_free(vcol_audit *a) {
    if (a->fd >= 0) v9_close_fd(a->fd);
    if (a->lock_fd >= 0) { if (a->pid == v9_getpid()) v9_funlock(a->lock_fd); v9_close_fd(a->lock_fd); }      /* a child must not take the lock from its parent */
    EVP_PKEY_free(a->key);
    pthread_mutex_destroy(&a->lock);
    VCOL_FREE(a->mark.p); free(a->path); free(a);
}
int vcol_audit_close(vcol_audit *a, char *err, size_t errlen) {
    int rc = 0;
    if (!a) return 0;
    if (a->pid == v9_getpid()) { pthread_mutex_lock(&a->lock); rc = vaud_mark(a, err, errlen); pthread_mutex_unlock(&a->lock); }
    vaud_free(a);
    return rc;
}
/* the start of a line that a crash left is added to <path>.torn, then it goes from the file */
static int vaud_torn(vcol_audit *a, const VaudScan *s) {
    char *to = (char *)malloc(strlen(a->path) + 6), *b = (char *)malloc((size_t)s->torn + 1);
    int fd = -1, rc = -1;
    size_t have = 0;
    if (!to || !b) goto out;
    sprintf(to, "%s.torn", a->path);
#ifdef _WIN32
    if (_lseeki64(a->fd, (__int64)s->whole, SEEK_SET) < 0) goto out;
#else
    if (lseek(a->fd, (off_t)s->whole, SEEK_SET) < 0) goto out;
#endif
    while (have < s->torn) {
        int64_t r = v9_read(a->fd, b + have, (size_t)s->torn - have);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) goto out;
        have += (size_t)r;
    }
    b[have++] = '\n';
    if ((fd = v9_open(to, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC | O_BINARY, 0600)) < 0) goto out;
    for (size_t at = 0; at < have;) {
        int64_t w = v9_write(fd, b + at, have - at);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) goto out;
        at += (size_t)w;
    }
    if (v9_fsync(fd) || v9_ftruncate(a->fd, s->whole)) goto out;
    a->size = s->whole;
    rc = 0;
out:;
    int e = errno;
    if (fd >= 0) v9_close_fd(fd);
    free(to); free(b);
    errno = e;
    return rc;
}
int vcol_audit_open(const char *path, const char *key, const char *password, vcol_audit **out, char *err, size_t errlen) {
    VaudScan s;
    VaudKey k;
    V9Stat st;
    int rc = 0;
    if (!path || !*path || !out) return vlog_say(err, errlen, VU_E_ARG, "no file for the audit");
    *out = NULL;
    vcol_audit *a = (vcol_audit *)calloc(1, sizeof *a);
    char *lock = (char *)malloc(strlen(path) + 6);
    if (a) { a->fd = a->lock_fd = -1; a->pid = v9_getpid(); pthread_mutex_init(&a->lock, NULL); a->path = v9_strdup(path); }
    if (!a || !lock || !a->path) { rc = vlog_say(err, errlen, VU_E_OTHER, "out of memory"); goto out; }
    if (key && !(a->key = vaud_key(key, 1, password, a->fp, err, errlen))) { rc = VU_E_ARG; goto out; }
    sprintf(lock, "%s.lock", path);
    a->lock_fd = v9_open(lock, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_BINARY, 0600);
    if (a->lock_fd < 0) goto system;
    if (v9_flock_ex(a->lock_fd, 1)) { v9_close_fd(a->lock_fd); a->lock_fd = -1; rc = vlog_say(err, errlen, VU_E_BUSY, "%s: another process, or another handle, writes to it", path); goto out; }
    a->fd = v9_open(path, O_RDWR | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC | O_BINARY, 0600);
    if (a->fd < 0 || v9_fstat(a->fd, &st)) goto system;
    if (!V9_ISREG(st.st_mode)) { rc = vlog_say(err, errlen, VU_E_ARG, "%s is not a file", path); goto out; }
    k.k = a->key; memcpy(k.fp, a->fp, sizeof k.fp);
    if (vaud_scan(a->fd, &k, a->key ? 1 : 0, &s)) goto system;
    if (s.bad) { rc = vlog_say(err, errlen, VU_E_CORRUPT, "%s, line %llu: %s. Nothing is added to a broken chain", path, (unsigned long long)s.lines, s.why); goto out; }
    a->size = s.whole; a->seq = s.seq; a->marked = s.marked; a->marked_ns = vlog_mono_ns();
    memcpy(a->hash, s.hash, 32); memcpy(a->file, s.file, 16);
    if (s.torn && vaud_torn(a, &s)) goto system;
    if (!a->seq) {
        if (v9_random_bytes(a->file, 16)) { rc = vlog_say(err, errlen, VU_E_OTHER, "the system gives no random numbers"); goto out; }
        char *dir = v9_strdup(path);
        if (dir) {                                                     /* the name of a new file is on the disk too */
            char *cut = strrchr(dir, '/');
            if (!cut) v9_fsync_dir("."); else { cut[cut == dir] = 0; v9_fsync_dir(dir); }
            free(dir);
        }
    }
    if (s.torn) { vcol_kv m = {"bytes", VCOL_KV_U64, {.u = s.torn}}; rc = vaud_event(a, "vcol", "audit.torn", path, VCOL_AUDIT_ERROR, &m, 1, err, errlen); }
    if (!rc) rc = vaud_event(a, "vcol", "audit.open", path, VCOL_AUDIT_OK, NULL, 0, err, errlen);
    goto out;
system:
    { int e = errno; rc = vlog_say(err, errlen, vu_classify(e, NULL), "%s: %s", path, strerror(e)); }
out:
    free(lock);
    if (rc) { if (a) vaud_free(a); } else *out = a;
    return rc;
}
#undef VAUD_TAIL
#undef VAUD_LINE
#undef VAUD_SIGNED
