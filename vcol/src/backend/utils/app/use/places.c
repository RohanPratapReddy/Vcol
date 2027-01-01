/* places.c: part of use.c. What the hub knows about all files in the folders of this service together. Each file is looked at as if a page had asked for it alone: whoever has no right on it as a whole sees only its name.
 * What the hub keeps for a person lies among the settings of this account: "hub" (what the page wrote), "hub-checked", "hub-same"; with users each has files of their own */
#define WHB_MOST 20000u                                               /* files that are looked at */
#define WHB_STATE (4u << 20)
enum { WHB_DATABASE, WHB_DATASET, WHB_ARCHIVE, WHB_FS, WHB_IMPORT, WHB_OTHER, WHB_VERSIONS, WHB_KINDS };
static const char *const whb_word[WHB_KINDS] = {"database", "dataset", "archive", "fs", "import", "other", "versions"}, *const whb_use[4] = {"database", "dataset", "archive", "explorer"};
typedef struct { uint32_t folder; char *rel, *path; uint64_t size; int64_t mtime; int what; } WhbFile;
typedef struct { WhbFile *p; uint32_t n; } WhbFiles;
struct WhbKnown { uint64_t folder, stamp; int64_t user; char *rel, *json; };
struct WhbHeld { uint64_t no; uint32_t n; int *l; char **path; };
static void whb_known_drop(struct WhbKnown *k) { free(k->rel); free(k->json); memset(k, 0, sizeof *k); }
static void whb_let(struct WhbHeld *h) { for (uint32_t k = 0; k < h->n; k++) { lock_drop(h->l[k]); free(h->path[k]); } free(h->l); free(h->path); memset(h, 0, sizeof *h); }
/* what this connection holds it can still change itself: one use after the other, in the thread of the long questions. path NULL: enough */
static void whb_lend(const WuAsk *q, const char *path) { const struct WhbHeld *h = path ? q->state->held : NULL; lock_lend = -1; lock_lent = 0; for (uint32_t k = 0; h && k < h->n; k++) if (!strcmp(h->path[k], path)) lock_lend = h->l[k]; }
static void whb_state_free(WuState *s) { for (uint32_t k = 0; k < s->nknown; k++) whb_known_drop(&s->known[k]); free(s->known); if (s->held) { whb_let(s->held); free(s->held); } }

/* ---- the files */
static int whb_what(const char *path, const char *name, int *closed) {
    static const char *const in[] = {".csv", ".tsv", ".jsonl", ".xlsx", ".parquet"}; *closed = 0;
    if (wap_ends(name, ".vcol")) { const int k = wu_kind(path, closed); return *closed || k == WU_DATABASE ? WHB_DATABASE : k == WU_DATASET ? WHB_DATASET : k == WU_ARCHIVE ? WHB_ARCHIVE : k == WU_FS ? WHB_FS : WHB_OTHER; }
    for (size_t k = 0; k < sizeof in / sizeof *in; k++) if (wap_ends(name, in[k])) return WHB_IMPORT;
    return WHB_OTHER;
}
static int whb_beside(const char *name) {                             /* it belongs to another file, or is about to become one */
    static const char *const end[] = {".vcol.db", ".vcol.wal", ".vcol.lock", ".vcol.lock.next", ".vcol.readers", ".vcol.hist", ".vcol.sig", ".vcol.log", ".vcol.ckpt", ".ptn.lku", ".ver.lku", ".dvcol", ".avcol", ".vvcol", ".fvcol", ".qvcol"};
    for (size_t k = 0; k < sizeof end / sizeof *end; k++) if (wap_ends(name, end[k])) return 1;
    return *name == '.' || !wap_viewable(name);
}
static void whb_files_free(WhbFiles *l) { for (uint32_t k = 0; k < l->n; k++) { free(l->p[k].rel); free(l->p[k].path); } free(l->p); memset(l, 0, sizeof *l); }
static void whb_walk(const WuAsk *q, uint32_t folder, const char *dir, const char *rel, int deep, WhbFiles *l) {
    char **name = NULL; const int64_t n = sys_names(dir, &name);
    for (int64_t k = 0; k < n; k++) {
        char *p = vu_path(dir, name[k]); V9Stat st;
        if (l->n < WHB_MOST && !v9_told(q->stop) && !whb_beside(name[k]) && vso_part_ok(name[k], strlen(name[k])) && vk()->utf8((const uint8_t *)name[k], strlen(name[k])) && !sys_is_link(p) && !v9_stat(p, &st)) {
            const int in = V9_ISDIR(st.st_mode); char *r = *rel ? vu_path(rel, name[k]) : vu_dup(name[k], strlen(name[k]));
            if (q->text && !rg_text_on(q->text, p, in, NULL)) {}
            else if (in) { if (deep && !wap_ends(name[k], ".versions") && !wap_ends(name[k], VVF_END)) whb_walk(q, folder, p, r, deep - 1, l); }
            else if (V9_ISREG(st.st_mode)) { int closed; if (!(l->n & (l->n - 1))) l->p = (WhbFile *)conv_xrealloc(l->p, (l->n ? l->n * 2ull : 1) * sizeof *l->p); l->p[l->n++] = (WhbFile){folder, r, p, (uint64_t)st.st_size, (int64_t)st.st_mtime * 1000, whb_what(p, name[k], &closed)}; r = p = NULL; }
            free(r);
        }
        free(p); free(name[k]);
    }
    free(name);
}
static int whb_cmp(const void *a, const void *b) { const WhbFile *x = (const WhbFile *)a, *y = (const WhbFile *)b; return x->folder != y->folder ? x->folder < y->folder ? -1 : 1 : strcmp(x->rel, y->rel); }
static int whb_all(const WuAsk *q, WhbFiles *l) {
    memset(l, 0, sizeof *l); for (uint32_t k = 0; k < q->a->nfolder; k++) whb_walk(q, k, q->a->folder[k].root, "", 32, l);
    if (l->n) qsort(l->p, l->n, sizeof *l->p, whb_cmp);
    const int rc = wu_left(q); if (rc) whb_files_free(l);
    return rc;
}
/* the question as if the page of this one file had asked it. text: room for its error, which is no error of the whole */
static WuAsk whb_of(const WuAsk *q, const WhbFile *f, char *text, size_t room) { WuAsk w = wu_twin(q); w.folder = f->folder; w.rel = f->rel; w.err = text; w.errlen = room; *text = 0; return w; }
static int whb_may(const WuAsk *w, uint32_t need) { char *p = NULL; const int rc = wu_own(w, need, WU_THERE, &p); free(p); vt_code = 0; return !rc; }
static void whb_at(WJBuf *w, const WhbFile *f) { wu_n(w, "folder", f->folder); wu_q(w, "path", f->rel); }

/* ---- what is known about one */
static uint64_t whb_stamp(const WhbFile *f) {                         /* another number when it, or something beside it, has changed */
    static const char *const end[] = {".vcol", ".vcol.wal", ".vcol.db", ".ver.lku", ".dvcol", ".avcol", ".vvcol", ".fvcol", ".qvcol"}; const size_t n = strlen(f->path) - (wap_ends(f->path, ".vcol") ? 5 : 0); uint64_t h = 1469598103934665603ull; char *dir = vu_dir_of(f->path), *p = (char *)edit_xmalloc(n + 16); V9Stat st;
    for (size_t k = 0; k <= sizeof end / sizeof *end; k++) {
        char *conf = NULL; const char *at = p; if (k < sizeof end / sizeof *end) { memcpy(p, f->path, n); strcpy(p + n, end[k]); } else at = conf = vu_path(dir, "Config.vcol");
        const int none = v9_stat(at, &st) != 0; const uint64_t x[3] = {none, none ? 0 : (uint64_t)st.st_size, none ? 0 : (uint64_t)vu_mtime_ns(&st)};
        for (int z = 0; z < 3; z++) h = (h ^ x[z]) * 1099511628211ull ^ h >> 29;
        free(conf);
    }
    free(p); free(dir); return h;
}
static int whb_versions(const WuAsk *w, const WhbFile *f, WJBuf *out) {
    Vvr *v = NULL; uint64_t n = 0, older = 0, rows = 0, cells = 0, files = 0; int changed = 0, rc; if (!vvr_is(f->path)) return VU_OK;
    if ((rc = vvr_open(f->path, &v, WU_ERR(w)))) return rc;
    uint64_t nv; const VvlVersion *x = vvl_versions(v->p, &nv); for (uint64_t k = 0; k < nv; k++) if (!(x[k].flags & VVL_V_REMOVED)) { n++; older += vvl_files(v->p, NULL)[x[k].file].size; }
    WJBuf s = {NULL, 0, 0}; WJDoc d; wj_init(&d);
    if (!vvr_status(v, NULL, &s, &changed, WU_ERR(w)) && changed) {
        const int64_t r = wj_parse(&d, s.p, s.n), l = r < 0 ? -1 : ov_get(&d, r, "tables"); uint64_t at = (uint64_t)l + 1;
        for (uint32_t k = 0; l >= 0 && d.node[l].t == WJ_ARR && k < d.node[l].n; k++, at = wj_next(&d, at)) {
            const uint64_t in = (uint64_t)vj_int(&d, (int64_t)at, "rows_in", 0), gone = (uint64_t)vj_int(&d, (int64_t)at, "rows_out", 0), c = (uint64_t)vj_int(&d, (int64_t)at, "cells", 0); rows += in + gone; cells += c;
            const int64_t t = ov_get(&d, (int64_t)at, "table"); if (ov_is(&d, t, "files") || ov_is(&d, t, "tree")) files += (in > gone ? in : gone) + c;
        }
        if (f->what == WHB_ARCHIVE || f->what == WHB_FS) { vu_s(out, ",\"changed\":{"); wu_n(out, "files", files ? files : 1); vu_s(out, "}"); }
        else { vu_s(out, ",\"changed\":{"); if (rows) wu_n(out, "rows", rows); if (cells) wu_n(out, "values", cells); vu_s(out, "}"); }
    }
    if (!changed) vu_s(out, ",\"changed\":null");
    wu_n(out, "versions", n); wu_n(out, "older", older); wj_free(&d); free(s.p); vvr_close(v); return 1;
}
static uint64_t whb_pages(const WuData *o, WJBuf *names) {            /* names: a JSON list of [name, title of the kind] */
    WJBuf b = {NULL, 0, 0}; WJDoc d; char e[300]; uint64_t n = 0; int64_t l; wj_init(&d);
    if (!vcol_dataset_at(o->d, 2, "{\"do\":\"list\"}", &b, e, sizeof e) && (l = wj_parse(&d, b.p, b.n)) >= 0 && (l = ov_get(&d, l, "objects")) >= 0) {
        uint64_t at = (uint64_t)l + 1;
        for (uint64_t k = 0; k < d.node[l].n; k++, at = wj_next(&d, at)) { const int64_t kind = ov_get(&d, (int64_t)at, "kind"); const int page = ov_is(&d, kind, "page"); if (!page && !ov_is(&d, kind, "sheet")) continue; n += (uint64_t)page; if (names) { char *s = vj_dup(&d, ov_get(&d, (int64_t)at, "name")); vu_s(names, names->n > 1 ? ",[" : "["); vu_q(names, s ? s : ""); vu_s(names, page ? ",\"a page\"]" : ",\"a sheet\"]"); free(s); } }
    }
    vt_code = 0; wj_free(&d); free(b.p); return n;
}
typedef struct { uint64_t users; } WhbCount;
static int whb_count(void *who, const VfsPrincipal *p) { ((WhbCount *)who)->users += p->kind == VFS_USER && p->id != VFS_ADMIN; return 0; }
static void whb_facts(const WuAsk *q, const WhbFile *f, WJBuf *out) { /* the members behind size and mtime. What cannot be found out is left away */
    char e[800], z[300]; WuAsk w = whb_of(q, f, e, sizeof e); int closed = 0, had = 0;
    if (f->what < WHB_IMPORT && whb_may(&w, RG_SELECT)) {
        (void)whb_what(f->path, f->rel, &closed);
        if (closed) wu_b(out, "closed", 1);
        else {
            WuData o; Vac *a = NULL; Vfs *v = NULL; VacInfo i; uint64_t sum[5] = {0}, own, user; int both; had = whb_versions(&w, f, out) == 1; *e = 0;
            if (f->what == WHB_ARCHIVE) { if (!vac_open(f->path, NULL, &a, e, sizeof e)) { if (!vac_info(a, &i, e, sizeof e)) wu_n(out, "files", i.files); vac_close(a, z, sizeof z); } }
            else if (f->what == WHB_FS) {
                if (!wu_vfs_who(&w, f->path, 0, &v, &own, &user, &both)) { WhbCount c = {0}; if (!vfs_as(v, VFS_ADMIN, e, sizeof e) && !vfs_sums(v, sum, e, sizeof e)) wu_n(out, "files", sum[0]); if (!own && !vfs_principals(v, whb_count, &c, e, sizeof e)) wu_n(out, "people", c.users); vfs_close(v, z, sizeof z); }
            } else if (!wu_data_at(&w, f->path, 0, &o)) {
                VNames all; memset(&all, 0, sizeof all); uint64_t tables = 0, rows = 0; int rc = o.plain ? VU_OK : wu_dbs(&w, &o, &all); const uint64_t pages = whb_pages(&o, NULL);
                for (uint32_t k = 0; k < (o.plain ? 1 : all.n) && !rc; k++) { if ((!o.plain && (rc = vdb_use(o.d, all.c[k], e, sizeof e))) || (rc = wu_list(&w, &o))) break; tables += o.j.node[o.l].n; uint64_t at = (uint64_t)o.l + 1; for (uint32_t t = 0; t < o.j.node[o.l].n; t++, at = wj_next(&o.j, at)) rows += (uint64_t)vj_int(&o.j, (int64_t)at, "rows", 0); }
                if (!rc) { wu_n(out, "tables", tables); wu_n(out, "rows", rows); }
                wu_n(out, "pages", pages); vnames_free(&all); wu_data_end(&o);
            }
        }
    }
    if (!had) vu_s(out, ",\"versions\":0,\"changed\":null");
    vt_code = 0;
}
static void whb_say(const WuAsk *q, const WhbFile *f, WJBuf *out) {   /* one file, from what this connection knows when nothing has changed */
    vu_s(out, "{"); whb_at(out, f); wu_q(out, "what", whb_word[f->what]); wu_n(out, "size", f->size); wu_i(out, "mtime", f->mtime);
    if (f->what >= WHB_IMPORT) {                                      /* any file: changed is said from size and time alone, without reading it */
        char e[300], *l = vvr_cat(f->path, VVF_END, VVF_LIST); WuAsk w = whb_of(q, f, e, sizeof e); Vvr *v = NULL; V9Stat st; uint64_t n = 0, nv; int changed = 0;
        if (!v9_stat(l, &st) && whb_may(&w, RG_SELECT) && !vvr_open(f->path, &v, e, sizeof e) && v->kind == VVR_FILE) {
            const VvlVersion *x = vvl_versions(v->p, &nv); for (uint64_t k = 0; k < nv; k++) n += !(x[k].flags & VVL_V_REMOVED);
            char *store = vvf_store_path(v); changed = !v9_stat(f->path, &st) && !vvf_untouched(v, &st); if (!v9_stat(store, &st)) wu_n(out, "older", (uint64_t)st.st_size); free(store);
        }
        vvr_close(v); free(l); vt_code = 0; wu_n(out, "versions", n); vu_s(out, changed ? ",\"changed\":{\"files\":1}}" : ",\"changed\":null}"); return;
    }
    const uint64_t stamp = whb_stamp(f); WuState *s = q->state; struct WhbKnown *k = NULL; char *json = NULL;
    pthread_mutex_lock(&s->mu);
    for (uint32_t z = 0; z < s->nknown && !k; z++) if (s->known[z].folder == f->folder && s->known[z].user == q->user && !strcmp(s->known[z].rel, f->rel)) k = &s->known[z];
    if (k && k->stamp == stamp) json = vu_dup(k->json, strlen(k->json));
    pthread_mutex_unlock(&s->mu);
    if (!json) {
        WJBuf w = {NULL, 0, 0}; whb_facts(q, f, &w); wjb_put(&w, "", 1); json = (char *)w.p;
        pthread_mutex_lock(&s->mu); k = NULL;                         /* the other thread may have come first */
        for (uint32_t z = 0; z < s->nknown && !k; z++) if (s->known[z].folder == f->folder && s->known[z].user == q->user && !strcmp(s->known[z].rel, f->rel)) k = &s->known[z];
        if (k) { free(k->json); k->json = NULL; } else { if (s->nknown >= 2 * WHB_MOST) { for (uint32_t z = 0; z < s->nknown; z++) whb_known_drop(&s->known[z]); s->nknown = 0; } if (!(s->nknown & 255)) s->known = (struct WhbKnown *)conv_xrealloc(s->known, (s->nknown + 256ull) * sizeof *s->known); k = &s->known[s->nknown++]; k->folder = f->folder; k->user = q->user; k->rel = vu_dup(f->rel, strlen(f->rel)); }
        k->stamp = stamp; k->json = vu_dup(json, strlen(json)); pthread_mutex_unlock(&s->mu);
    }
    if (*json) { if (*json != ',') vu_s(out, ","); vu_s(out, json); }
    vu_s(out, "}"); free(json);
}
static int whb_one(const WuAsk *q, WhbFile *f) {                      /* the file that the question names */
    char *path = NULL; V9Stat st; int closed, rc = wu_own(q, RG_SELECT, WU_THERE, &path); memset(f, 0, sizeof *f); if (rc) return rc;
    if (v9_stat(path, &st)) { free(path); return vu_fail(WU_ERR(q), VU_E_IO, "it cannot be read"); }
    *f = (WhbFile){(uint32_t)q->folder, vu_dup(q->rel, strlen(q->rel)), path, (uint64_t)st.st_size, (int64_t)st.st_mtime * 1000, whb_what(path, q->rel, &closed)}; return VU_OK;
}
static void whb_one_end(WhbFile *f) { free(f->rel); free(f->path); }
static int whb_list(const WuAsk *q, WJBuf *out) {
    WhbFiles l; int rc = whb_all(q, &l); if (rc) return rc;
    vu_s(out, "{\"files\":["); for (uint32_t k = 0; k < l.n && !rc; k++) { if (k) vu_s(out, ","); whb_say(q, &l.p[k], out); rc = wu_left(q); }
    vu_s(out, "]}"); whb_files_free(&l); return rc;
}

/* ---- what is kept for this person */
static char *whb_kept_at(const WuAsk *q, const char *name, int make) { char t[64]; if (q->a->o->users) snprintf(t, sizeof t, "%s-%lld", name, (long long)q->user); else snprintf(t, sizeof t, "%s", name); return wap_settings(t, make); }
static char *whb_read(const WuAsk *q, const char *name) {             /* a JSON text; NULL: there is none that can be read */
    char *p = whb_kept_at(q, name, 0), e[300], *s = NULL; uint8_t *b = NULL; uint64_t n = 0; WJDoc d; wj_init(&d);
    if (p && vu_exists(p) == 1 && !vu_get_file(p, WHB_STATE, &b, &n, e, sizeof e) && wj_parse(&d, b, n) >= 0) s = vu_dup((const char *)b, (size_t)n);
    vt_code = 0; wj_free(&d); free(b); free(p); return s;
}
static int whb_write(const WuAsk *q, const char *name, const void *s, uint64_t n) {
    char *p = whb_kept_at(q, name, 1), *t = p ? tmp_name(p, "take") : NULL; int rc = t ? VU_OK : vu_fail(WU_ERR(q), VU_E_IO, "there is no folder for the settings of this account");
    const int fd = t ? v9_open(t, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600) : -1; if (t && (fd < 0 || wall(fd, s, n, 0))) rc = vu_fail(WU_ERR(q), VU_E_IO, "the settings cannot be written: %s", strerror(errno));
    if (fd >= 0) v9_close_fd(fd);
    if (!rc && v9_rename_replace(t, p)) rc = vu_fail(WU_ERR(q), VU_E_IO, "the settings cannot be written: %s", strerror(errno));
    if (rc && t) v9_unlink(t);
    free(t); free(p); return rc;
}
static int whb_keep(const WuAsk *q) {
    char *s = wu_text(q, "text"); WJDoc d; wj_init(&d); const int64_t x = s ? wj_parse(&d, (const uint8_t *)s, strlen(s)) : -1; int rc = x < 0 || d.node[x].t != WJ_OBJ ? vu_fail(WU_ERR(q), VU_E_ARG, "text has to be a JSON object") : strlen(s) > WHB_STATE ? vu_fail(WU_ERR(q), VU_E_LIMIT, "that is too much to keep") : VU_OK;
    if (!rc) rc = whb_write(q, "hub", s, strlen(s));
    wj_free(&d); free(s); return rc;
}

/* ---- the same bytes somewhere else */
typedef struct { FILE *f; int same; const WuAsk *q; } WhbSame;
static int whb_same_sink(void *who, const uint8_t *p, uint64_t n) {
    WhbSame *s = (WhbSame *)who; uint8_t b[1 << 14];
    for (uint64_t at = 0; at < n && s->same;) { const size_t m = n - at < sizeof b ? (size_t)(n - at) : sizeof b; if (fread(b, 1, m, s->f) != m || memcmp(b, p + at, m)) s->same = 0; at += m; }
    return !s->same || v9_told(s->q->stop);
}
typedef struct { const char *name; uint64_t size; char **in; uint64_t *of; int64_t *mtime; uint32_t n; } WhbNamed;
static int whb_named(void *who, const VacEntry *e) {
    WhbNamed *s = (WhbNamed *)who; const char *t = strrchr(e->path, '/'); if (e->kind != VAC_FILE || strcmp(t ? t + 1 : e->path, s->name)) return 0;
    s->in = (char **)conv_xrealloc(s->in, (s->n + 1ull) * sizeof *s->in); s->of = (uint64_t *)conv_xrealloc(s->of, (s->n + 1ull) * 8); s->mtime = (int64_t *)conv_xrealloc(s->mtime, (s->n + 1ull) * 8); s->in[s->n] = vu_dup(e->path, strlen(e->path)); s->of[s->n] = e->size; s->mtime[s->n++] = e->mtime; return s->n >= 20;
}
static int whb_copies(const WuAsk *q, const WhbFiles *l, const WhbFile *f, WJBuf *out) {
    int some = 0, rc = VU_OK; char e[600], z[300]; vu_s(out, "[");
    for (uint32_t k = 0; k < l->n && !(rc = wu_left(q)); k++) {
        const WhbFile *x = &l->p[k]; if (x->folder == f->folder && !strcmp(x->rel, f->rel)) continue;
        const int named = !strcmp(wap_tail(x->rel), wap_tail(f->rel)); int same = 0; WuAsk w = whb_of(q, x, e, sizeof e);
        if (x->what == f->what && (named || x->size == f->size) && whb_may(&w, RG_SELECT) && !wu_same_bytes(&w, f->path, x->path, &same) && (named || (same && f->size))) {
            char *dir = vu_dup(x->rel, strlen(x->rel)), *cut = strrchr(dir, '/'); if (cut) *cut = 0; else *dir = 0;
            vu_s(out, some++ ? ",{" : "{"); whb_at(out, x); wu_q(out, "what", whb_word[x->what]); wu_q(out, "where", *dir ? dir : q->a->folder[x->folder].name); wu_b(out, "same", same); wu_i(out, "time", x->mtime); vu_s(out, "}"); free(dir);
        }
        if (x->what != WHB_ARCHIVE || !whb_may(&w, RG_SELECT)) continue;
        Vac *a = NULL; WhbNamed s; memset(&s, 0, sizeof s); s.name = wap_tail(f->rel); if (vac_open(x->path, NULL, &a, e, sizeof e)) { vt_code = 0; continue; }
        (void)vac_list(a, "", 0, whb_named, &s, e, sizeof e);
        for (uint32_t i = 0; i < s.n; i++) {
            WhbSame c = {v9_fopen(f->path, "rb"), s.of[i] == f->size, q}; if (c.f && c.same && vac_show(a, s.in[i], 0, VAC_NONE, whb_same_sink, &c, e, sizeof e)) c.same = 0;
            if (c.f) fclose(c.f); else c.same = 0;
            char *t = vu_join("in it: ", s.in[i]); vu_s(out, some++ ? ",{" : "{"); whb_at(out, x); wu_q(out, "what", "archive"); wu_q(out, "where", t); wu_b(out, "same", c.same); wu_i(out, "time", s.mtime[i] / 1000000 ? s.mtime[i] / 1000000 : x->mtime); vu_s(out, "}"); free(t); free(s.in[i]);
        }
        free(s.in); free(s.of); free(s.mtime); vac_close(a, z, sizeof z); vt_code = 0;
    }
    vu_s(out, "]"); return rc;
}

/* ---- everything about one file */
static int whb_used(const WuAsk *q, const WhbFiles *l, const WhbFile *f, WJBuf *out) {      /* programs of databases that name it */
    int some = 0, rc = VU_OK; char e[600]; const char *name = wap_tail(f->rel); vu_s(out, "[");
    for (uint32_t k = 0; k < l->n && !(rc = wu_left(q)); k++) {
        const WhbFile *x = &l->p[k]; WuAsk w = whb_of(q, x, e, sizeof e); WuData o; if (x->what != WHB_DATABASE || !strcmp(x->path, f->path) || !whb_may(&w, RG_SELECT) || wu_data_at(&w, x->path, 0, &o)) { vt_code = 0; continue; }
        WJBuf b = {NULL, 0, 0}; WJDoc d; int64_t t; wj_init(&d);
        if (!o.plain && !vdb_code_list(o.d, 1, &b, e, sizeof e) && (t = wj_parse(&d, b.p, b.n)) >= 0 && (t = ov_get(&d, t, "objects")) >= 0) {
            uint64_t at = (uint64_t)t + 1;
            for (uint32_t i = 0; i < d.node[t].n; i++, at = wj_next(&d, at)) {
                char *text = vj_dup(&d, ov_get(&d, (int64_t)at, "text")), *is = vj_dup(&d, ov_get(&d, (int64_t)at, "name")), *kind = vj_dup(&d, ov_get(&d, (int64_t)at, "kind")); const char *p = text ? strstr(text, name) : NULL;
                if (p && (p == text || strchr("'\"/\\ (", p[-1]))) { vu_s(out, some++ ? ",{" : "{"); whb_at(out, x); wu_q(out, "what", "database"); wu_q(out, "name", wap_tail(x->rel)); wu_q(out, "where", is); wu_q(out, "note", kind); vu_s(out, "}"); }
                free(text); free(is); free(kind);
            }
        }
        wj_free(&d); free(b.p); wu_data_end(&o); vt_code = 0;
    }
    vu_s(out, "]"); return rc;
}
static const char *whb_words(uint32_t b) { return (b & RG_ALL) == RG_ALL ? "all" : b & (RG_INSERT | RG_UPDATE | RG_DELETE) ? b & RG_SELECT ? "read and write" : "write" : b & RG_SELECT ? "read" : b ? "some of it" : "nothing"; }
static void whb_when(int64_t ms, char *t, size_t room) { const time_t s = (time_t)(ms / 1000); struct tm x; memset(&x, 0, sizeof x); 
#ifdef _WIN32
    localtime_s(&x, &s);
#else
    localtime_r(&s, &x);
#endif
    strftime(t, room, "%Y-%m-%d %H:%M", &x); }
static int whb_people(const WuAsk *q, const WhbFile *f, const char *stop, int off, VNames *names, WJBuf *out, uint32_t *n);
static int whb_about(const WuAsk *q, WJBuf *out) {
    WhbFile f; WhbFiles l; WJBuf b = {NULL, 0, 0}; WJDoc d; wj_init(&d); int64_t x; char e[600]; int rc = whb_one(q, &f); if (rc) return rc;
    if ((rc = whb_all(q, &l))) { whb_one_end(&f); return rc; }
    vu_s(out, "{\"file\":"); whb_say(q, &f, &b); wjb_put(out, b.p, b.n); vu_s(out, ",\"in\":["); x = wj_parse(&d, b.p, b.n); int some = 0;
    static const struct { const char *key, *name, *one, *many; int also; } part[] = {{"tables", "Tables", "table", "tables", 0}, {"rows", "Rows", "row", "rows", 0}, {"files", "Files", "file", "files", 0}, {"pages", "Pages", "page", "pages", 1}, {"people", "Users", "user", "users", 0}};
    for (size_t k = 0; k < sizeof part / sizeof *part; k++) {
        const int64_t v = vj_int(&d, x, part[k].key, -1); char t[60]; if (v < 0 || (!v && part[k].also)) continue;
        snprintf(t, sizeof t, "%lld %s", (long long)v, v == 1 ? part[k].one : part[k].many); vu_s(out, some++ ? ",{" : "{"); wu_q(out, "name", part[k].name); wu_q(out, "value", t); wu_q(out, "use", part[k].also ? "dataset" : whb_use[f.what & 3]); vu_s(out, "}");
    }
    vu_s(out, "],\"checked\":"); wj_free(&d); wj_init(&d); char *was = whb_read(q, "hub-checked"); int64_t c = was ? wj_parse(&d, (const uint8_t *)was, strlen(was)) : -1, a = c < 0 ? -1 : ov_get(&d, c, "files"); int found = 0;
    uint64_t at = (uint64_t)a + 1; for (uint32_t k = 0; a >= 0 && k < d.node[a].n && !found; k++, at = wj_next(&d, at)) {
        const int64_t y = (int64_t)at; char *p = vj_dup(&d, ov_get(&d, y, "path"));      /* as long as it is the same file */
        if (p && !strcmp(p, f.path) && vj_int(&d, y, "size", -1) == (int64_t)f.size && vj_int(&d, y, "mtime", -1) == f.mtime) { found = 1; vu_f(out, "{\"time\":%lld,\"whole\":%s}", (long long)vj_int(&d, c, "time", 0), wap_flag(&d, y, "whole") ? "true" : "false"); }
        free(p);
    }
    if (!found) vu_s(out, "null");
    free(was); wj_free(&d); wj_init(&d); b.n = 0; Vvr *v = NULL; const VvlVersion *top = NULL; vu_s(out, ",\"newest\":");
    if (vvr_is(f.path) && !vvr_open(f.path, &v, e, sizeof e)) { uint64_t nv; const VvlVersion *y = vvl_versions(v->p, &nv); for (uint64_t k = 0; k < nv; k++) if (!(y[k].flags & VVL_V_REMOVED)) top = &y[k]; }
    if (top) { char *note = vu_dup(vvl_text(v->p, top->note_off), top->note_len), t[40]; snprintf(t, sizeof t, "version %llu", VU_U(top->number)); vu_s(out, "{"); wu_q(out, "note", *note ? note : t); wu_i(out, "time", top->time); vu_s(out, "}"); free(note); } else vu_s(out, "null");
    vu_s(out, ",\"trials\":["); some = 0;
    if (v) {
        uint64_t nb, nv; const VvlBranch *y = vvl_branches(v->p, &nb); const VvlVersion *z = vvl_versions(v->p, &nv);
        for (uint64_t k = 0; k < nb; k++) {                           /* the first branch is the file itself */
            if (!k || y[k].flags & VVL_B_REMOVED) continue;
            char *name = vu_dup(vvl_text(v->p, y[k].name_off), y[k].name_len), *by = NULL; for (uint64_t i = 0; i < nv; i++) if (z[i].number == y[k].newest) by = vu_dup(vvl_text(v->p, z[i].note_off) + z[i].note_len, z[i].author_len);
            vu_s(out, some++ ? ",{" : "{"); wu_q(out, "name", name); wu_q(out, "by", by ? by : ""); vu_s(out, "}"); free(name); free(by);
        }
        vvr_close(v);
    }
    vu_s(out, "],\"copies\":"); vt_code = 0; if (!rc) rc = whb_copies(q, &l, &f, out);
    vu_s(out, ",\"used\":"); if (!rc) rc = whb_used(q, &l, &f, out);
    vu_s(out, ",\"rights\":["); uint32_t whole = RG_ALL; if (q->text) (void)rg_text_on(q->text, f.path, 0, &whole);
    vu_s(out, "{"); wu_q(out, "where", q->user ? "you, on this computer" : "this computer"); wu_q(out, "may", whb_words(whole)); vu_s(out, ",\"many\":false,"); vu_f(out, "\"folder\":%u}", f.folder);
    uint32_t n = 0; b.n = 0; VNames who; memset(&who, 0, sizeof who); if (!rc && !whb_people(q, &f, NULL, 0, &who, &b, &n) && n) { char t[40]; snprintf(t, sizeof t, "%u %s", n, n == 1 ? "person" : "people"); vu_s(out, ",{"); wu_q(out, "where", f.what == WHB_FS ? "in the file system" : "in the database"); wu_q(out, "may", t); vu_s(out, ",\"many\":true}"); }
    vu_s(out, "]}"); vnames_free(&who); vt_code = 0; free(b.p); wj_free(&d); whb_files_free(&l); whb_one_end(&f); return rc;
}

/* ---- words inside the files. Names of files the page finds by itself */
typedef struct { const WuAsk *q; WJBuf *out; uint64_t some, most, all[4], versions, until; const char *text; } WhbFind;
static int whb_late(const WhbFind *s) { return v9_told(s->q->stop) || sys_mono_ms() > s->until; }
static void whb_hit(WhbFind *s, const WhbFile *f, const char *use, const char *name, const char *note, const char *in, const char *table) {
    int k = 0; while (k < 4 && strcmp(whb_use[k], use)) k++;
    if (k < 4) s->all[k]++; else s->versions++;
    if (s->some >= s->most) return;
    vu_s(s->out, s->some++ ? ",{" : "{"); wu_q(s->out, "use", use); vu_s(s->out, ",\"at\":{"); whb_at(s->out, f); vu_s(s->out, "}"); wu_q(s->out, "name", name); wu_q(s->out, "note", note);
    if (in) wu_q(s->out, "inside", in);
    if (table) wu_q(s->out, "table", table);
    vu_s(s->out, "}");
}
typedef struct { WhbFind *s; const WhbFile *f; } WhbIn;
static int whb_find_name(void *who, const VacEntry *e) { WhbIn *i = (WhbIn *)who; const char *t = strrchr(e->path, '/'); if (e->kind != VAC_FOLDER && wu_within(t ? t + 1 : e->path, i->s->text) && vk()->utf8((const uint8_t *)e->path, strlen(e->path))) whb_hit(i->s, i->f, "archive", t ? t + 1 : e->path, i->f->rel, e->path, NULL); return whb_late(i->s); }
static int whb_find_entry(void *who, const WuEntry *e) { WhbIn *i = (WhbIn *)who; if (e->name && wu_within(e->name, i->s->text)) whb_hit(i->s, i->f, "explorer", e->name, i->f->rel, e->path, NULL); return whb_late(i->s); }
static int whb_find_user(void *who, const VfsPrincipal *p) { WhbIn *i = (WhbIn *)who; if (p->kind != VFS_ALLUSERS && p->name && wu_within(p->name, i->s->text)) whb_hit(i->s, i->f, "explorer", p->name, p->kind == VFS_USER ? "a user" : "a group", NULL, NULL); return 0; }
static void whb_find_words(WhbFind *s, const WuAsk *w, const WhbFile *f, uint64_t user, int all) {      /* the engine of the search page, in steps: a long text is given up when the time is over */
    static const char *const place[] = {"table", "table", "archive", "disk"}; VcolSearchMay may; memset(&may, 0, sizeof may); may.permissions = s->q->text; may.user = user; may.all_files = all; char e[600]; WJBuf next = {NULL, 0, 0}; uint32_t got = 0;
    for (int step = 0; step < 64 && !whb_late(s) && got < s->most; step++) {
        WJBuf a = {NULL, 0, 0}, r = {NULL, 0, 0}; WJDoc d; wj_init(&d); vu_s(&a, "{\"do\":\"find\",\"case\":false,\"regex\":false,\"program\":\"none\",\"wide\":40"); wu_q(&a, "pattern", s->text); wu_q(&a, place[f->what], f->path); wu_n(&a, "most", s->most - got); wu_n(&a, "bytes", 16u << 20);
        if (f->what == WHB_FS && user && !s->q->text) wu_n(&a, "user", user);
        if (next.n) { vu_s(&a, ",\"next\":"); wjb_put(&a, next.p, next.n); }
        vu_s(&a, "}"); int rc = vcol_search_as(s->q->text ? &may : NULL, (const char *)a.p, a.n, &r, e, sizeof e); const int64_t x = rc ? -1 : wj_parse(&d, r.p, r.n), l = x < 0 ? -1 : ov_get(&d, x, "hits"); uint64_t at = (uint64_t)l + 1; next.n = 0; free(a.p);
        for (uint32_t k = 0; l >= 0 && k < d.node[l].n; k++, at = wj_next(&d, at)) {
            const int64_t h = (int64_t)at; char *text = vj_dup(&d, ov_get(&d, h, "text")), *path = vj_dup(&d, ov_get(&d, h, "path")), *tab = vj_dup(&d, ov_get(&d, h, "table")), *col = vj_dup(&d, ov_get(&d, h, "column")); WJBuf t = {NULL, 0, 0}; got++;
            for (char *p = text; p && *p; p++) if ((uint8_t)*p < 32) *p = ' ';
            if (f->what < WHB_ARCHIVE) { if (col) { vu_s(&t, col); vu_f(&t, ", row %lld: ", (long long)vj_int(&d, h, "row", 0) + 1); } vu_s(&t, text ? text : ""); wjb_put(&t, "", 1); whb_hit(s, f, whb_use[f->what], tab && *tab ? tab : wap_tail(f->rel), (const char *)t.p, NULL, tab && *tab ? tab : NULL); }
            else {
                const char *in = path ? path : ""; const size_t z = strlen(f->path); if (!strncmp(in, f->path, z)) { in += z; while (*in == ':' || (*in == '/' && f->what == WHB_ARCHIVE)) in++; }
                const int64_t line = vj_int(&d, h, "line", 0); if (line) vu_f(&t, "line %lld: ", (long long)line); vu_s(&t, text ? text : ""); wjb_put(&t, "", 1); whb_hit(s, f, whb_use[f->what], wap_tail(in), (const char *)t.p, in, NULL);
            }
            free(t.p); free(text); free(path); free(tab); free(col);
        }
        const int64_t more = x < 0 ? -1 : ov_get(&d, x, "next"); if (more >= 0 && d.node[more].t != WJ_NULL) wj_dump(&d, (uint64_t)more, 0, &next);
        wj_free(&d); free(r.p); if (!next.n) break;
    }
    (void)w; free(next.p); vt_code = 0;
}
static int whb_find(const WuAsk *q, WJBuf *out) {
    char *text = wu_text(q, "text"), e[600], z[300]; const int64_t m = wu_int(q, "most", 40); WhbFiles l; if (!text || strlen(text) < 2) { free(text); return vu_fail(WU_ERR(q), VU_E_ARG, "two letters at least"); }
    WhbFind s; memset(&s, 0, sizeof s); s.q = q; s.out = out; s.text = text; s.most = m > 0 && m <= 1000 ? (uint64_t)m : 40; s.until = sys_mono_ms() + 5000; int rc = whb_all(q, &l); if (rc) { free(text); return rc; }
    vu_s(out, "{\"hits\":[");
    for (int turn = 0; turn < 2; turn++) for (uint32_t k = 0; k < l.n && !whb_late(&s); k++) {      /* the names in all files, then the words */
        const WhbFile *f = &l.p[k]; WuAsk w = whb_of(q, f, e, sizeof e); WhbIn in = {&s, f}; Vac *a = NULL; Vfs *v = NULL; WuData o; int closed; if (f->what >= WHB_IMPORT || !whb_may(&w, RG_SELECT) || (whb_what(f->path, f->rel, &closed), closed)) continue;
        uint64_t own = 0, user = 0; int both; if (f->what == WHB_FS && wu_vfs_who(&w, f->path, 0, &v, &own, &user, &both)) { vt_code = 0; continue; }
        if (turn) whb_find_words(&s, &w, f, user, !own);
        else if (v) { (void)wu_walk(&w, v, "/", 0, whb_find_entry, &in); if (!own && !vfs_as(v, VFS_ADMIN, e, sizeof e)) (void)vfs_principals(v, whb_find_user, &in, e, sizeof e); }
        else if (f->what == WHB_ARCHIVE) { if (!vac_open(f->path, NULL, &a, e, sizeof e)) { (void)vac_list(a, "", 0, whb_find_name, &in, e, sizeof e); vac_close(a, z, sizeof z); } }
        else if (!wu_data_at(&w, f->path, 0, &o)) {
            VNames all; memset(&all, 0, sizeof all); int bad = o.plain ? 0 : wu_dbs(&w, &o, &all); WJBuf p = {NULL, 0, 0}; WJDoc d; wj_init(&d); vu_s(&p, "["); (void)whb_pages(&o, &p); vu_s(&p, "]"); const int64_t x = wj_parse(&d, p.p, p.n);
            uint64_t at = (uint64_t)x + 1; for (uint32_t i = 0; x >= 0 && i < d.node[x].n; i++, at = wj_next(&d, at)) { char *name = vj_dup(&d, (int64_t)at + 1), *is = vj_dup(&d, (int64_t)wj_next(&d, at + 1)); if (name && wu_within(name, text)) whb_hit(&s, f, "dataset", name, is ? is : "", NULL, NULL); free(name); free(is); }
            for (uint32_t i = 0; i < (o.plain ? 1 : all.n) && !bad; i++) {
                if ((!o.plain && vdb_use(o.d, all.c[i], e, sizeof e)) || wu_list(&w, &o)) break;
                at = (uint64_t)o.l + 1; for (uint32_t t = 0; t < o.j.node[o.l].n; t++, at = wj_next(&o.j, at)) { char *name = vj_dup(&o.j, ov_get(&o.j, (int64_t)at, "name")); if (name && wu_within(name, text)) whb_hit(&s, f, whb_use[f->what], name, "a table", NULL, name); free(name); }
            }
            wj_free(&d); free(p.p); vnames_free(&all); wu_data_end(&o);
        }
        if (v) vfs_close(v, z, sizeof z);
        Vvr *r = NULL; if (!turn && vvr_is(f->path) && !vvr_open(f->path, &r, e, sizeof e)) {
            uint64_t nv; const VvlVersion *y = vvl_versions(r->p, &nv);
            for (uint64_t i = nv; i--;) { char *note = y[i].flags & VVL_V_REMOVED ? NULL : vu_dup(vvl_text(r->p, y[i].note_off), y[i].note_len), t[60]; snprintf(t, sizeof t, "version %llu", VU_U(y[i].number)); if (note && wu_within(note, text)) whb_hit(&s, f, "versions", note, t, NULL, NULL); free(note); }
            vvr_close(r);
        }
        vt_code = 0;
    }
    vu_s(out, "],\"all\":{"); for (int k = 0; k < 4; k++) if (s.all[k]) wu_n(out, whb_use[k], s.all[k]);
    if (s.versions) wu_n(out, "versions", s.versions);
    vu_s(out, "}}"); free(text); whb_files_free(&l); return wu_left(q);
}

/* ---- is every byte as it was written */
typedef struct { char **p; uint32_t n; uint64_t all, dead; int bad; char why[400]; } WhbBad;      /* p: what cannot be read; bad without any: the file as a whole */
static void whb_bad(WhbBad *b, const char *name) { for (uint32_t k = 0; k < b->n; k++) if (!strcmp(b->p[k], name)) return; b->bad = 1; if (b->n < 1000) { b->p = (char **)conv_xrealloc(b->p, (b->n + 1ull) * sizeof *b->p); b->p[b->n++] = vu_dup(name, strlen(name)); } }
static void whb_bad_end(WhbBad *b) { for (uint32_t k = 0; k < b->n; k++) free(b->p[k]); free(b->p); memset(b, 0, sizeof *b); }
static int whb_no_sink(void *who, const uint8_t *p, uint64_t n) { (void)p; (void)n; return v9_told(((const WuAsk *)who)->stop); }
static int whb_reads(const WuAsk *w, const WhbFile *f, const char *name) {      /* can this part be read there? */
    char e[600], z[300]; int rc;
    if (f->what == WHB_ARCHIVE) { Vac *a = NULL; if (vac_open(f->path, NULL, &a, e, sizeof e)) return 0; rc = vac_show(a, name, 0, VAC_NONE, whb_no_sink, (void *)(uintptr_t)w, e, sizeof e); vac_close(a, z, sizeof z); return !rc; }
    Vfs *v = NULL; VfsEntry s; uint64_t got = 1; uint8_t *b = (uint8_t *)edit_xmalloc(1 << 20); rc = vfs_open(f->path, &(VfsOpt){.read_only = 1}, &v, e, sizeof e); if (!rc && !(rc = vfs_stat(v, name, &s, e, sizeof e))) { const uint64_t size = s.size; for (uint64_t at = 0; at < size && !rc && got; at += got) { rc = vfs_read(v, name, at, b, 1 << 20, &got, e, sizeof e); if (!rc && v9_told(w->stop)) rc = 1; } }
    if (v) vfs_close(v, z, sizeof z);
    free(b); return !rc;
}
typedef struct { const WuAsk *w; const WhbFile *f; WhbBad *b; } WhbTry;
static int whb_try(void *who, const WuEntry *e) { WhbTry *t = (WhbTry *)who; if (e->kind == VFS_FILE) { t->b->all++; if (!whb_reads(t->w, t->f, e->path) && !v9_told(t->w->stop)) whb_bad(t->b, e->path); } return v9_told(t->w->stop); }
static int whb_check_tables(const WuAsk *w, const WhbFile *f, WhbBad *b) {
    WuData o; VNames all; memset(&all, 0, sizeof all); WJBuf s = {NULL, 0, 0}; WJDoc d; wj_init(&d); int rc;
    if (f->what == WHB_ARCHIVE || f->what == WHB_FS) {                /* its tables are ours: only whether they are in order, and the room */
        Vdb *v = NULL; char z[300]; if ((rc = vdb_open(f->path, &(VdbOpt){.read_only = 1}, &v, WU_ERR(w)))) return rc;
        const int64_t bad = vdb_verify(v, NULL, NULL, WU_ERR(w)); if (bad) rc = bad < 0 ? (int)bad : vu_fail(WU_ERR(w), VU_E_CORRUPT, "its tables do not fit together");
        if (!rc && !vdb_state(v, &s, WU_ERR(w))) { const int64_t x = wj_parse(&d, s.p, s.n); if (x >= 0) b->dead = (uint64_t)vj_int(&d, x, "dead", 0); }
        wj_free(&d); free(s.p); (void)vdb_close(v, z, sizeof z); return rc;
    }
    if ((rc = wu_data_at(w, f->path, 0, &o))) return rc;
    if (!o.plain) rc = wu_dbs(w, &o, &all);
    for (uint32_t k = 0; k < (o.plain ? 1 : all.n) && !rc; k++) {
        if ((!o.plain && (rc = vdb_use(o.d, all.c[k], WU_ERR(w)))) || (rc = wu_list(w, &o))) break;
        uint64_t at = (uint64_t)o.l + 1; for (uint32_t t = 0; t < o.j.node[o.l].n && !(rc = wu_left(w)); t++, at = wj_next(&o.j, at)) {
            char *name = vj_dup(&o.j, ov_get(&o.j, (int64_t)at, "name")), e[600]; b->all++; int bad;
            if (o.plain) { char *p = wu_plain_at(&o, f->path, name); VuReport r; bad = vu_validate(p, NULL, NULL, &r, e, sizeof e); if (!bad) { bad = !r.ok; vu_report_free(&r); } free(p); }
            else bad = vdb_verify(o.d, name, NULL, e, sizeof e) < 0;  /* a row that breaks a rule is no damage */
            if (bad && !v9_told(w->stop)) { if (!*b->why && *e) snprintf(b->why, sizeof b->why, "%.390s", e); whb_bad(b, name); }
            free(name);
        }
    }
    if (!rc && !o.plain && !vdb_state(o.d, &s, WU_ERR(w))) { const int64_t x = wj_parse(&d, s.p, s.n); if (x >= 0) b->dead = (uint64_t)vj_int(&d, x, "dead", 0); }
    wj_free(&d); free(s.p); vnames_free(&all); wu_data_end(&o); vt_code = 0; return rc;
}
static int whb_check_one(const WuAsk *w, const WhbFile *f, WhbBad *b) {      /* rc: only that it was stopped */
    char e[800] = "", z[300]; int rc = VU_OK, closed = 0; (void)whb_what(f->path, f->rel, &closed); memset(b, 0, sizeof *b);
    if (f->what < WHB_IMPORT && !closed) {
        rc = whb_check_tables(w, f, b);
        if (f->what == WHB_ARCHIVE) {
            Vac *a = NULL; VacReport r; VacInfo i; memset(&r, 0, sizeof r);      /* also when a table is damaged: which files does it hit? */
            if (!(rc = vac_open(f->path, NULL, &a, WU_ERR(w)))) { rc = vac_test(a, wu_go, (void *)(uintptr_t)w, &r, WU_ERR(w)); for (uint64_t k = 0; k < r.n; k++) if (r.note[k].path) whb_bad(b, r.note[k].path); if (!vac_info(a, &i, e, sizeof e)) { b->all = i.files; b->dead += i.dead; } vac_close(a, z, sizeof z); }
            vac_report_free(&r);
        } else if (f->what == WHB_FS) {
            Vfs *v = NULL; VfsReport r; uint64_t sum[5];
            if (!(rc = vfs_open(f->path, &(VfsOpt){.read_only = 1}, &v, WU_ERR(w)))) { if (!(rc = vfs_check(v, 1, &r, WU_ERR(w)))) b->all = r.files; else { WhbTry t = {w, f, b}; char keep[400]; snprintf(keep, sizeof keep, "%.390s", w->err); (void)wu_walk(w, v, "/", 0, whb_try, &t); snprintf(w->err, w->errlen, "%s", keep); } if (!rc && !vfs_sums(v, sum, e, sizeof e)) b->dead += sum[4]; vfs_close(v, z, sizeof z); }
        }
        if (rc) { b->bad = 1; if (!*b->why) snprintf(b->why, sizeof b->why, "%.390s", w->err); }
    } else {
        FILE *x = v9_fopen(f->path, "rb"); uint8_t *p = (uint8_t *)edit_xmalloc(1 << 20); if (!x) b->bad = 1; else { while (fread(p, 1, 1 << 20, x) && !v9_told(w->stop)) {} b->bad = ferror(x) != 0; fclose(x); } free(p);
    }
    vt_code = 0; return wu_left(w);
}
static int whb_check(WuAsk *q, WJBuf *out) {
    WhbFiles l; int rc = whb_all(q, &l); if (rc) return rc;
    struct { uint64_t files, whole, dead, rows, values, changed; } sum[WHB_KINDS]; memset(sum, 0, sizeof sum); WJBuf bad = {NULL, 0, 0}, each = {NULL, 0, 0}; uint32_t some = 0, looked = 0; const int64_t now = vu_now_ms();
    for (uint32_t k = 0; k < l.n && !rc; k++) {
        const WhbFile *f = &l.p[k]; char e[800]; WuAsk w = whb_of(q, f, e, sizeof e); WhbBad b; q->last = 0; wu_tell(q, k, l.n);      /* files are counted, not what is in them */
        V9Work quiet = {q->stop, NULL, NULL}, *was = v9_work; if (!whb_may(&w, RG_SELECT)) continue;
        v9_work = &quiet; rc = whb_check_one(&w, f, &b); v9_work = was; if (rc) { rc = wu_left(q); whb_bad_end(&b); break; }
        looked++; sum[f->what].files++; sum[f->what].whole += !b.bad; sum[f->what].dead += b.dead; vu_s(&each, looked > 1 ? ",{" : "{"); wu_q(&each, "path", f->path); wu_n(&each, "size", f->size); wu_i(&each, "mtime", f->mtime); wu_b(&each, "whole", !b.bad); vu_s(&each, "}");
        if (f->what < WHB_IMPORT) {
            WJBuf t = {NULL, 0, 0}; WJDoc d; wj_init(&d); whb_say(q, f, &t); const int64_t x = wj_parse(&d, t.p, t.n), c = x < 0 ? -1 : ov_get(&d, x, "changed"); if (c >= 0 && d.node[c].t == WJ_OBJ) { sum[f->what].rows += (uint64_t)vj_int(&d, c, "rows", 0); sum[f->what].values += (uint64_t)vj_int(&d, c, "values", 0); sum[f->what].changed += (uint64_t)vj_int(&d, c, "files", 0); }
            wj_free(&d); free(t.p);
        }
        Vvr *v = NULL; if (f->what < WHB_IMPORT && vvr_is(f->path)) {
            uint64_t no = 0; WJBuf t = {NULL, 0, 0}; const int gone = vvr_open(f->path, &v, e, sizeof e) || vvr_verify(v, VVR_NONE, &t, &no, e, sizeof e) || no; sum[WHB_VERSIONS].files++; sum[WHB_VERSIONS].whole += !gone;
            if (gone) { vu_s(&bad, some++ ? ",{" : "{"); whb_at(&bad, f); wu_q(&bad, "what", whb_word[f->what]); vu_s(&bad, ",\"parts\":["); WJDoc d; wj_init(&d); const int64_t x = t.n ? wj_parse(&d, t.p, t.n) : -1; uint64_t at = (uint64_t)x + 1; for (uint32_t i = 0; x >= 0 && i < d.node[x].n; i++, at = wj_next(&d, at)) vu_f(&bad, "%s\"version %lld\"", i ? "," : "", (long long)vj_int(&d, (int64_t)at, "version", 0)); if (x < 0 || !d.node[x].n) vu_s(&bad, "\"the list of versions\""); uint64_t nv = 0; if (v) (void)vvl_versions(v->p, &nv); vu_s(&bad, "]"); wu_n(&bad, "all", nv); vu_s(&bad, ",\"copy\":null}"); wj_free(&d); }
            free(t.p); if (v) vvr_close(v);
        }
        if (b.bad) {
            vu_s(&bad, some++ ? ",{" : "{"); whb_at(&bad, f); wu_q(&bad, "what", whb_word[f->what]); vu_s(&bad, ",\"parts\":["); for (uint32_t i = 0; i < b.n; i++) { if (i) vu_s(&bad, ","); vu_q(&bad, b.p[i]); }
            if (!b.n) vu_q(&bad, wap_tail(f->rel));
            vu_s(&bad, "]"); wu_n(&bad, "all", b.all ? b.all : 1); int has = 0;
            for (uint32_t i = 0; i < l.n && !has && b.n && (f->what == WHB_ARCHIVE || f->what == WHB_FS); i++) {      /* a copy that has all of these parts whole */
                const WhbFile *x = &l.p[i]; char g[600]; WuAsk y = whb_of(q, x, g, sizeof g); if (i == k || x->what != f->what || strcmp(wap_tail(x->rel), wap_tail(f->rel)) || !whb_may(&y, RG_SELECT)) continue;
                has = 1; for (uint32_t p = 0; p < b.n && has; p++) has = whb_reads(&y, x, b.p[p]);
                if (has) { char *dir = vu_dup(x->rel, strlen(x->rel)), *cut = strrchr(dir, '/'); if (cut) *cut = 0; else *dir = 0; vu_s(&bad, ",\"copy\":{"); whb_at(&bad, x); wu_q(&bad, "where", *dir ? dir : q->a->folder[x->folder].name); vu_s(&bad, "}"); free(dir); }
            }
            if (!has) vu_s(&bad, ",\"copy\":null");
            vu_s(&bad, "}");
        }
        whb_bad_end(&b); vt_code = 0;
    }
    if (!rc) {
        uint64_t dead = 0; for (int k = 0; k < WHB_KINDS; k++) dead += sum[k].dead;
        vu_f(out, "{\"time\":%lld,\"files\":%u,\"lines\":[", (long long)now, looked); int n = 0;
        for (int k = 0; k < WHB_KINDS; k++) if (sum[k].files) {
            vu_s(out, n++ ? ",{" : "{"); wu_q(out, "what", whb_word[k]); wu_n(out, "files", sum[k].files); wu_n(out, "whole", sum[k].whole); wu_n(out, "dead", sum[k].dead); wu_i(out, "time", now); vu_s(out, ",\"open\":");
            if (sum[k].rows || sum[k].values || sum[k].changed) { vu_s(out, "{"); if (sum[k].changed) wu_n(out, "files", sum[k].changed); else { wu_n(out, "rows", sum[k].rows); wu_n(out, "values", sum[k].values); } vu_s(out, "}"); } else vu_s(out, "null");
            vu_s(out, "}");
        }
        vu_s(out, "],\"damaged\":["); wjb_put(out, bad.p, bad.n); vu_f(out, "],\"dead\":%llu}", VU_U(dead));
        WJBuf t = {NULL, 0, 0}; vu_f(&t, "{\"time\":%lld,\"folders\":[", (long long)now); for (uint32_t k = 0; k < q->a->nfolder; k++) { if (k) vu_s(&t, ","); vu_q(&t, q->a->folder[k].root); }
        vu_s(&t, "],\"found\":"); wjb_put(&t, out->p, out->n); vu_s(&t, ",\"files\":["); wjb_put(&t, each.p, each.n); vu_s(&t, "]}"); rc = whb_write(q, "hub-checked", t.p, t.n); free(t.p);
    }
    free(bad.p); free(each.p); whb_files_free(&l); return rc;
}
static int whb_checked(const WuAsk *q, WJBuf *out) {                  /* the last check of these folders */
    char *s = whb_read(q, "hub-checked"); WJDoc d; wj_init(&d); const int64_t x = s ? wj_parse(&d, (const uint8_t *)s, strlen(s)) : -1, a = x < 0 ? -1 : ov_get(&d, x, "folders"), f = x < 0 ? -1 : ov_get(&d, x, "found"); int is = a >= 0 && f >= 0 && d.node[a].n == q->a->nfolder; uint64_t at = (uint64_t)a + 1;
    for (uint32_t k = 0; is && k < q->a->nfolder; k++, at = wj_next(&d, at)) is = ov_is(&d, (int64_t)at, q->a->folder[k].root);
    if (!is) vu_s(out, "null"); else if (wu_yes(q, "all")) wj_dump(&d, (uint64_t)f, 0, out);
    else { const int64_t b = ov_get(&d, f, "damaged"); vu_f(out, "{\"time\":%lld,\"files\":%lld,\"damaged\":%llu}", (long long)vj_int(&d, f, "time", 0), (long long)vj_int(&d, f, "files", 0), VU_U(b >= 0 ? d.node[b].n : 0)); }
    wj_free(&d); free(s); return VU_OK;
}
static int whb_tidy(WuAsk *q, WJBuf *out) {                           /* bytes that nothing names leave their files. One that somebody uses, or that is signed or sealed, stays as it is */
    WhbFiles l; uint64_t bytes = 0; int rc = whb_all(q, &l); if (rc) return rc;
    for (uint32_t k = 0; k < l.n && !(rc = wu_left(q)); k++) {
        const WhbFile *f = &l.p[k]; char e[800], z[300]; WuAsk w = whb_of(q, f, e, sizeof e); V9Stat st; VslInfo i; int bad = VU_OK; q->last = 0; wu_tell(q, k, l.n); if (f->what >= WHB_IMPORT || vdb_is(f->path) != 1 || !whb_may(&w, RG_ALL)) continue;
        char *sig = vu_join(f->path, ".sig"); const int signed_ = vu_exists(sig) == 1 || vsl_info(f->path, &i, e, sizeof e) || i.sealed; free(sig); vt_code = 0; if (signed_) continue;
        if (f->what == WHB_ARCHIVE) { Vac *a = NULL; VacOpen o; memset(&o, 0, sizeof o); o.flags = VAC_WRITE; o.wait_ms = 500; if (!(bad = vac_open(f->path, &o, &a, e, sizeof e))) { VacInfo n; if (!(bad = vac_info(a, &n, e, sizeof e)) && n.dead) bad = vac_clean(a, NULL, e, sizeof e); vac_close(a, z, sizeof z); } }
        else if (f->what == WHB_FS) { Vfs *v = NULL; VfsReport r; if (!(bad = vfs_open(f->path, &(VfsOpt){.wait_ms = 500}, &v, e, sizeof e))) { bad = vfs_clean(v, &r, e, sizeof e); vfs_close(v, z, sizeof z); } }
        Vdb *d = NULL; WJBuf s = {NULL, 0, 0}; WJDoc j; wj_init(&j); int64_t x;
        if (!bad && !vdb_open(f->path, &(VdbOpt){.wait_ms = 500}, &d, e, sizeof e)) { if (!vdb_state(d, &s, e, sizeof e) && (x = wj_parse(&j, s.p, s.n)) >= 0 && vj_int(&j, x, "dead", 0) > 0) (void)vdb_vacuum(d, NULL, e, sizeof e); (void)vdb_close(d, z, sizeof z); }
        wj_free(&j); free(s.p); if (!v9_stat(f->path, &st) && (uint64_t)st.st_size < f->size) bytes += f->size - (uint64_t)st.st_size;
        vt_code = 0;
    }
    if (!rc) vu_f(out, "{\"bytes\":%llu}", VU_U(bytes));
    whb_files_free(&l); return rc;
}

/* ---- people. Who is in a file is told to whoever has all rights on it */
typedef struct { uint64_t *id; char **name; int *kind, *off; uint32_t n; VfsMember *m; uint32_t nm; } WhbWho;
static int whb_who(void *who, const VfsPrincipal *p) { WhbWho *w = (WhbWho *)who; const size_t n = w->n + 1ull; w->id = (uint64_t *)conv_xrealloc(w->id, n * 8); w->name = (char **)conv_xrealloc(w->name, n * sizeof *w->name); w->kind = (int *)conv_xrealloc(w->kind, n * sizeof(int)); w->off = (int *)conv_xrealloc(w->off, n * sizeof(int)); w->id[w->n] = p->id; w->name[w->n] = vu_dup(p->name, strlen(p->name)); w->kind[w->n] = p->kind; w->off[w->n++] = p->suspended; return 0; }
static int whb_member(void *who, const VfsMember *m) { WhbWho *w = (WhbWho *)who; w->m = (VfsMember *)conv_xrealloc(w->m, (w->nm + 1ull) * sizeof *w->m); w->m[w->nm++] = *m; return 0; }
typedef struct { uint64_t of; uint32_t n; } WhbRules;
static int whb_rule(void *who, const VfsRule *r) { WhbRules *w = (WhbRules *)who; w->n += r->principal == w->of; return 0; }
static const char *whb_right(uint16_t r, int folder) { const int in = (r & (VFS_WRITE | VFS_APPEND)) != 0, see = (r & VFS_READ) != 0 && (!folder || (r & VFS_EXECUTE)); return r == VFS_ALL ? "all" : see && in ? "read and write" : see ? "read" : in ? "write" : "nothing"; }
static void whb_person(const WhbFile *f, const char *who, const char *known, const char *may, uint32_t rules, int off, const WJBuf *parts, VNames *names, WJBuf *out, uint32_t *n) {
    int there = 0; for (uint32_t k = 0; k < names->n; k++) there |= !strcmp(names->c[k], who);
    if (!there) vn_add(names, who);
    if (out->n && out->p[out->n - 1] != '[') vu_s(out, ",");
    vu_s(out, "{"); whb_at(out, f); wu_q(out, "what", whb_word[f->what]); wu_q(out, "who", who); wu_q(out, "known", known); wu_q(out, "may", may); wu_n(out, "rules", rules); if (off) wu_b(out, "stopped", 1);
    vu_s(out, ",\"parts\":["); wjb_put(out, parts->p, parts->n); vu_s(out, "]}"); ++*n;
}
/* the people of one file. stop: this one is stopped (off) or goes on */
static int whb_people(const WuAsk *q, const WhbFile *f, const char *stop, int off, VNames *names, WJBuf *out, uint32_t *n) {
    char z[300]; int closed, rc; if ((f->what != WHB_FS && f->what != WHB_DATABASE) || (whb_what(f->path, f->rel, &closed), closed)) return VU_OK;
    if ((rc = whb_may(q, RG_ALL) ? VU_OK : vu_fail(WU_ERR(q), VU_E_PERM, "only who has all rights on it"))) return stop ? rc : VU_OK;
    if (f->what == WHB_FS) {
        Vfs *v = NULL; uint64_t own, user; int both; if ((rc = wu_vfs_who(q, f->path, stop != NULL, &v, &own, &user, &both))) return rc;
        WhbWho w; memset(&w, 0, sizeof w); WuEntries top = {NULL, 0, 0, "/"}; if (own) { vfs_close(v, z, sizeof z); return stop ? vu_fail(WU_ERR(q), VU_E_PERM, "only the administrator of this file system") : VU_OK; }
        if (!stop && vfs_list(v, "/", NULL, wu_collect, &top, z, sizeof z)) vt_code = 0;      /* as the owner: the administrator need not have a right in a folder */
        if (!(rc = vfs_as(v, VFS_ADMIN, WU_ERR(q))) && !(rc = vfs_principals(v, whb_who, &w, WU_ERR(q)))) rc = vfs_members(v, whb_member, &w, WU_ERR(q));
        if (!rc && stop) { uint32_t k = 0; while (k < w.n && (w.kind[k] != VFS_USER || w.id[k] == VFS_ADMIN || strcmp(w.name[k], stop))) k++; rc = k < w.n ? vfs_principal_suspend(v, w.id[k], off, WU_ERR(q)) : vu_fail(WU_ERR(q), VU_E_NOTFOUND, "there is no user '%s'", stop); }
        for (uint32_t k = 0; k < w.n && !rc && !stop; k++) {
            if (w.kind[k] != VFS_USER || w.id[k] == VFS_ADMIN) continue;
            VfsWhy y; WhbRules r = {w.id[k], 0}; WJBuf parts = {NULL, 0, 0}, known = {NULL, 0, 0}; vu_s(&known, w.name[k]); uint32_t some = 0; char e[300]; const char *may = "nothing";
            for (uint32_t i = 0; i < w.nm; i++) if (w.m[i].member == w.id[k]) for (uint32_t g = 0; g < w.n; g++) if (w.id[g] == w.m[i].of && w.kind[g] != VFS_ALLUSERS) { vu_s(&known, ", "); vu_s(&known, w.name[g]); }
            if (!vfs_why(v, "/", w.id[k], &y, e, sizeof e)) may = whb_right(y.right, 1);
            (void)vfs_rules(v, "/", whb_rule, &r, e, sizeof e);
            for (uint64_t i = 0; i < top.n; i++) if (top.p[i].kind == VFS_FOLDER && top.p[i].name) { (void)vfs_rules(v, top.p[i].path, whb_rule, &r, e, sizeof e); if (some < 12 && !vfs_why(v, top.p[i].path, w.id[k], &y, e, sizeof e)) { vu_s(&parts, some++ ? ",[" : "["); vu_q(&parts, top.p[i].name); vu_s(&parts, ","); vu_q(&parts, whb_right(y.right, 1)); vu_s(&parts, "]"); } }
            wjb_put(&known, "", 1); whb_person(f, w.name[k], (const char *)known.p, may, r.n, w.off[k], &parts, names, out, n); free(parts.p); free(known.p);
        }
        for (uint32_t k = 0; k < w.n; k++) free(w.name[k]);
        free(w.id); free(w.name); free(w.kind); free(w.off); free(w.m); wu_entries_free(&top); const int bad = vfs_close(v, z, sizeof z); if (!rc && bad && stop) rc = vu_fail(WU_ERR(q), bad, "%s", z); vt_code = 0; return rc;
    }
    if (stop) return vu_fail(WU_ERR(q), VU_E_UNSUPPORTED, "a database cannot stop somebody for a while: take the rights away there");
    WuData o; QvCache *c; if ((rc = wu_data_at(q, f->path, 0, &o))) return rc;
    if (!o.plain && !qv_look(o.d, &c, WU_ERR(q)) && c->have) for (uint32_t k = 0; k < c->f.n; k++) {
        const QvObj *u = &c->f.o[k], *role; if (u->kind != QV_USER) continue;
        uint32_t m, some = 0, rules = 0; const char **set = rg_circle(&c->f, u->name, &m); WJBuf known = {NULL, 0, 0}, parts = {NULL, 0, 0}; vu_s(&known, u->name); for (uint32_t i = 0; i < m; i++) if ((role = qv_find(&c->f, QV_ROLE, VR_NONE, set[i])) != NULL) { vu_s(&known, ", "); vu_s(&known, role->name); }
        for (uint32_t i = 0; i < c->f.n; i++) if (c->f.o[i].kind == QV_GRANT && !strcasecmp(c->f.o[i].name, u->name)) for (const char *p = c->f.o[i].text; p && *p; p++) rules += *p == '\n' || !p[1];
        VNames all; memset(&all, 0, sizeof all); char e[300];
        if (!wu_dbs(q, &o, &all)) for (uint32_t i = 0; i < all.n && some < 12; i++) {
            if (vdb_use(o.d, all.c[i], e, sizeof e) || wu_list(q, &o)) break;
            uint64_t at = (uint64_t)o.l + 1; for (uint32_t t = 0; t < o.j.node[o.l].n && some < 12; t++, at = wj_next(&o.j, at)) { char *name = vj_dup(&o.j, ov_get(&o.j, (int64_t)at, "name")); uint32_t a, b; if (name && !rg_number(o.d, all.c[i], name, &a, &b, e, sizeof e)) { vu_s(&parts, some++ ? ",[" : "["); vu_q(&parts, name); vu_s(&parts, ","); vu_q(&parts, whb_words(rg_have(&c->f, u->name, a, b, NULL, 0) & RG_ALL)); vu_s(&parts, "]"); } free(name); }
        }
        const uint32_t may = rg_have(&c->f, u->name, VR_NONE, VR_NONE, NULL, 0); wjb_put(&known, "", 1); whb_person(f, u->name, (const char *)known.p, may & RG_ALL ? whb_words(may & RG_ALL) : may ? "some of it" : "nothing", rules, 0, &parts, names, out, n);
        vnames_free(&all); free(set); free(known.p); free(parts.p);
    }
    wu_data_end(&o); *q->err = 0; vt_code = 0; return VU_OK;
}
static int whb_everybody(const WuAsk *q, WJBuf *out) {
    WhbFiles l; VNames names; memset(&names, 0, sizeof names); WJBuf b = {NULL, 0, 0}; uint32_t n = 0; int rc = whb_all(q, &l); if (rc) return rc;
    for (uint32_t k = 0; k < l.n && !(rc = wu_left(q)); k++) { char e[800]; WuAsk w = whb_of(q, &l.p[k], e, sizeof e); (void)whb_people(&w, &l.p[k], NULL, 0, &names, &b, &n); vt_code = 0; }
    if (!rc) {
        vu_s(out, "{\"people\":["); for (uint32_t k = 0; k < names.n; k++) { if (k) vu_s(out, ","); vu_q(out, names.c[k]); }
        vu_s(out, "],\"files\":["); wjb_put(out, b.p, b.n); vu_s(out, "],\"same\":"); char *s = whb_read(q, "hub-same"); vu_s(out, s ? s : "[]"); vu_s(out, "}"); free(s);
    }
    free(b.p); vnames_free(&names); whb_files_free(&l); return rc;
}
static int whb_same(const WuAsk *q) {                                 /* somebody says that this name is one person everywhere */
    char *who = wu_text(q, "who"), *s = whb_read(q, "hub-same"); if (!who || !*who || strlen(who) > 1000) { free(who); free(s); return vu_fail(WU_ERR(q), VU_E_ARG, "who?"); }
    WJDoc d; wj_init(&d); const int64_t x = s ? wj_parse(&d, (const uint8_t *)s, strlen(s)) : -1; WJBuf w = {NULL, 0, 0}; vu_s(&w, "["); uint64_t at = (uint64_t)x + 1;
    for (uint32_t k = 0; x >= 0 && d.node[x].t == WJ_ARR && k < d.node[x].n && k < 10000; k++, at = wj_next(&d, at)) if (!ov_is(&d, ov_get(&d, (int64_t)at, "who"), who)) { if (w.n > 1) vu_s(&w, ","); wj_dump(&d, at, 0, &w); }
    vu_s(&w, w.n > 1 ? ",{" : "{"); wu_q(&w, "who", who); wu_i(&w, "time", vu_now_ms()); vu_s(&w, "}]"); const int rc = whb_write(q, "hub-same", w.p, w.n); wj_free(&d); free(w.p); free(s); free(who); return rc;
}
static int whb_stop(const WuAsk *q) {
    WhbFile f; char *who = wu_text(q, "who"); VNames no; memset(&no, 0, sizeof no); WJBuf w = {NULL, 0, 0}; uint32_t n = 0; int rc = who && *who ? whb_one(q, &f) : vu_fail(WU_ERR(q), VU_E_ARG, "who?"); if (rc) { free(who); return rc; }
    rc = f.what == WHB_FS || f.what == WHB_DATABASE ? whb_people(q, &f, who, wu_yes(q, "on"), &no, &w, &n) : vu_fail(WU_ERR(q), VU_E_UNSUPPORTED, "this file has no people of its own"); whb_one_end(&f); free(w.p); free(who); vnames_free(&no); return rc;
}

/* ---- where a table comes from: what the file and its versions say */
static int whb_origin(const WuAsk *q, WJBuf *out) {
    WhbFile f; char *table = wu_text(q, "table"), t[200], when[40], e[600]; WuData o; int rc = table ? whb_one(q, &f) : vu_fail(WU_ERR(q), VU_E_ARG, "which table?"); if (rc) { free(table); return rc; }
    if (f.what > WHB_DATASET) rc = vu_fail(WU_ERR(q), VU_E_ARG, "it holds no tables of its own"); else if (!(rc = wu_data_at(q, f.path, 0, &o))) {
        if (!(rc = wu_table(q, &o, table))) { const int64_t at = wu_listed(&o, table); char *name = vu_join("Table ", table); const long long rows = at < 0 ? 0 : (long long)vj_int(&o.j, at, "rows", 0); snprintf(t, sizeof t, "%lld %s", rows, rows == 1 ? "row" : "rows"); vu_s(out, "[{"); wu_q(out, "use", whb_use[f.what]); vu_s(out, ",\"at\":{"); whb_at(out, &f); vu_s(out, "}"); wu_q(out, "name", name); wu_q(out, "file", wap_tail(f.rel)); wu_q(out, "what", t); wu_q(out, "when", "as it is now"); wu_b(out, "proved", 1); vu_s(out, "}"); free(name); }
        wu_data_end(&o);
    }
    Vvr *v = NULL; WJBuf b = {NULL, 0, 0}; WJDoc d; wj_init(&d);
    if (!rc && vvr_is(f.path) && !vvr_open(f.path, &v, e, sizeof e)) {
        const int64_t l = vvr_log(v, NULL, 0, 0, f.what == WHB_DATABASE ? table : NULL, &b, e, sizeof e) ? -1 : wj_parse(&d, b.p, b.n); const uint32_t n = l < 0 || d.node[l].t != WJ_ARR ? 0 : d.node[l].n; uint64_t at = (uint64_t)l + 1;
        for (uint32_t k = 0; k < n; k++, at = wj_next(&d, at)) {      /* the last change of it, and the version it came with; what somebody wrote about these is said, not proved */
            const int first = k == n - 1; if (k && !first) continue;
            const int64_t x = (int64_t)at; const long long no = (long long)vj_int(&d, x, "version", 0); char *note = vj_dup(&d, ov_get(&d, x, "note")), *by = vj_dup(&d, ov_get(&d, x, "author")); whb_when(vj_int(&d, x, "time", 0), when, sizeof when); snprintf(t, sizeof t, "version %lld", no);
            vu_s(out, ",{\"use\":\"versions\",\"at\":{"); whb_at(out, &f); vu_s(out, "}"); wu_q(out, "name", t); wu_q(out, "file", wap_tail(f.rel)); wu_q(out, "what", first ? "the first version that has it" : "its last change that was kept"); wu_q(out, "when", when); wu_b(out, "proved", 1); vu_s(out, "}");
            if (note && *note) { vu_s(out, ",{\"use\":\"versions\",\"at\":{"); whb_at(out, &f); vu_s(out, "}"); wu_q(out, "name", note); wu_q(out, "file", wap_tail(f.rel)); snprintf(t, sizeof t, "the note of version %lld", no); wu_q(out, "what", t); wu_q(out, "when", when); wu_b(out, "proved", 0); if (by && *by) wu_q(out, "by", by); vu_s(out, "}"); }
            free(note); free(by);
        }
        vvr_close(v);
    }
    if (!rc) vu_s(out, "]");
    vt_code = 0; wj_free(&d); free(b.p); whb_one_end(&f); free(table); return rc;
}

/* ---- nobody writes into these files until `let`, or until the page goes */
static int whb_hold(const WuAsk *q, WJBuf *out) {
    const int64_t l = ov_get(&q->d, q->x, "files"); if (l < 0 || q->d.node[l].t != WJ_ARR || !q->d.node[l].n || q->d.node[l].n > 1000) return vu_fail(WU_ERR(q), VU_E_ARG, "which files?");
    WuState *s = q->state; struct WhbHeld h; memset(&h, 0, sizeof h); int rc = VU_OK; h.l = (int *)edit_xcalloc((size_t)q->d.node[l].n * sizeof *h.l); h.path = (char **)edit_xcalloc((size_t)q->d.node[l].n * sizeof *h.path); uint64_t at = (uint64_t)l + 1; if (s->held && s->held->n) rc = vu_fail(WU_ERR(q), VU_E_BUSY, "files are held already");
    for (uint32_t k = 0; k < q->d.node[l].n && !rc; k++, at = wj_next(&q->d, at)) {
        char *rel = vj_dup(&q->d, ov_get(&q->d, (int64_t)at, "path")), *path = NULL; const int64_t folder = vj_int(&q->d, (int64_t)at, "folder", 0); rc = wu_file(q, folder < 0 ? WAP_FAR : (uint64_t)folder, rel, WU_CHANGE, WU_THERE, &path);
        if (!rc && vu_is_vcol(path) != 1) rc = vu_fail(WU_ERR(q), VU_E_ARG, "%s is no file of Vcol", rel);
        if (!rc) { const int bad = lock_writers(path, 3000, &h.l[h.n]); if (!bad) { h.path[h.n++] = path; path = NULL; } else rc = vu_fail(WU_ERR(q), bad == LK_BUSY ? VU_E_BUSY : VU_E_IO, bad == LK_BUSY ? "somebody is changing %s right now" : "%s cannot be held", rel); }
        free(rel); free(path); if (!rc) rc = wu_left(q);
    }
    if (rc) { whb_let(&h); return rc; }
    if (!s->held) s->held = (struct WhbHeld *)edit_xcalloc(sizeof *s->held);
    h.no = ++s->holds; *s->held = h; vu_f(out, "{\"hold\":%llu}", VU_U(h.no)); return VU_OK;
}
static int whb_release(const WuAsk *q) { WuState *s = q->state; if (!s->held || !s->held->n || (int64_t)s->held->no != wu_int(q, "hold", 0)) return vu_fail(WU_ERR(q), VU_E_NOTFOUND, "nothing is held under this number"); whb_let(s->held); return VU_OK; }

/* ---- a file to look at */
static int whb_example(const WuAsk *q, WJBuf *out) {
    static const char said[] = "{\"folder\":899,\"path\":\"example.vcol\"}"; if (!wap_own_dir(1)) return vu_fail(WU_ERR(q), VU_E_IO, "there is no place for an example");
    WuAsk w = wu_twin(q); w.folder = WAP_MINE; w.rel = (char *)(uintptr_t)"example.vcol"; char *path = NULL, e[300]; Vdb *d = NULL; if (!wu_own(&w, RG_SELECT, WU_THERE, &path)) { free(path); vu_s(out, said); return VU_OK; }
    *q->err = 0; vt_code = 0; int rc = wu_own(&w, RG_CREATE, WU_NEW, &path); if (rc) return rc;
    static const char *const shop[] = {"Rome", "Lyon", "Bern", "Oslo"}, *const item[] = {"tea", "coffee", "cocoa", "juice", "water"}; static const double price[] = {2.4, 2.9, 3.2, 2.1, 1.2}; WJBuf s = {NULL, 0, 0};
    vu_s(&s, "CREATE TABLE shops (shop INTEGER PRIMARY KEY, city TEXT, opened DATE); INSERT INTO shops VALUES "); for (int k = 0; k < 4; k++) vu_f(&s, "%s(%d, '%s', '20%02d-%02d-01')", k ? ", " : "", k + 1, shop[k], 8 + 3 * k, 2 * k + 3);
    vu_s(&s, "; CREATE TABLE sales (id INTEGER PRIMARY KEY, day DATE, shop INTEGER, item TEXT, price DOUBLE PRECISION, amount INTEGER); INSERT INTO sales VALUES "); uint32_t r = 1;
    for (int k = 0; k < 480; k++) { r = r * 1103515245u + 12345u; const int m = k / 40 % 12 + 1, i = (int)(r >> 16) % 5; vu_f(&s, "%s(%d, '2026-%02d-%02d', %d, '%s', %.2f, %d)", k ? ", " : "", k + 1, m, k % 28 + 1, (int)(r >> 8) % 4 + 1, item[i], price[i], (int)(r >> 20) % 9 + 1); }
    wjb_put(&s, "", 1); const char *at = (const char *)s.p; if (!(rc = vdb_open(path, &(VdbOpt){.create = 1}, &d, WU_ERR(q)))) { rc = wap_whose(q->a, d, NULL, 0, WU_ERR(q)); while (!rc && at && *at) { VdbResult *x = NULL; rc = vdb_exec(d, at, NULL, 0, &at, &x, WU_ERR(q)); if (x) vdb_result_free(x); while (at && (*at == ' ' || *at == ';')) at++; } }
    static const char page[] = "{\"do\":\"save\",\"revision\":0,\"objects\":["
        "{\"number\":0,\"kind\":\"table\",\"name\":\"sales\",\"text\":{\"key\":[\"id\"],\"columns\":[[\"id\",\"number\"],[\"day\",\"date\"],[\"shop\",\"number\"],[\"item\",\"text\"],[\"price\",\"number\"],[\"amount\",\"number\"]],\"look\":{\"price\":{\"places\":2}}}},{\"number\":0,\"kind\":\"table\",\"name\":\"shops\",\"text\":{\"key\":[\"shop\"],\"columns\":[[\"shop\",\"number\"],[\"city\",\"text\"],[\"opened\",\"date\"]],\"label\":\"=[city]\"}},"
        "{\"number\":0,\"kind\":\"link\",\"name\":\"shop of a sale\",\"text\":{\"from\":[\"sales\",\"shop\"],\"to\":[\"shops\",\"shop\"]}},{\"number\":0,\"kind\":\"summary\",\"name\":\"revenue\",\"text\":{\"title\":\"Revenue\",\"table\":\"sales\",\"formula\":\"=SUM([price]*[amount])\"}},"
        "{\"number\":0,\"kind\":\"page\",\"name\":\"Overview\",\"text\":{\"choices\":[{\"id\":1,\"kind\":\"list\",\"column\":[\"shops\",\"city\"]}],\"rows\":[[{\"id\":2,\"width\":4,\"kind\":\"number\",\"summary\":4},{\"id\":3,\"width\":8,\"kind\":\"chart\",\"table\":\"sales\",\"steps\":[],\"chart\":{\"kind\":\"bar\",\"x\":{\"column\":\"item\"},\"y\":{\"summary\":4}}}]]}},"
        "{\"number\":0,\"kind\":\"dataset\",\"name\":\"dataset\",\"text\":{\"title\":\"An example\",\"first\":5,\"pages\":[5]}}]}";
    s.n = 0; if (!rc) rc = vcol_dataset_at(d, 0, page, &s, WU_ERR(q));
    if (d) { const int z = vdb_close(d, e, sizeof e); if (!rc && z) rc = vu_fail(WU_ERR(q), z, "%s", e); }
    if (rc) { v9_unlink(path); tmp_beside(path); } else vu_s(out, said);
    free(s.p); free(path); return rc;
}
/* ---- a file from a server becomes one here: as a backup that is made there, so it is one state of it (far.c). Of this computer: the same without the way */
static int whb_fetch(const WuAsk *q, WJBuf *out) {
    char *to = NULL; int rc = wu_other(q, RG_CREATE, WU_NEW, &to); V9Stat st; if (rc) return rc;
    if (!wap_ends(to, ".vcol")) rc = vu_fail(WU_ERR(q), VU_E_ARG, "the name has to end with .vcol");
    else if (q->folder < WAP_FAR) { char *path = NULL; if (!(rc = wu_own(q, RG_SELECT, WU_THERE, &path))) rc = vdb_backup(path, to, WU_ERR(q)); free(path); }
    else if (q->a->o->users && !q->manage) rc = vu_fail(WU_ERR(q), VU_E_PERM, "servers are for who may manage the users");
    else {
        WapFile f; WapLane l; WapWork k; WapTell t; memset(&f, 0, sizeof f); memset(&l, 0, sizeof l); memset(&k, 0, sizeof k); memset(&t, 0, sizeof t); pthread_mutex_init(&k.mu, NULL); f.a = q->a; f.server = (uint32_t)(q->folder - WAP_FAR); f.there = q->rel; l.f = &f; k.c = q->c; k.id = q->id; k.phase = "read"; t.l = &l; t.w = &k; t.phase = "read"; t.stop = q->stop; WJBuf no = {NULL, 0, 0}, bad = {NULL, 0, 0};
        rc = wap_far_work(&l, NULL, &t, NULL, "backup", "{}", q->to, q->to_folder, &no, &bad, WU_ERR(q)); free(no.p); free(bad.p); free(k.o.p); pthread_mutex_destroy(&k.mu);
    }
    if (!rc) vu_f(out, "{\"bytes\":%llu}", VU_U(v9_stat(to, &st) ? 0 : st.st_size));
    free(to); return rc;
}
static int wu_places(WuAsk *q, WJBuf *out) {
    WhbFile f; int rc;
    if (wu_is(q, "files")) return whb_list(q, out);
    if (wu_is(q, "what")) { if (!(rc = whb_one(q, &f))) { whb_say(q, &f, out); whb_one_end(&f); } return rc; }
    if (wu_is(q, "also")) { WhbFiles l; if (!(rc = whb_one(q, &f))) { if (!(rc = whb_all(q, &l))) { rc = whb_copies(q, &l, &f, out); whb_files_free(&l); } whb_one_end(&f); } return rc; }
    if (wu_is(q, "kept")) { char *s = whb_read(q, "hub"); vu_s(out, s ? s : "null"); free(s); return VU_OK; }
    return wu_is(q, "keep") ? whb_keep(q) : wu_is(q, "about") ? whb_about(q, out) : wu_is(q, "find") ? whb_find(q, out) : wu_is(q, "check") ? whb_check(q, out) : wu_is(q, "checked") ? whb_checked(q, out) : wu_is(q, "tidy") ? whb_tidy(q, out)
         : wu_is(q, "people") ? whb_everybody(q, out) : wu_is(q, "same") ? whb_same(q) : wu_is(q, "stop") ? whb_stop(q) : wu_is(q, "origin") ? whb_origin(q, out) : wu_is(q, "example") ? whb_example(q, out) : wu_is(q, "hold") ? whb_hold(q, out) : wu_is(q, "let") ? whb_release(q)
         : wu_is(q, "fetch") ? whb_fetch(q, out) : wu_unknown(q);
}
