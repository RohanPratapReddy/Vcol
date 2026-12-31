/* bring.c: part of use.c. "drop": files from the computer of the person, for this page alone (../drop.c); "database" "from": a dump, or a database file of SQLite, becomes a database */
#define WDR_FILE (16ull << 30)
#define WDR_ALL (32ull << 30)
#define WDR_FILES 20000u
#define WDR_FREE (1ull << 30)
#define WDR_PART (1u << 20)
enum { WDR_OPEN = 256 };                                              /* files that are on their way at the same time */
struct WdrFile { char *rel; uint64_t size, got; };
struct WdrOne { char id[33]; uint64_t files, bytes; };
static void wdr_file_end(struct WdrFile *f) { free(f->rel); memset(f, 0, sizeof *f); }
static void wdr_state_free(WuState *s) {
    for (uint32_t k = 0; k < s->ndrop; k++) { char *dir = vu_path(s->drops, s->drop[k].id); wap_sweep(dir, 80); free(dir); }
    for (int k = 0; s->coming && k < WDR_OPEN; k++) wdr_file_end(&s->coming[k]);
    free(s->drop); free(s->coming); free(s->drops);
}
static struct WdrOne *wdr_one(WuState *s, const char *id) { for (uint32_t k = 0; id && k < s->ndrop; k++) if (!strncmp(s->drop[k].id, id, 32) && (!id[32] || id[32] == '/')) return &s->drop[k]; return NULL; }
static struct WdrFile *wdr_file(WuState *s, const char *rel) { for (int k = 0; s->coming && k < WDR_OPEN; k++) if (s->coming[k].rel && !strcmp(s->coming[k].rel, rel)) return &s->coming[k]; return NULL; }
static uint64_t wdr_room(const char *dir) { char *p = vu_path(dir, "lock"); const uint64_t n = cln_space(p); free(p); return n == UINT64_MAX ? n : n > WDR_FREE ? n - WDR_FREE : 0; }
/* the permissions of who asks, and all on what this page has brought. free(); NULL: there are no users */
static char *wdr_text(const WapConn *c, const char *text) {
    WuState *s = c->views ? c->views->state : NULL; WJBuf b = {NULL, 0, 0}; if (!text) return NULL;
    wjb_put(&b, text, strlen(text));
    if (s) {
        pthread_mutex_lock(&s->dmu);
        for (uint32_t k = 0; k < s->ndrop; k++) { vu_s(&b, "; all on \""); for (const char *p = s->drops; *p; p++) { if (*p == '"') wjb_put(&b, p, 1); wjb_put(&b, p, 1); } vu_s(&b, "/"); vu_s(&b, s->drop[k].id); vu_s(&b, "/*\""); }
        pthread_mutex_unlock(&s->dmu);
    }
    wjb_put(&b, "", 1); return (char *)b.p;
}
static int wdr_begin(WuAsk *q, WJBuf *out) {
    WuState *s = q->state; char *name = wu_text(q, "name"), *in = wu_text(q, "in"), *rel = NULL, *path = NULL; const int64_t size = wu_int(q, "size", -1); uint64_t files = 0, all = 0; struct WdrOne *o = NULL; struct WdrFile *f = NULL; int fresh = 0;
    int rc = !name || !*name || size < 0 ? vu_fail(WU_ERR(q), VU_E_ARG, "a file has a name and a size") : wdr_home(q->a, WU_ERR(q)); if (rc) { free(name); free(in); return rc; }
    pthread_mutex_lock(&s->dmu); if (!s->drops) s->drops = vu_dup(q->a->drop, strlen(q->a->drop));
    if (!s->coming) s->coming = (struct WdrFile *)edit_xcalloc(WDR_OPEN * sizeof *s->coming);
    for (uint32_t k = 0; k < s->ndrop; k++) { files += s->drop[k].files; all += s->drop[k].bytes; }
    for (int k = 0; k < WDR_OPEN && !f; k++) if (!s->coming[k].rel) f = &s->coming[k];
    uint64_t due = 0; for (int k = 0; k < WDR_OPEN; k++) due += s->coming[k].size - s->coming[k].got;      /* said, and not here yet */
    const uint64_t room = wdr_room(s->drops);
    if (in && !(o = wdr_one(s, in))) rc = vu_fail(WU_ERR(q), VU_E_NOTFOUND, "these files are not here any more");
    else if ((uint64_t)size > WDR_FILE) rc = vu_fail(WU_ERR(q), VU_E_LIMIT, "%s has %llu MB; one file has at most %llu MB here", name, VU_U((uint64_t)size >> 20), VU_U(WDR_FILE >> 20));
    else if (files >= WDR_FILES) rc = vu_fail(WU_ERR(q), VU_E_LIMIT, "more than %u files", WDR_FILES);
    else if ((uint64_t)size > WDR_ALL - (all < WDR_ALL ? all : WDR_ALL)) rc = vu_fail(WU_ERR(q), VU_E_LIMIT, "all files together have at most %llu MB: close some first", VU_U(WDR_ALL >> 20));
    else if (due > room || (uint64_t)size > room - due) rc = vu_fail(WU_ERR(q), VU_E_FULL, "there is not enough room on the disk for %s", name);
    else if (!f) rc = vu_fail(WU_ERR(q), VU_E_LIMIT, "too many files at once: end some first");
    else if (!wap_viewable(wap_tail(name)) || strstr(name, ".take-")) rc = vu_fail(WU_ERR(q), VU_E_PERM, "%s: a file with this name is not taken", name);
    if (!rc && !o) {
        uint8_t r[16]; s->drop = (struct WdrOne *)edit_xrealloc(s->drop, (s->ndrop + 1ull) * sizeof *s->drop); o = &s->drop[s->ndrop]; memset(o, 0, sizeof *o);
        if (v9_random_bytes(r, 16)) rc = vu_fail(WU_ERR(q), VU_E_IO, "no random bytes");
        else { for (int k = 0; k < 16; k++) snprintf(o->id + 2 * k, 3, "%02x", r[k]); char *dir = vu_path(s->drops, o->id); if (v9_mkdir_own(dir)) rc = vu_fail(WU_ERR(q), VU_E_IO, "there is no place for files from this page: %s", strerror(errno)); else { s->ndrop++; fresh = 1; } free(dir); }
    }
    if (!rc) {
        rel = vu_path(o->id, name); for (char *p = rel; *p; p++) if (*p == '\\') rc = VU_E_ARG;
        if (rc || (rc = vso_path(s->drops, rel, strlen(rel), 1, &path, WU_ERR(q)))) rc = vu_fail(WU_ERR(q), VU_E_ARG, "%s: a file cannot have this name here", name);
    }
    if (!rc) {
        for (char *p = path + strlen(s->drops) + 34; (p = strchr(p, '/')) && !rc; p++) { *p = 0; V9Stat st; if (v9_mkdir_own(path) && (errno != EEXIST || v9_stat(path, &st) || !V9_ISDIR(st.st_mode))) rc = vu_fail(WU_ERR(q), VU_E_EXISTS, "%s: a file has the name of a folder above it", name); *p = '/'; }
        const int fd = rc ? -1 : v9_open(path, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600);
        if (fd >= 0) v9_close_fd(fd); else if (!rc) rc = vu_fail(WU_ERR(q), errno == EEXIST ? VU_E_EXISTS : VU_E_IO, errno == EEXIST ? "%s: it is here already" : "%s: it cannot be written here", name);
    }
    if (!rc) { o->files++; o->bytes += (uint64_t)size; f->rel = vu_dup(rel, strlen(rel)); f->size = (uint64_t)size; f->got = 0; vu_s(out, "{"); wu_q(out, "in", o->id); wu_n(out, "folder", WAP_DROP); wu_q(out, "path", rel); vu_s(out, "}"); }
    else if (fresh) { char *dir = vu_path(s->drops, o->id); wap_sweep(dir, 80); free(dir); s->ndrop--; }
    pthread_mutex_unlock(&s->dmu); free(name); free(in); free(rel); free(path); return rc;
}
static int wdr_part(WuAsk *q, WJBuf *out) {                           /* the same part again does no harm, a gap is none */
    WuState *s = q->state; const int64_t at = wu_int(q, "at", -1); int rc = VU_OK; pthread_mutex_lock(&s->dmu); struct WdrFile *f = wdr_file(s, q->rel);
    if (q->folder != WAP_DROP || !f) rc = vu_fail(WU_ERR(q), VU_E_NOTFOUND, "this file is not on its way");
    else if (at < 0 || !q->has_data || q->ndata > WDR_PART) rc = vu_fail(WU_ERR(q), VU_E_ARG, "a part has a place and at most %u bytes", WDR_PART);
    else if ((uint64_t)at > f->got) rc = vu_fail(WU_ERR(q), VU_E_ARG, "the part at %llu is missing", VU_U(f->got));
    else if (q->ndata > f->size - (uint64_t)at) rc = vu_fail(WU_ERR(q), VU_E_ARG, "it is longer than was said");
    else {
        char *path = NULL; int fd = -1; if (!(rc = vso_path(s->drops, q->rel, strlen(q->rel), 1, &path, WU_ERR(q)))) fd = v9_open(path, (O_WRONLY | O_CLOEXEC) | O_BINARY);
        if (!rc && (fd < 0 || (q->ndata && wall(fd, q->data, q->ndata, (uint64_t)at)))) rc = vu_fail(WU_ERR(q), errno == ENOSPC ? VU_E_FULL : VU_E_IO, "it cannot be written here: %s", strerror(errno));
        if (fd >= 0) v9_close_fd(fd);
        if (!rc && (uint64_t)at + q->ndata > f->got) f->got = (uint64_t)at + q->ndata;
        if (!rc) vu_f(out, "{\"got\":%llu}", VU_U(f->got));
        free(path);
    }
    pthread_mutex_unlock(&s->dmu); return rc;
}
/* what a file is, for the page that has to choose who opens it. from: of a dump, which database made it */
static const char *wdr_is(const char *path, const char *name, const char **from) {
    static const char *const by[] = {NULL, "postgres", "mysql", "sqlite", "mongo", "redis"}; char *n = vu_dup(name, strlen(name)), e[400]; const size_t l = strlen(n); *from = NULL; const char *is = NULL;
    if (vso_ends(n, l, ".gz")) n[l - 3] = 0; else if (vso_ends(n, l, ".zst")) n[l - 4] = 0;
    const char *end = lkn_end(n); int kind = VDB_AUTO;
    if (vu_is_vcol(path) == 1) is = "vcol"; else if (sqd_is(path)) is = "sqlite";
    else if (strlen(n) == l && lkn_in("csv tsv tab json jsonl ndjson xlsx xlsm parquet", end)) is = "table";
    else if (lkn_in("docx docm pptx odt ods odp", end)) is = "file";
    else if (lkn_in("sql dump bson aof", end)) { is = "dump"; if (!cv_sniff(path, &kind, e, sizeof e)) *from = by[kind]; }
    else { const int z = vaf_kind(path); is = z == VAF_ZIP ? "zip" : z == VAF_TAR ? "tar" : "file"; }
    free(n); return is;
}
static int wdr_ended(WuAsk *q, WJBuf *out) {
    WuState *s = q->state; int rc = VU_OK; uint64_t size = 0; char *path = NULL; pthread_mutex_lock(&s->dmu); struct WdrFile *f = wdr_file(s, q->rel);
    if (q->folder != WAP_DROP || !f) rc = vu_fail(WU_ERR(q), VU_E_NOTFOUND, "this file is not on its way");
    else if (f->got != f->size) rc = vu_fail(WU_ERR(q), VU_E_ARG, "%llu bytes of it are missing", VU_U(f->size - f->got));
    else { size = f->size; wdr_file_end(f); }
    pthread_mutex_unlock(&s->dmu); if (rc || (rc = wu_own(q, RG_SELECT, WU_THERE, &path))) return rc;
    const char *from, *is = wdr_is(path, wap_tail(q->rel), &from); WJBuf a = {NULL, 0, 0}, k = {NULL, 0, 0}; char e[600]; vu_s(&a, "{\"do\":\"kind\""); wu_q(&a, "path", path); vu_s(&a, "}");
    vu_s(out, "{"); wu_n(out, "size", size); wu_q(out, "is", is); if (!strcmp(is, "dump")) wu_q(out, "from", from);
    if (!vcol_view((const char *)a.p, a.n, &k, e, sizeof e)) { WJDoc d; wj_init(&d); const int64_t x = wj_parse(&d, k.p, k.n); static const char *const key[] = {"kind", "as", "sure"}; for (int z = 0; x >= 0 && z < 3; z++) { const int64_t v = ov_get(&d, x, key[z]); if (v < 0) continue; vu_f(out, ",\"%s\":", key[z]); (void)wj_dump(&d, (uint64_t)v, 0, out); } wj_free(&d); }
    vu_s(out, "}"); free(a.p); free(k.p); free(path); return VU_OK;
}
/* a copy in a folder of the person, whole: a database with what still waits in its log */
static int wu_whole(const WuAsk *q, const char *path, const char *to, int over) {
    VuStage g; int rc = vu_stage_open(to, &g, WU_ERR(q)); if (rc) return rc;
    if (wu_waits(path)) { (void)v9_unlink(g.tmp); rc = vdb_backup(path, g.tmp, WU_ERR(q)); }
    else {
        FILE *f = v9_fopen(path, "rb"), *o = v9_fopen(g.tmp, "wb"); uint8_t *b = (uint8_t *)edit_xmalloc(1 << 20); uint64_t done = 0; size_t n = 0; V9Stat st; const uint64_t all = v9_stat(path, &st) ? 0 : (uint64_t)st.st_size;
        while (f && o && !rc && (n = fread(b, 1, 1 << 20, f)) > 0) { if (fwrite(b, 1, n, o) != n) rc = vu_fail(WU_ERR(q), VU_E_FULL, "%s cannot be written: is the disk full?", v9_base(to)); done += n; wu_tell((void *)(uintptr_t)q, done, all); if (!rc) rc = wu_left(q); }
        if (!rc && (!f || !o || ferror(f))) rc = vu_fail(WU_ERR(q), VU_E_IO, "%s cannot be written", v9_base(to));
        if (f) fclose(f);
        if (o && fclose(o) && !rc) rc = vu_fail(WU_ERR(q), VU_E_FULL, "%s cannot be written: is the disk full?", v9_base(to));
        free(b);
    }
    if (rc) vu_stage_abort(&g); else rc = vu_stage_commit(&g, over ? VU_REPLACE : VU_CREATE, NULL, WU_ERR(q));
    return rc;
}
static int wu_drop(WuAsk *q, WJBuf *out) {
    WuState *s = q->state; int rc = VU_OK;
    if (wu_is(q, "begin")) return wdr_begin(q, out);
    if (wu_is(q, "part")) return wdr_part(q, out);
    if (wu_is(q, "end")) return wdr_ended(q, out);
    if (wu_is(q, "limits")) {
        if ((rc = wdr_home(q->a, WU_ERR(q)))) return rc;
        vu_s(out, "{"); wu_n(out, "file", WDR_FILE); wu_n(out, "all", WDR_ALL); wu_n(out, "files", WDR_FILES); wu_n(out, "part", WDR_PART); const uint64_t room = wdr_room(q->a->drop); wu_n(out, "free", room > INT64_MAX ? INT64_MAX : room); vu_s(out, "}"); return VU_OK;
    }
    if (wu_is(q, "list")) {
        pthread_mutex_lock(&s->dmu); vu_s(out, "["); for (uint32_t k = 0; k < s->ndrop; k++) { vu_s(out, k ? ",{" : "{"); wu_q(out, "in", s->drop[k].id); wu_n(out, "files", s->drop[k].files); wu_n(out, "bytes", s->drop[k].bytes); vu_s(out, "}"); } vu_s(out, "]"); pthread_mutex_unlock(&s->dmu); return VU_OK;
    }
    if (wu_is(q, "close")) {
        char *in = wu_text(q, "in"), *dir = NULL; pthread_mutex_lock(&s->dmu); struct WdrOne *o = in && strlen(in) == 32 ? wdr_one(s, in) : NULL;
        if (!o) rc = vu_fail(WU_ERR(q), VU_E_NOTFOUND, "these files are not here any more");
        else { dir = vu_path(s->drops, o->id); for (int k = 0; k < WDR_OPEN; k++) if (s->coming[k].rel && !strncmp(s->coming[k].rel, o->id, 32)) wdr_file_end(&s->coming[k]); *o = s->drop[--s->ndrop]; }
        pthread_mutex_unlock(&s->dmu); if (dir) { wap_sweep(dir, 80); free(dir); vu_s(out, "true"); }
        free(in); return rc;
    }
    if (wu_is(q, "keep")) {
        char *path = NULL, *to = NULL; V9Stat st; if (q->folder != WAP_DROP) return vu_fail(WU_ERR(q), VU_E_ARG, "only files that this page has brought");
        pthread_mutex_lock(&s->dmu); if (wdr_file(s, q->rel)) rc = vu_fail(WU_ERR(q), VU_E_BUSY, "it has not come in whole"); pthread_mutex_unlock(&s->dmu);
        if (!rc) rc = wu_own(q, RG_SELECT, WU_THERE, &path);
        if (!rc) rc = wu_target(q, &to);
        if (!rc && wap_of_vcol(wap_tail(q->to)) && vu_is_vcol(path) != 1) rc = vu_fail(WU_ERR(q), VU_E_ARG, "%s: this is a name for files of Vcol", q->to);
        if (!rc && !(rc = wu_whole(q, path, to, wu_yes(q, "replace")))) vu_f(out, "{\"bytes\":%llu}", v9_stat(to, &st) ? 0ull : VU_U(st.st_size));
        free(path); free(to); return rc;
    }
    return wu_unknown(q);
}
/* path: a dump of PostgreSQL, MySQL, SQLite, MongoDB or Redis, or a database file of SQLite; to: a new database. No statement of it is run */
static int wu_base(WuAsk *q, WJBuf *out) {
    static const char *const by[] = {"auto", "postgres", "mysql", "sqlite", "mongo", "redis"}; char *path = NULL, *to = NULL, *kind = wu_text(q, "kind"), *name = wu_text(q, "name"); VdbConvert o; memset(&o, 0, sizeof o); int rc = VU_OK, z = 0;
    if (!wu_is(q, "from")) rc = wu_unknown(q);
    while (!rc && kind && z < 6 && strcmp(by[z], kind)) z++;
    if (z == 6) rc = vu_fail(WU_ERR(q), VU_E_ARG, "kind is auto, postgres, mysql, sqlite, mongo or redis");
    if (!rc) rc = wu_own(q, RG_SELECT, WU_THERE, &path);
    if (!rc) rc = wu_other(q, RG_CREATE, WU_NEW, &to);
    if (!rc && !wap_ends(q->to, ".vcol")) rc = vu_fail(WU_ERR(q), VU_E_ARG, "the name has to end with .vcol");
    if (!rc) { o.kind = z; o.database = name && *name ? name : NULL; rc = vdb_import(path, to, &o, out, WU_ERR(q)); }
    if (!rc) {                                                        /* the page has the report. The folder beside it stays only when there is more in it: statements that were left out */
        char *dir = vu_join(to, ".import"), *rest = vu_path(dir, "other.sql"), *say = vu_path(dir, "report.json"); if (!vu_exists(rest)) { (void)v9_unlink(say); (void)cv_rmdir(dir); } free(dir); free(rest); free(say);
    } else { char *d = path ? vu_dir_of(path) : NULL; if (d) { vso_hide(q->err, d); free(d); } }
    free(path); free(to); free(kind); free(name); return rc;
}
