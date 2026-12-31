/* git.c: see git.h. Part of vcol.c, through ../external.c
 *
 * Git never sees a work folder: a state of the folder goes to it as a stream (fast-import), and comes back as differences of two trees. So nothing that lies in the folder, a .git with settings and hooks for example, is used by
 * it. The names of branches stand only in the state in the .vcol; the private copy knows objects by their ids alone, and several programs can use it at the same time. */

#define GT_NONE "0000000000000000000000000000000000000000"
#define GT_EMPTY "4b825dc642cb6eb9a060e54bf8d69288fbee4904"            /* the tree without files, which every Git knows */
#define GT_STATES 50u                                                 /* so many older states stay */
#define GT_BY 200u                                                    /* letters of a name or address */
#define GT_OLD_MS (sys_setting_num("versions.copiesDays", 30) * 86400000ll)                                   /* a private copy that nobody used goes after so long */
#ifdef _WIN32
#define GT_NOTHING "NUL"
#else
#define GT_NOTHING "/dev/null"
#endif
static const char *const gt_files[] = {"git", NULL};
static const XtnKind gt_kind = {"git", "Git", "https://git-scm.com", gt_files, "git version", NULL};

typedef struct { const char *name; char id[41]; uint32_t yes; } GtRef;
typedef struct { GtRef *p; uint32_t n; } GtRefs;
typedef struct { const char *path, *branch; char shows[41], next[41]; } GtDesk;      /* path "": the folder itself. shows "": nothing yet. next: what is just being laid there */
typedef struct { uint64_t no; char id[17]; const char *main; GtRefs b, t; GtDesk *desk; uint32_t ndesk; const char **pack; uint32_t npack; } GtState;
typedef struct { const char *path, *from; char what, a[41], b[41]; uint32_t ma, mb; int64_t add, del; } GtChange;      /* add -1: no text */
typedef struct { GtChange *p; uint32_t n; } GtChanges;
typedef struct { const char *path; uint32_t mode; uint64_t size; const uint8_t *target; uint32_t ntarget; } GtFile;
typedef struct {
    Vfs *v; LpOpt *q; W5Keep *keep; W5Keep rows /* arrays; `keep` is only for texts, which are wiped as such at the end */; const char *folder, *store; char *prog, *home, *repo; XtnRoom room; GtState s; uint64_t limit_ms, start; uint32_t temps; int conflict, plain /* the next run: no --literal-pathspecs, which check-ignore does not take */;
    char by[GT_BY + 1], mail[GT_BY + 1]; WJBuf conf; char *err; size_t errlen;
} Gt;
#define GT_E char *const err = g->err; const size_t errlen = g->errlen; (void)err; (void)errlen
#define GT_TRY(x) do { const int rc_ = (x); if (rc_) return rc_; } while (0)

static const char *gt_keep(Gt *g, const char *s, size_t n) { return (const char *)edit_kept(g->keep, vu_dup(s, n)); }
static void gt_id(char to[41], const char *s) { snprintf(to, 41, "%.40s", s); }
static int gt_hex(const char *s, size_t n) { for (size_t k = 0; k < n; k++) if (!((s[k] >= '0' && s[k] <= '9') || (s[k] >= 'a' && s[k] <= 'f'))) return 0; return 1; }
static int gt_is_id(const char *s) { return strlen(s) == 40 && gt_hex(s, 40); }
static const char *gt_in(Gt *g, const char *dir, const char *name) {  /* a path in the file system */
    if (!*name) return dir;
    WJBuf b = {NULL, 0, 0}; if (strcmp(dir, "/")) vu_s(&b, dir); vu_s(&b, "/"); vu_s(&b, name); const char *o = gt_keep(g, (const char *)b.p, (size_t)b.n); free(b.p); return o;
}
static const char *gt_temp(Gt *g) { char t[24]; snprintf(t, sizeof t, "f%u", ++g->temps); return (const char *)edit_kept(g->keep, xtn_at(&g->room, "in", t)); }
static void gt_quote(WJBuf *o, const uint8_t *p, uint64_t n) {        /* what is no UTF-8 becomes U+FFFD */
    if (wj_utf8(p, n)) { wj_quote(p, n, 0, o); return; }
    WJBuf t = {NULL, 0, 0};
    for (uint64_t k = 0; k < n;) { uint64_t l = p[k] < 0x80 ? 1 : p[k] < 0xE0 ? 2 : p[k] < 0xF0 ? 3 : 4; if (k + l <= n && wj_utf8(p + k, l)) { wjb_put(&t, p + k, l); k += l; } else { vu_s(&t, "\xEF\xBF\xBD"); k++; } }
    wj_quote(t.p, t.n, 0, o); free(t.p);
}
static void gt_key(WJBuf *o, const char *key, const char *s) { vu_f(o, ",\"%s\":", key); if (s) gt_quote(o, (const uint8_t *)s, strlen(s)); else vu_s(o, "null"); }

/* ================================================================ running it */

static void gt_begin(Gt *g, XtnArgs *a) {
    memset(a, 0, sizeof *a); xtn_arg(a, g->prog); xtn_args(a, (const char *const[]){"--no-pager", "--no-replace-objects", "--no-optional-locks", g->plain ? NULL : "--literal-pathspecs", NULL}); g->plain = 0;
    if (g->repo) xtn_mine(a, vu_join("--git-dir=", xtn_plain(g->repo)));
    /* there is no setting but these: files of settings are switched off by the environment, the private copy is made here, and what is said here stands above it */
    static const char *const set[] = {"core.hooksPath=" GT_NOTHING, "core.fsmonitor=false", "core.attributesFile=" GT_NOTHING, "core.quotePath=false", "core.autocrlf=false", "core.safecrlf=false", "core.logAllRefUpdates=false", "protocol.allow=never", "protocol.file.allow=always",
        "transfer.fsckObjects=true", "gc.auto=0", "maintenance.auto=false", "commit.gpgSign=false", "tag.gpgSign=false", "log.showSignature=false", "submodule.recurse=false", "fetch.recurseSubmodules=false", "diff.renames=true", "i18n.commitEncoding=UTF-8", "i18n.logOutputEncoding=UTF-8", "fastimport.unpackLimit=0", NULL};
    for (int k = 0; set[k]; k++) { xtn_arg(a, "-c"); xtn_arg(a, set[k]); }
}
static int gt_end(Gt *g, XtnArgs *a, const char *in, int (*heard)(void *, const uint8_t *, size_t), void *ctx, int most, int *code, int *enough) {
    GT_E; const char *more[16]; size_t n = 0; char *own[6]; const char *name = g->by[0] ? g->by : "vcol", *mail = g->mail[0] ? g->mail : "vcol"; char *f = xtn_at(&g->room, "tmp", "index"); XtnRun w; memset(&w, 0, sizeof w);
    static const char *const set[] = {"GIT_CONFIG_NOSYSTEM=1", "GIT_CONFIG_GLOBAL=" GT_NOTHING, "GIT_ATTR_NOSYSTEM=1", "GIT_TERMINAL_PROMPT=0", "GIT_ALLOW_PROTOCOL=file", "GIT_NO_LAZY_FETCH=1", NULL};
    for (; set[n]; n++) more[n] = set[n];
    own[0] = vu_join("GIT_AUTHOR_NAME=", name); own[1] = vu_join("GIT_COMMITTER_NAME=", name); own[2] = vu_join("GIT_AUTHOR_EMAIL=", mail); own[3] = vu_join("GIT_COMMITTER_EMAIL=", mail); own[4] = vu_join("GIT_INDEX_FILE=", xtn_plain(f)); free(f);
    for (int k = 0; k < 5; k++) more[n++] = own[k];
    more[n] = NULL; const uint64_t gone = sys_mono_ms() - g->start; w.in = in; w.heard = heard; w.ctx = ctx; w.limit_ms = gone >= g->limit_ms ? 1 : g->limit_ms - gone;      /* all runs of one call together */
    const int rc = vxt_run(&g->room, "Git", a->v, more, &w, most, code, enough, err, errlen); for (int k = 0; k < 5; k++) free(own[k]);
    xtn_args_free(a); return rc;
}
static int gt_run(Gt *g, const char *in, WJBuf *out, int most, int *code, const char *const *args) { XtnArgs a; gt_begin(g, &a); xtn_args(&a, args); return gt_end(g, &a, in, out ? xtn_into : NULL, out, most, code, NULL); }
#define GT_ARGS(...) (const char *const[]){__VA_ARGS__, NULL}
/* one line that it answers */
static int gt_line(Gt *g, const char *in, const char **line, const char *const *args) {
    WJBuf b = {NULL, 0, 0}; const int rc = gt_run(g, in, &b, 0, NULL, args); if (!rc) { uint64_t n = 0; while (n < b.n && b.p[n] != '\n' && b.p[n]) n++; *line = gt_keep(g, b.p ? (const char *)b.p : "", (size_t)n); }
    free(b.p); return rc;
}
static int gt_line_id(Gt *g, const char *in, char id[41], const char *const *args) { GT_E; const char *l = NULL; GT_TRY(gt_line(g, in, &l, args)); if (!gt_is_id(l)) return vu_fail(err, errlen, VU_E_DATA, "Git said something else than was expected: %.60s", l); gt_id(id, l); return VU_OK; }
static int gt_write_temp(Gt *g, const void *p, uint64_t n, const char **path) { GT_E; *path = gt_temp(g); return vu_put_file(*path, p, n, VU_CREATE, 0, err, errlen); }

/* ================================================================ in the file system */

static int gt_get(Gt *g, const char *path, uint64_t most, WJBuf *o) {
    GT_E; VfsEntry e; GT_TRY(vfs_stat(g->v, path, &e, err, errlen)); if (e.kind != VFS_FILE) return vu_fail(err, errlen, VU_E_DATA, "%s: this is no file", path);
    if (e.size > most) return vu_fail(err, errlen, VU_E_LIMIT, "%s: %llu bytes are more than fit here", path, VU_U(e.size));
    uint8_t *p = (uint8_t *)edit_xmalloc((size_t)e.size + 1); uint64_t got = 0; const int rc = vfs_read(g->v, path, 0, p, e.size, &got, err, errlen); if (!rc) wjb_put(o, p, got);
    free(p); return rc;
}
/* a file DIR/N.json that is not there yet, whole or not at all. VU_E_EXISTS: somebody else has it */
static const char *gt_numbered(Gt *g, const char *dir, uint64_t no) { char t[32]; snprintf(t, sizeof t, "%010llu.json", VU_U(no)); return gt_in(g, dir, t); }
static int gt_new(Gt *g, const char *dir, const char *name, const WJBuf *b) {
    GT_E; char t[40], drop[200]; snprintf(t, sizeof t, "tmp-%s", g->room.id); const char *tmp = gt_in(g, dir, t); int rc = vfs_put(g->v, tmp, b->p, b->n, err, errlen);
    if (!rc && (rc = vfs_move(g->v, tmp, name, 0, err, errlen))) (void)vfs_remove(g->v, tmp, drop, sizeof drop);
    return rc;
}
typedef struct { uint64_t *p; uint32_t n; } GtNumbers;
static int gt_number_of(void *who, const VfsEntry *e) {
    GtNumbers *l = (GtNumbers *)who; uint64_t x = 0; uint32_t k = 0; while (k < e->name_len && e->name[k] >= '0' && e->name[k] <= '9') x = x * 10 + (uint64_t)(e->name[k++] - '0');
    if (k == 10 && (k == e->name_len || e->name[k] == '.')) { l->p = (uint64_t *)edit_xrealloc(l->p, (l->n + 1) * sizeof *l->p); l->p[l->n++] = x; }      /* ten digits: they are in their order */
    return 0;
}
static int gt_numbers(Gt *g, const char *dir, GtNumbers *l) { GT_E; memset(l, 0, sizeof *l); const int rc = vfs_list(g->v, dir, NULL, gt_number_of, l, err, errlen); if (rc) { free(l->p); memset(l, 0, sizeof *l); } return rc; }

/* ---- the state */
static GtRef *gt_ref(const GtRefs *r, const char *name) { for (uint32_t k = 0; k < r->n; k++) if (!strcmp(r->p[k].name, name)) return &r->p[k]; return NULL; }
static GtRef *gt_ref_add(Gt *g, GtRefs *r, const char *name, const char *id) {
    GtRef *p = (GtRef *)edit_kept(&g->rows, edit_xmalloc((r->n + 1) * sizeof *p)); if (r->n) memcpy(p, r->p, r->n * sizeof *p);
    r->p = p; p += r->n++; memset(p, 0, sizeof *p); p->name = gt_keep(g, name, strlen(name)); gt_id(p->id, id); return p;
}
static void gt_ref_drop(GtRefs *r, const char *name) { GtRef *p = gt_ref(r, name); if (p) { memmove(p, p + 1, (size_t)(r->p + r->n - p - 1) * sizeof *p); r->n--; } }
static GtDesk *gt_desk_add(Gt *g, const char *path, const char *branch) {
    GtState *s = &g->s; GtDesk *p = (GtDesk *)edit_kept(&g->rows, edit_xmalloc((s->ndesk + 1) * sizeof *p)); if (s->ndesk) memcpy(p, s->desk, s->ndesk * sizeof *p);
    s->desk = p; p += s->ndesk++; memset(p, 0, sizeof *p); p->path = gt_keep(g, path, strlen(path)); p->branch = gt_keep(g, branch, strlen(branch)); return p;
}
static void gt_pack_add(Gt *g, const char *name) {
    GtState *s = &g->s; for (uint32_t k = 0; k < s->npack; k++) if (!strcmp(s->pack[k], name)) return;
    const char **p = (const char **)edit_kept(&g->rows, edit_xmalloc((s->npack + 1) * sizeof *p)); if (s->npack) memcpy(p, s->pack, s->npack * sizeof *p);
    s->pack = p; p[s->npack++] = gt_keep(g, name, strlen(name));
}
static void gt_dump_refs(WJBuf *o, const GtRefs *r) { for (uint32_t k = 0; k < r->n; k++) { vu_s(o, k ? ",{\"name\":" : "{\"name\":"); vu_q(o, r->p[k].name); vu_f(o, ",\"commit\":\"%s\"", r->p[k].id); if (r->p[k].yes) vu_f(o, ",\"yes\":%u", r->p[k].yes); vu_s(o, "}"); } }
static int gt_store(Gt *g) {                                          /* the next state. VU_E_CONFLICT: there is one already */
    GT_E; const GtState *s = &g->s; WJBuf o = {NULL, 0, 0}; vu_f(&o, "{\"format\":1,\"id\":\"%s\",\"main\":", s->id); vu_q(&o, s->main);
    vu_s(&o, ",\"branches\":["); gt_dump_refs(&o, &s->b); vu_s(&o, "],\"tags\":["); gt_dump_refs(&o, &s->t); vu_s(&o, "],\"desks\":[");
    for (uint32_t k = 0; k < s->ndesk; k++) { const GtDesk *d = &s->desk[k]; vu_s(&o, k ? ",{\"path\":" : "{\"path\":"); vu_q(&o, d->path); vu_s(&o, ",\"branch\":"); vu_q(&o, d->branch); vu_f(&o, ",\"shows\":\"%s\",\"next\":\"%s\"}", d->shows, d->next); }
    vu_s(&o, "],\"packs\":["); for (uint32_t k = 0; k < s->npack; k++) vu_f(&o, "%s\"%s\"", k ? "," : "", s->pack[k]);
    vu_s(&o, "]}"); const char *dir = gt_in(g, g->store, "state"); int rc = gt_new(g, dir, gt_numbered(g, dir, s->no + 1), &o); free(o.p);
    if (rc == VU_E_EXISTS) return vu_fail(err, errlen, VU_E_CONFLICT, "somebody else has changed something at the same time: look again, then once more");
    if (rc) return rc;
    if (++g->s.no > GT_STATES) { char no[200]; (void)vfs_remove(g->v, gt_numbered(g, dir, g->s.no - GT_STATES), no, sizeof no); }
    return VU_OK;
}
/* whatever stands in the file is checked: somebody else may have written it */
static int gt_name_ok(const char *s) {
    const size_t n = strlen(s); if (!n || n > 200 || *s == '-' || *s == '/' || s[n - 1] == '/' || s[n - 1] == '.' || !strcmp(s, "@") || !strcmp(s, "HEAD") || strstr(s, "..") || strstr(s, "//") || strstr(s, "@{") || strstr(s, "/.") || *s == '.') return 0;
    for (const char *p = s; *p; p++) if ((uint8_t)*p <= 32 || *p == 127 || strchr("~^:?*[\\", *p)) return 0;
    for (const char *p = strstr(s, ".lock"); p; p = strstr(p + 1, ".lock")) if (!p[5] || p[5] == '/') return 0;
    return 1;
}
static int gt_path_ok(const char *s) { size_t l = 0; if (!*s) return 0; for (;; s++, l++) { if (*s == '/' || !*s) { if (!l || (l == 1 && s[-1] == '.') || (l == 2 && s[-1] == '.' && s[-2] == '.')) return 0; if (!*s) return 1; l = (size_t)-1; } else if (*s == '\n') return 0; } }
/* a path that may stand in a commit: .vgit would lie on the history itself, .git is nobody's file */
static int gt_file_ok(const char *s) {
    if (!gt_path_ok(s)) return 0;
    for (const char *p = s; p; p = strchr(p, '/')) { if (*p == '/') p++; const size_t l = strcspn(p, "/"); if ((l == 4 && !strncasecmp(p, ".git", 4)) || (l == 5 && !strncasecmp(p, ".vgit", 5))) return 0; }
    return 1;
}
/* texts as they stand in a JSON document, with their escapes taken away */
static const char *gt_json_text(Gt *g, WJDoc *d, int64_t x, const char *key) {
    const int64_t y = ov_get(d, x, key); char *t = NULL; char no[200]; if (y < 0 || d->node[y].t != WJ_STR || port_text(d->text + d->node[y].v.s.a, d->node[y].v.s.b, &t, no, sizeof no)) return NULL;
    return (const char *)edit_kept(g->keep, t);
}
static int gt_refs_of(Gt *g, WJDoc *d, int64_t x, const char *key, GtRefs *r) {
    const int64_t l = ov_get(d, x, key); if (l < 0 || d->node[l].t != WJ_ARR) return 0;
    uint64_t c = (uint64_t)l + 1; for (uint32_t k = 0; k < d->node[l].n; k++, c = wj_next(d, c)) {
        const char *name = gt_json_text(g, d, (int64_t)c, "name"), *id = gt_json_text(g, d, (int64_t)c, "commit"); if (!name || !id || !gt_name_ok(name) || !gt_is_id(id) || gt_ref(r, name)) return 0;
        const int64_t y = ov_get(d, (int64_t)c, "yes"); gt_ref_add(g, r, name, id)->yes = y >= 0 && d->node[y].t == WJ_INT && d->node[y].v.i > 0 && d->node[y].v.i < 1000 ? (uint32_t)d->node[y].v.i : 0;
    }
    return 1;
}
static int gt_load(Gt *g) {
    GT_E; const char *dir = gt_in(g, g->store, "state"); GtNumbers l; WJBuf b = {NULL, 0, 0}; memset(&g->s, 0, sizeof g->s); int rc = gt_numbers(g, dir, &l);
    if (rc == VU_E_NOTFOUND) return vu_fail(err, errlen, VU_E_NOTFOUND, "%s has no history yet: 'make' begins one", g->folder);
    if (rc) return rc;
    if (!l.n) { free(l.p); return vu_fail(err, errlen, VU_E_NOTFOUND, "%s has no history yet: 'make' begins one", g->folder); }
    g->s.no = l.p[l.n - 1]; free(l.p); if ((rc = gt_get(g, gt_numbered(g, dir, g->s.no), 64u << 20, &b))) { free(b.p); return rc; }
    WJDoc d; wj_init(&d); const int64_t x = wj_parse(&d, b.p, b.n); int ok = x >= 0 && d.node[x].t == WJ_OBJ; GtState *s = &g->s;
    if (ok) {
        const int64_t f = ov_get(&d, x, "format"); if (f >= 0 && d.node[f].t == WJ_INT && d.node[f].v.i != 1) { wj_free(&d); free(b.p); return vu_fail(err, errlen, VU_E_UNSUPPORTED, "the history of %s was written by a newer Vcol", g->folder); }
        const char *id = gt_json_text(g, &d, x, "id"); s->main = gt_json_text(g, &d, x, "main"); ok = f >= 0 && id && strlen(id) == 16 && gt_hex(id, 16) && s->main && gt_refs_of(g, &d, x, "branches", &s->b) && gt_refs_of(g, &d, x, "tags", &s->t) && gt_ref(&s->b, s->main); if (ok) memcpy(s->id, id, 17);
        const int64_t e = ov_get(&d, x, "desks"), p = ov_get(&d, x, "packs"); ok = ok && e >= 0 && p >= 0 && d.node[e].t == WJ_ARR && d.node[p].t == WJ_ARR;
        if (ok) { uint64_t c = (uint64_t)e + 1; for (uint32_t k = 0; ok && k < d.node[e].n; k++, c = wj_next(&d, c)) {
            const char *path = gt_json_text(g, &d, (int64_t)c, "path"), *branch = gt_json_text(g, &d, (int64_t)c, "branch"), *shows = gt_json_text(g, &d, (int64_t)c, "shows"), *next = gt_json_text(g, &d, (int64_t)c, "next");
            ok = path && branch && shows && next && (!*path || (*path == '/' && gt_path_ok(path + 1))) && gt_ref(&s->b, branch) && (!*shows || gt_is_id(shows)) && (!*next || gt_is_id(next));
            if (ok) { GtDesk *w = gt_desk_add(g, path, branch); gt_id(w->shows, shows); gt_id(w->next, next); }
        } }
        if (ok) { uint64_t c = (uint64_t)p + 1; for (uint32_t k = 0; ok && k < d.node[p].n; k++, c = wj_next(&d, c)) {
            const WJNode *y = &d.node[c]; const char *t = (const char *)d.text + y->v.s.a; ok = y->t == WJ_STR && y->v.s.b == 45 && !memcmp(t, "pack-", 5) && gt_hex(t + 5, 40); if (ok) gt_pack_add(g, gt_keep(g, t, 45));
        } }
        ok = ok && s->ndesk && !*s->desk[0].path;
    }
    wj_free(&d); free(b.p); return ok ? VU_OK : vu_fail(err, errlen, VU_E_CORRUPT, "the state of %s is damaged; the one before it is in .vgit/state", g->folder);
}

/* ================================================================ the private copy */

static int gt_copy_out(Gt *g, const char *from, const char *to) {     /* a large file of the file system onto the disk */
    GT_E; VfsEntry e; GT_TRY(vfs_stat(g->v, from, &e, err, errlen)); if (e.kind != VFS_FILE) return vu_fail(err, errlen, VU_E_DATA, "%s: this is no file", from);
    const uint64_t size = e.size; const int fd = v9_open(to, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600); if (fd < 0) return VU_SYS(to);
    uint8_t *p = (uint8_t *)edit_xmalloc(4u << 20); int rc = VU_OK;
    for (uint64_t at = 0; !rc && at < size;) { uint64_t got = 0; if (!(rc = vfs_read(g->v, from, at, p, 4u << 20, &got, err, errlen))) { if (!got) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s changed while it was read", from); else if (wall(fd, p, got, at)) rc = VU_SYS(to); at += got; } }
    if (v9_close_fd(fd) && !rc) rc = VU_SYS(to);
    free(p); return rc;
}
static int gt_copy_in(Gt *g, const char *from, const char *to) {      /* and back: appears under its name when it is whole */
    GT_E; char t[40], no[200]; snprintf(t, sizeof t, "packs/tmp-%s", g->room.id); const char *tmp = gt_in(g, g->store, t); const int fd = v9_open(from, (O_RDONLY | O_CLOEXEC) | O_BINARY); if (fd < 0) return VU_SYS(from);
    V9Stat st; uint8_t *p = (uint8_t *)edit_xmalloc(16u << 20); int rc = v9_fstat(fd, &st) ? VU_SYS(from) : vfs_put(g->v, tmp, NULL, 0, err, errlen); const int made = !rc;
    for (uint64_t at = 0; !rc && at < (uint64_t)st.st_size;) {
        const int64_t k = v9_pread(fd, p, 16u << 20, at); if (k < 0 && errno == EINTR) continue;
        if (k <= 0) rc = k ? VU_SYS(from) : vu_fail(err, errlen, VU_E_CONFLICT, "%s was cut off", from); else { rc = vfs_write(g->v, tmp, at, p, (uint64_t)k, err, errlen); at += (uint64_t)k; }
    }
    v9_close_fd(fd); free(p); if (!rc) rc = vfs_move(g->v, tmp, to, 0, err, errlen);
    if (rc && made) (void)vfs_remove(g->v, tmp, no, sizeof no);
    return rc == VU_E_EXISTS ? VU_OK : rc;                            /* its name is what is in it */
}
static char *gt_pack_file(const Gt *g, const char *name, const char *end) { char *d = vu_path(g->repo, "objects"), *e = vu_path(d, "pack"), *n = vu_join(name, end), *o = vu_path(e, n); free(d); free(e); free(n); return o; }
/* a pack at `file` into the private copy, if it is what its name says and Git finds nothing wrong in it */
static int gt_pack_check(Gt *g, const char *name, const char *file) {
    GT_E; char *idx = gt_pack_file(g, name, ".idx"), *pack = gt_pack_file(g, name, ".pack"), *b = vu_join(gt_temp(g), ".idx"); const char *said = NULL;
    int rc = gt_line(g, NULL, &said, GT_ARGS("index-pack", "--strict", "--no-rev-index", "-o", xtn_plain(b), xtn_plain(file)));
    if (!rc) {
        const size_t n = strlen(said); if (n < 40 || strcmp(said + n - 40, name + 5)) rc = vu_fail(err, errlen, VU_E_CORRUPT, "packs/%s.pack: something else lies there than its name says", name);
        else if (rename(file, pack) && vu_exists(pack) != 1) rc = VU_SYS(pack); else if (rename(b, idx) && vu_exists(idx) != 1) rc = VU_SYS(idx);      /* the index last: with it the pack counts */
    }
    free(idx); free(pack); free(b); return rc;
}
static int gt_pack_here(Gt *g, const char *name) {                    /* whoever can write the .vcol could have put anything there */
    char *idx = gt_pack_file(g, name, ".idx"), *pack = gt_pack_file(g, name, ".pack"); int rc = VU_OK;
    if (vu_exists(idx) != 1 || vu_exists(pack) != 1) {
        char *a = vu_join(gt_temp(g), ".pack"), t[60]; snprintf(t, sizeof t, "packs/%s.pack", name); if (!(rc = gt_copy_out(g, gt_in(g, g->store, t), a))) rc = gt_pack_check(g, name, a);
        free(a);
    }
    free(idx); free(pack); return rc;
}
static int gt_repo(Gt *g) {
    GT_E; VfsEntry e; GT_TRY(vfs_stat(g->v, g->store, &e, err, errlen)); char *real = mde_real(g->v->file), *c = NULL, *used; uint8_t h[32]; char name[33]; WJBuf b = {NULL, 0, 0};
    vu_f(&b, "%s\n%llu\n%s", real ? real : g->v->file, VU_U(e.id), g->s.id); sha256(b.p, b.n, h); for (int k = 0; k < 16; k++) snprintf(name + 2 * k, 3, "%02x", h[k]);      /* file and folder count: with the id alone somebody could reach the copy of another folder */
    free(b.p); free(real); int rc = vos_dir(VOS_CACHE, 1, &c, err, errlen); if (rc) return rc;
    g->home = vu_path(c, "git"); free(c); if (v9_mkdir_own(g->home) && errno != EEXIST) return VU_SYS(g->home);
    char **l = NULL; const int64_t n = sys_names(g->home, &l), now = vu_now_ms();
    for (int64_t k = 0; k < n; k++) { if (strlen(l[k]) == 32 && gt_hex(l[k], 32) && strcmp(l[k], name)) { V9Stat st; char *p = vu_path(g->home, l[k]), *u = vu_path(p, "used"); if (!v9_stat(u, &st) && now - (int64_t)st.st_mtime * 1000 > GT_OLD_MS) xtn_clear(p, 0); free(p); free(u); } free(l[k]); }
    free(l); g->repo = vu_path(g->home, name); used = vu_path(g->repo, "used");
    if (vu_exists(used) != 1) {
        char *repo = g->repo; g->repo = NULL;                         /* it takes no --git-dir that is not there */
        if (v9_mkdir_own(repo) && errno != EEXIST) rc = VU_SYS(repo); else rc = gt_run(g, NULL, NULL, 0, NULL, GT_ARGS("init", "--quiet", "--bare", "--template=", "--object-format=sha1", xtn_plain(repo)));
        g->repo = repo;
    }
    if (!rc) rc = vu_put_file(used, "", 0, VU_REPLACE, 0, err, errlen);
    free(used); for (uint32_t k = 0; !rc && k < g->s.npack; k++) rc = gt_pack_here(g, g->s.pack[k]);
    return rc;
}
static int gt_open(Gt *g) {                                           /* the state, and the private copy brought up to it */
    GT_TRY(gt_load(g)); if (!g->repo) return gt_repo(g);
    for (uint32_t k = 0; k < g->s.npack; k++) GT_TRY(gt_pack_here(g, g->s.pack[k]));
    return VU_OK;
}
/* COMMIT of git.h -> its id */
static int gt_commit(Gt *g, const char *name, const char *key, char id[41]) {
    GT_E; const GtRef *r = gt_ref(&g->s.b, name); if (r) { gt_id(id, r->id); return VU_OK; }
    const size_t n = strlen(name); char t[80]; if ((r = gt_ref(&g->s.t, name))) snprintf(t, sizeof t, "%s^{commit}", r->id);
    else if (n >= 7 && n <= 40 && gt_hex(name, n)) snprintf(t, sizeof t, "%s^{commit}", name); else return lp_bad(g->q, key, "a branch, a tag or a commit");
    if (gt_line_id(g, NULL, id, GT_ARGS("rev-parse", "--verify", "--quiet", "--end-of-options", t))) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no commit %s", name);
    return VU_OK;
}
static int gt_at(Gt *g, const char *key, char id[41]) { const char *s = lp_text(g->q, key); if (g->q->rc) return g->q->rc; if (s) return gt_commit(g, s, key, id); gt_id(id, gt_ref(&g->s.b, g->s.main)->id); return VU_OK; }
static int gt_tree(Gt *g, const char *commit, char id[41]) { char t[60]; if (!*commit) { gt_id(id, GT_EMPTY); return VU_OK; } snprintf(t, sizeof t, "%s^{tree}", commit); return gt_line_id(g, NULL, id, GT_ARGS("rev-parse", "--verify", "--quiet", "--end-of-options", t)); }

/* ================================================================ what is different */

static int gt_next(const WJBuf *b, uint64_t *at, const char **s) { if (*at >= b->n) return 0; const uint8_t *e = (const uint8_t *)memchr(b->p + *at, 0, (size_t)(b->n - *at)); if (!e) return 0; *s = (const char *)b->p + *at; *at = (uint64_t)(e - b->p) + 1; return 1; }      /* up to a zero byte */
static int gt_changes(Gt *g, const char *from, const char *to, int moved, const char *path, GtChanges *l) {      /* from "": nothing */
    GT_E; WJBuf b = {NULL, 0, 0}; XtnArgs a; const char *s; uint64_t at = 0; uint32_t room = 0, k = 0; memset(l, 0, sizeof *l); char ta[41], tb[41]; GT_TRY(gt_tree(g, from, ta)); GT_TRY(gt_tree(g, to, tb));
    gt_begin(g, &a); xtn_args(&a, (const char *const[]){"diff-tree", "-r", "-z", "--raw", "--numstat", "--no-abbrev", "--no-ext-diff", "--no-textconv", moved ? "-M" : "--no-renames", ta, tb, "--", NULL}); if (path) xtn_arg(&a, path);
    int rc = gt_end(g, &a, NULL, xtn_into, &b, 0, NULL, NULL), bad = 0;
    while (!rc && !bad && at < b.n && b.p[at] == ':') {
        GtChange c; char st = 0; memset(&c, 0, sizeof c); if (!gt_next(&b, &at, &s) || sscanf(s, ":%o %o %40[0-9a-f] %40[0-9a-f] %c", &c.ma, &c.mb, c.a, c.b, &st) != 5) { bad = 1; break; }
        const char *p = NULL, *q = NULL; if (!gt_next(&b, &at, &p) || ((st == 'R' || st == 'C') && !gt_next(&b, &at, &q))) { bad = 1; break; }
        c.what = st; c.path = gt_keep(g, q ? q : p, strlen(q ? q : p)); c.from = q ? gt_keep(g, p, strlen(p)) : NULL; c.add = c.del = -1;
        if (l->n == room) { room = room ? room * 2 : 64; l->p = (GtChange *)edit_xrealloc(l->p, room * sizeof *l->p); } l->p[l->n++] = c;
    }
    while (!rc && !bad && k < l->n && gt_next(&b, &at, &s)) {         /* the numbers, in the same order */
        long long add, del; int end = 0; if (sscanf(s, "%lld\t%lld\t%n", &add, &del, &end) == 2 && end) { l->p[k].add = add; l->p[k].del = del; }
        const char *tab = strrchr(s, '\t'); if (tab && !tab[1] && (!gt_next(&b, &at, &s) || !gt_next(&b, &at, &s))) bad = 1;      /* moved: both names follow */
        k++;
    }
    free(b.p); if (bad) rc = vu_fail(err, errlen, VU_E_DATA, "Git said something else than was expected");
    if (rc) { free(l->p); memset(l, 0, sizeof *l); }
    return rc;
}
static void gt_changes_json(const GtChanges *l, WJBuf *o) {
    vu_s(o, "\"files\":["); for (uint32_t k = 0; k < l->n; k++) {
        const GtChange *c = &l->p[k]; vu_s(o, k ? ",{\"path\":" : "{\"path\":"); gt_quote(o, (const uint8_t *)c->path, strlen(c->path)); if (c->from) gt_key(o, "from", c->from);
        vu_f(o, ",\"what\":\"%s\"", c->what == 'A' ? "new" : c->what == 'D' ? "gone" : c->what == 'R' ? "moved" : c->what == 'C' ? "copied" : "changed"); if (c->add < 0) vu_s(o, ",\"add\":null,\"del\":null}"); else vu_f(o, ",\"add\":%lld,\"del\":%lld}", (long long)c->add, (long long)c->del);
    }
    vu_s(o, "]");
}

/* ================================================================ a work folder -> a commit */

typedef struct { Gt *g; GtFile *p; uint32_t n, room; const char **sub; uint32_t nsub, rsub; const char *base; int rc; } GtWalk;
static int gt_walk_one(void *who, const VfsEntry *e) {
    GtWalk *w = (GtWalk *)who; Gt *g = w->g; GT_E;
    if ((e->name_len == 4 && !memcmp(e->name, ".git", 4)) || (e->name_len == 5 && !memcmp(e->name, ".vgit", 5))) return 0;      /* Git refuses the first one, and it is not ours */
    const char *name = gt_keep(g, e->name, e->name_len); if (!e->unicode || memchr(e->name, '\n', e->name_len)) { w->rc = vu_fail(err, errlen, VU_E_DATA, "%s/%s: this name cannot be kept: it is no UTF-8, or has a line end in it", w->base, name); return 1; }
    WJBuf b = {NULL, 0, 0}; if (*w->base) { vu_s(&b, w->base); vu_s(&b, "/"); } vu_s(&b, name); const char *path = gt_keep(g, (const char *)b.p, (size_t)b.n); free(b.p);
    if (e->kind == VFS_FOLDER) { if (w->nsub == w->rsub) { w->rsub = w->rsub ? w->rsub * 2 : 32; w->sub = (const char **)edit_xrealloc(w->sub, w->rsub * sizeof *w->sub); } w->sub[w->nsub++] = path; return 0; }
    if (e->kind == VFS_FILE && e->size > VCOL_GIT_FILE) { w->rc = vu_fail(err, errlen, VU_E_LIMIT, "%s: files of more than 512 MB are not kept", path); return 1; }
    if (w->n == w->room) { w->room = w->room ? w->room * 2 : 128; w->p = (GtFile *)edit_xrealloc(w->p, w->room * sizeof *w->p); }
    GtFile *f = &w->p[w->n++]; memset(f, 0, sizeof *f); f->path = path; f->size = e->size; f->mode = e->kind == VFS_LINK ? 0120000 : vfs_perm_class(e->mode, e->perm, VFS_FILE, VFS_OWNER) & VFS_EXECUTE ? 0100755 : 0100644;
    if (e->kind == VFS_LINK) { f->target = (const uint8_t *)gt_keep(g, (const char *)e->target, e->target_len); f->ntarget = e->target_len; }
    return 0;
}
static const char *gt_desk_path(const Gt *g, const GtDesk *d) { return *d->path ? d->path : g->folder; }
static int gt_walk(Gt *g, const char *top, GtWalk *w) {               /* all files of it. Other work folders below it are none of its own */
    GT_E; memset(w, 0, sizeof *w); w->g = g; w->base = ""; int rc = vfs_list(g->v, top, NULL, gt_walk_one, w, err, errlen); if (!rc) rc = w->rc;
    for (uint32_t k = 0; !rc && k < w->nsub; k++) {
        const char *at = gt_in(g, top, w->sub[k]); int other = 0; for (uint32_t i = 0; i < g->s.ndesk && !other; i++) other = !strcmp(at, gt_desk_path(g, &g->s.desk[i]));
        if (!other) { w->base = w->sub[k]; rc = vfs_list(g->v, at, NULL, gt_walk_one, w, err, errlen); if (!rc) rc = w->rc; }
    }
    free(w->sub); w->sub = NULL; if (rc) { free(w->p); w->p = NULL; w->n = 0; }
    return rc;
}
static int gt_by_text(const void *a, const void *b) { return strcmp(*(const char *const *)a, *(const char *const *)b); }
static int gt_texts(Gt *g, const WJBuf *b, const char ***out, uint32_t *n) { uint64_t at = 0; const char *s; uint32_t room = 0; *out = NULL; *n = 0; while (gt_next(b, &at, &s)) { if (*n == room) { room = room ? room * 2 : 64; *out = (const char **)edit_xrealloc((void *)*out, room * sizeof **out); } (*out)[(*n)++] = gt_keep(g, s, strlen(s)); } if (*n) qsort((void *)*out, *n, sizeof **out, gt_by_text); return VU_OK; }
/* files that .gitignore names go out, but not those that are kept already, as Git does it */
static int gt_ignored(Gt *g, const char *top, const char *shows, GtWalk *w) {
    GT_E; char *dir = NULL; int rc = VU_OK, any = 0; WJBuf in = {NULL, 0, 0}, out = {NULL, 0, 0}, had = {NULL, 0, 0};
    for (uint32_t k = 0; !rc && k < w->n; k++) {
        const char *p = w->p[k].path, *s = strrchr(p, '/'); vu_s(&in, p); wjb_put(&in, "", 1); if (strcmp(s ? s + 1 : p, ".gitignore") || w->p[k].mode == 0120000) continue;
        if (!any++) { char t[24]; snprintf(t, sizeof t, "tree%u", ++g->temps); dir = xtn_at(&g->room, "in", t); if (v9_mkdir_own(dir)) { rc = VU_SYS(dir); break; } }
        char *at = vu_dup(dir, strlen(dir)); for (const char *a = p, *z; !rc && (z = strchr(a, '/')); a = z + 1) { char *part = vu_dup(a, (size_t)(z - a)), *next = vu_path(at, part); free(part); free(at); at = next; if (v9_mkdir_own(at) && errno != EEXIST) rc = VU_SYS(at); }
        WJBuf b = {NULL, 0, 0}; char *f = vu_path(at, ".gitignore"); if (!rc && !(rc = gt_get(g, gt_in(g, top, p), 16u << 20, &b))) rc = vu_put_file(f, b.p ? b.p : (const uint8_t *)"", b.n, VU_CREATE, 0, err, errlen);
        free(b.p); free(f); free(at);
    }
    if (!rc && any) {
        const char *f = NULL, **ig = NULL, **old = NULL; uint32_t ni = 0, no = 0, n = 0; XtnArgs a; rc = gt_write_temp(g, in.p, in.n, &f);
        if (!rc) { g->plain = 1; gt_begin(g, &a); xtn_args(&a, (const char *const[]){"-C", xtn_plain(dir), "-c", "core.bare=false", NULL}); xtn_mine(&a, vu_join("--work-tree=", xtn_plain(dir))); xtn_args(&a, (const char *const[]){"check-ignore", "--no-index", "-z", "--stdin", NULL}); rc = gt_end(g, &a, f, xtn_into, &out, 1, NULL, NULL); }      /* 1: none */
        if (!rc && out.n && *shows) rc = gt_run(g, NULL, &had, 0, NULL, GT_ARGS("ls-tree", "-r", "-z", "--name-only", "--full-tree", shows));
        if (!rc && out.n) {
            gt_texts(g, &out, &ig, &ni); gt_texts(g, &had, &old, &no);
            for (uint32_t k = 0; k < w->n; k++) { const char *p = w->p[k].path; if (!bsearch(&p, (const void *)ig, ni, sizeof *ig, gt_by_text) || (no && bsearch(&p, (const void *)old, no, sizeof *old, gt_by_text))) w->p[n++] = w->p[k]; }
            w->n = n;
        }
        free((void *)ig); free((void *)old);
    }
    free(dir); free(in.p); free(out.p); free(had.p); return rc;
}

typedef struct { int fd; uint64_t at; WJBuf b; const char *path; } GtStream;      /* what fast-import reads */
static int gt_flush(Gt *g, GtStream *s) { GT_E; if (s->b.n && wall(s->fd, s->b.p, s->b.n, s->at)) return VU_SYS(s->path); s->at += s->b.n; s->b.n = 0; return VU_OK; }
static int gt_put(Gt *g, GtStream *s) { return s->b.n >= 4u << 20 ? gt_flush(g, s) : VU_OK; }
static int gt_stream(Gt *g, GtStream *s, const char *parent, const char *text) {
    GT_E; memset(s, 0, sizeof *s); s->path = gt_temp(g); if ((s->fd = v9_open(s->path, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600)) < 0) return VU_SYS(s->path);
    const long long now = (long long)(vu_now_ms() / 1000); const char *name = g->by[0] ? g->by : "vcol", *mail = g->mail[0] ? g->mail : "vcol";
    vu_f(&s->b, "commit refs/vcol/%s\n", g->room.id); for (int k = 0; k < 2; k++) { vu_s(&s->b, k ? "committer " : "author "); vu_s(&s->b, name); vu_s(&s->b, " <"); vu_s(&s->b, mail); vu_f(&s->b, "> %lld +0000\n", now); }
    vu_f(&s->b, "data %llu\n", VU_U(strlen(text))); vu_s(&s->b, text); vu_s(&s->b, "\n"); if (*parent) vu_f(&s->b, "from %s\n", parent); return VU_OK;
}
static void gt_c_path(WJBuf *b, const char *p) { vu_s(b, "\""); for (; *p; p++) { if (*p == '"' || *p == '\\') vu_s(b, "\\"); wjb_put(b, p, 1); } vu_s(b, "\""); }      /* no line ends: they are refused before */
static void gt_stream_file(GtStream *s, uint32_t mode, const char *path, uint64_t size) { vu_f(&s->b, "M %o inline ", mode); gt_c_path(&s->b, path); vu_f(&s->b, "\ndata %llu\n", VU_U(size)); }
static int gt_stream_end(Gt *g, GtStream *s, int rc, char id[41]) {
    GT_E; char ref[40]; vu_s(&s->b, "done\n"); if (!rc) rc = gt_flush(g, s);
    if (s->fd >= 0 && v9_close_fd(s->fd) && !rc) rc = VU_SYS(s->path);
    free(s->b.p); s->b.p = NULL; snprintf(ref, sizeof ref, "refs/vcol/%s", g->room.id);
    if (!rc) rc = gt_run(g, s->path, NULL, 0, NULL, GT_ARGS("fast-import", "--quiet", "--done", "--force", "--date-format=raw"));
    (void)v9_unlink(s->path); if (!rc) rc = gt_line_id(g, NULL, id, GT_ARGS("rev-parse", "--verify", "--quiet", ref));
    if (!rc) rc = gt_run(g, NULL, NULL, 0, NULL, GT_ARGS("update-ref", "-d", ref));      /* the commit stays: only the name goes */
    return rc;
}
static int gt_snapshot(Gt *g, const char *top, const char *parent, const char *text, char id[41]) {
    GT_E; GtWalk w; GtStream s; GT_TRY(gt_walk(g, top, &w)); int rc = gt_ignored(g, top, parent, &w); if (rc) { free(w.p); return rc; }
    uint8_t *p = (uint8_t *)edit_xmalloc(4u << 20); rc = gt_stream(g, &s, parent, text); vu_s(&s.b, "deleteall\n");
    for (uint32_t k = 0; !rc && k < w.n; k++) {
        const GtFile *f = &w.p[k];
        if (f->mode == 0120000) { gt_stream_file(&s, f->mode, f->path, f->ntarget); wjb_put(&s.b, f->target, f->ntarget); }
        else {
            const char *at = gt_in(g, top, f->path); gt_stream_file(&s, f->mode, f->path, f->size);
            for (uint64_t a = 0; !rc && a < f->size;) { uint64_t got = 0; const uint64_t want = f->size - a < 4u << 20 ? f->size - a : 4u << 20; if (!(rc = vfs_read(g->v, at, a, p, want, &got, err, errlen))) { if (got != want) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s changed while it was read: once more", f->path); wjb_put(&s.b, p, got); a += got; if (!rc) rc = gt_put(g, &s); } }
        }
        vu_s(&s.b, "\n"); if (!rc) rc = gt_put(g, &s);
    }
    free(p); free(w.p); return gt_stream_end(g, &s, rc, id);
}

/* ================================================================ a commit -> a work folder */

/* `cat-file --batch`: "ID blob SIZE\n", the bytes, "\n", one after the other, in the order of the list */
typedef struct { Gt *g; const char *top; const GtChange **c; uint32_t n, at, first; int in; uint64_t size; WJBuf head, body; VfsItem *item; uint32_t nitem, ritem; uint64_t bytes; int rc; } GtLay;
static int gt_lay_flush(GtLay *l) {
    Gt *g = l->g; GT_E; for (uint32_t at = 0; !l->rc && at < l->nitem; at += VFS_MANY) l->rc = vfs_many(g->v, l->item + at, l->nitem - at < VFS_MANY ? l->nitem - at : VFS_MANY, NULL, err, errlen);
    for (uint32_t k = 0; k < l->nitem; k++) if (l->item[k].kind == VFS_FILE || l->item[k].kind == VFS_LINK) free((void *)(uintptr_t)l->item[k].p);
    l->nitem = 0; l->bytes = 0; return l->rc;
}
static void gt_item(GtLay *l, int kind, const char *path, uint8_t *p, uint64_t n, int letters) {
    if (l->nitem == l->ritem) { l->ritem = l->ritem ? l->ritem * 2 : 64; l->item = (VfsItem *)edit_xrealloc(l->item, l->ritem * sizeof *l->item); }
    VfsItem *i = &l->item[l->nitem++]; memset(i, 0, sizeof *i); i->kind = kind; i->path = path; i->p = p; i->n = n; i->letters = letters; l->bytes += n;
}
static void gt_lay_file(GtLay *l) {
    Gt *g = l->g; const GtChange *c = l->c[l->at++]; const char *path = gt_in(g, l->top, c->path); const int run = c->mb == 0100755, link = c->mb == 0120000; uint8_t *p = l->body.p; const uint64_t n = l->body.n; memset(&l->body, 0, sizeof l->body);
    if (!p) p = (uint8_t *)edit_xmalloc(1);
    for (const char *s = strchr(c->path, '/'); s; s = strchr(s + 1, '/')) gt_item(l, VFS_FOLDER, gt_in(g, l->top, gt_keep(g, c->path, (size_t)(s - c->path))), NULL, 0, -1);
    gt_item(l, link ? VFS_LINK : VFS_FILE, path, p, n, link ? -1 : run ? 0755 : 0644); if (!link) gt_item(l, 0, path, NULL, 0, run ? 0755 : 0644);
    if (l->nitem >= VFS_MANY || l->bytes >= 16u << 20) (void)gt_lay_flush(l);
}
static int gt_lay_heard(void *ctx, const uint8_t *p, size_t n) {
    GtLay *l = (GtLay *)ctx;
    while (n && !l->rc) {
        if (l->in == 0) {
            const uint8_t *e = (const uint8_t *)memchr(p, '\n', n); const size_t k = e ? (size_t)(e - p) : n; wjb_put(&l->head, p, k); p += k + (e != NULL); n -= k + (e != NULL); if (!e) break;
            wjb_put(&l->head, "", 1); unsigned long long size = 0; char id[41], kind[16]; if (l->at >= l->n || sscanf((const char *)l->head.p, "%40[0-9a-f] %15s %llu", id, kind, &size) != 3 || strcmp(kind, "blob") || strcmp(id, l->c[l->at]->b) || size > VCOL_GIT_FILE) { l->rc = VU_E_DATA; return 1; }
            l->head.n = 0; l->size = size; l->in = 1;
        } else if (l->in == 1) { const uint64_t want = l->size - l->body.n, k = want < n ? want : n; wjb_put(&l->body, p, k); p += k; n -= (size_t)k; if (l->body.n == l->size) l->in = 2; }
        else { p++; n--; l->in = 0; gt_lay_file(l); }
        if (l->in == 1 && l->body.n == l->size) l->in = 2;            /* an empty one */
    }
    return l->rc != VU_OK;
}
/* the id that Git gives to a file with this content */
static int gt_file_id(Gt *g, const char *path, const VfsEntry *e, char id[41]) {
    GT_E; const uint64_t size = e->kind == VFS_LINK ? e->target_len : e->size; char head[40]; uint8_t h[EVP_MAX_MD_SIZE]; unsigned int n = 0; int rc = VU_OK; EVP_MD_CTX *c = EVP_MD_CTX_new();
    int ok = c && EVP_DigestInit_ex(c, EVP_sha1(), NULL) == 1 && EVP_DigestUpdate(c, head, (size_t)snprintf(head, sizeof head, "blob %llu", VU_U(size)) + 1) == 1;      /* with the zero byte */
    if (ok && e->kind == VFS_LINK) ok = EVP_DigestUpdate(c, e->target, e->target_len) == 1;
    else if (ok) {
        uint8_t *p = (uint8_t *)edit_xmalloc(4u << 20); uint64_t at = 0, got = 1;
        while (!rc && ok && at < size && got) if (!(rc = vfs_read(g->v, path, at, p, 4u << 20, &got, err, errlen))) { ok = EVP_DigestUpdate(c, p, (size_t)got) == 1; at += got; }
        free(p);
    }
    if (!rc && (!ok || EVP_DigestFinal_ex(c, h, &n) != 1 || n != 20)) rc = vu_fail(err, errlen, VU_E_OTHER, "SHA-1 is not possible with this OpenSSL");
    EVP_MD_CTX_free(c); for (uint32_t k = 0; !rc && k < 20; k++) snprintf(id + 2 * k, 3, "%02x", h[k]);
    return rc;
}
/* what lies at the place of a file: 0 nothing, 1 what was laid there before, or already the new one, 2 something of somebody: it stays, and `changed` tells of it */
static int gt_lies(Gt *g, const char *top, const GtChange *c, int *is) {
    GT_E; const char *path = gt_in(g, top, c->path); VfsEntry e; char id[41]; *is = 2;
    for (uint32_t k = 0; k < g->s.ndesk; k++) { const char *d = gt_desk_path(g, &g->s.desk[k]); const size_t n = strlen(d); if (strcmp(d, top) && strlen(d) > strlen(top) && !strncmp(path, d, n) && (path[n] == '/' || !path[n])) return VU_OK; }      /* the work folder of somebody else */
    for (const char *s = strchr(c->path, '/'); s; s = strchr(s + 1, '/')) {
        const int rc = vfs_stat(g->v, gt_in(g, top, gt_keep(g, c->path, (size_t)(s - c->path))), &e, err, errlen); if (rc == VU_E_NOTFOUND) { *is = 0; return VU_OK; }
        if (rc) return rc;
        if (e.kind != VFS_FOLDER) return VU_OK;
    }
    const int rc = vfs_stat(g->v, path, &e, err, errlen); if (rc) { if (rc != VU_E_NOTFOUND) return rc; *is = 0; return VU_OK; }
    if (e.kind == VFS_FOLDER) return VU_OK;
    const int link = e.kind == VFS_LINK; GT_TRY(gt_file_id(g, path, &e, id)); if ((!strcmp(id, c->a) && link == (c->ma == 0120000)) || (!strcmp(id, c->b) && link == (c->mb == 0120000))) *is = 1;
    return VU_OK;
}
/* the files of a work folder from one state to another. It can be done again after it was broken off anywhere */
static int gt_lay(Gt *g, const char *top, const char *from, const char *to) {
    GT_E; GtChanges d; GT_TRY(gt_changes(g, from, to, 0, NULL, &d)); int rc = VU_OK, is = 0; WJBuf in = {NULL, 0, 0}; GtLay l; memset(&l, 0, sizeof l); l.g = g; l.top = top; l.c = (const GtChange **)edit_xmalloc((d.n + 1) * sizeof *l.c); char no[200];
    for (uint32_t k = 0; !rc && k < d.n; k++) if (d.p[k].what != 'D' && !gt_file_ok(d.p[k].path)) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: a file cannot have this name here", d.p[k].path);
    for (uint32_t k = 0; !rc && k < d.n; k++) {                       /* what goes makes room first */
        const GtChange *c = &d.p[k]; if (c->what != 'D' || c->ma == 0160000 || (rc = gt_lies(g, top, c, &is)) || is != 1) continue;
        rc = vfs_remove(g->v, gt_in(g, top, c->path), err, errlen); char *p = vu_dup(c->path, strlen(c->path)), *s;
        while (!rc && (s = strrchr(p, '/'))) { *s = 0; if (vfs_remove(g->v, gt_in(g, top, p), no, sizeof no)) break; }      /* folders that are empty now */
        free(p);
    }
    for (uint32_t k = 0; !rc && k < d.n; k++) {
        const GtChange *c = &d.p[k]; if (c->what == 'D' || c->mb == 0160000 || (rc = gt_lies(g, top, c, &is)) || is == 2) continue;
        if (is && (c->mb == 0120000 || c->ma == 0120000)) rc = vfs_remove(g->v, gt_in(g, top, c->path), err, errlen);      /* a link is made anew */
        l.c[l.n++] = c; vu_s(&in, c->b); vu_s(&in, "\n");
    }
    if (!rc && l.n) {
        const char *f = NULL; XtnArgs a; int enough = 0; if (!(rc = gt_write_temp(g, in.p, in.n, &f))) { gt_begin(g, &a); xtn_args(&a, (const char *const[]){"cat-file", "--batch", NULL}); rc = gt_end(g, &a, f, gt_lay_heard, &l, 0, NULL, &enough); }
        if (l.rc) rc = l.rc == VU_E_DATA && !*err ? vu_fail(err, errlen, VU_E_DATA, "Git said something else than was expected") : l.rc; else if (!rc) rc = gt_lay_flush(&l);
        if (!rc && l.at != l.n) rc = vu_fail(err, errlen, VU_E_DATA, "%u of %u files came out", l.at, l.n);
    }
    l.rc = l.rc ? l.rc : VU_E_OTHER; (void)gt_lay_flush(&l);          /* only frees what is left */
    free(in.p); free(l.head.p); free(l.body.p); free(l.item); free((void *)l.c); free(d.p); return rc;
}

/* ================================================================ from here into the .vcol */

static int gt_tips(Gt *g, WJBuf *o, const char *before) {             /* everything that the state leads to */
    const GtState *s = &g->s; for (uint32_t k = 0; k < s->b.n; k++) vu_f(o, "%s%s\n", before, s->b.p[k].id);
    for (uint32_t k = 0; k < s->t.n; k++) vu_f(o, "%s%s\n", before, s->t.p[k].id);
    for (uint32_t k = 0; k < s->ndesk; k++) { if (*s->desk[k].shows) vu_f(o, "%s%s\n", before, s->desk[k].shows); if (*s->desk[k].next) vu_f(o, "%s%s\n", before, s->desk[k].next); }
    return VU_OK;
}
static int gt_pack(Gt *g, const char *list, int all) {                /* what these commits have and the state has not yet, as a pack */
    WJBuf in = {NULL, 0, 0}; const char *f = NULL, *h = NULL; char *base = xtn_at(&g->room, "out", "pack"), name[46]; vu_s(&in, list); if (!all) gt_tips(g, &in, "^");
    int rc = gt_write_temp(g, in.p, in.n, &f); free(in.p); if (!rc) rc = gt_line(g, f, &h, GT_ARGS("pack-objects", "--quiet", "--revs", "--delta-base-offset", "--non-empty", xtn_plain(base)));
    if (!rc && gt_is_id(h)) {
        char t[60]; snprintf(name, sizeof name, "pack-%.40s", h); snprintf(t, sizeof t, "packs/%s.pack", name); char *file = vu_join(base, t + 10);      /* "-HASH.pack" */
        char *copy = vu_join(gt_temp(g), ".pack");                    /* what would be refused elsewhere must not get in: checked before it is stored */
        if (!(rc = vu_copy_as(file, copy, VU_CREATE, 0, g->err, g->errlen)) && !(rc = gt_pack_check(g, name, copy)) && !(rc = gt_copy_in(g, file, gt_in(g, g->store, t)))) { if (all) g->s.npack = 0; gt_pack_add(g, name); }
        (void)v9_unlink(file); free(file); free(copy);
    }
    free(base); return rc;
}
/* work folders of this branch get its newest state, where nothing unsaved lies. How it went with them is no error of what was done before */
static int gt_clean_desk(Gt *g, const GtDesk *d, int *clean) {
    char id[41], a[41], b[41]; GT_TRY(gt_snapshot(g, gt_desk_path(g, d), d->shows, "look", id)); GT_TRY(gt_tree(g, id, a)); GT_TRY(gt_tree(g, d->shows, b)); *clean = !strcmp(a, b); return VU_OK;
}
static int gt_fresh(Gt *g, const char *path, int must) {              /* path: of a desk, as in the state */
    GT_E; for (int turn = 0; turn < 8; turn++) {
        GtDesk *d = NULL; for (uint32_t k = 0; k < g->s.ndesk; k++) if (!strcmp(g->s.desk[k].path, path)) d = &g->s.desk[k];
        if (!d) return vu_fail(err, errlen, VU_E_NOTFOUND, "%s is no work folder", path);
        const char *tip = gt_ref(&g->s.b, d->branch)->id; int rc = VU_OK, clean = 0;
        if (*d->next) { if (!(rc = gt_lay(g, gt_desk_path(g, d), d->shows, d->next))) { gt_id(d->shows, d->next); *d->next = 0; rc = gt_store(g); } }      /* also what a program that was ended has left half done */
        else if (!strcmp(d->shows, tip)) return VU_OK;
        else if (!(rc = gt_clean_desk(g, d, &clean))) { if (!clean) return must ? vu_fail(err, errlen, VU_E_CONFLICT, "something unsaved lies in %s: save it first", gt_desk_path(g, d)) : VU_OK; gt_id(d->next, tip); rc = gt_store(g); }
        if (rc && rc != VU_E_CONFLICT) return rc;
        if (rc) GT_TRY(gt_open(g));
    }
    return vu_fail(err, errlen, VU_E_BUSY, "too much happens there at once: once more, later");
}
static int gt_fresh_all(Gt *g, const char *branch) {
    const uint32_t n = g->s.ndesk; const char **p = (const char **)edit_kept(&g->rows, edit_xmalloc((n + 1) * sizeof *p)); uint32_t m = 0; for (uint32_t k = 0; k < n; k++) if (!strcmp(g->s.desk[k].branch, branch)) p[m++] = g->s.desk[k].path;
    for (uint32_t k = 0; k < m; k++) GT_TRY(gt_fresh(g, p[k], 0));
    return VU_OK;
}

/* ================================================================ putting two states together */

static int gt_hash(Gt *g, const uint8_t *p, uint64_t n, char id[41]) { const char *f = NULL; GT_TRY(gt_write_temp(g, p ? p : (const uint8_t *)"", n, &f)); return gt_line_id(g, f, id, GT_ARGS("hash-object", "-w", "--no-filters", "--stdin")); }
static int gt_bytes_of(Gt *g, int64_t x, WJBuf *b, int *is) {         /* "text" or "base64" of an object in the question */
    LpOpt *q = g->q; const WJNode *t = lp_get(q, x, "text"), *c = lp_get(q, x, "base64"); *is = t || c; if (!*is) return VU_OK;
    if (t && c) return lp_bad(q, "base64", "allowed beside 'text'");
    const char *s = lp_node_text(q, t ? t : c, t ? "text" : "base64"); if (!s) return q->rc;
    if (t) vu_s(b, s); else if (cv_unb64((const uint8_t *)s, strlen(s), b)) return lp_bad(q, "base64", "Base64");
    return VU_OK;
}
typedef struct { const char *path; char id[3][41]; uint32_t mode[3]; } GtSplit;      /* 0: before, 1: ours, 2: theirs */
static void gt_marks(WJBuf *o, const uint8_t *p, uint64_t n, const char *a, const char *an, const char *b, const char *bn) {      /* names in place of ids behind the marks */
    WJBuf t = {NULL, 0, 0}; for (uint64_t k = 0; k < n;) { if ((!k || p[k - 1] == '\n') && n - k >= 48 && (!memcmp(p + k, "<<<<<<< ", 8) || !memcmp(p + k, ">>>>>>> ", 8)) && (!memcmp(p + k + 8, a, 40) || !memcmp(p + k + 8, b, 40))) { wjb_put(&t, p + k, 8); vu_s(&t, !memcmp(p + k + 8, a, 40) ? an : bn); k += 48; } else wjb_put(&t, p + k++, 1); }
    gt_quote(o, t.p ? t.p : (const uint8_t *)"", t.n); free(t.p);
}
/* -> a tree. There are conflicts without an answer: g->conflict 1, and g->conf says which */
static int gt_join(Gt *g, const char *base, const char *ours, const char *theirs, const char *on, const char *tn, char tree[41]) {
    GT_E; LpOpt *q = g->q; WJBuf b = {NULL, 0, 0}, in = {NULL, 0, 0}; GtSplit *l = NULL; uint32_t n = 0, open = 0; int code = 0, rc; XtnArgs a; const char *s; uint64_t at = 0; g->conflict = 0;
    gt_begin(g, &a); xtn_args(&a, (const char *const[]){"merge-tree", "--write-tree", "-z", "--no-messages", "--allow-unrelated-histories", NULL}); if (base) xtn_mine(&a, vu_join("--merge-base=", base)); xtn_arg(&a, ours); xtn_arg(&a, theirs);
    if ((rc = gt_end(g, &a, NULL, xtn_into, &b, 1, &code, NULL))) { free(b.p); return rc; }
    if (!gt_next(&b, &at, &s) || !gt_is_id(s)) { free(b.p); return vu_fail(err, errlen, VU_E_DATA, "Git said something else than was expected"); }
    gt_id(tree, s); if (!code) { free(b.p); return VU_OK; }
    while (gt_next(&b, &at, &s) && *s) {
        uint32_t mode; char id[41]; int stage, end = 0; if (sscanf(s, "%o %40[0-9a-f] %d\t%n", &mode, id, &stage, &end) != 3 || !end || stage < 1 || stage > 3) { rc = vu_fail(err, errlen, VU_E_DATA, "Git said something else than was expected"); break; }
        if (!n || strcmp(l[n - 1].path, s + end)) { l = (GtSplit *)edit_xrealloc(l, (n + 1) * sizeof *l); memset(&l[n], 0, sizeof *l); l[n++].path = gt_keep(g, s + end, strlen(s + end)); }
        gt_id(l[n - 1].id[stage - 1], id); l[n - 1].mode[stage - 1] = mode;
    }
    const int64_t sol = ov_get(&q->d, q->x, "solved"); if (sol >= 0 && q->d.node[sol].t != WJ_ARR) rc = lp_bad(q, "solved", "a list");
    for (uint32_t k = 0; !rc && k < n; k++) {
        const GtSplit *c = &l[k]; int found = 0; uint64_t x = sol < 0 ? 0 : (uint64_t)sol + 1;
        for (uint32_t i = 0; !rc && sol >= 0 && i < q->d.node[sol].n && !found; i++, x = wj_next(&q->d, x)) {
            const WJNode *p = lp_get(q, (int64_t)x, "path"); const char *path = p ? lp_node_text(q, p, "path") : NULL; if (!path) { rc = lp_bad(q, "solved", "a list of objects with 'path'"); break; }
            if (strcmp(path, c->path)) continue;
            found = 1; const WJNode *t = lp_get(q, (int64_t)x, "take"), *dr = lp_get(q, (int64_t)x, "drop"); const char *take = t ? lp_node_text(q, t, "take") : NULL; WJBuf w = {NULL, 0, 0}; int is = 0, side = -1; rc = gt_bytes_of(g, (int64_t)x, &w, &is);
            if (take) side = !strcmp(take, "ours") ? 1 : !strcmp(take, "theirs") ? 2 : 0;
            if (!rc && (is + (take != NULL) + (dr && dr->t == WJ_TRUE) != 1 || !side)) rc = lp_bad(q, "solved", "one answer for each path: text, base64, take (ours or theirs) or drop");
            if (!rc) {
                char id[41] = ""; uint32_t mode = c->mode[1] ? c->mode[1] : c->mode[2] ? c->mode[2] : 0100644; if (is) { rc = gt_hash(g, w.p, w.n, id); if (mode == 0120000 || mode == 0160000) mode = 0100644; } else if (take && *c->id[side]) { gt_id(id, c->id[side]); mode = c->mode[side]; }
                if (*id) vu_f(&in, "%o %s\t", mode, id); else vu_s(&in, "0 " GT_NONE "\t");
                vu_s(&in, c->path); wjb_put(&in, "", 1);
            }
            free(w.p);
        }
        if (rc || found) continue;
        vu_s(&g->conf, open++ ? ",{\"path\":" : "{\"path\":"); gt_quote(&g->conf, (const uint8_t *)c->path, strlen(c->path)); static const char *const side[] = {"base", "ours", "theirs"}; for (int i = 0; i < 3; i++) gt_key(&g->conf, side[i], *c->id[i] ? c->id[i] : NULL);
        WJBuf f = {NULL, 0, 0}; char *sp = vu_join(tree, ":"), *full = vu_join(sp, c->path); int got = 0; free(sp); vu_s(&g->conf, ",\"text\":");
        rc = gt_run(g, NULL, &f, 128, &got, GT_ARGS("cat-file", "blob", full)); free(full);
        if (!rc && !got && f.n <= 4u << 20 && (!f.n || (!memchr(f.p, 0, (size_t)f.n) && wj_utf8(f.p, f.n)))) gt_marks(&g->conf, f.p, f.n, ours, on, theirs, tn); else vu_s(&g->conf, "null");
        vu_s(&g->conf, "}"); free(f.p);
    }
    g->conflict = !rc && open;
    if (!rc && !open) {
        const char *f = NULL; char *x = xtn_at(&g->room, "tmp", "index"); (void)v9_unlink(x); free(x);
        if (!(rc = gt_run(g, NULL, NULL, 0, NULL, GT_ARGS("read-tree", tree))) && !(rc = gt_write_temp(g, in.p, in.n, &f)) && !(rc = gt_run(g, f, NULL, 0, NULL, GT_ARGS("update-index", "-z", "--index-info")))) rc = gt_line_id(g, NULL, tree, GT_ARGS("write-tree"));
    }
    free(b.p); free(in.p); free(l); return rc;
}
static int gt_commit_tree(Gt *g, const char *tree, const char *p1, const char *p2, const char *text, char id[41]) {
    const char *f = NULL; XtnArgs a; WJBuf b = {NULL, 0, 0}; GT_TRY(gt_write_temp(g, text, strlen(text), &f)); gt_begin(g, &a); xtn_args(&a, (const char *const[]){"commit-tree", tree, "-p", p1, NULL}); if (p2) xtn_args(&a, (const char *const[]){"-p", p2, NULL}); xtn_args(&a, (const char *const[]){"-F", xtn_plain(f), NULL});
    int rc = gt_end(g, &a, NULL, xtn_into, &b, 0, NULL, NULL); if (!rc) { if (b.n >= 40 && gt_hex((const char *)b.p, 40)) { memcpy(id, b.p, 40); id[40] = 0; } else rc = vu_fail(g->err, g->errlen, VU_E_DATA, "Git said something else than was expected"); }
    free(b.p); return rc;
}
static int gt_is_above(Gt *g, const char *old, const char *now, int *yes) { int code = 0; GT_TRY(gt_run(g, NULL, NULL, 1, &code, GT_ARGS("merge-base", "--is-ancestor", old, now))); *yes = !code; return VU_OK; }
static int gt_conflicts(Gt *g, const char *onto, WJBuf *o) { vu_s(o, "{\"conflicts\":["); wjb_put(o, g->conf.p, g->conf.n); vu_f(o, "],\"onto\":\"%s\"}", onto); g->conf.n = 0; return VU_OK; }
/* the commit `id`, made on `base`, onto a branch that may have gone on. It is stored; *out: what the branch is now. g->conflict 1: nothing was changed */
static int gt_onto(Gt *g, const char *branch, const char *base, const char *id, char out[41]) {
    GT_E; for (int turn = 0; turn < 5; turn++) {
        GtRef *r = gt_ref(&g->s.b, branch); char tip[41], tree[41], list[42]; if (!r) return vu_fail(err, errlen, VU_E_NOTFOUND, "the branch %s is gone", branch);
        gt_id(tip, r->id); gt_id(out, id); if (strcmp(tip, base)) { char text[300]; GT_TRY(gt_join(g, NULL, tip, id, branch, "yours", tree)); if (g->conflict) return VU_OK; snprintf(text, sizeof text, "Two changes at %s put together", branch); GT_TRY(gt_commit_tree(g, tree, tip, id, text, out)); }
        snprintf(list, sizeof list, "%s\n", out); GT_TRY(gt_pack(g, list, 0)); gt_id(r->id, out); const int rc = gt_store(g); if (rc != VU_E_CONFLICT) return rc;
        GT_TRY(gt_open(g));
    }
    return vu_fail(err, errlen, VU_E_BUSY, "too much happens there at once: once more, later");
}
static int gt_free(Gt *g, const char *branch) { GT_E; const GtRef *r = gt_ref(&g->s.b, branch); if (!r) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no branch %s", branch); return r->yes ? vu_fail(err, errlen, VU_E_PERM, "into %s only by a proposal that %u agreed to: use another branch, then 'propose'", branch, r->yes) : VU_OK; }
static const char *gt_message(Gt *g, const char *none) { const char *t = lp_text(g->q, "text"); if (g->q->rc) return NULL; if (t && *t) return t; if (none) return none; lp_bad(g->q, "text", "given: what was done, and why"); return NULL; }
static int gt_who(Gt *g) {                                            /* "by" */
    LpOpt *q = g->q; const int64_t x = ov_get(&q->d, q->x, "by"); if (x < 0 || q->d.node[x].t != WJ_OBJ) return lp_bad(q, "by", "given: {\"name\":..,\"mail\":..}");
    static const char *const key[] = {"name", "mail"}; char *const to[] = {g->by, g->mail};
    for (int k = 0; k < 2; k++) { const WJNode *t = lp_get(q, x, key[k]); const char *s = t ? lp_node_text(q, t, key[k]) : NULL; if (q->rc) return q->rc; if ((!s || !*s) && !k) return lp_bad(q, "by", "given with a name"); if (s && strlen(s) > GT_BY) return lp_bad(q, key[k], "shorter"); if (s) for (const char *p = s; *p; p++) if ((uint8_t)*p < 32 || *p == 127 || *p == '<' || *p == '>') return lp_bad(q, key[k], "without < > and line ends"); snprintf(to[k], GT_BY + 1, "%s", s ? s : ""); }
    return VU_OK;
}
#include "jobs.c"
