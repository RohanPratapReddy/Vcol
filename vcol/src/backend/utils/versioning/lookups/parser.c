/* parser.c: the version lookup file "<any name>.ver.lku", see lookups.h. Part of vcol.c, behind utils/partitions/partitions.c; compiled by itself it is empty.
 *
 * WHAT IT TRUSTS: nothing. Every size, offset, index and name is checked before it is used (vvl_check), after every record that is laid over it too.
 * MEMORY: read whole; every section has memory of its own, so a change never touches what others read: vvl_commit works on a copy and puts it in place when the record stands. */
#ifndef VCOL_UTILS_INSIDE
typedef int vvl_parser_part_of_vcol_c;
#else
#include "lookups.h"

#define VVL_DIR_LEN PLK_DIR_LEN
#define VVL_REC_HEAD 32u
#define VVL_ITEM_HEAD 24u
#define VVL_MOST (4ull << 30)
#define VVL_REWRITE_AT (1ull << 20)
#define VVL_UP8(x) (((x) + 7u) & ~(uint64_t)7u)
#define VVL_BAD(...) vu_fail(err, errlen, VU_E_CORRUPT, __VA_ARGS__)
#define VVL_U(x) ((unsigned long long)(x))

static const char *const vvl_names[VVL_SECTIONS] = {"header", "slots", "branches", "files", "versions", "labels", "changes", "texts"};
static const uint32_t vvl_width_of[VVL_SECTIONS] = {24, 0, sizeof(VvlBranch), sizeof(PlkFile), sizeof(VvlVersion), sizeof(VvlLabel), sizeof(VvlChange), 1};
static inline uint32_t vvl_row_width(uint32_t sec, uint32_t w) { return sec == VVL_SEC_SLOTS ? 1u << w : vvl_width_of[sec]; }

/* ---- the fields of every row for a big endian machine, as in the other parser */
static const int8_t vvl_f_versions[] = {8, 8, 8, 8, 8, 8, 8, 4, 4, 8, 8, 4, 4, 4, 4, 8, 8, 0};
static const int8_t vvl_f_branches[] = {4, 4, 8, 8, 8, 8, 8, 8, 8, 8, 8, 4, 4, 8, 0};
static const int8_t vvl_f_labels[] = {8, 8, 4, 4, 8, 8, 0};
static const int8_t vvl_f_changes[] = {8, 4, 4, 8, 8, 8, 4, 4, 8, 4, 4, 0};
static const int8_t *vvl_fields(uint32_t sec, uint32_t w) {
    switch (sec) {
    case VVL_SEC_SLOTS: return plk_fields(PLK_SEC_SLOTS, w);
    case VVL_SEC_FILES: return plk_f_files;
    case VVL_SEC_VERSIONS: return vvl_f_versions;
    case VVL_SEC_BRANCHES: return vvl_f_branches;
    case VVL_SEC_LABELS: return vvl_f_labels;
    case VVL_SEC_CHANGES: return vvl_f_changes;
    default: return plk_f_raw;
    }
}

typedef struct {
    VvlHead head;
    PlkSec sec[VVL_SECTIONS];                                         /* 1 .. 7, all of them own memory or empty */
    uint64_t records, end;
    uint32_t crc;
} VvlState;
struct Vvl {
    char *path;
    int fd, writer, locked;
    W5Lock lock;
    uint64_t log_at;
    uint64_t dev, ino;
    VvlState st;
};
#define VVL_ROWS(s, which, T) ((const T *)(const void *)(s)->sec[which].p)

static void vvl_state_free(VvlState *s) { for (int k = 0; k < VVL_SECTIONS; k++) if (s->sec[k].own) free(s->sec[k].p); memset(s, 0, sizeof *s); }
static void vvl_state_copy(const VvlState *a, VvlState *b) {
    *b = *a;
    for (int k = 0; k < VVL_SECTIONS; k++) { b->sec[k].own = 0; if (a->sec[k].bytes) plk_own(&b->sec[k], 0); else { b->sec[k].p = NULL; b->sec[k].cap = 0; } }
}

/* ================================================================ ids, names */

void vvl_id_put(const VvlId *d, uint8_t out[32]) {
    memset(out, 0, 32);
    pgen_put64(out, d->number);
    memcpy(out + 8, d->family, 16);
    out[24] = d->kind; out[25] = 1;
    plk_p32(out + 28, box_crc(out, 28));
}
int vvl_id_get(const uint8_t in[32], VvlId *o, char *err, size_t errlen) {
    VU_ERR;
    memset(o, 0, sizeof *o);
    if (box_crc(in, 28) != plk_g32(in + 28)) return VVL_BAD("the version id is damaged: its CRC is wrong");
    if (in[25] != 1 || in[26] || in[27] || !in[24] || in[24] > 4) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "a version id of kind %u, form %u: a later program wrote it", in[24], in[25]);
    o->number = pgen_get64(in); memcpy(o->family, in + 8, 16); o->kind = in[24]; o->form = in[25];
    return VU_OK;
}
int vvl_is_name(const char *path) {
    const size_t n = path ? strlen(path) : 0, m = sizeof VVL_EXT - 1;
    if (n <= m || path[n - m - 1] == '/') return 0;
#ifdef _WIN32
    if (path[n - m - 1] == '\\') return 0;
    return !v9_strcasecmp(path + n - m, VVL_EXT);
#else
    return !strcmp(path + n - m, VVL_EXT);
#endif
}
int vvl_name_ok(const char *s, size_t n) {
    if (!n || n > 255 || !wj_utf8((const uint8_t *)s, n)) return 0;
    int digits = 1;
    for (size_t i = 0; i < n; i++) {
        const uint8_t c = (uint8_t)s[i];
        if (c < 32 || c == 127 || c == '@' || c == '~' || c == ':' || c == '/' || c == '\\') return 0;
        if (c < '0' || c > '9') digits = 0;
    }
    return !digits;
}
int vvl_detect(const char *path, char *err, size_t errlen) {
    VU_ERR;
    uint8_t b[56];
    V9Stat st;
    int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY), rc = 0;
    if (fd < 0) return VU_SYS(path);
    if (v9_fstat(fd, &st)) rc = VU_SYS(path);
    else if (V9_ISREG(st.st_mode) && (uint64_t)st.st_size >= PLK_OLD_HEAD) {
        errno = 0;
        if (fec_read_all(fd, b, sizeof b, 0)) rc = errno ? VU_SYS(path) : 0;
        else if ((rc = lku_sniff(b, sizeof b, VCOL_SORT_VERSIONS)) < 0) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: a version lookup file of a later version: a later program wrote it", path);
    }
    v9_close_fd(fd);
    return rc;
}

/* ================================================================ searches in a state */

static int64_t vvl_st_version(const VvlState *s, uint64_t number) {   /* numbers rise */
    const VvlVersion *v = VVL_ROWS(s, VVL_SEC_VERSIONS, VvlVersion);
    uint64_t lo = 0, hi = s->sec[VVL_SEC_VERSIONS].rows;
    const uint64_t n = hi;
    while (lo < hi) { const uint64_t m = lo + (hi - lo) / 2; if (v[m].number < number) lo = m + 1; else hi = m; }
    return lo < n && v[lo].number == number ? (int64_t)lo : -1;
}
static void vvl_slots_make(VvlState *s) {
    const PlkFile *f = VVL_ROWS(s, VVL_SEC_FILES, PlkFile);
    const uint64_t nf = s->sec[VVL_SEC_FILES].rows;
    uint64_t live = 0;
    for (uint64_t i = 0; i < nf; i++) live += !(f[i].flags & VVL_F_REMOVED);
    const uint32_t h = ptn_slot_bits(live), w = ptn_index_width(nf);
    const uint64_t n = 1ull << h, mask = n - 1;
    PlkSec *t = &s->sec[VVL_SEC_SLOTS];
    if (t->own) free(t->p);
    t->bytes = n << w; t->rows = n; t->cap = t->bytes; t->own = 1;
    t->p = (uint8_t *)box_xcalloc((size_t)t->bytes);
    for (uint64_t i = 0; i < nf; i++) {
        if (f[i].flags & VVL_F_REMOVED) continue;
        uint64_t k = ptn_slot_first(plk_number_of(&f[i]), h);
        while (plk_slot_rd(t->p, w, k)) k = (k + 1) & mask;
        plk_slot_wr(t->p, w, k, i + 1);
    }
    s->head.width = (uint8_t)w; s->head.h = (uint8_t)h;
}

/* ================================================================ the checks (layout sections 3 and 5) */

typedef struct { const uint8_t *p; uint64_t n; } VvlStr;
static int vvl_cmp_str(const void *x, const void *y) {
    const VvlStr *a = (const VvlStr *)x, *b = (const VvlStr *)y;
    const int c = memcmp(a->p, b->p, (size_t)(a->n < b->n ? a->n : b->n));
    return c ? c : a->n < b->n ? -1 : a->n > b->n;
}
static int vvl_check(const VvlState *s, int base, char *err, size_t errlen) {
    const VvlHead *h = &s->head;
    const uint64_t nf = s->sec[VVL_SEC_FILES].rows, nv = s->sec[VVL_SEC_VERSIONS].rows, nb = s->sec[VVL_SEC_BRANCHES].rows, nl = s->sec[VVL_SEC_LABELS].rows, nc = s->sec[VVL_SEC_CHANGES].rows,
        nt = s->sec[VVL_SEC_TEXTS].bytes;
    const PlkFile *f = VVL_ROWS(s, VVL_SEC_FILES, PlkFile);
    const VvlVersion *v = VVL_ROWS(s, VVL_SEC_VERSIONS, VvlVersion);
    const VvlBranch *b = VVL_ROWS(s, VVL_SEC_BRANCHES, VvlBranch);
    const VvlLabel *l = VVL_ROWS(s, VVL_SEC_LABELS, VvlLabel);
    const VvlChange *c = VVL_ROWS(s, VVL_SEC_CHANGES, VvlChange);
    const uint8_t *text = s->sec[VVL_SEC_TEXTS].p;
    static const uint8_t zero16[16];
    if (h->zero || h->flags) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "version lookup file: flags this program does not know");
    if (!memcmp(h->family, zero16, 16)) return VVL_BAD("version lookup file: no family id");
    if (!h->next_version || h->next_version >= VVL_WORK_NUMBER || !h->most_diffs || !h->most_percent) return VVL_BAD("version lookup file: its next version or its limits are not right");
    if (nb >= VVL_NONE32) return vu_fail(err, errlen, VU_E_LIMIT, "version lookup file: too many branches");
    int rc = VU_OK;
    uint64_t *root = (uint64_t *)box_xmalloc((size_t)(nf + 1) * 8), *deep = (uint64_t *)box_xmalloc((size_t)(nf + 1) * 8);
    uint32_t *over = (uint32_t *)box_xcalloc((size_t)(nf + 1) * 4);
    const uint8_t **keys = (const uint8_t **)box_xmalloc((size_t)(nf + 1) * sizeof *keys);
    VvlStr *names = (VvlStr *)box_xmalloc((size_t)(nb + nl + 1) * sizeof *names);
    uint64_t nk = 0, nn = 0, opened = 0;

    for (uint64_t i = 0; i < nf && !rc; i++) {
        const PlkFile *x = &f[i];
        VvlId id;
        root[i] = i; deep[i] = 0;
        if (x->flags & ~VVL_F_KNOWN) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "version lookup file: file %llu has flags this program does not know", VVL_U(i)); break; }
        if ((rc = vvl_id_get(x->id, &id, err, errlen))) break;
        if (memcmp(id.family, h->family, 16)) { rc = VVL_BAD("version lookup file: file %llu is of another family", VVL_U(i)); break; }
        if (x->end > x->size || !plk_in(x->name_off, x->name_len, nt) || !plk_name_ok(text + x->name_off, x->name_len)) { rc = VVL_BAD("version lookup file: file %llu: its end or its name is not right", VVL_U(i)); break; }
        const int work = !!(x->flags & VVL_F_WORK), diff = !!(x->flags & VVL_F_DIFF);
        if (work ? id.number < VVL_WORK_NUMBER || id.number - VVL_WORK_NUMBER >= nb || diff : !id.number || id.number >= h->next_version) { rc = VVL_BAD("version lookup file: file %llu has the number of no version or branch", VVL_U(i)); break; }
        if (diff && (x->flags & (VVL_F_SET | VVL_F_PLAIN | VVL_F_COPY))) { rc = VVL_BAD("version lookup file: file %llu cannot be a diff and that too", VVL_U(i)); break; }
        if (diff || (x->flags & VVL_F_COPY)) {
            if (x->current >= nf || x->current == i || (diff && x->current >= i)) { rc = VVL_BAD("version lookup file: file %llu stands on a file that is not there", VVL_U(i)); break; }
            if (diff) {
                const PlkFile *u = &f[x->current];
                if (u->flags & (VVL_F_WORK | VVL_F_COPY)) { rc = VVL_BAD("version lookup file: file %llu is laid over a working file or a copy", VVL_U(i)); break; }
                if (!(x->flags & VVL_F_REMOVED)) {
                    if (u->flags & VVL_F_REMOVED) { rc = VVL_BAD("version lookup file: file %llu is laid over a file that was removed", VVL_U(i)); break; }
                    over[x->current]++;
                }
                root[i] = root[x->current]; deep[i] = deep[x->current] + 1;
            }
        } else if (x->current != VVL_NONE) { rc = VVL_BAD("version lookup file: file %llu names another file for no reason", VVL_U(i)); break; }
        if (!(x->flags & (VVL_F_REMOVED | VVL_F_COPY))) keys[nk++] = x->hash;
    }
    for (uint64_t i = 0; i < nf && !rc; i++) if (f[i].tiles != over[i]) rc = VVL_BAD("version lookup file: file %llu: %u diffs are laid over it, its row says %u", VVL_U(i), over[i], f[i].tiles);
    if (rc) goto out;
    qsort(keys, (size_t)nk, sizeof *keys, plk_cmp_keys);
    for (uint64_t i = 1; i < nk && !rc; i++) if (!memcmp(keys[i - 1], keys[i], 64)) rc = VVL_BAD("version lookup file: two files have the same key");

    for (uint64_t i = 0; i < nv && !rc; i++) {
        const VvlVersion *x = &v[i];
        const int whole = !!(x->flags & VVL_V_COMPLETE), gone = !!(x->flags & VVL_V_REMOVED);
        if (x->flags & ~VVL_V_KNOWN) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "version lookup file: version %llu has flags this program does not know", VVL_U(x->number)); break; }
        if (!x->number || x->number >= h->next_version || (i && x->number <= v[i - 1].number)) { rc = VVL_BAD("version lookup file: the version numbers do not rise"); break; }
        if (whole == !!(x->flags & VVL_V_DIFF)) { rc = VVL_BAD("version lookup file: version %llu is neither complete nor a diff, or both", VVL_U(x->number)); break; }
        if (x->file >= nf || x->branch >= nb || !plk_in(x->note_off, (uint64_t)x->note_len + x->author_len, nt)) { rc = VVL_BAD("version lookup file: version %llu: its file, branch or note is not there", VVL_U(x->number)); break; }
        const PlkFile *y = &f[x->file];
        const int64_t root_row = vvl_st_version(s, x->base);
        if (plk_number_of(y) != x->number || !!(y->flags & VVL_F_DIFF) == whole || (y->flags & (VVL_F_WORK | VVL_F_COPY)) || (!gone && (y->flags & VVL_F_REMOVED)))
            { rc = VVL_BAD("version lookup file: version %llu: its file is another one, or removed", VVL_U(x->number)); break; }
        if (whole ? x->base != x->number || x->steps : root_row < 0 || (uint64_t)root_row >= i || x->steps != deep[x->file] || plk_number_of(&f[root[x->file]]) != x->base)
            { rc = VVL_BAD("version lookup file: version %llu does not lead to its complete version", VVL_U(x->number)); break; }
        if ((x->parent != VVL_NONE && (x->parent >= x->number || vvl_st_version(s, x->parent) < 0)) || (x->second != VVL_NONE && (x->parent == VVL_NONE || x->second >= x->number || vvl_st_version(s, x->second) < 0)))
            { rc = VVL_BAD("version lookup file: version %llu: a parent is not there", VVL_U(x->number)); break; }
        if (!!(x->flags & VVL_V_MERGE) != (x->second != VVL_NONE) || (x->again != VVL_NONE && x->again >= x->number)) { rc = VVL_BAD("version lookup file: version %llu: its second parent or its origin is not right", VVL_U(x->number)); break; }
    }

    for (uint64_t i = 0; i < nb && !rc; i++) {
        const VvlBranch *x = &b[i];
        const int gone = !!(x->flags & VVL_B_REMOVED);
        if (x->flags & ~VVL_B_KNOWN || x->zero) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "version lookup file: branch %llu has flags this program does not know", VVL_U(i)); break; }
        if (x->id != i || !plk_in(x->name_off, x->name_len, nt) || !vvl_name_ok((const char *)text + x->name_off, x->name_len)) { rc = VVL_BAD("version lookup file: branch %llu: its id or name is not right", VVL_U(i)); break; }
        const int64_t nw = vvl_st_version(s, x->newest);
        if (!gone && (nw < 0 || (v[nw].flags & VVL_V_REMOVED))) { rc = VVL_BAD("version lookup file: branch %llu points to a version that is not there", VVL_U(i)); break; }
        if (x->prime == VVL_NONE32 ? x->stands != VVL_NONE : x->prime >= nb || x->prime == i || vvl_st_version(s, x->stands) < 0) { rc = VVL_BAD("version lookup file: branch %llu: its prime is not there", VVL_U(i)); break; }
        if (x->work != VVL_NONE && (x->work >= nf || !(f[x->work].flags & VVL_F_WORK) || plk_number_of(&f[x->work]) != VVL_WORK_NUMBER + i)) { rc = VVL_BAD("version lookup file: branch %llu: its working file is that of another one", VVL_U(i)); break; }
        if (gone) continue;
        if (x->flags & VVL_B_OPEN) opened++;
        names[nn].p = text + x->name_off; names[nn++].n = x->name_len;
    }
    if (!rc && opened != 1) rc = VVL_BAD("version lookup file: %llu branches are the open one", VVL_U(opened));
    /* no circle of primes: nobody is further than nb steps from one without a prime. Walks stop at a branch that was looked at */
    if (!rc && nb) {
        uint8_t *seen = (uint8_t *)box_xcalloc((size_t)nb);           /* 1: on the way now, 2: fine */
        for (uint64_t i = 0; i < nb && !rc; i++) {
            uint64_t k = i;
            while (!seen[k]) { seen[k] = 1; if (b[k].prime == VVL_NONE32) break; k = b[k].prime; }
            if (seen[k] == 1 && b[k].prime != VVL_NONE32) { rc = VVL_BAD("version lookup file: the primes of its branches form a circle"); break; }
            for (k = i; seen[k] == 1;) { seen[k] = 2; if (b[k].prime == VVL_NONE32) break; k = b[k].prime; }
        }
        free(seen);
    }
    for (uint64_t i = 0; i < nl && !rc; i++) {
        const VvlLabel *x = &l[i];
        if (x->zero || x->zero2 || !plk_in(x->name_off, x->name_len, nt) || !vvl_name_ok((const char *)text + x->name_off, x->name_len)) { rc = VVL_BAD("version lookup file: label %llu: its name is not right", VVL_U(i)); break; }
        if (x->version == VVL_NONE) continue;
        const int64_t r = vvl_st_version(s, x->version);
        if (r < 0 || (v[r].flags & VVL_V_REMOVED)) { rc = VVL_BAD("version lookup file: label %llu points to a version that is not there", VVL_U(i)); break; }
        names[nn].p = text + x->name_off; names[nn++].n = x->name_len;
    }
    if (rc) goto out;
    qsort(names, (size_t)nn, sizeof *names, vvl_cmp_str);
    for (uint64_t i = 1; i < nn && !rc; i++) if (!vvl_cmp_str(&names[i - 1], &names[i])) rc = VVL_BAD("version lookup file: the name %.*s stands there twice", (int)names[i].n, (const char *)names[i].p);
    for (uint64_t i = 0; i < nc && !rc; i++) {
        const VvlChange *x = &c[i];
        if ((x->flags & ~VVL_C_KNOWN) || x->zero) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "version lookup file: change %llu has flags this program does not know", VVL_U(i));
        else if (vvl_st_version(s, x->version) < 0 || (i && x->version < c[i - 1].version) || !plk_in(x->name_off, x->name_len, nt) || !plk_text_ok(text + x->name_off, x->name_len)) rc = VVL_BAD("version lookup file: change %llu: its version or name is not right", VVL_U(i));
    }
    /* the hash table of a base: every file once, found from its first slot */
    if (!rc && base) {
        const PlkSec *sl = &s->sec[VVL_SEC_SLOTS];
        const uint32_t w = h->width;
        if (w > 3 || w < ptn_index_width(nf) || h->h > 40 || sl->rows != 1ull << h->h || sl->bytes != sl->rows << w) { rc = VVL_BAD("version lookup file: its hash table does not have 2^h slots of its width"); goto out; }
        uint64_t used = 0;
        const uint64_t mask = sl->rows - 1;
        uint8_t *mark = (uint8_t *)box_xcalloc((size_t)nf + 1);
        for (uint64_t k = 0; k < sl->rows && !rc; k++) {
            const uint64_t x = plk_slot_rd(sl->p, w, k);
            if (!x) continue;
            used++;
            if (x > nf || (f[x - 1].flags & VVL_F_REMOVED) || mark[x - 1]) { rc = VVL_BAD("version lookup file: slot %llu names a file that is not there, or twice", VVL_U(k)); break; }
            mark[x - 1] = 1;
            for (uint64_t j = ptn_slot_first(plk_number_of(&f[x - 1]), h->h); j != k && !rc; j = (j + 1) & mask)
                if (!plk_slot_rd(sl->p, w, j)) rc = VVL_BAD("version lookup file: file %llu cannot be found from its first slot", VVL_U(x - 1));
        }
        if (!rc && used * 2 > sl->rows) rc = VVL_BAD("version lookup file: more than half of its slots are used");
        for (uint64_t i = 0; i < nf && !rc; i++) if (!(f[i].flags & VVL_F_REMOVED) && !mark[i]) rc = VVL_BAD("version lookup file: file %llu has no slot", VVL_U(i));
        free(mark);
    }
out:
    free(root); free(deep); free(over); free(keys); free(names);
    return rc;
}

/* ================================================================ how far a branch and its prime are apart */

/* the three counts of every branch as they must be: out has 3 per branch (forward, backward, versions). s was checked */
static void vvl_count(const VvlState *s, uint64_t *out) {
    const uint64_t nv = s->sec[VVL_SEC_VERSIONS].rows, nb = s->sec[VVL_SEC_BRANCHES].rows;
    const VvlVersion *v = VVL_ROWS(s, VVL_SEC_VERSIONS, VvlVersion);
    const VvlBranch *b = VVL_ROWS(s, VVL_SEC_BRANCHES, VvlBranch);
    int64_t *up = (int64_t *)box_xmalloc((size_t)(nv + 1) * 2 * sizeof *up);      /* the rows of both parents, -1 */
    uint8_t *mark = (uint8_t *)box_xmalloc((size_t)nv + 1);
    for (uint64_t i = 0; i < nv; i++) {
        up[2 * i] = v[i].parent == VVL_NONE ? -1 : vvl_st_version(s, v[i].parent);
        up[2 * i + 1] = v[i].second == VVL_NONE ? -1 : vvl_st_version(s, v[i].second);
    }
    for (uint64_t k = 0; k < nb; k++) {
        uint64_t *o = out + 3 * k;
        o[0] = o[1] = o[2] = 0;
        if (b[k].flags & VVL_B_REMOVED) continue;
        const int two = b[k].prime != VVL_NONE32 && !(b[b[k].prime].flags & VVL_B_REMOVED);
        const int64_t mine = vvl_st_version(s, b[k].newest), its = two ? vvl_st_version(s, b[b[k].prime].newest) : -1;
        memset(mark, 0, (size_t)nv);
        if (mine >= 0) mark[mine] |= 1;                               /* 1: the branch has it, 2: its prime has it */
        if (its >= 0) mark[its] |= 2;
        for (int64_t i = mine > its ? mine : its; i >= 0; i--) {      /* parents are older: one pass downwards sees all of them */
            const uint8_t m = mark[i];
            if (!m) continue;
            o[2] += m & 1;
            if (two) { o[0] += m == 1; o[1] += m == 2; }
            for (int q = 0; q < 2; q++) if (up[2 * i + q] >= 0) mark[up[2 * i + q]] |= m;
        }
    }
    free(up); free(mark);
}
/* puts the right counts into the rows of s; l: and what changed into the record that is being made */
static void vvl_count_put(VvlState *s, PlkLog *l) {
    const uint64_t nb = s->sec[VVL_SEC_BRANCHES].rows;
    if (!nb) return;
    uint64_t *n = (uint64_t *)box_xmalloc((size_t)nb * 3 * sizeof *n);
    vvl_count(s, n);
    plk_own(&s->sec[VVL_SEC_BRANCHES], 0);
    VvlBranch *b = (VvlBranch *)(void *)s->sec[VVL_SEC_BRANCHES].p;
    for (uint64_t k = 0; k < nb; k++) {
        const uint64_t *o = n + 3 * k;
        if (b[k].forward == o[0] && b[k].backward == o[1] && b[k].versions == o[2]) continue;
        b[k].forward = o[0]; b[k].backward = o[1]; b[k].versions = o[2];
        if (l) vvl_log_put(l, VVL_SEC_BRANCHES, k, &b[k], sizeof b[k]);
    }
    free(n);
}
/* the cheap check of every opening: what a branch shares with its prime is the same number seen from both sides. vvl_counts_verify counts */
static int vvl_count_ok(const VvlState *s, char *err, size_t errlen) {
    const uint64_t nb = s->sec[VVL_SEC_BRANCHES].rows, nv = s->sec[VVL_SEC_VERSIONS].rows;
    const VvlBranch *b = VVL_ROWS(s, VVL_SEC_BRANCHES, VvlBranch);
    for (uint64_t k = 0; k < nb; k++) {
        const VvlBranch *x = &b[k], *y = x->prime == VVL_NONE32 || b[x->prime].flags & VVL_B_REMOVED ? NULL : &b[x->prime];
        int ok;
        if (x->flags & VVL_B_REMOVED) ok = !x->forward && !x->backward && !x->versions;
        else if (!x->versions || x->versions > nv) ok = 0;
        else if (!y) ok = !x->forward && !x->backward;
        else ok = x->forward <= x->versions && x->backward <= y->versions && x->versions - x->forward == y->versions - x->backward;
        if (!ok) return VVL_BAD("version lookup file: branch %llu: its numbers of versions forward and backward cannot be right", VVL_U(k));
    }
    return VU_OK;
}

/* ================================================================ the log: the items of plk_log_ (put, add, header), with the sections of this file */

static int vvl_apply(VvlState *s, const uint8_t *pay, uint64_t n, int commit, int *files, char *err, size_t errlen) {
    for (uint64_t at = 0; at < n;) {
        if (n - at < VVL_ITEM_HEAD) return VVL_BAD("version lookup file: a log record ends inside an item");
        const uint32_t sec = plk_g32(pay + at), what = plk_g32(pay + at + 4);
        const uint64_t row = pgen_get64(pay + at + 8), len = pgen_get64(pay + at + 16), room = n - at - VVL_ITEM_HEAD;
        if (len > room || VVL_UP8(len) > room) return VVL_BAD("version lookup file: an item of the log is longer than its record");
        const uint8_t *b = pay + at + VVL_ITEM_HEAD;
        for (uint64_t k = len; k < VVL_UP8(len); k++) if (b[k]) return VVL_BAD("version lookup file: an item of the log is not padded with zeros");
        at += VVL_ITEM_HEAD + VVL_UP8(len);
        if (sec >= VVL_SECTIONS || (what != PLK_WHAT_PUT && what != PLK_WHAT_ADD)) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "version lookup file: an item of the log (section %u, kind %u) this program does not know", sec, what);
        if (sec == VVL_SEC_SLOTS) return VVL_BAD("version lookup file: the log changes the hash table, which is never in it");
        if (sec == VVL_SEC_HEAD) {
            if (what != PLK_WHAT_PUT || row || len != 24) return VVL_BAD("version lookup file: the log changes the header in a way that is not allowed");
            const uint64_t next = pgen_get64(b);
            if (next < s->head.next_version) return VVL_BAD("version lookup file: the log takes version numbers back");
            s->head.next_version = next; s->head.most_diffs = pgen_get64(b + 8); s->head.most_percent = pgen_get64(b + 16);
            continue;
        }
        PlkSec *t = &s->sec[sec];
        const uint32_t w = vvl_width_of[sec];
        if (!len || len % w) return VVL_BAD("version lookup file: the log puts %llu bytes into %s, not whole rows", VVL_U(len), vvl_names[sec]);
        uint64_t first;
        if (what == PLK_WHAT_PUT) {
            if (sec == VVL_SEC_TEXTS || row > t->rows || !plk_in(row * w, len, t->bytes)) return VVL_BAD("version lookup file: the log puts rows into %s that are not there", vvl_names[sec]);
            first = row * w;
            plk_own(t, 0);
        } else {
            if (row != t->bytes) return vu_fail(err, errlen, commit ? VU_E_CONFLICT : VU_E_CORRUPT, "version lookup file: %s has %llu bytes, the change expected %llu", vvl_names[sec], VVL_U(t->bytes), VVL_U(row));
            if (t->bytes + len > VVL_MOST) return vu_fail(err, errlen, VU_E_LIMIT, "version lookup file: %s would get too large", vvl_names[sec]);
            plk_own(t, len);
            first = t->bytes;
            t->bytes += len; t->rows += len / w;
        }
        memcpy(t->p + first, b, (size_t)len);
        plk_swap(vvl_fields(sec, 0), t->p + first, len / w, w);
        if (sec == VVL_SEC_FILES) *files = 1;
    }
    return VU_OK;
}
static int vvl_read_log(Vvl *p, const uint8_t *b, uint64_t n, char *err, size_t errlen) {      /* b: what stands behind the base and its ECC */
    VvlState *s = &p->st;
    const uint32_t level = s->head.ecc;
    int rc = VU_OK, files = 0;
    uint64_t at = 0;
    s->crc = plk_g32(s->head.sha);
    for (;;) {
        const uint64_t r = plk_record(b + at, n - at, s->crc), e = r ? plk_ecc_size(r, level) : 0;
        if (!r || e == UINT64_MAX || e > n - at - r) break;
        const uint64_t state = pgen_get64(b + at + 8);
        if (state != s->head.state + 1) { rc = VVL_BAD("%s: log record at %llu has state %llu after %llu", p->path, VVL_U(p->log_at + at), VVL_U(state), VVL_U(s->head.state)); break; }
        {
            uint64_t up = r - VVL_REC_HEAD; uint8_t *own = s->head.old ? lku_log_up(b + at + VVL_REC_HEAD, up, VVL_SEC_FILES, &up) : NULL;
            rc = vvl_apply(s, own ? own : b + at + VVL_REC_HEAD, up, 0, &files, err, errlen); free(own);
            if (rc) break;
        }
        s->head.state = state; s->head.time = (int64_t)pgen_get64(b + at + 16);
        s->crc = plk_g32(b + at + 4);
        s->records++;
        at += r + e;
    }
    if (!rc && at < n) {                                              /* a crash, or damage? As in the other parser: a whole record further on, or a record with all its ECC, is damage */
        int damage = 0;
        const uint64_t left = n - at, len = left >= VVL_REC_HEAD && !memcmp(b + at, "PLOG", 4) ? pgen_get64(b + at + 24) : UINT64_MAX;
        if (level && len % 8 == 0 && len <= left - VVL_REC_HEAD) {
            const uint64_t e = plk_ecc_size(VVL_REC_HEAD + len, level);
            if (e != UINT64_MAX && e <= left - VVL_REC_HEAD - len) damage = 1;
        }
        const uint32_t next = left >= 8 ? plk_g32(b + at + 4) : 0;
        for (uint64_t q = at + 8; !damage && q + VVL_REC_HEAD <= n; q += 8)
            if (!memcmp(b + q, "PLOG", 4) && (plk_record(b + q, n - q, next) || plk_record(b + q, n - q, s->crc))) damage = 1;
        if (damage) rc = VVL_BAD("%s: log record at %llu is damaged and records stand behind it%s", p->path, VVL_U(p->log_at + at), level ? ": recovery can mend it from its ECC" : "");
    }
    if (rc) return rc;
    s->end = p->log_at + at;
    if (files) vvl_slots_make(s);
    if (s->records && (rc = vvl_check(s, 0, err, errlen))) return rc;
    return vvl_count_ok(s, err, errlen);
}

/* ================================================================ opening */

static int vvl_load(Vvl *p, char *err, size_t errlen) {
    VvlState *s = &p->st;
    V9Stat st;
    uint8_t *f = NULL;
    if (v9_fstat(p->fd, &st)) return VU_SYS(p->path);
    if (!V9_ISREG(st.st_mode)) return vu_fail(err, errlen, VU_E_ARG, "%s: not a file", p->path);
    const uint64_t size = (uint64_t)st.st_size;
    p->dev = (uint64_t)st.st_dev; p->ino = (uint64_t)st.st_ino;
    if (size < PLK_OLD_HEAD) return VVL_BAD("%s: too short for a version lookup file", p->path);
    if (size > VVL_MOST) return vu_fail(err, errlen, VU_E_LIMIT, "%s: %llu bytes are too many for a version lookup file", p->path, VVL_U(size));
    f = (uint8_t *)malloc((size_t)size);
    if (!f) return vu_fail(err, errlen, VU_E_FULL, "%s: out of memory", p->path);
    errno = 0;
    int rc = VU_OK;
    if (fec_read_all(p->fd, f, size, 0)) { rc = errno ? VU_SYS(p->path) : vu_fail(err, errlen, VU_E_CONFLICT, "%s: it got shorter while it was read", p->path); goto out; }
    const int v = lku_sniff(f, size, VCOL_SORT_VERSIONS);
    if (v < 0) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: a version lookup file of a later version: a later program wrote it", p->path); goto out; }
    if (!v) { rc = VVL_BAD("%s: no version lookup file (*.ver.lku)", p->path); goto out; }
    VvlHead *h = &s->head;
    { const char *no = lku_head_get(f, size, h); if (no) { rc = VVL_BAD("%s: %s", p->path, no); goto out; } }
    if (h->ecc != 0 && h->ecc != 20 && h->ecc != 50 && h->ecc != 80) { rc = VVL_BAD("%s: ECC level %u (only 0, 20, 50, 80)", p->path, h->ecc); goto out; }
    if (!h->sections || h->sections > VVL_SECTIONS - 1) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: %u sections, this program knows %u", p->path, h->sections, VVL_SECTIONS - 1); goto out; }
    const uint64_t dir_end = lku_dir_at(h) + (uint64_t)h->sections * VVL_DIR_LEN;
    if (h->base_len < dir_end || h->base_len % 8 || h->base_len > size) { rc = VVL_BAD("%s: the length of its base does not fit the file", p->path); goto out; }
    const uint64_t ecc = plk_ecc_size(h->base_len, h->ecc);
    if (ecc == UINT64_MAX || ecc > size - h->base_len) { rc = VVL_BAD("%s: it was cut off: the ECC of its base is not whole", p->path); goto out; }
    p->log_at = h->base_len + ecc;
    if (!lku_base_ok(f, h)) { rc = VVL_BAD("%s: its base is damaged (its SHA-256 is wrong)%s", p->path, h->ecc ? ": recovery can mend it from its ECC" : ""); goto out; }
    if (h->width > 3) { rc = VVL_BAD("%s: a file index of width code %u (only 0 .. 3)", p->path, h->width); goto out; }
    uint64_t at = VVL_UP8(dir_end);
    uint32_t last = 0;
    for (uint32_t k = 0; k < h->sections; k++) {
        PlkDir d;
        memcpy(&d, f + lku_dir_at(h) + (uint64_t)k * VVL_DIR_LEN, sizeof d);
        plk_swap(plk_f_dir, (uint8_t *)&d, 1, VVL_DIR_LEN);
        if (d.section <= last || d.section >= VVL_SECTIONS) { rc = vu_fail(err, errlen, d.section >= VVL_SECTIONS ? VU_E_UNSUPPORTED : VU_E_CORRUPT, "%s: section %u is not known, or does not stand in order", p->path, d.section); goto out; }
        last = d.section;
        const int up = h->old && d.section == VVL_SEC_FILES;
        const uint32_t w = up ? PLK_OLD_FILE : vvl_row_width(d.section, h->width);
        if (d.row_bytes != w || d.off != at || !plk_in(d.off, d.len, h->base_len) || d.len % w || d.rows != d.len / w || VVL_UP8(d.off + d.len) > h->base_len)
            { rc = VVL_BAD("%s: section %s is not where, or not as long as, its entry says", p->path, vvl_names[d.section]); goto out; }
        at = VVL_UP8(d.off + d.len);
        for (uint64_t q = d.off + d.len; q < at; q++) if (f[q]) { rc = VVL_BAD("%s: the bytes behind section %s are not zero", p->path, vvl_names[d.section]); goto out; }
        if (!d.len) continue;
        PlkSec *t = &s->sec[d.section];
        t->p = f + d.off; t->bytes = d.len; t->rows = d.rows;
        if (up) { t->bytes = t->cap = d.rows * sizeof(PlkFile); t->p = (uint8_t *)box_xmalloc((size_t)t->bytes); t->own = 1; lku_files_up(t->p, f + d.off, d.rows); }
        else plk_own(t, 0);
        plk_swap(vvl_fields(d.section, h->width), t->p, t->rows, vvl_row_width(d.section, h->width));
    }
    if (at != h->base_len) { rc = VVL_BAD("%s: its base is longer than its sections", p->path); goto out; }
    char e[400];
    if ((rc = vvl_check(s, 1, e, sizeof e))) { rc = vu_fail(err, errlen, rc, "%s: %s", p->path, e); goto out; }
    rc = vvl_read_log(p, f + p->log_at, size - p->log_at, err, errlen);
out:
    free(f);
    return rc;
}
void vvl_close(Vvl *p) {
    if (!p) return;
    vvl_state_free(&p->st);
    if (p->fd >= 0) v9_close_fd(p->fd);
    if (p->locked) w5box_unlock(&p->lock);
    free(p->path);
    free(p);
}
int vvl_open(const char *path, int write, Vvl **out, char *err, size_t errlen) {
    VU_ERR;
    *out = NULL;
    if (!path || !*path) return vu_fail(err, errlen, VU_E_ARG, "no lookup file named");
    Vvl *p = (Vvl *)box_xcalloc(sizeof *p);
    int rc = VU_OK;
    p->path = v9_strdup(path);
    p->fd = -1; p->lock.fd = p->lock.mutex = -1;
    p->writer = write;
    if (write) {
        if (lock_name(path, &p->lock, err, errlen)) { rc = vu_classify(errno, err); if (!rc) rc = VU_E_BUSY; }
        else p->locked = 1;
    }
    if (!rc && write && vcf_take(path)) rc = VU_SYS(path);            /* what lies beside from earlier goes into Config.vcol */
    if (!rc && (p->fd = v9_open(path, (write ? O_RDWR : O_RDONLY) | O_CLOEXEC | O_BINARY)) < 0) rc = VU_SYS(path);
    if (!rc) rc = vvl_load(p, err, errlen);
    if (!rc && write) {
        V9Stat st;
        if (v9_fstat(p->fd, &st)) rc = VU_SYS(path);
        else if ((uint64_t)st.st_size > p->st.end) {
            if (v9_ftruncate(p->fd, p->st.end) || v9_fsync(p->fd)) rc = VU_SYS(path);
            else VCOL_LOG_WARN(VCOL_SUB_UTILS, "%s: a log record that a crash left half was cut off (%llu bytes)", path, VVL_U((uint64_t)st.st_size - p->st.end));
        }
    }
    if (rc) { vvl_close(p); return rc; }
    *out = p;
    return VU_OK;
}
int vvl_moved(const Vvl *p) {
    V9Stat st;
    return v9_stat(p->path, &st) || (uint64_t)st.st_dev != p->dev || (uint64_t)st.st_ino != p->ino || (uint64_t)st.st_size != p->st.end;
}

/* ================================================================ what is in it */

const VvlHead *vvl_head(const Vvl *p) { return &p->st.head; }
#define VVL_GET(name, which, T) const T *name(const Vvl *p, uint64_t *n) { if (n) *n = p->st.sec[which].rows; return VVL_ROWS(&p->st, which, T); }
VVL_GET(vvl_files, VVL_SEC_FILES, PlkFile)
VVL_GET(vvl_versions, VVL_SEC_VERSIONS, VvlVersion)
VVL_GET(vvl_branches, VVL_SEC_BRANCHES, VvlBranch)
VVL_GET(vvl_labels, VVL_SEC_LABELS, VvlLabel)
VVL_GET(vvl_changes, VVL_SEC_CHANGES, VvlChange)
#undef VVL_GET
uint64_t vvl_bytes(const Vvl *p, uint32_t section) { return section && section < VVL_SECTIONS ? p->st.sec[section].bytes : 0; }
const char *vvl_text(const Vvl *p, uint64_t off) { return p->st.sec[VVL_SEC_TEXTS].p ? (const char *)p->st.sec[VVL_SEC_TEXTS].p + off : ""; }

int64_t vvl_find_version(const Vvl *p, uint64_t number) { return vvl_st_version(&p->st, number); }
int64_t vvl_find_branch(const Vvl *p, const char *name, size_t n) {
    uint64_t nb;
    const VvlBranch *b = vvl_branches(p, &nb);
    for (uint64_t i = 0; i < nb; i++) if (!(b[i].flags & VVL_B_REMOVED) && b[i].name_len == n && !memcmp(vvl_text(p, b[i].name_off), name, n)) return (int64_t)i;
    return -1;
}
int64_t vvl_find_label(const Vvl *p, const char *name, size_t n) {
    uint64_t nl;
    const VvlLabel *l = vvl_labels(p, &nl);
    for (uint64_t i = 0; i < nl; i++) if (l[i].version != VVL_NONE && l[i].name_len == n && !memcmp(vvl_text(p, l[i].name_off), name, n)) return (int64_t)i;
    return -1;
}
int64_t vvl_open_branch(const Vvl *p) {
    uint64_t nb;
    const VvlBranch *b = vvl_branches(p, &nb);
    for (uint64_t i = 0; i < nb; i++) if ((b[i].flags & (VVL_B_OPEN | VVL_B_REMOVED)) == VVL_B_OPEN) return (int64_t)i;
    return -1;
}
int vvl_reaches(const Vvl *p, uint64_t from, uint64_t old, int all) {
    uint64_t nv;
    const VvlVersion *v = vvl_versions(p, &nv);
    int64_t r = vvl_find_version(p, from);
    if (r < 0 || old > from) return 0;
    if (!all) {
        while (v[r].number > old && v[r].parent != VVL_NONE && (r = vvl_find_version(p, v[r].parent)) >= 0) { }
        return r >= 0 && v[r].number == old;
    }
    uint8_t *mark = (uint8_t *)box_xcalloc((size_t)r + 1);            /* parents are older: one pass downwards sees all of them */
    int yes = 0;
    mark[r] = 1;
    for (int64_t i = r; i >= 0 && v[i].number >= old; i--) {
        if (!mark[i]) continue;
        if (v[i].number == old) { yes = 1; break; }
        int64_t q;
        if (v[i].parent != VVL_NONE && (q = vvl_find_version(p, v[i].parent)) >= 0) mark[q] = 1;
        if (v[i].second != VVL_NONE && (q = vvl_find_version(p, v[i].second)) >= 0) mark[q] = 1;
    }
    free(mark);
    return yes;
}

int vvl_counts_verify(const Vvl *p, char *err, size_t errlen) {
    VU_ERR;
    uint64_t nb;
    const VvlBranch *b = vvl_branches(p, &nb);
    uint64_t *n = (uint64_t *)box_xmalloc((size_t)(nb + 1) * 3 * sizeof *n);
    int rc = VU_OK;
    vvl_count(&p->st, n);
    for (uint64_t k = 0; k < nb && !rc; k++) {
        const uint64_t *o = n + 3 * k;
        if (b[k].forward != o[0] || b[k].backward != o[1] || b[k].versions != o[2])
            rc = VVL_BAD("%s: branch %.*s: %llu forward, %llu backward, %llu versions; its row says %llu, %llu, %llu", p->path, (int)b[k].name_len, vvl_text(p, b[k].name_off), VVL_U(o[0]), VVL_U(o[1]), VVL_U(o[2]),
                         VVL_U(b[k].forward), VVL_U(b[k].backward), VVL_U(b[k].versions));
    }
    free(n);
    return rc;
}

/* ================================================================ a new base */

static int vvl_base_bytes(const VvlBase *b, uint8_t **out, uint64_t *len, char *err, size_t errlen) {
    VvlState s;
    memset(&s, 0, sizeof s);
    memcpy(s.head.family, b->family, 16); memcpy(s.head.uid, b->uid, VCOL_UID_LEN);
    s.head.state = b->state ? b->state : 1;
    s.head.time = b->time ? b->time : vu_now_ms();
    s.head.next_version = b->next_version; s.head.most_diffs = b->most_diffs; s.head.most_percent = b->most_percent;
    s.head.ecc = b->ecc;
    s.head.sections = VVL_SECTIONS - 1;
    VvlLabel *keep = (VvlLabel *)box_xmalloc((size_t)(b->nlabels + 1) * sizeof *keep);      /* without those that were taken away */
    uint64_t nk = 0;
    for (uint64_t i = 0; i < b->nlabels; i++) if (b->labels[i].version != VVL_NONE) keep[nk++] = b->labels[i];
#define VVL_GIVE(which, ptr, n) s.sec[which].p = (uint8_t *)(uintptr_t)(const void *)(ptr); s.sec[which].rows = (ptr) ? (n) : 0; s.sec[which].bytes = s.sec[which].rows * vvl_width_of[which]
    VVL_GIVE(VVL_SEC_FILES, b->files, b->nfiles); VVL_GIVE(VVL_SEC_VERSIONS, b->versions, b->nversions); VVL_GIVE(VVL_SEC_BRANCHES, b->branches, b->nbranches);
    VVL_GIVE(VVL_SEC_LABELS, keep, nk); VVL_GIVE(VVL_SEC_CHANGES, b->changes, b->nchanges); VVL_GIVE(VVL_SEC_TEXTS, b->texts, b->ntexts);
#undef VVL_GIVE
    vvl_slots_make(&s);                                               /* the only section that is s's own */
    int rc = vvl_check(&s, 1, err, errlen);
    if (!rc) {
        vvl_count_put(&s, NULL);                                      /* on a copy of the rows: those of b stay */
        PlkDir dir[VVL_SECTIONS];
        uint64_t at = PLK_OFF_DIR + (uint64_t)(VVL_SECTIONS - 1) * VVL_DIR_LEN;
        for (uint32_t k = 1; k < VVL_SECTIONS; k++) {
            dir[k].section = k; dir[k].row_bytes = vvl_row_width(k, s.head.width);
            dir[k].off = at; dir[k].len = s.sec[k].bytes; dir[k].rows = s.sec[k].rows;
            at = VVL_UP8(at + dir[k].len);
        }
        s.head.base_len = at;
        uint8_t *o = (uint8_t *)box_xcalloc((size_t)at);
        for (uint32_t k = 1; k < VVL_SECTIONS; k++) {
            uint8_t *d = o + PLK_OFF_DIR + (uint64_t)(k - 1) * VVL_DIR_LEN;
            if (dir[k].len) memcpy(o + dir[k].off, s.sec[k].p, (size_t)dir[k].len);
            plk_swap(vvl_fields(k, s.head.width), o + dir[k].off, dir[k].rows, dir[k].row_bytes);
            memcpy(d, &dir[k], VVL_DIR_LEN);
            plk_swap(plk_f_dir, d, 1, VVL_DIR_LEN);
        }
        if (lku_head_put(o, &s.head, VCOL_SORT_VERSIONS)) { free(o); rc = vu_fail(err, errlen, VU_E_IO, "no random bytes for a uid"); } else { *out = o; *len = at; }
    }
    vvl_state_free(&s);
    free(keep);
    return rc;
}
int vvl_write(const char *path, const VvlBase *b, char *err, size_t errlen) {
    VU_ERR;
    V9Stat st; VvlBase own;
    if (b->ecc != 0 && b->ecc != 20 && b->ecc != 50 && b->ecc != 80) return vu_fail(err, errlen, VU_E_ARG, "ECC level %u: only 0, 20, 50, 80", b->ecc);
    if (!v9_stat(path, &st)) {                                        /* only one of the same family is replaced */
        VvlHead was;
        const int ok = lku_peek(path, VCOL_SORT_VERSIONS, &was) && !memcmp(was.family, b->family, 16);
        if (ok && lku_zero(b->uid, 0, VCOL_UID_LEN)) { own = *b; memcpy(own.uid, was.uid, VCOL_UID_LEN); b = &own; }
        if (!ok) return vu_fail(err, errlen, VU_E_EXISTS, "%s: there is a file of that name that is no lookup file of this family", path);
    }
    uint8_t *base = NULL;
    uint64_t n = 0;
    int rc = vvl_base_bytes(b, &base, &n, err, errlen);
    if (rc) return rc;
    const uint64_t e = plk_ecc_size(n, b->ecc);
    if (e == UINT64_MAX) { free(base); return vu_fail(err, errlen, VU_E_LIMIT, "%s: its base is too large for ECC of level %u", path, b->ecc); }
    uint8_t *ecc = (uint8_t *)box_xmalloc((size_t)(e ? e : 1));
    char *tmp = NULL;
    if (!(rc = plk_ecc_make(base, n, 0, b->ecc, 0, ecc, err, errlen)) && !(tmp = tmp_name(path, "new"))) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes for a file name");
    if (!rc) {
        int fd = v9_open(tmp, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0644);
        if (fd < 0) rc = VU_SYS(tmp);
        else {
            if (wall(fd, base, n, 0) || (e && wall(fd, ecc, e, n)) || v9_fsync(fd)) rc = VU_SYS(tmp);
            v9_close_fd(fd);
            if (!rc && v9_rename_replace(tmp, path)) rc = VU_SYS(path);
            if (rc) v9_unlink(tmp);
            else { char *d = vu_dir_of(path); v9_fsync_dir(d); free(d); }
        }
    }
    free(tmp); free(base); free(ecc);
    return rc;
}
int vvl_rewrite(Vvl *p, char *err, size_t errlen) {
    VU_ERR;
    if (!p->writer) return vu_fail(err, errlen, VU_E_ARG, "%s: not opened for changes", p->path);
    const VvlState *s = &p->st;
    VvlBase b;
    memset(&b, 0, sizeof b);
    memcpy(b.family, s->head.family, 16); memcpy(b.uid, s->head.uid, VCOL_UID_LEN);
    b.state = s->head.state; b.next_version = s->head.next_version; b.most_diffs = s->head.most_diffs; b.most_percent = s->head.most_percent; b.ecc = s->head.ecc;
    b.files = vvl_files(p, &b.nfiles); b.versions = vvl_versions(p, &b.nversions); b.branches = vvl_branches(p, &b.nbranches); b.labels = vvl_labels(p, &b.nlabels);
    b.changes = vvl_changes(p, &b.nchanges); b.texts = s->sec[VVL_SEC_TEXTS].p; b.ntexts = s->sec[VVL_SEC_TEXTS].bytes;
#ifdef _WIN32
    v9_close_fd(p->fd); p->fd = -1;                                   /* an open file cannot be replaced there */
#endif
    int rc = vvl_write(p->path, &b, err, errlen);
    if (p->fd >= 0) v9_close_fd(p->fd);
    if ((p->fd = v9_open(p->path, (O_RDWR | O_CLOEXEC) | O_BINARY)) < 0) return rc ? rc : VU_SYS(p->path);
    if (rc) return rc;
    VvlState old = p->st;
    memset(&p->st, 0, sizeof p->st);
    if ((rc = vvl_load(p, err, errlen))) { vvl_state_free(&p->st); p->st = old; p->writer = 0; }      /* to look at only: its places are those of the file before */
    else vvl_state_free(&old);
    return rc;
}

/* ================================================================ changes */

void vvl_log_put(PlkLog *l, uint32_t section, uint64_t row, const void *bytes, uint64_t n) {
    uint8_t *o = plk_log_item(l, section, PLK_WHAT_PUT, row, n);
    if (n) memcpy(o, bytes, (size_t)n);
    plk_swap(vvl_fields(section, 0), o, n / vvl_width_of[section], vvl_width_of[section]);
}
void vvl_log_add(PlkLog *l, uint32_t section, uint64_t was, const void *bytes, uint64_t n) {
    if (!n) return;
    uint8_t *o = plk_log_item(l, section, PLK_WHAT_ADD, was, n);
    memcpy(o, bytes, (size_t)n);
    plk_swap(vvl_fields(section, 0), o, n / vvl_width_of[section], vvl_width_of[section]);
}
void vvl_log_head(PlkLog *l, uint64_t next_version, uint64_t most_diffs, uint64_t most_percent) {
    uint8_t *o = plk_log_item(l, VVL_SEC_HEAD, PLK_WHAT_PUT, 0, 24);
    pgen_put64(o, next_version); pgen_put64(o + 8, most_diffs); pgen_put64(o + 16, most_percent);
}
int vvl_commit(Vvl *p, PlkLog *l, char *err, size_t errlen) {
    VU_ERR;
    int rc = VU_OK, files = 0;
    if (!p->writer) { plk_log_free(l); return vu_fail(err, errlen, VU_E_ARG, "%s: not opened for changes", p->path); }
    if (!l->items) { plk_log_free(l); return VU_OK; }
    VvlState t;
    vvl_state_copy(&p->st, &t);
    rc = vvl_apply(&t, l->p, l->n, 1, &files, err, errlen);
    if (!rc && files) vvl_slots_make(&t);
    if (!rc && !(rc = vvl_check(&t, 0, err, errlen))) vvl_count_put(&t, l);      /* one commit can move several branches away from their primes */
    if (p->st.head.old) {                                             /* the change goes into a new base in the form of today, in one step */
        plk_log_free(l);
        if (rc) { vvl_state_free(&t); return rc; }
        t.head.state = p->st.head.state + 1; t.head.time = vu_now_ms();
        vvl_state_free(&p->st);
        p->st = t;
        if ((rc = vvl_rewrite(p, err, errlen)) && p->fd >= 0) { char e2[300]; vvl_state_free(&p->st); if (vvl_load(p, e2, sizeof e2)) p->writer = 0; }      /* as it stands on the disk */
        return rc;
    }
    const uint64_t total = VVL_REC_HEAD + l->n, e = rc ? 0 : plk_ecc_size(total, t.head.ecc);
    if (!rc && e == UINT64_MAX) rc = vu_fail(err, errlen, VU_E_LIMIT, "%s: one change too large for its ECC", p->path);
    uint8_t *rec = NULL;
    if (!rc) {
        rec = (uint8_t *)box_xmalloc((size_t)(total + e));
        const int64_t now = vu_now_ms();
        memcpy(rec, "PLOG", 4);
        pgen_put64(rec + 8, p->st.head.state + 1); pgen_put64(rec + 16, (uint64_t)now); pgen_put64(rec + 24, l->n);
        memcpy(rec + VVL_REC_HEAD, l->p, (size_t)l->n);
        plk_p32(rec + 4, v5_crc(p->st.crc, rec + 8, total - 8));
        if (!(rc = plk_ecc_make(rec, total, p->st.end, t.head.ecc, 1, rec + total, err, errlen))) {
            if (wall(p->fd, rec, total + e, p->st.end) || v9_ftruncate(p->fd, p->st.end + total + e) || v9_fsync(p->fd)) {
                rc = VU_SYS(p->path);
                if (!v9_ftruncate(p->fd, p->st.end)) v9_fsync(p->fd);
            } else { t.head.state = p->st.head.state + 1; t.head.time = now; t.crc = plk_g32(rec + 4); t.records = p->st.records + 1; t.end = p->st.end + total + e; }
        }
    }
    free(rec);
    plk_log_free(l);
    if (rc) { vvl_state_free(&t); return rc; }
    vvl_state_free(&p->st);
    p->st = t;
    const uint64_t logged = p->st.end - p->log_at;
    if (logged > VVL_REWRITE_AT && logged > p->st.head.base_len / 4) {      /* the change stands already; this is only for speed */
        char e2[256];
        if (vvl_rewrite(p, e2, sizeof e2)) VCOL_LOG_WARN(VCOL_SUB_UTILS, "%s: its log could not be written into a new base: %s", p->path, e2);
    }
    return VU_OK;
}

#undef PLK_DIR_LEN
#undef PLK_ITEM_HEAD
#undef VVL_DIR_LEN
#undef VVL_REC_HEAD
#undef VVL_ITEM_HEAD
#undef VVL_MOST
#undef VVL_REWRITE_AT
#undef VVL_UP8
#undef VVL_BAD
#undef VVL_U
#undef VVL_ROWS
#endif
