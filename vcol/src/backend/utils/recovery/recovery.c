/* recovery.c: see recovery.h. To be included by vcol.c after utils/checkpoints/checkpoints.c; compiled by itself it is empty. */
#ifndef VCOL_UTILS_INSIDE
typedef int vrc_part_of_vcol_c;
#else
#include "recovery.h"
#include "../checkpoints/checkpoints.h"

#define VRC_HEAD 96
#define VRC_PIECE (1u << 20)

void vrc_free(VrcReport *r) { free(r->rescue); memset(r, 0, sizeof *r); }
static void vrc_say(const char *file, const char *text, uint64_t bytes) {
    if (!VCOL_LOG_ON(VCOL_SUB_WRITER, VCOL_LVL_WARN)) return;
    const vcol_kv kv[2] = {{"path", VCOL_KV_NAME, {.s = file}}, {"bytes", VCOL_KV_U64, {.u = bytes}}};
    vcol_log_fields_at(VCOL_LVL_WARN, VCOL_SUB_WRITER, __FILE__, __LINE__, __func__, text, kv, 2);
}
static void vrc_add(VrcReport *r, int bit, const char *f, ...) {      /* found, and one more sentence */
    r->found |= bit;
    size_t n = strlen(r->what);
    if (n && n + 3 < sizeof r->what) { memcpy(r->what + n, "; ", 3); n += 2; }
    va_list a;
    va_start(a, f);
    vsnprintf(r->what + n, sizeof r->what - n, f, a);
    va_end(a);
}
/* the size is what it should be before anything is cut: somebody without our lock may have written */
static int vrc_cut(const char *file, uint64_t from, uint64_t to, char *err, size_t errlen) {
    int fd = v9_open(file, (O_RDWR | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return VU_SYS(file);
    V9Stat st;
    int rc = v9_fstat(fd, &st) ? VU_SYS(file) : (uint64_t)st.st_size != from ? vu_fail(err, errlen, VU_E_CONFLICT, "%s: it changed while it was being recovered", file) : VU_OK;
    if (!rc && (v9_ftruncate(fd, to) || sys_flush(fd))) rc = VU_SYS(file);
    v9_close_fd(fd);
    return rc;
}

/* ================================================================ rescue files */

int vrc_save(const char *file, int fd, uint64_t from, uint64_t to, uint64_t gen, int kind, char **rescue, char *err, size_t errlen) {
    VU_ERR;
    *rescue = NULL;
    uint8_t *b = (uint8_t *)edit_xmalloc(VRC_PIECE);
    char *name = NULL, end[48];
    int out = -1, rc = VU_OK, some = 0;
    for (uint64_t at = from; at < to && !some && !rc;) {              /* a file that grew without being written: nothing in it */
        uint64_t k = to - at < VRC_PIECE ? to - at : VRC_PIECE;
        errno = 0;
        if (fec_read_all(fd, b, k, at)) rc = errno ? VU_SYS(file) : vu_fail(err, errlen, VU_E_CONFLICT, "%s: it was cut off while it was read", file);
        else some = b[0] || memcmp(b, b + 1, k - 1);
        at += k;
    }
    if (rc || !some) goto out;
    for (uint32_t n = 1; out < 0 && !rc; n++) {
        snprintf(end, sizeof end, ".rescue-%u.vcol.part", n);
        free(name);
        name = vu_join(file, end);
        out = v9_open(name, (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600);
        if (out >= 0) break;
        if (errno != EEXIST) { rc = VU_SYS(name); break; }
        uint8_t h[4] = {1};                                           /* one without a head: a process died while writing it. What it saved is still in the file, or it would have a head */
        int old = v9_open(name, (O_RDONLY | O_CLOEXEC) | O_BINARY);
        V9Stat st;
        int unfinished = old >= 0 && !v9_fstat(old, &st) && V9_ISREG(st.st_mode) && (st.st_size < 4 || (!fec_read_all(old, h, 4, 0) && !box_g32(h)));
        if (old >= 0) v9_close_fd(old);
        if (unfinished && !v9_unlink(name)) n--;
        else if (n == 100000) rc = vu_fail(err, errlen, VU_E_LIMIT, "%s: too many rescue files", file);
    }
    if (rc) goto out;
    {
        uint8_t h[VRC_HEAD] = {0}, zero[VRC_HEAD + 8] = {0};
        const uint16_t one = 1, what = (uint16_t)kind;
        const uint64_t len = to - from, start = VRC_HEAD + from % 8;
        const int64_t now = vu_now_ms();
        memcpy(h, "VRS5", 4); memcpy(h + 4, &one, 2); memcpy(h + 6, &what, 2); memcpy(h + 8, &from, 8); memcpy(h + 16, &len, 8); memcpy(h + 24, &gen, 8); memcpy(h + 32, &now, 8);
        Sha sha;
        sha_init_big(&sha);
        sha_update(&sha, h, VRC_HEAD);
        if (wall(out, zero, start, 0)) rc = VU_SYS(name);
        for (uint64_t at = 0; at < len && !rc;) {
            uint64_t k = len - at < VRC_PIECE ? len - at : VRC_PIECE;
            errno = 0;
            if (fec_read_all(fd, b, k, from + at)) rc = errno ? VU_SYS(file) : vu_fail(err, errlen, VU_E_CONFLICT, "%s: it was cut off while it was read", file);
            else { sha_update(&sha, b, k); if (wall(out, b, k, start + at)) rc = VU_SYS(name); }
            at += k;
        }
        sha_final(&sha, h + 64);
        if (!rc && (sys_flush(out) || wall(out, h, VRC_HEAD, 0) || sys_flush(out))) rc = VU_SYS(name);
    }
    if (v9_close_fd(out) && !rc) rc = VU_SYS(name);
    if (rc) v9_unlink(name);
    else { char *d = vu_dir_of(file); v9_fsync_dir(d); free(d); *rescue = name; name = NULL; }
out:
    free(b); free(name);
    return rc;
}

/* the head of a rescue file that is whole. *start: where the bytes begin in it */
static int vrc_part_ok(const char *part, const box_Map *m, uint64_t *from, uint64_t *start, uint64_t *len, char *err, size_t errlen) {
    uint8_t h[VRC_HEAD], have[32];
    if (m->n < VRC_HEAD) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: not a whole rescue file", part);
    memcpy(h, m->p, VRC_HEAD);
    *from = box_g64(h + 8); *len = box_g64(h + 16); *start = VRC_HEAD + *from % 8;
    if (memcmp(h, "VRS5", 4) || box_g16(h + 4) != 1 || *start > m->n || *len != m->n - *start) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: not a whole rescue file", part);
    memset(h + 64, 0, 32);
    Sha sha;
    sha_init_big(&sha);
    sha_update(&sha, h, VRC_HEAD);
    sha_update(&sha, m->p + *start, *len);
    sha_final(&sha, have);
    return memcmp(have, m->p + 64, 32) ? vu_fail(err, errlen, VU_E_CORRUPT, "%s: the rescue file is damaged", part) : VU_OK;
}
int vrc_images(const char *part, VrcImage **out, uint32_t *n, char *err, size_t errlen) {
    VU_ERR;
    *out = NULL; *n = 0;
    box_Map m;
    if (map_file(part, &m, err, errlen)) return vu_classify(0, err);
    uint64_t from, start, len;
    int rc = vrc_part_ok(part, &m, &from, &start, &len, err, errlen);
    uint32_t cap = 0;
    char e[300];
    for (uint64_t at = (start + 7) / 8 * 8; !rc && at + VCOL_HDR_LEAST <= m.n; at += 8) {
        if (memcmp(m.p + at, VCOL_HDR_MAGIC, sizeof VCOL_HDR_MAGIC - 1)) continue;
        if (!vcol_hdr_prefix_ok(m.p + at)) continue;
        const uint64_t all = box_g64(m.p + at + vcol_hdr_at(m.p + at) + VCOL_B_LEN);
        if (all < VCOL_HDR_LEAST || all > m.n - at) continue;          /* its end was never written */
        W5R *r = w5r_open(part, at, all, 2, e, sizeof e);
        if (!r) continue;
        if (!w5r_verify(r, e, sizeof e)) {
            VrcImage x = {.off = at, .len = all, .rows = w5r_rows(r), .cols = w5r_ncols(r)};
            for (uint32_t c = 0; c < x.cols && !x.change; c++) { uint32_t l; const uint8_t *nm = w5r_name(r, c, &l); x.change = l >= 7 && !memcmp(nm, "vcol.c.", 7); }
            if (!x.cols) x.change = 1;
            if (*n == cap) { cap = cap * 2 + 8; *out = (VrcImage *)realloc(*out, cap * sizeof **out); if (!*out) abort(); }
            (*out)[(*n)++] = x;
            at += (all + 7) / 8 * 8 - 8;
        }
        w5r_close(r);
    }
    unmap(&m);
    return rc;
}
int vrc_add_rows(const char *part, uint32_t k, const char *file, char *err, size_t errlen) {
    VU_ERR;
    VrcImage *x = NULL; uint32_t n = 0;
    int rc = vrc_images(part, &x, &n, err, errlen);
    if (rc) return rc;
    char *tmp = NULL;
    W5Many *s = NULL;
    W5In *c = NULL;
    W5Keep keep = {0};
    int in = -1, out = -1;
    if (k >= n) { rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s: there are %u whole images in it", part, n); goto out; }
    if (x[k].change) { rc = vu_fail(err, errlen, VU_E_ARG, "image %u says what a change did, it has no rows of its own", k); goto out; }
    if (!(tmp = tmp_name(file, "read"))) { rc = vu_fail(err, errlen, VU_E_IO, "no random bytes"); goto out; }
    if ((in = v9_open(part, (O_RDONLY | O_CLOEXEC) | O_BINARY)) < 0) { rc = VU_SYS(part); goto out; }
    if ((out = v9_open(tmp, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600)) < 0) { rc = VU_SYS(tmp); goto out; }
    if (vck_copy(in, x[k].off, x[k].len, out, 0, NULL)) { rc = VU_SYS(tmp); goto out; }
    { int bad = v9_close_fd(out); out = -1; if (bad) { rc = VU_SYS(tmp); goto out; } }
    if (!(s = w5set_open(tmp, 2, err, errlen))) { rc = vu_classify(0, err); goto out; }
    {
        const uint32_t nc = w5set_ncols(s);
        W5Write w;
        w5_write_defaults(&w);
        c = (W5In *)edit_xcalloc((nc + 1ull) * sizeof *c);
        for (uint32_t q = 0; q < nc && !rc; q++) if (w5_column_in(s, q, &c[q], &keep, err, errlen)) rc = vu_classify(0, err);
        if (!rc && w5_append(file, c, nc, &w, NULL, err, errlen)) rc = vu_classify(0, err);      /* other columns or types than the file has: refused there */
    }
out:
    w5set_close(s);
    w5b_keep_free(&keep); free(c); free(x);
    if (in >= 0) v9_close_fd(in);
    if (out >= 0) v9_close_fd(out);
    if (tmp) { v9_unlink(tmp); free(tmp); }
    return rc;
}

/* ================================================================ plain files: where does the good state end */

static int vrc_opens(const char *file) {                              /* 1: the last state can be opened */
    char e[300];
    int box = w5box_is(file);
    if (box < 0) return 0;
    if (box) { W5Trailer t; if (w5box_trailer(file, &t, e, sizeof e)) return 0; w5box_trailer_free(&t); return 1; }
    W5R *r = w5r_open(file, 0, 0, 2, e, sizeof e);
    w5r_close(r);
    return r != NULL;
}
static int vrc_whole(const char *file, char *e, size_t en) {          /* 1: every checksum of it is right */
    int box = w5box_is(file);
    return box < 0 ? 0 : box ? !w5box_verify_chain(file, NULL, NULL, NULL, e, en) : !plain_ok(file, 0, e, en);
}
static int vrc_state_at(const char *file, const box_Map *m, uint64_t p) {      /* 1: a whole state ends at p. All its bytes are tested */
    char e[300];
    if (memcmp(m->p + p - 8, "TRLCVCLV", 8)) return !plain_ok(file, p, e, sizeof e);
    W5Trailer t;
    if (trailer_at(m->p, m->n, p, NULL, &t, e, sizeof e)) return 0;
    int ok = !verify_ranges(file, t.seg, t.nseg, e, sizeof e);
    w5box_trailer_free(&t);
    return ok;
}
/* the newest end in [low, size] -> 1 and *end; 0: none; -1: *end is one that says it is finished and is damaged.
 * unfinished: a checkpoint says that the write behind low did not end: then a last trailer that is wrong is part of it */
static int vrc_newest(const char *file, const box_Map *m, uint64_t low, int unfinished, uint64_t *end) {
    for (uint64_t p = m->n; p >= low && p >= 72; p--) {
        const uint8_t *q = m->p + p - 72;
        const int tr = !memcmp(q + 64, "TRLCVCLV", 8) && !memcmp(q, "VCLT", 4), plain = !memcmp(q + 64, "FLCVFCLV", 8) && !memcmp(q, "VCLF", 4);
        if ((!tr && !plain) || box_g64(q + 8) != p) continue;         /* both name the size of what ends here: the ends of images inside of the file have another one */
        *end = p;
        if (vrc_state_at(file, m, p)) return 1;
        if (!unfinished || p == low) return -1;
    }
    /* a last trailer of which only one half is left: finished, and damaged */
    if (!unfinished && m->n >= 72 && (!memcmp(m->p + m->n - 8, "TRLCVCLV", 8) || !memcmp(m->p + m->n - 72, "VCLT", 4) || !memcmp(m->p + m->n - 8, "FLCVFCLV", 8) || !memcmp(m->p + m->n - 72, "VCLF", 4))) { *end = m->n; return -1; }
    return 0;
}
/* what stands at `end` are repair bytes, whole or not: nothing of anybody is in them. -> their percentage, 1 when it cannot be read; 0: something else */
static int vrc_is_fec(const box_Map *m, uint64_t end) {
    const uint64_t at = (end + 7) / 8 * 8;
    if (at + 16 > m->n || memcmp(m->p + at, "FEC5", 4) || m->p[at + 4] != 1) return 0;
    for (uint64_t k = end; k < at; k++) if (m->p[k]) return 0;
    if (m->n - at >= 24 && box_g64(m->p + at + 16) != end) return 0;
    const int p = box_g16(m->p + at + 10);
    return p >= 1 && p <= 50 ? p : 1;
}
static int vrc_signed(const char *file) {                             /* 1: a signature closes it: nothing here belongs behind the end or in front of it */
    box_Map m; char e[200];
    if (map_file(file, &m, e, sizeof e)) return 0;
    int64_t n = m.n ? sig5_len(m.p, m.n) : 0;
    unmap(&m);
    return n > 0;
}

/* ---- the steps that write */
/* new repair bytes. The checkpoint says so while they are made: a crash in between leaves a file without them, and somebody has to know that it had some */
static int vrc_protect(const char *file, int pct, int noted, char *err, size_t errlen) {
    int rc = noted ? VU_OK : vck_begin(file, VCK_PROTECT, NULL, NULL, 0, err, errlen);
    if (!rc && fec_add_held(file, (uint8_t)pct, err, errlen)) rc = vu_classify(0, err);
    if (!rc && !noted) rc = vck_done(file, err, errlen);
    return rc;
}
static int vrc_mend(const char *file, int noted, VrcReport *r, char *err, size_t errlen) {
    uint32_t n = 0, bad = 0;
    char e[300] = "";
    const int pct = w5_fec_pct(file);
    if (fec_repair_held(file, 0, &n, e, sizeof e)) {
        vrc_add(r, VRC_DAMAGED, "more is damaged than the repair bytes can mend: %.120s", e);
        r->left |= VRC_DAMAGED;
        return VU_OK;
    }
    int rc = noted ? VU_OK : vck_begin(file, VCK_MEND, NULL, NULL, 0, err, errlen);
    if (rc) return rc;
    if (fec_repair_held(file, 1, &n, err, errlen)) return vu_classify(0, err);
    if (!seal_hides(file) && !vrc_whole(file, e, sizeof e)) {         /* the pieces are as they were protected: then it was damaged before that */
        vrc_add(r, VRC_DAMAGED, "mended, but it is still not right: %.120s", e);
        r->left |= VRC_DAMAGED;
    } else if (!w5_fec_verify(file, &bad, e, sizeof e) && bad) rc = vrc_protect(file, pct, 1, err, errlen);      /* the damage was in the repair bytes themselves */
    if (!rc) { vrc_say(file, "damaged places were mended with the repair bytes", n); if (!noted) rc = vck_done(file, err, errlen); }
    return rc;
}
/* the new file of a rewrite, and what its writer had made beside it: only copies */
static int vrc_drop_new(const char *file, const char *next, int fix, VrcReport *r) {
    char *dir = vu_dir_of(file), **l = NULL;
    int64_t n = sys_names(dir, &l);
    const size_t len = strlen(next);
    int left = 0;
    for (int64_t k = 0; k < n; k++) {
        const char *x = l[k];
        if (!strncmp(x, next, len) && (!x[len] || x[len] == '.')) {
            char *p = vu_path(dir, x);
            if (!(r->found & VRC_LEFT)) vrc_add(r, VRC_LEFT, "an unfinished new file, %.200s", x);
            if (!fix || v9_unlink(p)) left = 1;
            free(p);
        }
        free(l[k]);
    }
    if (n >= 0) free(l);
    free(dir);
    if (left) r->left |= VRC_LEFT;
    return left;
}

static int vrc_plain(const char *file, int fix, int deep, int have, const Vck *k, VrcReport *r, char *err, size_t errlen) {
    char e[300] = "";
    uint32_t bad = 0;
    int rc = VU_OK, pct = have == VCK_GOOD ? k->pct : 0;
    const int is_signed = vrc_signed(file);
    const int hidden = seal_hides(file);                              /* vsl_check judges that one. Its repair bytes work without the key */
    if (is_signed && have != VCK_GOOD) return VU_OK;                  /* w5set_open_safe judges those: they are never changed in place */
    /* 1: the repair bytes, when there are any */
    const int has = w5_fec_pct(file);
    if (has && (deep || (have == VCK_GOOD && k->op == VCK_MEND) || !vrc_opens(file))) {
        if (w5_fec_verify(file, &bad, e, sizeof e)) {
            vrc_add(r, VRC_UNPROTECTED, "the repair bytes are damaged");
            if (!fix) r->left |= VRC_UNPROTECTED;
            else if (hidden) r->left |= VRC_UNPROTECTED;              /* is the file itself right? Only its key can tell */
            else if (vrc_whole(file, e, sizeof e)) { if ((rc = vrc_protect(file, has, have == VCK_GOOD, err, errlen))) return rc; }
            else { vrc_add(r, VRC_DAMAGED, "%.160s", e); r->left |= VRC_DAMAGED | VRC_UNPROTECTED; return VU_OK; }
        } else if (bad) {
            r->places = bad;
            vrc_add(r, VRC_PLACES, "%u damaged pieces", bad);
            if (!fix) { r->left |= VRC_PLACES; return VU_OK; }        /* what stands behind them cannot be judged before */
            if ((rc = vrc_mend(file, have == VCK_GOOD, r, err, errlen)) || (r->left & VRC_DAMAGED)) return rc;
        }
    }
    if (hidden) { if (have == VCK_GOOD && !fix) r->left |= VRC_CHANGE; return VU_OK; }
    /* 2, 3: does the last state open; else the newest one that does */
    V9Stat st;
    if (v9_stat(file, &st)) return VU_SYS(file);
    const uint64_t size = (uint64_t)st.st_size;
    if (seal_there(file) && !vrc_opens(file)) {                       /* the newest end that opens would be one without the seal */
        vrc_add(r, VRC_DAMAGED, "it is sealed and damaged, and its repair bytes do not help");
        r->left |= VRC_DAMAGED | (have == VCK_GOOD ? VRC_CHANGE : 0);
        return VU_OK;
    }
    if (!vrc_opens(file)) {
        box_Map m;
        const int unfinished = have == VCK_GOOD && (k->op == VCK_APPEND || k->op == VCK_PROTECT);
        const uint64_t low = unfinished ? k->was.end : 72;
        uint64_t end = 0;
        if (map_file(file, &m, err, errlen)) return vu_classify(0, err);
        int f = m.n < 72 || memcmp(m.p, VCOL_HDR_MAGIC, sizeof VCOL_HDR_MAGIC - 1) ? 0 : vrc_newest(file, &m, low, unfinished, &end), fec = f > 0 ? vrc_is_fec(&m, end) : 0;
        if (f > 0 && unfinished && end == low) { uint8_t t[32]; v9_sha256(m.p + end - 72, 72, t); if (memcmp(t, k->was.tail, 32)) f = 0; }      /* not the file this checkpoint speaks of */
        unmap(&m);
        if (f <= 0) {
            if (f < 0) vrc_add(r, VRC_DAMAGED, "the state that ends at %llu was finished and is damaged", (unsigned long long)end);
            else vrc_add(r, VRC_DAMAGED, "no state of it is whole");
            r->left |= VRC_DAMAGED | (have == VCK_GOOD ? VRC_CHANGE : 0);
            return VU_OK;
        }
        r->end = end; r->tail = size - end;
        if (fec) { vrc_add(r, VRC_UNPROTECTED, "its repair bytes were not finished, or are damaged"); if (!pct) pct = fec; }
        else if (!r->tail) vrc_add(r, VRC_TAIL, "its first bytes give another size than it has: a write did not end");
        else vrc_add(r, VRC_TAIL, "%llu bytes behind the last good state, of a write that did not end", (unsigned long long)r->tail);
        if (!fix) { r->left |= r->found & (VRC_TAIL | VRC_UNPROTECTED); if (have == VCK_GOOD) r->left |= VRC_CHANGE; return VU_OK; }
        if (!fec && r->tail) {
            int fd = v9_open(file, (O_RDONLY | O_CLOEXEC) | O_BINARY);
            if (fd < 0) return VU_SYS(file);
            rc = vrc_save(file, fd, end, size, have == VCK_GOOD ? k->was.gen : 0, VRC_FROM_FILE, &r->rescue, err, errlen);
            v9_close_fd(fd);
            if (rc) return rc;
        }
        if (r->tail && (rc = vrc_cut(file, size, end, err, errlen))) return rc;
        {                                                             /* the size in the prefix, and the places of repair bytes that are gone now: not part of its digest */
            int fd = v9_open(file, (O_RDWR | O_CLOEXEC) | O_BINARY);
            if (fd < 0) return VU_SYS(file);
            if (hdr_fit(fd)) { rc = VU_SYS(file); v9_close_fd(fd); return rc; }
            v9_close_fd(fd);
        }
        vrc_say(file, r->rescue ? "a write did not end: what it left was saved in a rescue file and cut off" : "a write did not end: what it left was cut off, there was nothing in it to save", size - end);
        if (!vrc_opens(file)) { vrc_add(r, VRC_DAMAGED, "cut back, but the file does not open"); r->left |= VRC_DAMAGED; return VU_OK; }
    } else if (deep && !vrc_whole(file, e, sizeof e)) {
        vrc_add(r, VRC_DAMAGED, "%.200s", e);
        r->left |= VRC_DAMAGED | (have == VCK_GOOD ? VRC_CHANGE : 0);
        return VU_OK;
    }
    /* 4: the change is finished, or taken back */
    if (have == VCK_GOOD && k->op == VCK_REWRITE) vrc_drop_new(file, k->next, fix, r);
    if (pct && !is_signed && !w5_fec_pct(file)) {                     /* the file had repair bytes, now it has none */
        if (!(r->found & VRC_UNPROTECTED)) vrc_add(r, VRC_UNPROTECTED, "the repair bytes it had are gone");
        if (!fix) r->left |= VRC_UNPROTECTED;
        else {
            VckState now;
            if ((rc = vck_state(file, &now, err, errlen))) return rc;
            if (have == VCK_GOOD && k->kept && vck_same(&now, &k->was)) rc = vck_put_back(file, k, err, errlen);      /* faster, and they stand for the bytes as they were before the crash */
            else rc = vrc_protect(file, pct, have == VCK_GOOD, err, errlen);
            if (rc) return rc;
        }
    }
    if (have == VCK_GOOD && !fix) r->left |= VRC_CHANGE;
    VckState z;
    if ((rc = vck_state(file, &z, err, errlen))) return rc;
    r->end = z.end;
    return VU_OK;
}

/* ================================================================ databases */

static int vrc_db(const char *file, int fix, int deep, int have, const Vck *k, VrcReport *r, char *err, size_t errlen) {
    int fd = v9_open(file, (O_RDWR | O_CLOEXEC) | O_BINARY), rc = VU_OK;
    if (fd < 0 && !fix) fd = v9_open(file, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return VU_SYS(file);
    V9Stat st;
    VReg *g = NULL;
    char e[300] = "", *second = NULL;
    if (v9_fstat(fd, &st)) { rc = VU_SYS(file); goto out; }
    const uint64_t size = (uint64_t)st.st_size;
    uint64_t end = vr_end(fd, file);
    if (!end && have == VCK_GOOD && k->was.db && k->was.end <= size) {      /* where the note in the lock file cannot be: the checkpoint says it */
        uint8_t t[72], h[32];
        if (!fec_read_all(fd, t, 72, k->was.end - 72)) { v9_sha256(t, 72, h); if (vr_ends(t, k->was.end) && !memcmp(h, k->was.tail, 32)) end = k->was.end; }
    }
    if (!end) { vrc_add(r, VRC_DAMAGED, "no finished state at its end, and no note where one was: `vcol repair` looks for it"); r->left |= VRC_DAMAGED; goto out; }
    const uint64_t kept = vr_kept(fd, file, end);                     /* with its seal */
    r->end = end; r->tail = size - kept;
    if (r->tail) {
        vrc_add(r, VRC_TAIL, "%llu bytes behind the last commit", (unsigned long long)r->tail);
        if (!fix) r->left |= VRC_TAIL;
        else {
            uint8_t t[72];
            if (fec_read_all(fd, t, 72, end - 72)) { rc = VU_SYS(file); goto out; }
            if (kept == end && (rc = vrc_save(file, fd, end, size, box_g64(t + 16), VRC_FROM_DB, &r->rescue, err, errlen))) goto out;      /* behind a seal only another seal was written */
            if ((rc = vrc_cut(file, size, kept, err, errlen))) goto out;
            vrc_say(file, "a commit did not end: what it left was saved in a rescue file and cut off", r->tail);
        }
    }
    if (r->tail && !fix) goto out;                                    /* the state cannot be read as the last one yet */
    if (!(g = vr_load(file, 0, e, sizeof e)) || (deep && vr_check(file, g, NULL, NULL, e, sizeof e))) { vrc_add(r, VRC_DAMAGED, "%.200s", e); r->left |= VRC_DAMAGED; goto out; }
    if (g->walfd >= 0 && !v9_fstat(g->walfd, &st) && (uint64_t)st.st_size > g->wal_end) {
        const uint64_t was = (uint64_t)st.st_size;
        vrc_add(r, VRC_TAIL, "%llu bytes behind the last commit in the WAL", (unsigned long long)(was - g->wal_end));
        if (!fix) r->left |= VRC_TAIL;
        else {
            char *w = vu_join(file, g->wal_new ? ".wal.new" : ".wal");
            rc = vrc_save(file, g->walfd, g->wal_end, was, g->gen, VRC_FROM_WAL, &second, err, errlen);
            if (!rc) rc = vrc_cut(w, was, g->wal_end, err, errlen);
            free(w);
            if (!rc) vrc_say(file, "a commit in the WAL did not end: what it left was saved and cut off", was - g->wal_end);
            if (!r->rescue) { r->rescue = second; second = NULL; }
        }
    }
    if (have == VCK_GOOD && !fix) r->left |= VRC_CHANGE;
out:
    free(second);
    vr_free(g);
    v9_close_fd(fd);
    return rc;
}

/* ================================================================ both */

int vrc_held(const char *file, int fix, int deep, VrcReport *r, char *err, size_t errlen) {
    VU_ERR;
    memset(r, 0, sizeof *r);
    if (!file || vt_is(file)) return vu_fail(err, errlen, VU_E_ARG, "a path of a file is needed, not a table inside one");
    if (vt_inside(file)) return vu_fail(err, errlen, VU_E_ARG, "%s: a change of it is open in this thread", file);
    Vck k;
    char e[300] = "";
    int have = vck_read(file, &k, e, sizeof e);
    if (have < 0) return vu_fail(err, errlen, have, "%s", e);
    if (have == VCK_GOOD) vrc_add(r, VRC_CHANGE, "a change did not end");
    if (have == VCK_BROKEN) vrc_add(r, VRC_RECORD, "a damaged checkpoint");
    int rc = vr_is(file) > 0 || (have == VCK_GOOD && k.was.db) ? vrc_db(file, fix, deep, have, &k, r, err, errlen) : vrc_plain(file, fix, deep, have, &k, r, err, errlen);
    if (!rc && have != VCK_NONE) {                                    /* only when all is well: until then it is the only one who knows what was going on */
        if (fix && !r->left) rc = vck_done(file, err, errlen);
        else if (have == VCK_BROKEN) r->left |= VRC_RECORD;
    }
    vck_free(&k);
    return rc;
}
static int vrc_locked(const char *file, int fix, int deep, VrcReport *r, char *err, size_t errlen) {
    memset(r, 0, sizeof *r);
    if (!file || vt_is(file)) return vu_fail(err, errlen, VU_E_ARG, "a path of a file is needed, not a table inside one");
    V9Stat st;
    if (v9_stat(file, &st)) return VU_SYS(file);                      /* no lock file for something that is not there */
    W5Lock l = {-1, -1};
    int rc;
    if (fix && vr_is(file) <= 0) {
        void *want = cln_want(file);
        rc = lock_mended(file, &l, LOCK_MS, err, errlen);             /* not lock_both, which calls what follows here */
        cln_want_end(want);
        if (rc) return vu_classify(0, err);
    }
    else if ((rc = lock_writers(file, fix ? LOCK_MS : 0, &l.mutex))) {      /* only looked at, or a database: its readers go on */
        l.mutex = -1;
        if (fix || rc != LK_SYS) return rc == LK_SYS ? VU_SYS(file) : vu_fail(err, errlen, VU_E_BUSY, "another writer is changing this file");      /* LK_SYS: a folder that cannot be written has no writers */
    }
    rc = vrc_held(file, fix, deep, r, err, errlen);
    if (!rc && !fix && l.mutex >= 0 && vr_is(file) <= 0 && !(r->found & VRC_TAIL)) {      /* the mark of a writer that died. When something is mended this was done with the lock */
        uint8_t b[VOS_MARK];
        uint64_t end = 0;
        int fd = mark_get(file, b) == 1 ? v9_open(file, (O_RDONLY | O_CLOEXEC) | O_BINARY) : -1;
        if (fd >= 0) {
            if (!v9_fstat(fd, &st) && mark_counts(fd, b, (uint64_t)st.st_size, &end) && end < (uint64_t)st.st_size && w5_fec_logical_end_fd(fd, (uint64_t)st.st_size) != end) {
                r->end = end; r->tail = (uint64_t)st.st_size - end;
                vrc_add(r, VRC_TAIL, "a writer did not finish: %llu bytes behind the last good state", (unsigned long long)r->tail);
                r->left |= VRC_TAIL;
            }
            v9_close_fd(fd);
        }
    }
    w5box_unlock(&l);
    return rc;
}
int vrc_look(const char *file, int deep, VrcReport *r, char *err, size_t errlen) { VU_ERR; return vrc_locked(file, 0, deep, r, err, errlen); }
int vrc_fix(const char *file, int deep, VrcReport *r, char *err, size_t errlen) { VU_ERR; return vrc_locked(file, 1, deep, r, err, errlen); }

/* ================================================================ taking the last change back */

static int vrc_undo_held(const char *file, char **rescue, char *err, size_t errlen) {
    VrcReport r;
    W5Trailer t;
    int rc = vrc_held(file, 1, 0, &r, err, errlen), left = r.left;
    if (!rc && left) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: %.300s", file, r.what);
    vrc_free(&r);
    if (rc) return rc;
    if (w5box_is(file) <= 0) return vu_fail(err, errlen, VU_E_NOTFOUND, "%s: there is no change that could be taken back", file);
    if (w5box_trailer(file, &t, err, errlen)) return vu_classify(0, err);
    const uint64_t prev = t.prev, end = t.end, gen = t.gen;
    int cleaned = 0;
    for (uint32_t k = 0; k < t.nseg; k++) cleaned |= !t.seg[k].off && t.seg[k].len == prev && gen > 1;      /* a file that was written with several segments at once: what ends there is only its first piece */
    for (uint32_t k = 0; k < t.nseg; k++) cleaned |= t.seg[k].flags == 2 && t.seg[k].off >= prev;      /* the last step wrote history: a rewrite. Without it the versions would be gone */
    w5box_trailer_free(&t);
    if (cleaned || prev < 72 || prev >= end) return vu_fail(err, errlen, VU_E_NOTFOUND, "%s: there is no change that could be taken back", file);
    box_Map m;
    if (map_file(file, &m, err, errlen)) return vu_classify(0, err);
    const uint64_t size = m.n;
    const int ok = prev <= size && vrc_state_at(file, &m, prev);
    rc = ok ? VU_OK : vu_fail(err, errlen, VU_E_CORRUPT, "%s: the state before the last change is damaged", file);
    if (!rc) rc = vrc_save(file, m.fd, prev, end, gen, VRC_FROM_UNDO, rescue, err, errlen);
    unmap(&m);
    if (rc) return rc;
    const int pct = w5_fec_pct(file);
    /* a crash from here on: the shorter file opens, and the checkpoint knows about its repair bytes */
    if ((rc = vck_begin(file, VCK_APPEND, NULL, NULL, 0, err, errlen)) || (rc = vrc_cut(file, size, prev, err, errlen))) return rc;
    if (pct && (rc = vrc_protect(file, pct, 1, err, errlen))) return rc;
    return vck_done(file, err, errlen);
}
int vrc_undo(const char *file, char **rescue, char *err, size_t errlen) {
    VU_ERR;
    char *own = NULL;
    if (!file || vt_is(file) || vr_is(file) > 0) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "only the last change of a plain file can be taken back like this: a database has versions");
    W5Lock l;
    if (lock_wait(file, &l, err, errlen)) return vu_classify(0, err);
    int rc = vrc_undo_held(file, &own, err, errlen);
    w5box_unlock(&l);
    if (!rc && rescue) *rescue = own; else { free(own); if (rescue) *rescue = NULL; }
    return rc;
}

#undef VRC_HEAD
#undef VRC_PIECE
#endif
