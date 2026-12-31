/* perms.c: see perms.h. Part of vcol.c, which includes it after utils/versioning; the check itself is may_go in utils/os/os.c, because every writer needs it. */
#include "perms.h"

static const struct { const char *name; uint8_t bits; } prm_names[] = {
    {"all", VCOL_MAY_ALL}, {"readonly", VCOL_MAY_FROZEN}, {"append-only", VCOL_MAY_READ | VCOL_MAY_WRITE | VCOL_MAY_APPEND}, {"no-delete", VCOL_MAY_ALL & ~VCOL_MAY_DELETE},
    {"inbox", VCOL_MAY_WRITE | VCOL_MAY_APPEND}, {"locked", 0}};

void vcol_perms_text(uint8_t bits, char out[9]) { may_letters(bits, out); }
const char *vcol_perms_name(uint8_t bits) {
    for (size_t k = 0; k < sizeof prm_names / sizeof *prm_names; k++) if (prm_names[k].bits == bits) return prm_names[k].name;
    return NULL;
}
int vcol_perms_parse(const char *text, uint8_t *bits, char *err, size_t errlen) {
    VU_ERR;
    if (!text || !bits) return vu_fail(err, errlen, VU_E_ARG, "which permissions?");
    for (size_t k = 0; k < sizeof prm_names / sizeof *prm_names; k++) if (!strcmp(prm_names[k].name, text)) { *bits = prm_names[k].bits; return VU_OK; }
    uint8_t b = 0;
    for (const char *p = text; *p; p++) {
        const char *at = strchr(may_abc, *p);
        if (at) b |= (uint8_t)(1u << (at - may_abc));
        else if (*p != '-') return vu_fail(err, errlen, VU_E_ARG, "'%s': permissions are letters out of %s, or all, readonly, append-only, no-delete, inbox, locked", text, may_abc);
    }
    *bits = b;
    return VU_OK;
}
void vcol_perms_look(int more) { perm_look += more; }

/* ================================================================ one file */

static int prm_signed(int fd) {                                       /* 1: a signature stands behind its content */
    V9Stat st;
    uint8_t t[8];
    if (v9_fstat(fd, &st)) return 0;
    const uint64_t end = w5_content_end_fd(fd, (uint64_t)st.st_size);
    return end > VCOL_HDR_LEAST && !hdr_rd(fd, t, 8, end - 8) && !memcmp(t, "5GIS5GIS", 8);
}
static int prm_read(const char *file, VcolPerms *o, uint8_t h[HDR_READ], char *err, size_t errlen) {
    const int fd = v9_open(file, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return VU_SYS(file);
    const int is = hdr_get(fd, h);
    int rc = is < 0 ? VU_SYS(file) : is ? VU_OK : vu_fail(err, errlen, VU_E_CORRUPT, "%s: no Vcol file", file);
    if (!rc) {
        memset(o, 0, sizeof *o);
        o->bits = h[VCOL_OFF_MAY]; o->inner = !(h[VCOL_OFF_STATE] & VCOL_S_NO_INNER); o->files = 1;
        o->signed_ = prm_signed(fd);
        V9Stat st;
        if (!v9_fstat(fd, &st)) { const uint64_t end = w5_fec_logical_end_fd(fd, (uint64_t)st.st_size); o->sealed = w5_seal_start_fd(fd, end) != end; }
    }
    v9_close_fd(fd);
    return rc;
}
/* changed first bytes into the file. Repair bytes cover them: they are made again */
static int prm_store(const char *file, int fd, uint8_t h[HDR_READ], int id, char *err, size_t errlen) {
    const uint8_t pct = h[VCOL_OFF_FLAGS] & VCOL_F_DB ? 0 : w5_fec_pct(file);
    if (hdr_store(fd, h, id)) return errno == EINVAL ? vu_fail(err, errlen, VU_E_CORRUPT, "%s: a damaged header", file) : VU_SYS(file);
    if (pct && fec_add_held(file, pct, err, errlen)) { const int c = vu_classify(0, err); return c ? c : VU_E_IO; }
    return VU_OK;
}
/* The bits of a file that nobody else knows yet: a new version, or a copy that comes out of one. What is sealed or signed stays as it is: that says more than these bits */
static int hdr_perms_put(const char *path, uint8_t perms, char *err, size_t errlen) {
    uint8_t h[HDR_READ];
    VcolPerms p;
    int rc = prm_read(path, &p, h, err, errlen);
    if (rc || p.bits == perms || p.sealed || p.signed_) return rc;
    const int fd = v9_open(path, (O_RDWR | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return VU_SYS(path);
    h[VCOL_OFF_MAY] = perms;
    rc = prm_store(path, fd, h, 0, err, errlen);
    v9_close_fd(fd);
    return rc;
}
/* the id in the block of a new version file, which nobody else knows yet */
static int hdr_id_put(const char *path, const uint8_t id[VCOL_PART_ID_LEN], char *err, size_t errlen) {
    uint8_t h[HDR_READ];
    const int fd = v9_open(path, (O_RDWR | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return VU_SYS(path);
    const int is = hdr_get(fd, h);
    int rc = is < 0 ? VU_SYS(path) : is && vcol_hdr_placed(h) ? VU_OK : vu_fail(err, errlen, VU_E_CORRUPT, "%s: no version file", path);
    if (!rc) { memcpy(h + vcol_hdr_id_at(h), id, VCOL_PART_ID_LEN); rc = prm_store(path, fd, h, 1, err, errlen); }
    v9_close_fd(fd);
    return rc;
}

/* 1: a file with repair bytes that has damage now. New repair bytes over it would make the damage last */
static int id_hurt(const char *path) {
    uint8_t h[HDR_READ]; uint32_t n = 0; char e[300]; const int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY), is = fd < 0 ? 0 : hdr_get(fd, h); if (fd >= 0) v9_close_fd(fd);
    return is == 1 && !(h[VCOL_OFF_FLAGS] & VCOL_F_DB) && w5_fec_pct(path) && (fec_process(path, 0, &n, e, sizeof e) || n);
}
static int id_give(const char *src, const char *tmp, int set, char *err, size_t errlen);
/* The copy at tmp of the file src, which nobody else knows yet, gets a uid of its own. One that has none, or that is sealed, signed or damaged, stays as it is. So does a file of a set of partitions:
 * the next writer of the set sees by its uid that it is a copy, and gives it one of its own (utils/partitions) */
static int id_other(const char *src, const char *tmp, char *err, size_t errlen) { return id_give(src, tmp, 0, err, errlen); }
static int id_give(const char *src, const char *tmp, int set, char *err, size_t errlen) {
    uint8_t h[HDR_READ], d[32]; VcolPerms p; char e[300]; V9Stat st;
    if (prm_read(tmp, &p, h, e, sizeof e)) { vt_code = 0; return VU_OK; }      /* not one of ours, or its header is damaged: a copy of it as it is */
    if (!vcol_hdr_ident(h) || (!set && vcol_hdr_placed(h)) || p.sealed || p.signed_ || id_hurt(tmp)) { vt_code = 0; return VU_OK; }
    { char *sig = vu_join(src, ".sig"); const int is = !v9_stat(sig, &st); free(sig); if (is) return VU_OK; }
    const int fd = v9_open(tmp, (O_RDWR | O_CLOEXEC) | O_BINARY); if (fd < 0) return VU_SYS(tmp);
    int rc = hdr_sum(fd, h, d) || vcol_uid_new(d, h + VCOL_OFF_UID) ? VU_SYS(tmp) : VU_OK;
    if (!rc) rc = prm_store(tmp, fd, h, 1, err, errlen);
    v9_close_fd(fd);
    return rc;
}
/* are both in one folder? Then they share one Config.vcol */
static int id_beside(const char *a, const char *b) {
    char *p = vcf_of(a), *q = vcf_of(b); p[strlen(p) - (sizeof VCF_NAME - 1)] = 0; q[strlen(q) - (sizeof VCF_NAME - 1)] = 0; V9Stat x, y;
    const int is = !strcmp(p, q) || (!v9_stat(*p ? p : ".", &x) && !v9_stat(*q ? q : ".", &y) && x.st_ino == y.st_ino && x.st_dev == y.st_dev && x.st_ino); free(p); free(q); return is;
}

/* A copy becomes a file of its own: a new uid, everything else stays. What belongs to it in the Config.vcol beside it is copied, first the uid, then that. Not a sealed or a signed file: what was said about
 * it speaks about this uid as well */
static int id_new(const char *path, char *err, size_t errlen) {
    uint8_t h[HDR_READ], was[VCOL_UID_LEN], d[32]; VcolPerms p; W5Lock l;
    int rc = vfi_is(path) ? vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: it lies in another file", path) : prm_read(path, &p, h, err, errlen);
    if (rc) return rc;
    if (!vcol_hdr_ident(h)) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: a file without a uid. It gets one when all of it is written anew (vcol compact)", path);
    if (vcol_hdr_placed(h)) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: %s, and is known there by its uid", path, h[VCOL_OFF_STATE] & VCOL_S_VERSION ? "it is a version" : "a file of a set of partitions");
    if (p.sealed || p.signed_) return vu_fail(err, errlen, VU_E_PERM, "%s: it is %s. Take that off first", path, p.sealed ? "sealed" : "signed");
    { char *sig = vu_join(path, ".sig"); V9Stat st; const int is = !v9_stat(sig, &st); free(sig); if (is) return vu_fail(err, errlen, VU_E_PERM, "%s: it is signed (%s.sig). Take that off first", path, vcf_last(path)); }
    if (id_hurt(path)) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: it is damaged. Repair it first (vcol repair)", path);
    const int db = vr_is(path);
    if (db) rc = vt_take_lock(path, &l, err, errlen);
    else if (box_lock_ms(path, &l, LOCK_MS, err, errlen)) { rc = vu_classify(0, err); if (!rc) rc = VU_E_BUSY; }
    if (rc) return rc;
    const int fd = v9_open(path, (O_RDWR | O_CLOEXEC) | O_BINARY), is = fd < 0 ? -1 : hdr_get(fd, h);
    rc = is < 0 ? VU_SYS(path) : is && vcol_hdr_ident(h) ? VU_OK : vu_fail(err, errlen, VU_E_CORRUPT, "%s: no Vcol file", path);
    memcpy(was, h + VCOL_OFF_UID, VCOL_UID_LEN);
    if (!rc && (hdr_sum(fd, h, d) || vcol_uid_new(d, h + VCOL_OFF_UID))) rc = VU_SYS(path);      /* the first hash: what the header was when this file began */
    if (!rc) { perm_pass++; rc = prm_store(path, fd, h, 1, err, errlen); perm_pass--; }
    if (fd >= 0) v9_close_fd(fd);
    w5box_unlock(&l);
    if (!rc) { char *cfg = vcf_of(path); vt_code = 0; if (vcf_share(cfg, was, path)) rc = VU_SYS(cfg); else vt_code = 0; free(cfg); }
    if (vlog_audit_on()) vaud_call("file.uid", VCOL_SUB_UTILS, path, 0, rc);
    return rc;
}

/* the versions inside: none may be there when no more are to be made. drop: they go */
static int prm_inner_of(const char *path, int drop, char *err, size_t errlen) {
    W5VersionInfo *v = NULL;
    uint32_t n = 0;
    if (w5_versions(path, &v, &n, err, errlen)) { const int c = vu_classify(0, err); return c ? c : VU_E_CORRUPT; }
    w5_versions_free(v, n);
    if (!n) return VU_OK;
    if (!drop) return vu_fail(err, errlen, VU_E_CONFLICT, "%u versions are kept inside the file: vcol perms --internal off --drop-versions removes them", n);
    W5Write w;
    w5_write_defaults(&w);
    w.purge = W5_PURGE_NOW;
    if (w5_versions_drop(path, UINT64_MAX, &w, err, errlen)) { const int c = vu_classify(0, err); return c ? c : VU_E_IO; }
    return VU_OK;
}
static int prm_inner(const char *file, int db, int drop, char *err, size_t errlen) {
    if (!db) return prm_inner_of(file, drop, err, errlen);
    VReg *r = vr_look(file, err, errlen);
    int rc = r ? VU_OK : vu_classify(0, err);
    for (uint32_t k = 0; !rc && k < r->ndb; k++) {
        VrDb *b = &r->db[k];
        if ((rc = vr_db_in(r, b, err, errlen))) break;
        for (uint32_t q = 0; q < b->nt && !rc; q++) {
            if (!b->t[q].nseg) continue;
            if (vr_head(r, &b->t[q], err, errlen)) { rc = vu_classify(0, err); break; }
            char *a = vdb_address(file, b->name, b->t[q].name);
            rc = prm_inner_of(a, drop, err, errlen);
            free(a);
        }
    }
    if (r) vr_free(r);
    return rc;
}

static uint8_t prm_bits(uint8_t was, const VcolPermsNew *o) { return (uint8_t)(((o->flags & VCOL_PERMS_SET ? o->set : was) | o->allow) & ~o->deny); }
/* can it be done? Nothing is changed yet */
static int prm_can(const char *file, const VcolPermsNew *o, char *err, size_t errlen) {
    uint8_t h[HDR_READ];
    VcolPerms p;
    int rc = prm_read(file, &p, h, err, errlen);
    if (rc) return rc;
    if (p.bits == prm_bits(p.bits, o) && (!o->inner || p.inner == (o->inner > 0))) return VU_OK;
    if (vr_is(file) && (rc = vrep_may_write(file, err, errlen))) return rc;      /* a replica gets them from its primary */
    if (h[VCOL_OFF_STATE] & VCOL_S_VERSION) return vu_fail(err, errlen, VU_E_PERM, "%s: a version of a family never changes, and neither does what may be done with it", file);
    if (p.sealed) return vu_fail(err, errlen, VU_E_PERM, SEAL_SAYS, file);
    if (hdr_enc(h)) return vu_fail(err, errlen, VU_E_PERM, "%s: it is encrypted, and its first bytes are part of what the key proves: decrypt it first", file);
    if (p.signed_ && !(o->flags & VCOL_PERMS_UNSIGN)) return vu_fail(err, errlen, VU_E_PERM, "%s: signed, and the signature covers the permissions: --unsign takes it off", file);
    return VU_OK;
}
static int prm_file(const char *file, const VcolPermsNew *o, char *err, size_t errlen) {
    uint8_t h[HDR_READ];
    VcolPerms p;
    int rc = prm_can(file, o, err, errlen);
    if (rc || (rc = prm_read(file, &p, h, err, errlen))) return rc;
    const uint8_t to = prm_bits(p.bits, o);
    if (p.bits == to && (!o->inner || p.inner == (o->inner > 0))) return VU_OK;
    const int db = vr_is(file);
    perm_pass++;                                                      /* what is done here must work whatever the bits say now */
    if (p.signed_ && w5_sign_remove(file, err, errlen)) { rc = vu_classify(0, err); if (!rc) rc = VU_E_IO; }
    if (!rc && o->inner < 0) rc = prm_inner(file, db, (o->flags & VCOL_PERMS_DROP) != 0, err, errlen);
    if (!rc && p.bits & VCOL_MAY_WRITE && !(to & VCOL_MAY_WRITE) && !(o->flags & VCOL_PERMS_NOW)) {      /* later nobody could take them out */
        rc = cln_waits(file, err, errlen);
        if (rc > 0) rc = cln_file(file, err, errlen);
    }
    if (!rc) {
        W5Lock l;
        if (db) rc = vt_take_lock(file, &l, err, errlen);
        else if (box_lock_ms(file, &l, LOCK_MS, err, errlen)) { rc = vu_classify(0, err); if (!rc) rc = VU_E_BUSY; }
        if (!rc) {
            const int fd = v9_open(file, (O_RDWR | O_CLOEXEC) | O_BINARY), is = fd < 0 ? -1 : hdr_get(fd, h);
            rc = is < 0 ? VU_SYS(file) : is ? VU_OK : vu_fail(err, errlen, VU_E_CORRUPT, "%s: no Vcol file", file);
            if (!rc) {
                h[VCOL_OFF_MAY] = prm_bits(h[VCOL_OFF_MAY], o);
                if (o->inner) h[VCOL_OFF_STATE] = (uint8_t)(o->inner > 0 ? h[VCOL_OFF_STATE] & ~VCOL_S_NO_INNER : h[VCOL_OFF_STATE] | VCOL_S_NO_INNER);
                rc = prm_store(file, fd, h, 0, err, errlen);
            }
            if (fd >= 0) v9_close_fd(fd);
            w5box_unlock(&l);
        }
    }
    perm_pass--;
    if (vlog_audit_on()) vaud_call("file.permissions", VCOL_SUB_UTILS, file, 0, rc);
    return rc;
}

/* ================================================================ files, tables, sets */

typedef struct { char **p; uint64_t n; char *own; VptSet *set; } PrmFiles;
static void prm_files_free(PrmFiles *f) { free(f->p); free(f->own); if (f->set) vpt_close(f->set); memset(f, 0, sizeof *f); }
static int prm_files(const char *path, int all, PrmFiles *f, char *err, size_t errlen) {
    memset(f, 0, sizeof *f);
    if (!path || !*path) return vu_fail(err, errlen, VU_E_ARG, "which file?");
    if (plk_is_name(path)) {
        int rc = vpt_open(path, NULL, &f->set, err, errlen);
        if (rc) return rc;
        const PlkFile *r = vpt_frows(f->set, NULL);
        f->p = (char **)box_xcalloc(((size_t)f->set->nf + 1) * sizeof *f->p);
        for (uint64_t k = 0; k < f->set->nf; k++) {
            if (r[k].flags & PLK_FILE_REMOVED) continue;
            if (f->set->f[k].state == VPT_F_GOOD && f->set->f[k].path) { f->p[f->n++] = f->set->f[k].path; continue; }
            if (all) { rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s: file %llu of the set is not there, or not in the state that the set knows", path, (unsigned long long)k); prm_files_free(f); return rc; }
        }
        return VU_OK;
    }
    char *v = vvr_hook_file(path);
    if (v) { free(v); return vu_fail(err, errlen, VU_E_ARG, "%s: a version of a family: the working file of its branch has the permissions (vcol ver FILE path BRANCH)", path); }
    f->own = vt_is(path) ? vt_file(path) : v9_strdup(path);
    f->p = (char **)box_xcalloc(sizeof *f->p);
    f->p[0] = f->own; f->n = 1;
    return VU_OK;
}
static int prm_get(const PrmFiles *f, VcolPerms *out, char *err, size_t errlen) {
    int rc = VU_OK;
    uint8_t h[HDR_READ], first = 0;
    VcolPerms all = {VCOL_MAY_ALL, 1, 0, 0, 0, 0};
    for (uint64_t k = 0; k < f->n && !rc; k++) {
        VcolPerms p;
        if ((rc = prm_read(f->p[k], &p, h, err, errlen))) break;
        if (!k) first = p.bits;
        all.bits &= p.bits; all.inner &= p.inner; all.signed_ |= p.signed_; all.sealed |= p.sealed; all.files++;
        all.differ += p.bits != first;
    }
    if (!rc) *out = all;
    return rc;
}
int vcol_perms_get(const char *path, VcolPerms *out, char *err, size_t errlen) {
    VU_ERR;
    PrmFiles f;
    int rc = out ? prm_files(path, 0, &f, err, errlen) : vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    if (rc) return rc;
    rc = prm_get(&f, out, err, errlen);
    prm_files_free(&f);
    return rc;
}
int vcol_perms_change(const char *path, const VcolPermsNew *o, VcolPerms *out, char *err, size_t errlen) {
    VU_ERR;
    PrmFiles f;
    W5Lock l = {.fd = -1, .mutex = -1};
    if (!o || o->flags & ~(VCOL_PERMS_SET | VCOL_PERMS_NOW | VCOL_PERMS_UNSIGN | VCOL_PERMS_DROP) || o->allow & o->deny) return vu_fail(err, errlen, VU_E_ARG, "the same thing cannot be allowed and denied");
    if (path && plk_is_name(path) && lock_name(path, &l, err, errlen)) { const int c = vu_classify(errno, err); return c ? c : VU_E_BUSY; }      /* no writer of the set meanwhile */
    int rc = prm_files(path, 1, &f, err, errlen);
    if (!rc) {
        for (uint64_t k = 0; k < f.n && !rc; k++) rc = prm_can(f.p[k], o, err, errlen);      /* all or none, as far as can be known before */
        for (uint64_t k = 0; k < f.n && !rc; k++) rc = prm_file(f.p[k], o, err, errlen);
        if (!rc && out) rc = prm_get(&f, out, err, errlen);
        prm_files_free(&f);
    }
    if (l.mutex >= 0) w5box_unlock(&l);
    return rc;
}
int vcol_perms_set(const char *path, uint8_t bits, int flags, char *err, size_t errlen) {
    const VcolPermsNew o = {flags | VCOL_PERMS_SET, bits, 0, 0, 0};
    return vcol_perms_change(path, &o, NULL, err, errlen);
}

int vcol_may(const char *path, uint32_t need, char *err, size_t errlen) {
    VU_ERR;
    if (!path) return vu_fail(err, errlen, VU_E_ARG, "which file?");
    if (!plk_is_name(path)) return may_go(path, need, err, errlen) ? VU_E_PERM : VU_OK;
    PrmFiles f;
    int rc = prm_files(path, 0, &f, err, errlen);
    if (rc) return rc;
    for (uint64_t k = 0; k < f.n && !rc; k++) if (may_go(f.p[k], need, err, errlen)) rc = VU_E_PERM;
    prm_files_free(&f);
    return rc;
}
void w5_change_lepton(W5Write *w, int on) { if (w) w->lepton = on != 0; }
int w5_change_more(W5Write *w, int new_names, const char *permissions, int no_inner, char *err, size_t errlen) {
    uint8_t bits = 255;
    w->new_names = new_names != 0;
    if (permissions) { const int rc = vcol_perms_parse(permissions, &bits, err, errlen); if (rc) return rc; }
    w->permissions = permissions || no_inner ? 256u + bits + (no_inner ? 512u : 0u) : 0;
    return VU_OK;
}
