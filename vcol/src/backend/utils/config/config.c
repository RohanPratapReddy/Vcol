/* config.c: see config.h. Part of vcol.c, right behind the locks (utils/os/os.c). Commands: ask.c */
#include "config.h"

enum { VCF_PLK = 1, VCF_VVL, VCF_QV, VCF_DV, VCF_HIST, VCF_SIG, VCF_DB, VCF_AV, VCF_BV, VCF_FV, VCF_LOG, VCF_OTHER = 255 };
static const struct { const char *end; uint8_t kind, own; } vcf_ends[] = {{".ptn.lku", VCF_PLK, 1}, {".ver.lku", VCF_VVL, 1}, {".qvcol", VCF_QV, 0}, {".dvcol", VCF_DV, 0}, {".vcol.hist", VCF_HIST, 1}, {".vcol.sig", VCF_SIG, 0}, {".vcol.db", VCF_DB, 0}, {".avcol", VCF_AV, 0}, {".vvcol", VCF_BV, 0}, {".fvcol", VCF_FV, 0}, {".vcol.log", VCF_LOG, 1}};
#define VCF_WHOLE(k) (((k) >= VCF_HIST && (k) <= VCF_DB) || (k) == VCF_LOG)      /* the name of the data stands in it with its ending: sales.vcol.hist, but sales.dvcol */
static int vcf_lists(int kind) { return kind == VCF_QV || kind == VCF_DV || (kind >= VCF_AV && kind <= VCF_FV); }      /* a list of objects with repair bytes: it can mend itself, and refuses what is wrong */
#define VCF_SAVE ".vcol.save"                                         /* when a file is saved by itself (utils/autosave). In the list it is of the kind "other": every version keeps such a file as it is */
#define VCF_NAME "Config.vcol"
#define VCF_PAGE 4096ull
#define VCF_FIRST (3 * VCF_PAGE)
#define VCF_ENTRY 96u                                                 /* in the list of a package, and in a Config.vcol from before there were uids */
#define VCF_ENTRY_UID 160u
#define VCF_WIDE(form) ((form) == 2 ? VCF_ENTRY_UID : VCF_ENTRY)
#define VCF_ROOT 160u
#define VCF_FILES 100000u
#define VCF_UP(n) (((n) + VCF_PAGE - 1) & ~(VCF_PAGE - 1))
#define VCF_SMALL (1u << 20)                                          /* lookup files up to here are read as a whole, and hold nobody up */
#define VCF_READ_MS 2000

typedef struct { uint8_t kind, own, sha[32], uid[VCOL_UID_LEN]; uint32_t no; uint64_t place, len, room, ms, gen; char *name; } VcfEnt;
typedef struct { uint32_t refs; int form; uint8_t id[32]; uint64_t gen, at, size, next, end; uint32_t n; VcfEnt *e; } VcfState;      /* never changed once it is there */

static int vt_alone(const char *file);                                 /* db/db.c: nobody holds its .readers */
static int vcf_fail(int code, const char *f, ...) {
    va_list a; va_start(a, f); vsnprintf(vcf_text, sizeof vcf_text, f, a); va_end(a);
    vcf_code = code; errno = EBADMSG; return -1;
}
static uint64_t vcf_g(const uint8_t *p) { uint64_t v = 0; for (int k = 7; k >= 0; k--) v = v << 8 | p[k]; return v; }
static void vcf_p(uint8_t *p, uint64_t v) { for (int k = 0; k < 8; k++) p[k] = (uint8_t)(v >> 8 * k); }
static uint32_t vcf_g4(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void vcf_p4(uint8_t *p, uint32_t v) { for (int k = 0; k < 4; k++) p[k] = (uint8_t)(v >> 8 * k); }

/* ================================================================ names */

static const char *vcf_last(const char *path) {
    const char *a = path;
    for (const char *q = path; *q; q++) if (*q == '/'
#ifdef _WIN32
        || *q == '\\' || (*q == ':' && q == path + 1)
#endif
        ) a = q + 1;
    return a;
}
static uint8_t vcf_kind(const char *name, int *own) {
    const size_t n = strlen(name);
    for (size_t k = 0; k < sizeof vcf_ends / sizeof *vcf_ends; k++) { const size_t m = strlen(vcf_ends[k].end); if (n > m && !memcmp(name + n - m, vcf_ends[k].end, m)) { if (own) *own = vcf_ends[k].own; return vcf_ends[k].kind; } }
    if (own) *own = 0;
    return VCF_OTHER;
}
static int vcf_save(const char *name) { const size_t n = strlen(name), m = sizeof VCF_SAVE - 1; return n > m && !memcmp(name + n - m, VCF_SAVE, m); }
static int vcf_is(const char *path) {
    if (!path || vfi_locked) return 0;
    const size_t n = strlen(path);
    if (n < 6 || (path[n - 1] != 'u' && path[n - 1] != 'l' && path[n - 1] != 't' && path[n - 1] != 'g' && path[n - 1] != 'b' && path[n - 1] != 'e')) return 0;      /* most names end here */
    const char *name = vcf_last(path);
    if ((vcf_kind(name, NULL) == VCF_OTHER && !vcf_save(name)) || strpbrk(path, "\x1f\x1e") || strlen(name) > 1000 || !strncmp(name, "ucred.vcol", 10) || (!strncmp(name, "approved-", 9) && strlen(name) == 47)) return 0;      /* 47: what is approved on this computer never goes in (qv_seen_path) */
#ifdef _WIN32
    if (strchr(name, ':') || strstr(path, ".versions\\") || strstr(path, ".kept\\")) return 0;
#endif
    return !strstr(path, ".versions/") && !strstr(path, ".kept/") && !strchr(name, ':') && !strchr(name, '\\');      /* what stands in the folder of versions is data */
}
static char *vcf_of(const char *path) {                               /* the Config.vcol of the folder in which path is */
    const char *a = path, *z = path + strcspn(path, "\x1f\x1e");
    for (const char *q = path; q < z; q++) if (*q == '/'
#ifdef _WIN32
        || *q == '\\' || (*q == ':' && q == path + 1)
#endif
        ) a = q + 1;
    char *p = (char *)edit_xmalloc((size_t)(a - path) + sizeof VCF_NAME);
    memcpy(p, path, (size_t)(a - path)); memcpy(p + (a - path), VCF_NAME, sizeof VCF_NAME);
    return p;
}

/* ================================================================ states */

static void vcf_let(VcfState *s) {
    if (!s || __atomic_sub_fetch(&s->refs, 1, __ATOMIC_ACQ_REL)) return;
    for (uint32_t k = 0; k < s->n; k++) free(s->e[k].name);
    free(s->e); free(s);
}
static VcfState *vcf_keep(VcfState *s) { if (s) __atomic_add_fetch(&s->refs, 1, __ATOMIC_ACQ_REL); return s; }
static const VcfEnt *vcf_find(const VcfState *s, const char *name) { for (uint32_t k = 0; s && k < s->n; k++) if (!strcmp(s->e[k].name, name)) return &s->e[k]; return NULL; }
static const VcfEnt *vcf_find_no(const VcfState *s, uint32_t no) { for (uint32_t k = 0; s && k < s->n; k++) if (s->e[k].no == no) return &s->e[k]; return NULL; }

/* what was read last of each: two looks at the roots say whether it is still so. spare: the room of a list that no root names any more, for the next one, if nobody has changed the file since */
typedef struct VcfSeen { struct VcfSeen *next; char *cfg; uint64_t dev, ino; uint8_t root[2 * VCF_ROOT]; VcfState *now, *old; uint64_t spare_at, spare_room, spare_gen; } VcfSeen;
static VcfSeen *vcf_seen; static uint32_t vcf_nseen; static pthread_mutex_t vcf_mu = PTHREAD_MUTEX_INITIALIZER;      /* never held while a file is touched */
static VcfSeen *vcf_seen_of(const char *cfg) { VcfSeen *q = vcf_seen; while (q && strcmp(q->cfg, cfg)) q = q->next; return q; }

/* the end of the contents: a file that is shorter was cut off, though its roots are the same */
static uint64_t vcf_reach(const VcfState *s) { uint64_t n = s->at + s->size; for (uint32_t k = 0; k < s->n; k++) if (s->e[k].place + s->e[k].len > n) n = s->e[k].place + s->e[k].len; return n; }
static int vcf_reader(void *ctx, uint8_t *out, size_t n, uint64_t off) { return vgd_raw(*(const int *)ctx, out, n, off) != (int64_t)n; }
static VcfState *vcf_state_in(const uint8_t *b, const VcolSafeConfig *c, const VcolSafeState *s) {      /* b: its list, which was looked at: is it still the same? */
    uint8_t sha[32];
    v9_sha256(b, (size_t)s->size, sha);
    if (memcmp(sha, s->digest, 32)) { errno = EAGAIN; return NULL; }
    VcfState *t = (VcfState *)edit_xcalloc(sizeof *t);
    t->refs = 1; memcpy(t->id, c->id, 32); t->form = (int)c->form; t->gen = s->gen; t->at = s->at; t->size = s->size; t->next = s->next; t->end = s->end; t->n = (uint32_t)s->files;
    t->e = (VcfEnt *)edit_xcalloc(((size_t)t->n + 1) * sizeof *t->e);
    for (uint32_t k = 0; k < t->n; k++) {
        const uint8_t *p = b + (size_t)k * VCF_WIDE(t->form); VcfEnt *e = &t->e[k]; const uint32_t at = vcf_g4(p + 8), m = vcf_g4(p + 12);
        e->kind = p[0]; e->own = p[2]; e->no = vcf_g4(p + 4); e->place = vcf_g(p + 16); e->len = vcf_g(p + 24); e->room = vcf_g(p + 32); e->ms = vcf_g(p + 40); e->gen = vcf_g(p + 48); memcpy(e->sha, p + 64, 32);
        if (t->form == 2) memcpy(e->uid, p + 96, VCOL_UID_LEN);
        e->name = (char *)edit_xmalloc((size_t)m + 1); memcpy(e->name, b + at, m); e->name[m] = 0;
    }
    return t;
}
static VcfState *vcf_state_of(int fd, const VcolSafeConfig *c, const VcolSafeState *s) {
    uint8_t *b = (uint8_t *)malloc((size_t)s->size + 1);
    if (!b) { errno = ENOMEM; return NULL; }
    if (vgd_raw(fd, b, s->size, s->at) != (int64_t)s->size) { free(b); errno = EIO; return NULL; }
    VcfState *t = vcf_state_in(b, c, s);
    const int e = errno; free(b); errno = e;
    return t;
}
/* On a computer where capitals do not count, Config.vcol may open a table that somebody has called config.vcol. 1: so it is */
static int vcf_other(const char *cfg) {
    char **name = NULL, *dir = v9_strdup(cfg); int found = 0;
    dir[vcf_last(cfg) - cfg] = 0;
    const int64_t n = sys_names(*dir ? dir : ".", &name);
    for (int64_t k = 0; k < n; k++) {
        const size_t m = strlen(name[k]); size_t z = 0;
        while (m == sizeof VCF_NAME - 1 && z < m && (name[k][z] | 32) == (VCF_NAME[z] | 32)) z++;
        if (m == sizeof VCF_NAME - 1 && z == m) found |= strcmp(name[k], VCF_NAME) ? 1 : 2;
        free(name[k]);
    }
    if (n >= 0) free(name);
    free(dir);
    return found == 1;
}
/* 1: *now, and *old when asked for and there is one, both to be given back; st: of the file. 0: there is none. -1: errno; it is refused */
static int vcf_get(const char *cfg, VcfState **now, VcfState **old, V9Stat *st) {
    char why[400] = ""; int rc = -1;
    *now = NULL; if (old) *old = NULL;
    const int fd = vfi_disk_open(cfg, O_RDONLY);
    if (fd < 0) return errno == ENOENT || errno == ENOTDIR ? 0 : -1;
    for (int t = 0, moved = 0; t < 6; t++) {
        uint8_t b[VCF_PAGE + VCF_ROOT], root[2 * VCF_ROOT], again[VCF_PAGE + VCF_ROOT];
        VcolSafeConfig c; V9Stat then;
        if (v9_fstat(fd, st)) break;
        if (!V9_ISREG(st->st_mode)) { snprintf(why, sizeof why, "it is no file"); errno = EBADMSG; break; }
        const int64_t n = vgd_raw(fd, b, sizeof b, VCF_PAGE);
        if (n < 0) break;
        memset(b + n, 0, sizeof b - (size_t)n);
        memcpy(root, b, VCF_ROOT); memcpy(root + VCF_ROOT, b + VCF_PAGE, VCF_ROOT);
        pthread_mutex_lock(&vcf_mu);
        VcfSeen *q = vcf_seen_of(cfg);
        if (q && q->now && q->dev == (uint64_t)st->st_dev && q->ino == (uint64_t)st->st_ino && (uint64_t)st->st_size >= vcf_reach(q->now) && !memcmp(q->root, root, sizeof root)) { *now = vcf_keep(q->now); if (old) *old = vcf_keep(q->old); rc = 1; }
        pthread_mutex_unlock(&vcf_mu);
        if (rc == 1) break;
        int e = EBADMSG;
        if (!vcol_safe_config(vcf_reader, (void *)&fd, (uint64_t)st->st_size, &c, why, sizeof why)) {
            VcfState *a = vcf_state_of(fd, &c, &c.state[0]), *z = a && c.n > 1 ? vcf_state_of(fd, &c, &c.state[1]) : NULL;
            e = errno;
            /* A commit between the size and the roots: the newest state would seem to lie behind the end, and the one before it would count, also for whoever changes something next. So only what was still the same afterwards */
            const int64_t m = vgd_raw(fd, again, sizeof again, VCF_PAGE);
            if (m >= 0) memset(again + m, 0, sizeof again - (size_t)m);
            if (m < 0 || v9_fstat(fd, &then) || then.st_size != st->st_size || memcmp(again, b, sizeof b)) {
                vcf_let(a); vcf_let(z); errno = EBUSY;
                if (moved++ < 2000) { t--; if (moved > 3) v9_sleep_ms(1); }
                continue;
            }
            if (a && (c.n < 2 || z)) {
                pthread_mutex_lock(&vcf_mu);
                if (!(q = vcf_seen_of(cfg))) {
                    if (vcf_nseen >= 64) { VcfSeen **w = &vcf_seen; while ((*w)->next) w = &(*w)->next; VcfSeen *x = *w; *w = NULL; vcf_nseen--; vcf_let(x->now); vcf_let(x->old); free(x->cfg); free(x); }      /* the one that came first */
                    q = (VcfSeen *)edit_xcalloc(sizeof *q); q->cfg = v9_strdup(cfg); q->next = vcf_seen; vcf_seen = q; vcf_nseen++;
                }
                vcf_let(q->now); vcf_let(q->old);
                q->now = vcf_keep(a); q->old = vcf_keep(z); q->dev = (uint64_t)st->st_dev; q->ino = (uint64_t)st->st_ino; memcpy(q->root, root, sizeof root);
                pthread_mutex_unlock(&vcf_mu);
                *now = a; if (old) *old = z; else vcf_let(z);
                rc = 1; break;
            }
            vcf_let(a); vcf_let(z);
            if (e == EAGAIN) e = EBADMSG;
        }
        errno = e;
        /* is somebody just writing it? */
        const int64_t m = vgd_raw(fd, again, sizeof again, VCF_PAGE);
        if (m >= 0) memset(again + m, 0, sizeof again - (size_t)m);
        if (t >= 2 && m >= 0 && !memcmp(again, b, sizeof b)) break;
        v9_sleep_ms(1);
        errno = e;
    }
    const int e = errno;
    v9_close_fd(fd);
    if (rc == 1) return 1;
    if (e == EBADMSG && vcf_other(cfg)) return 0;
    errno = e;
    return e == EBADMSG ? vcf_fail(VU_E_CORRUPT, "%s is no file of settings: it was damaged or replaced%s%.300s%s", cfg, *why ? " (" : "", why, *why ? ")" : "") : -1;
}
/* May a data file be read or changed here? What nobody can see any more may be a trigger, a right or a version, so nothing is written then */
static int vcf_may(const char *path, int writes, char *err, size_t errlen) {
    if (vfi_locked || vfi_is(path) || name_own) return 0;
    char *cfg = vcf_of(path); VcfState *s = NULL; V9Stat st;
    const int is = vcf_get(cfg, &s, NULL, &st), e = errno;
    vcf_let(s);
    int rc = 0;
    if (is < 0 && e == EBADMSG && writes) rc = box_fail(err, errlen, "%s. Until it is mended or taken away, the data here can be read, not changed", vcf_text);
    else if (is < 0 && e != EBADMSG && (writes || e == EACCES || e == EPERM)) { errno = e; rc = box_fail(err, errlen, "%s: %s", cfg, strerror(e)); }
    free(cfg);
    return rc;
}

#ifdef ESTALE
#define VCF_GONE ESTALE
#else
#define VCF_GONE EIO                                                 /* Windows with some compilers has no ESTALE */
#endif
/* ================================================================ who reads */

static int vcf_readers(const char *cfg) {                             /* a shared lock: what one of the states names is not written over. -1: errno */
    char *p = lock_path(cfg, ".readers"); int fd = -1;
    const double end = mono_now() + VCF_READ_MS / 1000.0;
    while (fd < 0) {
        if ((fd = v9_open(p, (O_RDWR | O_CREAT | O_CLOEXEC) | O_BINARY, 0644)) < 0) break;
        const int rc = lock_shared(fd, VCF_READ_MS);
        if (!rc && same_file(fd, p)) break;                          /* else it was just taken away */
        v9_close_fd(fd); fd = -1; errno = EBUSY;
        if (rc || mono_now() > end) break;
    }
    const int e = errno; free(p); errno = e;
    return fd;
}

typedef struct { uint64_t a, z; } VcfSpan;
typedef struct { VcfSpan *p; uint32_t n, cap; uint64_t low; } VcfBusy;
/* All that this program reads in one Config.vcol has one lock together. So a commit can ask whether anybody else reads: it lets go for a moment, which only who has the writers' lock may do, for nobody
 * takes a room away without that one. was: every place that something here has read from since it was opened; it may still be mapped. coming: opened, but not yet known where it lies */
typedef struct VcfHold { struct VcfHold *next; char *cfg; int fd; uint32_t refs, coming; VcfBusy was; } VcfHold;
static VcfHold *vcf_holds; static pthread_mutex_t vcf_hold_mu = PTHREAD_MUTEX_INITIALIZER;
static void vcf_busy(VcfBusy *b, uint64_t a, uint64_t z) {
    if (a >= z) return;
    if (b->n == b->cap) { b->cap = b->cap * 2 + 64; b->p = (VcfSpan *)conv_xrealloc(b->p, (size_t)b->cap * sizeof *b->p); }
    uint32_t k = b->n++;
    for (; k && b->p[k - 1].a > a; k--) b->p[k] = b->p[k - 1];
    b->p[k] = (VcfSpan){a, z};
}
static VcfHold *vcf_hold_of(const char *cfg) { VcfHold *h = vcf_holds; while (h && strcmp(h->cfg, cfg)) h = h->next; return h; }
static VcfHold *vcf_hold(const char *cfg) {                          /* coming is counted up. NULL: errno */
    pthread_mutex_lock(&vcf_hold_mu);
    VcfHold *h = vcf_hold_of(cfg);
    if (!h) {
        const int fd = vcf_readers(cfg);
        if (fd < 0) { const int e = errno; pthread_mutex_unlock(&vcf_hold_mu); errno = e; return NULL; }
        h = (VcfHold *)edit_xcalloc(sizeof *h); h->cfg = v9_strdup(cfg); h->fd = fd; h->next = vcf_holds; vcf_holds = h; beside_note(cfg, 1);
    }
    h->refs++; h->coming++;
    pthread_mutex_unlock(&vcf_hold_mu);
    return h;
}
static void vcf_hold_at(VcfHold *h, uint64_t a, uint64_t n, int first) { pthread_mutex_lock(&vcf_hold_mu); if (n) vcf_busy(&h->was, a, a + n); h->coming -= first != 0; pthread_mutex_unlock(&vcf_hold_mu); }
static int vcf_hold_let(VcfHold *h) {                                 /* 1: nothing here reads that file any more */
    pthread_mutex_lock(&vcf_hold_mu);
    const int last = !--h->refs;
    if (last) {
        for (VcfHold **q = &vcf_holds; *q; q = &(*q)->next) if (*q == h) { *q = h->next; break; }
        if (h->fd >= 0) { VCOL_FUNLOCK(h->fd); v9_close_fd(h->fd); }
        beside_note(h->cfg, -1); free(h->was.p); free(h->cfg); free(h);
    }
    pthread_mutex_unlock(&vcf_hold_mu);
    return last;
}
/* The caller has the writers' lock. 2: nobody reads it, 1: only this program, and what it needs is in b, 0: somebody else, too */
static int vcf_alone(const char *cfg, VcfBusy *b) {
    int is;
    pthread_mutex_lock(&vcf_hold_mu);
    VcfHold *h = vcf_hold_of(cfg);
    if (!h) is = vt_alone(cfg) ? 2 : 0;
    else {
        if (h->fd >= 0) VCOL_FUNLOCK(h->fd);
        is = vt_alone(cfg) && !h->coming;
        if (h->fd < 0 || lock_shared(h->fd, VCF_READ_MS)) { if (h->fd >= 0) v9_close_fd(h->fd); h->fd = vcf_readers(cfg); }
        else { char *l = lock_path(cfg, ".readers"); if (!same_file(h->fd, l)) { v9_close_fd(h->fd); h->fd = vcf_readers(cfg); } free(l); }      /* somebody has swept it away meanwhile */
        if (h->fd < 0) is = 0;                                        /* what is read here is protected by `was` as long as no other program writes; the next commit tries again */
        if (b) for (uint32_t k = 0; k < h->was.n; k++) vcf_busy(b, h->was.p[k].a, h->was.p[k].z);
    }
    pthread_mutex_unlock(&vcf_hold_mu);
    return is;
}

/* ================================================================ one commit */

/* ================================================================ which data a file belongs to: their uid counts, the name is the last one that is known */

#define VCF_MOST_NAMES 10000                                          /* more files of a folder are not looked at */
/* Lookup files say themselves which files are theirs, and a folder has their name; a signature speaks about bytes, not about a file: these are found by their names alone, and have no uid */
static int vcf_by_uid(uint8_t kind) { return vcf_lists(kind) || kind == VCF_HIST || kind == VCF_DB || kind == VCF_LOG; }
static int vcf_no_uid(const uint8_t *u) { for (int k = 0; k < VCOL_UID_LEN; k++) if (u[k]) return 0; return 1; }
static const char *vcf_end(uint8_t kind) { for (size_t k = 0; k < sizeof vcf_ends / sizeof *vcf_ends; k++) if (vcf_ends[k].kind == kind) return vcf_ends[k].end; return ""; }
/* the uid of a data file. 1: it has one. 0: there is no such file, it is from before there were uids, nobody can see it because all of it is encrypted, or it is a replica */
static int vcf_uid_of(const char *path, uint8_t uid[VCOL_UID_LEN]) {
    uint8_t h[HDR_READ]; const int fd = vfi_disk_open(path, O_RDONLY);
    memset(uid, 0, VCOL_UID_LEN);
    if (fd < 0) return 0;
    const int is = hdr_get(fd, h) == 1 && vcol_hdr_ident(h) && !vcol_hdr_history(h) && !hdr_ident_wrong(h);
    v9_close_fd(fd);
    if (!is || rp_twin(path)) return 0;
    memcpy(uid, h + VCOL_OFF_UID, VCOL_UID_LEN);
    return 1;
}
/* the data file that a file called name is for, in the folder of cfg. NULL: none is there; *uid: its uid, or zeros */
static char *vcf_data(const char *cfg, const char *name, uint8_t uid[VCOL_UID_LEN]) {
    const uint8_t kind = vcf_kind(name, NULL); V9Stat st;
    memset(uid, 0, VCOL_UID_LEN);
    if (!vcf_by_uid(kind)) return NULL;
    const size_t d = (size_t)(vcf_last(cfg) - cfg), cut = strlen(name) - strlen(vcf_end(kind)); const int whole = VCF_WHOLE(kind);      /* sales.vcol.hist: the name of the data stands in it */
    char *p = (char *)edit_xmalloc(d + cut + 12); memcpy(p, cfg, d); memcpy(p + d, name, cut); strcpy(p + d + cut, ".vcol");
    if (whole) p[d + cut + 5] = 0;                                    /* ".vcol" is what the ending began with */
    if (!vfi_disk_stat(p, &st) && V9_ISREG(st.st_mode)) { (void)vcf_uid_of(p, uid); return p; }
    p[d + cut] = 0;
    if (!whole && cut && !vfi_disk_stat(p, &st) && V9_ISREG(st.st_mode)) { (void)vcf_uid_of(p, uid); return p; }
    free(p); return NULL;
}
/* how many files with this uid the folder has, but for the one called no; *first: the first of them */
static int vcf_uid_here(const char *cfg, const uint8_t uid[VCOL_UID_LEN], const char *no, char **first) {
    char **name = NULL, *dir = v9_strdup(cfg); int found = 0; uint8_t is[VCOL_UID_LEN];
    dir[vcf_last(cfg) - cfg] = 0;
    const int64_t n = sys_names(*dir ? dir : ".", &name);
    for (int64_t k = 0; k < n; k++) {
        const size_t m = strlen(name[k]);
        if (k < VCF_MOST_NAMES && found < 2 && m > 5 && !strcmp(name[k] + m - 5, ".vcol") && strcmp(name[k], VCF_NAME) && !(no && !strcmp(name[k], no))) {
            char *p = vu_join(dir, name[k]);
            if (vcf_uid_of(p, is) && !memcmp(is, uid, VCOL_UID_LEN) && !found++ && first) *first = v9_strdup(name[k]);
            free(p);
        }
        free(name[k]);
    }
    if (n >= 0) free(name);
    free(dir);
    return found;
}
/* Where the file called name stands in the list, n: it does not. uid: of its data, or zeros. An entry with this name whose data are another file of this folder is not meant */
static uint32_t vcf_look(const VcfEnt *e, uint32_t n, const char *cfg, const char *name, uint8_t uid[VCOL_UID_LEN]) {
    const uint8_t kind = vcf_kind(name, NULL); uint32_t by = 0;
    while (by < n && strcmp(e[by].name, name)) by++;
    memset(uid, 0, VCOL_UID_LEN);
    char *data = vcf_data(cfg, name, uid); free(data);
    if (!vcf_by_uid(kind) || vcf_no_uid(uid)) return by;
    if (by < n && (!memcmp(e[by].uid, uid, VCOL_UID_LEN) || vcf_no_uid(e[by].uid))) return by;      /* zeros: from before there were uids, or of a replica that is the primary now */
    for (uint32_t k = 0; k < n; k++) if (e[k].kind == kind && !memcmp(e[k].uid, uid, VCOL_UID_LEN)) return k;
    return by < n && !vcf_no_uid(e[by].uid) && vcf_uid_here(cfg, e[by].uid, NULL, NULL) ? n : by;
}
/* an entry from before there were uids gets that of its data, unless another one has it */
static void vcf_uid_first(const char *cfg, VcfEnt *e, uint32_t n, uint32_t at) {
    uint8_t uid[VCOL_UID_LEN]; char *data = vcf_data(cfg, e[at].name, uid); free(data);
    if (vcf_no_uid(uid)) return;
    for (uint32_t k = 0; k < n; k++) if (k != at && e[k].kind == e[at].kind && !memcmp(e[k].uid, uid, VCOL_UID_LEN)) return;
    memcpy(e[at].uid, uid, VCOL_UID_LEN);
}
/* Entry no has got its name. Another one with this name, for other data, is now called like its data are; one whose data are not there goes. The same uid twice (a move that was stopped): the older one goes */
static void vcf_name_free(const char *cfg, VcfEnt *e, uint32_t *n, uint32_t no, char **own, uint32_t *nown) {
    for (int turn = 0; turn < 8; turn++) {
        uint32_t me = 0, z = 0; char *data = NULL;
        while (me < *n && e[me].no != no) me++;
        if (me == *n) return;
        while (z < *n && (z == me || (strcmp(e[z].name, e[me].name) && (e[z].kind != e[me].kind || vcf_no_uid(e[me].uid) || memcmp(e[z].uid, e[me].uid, VCOL_UID_LEN))))) z++;
        if (z == *n) return;
        if (vcf_no_uid(e[z].uid) || !memcmp(e[z].uid, e[me].uid, VCOL_UID_LEN) || !vcf_uid_here(cfg, e[z].uid, NULL, &data)) { memmove(e + z, e + z + 1, (*n - z - 1) * sizeof *e); (*n)--; continue; }
        const char *end = vcf_end(e[z].kind); const size_t m = strlen(data) - (VCF_WHOLE(e[z].kind) ? 0 : 5); char *name = (char *)edit_xmalloc(strlen(data) + 48);
        memcpy(name, data, m); strcpy(name + m, VCF_WHOLE(e[z].kind) ? end + 5 : end);
        if (!strcmp(name, e[me].name) || turn > 5) snprintf(name + m, 47, "-%u%s", e[z].no, end);      /* two copies of one file: a name that nobody has */
        free(data); e[z].name = own[(*nown)++] = name; no = e[z].no;
    }
}
static int id_new(const char *path, char *err, size_t errlen);         /* utils/perms/perms.c */
/* Before what belongs to the data of path is changed. Are these data a copy that somebody made by hand, so that two files have one uid? The one with the name in the list keeps what is there; the other one
 * becomes a file of its own, and what belonged to it is copied. When nobody can say which one is the copy, nobody guesses. 0, or -1 with errno */
static int vcf_part(const char *path) {
    if (!vcf_is(path)) return 0;
    char *cfg = vcf_of(path), *data = NULL, *twin = NULL; const char *name = vcf_last(path); VcfState *s = NULL; V9Stat st; int rc = 0; uint8_t uid[VCOL_UID_LEN], is[VCOL_UID_LEN]; char err[500] = "";
    if (!vcf_by_uid(vcf_kind(name, NULL)) || vcf_get(cfg, &s, NULL, &st) != 1 || s->form != 2) goto out;      /* what is wrong with it is said by whoever writes it */
    data = vcf_data(cfg, name, uid);
    if (!data || vcf_no_uid(uid)) goto out;
    {
        const VcfEnt *x = NULL; int mine = 0, others = 0;
        for (uint32_t k = 0; k < s->n; k++) if (!strcmp(s->e[k].name, name) && vcf_no_uid(s->e[k].uid)) mine = 1;
        for (uint32_t k = 0; k < s->n; k++) if (vcf_by_uid(s->e[k].kind) && !memcmp(s->e[k].uid, uid, VCOL_UID_LEN)) {
            char *d = vcf_data(cfg, s->e[k].name, is); const int same = d && !strcmp(d, data);
            if (same) mine = 1; else if (d && !memcmp(is, uid, VCOL_UID_LEN)) others = 1; else x = &s->e[k];
            free(d);
        }
        if (mine || (!others && !x)) goto out;                        /* its own, or nobody has anything yet */
        if (!others) {                                                /* renamed. Unless there is a second one */
            if (vcf_uid_here(cfg, uid, vcf_last(data), &twin)) rc = vcf_fail(VU_E_CONFLICT, "%s and %s are copies of the same file, and neither has the name that %s is known for: `vcol id new FILE` says which one is the copy", vcf_last(data), twin, x->name);
            goto out;
        }
        if (id_new(data, err, sizeof err)) { rc = vcf_fail(VU_E_CONFLICT, "%s is a copy of another file here, and could not become a file of its own (%.300s): `vcol id new %s` does it", vcf_last(data), err, vcf_last(data)); goto out; }
    }
out:;
    const int no = errno; vcf_let(s); free(cfg); free(data); free(twin); errno = no;
    return rc;
}
/* The lock of what belongs to some data (path: its name), for whoever writes down inside whose it is: are these data a copy, then they get their own uid now, before anybody reads it. 0, or a VU_E_ */
static int vcf_lock(const char *path, W5Lock *l, char *err, size_t errlen) {
    if (lock_name(path, l, err, errlen)) return vu_classify(0, err);
    if (!vcf_part(path)) return VU_OK;
    const int rc = VU_SYS(path); w5box_unlock(l); return rc;
}

enum { VCF_PUT = 1, VCF_DROP, VCF_MOVE, VCF_GROW, VCF_LEN };
typedef struct {
    int op, fd, excl, own; const char *name, *to;                     /* PUT: n bytes of fd as name; excl: not over another one. DROP: name. MOVE: name is called to */
    uint64_t n, room, ms, at; uint32_t no, mode;                      /* GROW: file no gets this room, and n bytes of it go along. LEN: it has n bytes now. at: out: where it stands */
} VcfOp;
static uint64_t vcf_room(VcfBusy *b, uint64_t n) {                    /* the first place that is large enough */
    uint64_t at = b->low;
    for (uint32_t k = 0; k < b->n; k++) { if (b->p[k].a >= at && b->p[k].a - at >= n) break; if (VCF_UP(b->p[k].z) > at) at = VCF_UP(b->p[k].z); }
    vcf_busy(b, at, at + n);
    return at;
}
static void vcf_list_put(const VcfEnt *e, uint32_t n, int form, WJBuf *o) {      /* form: 2 a Config.vcol, 0 an older one, 1 a package */
    uint64_t at = (uint64_t)n * VCF_WIDE(form);
    for (uint32_t k = 0; k < n; k++) {
        uint8_t p[VCF_ENTRY_UID]; memset(p, 0, sizeof p); const uint32_t m = (uint32_t)strlen(e[k].name);
        p[0] = e[k].kind; p[1] = form == 2 ? 2 : 1; p[2] = e[k].own; vcf_p4(p + 4, e[k].no); vcf_p4(p + 8, (uint32_t)at); vcf_p4(p + 12, m); vcf_p(p + 16, e[k].place); vcf_p(p + 24, e[k].len); vcf_p(p + 32, e[k].room); vcf_p(p + 40, e[k].ms); vcf_p(p + 48, e[k].gen);
        if (!e[k].own) memcpy(p + 64, e[k].sha, 32);
        if (form == 2) memcpy(p + 96, e[k].uid, VCOL_UID_LEN);
        wjb_put(o, p, VCF_WIDE(form)); at += m;
    }
    for (uint32_t k = 0; k < n; k++) wjb_put(o, e[k].name, strlen(e[k].name));
}
static void vcf_root_put(uint8_t r[VCF_ROOT], int form, const uint8_t id[32], uint64_t gen, uint64_t at, const WJBuf *l, uint32_t files, uint64_t next, uint64_t end) {
    memset(r, 0, VCF_ROOT); memcpy(r, form == 2 ? "VBR2" : "VBR1", 4); vcf_p(r + 8, gen); vcf_p(r + 16, at); vcf_p(r + 24, l->n); vcf_p(r + 32, files); vcf_p(r + 40, next); vcf_p(r + 48, end);
    v9_sha256(l->p ? l->p : (const uint8_t *)"", (size_t)l->n, r + 64); memcpy(r + 96, id, 32); v9_sha256(r, 128, r + 128);
}
/* the header of a new one, with a new uid. 0, or -1: no random numbers */
static int vcf_head_put(uint8_t h[VCOL_HDR_BLOCK]) {
    uint8_t d[32];
    hdr_new(h, &hdr_whole); h[VCOL_OFF_STATE] |= VCOL_S_GROWS; h[VCOL_OFF_SORT] = VCOL_SORT_CONFIG;
    if (hdr_uid_make(h, VCOL_HDR_BLOCK)) return -1;
    hdr_digest(h, VCOL_HDR_BLOCK, d); memcpy(h + VCOL_OFF_HDR_SHA, d, 32);
    return 0;
}
/* n bytes of `from` at a go to `to` at b; sum: also their digest */
static int vcf_bytes(int from, uint64_t a, int to, uint64_t b, uint64_t n, uint8_t *sum) {
    uint8_t *t = (uint8_t *)malloc(1 << 20); Sha h; int bad = !t;
    if (bad) { errno = ENOMEM; return -1; }
    if (sum) sha_init_big(&h);
    for (uint64_t k = 0; k < n && !bad;) {
        const uint64_t m = n - k < 1 << 20 ? n - k : 1 << 20; const int64_t is = vgd_raw(from, t, m, a + k);
        if (is != (int64_t)m) { if (is >= 0) errno = EIO; bad = 1; break; }
        if (sum) sha_update(&h, t, m);
        bad = vgd_out(to, t, m, b + k); k += m;
    }
    if (sum) sha_final(&h, sum);
    const int e = errno; free(t); errno = e;
    return bad ? -1 : 0;
}
/* a file with nothing in it, or (from) all that s has, without holes; it takes the place of the one that is there. The caller has the lock */
static int vcf_make(const char *cfg, const VcfState *s, int from, uint32_t mode, int tight) {
    uint8_t h[VCOL_HDR_BLOCK], r[VCF_ROOT]; WJBuf l = {0}; VcfEnt *e = NULL; uint64_t at = VCF_FIRST; int bad = 0;
    if (s && s->form == 2) {                                         /* it stays the same file */
        if (vgd_raw(from, h, sizeof h, 0) != (int64_t)sizeof h) { errno = EIO; return -1; }
    } else if (vcf_head_put(h)) { errno = EIO; return -1; }
    char *tmp = tmp_name(cfg, "new"); if (!tmp) { errno = EIO; return -1; }
    const int fd = v9_open(tmp, (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, (int)(mode | 0600));
    if (fd < 0) { const int no = errno; free(tmp); errno = no; return -1; }
    if (s) {
        e = (VcfEnt *)edit_xmalloc(((size_t)s->n + 1) * sizeof *e); memcpy(e, s->e, s->n * sizeof *e);
        for (uint32_t k = 0; k < s->n && !bad; k++) { const uint64_t room = tight ? VCF_UP(e[k].len ? e[k].len : 1) : e[k].room; bad = vcf_bytes(from, e[k].place, fd, at, e[k].len, NULL); e[k].place = at; e[k].room = room; at += room; }
        for (uint32_t k = 0; k < s->n && s->form != 2; k++) vcf_uid_first(cfg, e, s->n, k);
        vcf_list_put(e, s->n, 2, &l);
    }
    const uint64_t gen = s ? s->gen + 1 : 1;
    vcf_root_put(r, 2, h + VCOL_OFF_UID + 32, gen, at, &l, s ? s->n : 0, s ? s->next : 1, at + VCF_UP(l.n ? l.n : 1));
    bad = bad || vgd_out(fd, h, sizeof h, 0) || v9_ftruncate(fd, at + l.n) || vgd_out(fd, l.p, l.n, at) || vgd_out(fd, r, sizeof r, VCF_PAGE * (1 + gen % 2)) || sys_flush(fd);
#ifndef _WIN32
    if (!bad && s) { struct stat m; if (!fstat(from, &m) && fchmod(fd, m.st_mode & 0777)) bad = 1; }
#endif
    int no = errno; v9_close_fd(fd);
    if (!bad && vfi_disk_rename(tmp, cfg)) { bad = 1; no = errno; }
    if (bad) vfi_disk_unlink(tmp);
    else { char *d = v9_strdup(cfg); d[vcf_last(cfg) - cfg] = 0; v9_fsync_dir(*d ? d : "."); free(d); }
    tmp_beside(tmp); free(tmp); free(e); free(l.p); errno = no;
    return bad ? -1 : 0;
}
static uint64_t vcf_used(const VcfState *s, int tight) { uint64_t n = VCF_FIRST + VCF_UP(s->size ? s->size : 1); for (uint32_t k = 0; k < s->n; k++) n += tight ? VCF_UP(s->e[k].len ? s->e[k].len : 1) : s->e[k].room; return n; }
/* The caller has the lock. 1: written anew, 0: not worth it, or somebody reads it */
static int vcf_tidy(const char *cfg, int always) {
    VcfState *s; V9Stat st; int rc = 0;
    if (vcf_get(cfg, &s, NULL, &st) != 1) return -1;
    const uint64_t used = vcf_used(s, always), size = (uint64_t)st.st_size;
    if (size > used && (always || (size - used > size / 2 && size - used >= 1 << 20)) && vcf_alone(cfg, NULL) == 2) {
        const int fd = vfi_disk_open(cfg, O_RDONLY);
        rc = fd < 0 || vcf_make(cfg, s, fd, 0600, always) ? -1 : 1;
        if (fd >= 0) v9_close_fd(fd);
    }
    vcf_let(s);
    return rc;
}
/* what files in the Config.vcol beside path held before they were changed is not to stay in its free room: it is written anew, as soon as nobody reads the old one. 0; -1 with errno, EBUSY: not within ms */
static int vcf_forget(const char *path, double ms) {
    char *cfg = vcf_of(path); V9Stat st; int bad = 0; const double end = mono_now() + ms / 1000.0;
    while (!vfi_disk_stat(cfg, &st)) {
        int lk = -1; const int no = lock_writers(cfg, LOCK_MS, &lk);
        if (no) { if (no != LK_SYS) errno = EBUSY; bad = -1; break; }
        const int did = vcf_tidy(cfg, 1); VcfState *s = NULL; int left = did < 0;
        if (!did && vcf_get(cfg, &s, NULL, &st) == 1) { left = (uint64_t)st.st_size > vcf_used(s, 1); vcf_let(s); }
        lock_drop(lk); if (did < 0) { bad = -1; break; }
        if (!left) break;
        if (mono_now() > end) { errno = EBUSY; bad = -1; break; }
        v9_sleep_ms(20);
    }
    const int e = errno; free(cfg); errno = e; return bad;
}
/* Several changes at once: all of them, or none. 0, or -1 with errno */
static int vcf_commit(const char *cfg, VcfOp *op, uint32_t nop) {
    VcfState *now = NULL, *old = NULL; V9Stat st; VcfBusy busy = {NULL, 0, 0, VCF_FIRST}; VcfEnt *e = NULL; WJBuf l = {0}; uint8_t r[VCF_ROOT]; char why[300];
    int lk = -1, fd = -1, is = 0, bad = -1, puts = 0; uint32_t n = 0, mode = 0777; uint64_t next = 1, spare_at = 0, spare_room = 0;
    char **own = NULL; uint32_t nown = 0;
    const int got = lock_writers(cfg, LOCK_MS, &lk);
    if (got) { if (got != LK_SYS) errno = EBUSY; return -1; }
    for (uint32_t k = 0; k < nop; k++) if (op[k].op == VCF_PUT) { puts = 1; mode &= op[k].mode; }
    if ((is = vcf_get(cfg, &now, &old, &st)) < 0) goto out;
    if (!is) {
        if (!puts) { errno = ENOENT; goto out; }
        if (!vfi_disk_stat(cfg, &st)) { vcf_fail(VU_E_EXISTS, "config.vcol stands where %s has to be: give it another name", VCF_NAME); goto out; }
        if (vcf_make(cfg, NULL, -1, mode, 0)) goto out;
        if ((is = vcf_get(cfg, &now, &old, &st)) != 1) { if (!is) errno = ENOENT; goto out; }
    } else if (now->form != 2 && vcf_alone(cfg, NULL) == 2) {        /* from before there were uids: all of it is written anew, when nobody has it open. Until then it stays as it is */
        const int was = vfi_disk_open(cfg, O_RDONLY), no = was < 0 || vcf_make(cfg, now, was, 0600, 0);
        if (was >= 0) v9_close_fd(was);
        if (no) goto out;
        vcf_let(now); vcf_let(old); now = old = NULL;
        if ((is = vcf_get(cfg, &now, &old, &st)) != 1) { if (!is) errno = ENOENT; goto out; }
    }
    if ((fd = vfi_disk_open(cfg, O_RDWR)) < 0) goto out;
#ifndef _WIN32
    if (puts && st.st_mode & 0777 & ~mode & ~0600u && fchmod(fd, st.st_mode & 0777 & (mode | 0600))) goto out;      /* never more than the narrowest file in it allowed */
#endif
    {
        const int free_of = vcf_alone(cfg, &busy), alone = free_of > 0; const uint64_t gen = now->gen + 1, last = old && old->end > now->end ? old->end : now->end;
        vcf_busy(&busy, now->at, now->at + now->size); for (uint32_t k = 0; k < now->n; k++) vcf_busy(&busy, now->e[k].place, now->e[k].place + now->e[k].room);
        if (old) { vcf_busy(&busy, old->at, old->at + old->size); for (uint32_t k = 0; k < old->n; k++) vcf_busy(&busy, old->e[k].place, old->e[k].place + old->e[k].room); }
        if (!alone || !old) {                                        /* somebody reads: only what lies behind everything, and the room of a list, which nobody holds */
            busy.low = VCF_UP(last);
            pthread_mutex_lock(&vcf_mu);
            const VcfSeen *q = vcf_seen_of(cfg);
            if (q && q->spare_gen == now->gen) { spare_at = q->spare_at; spare_room = q->spare_room; }
            pthread_mutex_unlock(&vcf_mu);
        }
        n = now->n; next = now->next;
        e = (VcfEnt *)edit_xmalloc(((size_t)n + nop + 1) * sizeof *e); memcpy(e, now->e, n * sizeof *e);
        own = (char **)edit_xcalloc(((size_t)nop * 10 + 1) * sizeof *own);
        for (uint32_t k = 0; k < nop; k++) {
            VcfOp *o = &op[k]; uint32_t at = 0; uint8_t uid[VCOL_UID_LEN] = {0};
            if (o->name) at = vcf_look(e, n, cfg, o->name, uid); else while (at < n && e[at].no != o->no) at++;
            const int there = at < n;
            if (o->op == VCF_PUT) {
                if (there && o->excl) { errno = EEXIST; goto out; }
                if (there) { if (vcf_no_uid(uid)) memcpy(uid, e[at].uid, VCOL_UID_LEN); memmove(e + at, e + at + 1, (n - at - 1) * sizeof *e); n--; }
                if (next > UINT32_MAX - 1) { errno = EFBIG; goto out; }
                VcfEnt *x = &e[n++]; int self; memset(x, 0, sizeof *x);
                x->kind = vcf_kind(o->name, &self); x->own = (uint8_t)self; x->no = (uint32_t)next++; x->name = own[nown++] = v9_strdup(o->name); x->len = o->n; x->room = VCF_UP(o->n ? o->n : 1); x->place = vcf_room(&busy, x->room); x->ms = o->ms; x->gen = gen; memcpy(x->uid, uid, VCOL_UID_LEN);
                o->no = x->no; o->at = x->place; vcf_name_free(cfg, e, &n, x->no, own, &nown);
            } else if (!there) { errno = ENOENT; goto out; }
            else if (o->op == VCF_DROP) { memmove(e + at, e + at + 1, (n - at - 1) * sizeof *e); n--; }
            else if (o->op == VCF_MOVE) {
                const uint32_t z = vcf_look(e, n, cfg, o->to, uid);
                if (z < n && z != at) { if (o->excl) { errno = EEXIST; goto out; } memmove(e + z, e + z + 1, (n - z - 1) * sizeof *e); n--; at -= z < at; }
                int self; const uint8_t kind = vcf_kind(o->to, &self);
                if (self != e[at].own) { errno = EINVAL; goto out; }
                e[at].kind = kind; e[at].name = own[nown++] = v9_strdup(o->to); e[at].gen = gen; memcpy(e[at].uid, uid, VCOL_UID_LEN); vcf_name_free(cfg, e, &n, e[at].no, own, &nown);
            } else if (o->op == VCF_GROW) { o->at = e[at].place; e[at].room = VCF_UP(o->room); e[at].place = vcf_room(&busy, e[at].room); e[at].gen = gen; const uint64_t was = o->at; o->at = e[at].place; o->room = e[at].room; o->ms = was; }
            else { if (o->n > e[at].room) { errno = EINVAL; goto out; } e[at].len = o->n; e[at].ms = o->ms; e[at].gen = gen; }
        }
        if (!n && free_of == 2) { bad = vfi_disk_unlink(cfg); goto out; }      /* the last one is gone: the folder looks as if nothing had ever been there */
        /* would a reader take it? Asked before anything is written */
        uint64_t end = VCF_FIRST; for (uint32_t k = 0; k < n; k++) if (e[k].place + e[k].room > end) end = e[k].place + e[k].room;
        vcf_list_put(e, n, now->form, &l);
        if (vcol_safe_list(l.p ? l.p : (const uint8_t *)"", (size_t)l.n, n, VCF_FIRST, end, now->form, why, sizeof why)) { vcf_fail(VU_E_ARG, "%s: this cannot go in: %s", cfg, why); goto out; }
        const uint64_t room = VCF_UP(l.n ? l.n : 1), at = spare_room >= room ? spare_at : vcf_room(&busy, room);
        if (at + room > end) end = at + room;
        if ((!alone || !old) && last > end) end = last;               /* who reads may still need what lies there */
        for (uint32_t k = 0; k < nop; k++) {
            if (op[k].op == VCF_GROW && vcf_bytes(fd, op[k].ms, fd, op[k].at, op[k].n, NULL)) goto out;
            if (op[k].op != VCF_PUT) continue;
            VcfEnt *x = NULL; for (uint32_t z = 0; z < n; z++) if (e[z].no == op[k].no) x = &e[z];
            if (x && vcf_bytes(op[k].fd, 0, fd, x->place, x->len, x->own ? NULL : x->sha)) goto out;
        }
        l.n = 0; vcf_list_put(e, n, now->form, &l);
        vcf_root_put(r, now->form, now->id, gen, at, &l, n, next, end);
        if (vgd_out(fd, l.p, l.n, at) || (!l.n && (uint64_t)st.st_size < at && v9_ftruncate(fd, at)) || sys_flush(fd) || vgd_out(fd, r, sizeof r, VCF_PAGE * (1 + gen % 2)) || sys_flush(fd)) goto out;
        bad = 0;
        if (free_of == 2 && old) { const uint64_t keep = end > now->end ? end : now->end; V9Stat s2; if (!v9_fstat(fd, &s2) && (uint64_t)s2.st_size > keep) (void)!v9_ftruncate(fd, keep); }
        pthread_mutex_lock(&vcf_mu);
        VcfSeen *q = vcf_seen_of(cfg);
        if (q) { q->spare_gen = old ? gen : 0; q->spare_at = old ? old->at : 0; q->spare_room = old ? VCF_UP(old->size ? old->size : 1) : 0; }
        pthread_mutex_unlock(&vcf_mu);
    }
out:;
    const int no = errno;
    if (fd >= 0) v9_close_fd(fd);
    if (!bad && n) (void)vcf_tidy(cfg, 0);
    for (uint32_t k = 0; k < nown; k++) free(own[k]);
    free(own); free(e); free(busy.p); free(l.p); vcf_let(now); vcf_let(old);
    lock_drop(lk);
    errno = no;
    return bad ? -1 : 0;
}

static int vcf_entry_fd(const char *cfg, const char *name);            /* below */
/* What belongs to the file `was` belongs from now on to `data` too, as a copy: a file with a new uid. cfg: the Config.vcol of both. 0, or -1 */
static int vcf_share(const char *cfg, const uint8_t was[VCOL_UID_LEN], const char *data) {
    VcfState *s = NULL; V9Stat st; int rc = 0; uint32_t m = 0; const char *base = vcf_last(data); const size_t n = strlen(base), stem = n > 5 && !strcmp(base + n - 5, ".vcol") ? n - 5 : n;
    const int is = vcf_get(cfg, &s, NULL, &st); if (is != 1) return is;
    VcfOp *op = (VcfOp *)edit_xcalloc(((size_t)s->n + 1) * sizeof *op); char **name = (char **)edit_xcalloc(((size_t)s->n + 1) * sizeof *name);
    uint8_t now[VCOL_UID_LEN], other[VCOL_UID_LEN]; char **tmp = (char **)edit_xcalloc(((size_t)s->n + 1) * sizeof *tmp); char err[500]; const int own = vcf_uid_of(data, now);
    for (uint32_t k = 0; k < s->n && !rc; k++) {
        const VcfEnt *e = &s->e[k]; int more = 0;
        if (!vcf_by_uid(e->kind) || e->kind == VCF_LOG) continue;      /* a log speaks about the other file */
        if (vcf_no_uid(e->uid)) { char *d = vcf_data(cfg, e->name, other); const int mine = d && !strcmp(d, data); free(d); if (!mine) continue; }      /* of a replica, or from before there were uids: under its name */
        else if (memcmp(e->uid, was, VCOL_UID_LEN)) continue;
        else for (uint32_t z = 0; z < s->n && !more; z++) if (s->e[z].kind == e->kind && vcf_no_uid(s->e[z].uid)) { char *d = vcf_data(cfg, s->e[z].name, other); more = d && !strcmp(d, data); free(d); }
        if (more) continue;                                          /* it has its own */
        name[m] = (char *)edit_xmalloc(n + 24); memcpy(name[m], base, VCF_WHOLE(e->kind) ? n : stem); strcpy(name[m] + (VCF_WHOLE(e->kind) ? n : stem), VCF_WHOLE(e->kind) ? vcf_end(e->kind) + 5 : vcf_end(e->kind));
        if (vcf_kind(name[m], NULL) != e->kind) { free(name[m]); continue; }      /* a file with no ending has no history */
        int fd = vcf_entry_fd(cfg, e->name); uint64_t len = e->len; V9Stat so;
        if (fd >= 0 && own && (tmp[m] = tmp_name(data, "side"))) {   /* what says inside which data it is about, says the new uid from now on */
            const int bad = side_moved(e->kind, fd, len, now, tmp[m], err, sizeof err); vfi_close(fd); fd = bad ? -1 : vfi_disk_open(tmp[m], O_RDONLY);
            if (fd >= 0) { if (v9_fstat(fd, &so)) { vfi_close(fd); fd = -1; } else len = (uint64_t)so.st_size; }
        }
        op[m].op = VCF_PUT; op[m].name = name[m]; op[m].fd = fd; op[m].n = len; op[m].ms = e->ms; op[m++].mode = 0777;
        if (fd < 0) { rc = -1; if (!errno) errno = EIO; }
    }
    if (!rc && m) rc = vcf_commit(cfg, op, m);
    const int no = errno;
    for (uint32_t k = 0; k < m; k++) { if (op[k].fd >= 0) vfi_close(op[k].fd); free(name[k]); if (tmp[k]) { v9_unlink(tmp[k]); free(tmp[k]); } }
    free(op); free(name); free(tmp); vcf_let(s); errno = no;
    return rc;
}

/* ================================================================ one file in it, open */

typedef struct Vcw {
    struct Vcw *next; uint32_t refs; char *cfg; uint8_t id[32]; uint32_t no; int fd, wfd, gone, wrote; VcfHold *hold; uint64_t place, room, len, done; V9Stat st; pthread_mutex_t mu;      /* done: how long the others think it is */
    uint8_t *mem;                                                     /* or all of it: nobody is held up then */
} Vcw;
typedef struct { Vcw *w; int writes; } VcwHand;
static Vcw *vcw_all; static pthread_mutex_t vcw_mu = PTHREAD_MUTEX_INITIALIZER;

/* times and number: the same file has the same number until another one takes its name */
static void vcf_st(const uint8_t id[16], const VcfEnt *e, const V9Stat *c, uint64_t len, V9Stat *st) {
    uint64_t h = vcf_g(id) ^ vcf_g(id + 8) * 0x9E3779B97F4A7C15ull ^ (uint64_t)e->no * 0xD6E8FEB86659FD93ull; h ^= h >> 32; h *= 0xD6E8FEB86659FD93ull; h ^= h >> 29;
    *st = *c; st->st_ino = h | 1;
#ifdef _WIN32
    st->st_size = (int64_t)len; st->st_mtime = (int64_t)(e->ms / 1000); st->st_mtime_ns = (int64_t)e->ms * 1000000;
#else
    st->st_size = (off_t)len; st->st_nlink = 1;
#ifdef __APPLE__
    st->st_mtimespec.tv_sec = (time_t)(e->ms / 1000); st->st_mtimespec.tv_nsec = (long)(e->ms % 1000 * 1000000);
#else
    st->st_mtim.tv_sec = (time_t)(e->ms / 1000); st->st_mtim.tv_nsec = (long)(e->ms % 1000 * 1000000);
#endif
#endif
}
static void vcw_new(Vcw *w) {                                         /* with w->mu: what others have done to it since. Not while something here is still to be told */
    VcfState *s; V9Stat st;
    if (w->gone || w->mem || w->len != w->done || vcf_get(w->cfg, &s, NULL, &st) != 1) return;
    const VcfEnt *e = memcmp(s->id, w->id, 32) ? NULL : vcf_find_no(s, w->no);
    if (!e) w->gone = 1;                                              /* another one has its name. Who has it open keeps it, as with any file */
    else { if (e->place != w->place || e->room != w->room) vcf_hold_at(w->hold, e->place, e->room, 0); w->place = e->place; w->room = e->room; w->len = w->done = e->len; vcf_st(s->id, e, &st, e->len, &w->st); }
    vcf_let(s);
}
static int64_t vcw_pread(void *ctx, void *out, size_t n, uint64_t off) {
    Vcw *w = ((VcwHand *)ctx)->w;
    if (w->mem) { if (off >= w->len) return 0; if (n > w->len - off) n = (size_t)(w->len - off); memcpy(out, w->mem + off, n); return (int64_t)n; }
    pthread_mutex_lock(&w->mu);
    if (off + n > w->len) vcw_new(w);
    const uint64_t len = w->len, place = w->place;
    pthread_mutex_unlock(&w->mu);
    if (off >= len) return 0;
    if (n > len - off) n = (size_t)(len - off);
    return v9_pread(w->fd, out, n, place + off);                      /* the room stays as it is while .readers is held, also when the file has just moved */
}
static int vcw_zero(Vcw *w, uint64_t a, uint64_t z) {                /* what a room held before is not to be read */
    static const uint8_t none[8192];
    for (; a < z; a += sizeof none) if (vgd_out(w->wfd, none, z - a < sizeof none ? z - a : sizeof none, w->place + a)) return -1;
    return 0;
}
static int vcw_grow(Vcw *w, uint64_t to) {
    if (to <= w->room) return 0;
    VcfOp o; memset(&o, 0, sizeof o); o.op = VCF_GROW; o.no = w->no; o.n = w->len; o.room = to > w->len * 2 ? to : w->len * 2;
    if (vcf_commit(w->cfg, &o, 1)) return -1;
    w->place = o.at; w->room = o.room; vcf_hold_at(w->hold, w->place, w->room, 0);
    return 0;
}
static int64_t vcw_pwrite(void *ctx, const void *buf, size_t n, uint64_t off) {
    Vcw *w = ((VcwHand *)ctx)->w; int bad = 0;
    pthread_mutex_lock(&w->mu);
    vcw_new(w);
    if (w->gone) { errno = VCF_GONE; bad = 1; }
    bad = bad || vcw_grow(w, off + n) || (off > w->len && vcw_zero(w, w->len, off)) || vgd_out(w->wfd, (const uint8_t *)buf, n, w->place + off);
    if (!bad) { w->wrote = 1; if (off + n > w->len) w->len = off + n; }
    pthread_mutex_unlock(&w->mu);
    return bad ? -1 : (int64_t)n;
}
static int vcw_cut(void *ctx, uint64_t size) {
    Vcw *w = ((VcwHand *)ctx)->w; int bad = 0;
    pthread_mutex_lock(&w->mu);
    vcw_new(w);
    if (w->gone) { errno = VCF_GONE; bad = 1; }
    if (!bad && size > w->len) bad = vcw_grow(w, size) || vcw_zero(w, w->len, size);
    if (!bad && size != w->len) { w->len = size; w->wrote = 1; }
    pthread_mutex_unlock(&w->mu);
    return bad ? -1 : 0;
}
static int vcw_tell(Vcw *w) {                                        /* with w->mu */
    if (!w->wrote || w->gone) return 0;
    int bad;
    if (w->len != w->done) {                                          /* its first flush takes the bytes along */
        VcfOp o; memset(&o, 0, sizeof o); o.op = VCF_LEN; o.no = w->no; o.n = w->len; o.ms = (uint64_t)vu_now_ms();
        if (!(bad = vcf_commit(w->cfg, &o, 1))) w->done = w->len;
    } else bad = sys_flush(w->wfd);
    if (!bad) w->wrote = 0;
    return bad ? -1 : 0;
}
static int vcw_sync(void *ctx) { Vcw *w = ((VcwHand *)ctx)->w; pthread_mutex_lock(&w->mu); const int bad = vcw_tell(w); pthread_mutex_unlock(&w->mu); return bad; }
static int vcw_stat(void *ctx, V9Stat *st) {
    Vcw *w = ((VcwHand *)ctx)->w;
    if (w->mem) { *st = w->st; return 0; }
    pthread_mutex_lock(&w->mu);
    vcw_new(w); *st = w->st;
#ifdef _WIN32
    st->st_size = (int64_t)w->len;
#else
    st->st_size = (off_t)w->len;
#endif
    pthread_mutex_unlock(&w->mu);
    return 0;
}
static void *vcw_map(void *ctx, uint64_t off, size_t len) {
    Vcw *w = ((VcwHand *)ctx)->w;
    pthread_mutex_lock(&w->mu);
    const uint64_t place = w->place; const int in = !w->mem && off + len <= w->len;
    pthread_mutex_unlock(&w->mu);
    if (!in) { errno = ENODEV; return NULL; }
    return v9_mmap_ro(w->fd, place + off, len);                       /* where pages are larger than 4096 bytes the system may refuse: then it is read */
}
static void vcw_let(Vcw *w) {
    pthread_mutex_lock(&vcw_mu);
    const int last = !--w->refs;
    if (last) for (Vcw **q = &vcw_all; *q; q = &(*q)->next) if (*q == w) { *q = w->next; break; }
    pthread_mutex_unlock(&vcw_mu);
    if (!last) return;
    if (w->fd >= 0) v9_close_fd(w->fd);
    if (w->wfd >= 0) v9_close_fd(w->wfd);
    if (w->hold && vcf_hold_let(w->hold)) {                           /* nothing here reads it any more: now it can be made smaller */
        VcfState *s; V9Stat st; int lk;
        if (vcf_get(w->cfg, &s, NULL, &st) == 1) { const uint64_t used = vcf_used(s, 0), size = (uint64_t)st.st_size; vcf_let(s); if (size > used && size - used > size / 2 && size - used >= 1 << 20 && !lock_writers(w->cfg, 0, &lk)) { (void)vcf_tidy(w->cfg, 0); lock_drop(lk); } }
        beside_sweep(w->cfg);
    }
    pthread_mutex_destroy(&w->mu); free(w->mem); free(w->cfg); free(w);
}
static void vcw_shut(void *ctx) {
    VcwHand *h = (VcwHand *)ctx; const int e = errno;
    if (h->writes) { pthread_mutex_lock(&h->w->mu); if (vcw_tell(h->w)) VCOL_LOG_WARN(VCOL_SUB_UTILS, "%s: %s", h->w->cfg, errno == EBADMSG ? vcf_text : strerror(errno)); pthread_mutex_unlock(&h->w->mu); }
    vcw_let(h->w); free(h); errno = e;
}
static Vcw *vcw_make(const char *cfg) { Vcw *w = (Vcw *)edit_xcalloc(sizeof *w); w->refs = 1; w->cfg = v9_strdup(cfg); w->fd = w->wfd = -1; pthread_mutex_init(&w->mu, NULL); return w; }
/* All of it into memory. While it is read nobody has to know: what a state names is written over by the third commit after it at the earliest */
static Vcw *vcw_whole(const char *cfg, const char *name) {
    for (int t = 0; t < 20; t++) {
        VcfState *s, *z = NULL; V9Stat st, s2; if (vcf_get(cfg, &s, NULL, &st) != 1) return NULL;
        const VcfEnt *e = vcf_find(s, name); if (!e) { vcf_let(s); errno = ENOENT; return NULL; }
        Vcw *w = vcw_make(cfg); uint8_t sha[32]; int ok = (w->mem = (uint8_t *)malloc((size_t)e->len + 1)) != NULL, no = ENOMEM;
        const int fd = ok ? vfi_disk_open(cfg, O_RDONLY) : -1;
        if (ok) { ok = fd >= 0 && !v9_fstat(fd, &s2) && s2.st_ino == st.st_ino && vgd_raw(fd, w->mem, e->len, e->place) == (int64_t)e->len; no = errno ? errno : EIO; }
        if (fd >= 0) v9_close_fd(fd);
        if (ok && !e->own) { v9_sha256(w->mem, (size_t)e->len, sha); if (memcmp(sha, e->sha, 32)) { ok = t > 3 && vcf_lists(e->kind); no = EBADMSG; } }      /* these two can mend themselves, and refuse what is wrong */
        if (ok && e->own) { ok = vcf_get(cfg, &z, NULL, &s2) == 1 && s2.st_ino == st.st_ino && z->gen <= s->gen + 1; no = EBUSY; }
        if (ok) { w->len = w->done = e->len; vcf_st(s->id, e, &st, e->len, &w->st); }
        vcf_let(s); vcf_let(z);
        if (ok) return w;
        vcw_let(w); errno = no;
        if (no == ENOMEM || no == EACCES) return NULL;
        v9_sleep_ms(t < 3 ? 0 : 2);
    }
    if (errno == EBADMSG) vcf_fail(VU_E_CORRUPT, "%s in %s is damaged", name, cfg);
    return NULL;
}
static Vcw *vcw_part(const char *cfg, const char *name, int writes) {      /* in its place, held by .readers */
    VcfState *s; V9Stat st, s2; Vcw *w = NULL;
    if (vcf_get(cfg, &s, NULL, &st) != 1) return NULL;
    const VcfEnt *e = vcf_find(s, name);
    if (!e) { vcf_let(s); errno = ENOENT; return NULL; }
    pthread_mutex_lock(&vcw_mu);
    for (Vcw *q = vcw_all; q && !w; q = q->next) if (q->no == e->no && !memcmp(q->id, s->id, 32) && !strcmp(q->cfg, cfg)) { w = q; w->refs++; }
    pthread_mutex_unlock(&vcw_mu);
    vcf_let(s);
    if (!w) {
        w = vcw_make(cfg);
        if ((w->hold = vcf_hold(cfg))) {}
        else if (writes) goto bad;
        else { vcw_let(w); return vcw_whole(cfg, name); }             /* a folder that cannot be written to */
        if ((w->fd = vfi_disk_open(cfg, O_RDONLY)) < 0 || vcf_get(cfg, &s, NULL, &st) != 1) { const int no = errno; vcf_hold_at(w->hold, 0, 0, 1); errno = no; goto bad; }               /* as it is now that nobody can take it away */
        if (!(e = vcf_find(s, name)) || v9_fstat(w->fd, &s2) || s2.st_ino != st.st_ino) { vcf_hold_at(w->hold, 0, 0, 1); vcf_let(s); errno = ENOENT; goto bad; }
        vcf_hold_at(w->hold, e->place, e->room, 1);
        memcpy(w->id, s->id, 32); w->no = e->no; w->place = e->place; w->room = e->room; w->len = w->done = e->len; vcf_st(s->id, e, &st, e->len, &w->st);
        vcf_let(s);
        pthread_mutex_lock(&vcw_mu); w->next = vcw_all; vcw_all = w; pthread_mutex_unlock(&vcw_mu);
    }
    if (writes) {
        pthread_mutex_lock(&w->mu);
        const int no = w->wfd < 0 && (w->wfd = vfi_disk_open(cfg, O_RDWR)) < 0;
        pthread_mutex_unlock(&w->mu);
        if (no) goto bad;
    }
    return w;
bad:;
    const int no = errno; vcw_let(w); errno = no;
    return NULL;
}

/* ================================================================ the one place where such a file is opened, asked for, written, moved and removed */

static int vcf_equal(int a, int b) {                                  /* 1: the same bytes */
    V9Stat x, y; uint8_t *p = (uint8_t *)malloc(1 << 17); int same = p && !vgd_st(a, &x) && !vgd_st(b, &y) && x.st_size == y.st_size;
    for (uint64_t k = 0; same && k < (uint64_t)x.st_size;) { const int64_t n = vgd_raw(a, p, 1 << 16, k), m = vgd_raw(b, p + (1 << 16), 1 << 16, k); if (n != m || n <= 0 || memcmp(p, p + (1 << 16), (size_t)n)) same = 0; k += n > 0 ? (uint64_t)n : 0; }
    free(p); return same;
}
static VfiFile *vcf_file(Vcw *w, int writes) {                        /* takes over the hold on w, also when it fails */
    VcwHand *h = (VcwHand *)edit_xcalloc(sizeof *h); h->w = w; h->writes = writes;
    VfiIo io; memset(&io, 0, sizeof io); io.pread = vcw_pread; io.close = vcw_shut; io.ctx = h; io.size = w->len; io.stat = vcw_stat; io.sync = writes ? vcw_sync : NULL; io.pwrite = writes ? vcw_pwrite : NULL; io.cut = writes ? vcw_cut : NULL; io.map = w->mem ? NULL : vcw_map;
    VfiFile *f = vfi_new(&io, &w->st);
    if (!f) vcw_shut(h);
    return f;
}
static int vcf_hand(Vcw *w, int writes) { VfiFile *f = vcf_file(w, writes); return f ? vfi_fd_new(f) : -1; }
static int vcf_entry_fd(const char *cfg, const char *name) { Vcw *w = vcw_whole(cfg, name); return w ? vcf_hand(w, 0) : -1; }
/* What is beside and in there, too, has to be the same: nobody guesses which one counts. 1: it lies in there, 0: it does not, -1 */
static int vcf_which(const char *path, const char *cfg, VcfState **s, const VcfEnt **e, V9Stat *st) {
    V9Stat b; *e = NULL;
    const int is = vcf_get(cfg, s, NULL, st);
    if (is < 1) return is;
    { uint8_t uid[VCOL_UID_LEN]; const uint32_t at = vcf_look((*s)->e, (*s)->n, cfg, vcf_last(path), uid); if (at == (*s)->n) { vcf_let(*s); *s = NULL; return 0; } *e = &(*s)->e[at]; }
    if (vfi_disk_stat(path, &b)) return 1;
    Vcw *w = vcw_whole(cfg, (*e)->name); const int in = w ? vcf_hand(w, 0) : -1, out = vfi_disk_open(path, O_RDONLY), same = in >= 0 && out >= 0 && vcf_equal(in, out);
    if (in >= 0) vfi_close(in);
    if (out >= 0) v9_close_fd(out);
    if (same || (vfi_disk_stat(path, &b) && errno == ENOENT)) return 1;
    vcf_let(*s); *s = NULL; *e = NULL;
    return vcf_fail(VU_E_CONFLICT, "%s stands beside %s and inside it, and they differ: `vcol config take --replace` takes the one beside; or delete that one", vcf_last(path), VCF_NAME);
}
static int vcf_open(const char *path, int flags, VfiFile **f) {
    if (!vcf_is(path)) return 0;
    char *cfg = vcf_of(path); VcfState *s = NULL; const VcfEnt *e; V9Stat st; Vcw *w = NULL; const int writes = (flags & (O_WRONLY | O_RDWR)) != 0;
    int is = writes && vcf_part(path) ? -1 : vcf_which(path, cfg, &s, &e, &st);
    if (is == 1 && writes && e->own && s->form == 2 && strcmp(e->name, vcf_last(path))) {      /* the data were renamed by hand: from now on it is called like them */
        VcfOp o; memset(&o, 0, sizeof o); o.op = VCF_MOVE; o.name = o.to = vcf_last(path);
        vcf_let(s); s = NULL;
        is = vcf_commit(cfg, &o, 1) ? -1 : vcf_which(path, cfg, &s, &e, &st);
    }
    if (is == 1) {
        if (flags & O_CREAT && flags & O_EXCL) { errno = EEXIST; is = -1; }
        else if (writes && !e->own) { errno = EROFS; is = -1; }       /* a new one takes its place, always */
        else if (!writes && (!e->own || (e->kind != VCF_HIST && e->len <= VCF_SMALL))) w = vcw_whole(cfg, e->name);
        else w = vcw_part(cfg, e->name, writes);
        if (is == 1 && !w) is = -1;
    }
    vcf_let(s);
    if (w) {
        if (!(*f = vcf_file(w, writes))) is = -1;
        else if (flags & O_TRUNC && writes && vcw_cut((*f)->io.ctx, 0)) { vfi_drop(*f); is = -1; }
    }
    const int no = errno; free(cfg); errno = no;
    return is;
}
static int vcf_stat(const char *path, V9Stat *st) {
    if (!vcf_is(path)) return 0;
    char *cfg = vcf_of(path); VcfState *s = NULL; const VcfEnt *e; V9Stat c;
    const int is = vcf_which(path, cfg, &s, &e, &c);
    if (is == 1) {
        uint64_t len = e->len;
        pthread_mutex_lock(&vcw_mu);
        for (Vcw *q = vcw_all; q; q = q->next) if (q->no == e->no && !memcmp(q->id, s->id, 32) && !strcmp(q->cfg, cfg)) { pthread_mutex_lock(&q->mu); if (q->len != q->done) len = q->len; pthread_mutex_unlock(&q->mu); }      /* what this program has just written */
        pthread_mutex_unlock(&vcw_mu);
        vcf_st(s->id, e, &c, len, st);
    }
    vcf_let(s);
    const int no = errno; free(cfg); errno = no;
    return is;
}
static int vcf_put(const char *cfg, const char *name, int fd, int excl) {
    V9Stat st; VcfOp o; memset(&o, 0, sizeof o);
    if (vgd_st(fd, &st)) return -1;
    { char *p = vu_dup(cfg, strlen(cfg) - (sizeof VCF_NAME - 1)), *q = vu_join(p, name); const int bad = vcf_part(q), no = errno; free(p); free(q); errno = no; if (bad) return -1; }
    o.op = VCF_PUT; o.name = name; o.fd = fd; o.excl = excl; o.n = (uint64_t)st.st_size; o.ms = (uint64_t)vu_now_ms(); o.mode = st.st_mode & 0777;
#ifdef _WIN32
    o.mode = 0777;
#endif
    return vcf_commit(cfg, &o, 1);
}
/* What lies beside goes in, then it is removed. The caller has the lock of that file. 0, also when there is nothing to do; -1 */
static int vcf_take(const char *path) {
    V9Stat st, c; int bad = 0;
    if (!vcf_is(path) || vfi_disk_stat(path, &st) || !V9_ISREG(st.st_mode)) return 0;
    char *cfg = vcf_of(path); VcfState *s = NULL; const VcfEnt *e;
    const int is = vcol_safe_here() || !vfi_disk_stat(cfg, &c) ? vcf_which(path, cfg, &s, &e, &c) : 2;
    vcf_let(s);
    if (!is) { const int fd = vfi_disk_open(path, O_RDONLY); bad = fd < 0 || vcf_put(cfg, vcf_last(path), fd, 1); const int no = errno; if (fd >= 0) v9_close_fd(fd); errno = no; }
    if (is < 0 || bad || (is < 2 && vfi_disk_unlink(path) && errno != ENOENT)) bad = -1;
    const int no = errno; free(cfg); errno = no;
    return bad;
}
static int vcf_rename(const char *from, const char *to) {
    const int a = vcf_is(from), b = vcf_is(to);
    if (!a && !b) return 0;
    char *ca = vcf_of(from), *cb = vcf_of(to); V9Stat st; VcfState *s = NULL; const VcfEnt *e; int rc = -1;
    const int in = (a && vcf_part(from)) || (b && vcf_part(to)) ? -1 : a ? vcf_which(from, ca, &s, &e, &st) : 0; vcf_let(s);
    if (in < 0) goto out;
    if (b && !vcol_safe_here() && vfi_disk_stat(cb, &st)) { rc = 0; goto out; }
    if (!in && !b) { rc = 0; goto out; }
    if (!in && vfi_disk_stat(from, &st)) goto out;
    if (b) {
        if (vcf_take(to)) goto out;                                   /* first the old one as it is: so no power cut leaves two that differ */
        VcfOp o; memset(&o, 0, sizeof o); o.op = VCF_MOVE; o.name = vcf_last(from); o.to = vcf_last(to);
        int own1, own2; (void)vcf_kind(o.name, &own1); (void)vcf_kind(o.to, &own2);
        if (in && !strcmp(ca, cb) && own1 == own2) { if (!vcf_commit(ca, &o, 1)) { if (vfi_disk_unlink(from) && errno != ENOENT) goto out; rc = 1; } goto out; }
    }
    {
        const int fd = in ? vfi_bare(from) : vfi_disk_open(from, O_RDONLY);
        if (fd < 0) goto out;
        int bad;
        if (b) bad = vcf_put(cb, vcf_last(to), fd, 0);
        else {                                                        /* out of it, as a file */
            char *tmp = tmp_name(to, "new"); const int w = tmp ? v9_open(tmp, (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600) : -1;
            bad = w < 0 || vgd_st(fd, &st) || vcf_bytes(fd, 0, w, 0, (uint64_t)st.st_size, NULL) || sys_flush(w);
#ifndef _WIN32
            if (!bad) (void)!fchmod(w, st.st_mode & 0777);
#endif
            int no = errno; if (w >= 0) v9_close_fd(w);
            if (!bad && vfi_disk_rename(tmp, to)) { bad = 1; no = errno; }
            if (bad && w >= 0) vfi_disk_unlink(tmp);
            free(tmp); errno = no;
        }
        const int no = errno; vfi_close(fd); errno = no;
        if (bad) goto out;
        if (in) { VcfOp o; memset(&o, 0, sizeof o); o.op = VCF_DROP; o.name = vcf_last(from); if (vcf_commit(ca, &o, 1)) goto out; }
        rc = (vfi_disk_unlink(from) && errno != ENOENT) ? -1 : 1;
    }
out:;
    const int no = errno; free(ca); free(cb); errno = no;
    return rc;
}
static int vcf_link(const char *from, const char *to) {               /* a second one: a copy. Not over one that is there */
    if (!vcf_is(to)) { V9Stat st; if (vcf_is(from) && vfi_disk_stat(from, &st)) { errno = EXDEV; return -1; } return 0; }      /* callers copy then */
    char *cfg = vcf_of(to); V9Stat st; int rc = -1;
    if (!vfi_disk_stat(to, &st)) errno = EEXIST;
    else if (!vcol_safe_here() && vfi_disk_stat(cfg, &st)) rc = 0;
    else { const int fd = vfi_bare(from); if (fd >= 0) { rc = vcf_put(cfg, vcf_last(to), fd, 1) ? -1 : 1; const int no = errno; vfi_close(fd); errno = no; } }
    const int no = errno; free(cfg); errno = no;
    return rc;
}
static int vcf_unlink(const char *path) {
    if (!vcf_is(path)) return 0;
    if (vcf_part(path)) return -1;
    char *cfg = vcf_of(path); VcfState *s = NULL; V9Stat st; int rc = 0; uint8_t uid[VCOL_UID_LEN];
    const int is = vcf_get(cfg, &s, NULL, &st);
    if (is < 0) rc = -1;
    else if (is && vcf_look(s->e, s->n, cfg, vcf_last(path), uid) < s->n) {
        VcfOp o; memset(&o, 0, sizeof o); o.op = VCF_DROP; o.name = vcf_last(path);
        rc = vfi_disk_unlink(path) && errno != ENOENT ? -1 : vcf_commit(cfg, &o, 1) ? -1 : 1;      /* the one beside first: it must not come to life again */
    }
    vcf_let(s);
    const int no = errno; free(cfg); errno = no;
    return rc;
}
/* two names of the same bytes, with one of them in Config.vcol at least: there a second name is a copy */
static int vcf_twins(const char *a, const char *b) {
    V9Stat x, y; if (!vcf_is(a) && !vcf_is(b)) return 0;
    if (!vfi_disk_stat(a, &x) && !vfi_disk_stat(b, &y)) return 0;
    const int p = vfi_bare(a), q = vfi_bare(b), same = p >= 0 && q >= 0 && vcf_equal(p, q);
    if (p >= 0) vfi_close(p);
    if (q >= 0) vfi_close(q);
    return same;
}
/* The names in a folder as sys_names, with what lies in its Config.vcol in place of that file. Not sorted */
static int64_t vcf_names(const char *dir, char ***out) {
    int64_t n = sys_names(dir, out); if (n < 0) return n;
    char *in = lock_path(dir, "/"), *cfg = lock_path(in, VCF_NAME); VcfState *s = NULL; V9Stat st;
    if (vcf_get(cfg, &s, NULL, &st) == 1) {
        *out = (char **)conv_xrealloc(*out, ((size_t)n + s->n + 1) * sizeof **out);
        for (int64_t k = 0; k < n; k++) if (!strcmp((*out)[k], VCF_NAME)) { free((*out)[k]); (*out)[k] = (*out)[--n]; break; }
        for (uint32_t k = 0; k < s->n; k++) { int64_t z = 0; while (z < n && strcmp((*out)[z], s->e[k].name)) z++; if (z == n) (*out)[n++] = v9_strdup(s->e[k].name); }
    }
    vcf_let(s); free(in); free(cfg);
    return n;
}
