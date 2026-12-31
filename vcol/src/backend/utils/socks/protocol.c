/* protocol.c: what the two sides say to each other over a VsoLink (secure.c), and how files of Vcol are sent. Numbers are little-endian. Part of vcol.c, before server.c and client.c.
 *
 * MESSAGES. 24 bytes: kind u32, 0 u32, a number a u64, length n u64; then n bytes. One question at a time, answers in order. The client asks:
 *     PING                                                 YES
 *     LIST    folder                                       YES  JSON
 *     STAT    name                                         YES  JSON
 *     READ    a: from where; how many u32, etag 32, name   DATA                    nothing is kept from one question to the next
 *     WORK    a task as JSON                               YES  its result
 *     FOLLOW  name                                         YES, then the stream of replication (utils/replication) until the end
 *     PLAN    a: 1: send small files at once; name         YES  a plan. a = 1: all pieces follow, DATA .. END
 *     WANT    a: first 8 bytes of the plan's id; list      DATA .. END             pieces of the plan that was sent last on this connection
 *     SEND    a: size; id 16, '0' or '1' (replace),
 *             length of the name u16, name, plan           YES  a = 0: a list; the client sends DATA .. END, then comes one more YES when the file is on the disk. a = 1: it is there already
 *     APP     a: 1; 16 bytes made by chance               YES  16 bytes, others when the server was started anew. From then on the connection carries the messages of utils/app/app.proto: APP with an Ask, SAID
 *                                                               with a Say, in any order, and PING, which is answered as always (utils/app/host.c)
 *   Instead of any answer: NO, a: the code, a text. Before any answer: WAIT, any number of them: still working.
 *   DATA    a: where in the file; at most 1 MiB. A piece may come in several of them, and one of them may hold several pieces.
 *   A list: pairs of u32 (first piece, how many), rising, none twice.
 *
 * WHY A PLAN. Most changes of a .vcol file leave most of its bytes alone: rows are appended, columns are added, segments never change (SPEC.md 15); a version differs little from the one before.
 *   So the sender first says what the file consists of, and only the pieces go over the network that the receiver has nowhere: not in the older file of that name, not in what came before the
 *   connection broke, and not twice in the file itself.
 *
 * A PLAN.  "VCOLPLN1" | size of the file u64 | number of pieces u32 | log2 of their usual length u32 | for each piece: length u32, SHA-256 of its bytes.   Its id is the SHA-256 of all that.
 *   The file is cut where its last 64 bytes say so (a rolling hash), so equal bytes are cut in equal places wherever they stand: bytes that are put in somewhere move the rest and change one or two
 *   pieces. Pieces have a quarter to four times the usual length, 64 KiB up to files of 4 GiB, more for larger ones, so a plan stays small (36 bytes for each piece). Besides that the file is cut
 *   every 256 usual lengths, which lets every thread cut and hash its own stretch. The receiver takes the usual length from the plan, never the places: it believes nothing but hashes.
 *
 * WHAT IS CERTAIN. Every piece is hashed again when it arrives, and also when it is taken from an older file; the file gets its name when all pieces are right and on the disk, and not before. When
 *   the connection breaks, the next one goes on with the pieces that are missing. A SEND has a number made by chance, so the same one can be asked again without harm: the server knows whether it
 *   was done. It keeps what has come for ten minutes. A database is sent as one state (vdb_backup), of which most pieces are the same next time.
 *   Which pieces a server has is told only to those who may read there: else somebody could find out what is in a file by guessing.
 * */
#ifdef VCOL_UTILS_INSIDE

/* ================================================================ 1. messages */

enum { VSO_M_PING = 1, VSO_M_LIST, VSO_M_STAT, VSO_M_READ, VSO_M_WORK, VSO_M_FOLLOW, VSO_M_PLAN, VSO_M_WANT, VSO_M_SEND, VSO_M_APP = 11, VSO_M_YES = 64, VSO_M_DATA, VSO_M_END, VSO_M_NO, VSO_M_WAIT, VSO_M_SAID = 70 };      /* 10 and 69 are kept for browsers */
#define VSO_CHUNK (1u << 20)                                          /* a VSO_M_DATA at most */
#define VSO_READ_MOST (4u << 20)                                      /* the answer to a VSO_M_READ */
#define VSO_TEXT_MOST (64u << 20)                                     /* a task */
#define VSO_ANSWER_MOST (1ull << 30)                                  /* the result of one */
#define VSO_FAR (1ull << 63)                                          /* in a VSO_M_WAIT: the rest of the number is how far the task is, of 1000. Else it only counts */
#define VSO_SILENT_MS 60000                                           /* a side that has to say something and does not is given up; a long task sends VSO_M_WAIT */
typedef struct { uint32_t kind; uint64_t a, n; } VsoMsg;

static int vso_say(VsoLink *l, uint32_t kind, uint64_t a, const void *p, uint64_t n, char *err, size_t errlen) {
    uint8_t h[24] = {0};
    memcpy(h, &kind, 4); memcpy(h + 8, &a, 8); memcpy(h + 16, &n, 8);
    return vso_link_send(l, h, sizeof h, p, (size_t)n) ? vu_fail(err, errlen, VU_E_IO, "the connection broke") : VU_OK;
}
static int vso_say_no(VsoLink *l, int code, const char *text) { char e[80]; return vso_say(l, VSO_M_NO, (uint64_t)(int64_t)code, text, strlen(text), e, sizeof e); }
static int vso_hear_n(VsoLink *l, uint8_t *p, size_t n, uint32_t ms, const volatile int *stop) {      /* 0; -1: broken, silent or closed; 1: closed before the first byte, or *stop */
    uint64_t since = sys_mono_ms(), ends = 0;
    size_t at = 0;
    while (at < n) {
        if (at && stop && __atomic_load_n(stop, __ATOMIC_RELAXED)) {      /* what has begun may still come, but nobody keeps this side from ending by sending slowly */
            const uint64_t now = sys_mono_ms();
            if (!ends) ends = now + 5000; else if (now > ends) return -1;
        }
        const int64_t k = vso_link_read(l, p + at, n - at);
        if (k > 0) { at += (size_t)k; since = sys_mono_ms(); continue; }
        if (k == VSO_CLOSED && !at) return 1;
        if (k != VSO_AGAIN || sys_mono_ms() - since > ms) return -1;
        if (!at && stop && __atomic_load_n(stop, __ATOMIC_RELAXED)) return 1;
    }
    return 0;
}
/* the next message; its bytes come into b (emptied first, with a zero behind them). 1: he has closed. A VSO_M_NO becomes the error it names */
static int vso_hear(VsoLink *l, VsoMsg *m, WJBuf *b, uint64_t most, uint32_t ms, const volatile int *stop, char *err, size_t errlen) {
    uint8_t h[24];
    uint32_t w[2];
    b->n = 0;
    memset(m, 0, sizeof *m);
    const int r = vso_hear_n(l, h, sizeof h, ms, stop);
    if (r > 0) return 1;
    if (r < 0) return vu_fail(err, errlen, VU_E_IO, "the connection broke, or the other side says nothing any more");
    memcpy(w, h, 8); memcpy(&m->a, h + 8, 8); memcpy(&m->n, h + 16, 8);
    m->kind = w[0];
    if (w[1]) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "the other side speaks another version");
    if (m->n > (m->kind == VSO_M_NO ? 4096 : most)) return vu_fail(err, errlen, VU_E_LIMIT, "a message of %llu bytes is too long", VU_U(m->n));
    while (b->n < m->n) {                                             /* memory comes with the bytes, not with the number */
        const uint64_t k = m->n - b->n < VSO_CHUNK ? m->n - b->n : VSO_CHUNK;
        if (b->cap - b->n < k + 1) {
            const uint64_t cap = b->n + k + 1 > 2 * b->cap ? b->n + k + 1 : 2 * b->cap;
            uint8_t *q = (uint8_t *)realloc(b->p, (size_t)cap);
            if (!q) return vu_fail(err, errlen, VU_E_LIMIT, "no memory for a message");
            b->p = q; b->cap = cap;
        }
        if (vso_hear_n(l, b->p + b->n, (size_t)k, VSO_SILENT_MS, stop)) return vu_fail(err, errlen, VU_E_IO, "the connection broke");
        b->n += k;
    }
    wjb_put(b, "", 1);
    b->n--;
    if (m->kind != VSO_M_NO) return VU_OK;
    char t[400];
    size_t n = 0;
    for (; n < b->n && n < sizeof t - 1; n++) t[n] = b->p[n] < 32 || b->p[n] == 127 ? ' ' : (char)b->p[n];      /* it goes to terminals and logs */
    t[n] = 0;
    const int64_t code = (int64_t)m->a;
    return vu_fail(err, errlen, code <= VU_E_ARG && code >= VU_E_OTHER ? (int)code : VU_E_OTHER, "%s", t);
}
/* the next message that is no sign of life. told: it was a VSO_M_NO, and the connection is still in order */
static int vso_next(VsoLink *l, VsoMsg *m, WJBuf *in, uint64_t most, const volatile int *stop, int *told, char *err, size_t errlen) {
    int rc;
    do rc = vso_hear(l, m, in, most, VSO_SILENT_MS, stop, err, errlen); while (!rc && m->kind == VSO_M_WAIT);
    *told = m->kind == VSO_M_NO && rc != VU_E_LIMIT;
    return rc > 0 ? vu_fail(err, errlen, VU_E_IO, "the connection was closed") : rc;
}
/* while this side computes for long, the other one hears every ten seconds that it is still there. Nothing else may be sent between begin and end */
typedef struct { VsoLink *l; pthread_t th; int on, stop; } VsoTick;
#define VSO_LONG (64ull << 20)
static void *vso_tick_run(void *x) {
    VsoTick *t = (VsoTick *)x;
    char no[80];
    for (uint64_t k = 1, since = sys_mono_ms(); !__atomic_load_n(&t->stop, __ATOMIC_ACQUIRE); v9_sleep_ms(10))
        if (sys_mono_ms() - since >= 10000) { since = sys_mono_ms(); if (vso_say(t->l, VSO_M_WAIT, k++, NULL, 0, no, sizeof no)) break; }
    return NULL;
}
static void vso_tick_begin(VsoTick *t, VsoLink *l, uint64_t bytes) {      /* small files are done at once and need none */
    memset(t, 0, sizeof *t);
    t->l = l;
    t->on = bytes >= VSO_LONG && !pthread_create(&t->th, NULL, vso_tick_run, t);
}
static void vso_tick_end(VsoTick *t) {
    if (!t->on) return;
    __atomic_store_n(&t->stop, 1, __ATOMIC_RELEASE);
    pthread_join(t->th, NULL);
    t->on = 0;
}

/* ================================================================ 2. names and files, for both sides */

static int vso_ends(const char *p, size_t n, const char *end) { const size_t m = strlen(end); return n > m && !memcmp(p + n - m, end, m); }
static int vso_kind_ok(const char *p, size_t n) {                    /* what lies beside a file (locks, WAL, journals) is not for others: a journal that is sent here would change its file */
    return vso_ends(p, n, ".vcol") || vso_ends(p, n, ".vcolx") || vso_ends(p, n, ".lku") || vso_ends(p, n, ".sig");
}
static int vso_part_ok(const char *p, size_t n) {
    if (!n || n > 255 || *p == '.' || p[n - 1] == '.' || p[n - 1] == ' ') return 0;      /* hidden, "..", and what Windows would shorten */
    for (size_t k = 0; k < n; k++) if ((uint8_t)p[k] < 32 || p[k] == 127 || strchr("\\:*?\"<>|", p[k])) return 0;
    return 1;
}
/* a name from outside -> the file here. folder: 1: a folder, "" is the first one; 0: a file, which need not exist */
static int vso_path(const char *root, const char *rel, size_t n, int folder, char **out, char *err, size_t errlen) {
    *out = NULL;
    if (n > 1024 || (!n && !folder)) return vu_fail(err, errlen, VU_E_ARG, "a name has 1 to 1024 bytes");
    char *p = (char *)edit_xmalloc(strlen(root) + n + 2);
    size_t at = strlen(root), from = 0;
    memcpy(p, root, at + 1);
    for (size_t k = 0; n && k <= n; k++) {
        if (k < n && rel[k] != '/') continue;
        if (!vso_part_ok(rel + from, k - from)) { free(p); return vu_fail(err, errlen, VU_E_ARG, "this is no name of a file here: folders and files are parted by /, and no part begins with a dot"); }
        p[at++] = '/';
        memcpy(p + at, rel + from, k - from);
        at += k - from; p[at] = 0;
        from = k + 1;
        if (sys_is_link(p)) { free(p); return vu_fail(err, errlen, VU_E_PERM, "links are not followed here"); }
    }
    if (!folder && !vso_kind_ok(p, at)) { free(p); return vu_fail(err, errlen, VU_E_PERM, "only files .vcol, .vcolx, .lku and .sig are here"); }
    *out = p;
    return VU_OK;
}
/* a message without the folder of the server */
static void vso_hide(char *t, const char *root) {
    const size_t n = strlen(root);
    if (n < 2) return;
    for (char *p = t; (p = strstr(p, root));) { const size_t k = n + (p[n] == '/'); memmove(p, p + k, strlen(p + k) + 1); }
}

/* a file to be read, and how it can be told that somebody has changed it. still: one finished state of a plain file, which others may go on changing: they only put something behind it, or
 * a new file in its place, and of what stands before only the prefix changes, which is kept here */
typedef struct { int fd, copied, still; uint64_t size; int64_t mtime; char etag[33]; uint8_t head[HDR_READ]; VuStage copy; } VsoFile;
static int vso_etag(int fd, VsoFile *f) {
    V9Stat st;
    uint8_t d[32];
    if (v9_fstat(fd, &st) || !V9_ISREG(st.st_mode)) return -1;
    const uint64_t w[4] = {(uint64_t)st.st_ino, (uint64_t)st.st_dev, (uint64_t)st.st_size, (uint64_t)vu_mtime_ns(&st)};
    sha256((const uint8_t *)w, sizeof w, d);
    hex(d, 16, f->etag);
    f->etag[32] = 0; f->size = w[2]; f->mtime = (int64_t)st.st_mtime * 1000;
    return 0;
}
static void vso_file_close(VsoFile *f) {
    if (f->fd >= 0) v9_close_fd(f->fd);
    if (f->copied) vu_stage_abort(&f->copy);
    f->fd = -1; f->copied = 0;
}
static void vso_file_still(VsoFile *f, const char *path) {
    for (int k = 0; k < 20; k++) {
        PlainEnd e;
        V9Stat st;
        if (k) v9_sleep_ms(1);
        plain_end(f->fd, path, &e);
        if (v9_fstat(f->fd, &st) || hdr_get(f->fd, f->head) < 0) return;
        if (!vcol_hdr_prefix_ok(f->head)) continue;                   /* it is just being written */
        if (e.live ? mark_fec(f->fd, e.end, (uint64_t)st.st_size) : mark_no(path) != e.seq) continue;      /* a change began, or repair bytes or a seal are not away yet */
        if (!e.live && e.end != (uint64_t)st.st_size) return;         /* they are there: the next change takes them away */
        f->size = e.end; f->still = 1;
        return;
    }
}
/* whole: to be given away. Of a database a copy of one state, with what is in its WAL; of a plain file with deleted or replaced values that are still in its bytes a copy without them.
 * Copies vanish with vso_file_close */
static int vso_file_open(VsoFile *f, const char *path, int whole, char *err, size_t errlen) {
    int rc = vu_exists(path);
    memset(f, 0, sizeof *f);
    f->fd = -1;
    if (rc <= 0) return rc ? VU_SYS(path) : vu_fail(err, errlen, VU_E_NOTFOUND, "%s: there is no such file", path);
    if ((rc = vcol_may(path, VCOL_MAY_READ, err, errlen))) return rc;
    const int base = whole && vdb_is(path), plain = whole && !base && vso_ends(path, strlen(path), ".vcol");
    if (!base) {
        if ((f->fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY)) < 0 || vso_etag(f->fd, f)) { rc = VU_SYS(path); vso_file_close(f); return rc; }
        if (plain) vso_file_still(f, path);                           /* first: what is deleted from now on is not deleted in this state */
        char no[300];
        if (!plain || cln_waits(path, no, sizeof no) != 1) return VU_OK;
        v9_close_fd(f->fd);
        f->fd = -1; f->still = 0;
    }
    if ((rc = vu_stage_open(path, &f->copy, err, errlen))) return rc;
    f->copied = 1;
    rc = base ? vdb_backup_go(path, f->copy.tmp, 0, err, errlen) : vu_copy_as(path, f->copy.tmp, VU_CREATE, 0, err, errlen);      /* nothing beside it: that would stay there */
    if (!rc && ((f->fd = v9_open(f->copy.tmp, (O_RDONLY | O_CLOEXEC) | O_BINARY)) < 0 || vso_etag(f->fd, f))) rc = VU_SYS(path);
    if (rc) vso_file_close(f);
    return rc;
}
/* n bytes; VU_E_CONFLICT when the file is no longer as it was when it was opened. n 0: only that. A file that is still has to have the prefix that its plan was made of */
static int vso_file_read(const VsoFile *f, uint8_t *p, uint64_t n, uint64_t off, char *err, size_t errlen) {
    VsoFile now;
    if (off > f->size || n > f->size - off) return vu_fail(err, errlen, VU_E_ARG, "behind the end of the file");
    const int64_t got = n ? read_full(f->fd, p, n, off) : 0;
    if (f->still) {
        uint8_t h[HDR_READ];
        if (!n) return hdr_get(f->fd, h) < 0 || memcmp(h, f->head, HDR_READ) ? vu_fail(err, errlen, VU_E_CONFLICT, "the file was changed while it was read: open it again") : VU_OK;
        if (off < HDR_READ && got > 0) memcpy(p, f->head + off, n < HDR_READ - off ? (size_t)n : (size_t)(HDR_READ - off));
        return got == (int64_t)n ? VU_OK : vu_fail(err, errlen, VU_E_IO, "the file cannot be read");
    }
    if (vso_etag(f->fd, &now) || strcmp(now.etag, f->etag)) return vu_fail(err, errlen, VU_E_CONFLICT, "the file was changed while it was read: open it again");
    return got == (int64_t)n ? VU_OK : vu_fail(err, errlen, VU_E_IO, "the file cannot be read");
}
static int vso_target_ok(const char *path, int mode, char *err, size_t errlen) {      /* may a file that comes over the network get this name? */
    const int there = vu_exists(path);
    if (mode != VU_CREATE && mode != VU_REPLACE) return vu_fail(err, errlen, VU_E_ARG, "the mode is VU_CREATE or VU_REPLACE");
    if (vcol_name_free(path, err, errlen)) return VU_E_ARG;
    if (there < 0) return VU_SYS(path);
    if (!there) return VU_OK;
    if (mode == VU_CREATE) return vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", path);
    if (vdb_is(path)) return vu_fail(err, errlen, VU_E_EXISTS, "%s: this is a database, which may be in use: it is not replaced as a whole. Take another name, or move it away first", path);
    return vcol_may(path, VCOL_MAY_WRITE | VCOL_MAY_DELETE, err, errlen);
}
static int vso_put_fd(const VuStage *s, char *err, size_t errlen) {
    const int fd = v9_open(s->tmp, (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0666);
    if (fd < 0) return VU_SYS(s->path);
    return fd;
}

/* ================================================================ 3. plans */

#define VSO_PLAN_MAGIC "VCOLPLN1"
enum { VSO_PLAN_HEAD = 24, VSO_PLAN_PIECE = 36, VSO_LOG_LEAST = 16, VSO_LOG_MOST = 26, VSO_CUT_BUF = 256 << 10 };
#define VSO_AT_ONCE (1u << 20)                                        /* a file up to this size comes with its plan */
typedef struct { uint8_t h[32]; uint64_t off; uint32_t len; } VsoPiece;
typedef struct { uint64_t size; uint32_t n, log; uint8_t id[32]; VsoPiece *p; } VsoPlan;

typedef struct { VsoPiece *p; uint32_t n, cap; } VsoSome;
typedef struct { int fd, bad; const volatile int *stop; uint64_t size, step, mask, gear[256]; uint32_t least, most; VsoSome *s; } VsoCutting;

static void vso_some_add(VsoSome *s, const VsoPiece *x) {
    if (s->n == s->cap) {
        const uint32_t cap = s->cap ? 2 * s->cap : 64;
        VsoPiece *q = (VsoPiece *)edit_xmalloc((size_t)cap * sizeof *q);
        if (s->n) memcpy(q, s->p, s->n * sizeof *q);
        free(s->p);
        s->p = q; s->cap = cap;
    }
    s->p[s->n++] = *x;
}
static void vso_cut_one(uint64_t k, void *ctx) {                      /* one stretch: cut and hashed in one go, with little memory */
    VsoCutting *c = (VsoCutting *)ctx;
    const uint64_t end = c->size - k * c->step < c->step ? c->size : (k + 1) * c->step;
    uint8_t *b = (uint8_t *)edit_xmalloc(VSO_CUT_BUF);
    VsoPiece x;
    Sha s;
    uint64_t h = 0;
    int open = 0;
    memset(&x, 0, sizeof x);
    x.off = k * c->step;
    for (uint64_t at = x.off; at < end && !__atomic_load_n(&c->bad, __ATOMIC_RELAXED);) {
        const size_t n = end - at < VSO_CUT_BUF ? (size_t)(end - at) : VSO_CUT_BUF;
        if ((c->stop && __atomic_load_n(c->stop, __ATOMIC_RELAXED)) || read_full(c->fd, b, n, at) != (int64_t)n) { __atomic_store_n(&c->bad, 1, __ATOMIC_RELAXED); break; }
        at += n;
        for (size_t i = 0; i < n;) {
            size_t j = i;
            int cut = 0;
            if (!open) { sha_init_big(&s); open = 1; x.len = 0; h = 0; }
            if (x.len + 64 < c->least) {                              /* a bit of h depends on the last 64 bytes only: what is before them need not be looked at */
                const size_t skip = c->least - 64 - x.len;
                j += skip < n - i ? skip : n - i;
                x.len += (uint32_t)(j - i);
            }
            while (j < n && !cut) { h = (h << 1) + c->gear[b[j++]]; x.len++; cut = (x.len >= c->least && !(h & c->mask)) || x.len == c->most; }
            sha_update(&s, b + i, j - i);
            i = j;
            if (cut) { sha_final(&s, x.h); vso_some_add(&c->s[k], &x); x.off += x.len; open = 0; }
        }
    }
    if (open) { sha_final(&s, x.h); if (!__atomic_load_n(&c->bad, __ATOMIC_RELAXED)) vso_some_add(&c->s[k], &x); }
    free(b);
}
static uint32_t vso_plan_log(uint64_t size) { uint32_t l = VSO_LOG_LEAST; while (l < VSO_LOG_MOST && size >> l > 65536) l++; return l; }
static void vso_plan_free(VsoPlan *p) { free(p->p); memset(p, 0, sizeof *p); }
/* log 0: as the size wants it. The caller looks whether the file stayed the same meanwhile */
static int vso_plan_make(int fd, uint64_t size, uint32_t log, const volatile int *stop, VsoPlan *out, char *err, size_t errlen) {
    VsoCutting c;
    uint64_t n = 0;
    memset(out, 0, sizeof *out); memset(&c, 0, sizeof c);
    if (!log) log = vso_plan_log(size);
    c.fd = fd; c.size = size; c.stop = stop; c.step = 256ull << log; c.least = (1u << log) / 4; c.most = 4u << log;
    c.mask = ~0ull << (64 - log);                                     /* the highest bits: all of the last 64 bytes have a part in them */
    for (uint32_t k = 0; k < 256; k++) c.gear[k] = mix64(0x9E3779B97F4A7C15ull * (k + 1));      /* both sides have to have the same: never change this */
    const uint64_t ns = size / c.step + (size % c.step != 0);
    c.s = (VsoSome *)edit_xcalloc((size_t)(ns + 1) * sizeof *c.s);
    w5_map(ns < 2 ? 1 : threads_for(0), ns, vso_cut_one, &c);
    for (uint64_t k = 0; k < ns; k++) n += c.s[k].n;
    int rc = c.bad ? (stop && __atomic_load_n(stop, __ATOMIC_RELAXED) ? vu_fail(err, errlen, VU_E_BUSY, "stopped") : vu_fail(err, errlen, VU_E_IO, "the file cannot be read, or became shorter"))
           : n > (VSO_TEXT_MOST - 4096) / VSO_PLAN_PIECE ? vu_fail(err, errlen, VU_E_LIMIT, "the file is too large to be sent") : VU_OK;
    if (!rc) {
        out->size = size; out->log = log;
        out->p = (VsoPiece *)edit_xmalloc((size_t)(n + 1) * sizeof *out->p);
        for (uint64_t k = 0; k < ns; k++) if (c.s[k].n) { memcpy(out->p + out->n, c.s[k].p, c.s[k].n * sizeof *out->p); out->n += c.s[k].n; }
    }
    for (uint64_t k = 0; k < ns; k++) free(c.s[k].p);
    free(c.s);
    return rc;
}
static void vso_plan_text(VsoPlan *p, WJBuf *o) {                     /* put behind what is in o. Sets the id */
    uint8_t h[VSO_PLAN_HEAD];
    const uint64_t from = o->n;
    memcpy(h, VSO_PLAN_MAGIC, 8); memcpy(h + 8, &p->size, 8); memcpy(h + 16, &p->n, 4); memcpy(h + 20, &p->log, 4);
    wjb_put(o, h, sizeof h);
    for (uint32_t k = 0; k < p->n; k++) { uint8_t x[VSO_PLAN_PIECE]; memcpy(x, &p->p[k].len, 4); memcpy(x + 4, p->p[k].h, 32); wjb_put(o, x, sizeof x); }
    sha256(o->p + from, o->n - from, p->id);
}
static int vso_plan_read(const uint8_t *t, uint64_t n, VsoPlan *p, char *err, size_t errlen) {      /* from outside: nothing in it is believed */
    uint64_t at = 0;
    memset(p, 0, sizeof *p);
    if (n < VSO_PLAN_HEAD || memcmp(t, VSO_PLAN_MAGIC, 8)) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "this is no plan of a file");
    memcpy(&p->size, t + 8, 8); memcpy(&p->n, t + 16, 4); memcpy(&p->log, t + 20, 4);
    int ok = p->log >= VSO_LOG_LEAST && p->log <= VSO_LOG_MOST && p->size <= INT64_MAX && n - VSO_PLAN_HEAD == (uint64_t)p->n * VSO_PLAN_PIECE;
    if (ok) p->p = (VsoPiece *)edit_xmalloc(((size_t)p->n + 1) * sizeof *p->p);
    for (uint32_t k = 0; ok && k < p->n; k++) {
        const uint8_t *x = t + VSO_PLAN_HEAD + (uint64_t)k * VSO_PLAN_PIECE;
        VsoPiece *q = &p->p[k];
        memcpy(&q->len, x, 4); memcpy(q->h, x + 4, 32);
        q->off = at;
        ok = q->len && q->len <= 4u << p->log && q->len <= p->size - at;
        if (ok) at += q->len;
    }
    if (!ok || at != p->size) { vso_plan_free(p); return vu_fail(err, errlen, VU_E_DATA, "the plan of the file is wrong"); }
    sha256(t, n, p->id);
    return VU_OK;
}

/* ---- finding a piece by its hash. The hashes of a plan may be chosen to fall into one place, so a number made by chance goes in as well */
typedef struct { const VsoPiece *p; uint32_t *slot; uint64_t mask, salt; } VsoFind;
#define VSO_NONE UINT32_MAX
static uint64_t vso_find_at(const VsoFind *f, const uint8_t h[32]) {
    uint64_t w[4], x = f->salt;
    memcpy(w, h, 32);
    for (int k = 0; k < 4; k++) x = mix64(x ^ w[k]);
    return x & f->mask;
}
static uint32_t vso_find_get(const VsoFind *f, const VsoPiece *x) {
    for (uint64_t at = vso_find_at(f, x->h); f->slot[at]; at = (at + 1) & f->mask) { const uint32_t k = f->slot[at] - 1; if (f->p[k].len == x->len && !memcmp(f->p[k].h, x->h, 32)) return k; }
    return VSO_NONE;
}
static void vso_find_new(VsoFind *f, const VsoPiece *p, uint32_t n, const uint8_t *have) {      /* have: NULL, or only those. Of equal ones the first */
    uint64_t cap = 16;
    while (cap < 2ull * n) cap *= 2;
    f->p = p; f->mask = cap - 1; f->slot = (uint32_t *)edit_xcalloc((size_t)cap * 4);
    if (v9_random_bytes((uint8_t *)&f->salt, 8)) f->salt = sys_mono_ms() ^ (uint64_t)(uintptr_t)f->slot;
    for (uint32_t k = 0; k < n; k++) {
        if ((have && !have[k]) || vso_find_get(f, &p[k]) != VSO_NONE) continue;
        uint64_t at = vso_find_at(f, p[k].h);
        while (f->slot[at]) at = (at + 1) & f->mask;
        f->slot[at] = k + 1;
    }
}

/* ================================================================ 4. receiving */

/* a file that is being put together beside its place. All zero: none */
typedef struct {
    VsoPlan plan;
    VuStage g; int fd;
    uint8_t *have;                                                    /* for each piece: it stands in the stage, and its hash was right */
    uint32_t *same;                                                   /* the first piece with the same bytes; only that one is sent */
    uint64_t moved;                                                   /* bytes that came over the network */
} VsoTake;

static void vso_take_drop(VsoTake *t) {
    if (t->have) { if (t->fd >= 0) v9_close_fd(t->fd); vu_stage_abort(&t->g); }
    vso_plan_free(&t->plan);
    free(t->have); free(t->same);
    memset(t, 0, sizeof *t);
}
static int vso_take_begin(VsoTake *t, const char *path, const uint8_t *text, uint64_t n, char *err, size_t errlen) {
    VsoFind f;
    memset(t, 0, sizeof *t);
    int rc = vso_plan_read(text, n, &t->plan, err, errlen);
    if (rc) return rc;
    if ((rc = vu_stage_open(path, &t->g, err, errlen))) { vso_plan_free(&t->plan); return rc; }
    t->fd = vso_put_fd(&t->g, err, errlen);
    if (t->fd < 0) { rc = t->fd; vu_stage_abort(&t->g); vso_plan_free(&t->plan); return rc; }
    t->have = (uint8_t *)edit_xcalloc((size_t)t->plan.n + 1);
    t->same = (uint32_t *)edit_xmalloc(((size_t)t->plan.n + 1) * 4);
    vso_find_new(&f, t->plan.p, t->plan.n, NULL);
    for (uint32_t k = 0; k < t->plan.n; k++) t->same[k] = vso_find_get(&f, &t->plan.p[k]);
    free(f.slot);
    return VU_OK;
}
typedef struct { VsoTake *t; int src; uint64_t *from; } VsoFill;      /* from: where the bytes of a piece stand in src, + 1 */
static void vso_fill_one(uint64_t k, void *ctx) {                     /* what is wrong or cannot be read is simply not there: then it is sent */
    VsoFill *f = (VsoFill *)ctx;
    const VsoPiece *x = &f->t->plan.p[k];
    if (!f->from[k]) return;
    uint8_t *b = (uint8_t *)malloc(VSO_CUT_BUF), h[32];
    int bad = !b;
    Sha s;
    sha_init_big(&s);
    for (uint32_t at = 0; !bad && at < x->len;) {
        const uint32_t n = x->len - at < VSO_CUT_BUF ? x->len - at : VSO_CUT_BUF;
        bad = read_full(f->src, b, n, f->from[k] - 1 + at) != (int64_t)n || wall(f->t->fd, b, n, x->off + at);
        if (!bad) sha_update(&s, b, n);
        at += n;
    }
    sha_final(&s, h);
    f->t->have[k] = !bad && !memcmp(h, x->h, 32);
    free(b);
}
static void vso_take_fill(VsoTake *t, int src, const VsoPlan *old, const uint8_t *have) {      /* what stands in another file already. have: NULL, or only these pieces of it */
    VsoFind f;
    VsoFill g = {t, src, (uint64_t *)edit_xcalloc(((size_t)t->plan.n + 1) * 8)};
    uint32_t some = 0;
    vso_find_new(&f, old->p, old->n, have);
    for (uint32_t k = 0; k < t->plan.n; k++) {
        const uint32_t w = t->have[k] || t->same[k] != k ? VSO_NONE : vso_find_get(&f, &t->plan.p[k]);
        if (w != VSO_NONE) { g.from[k] = old->p[w].off + 1; some++; }
    }
    free(f.slot);
    if (some) w5_map(some < 2 ? 1 : threads_for(0), t->plan.n, vso_fill_one, &g);
    free(g.from);
}
static void vso_take_base(VsoTake *t, const char *path, const volatile int *stop) {      /* the older file of that name. It only saves work, so an error here is none */
    VsoFile f;
    VsoPlan p;
    char no[300];
    if (!t->plan.n || vso_file_open(&f, path, 0, no, sizeof no)) return;
    if (!vso_plan_make(f.fd, f.size, t->plan.log, stop, &p, no, sizeof no)) { vso_take_fill(t, f.fd, &p, NULL); vso_plan_free(&p); }
    vso_file_close(&f);
}
static void vso_take_want(const VsoTake *t, WJBuf *o) {
    for (uint32_t k = 0; k < t->plan.n;) {
        uint32_t w[2] = {k, 0};
        while (k < t->plan.n && !t->have[k] && t->same[k] == k) { k++; w[1]++; }
        if (w[1]) wjb_put(o, w, 8); else k++;
    }
}
/* the pieces that vso_take_want has named, or all of them, and VSO_M_END. What has come before an error stays */
static void vso_moves(uint64_t n) { V9Part *const p = v9_part_here(); if (p && !strcmp(p->step, "copying")) v9_part_add(p, n); }      /* vso_get and vso_put; on the server nobody looks */
static int vso_take_hear(VsoTake *t, VsoLink *l, int all, WJBuf *in, const volatile int *stop, int *told, char *err, size_t errlen) {
    const uint8_t *p = NULL;
    uint64_t left = 0, at = 0;
    VsoMsg m;
    int rc = VU_OK;
    *told = 0;
    for (uint32_t k = 0; !rc && k < t->plan.n; k++) {
        const VsoPiece *x = &t->plan.p[k];
        uint64_t off = x->off, need = x->len;
        uint8_t h[32];
        Sha s;
        if (!all && (t->have[k] || t->same[k] != k)) continue;
        sha_init_big(&s);
        while (!rc && need) {
            if (!left) {
                if ((rc = vso_next(l, &m, in, VSO_CHUNK, stop, told, err, errlen))) break;
                p = in->p; left = m.kind == VSO_M_DATA ? m.n : 0; at = m.a;
            }
            if (!left || at != off) { rc = vu_fail(err, errlen, VU_E_DATA, "other data came than was asked for"); break; }
            const uint64_t n = left < need ? left : need;
            if (wall(t->fd, p, n, off)) { rc = VU_SYS(t->g.path); break; }
            sha_update(&s, p, n);
            p += n; left -= n; at += n; off += n; need -= n;
            vso_moves(n);
        }
        sha_final(&s, h);
        if (!rc && memcmp(h, x->h, 32)) rc = vu_fail(err, errlen, VU_E_CORRUPT, "a piece of the file came with other bytes than the plan says");
        if (!rc) { t->have[k] = 1; t->moved += x->len; }
    }
    if (!rc && !(rc = left ? VU_E_DATA : vso_next(l, &m, in, 0, stop, told, err, errlen)) && m.kind != VSO_M_END) rc = VU_E_DATA;
    if (rc == VU_E_DATA && !*told) vu_fail(err, errlen, rc, "other data came than was asked for");
    return rc;
}
/* does the content go with the name? Only the beginning is looked at: whether a file is whole is known by now, whether it is good is for the readers */
static int vso_fits(int fd, const char *path, char *err, size_t errlen) {
    const size_t n = strlen(path);
    uint8_t h[HDR_READ];
    int ok = 1;
    if (vso_ends(path, n, ".vcol") || vso_ends(path, n, ".vcolx")) {
        const int r = hdr_get(fd, h);
        if (r < 0) return VU_SYS(path);
        ok = r;
    } else if (vso_ends(path, n, ".lku")) {
        static const char ptn[16] = PLK_MAGIC, ver[16] = VVL_MAGIC;
        ok = read_full(fd, h, 16, 0) == 16 && (!memcmp(h, ptn, 16) || !memcmp(h, ver, 16));
    }
    return ok ? VU_OK : vu_fail(err, errlen, VU_E_DATA, "%s: the content is no Vcol file of this kind", path);
}
/* all pieces are there: the file gets its name. t is gone, also after an error */
static int vso_take_end(VsoTake *t, int mode, int look, char *err, size_t errlen) {
    VsoFill g = {t, t->fd, (uint64_t *)edit_xcalloc(((size_t)t->plan.n + 1) * 8)};
    uint32_t some = 0;
    int rc = VU_OK;
    for (uint32_t k = 0; k < t->plan.n; k++) if (!t->have[k] && t->same[k] != k) { g.from[k] = t->plan.p[t->same[k]].off + 1; some++; }
    if (some) w5_map(threads_for(0), t->plan.n, vso_fill_one, &g);
    free(g.from);
    for (uint32_t k = 0; !rc && k < t->plan.n; k++) if (!t->have[k]) rc = vu_fail(err, errlen, VU_E_DATA, "the file is not complete");
    if (!rc && look) rc = vso_fits(t->fd, t->g.path, err, errlen);
    if (v9_close_fd(t->fd) && !rc) rc = VU_SYS(t->g.path);
    t->fd = -1;
    if (!rc) rc = vu_stage_commit(&t->g, mode, NULL, err, errlen);      /* on the disk, then under its name. Frees the stage, also after an error */
    vso_take_drop(t);
    return rc;
}

/* ================================================================ 5. sending */

static uint64_t vso_want_bytes(const VsoPlan *p, const uint8_t *want, uint64_t n) {      /* UINT64_MAX: this is no list for this plan */
    uint64_t next = 0, sum = 0;
    if (n % 8) return UINT64_MAX;
    for (uint64_t k = 0; k < n; k += 8) {
        uint32_t w[2];
        memcpy(w, want + k, 8);
        if (!w[1] || w[0] < next || w[0] >= p->n || w[1] > p->n - w[0]) return UINT64_MAX;      /* rising: nobody gets a file a thousand times for one question */
        next = (uint64_t)w[0] + w[1];
        const VsoPiece *z = &p->p[next - 1];
        sum += z->off + z->len - p->p[w[0]].off;
    }
    return sum;
}
/* DATA .. END. net: it was the connection that failed. Else the other side still waits, for a VSO_M_NO perhaps */
static int vso_give(VsoLink *l, const VsoFile *f, const VsoPlan *p, const uint8_t *want, uint64_t nwant, const volatile int *stop, uint64_t *sent, int *net, char *err, size_t errlen) {
    int rc = VU_OK;
    *net = 0;
    if (vso_want_bytes(p, want, nwant) == UINT64_MAX) return vu_fail(err, errlen, VU_E_ARG, "invalid list of pieces");
    uint8_t *b = (uint8_t *)edit_xmalloc(VSO_CHUNK);
    for (uint64_t k = 0; !rc && k < nwant; k += 8) {
        uint32_t w[2];
        memcpy(w, want + k, 8);
        const VsoPiece *z = &p->p[w[0] + w[1] - 1];
        for (uint64_t at = p->p[w[0]].off, end = z->off + z->len; !rc && at < end;) {
            const uint64_t n = end - at < VSO_CHUNK ? end - at : VSO_CHUNK;
            if (stop && __atomic_load_n(stop, __ATOMIC_RELAXED)) rc = vu_fail(err, errlen, VU_E_BUSY, "it was stopped");
            else if (!(rc = vso_file_read(f, b, n, at, err, errlen)) && (rc = vso_say(l, VSO_M_DATA, at, b, n, err, errlen))) *net = 1;
            at += n;
            if (!rc && sent) *sent += n;
            if (!rc) vso_moves(n);
        }
    }
    free(b);
    if (!rc && (rc = vso_say(l, VSO_M_END, 0, NULL, 0, err, errlen))) *net = 1;
    return rc;
}
#endif
