/* files.c: part of use.c. Questions about one file, whatever it is: its bytes, copies of what lies inside, what is damaged in it */
#define WU_WHOLE (512ull << 20)                                       /* bytes that go to a page in one answer */
static int wu_vfs(const WuAsk *q, const char *path, int change, Vfs **v);      /* disk.c: as who asks */

typedef struct { const WuAsk *q; WJBuf *b; FILE *f; uint64_t n, most; int bad; } WuSink;      /* b or f gets it */
static int wu_sink(void *who, const uint8_t *p, uint64_t n) {
    WuSink *s = (WuSink *)who; if (n > s->most - s->n) { s->bad = 2; return 1; }
    if (s->f) { if (n && fwrite(p, 1, (size_t)n, s->f) != n) { s->bad = 1; return 1; } } else wjb_put(s->b, p, n);
    s->n += n; wu_tell((void *)(uintptr_t)s->q, s->n, 0); return v9_told(s->q->stop);
}
static int wu_sunk(const WuSink *s, int rc, const char *in) {
    return s->bad == 1 ? vu_fail(WU_ERR(s->q), VU_E_IO, "it cannot be written: is the disk full?") : s->bad == 2 ? vu_fail(WU_ERR(s->q), VU_E_LIMIT, "%s has more than %llu MB: take it out as a file", in, VU_U(s->most >> 20)) : rc;
}
/* the bytes of what is called `in` inside the file */
static int wu_inner(const WuAsk *q, const char *path, const char *in, WuSink *s) {
    const int kind = wu_kind(path, NULL); int rc; char e[300];
    if (kind == WU_ARCHIVE) {
        if (wu_yes(q, "untrusted")) {                                 /* a process of its own reads it */
            WJBuf w = {NULL, 0, 0}, o = {NULL, 0, 0}; vu_s(&w, "{\"do\":\"read\",\"untrusted\":true"); wu_q(&w, "path", path); wu_q(&w, "name", in); vu_s(&w, "}");
            if (!(rc = vcol_port_archive((const char *)w.p, w.n, NULL, 0, &o, WU_ERR(q))) && wu_sink(s, o.p, o.n)) rc = wu_sunk(s, wu_left(q), in);
            free(w.p); free(o.p); return rc;
        }
        Vac *a = NULL; if ((rc = vac_open(path, NULL, &a, WU_ERR(q)))) return rc;
        rc = vac_show(a, in, 0, VAC_NONE, wu_sink, s, WU_ERR(q)); vac_close(a, e, sizeof e); return wu_sunk(s, rc, in);
    }
    if (kind == WU_FS) {
        Vfs *v = NULL; char *full = *in == '/' ? vu_dup(in, strlen(in)) : vu_join("/", in); uint8_t *b = (uint8_t *)edit_xmalloc(1 << 20); uint64_t got = 0; VfsEntry st;
        if (!(rc = wu_vfs(q, path, 0, &v)) && !(rc = vfs_stat(v, full, &st, WU_ERR(q)))) {
            const uint64_t size = st.size; const int64_t mtime = st.mtime;
            for (uint64_t at = 0; at < size && !rc; at += got) { if (!(rc = vfs_read(v, full, at, b, 1 << 20, &got, WU_ERR(q))) && wu_sink(s, b, got)) rc = wu_sunk(s, wu_left(q), in); if (!rc && !got) break; }
            if (!rc && !(rc = vfs_stat(v, full, &st, WU_ERR(q))) && (st.size != size || st.mtime != mtime)) rc = vu_fail(WU_ERR(q), VU_E_CONFLICT, "%s was changed while it was read: try again", in);      /* never a mixture of two states */
        }
        if (v) vfs_close(v, e, sizeof e);
        free(b); free(full); return rc;
    }
    char *name = NULL, *mount = NULL; WJBuf b = {NULL, 0, 0};
    if (kind == WU_PACKAGE) { if (!(rc = vcol_package_mount(path, &mount, NULL, WU_ERR(q)))) name = vu_path(mount, in); }
    else rc = vcol_open_in(path, in, wu_yes(q, "untrusted") ? VCOL_IN_UNTRUSTED : 0, &name, WU_ERR(q));
    if (!rc && !(rc = wu_load(q, name, s->most, &b)) && wu_sink(s, b.p, b.n)) rc = wu_sunk(s, wu_left(q), in);
    if (mount) { vcol_package_unmount(mount); free(mount); } else if (name) vcol_close_in(name);
    if (rc) vfi_clean(q->err);
    free(name); free(b.p); return rc;
}
static int wu_inside(const WuAsk *q, const char *path, const char *inside, WuSink *s) {      /* the same with a version in front */
    uint64_t version; const char *in; WuOld o; int rc = wu_split(q, inside, &version, &in); if (rc) return rc;
    if (!*in) {                                                       /* "@7:": the file itself, as it was then */
        Vvr *v = NULL; char *store = NULL, *at = NULL; if ((rc = vvr_open(path, &v, WU_ERR(q)))) return rc;
        if (v->kind == VVR_FILE) { if (!(rc = vvf_inside(v, version, &store, &at, WU_ERR(q)))) rc = wu_inner(q, store, at, s); }
        else if (!(rc = wu_old(q, path, version, &o))) {
            FILE *f = v9_fopen(o.path, "rb"); uint8_t *b = (uint8_t *)edit_xmalloc(1 << 20); size_t n; if (!f) rc = vu_fail(WU_ERR(q), VU_E_IO, "it cannot be read");
            while (!rc && (n = fread(b, 1, 1 << 20, f)) > 0) if (wu_sink(s, b, n)) rc = wu_sunk(s, wu_left(q), q->rel);
            if (f) { if (ferror(f) && !rc) rc = vu_fail(WU_ERR(q), VU_E_IO, "it cannot be read"); fclose(f); }
            free(b); wu_old_end(&o);
        }
        vvr_close(v); free(store); free(at); return rc;
    }
    if ((rc = wu_old(q, path, version, &o))) return rc;
    rc = wu_inner(q, o.path, in, s); wu_old_end(&o); return rc;
}
static int wu_same_bytes(const WuAsk *q, const char *a, const char *b, int *same) {
    V9Stat x, y; *same = 0; if (v9_stat(a, &x) || v9_stat(b, &y)) return vu_fail(WU_ERR(q), VU_E_IO, "one of the two cannot be read");
    if (x.st_size != y.st_size) return VU_OK;
    FILE *f = v9_fopen(a, "rb"), *g = v9_fopen(b, "rb"); int rc = f && g ? VU_OK : vu_fail(WU_ERR(q), VU_E_IO, "one of the two cannot be read"); uint8_t p[1 << 16], r[1 << 16]; *same = !rc;
    while (!rc && *same) { const size_t n = fread(p, 1, sizeof p, f), m = fread(r, 1, sizeof r, g); if (n != m || memcmp(p, r, n)) *same = 0; if (ferror(f) || ferror(g)) rc = vu_fail(WU_ERR(q), VU_E_IO, "one of the two cannot be read"); if (!n || (rc = rc ? rc : wu_left(q))) break; }
    if (f) fclose(f);
    if (g) fclose(g);
    return rc;
}
/* a file that lies inside, against one on the disk: true or false, and of two Vcol files with tables how many rows and values differ */
static int wu_same(WuAsk *q, const char *path, WJBuf *out) {
    char *other = NULL, *in = wu_text(q, "inside"), *dir = NULL, *tmp = NULL; int same = 0, rc = in ? wu_other(q, RG_SELECT, WU_THERE, &other) : vu_fail(WU_ERR(q), VU_E_ARG, "what in it?");
    if (!rc && !(dir = wap_aside(path, WU_ERR(q)))) rc = VU_E_IO;
    if (!rc) {
        tmp = vu_path(dir, "one"); WuSink s = {q, NULL, v9_fopen(tmp, "wb"), 0, UINT64_MAX, 0}; if (!s.f) rc = vu_fail(WU_ERR(q), VU_E_IO, "there is no place for it"); else { rc = wu_inside(q, path, in, &s); if (fclose(s.f) && !rc) rc = vu_fail(WU_ERR(q), VU_E_IO, "there is no place for it"); }
    }
    if (!rc) rc = wu_same_bytes(q, tmp, other, &same);
    if (!rc && !same && vu_is_vcol(tmp) == 1 && vu_is_vcol(other) == 1) {      /* the same tables can stand in other bytes */
        const char *a = tmp, *b = other; VvdChain x, y; VvdState to; char e[400]; int is;
        if (!vvd_chain_open(&a, 1, NULL, &x, e, sizeof e)) {
            if (!vvd_chain_open(&b, 1, NULL, &y, e, sizeof e)) {
                if ((is = vvd_make(&x, &y, NULL, NULL, NULL, 0, &to, e, sizeof e)) >= 0) {
                    WJBuf t = {NULL, 0, 0}; WJDoc d; uint64_t rows = 0, cells = 0; vvr_state_json(&to, vvd_top(&x), &t); vvd_state_free(&to); wj_init(&d); const int64_t l = wj_parse(&d, t.p, t.n);
                    if (l >= 0 && d.node[l].t == WJ_ARR) { uint64_t at = (uint64_t)l + 1; for (uint64_t k = 0; k < d.node[l].n; k++, at = wj_next(&d, at)) { rows += (uint64_t)vj_int(&d, (int64_t)at, "rows_in", 0) + (uint64_t)vj_int(&d, (int64_t)at, "rows_out", 0); cells += (uint64_t)vj_int(&d, (int64_t)at, "cells", 0); } }
                    vu_f(out, "{\"same\":%s,\"rows\":%llu,\"values\":%llu}", is == VVD_NOTHING ? "true" : "false", VU_U(rows), VU_U(cells)); same = -1; wj_free(&d); free(t.p);
                }
                vvd_chain_free(&y);
            }
            vvd_chain_free(&x);
        }
        if (same == 0) vu_s(out, "{\"same\":false}");
    } else if (!rc && vu_is_vcol(other) == 1) vu_f(out, "{\"same\":%s}", same ? "true" : "false");
    else if (!rc) vu_s(out, same ? "true" : "false");
    if (dir) { wap_sweep(dir, 1); free(dir); }
    free(tmp); free(other); free(in); return rc;
}
/* files that are damaged here and whole in a copy of this file come back from there. A copy counts when it reads whole: every read compares its check */
static int wu_mend(WuAsk *q, const char *path, WJBuf *out) {
    char *other = NULL; const int64_t l = ov_get(&q->d, q->x, "names"); const int kind = wu_kind(path, NULL); uint64_t taken = 0; WJBuf miss = {NULL, 0, 0}; vu_s(&miss, "["); int rc = VU_OK;
    if (l < 0 || q->d.node[l].t != WJ_ARR) rc = vu_fail(WU_ERR(q), VU_E_ARG, "which files?"); else rc = wu_other(q, RG_SELECT, WU_THERE, &other);
    if (!rc && (kind != wu_kind(other, NULL) || (kind != WU_ARCHIVE && kind != WU_FS))) rc = vu_fail(WU_ERR(q), VU_E_UNSUPPORTED, "only files of an archive or a file system are mended from a copy of it");
    Vac *a = NULL; Vfs *v = NULL; char e[600];
    if (!rc && kind == WU_ARCHIVE) { VacOpen o; memset(&o, 0, sizeof o); o.flags = VAC_WRITE; rc = vac_open(path, &o, &a, WU_ERR(q)); } else if (!rc) rc = wu_vfs(q, path, 1, &v);
    uint64_t at = (uint64_t)l + 1;
    for (uint64_t k = 0; !rc && k < q->d.node[l].n && !(rc = wu_left(q)); k++, at = wj_next(&q->d, at)) {
        char *name = vj_dup(&q->d, (int64_t)at); WJBuf b = {NULL, 0, 0}; WuSink s = {q, &b, NULL, 0, WU_WHOLE, 0}; WuAsk in = wu_twin(q); int bad; in.err = e; in.errlen = sizeof e; s.q = &in; if (!name) continue;
        if (!(bad = wu_inner(&in, other, name, &s))) {
            if (a) {
                VacPut p; VacEntry st; Vac *from = NULL; memset(&p, 0, sizeof p); p.path = name; p.data = b.p ? b.p : (const uint8_t *)""; p.n = b.n; p.kind = VAC_FILE;
                if (!vac_open(other, NULL, &from, e, sizeof e)) { if (!vac_stat(from, name, &st, e, sizeof e)) { p.mode = st.mode; p.mtime = st.mtime; } vac_close(from, e, sizeof e); }
                bad = vac_put(a, &p, 1, NULL, NULL, e, sizeof e);
            } else { char *full = *name == '/' ? vu_dup(name, strlen(name)) : vu_join("/", name); bad = vfs_put(v, full, b.p ? b.p : (const uint8_t *)"", b.n, e, sizeof e); free(full); }
        }
        if (bad) { if (miss.n > 1) vu_s(&miss, ","); vu_q(&miss, name); } else taken++;
        free(name); free(b.p); wu_tell(q, k + 1, q->d.node[l].n);
    }
    if (a) { const int z = vac_close(a, rc ? e : q->err, rc ? sizeof e : q->errlen); if (!rc) rc = z; }
    if (v) { const int z = vfs_close(v, rc ? e : q->err, rc ? sizeof e : q->errlen); if (!rc) rc = z; }
    if (!rc) { vu_f(out, "{\"taken\":%llu,\"missing\":", VU_U(taken)); wjb_put(out, miss.p, miss.n); vu_s(out, "]}"); }
    free(miss.p); free(other); return rc;
}
/* files below a folder of the disk. Links are not followed, hidden names not told */
typedef struct { const WuAsk *q; WJBuf *out; uint64_t n, most; } WuBelow;
static void wu_below(WuBelow *b, const char *dir, const char *rel, int deep) {
    char **name = NULL; const int64_t n = sys_names(dir, &name);
    for (int64_t k = 0; k < n; k++) {
        char *p = vu_path(dir, name[k]), *r = *rel ? vu_path(rel, name[k]) : vu_dup(name[k], strlen(name[k])); V9Stat st;
        if (b->n < b->most && !v9_told(b->q->stop) && vso_part_ok(name[k], strlen(name[k])) && vk()->utf8((const uint8_t *)name[k], strlen(name[k])) && !strstr(name[k], ".take-") && !sys_is_link(p) && !v9_stat(p, &st)) {
            const int dir_too = V9_ISDIR(st.st_mode); if (b->q->text && !rg_text_on(b->q->text, p, dir_too, NULL)) {}
            else if (dir_too) { if (deep) wu_below(b, p, r, deep - 1); }
            else if (V9_ISREG(st.st_mode)) { vu_s(b->out, b->n++ ? ",{" : "{"); wu_q(b->out, "path", r); wu_n(b->out, "size", (uint64_t)st.st_size); wu_i(b->out, "mtime", (int64_t)st.st_mtime * 1000); vu_s(b->out, "}"); }
        }
        free(p); free(r); free(name[k]);
    }
    free(name);
}
/* did it come from somewhere else? Windows writes that beside a file, others into an attribute of it */
static int wu_foreign(const char *path) {
#ifdef _WIN32
    char *z = vu_join(path, ":Zone.Identifier"); FILE *f = v9_fopen(z, "rb"); char b[300]; size_t n = 0; if (f) { n = fread(b, 1, sizeof b - 1, f); fclose(f); } b[n] = 0; free(z); const char *p = strstr(b, "ZoneId="); return p && atoi(p + 7) >= 3;
#elif defined(__APPLE__)
    return getxattr(path, "com.apple.quarantine", NULL, 0, 0, 0) >= 0;
#elif defined(__linux__)
    return getxattr(path, "user.xdg.origin.url", NULL, 0) > 0;
#else
    (void)path; return 0;
#endif
}
static int wu_whole(const WuAsk *q, const char *path, const char *to, int over);      /* bring.c */
static int wu_waits(const char *path) {                               /* a database with changes that are only in its log */
    if (vdb_is(path) != 1) return 0;
    char *w = vu_join(path, ".wal"), *n = vu_join(path, ".wal.new"); const int is = vu_exists(w) || vu_exists(n); free(w); free(n); return is;
}
static int wu_bytes(const WuAsk *q, const char *path, WJBuf *out) {   /* of a database: with what still waits in its log */
    if (!wu_waits(path)) return wu_load(q, path, WU_WHOLE, out);
    char *dir = wap_aside(path, WU_ERR(q)), *t = dir ? vu_path(dir, "all.vcol") : NULL; int rc = dir ? wu_whole(q, path, t, 0) : VU_E_IO; if (!rc) rc = wu_load(q, t, WU_WHOLE, out);
    if (dir) { wap_sweep(dir, 2); free(dir); }
    free(t); return rc;
}
static int wu_files(WuAsk *q, WJBuf *out) {
    char *path = NULL, *other = NULL, *in = wu_text(q, "inside"); int rc; V9Stat st;
    if (wu_is(q, "write")) {                                          /* a small text that a page made: a list, a file of a repository */
        if (wu_yes(q, "folders")) {
            char *up = vu_dup(q->rel, strlen(q->rel)), *cut = strrchr(up, '/'); if (cut) *cut = 0; else *up = 0;
            rc = wap_root_of(q->a, q->folder, q->rel) ? VU_OK : vu_fail(WU_ERR(q), VU_E_ARG, "which file?");
            for (char *p = up; !rc && *p;) {                          /* one after the other, each looked at before it is made */
                char *next = strchr(p, '/'), *dir = NULL; if (next) *next = 0;
                if (!(rc = wu_file(q, q->folder, up, RG_CREATE, WU_DIR_WAY, &dir)) && v9_mkdir(dir) && errno != EEXIST) rc = vu_fail(WU_ERR(q), VU_E_IO, "%s cannot be made", up);
                free(dir); if (!next) break;
                *next = '/'; p = next + 1;
            }
            free(up); if (rc) { free(in); return rc; }
        }
        rc = wu_own(q, RG_CREATE, wu_yes(q, "replace") ? WU_OVER : WU_NEW, &path);
        if (!rc && wap_of_vcol(wap_tail(q->rel))) rc = vu_fail(WU_ERR(q), VU_E_ARG, "%s: this is a name for files of Vcol", q->rel);
        if (!rc && !q->has_data) rc = vu_fail(WU_ERR(q), VU_E_ARG, "the bytes are missing");
        if (!rc && !(rc = wu_store(q, path, q->data, q->ndata))) vu_f(out, "{\"bytes\":%llu}", VU_U(q->ndata));
    } else if (wu_is(q, "below")) {
        const int64_t most = wu_int(q, "most", 200000); WuBelow b = {q, out, 0, most > 0 && most < 1000000 ? (uint64_t)most : 1000000};
        if (!(rc = wu_own(q, RG_SELECT, WU_DIR_SOME, &path))) { vu_s(out, "["); wu_below(&b, path, "", 64); vu_s(out, "]"); rc = wu_left(q); }
    } else if ((rc = in && *in == '@' && !wu_is(q, "mend") ? wu_kept(q, RG_SELECT, &path) : wu_own(q, wu_is(q, "mend") ? WU_CHANGE : RG_SELECT, WU_THERE, &path))) {}
    else if (wu_is(q, "facts") && in && *in == '@') {
        uint64_t version; const char *rest; Vvr *v = NULL; if (!(rc = wu_split(q, in, &version, &rest)) && *rest) rc = vu_fail(WU_ERR(q), VU_E_ARG, "only of the file as a whole");
        if (!rc && !(rc = vvr_open(path, &v, WU_ERR(q))) && !(rc = vvr_ver_ok(v, version, WU_ERR(q)))) {
            const VvlVersion *x = vvr_ver(v, version); const PlkFile *f = &vvl_files(v->p, NULL)[x->file]; const int file = v->kind == VVR_FILE; vu_f(out, "{\"size\":%llu,\"mtime\":%lld,\"what\":\"%s\"}", VU_U(file ? f->size : x->bytes), (long long)(file ? (int64_t)f->gen / 1000000 : x->time), wu_word(wu_kind(path, NULL)));
        }
        vvr_close(v);
    }
    else if (wu_is(q, "facts")) { if (v9_stat(path, &st)) rc = vu_fail(WU_ERR(q), VU_E_IO, "it cannot be read"); else vu_f(out, "{\"size\":%llu,\"mtime\":%lld,\"what\":\"%s\"}", VU_U(st.st_size), (long long)st.st_mtime * 1000, wu_word(wu_kind(path, NULL))); }
    else if (wu_is(q, "from")) vu_f(out, "{\"foreign\":%s}", wu_foreign(path) ? "true" : "false");
    else if (wu_is(q, "read")) { q->bytes = 1; WuSink s = {q, out, NULL, 0, WU_WHOLE, 0}; rc = in ? wu_inside(q, path, in, &s) : wu_bytes(q, path, out); }
    else if (wu_is(q, "same")) rc = wu_same(q, path, out);
    else if (wu_is(q, "mend")) rc = wu_mend(q, path, out);
    else if (wu_is(q, "out")) {
        VuStage g; if (!in) rc = vu_fail(WU_ERR(q), VU_E_ARG, "what in it?");
        if (!rc && !(rc = wu_target(q, &other)) && !(rc = vu_stage_open(other, &g, WU_ERR(q)))) {
            WuSink s = {q, NULL, v9_fopen(g.tmp, "wb"), 0, UINT64_MAX, 0}; if (!s.f) rc = vu_fail(WU_ERR(q), VU_E_IO, "%s cannot be written", q->to); else { rc = wu_inside(q, path, in, &s); if (fclose(s.f) && !rc) rc = vu_fail(WU_ERR(q), VU_E_IO, "%s cannot be written", q->to); }
            if (rc) vu_stage_abort(&g); else rc = vu_stage_commit(&g, wu_yes(q, "replace") ? VU_REPLACE : VU_CREATE, NULL, WU_ERR(q));
            if (!rc) vu_f(out, "{\"bytes\":%llu}", VU_U(s.n));
        }
    } else rc = wu_unknown(q);
    free(path); free(other); free(in); return rc;
}
