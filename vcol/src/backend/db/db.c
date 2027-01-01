/* db.c: see db.h and SPEC section 20. vcol.c includes this file at its end; compiled by itself it is empty.
 *
 *   1 registry    trailer -> file root -> databases -> tables -> segments, read and written      4 rules       the vcol.db block, tests, keys, foreign keys
 *   2 change      one commit under way: what is staged, the WAL, publishing, dead bytes          5 functions   what db.h declares
 *   3 addresses   what vcol.c calls for a table instead of a file */
#ifndef VCOL_UTILS_INSIDE
typedef int vdb_part_of_vcol_c;
#else
#include "../utils/replication/replication.h"
#include "db.h"
#include "../utils/socks/socks.h"
#include <ctype.h>
#define ENTRY 48                                                     /* bytes of a segment entry, and of the footer of an image, as in vcol.c */
#define FOOT 72

/* ================================================================ 1. the registry */

#define VR_PAGE 64u                                                  /* entries of a page */
#define VR_DBE 64u                                                   /* bytes of an entry of a database page */
#define VR_TABE 96u                                                  /* .. of a table page */
#define VR_NONE 0xFFFFFFFFu
#define VR_JSON_MAX (1u << 20)
#define VWL_HEAD 64u
#define VWL_REC 32u
#define VWL_SEG 32u                                                  /* before the image of a segment record */
#define VWL_TAB 40u                                                  /* per changed table in a commit record */
#define VWL_MAX_BYTES ((uint64_t)sys_setting_num("database.checkpointMb", 4) << 20)                                   /* every commit reads the WAL first: with 16 MiB one of 2000 rows took nearly twice as long */
#define VWL_ONE_READ (16ull << 20)
#define VD_MEMORY ((uint64_t)sys_setting_num("database.memoryMb", 256) << 20)      /* of one command */
#define VWL_MAX_TXN ((uint64_t)sys_setting_num("database.checkpointCommits", 1000))
#define VWL_SMALL (1ull << 20)                                       /* larger changes go straight to the file */

typedef struct { uint64_t off; uint32_t n, crc; int dirty; } VrPage;
#define VT_PLACE 4096u                                               /* a wiped range of so many bytes is used again */
#define VR_SPANS 256                                                 /* dead ranges in a page */
typedef struct { uint64_t off, len; W5Page page; } VrSpan;
struct VRules;
typedef struct {
    uint8_t id[16]; uint32_t no, parent; uint64_t gen, rows, list_off; uint32_t nseg, ngroups, list_crc, head_crc; uint64_t head_off; uint32_t head_len, npages; uint64_t live, hash;      /* npages: of the segment list, 0: it is in one piece, as in file roots of version 1 */
    W5Seg *seg; uint8_t *head; char *name; uint32_t page; int segs_in, dirty, bumped, head_new, staged;      /* staged: segments of this change, for the WAL */
    struct VRules *rules;
    uint32_t in_file;                                                /* 1 + its number in a plain file with several tables (W5Seg.table), else 0 */
    W5Page *list; uint32_t nlist;                                    /* the pages of its segment list that stand in the file, by offset: their bounds are values too, so they are wiped like segments */
} VrTab;
typedef struct {
    uint8_t id[16]; uint32_t no, flags; uint64_t gen, root_off; uint32_t root_len, root_crc; uint64_t live, hash;
    uint32_t next_table, head_len, head_crc; uint64_t head_off; uint8_t *head; char *name;
    VrTab *t; uint32_t nt; VrPage *pg; uint32_t npg, page; int in, dirty, bumped, head_new;
} VrDb;
typedef struct VReg {
    int fd, walfd, rfd, plain, named; uint32_t next_tab; W5Seg *all; uint32_t nall;      /* named: a plain file with a table list, its next number, and the segments of all tables */
     uint64_t ino, end, gen;                           /* end: of the state shown here; what lies behind it is not finished */
    uint8_t id[16]; uint32_t ver, next_db, flags, head_len; uint8_t *head; uint64_t dead, salt;
    VrDb *db; uint32_t ndb; VrPage *pg; uint32_t npg;
    VrSpan *gone; uint32_t ngone;                                    /* dead segments that may still hold old values, by offset */
    uint64_t freed;                                                  /* bytes that became dead since the last commit */
    int wal_new;                                                     /* 1: the WAL is still called .wal.new */
    uint64_t wal_end, wal_txn, wal_first; uint32_t wal_crc;
    const VHead *own; int other;                                     /* for vr_build. own: what the file it makes is and may; other: it makes a database of its own, no partition file and no version */
} VReg;
/* one state to look at instead of the newest: that of the begin of a transaction */
typedef struct { const char *file; uint64_t ino, end, salt, wal_end; int wal; } VSnap;      /* wal: its WAL is still open as wal - 1, whoever has begun a new one since; 0: not */
static __thread const VSnap *vt_snap;
/* A transaction that creates or changes tables writes its states behind the end of the file as it goes. The note in path.lock keeps naming the state before (first), and
 * VT_TAIL bytes behind every such state see to it that the file does not end with a trailer: so nobody but the transaction sees them until the last one is published */
#define VT_TAIL 8u
typedef struct { VSnap at; uint64_t first; int wal, last, lost; } VLive;      /* at: its newest state, end 0: none yet. wal: that of the state before. last: publish for all. lost: the lock is gone */
static __thread VLive *vt_live;                                      /* the change that is opened next belongs to this one */
static __thread int vr_tail;                                         /* vr_write: such a state */
static __thread void (*vr_team)(uint64_t gen, uint64_t ino, uint32_t crc);      /* vr_write tells it of the commit just before it is one */
static int vt_old_state(void) { return vt_snap != NULL; }
static VReg *vr_plain_load(const char *file, const VSnap *sn, int rw, char *err, size_t errlen);
struct VTx;
static int pt_ready(struct VTx *x, char *err, size_t errlen);         /* db/plain.c: how a change of a plain file with several tables reaches it */
static void pt_cut(struct VTx *x);
static int pt_publish(struct VTx *x, char *err, size_t errlen);
static int pt_none(const char *path, W5Many *s, const W5In *in, uint32_t n, char *err, size_t errlen);
static uint64_t vd_at(const Vdb *d);
static int vd_anew(const Vdb *d, uint64_t *at, int rc);
int vhs_note(const char *path, uint32_t ops, char *err, size_t errlen);      /* utils/history */
/* who runs what, for the history: the outermost command counts. S: SQL, D: documents, K: keys */
#define HST_ENTER(d, t, k) const int hst_mine_ = !hst_cmd.kind; if (hst_mine_) { hst_cmd.by = (d); hst_cmd.text = (t); hst_cmd.kind = (k); }
#define HST_LEAVE() do { if (hst_mine_) memset(&hst_cmd, 0, sizeof hst_cmd); } while (0)
static __thread int vt_code;                                         /* the class of the last refusal: the functions of vcol.c say only -1 */
static __thread int vt_unnamed;                                      /* 1: a plain file without a table list gets one now */
static __thread const char *vt_mark;                                  /* db/code/text.c: goes into the head of the file with the next commit, as "ran" */
static __thread uint64_t vt_saved;                                   /* how often this thread has made something to stay: a command that has may not be run again */
static __thread int vt_gone;                                         /* 1: a read met another file than the one that it began with */
static __thread uint32_t vt_wait_ms;                                 /* 0: ten seconds */
static __thread int vt_no_companion;
static __thread int vr_moved;                                        /* the WAL the file names is not there: somebody may just have begun a new one */

static char *vt_file(const char *path) { return vu_dup(path, strcspn(path, "\x1f")); }
/* the parts of an address; free(*file). The names lie in it too */
static int vt_split(const char *path, char **file, const char **db, const char **tab) {
    char *f = v9_strdup(path), *a = strchr(f, VT_SEP), *b = a ? strchr(a + 1, VT_SEP) : NULL;
    *file = f;
    if (!b) { *db = *tab = ""; return -1; }
    *a = 0; *b = 0; *db = a + 1; *tab = b + 1;
    return 0;
}
char *vdb_address(const char *path, const char *database, const char *table) {
    if (!path || !table) return NULL;
    if (!database) database = "main";
    size_t a = strlen(path), b = strlen(database), c = strlen(table);
    char *p = (char *)edit_xmalloc(a + b + c + 3);
    memcpy(p, path, a); p[a] = VT_SEP; memcpy(p + a + 1, database, b); p[a + 1 + b] = VT_SEP; memcpy(p + a + b + 2, table, c + 1);
    return p;
}
W5Many *w5set_open_table(const char *path, const char *database, const char *table, int profile, char *err, size_t errlen) {
    char *a = vdb_address(path, database, table);
    W5Many *s = w5set_open(a, profile, err, errlen);
    free(a);
    return s;
}
static uint64_t vr_hash(const char *name) { uint8_t h[8]; w5_blake2b(h, 8, NULL, 0, (const uint8_t *)name, strlen(name)); return box_g64(h); }
static int vr_name_ok(const char *n, char *err, size_t errlen) {
    size_t l = n ? strlen(n) : 0;
    if (!l || l > 1000 || !wj_utf8((const uint8_t *)n, l)) return vu_fail(err, errlen, VU_E_ARG, "a name needs 1 to 1000 bytes of UTF-8");
    for (size_t k = 0; k < l; k++) if ((uint8_t)n[k] < 32 || n[k] == 127) return vu_fail(err, errlen, VU_E_ARG, "a name cannot hold control characters");
    return VU_OK;
}
static int vr_is_fd(int fd) {
    V9Stat st; uint8_t t[72];
    const uint64_t n = v9_fstat(fd, &st) ? 0 : w5_seal_start_fd(fd, (uint64_t)st.st_size);
    if (n < 72 || v9_pread(fd, t, 72, n - 72) != 72) return 0;
    return !memcmp(t, "VCLT", 4) && !memcmp(t + 64, "TRLCVCLV", 8) && box_g16(t + 4) == 5 && box_crc(t, 60) == box_g32(t + 60);
}

/* before the first byte is written behind the end, path.lock says where the end was: a writer that dies in between leaves a file that can be told from one that was cut short */
#define VR_NOTE 32
/* -> 1: read, 0: there is none, -1: not whole, somebody may just be writing it */
static int vr_note_get(const char *file, uint64_t *size, uint64_t *gen) {
#ifdef _WIN32
    Vck k; char no[300];
    const int have = vck_read(file, &k, no, sizeof no);
    if (have != VCK_GOOD) return have == VCK_NONE || have == VCK_BROKEN ? 0 : -1;
    const int db = k.was.db;
    *size = k.was.end; *gen = k.was.gen;
    vck_free(&k);
    return db;
#else
    char *lp = vu_join(file, ".lock");
    int fd = v9_open(lp, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    uint8_t b[VR_NOTE];
    free(lp);
    if (fd < 0) return 0;
    int all = v9_pread(fd, b, VR_NOTE, 0) == VR_NOTE, ok = !all || !memcmp(b, "VNP1", 4) ? 0 : !memcmp(b, "VNT5", 4) && box_crc(b, 24) == box_g32(b + 24) ? 1 : -1;
    v9_close_fd(fd);
    if (ok > 0) { *size = box_g64(b + 8); *gen = box_g64(b + 16); }
    return ok;
#endif
}
static int vr_note_put(const char *file, uint64_t size, uint64_t gen) {
#ifdef _WIN32                                                        /* the lock on that file is mandatory there: the checkpoint <file>.ckpt says it instead (utils/checkpoints) */
    char no[300];
    (void)size; (void)gen;                                           /* it reads them from the file, which ends there now */
    errno = 0;
    if (!vck_done(file, no, sizeof no) && !vck_begin(file, VCK_APPEND, NULL, NULL, 0, no, sizeof no)) return 0;      /* an older one was dealt with when the lock was taken */
    if (!errno) errno = EIO;
    return -1;
#else
    char *lp = vu_join(file, ".lock");
    int fd = v9_open(lp, (O_WRONLY | O_CREAT | O_CLOEXEC) | O_BINARY, 0644);
    free(lp);
    if (fd < 0) return -1;
    uint8_t b[VR_NOTE] = {0};
    memcpy(b, "VNT5", 4); memcpy(b + 8, &size, 8); memcpy(b + 16, &gen, 8);
    uint32_t c = box_crc(b, 24); memcpy(b + 24, &c, 4);
    int rc = wall(fd, b, VR_NOTE, 0) || v9_fsync(fd) ? -1 : 0;
    int e = errno; v9_close_fd(fd); errno = e;
    return rc;
#endif
}
static void vr_note_done(const char *file) {                         /* the commit is on the disk, or taken back. A note in the lock file may stay: it counts only while the file does not end as it should */
#ifdef _WIN32
    char no[300];
    vck_done(file, no, sizeof no);
#else
    (void)file;
#endif
}
static int vr_ends(const uint8_t t[72], uint64_t end) { return !memcmp(t, "VCLT", 4) && !memcmp(t + 64, "TRLCVCLV", 8) && box_g16(t + 4) == 5 && box_crc(t, 60) == box_g32(t + 60) && box_g64(t + 8) == end; }
/* A commit counts when its last flush is done. From before its last record is written until then the writer holds, in its handle of the file itself, the byte whose number is the new end (behind all data).
 * Who finds it held takes the state before, without waiting: if the flush fails, the file is cut back, and nobody may have seen or mapped what goes. A writer that dies lets go by itself: all that its
 * last record names was flushed before that one was written. how: 1 begins, -1 done. Systems without such locks go on as before */
static void vr_sure(int fd, uint64_t end, int how) { if (end < LINE_AT - 1) line_lock(fd, LINE_AT + end, 1, how); }
static int vr_unsure(int fd, uint64_t end) {
#if defined(_WIN32)
    if (end >= LINE_AT - 1) return 0;
    if (line_lock(fd, LINE_AT + end, 1, 0)) return lock_would();
    line_lock(fd, LINE_AT + end, 1, -1);
    return 0;
#elif defined(F_OFD_SETLK)
    struct flock f; memset(&f, 0, sizeof f);
    f.l_type = F_RDLCK; f.l_whence = SEEK_SET; f.l_start = (off_t)(LINE_AT + end); f.l_len = 1;
    return end < LINE_AT - 1 && !fcntl(fd, F_OFD_GETLK, &f) && f.l_type != F_UNLCK;
#else
    (void)fd; (void)end;
    return 0;
#endif
}
/* the end of the last finished state: that of the file, or where an unfinished commit began. 0: not a database file.
 * A writer does not wait for readers, so the size, the last bytes and the note can be of different moments: then all of it is read again. Only files with a note come that far */
static uint64_t vr_end(int fd, const char *file) {
    for (int k = 0; k < 20; k++) {
        V9Stat st;
        uint64_t size, gen; uint8_t t[72];
        if (v9_fstat(fd, &st)) return 0;
        uint64_t n = w5_seal_start_fd(fd, (uint64_t)st.st_size);
        const int whole = n >= 72 && v9_pread(fd, t, 72, n - 72) == 72 && vr_ends(t, n);
        if (whole && !vr_unsure(fd, n)) {
            V9Stat now;                                              /* let go because it was taken back? Then the file is shorter now */
            if (!v9_fstat(fd, &now) && now.st_size >= st.st_size) return n;
            continue;
        }
        int note = vr_note_get(file, &size, &gen);
        if (!note && !whole) {                                       /* none any more, perhaps: the change ended between the two looks, and its lock file is gone */
            V9Stat now;
            if (v9_fstat(fd, &now) || now.st_size == st.st_size) return 0;
            continue;
        }
        if (note > 0 && size < n) size = w5_seal_start_fd(fd, size);
        if (note > 0 && size >= 72 && size < n && v9_pread(fd, t, 72, size - 72) == 72 && vr_ends(t, size) && box_g64(t + 16) == gen) return size;
        v9_sleep_ms(k < 5 ? 0 : 1);
    }
    return 0;
}
/* end: of the last finished state (vr_end) -> with the seal behind it, also when a new seal behind that one was not finished. end: it has none */
static uint64_t vr_kept(int fd, const char *file, uint64_t end) {
    V9Stat st; uint64_t size, gen;
    const uint64_t raw = v9_fstat(fd, &st) ? end : (uint64_t)st.st_size;
    if (raw <= end || w5_seal_start_fd(fd, raw) == end) return raw < end ? end : raw;
    return vr_note_get(file, &size, &gen) > 0 && size > end && size < raw && w5_seal_start_fd(fd, size) == end ? size : end;
}
static int vr_sealed(const char *file) {
    int fd = v9_open(file, (O_RDONLY | O_CLOEXEC) | O_BINARY), yes = 0;
    if (fd < 0) return 0;
    const uint64_t end = vr_end(fd, file);
    yes = end && vr_kept(fd, file, end) != end;
    v9_close_fd(fd);
    return yes;
}
static uint64_t vr_salt(int fd, uint64_t end) {                      /* of the WAL that this state names */
    uint8_t t[72], b[64];
    return end < 72 || fec_read_all(fd, t, 72, end - 72) || fec_read_all(fd, b, 64, box_g64(t + 32)) ? 0 : box_g64(b + 56);
}
static int vr_mark(const char *file, uint64_t m[4]) {
    V9Stat st;
    int fd = v9_open(file, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    memset(m, 0, 4 * sizeof *m);
    if (fd < 0) return 0;
    uint64_t end = v9_fstat(fd, &st) ? 0 : vr_end(fd, file);
    if (end) { m[0] = (uint64_t)st.st_ino; m[1] = vr_salt(fd, end); m[2] = end; m[3] = (uint64_t)st.st_size; }
    v9_close_fd(fd);
    return end != 0;
}
static int vr_is(const char *path) {
    if (vt_is(path)) return 0;
    int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return 0;
    int e = errno, r = vr_end(fd, path) != 0;
    v9_close_fd(fd); errno = e;
    return r;
}
int vdb_is(const char *path) { return path && vr_is(path); }

static void vrules_free(struct VRules *r);
static void vr_tab_free(VrTab *t) { free(t->seg); free(t->list); free(t->head); free(t->name); vrules_free(t->rules); }
static void vr_db_free(VrDb *d) { for (uint32_t k = 0; k < d->nt; k++) vr_tab_free(&d->t[k]); free(d->t); free(d->pg); free(d->head); free(d->name); }
static VReg *vr_none(void) { VReg *r = (VReg *)edit_xcalloc(sizeof *r); r->fd = r->rfd = r->walfd = -1; return r; }      /* 0 is a handle like any other: vr_free would close that of somebody else */
static void vr_free(VReg *r) {
    if (!r) return;
    for (uint32_t k = 0; k < r->ndb; k++) vr_db_free(&r->db[k]);
    free(r->db); free(r->pg); free(r->head); free(r->gone); free(r->all);
    if (r->fd >= 0) v9_close_fd(r->fd);
    if (r->rfd >= 0) v9_close_fd(r->rfd);
    if (r->walfd >= 0) v9_close_fd(r->walfd);
    free(r);
}
#define VR_BAD(...) vu_fail(err, errlen, VU_E_CORRUPT, __VA_ARGS__)
static uint8_t *vr_get(const VReg *r, uint64_t off, uint64_t n, uint32_t crc, const char *what, char *err, size_t errlen) {
    if (n > (1ull << 31) || off % 8 || off > r->end || n > r->end - off) { VR_BAD("bad registry: %s lies outside the file", what); return NULL; }
    uint8_t *p = (uint8_t *)edit_xmalloc((size_t)n + 8);
    if (fec_read_all(r->fd, p, n, off)) { free(p); vu_fail(err, errlen, VU_E_IO, "the registry cannot be read"); return NULL; }
    if (box_crc(p, n) != crc) { free(p); VR_BAD("CRC mismatch in the registry (%s)", what); return NULL; }
    memset(p + n, 0, 8);
    return p;
}
/* the member of a JSON object as text; free() */
static char *vj_text(const uint8_t *p, uint64_t n, const char *key) {
    WJDoc d; wj_init(&d);
    int64_t x = ov_get(&d, wj_parse(&d, p, n), key);
    char *t = x >= 0 && d.node[x].t == WJ_STR ? vu_dup(d.text + d.node[x].v.s.a, (size_t)d.node[x].v.s.b) : NULL;
    wj_free(&d);
    if (t && strlen(t) == 0) { free(t); t = NULL; }
    return t;
}
static int vr_db_name(const VReg *r, VrDb *d, char *err, size_t errlen) {
    if (d->name) return VU_OK;
    if (!(d->head = vr_get(r, d->head_off, d->head_len, d->head_crc, "a database head", err, errlen))) return VU_E_CORRUPT;
    d->name = vj_text(d->head, d->head_len, "name");
    return d->name ? VU_OK : VR_BAD("bad registry: a database without a name");
}
/* the root and the table pages of a database */
static int vr_db_in(const VReg *r, VrDb *d, char *err, size_t errlen) {
    if (d->in) return vr_db_name(r, d, err, errlen);
    uint8_t *b = d->root_len >= 64 ? vr_get(r, d->root_off, d->root_len, d->root_crc, "a database root", err, errlen) : NULL;
    if (!b) return VU_E_CORRUPT;
    uint32_t nt = box_g32(b + 28), npg = box_g32(b + 48), at = 0;
    d->next_table = box_g32(b + 24); d->head_off = box_g64(b + 32); d->head_len = box_g32(b + 40); d->head_crc = box_g32(b + 44);
    if (memcmp(b, "VDBR", 4) || box_g32(b + 4) != 1 || memcmp(b + 8, d->id, 16) || box_g32(b + 52) || box_g64(b + 56) || d->root_len != 64 + 16ull * npg || d->head_len > VR_JSON_MAX) { free(b); return VR_BAD("bad database root"); }
    d->t = (VrTab *)edit_xcalloc(((size_t)npg * VR_PAGE + 1) * sizeof *d->t);
    d->pg = (VrPage *)edit_xcalloc(((size_t)npg + 1) * sizeof *d->pg); d->npg = npg;
    for (uint32_t p = 0; p < npg; p++) {
        VrPage *g = &d->pg[p];
        g->off = box_g64(b + 64 + 16ull * p); g->n = box_g32(b + 72 + 16ull * p); g->crc = box_g32(b + 76 + 16ull * p);
        uint8_t *e = g->n && g->n <= VR_PAGE ? vr_get(r, g->off, (uint64_t)g->n * VR_TABE, g->crc, "a table page", err, errlen) : NULL;
        if (!e) { free(b); return g->n && g->n <= VR_PAGE ? VU_E_CORRUPT : VR_BAD("bad table page"); }
        for (uint32_t k = 0; k < g->n; k++) {
            const uint8_t *x = e + k * VR_TABE;
            VrTab *t = &d->t[at];
            memcpy(t->id, x, 16); t->no = box_g32(x + 16); t->parent = box_g32(x + 20); t->gen = box_g64(x + 24); t->rows = box_g64(x + 32); t->list_off = box_g64(x + 40);
            t->nseg = box_g32(x + 48); t->ngroups = box_g32(x + 52); t->list_crc = box_g32(x + 56); t->head_crc = box_g32(x + 60); t->head_off = box_g64(x + 64);
            t->head_len = box_g32(x + 72); t->npages = box_g32(x + 76); t->live = box_g64(x + 80); t->hash = box_g64(x + 88); t->page = p;
            if (t->no >= d->next_table || (at && t->no <= d->t[at - 1].no) || t->npages > (r->ver < 2 ? 0 : t->nseg) || (t->npages && t->nseg > (uint64_t)t->npages * PAGE_SEGS) || t->nseg > r->end / SEG_LEAST || !t->nseg != !t->rows || !t->nseg != !t->list_off || (t->nseg && (!t->ngroups || t->ngroups > t->nseg))) { free(e); free(b); return VR_BAD("bad entry of a table"); }
            d->nt = ++at;
        }
        free(e);
    }
    free(b);
    if (at != nt) return VR_BAD("bad database root: the number of tables does not fit");
    d->in = 1;
    return vr_db_name(r, d, err, errlen);
}
static int vr_head(const VReg *r, VrTab *t, char *err, size_t errlen) {
    if (t->name) return VU_OK;
    if (t->head_len < 8 || t->head_len > 2 * VR_JSON_MAX + 64) return VR_BAD("bad table head");
    uint8_t *h = vr_get(r, t->head_off, t->head_len, t->head_crc, "a table head", err, errlen);
    if (!h) return VU_E_CORRUPT;
    uint64_t j = box_g32(h), b = box_g32(h + 4);
    if (8 + j + b != t->head_len) { free(h); return VR_BAD("bad table head"); }
    if (!(t->name = vj_text(h + 8, j, "name"))) { free(h); return VR_BAD("bad registry: a table without a name"); }
    free(t->head); t->head = h;
    return VU_OK;
}
static int cmp_page(const void *a, const void *b) { const W5Page *x = (const W5Page *)a, *y = (const W5Page *)b; return x->off < y->off ? -1 : x->off > y->off; }
/* the pages its segments stand in, by offset; free() */
static W5Page *vr_pages(const VrTab *t, uint32_t *n) {
    W5Page *p = (W5Page *)edit_xmalloc(((size_t)t->nseg + 1) * sizeof *p);
    uint32_t m = 0;
    for (uint32_t k = 0; k < t->nseg; k++) if (t->seg[k].page.off && (!m || p[m - 1].off != t->seg[k].page.off)) p[m++] = t->seg[k].page;
    qsort(p, m, sizeof *p, cmp_page);
    *n = m;
    return p;
}
static int vr_segs(const VReg *r, VrTab *t, char *err, size_t errlen) {
    if (t->segs_in) return VU_OK;
    if (t->nseg) {
        const uint64_t len = t->npages ? (uint64_t)t->npages * PAGE_REF : (uint64_t)t->nseg * ENTRY;
        uint8_t *e = vr_get(r, t->list_off, len, t->list_crc, "a segment list", err, errlen);
        if (!e) return VU_E_CORRUPT;
        t->seg = (W5Seg *)edit_xcalloc(((size_t)t->nseg + 1) * sizeof *t->seg);
        if (t->npages && segs_load(NULL, r->fd, r->end, e, t->npages, 0, t->seg, t->nseg, err, errlen)) { free(e); free(t->seg); t->seg = NULL; return VU_E_CORRUPT; }
        for (uint32_t k = 0; k < t->nseg; k++) {
            const uint8_t *x = e + (uint64_t)k * ENTRY; W5Seg *s = &t->seg[k];
            if (!t->npages) seg_entry(x, s);
            if ((!t->npages && box_g32(x + 44)) || s->flags > 2 || (s->flags && (s->group || s->row_start)) || (!k && s->flags) || s->off % 8 || s->len < 56 + 32 + FOOT || s->off > r->end || s->len > r->end - s->off || !s->nrows || s->group >= t->ngroups) { free(e); return VR_BAD("bad segment entry"); }
        }
        free(e); free(t->list);
        t->list = vr_pages(t, &t->nlist);
    }
    t->segs_in = 1;
    return VU_OK;
}
/* the groups tile the rows, no two segments overlap, every footer is the one the list means */
static int vr_segs_ok(const VReg *r, const VrTab *t, char *err, size_t errlen) {
    if (!t->nseg) return VU_OK;
    const char *wrong = segs_wrong(t->seg, t->nseg, t->ngroups, t->rows);
    int rc = wrong ? VR_BAD("%s", wrong) : VU_OK;
    for (uint32_t k = 0; k < t->nseg && !rc; k++) {
        uint8_t f[FOOT];
        const W5Seg *s = &t->seg[k];
        if (fec_read_all(s->reserved ? r->walfd : r->fd, f, FOOT, s->off + s->len - FOOT)) rc = vu_fail(err, errlen, VU_E_IO, "a segment cannot be read");
        else if (box_crc(f, FOOT) != s->footer_crc) rc = VR_BAD("segment footer does not match the list");
    }
    return rc;
}
static VrDb *vr_find_db_no(const VReg *r, uint32_t no) { for (uint32_t k = 0; k < r->ndb; k++) if (r->db[k].no == no) return &r->db[k]; return NULL; }
static VrTab *vr_find_no(const VrDb *d, uint32_t no) { for (uint32_t k = 0; k < d->nt; k++) if (d->t[k].no == no) return &d->t[k]; return NULL; }
/* -> 1: found, 0: no such database, < 0 */
static int vr_find_db(const VReg *r, const char *name, VrDb **out, char *err, size_t errlen) {
    uint64_t h = vr_hash(name);
    for (uint32_t k = 0; k < r->ndb; k++) {
        VrDb *d = &r->db[k];
        if (d->hash != h) continue;
        int rc = vr_db_in(r, d, err, errlen);
        if (rc) return rc;
        if (!strcmp(d->name, name)) { *out = d; return 1; }
    }
    return 0;
}
static int vr_find_tab(const VReg *r, VrDb *d, const char *name, VrTab **out, char *err, size_t errlen) {
    uint64_t h = vr_hash(name);
    int rc = vr_db_in(r, d, err, errlen);
    if (rc) return rc;
    for (uint32_t k = 0; k < d->nt; k++) {
        if (d->t[k].hash != h) continue;
        if ((rc = vr_head(r, &d->t[k], err, errlen))) return rc;
        if (!strcmp(d->t[k].name, name)) { *out = &d->t[k]; return 1; }
    }
    return 0;
}
/* both, with a message when one is not there */
static int vr_need(const VReg *r, const char *db, const char *tab, VrDb **d, VrTab **t, char *err, size_t errlen) {
    int f = vr_find_db(r, db, d, err, errlen);
    if (f < 0) return f;
    if (!f) return vu_fail(err, errlen, VU_E_NOTFOUND, "no database '%s' in this file", db);
    if (!tab) return VU_OK;
    f = vr_find_tab(r, *d, tab, t, err, errlen);
    return f < 0 ? f : f ? VU_OK : vu_fail(err, errlen, VU_E_NOTFOUND, "no table '%s' in database '%s'", tab, db);
}

/* ---- the WAL */
static uint32_t vwl_crc(uint64_t salt, uint32_t before, const uint8_t head[VWL_REC], const uint8_t *a, uint64_t na, const uint8_t *b, uint64_t nb) {
    uint8_t t[40];
    memcpy(t, &salt, 8); memcpy(t + 8, &before, 4); memcpy(t + 12, head, 4); memcpy(t + 16, head + 8, 24);
    return v5_crc(v5_crc(v5_crc(0, t, 40), a, na), b, nb);
}
static int vwl_open(const char *file, const VReg *r, int *is_new, uint8_t h[VWL_HEAD]) {
    if (vt_snap && vt_snap->wal && !strcmp(vt_snap->file, file)) {
        int fd = v9_dup(vt_snap->wal - 1);
        if (fd >= 0 && v9_pread(fd, h, VWL_HEAD, 0) == VWL_HEAD && !memcmp(h, "VWL5", 4) && box_crc(h, 60) == box_g32(h + 60) && box_g64(h + 24) == r->salt) { *is_new = 0; return fd; }
        if (fd >= 0) v9_close_fd(fd);
    }
    for (int k = 0; k < 3; k++) {                                    /* .wal twice: the new one may get its name between the two looks */
        char *p = vu_join(file, k == 1 ? ".wal.new" : ".wal");
        int fd = v9_open(p, (O_RDWR | O_CLOEXEC) | O_BINARY);
        if (fd < 0) fd = v9_open(p, (O_RDONLY | O_CLOEXEC) | O_BINARY);
        free(p);
        if (fd < 0) continue;
        if (v9_pread(fd, h, VWL_HEAD, 0) == VWL_HEAD && !memcmp(h, "VWL5", 4) && box_g32(h + 4) == 1 && box_crc(h, 60) == box_g32(h + 60) && !memcmp(h + 8, r->id, 16) && box_g64(h + 24) == r->salt) { *is_new = k == 1; return fd; }
        v9_close_fd(fd);
    }
    return -1;
}
/* A segment in the WAL that is handed to a reader says in reserved which WAL it is in, not what that is called: .wal.new may be .wal by the time it is opened, and the next one .wal.new */
#define VWL_MARK(salt) ((uint32_t)(salt) | 1u)
static int vwl_open_mark(const char *file, uint32_t mark) {
    for (int k = 0; k < 3; k++) {
        uint8_t h[VWL_HEAD];
        char *p = vu_join(file, k == 1 ? ".wal.new" : ".wal");
        int fd = v9_open(p, (O_RDONLY | O_CLOEXEC) | O_BINARY);
        free(p);
        if (fd < 0) continue;
        if (v9_pread(fd, h, VWL_HEAD, 0) == VWL_HEAD && !memcmp(h, "VWL5", 4) && box_crc(h, 60) == box_g32(h + 60) && VWL_MARK(box_g64(h + 24)) == mark) return fd;
        v9_close_fd(fd);
    }
    errno = ENOENT;
    return -1;
}
/* What this process has read and checked of a WAL already. A finished commit stays as it is for as long as the WAL has its salt, so the next look needs only what came after it */
typedef struct { uint32_t db, tab; W5Seg s; uint64_t at, n, end; uint32_t crc; } VwRec;      /* a segment, or (end > 0) a commit: its tables are n bytes at `at` of tabs */
typedef struct { uint64_t ino, wino, salt, end, last, used; uint32_t n, cap; VwRec *a; WJBuf tabs; uint8_t head[VWL_REC]; } VwSeen;      /* last: where the last commit stands, head: its first bytes */
#define VW_SEEN 4
static VwSeen vw_seen[VW_SEEN];
static uint64_t vw_clock;
static pthread_mutex_t vw_mu = PTHREAD_MUTEX_INITIALIZER;
static void vw_add(VwSeen *w, const VwRec *e) { if (w->n == w->cap) w->a = (VwRec *)conv_xrealloc(w->a, (size_t)(w->cap = w->cap * 2 + 16) * sizeof *w->a); w->a[w->n++] = *e; }
static void vw_free(VwSeen *w) { free(w->a); free(w->tabs.p); memset(w, 0, sizeof *w); }
static int vw_get(VwSeen *w, uint64_t ino, uint64_t wino, uint64_t salt) {      /* a copy of what is known; 0: nothing */
    int got = 0;
    VCOL_LOCK(&vw_mu, "wal seen");
    for (int k = 0; k < VW_SEEN && !got; k++) {
        VwSeen *s = &vw_seen[k];
        if (!s->n || s->salt != salt || s->ino != ino || s->wino != wino) continue;
        *w = *s; w->cap = s->n; memset(&w->tabs, 0, sizeof w->tabs);
        w->a = (VwRec *)edit_xmalloc((size_t)s->n * sizeof *w->a); memcpy(w->a, s->a, (size_t)s->n * sizeof *w->a);
        wjb_put(&w->tabs, s->tabs.p, s->tabs.n);
        s->used = ++vw_clock; got = 1;
    }
    VCOL_UNLOCK(&vw_mu);
    return got;
}
static void vw_keep(VwSeen *w) {                                     /* takes it over */
    VCOL_LOCK(&vw_mu, "wal seen");
    VwSeen *s = &vw_seen[0];
    for (int k = 0; k < VW_SEEN; k++) {
        if (vw_seen[k].n && vw_seen[k].salt == w->salt && vw_seen[k].ino == w->ino) { s = &vw_seen[k]; break; }
        if (vw_seen[k].used < s->used) s = &vw_seen[k];
    }
    if (!(s->n && s->salt == w->salt && s->ino == w->ino && s->wino == w->wino && s->end >= w->end)) { VwSeen old = *s; *s = *w; s->used = ++vw_clock; *w = old; }
    VCOL_UNLOCK(&vw_mu);
    vw_free(w);
}
/* the segments wait[0 .. nw) and the tables p of one commit go into the state */
static int vwl_apply(VReg *r, const VwRec *wait, uint32_t nw, const uint8_t *p, uint64_t n, char *err, size_t errlen) {
    int rc = VU_OK;
    for (uint64_t k = 0; k + VWL_TAB <= n && !rc; k += VWL_TAB) {
        VrDb *d = vr_find_db_no(r, box_g32(p + k));
        VrTab *t = NULL;
        if (d && !(rc = vr_db_in(r, d, err, errlen))) t = vr_find_no(d, box_g32(p + k + 4));
        if (!rc && !t) rc = VR_BAD("the write-ahead log names a table that is not there");
        if (rc || (rc = vr_segs(r, t, err, errlen))) break;
        for (uint32_t q = 0; q < nw; q++) if (wait[q].db == d->no && wait[q].tab == t->no) {
            t->seg = (W5Seg *)conv_xrealloc(t->seg, ((size_t)t->nseg + 1) * sizeof *t->seg);
            t->seg[t->nseg++] = wait[q].s; t->live += wait[q].s.len;
        }
        t->rows = box_g64(p + k + 8); t->gen = box_g64(p + k + 16); d->gen = box_g64(p + k + 24); t->ngroups = box_g32(p + k + 32);
        t->dirty = d->dirty = 1; d->pg[t->page].dirty = 1;             /* for the next time the file itself is written */
    }
    return rc;
}
/* adds the finished commits of the WAL to the state. most: not behind this byte (0: all) */
static int vwl_replay(const char *file, VReg *r, uint64_t most, char *err, size_t errlen) {
    uint8_t h[VWL_HEAD];
    if (vfi_is(file)) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "its last commits still stand in its log (NAME.wal), which is a file of its own and is not read here: it has to be closed, or to get a checkpoint, "
                                     "where it was made");
    r->walfd = vwl_open(file, r, &r->wal_new, h);
    if (r->walfd < 0 && vt_snap) vt_gone = 1;
    if (r->walfd < 0 && vt_snap) return vu_fail(err, errlen, VU_E_CONFLICT, "%s: the write-ahead log was emptied since the transaction began: begin again", file);
    if (r->walfd < 0) vr_moved = 1;
    if (r->walfd < 0) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: its write-ahead log (%s.wal) is missing or belongs to another state: the last commits are in it", file, file);
    r->wal_first = r->wal_txn = box_g64(h + 48);
    r->wal_end = VWL_HEAD;
    uint32_t crc = r->wal_crc = box_crc(h, VWL_HEAD);
    V9Stat st;
    if (v9_fstat(r->walfd, &st)) return VU_SYS(file);
    uint64_t size = (uint64_t)st.st_size, at = VWL_HEAD;
    if (most && most < size) size = most;
    int rc = VU_OK;
    uint32_t from = 0;                                               /* the first record of the commit that is being read */
    VwSeen w; memset(&w, 0, sizeof w);
    if (vw_get(&w, r->ino, (uint64_t)st.st_ino, r->salt)) {
        uint8_t e[VWL_REC];
        if (w.end > (uint64_t)st.st_size || fec_read_all(r->walfd, e, VWL_REC, w.last) || memcmp(e, w.head, VWL_REC)) vw_free(&w);      /* not what it was: all of it is read */
    }
    const uint32_t known = w.n;
    for (uint32_t k = 0; k < known && !rc; k++) {
        const VwRec *c = &w.a[k];
        if (!c->end) continue;
        if (c->end > size) break;
        if ((rc = vwl_apply(r, w.a + from, k - from, w.tabs.p + c->at, c->n, err, errlen))) break;
        from = k + 1; r->wal_txn++; at = r->wal_end = c->end; crc = r->wal_crc = c->crc;
    }
    const int go = !rc && from == known;                             /* 0: an older state than the one that is known */
    w.ino = r->ino; w.wino = (uint64_t)st.st_ino; w.salt = r->salt;
    while (go && !rc && at + VWL_REC <= size) {
        uint8_t e[VWL_REC];
        if (fec_read_all(r->walfd, e, VWL_REC, at)) break;
        uint64_t n = box_g64(e + 16), pad = (8 - n % 8) % 8;
        if ((e[0] != 1 && e[0] != 5) || e[1] || e[2] || e[3] || n > size - at - VWL_REC || pad > size - at - VWL_REC - n || box_g64(e + 8) != r->wal_txn) break;
        uint8_t *p = (uint8_t *)edit_xmalloc((size_t)n + 1);
        if (fec_read_all(r->walfd, p, n, at + VWL_REC) || vwl_crc(r->salt, crc, e, p, n, NULL, 0) != box_g32(e + 4)) { free(p); break; }
        crc = box_g32(e + 4);
        VwRec c; memset(&c, 0, sizeof c);
        if (e[0] == 1) {
            if (n < VWL_SEG + 56 + 32 + FOOT) { free(p); break; }
            c.tab = box_g32(e + 24); c.db = box_g32(e + 28);
            c.s.flags = box_g32(p); c.s.group = box_g32(p + 4); c.s.row_start = box_g64(p + 8); c.s.nrows = box_g64(p + 16); c.s.footer_crc = box_g32(p + 24);
            c.s.off = at + VWL_REC + VWL_SEG; c.s.len = n - VWL_SEG; c.s.reserved = 1;
            vw_add(&w, &c);
        } else {
            V9Stat now;                                              /* not flushed yet, or taken back since it was read (vr_sure) */
            if (!most && (vr_unsure(r->walfd, at + VWL_REC + n + pad) || v9_fstat(r->walfd, &now) || (uint64_t)now.st_size < at + VWL_REC + n)) { free(p); break; }
            rc = vwl_apply(r, w.n > from ? w.a + from : NULL, w.n - from, p, n, err, errlen);
            c.at = w.tabs.n; c.n = n; c.end = at + VWL_REC + n + pad; c.crc = crc;
            wjb_put(&w.tabs, p, n); vw_add(&w, &c); from = w.n;
            w.last = at; memcpy(w.head, e, VWL_REC); w.end = c.end;
            r->wal_txn++;
            r->wal_end = c.end; r->wal_crc = crc;
        }
        free(p);
        at += VWL_REC + n + pad;
    }
    w.n = from;                                                      /* segments without a commit are read again */
    if (go && !rc && w.n > known) vw_keep(&w); else vw_free(&w);
    return rc;
}

/* the dead ranges: np pages of a root of version 2, by offset, none over another */
static int vr_spans(VReg *r, const uint8_t *ref, uint32_t np, char *err, size_t errlen) {
    uint64_t to = 0;
    for (uint32_t p = 0; p < np; p++, ref += 16) {
        W5Page g = {box_g64(ref), 0, box_g32(ref + 8), box_g32(ref + 12), 0};
        g.len = g.n * 16;
        uint8_t *e = g.n && g.n <= VR_SPANS ? vr_get(r, g.off, g.len, g.crc, "a page of dead ranges", err, errlen) : NULL;
        if (!e) return g.n && g.n <= VR_SPANS ? VU_E_CORRUPT : VR_BAD("bad page of dead ranges");
        r->gone = (VrSpan *)conv_xrealloc(r->gone, ((size_t)r->ngone + g.n) * sizeof *r->gone);
        for (uint32_t k = 0; k < g.n; k++) {
            const VrSpan s = {box_g64(e + 16 * k), box_g64(e + 16 * k + 8), g};
            if (s.off < to || !s.len || s.off > r->end || s.len > r->end - s.off) { free(e); return VR_BAD("bad dead range"); }
            to = s.off + s.len;
            r->gone[r->ngone++] = s;
        }
        free(e);
    }
    return VU_OK;
}
static int vt_cmp_span(const void *a, const void *b);
static __thread int vr_lax;                                          /* 1: the prefix is not looked at, vr_mend makes it again */
static VReg *vr_load_once(const char *file, int rw, char *err, size_t errlen) {
    const VSnap *sn = vt_snap && !strcmp(vt_snap->file, file) ? vt_snap : NULL;
    if (vr_plain(file)) return vr_plain_load(file, sn, rw, err, errlen);
    VReg *r = vr_none();
    r->fd = v9_open(file, ((rw ? O_RDWR : O_RDONLY) | O_CLOEXEC) | O_BINARY);
    V9Stat st;
    uint8_t t[72], *b = NULL;
    if (r->fd < 0 || v9_fstat(r->fd, &st)) { VU_SYS(file); goto bad; }
    r->ino = (uint64_t)st.st_ino;
    if (sn && sn->ino != r->ino) { vt_gone = 1; vu_fail(err, errlen, VU_E_CONFLICT, "%s: the file was rewritten since the transaction began: begin again", file); goto bad; }
    r->end = sn ? sn->end : vr_end(r->fd, file);
    if (!r->end) { vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: this is not a database file, or it was cut short (repair looks for its last whole state)", file); goto bad; }
    if (!vr_lax) { const char *no = hdr_many_wrong(r->fd, 1); if (no) { VR_BAD("%s", no); goto bad; } }
    if (fec_read_all(r->fd, t, 72, r->end - 72)) { VU_SYS(file); goto bad; }
    uint32_t ndb = box_g32(t + 40), at = 0;
    r->npg = box_g32(t + 44); r->gen = box_g64(t + 16);
    uint64_t root = box_g64(t + 32), rlen = 64 + 16ull * ((uint64_t)r->npg + box_g32(t + 48));      /* behind the pages of databases those of dead ranges */
    if (memcmp(t, sn && !memcmp(t, "VCLL", 4) ? "VCLL" : "VCLT", 4) || box_g16(t + 4) != 5 || box_crc(t, 60) != box_g32(t + 60) || box_g16(t + 6) || box_g64(t + 8) != r->end || box_g32(t + 52) || !ndb || ndb > (uint64_t)r->npg * VR_PAGE) { VR_BAD("bad trailer of a database file"); goto bad; }
    if (!(b = vr_get(r, root, rlen, box_g32(t + 56), "the file root", err, errlen))) goto bad;
    memcpy(r->id, b + 8, 16);
    r->ver = box_g32(b + 4);
    r->next_db = box_g32(b + 24); r->flags = box_g32(b + 28); r->head_len = box_g32(b + 40); r->dead = box_g64(b + 48); r->salt = box_g64(b + 56);
    if (memcmp(b, "VREG", 4) || r->ver < 1 || r->ver > 2 || (r->ver < 2 && box_g32(t + 48)) || r->flags > 1 || r->head_len > 64 * VR_JSON_MAX) { VR_BAD("bad file root"); goto bad; }
    if (!(r->head = vr_get(r, box_g64(b + 32), r->head_len, box_g32(b + 44), "the file head", err, errlen))) goto bad;
    r->pg = (VrPage *)edit_xcalloc(((size_t)r->npg + 1) * sizeof *r->pg);
    r->db = (VrDb *)edit_xcalloc(((size_t)ndb + 1) * sizeof *r->db);
    for (uint32_t p = 0; p < r->npg; p++) {
        VrPage *g = &r->pg[p];
        g->off = box_g64(b + 64 + 16ull * p); g->n = box_g32(b + 72 + 16ull * p); g->crc = box_g32(b + 76 + 16ull * p);
        if (!g->n || g->n > VR_PAGE || g->n > ndb - at) { VR_BAD("bad database page"); goto bad; }
        uint8_t *e = vr_get(r, g->off, (uint64_t)g->n * VR_DBE, g->crc, "a database page", err, errlen);
        if (!e) goto bad;
        for (uint32_t k = 0; k < g->n; k++) {
            const uint8_t *x = e + k * VR_DBE; VrDb *d = &r->db[at];
            memcpy(d->id, x, 16); d->no = box_g32(x + 16); d->flags = box_g32(x + 20); d->gen = box_g64(x + 24); d->root_off = box_g64(x + 32); d->root_len = box_g32(x + 40); d->root_crc = box_g32(x + 44);
            d->live = box_g64(x + 48); d->hash = box_g64(x + 56); d->page = p;
            if (d->flags || d->no >= r->next_db || (at && d->no <= r->db[at - 1].no)) { free(e); VR_BAD("bad entry of a database"); goto bad; }
            r->ndb = ++at;
        }
        free(e);
    }
    if (at != ndb) { VR_BAD("bad trailer: the number of databases does not fit"); goto bad; }
    if (r->ver > 1) { if (vr_spans(r, b + 64 + 16ull * r->npg, box_g32(t + 48), err, errlen)) goto bad; }
    else {                                                           /* version 1: a member of the head, in any order */
        WJDoc d; wj_init(&d);
        int64_t x = wj_parse(&d, r->head, r->head_len), g = ov_get(&d, x, "dead");
        int ok = x >= 0;
        if (g >= 0 && d.node[g].t == WJ_ARR) {
            uint64_t c = (uint64_t)g + 1;
            r->gone = (VrSpan *)edit_xmalloc(((size_t)d.node[g].n + 1) * sizeof *r->gone);
            for (uint32_t k = 0; k < d.node[g].n && ok; k++, c = wj_next(&d, c)) {
                ok = d.node[c].t == WJ_ARR && d.node[c].n == 2 && d.node[c + 1].t == WJ_INT && d.node[c + 2].t == WJ_INT && d.node[c + 1].v.i >= 0 && d.node[c + 2].v.i > 0;
                if (ok) { r->gone[k] = (VrSpan){.off = (uint64_t)d.node[c + 1].v.i, .len = (uint64_t)d.node[c + 2].v.i}; r->ngone = k + 1; ok = r->gone[k].off <= r->end && r->gone[k].len <= r->end - r->gone[k].off; }
            }
        }
        wj_free(&d);
        if (!ok) { VR_BAD("bad file head"); goto bad; }
        if (r->ngone) qsort(r->gone, r->ngone, sizeof *r->gone, vt_cmp_span);
    }
    if (r->salt && vwl_replay(file, r, sn ? sn->wal_end : 0, err, errlen)) goto bad;
    if (r->salt && !sn && !rw) {                                     /* was the WAL emptied meanwhile? Then its records may have been wiped while they were read, and look like its end */
        V9Stat now;
        if (v9_stat(file, &now) || (uint64_t)now.st_ino != r->ino || vr_salt(r->fd, vr_end(r->fd, file)) != r->salt) { vr_moved = 1; vu_fail(err, errlen, VU_E_BUSY, "%s: another writer is changing this file", file); goto bad; }
    }
    free(b);
    return r;
bad:
    free(b); vr_free(r);
    return NULL;
}
/* a state that cannot be read may only have been caught in the middle of a commit: it is wrong when the file stands still and stays unreadable */
static VReg *vr_load(const char *file, int rw, char *err, size_t errlen) {
    uint64_t was[4] = {0}, now[4];
    for (int k = 0, same = 0;; k++) {
        vr_moved = 0;
        VReg *r = vr_load_once(file, rw, err, errlen);
        if (r || (vt_snap && !strcmp(vt_snap->file, file))) return r;
        int e = errno;
        same = !vr_mark(file, now) || !memcmp(was, now, sizeof now) ? same + 1 : 0;
        errno = e;
        if (same >= (vr_moved ? 10 : 2) || k == 200) return NULL;
        memcpy(was, now, sizeof was);
        v9_sleep_ms(1);
    }
}
/* everything of it in memory */
static int vr_all(const VReg *r, int lists, char *err, size_t errlen) {
    for (uint32_t k = 0; k < r->ndb; k++) {
        VrDb *d = &r->db[k];
        int rc = vr_db_in(r, d, err, errlen);
        for (uint32_t q = 0; q < d->nt && !rc; q++) if (!(rc = vr_head(r, &d->t[q], err, errlen)) && lists) rc = vr_segs(r, &d->t[q], err, errlen);
        if (rc) return rc;
    }
    return VU_OK;
}

/* ---- writing it. A JSON object with one member replaced (val NULL: taken out) */
static void vj_set(const uint8_t *p, uint64_t n, const char *key, const char *val, uint64_t vn, WJBuf *o) {
    WJDoc d; wj_init(&d);
    int64_t x = wj_parse(&d, p, n);
    uint64_t *k = NULL, *v = NULL;
    uint32_t m = x >= 0 && d.node[x].t == WJ_OBJ ? wj_items(&d, (uint64_t)x, &k, &v) : 0, put = 0;
    vu_s(o, "{");
    for (uint32_t q = 0; q < m; q++) {
        const uint8_t *kp = d.text + d.node[k[q]].v.s.a; uint64_t kn = d.node[k[q]].v.s.b;
        if (kn == strlen(key) && !memcmp(kp, key, kn)) continue;
        if (put++) vu_s(o, ",");
        wj_quote(kp, kn, 0, o); vu_s(o, ":"); wj_dump(&d, v[q], 0, o);
    }
    if (val) { if (put) vu_s(o, ","); vu_q(o, key); vu_s(o, ":"); wjb_put(o, val, vn); }
    vu_s(o, "}");
    free(k); free(v); wj_free(&d);
}
static void vj_set_text(const uint8_t *p, uint64_t n, const char *key, const char *text, WJBuf *o) { WJBuf t = {0}; vu_q(&t, text); vj_set(p, n, key, (const char *)t.p, t.n, o); free(t.p); }
/* writes at the next multiple of 8 -> its place */
static int vr_put(int fd, uint64_t *pos, const void *p, uint64_t n, uint64_t *off) {
    static const uint8_t zero[8] = {0};
    uint64_t pad = (8 - *pos % 8) % 8;
    if ((pad && wall(fd, zero, pad, *pos)) || wall(fd, p, n, *pos + pad)) return -1;
    *off = *pos + pad; *pos += pad + n;
    return 0;
}
static uint32_t vr_page_for(VrPage **pg, uint32_t *npg, uint32_t last_n) {      /* the page a new entry goes to: the last one while it has room */
    if (!*npg || last_n >= VR_PAGE) { *pg = (VrPage *)conv_xrealloc(*pg, ((size_t)*npg + 2) * sizeof **pg); memset(&(*pg)[*npg], 0, sizeof **pg); ++*npg; }
    (*pg)[*npg - 1].dirty = 1;
    return *npg - 1;
}
static void vr_touch(VReg *r, VrDb *d, VrTab *t) {
    if (t) { if (!t->bumped) t->gen++; t->dirty = t->bumped = 1; d->pg[t->page].dirty = 1; }
    if (!d->bumped) d->gen++;                                        /* once per change, however many steps it has */
    d->dirty = d->bumped = 1; r->pg[d->page].dirty = 1;
}
static __thread const uint8_t *vr_file_id;                             /* the next new file gets this id: that of the .qvcol which came without its .vcol */
static __thread const uint8_t *vr_give_id;                            /* the next new table gets this id, not a random one: a copy of a table of another version (utils/versioning) */
static __thread const char *vr_give_cols;                             /* the columns of the next table that is made without any, as vu_schema_json writes them: utils/versioning/diff.c */
static VrTab *vr_new_tab(VReg *r, VrDb *d, const char *name) {
    uint32_t in_last = 0;
    for (uint32_t k = 0; k < d->nt; k++) in_last += d->t[k].page + 1 == d->npg;
    d->t = (VrTab *)conv_xrealloc(d->t, ((size_t)d->nt + 2) * sizeof *d->t);
    VrTab *t = &d->t[d->nt++];
    memset(t, 0, sizeof *t);
    if (vr_give_id) { memcpy(t->id, vr_give_id, 16); vr_give_id = NULL; }
    else if (v9_random_bytes(t->id, 16)) { d->nt--; return NULL; }
    t->no = d->next_table++; t->parent = VR_NONE; t->segs_in = 1; t->head_new = 1; t->name = v9_strdup(name); t->hash = vr_hash(name);
    t->page = vr_page_for(&d->pg, &d->npg, in_last);
    vr_touch(r, d, t);
    return t;
}
static VrDb *vr_new_db(VReg *r, const char *name) {
    uint32_t in_last = 0;
    for (uint32_t k = 0; k < r->ndb; k++) in_last += r->db[k].page + 1 == r->npg;
    r->db = (VrDb *)conv_xrealloc(r->db, ((size_t)r->ndb + 2) * sizeof *r->db);
    VrDb *d = &r->db[r->ndb++];
    memset(d, 0, sizeof *d);
    if (v9_random_bytes(d->id, 16)) { r->ndb--; return NULL; }
    d->no = r->next_db++; d->in = 1; d->head_new = 1; d->name = v9_strdup(name); d->hash = vr_hash(name);
    WJBuf h = {0};
    vj_set_text((const uint8_t *)"{}", 2, "name", name, &h);
    d->head = h.p; d->head_len = (uint32_t)h.n;
    d->page = vr_page_for(&r->pg, &r->npg, in_last);
    vr_touch(r, d, NULL);
    return d;
}
/* the head: its JSON (with the name) and the block. blk NULL: keeps the one it has */
static void vr_head_set(VrTab *t, const uint8_t *js, uint64_t jn, const uint8_t *blk, uint64_t bn) {
    if (!blk && t->head) { bn = box_g32(t->head + 4); blk = t->head + 8 + box_g32(t->head); }
    uint8_t *h = (uint8_t *)edit_xmalloc((size_t)(8 + jn + bn) + 8);
    uint32_t a = (uint32_t)jn, b = (uint32_t)bn;
    memcpy(h, &a, 4); memcpy(h + 4, &b, 4); memcpy(h + 8, js, jn);
    if (bn) memcpy(h + 8 + jn, blk, bn);
    memset(h + 8 + jn + bn, 0, 8);
    char *name = vj_text(js, jn, "name");
    free(t->head); free(t->name);
    t->head = h; t->head_len = (uint32_t)(8 + jn + bn); t->head_new = 1;
    t->name = name; t->hash = vr_hash(name ? name : "");
    vrules_free(t->rules); t->rules = NULL;
}
static void vr_head_member(VrTab *t, const char *key, const char *val, uint64_t n) {
    WJBuf o = {0};
    vj_set(t->head + 8, box_g32(t->head), key, val, n, &o);
    vr_head_set(t, o.p, o.n, NULL, 0);
    free(o.p);
}
static int vt_wiped(int fd, const VrSpan *g);
static int vt_repl(const char *file);
static void vr_gone(VReg *r, uint64_t off, uint64_t len) {
    r->freed += len;
    if (!len) return;
    uint32_t a = 0, z = r->ngone;                                    /* it goes before a */
    while (a < z) { const uint32_t m = a + (z - a) / 2; if (r->gone[m].off < off) a = m + 1; else z = m; }
    /* neighbours become one. Not one that is wiped already: the new bytes would pass for wiped too */
    const int left = a && r->gone[a - 1].off + r->gone[a - 1].len == off && !vt_wiped(r->fd, &r->gone[a - 1]);
    const int right = a < r->ngone && off + len == r->gone[a].off && !vt_wiped(r->fd, &r->gone[a]);
    if (left) { off = r->gone[a - 1].off; len += r->gone[a - 1].len; }
    if (right) len += r->gone[a].len;
    if (left && right) memmove(&r->gone[a], &r->gone[a + 1], (size_t)(--r->ngone - a) * sizeof *r->gone);
    if (left) a--;
    else if (!right) {
        r->gone = (VrSpan *)conv_xrealloc(r->gone, ((size_t)r->ngone + 1) * sizeof *r->gone);
        memmove(&r->gone[a + 1], &r->gone[a], (size_t)(r->ngone++ - a) * sizeof *r->gone);
    }
    r->gone[a] = (VrSpan){.off = off, .len = len};
}
/* the pages of dead ranges that changed; ref: 16 bytes for each page, free() */
static int vr_spans_put(VReg *r, int fd, uint64_t *pos, uint8_t **ref, uint32_t *np) {
    PageRun *run = page_runs(r->gone ? &r->gone->page : NULL, sizeof *r->gone, r->ngone, VR_SPANS, np);
    uint8_t *o = *ref = (uint8_t *)edit_xcalloc((size_t)*np * 16 + 1), b[VR_SPANS * 16];
    int rc = 0;
    for (uint32_t k = 0; k < *np && !rc; k++, o += 16) {
        VrSpan *g = &r->gone[run[k].at];
        const uint32_t n = run[k].n;
        for (uint32_t q = 0; q < n; q++) { memcpy(b + 16 * q, &g[q].off, 8); memcpy(b + 16 * q + 8, &g[q].len, 8); }
        W5Page p = {0, n * 16, n, box_crc(b, (uint64_t)n * 16), 0};
        if (run[k].old && g->page.crc == p.crc) p = g->page; else rc = vr_put(fd, pos, b, (uint64_t)n * 16, &p.off);
        for (uint32_t q = 0; q < n; q++) g[q].page = p;
        memcpy(o, &p.off, 8); memcpy(o + 8, &n, 4); memcpy(o + 12, &p.crc, 4);
    }
    free(run);
    return rc;
}
/* the pages of its list that no segment stands in any more are dead */
static void vr_list_go(VReg *r, VrTab *t) {
    uint32_t n, q = 0;
    W5Page *now = vr_pages(t, &n);
    for (uint32_t k = 0; k < t->nlist; k++) {
        while (q < n && now[q].off < t->list[k].off) q++;
        if (q == n || now[q].off != t->list[k].off) vr_gone(r, t->list[k].off, t->list[k].len);
    }
    free(t->list);
    t->list = now; t->nlist = n;
}
/* the segments of the table are not needed any more */
static void vr_let_go(VReg *r, VrTab *t) {
    for (uint32_t k = 0; k < t->nseg; k++) if (!t->seg[k].reserved) vr_gone(r, t->seg[k].off, t->seg[k].len);
    t->nseg = t->ngroups = t->staged = 0; t->rows = t->live = 0; t->list_off = 0; t->npages = 0;
    vr_list_go(r, t);
}
static void vr_drop_tab(VReg *r, VrDb *d, VrTab *t) {
    vr_let_go(r, t);
    vr_touch(r, d, t);
    uint32_t k = (uint32_t)(t - d->t);
    vr_tab_free(t);
    memmove(&d->t[k], &d->t[k + 1], (size_t)(d->nt - k - 1) * sizeof *t);
    d->nt--;
}
/* pages without entries go, those behind them move up */
static void vr_squeeze(VrPage *pg, uint32_t *npg, const uint32_t *count, uint32_t *to) {
    uint32_t m = 0;
    for (uint32_t p = 0; p < *npg; p++) { to[p] = m; if (count[p]) { pg[m] = pg[p]; pg[m].n = count[p]; m++; } }
    *npg = m;
}
/* everything that changed, then the trailer. prev: the end of the state before, 0: none. On success r describes what is on the disk */
static int vr_write(VReg *r, int fd, uint64_t *pos, uint64_t prev, char *err, size_t errlen) {
    uint64_t live = 0, off;
    uint8_t *b = NULL, *dead = NULL;
    int rc = VU_E_IO;
    for (uint32_t k = 0; k < r->ndb; k++) {
        VrDb *d = &r->db[k];
        if (d->dirty) {
            uint32_t *cnt = (uint32_t *)edit_xcalloc(((size_t)d->npg + 1) * 4), *to = (uint32_t *)edit_xcalloc(((size_t)d->npg + 1) * 4);
            d->live = 0;
            for (uint32_t q = 0; q < d->nt; q++) {
                VrTab *t = &d->t[q];
                cnt[t->page]++; d->live += t->live;
                if (!t->dirty) continue;
                if (t->nseg && !t->seg) {}                            /* the list was not read, so it is the one on the disk */
                else if (t->nseg) {
                    uint8_t *e = NULL;
                    int bad = vr_put(fd, pos, "", 0, &off) || segs_save(fd, pos, t->seg, t->nseg, &e, &t->npages);
                    if (!bad) { t->list_crc = box_crc(e, (uint64_t)t->npages * PAGE_REF); bad = vr_put(fd, pos, e, (uint64_t)t->npages * PAGE_REF, &t->list_off); }
                    free(e);
                    if (bad) { free(cnt); free(to); goto io; }
                    vr_list_go(r, t);
                } else { t->list_off = 0; t->list_crc = 0; t->ngroups = 0; t->npages = 0; }
                if (t->head_new) { t->head_crc = box_crc(t->head, t->head_len); if (vr_put(fd, pos, t->head, t->head_len, &t->head_off)) { free(cnt); free(to); goto io; } }
            }
            vr_squeeze(d->pg, &d->npg, cnt, to);
            for (uint32_t q = 0; q < d->nt; q++) d->t[q].page = to[d->t[q].page];
            free(cnt); free(to);
            for (uint32_t p = 0, at = 0; p < d->npg; at += d->pg[p].n, p++) {
                if (!d->pg[p].dirty) continue;
                uint8_t e[VR_PAGE * VR_TABE] = {0};
                for (uint32_t q = 0; q < d->pg[p].n; q++) {
                    const VrTab *t = &d->t[at + q]; uint8_t *x = e + q * VR_TABE;
                    memcpy(x, t->id, 16); memcpy(x + 16, &t->no, 4); memcpy(x + 20, &t->parent, 4); memcpy(x + 24, &t->gen, 8); memcpy(x + 32, &t->rows, 8); memcpy(x + 40, &t->list_off, 8);
                    memcpy(x + 48, &t->nseg, 4); memcpy(x + 52, &t->ngroups, 4); memcpy(x + 56, &t->list_crc, 4); memcpy(x + 60, &t->head_crc, 4); memcpy(x + 64, &t->head_off, 8);
                    memcpy(x + 72, &t->head_len, 4); memcpy(x + 76, &t->npages, 4); memcpy(x + 80, &t->live, 8); memcpy(x + 88, &t->hash, 8);
                }
                d->pg[p].crc = box_crc(e, (uint64_t)d->pg[p].n * VR_TABE);
                if (vr_put(fd, pos, e, (uint64_t)d->pg[p].n * VR_TABE, &d->pg[p].off)) goto io;
            }
            if (d->head_new) { d->head_crc = box_crc(d->head, d->head_len); if (vr_put(fd, pos, d->head, d->head_len, &d->head_off)) goto io; }
            uint32_t one = 1;
            d->root_len = 64 + 16 * d->npg;
            b = (uint8_t *)edit_xcalloc(d->root_len);
            memcpy(b, "VDBR", 4); memcpy(b + 4, &one, 4); memcpy(b + 8, d->id, 16); memcpy(b + 24, &d->next_table, 4); memcpy(b + 28, &d->nt, 4); memcpy(b + 32, &d->head_off, 8); memcpy(b + 40, &d->head_len, 4);
            memcpy(b + 44, &d->head_crc, 4); memcpy(b + 48, &d->npg, 4);
            for (uint32_t p = 0; p < d->npg; p++) { memcpy(b + 64 + 16ull * p, &d->pg[p].off, 8); memcpy(b + 72 + 16ull * p, &d->pg[p].n, 4); memcpy(b + 76 + 16ull * p, &d->pg[p].crc, 4); }
            d->root_crc = box_crc(b, d->root_len);
            if (vr_put(fd, pos, b, d->root_len, &d->root_off)) goto io;
            free(b); b = NULL;
        }
        live += d->live;
    }
    {
        uint32_t *cnt = (uint32_t *)edit_xcalloc(((size_t)r->npg + 1) * 4), *to = (uint32_t *)edit_xcalloc(((size_t)r->npg + 1) * 4);
        for (uint32_t k = 0; k < r->ndb; k++) cnt[r->db[k].page]++;
        vr_squeeze(r->pg, &r->npg, cnt, to);
        for (uint32_t k = 0; k < r->ndb; k++) r->db[k].page = to[r->db[k].page];
        free(cnt); free(to);
    }
    for (uint32_t p = 0, at = 0; p < r->npg; at += r->pg[p].n, p++) {
        if (!r->pg[p].dirty) continue;
        uint8_t e[VR_PAGE * VR_DBE] = {0};
        for (uint32_t q = 0; q < r->pg[p].n; q++) {
            const VrDb *d = &r->db[at + q]; uint8_t *x = e + q * VR_DBE;
            memcpy(x, d->id, 16); memcpy(x + 16, &d->no, 4); memcpy(x + 20, &d->flags, 4); memcpy(x + 24, &d->gen, 8); memcpy(x + 32, &d->root_off, 8); memcpy(x + 40, &d->root_len, 4); memcpy(x + 44, &d->root_crc, 4);
            memcpy(x + 48, &d->live, 8); memcpy(x + 56, &d->hash, 8);
        }
        r->pg[p].crc = box_crc(e, (uint64_t)r->pg[p].n * VR_DBE);
        if (vr_put(fd, pos, e, (uint64_t)r->pg[p].n * VR_DBE, &r->pg[p].off)) goto io;
    }
    {
        WJBuf h = {0};                                               /* roots of version 1 had the dead ranges in there */
        vj_set(r->head ? r->head : (const uint8_t *)"{}", r->head ? r->head_len : 2, "dead", NULL, 0, &h);
        free(r->head);
        r->head = h.p; r->head_len = (uint32_t)h.n;
        if (vt_mark) { WJBuf m = {0}; vj_set_text(r->head, r->head_len, "ran", vt_mark, &m); free(r->head); r->head = m.p; r->head_len = (uint32_t)m.n; }
    }
    uint32_t ndead = 0;
    if (vr_spans_put(r, fd, pos, &dead, &ndead) || vr_put(fd, pos, r->head, r->head_len, &off)) goto io;
    {
        uint32_t two = 2, hc = box_crc(r->head, r->head_len), rlen = 64 + 16 * (r->npg + ndead);
        r->dead = *pos > live + VCOL_HDR_PREFIX_LEN ? *pos - live - VCOL_HDR_PREFIX_LEN : 0;      /* old registries count as well */
        b = (uint8_t *)edit_xcalloc(rlen);
        memcpy(b, "VREG", 4); memcpy(b + 4, &two, 4); memcpy(b + 8, r->id, 16); memcpy(b + 24, &r->next_db, 4); memcpy(b + 28, &r->flags, 4); memcpy(b + 32, &off, 8); memcpy(b + 40, &r->head_len, 4); memcpy(b + 44, &hc, 4);
        memcpy(b + 48, &r->dead, 8); memcpy(b + 56, &r->salt, 8);
        for (uint32_t p = 0; p < r->npg; p++) { memcpy(b + 64 + 16ull * p, &r->pg[p].off, 8); memcpy(b + 72 + 16ull * p, &r->pg[p].n, 4); memcpy(b + 76 + 16ull * p, &r->pg[p].crc, 4); }
        memcpy(b + 64 + 16ull * r->npg, dead, 16ull * ndead);
        if (vr_put(fd, pos, b, rlen, &off)) goto io;
        uint32_t rc32 = box_crc(b, rlen);
        uint8_t t[72] = {0}, pad[8] = {0};
        uint16_t ver = 5;
        uint64_t gap = (8 - *pos % 8) % 8, end = *pos + gap + 72, gen = r->gen + 1;
        /* a state that only its writer sees is not flushed: after a power cut its trailer can be there without the rest, so it must not look like one to anybody else */
        memcpy(t, vr_tail ? "VCLL" : "VCLT", 4); memcpy(t + 4, &ver, 2); memcpy(t + 8, &end, 8); memcpy(t + 16, &gen, 8); memcpy(t + 24, &prev, 8); memcpy(t + 32, &off, 8); memcpy(t + 40, &r->ndb, 4); memcpy(t + 44, &r->npg, 4); memcpy(t + 48, &ndead, 4);
        memcpy(t + 56, &rc32, 4);
        uint32_t tc = box_crc(t, 60);
        memcpy(t + 60, &tc, 4); memcpy(t + 64, vr_tail ? "TRLCVCLL" : "TRLCVCLV", 8);
        if (v9_heed.f && v9_heed.file && !vr_tail) { const V9Commit m = {gen, r->salt, 0, 0, r->ino, tc, v9_heed.again}; v9_heed.f(v9_heed.ctx, v9_heed.file, &m); }
        if (vr_team && !vr_tail) vr_team(gen, r->ino, tc);
        /* everything the trailer names is on the disk before the trailer is */
        if (vr_tail ? (gap && wall(fd, pad, gap, *pos)) || wall(fd, pad, VT_TAIL, end) || wall(fd, t, 72, end - 72) : (gap && wall(fd, pad, gap, *pos)) || v9_fsync(fd) || (vr_sure(fd, end, 1), wall(fd, t, 72, end - 72)) || v9_fsync(fd)) goto io;      /* after an error it stays held until the file is cut and closed */
        if (!vr_tail) vr_sure(fd, end, -1);
        *pos = end; r->end = end; r->gen = gen; r->ver = 2;
    }
    for (uint32_t k = 0; k < r->npg; k++) r->pg[k].dirty = 0;
    for (uint32_t k = 0; k < r->ndb; k++) {
        VrDb *d = &r->db[k];
        for (uint32_t q = 0; q < d->nt; q++) d->t[q].dirty = d->t[q].bumped = d->t[q].head_new = d->t[q].staged = 0;
        for (uint32_t q = 0; q < d->npg; q++) d->pg[q].dirty = 0;
        d->dirty = d->bumped = d->head_new = 0;
    }
    free(b); free(dead);
    return VU_OK;
io:
    rc = vu_classify(errno, NULL);
    vu_fail(err, errlen, rc, "the registry cannot be written: %s", strerror(errno));
    free(b); free(dead);
    return rc;
}

/* ================================================================ 2. a change under way */

typedef struct { char **c; uint32_t n; } VNames;
static void vnames_free(VNames *v) { for (uint32_t k = 0; k < v->n; k++) free(v->c[k]); free(v->c); v->c = NULL; v->n = 0; }
static void vn_add(void *p, const char *name) {                      /* each name once */
    VNames *v = (VNames *)p;
    for (uint32_t k = 0; k < v->n; k++) if (!strcmp(v->c[k], name)) return;
    v->c = (char **)conv_xrealloc(v->c, ((size_t)v->n + 1) * sizeof *v->c);
    v->c[v->n++] = v9_strdup(name);
}
static int vn_has(const VNames *v, const char *name) { for (uint32_t k = 0; k < v->n; k++) if (!strcmp(v->c[k], name)) return 1; return 0; }
/* keys to look for when the change is complete. parent 0: new values of the child, which must be in the other table; 1: values that went from the other table: no child may have them */
typedef struct { int kind, unit; } VPAs;
typedef struct { int parent; uint32_t db, child, up; VNames ccol, pcol; W5Map keys; VPAs *as; } VPend;      /* as: what the columns of the keys were, to show them */
typedef struct VTx {
    char *file; VReg *r; W5Lock lock_here, *lock; int own_lock;
    uint64_t base, pos; int noted;                                   /* the end of the last finished state, and where the next byte goes */
    int hold, failed, touched, to_file, normal;                       /* hold: a transaction is open, publishing is its business; to_file: nothing goes to the WAL now */
    uint64_t wal_pos; uint32_t wal_crc;
    VPend *pend; uint32_t npend;
    int left;                                                        /* old bytes are still there: somebody reads */
    int purge;                                                       /* W5_PURGE_: what a change does with the old values */
    uint32_t keep_days; int keep_keys;                               /* of the handle (VdbOpt), vdb_keep_days */
    int moves;                                                       /* a checkpoint that was asked for: nothing is new */
    int told;                                                        /* a commit was made: the replicas are told once the lock is gone */
    VLive *live;                                                     /* a transaction that changes tables */
    FecKept *fec; uint8_t fec_pct;                                   /* the repair bytes of a plain file, which go off while it is changed */
    int later; uint64_t flush;                                       /* later: who began this flushes the WAL up to flush after the lock is gone */
    int team;                                                        /* it may share its flushes with others (VTeam): who began it waits for them */
    struct VTeam *with, *mine;                                       /* with: the states of others are below this one and not published yet. mine: the commit of this change is one of those */
} VTx;
/* ---- ONE SET OF FLUSHES FOR MANY COMMITS, without a WAL. A commit has to flush what it wrote, then the trailer, and all of that under the writers' lock. So when threads of the same program wait for
 * the lock already, a commit only writes its state in the way of a transaction that changes tables (VLive): nobody sees it, and the note in path.lock names the state before the first of them. The lock
 * goes to the next thread together with it. The last one publishes for all, and only then is anybody told that the commit is made. If that fails, none of them is made; a crash leaves the state before */
#define TEAM_MOST 64u                                                /* so many, so many bytes and so many ms: other programs wait as well */
#define TEAM_BYTES (16u << 20)
#define TEAM_ROWS 100000u                                            /* a larger change commits on its own */
#define TEAM_MS 50.0
typedef struct VTeam {
    VLive live; char *file; uint32_t refs, n; double since; int done, rc; char why[300];
    struct { void (*f)(void *ctx, const char *file, const V9Commit *c); void *ctx; } heed[TEAM_MOST]; uint32_t nheed;      /* who wants to hear which commit it is. They wait, so ctx is there */
    pthread_cond_t cond;
} VTeam;
static pthread_mutex_t team_mu = PTHREAD_MUTEX_INITIALIZER;
static __thread VTeam *team_out;                                      /* vt_publish_now: it publishes for these */
static __thread int vt_team;                                          /* the change that is opened next may share its flushes */
static void team_let(VTeam *t) {
    pthread_mutex_lock(&team_mu); const int last = !--t->refs; pthread_mutex_unlock(&team_mu);
    if (last) { pthread_cond_destroy(&t->cond); free(t->file); free(t); }
}
static void team_done(VTeam *t, int rc, const char *why) {            /* whoever had the state gives it up */
    pthread_mutex_lock(&team_mu); t->done = 1; t->rc = rc; snprintf(t->why, sizeof t->why, "%s", why ? why : ""); pthread_cond_broadcast(&t->cond); pthread_mutex_unlock(&team_mu);
    team_let(t);
}
static int team_wait(VTeam *t, char *err, size_t errlen) {
    pthread_mutex_lock(&team_mu); while (!t->done) pthread_cond_wait(&t->cond, &team_mu); const int rc = t->rc; pthread_mutex_unlock(&team_mu);
    if (rc) vu_fail(err, errlen, rc, "this commit and those that were to be written with it are not made: %s", t->why);
    team_let(t); return rc;
}
static void team_settle(VTx *x, W5Lock *l);
static __thread VTx *vt_tx;

static int vt_inside(const char *path) { size_t n = strcspn(path, "\x1f"); return vt_tx && strlen(vt_tx->file) == n && !memcmp(vt_tx->file, path, n); }
static void vt_pend_free(VTx *x) {
    for (uint32_t k = 0; k < x->npend; k++) { vnames_free(&x->pend[k].ccol); vnames_free(&x->pend[k].pcol); free(x->pend[k].as); w5map_free(&x->pend[k].keys); }
    free(x->pend); x->pend = NULL; x->npend = 0;
}
/* Who reads holds one of two files shared. A writer takes each of them alone for an instant (vt_alone), after its new state is on the disk. If it is stopped in that instant (SIGSTOP, a debugger,
 * a frozen container), the readers that come then take the other file: they find the new state, which names nothing that this writer wipes, and the writers after it see them there */
#define READERS_MS 20
static const char *const vt_reader_file[2] = {".readers", ".readers.next"};
static int vt_readers(const char *path) {
    char *f = vt_file(path);
    if (vr_plain(f)) { free(f); return -1; }                         /* nobody overwrites what it holds */
    char *l[2] = {vu_join(f, vt_reader_file[0]), vu_join(f, vt_reader_file[1])};
    int got = -1, rc = LK_BUSY, e = EAGAIN;
    const double end = mono_now() + LOCK_READ_MS / 1000.0;
    for (int k = 0; rc == LK_BUSY && (!k || mono_now() < end); k ^= 1) {
        int fd = v9_open(l[k], (O_RDWR | O_CREAT | O_CLOEXEC) | O_BINARY, 0644);
        if (fd < 0) fd = v9_open(l[k], (O_RDONLY | O_CLOEXEC) | O_BINARY);      /* it belongs to another user, who may write */
        V9Stat st;
        if (fd < 0 && k) continue;                                   /* only the first one, then */
        if (fd < 0) { rc = errno != ENOENT && !v9_stat(l[k], &st) ? LK_STOP : LK_SYS; e = EACCES; break; }      /* LK_SYS: no such file can be made: a folder nobody writes to, so nobody overwrites anything either */
        rc = lock_shared(fd, READERS_MS);
        if (!rc && !same_file(fd, l[k])) { rc = LK_BUSY; k ^= 1; }   /* it was taken away in between: the same name again */
        if (rc) v9_close_fd(fd); else { got = fd; beside_note(f, 0); }
    }
    free(f); free(l[0]); free(l[1]);
    if (rc && rc != LK_SYS) { errno = e; return -2; }
    return got;
}
/* Where the system has locks on single bytes that belong to an open file, a reader does not hold the file but the byte whose number is the end of the state it reads. Such an end is never used
 * twice, so a writer knows for each dead range whether somebody can still need it, and one long reader keeps back only what lies before the end of its own state */
#define READ_AT LINE_AT
#if !defined(_WIN32) && defined(F_OFD_SETLK)
static int read_held(int fd, uint64_t from, uint64_t n, uint64_t *end) {      /* 1: somebody reads a state that ends in [from, from + n); n 0: anywhere from there on */
    struct flock f; memset(&f, 0, sizeof f);
    f.l_type = F_WRLCK; f.l_whence = SEEK_SET; f.l_start = (off_t)(READ_AT + from); f.l_len = (off_t)n;
    if (fcntl(fd, F_OFD_GETLK, &f)) { *end = from + (n ? n - 1 : 0); return 1; }      /* not known: as if */
    if (f.l_type == F_UNLCK) return 0;
    *end = (uint64_t)f.l_start > READ_AT + from ? (uint64_t)f.l_start - READ_AT : from;
    return 1;
}
/* -> a handle that says: somebody reads the state that ends at *end. -1: not possible here, vt_readers does it */
static int vt_reader_at(const char *file, uint64_t *ino, uint64_t *end) {
    int fd = v9_open(file, (O_RDONLY | O_CLOEXEC) | O_BINARY), l = -1, ok = 0;
    V9Stat st;
    if (fd < 0) return -1;
    if (!v9_fstat(fd, &st)) {
        char *f = vu_join(file, vt_reader_file[0]);
        *ino = (uint64_t)st.st_ino;
        for (int k = 0; k < 5 && !ok; k++) {
            if (!(*end = vr_end(fd, file)) || *end >= READ_AT - 1) break;
            if ((l = v9_open(f, (O_RDWR | O_CREAT | O_CLOEXEC) | O_BINARY, 0644)) < 0 && (l = v9_open(f, (O_RDONLY | O_CLOEXEC) | O_BINARY)) < 0) break;
            if (line_lock(l, READ_AT + *end, 1, 0)) { v9_close_fd(l); l = -1; if (!lock_would() && errno != EACCES) break; v9_sleep_ms(0); continue; }      /* it is just being taken away */
            beside_note(file, 0);
            ok = same_file(l, f) && vr_end(fd, file) == *end;                           /* still the state: a writer that ends it from here on finds this lock */
            if (!ok) { v9_close_fd(l); l = -1; }
        }
        free(f);
    }
    v9_close_fd(fd);
    return ok ? l : -1;
}
#else
static int read_held(int fd, uint64_t from, uint64_t n, uint64_t *end) { (void)fd; (void)from; (void)n; (void)end; return 0; }
static int vt_reader_at(const char *file, uint64_t *ino, uint64_t *end) { (void)file; (void)ino; (void)end; return -1; }
#endif
/* Dead ranges that begin before *keep may still be read. cur: the end of the state on the disk; who reads that one needs no dead range, unless changes in the WAL (wal) made some since.
 * *other: somebody reads any other state, also one of a file that had this name before. -> 0: somebody reads and does not say what. The caller has the writers' lock and its state is on the disk */
static int vt_keep(const char *file, uint64_t cur, int wal, uint64_t *keep, int *other) {
    int known = 1;
    *keep = 0; *other = 0;
    for (int k = 0; k < 2 && known; k++) {
        char *l = vu_join(file, vt_reader_file[k]);
        int fd = v9_open(l, (O_RDWR | O_CLOEXEC) | O_BINARY);
        known = fd >= 0 ? !VCOL_FLOCK(fd, 1, "readers") : errno == ENOENT;
        if (fd >= 0) {
            if (known) VCOL_FUNLOCK(fd);
            uint64_t e, to = cur + (wal != 0);
            for (uint64_t from = 1; known && from < to && read_held(fd, from, to - from, &e); from = e + 1) if (e > *keep) *keep = e;
            *other |= *keep != 0 || (known && read_held(fd, cur + 1, 0, &e));
            v9_close_fd(fd);
        }
        free(l);
    }
    return known;
}
/* -> 1: nobody reads. The caller has the writers' lock */
static int vt_alone(const char *file) {
    int alone = 1;
    for (int k = 0; k < 2 && alone; k++) {
        char *l = vu_join(file, vt_reader_file[k]);
        int fd = v9_open(l, (O_RDWR | O_CLOEXEC) | O_BINARY);
        alone = fd >= 0 ? !VCOL_FLOCK(fd, 1, "readers") : errno == ENOENT;
        if (fd >= 0) { uint64_t e; if (alone) { VCOL_FUNLOCK(fd); alone = !read_held(fd, 0, 0, &e); } v9_close_fd(fd); }
        free(l);
    }
    return alone;
}
static int vr_note_waits(const char *file) {
    uint64_t size, gen; V9Stat st; uint8_t t[72];
    if (!vr_note_get(file, &size, &gen)) return 0;
    const int fd = v9_open(file, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return errno != ENOENT;
    const uint64_t n = v9_fstat(fd, &st) ? 0 : w5_seal_start_fd(fd, (uint64_t)st.st_size);
    const int whole = n >= 72 && v9_pread(fd, t, 72, n - 72) == 72 && vr_ends(t, n);
    v9_close_fd(fd);
    return !whole;
}
/* the caller has the writers' lock. 1: <file>.wal is of no state any more, and no commit stands in it */
static int vt_wal_idle(const char *file) {
    char *w = vu_join(file, ".wal"), e[200]; V9Stat st; int idle = !v9_stat(w, &st) && st.st_size <= VWL_HEAD;
    free(w);
    if (!idle) return 0;
    const int code = vt_code; const VSnap *snap = vt_snap; vt_snap = NULL;
    VReg *r = vr_is(file) ? vr_load(file, 0, e, sizeof e) : NULL;
    idle = r && !r->salt;
    vr_free(r); vt_snap = snap; vt_code = code;
    return idle;
}
/* a state to read from without a change: nothing it names is overwritten before vr_free */
static VReg *vr_look(const char *file, char *err, size_t errlen) {
    for (int k = 0; k < 5 && !vt_snap; k++) {
        uint64_t ino, end;
        const int at = vt_reader_at(file, &ino, &end);
        if (at < 0) break;
        VReg *r = vr_load(file, 0, err, errlen);
        if (r && r->end == end && r->ino == ino) { r->rfd = at; return r; }
        vr_free(r); v9_close_fd(at);
    }
    int fd = vt_readers(file);
    if (fd == -2) { VU_SYS(file); return NULL; }
    VReg *r = vr_load(file, 0, err, errlen);
    if (r) r->rfd = fd; else if (fd >= 0) v9_close_fd(fd);
    return r;
}
static int vt_reload(VTx *x, char *err, size_t errlen) {
    const int in = x->live && x->live->at.end; const VSnap *was = vt_snap;
    vr_free(x->r);
    if (in) vt_snap = &x->live->at;
    x->r = vr_load(x->file, 1, err, errlen);
    vt_snap = was;
    if (!x->r) return VU_E_CORRUPT;
    x->base = x->pos = x->r->end;
    x->wal_pos = x->r->wal_end; x->wal_crc = x->r->wal_crc;
    x->to_file = x->touched = x->noted = 0;
    if (in) x->to_file = x->noted = 1;
    return VU_OK;
}
/* under the lock: what a writer that died left behind goes */
static int vt_clean(VTx *x, char *err, size_t errlen) {
    V9Stat st;
    if (x->r->plain) return VU_OK;                                   /* the mark of the file said it when the lock was taken (mark_mend) */
    if (v9_fstat(x->r->fd, &st)) return VU_SYS(x->file);
    if ((uint64_t)st.st_size > x->r->end && VCOL_LOG_ON(VCOL_SUB_WAL, VCOL_LVL_WARN)) {
        const vcol_kv kv[2] = {{"path", VCOL_KV_NAME, {.s = x->file}}, {"bytes", VCOL_KV_U64, {.u = (uint64_t)st.st_size - x->r->end}}};
        vcol_log_fields_at(VCOL_LVL_WARN, VCOL_SUB_WAL, __FILE__, __LINE__, __func__, "a writer did not finish; what it left behind the last commit is saved in a rescue file and cut off", kv, 2);
    }
    if ((uint64_t)st.st_size > x->r->end) {                          /* saved first: nobody can say what was in it once it is gone */
        char *part = NULL;
        const int rc = vrc_save(x->file, x->r->fd, x->r->end, (uint64_t)st.st_size, x->r->gen, VRC_FROM_DB, &part, err, errlen);
        free(part);
        if (rc) return rc;
        if (v9_ftruncate(x->r->fd, x->r->end) || v9_fsync(x->r->fd)) return VU_SYS(x->file);
    }
    vr_note_done(x->file);
    if (x->r->walfd >= 0) {
        if (x->r->wal_new) { char *a = vu_join(x->file, ".wal.new"), *b = vu_join(x->file, ".wal"); int bad = v9_rename_replace(a, b); free(a); free(b); if (bad) return VU_SYS(x->file); x->r->wal_new = 0; }
        if (!v9_fstat(x->r->walfd, &st) && (uint64_t)st.st_size > x->r->wal_end) {
            char *part = NULL;
            const int rc = vrc_save(x->file, x->r->walfd, x->r->wal_end, (uint64_t)st.st_size, x->r->gen, VRC_FROM_WAL, &part, err, errlen);
            free(part);
            if (rc) return rc;
            if (v9_ftruncate(x->r->walfd, x->r->wal_end)) return VU_SYS(x->file);
        }
    }
    return VU_OK;
}
static int vt_open(const char *file, W5Lock *l, int own, VTx **out, char *err, size_t errlen) {
    VTx *x = (VTx *)edit_xcalloc(sizeof *x);
    x->file = v9_strdup(file); x->lock = l; x->own_lock = own;
    x->live = vt_live;
    int rc = vt_reload(x, err, errlen);
    if (!rc && !(x->live && x->live->at.end)) rc = vt_clean(x, err, errlen);
    if (rc) { vr_free(x->r); free(x->file); free(x); return rc; }
    vt_tx = *out = x; w5_scratch = 1;
    return VU_OK;
}
static void vt_cut(VTx *x) {                                         /* back to the last finished state */
    if (!x->r) return;
    if (x->r->plain) { pt_cut(x); return; }
    if (x->live && x->live->at.end) { if (x->pos != x->base && v9_ftruncate(x->r->fd, x->base + VT_TAIL)) x->live->lost = 1; return; }      /* the state before this step stays */
    if (x->pos != x->base || x->noted) { if (!v9_ftruncate(x->r->fd, x->base) && !v9_fsync(x->r->fd) && x->noted) vr_note_done(x->file); }
    if (x->r->walfd >= 0 && x->wal_pos != x->r->wal_end) { if (v9_ftruncate(x->r->walfd, x->r->wal_end)) {} }
}
static void vt_close(VTx *x) {                                       /* without publish: nothing happened */
    vt_cut(x);
    vt_pend_free(x);
    if (vt_tx == x) { vt_tx = NULL; w5_scratch = 0; }
    vr_free(x->r); free(x->file); free(x);
}
/* The writers' lock and no other: readers are not kept out, however long the change takes. They find the last finished state (vr_end), and see when it moved on (vr_mark) */
static int vt_take_lock(const char *file, W5Lock *l, char *err, size_t errlen) {
    if (!seal_pass) {                                                /* asked again behind the lock: nobody can seal the file then */
        seal_pass++;
        int no = vt_take_lock(file, l, err, errlen);
        seal_pass--;
        if (!no && vr_sealed(file)) { w5box_unlock(l); no = vu_fail(err, errlen, VU_E_PERM, SEAL_SAYS, file); }
        return no;
    }
    l->fd = -1;
    l->mutex = lock_given; lock_given = -1;
    if (l->mutex >= 0) {
        char *lp = vu_join(file, ".lock");
        int same = same_file(l->mutex, lp);
        free(lp);
        if (same) return VU_OK;
        v9_close_fd(l->mutex); l->mutex = -1;
        return vu_fail(err, errlen, VU_E_CONFLICT, "%s.lock was removed while a transaction held it: begin again", file);
    }
    int rc = lock_writers(file, vt_wait_ms ? vt_wait_ms : LOCK_MS, &l->mutex);
    if (!rc) { const int m = vun_mend(file, err, errlen); if (m < 0) w5box_unlock(l); return m < 0 ? m : VU_OK; }
    l->mutex = -1;
    if (rc == LK_SYS && vfi_is(file)) return vu_fail(err, errlen, VU_E_PERM, "%s lies in another file: here it is only read", file);
    if (rc == LK_SYS) return VU_SYS(file);
    return rc == LK_BUSY ? vu_fail(err, errlen, VU_E_BUSY, "another writer is changing this file") : vu_fail(err, errlen, VU_E_OTHER, "waiting for another writer was cancelled");
}
static int vt_lock(const char *path, W5Lock *l, char *err, size_t errlen) {
    if (vt_inside(path)) return 0;                                   /* l stays without a lock: the change that is open has it */
    if (vt_tx) return box_fail(err, errlen, "a change of another database file is open in this thread");
    char *f = vt_file(path);
    VTx *x;
    const int plain = !vr_is(f) && vr_plain(f);
    LockTurn turn; turn.with = NULL; const int team = vt_team && !plain && !vt_live && lock_given < 0;
    if (team) turn_in(&turn, f);
    int rc = plain ? lock_both(f, l, vt_wait_ms ? vt_wait_ms : LOCK_MS, err, errlen) ? vu_classify(0, err) : VU_OK : vt_take_lock(f, l, err, errlen);
    if (lock_turn) turn_out(&turn);                                  /* it did not come as far as waiting */
    VTeam *with = (VTeam *)turn.with;
    if (with) {                                                      /* the states of others come along: whatever becomes of this change, they are published or taken back */
        char e[300] = "";
        if (!rc) { vt_live = &with->live; if (vt_open(f, l, 0, &x, e, sizeof e)) { w5box_unlock(l); rc = vu_fail(err, errlen, VU_E_IO, "%s", e); } else x->with = with; vt_live = NULL; }
        if (rc) { team_done(with, VU_E_IO, err && *err ? err : "the lock was lost"); with = NULL; }
    }
    if (!rc && may_go(f, VCOL_MAY_WRITE, err, errlen)) { w5box_unlock(l); rc = VU_E_PERM; }
    if (rc) vt_code = rc;
    if (!rc && !with && vt_open(f, l, 0, &x, err, errlen)) { w5box_unlock(l); rc = -1; }
    if (!rc) x->team = team;
    if (!rc && x->r->plain && !x->r->named && !vt_unnamed) {
        w5box_unlock(l);                                             /* closes x too */
        rc = vt_code = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s holds one table and no list of tables: change it by the path of the file alone", f);
    }
    free(f);
    return rc ? -1 : 0;
}
/* A commit of this thread that its replicas have not been told of. Who ends a command asks for the answer (vt_leave); w5box_unlock tells them for all others */
static __thread struct { char *file; uint64_t gen, txn; int asked; } vt_sent;
static void vt_unlock(W5Lock *l) {
    VTx *x = vt_tx;
    if (!x || x->lock != l) return;
    if (x->with) team_settle(x, l);
    if (x->told && x->r) {
        hst_due_set(x->file);
        free(vt_sent.file); vt_sent.file = v9_strdup(x->file); vt_sent.gen = x->r->gen;
        vt_sent.txn = x->r->walfd >= 0 && x->r->wal_txn > x->r->wal_first ? x->r->wal_txn - 1 : 0;
    }
    vt_close(x);
}
static int vt_tell(char *err, size_t errlen) {                       /* no lock is held */
    char *f = vt_sent.file;
    if (!f) return VU_OK;
    vt_sent.file = NULL;
    const int rc = vrep_committed(f, vt_sent.gen, vt_sent.txn, err, errlen);
    free(f);
    return rc;
}
static void vt_tell_log(void) {                                      /* the change came through a function that knows only 0 and -1, and it is made */
    char e[300];
    if (!vt_sent.asked && vt_tell(e, sizeof e)) VCOL_LOG_WARN(VCOL_SUB_DB, "%s", e);
}
static void vt_hold(const char *path, int more) { if (vt_inside(path)) vt_tx->hold += more; }
static void vt_undo(const char *path) {
    if (!vt_inside(path)) return;
    VTx *x = vt_tx;
    char e[8];
    if (x->hold) { x->failed = 1; return; }                          /* the whole transaction goes back */
    vt_cut(x); vt_pend_free(x);
    if (vt_reload(x, e, sizeof e)) x->failed = 1;
}
/* before the first byte goes behind the end */
static int vt_ready(VTx *x, char *err, size_t errlen) {
    if (x->noted) return VU_OK;
    if (vr_note_put(x->file, x->base, x->r->gen)) return VU_SYS(x->file);
    x->noted = 1;
    return VU_OK;
}
static int vt_copy(int from, uint64_t at, uint64_t n, int to, uint64_t *pos, uint64_t *off) {
    uint64_t cap = n < (1u << 20) ? n : 1u << 20, done = 0;
    uint8_t *b = (uint8_t *)edit_xcalloc((size_t)cap + 1);
    int rc = vr_put(to, pos, b, 0, off);
    while (!rc && done < n) { uint64_t k = n - done < cap ? n - done : cap; rc = fec_read_all(from, b, k, at + done) || wall(to, b, k, *pos) ? -1 : 0; *pos += rc ? 0 : k; done += k; }
    free(b);
    return rc;
}
/* what is in the WAL, finished or staged, goes into the file: from here on this change is one of the file itself */
static int vt_to_file(VTx *x, char *err, size_t errlen) {
    VReg *r = x->r;
    if (x->to_file) return VU_OK;
    x->to_file = 1;
    if (r->plain) return pt_ready(x, err, errlen);
    if (r->walfd < 0) return VU_OK;
    int rc = vt_ready(x, err, errlen);
    for (uint32_t k = 0; k < r->ndb && !rc; k++) for (uint32_t q = 0; q < r->db[k].nt && !rc; q++) {
        VrTab *t = &r->db[k].t[q];
        for (uint32_t z = 0; t->segs_in && z < t->nseg && !rc; z++) {
            if (!t->seg[z].reserved) continue;
            if (vt_copy(r->walfd, t->seg[z].off, t->seg[z].len, r->fd, &x->pos, &t->seg[z].off)) rc = VU_SYS(x->file);
            else { t->seg[z].reserved = 0; t->dirty = r->db[k].dirty = 1; r->db[k].pg[t->page].dirty = 1; r->pg[r->db[k].page].dirty = 1; }
        }
    }
    x->touched = 1;                                                  /* there is something to publish */
    return rc;
}
/* a new, empty WAL as path.wal.new */
static int vwl_make(const char *file, const VReg *r, uint64_t salt, char *err, size_t errlen) {
    char *p = vu_join(file, ".wal.new");
    int fd = v9_open(p, (O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC) | O_BINARY, 0644), rc = VU_OK;
    uint8_t h[VWL_HEAD] = {0};
    uint32_t one = 1; uint64_t gen = r->gen + 1, first = r->wal_txn + 1;
    memcpy(h, "VWL5", 4); memcpy(h + 4, &one, 4); memcpy(h + 8, r->id, 16); memcpy(h + 24, &salt, 8); memcpy(h + 32, &gen, 8); memcpy(h + 48, &first, 8);
    uint32_t c = box_crc(h, 60); memcpy(h + 60, &c, 4);
    if (fd < 0 || wall(fd, h, VWL_HEAD, 0) || v9_fsync(fd)) rc = VU_SYS(p);
    if (fd >= 0) v9_close_fd(fd);
    if (!rc) { char *dir = vu_dir_of(file); v9_fsync_dir(dir); free(dir); }
    free(p);
    return rc;
}
/* overwrites with zeros, the start of the range last: a range whose first bytes are zero is done */
static int vt_wipe(int fd, uint64_t off, uint64_t len) {
    static const uint8_t z[1 << 16];
    for (uint64_t n = len; n;) { uint64_t k = n % sizeof z ? n % sizeof z : sizeof z; n -= k; if (!n && k < len && v9_fsync(fd)) return -1; if (wall(fd, z, k, off + n)) return -1; }
    return 0;
}
static int vt_wiped(int fd, const VrSpan *g) { uint8_t b[32]; uint64_t n = g->len < 32 ? g->len : 32; if (fec_read_all(fd, b, n, g->off)) return 0; for (uint64_t k = 0; k < n; k++) if (b[k]) return 0; return 1; }
/* what of a dead range is behind everything that somebody may still read */
static int vt_free_part(const VrSpan *g, uint64_t keep, VrSpan *part) {
    *part = *g;
    if (g->off >= keep) return 1;
    if (g->off + g->len <= keep) return 0;
    part->off = keep; part->len = g->off + g->len - keep;
    return 1;
}
static int vt_part_wiped(int fd, const VrSpan *g, int whole) {       /* a part can have grown at its end since it was wiped */
    if (whole || g->len <= 32) return vt_wiped(fd, g);
    const VrSpan last = {.off = g->off + g->len - 32, .len = 32};
    return vt_wiped(fd, g) && vt_wiped(fd, &last);
}
/* Dead bytes and an old WAL lose their values as soon as nobody reads them, step by step: a reader keeps back what its own state names, and nothing that came after it. Whoever begins to read
 * now finds the state on the disk, which names none of these bytes, and no other writer is here meanwhile. So readers do not wait for the wiping, even when it is stopped */
static void vt_erase(VTx *x, int old_wal) {
    VReg *r = x->r; uint64_t keep; int other, bad = 0, did = 0;
    x->left = 0;
    if (!r->ngone && old_wal < 0) return;
    if (!vt_keep(x->file, r->end, r->walfd >= 0 && r->wal_end > VWL_HEAD, &keep, &other)) {
        x->left = old_wal >= 0;
        for (uint32_t k = r->ngone; k-- > 0 && !x->left;) x->left = !vt_wiped(r->fd, &r->gone[k]);
        return;
    }
    for (uint32_t k = 0; k < r->ngone && !bad; k++) {
        VrSpan g;
        if (r->gone[k].off < keep && !vt_wiped(r->fd, &r->gone[k])) x->left = 1;
        if (vt_free_part(&r->gone[k], keep, &g) && !vt_part_wiped(r->fd, &g, r->gone[k].off >= keep)) { bad = vt_wipe(r->fd, g.off, g.len); did = 1; }
    }
    if ((did && v9_fsync(r->fd)) || bad) x->left = 1;
    V9Stat st;
    if (old_wal >= 0 && !v9_fstat(old_wal, &st) && st.st_size > 0) { if (other) x->left = 1; else if (vt_wipe(old_wal, 0, (uint64_t)st.st_size) || v9_fsync(old_wal)) x->left = 1; }
}
static int vt_references(VTx *x, char *err, size_t errlen);
/* One flush for many commits: a commit is written under the writers' lock and flushed after it was given back. Threads that wait for the same WAL stand at one mutex; who gets
 * it flushes all that was written so far, and the next ones find their bytes on the disk already. A flush that failed is never tried again: what it left is not known */
typedef struct VFlush { uint64_t salt, want, done; int refs, bad; pthread_mutex_t mu; struct VFlush *next; } VFlush;
static VFlush *vf_all;
static pthread_mutex_t vf_mu = PTHREAD_MUTEX_INITIALIZER;
#ifndef _WIN32
static void vf_forked(void) { pthread_mutex_init(&vf_mu, NULL); pthread_mutex_init(&vw_mu, NULL); memset(vw_seen, 0, sizeof vw_seen); pthread_mutex_init(&ov_sort_lock, NULL); vf_all = NULL; }      /* another thread of the parent may have held them; it does not exist here. The list is lost, a few bytes */
static void vf_watch(void) { pthread_atfork(NULL, NULL, vf_forked); }
static void lib_fork_watch(void) { static pthread_once_t once = PTHREAD_ONCE_INIT; pthread_once(&once, vf_watch); }
#else
static void lib_fork_watch(void) {}
#endif
static int vf_failed(uint64_t salt) { int bad = 0; VCOL_LOCK(&vf_mu, "wal flushes"); for (VFlush *f = vf_all; f; f = f->next) bad |= f->salt == salt && f->bad; VCOL_UNLOCK(&vf_mu); return bad; }
static int vf_sync(int fd) { vcol_timer t = vlog_clock(VCOL_OP_WAL_FLUSH); int rc = v9_fsync(fd); vcol_latency_end(&t, rc != 0); return rc; }
static int vf_flush(int fd, uint64_t salt, uint64_t to) {            /* -> 0 when everything before to is on the disk */
    VCOL_LOCK(&vf_mu, "wal flushes");
    VFlush *f = vf_all;
    while (f && f->salt != salt) f = f->next;
    if (!f) { f = (VFlush *)edit_xcalloc(sizeof *f); f->salt = salt; pthread_mutex_init(&f->mu, NULL); f->next = vf_all; vf_all = f; }
    f->refs++;
    if (to > f->want) f->want = to;
    VCOL_UNLOCK(&vf_mu);
    VCOL_LOCK(&f->mu, "wal flush");
    if (!f->bad && f->done < to) {
        VCOL_LOCK(&vf_mu, "wal flushes"); uint64_t all = f->want; VCOL_UNLOCK(&vf_mu);
        int bad = vf_sync(fd) != 0;
        VCOL_LOCK(&vf_mu, "wal flushes"); if (bad) f->bad = 1; else f->done = all; VCOL_UNLOCK(&vf_mu);
    }
    int rc = f->done >= to ? 0 : -1;
    VCOL_UNLOCK(&f->mu);
    VCOL_LOCK(&vf_mu, "wal flushes");
    if (!--f->refs && !f->bad) { VFlush **p = &vf_all; while (*p != f) p = &(*p)->next; *p = f->next; pthread_mutex_destroy(&f->mu); free(f); }
    VCOL_UNLOCK(&vf_mu);
    return rc;
}
static void vt_counted(VTx *x, int commit) {                         /* what this state of the file added to the numbers of the log */
    if (vlog_on()) { if (commit && !x->moves) vcol_count_add(VCOL_COUNT_COMMITS, 1); if (x->r->freed) vcol_count_add(VCOL_COUNT_DEAD_BYTES, x->r->freed); }
    x->r->freed = 0;
}
static int vt_publish_live(VTx *x, char *err, size_t errlen) {       /* a state that only the transaction sees */
    VReg *r = x->r; VLive *v = x->live; int rc;
    if ((rc = vrep_may_write(x->file, err, errlen)) || (rc = vt_to_file(x, err, errlen)) || (rc = vt_ready(x, err, errlen))) return rc;
    if (!v->at.end) v->first = x->base;
    if (r->walfd >= 0) { v->wal = r->walfd; r->walfd = -1; }
    r->salt = 0; r->wal_end = 0;
    vr_tail = 1;
    rc = vr_write(r, r->fd, &x->pos, v->first, err, errlen);
    vr_tail = 0;
    if (rc) return rc;
    v->at = (VSnap){v->at.file, r->ino, r->end, 0, 0, 0};
    x->base = x->pos; x->touched = 0; x->wal_pos = 0;
    return VU_OK;
}
/* Before a checkpoint: the small segments of a table become larger ones, read from the WAL (table/join.c). Without this every appended row would go into the file as an image of
 * its own, some KB each. -> 0, or an error: then the state in memory is not to be used any more */
#define VT_TIDY_AT 8u                                                /* loose segments of a table, as without a WAL (table/edit.c) */
static int join_small(const char *path, const W5Trailer *t, const W5Write *w, uint8_t pct, int *did, char *err, size_t errlen);      /* table/join.c */
static int vt_opts(const char *path, W5Write *w, char *err, size_t errlen);
static __thread int vt_tidies;                                       /* 1: vt_join is called from here */
static int vt_tidy(VTx *x, char *err, size_t errlen) {
    VReg *r = x->r;
    int rc = VU_OK;
    if (vt_tx != x || x->to_file || x->live || r->plain || r->walfd < 0) return VU_OK;
    for (uint32_t k = 0; k < r->ndb && !rc; k++) for (uint32_t q = 0; q < r->db[k].nt && !rc; q++) {
        VrTab *t = &r->db[k].t[q];
        uint32_t in_log = 0, loose = 0; int other = 0;
        for (uint32_t z = 0; t->segs_in && z < t->nseg; z++) { in_log += t->seg[z].reserved != 0; other |= t->seg[z].flags != 0; loose += t->seg[z].row_start != 0; }
        if (!in_log || other || loose < VT_TIDY_AT * (t->ngroups ? t->ngroups : 1)) continue;
        char e[256] = "";
        if (vr_db_in(r, &r->db[k], e, sizeof e) || vr_head(r, t, e, sizeof e)) continue;      /* names are read when somebody asks for them */
        char *a = vdb_address(x->file, r->db[k].name, t->name);
        W5Trailer now; W5Write w; int did = 0;
        w5_write_defaults(&w);
        /* what goes wrong before the list of the table is touched is no error: the images go into the file one by one */
        if (a && !vt_opts(a, &w, e, sizeof e) && !vt_trailer(a, &now, e, sizeof e)) {
            vt_tidies = 1;
            if (join_small(a, &now, &w, 0, &did, err, errlen)) rc = VU_E_OTHER;
            vt_tidies = 0;
            w5box_trailer_free(&now);
        }
        free(a);
    }
    return rc;
}
int vhs_is(const char *path);                                         /* utils/history/history.c */
static int team_joins(VTx *x);
static int team_join(VTx *x, char *err, size_t errlen);
static __thread int td_wal_left;                                      /* the last commit of this thread stands in the WAL: db/tidy.c moves it when database.checkpointSeconds are over */
static int vt_publish_as(VTx *x, int close_wal, char *err, size_t errlen) {
    VReg *r = x->r;
    int rc = x->failed ? vu_fail(err, errlen, VU_E_OTHER, "an earlier step of this change failed") : vt_references(x, err, errlen), done = 0;
    vt_pend_free(x);
    if (rc || (!x->touched && !(close_wal && r->salt))) return rc;
    vt_saved++;
    if (x->touched && !x->moves) hst_due_set(x->file);               /* before anybody can see it: others wait for its entry */
    if (r->plain) { if (v9_heed.f) v9_heed.f(v9_heed.ctx, x->file, NULL); return pt_publish(x, err, errlen); }
    if (!close_wal && team_joins(x)) return team_join(x, err, errlen);
    if (x->with) x->with->live.last = 1;                             /* nobody else waits: this one publishes for all */
    if (x->live && !x->live->last) return vt_publish_live(x, err, errlen);
    if ((rc = vrep_may_write(x->file, err, errlen))) return rc;       /* a replica changes only by what the primary sends */
    int news = x->touched;
    if (vt_mark && x->touched && (rc = vt_to_file(x, err, errlen))) return rc;      /* the head is in the file, not in the WAL */
    if (!x->to_file && x->wal_pos != r->wal_end) {                   /* all of it is in the WAL: the record that makes it count, and one flush */
        if (vf_failed(r->salt)) return vu_fail(err, errlen, VU_E_IO, "%s.wal could not be flushed before: close the database and look at the disk", x->file);
        WJBuf p = {0};
        for (uint32_t k = 0; k < r->ndb; k++) for (uint32_t q = 0; q < r->db[k].nt; q++) {
            VrDb *d = &r->db[k]; VrTab *t = &d->t[q];
            if (!t->staged) continue;
            uint8_t e[VWL_TAB] = {0}; uint32_t n = (uint32_t)t->staged;
            memcpy(e, &d->no, 4); memcpy(e + 4, &t->no, 4); memcpy(e + 8, &t->rows, 8); memcpy(e + 16, &t->gen, 8); memcpy(e + 24, &d->gen, 8); memcpy(e + 32, &t->ngroups, 4); memcpy(e + 36, &n, 4);
            wjb_put(&p, e, VWL_TAB);
        }
        uint8_t h[VWL_REC] = {0};
        h[0] = 5; memcpy(h + 8, &r->wal_txn, 8); memcpy(h + 16, &p.n, 8);
        uint32_t c = vwl_crc(r->salt, x->wal_crc, h, p.p, p.n, NULL, 0);
        memcpy(h + 4, &c, 4);
        if (v9_heed.f) { const V9Commit m = {r->gen, r->salt, r->wal_txn, x->wal_pos, r->ino, c, 0}; v9_heed.f(v9_heed.ctx, x->file, &m); }
        const uint64_t to = x->wal_pos + VWL_REC + p.n; const int ask = !x->normal && !x->later;
        if (ask) vr_sure(r->walfd, to, 1);
        if (wall(r->walfd, h, VWL_REC, x->wal_pos) || wall(r->walfd, p.p, p.n, x->wal_pos + VWL_REC) || (!x->normal && !x->later && vf_sync(r->walfd))) rc = VU_SYS(x->file);
        if (ask && !rc) vr_sure(r->walfd, to, -1);
        x->wal_pos += VWL_REC + p.n;
        if (!rc && !x->normal && x->later) x->flush = x->wal_pos;
        free(p.p);
        if (rc) return rc;
        VLOG_COUNT(VCOL_COUNT_WAL_BYTES, x->wal_pos - r->wal_end);
        r->wal_end = x->wal_pos; r->wal_crc = x->wal_crc = c; r->wal_txn++;
        for (uint32_t k = 0; k < r->ndb; k++) { r->db[k].bumped = 0; for (uint32_t q = 0; q < r->db[k].nt; q++) r->db[k].t[q].staged = r->db[k].t[q].bumped = 0; }
        x->touched = 0; done = 1; if (!x->moves) x->told = 1;        /* it is a commit now, whatever becomes of the rest */
        vt_counted(x, 1);
        if (r->wal_end < VWL_MAX_BYTES && r->wal_txn - r->wal_first < VWL_MAX_TXN && !close_wal) { td_wal_left = 1; return VU_OK; }
    }
    vcol_timer clock = {0, VCOL_OP_CHECKPOINT};
    if (r->walfd >= 0) clock = vlog_clock(VCOL_OP_CHECKPOINT);
    if ((rc = vt_tidy(x, err, errlen)) || (rc = vt_to_file(x, err, errlen)) || (rc = vt_ready(x, err, errlen))) goto bad;
    int wiped = 0;                                                   /* a reader can keep thousands of them back: a few of them show whether some are done */
    for (uint32_t k = 0, step = r->ngone > 16 ? r->ngone / 16 : 1; k < r->ngone && !wiped; k += step) wiped = vt_wiped(r->fd, &r->gone[k]);
    if (wiped) {
        uint32_t m = 0;
        const int copied = vt_repl(x->file);
        int free_ = 0;                                               /* the one before is wiped */
        for (uint32_t k = 0; k < r->ngone; k++) {                    /* a wiped place of some size stays in the list: vt_place uses it again. Neighbours become one */
            const int w = vt_wiped(r->fd, &r->gone[k]);
            if (w && (copied || r->gone[k].len < VT_PLACE)) continue;
            if (w && free_ && r->gone[m - 1].off + r->gone[m - 1].len == r->gone[k].off) { r->gone[m - 1].len += r->gone[k].len; memset(&r->gone[m - 1].page, 0, sizeof r->gone->page); continue; }
            r->gone[m++] = r->gone[k]; free_ = w;
        }
        r->ngone = m;
    }
    uint64_t salt = 0, was = r->salt;
    if ((r->flags & 1) && !close_wal && !cln_whole) { while (!salt) if (v9_random_bytes(&salt, 8)) { rc = vu_fail(err, errlen, VU_E_OTHER, "no random bytes"); goto bad; } if ((rc = vwl_make(x->file, r, salt, err, errlen))) goto bad; }
    r->salt = salt;
    if (x->live && x->live->wal >= 0) { was = 1; if (r->walfd < 0) { r->walfd = x->live->wal; x->live->wal = -1; } }      /* the log of the state before goes now */
    v9_heed.file = news || done ? x->file : NULL; v9_heed.again = done;      /* without news only bytes are moved */
    rc = vr_write(r, r->fd, &x->pos, x->live ? x->live->first : x->base, err, errlen);
    v9_heed.file = NULL;
    if (rc) goto bad;
    if (x->live) x->live->at.end = 0;                                /* it is the state for all: nothing is cut off any more */
    VLOG_COUNT(VCOL_COUNT_BYTES_WRITTEN, x->pos - x->base);
    vt_counted(x, news && !done);
    if (news && !x->moves) x->told = 1;
    x->base = x->pos; x->flush = 0;                                  /* all of it is in the file, and flushed */
    /* the file names the new WAL now. Its old one is not needed by anybody who opens the file from here on */
    int old = r->walfd;
    char *w = vu_join(x->file, ".wal"), *wn = vu_join(x->file, ".wal.new");
    r->walfd = -1; r->wal_new = 0; r->wal_end = 0;
    if (salt) {
        if (v9_rename_replace(wn, w)) r->wal_new = 1;                /* found under that name as well */
        uint8_t h[VWL_HEAD];
        r->walfd = vwl_open(x->file, r, &r->wal_new, h);
        if (r->walfd < 0) x->failed = 1;                             /* what was asked for is done; this handle cannot go on */
        else { r->wal_first = r->wal_txn = box_g64(h + 48); r->wal_end = VWL_HEAD; r->wal_crc = box_crc(h, VWL_HEAD); }
    } else if (was) v9_unlink(w);
    free(w); free(wn);
    x->wal_pos = r->wal_end; x->wal_crc = r->wal_crc;
    if (x->noted) vr_note_done(x->file);
    x->to_file = x->touched = x->noted = 0;
    vt_erase(x, old);
    if (old >= 0) {
        v9_close_fd(old);
        VLOG_COUNT(VCOL_COUNT_CHECKPOINTS, 1);
        uint64_t ns = vcol_latency_end(&clock, 0);
        if (vlog_on() && VCOL_LOG_ON(VCOL_SUB_WAL, VCOL_LVL_INFO)) {
            const vcol_kv kv[2] = {{"path", VCOL_KV_NAME, {.s = x->file}}, {"us", VCOL_KV_U64, {.u = ns / 1000}}};
            vcol_log_fields_at(VCOL_LVL_INFO, VCOL_SUB_WAL, __FILE__, __LINE__, __func__, "checkpoint", kv, 2);
        }
    }
    return VU_OK;
bad:
    vcol_latency_end(&clock, 1);
    if (!done) return rc;
    vt_cut(x);                                                       /* only the clean-up failed: the commit is in the WAL and stays there; the next writer tries again */
    if (vt_reload(x, err, errlen)) x->failed = 1;
    return VU_OK;
}
static void team_heed(uint64_t gen, uint64_t ino, uint32_t crc) {
    const V9Commit m = {gen, 0, 0, 0, ino, crc, 0};
    for (uint32_t k = 0; team_out && k < team_out->nheed; k++) team_out->heed[k].f(team_out->heed[k].ctx, team_out->file, &m);
}
static int vt_publish_now(VTx *x, int close_wal, char *err, size_t errlen) {
    VTeam *t = x->with;
    if (!t) return vt_publish_as(x, close_wal, err, errlen);
    team_out = t; vr_team = team_heed;
    const int rc = vt_publish_as(x, close_wal, err, errlen);
    vr_team = NULL; team_out = NULL;
    if (!t->live.last) return rc;                                    /* it went to the others, or did not come that far */
    t->live.last = 0;
    if (rc) { x->base = t->live.first; t->live.at.end = 0; }         /* nothing of it stays: vt_undo cuts it off */
    x->live = NULL; x->with = NULL;
    team_done(t, rc, rc ? err : NULL);
    return rc;
}
/* The lock is given back, and the states of others are not published: they go to the next one who waits, or are published now */
static void team_settle(VTx *x, W5Lock *l) {
    VTeam *t = x->with; char e[300] = "";
    x->hold = 0;
    if (x->touched || x->failed || !x->r) { x->failed = 0; vt_undo(x->file); }      /* left half done by a caller that gave up */
    if (l->mutex >= 0 && x->r && !x->failed && t->n < TEAM_MOST && x->base - t->live.first < TEAM_BYTES && mono_now() * 1000 - t->since < TEAM_MS) {
        x->live = NULL; x->with = NULL; x->pos = x->base; x->noted = 0;      /* vt_close has nothing to cut off */
        if (turn_give(x->file, l->mutex, t)) { l->mutex = -1; return; }
        x->live = &t->live; x->with = t; x->noted = 1;
    }
    if (x->r && !x->failed) {
        x->touched = 1; t->live.last = 1;
        if (vt_publish_now(x, 0, e, sizeof e)) { VCOL_LOG_WARN(VCOL_SUB_DB, "%s", e); vt_undo(x->file); }
    }
    if (x->with) { x->live = NULL; x->with = NULL; team_done(t, VU_E_IO, "the state could not be read"); }
}
static int team_joins(VTx *x) {
    const VReg *r = x->r; const VTeam *t = x->with;
    if (!x->team || r->walfd >= 0 || r->salt || (r->flags & 1) || vt_mark || x->moves || (x->live && !t)) return 0;
    if (t && (t->live.last || t->n + 1 >= TEAM_MOST || x->pos - t->live.first >= TEAM_BYTES || mono_now() * 1000 - t->since >= TEAM_MS)) return 0;
    return turn_waits(x->file) && !vt_repl(x->file) && !vhs_is(x->file);
}
static int team_join(VTx *x, char *err, size_t errlen) {
    VTeam *t = x->with; const int first = !t;
    if (first) {
        t = (VTeam *)edit_xcalloc(sizeof *t); t->file = v9_strdup(x->file); t->live.at.file = t->file; t->live.wal = -1; t->refs = 1; t->since = mono_now() * 1000; pthread_cond_init(&t->cond, NULL);
        x->live = &t->live;
    }
    const int rc = vt_publish_live(x, err, errlen);
    if (rc) { if (first) { x->live = NULL; team_let(t); } return rc; }
    if (v9_heed.f && t->nheed < TEAM_MOST) { t->heed[t->nheed].f = v9_heed.f; t->heed[t->nheed++].ctx = v9_heed.ctx; }
    pthread_mutex_lock(&team_mu); t->refs++; pthread_mutex_unlock(&team_mu);
    t->n++; x->with = x->mine = t; vt_counted(x, 1);
    return VU_OK;
}
static int vt_plain(const char *path) { return vt_inside(path) && vt_tx->r && vt_tx->r->plain; }
/* is this commit in the file? 1; 0: certainly not; -1: nobody can tell any more */
static int vd_became(const char *file, const V9Commit *c) {
    char e[300]; VReg *r = vr_load(file, 0, e, sizeof e); uint8_t b[72]; int is = -1;
    if (!r) return -1;
    if (r->plain || r->ino != c->ino) {}
    else if (c->at) {                                                /* a WAL has one line of commits; a new salt means that it was moved into the file */
        if (r->salt != c->salt || r->walfd < 0) {}
        else if (r->wal_txn <= c->txn) is = 0;
        else if (!fec_read_all(r->walfd, b, VWL_REC, c->at)) is = box_g32(b + 4) == c->crc && box_g64(b + 8) == c->txn;
    } else for (uint64_t end = r->end, k = 0; end >= 72 && k < 100000 && is < 0; k++) {      /* every trailer names the state before it */
        if (fec_read_all(r->fd, b, 72, end - 72) || memcmp(b, "VCLT", 4) || memcmp(b + 64, "TRLCVCLV", 8) || box_g64(b + 8) != end || box_crc(b, 60) != box_g32(b + 60)) break;
        const uint64_t gen = box_g64(b + 16), prev = box_g64(b + 24);
        if (gen < c->gen) is = 0; else if (gen == c->gen) is = box_g32(b + 60) == c->crc;
        if (prev >= end) break;
        end = prev;
    }
    vr_free(r); return is;
}
static int vt_publish(const char *path, char *err, size_t errlen) {
    if (!vt_inside(path)) return edit_fail(err, errlen, "no change is open");
    return vt_tx->hold ? 0 : vt_publish_now(vt_tx, 0, err, errlen) ? -1 : 0;
}

/* ================================================================ 3. what vcol.c calls for a table */

/* the state an address is looked up in: that of the change under way, or a new look at the file */
static VReg *vt_reg(const char *path, int *own, char *err, size_t errlen) {
    if (vt_inside(path)) { *own = 0; return vt_tx->r; }
    char *f = vt_file(path);
    VReg *r = vr_load(f, 0, err, errlen);
    free(f); *own = 1;
    return r;
}
static int vt_find(const VReg *r, const char *path, VrDb **d, VrTab **t, char *err, size_t errlen) {
    char *f; const char *dn, *tn;
    int rc = vt_split(path, &f, &dn, &tn) ? vu_fail(err, errlen, VU_E_ARG, "bad address of a table") : vr_need(r, dn, tn, d, t, err, errlen);
    free(f);
    return rc;
}
static int vt_there(const char *path) {
    char e[8]; int own; VrDb *d; VrTab *t;
    char *f = vt_file(path);
    V9Stat st;
    int gone = v9_stat(f, &st);
    free(f);
    if (gone) return -1;
    VReg *r = vt_reg(path, &own, e, sizeof e);
    int rc = !r ? -2 : vt_find(r, path, &d, &t, e, sizeof e) ? -1 : t->nseg != 0;
    if (r && own) vr_free(r);
    if (rc < 0) errno = rc == -2 ? EIO : ENOENT;
    return rc < 0 ? -1 : rc;
}
static int vt_trailer(const char *path, W5Trailer *o, char *err, size_t errlen) {
    memset(o, 0, sizeof *o);
    int own; VrDb *d; VrTab *t;
    VReg *r = vt_reg(path, &own, err, errlen);
    if (!r) return -1;
    int rc = vt_find(r, path, &d, &t, err, errlen);
    if (!rc) rc = vr_segs(r, t, err, errlen);
    if (!rc && t->parent == VR_NONE) for (uint32_t k = 0; k < d->nt; k++) if (d->t[k].parent == t->no) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "table '%s' is partitioned: open its partitions", t->name); break; }
    if (!rc && !t->nseg) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "table '%s' has no rows yet", t->name);
    if (!rc) rc = vr_segs_ok(r, t, err, errlen);
    if (!rc) {
        o->gen = t->gen; o->prev = o->entries_off = 1; o->rows = t->rows; o->end = r->end; o->ngroups = t->ngroups; o->nseg = t->nseg;
        o->seg = (W5Seg *)edit_xmalloc((size_t)t->nseg * sizeof *o->seg);
        memcpy(o->seg, t->seg, (size_t)t->nseg * sizeof *o->seg);
        for (uint32_t k = 0; k < t->nseg; k++) if (o->seg[k].reserved) o->seg[k].reserved = VWL_MARK(r->salt);
    }
    if (own) vr_free(r);
    return rc ? -1 : 0;
}
static W5R *vt_seg_open(const char *path, const W5Seg *g, int profile, char *err, size_t errlen) {
    if (!vt_is(path)) return w5r_open_seg(path, g->off, g->len, g->table, profile, err, errlen);
    char *f = vt_file(path);
    W5R *r = NULL;
    if (!g->reserved) r = w5r_open_seg(f, g->off, g->len, g->table, profile, err, errlen);
    else {                                                           /* in the WAL: small, and the file may be replaced at any time, so the image is taken into memory */
        int mine = vt_snap && vt_snap->wal && !strcmp(vt_snap->file, f), fd = mine ? vt_snap->wal - 1 : -1;
        char *w = vu_join(f, ".wal");
        uint8_t *b = g->len <= VWL_ONE_READ + VWL_SMALL ? (uint8_t *)edit_xmalloc((size_t)g->len + 1) : NULL;
        if (!mine && b) fd = vwl_open_mark(f, g->reserved);
        if (!b) edit_fail(err, errlen, "%s: a segment of %llu bytes cannot be in there", w, VU_U(g->len));
        else if (fd < 0 || fec_read_all(fd, b, g->len, g->off)) edit_fail(err, errlen, "%s: %s", w, fd < 0 ? strerror(errno) : "a segment cannot be read");
        else r = w5r_open_buf(b, g->len, profile, err, errlen);
        if (r) r->bytes = b; else free(b);
        if (!mine && fd >= 0) v9_close_fd(fd);
        free(w);
    }
    free(f);
    return r;
}
static char *vt_sole(const char *path, char *err, size_t errlen) {
    int own;
    VReg *r = vt_reg(path, &own, err, errlen);
    if (!r) return NULL;
    char *a = NULL;
    uint32_t n = 0;
    WJBuf names = {0};
    if (!vr_all(r, 0, err, errlen)) {
        for (uint32_t k = 0; k < r->ndb; k++) for (uint32_t q = 0; q < r->db[k].nt; q++) {
            if (r->db[k].t[q].parent != VR_NONE) continue;
            if (n++ < 8) { if (names.n) vu_s(&names, ", "); vu_s(&names, r->db[k].name); vu_s(&names, "."); vu_s(&names, r->db[k].t[q].name); }
            if (n == 1) a = vdb_address(path, r->db[k].name, r->db[k].t[q].name);
        }
        if (n != 1) {
            free(a); a = NULL;
            wjb_put(&names, "", 1);
            if (!n) vu_fail(err, errlen, VU_E_NOTFOUND, "%s: a database file without tables", path);
            else vu_fail(err, errlen, VU_E_ARG, "%s: this file has %u tables, name one: %s%s", path, n, (const char *)names.p, n > 8 ? ", ..." : "");
        }
    }
    free(names.p);
    if (own) vr_free(r);
    return a;
}

/* ---- the parts of a head */
static int64_t vt_json(const VrTab *t, WJDoc *d) { wj_init(d); return wj_parse(d, t->head + 8, box_g32(t->head)); }
static int64_t vj_int(const WJDoc *d, int64_t o, const char *key, int64_t none) { int64_t x = ov_get(d, o, key); return x >= 0 && d->node[x].t == WJ_INT ? d->node[x].v.i : none; }
static void vj_storage(const WJDoc *d, int64_t s, W5Write *w) {
    W5Write z; w5_write_defaults(&z);
    int64_t lv = vj_int(d, s, "level", INT64_MIN), cb = vj_int(d, s, "chunk_bytes", 0), pr = vj_int(d, s, "partition_rows", 0);
    if (ov_is(d, ov_get(d, s, "layout"), "contiguous")) { if (!cb) cb = 8 << 20; if (!pr) pr = 1ll << 31; }     /* one partition block, chunks as large as they may be */
    if (lv != INT64_MIN && w->level == z.level) w->level = (int)lv;
    if (cb > 0 && w->chunk_bytes == z.chunk_bytes) w->chunk_bytes = (uint64_t)cb;
    if (pr > 0 && w->partition_rows == z.partition_rows) w->partition_rows = (uint64_t)pr;
    const int64_t sf = ov_get(d, s, "safe");
    if (sf >= 0 && d->node[sf].t == WJ_TRUE) w->safe = 1;            /* the safe class (SPEC-SAFE.md): w5set_open_safe can judge it without trust in anybody */
}
static int vt_is_keys(const char *db, const char *table);
static int vt_opts(const char *path, W5Write *w, char *err, size_t errlen) {
    if (w->fec_pct) return vu_fail(err, errlen, VU_E_UNSUPPORTED, vr_is(path) ? "a database file cannot have error correction yet" : "repair bytes belong to a whole file, not to one of its tables: w5_fec_add");
    int own; VrDb *d; VrTab *t;
    VReg *r = vt_reg(path, &own, err, errlen);
    if (!r) return -1;
    int rc = vt_find(r, path, &d, &t, err, errlen);
    if (!rc) {
        VrTab *up = t->parent != VR_NONE ? vr_find_no(d, t->parent) : t;      /* a partition has the storage "part" of its table */
        if (up && !(rc = vr_head(r, up, err, errlen))) {
            WJDoc j; int64_t x = vt_json(up, &j), s = ov_get(&j, x, "storage");
            vj_storage(&j, up != t ? ov_get(&j, s, "part") : s, w);
            wj_free(&j);
        }
    }
    if (!rc && vt_tx && !w->versioned && !w->keep_days && (vt_tx->keep_keys || !vt_is_keys(d->name, t->name))) w->keep_days = vt_tx->keep_days;      /* a version somebody asked for does not end */
    if (own) vr_free(r);
    return rc ? -1 : 0;
}

/* ---- staging */
static int vt_repl(const char *file) { V9Stat st; char *p = vu_join(file, ".repl"); const int yes = !v9_stat(p, &st); free(p); return yes; }      /* replicas get what is appended, and nothing else */
/* A place for len bytes in a dead range that is wiped: no state on the disk names it, and nobody reads it (vt_erase). -> 1: it is at *off, and the range is not in the list any more. A crash leaves
 * the state on the disk, which still calls it dead: its first bytes are on the disk before the others, so that it does not pass for wiped */
static int vt_place(VTx *x, const uint8_t *p, uint64_t len, uint64_t *off, char *err, size_t errlen) {
    VReg *r = x->r;
    if (x->live || r->plain || len < 4096 || !r->ngone || vt_repl(x->file)) return 0;
    const uint64_t to = len >= PART_ALIGN ? PART_PAGE : 8;
    uint32_t best = r->ngone;
    for (uint32_t k = 0; k < r->ngone; k++) {
        const VrSpan *g = &r->gone[k]; const uint64_t pad = (to - g->off % to) % to;
        if (g->off % 8 || g->len < pad + len || (best < r->ngone && r->gone[best].len <= g->len) || !vt_wiped(r->fd, g)) continue;
        best = k;
    }
    if (best == r->ngone) return 0;
    const VrSpan g = r->gone[best];
    const uint64_t pad = (to - g.off % to) % to, at = g.off + pad, end = at + len + (8 - len % 8) % 8;
    {                                                                /* only zeros: else something is wrong with it, and it stays dead */
        uint8_t *b = (uint8_t *)edit_xmalloc(1 << 20);
        int bad = 0;
        for (uint64_t q = g.off; q < g.off + g.len && !bad; q += 1 << 20) {
            const uint64_t n = g.off + g.len - q < 1 << 20 ? g.off + g.len - q : 1 << 20;
            bad = fec_read_all(r->fd, b, n, q) != 0 || b[0] || (n > 1 && memcmp(b, b + 1, n - 1));
        }
        free(b);
        if (bad) return 0;
    }
    static const uint8_t mark[8] = {255, 255, 255, 255, 255, 255, 255, 255};
    if ((pad ? wall(r->fd, mark, 8, g.off) : wall(r->fd, p, 4096, at)) || v9_fsync(r->fd) || wall(r->fd, p, len, at)) { VU_SYS(x->file); return -1; }
    const int tail = end < g.off + g.len;
    if (pad && tail) { r->gone = (VrSpan *)conv_xrealloc(r->gone, ((size_t)r->ngone + 1) * sizeof *r->gone); memmove(&r->gone[best + 1], &r->gone[best], (size_t)(r->ngone++ - best) * sizeof *r->gone); }
    else if (!pad && !tail) memmove(&r->gone[best], &r->gone[best + 1], (size_t)(--r->ngone - best) * sizeof *r->gone);
    if (pad) r->gone[best++] = (VrSpan){.off = g.off, .len = pad};
    if (tail) r->gone[best] = (VrSpan){.off = end, .len = g.off + g.len - end};
    *off = at;
    return 1;
}
/* the bytes of a segment: in a wiped place, or at the end. Large ones begin at a page */
static int vt_put(VTx *x, const uint8_t *p, uint64_t len, uint64_t *off, char *err, size_t errlen) {
    static const uint8_t zero[PART_PAGE] = {0};
    const int in = vt_place(x, p, len, off, err, errlen);
    if (in) return in < 0 ? VU_E_IO : VU_OK;
    const uint64_t pad = len >= PART_ALIGN ? (PART_PAGE - x->pos % PART_PAGE) % PART_PAGE : 0;
    if ((pad && wall(x->r->fd, zero, pad, x->pos)) || vr_put(x->r->fd, &(uint64_t){x->pos + pad}, p, len, off)) return VU_SYS(x->file);
    x->pos = *off + len;
    return VU_OK;
}
static void vt_listed(VReg *r, const W5Seg *s) {                     /* a plain file has one list for all tables */
    if (!r->plain) return;
    r->all = (W5Seg *)conv_xrealloc(r->all, ((size_t)r->nall + 1) * sizeof *r->all);
    r->all[r->nall++] = *s;
}
static int vt_put_file(VTx *x, VrDb *d, VrTab *t, const char *file, W5Seg s, int wal, char *err, size_t errlen) {      /* one image as a segment */
    box_Map m;
    if (map_file(file, &m, err, errlen)) return VU_E_IO;
    uint64_t len = w5_content_end_buf(m.p, m.n);
    int rc = VU_OK;
    if (len > HDR_READ && vcol_hdr_prefix_ok(m.p) && vcol_hdr_ident(m.p)) {      /* a whole file: its uid stays outside */
        char *bare = NULL; unmap(&m);
        rc = box_bare(x->file, file, &bare, err, errlen) || !bare ? VU_E_IO : vt_put_file(x, d, t, bare, s, wal, err, errlen);
        if (bare) v9_unlink(bare);
        free(bare); return rc;
    }
    if (len < VCOL_HDR_LEAST + FOOT || !vcol_hdr_prefix_ok(m.p)) rc = VR_BAD("%s: this is no image", file);
    else if (hdr_grow(x->r->fd, m.p + VCOL_OFF_TYPES) < 0) rc = VU_SYS(x->file);      /* a new type in the file is said first: until the image counts, it is one too many, which is allowed */
    else {
        s.len = len; s.footer_crc = box_crc(m.p + len - FOOT, FOOT);
        if (wal) {
            uint8_t h[VWL_REC] = {0}, g[VWL_SEG] = {0}, z[8] = {0};
            uint64_t n = VWL_SEG + len, pad = (8 - n % 8) % 8;
            h[0] = 1; memcpy(h + 8, &x->r->wal_txn, 8); memcpy(h + 16, &n, 8); memcpy(h + 24, &t->no, 4); memcpy(h + 28, &d->no, 4);
            memcpy(g, &s.flags, 4); memcpy(g + 4, &s.group, 4); memcpy(g + 8, &s.row_start, 8); memcpy(g + 16, &s.nrows, 8); memcpy(g + 24, &s.footer_crc, 4);
            uint32_t c = vwl_crc(x->r->salt, x->wal_crc, h, g, VWL_SEG, m.p, len);
            memcpy(h + 4, &c, 4);
            if (wall(x->r->walfd, h, VWL_REC, x->wal_pos) || wall(x->r->walfd, g, VWL_SEG, x->wal_pos + VWL_REC) || wall(x->r->walfd, m.p, len, x->wal_pos + VWL_REC + VWL_SEG) || wall(x->r->walfd, z, pad, x->wal_pos + VWL_REC + n)) rc = VU_SYS(x->file);
            else { s.off = x->wal_pos + VWL_REC + VWL_SEG; s.reserved = 1; x->wal_pos += VWL_REC + n + pad; x->wal_crc = c; t->staged++; }
        } else if (!(rc = vt_ready(x, err, errlen))) { rc = vt_put(x, m.p, len, &s.off, err, errlen); s.reserved = 0; }
    }
    unmap(&m);
    if (!rc) { s.table = t->in_file; t->seg = (W5Seg *)conv_xrealloc(t->seg, ((size_t)t->nseg + 2) * sizeof *t->seg); t->seg[t->nseg++] = s; t->live += len; vt_listed(x->r, &s); }
    return rc;
}
static int vt_need_tx(const char *path, VrDb **d, VrTab **t, char *err, size_t errlen) {
    if (!vt_inside(path)) return vu_fail(err, errlen, VU_E_OTHER, "no change is open");
    if (vt_tx->failed) return vu_fail(err, errlen, VU_E_OTHER, "an earlier step of this change failed");
    int rc = vt_find(vt_tx->r, path, d, t, err, errlen);
    return rc ? rc : vr_segs(vt_tx->r, *t, err, errlen);
}
static void vt_touch(VTx *x, VrDb *d, VrTab *t) { vr_touch(x->r, d, t); x->touched = 1; }
static int vt_append(const char *path, const char *const *files, const uint64_t *row_start, const uint64_t *nrows, const uint32_t *groups, const uint32_t *flags, uint32_t n, uint32_t ngroups, uint64_t rows, uint64_t *gen, char *err, size_t errlen) {
    VrDb *d; VrTab *t;
    if (vt_need_tx(path, &d, &t, err, errlen)) return -1;
    VTx *x = vt_tx;
    uint64_t bytes = 0;
    for (uint32_t k = 0; k < n; k++) { V9Stat st; if (!v9_stat(files[k], &st)) bytes += (uint64_t)st.st_size; }
    int wal = x->r->walfd >= 0 && !x->to_file && bytes < VWL_SMALL;
    if (!wal && vt_to_file(x, err, errlen)) return -1;
    if (x->r->plain && !t->rows && rows && t->nseg == 1) t->nseg = 0;      /* the empty image that said its columns */
    for (uint32_t k = 0; k < n; k++) {
        W5Seg s = {0};
        s.row_start = row_start[k]; s.nrows = nrows[k]; s.group = groups ? groups[k] : 0; s.flags = flags ? flags[k] : 0;
        if (vt_put_file(x, d, t, files[k], s, wal, err, errlen)) return -1;
    }
    if (ngroups > t->ngroups) t->ngroups = ngroups;
    if (!t->ngroups) t->ngroups = 1;
    t->rows = rows;
    vt_touch(x, d, t);
    if (vr_segs_ok(x->r, t, err, errlen)) return -1;                 /* what does not fit is found before it counts */
    if (gen) *gen = t->gen;
    return 0;
}
static int vt_replace(const char *path, const char *tmp, char *err, size_t errlen) {
    VrDb *d; VrTab *t;
    W5State st;
    if (vt_need_tx(path, &d, &t, err, errlen) || vt_to_file(vt_tx, err, errlen) || w5box_state(tmp, &st, err, errlen)) return -1;
    VTx *x = vt_tx;
    box_Map m;
    int rc = map_file(tmp, &m, err, errlen), mapped = !rc;
    if (!rc && (m.n < VCOL_HDR_LEAST || (vcol_hdr_prefix_ok(m.p) && vcol_hdr_ident(m.p)))) rc = VR_BAD("%s: this is no image", tmp);
    if (!rc && hdr_grow(x->r->fd, m.p + VCOL_OFF_TYPES) < 0) rc = VU_SYS(x->file);
    if (!rc) rc = vt_ready(x, err, errlen);
    if (!rc) {
        vr_let_go(x->r, t);
        t->seg = (W5Seg *)conv_xrealloc(t->seg, ((size_t)st.nseg + 2) * sizeof *t->seg);
        for (uint32_t k = 0; k < st.nseg && !rc; k++) {
            W5Seg s = st.seg[k];
            uint64_t at = 0;
            rc = vt_put(x, m.p + s.off, s.len, &at, err, errlen);
            s.off = at;
            s.reserved = 0; memset(&s.page, 0, sizeof s.page);
            s.table = t->in_file; vt_listed(x->r, &s);
            t->seg[t->nseg++] = s; t->live += s.len;
        }
        t->rows = st.rows; t->ngroups = st.ngroups;
        vt_touch(x, d, t);
    }
    if (mapped) unmap(&m);
    free(st.seg);
    if (rc) { vt_undo(path); return -1; }
    v9_unlink(tmp);
    return 0;
}
static int vt_join(const char *path, const uint8_t *gone, uint32_t nseg, const uint32_t *at, const char *const *files, const uint64_t *first, const uint64_t *rows, const uint32_t *groups, uint32_t n, char *err, size_t errlen) {
    VrDb *d; VrTab *t;
    if (vt_need_tx(path, &d, &t, err, errlen)) return -1;
    if (nseg != t->nseg) return edit_fail(err, errlen, "the segments of the table are not those that were joined");
    /* with a WAL the new images are written first: what was joined straight from the WAL never gets into the file, and leaves nothing dead behind there */
    const int log = !vt_tx->to_file && !vt_tx->r->plain && vt_tx->r->walfd >= 0;
    if (!log && vt_to_file(vt_tx, err, errlen)) return -1;
    W5Seg *was = (W5Seg *)edit_xmalloc((size_t)nseg * sizeof *was);
    memcpy(was, t->seg, (size_t)nseg * sizeof *was);
    int rc = 0;
    t->nseg = 0;
    for (uint32_t k = 0; k < nseg && !rc; k++) {
        if (!gone[k]) { t->seg = (W5Seg *)conv_xrealloc(t->seg, ((size_t)t->nseg + 2) * sizeof *t->seg); t->seg[t->nseg++] = was[k]; continue; }
        if (!was[k].reserved) vr_gone(vt_tx->r, was[k].off, was[k].len);
        t->live -= was[k].len;
        for (uint32_t q = 0; q < n && !rc; q++) {
            if (at[q] != k) continue;
            W5Seg s = {0};
            s.row_start = first[q]; s.nrows = rows[q]; s.group = groups[q];
            rc = vt_put_file(vt_tx, d, t, files[q], s, 0, err, errlen);
        }
    }
    free(was);
    if (rc) return -1;
    if (vt_tidies) { t->dirty = d->dirty = 1; d->pg[t->page].dirty = 1; vt_tx->r->pg[d->page].dirty = 1; vt_tx->touched = 1; }      /* the same rows in other places: no new generation, as in vt_to_file, which follows */
    else { vt_touch(vt_tx, d, t); if (log && vt_to_file(vt_tx, err, errlen)) return -1; }
    return vr_segs_ok(vt_tx->r, t, err, errlen) ? -1 : 0;
}
/* the table is made of these: old segments, which stay where they are, and new images (table/parts.c). The caller has settled the table: nothing of it is in the WAL */
static int vt_parts(const char *path, const PartAt *p, uint32_t n, const Files *f, uint64_t rows, char *err, size_t errlen) {
    VrDb *d; VrTab *t;
    if (vt_need_tx(path, &d, &t, err, errlen) || vt_to_file(vt_tx, err, errlen)) return -1;
    VTx *x = vt_tx;
    const uint32_t nwas = t->nseg;
    W5Seg *was = (W5Seg *)edit_xmalloc(((size_t)nwas + 1) * sizeof *was);
    uint8_t *stays = (uint8_t *)edit_xcalloc((size_t)nwas + 1);
    memcpy(was, t->seg, (size_t)nwas * sizeof *was);
    int rc = 0;
    for (uint32_t k = 0; k < n && !rc; k++) {
        if (p[k].file >= 0) continue;
        uint32_t q = 0;
        while (q < nwas && (was[q].off != p[k].s.off || was[q].reserved || was[q].flags)) q++;
        if (q == nwas || stays[q]) rc = edit_fail(err, errlen, "the segments of the table are not those that were read"); else stays[q] = 1;
    }
    if (!rc) {
        for (uint32_t q = 0; q < nwas; q++) if (!stays[q]) { if (!was[q].reserved) vr_gone(x->r, was[q].off, was[q].len); t->live -= was[q].len; }
        t->nseg = 0;
    }
    for (uint32_t k = 0; k < n && !rc; k++) {
        if (p[k].file >= 0) { rc = vt_put_file(x, d, t, f->p[p[k].file], p[k].s, 0, err, errlen); continue; }
        uint32_t q = 0;
        while (was[q].off != p[k].s.off || !stays[q]) q++;
        was[q].row_start = p[k].s.row_start;                         /* its page of the list is written again where this is another number (segs_save) */
        t->seg = (W5Seg *)conv_xrealloc(t->seg, ((size_t)t->nseg + 2) * sizeof *t->seg); t->seg[t->nseg++] = was[q];
    }
    if (!rc) { t->rows = rows; t->ngroups = 1; vt_touch(x, d, t); rc = vr_segs_ok(x->r, t, err, errlen); }
    free(was); free(stays);
    if (rc) { vt_undo(path); return -1; }
    return 0;
}
static int vt_logged(const char *path) { return vt_inside(path) && !vt_tx->to_file && vt_tx->r->walfd >= 0; }
static int vt_settle(const char *path, W5Many **sp, char *err, size_t errlen) {
    if (!vt_inside(path)) return edit_fail(err, errlen, "no change is open");
    if (vt_tx->to_file || vt_tx->r->walfd < 0) return 0;
    if (vt_to_file(vt_tx, err, errlen)) return -1;
    w5set_close(*sp);                                                /* its segments have other places now */
    return (*sp = w5set_open_ex(path, 2, 0, err, errlen)) ? 0 : -1;
}

/* ================================================================ 4. rules: the vcol.db block */

#define VB_HEAD 48u
#define VB_NODES 256
#define VB_DEEP 32

void vdb_block_free(VdbBlock *b) { if (b) { free(b->body); memset(b, 0, sizeof *b); } }
static void vb_pack(const VdbBlock *b, WJBuf *o) {
    uint8_t h[VB_HEAD] = {0};
    uint32_t n = (uint32_t)b->len;
    memcpy(h, "VDB5", 4); h[4] = 1; h[5] = (uint8_t)b->form; h[6] = (uint8_t)b->outer; h[7] = (uint8_t)b->inner;
    memcpy(h + 8, b->id, 16); memcpy(h + 24, &b->version, 8); memcpy(h + 32, &b->flags, 4); memcpy(h + 36, &n, 4); memcpy(h + 40, &b->time_ms, 8);
    wjb_put(o, h, VB_HEAD); wjb_put(o, b->body, b->len);
}
/* -> VU_OK; VU_E_UNSUPPORTED: made by a newer program: the table can be read, not written */
static int vb_unpack(const uint8_t *p, uint64_t n, VdbBlock *b, char *err, size_t errlen) {
    memset(b, 0, sizeof *b);
    if (n < VB_HEAD || memcmp(p, "VDB5", 4)) return VR_BAD("bad vcol.db block");
    uint32_t len = box_g32(p + 36);
    if (p[4] != 1) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "the rules of this table were written by a newer program");
    b->form = p[5]; b->outer = p[6]; b->inner = p[7]; memcpy(b->id, p + 8, 16); b->version = box_g64(p + 24); b->flags = box_g32(p + 32); memcpy(&b->time_ms, p + 40, 8);
    if (len > VR_JSON_MAX || len != n - VB_HEAD) return VR_BAD("bad vcol.db block: its length does not fit");
    if (b->form < 1 || b->form > 2 || b->outer < 1 || b->outer > 2 || b->inner < 1 || b->inner > 3 || (b->flags & ~(uint32_t)(VDB_F_COMPANION | VDB_F_PROGRAMS))) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "the rules of this table use something this program does not know");
    b->body = vu_dup(p + VB_HEAD, len); b->len = len;
    return VU_OK;
}

typedef struct { char *name; int not_null, ordered; int64_t values, shape, deflt; char *calc; VNames from; } VrCol;      /* nodes, -1: none. calc: a computed column, its expression in the SQL of Vcol; from: the columns it is made of */
typedef struct { VNames col, to; uint32_t table; } VrFk;
typedef struct VRules {
    WJDoc d; int64_t root;
    int code; char why[200];                                         /* not VU_OK: the table is not written */
    int form, outer, inner; uint32_t flags; uint64_t version;
    VNames *uniq; uint32_t nuniq; int has_key;                       /* the first one is the key when has_key */
    int flow;                                                        /* changes go into the log, db/flow.c */
    int64_t *uif; int calc;                                          /* uif: per unique rule a test that says for which rows it holds, -1: all. calc: there are computed columns */
    VrCol *col; uint32_t ncol;
    VrFk *fk; uint32_t nfk;
    int64_t *chk; char **chk_name; uint32_t nchk;
    char **by; uint32_t nby; int kind;                               /* partitioned: by these columns; 1 range, 2 list, 3 hash */
} VRules;
static void vrules_free(struct VRules *r) {
    if (!r) return;
    for (uint32_t k = 0; k < r->nuniq; k++) vnames_free(&r->uniq[k]);
    for (uint32_t k = 0; k < r->ncol; k++) { free(r->col[k].name); free(r->col[k].calc); vnames_free(&r->col[k].from); }
    for (uint32_t k = 0; k < r->nfk; k++) { vnames_free(&r->fk[k].col); vnames_free(&r->fk[k].to); }
    for (uint32_t k = 0; k < r->nchk; k++) free(r->chk_name[k]);
    free(r->uniq); free(r->uif); free(r->col); free(r->fk); free(r->chk); free(r->chk_name);
    wj_free(&r->d); free(r);
}
static char *vj_dup(const WJDoc *d, int64_t x) { return x >= 0 && d->node[x].t == WJ_STR ? vu_dup(d->text + d->node[x].v.s.a, (size_t)d->node[x].v.s.b) : NULL; }
/* a list of different names, at least one */
static int vj_names(const WJDoc *d, int64_t x, VNames *o) {
    memset(o, 0, sizeof *o);
    if (x < 0 || d->node[x].t != WJ_ARR || !d->node[x].n || d->node[x].n > 64) return -1;
    o->c = (char **)edit_xcalloc((size_t)d->node[x].n * sizeof *o->c);
    uint64_t c = (uint64_t)x + 1;
    for (uint32_t k = 0; k < d->node[x].n; k++, c = wj_next(d, c)) {
        if (!(o->c[k] = vj_dup(d, (int64_t)c))) return -1;
        o->n = k + 1;
        for (uint32_t q = 0; q < k; q++) if (!strcmp(o->c[q], o->c[k])) return -1;
    }
    return 0;
}
static int vj_known(const WJDoc *d, int64_t o, const char *const *keys, char *bad, size_t badlen) {      /* 1: only members of this list */
    if (o < 0 || d->node[o].t != WJ_OBJ) { snprintf(bad, badlen, "not an object"); return 0; }
    uint64_t *k, *v; uint32_t n = wj_items(d, (uint64_t)o, &k, &v), z;
    int ok = 1;
    for (uint32_t q = 0; q < n && ok; q++) {
        for (z = 0; keys[z] && !ov_is(d, (int64_t)k[q], keys[z]); z++) {}
        if (!keys[z]) { ok = 0; snprintf(bad, badlen, "%.*s", (int)(d->node[k[q]].v.s.b > 60 ? 60 : d->node[k[q]].v.s.b), d->text + d->node[k[q]].v.s.a); }
    }
    free(k); free(v);
    return ok;
}
/* is this a test? value 1: an operand, which may be a constant, a column, length or type. -> 0, -1: broken, 1: not known here */
static int vb_test_ok(const WJDoc *d, uint64_t x, int value, int deep, uint32_t *nodes) {
    static const char *const cmp[] = {"eq", "ne", "lt", "le", "gt", "ge"};
    if (deep > VB_DEEP || ++*nodes > VB_NODES) return -1;
    const WJNode *n = &d->node[x];
    if (n->t == WJ_OBJ) {
        static const char *const keys[] = {"col", "path", NULL};
        char t[8]; int64_t c = ov_get(d, (int64_t)x, "col"), p = ov_get(d, (int64_t)x, "path");
        if (c < 0 || d->node[c].t != WJ_STR || !vj_known(d, (int64_t)x, keys, t, sizeof t)) return -1;
        if (p >= 0) { if (d->node[p].t != WJ_ARR) return -1; uint64_t q = (uint64_t)p + 1; for (uint32_t k = 0; k < d->node[p].n; k++, q = wj_next(d, q)) if (d->node[q].t != WJ_STR && d->node[q].t != WJ_INT) return -1; }
        return 0;                                                    /* as a test: a column of truth values */
    }
    if (n->t != WJ_ARR) return value || n->t == WJ_TRUE || n->t == WJ_FALSE ? 0 : -1;
    if (!n->n || d->node[x + 1].t != WJ_STR) return -1;
    int64_t op = (int64_t)x + 1;
    uint32_t args = n->n - 1; uint64_t a = wj_next(d, x + 1);
    int kids = 0, least = 1, most = 1;                               /* what the arguments are: 0 tests, 1 values */
    if (ov_is(d, op, "length") || ov_is(d, op, "type")) { if (!value) return -1; kids = 1; }
    else if (value) return -1;
    else if (ov_is(d, op, "and") || ov_is(d, op, "or")) most = VB_NODES;
    else if (ov_is(d, op, "not")) {}
    else if (ov_is(d, op, "is_null") || ov_is(d, op, "not_null")) kids = 1;
    else if (ov_is(d, op, "between")) { kids = 1; least = most = 3; }
    else if (ov_is(d, op, "prefix")) { kids = 1; least = most = 2; }
    else if (ov_is(d, op, "in")) { kids = 1; least = 2; most = VB_NODES; }
    else {
        int k = 0;
        while (k < 6 && !ov_is(d, op, cmp[k])) k++;
        if (k == 6) return 1;
        kids = 1; least = most = 2;
    }
    if ((int)args < least || (int)args > most) return -1;
    for (uint32_t k = 0; k < args; k++, a = wj_next(d, a)) { int r = vb_test_ok(d, a, kids, deep + 1, nodes); if (r) return r; }
    return 0;
}
/* fn is called with every column name below x */
static void vb_test_cols(const WJDoc *d, uint64_t x, void (*fn)(void *, const char *), void *ctx) {
    if (d->node[x].t == WJ_OBJ) { char *c = vj_dup(d, ov_get(d, (int64_t)x, "col")); if (c) fn(ctx, c); free(c); return; }
    if (d->node[x].t != WJ_ARR) return;
    uint64_t c = x + 1;
    for (uint32_t k = 0; k < d->node[x].n; k++, c = wj_next(d, c)) vb_test_cols(d, c, fn, ctx);
}
#define VB_NO(c, ...) do { r->code = (c); snprintf(r->why, sizeof r->why, __VA_ARGS__); return r; } while (0)
static VRules *vb_rules(const VdbBlock *b) {
    VRules *r = (VRules *)edit_xcalloc(sizeof *r);
    char bad[80];
    wj_init(&r->d);
    r->form = b->form; r->outer = b->outer; r->inner = b->inner; r->flags = b->flags; r->version = b->version;
    r->root = b->len ? wj_parse(&r->d, (const uint8_t *)b->body, b->len) : wj_parse(&r->d, (const uint8_t *)"{}", 2);
    const WJDoc *d = &r->d;
    static const char *const top[] = {"name", "key", "unique", "columns", "checks", "foreign", "view", "app", NULL};
    static const char *const incol[] = {"not_null", "default", "values", "ordered", "shape", "as", "digits", "places", "source", "identity", "computed", NULL};
    static const char *const incalc[] = {"as", "from", "typed", NULL}, *const inuniq[] = {"columns", "test", NULL};
    static const char *const infk[] = {"columns", "table", "to", "on_delete", "name", NULL};
    static const char *const inchk[] = {"name", "test", NULL};
    if (r->root < 0 || d->node[r->root].t != WJ_OBJ) VB_NO(VU_E_DATA, "the rules are not a JSON object");
    if (!vj_known(d, r->root, top, bad, sizeof bad)) VB_NO(VU_E_UNSUPPORTED, "rules: '%s' is not known here", bad);
    int64_t k = ov_get(d, r->root, "key"), u = ov_get(d, r->root, "unique"), c = ov_get(d, r->root, "columns"), f = ov_get(d, r->root, "foreign"), t = ov_get(d, r->root, "checks");
    uint32_t nu = u >= 0 && d->node[u].t == WJ_ARR ? d->node[u].n : 0;
    if (u >= 0 && d->node[u].t != WJ_ARR) VB_NO(VU_E_DATA, "rules: 'unique' is a list of lists of columns");
    r->uniq = (VNames *)edit_xcalloc(((size_t)nu + 1) * sizeof *r->uniq); r->uif = (int64_t *)edit_xmalloc(((size_t)nu + 1) * 8); for (uint32_t z = 0; z <= nu; z++) r->uif[z] = -1;
    if (k >= 0) { r->nuniq = 1; r->has_key = 1; if (vj_names(d, k, &r->uniq[0])) VB_NO(VU_E_DATA, "rules: 'key' is a list of different columns"); }
    for (uint64_t q = nu ? (uint64_t)u + 1 : 0, z = 0; z < nu; z++, q = wj_next(d, q)) {
        int64_t names = (int64_t)q;
        if (d->node[q].t == WJ_OBJ) {                                /* for some rows only: {"columns":[..],"test":..} */
            uint32_t nodes = 0;
            if (!vj_known(d, names, inuniq, bad, sizeof bad)) VB_NO(VU_E_UNSUPPORTED, "rules: 'unique': '%s' is not known here", bad);
            const int64_t e = r->uif[r->nuniq] = ov_get(d, names, "test"); names = ov_get(d, names, "columns");
            if (e < 0 || vb_test_ok(d, (uint64_t)e, 0, 0, &nodes)) VB_NO(VU_E_DATA, "rules: a unique rule for some rows has a test that is not known here");
        }
        if (r->nuniq++, vj_names(d, names, &r->uniq[r->nuniq - 1])) VB_NO(VU_E_DATA, "rules: 'unique' is a list of lists of columns");
    }
    { const int64_t fl = ov_get(d, ov_get(d, ov_get(d, r->root, "app"), "changeStreamPreAndPostImages"), "enabled"); r->flow = fl >= 0 && d->node[fl].t == WJ_TRUE; }
    if (c >= 0) {
        if (d->node[c].t != WJ_OBJ) VB_NO(VU_E_DATA, "rules: 'columns' is an object");
        uint64_t *kk, *vv; uint32_t n = wj_items(d, (uint64_t)c, &kk, &vv);
        r->col = (VrCol *)edit_xcalloc(((size_t)n + 1) * sizeof *r->col);
        for (uint32_t q = 0; q < n && !r->code; q++) {
            VrCol *o = &r->col[r->ncol++];
            int64_t v = (int64_t)vv[q], nn;
            o->name = vj_dup(d, (int64_t)kk[q]);
            if (!vj_known(d, v, incol, bad, sizeof bad)) { r->code = VU_E_UNSUPPORTED; snprintf(r->why, sizeof r->why, "rules of column '%.60s': '%s' is not known here", o->name, bad); o->values = o->shape = o->deflt = -1; break; }
            nn = ov_get(d, v, "not_null"); o->not_null = nn >= 0 && d->node[nn].t == WJ_TRUE;
            nn = ov_get(d, v, "ordered"); o->ordered = nn >= 0 && d->node[nn].t == WJ_TRUE;
            o->values = ov_get(d, v, "values"); o->shape = ov_get(d, v, "shape"); o->deflt = ov_get(d, v, "default");
            if ((nn = ov_get(d, v, "computed")) >= 0) {
                o->calc = vj_dup(d, ov_get(d, nn, "as")); r->calc = 1;
                if (!o->calc || !vj_known(d, nn, incalc, bad, sizeof bad) || d->node[nn].t != WJ_OBJ || (ov_get(d, nn, "from") >= 0 && vj_names(d, ov_get(d, nn, "from"), &o->from) && d->node[ov_get(d, nn, "from")].n)) { r->code = VU_E_DATA; snprintf(r->why, sizeof r->why, "rules of column '%.60s': 'computed' has 'as', an expression, and 'from', a list of columns", o->name); }
                else if (o->deflt >= 0) { r->code = VU_E_DATA; snprintf(r->why, sizeof r->why, "rules of column '%.60s': a computed column has no default", o->name); }
            }
            if ((o->values >= 0 && d->node[o->values].t != WJ_ARR) || (o->shape >= 0 && d->node[o->shape].t != WJ_ARR)) { r->code = VU_E_DATA; snprintf(r->why, sizeof r->why, "rules of column '%.60s': 'values' and 'shape' are lists", o->name); }
        }
        free(kk); free(vv);
        if (r->code) return r;
    }
    if (f >= 0) {
        if (d->node[f].t != WJ_ARR) VB_NO(VU_E_DATA, "rules: 'foreign' is a list");
        r->fk = (VrFk *)edit_xcalloc(((size_t)d->node[f].n + 1) * sizeof *r->fk);
        uint64_t q = (uint64_t)f + 1;
        for (uint32_t z = 0; z < d->node[f].n; z++, q = wj_next(d, q)) {
            VrFk *o = &r->fk[r->nfk++];
            int64_t tb = vj_int(d, (int64_t)q, "table", -1), od = ov_get(d, (int64_t)q, "on_delete");
            if (!vj_known(d, (int64_t)q, infk, bad, sizeof bad)) VB_NO(VU_E_UNSUPPORTED, "foreign key: '%s' is not known here", bad);
            if (od >= 0 && !ov_is(d, od, "restrict")) VB_NO(VU_E_UNSUPPORTED, "foreign key: only \"on_delete\": \"restrict\" is known here");
            if (tb < 0 || vj_names(d, ov_get(d, (int64_t)q, "columns"), &o->col) || vj_names(d, ov_get(d, (int64_t)q, "to"), &o->to) || o->col.n != o->to.n) VB_NO(VU_E_DATA, "a foreign key needs \"columns\", the number of a \"table\" and as many columns \"to\"");
            o->table = (uint32_t)tb;
        }
    }
    if (t >= 0) {
        if (d->node[t].t != WJ_ARR) VB_NO(VU_E_DATA, "rules: 'checks' is a list");
        r->chk = (int64_t *)edit_xcalloc(((size_t)d->node[t].n + 1) * sizeof *r->chk); r->chk_name = (char **)edit_xcalloc(((size_t)d->node[t].n + 1) * sizeof *r->chk_name);
        uint64_t q = (uint64_t)t + 1; uint32_t nodes = 0;
        for (uint32_t z = 0; z < d->node[t].n; z++, q = wj_next(d, q)) {
            int64_t e = ov_get(d, (int64_t)q, "test");
            char *nm = vj_dup(d, ov_get(d, (int64_t)q, "name"));
            r->chk_name[r->nchk] = nm ? nm : v9_strdup("check"); r->chk[r->nchk++] = e;
            if (!vj_known(d, (int64_t)q, inchk, bad, sizeof bad)) VB_NO(VU_E_UNSUPPORTED, "check: '%s' is not known here", bad);
            int s = e < 0 ? -1 : vb_test_ok(d, (uint64_t)e, 0, 0, &nodes);
            if (s) VB_NO(s < 0 ? VU_E_DATA : VU_E_UNSUPPORTED, "check '%.60s': %s", r->chk_name[r->nchk - 1], s < 0 ? "this is no test (or it is too large)" : "a test that is not known here");
        }
    }
    int64_t vw = ov_get(d, r->root, "view"), wh = ov_get(d, vw, "where");
    uint32_t nodes = 0;
    if (vw >= 0 && (d->node[vw].t != WJ_OBJ || (wh >= 0 && vb_test_ok(d, (uint64_t)wh, 0, 0, &nodes)))) VB_NO(VU_E_DATA, "rules: the main view has a \"select\" list and one test \"where\"");
    return r;
}
static int vt_rules(const VReg *g, VrTab *t, VRules **out, char *err, size_t errlen) {
    int rc = vr_head(g, t, err, errlen);
    if (rc) return rc;
    if (!t->rules) {
        VdbBlock b;
        char e[200] = "";
        uint32_t j = box_g32(t->head), n = box_g32(t->head + 4);
        if ((rc = vb_unpack(t->head + 8 + j, n, &b, e, sizeof e))) { t->rules = (VRules *)edit_xcalloc(sizeof *t->rules); wj_init(&t->rules->d); t->rules->root = -1; t->rules->code = rc; snprintf(t->rules->why, sizeof t->rules->why, "%s", e); }
        else t->rules = vb_rules(&b);
        vdb_block_free(&b);
    }
    *out = t->rules;
    return VU_OK;
}

/* ---- values of a row, as a test sees them */
enum { VC_NULL, VC_BOOL, VC_INT, VC_UINT, VC_FLOAT, VC_DEC, VC_DATE, VC_TEXT, VC_OTHER };       /* UINT: only above the largest int64 */
typedef struct { int t; int64_t i; double f; int sc; const uint8_t *p; uint64_t n; const char *type; uint64_t len; } VCell;      /* sc: places or unit; len: of a list or object */
static void vc_node(const WJDoc *d, uint64_t x, VCell *o) {
    const WJNode *n = &d->node[x];
    memset(o, 0, sizeof *o);
    switch (n->t) {
    case WJ_NULL: o->t = VC_NULL; o->type = "null"; break;
    case WJ_FALSE: case WJ_TRUE: o->t = VC_BOOL; o->i = n->t == WJ_TRUE; o->type = "bool"; break;
    case WJ_INT: o->t = VC_INT; o->i = n->v.i; o->type = "number"; break;
    case WJ_FLOAT: o->t = VC_FLOAT; o->f = n->v.f; o->type = "number"; break;
    case WJ_STR: case WJ_BIG:
        o->t = VC_TEXT; o->p = d->text + n->v.s.a; o->n = n->v.s.b; o->type = n->t == WJ_BIG ? "number" : "text";
        if (n->t == WJ_BIG) { VuField f = {.type = "u8"}; uint8_t v[8]; if (vu_cast(&f, o->p, o->n, v) == 8) { o->t = VC_UINT; memcpy(&o->i, v, 8); } else { char *z = vu_dup(o->p, (size_t)o->n); o->t = VC_FLOAT; o->f = strtod(z, NULL); free(z); } }
        break;
    default: o->t = VC_OTHER; o->type = n->t == WJ_ARR ? "list" : "object"; o->len = n->t == WJ_ARR ? n->n : n->n / 2;
    }
}
static int vc_cell(const W5In *c, uint64_t r, WJBuf *tmp, VCell *o) {
    memset(o, 0, sizeof *o);
    o->type = "value";
    if (vu_null(c, r)) { o->type = "null"; return 0; }
    const uint8_t *v = (const uint8_t *)c->values;
    switch (c->kind) {
    case W5I_NUMBERS:
        if (c->nk == 'b') { o->t = VC_BOOL; o->i = v[r] != 0; }
        else if (c->nk == 'f') { o->t = VC_FLOAT; if (c->nw == 8) memcpy(&o->f, v + 8 * r, 8); else if (c->nw == 4) { float f; memcpy(&f, v + 4 * r, 4); o->f = f; } else { W5A a = w5a(c->values, c->rows, 2, 'f'); o->f = w5a_f(a, r); } }
        else { W5A a = w5a(c->values, c->rows, c->nw, c->nk); o->t = VC_INT; o->i = c->nk == 'u' ? (int64_t)w5a_u(a, r) : w5a_i(a, r); if (c->nk == 'u' && o->i < 0) o->t = VC_UINT; }
        return 0;
    case W5I_DATETIME: o->t = VC_DATE; memcpy(&o->i, v + 8 * r, 8); o->sc = c->unit; return 0;
    case W5I_DECIMAL: o->t = VC_DEC; memcpy(&o->i, v + 8 * r, 8); o->sc = c->places; return 0;
    case W5I_ARRAY: case W5I_CLIPS: case W5I_FILES: case W5I_STRUCT: case W5I_COMPLEX: case W5I_BYTES: o->t = VC_OTHER; return 0;
    default:
        o->t = VC_TEXT;
        return vu_cell_text(c, r, tmp, &o->p, &o->n);
    }
}
static int vc_dec(const uint8_t *p, uint64_t n, __int128 *v, int *sc) {      /* a number as text, exactly */
    uint64_t i = 0; int neg = 0, dot = 0, dig = 0;
    *v = 0; *sc = 0;
    if (n && (p[0] == '-' || p[0] == '+')) neg = p[i++] == '-';
    for (; i < n; i++) { if (p[i] == '.' && !dot) { dot = 1; continue; } if (p[i] < '0' || p[i] > '9' || ++dig > 36) return -1; *v = *v * 10 + (p[i] - '0'); *sc += dot; }
    if (neg) *v = -*v;
    return dig ? 0 : -1;
}
static int vc_exact(const VCell *a, __int128 *v, int *sc) {
    *sc = 0;
    if (a->t == VC_INT || a->t == VC_BOOL) *v = a->i;
    else if (a->t == VC_UINT) *v = (__int128)(uint64_t)a->i;
    else if (a->t == VC_DEC) { *v = a->i; *sc = a->sc; }
    else return -1;
    return 0;
}
/* -1, 0, 1; 2: cannot be compared */
static int vc_cmp(const VCell *a, const VCell *b) {
    __int128 x = 0, y = 0; int s = 0, t = 0;
    if (a->t == VC_TEXT && b->t == VC_TEXT) { uint64_t m = a->n < b->n ? a->n : b->n; int c = m ? memcmp(a->p, b->p, (size_t)m) : 0; return c ? (c < 0 ? -1 : 1) : a->n < b->n ? -1 : a->n > b->n; }
    if (a->t == VC_DATE || b->t == VC_DATE) {
        if (a->t == VC_DATE && b->t == VC_DATE) {
            if (a->sc == b->sc) return a->i < b->i ? -1 : a->i > b->i;
            WJBuf o = {0};                                           /* different units: both in the finer one, by way of the text */
            const VCell *lo = a->sc < b->sc ? a : b, *hi = lo == a ? b : a;
            w5_iso(lo->i, lo->sc, &o);
            VCell z = {.t = VC_TEXT, .p = o.p, .n = o.n};
            int c = vc_cmp(hi, &z);
            free(o.p);
            return c == 2 ? 2 : lo == a ? -c : c;
        }
        const VCell *q = a->t == VC_DATE ? a : b, *z = q == a ? b : a;
        int64_t v; int ok = 1, c;
        if (z->t == VC_TEXT) v = w5_parse_datetime(z->p, z->n, q->sc, &ok); else if (z->t == VC_INT) v = z->i; else return 2;
        if (!ok) return 2;
        c = q->i < v ? -1 : q->i > v;
        return q == a ? c : -c;
    }
    if (a->t == VC_TEXT || b->t == VC_TEXT) {                        /* large numbers and decimals are written as text */
        const VCell *q = a->t == VC_TEXT ? b : a, *z = q == a ? b : a;
        if (q->t == VC_NULL || q->t == VC_OTHER || q->t == VC_BOOL || vc_dec(z->p, z->n, &y, &t)) return 2;
        if (q->t == VC_FLOAT) { double w = (double)y / pow(10, t); int c = q->f < w ? -1 : q->f > w ? 1 : q->f == w ? 0 : 2; return c == 2 ? 2 : q == a ? c : -c; }
        if (vc_exact(q, &x, &s)) return 2;
        while (s < t) { if (x > (((__int128)1) << 120) || x < -(((__int128)1) << 120)) return 2; x *= 10; s++; }
        while (t < s) { if (y > (((__int128)1) << 120) || y < -(((__int128)1) << 120)) return 2; y *= 10; t++; }
        int c = x < y ? -1 : x > y;
        return q == a ? c : -c;
    }
    if (a->t == VC_OTHER || b->t == VC_OTHER || a->t == VC_NULL || b->t == VC_NULL || (a->t == VC_BOOL) != (b->t == VC_BOOL)) return 2;
    if (!vc_exact(a, &x, &s) && !vc_exact(b, &y, &t)) { while (s < t) { x *= 10; s++; } while (t < s) { y *= 10; t++; } return x < y ? -1 : x > y; }
    double f = a->t == VC_FLOAT ? a->f : (double)x / (vc_exact(a, &x, &s), pow(10, s)), g = 0;
    if (a->t != VC_FLOAT) { vc_exact(a, &x, &s); f = (double)x / pow(10, s); }
    if (b->t == VC_FLOAT) g = b->f; else { vc_exact(b, &y, &t); g = (double)y / pow(10, t); }
    return f < g ? -1 : f > g ? 1 : f == g ? 0 : 2;
}
typedef struct { const VRules *r; const W5In *in; uint32_t n; W5Keep keep; char say[160]; int broke; const char *col; uint32_t chk; } VEval;      /* the last: what ve_row found. broke: 0 a check (chk), 1 no value, 2 not in the list, 3 shape, 4 key (col) */
static int64_t ve_col(const VEval *e, const char *name) { return is_named(e->in, e->n, (const uint8_t *)name, (uint32_t)strlen(name)); }
static int ve_value(VEval *e, uint64_t x, uint64_t row, VCell *o) {
    const WJDoc *d = &e->r->d;
    if (d->node[x].t == WJ_ARR) {                                    /* length, type */
        VCell a;
        if (ve_value(e, wj_next(d, x + 1), row, &a)) return -1;
        memset(o, 0, sizeof *o);
        if (ov_is(d, (int64_t)x + 1, "type")) { o->t = VC_TEXT; o->p = (const uint8_t *)a.type; o->n = strlen(a.type); return 0; }
        if (a.t == VC_NULL) return 0;
        o->t = VC_INT;
        if (a.t == VC_TEXT) for (uint64_t k = 0; k < a.n; k++) o->i += (a.p[k] & 0xC0) != 0x80;      /* characters, not bytes */
        else if (a.t == VC_OTHER) o->i = (int64_t)a.len;
        else { snprintf(e->say, sizeof e->say, "a number has no length"); return -1; }
        return 0;
    }
    if (d->node[x].t != WJ_OBJ) { vc_node(d, x, o); return 0; }
    char *name = vj_dup(d, ov_get(d, (int64_t)x, "col"));
    int64_t c = ve_col(e, name), p = ov_get(d, (int64_t)x, "path");
    if (c < 0) { snprintf(e->say, sizeof e->say, "there is no column '%.80s'", name); free(name); return -1; }
    free(name);
    WJBuf *t = (WJBuf *)kalloc(&e->keep, sizeof *t);
    memset(t, 0, sizeof *t);
    const W5In *in = &e->in[c];
    int bad = vc_cell(in, row, t, o);
    if (t->p) edit_kept(&e->keep, t->p);
    if (bad) { snprintf(e->say, sizeof e->say, "a value of this kind cannot be tested"); return -1; }
    if (o->t == VC_NULL || (p < 0 && in->kind != W5I_DOCS && in->kind != W5I_TABLE)) return 0;
    if (in->kind != W5I_DOCS && in->kind != W5I_TABLE) { snprintf(e->say, sizeof e->say, "only a document has a path"); return -1; }
    WJDoc *j = (WJDoc *)edit_xmalloc(sizeof *j);
    wj_init(j);
    int64_t at = in->yaml ? wy_parse(j, o->p, o->n) : wj_parse(j, o->p, o->n);
    if (at < 0) { wj_free(j); free(j); snprintf(e->say, sizeof e->say, "the document cannot be read"); return -1; }
    if (p >= 0) {
        uint64_t s = (uint64_t)p + 1;
        for (uint32_t k = 0; k < d->node[p].n && at >= 0; k++, s = wj_next(d, s)) {
            if (d->node[s].t == WJ_INT) { int64_t want = d->node[s].v.i; if (j->node[at].t != WJ_ARR || want < 0 || want >= (int64_t)j->node[at].n) { at = -1; break; } uint64_t q = (uint64_t)at + 1; while (want--) q = wj_next(j, q); at = (int64_t)q; }
            else { char *key = vj_dup(d, (int64_t)s); at = strlen(key) == d->node[s].v.s.b ? ov_get(j, at, key) : -1; free(key); }
        }
    }
    if (at < 0) { memset(o, 0, sizeof *o); o->type = "null"; }       /* not there */
    else { vc_node(j, (uint64_t)at, o); if (o->p) o->p = (const uint8_t *)kdup(&e->keep, o->p, (size_t)o->n); }
    wj_free(j); free(j);
    return 0;
}
/* 0 no, 1 yes, 2 unknown (a null), -1 cannot be decided */
static int ve_test(VEval *e, uint64_t x, uint64_t row) {
    const WJDoc *d = &e->r->d;
    VCell a, b;
    if (d->node[x].t == WJ_TRUE) return 1;
    if (d->node[x].t == WJ_FALSE) return 0;
    if (d->node[x].t == WJ_OBJ) { if (ve_value(e, x, row, &a)) return -1; if (a.t == VC_NULL) return 2; if (a.t != VC_BOOL) { snprintf(e->say, sizeof e->say, "this is no truth value"); return -1; } return a.i != 0; }
    int64_t op = (int64_t)x + 1;
    uint32_t n = d->node[x].n - 1; uint64_t k = wj_next(d, x + 1);
    int is_and = ov_is(d, op, "and");
    if (is_and || ov_is(d, op, "or")) {
        int r = is_and;
        for (uint32_t q = 0; q < n; q++, k = wj_next(d, k)) { int z = ve_test(e, k, row); if (z < 0) return -1; if (z == !is_and) return z; if (z == 2) r = 2; }
        return r;
    }
    if (ov_is(d, op, "not")) { int z = ve_test(e, k, row); return z == 0 ? 1 : z == 1 ? 0 : z; }
    if (ve_value(e, k, row, &a)) return -1;
    if (ov_is(d, op, "is_null")) return a.t == VC_NULL;
    if (ov_is(d, op, "not_null")) return a.t != VC_NULL;
    k = wj_next(d, k);
    if (a.t == VC_NULL) return 2;
    if (ov_is(d, op, "between")) {
        int lo, hi;
        if (ve_value(e, k, row, &b)) return -1;
        lo = b.t == VC_NULL ? 3 : vc_cmp(&a, &b);
        if (ve_value(e, wj_next(d, k), row, &b)) return -1;
        hi = b.t == VC_NULL ? 3 : vc_cmp(&a, &b);
        if (lo == 2 || hi == 2) goto no;
        if (lo == -1 || hi == 1) return 0;
        return lo == 3 || hi == 3 ? 2 : 1;
    }
    if (ov_is(d, op, "in")) {
        int r = 0;
        for (uint32_t q = 1; q < n; q++, k = wj_next(d, k)) { if (ve_value(e, k, row, &b)) return -1; if (b.t == VC_NULL) { r = 2; continue; } if (vc_cmp(&a, &b) == 0) return 1; }
        return r;
    }
    if (ve_value(e, k, row, &b)) return -1;
    if (b.t == VC_NULL) return 2;
    if (ov_is(d, op, "prefix")) { if (a.t != VC_TEXT || b.t != VC_TEXT) goto no; return a.n >= b.n && !memcmp(a.p, b.p, (size_t)b.n); }
    {
        int c = vc_cmp(&a, &b), ne = ov_is(d, op, "ne");
        if (ov_is(d, op, "eq")) return c == 0;
        if (ne) return c != 0;
        if (c == 2) { if (a.t == VC_FLOAT || b.t == VC_FLOAT) return 0; goto no; }      /* NaN is in no order */
        return ov_is(d, op, "lt") ? c < 0 : ov_is(d, op, "le") ? c <= 0 : ov_is(d, op, "gt") ? c > 0 : c >= 0;
    }
no:
    snprintf(e->say, sizeof e->say, "these two values cannot be compared");
    return -1;
}

/* what the first rule that row r breaks is; 0: it breaks none. in: at least the columns that rules name; a column that is not there is not tested (some 1: nor are its checks) */
typedef struct { char *rule; char detail[240]; } VBroke;
typedef struct { const VEval *e; int all; } VHave;
static void ve_have(void *p, const char *name) { VHave *h = (VHave *)p; if (ve_col(h->e, name) < 0) h->all = 0; }
static int ve_row(VEval *e, uint64_t row, int some, char *rule, size_t rn, char *say, size_t sn) {
    const VRules *r = e->r;
    WJBuf t = {0};
    int bad = 0;
    for (uint32_t k = 0; k < r->ncol && !bad; k++) {
        const VrCol *c = &r->col[k];
        int64_t at = ve_col(e, c->name);
        if (at < 0) continue;
        const W5In *in = &e->in[at];
        if (vu_null(in, row)) { if (c->not_null) { bad = 1; e->broke = 1; e->col = c->name; snprintf(rule, rn, "not_null"); snprintf(say, sn, "column '%.80s' has no value", c->name); } continue; }
        if (c->values >= 0) {
            VCell a, b; int hit = 0;
            if (vc_cell(in, row, &t, &a)) hit = 1;
            uint64_t q = (uint64_t)c->values + 1;
            for (uint32_t z = 0; z < r->d.node[c->values].n && !hit; z++, q = wj_next(&r->d, q)) { vc_node(&r->d, q, &b); hit = vc_cmp(&a, &b) == 0; }
            if (!hit) { bad = 1; e->broke = 2; e->col = c->name; snprintf(rule, rn, "values"); snprintf(say, sn, "column '%.80s' has a value that is not in its list", c->name); }
        }
        if (c->shape >= 0 && !bad && in->kind == W5I_ARRAY) {
            const uint32_t *sh = in->arr.shape ? in->arr.shape : in->arr.shapes + row * in->arr.ndim;
            uint64_t q = (uint64_t)c->shape + 1; int ok = r->d.node[c->shape].n == in->arr.ndim;
            for (uint32_t z = 0; z < in->arr.ndim && ok; z++, q = wj_next(&r->d, q)) ok = r->d.node[q].t == WJ_NULL || (r->d.node[q].t == WJ_INT && r->d.node[q].v.i == (int64_t)sh[z]);      /* null: any length */
            if (!ok) { bad = 1; e->broke = 3; e->col = c->name; snprintf(rule, rn, "shape"); snprintf(say, sn, "column '%.80s' has a value of another shape", c->name); }
        }
    }
    if (r->has_key) for (uint32_t k = 0; k < r->uniq[0].n && !bad; k++) { int64_t at = ve_col(e, r->uniq[0].c[k]); if (at >= 0 && vu_null(&e->in[at], row)) { bad = 1; e->broke = 4; e->col = r->uniq[0].c[k]; snprintf(rule, rn, "key"); snprintf(say, sn, "column '%.80s' of the key has no value", r->uniq[0].c[k]); } }
    for (uint32_t k = 0; k < r->nchk && !bad; k++) {
        VHave h = {e, 1};
        if (some) { vb_test_cols(&r->d, (uint64_t)r->chk[k], ve_have, &h); if (!h.all) continue; }
        int z = ve_test(e, (uint64_t)r->chk[k], row);
        if (z == 0 || z < 0) { bad = 1; e->broke = 0; e->chk = k; snprintf(rule, rn, "%.100s", r->chk_name[k]); snprintf(say, sn, "%s", z ? e->say : "the test is not true"); }
    }
    free(t.p);
    if (e->keep.n) w5b_keep_free(&e->keep);
    return bad;
}
#include "faults.c"
int64_t vdb_check(const VdbBlock *b, const W5In *cols, uint32_t n, uint8_t *bad, char *err, size_t errlen) {
    VU_ERR;
    if (!b || (!cols && n)) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    VRules *r = vb_rules(b);
    int64_t count = 0;
    if (r->code) count = vu_fail(err, errlen, r->code, "%s", r->why);
    else {
        VEval e = {.r = r, .in = cols, .n = n};
        char rule[120], say[240];
        for (uint64_t q = 0; n && q < cols[0].rows; q++) {
            int z = ve_row(&e, q, 1, rule, sizeof rule, say, sizeof say);
            if (bad) bad[q] = (uint8_t)z;
            if (z && !count++) snprintf(err, errlen, "row %llu: %s: %s", (unsigned long long)q, rule, say);
        }
    }
    vrules_free(r);
    return count;
}

/* ---- the rules of a table while it is written */

static __thread int vt_routing;                                      /* the rows at hand belong to the partition they are written to */
static int vt_part_ok(const VReg *g, VrDb *d, const VrTab *t, const struct Change_ *c, char *err, size_t errlen);
static __thread uint64_t vt_seen;                                    /* the schema version the rows of the change under way were tested with */
#define VT_NO(code, ...) (vt_code = vu_fail(err, errlen, (code), __VA_ARGS__))
static int vt_class(const char *err) { int c = vt_code ? vt_code : vu_classify(0, err); vt_code = 0; return c; }

static uint32_t vt_root(const VrTab *t) { return t->parent != VR_NONE ? t->parent : t->no; }
static int vt_has_parts(const VrDb *d, const VrTab *t) { for (uint32_t k = 0; k < d->nt; k++) if (d->t[k].parent == t->no) return 1; return 0; }
static int vt_parted(const VrTab *t) { WJDoc j; int64_t x = vt_json(t, &j); int r = ov_is(&j, ov_get(&j, ov_get(&j, x, "storage"), "layout"), "partitioned"); wj_free(&j); return r; }
/* every column the rules speak of. view: also those of the main view */
static void vb_names(const VRules *r, int view, VNames *o) {
    const WJDoc *d = &r->d;
    for (uint32_t k = 0; k < r->ncol; k++) { vn_add(o, r->col[k].name); for (uint32_t q = 0; q < r->col[k].from.n; q++) vn_add(o, r->col[k].from.c[q]); }
    for (uint32_t k = 0; k < r->nuniq; k++) { for (uint32_t q = 0; q < r->uniq[k].n; q++) vn_add(o, r->uniq[k].c[q]); if (r->uif[k] >= 0) vb_test_cols(d, (uint64_t)r->uif[k], vn_add, o); }
    for (uint32_t k = 0; k < r->nfk; k++) for (uint32_t q = 0; q < r->fk[k].col.n; q++) vn_add(o, r->fk[k].col.c[q]);
    for (uint32_t k = 0; k < r->nchk; k++) vb_test_cols(d, (uint64_t)r->chk[k], vn_add, o);
    int64_t v = view ? ov_get(d, r->root, "view") : -1, s = ov_get(d, v, "select"), w = ov_get(d, v, "where");
    if (s >= 0 && d->node[s].t == WJ_ARR) { uint64_t c = (uint64_t)s + 1; for (uint32_t k = 0; k < d->node[s].n; k++, c = wj_next(d, c)) if (d->node[c].t == WJ_OBJ) vb_test_cols(d, c, vn_add, o); }
    if (w >= 0) vb_test_cols(d, (uint64_t)w, vn_add, o);
}
static int vt_row_rules(const VRules *r) { return r->ncol || r->nchk || r->has_key; }
static int vt_rows_ok(const VRules *r, const W5In *in, uint32_t n, uint64_t first, const char *db, const char *table, char *err, size_t errlen) {
    VEval e = {.r = r, .in = in, .n = n};
    char rule[120], say[240];
    if (!vt_row_rules(r) || !n) return VU_OK;
    for (uint64_t q = 0; q < in[0].rows; q++) if (ve_row(&e, q, 0, rule, sizeof rule, say, sizeof say)) {
        VT_NO(VU_E_DATA, "table '%s', row %llu: %s: %s", table, VU_U(first + q), rule, say);
        vf_rows(&e, q, in[0].rows, db, table, NULL, 0, -1, 0, err);
        return VU_E_DATA;
    }
    return VU_OK;
}

typedef struct { W5In *in; uint32_t n; uint64_t rows; W5Keep keep; } VRows;
static void vt_rows_free(VRows *v) { free(v->in); w5b_keep_free(&v->keep); memset(v, 0, sizeof *v); }
static int vt_rows_get(W5Many *s, const uint32_t *cols, uint32_t nc, const uint64_t *ids, uint64_t start, uint64_t n, VRows *o, char *err, size_t errlen) {
    memset(o, 0, sizeof *o);
    W5Val *v = (W5Val *)edit_xcalloc(((size_t)nc + 1) * sizeof *v);
    o->in = (W5In *)edit_xcalloc(((size_t)nc + 1) * sizeof *o->in); o->n = nc; o->rows = n;
    int rc = !nc ? 0 : ids ? w5set_take(s, cols, nc, ids, n, v, err, errlen) : w5set_read_columns(s, cols, nc, start, n, 1, v, err, errlen), got = !rc;
    for (uint32_t k = 0; k < nc && got; k++) { uint32_t lc; W5R *r0 = w5set_home(s, cols[k], &lc); if (!rc) rc = val_in(r0, lc, &v[k], &o->in[k], &o->keep, err, errlen); w5v_free(&v[k]);
        if (rc || !nested_type(w5set_col_dtype(s, cols[k]))) continue;
        uint64_t *at = (uint64_t *)edit_xmalloc(n * 8 + 8);
        for (uint64_t q = 0; q < n; q++) at[q] = ids ? ids[q] : start + q;
        rc = yaml_in(s, cols[k], at, n, &o->in[k], &o->keep, err, errlen);
        free(at);
    }
    free(v);
    if (rc) vt_rows_free(o);
    return rc ? -1 : 0;
}
static uint32_t *vt_cols(const W5Many *s, const VNames *n, char *err, size_t errlen) {
    uint32_t *c = (uint32_t *)edit_xmalloc(((size_t)n->n + 1) * 4);
    for (uint32_t k = 0; k < n->n; k++) {
        int64_t x = w5set_find_name(s, (const uint8_t *)n->c[k], (uint32_t)strlen(n->c[k]));
        if (x < 0) { free(c); VT_NO(VU_E_SCHEMA, "the rules name a column '%s' that the table does not have", n->c[k]); return NULL; }
        c[k] = (uint32_t)x;
    }
    return c;
}
static int vt_in_cols(const W5In *in, uint32_t n, const VNames *names, const W5In **out, char *err, size_t errlen) {
    for (uint32_t k = 0; k < names->n; k++) {
        int x = is_named(in, n, (const uint8_t *)names->c[k], (uint32_t)strlen(names->c[k]));
        if (x < 0) return VT_NO(VU_E_SCHEMA, "column '%s' is missing", names->c[k]);
        out[k] = &in[x];
    }
    return VU_OK;
}
/* the values of several columns of one row as bytes: equal bytes, equal values. 1; 0: one of them is null; -1: no key type */
static int vk_of(const W5In *const *c, uint32_t n, uint64_t r, WJBuf *b) {
    static const W5Val none;
    b->n = 0;
    for (uint32_t k = 0; k < n; k++) {
        uint8_t kb[24]; const uint8_t *p; uint64_t l;
        int got = vu_null(c[k], r) ? 0 : ups_key_in(c[k], r, &none, kb, &p, &l);
        if (got <= 0) return got;
        wjb_put(b, &l, 8); wjb_put(b, p, l);
    }
    return 1;
}
static int vk_add(W5Map *m, const W5In *const *c, uint32_t n, uint64_t rows, int once, uint64_t *twice, char *err, size_t errlen) {
    WJBuf b = {0};
    int rc = VU_OK;
    for (uint64_t r = 0; r < rows && !rc; r++) {
        int got = vk_of(c, n, r, &b), added = 1;
        if (got < 0) rc = VT_NO(VU_E_UNSUPPORTED, "a column of this type cannot be part of a key");
        else if (got) w5map_put(m, b.p, b.n, &added);
        if (!added && once) { *twice = r; rc = 1; }
    }
    free(b.p);
    return rc;
}
#define VK_FEW 16                                                    /* so many values are looked up one by one, with what the file knows of its chunks, not in every row */
static int vk_whole(W5Many *s, uint32_t col) { uint32_t d = w5set_col_dtype(s, col); return (d >= 0x50 && d <= 0x53) || (d >= 0x40 && d <= 0x42) || (d == 0x43 && w5set_dt_unit(s, col) < 0); }      /* a column of whole numbers */
static int vk_cmp(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }
/* the rows in which one of these values stands, ascending. 0: look at every row, it is not worth it or cannot be told */
static int vk_rows(W5Many *s, uint32_t col, const uint8_t *const *v, const uint64_t *len, uint32_t n, uint64_t **rows, uint64_t *nr) {
    char e[200];
    *rows = NULL; *nr = 0;
    for (uint32_t k = 0; k < n; k++) {
        uint64_t *o = NULL, m = 0;
        if (w5set_find(s, col, v[k], len[k], v[k], len[k], &o, &m, e, sizeof e) || *nr + m > s->rows / 4 + 64) { free(o); free(*rows); *rows = NULL; return 0; }
        *rows = (uint64_t *)conv_xrealloc(*rows, (size_t)(*nr + m) * 8 + 8);
        if (m) memcpy(*rows + *nr, o, (size_t)m * 8);
        *nr += m;
        free(o);
    }
    qsort(*rows, (size_t)*nr, 8, vk_cmp);
    uint64_t m = 0;
    for (uint64_t k = 0; k < *nr; k++) if (!m || (*rows)[k] != (*rows)[m - 1]) (*rows)[m++] = (*rows)[k];
    *nr = m;
    return 1;
}
/* the same for the first column of the keys in m, as vk_of writes them */
static int vk_near(W5Many *s, uint32_t col, const W5Map *m, uint64_t **rows, uint64_t *nr) {
    const uint8_t *v[VK_FEW]; uint64_t len[VK_FEW]; char num[VK_FEW][24];
    int whole = m->n <= VK_FEW && s->rows > 4096 && vk_whole(s, col);
    if (m->n > VK_FEW || s->rows <= 4096 || (!whole && w5set_col_dtype(s, col) != 0x90)) return 0;
    for (uint32_t k = 0; k < m->n; k++) {
        const uint8_t *p = m->kb + m->ko[k];
        memcpy(&len[k], p, 8); v[k] = p + 8;
        if (!whole) continue;
        if (len[k] != 9 || (p[8] != 'p' && p[8] != 'm')) return 0;
        uint64_t x; memcpy(&x, p + 9, 8);
        len[k] = (uint64_t)(p[8] == 'm' ? snprintf(num[k], sizeof num[k], "%lld", (long long)(int64_t)x) : snprintf(num[k], sizeof num[k], "%llu", VU_U(x)));
        v[k] = (const uint8_t *)num[k];
    }
    return vk_rows(s, col, v, len, m->n, rows, nr);
}
/* how often each key is in the table; row: the last row that has it */
static int vk_count(W5Many *s, const VNames *cols, const W5Map *m, uint32_t *count, uint64_t *row, char *err, size_t errlen) {
    if (!m->n) return VU_OK;
    uint32_t *c = vt_cols(s, cols, err, errlen);
    if (!c) return VU_E_SCHEMA;
    const W5In **p = (const W5In **)edit_xmalloc(((size_t)cols->n + 1) * sizeof *p);
    WJBuf b = {0};
    int rc = VU_OK;
    uint64_t *ids = NULL, n = 0;
    if (!vk_near(s, c[0], m, &ids, &n)) n = s->rows;
    for (uint64_t at = 0; at < n && !rc; at += KEY_BATCH) {
        VRows v;
        if (vt_rows_get(s, c, cols->n, ids ? ids + at : NULL, at, n - at < KEY_BATCH ? n - at : KEY_BATCH, &v, err, errlen)) { rc = vu_classify(0, err); break; }
        for (uint32_t k = 0; k < cols->n; k++) p[k] = &v.in[k];
        for (uint64_t r = 0; r < v.rows; r++) {
            int64_t e = vk_of(p, cols->n, r, &b) == 1 ? w5map_get(m, b.p, b.n) : -1;
            if (e >= 0) { count[e]++; if (row) row[e] = ids ? ids[at + r] : at + r; }
        }
        vt_rows_free(&v);
    }
    free(ids); free(b.p); free(p); free(c);
    return rc;
}
static void vn_text(const VNames *n, WJBuf *o) { for (uint32_t k = 0; k < n->n; k++) { if (k) vu_s(o, ", "); vu_s(o, n->c[k]); } wjb_put(o, "", 1); }

/* what has to be looked up when the change is complete */
static VPend *vt_pend(VTx *x, int parent, uint32_t db, uint32_t child, uint32_t up, const VrFk *f) {
    for (uint32_t k = 0; k < x->npend; k++) {
        VPend *p = &x->pend[k];
        int same = p->parent == parent && p->db == db && p->child == child && p->up == up && p->ccol.n == f->col.n;
        for (uint32_t q = 0; q < f->col.n && same; q++) same = !strcmp(p->ccol.c[q], f->col.c[q]) && !strcmp(p->pcol.c[q], f->to.c[q]);
        if (same) return p;
    }
    x->pend = (VPend *)conv_xrealloc(x->pend, ((size_t)x->npend + 1) * sizeof *x->pend);
    VPend *p = &x->pend[x->npend++];
    memset(p, 0, sizeof *p);
    p->parent = parent; p->db = db; p->child = child; p->up = up;
    for (uint32_t q = 0; q < f->col.n; q++) { vn_add(&p->ccol, f->col.c[q]); vn_add(&p->pcol, f->to.c[q]); }
    w5map_init(&p->keys);
    return p;
}
static void vt_pend_as(VPend *p, const W5In *const *in, uint32_t n) { if (p->as) return; p->as = (VPAs *)edit_xcalloc(((size_t)n + 1) * sizeof *p->as); for (uint32_t k = 0; k < n; k++) { p->as[k].kind = in[k]->kind; p->as[k].unit = in[k]->unit; } }
static W5Many *vt_open_tab(const char *file, const VReg *r, VrDb *d, VrTab *t, char *err, size_t errlen) {
    if (vr_db_name(r, d, err, errlen) || vr_head(r, t, err, errlen)) return NULL;
    char *a = vdb_address(file, d->name, t->name);
    W5Many *s = w5set_open_ex(a, 2, !vt_inside(a), err, errlen);
    free(a);
    return s;
}
/* the same over a table with all its partitions */
static int vk_count_all(const char *file, const VReg *r, VrDb *d, uint32_t no, const VNames *cols, const W5Map *m, uint32_t *count, char *err, size_t errlen) {
    for (uint32_t k = 0; k < d->nt; k++) {
        if (vt_root(&d->t[k]) != no || !d->t[k].nseg) continue;
        W5Many *s = vt_open_tab(file, r, d, &d->t[k], err, errlen);
        if (!s) return vu_classify(0, err);
        int rc = vk_count(s, cols, m, count, NULL, err, errlen);
        w5set_close(s);
        if (rc) return rc;
    }
    return VU_OK;
}
/* -> how many of the keys break the foreign key, < 0: error */
static int64_t vt_pend_test(const char *file, const VReg *r, const VPend *p, uint32_t *few, uint32_t *nfew, char *err, size_t errlen) {      /* few: up to VF_MOST of them */
    if (!p->keys.n) return 0;
    VrDb *d = vr_find_db_no(r, p->db);
    if (!d || vr_db_in(r, d, err, errlen)) return d ? VU_E_CORRUPT : 0;
    if (!vr_find_no(d, p->child)) return 0;                          /* the child is gone too */
    uint32_t *up = (uint32_t *)edit_xcalloc((size_t)p->keys.n * 4 + 4), *down = (uint32_t *)edit_xcalloc((size_t)p->keys.n * 4 + 4);
    int64_t bad = 0, missing = 0;
    int rc = vk_count_all(file, r, d, p->up, &p->pcol, &p->keys, up, err, errlen);
    for (uint64_t k = 0; k < p->keys.n; k++) missing += !up[k];
    if (!rc && p->parent && missing) rc = vk_count_all(file, r, d, p->child, &p->ccol, &p->keys, down, err, errlen);
    for (uint64_t k = 0; k < p->keys.n && !rc; k++) if (!up[k] && (!p->parent || down[k])) { bad++; if (few && *nfew < VF_MOST) few[(*nfew)++] = (uint32_t)k; }
    free(up); free(down);
    return rc ? rc : bad;
}
static int vt_references(VTx *x, char *err, size_t errlen) {
    for (uint32_t k = 0; k < x->npend; k++) {
        const VPend *p = &x->pend[k];
        uint32_t few[VF_MOST], nfew = 0; int64_t bad = vt_pend_test(x->file, x->r, p, vt_faults ? few : NULL, &nfew, err, errlen);
        if (bad < 0) return (int)bad;
        if (!bad) continue;
        VrDb *d = vr_find_db_no(x->r, p->db);
        VrTab *c = vr_find_no(d, p->child), *u = vr_find_no(d, p->up);
        if (vr_head(x->r, c, err, errlen) || (u && vr_head(x->r, u, err, errlen))) return VU_E_CORRUPT;
        WJBuf cn = {0};
        vn_text(&p->ccol, &cn);
        int rc = p->parent ? VT_NO(VU_E_DATA, "foreign key: rows of table '%s' (%s) still point to %lld values that would go from table '%s'", c->name, (const char *)cn.p, (long long)bad, u ? u->name : "?")
                           : VT_NO(VU_E_DATA, "foreign key: %lld values of table '%s' (%s) are not in table '%s'", (long long)bad, c->name, (const char *)cn.p, u ? u->name : "?");
        free(cn.p);
        if (vt_faults && !vr_db_name(x->r, d, (char[200]){0}, 200)) {      /* the values: of the table that lacks them, or that they would go from */
            vf_new(err); const VNames *n = p->parent ? &p->pcol : &p->ccol; const char *of = p->parent && u ? u->name : c->name, *other = p->parent ? c->name : u ? u->name : "?";
            for (uint32_t z = 0; z < nfew; z++) {
                VFault *v = vf_add(d->name, of, p->parent ? "referenced" : "foreign", "foreign", p->parent ? "rows of another table still point to this value" : "the value is not in the other table", -1, -1, n); if (!v) break;
                vu_s(&v->head, ",\"other\":"); vu_q(&v->head, other); const uint64_t a = p->keys.ko[few[z]]; vf_key(n, p->as, p->keys.kb + a, p->keys.ko[few[z] + 1] - a, &v->vals);
            }
            vt_faults->total = (uint64_t)bad;
        }
        return rc;
    }
    return VU_OK;
}

/* a table that others point to: the values of these rows (ids NULL: all) go, or may change. only: columns that change, NULL: the rows go */
static int vt_values_go(VTx *x, VrDb *d, VrTab *t, W5Many *s, const uint64_t *ids, uint64_t n, const W5In *only, uint32_t nonly, char *err, size_t errlen) {
    int rc = VU_OK;
    uint32_t me = vt_root(t);
    for (uint32_t k = 0; k < d->nt && !rc; k++) {
        VrTab *c = &d->t[k];
        VRules *r;
        if (c->parent != VR_NONE) continue;
        if ((rc = vt_rules(x->r, c, &r, err, errlen))) return rc;
        for (uint32_t f = 0; f < r->nfk && !rc; f++) {
            if (r->fk[f].table != me) continue;
            int hit = !only;
            for (uint32_t q = 0; q < r->fk[f].to.n && !hit; q++) hit = is_named(only, nonly, (const uint8_t *)r->fk[f].to.c[q], (uint32_t)strlen(r->fk[f].to.c[q])) >= 0;
            if (!hit) continue;
            uint32_t *cols = vt_cols(s, &r->fk[f].to, err, errlen);
            if (!cols) return VU_E_SCHEMA;
            VPend *p = vt_pend(x, 1, d->no, c->no, me, &r->fk[f]);
            const W5In **in = (const W5In **)edit_xmalloc(((size_t)r->fk[f].to.n + 1) * sizeof *in);
            uint64_t all = ids ? n : s->rows;
            for (uint64_t at = 0; at < all && !rc; at += KEY_BATCH) {
                VRows v;
                uint64_t m = all - at < KEY_BATCH ? all - at : KEY_BATCH;
                if (vt_rows_get(s, cols, r->fk[f].to.n, ids ? ids + at : NULL, at, m, &v, err, errlen)) { rc = vu_classify(0, err); break; }
                for (uint32_t q = 0; q < r->fk[f].to.n; q++) in[q] = &v.in[q];
                vt_pend_as(p, in, r->fk[f].to.n); rc = vk_add(&p->keys, in, r->fk[f].to.n, m, 0, NULL, err, errlen);
                vt_rows_free(&v);
            }
            free(in); free(cols);
        }
    }
    return rc;
}
/* the foreign keys of the table itself, for these rows of it */
static int vt_values_come(VTx *x, VrDb *d, VrTab *t, const VRules *r, const W5In *in, uint32_t n, const W5In *only, uint32_t nonly, char *err, size_t errlen) {
    int rc = VU_OK;
    for (uint32_t f = 0; f < r->nfk && !rc; f++) {
        int hit = !only;
        for (uint32_t q = 0; q < r->fk[f].col.n && !hit; q++) hit = is_named(only, nonly, (const uint8_t *)r->fk[f].col.c[q], (uint32_t)strlen(r->fk[f].col.c[q])) >= 0;
        if (!hit) continue;
        const W5In **c = (const W5In **)edit_xmalloc(((size_t)r->fk[f].col.n + 1) * sizeof *c);
        if (!(rc = vt_in_cols(in, n, &r->fk[f].col, c, err, errlen))) { VPend *p = vt_pend(x, 0, d->no, vt_root(t), r->fk[f].table, &r->fk[f]); vt_pend_as(p, c, r->fk[f].col.n); rc = vk_add(&p->keys, c, r->fk[f].col.n, c[0]->rows, 0, NULL, err, errlen); }
        free(c);
    }
    return rc;
}

static int vt_structured(const char *type) {
    static const char *const other[] = {"json", "yaml", "table", "vector", "matrix", "tensor", "image", "video", "audio", "av", "struct", "complex", "vcol"};
    for (size_t k = 0; k < sizeof other / sizeof *other; k++) if (!strcmp(type, other[k])) return 0;
    return 1;
}
static int qz_ok(const VRules *r, const VuSchema *s, char *err, size_t errlen);      /* computed columns: db/sql/calc.c */
static int qz_fill(const VRules *r, const VuSchema *s, W5In *in, W5Keep *keep, char *err, size_t errlen);
static __thread int vt_calc_ok;                                      /* the computed columns of the change under way were filled by vd_run */
static __thread int vt_back;                                         /* a command takes a table back to a version (vt_restore). 1: triggers are left out on purpose; 2: the programs of the file are not approved */
static int vt_inner(const VRules *r, const VuField *f, char *err, size_t errlen) {
    if (r->inner == VDB_BOTH) return VU_OK;
    for (uint32_t k = 0; r->has_key && k < r->uniq[0].n; k++) if (strlen(r->uniq[0].c[k]) == f->name_len && !memcmp(r->uniq[0].c[k], f->name, f->name_len)) return VU_OK;
    if (vt_structured(f->type) == (r->inner == VDB_STRUCTURED)) return VU_OK;
    return VT_NO(VU_E_SCHEMA, "column '%.*s' has the type %s, but this table is for %s columns only", (int)f->name_len, f->name, f->type, r->inner == VDB_STRUCTURED ? "structured" : "unstructured");
}
/* do rules and columns go together? */
static int vt_fit(const VRules *r, const VuSchema *s, char *err, size_t errlen) {
    if (r->code) return VT_NO(r->code, "%s", r->why);
    int rc = VU_OK;
    if (!s->n) return VU_OK;                                         /* the columns are not known yet: the first rows say them */
    VNames n = {0};
    vb_names(r, 1, &n);
    for (uint32_t k = 0; k < n.n && !rc; k++) if (vu_schema_find(s, n.c[k], strlen(n.c[k])) < 0) rc = VT_NO(VU_E_SCHEMA, "the rules name a column '%s' that the table does not have", n.c[k]);
    vnames_free(&n);
    for (uint32_t k = 0; k < s->n && !rc; k++) rc = vt_inner(r, &s->f[k], err, errlen);
    for (uint32_t k = 0; k < r->nuniq && !rc; k++) for (uint32_t q = 0; q < r->uniq[k].n && !rc; q++) if (!vt_structured(s->f[vu_schema_find(s, r->uniq[k].c[q], strlen(r->uniq[k].c[q]))].type)) rc = VT_NO(VU_E_SCHEMA, "column '%s' cannot be part of a key: its type has no order", r->uniq[k].c[q]);
    if (!rc && r->calc) rc = qz_ok(r, s, err, errlen);
    return rc;
}
static int vt_schema(W5Many *s, VuSchema *o) {      /* as vu_schema_of, without a look into the documents */
    memset(o, 0, sizeof *o);
    for (uint32_t c = 0; c < w5set_ncols(s); c++) {
        uint32_t nl, dt = w5set_col_dtype(s, c);                     /* w5set_col_info counts the nulls: with changes that wait it reads the whole column */
        const uint8_t *nm = w5set_col_name(s, c, &nl);
        VuField *f = vu_field_new(o, nm, nl);
        int u = w5set_dt_unit(s, c);
        snprintf(f->type, sizeof f->type, "%s", u >= 0 ? "datetime" : w5r_type_name(dt));
        if (u >= 0) f->unit = u;
        if (dt >= W5T_DECIMAL) f->places = (int)(dt - W5T_DECIMAL);
        f->form = form_col(s, c);
        f->nullable = 1;
    }
    return VU_OK;
}
static void vt_schema_in(const W5In *in, uint32_t n, VuSchema *o) {
    memset(o, 0, sizeof *o);
    for (uint32_t k = 0; k < n; k++) {
        VuField t, *f = vu_field_new(o, in[k].name, in[k].name_len);
        vu_in_field(&in[k], &t);
        vu_field_like(f, &t); f->nullable = 1;
        vu_field_done(&t);
    }
}
/* the columns of a table: from its segments, or as the head declares them. n = 0: nobody has said yet */
static int vt_fields(const char *file, const VReg *r, VrDb *d, VrTab *t, VuSchema *o, char *err, size_t errlen) {
    memset(o, 0, sizeof *o);
    int rc = vr_head(r, t, err, errlen);
    if (rc) return rc;
    if (t->nseg) {
        if (vr_db_name(r, d, err, errlen)) return vu_classify(0, err);
        char *a = vdb_address(file, d->name, t->name);
        W5Many *s = w5set_open_few(a, !vt_inside(a), err, errlen);
        free(a);
        if (!s) return vu_classify(0, err);
        rc = vt_schema(s, o);
        w5set_close(s);
        return rc;
    }
    if (t->parent != VR_NONE) { VrTab *up = vr_find_no(d, t->parent); return up && up->parent == VR_NONE ? vt_fields(file, r, d, up, o, err, errlen) : VR_BAD("a partition without its table"); }
    WJDoc j; int64_t x = vt_json(t, &j), c = ov_get(&j, x, "columns");
    WJBuf b = {0};
    if (c >= 0) { wj_dump(&j, (uint64_t)c, 0, &b); rc = vu_schema_parse(b.p, b.n, o, err, errlen); }
    free(b.p); wj_free(&j);
    return rc;
}
static int vt_declared(const char *path, VuSchema *o, char *err, size_t errlen) {
    int own; VrDb *d; VrTab *t;
    VReg *r = vt_reg(path, &own, err, errlen);
    memset(o, 0, sizeof *o);
    if (!r) return vu_classify(0, err);
    char *f = vt_file(path);
    int rc = vt_find(r, path, &d, &t, err, errlen);
    if (!rc) rc = vt_fields(f, r, d, t, o, err, errlen);
    free(f);
    if (own) vr_free(r);
    return rc;
}
static void vt_declare(VrTab *t, const VuSchema *s) {                 /* NULL: the segments say it now */
    WJBuf b = {0};
    if (s) vu_schema_json(s, &b);
    vr_head_member(t, "columns", s ? (const char *)b.p : NULL, b.n);
    free(b.p);
}

/* The keys are held in memory by whoever has the lease: the lock on file.lease. It ends with the process, so nothing is left over after a crash */
static __thread int vt_leased;                                       /* this thread writes for the one who has it */
static int vt_is_keys(const char *db, const char *table) { return db && db[0] == 'd' && db[1] == 'b' && db[2] >= '0' && db[2] <= '9' && (!table || !strcmp(table, "keys")); }
static int vt_lease_free(const char *file, char *err, size_t errlen) {      /* with the writers' lock */
    if (vt_leased) return VU_OK;
    char *lp = vu_join(file, ".lease"); int fd = v9_open(lp, (O_RDWR | O_CLOEXEC) | O_BINARY), no = 0;
    free(lp);
    if (fd < 0) return VU_OK;
    if (VCOL_FLOCK(fd, 1, "lease")) no = 1; else VCOL_FUNLOCK(fd);
    v9_close_fd(fd);
    return no ? vu_fail(err, errlen, VU_E_BUSY, "the keys in this file are held by a program that is running: change them through it") : VU_OK;
}
static int vt_may_write(const VReg *g, const char *path, VrTab *t, VRules **out, char *err, size_t errlen) {
    int rc = vt_rules(g, t, out, err, errlen);
    if (rc) return rc;
    if ((*out)->code) return VT_NO((*out)->code, "table '%s' cannot be written: %s", t->name, (*out)->why);
    const char *db = strchr(path, '\x1f');
    if (db && !vt_leased && !strcmp(t->name, "keys") && vt_is_keys(db + 1, NULL)) { char *f = vt_file(path); rc = vt_lease_free(f, err, errlen); free(f); if (rc) return rc; }
    if (((*out)->flags & VDB_F_COMPANION) && !vt_no_companion) {
        char *f = vt_file(path), *c = vu_join(f, ".db");
        V9Stat st;
        int gone = v9_stat(c, &st);
        free(f); free(c);
        if (gone) return VT_NO(VU_E_NOTFOUND, "table '%s' expects a companion file (.db) beside its file, and there is none: it is not written without it", t->name);
    }
    return VU_OK;
}
static int vt_strict(const char *path) {
    char e[8]; int own, r = 1; VrDb *d; VrTab *t; VRules *u;
    VReg *g = vt_reg(path, &own, e, sizeof e);
    if (g && !vt_find(g, path, &d, &t, e, sizeof e) && !vt_rules(g, t, &u, e, sizeof e)) r = u->nuniq || u->nfk;
    if (g && own) vr_free(g);
    return r;
}
/* a table whose changes go into the log (db/flow.c) is changed by vd_run alone, which writes them there */
static int vt_logs(const VRules *r, const VrTab *t, char *err, size_t errlen) { return (r->flags & VDB_F_PROGRAMS) && vt_back == 2 ? VT_NO(VU_E_PERM, "table '%s' has triggers, and the programs of this file are not approved here: it cannot be changed", t->name) : (r->flags & VDB_F_PROGRAMS) && !vt_calc_ok && !vt_back ? VT_NO(VU_E_UNSUPPORTED, "table '%s' has triggers: it is changed by vdb_change and by commands, not by a write to the address of the table", t->name) : r->flow && !vt_calc_ok ? VT_NO(VU_E_UNSUPPORTED, "collection '%s' keeps its changes: it is changed by vdb_change and by commands, not by a write to the address of the table", t->name) : VU_OK; }
static int vt_before(const char *path, W5Many *s, const struct Change_ *c, char *err, size_t errlen) {
    int own; VrDb *d; VrTab *t; VRules *r;
    vt_code = 0;
    VReg *g = vt_reg(path, &own, err, errlen);
    if (!g) return -1;
    int rc = vt_find(g, path, &d, &t, err, errlen);
    if (!rc) rc = vt_may_write(g, path, t, &r, err, errlen);
    if (!rc) vt_seen = r->version;
    if (!rc && t->parent != VR_NONE) rc = vt_part_ok(g, d, t, c, err, errlen);
    if (!rc && c->rows && !enc_checked) rc = vt_rows_ok(r, c->rows, c->nrows_cols, 0, d->name, t->name, err, errlen);
    if (!rc && (c->rows || c->nset || c->ndel || c->nins)) rc = vt_logs(r, t, err, errlen);
    if (!rc && r->calc && !vt_calc_ok && !vt_back) {                 /* somebody writes to the address of the table */
        int hit = c->rows != NULL;
        for (uint32_t z = 0; z < c->nset && !hit; z++) for (uint32_t q = 0; q < c->set[z].nset && !hit; q++) for (uint32_t k = 0; k < r->ncol && !hit; k++) { const VrCol *o = &r->col[k]; const W5In *i = &c->set[z].set[q]; if (!o->calc) continue; hit = strlen(o->name) == i->name_len && !memcmp(o->name, i->name, i->name_len); for (uint32_t f = 0; f < o->from.n && !hit; f++) hit = strlen(o->from.c[f]) == i->name_len && !memcmp(o->from.c[f], i->name, i->name_len); }
        if (hit) rc = VT_NO(VU_E_UNSUPPORTED, "table '%s' has computed columns: they are filled by vdb_change and by commands, not by a write to the address of the table", t->name);
    }
    for (uint32_t k = 0; !rc && k < c->ncols; k++) { VuField f; vu_in_field(&c->cols[k], &f); rc = vt_inner(r, &f, err, errlen); vu_field_done(&f); }
    if (!rc && (c->ndrop || c->ncols) && t->parent != VR_NONE) rc = VT_NO(VU_E_UNSUPPORTED, "the columns of a partitioned table cannot change yet");
    if (!rc && c->ndrop) {
        VNames n = {0};
        vb_names(r, 1, &n);
        for (uint32_t k = 0; k < c->ndrop && !rc; k++) if (vn_has(&n, c->drop[k])) rc = VT_NO(VU_E_SCHEMA, "column '%s' is part of the rules of table '%s': change the rules first", c->drop[k], t->name);
        vnames_free(&n);
        for (uint32_t k = 0; k < d->nt && !rc; k++) {
            VRules *u;
            if ((rc = vt_rules(g, &d->t[k], &u, err, errlen))) break;
            for (uint32_t f = 0; f < u->nfk && !rc; f++) for (uint32_t q = 0; q < c->ndrop && !rc; q++) if (u->fk[f].table == t->no && vn_has(&u->fk[f].to, c->drop[q])) rc = VT_NO(VU_E_SCHEMA, "a foreign key of table '%s' points to column '%s'", d->t[k].name, c->drop[q]);
        }
    }
    if (!rc && !own) {
        if (c->ndel) rc = vt_values_go(vt_tx, d, t, s, c->del, c->ndel, NULL, 0, err, errlen);
        for (uint32_t z = 0; z < c->nset && !rc; z++) rc = vt_values_go(vt_tx, d, t, s, c->set[z].pos, c->set[z].n, c->set[z].set, c->set[z].nset, err, errlen);
    }
    if (own) vr_free(g);
    return rc ? -1 : 0;
}
typedef struct { WJBuf *json; int64_t bad; const char *db, *table; int more, fresh; } VSay;      /* json NULL: the first broken rule ends it. fresh: the command brought all rows of the table */
static int vt_say(VSay *y, int64_t row, const char *rule, const char *detail, char *err, size_t errlen) {
    y->bad++;
    if (!y->json) return row >= 0 ? VT_NO(VU_E_DATA, "table '%s', row %lld: %s: %s", y->table, (long long)row, rule, detail) : VT_NO(VU_E_DATA, "table '%s': %s: %s", y->table, rule, detail);
    if (y->bad > 1000) { y->more = 1; return VU_OK; }                /* counted, but not listed */
    vu_s(y->json, y->json->n > 1 ? ",{\"database\":" : "{\"database\":"); vu_q(y->json, y->db); vu_s(y->json, ",\"table\":"); vu_q(y->json, y->table);
    vu_s(y->json, ",\"rule\":"); vu_q(y->json, rule);
    if (row >= 0) vu_f(y->json, ",\"row\":%lld", (long long)row);
    vu_s(y->json, ",\"detail\":"); vu_q(y->json, detail); vu_s(y->json, "}");
    return VU_OK;
}
/* every rule on every row. x: foreign keys wait for the end of the change; NULL: they are looked up now */
static int vt_all_rows(VTx *x, const char *file, const VReg *g, VrDb *d, VrTab *t, const VRules *r, W5Many *s, VSay *y, char *err, size_t errlen) {
    VNames names = {0};
    VTx alone = {0};
    vb_names(r, 0, &names);
    uint32_t *c = vt_cols(s, &names, err, errlen);
    int rc = c ? VU_OK : VU_E_SCHEMA;
    W5Map *seen = (W5Map *)edit_xcalloc(((size_t)r->nuniq + 1) * sizeof *seen);
    for (uint32_t k = 0; k < r->nuniq; k++) w5map_init(&seen[k]);
    for (uint64_t at = 0; at < s->rows && !rc && names.n; at += 65536) {
        VRows v;
        if (vt_rows_get(s, c, names.n, NULL, at, s->rows - at < 65536 ? s->rows - at : 65536, &v, err, errlen)) { rc = vu_classify(0, err); break; }
        VEval e = {.r = r, .in = v.in, .n = v.n};
        char rule[120], say[240];
        for (uint64_t q = 0; q < v.rows && !rc; q++) if (vt_row_rules(r) && ve_row(&e, q, 0, rule, sizeof rule, say, sizeof say)) { rc = vt_say(y, (int64_t)(at + q), rule, say, err, errlen); if (rc) vf_rows(&e, q, v.rows, y->db, y->table, NULL, y->fresh ? (int64_t)at : -1, y->fresh ? -1 : (int64_t)at, at + v.rows < s->rows, err); }
        for (uint32_t k = 0; k < r->nuniq && !rc; k++) {
            const W5In *in[64]; WJBuf b = {0}, nm = {0};
            rc = vt_in_cols(v.in, v.n, &r->uniq[k], in, err, errlen);
            vn_text(&r->uniq[k], &nm);
            for (uint64_t q = 0; q < v.rows && !rc; q++) {
                if (r->uif[k] >= 0) { const int z = ve_test(&e, (uint64_t)r->uif[k], q); if (e.keep.n) w5b_keep_free(&e.keep); if (z < 0) { rc = VT_NO(VU_E_DATA, "table '%s': the test of a unique rule: %s", t->name, e.say); break; } if (z != 1) continue; }
                int got = vk_of(in, r->uniq[k].n, q, &b), added = 1;
                if (got < 0) rc = VT_NO(VU_E_UNSUPPORTED, "a column of this type cannot be part of a key");
                else if (got) w5map_put(&seen[k], b.p, b.n, &added);
                if (!added) { snprintf(say, sizeof say, "the value of (%.180s) is there more than once", (const char *)nm.p); rc = vt_say(y, (int64_t)(at + q), !k && r->has_key ? "key" : "unique", say, err, errlen); if (rc && vt_faults) { vf_new(err); vf_twice(y->db, y->table, !k && r->has_key, &r->uniq[k], in, q, y->fresh ? (int64_t)(at + q) : -1, y->fresh ? -1 : (int64_t)(at + q)); vt_faults->more = 1; } }
            }
            free(b.p); free(nm.p);
        }
        if (!rc) rc = vt_values_come(x ? x : &alone, d, t, r, v.in, v.n, NULL, 0, err, errlen);
        vt_rows_free(&v);
    }
    for (uint32_t k = 0; k < alone.npend && !rc; k++) {
        int64_t bad = vt_pend_test(file, g, &alone.pend[k], NULL, NULL, err, errlen);
        if (bad < 0) rc = (int)bad;
        else if (bad) { char say[120]; snprintf(say, sizeof say, "%lld values are not in table number %u", (long long)bad, alone.pend[k].up); rc = vt_say(y, -1, "foreign", say, err, errlen); }
    }
    vt_pend_free(&alone);
    for (uint32_t k = 0; k < r->nuniq; k++) w5map_free(&seen[k]);
    free(seen); free(c); vnames_free(&names);
    return rc;
}
static int vt_all_ok(VTx *x, VrDb *d, VrTab *t, const VRules *r, int fresh, char *err, size_t errlen) {
    if (!t->nseg || !(vt_row_rules(r) || r->nuniq || r->nfk)) return VU_OK;
    W5Many *s = vt_open_tab(x->file, x->r, d, t, err, errlen);
    if (!s) return vu_classify(0, err);
    VSay y = {.db = d->name, .table = t->name, .fresh = fresh};
    int rc = vt_all_rows(x, x->file, x->r, d, t, r, s, &y, err, errlen);
    w5set_close(s);
    return rc;
}
/* the same for a unique rule of some rows: the keys of the rows at hand for which its test is true, then all rows that have one of them and pass as well */
static int vt_unique_if(W5Many *s, const VRules *r, uint32_t k, const char *db, const char *table, const uint64_t *ids, uint64_t nids, uint64_t first, char *err, size_t errlen) {
    const VNames *u = &r->uniq[k]; VNames all = {0}; W5Map m; WJBuf b = {0}; int rc = VU_OK;
    for (uint32_t q = 0; q < u->n; q++) vn_add(&all, u->c[q]);
    vb_test_cols(&r->d, (uint64_t)r->uif[k], vn_add, &all);
    uint32_t *c = vt_cols(s, &all, err, errlen), *count = NULL;
    if (!c) { vnames_free(&all); return VU_E_SCHEMA; }
    w5map_init(&m);
    for (int pass = 0; pass < 2 && !rc && (!pass || m.n); pass++) {
        const uint64_t n = pass ? s->rows : ids ? nids : s->rows - first;
        if (pass) count = (uint32_t *)edit_xcalloc((size_t)m.n * 4 + 4);
        for (uint64_t at = 0; at < n && !rc; at += 65536) {
            VRows v; const W5In *in[64]; const uint64_t z = n - at < 65536 ? n - at : 65536;
            if (vt_rows_get(s, c, all.n, !pass && ids ? ids + at : NULL, pass ? at : first + at, z, &v, err, errlen)) { rc = vu_classify(0, err); break; }
            VEval e = {.r = r, .in = v.in, .n = v.n};
            for (uint32_t q = 0; q < u->n; q++) in[q] = &v.in[q];
            for (uint64_t q = 0; q < v.rows && !rc; q++) {
                int new = 0; const int got = vk_of(in, u->n, q, &b);
                if (got < 0) { rc = VT_NO(VU_E_UNSUPPORTED, "a column of this type cannot be part of a key"); break; }
                const int64_t have = !got ? -1 : pass ? w5map_get(&m, b.p, b.n) : 0;
                if (have < 0) continue;
                const int yes = ve_test(&e, (uint64_t)r->uif[k], q);
                if (e.keep.n) w5b_keep_free(&e.keep);
                if (yes < 0) { rc = VT_NO(VU_E_DATA, "table '%s': the test of a unique rule: %s", table, e.say); break; }
                if (yes != 1) continue;
                if (!pass) w5map_put(&m, b.p, b.n, &new);
                else if (count[have]++) { WJBuf nm = {0}; vn_text(u, &nm); rc = VT_NO(VU_E_EXISTS, "table '%s', row %llu: unique: the value of (%.200s) is there more than once", table, VU_U(at + q), (const char *)nm.p); free(nm.p); if (vt_faults) { vf_new(err); vf_twice(db, table, 0, u, in, q, !ids && at + q >= first ? (int64_t)(at + q - first) : -1, (int64_t)(at + q)); vt_faults->more = 1; } }
            }
            vt_rows_free(&v);
        }
    }
    free(count); free(b.p); free(c); w5map_free(&m); vnames_free(&all);
    return rc;
}
/* rows ids (NULL: from first to the end) are new or changed: no key of theirs may be there twice */
static int vt_unique(W5Many *s, const VRules *r, const char *db, const char *table, const uint8_t *which, const uint64_t *ids, uint64_t nids, uint64_t first, char *err, size_t errlen) {
    int rc = VU_OK;
    for (uint32_t k = 0; k < r->nuniq && !rc; k++) {
        const VNames *u = &r->uniq[k];
        if (which && !which[k]) continue;
        if (r->uif[k] >= 0) { rc = vt_unique_if(s, r, k, db, table, ids, nids, first, err, errlen); continue; }
        uint32_t *c = vt_cols(s, u, err, errlen);
        if (!c) return VU_E_SCHEMA;
        W5Map m; w5map_init(&m);
        const W5In *in[64];
        uint64_t n = ids ? nids : s->rows - first;
        for (uint64_t at = 0; at < n && !rc; at += KEY_BATCH) {
            VRows v; uint64_t z = n - at < KEY_BATCH ? n - at : KEY_BATCH;
            if (vt_rows_get(s, c, u->n, ids ? ids + at : NULL, first + at, z, &v, err, errlen)) { rc = vu_classify(0, err); break; }
            for (uint32_t q = 0; q < u->n; q++) in[q] = &v.in[q];
            rc = vk_add(&m, in, u->n, z, 0, NULL, err, errlen);
            vt_rows_free(&v);
        }
        uint32_t *count = (uint32_t *)edit_xcalloc((size_t)m.n * 4 + 4);
        uint64_t *row = (uint64_t *)edit_xcalloc((size_t)m.n * 8 + 8);
        if (!rc) rc = vk_count(s, u, &m, count, row, err, errlen);
        for (uint64_t q = 0; q < m.n && !rc; q++) if (count[q] > 1) {
            WJBuf nm = {0};
            vn_text(u, &nm);
            rc = VT_NO(VU_E_EXISTS, "table '%s', row %llu: %s: the value of (%.200s) is there more than once", table, VU_U(row[q]), !k && r->has_key ? "key" : "unique", (const char *)nm.p);
            free(nm.p);
            if (!vt_faults) break;
            uint64_t *at = (uint64_t *)edit_xmalloc(VF_MOST * 8), all = 0; uint32_t few = 0; char e[300]; VRows v; vf_new(err);
            for (; q < m.n; q++) if (count[q] > 1) { if (few < VF_MOST) at[few++] = row[q]; all++; }
            qsort(at, few, 8, vk_cmp);
            if (!vt_rows_get(s, c, u->n, at, 0, few, &v, e, sizeof e)) {
                for (uint32_t z = 0; z < u->n; z++) in[z] = &v.in[z];
                for (uint32_t z = 0; z < few; z++) vf_twice(db, table, !k && r->has_key, u, in, z, !ids && at[z] >= first ? (int64_t)(at[z] - first) : -1, (int64_t)at[z]);
                vt_faults->total = all; vt_rows_free(&v);
            }
            free(at);
        }
        free(count); free(row); free(c); w5map_free(&m);
    }
    return rc;
}
/* a table that went back to a version has the computed values of then: are they what its rules make of its rows now? */
static int vt_calc_same(VTx *x, VrDb *d, VrTab *t, const VRules *r, char *err, size_t errlen) {
    W5Many *s = vt_open_tab(x->file, x->r, d, t, err, errlen); VuSchema f = {0}; VNames need = {0}; int rc = VU_OK;
    if (!s) return -1;
    if (vt_schema(s, &f)) { w5set_close(s); return -1; }
    for (uint32_t k = 0; k < r->ncol; k++) if (r->col[k].calc) { if (!vn_has(&need, r->col[k].name)) vn_add(&need, r->col[k].name); for (uint32_t q = 0; q < r->col[k].from.n; q++) if (!vn_has(&need, r->col[k].from.c[q])) vn_add(&need, r->col[k].from.c[q]); }
    uint32_t *cols = vt_cols(s, &need, err, errlen); if (!cols) rc = -1;
    W5In *in = (W5In *)edit_xcalloc(((size_t)f.n + 1) * sizeof *in);
    for (uint64_t at = 0; at < s->rows && !rc; at += 65536) {
        VRows v; W5Keep keep = {0};
        if (vt_rows_get(s, cols, need.n, NULL, at, s->rows - at < 65536 ? s->rows - at : 65536, &v, err, errlen)) { rc = -1; break; }
        memset(in, 0, f.n * sizeof *in);
        for (uint32_t k = 0; k < need.n; k++) { in[cols[k]] = v.in[k]; in[cols[k]].name = (const uint8_t *)need.c[k]; in[cols[k]].name_len = (uint32_t)strlen(need.c[k]); }
        rc = qz_fill(r, &f, in, &keep, err, errlen);
        for (uint32_t k = 0; k < r->ncol && !rc; k++) {
            if (!r->col[k].calc) continue;
            uint32_t z = 0; while (strcmp(need.c[z], r->col[k].name)) z++;
            for (uint64_t q = 0; q < v.rows && !rc; q++) {
                WJBuf a = {0}, b = {0}; VCell m, n; int same;
                if (vc_cell(&v.in[z], q, &a, &m) || vc_cell(&in[cols[z]], q, &b, &n)) rc = VT_NO(VU_E_UNSUPPORTED, "computed column '%s' cannot be read here", r->col[k].name);
                else {
                    same = m.t == n.t && (m.t == VC_NULL || (m.t == VC_FLOAT ? m.f == n.f || (m.f != m.f && n.f != n.f) : m.t >= VC_TEXT ? m.n == n.n && (!m.n || !memcmp(m.p, n.p, (size_t)m.n)) : m.i == n.i && m.sc == n.sc));
                    if (!same) rc = VT_NO(VU_E_DATA, "table '%s', row %llu: with the values of that version, computed column '%s' would not be what its rule says", t->name, VU_U(at + q), r->col[k].name);
                }
                free(a.p); free(b.p);
            }
        }
        w5b_keep_free(&keep); vt_rows_free(&v);
    }
    free(in); free(cols); vnames_free(&need); vu_schema_free(&f); w5set_close(s);
    return rc;
}
static int vt_after(const char *path, const struct Change_ *c, uint64_t was, char *err, size_t errlen) {
    VrDb *d; VrTab *t; VRules *r;
    (void)was;
    if (vt_need_tx(path, &d, &t, err, errlen) || vt_may_write(vt_tx->r, path, t, &r, err, errlen)) return -1;
    VTx *x = vt_tx;
    int rc = VU_OK;
    if (c->rows && r->version != vt_seen) rc = vt_rows_ok(r, c->rows, c->nrows_cols, 0, d->name, t->name, err, errlen);      /* the rules changed while the rows were encoded */
    if (!rc && vt_back && r->calc && (c->nset || c->nins)) rc = vt_calc_same(x, d, t, r, err, errlen);
    if (rc || !(vt_row_rules(r) || r->nuniq || r->nfk)) return rc ? -1 : 0;
    if (c->nins) return vt_all_ok(x, d, t, r, 0, err, errlen) ? -1 : 0;
    if (c->rows && (rc = vt_values_come(x, d, t, r, c->rows, c->nrows_cols, NULL, 0, err, errlen))) return -1;
    if (!c->nset && !(c->rows && r->nuniq)) return 0;
    W5Many *s = vt_open_tab(x->file, x->r, d, t, err, errlen);
    if (!s) return -1;
    if (c->rows && r->nuniq) rc = vt_unique(s, r, d->name, t->name, NULL, NULL, 0, s->rows - c->rows[0].rows, err, errlen);
    VNames names = {0};
    vb_names(r, 0, &names);
    uint32_t *cols = c->nset ? vt_cols(s, &names, err, errlen) : NULL;
    if (c->nset && !cols) rc = VU_E_SCHEMA;
    for (uint32_t z = 0; z < c->nset && !rc; z++) {
        const SetPart *u = &c->set[z];
        int any = 0;
        for (uint32_t k = 0; k < u->nset; k++) for (uint32_t q = 0; q < names.n; q++) any |= strlen(names.c[q]) == u->set[k].name_len && !memcmp(names.c[q], u->set[k].name, u->set[k].name_len);
        if (!any) continue;
        uint64_t *ids = (uint64_t *)edit_xmalloc(u->n * 8 + 8), m = 0, gone = 0;
        for (uint64_t q = 0; q < u->n; q++) { while (gone < c->ndel && c->del[gone] < u->pos[q]) gone++; if (gone < c->ndel && c->del[gone] == u->pos[q]) continue; ids[m++] = u->pos[q] - gone; }      /* where the row is now */
        for (uint64_t at = 0; at < m && !rc; at += 65536) {
            VRows v;
            if (vt_rows_get(s, cols, names.n, ids + at, 0, m - at < 65536 ? m - at : 65536, &v, err, errlen)) { rc = -1; break; }
            VEval e = {.r = r, .in = v.in, .n = v.n};
            char rule[120], say[240];
            for (uint64_t q = 0; q < v.rows && !rc && vt_row_rules(r); q++) if (ve_row(&e, q, 0, rule, sizeof rule, say, sizeof say)) { rc = VT_NO(VU_E_DATA, "table '%s', row %llu: %s: %s", t->name, VU_U(ids[at + q]), rule, say); vf_rows(&e, q, v.rows, d->name, t->name, ids + at, -1, 0, at + v.rows < m, err); }
            if (!rc) rc = vt_values_come(x, d, t, r, v.in, v.n, u->set, u->nset, err, errlen);
            vt_rows_free(&v);
        }
        uint8_t *which = (uint8_t *)edit_xcalloc((size_t)r->nuniq + 1);
        for (uint32_t k = 0; k < r->nuniq; k++) for (uint32_t q = 0; q < r->uniq[k].n; q++) which[k] |= is_named(u->set, u->nset, (const uint8_t *)r->uniq[k].c[q], (uint32_t)strlen(r->uniq[k].c[q])) >= 0;
        for (uint32_t k = 0; k < r->nuniq; k++) which[k] |= r->uif[k] >= 0;      /* another column of its test may have changed */
        if (!rc && m) rc = vt_unique(s, r, d->name, t->name, which, ids, m, 0, err, errlen);
        free(which); free(ids);
    }
    free(cols); vnames_free(&names);
    w5set_close(s);
    return rc ? -1 : 0;
}

/* ---- whole tables: the first rows, all rows out, everything new */

/* lock and hold: what follows is one change, made or not made by vt_leave */
static int vt_enter(const char *path, W5Lock *l, char *err, size_t errlen) {
    l->fd = l->mutex = -1;
    if (vt_lock(path, l, err, errlen)) return -1;
    vt_tx->hold++;
    return 0;
}
static int vt_leave(W5Lock *l, int rc, char *err, size_t errlen) {
    VTx *x = vt_tx;
    x->hold--;
    if (rc) vt_undo(x->file);
    else if (!x->hold && (rc = vt_publish_now(x, 0, err, errlen))) vt_undo(x->file);
    int fd = !rc && x->flush && x->lock == l ? v9_dup(x->r->walfd) : -1; uint64_t salt = x->r ? x->r->salt : 0, to = x->flush; char *f = NULL;
    if (!rc && x->flush && fd < 0 && vf_sync(x->r->walfd)) rc = VU_SYS(x->file);
    if (fd >= 0) f = v9_strdup(x->file);
    VTeam *mine = x->mine;
    vt_sent.asked = 1;
    if (x->lock == l) w5box_unlock(l);
    vt_sent.asked = 0;
    if (fd >= 0) { if (vf_flush(fd, salt, to)) rc = vu_fail(err, errlen, VU_E_IO, "%s.wal: the flush failed, nobody can say if this change will survive a power cut", f); v9_close_fd(fd); free(f); }
    if (mine) { const int no = team_wait(mine, err, errlen); if (no) rc = vt_code = no; }      /* it counts when the last one of them has published it */
    if (rc) { free(vt_sent.file); vt_sent.file = NULL; }
    else if ((rc = vt_tell(err, errlen))) vt_code = rc;              /* the commit is made and stays */
    return rc ? -1 : 0;
}
/* the only state of the table is what tmp holds */
static int vt_all_new(const char *path, const char *tmp, char *err, size_t errlen) {
    VrDb *d; VrTab *t; VRules *r;
    if (may_go(path, VCOL_MAY_APPEND | (vt_there(path) > 0 ? VCOL_MAY_DELETE : 0), err, errlen)) { vt_code = VU_E_PERM; return -1; }
    if (vt_need_tx(path, &d, &t, err, errlen) || vt_may_write(vt_tx->r, path, t, &r, err, errlen) || vt_logs(r, t, err, errlen)) return -1;
    VTx *x = vt_tx;
    if (t->parent == VR_NONE && vt_parted(t)) { VT_NO(VU_E_UNSUPPORTED, "table '%s' is partitioned: rows go in with vdb_change", t->name); return -1; }
    if (t->parent != VR_NONE) { VT_NO(VU_E_UNSUPPORTED, "'%s' is a partition: new rows go to its table, with vdb_change", t->name); return -1; }
    int rc = VU_OK, empty = !t->nseg;
    VuSchema want = {0}, have = {0};
    if (empty) rc = vt_fields(x->file, x->r, d, t, &want, err, errlen);
    else {
        W5Many *s = vt_open_tab(x->file, x->r, d, t, err, errlen);
        rc = s ? vt_values_go(x, d, t, s, NULL, 0, NULL, 0, err, errlen) : -1;
        w5set_close(s);
    }
    if (rc || vt_replace(path, tmp, err, errlen) || vt_need_tx(path, &d, &t, err, errlen) || vt_rules(x->r, t, &r, err, errlen)) { vu_schema_free(&want); return -1; }
    rc = vt_fields(x->file, x->r, d, t, &have, err, errlen);
    for (uint32_t k = 0; k < want.n && !rc; k++) if (want.n != have.n || vu_schema_find(&have, want.f[k].name, want.f[k].name_len) != k || !vu_same_type(&want.f[k], &have.f[k])) rc = VT_NO(VU_E_SCHEMA, "table '%s' was made for other columns: number %u is '%s' of type %s", t->name, k, want.f[k].name, want.f[k].type);
    if (!rc) rc = vt_fit(r, &have, err, errlen);
    vu_schema_free(&want); vu_schema_free(&have);
    if (!rc && empty && t->parent == VR_NONE) { vt_declare(t, NULL); vt_touch(x, d, t); rc = vt_rules(x->r, t, &r, err, errlen); }
    return rc || vt_all_ok(x, d, t, r, 1, err, errlen) ? -1 : 0;
}
static int pt_missing(const char *path);                              /* db/plain.c */
static int pt_make(const char *path, const W5In *in, uint32_t n, const W5Write *given, char *err, size_t errlen);
static int pt_take(const char *path, const char *tmp, char *err, size_t errlen);
static int vt_adopt(const char *path, const char *tmp, char *err, size_t errlen) {
    W5Lock l;
    vt_code = 0;
    if (pt_missing(path)) return pt_take(path, tmp, err, errlen);
    if (vt_enter(path, &l, err, errlen)) return -1;
    return vt_leave(&l, vt_all_new(path, tmp, err, errlen), err, errlen);
}
/* closes *sp: a plain file is cut and put in the place of the old one here, and Windows does neither with a file that is mapped */
static int vt_clear(const char *path, W5Many **sp, const W5Write *w, char *err, size_t errlen) {
    VrDb *d; VrTab *t; VRules *r;
    W5Many *s = *sp;
    W5Write o = *w;
    if (may_go(path, VCOL_MAY_DELETE, err, errlen)) { vt_code = VU_E_PERM; return -1; }
    if (vt_opts(path, &o, err, errlen)) return -1;
    if (s->rows && (o.versioned || o.keep_days)) { VT_NO(VU_E_UNSUPPORTED, "a table that loses all its rows cannot keep them, neither as a version nor for some days"); return -1; }
    if (vt_need_tx(path, &d, &t, err, errlen) || vt_may_write(vt_tx->r, path, t, &r, err, errlen) || vt_logs(r, t, err, errlen)) return -1;
    VuSchema c;
    int rc = vt_schema(s, &c);
    if (!rc) rc = vt_values_go(vt_tx, d, t, s, NULL, 0, NULL, 0, err, errlen);
    const int plain = !rc && vt_tx->r->plain;
    if (plain) { w5set_close(s); *sp = s = NULL; }                   /* repair bytes are cut off now */
    if (!rc) rc = vt_to_file(vt_tx, err, errlen);
    if (!rc && plain && !(*sp = s = vt_open_tab(vt_tx->file, vt_tx->r, d, t, err, errlen))) rc = -1;
    if (!rc && plain) { if (!(rc = pt_none(path, s, NULL, 0, err, errlen))) vt_touch(vt_tx, d, t); }
    else if (!rc) {
        vr_let_go(vt_tx->r, t);
        if (t->parent == VR_NONE) vt_declare(t, &c);
        vt_touch(vt_tx, d, t);
    }
    vu_schema_free(&c);
    w5set_close(s); *sp = NULL;
    if (rc || vt_publish(path, err, errlen)) { vt_undo(path); return -1; }
    return 0;
}
static int vt_write(const char *path, const W5In *in, uint32_t n, const W5Write *given, char *err, size_t errlen) {
    W5Write w = *given;
    vt_code = 0;
    if (!in || !n) return edit_fail(err, errlen, "no columns");
    if (pt_missing(path)) return pt_make(path, in, n, &w, err, errlen);
    if (vt_there(path) < 0) return edit_fail(err, errlen, "no such table: make it with vdb_create first");
    if (vt_opts(path, &w, err, errlen)) return -1;
    if (!in[0].rows) {                                               /* no rows: the columns alone */
        W5Lock l; VrDb *d; VrTab *t;
        if (vt_enter(path, &l, err, errlen)) return -1;
        int rc = vt_need_tx(path, &d, &t, err, errlen);
        W5Many *s = !rc && t->nseg ? vt_open_tab(vt_tx->file, vt_tx->r, d, t, err, errlen) : NULL;
        const int plain = !rc && vt_tx->r->plain;
        if (!rc && t->nseg && !plain) rc = s ? vt_clear(path, &s, &w, err, errlen) : -1;
        w5set_close(s);
        if (plain) { if (!(rc = may_go(path, VCOL_MAY_DELETE, err, errlen) ? VU_E_PERM : vt_to_file(vt_tx, err, errlen)) && !(rc = pt_none(path, NULL, in, n, err, errlen))) vt_touch(vt_tx, d, t); }
        else if (!rc && t->parent == VR_NONE) {
            VuSchema c; VRules *r;
            vt_schema_in(in, n, &c);
            rc = vt_rules(vt_tx->r, t, &r, err, errlen);
            if (!rc) rc = vt_fit(r, &c, err, errlen);
            if (!rc) { vt_declare(t, &c); vt_touch(vt_tx, d, t); }
            vu_schema_free(&c);
        }
        return vt_leave(&l, rc, err, errlen);
    }
    char *tmp = tmp_name(path, "whole");
    if (!tmp) return edit_fail(err, errlen, "no random bytes");
    w.versioned = 0;
    int rc = lists_of(path) ? write_in(tmp, in, n, &w, err, errlen) : parts_new(tmp, in, n, &w, NULL, 0, NULL, err, errlen);
    if (!rc) rc = vt_adopt(path, tmp, err, errlen);
    v9_unlink(tmp);                                                  /* gone already when all went well */
    free(tmp);
    return rc;
}
static int vt_first(const char *path, const W5In *in, uint32_t n, const W5Write *given, char *err, size_t errlen) {
    int there = vt_there(path);
    vt_code = 0;
    if (there > 0) return 1;
    if (there < 0) return edit_fail(err, errlen, "%s", errno == ENOENT ? "no such table: make it with vdb_create first" : "the file cannot be read");
    if (!in || !n) return edit_fail(err, errlen, "no columns");
    if (!in[0].rows) return 0;
    if (may_go(path, VCOL_MAY_APPEND, err, errlen)) { vt_code = VU_E_PERM; return -1; }
    W5Write w = *given;
    if (vt_opts(path, &w, err, errlen)) return -1;
    w.versioned = 0;                                                 /* there is nothing before the first rows */
    Files f = {0};
    W5Lock l;
    uint64_t then; int rc = 0, late = 0, partly;
    if (enc_take(path, 0, in[0].rows, 1, 1, &f, &then, &partly)) {}
    else if (enc_ghost) { enc_ghost = 2; return edit_fail(err, errlen, "the rows have to be read again"); }
    else if (!lists_of(path)) rc = parts_write(path, in, n, &w, NULL, 0, 0, NULL, PART_DECIDE, &f, err, errlen);
    else { char *one = files_new(&f, path, "first", 0, 0, 0, in[0].rows); rc = one ? write_in(one, in, n, &w, err, errlen) : edit_fail(err, errlen, "no random bytes"); }
    if (!rc && enc_ahead) enc_keep(path, &f, 0, 0, in[0].rows, 1, 1, 0);
    else if (!rc && !(rc = vt_enter(path, &l, err, errlen))) {
        VrDb *d; VrTab *t;
        rc = vt_need_tx(path, &d, &t, err, errlen);
        late = !rc && t->nseg;                                       /* somebody else was first */
        if (!rc && !late) {
            VuSchema c; const VuSchema *cp = &c; VRules *r;
            VTx *x = vt_tx;
            rc = vt_fields(x->file, x->r, d, t, &c, err, errlen);
            if (!rc) rc = vt_may_write(x->r, path, t, &r, err, errlen);
            if (!rc) rc = vt_logs(r, t, err, errlen);
            if (!rc && t->parent == VR_NONE && vt_parted(t)) rc = VT_NO(VU_E_UNSUPPORTED, "table '%s' is partitioned: rows go in with vdb_change", t->name);
            if (!rc && t->parent != VR_NONE && !vt_routing) rc = VT_NO(VU_E_UNSUPPORTED, "'%s' is a partition: new rows go to its table, with vdb_change", t->name);
            if (!rc && c.n && c.n != n) rc = VT_NO(VU_E_SCHEMA, "table '%s' has %u columns, not %u", t->name, c.n, n);
            for (uint32_t k = 0; k < cp->n && !rc; k++) { VuField f; vu_in_field(&in[k], &f); if (f.name_len != c.f[k].name_len || memcmp(f.name, c.f[k].name, f.name_len) || !vu_same_type(&f, &c.f[k])) rc = VT_NO(VU_E_SCHEMA, "column %u of table '%s' is '%s' of type %s, not '%.*s' of type %s", k, t->name, c.f[k].name, c.f[k].type, (int)f.name_len, f.name, f.type); vu_field_done(&f); }
            vu_schema_free(&c);
            if (!rc) { vt_schema_in(in, n, &c); rc = vt_fit(r, &c, err, errlen); vu_schema_free(&c); }
            if (!rc) rc = vt_append(path, (const char *const *)f.p, f.first, f.rows, NULL, NULL, f.n, 1, in[0].rows, NULL, err, errlen);
            if (!rc && t->parent == VR_NONE) { WJDoc j; int64_t o = vt_json(t, &j), has = ov_get(&j, o, "columns"); wj_free(&j); if (has >= 0) { if (!(rc = vt_to_file(x, err, errlen))) vt_declare(t, NULL); } }
            if (!rc) rc = vt_rules(x->r, t, &r, err, errlen);
            if (!rc) rc = vt_all_ok(x, d, t, r, 1, err, errlen);
        }
        rc = vt_leave(&l, rc, err, errlen);
    }
    files_free(&f);
    if (!rc && !late && !enc_ahead) VLOG_COUNT(VCOL_COUNT_ROWS_WRITTEN, in[0].rows);
    return rc ? -1 : late;
}
static int vt_first_ops(const char *path, const struct W5Op_ *ops, uint32_t nops, const W5Write *w, char *err, size_t errlen) {
    int there = vt_there(path);
    vt_code = 0;
    if (there > 0) return 1;
    if (there < 0) return edit_fail(err, errlen, "%s", errno == ENOENT ? "no such table: make it with vdb_create first" : "the file cannot be read");
    uint32_t at = nops;
    for (uint32_t k = 0; k < nops; k++) {
        if ((ops[k].op == W5OP_UPDATE || ops[k].op == W5OP_DELETE) && ops[k].nrows) return edit_fail(err, errlen, "operation %u: the table has no rows", k);
        if ((ops[k].op == W5OP_APPEND || ops[k].op == W5OP_UPSERT) && at == nops && ops[k].in && ops[k].ncols && ops[k].in[0].rows) at = k;
    }
    if (at == nops) return 0;
    W5Lock l;
    W5Keep keep = {0};
    if (may_go(path, VCOL_MAY_APPEND, err, errlen)) { vt_code = VU_E_PERM; return -1; }
    if (vt_enter(path, &l, err, errlen)) return -1;
    VrDb *d; VrTab *t;
    int rc = vt_need_tx(path, &d, &t, err, errlen);
    if (!rc && t->nseg) return vt_leave(&l, 0, err, errlen) ? -1 : 1;
    const W5In *in = ops[at].in; uint32_t n = ops[at].ncols;
    if (!rc && ops[at].op == W5OP_UPSERT) {                          /* of rows with one key the last one stays, also within the operation */
        int kc = ops[at].key ? is_named(in, n, (const uint8_t *)ops[at].key, (uint32_t)strlen(ops[at].key)) : -1;
        if (kc < 0) rc = edit_fail(err, errlen, "an upsert needs a key column");
        uint64_t rows = in[0].rows, *pick = (uint64_t *)edit_xmalloc(rows * 8 + 8), to = rows;
        W5Map m; w5map_init(&m);
        WJBuf b = {0};
        for (uint64_t r = rows; !rc && r-- > 0;) { const W5In *c = &in[kc]; int added = 1, got = vk_of(&c, 1, r, &b); if (got < 0) rc = edit_fail(err, errlen, "key column '%s': this type cannot be a key", ops[at].key); else if (got) w5map_put(&m, b.p, b.n, &added); if (added) pick[--to] = r; }
        W5In *less = (W5In *)kalloc(&keep, ((size_t)n + 1) * sizeof *less);
        for (uint32_t k = 0; k < n && !rc && to; k++) rc = in_pick(&in[k], pick + to, rows - to, &less[k], &keep, err, errlen);
        if (to) in = less;
        w5map_free(&m); free(b.p); free(pick);
    }
    if (!rc) rc = vt_first(path, in, n, w, err, errlen);
    if (!rc && at + 1 < nops) rc = w5_apply(path, ops + at + 1, nops - at - 1, w, err, errlen);
    w5b_keep_free(&keep);
    return vt_leave(&l, rc, err, errlen);
}

/* ---- the whole file */

static int vt_cmp_span(const void *a, const void *b) { const VrSpan *x = (const VrSpan *)a, *y = (const VrSpan *)b; return x->off < y->off ? -1 : x->off > y->off; }
static int vt_data_ok(const char *file, const VReg *r, VrDb *d, VrTab *t, char *err, size_t errlen) {      /* every checksum of its segments */
    char *a = vdb_address(file, d->name, t->name);
    int rc = VU_OK;
    for (uint32_t z = 0; z < t->nseg && !rc; z++) {
        W5Seg g = t->seg[z];                                         /* also that its bounds hold */
        if (g.reserved) g.reserved = VWL_MARK(r->salt);
        W5R *f = vt_seg_open(a, &g, 2, err, errlen);
        if (!f || seg_true(f, &g, 1, err, errlen)) rc = VU_E_CORRUPT;
        if (f) w5r_close(f);
    }
    free(a);
    return rc;
}
static int vr_check(const char *file, const VReg *r, uint32_t *segs, uint64_t *rows, char *err, size_t errlen) {
    int rc = vr_all(r, 1, err, errlen);
    VrSpan *s = NULL; uint64_t n = 0;
    for (uint32_t k = 0; k < r->ndb && !rc; k++) for (uint32_t q = 0; q < r->db[k].nt && !rc; q++) {
        VrDb *d = &r->db[k]; VrTab *t = &d->t[q];
        VrTab *up = t->parent != VR_NONE ? vr_find_no(d, t->parent) : NULL;
        if (t->hash != vr_hash(t->name) || d->hash != vr_hash(d->name)) rc = VR_BAD("the hash of a name is wrong");
        else if (t->parent != VR_NONE && (!up || up->parent != VR_NONE || up->nseg)) rc = VR_BAD("a partition without its table");
        for (uint32_t z = 0; z < q && !rc; z++) if (!strcmp(d->t[z].name, t->name)) rc = VR_BAD("two tables are called '%s'", t->name);
        uint64_t live = 0;
        s = (VrSpan *)conv_xrealloc(s, (n + t->nseg + 1) * sizeof *s);
        for (uint32_t z = 0; z < t->nseg; z++) { live += t->seg[z].len; if (!t->seg[z].reserved) s[n++] = (VrSpan){.off = t->seg[z].off, .len = t->seg[z].len}; }
        if (!rc && live != t->live) rc = VR_BAD("table '%s': its size is wrong", t->name);
        if (!rc) rc = vr_segs_ok(r, t, err, errlen);
        if (!rc) rc = vt_data_ok(file, r, d, t, err, errlen);
        if (segs) *segs += t->nseg;
        if (rows) *rows += t->rows;
    }
    for (uint32_t k = 0; k < r->ndb && !rc; k++) for (uint32_t z = 0; z < k && !rc; z++) if (!strcmp(r->db[k].name, r->db[z].name) || !memcmp(r->db[k].id, r->db[z].id, 16)) rc = VR_BAD("two databases have one name or one id");
    for (uint32_t k = 0; k < r->ngone && !rc; k++) { s = (VrSpan *)conv_xrealloc(s, (n + 1) * sizeof *s); s[n++] = r->gone[k]; }
    if (n) qsort(s, n, sizeof *s, vt_cmp_span);
    for (uint64_t k = 1; k < n && !rc; k++) if (s[k - 1].off + s[k - 1].len > s[k].off) rc = VR_BAD("two segments of the file overlap");
    free(s);
    return rc;
}
static int vr_verify(const char *path, uint64_t *gens, uint32_t *segs, uint64_t *rows, char *err, size_t errlen) {
    int fd = vt_readers(path);
    VReg *r = vr_load(path, 0, err, errlen);
    if (segs) *segs = 0;
    if (rows) *rows = 0;
    int rc = r ? vr_check(path, r, segs, rows, err, errlen) : -1;
    if (r && gens) *gens = r->gen;
    vr_free(r);
    if (fd >= 0) v9_close_fd(fd);
    return rc ? -1 : 0;
}
static int vd_head(int fd, const VHead *k, const uint8_t types[VCOL_TYPES_LEN]);
static int vd_types(int fd, uint64_t at, uint8_t bits[VCOL_TYPES_LEN]);
/* the prefix of a database file once more: what it is and may as far as that can still be read, the types from its segments. The caller has the lock. 1: it was damaged and can be made again, with fix
 * it has been. 0: it is right, or it cannot be done. -1 */
static int vr_mend(const char *path, int fix, char *err, size_t errlen) {
    char e[300];
    uint8_t h[HDR_READ], types[VCOL_TYPES_LEN] = {0};
    VHead k = hdr_plain;
    const int fd = v9_open(path, ((fix ? O_RDWR : O_RDONLY) | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return VU_SYS(path);
    int rc = 0;
    if (!hdr_many_wrong(fd, 1)) goto out;
    if (hdr_get(fd, h) < 0) { rc = VU_SYS(path); goto out; }
    if (vcol_hdr_magic_ok(h)) k.may = h[VCOL_OFF_MAY];
    if (vcol_hdr_prefix_ok(h)) {
        if (hdr_enc(h)) goto out;
        k.flags = h[VCOL_OFF_FLAGS]; k.state = h[VCOL_OFF_STATE]; k.stamped = vcol_hdr_stamped(h); k.ident = vcol_hdr_ident(h);
        memcpy(types, h + VCOL_OFF_TYPES, VCOL_TYPES_LEN);
    } else {
        k.stamped = hdr_id_ok(h + VCOL_OFF_PART_ID, VCOL_KIND_DB);
        uint8_t uid = 0, rest = 0;                                   /* without an identity a block or an image begins at 256 */
        const int placed = hdr_id_ok(h + VCOL_OFF_PLACE, VCOL_KIND_DB);
        for (int q = 0; q < VCOL_UID_LEN; q++) { uid |= h[VCOL_OFF_UID + q]; if (!placed || q >= VCOL_PART_ID_LEN) rest |= h[VCOL_OFF_PLACE + q]; }
        if (placed && uid && !rest) goto out;                        /* a partition file or a version: nobody can say which */
        k.ident = !k.stamped && uid && !rest && !vcol_hdr_magic_ok(h + VCOL_OFF_UID);
    }
    if (k.ident && hdr_in_set(&k)) { if (!hdr_id_ok(h + VCOL_OFF_PLACE, VCOL_KIND_DB)) goto out; memcpy(k.stamp + VCOL_SALT_LEN, h + VCOL_OFF_PLACE, VCOL_PART_ID_LEN); }
    if (k.ident) { memcpy(k.uid, h + VCOL_OFF_UID, VCOL_UID_LEN); if (hdr_ident_wrong(h) && vcol_hdr_prefix_ok(h)) goto out; }
    if (k.stamped) {
        if (!hdr_id_ok(h + VCOL_OFF_PART_ID, VCOL_KIND_DB) || !((k.flags & VCOL_F_PARTITION) || (k.state & VCOL_S_VERSION))) goto out;      /* a partition file or a version: nobody can say which */
        memcpy(k.stamp, h + VCOL_OFF_SALT, VCOL_STAMP_LEN);
    }
    {
        vr_lax++;
        VReg *r = vr_load(path, 0, e, sizeof e);
        int bad = !r || vr_all(r, 1, e, sizeof e);
        vr_lax--;
        for (uint32_t d = 0; !bad && d < r->ndb; d++) for (uint32_t t = 0; !bad && t < r->db[d].nt; t++) for (uint32_t z = 0; !bad && z < r->db[d].t[t].nseg; z++) {
            const VrTab *b = &r->db[d].t[t];
            bad = vd_types(b->seg[z].reserved ? r->walfd : r->fd, b->seg[z].off, types) != 0;
        }
        vr_free(r);
        if (bad) goto out;
    }
    rc = 1;
    if (fix && (vd_head(fd, &k, types) || v9_fsync(fd))) rc = VU_SYS(path);
out:
    v9_close_fd(fd);
    return rc;
}
static int vr_repair(const char *path, int fix, const char *backup, char *status, size_t slen, uint64_t *cut, char *err, size_t errlen) {
    char e[300];
    W5Lock l;
    *cut = 0;
    seal_pass++;
    const int no = vt_take_lock(path, &l, err, errlen);
    seal_pass--;
    if (no) return -1;
    int rc = 0;
    V9Stat st;
    VSnap sn = {.file = path};
    uint64_t found = 0;
    int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0 || v9_fstat(fd, &st)) { rc = VU_SYS(path); goto out; }
    if (vr_is_fd(fd) && !vr_verify(path, NULL, NULL, NULL, e, sizeof e)) { snprintf(status, slen, "ok"); goto out; }
    {                                                                /* only the first bytes: the rest is whole, or is looked at below */
        const int bad = vr_mend(path, 0, err, errlen);
        if (bad < 0) { rc = -1; goto out; }
        if (bad && !fix) { snprintf(status, slen, "repairable (header)"); goto out; }
        if (bad) {
            if (backup && vu_copy_as(path, backup, VU_CREATE, 0, err, errlen)) { rc = -1; goto out; }
            if (vr_mend(path, 1, err, errlen) < 0) { rc = -1; goto out; }
            if (!vr_verify(path, NULL, NULL, NULL, e, sizeof e)) { snprintf(status, slen, "repaired (header)"); goto out; }
            backup = NULL;
        }
    }
    {                                                                /* sealed: nothing goes but a second seal that was not finished */
        const uint64_t at = vr_end(fd, path), kept = at ? vr_kept(fd, path, at) : 0;
        if (kept != at) {
            if (vr_verify(path, NULL, NULL, NULL, e, sizeof e)) { snprintf(status, slen, "unrecoverable: %.200s. It is sealed: only a copy can help, or take the seal off (vcol unseal --force) and repair it then", e); goto out; }
            *cut = kept;
            if (!fix) { snprintf(status, slen, "repairable"); goto out; }
            if (backup && vu_copy_as(path, backup, VU_CREATE, 0, err, errlen)) { rc = -1; goto out; }
            int w = v9_open(path, (O_RDWR | O_CLOEXEC) | O_BINARY);
            if (w < 0 || v9_ftruncate(w, kept) || v9_fsync(w)) rc = VU_SYS(path);
            if (w >= 0) v9_close_fd(w);
            if (!rc) snprintf(status, slen, "repaired");
            goto out;
        }
    }
    {
        box_Map m;
        if (map_file(path, &m, err, errlen)) { rc = -1; goto out; }
        for (uint64_t p = m.n; p >= 72 && !found; p--) {             /* the newest end whose whole state can be read */
            if (memcmp(m.p + p - 8, "TRLCVCLV", 8) || memcmp(m.p + p - 72, "VCLT", 4) || box_g16(m.p + p - 68) != 5 || box_g64(m.p + p - 64) != p) continue;
            sn.ino = (uint64_t)st.st_ino; sn.end = p;
            const VSnap *was = vt_snap;
            vt_snap = &sn;
            VReg *r = vr_load(path, 0, e, sizeof e);
            if (r && !vr_check(path, r, NULL, NULL, e, sizeof e)) found = p;
            vr_free(r);
            vt_snap = was;
        }
        unmap(&m);
    }
    if (!found) { snprintf(status, slen, "unrecoverable: %.200s", e); goto out; }
    *cut = found;
    if (!fix) { snprintf(status, slen, "repairable"); goto out; }
    if (backup && vu_copy_as(path, backup, VU_CREATE, 0, err, errlen)) { rc = -1; goto out; }
    {
        int w = v9_open(path, (O_RDWR | O_CLOEXEC) | O_BINARY);
        char *part = NULL;
        if (w >= 0 && (uint64_t)st.st_size > found) rc = vrc_save(path, w, found, (uint64_t)st.st_size, 0, VRC_FROM_DB, &part, err, errlen);
        free(part);
        if (!rc && (w < 0 || v9_ftruncate(w, found) || v9_fsync(w))) rc = VU_SYS(path);
        if (w >= 0) v9_close_fd(w);
    }
    if (!rc) snprintf(status, slen, "repaired");
out:
    if (fd >= 0) v9_close_fd(fd);
    w5box_unlock(&l);
    return rc ? -1 : 0;
}

/* ================================================================ 5. the functions of db.h */

typedef struct VAhead { EncMade *made; W5Op *op; uint32_t n; int adds; uint64_t gen; W5Keep keep; WJBuf head; } VAhead;      /* db/ahead.c. op: the operations as they were encoded, NULL: as they are given */
/* a waiting change: deep copies. gone: its values lie in files, those of a (new rows, as they will stand in the database) or of val (one plain table for every operation with values); then top has the
 * largest number of every column of whole numbers */
typedef struct { char *db, *table; W5Op *op; uint32_t n; int adds; W5Keep keep; int kept; char *label, *scope; uint32_t days; uint64_t *made; int gone; VAhead *a; Files val; int64_t *top; } VChg;
typedef struct { char file[33], db[33], tab[33], *dn, *table, *json; uint64_t v; } VNoted;      /* what a transaction that changes tables wants the companion file to say. table NULL: about the database */
typedef struct { char *name; uint32_t n, notes, late; uint64_t end; } VSave;      /* end: of the state of a transaction that changes tables, 0: it did not yet */
typedef struct { char *db, *table, *tmp; uint32_t at; int there; } VMine;      /* a table with the changes [0, at) of this transaction as a file of its own; there: it has rows, so the file exists */
typedef struct { uint64_t at, n; int how; } VRowLock;                 /* db/sql/rows.c. how: 1 with others, 2 alone */
typedef struct { uint8_t id[16]; double next; } MSweep;             /* db/nosql/age.c: when the old documents of a collection are looked for again */
typedef struct { uint8_t id[16]; uint64_t gen, rows, bytes; } MCapped;      /* what a capped collection held after the last write, made from generation gen */
struct Vdb {
    char *file, *use; VdbOpt o;
    int pid, in, now, mutex;                                         /* in: a transaction is open; now: it has the writers' lock */
    int keep_keys;                                                   /* vdb_keep_days */
    VSnap snap; VReg *was;                                           /* the state at its begin */
    VLive *live; VReg *was0; VSnap snap0; VChg *chg0; uint32_t nchg0;      /* live: it has created or changed tables, so was is its own newest state. The rest: as it was before that */
    VNoted *notes; uint32_t nnotes;
    VRowLock *rl; uint32_t nrl, rltab, *rlno; W5Map rlmap; int rowfd, rlkeep;      /* the locks on rows that this transaction has. rlno: where the ones of rlmap are in rl. rlkeep: they stay when it ends */
    Vdb *temp; VNames gone, emptied;                                 /* temp: the file of the temporary tables (db/sql/temp.c). In that one, gone and emptied: which go, or lose their rows, with the commit */
    VReg **old; uint32_t nold; int run, nest;                        /* old: states that a running command (run) may still look at. nest: a command brings its own begin and end, which mean nothing inside a transaction */
    VChg *chg; uint32_t nchg; VSave *save; uint32_t nsave;
    uint64_t weight, weight_next; uint32_t floor;                    /* db/ahead.c. weight: bytes of the waiting changes in memory; floor: a running command counts from this change on */
    struct { char *name, *path, *tmp; Vdb *d; } *link; uint32_t nlink;      /* vdb_link; tmp: goes with it. A name that begins with a sign below ' ' is one that only a FROM named (code/files.c) */
    void *arc; char *arcf;                                           /* the archive that archive_read has open during a command, and its path */
    int keep, broken, no_files, page, still, plain; const char *label, *scope; uint32_t days; uint64_t *made;           /* keep: the next change keeps a version. broken: a command of this transaction failed. page: with no_files, but what lies in the .qvcol may be changed (the page of the person who works here). no_files: commands may not name files */
    int (*reach)(void *ctx, const char *path, char *err, size_t errlen); void *reach_ctx;      /* with page: the files that a cluster of files may have here (0: this one). NULL: none */
    void *lookers;                                                   /* the run (code/step.c) that looks at a text while it is carried out */
    uint64_t mem_max; const volatile int *stop;                      /* for commands: memory for one (0: 256 MiB), and a flag that ends it */
    struct { char db[24]; uint64_t gen; } *did; uint32_t ndid; int leased;      /* did: generations of the tables of keys that the last commit changed. leased: they are held by this handle */
    char **tmp; uint32_t ntmp;                                       /* files made for reading: they go when the transaction ends */
    VMine *mine; uint32_t nmine;
    void *session; int only;                                         /* session: prepared commands, cursors and settings (db/sql/more.c). only: the transaction may only read */
    MSweep *sweep; uint32_t nsweep; MCapped capped;
    uint64_t seq; void *keys;                                         /* seq: grows with every change of what this handle sees; keys: those that programs use */
    void *prog, *frame, *busy, *back, **ev, **late, *pauser; uint32_t nev, nlate; uint64_t steps; int tg_in, script, ro, told, held; char *said; int (*pause)(void *who, struct Vdb *d);      /* db/code: the programs of the file, the one that runs, what triggers are still to see */
    char *ident, *user; int sys, owner;                              /* db/code/rights.c. ident: who the network says it is; user: who has logged in; sys: the library itself is at work: all rights; owner: 1 the file belongs to this account, 2 not */
    struct RgCap *cap; int64_t capu; int as;                          /* cap: NULL, or the most that this handle may do, whoever owns the file (db/code/rights.c). capu: the number of the user it is of. as: a program runs, with the rights of its maker in this file, but never above cap */
    void *trial;                                                      /* db/code/tool.c: a test run, nothing of it is saved */
    VFaults *faults;                                                  /* the rows that the last command was refused for */
    void *idle, *wants; int wrote;                                   /* of db/tidy.c. wrote: closing looks for old values */
    VCOL_OWNER_FIELD
};
static void qv_close(Vdb *d);
static int qv_only(const char *path, HdrOf *of, char *err, size_t errlen);
static int qv_alone(const char *path, const char *data, const HdrOf *of, char *err, size_t errlen);
static void pg_let_go(Vdb *d);
enum { RG_SELECT = 1, RG_INSERT = 2, RG_UPDATE = 4, RG_DELETE = 8, RG_CREATE = 16, RG_ALTER = 32, RG_DROP = 64, RG_EXECUTE = 128, RG_GRANT = 256, RG_ALL = 255, RG_ANY = 1 << 20,
    RG_SEES = 1 | 2 | 4 | 8 | 16 | 32 | 64 | 256 };                    /* any of these: it is told that a table is there */
#include "faulty.c"
static int rg_need(Vdb *d, const char *db, const char *tab, uint32_t need, char *err, size_t errlen);      /* may it? tab NULL: in all of the database; db NULL: in all of the file */
static uint32_t rg_ops(const W5Op *ops, uint32_t n);
static int rg_sees_all(Vdb *d);                                       /* all names of this file may be told */
static int rg_sees(Vdb *d, const char *db, const char *tab);          /* there is some right on this table (tab NULL: on all of the database), so its name may be told */
static int rg_shown(Vdb *d, const char *tab, char *err, size_t errlen);      /* the same for a table of the database in use; VU_E_NOTFOUND: as if it were not there */
static struct RgCap *rg_cap_hold(struct RgCap *c);
static void rg_cap_drop(struct RgCap *c);
static const char *rg_cap_who(const struct Vdb *d);
static int rg_there(Vdb *d, const char *db);
static int qv_bring(Vdb *d, const char *from, const char *name, const char *to, int what, char *err, size_t errlen);
static void tg_forget(Vdb *d);
static int tr_begin(Vdb *d, char *err, size_t errlen);
static int tr_commit(Vdb *d, char *err, size_t errlen);
static int tr_rollback(Vdb *d, char *err, size_t errlen);
static void tr_drop(Vdb *d);
static void tg_late(Vdb *d, uint32_t from);
static void pg_keys_close(Vdb *d);
static void tg_after(Vdb *d);
static int tg_change(Vdb *d, const char *table, const W5Op *ops, uint32_t n, char *err, size_t errlen);
static int td_any(VReg *r);
static void td_note(Vdb *d, int old, uint64_t size);
static int cln_apart(const char *file, uint32_t wait, int (*gate)(void *ctx, int on), void *ctx, char *err, size_t errlen);      /* utils/cleanup: the large tables with old values are written again, with a short lock */
static void td_want(Vdb *d, int on);
static void td_drop(Vdb *d);
static void qm_close(Vdb *d);
static void rl_free(Vdb *d);
static void vd_temp_close(Vdb *d);
static int qt_committed(Vdb *d, char *err, size_t errlen);
#define VD_BEGIN(d) VU_ERR; vt_code = 0; if (!(d)) return vu_fail(err, errlen, VU_E_ARG, "no database file is open")

static uint8_t *vd_slurp(const char *path, uint64_t most, uint64_t *n, char *err, size_t errlen) {
    int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    V9Stat st;
    if (fd < 0 || v9_fstat(fd, &st)) { VU_SYS(path); if (fd >= 0) v9_close_fd(fd); return NULL; }
    if ((uint64_t)st.st_size > most) { v9_close_fd(fd); vu_fail(err, errlen, VU_E_LIMIT, "%s: larger than %llu bytes", path, VU_U(most)); return NULL; }
    uint8_t *p = (uint8_t *)edit_xmalloc((size_t)st.st_size + 1);
    *n = (uint64_t)st.st_size;
    if (fec_read_all(fd, p, *n, 0)) { VU_SYS(path); free(p); p = NULL; } else p[*n] = 0;
    v9_close_fd(fd);
    return p;
}
static void vd_hex(const uint8_t *p, char out[33]) { for (int k = 0; k < 16; k++) sprintf(out + 2 * k, "%02x", p[k]); }

/* ---- a new file, and one made of another */
/* the first bytes of a database file: it always grows, so nothing in them depends on its end. -> 0, -1: errno */
static int vd_head(int fd, const VHead *k, const uint8_t types[VCOL_TYPES_LEN]) {
    uint8_t h[VCOL_HDR_SIDE];
    VHead db = *k;
    db.flags |= VCOL_F_DB;
    const uint32_t at = hdr_new(h, &db);
    h[VCOL_OFF_STATE] |= VCOL_S_GROWS;
    if (!k->history) memcpy(h + VCOL_OFF_TYPES, types, VCOL_TYPES_LEN);      /* that place means something else in a history */
    if (hdr_uid_make(h, at)) { errno = EIO; return -1; }
    hdr_digest(h, at, h + VCOL_OFF_HDR_SHA);
    return wall(fd, h, at, 0);
}
/* the types in the prefix of an image that lies at `at` */
static int vd_types(int fd, uint64_t at, uint8_t bits[VCOL_TYPES_LEN]) {
    uint8_t t[VCOL_TYPES_LEN];
    if (fec_read_all(fd, t, sizeof t, at + VCOL_OFF_TYPES)) return -1;
    for (int k = 0; k < VCOL_TYPES_LEN; k++) bits[k] |= t[k];
    return 0;
}
/* a segment to the end of a database file. The image with the uid of a plain file loses it: in here it is one of many */
static int vt_copy_in(int from, W5Seg *s, int to, uint64_t *pos) {
    const int is = image_ident(from, s->off);
    if (is <= 0) return is ? -1 : vt_copy(from, s->off, s->len, to, pos, &s->off);
    const uint64_t at = (*pos + 7) & ~7ull; uint64_t len = 0; uint32_t crc = 0;
    const int rc = image_move(from, s->off, s->len, to, at, NULL, &len, &crc);
    if (rc) { if (rc > 0) errno = EINVAL; return -1; }
    s->off = at; s->len = len; s->footer_crc = crc; *pos = at + len;
    return 0;
}
/* the whole registry with all live segments into fd, one table after another. only: this database alone */
static int vr_rebuild(VReg *r, VrDb *only, int fd, uint64_t *pos, uint8_t types[VCOL_TYPES_LEN], char *err, size_t errlen) {
    int rc = VU_OK;
    if (only) {
        VrDb keep = *only;
        for (uint32_t k = 0; k < r->ndb; k++) if (&r->db[k] != only) vr_db_free(&r->db[k]);
        r->db[0] = keep; r->ndb = 1;
    }
    if ((rc = vr_all(r, 1, err, errlen))) return rc;
    r->npg = (r->ndb + VR_PAGE - 1) / VR_PAGE;
    r->pg = (VrPage *)conv_xrealloc(r->pg, ((size_t)r->npg + 1) * sizeof *r->pg);
    for (uint32_t k = 0; k < r->npg; k++) r->pg[k] = (VrPage){.dirty = 1};
    uint64_t all = 0; V9Part tell;
    for (uint32_t k = 0; k < r->ndb; k++) for (uint32_t q = 0; q < r->db[k].nt; q++) for (uint32_t z = 0; z < r->db[k].t[q].nseg; z++) all += r->db[k].t[q].seg[z].len;
    v9_part_begin(&tell, "copying", all);
    for (uint32_t k = 0; k < r->ndb; k++) {
        VrDb *d = &r->db[k];
        d->page = k / VR_PAGE; d->dirty = d->head_new = 1; d->npg = (d->nt + VR_PAGE - 1) / VR_PAGE;
        d->pg = (VrPage *)conv_xrealloc(d->pg, ((size_t)d->npg + 1) * sizeof *d->pg);
        for (uint32_t q = 0; q < d->npg; q++) d->pg[q] = (VrPage){.dirty = 1};
        for (uint32_t q = 0; q < d->nt; q++) {
            VrTab *t = &d->t[q];
            t->page = q / VR_PAGE; t->dirty = t->head_new = 1; t->nlist = 0;
            for (uint32_t z = 0; z < t->nseg; z++) { const int from = t->seg[z].reserved ? r->walfd : r->fd; if (vd_types(from, t->seg[z].off, types) || (t->live -= t->seg[z].len, vt_copy_in(from, &t->seg[z], fd, pos)) || (t->live += t->seg[z].len, 0)) { rc = VU_SYS("copy"); v9_part_end(&tell); return rc; } t->seg[z].reserved = 0; v9_part_add(&tell, t->seg[z].len); memset(&t->seg[z].page, 0, sizeof t->seg[z].page); }
        }
    }
    v9_part_end(&tell); r->ngone = 0; r->salt = 0;
    return VU_OK;
}
/* r as a file of its own at the name of the stage. It keeps what its file is and what may be done with it (partition file, version, permissions), unless r->other says it is another database:
 * that one is an ordinary file, and an archive or a file system only when all of it is taken */
static int vr_build(VReg *r, VrDb *only, const char *tmp, char *err, size_t errlen) {
    VHead k = hdr_plain, was;
    uint8_t types[VCOL_TYPES_LEN] = {0};
    k.ident = 1;
    if (r->own) k = *r->own;
    else if (r->fd >= 0) {
        const int is = hdr_head_fd(r->fd, &was);
        if (is <= 0) return is ? VU_SYS(tmp) : VR_BAD("%s: the file it is made of has a bad header", tmp);
        if (!r->other) { k = was; k.flags &= VCOL_F_PARTITION | VCOL_F_ARCHIVE | VCOL_F_FS; if (!k.stamped && !k.history) k.ident = 1; }
        else if (!only) k.flags = was.flags & (VCOL_F_ARCHIVE | VCOL_F_FS);
    }
    uint8_t first[VCOL_HDR_SIDE];
    uint64_t pos = hdr_new(first, &k);
    int fd = v9_open(tmp, (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0644);
    if (fd < 0) return VU_SYS(tmp);
    int rc = r->ndb ? vr_rebuild(r, only, fd, &pos, types, err, errlen) : VU_OK;
    if (!rc && vd_head(fd, &k, types)) rc = VU_SYS(tmp);              /* the types are known now */
    if (!rc) rc = vr_write(r, fd, &pos, 0, err, errlen);
    v9_close_fd(fd);
    return rc;
}
static void vd_blank(VrTab *t, int form, int inner) {                /* a head with a name and a block without rules */
    WJBuf j = {0}, b = {0};
    VdbBlock k = {.form = form, .outer = VDB_TABLE, .inner = inner, .version = 1, .time_ms = vu_now_ms(), .body = (char *)(uintptr_t)"{}", .len = 2};
    memcpy(k.id, t->id, 16);
    vb_pack(&k, &b);
    char *name = v9_strdup(t->name);
    vj_set_text((const uint8_t *)"{}", 2, "name", name, &j);
    vr_head_set(t, j.p, j.n, b.p, b.n);
    free(name); free(j.p); free(b.p);
}
static char *vd_stem(const char *path) {                             /* shop.sales.vcol -> shop.sales */
    const char *a = v9_base(path);
    const char *e = strrchr(a, '.');
    size_t n = e && e > a ? (size_t)(e - a) : strlen(a);
    return n ? vu_dup(a, n) : v9_strdup("table");
}
static int pt_to_db(const char *path, VReg *r, VrDb *d, char **tmp, char *err, size_t errlen);
/* k: flags, state, permissions and block of a new file (codec/header.c), NULL: an ordinary one, which may also be made of a plain file that is there */
static int vdb_init_go(const char *path, const char *database, const VHead *k, char *err, size_t errlen) {
    VU_ERR;
    vt_code = 0;
    if (!path || !*path || vt_is(path)) return vu_fail(err, errlen, VU_E_ARG, "a path of a file is needed");
    if (vcol_name_free(path, err, errlen)) return VU_E_ARG;
    const char *dn = database ? database : "main";
    int rc = vr_name_ok(dn, err, errlen);
    if (rc) return rc;
    V9Stat st;
    VuStage g;
    VReg *r = vr_none();
    if (vr_file_id) memcpy(r->id, vr_file_id, 16);
    else if (v9_random_bytes(r->id, 16)) { vr_free(r); return vu_fail(err, errlen, VU_E_IO, "no random bytes"); }
    r->own = k;
    if (v9_stat(path, &st)) {
        if (!(rc = vu_stage_open(path, &g, err, errlen))) {
            if (!vr_new_db(r, dn)) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes");
            if (!rc) rc = vr_build(r, NULL, g.tmp, err, errlen);
            if (rc) vu_stage_abort(&g); else rc = vu_stage_commit(&g, VU_CREATE, NULL, err, errlen);
        }
        vr_free(r);
        return rc;
    }
    W5Lock l;
    W5State s = {0};
    VHead was;
    if (k) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: the file is there already", path);
    else if (vr_is(path)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: this is a database file already", path);
    else if (hdr_head(path, &was) > 0 && hdr_in_set(&was)) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: a partition file of a set, or a version, cannot become a database file", path);
    else if (w5box_lock(path, &l, err, errlen)) rc = vu_classify(0, err);
    else {
        char *stem = vd_stem(path), *several = NULL;
        VrDb *d; VrTab *t = NULL;
        const int named = pt_named(path);
        if (w5box_verify_chain(path, NULL, NULL, NULL, err, errlen) && w5box_is(path) == 1) rc = vu_classify(0, err);      /* what is not whole does not become the start of something */
        else if (named) { if (!(d = vr_new_db(r, dn))) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes"); else rc = pt_to_db(path, r, d, &several, err, errlen); }
        else if (err[0] = 0, w5box_state(path, &s, err, errlen)) rc = vu_classify(0, err);
        else if (!s.rows) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: a file without rows cannot become a table", path);
        else if ((r->fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY)) < 0) rc = VU_SYS(path);
        else if (!(d = vr_new_db(r, dn)) || !(t = vr_new_tab(r, d, stem))) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes");
        if (!rc && t) {
            vd_blank(t, VDB_SQL, VDB_BOTH);
            t->seg = (W5Seg *)edit_xmalloc(((size_t)s.nseg + 1) * sizeof *t->seg);
            memcpy(t->seg, s.seg, (size_t)s.nseg * sizeof *t->seg);
            t->nseg = s.nseg; t->ngroups = s.ngroups; t->rows = s.rows; t->gen = s.gen;
            for (uint32_t q = 0; q < t->nseg; q++) t->live += t->seg[q].len;
        }
        if (!rc) {
            /* A new file in the place of the plain one, never the plain one with a registry behind it: its first bytes belong to its first image, and those of a database file say something else.
             * Whoever has the plain file open keeps it. Older generations, repair bytes and old values stay behind in it */
            if (!(rc = vu_stage_open(path, &g, err, errlen))) {
                rc = vr_build(r, NULL, g.tmp, err, errlen);
                v9_close_fd(r->fd); r->fd = -1;
                if (!rc && rename_held(g.tmp, path)) rc = VU_SYS(path);
                if (!rc) { char *dir = vu_dir_of(path); v9_fsync_dir(dir); free(dir); }
                vu_stage_abort(&g);
            }
        }
        if (several) { if (r->fd >= 0) v9_close_fd(r->fd); r->fd = -1; v9_unlink(several); free(several); }
        free(stem); free(s.seg);
        w5box_unlock(&l);
    }
    vr_free(r);
    return rc;
}
static int vdb_init_head(const char *path, const char *database, const VHead *k, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(-1, VCOL_SUB_DB, err, errlen);
    int rc_ = vdb_init_go(path, database, k, err, errlen);
    VLOG_DONE(c_, rc_, path, 0);
    return rc_;
}
int vdb_init(const char *path, const char *database, char *err, size_t errlen) { const int no = path ? ro_is(path, err, errlen) : 0; return no ? no : vdb_init_head(path, database, NULL, err, errlen); }
int vdb_init_stamped(const char *path, const char *database, const W5Stamp *stamp, char *err, size_t errlen) {
    if (!stamp || !hdr_id_ok(stamp->id, VCOL_KIND_DB)) return vu_fail(err, errlen, VU_E_ARG, "a damaged partition id, or not that of a database file");
    const VHead k = hdr_set_new(VCOL_F_PARTITION, 0, stamp->id);
    return vdb_init_head(path, database, &k, err, errlen);
}
/* a new version file (utils/versioning), still open for changes: hdr_perms_put freezes it when it is whole */
static int vdb_init_version(const char *path, const char *database, const uint8_t id[VCOL_PART_ID_LEN], int diff, char *err, size_t errlen) {
    const VHead k = hdr_set_new(0, (uint8_t)(VCOL_S_VERSION | (diff ? VCOL_S_DIFF : 0)), id);
    return vdb_init_head(path, database, &k, err, errlen);
}

/* ---- handles */
static void cv_sweep(const char *tmp);
static int vdb_open_go(const char *path, const VdbOpt *o, Vdb **out, char *err, size_t errlen) {
    VU_ERR;
    vt_code = 0;
    if (!path || !out || vt_is(path)) return vu_fail(err, errlen, VU_E_ARG, "a path of a file is needed");
    *out = NULL;
    if (!name_own && name_kind(path) == NAME_CONFIG) return name_says(NAME_CONFIG, path, err, errlen);
    const size_t pl = strlen(path);
    if (pl > 6 && !strcasecmp(path + pl - 6, ".qvcol")) {             /* its data lies beside it */
        char *p = (char *)edit_xmalloc(pl); memcpy(p, path, pl - 6); strcpy(p + pl - 6, ".vcol"); HdrOf of; V9Stat s0; int r0 = VU_OK;
        if (v9_stat(p, &s0) && o && o->create && !v9_stat(path, &s0) && !(r0 = qv_only(path, &of, err, errlen))) r0 = qv_alone(path, p, &of, err, errlen);
        if (!r0) r0 = vdb_open_go(p, o, out, err, errlen);
        free(p); return r0;
    }
    V9Stat st;
    int rc = VU_OK;
    if (v9_stat(path, &st)) {
        if (!o || !o->create) return VU_SYS(path);
        if ((rc = vdb_init(path, NULL, err, errlen)) && rc != VU_E_EXISTS) return rc;
    }
    if (!vr_is(path) && !vr_plain(path)) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: this is not a database file", path);
    VReg *r = vr_look(path, err, errlen);
    if (!r) return vu_classify(0, err);
    Vdb *d = (Vdb *)edit_xcalloc(sizeof *d);
    d->file = v9_strdup(path); d->mutex = d->rowfd = -1; d->pid = v9_getpid();
    if (o) d->o = *o;
    if (sys_setting("database.durability")) d->o.durability = VDB_NORMAL;      /* it has only two words */
    if (!d->o.idle_ms) d->o.idle_ms = (uint32_t)sys_setting_num("database.idleSeconds", 0) * 1000u;
    if (r->plain) d->o.read_only = d->plain = 1;
    for (uint32_t k = 0; k < r->ndb && !rc; k++) if (!(rc = vr_db_in(r, &r->db[k], err, errlen)) && (r->ndb == 1 || !strcmp(r->db[k].name, "main"))) d->use = v9_strdup(r->db[k].name);
    vr_free(r);
    if (rc) { free(d->use); free(d->file); free(d); return rc; }
    beside_note(d->file, 1);
    *out = d;
    return VU_OK;
}
int vdb_open(const char *path, const VdbOpt *o, Vdb **out, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_OPEN, VCOL_SUB_DB, err, errlen);
    int rc_ = vdb_open_go(path, o, out, err, errlen);
    VLOG_DONE(c_, rc_, path, 0);
    return rc_;
}
static void va_free(VAhead *h);
static void vd_chg_free(VChg *c) { va_free(c->a); free(c->a); files_free(&c->val); free(c->top); w5b_keep_free(&c->keep); free(c->label); free(c->scope); free(c->op); free(c->db); free(c->table); }
static void vd_mine_drop(Vdb *d, uint32_t k) { free(d->mine[k].db); free(d->mine[k].table); d->mine[k] = d->mine[--d->nmine]; }      /* the file itself is in d->tmp */
static void vd_mine_back(Vdb *d, uint32_t n) { for (uint32_t k = d->nmine; k-- > 0;) if (!n || d->mine[k].at > n) vd_mine_drop(d, k); }      /* only the first n changes are left */
static void vd_cut(Vdb *d, uint32_t n) { while (d->nchg > n) vd_chg_free(&d->chg[--d->nchg]); vd_mine_back(d, n); }      /* later changes are taken back */
static void vd_old_free(Vdb *d) { for (uint32_t k = 0; k < d->nold; k++) vr_free(d->old[k]); free(d->old); d->old = NULL; d->nold = 0; }
static void vd_notes_cut(Vdb *d, uint32_t n) { while (d->nnotes > n) { VNoted *x = &d->notes[--d->nnotes]; free(x->dn); free(x->table); free(x->json); } if (!n) { free(d->notes); d->notes = NULL; } }
/* the states of the transaction go; it is again as it was before the first of them */
static void vd_unlive(Vdb *d) {
    VLive *v = d->live;
    if (!v) return;
    vd_notes_cut(d, 0);
    if (v->at.end && !v->lost && d->pid == v9_getpid()) {
        const int fd = v9_open(d->file, (O_RDWR | O_CLOEXEC) | O_BINARY);
        if (fd >= 0) { if (!v9_ftruncate(fd, v->first) && !v9_fsync(fd)) vr_note_done(d->file); v9_close_fd(fd); }      /* if not, the next writer cuts it off */
    }
    if (v->wal >= 0) v9_close_fd(v->wal);
    vr_free(d->was); d->was = d->was0; d->snap = d->snap0; d->was0 = NULL;
    d->chg = d->chg0; d->nchg = d->nchg0; d->chg0 = NULL; d->nchg0 = 0;
    free(v); d->live = NULL;
}
static void vd_end(Vdb *d) {                                         /* the transaction is over, one way or the other */
    d->seq++; pg_keys_close(d);
    vd_unlive(d); vd_old_free(d); d->nest = 0;
    if (!d->rlkeep) rl_free(d);
    int mine = d->pid == v9_getpid();                                /* after a fork the files and the lock are those of the parent */
    for (uint32_t k = 0; k < d->nchg; k++) { VChg *c = &d->chg[k]; if (!mine) { c->val.lent = 1; if (c->a) for (EncMade *m = c->a->made; m; m = m->next) m->f.lent = 1; } vd_chg_free(c); }
    for (uint32_t k = 0; k < d->nsave; k++) free(d->save[k].name);
    d->weight = d->weight_next = 0;
    for (uint32_t k = 0; k < d->ntmp; k++) { if (mine) { cv_sweep(d->tmp[k]); v9_unlink(d->tmp[k]); } free(d->tmp[k]); }      /* w5_apply on it made a lock file */
    vd_mine_back(d, 0);
    free(d->mine); d->mine = NULL;
    free(d->chg); free(d->save); free(d->tmp);
    d->chg = NULL; d->save = NULL; d->tmp = NULL; d->nchg = d->nsave = d->ntmp = 0;
    vr_free(d->was); d->was = NULL;
    if (d->mutex >= 0) { if (mine) lock_drop(d->mutex); else v9_close_fd(d->mutex); }
    d->mutex = -1; d->in = d->now = d->broken = d->still = d->only = 0;
}
/* the start and the end of a change of the file. ddl: the file itself, not the WAL */
#define VD_FOR(bits) (1 | (int)(bits) << 8)                           /* ddl of a change that asks for more than to write: VCOL_MAY_* */
#define VD_WHOLE 2                                                   /* it is about a whole database or the file: not in a transaction */
static int vd_go_live(Vdb *d, char *err, size_t errlen);
static int vd_only_read(const Vdb *d, char *err, size_t errlen) {
    if (d->plain) return vu_fail(err, errlen, VU_E_PERM, "%s is no database file, so commands only read it. vdb_init (vcol init) makes a database of it", d->file);
    return vu_fail(err, errlen, VU_E_PERM, "%s was opened for reading only", d->file);
}
static int vd_enter(Vdb *d, int ddl, W5Lock *l, char *err, size_t errlen) {
    const uint32_t need = (uint32_t)ddl >> 8;
    if (d->pid != v9_getpid()) return vu_fail(err, errlen, VU_E_ARG, "this handle belongs to the process that opened it: open the file again after a fork");
    l->fd = l->mutex = -1;
    if (d->o.read_only) return vd_only_read(d, err, errlen);
    if (ddl && d->in && (!need || (ddl & VD_WHOLE))) return vu_fail(err, errlen, VU_E_ARG, "this cannot be done inside a transaction");
    if (ddl && d->in && !d->live) { const int no = vd_go_live(d, err, errlen); if (no) return no; }
    if (d->live && d->live->lost) return vu_fail(err, errlen, VU_E_OTHER, "the transaction cannot go on: roll it back");
    vt_wait_ms = d->o.wait_ms; vt_no_companion = d->o.no_companion; vt_leased = d->leased;
    lock_given = d->mutex; d->mutex = -1;
    lock_stop = d->stop;
    td_want(d, 1);
    vt_live = d->live;
    int rc = vt_enter(d->file, l, err, errlen);
    vt_live = NULL;
    td_want(d, 0);
    if (rc && d->live) d->live->lost = 1;
    lock_stop = NULL;
    old_left = old_many = 0;
    if (lock_given >= 0) { v9_close_fd(lock_given); lock_given = -1; }
    if (rc) { d->now = 0; vt_wait_ms = 0; vt_no_companion = 0; vt_leased = 0; return vt_class(err); }      /* the lock of an immediate transaction is gone: from here on it is one like others */
    vt_tx->normal = d->o.durability == VDB_NORMAL; vt_tx->later = 1; vt_tx->purge = d->o.purge_now ? W5_PURGE_NOW : W5_PURGE_LATER; vt_tx->keep_days = d->o.keep_days; vt_tx->keep_keys = d->keep_keys;
    if (ddl && (rc = need && may_go(d->file, need, err, errlen) ? VU_E_PERM : vt_to_file(vt_tx, err, errlen))) { vt_leave(l, rc, err, errlen); vt_wait_ms = 0; vt_no_companion = 0; vt_leased = 0; }
    return rc;
}
/* the transaction sees what it has just written */
static int vd_fresh(Vdb *d, char *err, size_t errlen) {
    const VSnap *was = vt_snap;
    vt_snap = &d->live->at;
    VReg *r = vr_load(d->file, 0, err, errlen);
    vt_snap = was;
    if (!r) { d->live->lost = 1; return -1; }
    if (d->run) { d->old = (VReg **)conv_xrealloc(d->old, ((size_t)d->nold + 1) * sizeof *d->old); d->old[d->nold++] = d->was; } else vr_free(d->was);
    d->was = r; d->snap = d->live->at;
    return 0;
}
static int vd_leave(Vdb *d, W5Lock *l, int rc, char *err, size_t errlen) {
    if (!rc && v9_step(0, 0)) rc = vu_fail(err, errlen, VU_E_OTHER, "stopped");      /* the last moment: from here on it is there for everybody */
    int m = -1;
    if (d->in && d->now) { m = l->mutex; l->mutex = -1; }            /* the transaction keeps it */
    uint64_t size = vt_tx->r ? vt_tx->r->end : 0;
    int bad = vt_leave(l, rc, err, errlen);
    if (d->in && d->now) d->mutex = m;
    if (!bad && !d->live) td_note(d, old_left, size);
    old_left = 0;
    if (!bad && d->live && d->live->at.end && d->snap.end != d->live->at.end && !vt_tx && vd_fresh(d, err, errlen)) { rc = -1; bad = 1; }
    vt_wait_ms = 0; vt_no_companion = 0; vt_leased = 0;
    if (!bad) { vt_code = 0; return VU_OK; }
    if (rc < -1) { vt_code = 0; return rc; }
    bad = vt_class(err);
    return rc && bad == VU_E_OTHER ? VU_E_ARG : bad;                 /* -1 is that as well */
}
static int vd_use(Vdb *d, const VReg *r, VrDb **b, char *err, size_t errlen) {
    if (!d->use) return vu_fail(err, errlen, VU_E_ARG, "which database? vdb_use names it");
    return vr_need(r, d->use, NULL, b, NULL, err, errlen);
}
static int vd_tab(Vdb *d, const VReg *r, const char *table, VrDb **b, VrTab **t, char *err, size_t errlen) {
    if (!table) return vu_fail(err, errlen, VU_E_ARG, "which table?");
    if (!d->use) return vu_fail(err, errlen, VU_E_ARG, "which database? vdb_use names it");
    if (vt_tx && r == vt_tx->r && vt_is_keys(d->use, table)) { int rc = vt_lease_free(d->file, err, errlen); if (rc) return rc; }
    return vr_need(r, d->use, table, b, t, err, errlen);
}
static void vd_did(Vdb *d, const VReg *r, const char *db) {
    VrDb *b; VrTab *t; char e[8];
    if (vr_need(r, db, "keys", &b, &t, e, sizeof e)) return;
    uint32_t k = 0; while (k < d->ndid && strcmp(d->did[k].db, db)) k++;
    if (k == d->ndid) { d->did = conv_xrealloc(d->did, ((size_t)k + 1) * sizeof *d->did); snprintf(d->did[k].db, sizeof d->did[k].db, "%s", db); d->ndid++; }
    d->did[k].gen = t->gen;
}
/* the state a reading function sees */
static VReg *vd_look(Vdb *d, char *err, size_t errlen) {
    if (d->in) { const VSnap *was = vt_snap; vt_snap = &d->snap; VReg *r = vr_load(d->file, 0, err, errlen); vt_snap = was; return r; }
    return vr_look(d->file, err, errlen);
}
/* the rows of a table as a reader of this state sees them, < 0: error. VrTab.rows counts what is stored: rows that a waiting DELETE hides are in it. The caller holds vt_readers since before r was loaded */
static int64_t vd_shown(Vdb *d, VReg *r, VrDb *b, VrTab *t, char *err, size_t errlen) {
    int some = 0;
    if (!t->nseg) return 0;
    if (vr_segs(r, t, err, errlen)) return vu_classify(0, err);
    for (uint32_t z = 0; z < t->nseg && !some; z++) some = t->seg[z].flags == 1;
    if (!some) return (int64_t)t->rows;
    VSnap one = {d->file, r->ino, r->end, r->salt, r->wal_end, r->walfd + 1};
    const VSnap *was = vt_snap;
    vt_snap = &one;
    W5Many *s = vt_open_tab(d->file, r, b, t, err, errlen);
    vt_snap = was;
    if (!s) return vu_classify(0, err);
    int64_t n = (int64_t)w5set_rows(s);
    w5set_close(s);
    return n;
}
static void hst_close(const char *path);
int vdb_close(Vdb *d, char *err, size_t errlen) {
    VU_ERR;
    if (!d) return VU_OK;
    const int mine = d->pid == v9_getpid() && !d->o.read_only;
    if (mine) hst_after(d->file);                                    /* what others left; after this it is the clean-up */
    HST_ENTER(NULL, NULL, 'C');
    vd_end(d); tr_drop(d); tg_forget(d); qm_close(d); vd_temp_close(d); qv_close(d); if (d->faults) { vf_clear(d->faults); free(d->faults); d->faults = NULL; } free(d->said); free(d->ident); free(d->user); rg_cap_drop(d->cap); d->cap = NULL;
    for (uint32_t k = 0; k < d->nlink; k++) { char e[8]; char *t = d->link[k].tmp; free(d->link[k].name); free(d->link[k].path); vdb_close(d->link[k].d, e, sizeof e); if (t) { cv_sweep(t); v9_unlink(t); free(t); } }
    free(d->link);
    if (d->pid == v9_getpid()) td_drop(d);
    int rc = VU_OK;
    VReg *r = d->o.read_only || d->pid != v9_getpid() ? NULL : vr_load(d->file, 0, err, errlen);
    int wait = 0;                                                    /* dead bytes that could not be wiped while somebody read */
    for (uint32_t k = 0; r && k < r->ngone && !wait; k++) wait = !vt_wiped(r->fd, &r->gone[k]);
    V9Stat st;
    if (r && !v9_fstat(r->fd, &st) && (uint64_t)st.st_size > vr_kept(r->fd, d->file, r->end)) wait = 1;      /* a writer that died left something behind the last state: vd_enter cuts it off */
    int old = r && d->wrote && td_any(r);                            /* values that UPDATE and DELETE left */
    if (r && (r->salt || wait || old) && !vrep_may_write(d->file, NULL, 0)) {      /* one file again, when nobody is reading */
        W5Lock l;
        char e[200];
        const int alone = vt_alone(d->file);
        uint32_t was = d->o.wait_ms;
        d->o.wait_ms = 1;
        if (old) cln_apart(d->file, 1, NULL, NULL, e, sizeof e);
        if (old && !vd_enter(d, 0, &l, e, sizeof e)) vd_leave(d, &l, cln_tables(e, sizeof e), e, sizeof e);      /* somebody else writes, or the disk is full: the next one who closes. Nothing is lost */
        if (alone && !vd_enter(d, 0, &l, e, sizeof e)) {
            rc = vt_publish_now(vt_tx, 1, err, errlen);
            if (!rc && (wait || old)) vt_erase(vt_tx, -1);
            rc = vd_leave(d, &l, rc, err, errlen);
        } else if (!alone && wait && !vd_enter(d, 0, &l, e, sizeof e)) { vt_erase(vt_tx, -1); vd_leave(d, &l, VU_OK, e, sizeof e); }      /* what the readers do not need */
        if (!alone && r->walfd >= 0 && r->wal_txn > r->wal_first && sys_setting_num("database.checkpointSeconds", 0) && !vd_enter(d, 1, &l, e, sizeof e)) { vt_tx->moves = 1; vd_leave(d, &l, VU_OK, e, sizeof e); }      /* others have it open, and this program will not be there when the time is over */
        d->o.wait_ms = was;
        td_drop(d);                                                  /* the steps above are changes as well */
    }
    vr_free(r);
    HST_LEAVE();
    if (mine) hst_close(d->file);
    if (d->pid == v9_getpid()) { beside_note(d->file, -1); beside_sweep(d->file); }
    free(d->file); free(d->use); free(d->did); free(d->sweep); free(d);
    return rc;
}
int vdb_link(Vdb *d, const char *name, const char *path, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (!name || !*name || strchr(name, '.') || !path) return vu_fail(err, errlen, VU_E_ARG, "another file needs a name without a dot");
    if (d->in) return vu_fail(err, errlen, VU_E_ARG, "another file is named before a transaction begins");
    if (d->nlink >= 200) return vu_fail(err, errlen, VU_E_LIMIT, "at most 200 other files");
    for (uint32_t k = 0; k < d->nlink; k++) if (!strcmp(d->link[k].name, name)) return vu_fail(err, errlen, VU_E_EXISTS, "another file is called '%s' already", name);
    VdbOpt o = d->o; Vdb *x = NULL;
    o.read_only = 1; o.create = 0;
    const int rc = vdb_open(path, &o, &x, err, errlen);
    if (rc) return rc;
    d->link = conv_xrealloc(d->link, ((size_t)d->nlink + 1) * sizeof *d->link);
    x->no_files = d->no_files; x->ident = d->ident ? v9_strdup(d->ident) : NULL; x->user = d->user ? v9_strdup(d->user) : NULL; x->cap = rg_cap_hold(d->cap); x->capu = d->capu;      /* the same rights as here */
    memset(&d->link[d->nlink], 0, sizeof *d->link); d->link[d->nlink].name = v9_strdup(name); d->link[d->nlink].path = v9_strdup(path); d->link[d->nlink++].d = x;
    return VU_OK;
}
int vdb_use(Vdb *d, const char *name, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (!name) return vu_fail(err, errlen, VU_E_ARG, "which database?");
    VReg *r = vd_look(d, err, errlen);
    if (!r) return vu_classify(0, err);
    VrDb *b;
    int rc = vr_need(r, name, NULL, &b, NULL, err, errlen);
    vr_free(r);
    if (!rc) { char *n = v9_strdup(name); free(d->use); d->use = n; }
    return rc;
}
const char *vdb_using(const Vdb *d) { return d ? d->use : NULL; }

/* ---- databases */
static int vd_json_ok(const char *text, char *err, size_t errlen) {
    if (!text) return VU_OK;
    WJDoc j; wj_init(&j);
    int64_t x = strlen(text) > VR_JSON_MAX ? -1 : wj_parse(&j, (const uint8_t *)text, strlen(text));
    int ok = x >= 0 && j.node[x].t == WJ_OBJ;
    wj_free(&j);
    return ok ? VU_OK : vu_fail(err, errlen, VU_E_ARG, "this must be a JSON object of at most 1 MiB");
}
static int vdb_db_create_go(Vdb *d, const char *name, const char *settings, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (rg_need(d, NULL, NULL, RG_CREATE, err, errlen)) return rg_there(d, name) ? vu_fail(err, errlen, VU_E_EXISTS, "database '%s' exists already", name) : VU_E_PERM;
    W5Lock l;
    int rc = vr_name_ok(name, err, errlen);
    if (!rc) rc = vd_json_ok(settings, err, errlen);
    if (rc || (rc = vd_enter(d, VD_FOR(VCOL_MAY_CREATE), &l, err, errlen))) return rc;
    VrDb *b;
    int f = vr_find_db(vt_tx->r, name, &b, err, errlen);
    if (f) rc = f < 0 ? f : vu_fail(err, errlen, VU_E_EXISTS, "there is a database '%s' already", name);
    else if (!(b = vr_new_db(vt_tx->r, name))) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes");
    else {
        if (settings) { WJBuf h = {0}; vj_set_text((const uint8_t *)settings, strlen(settings), "name", name, &h); free(b->head); b->head = h.p; b->head_len = (uint32_t)h.n; }
        vt_tx->touched = 1;
    }
    rc = vd_leave(d, &l, rc, err, errlen);
    if (!rc && !d->use) d->use = v9_strdup(name);
    return rc;
}
int vdb_db_create(Vdb *d, const char *name, const char *settings, char *err, size_t errlen) {
    VLOG_ENTER(d, "Vdb");
    VlogHook c_ = vlog_in(-1, VCOL_SUB_DB, err, errlen);
    int rc_ = vdb_db_create_go(d, name, settings, err, errlen);
    VLOG_DONE(c_, rc_, d ? d->file : NULL, 0);
    VLOG_LEAVE(d);
    return rc_;
}
static int vdb_db_rename_go(Vdb *d, const char *name, const char *to, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (rg_need(d, name, NULL, RG_ALTER, err, errlen)) return VU_E_PERM;
    W5Lock l;
    int rc = vr_name_ok(to, err, errlen);
    if (rc || !name || (rc = vd_enter(d, VD_FOR(VCOL_MAY_UPDATE) | VD_WHOLE, &l, err, errlen))) return rc ? rc : vu_fail(err, errlen, VU_E_ARG, "which database?");
    VrDb *b, *o;
    if (!(rc = vr_need(vt_tx->r, name, NULL, &b, NULL, err, errlen))) {
        int f = strcmp(name, to) ? vr_find_db(vt_tx->r, to, &o, err, errlen) : 0;
        if (f) rc = f < 0 ? f : vu_fail(err, errlen, VU_E_EXISTS, "there is a database '%s' already", to);
        else {
            WJBuf h = {0};
            vj_set_text(b->head, b->head_len, "name", to, &h);
            free(b->head); free(b->name);
            b->head = h.p; b->head_len = (uint32_t)h.n; b->head_new = 1; b->name = v9_strdup(to); b->hash = vr_hash(to);
            vr_touch(vt_tx->r, b, NULL); vt_tx->touched = 1;
        }
    }
    int mine = d->use && !strcmp(d->use, name);
    rc = vd_leave(d, &l, rc, err, errlen);
    if (!rc && mine) { char *n = v9_strdup(to); free(d->use); d->use = n; }
    return rc;
}
int vdb_db_rename(Vdb *d, const char *name, const char *to, char *err, size_t errlen) {
    VLOG_ENTER(d, "Vdb");
    VlogHook c_ = vlog_in(-1, VCOL_SUB_DB, err, errlen);
    int rc_ = vdb_db_rename_go(d, name, to, err, errlen);
    VLOG_DONE(c_, rc_, d ? d->file : NULL, 0);
    VLOG_LEAVE(d);
    return rc_;
}
static int vd_db_gone(VReg *r, VrDb *b, char *err, size_t errlen) {
    if (r->ndb == 1) return vu_fail(err, errlen, VU_E_ARG, "a file keeps at least one database: remove the file instead");
    int rc = VU_OK;
    for (uint32_t k = 0; k < b->nt && !rc; k++) if (!(rc = vr_segs(r, &b->t[k], err, errlen))) vr_let_go(r, &b->t[k]);
    if (rc) return rc;
    r->pg[b->page].dirty = 1;
    uint32_t k = (uint32_t)(b - r->db);
    vr_db_free(b);
    memmove(b, b + 1, (size_t)(r->ndb - k - 1) * sizeof *b);
    r->ndb--;
    vt_tx->touched = 1;
    return VU_OK;
}
static int vdb_db_drop_go(Vdb *d, const char *name, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (rg_need(d, name, NULL, RG_DROP, err, errlen)) return VU_E_PERM;
    W5Lock l; VrDb *b;
    int rc = name ? vd_enter(d, VD_FOR(VCOL_MAY_DELETE) | VD_WHOLE, &l, err, errlen) : vu_fail(err, errlen, VU_E_ARG, "which database?");
    if (rc) return rc;
    if (!(rc = vr_need(vt_tx->r, name, NULL, &b, NULL, err, errlen))) rc = vd_db_gone(vt_tx->r, b, err, errlen);
    rc = vd_leave(d, &l, rc, err, errlen);
    if (!rc && d->use && !strcmp(d->use, name)) { free(d->use); d->use = NULL; }
    return rc;
}
int vdb_db_drop(Vdb *d, const char *name, char *err, size_t errlen) {
    VLOG_ENTER(d, "Vdb");
    VlogHook c_ = vlog_in(-1, VCOL_SUB_DB, err, errlen);
    int rc_ = vdb_db_drop_go(d, name, err, errlen);
    VLOG_DONE(c_, rc_, d ? d->file : NULL, 0);
    VLOG_LEAVE(d);
    return rc_;
}
static int vdb_db_list_go(Vdb *d, WJBuf *o, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (rg_need(d, NULL, NULL, RG_ANY, err, errlen)) return VU_E_PERM;
    int rfd = vt_readers(d->file), told = 0;
    const int all = rg_sees_all(d);
    VReg *r = vd_look(d, err, errlen);
    int rc = r ? VU_OK : vu_classify(0, err);
    if (!rc) vu_s(o, "[");
    for (uint32_t k = 0; !rc && k < r->ndb; k++) {
        VrDb *b = &r->db[k];
        if ((rc = vr_db_in(r, b, err, errlen))) break;
        uint64_t rows = 0, live = 0; uint32_t n = 0; char id[33];
        uint8_t *see = (uint8_t *)edit_xcalloc((size_t)b->nt + 1); int some = all || rg_sees(d, b->name, NULL);      /* a partition is seen with its table */
        if (some) memset(see, 1, b->nt);
        else {
            for (uint32_t q = 0; q < b->nt && !rc; q++) if (b->t[q].parent == VR_NONE && !(rc = vr_head(r, &b->t[q], err, errlen))) some |= see[q] = (uint8_t)rg_sees(d, b->name, b->t[q].name);
            for (uint32_t q = 0; q < b->nt; q++) if (b->t[q].parent != VR_NONE) for (uint32_t z = 0; z < b->nt; z++) if (b->t[z].parent == VR_NONE && b->t[z].no == vt_root(&b->t[q])) see[q] = see[z];
        }
        for (uint32_t q = 0; q < b->nt && !rc; q++) if (see[q]) { int64_t m = vd_shown(d, r, b, &b->t[q], err, errlen); if (m < 0) rc = (int)m; else rows += (uint64_t)m; live += b->t[q].live; n += b->t[q].parent == VR_NONE; }
        free(see);
        if (rc) break;
        if (!some) continue;
        vd_hex(b->id, id);
        vu_s(o, told++ ? ",{\"name\":" : "{\"name\":"); vu_q(o, b->name);
        vu_f(o, ",\"number\":%u,\"id\":\"%s\",\"tables\":%u,\"rows\":%llu,\"bytes\":%llu,\"generation\":%llu}", b->no, id, n, VU_U(rows), VU_U(live), VU_U(b->gen));
    }
    if (!rc) vu_s(o, "]");
    vr_free(r);
    if (rfd >= 0) v9_close_fd(rfd);
    return rc;
}
int vdb_db_list(Vdb *d, WJBuf *o, char *err, size_t errlen) {
    uint64_t at = o ? o->n : 0;
    for (int k = 0;; k++) {                                           /* the file was replaced meanwhile, and no transaction is open: again with the new one */
        if (o) o->n = at;
        int rc = vdb_db_list_go(d, o, err, errlen);
        if (rc != VU_E_CONFLICT || d->in || k == 20) return rc;
    }
}
/* databases of another file, all of them in one change */
static int vd_attach(Vdb *d, const char *path, const char *const *names, const char *const *news, uint32_t n, char *err, size_t errlen) {
    int rc = VU_OK, rfd = -1;
    for (uint32_t q = 0; q < n; q++) if ((rc = vr_name_ok(news[q], err, errlen))) return rc;
    if (!vr_is(path)) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: this is not a database file", path);
    rfd = vt_readers(path);
    VReg *s = vr_load(path, 0, err, errlen);
    VrDb *from, *b;
    W5Lock l;
    if (!s) rc = vu_classify(0, err);
    for (uint32_t q = 0; q < n && !rc; q++) if (!(rc = vr_need(s, names[q], NULL, &from, NULL, err, errlen))) for (uint32_t k = 0; k < from->nt && !rc; k++) if (!(rc = vr_head(s, &from->t[k], err, errlen))) rc = vr_segs(s, &from->t[k], err, errlen);
    if (!rc && !(rc = vd_enter(d, VD_FOR(VCOL_MAY_CREATE) | VD_WHOLE, &l, err, errlen))) {
        VTx *x = vt_tx;
        for (uint32_t q = 0; q < n && !rc; q++) {
        const char *as = news[q];
        int f = vr_find_db(x->r, as, &b, err, errlen);
        if (f < 0 || (rc = vr_need(s, names[q], NULL, &from, NULL, err, errlen))) rc = rc ? rc : f;
        else if (f) rc = f < 0 ? f : vu_fail(err, errlen, VU_E_EXISTS, "there is a database '%s' already", as);
        else if (!(b = vr_new_db(x->r, as))) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes");
        else if (!(rc = vt_ready(x, err, errlen))) {
            int copy = 0;                                            /* a copy of a database that is here keeps the new id */
            for (uint32_t k = 0; k < x->r->ndb; k++) copy |= !memcmp(x->r->db[k].id, from->id, 16);
            if (!copy) memcpy(b->id, from->id, 16);
            WJBuf h = {0};
            vj_set_text(from->head, from->head_len, "name", as, &h);
            free(b->head); b->head = h.p; b->head_len = (uint32_t)h.n;
            b->next_table = from->next_table;
            b->t = (VrTab *)edit_xcalloc(((size_t)from->nt + 1) * sizeof *b->t);
            b->npg = (from->nt + VR_PAGE - 1) / VR_PAGE;
            b->pg = (VrPage *)edit_xcalloc(((size_t)b->npg + 1) * sizeof *b->pg);
            for (uint32_t k = 0; k < b->npg; k++) b->pg[k].dirty = 1;
            for (uint32_t k = 0; k < from->nt && !rc; k++) {
                VrTab *t = &b->t[k], *q = &from->t[k];
                *t = *q;
                t->rules = NULL; t->name = v9_strdup(q->name); t->page = k / VR_PAGE; t->dirty = t->bumped = t->head_new = 1; t->staged = 0; t->list = NULL; t->nlist = 0;
                t->head = (uint8_t *)vu_dup(q->head, q->head_len);
                t->seg = (W5Seg *)edit_xcalloc(((size_t)q->nseg + 1) * sizeof *t->seg);
                if (q->nseg) memcpy(t->seg, q->seg, (size_t)q->nseg * sizeof *t->seg);
                b->nt = k + 1;
                for (uint32_t z = 0; z < t->nseg && !rc; z++) { if (vt_copy(t->seg[z].reserved ? s->walfd : s->fd, t->seg[z].off, t->seg[z].len, x->r->fd, &x->pos, &t->seg[z].off)) rc = VU_SYS(d->file); t->seg[z].reserved = 0; memset(&t->seg[z].page, 0, sizeof t->seg[z].page); }
            }
            if (!rc) {                                                /* its types come along */
                uint8_t ty[VCOL_TYPES_LEN] = {0};
                if (vd_types(s->fd, 0, ty) || hdr_grow(x->r->fd, ty) < 0) rc = VU_SYS(d->file);
            }
            x->touched = 1;
        }
        }
        rc = vd_leave(d, &l, rc, err, errlen);
    }
    vr_free(s);
    if (rfd >= 0) v9_close_fd(rfd);
    return rc;
}
static int vdb_db_attach_go(Vdb *d, const char *path, const char *name, const char *as, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (!path || !name) return vu_fail(err, errlen, VU_E_ARG, "which file and which database?");
    if (!as) as = name;
    if (rg_need(d, NULL, NULL, RG_CREATE | RG_INSERT, err, errlen)) return VU_E_PERM;
    int rc = qv_bring(d, path, name, as, 0, err, errlen);
    if (!rc && !(rc = vd_attach(d, path, &name, &as, 1, err, errlen))) rc = qv_bring(d, path, name, as, 1, err, errlen);
    return rc;
}
int vdb_db_attach(Vdb *d, const char *path, const char *name, const char *as, char *err, size_t errlen) {
    VLOG_ENTER(d, "Vdb");
    VlogHook c_ = vlog_in(-1, VCOL_SUB_DB, err, errlen);
    int rc_ = vdb_db_attach_go(d, path, name, as, err, errlen);
    VLOG_DONE(c_, rc_, d ? d->file : NULL, 0);
    VLOG_LEAVE(d);
    return rc_;
}
static int vdb_db_detach_go(Vdb *d, const char *name, const char *path, int keep, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (!name || !path || vt_is(path)) return vu_fail(err, errlen, VU_E_ARG, "which database, and into which file?");
    if (rg_need(d, name, NULL, keep ? RG_SELECT : RG_SELECT | RG_DROP, err, errlen)) return VU_E_PERM;
    W5Lock l; VrDb *b;
    VuStage g;
    int rc = qv_bring(d, d->file, name, name, 0, err, errlen); if (rc) return rc;
    rc = vd_enter(d, VD_FOR(keep ? VCOL_MAY_READ : VCOL_MAY_READ | VCOL_MAY_DELETE) | VD_WHOLE, &l, err, errlen);
    if (rc) return rc;
    if (!(rc = vr_need(vt_tx->r, name, NULL, &b, NULL, err, errlen)) && !keep && vt_tx->r->ndb == 1) rc = vu_fail(err, errlen, VU_E_ARG, "this is the only database: the file has the wanted form already");
    if (!rc) {
        rc = vt_publish_now(vt_tx, 0, err, errlen);                  /* what was in the WAL is read from the file below */
    }
    if (!rc && !(rc = vu_stage_open(path, &g, err, errlen))) {
        VReg *r = vr_load(d->file, 0, err, errlen);
        VrDb *one;
        if (!r) rc = vu_classify(0, err);
        if (!rc && !(rc = vr_need(r, name, NULL, &one, NULL, err, errlen))) {
            if (v9_random_bytes(r->id, 16)) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes");
            r->flags = 0; r->gen = 0; r->other = 1;
            if (!rc) rc = vr_build(r, one, g.tmp, err, errlen);
        }
        vr_free(r);
        if (rc) vu_stage_abort(&g); else rc = vu_stage_commit(&g, VU_CREATE, NULL, err, errlen);
        if (!rc && !keep) { Vdb *n = NULL; if (!(rc = vdb_open(path, NULL, &n, err, errlen))) { char e[300]; rc = qv_bring(n, d->file, name, name, 1, err, errlen); vdb_close(n, e, sizeof e); } }      /* it goes there with its programs, while it is still here */
        /* from here on it is there twice: a stop in between loses nothing */
        if (!rc && !keep && !(rc = vr_need(vt_tx->r, name, NULL, &b, NULL, err, errlen))) rc = vd_db_gone(vt_tx->r, b, err, errlen);
    }
    rc = vd_leave(d, &l, rc, err, errlen);
    if (!rc && keep) { Vdb *n = NULL; if (!(rc = vdb_open(path, NULL, &n, err, errlen))) { char e[300]; rc = qv_bring(n, d->file, name, name, 1, err, errlen); vdb_close(n, e, sizeof e); } }
    if (!rc && !keep && d->use && !strcmp(d->use, name)) { free(d->use); d->use = NULL; }
    return rc;
}
int vdb_db_detach(Vdb *d, const char *name, const char *path, int keep, char *err, size_t errlen) {
    VLOG_ENTER(d, "Vdb");
    VlogHook c_ = vlog_in(-1, VCOL_SUB_DB, err, errlen);
    int rc_ = vdb_db_detach_go(d, name, path, keep, err, errlen);
    VLOG_DONE(c_, rc_, d ? d->file : NULL, 0);
    VLOG_LEAVE(d);
    return rc_;
}

/* ---- tables */
typedef struct { int parted, kind, parts; VNames by; char step[24]; double num; } VPart;      /* kind: 1 range, 2 list, 3 hash. num: the step of a range of numbers, 0: a part of a date */
static int vp_parse(const WJDoc *d, int64_t s, VPart *p, char *err, size_t errlen) {
    static const char *const known[] = {"layout", "chunk_bytes", "partition_rows", "level", "by", "kind", "step", "parts", "part", "safe", NULL};
    char bad[80];
    memset(p, 0, sizeof *p);
    if (s < 0) return VU_OK;
    if (!vj_known(d, s, known, bad, sizeof bad)) return vu_fail(err, errlen, VU_E_ARG, "storage: '%s' is not known here", bad);
    const int64_t sf = ov_get(d, s, "safe");
    if (sf >= 0 && d->node[sf].t != WJ_TRUE && d->node[sf].t != WJ_FALSE) return vu_fail(err, errlen, VU_E_ARG, "storage: safe is true or false");
    int64_t l = ov_get(d, s, "layout"), by = ov_get(d, s, "by"), k = ov_get(d, s, "kind"), st = ov_get(d, s, "step"), cb = vj_int(d, s, "chunk_bytes", 0), pr = vj_int(d, s, "partition_rows", 0);
    if (cb < 0 || cb > (8 << 20) || pr < 0) return vu_fail(err, errlen, VU_E_ARG, "storage: chunk_bytes is at most 8 MiB, and partition_rows is not negative");
    if (l < 0 || ov_is(d, l, "chunked") || ov_is(d, l, "contiguous")) return by < 0 ? VU_OK : vu_fail(err, errlen, VU_E_ARG, "storage: only a partitioned table has \"by\"");
    if (!ov_is(d, l, "partitioned")) return vu_fail(err, errlen, VU_E_ARG, "storage: the layout is contiguous, chunked or partitioned");
    p->parted = 1;
    if (by >= 0 && d->node[by].t == WJ_STR) { char *one = vj_dup(d, by); vn_add(&p->by, one); free(one); }
    else if (vj_names(d, by, &p->by)) { vnames_free(&p->by); return vu_fail(err, errlen, VU_E_ARG, "storage: \"by\" names the columns that divide the rows"); }
    p->kind = k < 0 || ov_is(d, k, "range") ? 1 : ov_is(d, k, "list") ? 2 : ov_is(d, k, "hash") ? 3 : 0;
    int ok = p->kind != 0;
    if (p->kind == 1) {
        static const char *const steps[] = {"1 year", "1 month", "1 day", "1 hour"};
        ok = p->by.n == 1 && st >= 0;
        if (ok && d->node[st].t == WJ_STR) { ok = 0; for (int q = 0; q < 4; q++) if (ov_is(d, st, steps[q])) { ok = 1; snprintf(p->step, sizeof p->step, "%s", steps[q]); } }
        else if (ok) { p->num = d->node[st].t == WJ_INT ? (double)d->node[st].v.i : d->node[st].t == WJ_FLOAT ? d->node[st].v.f : 0; ok = p->num > 0 && isfinite(p->num); }
    }
    if (p->kind == 3) { int64_t n = vj_int(d, s, "parts", 0); ok = n > 0 && n <= 4096; p->parts = (int)n; }
    if (!ok) { vnames_free(&p->by); return vu_fail(err, errlen, VU_E_ARG, "storage: a range has one column and a \"step\" (\"1 year\", \"1 month\", \"1 day\", \"1 hour\" or a number), a list has columns, a hash has \"parts\" up to 4096"); }
    return VU_OK;
}
static int vp_of(const VrTab *t, VPart *p, char *err, size_t errlen) { WJDoc j; int64_t x = vt_json(t, &j); int rc = vp_parse(&j, ov_get(&j, x, "storage"), p, err, errlen); wj_free(&j); return rc; }
static int vp_key_ok(const VRules *r, const VPart *p, char *err, size_t errlen) {      /* else every insert would have to search all partitions */
    for (uint32_t k = 0; p->parted && k < r->nuniq; k++) for (uint32_t q = 0; q < p->by.n; q++) if (!vn_has(&r->uniq[k], p->by.c[q])) return vu_fail(err, errlen, VU_E_ARG, "a key of a partitioned table has to contain the column '%s' that divides it", p->by.c[q]);
    return VU_OK;
}
static int vt_part_ok(const VReg *g, VrDb *d, const VrTab *t, const struct Change_ *c, char *err, size_t errlen) {
    if (c->rows && !vt_routing) return VT_NO(VU_E_UNSUPPORTED, "'%s' is a partition: new rows go to its table, with vdb_change", t->name);
    VrTab *u = vr_find_no(d, t->parent);
    VPart p = {0};
    int rc = !u ? VR_BAD("a partition without its table") : vr_head(g, u, err, errlen);
    if (!rc) rc = vp_of(u, &p, err, errlen);
    for (uint32_t z = 0; z < c->nset && !rc; z++) for (uint32_t q = 0; q < p.by.n && !rc; q++)
        if (is_named(c->set[z].set, c->set[z].nset, (const uint8_t *)p.by.c[q], (uint32_t)strlen(p.by.c[q])) >= 0) rc = VT_NO(VU_E_UNSUPPORTED, "column '%s' says in which partition a row is: delete the row and add it again", p.by.c[q]);
    vnames_free(&p.by);
    return rc;
}
/* the rules a caller gives, as the table keeps them: foreign keys name tables by number */
static int vd_body(const VReg *r, VrDb *b, VrTab *t, const VdbBlock *in, uint64_t version, WJBuf *out, char *err, size_t errlen) {
    WJBuf o = {0}, f = {0};
    const char *body = in->body && in->len ? in->body : "{}";
    uint64_t n = in->body && in->len ? in->len : 2;
    WJDoc j; wj_init(&j);
    int64_t x = n > VR_JSON_MAX ? -1 : wj_parse(&j, (const uint8_t *)body, n), fk = ov_get(&j, x, "foreign");
    int rc = x >= 0 && j.node[x].t == WJ_OBJ ? VU_OK : vu_fail(err, errlen, VU_E_ARG, "the rules must be a JSON object of at most 1 MiB");
    if (!rc && fk >= 0 && j.node[fk].t == WJ_ARR) {
        uint64_t c = (uint64_t)fk + 1;
        vu_s(&f, "[");
        for (uint32_t k = 0; k < j.node[fk].n && !rc; k++, c = wj_next(&j, c)) {
            char *to = vj_dup(&j, ov_get(&j, (int64_t)c, "table"));
            WJBuf one = {0};
            if (k) vu_s(&f, ",");
            wj_dump(&j, c, 0, &one);
            if (to) {
                VrTab *u = NULL;
                int got = !strcmp(to, t->name) ? (u = t, 1) : vr_find_tab(r, b, to, &u, err, errlen);
                if (got <= 0) rc = got < 0 ? got : vu_fail(err, errlen, VU_E_NOTFOUND, "foreign key: no table '%s'", to);
                else { char no[16]; snprintf(no, sizeof no, "%u", u->no); vj_set(one.p, one.n, "table", no, strlen(no), &f); }
            } else wjb_put(&f, one.p, one.n);
            free(one.p); free(to);
        }
        vu_s(&f, "]");
        vj_set((const uint8_t *)body, n, "foreign", (const char *)f.p, f.n, &o);
    } else if (!rc) wjb_put(&o, body, n);
    wj_free(&j); free(f.p);
    VdbBlock k = *in;
    k.version = version; k.time_ms = vu_now_ms(); k.body = (char *)o.p; k.len = o.n;
    if (!k.form) k.form = VDB_SQL;
    if (!k.outer) k.outer = k.form == VDB_SQL ? VDB_TABLE : VDB_STREAM;
    if (!k.inner) k.inner = VDB_BOTH;
    memcpy(k.id, t->id, 16);
    if (!rc) vb_pack(&k, out);
    free(o.p);
    return rc;
}
static int vd_foreign_ok(VTx *x, VrDb *b, VrTab *t, const VRules *r, const VuSchema *mine, char *err, size_t errlen) {
    int rc = VU_OK;
    for (uint32_t k = 0; k < r->nfk && !rc; k++) {
        VrTab *u = vr_find_no(b, r->fk[k].table);
        if (!u || u->parent != VR_NONE) return vu_fail(err, errlen, VU_E_NOTFOUND, "foreign key: there is no table number %u in this database", r->fk[k].table);
        VuSchema other;
        if (!mine->n) return vu_fail(err, errlen, VU_E_ARG, "a foreign key needs a table whose columns are known");
        if ((rc = u == t ? VU_OK : vt_fields(x->file, x->r, b, u, &other, err, errlen))) return rc;
        const VuSchema *o = u == t ? mine : &other;
        for (uint32_t q = 0; q < r->fk[k].col.n && !rc; q++) {
            int64_t a = vu_schema_find(mine, r->fk[k].col.c[q], strlen(r->fk[k].col.c[q])), z = vu_schema_find(o, r->fk[k].to.c[q], strlen(r->fk[k].to.c[q]));
            if (z < 0) { rc = vu_fail(err, errlen, VU_E_SCHEMA, "foreign key: table '%s' has no column '%s'", u->name, r->fk[k].to.c[q]); break; }
            const VuField *f = &mine->f[a], *g = &o->f[z];
            char c1 = 0, c2 = 0; int w = 0;
            int n1 = vu_num_type(f->type, &c1, &w), n2 = vu_num_type(g->type, &c2, &w);
            if (!vu_same_type(f, g) && !(n1 && n2 && (c1 == 'f') == (c2 == 'f'))) rc = vu_fail(err, errlen, VU_E_SCHEMA, "foreign key: columns '%s' and '%s' must have one type", f->name, g->name);
        }
        if (u != t) vu_schema_free(&other);
    }
    return rc;
}
typedef struct { int keep; const char *label, *scope; int calc, ghost; uint32_t days; uint64_t *made; } VKeep;       /* keep: the old values stay as a version. calc: computed columns are filled already. ghost: see vd_run */
static int vd_run(VTx *x, const char *db, const char *table, const W5Op *ops, uint32_t n, VKeep v, VAhead *h, char *err, size_t errlen);

static int vdb_create_go(Vdb *d, const VdbTable *t, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (rg_need(d, d->use, NULL, RG_CREATE, err, errlen)) return VU_E_PERM;
    W5Lock l;
    int rc = t ? vr_name_ok(t->name, err, errlen) : vu_fail(err, errlen, VU_E_ARG, "which table?");
    if (!rc && strchr(t->name, '#')) rc = vu_fail(err, errlen, VU_E_ARG, "'#' in a name is for partitions");
    if (!rc) rc = vd_json_ok(t->storage, err, errlen);
    for (uint32_t k = 0; !rc && k < t->ncols; k++) if (t->cols[k].rows != t->cols[0].rows) rc = vu_fail(err, errlen, VU_E_ARG, "all columns must have the same number of rows");
    if (rc || (rc = vd_enter(d, VD_FOR(VCOL_MAY_CREATE), &l, err, errlen))) return rc;
    VTx *x = vt_tx; VrDb *b; VrTab *n;
    if (!(rc = vd_use(d, x->r, &b, err, errlen))) {
        int f = vr_find_tab(x->r, b, t->name, &n, err, errlen);
        if (f) rc = f < 0 ? f : vu_fail(err, errlen, VU_E_EXISTS, "there is a table '%s' already", t->name);
        else if (!(n = vr_new_tab(x->r, b, t->name))) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes");
    }
    if (!rc) {
        WJBuf j = {0}, blk = {0}, a = {0}, s = {0};
        VuSchema c;
        VRules *r; VPart p = {0};
        x->touched = 1;
        vt_schema_in(t->cols, t->ncols, &c);
        if (!t->ncols && vr_give_cols) { vu_schema_free(&c); rc = vu_schema_parse((const uint8_t *)vr_give_cols, strlen(vr_give_cols), &c, err, errlen); }
        vu_schema_json(&c, &s);
        vj_set_text((const uint8_t *)"{}", 2, "name", t->name, &j);
        if (c.n) { vj_set(j.p, j.n, "columns", (const char *)s.p, s.n, &a); free(j.p); j = a; memset(&a, 0, sizeof a); }
        if (t->storage) { vj_set(j.p, j.n, "storage", t->storage, strlen(t->storage), &a); free(j.p); j = a; }
        for (uint32_t k = 0; k < c.n && !rc; k++) for (uint32_t q = 0; q < k && !rc; q++) if (c.f[k].name_len == c.f[q].name_len && !memcmp(c.f[k].name, c.f[q].name, c.f[k].name_len)) rc = vu_fail(err, errlen, VU_E_ARG, "two columns are called '%s'", c.f[k].name);
        if (!rc) rc = vd_body(x->r, b, n, &t->block, 1, &blk, err, errlen);
        if (!rc) {
            vr_head_set(n, j.p, j.n, blk.p, blk.n);
            rc = n->name ? vt_rules(x->r, n, &r, err, errlen) : vu_fail(err, errlen, VU_E_ARG, "a name, a type or a setting that is no valid text");
        }
        if (!rc) rc = vt_fit(r, &c, err, errlen);
        if (!rc) rc = vd_foreign_ok(x, b, n, r, &c, err, errlen);
        if (!rc) rc = vp_of(n, &p, err, errlen);
        if (!rc) rc = vp_key_ok(r, &p, err, errlen);
        for (uint32_t k = 0; k < p.by.n && !rc; k++) { int64_t at = vu_schema_find(&c, p.by.c[k], strlen(p.by.c[k])); if (at < 0 || !vt_structured(c.f[at].type)) rc = vu_fail(err, errlen, VU_E_SCHEMA, "storage: '%s' is no column that can divide the rows", p.by.c[k]); }
        if (!rc && t->ncols && t->cols[0].rows) { W5Op op = {.op = W5OP_APPEND, .in = t->cols, .ncols = t->ncols}; char *dn = v9_strdup(b->name); rc = vd_run(x, dn, t->name, &op, 1, (VKeep){0}, NULL, err, errlen); free(dn); }
        vnames_free(&p.by); vu_schema_free(&c); free(j.p); free(blk.p); free(s.p);
    }
    return vd_leave(d, &l, rc, err, errlen);
}
int vdb_create(Vdb *d, const VdbTable *t, char *err, size_t errlen) {
    VLOG_ENTER(d, "Vdb");
    VlogHook c_ = vlog_in(-1, VCOL_SUB_DB, err, errlen);
    int rc_ = vdb_create_go(d, t, err, errlen);
    VLOG_DONE(c_, rc_, d ? d->file : NULL, 0);
    VLOG_LEAVE(d);
    return rc_;
}
static int vdb_alter_go(Vdb *d, const char *table, const VdbBlock *in, uint64_t if_version, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (rg_need(d, d->use, table, RG_ALTER, err, errlen)) return VU_E_PERM;
    if (!in) return vu_fail(err, errlen, VU_E_ARG, "which rules?");
    W5Lock l; VrDb *b; VrTab *t;
    int rc = vd_enter(d, VD_FOR(VCOL_MAY_UPDATE), &l, err, errlen);
    if (rc) return rc;
    VTx *x = vt_tx;
    if (!(rc = vd_tab(d, x->r, table, &b, &t, err, errlen)) && t->parent != VR_NONE) rc = vu_fail(err, errlen, VU_E_ARG, "the rules belong to the table, not to a partition of it");
    if (!rc) {
        VRules *r; VPart p = {0}; VuSchema c = {0};
        WJBuf blk = {0};
        uint64_t was = 0;
        if (!(rc = vt_rules(x->r, t, &r, err, errlen))) was = r->version;
        if (!rc && r->code == VU_E_UNSUPPORTED && !was) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s", r->why);
        if (!rc && if_version && if_version != was) rc = vu_fail(err, errlen, VU_E_CONFLICT, "the rules were changed: this is version %llu now", VU_U(was));
        if (!rc) rc = vt_fields(x->file, x->r, b, t, &c, err, errlen);
        if (!rc) rc = vd_body(x->r, b, t, in, was + 1, &blk, err, errlen);
        if (!rc) {
            WJBuf j = {0};
            wjb_put(&j, t->head + 8, box_g32(t->head));
            vr_head_set(t, j.p, j.n, blk.p, blk.n);
            free(j.p);
            vt_touch(x, b, t);
            rc = vt_rules(x->r, t, &r, err, errlen);
        }
        if (!rc) rc = vt_fit(r, &c, err, errlen);
        if (!rc) rc = vd_foreign_ok(x, b, t, r, &c, err, errlen);
        if (!rc) rc = vp_of(t, &p, err, errlen);
        if (!rc) rc = vp_key_ok(r, &p, err, errlen);
        if (!rc) rc = vt_all_ok(x, b, t, r, 0, err, errlen);
        for (uint32_t k = 0; k < b->nt && !rc; k++) {                /* every partition has a copy */
            VrTab *q = &b->t[k];
            if (q->parent != t->no || (rc = vr_head(x->r, q, err, errlen)) || (rc = vr_segs(x->r, q, err, errlen))) continue;
            WJBuf j = {0};
            memcpy(blk.p + 8, q->id, 16);
            wjb_put(&j, q->head + 8, box_g32(q->head));
            vr_head_set(q, j.p, j.n, blk.p, blk.n);
            free(j.p);
            vt_touch(x, b, q);
            if (!(rc = vt_rules(x->r, q, &r, err, errlen))) rc = vt_all_ok(x, b, q, r, 0, err, errlen);
        }
        vnames_free(&p.by); vu_schema_free(&c); free(blk.p);
    }
    return vd_leave(d, &l, rc, err, errlen);
}
int vdb_alter(Vdb *d, const char *table, const VdbBlock *in, uint64_t if_version, char *err, size_t errlen) {
    VLOG_ENTER(d, "Vdb");
    VlogHook c_ = vlog_in(-1, VCOL_SUB_DB, err, errlen);
    int rc_ = vdb_alter_go(d, table, in, if_version, err, errlen);
    VLOG_DONE(c_, rc_, d ? d->file : NULL, 0);
    VLOG_LEAVE(d);
    return rc_;
}
static int vdb_storage_go(Vdb *d, const char *table, const char *storage, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (rg_need(d, d->use, table, RG_ALTER, err, errlen)) return VU_E_PERM;
    W5Lock l; VrDb *b; VrTab *t;
    int rc = vd_json_ok(storage, err, errlen);
    if (rc || (rc = vd_enter(d, VD_FOR(VCOL_MAY_UPDATE), &l, err, errlen))) return rc;
    VTx *x = vt_tx;
    if (!(rc = vd_tab(d, x->r, table, &b, &t, err, errlen)) && t->parent != VR_NONE) rc = vu_fail(err, errlen, VU_E_ARG, "the storage belongs to the table (\"part\"), not to one partition");
    if (!rc) {
        VPart was = {0}, now = {0}; VRules *r; VuSchema c = {0};
        rc = vp_of(t, &was, err, errlen);
        if (!rc) rc = vt_fields(x->file, x->r, b, t, &c, err, errlen);
        if (!rc) { vr_head_member(t, "storage", storage, storage ? strlen(storage) : 0); vt_touch(x, b, t); rc = vp_of(t, &now, err, errlen); }
        int same = was.parted == now.parted && was.kind == now.kind && was.parts == now.parts && was.num == now.num && !strcmp(was.step, now.step) && was.by.n == now.by.n;
        for (uint32_t k = 0; k < now.by.n && same; k++) same = !strcmp(was.by.c[k], now.by.c[k]);
        if (!rc && !same && may_go(d->file, VCOL_MAY_PARTITION, err, errlen)) rc = VU_E_PERM;
        if (!rc && !same && (t->nseg || vt_has_parts(b, t))) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "how rows are divided can only change while the table is empty");
        for (uint32_t k = 0; k < now.by.n && !rc; k++) { int64_t at = vu_schema_find(&c, now.by.c[k], strlen(now.by.c[k])); if (at < 0 || !vt_structured(c.f[at].type)) rc = vu_fail(err, errlen, VU_E_SCHEMA, "storage: '%s' is no column that can divide the rows", now.by.c[k]); }
        if (!rc && !(rc = vt_rules(x->r, t, &r, err, errlen))) rc = vp_key_ok(r, &now, err, errlen);
        vnames_free(&was.by); vnames_free(&now.by); vu_schema_free(&c);
    }
    return vd_leave(d, &l, rc, err, errlen);
}
int vdb_storage(Vdb *d, const char *table, const char *storage, char *err, size_t errlen) {
    VLOG_ENTER(d, "Vdb");
    VlogHook c_ = vlog_in(-1, VCOL_SUB_DB, err, errlen);
    int rc_ = vdb_storage_go(d, table, storage, err, errlen);
    VLOG_DONE(c_, rc_, d ? d->file : NULL, 0);
    VLOG_LEAVE(d);
    return rc_;
}
static void vd_name(VTx *x, VrDb *b, VrTab *t, const char *to) { WJBuf j = {0}; vj_set_text(t->head + 8, box_g32(t->head), "name", to, &j); vr_head_set(t, j.p, j.n, NULL, 0); free(j.p); vt_touch(x, b, t); }
static int vdb_rename_go(Vdb *d, const char *table, const char *to, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (rg_need(d, d->use, table, RG_ALTER, err, errlen)) return VU_E_PERM;
    W5Lock l; VrDb *b; VrTab *t, *o;
    int rc = vr_name_ok(to, err, errlen);
    if (!rc && strchr(to, '#')) rc = vu_fail(err, errlen, VU_E_ARG, "'#' in a name is for partitions");
    if (rc || (rc = vd_enter(d, VD_FOR(VCOL_MAY_UPDATE), &l, err, errlen))) return rc;
    VTx *x = vt_tx;
    if (!(rc = vd_tab(d, x->r, table, &b, &t, err, errlen)) && t->parent != VR_NONE) rc = vu_fail(err, errlen, VU_E_ARG, "a partition cannot get another name");
    if (!rc && strcmp(table, to)) {
        int f = vr_find_tab(x->r, b, to, &o, err, errlen);
        if (f) rc = f < 0 ? f : vu_fail(err, errlen, VU_E_EXISTS, "there is a table '%s' already", to);
        for (uint32_t k = 0; k < b->nt && !rc; k++) if (b->t[k].parent == t->no && !(rc = vr_head(x->r, &b->t[k], err, errlen))) { char *n = vu_join(to, b->t[k].name + strlen(t->name)); vd_name(x, b, &b->t[k], n); free(n); }
        if (!rc) vd_name(x, b, t, to);
    }
    return vd_leave(d, &l, rc, err, errlen);
}
int vdb_rename(Vdb *d, const char *table, const char *to, char *err, size_t errlen) {
    VLOG_ENTER(d, "Vdb");
    VlogHook c_ = vlog_in(-1, VCOL_SUB_DB, err, errlen);
    int rc_ = vdb_rename_go(d, table, to, err, errlen);
    VLOG_DONE(c_, rc_, d ? d->file : NULL, 0);
    VLOG_LEAVE(d);
    return rc_;
}
static int vdb_drop_go(Vdb *d, const char *table, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (rg_need(d, d->use, table, RG_DROP, err, errlen)) return VU_E_PERM;
    W5Lock l; VrDb *b; VrTab *t;
    int rc = vd_enter(d, VD_FOR(VCOL_MAY_DELETE), &l, err, errlen);
    if (rc) return rc;
    VTx *x = vt_tx;
    if (!(rc = vd_tab(d, x->r, table, &b, &t, err, errlen))) {
        uint32_t no = t->no; int part = t->parent != VR_NONE;
        VRules *r;
        for (uint32_t k = 0; k < b->nt && !rc; k++) {
            if (b->t[k].no == no || b->t[k].parent == no || b->t[k].parent != VR_NONE || (rc = vt_rules(x->r, &b->t[k], &r, err, errlen))) continue;
            for (uint32_t f = 0; f < r->nfk && !rc && !part; f++) if (r->fk[f].table == no) rc = vu_fail(err, errlen, VU_E_ARG, "a foreign key of table '%s' points to it", b->t[k].name);
        }
        if (!rc && part && t->nseg && !(rc = vr_segs(x->r, t, err, errlen))) {      /* the rows of a partition may be pointed to */
            W5Many *s = vt_open_tab(x->file, x->r, b, t, err, errlen);
            rc = s ? vt_values_go(x, b, t, s, NULL, 0, NULL, 0, err, errlen) : -1;
            w5set_close(s);
        }
        for (uint32_t k = b->nt; k-- > 0 && !rc;) if (b->t[k].no == no || b->t[k].parent == no) if (!(rc = vr_segs(x->r, &b->t[k], err, errlen))) vr_drop_tab(x->r, b, &b->t[k]);
        x->touched = 1;
    }
    return vd_leave(d, &l, rc, err, errlen);
}
int vdb_drop(Vdb *d, const char *table, char *err, size_t errlen) {
    VLOG_ENTER(d, "Vdb");
    VlogHook c_ = vlog_in(-1, VCOL_SUB_DB, err, errlen);
    int rc_ = vdb_drop_go(d, table, err, errlen);
    VLOG_DONE(c_, rc_, d ? d->file : NULL, 0);
    VLOG_LEAVE(d);
    return rc_;
}
static void vd_member(const WJDoc *j, int64_t o, const char *key, WJBuf *out) { int64_t v = ov_get(j, o, key); if (v < 0) return; vu_s(out, ","); vu_q(out, key); vu_s(out, ":"); wj_dump(j, (uint64_t)v, 0, out); }
static int vdb_tables_go(Vdb *d, WJBuf *o, char *err, size_t errlen) {
    static const char *const outer[] = {"?", "table", "stream"}, *const inner[] = {"?", "structured", "unstructured", "both"};
    VD_BEGIN(d);
    if (rg_need(d, NULL, NULL, RG_ANY, err, errlen)) return VU_E_PERM;
    VrDb *b = NULL;
    int rfd = vt_readers(d->file), rc = VU_OK, first = 1;
    VReg *r = vd_look(d, err, errlen);
    if (!r) rc = vu_classify(0, err);
    if (!rc) rc = vd_use(d, r, &b, err, errlen);
    if (!rc) vu_s(o, "[");
    const int all = rg_sees_all(d);
    for (uint32_t k = 0; !rc && k < b->nt; k++) {
        VrTab *t = &b->t[k]; VRules *u;
        if (t->parent != VR_NONE) continue;
        if ((rc = vt_rules(r, t, &u, err, errlen))) break;
        if (!all && !rg_sees(d, b->name, t->name)) continue;
        uint64_t rows = 0, live = 0; uint32_t segs = 0, parts = 0; char id[33];
        for (uint32_t q = 0; q < b->nt && !rc; q++) if (vt_root(&b->t[q]) == t->no) { int64_t m = vd_shown(d, r, b, &b->t[q], err, errlen); if (m < 0) rc = (int)m; else rows += (uint64_t)m; live += b->t[q].live; segs += b->t[q].nseg; parts += b->t[q].parent == t->no; }
        if (rc) break;
        vd_hex(t->id, id);
        vu_s(o, first ? "{\"name\":" : ",{\"name\":"); first = 0; vu_q(o, t->name);
        vu_f(o, ",\"number\":%u,\"id\":\"%s\",\"rows\":%llu,\"bytes\":%llu,\"segments\":%u,\"partitions\":%u,\"generation\":%llu", t->no, id, VU_U(rows), VU_U(live), segs, parts, VU_U(t->gen));
        vu_f(o, ",\"form\":\"%s\",\"outer\":\"%s\",\"inner\":\"%s\",\"flags\":%u,\"version\":%llu", u->form == VDB_NOSQL ? "nosql" : "sql", outer[u->outer <= 2 ? u->outer : 0], inner[u->inner <= 3 ? u->inner : 0], u->flags, VU_U(u->version));
        WJDoc j; int64_t x = vt_json(t, &j);
        vd_member(&j, x, "storage", o); vd_member(&j, x, "next", o);
        wj_free(&j);
        VuSchema c;
        const VSnap *was = vt_snap;
        if (d->in) vt_snap = &d->snap;
        rc = vt_fields(d->file, r, b, t, &c, err, errlen);
        vt_snap = was;
        if (rc) break;
        vu_s(o, ",\"columns\":"); vu_schema_json(&c, o);
        vu_schema_free(&c);
        vu_s(o, ",\"rules\":");
        if (u->root >= 0) wj_dump(&u->d, (uint64_t)u->root, 0, o); else vu_s(o, "null");
        if (u->code) { vu_s(o, ",\"read_only\":"); vu_q(o, u->why); }
        vu_s(o, "}");
    }
    if (!rc) vu_s(o, "]");
    vr_free(r);
    if (rfd >= 0) v9_close_fd(rfd);
    return rc;
}
int vdb_tables(Vdb *d, WJBuf *o, char *err, size_t errlen) {
    uint64_t at = o ? o->n : 0;
    for (int k = 0;; k++) {                                           /* the file was replaced meanwhile, and no transaction is open: again with the new one */
        if (o) o->n = at;
        int rc = vdb_tables_go(d, o, err, errlen);
        if (rc != VU_E_CONFLICT || d->in || k == 20) return rc;
    }
}
int vdb_block(Vdb *d, const char *table, VdbBlock *out, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (rg_need(d, NULL, NULL, RG_ANY, err, errlen)) return VU_E_PERM;
    if (!out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    memset(out, 0, sizeof *out);
    if (rg_shown(d, table, err, errlen)) return VU_E_NOTFOUND;
    VrDb *b = NULL; VrTab *t = NULL;
    VReg *r = vd_look(d, err, errlen);
    int rc = r ? vd_tab(d, r, table, &b, &t, err, errlen) : vu_classify(0, err);
    if (!rc) rc = vb_unpack(t->head + 8 + box_g32(t->head), box_g32(t->head + 4), out, err, errlen);
    vr_free(r);
    return rc;
}
static int64_t vdb_rows_go(Vdb *d, const char *table, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (rg_need(d, d->use, table, RG_SELECT, err, errlen)) return VU_E_PERM;
    VrDb *b = NULL; VrTab *t = NULL;
    int rfd = vt_readers(d->file);
    VReg *r = vd_look(d, err, errlen);
    int64_t n = r ? vd_tab(d, r, table, &b, &t, err, errlen) : vu_classify(0, err);
    if (!n) {
        uint32_t no = t->no;
        for (uint32_t k = 0; k < b->nt && n >= 0; k++) if (b->t[k].no == no || b->t[k].parent == no) { int64_t m = vd_shown(d, r, b, &b->t[k], err, errlen); n = m < 0 ? m : n + m; }
    }
    vr_free(r);
    if (rfd >= 0) v9_close_fd(rfd);
    return n;
}
int64_t vdb_rows(Vdb *d, const char *table, char *err, size_t errlen) {
    for (int k = 0;; k++) {                                           /* the file was replaced meanwhile, and no transaction is open: again with the new one */
        int64_t rc = vdb_rows_go(d, table, err, errlen);
        if (rc != VU_E_CONFLICT || d->in || k == 20) return rc;
    }
}

/* a table as a plain file: its images word for word. whole: a file that stays, with a uid; else one that is only on its way */
static int vd_plain(const VReg *r, VrTab *t, const char *dst, int whole, char *err, size_t errlen) {
    int rc = vr_segs(r, t, err, errlen);
    if (rc) return rc;
    if (!t->nseg) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "table '%s' has no rows: a plain file needs one", t->name);
    Files f = {0};
    uint64_t first = 0;
    uint32_t base = 0;
    while (base < t->nseg && (t->seg[base].flags || t->seg[base].group || t->seg[base].row_start)) base++;
    if (base == t->nseg) return VR_BAD("table '%s' has no first segment", t->name);
    for (uint32_t k = 0; k < t->nseg && !rc; k++) {
        const W5Seg *s = &t->seg[k];
        const char *to = k == base ? dst : files_new(&f, dst, "piece", s->flags, s->group, s->row_start, s->nrows);
        uint64_t pos = 0, off, now = 0; uint32_t crc;
        int fd = to ? v9_open(to, (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0644) : -1;
        const int moved = fd < 0 ? -1 : whole && k == base ? image_move(s->reserved ? r->walfd : r->fd, s->off, s->len, fd, 0, &hdr_whole, &now, &crc) : 1;      /* 1: an older form, which stays as it is */
        if (k == base) first = moved ? s->len : now;
        if (moved < 0 || (moved && vt_copy(s->reserved ? r->walfd : r->fd, s->off, s->len, fd, &pos, &off)) || (k == base && (hdr_fit(fd) || v9_fsync(fd)))) rc = VU_SYS(dst);      /* in the database nobody looks at the size in its prefix; a file of its own needs the right one */
        if (fd >= 0) v9_close_fd(fd);
    }
    if (!rc && f.n && w5box_append_fl(dst, (const char *const *)f.p, f.first, f.rows, f.groups, f.flags, f.n, t->ngroups, t->rows, first, NULL, err, errlen)) rc = vu_classify(0, err);
    files_free(&f);
    return rc;
}
static int vdb_to_plain_go(Vdb *d, const char *table, const char *path, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (may_go(d->file, VCOL_MAY_READ, err, errlen) || rg_need(d, d->use, table, RG_SELECT, err, errlen)) return VU_E_PERM;
    if (!path || vt_is(path)) return vu_fail(err, errlen, VU_E_ARG, "into which file?");
    VrDb *b; VrTab *t;
    VuStage g;
    int rfd = vt_readers(d->file);
    VReg *r = vd_look(d, err, errlen);
    int rc = r ? vd_tab(d, r, table, &b, &t, err, errlen) : vu_classify(0, err);
    if (!rc && vt_has_parts(b, t)) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "table '%s' is partitioned: write its partitions out one by one", table);
    if (!rc && !(rc = vu_stage_open(path, &g, err, errlen))) {
        rc = vd_plain(r, t, g.tmp, 1, err, errlen);
        if (rc) vu_stage_abort(&g); else rc = vu_stage_commit(&g, VU_CREATE, NULL, err, errlen);
    }
    vr_free(r);
    if (rfd >= 0) v9_close_fd(rfd);
    return rc;
}
int vdb_to_plain(Vdb *d, const char *table, const char *path, char *err, size_t errlen) {
    VLOG_ENTER(d, "Vdb");
    VlogHook c_ = vlog_in(VCOL_OP_EXPORT, VCOL_SUB_EXPORT, err, errlen);
    int rc_ = vdb_to_plain_go(d, table, path, err, errlen);
    VLOG_DONE(c_, rc_, d ? d->file : NULL, 0);
    VLOG_LEAVE(d);
    return rc_;
}
typedef struct { W5Op *op; W5Keep keep; } VLoad;                       /* db/ahead.c: operations with the values that lie in files */
static void vo_done(VLoad *l);
static int vo_load(const VChg *c, const W5Op *ops, VLoad *l, char *err, size_t errlen);
static int va_fits(const VAhead *h, const VrTab *t);
#define VD_LOAD 1                                                     /* vd_run: the values are needed after all, and nothing was done yet */
static _Thread_local int vt_as_begun;                                 /* 1: vdb_table gives a table as the transaction found it, whatever it has changed since. For fs/content.c: a partition of an old blob gets no rows */
W5Many *vdb_table(Vdb *d, const char *table, char *err, size_t errlen) {
    VU_ERR;
    vt_code = 0;
    if (!d || !table) { vu_fail(err, errlen, VU_E_ARG, "which table?"); return NULL; }
    if (may_go(d->file, VCOL_MAY_READ, err, errlen) || rg_need(d, d->use, table, RG_SELECT, err, errlen)) return NULL;
    VrDb *b; VrTab *t;
    W5Many *s = NULL;
    int rfd = vt_readers(d->file);
    const VSnap *was = vt_snap;
    if (d->in) vt_snap = &d->snap;
    VReg *r = vr_load(d->file, 0, err, errlen);
    int rc = r ? vd_tab(d, r, table, &b, &t, err, errlen) : -1;
    if (!rc && t->parent == VR_NONE && vt_parted(t)) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "table '%s' is partitioned: vdb_parts names its partitions, each can be read", table);
    int mine = 0;
    for (uint32_t k = 0; !rc && !vt_as_begun && k < d->nchg; k++) {
        if (strcmp(d->chg[k].db, d->use)) continue;
        mine |= !strcmp(d->chg[k].table, table);
        size_t n = strlen(d->chg[k].table);
        if (t->parent != VR_NONE && !strncmp(table, d->chg[k].table, n) && table[n] == '#') rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "this transaction has put rows into the partitioned table: its partitions can be read again after the commit");
    }
    if (!rc && !mine && t->nseg) { char *a = vdb_address(d->file, d->use, table); s = w5set_open(a, 2, err, errlen); free(a); }
    if (!rc && mine) {                                               /* the state at the begin, with the changes of this transaction, as a file of its own */
        VMine *m = NULL;
        for (uint32_t k = 0; k < d->nmine; k++) if (!strcmp(d->mine[k].db, d->use) && !strcmp(d->mine[k].table, table)) m = &d->mine[k];
        char *tmp = m ? m->tmp : tmp_name(d->file, "read");          /* made once, later only what is new is added: whoever still reads it keeps what he opened */
        int there = m ? m->there : t->nseg != 0;
        if (!tmp) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes");
        else {
            if (!m) {
                d->tmp = (char **)conv_xrealloc(d->tmp, ((size_t)d->ntmp + 1) * sizeof *d->tmp);
                d->tmp[d->ntmp++] = tmp;
                if (there) rc = vd_plain(r, t, tmp, 0, err, errlen);
                d->mine = (VMine *)conv_xrealloc(d->mine, ((size_t)d->nmine + 1) * sizeof *d->mine);
                m = &d->mine[d->nmine++];
                *m = (VMine){v9_strdup(d->use), v9_strdup(table), tmp, 0, there};
            }
            segs_join = 1;
            W5Write w; w5_write_defaults(&w); w.purge = W5_PURGE_LATER;      /* a file of this transaction alone, it goes with it */
            for (uint32_t k = m->at; !rc && k < d->nchg; k++) {
                const VChg *c = &d->chg[k]; VLoad ld = {0};
                if (strcmp(c->db, d->use) || strcmp(c->table, table)) continue;
                if (c->gone) rc = vo_load(c, c->op, &ld, err, errlen);
                for (uint32_t q = 0; q < c->n && !rc; q++) {
                    const W5Op *o = c->gone ? &ld.op[q] : &c->op[q];
                    if (there) { w5_emptied = 1; rc = w5_apply(tmp, o, c->n - q, &w, err, errlen); if (!rc && w5_emptied == 2) { there = 0; if (v9_unlink(tmp)) rc = VU_SYS(tmp); } w5_emptied = 0; break; }      /* the rest in one step */
                    if (o->op != W5OP_APPEND && o->op != W5OP_UPSERT) { if (o->nrows) rc = vu_fail(err, errlen, VU_E_ARG, "the table has no rows to change"); continue; }
                    if (o->in[0].rows) { rc = w5_write(tmp, o->in, o->ncols, &w, err, errlen); there = !rc; }
                }
                vo_done(&ld);
            }
            segs_join = 0;
            m->at = d->nchg; m->there = there;
            if (!rc && there) s = w5set_open(tmp, 2, err, errlen);
            if (rc) vd_mine_drop(d, (uint32_t)(m - d->mine));        /* half done: the next one begins again */
        }
    }
    vt_snap = was;
    vr_free(r);
    if (rfd >= 0) v9_close_fd(rfd);
    return s;
}
static int vdb_parts_go(Vdb *d, const char *table, WJBuf *o, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (rg_need(d, NULL, NULL, RG_ANY, err, errlen)) return VU_E_PERM;
    if (rg_shown(d, table, err, errlen)) return VU_E_NOTFOUND;
    VrDb *b; VrTab *t;
    int rfd = vt_readers(d->file);
    VReg *r = vd_look(d, err, errlen);
    int rc = r ? vd_tab(d, r, table, &b, &t, err, errlen) : vu_classify(0, err), first = 1;
    if (!rc) vu_s(o, "[");
    for (uint32_t k = 0; !rc && k < b->nt; k++) {
        VrTab *q = &b->t[k];
        if (q->parent != t->no || (rc = vr_head(r, q, err, errlen))) continue;
        int64_t shown = vd_shown(d, r, b, q, err, errlen);
        if (shown < 0) { rc = (int)shown; break; }
        WJDoc j; int64_t x = vt_json(q, &j), z = ov_get(&j, x, "bounds");
        vu_s(o, first ? "{\"name\":" : ",{\"name\":"); first = 0; vu_q(o, q->name); vu_f(o, ",\"rows\":%lld", (long long)shown);
        vd_member(&j, z, "low", o); vd_member(&j, z, "high", o);
        vu_s(o, "}");
        wj_free(&j);
    }
    if (!rc) vu_s(o, "]");
    vr_free(r);
    if (rfd >= 0) v9_close_fd(rfd);
    return rc;
}
int vdb_parts(Vdb *d, const char *table, WJBuf *o, char *err, size_t errlen) {
    uint64_t at = o ? o->n : 0;
    for (int k = 0;; k++) {                                           /* the file was replaced meanwhile, and no transaction is open: again with the new one */
        if (o) o->n = at;
        int rc = vdb_parts_go(d, table, o, err, errlen);
        if (rc != VU_E_CONFLICT || d->in || k == 20) return rc;
    }
}
int64_t vdb_verify(Vdb *d, const char *table, WJBuf *rep, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (rg_need(d, d->use, table, RG_SELECT, err, errlen)) return VU_E_PERM;
    int rfd = vt_readers(d->file), rc = VU_OK;
    VReg *r = vr_load(d->file, 0, err, errlen);
    VSay y = {.json = rep};
    if (!r) rc = vu_classify(0, err);
    if (!rc && rep) vu_s(rep, "[");
    WJBuf own = {0};
    if (!rep) y.json = &own;
    if (!rc && table) { VrDb *b; VrTab *t; rc = vd_tab(d, r, table, &b, &t, err, errlen); }
    for (uint32_t k = 0; !rc && k < r->ndb; k++) {
        VrDb *b = &r->db[k];
        if ((rc = vr_db_in(r, b, err, errlen)) || (table && strcmp(b->name, d->use))) continue;
        for (uint32_t q = 0; !rc && q < b->nt; q++) {
            VrTab *t = &b->t[q]; VRules *u;
            if ((rc = vt_rules(r, t, &u, err, errlen)) || !t->nseg) continue;
            if (table) { VrTab *up = vr_find_no(b, vt_root(t)); if (strcmp(t->name, table) && (!up || (rc = vr_head(r, up, err, errlen)) || strcmp(up->name, table))) continue; }
            y.db = b->name; y.table = t->name;
            if (u->code) { rc = vt_say(&y, -1, "rules", u->why, err, errlen); continue; }
            W5Many *s = vt_open_tab(d->file, r, b, t, err, errlen);
            if (!s) { rc = vu_classify(0, err); break; }
            rc = vt_all_rows(NULL, d->file, r, b, t, u, s, &y, err, errlen);
            w5set_close(s);
        }
    }
    if (!rc && rep) vu_s(rep, "]");
    free(own.p);
    vr_free(r);
    if (rfd >= 0) v9_close_fd(rfd);
    vt_code = 0;
    return rc ? rc : y.bad;
}

/* ---- changes */

/* files of pictures, films and sounds: the code of the type, or 0 */
static int so_media(const char *type) { return !strcmp(type, "image") ? 0xE1 : !strcmp(type, "video") ? 0xE2 : !strcmp(type, "audio") ? 0xE3 : !strcmp(type, "vcol") ? W5T_VCOL : 0; }
/* types whose values commands give as JSON, beside those of form_is */
static int so_nested(const char *type) { return !strcmp(type, "tree") || !strcmp(type, "graph") || !strcmp(type, "machine") || !strcmp(type, "matrix") || !strcmp(type, "tensor"); }
static void so_empty(const VuField *f, W5In *o, W5Keep *keep) {      /* a column without rows */
    WJBuf none = {0}; char e[300]; memset(o, 0, sizeof *o);
    if (!so_media(f->type)) { (void)form_done(&none, f, 0, NULL, o, keep, e, sizeof e); return; }
    o->name = (const uint8_t *)kdup(keep, f->name, f->name_len); o->name_len = f->name_len; o->kind = W5I_FILES; o->arr.code = so_media(f->type); o->bytes = (const uint8_t *)""; o->ends = (const uint64_t *)kalloc(keep, 8);
}
/* a column of rows that all have one value; node -1: none */
static int vd_fill(const VuField *f, const WJDoc *d, int64_t node, uint64_t rows, W5In *o, W5Keep *keep, char *err, size_t errlen) {
    if (node >= 0 && d->node[node].t == WJ_NULL && strcmp(f->type, "json")) node = -1;
    if (form_is(f->type)) {
        int64_t *x = (int64_t *)edit_xmalloc((size_t)rows * 8 + 8);
        uint8_t *bad = (uint8_t *)edit_xcalloc((size_t)rows + 1);
        for (uint64_t r = 0; r < rows; r++) x[r] = node;
        FormRows w = {.d = d, .node = x, .n = rows, .bad = bad, .k = keep, .err = err, .errlen = errlen};
        const int no = form_rows(&w, f, o), misfit = !no && rows && bad[0];
        free(x); free(bad);
        return no ? VU_E_DATA : misfit ? VT_NO(VU_E_DATA, "the default of column '%s' does not fit its type %s", f->name, f->type) : VU_OK;
    }
    if (so_media(f->type) && node < 0) {
        so_empty(f, o, keep); o->rows = rows; o->ends = (const uint64_t *)edit_kept(keep, edit_xcalloc((size_t)rows * 8 + 8)); o->valid = (const uint8_t *)edit_kept(keep, edit_xcalloc((size_t)rows + 1));
        return VU_OK;
    }
    if (so_nested(f->type) || !strcmp(f->type, "vector")) {
        WJBuf all = {0}, one = {0};
        if (node >= 0) { if (d->node[node].t == WJ_STR) wjb_put(&one, d->text + d->node[node].v.s.a, d->node[node].v.s.b); else wj_dump(d, (uint64_t)node, 0, &one); }
        for (uint64_t r = 0; r < rows; r++) form_add(&all, f, one.p, one.n, 1);
        free(one.p);
        return form_done(&all, f, rows, NULL, o, keep, err, errlen) ? VU_E_DATA : VU_OK;
    }
    WJBuf t = {0};
    const uint8_t *p = NULL; uint64_t n = 0;
    if (node >= 0) {
        if (d->node[node].t == WJ_STR && strcmp(f->type, "json")) { p = d->text + d->node[node].v.s.a; n = d->node[node].v.s.b; }
        else { wj_dump(d, (uint64_t)node, 0, &t); p = t.p; n = t.n; }
    }
    int rc = VU_OK;
    if (vu_width(f) >= 0) {
        VuBuild b = {0};
        for (uint64_t r = 0; r < rows && !rc; r++) { if (node < 0) vu_build_null(&b, f); else if (vu_build_put(&b, f, p, n)) rc = VT_NO(VU_E_DATA, "the default of column '%s' does not fit its type %s", f->name, f->type); }
        if (rc) vu_build_free(&b); else vu_build_done(&b, f, o, keep);
    } else if (!strcmp(f->type, "nominal") || !strcmp(f->type, "ordinal")) {
        memset(o, 0, sizeof *o);
        uint64_t *end = (uint64_t *)kalloc(keep, 8);
        *end = n;
        o->kind = W5I_LABELS; o->name = (const uint8_t *)kdup(keep, f->name, f->name_len); o->name_len = f->name_len; o->rows = rows; o->ordered = f->type[0] == 'o';
        o->codes = (const uint32_t *)edit_kept(keep, edit_xcalloc((size_t)rows * 4 + 4)); o->nlevels = 1; o->lends = end; o->lbytes = (const uint8_t *)kdup(keep, p ? (const void *)p : "", (size_t)n);
        if (node < 0) o->valid = (const uint8_t *)edit_kept(keep, edit_xcalloc((size_t)rows + 1));
    } else rc = VT_NO(VU_E_SCHEMA, "column '%s' of type %s has to be given", f->name, f->type);
    free(t.p);
    return rc;
}
/* new rows with all columns of the table, in its order */
static int vd_full(const VRules *r, const VuSchema *c, const W5Op *o, W5In **out, W5Keep *keep, char *err, size_t errlen) {
    for (uint32_t k = 0; k < o->ncols; k++) {
        if (o->in[k].rows != o->in[0].rows) return VT_NO(VU_E_ARG, "all columns must have the same number of rows");
        if (vu_schema_find(c, (const char *)o->in[k].name, o->in[k].name_len) < 0) return VT_NO(VU_E_SCHEMA, "the table has no column '%.*s'", (int)o->in[k].name_len, o->in[k].name);
    }
    W5In *in = (W5In *)kalloc(keep, ((size_t)c->n + 1) * sizeof *in);
    for (uint32_t k = 0; k < c->n; k++) {
        const VuField *f = &c->f[k];
        int at = is_named(o->in, o->ncols, (const uint8_t *)f->name, f->name_len);
        if (at >= 0) { in[k] = o->in[at]; continue; }
        int64_t node = -1;
        for (uint32_t q = 0; q < r->ncol; q++) if (!strcmp(r->col[q].name, f->name)) node = r->col[q].deflt;
        int rc = vd_fill(f, &r->d, node, o->in[0].rows, &in[k], keep, err, errlen);
        if (rc) return rc;
    }
    *out = in;
    return r->calc ? qz_fill(r, c, in, keep, err, errlen) : VU_OK;
}

/* an update of columns that others are computed from: these come with it. s: the table as the numbers of the rows mean it */
static int vd_calc_set(W5Many *s, const VRules *r, const VuSchema *c, W5Op *o, W5Keep *keep, char *err, size_t errlen) {
    int rc = VU_OK; uint32_t more = 0, nh = 0; uint8_t *hit = (uint8_t *)edit_xcalloc((size_t)r->ncol + 1);
    for (uint32_t k = 0; k < r->ncol && !rc; k++) {
        const VrCol *x = &r->col[k];
        if (!x->calc) continue;
        if (is_named(o->in, o->ncols, (const uint8_t *)x->name, (uint32_t)strlen(x->name)) >= 0) rc = VT_NO(VU_E_ARG, "column '%s' is computed: it cannot be set", x->name);
        for (uint32_t q = 0; q < x->from.n && !hit[k]; q++) hit[k] = is_named(o->in, o->ncols, (const uint8_t *)x->from.c[q], (uint32_t)strlen(x->from.c[q])) >= 0;
        nh += hit[k];
    }
    if (!rc && nh && o->nrows) {
        VNames need = {0};
        for (uint32_t k = 0; k < r->ncol; k++) if (hit[k]) for (uint32_t q = 0; q < r->col[k].from.n; q++) vn_add(&need, r->col[k].from.c[q]);
        W5In *in = (W5In *)kalloc(keep, ((size_t)o->ncols + nh + 1) * sizeof *in), *full = (W5In *)edit_xcalloc(((size_t)c->n + 1) * sizeof *full);
        memcpy(in, o->in, o->ncols * sizeof *in);
        uint32_t *at = vt_cols(s, &need, err, errlen); VRows v; int have = 0;
        if (!at) rc = VU_E_SCHEMA;
        else if (vt_rows_get(s, at, need.n, o->rows, 0, o->nrows, &v, err, errlen)) rc = vu_classify(0, err);
        else have = 1;
        if (!rc) {
            for (uint32_t q = 0; q < need.n; q++) full[vu_schema_find(c, need.c[q], strlen(need.c[q]))] = v.in[q];
            for (uint32_t q = 0; q < o->ncols; q++) { const int64_t z = vu_schema_find(c, (const char *)o->in[q].name, o->in[q].name_len); if (z >= 0) full[z] = o->in[q]; }
            rc = qz_fill(r, c, full, keep, err, errlen);
            for (uint32_t k = 0; k < r->ncol && !rc; k++) if (hit[k]) in[o->ncols + more++] = full[vu_schema_find(c, r->col[k].name, strlen(r->col[k].name))];
            if (!rc) { o->in = in; o->ncols += more; }
        }
        if (have) vt_rows_free(&v);
        free(at); free(full); vnames_free(&need);
    }
    free(hit);
    return rc;
}
/* the partition of one row: its name behind '#', and where it begins and ends */
static int vp_key(const VPart *p, const W5In *const *c, uint64_t row, WJBuf *name, WJBuf *bounds, char *err, size_t errlen) {
    name->n = bounds->n = 0;
    if (p->kind == 3) {
        WJBuf b = {0}; uint8_t h[8] = {0};
        int got = vk_of(c, p->by.n, row, &b);
        if (got > 0) w5_blake2b(h, 8, NULL, 0, b.p, b.n);
        free(b.p);
        if (got < 0) return VT_NO(VU_E_UNSUPPORTED, "a column of this type cannot divide rows");
        vu_f(name, "%u", (unsigned)(box_g64(h) % (uint64_t)p->parts)); vu_s(bounds, "{}");
        return VU_OK;
    }
    if (p->kind == 2) {
        vu_s(bounds, "{\"low\":[");
        for (uint32_t k = 0; k < p->by.n; k++) {
            WJBuf t = {0}; const uint8_t *q; uint64_t n;
            if (k) { vu_s(name, "/"); vu_s(bounds, ","); }
            if (vu_null(c[k], row)) { vu_s(name, "%00"); vu_s(bounds, "null"); continue; }      /* no value gives this text */
            if (vu_cell_text(c[k], row, &t, &q, &n)) { free(t.p); return VT_NO(VU_E_UNSUPPORTED, "a column of this type cannot divide rows"); }
            for (uint64_t z = 0; z < n; z++) { if (q[z] < 32 || q[z] == 127 || q[z] == '%' || q[z] == '/' || q[z] == '#') vu_f(name, "%%%02X", q[z]); else wjb_put(name, q + z, 1); }
            wj_quote(q, n, 0, bounds);
            free(t.p);
        }
        vu_s(bounds, "]}");
        if (name->n > 400) { uint8_t h[16]; char x[33]; w5_blake2b(h, 16, NULL, 0, name->p, name->n); vd_hex(h, x); name->n = 0; vu_s(name, x); }
        return VU_OK;
    }
    if (vu_null(c[0], row)) { vu_s(name, "null"); vu_s(bounds, "{\"low\":null,\"high\":null}"); return VU_OK; }
    WJBuf t = {0}; VCell v;
    if (vc_cell(c[0], row, &t, &v)) { free(t.p); return VT_NO(VU_E_UNSUPPORTED, "a column of this type cannot divide rows"); }
    free(t.p);
    if (p->num > 0) {
        __int128 z; int sc;
        double x = v.t == VC_FLOAT ? v.f : 0;
        if (v.t != VC_FLOAT) { if (vc_exact(&v, &z, &sc)) return VT_NO(VU_E_SCHEMA, "a step that is a number needs a column of numbers"); x = (double)z / pow(10, sc); }
        if (!isfinite(x)) { vu_s(name, isnan(x) ? "nan" : x < 0 ? "-inf" : "inf"); vu_s(bounds, "{\"low\":null,\"high\":null}"); return VU_OK; }
        double lo = floor(x / p->num) * p->num;
        if (v.t == VC_INT && p->num == floor(p->num) && p->num < 9e18) {      /* whole numbers exactly */
            int64_t s = (int64_t)p->num, q = v.i / s - (v.i % s < 0);
            __int128 l = (__int128)q * s;
            if (l < INT64_MIN) l = INT64_MIN;
            vu_f(name, "%lld", (long long)l);
            if (l + s > INT64_MAX) vu_f(bounds, "{\"low\":%lld,\"high\":null}", (long long)l); else vu_f(bounds, "{\"low\":%lld,\"high\":%lld}", (long long)l, (long long)(l + s));
            return VU_OK;
        }
        vu_f(name, "%.17g", lo); vu_f(bounds, "{\"low\":%.17g,\"high\":%.17g}", lo, lo + p->num);
        return VU_OK;
    }
    if (v.t != VC_DATE) return VT_NO(VU_E_SCHEMA, "a step of time needs a column of dates");
    int unit = !strcmp(p->step, "1 year") ? 0 : !strcmp(p->step, "1 month") ? 1 : !strcmp(p->step, "1 day") ? 3 : 4, ok = 0;      /* Y M D h */
    static const int len[] = {4, 7, 0, 10, 13};
    WJBuf a = {0}, z = {0};
    w5_iso(v.i, v.sc, &a);
    uint64_t neg = a.n && (a.p[0] == '-' || a.p[0] == '+'), n = a.n;
    if (n > neg + (uint64_t)len[unit] && n >= 4 + neg) n = neg + (uint64_t)len[unit];
    int64_t lo = w5_parse_datetime(a.p, n, unit, &ok);
    wjb_put(name, a.p, n);
    vu_s(bounds, "{\"low\":"); wj_quote(a.p, n, 1, bounds);
    if (ok) { w5_iso(lo + 1, unit, &z); vu_s(bounds, ",\"high\":"); wj_quote(z.p, z.n, 1, bounds); }
    vu_s(bounds, "}");
    free(a.p); free(z.p);
    return VU_OK;
}
static int vp_child(VTx *x, VrDb *b, uint32_t up, const char *name, const WJBuf *bounds, char *err, size_t errlen) {      /* makes the partition when it is not there */
    VrTab *t;
    int f = vr_find_tab(x->r, b, name, &t, err, errlen);
    if (f) return f < 0 ? f : t->parent == up ? VU_OK : VT_NO(VU_E_EXISTS, "'%s' is the name of another table", name);
    int rc = vt_to_file(x, err, errlen);
    if (rc) return rc;
    if (!(t = vr_new_tab(x->r, b, name))) return VT_NO(VU_E_IO, "no random bytes");
    VrTab *u = vr_find_no(b, up);
    t->parent = up;
    WJBuf j = {0}, a = {0}, blk = {0};
    vj_set_text((const uint8_t *)"{}", 2, "name", name, &a);
    vj_set(a.p, a.n, "bounds", (const char *)bounds->p, bounds->n, &j);
    wjb_put(&blk, u->head + 8 + box_g32(u->head), box_g32(u->head + 4));
    memcpy(blk.p + 8, t->id, 16);
    vr_head_set(t, j.p, j.n, blk.p, blk.n);
    x->touched = 1;
    free(a.p); free(j.p); free(blk.p);
    return VU_OK;
}
/* rows for a partitioned table go to their partitions */
/* x NULL: ahead of the lock, for the partitions that g has already */
static int vd_route(VTx *x, const VReg *g, const char *file, VrDb *b, VrTab *t, const VPart *p, const char *db, const W5Op *o, const W5In *in, uint32_t n, char *err, size_t errlen) {
    const W5In *by[64];
    int rc = vt_in_cols(in, n, &p->by, by, err, errlen);
    uint64_t rows = in[0].rows;
    uint32_t up = t->no;
    char *table = v9_strdup(t->name);
    W5Map m; w5map_init(&m);
    WJBuf name = {0}, bounds = {0};
    uint32_t *part = (uint32_t *)edit_xmalloc((size_t)rows * 4 + 4);
    if (!rc && o->op == W5OP_UPSERT && !(p->by.n == 1 && o->key && !strcmp(p->by.c[0], o->key))) rc = VT_NO(VU_E_UNSUPPORTED, "an upsert into a partitioned table needs the column that divides it as its key");
    for (uint64_t r = 0; r < rows && !rc; r++) {
        int added = 0;
        if ((rc = vp_key(p, by, r, &name, &bounds, err, errlen))) break;
        part[r] = (uint32_t)w5map_put(&m, name.p, name.n, &added);
        if (!added) continue;
        wjb_put(&name, "", 1);
        char *a = vu_join(table, "#"), *full = vu_join(a, (const char *)name.p);
        rc = m.n > 65536 ? VT_NO(VU_E_LIMIT, "these rows would make more than 65536 partitions") : x ? vp_child(x, b, up, full, &bounds, err, errlen) : VU_OK;
        free(a); free(full);
    }
    uint64_t *at = (uint64_t *)edit_xcalloc(((size_t)m.n + 2) * 8), *pick = (uint64_t *)edit_xmalloc((size_t)rows * 8 + 8);
    for (uint64_t r = 0; r < rows && !rc; r++) at[part[r] + 1]++;
    for (uint64_t k = 0; k < m.n; k++) at[k + 1] += at[k];
    uint64_t *to = (uint64_t *)edit_xmalloc(((size_t)m.n + 1) * 8);
    memcpy(to, at, (size_t)m.n * 8);
    for (uint64_t r = 0; r < rows && !rc; r++) pick[to[part[r]]++] = r;
    char **names = (char **)edit_xcalloc(((size_t)m.n + 1) * sizeof *names);
    for (uint64_t r = 0; r < rows && !rc; r++) if (!names[part[r]]) {
        rc = vp_key(p, by, r, &name, &bounds, err, errlen);
        wjb_put(&name, "", 1);
        char *a = vu_join(table, "#");
        names[part[r]] = vu_join(a, (const char *)name.p);
        free(a);
    }
    for (uint64_t k = 0; k < m.n && !rc; k++) {
        W5Keep keep = {0};
        W5In *some = (W5In *)kalloc(&keep, ((size_t)n + 1) * sizeof *some);
        for (uint32_t c = 0; c < n && !rc; c++) rc = in_pick(&in[c], pick + at[k], at[k + 1] - at[k], &some[c], &keep, err, errlen);
        W5Op one = {.op = o->op, .in = some, .ncols = n, .key = o->key};
        VrTab *there;
        if (!x && !rc && vr_find_tab(g, b, names[k], &there, err, errlen) != 1) { w5b_keep_free(&keep); continue; }
        char *a = vdb_address(file, db, names[k]);
        W5Write w; w5_write_defaults(&w); if (x) w.purge = x->purge;
        vt_routing++;
        if (!rc) rc = x ? w5_apply(a, &one, 1, &w, err, errlen) : w5_apply_go(a, &one, 1, &w, err, errlen);
        vt_routing--;
        free(a);
        w5b_keep_free(&keep);
    }
    for (uint64_t k = 0; k < m.n; k++) free(names[k]);
    free(names); free(to); free(at); free(pick); free(part); free(name.p); free(bounds.p); free(table); w5map_free(&m);
    return rc;
}
/* the operations on one table, inside a change that is open */
#include "flow.c"
/* h: NULL, or what was made of them before the lock (ahead.c). v.ghost: the values are nowhere else; -> VD_LOAD when they are needed: then nothing was done yet */
static int vd_run(VTx *x, const char *db, const char *table, const W5Op *ops, uint32_t n, VKeep v, VAhead *h, char *err, size_t errlen) {
    VFlow log = {0};
    VrDb *b; VrTab *t; VRules *r; VPart p = {0}; VuSchema c = {0};
    char *a = vdb_address(x->file, db, table);
    W5Keep keep = {0};
    W5Op *own = (W5Op *)edit_xmalloc(((size_t)n + 1) * sizeof *own);
    W5Many *now = NULL; const int calc = vt_calc_ok; int use = 0;
    vt_calc_ok = 1;
    int rc = vr_need(x->r, db, table, &b, &t, err, errlen);
    if (!rc) rc = vt_may_write(x->r, a, t, &r, err, errlen);
    if (!rc) rc = vt_fields(x->file, x->r, b, t, &c, err, errlen);
    if (!rc && t->parent == VR_NONE) rc = vp_of(t, &p, err, errlen);
    if (!rc && t->parent != VR_NONE) {                               /* a partition by its own name: its rows must stay where they belong */
        VPart q = {0}; VrTab *u = vr_find_no(b, t->parent);
        if (!u || (rc = vr_head(x->r, u, err, errlen)) || (rc = vp_of(u, &q, err, errlen))) rc = rc ? rc : VR_BAD("a partition without its table");
        for (uint32_t k = 0; k < n && !rc; k++) {
            if (ops[k].op == W5OP_APPEND || ops[k].op == W5OP_UPSERT) rc = VT_NO(VU_E_ARG, "new rows go to table '%s', which finds the partition", u->name);
            for (uint32_t z = 0; ops[k].op == W5OP_UPDATE && z < q.by.n && !rc; z++) if (is_named(ops[k].in, ops[k].ncols, (const uint8_t *)q.by.c[z], (uint32_t)strlen(q.by.c[z])) >= 0) rc = VT_NO(VU_E_UNSUPPORTED, "column '%s' says in which partition a row is: delete the row and add it again", q.by.c[z]);
        }
        vnames_free(&q.by);
    }
    use = !rc && h && t->parent == VR_NONE && va_fits(h, t);
    if (!rc && v.ghost && (!use || p.parted || r->nfk || r->flow || h->made->next || h->made->first != (vt_there(a) <= 0))) { rc = VD_LOAD; use = 0; }
    if (use && h->op) { ops = h->op; n = h->n; }                     /* never more of them */
    if (use) { enc_checked = !p.parted && !strcmp(h->made->path, a); enc_made = h->made; h->made = NULL; enc_ghost = v.ghost; }
    for (uint32_t k = 0; k < n && !rc; k++) {
        own[k] = ops[k];
        if (v.ghost) break;
        if (use && h->op && !p.parted) continue;
        if (ops[k].op != W5OP_APPEND && ops[k].op != W5OP_UPSERT) {
            if (p.parted && ops[k].nrows) rc = VT_NO(VU_E_UNSUPPORTED, "table '%s' is partitioned: a row is named by its partition (vdb_parts) and its number there", table);
            if (!rc && r->calc && !v.calc && ops[k].op == W5OP_UPDATE && ops[k].nrows && c.n) {
                if (!now && !(now = vt_open_tab(x->file, x->r, b, t, err, errlen))) rc = vu_classify(0, err);
                else rc = vd_calc_set(now, r, &c, &own[k], &keep, err, errlen);
            }
            continue;
        }
        if (!ops[k].in || !ops[k].ncols) { rc = VT_NO(VU_E_ARG, "operation %u: no columns", k); break; }
        if (c.n && !(use && h->op)) { W5In *in; if (!(rc = vd_full(r, &c, &ops[k], &in, &keep, err, errlen))) { own[k].in = in; own[k].ncols = c.n; } }
        if (!rc && p.parted && own[k].in[0].rows) {
            rc = vd_route(x, x->r, x->file, b, t, &p, db, &own[k], own[k].in, own[k].ncols, err, errlen);
            if (!rc && (rc = vr_need(x->r, db, table, &b, &t, err, errlen)) == 0) rc = vt_rules(x->r, t, &r, err, errlen);      /* new partitions move the list of tables */
        }
    }
    if (!rc && p.parted && r->flow) rc = VT_NO(VU_E_UNSUPPORTED, "table '%s' is partitioned: its changes cannot be kept", table);
    if (!rc && p.parted && v.keep) rc = VT_NO(VU_E_UNSUPPORTED, "table '%s' is partitioned: versions belong to its partitions", table);
    if (!rc && !p.parted) rc = fl_look(&log, x, b, t, r, own, n, err, errlen);
    if (!rc && !p.parted) { W5Write w; w5_write_defaults(&w); w.versioned = v.keep; w.version_label = v.label; w.scope_name = v.scope; if (v.keep) { w.keep_days = v.days; w.version_made = v.made; } w.purge = x->purge; if (now) { w5set_close(now); now = NULL; } rc = w5_apply(a, own, n, &w, err, errlen); }
    if (rc && v.ghost && enc_ghost == 2) { rc = VD_LOAD; if (err && errlen) err[0] = 0; vt_code = 0; }      /* other columns than those of the table */
    if (use) { h->made = enc_made; enc_made = NULL; }
    enc_ghost = enc_checked = 0;
    if (!rc) rc = fl_put(&log, x, db, err, errlen); else fl_free(&log);
    if (now) w5set_close(now);
    vt_calc_ok = calc;
    vnames_free(&p.by); vu_schema_free(&c); free(own); free(a); w5b_keep_free(&keep);
    return rc;
}
static int vd_deep(const W5Op *ops, uint32_t n, VChg *c, char *err, size_t errlen) {      /* copies that last until the commit */
    c->op = (W5Op *)edit_xcalloc(((size_t)n + 1) * sizeof *c->op); c->n = n; c->adds = 1;
    for (uint32_t k = 0; k < n; k++) {
        W5Op *o = &c->op[k];
        *o = ops[k];
        c->adds &= o->op == W5OP_APPEND;
        if (o->nrows) { if (!o->rows) return vu_fail(err, errlen, VU_E_ARG, "operation %u: no row numbers", k); o->rows = (const uint64_t *)kdup(&c->keep, o->rows, (size_t)o->nrows * 8); }
        if (o->key) o->key = (const char *)kdup(&c->keep, o->key, strlen(o->key) + 1);
        if (o->op == W5OP_DELETE) continue;
        if (!o->in || !o->ncols) return vu_fail(err, errlen, VU_E_ARG, "operation %u: no columns", k);
        W5In *in = (W5In *)kalloc(&c->keep, ((size_t)o->ncols + 1) * sizeof *in);
        for (uint32_t q = 0; q < o->ncols; q++) {
            if (w5b_copy(&o->in[q], &in[q], &c->keep, err, errlen)) return vu_classify(0, err);      /* the tables inside of graphs, structs .. too */
        }
        o->in = in;
    }
    return VU_OK;
}
#include "sql/rows.c"
static int vg_sums(W5Many *s, const uint64_t *pos, uint64_t n, uint8_t *out, char *err, size_t errlen);
#include "ahead.c"
static int vdb_change_go(Vdb *d, const char *table, const W5Op *ops, uint32_t n, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (!table || (!ops && n)) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    if (!d->use) return vu_fail(err, errlen, VU_E_ARG, "which database? vdb_use names it");
    if (vt_is_keys(d->use, table)) d->seq++;
    if (d->o.read_only) return vd_only_read(d, err, errlen);
    if (!n) return VU_OK;
    if (!d->in || d->live) {
        W5Lock l; const double until = rl_until(d); VAhead h;
        vd_ahead_now(d, table, ops, n, (VKeep){.keep = d->keep}, &h);
        for (;;) {
            uint64_t many = 0; for (uint32_t k = 0; k < n; k++) many += ops[k].in && ops[k].ncols ? ops[k].in[0].rows : ops[k].nrows;
            vt_team = !d->in && !d->live && many <= TEAM_ROWS;
            int rc = vd_enter(d, 0, &l, err, errlen);
            vt_team = 0;
            if (rc) { va_free(&h); return rc; }
            if (!(rc = rl_check(d, vt_tx, d->use, table, ops, n, err, errlen))) rc = vd_run(vt_tx, d->use, table, ops, n, (VKeep){d->keep, d->label, d->scope, 0, 0, d->days, d->made}, &h, err, errlen);
            rc = vd_leave(d, &l, rc, err, errlen);
            if (rc != VU_E_BUSY || !rl_hit || d->in || rl_wait(d, until)) { va_free(&h); return rc; }      /* another transaction holds one of these rows: when it is through */
        }
    }
    VrDb *b; VrTab *t; VRules *r; VuSchema c; W5Many *now = NULL;
    int rc = vd_tab(d, d->was, table, &b, &t, err, errlen);
    if (rc) return rc;
    d->chg = (VChg *)conv_xrealloc(d->chg, ((size_t)d->nchg + 1) * sizeof *d->chg);
    VChg *g = &d->chg[d->nchg];
    memset(g, 0, sizeof *g);
    g->db = v9_strdup(d->use); g->table = v9_strdup(table);
    g->kept = d->keep; g->label = d->label ? v9_strdup(d->label) : NULL; g->scope = d->scope ? v9_strdup(d->scope) : NULL; g->days = d->days; g->made = d->made;
    if (!(rc = vd_deep(ops, n, g, err, errlen)) && !(rc = vt_rules(d->was, t, &r, err, errlen))) {
        const VSnap *was = vt_snap;
        vt_snap = &d->snap;
        rc = vt_fields(d->file, d->was, b, t, &c, err, errlen);
        vt_snap = was;
        for (uint32_t k = 0; k < n && !rc; k++) {                    /* filled now, so that the transaction sees its own rows whole */
            if (r->calc && g->op[k].op == W5OP_UPDATE && g->op[k].nrows && c.n) {
                if (!now && !(now = vdb_table(d, table, err, errlen))) rc = VU_E_OTHER; else rc = vd_calc_set(now, r, &c, &g->op[k], &g->keep, err, errlen);
                continue;
            }
            if ((g->op[k].op != W5OP_APPEND && g->op[k].op != W5OP_UPSERT) || !c.n) continue;
            W5In *in;
            if (!(rc = vd_full(r, &c, &g->op[k], &in, &g->keep, err, errlen))) { g->op[k].in = in; g->op[k].ncols = c.n; }
        }
        if (now) w5set_close(now);
        if (!rc || c.n) vu_schema_free(&c);
    }
    if (rc) vd_chg_free(g); else { d->weight += vo_held(g); d->nchg++; vd_pack(d); }
    vt_code = 0;
    return rc;
}
int vdb_change(Vdb *d, const char *table, const W5Op *ops, uint32_t n, char *err, size_t errlen) {
    VLOG_ENTER(d, "Vdb");
    VlogHook c_ = vlog_in(VCOL_OP_UPDATE, VCOL_SUB_DB, err, errlen);
    int rc_ = d && ops ? rg_need(d, d->use, table, rg_ops(ops, n), err, errlen) : VU_OK;
    if (!rc_) {
        if (d) d->sys++;                                             /* what a change has to look at is not asked for */
        rc_ = d ? tg_change(d, table, ops, n, err, errlen) : 1;      /* 1: no triggers */
        if (rc_ == 1) rc_ = vdb_change_go(d, table, ops, n, err, errlen);
        if (d) d->sys--;
    }
    if (d && !d->run && !d->frame) pg_let_go(d);
    c_.quiet = d && d->in;                                           /* it is not in the file yet: the commit is told */
    VLOG_DONE(c_, rc_, d ? d->file : NULL, 0);
    VLOG_LEAVE(d);
    return rc_;
}
void vdb_keep(Vdb *d, const W5Write *w) {
    if (!d) return;
    d->keep = w && (w->versioned || w->keep_days); d->label = w ? w->version_label : NULL; d->scope = w ? w->scope_name : NULL; d->days = w ? w->keep_days : 0; d->made = w ? w->version_made : NULL;
}
void vdb_keep_days(Vdb *d, uint32_t days, int keys) { if (d) { d->o.keep_days = days; d->keep_keys = days && keys; if (d->in && vt_tx && d->file && vt_tx->file && !strcmp(vt_tx->file, d->file)) { vt_tx->keep_days = days; vt_tx->keep_keys = d->keep_keys; } } }
int vdb_open_change(const Vdb *d) { return d && d->in; }
static void fl_unlink(Vdb *d, uint32_t k);                            /* code/files.c */
int vdb_begin(Vdb *d, int immediate, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (d->in && d->nest) { d->nest++; return VU_OK; }
    if (d->in && d->trial) return tr_begin(d, err, errlen);
    if (d->in) return vu_fail(err, errlen, VU_E_ARG, "a transaction is open already");
    if (immediate && d->o.read_only) return vd_only_read(d, err, errlen);
    if (immediate) {
        W5Lock l;
        vt_wait_ms = d->o.wait_ms; lock_stop = d->stop;
        int rc = vt_take_lock(d->file, &l, err, errlen);
        vt_wait_ms = 0; lock_stop = NULL;
        if (rc) return rc;
        d->mutex = l.mutex; d->now = 1;
    }
    d->was = vr_look(d->file, err, errlen);
    if (!d->was) { int rc = vu_classify(0, err); vd_end(d); return rc; }
    d->snap = (VSnap){d->file, d->was->ino, d->was->end, d->was->salt, d->was->wal_end, d->was->walfd + 1};
    d->in = 1;
    if (d->temp) { const int rc = vdb_begin(d->temp, 0, err, errlen); if (rc) { vd_end(d); return rc; } }
    for (uint32_t k = 0; k < d->nlink; k++) { char e[8]; Vdb *x = d->link[k].d; if (x->in) vdb_rollback(x, NULL, e, sizeof e); const int rc = vdb_begin(x, 0, err, errlen); if (rc && d->link[k].name[0] < ' ') { fl_unlink(d, k--); continue; } if (rc) { vd_end(d); return rc; } }      /* one that only a FROM named and that is gone now */
    return VU_OK;
}
static int64_t vd_save(const Vdb *d, const char *name) { for (uint32_t k = d->nsave; k-- > 0;) if (!strcmp(d->save[k].name, name)) return k; return -1; }
static int vd_lease(Vdb *d, int *fd, char *err, size_t errlen) {     /* taken with the writers' lock: whoever writes without it is through by then */
    int rc = vdb_begin(d, 1, err, errlen); char e[8];
    if (rc) return rc;
    char *lp = vu_join(d->file, ".lease"); *fd = v9_open(lp, (O_RDWR | O_CREAT | O_CLOEXEC) | O_BINARY, 0644);
    if (*fd < 0) rc = VU_SYS(lp);
    else if (VCOL_FLOCK(*fd, 1, "lease")) { v9_close_fd(*fd); *fd = -1; rc = vu_fail(err, errlen, VU_E_BUSY, "%s: another program holds the keys in this file", d->file); }
    free(lp); vdb_rollback(d, NULL, e, sizeof e);
    if (!rc) d->leased = 1;
    return rc;
}
static void vd_release(Vdb *d, int fd) { if (fd < 0) return; d->leased = 0; VCOL_FUNLOCK(fd); v9_close_fd(fd); }      /* the file stays: taking it away would be a race */
int vdb_savepoint(Vdb *d, const char *name, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (!d->in || !name) return vu_fail(err, errlen, VU_E_ARG, d->in ? "a savepoint needs a name" : "no transaction is open");
    d->save = (VSave *)conv_xrealloc(d->save, ((size_t)d->nsave + 1) * sizeof *d->save);
    d->save[d->nsave++] = (VSave){v9_strdup(name), d->nchg, d->nnotes, d->nlate, d->live ? d->live->at.end : 0};
    return d->temp ? vdb_savepoint(d->temp, name, err, errlen) : VU_OK;
}
int vdb_release(Vdb *d, const char *name, char *err, size_t errlen) {
    VD_BEGIN(d);
    int64_t k = d->in && name ? vd_save(d, name) : -1;
    if (k < 0) return vu_fail(err, errlen, VU_E_NOTFOUND, "no such savepoint");
    while (d->nsave > (uint32_t)k) free(d->save[--d->nsave].name);
    return d->temp ? vdb_release(d->temp, name, err, errlen) : VU_OK;
}
static void vd_links_end(Vdb *d) { char e[8]; for (uint32_t k = 0; k < d->nlink; k++) if (d->link[k].d->in) vdb_rollback(d->link[k].d, NULL, e, sizeof e); }
int vdb_rollback(Vdb *d, const char *to, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (!d->in) return vu_fail(err, errlen, VU_E_ARG, "no transaction is open");
    if (!to && d->nest) { if (d->nest > 1) d->nest--; return VU_OK; }
    if (!to && d->trial) return tr_rollback(d, err, errlen);
    if (!to) { vd_end(d); tg_late(d, 0); if (d->temp && d->temp->in) vdb_rollback(d->temp, NULL, err, errlen); vd_links_end(d); return VU_OK; }
    int64_t k = vd_save(d, to);
    if (k < 0) return vu_fail(err, errlen, VU_E_NOTFOUND, "no such savepoint");
    if (d->live && !d->save[k].end) vd_unlive(d);                 /* that was before it changed tables */
    if (d->live && d->live->at.end != d->save[k].end) {
        const int fd = v9_open(d->file, (O_RDWR | O_CLOEXEC) | O_BINARY); const int bad = fd < 0 || v9_ftruncate(fd, d->save[k].end + VT_TAIL);
        if (fd >= 0) v9_close_fd(fd);
        d->live->at.end = d->save[k].end;
        if (bad || vd_fresh(d, err, errlen)) { d->live->lost = 1; return vu_fail(err, errlen, VU_E_IO, "going back to the savepoint failed: roll the transaction back"); }
    }
    d->seq++; vd_cut(d, d->save[k].n); vd_notes_cut(d, d->save[k].notes); tg_late(d, d->save[k].late);
    while (d->nsave > (uint32_t)k + 1) free(d->save[--d->nsave].name);      /* the savepoint itself stays */
    return d->temp ? vdb_rollback(d->temp, to, err, errlen) : VU_OK;
}
/* Two transactions that changed different rows of one table both stand (vcol-commands.md, B3). What this one saw is noted without the lock: for every row it touches, the
 * row id and a digest of all its values. Under the lock its rows are looked for in the table as it is now, and its row numbers are translated. A row that is gone or has other
 * values is a conflict. Ids mean the same rows while the first segment is the same, or when a fold has carried them over into the new one (vcol.rowids). */
#define VG_MINE (1ull << 63)                                         /* in a view: a row that this transaction has added */
typedef struct { const char *db, *table; uint64_t *id, nid, *pos, npos, seg_rows, seg_len; uint32_t seg_crc; uint8_t *sum; } VMerge;
typedef struct { uint64_t *v, n, mine; int vague; } VView;           /* the rows in their order, always ascending. vague: after an upsert nobody knows the numbers */
static void vg_free(VMerge *g, uint32_t n) { for (uint32_t k = 0; k < n; k++) { free(g[k].id); free(g[k].pos); free(g[k].sum); } free(g); }
static VView vg_view(uint64_t n) { VView w = {(uint64_t *)edit_xmalloc((size_t)n * 8 + 8), n, 0, 0}; for (uint64_t k = 0; k < n; k++) w.v[k] = k; return w; }
static void vg_step(VView *w, const W5Op *op, uint32_t n) {          /* the view after one call */
    uint8_t *gone = (uint8_t *)edit_xcalloc((size_t)(w->n / 8) + 1);
    uint64_t m = 0, add = 0;
    for (uint32_t k = 0; k < n; k++) {
        if (op[k].op == W5OP_DELETE) for (uint64_t q = 0; q < op[k].nrows; q++) gone[op[k].rows[q] >> 3] |= (uint8_t)(1u << (op[k].rows[q] & 7));
        if (op[k].op == W5OP_APPEND) add += op[k].in[0].rows;
        if (op[k].op == W5OP_UPSERT) w->vague = 1;
    }
    for (uint64_t q = 0; q < w->n; q++) if (!(gone[q >> 3] >> (q & 7) & 1)) w->v[m++] = w->v[q];
    free(gone);
    w->v = (uint64_t *)conv_xrealloc(w->v, (size_t)(m + add) * 8 + 8);
    while (add--) w->v[m++] = VG_MINE | w->mine++;
    w->n = m;
}
static int64_t vg_at(const uint64_t *v, uint64_t n, uint64_t x) { uint64_t a = 0, b = n; while (a < b) { uint64_t m = a + (b - a) / 2; if (v[m] < x) a = m + 1; else b = m; } return a < n && v[a] == x ? (int64_t)a : -1; }
/* 16 bytes for each of these rows, over the names and values of all columns. -> 0, 1: a value that cannot be compared, < 0 */
static int vg_sums(W5Many *s, const uint64_t *pos, uint64_t n, uint8_t *out, char *err, size_t errlen) {
    uint32_t nc = w5set_ncols(s);
    uint32_t *cols = (uint32_t *)edit_xmalloc((size_t)nc * 4 + 4);
    WJBuf b = {0};
    int rc = 0;
    for (uint32_t k = 0; k < nc; k++) cols[k] = k;
    for (uint64_t at = 0; at < n && !rc; at += 1024) {
        uint64_t m = n - at < 1024 ? n - at : 1024;
        VRows v;
        if (vt_rows_get(s, cols, nc, pos + at, 0, m, &v, err, errlen)) { rc = vu_classify(0, err); break; }
        for (uint64_t r = 0; r < m && !rc; r++) {
            b.n = 0;
            for (uint32_t k = 0; k < nc && !rc; k++) {
                uint32_t nl; const uint8_t *nm = w5set_col_name(s, k, &nl);
                wjb_put(&b, &nl, 4); wjb_put(&b, nm, nl);
                if (vu_null(&v.in[k], r)) { vu_s(&b, "-"); continue; }
                vu_s(&b, "+");
                uint64_t from = b.n, len = 0;
                wjb_put(&b, &len, 8);
                if (vu_cell_json(&v.in[k], r, &b)) rc = 1;
                else { len = b.n - from - 8; memcpy(b.p + from, &len, 8); }
            }
            w5_blake2b(out + 16 * (at + r), 16, NULL, 0, b.p, b.n);
        }
        vt_rows_free(&v);
    }
    free(cols); free(b.p);
    return rc;
}
static int vg_same_table(const VChg *a, const char *db, const char *table) { return !strcmp(a->db, db) && !strcmp(a->table, table); }
#define VG_CONFLICT(t) vu_fail(err, errlen, VU_E_CONFLICT, "somebody else changed the same rows of table '%s' since the transaction began: begin again", (t))
/* what this transaction saw of one table: without the lock, from the state of its begin */
static int vg_saw(Vdb *d, const char *db, const char *table, VMerge *g, char *err, size_t errlen) {
    VrDb *b; VrTab *t;
    memset(g, 0, sizeof *g);
    g->db = db; g->table = table;
    int rc = vr_need(d->was, db, table, &b, &t, err, errlen);
    if (rc || (rc = vr_segs(d->was, t, err, errlen))) return rc;
    if (!t->nseg) return VU_OK;                                      /* it was empty: there is no row of it that could be touched */
    g->seg_rows = t->seg[0].nrows; g->seg_len = t->seg[0].len; g->seg_crc = t->seg[0].footer_crc;
    const VSnap *was = vt_snap;
    vt_snap = &d->snap;
    char *a = vdb_address(d->file, db, table);
    W5Many *s = w5set_open(a, 2, err, errlen);
    free(a);
    vt_snap = was;
    if (!s) return vu_classify(0, err);
    VView w = vg_view(w5set_rows(s));
    uint64_t cap = 0;
    g->nid = w.n;
    g->id = (uint64_t *)edit_xmalloc((size_t)w.n * 8 + 8);
    if (w5set_row_ids(s, 0, w.n, g->id, err, errlen)) rc = vu_classify(0, err);
    for (uint32_t k = 0; k < d->nchg && !rc; k++) {
        const VChg *c = &d->chg[k];
        if (!vg_same_table(c, db, table)) continue;
        for (uint32_t q = 0; q < c->n && !rc; q++) {
            const W5Op *o = &c->op[q];
            if ((o->op != W5OP_UPDATE && o->op != W5OP_DELETE) || !o->nrows) continue;
            if (w.vague) { rc = VG_CONFLICT(table); break; }
            if (g->npos + o->nrows > cap) { cap = 2 * cap + o->nrows; g->pos = (uint64_t *)conv_xrealloc(g->pos, (size_t)cap * 8 + 8); }
            for (uint64_t z = 0; z < o->nrows && !rc; z++) {
                if (o->rows[z] >= w.n) rc = vu_fail(err, errlen, VU_E_ARG, "table '%s': row %llu is out of range", table, VU_U(o->rows[z]));
                else if (!(w.v[o->rows[z]] & VG_MINE)) g->pos[g->npos++] = w.v[o->rows[z]];
            }
        }
        if (!rc) vg_step(&w, c->op, c->n);
    }
    free(w.v);
    if (!rc && g->npos) {
        uint64_t m = 0;
        qsort(g->pos, (size_t)g->npos, 8, cmp_u64s);
        for (uint64_t k = 0; k < g->npos; k++) if (!k || g->pos[k] != g->pos[m - 1]) g->pos[m++] = g->pos[k];
        g->npos = m;
        g->sum = (uint8_t *)edit_xmalloc((size_t)m * 16 + 1);
        if ((rc = vg_sums(s, g->pos, m, g->sum, err, errlen)) > 0) rc = VG_CONFLICT(table);
    }
    w5set_close(s);
    return rc;
}
static int vg_kept_ids(const W5Many *s) {                             /* a fold that kept the ids says so in the first segment */
    IdMap m; char e[8];
    int yes = !ids_open(s, &m, e, sizeof e) && m.said;
    ids_free(&m);
    return yes;
}
/* the changes of this transaction to that table, with the row numbers of the table as it is now. now[k]: the operations of change k. Under the lock, before anything is written */
static int vg_move(Vdb *d, VTx *x, const VMerge *g, VrDb *b, VrTab *t, W5Op **now, W5Keep *keep, char *err, size_t errlen) {
    int rc = vr_segs(x->r, t, err, errlen);
    if (rc) return rc;
    int same = t->nseg && t->seg[0].nrows == g->seg_rows && t->seg[0].len == g->seg_len && t->seg[0].footer_crc == g->seg_crc;
    if (g->npos && !t->nseg) return VG_CONFLICT(g->table);
    uint64_t n = 0, *id = NULL, *pair = NULL, *to = (uint64_t *)edit_xmalloc((size_t)g->npos * 8 + 8);
    W5Many *s = NULL;
    if (t->nseg) {
        if (!(s = vt_open_tab(x->file, x->r, b, t, err, errlen))) rc = vu_classify(0, err);
        else if (g->npos && !same && !vg_kept_ids(s)) rc = VG_CONFLICT(g->table);
        else { n = w5set_rows(s); id = (uint64_t *)edit_xmalloc((size_t)n * 8 + 8); if (w5set_row_ids(s, 0, n, id, err, errlen)) rc = vu_classify(0, err); }
    }
    if (!rc && g->npos) {                                            /* id -> its place now */
        pair = (uint64_t *)edit_xmalloc((size_t)n * 16 + 16);
        int up = 1;
        for (uint64_t k = 0; k < n; k++) { pair[2 * k] = id[k]; pair[2 * k + 1] = k; up &= !k || id[k - 1] < id[k]; }
        if (!up) qsort(pair, (size_t)n, 16, cmp_pair);
        for (uint64_t k = 0; k < g->npos && !rc; k++) {
            uint64_t want = g->id[g->pos[k]], lo = 0, hi = n;
            while (lo < hi) { uint64_t m = lo + (hi - lo) / 2; if (pair[2 * m] < want) lo = m + 1; else hi = m; }
            if (lo == n || pair[2 * lo] != want) rc = VG_CONFLICT(g->table); else to[k] = pair[2 * lo + 1];
        }
        uint8_t *sum = (uint8_t *)edit_xmalloc((size_t)g->npos * 16 + 1);
        if (!rc && (rc = vg_sums(s, to, g->npos, sum, err, errlen)) >= 0) rc = rc || memcmp(sum, g->sum, (size_t)g->npos * 16) ? VG_CONFLICT(g->table) : VU_OK;
        free(sum);
    }
    w5set_close(s);
    VView was = vg_view(g->nid), is = vg_view(n);
    for (uint32_t k = 0; k < d->nchg && !rc; k++) {
        const VChg *c = &d->chg[k];
        if (!vg_same_table(c, g->db, g->table)) continue;
        W5Op *op = (W5Op *)kdup(keep, c->op, ((size_t)c->n + 1) * sizeof *op);
        for (uint32_t q = 0; q < c->n && !rc; q++) {
            W5Op *o = &op[q];
            if ((o->op != W5OP_UPDATE && o->op != W5OP_DELETE) || !o->nrows) continue;
            uint64_t *rows = (uint64_t *)kalloc(keep, (size_t)o->nrows * 8 + 8);
            for (uint64_t z = 0; z < o->nrows && !rc; z++) {
                if (o->rows[z] >= was.n) { rc = vu_fail(err, errlen, VU_E_ARG, "table '%s': row %llu is out of range", g->table, VU_U(o->rows[z])); break; }
                uint64_t e = was.v[o->rows[z]];
                int64_t p = e & VG_MINE ? 0 : vg_at(g->pos, g->npos, e), at = p < 0 ? -1 : vg_at(is.v, is.n, e & VG_MINE ? e : to[p]);
                if (at < 0) rc = VG_CONFLICT(g->table); else rows[z] = (uint64_t)at;
            }
            o->rows = rows;
        }
        if (!rc) { vg_step(&was, c->op, c->n); vg_step(&is, op, c->n); }
        now[k] = op;
    }
    free(was.v); free(is.v); free(id); free(pair); free(to);
    return rc;
}

static int vd_put(Vdb *d, int live, char *err, size_t errlen);
static int vn_set(Vdb *d, const VNoted *x, char *err, size_t errlen);
static int vdb_commit_go(Vdb *d, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (!d->in) return vu_fail(err, errlen, VU_E_ARG, "no transaction is open");
    if (d->nest) { if (d->nest > 1) d->nest--; return VU_OK; }
    if (d->trial) return tr_commit(d, err, errlen);
    if (d->live) {                                                   /* its newest state becomes that of the file */
        W5Lock l; int rc = vd_enter(d, 0, &l, err, errlen);
        if (!rc) {
            if (d->was0->rfd >= 0) { v9_close_fd(d->was0->rfd); d->was0->rfd = -1; }
            if (d->was->rfd >= 0) { v9_close_fd(d->was->rfd); d->was->rfd = -1; }
            d->live->last = vt_tx->touched = 1;
            rc = vd_leave(d, &l, rc, err, errlen);
        }
        for (uint32_t k = 0; k < d->nnotes && !rc; k++) rc = vn_set(d, &d->notes[k], err, errlen);
        vd_end(d);
        return rc;
    }
    if (!d->nchg) { vd_end(d); return VU_OK; }
    for (const double until = rl_until(d);;) { const int rc = vd_put(d, 0, err, errlen); if (rc != VU_E_BUSY || !rl_hit || !d->in || rl_wait(d, until)) return rc; }
}
/* changes that go in together, from k on: rows added again and again to one table */
static uint32_t vd_group(const Vdb *d, uint32_t k, W5Op *const *now, W5Op **all, uint32_t *n) {
    const VChg *c = &d->chg[k];
    uint32_t to = k + 1, at = 0;
    *n = c->n;
    while (c->adds && !c->kept && !c->gone && to < d->nchg && d->chg[to].adds && !d->chg[to].kept && !d->chg[to].gone && vg_same_table(&d->chg[to], c->db, c->table)) *n += d->chg[to++].n;
    *all = (W5Op *)edit_xmalloc(((size_t)*n + 1) * sizeof **all);
    for (uint32_t q = k; q < to; q++) { memcpy(*all + at, now[q] ? now[q] : d->chg[q].op, (size_t)d->chg[q].n * sizeof **all); at += d->chg[q].n; }
    return to;
}
/* the images of all changes, without the lock. r, s: the state that now (NULL: the operations as they were noted) is meant for. Those of new rows stay good when it moves on */
static void vd_prepare(Vdb *d, const VReg *r, const VSnap *s, W5Op *const *now, VAhead *h) {
    for (uint32_t k = 0, to; k < d->nchg; k = to) {
        const VChg *c = &d->chg[k]; W5Op *all; uint32_t n, q = 0; char e[200]; VLoad ld = {0};
        to = vd_group(d, k, now, &all, &n);
        if (!c->adds) while (q < k && !vg_same_table(&d->chg[q], c->db, c->table)) q++;
        if (c->kept || c->a || (c->adds ? h[k].made != NULL : q < k)) { free(all); continue; }      /* the row numbers of a second change are those after the first one */
        va_free(&h[k]);
        if (!c->gone || !vo_load(c, all, &ld, e, sizeof e)) vd_ahead(d, r, s, c->db, c->table, c->gone ? ld.op : all, n, (VKeep){.calc = 1}, &h[k]);
        if (c->gone) { free(h[k].op); h[k].op = NULL; w5b_keep_free(&h[k].keep); memset(&h[k].keep, 0, sizeof h[k].keep); vo_done(&ld); }      /* they are read again when it is their turn */
        free(all);
    }
}
/* the changes of table t, with the row numbers that they have in the state of x. g: what vg_saw found */
static int vd_moved(Vdb *d, VTx *x, const VMerge *g, uint32_t ng, W5Op **now, W5Keep *keep, char *err, size_t errlen) {
    int rc = VU_OK;
    for (uint32_t q = 0; q < ng && !rc; q++) {
        VrDb *b0, *b1; VrTab *t0, *t1;
        if ((rc = vr_need(d->was, g[q].db, g[q].table, &b0, &t0, err, errlen)) || (rc = vr_need(x->r, g[q].db, g[q].table, &b1, &t1, err, errlen))) break;
        if (memcmp(t1->id, t0->id, 16)) rc = VU_E_CONFLICT;
        else if (t1->gen != t0->gen) rc = vg_move(d, x, &g[q], b1, t1, now, keep, err, errlen);
    }
    return rc;
}
/* what the transaction has noted goes into the file. live: as a state that only it sees, and it goes on */
static int vd_put(Vdb *d, int live, char *err, size_t errlen) {
    W5Lock l;
    rl_hit = 0;
    W5Keep keep = {0}, keep1 = {0};
    W5Op **now = (W5Op **)edit_xcalloc(((size_t)d->nchg + 1) * sizeof *now), **now1 = (W5Op **)edit_xcalloc(((size_t)d->nchg + 1) * sizeof *now1);      /* now1: moved without the lock, for the state gen1 */
    uint64_t *gen1 = (uint64_t *)edit_xcalloc(((size_t)d->nchg + 1) * 8);
    VAhead *h = (VAhead *)edit_xcalloc(((size_t)d->nchg + 1) * sizeof *h);
    VMerge *g = NULL; uint32_t ng = 0;
    int rc, known = 0, tries = 0, heavy = 0;
    vd_prepare(d, d->was, &d->snap, now, h);
    for (uint32_t k = 0; k < d->nchg; k++) heavy |= !d->chg[k].adds && h[k].made;
again:
    vt_team = !live && !d->now && !d->live && d->weight < (1u << 20);      /* a large one would keep the others waiting */
    rc = vd_enter(d, 0, &l, err, errlen);
    vt_team = 0;
    if (rc) {                                                        /* busy: the transaction is still open, commit again */
        if (rc != VU_E_BUSY && !live) goto over;
        goto out;
    }
    VTx *x = vt_tx;
    int look = 0;
    for (uint32_t k = 0; k < d->nchg && !rc && !look; k++) {         /* did somebody else change what this transaction looked at? */
        const VChg *c = &d->chg[k];
        VrDb *b0 = NULL, *b1; VrTab *t0 = NULL, *t1;
        if ((rc = vr_need(d->was, c->db, c->table, &b0, &t0, err, errlen))) break;
        b1 = vr_find_db_no(x->r, b0->no);
        t1 = b1 && !(rc = vr_db_in(x->r, b1, err, errlen)) ? vr_find_no(b1, t0->no) : NULL;
        if (!rc && (!t1 || memcmp(t1->id, t0->id, 16) || (rc = vr_head(x->r, t1, err, errlen)) || strcmp(t1->name, c->table) || strcmp(b1->name, c->db))) rc = rc ? rc : vu_fail(err, errlen, VU_E_CONFLICT, "table '%s' was dropped or renamed since the transaction began", c->table);
        else if (!rc && !c->adds && t1->gen != t0->gen && !now[k]) {
            uint32_t q = 0;
            while (q < ng && (strcmp(g[q].db, c->db) || strcmp(g[q].table, c->table))) q++;
            if (q == ng) look = 1;
            else if (now1[k] && gen1[k] == t1->gen) { for (uint32_t z = 0; z < d->nchg; z++) if (vg_same_table(&d->chg[z], c->db, c->table)) now[z] = now1[z]; }
            else if (heavy && tries < VA_TRIES) look = 1;            /* others were faster once more: encoding is not done under the lock yet */
            else rc = vg_move(d, x, &g[q], b1, t1, now, &keep, err, errlen);
        }
        if (!rc && !look && !c->adds && vt_has_parts(b1, t1)) for (uint32_t q = 0; q < b1->nt && !rc; q++) if (b1->t[q].parent == t1->no) { VrTab *o = vr_find_no(b0, b1->t[q].no); if (!o || o->gen != b1->t[q].gen) rc = vu_fail(err, errlen, VU_E_CONFLICT, "somebody else changed table '%s' since the transaction began: begin again", c->table); }
    }
    if (!rc && look && (!known || (heavy && tries < VA_TRIES))) {    /* the reading is done without the lock; what was seen once, for every table */
        memset(now, 0, (size_t)d->nchg * sizeof *now);
        w5b_keep_free(&keep); memset(&keep, 0, sizeof keep);
        rc = vd_leave(d, &l, VU_OK, err, errlen);
        if (!known) g = (VMerge *)edit_xcalloc(((size_t)d->nchg + 1) * sizeof *g);
        for (uint32_t k = 0; k < d->nchg && !rc && !known; k++) {
            uint32_t q = 0;
            if (d->chg[k].adds) continue;
            while (q < ng && !vg_same_table(&d->chg[k], g[q].db, g[q].table)) q++;
            if (q == ng) rc = vg_saw(d, d->chg[k].db, d->chg[k].table, &g[ng++], err, errlen);
        }
        known = 1;
        if (!rc && heavy) {                                          /* moved to the state of now, and encoded for it */
            tries++;
            memset(now1, 0, (size_t)d->nchg * sizeof *now1); memset(gen1, 0, (size_t)d->nchg * 8);
            for (uint32_t k = 0; k < d->nchg; k++) if (!d->chg[k].adds) va_free(&h[k]);      /* they point to the old ones */
            w5b_keep_free(&keep1); memset(&keep1, 0, sizeof keep1);
            VReg *r = vr_look(d->file, err, errlen);
            if (!r) rc = vu_classify(0, err);
            else {
                const VSnap s = {d->file, r->ino, r->end, r->salt, r->wal_end, r->walfd + 1}, *was = vt_snap; VTx y = {.file = d->file, .r = r};
                vt_snap = &s;
                rc = vd_moved(d, &y, g, ng, now1, &keep1, err, errlen);
                vt_snap = was;
                for (uint32_t k = 0; k < d->nchg && !rc; k++) { VrDb *b; VrTab *t; if (now1[k] && !(rc = vr_need(r, d->chg[k].db, d->chg[k].table, &b, &t, err, errlen))) gen1[k] = t->gen; }
                if (!rc) vd_prepare(d, r, &s, now1, h);
                vr_free(r);
                if (rc == VU_E_CONFLICT || rc == VU_E_NOTFOUND) { rc = VU_OK; if (err && errlen) err[0] = 0; tries = VA_TRIES; memset(now1, 0, (size_t)d->nchg * sizeof *now1); }      /* the lock decides, and says it */
            }
        }
        if (!rc) goto again;
        vt_code = 0;
        goto over;
    }
    if (!rc && look) rc = vu_fail(err, errlen, VU_E_OTHER, "a change was not looked at");
    for (uint32_t k = 0; k < d->nchg && !rc; k++) {
        const VChg *c = &d->chg[k]; const W5Op *op = now[k] ? now[k] : c->op; VLoad ld = {0}; int up = 0;
        for (uint32_t q = 0; q < c->n; q++) up |= op[q].op == W5OP_UPSERT;
        if (c->gone && up) { if ((rc = vo_load(c, op, &ld, err, errlen))) break; op = ld.op; }
        rc = rl_check(d, x, c->db, c->table, op, c->n, err, errlen);
        vo_done(&ld);
    }
    if (rc == VU_E_BUSY && rl_hit) {                                 /* the transaction stays open: vdb_commit_go waits and comes back */
        rc = vd_leave(d, &l, rc, err, errlen);
        goto out;
    }
    if (!live && d->was->rfd >= 0) { v9_close_fd(d->was->rfd); d->was->rfd = -1; }           /* the old state is not read any more: deleted values may be overwritten */
    for (uint32_t k = 0, to; k < d->nchg && !rc; k = to) {
        const VChg *c = &d->chg[k]; W5Op *all; uint32_t n; VLoad ld = {0};
        to = vd_group(d, k, now, &all, &n);
        VKeep v = {c->kept, c->label, c->scope, 1, c->gone && c->a, c->days, c->made};
        if (c->gone && !c->a) rc = vo_load(c, all, &ld, err, errlen);
        if (!rc) rc = vd_run(x, c->db, c->table, c->gone && !c->a ? ld.op : all, n, v, c->a ? c->a : &h[k], err, errlen);
        if (rc == VD_LOAD && !(rc = vo_load(c, all, &ld, err, errlen))) { v.ghost = 0; rc = vd_run(x, c->db, c->table, ld.op, n, v, NULL, err, errlen); }
        vo_done(&ld); free(all); va_free(&h[k]);
        if (!rc && vt_is_keys(c->db, c->table)) vd_did(d, x->r, c->db);
    }
    if (live && !rc) {                                               /* from here on every step is written at once */
        VLive *v = (VLive *)edit_xcalloc(sizeof *v);
        v->at.file = d->file; v->wal = -1;
        x->live = v; x->touched = 1; d->now = 1;
        d->was0 = d->was; d->snap0 = d->snap; d->chg0 = d->chg; d->nchg0 = d->nchg;
        d->was = NULL; d->chg = NULL; d->nchg = 0; d->live = v;
        d->run++; rc = vd_leave(d, &l, rc, err, errlen); d->run--;
        if (rc) vd_unlive(d);
    } else rc = vd_leave(d, &l, rc, err, errlen);
    if (live) goto out;
over:
    for (uint32_t k = 0; h && k < d->nchg; k++) va_free(&h[k]);
    free(h); h = NULL;
    if (!live) vd_end(d);
out:
    for (uint32_t k = 0; h && k < d->nchg; k++) va_free(&h[k]);
    free(h); vg_free(g, ng); free(now); free(now1); free(gen1); w5b_keep_free(&keep); w5b_keep_free(&keep1);
    return rc;
}
static int vd_go_live(Vdb *d, char *err, size_t errlen) {
    if (d->only) return vu_fail(err, errlen, VU_E_PERM, "the transaction is READ ONLY");
    for (const double until = rl_until(d);;) { const int rc = vd_put(d, 1, err, errlen); if (rc != VU_E_BUSY || !rl_hit || rl_wait(d, until)) return rc; }
}
int vdb_commit(Vdb *d, char *err, size_t errlen) {
    VLOG_ENTER(d, "Vdb");
    VlogHook c_ = vlog_in(VCOL_OP_COMMIT, VCOL_SUB_DB, err, errlen);
    c_.quiet = !d || !d->nchg;                                       /* the end of a transaction that only read */
    int rc_ = vdb_commit_go(d, err, errlen);
    if (d && d->temp && !d->in && d->temp->in) {                     /* they are only of this handle: nobody can be in their way */
        if (rc_) { char e[8]; vdb_rollback(d->temp, NULL, e, sizeof e); } else if (!(rc_ = vdb_commit(d->temp, err, errlen))) rc_ = qt_committed(d, err, errlen);
    }
    if (d && !d->in) vd_links_end(d);
    if (rc_ == VU_E_CONFLICT) VLOG_COUNT(VCOL_COUNT_CONFLICTS, 1);
    if (d && !d->in && d->nlate) { if (rc_) tg_late(d, 0); else tg_after(d); }
    if (d && !d->run && !d->frame) pg_let_go(d);
    VLOG_DONE(c_, rc_, d ? d->file : NULL, 0);
    VLOG_LEAVE(d);
    return rc_;
}
int vdb_next_id(Vdb *d, const char *table, const char *column, uint64_t count, int64_t *first, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (rg_need(d, d->use, table, RG_INSERT, err, errlen)) return VU_E_PERM;
    if (!column || !count || !first || count > (uint64_t)INT64_MAX) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    W5Lock l; VrDb *b; VrTab *t;
    int rc = vd_enter(d, 0, &l, err, errlen);                        /* also inside a transaction: numbers given out are not taken back */
    if (rc) return rc;
    VTx *x = vt_tx;
    int64_t top = 0;
    rc = vt_to_file(x, err, errlen);
    if (!rc) rc = vd_tab(d, x->r, table, &b, &t, err, errlen);
    if (!rc && t->parent != VR_NONE) rc = vu_fail(err, errlen, VU_E_ARG, "numbers belong to the table, not to a partition");
    uint32_t no = rc ? 0 : t->no;
    int64_t known = 0;
    if (!rc) { WJDoc j; int64_t o = vt_json(t, &j); known = vj_int(&j, ov_get(&j, o, "next"), column, 0); wj_free(&j); }
    for (uint32_t k = 0; !rc && k < b->nt; k++) {
        if (vt_root(&b->t[k]) != no || !b->t[k].nseg) continue;
        W5Many *s = vt_open_tab(x->file, x->r, b, &b->t[k], err, errlen);
        int64_t c = s ? w5set_find_name(s, (const uint8_t *)column, (uint32_t)strlen(column)) : -1;
        if (!s) rc = vu_classify(0, err);
        else if (c < 0) rc = vu_fail(err, errlen, VU_E_SCHEMA, "no column '%s'", column);
        /* what was given out before is known: only larger numbers, that somebody wrote himself, are looked for */
        uint64_t *ids = NULL, rows = s->rows;
        if (!rc && known > 0 && vk_whole(s, (uint32_t)c)) {
            char lo[24], e[200]; int n = snprintf(lo, sizeof lo, "%lld", (long long)known); uint32_t w = w5set_col_dtype(s, (uint32_t)c);
            const char *hi = w >= 0x50 ? "18446744073709551615" : "9223372036854775807"; uint64_t some;
            if (!w5set_find(s, (uint32_t)c, (const uint8_t *)lo, (uint64_t)n, (const uint8_t *)hi, strlen(hi), &ids, &some, e, sizeof e)) { rows = some; if (top < known - 1) top = known - 1; if (!ids) ids = (uint64_t *)edit_xmalloc(8); }
        }
        for (uint64_t at = 0; !rc && at < rows; at += KEY_BATCH) {
            W5Val v;
            uint64_t n = rows - at < KEY_BATCH ? rows - at : KEY_BATCH;
            uint32_t col = (uint32_t)c;
            if (ids ? w5set_take(s, &col, 1, ids + at, n, &v, err, errlen) : w5set_values(s, col, at, n, &v, err, errlen)) { rc = vu_classify(0, err); break; }
            if (v.kind != W5V_NUMBERS || (v.k != 'i' && v.k != 'u')) rc = vu_fail(err, errlen, VU_E_SCHEMA, "column '%s' has no whole numbers", column);
            else { W5A a = w5a(v.data, n, v.w, v.k); for (uint64_t q = 0; q < n && !rc; q++) { if (v.valid && !v.valid[q]) continue; if (v.k == 'u' && w5a_u(a, q) > (uint64_t)INT64_MAX) rc = vu_fail(err, errlen, VU_E_LIMIT, "column '%s' has no larger number left", column); else { int64_t z = v.k == 'u' ? (int64_t)w5a_u(a, q) : w5a_i(a, q); if (z > top) top = z; } } }
            w5v_free(&v);
        }
        free(ids);
        w5set_close(s);
    }
    if (!rc) {
        WJDoc j; int64_t o = vt_json(t, &j), nx = ov_get(&j, o, "next"), had = vj_int(&j, nx, column, 1);
        WJBuf old = {0}, now = {0};
        if (nx >= 0) wj_dump(&j, (uint64_t)nx, 0, &old); else vu_s(&old, "{}");
        wj_free(&j);
        *first = had > top && had > 0 ? had : top + 1;
        if (top == INT64_MAX || *first > INT64_MAX - (int64_t)count) rc = vu_fail(err, errlen, VU_E_LIMIT, "column '%s' has no larger number left", column);
        else {
            char num[32]; snprintf(num, sizeof num, "%lld", (long long)(*first + (int64_t)count));
            vj_set(old.p, old.n, column, num, strlen(num), &now);
            uint64_t gen = t->gen; int bumped = t->bumped;
            vr_head_member(t, "next", (const char *)now.p, now.n);
            vt_touch(x, b, t);
            t->gen = gen; t->bumped = bumped;                        /* no row changed: a transaction that is open does not conflict with it */
        }
        free(old.p); free(now.p);
    }
    return vd_leave(d, &l, rc, err, errlen);
}
uint64_t vdb_data_version(Vdb *d) {
    char e[8];
    VReg *r = d ? vr_look(d->file, e, sizeof e) : NULL;
    uint64_t v = r ? (r->gen << 24) + ((r->wal_end >> 3) & 0xFFFFFF) : 0;
    vr_free(r);
    return v;
}

void vdb_marks_free(VdbMark *m, uint32_t n) { for (uint32_t k = 0; k < n; k++) { free(m[k].database); free(m[k].table); } free(m); }
static int vdb_marks_go(Vdb *d, VdbMark **out, uint32_t *n, uint64_t *notes, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (rg_need(d, NULL, NULL, RG_ANY, err, errlen)) return VU_E_PERM;
    char *beside = vu_join(d->file, ".db"); V9Stat st; *notes = v9_stat(beside, &st) ? 0 : ((uint64_t)vu_mtime_ns(&st) * 31 + (uint64_t)st.st_size) * 31 + (uint64_t)st.st_ino; free(beside);
    const int rfd = vt_readers(d->file), all = rg_sees_all(d); VReg *r = vd_look(d, err, errlen); int rc = r ? VU_OK : vu_classify(0, err);
    for (uint32_t k = 0; !rc && k < r->ndb; k++) {
        VrDb *b = &r->db[k];
        if ((rc = vr_db_in(r, b, err, errlen))) break;
        for (uint32_t q = 0; q < b->nt && !rc; q++) {
            const VrTab *t = &b->t[q]; if (t->parent != VR_NONE) continue;
            if ((rc = vr_head(r, &b->t[q], err, errlen))) break;
            if (!all && !rg_sees(d, b->name, t->name)) continue;
            uint64_t s = 0; for (uint32_t z = 0; z < b->nt; z++) if (vt_root(&b->t[z]) == t->no) s = (s ^ (b->t[z].gen + ((uint64_t)b->t[z].no << 40))) * 0x100000001B3ull + b->t[z].rows;      /* with its partitions */
            if (!(*n & 63)) *out = (VdbMark *)conv_xrealloc(*out, (*n + 64ull) * sizeof **out);
            VdbMark *m = &(*out)[(*n)++]; m->database = v9_strdup(b->name); m->table = v9_strdup(t->name); m->state = s; memcpy(m->id, t->id, 16);
        }
    }
    vr_free(r); if (rfd >= 0) v9_close_fd(rfd);
    return rc;
}
int vdb_marks(Vdb *d, VdbMark **out, uint32_t *n, uint64_t *notes, char *err, size_t errlen) {
    VU_ERR; *out = NULL; *n = 0; *notes = 0;
    if (!d) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    const int rc = vdb_marks_go(d, out, n, notes, err, errlen);
    if (rc) { vdb_marks_free(*out, *n); *out = NULL; *n = 0; }
    return rc;
}

/* ---- care of the file */
int vdb_wal(Vdb *d, int on, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (rg_need(d, NULL, NULL, RG_ALTER, err, errlen)) return VU_E_PERM;
    W5Lock l;
    int rc = vd_enter(d, 1, &l, err, errlen);
    if (rc) return rc;
    if ((vt_tx->r->flags & 1) != (uint32_t)(on != 0)) { vt_tx->r->flags = on ? 1 : 0; vt_tx->touched = 1; }
    return vd_leave(d, &l, VU_OK, err, errlen);
}
static int vdb_checkpoint_go(Vdb *d, char *err, size_t errlen) {
    VD_BEGIN(d);
    W5Lock l;
    int rc = vd_enter(d, 1, &l, err, errlen);                        /* what is in the WAL is moved over there */
    if (rc) return rc;
    vt_tx->moves = 1;
    return vd_leave(d, &l, VU_OK, err, errlen);
}
int vdb_checkpoint(Vdb *d, char *err, size_t errlen) {
    VLOG_ENTER(d, "Vdb");
    VlogHook c_ = vlog_in(-1, VCOL_SUB_WAL, err, errlen);
    int rc_ = vdb_checkpoint_go(d, err, errlen);
    VLOG_DONE(c_, rc_, d ? d->file : NULL, 0);
    VLOG_LEAVE(d);
    return rc_;
}
static int vdb_fold_go(Vdb *d, const char *table, const W5Write *given, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (rg_need(d, d->use, table, RG_ALTER, err, errlen)) return VU_E_PERM;
    W5Lock l; VrDb *b; VrTab *t;
    int rc = vd_enter(d, 1, &l, err, errlen);
    if (rc) return rc;
    W5Write w;
    if (given) w = *given; else w5_write_defaults(&w);
    if (!(rc = vd_tab(d, vt_tx->r, table, &b, &t, err, errlen))) {
        uint32_t no = t->no;
        for (uint32_t k = 0; k < b->nt && !rc; k++) {
            if (vt_root(&b->t[k]) != no && b->t[k].no != no) continue;
            if (!b->t[k].nseg || (rc = vr_head(vt_tx->r, &b->t[k], err, errlen))) continue;
            char *a = vdb_address(d->file, b->name, b->t[k].name);
            rc = w5_compact(a, &w, err, errlen);
            free(a);
        }
    }
    return vd_leave(d, &l, rc, err, errlen);
}
int vdb_fold(Vdb *d, const char *table, const W5Write *given, char *err, size_t errlen) {
    VLOG_ENTER(d, "Vdb");
    VlogHook c_ = vlog_in(-1, VCOL_SUB_DB, err, errlen);
    int rc_ = vdb_fold_go(d, table, given, err, errlen);
    VLOG_DONE(c_, rc_, d ? d->file : NULL, 0);
    VLOG_LEAVE(d);
    return rc_;
}
/* the same rules with another name for a column. where: 0 a plain value, 1 in this place a text is the name of a column, 2 its keys are columns too, 3 a test, 4 a foreign key, 5 the storage */
static void vr_named(const WJDoc *d, uint64_t x, int where, const char *a, const char *b, WJBuf *o) {
    const WJNode *n = &d->node[x];
    if (n->t == WJ_STR && where == 1 && ov_is(d, (int64_t)x, a)) { vu_q(o, b); return; }
    if (n->t == WJ_ARR) { uint64_t c = x + 1; vu_s(o, "["); for (uint32_t k = 0; k < n->n; k++, c = wj_next(d, c)) { if (k) vu_s(o, ","); vr_named(d, c, where, a, b, o); } vu_s(o, "]"); return; }
    if (n->t != WJ_OBJ) { wj_dump(d, x, 0, o); return; }
    uint64_t *kk, *vv; uint32_t m = wj_items(d, x, &kk, &vv);
    vu_s(o, "{");
    for (uint32_t k = 0; k < m; k++) {
        char *key = vj_dup(d, (int64_t)kk[k]); int in = 0;
        if (k) vu_s(o, ",");
        if (where == 1) in = !strcmp(key, "columns") ? 1 : !strcmp(key, "test") ? 3 : 0;      /* a unique rule for some rows */
        else if (where == 2) in = 8;
        else if (where == 8) in = !strcmp(key, "computed") ? 9 : 0;
        else if (where == 9) in = !strcmp(key, "from");
        else if (where == 6) in = !strcmp(key, "key") || !strcmp(key, "unique") ? 1 : !strcmp(key, "columns") ? 2 : !strcmp(key, "checks") || !strcmp(key, "view") ? 3 : !strcmp(key, "foreign") ? 4 : 0;      /* the whole body */
        else if (where == 3) in = !strcmp(key, "col") ? 1 : !strcmp(key, "val") || !strcmp(key, "name") ? 0 : 3;
        else if (where == 4) in = !strcmp(key, "columns");
        else if (where == 5) in = !strcmp(key, "by") ? 1 : 5;
        else if (where == 7) in = !strcmp(key, "to");
        vu_q(o, where == 2 && !strcmp(key, a) ? b : key); vu_s(o, ":"); vr_named(d, vv[k], in, a, b, o);
        free(key);
    }
    vu_s(o, "}");
    free(kk); free(vv);
}
/* rewrites the rules in the head of t. where: 6 its own column, 7 only what its foreign keys to the table no say */
static int vr_rename(VTx *x, VrDb *b, VrTab *t, int where, uint32_t no, const char *from, const char *to, char *err, size_t errlen) {
    VdbBlock k; WJDoc d; WJBuf o = {0}, blk = {0}, j = {0};
    uint32_t jn = box_g32(t->head), bn = box_g32(t->head + 4);
    int rc = vb_unpack(t->head + 8 + jn, bn, &k, err, errlen);
    if (rc) return rc;
    wj_init(&d);
    int64_t r = k.len ? wj_parse(&d, (const uint8_t *)k.body, k.len) : -1;
    if (r >= 0 && where == 6) vr_named(&d, (uint64_t)r, 6, from, to, &o);
    else if (r >= 0) {
        int64_t f = ov_get(&d, r, "foreign"); WJBuf l = {0}; uint64_t c = (uint64_t)f + 1;
        vu_s(&l, "[");
        for (uint32_t z = 0; f >= 0 && z < d.node[f].n; z++, c = wj_next(&d, c)) { if (z) vu_s(&l, ","); if (vj_int(&d, (int64_t)c, "table", -1) == (int64_t)no) vr_named(&d, c, 7, from, to, &l); else wj_dump(&d, c, 0, &l); }
        vu_s(&l, "]");
        vj_set((const uint8_t *)k.body, k.len, "foreign", (const char *)l.p, l.n, &o);
        free(l.p);
    }
    wj_free(&d);
    if (o.n) { free(k.body); k.body = (char *)o.p; k.len = o.n; }
    k.version++; k.time_ms = vu_now_ms();
    vb_pack(&k, &blk);
    if (where == 6) {
        wj_init(&d);
        int64_t h = wj_parse(&d, t->head + 8, jn), s = ov_get(&d, h, "storage"); WJBuf n = {0};
        if (s >= 0) { vr_named(&d, (uint64_t)s, 5, from, to, &n); vj_set(t->head + 8, jn, "storage", (const char *)n.p, n.n, &j); free(n.p); }
        wj_free(&d);
    }
    if (!j.n) wjb_put(&j, t->head + 8, jn);
    vr_head_set(t, j.p, j.n, blk.p, blk.n);
    vt_touch(x, b, t);
    free(j.p); free(blk.p); vdb_block_free(&k);
    return VU_OK;
}
static int vdb_rename_column_go(Vdb *d, const char *table, const char *from, const char *to, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (rg_need(d, d->use, table, RG_ALTER, err, errlen)) return VU_E_PERM;
    W5Lock l; VrDb *b; VrTab *t; VuSchema c = {0}, n = {0};
    if (!table || !from || !to || !*to) return vu_fail(err, errlen, VU_E_ARG, "which column?");
    int rc = vd_enter(d, VD_FOR(VCOL_MAY_UPDATE), &l, err, errlen);
    if (rc) return rc;
    VTx *x = vt_tx;
    if (!(rc = vd_tab(d, x->r, table, &b, &t, err, errlen)) && t->parent != VR_NONE) rc = vu_fail(err, errlen, VU_E_ARG, "a column is renamed in the table, not in a partition of it");
    if (!rc) rc = vt_fields(x->file, x->r, b, t, &c, err, errlen);
    if (!rc && vu_schema_find(&c, from, strlen(from)) < 0) rc = vu_fail(err, errlen, VU_E_SCHEMA, "table '%s' has no column '%s'", table, from);
    if (!rc) { VRules *u; if (!(rc = vt_rules(x->r, t, &u, err, errlen))) for (uint32_t k = 0; k < u->ncol && !rc; k++) if (vn_has(&u->col[k].from, from)) rc = vu_fail(err, errlen, VU_E_SCHEMA, "column '%s' is computed from '%s': take the expression away first (ALTER COLUMN .. DROP EXPRESSION)", u->col[k].name, from); }
    if (!rc && vu_schema_find(&c, to, strlen(to)) >= 0) rc = vu_fail(err, errlen, VU_E_EXISTS, "table '%s' has a column '%s' already", table, to);
    if (!rc) {
        uint32_t no = t->no;
        for (uint32_t k = 0; k < c.n; k++) { const VuField *f = &c.f[k]; const char *z = strcmp(f->name, from) ? f->name : to; VuField *g = vu_field_new(&n, z, strlen(z)); vu_field_like(g, f); g->nullable = 1; }
        int bare = !t->nseg;
        for (uint32_t k = 0; k < b->nt && !rc; k++) {
            VrTab *u = &b->t[k];
            if ((rc = vr_head(x->r, u, err, errlen))) break;
            if (u->no != no && u->parent != no) { rc = vr_rename(x, b, u, 7, no, from, to, err, errlen); continue; }
            if (u->nseg) { char *a = vdb_address(d->file, b->name, u->name); if (w5_rename_column(a, from, to, err, errlen)) rc = vu_classify(0, err); free(a); }
            u = &b->t[k];
            if (!rc && !(rc = vr_head(x->r, u, err, errlen))) rc = vr_rename(x, b, u, 6, no, from, to, err, errlen);
        }
        if (!rc && bare && (t = vr_find_no(b, no))) { vt_declare(t, &n); vt_touch(x, b, t); }
    }
    vu_schema_free(&c); vu_schema_free(&n);
    return vd_leave(d, &l, rc, err, errlen);
}
int vdb_rename_column(Vdb *d, const char *table, const char *from, const char *to, char *err, size_t errlen) {
    VLOG_ENTER(d, "Vdb");
    VlogHook c_ = vlog_in(-1, VCOL_SUB_DB, err, errlen);
    int rc_ = vdb_rename_column_go(d, table, from, to, err, errlen);
    VLOG_DONE(c_, rc_, d ? d->file : NULL, 0);
    VLOG_LEAVE(d);
    return rc_;
}
static int vdb_vacuum_go(Vdb *d, const char *into, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (rg_need(d, NULL, NULL, into ? RG_SELECT : RG_ALTER, err, errlen)) return VU_E_PERM;
    VuStage g;
    int rc;
    if (!d->o.read_only && !d->in) {                                 /* a table with old values is written without them first */
        W5Lock l;
        VReg *r = vr_look(d->file, err, errlen);
        int old = r && td_any(r);
        vr_free(r);
        if (old && !vrep_may_write(d->file, NULL, 0)) { char e[200]; cln_apart(d->file, d->o.wait_ms, NULL, NULL, e, sizeof e); if ((rc = vd_enter(d, 0, &l, err, errlen)) || (rc = vd_leave(d, &l, cln_tables(err, errlen), err, errlen))) return rc; }
    }
    if (into) {
        if (may_go(d->file, VCOL_MAY_READ, err, errlen)) return VU_E_PERM;
        if ((rc = vfs_along(d->file, into, 0, err, errlen))) return rc;
        int rfd = vt_readers(d->file), beside = 0;
        VReg *r = vd_look(d, err, errlen);
        rc = r ? vu_stage_open(into, &g, err, errlen) : vu_classify(0, err);
        if (!rc) {
            if (v9_random_bytes(r->id, 16)) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes");
            r->other = 1;
            if (!rc) rc = vr_build(r, NULL, g.tmp, err, errlen);
            if (!rc && (beside = vfs_along(d->file, into, 1, err, errlen)) < 0) { rc = beside; beside = 0; }
            if (rc) vu_stage_abort(&g); else rc = vu_stage_commit(&g, VU_CREATE, NULL, err, errlen);
            if (!rc && beside && (rc = vfs_along_whole(into, err, errlen))) v9_unlink(into);
            if (rc && beside) (void)vfs_along(d->file, into, 3, NULL, 0);
        }
        vr_free(r);
        if (rfd >= 0) v9_close_fd(rfd);
        return rc;
    }
    W5Lock l;
    if ((rc = vd_enter(d, 1, &l, err, errlen))) return rc;
    VTx *x = vt_tx;
    rc = vt_publish_now(x, 1, err, errlen);                          /* no WAL while the file is replaced */
    if (!rc) rc = vu_stage_open(d->file, &g, err, errlen);
    if (!rc) {
        VReg *r = vr_load(d->file, 0, err, errlen);
        rc = r ? vr_build(r, NULL, g.tmp, err, errlen) : vu_classify(0, err);
        vr_free(r);
#ifdef _WIN32
        if (!rc) { v9_close_fd(x->r->fd); x->r->fd = -1; }
#endif
        if (!rc && rename_held(g.tmp, d->file)) rc = VU_SYS(d->file);
        if (!rc) { char *dir = vu_dir_of(d->file); v9_fsync_dir(dir); free(dir); }
        vu_stage_abort(&g);
        int again = vt_reload(x, err, errlen);                       /* on the new file, or on the old one when it stayed */
        if (!rc) rc = again;
    }
    return vd_leave(d, &l, rc, err, errlen);
}
int vdb_vacuum(Vdb *d, const char *into, char *err, size_t errlen) {
    VLOG_ENTER(d, "Vdb");
    VlogHook c_ = vlog_in(-1, VCOL_SUB_DB, err, errlen);
    int rc_ = vdb_vacuum_go(d, into, err, errlen);
    if (!rc_ && !into) hst_after(d->file);
    VLOG_DONE(c_, rc_, d ? d->file : NULL, 0);
    VLOG_LEAVE(d);
    return rc_;
}
static int vr_copy(const char *src, const char *dst, char *err, size_t errlen) {
    VReg *r = vr_look(src, err, errlen);
    int rc = r ? vr_build(r, NULL, dst, err, errlen) : vu_classify(0, err);
    vr_free(r);
    return rc;
}
static int vr_waits(const char *file, char *err, size_t errlen) { VReg *r = vr_look(file, err, errlen); int w = r ? r->salt != 0 : vu_classify(0, err); vr_free(r); return w; }
static int vdb_backup_go(const char *path, const char *dst, int with, char *err, size_t errlen) {      /* with: also its programs and its pages */
    VU_ERR;
    vt_code = 0;
    if (!path || !dst || vt_is(path) || vt_is(dst)) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    if (may_go(path, VCOL_MAY_READ, err, errlen)) return VU_E_PERM;
    VuStage g;
    if (with && (qv_copy(path, dst, 0, err, errlen) || dv_copy(path, dst, 0, err, errlen) || vfs_along(path, dst, 0, err, errlen))) return VU_E_EXISTS;
    int beside = 0;
    int rfd = vt_readers(path);                                      /* nothing that this state names is overwritten meanwhile */
    VReg *r = vr_load(path, 0, err, errlen);
    int rc = r ? vu_stage_open(dst, &g, err, errlen) : vu_classify(0, err);
    if (!rc) {
        rc = vr_build(r, NULL, g.tmp, err, errlen);
        if (!rc) rc = cln_stage(g.tmp, err, errlen);                 /* deleted and replaced values do not leave with a backup, whatever others do with the file meanwhile */
        if (!rc && with && id_beside(path, dst)) rc = id_other(path, g.tmp, err, errlen);      /* elsewhere it keeps the uid: it takes the place of this file one day */
        if (!rc && with && (beside = vfs_along(path, dst, 1, err, errlen)) < 0) { rc = beside; beside = 0; }      /* before the copy has its name: under that name it is whole */
        if (rc) vu_stage_abort(&g); else rc = vu_stage_commit(&g, VU_CREATE, NULL, err, errlen);
        if (!rc && beside && (rc = vfs_along_whole(dst, err, errlen))) v9_unlink(dst);
        if (rc && beside) (void)vfs_along(path, dst, 3, NULL, 0);
        if (!rc && with && !(rc = qv_copy(path, dst, 1, err, errlen)) && !(rc = dv_copy(path, dst, 1, err, errlen))) asv_along(path, dst, 0);
    }
    vr_free(r);
    if (rfd >= 0) v9_close_fd(rfd);
    return rc;
}
int vdb_backup(const char *path, const char *dst, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(-1, VCOL_SUB_DB, err, errlen);
    int rc_ = vdb_backup_go(path, dst, 1, err, errlen);
    if (!rc_) { char e_[300]; if (vhs_note(path, 8192 /* VHS_BACKUP */, e_, sizeof e_)) VCOL_LOG_WARN(VCOL_SUB_DB, "history: %s", e_); }
    VLOG_DONE(c_, rc_, path, 0);
    return rc_;
}
/* about how many bytes of a table belong to rows that were deleted and that the next fold leaves out: its data bytes, by the part of its rows that nobody is shown. A table that cannot be read counts 0 */
static uint64_t vd_deleted(Vdb *d, VReg *r, VrDb *b, VrTab *t) {
    char e[300]; uint64_t rows = 0, bytes = 0; int some = 0;
    if (!t->nseg || vr_segs(r, t, e, sizeof e)) return 0;
    for (uint32_t z = 0; z < t->nseg; z++) {
        const W5Seg *s = &t->seg[z];
        some |= s->flags == 1;
        if (s->flags) continue;
        bytes += s->len; if (!s->group) rows += s->nrows;
    }
    if (!some || !rows) return 0;
    const int64_t n = vd_shown(d, r, b, t, e, sizeof e);
    return n < 0 || (uint64_t)n >= rows ? 0 : (uint64_t)((double)bytes * ((double)(rows - (uint64_t)n) / (double)rows));
}
int vdb_state(Vdb *d, WJBuf *o, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (rg_need(d, NULL, NULL, RG_ANY, err, errlen)) return VU_E_PERM;
    const int rfd = vt_readers(d->file);                             /* tables are opened below: nothing they need is wiped meanwhile */
    VReg *r = vr_look(d->file, err, errlen);
    if (!r) { if (rfd >= 0) v9_close_fd(rfd); return vu_classify(0, err); }
    uint64_t live = 0, wait = 0, nt = 0, gone = 0;
    int rc = VU_OK;
    for (uint32_t k = 0; k < r->ndb && !rc; k++) if (!(rc = vr_db_in(r, &r->db[k], err, errlen))) for (uint32_t q = 0; q < r->db[k].nt; q++) { live += r->db[k].t[q].live; nt += r->db[k].t[q].parent == VR_NONE; gone += vd_deleted(d, r, &r->db[k], &r->db[k].t[q]); }
    for (uint32_t k = 0; k < r->ngone; k++) if (!vt_wiped(r->fd, &r->gone[k])) wait += r->gone[k].len;
    if (!rc) vu_f(o, "{\"bytes\":%llu,\"live\":%llu,\"dead\":%llu,\"waiting\":%llu,\"wal\":%llu,", VU_U(r->end), VU_U(live), VU_U(r->dead), VU_U(wait), VU_U(r->wal_end));
    if (!rc) vu_f(o, "\"generation\":%llu,\"databases\":%u,\"tables\":%llu,\"deleted\":%llu}", VU_U(r->gen), r->ndb, VU_U(nt), VU_U(gone));
    vr_free(r);
    if (rfd >= 0) v9_close_fd(rfd);
    return rc;
}

/* ---- the companion file: {"vcol.db":1,"file":id,"databases":{id:{"name","note","tables":{id:{"name","version","note"}}}}} */
static int vn_where(Vdb *d, const char *table, char file[33], char db[33], char tab[33], char **dbname, uint64_t *version, char *err, size_t errlen) {
    VrDb *b; VrTab *t; VRules *u;
    VReg *r = vd_look(d, err, errlen);
    int rc = r ? (table ? vd_tab(d, r, table, &b, &t, err, errlen) : vd_use(d, r, &b, err, errlen)) : vu_classify(0, err);
    tab[0] = 0; *version = 0; *dbname = NULL;
    if (!rc) { vd_hex(r->id, file); vd_hex(b->id, db); *dbname = v9_strdup(b->name); }
    if (!rc && table && !(rc = vt_rules(r, t, &u, err, errlen))) { vd_hex(t->id, tab); *version = u->version; }
    vr_free(r);
    return rc;
}
int vdb_note_get(Vdb *d, const char *table, WJBuf *out, int *stale, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (rg_need(d, NULL, NULL, RG_ANY, err, errlen)) return VU_E_PERM;
    if (stale) *stale = 0;
    if (table && rg_shown(d, table, err, errlen)) return VU_E_NOTFOUND;
    char file[33], db[33], tab[33], *dn, *p;
    uint64_t v, n = 0;
    int rc = vn_where(d, table, file, db, tab, &dn, &v, err, errlen);
    free(dn);
    if (rc) return rc;
    for (uint32_t k = d->nnotes; k-- > 0;) {                         /* said in this transaction */
        const VNoted *o = &d->notes[k];
        if (strcmp(o->db, db) || !o->table != !table || (table && strcmp(o->tab, tab))) continue;
        if (o->json) vu_s(out, o->json);
        if (stale && table && o->json) *stale = o->v != v;
        return o->json != NULL;
    }
    V9Stat st;
    p = vu_join(d->file, ".db");
    if (v9_stat(p, &st)) { rc = errno == ENOENT ? 0 : VU_SYS(p); free(p); return rc; }
    uint8_t *text = vd_slurp(p, 256ull << 20, &n, err, errlen);
    free(p);
    if (!text) return vu_classify(0, err);
    WJDoc j; wj_init(&j);
    int64_t x = wj_parse(&j, text, n), b = ov_get(&j, ov_get(&j, x, "databases"), db), ts = ov_get(&j, b, "tables"), o = table ? ov_get(&j, ts, tab) : b, note = ov_get(&j, o, "note");
    if (x < 0 || ov_get(&j, x, "vcol.db") < 0) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s.db: this is no companion file", d->file);
    else if (b < 0) { if (!ov_is(&j, ov_get(&j, x, "file"), file)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "the companion file belongs to another file"); }
    else if (note >= 0) { wj_dump(&j, (uint64_t)note, 0, out); rc = 1; if (stale && table) *stale = vj_int(&j, o, "version", 0) != (int64_t)v; }
    else if (table && o < 0 && ts >= 0) {                            /* the same name, another table */
        uint64_t *kk, *vv; uint32_t m = wj_items(&j, (uint64_t)ts, &kk, &vv);
        for (uint32_t k = 0; k < m; k++) if (ov_is(&j, ov_get(&j, (int64_t)vv[k], "name"), table)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "what the companion file says about '%s' was made for another table of that name", table);
        free(kk); free(vv);
    }
    wj_free(&j); free(text);
    return rc;
}
/* obj[key] = val, with everything else of obj as it is; frees val */
static void vn_put(const WJDoc *j, int64_t obj, const char *key, WJBuf *val, WJBuf *out) {
    WJBuf t = {0};
    if (obj >= 0 && j->node[obj].t == WJ_OBJ) wj_dump(j, (uint64_t)obj, 0, &t); else vu_s(&t, "{}");
    vj_set(t.p, t.n, key, val ? (const char *)val->p : NULL, val ? val->n : 0, out);
    free(t.p);
    if (val) { free(val->p); memset(val, 0, sizeof *val); }
}
static void vn_more(WJBuf *o, const char *key, const char *val, uint64_t n) { WJBuf t = {0}; vj_set(o->p, o->n, key, val, n, &t); free(o->p); *o = t; }
static void vn_text_member(WJBuf *o, const char *key, const char *text) { WJBuf t = {0}; vj_set_text(o->p, o->n, key, text, &t); free(o->p); *o = t; }
static int vdb_note_set_go(Vdb *d, const char *table, const char *json, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (rg_need(d, d->use, table, table ? RG_ALTER : RG_CREATE, err, errlen)) return VU_E_PERM;
    if (d->o.read_only) return vd_only_read(d, err, errlen);
    VNoted o = {0};
    int rc = vd_json_ok(json, err, errlen);
    if (rc) return rc;
    if ((rc = vn_where(d, table, o.file, o.db, o.tab, &o.dn, &o.v, err, errlen))) { free(o.dn); return rc; }
    o.table = (char *)(uintptr_t)table; o.json = (char *)(uintptr_t)json;
    if (d->live) {                                                   /* with the commit */
        o.table = table ? v9_strdup(table) : NULL; o.json = json ? v9_strdup(json) : NULL;
        d->notes = (VNoted *)conv_xrealloc(d->notes, ((size_t)d->nnotes + 1) * sizeof *d->notes);
        d->notes[d->nnotes++] = o;
        return VU_OK;
    }
    rc = vn_set(d, &o, err, errlen);
    free(o.dn);
    return rc;
}
static int vn_set(Vdb *d, const VNoted *o1, char *err, size_t errlen) {
    const char *table = o1->table, *json = o1->json, *file = o1->file, *db = o1->db, *tab = o1->tab, *dn = o1->dn; const uint64_t v = o1->v;
    uint64_t n = 0; int rc = VU_OK;
    char *p = vu_join(d->file, ".db");
    uint8_t *text = NULL;
    W5Lock l = {-1, -1};
    V9Stat st;
    if (lock_name(p, &l, err, errlen)) rc = vu_classify(0, err);
    if (!rc && !v9_stat(p, &st) && !(text = vd_slurp(p, 256ull << 20, &n, err, errlen))) rc = vu_classify(0, err);
    WJDoc j; wj_init(&j);
    int64_t x = text ? wj_parse(&j, text, n) : -1, dbs, b, ts, o;
    if (!rc && text && (x < 0 || ov_get(&j, x, "vcol.db") < 0)) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: this is no companion file", p);
    if (!rc) {
        WJBuf nt = {0}, bt = {0}, tst = {0}, dst = {0}, all = {0}, val = {0};
        dbs = ov_get(&j, x, "databases"); b = ov_get(&j, dbs, db); ts = ov_get(&j, b, "tables"); o = table ? ov_get(&j, ts, tab) : b;
        if (json) wjb_put(&val, json, strlen(json));
        vn_put(&j, o, "note", json ? &val : NULL, &nt);
        if (table) {
            char num[24]; snprintf(num, sizeof num, "%llu", VU_U(v));
            vn_text_member(&nt, "name", table); vn_more(&nt, "version", num, strlen(num));
            if (!json) { free(nt.p); memset(&nt, 0, sizeof nt); vn_put(&j, ts, tab, NULL, &tst); } else vn_put(&j, ts, tab, &nt, &tst);
            vn_put(&j, b, "tables", &tst, &bt);
        } else bt = nt;
        vn_text_member(&bt, "name", dn);
        vn_put(&j, dbs, db, &bt, &dst);
        vn_put(&j, x, "databases", &dst, &all);
        vn_more(&all, "vcol.db", "1", 1); vn_text_member(&all, "file", file);
        VuStage g;
        if (!(rc = vu_stage_open(p, &g, err, errlen))) {
            int fd = v9_open(g.tmp, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0644);
            if (fd < 0 || wall(fd, all.p, all.n, 0)) rc = VU_SYS(g.tmp);
            if (fd >= 0) v9_close_fd(fd);
            if (rc) vu_stage_abort(&g); else rc = vu_commit(&g, VU_REPLACE, NULL, 1, err, errlen);
        }
        free(all.p);
    }
    wj_free(&j); free(text); free(p);
    w5box_unlock(&l);
    return rc;
}
int vdb_note_set(Vdb *d, const char *table, const char *json, char *err, size_t errlen) {
    VLOG_ENTER(d, "Vdb");
    VlogHook c_ = vlog_in(-1, VCOL_SUB_DB, err, errlen);
    int rc_ = vdb_note_set_go(d, table, json, err, errlen);
    VLOG_DONE(c_, rc_, d ? d->file : NULL, 0);
    VLOG_LEAVE(d);
    return rc_;
}

#include "code/file.c"

/* ================================================================ 6. dumps: what all kinds share */

/* ---- a file read byte by byte: plain, gzip or zstd; or a piece of memory */
typedef struct {
    gzFile gz; FILE *zf; ZSTD_DStream *zs; uint8_t *zin; size_t znin, zat, zleft;
    uint8_t *own; const uint8_t *p; uint64_t n, at, total; int end, bad;
    WJBuf *rec; uint64_t max;                                        /* rec: a copy of what is read goes there, up to max bytes */
} CvIn;
#define CV_BUF (1u << 18)
static int cv_open(CvIn *s, const char *path, char *err, size_t errlen) {
    memset(s, 0, sizeof *s);
    uint8_t h[4] = {0};
    FILE *f = v9_fopen(path, "rb");
    if (!f) return VU_SYS(path);
    size_t n = fread(h, 1, 4, f);
    s->own = (uint8_t *)edit_xmalloc(CV_BUF); s->p = s->own; s->max = 64ull << 20;
    if (n == 4 && box_g32(h) == ZSTD_MAGICNUMBER) { rewind(f); s->zf = f; s->zs = ZSTD_createDStream(); s->zin = (uint8_t *)edit_xmalloc(CV_BUF); if (!s->zs) abort(); ZSTD_initDStream(s->zs); return VU_OK; }
    fclose(f);
    if (!(s->gz = gzopen(path, "rbe"))) { free(s->own); s->own = NULL; return VU_SYS(path); }          /* reads what is not gzip as it is */
    return VU_OK;
}
static void cv_mem(CvIn *s, const void *p, uint64_t n) { memset(s, 0, sizeof *s); s->p = (const uint8_t *)p; s->n = n; s->end = 1; }
static void cv_close(CvIn *s) { if (s->gz) gzclose(s->gz); if (s->zf) fclose(s->zf); if (s->zs) ZSTD_freeDStream(s->zs); free(s->zin); free(s->own); memset(s, 0, sizeof *s); }
static int cv_fill(CvIn *s) {                                        /* 1: there is more. What is not used yet stays */
    if (s->end) return 0;
    uint64_t left = s->n - s->at;
    memmove(s->own, s->p + s->at, (size_t)left);
    s->p = s->own; s->at = 0; s->n = left;
    if (s->gz) {
        int k = gzread(s->gz, s->own + left, (unsigned)(CV_BUF - left)), e = 0;
        if (k <= 0) { gzerror(s->gz, &e); s->end = 1; s->bad = k < 0 || (e != Z_OK && e != Z_STREAM_END); return 0; }
        s->n += (uint64_t)k;
    } else for (ZSTD_outBuffer o = {s->own + left, CV_BUF - left, 0}; !o.pos;) {
        if (s->zat == s->znin) { s->zat = 0; s->znin = fread(s->zin, 1, CV_BUF, s->zf); if (!s->znin) { s->end = 1; s->bad = ferror(s->zf) || s->zleft; return 0; } }
        ZSTD_inBuffer i = {s->zin, s->znin, s->zat};
        s->zleft = ZSTD_decompressStream(s->zs, &o, &i);
        s->zat = i.pos;
        if (ZSTD_isError(s->zleft)) { s->end = s->bad = 1; return 0; }
        s->n = left + o.pos;
    }
    return 1;
}
static inline int cv_peek(CvIn *s, uint64_t k) { while (s->at + k >= s->n) if (!cv_fill(s)) return -1; return s->p[s->at + k]; }
static inline int cv_get(CvIn *s) {
    if (s->at >= s->n && !cv_fill(s)) return -1;
    int c = s->p[s->at++];
    s->total++;
    if (s->rec && s->rec->n < s->max) { uint8_t b = (uint8_t)c; wjb_put(s->rec, &b, 1); }
    return c;
}
static int cv_read(CvIn *s, void *out, uint64_t n) { uint8_t *o = (uint8_t *)out; for (uint64_t k = 0; k < n; k++) { int c = cv_get(s); if (c < 0) return -1; o[k] = (uint8_t)c; } return 0; }

/* ---- what a dump becomes. It is read twice: the first time says which types all values fit, the second one stores them */
enum { CV_NULL, CV_TEXT, CV_NUM, CV_BYTES };                          /* a value: none, text, a number as text, bytes */
enum { CC_CAST, CC_LABEL, CC_BYTES, CC_FLOATS, CC_LIST, CC_SKIP, CC_OWN };    /* a column: by vu_cast, one of a list, u1 vectors, f4 vectors, a PostgreSQL array as JSON, not kept, the types of sql/types.c (without rows) */
typedef struct {
    VuField f; int how; char *as, *source; VNames lev; W5Map levmap; WJBuf dflt; char *calc; VNames from;      /* calc, from: a computed column */
    int not_null, tz, may_bool, no_bool, bad, mixed, ident; uint32_t digits, places, maxlen;
    uint64_t nulled, first_null, first_bad;
    VuBuild b; conv_Buf shape;
} CvCol;
typedef struct {
    char *db, *name; CvCol *c; uint32_t n; int form, skip;
    VNames nwant;                                                    /* columns that a primary key makes NOT NULL */
    WJBuf key, uniq, fk, check, note, index, app, named, lost, part;                          /* JSON, the lists without their brackets. named: "name":[columns] of a unique rule, "name":{"foreign":[columns]}. lost: rules that did not fit, as JSON texts. part: the storage of PARTITION BY, JSON */
    uint64_t rows, again, bytes, all, first;                         /* seen in the first and in the second pass; waiting; altogether */
} CvTab;
typedef struct {
    const VdbConvert *o; int kind, pass; Vdb *v; char *db, *deflt;
    CvTab *t; uint32_t nt; VNames dbs;
    struct { char *name; VNames lev; } *en; uint32_t nen;            /* CREATE TYPE .. AS ENUM */
    WJBuf other; uint64_t nother;
    uint64_t batch, max_value, max_tables;
    char *err; size_t errlen;
} Cv;
#define CV_NO(code, ...) vu_fail(c->err, c->errlen, (code), __VA_ARGS__)

static CvTab *cv_tab(Cv *c, const char *name) { for (uint32_t k = 0; k < c->nt; k++) if (!strcmp(c->t[k].name, name) && !strcmp(c->t[k].db, c->db)) return &c->t[k]; return NULL; }
static int cv_wanted(const Cv *c, const char *name) { for (uint32_t k = 0; k < c->o->ntables; k++) if (!strcmp(c->o->tables[k], name)) return 1; return !c->o->ntables; }
static CvTab *cv_new_tab(Cv *c, const char *name) {
    if (c->nt >= c->max_tables) { CV_NO(VU_E_LIMIT, "the dump has more than %llu tables", VU_U(c->max_tables)); return NULL; }
    if (cv_tab(c, name)) { CV_NO(VU_E_DATA, "the dump makes table '%s' twice", name); return NULL; }
    c->t = (CvTab *)conv_xrealloc(c->t, ((size_t)c->nt + 1) * sizeof *c->t);
    CvTab *t = &c->t[c->nt++];
    memset(t, 0, sizeof *t);
    t->db = v9_strdup(c->db); t->name = v9_strdup(name); t->form = VDB_SQL; t->skip = !cv_wanted(c, name);
    vn_add(&c->dbs, c->db);
    return t;
}
static CvCol *cv_new_col(CvTab *t, const char *name, const char *type, int more) {
    t->c = (CvCol *)conv_xrealloc(t->c, ((size_t)t->n + 1) * sizeof *t->c);
    CvCol *k = &t->c[t->n++];
    memset(k, 0, sizeof *k);
    k->f.name = v9_strdup(name); k->f.name_len = (uint32_t)strlen(name); k->f.nullable = 1;
    snprintf(k->f.type, sizeof k->f.type, "%s", type);
    if (!strcmp(type, "datetime")) k->f.unit = more;
    if (!strcmp(type, "decimal")) k->f.places = more;
    return k;
}
static int64_t cv_col(const CvTab *t, const char *name) { for (uint32_t k = 0; k < t->n; k++) if (!strcmp(t->c[k].f.name, name)) return k; return -1; }
static void cv_free(Cv *c) {
    for (uint32_t k = 0; k < c->nt; k++) {
        CvTab *t = &c->t[k];
        for (uint32_t q = 0; q < t->n; q++) { CvCol *x = &t->c[q]; vu_field_free(&x->f); free(x->as); free(x->source); free(x->calc); vnames_free(&x->from); vnames_free(&x->lev); w5map_free(&x->levmap); free(x->dflt.p); vu_build_free(&x->b); free(x->shape.p); }
        free(t->c); vnames_free(&t->nwant); free(t->part.p); free(t->db); free(t->name); free(t->key.p); free(t->uniq.p); free(t->fk.p); free(t->check.p); free(t->note.p); free(t->index.p); free(t->app.p); free(t->named.p); free(t->lost.p);
    }
    for (uint32_t k = 0; k < c->nen; k++) { free(c->en[k].name); vnames_free(&c->en[k].lev); }
    free(c->t); free(c->en); vnames_free(&c->dbs); free(c->other.p); free(c->db); free(c->deflt);
    memset(c, 0, sizeof *c);
}
static void cv_item(WJBuf *b, const char *json, uint64_t n) { if (b->n) vu_s(b, ","); wjb_put(b, json, n); }
static void cv_lost(CvTab *t, const char *what, const char *text, uint64_t n) {      /* a rule that is not carried over: named in the report */
    WJBuf o = {0};
    vu_s(&o, "{\"what\":"); vu_q(&o, what); vu_s(&o, ",\"text\":"); if (n > 2000) n = 2000; if (wj_utf8((const uint8_t *)text, n)) wj_quote((const uint8_t *)text, n, 0, &o); else vu_s(&o, "\"?\""); vu_s(&o, "}");
    cv_item(&t->lost, (const char *)o.p, o.n);
    free(o.p);
}
static void cv_db(Cv *c, const char *name) { char *n = v9_strdup(name); free(c->db); c->db = n; }

/* a PostgreSQL array ({1,2,{..}}, "..", NULL) as a JSON list; the items are numbers when they look like it and num says so */
static int cv_list(const uint8_t *p, uint64_t n, int num, WJBuf *o) {
    uint64_t i = 0; int deep = 0;
    o->n = 0;
    if (n && p[0] == '[') { while (i < n && p[i] != '=') i++; i++; }      /* bounds that do not start at 1 */
    if (i >= n || p[i] != '{') return -1;
    for (; i < n; i++) {
        uint8_t ch = p[i];
        if (ch == '{') { vu_s(o, "["); if (++deep > 16) return -1; }
        else if (ch == '}') { vu_s(o, "]"); if (--deep < 0) return -1; if (!deep) return i + 1 == n ? 0 : -1; }
        else if (ch == ',') vu_s(o, ",");
        else {
            WJBuf w = {0}; int q = ch == '"', bad = 0;
            if (q) i++;
            for (; i < n && (q ? p[i] != '"' : p[i] != ',' && p[i] != '}'); i++) { if (p[i] == '\\') i++; if (i < n) wjb_put(&w, p + i, 1); }
            if (i >= n) bad = 1;
            if (!q) i--;
            double d;
            if (!q && w.n == 4 && ieq(w.p, 4, "null")) vu_s(o, "null");
            else if (!q && num && as_float(w.p, w.n, &d) && isfinite(d) && (w.p[0] == '-' || (w.p[0] >= '0' && w.p[0] <= '9'))) wjb_put(o, w.p, w.n);
            else if (!q && w.n == 1 && num == 2 && (w.p[0] == 't' || w.p[0] == 'f')) vu_s(o, w.p[0] == 't' ? "true" : "false");
            else wj_quote(w.p, w.n, 0, o);
            free(w.p);
            if (bad) return -1;
        }
    }
    return -1;
}
/* a moment with its distance from UTC -> the same moment in UTC */
static int cv_utc(const uint8_t *p, uint64_t n, int unit, WJBuf *o) {
    int64_t off = 0; uint64_t m = n; int ok;
    if (n && (p[n - 1] == 'Z' || p[n - 1] == 'z')) m = n - 1;
    else for (uint64_t k = n; k-- > 11;) if (p[k] == '+' || p[k] == '-') {
        int64_t v[3] = {0, 0, 0}; int z = 0;
        for (uint64_t q = k + 1; q < n; q++) { if (p[q] == ':') { if (++z > 2) return -1; } else if (p[q] < '0' || p[q] > '9') return -1; else v[z] = v[z] * 10 + p[q] - '0'; }
        if (!z && v[0] > 99) { v[1] = v[0] % 100; v[0] /= 100; }     /* +0530 */
        off = (v[0] * 3600 + v[1] * 60 + v[2]) * (p[k] == '-' ? -1 : 1);
        m = k;
        break;
    }
    int u = date_unit(p, m);
    if (u < 0 || u > unit || unit < 6 || unit > 8) return -1;
    int64_t x = w5_parse_datetime(p, m, unit, &ok), per = unit == 6 ? 1 : unit == 7 ? 1000 : 1000000;
    if (!ok || x == INT64_MIN) return -1;
    o->n = 0;
    w5_iso(x - off * per, unit, o);
    return 0;
}
static int cv_unhex(const uint8_t *p, uint64_t n, WJBuf *o) {
    for (uint64_t q = 0; q < n; q++) if (!isxdigit(p[q])) return -1;
    for (uint64_t q = 0; q + 1 < n; q += 2) { uint8_t x = (uint8_t)(hexv(p[q]) << 4 | hexv(p[q + 1])); wjb_put(o, &x, 1); }
    return n % 2 ? -1 : 0;
}
static void cv_level(CvCol *k, const char *text) { if (!k->levmap.n && !k->lev.n) w5map_init(&k->levmap); if (vn_has(&k->lev, text)) return; vn_add(&k->lev, text); w5map_put(&k->levmap, text, strlen(text), NULL); }
static int cv_flush(Cv *c, CvTab *t);
/* one value. In the first pass it is only looked at */
static int cv_cell(Cv *c, CvTab *t, CvCol *k, int kind, const uint8_t *p, uint64_t n) {
    uint64_t row = c->pass == 1 ? t->rows : t->again;
    WJBuf tmp = {0};
    int rc = VU_OK, fits = 1;
    if (k->how == CC_SKIP) return VU_OK;
    if (n > c->max_value) return CV_NO(VU_E_LIMIT, "table '%s', row %llu, column '%s': a value of %llu bytes", t->name, VU_U(row), k->f.name, VU_U(n));
    if (kind == CV_NULL) { if (c->pass == 2) { vu_build_null(&k->b, &k->f); if (k->how == CC_BYTES || k->how == CC_FLOATS) { uint32_t z = 0; conv_put(&k->shape, &z, 4); } } return VU_OK; }
    t->bytes += c->pass == 2 ? n + 8 : 0;
    if (k->mixed && k->bad && c->pass == 2) {                        /* SQLite: values of any type in one column */
        double d;
        if (kind == CV_BYTES) { vu_s(&tmp, "{\"$b64\":"); b64(p, n, &tmp); vu_s(&tmp, "}"); }
        else if (kind == CV_NUM && as_float(p, n, &d) && isfinite(d) && n && p[0] != '+' && p[0] != '.') wjb_put(&tmp, p, n);
        else if (wj_utf8(p, n)) wj_quote(p, n, 0, &tmp);
        else rc = CV_NO(VU_E_DATA, "table '%s', row %llu, column '%s': the text is not UTF-8", t->name, VU_U(row), k->f.name);
        if (!rc && vu_build_put(&k->b, &k->f, tmp.p, tmp.n)) rc = CV_NO(VU_E_DATA, "table '%s', row %llu, column '%s': a value that cannot be kept", t->name, VU_U(row), k->f.name);
        goto out;
    }
    if (k->how == CC_BYTES) {
        if (kind != CV_BYTES && c->kind == VDB_POSTGRES && n >= 2 && p[0] == '\\' && p[1] == 'x') {
            fits = !cv_unhex(p + 2, n - 2, &tmp);
            p = tmp.p; n = tmp.n;
        }
        if (n > UINT32_MAX) return CV_NO(VU_E_LIMIT, "a value of more than 4 GiB");
        if (fits && c->pass == 2) { uint32_t len = (uint32_t)n; conv_put(&k->b.data, p, n); conv_put(&k->shape, &len, 4); putc_(&k->b.valid, 1); k->b.rows++; }
    } else if (k->how == CC_FLOATS) {
        WJDoc d; wj_init(&d);
        int64_t x = wj_parse(&d, p, n);
        fits = x >= 0 && d.node[x].t == WJ_ARR;
        uint32_t len = fits ? d.node[x].n : 0;
        conv_Buf v = {0};
        for (uint32_t q = 0; q < len && fits; q++) { const WJNode *y = &d.node[x + 1 + q]; float f = y->t == WJ_INT ? (float)y->v.i : (float)y->v.f; fits = y->t == WJ_INT || y->t == WJ_FLOAT; conv_put(&v, &f, 4); }
        if (fits && c->pass == 2) { conv_put(&k->b.data, v.p, v.n); conv_put(&k->shape, &len, 4); putc_(&k->b.valid, 1); k->b.rows++; }
        free(v.p); wj_free(&d);
    } else if (k->how == CC_LABEL) {
        int64_t e = w5map_get(&k->levmap, p, n);
        fits = e >= 0;
        if (fits && c->pass == 2) { uint32_t code = (uint32_t)e; conv_put(&k->b.data, &code, 4); putc_(&k->b.valid, 1); k->b.rows++; }
    } else {
        if (k->how == CC_LIST && !(fits = !cv_list(p, n, k->digits ? (int)k->digits : 0, &tmp))) {}
        else if (k->how == CC_LIST) { p = tmp.p; n = tmp.n; }
        else if (k->tz && !strcmp(k->f.type, "datetime") && !cv_utc(p, n, k->f.unit, &tmp)) { p = tmp.p; n = tmp.n; }
        if (kind == CV_BYTES && !wj_utf8(p, n)) fits = 0;
        if (k->may_bool && !(n == 1 && (*p == '0' || *p == '1'))) k->no_bool = 1;
        if (fits && c->kind == VDB_POSTGRES && !strcmp(k->f.type, "bool") && n == 1 && (*p == 't' || *p == 'f')) { p = (const uint8_t *)(*p == 't' ? "1" : "0"); }
        if (fits && k->mixed && kind == CV_TEXT && strcmp(k->f.type, "text")) fits = 0;      /* '5' in an integer column is a text in SQLite */
        if (fits && k->mixed && kind == CV_NUM && !strcmp(k->f.type, "text")) fits = 0;
        uint8_t v[8];
        if (fits) fits = c->pass == 2 ? !vu_build_put(&k->b, &k->f, p, n) : vu_cast(&k->f, p, n, v) >= 0;
    }
    if (!fits) {
        int date = !strcmp(k->f.type, "datetime") && (ieq(p, n, "infinity") || ieq(p, n, "-infinity") || (n >= 10 && (!memcmp(p, "0000-", 5) || !memcmp(p + 4, "-00", 3) || !memcmp(p + 7, "-00", 3))));
        if (c->o->strict || c->pass == 2) rc = date && !c->o->strict ? VU_OK : CV_NO(VU_E_DATA, "table '%s', row %llu, column '%s': '%.*s' does not fit the type %s", t->name, VU_U(row), k->f.name, (int)(kind == CV_BYTES || !wj_utf8(p, n) ? 0 : n > 60 ? 60 : n), p, k->f.type);
        if (date && !rc) { if (c->pass == 2) vu_build_null(&k->b, &k->f); else if (!k->nulled++) k->first_null = row; }
        else if (!rc) {
            if (!strcmp(k->f.type, "text") && k->how == CC_CAST && !k->mixed) rc = CV_NO(VU_E_DATA, "table '%s', row %llu, column '%s': the text is not UTF-8", t->name, VU_U(row), k->f.name);
            if (!k->bad) k->first_bad = row;
            k->bad = 1;
        }
    }
out:
    free(tmp.p);
    return rc;
}
static int cv_row_done(Cv *c, CvTab *t) {
    if (c->pass == 1) { t->rows++; return VU_OK; }
    t->again++;
    if (!(t->again & 16383) && v9_step(t->again, t->rows)) return CV_NO(VU_E_OTHER, "stopped");
    return t->again - t->first >= c->batch || t->bytes >= (64ull << 20) ? cv_flush(c, t) : VU_OK;
}
static void cv_in(CvCol *k, uint64_t rows, W5In *o, W5Keep *keep) {
    VuBuild b = k->b;
    if (k->how == CC_CAST || k->how == CC_LIST) { vu_build_done(&k->b, &k->f, o, keep); return; }
    memset(&k->b, 0, sizeof k->b);
    memset(o, 0, sizeof *o);
    if (k->how == CC_OWN) { vu_build_free(&b); so_empty(&k->f, o, keep); return; }
    o->name = (const uint8_t *)kdup(keep, k->f.name, k->f.name_len); o->name_len = k->f.name_len; o->rows = rows;
    const void *data = edit_kept(keep, b.data.p ? b.data.p : (uint8_t *)edit_xcalloc(8));
    const uint8_t *valid = b.valid.p ? (const uint8_t *)edit_kept(keep, b.valid.p) : NULL;
    free(b.ends.p);
    if (b.nulls) o->valid = valid;
    if (k->how == CC_LABEL) {
        uint64_t *ends = (uint64_t *)kalloc(keep, ((size_t)k->lev.n + 1) * 8), at = 0;
        WJBuf t = {0};
        for (uint32_t q = 0; q < k->lev.n; q++) { vu_s(&t, k->lev.c[q]); at += strlen(k->lev.c[q]); ends[q] = at; }
        o->kind = W5I_LABELS; o->ordered = k->f.type[0] == 'o'; o->codes = (const uint32_t *)data; o->nlevels = k->lev.n; o->lends = ends; o->lbytes = (const uint8_t *)edit_kept(keep, t.p ? t.p : (uint8_t *)edit_xcalloc(1));
        return;
    }
    o->kind = W5I_ARRAY; o->arr.code = 0xE4; o->arr.ek = k->how == CC_BYTES ? 'u' : 'f'; o->arr.ew = k->how == CC_BYTES ? 1 : 4; o->arr.data = data; o->arr.ndim = 1;
    o->arr.shapes = (const uint32_t *)edit_kept(keep, k->shape.p ? k->shape.p : (uint8_t *)edit_xcalloc(4));
    memset(&k->shape, 0, sizeof k->shape);
}
static int cv_cols(CvTab *t, uint64_t rows, W5In *in, W5Keep *keep) { uint32_t n = 0; for (uint32_t k = 0; k < t->n; k++) if (t->c[k].how != CC_SKIP) cv_in(&t->c[k], rows, &in[n++], keep); return (int)n; }
static int cv_flush(Cv *c, CvTab *t) {
    uint64_t rows = t->again - t->first;
    if (!rows || t->skip) return VU_OK;
    W5Keep keep = {0};
    W5In *in = (W5In *)edit_xcalloc(((size_t)t->n + 1) * sizeof *in);
    W5Op op = {.op = W5OP_APPEND, .in = in, .ncols = (uint32_t)cv_cols(t, rows, in, &keep)};
    int rc = vdb_use(c->v, t->db, c->err, c->errlen);
    if (!rc) rc = vdb_change(c->v, t->name, &op, 1, c->err, c->errlen);
    w5b_keep_free(&keep); free(in);
    t->first = t->again; t->all += t->bytes; t->bytes = 0;
    return rc;
}
/* between the passes: every column gets the type all its values fit, and the tables are made */
static int cv_make(Cv *c) {
    int rc = VU_OK;
    for (uint32_t k = 0; k < c->dbs.n && !rc; k++) if ((rc = vdb_db_create(c->v, c->dbs.c[k], NULL, c->err, c->errlen)) == VU_E_EXISTS) rc = VU_OK;
    for (uint32_t k = 0; k < c->nt && !rc; k++) {
        CvTab *t = &c->t[k];
        if (t->skip) continue;
        if (!t->n) { t->skip = 1; cv_lost(t, "a table without columns", t->name, strlen(t->name)); continue; }
        for (uint32_t q = 0; q < t->n; q++) {
            CvCol *x = &t->c[q];
            if (x->may_bool && !x->no_bool && t->rows) { snprintf(x->f.type, sizeof x->f.type, "bool"); x->bad = 0; }
            if (x->bad) {
                if (!x->source) x->source = v9_strdup(x->f.type);
                snprintf(x->f.type, sizeof x->f.type, "%s", x->mixed ? "json" : "text");
                if (x->how == CC_BYTES || x->how == CC_FLOATS || x->how == CC_LABEL || x->how == CC_LIST) x->how = CC_CAST;
                free(x->as); x->as = v9_strdup(x->mixed ? "any" : "text");
                x->dflt.n = 0;
            }
        }
        W5Keep keep = {0};
        W5In *in = (W5In *)edit_xcalloc(((size_t)t->n + 1) * sizeof *in);
        VdbTable n = {.name = t->name, .cols = in, .ncols = (uint32_t)cv_cols(t, 0, in, &keep), .storage = t->rows < 65536 ? "{\"layout\":\"contiguous\"}" : "{\"layout\":\"chunked\"}"};
        n.block.form = t->form; n.block.outer = t->form == VDB_SQL ? VDB_TABLE : VDB_STREAM; n.block.inner = VDB_BOTH;
        if (!(rc = vdb_use(c->v, t->db, c->err, c->errlen))) rc = vdb_create(c->v, &n, c->err, c->errlen);
        w5b_keep_free(&keep); free(in);
    }
    return rc;
}
static void cv_body(const CvTab *t, int keys, int foreign, int checks, WJBuf *o) {
    int any = 0;
    vu_s(o, "{\"columns\":{");
    for (uint32_t q = 0; q < t->n; q++) {
        const CvCol *x = &t->c[q];
        WJBuf m = {0};
        if (x->how == CC_SKIP) continue;
        if (x->not_null && !x->nulled) vu_s(&m, ",\"not_null\":true");
        if (x->ident && (x->f.type[0] == 'i' || x->f.type[0] == 'u')) vu_s(&m, ",\"identity\":true");
        if (x->dflt.n) { vu_s(&m, ",\"default\":"); wjb_put(&m, x->dflt.p, x->dflt.n); }
        if (x->calc) { vu_s(&m, ",\"computed\":{\"as\":"); vu_q(&m, x->calc); vu_s(&m, ",\"from\":["); for (uint32_t z = 0; z < x->from.n; z++) { if (z) vu_s(&m, ","); vu_q(&m, x->from.c[z]); } vu_s(&m, "]}"); }
        if (x->as) { vu_s(&m, ",\"as\":"); vu_q(&m, x->as); }
        if (x->digits && x->as && !strcmp(x->as, "decimal")) vu_f(&m, ",\"digits\":%u,\"places\":%u", x->digits, x->places);
        if (x->source) { vu_s(&m, ",\"source\":"); vu_q(&m, x->source); }
        if (x->lev.n && x->how == CC_LABEL) { vu_s(&m, ",\"ordered\":true,\"values\":["); for (uint32_t z = 0; z < x->lev.n; z++) { if (z) vu_s(&m, ","); vu_q(&m, x->lev.c[z]); } vu_s(&m, "]"); }
        if (m.n) { if (any++) vu_s(o, ","); vu_q(o, x->f.name); vu_s(o, ":{"); wjb_put(o, m.p + 1, m.n - 1); vu_s(o, "}"); }
        free(m.p);
    }
    vu_s(o, "}");
    if (keys && t->key.n) { vu_s(o, ",\"key\":"); wjb_put(o, t->key.p, t->key.n); }
    if (keys && t->uniq.n) { vu_s(o, ",\"unique\":["); wjb_put(o, t->uniq.p, t->uniq.n); vu_s(o, "]"); }
    if (foreign && t->fk.n) { vu_s(o, ",\"foreign\":["); wjb_put(o, t->fk.p, t->fk.n); vu_s(o, "]"); }
    if (checks && t->check.n) { vu_s(o, ",\"checks\":["); wjb_put(o, t->check.p, t->check.n); vu_s(o, "]"); }
    if (t->index.n || t->app.n) { vu_s(o, ",\"app\":{"); wjb_put(o, t->app.p, t->app.n); if (t->index.n) { vu_s(o, t->app.n ? ",\"indexes\":[" : "\"indexes\":["); wjb_put(o, t->index.p, t->index.n); vu_s(o, "]"); } vu_s(o, "}"); }
    vu_s(o, "}");
}
static int cv_rules(Cv *c) {                                         /* when all rows are in: the rules are tested on them */
    int rc = VU_OK;
    for (uint32_t k = 0; k < c->nt && !rc; k++) if (!c->t[k].skip) rc = cv_flush(c, &c->t[k]);
    for (uint32_t k = 0; k < c->nt && !rc; k++) {
        CvTab *t = &c->t[k];
        if (t->skip) continue;
        if (t->rows != t->again) { rc = CV_NO(VU_E_CONFLICT, "table '%s': the dump changed while it was read", t->name); break; }
        if ((rc = vdb_use(c->v, t->db, c->err, c->errlen))) break;
        if (t->all > 0 && t->all < (512ull << 20) && t->again > c->batch) rc = vdb_fold(c->v, t->name, c->o->w, c->err, c->errlen);
        static const int with[][3] = {{1, 1, 1}, {1, 0, 1}, {1, 1, 0}, {0, 1, 1}, {1, 0, 0}, {0, 0, 1}, {0, 0, 0}};      /* keys, foreign keys, checks: as many as hold */
        for (int z = 0; z < 7 && !rc; z++) {
            WJBuf b = {0};
            char why[300] = "";
            cv_body(t, with[z][0], with[z][1], with[z][2], &b);
            VdbBlock n = {.form = t->form, .outer = t->form == VDB_SQL ? VDB_TABLE : VDB_STREAM, .inner = VDB_BOTH, .body = (char *)b.p, .len = b.n};
            int bad = vdb_alter(c->v, t->name, &n, 0, why, sizeof why);
            free(b.p);
            if (!bad) break;
            if (c->o->strict || z == 6 || bad == VU_E_IO || bad == VU_E_BUSY || bad == VU_E_FULL) { rc = CV_NO(bad, "table '%s': %.250s", t->name, why); break; }
            cv_lost(t, "a rule that the rows or the format do not allow", why, strlen(why));
        }
        if (!rc && t->note.n) {
            WJBuf b = {0};
            vu_s(&b, "{"); wjb_put(&b, t->note.p, t->note.n); vu_s(&b, "}"); wjb_put(&b, "", 1);
            rc = vdb_note_set(c->v, t->name, (const char *)b.p, c->err, c->errlen);
            free(b.p);
        }
    }
    return rc;
}
static void cv_report(const Cv *c, WJBuf *o) {
    static const char *const kind[] = {"auto", "postgres", "mysql", "sqlite", "mongodb", "redis"};
    vu_s(o, "{\"kind\":"); vu_q(o, kind[c->kind]); vu_s(o, ",\"tables\":[");
    for (uint32_t k = 0; k < c->nt; k++) {
        const CvTab *t = &c->t[k];
        vu_s(o, k ? ",{\"database\":" : "{\"database\":"); vu_q(o, t->db); vu_s(o, ",\"table\":"); vu_q(o, t->name);
        vu_f(o, ",\"rows_read\":%llu,\"rows_written\":%llu,\"skipped\":%s,\"changed\":[", VU_U(t->rows), VU_U(t->skip ? 0 : t->again), t->skip ? "true" : "false");
        int any = 0;
        for (uint32_t q = 0; q < t->n; q++) {
            const CvCol *x = &t->c[q];
            if (x->nulled) { vu_s(o, any++ ? ",{\"column\":" : "{\"column\":"); vu_q(o, x->f.name); vu_f(o, ",\"what\":\"dates that do not exist became null\",\"count\":%llu,\"first_row\":%llu}", VU_U(x->nulled), VU_U(x->first_null)); }
            if (x->bad) { vu_s(o, any++ ? ",{\"column\":" : "{\"column\":"); vu_q(o, x->f.name); vu_s(o, ",\"what\":\"not all values fit the type\",\"from\":"); vu_q(o, x->source ? x->source : "?"); vu_s(o, ",\"to\":"); vu_q(o, x->f.type); vu_f(o, ",\"first_row\":%llu}", VU_U(x->first_bad)); }
            if (x->how == CC_SKIP) { vu_s(o, any++ ? ",{\"column\":" : "{\"column\":"); vu_q(o, x->f.name); vu_s(o, ",\"what\":\"a computed column: its rule and values are not kept\"}"); }
        }
        vu_s(o, "],\"not_carried_over\":["); if (t->lost.n) wjb_put(o, t->lost.p, t->lost.n); vu_s(o, "]}");
    }
    vu_f(o, "],\"other_statements\":%llu}", VU_U(c->nother));
}
static int cv_write_file(const char *path, const void *p, uint64_t n, char *err, size_t errlen) {
    int fd = v9_open(path, (O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC) | O_BINARY, 0644), rc = VU_OK;
    if (fd < 0 || wall(fd, p, n, 0)) rc = VU_SYS(path);
    if (fd >= 0) v9_close_fd(fd);
    return rc;
}

/* ---- the way out: tables as their rows, in batches */
typedef struct { const char *name; VuSchema c; const VRules *r; uint32_t no; int64_t rows; } CvOutTab;
typedef struct { Vdb *v; VReg *r; VrDb *b; const VdbConvert *o; int kind; FILE *f; WJBuf lost; uint64_t changed; char *err; size_t errlen; } CvOut;
typedef int (*CvRows)(void *ctx, const W5In *in, uint32_t n, uint64_t rows);
static int cv_rows(CvOut *c, VrTab *t, CvRows fn, void *ctx) {       /* of the table, or of all its partitions */
    char *err = c->err; size_t errlen = c->errlen;
    int rc = VU_OK;
    for (uint32_t k = 0; k < c->b->nt && !rc; k++) {
        VrTab *q = &c->b->t[k];
        if (vt_root(q) != t->no || !q->nseg) continue;
        W5Many *s = vt_open_tab(c->v->file, c->r, c->b, q, err, errlen);
        if (!s) return vu_classify(0, err);
        uint32_t n = w5set_ncols(s), *all = (uint32_t *)edit_xmalloc(((size_t)n + 1) * 4);
        for (uint32_t z = 0; z < n; z++) all[z] = z;
        uint64_t step = c->o->batch_rows ? c->o->batch_rows : 16384;
        for (uint64_t at = 0; at < s->rows && !rc; at += step) {
            VRows v;
            if (vt_rows_get(s, all, n, NULL, at, s->rows - at < step ? s->rows - at : step, &v, err, errlen)) { rc = vu_classify(0, err); break; }
            rc = fn(ctx, v.in, v.n, v.rows);
            vt_rows_free(&v);
            if (!rc && v9_step(at + step < s->rows ? at + step : s->rows, s->rows)) rc = vu_fail(err, errlen, VU_E_OTHER, "stopped");
        }
        free(all);
        w5set_close(s);
    }
    return rc;
}
static void cv_out_lost(CvOut *c, const char *table, const char *what, const char *detail) {
    WJBuf o = {0};
    vu_s(&o, "{\"table\":"); vu_q(&o, table); vu_s(&o, ",\"what\":"); vu_q(&o, what); vu_s(&o, ",\"detail\":"); vu_q(&o, detail); vu_s(&o, "}");
    cv_item(&c->lost, (const char *)o.p, o.n);
    free(o.p);
}
static const VrCol *cv_rule_col(const VRules *r, const char *name) { for (uint32_t k = 0; k < r->ncol; k++) if (!strcmp(r->col[k].name, name)) return &r->col[k]; return NULL; }
static char *cv_rule_text(const VRules *r, const char *name, const char *key) { int64_t c = ov_get(&r->d, ov_get(&r->d, r->root, "columns"), name); return vj_dup(&r->d, ov_get(&r->d, c, key)); }

#include "exec/exec.c"
#include "nosql/nosql.c"
#include "sql/sql.c"
#include "sql/sqlite.c"
#include "sql/query.c"
#include "nosql/doc.c"
#include "nosql/keys.c"

/* ================================================================ 7. import and export */

static int cv_sniff(const char *path, int *kind, char *err, size_t errlen) {      /* from the first bytes, the name helps */
    char **f, e[200], *p; uint32_t n;
    if (!vu_names(path, &f, &n, e, sizeof e)) {
        int aof = 0, pg = 0;
        for (uint32_t k = 0; k < n; k++) { aof |= strstr(f[k], ".aof") != NULL; pg |= !strcmp(f[k], "toc.dat"); free(f[k]); }
        free(f);
        if (pg) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: a dump in the folder format of PostgreSQL. As text it can be read: pg_restore -f out.sql %s", path, path);
        if (aof) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: name the .aof file to read, not the folder", path);
        *kind = VDB_MONGO;
        return VU_OK;
    }
    CvIn in;
    WJBuf b = {0};
    int rc = cv_open(&in, path, err, errlen), c;
    if (rc) return rc;
    while (b.n < 16384 && (c = cv_get(&in)) >= 0) { uint8_t x = (uint8_t)c; wjb_put(&b, &x, 1); }
    cv_close(&in);
    uint64_t at = 0, len = b.n;
    for (uint64_t k = 0; k < len; k++) if (!b.p[k]) b.p[k] = 1;      /* so that strstr sees all of it */
    wjb_put(&b, "", 1);
    p = (char *)b.p;
    if (len >= 3 && !memcmp(p, "\xEF\xBB\xBF", 3)) at = 3;
    while (at < len && isspace((uint8_t)p[at])) at++;
    *kind = VDB_AUTO;
    if (!strncmp(p, "PGDMP", 5)) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: a dump in the custom format of PostgreSQL. As text it can be read: pg_restore -f out.sql %s", path, path);
    else if (!strncmp(p, "SQLite format 3", 15)) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: a SQLite database file. Its dump can be read: sqlite3 %s .dump > out.sql", path, path);
    else if (!strncmp(p, "REDIS0", 6)) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: an RDB file. An append-only file can be read, made with aof-use-rdb-preamble set to no", path);
    else if (len >= 4 && box_g32(b.p) == 0x8199E26Du) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: an archive of mongodump. A folder can be read: mongodump --out, or mongorestore the archive first", path);
    else if (mg_ends(path, ".bson") || mg_ends(path, ".bson.gz")) *kind = VDB_MONGO;
    else if ((p[0] == '*' && isdigit((uint8_t)p[1])) || !strncmp(p, "#TS:", 4)) *kind = VDB_REDIS;
    else if (p[at] == '{' || p[at] == '[') *kind = VDB_MONGO;
    else if (strstr(p, "PostgreSQL database") || strstr(p, "SET client_encoding") || strstr(p, "FROM stdin;")) *kind = VDB_POSTGRES;
    else if (strstr(p, "MySQL dump") || strstr(p, "MariaDB dump") || strstr(p, "SET NAMES") || strstr(p, "ENGINE=")) *kind = VDB_MYSQL;
    else if (strstr(p, "PRAGMA ") || strstr(p, "BEGIN TRANSACTION")) *kind = VDB_SQLITE;
    else rc = vu_fail(err, errlen, VU_E_ARG, "%s: which database is this dump from? The kind has to be given", path);
    free(b.p);
    return rc;
}
static void cv_sweep(const char *tmp) { static const char *const e[] = {".db", ".db.lock"}; tmp_beside(tmp); for (size_t k = 0; k < sizeof e / sizeof *e; k++) { char *p = vu_join(tmp, e[k]); v9_unlink(p); free(p); } }
static int cv_pass(Cv *c, const char *path, Rd *r, int pass) { c->pass = pass; return c->kind == VDB_REDIS ? rd_pass(r) : c->kind == VDB_MONGO ? mg_pass(c, path) : sq_pass(c, path); }
static int cv_notes(Cv *c, Vdb *to) {                                /* what stands beside the temporary file */
    int rc = VU_OK;
    for (uint32_t k = 0; k < c->nt && !rc; k++) {
        WJBuf n = {0}; char e[200];
        if (c->t[k].skip || !c->t[k].note.n) continue;
        if (!(rc = vdb_use(c->v, c->t[k].db, c->err, c->errlen)) && !(rc = vdb_use(to, c->t[k].db, c->err, c->errlen)) && vdb_note_get(c->v, c->t[k].name, &n, NULL, e, sizeof e) == 1) { wjb_put(&n, "", 1); rc = vdb_note_set(to, c->t[k].name, (const char *)n.p, c->err, c->errlen); }
        free(n.p);
    }
    return rc;
}
static int cv_files(const Cv *c, const char *dst, const WJBuf *rep, char *err, size_t errlen) {      /* dst.import/: a further import gets a number of its own */
    char *dir = vu_join(dst, ".import"), name[40], *p = NULL;
    V9Stat st;
    int rc = vu_mkdirs(dir, err, errlen);
    uint32_t no = 1;
    for (; !rc; no++) { if (no == 1) snprintf(name, sizeof name, "report.json"); else snprintf(name, sizeof name, "report-%u.json", no); free(p); p = vu_path(dir, name); if (v9_stat(p, &st)) break; }
    if (!rc) rc = cv_write_file(p, rep->p, rep->n, err, errlen);
    if (!rc && c->other.n) { if (no == 1) snprintf(name, sizeof name, "other.sql"); else snprintf(name, sizeof name, "other-%u.sql", no); free(p); p = vu_path(dir, name); rc = cv_write_file(p, c->other.p, c->other.n, err, errlen); }
    free(p); free(dir);
    return rc;
}
static int vdb_import_go(const char *dump, const char *dst, const VdbConvert *o, WJBuf *report, char *err, size_t errlen) {
    static const VdbConvert none;
    VU_ERR;
    vt_code = 0;
    if (!dump || !*dump || !dst || !*dst || vt_is(dst)) return vu_fail(err, errlen, VU_E_ARG, "which dump, and into which file?");
    if (!o) o = &none;
    if (o->kind < VDB_AUTO || o->kind > VDB_REDIS) return vu_fail(err, errlen, VU_E_ARG, "there is no such kind of dump");
    Cv c = {.o = o, .kind = o->kind, .err = err, .errlen = errlen};
    c.batch = o->batch_rows ? o->batch_rows : 65536; c.max_value = o->max_value ? o->max_value : 1ull << 30; c.max_tables = o->max_tables ? o->max_tables : 100000;
    if (c.batch > 1u << 24) c.batch = 1u << 24;
    V9Stat st;
    char *beside = vu_join(dst, ".db");
    int there = !v9_stat(dst, &st), kind = VDB_AUTO, rc = cv_sniff(dump, &kind, err, errlen), staged = 0, moved = 0;
    Rd r; rd_init(&r, &c);
    VuStage g; Vdb *to = NULL;
    memset(&g, 0, sizeof g);
    if (rc == VU_E_ARG && c.kind) { rc = VU_OK; err[0] = 0; } else if (!rc && !c.kind) c.kind = kind;      /* what was given counts more than what it looks like */
    if (!rc && there && !vr_is(dst)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists, and is no database file", dst);
    if (!rc && !there && !v9_stat(beside, &st)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it belongs to a file that is gone", beside);
    if (!rc) {
        if (o->target || o->database) c.deflt = v9_strdup(o->target ? o->target : o->database);
        else {                                                       /* shop.sql.gz -> shop */
            char *d = v9_strdup(dump); size_t n = strlen(d);
            while (n > 1 && d[n - 1] == '/') d[--n] = 0;
            if (mg_ends(d, ".gz")) d[n - 3] = 0; else if (mg_ends(d, ".zst")) d[n - 4] = 0;
            c.deflt = vd_stem(d);
            free(d);
        }
        rc = vr_name_ok(c.deflt, err, errlen);
    }
    if (!rc && c.kind == VDB_REDIS) rc = rd_read(&r, dump);
    if (!rc) rc = cv_pass(&c, dump, &r, 1);
    if (!rc && !c.nt) rc = vu_fail(err, errlen, VU_E_DATA, "%s: there is no table in it", dump);
    if (!rc && o->target && c.dbs.n > 1) rc = vu_fail(err, errlen, VU_E_ARG, "%s: it holds %u databases, one name is not enough for them", dump, c.dbs.n);
    if (!rc && !(rc = vu_stage_open(dst, &g, err, errlen))) {
        staged = 1;
        VdbOpt vo = {.durability = VDB_NORMAL};                      /* the file is flushed as a whole at the end */
        if (!(rc = vdb_init(g.tmp, c.dbs.c[0], err, errlen))) rc = vdb_open(g.tmp, &vo, &c.v, err, errlen);
        if (!rc) rc = cv_make(&c);
        if (!rc) rc = cv_pass(&c, dump, &r, 2);
        if (!rc) rc = cv_rules(&c);
        if (!rc && o->target && strcmp(c.dbs.c[0], o->target) && !(rc = vdb_db_rename(c.v, c.dbs.c[0], o->target, err, errlen))) { free(c.dbs.c[0]); c.dbs.c[0] = v9_strdup(o->target); for (uint32_t k = 0; k < c.nt; k++) { free(c.t[k].db); c.t[k].db = v9_strdup(o->target); } }
        if (!rc) rc = vdb_checkpoint(c.v, err, errlen);
    }
    if (!rc && there) {                                              /* as further databases, in one commit */
        VdbOpt vo = {0};
        if (!(rc = vdb_open(dst, &vo, &to, err, errlen))) rc = vd_attach(to, g.tmp, (const char *const *)c.dbs.c, (const char *const *)c.dbs.c, c.dbs.n, err, errlen);
        if (!rc) rc = cv_notes(&c, to);
        if (to) { char e[200]; int bad = vdb_close(to, rc ? e : err, rc ? sizeof e : errlen); if (!rc) rc = bad; }
    }
    if (c.v) { char e[200]; vdb_close(c.v, e, sizeof e); c.v = NULL; }
    if (!rc && !there) {
        char *d = vu_join(g.tmp, ".db"), *tmp = v9_strdup(g.tmp);
        if (!v9_stat(d, &st)) { if (v9_rename_replace(d, beside)) rc = VU_SYS(beside); else moved = 1; }
        if (!rc) { rc = vu_stage_commit(&g, VU_CREATE, NULL, err, errlen); staged = 0; cv_sweep(tmp); }      /* takes the temporary name away, also when it fails */
        if (rc && moved) v9_unlink(beside);
        free(d); free(tmp);
    }
    if (staged) { cv_sweep(g.tmp); vu_stage_abort(&g); }
    if (!rc) {
        WJBuf rep = {0};
        cv_report(&c, &rep);
        if (report) wjb_put(report, rep.p, rep.n);
        rc = cv_files(&c, dst, &rep, err, errlen);                   /* the data is in: only its report could be missing */
        free(rep.p);
    }
    rd_free(&r); cv_free(&c); free(beside);
    vt_code = 0;
    return rc;
}
int vdb_import(const char *dump, const char *dst, const VdbConvert *o, WJBuf *report, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_IMPORT, VCOL_SUB_IMPORT, err, errlen);
    int rc_ = vcol_name_free(dst, err, errlen);
    if (!rc_ && dump && *dump && dst && *dst && !vt_is(dst) && sqd_is(dump)) {      /* the database file itself: its text first */
        VdbConvert x; char *tmp = tmp_name(dst, "sql"), *name = vd_stem(dump); if (o) x = *o; else memset(&x, 0, sizeof x);
        if (x.kind != VDB_AUTO && x.kind != VDB_SQLITE) rc_ = vu_fail(err, errlen, VU_E_ARG, "%s: this is a database file of SQLite", dump);
        x.kind = VDB_SQLITE; if (!x.target && !x.database) x.database = name;
        if (!rc_ && !tmp) rc_ = vu_fail(err, errlen, VU_E_IO, "no random bytes");
        if (!rc_) rc_ = sqd_dump(dump, tmp, err, errlen);
        if (!rc_) rc_ = vdb_import_go(tmp, dst, &x, report, err, errlen);
        if (tmp) (void)v9_unlink(tmp);
        free(tmp); free(name);
    } else if (!rc_) rc_ = vdb_import_go(dump, dst, o, report, err, errlen);
    VLOG_DONE(c_, rc_, dst, 0);
    return rc_;
}
static int cv_rmdir(const char *p) {
#ifdef _WIN32
    return RemoveDirectoryA(p) ? 0 : -1;
#else
    return rmdir(p);
#endif
}
/* the rows and columns that are asked for, as a database of one table: own, which is new */
static int cv_part(CvOut *c, const char *src, const VdbConvert *o, const char *own, char *err, size_t errlen) {
    Vdb *d = NULL, *v = NULL;
    VdbOpt ro = {.read_only = 1}, rw = {0};
    VdbBlock rules = {0};
    WJBuf q = {0}; WJDoc j;
    VNames at = {0};
    char *table = NULL, *was = vd_stem(own), e[300] = "";
    int rc = VU_OK, plain = !vr_is(src);
    wj_init(&j);
    if (o->ntables > 1) rc = vu_fail(err, errlen, VU_E_ARG, "conditions, columns and numbers of rows belong to one table: name one");
    if (!rc && plain) { table = vd_stem(src); vn_add(&at, src); }
    else if (!rc && !(rc = vdb_open(src, &ro, &d, err, errlen))) {
        char *db = NULL;
        const char *t = NULL;
        VReg *r = vr_load(src, 0, err, errlen);
        if (!r) rc = vu_classify(0, err);
        for (uint32_t k = 0; !rc && k < r->ndb; k++) {
            if ((rc = vr_db_in(r, &r->db[k], err, errlen))) break;
            if (o->database && strcmp(o->database, r->db[k].name)) continue;
            for (uint32_t z = 0; z < r->db[k].nt && !rc; z++) {
                VrTab *x = &r->db[k].t[z];
                if (x->parent != VR_NONE) continue;
                if ((rc = vr_head(r, x, err, errlen)) || (o->ntables && strcmp(x->name, o->tables[0]))) continue;
                if (t) rc = vu_fail(err, errlen, VU_E_ARG, "conditions, columns and numbers of rows belong to one table, and there are several: name it, and its database");
                t = x->name; db = r->db[k].name;
            }
        }
        if (!rc && !t) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "no such table: %s", o->ntables ? o->tables[0] : "the file has none");
        if (!rc) {
            table = v9_strdup(t);
            if (!(rc = vdb_use(d, db, err, errlen)) && !(rc = vdb_block(d, table, &rules, err, errlen)) && !(rc = vdb_parts(d, table, &q, err, errlen))) {
                int64_t x = q.n ? wj_parse(&j, q.p, q.n) : -1; uint64_t y = (uint64_t)x + 1;
                for (uint32_t k = 0; x >= 0 && j.node[x].t == WJ_ARR && k < j.node[x].n; k++, y = wj_next(&j, y)) { char *m = vj_dup(&j, ov_get(&j, (int64_t)y, "name")); if (m) { char *a = vdb_address(src, db, m); vn_add(&at, a); free(a); } free(m); }
                if (!at.n) { char *a = vdb_address(src, db, table); vn_add(&at, a); free(a); }
            }
        }
        vr_free(r);
    }
    if (d) vdb_close(d, e, sizeof e);
    VuWriteOpt wo = {.mode = VU_CREATE};
    if (!rc) rc = vu_merge((const char *const *)at.c, at.n, own, o->read, &wo, NULL, err, errlen);
    if (!rc) rc = vdb_init(own, NULL, err, errlen);
    if (!rc && !(rc = vdb_open(own, &rw, &v, err, errlen))) {
        if (strcmp(was, table)) rc = vdb_rename(v, was, table, err, errlen);
        if (!rc && rules.body && rules.len > 2) {
            VdbBlock b = {.form = rules.form, .outer = rules.outer, .inner = rules.inner, .body = rules.body, .len = rules.len};
            if (vdb_alter(v, table, &b, 0, e, sizeof e)) { cv_out_lost(c, table, "its keys, checks and defaults: they do not fit the part that was asked for", e); vt_code = 0; }
        }
        vdb_close(v, e, sizeof e);
    }
    vdb_block_free(&rules); vnames_free(&at); wj_free(&j); free(q.p); free(table); free(was);
    return rc;
}
static int vdb_export_go(const char *src, const char *dump, const VdbConvert *o, WJBuf *report, char *err, size_t errlen) {
    static const char *const kinds[] = {"", "postgres", "mysql", "sqlite", "mongodb", "redis"};
    VU_ERR;
    vt_code = 0;
    if (!src || !dump || !*dump || vt_is(src)) return vu_fail(err, errlen, VU_E_ARG, "which file, and into which dump?");
    if (!o || o->kind <= VDB_AUTO || o->kind > VDB_REDIS) return vu_fail(err, errlen, VU_E_ARG, "for which database? The kind has to be given");
    if (may_go(src, VCOL_MAY_READ, err, errlen)) return VU_E_PERM;
    V9Stat st;
    int mongo = o->kind == VDB_MONGO, many = o->kind != VDB_POSTGRES && o->kind != VDB_SQLITE, rc = VU_OK;
    char *own = NULL, *to = v9_strdup(dump), *tmp = NULL;
    size_t n = strlen(to);
    while (n > 1 && to[n - 1] == '/') to[--n] = 0;
    VdbOpt vo = {.read_only = 1};
    Vdb *d = NULL;
    VNames made = {0};
    CvOut c = {.o = o, .kind = o->kind, .err = err, .errlen = errlen};
    if (vcol_name_free(to, err, errlen)) { free(to); return VU_E_ARG; }
    if (!v9_stat(to, &st) && (!o->replace || !V9_ISREG(st.st_mode) || mongo)) rc = vu_fail(err, errlen, VU_E_EXISTS, V9_ISDIR(st.st_mode) ? "%s: it exists already, and a folder is never replaced" : "%s: it exists already", to);
    if (!rc && !(tmp = tmp_name(to, "stage"))) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes");
    if (!rc && o->read) {
        char *x = vu_join(to, "-src");
        own = tmp_name(x, "stage"); free(x);
        rc = own ? cv_part(&c, src, o, own, err, errlen) : vu_fail(err, errlen, VU_E_IO, "no random bytes");
    } else if (!rc && !vr_is(src)) {                                 /* a plain file: a copy of it becomes a database for a moment */
        char *x = vu_join(to, "-src"), *stem = vd_stem(src);
        own = tmp_name(x, "stage");
        rc = own ? vu_copy_as(src, own, VU_CREATE, 0, err, errlen) : vu_fail(err, errlen, VU_E_IO, "no random bytes");
        if (!rc) rc = vdb_init(own, NULL, err, errlen);
        if (!rc) { VdbOpt w = {0}; Vdb *v = NULL; char *was = vd_stem(own); if (!pt_named(src) && !(rc = vdb_open(own, &w, &v, err, errlen))) { if (strcmp(was, stem)) rc = vdb_rename(v, was, stem, err, errlen); char e[200]; vdb_close(v, e, sizeof e); } free(was); }
        free(x); free(stem);
    }
    if (!rc) rc = vdb_open(own ? own : src, &vo, &d, err, errlen);
    if (!rc) rc = vdb_begin(d, 0, err, errlen);                      /* one state of all tables, while others go on */
    if (!rc && !o->read) for (uint32_t z = 0; z < o->ntables && !rc; z++) {      /* a name that is nowhere would give an empty dump */
        int hit = 0;
        for (uint32_t k = 0; k < d->was->ndb && !rc; k++) {
            VrDb *b = &d->was->db[k];
            if ((rc = vr_db_in(d->was, b, err, errlen)) || (o->database && strcmp(o->database, b->name))) continue;
            for (uint32_t q = 0; q < b->nt && !rc; q++) if (b->t[q].parent == VR_NONE && !(rc = vr_head(d->was, &b->t[q], err, errlen))) hit |= !strcmp(b->t[q].name, o->tables[z]);
        }
        if (!rc && !hit) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "no such table: %s", o->tables[z]);
    }
    if (!rc && !o->read && !o->database && !many && d->was->ndb > 1) rc = vu_fail(err, errlen, VU_E_ARG, "the file has %u databases, and such a dump holds one: name it", d->was->ndb);
    if (!rc && mongo) { if (!(rc = vu_mkdirs(tmp, err, errlen))) vn_add(&made, tmp); }
    else if (!rc && !(c.f = v9_fopen(tmp, "wb"))) rc = VU_SYS(tmp);
    if (!rc) {
        const VSnap *was = vt_snap;
        uint32_t found = 0;
        c.v = d; c.r = d->was;
        for (uint32_t k = 0; k < d->was->ndb && !rc; k++) {
            VrDb *b = &d->was->db[k];
            if ((rc = vr_db_in(d->was, b, err, errlen)) || (!o->read && o->database && strcmp(o->database, b->name))) continue;
            found++;
            c.b = b;
            if ((rc = vdb_use(d, b->name, err, errlen))) break;
            vt_snap = &d->snap;
            rc = o->kind == VDB_MONGO || o->kind == VDB_REDIS ? ns_export(&c, b->name, tmp, &made) : sq_export(&c, b->name);
            vt_snap = was;
        }
        if (!rc && !found) rc = o->database ? vu_fail(err, errlen, VU_E_NOTFOUND, "no database '%s'", o->database) : vu_fail(err, errlen, VU_E_NOTFOUND, "the file has no database");
    }
    if (c.f && fclose(c.f) && !rc) rc = VU_SYS(tmp);
    if (!rc && mongo) { if (rename(tmp, to)) rc = VU_SYS(to); else { char *dir = vu_dir_of(to); v9_fsync_dir(dir); free(dir); } }
    if (!rc && !mongo) { VuStage g = {0}; g.tmp = v9_strdup(tmp); g.path = v9_strdup(to); rc = vu_stage_commit(&g, o->replace ? VU_REPLACE : VU_CREATE, NULL, err, errlen); }
    if (rc && mongo) for (uint32_t k = made.n; k-- > 0;) { if (v9_unlink(made.c[k])) cv_rmdir(made.c[k]); }
    if (rc && !mongo && tmp) v9_unlink(tmp);
    if (d) { char e[200]; vdb_close(d, e, sizeof e); }
    if (own) { cv_sweep(own); v9_unlink(own); }
    if (!rc && report) { vu_s(report, "{\"kind\":"); vu_q(report, kinds[o->kind]); vu_s(report, ",\"not_carried_over\":["); if (c.lost.n) wjb_put(report, c.lost.p, c.lost.n); vu_s(report, "]}"); }
    free(c.lost.p); free(own); free(to); free(tmp); vnames_free(&made);
    vt_code = 0;
    return rc;
}
int vdb_export(const char *src, const char *dump, const VdbConvert *o, WJBuf *report, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_EXPORT, VCOL_SUB_EXPORT, err, errlen);
    int rc_ = vdb_export_go(src, dump, o, report, err, errlen);
    VLOG_DONE(c_, rc_, src, 0);
    return rc_;
}

#undef ENTRY
#undef FOOT
#endif
