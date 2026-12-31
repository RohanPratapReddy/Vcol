/* jobs.c: the questions of git.h, one function each, and vcol_git. Part of git.c, which has all that they stand on.
 *
 * What changes the state is a step that is done again from the newest state when somebody else was faster (gt_steady): nothing is written to `o` before the state is stored. */

#define GT_TALK (1u << 20)                                            /* bytes of what somebody says */

typedef int (*GtStep)(Gt *g, void *with);
static int gt_steady(Gt *g, GtStep step, void *with) {
    for (int turn = 0; ; turn++) { const int rc = step(g, with); if (rc != VU_E_CONFLICT || turn == 7) return rc; GT_TRY(gt_open(g)); }
}
static const char *gt_must(Gt *g, const char *key) { const char *s = lp_text(g->q, key); if (!g->q->rc && (!s || !*s)) lp_bad(g->q, key, "given"); return g->q->rc ? NULL : s; }
static int gt_path_of(Gt *g, const char *key, int must, const char **path) {      /* a file or folder of a commit; NULL: not said */
    const char *s = lp_text(g->q, key); *path = NULL; if (g->q->rc) return g->q->rc;
    if (!s || !*s) return must ? lp_bad(g->q, key, "given") : VU_OK;
    if (!gt_path_ok(s)) return lp_bad(g->q, key, "a path inside the folder, without / at its begin or end");
    *path = s; return VU_OK;
}
static int gt_own_path(Gt *g, const char *s) { const size_t n = strlen(g->store); return !strncmp(s, g->store, n) && (!s[n] || s[n] == '/'); }
static int gt_answer(WJBuf *o, const char *commit, int nothing) { vu_f(o, "{\"commit\":\"%s\"%s}", commit, nothing ? ",\"nothing\":true" : ""); return VU_OK; }

/* ================================================================ looking */

/* id, parents, name, mail, seconds, title, text: each with a zero byte behind it */
#define GT_FORMAT "--format=tformat:%H%x00%P%x00%an%x00%ae%x00%at%x00%s%x00%B"
static int gt_log_out(Gt *g, const WJBuf *b, int list, WJBuf *o) {
    GT_E; uint64_t at = 0; const char *f[7]; uint32_t n = 0;
    while (at < b->n) {
        for (int k = 0; k < 7; k++) if (!gt_next(b, &at, &f[k])) return vu_fail(err, errlen, VU_E_DATA, "Git said something else than was expected");
        vu_f(o, "%s{\"id\":\"%.40s\",\"parents\":[", n++ && list ? "," : "", f[0]); for (const char *p = f[1]; *p;) { const size_t l = strcspn(p, " "); vu_f(o, "%s\"%.*s\"", p == f[1] ? "" : ",", (int)(l > 40 ? 40 : l), p); p += l + (p[l] == ' '); }
        vu_s(o, "]"); gt_key(o, "name", f[2]); gt_key(o, "mail", f[3]); vu_f(o, ",\"ms\":%lld", strtoll(f[4], NULL, 10) * 1000); gt_key(o, "title", f[5]); size_t l = strlen(f[6]); while (l && f[6][l - 1] == '\n') l--;
        gt_key(o, "text", gt_keep(g, f[6], l)); if (list) vu_s(o, "}");
    }
    return VU_OK;
}
static int gtj_log(Gt *g, WJBuf *o) {
    LpOpt *q = g->q; char id[41]; const char *path, *author = lp_text(q, "author"), *find = lp_text(q, "find"); const int64_t skip = lp_in(q, q->x, "skip", 0, 0, INT32_MAX), most = lp_in(q, q->x, "most", 100, 1, 10000); XtnArgs a; WJBuf b = {NULL, 0, 0};
    GT_TRY(gt_at(g, "at", id)); GT_TRY(gt_path_of(g, "path", 0, &path)); if (q->rc) return q->rc;
    gt_begin(g, &a); xtn_args(&a, (const char *const[]){"log", "-z", "--no-color", "--no-decorate", "--no-show-signature", GT_FORMAT, "--fixed-strings", "--regexp-ignore-case", NULL}); xtn_num(&a, "--skip=", skip, ""); xtn_num(&a, "--max-count=", most, "");
    if (author && *author) xtn_mine(&a, vu_join("--author=", author));
    if (find && *find) xtn_mine(&a, vu_join("--grep=", find));
    xtn_arg(&a, id); xtn_arg(&a, "--"); if (path) xtn_arg(&a, path);
    int rc = gt_end(g, &a, NULL, xtn_into, &b, 0, NULL, NULL); if (!rc) { vu_s(o, "["); rc = gt_log_out(g, &b, 1, o); vu_s(o, "]"); }
    free(b.p); return rc;
}
static int gt_parent(Gt *g, const char *id, char parent[41]) {        /* "": it is a first one */
    GT_E; const char *l = NULL; GT_TRY(gt_line(g, NULL, &l, GT_ARGS("rev-list", "--parents", "--max-count=1", id))); if (strlen(l) < 40) return vu_fail(err, errlen, VU_E_DATA, "Git said something else than was expected");
    *parent = 0; if (strlen(l) >= 81) { memcpy(parent, l + 41, 40); parent[40] = 0; } return VU_OK;
}
static int gtj_show(Gt *g, WJBuf *o) {
    char id[41], parent[41]; WJBuf b = {NULL, 0, 0}; GtChanges l; if (!gt_must(g, "commit")) return g->q->rc;
    GT_TRY(gt_at(g, "commit", id)); GT_TRY(gt_parent(g, id, parent)); GT_TRY(gt_changes(g, parent, id, 1, NULL, &l));
    int rc = gt_run(g, NULL, &b, 0, NULL, GT_ARGS("log", "-z", "--no-color", "--no-decorate", "--no-show-signature", GT_FORMAT, "--max-count=1", id)); if (!rc) rc = gt_log_out(g, &b, 0, o);
    if (!rc) { vu_s(o, ","); gt_changes_json(&l, o); vu_s(o, "}"); }
    free(b.p); free(l.p); return rc;
}
typedef struct { WJBuf b; uint64_t most; int more; } GtCap;           /* the first bytes of something long */
static int gt_capped(void *ctx, const uint8_t *p, size_t n) { GtCap *c = (GtCap *)ctx; const uint64_t room = c->most - c->b.n; wjb_put(&c->b, p, n < room ? n : room); c->more = n > room; return c->more; }
static int gtj_diff(Gt *g, WJBuf *o) {
    LpOpt *q = g->q; char from[41], to[41], ta[41], tb[41]; const char *path, *f = lp_text(q, "from"); GtChanges l; GtCap c; XtnArgs a; memset(&c, 0, sizeof c); c.most = (uint64_t)lp_in(q, q->x, "most", 4 << 20, 1, 64 << 20);
    if (q->rc) return q->rc;
    GT_TRY(gt_at(g, "to", to)); GT_TRY(gt_path_of(g, "path", 0, &path)); if (f) GT_TRY(gt_at(g, "from", from)); else GT_TRY(gt_parent(g, to, from));
    GT_TRY(gt_tree(g, from, ta)); GT_TRY(gt_tree(g, to, tb)); GT_TRY(gt_changes(g, from, to, 1, path, &l));
    gt_begin(g, &a); xtn_args(&a, (const char *const[]){"diff-tree", "-r", "-p", "-M", "--no-color", "--no-ext-diff", "--no-textconv", "--full-index", ta, tb, "--", NULL}); if (path) xtn_arg(&a, path);
    int enough = 0; const int rc = gt_end(g, &a, NULL, gt_capped, &c, 0, NULL, &enough);
    if (!rc) { vu_s(o, "{"); gt_changes_json(&l, o); vu_s(o, ",\"patch\":"); gt_quote(o, c.b.p ? c.b.p : (const uint8_t *)"", c.b.n); vu_f(o, ",\"more\":%s}", c.more ? "true" : "false"); }
    free(c.b.p); free(l.p); return rc;
}
static int gt_treeish(Gt *g, const char *id, const char *path, const char **out) { char *s = vu_join(id, path ? ":" : ""), *t = vu_join(s, path ? path : ""); *out = gt_keep(g, t, strlen(t)); free(s); free(t); return VU_OK; }
static int gtj_files(Gt *g, WJBuf *o) {
    GT_E; char id[41]; const char *path, *what, *s; WJBuf b = {NULL, 0, 0}; int code = 0; uint32_t n = 0; uint64_t at = 0; GT_TRY(gt_at(g, "at", id)); GT_TRY(gt_path_of(g, "path", 0, &path)); GT_TRY(gt_treeish(g, id, path, &what));
    int rc = gt_run(g, NULL, &b, 128, &code, GT_ARGS("ls-tree", "-z", "-l", "--full-tree", what)); if (!rc && code) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no folder %s in it", path ? path : "");
    if (!rc) {
        vu_s(o, "["); while (gt_next(&b, &at, &s)) {
            uint32_t mode; char kind[12], to[41], size[24]; int end = 0; if (sscanf(s, "%o %11s %40[0-9a-f] %23s%n", &mode, kind, to, size, &end) != 4 || s[end] != '\t') { rc = vu_fail(err, errlen, VU_E_DATA, "Git said something else than was expected"); break; }
            vu_s(o, n++ ? ",{\"name\":" : "{\"name\":"); gt_quote(o, (const uint8_t *)s + end + 1, strlen(s + end + 1));
            vu_f(o, ",\"kind\":\"%s\",\"size\":%s,\"id\":\"%s\"}", mode == 040000 ? "folder" : mode == 0120000 ? "link" : mode == 0160000 ? "module" : mode == 0100755 ? "run" : "file", *size >= '0' && *size <= '9' ? size : "null", to);
        }
        vu_s(o, "]");
    }
    free(b.p); return rc;
}
static int gt_blob_out(Gt *g, const char *what, const char *name, WJBuf *o) {
    GT_E; LpOpt *q = g->q; const int64_t most = lp_in(q, q->x, "most", 16 << 20, 1, 64 << 20); const char *l = NULL; char t[70]; WJBuf b = {NULL, 0, 0}; int code = 0; if (q->rc) return q->rc;
    int rc = gt_run(g, NULL, &b, 128, &code, GT_ARGS("rev-parse", "--verify", "--quiet", "--end-of-options", what)); if (!rc && (code || b.n < 40)) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s: it is not there", name);
    if (rc) { free(b.p); return rc; }
    snprintf(t, sizeof t, "%.40s", (const char *)b.p); b.n = 0; char id[41]; gt_id(id, t);
    if (!(rc = gt_line(g, NULL, &l, GT_ARGS("cat-file", "-t", id))) && strcmp(l, "blob")) rc = vu_fail(err, errlen, VU_E_ARG, "%s: this is no file", name);
    if (!rc && !(rc = gt_line(g, NULL, &l, GT_ARGS("cat-file", "-s", id))) && strtoll(l, NULL, 10) > most) rc = vu_fail(err, errlen, VU_E_LIMIT, "%s has %.20s bytes, more than 'most'", name, l);
    if (!rc && !(rc = gt_run(g, NULL, &b, 0, NULL, GT_ARGS("cat-file", "blob", id)))) {
        const uint8_t *p = b.p ? b.p : (const uint8_t *)""; vu_f(o, "{\"id\":\"%s\",\"size\":%llu,", id, VU_U(b.n));
        if (!memchr(p, 0, (size_t)b.n) && wj_utf8(p, b.n)) { vu_s(o, "\"text\":"); wj_quote(p, b.n, 0, o); } else { vu_s(o, "\"base64\":"); b64(p, b.n, o); }
        vu_s(o, "}");
    }
    free(b.p); return rc;
}
static int gtj_read(Gt *g, WJBuf *o) { char id[41]; const char *path, *what; GT_TRY(gt_at(g, "at", id)); GT_TRY(gt_path_of(g, "path", 1, &path)); GT_TRY(gt_treeish(g, id, path, &what)); return gt_blob_out(g, what, path, o); }
static int gtj_blob(Gt *g, WJBuf *o) { const char *id = gt_must(g, "id"); if (!id) return g->q->rc; return gt_is_id(id) ? gt_blob_out(g, id, id, o) : lp_bad(g->q, "id", "one that a list of files or a conflict gave"); }
static int gtj_blame(Gt *g, WJBuf *o) {                               /* --porcelain: "ID before now [n]", on the first time what is known of the commit, then a tab and the line */
    char id[41]; const char *path; WJBuf b = {NULL, 0, 0}, l = {NULL, 0, 0}, c = {NULL, 0, 0}; char (*seen)[41] = NULL; uint32_t n = 0, lines = 0, now = 0; long long s = 0; const char *name = "", *title = ""; int head = 1, fresh = 0;
    GT_TRY(gt_at(g, "at", id)); GT_TRY(gt_path_of(g, "path", 1, &path)); int rc = gt_run(g, NULL, &b, 0, NULL, GT_ARGS("blame", "--porcelain", id, "--", path)); wjb_put(&b, "", 1);
    for (char *p = (char *)b.p, *e; !rc && *p; p = e + 1) {
        if (!(e = strchr(p, '\n'))) break;
        *e = 0;
        if (head) { char is[41]; snprintf(is, sizeof is, "%.40s", p); now = 0; while (now < n && strcmp(seen[now], is)) now++; if ((fresh = now == n)) { if (n % 64 == 0) seen = (char (*)[41])edit_xrealloc(seen, (n + 64) * sizeof *seen); gt_id(seen[n++], is); s = 0; name = title = ""; } head = 0; }
        else if (*p == '\t') {
            if (fresh) { vu_f(&c, "%s{\"id\":\"%s\"", now ? "," : "", seen[now]); gt_key(&c, "name", name); vu_f(&c, ",\"ms\":%lld", s * 1000); gt_key(&c, "title", title); vu_s(&c, "}"); }
            vu_f(&l, "%s%u", lines++ ? "," : "", now); head = 1;
        } else if (!strncmp(p, "author ", 7)) name = p + 7; else if (!strncmp(p, "author-time ", 12)) s = strtoll(p + 12, NULL, 10); else if (!strncmp(p, "summary ", 8)) title = p + 8;
    }
    if (!rc) { vu_s(o, "{\"lines\":["); if (l.n) wjb_put(o, l.p, l.n); vu_s(o, "],\"commits\":["); if (c.n) wjb_put(o, c.p, c.n); vu_s(o, "]}"); }
    free(seen); free(b.p); free(l.p); free(c.p); return rc;
}
static int gtj_find(Gt *g, WJBuf *o) {
    LpOpt *q = g->q; char id[41]; const char *path, *text = gt_must(g, "text"); const int64_t most = lp_in(q, q->x, "most", 1000, 1, 100000); const int exact = lp_flag(q, "case"); XtnArgs a; GtCap c; int code = 0, enough = 0; int64_t n = 0;
    if (q->rc) return q->rc;
    if (strchr(text, '\n')) return lp_bad(q, "text", "one line");
    GT_TRY(gt_at(g, "at", id)); GT_TRY(gt_path_of(g, "path", 0, &path)); memset(&c, 0, sizeof c); c.most = 32u << 20;
    gt_begin(g, &a); xtn_args(&a, (const char *const[]){"grep", "--no-color", "--no-textconv", "-I", "-n", "-z", "--full-name", "--fixed-strings", NULL}); if (!exact) xtn_arg(&a, "--ignore-case");
    xtn_args(&a, (const char *const[]){"-e", text, id, "--", NULL}); if (path) xtn_arg(&a, path);
    const int rc = gt_end(g, &a, NULL, gt_capped, &c, 1, &code, &enough);      /* 1: nowhere */
    if (!rc) {                                                        /* "ID:path", 0, "12", 0, the line, line end */
        const uint8_t *p = c.b.p, *end = c.b.p + c.b.n; vu_s(o, "{\"lines\":[");
        while (p && p < end && n < most) {
            const uint8_t *z = (const uint8_t *)memchr(p, 0, (size_t)(end - p)), *y = z ? (const uint8_t *)memchr(z + 1, 0, (size_t)(end - z - 1)) : NULL, *e = y ? (const uint8_t *)memchr(y + 1, '\n', (size_t)(end - y - 1)) : NULL;
            if (!e || z - p < 42) break;
            vu_s(o, n++ ? ",{\"path\":" : "{\"path\":"); gt_quote(o, p + 41, (uint64_t)(z - p) - 41); vu_f(o, ",\"line\":%llu,\"text\":", strtoull((const char *)z + 1, NULL, 10)); uint64_t l = (uint64_t)(e - y - 1); if (l > 2000) { l = 2000; while (l && (y[1 + l] & 0xC0) == 0x80) l--; } gt_quote(o, y + 1, l); vu_s(o, "}"); p = e + 1;
        }
        vu_f(o, "],\"more\":%s}", c.more || p < end ? "true" : "false");
    }
    free(c.b.p); return rc;
}
static GtDesk *gt_desk_of(Gt *g, const char *key, int *rc) {          /* not said: the folder itself */
    const char *s = lp_text(g->q, key); if ((*rc = g->q->rc)) return NULL;
    if (!s) s = g->folder;
    for (uint32_t k = 0; k < g->s.ndesk; k++) if (!strcmp(gt_desk_path(g, &g->s.desk[k]), s)) return &g->s.desk[k];
    *rc = vu_fail(g->err, g->errlen, VU_E_NOTFOUND, "%s is no work folder of %s", s, g->folder); return NULL;
}
static int gtj_changed(Gt *g, WJBuf *o) {
    int rc; char id[41]; GtChanges l; const GtDesk *d = gt_desk_of(g, "desk", &rc); if (!d) return rc;
    const char *from = *d->next ? d->next : d->shows;                 /* half laid out: what is missing there shows as gone until `fresh` */
    GT_TRY(gt_snapshot(g, gt_desk_path(g, d), from, "look", id)); GT_TRY(gt_changes(g, from, id, 1, NULL, &l));
    vu_s(o, "{\"desk\":"); vu_q(o, gt_desk_path(g, d)); vu_s(o, ",\"branch\":"); vu_q(o, d->branch); vu_f(o, ",\"half\":%s,", *d->next ? "true" : "false"); gt_changes_json(&l, o); vu_s(o, "}"); free(l.p); return VU_OK;
}
static int gt_count(Gt *g, const char *a, const char *b, unsigned *ahead, unsigned *behind) {      /* of b against a */
    GT_E; const char *l = NULL; char t[90]; snprintf(t, sizeof t, "%s...%s", a, b); GT_TRY(gt_line(g, NULL, &l, GT_ARGS("rev-list", "--left-right", "--count", t)));
    return sscanf(l, "%u %u", behind, ahead) == 2 ? VU_OK : vu_fail(err, errlen, VU_E_DATA, "Git said something else than was expected");
}
static int gtj_info(Gt *g, WJBuf *o) {
    GT_E; const GtState *s = &g->s; const char *main = gt_ref(&s->b, s->main)->id; uint64_t bytes = 0; vu_f(o, "{\"id\":\"%s\",\"no\":%llu,\"main\":", s->id, VU_U(s->no)); vu_q(o, s->main); vu_s(o, ",\"branches\":[");
    for (uint32_t k = 0; k < s->b.n; k++) {
        const GtRef *r = &s->b.p[k]; unsigned ahead = 0, behind = 0; if (strcmp(r->id, main)) GT_TRY(gt_count(g, main, r->id, &ahead, &behind));
        vu_s(o, k ? ",{\"name\":" : "{\"name\":"); vu_q(o, r->name); vu_f(o, ",\"commit\":\"%s\",\"yes\":%u,\"ahead\":%u,\"behind\":%u}", r->id, r->yes, ahead, behind);
    }
    vu_s(o, "],\"tags\":["); gt_dump_refs(o, &s->t); vu_s(o, "],\"desks\":[");
    for (uint32_t k = 0; k < s->ndesk; k++) { const GtDesk *d = &s->desk[k]; vu_s(o, k ? ",{\"path\":" : "{\"path\":"); vu_q(o, gt_desk_path(g, d)); vu_s(o, ",\"branch\":"); vu_q(o, d->branch); vu_f(o, ",\"shows\":\"%s\",\"behind\":%s}", d->shows, *d->next || strcmp(d->shows, gt_ref(&s->b, d->branch)->id) ? "true" : "false"); }
    for (uint32_t k = 0; k < s->npack; k++) { char t[70]; VfsEntry e; snprintf(t, sizeof t, "packs/%s.pack", s->pack[k]); GT_TRY(vfs_stat(g->v, gt_in(g, g->store, t), &e, err, errlen)); bytes += e.size; }
    vu_f(o, "],\"packs\":%u,\"bytes\":%llu}", s->npack, VU_U(bytes)); return VU_OK;
}

/* ================================================================ beginning, taking in, giving out */

static int gt_fresh_after(Gt *g, const char *branch) {                /* the work was stored; how it goes with the work folders does not change that */
    char *const err = g->err; char no[300]; const size_t errlen = g->errlen; g->err = no; g->errlen = sizeof no; if (gt_fresh_all(g, branch)) VCOL_LOG_WARN(VCOL_SUB_UTILS, "git: a work folder of %s is not at the newest state: %s", branch, no);
    g->err = err; g->errlen = errlen; return VU_OK;
}
static int gt_first(Gt *g, int empty) {                               /* .vgit in a folder that has none */
    GT_E; VfsEntry e; uint8_t b[8]; GtNumbers l; char no[200]; int rc = vfs_stat(g->v, g->folder, &e, err, errlen); if (rc == VU_E_NOTFOUND && empty) { GT_TRY(vfs_folder(g->v, g->folder, -1, 0, err, errlen)); rc = vfs_stat(g->v, g->folder, &e, err, errlen); }
    if (rc) return rc;
    if (e.kind != VFS_FOLDER) return vu_fail(err, errlen, VU_E_ARG, "%s: this is no folder", g->folder);
    const int mode = e.mode; const uint64_t perm = e.perm;
    if (!gt_numbers(g, gt_in(g, g->store, "state"), &l)) { const uint32_t n = l.n; free(l.p); if (n) return vu_fail(err, errlen, VU_E_EXISTS, "%s has a history already", g->folder); }
    if (empty) { GtWalk w; GT_TRY(gt_walk(g, g->folder, &w)); free(w.p); if (w.n) return vu_fail(err, errlen, VU_E_EXISTS, "%s is not empty", g->folder); }
    static const char *const part[] = {"", "state", "packs", "talk"}; for (int k = 0; k < 4; k++) { rc = vfs_folder(g->v, gt_in(g, g->store, part[k]), mode, perm, err, errlen); if (rc && rc != VU_E_EXISTS) return rc; }      /* one that was broken off may have left some */
    *no = 0; if (v9_random_bytes(b, 8)) return vu_fail(err, errlen, VU_E_IO, "no random bytes");
    memset(&g->s, 0, sizeof g->s); for (int k = 0; k < 8; k++) snprintf(g->s.id + 2 * k, 3, "%02x", b[k]); return VU_OK;
}
static int gtj_make(Gt *g, WJBuf *o) {
    LpOpt *q = g->q; const char *main = lp_text(q, "main"), *text = gt_message(g, "The first state"); char id[41], list[42]; if (q->rc) return q->rc;
    if (!main) main = "main";
    if (!gt_name_ok(main)) return lp_bad(q, "main", "a name for a branch");
    GT_TRY(gt_first(g, 0)); g->s.main = gt_keep(g, main, strlen(main)); GT_TRY(gt_repo(g)); GT_TRY(gt_snapshot(g, g->folder, "", text, id)); snprintf(list, sizeof list, "%s\n", id); GT_TRY(gt_pack(g, list, 0));
    gt_ref_add(g, &g->s.b, main, id); gt_id(gt_desk_add(g, "", main)->shows, id); GT_TRY(gt_store(g)); return gt_answer(o, id, 0);
}
static int gt_took(Gt *g, const char *from, WJBuf *list) {            /* what the fetch has brought: names under refs/vcol/ID/ */
    GT_E; WJBuf b = {NULL, 0, 0}, del = {NULL, 0, 0}; char under[40], to[2][80]; snprintf(under, sizeof under, "refs/vcol/%s/", g->room.id); const size_t u = strlen(under);
    for (int k = 0; k < 2; k++) snprintf(to[k], sizeof to[k], "+refs/%s/*:%s%s/*", k ? "tags" : "heads", under, k ? "tags" : "heads");
    GT_TRY(gt_run(g, NULL, NULL, 0, NULL, GT_ARGS("fetch", "--quiet", "--no-tags", "--no-write-fetch-head", "--no-auto-maintenance", xtn_plain(from), to[0], to[1])));
    int rc = gt_run(g, NULL, &b, 0, NULL, GT_ARGS("for-each-ref", "--format=%(objectname) %(refname)", under)); wjb_put(&b, "", 1);
    for (char *p = (char *)b.p, *e; !rc && (e = strchr(p, '\n')); p = e + 1) {
        *e = 0; if (e - p < 42 + (long)u) { rc = vu_fail(err, errlen, VU_E_DATA, "Git said something else than was expected"); break; }
        p[40] = 0; const char *ref = p + 41, *name = strchr(ref + u, '/') + 1; const int tag = !strncmp(ref + u, "tags/", 5); vu_s(&del, "delete "); vu_s(&del, ref); vu_s(&del, "\n");
        if (!gt_name_ok(name)) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "the branch or tag %.200s cannot have this name here", name); break; }
        gt_ref_add(g, tag ? &g->s.t : &g->s.b, name, p); vu_f(list, "%s\n", p);
    }
    const char *f = NULL; if (!rc && del.n && !(rc = gt_write_temp(g, del.p, del.n, &f))) rc = gt_run(g, f, NULL, 0, NULL, GT_ARGS("update-ref", "--stdin"));
    free(b.p); free(del.p); return rc;
}
static int gtj_take(Gt *g, WJBuf *o) {
    GT_E; const char *from = gt_must(g, "from"); WJBuf list = {NULL, 0, 0}, h = {NULL, 0, 0}; if (!from) return g->q->rc;
    if (*from != '/' && !(from[0] && from[1] == ':')) return lp_bad(g->q, "from", "a whole path on this computer");
    char *real = mde_real(from); if (!real) return VU_SYS(from);
    int rc = gt_first(g, 1); if (!rc) rc = gt_repo(g);
    if (!rc) rc = gt_took(g, real, &list);
    if (!rc && !g->s.b.n) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s has no branches", from);
    if (!rc) {                                                        /* the main one: where its HEAD is, else a usual name, else the first */
        int code = 0; char id[41] = ""; static const char *const usual[] = {"main", "master", "trunk"}; const GtRef *m = NULL; if (!(rc = gt_run(g, NULL, &h, 128, &code, GT_ARGS("ls-remote", "--quiet", xtn_plain(real), "HEAD"))) && !code && h.n >= 40 && gt_hex((const char *)h.p, 40)) snprintf(id, sizeof id, "%.40s", (const char *)h.p);
        for (int k = 0; k < 3 && !m; k++) { m = gt_ref(&g->s.b, usual[k]); if (m && *id && strcmp(m->id, id)) m = NULL; }
        for (uint32_t k = 0; k < g->s.b.n && !m && *id; k++) if (!strcmp(g->s.b.p[k].id, id)) m = &g->s.b.p[k];
        for (int k = 0; k < 3 && !m; k++) m = gt_ref(&g->s.b, usual[k]);
        g->s.main = m ? m->name : g->s.b.p[0].name;
    }
    if (!rc) rc = gt_pack(g, (const char *)(wjb_put(&list, "", 1), list.p), 1);
    if (!rc) { gt_desk_add(g, "", g->s.main); rc = gt_store(g); }
    if (!rc) rc = gt_fresh(g, "", 1);
    if (!rc) { gt_answer(o, gt_ref(&g->s.b, g->s.main)->id, 0); o->n--; gt_key(o, "main", g->s.main); vu_f(o, ",\"branches\":%u,\"tags\":%u}", g->s.b.n, g->s.t.n); }
    free(real); free(list.p); free(h.p); return rc;
}
static int gtj_give(Gt *g, WJBuf *o) {                                /* the names are put into a repository of their own for a moment, which has its objects from the private copy */
    GT_E; const char *to = gt_must(g, "to"); const int replace = lp_flag(g->q, "replace"); if (g->q->rc) return g->q->rc;
    if (*to != '/' && !(to[0] && to[1] == ':')) return lp_bad(g->q, "to", "a whole path on this computer");
    GT_TRY(xtn_target(to, replace, err, errlen)); char *out = xtn_whole(to); if (!out) return VU_SYS(to);
    char *const had = g->repo, *repo = xtn_at(&g->room, "in", "give"), *info = vu_path(repo, "objects/info"), *alt = vu_path(info, "alternates"), *names = vu_path(repo, "packed-refs"), *head = vu_path(repo, "HEAD"), *made = xtn_at(&g->room, "out", "give.bundle"), *obj = vu_path(had, "objects"); WJBuf a = {NULL, 0, 0}, r = {NULL, 0, 0}, h = {NULL, 0, 0};
    vu_s(&a, xtn_plain(obj)); vu_s(&a, "\n"); vu_s(&h, "ref: refs/heads/"); vu_s(&h, g->s.main); vu_s(&h, "\n");
    for (int t = 0; t < 2; t++) { const GtRefs *l = t ? &g->s.t : &g->s.b; for (uint32_t k = 0; k < l->n; k++) { vu_s(&r, l->p[k].id); vu_s(&r, t ? " refs/tags/" : " refs/heads/"); vu_s(&r, l->p[k].name); vu_s(&r, "\n"); } }
    g->repo = NULL; int rc = gt_run(g, NULL, NULL, 0, NULL, GT_ARGS("init", "--quiet", "--bare", "--template=", "--object-format=sha1", xtn_plain(repo))); g->repo = repo;
    if (!rc && v9_mkdir_own(info) && errno != EEXIST) rc = VU_SYS(info);
    if (!rc) rc = vu_put_file(alt, a.p, a.n, VU_REPLACE, 0, err, errlen);
    if (!rc) rc = vu_put_file(names, r.p, r.n, VU_REPLACE, 0, err, errlen);
    if (!rc) rc = vu_put_file(head, h.p, h.n, VU_REPLACE, 0, err, errlen);
    if (!rc) rc = gt_run(g, NULL, NULL, 0, NULL, GT_ARGS("bundle", "create", "--quiet", xtn_plain(made), "HEAD", "--branches", "--tags"));
    g->repo = had; if (!rc) rc = xtn_put(made, out, replace, err, errlen);
    if (!rc) { V9Stat st; vu_s(o, "{\"to\":"); vu_q(o, xtn_plain(out)); vu_f(o, ",\"bytes\":%llu}", v9_stat(out, &st) ? 0ull : VU_U(st.st_size)); }
    free(repo); free(info); free(alt); free(names); free(head); free(made); free(obj); free(out); free(a.p); free(r.p); free(h.p); return rc;
}

/* ================================================================ changing */

static int gt_same_tree(Gt *g, const char *a, const char *b, int *same) { char x[41], y[41]; GT_TRY(gt_tree(g, a, x)); GT_TRY(gt_tree(g, b, y)); *same = !strcmp(x, y); return VU_OK; }
typedef struct { const char *path, *was, *id; } GtShown;
static int gts_shown(Gt *g, void *with) {                             /* the work folder shows what was just saved from it, if nobody else has given it another state */
    const GtShown *w = (const GtShown *)with; for (uint32_t k = 0; k < g->s.ndesk; k++) { GtDesk *d = &g->s.desk[k]; if (!strcmp(d->path, w->path) && !strcmp(d->shows, w->was) && !*d->next) { gt_id(d->shows, w->id); return gt_store(g); } }
    return VU_OK;
}
static int gtj_save(Gt *g, WJBuf *o) {
    int rc, same = 0; const char *text = gt_message(g, NULL); if (!text) return g->q->rc;
    GtDesk *d = gt_desk_of(g, "desk", &rc); if (!d) return rc;
    const char *path = d->path; if (*d->next) { GT_TRY(gt_fresh(g, path, 0)); if (!(d = gt_desk_of(g, "desk", &rc))) return rc; }      /* what was broken off is brought to its end first */
    const char *branch = d->branch, *was = gt_keep(g, d->shows, 40); char id[41], now[41]; GT_TRY(gt_free(g, branch));
    GT_TRY(gt_snapshot(g, gt_desk_path(g, d), was, text, id)); GT_TRY(gt_same_tree(g, was, id, &same)); if (same) return gt_answer(o, was, 1);
    GT_TRY(gt_onto(g, branch, was, id, now)); if (g->conflict) return gt_conflicts(g, gt_ref(&g->s.b, branch)->id, o);
    GtShown w = {path, was, id}; GT_TRY(gt_steady(g, gts_shown, &w)); gt_fresh_after(g, branch); return gt_answer(o, now, 0);
}
static int gt_entry(Gt *g, const char *at, const char *path, uint32_t *mode, char id[41]) {      /* mode 0: not there */
    WJBuf b = {NULL, 0, 0}; *mode = 0; *id = 0; const int rc = gt_run(g, NULL, &b, 0, NULL, GT_ARGS("ls-tree", "-z", "--full-tree", at, "--", path)); if (!rc && b.n && sscanf((const char *)b.p, "%o %*s %40[0-9a-f]", mode, id) != 2) *mode = 0;
    free(b.p); return rc;
}
static int gt_write_one(Gt *g, GtStream *s, const char *seen, int64_t x) {
    GT_E; LpOpt *q = g->q; const WJNode *p = lp_get(q, x, "path"), *t = lp_get(q, x, "to"), *dr = lp_get(q, x, "drop"), *ru = lp_get(q, x, "run"); const char *path = p ? lp_node_text(q, p, "path") : NULL, *to = t ? lp_node_text(q, t, "to") : NULL; WJBuf b = {NULL, 0, 0}; uint32_t mode; char id[41]; int is = 0;
    if (q->rc) return q->rc;
    if (!path || !gt_file_ok(path)) return lp_bad(q, "path", "the path of a file inside the folder");
    if (to && !gt_file_ok(to)) return lp_bad(q, "to", "the path of a file inside the folder");
    if (ru && ru->t != WJ_TRUE && ru->t != WJ_FALSE) return lp_bad(q, "run", "true or false");
    const int drop = dr && dr->t == WJ_TRUE; int rc = gt_bytes_of(g, x, &b, &is); if (!rc && b.n > VCOL_GIT_FILE) rc = vu_fail(err, errlen, VU_E_LIMIT, "%s: files of more than 512 MB are not kept", path);
    if (!rc) rc = gt_entry(g, seen, path, &mode, id);
    if (!rc && drop && (is || to || ru)) rc = lp_bad(q, "drop", "alone with 'path'");
    if (!rc && !drop && !is && !to && !ru) rc = lp_bad(q, "changes", "a list of objects with 'path' and what becomes of it");
    if (!rc && !mode && !is) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no %s in it", path);
    if (!rc && is && mode == 040000) rc = vu_fail(err, errlen, VU_E_ARG, "%s is a folder", path);
    if (rc) { free(b.p); return rc; }
    const char *at = to ? to : path; const uint32_t now = ru ? (ru->t == WJ_TRUE ? 0100755 : 0100644) : mode == 0100755 ? 0100755 : 0100644;
    if (drop) { vu_s(&s->b, "D "); gt_c_path(&s->b, path); vu_s(&s->b, "\n"); }
    else {
        if (to) { vu_s(&s->b, "R "); gt_c_path(&s->b, path); vu_s(&s->b, " "); gt_c_path(&s->b, to); vu_s(&s->b, "\n"); if (!mode) { free(b.p); return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no %s in it", path); } }
        if (is) { gt_stream_file(s, now, at, b.n); if (b.n) wjb_put(&s->b, b.p, b.n); vu_s(&s->b, "\n"); }
        else if (ru) { if (mode != 0100644 && mode != 0100755) { free(b.p); return lp_bad(q, "run", "for a file"); } vu_f(&s->b, "M %o %s ", now, id); gt_c_path(&s->b, at); vu_s(&s->b, "\n"); }
    }
    free(b.p); return gt_put(g, s);
}
static int gtj_write(Gt *g, WJBuf *o) {
    LpOpt *q = g->q; const char *branch = lp_text(q, "branch"), *text = gt_message(g, NULL); char seen[41], id[41], now[41]; int same = 0; const int64_t c = ov_get(&q->d, q->x, "changes"); if (q->rc) return q->rc;
    if (!branch) branch = g->s.main;
    GT_TRY(gt_free(g, branch)); if (c < 0 || q->d.node[c].t != WJ_ARR || !q->d.node[c].n) return lp_bad(q, "changes", "a list with something in it");
    if (lp_get(q, q->x, "seen")) GT_TRY(gt_at(g, "seen", seen)); else gt_id(seen, gt_ref(&g->s.b, branch)->id);
    GtStream s; int rc = gt_stream(g, &s, seen, text); uint64_t x = (uint64_t)c + 1; for (uint32_t k = 0; !rc && k < q->d.node[c].n; k++, x = wj_next(&q->d, x)) rc = q->d.node[x].t == WJ_OBJ ? gt_write_one(g, &s, seen, (int64_t)x) : lp_bad(q, "changes", "a list of objects");
    GT_TRY(gt_stream_end(g, &s, rc, id)); GT_TRY(gt_same_tree(g, seen, id, &same)); if (same) return gt_answer(o, seen, 1);
    GT_TRY(gt_onto(g, branch, seen, id, now)); if (g->conflict) return gt_conflicts(g, gt_ref(&g->s.b, branch)->id, o);
    gt_fresh_after(g, branch); return gt_answer(o, now, 0);
}
/* one step: a commit on `into` that takes in `theirs`; what: of the texts at conflicts. base NULL: a merge, with two parents */
typedef struct { const char *into, *what, *text; char base[41], theirs[41], out[41]; int nothing; } GtInto;
static int gt_into(Gt *g, GtInto *w) {
    GT_E; GtRef *r = gt_ref(&g->s.b, w->into); char tip[41], tree[41], list[42]; int is = 0; if (!r) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no branch %s", w->into);
    gt_id(tip, r->id); gt_id(w->out, tip); w->nothing = 0; if (!*w->base) { GT_TRY(gt_is_above(g, w->theirs, tip, &is)); if (is) { w->nothing = 1; return VU_OK; } }
    GT_TRY(gt_join(g, *w->base ? w->base : NULL, tip, w->theirs, w->into, w->what, tree)); if (g->conflict) return VU_OK;
    if (*w->base) { char old[41]; GT_TRY(gt_tree(g, tip, old)); if (!strcmp(old, tree)) { w->nothing = 1; return VU_OK; } }
    GT_TRY(gt_commit_tree(g, tree, tip, *w->base ? NULL : w->theirs, w->text, w->out)); snprintf(list, sizeof list, "%s\n", w->out); GT_TRY(gt_pack(g, list, 0)); gt_id(r->id, w->out); return gt_store(g);
}
static int gts_into(Gt *g, void *with) { GtInto *w = (GtInto *)with; GT_TRY(gt_free(g, w->into)); return gt_into(g, w); }
static int gt_into_done(Gt *g, const GtInto *w, WJBuf *o) { if (g->conflict) return gt_conflicts(g, w->out, o); if (!w->nothing) gt_fresh_after(g, w->into); return gt_answer(o, w->out, w->nothing); }
static int gtj_merge(Gt *g, WJBuf *o) {
    GtInto w; char t[500]; memset(&w, 0, sizeof w); w.what = gt_must(g, "from"); w.into = lp_text(g->q, "into"); if (g->q->rc) return g->q->rc;
    if (!w.into) w.into = g->s.main;
    GT_TRY(gt_at(g, "from", w.theirs)); snprintf(t, sizeof t, "%s taken into %s", w.what, w.into); if (!(w.text = gt_message(g, t))) return g->q->rc;
    GT_TRY(gt_steady(g, gts_into, &w)); return gt_into_done(g, &w, o);
}
static int gtj_back(Gt *g, WJBuf *o) {
    GT_E; GtInto w; char t[500]; WJBuf b = {NULL, 0, 0}; memset(&w, 0, sizeof w); w.into = lp_text(g->q, "into"); if (!gt_must(g, "commit")) return g->q->rc;
    if (!w.into) w.into = g->s.main;
    GT_TRY(gt_at(g, "commit", w.base)); GT_TRY(gt_parent(g, w.base, w.theirs)); if (!*w.theirs) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "the first commit cannot be taken back");
    int rc = gt_run(g, NULL, &b, 0, NULL, GT_ARGS("log", "--max-count=1", "--no-show-signature", "--format=%s", w.base)); if (rc) { free(b.p); return rc; }
    snprintf(t, sizeof t, "Taken back: %.*s\n\nThis takes back %s", (int)(b.n && b.n < 300 ? b.n - 1 : b.n ? 300 : 0), b.p ? (const char *)b.p : "", w.base); free(b.p); while (!wj_utf8((const uint8_t *)t, strlen(t))) { char *z = t; while (wj_utf8((const uint8_t *)t, (uint64_t)(z - t) + 1)) z++; *z = '?'; }
    w.what = "before it"; if (!(w.text = gt_message(g, t))) return g->q->rc;
    GT_TRY(gt_steady(g, gts_into, &w)); return gt_into_done(g, &w, o);
}

/* ================================================================ branches, tags, work folders */

static int gt_owner(Gt *g) { GT_E; VfsEntry e; GT_TRY(vfs_stat(g->v, g->store, &e, err, errlen)); return e.owner == g->v->user || g->v->user == VFS_ADMIN ? VU_OK : vu_fail(err, errlen, VU_E_PERM, "only the owner of %s may do that", g->store); }
static int gt_lonely(Gt *g, const char *name, const char *id, int *yes) {      /* commits that nothing but this branch leads to */
    GtRefs all = g->s.b; WJBuf in = {NULL, 0, 0}; const char *f = NULL, *l = NULL; vu_f(&in, "%s\n", id);
    for (int t = 0; t < 2; t++) { const GtRefs *r = t ? &g->s.t : &all; for (uint32_t k = 0; k < r->n; k++) if (t || strcmp(r->p[k].name, name)) vu_f(&in, "^%s\n", r->p[k].id); }
    int rc = gt_write_temp(g, in.p, in.n, &f); free(in.p); if (!rc && !(rc = gt_line(g, f, &l, GT_ARGS("rev-list", "--max-count=1", "--stdin")))) *yes = *l != 0;
    return rc;
}
static int gts_branch(Gt *g, void *with) {
    (void)with; GT_E; LpOpt *q = g->q; const char *name = gt_must(g, "name"), *to = lp_text(q, "to"); const int drop = lp_flag(q, "drop"), anyway = lp_flag(q, "anyway"); char id[41]; int lonely = 0; if (q->rc) return q->rc;
    GtRef *r = gt_ref(&g->s.b, name);
    if (drop || to) {
        if (drop && to) return lp_bad(q, "to", "allowed beside 'drop'");
        if (!r) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no branch %s", name);
        if (r->yes) GT_TRY(gt_owner(g));
    }
    if (drop) {
        if (!strcmp(name, g->s.main)) return vu_fail(err, errlen, VU_E_ARG, "%s is the main branch: make another one that first", name);
        for (uint32_t k = 0; k < g->s.ndesk; k++) if (!strcmp(g->s.desk[k].branch, name)) return vu_fail(err, errlen, VU_E_BUSY, "the work folder %s shows %s", gt_desk_path(g, &g->s.desk[k]), name);
        if (!anyway) { GT_TRY(gt_lonely(g, name, r->id, &lonely)); if (lonely) return vu_fail(err, errlen, VU_E_BUSY, "%s has commits that are nowhere else ('anyway' lets them go)", name); }
        gt_ref_drop(&g->s.b, name);
    } else if (to) {
        if (!gt_name_ok(to)) return lp_bad(q, "to", "a name for a branch");
        if (gt_ref(&g->s.b, to)) return vu_fail(err, errlen, VU_E_EXISTS, "there is a branch %s already", to);
        r->name = to; if (!strcmp(name, g->s.main)) g->s.main = to;
        for (uint32_t k = 0; k < g->s.ndesk; k++) if (!strcmp(g->s.desk[k].branch, name)) g->s.desk[k].branch = to;
    } else {
        if (!gt_name_ok(name)) return lp_bad(q, "name", "a name for a branch");
        if (r) return vu_fail(err, errlen, VU_E_EXISTS, "there is a branch %s already", name);
        GT_TRY(gt_at(g, "at", id)); gt_ref_add(g, &g->s.b, name, id);
    }
    return gt_store(g);
}
/* Git keeps names as paths: "a" and "a/b" cannot both be there, and `give` would fail with them */
static int gt_names_fit(Gt *g, const GtRefs *r, const char *name) { const size_t n = strlen(name); for (uint32_t k = 0; k < r->n; k++) { const char *h = r->p[k].name; const size_t m = strlen(h); if ((m > n && h[n] == '/' && !strncmp(h, name, n)) || (n > m && name[m] == '/' && !strncmp(h, name, m))) return vu_fail(g->err, g->errlen, VU_E_EXISTS, "%s and %s cannot both be there", name, h); } return VU_OK; }
static int gtj_branch(Gt *g, WJBuf *o) { const char *to = lp_text(g->q, "to"), *name = gt_must(g, "name"); if (g->q->rc) return g->q->rc; if (!lp_flag(g->q, "drop")) GT_TRY(gt_names_fit(g, &g->s.b, to ? to : name)); GT_TRY(gt_steady(g, gts_branch, NULL)); return vu_s(o, "{\"done\":true}"), VU_OK; }
static int gts_main(Gt *g, void *with) { (void)with; const char *name = gt_must(g, "name"); if (!name) return g->q->rc; const GtRef *r = gt_ref(&g->s.b, name); if (!r) return vu_fail(g->err, g->errlen, VU_E_NOTFOUND, "there is no branch %s", name); GT_TRY(gt_owner(g)); g->s.main = r->name; return gt_store(g); }
static int gtj_main(Gt *g, WJBuf *o) { GT_TRY(gt_steady(g, gts_main, NULL)); vu_s(o, "{\"done\":true}"); return VU_OK; }
static int gts_guard(Gt *g, void *with) {
    (void)with; const char *name = gt_must(g, "name"); const int64_t yes = lp_in(g->q, g->q->x, "yes", 1, 0, 99); if (g->q->rc) return g->q->rc;
    GtRef *r = gt_ref(&g->s.b, name); if (!r) return vu_fail(g->err, g->errlen, VU_E_NOTFOUND, "there is no branch %s", name);
    GT_TRY(gt_owner(g)); r->yes = (uint32_t)yes; return gt_store(g);
}
static int gtj_guard(Gt *g, WJBuf *o) { GT_TRY(gt_steady(g, gts_guard, NULL)); vu_s(o, "{\"done\":true}"); return VU_OK; }
static int gts_tag(Gt *g, void *with) {
    (void)with; GT_E; const char *name = gt_must(g, "name"); const int drop = lp_flag(g->q, "drop"); char id[41]; if (g->q->rc) return g->q->rc;
    if (drop) { if (!gt_ref(&g->s.t, name)) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no tag %s", name); gt_ref_drop(&g->s.t, name); }
    else { if (!gt_name_ok(name)) return lp_bad(g->q, "name", "a name for a tag"); if (gt_ref(&g->s.t, name)) return vu_fail(err, errlen, VU_E_EXISTS, "there is a tag %s already", name); GT_TRY(gt_names_fit(g, &g->s.t, name)); GT_TRY(gt_at(g, "at", id)); gt_ref_add(g, &g->s.t, name, id); }
    return gt_store(g);
}
static int gtj_tag(Gt *g, WJBuf *o) { GT_TRY(gt_steady(g, gts_tag, NULL)); vu_s(o, "{\"done\":true}"); return VU_OK; }
static int gts_desk(Gt *g, void *with) {
    (void)with; GT_E; LpOpt *q = g->q; const char *path = gt_must(g, "path"), *branch = lp_text(q, "branch"); const int drop = lp_flag(q, "drop"); if (q->rc) return q->rc;
    uint32_t at = 0; while (at < g->s.ndesk && strcmp(gt_desk_path(g, &g->s.desk[at]), path)) at++;
    if (drop) {
        if (at == g->s.ndesk) return vu_fail(err, errlen, VU_E_NOTFOUND, "%s is no work folder", path);
        if (!*g->s.desk[at].path) return vu_fail(err, errlen, VU_E_ARG, "%s is the folder of the code itself", path);
        memmove(&g->s.desk[at], &g->s.desk[at + 1], (g->s.ndesk - at - 1) * sizeof *g->s.desk); g->s.ndesk--; return gt_store(g);
    }
    if (*path != '/' || !gt_path_ok(path + 1) || gt_own_path(g, path)) return lp_bad(q, "path", "a whole path in this file system, outside of .vgit");
    if (at < g->s.ndesk) return vu_fail(err, errlen, VU_E_EXISTS, "%s is a work folder already", path);
    if (!branch) branch = g->s.main;
    if (!gt_ref(&g->s.b, branch)) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no branch %s", branch);
    VfsEntry e; int rc = vfs_stat(g->v, path, &e, err, errlen);
    if (rc == VU_E_NOTFOUND) rc = vfs_folder(g->v, path, -1, 0, err, errlen);
    else if (!rc && e.kind != VFS_FOLDER) rc = vu_fail(err, errlen, VU_E_ARG, "%s: this is no folder", path);
    else if (!rc) { GtWalk w; if (!(rc = gt_walk(g, path, &w))) { free(w.p); if (w.n) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s is not empty", path); } }
    if (rc) return rc;
    gt_desk_add(g, path, branch); return gt_store(g);
}
static int gtj_desk(Gt *g, WJBuf *o) { GT_TRY(gt_steady(g, gts_desk, NULL)); if (!lp_flag(g->q, "drop")) GT_TRY(gt_fresh(g, lp_text(g->q, "path"), 1)); vu_s(o, "{\"done\":true}"); return VU_OK; }
static int gtj_fresh(Gt *g, WJBuf *o) { int rc; const GtDesk *d = gt_desk_of(g, "desk", &rc); if (!d) return rc; const char *path = d->path; GT_TRY(gt_fresh(g, path, 1)); if (!(d = gt_desk_of(g, "desk", &rc))) return rc; vu_f(o, "{\"shows\":\"%s\"}", d->shows); return VU_OK; }

/* ================================================================ proposals. talk/P-E.json: each a file of its own, 1 is the proposal itself. All in one folder, so that the rights at `talk` alone say who may speak */

typedef struct { uint64_t p, e; } GtSaid;
typedef struct { GtSaid *p; uint32_t n, room; } GtSaids;
static int gt_said_one(void *who, const VfsEntry *e) {
    GtSaids *l = (GtSaids *)who; char t[40]; unsigned long long p, k; int end = 0; if (e->kind != VFS_FILE || e->name_len != 26) return 0;
    memcpy(t, e->name, 26); t[26] = 0; if (sscanf(t, "%10llu-%10llu.json%n", &p, &k, &end) != 2 || end != 26 || !p || !k) return 0;
    if (l->n == l->room) { l->room = l->room ? l->room * 2 : 64; l->p = (GtSaid *)edit_xrealloc(l->p, l->room * sizeof *l->p); } l->p[l->n].p = p; l->p[l->n++].e = k; return 0;
}
static int gt_saids(Gt *g, uint64_t number, GtSaids *l) {             /* 0: of all proposals. In their order */
    GT_E; char after[20]; memset(l, 0, sizeof *l); snprintf(after, sizeof after, "%010llu-", VU_U(number)); const int rc = vfs_list(g->v, gt_in(g, g->store, "talk"), number ? after : NULL, gt_said_one, l, err, errlen); if (rc) { free(l->p); memset(l, 0, sizeof *l); return rc; }
    if (number) { uint32_t n = 0; while (n < l->n && l->p[n].p == number) n++; l->n = n; }
    return VU_OK;
}
static const char *gt_said_file(Gt *g, uint64_t number, uint64_t no) { char t[40]; snprintf(t, sizeof t, "talk/%010llu-%010llu.json", VU_U(number), VU_U(no)); return gt_in(g, g->store, t); }

typedef struct { const char *who; int as; char at[41]; } GtVote;      /* the last word of somebody: 1 yes, -1 no */
typedef struct { const char *title, *from, *into, *by, *who; char merged[41]; int64_t ms; int closed; GtVote *vote; uint32_t nvote, words; } GtTalk;
/* who has said it: whoever owns the file in the file system, not what stands in it. An administrator can speak for several people: there the name counts too */
static int gt_talk_read(Gt *g, uint64_t number, GtTalk *t, WJBuf *said) {
    GT_E; GtSaids l; memset(t, 0, sizeof *t); int rc = gt_saids(g, number, &l);
    if (!rc && (!l.n || l.p[0].e != 1)) { free(l.p); return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no proposal %llu", VU_U(number)); }
    if (rc) return rc;
    for (uint32_t k = 0; !rc && k < l.n; k++) {
        const char *file = gt_said_file(g, number, l.p[k].e); VfsEntry e; WJBuf b = {NULL, 0, 0}; if ((rc = vfs_stat(g->v, file, &e, err, errlen))) break;
        const uint64_t owner = e.owner; if ((rc = gt_get(g, file, 8 * GT_TALK, &b))) { free(b.p); break; }
        WJDoc d; wj_init(&d); const int64_t x = wj_parse(&d, b.p, b.n), ms = x < 0 ? -1 : ov_get(&d, x, "ms"), line = x < 0 ? -1 : ov_get(&d, x, "line"); const char *by = x < 0 ? NULL : gt_json_text(g, &d, x, "by"), *as = x < 0 ? NULL : gt_json_text(g, &d, x, "as"), *commit = x < 0 ? NULL : gt_json_text(g, &d, x, "commit");
        if (!by || !as || ms < 0 || d.node[ms].t != WJ_INT || (commit && !gt_is_id(commit))) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s is damaged", file);
        else {
            WJBuf w = {NULL, 0, 0}; vu_f(&w, "%llu", VU_U(owner)); if (owner == VFS_ADMIN) { vu_s(&w, " "); vu_s(&w, by); } const char *who = gt_keep(g, (const char *)w.p, (size_t)w.n); free(w.p); const char *text = gt_json_text(g, &d, x, "text"), *path = gt_json_text(g, &d, x, "path");
            if (!k) {
                t->title = gt_json_text(g, &d, x, "title"); t->from = gt_json_text(g, &d, x, "from"); t->into = gt_json_text(g, &d, x, "into"); t->by = by; t->who = who; t->ms = d.node[ms].v.i;
                if (strcmp(as, "propose") || !t->title || !t->from || !t->into) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s is damaged", file);
            } else if (!strcmp(as, "close") || !strcmp(as, "open")) t->closed = *as == 'c';
            else if (!strcmp(as, "merged") && commit) gt_id(t->merged, commit);
            else if (!strcmp(as, "yes") || !strcmp(as, "no")) {
                uint32_t i = 0; while (i < t->nvote && strcmp(t->vote[i].who, who)) i++;
                if (i == t->nvote) { GtVote *v = (GtVote *)edit_kept(&g->rows, edit_xmalloc((i + 1) * sizeof *v)); if (i) memcpy(v, t->vote, i * sizeof *v); t->vote = v; t->nvote++; v[i].who = who; }
                t->vote[i].as = *as == 'y' ? 1 : -1; gt_id(t->vote[i].at, commit ? commit : "");
            }
            if (text && *text) t->words++;
            if (said) {
                vu_s(said, said->n ? ",{\"by\":" : "{\"by\":"); vu_q(said, by); vu_f(said, ",\"ms\":%lld", (long long)d.node[ms].v.i); gt_key(said, "as", as); gt_key(said, "text", text ? text : ""); gt_key(said, "path", path);
                if (line >= 0 && d.node[line].t == WJ_INT) vu_f(said, ",\"line\":%lld", (long long)d.node[line].v.i); else vu_s(said, ",\"line\":null");
                gt_key(said, "commit", commit); vu_s(said, "}");
            }
        }
        wj_free(&d); free(b.p);
    }
    free(l.p); return rc;
}
/* first: a new proposal, *number becomes its number */
static int gt_talk_add(Gt *g, uint64_t *number, const char *as, const char *text, const char *path, int64_t line, const char *commit, const GtTalk *first) {
    GT_E; WJBuf b = {NULL, 0, 0};
    if (text && strlen(text) > GT_TALK) return vu_fail(err, errlen, VU_E_LIMIT, "a text has at most 1 MB");
    vu_f(&b, "{\"as\":\"%s\"", as); gt_key(&b, "by", g->by); gt_key(&b, "mail", g->mail); vu_f(&b, ",\"ms\":%lld", (long long)vu_now_ms()); if (first) { gt_key(&b, "title", first->title); gt_key(&b, "from", first->from); gt_key(&b, "into", first->into); }
    if (text) gt_key(&b, "text", text);
    if (path) gt_key(&b, "path", path);
    if (line > 0) vu_f(&b, ",\"line\":%lld", (long long)line);
    if (commit && *commit) gt_key(&b, "commit", commit);
    vu_s(&b, "}"); int rc = VU_E_EXISTS;
    for (int turn = 0; turn < 50 && rc == VU_E_EXISTS; turn++) {
        GtSaids l; if ((rc = gt_saids(g, first ? 0 : *number, &l))) break;
        const GtSaid last = l.n ? l.p[l.n - 1] : (GtSaid){0, 0}; free(l.p); if (first) *number = last.p + 1;
        rc = gt_new(g, gt_in(g, g->store, "talk"), gt_said_file(g, *number, first ? 1 : last.e + 1), &b);
    }
    free(b.p); return rc == VU_E_EXISTS ? vu_fail(err, errlen, VU_E_BUSY, "too many speak at once: once more, later") : rc;
}
/* whether it can be merged now. *why: what is missing */
static int gt_may(Gt *g, const GtTalk *t, uint32_t *yes, uint32_t *no, char *why, size_t room) {
    const GtRef *f = gt_ref(&g->s.b, t->from), *i = gt_ref(&g->s.b, t->into); *yes = *no = 0; *why = 0;
    for (uint32_t k = 0; k < t->nvote; k++) { const GtVote *v = &t->vote[k]; if (!strcmp(v->who, t->who)) continue; if (v->as < 0) (*no)++; else if (f && !strcmp(v->at, f->id)) (*yes)++; }
    if (*t->merged) snprintf(why, room, "it is merged already"); else if (t->closed) snprintf(why, room, "it is closed"); else if (!f) snprintf(why, room, "the branch %s is gone", t->from); else if (!i) snprintf(why, room, "the branch %s is gone", t->into);
    else if (*no) snprintf(why, room, "%u said no", *no); else if (*yes < i->yes) snprintf(why, room, "%u of %u have agreed to what is there now", *yes, i->yes);
    return !*why;
}
static void gt_talk_head(const GtTalk *t, uint64_t number, uint32_t yes, uint32_t no, WJBuf *o) {
    vu_f(o, "{\"number\":%llu", VU_U(number)); gt_key(o, "title", t->title); gt_key(o, "from", t->from); gt_key(o, "into", t->into); gt_key(o, "by", t->by); vu_f(o, ",\"ms\":%lld,\"state\":\"%s\",\"yes\":%u,\"no\":%u,\"words\":%u", (long long)t->ms, *t->merged ? "merged" : t->closed ? "closed" : "open", yes, no, t->words);
}
static int gtj_propose(Gt *g, WJBuf *o) {
    GT_E; LpOpt *q = g->q; GtTalk t; memset(&t, 0, sizeof t); t.from = gt_must(g, "from"); t.title = gt_must(g, "title"); t.into = lp_text(q, "into"); const char *text = lp_text(q, "text"); if (q->rc) return q->rc;
    if (!t.into) t.into = g->s.main;
    const GtRef *f = gt_ref(&g->s.b, t.from); if (!f || !gt_ref(&g->s.b, t.into)) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no branch %s", f ? t.into : t.from);
    if (!strcmp(t.from, t.into)) return lp_bad(q, "into", "another branch");
    if (strlen(t.title) > 500 || strchr(t.title, '\n')) return lp_bad(q, "title", "one line of at most 500 bytes");
    uint64_t no = 0; GT_TRY(gt_talk_add(g, &no, "propose", text, NULL, 0, f->id, &t)); vu_f(o, "{\"number\":%llu}", VU_U(no)); return VU_OK;
}
static int gtj_talks(Gt *g, WJBuf *o) {
    LpOpt *q = g->q; const int closed = lp_flag(q, "closed"); int64_t skip = lp_in(q, q->x, "skip", 0, 0, INT32_MAX), most = lp_in(q, q->x, "most", 100, 1, 10000); GtSaids l; int rc; uint32_t n = 0; char why[300]; if (q->rc) return q->rc;
    GT_TRY(gt_saids(g, 0, &l)); vu_s(o, "["); rc = VU_OK;
    for (uint32_t k = l.n; !rc && k-- && most;) {
        GtTalk t; uint32_t yes, no; if (l.p[k].e != 1) continue;
        rc = gt_talk_read(g, l.p[k].p, &t, NULL);
        if (rc || (!closed && (t.closed || *t.merged))) continue;
        if (skip) { skip--; continue; }
        (void)gt_may(g, &t, &yes, &no, why, sizeof why); if (n++) vu_s(o, ","); gt_talk_head(&t, l.p[k].p, yes, no, o); vu_s(o, "}"); most--;
    }
    vu_s(o, "]"); free(l.p); return rc;
}
static uint64_t gt_number(Gt *g) { const int64_t n = lp_in(g->q, g->q->x, "number", 0, 1, 9999999999); if (!g->q->rc && !n) lp_bad(g->q, "number", "given"); return (uint64_t)n; }
static int gtj_talk(Gt *g, WJBuf *o) {
    const uint64_t number = gt_number(g); GtTalk t; WJBuf said = {NULL, 0, 0}, b = {NULL, 0, 0}, c = {NULL, 0, 0}; uint32_t yes, no; char why[300]; if (g->q->rc) return g->q->rc;
    int rc = gt_talk_read(g, number, &t, &said); const GtRef *f = rc ? NULL : gt_ref(&g->s.b, t.from), *i = rc ? NULL : gt_ref(&g->s.b, t.into); char range[90] = "";
    if (*t.merged) snprintf(range, sizeof range, "%s^1..%s^2", t.merged, t.merged); else if (f && i) snprintf(range, sizeof range, "%s..%s", i->id, f->id);
    if (!rc && *range) { int code = 0; rc = gt_run(g, NULL, &b, 128, &code, GT_ARGS("log", "-z", "--no-color", "--no-decorate", "--no-show-signature", GT_FORMAT, "--max-count=1000", "--end-of-options", range)); if (code) b.n = 0; if (!rc) rc = gt_log_out(g, &b, 1, &c); }
    if (!rc) {
        const int may = gt_may(g, &t, &yes, &no, why, sizeof why); gt_talk_head(&t, number, yes, no, o); vu_s(o, ",\"said\":["); wjb_put(o, said.p, said.n); vu_s(o, "],\"commits\":["); if (c.n) wjb_put(o, c.p, c.n);
        vu_f(o, "],\"may\":%s", may ? "true" : "false"); gt_key(o, "why", *why ? why : NULL); vu_s(o, "}");
    }
    free(said.p); free(b.p); free(c.p); return rc;
}
static int gtj_say(Gt *g, WJBuf *o) {
    GT_E; LpOpt *q = g->q; uint64_t number = gt_number(g); const char *text = lp_text(q, "text"), *as = lp_text(q, "as"), *path; const int64_t line = lp_in(q, q->x, "line", 0, 1, INT32_MAX); GtTalk t; char at[41] = ""; GT_TRY(gt_path_of(g, "path", 0, &path)); if (q->rc) return q->rc;
    if (as && strcmp(as, "yes") && strcmp(as, "no") && strcmp(as, "close") && strcmp(as, "open")) return lp_bad(q, "as", "yes, no, close or open");
    if (!as && (!text || !*text)) return lp_bad(q, "text", "given");
    GT_TRY(gt_talk_read(g, number, &t, NULL)); if (as && *t.merged) return vu_fail(err, errlen, VU_E_ARG, "it is merged already");
    const GtRef *f = gt_ref(&g->s.b, t.from); if (lp_get(q, q->x, "commit")) GT_TRY(gt_at(g, "commit", at)); else if (f) gt_id(at, f->id);      /* a yes with the commit that was looked at: is there a newer one, it does not count for that */
    GT_TRY(gt_talk_add(g, &number, as ? as : "say", text, path, line, at, NULL)); vu_s(o, "{\"done\":true}"); return VU_OK;
}
typedef struct { GtInto w; GtTalk t; uint64_t number; char text[1200]; } GtAgree;
static int gts_agree(Gt *g, void *with) {
    GT_E; GtAgree *a = (GtAgree *)with; uint32_t yes, no; char why[300]; GT_TRY(gt_talk_read(g, a->number, &a->t, NULL)); if (!gt_may(g, &a->t, &yes, &no, why, sizeof why)) return vu_fail(err, errlen, VU_E_PERM, "proposal %llu cannot be merged: %s", VU_U(a->number), why);
    a->w.into = a->t.into; a->w.what = a->t.from; gt_id(a->w.theirs, gt_ref(&g->s.b, a->t.from)->id); snprintf(a->text, sizeof a->text, "%s\n\nProposal %llu: %s into %s", a->t.title, VU_U(a->number), a->t.from, a->t.into);
    if (!(a->w.text = gt_message(g, a->text))) return g->q->rc;
    return gt_into(g, &a->w);
}
static int gtj_agree(Gt *g, WJBuf *o) {
    GT_E; GtAgree a; memset(&a, 0, sizeof a); a.number = gt_number(g); if (g->q->rc) return g->q->rc;
    GT_TRY(gt_steady(g, gts_agree, &a)); if (g->conflict) return gt_into_done(g, &a.w, o);
    if (a.w.nothing) return vu_fail(err, errlen, VU_E_ARG, "%s has everything of %s already", a.t.into, a.t.from);
    char *const e = g->err; char no[300]; const size_t el = g->errlen; g->err = no; g->errlen = sizeof no; const int rc = gt_talk_add(g, &a.number, "merged", NULL, NULL, 0, a.w.out, NULL); g->err = e; g->errlen = el;      /* the merge stands, whatever becomes of the note */
    gt_fresh_after(g, a.w.into); gt_answer(o, a.w.out, 0); if (rc) { o->n--; gt_key(o, "note", no); vu_s(o, "}"); }
    return VU_OK;
}

/* ================================================================ cleaning up */

typedef struct { const char **had; uint32_t nhad; } GtOld;
static int gts_clean(Gt *g, void *with) {
    GtOld *old = (GtOld *)with; WJBuf list = {NULL, 0, 0}; old->had = g->s.pack; old->nhad = g->s.npack; gt_tips(g, &list, ""); wjb_put(&list, "", 1); int rc = gt_pack(g, (const char *)list.p, 1); free(list.p);
    if (rc || (g->s.npack == old->nhad && !strcmp(g->s.pack[0], old->had[0]))) return rc;      /* nothing to do */
    return gt_store(g);
}
typedef struct { Gt *g; const char **p; uint32_t n; int64_t before; } GtLeft;
static int gt_left(void *who, const VfsEntry *e) { GtLeft *l = (GtLeft *)who; if (e->kind == VFS_FILE && e->mtime < l->before) { l->p = (const char **)edit_xrealloc((void *)l->p, (l->n + 1) * sizeof *l->p); l->p[l->n++] = gt_keep(l->g, e->name, e->name_len); } return 0; }
static int gtj_clean(Gt *g, WJBuf *o) {
    GT_E; GtOld old; char no[200]; const uint32_t was = g->s.npack; uint32_t gone = 0; GT_TRY(gt_steady(g, gts_clean, &old));
    for (uint32_t k = 0; k < old.nhad; k++) { int in = 0; for (uint32_t i = 0; i < g->s.npack && !in; i++) in = !strcmp(g->s.pack[i], old.had[k]); char t[70]; snprintf(t, sizeof t, "packs/%s.pack", old.had[k]); if (!in && !vfs_remove(g->v, gt_in(g, g->store, t), no, sizeof no)) gone++; }
    /* what programs left that were ended: only when it is older than a day, for somebody may be storing a pack right now that no state names yet */
    static const char *const part[] = {"packs", "state"}; for (int p = 0; p < 2; p++) {
        GtLeft l = {g, NULL, 0, (vu_now_ms() - 86400000ll) * 1000000}; const char *dir = gt_in(g, g->store, part[p]); const int rc = vfs_list(g->v, dir, NULL, gt_left, &l, err, errlen); if (rc) { free((void *)l.p); return rc; }
        for (uint32_t k = 0; k < l.n; k++) { int in = p && strncmp(l.p[k], "tmp-", 4); for (uint32_t i = 0; !p && i < g->s.npack && !in; i++) in = !strncmp(l.p[k], g->s.pack[i], 45); if (!in && !vfs_remove(g->v, gt_in(g, dir, l.p[k]), no, sizeof no)) gone++; }
        free((void *)l.p);
    }
    vu_f(o, "{\"packs\":%u,\"were\":%u,\"gone\":%u}", g->s.npack, was, gone); return VU_OK;
}

/* ================================================================ the way in */

enum { GT_CHANGES = 1 /* has "by" */, GT_BEGINS = 2 /* there is no state yet */ };
static const struct { const char *name, *with; int how; int (*does)(Gt *g, WJBuf *o); } gt_job[] = {
    {"make", " main text by ", GT_CHANGES | GT_BEGINS, gtj_make}, {"take", " from text by ", GT_CHANGES | GT_BEGINS, gtj_take}, {"give", " to replace ", 0, gtj_give}, {"info", " ", 0, gtj_info}, {"log", " at path author find skip most ", 0, gtj_log}, {"show", " commit ", 0, gtj_show},
    {"diff", " from to path most ", 0, gtj_diff}, {"changed", " desk ", 0, gtj_changed}, {"files", " at path ", 0, gtj_files}, {"read", " at path most ", 0, gtj_read}, {"blame", " at path ", 0, gtj_blame}, {"find", " at text path case most ", 0, gtj_find}, {"blob", " id most ", 0, gtj_blob},
    {"save", " desk text by solved ", GT_CHANGES, gtj_save}, {"write", " branch seen changes text by solved ", GT_CHANGES, gtj_write}, {"merge", " from into text by solved ", GT_CHANGES, gtj_merge}, {"back", " commit into text by solved ", GT_CHANGES, gtj_back},
    {"branch", " name at drop to anyway ", 0, gtj_branch}, {"main", " name ", 0, gtj_main}, {"guard", " name yes ", 0, gtj_guard}, {"tag", " name at drop ", 0, gtj_tag}, {"desk", " path branch drop ", 0, gtj_desk}, {"fresh", " desk ", 0, gtj_fresh},
    {"propose", " from into title text by ", GT_CHANGES, gtj_propose}, {"talks", " closed skip most ", 0, gtj_talks}, {"talk", " number ", 0, gtj_talk}, {"say", " number text as path line commit by ", GT_CHANGES, gtj_say}, {"agree", " number text by solved ", GT_CHANGES, gtj_agree}, {"clean", " ", 0, gtj_clean}};
#define GT_JOBS (sizeof gt_job / sizeof *gt_job)

static int gt_do(Vfs *v, LpOpt *q, size_t job, WJBuf *out, char *err, size_t errlen) {
    Gt g; const char *folder = lp_text(q, "folder"); const int64_t limit = lp_in(q, q->x, "limit_s", 600, 1, 86400); const WJNode *k = lp_get(q, q->x, "keep"); int rc = q->rc; if (rc) return rc;
    if (!v) return vu_fail(err, errlen, VU_E_ARG, "no file system is open");
    if (!folder || (strcmp(folder, "/") && (*folder != '/' || !gt_path_ok(folder + 1)))) return lp_bad(q, "folder", "a whole path in the file system");
    if (k && k->t != WJ_TRUE && k->t != WJ_FALSE) return lp_bad(q, "keep", "true or false");
    memset(&g, 0, sizeof g); g.v = v; g.q = q; g.keep = &q->keep; g.err = err; g.errlen = errlen; g.limit_ms = (uint64_t)limit * 1000; g.start = sys_mono_ms(); g.folder = folder; g.store = gt_in(&g, folder, ".vgit");
    if (gt_job[job].how & GT_CHANGES) rc = gt_who(&g);
    if (!rc) rc = xtn_use(&gt_kind, &g.prog, err, errlen);
    if (!rc) rc = xtn_enter(&g.room, err, errlen);
    if (!rc && !(gt_job[job].how & GT_BEGINS)) rc = gt_open(&g);
    if (!rc) rc = gt_job[job].does(&g, out);
    if (g.repo && k && k->t == WJ_FALSE) xtn_clear(g.repo, 0);
    xtn_leave(&g.room); w5b_keep_free(&g.rows); free(g.prog); free(g.home); free(g.repo); free(g.conf.p); return rc;
}
/* after `on`: is it new enough? */
static int gt_new_enough(WJBuf *o, uint64_t from, char *err, size_t errlen) {
    WJDoc d; wj_init(&d); const int64_t x = wj_parse(&d, o->p + from, o->n - from); char *s = xtn_text(&d, ov_get(&d, x, "version")), no[200]; const char *t = s ? strstr(s, "git version ") : NULL; unsigned a = 0, b = 0; const int ok = t && sscanf(t + 12, "%u.%u", &a, &b) == 2 && (a > 2 || (a == 2 && b >= 40)); free(s); wj_free(&d);
    if (ok) return VU_OK;
    (void)xtn_choose(&gt_kind, NULL, no, sizeof no); return vu_fail(err, errlen, VU_E_UNSUPPORTED, "Git 2.40 or newer is needed, this is %u.%u", a, b);
}
int vcol_git(Vfs *v, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; if (!ask || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    WJBuf all = {NULL, 0, 0}; vu_s(&all, " do folder keep limit_s "); for (size_t k = 0; k < GT_JOBS; k++) vu_s(&all, gt_job[k].with + 1); wjb_put(&all, "", 1);
    LpOpt q; const uint64_t had = out->n; int did = 0, rc = lp_open(&q, ask, n, (const char *)all.p, err, errlen); const char *what = rc ? NULL : lp_text(&q, "do"); size_t k = 0;
    if (!rc && !(rc = q.rc)) {
        if (what && (!strcmp(what, "state") || !strcmp(what, "on") || !strcmp(what, "off"))) { rc = xtn_switch(&gt_kind, &q, what, "--version", out, &did); if (!rc && !strcmp(what, "on")) rc = gt_new_enough(out, had, err, errlen); }
        if (!did) {
            while (what && k < GT_JOBS && strcmp(what, gt_job[k].name)) k++;
            if (!what || k == GT_JOBS) rc = lp_bad(&q, "do", "one of the words in git.h"); else { char *with = vu_join(" do folder keep limit_s", gt_job[k].with); if (!(rc = lp_known(&q, q.x, with))) rc = gt_do(v, &q, k, out, err, errlen); free(with); }
        }
    }
    if (rc) out->n = had;
    lp_close(&q); free(all.p); return rc;
}
