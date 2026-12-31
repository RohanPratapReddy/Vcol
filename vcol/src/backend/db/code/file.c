/* file.c: programs, rights and settings of a database file: <name>.qvcol beside <name>.vcol. db.c includes this file. Layout: SPEC 20.12.
 * Nothing of it runs before it was approved once on this computer. The list of what is approved lies in the settings folder of the account, not in the file. */

enum { QV_TRIGGER = 1, QV_FUNCTION, QV_PROCEDURE, QV_SCRIPT, QV_USER, QV_ROLE, QV_GRANT, QV_SETTING, QV_SLOTS, QV_SEARCH, QV_SHEET, QV_TEXT, QV_KINDS };
static const char *const qv_kind[QV_KINDS] = {"", "trigger", "function", "procedure", "script", "user", "role", "grant", "setting", "slots", "search", "sheet", "text"};
typedef struct { uint8_t kind, lang; uint16_t flags; uint32_t db, tab; char *name, *head, *text; uint32_t nname, nhead, ntext; void *made; } QvObj;      /* db, tab: their numbers, VR_NONE: none. made: the program as steps, run.c */
typedef struct { HdrOf of; uint8_t own[VCOL_UID_LEN], hash[32]; uint64_t rev; int64_t ms; uint32_t n; QvObj *o; } QvFile;      /* of: the data they are about. own: the uid of this file */
typedef struct { int have, trusted, runs, held, lost; uint64_t size, ino; int64_t mtime; QvFile f; } QvCache;      /* runs: programs of it are running, so it is not read again; held: several changes are collected in f (vdb_code_rights), nothing is written until the end */
#define QV_MAX (64u << 20)
#define QV_ROOM (QV_MAX + QV_MAX / 4 + 65536u)                         /* with its repair bytes */

static void pg_free(void *made);
static void tl_saved(QvObj *x, WJBuf *o);                             /* tool.c: the head of a program as fields */
static void qv_free(QvFile *f) { for (uint32_t k = 0; k < f->n; k++) { pg_free(f->o[k].made); free(f->o[k].name); free(f->o[k].head); free(f->o[k].text); } free(f->o); memset(f, 0, sizeof *f); }
static char *qv_path(const char *file) { const size_t n = strlen(file); char *p = (char *)edit_xmalloc(n + 8); memcpy(p, file, n + 1); strcpy(p + (n > 5 && !strcmp(file + n - 5, ".vcol") ? n - 5 : n), ".qvcol"); return p; }
static void qv_close(Vdb *d) { QvCache *c = (QvCache *)d->prog; if (c) { qv_free(&c->f); free(c); d->prog = NULL; } }

/* The layout (SPEC 20.12): the 512 bytes of every file beside the data (codec/header.c), with 1 in byte 53; the list, QV_ENTRY bytes for each object; the contents; repair bytes. For data without a uid
 * the older form: 256 bytes, then 64 with id, revision, time and places.
 * Entry: kind u8, language u8, flags u16, database u32, table u32, lengths of name, head and text u32 each, place u64, SHA-256 of the contents */
#define QV_ENTRY 64u
#define QV_ECC 20                                                    /* percent */
/* The bytes -> f. The reader in Rust (_safe/src/programs.rs) goes through all of them first, digests and texts too: nothing here looks at a file that it refuses. The sums below are done again all the same */
static int qv_parse(const uint8_t *b, uint64_t n, const char *path, QvFile *f, char *err, size_t errlen) {
    char why[500] = ""; memset(f, 0, sizeof *f);
    if (n >= 8 && !memcmp(b, "QVCL\1\0\0\0", 8)) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: written before programs had the header of a .vcol file: make them again", path);
    if (vcol_safe_programs(b, (size_t)n, f->hash, why, sizeof why)) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: %s", path, why);
    HdrBeside s; hdr_beside_get(b, &s); f->of = s.of; memcpy(f->own, s.own, sizeof f->own); f->rev = s.rev; f->ms = s.ms;
    const uint64_t first = hdr_first(b), m = hdr_g64(b + VCOL_OFF_ROWS), at = s.at, end = at + s.n;
    if (m > n / QV_ENTRY || at != first + m * QV_ENTRY || end < at || end > n) goto bad;
    f->o = (QvObj *)edit_xcalloc(((size_t)m + 1) * sizeof *f->o);
    for (uint64_t k = 0; k < m; k++) {
        const uint8_t *p = b + first + k * QV_ENTRY; QvObj *o = &f->o[f->n]; const uint64_t a = box_g32(p + 12), c = box_g32(p + 16), e = box_g32(p + 20), to = hdr_g64(p + 24);
        if (to < at || to > end || a + c + e > end - to) goto bad;
        o->kind = p[0]; o->lang = p[1]; o->flags = box_g16(p + 2); o->db = box_g32(p + 4); o->tab = box_g32(p + 8); o->nname = (uint32_t)a; o->nhead = (uint32_t)c; o->ntext = (uint32_t)e;
        o->name = vu_dup((const char *)b + to, a); o->head = vu_dup((const char *)b + to + a, c); o->text = vu_dup((const char *)b + to + a + c, e); f->n++;
    }
    return VU_OK;
bad:
    qv_free(f);
    return vu_fail(err, errlen, VU_E_CORRUPT, "%s: damaged, an object does not fit into the file", path);
}
/* the file without repair bytes: qv_put adds them */
static void qv_bytes(QvFile *f, WJBuf *o, uint8_t hash[32]) {
    static const uint8_t zero[8]; const uint64_t list = (uint64_t)f->n * QV_ENTRY; uint8_t h[VCOL_HDR_SIDE]; Sha all; const uint8_t two = 2;
    HdrBeside s = {.of = f->of, .rev = f->rev, .ms = f->ms}; memcpy(s.own, f->own, sizeof s.own); const uint32_t first = hdr_beside_new(h, VCOL_SORT_PROGRAMS, &s); o->n = 0; wjb_put(o, h, first); sha_init_big(&all); sha_update(&all, &two, 1);
    for (uint32_t k = 0; k < f->n; k++) {
        static const uint8_t none[QV_ENTRY]; wjb_put(o, none, sizeof none); h[VCOL_OFF_TYPES + f->o[k].kind / 8] |= (uint8_t)(1u << (f->o[k].kind % 8));
    }
    for (uint32_t k = 0; k < f->n; k++) {
        const QvObj *x = &f->o[k]; const uint64_t to = o->n; uint8_t p[QV_ENTRY]; p[0] = x->kind; p[1] = x->lang; p16(p + 2, x->flags); p32(p + 4, x->db); p32(p + 8, x->tab); p32(p + 12, x->nname); p32(p + 16, x->nhead); p32(p + 20, x->ntext); hdr_p64(p + 24, to);
        wjb_put(o, x->name, x->nname); wjb_put(o, x->head, x->nhead); wjb_put(o, x->text, x->ntext); sha_tag(0, o->p + to, (size_t)(o->n - to), p + 32); sha_update(&all, p + 32, 32);
        wjb_put(o, zero, (8 - o->n % 8) % 8); memcpy(o->p + first + (uint64_t)k * QV_ENTRY, p, QV_ENTRY);
    }
    hdr_p64(h + VCOL_OFF_ROWS, f->n); v9_sha256(o->p + first, (size_t)list, h + VCOL_OFF_META_SHA); sha_final(&all, h + VCOL_OFF_DATA_SHA);
    if (hdr_beside_put(h, &s, list, o->n, hash)) memset(hash, 0, 32);      /* no random numbers: what is written is compared with this, and refused */
    memcpy(f->own, s.own, sizeof f->own); memcpy(o->p, h, first);
}
static int qv_id(Vdb *d, uint8_t id[16], char *err, size_t errlen) { VReg *r = vd_look(d, err, errlen); if (!r) return vu_classify(0, err); memcpy(id, r->id, 16); vr_free(r); return VU_OK; }
/* what new programs of this database say: which data they are about */
static int qv_of(Vdb *d, HdrOf *of, char *err, size_t errlen) { memset(of, 0, sizeof *of); return hdr_of_path(d->file, of) ? VU_OK : qv_id(d, of->id, err, errlen); }
/* is of about this data? 1, 0, < 0. The older form names the database, which may have got a uid since */
static int qv_fits(Vdb *d, const HdrOf *of, char *err, size_t errlen) {
    HdrOf is; if (hdr_of_is(of)) return hdr_of_path(d->file, &is) && !memcmp(is.uid, of->uid, VCOL_UID_LEN);
    const int rc = qv_id(d, is.id, err, errlen); return rc ? rc : !memcmp(is.id, of->id, 16);
}

/* ---- what is approved: lines "id of the data file, hash of its programs". what: 0 is it there, 1 add it, 2 add it and take out was (NULL: none), 3 take it out */
static void qv_hex(const uint8_t *p, int n, char *o) { for (int k = 0; k < n; k++) sprintf(o + 2 * k, "%02x", p[k]); }
static uint32_t qv_line(const HdrOf *of, const uint8_t hash[32], char *o) {      /* data with a uid: "<uid> <digest>", others: "<id> <digest>" */
    const int is = hdr_of_is(of), n = is ? 2 * VCOL_UID_LEN : 32; qv_hex(is ? of->uid : of->id, n / 2, o); o[n] = ' '; qv_hex(hash, 32, o + n + 1); strcpy(o + n + 65, "\n"); return (uint32_t)n + 66;
}
static int qv_trust(int what, const HdrOf *of, const uint8_t hash[32], const HdrOf *was_of, const uint8_t *was, char *err, size_t errlen) {      /* 1: yes, 0: no, < 0 */
    char *dir = NULL, *p, line[200], old[200] = ""; int rc = vos_dir(VOS_CONFIG, what != 0, &dir, err, errlen), hit = 0; V9Stat st; uint8_t *t = NULL; uint64_t n = 0; W5Lock l = {-1, -1};
    if (rc) return what ? rc : 0;
    p = vu_path(dir, "approved"); free(dir);
    const uint32_t nl = qv_line(of, hash, line), no = was ? qv_line(was_of, was, old) : 0;
    if (what && lock_name(p, &l, err, errlen)) rc = vu_classify(0, err);
#ifndef _WIN32
    if (!rc && !v9_stat(p, &st) && (st.st_uid != geteuid() || (st.st_mode & 022))) rc = vu_fail(err, errlen, VU_E_PERM, "%s: this file says which programs may run. It must belong to this account, and nobody else may write it", p);
#endif
    if (!rc && !v9_stat(p, &st) && !(t = vd_slurp(p, QV_MAX, &n, err, errlen))) rc = vu_classify(0, err);
    WJBuf o = {0};
    for (uint64_t at = 0; !rc && at < n;) {
        const uint8_t *e = (const uint8_t *)memchr(t + at, '\n', (size_t)(n - at)); const uint64_t w = e ? (uint64_t)(e - t) + 1 - at : n - at;
        if (w == nl && !memcmp(t + at, line, nl)) { hit = 1; if (what == 3) { at += w; continue; } }
        else if (was && what == 2 && w == no && !memcmp(t + at, old, no)) { at += w; continue; }
        wjb_put(&o, t + at, w); at += w;
    }
    if (!rc && what && (what == 3 ? hit : !hit || was)) {
        if (!hit) wjb_put(&o, line, nl);
        VuStage g;
        if (!(rc = vu_stage_open(p, &g, err, errlen))) {
            const int fd = v9_open(g.tmp, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600);
            if (fd < 0 || wall(fd, o.p, o.n, 0)) rc = VU_SYS(g.tmp);
            if (fd >= 0) v9_close_fd(fd);
            if (rc) vu_stage_abort(&g); else rc = vu_commit(&g, VU_REPLACE, NULL, 1, err, errlen);
        }
        hit = 1;
    }
    if (what) w5box_unlock(&l);
    free(o.p); free(t); free(p);
    return rc ? rc : hit;
}

static int qv_put(const char *p, const WJBuf *b, int mode, char *err, size_t errlen);
static void qv_note(const uint8_t id[16], const WJBuf *b);
/* The file p, read and looked at. Damage that its repair bytes can undo is undone: on a copy, which counts only if everything in it is right then, and which takes the place of the damaged one unless
 * somebody is changing it, or ro. A changed file cannot get in that way: whether it may run is asked of its digest afterwards as always */
static int qv_read(const char *p, int ro, QvFile *f, char *err, size_t errlen) {
    uint64_t n = 0; uint8_t *b = vd_slurp(p, QV_ROOM, &n, err, errlen); if (!b) return vu_classify(0, err);
    int rc = qv_parse(b, n, p, f, err, errlen); char e[600]; uint32_t mended = 0;
    if (rc == VU_E_CORRUPT && n >= VCOL_HDR_FIRST && vcol_hdr_programs(b) && n >= hdr_first(b)) {      /* is only the end of the repair bytes damaged, or gone? The rest says itself where it ends */
        HdrBeside s; hdr_beside_get(b, &s); const uint64_t at = s.at, end = at + s.n;
        if (at <= n && end >= at && end <= n) { uint8_t *c = (uint8_t *)edit_xmalloc((size_t)end + 1); memcpy(c, b, (size_t)end); hdr_size_put(c, end); if (!qv_parse(c, end, p, f, e, sizeof e)) { rc = VU_OK; mended = 1; if (errlen) *err = 0; } free(c); }
    }
    if (rc == VU_E_CORRUPT || mended) {
        VuStage g; char *dir = NULL, name[60]; uint8_t r[8]; const WJBuf w = {b, n, n}; WJBuf now = {0}; uint8_t hash[32]; W5Lock l = {-1, -1};
        if (rc && !vos_dir(VOS_CONFIG, 1, &dir, e, sizeof e) && !v9_random_bytes(r, 8)) {      /* the folder of the settings: that of the file may not be writable */
            strcpy(name, "mend-"); qv_hex(r, 8, name + 5); char *q = vu_path(dir, name);
            if (!vu_stage_open(q, &g, e, sizeof e)) {
                const int fd = v9_open(g.tmp, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600); const int bad = fd < 0 || wall(fd, w.p, w.n, 0); if (fd >= 0) v9_close_fd(fd);
                uint8_t *c = !bad && !fec_process(g.tmp, 1, &mended, e, sizeof e) && mended ? vd_slurp(g.tmp, QV_ROOM, &n, e, sizeof e) : NULL;
                if (c && !qv_parse(c, n, p, f, e, sizeof e)) { rc = VU_OK; if (errlen) *err = 0; }
                free(c); vu_stage_abort(&g);
            }
            free(q);
        }
        free(dir);
        if (!rc) VCOL_LOG_WARN(VCOL_SUB_DB, "%s: %u damaged parts were repaired", p, mended);
        if (!rc && !ro && !lock_writers(p, 0, &l.mutex)) {           /* nobody writes it, and it is still the damaged one */
            uint64_t m = 0; uint8_t *again = vd_slurp(p, QV_ROOM, &m, e, sizeof e);
            if (again && m == w.n && !memcmp(again, w.p, (size_t)m)) { qv_bytes(f, &now, hash); if (!memcmp(hash, f->hash, 32)) (void)qv_put(p, &now, 0644, e, sizeof e); }
            free(again); free(now.p); w5box_unlock(&l);
        }
        vt_code = 0;
    }
    free(b);
    return rc;
}
/* The programs in b as those of data with the uid `uid`: a new file at tmp. The same programs, so they are approved when these are. What cannot be read, or is of the older form, stays as it is */
static int qv_moved(const uint8_t *b, uint64_t n, const uint8_t uid[VCOL_UID_LEN], const char *tmp, char *err, size_t errlen) {
    QvFile f; WJBuf w = {0}; uint8_t hash[32], is[32]; char e[600]; int rc = VU_OK, yes = 0; const int ours = !qv_parse(b, n, tmp, &f, e, sizeof e) && hdr_of_is(&f.of) && memcmp(f.of.uid, uid, VCOL_UID_LEN);
    if (ours) {
        yes = qv_trust(0, &f.of, f.hash, NULL, NULL, e, sizeof e) > 0; hdr_of_set(&f.of, uid); memset(f.own, 0, sizeof f.own); qv_bytes(&f, &w, hash);
        if (vcol_safe_programs(w.p, (size_t)w.n, is, e, sizeof e) || memcmp(is, hash, 32)) rc = vu_fail(err, errlen, VU_E_DATA, "the programs cannot go along: %s", e);
        else if (yes && qv_trust(1, &f.of, hash, NULL, NULL, e, sizeof e) < 0) yes = 0;
    }
    if (!rc) {
        const int fd = v9_open(tmp, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0644);
        if (fd < 0 || wall(fd, ours ? w.p : b, ours ? w.n : n, 0)) rc = VU_SYS(tmp);
        if (fd >= 0) v9_close_fd(fd);
        if (!rc && ours && fec_add_kept(tmp, QV_ECC, NULL, 0, NULL, err, errlen)) rc = vu_classify(0, err);
    }
    if (!rc && yes) qv_note(f.of.id, &w);
    vt_code = rc; free(w.p); qv_free(&f); return rc;
}
/* the programs go with a copy of the data file. what 0: only look whether one stands in the way */
static int qv_copy(const char *from, const char *to, int what, char *err, size_t errlen) {
    char *a = qv_path(from), *b = qv_path(to); V9Stat st; uint64_t n = 0; int rc = VU_OK; uint8_t *p; HdrOf of;
    if (!v9_stat(a, &st)) {
        if (!what) { if (!v9_stat(b, &st)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: this file exists", b); }
        else if (!v9_stat(b, &st)) rc = VU_OK;                       /* a copy that keeps the uid, as in dv_copy */
        else if (!(p = vd_slurp(a, QV_ROOM, &n, err, errlen))) rc = vu_classify(0, err);
        else {
            VuStage g; memset(&of, 0, sizeof of); if (!hdr_of_path(to, &of)) memset(&of, 0, sizeof of);
            if (!(rc = vu_stage_open(b, &g, err, errlen))) {
                if (hdr_of_is(&of)) rc = qv_moved(p, n, of.uid, g.tmp, err, errlen);
                else { const int fd = v9_open(g.tmp, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0644); if (fd < 0 || wall(fd, p, n, 0)) rc = VU_SYS(g.tmp); if (fd >= 0) v9_close_fd(fd); }
                if (rc) vu_stage_abort(&g); else rc = vu_commit(&g, VU_CREATE, NULL, 1, err, errlen);
            }
            free(p);
        }
    }
    free(a); free(b);
    return rc;
}
/* the id of a .qvcol that came alone: a new data file is made for it. One whose objects belong to tables cannot: these tables are gone, and new ones would get their numbers */
static int qv_only(const char *path, HdrOf *of, char *err, size_t errlen) {
    QvFile f; int rc = qv_read(path, 1, &f, err, errlen); if (rc) return rc;
    for (uint32_t k = 0; k < f.n && !rc; k++) if (f.o[k].tab != VR_NONE || f.o[k].kind == QV_GRANT) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s has %s '%s' for tables of its .vcol file, which is not there", path, qv_kind[f.o[k].kind], f.o[k].name);
    *of = f.of; qv_free(&f);
    return rc;
}
/* The new data file for it. It has a uid of its own, and these programs become its own */
static int qv_alone(const char *path, const char *data, const HdrOf *of, char *err, size_t errlen) {
    HdrOf is; uint64_t n = 0; VuStage g;
    if (!hdr_of_is(of)) vr_file_id = of->id;
    int rc = vdb_init(data, NULL, err, errlen); vr_file_id = NULL;
    if (rc == VU_E_EXISTS) return VU_OK;
    if (rc || !hdr_of_is(of) || !hdr_of_path(data, &is)) return rc;
    uint8_t *b = vd_slurp(path, QV_ROOM, &n, err, errlen); if (!b) return vu_classify(0, err);
    if (!(rc = vu_stage_open(path, &g, err, errlen))) { rc = qv_moved(b, n, is.uid, g.tmp, err, errlen); if (rc) vu_stage_abort(&g); else rc = vu_commit(&g, VU_REPLACE, NULL, 1, err, errlen); }
    free(b); return rc;
}
/* may this handle not change the .qvcol? A connection may not, but the page of the person who works here may; no program may over either of them */
static int qv_shut(const Vdb *d) { return d->no_files && (!d->page || d->frame); }
/* the programs of this file. have = 0: it has none */
static int qv_look(Vdb *d, QvCache **out, char *err, size_t errlen) {
    QvCache *c = (QvCache *)d->prog; if (!c) d->prog = c = (QvCache *)edit_xcalloc(sizeof *c);
    *out = c;
    if (c->runs || c->held || d->plain) return VU_OK;                           /* programs belong to a database */
    char *p = qv_path(d->file); V9Stat st; int rc = VU_OK, turn = 0;
again:
    if (v9_stat(p, &st)) {                                            /* Config.vcol is damaged: without a user the data can still be read (may_go lets nobody write). Who has rights there is not known, so no user gets in */
        c->lost = errno == EBADMSG; if (errno != ENOENT && !(c->lost && !d->user && !d->cap)) rc = VU_SYS(p); qv_free(&c->f); c->have = 0; free(p); return rc;
    }
    c->lost = 0;
    if (!c->have || c->size != (uint64_t)st.st_size || c->ino != (uint64_t)st.st_ino || c->mtime != vu_mtime_ns(&st)) {
        qv_free(&c->f); c->have = 0;
        if (!(rc = qv_read(p, d->o.read_only, &c->f, err, errlen))) { c->have = 1; c->trusted = 0; c->size = (uint64_t)st.st_size; c->ino = (uint64_t)st.st_ino; c->mtime = vu_mtime_ns(&st); }
    }
    if (!rc && !c->trusted) {
        const int fits = qv_fits(d, &c->f.of, err, errlen);
        if (fits < 0) rc = fits; else if (!fits) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: these programs belong to another database file", p);
        else { const int yes = qv_trust(0, &c->f.of, c->f.hash, NULL, NULL, err, errlen); if (yes < 0) rc = yes; else c->trusted = yes; }
    }
    if (!rc && !c->trusted && turn++ < 100) {                         /* somebody has put a newer one there since it was read, and taken the old one off the list */
        V9Stat now; if (v9_stat(p, &now) || now.st_ino != st.st_ino || now.st_size != st.st_size || vu_mtime_ns(&now) != vu_mtime_ns(&st)) goto again;
    }
    if (rc) { qv_free(&c->f); c->have = 0; }
    free(p);
    return rc;
}
static int qv_trusted(const QvCache *c, char *err, size_t errlen) {
    if (!c->have || c->trusted) return VU_OK;
    return vu_fail(err, errlen, VU_E_PERM, "the programs of this file were made elsewhere, or changed outside Vcol: nothing of them runs before they are approved on this computer. vcol-query programs FILE --approve shows them and asks");
}
static QvObj *qv_find(const QvFile *f, int kind, uint32_t db, const char *name) { for (uint32_t k = 0; k < f->n; k++) if (f->o[k].kind == kind && f->o[k].db == db && !(kind == QV_SHEET || kind == QV_TEXT ? strcmp(f->o[k].name, name) : strcasecmp(f->o[k].name, name))) return &f->o[k]; return NULL; }

/* one change of the file. put: this object comes, or takes the place of the one with its name (its parts stay the caller's); drop: this one goes. rev: the state the change was made from, < 0: whichever */
static int qv_may_run(Vdb *d, QvCache **c, char *err, size_t errlen) { const int rc = qv_look(d, c, err, errlen); return rc ? rc : qv_trusted(*c, err, errlen); }
/* the state that was approved last, for showing what changed since: a copy beside the list, only for looking at. 0: there is one */
static char *qv_seen_path(const uint8_t id[16], int make) { char *dir = NULL, e[300], n[60] = "approved-"; if (vos_dir(VOS_CONFIG, make, &dir, e, sizeof e)) return NULL; qv_hex(id, 16, n + 9); strcpy(n + 41, ".qvcol"); char *p = vu_path(dir, n); free(dir); return p; }
static int qv_seen(const uint8_t id[16], QvFile *f) {
    char e[600], *p = qv_seen_path(id, 0); V9Stat st; uint64_t n = 0; uint8_t *b = p && !v9_stat(p, &st) ? vd_slurp(p, QV_ROOM, &n, e, sizeof e) : NULL; int rc = b ? qv_parse(b, n, p, f, e, sizeof e) : -1;
    if (!rc && memcmp(f->of.id, id, 16)) { qv_free(f); rc = -1; }
    free(p); free(b);
    return rc;
}
static int qv_put(const char *p, const WJBuf *b, int mode, char *err, size_t errlen) {
    vt_saved++; VuStage g; int rc = vu_stage_open(p, &g, err, errlen); if (rc) return rc;
    const int fd = v9_open(g.tmp, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, mode);
    if (fd < 0 || wall(fd, b->p, b->n, 0)) rc = VU_SYS(g.tmp);
    if (fd >= 0) v9_close_fd(fd);
    if (!rc && fec_add_kept(g.tmp, QV_ECC, NULL, 0, NULL, err, errlen)) rc = vu_classify(0, err);
    if (rc) vu_stage_abort(&g); else rc = vu_commit(&g, VU_REPLACE, NULL, 1, err, errlen);
    return rc;
}
static void qv_note(const uint8_t id[16], const WJBuf *b) { char e[600], *p = qv_seen_path(id, 1); if (p) (void)qv_put(p, b, 0600, e, sizeof e); free(p); }      /* without it everything is shown as unknown */
/* lines "<database> f|p <rights> <name>" of the grants: they follow a new name, and go with what they are about */
static void qv_grants(QvFile *f, int kind, uint32_t db, const char *old, const char *now, char ***own, uint32_t *nown) {
    if (kind != QV_FUNCTION && kind != QV_PROCEDURE) return;
    char head[32]; snprintf(head, sizeof head, "%u %c ", db, kind == QV_FUNCTION ? 'f' : 'p'); const size_t nh = strlen(head), no = strlen(old);
    for (uint32_t k = 0; k < f->n; k++) {
        QvObj *x = &f->o[k]; if (x->kind != QV_GRANT) continue;
        WJBuf o = {0}; int hit = 0;
        for (const char *p = x->text; *p;) {
            const char *e = strchr(p, '\n'); const size_t w = e ? (size_t)(e - p) : strlen(p); const char *z = w > nh && !strncmp(p, head, nh) ? (const char *)memchr(p + nh, ' ', w - nh) : NULL;
            if (z && w - (size_t)(z + 1 - p) == no && !strncasecmp(z + 1, old, no)) { hit = 1; if (now) { wjb_put(&o, p, (uint64_t)(z + 1 - p)); vu_s(&o, now); vu_s(&o, "\n"); } } else { wjb_put(&o, p, w); vu_s(&o, "\n"); }
            p += w + (e != NULL);
        }
        if (!hit) { free(o.p); continue; }
        if (!o.n) { free(o.p); memmove(x, x + 1, (size_t)(f->o + f->n - x - 1) * sizeof *x); f->n--; k--; continue; }
        wjb_put(&o, "", 1); x->text = (char *)o.p; x->ntext = (uint32_t)(o.n - 1); *own = (char **)conv_xrealloc(*own, ((size_t)*nown + 1) * sizeof **own); (*own)[(*nown)++] = x->text;
    }
}
/* one change of the file, of one or more objects: all or none. put alone: it comes, or takes the place of the one with its name (its parts stay the caller's); drop alone: that one goes; both: put takes the place of drop */
typedef struct { const QvObj *put, *drop; int replace; } QvEdit;
/* f as the new state of the file, with its lock. was: hash of the one before, NULL: there was none */
static int qv_save(const char *p, QvFile *f, const HdrOf *was_of, const uint8_t *was, char *err, size_t errlen) {
    WJBuf b = {0}; uint8_t hash[32]; int rc = VU_OK; f->rev++; f->ms = vu_now_ms(); qv_bytes(f, &b, hash);
    if (b.n > QV_MAX) rc = vu_fail(err, errlen, VU_E_LIMIT, "all programs of a file together can have 64 MiB");
    if (!rc) { char why[500] = ""; uint8_t is[32]; if (vcol_safe_programs(b.p, (size_t)b.n, is, why, sizeof why) || memcmp(is, hash, 32)) rc = vu_fail(err, errlen, VU_E_DATA, "this cannot be saved: %s", *why ? why : "another digest"); }      /* what no reader would take is not written */
    if (!rc && (rc = qv_trust(1, &f->of, hash, NULL, NULL, err, errlen)) > 0) rc = VU_OK;      /* first: when the power goes in between, the old state is approved as well */
    if (!rc) rc = qv_put(p, &b, 0644, err, errlen);
    if (!rc) { if (was && qv_trust(2, &f->of, hash, was_of, was, err, errlen) < 0) err[0] = 0; qv_note(f->of.id, &b); }
    free(b.p);
    return rc;
}
static int qv_keep(QvCache *c, QvFile *f, const char *p, char *err, size_t errlen) {      /* f as the state that is collected */
    WJBuf b = {0}; uint8_t hash[32]; QvFile n; memset(&n, 0, sizeof n); qv_bytes(f, &b, hash);
    const int rc = b.n > QV_MAX ? vu_fail(err, errlen, VU_E_LIMIT, "all programs of a file together can have 64 MiB") : qv_parse(b.p, b.n, p, &n, err, errlen);
    if (!rc) { qv_free(&c->f); c->f = n; c->have = c->trusted = 1; c->held = 2; }
    free(b.p);
    return rc;
}
static int qv_edit(Vdb *d, const QvEdit *v, uint32_t nv, int64_t rev, char *err, size_t errlen) {
    if (d->o.read_only) return vd_only_read(d, err, errlen);
    if (d->prog && ((QvCache *)d->prog)->runs) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "a program cannot change programs");
    QvCache *c; char *p = qv_path(d->file), **own = NULL; uint32_t nown = 0; W5Lock l = {-1, -1}; const int held = d->prog && ((QvCache *)d->prog)->held; QvFile f; memset(&f, 0, sizeof f);
    int rc = held ? VU_OK : vcf_lock(p, &l, err, errlen); if (!rc) rc = qv_may_run(d, &c, err, errlen);
    if (!rc && rev >= 0 && (uint64_t)rev != (c->have ? c->f.rev : 0)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "the programs were changed meanwhile: they are at revision %llu, not %lld", VU_U(c->have ? c->f.rev : 0), (long long)rev);
    if (!rc) {
        if (c->have) f = c->f;
        rc = qv_of(d, &f.of, err, errlen);                            /* also those in the older form: they are about this data, that was looked at */
        f.o = (QvObj *)edit_xcalloc(((size_t)f.n + nv + 1) * sizeof *f.o); if (c->have) memcpy(f.o, c->f.o, c->f.n * sizeof *f.o);
    }
    for (uint32_t k = 0; k < nv && !rc; k++) {
        const QvObj *put = v[k].put, *drop = v[k].drop, *z = drop ? drop : put; QvObj *x = qv_find(&f, z->kind, z->db, z->name), *y;
        if (drop && !x) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no %s '%s'", qv_kind[z->kind], z->name);
        else if (drop && put) { if ((y = qv_find(&f, put->kind, put->db, put->name)) && y != x) rc = vu_fail(err, errlen, VU_E_EXISTS, "there is a %s '%s' already", qv_kind[put->kind], put->name); else { *x = *put; if (strcmp(drop->name, put->name)) qv_grants(&f, put->kind, put->db, drop->name, put->name, &own, &nown); } }
        else if (drop) { memmove(x, x + 1, (size_t)(f.o + f.n - x - 1) * sizeof *x); f.n--; qv_grants(&f, drop->kind, drop->db, drop->name, NULL, &own, &nown); }
        else if (x && !v[k].replace) rc = vu_fail(err, errlen, VU_E_EXISTS, "there is a %s '%s' already: CREATE OR REPLACE takes its place", qv_kind[z->kind], z->name);
        else if (x) *x = *put; else f.o[f.n++] = *put;
    }
    if (!rc) rc = held ? qv_keep(c, &f, p, err, errlen) : qv_save(p, &f, &c->f.of, c->have ? c->f.hash : NULL, err, errlen);
    for (uint32_t k = 0; k < nown; k++) free(own[k]);
    free(own); free(f.o); free(p); if (!held) w5box_unlock(&l);
    return rc;
}
static int qv_change(Vdb *d, const QvObj *put, const QvObj *drop, int replace, int64_t rev, char *err, size_t errlen) { const QvEdit e = {put, drop, replace}; return qv_edit(d, &e, 1, rev, err, errlen); }
static void qv_say(const QvObj *o, const char *db, const char *tab, int text, WJBuf *w) {
    vu_f(w, "{\"kind\":\"%s\",\"name\":", o->kind < QV_KINDS && o->kind ? qv_kind[o->kind] : "unknown"); vu_q(w, o->name); vu_s(w, ",\"database\":"); if (db) vu_q(w, db); else vu_s(w, "null"); vu_s(w, ",\"table\":"); if (tab) vu_q(w, tab); else vu_s(w, "null");
    vu_f(w, ",\"off\":%s", o->flags & 1 ? "true" : "false"); if (text) { vu_s(w, ",\"text\":"); if (o->kind == QV_USER) vu_s(w, "null"); else vu_q(w, o->text); } vu_s(w, "}");
}
/* {"revision","approved","hash","objects":[{"kind","name","database","table","off","text"}]} */
int vdb_code_list(Vdb *d, int text, WJBuf *o, char *err, size_t errlen) {
    VD_BEGIN(d); QvCache *c; int rc = rg_need(d, NULL, NULL, text || !rg_sees_all(d) ? RG_GRANT : RG_ANY, err, errlen); if (rc || (rc = qv_look(d, &c, err, errlen))) return rc;
    if (c->lost) return vu_fail(err, errlen, VU_E_CORRUPT, "%s", vcf_text);      /* names of programs and of their tables: only for who may see all tables */
    VReg *r = vd_look(d, err, errlen); if (!r) return vu_classify(0, err);
    char h[65] = ""; if (c->have) qv_hex(c->f.hash, 32, h);
    vu_f(o, "{\"revision\":%llu,\"approved\":%s,\"hash\":\"%s\",\"objects\":[", VU_U(c->have ? c->f.rev : 0), !c->have || c->trusted ? "true" : "false", h);
    for (uint32_t k = 0; c->have && k < c->f.n; k++) {
        const QvObj *x = &c->f.o[k]; const char *db = NULL, *tab = NULL; char e[8];
        VrDb *b = x->db != VR_NONE ? vr_find_db_no(r, x->db) : NULL; if (b && !vr_db_in(r, b, e, sizeof e)) { db = b->name; VrTab *t = x->tab != VR_NONE ? vr_find_no(b, x->tab) : NULL; if (t && !vr_head(r, t, e, sizeof e)) tab = t->name; }
        if (k) vu_s(o, ",");
        qv_say(x, db, tab, text, o);
        if (text) { o->n--; vu_s(o, ",\"head\":"); tl_saved(&c->f.o[k], o); vu_s(o, "}"); }
    }
    vu_s(o, "]}"); vr_free(r);
    return VU_OK;
}
/* hash: of the state that the user has seen (vdb_code_list): another one is not approved unseen */
int vdb_code_approve(Vdb *d, const char *hash, char *err, size_t errlen) {
    VD_BEGIN(d); QvCache *c; char h[65]; int rc = rg_need(d, NULL, NULL, RG_GRANT, err, errlen); if (rc || (rc = qv_look(d, &c, err, errlen))) return rc;
    if (!c->have) return vu_fail(err, errlen, VU_E_NOTFOUND, "this file has no programs");
    qv_hex(c->f.hash, 32, h);
    if (!hash || strcmp(h, hash)) return vu_fail(err, errlen, VU_E_CONFLICT, "the programs are not those that were shown: look again");
    rc = qv_trust(1, &c->f.of, c->f.hash, NULL, NULL, err, errlen); if (rc > 0) { WJBuf b = {0}; uint8_t now[32]; rc = VU_OK; c->trusted = 1; qv_bytes(&c->f, &b, now); if (!memcmp(now, c->f.hash, 32)) qv_note(c->f.of.id, &b); free(b.p); }
    return rc;
}
