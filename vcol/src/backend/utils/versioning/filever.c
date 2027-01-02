/* filever.c: versions of any file: a letter, a picture, a film, a file without an ending. Part of vcol.c, behind setver.c; compiled by itself it is empty.
 *
 * For report.docx, beside it, under its whole name:
 *     report.docx.kept/list.ver.lku    the versions, as those of every other dataset (lookups/lookups.h). Kind 4, one branch
 *     report.docx.kept/store.vcol      an archive (utils/archive) with the content of each: "7/report.docx". A changed file costs only the stretches that are new
 *     report.docx.kept/7.about         what version 7 says about itself, for the day when the list is lost
 * One folder, so that giving it another name is one step, and so that it is never mixed up with the versions of report.docx.vcol or, for a file `data`, of data.vcol.
 *
 * THE FILE ITSELF is only read. Only vvf_back writes it: beside, whole, flushed, and then in one step; and never when its present content is in no version.
 * WHAT IS KEPT is proved: the SHA-256 of what came out of the store again is that of the file, and the file had the same size and time before and behind. Else it was being written: VU_E_BUSY.
 * A CRASH: the content goes in first, its .about second, the record in the list last. What no record names is replaced by the next version, or goes with `clean`. */
#ifndef VCOL_UTILS_INSIDE
typedef int vvf_filever_part_of_vcol_c;
#else

typedef struct { uint8_t sha[32]; uint64_t size; int64_t mtime; uint32_t mode; } VvfNow;
typedef struct { uint64_t number; char *path; uint64_t size; int64_t mtime; uint32_t mode; } VvfIn;      /* its place in the store */
/* not 0: somebody wants it to stop. Set by the thread that calls, for its own calls; how far it is, v9_part tells */
static _Thread_local VacGo vvf_go;
static _Thread_local void *vvf_who;

static char *vvf_cat(const Vvr *v, const char *name) { char *a = vvr_full(v, v->sub), *o = vvr_cat(a, "/", name); free(a); return o; }
static char *vvf_store_path(const Vvr *v) { return vvf_cat(v, "store.vcol"); }
static char *vvf_work_path(const Vvr *v) { return vvr_full(v, v->stem); }
static int vvf_no(char *err, size_t errlen) { return vu_fail(err, errlen, VU_E_UNSUPPORTED, "this is a file without tables: it has one row of versions, no branches, and nothing that could be merged"); }
static int vvf_lost(const Vvr *v, char *err, size_t errlen) {
    return vu_fail(err, errlen, VU_E_NOTFOUND, "%s is not there any more: it was removed, or has another name or place now. Its versions are all kept in %s", v->stem, v->sub);
}
/* content, size, time. VU_E_BUSY: it changed while it was read */
static int vvf_now(const char *path, VvfNow *o, char *err, size_t errlen) {
    memset(o, 0, sizeof *o);
    const int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return errno == EACCES || errno == EPERM ? vu_fail(err, errlen, VU_E_PERM, "%s cannot be read: there is no right to, or another program has it open for itself alone", v9_base(path)) : VU_SYS(path);
    V9Stat a, b;
    int rc = v9_fstat(fd, &a) ? VU_SYS(path) : !V9_ISREG(a.st_mode) ? vu_fail(err, errlen, VU_E_ARG, "%s: this is no file", v9_base(path)) : VU_OK;
    Sha s;
    sha_init_big(&s);
    V9Part tell;
    v9_part_begin(&tell, "reading", (uint64_t)a.st_size);
    uint8_t *buf = (uint8_t *)box_xmalloc(1 << 20);
    uint64_t n = 0;
    while (!rc) {
        const int64_t k = v9_read(fd, buf, 1 << 20);
        if (k < 0) { rc = VU_SYS(path); break; }
        if (!k) break;
        sha_update(&s, buf, (uint64_t)k); n += (uint64_t)k; v9_part_add(&tell, (uint64_t)k);
        if (vvf_go && vvf_go(vvf_who, n, (uint64_t)a.st_size)) rc = vu_fail(err, errlen, VU_E_OTHER, "stopped");
    }
    v9_part_end(&tell);
    sha_final(&s, o->sha);
    if (!rc && (v9_fstat(fd, &b) || b.st_size != a.st_size || vu_mtime_ns(&b) != vu_mtime_ns(&a) || n != (uint64_t)a.st_size))
        rc = vu_fail(err, errlen, VU_E_BUSY, "%s is being written at this moment: try again when that is done. Nothing was changed", v9_base(path));
    o->size = n; o->mtime = vu_mtime_ns(&a); o->mode = (uint32_t)a.st_mode & 07777;
    free(buf); v9_close_fd(fd);
    return rc;
}
/* a file that was written at the very moment when it was read can change once more without another time: such a time is not remembered */
static uint64_t vvf_gen(int64_t mtime) { const int64_t now = vu_now_ms() * 1000000ll; return mtime <= 0 || now - mtime < 2100000000ll ? 0 : (uint64_t)mtime; }
static void vvf_facts(const VvfNow *n, PlkFile *f) { memset(f, 0, sizeof *f); memcpy(f->hash, n->sha, 32); memcpy(f->end_hash, n->sha, 32); f->size = f->end = n->size; f->gen = (uint64_t)n->mtime; f->current = VVL_NONE; }
static const PlkFile *vvf_newest(const Vvr *v) { return &vvl_files(v->p, NULL)[vvr_ver(v, vvl_branches(v->p, NULL)[0].newest)->file]; }
/* 1: size and time are those of the newest version, or of the file when that was kept; 0: they are not, and its content has to be looked at */
static int vvf_untouched(const Vvr *v, const V9Stat *st) {
    const uint64_t w = vvl_branches(v->p, NULL)[0].work;
    if (w == VVL_NONE) return 0;
    const PlkFile *f = &vvl_files(v->p, NULL)[w];
    return f->gen && f->gen == (uint64_t)vu_mtime_ns(st) && f->size == (uint64_t)st->st_size && !memcmp(f->hash, vvf_newest(v)->hash, 32);
}

/* ================================================================ the store */

static int vvf_open(const Vvr *v, int write, Vac **a, char *err, size_t errlen) {
    char *p = vvf_store_path(v);
    const VacOpen o = {.flags = write ? VAC_WRITE : 0, .idle_ms = UINT32_MAX};
    int rc = vu_exists(p) != 1 ? vu_fail(err, errlen, VU_E_NOTFOUND, "%s: the store with the kept contents is missing", p) : vac_open(p, &o, a, err, errlen);
    free(p);
    return rc;
}
static int vvf_shut(Vac *a, int rc, char *err, size_t errlen) { char e[300] = ""; const int c = a ? vac_close(a, e, sizeof e) : VU_OK; return rc ? rc : c ? vu_fail(err, errlen, c, "%s", e) : VU_OK; }
static int vvf_new_store(const Vvr *v, char *err, size_t errlen) {
    char *p = vvf_store_path(v), *dir = tmp_name(p, "new");
    int rc = !dir ? vu_fail(err, errlen, VU_E_IO, "no random bytes") : v9_mkdir(dir) ? VU_SYS(dir) : vac_create(dir, p, NULL, NULL, err, errlen);
    if (dir) (void)rmdir(dir);
    free(p); free(dir);
    return rc;
}
static int vvf_see(void *who, const VacEntry *e) { VvfIn *i = (VvfIn *)who; if (e->kind != VAC_FILE) return 0; i->path = v9_strdup(e->path); i->size = e->size; i->mtime = e->mtime; i->mode = e->mode; return 1; }
static int vvf_at(Vac *a, uint64_t number, VvfIn *o, char *err, size_t errlen) {      /* free(o->path) */
    char n[24], e[300];
    memset(o, 0, sizeof *o); o->number = number;
    snprintf(n, sizeof n, "%llu", VVD_U(number));
    if (vac_list(a, n, 1, vvf_see, o, e, sizeof e) || !o->path) return vu_fail(err, errlen, VU_E_CORRUPT, "version %llu: its content is missing in the store", VVD_U(number));
    return VU_OK;
}
typedef struct { Sha s; FILE *f; uint8_t *p; uint64_t n, all; int bad; V9Part tell; } VvfSink;
static int vvf_sink(void *who, const uint8_t *p, uint64_t n) {
    VvfSink *s = (VvfSink *)who;
    if (s->f && n && fwrite(p, 1, (size_t)n, s->f) != (size_t)n) { s->bad = 1; return 1; }
    if (s->p) { if (n > s->all - s->n) { s->bad = 1; return 1; } if (n) memcpy(s->p + s->n, p, (size_t)n); }
    sha_update(&s->s, p, n); s->n += n; v9_part_add(&s->tell, n);
    return vvf_go ? vvf_go(vvf_who, s->n, s->all) : 0;
}
/* the content of a version through its SHA-256, and into the new file `to` (NULL: only looked at) */
static int vvf_take_as(Vac *a, const VvfIn *in, const uint8_t sha[32], const char *to, uint8_t *mem, char *err, size_t errlen) {      /* mem: or into in->size bytes */
    VvfSink s;
    uint8_t h[32];
    memset(&s, 0, sizeof s);
    sha_init_big(&s.s); s.all = in->size; s.p = mem;
    if (to && !(s.f = v9_fopen(to, "wb"))) return VU_SYS(to);
    v9_part_begin(&s.tell, to ? "writing" : "checking", in->size);
    int rc = vac_show(a, in->path, 0, VAC_NONE, vvf_sink, &s, err, errlen);
    v9_part_end(&s.tell);
    if (s.f && fclose(s.f)) s.bad = 1;
    if (s.bad) rc = to ? vu_fail(err, errlen, VU_E_IO, "%s cannot be written: is the disk full?", to) : vu_fail(err, errlen, VU_E_CORRUPT, "version %llu is longer than its list says", VVD_U(in->number));
    sha_final(&s.s, h);
    if (!rc && memcmp(h, sha, 32)) rc = vu_fail(err, errlen, VU_E_CORRUPT, "version %llu: its content in the store is not what was kept", VVD_U(in->number));
    return rc;
}
static int vvf_take(Vac *a, const VvfIn *in, const uint8_t sha[32], const char *to, char *err, size_t errlen) { return vvf_take_as(a, in, sha, to, NULL, err, errlen); }
/* the file where a version can be read without being taken out: the store, and the name in it. free both */
static int vvf_inside(Vvr *v, uint64_t version, char **store, char **in, char *err, size_t errlen) {
    Vac *a = NULL; VvfIn i;
    int rc = vvr_ver_ok(v, version, err, errlen);
    *store = *in = NULL;
    if (!rc && !(rc = vvf_open(v, 0, &a, err, errlen)) && !(rc = vvf_at(a, version, &i, err, errlen))) { *store = vvf_store_path(v); *in = i.path; }
    return vvf_shut(a, rc, err, errlen);
}

/* ================================================================ keeping */

/* the file as it is goes into the store as version `number`; like: the version that it is likely to be close to, 0: none */
static int vvf_keep(Vvr *v, const char *path, uint64_t number, uint64_t like, VvfNow *now, char *err, size_t errlen) {
    Vac *a = NULL;
    V9Part tell;
    v9_part_begin(&tell, "keeping", 100);                             /* opening tells nothing of its own */
    int rc = vvf_open(v, 1, &a, err, errlen);
    if (rc) { v9_part_end(&tell); return rc; }
    char n[24], *at, *real = sys_is_link(path) ? v9_realpath(path, NULL) : v9_strdup(path);      /* what a link leads to, not the link */
    snprintf(n, sizeof n, "%llu/", VVD_U(number));
    at = vvr_cat(n, v->stem, "");
    VvfIn old;
    memset(&old, 0, sizeof old);
    if (like) { char e[200]; if (vvf_at(a, like, &old, e, sizeof e)) old.path = NULL; }
    for (int turn = 0;; turn++) {                                     /* somebody may be saving it right now */
        v9_part_room(&tell, 75);
        VacReport r = {0};
        VvfIn in = {0};
        VvfNow then;
        const VacPut p = {.path = at, .from = real, .like = old.path};
        const VacPack o = {.flags = VAC_STEPS, .go = vvf_go, .who = vvf_who};      /* only who has the branch writes the store */
        if (!(rc = vac_put(a, &p, 1, &o, &r, err, errlen)) && r.n) rc = vu_fail(err, errlen, r.note[0].code ? r.note[0].code : VU_E_IO, "%s: %s", v->stem, r.note[0].text ? r.note[0].text : "it cannot be read");
        vac_report_free(&r);
        v9_part_room(&tell, 25);
        if (!rc && !(rc = vvf_at(a, number, &in, err, errlen)) && (rc = vvf_take(a, &in, now->sha, NULL, err, errlen)) == VU_E_CORRUPT) rc = VU_E_CONFLICT;
        free(in.path);
        if (!rc) { V9Stat st; if (v9_stat(real, &st) || (uint64_t)st.st_size != now->size || vu_mtime_ns(&st) != now->mtime) rc = VU_E_CONFLICT; }
        if (rc != VU_E_CONFLICT) break;
        if (turn == 4) { rc = vu_fail(err, errlen, VU_E_BUSY, "%s is being written at this moment: try again when that is done. Nothing was changed", v->stem); break; }
        v9_sleep_ms(100u << turn);
        if ((rc = vvf_now(real, &then, err, errlen)) && rc != VU_E_BUSY) break;
        *now = then;
    }
    v9_part_end(&tell);
    free(old.path); free(at); free(real);
    return vvf_shut(a, rc, err, errlen);
}
static void vvf_rows(uint64_t number, int64_t time, const VvlId *id, const VvfNow *now, PlkFile *f, VvlVersion *x) {
    VvlId i = *id;
    vvf_facts(now, f); i.number = number; vvl_id_put(&i, f->id); f->flags = VVL_F_PLAIN; f->time = time;
    memset(x, 0, sizeof *x);
    x->number = x->base = number; x->parent = x->second = x->again = VVL_NONE; x->time = time; x->flags = VVL_V_COMPLETE; x->bytes = now->size;
}
static int vvf_about(Vvr *v, uint64_t number, uint64_t parent, int64_t time, const char *branch, const char *author, const char *note, const PlkFile *f, char *err, size_t errlen) {
    VvlId id;
    const VvdVer w = {.flags = VVL_V_COMPLETE, .number = number, .parent = parent, .second = VVL_NONE, .time = time, .branch = (char *)(uintptr_t)branch, .author = (char *)(uintptr_t)author, .note = (char *)(uintptr_t)note};
    const int rc = vvl_id_get(f->id, &id, err, errlen);
    return rc ? rc : vvr_about_put(v, number, &id, &w, f, err, errlen);
}
static int vvf_write_list(const Vvr *v, const VvlId *id, PlkFile *f, uint64_t nf, VvlVersion *x, uint64_t nv, const VvfNow *now, const char *branch, int64_t made, uint64_t next, WJBuf *t, char *err, size_t errlen) {
    VvlBranch b;                                                      /* f has room for one more: the file itself */
    VvlBase w;
    VvlId i = *id;
    memset(&b, 0, sizeof b); memset(&w, 0, sizeof w);
    b.prime = VVL_NONE32; b.newest = x[nv - 1].number; b.stands = VVL_NONE; b.work = nf; b.time = x[nv - 1].time; b.made = made; b.flags = VVL_B_OPEN | VVL_B_COMPLETE;
    b.name_off = t->n; b.name_len = (uint32_t)strlen(branch); vu_s(t, branch);
    if (now) vvf_facts(now, &f[nf]); else { f[nf] = f[x[nv - 1].file]; }
    f[nf].gen = now ? vvf_gen(now->mtime) : 0;
    i.number = VVL_WORK_NUMBER; vvl_id_put(&i, f[nf].id); f[nf].flags = VVL_F_WORK | VVL_F_PLAIN; f[nf].time = b.time; f[nf].name_off = t->n; f[nf].name_len = 4; vu_s(t, "file");      /* its name is that of the folder */
    for (uint64_t k = 0; k <= nf; k++) { f[k].state = 1; f[k].current = VVL_NONE; }
    memcpy(w.family, id->family, 16);
    w.next_version = next; w.most_diffs = 16; w.most_percent = 50; w.ecc = 50; w.files = f; w.nfiles = nf + 1; w.versions = x; w.nversions = nv; w.branches = &b; w.nbranches = 1; w.texts = (const uint8_t *)t->p; w.ntexts = t->n;
    return vvl_write(v->lku, &w, err, errlen);
}
static void vvf_names(Vvr *v, const char *path) {                     /* of a family that has no list yet. The caller frees lku, dir, stem, sub */
    const char *s = v9_base(path);
    memset(v, 0, sizeof *v);
    v->kind = VVR_FILE; v->dir = vu_dup(path, (size_t)(s - path)); v->stem = v9_strdup(s); v->sub = vvr_cat(s, VVF_END, ""); v->lku = vvr_cat(path, VVF_END, VVF_LIST);
}
static void vvf_names_end(Vvr *v) { free(v->lku); free(v->dir); free(v->stem); free(v->sub); }
static int vvf_lost_list(const Vvr *v) {                              /* versions in the folder that say who they are: how many */
    char *sub = vvr_full(v, v->sub), e[200]; VuFile *l = NULL; uint32_t n = 0;
    if (vu_list(sub, "*.about", &l, &n, e, sizeof e)) n = 0; else vu_files_free(l, n);
    free(sub);
    return (int)n;
}
static int vvf_init(const char *path, const VvrInit *o, Vvr **out, char *err, size_t errlen) {
    const char *branch = o->branch ? o->branch : "main", *author = o->author ? o->author : "", *note = o->note ? o->note : "";
    Vvr v; VvlId id; VvfNow now; PlkFile f[2]; VvlVersion x; WJBuf t = {0}; W5Lock l;
    vvf_names(&v, path);
    memset(&id, 0, sizeof id); memset(f, 0, sizeof f);
    id.kind = VVR_FILE; id.form = 1;
    V9Part tell;
    v9_part_begin(&tell, "keeping", 100); v9_part_room(&tell, 15);
    int rc = vvf_now(path, &now, err, errlen), locked = 0;
    char *store = vvf_store_path(&v), *in = vvf_cat(&v, "branch-0");
    if (!rc) rc = pgen_random(id.family, 16, err, errlen);
    if (!rc) rc = vvr_folder(&v, err, errlen);
    if (!rc) { if (lock_name(in, &l, err, errlen)) { rc = vu_classify(errno, err); if (!rc) rc = VU_E_BUSY; } else locked = 1; }
    if (!rc && vu_exists(v.lku) == 1) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s has versions already", v.stem);
    if (!rc && vvf_lost_list(&v)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: there are versions of this file without their list: rebuild makes it again", v.sub);
    if (!rc && vu_exists(store) == 1) vvr_drop_file(store);           /* of an init that was killed: no version stands in it that says who it is */
    if (!rc) rc = vvf_new_store(&v, err, errlen);
    v9_part_room(&tell, 85);
    if (!rc && !(rc = vvf_keep(&v, path, 1, 0, &now, err, errlen))) {
        const int64_t time = vu_now_ms();
        vvf_rows(1, time, &id, &now, &f[0], &x);
        f[0].name_off = t.n; f[0].name_len = 1; vu_s(&t, "1");
        x.note_off = t.n; x.note_len = (uint32_t)strlen(note); x.author_len = (uint32_t)strlen(author); vu_s(&t, note); vu_s(&t, author);
        if (!(rc = vvf_about(&v, 1, VVL_NONE, time, branch, author, note, &f[0], err, errlen))) rc = vvf_write_list(&v, &id, f, 1, &x, 1, &now, branch, time, 2, &t, err, errlen);
    }
    v9_part_end(&tell);
    if (locked) w5box_unlock(&l);
    if (rc && rc != VU_E_EXISTS && vu_exists(v.lku) != 1) {           /* nothing of it stays */
        char *ab = vvr_about_path(&v, 1), *sub = vvr_full(&v, v.sub), *lock = vvr_cat(in, ".lock", "");
        if (locked) { v9_unlink(ab); vvr_drop_file(store); }
        v9_unlink(lock); (void)rmdir(sub);
        free(ab); free(sub); free(lock);
    }
    if (!rc && out) rc = vvr_open(v.lku, out, err, errlen);
    free(t.p); free(store); free(in); vvf_names_end(&v);
    return rc;
}
/* the branch is locked. -> 1: its content is that of the newest version */
static int vvf_commit(Vvr *v, const VvrCommit *o, uint64_t *version, char *err, size_t errlen) {
    const uint64_t newest = vvl_branches(v->p, NULL)[0].newest, work = vvl_branches(v->p, NULL)[0].work;
    const char *author = o->author ? o->author : "", *note = o->note ? o->note : "";
    char *path = vvf_work_path(v), *branch = vu_dup(vvl_text(v->p, vvl_branches(v->p, NULL)[0].name_off), vvl_branches(v->p, NULL)[0].name_len);
    VvfNow now;
    PlkFile f, w = vvl_files(v->p, NULL)[work];
    VvlVersion x;
    VvlId id;
    VvrRec r = {0};
    V9Part tell;
    v9_part_begin(&tell, "keeping", 100); v9_part_room(&tell, 15);
    int rc = vu_exists(path) != 1 ? vvf_lost(v, err, errlen) : vvf_now(path, &now, err, errlen), same = 0;
    for (int k = 0; rc == VU_E_BUSY && k < 4; k++) { v9_sleep_ms(200u << k); rc = vvf_now(path, &now, err, errlen); }
    if (!rc) rc = vvl_id_get(vvf_newest(v)->id, &id, err, errlen);
    const uint64_t n = vvl_head(v->p)->next_version;                  /* only who has the branch gives numbers, and there is one branch */
    if (!rc) same = !memcmp(now.sha, vvf_newest(v)->hash, 32) && !(o->flags & VVR_FULL);
    v9_part_room(&tell, 85);
    if (!rc && !same) rc = vvf_keep(v, path, n, newest, &now, err, errlen);
    if (!rc && !same && !memcmp(now.sha, vvf_newest(v)->hash, 32) && !(o->flags & VVR_FULL)) same = 1;      /* it was brought back while we read */
    if (!rc && !same) { vvf_rows(n, vu_now_ms(), &id, &now, &f, &x); rc = vvf_about(v, n, newest, x.time, branch, author, note, &f, err, errlen); }
    if (!rc && same && w.gen == vvf_gen(now.mtime)) rc = 1;           /* nothing new to remember */
    if (!rc && !(rc = vvr_rec_begin(v, &r, err, errlen))) {
        const uint64_t state = vvl_head(v->p)->state + 1;
        if (!same && vvl_head(v->p)->next_version != n) rc = vu_fail(err, errlen, VU_E_CONFLICT, "somebody else made a version meanwhile: try again");
        if (!rc && !same) {
            char nm[24];
            snprintf(nm, sizeof nm, "%llu", VVD_U(n));
            f.state = state; f.name_len = (uint32_t)strlen(nm); f.name_off = vvr_rec_text(&r, nm);
            x.file = vvr_rec_file(&r, &f); x.parent = newest; x.flags |= o->flags & VVR_CHECKPOINT ? VVL_V_CHECKPOINT : 0;
            x.note_len = (uint32_t)strlen(note); x.author_len = (uint32_t)strlen(author); x.note_off = vvr_rec_text(&r, note); vvr_rec_text(&r, author);
            vvr_rec_add(&r, VVL_SEC_VERSIONS, &r.ver, &x, sizeof x);
            vvl_log_head(&r.l, n + 1, vvl_head(v->p)->most_diffs, vvl_head(v->p)->most_percent);
            VvlBranch b = vvl_branches(v->p, NULL)[0];
            b.newest = n;
            vvl_log_put(&r.l, VVL_SEC_BRANCHES, 0, &b, sizeof b);
        }
        PlkFile u;
        vvf_facts(&now, &u);
        memcpy(u.id, w.id, 32); u.gen = vvf_gen(now.mtime); u.flags = w.flags; u.state = state; u.time = vu_now_ms(); u.name_off = w.name_off; u.name_len = w.name_len;
        vvl_log_put(&r.l, VVL_SEC_FILES, work, &u, sizeof u);
        rc = vvr_rec_end(&r, rc, err, errlen);
        if (!rc && same) rc = 1;
    }
    v9_part_end(&tell);
    if (!rc && version) *version = n;
    free(path); free(branch);
    return rc;
}

/* ================================================================ looking, taking out, bringing back */

static void vvf_time(const char *path, int64_t ns) {
#ifdef _WIN32
    struct __utimbuf64 t; t.actime = t.modtime = ns / 1000000000; (void)_utime64(path, &t);
#else
    struct timespec t[2]; int64_t s = ns / 1000000000, r = ns % 1000000000; if (r < 0) { r += 1000000000; s--; }
    t[0].tv_sec = 0; t[0].tv_nsec = UTIME_OMIT; t[1].tv_sec = (time_t)s; t[1].tv_nsec = (long)r; (void)utimensat(AT_FDCWD, path, t, 0);
#endif
}
static int vvf_write(Vvr *v, uint64_t version, const char *to, int back, char *err, size_t errlen) {      /* back: in the place of the file: with the time of now */
    Vac *a = NULL; VvfIn in = {0};
    int rc = vvr_ver_ok(v, version, err, errlen);
    if (rc) return rc;
    uint8_t sha[32];
    memcpy(sha, vvl_files(v->p, NULL)[vvr_ver(v, version)->file].hash, 32);
    if (!(rc = vvf_open(v, 0, &a, err, errlen)) && !(rc = vvf_at(a, version, &in, err, errlen))) rc = vvf_take(a, &in, sha, to, err, errlen);
    if (!rc) {
#ifndef _WIN32
        if (chmod(to, (mode_t)(in.mode & 0777))) rc = VU_SYS(to);
#endif
        if (!back) vvf_time(to, in.mtime);
    }
    free(in.path);
    return vvf_shut(a, rc, err, errlen);
}
static int vvf_out(Vvr *v, uint64_t version, const char *path, int mode, char *err, size_t errlen) {
    VuStage s;
    int rc = vu_stage_open(path, &s, err, errlen);
    if (rc) return rc;
    if ((rc = vvf_write(v, version, s.tmp, 0, err, errlen))) { vu_stage_abort(&s); return rc; }
    return vu_stage_commit(&s, mode, NULL, err, errlen);
}
/* the file becomes what it was in this version. lose: also when its present content is in no version. The branch is locked. A file that is gone is there again */
static int vvf_back(Vvr *v, uint64_t version, int lose, char *err, size_t errlen) {
    char *path = vvf_work_path(v), *real = sys_is_link(path) ? v9_realpath(path, NULL) : v9_strdup(path), *tmp = vvr_tmp(v, "back");
    VvfNow now;
    V9Stat st;
    const int there = real && !v9_stat(real, &st);
    int rc = !real ? vvf_lost(v, err, errlen) : !tmp ? vu_fail(err, errlen, VU_E_IO, "no random bytes") : vvr_ver_ok(v, version, err, errlen);
    V9Part tell;
    v9_part_begin(&tell, "bringing back", 100); v9_part_room(&tell, 25);
    if (!rc && there) {
        const int fd = v9_open(real, (O_RDWR | O_CLOEXEC) | O_BINARY);      /* only tried */
        if (fd < 0) rc = errno == EACCES || errno == EPERM || errno == EROFS || errno == ETXTBSY || errno == EBUSY ? vu_fail(err, errlen, VU_E_PERM, "%s cannot be written: it is read-only, or open in another program. Allow writing, or close it there. Nothing was changed", v->stem) : VU_SYS(real);
        else v9_close_fd(fd);
        if (!rc) rc = vvf_now(real, &now, err, errlen);
        if (!rc && !lose) {
            uint64_t nv; const VvlVersion *x = vvl_versions(v->p, &nv); int kept = 0;
            for (uint64_t k = nv; k-- && !kept;) kept = !(x[k].flags & VVL_V_REMOVED) && !memcmp(vvl_files(v->p, NULL)[x[k].file].hash, now.sha, 32);
            if (!kept) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s has changes that are in no version: keep them first. Nothing was changed", v->stem);
        }
    }
    v9_part_room(&tell, 75);
    if (!rc && !(rc = vvf_write(v, version, tmp, 1, err, errlen))) {
#ifndef _WIN32
        if (there) { if (chmod(tmp, (mode_t)now.mode)) rc = VU_SYS(tmp); (void)!chown(tmp, st.st_uid, st.st_gid); }      /* its own rights stay; another owner only root can give */
#endif
        if (!rc) rc = vu_sync(tmp, err, errlen);
        V9Stat b;
        if (!rc && there && (v9_stat(real, &b) || b.st_size != st.st_size || vu_mtime_ns(&b) != now.mtime)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s was changed by another program meanwhile. Nothing was brought back", v->stem);
        if (!rc && v9_rename_replace(tmp, real)) rc = errno == EACCES || errno == EPERM || errno == EBUSY ? vu_fail(err, errlen, VU_E_BUSY, "%s is open in another program: close it there, and try again. Nothing was changed", v->stem) : VU_SYS(real);
        if (!rc) { char *d = vu_dir_of(real); v9_fsync_dir(d); free(d); }
    }
    v9_part_end(&tell);
    if (tmp) v9_unlink(tmp);
    free(path); free(real); free(tmp);
    return rc;
}
#define VVF_LOOK (16u << 20)
static int vvf_changed(Vvr *v, V9Stat *st, int *changed, int *unread, char *err, size_t errlen) {      /* unread: said from size and time alone */
    char *path = vvf_work_path(v);
    VvfNow now;
    int rc = v9_stat(path, st) || !V9_ISREG(st->st_mode) ? vvf_lost(v, err, errlen) : VU_OK;
    *changed = 0; *unread = !rc && vvf_untouched(v, st) && ((uint64_t)st->st_size > VVF_LOOK || sys_far(path));
    if (!rc && !*unread) {                                            /* a time can be set back, or be the same twice: small files are always read, but for looking none is fetched from a cloud */
        if ((uint64_t)st->st_size != vvf_newest(v)->size) *changed = 1;
        else if ((rc = vvf_now(path, &now, err, errlen)) == VU_E_BUSY) { rc = VU_OK; *changed = 1; err[0] = 0; }      /* it is being written */
        else if (!rc) *changed = memcmp(now.sha, vvf_newest(v)->hash, 32) != 0;
    }
    free(path);
    return rc;
}
static int vvf_status(Vvr *v, WJBuf *out, int *changed, char *err, size_t errlen) {
    V9Stat st; int ch, unread;
    const int rc = vvf_changed(v, &st, &ch, &unread, err, errlen);
    if (rc) return rc;
    char *path = vvf_work_path(v);
    const VvlBranch *b = &vvl_branches(v->p, NULL)[0];
    vu_s(out, "{\"branch\":"); vvr_qn(out, vvl_text(v->p, b->name_off), b->name_len);
    vu_f(out, ",\"prime\":null,\"version\":%llu,\"forward\":0,\"backward\":0,\"changed\":%s,\"merge\":false,\"work\":", VVD_U(b->newest), ch ? "true" : "false"); vu_q(out, path);
    vu_f(out, ",\"tables\":[],\"unnamed\":[],\"size\":%llu,\"mtime\":%lld%s}", VVD_U(st.st_size), (long long)(vu_mtime_ns(&st) / 1000000), unread ? ",\"by_time\":true" : "");
    free(path);
    if (changed) *changed = ch;
    return VU_OK;
}
static void vvf_say(const PlkFile *f, WJBuf *out) { char h[65]; hex(f->hash, 32, h); vu_f(out, "\"size\":%llu,\"mtime\":%lld,\"sha256\":\"%s\"", VVD_U(f->size), (long long)((int64_t)f->gen / 1000000), h); }
/* ---- two texts, line by line */
#define VVF_TEXT (8u << 20)                                           /* larger ones are only said to be different */
#define VVF_LINES 2000u                                               /* so many changed lines are looked for; beyond, and for the rest, the whole stretch is one change */
typedef struct { const uint8_t *p; uint64_t n; } VvfLine;
static VvfLine *vvf_split(const uint8_t *p, uint64_t n, uint64_t *count) {
    uint64_t m = 0, at = 0;
    for (uint64_t k = 0; k < n; k++) m += p[k] == '\n';
    VvfLine *l = (VvfLine *)box_xmalloc((size_t)(m + 2) * sizeof *l);
    m = 0;
    while (at < n) { const uint8_t *e = (const uint8_t *)memchr(p + at, '\n', (size_t)(n - at)); const uint64_t z = e ? (uint64_t)(e - p) : n; l[m++] = (VvfLine){p + at, z - at}; at = z + 1; }
    *count = m;
    return l;
}
static int vvf_eq(const VvfLine *a, const VvfLine *b) { return a->n == b->n && !memcmp(a->p, b->p, (size_t)a->n); }
static void vvf_change(WJBuf *out, uint64_t *n, uint64_t *left, const VvfLine *x, uint64_t a, uint64_t a1, const VvfLine *y, uint64_t b, uint64_t b1) {
    if (a == a1 && b == b1) return;
    vu_f(out, "%s{\"before\":%llu,\"after\":%llu,\"out\":[", (*n)++ ? "," : "", VVD_U(a + 1), VVD_U(b + 1));
    for (uint64_t k = a; k < a1 && *left; k++, --*left) { vu_s(out, k > a ? "," : ""); vvr_qn(out, (const char *)x[k].p, x[k].n); }
    vu_s(out, "],\"in\":[");
    for (uint64_t k = b; k < b1 && *left; k++, --*left) { vu_s(out, k > b ? "," : ""); vvr_qn(out, (const char *)y[k].p, y[k].n); }
    vu_f(out, "],\"out_lines\":%llu,\"in_lines\":%llu}", VVD_U(a1 - a), VVD_U(b1 - b));
}
/* the shortest way from one to the other (Myers 1986), with all its rounds kept to walk back */
static void vvf_lines(const uint8_t *p, uint64_t np, const uint8_t *q, uint64_t nq, WJBuf *out) {
    uint64_t nx, ny, lo = 0, hi = 0, n = 0, left = VVF_LINES;
    VvfLine *x = vvf_split(p, np, &nx), *y = vvf_split(q, nq, &ny);
    while (lo < nx && lo < ny && vvf_eq(&x[lo], &y[lo])) lo++;
    while (hi < nx - lo && hi < ny - lo && vvf_eq(&x[nx - 1 - hi], &y[ny - 1 - hi])) hi++;
    const int64_t a = (int64_t)(nx - lo - hi), b = (int64_t)(ny - lo - hi), most = a + b < (int64_t)VVF_LINES ? a + b : (int64_t)VVF_LINES;
    const VvfLine *s = x + lo, *t = y + lo;
    int64_t **v = (int64_t **)box_xcalloc((size_t)(most + 2) * sizeof *v), d, end = -1;
    for (d = 0; d <= most && end < 0; d++) {                          /* v[d][k + d]: how far in s on the diagonal k after d changes */
        v[d] = (int64_t *)box_xmalloc((size_t)(2 * d + 1) * sizeof **v);
        for (int64_t k = -d; k <= d; k += 2) {
            const int64_t *w = d ? v[d - 1] : NULL, e = d - 1;
            int64_t i = !d ? 0 : k == -d || (k != d && w[k - 1 + e] < w[k + 1 + e]) ? w[k + 1 + e] : w[k - 1 + e] + 1;
            while (i < a && i - k < b && i >= 0 && i - k >= 0 && vvf_eq(&s[i], &t[i - k])) i++;
            v[d][k + d] = i;
            if (i >= a && i - k >= b) { end = d; break; }
        }
    }
    vu_s(out, "[");
    if (end < 0) vvf_change(out, &n, &left, x, lo, lo + (uint64_t)a, y, lo, lo + (uint64_t)b);
    else {
        uint8_t *gone = (uint8_t *)box_xcalloc((size_t)a + 1), *come = (uint8_t *)box_xcalloc((size_t)b + 1);
        int64_t k = a - b;
        for (d = end; d > 0; d--) {
            const int64_t *w = v[d - 1], e = d - 1;
            const int down = k == -d || (k != d && w[k - 1 + e] < w[k + 1 + e]);
            const int64_t z = down ? w[k + 1 + e] : w[k - 1 + e];
            if (down) { const int64_t c = z - (k + 1); if (c >= 0 && c < b) come[c] = 1; k++; } else { if (z >= 0 && z < a) gone[z] = 1; k--; }
        }
        for (int64_t g = 0, h = 0; g < a || h < b;) {
            const int64_t g0 = g, h0 = h;
            while (g < a && gone[g]) g++;
            while (h < b && come[h]) h++;
            if (g == g0 && h == h0) { g++; h++; continue; }
            vvf_change(out, &n, &left, x, lo + (uint64_t)g0, lo + (uint64_t)g, y, lo + (uint64_t)h0, lo + (uint64_t)h);
        }
        free(gone); free(come);
    }
    vu_s(out, "]");
    for (d = 0; d <= most; d++) free(v[d]);
    free(v); free(x); free(y);
}
/* the bytes of a version, or of the file as it is, when they may be text. NULL: they are none */
static uint8_t *vvf_text(Vvr *v, uint64_t version, const PlkFile *f) {
    if (f->size > VVF_TEXT) return NULL;
    uint8_t *p = (uint8_t *)box_xmalloc((size_t)f->size + 1);
    char e[300];
    int rc = VU_OK;
    if (version == VVR_NONE) {
        char *path = vvf_work_path(v);
        FILE *i = v9_fopen(path, "rb");
        uint8_t h[32];
        if (!i || fread(p, 1, (size_t)f->size, i) != (size_t)f->size) rc = VU_E_IO;
        if (i) fclose(i);
        if (!rc) { Sha s; sha_init_big(&s); sha_update(&s, p, f->size); sha_final(&s, h); if (memcmp(h, f->hash, 32)) rc = VU_E_BUSY; }
        free(path);
    } else {
        Vac *a = NULL; VvfIn in = {0};
        if (!(rc = vvf_open(v, 0, &a, e, sizeof e)) && !(rc = vvf_at(a, version, &in, e, sizeof e))) rc = in.size == f->size ? vvf_take_as(a, &in, f->hash, NULL, p, e, sizeof e) : VU_E_CORRUPT;
        free(in.path); rc = vvf_shut(a, rc, e, sizeof e);
    }
    if (rc || memchr(p, 0, (size_t)f->size) || !wj_utf8(p, f->size)) { free(p); return NULL; }
    return p;
}
static int vvf_compare(Vvr *v, uint64_t a, uint64_t b, WJBuf *out, char *err, size_t errlen) {      /* b VVR_NONE: the file as it is */
    PlkFile x, y;
    int rc = vvr_ver_ok(v, a, err, errlen);
    if (rc || (b != VVR_NONE && (rc = vvr_ver_ok(v, b, err, errlen)))) return rc;
    x = vvl_files(v->p, NULL)[vvr_ver(v, a)->file];
    if (b != VVR_NONE) y = vvl_files(v->p, NULL)[vvr_ver(v, b)->file];
    else { char *p = vvf_work_path(v); VvfNow now; rc = vu_exists(p) != 1 ? vvf_lost(v, err, errlen) : vvf_now(p, &now, err, errlen); free(p); if (rc) return rc; vvf_facts(&now, &y); }
    vu_s(out, "{\"tables\":[],\"before\":{"); vvf_say(&x, out); vu_s(out, "},\"after\":{"); vvf_say(&y, out);
    const int other = memcmp(x.hash, y.hash, 32) != 0;
    vu_f(out, "},\"same\":%s", other ? "false" : "true");
    if (other) {                                                      /* a text: the changed lines, as numbers of lines from 1 on */
        uint8_t *p = vvf_text(v, a, &x), *q = p ? vvf_text(v, b, &y) : NULL;
        if (p && q) { vu_s(out, ",\"lines\":"); vvf_lines(p, x.size, q, y.size, out); }
        free(p); free(q);
    }
    vu_s(out, "}");
    return other;
}

/* ================================================================ care */

static int vvf_sweep_see(void *who, const VacEntry *e) { WJBuf *b = (WJBuf *)who; if (!strchr(e->path, '/')) wjb_put(b, e->path, strlen(e->path) + 1); return 0; }
/* what no version names leaves the store, and its bytes leave the file. n: how many. The branch is locked */
static int vvf_sweep(Vvr *v, int dry, uint64_t *n, WJBuf *names, char *err, size_t errlen) {
    Vac *a = NULL;
    WJBuf l = {0};
    char *store = vvf_store_path(v), e[300];
    const char *one[1];
    uint64_t gone = 0;
    int rc = vvf_open(v, !dry, &a, err, errlen);
    if (!rc) rc = vac_list(a, "", 1, vvf_sweep_see, &l, err, errlen);
    for (uint64_t k = 0; k < l.n && !rc; k += strlen((const char *)l.p + k) + 1) {
        const char *s = (const char *)l.p + k;
        char *end = NULL;
        const uint64_t num = strtoull(s, &end, 10);
        const VvlVersion *x = *end ? NULL : vvr_ver(v, num);
        if (*end || (x && !(x->flags & VVL_V_REMOVED))) continue;     /* not ours, or needed */
        if (names) { vu_s(names, gone ? "," : ""); vu_q(names, s); }
        one[0] = s; gone++;
        if (!dry) { rc = vac_remove(a, one, 1, NULL, err, errlen); char *ab = vvr_about_path(v, num); v9_unlink(ab); free(ab); }
    }
    VacCleaned c = {0};
    if (!rc && !dry) rc = vac_clean(a, &c, err, errlen);              /* also what a program left that was killed */
    rc = vvf_shut(a, rc, err, errlen);
    if (!rc && !dry && (gone || c.bytes_gone || c.groups_gone)) {                                        /* smaller too. Somebody who reads it right now only puts that off */
        Vdb *d = NULL; const VdbOpt o = {0};
        if (!vdb_open(store, &o, &d, e, sizeof e)) { (void)vdb_vacuum(d, NULL, e, sizeof e); (void)vdb_close(d, e, sizeof e); }
    }
    if (n) *n = gone;
    free(l.p); free(store);
    return rc;
}
int vvr_drop(Vvr *v, uint64_t version, char *err, size_t errlen) {
    VVR_BEGIN(v);
    if (v->kind != VVR_FILE) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "versions of tables stand on each other: `clean` takes those that nothing needs");
    W5Lock l;
    int rc = vvr_ver_ok(v, version, err, errlen);
    if (rc || (rc = vvr_branch_lock(v, 0, &l, err, errlen))) return rc;
    if (!(rc = vvr_ver_ok(v, version, err, errlen))) {
        uint64_t nl; const VvlLabel *b = vvl_labels(v->p, &nl);
        if (vvl_branches(v->p, NULL)[0].newest == version) rc = vu_fail(err, errlen, VU_E_CONFLICT, "version %llu is the newest one: it stays", VVD_U(version));
        else if (vvr_ver(v, version)->flags & VVL_V_KEEP) rc = vu_fail(err, errlen, VU_E_PERM, "version %llu is marked as one to keep: take the mark away first", VVD_U(version));
        for (uint64_t k = 0; k < nl && !rc; k++) if (b[k].version == version) rc = vu_fail(err, errlen, VU_E_PERM, "version %llu has the label '%.*s': take it away first", VVD_U(version), (int)b[k].name_len, vvl_text(v->p, b[k].name_off));
    }
    VvrRec r;
    if (!rc && !(rc = vvr_rec_begin(v, &r, err, errlen))) {
        const uint64_t row = (uint64_t)vvl_find_version(v->p, version);
        VvlVersion x = vvl_versions(v->p, NULL)[row];
        PlkFile f = vvl_files(v->p, NULL)[x.file];
        x.flags |= VVL_V_REMOVED; f.flags |= VVL_F_REMOVED; f.state = vvl_head(v->p)->state + 1;
        vvl_log_put(&r.l, VVL_SEC_VERSIONS, row, &x, sizeof x); vvl_log_put(&r.l, VVL_SEC_FILES, x.file, &f, sizeof f);
        rc = vvr_rec_end(&r, VU_OK, err, errlen);
    }
    if (!rc) rc = vvf_sweep(v, 0, NULL, NULL, err, errlen);
    w5box_unlock(&l);
    return rc;
}
static int vvf_clean(Vvr *v, const VvrClean *o, VvrResult *r, char *err, size_t errlen) {
    W5Lock l;
    WJBuf t = {0};
    char *store = vvf_store_path(v);
    V9Stat a, b;
    uint64_t n = 0;
    int rc = vvr_branch_lock(v, 0, &l, err, errlen);
    if (rc) { free(store); return rc; }
    memset(&a, 0, sizeof a); memset(&b, 0, sizeof b);
    (void)v9_stat(store, &a);
    vu_s(&t, "{\"versions\":[],\"completed\":[],\"files\":[");
    rc = vvf_sweep(v, o->dry, &n, &t, err, errlen);
    w5box_unlock(&l);
    (void)v9_stat(store, &b);
    vu_f(&t, "],\"bytes\":%llu}", VVD_U(a.st_size > b.st_size ? a.st_size - b.st_size : 0));
    if (r && !rc) r->json = t; else free(t.p);
    free(store);
    return rc;
}
static int vvf_verify(Vvr *v, uint64_t version, WJBuf *out, uint64_t *bad, char *err, size_t errlen) {
    uint64_t nv, n = 0;
    const VvlVersion *x = vvl_versions(v->p, &nv);
    char e[500] = "";
    Vac *a = NULL;
    int rc = version == VVR_NONE ? VU_OK : vvr_ver_ok(v, version, err, errlen);
    if (rc) return rc;
    const int none = vvf_open(v, 0, &a, e, sizeof e);
    vu_s(out, "[");
    for (uint64_t k = 0; k < nv; k++) {
        if (x[k].flags & VVL_V_REMOVED || (version != VVR_NONE && x[k].number != version)) continue;
        VvfIn in = {0};
        int c = none;
        if (!c && !(c = vvf_at(a, x[k].number, &in, e, sizeof e))) c = vvf_take(a, &in, vvl_files(v->p, NULL)[x[k].file].hash, NULL, e, sizeof e);
        free(in.path);
        if (c) { vu_f(out, "%s{\"version\":%llu,\"text\":", n++ ? "," : "", VVD_U(x[k].number)); vu_q(out, e[0] ? e : "it cannot be read"); vu_s(out, "}"); }
    }
    vu_s(out, "]");
    if (bad) *bad = n;
    return vvf_shut(a, VU_OK, err, errlen);
}
static int vvf_cmp_num(const void *a, const void *b) { const VvlId *x = (const VvlId *)a, *y = (const VvlId *)b; return (x->number > y->number) - (x->number < y->number); }
static int vvf_rebuild(const char *lku, WJBuf *out, char *err, size_t errlen) {      /* the list again, out of what the versions say about themselves */
    char *path = vu_dup(lku, strlen(lku) - strlen(VVF_END VVF_LIST));
    Vvr v;
    vvf_names(&v, path);
    char *sub = vvr_full(&v, v.sub), e[400], *branch = NULL;
    VuFile *l = NULL; uint32_t nl = 0;
    Vac *a = NULL;
    WJBuf t = {0}, bad = {0};
    uint64_t n = 0;
    int rc = vu_exists(v.lku) == 1 ? vu_fail(err, errlen, VU_E_EXISTS, "%s is there: put a damaged one aside first", v.lku) : vu_list(sub, "*.about", &l, &nl, err, errlen);
    if (!rc && !nl) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s: no versions", v.sub);
    if (!rc) rc = vvf_open(&v, 0, &a, err, errlen);
    VvlId *id = (VvlId *)box_xcalloc((nl + 1ull) * sizeof *id);
    PlkFile *f = (PlkFile *)box_xcalloc((nl + 2ull) * sizeof *f);
    VvlVersion *x = (VvlVersion *)box_xcalloc((nl + 1ull) * sizeof *x);
    uint32_t m = 0;
    for (uint32_t k = 0; k < nl && !rc; k++) {                        /* in the order of their numbers */
        uint8_t sha[32]; VvdVer w; memset(&w, 0, sizeof w);
        char *p = vvr_cat(sub, "/", v9_base(l[k].path));
        e[0] = 0;
        if (!vvr_about_get(p, &id[m], sha, &w, e, sizeof e) && id[m].kind == VVR_FILE) m++;
        else { vu_f(&bad, "%s%s: %s", bad.n ? "\n" : "", v9_base(l[k].path), e[0] ? e : "of another kind"); }
        vvd_ver_free(&w); free(p);
    }
    qsort(id, m, sizeof *id, vvf_cmp_num);
    for (uint32_t k = 0; k < m && !rc; k++) {
        char *p = vvr_about_path(&v, id[k].number), nm[24];
        uint8_t sha[32]; VvdVer w; VvfIn in = {0}; VvfNow now;
        memset(&w, 0, sizeof w);
        int c = vvr_about_get(p, &id[k], sha, &w, e, sizeof e);
        free(p);
        if (!c && memcmp(id[k].family, id[0].family, 16)) c = vu_fail(e, sizeof e, VU_E_CORRUPT, "of another family");
        if (!c && !(c = vvf_at(a, id[k].number, &in, e, sizeof e))) c = vvf_take(a, &in, sha, NULL, e, sizeof e);
        if (c) vu_f(&bad, "%sversion %llu: %s", bad.n ? "\n" : "", VVD_U(id[k].number), e);
        else {
            memcpy(now.sha, sha, 32); now.size = in.size; now.mtime = in.mtime; now.mode = in.mode;
            vvf_rows(id[k].number, w.time, &id[k], &now, &f[n], &x[n]);
            x[n].file = n; x[n].parent = n ? x[n - 1].number : VVL_NONE;
            snprintf(nm, sizeof nm, "%llu", VVD_U(id[k].number)); f[n].name_off = t.n; f[n].name_len = (uint32_t)strlen(nm); vu_s(&t, nm);
            x[n].note_off = t.n; x[n].note_len = (uint32_t)strlen(w.note); x[n].author_len = (uint32_t)strlen(w.author); vu_s(&t, w.note); vu_s(&t, w.author);
            if (!branch) branch = v9_strdup(vvl_name_ok(w.branch, strlen(w.branch)) ? w.branch : "main");
            n++;
        }
        free(in.path); vvd_ver_free(&w);
    }
    rc = vvf_shut(a, rc, err, errlen);
    if (!rc && !n) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: no version can be read whole. %.*s", v.sub, (int)(bad.n > 300 ? 300 : bad.n), bad.p ? (const char *)bad.p : "");
    if (!rc) rc = vvf_write_list(&v, &id[0], f, n, x, n, NULL, branch, x[0].time, x[n - 1].number + 1024, &t, err, errlen);      /* numbers of lost ones are not given again */
    if (!rc && out) { vu_f(out, "{\"versions\":%llu,\"branches\":1,\"skipped\":", VVD_U(n)); vvr_qn(out, bad.p ? (const char *)bad.p : "", bad.n); vu_s(out, ",\"lost\":\"labels, and which versions were marked as ones to keep\"}"); }
    vu_files_free(l, nl);
    free(id); free(f); free(x); free(branch); free(t.p); free(bad.p); free(sub); free(path); vvf_names_end(&v);
    return rc;
}

/* ================================================================ a file that has another name now */

/* in the same folder: a file that is gone, whose newest version has the content of this one. Its name, or NULL; free() it */
static char *vvf_was(const char *path) {
    char *dir = vu_dir_of(path), **name = NULL, *found = NULL, e[300];
    const int64_t n = sys_names(*dir ? dir : ".", &name);
    V9Stat st;
    VvfNow now;
    int read = 0;
    for (int64_t k = 0; k < n; k++) {
        if (!found && vvr_ends(name[k], VVF_END) && strlen(name[k]) > strlen(VVF_END) && !v9_stat(path, &st)) {
            char *old = vu_dup(name[k], strlen(name[k]) - strlen(VVF_END)), *full = vu_path(dir, old);
            Vvr *v = NULL;
            V9Stat o;
            if (v9_stat(full, &o) && errno == ENOENT && !vvr_open(full, &v, e, sizeof e) && v->kind == VVR_FILE && vvf_newest(v)->size == (uint64_t)st.st_size) {
                if (!read) read = vvf_now(path, &now, e, sizeof e) ? -1 : 1;
                if (read > 0 && !memcmp(now.sha, vvf_newest(v)->hash, 32)) { found = old; old = NULL; }
            }
            vvr_close(v); free(old); free(full);
        }
        free(name[k]);
    }
    free(name); free(dir);
    return found;
}
/* ================================================================ which files have versions
 * A list in Vcol's state folder (versions.list, one whole name a line), so that a file is found again after it was deleted or renamed. It is a help and no duty: without it nothing is lost, and no error comes of it */
#define VVK_MOST (8ull << 20)
static char *vvk_path(int make) { char *d = NULL, e[300], *p; if (vos_dir(VOS_STATE, make, &d, e, sizeof e)) return NULL; p = vvr_cat(d, "/versions.list", ""); free(d); return p; }
static char *vvk_whole(const char *path) {
#ifdef _WIN32
    char *w = (char *)malloc(4 * MAX_PATH + 8); if (w && !v9_realpath(path, w)) { free(w); w = NULL; }
    for (char *s = w; s && *s; s++) if (*s == '\\') *s = '/';
#else
    char *w = v9_realpath(path, NULL);
#endif
    if (w && strpbrk(w, "\n\r")) { free(w); w = NULL; }
    return w;
}
static int vvk_has(const char *list, uint64_t n, const char *w) { const size_t m = strlen(w); for (const char *p = list, *e = list + n; p < e;) { const char *z = (const char *)memchr(p, '\n', (size_t)(e - p)); const size_t k = (size_t)((z ? z : e) - p); if (k == m && !memcmp(p, w, m)) return 1; p += k + 1; } return 0; }
void vvr_remember(const char *path) {
    char *w = vvk_whole(path), *l = w ? vvk_path(1) : NULL, e[300], *b = NULL; W5Lock k; uint64_t n = 0; V9Stat st; const int was = vt_code;
    if (l && !lock_name(l, &k, e, sizeof e)) {
        if (!v9_stat(l, &st)) b = (char *)vd_slurp(l, VVK_MOST, &n, e, sizeof e);
        if ((b || v9_stat(l, &st)) && !vvk_has(b, n, w)) { const int fd = v9_open(l, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_BINARY, 0600); if (fd >= 0) { char *line = vvr_cat(w, "\n", ""); (void)v9_write(fd, line, strlen(line)); free(line); v9_close_fd(fd); } }
        w5box_unlock(&k); free(b);
    }
    vt_code = was; free(l); free(w);
}
static int vvk_far(const char *path) {                               /* may it be on a drive that is not plugged in? */
#ifdef _WIN32
    V9Stat st; if (path[0] == '/' && path[1] == '/') return 1;
    char d[4] = {path[0], ':', '/', 0}; return v9_stat(d, &st) != 0;
#else
    static const char *const at[] = {"/media/", "/run/media/", "/mnt/", "/Volumes/"}; for (size_t k = 0; k < sizeof at / sizeof *at; k++) if (!strncmp(path, at[k], strlen(at[k]))) return 1;
    return 0;
#endif
}
/* each: a whole name; gone: only its versions are there; away: its folder is not there now. What has no versions any more leaves the list */
static void vvr_known(void (*each)(void *who, const char *path, int gone, int away), void *who) {
    char *l = vvk_path(0), e[300], *b = NULL; uint64_t n = 0; W5Lock k; V9Stat st; WJBuf keep = {NULL, 0, 0}; const int was = vt_code; int less = 0;
    if (l && !v9_stat(l, &st) && !lock_name(l, &k, e, sizeof e)) { b = (char *)vd_slurp(l, VVK_MOST, &n, e, sizeof e); w5box_unlock(&k); }      /* slow drives are asked without the lock */
    for (char *p = b; b && p < b + n;) {
        char *z = (char *)memchr(p, '\n', (size_t)(b + n - p)); if (!z) break;
        *z = 0; char *d = vu_dir_of(p); const int has = vvr_is(p) || vvr_kept(p), there = has || !v9_stat(d, &st), away = !there && vvk_far(p); free(d);
        if (has || away) each(who, p, has && v9_stat(p, &st) != 0, away); else { less++; wjb_put(&keep, p, (uint64_t)(z - p)); wjb_put(&keep, "\n", 1); }      /* keep: those that go */
        p = z + 1;
    }
    free(b); b = NULL;
    if (less && !lock_name(l, &k, e, sizeof e)) {                     /* once more: somebody may have added one meanwhile */
        WJBuf o = {NULL, 0, 0}; n = 0; b = (char *)vd_slurp(l, VVK_MOST, &n, e, sizeof e);
        for (char *p = b; b && p < b + n;) { char *z = (char *)memchr(p, '\n', (size_t)(b + n - p)); if (!z) break; *z = 0; if (!vvk_has((const char *)keep.p, keep.n, p)) { wjb_put(&o, p, (uint64_t)(z - p)); wjb_put(&o, "\n", 1); } p = z + 1; }
        if (b) {                                                      /* by hand: a stage would wait for the lock that is held here */
            char *tmp = tmp_name(l, "new"); const int fd = !tmp ? -1 : v9_open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_BINARY, 0600); int bad = fd < 0 || (o.n && wall(fd, o.p, o.n, 0));
            if (fd >= 0) { v9_close_fd(fd); if (bad || rename_held(tmp, l)) v9_unlink(tmp); }
            free(tmp);
        }
        w5box_unlock(&k); free(b); free(o.p);
    }
    free(keep.p); free(l); vt_code = was;
}

/* the versions of `was` (a name in the same folder, or a path) belong to the file `path` from now on. Nothing in them changes: their folder gets the other name, in one step */
static int vvf_follow(const char *path, const char *was, char *err, size_t errlen) {
    VU_ERR;
    if (!path || !*path || !was || !*was) return vu_fail(err, errlen, VU_E_ARG, "which file, and what was it called?");
    { const int no = ro_is(path, err, errlen); if (no) return no; }
    char *dir = vu_dir_of(path), *old = strpbrk(was, "/\\") ? v9_strdup(was) : vu_path(dir, was), *a = vvr_cat(old, VVF_END, ""), *b = vvr_cat(path, VVF_END, ""), *l = vvr_cat(a, VVF_LIST, "");
    V9Stat st;
    int rc = vu_exists(path) != 1 ? vu_fail(err, errlen, VU_E_NOTFOUND, "%s is not there", path)
           : vu_exists(l) != 1 ? vu_fail(err, errlen, VU_E_NOTFOUND, "%s has no versions", was)
           : !v9_stat(old, &st) ? vu_fail(err, errlen, VU_E_CONFLICT, "%s is still there: the versions are its own", was)
           : !v9_stat(b, &st) ? vu_fail(err, errlen, VU_E_EXISTS, "%s has versions of its own already", v9_base(path)) : VU_OK;
    if (!rc && rename(a, b)) rc = errno == EXDEV ? vu_fail(err, errlen, VU_E_UNSUPPORTED, "the versions lie on another drive: move the folder %s beside the file first", a) : VU_SYS(a);
    if (!rc) v9_fsync_dir(*dir ? dir : ".");
    free(dir); free(old); free(a); free(b); free(l);
    return rc;
}
#endif
int vvr_follow(const char *path, const char *was, char *err, size_t errlen) { const int rc = vvf_follow(path, was, err, errlen); if (!rc) vvr_remember(path); return rc; }
