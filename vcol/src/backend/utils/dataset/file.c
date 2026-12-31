/* file.c: the bytes of <name>.dvcol: reading, repairing, writing, going along. vcol.c includes it behind db/db.c, whose file of programs is made the same way (db/code/file.c). Layout: SPEC-DVCOL 2 */
#include "dataset.h"

enum { DV_DATASET = 1, DV_TABLE, DV_LINK, DV_SUMMARY, DV_INPUT, DV_SHEET, DV_PAGE, DV_KINDS };
static const char *const dv_kind[DV_KINDS] = {"", "dataset", "table", "link", "summary", "input", "sheet", "page"};
static const char *const av_kind[] = {"", "archive", "entry", "view", "adding", "search"}, *const bv_kind[] = {"", "versions", "version", "branch", "compare", "keep", "view"}, *const fv_kind[] = {"", "files", "path", "view", "search", "mount"};
/* The files with this form. The first is this module, the others are utils/notes. kinds: how many words kind has */
typedef struct { const char *end; uint8_t sort, vcf, kinds; const char *const *kind; } DvSort;
static const DvSort dv_sorts[] = {{".dvcol", VCOL_SORT_DATASET, VCF_DV, DV_KINDS, dv_kind}, {".avcol", VCOL_SORT_ARCHIVE, VCF_AV, 6, av_kind}, {".vvcol", VCOL_SORT_BRANCHES, VCF_BV, 7, bv_kind}, {".fvcol", VCOL_SORT_FILES, VCF_FV, 6, fv_kind}};
enum { DV_SORTS = 4 };
typedef struct { uint8_t kind, form; uint32_t no, tab, nname, ntext; char *name, *text; } DvObj;      /* tab: its table in the data, VR_NONE: none */
typedef struct { HdrOf of; uint8_t sort /* 0: a .dvcol */, own[VCOL_UID_LEN], hash[32]; uint64_t rev, next; int64_t ms; int have, newer; uint32_t n; DvObj *o; } DvFile;      /* newer: has objects that only a later release knows */
#define DV_MAX (16u << 20)
#define DV_ROOM (DV_MAX + DV_MAX / 4 + 65536u)                         /* with its repair bytes */
#define DV_ENTRY 64u
#define DV_OBJECTS 10000u
#define DV_TEXT (1u << 20)

static void dv_free(DvFile *f) { for (uint32_t k = 0; k < f->n; k++) { free(f->o[k].name); free(f->o[k].text); } free(f->o); memset(f, 0, sizeof *f); }
static char *dv_side(const char *file, int k) { const size_t n = strlen(file); char *p = (char *)edit_xmalloc(n + 8); memcpy(p, file, n + 1); strcpy(p + (n > 5 && !strcmp(file + n - 5, ".vcol") ? n - 5 : n), dv_sorts[k].end); return p; }
static char *dv_path(const char *file) { return dv_side(file, 0); }
static const DvSort *dv_sort(const char *p) { const size_t n = strlen(p); for (int k = 1; n > 6 && k < DV_SORTS; k++) if (!strcmp(p + n - 6, dv_sorts[k].end)) return &dv_sorts[k]; return dv_sorts; }

/* The bytes -> f. The reader in Rust (_safe/src/dataset.rs) goes through all of them first: nothing here looks at a file that it refuses. The sums below are done again all the same */
static int dv_parse(const uint8_t *b, uint64_t n, const char *path, DvFile *f, char *err, size_t errlen) {
    char why[500] = ""; memset(f, 0, sizeof *f); const int is = vcol_safe_dataset(b, (size_t)n, f->hash, why, sizeof why);
    if (is < 0) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: %s", path, why);
    HdrBeside s; hdr_beside_get(b, &s); f->of = s.of; memcpy(f->own, s.own, sizeof f->own); f->rev = s.rev; f->ms = s.ms; f->next = hdr_g64(b + VCOL_OFF_COLS); f->newer = is; f->have = 1; f->sort = b[VCOL_OFF_SORT];
    const uint64_t first = hdr_first(b), m = hdr_g64(b + VCOL_OFF_ROWS), at = s.at, end = at + s.n;
    if (m > DV_OBJECTS || at != first + m * DV_ENTRY || end < at || end > n) goto bad;
    f->o = (DvObj *)edit_xcalloc(((size_t)m + 1) * sizeof *f->o);
    for (uint64_t k = 0; k < m; k++) {
        const uint8_t *p = b + first + k * DV_ENTRY; DvObj *o = &f->o[f->n]; const uint64_t a = box_g32(p + 12), t = box_g32(p + 16), to = hdr_g64(p + 24);
        if (to < at || to > end || a + t > end - to) goto bad;
        o->kind = p[0]; o->form = p[1]; o->no = box_g32(p + 4); o->tab = box_g32(p + 8); o->nname = (uint32_t)a; o->ntext = (uint32_t)t;
        o->name = vu_dup((const char *)b + to, a); o->text = vu_dup((const char *)b + to + a, t); f->n++;
    }
    return VU_OK;
bad:
    dv_free(f);
    return vu_fail(err, errlen, VU_E_CORRUPT, "%s: damaged, an object does not fit into the file", path);
}
/* the bytes of the file p: of the sort that its name says */
static int dv_parse_at(const uint8_t *b, uint64_t n, const char *p, DvFile *f, char *err, size_t errlen) {
    const int rc = dv_parse(b, n, p, f, err, errlen); if (rc || f->sort == dv_sort(p)->sort) return rc;
    dv_free(f); return vu_fail(err, errlen, VU_E_CORRUPT, "%s: inside it is a file of another sort", p);
}
/* the file without repair bytes: dv_put adds them */
static void dv_bytes(DvFile *f, WJBuf *o, uint8_t hash[32]) {
    static const uint8_t zero[DV_ENTRY]; const uint64_t list = (uint64_t)f->n * DV_ENTRY; uint8_t h[VCOL_HDR_SIDE]; Sha all; const uint8_t two = 2;
    HdrBeside s = {.of = f->of, .rev = f->rev, .ms = f->ms}; memcpy(s.own, f->own, sizeof s.own); const uint32_t first = hdr_beside_new(h, f->sort ? f->sort : VCOL_SORT_DATASET, &s); o->n = 0; wjb_put(o, h, first); sha_init_big(&all); sha_update(&all, &two, 1);
    for (uint32_t k = 0; k < f->n; k++) { wjb_put(o, zero, DV_ENTRY); h[VCOL_OFF_TYPES + f->o[k].kind / 8] |= (uint8_t)(1u << (f->o[k].kind % 8)); }
    for (uint32_t k = 0; k < f->n; k++) {
        const DvObj *x = &f->o[k]; const uint64_t to = o->n; uint8_t p[DV_ENTRY]; memset(p, 0, sizeof p); p[0] = x->kind; p[1] = x->form; p32(p + 4, x->no); p32(p + 8, x->tab); p32(p + 12, x->nname); p32(p + 16, x->ntext); hdr_p64(p + 24, to);
        wjb_put(o, x->name, x->nname); wjb_put(o, x->text, x->ntext); sha_tag(0, o->p + to, (size_t)(o->n - to), p + 32); sha_update(&all, p + 32, 32);
        wjb_put(o, zero, (8 - o->n % 8) % 8); memcpy(o->p + first + (uint64_t)k * DV_ENTRY, p, DV_ENTRY);
    }
    hdr_p64(h + VCOL_OFF_ROWS, f->n); hdr_p64(h + VCOL_OFF_COLS, f->next); v9_sha256(o->p + first, (size_t)list, h + VCOL_OFF_META_SHA); sha_final(&all, h + VCOL_OFF_DATA_SHA);
    if (hdr_beside_put(h, &s, list, o->n, hash)) memset(hash, 0, 32);      /* no random numbers: dv_save compares, and refuses */
    memcpy(f->own, s.own, sizeof f->own); memcpy(o->p, h, first);
}
/* The file p, read and looked at; without one f->have is 0. Damage that its repair bytes can undo is undone: on a copy, which counts only if everything in it is right then, and which takes the place of
 * the damaged one unless somebody is changing it, or ro */
static int dv_read(const char *p, int ro, DvFile *f, char *err, size_t errlen) {
    V9Stat st; memset(f, 0, sizeof *f); if (v9_stat(p, &st)) return errno == ENOENT ? VU_OK : VU_SYS(p);
    uint64_t n = 0; uint8_t *b = vd_slurp(p, DV_ROOM, &n, err, errlen); if (!b) return vu_classify(0, err);
    const int sort = dv_sort(p)->sort; int rc = dv_parse_at(b, n, p, f, err, errlen); if (rc != VU_E_CORRUPT || n < VCOL_HDR_FIRST || (vcol_hdr_objects(b, sort) && n < hdr_first(b))) { free(b); return rc; }
    char e[600]; uint32_t mended = 0; uint8_t *c = NULL; uint64_t end = 0;
    HdrBeside s; memset(&s, 0, sizeof s); if (vcol_hdr_objects(b, sort)) hdr_beside_get(b, &s); const uint64_t at = s.at, to = at + s.n;
    if (vcol_hdr_objects(b, sort) && at <= n && to >= at && to <= n) {      /* is only the end of the repair bytes damaged, or gone? The rest says itself where it ends */
        c = (uint8_t *)edit_xmalloc((size_t)to + 1); memcpy(c, b, (size_t)to); hdr_size_put(c, to);
        if (!dv_parse_at(c, to, p, f, e, sizeof e)) { rc = VU_OK; end = to; mended = 1; } else { free(c); c = NULL; }
    }
    VuStage g; char *dir = NULL, name[60]; uint8_t r[8];
    if (rc && !vos_dir(VOS_CONFIG, 1, &dir, e, sizeof e) && !v9_random_bytes(r, 8)) {      /* the folder of the settings: that of the file may not be writable */
        strcpy(name, "mend-"); qv_hex(r, 8, name + 5); char *q = vu_path(dir, name);
        if (!vu_stage_open(q, &g, e, sizeof e)) {
            const int fd = v9_open(g.tmp, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600); const int bad = fd < 0 || wall(fd, b, n, 0); uint64_t m = 0; if (fd >= 0) v9_close_fd(fd);
            c = !bad && !fec_process(g.tmp, 1, &mended, e, sizeof e) && mended ? vd_slurp(g.tmp, DV_ROOM, &m, e, sizeof e) : NULL;
            if (c && !dv_parse_at(c, m, p, f, e, sizeof e)) { rc = VU_OK; hdr_beside_get(c, &s); end = s.at + s.n; hdr_size_put(c, end); }
            vu_stage_abort(&g);
        }
        free(q);
    }
    free(dir); vt_code = 0;
    if (!rc) {
        W5Lock l = {-1, -1}; if (errlen) *err = 0;
        VCOL_LOG_WARN(VCOL_SUB_DB, "%s: %u damaged parts were repaired", p, mended);
        if (!ro && !lock_writers(p, 0, &l.mutex)) {                  /* nobody writes it, and it is still the damaged one */
            uint64_t m = 0; uint8_t *again = vd_slurp(p, DV_ROOM, &m, e, sizeof e);
            if (again && m == n && !memcmp(again, b, (size_t)m)) { const WJBuf now = {c, end, end}; (void)qv_put(p, &now, 0644, e, sizeof e); }
            free(again); w5box_unlock(&l); vt_code = 0;
        }
    }
    free(c); free(b);
    return rc;
}
/* f as the new state, with the lock of the file */
static int dv_save(const char *p, DvFile *f, char *err, size_t errlen) {
    WJBuf b = {0}; uint8_t hash[32], is[32]; char why[500] = ""; int rc = VU_OK; f->rev++; f->ms = vu_now_ms(); f->sort = dv_sort(p)->sort; if (!f->next) f->next = 1;
    uint64_t all = VCOL_HDR_SIDE; for (uint32_t k = 0; k < f->n; k++) all += DV_ENTRY + (((uint64_t)f->o[k].nname + f->o[k].ntext + 7) & ~7ull);
    if (f->n > DV_OBJECTS) return vu_fail(err, errlen, VU_E_LIMIT, "at most %u summaries, pages and other objects belong to one file", DV_OBJECTS);
    if (all > DV_MAX) return vu_fail(err, errlen, VU_E_LIMIT, "all summaries and pages of a file together can have 16 MiB");
    dv_bytes(f, &b, hash);
    if (vcol_safe_dataset(b.p, (size_t)b.n, is, why, sizeof why) || memcmp(is, hash, 32)) rc = vu_fail(err, errlen, VU_E_DATA, "this cannot be saved: %s", *why ? why : "another digest");      /* what no reader would take is not written */
    if (!rc && !(rc = qv_put(p, &b, 0644, err, errlen))) memcpy(f->hash, hash, 32);
    free(b.p);
    return rc;
}
/* The descriptions in b as those of data with the uid `uid`: a new file at tmp. What cannot be read, comes from a later release, or is of the older form, stays as it is */
static int dv_moved(const uint8_t *b, uint64_t n, const uint8_t uid[VCOL_UID_LEN], const char *tmp, char *err, size_t errlen) {
    DvFile f; WJBuf w = {0}; uint8_t hash[32], is[32]; char e[600]; int rc = VU_OK; const int ours = !dv_parse(b, n, tmp, &f, e, sizeof e) && !f.newer && hdr_of_is(&f.of) && memcmp(f.of.uid, uid, VCOL_UID_LEN);
    if (ours) {
        hdr_of_set(&f.of, uid); memset(f.own, 0, sizeof f.own); dv_bytes(&f, &w, hash);
        if (vcol_safe_dataset(w.p, (size_t)w.n, is, e, sizeof e) || memcmp(is, hash, 32)) rc = vu_fail(err, errlen, VU_E_DATA, "the descriptions cannot go along: %s", e);
    }
    if (!rc) {
        const int fd = v9_open(tmp, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0644);
        if (fd < 0 || wall(fd, ours ? w.p : b, ours ? w.n : n, 0)) rc = VU_SYS(tmp);
        if (fd >= 0) v9_close_fd(fd);
        if (!rc && ours && fec_add_kept(tmp, QV_ECC, NULL, 0, NULL, err, errlen)) rc = vu_classify(0, err);
    }
    vt_code = rc; free(w.p); dv_free(&f); return rc;
}
/* A file that belongs to data that got another uid, as one of these data: the bytes of fd, written to tmp. kind: VCF_* of utils/config */
static int side_moved(int kind, int fd, uint64_t n, const uint8_t uid[VCOL_UID_LEN], const char *tmp, char *err, size_t errlen) {
    if (!vcf_lists(kind) || n > QV_ROOM) {
        const int out = v9_open(tmp, (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0644); uint8_t h[HDR_READ]; int rc = out < 0 || vcf_bytes(fd, 0, out, 0, n, NULL) ? VU_SYS(tmp) : VU_OK;
        if (!rc && kind == VCF_HIST && hdr_get(out, h) == 1 && vcol_hdr_history(h) && vcol_hdr_ident(h)) {      /* its first bytes say which data it is about */
            uint8_t d[32]; memcpy(h + VCOL_OFF_OF, uid, VCOL_UID_LEN); if (hdr_sum(out, h, d) || vcol_uid_new(d, h + VCOL_OFF_UID) || hdr_store(out, h, 1)) rc = VU_SYS(tmp);
        }
        if (out >= 0) v9_close_fd(out);
        return rc;
    }
    uint8_t *b = (uint8_t *)edit_xmalloc((size_t)n + 1); int rc = n && hdr_rd(fd, b, n, 0) ? VU_SYS(tmp) : kind == VCF_QV ? qv_moved(b, n, uid, tmp, err, errlen) : dv_moved(b, n, uid, tmp, err, errlen);
    free(b); return rc;
}
/* one of them goes along with a copy of the data file. what 0: only look whether one stands in the way */
static int dv_copy_one(const char *from, const char *to, int k, int what, char *err, size_t errlen) {
    char *a = dv_side(from, k), *b = dv_side(to, k); V9Stat st; int rc = VU_OK; HdrOf of; uint64_t n = 0;
    if (!v9_stat(a, &st)) {
        if (!what) { if (!v9_stat(b, &st)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: this file exists", b); }
        else if (!v9_stat(b, &st)) rc = VU_OK;                       /* it is there already: a copy that keeps the uid of a sealed file in the same folder has the same ones */
        else if (!hdr_of_path(to, &of)) rc = vu_copy_as(a, b, VU_CREATE, 1, err, errlen);
        else {
            VuStage g; uint8_t *p = vd_slurp(a, DV_ROOM, &n, err, errlen); if (!p) rc = vu_classify(0, err);
            if (!rc && !(rc = vu_stage_open(b, &g, err, errlen))) { rc = dv_moved(p, n, of.uid, g.tmp, err, errlen); if (rc) vu_stage_abort(&g); else rc = vu_commit(&g, VU_CREATE, NULL, 1, err, errlen); }
            free(p);
        }
    }
    free(a); free(b);
    return rc;
}
static int dv_copy(const char *from, const char *to, int what, char *err, size_t errlen) { int rc = VU_OK; for (int k = 0; k < DV_SORTS && !rc; k++) rc = dv_copy_one(from, to, k, what, err, errlen); return rc; }
/* the data are called to from now on: the ones behind the first go along */
static int dv_along(const char *from, const char *to, char *err, size_t errlen) {
    int rc = VU_OK; for (int k = 1; k < DV_SORTS && !rc; k++) { char *a = dv_side(from, k), *b = dv_side(to, k); rc = vu_along(a, b, err, errlen); free(a); free(b); }
    return rc;
}
static void dv_unlink(const char *file) { for (int k = 0; k < DV_SORTS; k++) { char *p = dv_side(file, k); v9_unlink(p); free(p); } }
static int dv_any(const char *file, char **which) { for (int k = 0; k < DV_SORTS; k++) { char *p = dv_side(file, k); if (vu_exists(p) > 0) { *which = p; return 1; } free(p); } return 0; }
