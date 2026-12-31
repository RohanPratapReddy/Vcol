/* replication.c: see replication.h. vcol.c includes this file behind db/db.c, whose registry and WAL it reads; compiled by itself it is empty. db.c does not call it yet.
 *
 *   1 the role      path.repl, and the lock of the process that replicates      4 the primary   what a replica lacks, and sending it
 *   2 a state       trailer, root and WAL of a file, as they are on the disk    5 the replica   putting it on the disk
 *   3 messages      frames of utils.h with a position in front                  6 functions     what replication.h declares
 *
 * The two sides take turns: the primary says one thing and the replica answers it, so one thread per connection is enough, and a slow replica slows down nobody else. */
#ifndef VCOL_UTILS_INSIDE
typedef int vrep_part_of_vcol_c;
#else
#include "replication.h"

#define RP_PIECE (4u << 20)                                          /* bytes of a file in one message */
#define RP_MOST (RP_PIECE + 4096u)                                   /* .. and the longest message that is taken */
#define RP_HEAD 40u                                                  /* position 24, flags u32, u32 0, offset u64 */
#define RP_HIST 64u
#define RP_HELLO_MS 10000u
#define RP_STEP_MS 600000u                                           /* a replica may flush and check a large copy for so long without a word */
enum { RP_HELLO = 16, RP_FILE, RP_WAL, RP_COPY, RP_DONE, RP_ALIVE, RP_COMPANION, RP_NO, RP_PREFIX, RP_PROGRAMS, RP_PAGES, RP_FILES };       /* COMPANION: path.db. PROGRAMS: qv_path, shop.qvcol of shop.vcol. PAGES: shop.dvcol, only to a replica whose hello says "pages": 1, older ones do not know it. PREFIX: the first 256 or 320 bytes, which change in place: types, permissions, salt and id */
enum { RP_FIRST = 1, RP_LAST = 2, RP_NEWWAL = 4, RP_ASIDE = 8 };     /* NEWWAL: the head of the WAL that the new trailer names comes first. ASIDE: what the replica has is kept under another name */
enum { RP_REPLICA, RP_PRIMARY, RP_FENCED };
static const char *const rp_roles[] = {"replica", "primary", "fenced"};

static uint64_t rp_now(void) { return (uint64_t)(mono_now() * 1000.0); }
static int rp_cmp(const VrepPos *a, const VrepPos *b) {
    if (a->term != b->term) return a->term < b->term ? -1 : 1;
    if (a->generation != b->generation) return a->generation < b->generation ? -1 : 1;
    return a->transaction < b->transaction ? -1 : a->transaction > b->transaction;
}
static int rp_unhex(const char *s, uint8_t *o, size_t n) {           /* exactly 2 n digits */
    if (!s || strlen(s) != 2 * n) return -1;
    for (size_t k = 0; k < 2 * n; k++) {
        int c = s[k], v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (v < 0) return -1;
        o[k / 2] = (uint8_t)(k & 1 ? o[k / 2] | v : v << 4);
    }
    return 0;
}
static int rp_node_ok(const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (!n || n > 63) return 0;
    for (size_t k = 0; k < n; k++) if (!((s[k] >= '0' && s[k] <= '9') || (s[k] >= 'A' && s[k] <= 'Z') || (s[k] >= 'a' && s[k] <= 'z') || s[k] == '_' || s[k] == '-')) return 0;
    return 1;
}

/* ================================================================ 1. the role */

typedef struct { char group[33], node[64]; int role; uint32_t confirm, nhist; uint64_t term; VrepPos hist[RP_HIST]; } RpState;      /* hist: the last position before each term began */
/* what a replica says it has */
typedef struct { int ok, pages, files; uint8_t id[16], trailer[72], root[32]; uint64_t end, wal_end; uint32_t wal_crc; VrepPos pos; } RpHave;

static void rp_state_json(const RpState *s, WJBuf *o) {
    vu_s(o, "{\"version\":1,\"group\":"); vu_q(o, s->group); vu_s(o, ",\"node\":"); vu_q(o, s->node); vu_s(o, ",\"role\":"); vu_q(o, rp_roles[s->role]);
    vu_f(o, ",\"term\":%llu,\"confirm\":%u,\"history\":[", VU_U(s->term), s->confirm);
    for (uint32_t k = 0; k < s->nhist; k++)
        vu_f(o, "%s{\"term\":%llu,\"generation\":%llu,\"transaction\":%llu}", k ? "," : "", VU_U(s->hist[k].term), VU_U(s->hist[k].generation), VU_U(s->hist[k].transaction));
    vu_s(o, "]");                                                    /* the caller adds what it wants, and } */
}
static int rp_u64(const WJDoc *d, int64_t o, const char *key, uint64_t *out) {
    int64_t v = vu_get_int(d, o, key, -1);
    if (v < 0) return -1;
    *out = (uint64_t)v;
    return 0;
}
/* the JSON of path.repl, and that of a hello, which has more in it. have, alive: may be NULL */
static int rp_parse(const uint8_t *p, uint64_t n, RpState *s, RpHave *have, uint32_t *alive) {
    WJDoc d; wj_init(&d);
    int64_t x = wj_parse(&d, p, n), h = vu_get(&d, x, "history"), f = vu_get(&d, x, "file");
    char *group = vu_get_str(&d, x, "group"), *node = vu_get_str(&d, x, "node"), *role = vu_get_str(&d, x, "role");
    uint64_t v = 0, c = 0;
    uint8_t g[16];
    memset(s, 0, sizeof *s);
    s->role = -1;
    for (int k = 0; role && k < 3; k++) if (!strcmp(role, rp_roles[k])) s->role = k;
    int ok = x >= 0 && d.node[x].t == WJ_OBJ && !rp_u64(&d, x, "version", &v) && v == 1 && rp_node_ok(node) && s->role >= 0 && group && (!group[0] || !rp_unhex(group, g, 16))
          && !rp_u64(&d, x, "term", &s->term) && !rp_u64(&d, x, "confirm", &c) && c <= 1000 && h >= 0 && d.node[h].t == WJ_ARR && d.node[h].n <= RP_HIST;
    if (ok) {
        memcpy(s->group, group, strlen(group) + 1); memcpy(s->node, node, strlen(node) + 1);
        s->confirm = (uint32_t)c;
        uint64_t at = (uint64_t)h + 1;
        for (uint32_t k = 0; k < d.node[h].n && ok; k++, at = wj_next(&d, at)) {
            VrepPos *q = &s->hist[k];
            ok = !rp_u64(&d, (int64_t)at, "term", &q->term) && !rp_u64(&d, (int64_t)at, "generation", &q->generation) && !rp_u64(&d, (int64_t)at, "transaction", &q->transaction)
              && q->term <= s->term && (!k || q->term > s->hist[k - 1].term);
            s->nhist = k + 1;
        }
    }
    if (ok && alive) { *alive = 0; if (!rp_u64(&d, x, "alive_ms", &v)) *alive = v > 3600000 ? 3600000 : (uint32_t)v; }
    if (have) { memset(have, 0, sizeof *have); have->pages = ok && !rp_u64(&d, x, "pages", &v) && v == 1; have->files = ok && !rp_u64(&d, x, "files", &v) && v == 1; }
    if (ok && have && f >= 0) {
        char *id = vu_get_str(&d, f, "id"), *t = vu_get_str(&d, f, "trailer"), *r = vu_get_str(&d, f, "root");
        uint64_t crc = 0;
        ok = !rp_unhex(id, have->id, 16) && !rp_unhex(t, have->trailer, 72) && !rp_unhex(r, have->root, 32) && !rp_u64(&d, f, "end", &have->end) && have->end >= 72
          && !rp_u64(&d, f, "wal_end", &have->wal_end) && !rp_u64(&d, f, "wal_crc", &crc) && crc <= 0xFFFFFFFFu;
        have->wal_crc = (uint32_t)crc; have->ok = ok;
        free(id); free(t); free(r);
    }
    free(group); free(node); free(role);
    wj_free(&d);
    return ok ? 0 : -1;
}
static int rp_state_get(const char *file, RpState *s, char *err, size_t errlen) {      /* VU_E_NOTFOUND: the file is not replicated */
    char *p = vu_join(file, ".repl");
    uint8_t *b; uint64_t n;
    int rc = vu_get_file(p, 1u << 20, &b, &n, err, errlen);
    if (!rc && rp_parse(b, n, s, NULL, NULL)) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: this does not say what role the file has", p);
    free(b); free(p);
    return rc;
}
/* Is this file a replica, or was it a primary? It is the same as another one byte for byte, its uid too, so what belongs to it goes by its name */
static int rp_twin(const char *file) {
    char *p = vu_join(file, ".repl"), e[300]; V9Stat st; const int no = errno, code = vt_code; RpState s; int is = 0;
    if (!vfi_disk_stat(p, &st)) is = rp_state_get(file, &s, e, sizeof e) || s.role != RP_PRIMARY;
    free(p); errno = no; vt_code = code;
    return is;
}
static int rp_state_put(const char *file, const RpState *s, char *err, size_t errlen) {      /* by the process that has the lock below */
    char *p = vu_join(file, ".repl");
    WJBuf o = {0};
    rp_state_json(s, &o); vu_s(&o, "}\n");
    int rc = vu_put_file(p, o.p, o.n, VU_REPLACE, 1, err, errlen);      /* 0644 less the umask: programs of other users must see that they may not write */
    free(o.p); free(p);
    return rc;
}
static int rp_own(const char *file, int *fd, char *err, size_t errlen) {
    char *p = vu_join(file, ".repl.lock");
    int rc = VU_OK;
    *fd = v9_open(p, (O_RDWR | O_CREAT | O_CLOEXEC) | O_BINARY, 0644);
    if (*fd < 0) rc = VU_SYS(p);
    else if (VCOL_FLOCK(*fd, 1, "replication file")) {
        rc = errno == EWOULDBLOCK || errno == EAGAIN ? vu_fail(err, errlen, VU_E_BUSY, "%s: a program is replicating this file already", file) : VU_SYS(p);
        v9_close_fd(*fd); *fd = -1;
    }
    free(p);
    return rc;
}
static void rp_disown(int fd) { if (fd >= 0) { VCOL_FUNLOCK(fd); v9_close_fd(fd); } }
static int rp_there(const char *file) { V9Stat st; return !v9_stat(file, &st); }

/* ================================================================ 2. a state */

typedef struct {
    int fd, walfd, wal_new; uint64_t ino, end, gen, salt;
    uint8_t id[16], trailer[72], root[32], whead[VWL_HEAD];
    uint64_t wal_end, wal_first, wal_txn, wal_size; uint32_t wal_crc;       /* up to the last commit that is whole; wal_size: how long the file was then */
} RpSeen;
typedef struct { uint64_t at; uint32_t crc; int hit; } RpProbe;      /* does a commit end there, with this checksum of all that came before? */

static void rp_seen_free(RpSeen *s) {
    if (s->fd >= 0) v9_close_fd(s->fd);
    if (s->walfd >= 0) v9_close_fd(s->walfd);
    memset(s, 0, sizeof *s);
    s->fd = s->walfd = -1;
}
static VrepPos rp_pos(const RpSeen *s, uint64_t term) { VrepPos p = {term, s->gen, s->walfd >= 0 && s->wal_txn > s->wal_first ? s->wal_txn - 1 : 0}; return p; }
static int rp_trailer_ok(const uint8_t t[72], uint64_t end) {
    return !memcmp(t, "VCLT", 4) && !memcmp(t + 64, "TRLCVCLV", 8) && box_g16(t + 4) == 5 && box_crc(t, 60) == box_g32(t + 60) && box_g64(t + 8) == end;
}
/* the root that a trailer names: id, salt and the SHA-256 of it, which tells states apart that share a generation and a length */
static int rp_root(int fd, const uint8_t t[72], uint8_t sha[32], uint8_t id[16], uint64_t *salt) {
    uint64_t end = box_g64(t + 8), off = box_g64(t + 32), len = 64 + 16ull * ((uint64_t)box_g32(t + 44) + box_g32(t + 48));
    if (end < 72 || len > end - 72 || off > end - 72 - len) return -1;
    uint8_t *b = (uint8_t *)malloc((size_t)len);
    if (!b) return -1;
    int rc = fec_read_all(fd, b, len, off) || box_crc(b, len) != box_g32(t + 56) || memcmp(b, "VREG", 4) ? -1 : 0;
    if (!rc) { v9_sha256(b, len, sha); if (id) memcpy(id, b + 8, 16); if (salt) *salt = box_g64(b + 56); }
    free(b);
    return rc;
}
/* goes on behind the last commit that was seen, with the rules of vwl_replay. What does not fit is simply not there yet */
static int rp_scan(RpSeen *s, RpProbe *probe) {
    if (s->walfd < 0) return 0;
    V9Stat st;
    if (v9_fstat(s->walfd, &st)) return -1;
    uint64_t size = s->wal_size = (uint64_t)st.st_size, at = s->wal_end;
    uint32_t crc = s->wal_crc;
    if (probe && probe->at == at && probe->crc == crc) probe->hit = 1;
    uint8_t *p = NULL;
    uint64_t cap = 0;
    while (at <= size && size - at >= VWL_REC) {
        uint8_t e[VWL_REC];
        if (fec_read_all(s->walfd, e, VWL_REC, at)) break;
        uint64_t n = box_g64(e + 16), pad = (8 - n % 8) % 8, left = size - at - VWL_REC;
        if ((e[0] != 1 && e[0] != 5) || e[1] || e[2] || e[3] || n > left || pad > left - n || box_g64(e + 8) != s->wal_txn) break;
        if (n > cap) { free(p); if (!(p = (uint8_t *)malloc((size_t)n))) return -1; cap = n; }
        if ((n && fec_read_all(s->walfd, p, n, at + VWL_REC)) || vwl_crc(s->salt, crc, e, p, n, NULL, 0) != box_g32(e + 4)) break;
        crc = box_g32(e + 4);
        at += VWL_REC + n + pad;
        if (e[0] != 5) continue;
        s->wal_txn++; s->wal_end = at; s->wal_crc = crc;
        if (probe && probe->at == at && probe->crc == crc) probe->hit = 1;
    }
    free(p);
    return 0;
}
/* the newest finished state, as every reader finds it. s is zeroed with fd = walfd = -1, or from the last look: then only what is new is read */
static int rp_look(const char *file, RpSeen *s, RpProbe *probe, char *err, size_t errlen) {
    V9Stat st;
#ifndef _WIN32                                                       /* stat has no number of the file there, so a file that was replaced could not be noticed */
    if (s->fd >= 0 && !probe && !v9_stat(file, &st) && (uint64_t)st.st_ino == s->ino && vr_end(s->fd, file) == s->end) return rp_scan(s, NULL) ? VU_SYS(file) : VU_OK;
#endif
    for (int k = 0;; k++) {
        rp_seen_free(s);
        s->fd = v9_open(file, (O_RDWR | O_CLOEXEC) | O_BINARY);
        if (s->fd < 0) s->fd = v9_open(file, (O_RDONLY | O_CLOEXEC) | O_BINARY);
        if (s->fd < 0 || v9_fstat(s->fd, &st)) return VU_SYS(file);
        s->ino = (uint64_t)st.st_ino;
        s->end = vr_end(s->fd, file);
        if (!s->end) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: this is not a database file, or it was cut short", file);
        if (fec_read_all(s->fd, s->trailer, 72, s->end - 72) || !rp_trailer_ok(s->trailer, s->end) || rp_root(s->fd, s->trailer, s->root, s->id, &s->salt))
            return vu_fail(err, errlen, VU_E_CORRUPT, "%s: its trailer or its root is damaged", file);
        s->gen = box_g64(s->trailer + 16);
        if (!s->salt) return VU_OK;
        VReg r;
        memset(&r, 0, sizeof r);
        memcpy(r.id, s->id, 16); r.salt = s->salt;
        const VSnap *was = vt_snap;                                  /* not the state of a transaction of this thread */
        vt_snap = NULL;
        s->walfd = vwl_open(file, &r, &s->wal_new, s->whead);
        vt_snap = was;
        if (s->walfd >= 0) break;
        if (k == 10) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: its write-ahead log is missing", file);
        v9_sleep_ms(2);                                              /* somebody has just begun a new one */
    }
    s->wal_end = VWL_HEAD; s->wal_first = s->wal_txn = box_g64(s->whead + 48); s->wal_crc = box_crc(s->whead, VWL_HEAD);
    return rp_scan(s, probe) ? VU_SYS(file) : VU_OK;
}
/* cheap: is it worth a look? */
static int rp_changed(const char *file, const RpSeen *s) {
    V9Stat a, b;
    return s->fd < 0 || v9_stat(file, &a) || (uint64_t)a.st_size != s->end || (uint64_t)a.st_ino != s->ino || (s->walfd >= 0 && (v9_fstat(s->walfd, &b) || (uint64_t)b.st_size != s->wal_size));
}
/* is what the replica has an earlier state of this very file? */
static int rp_prefix(const RpSeen *s, const RpHave *h) {
    uint8_t t[72], sha[32];
    if (!h->ok || h->end > s->end || memcmp(h->id, s->id, 16)) return 0;
    if (h->end == s->end) return !memcmp(h->trailer, s->trailer, 72) && !memcmp(h->root, s->root, 32);
    return !fec_read_all(s->fd, t, 72, h->end - 72) && !memcmp(t, h->trailer, 72) && rp_trailer_ok(t, h->end) && !rp_root(s->fd, t, sha, NULL, NULL) && !memcmp(sha, h->root, 32);
}
static void rp_have(RpHave *h, const RpSeen *s, uint64_t term, int wal) {      /* wal 0: its WAL is still empty */
    h->ok = 1; h->end = s->end;
    memcpy(h->id, s->id, 16); memcpy(h->trailer, s->trailer, 72); memcpy(h->root, s->root, 32);
    h->pos = rp_pos(s, term);
    h->wal_end = s->walfd < 0 ? 0 : wal ? s->wal_end : VWL_HEAD;
    h->wal_crc = s->walfd < 0 ? 0 : wal ? s->wal_crc : box_crc(s->whead, VWL_HEAD);
    if (!wal) h->pos.transaction = 0;
}

/* ================================================================ 3. messages */

typedef struct { const VrepIo *io; uint8_t *in; uint64_t nin, cap, used, sent; WJBuf out; const volatile int *stop; } RpLink;
typedef struct { int kind; VrepPos pos; uint32_t flags; uint64_t off, n; const uint8_t *p; } RpMsg;      /* p lasts until the next message */

static void rp_link_free(RpLink *l) { free(l->in); free(l->out.p); if (l->io->close) l->io->close(l->io->ctx); }
static int rp_send(RpLink *l, int kind, const VrepPos *pos, uint32_t flags, uint64_t off, const void *a, uint64_t na, const void *b, uint64_t nb, char *err, size_t errlen) {
    static const uint8_t none[VU_FRAME_HEAD];
    uint32_t w[2] = {flags, 0};
    l->out.n = 0;
    wjb_put(&l->out, none, VU_FRAME_HEAD);
    wjb_put(&l->out, &pos->term, 8); wjb_put(&l->out, &pos->generation, 8); wjb_put(&l->out, &pos->transaction, 8); wjb_put(&l->out, w, 8); wjb_put(&l->out, &off, 8);
    if (na) wjb_put(&l->out, a, na);
    if (nb) wjb_put(&l->out, b, nb);
    vu_frame_head(l->out.p, kind, l->out.p + VU_FRAME_HEAD, l->out.n - VU_FRAME_HEAD);
    if (l->io->write(l->io->ctx, l->out.p, (size_t)l->out.n) != (int64_t)l->out.n) return vu_fail(err, errlen, VU_E_IO, "the connection to the other side failed");
    l->sent += l->out.n;
    return VU_OK;
}
static void rp_no(RpLink *l, int code, const char *text) {           /* the last word; whether it arrives does not matter */
    char e[80];
    int32_t c = code;
    VrepPos none = {0, 0, 0};
    rp_send(l, RP_NO, &none, 0, 0, &c, 4, text, strlen(text), e, sizeof e);
}
/* 1: a message, 0: the end (closed, or *stop), < 0. A no of the other side is an error with its class and text */
static int rp_recv(RpLink *l, RpMsg *m, uint64_t silent_ms, char *err, size_t errlen) {
    uint64_t since = rp_now();
    if (l->used) { memmove(l->in, l->in + l->used, (size_t)(l->nin - l->used)); l->nin -= l->used; l->used = 0; }
    for (;;) {
        uint64_t want = VU_FRAME_HEAD;
        if (l->nin) {
            VuFrame f;
            int64_t k = vu_frame_get(l->in, l->nin, RP_MOST, &f);
            if (k < 0) return vu_fail(err, errlen, (int)k, "the other side sent something that is damaged, too long, or not of this protocol");
            if (k) {
                l->used = (uint64_t)k;
                if (f.n < RP_HEAD) return vu_fail(err, errlen, VU_E_CORRUPT, "a message is too short");
                m->kind = f.kind; m->pos.term = box_g64(f.p); m->pos.generation = box_g64(f.p + 8); m->pos.transaction = box_g64(f.p + 16);
                m->flags = box_g32(f.p + 24); m->off = box_g64(f.p + 32); m->p = f.p + RP_HEAD; m->n = f.n - RP_HEAD;
                if (f.kind != RP_NO) return 1;
                int32_t c = m->n >= 4 ? (int32_t)box_g32(m->p) : 0;
                char t[300]; size_t n = 0;
                for (uint64_t q = 4; q < m->n && n < sizeof t - 1; q++) t[n++] = m->p[q] < 32 || m->p[q] == 127 ? ' ' : (char)m->p[q];      /* it goes into messages and logs */
                t[n] = 0;
                return vu_fail(err, errlen, c < 0 && c >= VU_E_UNCONFIRMED ? c : VU_E_OTHER, "the other side says: %s", t);
            }
            if (l->nin >= VU_FRAME_HEAD) want += box_g64(l->in + 8);      /* the head was checked: at most RP_MOST */
        }
        if (l->stop && __atomic_load_n(l->stop, __ATOMIC_RELAXED)) return 0;
        uint64_t room = want - l->nin + 65536;
        if (l->cap - l->nin < room) { l->cap = l->nin + room; l->in = (uint8_t *)conv_xrealloc(l->in, (size_t)l->cap); }
        int64_t k = l->io->read(l->io->ctx, l->in + l->nin, (size_t)(l->cap - l->nin));
        if (k > 0) { if ((uint64_t)k > l->cap - l->nin) return vu_fail(err, errlen, VU_E_ARG, "read gave more than there is room for"); l->nin += (uint64_t)k; since = rp_now(); }
        else if (k == VREP_CLOSED) return l->nin ? vu_fail(err, errlen, VU_E_IO, "the connection ended in the middle of a message") : 0;
        else if (k != VREP_AGAIN) return vu_fail(err, errlen, VU_E_IO, "the connection to the other side failed");
        else if (rp_now() - since > silent_ms) return vu_fail(err, errlen, VU_E_IO, "the other side has said nothing for %llu ms", VU_U(rp_now() - since));
    }
}

/* ================================================================ 4. the primary */

typedef struct { char node[64]; int live; VrepPos pos; uint64_t heard, behind, sent; uint32_t copies, errors; } RpPeer;
struct Vrep {
    char *file, *real; int own;                                      /* own: the lock on path.repl.lock */
    RpState st; VrepOpt o;
    pthread_mutex_t mu; pthread_cond_t news;                         /* a commit, an answer of a replica, or the end */
    RpPeer **peer; uint32_t npeer;
    uint32_t users; int closing; uint64_t commits, opened;
    struct Vrep *next;
};
static Vrep *rp_all;
static pthread_mutex_t rp_mu = PTHREAD_MUTEX_INITIALIZER;            /* before the mutex of a Vrep */
static int rp_open_count;

static void rp_nap(Vrep *v, uint32_t ms) {                           /* with v->mu. The clock may jump: callers measure for themselves and wait in short pieces */
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    t.tv_sec += ms / 1000; t.tv_nsec += (long)(ms % 1000) * 1000000;
    if (t.tv_nsec >= 1000000000) { t.tv_nsec -= 1000000000; t.tv_sec++; }
    VCOL_COND_TIMEDWAIT(&v->news, &v->mu, &t);
}
static Vrep *rp_find(const char *file) {                             /* of this process; rp_let_go afterwards */
    if (!__atomic_load_n(&rp_open_count, __ATOMIC_ACQUIRE)) return NULL;
    char *real = (char *)edit_xmalloc(PATH_MAX + 1);
    Vrep *v = NULL;
    if (v9_realpath(file, real)) {
        VCOL_LOCK(&rp_mu, "replications");
        for (v = rp_all; v && strcmp(v->real, real); v = v->next) {}
        if (v) { VCOL_LOCK(&v->mu, "replication"); v->users++; VCOL_UNLOCK(&v->mu); }
        VCOL_UNLOCK(&rp_mu);
    }
    free(real);
    return v;
}
static void rp_let_go(Vrep *v) { VCOL_LOCK(&v->mu, "replication"); v->users--; pthread_cond_broadcast(&v->news); VCOL_UNLOCK(&v->mu); }

/* the answer to what was sent: kind RP_DONE or RP_ALIVE. 1, 0: it went away, < 0 */
static int rp_answer(Vrep *v, RpPeer *p, RpLink *l, int kind, const VrepPos *must, uint64_t silent, char *err, size_t errlen) {
    RpMsg m;
    int k = rp_recv(l, &m, silent, err, errlen);
    if (k <= 0) return k;
    if (m.kind != kind) return vu_fail(err, errlen, VU_E_CORRUPT, "the replica answered with something else (%d)", m.kind);
    if (must && rp_cmp(&m.pos, must)) return vu_fail(err, errlen, VU_E_CORRUPT, "the replica is not where it should be now");
    VCOL_LOCK(&v->mu, "replication");
    p->heard = rp_now(); p->sent = l->sent;
    if (must) { p->pos = *must; pthread_cond_broadcast(&v->news); }
    VCOL_UNLOCK(&v->mu);
    return 1;
}
/* bytes from .. to of fd as pieces of one step; the last one has `extra` in front and never less than a trailer. 1, 0, < 0 */
static int rp_step(Vrep *v, RpPeer *p, RpLink *l, int kind, int fd, uint64_t from, uint64_t to, const VrepPos *pos, uint32_t flags, const uint8_t *whead, char *err, size_t errlen) {
    uint8_t *b = (uint8_t *)edit_xmalloc(RP_PIECE), extra[32 + VWL_HEAD];
    uint64_t at = from;
    uint32_t nx = 0;
    int rc = 1;
    Sha sha;
    if (kind == RP_COPY) sha_init_big(&sha);
    while (rc > 0 && at < to) {
        uint64_t left = to - at, k = left < RP_PIECE ? left : RP_PIECE;
        if (left > k && left - k < 72) k -= 72;
        int last = k == left;
        if (fec_read_all(fd, b, k, at)) { rc = VU_SYS(v->file); break; }
        if (kind == RP_COPY) sha_update(&sha, b, k);
        if (last && kind == RP_COPY) { sha_final(&sha, extra); nx = 32; }
        if (last && whead) { memcpy(extra + nx, whead, VWL_HEAD); nx += VWL_HEAD; }
        rc = rp_send(l, kind, pos, flags | (at == from ? RP_FIRST : 0) | (last ? RP_LAST : 0) | (last && whead ? RP_NEWWAL : 0), at, extra, last ? nx : 0, b, k, err, errlen);
        if (!rc) rc = rp_answer(v, p, l, last ? RP_DONE : RP_ALIVE, last ? pos : NULL, RP_STEP_MS, err, errlen);
        at += k;
    }
    if (kind == RP_COPY && at < to) { uint8_t t[32]; sha_final(&sha, t); }      /* frees what it holds */
    free(b);
    return rc;
}
/* does the replica hold commits that are not in the history of this file? */
static int rp_beyond(const RpState *mine, const VrepPos *now, const VrepPos *its) {
    VrepPos a = *its, most = *now;
    if (its->term != mine->term) {
        uint32_t k = 0;
        while (k < mine->nhist && mine->hist[k].term <= its->term) k++;
        if (k == mine->nhist || (!k && mine->nhist == RP_HIST && mine->hist[0].term > its->term + 1)) return 1;      /* that long ago nobody knows any more */
        most = mine->hist[k];
    }
    a.term = most.term = 0;
    return rp_cmp(&a, &most) > 0;
}
static int rp_companion(Vrep *v, RpPeer *p, RpLink *l, const VrepPos *pos, int kind, char last[80], char *err, size_t errlen) {      /* path.db, the programs or the pages, when it changed. 1, 0, < 0 */
    char now[80], e[300], *c = kind == RP_PROGRAMS ? qv_path(v->file) : kind == RP_PAGES || kind == RP_FILES ? dv_side(v->file, kind == RP_FILES ? 3 : 0) : vu_join(v->file, ".db");
    uint8_t *b = NULL; uint64_t n = 0;
    int there = !vu_etag(c, 0, now, e, sizeof e), rc = 1;
    if (!there) strcpy(now, "-");
    if (strcmp(now, last)) {
        if (there && (rc = vu_get_file(c, RP_PIECE, &b, &n, err, errlen))) {
            if (rc == VU_E_LIMIT || rc == VU_E_CONFLICT) {           /* too large for one message, or just being written: the tables go on. The next change or the next connection tries again */
                VCOL_LOCK(&v->mu, "replication"); p->errors++; VCOL_UNLOCK(&v->mu);
                if (rc == VU_E_LIMIT) strcpy(last, now);
                rc = 1;
            }
        } else {
            rc = rp_send(l, kind, pos, there ? RP_LAST : 0, 0, b, n, NULL, 0, err, errlen);
            if (!rc) rc = rp_answer(v, p, l, RP_ALIVE, NULL, RP_STEP_MS, err, errlen);
            if (rc > 0) strcpy(last, now);
        }
    }
    free(b); free(c);
    return rc;
}
/* the first bytes of the file, when they changed. A new type is told before the state that has it: one too many is allowed, one too few is not. 1, 0, < 0 */
static int rp_first_bytes(Vrep *v, RpPeer *p, RpLink *l, int fd, const VrepPos *pos, uint8_t last[VCOL_HDR_BLOCK], char *err, size_t errlen) {
    uint8_t h[HDR_READ], sum[32];
    const int is = hdr_get(fd, h);
    if (is < 0) return VU_SYS(v->file);
    if (!is || hdr_sum(fd, h, sum) || memcmp(sum, h + VCOL_OFF_HDR_SHA, 32)) return 1;      /* just being written: the next turn sees it */
    const uint32_t n = vcol_hdr_at(h);
    if (!memcmp(h, last, n)) return 1;
    int rc = rp_send(l, RP_PREFIX, pos, RP_LAST, 0, h, n, NULL, 0, err, errlen);
    if (!rc) rc = rp_answer(v, p, l, RP_ALIVE, NULL, RP_STEP_MS, err, errlen);
    if (rc > 0) { memset(last, 0, VCOL_HDR_BLOCK); memcpy(last, h, n); }
    return rc;
}
/* one look at the file, and one step when there is something to send. 1: sent, 2: nothing to do, 0: it went away, < 0 */
static int rp_turn(Vrep *v, RpPeer *p, RpLink *l, RpSeen *s, RpHave *h, int *first, char comp[4][80], uint8_t head[VCOL_HDR_BLOCK], char *err, size_t errlen) {
    int rfd = vt_readers(v->file);                                   /* for the whole step: nothing that this state names is overwritten meanwhile */
    RpProbe probe = {h->wal_end, h->wal_crc, 0};
    int rc = rp_look(v->file, s, *first && h->ok ? &probe : NULL, err, errlen);
    if (!rc) {
        VrepPos now = rp_pos(s, v->st.term), body = {v->st.term, s->gen, 0};
        int aside = *first && h->ok && rp_beyond(&v->st, &now, &h->pos);
        int copy = !h->ok || aside || !rp_prefix(s, h);
        if (!copy && h->end == s->end && s->walfd >= 0) copy = (*first && !probe.hit) || h->wal_end > s->wal_end;
        if (!copy && *first) {                                       /* what it has counts from now on, in this term */
            h->pos.term = v->st.term;
            VCOL_LOCK(&v->mu, "replication"); p->pos = h->pos; pthread_cond_broadcast(&v->news); VCOL_UNLOCK(&v->mu);
        }
        *first = 0;
        VCOL_LOCK(&v->mu, "replication");
        p->behind = copy ? s->end + s->wal_end : s->end > h->end ? s->end - h->end + s->wal_end : s->wal_end > h->wal_end ? s->wal_end - h->wal_end : 0;
        VCOL_UNLOCK(&v->mu);
        const uint8_t *wh = s->walfd >= 0 ? s->whead : NULL;
        rc = rp_companion(v, p, l, &h->pos, RP_COMPANION, comp[0], err, errlen);
        if (rc > 0) rc = rp_companion(v, p, l, &h->pos, RP_PROGRAMS, comp[1], err, errlen);
        if (rc > 0 && h->pages) rc = rp_companion(v, p, l, &h->pos, RP_PAGES, comp[2], err, errlen);
        if (rc > 0 && h->files) rc = rp_companion(v, p, l, &h->pos, RP_FILES, comp[3], err, errlen);      /* what is said about its files */
        if (copy) memset(head, 0, VCOL_HDR_BLOCK);                   /* the copy has them */
        else if (rc > 0) rc = rp_first_bytes(v, p, l, s->fd, &h->pos, head, err, errlen);
        /* a replica never gets what this machine could still lose: then the two would differ after a power cut */
        if (rc > 0 && (copy || s->end > h->end)) {
            if (v9_fsync(s->fd)) rc = VU_SYS(v->file);
            else rc = rp_step(v, p, l, copy ? RP_COPY : RP_FILE, s->fd, copy ? 0 : h->end, s->end, &body, aside ? RP_ASIDE : 0, wh, err, errlen);
            if (rc > 0) { rp_have(h, s, v->st.term, 0); if (copy) { VCOL_LOCK(&v->mu, "replication"); p->copies++; VCOL_UNLOCK(&v->mu); } }
        } else if (rc > 0 && s->wal_end > h->wal_end) {
            if (v9_fsync(s->walfd)) rc = VU_SYS(v->file);
            else rc = rp_step(v, p, l, RP_WAL, s->walfd, h->wal_end, s->wal_end, &now, 0, NULL, err, errlen);
            if (rc > 0) rp_have(h, s, v->st.term, 1);
        } else if (rc > 0) rc = 2;
    }
    if (rfd >= 0) v9_close_fd(rfd);
    return rc;
}
static RpPeer *rp_peer(Vrep *v, const char *node) {                  /* NULL: a replica of this name is connected already */
    RpPeer *p = NULL;
    VCOL_LOCK(&v->mu, "replication");
    for (uint32_t k = 0; k < v->npeer; k++) if (!strcmp(v->peer[k]->node, node)) p = v->peer[k];
    if (!p) {
        p = (RpPeer *)edit_xcalloc(sizeof *p);
        memcpy(p->node, node, strlen(node) + 1);
        v->peer = (RpPeer **)conv_xrealloc(v->peer, ((size_t)v->npeer + 1) * sizeof *v->peer);
        v->peer[v->npeer++] = p;
    } else if (p->live) p = NULL;
    if (p) { p->live = 1; p->heard = rp_now(); p->sent = p->behind = 0; memset(&p->pos, 0, sizeof p->pos); }
    VCOL_UNLOCK(&v->mu);
    return p;
}
static int rp_serve(Vrep *v, RpLink *l, char *err, size_t errlen) {
    RpMsg m;
    RpState its; RpHave have; RpSeen s;
    char comp[4][80] = {"", "", "", ""};
    uint8_t head[VCOL_HDR_BLOCK] = {0};
    int first = 1, rc = rp_recv(l, &m, RP_HELLO_MS, err, errlen);
    if (rc <= 0) return rc;
    if (m.kind != RP_HELLO || rp_parse(m.p, m.n, &its, &have, NULL)) return vu_fail(err, errlen, VU_E_CORRUPT, "this is not the hello of a replica");
    have.pos = m.pos;
    if (its.group[0] ? strcmp(its.group, v->st.group) != 0 : have.ok) return vu_fail(err, errlen, VU_E_PERM, "%s belongs to another group", its.node);
    if (its.term > v->st.term) {                                     /* somebody else was promoted while this one was away */
        VCOL_LOCK(&v->mu, "replication");
        v->st.role = RP_FENCED;
        rc = rp_state_put(v->file, &v->st, err, errlen);
        VCOL_UNLOCK(&v->mu);
        return rc ? rc : vu_fail(err, errlen, VU_E_FENCED, "%s: another primary has taken over (term %llu): this one takes no more changes", v->file, VU_U(its.term));
    }
    if (its.role == RP_PRIMARY && its.term == v->st.term) return vu_fail(err, errlen, VU_E_CONFLICT, "%s says that it is the primary of the same term", its.node);
    if (!strcmp(its.node, v->st.node)) return vu_fail(err, errlen, VU_E_ARG, "the replica has the name of the primary, %s", its.node);
    RpPeer *p = rp_peer(v, its.node);
    if (!p) return vu_fail(err, errlen, VU_E_EXISTS, "a replica called %s is connected already", its.node);
    WJBuf o = {0};
    rp_state_json(&v->st, &o); vu_f(&o, ",\"alive_ms\":%u}", v->o.alive_ms);
    rc = rp_send(l, RP_HELLO, &m.pos, 0, 0, o.p, o.n, NULL, 0, err, errlen);
    free(o.p);
    memset(&s, 0, sizeof s); s.fd = s.walfd = -1;
    uint64_t told = rp_now(), silent = 5ull * v->o.alive_ms;
    if (silent < 5000) silent = 5000;
    if (!rc) rc = 1;
    while (rc > 0) {
        if (__atomic_load_n(&v->closing, __ATOMIC_RELAXED)) { rc = 0; break; }
        if (v->st.role != RP_PRIMARY) { rc = vu_fail(err, errlen, VU_E_FENCED, "%s: this is not the primary any more", v->file); break; }
        VCOL_LOCK(&v->mu, "replication"); uint64_t seen = v->commits; VCOL_UNLOCK(&v->mu);
        rc = rp_turn(v, p, l, &s, &have, &first, comp, head, err, errlen);
        if (rc != 2) { told = rp_now(); continue; }
        if (rp_now() - told >= v->o.alive_ms) {
            if (!(rc = rp_send(l, RP_ALIVE, &have.pos, 0, 0, NULL, 0, NULL, 0, err, errlen))) rc = rp_answer(v, p, l, RP_ALIVE, NULL, silent, err, errlen);
            told = rp_now();
            continue;
        }
        while (!rp_changed(v->file, &s) && rp_now() - told < v->o.alive_ms) {
            VCOL_LOCK(&v->mu, "replication");
            if (v->commits == seen && !v->closing) rp_nap(v, 100);   /* commits of other processes wake nobody */
            int go = v->commits != seen || v->closing;
            VCOL_UNLOCK(&v->mu);
            if (go) break;
        }
    }
    rp_seen_free(&s);
    VCOL_LOCK(&v->mu, "replication");
    p->live = 0; if (rc < 0) p->errors++;
    pthread_cond_broadcast(&v->news);
    VCOL_UNLOCK(&v->mu);
    return rc;
}

/* ================================================================ 5. the replica */

typedef struct {
    const char *file;
    RpState st, up;                                                  /* up: what the primary said of itself */
    RpSeen s;
    int what, locked, fd, aside, left;                               /* what: the step that is under way, 0: none. aside: this file is kept. left: old bytes are still to be overwritten */
    uint64_t at, base; W5Lock l; VuStage g; Sha sha;
    VrSpan *old, *dead, *sure; uint32_t nold, ndead, nsure; int noted;      /* sure: ranges of the list in the file that are wiped to their end. noted: there is a .repl.dead */
    /*                        old: the segments in use before this step, and what was dead then and not wiped yet. dead: those that no state names any more */
} RpFollow;

static int rp_lock(RpFollow *f, char *err, size_t errlen) {
    int rc = vt_take_lock(f->file, &f->l, err, errlen);
    if (rc) return rc;
    f->locked = 1;
    return VU_OK;
}
static void rp_unlock(RpFollow *f) { if (f->locked) w5box_unlock(&f->l); f->locked = 0; }
static int rp_new_file(const char *path, const void *p, uint64_t n, char *err, size_t errlen) {      /* whole and on the disk */
    int fd = v9_open(path, (O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC) | O_BINARY, 0644), rc = VU_OK;
    if (fd < 0 || wall(fd, p, n, 0) || v9_fsync(fd)) rc = VU_SYS(path);
    if (fd >= 0) v9_close_fd(fd);
    if (!rc) { char *d = vu_dir_of(path); v9_fsync_dir(d); free(d); }
    return rc;
}
static int rp_wal_ok(const uint8_t *h, const uint8_t id[16], uint64_t salt) { return !memcmp(h, "VWL5", 4) && box_g32(h + 4) == 1 && box_crc(h, 60) == box_g32(h + 60) && !memcmp(h + 8, id, 16) && box_g64(h + 24) == salt; }
static int rp_wal_name(const char *file, int has, char *err, size_t errlen) {      /* .wal.new gets its name, or there is no WAL any more */
    char *a = vu_join(file, ".wal.new"), *b = vu_join(file, ".wal");
    int rc = VU_OK;
    if (has ? v9_rename_replace(a, b) : v9_unlink(b) && errno != ENOENT) rc = VU_SYS(b);
    free(a); free(b);
    return rc;
}
/* The primary forgets a dead range once it has overwritten it, so a replica that skips some states would never hear of it and keep what was deleted.
 * It therefore finds out by itself: what was in use before a step and is not after it. Bytes never move within a file, so the offset is enough */
static int rp_live(const char *file, int gone, VrSpan **out, uint32_t *n, char *err, size_t errlen) {      /* gone: also the dead ranges that still have their bytes */
    const VSnap *was = vt_snap;
    vt_snap = NULL;
    VReg *r = vr_load(file, 0, err, errlen);
    vt_snap = was;
    free(*out); *out = NULL; *n = 0;
    if (!r) return VU_E_CORRUPT;
    int rc = vr_all(r, 1, err, errlen);
    for (uint32_t k = 0; k < r->ndb && !rc; k++) for (uint32_t q = 0; q < r->db[k].nt; q++) {
        const VrTab *t = &r->db[k].t[q];
        *out = (VrSpan *)conv_xrealloc(*out, ((size_t)*n + t->nseg + 1) * sizeof **out);
        for (uint32_t z = 0; z < t->nseg; z++) if (!t->seg[z].reserved) (*out)[(*n)++] = (VrSpan){.off = t->seg[z].off, .len = t->seg[z].len};
    }
    if (gone && !rc) {
        *out = (VrSpan *)conv_xrealloc(*out, ((size_t)*n + r->ngone + 1) * sizeof **out);
        for (uint32_t k = 0; k < r->ngone; k++) if (!vt_wiped(r->fd, &r->gone[k])) (*out)[(*n)++] = r->gone[k];
    }
    vr_free(r);
    return rc;
}
static int rp_by_off(const void *a, const void *b) { uint64_t x = ((const VrSpan *)a)->off, y = ((const VrSpan *)b)->off; return x < y ? -1 : x > y; }
static int rp_dead(RpFollow *f, char *err, size_t errlen) {          /* after a step */
    VrSpan *now = NULL;
    uint32_t n = 0;
    int rc = rp_live(f->file, 0, &now, &n, err, errlen);
    if (!rc) {
        if (n) qsort(now, n, sizeof *now, rp_by_off);
        f->dead = (VrSpan *)conv_xrealloc(f->dead, ((size_t)f->ndead + f->nold + 1) * sizeof *f->dead);
        for (uint32_t k = 0; k < f->nold; k++) if (!n || !bsearch(&f->old[k], now, n, sizeof *now, rp_by_off)) f->dead[f->ndead++] = f->old[k];
    }
    free(now); free(f->old); f->old = NULL; f->nold = 0;
    return rc;
}
/* path.repl.dead: ranges that may be dead and are not wiped yet, for the next one who follows with this file: the primary may have dropped them from its list by then.
 * Two trailers (the state now, and the one that is about to be written: the same when there is none), the ranges, a checksum. Good only for a file with one of the two */
static void rp_note(RpFollow *f, const uint8_t *next) {
    uint64_t k = (uint64_t)f->ndead + (next ? f->nold : 0), n = 144 + 16 * k + 4;
    char *p = vu_join(f->file, ".repl.dead"), e[200];
    if (!k) { if (f->noted) v9_unlink(p); f->noted = 0; free(p); return; }
    uint8_t *b = (uint8_t *)conv_xrealloc(NULL, (size_t)n), *q = b + 144;
    memcpy(b, f->s.trailer, 72); memcpy(b + 72, next ? next : f->s.trailer, 72);
    for (uint64_t z = 0; z < k; z++, q += 16) { const VrSpan *g = z < f->ndead ? &f->dead[z] : &f->old[z - f->ndead]; memcpy(q, &g->off, 8); memcpy(q + 8, &g->len, 8); }
    uint32_t c = box_crc(b, n - 4); memcpy(q, &c, 4);
    vu_put_file(p, b, n, VU_REPLACE, 1, e, sizeof e);
    f->noted = 1;
    free(b); free(p);
}
static void rp_noted(RpFollow *f) {                                  /* reads it; f->s is the state of the file */
    char *p = vu_join(f->file, ".repl.dead"), e[200];
    uint8_t *b = NULL; uint64_t n = 0;
    if (rp_there(p)) {
        f->noted = 1;
        if (!vu_get_file(p, 1u << 30, &b, &n, e, sizeof e) && n >= 148 && (n - 148) % 16 == 0 && box_crc(b, n - 4) == box_g32(b + n - 4) && (!memcmp(b, f->s.trailer, 72) || !memcmp(b + 72, f->s.trailer, 72))) {
            f->nold = 0;
            f->old = (VrSpan *)conv_xrealloc(f->old, (size_t)((n - 148) / 16 + 1) * sizeof *f->old);
            for (const uint8_t *q = b + 144; q < b + n - 4; q += 16) { VrSpan g = {.off = box_g64(q), .len = box_g64(q + 8)}; if (g.len && g.len <= f->s.end && g.off <= f->s.end - g.len) f->old[f->nold++] = g; }
            if (rp_dead(f, e, sizeof e)) f->ndead = 0;
        }
        free(b);
    }
    f->left = 1;                                                     /* what the file itself lists is looked at too */
    free(p);
}
/* the bytes from which on a range that begins with zeros is not wiped: the primary joins neighbours, and here the first of them may be wiped already */
static uint64_t rp_wiped_to(int fd, const VrSpan *g) {
    static const uint8_t zero[1 << 12];
    uint8_t b[1 << 12];
    for (uint64_t at = 0; at < g->len;) { uint64_t k = g->len - at < sizeof b ? g->len - at : sizeof b; if (fec_read_all(fd, b, k, g->off + at) || memcmp(b, zero, (size_t)k)) return at; at += k; }
    return g->len;
}
/* what is dead on the primary is overwritten here too, as soon as nobody reads it; with the writers' lock */
static void rp_erase(RpFollow *f, int old_wal) {
    char e[200];
    VTx x;
    memset(&x, 0, sizeof x);
    const VSnap *was = vt_snap;
    vt_snap = NULL;
    x.file = (char *)(uintptr_t)f->file;
    x.r = vr_load(f->file, 1, e, sizeof e);
    vt_snap = was;
    f->left = 1;
    if (!x.r) return;
    /* one by one and not with vr_gone: that joins neighbours, and of a joined range only the first bytes tell whether it is done */
    x.r->gone = (VrSpan *)conv_xrealloc(x.r->gone, ((size_t)x.r->ngone + f->ndead + 1) * sizeof *x.r->gone);
    uint32_t listed = x.r->ngone;
    for (uint32_t k = 0; k < f->ndead; k++) x.r->gone[x.r->ngone++] = f->dead[k];
    for (uint32_t k = 0; k < listed; k++) {
        VrSpan g = x.r->gone[k];
        int sure = !vt_wiped(x.r->fd, &g);                           /* then all of it is overwritten below */
        for (uint32_t z = 0; z < f->nsure && !sure; z++) sure = f->sure[z].off == g.off && f->sure[z].len == g.len;
        uint64_t to = sure ? g.len : rp_wiped_to(x.r->fd, &g);
        if (to == g.len) continue;
        x.r->gone = (VrSpan *)conv_xrealloc(x.r->gone, ((size_t)x.r->ngone + 1) * sizeof *x.r->gone);
        uint8_t b;                                                   /* from the first byte that is not zero, so that vt_erase takes it */
        while (to < g.len && !fec_read_all(x.r->fd, &b, 1, g.off + to) && !b) to++;
        if (to < g.len) x.r->gone[x.r->ngone++] = (VrSpan){.off = g.off + to, .len = g.len - to};
    }
    vt_erase(&x, old_wal);
    f->left = x.left;
    if (!f->left) {
        f->ndead = 0;
        f->sure = (VrSpan *)conv_xrealloc(f->sure, ((size_t)listed + 1) * sizeof *f->sure);
        memcpy(f->sure, x.r->gone, (size_t)listed * sizeof *f->sure); f->nsure = listed;
    }
    rp_note(f, NULL);
    vr_free(x.r);
}
/* the file is where the primary said: its term and history hold for this file as well */
static int rp_adopt(RpFollow *f, const VrepPos *at, char *err, size_t errlen) {
    VrepPos mine = rp_pos(&f->s, at->term);
    if (at->term != f->up.term || rp_cmp(&mine, at) || f->st.term == at->term) return VU_OK;
    f->st.term = f->up.term; f->st.nhist = f->up.nhist;
    memcpy(f->st.hist, f->up.hist, sizeof f->st.hist);
    return rp_state_put(f->file, &f->st, err, errlen);
}
static int rp_arrived(RpFollow *f, const RpMsg *m, char *err, size_t errlen) {
    int rc = rp_look(f->file, &f->s, NULL, err, errlen);
    if (rc) return rc;
    VrepPos mine = rp_pos(&f->s, m->pos.term);
    if (rp_cmp(&mine, &m->pos)) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: what was received does not make the state that the primary named", f->file);
    return rp_adopt(f, &m->pos, err, errlen);
}

static int rp_take_wal(RpFollow *f, const RpMsg *m, char *err, size_t errlen) {
    int rc = VU_OK;
    if (m->flags & RP_FIRST) {
        if (f->s.walfd < 0 || m->off != f->s.wal_end || m->pos.generation != f->s.gen) return vu_fail(err, errlen, VU_E_CORRUPT, "a piece of a write-ahead log that does not follow on this one");
        if ((rc = rp_lock(f, err, errlen))) return rc;
        if (v9_ftruncate(f->s.walfd, f->s.wal_end)) return VU_SYS(f->file);      /* what an earlier try left */
        f->base = f->at = m->off;
    }
    if (m->off != f->at) return vu_fail(err, errlen, VU_E_CORRUPT, "a piece is missing");
    if (wall(f->s.walfd, m->p, m->n, f->at)) return VU_SYS(f->file);
    f->at += m->n;
    if (!(m->flags & RP_LAST)) return VU_OK;
    if (v9_fsync(f->s.walfd)) return VU_SYS(f->file);
    rc = rp_arrived(f, m, err, errlen);
    if (!rc && f->s.wal_end != f->at) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: the write-ahead log that was received is damaged", f->file);
    if (!rc) { f->what = 0; rp_unlock(f); }
    return rc;
}
static int rp_take_file(RpFollow *f, const RpMsg *m, char *err, size_t errlen) {
    const uint8_t *p = m->p, *wh = NULL;
    uint64_t n = m->n;
    int rc = VU_OK;
    if (m->flags & RP_FIRST) {
        if (f->s.fd < 0 || m->off != f->s.end || m->pos.generation <= f->s.gen) return vu_fail(err, errlen, VU_E_CORRUPT, "bytes that do not follow on this file");
        if ((rc = rp_lock(f, err, errlen)) || (rc = rp_live(f->file, 1, &f->old, &f->nold, err, errlen))) return rc;
        V9Stat st;
        if (v9_fstat(f->s.fd, &st) || ((uint64_t)st.st_size > f->s.end && v9_ftruncate(f->s.fd, f->s.end)) || vr_note_put(f->file, f->s.end, f->s.gen)) return VU_SYS(f->file);
        f->base = f->at = f->s.end;
    }
    if (m->off != f->at) return vu_fail(err, errlen, VU_E_CORRUPT, "a piece is missing");
    if (!(m->flags & RP_LAST)) { if (wall(f->s.fd, p, n, f->at)) return VU_SYS(f->file); f->at += n; return VU_OK; }
    if (m->flags & RP_NEWWAL) { if (n < VWL_HEAD) return vu_fail(err, errlen, VU_E_CORRUPT, "the last piece is too short"); wh = p; p += VWL_HEAD; n -= VWL_HEAD; }
    if (n < 72) return vu_fail(err, errlen, VU_E_CORRUPT, "the last piece is too short");
    /* as in vr_write: all that the trailer names is on the disk before the trailer is */
    uint64_t end = f->at + n, salt = 0;
    const uint8_t *t = p + n - 72;
    uint8_t sha[32], id[16];
    if (!rp_trailer_ok(t, end) || box_g64(t + 16) != m->pos.generation) return vu_fail(err, errlen, VU_E_CORRUPT, "the trailer that was received is wrong");
    if (wall(f->s.fd, p, n - 72, f->at) || v9_fsync(f->s.fd)) return VU_SYS(f->file);
    if (rp_root(f->s.fd, t, sha, id, &salt) || memcmp(id, f->s.id, 16) || (salt != 0) != (wh != NULL) || (wh && !rp_wal_ok(wh, id, salt))) return vu_fail(err, errlen, VU_E_CORRUPT, "the root or the write-ahead log that was received is wrong");
    if (wh) {
        char *w = vu_join(f->file, ".wal.new");
        rc = rp_new_file(w, wh, VWL_HEAD, err, errlen);
        free(w);
        if (rc) return rc;
    }
    rp_note(f, t);
    int bad = wall(f->s.fd, t, 72, end - 72) || v9_fsync(f->s.fd) ? errno : 0;
    if (bad) return vu_sys(err, errlen, bad, f->file);
    f->base = f->at = end;                                           /* it is the state now: a failure after this takes nothing back */
    int old = f->s.walfd;
    f->s.walfd = -1;
    rc = rp_wal_name(f->file, wh != NULL, err, errlen);
    rp_seen_free(&f->s);
    if (!rc) rc = rp_arrived(f, m, err, errlen);
    if (!rc) rc = rp_dead(f, err, errlen);
    if (!rc) rp_erase(f, old);
    if (old >= 0) v9_close_fd(old);
    if (!rc) { f->what = 0; rp_unlock(f); }
    return rc;
}
/* the file that is there, and its WAL, under another name. For people to look at: nothing removes or merges it */
static int rp_set_aside(RpFollow *f, char *err, size_t errlen) {
    char t[64];
    snprintf(t, sizeof t, ".diverged-%lld", (long long)vu_now_ms());
    char *to = vu_join(f->file, t), *tw = vu_join(to, ".wal"), *w = vu_join(f->file, f->s.wal_new ? ".wal.new" : ".wal");
    int rc = VU_OK;
    if (rp_there(w) && v9_link(w, tw)) rc = vu_copy_as(w, tw, VU_CREATE, 1, err, errlen);      /* first: its last commits are in there. The old name is overwritten later */
    if (!rc && v9_rename_replace(f->file, to)) rc = VU_SYS(to);
    if (!rc) { char *d = vu_dir_of(to); v9_fsync_dir(d); free(d); }
    free(to); free(tw); free(w);
    return rc;
}
static void rp_copy_drop(RpFollow *f) {                              /* the stage, and what checking it left beside it */
    if (f->fd >= 0) { uint8_t t[32]; v9_close_fd(f->fd); f->fd = -1; sha_final(&f->sha, t); }
    if (!f->g.tmp) return;
    static const char *const more[] = {".wal", ".readers", ".readers.next", ".lock"};
    for (int k = 0; k < 4; k++) { char *x = vu_join(f->g.tmp, more[k]); v9_unlink(x); free(x); }
    vu_stage_abort(&f->g);
}
static int rp_take_copy(RpFollow *f, const RpMsg *m, char *err, size_t errlen) {
    const uint8_t *p = m->p, *wh = NULL, *want = NULL;
    uint64_t n = m->n, rows;
    uint32_t segs;
    int rc = VU_OK;
    if (m->flags & RP_FIRST) {
        if (m->off) return vu_fail(err, errlen, VU_E_CORRUPT, "a copy that does not begin at the start");
        if ((rc = vu_stage_open(f->file, &f->g, err, errlen))) return rc;
        f->fd = v9_open(f->g.tmp, (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0644);
        if (f->fd < 0) return VU_SYS(f->g.tmp);
        sha_init_big(&f->sha);
        f->at = 0;
        if (m->flags & RP_ASIDE) f->aside = 1;
    }
    if (f->fd < 0 || m->off != f->at) return vu_fail(err, errlen, VU_E_CORRUPT, "a piece is missing");
    if (m->flags & RP_LAST) {
        uint64_t x = 32 + (m->flags & RP_NEWWAL ? VWL_HEAD : 0);
        if (n < x + 72) return vu_fail(err, errlen, VU_E_CORRUPT, "the last piece is too short");
        want = p; if (m->flags & RP_NEWWAL) wh = p + 32;
        p += x; n -= x;
    }
    if (wall(f->fd, p, n, f->at)) return VU_SYS(f->g.tmp);
    sha_update(&f->sha, p, n);
    f->at += n;
    if (!(m->flags & RP_LAST)) return VU_OK;

    uint8_t got[32];
    int bad = v9_fsync(f->fd) ? errno : 0;
    v9_close_fd(f->fd); f->fd = -1;
    sha_final(&f->sha, got);
    if (bad) return vu_sys(err, errlen, bad, f->g.tmp);
    if (memcmp(got, want, 32)) return vu_fail(err, errlen, VU_E_CORRUPT, "the copy is damaged");
    if (wh) { char *w = vu_join(f->g.tmp, ".wal"); rc = rp_new_file(w, wh, VWL_HEAD, err, errlen); free(w); if (rc) return rc; }
    if (vr_verify(f->g.tmp, NULL, &segs, &rows, err, errlen)) return VU_E_CORRUPT;      /* every list and every value, before anybody sees it */
    int there = rp_there(f->file);
    if (there && (rc = rp_lock(f, err, errlen))) return rc;
    if (there && f->aside && (rc = rp_set_aside(f, err, errlen))) return rc;
    if (wh) { char *w = vu_join(f->file, ".wal.new"); rc = rp_new_file(w, wh, VWL_HEAD, err, errlen); free(w); if (rc) return rc; }
    rp_seen_free(&f->s);                                             /* Windows replaces no file that is open here */
    f->ndead = f->nsure = 0; rp_note(f, NULL);                         /* they are in the file that goes now */
    if (rename_held(f->g.tmp, f->file)) return VU_SYS(f->file);
    { char *d = vu_dir_of(f->file); v9_fsync_dir(d); free(d); }
    f->aside = 0; f->left = 1;                                       /* the copy has the dead ranges that the primary could not wipe yet */
    rc = rp_wal_name(f->file, wh != NULL, err, errlen);
    rp_copy_drop(f);
    if (!rc) rc = rp_arrived(f, m, err, errlen);
    if (!rc) { f->what = 0; rp_unlock(f); }
    return rc;
}
/* the first bytes as the primary has them */
static int rp_take_prefix(RpFollow *f, const RpMsg *m, char *err, size_t errlen) {
    uint8_t h[HDR_READ] = {0}, now[HDR_READ], sum[32];
    if (f->what || m->n < VCOL_HDR_PREFIX_LEN || m->n > VCOL_HDR_BLOCK) return vu_fail(err, errlen, VU_E_CORRUPT, "the first bytes of a file came at the wrong moment, or are too few or too many");
    memcpy(h, m->p, (size_t)m->n);
    if (!vcol_hdr_prefix_ok(h) || vcol_hdr_at(h) != m->n || !(h[VCOL_OFF_FLAGS] & VCOL_F_DB) || hdr_enc(h) || !hdr_grows(h) || hdr_size_wrong(h, 0)) return vu_fail(err, errlen, VU_E_CORRUPT, "the first bytes that were received are not those of a database file");
    hdr_digest(h, m->n, sum);
    if (memcmp(sum, h + VCOL_OFF_HDR_SHA, 32)) return vu_fail(err, errlen, VU_E_CORRUPT, "the first bytes that were received are damaged");
    if (f->s.fd < 0) return VU_OK;                                   /* a copy comes, and has them */
    if (hdr_get(f->s.fd, now) <= 0 || vcol_hdr_more(now) != vcol_hdr_more(h)) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: its first bytes have another length than those of the primary", f->file);
    if (!memcmp(now, h, (size_t)m->n)) return VU_OK;
    int rc = rp_lock(f, err, errlen);
    if (rc) return rc;
    if (hdr_wr(f->s.fd, h, m->n, 0) || v9_fsync(f->s.fd)) rc = VU_SYS(f->file);
    rp_unlock(f);
    return rc;
}
static void rp_give_up(RpFollow *f) {                                /* back to the last whole state */
    if (f->locked && f->what == RP_FILE && f->s.fd >= 0 && !v9_ftruncate(f->s.fd, f->base)) v9_fsync(f->s.fd);
    if (f->locked && f->what == RP_WAL && f->s.walfd >= 0 && !v9_ftruncate(f->s.walfd, f->base)) v9_fsync(f->s.walfd);
    rp_copy_drop(f);
    rp_unlock(f);
    f->what = 0;
}
static int rp_take(RpFollow *f, const RpMsg *m, char *err, size_t errlen) {
    if (m->kind != RP_WAL && m->kind != RP_FILE && m->kind != RP_COPY) return vu_fail(err, errlen, VU_E_CORRUPT, "a message of a kind that is not known (%d)", m->kind);
    if (m->pos.term != f->up.term) return vu_fail(err, errlen, VU_E_FENCED, "the primary changed its term on the way");
    if (m->flags & RP_FIRST ? f->what != 0 : f->what != m->kind) return vu_fail(err, errlen, VU_E_CORRUPT, "the pieces are not in order");
    f->what = m->kind;
    return m->kind == RP_WAL ? rp_take_wal(f, m, err, errlen) : m->kind == RP_FILE ? rp_take_file(f, m, err, errlen) : rp_take_copy(f, m, err, errlen);
}
static int rp_follow(RpFollow *f, RpLink *l, char *err, size_t errlen) {
    char e[400], h[2 * 72 + 1];
    uint32_t alive = 0;
    RpMsg m;
    int rc, had = rp_there(f->file);
    if (had && (rc = rp_look(f->file, &f->s, NULL, e, sizeof e))) {
        if (rc != VU_E_CORRUPT && rc != VU_E_UNSUPPORTED) return vu_fail(err, errlen, rc, "%s", e);
        rp_seen_free(&f->s);                                         /* unreadable: a copy comes, and this one is kept */
        f->aside = 1;
    }
    if (f->s.fd >= 0 && (v9_fsync(f->s.fd) || (f->s.walfd >= 0 && v9_fsync(f->s.walfd)))) return VU_SYS(f->file);      /* what is reported here counts as safe over there */
    if (f->s.fd >= 0) rp_noted(f);
    VrepPos mine = rp_pos(&f->s, f->st.term);
    WJBuf o = {0};
    rp_state_json(&f->st, &o);
    if (f->s.fd >= 0) {
        vu_s(&o, ",\"file\":{\"id\":\""); hex(f->s.id, 16, h); vu_s(&o, h);
        vu_s(&o, "\",\"trailer\":\""); hex(f->s.trailer, 72, h); vu_s(&o, h);
        vu_s(&o, "\",\"root\":\""); hex(f->s.root, 32, h); vu_s(&o, h);
        vu_f(&o, "\",\"end\":%llu,\"wal_end\":%llu,\"wal_crc\":%u}", VU_U(f->s.end), VU_U(f->s.wal_end), f->s.wal_crc);
    }
    vu_s(&o, ",\"pages\":1,\"files\":1}");
    rc = rp_send(l, RP_HELLO, &mine, 0, 0, o.p, o.n, NULL, 0, err, errlen);
    free(o.p);
    if (rc || (rc = rp_recv(l, &m, RP_HELLO_MS, err, errlen)) <= 0) return rc;
    if (m.kind != RP_HELLO || rp_parse(m.p, m.n, &f->up, NULL, &alive) || !f->up.group[0]) return vu_fail(err, errlen, VU_E_CORRUPT, "this is not the hello of a primary");
    if (f->up.role != RP_PRIMARY) return vu_fail(err, errlen, VU_E_PERM, "%s is not a primary", f->up.node);
    if (f->st.group[0] && strcmp(f->st.group, f->up.group)) return vu_fail(err, errlen, VU_E_PERM, "%s belongs to another group than %s", f->file, f->up.node);
    if (f->up.term < f->st.term) return vu_fail(err, errlen, VU_E_FENCED, "%s is a primary of an earlier term (%llu, this file has %llu)", f->up.node, VU_U(f->up.term), VU_U(f->st.term));
    if (f->st.role == RP_PRIMARY && f->up.term == f->st.term) return vu_fail(err, errlen, VU_E_CONFLICT, "%s and this file are both the primary of term %llu", f->up.node, VU_U(f->st.term));
    if (f->st.role != RP_REPLICA || !f->st.group[0]) {               /* from here on it takes no changes from anybody else. The term stays its own until the file is that of the primary */
        f->st.role = RP_REPLICA; f->st.confirm = 0;
        memcpy(f->st.group, f->up.group, sizeof f->st.group);
        if ((rc = rp_state_put(f->file, &f->st, err, errlen))) return rc;
    }
    uint64_t silent = 5ull * alive;
    if (silent < 5000) silent = 5000;
    while ((rc = rp_recv(l, &m, silent, err, errlen)) > 0) {
        int kind = RP_ALIVE;
        if (m.kind == RP_ALIVE) {
            rc = rp_adopt(f, &m.pos, err, errlen);
            if (!rc && f->left && !rp_lock(f, e, sizeof e)) { rp_erase(f, -1); rp_unlock(f); }
        } else if (m.kind == RP_PREFIX) {
            rc = rp_take_prefix(f, &m, err, errlen);
        } else if (m.kind == RP_COMPANION || m.kind == RP_PROGRAMS || m.kind == RP_PAGES || m.kind == RP_FILES) {
            char *c = m.kind == RP_PROGRAMS ? qv_path(f->file) : m.kind == RP_PAGES || m.kind == RP_FILES ? dv_side(f->file, m.kind == RP_FILES ? 3 : 0) : vu_join(f->file, ".db");
            if (m.flags & RP_LAST) rc = vu_put_file(c, m.p, m.n, VU_REPLACE, 0, err, errlen);
            else rc = v9_unlink(c) && errno != ENOENT ? VU_SYS(c) : VU_OK;
            free(c);
        } else { rc = rp_take(f, &m, err, errlen); if (m.flags & RP_LAST) kind = RP_DONE; }
        if (rc) return rc;
        mine = kind == RP_DONE ? m.pos : rp_pos(&f->s, f->st.term);
        if ((rc = rp_send(l, kind, &mine, 0, 0, NULL, 0, NULL, 0, err, errlen))) return rc;
    }
    return rc;
}

/* ================================================================ 6. functions */

int vrep_init(const char *path, const char *node, char *err, size_t errlen) {
    VU_ERR;
    RpState s;
    uint8_t r[16];
    int own, rc;
    if (!path || !rp_node_ok(node)) return vu_fail(err, errlen, VU_E_ARG, "a node needs a name of 1 to 63 letters, digits, _ and -");
    if (!vdb_is(path)) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: only database files can be replicated (vdb_init makes one)", path);
    if ((rc = rp_own(path, &own, err, errlen))) return rc;
    rc = rp_state_get(path, &s, err, errlen);
    if (!rc) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it belongs to a group already, as %s", path, rp_roles[s.role]);
    else if (rc == VU_E_NOTFOUND) {
        memset(&s, 0, sizeof s);
        if (v9_random_bytes(r, 16)) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes");
        else { hex(r, 16, s.group); memcpy(s.node, node, strlen(node) + 1); s.role = RP_PRIMARY; s.term = 1; rc = rp_state_put(path, &s, err, errlen); }
    }
    rp_disown(own);
    return rc;
}
int vrep_open(const char *path, const VrepOpt *o, Vrep **out, char *err, size_t errlen) {
    VU_ERR;
    if (!path || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    *out = NULL;
    VrepOpt q;
    memset(&q, 0, sizeof q);
    if (o) { if (o->size < 4 || o->size > 4096) return vu_fail(err, errlen, VU_E_ARG, "size must be that of the struct"); memcpy(&q, o, o->size < sizeof q ? o->size : sizeof q); }
    if (q.confirm > 1000) return vu_fail(err, errlen, VU_E_ARG, "confirm by more than 1000 replicas");
    if (!q.confirm_ms) q.confirm_ms = 3000;
    if (!q.alive_ms) q.alive_ms = 1000;
    if (q.alive_ms > 3600000) q.alive_ms = 3600000;
    Vrep *v = (Vrep *)edit_xcalloc(sizeof *v);
    v->o = q; v->own = -1; v->opened = rp_now();
    v->file = vu_dup(path, strlen(path));
    v->real = (char *)edit_xmalloc(PATH_MAX + 1);
    int rc = v9_realpath(path, v->real) ? rp_own(path, &v->own, err, errlen) : VU_SYS(path);
    if (!rc) rc = rp_state_get(path, &v->st, err, errlen);
    if (!rc && v->st.role != RP_PRIMARY) rc = vu_fail(err, errlen, v->st.role == RP_FENCED ? VU_E_FENCED : VU_E_PERM, "%s: this file is not the primary of its group but %s", path, rp_roles[v->st.role]);
    if (!rc && v->st.confirm != q.confirm) { v->st.confirm = q.confirm; rc = rp_state_put(path, &v->st, err, errlen); }      /* other processes see it there */
    if (rc) { rp_disown(v->own); free(v->file); free(v->real); free(v); return rc; }
    pthread_mutex_init(&v->mu, NULL); pthread_cond_init(&v->news, NULL);
    VCOL_LOCK(&rp_mu, "replications");
    v->next = rp_all; rp_all = v;
    __atomic_add_fetch(&rp_open_count, 1, __ATOMIC_RELEASE);
    VCOL_UNLOCK(&rp_mu);
    *out = v;
    return VU_OK;
}
void vrep_close(Vrep *v) {
    if (!v) return;
    VCOL_LOCK(&rp_mu, "replications");
    Vrep **p = &rp_all;
    while (*p && *p != v) p = &(*p)->next;
    if (*p) { *p = v->next; __atomic_sub_fetch(&rp_open_count, 1, __ATOMIC_RELEASE); }
    VCOL_UNLOCK(&rp_mu);
    VCOL_LOCK(&v->mu, "replication");
    __atomic_store_n(&v->closing, 1, __ATOMIC_RELAXED);
    pthread_cond_broadcast(&v->news);
    while (v->users) rp_nap(v, 100);
    VCOL_UNLOCK(&v->mu);
    pthread_cond_destroy(&v->news); pthread_mutex_destroy(&v->mu);
    for (uint32_t k = 0; k < v->npeer; k++) free(v->peer[k]);
    rp_disown(v->own);
    free(v->peer); free(v->file); free(v->real); free(v);
}
static int rp_io_ok(const VrepIo *io, char *err, size_t errlen) {
    if (!io || !io->read || !io->write) return vu_fail(err, errlen, VU_E_ARG, "a stream needs read and write");
    return io->trusted ? VU_OK : vu_fail(err, errlen, VU_E_PERM, "this stream is not marked as trusted: a replica gets everything, so it must be encrypted and the other side known");
}
int vrep_serve(Vrep *v, const VrepIo *io, char *err, size_t errlen) {
    VU_ERR;
    RpLink l;
    memset(&l, 0, sizeof l);
    if (!v || !io) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    l.io = io; l.stop = &v->closing;
    int rc = rp_io_ok(io, err, errlen);
    if (!rc) {
        VCOL_LOCK(&v->mu, "replication");
        if (v->closing) rc = vu_fail(err, errlen, VU_E_BUSY, "%s: the replication is being closed", v->file); else v->users++;
        VCOL_UNLOCK(&v->mu);
        if (!rc) {
            rc = rp_serve(v, &l, err, errlen);
            if (rc < 0) rp_no(&l, rc, err);
            rp_let_go(v);
        }
    }
    rp_link_free(&l);
    return rc;
}
int vrep_follow(const char *path, const char *node, const VrepIo *io, const volatile int *stop, char *err, size_t errlen) {
    VU_ERR;
    RpLink l;
    RpFollow f;
    if (!path || !io) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    memset(&l, 0, sizeof l); memset(&f, 0, sizeof f);
    l.io = io; l.stop = stop;
    f.file = path; f.fd = f.s.fd = f.s.walfd = f.l.fd = f.l.mutex = -1;
    int own = -1, rc = rp_io_ok(io, err, errlen);
    if (!rc && !rp_node_ok(node)) rc = vu_fail(err, errlen, VU_E_ARG, "a node needs a name of 1 to 63 letters, digits, _ and -");
    if (!rc && vt_tx) rc = vu_fail(err, errlen, VU_E_ARG, "a change is open in this thread");
    if (!rc) rc = rp_own(path, &own, err, errlen);
    if (!rc) {
        rc = rp_state_get(path, &f.st, err, errlen);
        if (rc == VU_E_NOTFOUND) {
            memset(&f.st, 0, sizeof f.st);
            f.st.role = RP_REPLICA;
            rc = rp_there(path) ? vu_fail(err, errlen, VU_E_EXISTS, "%s: this file belongs to no group: it is not overwritten", path) : VU_OK;
        }
        if (!rc) memcpy(f.st.node, node, strlen(node) + 1);
    }
    if (!rc) {
        rc = rp_follow(&f, &l, err, errlen);
        rp_give_up(&f);
        rp_seen_free(&f.s);
        free(f.old); free(f.dead); free(f.sure);
        if (rc < 0) rp_no(&l, rc, err);
    }
    rp_disown(own);
    rp_link_free(&l);
    return rc;
}
int vrep_promote(const char *path, int force, char *err, size_t errlen) {
    VU_ERR;
    RpState st;
    RpSeen s;
    int own, rc;
    if (!path) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    if ((rc = rp_own(path, &own, err, errlen))) return rc;
    memset(&s, 0, sizeof s); s.fd = s.walfd = -1;
    rc = rp_state_get(path, &st, err, errlen);
    if (!rc && st.role == RP_PRIMARY) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it is the primary already", path);
    if (!rc && st.role == RP_FENCED && !force) rc = vu_fail(err, errlen, VU_E_FENCED, "%s: another primary has taken over from this one: its commits would be lost", path);
    if (!rc && !st.term) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: its first copy was never finished", path);
    if (!rc) rc = rp_look(path, &s, NULL, err, errlen);
    if (!rc) {
        if (st.nhist == RP_HIST) memmove(st.hist, st.hist + 1, (size_t)--st.nhist * sizeof *st.hist);
        VrepPos at = rp_pos(&s, ++st.term);
        st.hist[st.nhist++] = at;
        st.role = RP_PRIMARY; st.confirm = 0;
        rc = rp_state_put(path, &st, err, errlen);
    }
    if (!rc) {                                                       /* deleted values that a reader kept: from now on nobody else knows of them */
        RpFollow f;
        char e[200];
        memset(&f, 0, sizeof f);
        f.file = path; f.s = s; f.fd = f.l.fd = f.l.mutex = -1;
        rp_noted(&f);
        for (int k = 0; k < 20 && f.left; k++) { if (k) v9_sleep_ms(50); if (!rp_lock(&f, e, sizeof e)) { rp_erase(&f, -1); rp_unlock(&f); } }
        f.ndead = 0; rp_note(&f, NULL);
        free(f.old); free(f.dead); free(f.sure);
    }
    rp_seen_free(&s);
    rp_disown(own);
    return rc;
}
int vrep_leave(const char *path, char *err, size_t errlen) {
    VU_ERR;
    RpState st;
    int own, rc;
    if (!path || vt_tx) return vu_fail(err, errlen, VU_E_ARG, vt_tx ? "a change is open in this thread" : "invalid argument");
    if ((rc = rp_own(path, &own, err, errlen))) return rc;
    if (!(rc = rp_state_get(path, &st, err, errlen))) {
        char *p = vu_join(path, ".repl");
        if (v9_unlink(p)) rc = VU_SYS(p);
        free(p);
    }
    if (!rc) {                                                       /* a new id: nobody can take it for one of the group any more */
        W5Lock l;
        VTx *x;
        if (!(rc = vt_take_lock(path, &l, err, errlen))) {
            if (!(rc = vt_open(path, &l, 0, &x, err, errlen))) {
                if (v9_random_bytes(x->r->id, 16)) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes");
                else { x->touched = 1; rc = vt_publish_now(x, 1, err, errlen); }
            }
            w5box_unlock(&l);                                        /* closes x too */
        }
    }
    rp_disown(own);
    if (!rc) { char e[400]; if (id_new(path, e, sizeof e)) vt_code = 0; }      /* a uid of its own as well. Not every file has one, and a sealed one keeps it */
    return rc;
}

static int rp_where(const char *path, RpSeen *s, VrepPos *out, char *err, size_t errlen) {
    RpState st;
    int rc = rp_state_get(path, &st, err, errlen);
    if (rc == VU_E_NOTFOUND) { st.term = 0; rc = VU_OK; }
    if (!rc) rc = rp_look(path, s, NULL, err, errlen);
    if (!rc) *out = rp_pos(s, st.term);
    return rc;
}
int vrep_position(const char *path, VrepPos *out, char *err, size_t errlen) {
    VU_ERR;
    RpSeen s;
    memset(&s, 0, sizeof s); s.fd = s.walfd = -1;
    if (!path || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    int rc = rp_where(path, &s, out, err, errlen);
    rp_seen_free(&s);
    return rc;
}
int vrep_wait(const char *path, const VrepPos *to, uint32_t ms, char *err, size_t errlen) {
    VU_ERR;
    RpSeen s;
    VrepPos at;
    uint64_t end = rp_now() + ms;
    int rc;
    memset(&s, 0, sizeof s); s.fd = s.walfd = -1;
    if (!path || !to) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    if (!vu_exists(path)) {                                          /* a replica that is new belongs to its group before its copy has come */
        RpState st;
        while (!(rc = rp_state_get(path, &st, err, errlen)) && !vu_exists(path)) {
            if (rp_now() >= end) return vu_fail(err, errlen, VU_E_BUSY, "%s: the copy has not arrived here yet", path);
            v9_sleep_ms(5);
        }
        if (rc) return vu_fail(err, errlen, VU_E_NOTFOUND, "%s: there is no such file", path);
    }
    while (!(rc = rp_where(path, &s, &at, err, errlen)) && rp_cmp(&at, to) < 0) {
        if (rp_now() >= end) { rc = vu_fail(err, errlen, VU_E_BUSY, "%s: the commit has not arrived here yet", path); break; }
        v9_sleep_ms(5);
    }
    rp_seen_free(&s);
    return rc;
}
int vrep_status(const char *path, WJBuf *o, char *err, size_t errlen) {
    VU_ERR;
    RpState st;
    VrepPos at;
    if (!path || !o) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    int rc = rp_state_get(path, &st, err, errlen);
    if (!rc) rc = vrep_position(path, &at, err, errlen);
    if (rc) return rc;
    rp_state_json(&st, o);
    vu_f(o, ",\"generation\":%llu,\"transaction\":%llu", VU_U(at.generation), VU_U(at.transaction));
    Vrep *v = rp_find(path);
    if (v) {
        vu_s(o, ",\"replicas\":[");
        VCOL_LOCK(&v->mu, "replication");
        for (uint32_t k = 0; k < v->npeer; k++) {
            const RpPeer *p = v->peer[k];
            vu_s(o, k ? ",{\"node\":" : "{\"node\":"); vu_q(o, p->node);
            vu_f(o, ",\"live\":%s,\"term\":%llu,\"generation\":%llu,\"transaction\":%llu", p->live ? "true" : "false", VU_U(p->pos.term), VU_U(p->pos.generation), VU_U(p->pos.transaction));
            vu_f(o, ",\"behind_bytes\":%llu,\"silent_ms\":%llu,\"bytes_sent\":%llu", VU_U(p->behind), VU_U(rp_now() - p->heard), VU_U(p->sent));
            vu_f(o, ",\"copies\":%u,\"errors\":%u}", p->copies, p->errors);
        }
        VCOL_UNLOCK(&v->mu);
        vu_s(o, "]");
        rp_let_go(v);
    }
    vu_s(o, "}");
    return VU_OK;
}

/* ---- for db.c */
int vrep_may_write(const char *file, char *err, size_t errlen) {
    RpState st;
    char *p = vu_join(file, ".repl"), e[300];
    int there = rp_there(p);
    free(p);
    if (!there) return VU_OK;
    int rc = rp_state_get(file, &st, e, sizeof e);
    if (rc) return vu_fail(err, errlen, rc, "%s", e);
    if (st.role == RP_REPLICA) return vu_fail(err, errlen, VU_E_PERM, "%s: this file is a replica: changes go to the primary", file);
    if (st.role == RP_FENCED) return vu_fail(err, errlen, VU_E_FENCED, "%s: another primary has taken over from this one", file);
    Vrep *v = rp_find(file);
    if (!v) return st.confirm ? vu_fail(err, errlen, VU_E_PERM, "%s: commits have to be confirmed by replicas: only the program that replicates this file can write to it", file) : VU_OK;
    if (v->o.alone_ms) {
        uint32_t near = 0, need = v->o.confirm ? v->o.confirm : 1;
        uint64_t now = rp_now();
        VCOL_LOCK(&v->mu, "replication");
        for (uint32_t k = 0; k < v->npeer; k++) near += v->peer[k]->live && now - v->peer[k]->heard < v->o.alone_ms;
        VCOL_UNLOCK(&v->mu);
        if (near < need && now - v->opened >= v->o.alone_ms) rc = vu_fail(err, errlen, VU_E_BUSY, "%s: no word from the replicas for %u ms: no changes until they are back", file, v->o.alone_ms);
    }
    rp_let_go(v);
    return rc;
}
int vrep_committed(const char *file, uint64_t gen, uint64_t txn, char *err, size_t errlen) {
    Vrep *v = rp_find(file);
    if (!v) return VU_OK;
    int rc = VU_OK;
    uint64_t end = rp_now() + v->o.confirm_ms;
    VCOL_LOCK(&v->mu, "replication");
    VrepPos to = {v->st.term, gen, txn};
    v->commits++;
    pthread_cond_broadcast(&v->news);
    while (v->o.confirm) {
        uint32_t have = 0;
        for (uint32_t k = 0; k < v->npeer; k++) have += rp_cmp(&v->peer[k]->pos, &to) >= 0;      /* also one that has gone since: it has it on its disk */
        if (have >= v->o.confirm) break;
        uint64_t now = rp_now();
        if (now >= end || v->closing) {
            rc = vu_fail(err, errlen, VU_E_UNCONFIRMED, "%s: the commit is done here and stays, but only %u of %u replicas have confirmed it: do not repeat it", file, have, v->o.confirm);
            break;
        }
        rp_nap(v, end - now > 100 ? 100 : (uint32_t)(end - now));
    }
    VCOL_UNLOCK(&v->mu);
    rp_let_go(v);
    return rc;
}
#undef RP_PIECE
#undef RP_MOST
#undef RP_HEAD
#undef RP_HIST
#undef RP_HELLO_MS
#undef RP_STEP_MS
#endif
