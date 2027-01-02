/* copy.c: files and folders between drives, archives and Vcol file systems (design: .dmp/design/this-computer.md, 5). Part of pc.c.
 *
 * Five ways: drive to drive, drive to archive, drive to file system, and the two ways back. cpy_go looks at everything first (cpy_scan) and writes nothing meanwhile; with `plan` that is all it does.
 *
 * ON A DRIVE every file is written under a name of its own (.vcol.part-<16 hex digits>, which the next start of Vcol removes when this one is killed: utils/os/made.c), is flushed, read again and compared, and only then gets
 * its name, with a call that never replaces anything nobody spoke of. IN A FILE SYSTEM and IN AN ARCHIVE the same is true by their commits; a file of more than CPY_WHOLE bytes that goes into a file system in the place of
 * one with versions or several names is written in pieces, after the old bytes were kept as a version.
 * Links are copied as links and never followed. What fails is noted with its name, and the rest goes on. */
#define CPY_STEP (4u << 20)                                           /* bytes of one step */
#define CPY_WHOLE (64ull << 20)                                       /* into a file system: up to here in one piece, so that nobody sees half of it */
#define CPY_LOT (16ull << 20)                                         /* small files go together: into a file system */
#define CPY_LOT_ARC (256ull << 20)                                    /* and into an archive */
#define CPY_TELL 200u                                                 /* names in a list of the answer */
#define CPY_MOST 20000000ull                                          /* things in one copy */
#define CPY_LATE 64u                                                  /* so many small files are on their way to the disk together: it takes them in one go */
#define CPY_LATE_MOST (64ull << 20)
#define CPY_PART ".vcol.part-"
#ifdef __APPLE__
#define PC_MAC_NAMES 1                                                /* capitals do not count, and names are Unicode */
#else
#define PC_MAC_NAMES 0
#endif
enum { CPY_DRIVE, CPY_ARC, CPY_FS };
enum { CPY_LEAVE, CPY_BOTH, CPY_REPLACE, CPY_NEWER };
typedef struct { int kind; const char *root; char *base; Vac *a; Vfs *v; const char *file; } CpySide;      /* base: the folder below root (drive), "a/b" (archive, "" the top), "/a/b" (file system). file: of the archive or file system */
typedef struct { const WJDoc *d; int64_t each; int there, compare, plan, no_cloud; PcTell tell; void *ctx; const volatile int *stop; } CpyWant;
enum { CPY_DO, CPY_LEFT, CPY_NO, CPY_DONE };
typedef struct {
    char *src, *to; uint64_t size, dev, ino, tsize; int64_t ns; int letters; uint32_t up; uint8_t kind, act, there, cloud, holes, readable, top, whole, many, attrs;      /* up: the folder it is in, from 1. there: 1 the same kind is there, 2 something else. whole: copied with all that belongs to it. many: the file has more names */
} CpyItem;
typedef struct { char *name, *why; } CpyWhy;
typedef struct { CpyWhy *l; uint64_t n; } CpyWhys;                     /* n may be more than CPY_TELL: those are only counted */
typedef struct { uint64_t *h, n, cap; } CpySet;
typedef struct { CpyItem *i; char part[32]; int fd; uint64_t n; uint8_t sha[32]; } CpyLate;      /* written, and without its name yet */
typedef struct {
    const CpyWant *w; CpySide from, to; CpyItem *it; uint64_t n, cap; char *err; size_t errlen;
    int win, fat, icase; char system[32]; uint64_t room; int room_known;      /* of the target */
    uint64_t files, folders, bytes, links, cloud_files, cloud_bytes, left, compared, done_files, done_bytes, work, at, told; CpyWhys there, cannot, notes; uint32_t lost; CpySet names; struct { uint64_t dev, ino, at; } *twin; uint64_t ntwin, ctwin; uint64_t to_dev, to_ino; char *to_real;
    PcDir dir; char *dir_of; int dir_ok; CpyLate late[CPY_LATE]; uint32_t nlate; uint64_t late_bytes; uint8_t *buf;                /* the folder of the drive that is written to */
} Cpy;
enum { CPY_L_RIGHTS = 1, CPY_L_ATTRS = 2, CPY_L_EFS = 4, CPY_L_OWNER = 8, CPY_L_ACL = 16, CPY_L_VERSIONS = 32, CPY_L_NAMES = 64 };
static const char *const cpy_lost[] = {
    "who may read and write it: this drive does not keep such rights", "extra attributes", "files that Windows has encrypted come out readable", "who owns them: the copies are yours", "rights that were given to single people or groups",
    "older versions of the files stay where they are", "files with several names become files of their own"};

#define CPY_ERR c->err, c->errlen
static int cpy_end(Cpy *c) { return v9_told(c->w->stop) ? vu_fail(CPY_ERR, VU_E_OTHER, "stopped") : VU_OK; }
static void cpy_tell(Cpy *c, uint64_t n) { c->at += n; if (c->w->tell) c->w->tell(c->w->ctx, c->at < c->work ? c->at : c->work, c->work); }
static void cpy_why(CpyWhys *l, const char *raw, const char *why) {
    if (l->n++ >= CPY_TELL) return;
    if (!l->l) l->l = (CpyWhy *)edit_xcalloc(CPY_TELL * sizeof *l->l);
    l->l[l->n - 1].name = pc_rel_out(raw); l->l[l->n - 1].why = why ? vu_dup(why, strlen(why)) : NULL;
}
static void cpy_why_free(CpyWhys *l) { for (uint64_t k = 0; k < l->n && k < CPY_TELL; k++) { free(l->l[k].name); free(l->l[k].why); } free(l->l); }
static void cpy_note(Cpy *c, CpyItem *i, const char *why) { i->act = CPY_NO; cpy_why(&c->notes, i->to, why); }
static void cpy_says(int e, char *o, size_t n) {                      /* what the system said, in words that help */
    snprintf(o, n, "%s", e == EACCES || e == EPERM ? "the system does not let this account do that" : e == ENOSPC ? "the drive is full" : e == EEXIST ? "something with this name came there meanwhile" : e == ETXTBSY || e == EBUSY ? "another program is using it" : e == ELOOP ? "a link took its place" : sys_strerror(e));
}
static void cpy_noted(Cpy *c, CpyItem *i, int e) { char s[200]; cpy_says(e, s, sizeof s); cpy_note(c, i, s); }

/* ---- sets of names, as numbers of 64 bits */
static uint64_t cpy_hash(const Cpy *c, const char *s) {
    uint64_t h = 0xCBF29CE484222325ull; for (; *s; s++) { uint8_t x = (uint8_t)*s; if (c->icase && x >= 'A' && x <= 'Z') x += 32; h = (h ^ x) * 0x100000001B3ull; } h ^= h >> 29; h *= 0xBF58476D1CE4E5B9ull; h ^= h >> 32; return h ? h : 1;
}
static int cpy_in(CpySet *s, uint64_t h, int add) {                   /* 1: it is in there */
    if (add && 2 * (s->n + 1) > s->cap) { CpySet o = *s; s->cap = o.cap ? 2 * o.cap : 1024; s->n = 0; s->h = (uint64_t *)edit_xcalloc((size_t)s->cap * 8); for (uint64_t k = 0; k < o.cap; k++) if (o.h[k]) cpy_in(s, o.h[k], 1); free(o.h); }
    if (!s->cap) return 0;
    uint64_t at = h & (s->cap - 1); while (s->h[at]) { if (s->h[at] == h) return 1; at = (at + 1) & (s->cap - 1); } if (add) { s->h[at] = h; s->n++; } return 0;
}

/* ---- one thing at the target */
typedef struct { int kind; uint64_t size; int64_t ns; uint64_t dev, ino; } CpyThere;      /* kind -1: nothing is there */
static char *cpy_join(const char *base, const char *rel) { return !*base ? vu_dup(rel, strlen(rel)) : !strcmp(base, "/") ? vu_join("/", rel) : vu_path(base, rel); }
static int cpy_dir(Cpy *c, const char *up) {                          /* the folder `up` below the base, open. errno */
    if (c->dir_ok && !strcmp(c->dir_of, up)) return 0;
    if (c->dir_ok) { if (!c->w->plan) pcs_settle(&c->dir); pcs_shut(&c->dir); c->dir_ok = 0; }
    free(c->dir_of); c->dir_of = vu_dup(up, strlen(up)); char *p = *up ? cpy_join(c->to.base, up) : vu_dup(c->to.base, strlen(c->to.base)); const int rc = pcs_dir(c->to.root, p, &c->dir), e = errno; free(p); c->dir_ok = !rc; errno = e; return rc;
}
static int cpy_look(Cpy *c, const char *rel, CpyThere *t) {           /* -1: errno, or the message in c->err with errno 0 */
    memset(t, 0, sizeof *t); t->kind = -1; char *up, e[400]; const char *name;
    if (c->to.kind == CPY_DRIVE) {
        PcEntry x; pc_cut(rel, &up, &name); int k = 0; if (cpy_dir(c, up) || pcs_entry(&c->dir, name, &x)) k = errno; free(up);
        if (k) { if (k == ENOENT || k == ENOTDIR) return 0; errno = k; return -1; }
        t->kind = x.kind; t->size = x.size; t->ns = x.mtime * 1000000; t->dev = x.dev; t->ino = x.ino; return 0;
    }
    char *p = cpy_join(c->to.base, rel); int rc;
    if (c->to.kind == CPY_ARC) { VacEntry x; if (!(rc = vac_stat(c->to.a, p, &x, e, sizeof e))) { t->kind = x.kind == VAC_FOLDER ? PC_FOLDER : x.kind == VAC_SYMLINK ? PC_LINK : PC_FILE; t->size = x.size; t->ns = x.mtime; } }
    else { VfsEntry x; if (!(rc = vfs_stat(c->to.v, p, &x, e, sizeof e))) { t->kind = x.kind == VFS_FOLDER ? PC_FOLDER : x.kind == VFS_LINK ? PC_LINK : PC_FILE; t->size = x.size; t->ns = x.mtime; } }
    free(p); if (rc && rc != VU_E_NOTFOUND) { (void)vu_fail(CPY_ERR, rc, "%s", e); errno = 0; return -1; } return 0;
}
static const char *cpy_name_no(const Cpy *c, const char *s, size_t n) {      /* NULL, or why the target cannot have this name */
    if (!n || (n == 1 && *s == '.') || (n == 2 && s[0] == '.' && s[1] == '.') || memchr(s, '/', n) || memchr(s, 0, n)) return "this is no name of a file";
    if (c->to.kind == CPY_ARC) return vax_name_ok(s, n) ? NULL : "an archive cannot have this name";
    if (c->to.kind == CPY_FS) return n <= VFS_NAME_MOST ? NULL : "a file system cannot have a name as long as this";
    if (PC_WIN && n > 765) return "this name is too long";
    if (!PC_WIN && n > 255) return "it is longer than 255 bytes";
    if ((c->win || PC_MAC_NAMES) && !vk()->utf8((const uint8_t *)s, n)) return "this name is no Unicode, and the drive can have nothing else";
    return c->win ? pc_not_win(s, n) : NULL;
}
static char *cpy_number(Cpy *c, const char *rel, int folder) {        /* "a/b.txt" -> "a/b (2).txt", the first that is free. NULL with errno */
    const char *s = strrchr(rel, '/'), *name = s ? s + 1 : rel, *dot = folder ? NULL : strrchr(name, '.'); const size_t n = strlen(rel), head = dot && dot > name ? (size_t)(dot - rel) : n; char *o = (char *)edit_xmalloc(n + 32);
    for (uint32_t k = 2; k < 100000; k++) {
        CpyThere t; snprintf(o, n + 32, "%.*s (%u)%s", (int)head, rel, k, rel + head); if (cpy_in(&c->names, cpy_hash(c, o), 0)) continue;
        if (cpy_look(c, o, &t)) { free(o); return NULL; }
        if (t.kind < 0) return o;
    }
    free(o); errno = EEXIST; return NULL;
}

/* ================================================================ looking at everything */

static int cpy_each(const Cpy *c, const char *rel) {                  /* what is done when it is there already */
    static const char *const w[] = {"leave", "both", "replace", "newer"}; if (c->w->each < 0) return c->w->there;
    char *as = pc_rel_out(rel), *s = vj_dup(c->w->d, ov_get(c->w->d, c->w->each, as)); int how = c->w->there; for (int k = 0; s && k < 4; k++) if (!strcmp(s, w[k])) how = k;
    free(as); free(s); return how;
}
/* one more thing: may it be there, is something there, what is done then. Takes src. -> its number from 1, when something can be put below it; 0: no; < 0: the end */
static int64_t cpy_add(Cpy *c, char *src, const char *name, CpyItem x) {
    if (c->n >= CPY_MOST) { free(src); return vu_fail(CPY_ERR, VU_E_LIMIT, "more than %llu files at once: copy the folders in it one by one", VU_U(CPY_MOST)); }
    const CpyItem *up = x.up ? &c->it[x.up - 1] : NULL; x.src = src; x.to = up ? vu_path(up->to, name) : vu_dup(name, strlen(name)); x.act = CPY_DO;
    const char *no = cpy_name_no(c, name, strlen(name)); char why[300]; CpyThere t; t.kind = -1;
    if (!no && x.kind == PC_OTHER) no = "a device, a pipe or a socket: there is nothing in it to copy";
    if (!no && x.kind <= PC_FOLDER && !x.readable) no = "this account may not read it";
    if (!no && x.kind == PC_FILE && c->fat && x.size > 0xFFFFFFFFull) no = "FAT32 has no files of 4 GiB and more";
    if (!no && c->to.kind == CPY_ARC) { char *p = cpy_join(c->to.base, x.to), e[200]; if (vac_path_ok(p, e, sizeof e)) no = "an archive cannot have this path"; free(p); }
    if (!no && !(up && !up->there && !up->whole) && cpy_look(c, x.to, &t)) { if (!errno) { free(x.src); free(x.to); return VU_E_OTHER; } cpy_says(errno, why, sizeof why); no = why; }
    if (!no && t.kind >= 0) {
        x.there = t.kind == x.kind ? 1 : 2; x.tsize = t.size; const int how = cpy_each(c, x.to), self = c->from.kind == CPY_DRIVE && x.ino && t.ino == x.ino && t.dev == x.dev;
        if (x.kind != PC_FOLDER || x.there == 2 || self) cpy_why(&c->there, x.to, NULL);
        if (how == CPY_BOTH && (x.kind != PC_FOLDER || x.there == 2 || self)) { char *o = cpy_number(c, x.to, x.kind == PC_FOLDER); if (!o) { if (!errno) { free(x.src); free(x.to); return VU_E_OTHER; } cpy_says(errno, why, sizeof why); no = why; } else { free(x.to); x.to = o; x.there = 0; } }
        else if (self) x.act = CPY_LEFT;
        else if (x.there == 2) { if (how == CPY_LEAVE) x.act = CPY_LEFT; else no = t.kind == PC_FOLDER ? "a folder with this name is there" : x.kind == PC_FOLDER ? "a file with this name is there" : "a link with this name is there"; }
        else if (x.kind != PC_FOLDER && (how == CPY_LEAVE || (how == CPY_NEWER && x.ns <= t.ns + 2000000000ll))) x.act = CPY_LEFT;      /* FAT knows times of two seconds */
        else if (x.kind == PC_LINK) no = "a link with this name is there";
    }
    if (!no && x.cloud && x.kind == PC_FILE && c->w->no_cloud && x.act == CPY_DO) { x.act = CPY_LEFT; c->cloud_files++; c->cloud_bytes += x.size; }
    if (!no && cpy_in(&c->names, cpy_hash(c, x.to), 1)) no = c->icase ? "its name differs only in capitals from that of another one, and the target does not tell them apart" : "another one of the chosen has the same name";
    if (no) { x.act = CPY_NO; cpy_why(&c->cannot, x.to, no); }
    if (x.act == CPY_DO && x.kind != PC_FILE) { if (x.kind == PC_FOLDER) c->folders++; else c->links++; }
    if (x.act == CPY_DO && x.kind == PC_FILE) { c->files++; c->bytes += x.size; if (x.cloud) { c->cloud_files++; c->cloud_bytes += x.size; } }
    if (x.act == CPY_LEFT) c->left++;
    if (c->n == c->cap) c->it = (CpyItem *)edit_xrealloc(c->it, (size_t)(c->cap = c->cap ? 2 * c->cap : 256) * sizeof *c->it);
    c->it[c->n++] = x; if (c->w->tell && !(c->n & 1023)) c->w->tell(c->w->ctx, c->n, 0);
    return x.act == CPY_DO && x.kind == PC_FOLDER ? (int64_t)c->n : 0;
}
static int cpy_part(const char *s) { const size_t n = sizeof CPY_PART - 1; return !strncmp(s, CPY_PART, n) && strlen(s) == n + 16 && strspn(s + n, "0123456789abcdef") == 16; }
/* what is never copied from a drive, without a word: what we left there ourselves, and what belongs to a running program. NULL: copy it */
static int cpy_mine(Cpy *c, const char *whole, const char *name) {    /* 1: leave it out in silence, 2: with a word */
    if (cpy_part(name)) return 1;
    const size_t n = strlen(whole); const char *end = n > 5 ? whole + n - 5 : "";
    if (!strcmp(end, ".lock") || (n > 4 && !strcmp(whole + n - 4, ".wal")) || !strcmp(end, ".repl")) {
        char *of = vu_dup(whole, n - (end[1] == 'l' || end[1] == 'r' ? 5 : 4)); V9Stat st; const int ours = vvr_ends(of, ".vcol") && !v9_stat(of, &st); free(of); if (ours) return 1;
    }
    if (c->to.file && c->to_real) { const size_t m = strlen(c->to_real); if (!strncmp(whole, c->to_real, m) && (!whole[m] || !strcmp(whole + m, ".data"))) return 2; }
    return 0;
}
static int cpy_scan_drive(Cpy *c, const char *name) {                 /* name: as the system has it */
    char *first = cpy_join(c->from.base, name); int rc = VU_OK;
    typedef struct { char *rel; uint32_t up; } Way; Way *way = (Way *)edit_xmalloc(64 * sizeof *way); uint64_t nway = 0, cway = 64;
    /* the chosen one comes by itself, everything else from the lists of the folders */
    for (int top = 1; (top || nway) && !rc; top = 0) {
        Way at = {NULL, 0}; PcDir d; PcNames l; memset(&l, 0, sizeof l); int e = 0; char *up = NULL; const char *one = NULL;
        if (top) { pc_cut(first, &up, &one); at.rel = vu_dup(up, strlen(up)); } else at = way[--nway];
        if (pcs_dir(c->from.root, at.rel, &d)) e = errno; else if (top) { PcEntry x; if (pcs_entry(&d, one, &x)) { e = errno; pcs_shut(&d); } else { memset(&l, 0, sizeof l); pc_entry_add(&l, one, strlen(one), &x); } } else if (pc_names(&d, 1, c->w->stop, &l)) { e = errno; pcs_shut(&d); }
        free(up);
        if (e) {
            if (top) { char *s = pc_rel_out(first); rc = pc_no(e, s, CPY_ERR); free(s); }
            else if (!(rc = cpy_end(c))) { char s[200]; cpy_says(e, s, sizeof s); cpy_why(&c->cannot, c->it[at.up - 1].to, s); }
            pc_names_free(&l); free(at.rel); continue;
        }
        for (uint64_t k = 0; k < l.n && !rc; k++) {
            PcEntry x = l.e[k]; const char *s = l.t + x.off; if (!(k & 255) && (rc = cpy_end(c))) break;
            if ((!x.full || (x.kind == PC_FOLDER && !x.ino)) && pcs_entry(&d, s, &x)) { if (errno == ENOENT) continue; x.kind = l.e[k].kind; x.may = 0; }
            char *rel = *at.rel ? vu_path(at.rel, s) : vu_dup(s, strlen(s)), *whole = pc_whole(c->from.root, rel); const int mine = cpy_mine(c, whole, s); CpyItem i; memset(&i, 0, sizeof i);
            if (mine == 1) { free(rel); free(whole); continue; }
            i.up = at.up; i.top = at.up == 0; i.kind = x.kind; i.size = x.kind == PC_FILE ? x.size : 0; i.dev = x.dev; i.ino = x.ino; i.ns = x.mtime * 1000000; i.letters = pcs_letters(&x); i.cloud = x.cloud; i.holes = x.kind == PC_FILE && !x.cloud && x.disk + 4096 < x.size; i.readable = (x.may & PC_MAY_READ) != 0;
            if (x.kind == PC_FILE && PC_WIN && x.mode & 0x4000u /* ENCRYPTED */) c->lost |= CPY_L_EFS;
            i.many = x.kind == PC_FILE && x.names > 1 && x.ino; if (i.many && c->to.kind == CPY_ARC) c->lost |= CPY_L_NAMES;
            const char *not = mine == 2 ? "this is the file that it is copied into" : x.kind == PC_FOLDER && x.mount && at.up ? "another drive begins here: copy it by itself" : x.kind == PC_FOLDER && pc_ours(whole) ? "a folder of Vcol itself, with settings or keys" : NULL;
            if (x.kind == PC_FOLDER && c->to.kind == CPY_DRIVE && x.ino && x.ino == c->to_ino && x.dev == c->to_dev) rc = vu_fail(CPY_ERR, VU_E_ARG, "a folder cannot be copied into itself");
            else if (not) { char *t = at.up ? vu_path(c->it[at.up - 1].to, s) : vu_dup(s, strlen(s)); cpy_why(&c->cannot, t, not); free(t); }
            else {
                const int64_t no = cpy_add(c, vu_dup(rel, strlen(rel)), s, i); if (no < 0) rc = (int)no;
                else if (no) { if (nway == cway) way = (Way *)edit_xrealloc(way, (size_t)(cway *= 2) * sizeof *way); way[nway++] = (Way){rel, (uint32_t)no}; rel = NULL; }
            }
            free(rel); free(whole);
        }
        pcs_shut(&d); pc_names_free(&l); free(at.rel);
    }
    while (nway) free(way[--nway].rel);
    free(way); free(first); return rc;
}
/* what belongs to a Vcol file that was chosen by itself. What stands in Config.vcol is added after the copy (cpy_along) */
static int cpy_beside(Cpy *c, const char *name) {
    static const char *const end[] = {".hist", ".sig", ".kept"}; char *raw = cpy_join(c->from.base, name), *whole = pc_whole(c->from.root, raw), *l[16]; int n = 0, rc = VU_OK; V9Stat st; free(raw);
    if (!v9_stat(whole, &st) && V9_ISREG(st.st_mode)) {
        for (int k = 0; k < 3; k++) l[n++] = vu_join(whole, end[k]);
        if (vvr_ends(whole, ".vcol")) {
            if (c->to.kind != CPY_DRIVE) { l[n++] = qv_path(whole); for (int k = 0; k < DV_SORTS; k++) l[n++] = dv_side(whole, k); }
            if (vvr_is(whole)) { char *lku = vvr_lku_of(whole); l[n++] = mv_ver_sub(lku); l[n++] = lku; }
            l[n] = vu_join(whole, ".data"); n++;
        }
    }
    for (int k = 0; k < n; k++) {
        const char *s = v9_base(l[k]); PcDir d; PcEntry x; int is = 0; if (!rc && !pcs_dir(c->from.root, c->from.base, &d)) { is = !pcs_entry(&d, s, &x); pcs_shut(&d); }      /* really there, not only in Config.vcol */
        if (is && !cpy_in(&c->names, cpy_hash(c, s), 0)) rc = cpy_scan_drive(c, s);
        free(l[k]);
    }
    free(whole); return rc;
}
static CpyItem cpy_of_arc(const VacEntry *e, uint32_t up) { CpyItem i; memset(&i, 0, sizeof i); i.up = up; i.top = !up; i.readable = 1; i.kind = e->kind == VAC_FOLDER ? PC_FOLDER : e->kind == VAC_SYMLINK ? PC_LINK : PC_FILE; i.size = e->size; i.ns = e->mtime; i.letters = (int)(e->mode & 0777); return i; }
static CpyItem cpy_of_fs(const VfsEntry *e, uint32_t up) { CpyItem i; memset(&i, 0, sizeof i); i.up = up; i.top = !up; i.kind = e->kind == VFS_FOLDER ? PC_FOLDER : e->kind == VFS_LINK ? PC_LINK : PC_FILE; i.size = i.kind == PC_FILE ? e->size : 0; i.ns = e->mtime; i.attrs = e->attributes != 0; i.letters = e->mode == VFS_LINUX ? (int)(e->perm & 0777) : -1; i.many = i.kind == PC_FILE && e->names > 1; i.ino = i.many ? e->id : 0; i.readable = i.kind != PC_FILE || (e->right & VFS_EXPORT) != 0; return i; }
typedef struct { Cpy *c; char **p; uint64_t n, cap; } CpyNames;
static void cpy_names_add(CpyNames *l, const char *s, size_t n) { if (l->n == l->cap) l->p = (char **)edit_xrealloc(l->p, (size_t)(l->cap = l->cap ? 2 * l->cap : 64) * sizeof *l->p); l->p[l->n++] = vu_dup(s, n); }
static int cpy_see_arc(void *who, const VacEntry *e) { cpy_names_add((CpyNames *)who, e->path, strlen(e->path)); return 0; }
static int cpy_see_fs(void *who, const VfsEntry *e) { cpy_names_add((CpyNames *)who, e->name, e->name_len); return 0; }
static int cpy_scan_vcol(Cpy *c, const char *path, uint32_t up, uint32_t deep) {      /* path: as the archive or file system has it */
    char e[400]; CpyItem i; int rc = cpy_end(c); const int arc = c->from.kind == CPY_ARC, all = arc ? !*path : !strcmp(path, "/"); if (rc) return rc;
    if (deep > VAC_DEPTH_MOST) return vu_fail(CPY_ERR, VU_E_LIMIT, "too many folders in each other");
    uint32_t no = up; int folder = all;
    if (!all) {
        if (arc) { VacEntry x; if (!(rc = vac_stat(c->from.a, path, &x, e, sizeof e))) i = cpy_of_arc(&x, up); } else { VfsEntry x; if (!(rc = vfs_stat(c->from.v, path, &x, e, sizeof e))) { i = cpy_of_fs(&x, up); if (x.versions) c->lost |= CPY_L_VERSIONS; if (x.policy) c->lost |= CPY_L_ACL; } }
        if (rc) { if (!deep || (rc != VU_E_PERM && rc != VU_E_NOTFOUND)) return vu_fail(CPY_ERR, rc, "%s", e); char *t = up ? vu_path(c->it[up - 1].to, v9_base(path)) : vu_dup(v9_base(path), strlen(v9_base(path))); cpy_why(&c->cannot, t, "this user may not see it"); free(t); return VU_OK; }
        const char *s = strrchr(path, '/'); const int64_t got = cpy_add(c, vu_dup(path, strlen(path)), s ? s + 1 : path, i); if (got < 0) return (int)got;
        folder = got > 0; no = (uint32_t)got;
    }
    if (!folder) return VU_OK;
    CpyNames l = {c, NULL, 0, 0}; rc = arc ? vac_list(c->from.a, path, 1, cpy_see_arc, &l, e, sizeof e) : vfs_list(c->from.v, path, NULL, cpy_see_fs, &l, e, sizeof e);
    if (rc) { if (all || rc != VU_E_PERM) rc = vu_fail(CPY_ERR, rc, "%s", e); else { rc = VU_OK; cpy_why(&c->cannot, c->it[no - 1].to, "this user may not look into it"); } }
    for (uint64_t k = 0; k < l.n; k++) { if (!rc) { if (arc) { if (strcmp(l.p[k], path)) rc = cpy_scan_vcol(c, l.p[k], no, deep + 1); } else { char *p = all ? vu_join("/", l.p[k]) : vu_path(path, l.p[k]); rc = cpy_scan_vcol(c, p, no, deep + 1); free(p); } } free(l.p[k]); }
    free(l.p); return rc;
}

/* ================================================================ the bytes */

typedef struct Cpy1 { Cpy *c; CpyItem *i; int fd, sfd; Sha sha; int hash; uint64_t n; int e; char why[500]; WJBuf *mem; int quiet; } Cpy1;      /* one file. fd: where it goes, or mem. e: errno of writing */
static void cpy_along(Cpy *c, const CpyItem *i);
static int cpy_sink(void *who, const uint8_t *p, uint64_t n) {
    Cpy1 *o = (Cpy1 *)who; if (v9_told(o->c->w->stop)) return 1;
    if (o->hash) sha_update(&o->sha, p, n);
    if (o->mem) wjb_put(o->mem, p, n);
    for (uint64_t at = 0; o->fd >= 0 && at < n;) {
        const size_t m = (size_t)(n - at < 65536 || !o->i->holes ? n - at : 65536);
        if (o->i->holes && m == 65536 && !p[at] && !memcmp(p + at, p + at + 1, m - 1)) { if (lseek(o->fd, (off_t)m, SEEK_CUR) < 0) { o->e = errno; return 1; } at += m; continue; }      /* a hole stays one */
        const int64_t z = v9_write(o->fd, p + at, m); if (z <= 0) { if (z < 0 && errno == EINTR) continue; o->e = z ? errno : ENOSPC; return 1; } at += (uint64_t)z;
    }
    o->n += n; if (!o->quiet) cpy_tell(o->c, n); return 0;
}
/* the bytes of the source, in order. 0, or 1 with o->why; the last look says whether it stayed the same */
static int cpy_pull(Cpy1 *o) {
    Cpy *c = o->c; CpyItem *i = o->i; char e[400] = ""; int bad = 0;
    if (c->from.kind == CPY_DRIVE) {
        uint64_t size = 0, now = 0; int64_t ns = 0, then = 0; if (pcs_still(o->sfd, &size, &ns)) { cpy_says(errno, o->why, sizeof o->why); return 1; }
        for (uint64_t at = 0;;) { const int64_t z = v9_pread(o->sfd, c->buf, CPY_STEP, at); if (z < 0) { if (errno == EINTR) continue; cpy_says(errno, o->why, sizeof o->why); return 1; } if (!z) break; if (cpy_sink(o, c->buf, (uint64_t)z)) { bad = 1; break; } at += (uint64_t)z; }
        if (!bad && (pcs_still(o->sfd, &now, &then) || now != size || then != ns || o->n != size)) { snprintf(o->why, sizeof o->why, "it was changed while it was read: copy it again when nobody writes it"); return 1; }
        if (!bad) i->ns = ns;
    } else if (c->from.kind == CPY_ARC) { if (vac_show(c->from.a, i->src, 0, VAC_NONE, cpy_sink, o, e, sizeof e)) bad = 1; else if (o->n != i->size) { bad = 1; snprintf(e, sizeof e, "it has another size than the archive says"); } }
    else {
        for (uint64_t at = 0, got; at < i->size && !bad; at += got) { got = 0; if (vfs_read(c->from.v, i->src, at, c->buf, CPY_STEP, &got, e, sizeof e)) bad = 1; else if (!got) break; else bad = cpy_sink(o, c->buf, got); }
        VfsEntry x; if (!bad && o->n != i->size) { bad = 1; snprintf(e, sizeof e, "it was changed while it was read: copy it again when nobody writes it"); }
        if (!bad && i->size > CPY_STEP && (vfs_stat(c->from.v, i->src, &x, e, sizeof e) || x.size != o->n || x.mtime != i->ns)) { bad = 1; snprintf(e, sizeof e, "it was changed while it was read: copy it again when nobody writes it"); }
    }
    if (!bad) return 0;
    if (o->e) cpy_says(o->e, o->why, sizeof o->why); else if (v9_told(c->w->stop)) snprintf(o->why, sizeof o->why, "stopped"); else if (*e) snprintf(o->why, sizeof o->why, "%s", e);
    return 1;
}
typedef struct { char name[300]; uint8_t *p; size_t n; } CpyAttr;
typedef struct { CpyAttr *l; uint32_t n; size_t all; } CpyAttrs;
static void cpy_attr_add(void *who, const char *name, const uint8_t *p, size_t n) { CpyAttrs *a = (CpyAttrs *)who; if (a->n >= 256 || a->all + n > 65536) return; a->l = (CpyAttr *)edit_xrealloc(a->l, (a->n + 1) * sizeof *a->l); CpyAttr *x = &a->l[a->n++]; snprintf(x->name, sizeof x->name, "%s", name); x->p = (uint8_t *)vu_dup((const char *)p, n); x->n = n; a->all += n; }
static int cpy_attr_fs(void *who, const char *name, const uint8_t *p, uint64_t n) { if (!strncmp(name, "user.", 5) && strlen(name) < 300) cpy_attr_add(who, name, p, (size_t)n); return 0; }
static void cpy_attrs_free(CpyAttrs *a) { for (uint32_t k = 0; k < a->n; k++) free(a->l[k].p); free(a->l); }
static int cpy_mark(const char *name) { return !strcmp(name, "user.Zone.Identifier") || !strcmp(name, "user.com.apple.quarantine") || !strcmp(name, "user.xdg.origin.url"); }
static int cpy_take(Cpy *c, CpyItem *i, int *fd, PcDir *d, const char **name, char **up) {      /* the file of a drive, open for reading; with its folder. errno */
    PcEntry was; int64_t ns; memset(&was, 0, sizeof was); was.ino = i->ino; was.dev = i->dev; *fd = -1; pc_cut(i->src, up, name);
    if (pcs_dir(c->from.root, *up, d)) return -1;
    *fd = pcs_take(d, *name, &was, &ns); if (*fd < 0) { const int e = errno; pcs_shut(d); errno = e; return -1; } return 0;
}

/* ---- onto a drive */
static int cpy_same(Cpy *c, int fd, uint64_t n, const uint8_t want[32], char *why, size_t room) {      /* 0: what is on the disk now is what was read */
    Sha s; uint8_t got[32]; uint64_t at = 0; int e = 0; sha_init_big(&s); pcs_unread(fd);
    for (;;) { const int64_t z = v9_pread(fd, c->buf, CPY_STEP, at); if (z < 0 && errno == EINTR) continue; if (z < 0) { e = errno; break; } if (!z || v9_told(c->w->stop)) break; sha_update(&s, c->buf, (uint64_t)z); at += (uint64_t)z; cpy_tell(c, (uint64_t)z); }
    sha_final(&s, got); if (v9_told(c->w->stop)) snprintf(why, room, "stopped"); else if (e) cpy_says(e, why, room); else if (at != n || memcmp(got, want, 32)) snprintf(why, room, "the copy is not the same as the file: this drive does not keep what is written to it"); else return 0;
    return 1;
}
/* those that were written: onto the disk, compared, and under their names. give_up: none of them */
static void cpy_late(Cpy *c, int give_up) {
    for (uint32_t k = 0; k < c->nlate && !give_up; k++) pcs_hurry(c->late[k].fd);
    for (uint32_t k = 0; k < c->nlate; k++) {
        CpyLate *l = &c->late[k]; CpyItem *i = l->i; char *up, why[300] = ""; const char *name; int bad = give_up; pc_cut(i->to, &up, &name); const uint64_t begun = c->at;
        if (!bad && sys_flush(l->fd)) { bad = 1; cpy_says(errno, why, sizeof why); }
        if (!bad && c->w->compare) bad = cpy_same(c, l->fd, l->n, l->sha, why, sizeof why);
        if (v9_close_fd(l->fd) && !bad) { bad = 1; cpy_says(errno, why, sizeof why); }
        if (cpy_dir(c, up)) { if (!bad) cpy_says(errno, why, sizeof why); bad = 1; } else {
            if (!bad && pcs_name(&c->dir, l->part, name, i->there == 1)) { bad = 1; cpy_says(errno, why, sizeof why); }
            if (bad) (void)pcs_gone(&c->dir, l->part);
        }
        if (bad) { if (!give_up) cpy_note(c, i, *why ? why : "it did not work"); } else { i->act = CPY_DONE; c->done_files++; c->done_bytes += i->size > l->n ? i->size : l->n; c->compared += c->w->compare != 0; cpy_along(c, i); }
        if (c->w->compare && !give_up && c->at < begun + i->size) cpy_tell(c, begun + i->size - c->at);
        free(up);
    }
    c->nlate = 0; c->late_bytes = 0;
}
static void cpy_file_drive(Cpy *c, CpyItem *i) {
    char *up, *sup = NULL, part[32]; const char *name, *sname = NULL; PcDir sd; uint8_t r[8], sha[32] = {0}; Cpy1 o; memset(&o, 0, sizeof o); o.c = c; o.i = i; o.fd = o.sfd = -1; CpyAttrs at = {NULL, 0, 0}; char e[300];
    pc_cut(i->to, &up, &name); const uint64_t begun = c->at, mine = i->size; int bad = 0;
    if (cpy_dir(c, up) || v9_random_bytes(r, 8)) { cpy_noted(c, i, errno); free(up); return; }
    if (c->from.kind == CPY_DRIVE && cpy_take(c, i, &o.sfd, &sd, &sname, &sup)) { cpy_noted(c, i, errno); free(sup); free(up); return; }
    if (c->from.kind == CPY_DRIVE) pcs_attrs(&sd, sname, o.sfd, cpy_attr_add, &at); else if (i->attrs) (void)vfs_attr_list(c->from.v, i->src, cpy_attr_fs, &at, e, sizeof e);
    memcpy(part, CPY_PART, sizeof CPY_PART); for (int k = 0; k < 8; k++) sprintf(part + sizeof CPY_PART - 1 + 2 * k, "%02x", r[k]);
    { char *rel = *up ? vu_path(up, part) : vu_dup(part, strlen(part)), *in = cpy_join(c->to.base, rel), *w = pc_whole(c->to.root, in); vos_made(w); free(rel); free(in); free(w); }
    if ((o.fd = pcs_new(&c->dir, part)) < 0) { bad = 1; cpy_noted(c, i, errno); }
    if (!bad) {
        int cloned = o.sfd >= 0 && !pcs_clone(o.sfd, o.fd), fd = o.fd; o.hash = c->w->compare; if (o.hash) sha_init_big(&o.sha);
        if (cloned) o.fd = -1;                                        /* the bytes are there: it is only read, to compare */
        bad = cloned && !o.hash ? 0 : cpy_pull(&o); o.fd = fd; if (o.hash) sha_final(&o.sha, sha);
        if (!bad && i->holes && !cloned && v9_ftruncate(fd, o.n)) { bad = 1; cpy_says(errno, o.why, sizeof o.why); }
        for (uint32_t k = 0; k < at.n && !bad; k++) if (pcs_attr_put(&c->dir, part, fd, at.l[k].name, at.l[k].p, at.l[k].n)) { if (cpy_mark(at.l[k].name) && PC_WIN) { bad = 1; snprintf(o.why, sizeof o.why, "the mark that it came from the internet cannot be kept on this drive"); } else c->lost |= CPY_L_ATTRS; }
        if (!bad) pcs_seal(fd, i->ns, i->letters, 0);
        if (bad) { v9_close_fd(fd); (void)pcs_gone(&c->dir, part); cpy_note(c, i, *o.why ? o.why : "it did not work"); }
        else { CpyLate *l = &c->late[c->nlate++]; l->i = i; l->fd = fd; l->n = o.n; memcpy(l->part, part, sizeof l->part); memcpy(l->sha, sha, 32); c->late_bytes += i->size; }
    }
    if (bad && c->w->compare) cpy_tell(c, i->size);
    if (c->at < begun + mine) cpy_tell(c, begun + mine - c->at);
    if (c->from.kind == CPY_DRIVE) { v9_close_fd(o.sfd); pcs_shut(&sd); free(sup); }
    cpy_attrs_free(&at); free(up); if (c->nlate == CPY_LATE || c->late_bytes >= CPY_LATE_MOST) cpy_late(c, 0);
}
static int cpy_leads_out(const char *rel, const char *t) {            /* a link out of what is copied, told by its words alone */
    int deep = 0; for (const char *p = rel; *p; p++) deep += *p == '/'; if (*t == '/' || *t == '\\' || (isalpha((unsigned char)*t) && t[1] == ':')) return 1;
    for (const char *p = t; *p;) { const size_t n = strcspn(p, "/\\"); if (n == 2 && p[0] == '.' && p[1] == '.') { if (--deep < 0) return 1; } else if (n && !(n == 1 && *p == '.')) deep++; p += n + (p[n] != 0); } return 0;
}
static char *cpy_target(Cpy *c, const CpyItem *i) {                   /* where a link leads. free(), or NULL */
    char e[300]; if (c->from.kind == CPY_ARC) { VacEntry x; return vac_stat(c->from.a, i->src, &x, e, sizeof e) || !x.target ? NULL : vu_dup(x.target, strlen(x.target)); }
    if (c->from.kind == CPY_FS) { VfsEntry x; return vfs_stat(c->from.v, i->src, &x, e, sizeof e) || !x.target_len ? NULL : vu_dup((const char *)x.target, x.target_len); }
    char *up; const char *name; PcDir d; pc_cut(i->src, &up, &name); char *t = NULL; if (!pcs_dir(c->from.root, up, &d)) { t = pcs_link(&d, name); pcs_shut(&d); } free(up);
    for (char *s = PC_WIN && c->to.kind != CPY_DRIVE ? t : NULL; s && *s; s++) if (*s == '\\') *s = '/';      /* in Vcol the parts are separated in one way only */
    return t;
}
static void cpy_link(Cpy *c, CpyItem *i) {
    char *t = cpy_target(c, i), *up, e[300]; const char *name; if (!t) { cpy_note(c, i, "where this link leads cannot be read"); return; }
    if (c->to.kind == CPY_FS) { char *p = cpy_join(c->to.base, i->to); VfsItem x; memset(&x, 0, sizeof x); x.kind = VFS_LINK; x.path = p; x.p = (const uint8_t *)t; x.n = strlen(t); x.letters = -1; x.mtime = i->ns; if (vfs_many(c->to.v, &x, 1, NULL, e, sizeof e)) cpy_note(c, i, e); else i->act = CPY_DONE; free(p); free(t); return; }
    if (c->from.kind != CPY_DRIVE && cpy_leads_out(i->to, t)) { cpy_note(c, i, "this link leads out of the folder: left out"); free(t); return; }
    pc_cut(i->to, &up, &name); int folder = 0; if (PC_WIN) { char *s = vu_path(*up ? up : ".", t); uint64_t k = 0; for (; k < c->n && strcmp(c->it[k].to, *up ? s : t); k++) {} folder = k < c->n && c->it[k].kind == PC_FOLDER; free(s); }      /* Windows tells links to folders apart */
    if (cpy_dir(c, up)) cpy_noted(c, i, errno); else if (pcs_link_new(&c->dir, name, t, folder)) { if (errno == EEXIST) cpy_noted(c, i, errno); else cpy_note(c, i, PC_WIN ? "Windows lets this account make no links: it is left out" : sys_strerror(errno)); } else i->act = CPY_DONE;
    free(up); free(t);
}

/* ---- into a file system */
typedef struct { VfsItem *v; CpyItem **i; uint8_t (*sha)[32]; WJBuf *mem; CpyAttrs *at; uint32_t n; uint64_t bytes; } CpyLot;
static int cpy_same_fs(Cpy *c, const char *path, uint64_t n, const uint8_t want[32], char *why, size_t room) {
    Sha s; uint8_t got[32]; uint64_t at = 0, z = 0; int bad = 0; sha_init_big(&s); for (; at < n && !bad; at += z) { z = 0; if (vfs_read(c->to.v, path, at, c->buf, CPY_STEP, &z, why, room)) bad = 1; else if (!z) break; else { sha_update(&s, c->buf, z); cpy_tell(c, z); } if (v9_told(c->w->stop)) { bad = 1; snprintf(why, room, "stopped"); } }
    sha_final(&s, got); if (!bad && (at != n || memcmp(got, want, 32))) { bad = 1; snprintf(why, room, "the copy is not the same as the file"); } return bad;
}
static void cpy_fs_end(Cpy *c, CpyItem *i, const char *path, uint64_t n, const uint8_t sha[32], const CpyAttrs *at) {      /* it is in */
    char e[400]; for (uint32_t k = 0; k < at->n; k++) if (vfs_attr_set(c->to.v, path, at->l[k].name, at->l[k].p, at->l[k].n, e, sizeof e)) c->lost |= CPY_L_ATTRS;
    if (c->w->compare && i->kind == PC_FILE) { if (cpy_same_fs(c, path, n, sha, e, sizeof e)) { cpy_note(c, i, e); return; } c->compared++; }
    i->act = CPY_DONE; if (i->kind == PC_FILE) { c->done_files++; c->done_bytes += n; }
}
static void cpy_lot(Cpy *c, CpyLot *l) {
    char e[400]; for (uint32_t at = 0; at < l->n;) {
        uint32_t done = 0; const int rc = vfs_many(c->to.v, l->v + at, l->n - at, &done, e, sizeof e);
        for (uint32_t k = at; k < at + done; k++) cpy_fs_end(c, l->i[k], l->v[k].path, l->v[k].n, l->sha[k], &l->at[k]);
        at += done; if (rc) { if (at >= l->n) break; cpy_note(c, l->i[at++], e); }
    }
    for (uint32_t k = 0; k < l->n; k++) { free((char *)(uintptr_t)l->v[k].path); free(l->mem[k].p); cpy_attrs_free(&l->at[k]); }
    l->n = 0; l->bytes = 0;
}
static void cpy_file_fs(Cpy *c, CpyItem *i, CpyLot *l) {
    char *sup; const char *sname; PcDir sd; Cpy1 o; memset(&o, 0, sizeof o); o.c = c; o.i = i; o.fd = o.sfd = -1; CpyAttrs at = {NULL, 0, 0}; if (cpy_take(c, i, &o.sfd, &sd, &sname, &sup)) { cpy_noted(c, i, errno); free(sup); return; }
    pcs_attrs(&sd, sname, o.sfd, cpy_attr_add, &at); uint8_t sha[32]; char *path = cpy_join(c->to.base, i->to), e[400]; WJBuf mem = {NULL, 0, 0}; const uint64_t begun = c->at, mine = i->size * (c->w->compare ? 2 : 1); int kept = 0;
    o.hash = c->w->compare; if (o.hash) sha_init_big(&o.sha);
    if (i->size <= CPY_WHOLE) {
        o.mem = &mem; const int bad = cpy_pull(&o); if (o.hash) sha_final(&o.sha, sha);
        if (bad) { cpy_note(c, i, *o.why ? o.why : "it did not work"); free(mem.p); }
        else {
            if (l->n && l->bytes + mem.n > CPY_LOT) cpy_lot(c, l);
            VfsItem *v = &l->v[l->n]; memset(v, 0, sizeof *v); v->kind = VFS_FILE; v->path = path; v->p = mem.p; v->n = mem.n; v->letters = i->there ? -1 : i->letters; v->mtime = i->ns; l->i[l->n] = i; memcpy(l->sha[l->n], sha, 32); l->mem[l->n] = mem; l->at[l->n] = at; l->n++; l->bytes += mem.n; kept = 1;
            if (l->n == VFS_MANY || l->bytes >= CPY_LOT) cpy_lot(c, l);
        }
    } else {                                                          /* in pieces, under another name */
        cpy_lot(c, l); VfsEntry was; int bad = 0, keep = i->there && !vfs_stat(c->to.v, path, &was, e, sizeof e) && (was.names > 1 || was.versions || was.attributes || c->to.v->st.s[FSS_KEEP]); uint8_t r[8]; uint64_t no, size = 0, now = 0; int64_t ns = 0, then = 0; char *tmp = NULL;
        if (v9_random_bytes(r, 8)) { bad = 1; snprintf(e, sizeof e, "no random numbers"); }
        if (!bad && keep && was.size) { const int rc = vfs_version_save(c->to.v, path, &no, e, sizeof e); bad = rc && rc != VU_E_PERM; }
        if (!bad && !keep) { char t[40]; snprintf(t, sizeof t, ".vcol-part-%llu", VU_U(vcf_g(r))); const char *s = strrchr(path, '/'); char *u = vu_dup(path, (size_t)(s - path) + 1); tmp = vu_join(u, t); free(u); }
        const char *as = tmp ? tmp : path; if (!bad && pcs_still(o.sfd, &size, &ns)) { bad = 1; cpy_says(errno, e, sizeof e); } int begins = 0;
        for (uint64_t k = 0; !bad && k < size;) {
            const int64_t z = v9_pread(o.sfd, c->buf, CPY_STEP, k); if (z < 0 && errno == EINTR) continue;
            if (z <= 0) { bad = 1; if (z) cpy_says(errno, e, sizeof e); else snprintf(e, sizeof e, "it was changed while it was read: copy it again when nobody writes it"); break; }
            if (o.hash) sha_update(&o.sha, c->buf, (uint64_t)z);
            if (k ? vfs_write(c->to.v, as, k, c->buf, (uint64_t)z, e, sizeof e) : vfs_put(c->to.v, as, c->buf, (uint64_t)z, e, sizeof e)) bad = 1; else begins = 1;
            k += (uint64_t)z; cpy_tell(c, (uint64_t)z); if (!bad && v9_told(c->w->stop)) { bad = 1; snprintf(e, sizeof e, "stopped"); }
        }
        if (o.hash) sha_final(&o.sha, sha);
        if (!bad && (pcs_still(o.sfd, &now, &then) || now != size || then != ns)) { bad = 1; snprintf(e, sizeof e, "it was changed while it was read: copy it again when nobody writes it"); }
        if (!bad && tmp && c->to.v->st.s[FSS_KEEP]) (void)vfs_version_drop(c->to.v, tmp, 0, e, sizeof e);      /* of the pieces */
        if (!bad) { VfsItem x; memset(&x, 0, sizeof x); x.path = as; x.letters = i->letters; if (i->letters >= 0 && !i->there) (void)vfs_many(c->to.v, &x, 1, NULL, e, sizeof e); (void)vfs_time(c->to.v, as, ns, e, sizeof e); }
        if (!bad && tmp && vfs_move(c->to.v, tmp, path, i->there == 1, e, sizeof e)) bad = 1;
        if (bad && tmp && begins) { char x[300]; (void)vfs_remove(c->to.v, tmp, x, sizeof x); }
        if (bad) cpy_note(c, i, e); else cpy_fs_end(c, i, path, size, sha, &at);
        free(tmp);
    }
    if (!kept) { free(path); cpy_attrs_free(&at); if (c->at < begun + mine) cpy_tell(c, begun + mine - c->at); }
    v9_close_fd(o.sfd); pcs_shut(&sd); free(sup);
}

/* ---- into an archive */
typedef struct { Cpy *c; uint64_t at, mine; } CpyGo;
static int cpy_go_arc(void *who, uint64_t done, uint64_t all) { CpyGo *g = (CpyGo *)who; const uint64_t n = all ? (uint64_t)((double)g->mine * ((double)(done < all ? done : all) / (double)all)) : 0; if (g->at + n > g->c->at) cpy_tell(g->c, g->at + n - g->c->at); return v9_told(g->c->w->stop); }
static void cpy_same_arc(Cpy *c, CpyItem *i, const char *path) {
    char e[400], *sup; const char *sname; PcDir sd; uint8_t a[32], b[32]; Cpy1 o; memset(&o, 0, sizeof o); o.c = c; o.i = i; o.fd = o.sfd = -1; o.hash = 1; sha_init_big(&o.sha);
    const int bad = vac_show(c->to.a, path, 0, VAC_NONE, cpy_sink, &o, e, sizeof e); sha_final(&o.sha, a); if (bad) { cpy_note(c, i, v9_told(c->w->stop) ? "stopped" : e); return; }
    if (cpy_take(c, i, &o.sfd, &sd, &sname, &sup)) { cpy_noted(c, i, errno); free(sup); return; }
    o.n = 0; o.quiet = 1; sha_init_big(&o.sha); const int no = cpy_pull(&o); sha_final(&o.sha, b); v9_close_fd(o.sfd); pcs_shut(&sd); free(sup);
    if (no) { if (!v9_told(c->w->stop)) cpy_note(c, i, o.why); } else if (memcmp(a, b, 32)) cpy_note(c, i, "the copy is not the same as the file: it was changed meanwhile, or this drive does not give the same bytes twice"); else c->compared++;
}
static int cpy_arc(Cpy *c) {
    int rc = VU_OK; VacPut *p = (VacPut *)edit_xmalloc(5000 * sizeof *p); uint64_t *of = (uint64_t *)edit_xmalloc(5000 * sizeof *of);
    for (uint64_t k = 0; k < c->n && !rc;) {
        uint32_t n = 0; uint64_t bytes = 0; for (; k < c->n && n < 5000; k++) {
            CpyItem *i = &c->it[k]; if (i->act != CPY_DO || (i->kind == PC_FOLDER && i->there)) { if (i->act == CPY_DO) i->act = CPY_DONE; continue; }
            if (n && bytes + i->size > CPY_LOT_ARC) break;
            VacPut *x = &p[n]; memset(x, 0, sizeof *x); x->path = cpy_join(c->to.base, i->to); of[n++] = k; bytes += i->size; if (i->kind == PC_FOLDER) { x->kind = VAC_FOLDER; x->mode = i->letters >= 0 ? (uint32_t)i->letters | 0700 : 0; x->mtime = i->ns; } else x->from = pc_whole(c->from.root, i->src);
        }
        if (!n) break;
        VacPack o; VacReport r; CpyGo g = {c, c->at, bytes}; memset(&o, 0, sizeof o); memset(&r, 0, sizeof r); o.go = cpy_go_arc; o.who = &g; o.flags = VAC_STEPS; char e[600] = ""; const int no = vac_put(c->to.a, p, n, &o, &r, e, sizeof e);
        if (no && !(rc = cpy_end(c))) { if (n > 1) { for (uint32_t z = 0; z < n; z++) { VacReport r1; memset(&r1, 0, sizeof r1); CpyItem *i = &c->it[of[z]]; if (vac_put(c->to.a, &p[z], 1, &o, &r1, e, sizeof e)) cpy_note(c, i, e); else if (r1.n) cpy_note(c, i, r1.note[0].text); vac_report_free(&r1); if ((rc = cpy_end(c))) break; } } else cpy_note(c, &c->it[of[0]], e); }      /* one of them spoils it for all: each by itself */
        for (uint64_t z = 0; z < r.n && !no; z++) for (uint32_t m = 0; m < n; m++) if (!strcmp(r.note[z].path, p[m].path) || (p[m].from && !strcmp(r.note[z].path, p[m].from))) { if (c->it[of[m]].act == CPY_DO) cpy_note(c, &c->it[of[m]], r.note[z].text); break; }
        if (!rc) for (uint32_t m = 0; m < n; m++) {
            CpyItem *i = &c->it[of[m]]; if (i->act != CPY_DO) continue;
            if (i->kind == PC_FILE && c->w->compare && !(rc = cpy_end(c))) cpy_same_arc(c, i, p[m].path);
            if (rc) break;
            if (i->act == CPY_DO) { i->act = CPY_DONE; if (i->kind == PC_FILE) { c->done_files++; c->done_bytes += i->size; } }
        }
        if (c->at < g.at + bytes * (c->w->compare ? 2 : 1)) cpy_tell(c, g.at + bytes * (c->w->compare ? 2 : 1) - c->at);
        vac_report_free(&r); for (uint32_t m = 0; m < n; m++) { free((char *)(uintptr_t)p[m].path); free((char *)(uintptr_t)p[m].from); }
    }
    free(p); free(of); return rc;
}

/* ---- a file with several names: the second one becomes a name of the first copy. 1: done */
static uint64_t cpy_twin_at(const Cpy *c, const CpyItem *i) { uint64_t at = (i->ino * 0x9E3779B97F4A7C15ull ^ i->dev) >> 20 & (c->ctwin - 1); while (c->twin[at].at && (c->twin[at].ino != i->ino || c->twin[at].dev != i->dev)) at = (at + 1) & (c->ctwin - 1); return at; }
static int cpy_twin(Cpy *c, CpyItem *i, CpyLot *l) {
    if (!i->many || i->there || !c->ctwin) return 0;
    const uint64_t at = cpy_twin_at(c, i); if (!c->twin[at].at) return 0;
    const CpyItem *o = &c->it[c->twin[at].at - 1]; if (c->to.kind == CPY_FS) cpy_lot(c, l); else cpy_late(c, 0);
    if (o->act != CPY_DONE || o->size != i->size || o->ns / 1000000 != i->ns / 1000000) return 0;
    int ok; char e[300]; if (c->to.kind == CPY_FS) { char *a = cpy_join(c->to.base, o->to), *b = cpy_join(c->to.base, i->to); ok = !vfs_name(c->to.v, a, b, e, sizeof e); free(a); free(b); }
    else { char *up, *ou; const char *name, *on; PcDir d; pc_cut(i->to, &up, &name); pc_cut(o->to, &ou, &on); char *w = *ou ? cpy_join(c->to.base, ou) : vu_dup(c->to.base, strlen(c->to.base)); ok = !cpy_dir(c, up) && !pcs_dir(c->to.root, w, &d); if (ok) { ok = !pcs_twin(&d, on, &c->dir, name); pcs_shut(&d); } free(up); free(ou); free(w); }
    if (!ok) { c->lost |= CPY_L_NAMES; return 0; }
    i->act = CPY_DONE; c->done_files++; cpy_tell(c, i->size * (c->w->compare ? 2 : 1)); return 1;
}
static void cpy_twin_add(Cpy *c, uint64_t k) {
    if (2 * (c->ntwin + 1) > c->ctwin) { const uint64_t n = c->ctwin; __typeof__(c->twin) o = c->twin; c->ctwin = n ? 2 * n : 256; c->ntwin = 0; c->twin = (__typeof__(c->twin))edit_xcalloc((size_t)c->ctwin * sizeof *c->twin); for (uint64_t z = 0; z < n; z++) if (o[z].at) cpy_twin_add(c, o[z].at - 1); free(o); }
    const uint64_t at = cpy_twin_at(c, &c->it[k]); if (c->twin[at].at) return; c->twin[at].dev = c->it[k].dev; c->twin[at].ino = c->it[k].ino; c->twin[at].at = k + 1; c->ntwin++;
}

/* ================================================================ all of it */

/* a data file that somebody writes has changes beside itself (.wal): a state of it that is whole. 1: it was done here, with what belongs to it */
static int cpy_base(Cpy *c, CpyItem *i) {
    if (c->from.kind != CPY_DRIVE || !vvr_ends(i->src, ".vcol")) return 0;
    char *from = pc_whole(c->from.root, i->src), *wal = vu_join(from, ".wal"), e[600] = ""; V9Stat st; const int live = !v9_stat(wal, &st) && st.st_size > 0; int did = 0; free(wal);
    if (live) {
        did = 1; char *in = cpy_join(c->to.base, i->to), *to = c->to.kind == CPY_DRIVE ? pc_whole(c->to.root, in) : NULL; free(in);
        if (!to || i->there) cpy_note(c, i, "a program has it open and has changes that are not in the file yet: close it there first");
        else if (vdb_backup_go(from, to, i->top, e, sizeof e)) cpy_note(c, i, e); else { i->act = CPY_DONE; i->whole = 1; c->done_files++; c->done_bytes += i->size; }
        cpy_tell(c, i->size * (c->w->compare ? 2 : 1)); free(to);
    }
    free(from); return did;
}
static void cpy_along(Cpy *c, const CpyItem *i) {                         /* programs, rights and pages of a file that was chosen by itself, also when they stand in Config.vcol */
    if (c->from.kind != CPY_DRIVE || c->to.kind != CPY_DRIVE || !i->top || i->whole || i->kind != PC_FILE || i->act != CPY_DONE || !vvr_ends(i->src, ".vcol") || i->there) return;
    char *in = cpy_join(c->to.base, i->to), *to = pc_whole(c->to.root, in), *from = pc_whole(c->from.root, i->src), e[600] = ""; if (qv_copy(from, to, 1, e, sizeof e) || dv_copy(from, to, 1, e, sizeof e)) cpy_why(&c->notes, i->to, e);
    if (!strcmp(v9_base(i->src), v9_base(i->to)) && vvr_is(from)) {      /* the list of its versions, where it is no file of its own */
        char *a = vvr_lku_of(from), *b = vvr_lku_of(to); V9Stat st; PcEntry x; PcDir d; char *up; const char *name; pc_cut(i->src, &up, &name); const int own = !pcs_dir(c->from.root, up, &d) && !pcs_entry(&d, v9_base(a), &x); uint64_t n = 0; uint8_t *p; VuStage g;
        if (!own && v9_stat(b, &st) && (p = vd_slurp(a, 1ull << 32, &n, e, sizeof e))) {
            if (!vu_stage_open(b, &g, e, sizeof e)) { const int fd = v9_open(g.tmp, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0644); const int no = fd < 0 || wall(fd, p, n, 0); if (fd >= 0) v9_close_fd(fd); if (no) vu_stage_abort(&g); if (no || vu_commit(&g, VU_CREATE, NULL, 1, e, sizeof e)) cpy_why(&c->notes, i->to, "the list of its versions could not be written"); }
            free(p);
        }
        free(a); free(b); free(up);
    }
    if (strcmp(v9_base(i->src), v9_base(i->to)) && vvr_is(from)) cpy_why(&c->notes, i->to, "its versions go with the old name only: they are not with this copy");
    free(in); free(to); free(from);
}
static int cpy_write(Cpy *c) {
    int rc = VU_OK; CpyLot l; memset(&l, 0, sizeof l); c->buf = (uint8_t *)edit_xmalloc(CPY_STEP); c->work = (c->bytes * (c->w->compare ? 2 : 1)) + 1; c->at = 0;
    if (c->room_known && c->bytes > c->room) return vu_fail(CPY_ERR, VU_E_FULL, "there is not enough room: %llu MB are needed, %llu MB are free", VU_U(c->bytes >> 20), VU_U(c->room >> 20));
    if (c->to.kind == CPY_ARC) { for (uint64_t k = 0; k < c->n; k++) if (c->it[k].act == CPY_DO && c->it[k].kind == PC_FILE) (void)cpy_base(c, &c->it[k]); rc = cpy_arc(c); }
    else {
        if (c->to.kind == CPY_FS) { l.v = (VfsItem *)edit_xcalloc(VFS_MANY * sizeof *l.v); l.i = (CpyItem **)edit_xcalloc(VFS_MANY * sizeof *l.i); l.sha = (uint8_t (*)[32])edit_xcalloc(VFS_MANY * sizeof *l.sha); l.mem = (WJBuf *)edit_xcalloc(VFS_MANY * sizeof *l.mem); l.at = (CpyAttrs *)edit_xcalloc(VFS_MANY * sizeof *l.at); }
        for (uint64_t k = 0; k < c->n && !rc; k++) {
            CpyItem *i = &c->it[k]; if ((rc = cpy_end(c))) break;
            if (i->act != CPY_DO) continue;
            if (i->up && c->it[i->up - 1].act == CPY_NO) { i->act = CPY_NO; if (i->kind == PC_FILE) cpy_tell(c, i->size * (c->w->compare ? 2 : 1)); continue; }      /* its folder was named */
            if (i->kind == PC_FOLDER) {
                if (i->there) { i->act = CPY_DONE; continue; }
                if (c->to.kind == CPY_DRIVE) { char *up; const char *name; pc_cut(i->to, &up, &name); if (cpy_dir(c, up) || pcs_folder(&c->dir, name)) cpy_noted(c, i, errno); else i->act = CPY_DONE; free(up); }
                else { if (l.n == VFS_MANY) cpy_lot(c, &l); VfsItem *v = &l.v[l.n]; memset(v, 0, sizeof *v); v->kind = VFS_FOLDER; v->path = cpy_join(c->to.base, i->to); v->letters = i->letters >= 0 ? i->letters | 0700 : -1; l.i[l.n] = i; memset(&l.mem[l.n], 0, sizeof *l.mem); memset(&l.at[l.n], 0, sizeof *l.at); if (++l.n == VFS_MANY) cpy_lot(c, &l); }
            } else if (i->kind == PC_LINK) { if (c->to.kind == CPY_FS) cpy_lot(c, &l); cpy_link(c, i); }
            else if (cpy_twin(c, i, &l) || cpy_base(c, i)) {}
            else if (c->to.kind == CPY_DRIVE) cpy_file_drive(c, i); else cpy_file_fs(c, i, &l);
            if (i->many && i->act != CPY_NO && !i->there) cpy_twin_add(c, k);
        }
        if (c->to.kind == CPY_FS && !rc) cpy_lot(c, &l);
        cpy_late(c, rc != 0);
        for (uint32_t k = 0; k < l.n; k++) { free((char *)(uintptr_t)l.v[k].path); free(l.mem[k].p); cpy_attrs_free(&l.at[k]); }      /* stopped: these never went in */
        l.n = 0;
        for (uint64_t k = c->n; k-- > 0;) {                           /* the folders get their time when nothing more comes into them, the inner ones first */
            CpyItem *i = &c->it[k]; if (i->kind != PC_FOLDER || i->act != CPY_DONE || i->there) continue;
            if (c->to.kind == CPY_DRIVE) { char *up; const char *name; pc_cut(i->to, &up, &name); if (!cpy_dir(c, up)) pcs_folder_seal(&c->dir, name, i->ns, i->letters); free(up); }
            else { VfsItem *v = &l.v[l.n++]; memset(v, 0, sizeof *v); v->kind = VFS_FOLDER; v->path = cpy_join(c->to.base, i->to); v->letters = -1; v->mtime = i->ns; }
            if (l.n == VFS_MANY) { char e[300]; (void)vfs_many(c->to.v, l.v, l.n, NULL, e, sizeof e); while (l.n) free((char *)(uintptr_t)l.v[--l.n].path); }
        }
        if (l.n) { char e[300]; (void)vfs_many(c->to.v, l.v, l.n, NULL, e, sizeof e); while (l.n) free((char *)(uintptr_t)l.v[--l.n].path); }
        free(l.v); free(l.i); free(l.sha); free(l.mem); free(l.at);
    }
    return rc;
}
static void cpy_list(WJBuf *out, const char *key, const char *a, const char *b, const CpyWhys *l) {
    vu_f(out, ",\"%s\":[", key); const uint64_t n = l->n < CPY_TELL ? l->n : CPY_TELL;
    for (uint64_t k = 0; k < n; k++) { if (k) vu_s(out, ","); if (b) { vu_f(out, "{\"%s\":", a); vu_q(out, l->l[k].name); vu_f(out, ",\"%s\":", b); vu_q(out, l->l[k].why ? l->l[k].why : ""); vu_s(out, "}"); } else vu_q(out, l->l[k].name); }
    vu_s(out, "]"); if (l->n > n) vu_f(out, ",\"%s_more\":%llu", key, VU_U(l->n - n));
}
/* names: below from.base, as the pages say them (a drive), or whole paths (an archive, a file system). Takes nothing; the sides stay those of the caller */
static int cpy_go(const CpyWant *w, const CpySide *from, const CpySide *to, char *const *names, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    Cpy c; memset(&c, 0, sizeof c); c.w = w; c.from = *from; c.to = *to; c.err = err; c.errlen = errlen; int rc = VU_OK; PcFacts f; memset(&f, 0, sizeof f); *err = 0;
    if (from->kind != CPY_DRIVE && to->kind != CPY_DRIVE) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "one of the two sides has to be a drive");
    char *dir = NULL; if (to->kind == CPY_DRIVE) dir = pc_whole(to->root, to->base); else { dir = vu_dir_of(to->file); c.to_real = pcs_real(to->file); }
    if (!pcs_ask(dir, "disk", &f)) { c.room = f.free; c.room_known = f.size > 0; snprintf(c.system, sizeof c.system, "%s", f.system); }
    if (to->kind == CPY_DRIVE) {
        static const char *const win[] = {"NTFS", "ntfs", "ntfs3", "vfat", "msdos", "exfat", "exFAT", "FAT32", "FAT", "9p", "drvfs", "cifs", "smb3"}; PcDir d; PcEntry x; c.win = PC_WIN; for (size_t k = 0; k < sizeof win / sizeof *win; k++) c.win |= !strcmp(c.system, win[k]);
        c.fat = !strcmp(c.system, "FAT32") || !strcmp(c.system, "vfat") || !strcmp(c.system, "msdos") || !strcmp(c.system, "FAT"); c.icase = c.win || PC_MAC_NAMES; if (c.win && !PC_WIN) c.lost |= CPY_L_RIGHTS;
        if (pcs_dir(to->root, to->base, &d) || pcs_entry(&d, ".", &x)) rc = pc_no(errno, "the folder it goes into", err, errlen); else { pcs_shut(&d); c.to_dev = x.dev; c.to_ino = x.ino; }
        if (!rc && pc_ours(dir)) rc = vu_fail(err, errlen, VU_E_PERM, "this is a folder of Vcol itself, with settings or keys: nothing is changed in it from here");
    } else if (to->base && *to->base && strcmp(to->base, "/")) {       /* the folder inside is made when it is not there */
        char e[300]; if (to->kind == CPY_ARC) { VacEntry x; rc = vac_path_ok(to->base, err, errlen); if (!rc && !vac_stat(to->a, to->base, &x, e, sizeof e) && x.kind != VAC_FOLDER) rc = vu_fail(err, errlen, VU_E_ARG, "%s is no folder", to->base); }
        else {
            VfsEntry x; const int no = vfs_stat(to->v, to->base, &x, e, sizeof e); if (!no && x.kind != VFS_FOLDER) rc = vu_fail(err, errlen, VU_E_ARG, "%s is no folder", to->base); else if (no && no != VU_E_NOTFOUND) rc = vu_fail(err, errlen, no, "%s", e);
            if (no == VU_E_NOTFOUND && !w->plan) for (const char *s = strchr(to->base + 1, '/');; s = strchr(s + 1, '/')) { char *p = vu_dup(to->base, s ? (size_t)(s - to->base) : strlen(to->base)); VfsItem i; memset(&i, 0, sizeof i); i.kind = VFS_FOLDER; i.path = p; i.letters = -1; rc = vfs_many(to->v, &i, 1, NULL, err, errlen); free(p); if (rc || !s) break; }
        }
    }
    free(dir);
    c.lost |= CPY_L_OWNER;
    for (uint64_t k = 0; k < n && !rc; k++) {
        const char *s = names[k]; if (from->kind == CPY_DRIVE) { char *raw; if (!(rc = pc_rel(s, &raw, err, errlen))) { if (!*raw || strchr(raw, '/')) rc = vu_fail(err, errlen, VU_E_ARG, "names of the folder are needed, without a path"); else if (!(rc = cpy_scan_drive(&c, raw))) rc = cpy_beside(&c, raw); free(raw); } }
        else { while (from->kind == CPY_ARC && *s == '/') s++; if (from->kind == CPY_FS && *s != '/') rc = vu_fail(err, errlen, VU_E_ARG, "a path in it begins with /"); else rc = cpy_scan_vcol(&c, s, 0, 0); }
    }
    if (to->kind == CPY_ARC) c.lost |= CPY_L_ATTRS;
    if (!rc && !w->plan) rc = cpy_write(&c);
    if (!rc) {
        if (w->plan) { vu_f(out, "{\"files\":%llu,\"folders\":%llu,\"bytes\":%llu,\"links\":%llu,\"left\":%llu,\"room\":%llu,\"cloud\":{\"files\":%llu,\"bytes\":%llu}", VU_U(c.files), VU_U(c.folders), VU_U(c.bytes), VU_U(c.links), VU_U(c.left), VU_U(c.room), VU_U(c.cloud_files), VU_U(c.cloud_bytes)); cpy_list(out, "there", NULL, NULL, &c.there); cpy_list(out, "cannot", "name", "why", &c.cannot); }
        else { vu_f(out, "{\"files\":%llu,\"bytes\":%llu,\"compared\":%llu,\"left\":%llu", VU_U(c.done_files), VU_U(c.done_bytes), VU_U(c.compared), VU_U(c.left)); CpyWhys all = {NULL, 0}; for (int z = 0; z < 2; z++) { const CpyWhys *l = z ? &c.notes : &c.cannot; for (uint64_t k = 0; k < l->n && k < CPY_TELL; k++) cpy_why(&all, l->l[k].name, l->l[k].why); if (l->n > CPY_TELL) all.n += l->n - CPY_TELL; } cpy_list(out, "notes", "path", "error", &all); cpy_why_free(&all); }
        vu_s(out, ",\"lost\":["); int some = 0; for (size_t k = 0; k < sizeof cpy_lost / sizeof *cpy_lost; k++) if (c.lost >> k & 1) { if (some++) vu_s(out, ","); vu_q(out, cpy_lost[k]); } vu_s(out, "]}");
    }
    if (c.dir_ok) { if (!w->plan) pcs_settle(&c.dir); pcs_shut(&c.dir); }
    for (uint64_t k = 0; k < c.n; k++) { free(c.it[k].src); free(c.it[k].to); }
    free(c.it); free(c.dir_of); free(c.buf); free(c.names.h); free(c.twin); free(c.to_real); cpy_why_free(&c.there); cpy_why_free(&c.cannot); cpy_why_free(&c.notes); return rc;
}
