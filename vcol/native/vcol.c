/* libvcol: the public C API (native/vcol.h) over the VCL9 reader and writer. No Python, no NumPy: logical columns in, logical columns out. */
#include "v9os.h"
#include "vcol.h"

#include <stdarg.h>

#include "vcol9_read.h"
#include "vcol9_write.h"

#define NO_COL 0xFFFFFFFFu
#define LEVEL_DEFAULT 6

static const char *UNITS[10] = {"Y", "M", "W", "D", "h", "m", "s", "ms", "us", "ns"};
static const double POW10[7] = {1.0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6};

const char *vcol_version(void) { return "0.0.0"; }
const char *vcol_unit_name(int unit) { return unit >= 0 && unit < 10 ? UNITS[unit] : NULL; }

static int errf(char *err, size_t errlen, const char *fmt, ...) {
    if (err && errlen) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(err, errlen, fmt, ap);
        va_end(ap);
    }
    return -1;
}

/* ------------------------------------------------------------------------------------------------------------ reading */
struct vcol_file {
    V9File *f;
    uint64_t nrows;
    uint32_t n;              /* logical columns */
    uint32_t *phys;          /* physical index of each */
    char **names;
    uint32_t perm;           /* physical index of the row permutation, or NO_COL */
};

static void file_free(vcol_file *vf) {
    if (!vf) return;
    if (vf->names) { for (uint32_t i = 0; i < vf->n; i++) free(vf->names[i]); free(vf->names); }
    free(vf->phys);
    if (vf->f) v9_close(vf->f);
    free(vf);
}

static vcol_file *wrap(V9File *f, char *err, size_t errlen) {
    vcol_file *vf = calloc(1, sizeof *vf);
    if (!vf) { v9_close(f); errf(err, errlen, "out of memory"); return NULL; }
    vf->f = f;
    vf->nrows = v9_nrows(f);
    vf->perm = NO_COL;
    uint32_t np = v9_ncols(f);
    vf->phys = malloc((np ? np : 1) * sizeof(uint32_t));
    vf->names = calloc(np ? np : 1, sizeof(char *));
    if (!vf->phys || !vf->names) { file_free(vf); errf(err, errlen, "out of memory"); return NULL; }
    for (uint32_t i = 0; i < np; i++) {
        uint32_t l;
        const char *nm = v9_col_name(f, i, &l);
        int kind = v9_col_kind(f, i);
        if (kind == V9_PERM) {
            if (vf->perm != NO_COL || v9_col_itemsize(f, i) != 4) { file_free(vf); errf(err, errlen, "bad row permutation column"); return NULL; }
            vf->perm = i;
            continue;
        }
        if (!l || nm[0] == 0) continue;                                         /* hidden: validity columns, merged keys */
        uint32_t valid = v9_col_valid(f, i);
        if (valid != NO_COL && (valid >= np || v9_col_itemsize(f, valid) != 1)) { file_free(vf); errf(err, errlen, "bad validity column"); return NULL; }
        if (kind == V9_DATETIME && (v9_col_param(f, i) < 0 || v9_col_param(f, i) > 9)) { file_free(vf); errf(err, errlen, "bad datetime column"); return NULL; }
        if (kind == V9_TEXT && v9_col_dtype(f, i) < 5) { file_free(vf); errf(err, errlen, "bad text column"); return NULL; }
        char *z = malloc((size_t)l + 1);
        if (!z) { file_free(vf); errf(err, errlen, "out of memory"); return NULL; }
        memcpy(z, nm, l);
        z[l] = 0;
        vf->names[vf->n] = z;
        vf->phys[vf->n++] = i;
    }
    return vf;
}

vcol_file *vcol_open_path(const char *path, int flags, char *err, size_t errlen) {
    V9File *f = v9_open_path(path, flags & VCOL_SKIP_CRC ? V9_SKIP_CRC : 0, err, errlen);
    return f ? wrap(f, err, errlen) : NULL;
}

vcol_file *vcol_open_mem(const void *buf, uint64_t len, int flags, char *err, size_t errlen) {
    V9File *f = v9_open_buf((const uint8_t *)buf, len, flags & VCOL_SKIP_CRC ? V9_SKIP_CRC : 0, err, errlen);
    return f ? wrap(f, err, errlen) : NULL;
}

void vcol_close(vcol_file *f) { file_free(f); }
uint64_t vcol_nrows(const vcol_file *f) { return f->nrows; }
uint32_t vcol_ncols(const vcol_file *f) { return f->n; }

int vcol_info_get(const vcol_file *vf, uint32_t col, vcol_info *o) {
    if (col >= vf->n) return -1;
    uint32_t p = vf->phys[col];
    int kind = v9_col_kind(vf->f, p), dt = v9_col_dtype(vf->f, p);
    memset(o, 0, sizeof *o);
    o->name = vf->names[col];
    o->name_len = (uint32_t)strlen(vf->names[col]);
    o->nullable = v9_col_valid(vf->f, p) != NO_COL;
    int scale = v9_col_scale(vf->f, p);
    if (scale >= 0) { o->type = VCOL_DECIMAL; o->scale = scale; return 0; }
    switch (kind) {
    case V9_TEXT: o->type = VCOL_TEXT; return 0;
    case V9_BOOL: o->type = VCOL_BOOL; return 0;
    case V9_DATETIME: o->type = VCOL_DATETIME; o->unit = v9_col_param(vf->f, p); return 0;
    case V9_SCALED: o->type = VCOL_FLOAT; o->bits = 64; return 0;
    default: break;
    }
    if (dt >= 1 && dt <= 4) { o->type = VCOL_INT; o->bits = 8 << (dt - 1); }
    else if (dt >= 5 && dt <= 8) { o->type = VCOL_UINT; o->bits = 8 << (dt - 5); }
    else if (dt == 9) { o->type = VCOL_FLOAT; o->bits = 32; }
    else if (dt == 10) { o->type = VCOL_FLOAT; o->bits = 64; }
    else if (dt == 11) { o->type = VCOL_FLOAT; o->bits = 16; }
    else return -1;
    return 0;
}

int64_t vcol_find(const vcol_file *vf, const char *name) {
    for (uint32_t i = 0; i < vf->n; i++) if (strcmp(vf->names[i], name) == 0) return i;
    return -1;
}

void vcol_free(void *p) { free(p); }

void vcol_column_free(vcol_column *c) {
    if (!c) return;
    free(c->data); free(c->valid); free(c->offsets); free(c->text); free(c->ids);
    memset(c, 0, sizeof *c);
}

/* dst[p[i]] = src[i] for every row (the stored order of a clustered file back to the original order) */
static void scatter(uint8_t *dst, const uint8_t *src, const uint32_t *p, uint64_t n, size_t isz) {
    switch (isz) {
    case 1: for (uint64_t i = 0; i < n; i++) dst[p[i]] = src[i]; break;
    case 2: for (uint64_t i = 0; i < n; i++) memcpy(dst + 2 * (uint64_t)p[i], src + 2 * i, 2); break;
    case 4: for (uint64_t i = 0; i < n; i++) memcpy(dst + 4 * (uint64_t)p[i], src + 4 * i, 4); break;
    case 8: for (uint64_t i = 0; i < n; i++) memcpy(dst + 8 * (uint64_t)p[i], src + 8 * i, 8); break;
    default: for (uint64_t i = 0; i < n; i++) memcpy(dst + isz * (uint64_t)p[i], src + isz * i, isz);
    }
}

static inline uint64_t get_id(const uint8_t *b, size_t isz, uint64_t i) {
    if (isz == 1) return b[i];
    if (isz == 2) { uint16_t v; memcpy(&v, b + 2 * i, 2); return v; }
    uint32_t v; memcpy(&v, b + 4 * i, 4); return v;
}

/* the string table as a dictionary: dict_n + 1 offsets, the bytes, and the ids of the rows (original order) */
static int build_dict(V9File *f, uint32_t pcol, const uint8_t *ids, size_t isz, const uint8_t *valid, uint64_t n, vcol_column *o, char *err, size_t errlen) {
    const uint8_t *blob;
    uint64_t blen;
    if (v9_text_table(f, pcol, &blob, &blen, err, errlen)) return -1;
    uint32_t cnt = v9_col_count(f, pcol);
    uint64_t head = 4 * ((uint64_t)cnt + 1);
    if (blen < head) return errf(err, errlen, "string table too short");
    o->offsets = malloc(((uint64_t)cnt + 1) * 8);
    o->ids = malloc(n ? n * 4 : 4);
    if (!o->offsets || !o->ids) return errf(err, errlen, "out of memory");
    uint32_t prev = 0, first = 0;
    for (uint64_t k = 0; k <= cnt; k++) {
        uint32_t a;
        memcpy(&a, blob + 4 * k, 4);
        if (k == 0) first = a;
        if (a < prev || a < first || a - first > blen - head) return errf(err, errlen, "bad string offsets");
        o->offsets[k] = a - first;
        prev = a;
    }
    o->text_len = o->offsets[cnt];
    o->text = malloc(o->text_len ? o->text_len : 1);
    if (!o->text) return errf(err, errlen, "out of memory");
    memcpy(o->text, blob + head + first, o->text_len);
    o->dict_n = cnt;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t id = get_id(ids, isz, i);
        if (id >= cnt) {
            if (cnt || !valid || valid[i]) return errf(err, errlen, "text id out of range");
            id = 0;
        }
        o->ids[i] = (uint32_t)id;
    }
    return 0;
}

/* strings of the ids (original row order): offsets + bytes; nulls are empty strings */
static int build_text(V9File *f, uint32_t pcol, const uint8_t *ids, size_t isz, const uint8_t *valid, uint64_t n, vcol_column *o, char *err, size_t errlen) {
    const uint8_t *blob;
    uint64_t blen;
    if (v9_text_table(f, pcol, &blob, &blen, err, errlen)) return -1;
    uint32_t cnt = v9_col_count(f, pcol);
    uint64_t head = 4 * ((uint64_t)cnt + 1);
    if (blen < head) return errf(err, errlen, "string table too short");
    const uint8_t *body = blob + head;
    uint64_t blen_body = blen - head;
    o->offsets = malloc((n + 1) * 8);
    if (!o->offsets) return errf(err, errlen, "out of memory");
    o->offsets[0] = 0;
    uint64_t total = 0;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t id = get_id(ids, isz, i);
        if (id >= cnt && cnt) return errf(err, errlen, "text id out of range");
        if (!cnt) { if (!valid || valid[i]) return errf(err, errlen, "text id out of range"); }
        else if (!valid || valid[i]) {
            uint32_t a, b;
            memcpy(&a, blob + 4 * id, 4);
            memcpy(&b, blob + 4 * (id + 1), 4);
            if (a > b || b > blen_body) return errf(err, errlen, "bad string offsets");
            total += b - a;
        }
        o->offsets[i + 1] = total;
    }
    o->text = malloc(total ? total : 1);
    if (!o->text) return errf(err, errlen, "out of memory");
    o->text_len = total;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t len = o->offsets[i + 1] - o->offsets[i];
        if (!len) continue;
        uint64_t id = get_id(ids, isz, i);
        uint32_t a;
        memcpy(&a, blob + 4 * id, 4);
        memcpy(o->text + o->offsets[i], body + a, len);
    }
    return 0;
}

int vcol_read_columns(vcol_file *vf, const uint32_t *cols, uint32_t n, vcol_column *out, uint32_t threads, int flags, char *err, size_t errlen) {
    V9File *f = vf->f;
    uint64_t rows = vf->nrows;
    memset(out, 0, n * sizeof *out);
    for (uint32_t k = 0; k < n; k++) if (cols[k] >= vf->n) return errf(err, errlen, "no such column");
    uint32_t cap = 2 * n + 1;
    uint32_t *want = calloc(cap, sizeof(uint32_t));
    void **outs = calloc(cap, sizeof(void *));
    uint32_t nw = 0, vi0 = 0;
    int rc = -1;
    uint32_t *perm = NULL;
    uint8_t *seen = NULL;
    if (!want || !outs) { errf(err, errlen, "out of memory"); goto done; }
    for (uint32_t k = 0; k < n; k++) want[nw++] = vf->phys[cols[k]];
    vi0 = nw;
    for (uint32_t k = 0; k < n; k++) { uint32_t v = v9_col_valid(f, vf->phys[cols[k]]); if (v != NO_COL) want[nw++] = v; }
    uint32_t permi = NO_COL;
    if (vf->perm != NO_COL) { permi = nw; want[nw++] = vf->perm; }
    for (uint32_t k = 0; k < nw; k++) {
        outs[k] = malloc(rows * (uint64_t)v9_col_itemsize(f, want[k]) + 8);
        if (!outs[k]) { errf(err, errlen, "out of memory"); goto done; }
    }
    if (v9_read_columns(f, want, nw, (void *const *)outs, threads, err, errlen)) goto done;
    if (permi != NO_COL) {
        perm = outs[permi];
        seen = calloc(rows ? rows : 1, 1);
        if (!seen) { errf(err, errlen, "out of memory"); goto done; }
        for (uint64_t i = 0; i < rows; i++) {
            if (perm[i] >= rows || seen[perm[i]]) { errf(err, errlen, "row permutation is not a bijection"); goto done; }
            seen[perm[i]] = 1;
        }
    }
    uint32_t vk = vi0;
    for (uint32_t k = 0; k < n; k++) {
        uint32_t pc = vf->phys[cols[k]];
        vcol_column *o = &out[k];
        vcol_info in;
        vcol_info_get(vf, cols[k], &in);
        o->name = in.name; o->name_len = in.name_len; o->type = in.type; o->bits = in.bits; o->unit = in.unit; o->scale = in.scale; o->n = rows;
        size_t isz = (size_t)v9_col_itemsize(f, pc);
        uint8_t *data = outs[k], *valid = NULL;
        if (v9_col_valid(f, pc) != NO_COL) {
            valid = outs[vk]; outs[vk++] = NULL;
            for (uint64_t i = 0; i < rows; i++) valid[i] = valid[i] != 0;
            if (perm) {
                uint8_t *t = malloc(rows ? rows : 1);
                if (!t) { errf(err, errlen, "out of memory"); free(valid); goto done; }
                scatter(t, valid, perm, rows, 1);
                free(valid);
                valid = t;
            }
        }
        o->valid = valid;
        if (in.type == VCOL_TEXT) {
            uint8_t *ids = data;
            if (perm) {
                ids = malloc(rows * isz + 8);
                if (!ids) { errf(err, errlen, "out of memory"); goto done; }
                scatter(ids, data, perm, rows, isz);
            }
            int r = (flags & VCOL_DICTIONARY) ? build_dict(f, pc, ids, isz, valid, rows, o, err, errlen) : build_text(f, pc, ids, isz, valid, rows, o, err, errlen);
            if (perm) free(ids);
            if (r) goto done;
            continue;
        }
        if (in.type == VCOL_FLOAT && in.bits == 64 && v9_col_kind(f, pc) == V9_SCALED) {
            int sc = v9_col_param(f, pc);
            double div = POW10[sc < 0 ? 0 : sc > 6 ? 6 : sc];
            for (uint64_t i = 0; i < rows; i++) {
                int64_t v;
                memcpy(&v, data + 8 * i, 8);
                double d = (double)v / div;
                memcpy(data + 8 * i, &d, 8);
            }
        } else if (in.type == VCOL_BOOL) {
            for (uint64_t i = 0; i < rows; i++) data[i] = data[i] != 0;
        }
        if (perm) {
            uint8_t *t = malloc(rows * isz + 8);
            if (!t) { errf(err, errlen, "out of memory"); goto done; }
            scatter(t, data, perm, rows, isz);
            o->data = t;
        } else {
            o->data = data;
            outs[k] = NULL;                                           /* handed over */
        }
    }
    rc = 0;
done:
    if (rc) for (uint32_t k = 0; k < n; k++) vcol_column_free(&out[k]);
    if (outs) for (uint32_t k = 0; k < nw; k++) free(outs[k]);
    free(outs); free(want); free(seen);
    return rc;
}

int vcol_read(vcol_file *f, uint32_t col, vcol_column *out, char *err, size_t errlen) { return vcol_read_columns(f, &col, 1, out, 0, 0, err, errlen); }
int vcol_verify(vcol_file *f, char *err, size_t errlen) { return v9_verify(f->f, err, errlen); }

/* ------------------------------------------------------------------------------------------------------------ writing */
struct vcol_table {
    uint64_t nrows;
    uint32_t n, cap;
    V9TCol *c;
    char **names;
    void **own;              /* arrays the table allocated (text expanded from dictionary form) */
    uint32_t nown;
};

vcol_table *vcol_table_new(uint64_t nrows) {
    vcol_table *t = calloc(1, sizeof *t);
    if (t) t->nrows = nrows;
    return t;
}

void vcol_table_free(vcol_table *t) {
    if (!t) return;
    for (uint32_t i = 0; i < t->n; i++) free(t->names[i]);
    for (uint32_t i = 0; i < t->nown; i++) free(t->own[i]);
    free(t->own); free(t->names); free(t->c); free(t);
}

void vcol_options_default(vcol_options *o) {
    memset(o, 0, sizeof *o);
    o->level = LEVEL_DEFAULT; o->bss = o->delta = o->bits = 1;
}

/* valid UTF-8 (no overlong forms, surrogates or values above U+10FFFF) */
static int utf8_ok(const uint8_t *s, uint64_t n) {
    uint64_t i = 0;
    while (i < n) {
        uint8_t c = s[i];
        if (c < 0x80) { i++; continue; }
        uint64_t l = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
        if (c < 0xC2 || c > 0xF4 || i + l > n) return 0;
        for (uint64_t k = 1; k < l; k++) if ((s[i + k] & 0xC0) != 0x80) return 0;
        if (l == 3) { uint32_t u = ((c & 15u) << 12) | ((s[i + 1] & 63u) << 6) | (s[i + 2] & 63u); if (u < 0x800 || (u >= 0xD800 && u < 0xE000)) return 0; }
        if (l == 4) { uint32_t u = ((c & 7u) << 18) | ((s[i + 1] & 63u) << 12) | ((s[i + 2] & 63u) << 6) | (s[i + 3] & 63u); if (u < 0x10000 || u > 0x10FFFF) return 0; }
        i += l;
    }
    return 1;
}

int vcol_table_add(vcol_table *t, const vcol_column *c, char *err, size_t errlen) {
    if (c->n != t->nrows) return errf(err, errlen, "column %s has %llu rows, the table has %llu", c->name ? c->name : "?", (unsigned long long)c->n, (unsigned long long)t->nrows);
    if (!c->name || !c->name[0] || (!c->name_len && !c->name[0])) return errf(err, errlen, "column names must not be empty");
    uint32_t nl = c->name_len ? c->name_len : (uint32_t)strlen(c->name);
    if (nl > 65000 || memchr(c->name, 0, nl)) return errf(err, errlen, "bad column name");
    for (uint32_t i = 0; i < t->n; i++) if (strlen(t->names[i]) == nl && memcmp(t->names[i], c->name, nl) == 0) return errf(err, errlen, "duplicate column name %.*s", (int)nl, c->name);
    V9TCol v;
    memset(&v, 0, sizeof v);
    v.valid = c->valid;
    int b = c->bits;
    switch (c->type) {
    case VCOL_INT:
    case VCOL_UINT:
        if (b != 8 && b != 16 && b != 32 && b != 64) return errf(err, errlen, "%.*s: bits must be 8, 16, 32 or 64", (int)nl, c->name);
        v.kind = V9T_NUM; v.dtype = (c->type == VCOL_INT ? 1 : 5) + (b == 8 ? 0 : b == 16 ? 1 : b == 32 ? 2 : 3);
        break;
    case VCOL_FLOAT:
        if (b != 16 && b != 32 && b != 64) return errf(err, errlen, "%.*s: bits must be 16, 32 or 64", (int)nl, c->name);
        v.kind = V9T_NUM; v.dtype = b == 16 ? 11 : b == 32 ? 9 : 10;
        break;
    case VCOL_BOOL: v.kind = V9T_BOOL; break;
    case VCOL_DATETIME:
        if (c->unit < 0 || c->unit > 9) return errf(err, errlen, "%.*s: bad datetime unit", (int)nl, c->name);
        v.kind = V9T_DATETIME; v.unit = c->unit; v.valid = NULL;
        break;
    case VCOL_DECIMAL:
        if (c->scale < 0 || c->scale > 18) return errf(err, errlen, "%.*s: decimal places must be 0..18", (int)nl, c->name);
        v.kind = V9T_NUM; v.dtype = 4; v.scale1 = c->scale + 1;
        break;
    case VCOL_TEXT: {
        uint64_t m = c->ids ? c->dict_n : c->n;                      /* strings described by offsets */
        if (!c->offsets || (!c->text && c->text_len)) return errf(err, errlen, "%.*s: text needs offsets and bytes", (int)nl, c->name);
        if (c->offsets[0] != 0) return errf(err, errlen, "%.*s: offsets must start at 0", (int)nl, c->name);
        for (uint64_t i = 0; i < m; i++) if (c->offsets[i + 1] < c->offsets[i]) return errf(err, errlen, "%.*s: offsets must not decrease", (int)nl, c->name);
        if (c->offsets[m] > c->text_len) return errf(err, errlen, "%.*s: offsets reach past the text", (int)nl, c->name);
        if (!utf8_ok((const uint8_t *)c->text, c->offsets[m])) return errf(err, errlen, "%.*s: text is not valid UTF-8", (int)nl, c->name);
        for (uint64_t i = 0; i < m; i++) {                          /* a character must not straddle two strings */
            uint64_t o = c->offsets[i];
            if (o < c->offsets[m] && ((uint8_t)c->text[o] & 0xC0) == 0x80) return errf(err, errlen, "%.*s: a string starts inside a character", (int)nl, c->name);
        }
        v.kind = V9T_TEXT_ARROW; v.offsets = (const int64_t *)c->offsets; v.text = (const uint8_t *)c->text;
        if (c->ids) {                                               /* dictionary form: expand to one string per row */
            uint64_t total = 0;
            for (uint64_t i = 0; i < c->n; i++) {
                if (c->ids[i] >= m) return errf(err, errlen, "%.*s: id %u is outside the dictionary", (int)nl, c->name, c->ids[i]);
                total += c->offsets[c->ids[i] + 1] - c->offsets[c->ids[i]];
            }
            uint64_t *eo = malloc((c->n + 1) * 8);
            char *et = malloc(total ? total : 1);
            void **own = realloc(t->own, (t->nown + 2) * sizeof *own);
            if (own) t->own = own;
            if (!eo || !et || !own) { free(eo); free(et); return errf(err, errlen, "out of memory"); }
            uint64_t at = 0;
            for (uint64_t i = 0; i < c->n; i++) {
                uint64_t a = c->offsets[c->ids[i]], l = c->offsets[c->ids[i] + 1] - a;
                eo[i] = at;
                memcpy(et + at, c->text + a, l);
                at += l;
            }
            eo[c->n] = at;
            t->own[t->nown++] = eo; t->own[t->nown++] = et;
            v.offsets = (const int64_t *)eo; v.text = (const uint8_t *)et;
        }
        break;
    }
    default: return errf(err, errlen, "%.*s: unknown column type %d", (int)nl, c->name, c->type);
    }
    if (c->type != VCOL_TEXT && !c->data) return errf(err, errlen, "%.*s: no data", (int)nl, c->name);
    v.data = c->data;
    if (t->n == t->cap) {
        uint32_t nc = t->cap ? t->cap * 2 : 8;
        V9TCol *a = realloc(t->c, nc * sizeof *a);
        char **nm = realloc(t->names, nc * sizeof *nm);
        if (a) t->c = a;
        if (nm) t->names = nm;
        if (!a || !nm) return errf(err, errlen, "out of memory");
        t->cap = nc;
    }
    char *z = malloc((size_t)nl + 1);
    if (!z) return errf(err, errlen, "out of memory");
    memcpy(z, c->name, nl);
    z[nl] = 0;
    t->names[t->n] = z;
    v.name = z; v.name_len = nl;
    t->c[t->n++] = v;
    return 0;
}

static int write_opts(const vcol_table *t, const vcol_options *in, V9TOpts *o, char *err, size_t errlen) {
    vcol_options d;
    if (!in) { vcol_options_default(&d); in = &d; }
    if (!t->n) return errf(err, errlen, "empty table");
    if (!t->nrows) return errf(err, errlen, "empty table");
    if (!in->zero && (in->level < 1 || in->level > 22)) return errf(err, errlen, "level must be 1..22");
    memset(o, 0, sizeof *o);
    int lv = in->zero ? -1 : in->level;
    o->w.level = lv; o->w.store_level = lv; o->w.decide_level = -1;
    o->w.allow = (in->bss ? V9W_BSS : 0) | (in->delta ? V9W_DELTA : 0) | (in->bits ? V9W_BITS : 0);
    o->w.threads = in->threads;
    o->raw_text = in->zero; o->scale_level = in->zero ? LEVEL_DEFAULT : in->level;
    o->cluster_col = -1;
    if (in->cluster_by) {
        for (uint32_t i = 0; i < t->n; i++) if (strcmp(t->names[i], in->cluster_by) == 0) o->cluster_col = (int)i;
        if (o->cluster_col < 0) return errf(err, errlen, "cluster_by: no column named %s", in->cluster_by);
    }
    return 0;
}

int vcol_write_path(vcol_table *t, const char *path, const vcol_options *opts, uint64_t *file_size, char *err, size_t errlen) {
    V9TOpts o;
    if (write_opts(t, opts, &o, err, errlen)) return -1;
    uint64_t sz = 0;
    int rc = v9t_write(path, t->c, t->n, t->nrows, &o, &sz, err, errlen);
    if (file_size) *file_size = sz;
    return rc ? -1 : 0;
}

/* The writer takes a path. In memory means an anonymous file: memfd on Linux, otherwise a private temporary file (in $TMPDIR) that is removed at once;
 * on Windows a temporary file that is removed after it was read back. */
#ifdef _WIN32
#define DROP() unlink(path)
#else
#define DROP() ((void)0)
#endif
int vcol_write_mem(vcol_table *t, const vcol_options *opts, void **buf, uint64_t *len, char *err, size_t errlen) {
    V9TOpts o;
    *buf = NULL; *len = 0;
    if (write_opts(t, opts, &o, err, errlen)) return -1;
    int fd = -1;
    char path[600];
    path[0] = 0;
#ifdef _WIN32
    char tdir[MAX_PATH];
    DWORD tn = GetTempPathA((DWORD)sizeof tdir, tdir);
    if (!tn || tn >= sizeof tdir) return errf(err, errlen, "cannot find the temporary directory");
    char tok[17];
    v9_token(tok);
    snprintf(path, sizeof path, "%svcol-%s.tmp", tdir, tok);
    {   /* created exclusively first, under a name with 64 random bits (the writer then rewrites it) */
        FILE *pre = v9_fopen_excl(path);
        if (!pre) return errf(err, errlen, "cannot create a temporary file: %s", strerror(errno));
        fclose(pre);
    }
    uint64_t sz = 0;
    int rc = v9t_write(path, t->c, t->n, t->nrows, &o, &sz, err, errlen);
    if (rc) { unlink(path); return -1; }
    fd = open(path, O_RDONLY | O_BINARY);
    if (fd < 0) { unlink(path); return errf(err, errlen, "cannot read back the written image"); }
#else
#if defined(__linux__)
    fd = memfd_create("vcol", MFD_CLOEXEC);
    if (fd >= 0) snprintf(path, sizeof path, "/proc/self/fd/%d", fd);
#endif
    if (fd < 0) {
        char tmpl[512];
        const char *d = getenv("TMPDIR");
        snprintf(tmpl, sizeof tmpl, "%s/vcolXXXXXX", d && *d ? d : "/var/tmp");
        fd = mkstemp(tmpl);
        if (fd < 0) return errf(err, errlen, "cannot create a temporary file: %s", strerror(errno));
        unlink(tmpl);
        snprintf(path, sizeof path, "/dev/fd/%d", fd);
    }
    uint64_t sz = 0;
    int rc = v9t_write(path, t->c, t->n, t->nrows, &o, &sz, err, errlen);
    if (rc) { close(fd); return -1; }
#endif
    V9Stat st;
    if (v9_fstat(fd, &st) != 0 || (uint64_t)st.st_size != sz) { close(fd); DROP(); return errf(err, errlen, "cannot read back the written image"); }
    uint8_t *m = malloc(sz ? sz : 1);
    if (!m) { close(fd); DROP(); return errf(err, errlen, "out of memory"); }
    uint64_t got = 0;
    while (got < sz) {
        int64_t r = v9_pread(fd, m + got, sz - got, got);
        if (r <= 0) { if (r < 0 && errno == EINTR) continue; free(m); close(fd); DROP(); return errf(err, errlen, "cannot read back the written image"); }
        got += (uint64_t)r;
    }
    close(fd);
    DROP();
    *buf = m; *len = sz;
    return 0;
}
