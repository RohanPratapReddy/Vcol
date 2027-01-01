/* package.c: see package.h. Part of vcol.c, behind the versions, the partitions and the audit trail, whose files it takes along */
#include "package.h"

enum { PK_CONF = 32, PK_DATA, PK_DIFF, PK_LOG, PK_STATE };
#define PK_START 320u
#define PK_PARTS 10000u
static const char *pk_kind(int k) { static const char *const t[] = {"config", "data", "difference", "log", "state"}; return k >= PK_CONF && k <= PK_STATE ? t[k - PK_CONF] : "other"; }

/* ================================================================ reading: one file, or its parts as one row of bytes */

typedef struct { char *name; uint8_t kind, sha[32]; uint64_t at, len; } PkEnt;
typedef struct Pkg { uint32_t refs; char *path; int *fd; uint32_t nfd, parts; uint64_t piece, size; VcolSafePackage p; PkEnt *e; uint32_t n; V9Stat st; } Pkg;
typedef struct { Pkg *p; uint64_t at, len; uint8_t *mem; } PkWin;

static int pk_read(const Pkg *p, void *out, uint64_t n, uint64_t off) {      /* all of them, or -1 */
    uint8_t *o = (uint8_t *)out;
    if (off > p->size || n > p->size - off) { errno = EIO; return -1; }
    while (n) {
        const uint64_t k = p->parts ? off / p->piece : 0, in = p->parts ? off % p->piece : off, m = p->parts && n > p->piece - in ? p->piece - in : n, once = m > 1u << 30 ? 1u << 30 : m;
        const int64_t is = v9_pread(p->fd[k], o, (size_t)once, in + (p->parts ? PK_START : 0));
        if (is <= 0) { if (!is) errno = EIO; return -1; }
        o += is; n -= (uint64_t)is; off += (uint64_t)is;
    }
    return 0;
}
static int pk_rd(void *ctx, uint8_t *out, size_t n, uint64_t off) { return pk_read((const Pkg *)ctx, out, n, off); }
static int pk_fd_rd(void *ctx, uint8_t *out, size_t n, uint64_t off) { return vgd_raw(*(const int *)ctx, out, n, off) != (int64_t)n; }
static void pk_let(Pkg *p) {
    if (!p || __atomic_sub_fetch(&p->refs, 1, __ATOMIC_ACQ_REL)) return;
    for (uint32_t k = 0; k < p->nfd; k++) if (p->fd[k] >= 0) v9_close_fd(p->fd[k]);
    for (uint32_t k = 0; k < p->n; k++) free(p->e[k].name);
    free(p->fd); free(p->e); free(p->path); free(p);
}
static int pk_sort(const char *path) {                                /* 5: a package, 6: a part, 0 */
    uint8_t h[64]; const int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY); if (fd < 0) return 0;
    const int is = v9_pread(fd, h, 56, 0) == 56 ? vcol_hdr_objects(h, VCOL_SORT_PACKAGE) ? 5 : vcol_hdr_objects(h, VCOL_SORT_PART) ? 6 : 0 : 0;
    v9_close_fd(fd); return is;
}
/* the other parts are found in the folder by what they say, whatever they are called */
static int pk_parts(Pkg *p, const char *path, char *err, size_t errlen) {
    VcolSafePart a, b; char why[400] = "", *dir = vu_dir_of(path), **name = NULL; V9Stat st; int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY), rc = VU_OK;
    if (fd < 0 || v9_fstat(fd, &st)) { rc = VU_SYS(path); if (fd >= 0) v9_close_fd(fd); free(dir); return rc; }
    if (vcol_safe_part(pk_fd_rd, &fd, (uint64_t)st.st_size, &a, why, sizeof why)) { v9_close_fd(fd); free(dir); return vu_fail(err, errlen, VU_E_CORRUPT, "%s: this part is damaged (%s). It has to be sent again, or vcol repair can mend it", path, why); }
    p->parts = a.parts; p->size = a.size; p->fd = (int *)edit_xmalloc(a.parts * sizeof *p->fd); p->nfd = a.parts; for (uint32_t k = 0; k < a.parts; k++) p->fd[k] = -1;
    p->fd[a.number - 1] = fd; p->piece = a.parts == 1 ? a.length : a.number < a.parts ? a.length : a.at / (a.parts - 1);
    const int64_t n = a.parts > 1 ? sys_names(*dir ? dir : ".", &name) : 0; WJBuf hurt = {0};
    for (int64_t k = 0; k < n; k++) {
        char *q = vu_path(dir, name[k]); V9Stat s2; uint8_t h[PK_START]; int g = -1;
        if (!v9_stat(q, &s2) && V9_ISREG(s2.st_mode) && s2.st_size > (int64_t)PK_START && (g = v9_open(q, (O_RDONLY | O_CLOEXEC) | O_BINARY)) >= 0 && vgd_raw(g, h, sizeof h, 0) == (int64_t)sizeof h && vcol_hdr_objects(h, VCOL_SORT_PART) && !memcmp(h + 256, a.id, 16) && !memcmp(h + 144, a.whole, 32)) {
            const uint32_t no = vcf_g4(h + 272);
            if (vcol_safe_part(pk_fd_rd, &g, (uint64_t)s2.st_size, &b, why, sizeof why)) vu_f(&hurt, "%s%u", hurt.n ? ", " : "", no);
            else if (b.parts == a.parts && b.size == a.size && p->fd[b.number - 1] < 0 && b.at == (uint64_t)(b.number - 1) * p->piece) { p->fd[b.number - 1] = g; g = -1; }
        }
        if (g >= 0) v9_close_fd(g);
        free(q); free(name[k]);
    }
    if (n >= 0) free(name);
    WJBuf no = {0}; uint32_t many = 0; for (uint32_t k = 0; k < a.parts; k++) if (p->fd[k] < 0) { if (many++ < 40) vu_f(&no, "%s%u", many > 1 ? ", " : "", k + 1); }
    if (many) { wjb_put(&no, "", 1); wjb_put(&hurt, "", 1); rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s: part%s %s%s of %u %s missing%s%s", path, many > 1 ? "s" : "", (const char *)no.p, many > 40 ? ", .." : "", a.parts, many > 1 ? "are" : "is", hurt.n > 1 ? "; damaged: " : "", (const char *)hurt.p); }
    free(no.p); free(hurt.p); free(dir); return rc;
}
static int pk_open(const char *path, Pkg **out, char *err, size_t errlen) {
    *out = NULL; const int is = pk_sort(path); char why[400] = ""; int rc = VU_OK; V9Stat st;
    if (!vcol_safe_here()) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "this library was built without the checker in Rust, so it reads no packages");
    if (v9_stat(path, &st)) return VU_SYS(path);
    if (!is) return vu_fail(err, errlen, VU_E_ARG, "%s: this is no package", path);
    Pkg *p = (Pkg *)edit_xcalloc(sizeof *p); p->refs = 1; p->path = v9_strdup(path); p->st = st;
    if (is == 6) rc = pk_parts(p, path, err, errlen);
    else { p->fd = (int *)edit_xmalloc(sizeof *p->fd); p->nfd = 1; p->size = (uint64_t)st.st_size; if ((*p->fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY)) < 0) rc = VU_SYS(path); }
    if (!rc && vcol_safe_package(pk_rd, p, p->size, &p->p, why, sizeof why)) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: the package is damaged (%s). vcol repair may mend it", path, why);
    if (!rc) {
        uint8_t *b = (uint8_t *)malloc((size_t)p->p.size + 1), sha[32]; if (!b) rc = vu_fail(err, errlen, VU_E_LIMIT, "not enough memory");
        else if (pk_read(p, b, p->p.size, PK_START)) rc = VU_SYS(path);
        else { v9_sha256(b, (size_t)p->p.size, sha); if (memcmp(sha, p->p.list, 32)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: it was changed while it was read", path); }
        if (!rc) {
            p->e = (PkEnt *)edit_xcalloc(((size_t)p->p.files + 1) * sizeof *p->e);
            for (; p->n < p->p.files; p->n++) { const uint8_t *x = b + (size_t)p->n * VCF_ENTRY; PkEnt *e = &p->e[p->n]; e->kind = x[0]; e->at = vcf_g(x + 16); e->len = vcf_g(x + 24); memcpy(e->sha, x + 64, 32); e->name = vu_dup((const char *)b + vcf_g4(x + 8), vcf_g4(x + 12)); }
        }
        free(b);
    }
    if (rc) pk_let(p); else *out = p;
    return rc;
}

/* ---- windows */
static int64_t pw_pread(void *ctx, void *out, size_t n, uint64_t off) { PkWin *w = (PkWin *)ctx; if (off >= w->len) return 0; if (n > w->len - off) n = (size_t)(w->len - off); if (w->mem) { memcpy(out, w->mem + off, n); return (int64_t)n; } return pk_read(w->p, out, n, w->at + off) ? -1 : (int64_t)n; }
static void pw_close(void *ctx) { PkWin *w = (PkWin *)ctx; pk_let(w->p); free(w->mem); free(w); }
static void pw_io(Pkg *p, uint64_t at, uint64_t len, uint8_t *mem, uint64_t no, uint64_t ms, VfiIo *io, V9Stat *st) {      /* mem: taken over */
    PkWin *w = (PkWin *)edit_xcalloc(sizeof *w); __atomic_add_fetch(&p->refs, 1, __ATOMIC_ACQ_REL); w->p = p; w->at = at; w->len = len; w->mem = mem;
    memset(io, 0, sizeof *io); io->pread = pw_pread; io->close = pw_close; io->ctx = w; io->size = len;
    VcfEnt e; memset(&e, 0, sizeof e); e.no = (uint32_t)no; e.ms = ms; vcf_st(p->p.id, &e, &p->st, len, st);
#ifndef _WIN32
    if (!ms) st->st_mtime = p->st.st_mtime;
    st->st_mode = S_IFREG | (p->st.st_mode & 0444);
#endif
}
static uint8_t *pk_whole(Pkg *p, const PkEnt *e, char *err, size_t errlen) {
    uint8_t *b = (uint8_t *)malloc((size_t)e->len + 1), sha[32]; if (!b) { vu_fail(err, errlen, VU_E_LIMIT, "not enough memory for %s", e->name); return NULL; }
    if (pk_read(p, b, e->len, e->at)) { VU_SYS(p->path); free(b); return NULL; }
    v9_sha256(b, (size_t)e->len, sha); if (memcmp(sha, e->sha, 32)) { vu_fail(err, errlen, VU_E_CORRUPT, "%s: %s in it is damaged", p->path, e->name); free(b); return NULL; }
    b[e->len] = 0; return b;
}
static const PkEnt *pk_find(const Pkg *p, const char *name) { for (uint32_t k = 0; k < p->n; k++) if (!strcmp(p->e[k].name, name)) return &p->e[k]; return NULL; }
typedef struct { const uint8_t *b; uint64_t n; } PkMem;
static int pk_mem_rd(void *ctx, uint8_t *out, size_t n, uint64_t off) { const PkMem *m = (const PkMem *)ctx; if (off > m->n || n > m->n - off) return -1; memcpy(out, m->b + off, n); return 0; }
/* the state of a Config.vcol in it; the caller frees *b */
static VcfState *pk_conf(Pkg *p, const PkEnt *e, uint8_t **b, char *err, size_t errlen) {
    if (!(*b = pk_whole(p, e, err, errlen))) return NULL;
    PkMem m = {*b, e->len}; VcolSafeConfig c; char why[400] = "";
    if (vcol_safe_config(pk_mem_rd, &m, e->len, &c, why, sizeof why)) { vu_fail(err, errlen, VU_E_CORRUPT, "%s: %s in it is damaged (%s)", p->path, e->name, why); free(*b); *b = NULL; return NULL; }
    const VcolSafeState *s = &c.state[0]; VcfState *t = vcf_state_in(*b + s->at, &c, s);
    if (!t) { vu_fail(err, errlen, VU_E_CORRUPT, "%s: %s in it is damaged", p->path, e->name); free(*b); *b = NULL; }
    return t;
}
static int pk_inside(void *ctx, const char *rel, VfiIo *io, V9Stat *st) {
    Pkg *p = (Pkg *)ctx; const PkEnt *e = pk_find(p, rel); char no[300];
    if (e) { pw_io(p, e->at, e->len, NULL, (uint64_t)(e - p->e) + 1, 0, io, st); return 1; }
    const char *last = strrchr(rel, '/'); last = last ? last + 1 : rel; if (vcf_kind(last, NULL) == VCF_OTHER && !vcf_save(last)) return 0;
    char *dir = vu_dup(rel, (size_t)(last - rel)), *c = lock_path(dir, VCF_NAME); e = pk_find(p, c); free(dir); free(c); if (!e) return 0;
    uint8_t *b = NULL; VcfState *s = pk_conf(p, e, &b, no, sizeof no); if (!s) return 0;
    const VcfEnt *x = vcf_find(s, last); uint8_t sha[32]; int yes = 0;
    if (x) {
        uint8_t *m = (uint8_t *)edit_xmalloc((size_t)x->len + 1); memcpy(m, b + x->place, (size_t)x->len); yes = 1;
        if (!x->own) { v9_sha256(m, (size_t)x->len, sha); yes = !memcmp(sha, x->sha, 32); }
        if (yes) pw_io(p, 0, x->len, m, (uint64_t)(e - p->e) * 100000 + x->no + 200000, x->ms, io, st); else free(m);
    }
    vcf_let(s); free(b); return yes;
}
static int64_t pk_no_file(void *ctx, void *out, size_t n, uint64_t off) { (void)ctx; (void)out; (void)n; (void)off; errno = EISDIR; return -1; }
static void pk_folder_close(void *ctx) { pk_let((Pkg *)ctx); }
/* *folder: a name behind which the files of the package stand, for reading (vfi_unmount). *one: its only file of data, or its set, NULL when there are several */
static int pk_mount(const char *path, char **folder, char **one, char *err, size_t errlen) {
    Pkg *p; int rc = pk_open(path, &p, err, errlen); *folder = NULL; if (one) *one = NULL; if (rc) return rc;
    VfiIo io; memset(&io, 0, sizeof io); io.pread = pk_no_file; io.close = pk_folder_close; io.ctx = p; io.inside = pk_inside; V9Stat st = p->st;
#ifndef _WIN32
    st.st_mode = S_IFDIR | 0555;
#else
    st.st_mode = _S_IFDIR | _S_IREAD;
#endif
    io.st = &st; const char *only = NULL, *set = NULL; int many = 0, sets = 0; VcfState *s = NULL; uint8_t *b = NULL; char no[300];
    for (uint32_t k = 0; k < p->n; k++) if (p->e[k].kind == PK_DATA && !strstr(p->e[k].name, ".versions/") && !strstr(p->e[k].name, ".vcol.data/")) { only = p->e[k].name; many++; }
    const PkEnt *c = pk_find(p, VCF_NAME); if (c && (s = pk_conf(p, c, &b, no, sizeof no))) for (uint32_t k = 0; k < s->n; k++) if (s->e[k].kind == VCF_PLK) { set = s->e[k].name; sets++; }
    __atomic_add_fetch(&p->refs, 1, __ATOMIC_ACQ_REL);
    if (vfi_mount(path, &io, folder)) { rc = VU_SYS(path); pk_let(p); }
    else if (one && (sets == 1 || (!sets && many == 1))) { char *q = lock_path(*folder, "/"); *one = lock_path(q, sets ? set : only); free(q); }
    vcf_let(s); free(b); pk_let(p); return rc;
}

/* ================================================================ writing */

typedef struct { char *to, *stem; uint64_t piece, end; int *fd; char **tmp; uint32_t n, cap; } PkSink;      /* piece 0: one file */
static int ps_put(PkSink *s, const uint8_t *b, uint64_t n, uint64_t off) {
    while (n) {
        const uint64_t k = s->piece ? off / s->piece : 0, in = s->piece ? off % s->piece : off, m = s->piece && n > s->piece - in ? s->piece - in : n;
        if (k >= PK_PARTS) { errno = EFBIG; return -1; }
        while (s->n <= k) {
            if (s->n == s->cap) { s->cap = s->cap * 2 + 8; s->fd = (int *)conv_xrealloc(s->fd, s->cap * sizeof *s->fd); s->tmp = (char **)conv_xrealloc(s->tmp, s->cap * sizeof *s->tmp); }
            if (!(s->tmp[s->n] = tmp_name(s->to, "new"))) { errno = EIO; return -1; }
            if ((s->fd[s->n] = v9_open(s->tmp[s->n], (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0666)) < 0) { const int e = errno; free(s->tmp[s->n]); errno = e; return -1; }
            s->n++;
        }
        if (vgd_out(s->fd[k], b, m, in + (s->piece ? PK_START : 0))) return -1;
        b += m; n -= m; off += m; if (off > s->end) s->end = off;
    }
    return 0;
}
static void pk_head(uint8_t h[PK_START], int sort, const uint8_t id[16]) { hdr_new(h, NULL); memset(h + VCOL_HDR_PREFIX_LEN, 0, PK_START - VCOL_HDR_PREFIX_LEN); h[VCOL_OFF_SORT] = (uint8_t)sort; memcpy(h + VCOL_HDR_PREFIX_LEN, id, 16); }
static void pk_sign(uint8_t h[PK_START], uint64_t size, uint8_t sha[32]) { hdr_digest(h, PK_START, sha); memcpy(h + VCOL_OFF_HDR_SHA, sha, 32); hdr_size_put(h, size); }

typedef struct { char *name, *src, *tmp; uint8_t kind, sha[32]; WJBuf mem; uint64_t at, len, cut; int cutoff, db; } PkItem;      /* src: a file, or mem. tmp: a copy that goes away */
typedef struct { PkItem *i; uint32_t n, cap; char **conf; uint32_t nconf; WJBuf out, tells, state, logs; int history, versions, ntell; uint64_t others; char *err; size_t errlen; const char *near_; } PkPack;      /* conf: folders with files that belong to data: "" or "a/b/" */
static PkItem *pk_item(PkPack *k, const char *name, int kind) { if (k->n == k->cap) { k->cap = k->cap * 2 + 32; k->i = (PkItem *)conv_xrealloc(k->i, k->cap * sizeof *k->i); } PkItem *i = &k->i[k->n++]; memset(i, 0, sizeof *i); i->name = v9_strdup(name); i->kind = (uint8_t)kind; return i; }
static int pk_has(const PkPack *k, const char *name) { for (uint32_t z = 0; z < k->n; z++) if (!strcmp(k->i[z].name, name)) return 1; return 0; }
static void pk_tell(PkPack *k, const char *what) { char q[40]; snprintf(q, sizeof q, "\"%s\"", what); wjb_put(&k->tells, "", 1); if (!strstr((const char *)k->tells.p, q)) { k->tells.n--; vu_s(&k->tells, k->ntell++ ? "," : ""); vu_s(&k->tells, q); } else k->tells.n--; }

typedef struct { char *name, *src; } PkOwn;                           /* what goes into a Config.vcol */
typedef struct { PkOwn *p; uint32_t n, cap; } PkOwns;
static void pk_own(PkOwns *o, const char *name, const char *src) {
    V9Stat st; for (uint32_t k = 0; k < o->n; k++) if (!strcmp(o->p[k].name, name)) return;
    if (v9_stat(src, &st) || !V9_ISREG(st.st_mode)) return;
    if (o->n == o->cap) { o->cap = o->cap * 2 + 16; o->p = (PkOwn *)conv_xrealloc(o->p, o->cap * sizeof *o->p); }
    o->p[o->n].name = v9_strdup(name); o->p[o->n++].src = v9_strdup(src);
}
/* a new Config.vcol at path with these files. The history is taken as a backup takes a database; the others are replaced as a whole when they change */
static int pk_conf_new(PkPack *k, const PkOwns *o, const char *path) {
    uint8_t h[VCOL_HDR_BLOCK], r[VCF_ROOT]; char *err = k->err; const size_t errlen = k->errlen; int rc = VU_OK; uint64_t at = VCF_FIRST; WJBuf l = {0}; VcfEnt *e = (VcfEnt *)edit_xcalloc((o->n + 1ull) * sizeof *e);
    const int out = v9_open(path, (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600); if (out < 0 || vcf_head_put(h)) rc = VU_SYS(path);
    for (uint32_t z = 0; z < o->n && !rc; z++) {
        int own; const char *src = o->p[z].src; char *tmp = NULL; V9Stat st; e[z].kind = vcf_kind(o->p[z].name, &own); e[z].own = (uint8_t)own; e[z].no = z + 1; e[z].name = o->p[z].name; e[z].gen = 1; e[z].place = at; { char *d = vcf_data(src, vcf_last(src), e[z].uid); free(d); }
        if (e[z].kind == VCF_HIST) { if (!(tmp = tmp_name(path, "hist"))) rc = VU_SYS(path); else { hst_own++; rc = vdb_backup_go(src, tmp, 0, err, errlen); hst_own--; } src = tmp; pk_tell(k, "history"); }
        else if (e[z].kind == VCF_DV) pk_tell(k, "pages"); else if (vcf_lists(e[z].kind) && e[z].kind != VCF_QV) pk_tell(k, "descriptions"); else if (e[z].kind == VCF_LOG) pk_tell(k, "log"); else if (e[z].kind == VCF_QV) pk_tell(k, "programs"); else if (e[z].kind == VCF_DB) pk_tell(k, "notes");
        const int fd = rc ? -1 : v9_open(src, (O_RDONLY | O_CLOEXEC) | O_BINARY);
        if (!rc && (fd < 0 || v9_fstat(fd, &st) || vcf_bytes(fd, 0, out, at, (uint64_t)st.st_size, own ? NULL : e[z].sha))) rc = VU_SYS(src);
        if (!rc) { e[z].len = (uint64_t)st.st_size; e[z].room = VCF_UP(e[z].len ? e[z].len : 1); e[z].ms = (uint64_t)(vu_mtime_ns(&st) / 1000000); at += e[z].room; }
        if (fd >= 0) v9_close_fd(fd);
        if (tmp) { v9_unlink(tmp); free(tmp); }
    }
    if (!rc) {
        vcf_list_put(e, o->n, 2, &l); vcf_root_put(r, 2, h + VCOL_OFF_UID + 32, 1, at, &l, o->n, o->n + 1ull, at + VCF_UP(l.n ? l.n : 1));
        if (v9_ftruncate(out, at) || vgd_out(out, h, sizeof h, 0) || vgd_out(out, l.p, l.n, at) || vgd_out(out, r, sizeof r, 2 * VCF_PAGE)) rc = VU_SYS(path);
    }
    if (out >= 0) v9_close_fd(out);
    free(l.p); free(e); return rc;
}
/* a data file and all that belongs to it. in: its folder in the package, "" or "a/" */
static int pk_data(PkPack *k, PkOwns *o, const char *path, const char *in, int beside) {
    char *err = k->err; const size_t errlen = k->errlen; const char *base = vcf_last(path); char *name = lock_path(in, base), *dir = vu_dup(path, (size_t)(base - path)); uint8_t h[HDR_READ]; int rc = VU_OK;
    if (pk_has(k, name)) { free(name); free(dir); return VU_OK; }
    const int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY), is = fd < 0 ? -1 : hdr_get(fd, h); if (is < 0) rc = VU_SYS(path); if (fd >= 0) v9_close_fd(fd);
    if (!rc && !is) rc = vu_fail(err, errlen, VU_E_ARG, "%s: this is no Vcol file", path);
    if (rc) { free(name); free(dir); return rc; }
    PkItem *i = pk_item(k, name, h[VCOL_OFF_STATE] & VCOL_S_DIFF ? PK_DIFF : PK_DATA); i->src = v9_strdup(path); free(name);
    char *log = lock_path(path, ".wal"); V9Stat ws; i->db = !vcol_hdr_placed(h) || !v9_stat(log, &ws); free(log);      /* versions and files of a set are packed with the bytes that they have: others know their digest */
    if (vfi_protected(path, NULL) == 1) { free(dir); return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: it is encrypted with the users file of this computer: nobody else could open it (vcol users unprotect)", path); }
    if (beside) {
        const size_t n = strlen(base), cut = n > 5 && !strcmp(base + n - 5, ".vcol") ? n - 5 : n; char *stem = vu_dup(base, cut); static const char *const ends[] = {".qvcol", ".dvcol", ".ver.lku", ".avcol", ".vvcol", ".fvcol", ".hist", ".sig", ".db", ".save", ".log"};
        for (int z = 0; z < 11; z++) { if (((z == 6 || z == 10) && !k->history) || (z == 2 && !k->versions)) continue; char *nm = lock_path(z < 6 ? stem : base, ends[z]), *src = lock_path(dir, nm); pk_own(o, nm, src); free(nm); free(src); }
        char *vd = lock_path(stem, ".versions"), *vp = lock_path(dir, vd), **list = NULL, *vin = lock_path(in, vd); V9Stat st;
        if (k->versions && !v9_stat(vp, &st) && V9_ISDIR(st.st_mode)) {
            const int64_t m = sys_names(vp, &list); char *deeper = lock_path(vin, "/"); if (m > 0) pk_tell(k, "versions");
            for (int64_t z = 0; z < m; z++) { char *q = vu_path(vp, list[z]); const size_t w = strlen(list[z]); if (!rc && w > 5 && !strcmp(list[z] + w - 5, ".vcol")) rc = pk_data(k, o, q, deeper, 0); free(q); free(list[z]); }
            if (m >= 0) free(list);
            free(deeper);
        }
        free(stem); free(vd); free(vp); free(vin);
        char *bd = lock_path(base, ".data"), *bp = lock_path(dir, bd), *bin = lock_path(in, bd), *deep = lock_path(bin, "/"), **no = NULL;      /* data files of a file system, behind it: what it names is in them */
        const int64_t m = !rc && !v9_stat(bp, &st) && V9_ISDIR(st.st_mode) ? sys_names(bp, &no) : 0; if (m < 0) rc = VU_SYS(bp);
        for (int64_t z = 0; z < m; z++) { char *q = vu_path(bp, no[z]); if (!rc && fsd_number(no[z])) rc = pk_data(k, o, q, deep, 0); free(q); free(no[z]); }
        if (m >= 0) free(no);
        free(bd); free(bp); free(bin); free(deep);
    }
    free(dir); return rc;
}
static int pk_conf_add(PkPack *k, PkOwns *o, const char *in, char *err, size_t errlen) {
    int rc = VU_OK; if (o->n) { char *name = lock_path(in, VCF_NAME), *tmp = tmp_name(k->near_, "conf"); if (!tmp) rc = VU_SYS(k->near_); else if (!(rc = pk_conf_new(k, o, tmp)) || vu_exists(tmp) > 0) { PkItem *i = pk_item(k, name, PK_CONF); i->tmp = tmp; tmp = NULL; } free(name); free(tmp); }
    for (uint32_t z = 0; z < o->n; z++) { free(o->p[z].name); free(o->p[z].src); }
    free(o->p); memset(o, 0, sizeof *o); return rc;
}
static int pk_folder(PkPack *k, const char *dir, const char *in, int deep, int *some) {
    char *err = k->err; const size_t errlen = k->errlen; char **name = NULL; int rc = VU_OK; PkOwns o = {0}; if (deep > 32) return vu_fail(err, errlen, VU_E_LIMIT, "%s: folders within each other, more than 32", dir);
    const int64_t n = sys_names(dir, &name); if (n < 0) return VU_SYS(dir);
    for (int64_t z = 0; z < n; z++) {
        char *q = vu_path(dir, name[z]), *rel = lock_path(in, name[z]); V9Stat st; const size_t w = strlen(name[z]); uint8_t h[HDR_READ];
        if (!rc && !vos_is_temp(name[z]) && !v9_stat(q, &st)) {      /* files of a writer hold what is not committed yet */
            if (V9_ISDIR(st.st_mode)) { if (!(w > 9 && !strcmp(name[z] + w - 9, ".versions")) && !(w > 5 && !strcmp(name[z] + w - 5, ".kept")) && !(w > 10 && !strcmp(name[z] + w - 10, ".vcol.data")) && strcmp(name[z], ".") && strcmp(name[z], "..")) { char *deeper = lock_path(rel, "/"); rc = pk_folder(k, q, deeper, deep + 1, some); free(deeper); } }
            else if (V9_ISREG(st.st_mode)) {
                const int own = vcf_is(q), fd = own ? -1 : v9_open(q, (O_RDONLY | O_CLOEXEC) | O_BINARY), is = fd >= 0 && hdr_get(fd, h) == 1 && !vcol_hdr_history(h); if (fd >= 0) v9_close_fd(fd);
                if (own) { const int hk = vcf_kind(name[z], NULL); if (k->history || (hk != VCF_HIST && hk != VCF_LOG)) pk_own(&o, name[z], q); }
                else if (!strncmp(name[z], "ucred.vcol", 10) || !is) { if (strcmp(name[z], VCF_NAME)) { if (*some) vu_s(&k->out, ","); vu_q(&k->out, rel); (*some)++; } }
                else rc = pk_data(k, &o, q, in, 1);
            }
        }
        free(q); free(rel); free(name[z]);
    }
    free(name);
    if (!rc) {                                                        /* and what lies in its Config.vcol already */
        char *c = lock_path(dir, "/"), *cfg = lock_path(c, VCF_NAME); VcfState *s = NULL; V9Stat st; const int is = vcf_get(cfg, &s, NULL, &st); if (is < 0) rc = VU_SYS(cfg);
        for (uint32_t z = 0; s && z < s->n; z++) { if ((s->e[z].kind == VCF_HIST || s->e[z].kind == VCF_LOG) && !k->history) continue; if (s->e[z].kind == VCF_VVL && !k->versions) continue; char *q = lock_path(c, s->e[z].name); pk_own(&o, s->e[z].name, q); free(q); }
        vcf_let(s); free(c); free(cfg);
    }
    { const int bad = pk_conf_add(k, &o, in, err, errlen); if (!rc) rc = bad; }
    return rc;
}
static int pk_set(PkPack *k, const char *path) {                      /* NAME.ptn.lku: all files of the set */
    char *err = k->err; const size_t errlen = k->errlen; VptSet *s = NULL; PkOwns o = {0}; const char *base = vcf_last(path); char *given = vu_dup(path, (size_t)(base - path)), *dir = (char *)edit_xmalloc(PATH_MAX + 2); int rc = VU_OK;
    if (!v9_realpath(*given ? given : ".", dir)) rc = VU_SYS(path); else { size_t n = strlen(dir); if (n && dir[n - 1] != '/' && dir[n - 1] != '\\') strcpy(dir + n, "/"); }      /* the set names its files by whole paths */
    free(given); const size_t nd = rc ? 0 : strlen(dir); if (!rc) rc = vpt_open(path, NULL, &s, err, errlen);
    for (uint32_t z = 0; !rc && z < vpt_files(s); z++) {
        const char *q = vpt_file_path(s, z); if (!q) { rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s: file %u of this set is not there", path, z); break; }
        char full[PATH_MAX]; if (v9_realpath(q, full)) q = full;
        if (strncmp(q, dir, nd)) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: %s of this set stands in another folder", path, q); break; }
        const char *rel = q + nd, *last = vcf_last(rel); char *in = vu_dup(rel, (size_t)(last - rel)); for (char *c = in; *c; c++) if (*c == '\\') *c = '/';
        rc = pk_data(k, &o, q, in, !*in); free(in);
    }
    if (s) vpt_close(s);
    if (!rc) pk_own(&o, base, path);
    { const int bad = pk_conf_add(k, &o, "", err, errlen); if (!rc) rc = bad; }
    free(dir); return rc;
}
/* lines of the log that name none of the files in the package: whoever gets it reads them, too */
static uint64_t pk_strange(const PkPack *k, const uint8_t *b, uint64_t n, uint64_t *lines) {
    uint64_t odd = 0; *lines = 0;
    for (uint64_t at = 0; at < n;) {
        const uint8_t *e = (const uint8_t *)memchr(b + at, '\n', (size_t)(n - at)); const uint64_t m = e ? (uint64_t)(e - b) - at : n - at; int hit = 0; char *t = vu_dup((const char *)b + at, (size_t)m);
        for (uint32_t z = 0; z < k->n && !hit; z++) if (k->i[z].kind == PK_DATA) hit = strstr(t, vcf_last(k->i[z].name)) != NULL;
        free(t); if (m) { (*lines)++; odd += !hit; } at += m + 1;
    }
    return odd;
}
static int pk_log(PkPack *k, const char *path, int crash) {
    char *err = k->err; const size_t errlen = k->errlen; uint64_t n = 0, lines = 0; vcol_audit_report r; memset(&r, 0, sizeof r); char no[300]; const int audit = !crash && vcol_audit_verify(path, NULL, 0, &r, no, sizeof no) == VU_OK && r.events; vt_code = 0;
    uint8_t *b = vd_slurp(path, 2048ull << 20, &n, err, errlen); if (!b) return vu_classify(0, err);
    if (audit) while (n && b[n - 1] != '\n') n--;                     /* the last event may be half written */
    WJBuf w = {0}; if (audit && !pk_has(k, "logs/audit.jsonl")) vu_s(&w, "logs/audit.jsonl"); else { vu_s(&w, crash ? "logs/crash/" : "logs/"); vu_s(&w, vcf_last(path)); } wjb_put(&w, "", 1);
    if (pk_has(k, (const char *)w.p)) { free(b); const int rc = vu_fail(err, errlen, VU_E_EXISTS, "two logs are called %s", vcf_last(path)); free(w.p); return rc; }
    PkItem *i = pk_item(k, (const char *)w.p, PK_LOG); i->mem.p = b; i->mem.n = i->mem.cap = n; if (!crash) k->others += pk_strange(k, b, n, &lines); pk_tell(k, "logs");
    vu_s(&k->logs, k->logs.n ? ",{\"name\":" : "{\"name\":"); vu_q(&k->logs, i->name); vu_f(&k->logs, ",\"events\":%llu,\"whole\":%s}", VU_U(lines), audit ? "true" : "null"); free(w.p); return VU_OK;
}
static int pk_logs(PkPack *k, const WJDoc *j, int64_t x) {
    char *err = k->err; const size_t errlen = k->errlen; if (x < 0 || j->node[x].t == WJ_NULL || j->node[x].t == WJ_FALSE) return VU_OK;
    int rc = VU_OK;
    if (j->node[x].t == WJ_ARR) { uint64_t at = (uint64_t)x + 1; for (uint64_t z = 0; z < j->node[x].n && !rc; z++, at = wj_next(j, at)) { if (j->node[at].t != WJ_STR) return vu_fail(err, errlen, VU_E_ARG, "'logs' is true, \"all\" or a list of files"); char *p = vu_dup((const char *)j->text + j->node[at].v.s.a, (size_t)j->node[at].v.s.b); rc = pk_log(k, p, 0); free(p); } return rc; }
    const int all = j->node[x].t == WJ_STR && j->node[x].v.s.b == 3 && !memcmp(j->text + j->node[x].v.s.a, "all", 3); if (!all && j->node[x].t != WJ_TRUE) return vu_fail(err, errlen, VU_E_ARG, "'logs' is true, \"all\" or a list of files");
    char *dir = NULL, **name = NULL; if ((rc = vos_dir(VOS_LOGS, 0, &dir, err, errlen))) return rc;
    int some = 0; const int64_t n = sys_names(dir, &name);
    for (int64_t z = 0; z < n; z++) { char *q = vu_path(dir, name[z]); V9Stat st; const int crash = !strncmp(name[z], "crash", 5); if (!rc && !v9_stat(q, &st) && V9_ISREG(st.st_mode) && (!crash || all)) { rc = pk_log(k, q, crash); some++; } free(q); free(name[z]); }
    if (n >= 0) free(name);
    if (!rc && !some) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s: there are no logs here: name the files", dir);
    free(dir); return rc;
}
/* about the data as they were packed. It is only information */
static void pk_facts(PkPack *k, const PkItem *i, const char *path) {
    char no[300]; vu_s(&k->state, k->state.n ? ",{\"name\":" : "{\"name\":"); vu_q(&k->state, i->name); vu_f(&k->state, ",\"bytes\":%llu,\"digest\":\"", VU_U(i->len)); char hex[65]; qv_hex(i->sha, 32, hex); vu_s(&k->state, hex); vu_s(&k->state, "\"");
    Vdb *d = NULL; VdbOpt o; memset(&o, 0, sizeof o); o.read_only = 1; WJBuf t = {0}; WJDoc j; wj_init(&j);
    if (i->kind == PK_DATA && !vdb_open(path, &o, &d, no, sizeof no)) {
        if (!vdb_tables(d, &t, no, sizeof no) && !wj_parse(&j, t.p, t.n)) { uint64_t rows = 0, at = 1; const uint64_t n = j.node[0].n; for (uint64_t z = 0; z < n; z++, at = wj_next(&j, at)) { const int64_t q = ov_get(&j, (int64_t)at, "name"); char *nm = q >= 0 && j.node[q].t == WJ_STR ? vu_dup((const char *)j.text + j.node[q].v.s.a, (size_t)j.node[q].v.s.b) : NULL; const int64_t r = nm ? vdb_rows(d, nm, no, sizeof no) : -1; if (r > 0) rows += (uint64_t)r; free(nm); } vu_f(&k->state, ",\"tables\":%llu,\"rows\":%llu", VU_U(n), VU_U(rows)); }
        (void)vdb_close(d, no, sizeof no);
    }
    else if (i->kind == PK_DATA) { W5FileTables f; if (!w5file_tables(path, &f, no, sizeof no)) { uint64_t rows = 0; for (uint32_t z = 0; z < f.n; z++) rows += f.t[z].rows; vu_f(&k->state, ",\"tables\":%u,\"rows\":%llu", f.n, VU_U(rows)); w5file_tables_free(&f); } }
    uint8_t h[HDR_READ]; memset(h, 0, sizeof h); const int fd = v9_open(path, O_RDONLY | O_CLOEXEC | O_BINARY); const int64_t got = fd < 0 ? 0 : v9_pread(fd, h, sizeof h, 0); if (fd >= 0) v9_close_fd(fd);
    if (got == HDR_READ && vcol_hdr_prefix_ok(h) && vcol_hdr_placed(h)) { qv_hex(h + vcol_hdr_id_at(h) + 8, 16, hex); vu_f(&k->state, ",\"id\":\"%s\",\"%s\":%llu", hex, h[VCOL_OFF_STATE] & VCOL_S_VERSION ? "version" : "number", VU_U(vcf_g(h + vcol_hdr_id_at(h)))); }
    vt_code = 0; wj_free(&j); free(t.p); vu_s(&k->state, "}");
}
static int pk_write(PkPack *k, const char *to, uint64_t part, int pct, WJBuf *out) {
    char *err = k->err; const size_t errlen = k->errlen; int rc = VU_OK; PkSink s; memset(&s, 0, sizeof s); s.to = (char *)to; s.piece = part; uint8_t id[16], h[PK_START], sha[32], whole[32]; Sha all; const uint8_t two = 2; WJBuf l = {0};
    if (v9_random_bytes(id, 16)) return vu_fail(err, errlen, VU_E_IO, "no random numbers");
    (void)pk_item(k, "state.json", PK_STATE); uint64_t size = 0; for (uint32_t z = 0; z < k->n; z++) size += VCF_ENTRY + strlen(k->i[z].name);
    uint64_t at = VCF_UP(PK_START + size), end = PK_START + size; uint8_t *b = (uint8_t *)edit_xmalloc(1 << 20);
    for (int turn = 0; turn < 3 && !rc; turn++) for (uint32_t z = 0; z < k->n && !rc; z++) {      /* Config.vcol first, state.json last */
        PkItem *i = &k->i[z]; if ((i->kind == PK_CONF ? 0 : i->kind == PK_STATE ? 2 : 1) != turn) continue;
        const char *src = i->tmp ? i->tmp : i->db ? NULL : i->src;   /* NULL: what is in memory */
        if (i->db) { if (!(i->tmp = tmp_name(to, "data"))) { rc = VU_SYS(to); break; } if ((rc = vu_copy_as(i->src, i->tmp, VU_CREATE, 0, err, errlen))) break; src = i->tmp; }      /* one state of it, with what is in its log, while others go on */
        if (i->kind == PK_STATE) { vu_f(&i->mem, "{\"packed\":%lld,\"by\":", (long long)vu_now_ms()); vu_q(&i->mem, VCOL_VERSION); vu_s(&i->mem, ",\"files\":["); wjb_put(&i->mem, k->state.p, k->state.n); vu_s(&i->mem, "],\"logs\":["); wjb_put(&i->mem, k->logs.p, k->logs.n); vu_s(&i->mem, "]}"); }
        i->at = at; Sha one; sha_init_big(&one); V9Stat st; const int fd = src ? v9_open(src, (O_RDONLY | O_CLOEXEC) | O_BINARY) : -1; if (src && (fd < 0 || v9_fstat(fd, &st))) rc = VU_SYS(src); i->len = rc ? 0 : src ? (uint64_t)st.st_size : i->mem.n;
        for (uint64_t x = 0; x < i->len && !rc;) { uint64_t m = i->len - x < 1 << 20 ? i->len - x : 1 << 20; const uint8_t *p = b; if (src) { const int64_t is = v9_pread(fd, b, (size_t)m, x); if (is <= 0) { rc = vu_fail(err, errlen, VU_E_IO, "%s: cannot be read", src); break; } m = (uint64_t)is; } else p = i->mem.p + x; sha_update(&one, p, (size_t)m); if (ps_put(&s, p, m, at + x)) rc = VU_SYS(to); x += m; if (wk_stopped()) rc = vu_fail(err, errlen, WK_GONE, "cancelled"); }
        sha_final(&one, i->sha); if (fd >= 0) v9_close_fd(fd);
        if (!rc && i->kind <= PK_DIFF && i->kind != PK_CONF) pk_facts(k, i, src);
        if (i->tmp) { v9_unlink(i->tmp); tmp_beside(i->tmp); free(i->tmp); i->tmp = NULL; }
        end = i->len ? at + i->len : end; at = VCF_UP(at + (i->len ? i->len : 1));
    }
    if (!rc) {
        VcfEnt *e = (VcfEnt *)edit_xcalloc((k->n + 1ull) * sizeof *e); char why[300]; sha_init_big(&all); sha_update(&all, &two, 1);
        for (uint32_t z = 0; z < k->n; z++) { const PkItem *i = &k->i[z]; e[z].kind = i->kind; e[z].no = z + 1; e[z].name = i->name; e[z].place = i->at; e[z].len = e[z].room = i->len; memcpy(e[z].sha, i->sha, 32); sha_update(&all, i->sha, 32); }
        for (uint32_t z = 0; z < k->n; z++) if (e[z].place + e[z].room > end) end = e[z].place + e[z].room;
        vcf_list_put(e, k->n, 1, &l); free(e); pk_head(h, VCOL_SORT_PACKAGE, id); hdr_p64(h + 96, k->n); v9_sha256(l.p, (size_t)l.n, h + 144); sha_final(&all, h + 176); hdr_p64(h + 272, PK_START); hdr_p64(h + 280, l.n);
        if (vcol_safe_list(l.p, (size_t)l.n, k->n, PK_START + l.n, end, 1, why, sizeof why)) rc = vu_fail(err, errlen, VU_E_ARG, "these files cannot go into one package: %s", why);
        else { static const uint8_t none[1]; pk_sign(h, end, whole); if (s.end < end) rc = ps_put(&s, none, 1, end - 1) ? VU_SYS(to) : VU_OK; if (!rc && (ps_put(&s, l.p, l.n, PK_START) || ps_put(&s, h, sizeof h, 0))) rc = VU_SYS(to); }
    }
    for (uint32_t z = 0; z < s.n && !rc && part; z++) {               /* each part says what it is */
        const uint64_t a = z * part, len = z + 1 < s.n ? part : end - a; Sha one; sha_init_big(&one); if (v9_ftruncate(s.fd[z], PK_START + len)) { rc = VU_SYS(to); break; }
        for (uint64_t x = 0; x < len && !rc;) { const int64_t is = v9_pread(s.fd[z], b, len - x < 1 << 20 ? (size_t)(len - x) : 1u << 20, PK_START + x); if (is <= 0) rc = VU_SYS(to); else { sha_update(&one, b, (size_t)is); x += (uint64_t)is; } }
        pk_head(h, VCOL_SORT_PART, id); memcpy(h + 144, whole, 32); sha_final(&one, h + 176); vcf_p4(h + 272, z + 1); vcf_p4(h + 276, s.n); hdr_p64(h + 280, a); hdr_p64(h + 288, len); hdr_p64(h + 296, end); pk_sign(h, PK_START + len, sha); if (!rc && vgd_out(s.fd[z], h, sizeof h, 0)) rc = VU_SYS(to);
    }
    for (uint32_t z = 0; z < s.n; z++) { if (!rc && sys_flush(s.fd[z])) rc = VU_SYS(to); if (v9_close_fd(s.fd[z]) && !rc) rc = VU_SYS(to); if (!rc && pct && fec_add_kept(s.tmp[z], (uint8_t)pct, NULL, 0, NULL, err, errlen)) rc = vu_classify(0, err); }
    uint64_t bytes = 0; WJBuf names = {0}; char **final = (char **)edit_xcalloc((s.n + 1ull) * sizeof *final); V9Stat st;
    for (uint32_t z = 0; z < s.n && !rc; z++) {
        WJBuf w = {0}; const size_t n = strlen(to) - 9; if (part) { wjb_put(&w, to, n); vu_f(&w, "-%u-of-%u.pkg.vcol", z + 1, s.n); } else vu_s(&w, to); wjb_put(&w, "", 1); final[z] = (char *)w.p;
        if (!v9_stat(final[z], &st)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", final[z]);
    }
    uint32_t done = 0; name_own++;
    for (; done < s.n && !rc; done++) { if (!v9_stat(s.tmp[done], &st)) bytes += (uint64_t)st.st_size; if (v9_rename_replace(s.tmp[done], final[done])) { rc = VU_SYS(final[done]); break; } vu_s(&names, names.n ? "," : ""); vu_q(&names, final[done]); }
    name_own--;
    if (rc) { for (uint32_t z = 0; z < s.n; z++) v9_unlink(z < done ? final[z] : s.tmp[z]); }      /* all parts, or none */
    else { char *d = vu_dir_of(to); v9_fsync_dir(*d ? d : "."); free(d); vu_s(out, "{\"written\":["); wjb_put(out, names.p, names.n); vu_f(out, "],\"files\":%u,\"bytes\":%llu,\"left_out\":[", k->n, VU_U(bytes)); wjb_put(out, k->out.p, k->out.n); vu_s(out, "],\"tells\":["); wjb_put(out, k->tells.p, k->tells.n); vu_f(out, "],\"other_events\":%llu}", VU_U(k->others)); }
    for (uint32_t z = 0; z < s.n; z++) { tmp_beside(s.tmp[z]); free(s.tmp[z]); free(final[z]); }
    free(final); free(s.fd); free(s.tmp); free(names.p); free(b); free(l.p); return rc;
}
static int pk_ends(const char *p) { const size_t n = strlen(p); return n > 9 && !strcmp(p + n - 9, ".pkg.vcol") && *vcf_last(p) != '.'; }
static int pk_pack(LpOpt *o, WJBuf *out, char *err, size_t errlen) {
    uint32_t n = 0; const char *const *what = lp_texts(o, "what", &n), *to = lp_text(o, "to"); PkPack k; memset(&k, 0, sizeof k); k.err = err; k.errlen = errlen; k.history = !lp_get(o, o->x, "history") || lp_flag(o, "history"); k.versions = !lp_get(o, o->x, "versions") || lp_flag(o, "versions");
    const int64_t part = lp_in(o, o->x, "part", 0, 0, INT64_MAX / 4), pct = lp_in(o, o->x, "repair", 5, 0, 50); int rc = o->rc, some = 0; char *mine = NULL; PkOwns own = {0}; V9Stat st;
    if (!rc && !n) rc = vu_fail(err, errlen, VU_E_ARG, "'what' names files or a folder");
    if (!rc && part && part < 65536) rc = vu_fail(err, errlen, VU_E_ARG, "a part has at least 65536 bytes");
    if (!rc && !to) { const char *b = vcf_last(what[0]); size_t z = strlen(b); if (z > 8 && !strcmp(b + z - 8, ".ptn.lku")) z -= 8; else if (z > 5 && !strcmp(b + z - 5, ".vcol")) z -= 5; WJBuf w = {0}; if (!z || !strcmp(b, ".") || !strcmp(b, "..")) rc = vu_fail(err, errlen, VU_E_ARG, "'to' is missing"); else { wjb_put(&w, what[0], (uint64_t)(b - what[0]) + z); vu_s(&w, ".pkg.vcol"); wjb_put(&w, "", 1); to = mine = (char *)w.p; } }
    if (!rc && !pk_ends(to)) rc = vu_fail(err, errlen, VU_E_ARG, "%s: a package is called NAME.pkg.vcol", to);
    if (!rc && !v9_stat(to, &st)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", to);
    k.near_ = to;
    if (!rc && n == 1 && !v9_stat(what[0], &st) && V9_ISDIR(st.st_mode)) rc = pk_folder(&k, what[0], "", 0, &some);
    else if (!rc && n == 1 && plk_is_name(what[0])) rc = pk_set(&k, what[0]);
    else if (!rc) {
        for (uint32_t z = 0; z < n && !rc; z++) { const char *b = vcf_last(what[z]); if (v9_stat(what[z], &st)) rc = VU_SYS(what[z]); else if (V9_ISDIR(st.st_mode) || plk_is_name(what[z])) rc = vu_fail(err, errlen, VU_E_ARG, "%s: a folder or a set goes alone into a package", what[z]); else if (pk_has(&k, b)) rc = vu_fail(err, errlen, VU_E_EXISTS, "two files are called %s", b); else rc = pk_data(&k, &own, what[z], "", 1); }
        const int bad = pk_conf_add(&k, &own, "", err, errlen); if (!rc) rc = bad;
    }
    int data = 0; for (uint32_t z = 0; z < k.n; z++) data |= k.i[z].kind == PK_DATA;
    if (!rc && !data) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no Vcol file here");
    if (!rc) rc = pk_logs(&k, &o->d, ov_get(&o->d, o->x, "logs"));
    if (!rc) rc = pk_write(&k, to, (uint64_t)part, (int)pct, out);
    for (uint32_t z = 0; z < k.n; z++) { if (k.i[z].tmp) { v9_unlink(k.i[z].tmp); free(k.i[z].tmp); } free(k.i[z].name); free(k.i[z].src); free(k.i[z].mem.p); }
    free(k.i); free(k.out.p); free(k.tells.p); free(k.state.p); free(k.logs.p); free(mine); free((void *)what); return rc;
}

/* ================================================================ list, check, unpack, join */

static int pk_digest(Pkg *p, const PkEnt *e, int to, char *err, size_t errlen) {      /* to: -1, or where the bytes go */
    uint8_t *b = (uint8_t *)edit_xmalloc(1 << 20), sha[32]; Sha h; sha_init_big(&h); int rc = VU_OK;
    for (uint64_t x = 0; x < e->len && !rc;) { const uint64_t m = e->len - x < 1 << 20 ? e->len - x : 1 << 20; if (pk_read(p, b, m, e->at + x)) rc = VU_SYS(p->path); else { sha_update(&h, b, (size_t)m); if (to >= 0 && vgd_out(to, b, m, x)) rc = VU_SYS("the new file"); } x += m; if (wk_stopped()) rc = vu_fail(err, errlen, WK_GONE, "cancelled"); }
    sha_final(&h, sha); if (!rc && memcmp(sha, e->sha, 32)) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: %s in it is damaged", p->path, e->name);
    free(b); return rc;
}
/* data from somebody else: a copy on the disk, which the checks for such files go through, tables and all */
static int pk_stranger(Pkg *p, const PkEnt *e, char *err, size_t errlen) {
    char *dir = NULL, *near_ = NULL, *tmp = NULL; int rc = vos_dir(VOS_TMP, 1, &dir, err, errlen); if (rc) return rc;
    near_ = vu_path(dir, "stranger.vcol"); const int fd = (tmp = tmp_name(near_, "pkg")) ? v9_open(tmp, (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600) : -1;
    if (fd < 0) rc = VU_SYS(near_); else { rc = pk_digest(p, e, fd, err, errlen); if (v9_close_fd(fd) && !rc) rc = VU_SYS(tmp); }
    if (!rc) {
        W5SafeOpt o; memset(&o, 0, sizeof o); W5SafeTable *t = NULL; uint32_t n = 0; char why[600] = ""; rc = w5_safe_tables(tmp, &o, &t, &n, why, sizeof why);
        for (uint32_t k = 0; k < n && !rc; k++) if (t[k].rows || !*t[k].name) { char *at = *t[k].name ? vdb_address(tmp, t[k].database, t[k].name) : v9_strdup(tmp); W5Many *s = w5set_open_safe(at, &o, NULL, why, sizeof why); if (!s) rc = VU_E_CORRUPT; w5set_close(s); free(at); }
        w5_safe_tables_free(t, n); if (rc) rc = vu_fail(err, errlen, rc < 0 && rc > -100 ? rc : VU_E_CORRUPT, "%s: %s", e->name, *why ? why : "refused");
    }
    if (tmp) { v9_unlink(tmp); tmp_beside(tmp); }
    free(tmp); free(near_); free(dir); return rc;
}
static int pk_check_one(Pkg *p, const PkEnt *e, const char *folder, int stranger, char *err, size_t errlen) {
    int rc = pk_digest(p, e, -1, err, errlen); if (rc) return rc;
    if (e->kind == PK_CONF) {
        uint8_t *b = NULL; VcfState *s = pk_conf(p, e, &b, err, errlen); if (!s) return vu_classify(0, err);
        char *dir = vu_dup(e->name, (size_t)(vcf_last(e->name) - e->name)), *at = lock_path(folder, "/"), *in = lock_path(at, dir);
        for (uint32_t k = 0; k < s->n && !rc; k++) { char *q = lock_path(in, s->e[k].name); if ((rc = vca_right(q, &s->e[k], err, errlen))) vfi_clean(err); free(q); }
        free(dir); free(at); free(in); vcf_let(s); free(b);
    } else if (e->kind == PK_DATA) { uint8_t h[HDR_READ]; memset(h, 0, sizeof h); if (e->len < 256 || pk_read(p, h, e->len < HDR_READ ? e->len : HDR_READ, e->at) || !vcol_hdr_prefix_ok(h)) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: this is no Vcol file", e->name); else if (stranger) rc = pk_stranger(p, e, err, errlen); }
    else if (e->kind == PK_DIFF) {                                    /* what it is made from has to be here, too */
        const char *v = strstr(e->name, ".versions/"); int base = 0; for (uint32_t k = 0; v && k < p->n; k++) base |= p->e[k].kind == PK_DATA && !strncmp(p->e[k].name, e->name, (size_t)(v - e->name)); if (!base) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: the file that this one is a difference of is not in the package", e->name);
    }
    return rc;
}
/* a folder that this call made, with all that is in it */
static void pk_clear(const char *dir, int deep) {
    char **name = NULL, *at = lock_path(dir, "/"); const int64_t n = deep > 40 ? -1 : sys_names(dir, &name); V9Stat st;
    for (int64_t k = 0; k < n; k++) { char *q = lock_path(at, name[k]); if (strcmp(name[k], ".") && strcmp(name[k], "..")) { if (!v9_stat(q, &st) && V9_ISDIR(st.st_mode)) pk_clear(q, deep + 1); else v9_unlink(q); } free(q); free(name[k]); }
    if (n >= 0) free(name);
    free(at); (void)cv_rmdir(dir);
}
static int pk_mkdirs(char *path, size_t from, char *err, size_t errlen) { for (char *q = path + from; (q = strchr(q, '/')); q++) { *q = 0; const int no = v9_mkdir(path) && errno != EEXIST; if (no) { const int rc = VU_SYS(path); *q = '/'; return rc; } *q = '/'; } return VU_OK; }
static int pk_unpack(Pkg *p, const char *to, const char *as, int stranger, int *code, WJBuf *out, char *err, size_t errlen) {
    char *folder = NULL; int rc = VU_OK, made = 0; V9Stat st; uint32_t done = 0; char *own = NULL; const char *stem = NULL; char *base = *to ? vu_join(to, "") : v9_strdup("");
    if (*to && v9_stat(to, &st)) { if (errno != ENOENT || v9_mkdir(to)) { rc = VU_SYS(to); free(base); return rc; } made = 1; } else if (*to && !V9_ISDIR(st.st_mode)) { free(base); return vu_fail(err, errlen, VU_E_ARG, "%s: this is no folder", to); }
    size_t nb = strlen(base); if (nb && base[nb - 1] != '/'
#ifdef _WIN32
        && base[nb - 1] != '\\'
#endif
        ) { char *q = lock_path(base, "/"); free(base); base = q; nb++; }
    if (as) {                                                         /* the only file of data gets another name, and everything beside it */
        const size_t z = strlen(as); if (z > 5 && !strcmp(as + z - 5, ".vcol")) as = own = vu_dup(as, z - 5);
        int many = 0; for (uint32_t k = 0; k < p->n; k++) if (p->e[k].kind == PK_DATA && !strstr(p->e[k].name, ".versions/") && !strstr(p->e[k].name, ".vcol.data/")) { stem = p->e[k].name; many++; }
        if (many != 1 || strchr(stem, '/') || strpbrk(as, "/\\:") || !*as || *as == '.') rc = vu_fail(err, errlen, VU_E_ARG, "'as' is the new name of a package with one file");
    }
    const char *plain = stem ? stem : ""; const size_t ns = strlen(plain) > 5 && !strcmp(plain + strlen(plain) - 5, ".vcol") ? strlen(plain) - 5 : strlen(plain); char *work = NULL;
    if (!rc && as) { char *t = lock_path(base, as), *f = lock_path(t, ".vcol"); if (vu_exists(f)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", f); else if (!(work = tmp_name(f, "unpack")) || v9_mkdir_own(work)) rc = VU_SYS(f); free(t); free(f); }
    char *at = work ? lock_path(work, "/") : v9_strdup(base); const size_t na = strlen(at);
    if (!rc) rc = pk_mount(p->path, &folder, NULL, err, errlen);
    for (uint32_t k = 0; k < p->n && !rc; k++) rc = pk_check_one(p, &p->e[k], folder, stranger, err, errlen);      /* everything first */
    WJBuf logs = {0}; { const char *nm = vcf_last(p->path); size_t z = strlen(nm); if (z > 9 && !strcmp(nm + z - 9, ".pkg.vcol")) z -= 9; if (as) vu_s(&logs, as); else wjb_put(&logs, nm, z); vu_s(&logs, ".logs"); wjb_put(&logs, "", 1); }
    for (int turn = 0; turn < 3 && !rc; turn++) for (uint32_t k = 0; k < p->n && !rc; k++) {      /* 0: is a name taken? 1: the files, 2: each Config.vcol */
        const PkEnt *e = &p->e[k]; if (e->kind == PK_STATE || (turn == 1 && e->kind == PK_CONF) || (turn == 2 && e->kind != PK_CONF)) continue;
        char *q; if (e->kind == PK_LOG) { char *l = lock_path(base, (const char *)logs.p); q = lock_path(l, e->name + 4); free(l); } else q = lock_path(at, e->name);      /* logs/x -> NAME.logs/x */
        if (e->kind != PK_CONF) {
            if (!turn) { if (vu_exists(q)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", q); }
            else if (!(rc = pk_mkdirs(q, e->kind == PK_LOG ? nb : na, err, errlen))) {
                VuStage g; if (!(rc = vu_stage_open(q, &g, err, errlen))) { const int fd = v9_open(g.tmp, (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0644); if (fd < 0) rc = VU_SYS(g.tmp); else { rc = pk_digest(p, e, fd, err, errlen); if (!rc && sys_flush(fd)) rc = VU_SYS(g.tmp); if (v9_close_fd(fd) && !rc) rc = VU_SYS(g.tmp); } if (rc) vu_stage_abort(&g); else rc = vu_stage_commit(&g, VU_CREATE, NULL, err, errlen); }
                if (!rc) { vu_s(out, done++ ? "," : ""); vu_q(out, q); }
            }
        } else {
            uint8_t *b = NULL; VcfState *s = pk_conf(p, e, &b, err, errlen); char *dir = vu_dup(q, (size_t)(vcf_last(q) - q)); if (!s) rc = vu_classify(0, err);
            VcfOp *op = (VcfOp *)edit_xcalloc(((s ? s->n : 0) + 1ull) * sizeof *op); uint32_t m = 0;
            for (uint32_t z = 0; s && z < s->n && !rc; z++) {
                char *w = lock_path(dir, s->e[z].name); *code |= s->e[z].kind == VCF_QV;
                if (!turn) { if (!v9_stat(w, &st)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", w); else if (errno != ENOENT && errno != ENOTDIR) rc = VU_SYS(w); }
                else { char *f1 = lock_path(folder, "/"), *rel = vu_dup(e->name, (size_t)(vcf_last(e->name) - e->name)), *f2 = lock_path(f1, rel), *f3 = lock_path(f2, s->e[z].name); const int fd = v9_open(f3, (O_RDONLY | O_CLOEXEC) | O_BINARY); if (fd < 0) rc = VU_SYS(f3); else { op[m].op = VCF_PUT; op[m].name = s->e[z].name; op[m].fd = fd; op[m].excl = 1; op[m].n = s->e[z].len; op[m].ms = s->e[z].ms; op[m++].mode = 0644; } free(f1); free(rel); free(f2); free(f3); }
                free(w);
            }
            if (turn && !rc && m) { if (!(rc = pk_mkdirs(q, na, err, errlen)) && vcf_commit(q, op, m)) rc = VU_SYS(q); if (!rc) { vu_s(out, done++ ? "," : ""); vu_q(out, q); } }
            for (uint32_t z = 0; z < m; z++) v9_close_fd(op[z].fd);
            free(op); vcf_let(s); free(b); free(dir);
        }
        free(q);
    }
    if (!rc && work) { char *a = lock_path(at, stem), *t = lock_path(base, as), *f = lock_path(t, strlen(plain) > ns ? ".vcol" : ""); rc = vdb_move(a, f, err, errlen); if (!rc) { out->n = 0; vu_q(out, f); } free(a); free(t); free(f); }
    if (work) pk_clear(work, 0);
    if (rc && made) (void)cv_rmdir(to);
    if (folder) vfi_unmount(folder);
    free(folder); free(work); free(at); free(base); free(own); free(logs.p); return rc;
}
static int pk_go(LpOpt *o, WJBuf *out, char *err, size_t errlen) {
    const char *what = lp_text(o, "do"), *path = lp_text(o, "path"), *to = lp_text(o, "to"), *as = lp_text(o, "as"); const int stranger = lp_flag(o, "untrusted"); Pkg *p = NULL; int rc = o->rc; if (rc) return rc;
    if (what && !strcmp(what, "pack")) return pk_pack(o, out, err, errlen);
    if (!path) return vu_fail(err, errlen, VU_E_ARG, "'path' is missing");
    if (!what || (strcmp(what, "list") && strcmp(what, "check") && strcmp(what, "unpack") && strcmp(what, "join"))) return lp_bad(o, "do", "pack, list, check, unpack or join");
    if ((rc = pk_open(path, &p, err, errlen))) return rc;
    if (!strcmp(what, "list")) {
        char hex[65]; qv_hex(p->p.id, 16, hex); vu_s(out, "{\"id\":"); vu_q(out, hex); vu_f(out, ",\"parts\":%u,\"bytes\":%llu,\"files\":[", p->parts ? p->parts : 1, VU_U(p->size));
        for (uint32_t k = 0; k < p->n; k++) { const PkEnt *e = &p->e[k]; qv_hex(e->sha, 32, hex); vu_s(out, k ? ",{\"name\":" : "{\"name\":"); vu_q(out, e->name); vu_f(out, ",\"kind\":\"%s\",\"bytes\":%llu,\"digest\":\"%s\"", pk_kind(e->kind), VU_U(e->len), hex);
            if (e->kind == PK_CONF) { uint8_t *b = NULL; VcfState *s = pk_conf(p, e, &b, err, errlen); if (!s) { rc = vu_classify(0, err); break; } vu_s(out, ",\"files\":["); for (uint32_t z = 0; z < s->n; z++) { vu_s(out, z ? ",{\"name\":" : "{\"name\":"); vu_q(out, s->e[z].name); vu_f(out, ",\"kind\":\"%s\",\"bytes\":%llu}", vca_kind(s->e[z].kind), VU_U(s->e[z].len)); } vu_s(out, "]"); vcf_let(s); free(b); }
            vu_s(out, "}"); }
        const PkEnt *e = pk_find(p, "state.json"); vu_s(out, "],\"state\":"); uint8_t *b = e && e->len < 64u << 20 && !rc ? pk_whole(p, e, err, errlen) : NULL; WJDoc j; wj_init(&j); if (b && !wj_parse(&j, b, e->len)) wj_dump(&j, 0, 0, out); else vu_s(out, "null"); wj_free(&j); free(b); vu_s(out, "}");
    } else if (!strcmp(what, "check")) {
        char *folder = NULL, why[600]; uint32_t wrong = 0; if (!(rc = pk_mount(path, &folder, NULL, err, errlen))) {
            vu_s(out, "{\"files\":["); for (uint32_t k = 0; k < p->n && !rc; k++) { const int bad = pk_check_one(p, &p->e[k], folder, stranger, why, sizeof why); if (bad == WK_GONE) rc = vu_fail(err, errlen, WK_GONE, "cancelled"); wrong += bad != 0; vu_s(out, k ? ",{\"name\":" : "{\"name\":"); vu_q(out, p->e[k].name); vu_f(out, ",\"ok\":%s", bad ? "false" : "true"); if (bad) { vu_s(out, ",\"why\":"); vu_q(out, why); } vu_s(out, "}"); }
            vu_f(out, "],\"wrong\":%u}", wrong); vfi_unmount(folder); free(folder); vt_code = 0;
        }
    } else if (!strcmp(what, "unpack")) { WJBuf w = {0}; int code = 0; if (!(rc = pk_unpack(p, to ? to : "", as, stranger, &code, &w, err, errlen))) { vu_s(out, "{\"files\":["); wjb_put(out, w.p, w.n); vu_s(out, code ? "],\"programs\":true}" : "]}"); } free(w.p); }
    else {
        V9Stat st; char *tmp = NULL; int fd = -1; uint8_t *b = (uint8_t *)edit_xmalloc(1 << 20);
        if (!to || !pk_ends(to)) rc = vu_fail(err, errlen, VU_E_ARG, "'to' is the name of the package: NAME.pkg.vcol"); else if (!v9_stat(to, &st)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", to);
        else if (!(tmp = tmp_name(to, "new")) || (fd = v9_open(tmp, (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0666)) < 0) rc = VU_SYS(to);
        for (uint32_t k = 0; k < p->n && !rc; k++) rc = pk_digest(p, &p->e[k], -1, err, errlen);
        for (uint64_t x = 0; x < p->size && !rc;) { const uint64_t m = p->size - x < 1 << 20 ? p->size - x : 1 << 20; if (pk_read(p, b, m, x) || vgd_out(fd, b, m, x)) rc = VU_SYS(to); x += m; }
        if (fd >= 0) { if (!rc && sys_flush(fd)) rc = VU_SYS(to); if (v9_close_fd(fd) && !rc) rc = VU_SYS(to); }
        if (!rc && fec_add_kept(tmp, 5, NULL, 0, NULL, err, errlen)) rc = vu_classify(0, err);
        if (!rc) { name_own++; if (v9_rename_replace(tmp, to)) rc = VU_SYS(to); name_own--; }
        if (rc && fd >= 0) v9_unlink(tmp);
        if (tmp) tmp_beside(tmp);
        free(tmp); free(b); if (!rc) { vu_s(out, "{\"written\":["); vu_q(out, to); vu_s(out, "]}"); }
    }
    pk_let(p); return rc;
}
int vcol_package_is(const char *path) { return path ? pk_sort(path) : 0; }
int vcol_package_mount(const char *path, char **folder, char **one, char *err, size_t errlen) { VU_ERR; return path && folder && one ? pk_mount(path, folder, one, err, errlen) : vu_fail(err, errlen, VU_E_ARG, "invalid argument"); }
void vcol_package_unmount(const char *folder) { if (folder) vfi_unmount(folder); }
int vcol_package(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; if (!ask || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    if (!vcol_safe_here()) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "this library was built without the checker in Rust, so it knows no packages");
    const uint64_t at = out->n; LpOpt o; int rc = lp_open(&o, ask, n, " do what to path as part logs history versions repair untrusted ", err, errlen); if (!rc && !(rc = pk_go(&o, out, err, errlen))) rc = o.rc;
    if (rc) out->n = at;
    lp_close(&o); return rc;
}
