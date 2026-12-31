/* cleanup.c: see cleanup.h. To be included by vcol.c after utils/recovery/recovery.c; compiled by itself it is empty. */
#ifndef VCOL_UTILS_INSIDE
typedef int cln_part_of_vcol_c;
#else
#include "cleanup.h"
#include "../checkpoints/checkpoints.h"
#include "../recovery/recovery.h"
#ifndef _WIN32
#include <sys/statvfs.h>
#endif

#define CLN_ROWS 65536u                                               /* rows compared at once, at most */
#define CLN_BYTES (64ull << 20)                                       /* and about so many bytes of the file */
#define CLN_TRIES 12u
#define CLN_APART (1ull << 20)                                        /* from this size on a table is written again beside its file, and the lock is only held to put it there */
#define CLN_AGAIN 3                                                   /* so often, when others write meanwhile */
#define CLN_COME (16ull << 20)                                        /* what came meanwhile is added under the lock, up to so many bytes */

struct ClnFile;
static _Thread_local struct ClnFile *cln_mine;                        /* the file that this thread cleans: its own locks do not wait for that */
static int cln_gate(void *ctx, int on);
static void cln_say(int level, const char *file, const char *text, const char *why) {
    if (!VCOL_LOG_ON(VCOL_SUB_WRITER, level)) return;
    const vcol_kv kv[2] = {{"path", VCOL_KV_NAME, {.s = file}}, {"reason", VCOL_KV_STR, {.s = why}}};
    vcol_log_fields_at(level, VCOL_SUB_WRITER, __FILE__, __LINE__, __func__, text, kv, why ? 2 : 1);
}
/* bytes that this user may still write in the folder of the file; UINT64_MAX: not known */
static uint64_t cln_space(const char *file) {
    char *d = vu_dir_of(file);
    uint64_t n = UINT64_MAX;
#ifdef _WIN32
    wchar_t *w = sys_wide(d);
    ULARGE_INTEGER a;
    if (w && GetDiskFreeSpaceExW(w, &a, NULL, NULL)) n = a.QuadPart;
    free(w);
#else
    struct statvfs v;
    if (!statvfs(d, &v)) n = (uint64_t)v.f_bavail * (uint64_t)v.f_frsize;
#endif
    free(d);
    return n;
}
static int cln_room(const char *file, char *err, size_t errlen) {
    V9Stat st;
    if (v9_stat(file, &st)) return VU_SYS(file);
    const uint64_t size = (uint64_t)st.st_size, need = size + size / 4 + (1u << 20), have = cln_space(file);
    return have >= need ? VU_OK : vu_fail(err, errlen, VU_E_FULL, "%s: %llu bytes are needed beside it to write it again, %llu are free", file, (unsigned long long)need, (unsigned long long)have);
}

/* ================================================================ do two tables show the same */

/* 128 bits for a row. Against mistakes of a writer, not against somebody who looks for two rows with the same number */
typedef struct { uint64_t a, b; } ClnSum;
static inline void cln_word(ClnSum *h, uint64_t w) { h->a = mix64(h->a ^ w); h->b = mix64(h->b + w * 0xD6E8FEB86659FD93ull); }
static void cln_bytes(ClnSum *h, const uint8_t *p, uint64_t n) {
    uint64_t w;
    cln_word(h, n);
    for (; n >= 8; p += 8, n -= 8) { memcpy(&w, p, 8); cln_word(h, w); }
    if (n) { w = 0; memcpy(&w, p, (size_t)n); cln_word(h, w); }
}
/* the text of a tree, graph, state machine, table or code, as V5_UNIFORM gives it: the fields can stand in another order once segments became one, so the order of members whose names are marked
 * (1: a meaning, 2: a field) does not count. That of all others does: they are JSON that somebody stored. No recursion: a tree can be deeper than a stack */
typedef struct { ClnSum sum, key; int object, named, marked; } ClnLevel;
static void cln_fields(ClnSum *h, const uint8_t *p, uint64_t n) {
    ClnLevel few[32], *l = few;
    uint64_t cap = 32, d = 0;
    memset(&l[0], 0, sizeof *l);
    for (uint64_t i = 0; i < n;) {
        const uint8_t c = p[i];
        ClnSum v = {0, 0};
        if (c == ',' || c == ':' || c == ' ' || c == '\n') { i++; continue; }
        if (c == '{' || c == '[') {
            if (++d == cap) {
                ClnLevel *m = (ClnLevel *)edit_xmalloc((size_t)(cap * 2) * sizeof *m);
                memcpy(m, l, (size_t)cap * sizeof *m);
                if (l != few) free(l);
                l = m; cap *= 2;
            }
            memset(&l[d], 0, sizeof *l);
            l[d].object = c == '{';
            i++;
            continue;
        }
        if ((c == '}' || c == ']') && d) { v = l[d].sum; cln_word(&v, c); d--; i++; }
        else {
            const uint64_t from = i;
            i += c == 2 ? 2 : 1;                                      /* the mark of a field stands before its name */
            if (c == '"' || c == 2) { while (i < n && p[i] != '"') i += p[i] == '\\' ? 2 : 1; i++; }
            else while (i < n && p[i] != ',' && p[i] != '}' && p[i] != ']' && p[i] != ' ' && p[i] != '\n') i++;
            if (i > n) i = n;
            cln_bytes(&v, p + from, i - from);
            if (l[d].object && !l[d].named) { l[d].key = v; l[d].named = 1; l[d].marked = c == 2 || (from + 1 < n && p[from + 1] == 1); continue; }
        }
        ClnLevel *o = &l[d];
        o->named = 0;
        if (o->marked) { cln_word(&o->key, v.a); cln_word(&o->key, v.b); o->sum.a += o->key.a; o->sum.b += o->key.b; continue; }
        if (o->object) { cln_word(&o->sum, o->key.a); cln_word(&o->sum, o->key.b); }
        cln_word(&o->sum, v.a); cln_word(&o->sum, v.b);
    }
    cln_word(h, l[0].sum.a); cln_word(h, l[0].sum.b);
    if (l != few) free(l);
}
/* what the rows of v are to a reader, into h[0 .. rows). fields: texts by cln_fields. Not how they are stored: labels count by their names, and what lies under a null does not count */
static int cln_vals(const W5Val *v, int fields, ClnSum *h, char *err, size_t errlen) {
    uint64_t at = 0;
    if (v->kind == W5V_CLIPS) {
        for (uint64_t r = 0; r < v->rows; r++) cln_word(&h[r], v->valid && !v->valid[r] ? 0 : 1);
        return cln_vals(v->video, 0, h, err, errlen) || cln_vals(v->audio, 0, h, err, errlen) ? -1 : 0;
    }
    for (uint64_t r = 0; r < v->rows; r++) {
        const int null = v->valid && !v->valid[r];
        const uint64_t items = v->kind == W5V_ARRAY && (v->fixed || !null) ? rd2_row_items(v, r) : 0, here = at;
        at += items;                                                  /* an array of one shape for all has its place also where it is null */
        int64_t x = 0;
        if (v->kind == W5V_DATETIME && !null) memcpy(&x, v->data + 8 * r, 8);
        if (null || x == INT64_MIN) { cln_word(&h[r], 0); continue; }
        cln_word(&h[r], 1);
        switch (v->kind) {
        case W5V_NUMBERS: cln_bytes(&h[r], v->data + r * (uint64_t)v->w, (uint64_t)v->w); break;
        case W5V_DATETIME: cln_word(&h[r], (uint64_t)x); cln_word(&h[r], (uint64_t)v->unit); break;
        case W5V_DECIMAL: cln_bytes(&h[r], v->data + 8 * r, 8); cln_word(&h[r], (uint64_t)v->places); break;
        case W5V_CHAR: cln_bytes(&h[r], v->data + 4 * r, 4); break;
        case W5V_LABELS: {
            uint32_t c;
            memcpy(&c, v->data + 4 * r, 4);
            if (c >= v->nlevels) return box_fail(err, errlen, "a label without a name");
            const uint64_t a = c ? v->lends[c - 1] : 0;
            cln_bytes(&h[r], v->lbytes + a, v->lends[c] - a);
            break;
        }
        case W5V_BYTES: {
            const uint64_t a = r ? v->ends[r - 1] : 0;
            if (fields) cln_fields(&h[r], v->bytes + a, v->ends[r] - a); else cln_bytes(&h[r], v->bytes + a, v->ends[r] - a);
            if (v->formats) cln_word(&h[r], v->formats[r]);
            break;
        }
        case W5V_ARRAY: {
            const uint32_t *s = v->fixed ? v->shape : v->shapes + r * v->ndim;
            cln_word(&h[r], v->ndim);
            for (uint32_t k = 0; k < v->ndim; k++) cln_word(&h[r], s[k]);
            cln_bytes(&h[r], v->data + here * (uint64_t)v->w, items * (uint64_t)v->w);
            break;
        }
        default: return box_fail(err, errlen, "values of a kind that cannot be compared");      /* a new kind: nothing is removed until this knows it */
        }
    }
    return 0;
}
/* rows [at, at + n) of a column. All of them were kept */
static int cln_run(W5Many *s, uint32_t col, int fields, uint64_t at, uint64_t n, ClnSum *h, char *err, size_t errlen) {
    W5Val v;
    char e[400] = "";
    if (w5set_values(s, col, at, n, &v, e, sizeof e)) {
        if (n < 2 || !strstr(e, "larger than the limit")) return box_fail(err, errlen, "%s", e);
        return cln_run(s, col, fields, at, n / 2, h, err, errlen) || cln_run(s, col, fields, at + n / 2, n - n / 2, h + n / 2, err, errlen) ? -1 : 0;
    }
    int rc = v.rows == n ? cln_vals(&v, fields, h, err, errlen) : box_fail(err, errlen, "a column gives another number of rows than it was asked for");
    if (!rc && w5set_col_dtype(s, col) == 0xEB) {                     /* YAML that is kept as it was written: its text too, the values do not say it */
        W5In in = {0};
        W5Keep keep = {0};
        uint64_t *rows = (uint64_t *)edit_xcalloc((size_t)(n + 1) * 8);
        for (uint64_t q = 0; q < n; q++) rows[q] = at + q;
        in.bytes = v.bytes; in.ends = v.ends;
        rc = yaml_in(s, col, rows, n, &in, &keep, err, errlen);
        for (uint64_t q = 0; q < n && !rc && in.lossless_yaml; q++) { const uint64_t a = q ? in.ends[q - 1] : 0; cln_bytes(&h[q], in.bytes + a, in.ends[q] - a); }
        free(rows);
        w5b_keep_free(&keep);
    }
    w5v_free(&v);
    return rc ? -1 : 0;
}
/* the same for any rows: an old value that was not kept counts as such, and is not asked for */
static int cln_col(W5Many *s, uint32_t col, int fields, uint64_t at, uint64_t n, uint8_t *kept, ClnSum *h, char *err, size_t errlen) {
    if (w5set_kept(s, col, at, n, kept, err, errlen)) return -1;
    for (uint64_t q = 0; q < n;) {
        uint64_t k = q;
        while (k < n && kept[k] == kept[q]) k++;
        if (!kept[q]) for (uint64_t z = q; z < k; z++) cln_word(&h[z], 2);
        else if (cln_run(s, col, fields, at + q, k - q, h + q, err, errlen)) return -1;
        q = k;
    }
    return 0;
}
static int cln_sorted(W5Many *s, char *err, size_t errlen) {          /* 1: its writer puts the rows in order by a column; -1: an error */
    Kept k;
    int rc = edit_gather(s, &k, err, errlen) ? -1 : k.cluster != NULL;
    kept_free(&k);
    return rc;
}
/* rows a..b need no look: both tables show them out of one and the same segment, and no change lies over it in either. The same: the same place of the same file, or byte for byte.
 * This is found out from the two tables alone, not from what the clean-up says it did */
typedef struct { uint64_t a, b; } ClnRun;
static int cln_bytes_same(const W5Many *a, const W5Seg *x, const W5Many *b, const W5Seg *y) {
    if (x->len != y->len || x->nrows != y->nrows || x->footer_crc != y->footer_crc || a->fd < 0 || b->fd < 0) return 0;
    V9Stat s, t;
    if (x->off == y->off && !v9_fstat(a->fd, &s) && !v9_fstat(b->fd, &t) && s.st_ino == t.st_ino && s.st_dev == t.st_dev) return 1;
    uint8_t *p = (uint8_t *)edit_xmalloc(2 << 20);
    int same = 1;
    for (uint64_t q = 0; q < x->len && same; q += 1 << 20) {
        const uint64_t n = x->len - q < 1 << 20 ? x->len - q : 1 << 20;
        same = !fec_read_all(a->fd, p, n, x->off + q) && !fec_read_all(b->fd, p + (1 << 20), n, y->off + q) && !memcmp(p, p + (1 << 20), n);
    }
    free(p);
    return same;
}
static ClnRun *cln_shared(W5Many *a, W5Many *b, uint32_t *out) {
    uint8_t *oa = NULL, *ob = NULL; uint64_t *va = NULL, *vb = NULL, *la = NULL, *lb = NULL;
    ClnRun *r = NULL;
    uint32_t m = 0;
    if (parts_state(a, &oa, &va, &la) && parts_state(b, &ob, &vb, &lb)) {
        r = (ClnRun *)edit_xmalloc((b->gn[0] + 1ull) * sizeof *r);
        uint32_t z = 0;
        for (uint32_t k = 0; k < b->gn[0]; k++) {
            if (!ob[k] || !lb[k]) continue;
            while (z < a->gn[0] && (va[z] < vb[k] || !la[z])) z++;
            if (z == a->gn[0]) break;
            if (va[z] != vb[k] || !oa[z] || !cln_bytes_same(a, &a->gseg[0][z], b, &b->gseg[0][k])) continue;
            if (m && r[m - 1].b == vb[k]) r[m - 1].b += lb[k]; else r[m++] = (ClnRun){vb[k], vb[k] + lb[k]};
        }
    }
    free(oa); free(ob); free(va); free(vb); free(la); free(lb);
    *out = m;
    return r;
}
/* -> 0: they show the same, 1: they do not (err says where), -1: one could not be read. bytes: about how large the file is */
static int cln_tables_same(W5Many *a, W5Many *b, int version, uint64_t bytes, char *err, size_t errlen) {
    const uint32_t nc = w5set_ncols(a);
    const uint64_t rows = w5set_rows(a);
    if (nc != w5set_ncols(b) || rows != w5set_rows(b)) { box_fail(err, errlen, "%u columns and %llu rows became %u and %llu", nc, (unsigned long long)rows, w5set_ncols(b), (unsigned long long)w5set_rows(b)); return 1; }
    for (uint32_t c = 0; c < nc; c++) {
        uint32_t x, y;
        const uint8_t *p = w5set_col_name(a, c, &x), *q = w5set_col_name(b, c, &y);
        if (x != y || memcmp(p, q, x) || w5set_col_dtype(a, c) != w5set_col_dtype(b, c)) { box_fail(err, errlen, "column %u has another name or type", c); return 1; }
    }
    if (!rows || !nc) return 0;
    uint64_t step = bytes > CLN_BYTES ? (uint64_t)((double)rows * (double)CLN_BYTES / (double)bytes) : CLN_ROWS;
    if (step < 1) step = 1;
    if (step > CLN_ROWS) step = CLN_ROWS;
    ClnSum *h = (ClnSum *)edit_xmalloc(2 * step * sizeof *h), sa = {0, 0}, sb = {0, 0};
    uint8_t *kept = (uint8_t *)edit_xmalloc(step);
    uint64_t moved = UINT64_MAX;                                      /* the first row that is another one now */
    int rc = 0;
    uint32_t nskip, sk = 0;
    ClnRun *skip = cln_shared(a, b, &nskip);
    for (uint64_t at = 0, n; at < rows && !rc; at += n) {
        if (sk < nskip && skip[sk].a == at) { n = skip[sk].b - at; sk++; continue; }
        n = rows - at < step ? rows - at : step;
        if (sk < nskip && skip[sk].a - at < n) n = skip[sk].a - at;
        memset(h, 0, 2 * step * sizeof *h);
        for (uint32_t c = 0; c < nc && !rc; c++) {
            const uint32_t t = w5set_col_dtype(a, c);
            const int fields = t >= W5T_TABLE && t <= W5T_CODE;
            if (cln_col(a, c, fields, at, n, kept, h, err, errlen) || cln_col(b, c, fields, at, n, kept, h + step, err, errlen)) rc = -1;
        }
        for (uint64_t q = 0; q < n && !rc; q++) {
            const ClnSum *x = &h[q], *y = &h[step + q];
            if (moved == UINT64_MAX && (x->a != y->a || x->b != y->b)) moved = at + q;
            sa.a += x->a; sa.b += x->b; sb.a += y->a; sb.b += y->b;
        }
        if (moved != UINT64_MAX && version) break;                    /* rows of a table with versions never move */
    }
    free(h); free(kept); free(skip);
    if (rc || moved == UINT64_MAX) return rc;
    /* a table that is kept in order: rows that were appended have gone to their places. Then it must be the same rows, in any order */
    if (!version && sa.a == sb.a && sa.b == sb.b && (rc = cln_sorted(b, err, errlen))) return rc < 0 ? -1 : 0;
    box_fail(err, errlen, "row %llu is not the same", (unsigned long long)moved);
    return 1;
}

/* the versions a table has, what is said about each, and its scopes */
typedef struct { uint64_t ver; ClnSum said; } ClnVer;
static int cln_versions(W5Many *s, ClnVer **out, uint32_t *n, ClnSum *scopes, char *err, size_t errlen) {
    const W5Over *o = s->ov;
    *out = NULL; *n = 0; scopes->a = scopes->b = 0;
    if (!o) return 0;
    const uint64_t ended = ov_ended(s);                               /* those are to be gone */
    ClnVer *v = (ClnVer *)edit_xcalloc((o->nlog + 1ull) * sizeof *v);
    for (uint32_t k = 0; k < o->nlog;) {
        const uint64_t ver = o->log[k].ver;
        if (!ver || ver < ended) { k++; continue; }
        const char *t[3] = {NULL, NULL, NULL};
        static const char *const what[3] = {"what", "label", "scope"};
        W5Keep keep = {0};
        ClnVer *w = &v[(*n)++];
        w->ver = ver;
        int until = 0;
        for (; k < o->nlog && (o->log[k].ver == ver || !o->log[k].ver); k++) {
            const OvLog *e = &o->log[k];
            if (!e->ver || e->xr == OV_BASE) continue;
            until |= e->until != 0;
            WJDoc d; wj_init(&d);
            const int64_t m = ov_rec(o, e, &d);
            if (m < 0) { wj_free(&d); w5b_keep_free(&keep); free(v); *n = 0; return box_fail(err, errlen, "bad change image"); }
            for (int z = 0; z < 3; z++) if (!t[z]) t[z] = sc_str(&keep, &d, ov_get(&d, m, what[z]), NULL);      /* stays in keep */
            wj_free(&d);
        }
        for (int z = 0; z < 3; z++) { cln_word(&w->said, t[z] != NULL); if (t[z]) cln_bytes(&w->said, (const uint8_t *)t[z], strlen(t[z])); }
        cln_word(&w->said, (uint64_t)until);
        w5b_keep_free(&keep);
    }
    WJBuf b = {0};
    if (scopes_text(s, &b)) cln_bytes(scopes, (const uint8_t *)b.p, b.n);
    free(b.p);
    *out = v;
    return 0;
}
/* committed: 1: a table of the database whose change is open in this thread, as everybody else still sees it */
static W5Many *cln_open(const char *path, uint64_t version, int committed, char *err, size_t errlen) {
    if (!committed) return w5set_open_when(path, 2 | V5_UNIFORM, 0, version, -1, err, errlen);
    VTx *x = vt_tx;
    char *mark = mark_own;
    vt_tx = NULL; mark_own = NULL;                                    /* the mark of a plain file says where the state of the others ends */
    W5Many *s = w5set_open_when(path, 2 | V5_UNIFORM, 1, version, -1, err, errlen);
    vt_tx = x; mark_own = mark;
    return s;
}
/* the table at `was` and the one at `now`, as they are and as they were at every version -> VU_OK, VU_E_CONFLICT: they differ, or why it cannot be said */
static int cln_compare(const char *was, const char *now, int committed, uint64_t bytes, char *err, size_t errlen) {
    char e[400] = "";
    ClnVer *va = NULL, *vb = NULL;
    uint32_t na = 0, nb = 0;
    ClnSum sa, sb;
    int rc = -1;
    W5Many *a = cln_open(was, 0, committed, e, sizeof e);
    if (a && !w5set_rows(a) && !cln_versions(a, &va, &na, &sa, e, sizeof e) && !na) {      /* no row and no version that is not over: only the columns are left, and nothing else may be */
        const uint32_t cols = w5set_ncols(a);
        w5set_close(a); free(va); va = NULL;
        if (vt_is(now) && !vt_there(now)) { VuSchema c; memset(&c, 0, sizeof c); if (!(rc = vt_declared(now, &c, e, sizeof e)) && c.n != cols) { rc = 1; box_fail(e, sizeof e, "%u columns became %u", cols, c.n); } vu_schema_free(&c); }
        else { W5Many *b = cln_open(now, 0, 0, e, sizeof e); rc = !b ? -1 : 0; if (b && (w5set_rows(b) || w5set_ncols(b) != cols)) { rc = 1; box_fail(e, sizeof e, "the columns are not the same"); } w5set_close(b); }
        a = NULL;
        goto told;
    }
    free(va); va = NULL; na = 0;
    W5Many *b = a ? cln_open(now, 0, 0, e, sizeof e) : NULL;
    if (!b || cln_versions(a, &va, &na, &sa, e, sizeof e) || cln_versions(b, &vb, &nb, &sb, e, sizeof e)) goto out;
    rc = 1;
    if (na != nb) { box_fail(e, sizeof e, "%u versions became %u", na, nb); goto out; }
    if (sa.a != sb.a || sa.b != sb.b) { box_fail(e, sizeof e, "the scopes are not the same"); goto out; }
    for (uint32_t k = 0; k < na; k++) if (va[k].ver != vb[k].ver || va[k].said.a != vb[k].said.a || va[k].said.b != vb[k].said.b) { box_fail(e, sizeof e, "version %llu is not listed the same", (unsigned long long)va[k].ver); goto out; }
    rc = cln_tables_same(a, b, na != 0, bytes, e, sizeof e);
    for (uint32_t k = 0; k < na && !rc; k++) {
        char f[300];
        w5set_close(a); w5set_close(b);
        a = cln_open(was, va[k].ver, committed, e, sizeof e); b = a ? cln_open(now, va[k].ver, 0, e, sizeof e) : NULL;
        rc = b ? cln_tables_same(a, b, 1, bytes, e, sizeof e) : -1;
        if (rc) { snprintf(f, sizeof f, "%.299s", e); snprintf(e, sizeof e, "version %llu: %s", (unsigned long long)va[k].ver, f); }
    }
out:
    w5set_close(a); w5set_close(b);
    free(va); free(vb);
told:
    if (!rc) return VU_OK;
    if (rc > 0) return vu_fail(err, errlen, VU_E_CONFLICT, "written again it does not show the same, so nothing was changed: %s", e);
    const int code = vu_classify(0, e);
    return vu_fail(err, errlen, code, "it could not be compared, so nothing was changed: %s", e);
}

/* ================================================================ plain files */

static int cln_sound(const char *file, int deep, char *err, size_t errlen) {      /* recovery first. VU_OK: the file is whole */
    VrcReport r;
    int rc = vrc_held(file, 1, deep, &r, err, errlen);
    if (!rc && r.left) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: old values stay until it is repaired: %.300s", file, r.what);
    vrc_free(&r);
    return rc;
}
/* 1: the rows of both have the same ids. A set finds its rows by them, and no value would show a mistake there */
static int cln_ids_same(const char *was, const char *now, char *err, size_t errlen) {
    W5Many *a = cln_open(was, 0, 0, err, errlen), *b = a ? cln_open(now, 0, 0, err, errlen) : NULL;
    uint64_t *x = b ? ids_all(a, NULL, err, errlen) : NULL, *y = x ? ids_all(b, NULL, err, errlen) : NULL;
    const uint64_t n = w5set_rows(a);
    const int same = y && n == w5set_rows(b) && (!n || !memcmp(x, y, (size_t)n * 8));
    if (y && !same) box_fail(err, errlen, "the rows have other ids");
    free(x); free(y);
    w5set_close(a); w5set_close(b);
    return same;
}
static int cln_of_set(const char *file);
/* the file written again without its old values, under the name next, which lies beside it: whole, compared and on the disk. The file itself is not touched. When it fails nothing of next is left */
static int cln_make(const char *file, const char *next, const W5Write *given, char *err, size_t errlen) {
    V9Stat st;
    char e[400] = "";
    int rc = VU_OK;
    if (v9_stat(file, &st)) return VU_SYS(file);
    const int64_t clock = ov_now;
    if (!ov_now) ov_now = wall_ms();                                  /* a version that ends now would be missing in the comparison */
    /* a second name for the same bytes: the rewrite takes the place of that one. Where a file cannot have two names: a copy */
    if (v9_link(file, next)) rc = vu_copy_bytes(file, next, 0, e, sizeof e);
    if (!rc) {
        W5Write w;
        if (given) w = *given; else w5_write_defaults(&w);
        W5Many *s = w5set_open_ex(next, 2, 0, e, sizeof e);
        const int like = s && !given ? sf_is(s) : 0;                 /* a safe file stays one */
        if (like) { w.safe = 1; w.hashes = like > 1; }
        if (!s || fold(next, &s, &w, 0, 0, e, sizeof e)) rc = vu_classify(0, e);
        w5set_close(s);
    }
    if (!rc && td_waits(next)) rc = vu_fail(e, sizeof e, VU_E_OTHER, "written again it still has old values");
    if (!rc) rc = cln_compare(file, next, 0, (uint64_t)st.st_size, e, sizeof e);
    if (!rc && cln_of_set(file) && !cln_ids_same(file, next, e, sizeof e)) rc = VU_E_CONFLICT;
    if (!rc) rc = vu_sync(next, e, sizeof e);
    if (rc) {
        VrcReport r;
        memset(&r, 0, sizeof r);
        vrc_drop_new(file, vck_base(next), 1, &r);
        vrc_free(&r);
        vu_fail(err, errlen, rc, "%s: %s", file, e);
    }
    ov_now = clock;
    return rc;
}
/* the caller has the writers' lock */
static int cln_plain(const char *file, const W5Write *given, char *err, size_t errlen) {
    int rc = cln_sound(file, 0, err, errlen);
    if (rc || !td_waits(file)) return rc;                             /* mostly: nothing to do, and little was read */
    if ((rc = cln_sound(file, 1, err, errlen)) || (rc = cln_room(file, err, errlen))) return rc;
    char *next = tmp_name(file, "new");
    if (!next) return vu_fail(err, errlen, VU_E_IO, "no random bytes");
    if ((rc = vck_begin(file, VCK_REWRITE, next, NULL, 0, err, errlen))) { free(next); return rc; }
    rc = cln_make(file, next, given, err, errlen);
    if (!rc && rename_held(next, file)) { rc = VU_SYS(file); v9_unlink(next); }
    V9Stat st;
    if (!rc) {
        vck_sync_dir(file);                                           /* before the checkpoint goes */
        rc = vck_done(file, err, errlen);
    } else if (v9_stat(next, &st)) { char no[200]; vck_done(file, no, sizeof no); }      /* else the checkpoint names it, and recovery removes it later */
    free(next);
    return rc;
}

/* The same with a short lock: from a copy of the state that is there now, which is written again and compared while others go on. Then the lock: is it still that state, the new file takes its place;
 * did others only add something, their pieces are put behind it as they are (the rows they mean are the same ones: both show the same table). Something else, or too much: once more.
 * -> VU_OK: nothing waits, VU_E_BUSY: others were faster, 1: this file is not for this way */
static int cln_state_is(const W5State *a, const W5State *b) { return a->size == b->size && a->gen == b->gen && a->nseg == b->nseg && !memcmp(a->seg, b->seg, a->nseg * sizeof *a->seg); }
static int cln_piece(const char *file, uint64_t size, const char *to, char *err, size_t errlen) {      /* the first size bytes of it */
    int a = v9_open(file, (O_RDONLY | O_CLOEXEC) | O_BINARY), b = a < 0 ? -1 : v9_open(to, (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, tmp_rights(to));
    const int rc = b < 0 || join_copy(a, 0, size, b, 0) ? VU_SYS(file) : VU_OK;
    if (a >= 0) v9_close_fd(a);
    if (b >= 0) v9_close_fd(b);
    return rc;
}
/* the pieces that file has behind those of the state was go into next */
static int cln_add(const char *file, const W5State *was, const W5State *now, const char *next, char *err, size_t errlen) {
    W5State n; Files f = {0}; int rc = VU_OK;
    if (w5box_state(next, &n, err, errlen)) return vu_classify(0, err);
    const int fd = v9_open(file, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) rc = VU_SYS(file);
    for (uint32_t k = was->nseg; k < now->nseg && !rc; k++) {
        const W5Seg *s = &now->seg[k];
        const char *t = files_new(&f, file, "tx", s->flags, s->group, s->flags ? s->row_start : s->row_start - was->rows + n.rows, s->nrows);
        const int to = t ? v9_open(t, (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, tmp_rights(t)) : -1;
        if (to < 0 || join_copy(fd, s->off, s->len, to, 0) || hdr_fit(to)) rc = VU_SYS(file);
        if (to >= 0) v9_close_fd(to);
    }
    if (fd >= 0) v9_close_fd(fd);
    if (!rc && w5box_append_fl(next, (const char *const *)f.p, f.first, f.rows, f.groups, f.flags, f.n, now->ngroups, n.rows + now->rows - was->rows, n.size, NULL, err, errlen)) rc = vu_classify(0, err);
    files_free(&f); free(n.seg);
    if (!rc) {                                                       /* it opens, and has as many rows */
        W5Many *a = w5set_open_ex(file, 2, 0, err, errlen), *b = a ? w5set_open_ex(next, 2, 0, err, errlen) : NULL;
        if (!b) rc = vu_classify(0, err); else if (w5set_rows(a) != w5set_rows(b) || w5set_ncols(a) != w5set_ncols(b)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: written again it does not show the same, so nothing was changed", file);
        w5set_close(a); w5set_close(b);
    }
    return rc ? rc : vu_sync(next, err, errlen);
}
static int cln_plain_apart(const char *file, uint32_t most, int (*gate)(void *ctx, int on), void *ctx, char *err, size_t errlen) {
    int rc = VU_OK;
    if (w5_fec_pct(file) || vt_inside(file)) return 1;
    for (int go = 0; go < CLN_AGAIN && !rc; go++) {
        W5State was = {0}, now = {0}; W5Lock l;
        if (gate && gate(ctx, 1)) return vu_fail(err, errlen, VU_E_BUSY, "%s: others write", file);
        if (lock_mended(file, &l, most, err, errlen)) rc = vu_classify(0, err);
        else {                                                       /* a state that is whole */
            if (!(rc = cln_sound(file, 0, err, errlen)) && w5box_state(file, &was, err, errlen)) rc = vu_classify(0, err);
            w5box_unlock(&l);
        }
        if (gate) gate(ctx, 0);
        if (rc) { free(was.seg); return rc; }
        if (!td_waits(file)) { free(was.seg); return VU_OK; }
        if (was.size < CLN_APART) { free(was.seg); return 1; }
        char *old = tmp_name(file, "tx"), *next = tmp_name(file, "new"); int done = 0;
        if (!old || !next) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes");
        if (!rc) rc = cln_room(file, err, errlen);
        if (!rc) rc = cln_piece(file, was.size, old, err, errlen);
        if (!rc) rc = cln_sound(old, 1, err, errlen);                /* what was copied is what was written once: every checksum */
        if (!rc) rc = cln_make(old, next, NULL, err, errlen);
        if (old) { tmp_beside(old); v9_unlink(old); }
        if (!rc && gate && gate(ctx, 1)) rc = vu_fail(err, errlen, VU_E_BUSY, "%s: others write", file);
        else if (!rc) {
            if (lock_mended(file, &l, most, err, errlen)) rc = vu_classify(0, err);
            else {
                if (w5box_state(file, &now, err, errlen)) rc = vu_classify(0, err);
                else if (cln_state_is(&was, &now)) done = 1;
                else if (now.nseg > was.nseg && now.size > was.size && now.size - was.size <= CLN_COME && now.rows >= was.rows && now.ngroups == was.ngroups && !memcmp(now.seg, was.seg, was.nseg * sizeof *was.seg) && !w5_fec_pct(file)) done = !(rc = cln_add(file, &was, &now, next, err, errlen));
                if (done && !(rc = vck_begin(file, VCK_REWRITE, next, NULL, 0, err, errlen))) {
                    if (rename_held(next, file)) rc = VU_SYS(file);
                    if (!rc) { vck_sync_dir(file); rc = vck_done(file, err, errlen); }
                    else { char no[200]; v9_unlink(next); vck_done(file, no, sizeof no); }
                }
                if (done && !rc && now.nseg != was.nseg && td_waits(file)) cln_note(file, 0);      /* what came has old values of its own */
                w5box_unlock(&l);
            }
            if (gate) gate(ctx, 0);
        }
        if (next && (!done || rc)) { tmp_beside(next); v9_unlink(next); }
        free(old); free(next); free(was.seg); free(now.seg);
        if (done) return rc;
    }
    return rc ? rc : vu_fail(err, errlen, VU_E_BUSY, "%s: others write", file);
}

/* ================================================================ databases */

static int cln_large(const VrTab *t) { uint64_t n = 0; for (uint32_t z = 0; z < t->nseg; z++) n += t->seg[z].len; return n >= CLN_APART; }
/* THE SHORT WAY, for every large table with old values: from the state that is there now it is copied into a file of its own, written again and compared there, and nobody has to wait for that.
 * Then, with the lock, the result takes its place if nobody has changed this table meanwhile; else once more. gate: NULL, or asked before the lock is taken (on 1; not 0: not now) and told when it
 * is free (on 0). VU_E_BUSY: others were faster, or have the lock. Readers keep the state they have; a transaction finds its rows by their ids */
static int cln_apart(const char *file, uint32_t wait, int (*gate)(void *ctx, int on), void *ctx, char *err, size_t errlen) {
    int rc = VU_OK, left = 1;
    if (vt_tx) return VU_OK;
    const uint32_t waited = vt_wait_ms; const int64_t clock = ov_now;
    for (int go = 0; go < CLN_AGAIN && left && !rc; go++) {
        VReg *g = vr_look(file, err, errlen);
        if (!g) return vu_classify(0, err);
        const VSnap s = {file, g->ino, g->end, g->salt, g->wal_end, g->walfd + 1}, *was = vt_snap;
        left = 0;
        for (uint32_t k = 0; k < g->ndb && !rc; k++) {
            VrDb *b = &g->db[k];
            if ((rc = vr_db_in(g, b, err, errlen))) break;
            for (uint32_t q = 0; q < b->nt && !rc; q++) {
                VrTab *t = &b->t[q]; int some = 0;
                if (!t->nseg) continue;
                if ((rc = vr_segs(g, t, err, errlen))) break;
                for (uint32_t z = 0; z < t->nseg && !some; z++) some = t->seg[z].flags != 0;
                if (!some || !cln_large(t) || (rc = vr_head(g, t, err, errlen))) continue;
                char *a = vdb_address(file, b->name, t->name), *old = NULL, *next = NULL;
                ov_now = clock ? clock : wall_ms();
                vt_snap = &s;
                const int waits = td_waits(a);
                W5Write w; w5_write_defaults(&w);
                int like = 0;
                if (waits) { char e[200]; W5Many *m = w5set_open_ex(a, 2, 0, e, sizeof e); like = m ? sf_is(m) : 0; if (vt_opts(a, &w, e, sizeof e)) w5_write_defaults(&w); w5set_close(m); }
                vt_snap = was;
                if (like) { w.safe = 1; w.hashes = like > 1; } else w.safe = w.hashes = 0;
                if (waits && !(rc = cln_room(file, err, errlen))) {
                    old = tmp_name(file, "tx"); next = tmp_name(file, "next");
                    if (!old || !next) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes");
                    if (!rc) rc = vd_plain(g, t, old, 0, err, errlen);
                    if (!rc) rc = cln_make(old, next, &w, err, errlen);
                    if (rc == VU_E_CONFLICT) cln_say(VCOL_LVL_ERROR, file, "old values were not removed", err);
                    if (old) v9_unlink(old);                         /* its bytes are not needed under the lock */
                    if (!rc && gate && gate(ctx, 1)) rc = vu_fail(err, errlen, VU_E_BUSY, "%s: others write", file);
                    else if (!rc) {
                        W5Lock l; vt_code = 0; vt_wait_ms = wait;
                        if (vt_enter(file, &l, err, errlen)) rc = vt_code ? vt_code : vu_classify(0, err);
                        else {
                            VTx *x = vt_tx;
                            VrDb *b1 = vr_find_db_no(x->r, b->no); int bad = b1 ? vr_db_in(x->r, b1, err, errlen) : 0;
                            VrTab *t1 = b1 && !bad ? vr_find_no(b1, t->no) : NULL;
                            if (!bad && t1 && !memcmp(t1->id, t->id, 16) && t1->gen == t->gen && !(bad = vr_head(x->r, t1, err, errlen)) && !strcmp(t1->name, t->name) && !strcmp(b1->name, b->name)) bad = vt_replace(a, next, err, errlen);
                            else if (!bad) left = 1;                 /* it was changed: once more */
                            if (vt_leave(&l, bad, err, errlen)) rc = vt_code ? vt_code : vu_classify(0, err);
                        }
                        vt_code = 0; vt_wait_ms = waited;
                        if (gate) gate(ctx, 0);
                    }
                    if (next) v9_unlink(next);
                }
                free(a); free(old); free(next);
            }
        }
        ov_now = clock;
        vr_free(g);
    }
    return rc ? rc : left ? vu_fail(err, errlen, VU_E_BUSY, "%s: others write", file) : VU_OK;
}
/* inside a change of the file that has done nothing else: every table with old values is written again, and compared with what others still see. An error:
 * vt_leave takes everything back. The old places are filled with zeros by the commit, not before */
static int cln_tables(char *err, size_t errlen) {
    VTx *x = vt_tx;
    int rc = x->touched ? vu_fail(err, errlen, VU_E_ARG, "a clean-up needs a change of its own") : VU_OK, first = 1;
    V9Stat st;
    const int64_t clock = ov_now;
    if (!ov_now) ov_now = wall_ms();
    if (!rc && v9_stat(x->file, &st)) rc = VU_SYS(x->file);
    for (uint32_t k = 0; !rc && k < x->r->ndb; k++) {
        if ((rc = vr_db_in(x->r, &x->r->db[k], err, errlen))) break;
        for (uint32_t q = 0; !rc && q < x->r->db[k].nt; q++) {
            VrDb *b = &x->r->db[k]; VrTab *t = &b->t[q];
            int some = 0;
            if (!t->nseg) continue;
            if ((rc = vr_segs(x->r, t, err, errlen))) break;
            for (uint32_t z = 0; z < t->nseg && !some; z++) some = t->seg[z].flags != 0;      /* 2: a version in it may be over */
            if (!some || (cln_small && cln_large(t)) || (rc = vr_head(x->r, t, err, errlen))) continue;
            char *a = vdb_address(x->file, b->name, t->name);
            if (td_waits(a)) {
                W5Write w; w5_write_defaults(&w);
                char e[400] = "";
                W5Many *was = w5set_open_ex(a, 2, 0, e, sizeof e);
                const int like = was ? sf_is(was) : 0;               /* a safe table stays one */
                w5set_close(was); e[0] = 0;
                if (like) { w.safe = 1; w.hashes = like > 1; }
                if (first) { if (!(rc = cln_room(x->file, err, errlen))) rc = vt_to_file(x, err, errlen); first = 0; }
                if (!rc && w5_compact(a, &w, err, errlen)) rc = vu_classify(0, err);
                if (!rc && (rc = cln_compare(a, a, 1, (uint64_t)st.st_size, e, sizeof e))) { vu_fail(err, errlen, rc, "a table of %s: %s", x->file, e); cln_say(VCOL_LVL_ERROR, x->file, "old values were not removed", e); }
            }
            free(a);
        }
    }
    ov_now = clock;
    return rc;
}
static int cln_db(const char *file, char *err, size_t errlen) {
    if (vt_tx) return vu_fail(err, errlen, VU_E_ARG, "a change of a database file is open in this thread");
    VReg *g = vr_look(file, err, errlen);
    const int some = g && td_any(g);
    if (g) { vr_free(g); if (!some) return VU_OK; }
    VrcReport r;
    int rc = vrc_fix(file, 0, &r, err, errlen);
    if (!rc && r.left) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: old values stay until it is repaired: %.300s", file, r.what);
    vrc_free(&r);
    if (rc || (rc = vrep_may_write(file, err, errlen))) return rc;
    W5Lock l;
    if (!cln_whole && (rc = cln_apart(file, vt_wait_ms, NULL, NULL, err, errlen)) && rc != VU_E_BUSY) return rc;      /* others are too quick: then as ever, they wait */
    vt_code = 0; rc = VU_OK;
    if (vt_enter(file, &l, err, errlen)) rc = vt_code ? vt_code : vu_classify(0, err);
    else {
        if (cln_whole) vt_tx->moves = 1;                              /* as a checkpoint */
        const int bad = cln_tables(err, errlen);
        if (vt_leave(&l, bad, err, errlen)) rc = bad ? bad : vt_code ? vt_code : vu_classify(0, err);
    }
    vt_code = 0;
    return rc;
}

/* a plain file with several tables: all of them with one rewrite */
static int cln_lists(const char *file, uint32_t most, char *err, size_t errlen) {
    W5Lock l;
    if (cln_mine && cln_gate(cln_mine, 1)) return vu_fail(err, errlen, VU_E_BUSY, "%s: others write", file);
    int rc = lock_mended(file, &l, most, err, errlen) ? vu_classify(0, err) : VU_OK;
    if (!rc) { rc = cln_sound(file, 0, err, errlen); w5box_unlock(&l); }
    if (cln_mine) cln_gate(cln_mine, 0);
    if (rc || (rc = cln_waits(file, err, errlen)) <= 0) return rc;
    if ((rc = cln_apart(file, most, cln_mine ? cln_gate : NULL, cln_mine, err, errlen)) && rc != VU_E_BUSY) return rc;
    const uint32_t was = vt_wait_ms;
    if (cln_mine && cln_gate(cln_mine, 1)) return vu_fail(err, errlen, VU_E_BUSY, "%s: others write", file);
    vt_code = 0; vt_wait_ms = most;
    if (vt_enter(file, &l, err, errlen)) rc = vt_code ? vt_code : vu_classify(0, err);
    else {
        const int bad = cln_tables(err, errlen);
        rc = vt_leave(&l, bad, err, errlen) ? bad ? bad : vt_code ? vt_code : vu_classify(0, err) : VU_OK;
    }
    vt_code = 0; vt_wait_ms = was;
    if (cln_mine) cln_gate(cln_mine, 0);
    return rc;
}

/* ================================================================ one file */

/* 1: a partition file. A new header hash without a record in the lookup file would make it a stranger to its set, so only the set cleans it (vpt_clean in utils/partitions) */
static int cln_of_set(const char *file) { uint8_t s[VCOL_STAMP_LEN]; return stamp_of(file, s) == 1; }
static int cln_go(const char *file, uint32_t most, char *err, size_t errlen) {
    if (!file || vt_is(file)) return vu_fail(err, errlen, VU_E_ARG, "a path of a file is needed, not a table inside one");
    V9Stat st;
    if (v9_stat(file, &st)) return VU_SYS(file);                      /* no lock file for something that is not there */
    int rc;
    if (cln_of_set(file)) {
        if ((rc = cln_waits(file, err, errlen)) <= 0) return rc;
        return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: a file of a set has old values: they go when its set is opened for changes and closed", file);
    }
    if (seal_there(file)) return vu_fail(err, errlen, VU_E_PERM, SEAL_SAYS, file);
    if (may_go(file, VCOL_MAY_WRITE, err, errlen)) return VU_E_PERM;
    if (vr_is(file)) rc = cln_db(file, err, errlen);
    else if (pt_named(file)) rc = cln_lists(file, most, err, errlen);
    else {
        W5Lock l;
        rc = cln_plain_apart(file, most, cln_mine ? cln_gate : NULL, cln_mine, err, errlen);
        if (rc == 1 || (rc == VU_E_BUSY && !cln_mine)) {              /* small, or somebody has asked for it: then the others wait */
            if (cln_mine && cln_gate(cln_mine, 1)) return vu_fail(err, errlen, VU_E_BUSY, "%s: others write", file);
            if (lock_mended(file, &l, most, err, errlen)) rc = vu_classify(0, err);      /* not lock_both: that waits for the thread this may be */
            else { rc = cln_plain(file, NULL, err, errlen); w5box_unlock(&l); }
            if (cln_mine) cln_gate(cln_mine, 0);
        }
    }
    if (rc && rc != VU_E_BUSY) cln_say(VCOL_LVL_ERROR, file, "old values were not removed", err);
    return rc;
}
int cln_file(const char *file, char *err, size_t errlen) { VU_ERR; return cln_go(file, LOCK_MS, err, errlen); }
int cln_waits(const char *file, char *err, size_t errlen) {
    VU_ERR;
    if (!file || vt_is(file)) return vu_fail(err, errlen, VU_E_ARG, "a path of a file is needed, not a table inside one");
    if (vr_is(file) || pt_named(file)) {
        VReg *g = vr_look(file, err, errlen);
        if (!g) return vu_classify(0, err);
        int yes = 0;
        for (uint32_t k = 0; k < g->ndb && !yes && td_any(g); k++) {
            VrDb *b = &g->db[k];
            if (vr_db_in(g, b, err, errlen)) { yes = vu_classify(0, err); break; }
            for (uint32_t q = 0; q < b->nt && !yes; q++) {
                if (!b->t[q].nseg) continue;
                if (vr_head(g, &b->t[q], err, errlen)) { yes = vu_classify(0, err); break; }      /* its name */
                char *a = vdb_address(file, b->name, b->t[q].name);
                yes = td_waits(a);
                free(a);
            }
        }
        vr_free(g);
        return yes;
    }
    W5Many *s = w5set_open(file, 2, err, errlen);                     /* waits for a writer. td_waits alone would call a file that does not open one without old values */
    if (!s) return vu_classify(0, err);
    w5set_close(s);
    return td_waits(file);
}
int cln_before(const char *file, char *err, size_t errlen) {
    VU_ERR;
    char e[400] = "";
    if (!file || vt_is(file)) return VU_OK;
    if (cln_waits(file, e, sizeof e) == 1) { const int rc = cln_file(file, err, errlen); if (rc) return rc; }      /* < 0: no .vcol file, or a damaged one: what the caller does next says so */
    return vr_is(file) ? vck_flush(file, err, errlen) : VU_OK;        /* the last commits of a database too, not only what is in the file itself */
}
int cln_beside(const char *file, const char *next, char *err, size_t errlen) {
    VU_ERR;
    W5Lock l;
    if (lock_mended(file, &l, LOCK_MS, err, errlen)) return vu_classify(0, err);
    int rc = cln_room(file, err, errlen);
    if (rc) { w5box_unlock(&l); return rc; }
    if (!vr_is(file) && pt_named(file)) {                            /* every table is written again in the copy; its rows keep their ids */
        W5FileTables t; memset(&t, 0, sizeof t);
        if (!(rc = cln_sound(file, 1, err, errlen)) && !(rc = vu_copy_bytes(file, next, 0, err, errlen))) {
            if (!(rc = cln_lists(next, LOCK_MS, err, errlen))) {
                const int z = cln_waits(next, err, errlen);
                rc = z < 0 ? z : z ? vu_fail(err, errlen, VU_E_OTHER, "%s: written again it still has old values", file) : w5file_tables(file, &t, err, errlen) ? vu_classify(0, err) : VU_OK;
            }
            for (uint32_t k = 0; k < t.n && !rc; k++) {
                char *a = vdb_address(file, "main", t.t[k].name), *b = vdb_address(next, "main", t.t[k].name);
                if (cln_of_set(file) && !cln_ids_same(a, b, err, errlen)) rc = VU_E_CONFLICT;
                free(a); free(b);
            }
            w5file_tables_free(&t);
            if (!rc) rc = vu_sync(next, err, errlen);
            cv_sweep(next);
            if (rc) v9_unlink(next);
        }
    } else if (!vr_is(file)) { if (!(rc = cln_sound(file, 1, err, errlen))) rc = cln_make(file, next, NULL, err, errlen); }
    else if (!(rc = vu_copy_bytes(file, next, 0, err, errlen))) {     /* its old places are filled with zeros, so not in the file that the lookup file knows */
        if (!(rc = cln_db(next, err, errlen))) {
            const int w = cln_waits(next, err, errlen);
            rc = w < 0 ? w : w ? vu_fail(err, errlen, VU_E_OTHER, "%s: written again it still has old values", file) : vu_sync(next, err, errlen);
        }
        cv_sweep(next);
        if (rc) v9_unlink(next);
    }
    w5box_unlock(&l);
    return rc;
}
/* a file of a set as it is: another content under its key would be a stranger there, or be taken for a change of it */
static int cln_stage(const char *tmp, char *err, size_t errlen) {
    char e[400] = "";
    if (cln_waits(tmp, e, sizeof e) != 1) return VU_OK;               /* also a damaged file: a copy of it as it is may be all that is left of it */
    cln_whole++; int rc = cln_go(tmp, LOCK_MS, err, errlen); cln_whole--;
    cv_sweep(tmp);                                                    /* its lock files */
    if (rc == VU_E_CORRUPT) { err[0] = 0; rc = VU_OK; }
    return rc;
}

/* ================================================================ the plain files of this program. As in db/tidy.c: all of it is under cln_mu, which is never held while a file is touched */

typedef struct ClnFile { char *file; uint32_t wanted, tries; int waits, running, busy, soon; double due; struct ClnFile *next; } ClnFile;      /* busy: as in db/tidy.c */
static ClnFile *cln_all;
static pthread_mutex_t cln_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cln_cv = PTHREAD_COND_INITIALIZER;
static WkTask *cln_task;
static int cln_state;                                                 /* read without the lock by cln_want. 0: no task, 1: it is there, 2: it was told to end and somebody waits for that */

#define CLN_SET(v) __atomic_store_n(&cln_state, v, __ATOMIC_RELAXED)

static ClnFile *cln_find(const char *full) { ClnFile *f = cln_all; while (f && strcmp(f->file, full)) f = f->next; return f; }
static void cln_let(ClnFile *f) {                                     /* nobody needs it any more */
    if (f->waits || f->running || f->wanted) return;
    ClnFile **p = &cln_all;
    while (*p != f) p = &(*p)->next;
    *p = f->next;
    free(f->file); free(f);
}
static int64_t cln_step(void *none, char *err, size_t errlen) {       /* one look, one file at most */
    (void)none; (void)err; (void)errlen;
    if (wk_stopped()) return 0;
    VCOL_LOCK(&cln_mu, "clean-up");
    ClnFile *f = NULL;
    V9Stat st;
    const double now = mono_now();
    for (ClnFile *g = cln_all; g; g = g->next) if (g->waits && !g->wanted && g->tries < CLN_TRIES && (!f || g->due < f->due)) f = g;
    if (!f || f->due > now) {
        const double left = f ? f->due - now : 3600;
        const int64_t rc = wk_later(left > 3600 ? 3600000 : (uint32_t)(left * 1000) + 1);
        VCOL_UNLOCK(&cln_mu);
        return rc;
    }
    f->running = 1; f->waits = f->soon = 0;                           /* f stays while it is running */
    VCOL_UNLOCK(&cln_mu);
    char e[400] = "";
    cln_mine = f;
    const int rc = v9_stat(f->file, &st) ? VU_OK : cln_go(f->file, 1, e, sizeof e);      /* removed meanwhile: nothing to clean */
    cln_mine = NULL;
    VCOL_LOCK(&cln_mu, "clean-up");
    f->running = 0;
    if (rc == VU_E_BUSY) { f->waits = 1; f->tries++; f->due = mono_now() + 0.25 * (double)(1u << (f->tries < 8 ? f->tries : 8)); }      /* others use it: later. After CLN_TRIES the end of the program does it */
    else f->tries = 0;                                                /* any other error comes again: the log has it, and the next change asks anew */
    cln_let(f);
    pthread_cond_broadcast(&cln_cv);
    VCOL_UNLOCK(&cln_mu);
    return WK_AGAIN;
}
static int cln_start(void) { char e[200]; const WkJob j = {.fn = cln_step, .flags = WK_WAITS | WK_BACK}; return wk_go(&j, &cln_task, e, sizeof e); }
#ifndef _WIN32
static void cln_forked(void) { pthread_mutex_init(&cln_mu, NULL); pthread_cond_init(&cln_cv, NULL); cln_all = NULL; cln_task = NULL; CLN_SET(0); }      /* the thread is not in the child, and the files are the business of the parent */
#endif
static void cln_watch(void) {
    uint8_t d[32];
    Sha s;
    sha_init_big(&s); sha_final(&s, d);                               /* libcrypto sets up its own end first: what is set up last ends first, and cln_end still needs it */
#ifndef _WIN32
    pthread_atfork(NULL, NULL, cln_forked);
#endif
    vos_at_end(cln_end);
}
/* a path that stays right when the program changes its folder; NULL: no such file */
static char *cln_full(const char *file) { char full[PATH_MAX]; return file && !vt_is(file) && v9_realpath(file, full) ? v9_strdup(full) : NULL; }

void cln_note(const char *file, int soon) {
    if (vos_is_temp(file)) return;                                    /* a file on its way to somewhere else: whoever made it sees to it */
    char *full = cln_full(file);
    V9Stat st;
    if (!full || v9_stat(full, &st) || cln_of_set(full)) { free(full); return; }
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, cln_watch);
    VCOL_LOCK(&cln_mu, "clean-up");
    ClnFile *f = cln_find(full);
    if (!f) { f = (ClnFile *)edit_xcalloc(sizeof *f); f->file = full; full = NULL; f->next = cln_all; cln_all = f; }
    f->waits = 1; f->tries = 0;
    if (soon) { f->soon = 1; f->due = mono_now(); }                   /* a file that is never quiet has its turn too */
    else if (!f->soon) f->due = mono_now() + 2 + (double)((uint64_t)st.st_size >> 12) / 1000;      /* as for databases: the larger the file, the longer nobody must have written */
    while (cln_state == 2) VCOL_COND_WAIT(&cln_cv, &cln_mu);
    if (cln_state) wk_kick(cln_task);
    else { CLN_SET(1); if (cln_start()) CLN_SET(0); }           /* no thread to be had, or the program ends: the end of the program does it */
    VCOL_UNLOCK(&cln_mu);
    free(full);
}
void *cln_want(const char *file) {
    if (!__atomic_load_n(&cln_state, __ATOMIC_RELAXED)) return NULL;  /* no task: every lock comes by here */
    char *full = cln_full(file);
    if (!full) return NULL;
    VCOL_LOCK(&cln_mu, "clean-up");
    ClnFile *f = cln_find(full);
    if (f && f == cln_mine) f = NULL;
    if (f) { f->wanted++; while (f->busy) VCOL_COND_WAIT(&cln_cv, &cln_mu); }
    VCOL_UNLOCK(&cln_mu);
    free(full);
    return f;
}
void cln_want_end(void *want) {
    ClnFile *f = (ClnFile *)want;
    if (!f) return;
    VCOL_LOCK(&cln_mu, "clean-up");
    f->wanted--;
    cln_let(f);
    if (cln_state == 1) wk_kick(cln_task);
    VCOL_UNLOCK(&cln_mu);
}
static int cln_gate(void *ctx, int on) {                              /* see td_gate */
    ClnFile *f = (ClnFile *)ctx; int no = 0;
    VCOL_LOCK(&cln_mu, "clean-up");
    if (on && f->wanted) no = 1; else { f->busy = on; if (!on) pthread_cond_broadcast(&cln_cv); }
    VCOL_UNLOCK(&cln_mu);
    return no;
}
static void hst_close(const char *path);
void cln_end(void) {
    VCOL_LOCK(&cln_mu, "clean-up");
    if (cln_state == 1) {                                             /* not in the middle of a rewrite */
        WkTask *t = cln_task;
        CLN_SET(2);
        cln_task = NULL;
        VCOL_UNLOCK(&cln_mu);
        wk_join(t);
        VCOL_LOCK(&cln_mu, "clean-up");
        CLN_SET(0);
        pthread_cond_broadcast(&cln_cv);
    }
    for (;;) {
        ClnFile *f = cln_all;
        while (f && (!f->waits || f->running || f->wanted)) f = f->next;
        if (!f) break;
        f->running = 1; f->waits = 0;
        VCOL_UNLOCK(&cln_mu);
        char e[400] = "";
        V9Stat st;
        if (!v9_stat(f->file, &st) && cln_go(f->file, 1, e, sizeof e) == VU_E_BUSY) cln_say(VCOL_LVL_WARN, f->file, "old values stay in the file: others are using it. The next program that writes it has to remove them", NULL);
        VCOL_LOCK(&cln_mu, "clean-up");
        f->running = 0; f->tries = 0;
        cln_let(f);
        pthread_cond_broadcast(&cln_cv);
    }
    VCOL_UNLOCK(&cln_mu);
    hst_close(NULL);                                                  /* histories stay open for the next entry */
    beside_end();
}

#undef CLN_ROWS
#undef CLN_BYTES
#undef CLN_TRIES
#undef CLN_SET
#endif
