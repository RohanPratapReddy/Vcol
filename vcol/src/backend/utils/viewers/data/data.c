/* data.c: see data.h. Part of vcol.c, which includes it behind md, hex, text, docx, pdf and linker.c
 *
 * A private folder CACHE/data/ID holds the tables and the file as it was ("source", for texts in UTF-8): a clone that takes no room where the disk can do that, else a copy of a small file; a large one is read where it is.
 * "lock" is held as long as the program runs: folders of programs that were killed are found by that and taken away, unless they hold changes that were never saved ("unsaved"): those stay for 30 days. */
#include "data.h"
static const char *lkn_end(const char *name);                         /* ../linker.c: the ending of a name, whether it is in a list, and whether it is a number of ours */
static int lkn_in(const char *list, const char *w);
static int lkc_id(const char *id);
#ifdef __linux__
#include <sys/ioctl.h>
#endif
#ifdef __APPLE__
#include <sys/clonefile.h>
#endif
#include "viewer/viewer.h"
#include "viewer/cells.c"
#include "editor/merge.c"
#include "formats/delimited.c"
#include "formats/json.c"
#include "formats/excel.c"
#include "formats/parquet.c"

/* ================================================================ the copy of the file */

static void dta_unsource(VcolData *v) { dtx_close(v); if (v->mapped) conv_unmap(&v->map); v->mapped = 0; memset(&v->map, 0, sizeof v->map); }
static int dta_source(VcolData *v, int grow, const char *sheet, char *err, size_t errlen) {
    if (v->format == DTA_EXCEL) return dtx_open(v, sheet, grow, err, errlen);
    if (map(v->source, &v->map, err, errlen)) return dta_e(err);
    v->mapped = 1; return v->format == DTA_CSV ? dtc_open(v, grow, err, errlen) : v->format == DTA_JSON ? dtj_open(v, grow, err, errlen) : dtp_open(v, grow, err, errlen);
}
/* is the file that is read where it is still what it was? One that was replaced is no trouble, the old one stays open */
static int dta_sound(const VcolData *v, char *err, size_t errlen) {
    V9Stat st; if (!v->loose || (!v->mapped && !v->booked)) return VU_OK;
    if (!v9_fstat(v->format == DTA_EXCEL ? v->book.z.m.fd : v->map.fd, &st) && (uint64_t)st.st_size == v->file.size && vu_mtime_ns(&st) == v->file.mtime) return VU_OK;
    return vu_fail(err, errlen, VU_E_CONFLICT, "%s: another program wrote into the file while it was open here, so the changes cannot be put together with it. The table %s has all of them", v->path, v->now ? v->now->table : "");
}
static int dta_clone(const char *from, const char *to) {              /* the same bytes under another name without room for them; 0: done. Only some file systems can: btrfs, XFS, APFS */
#if defined __linux__
    const int in = v9_open(from, O_RDONLY | O_CLOEXEC), out = in < 0 ? -1 : v9_open(to, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600), bad = out < 0 || ioctl(out, _IOW(0x94, 9, int), in);
    if (out >= 0) { v9_close_fd(out); if (bad) (void)v9_unlink(to); }
    if (in >= 0) v9_close_fd(in);
    return bad;
#elif defined __APPLE__
    return clonefile(from, to, 0);
#else
    (void)from; (void)to; return 1;
#endif
}
static int dta_take(VcolData *v, uint64_t size, char *err, size_t errlen) {      /* the file as source */
    char *own = vu_path(v->dir, "source"); (void)v9_unlink(own); free(v->source); v->source = own; v->loose = 0;
    if (!dta_clone(v->path, own)) return VU_OK;
    if (size <= DTA_COPY) { const int rc = vu_copy_as(v->path, own, VU_CREATE, 0, err, errlen); if (rc != VU_E_FULL) return rc; }
    free(own); v->source = vu_dup(v->path, strlen(v->path)); v->loose = 1; return VU_OK;
}
#include "editor/editor.c"
#include "editor/find.c"

typedef void (*DtaSeen)(const char *dir, const char *name, void *who);
#ifdef _WIN32
static wchar_t *lkw_wide(const char *s);                              /* ../linker.c, which comes later */
static char *lkw_utf8(const wchar_t *s);
#endif
static void dta_each(const char *dir, DtaSeen seen, void *who) {      /* the names in a folder */
#ifdef _WIN32
    char *all = vu_path(dir, "*"); wchar_t *w = lkw_wide(all); WIN32_FIND_DATAW e; const HANDLE h = FindFirstFileW(w, &e); free(all); free(w); if (h == INVALID_HANDLE_VALUE) return;
    do { char *n = lkw_utf8(e.cFileName); if (strcmp(n, ".") && strcmp(n, "..")) seen(dir, n, who); free(n); } while (FindNextFileW(h, &e));
    FindClose(h);
#else
    DIR *d = opendir(dir); struct dirent *e; if (!d) return;
    while ((e = readdir(d)) != NULL) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) seen(dir, e->d_name, who);
    closedir(d);
#endif
}
static void dta_drop_one(const char *dir, const char *name, void *who) { char *p = vu_path(dir, name); (void)who; (void)v9_unlink(p); free(p); }
static void dta_folder_gone(const char *dir) {                        /* only what lies in this folder of our own; no link is followed */
    dta_each(dir, dta_drop_one, NULL);
#ifdef _WIN32
    (void)_rmdir(dir);
#else
    (void)rmdir(dir);
#endif
}
/* folders of programs that are gone. o: a list of those with changes that were never saved; NULL: what is not needed any more is taken away */
typedef struct { WJBuf *o; int n; } DtaLeft;
static void dta_left_one(const char *top, const char *name, void *who) {
    DtaLeft *l = (DtaLeft *)who; V9Stat st; if (strlen(name) != 16 || !lkc_id(name)) return;
    char *dir = vu_path(top, name), *lock = vu_path(dir, "lock"), *note = vu_path(dir, "unsaved"), no[200]; uint8_t *t = NULL; uint64_t n = 0; int dead = 0; const int64_t now = vu_now_ms();
    const int fd = v9_open(lock, (O_RDWR | O_CLOEXEC) | O_BINARY); if (fd >= 0) { if (!VCOL_FLOCK(fd, 1, "data")) { dead = 1; VCOL_FUNLOCK(fd); } v9_close_fd(fd); }
    else if (!v9_stat(dir, &st) && V9_ISDIR(st.st_mode)) dead = now - vu_mtime_ns(&st) / 1000000 > 86400000;      /* it was killed before it had a lock; a new one gets it in a moment */
    if (dead && !v9_stat(note, &st) && now - vu_mtime_ns(&st) / 1000000 < DTA_LEFT * 86400000ll) {
        const uint8_t *e; if (l->o && !vu_get_file(note, 1u << 20, &t, &n, no, sizeof no) && (e = (const uint8_t *)memchr(t, 0, (size_t)n)) != NULL) {      /* the path, 0, the table */
            vu_s(l->o, l->n++ ? ",{\"path\":" : "{\"path\":"); (void)wj_quote(t, (uint64_t)(e - t), 0, l->o); vu_s(l->o, ",\"table\":"); (void)wj_quote(e + 1, n - (uint64_t)(e - t) - 1, 0, l->o); vu_f(l->o, ",\"since\":%lld}", (long long)(vu_mtime_ns(&st) / 1000000));
        }
    } else if (dead && !l->o) dta_folder_gone(dir);
    free(t); free(dir); free(lock); free(note);
}
static int dta_home(char **top, char *err, size_t errlen) { char *c = NULL; const int rc = vos_dir(VOS_CACHE, 1, &c, err, errlen); if (rc) return rc; *top = vu_path(c, "data"); free(c); if (v9_mkdir_own(*top) && errno != EEXIST) { const int bad = VU_SYS(*top); free(*top); *top = NULL; return bad; } return VU_OK; }
static int dta_folder(VcolData *v, char *err, size_t errlen) {
    char *top = NULL, id[17]; uint8_t r[8]; int rc = dta_home(&top, err, errlen); if (rc) return rc;
    DtaLeft l = {NULL, 0}; dta_each(top, dta_left_one, &l); if (v9_random_bytes(r, 8)) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes");
    if (!rc) {
        for (int k = 0; k < 8; k++) snprintf(id + 2 * k, 3, "%02x", r[k]);
        char *dir = vu_path(top, id); if (v9_mkdir_own(dir)) { rc = VU_SYS(dir); free(dir); }
        else { v->dir = dir; v->source = vu_path(dir, "source"); char *lock = vu_path(dir, "lock"); v->lock = v9_open(lock, (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600); if (v->lock < 0 || VCOL_FLOCK(v->lock, 1, "data")) rc = VU_SYS(lock); free(lock); }
    }
    free(top); return rc;
}
/* the note that there are changes which are not in the file, for the case that the program is killed */
static void dta_note(VcolData *v) {
    const int yes = v->saved != (int64_t)v->done; if (yes ? v->noted && !strcmp(v->noted, v->now->table) : !v->noted) return;
    char *p = vu_path(v->dir, "unsaved"), no[200]; free(v->noted); v->noted = NULL;
    if (!yes) (void)v9_unlink(p); else { WJBuf t = {NULL, 0, 0}; wjb_put(&t, v->path, strlen(v->path) + 1); vu_s(&t, v->now->table); if (!vu_put_file(p, t.p, t.n, VU_REPLACE, 0, no, sizeof no)) v->noted = vu_dup(v->now->table, strlen(v->now->table)); free(t.p); }
    free(p);
}
static int dta_copy(VcolData *v, uint64_t size, char *err, size_t errlen) {
    if (cln_space(v->source) < size + (16u << 20)) return vu_fail(err, errlen, VU_E_FULL, "there is no room on the disk for the table of this file: up to its size is needed");
    if (v->format == DTA_EXCEL || v->format == DTA_PARQUET || !strcmp(v->as, "utf-8")) return dta_take(v, size, err, errlen);
    if (size > DTA_RECODE) return vu_fail(err, errlen, VU_E_LIMIT, "%s: a file in another encoding than UTF-8 has at most 1 GB here", v->path);
    uint8_t *p = NULL; uint64_t n = 0; WJBuf t = {NULL, 0, 0}; int rc = vu_get_file(v->path, DTA_RECODE, &p, &n, err, errlen); if (rc) return rc;
    if (hx_to_utf8(v->as, p, n, &t) >= 0) { v->change = 0; snprintf(v->why, sizeof v->why, "it has bytes that are no characters in %s, and they would be lost", v->as); }
    free(p); rc = vu_put_file(v->source, t.n ? t.p : (const uint8_t *)"", t.n, VU_CREATE, 0, err, errlen); free(t.p); return rc;
}
static int dta_kind(VcolData *v, LpOpt *q, uint64_t size) {           /* what is it, and in which encoding? */
    char *err = q->err; const size_t errlen = q->errlen; const char *want = lp_text(q, "format"), *as = lp_text(q, "as"), *end = lkn_end(v->path); if (q->rc) return q->rc;
    uint8_t *p = (uint8_t *)edit_xmalloc(1u << 20); int64_t n = 0, got; const int fd = v9_open(v->path, O_RDONLY | O_CLOEXEC | O_BINARY); if (fd < 0) { free(p); return VU_SYS(v->path); }
    while (n < 1 << 20 && (got = (int64_t)read(fd, p + n, (size_t)((1 << 20) - n))) > 0) n += got;
    v9_close_fd(fd); int rc = VU_OK, is = -1; uint64_t k = 0;
    if (!size || n <= 0) rc = vu_fail(err, errlen, VU_E_DATA, "%s: there is nothing in it", v->path);
    else if ((n >= 8 && !memcmp(p, "\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8)) || lkn_in("xls xlsb ods numbers", end)) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: tables of this kind, or with a password, are opened in another program", v->path);
    else if (want) { is = !strcmp(want, "csv") ? DTA_CSV : !strcmp(want, "json") ? DTA_JSON : !strcmp(want, "excel") ? DTA_EXCEL : !strcmp(want, "parquet") ? DTA_PARQUET : -1; if (is < 0) rc = lp_bad(q, "format", "csv, json, excel or parquet"); }
    else if (n >= 4 && !memcmp(p, "PAR1", 4)) is = DTA_PARQUET; else if (n >= 4 && !memcmp(p, "PK\3\4", 4)) is = DTA_EXCEL;
    if (!rc && (is < 0 || is == DTA_CSV || is == DTA_JSON)) {
        const char *g = as ? hx_name(as) : hx_may_be(p, (uint64_t)n); if (!g) rc = as ? lp_bad(q, "as", "an encoding that is known here") : vu_fail(err, errlen, VU_E_DATA, "%s: this is no text, and no table that is known here", v->path);
        v->as = g; if (is < 0) { while (k < (uint64_t)n && (p[k] <= ' ' || p[k] == 0xEF || p[k] == 0xBB || p[k] == 0xBF || p[k] >= 0xFE)) k++; is = lkn_in("json jsonl ndjson", end) || (!lkn_in("csv tsv tab txt", end) && k < (uint64_t)n && (p[k] == '{' || p[k] == '[')) ? DTA_JSON : DTA_CSV; }
    }
    free(p); v->format = is; return rc;
}
static int dta_open_go(VcolData *v, LpOpt *q) {
    char *err = q->err; const size_t errlen = q->errlen; V9Stat a, b; const char *sep = lp_text(q, "separator"), *sheet; char at[24]; const WJNode *s = lp_get(q, q->x, "sheet"); if (s && s->t == WJ_INT) { snprintf(at, sizeof at, "%lld", (long long)s->v.i); sheet = at; } else sheet = lp_text(q, "sheet"); const WJNode *h = lp_get(q, q->x, "header"); if (h && h->t != WJ_TRUE && h->t != WJ_FALSE) lp_bad(q, "header", "true or false");
    if (sep && (strlen(sep) != 1 || *sep == '"' || *sep == '\n' || *sep == '\r' || (uint8_t)*sep > 126)) lp_bad(q, "separator", "one character");
    if (q->rc) return q->rc;
    v->header = !h || h->t == WJ_TRUE; if (v9_stat(v->path, &a)) return VU_SYS(v->path);
    if (!V9_ISREG(a.st_mode)) return vu_fail(err, errlen, VU_E_ARG, "%s: this is no file", v->path);
    if (v->change && !(a.st_mode & 0222)) { v->change = 0; snprintf(v->why, sizeof v->why, "the file may only be read"); }
    int rc = dta_kind(v, q, (uint64_t)a.st_size); if (!rc) rc = dta_folder(v, err, errlen); if (!rc) rc = dta_copy(v, (uint64_t)a.st_size, err, errlen);
    if (rc) return rc;
    v->file = mde_file(&a); if (v9_stat(v->path, &b)) return VU_SYS(v->path);
    const MdeFile now = mde_file(&b); if (mde_other(&now, &v->file)) return vu_fail(err, errlen, VU_E_CONFLICT, "%s: somebody is writing it just now", v->path);
    if (v->format == DTA_CSV) { v->sep = sep ? *sep : 0; if (!sep) { conv_Map m; memset(&m, 0, sizeof m); if (map(v->source, &m, err, errlen)) return dta_e(err); v->sep = dtc_sep(m.p, m.n, v->path); conv_unmap(&m); } }
    if ((rc = dta_source(v, 1, sheet, err, errlen))) return rc;
    if (!v->ncol) return vu_fail(err, errlen, VU_E_DATA, "%s: there are no columns in it", v->path);
    if (v->bare) return VU_OK;
    DtaForm *f = v->now = dta_form_new(v, ++v->made, v->ncol); for (uint32_t k = 0; k < v->ncol; k++) { f->c[k].name = vu_dup(v->name[k], strlen(v->name[k])); f->c[k].from = k; if (v->format == DTA_PARQUET) dtp_type(&v->pq->c[k], &f->c[k]); }
    if (v->format != DTA_PARQUET && (rc = dta_look(v, f, err, errlen))) return rc;
    if ((rc = dta_fill(v, f, err, errlen))) return rc;
    return dta_version(f, &v->kept, err, errlen);
}
/* bare: only its cells are wanted, with dta_begin, dta_next and dta_end: no table is made of it, and vcol_data is not for it */
static int dta_open_as(const char *path, int change, int bare, const char *options, uint64_t n, VcolData **out, char *err, size_t errlen) {
    *out = NULL; LpOpt q; int rc = lp_open(&q, options, n, " format separator header as sheet ", err, errlen); VcolData *v = (VcolData *)edit_xcalloc(sizeof *v); w5map_init(&v->names); v->lock = -1; v->bare = bare; v->change = change != 0; if (!change) snprintf(v->why, sizeof v->why, "it was opened only to look at it");
    if (!rc && !(v->path = mde_real(path))) rc = VU_SYS(path);
    if (!rc) rc = dta_open_go(v, &q);
    lp_close(&q); if (rc) { vcol_data_close(v); return rc; }
    *out = v; return VU_OK;
}
int vcol_data_open(const char *path, int change, const char *options, uint64_t n, VcolData **out, char *err, size_t errlen) {
    VU_ERR; if (!path || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    return dta_open_as(path, change, 0, options, n, out, err, errlen);
}
void vcol_data_close(VcolData *v) {
    if (!v) return;
    dta_forget(v, 0); dta_form_free(v->now, 1); dta_unsource(v); dtp_free(v->pq); if (v->lock >= 0) { VCOL_FUNLOCK(v->lock); v9_close_fd(v->lock); }
    if (v->dir) dta_folder_gone(v->dir);
    for (uint32_t k = 0; v->name && k < v->ncol; k++) free(v->name[k]);
    free(v->name); w5map_free(&v->names); free(v->step); free(v->head); free(v->at); free(v->part); free(v->path); free(v->dir); free(v->source); free(v->noted); free(v);
}

/* ================================================================ the jobs */

static int dta_state(VcolData *v, WJBuf *o, char *err, size_t errlen) {
    static const char *const kind[] = {"csv", "json", "excel", "parquet"}; const DtaForm *f = v->now; uint64_t rows = 0, version = 0; V9Stat st; int rc = dta_table_rows(v, &rows, err, errlen); if (!rc) rc = dta_version(f, &version, err, errlen);
    if (rc) return rc;
    int other = v9_stat(v->path, &st) != 0; if (!other) { const MdeFile now = mde_file(&st); other = mde_other(&now, &v->file); }
    vu_s(o, "{\"path\":"); wj_quote((const uint8_t *)v->path, strlen(v->path), 0, o); vu_f(o, ",\"format\":\"%s\",\"table\":", kind[v->format]); if (f->none) vu_s(o, "null"); else wj_quote((const uint8_t *)f->table, strlen(f->table), 0, o); vu_f(o, ",\"rows\":%llu,\"columns\":[", VU_U(rows));
    for (uint32_t k = 0; k < f->n; k++) { vu_s(o, k ? ",{\"name\":" : "{\"name\":"); wj_quote((const uint8_t *)f->c[k].name, strlen(f->c[k].name), 0, o); vu_f(o, ",\"type\":\"%s\"}", dta_name(f->c[k].is)); }
    vu_f(o, "],\"change\":%s,\"why\":", v->change ? "true" : "false"); if (v->change) vu_s(o, "null"); else vu_q(o, v->why);
    const int theirs = version != v->kept; vu_f(o, ",\"changed\":%s,\"undo\":%s,\"redo\":%s,\"outside\":%s", theirs || v->saved != (int64_t)v->done ? "true" : "false", v->done && !theirs ? "true" : "false", v->done < v->nstep && !theirs ? "true" : "false", other ? "true" : "false");
    if (v->format == DTA_CSV) { vu_s(o, ",\"separator\":"); wj_quote((const uint8_t *)&v->sep, 1, 0, o); }
    if (v->format == DTA_CSV || v->format == DTA_EXCEL) vu_f(o, ",\"header\":%s", v->header ? "true" : "false");
    if (v->as) vu_f(o, ",\"as\":\"%s\"", v->as);
    if (v->format == DTA_EXCEL) { const XlBook *b = &v->book; vu_s(o, ",\"sheet\":"); vu_q(o, v->sheet < b->n ? b->s[v->sheet].name : ""); vu_s(o, ",\"sheets\":["); int any = 0; for (uint32_t k = 0; k < b->n; k++) if (b->s[k].grid) { if (any++) vu_s(o, ","); vu_q(o, b->s[k].name); } vu_s(o, "]"); }
    vu_s(o, ",\"finds\":true}"); return VU_OK;
}
static int dta_rows(VcolData *v, LpOpt *q, WJBuf *o) {
    char *err = q->err; const size_t errlen = q->errlen; const uint64_t at = (uint64_t)lp_in(q, q->x, "at", 0, 0, INT64_MAX); uint64_t n = (uint64_t)lp_in(q, q->x, "count", 100, 0, 10000); const DtaForm *f = v->now; if (q->rc) return q->rc;
    if (f->none) { vu_f(o, "{\"at\":%llu,\"rows\":[]}", VU_U(at)); return VU_OK; }
    W5Many *t = w5set_open(f->table, 2, err, errlen); if (!t) return dta_e(err);
    const uint64_t rows = w5set_rows(t); const uint32_t nc = w5set_ncols(t); W5Val *val = (W5Val *)edit_xcalloc((nc + 1ull) * sizeof *val); uint32_t got = 0; int rc = VU_OK; if (at >= rows) n = 0; else if (n > rows - at) n = rows - at;
    for (; n && got < nc && !rc; got++) if (w5set_values(t, got, at, n, &val[got], err, errlen)) { rc = dta_e(err); break; }
    if (!rc) { vu_f(o, "{\"at\":%llu,\"rows\":[", VU_U(at)); for (uint64_t r = 0; r < n && !rc; r++) { vu_s(o, r ? ",[" : "["); for (uint32_t k = 0; k < nc && !rc; k++) { if (k) vu_s(o, ","); if (w5v_json(&val[k], r, 0, o)) rc = vu_fail(err, errlen, VU_E_DATA, "a value cannot be shown"); } vu_s(o, "]"); if (o->n > DTA_BYTES) rc = vu_fail(err, errlen, VU_E_LIMIT, "these rows are too large to be shown at once: ask for fewer"); } vu_s(o, "]}"); }
    for (uint32_t k = 0; k < got; k++) w5v_free(&val[k]);
    free(val); w5set_close(t); return rc;
}
int vcol_data(VcolData *v, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; if (!v || !ask || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    enum { DTJ_STATE, DTJ_ROWS, DTJ_LEFT, DTJ_FIND, DTJ_CHECK, DTJ_CHANGE, DTJ_COLUMN, DTJ_UNDO, DTJ_REDO, DTJ_REPLACE, DTJ_SAVE, DTJ_ALL };
    static const struct { const char *name, *with; } job[DTJ_ALL] = {{"state", " do "}, {"rows", " do at count "}, {"left", " do "}, {"find", " do find case from back "}, {"check", " do "}, {"change", " do cells add remove typed "}, {"column", " do add drop rename to "}, {"undo", " do "}, {"redo", " do "}, {"replace", " do find with case column "}, {"save", " do path backup replace links anyway "}};
    LpOpt q; const uint64_t had = out->n; uint64_t cells = 0, wrong = 0; int k = 0, rc = lp_open(&q, ask, n, " do at count cells add remove typed find case from back with column drop rename to path backup replace links anyway ", err, errlen); const char *what = rc ? NULL : lp_text(&q, "do");
    if (!rc && !(rc = q.rc)) {
        while (what && k < DTJ_ALL && strcmp(what, job[k].name)) k++;
        if (!what || k == DTJ_ALL) rc = lp_bad(&q, "do", "state, rows, left, find, check, change, column, undo, redo, replace or save"); else rc = lp_known(&q, q.x, job[k].with);
        if (!rc && k >= DTJ_CHANGE) rc = dta_sync(v, err, errlen);
        if (!rc && k >= DTJ_CHECK && k != DTJ_UNDO && k != DTJ_REDO) rc = dta_sound(v, err, errlen);
        if (!rc && k >= DTJ_CHANGE && k < DTJ_SAVE && !v->change) rc = vu_fail(err, errlen, VU_E_PERM, "%s", v->why);
        if (!rc && ((k == DTJ_UNDO && !v->done) || (k == DTJ_REDO && v->done == v->nstep))) rc = vu_fail(err, errlen, VU_E_NOTFOUND, k == DTJ_UNDO ? "there is nothing to take back" : "there is nothing to do again");
        if (!rc) switch (k) {
            case DTJ_ROWS: rc = dta_rows(v, &q, out); break;
            case DTJ_LEFT: { char *top = NULL; DtaLeft l = {out, 0}; if (!(rc = dta_home(&top, err, errlen))) { vu_s(out, "["); dta_each(top, dta_left_one, &l); vu_s(out, "]"); } free(top); break; }
            case DTJ_FIND: rc = dta_finds(v, &q, out); break;
            case DTJ_REPLACE: rc = dta_replace(v, &q, &cells, &wrong); break;
            case DTJ_CHECK: rc = dta_check(v, out, err, errlen); break;
            case DTJ_CHANGE: rc = dta_change(v, &q); break;
            case DTJ_COLUMN: rc = dta_column(v, &q); break;
            case DTJ_UNDO: rc = dta_undo(v, err, errlen); break;
            case DTJ_REDO: rc = dta_redo(v, err, errlen); break;
            case DTJ_SAVE: rc = dta_save(v, &q); break;
            default: break;
        }
        if (k >= DTJ_CHANGE) dta_note(v);
        if (!rc && k != DTJ_ROWS && k != DTJ_LEFT && k != DTJ_CHECK && k != DTJ_FIND) rc = dta_state(v, out, err, errlen);
        if (!rc && k == DTJ_REPLACE) { out->n--; vu_f(out, ",\"cells\":%llu,\"wrong\":%llu}", VU_U(cells), VU_U(wrong)); }
    }
    if (rc) out->n = had;
    lp_close(&q); return rc;
}
