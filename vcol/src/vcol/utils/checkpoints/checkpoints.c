/* checkpoints.c: see checkpoints.h. To be included by vcol.c after db/tidy.c and before utils/recovery/recovery.c; compiled by itself it is empty. */
#ifndef VCOL_UTILS_INSIDE
typedef int vck_part_of_vcol_c;
#else
#include "checkpoints.h"

#define VCK_HEAD 168
#define VCK_SHA 136
#define VCK_NAME_MOST 4096u
#define VCK_PLACES_MOST (1u << 20)
#define VCK_PIECE (1u << 20)
static const uint32_t vck_dist[3] = {VCOL_OFF_HDR_ECC, VCOL_OFF_META_ECC, VCOL_OFF_DATA_ECC};      /* + vck_more */
/* how much further they stand in this file: 64 bytes in a partition file (vcol.h, VCOL_STAMP_LEN), else 0. -> 0, or -1 */
static int vck_more(int fd, uint32_t *more) {
    uint8_t h[VCOL_HDR_PREFIX_LEN];
    if (fec_read_all(fd, h, sizeof h, 0)) return -1;
    *more = vcol_hdr_prefix_ok(h) ? vcol_hdr_more(h) : 0;
    return 0;
}

char *vck_path(const char *file) { return vu_join(file, ".ckpt"); }
static const char *vck_base(const char *path) {                       /* without the folder */
    const char *b = path;
    for (const char *p = path; *p; p++) {
        if (*p == '/') b = p + 1;
#ifdef _WIN32
        if (*p == '\\') b = p + 1;
#endif
    }
    return b;
}
/* only a name that tmp_name(file, "new") makes: a record must never lead to another file, it may come from anywhere */
static int vck_name_ok(const char *file, const char *name, size_t n) {
    const char *b = vck_base(file);
    size_t l = strlen(b);
    if (n != l + 5 + 16 || memcmp(name, b, l) || memcmp(name + l, ".new-", 5)) return 0;
    for (size_t k = l + 5; k < n; k++) if (!((name[k] >= '0' && name[k] <= '9') || (name[k] >= 'a' && name[k] <= 'f'))) return 0;
    return 1;
}
static void vck_sync_dir(const char *file) { char *d = vu_dir_of(file); v9_fsync_dir(d); free(d); }

/* ================================================================ states */

static int vck_state_fd(const char *file, int fd, VckState *o, char *err, size_t errlen) {
    V9Stat st;
    uint8_t t[72];
    memset(o, 0, sizeof *o);
    if (v9_fstat(fd, &st)) return VU_SYS(file);
    if (!V9_ISREG(st.st_mode)) return vu_fail(err, errlen, VU_E_ARG, "%s: not a file", file);
    o->size = (uint64_t)st.st_size;
    o->db = vr_is(file) > 0;
    o->end = o->db ? vr_end(fd, file) : w5_fec_logical_end_fd(fd, o->size);
    if (o->end < sizeof t || o->end > o->size) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: the file has no finished state at its end", file);
    if (fec_read_all(fd, t, sizeof t, o->end - sizeof t)) return errno ? VU_SYS(file) : vu_fail(err, errlen, VU_E_CORRUPT, "%s: it was cut off while it was read", file);
    if (!memcmp(t, "VCLT", 4) && !memcmp(t + 64, "TRLCVCLV", 8)) o->gen = box_g64(t + 16);
    v9_sha256(t, sizeof t, o->tail);
    return VU_OK;
}
int vck_state(const char *file, VckState *out, char *err, size_t errlen) {
    VU_ERR;
    int fd = v9_open(file, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return VU_SYS(file);
    errno = 0;
    int rc = vck_state_fd(file, fd, out, err, errlen);
    v9_close_fd(fd);
    return rc;
}
int vck_same(const VckState *a, const VckState *b) { return a->end == b->end && a->gen == b->gen && !memcmp(a->tail, b->tail, sizeof a->tail); }

/* ================================================================ writing */

/* n bytes of one file into another, and into the hash */
static int vck_copy(int from, uint64_t at, uint64_t n, int to, uint64_t pos, Sha *sha) {
    uint8_t *b = (uint8_t *)edit_xmalloc(VCK_PIECE);
    int rc = 0;
    while (n && !rc) {
        uint64_t k = n < VCK_PIECE ? n : VCK_PIECE;
        errno = 0;
        if (fec_read_all(from, b, k, at)) { if (!errno) errno = EIO; rc = -1; break; }      /* the end of the file came too early */
        if (sha) sha_update(sha, b, k);
        if (wall(to, b, k, pos)) rc = -1;
        at += k; pos += k; n -= k;
    }
    int e = errno;
    free(b);
    errno = e;
    return rc;
}
/* the head as it is hashed: its own hash counts as zero, so it goes first and the rest follows as it is written */
static int vck_write(const char *file, int fd, const char *to, uint8_t head[VCK_HEAD], const uint8_t *mid, uint64_t nmid, uint64_t end, uint64_t kept, char *err, size_t errlen) {
    Sha sha;
    sha_init_big(&sha);
    sha_update(&sha, head, VCK_HEAD);
    sha_update(&sha, mid, nmid);
    int out = v9_open(to, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600);
    int rc = out < 0 || wall(out, mid, nmid, VCK_HEAD) ? VU_SYS(to) : VU_OK;
    if (!rc && kept && vck_copy(fd, end, kept, out, VCK_HEAD + nmid, &sha)) rc = vu_fail(err, errlen, vu_classify(errno, NULL), "%s: its repair bytes could not be kept: %s", file, strerror(errno));
    sha_final(&sha, head + VCK_SHA);
    if (!rc && (wall(out, head, VCK_HEAD, 0) || sys_flush(out))) rc = VU_SYS(to);
    if (out >= 0 && v9_close_fd(out) && !rc) rc = VU_SYS(to);
    return rc;
}
int vck_begin(const char *file, int op, const char *next, const VckPlace *place, uint32_t nplace, char *err, size_t errlen) {
    VU_ERR;
    const char *name = next ? vck_base(next) : NULL;
    size_t nl = name ? strlen(name) : 0;
    if (!file || vt_is(file)) return vu_fail(err, errlen, VU_E_ARG, "a checkpoint is made for a file");
    if (op < VCK_APPEND || op >= VCK_KINDS || (op == VCK_REWRITE) != (name != NULL) || (nplace && !place) || nplace > VCK_PLACES_MOST) return vu_fail(err, errlen, VU_E_ARG, "no such checkpoint");
    if (name && (nl > VCK_NAME_MOST || !vck_name_ok(file, name, nl))) return vu_fail(err, errlen, VU_E_ARG, "%s: not a name for the new file of a rewrite", next);
    Vck old;
    int rc = vck_read(file, &old, err, errlen);
    if (rc < 0) return rc;
    if (rc == VCK_GOOD) { vck_free(&old); return vu_fail(err, errlen, VU_E_CONFLICT, "%s: an earlier change did not end: it has to be recovered first", file); }
    err[0] = 0;
    int fd = v9_open(file, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return VU_SYS(file);
    VckState st;
    uint8_t h[VCK_HEAD] = {0}, *mid = NULL;
    char *to = vu_join(file, ".ckpt"), *tmp = vu_join(file, ".ckpt.new");
    uint64_t pad = (nl + 7) / 8 * 8, nmid = pad + 16ull * nplace, kept = 0;
    errno = 0;
    if ((rc = vck_state_fd(file, fd, &st, err, errlen))) goto out;
    const uint8_t pct = st.db ? 0 : w5_fec_pct(file);
    if (pct && op != VCK_REWRITE && op != VCK_MEND) kept = st.size - st.end;      /* those two leave the repair bytes where they are */
    mid = (uint8_t *)edit_xcalloc(nmid + 1);
    if (nl) memcpy(mid, name, nl);
    for (uint32_t k = 0; k < nplace; k++) { memcpy(mid + pad + 16ull * k, &place[k].off, 8); memcpy(mid + pad + 16ull * k + 8, &place[k].len, 8); }
    {
        const uint16_t one = 1;
        const uint32_t n32 = (uint32_t)nl;
        const uint64_t all = VCK_HEAD + nmid + kept;
        const int64_t now = vu_now_ms();
        uint64_t salt = 0, wal = 0;
        if (st.db) { salt = vr_salt(fd, st.end); if (vt_inside(file) && vt_tx->r) wal = vt_tx->r->wal_end; }
        memcpy(h, "VCK5", 4); memcpy(h + 4, &one, 2); h[6] = (uint8_t)(op | (st.db ? 128 : 0)); h[7] = pct;
        memcpy(h + 8, &all, 8); memcpy(h + 16, &st.end, 8); memcpy(h + 24, &st.size, 8); memcpy(h + 32, &st.gen, 8); memcpy(h + 40, &now, 8); memcpy(h + 48, st.tail, 32);
        memcpy(h + 80, &n32, 4); memcpy(h + 84, &nplace, 4); memcpy(h + 88, &kept, 8); memcpy(h + 120, &salt, 8); memcpy(h + 128, &wal, 8);
        uint32_t more = 0;
        if (!st.db && vck_more(fd, &more)) { rc = VU_SYS(file); goto out; }
        for (int k = 0; k < 3 && !st.db; k++) if (fec_read_all(fd, h + 96 + 8 * k, 8, more + vck_dist[k])) { rc = VU_SYS(file); goto out; }
    }
    if (v9_unlink(tmp) && errno != ENOENT) { rc = VU_SYS(tmp); goto out; }      /* of a process that died here. O_EXCL below: never through a link that somebody put there */
    if ((rc = vck_write(file, fd, tmp, h, mid, nmid, st.end, kept, err, errlen))) { v9_unlink(tmp); goto out; }
    if (v9_rename_replace(tmp, to)) { rc = VU_SYS(to); v9_unlink(tmp); goto out; }
    vck_sync_dir(file);
out:
    v9_close_fd(fd);
    free(to); free(tmp); free(mid);
    return rc;
}

/* ================================================================ reading */

void vck_free(Vck *k) { free(k->next); free(k->place); memset(k, 0, sizeof *k); }

static int vck_parse(const char *file, int fd, uint64_t size, Vck *o) {      /* 1: whole and of this file's name */
    uint8_t h[VCK_HEAD], sum[32], *mid = NULL, *b = NULL;
    int ok = 0;
    if (size < VCK_HEAD || fec_read_all(fd, h, VCK_HEAD, 0) || memcmp(h, "VCK5", 4) || box_g16(h + 4) != 1 || box_g64(h + 8) != size) return 0;
    const uint32_t nl = box_g32(h + 80), np = box_g32(h + 84);
    const uint64_t pad = ((uint64_t)nl + 7) / 8 * 8;
    o->op = h[6] & 127; o->was.db = h[6] >> 7; o->pct = h[7];
    o->was.end = box_g64(h + 16); o->was.size = box_g64(h + 24); o->was.gen = box_g64(h + 32);
    memcpy(&o->time, h + 40, 8); memcpy(o->was.tail, h + 48, 32); memcpy(o->dist, h + 96, 24);
    o->kept = box_g64(h + 88); o->salt = box_g64(h + 120); o->wal_end = box_g64(h + 128);
    if (o->op < VCK_APPEND || o->op >= VCK_KINDS || o->pct > 50 || nl > VCK_NAME_MOST || np > VCK_PLACES_MOST || o->was.end < 72 || o->was.size < o->was.end) return 0;
    if ((o->op == VCK_REWRITE) != (nl != 0) || (o->kept && (o->kept != o->was.size - o->was.end || !o->pct || o->was.db))) return 0;
    const uint64_t nmid = pad + 16ull * np;
    if (nmid > size - VCK_HEAD || o->kept != size - VCK_HEAD - nmid) return 0;
    o->kept_at = VCK_HEAD + nmid;
    memcpy(sum, h + VCK_SHA, 32); memset(h + VCK_SHA, 0, 32);
    mid = (uint8_t *)edit_xmalloc(nmid + 1);
    b = (uint8_t *)edit_xmalloc(VCK_PIECE);
    Sha sha;
    sha_init_big(&sha);
    sha_update(&sha, h, VCK_HEAD);
    int bad = nmid && fec_read_all(fd, mid, nmid, VCK_HEAD);
    if (!bad) sha_update(&sha, mid, nmid);
    for (uint64_t at = o->kept_at; at < size && !bad;) { uint64_t k = size - at < VCK_PIECE ? size - at : VCK_PIECE; bad = fec_read_all(fd, b, k, at); if (!bad) sha_update(&sha, b, k); at += k; }
    uint8_t have[32];
    sha_final(&sha, have);
    if (bad || memcmp(have, sum, 32)) goto out;
    if (nl) {
        if (!vck_name_ok(file, (const char *)mid, nl)) goto out;
        o->next = vu_dup(mid, nl);
    }
    o->place = np ? (VckPlace *)edit_xmalloc(np * sizeof *o->place) : NULL;
    o->nplace = np;
    ok = 1;
    for (uint32_t k = 0; k < np; k++) {
        o->place[k].off = box_g64(mid + pad + 16ull * k); o->place[k].len = box_g64(mid + pad + 16ull * k + 8);
        if (o->place[k].off > o->was.end || o->place[k].len > o->was.end - o->place[k].off) ok = 0;
    }
out:
    free(mid); free(b);
    return ok;
}
int vck_read(const char *file, Vck *out, char *err, size_t errlen) {
    VU_ERR;
    memset(out, 0, sizeof *out);
    char *p = vck_path(file);
    int fd = v9_open(p, (O_RDONLY | O_CLOEXEC) | O_BINARY), rc = VCK_NONE;
    V9Stat st;
    if (fd < 0) { if (errno != ENOENT) rc = VU_SYS(p); }
    else if (v9_fstat(fd, &st)) rc = VU_SYS(p);
    else if (V9_ISREG(st.st_mode) && vck_parse(file, fd, (uint64_t)st.st_size, out)) rc = VCK_GOOD;
    else { vck_free(out); vu_fail(err, errlen, 0, "%s: a damaged checkpoint, it is ignored", p); rc = VCK_BROKEN; }
    if (fd >= 0) v9_close_fd(fd);
    free(p);
    return rc;
}
int vck_done(const char *file, char *err, size_t errlen) {
    VU_ERR;
    char *p = vck_path(file);
    int rc = VU_OK;
    if (!v9_unlink(p)) vck_sync_dir(file);
    else if (errno != ENOENT) rc = VU_SYS(p);
    free(p);
    return rc;
}

/* ================================================================ repair bytes */

int vck_put_back(const char *file, const Vck *k, char *err, size_t errlen) {
    VU_ERR;
    if (!k->kept) return VU_OK;
    char *p = vck_path(file);
    int rec = v9_open(p, (O_RDONLY | O_CLOEXEC) | O_BINARY), fd = -1, rc = VU_OK;
    if (rec < 0) { rc = VU_SYS(p); goto out; }
    if ((fd = v9_open(file, (O_RDWR | O_CLOEXEC) | O_BINARY)) < 0) { rc = VU_SYS(file); goto out; }
    VckState now;
    errno = 0;
    if ((rc = vck_state_fd(file, fd, &now, err, errlen))) goto out;
    if (now.db || now.size != k->was.end || !vck_same(&now, &k->was)) { rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: the repair bytes of the checkpoint belong to another state", file); goto out; }
    uint32_t more;
    if (vck_more(fd, &more)) { rc = VU_SYS(file); goto out; }
    /* first the bytes, then the distances that lead to them: without the first the second would point at nothing */
    if (vck_copy(rec, k->kept_at, k->kept, fd, k->was.end, NULL) || sys_flush(fd)) { rc = VU_SYS(file); goto out; }
    for (int q = 0; q < 3 && !rc; q++) if (wall(fd, k->dist + 8 * q, 8, more + vck_dist[q])) rc = VU_SYS(file);
    if (!rc && sys_flush(fd)) rc = VU_SYS(file);
out:
    if (fd >= 0) v9_close_fd(fd);
    if (rec >= 0) v9_close_fd(rec);
    free(p);
    return rc;
}

/* ================================================================ the WAL */

int vck_flush(const char *file, char *err, size_t errlen) {
    VU_ERR;
    if (!file || vt_is(file)) return vu_fail(err, errlen, VU_E_ARG, "a path of a file is needed, not a table inside one");
    if (vr_is(file) <= 0) return VU_OK;
    if (vt_tx) return vu_fail(err, errlen, VU_E_ARG, "a change of a database file is open in this thread");
    int waits = vr_waits(file, err, errlen);
    if (waits < 0) return vu_classify(0, err);
    if (!waits) return VU_OK;
    W5Lock l;
    vt_code = 0;
    if (vt_enter(file, &l, err, errlen)) return vt_code ? vt_code : vu_classify(0, err);
    vt_tx->moves = 1;                                                 /* nothing is new: only the place changes */
    int rc = vt_leave(&l, vt_to_file(vt_tx, err, errlen), err, errlen) ? (vt_code ? vt_code : vu_classify(0, err)) : VU_OK;
    vt_code = 0;
    return rc;
}

#undef VCK_HEAD
#undef VCK_SHA
#undef VCK_NAME_MOST
#undef VCK_PLACES_MOST
#undef VCK_PIECE
#endif
