/* plan.c: what a folder needs, what of it is there, and fetching the rest. Part of code.c
 *
 * Nothing is fetched but what stands in code.yaml with its SHA-256, and the libraries of the lists of the code with their versions and hashes; and only when somebody says the number of a plan that has shown it. */
static int lgx_python(Lgx *l, const char *file, const char **lock) {  /* requirements.lock beside requirements.txt; or the list itself, when it has hashes */
    WJBuf b = {NULL, 0, 0}; char *a = vu_dup(file, strlen(file) - 4), *c = vu_join(a, ".lock"); free(a); *lock = lgx_own(l, c); if (lgx_file(&l->now, *lock)) return VU_OK;
    if (!lgx_file(&l->now, file)) { *lock = NULL; return VU_OK; }
    GT_TRY(lgx_get(l, file, 16u << 20, &b)); if (strstr((const char *)b.p, "--hash=sha256:")) *lock = file; else *lock = NULL;
    free(b.p); return VU_OK;
}
static int lgx_lock_of(Lgx *l, const LgxList *w, const char **lock) { /* NULL: there is none */
    if (w->lang == LL_PYTHON) return lgx_python(l, w->file, lock);
    const char *b = lgx_base(w->file); char *d = vu_dup(w->file, (size_t)(b - w->file)), *c = vu_join(d, lgx_lang[w->lang].lock); free(d); *lock = lgx_own(l, c); if (!lgx_file(&l->now, *lock)) *lock = NULL;
    if (!*lock && w->lang == LL_GO && lgx_file(&l->now, w->file)) { WJBuf t = {NULL, 0, 0}; GT_TRY(lgx_get(l, w->file, 16u << 20, &t)); if (!strstr((const char *)t.p, "require")) *lock = w->file; free(t.p); }      /* it needs none */
    return VU_OK;
}
static const char *lgx_dir_of(Lgx *l, const char *rel) { const char *b = lgx_base(rel); return b == rel ? "" : lgx_keep(l, rel, (size_t)(b - rel - 1)); }
/* the command that gets the libraries of one list. For showing and for running */
static int lgx_fetch_words(Lgx *l, const LgxList *w, const char *lock, XtnArgs *a, const char **in) {
    LX_E; int t = -1; memset(a, 0, sizeof *a); GT_TRY(lgx_need(l, w->lang, &t)); const char *src = l->src, *libs = l->libs; *in = libs;
    if (w->lang == LL_PYTHON) {
        xtn_args(a, (const char *const[]){l->t[t].path, "-I", "-m", "pip", "install", "--require-hashes", "--only-binary", ":all:", "--no-cache-dir", "--no-input", "--progress-bar", "off", "--no-warn-script-location", "--upgrade", "--target", NULL}); xtn_mine(a, vu_path(libs, "python")); xtn_arg(a, "-r"); xtn_mine(a, vu_path(src, lock));
    } else if (w->lang == LL_RUST) {                                  /* not from the folder itself: there could lie settings that name programs to run */
        const char *cargo = lgx_beside(l, t, "cargo"); if (!cargo) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no cargo beside %s", l->t[t].path); xtn_args(a, (const char *const[]){cargo, "fetch", "--locked", "--manifest-path", NULL}); xtn_mine(a, vu_path(src, w->file));
    } else if (w->lang == LL_GO) { xtn_args(a, (const char *const[]){l->t[t].path, "mod", "download", NULL}); *in = lgx_at(l, src, lgx_dir_of(l, w->file)); }
    else { const char *npm = lgx_npm(l, "npm-cli.js"); if (!npm) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no npm with %s", l->t[t].path); xtn_args(a, (const char *const[]){l->t[t].path, npm, "ci", "--ignore-scripts", "--no-audit", "--no-fund", "--git=git", NULL}); *in = lgx_at(l, src, lgx_dir_of(l, w->file)); }
    return VU_OK;
}
/* what was fetched last: libs/NAME.done with the SHA-256 of the lock. node: beside the copy, because node_modules lies in it */
static int lgx_mark(Lgx *l, const LgxList *w, const char *lock, char sum[65], char **file) {
    WJBuf b = {NULL, 0, 0}; uint8_t h[32]; GT_TRY(lgx_get(l, lock, 64u << 20, &b)); if (w->file != lock) { WJBuf c = {NULL, 0, 0}; const int rc = lgx_file(&l->now, w->file) ? lgx_get(l, w->file, 16u << 20, &c) : VU_OK; wjb_put(&b, c.p, c.n); free(c.p); if (rc) { free(b.p); return rc; } }
    wjb_put(&b, w->file, strlen(w->file)); sha256(b.p, b.n, h); lgx_hex(h, 32, sum); free(b.p); sha256((const uint8_t *)w->file, strlen(w->file), h); char name[40]; snprintf(name, sizeof name, "%.12s-", lgx_lang[w->lang].name); lgx_hex(h, 8, name + strlen(name)); char *d = vu_path(l->work, "done"); (void)v9_mkdir_own(d); *file = vu_path(d, name); free(d); return VU_OK;
}
static int lgx_fetched(Lgx *l, const LgxList *w, const char *lock, int *yes) {
    char sum[65], *f = NULL, no[100]; uint8_t *p = NULL; uint64_t n = 0; *yes = 0; GT_TRY(lgx_mark(l, w, lock, sum, &f)); *yes = !vu_get_file(f, 100, &p, &n, no, sizeof no) && n == 64 && !memcmp(p, sum, 64); free(p); free(f);
    if (*yes && (w->lang == LL_JS || w->lang == LL_TS)) { V9Stat st; const char *d = lgx_dir_of(l, w->file); char *m = *d ? vu_join(d, "/node_modules") : vu_dup("node_modules", 12); if (!lgx_real(l, m, &st)) *yes = 0; free(m); }
    return VU_OK;
}
static const char *lgx_packages(const Lgx *l, WJBuf *o) {             /* the command for `system`; it is only shown */
#ifdef _WIN32
    (void)l; (void)o; return NULL;
#else
    static const char *const way[][2] = {{"/usr/bin/apt-get", "sudo apt-get install"}, {"/usr/bin/dnf", "sudo dnf install"}, {"/usr/bin/pacman", "sudo pacman -S"}, {"/usr/bin/zypper", "sudo zypper install"}, {"/sbin/apk", "sudo apk add"}, {"/opt/homebrew/bin/brew", "brew install"}, {"/usr/local/bin/brew", "brew install"}};
    for (size_t k = 0; k < sizeof way / sizeof *way; k++) if (vu_exists(way[k][0]) == 1) { vu_s(o, way[k][1]); for (uint32_t i = 0; i < l->c.nsystem; i++) { vu_s(o, " "); vu_s(o, l->c.system[i]); } wjb_put(o, "", 1); return (const char *)o->p; }
    return NULL;
#endif
}
static void lgx_step_open(WJBuf *o, const char *what, const char *name) { vu_f(o, "%s{\"what\":\"%s\"", o->n && o->p[o->n - 1] == '}' ? "," : "", what); lgx_key(o, "name", name); }
static void lgx_step_words(WJBuf *o, const XtnArgs *a) { vu_s(o, ",\"words\":["); for (uint32_t k = 0; k < a->n; k++) { if (k) vu_s(o, ","); gt_quote(o, (const uint8_t *)a->v[k], strlen(a->v[k])); } vu_s(o, "]"); }

typedef struct { const LgxSource *down[LGX_LANGS * 2 + 64]; uint32_t ndown; LgxList fetch[64]; const char *lock[64]; uint32_t nfetch; int missing; WJBuf steps; char number[65]; } LgxPlan;
/* looks at everything and starts nothing but programs that are linked, for their version */
static int lgx_plan(Lgx *l, LgxPlan *p) {
    LX_E; memset(p, 0, sizeof *p); GT_TRY(lgx_config(l, 2)); GT_TRY(lgx_open(l)); WJBuf *o = &p->steps; char why[400];
#define LGX_DONE(yes) vu_s(o, (yes) ? ",\"done\":true}" : ",\"done\":false}")
    for (uint32_t k = 0; k < l->c.nwant; k++) {
        const LgxWant *w = &l->c.want[k]; int t = -1; GT_TRY(lgx_lang_tool(l, w->lang, &t, why, sizeof why)); const LgxSource *s = lgx_source(l, lgx_lang[w->lang].name); if (!s && w->lang == LL_TS) s = lgx_source(l, "javascript");
        if (t >= 0) { lgx_step_open(o, "tool", lgx_lang[w->lang].name); lgx_key(o, "tool", lgx_tool[t].k.name); lgx_key(o, "path", l->t[t].path); lgx_key(o, "version", l->t[t].number); LGX_DONE(1); }
        else if (s && !lgx_stored(l, s)) { int had = 0; for (uint32_t i = 0; i < p->ndown; i++) had |= !strcmp(p->down[i]->sha, s->sha); if (!had) { lgx_step_open(o, "download", lgx_lang[w->lang].name); lgx_key(o, "url", s->url); lgx_key(o, "sha256", s->sha); lgx_key(o, "text", "whether you may use it under the licence of its makers is for you to know"); LGX_DONE(0); p->down[p->ndown++] = s; } }
        else { lgx_step_open(o, "missing", lgx_lang[w->lang].name); lgx_key(o, "text", why); lgx_key(o, "site", lgx_tool[lgx_lang[w->lang].tool[0]].k.site); LGX_DONE(0); p->missing++; }
    }
    for (uint32_t k = 0; k < l->c.nsource; k++) {
        const LgxSource *s = &l->c.source[k]; if (s->lang >= 0 || s != lgx_source(l, s->name)) continue;
        const int is = lgx_stored(l, s) != NULL; if (!is && p->ndown == sizeof p->down / sizeof *p->down) return vu_fail(err, errlen, VU_E_LIMIT, "too many sources");
        lgx_step_open(o, "download", s->name); lgx_key(o, "url", s->url); lgx_key(o, "sha256", s->sha); LGX_DONE(is); if (!is) p->down[p->ndown++] = s;
    }
    for (uint32_t k = 0; k < l->c.nlist && p->nfetch < 64; k++) {
        const LgxList *w = &l->c.list[k]; const char *lock = NULL, *in; int yes = 0, t = -1; const char *name = lgx_lang[w->lang].name; if (!lgx_file(&l->now, w->file)) { lgx_step_open(o, "missing", name); char m[400]; snprintf(m, sizeof m, "%.200s is named in %s, and not there", w->file, l->c.name); lgx_key(o, "text", m); LGX_DONE(0); p->missing++; continue; }
        GT_TRY(lgx_lock_of(l, w, &lock)); if (!lock) { char m[400]; snprintf(m, sizeof m, "%.200s has no list with versions and hashes (%s): 'lock' with the language %s makes it", w->file, lgx_lang[w->lang].lock, name); lgx_step_open(o, "missing", name); lgx_key(o, "text", m); LGX_DONE(0); p->missing++; continue; }
        GT_TRY(lgx_fetched(l, w, lock, &yes)); lgx_step_open(o, "libraries", name); lgx_key(o, "path", lock); GT_TRY(lgx_lang_tool(l, w->lang, &t, why, sizeof why)); if (t >= 0) { XtnArgs a; const int rc = lgx_fetch_words(l, w, lock, &a, &in); if (!rc) lgx_step_words(o, &a); xtn_args_free(&a); if (rc) return rc; } LGX_DONE(yes); if (!yes) { p->fetch[p->nfetch] = *w; p->lock[p->nfetch++] = lock; }
    }
    if (l->c.nsystem) { WJBuf c = {NULL, 0, 0}; const char *line = lgx_packages(l, &c); lgx_step_open(o, "system", "system"); lgx_key(o, "text", line ? line : "install these with the packages of your system"); vu_s(o, ",\"packages\":["); for (uint32_t i = 0; i < l->c.nsystem; i++) { if (i) vu_s(o, ","); vu_q(o, l->c.system[i]); } vu_s(o, "]"); vu_s(o, ",\"done\":null}"); free(c.p); }
    /* the number: all that was said, and what is in the files that it came from */
    Sha h; uint8_t d[32]; sha_init_big(&h); sha_update(&h, o->p, o->n); LgxSums s; GT_TRY(lgx_sums(l, 0, &s)); sha_update(&h, (const uint8_t *)s.state, 64); free(s.p); sha_final(&h, d); lgx_hex(d, 32, p->number); return VU_OK;
}
static int lgx_plan_say(Lgx *l, WJBuf *o) { LgxPlan p; const int rc = lgx_plan(l, &p); if (!rc) { vu_f(o, "{\"plan\":\"%s\",\"ready\":%s,\"steps\":[", p.number, !p.missing && !p.ndown && !p.nfetch ? "true" : "false"); wjb_put(o, p.steps.p, p.steps.n); vu_s(o, "]}"); } free(p.steps.p); return rc; }

/* ================================================================ fetching */

static int lgx_sha_file(const char *path, char out[65], char *err, size_t errlen) {
    const int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY); if (fd < 0) return VU_SYS(path);
    Sha s; uint8_t h[32], *b = (uint8_t *)edit_xmalloc(1u << 20); sha_init_big(&s); int rc = VU_OK; for (uint64_t at = 0;;) { const int64_t n = v9_pread(fd, b, 1u << 20, at); if (n < 0 && errno == EINTR) continue; if (n < 0) rc = VU_SYS(path); if (n <= 0) break; sha_update(&s, b, (size_t)n); at += (uint64_t)n; }
    sha_final(&s, h); lgx_hex(h, 32, out); free(b); v9_close_fd(fd); return rc;
}
typedef struct { int fd; uint64_t at; int bad; } LgxTar;
static int lgx_tar(void *ctx, const uint8_t *p, size_t n) { LgxTar *t = (LgxTar *)ctx; if (t->at + n > LGX_BYTES_MOST || wall(t->fd, p, n, t->at)) { t->bad = 1; return 1; } t->at += n; return 0; }
/* the archives of Rust have each part in a folder of its own, and a script that puts them together. Its list ("file:PATH", "dir:PATH") is enough for that, and nothing has to run */
static char *lgx_next(char **at) { char *s = *at; while (*s == '\n') s++; if (!*s) return NULL; char *e = s + strcspn(s, "\n"); if (*e) *e++ = 0; *at = e; return s; }      /* the next line that is not empty */
static int lgx_rust_parts(const char *top, char *err, size_t errlen) {
    char *f = vu_path(top, "components"), no[100]; uint8_t *p = NULL; uint64_t n = 0; const int is = vu_exists(f) == 1 && !vu_get_file(f, 1u << 16, &p, &n, no, sizeof no); free(f); if (!is) { free(p); return VU_OK; }
    char *t = vu_dup(p, (size_t)n), *next = t; int rc = VU_OK; free(p);
    for (char *part; !rc && (part = lgx_next(&next));) {
        if (!lgx_in(part)) continue;
        char *d = vu_path(top, part), *m = vu_path(d, "manifest.in"), *u; uint8_t *q = NULL; uint64_t k = 0; if (vu_exists(m) == 1 && !vu_get_file(m, 64u << 20, &q, &k, no, sizeof no)) {
            char *z = vu_dup(q, (size_t)k); u = z; for (char *line; !rc && (line = lgx_next(&u));) {
                const char *rel = !strncmp(line, "file:", 5) ? line + 5 : !strncmp(line, "dir:", 4) ? line + 4 : NULL; if (!rel || !lgx_in(rel)) continue;
                char *from = vu_path(d, rel), *to = vu_path(top, rel); if (lgx_dirs(top, rel, 1, 0) || (vu_exists(from) == 1 && rename(from, to))) rc = VU_SYS(to); free(from); free(to);
            }
            free(z); }
        free(q); free(d); free(m);
    }
    free(t); return rc;
}
static int lgx_download(Lgx *l, const LgxSource *s) {
    LX_E; GT_TRY(lgx_need_tool(l, LT_CURL)); char *store = lgx_store(l), name[60], sum[65]; snprintf(name, sizeof name, "tmp-%s", l->room.dir ? l->room.id : ""); if (!l->room.dir) { const int rc = xtn_enter(&l->room, err, errlen); if (rc) { free(store); return rc; } snprintf(name, sizeof name, "tmp-%s", l->room.id); }
    char *stage = vu_path(store, name), *file = vu_path(stage, "file"), *tar = vu_path(stage, "tar"), *to = vu_path(stage, "x"), *end = vu_path(store, s->sha), what[300]; xtn_clear(stage, 0); int rc = lgx_dir(stage, err, errlen); snprintf(what, sizeof what, "%.200s", s->url);
    if (!rc) { const char *const words[] = {l->t[LT_CURL].path, "-q", "--fail", "--silent", "--show-error", "--location", "--proto", "=https", "--proto-redir", "=https", "--max-redirs", "10", "--max-filesize", "4294967296", "--retry", "2", "--output", file, "--url", s->url, NULL}; const char *const w[] = {stage, NULL}; LgxDo d; memset(&d, 0, sizeof d); d.words = words; d.in = stage; d.write = w; d.net = d.fetch = 1; rc = lgx_step(l, &d, what); }
    if (!rc && !(rc = lgx_sha_file(file, sum, err, errlen)) && strcmp(sum, s->sha)) rc = vu_fail(err, errlen, VU_E_DATA, "%s has the SHA-256 %s, and not the one that stands in %s. It was thrown away unopened", s->url, sum, l->c.name);
    if (!rc) {
        uint8_t b[6] = {0}; const int fd = v9_open(file, (O_RDONLY | O_CLOEXEC) | O_BINARY); if (fd >= 0) { (void)!v9_pread(fd, b, 6, 0); v9_close_fd(fd); }
        if (!memcmp(b, "\xFD" "7zXZ", 5)) {
            LgxTar t = {v9_open(tar, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600), 0, 0}; if (t.fd < 0) rc = VU_SYS(tar); else if (!(rc = lgx_need_tool(l, LT_XZ))) { const char *const words[] = {l->t[LT_XZ].path, "--decompress", "--stdout", "--", file, NULL}, *const w[] = {to, NULL}; if (!(rc = lgx_dir(to, err, errlen))) { LgxDo d; memset(&d, 0, sizeof d); d.words = words; d.in = to; d.write = w; d.fetch = 1; d.heard = lgx_tar; d.ctx = &t; d.read = stage; rc = lgx_step(l, &d, what); } }
            if (t.fd >= 0 && v9_close_fd(t.fd) && !rc) rc = VU_SYS(tar);
            if (!rc && t.bad) rc = vu_fail(err, errlen, VU_E_LIMIT, "%s unpacks to more than fits here", s->url);
        }
    }
    if (!rc && !(rc = lgx_dir(to, err, errlen))) {
        VacReport r; memset(&r, 0, sizeof r); rc = vaf_unpack(vu_exists(tar) == 1 ? tar : file, to, LGX_BYTES_MOST, &r, err, errlen);
        if (!rc && r.n) rc = vu_fail(err, errlen, VU_E_DATA, "%s: %s: %s", s->url, r.note[0].path && *r.note[0].path ? r.note[0].path : "the archive", r.note[0].text ? r.note[0].text : "it cannot be unpacked");
        vac_report_free(&r);
    }
    if (!rc) { char **n = NULL; const int64_t m = sys_names(to, &n); char *one = m == 1 ? vu_path(to, n[0]) : vu_dup(to, strlen(to)); for (int64_t k = 0; k < m; k++) free(n[k]); if (m >= 0) free(n); rc = lgx_rust_parts(one, err, errlen); if (!rc && s->bin) { char *p = vu_path(one, s->bin); if (xtn_ok(p, sum, sizeof sum)) rc = vu_fail(err, errlen, VU_E_DATA, "%s: there is no program %s in it", s->url, s->bin); free(p); } free(one); }
#ifndef _WIN32
    if (!rc) sync();                                                  /* its name in the store says that all of it is there */
#endif
    if (!rc && rename(to, end) && vu_exists(end) != 1) { V9Stat st; if (v9_stat(end, &st)) rc = VU_SYS(end); }      /* somebody else was faster: it is the same */
    xtn_clear(stage, 0); free(store); free(stage); free(file); free(tar); free(to); free(end); return rc;
}
static int lgx_fetch(Lgx *l, const LgxList *w, const char *lock) {
    LX_E; XtnArgs a; memset(&a, 0, sizeof a); const char *in = NULL; char sum[65], *mark = NULL, what[200]; snprintf(what, sizeof what, "the libraries of %.100s", lock); int rc = lgx_mark(l, w, lock, sum, &mark); (void)v9_unlink(mark ? mark : "");
    if (!rc && !(rc = lgx_fetch_words(l, w, lock, &a, &in))) {
        if (w->lang == LL_PYTHON) { char *p = vu_path(l->libs, "python"); xtn_clear(p, 0); free(p); }
        const int node = w->lang == LL_JS || w->lang == LL_TS; const char *const lib[] = {l->libs, NULL}, *const both[] = {l->src, l->libs, NULL}; LgxDo d; memset(&d, 0, sizeof d); d.words = a.v; d.in = in; d.write = node || w->lang == LL_GO ? both : lib; d.net = d.fetch = 1; rc = lgx_step(l, &d, what);
    }
    xtn_args_free(&a);
    if (!rc) rc = vu_put_file(mark, sum, 64, VU_REPLACE, 0, err, errlen);
    free(mark); return rc;
}
static int lgx_install(Lgx *l, WJBuf *o) {
    LX_E; const char *number = lp_text(l->q, "plan"); if (l->q->rc) return l->q->rc; if (!number) return lp_bad(l->q, "plan", "given: the number that 'plan' has said, so that only what was looked at is done");
    LgxPlan p; int rc = lgx_plan(l, &p), again = 0; if (!rc && strcmp(p.number, number)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "this is not the plan that was looked at: something has changed since. Look at 'plan' once more");
    for (uint32_t k = 0; !rc && k < p.ndown; k++) rc = lgx_download(l, p.down[k]);
    if (!rc) { memset(l->t, 0, sizeof l->t); rc = lgx_lay(l); }       /* programs that are there now */
    for (uint32_t k = 0; !rc && k < p.nfetch; k++) rc = lgx_fetch(l, &p.fetch[k], p.lock[k]);
    again = !rc; free(p.steps.p); return again ? lgx_plan_say(l, o) : rc;
}

/* ================================================================ lists with versions and hashes */

static int lgx_bring(Lgx *l, const char *rel, const char *to, int replace, WJBuf *o);      /* jobs.c */
static int lgx_pip_lock(Lgx *l, const char *report, const char *file, WJBuf *out) {      /* the report of pip -> lines for --require-hashes */
    LX_E; uint8_t *p = NULL; uint64_t n = 0; GT_TRY(vu_get_file(report, 256u << 20, &p, &n, err, errlen)); WJDoc d; wj_init(&d); const int64_t x = wj_parse(&d, p, n), in = x < 0 ? -1 : ov_get(&d, x, "install"); free(p); int rc = in >= 0 && d.node[in].t == WJ_ARR ? VU_OK : vu_fail(err, errlen, VU_E_DATA, "pip said something else than was expected (22.2 or newer is needed)");
    vu_f(out, "# made by Vcol from %s for %s with pip. Each package has the hash of the file for this system\n", file, lgx_platform());
    uint64_t c = (uint64_t)in + 1; for (uint32_t k = 0; !rc && k < d.node[in].n; k++, c = wj_next(&d, c)) {
        const int64_t m = ov_get(&d, (int64_t)c, "metadata"), a = ov_get(&d, ov_get(&d, (int64_t)c, "download_info"), "archive_info"), h = a < 0 ? -1 : ov_get(&d, a, "hashes"); char *name = xtn_text(&d, ov_get(&d, m, "name")), *version = xtn_text(&d, ov_get(&d, m, "version")), *sum = h < 0 ? NULL : xtn_text(&d, ov_get(&d, h, "sha256"));
        if (!name || !version || !sum || strlen(sum) != 64 || !gt_hex(sum, 64) || !lgx_plain(name) || strpbrk(version, " \t\r\n;#\\")) rc = vu_fail(err, errlen, VU_E_DATA, "%s: pip gives no hash for it", name ? name : file); else vu_f(out, "%s==%s --hash=sha256:%s\n", name, version, sum); free(name); free(version); free(sum);
    }
    wj_free(&d); return rc;
}
static int lgx_lock(Lgx *l, WJBuf *o) {
    LX_E; const char *lang = lp_text(l->q, "language"); if (l->q->rc) return l->q->rc; int k = lang ? lgx_lang_of(lang) : -1, any = 0; if (k < 0) return lp_bad(l->q, "language", "one of rust, go, python, javascript, typescript");
    GT_TRY(lgx_config(l, 2)); GT_TRY(lgx_open(l)); GT_TRY(lgx_lay(l)); vu_s(o, "{\"files\":[");
    for (uint32_t i = 0; i < l->c.nlist; i++) {
        const LgxList *w = &l->c.list[i]; if (w->lang != k && !(k == LL_TS && w->lang == LL_JS)) continue;
        int t = -1, rc; GT_TRY(lgx_need(l, w->lang, &t)); if (!lgx_file(&l->now, w->file)) return vu_fail(err, errlen, VU_E_NOTFOUND, "%s is named in %s, and not there", w->file, l->c.name);
        XtnArgs a; memset(&a, 0, sizeof a); const char *dir = lgx_dir_of(l, w->file), *in = lgx_at(l, l->src, dir), *const both[] = {l->src, l->libs, NULL}; char *tmp = vu_path(l->work, "tmp"), *report = vu_path(tmp, "report.json"), what[200]; free(tmp); snprintf(what, sizeof what, "the versions for %.100s", w->file); LgxDo d; memset(&d, 0, sizeof d);
        if (w->lang == LL_PYTHON) { xtn_args(&a, (const char *const[]){l->t[t].path, "-I", "-m", "pip", "install", "--dry-run", "--ignore-installed", "--quiet", "--only-binary", ":all:", "--no-cache-dir", "--no-input", "--report", report, "--target", NULL}); xtn_mine(&a, vu_path(l->libs, "python")); xtn_arg(&a, "-r"); xtn_mine(&a, vu_path(l->src, w->file)); in = l->libs; }
        else if (w->lang == LL_RUST) { const char *cargo = lgx_beside(l, t, "cargo"); if (!cargo) { free(report); return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no cargo beside %s", l->t[t].path); } xtn_args(&a, (const char *const[]){cargo, "generate-lockfile", "--manifest-path", NULL}); xtn_mine(&a, vu_path(l->src, w->file)); in = l->libs; }
        else if (w->lang == LL_GO) xtn_args(&a, (const char *const[]){l->t[t].path, "mod", "tidy", NULL});
        else { const char *npm = lgx_npm(l, "npm-cli.js"); if (!npm) { free(report); return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no npm with %s", l->t[t].path); } xtn_args(&a, (const char *const[]){l->t[t].path, npm, "install", "--package-lock-only", "--ignore-scripts", "--no-audit", "--no-fund", "--git=git", NULL}); }
        d.words = a.v; d.in = in; d.write = both; d.net = d.fetch = 1; rc = lgx_step(l, &d, what); xtn_args_free(&a);
        if (!rc && w->lang == LL_PYTHON) {
            WJBuf b = {NULL, 0, 0}; char *s = vu_dup(w->file, strlen(w->file) - 4); const char *to = lgx_own(l, vu_join(s, ".lock")); free(s); if (!(rc = lgx_pip_lock(l, report, w->file, &b)) && !(rc = vfs_put(l->v, lgx_in_fs(l, to), b.p, b.n, err, errlen))) { if (any++) vu_s(o, ","); vu_q(o, to); }
            free(b.p);
        } else if (!rc) {
            const char *const made[] = {w->lang == LL_GO ? "go.mod" : lgx_lang[w->lang].lock, w->lang == LL_GO ? "go.sum" : NULL}; V9Stat st;
            for (int z = 0; z < 2 && !rc && made[z]; z++) { char *q = *dir ? vu_join(dir, "/") : vu_dup("", 0); const char *rel = lgx_own(l, vu_join(q, made[z])); free(q); if (!lgx_real(l, rel, &st)) continue; const LgxFile *f = lgx_file(&l->laid, rel); if (f && !lgx_differs(l, f)) continue; if (any++) vu_s(o, ","); rc = lgx_bring(l, rel, rel, 0, o); }
        }
        free(report); if (rc) return rc;
    }
    vu_s(o, "]}"); return any ? VU_OK : (o->n = 0, lang && !l->c.nlist ? vu_fail(err, errlen, VU_E_NOTFOUND, "%s names no libraries for %s", l->c.name, lang) : (vu_s(o, "{\"files\":[]}"), VU_OK));
}
