/* store.c: pixels, samples and finished files that are too large for memory. Part of media.c
 *
 * A room grows by appending, in memory up to 64 MB, then in a private file of this account, and is read through its address in either case. The file has no name any more as soon as it can be read (Windows: until it is let
 * go), so a program that is killed leaves nothing behind; what Windows leaves goes after a day. */
#define MDR_MEM (64ull << 20)
#define MDR_BUF (1u << 20)
#define MDR_OLD_MS 86400000ll

/* what is written from the front to the back, with corrections of what is there already. rc: the first thing that went wrong; nothing more is written then */
typedef struct { int fd, rc; uint64_t at; uint32_t n; uint8_t *b; WJBuf *to; char *err; size_t errlen; } MdaSink;      /* at: where b begins in the file. to: memory instead of a file */
static void mdk_open(MdaSink *s, int fd, char *err, size_t errlen) { memset(s, 0, sizeof *s); s->fd = fd; s->err = err; s->errlen = errlen; s->b = (uint8_t *)edit_xmalloc(MDR_BUF); }
static void mdk_mem(MdaSink *s, WJBuf *to, char *err, size_t errlen) { mdk_open(s, -1, err, errlen); s->to = to; }      /* to: empty at the start */
static void mdk_flush(MdaSink *s) { char *err = s->err; const size_t errlen = s->errlen; if (s->to) wjb_put(s->to, s->b, s->n); else if (!s->rc && s->n && wall(s->fd, s->b, s->n, s->at)) s->rc = VU_SYS("the new file"); s->at += s->n; s->n = 0; }
static void mdk_put(MdaSink *s, const void *p, uint64_t n) {
    const uint8_t *q = (const uint8_t *)p;
    while (n) { const uint32_t k = n < MDR_BUF - s->n ? (uint32_t)n : MDR_BUF - s->n; memcpy(s->b + s->n, q, k); s->n += k; q += k; n -= k; if (s->n == MDR_BUF) mdk_flush(s); }
}
static void mdk_num(MdaSink *s, uint64_t v, int bytes, int big) { uint8_t t[8]; for (int k = 0; k < bytes; k++) t[big ? bytes - 1 - k : k] = (uint8_t)(v >> 8 * k); mdk_put(s, t, (uint64_t)bytes); }
static uint64_t mdk_at(const MdaSink *s) { return s->at + s->n; }
static void mdk_patch(MdaSink *s, uint64_t at, uint64_t v, int bytes, int big) {
    uint8_t t[8]; char *err = s->err; const size_t errlen = s->errlen; for (int k = 0; k < bytes; k++) t[big ? bytes - 1 - k : k] = (uint8_t)(v >> 8 * k);
    mdk_flush(s); if (s->to) { memcpy(s->to->p + at, t, (size_t)bytes); return; }
    if (!s->rc && wall(s->fd, t, (uint64_t)bytes, at)) s->rc = VU_SYS("the new file");
}
static int mdk_close(MdaSink *s) { mdk_flush(s); free(s->b); s->b = NULL; return s->rc; }

typedef struct { const uint8_t *p; uint64_t n, cap; uint8_t *mem; char *path; int mapped, spilt, rc; conv_Map m; MdaSink s; } MdaRoom;      /* p, n: what is in it, after mdr_done */
static void mdr_old(const char *dir, const char *name, void *who) {
    V9Stat st; char *p = vu_path(dir, name); (void)who; if (strlen(name) == 16 && lkc_id(name) && !v9_stat(p, &st) && V9_ISREG(st.st_mode) && vu_now_ms() - vu_mtime_ns(&st) / 1000000 > MDR_OLD_MS) (void)v9_unlink(p);
    free(p);
}
static int mdr_file(char **path, int *fd, char *err, size_t errlen) { /* a new private file, open for writing */
    char *c = NULL, id[17]; uint8_t r[8]; int rc = vos_dir(VOS_CACHE, 1, &c, err, errlen); if (rc) return rc;
    char *dir = vu_path(c, "media"); free(c);
    if (v9_mkdir_own(dir) && errno != EEXIST) rc = VU_SYS(dir);
    else if (v9_random_bytes(r, 8)) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes");
    else {
        dta_each(dir, mdr_old, NULL); for (int k = 0; k < 8; k++) snprintf(id + 2 * k, 3, "%02x", r[k]);
        *path = vu_path(dir, id); if ((*fd = v9_open(*path, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600)) < 0) { rc = VU_SYS(*path); free(*path); *path = NULL; }
    }
    free(dir); return rc;
}
static void mdr_free(MdaRoom *r) {
    if (r->mapped) conv_unmap(&r->m);
    if (r->s.b) { (void)mdk_close(&r->s); v9_close_fd(r->s.fd); }
    if (r->path) (void)v9_unlink(r->path);
    free(r->path); free(r->mem); memset(r, 0, sizeof *r);
}
static int mdr_spill(MdaRoom *r, char *err, size_t errlen) {          /* from here on it is a file */
    int fd = -1; if (r->spilt) return r->s.rc;
    if ((r->rc = mdr_file(&r->path, &fd, err, errlen))) return r->rc;
    mdk_open(&r->s, fd, err, errlen); mdk_put(&r->s, r->mem, r->n); free(r->mem); r->mem = NULL; r->cap = 0; r->spilt = 1; return r->s.rc;
}
static int mdr_put(MdaRoom *r, const void *p, uint64_t n, char *err, size_t errlen) {
    if (r->rc) return r->rc;
    if (!r->spilt && r->n + n > MDR_MEM && mdr_spill(r, err, errlen)) return r->rc;
    if (r->spilt) { mdk_put(&r->s, p, n); r->n += n; return r->rc = r->s.rc; }
    if (r->n + n > r->cap) { r->cap = r->cap * 2 > r->n + n ? r->cap * 2 : r->n + n + 4096; r->mem = (uint8_t *)edit_xrealloc(r->mem, (size_t)r->cap); }
    if (n) memcpy(r->mem + r->n, p, (size_t)n);
    r->n += n; return VU_OK;
}
static int mdr_done(MdaRoom *r, char *err, size_t errlen) {           /* nothing more comes: it can be read */
    if (r->rc) return r->rc;
    if (!r->spilt) { r->p = r->mem ? r->mem : (const uint8_t *)""; return VU_OK; }
    const int fd = r->s.fd; r->rc = mdk_close(&r->s); if (v9_close_fd(fd) && !r->rc) r->rc = VU_SYS(r->path);
    if (r->rc) return r->rc;
    if (map(r->path, &r->m, err, errlen)) return r->rc = mda_code(err);
    r->mapped = 1; r->p = r->m.p; r->n = r->m.n;
    if (!v9_unlink(r->path)) { free(r->path); r->path = NULL; }
    return VU_OK;
}
/* there has to be room on the disk before long work begins */
static int mdr_fits(uint64_t need, char *err, size_t errlen) {
    if (need <= MDR_MEM) return VU_OK;
    char *c = NULL; const int rc = vos_dir(VOS_CACHE, 1, &c, err, errlen); if (rc) return rc;
    const uint64_t have = cln_space(c); free(c); return have > need + (64ull << 20) ? VU_OK : vu_fail(err, errlen, VU_E_FULL, "this needs %llu MB of room on the disk while it is open, and there are %llu", VU_U(need >> 20), VU_U(have >> 20));
}
