/* jobs.c: what vcol_code is asked. Part of code.c */

static const char *lgx_must(Lgx *l, const char *key) { const char *s = lp_text(l->q, key); if (!l->q->rc && (!s || !*s)) lp_bad(l->q, key, "given"); return l->q->rc ? NULL : s; }
static const char *lgx_rel(Lgx *l, const char *key, int must) { const char *s = must ? lgx_must(l, key) : lp_text(l->q, key); if (s && !lgx_in(s)) { lp_bad(l->q, key, "a path inside the folder"); return NULL; } return s; }
static int lgx_audit(Lgx *l, const char *what, const char *with, int rc) {      /* -1: it was not written down */
    if (vcol_audit_running(NULL, NULL) != 1) return 0;
    char no[200]; const vcol_kv kv[] = {{"folder", VCOL_KV_NAME, {.s = l->folder}}, {"with", VCOL_KV_STR, {.s = with ? with : ""}}}; return vcol_audit_event(l->far ? l->user : NULL, what, l->v->file, !rc ? VCOL_AUDIT_OK : rc == VU_E_PERM ? VCOL_AUDIT_DENIED : VCOL_AUDIT_ERROR, kv, 2, no, sizeof no) ? -1 : 0;
}

/* ================================================================ one program after the other */

/* the first word of a command: a linked or installed program, or a file that was built. what follows goes over as it is. made: it may be any file of the copy */
static int lgx_resolve(Lgx *l, const char *const *words, uint32_t n, const char *in, int made, XtnArgs *a) {
    LX_E; const char *w = words[0]; memset(a, 0, sizeof *a); static const struct { const char *word; int tool; const char *beside, *npm; } with[] = {{"cc", LT_GCC, 0, 0}, {"gcc", LT_GCC, 0, 0}, {"c++", LT_GXX, 0, 0}, {"g++", LT_GXX, 0, 0}, {"clang", LT_CLANG, 0, 0}, {"clang++", LT_CLANGXX, 0, 0}, {"rustc", LT_RUST, 0, 0}, {"cargo", LT_RUST, "cargo", 0}, {"rustdoc", LT_RUST, "rustdoc", 0},
        {"go", LT_GO, 0, 0}, {"gofmt", LT_GO, "gofmt", 0}, {"python", LT_PYTHON, 0, 0}, {"python3", LT_PYTHON, 0, 0}, {"node", LT_NODE, 0, 0}, {"npm", LT_NODE, 0, "npm-cli.js"}, {"npx", LT_NODE, 0, "npx-cli.js"}, {"tsc", LT_NODE, 0, ""}, {"make", LT_MAKE, 0, 0}, {"cmake", LT_CMAKE, 0, 0}, {"ctest", LT_CMAKE, "ctest", 0}, {"ninja", LT_NINJA, 0, 0}};
    for (size_t k = 0; k < sizeof with / sizeof *with; k++) if (!strcmp(w, with[k].word)) {
        int t = with[k].tool; if (!strcmp(w, "cc")) GT_TRY(lgx_need(l, LL_C, &t)); else if (!strcmp(w, "c++")) GT_TRY(lgx_need(l, LL_CPP, &t)); else GT_TRY(lgx_need_tool(l, t));
        const char *p = with[k].beside ? lgx_beside(l, t, with[k].beside) : l->t[t].path; if (!p) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no %s beside %s", w, l->t[t].path);
        xtn_arg(a, p); if (with[k].npm) {
            const char *js = *with[k].npm ? lgx_npm(l, with[k].npm) : NULL; V9Stat st;
            if (!*with[k].npm) for (char *d = vu_dup(in, strlen(in));;) {      /* TypeScript of the code itself, in this folder or one above */
                char *f = *d ? vu_join(d, "/node_modules/typescript/bin/tsc") : vu_dup("node_modules/typescript/bin/tsc", 31); if (lgx_real(l, f, &st)) js = lgx_at(l, l->src, f); free(f); if (js || !*d) { free(d); break; } char *s = strrchr(d, '/'); if (s) *s = 0; else *d = 0; }
            if (!js) { xtn_args_free(a); return vu_fail(err, errlen, VU_E_NOTFOUND, *with[k].npm ? "there is no %s with this node" : "there is no %s: name typescript in package.json, then 'plan' and 'install'", w); }
            xtn_arg(a, js); }
        for (uint32_t i = 1; i < n; i++) xtn_arg(a, words[i]);
        return VU_OK;
    }
    for (uint32_t k = 0; k < l->c.ntask && !made; k++) for (uint32_t i = 0; i < l->c.task[k].nout; i++) made |= !strcmp(l->c.task[k].out[i], w);
    if (!made || !lgx_in(w)) return vu_fail(err, errlen, VU_E_ARG, "%s: a command begins with a linked program (cc, cargo, go, python, node, npm, tsc, make, cmake ..) or with a file that a task names in 'out'", w);
    V9Stat st; if (!lgx_real(l, w, &st) || !V9_ISREG(st.st_mode)) return vu_fail(err, errlen, VU_E_NOTFOUND, "%s was not built yet", w);
    xtn_arg(a, lgx_at(l, l->src, w)); for (uint32_t i = 1; i < n; i++) xtn_arg(a, words[i]);
    return VU_OK;
}
typedef struct { const char *const *more; uint32_t nmore; const char *input; } LgxExtra;      /* words of the question behind those of the command */
static int lgx_one(Lgx *l, const char *const *words, uint32_t n, const char *in, int net, int made, const LgxExtra *x, LgxAll *all) {
    LX_E; XtnArgs a; LgxDone r; V9Stat st; if (net && l->far) return vu_fail(err, errlen, VU_E_PERM, "a task with the network runs only for who sits at this computer");
    GT_TRY(lgx_resolve(l, words, n, in, made, &a)); for (uint32_t k = 0; x && k < x->nmore; k++) xtn_arg(&a, x->more[k]);
    if (*in && (!lgx_real(l, in, &st) || !V9_ISDIR(st.st_mode))) { xtn_args_free(&a); return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no folder %s", in); }
    LgxDo d; memset(&d, 0, sizeof d); d.words = a.v; d.in = lgx_at(l, l->src, in); d.net = net; d.input = x ? x->input : NULL; int rc = lgx_go(l, &d, &r); xtn_args_free(&a); if (rc) return rc;
    WJBuf *o = &all->steps; vu_s(o, o->n ? ",{\"words\":[" : "{\"words\":["); for (uint32_t k = 0; k < n + (x ? x->nmore : 0); k++) { const char *w = k < n ? words[k] : x->more[k - n]; if (k) vu_s(o, ","); gt_quote(o, (const uint8_t *)w, strlen(w)); }
    vu_f(o, "],\"code\":%d,\"ms\":%llu,\"ended\":", r.code, VU_U(r.ms)); if (*r.ended) vu_q(o, r.ended); else vu_s(o, "null"); vu_s(o, ",\"text\":"); gt_quote(o, r.text.p ? r.text.p : (const uint8_t *)"", r.text.n); vu_f(o, ",\"more\":%s}", r.more ? "true" : "false");
    lgx_say(l, in, &r.text, all); if (r.code || *r.ended) all->ok = 0;
    free(r.text.p); return VU_OK;
}
static int lgx_out(Lgx *l, const char *rel, LgxAll *all) { V9Stat st; if (!lgx_real(l, rel, &st)) return 0; vu_s(&all->out, all->out.n ? ",{" : "{"); lgx_key(&all->out, "path", rel); if (V9_ISREG(st.st_mode)) vu_f(&all->out, ",\"size\":%llu}", VU_U(st.st_size)); else vu_s(&all->out, ",\"size\":null}"); return 1; }
static int lgx_do_task(Lgx *l, LgxTask *t, const LgxExtra *x, LgxAll *all) {      /* mark 3: done already */
    for (uint32_t k = 0; k < t->nneeds && all->ok; k++) { LgxTask *n = lgx_task(&l->c, t->needs[k]); if (n && n->mark != 3) GT_TRY(lgx_do_task(l, n, NULL, all)); }
    if (!all->ok) return VU_OK;
    t->mark = 3; if (t->nrun) GT_TRY(lgx_one(l, t->run, t->nrun, t->in ? t->in : "", t->net, 0, x, all));
    for (uint32_t k = 0; k < t->nout; k++) (void)lgx_out(l, t->out[k], all);
    return VU_OK;
}

/* ================================================================ what is usual for a language, when code.yaml has no task for it */

#define LGX_W(...) (const char *const[]){__VA_ARGS__}, sizeof (const char *const[]){__VA_ARGS__} / sizeof(char *)
#define LGX_RUN(...) do { GT_TRY(lgx_one(l, LGX_W(__VA_ARGS__), "", 0, 0, NULL, all)); *did = 1; if (!all->ok) return VU_OK; } while (0)
#define LGX_LAST(...) do { GT_TRY(lgx_one(l, LGX_W(__VA_ARGS__), "", 0, 0, x, all)); *did = 1; return VU_OK; } while (0)
enum { LV_CHECK, LV_BUILD, LV_TEST, LV_RUN };
#define LGX_INTO "vcol-build"
#ifdef _WIN32
#define LGX_EXE ".exe"
#else
#define LGX_EXE ""
#endif
static const char *lgx_built(Lgx *l, const char *file) { const char *b = lgx_base(file), *dot = strrchr(b, '.'); char *n = vu_dup(b, dot && dot > b ? (size_t)(dot - b) : strlen(b)), *a = vu_join(LGX_INTO "/", n), *o = vu_join(a, LGX_EXE); free(n); free(a); return lgx_own(l, o); }
static int lgx_single(Lgx *l, int verb, const char *f, const LgxExtra *x, LgxAll *all, int *did) {
    LX_E; const int lang = lgx_lang_file(f); int t = -1; if (lang < 0) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: no language is known here for a file with this ending", f); if (!lgx_file(&l->now, f)) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no file %s", f);
    if (verb != LV_CHECK && lgx_dirs(l->src, LGX_INTO, 1, 1)) return VU_SYS(LGX_INTO);
    GT_TRY(lgx_need(l, lang, &t)); const char *cc = lgx_tool[t].k.name, *out = lgx_built(l, f), *const run[] = {out};
    switch (lang) {
    case LL_C: case LL_CPP: if (verb == LV_CHECK) LGX_LAST(cc, "-fsyntax-only", "-Wall", "-Wextra", f); if (verb == LV_TEST) break; LGX_RUN(cc, "-Wall", "-Wextra", "-O2", "-g", "-o", out, f, "-lm"); goto made;
    case LL_RUST: if (verb == LV_CHECK) LGX_LAST("rustc", "--edition=2021", "--emit=metadata", "--out-dir", LGX_INTO, f); if (verb == LV_TEST) LGX_RUN("rustc", "--edition=2021", "--test", "-o", out, f); else LGX_RUN("rustc", "--edition=2021", "-O", "-o", out, f); goto made;
    case LL_GO: if (verb == LV_CHECK) LGX_LAST("go", "vet", f); if (verb == LV_TEST) LGX_LAST("go", "test", "-v", f); LGX_RUN("go", "build", "-o", out, f); goto made;
    case LL_PYTHON: if (verb == LV_CHECK) LGX_LAST("python", "-m", "py_compile", f); if (verb == LV_RUN) LGX_LAST("python", f); if (verb == LV_TEST) LGX_LAST("python", "-m", "unittest", "-v", f); break;
    default: if (verb == LV_CHECK) LGX_LAST("node", "--check", f); if (verb == LV_RUN) LGX_LAST("node", f); if (verb == LV_TEST) LGX_LAST("node", "--test", f); break;
    }
    return VU_OK;
made:
    (void)lgx_out(l, out, all); if (verb == LV_BUILD) return VU_OK;
    return lgx_one(l, run, 1, "", 0, 1, x, all);
}
static int lgx_has_script(Lgx *l, const char *name) {                 /* in package.json */
    WJBuf b = {NULL, 0, 0}; char no[200]; int is = 0; char *const e = l->err; const size_t el = l->errlen; l->err = no; l->errlen = sizeof no; const int rc = lgx_get(l, "package.json", 4u << 20, &b); l->err = e; l->errlen = el; if (rc) return 0;
    WJDoc d; wj_init(&d); const int64_t x = wj_parse(&d, b.p, b.n), s = x < 0 ? -1 : ov_get(&d, x, "scripts"); is = s >= 0 && ov_get(&d, s, name) >= 0; wj_free(&d); free(b.p); return is;
}
static int lgx_files_of(Lgx *l, int lang, const char *top, const char *const *before, uint32_t nb, const char *const *after, uint32_t na, LgxAll *all, int each) {      /* a command with all files of a language, or one for each */
    const char **w = NULL; uint32_t n = 0, many = 0; int rc = VU_OK; (void)top; for (uint32_t k = 0; k < nb; k++) LGX_ADD(w, n, before[k]);
    for (uint32_t k = 0; k < l->now.n && !rc && all->ok; k++) if (l->now.p[k].kind != 'l' && lgx_lang_file(l->now.p[k].path) == lang && !strstr(l->now.p[k].path, "node_modules/")) { if (++many > 5000) break; LGX_ADD(w, n, l->now.p[k].path); if (each) { rc = lgx_one(l, w, n, "", 0, 0, NULL, all); n--; } }
    for (uint32_t k = 0; k < na; k++) LGX_ADD(w, n, after[k]);
    if (!rc && !each) rc = lgx_one(l, w, n, "", 0, 0, NULL, all);
    free((void *)w); return rc;
}
static int lgx_usual(Lgx *l, int lang, int verb, const LgxExtra *x, LgxAll *all, int *did) {
    LX_E; int t = -1; const LgxFiles *f = &l->now; char no[8]; const int less = lgx_file(f, "Cargo.lock") != NULL; (void)no; *did = 0;
    GT_TRY(lgx_need(l, lang, &t)); const char *cc = lgx_tool[t].k.name;
    if (lang == LL_C || lang == LL_CPP) {
        if (verb == LV_CHECK) { *did = 1; return lgx_files_of(l, lang, "", LGX_W(cc, "-fsyntax-only", "-Wall", "-Wextra", "-I."), NULL, 0, all, 0); }
        if (lgx_file(f, "CMakeLists.txt")) { if (verb == LV_RUN) return VU_OK; LGX_RUN("cmake", "-S", ".", "-B", LGX_INTO); LGX_RUN("cmake", "--build", LGX_INTO); if (verb == LV_TEST) LGX_LAST("ctest", "--test-dir", LGX_INTO, "--output-on-failure"); return VU_OK; }
        if (lgx_file(f, "Makefile") || lgx_file(f, "makefile") || lgx_file(f, "GNUmakefile")) { if (verb == LV_BUILD) LGX_LAST("make"); if (verb == LV_TEST) LGX_LAST("make", "test"); if (verb == LV_RUN) LGX_LAST("make", "run"); }
        if (verb == LV_TEST) return VU_OK;
        const char *out = LGX_INTO "/app" LGX_EXE; const char *const run[] = {out}; if (lgx_dirs(l->src, LGX_INTO, 1, 1)) return VU_SYS(LGX_INTO); *did = 1; GT_TRY(lgx_files_of(l, lang, "", LGX_W(cc, "-Wall", "-Wextra", "-O2", "-g", "-I.", "-o", out), LGX_W("-lm"), all, 0)); if (!all->ok) return VU_OK; (void)lgx_out(l, out, all);
        return verb == LV_RUN ? lgx_one(l, run, 1, "", 0, 1, x, all) : VU_OK;
    }
    if (lang == LL_RUST) {
        if (!lgx_file(f, "Cargo.toml")) return VU_OK;
        static const char *const word[] = {"check", "build", "test", "run"}; const char *const w[] = {"cargo", word[verb], "--offline", less ? "--locked" : "--"}, *const sep[] = {"--"}; (void)sep; *did = 1;
        LgxExtra y = {NULL, 0, NULL}; const char **m = NULL; uint32_t n = 0; if (x) { y = *x; if (less && x->nmore) LGX_ADD(m, n, "--"); for (uint32_t k = 0; k < x->nmore; k++) LGX_ADD(m, n, x->more[k]); y.more = m; y.nmore = n; }
        const int rc = lgx_one(l, w, less || (verb == LV_RUN && y.nmore) ? 4 : 3, "", 0, 0, &y, all); free((void *)m); return rc;
    }
    if (lang == LL_GO) { if (!lgx_file(f, "go.mod")) return VU_OK; if (verb == LV_CHECK) LGX_LAST("go", "vet", "./..."); if (verb == LV_BUILD) { LGX_RUN("go", "build", "-o", LGX_INTO "/", "./..."); (void)lgx_out(l, LGX_INTO, all); return VU_OK; } if (verb == LV_TEST) LGX_LAST("go", "test", "-v", "./..."); LGX_LAST("go", "run", "."); }
    if (lang == LL_PYTHON) {
        V9Stat st; if (verb == LV_CHECK) { *did = 1; return lgx_files_of(l, lang, "", LGX_W("python", "-m", "py_compile"), NULL, 0, all, 0); }
        if (verb == LV_TEST) { char *p = vu_path(l->libs, "python/pytest"); const int py = !v9_stat(p, &st); free(p); if (py) LGX_LAST("python", "-m", "pytest", "-p", "no:cacheprovider"); LGX_LAST("python", "-m", "unittest", "discover", "-v"); }
        if (verb == LV_RUN) { static const char *const first[] = {"main.py", "__main__.py", "app.py"}; for (int k = 0; k < 3; k++) if (lgx_file(f, first[k])) LGX_LAST("python", first[k]); }
        return VU_OK;
    }
    const int ts = lang == LL_TS, pack = lgx_file(f, "package.json") != NULL; static const char *const script[] = {"check", "build", "test", "start"};
    if (pack && lgx_has_script(l, script[verb])) { if (x && x->nmore) LGX_LAST("npm", "run", script[verb], "--"); LGX_LAST("npm", "run", script[verb]); }
    if (ts && lgx_file(f, "tsconfig.json")) { if (verb == LV_CHECK) LGX_LAST("tsc", "--noEmit", "-p", "."); if (verb == LV_BUILD) LGX_LAST("tsc", "-p", "."); }
    if (verb == LV_CHECK) { *did = 1; return lgx_files_of(l, lang, "", LGX_W("node", "--check"), NULL, 0, all, 1); }
    if (verb == LV_TEST) LGX_LAST("node", "--test");
    if (verb == LV_RUN) { static const char *const first[2][3] = {{"main.js", "index.js", "main.mjs"}, {"main.ts", "index.ts", "main.mts"}}; for (int k = 0; k < 3; k++) if (lgx_file(f, first[ts][k])) LGX_LAST("node", first[ts][k]); }
    return VU_OK;
}
static uint32_t lgx_spoken(const Lgx *l, int *out) {                  /* languages of the folder: those of code.yaml, else what its files say */
    uint32_t n = 0; for (uint32_t k = 0; k < l->c.nwant && n < LGX_LANGS; k++) out[n++] = l->c.want[k].lang;
    if (n) return n;
    for (int k = 0; k < LGX_LANGS; k++) for (uint32_t i = 0; i < l->now.n; i++) if (!strstr(l->now.p[i].path, "node_modules/") && lgx_lang_file(l->now.p[i].path) == k) { out[n++] = k; break; }
    return n;
}

/* ================================================================ check, build, test, run, task */

static int lgx_running; /* for others, under lgx_mu */
static int lgx_queue(Lgx *l) {                                        /* a server does only a few at the same time */
    LX_E; if (!l->far) return VU_OK;
    for (;;) { pthread_mutex_lock(&lgx_mu); if (lgx_running < LGX_FAR) { lgx_running++; l->slot = 1; } pthread_mutex_unlock(&lgx_mu); if (l->slot) return VU_OK; if (v9_step(0, 0)) return vu_fail(err, errlen, VU_E_OTHER, "stopped"); if (sys_mono_ms() - l->start > 600000) return vu_fail(err, errlen, VU_E_BUSY, "too many others are building here: once more, later"); v9_sleep_ms(100); }
}
static int lgx_work(Lgx *l, const char *what, WJBuf *o) {
    LX_E; LpOpt *q = l->q; static const char *const verb[] = {"check", "build", "test", "run"}; int v = -1; for (int k = 0; k < 4; k++) if (!strcmp(what, verb[k])) v = k;
    const char *file = v >= 0 ? lgx_rel(l, "file", 0) : NULL, *name = v < 0 ? lgx_must(l, "name") : what, *input = lp_text(q, "input"); uint32_t nargs = 0; const char *const *args = lp_texts(q, "args", &nargs); const int64_t limit = lp_in(q, q->x, "limit_s", 0, 1, 86400); int rc = q->rc; LgxAll all; memset(&all, 0, sizeof all); all.ok = 1; LgxExtra x = {args, nargs, NULL};
    if (!rc && nargs > 1000) rc = lp_bad(q, "args", "shorter");
    if (!rc) rc = lgx_config(l, 1);
    if (!rc) { l->limit_ms = (uint64_t)l->c.minutes * 60000; if (limit && (!l->far || (uint64_t)limit * 1000 < l->limit_ms)) l->limit_ms = (uint64_t)limit * 1000; rc = lgx_must_trust(l); }
    if (!rc) rc = lgx_queue(l);
    l->start = sys_mono_ms();                                         /* waiting for others does not count */
    if (!rc && !(rc = lgx_open(l))) rc = lgx_lay(l);
    if (!rc) for (uint32_t k = 0; k < l->c.nlist && !rc; k++) {       /* what was not fetched is said here, and not by a compiler that does not find something */
        const LgxList *w = &l->c.list[k]; const char *lock = NULL; int yes = 0; if (!(rc = lgx_lock_of(l, w, &lock)) && lock && !(rc = lgx_fetched(l, w, lock, &yes)) && !yes) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "the libraries of %s are not here yet, or it has changed: 'plan', then 'install'", lock); else if (!rc && !lock) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s has no list with versions and hashes yet: 'lock', then 'plan' and 'install'", w->file); }
    if (!rc) for (uint32_t k = 0; k < l->c.nsource && !rc; k++) if (l->c.source[k].lang < 0 && &l->c.source[k] == lgx_source(l, l->c.source[k].name) && !lgx_stored(l, &l->c.source[k])) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s is not here yet: 'plan', then 'install'", l->c.source[k].name);
    if (!rc) for (uint32_t k = 0; k < l->c.nwant && !rc; k++) { int t; rc = lgx_need(l, l->c.want[k].lang, &t); }      /* all that the file asks for */
    if (!rc && input) { if (!l->room.dir) rc = xtn_enter(&l->room, err, errlen); if (!rc) { x.input = lgx_own(l, xtn_at(&l->room, "in", "input")); rc = vu_put_file(x.input, input, strlen(input), VU_CREATE, 0, err, errlen); } }
    LgxTask *t = rc || file ? NULL : lgx_task(&l->c, name); int did = 0;
    if (rc) {} else if (file) { rc = lgx_single(l, v, file, &x, &all, &did); if (!rc && !did) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: '%s' makes no sense for this file", file, what); }
    else if (t) rc = lgx_do_task(l, t, &x, &all);
    else if (v < 0) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no task %s in %s", name, l->c.there ? l->c.name : "code.yaml, which is not there either");
    else {
        int lang[LGX_LANGS], one = 0; const uint32_t n = lgx_spoken(l, lang); for (uint32_t k = 0; k < n && !rc && all.ok && !(v == LV_RUN && did); k++) { rc = lgx_usual(l, lang[k], v, &x, &all, &one); did |= one; }
        if (!rc && !did) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "nothing is known here for '%s': write a task with this name into code.yaml, or say 'file'", what);
    }
    if (l->slot) { pthread_mutex_lock(&lgx_mu); lgx_running--; pthread_mutex_unlock(&lgx_mu); l->slot = 0; }
    char act[40]; snprintf(act, sizeof act, "code.%s", what); (void)lgx_audit(l, act, file ? file : name, rc ? rc : all.ok ? 0 : VU_E_DATA);
    if (!rc) {
        vu_f(o, "{\"ok\":%s,\"steps\":[", all.ok ? "true" : "false"); wjb_put(o, all.steps.p, all.steps.n); vu_s(o, "],\"messages\":["); wjb_put(o, all.msgs.p, all.msgs.n); vu_s(o, "],\"tests\":"); if (all.tests) vu_f(o, "{\"passed\":%lld,\"failed\":%lld}", (long long)(all.passed > 0 ? all.passed : 0), (long long)all.failed); else vu_s(o, "null");
        vu_s(o, ",\"out\":["); wjb_put(o, all.out.p, all.out.n); vu_s(o, "],\"changed\":["); uint32_t n = 0; for (uint32_t k = 0; k < l->laid.n && n < 1000; k++) if (l->laid.p[k].kind && lgx_differs(l, &l->laid.p[k])) { if (n++) vu_s(o, ","); vu_q(o, l->laid.p[k].path); }
        vu_s(o, "],\"left\":["); for (uint32_t k = 0; k < l->nleft; k++) { if (k) vu_s(o, ","); gt_quote(o, (const uint8_t *)l->left[k], strlen(l->left[k])); } vu_f(o, "],\"locks\":[%s%s%s]}", l->held & 1 ? "\"files\"" : "", l->held == 3 ? "," : "", l->held & 2 ? "\"network\"" : "");
    }
    free((void *)(uintptr_t)args); free(all.steps.p); free(all.msgs.p); free(all.out.p); return rc;
}

/* ================================================================ from the copy into the folder */

static int lgx_copy_in(Lgx *l, const char *rel, const char *path, int run) {
    LX_E; const char *disk = lgx_at(l, l->src, rel); char t[64], no[200]; const char *dir = path; size_t n = strlen(path); while (n > 1 && path[n - 1] != '/') n--;
    const int fd = v9_open(disk, (O_RDONLY | O_CLOEXEC | O_NOFOLLOW) | O_BINARY); if (fd < 0) return VU_SYS(rel);
    V9Stat st; int rc = v9_fstat(fd, &st) ? VU_SYS(rel) : !V9_ISREG(st.st_mode) ? vu_fail(err, errlen, VU_E_DATA, "%s: this is no file", rel) : VU_OK; uint8_t *b = (uint8_t *)edit_xmalloc(16u << 20); int made = 0; const uint64_t size = rc ? 0 : (uint64_t)st.st_size; snprintf(t, sizeof t, ".tmp-code-%.16s-%u", l->id, ++l->temps); char *d = vu_dup(dir, n), *tmp = vu_join(d, t); free(d);
    if (!rc && size <= 16u << 20) { rc = read_full(fd, b, (size_t)size, 0) != (int64_t)size ? vu_fail(err, errlen, VU_E_CONFLICT, "%s was cut off", rel) : vfs_put(l->v, path, b, size, err, errlen); }
    else if (!rc && !(rc = vfs_put(l->v, tmp, NULL, 0, err, errlen))) {
        made = 1; for (uint64_t at = 0; !rc && at < size;) { const uint64_t k = size - at < 16u << 20 ? size - at : 16u << 20; if (read_full(fd, b, (size_t)k, at) != (int64_t)k) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s was cut off", rel); else rc = vfs_write(l->v, tmp, at, b, k, err, errlen); at += k; }
        if (!rc && !(rc = vfs_move(l->v, tmp, path, 1, err, errlen))) made = 0;
    }
    if (made) (void)vfs_remove(l->v, tmp, no, sizeof no);
    v9_close_fd(fd); free(b); free(tmp); if (!rc) { VfsItem i; memset(&i, 0, sizeof i); i.path = path; i.letters = run ? 0755 : 0644; if (run) rc = vfs_many(l->v, &i, 1, NULL, err, errlen); }
    return rc;
}
static int lgx_bring_one(Lgx *l, const char *rel, const char *to, int replace, WJBuf *o, uint32_t *n) {
    LX_E; V9Stat st; VfsEntry e; if (!lgx_real(l, rel, &st)) return vu_fail(err, errlen, VU_E_NOTFOUND, "%s is not in the copy, or it is a link, and links are not followed", rel);
    if (V9_ISDIR(st.st_mode)) {
        char **name = NULL; const char *disk = lgx_at(l, l->src, rel); const int64_t m = sys_names(disk, &name); int rc = VU_OK;
        for (int64_t k = 0; k < m; k++) { if (!rc && strcasecmp(name[k], ".git") && strcasecmp(name[k], ".vgit")) { char *a = vu_join(rel, "/"), *b = vu_join(to, "/"); const char *r = lgx_own(l, vu_join(a, name[k])), *t = lgx_own(l, vu_join(b, name[k])); free(a); free(b); if (lgx_real(l, r, &st) && lgx_in(r)) rc = lgx_bring_one(l, r, t, replace, o, n); } free(name[k]); }
        if (m >= 0) free(name);
        return rc;
    }
    if (*n >= 100000) return vu_fail(err, errlen, VU_E_LIMIT, "more than 100000 files at once");
    const char *path = lgx_in_fs(l, to); int rc = vfs_stat(l->v, path, &e, err, errlen); if (!rc) {
        const LgxFile *f = lgx_file(&l->laid, to); if (e.kind != VFS_FILE) return vu_fail(err, errlen, VU_E_EXISTS, "%s: something else than a file has this name", path);
        if (!replace && (!f || strcmp(rel, to))) return vu_fail(err, errlen, VU_E_EXISTS, "%s is there already ('replace' puts this one in its place)", path);
        if (!replace && (f->id != e.id || f->size != e.size || f->time != e.mtime)) return vu_fail(err, errlen, VU_E_CONFLICT, "%s has changed since this was built. 'look' shows both", path);
    } else if (rc != VU_E_NOTFOUND) return rc;
    else for (const char *s = strchr(to, '/'); s; s = strchr(s + 1, '/')) { const char *d = lgx_in_fs(l, lgx_keep(l, to, (size_t)(s - to))); VfsItem i; memset(&i, 0, sizeof i); i.kind = VFS_FOLDER; i.path = d; i.letters = -1; GT_TRY(vfs_many(l->v, &i, 1, NULL, err, errlen)); }
#ifdef _WIN32
    const int run = lgx_ends(rel, ".exe");
#else
    const int run = (st.st_mode & 0100) != 0;
#endif
    GT_TRY(lgx_copy_in(l, rel, path, run)); if ((*n)++) vu_s(o, ","); vu_q(o, to); return VU_OK;
}
static int lgx_bring(Lgx *l, const char *rel, const char *to, int replace, WJBuf *o) { uint32_t n = 0; return lgx_bring_one(l, rel, to, replace, o, &n); }
static int lgx_copy(Lgx *l) { LX_E; GT_TRY(lgx_walk(l)); GT_TRY(lgx_open(l)); GT_TRY(lgx_laid_read(l)); return l->laid.n ? VU_OK : vu_fail(err, errlen, VU_E_NOTFOUND, "nothing of %s was built yet", l->folder); }      /* as the last run left it */
static int lgx_keep_it(Lgx *l, WJBuf *o) {
    const char *path = lgx_rel(l, "path", 1), *to = path ? lgx_rel(l, "to", 0) : NULL; const int replace = lp_flag(l->q, "replace"); if (l->q->rc) return l->q->rc;
    GT_TRY(lgx_copy(l)); vu_s(o, "{\"files\":["); const int rc = lgx_bring(l, path, to ? to : path, replace, o); vu_s(o, "]}"); (void)lgx_audit(l, "code.keep", path, rc); return rc;
}
static void lgx_shown(WJBuf *o, const char *key, const uint8_t *p, uint64_t n, int there) { vu_f(o, "%s\"%s\":", o->p[o->n - 1] == '{' ? "" : ",", key); if (there && n <= 4u << 20 && !memchr(p, 0, (size_t)n) && wj_utf8(p, n)) wj_quote(p, n, 0, o); else vu_s(o, "null"); }
static int lgx_look(Lgx *l, WJBuf *o) {
    LX_E; const char *path = lgx_rel(l, "path", 1); if (!path) return l->q->rc;
    GT_TRY(lgx_copy(l)); WJBuf was = {NULL, 0, 0}; V9Stat st; uint8_t *p = NULL; uint64_t n = 0; const LgxFile *f = lgx_file(&l->now, path); const int in = f && f->kind != 'l' && f->size <= 4u << 20, out = lgx_real(l, path, &st) && V9_ISREG(st.st_mode) && st.st_size <= 4 << 20; int rc = in ? lgx_get(l, path, 4u << 20, &was) : VU_OK; if (!rc && out) rc = vu_get_file(lgx_at(l, l->src, path), 4u << 20, &p, &n, err, errlen);
    if (!rc) { vu_s(o, "{"); lgx_shown(o, "was", was.p ? was.p : (const uint8_t *)"", was.n, in); lgx_shown(o, "now", p ? p : (const uint8_t *)"", n, out); vu_s(o, "}"); }
    free(was.p); free(p); return rc;
}
static int lgx_clean(Lgx *l, WJBuf *o) {
    LX_E; const int all = lp_flag(l->q, "all"); if (l->q->rc) return l->q->rc;
    if (!all) { GT_TRY(lgx_open(l)); lgx_wipe(l->work); vu_s(o, "{\"done\":true}"); return VU_OK; }
    GT_TRY(lgx_homes(l)); uint32_t busy = 0; char *w = vu_path(l->home, "work"), **n = NULL, no[200]; const int64_t m = sys_names(w, &n);
    for (int64_t k = 0; k < m; k++) { char *d = vu_path(w, n[k]), *c = vu_path(d, "copy"); W5Lock lock; if (strlen(n[k]) == 32 && gt_hex(n[k], 32)) { if (vu_lock(c, 0, &lock, no, sizeof no)) busy++; else { if (lgx_quiet(d)) busy++; else lgx_wipe(d); vu_unlock(&lock); } } free(d); free(c); free(n[k]); }
    if (m >= 0) free(n);
    free(w); if (!busy) { char *s = lgx_store(l); xtn_clear(s, 0); free(s); }
    if (busy) return vu_fail(err, errlen, VU_E_BUSY, "%u copies are in use, and stay, with all that was installed", busy);
    vu_s(o, "{\"done\":true}"); return VU_OK;
}

/* ================================================================ looking */

static int lgx_config_say(Lgx *l, WJBuf *o) {
    LX_E; GT_TRY(lgx_config(l, 0)); const LgxConf *c = &l->c; if (!c->there) return vu_fail(err, errlen, VU_E_NOTFOUND, "%s has no code.yaml. 'languages' proposes one", l->folder);
    vu_f(o, "{\"file\":\"%s\",\"ok\":%s,\"mistakes\":[", c->name, c->nwrong ? "false" : "true"); for (uint32_t k = 0; k < c->nwrong; k++) { vu_f(o, "%s{\"line\":%u,\"text\":", k ? "," : "", c->wrong[k].line); vu_q(o, c->wrong[k].text); vu_s(o, "}"); }
    vu_s(o, "],\"languages\":["); for (uint32_t k = 0; k < c->nwant; k++) { vu_s(o, k ? ",{" : "{"); lgx_key(o, "name", lgx_lang[c->want[k].lang].name); lgx_key(o, "version", c->want[k].version); vu_s(o, "}"); }
    vu_s(o, "],\"tasks\":["); for (uint32_t k = 0; k < c->ntask; k++) { const LgxTask *t = &c->task[k]; vu_s(o, k ? ",{" : "{"); lgx_key(o, "name", t->name); const struct { const char *key; const char *const *p; uint32_t n; } w[] = {{"run", t->run, t->nrun}, {"needs", t->needs, t->nneeds}, {"out", t->out, t->nout}}; for (int i = 0; i < 3; i++) { vu_f(o, ",\"%s\":[", w[i].key); for (uint32_t z = 0; z < w[i].n; z++) { if (z) vu_s(o, ","); vu_q(o, w[i].p[z]); } vu_s(o, "]"); } vu_f(o, ",\"network\":%s}", t->net ? "true" : "false"); }
    vu_s(o, "]}"); return VU_OK;
}
static int lgx_languages_say(Lgx *l, WJBuf *o) {
    LX_E; GT_TRY(lgx_walk(l)); WJBuf t = {NULL, 0, 0}, lib = {NULL, 0, 0}; char *const e = l->err; int any = 0; (void)e; vu_s(o, "{\"languages\":["); vu_s(&t, "format: 1\nlanguages:\n");
    for (int k = 0; k < LGX_LANGS; k++) {
        uint32_t n = 0; for (uint32_t i = 0; i < l->now.n; i++) n += !strstr(l->now.p[i].path, "node_modules/") && lgx_lang_file(l->now.p[i].path) == k;
        if (!n) continue;
        int tool = -1; char why[400]; GT_TRY(lgx_lang_tool(l, k, &tool, why, sizeof why)); vu_s(o, any++ ? ",{" : "{"); lgx_key(o, "name", lgx_lang[k].name); vu_f(o, ",\"files\":%u", n); lgx_key(o, "tool", lgx_tool[tool >= 0 ? tool : lgx_lang[k].tool[0]].k.name); vu_f(o, ",\"on\":%s", tool >= 0 ? "true" : "false"); lgx_key(o, "site", lgx_tool[lgx_lang[k].tool[0]].k.site); vu_s(o, "}");
        if (tool >= 0) { char v[40]; snprintf(v, sizeof v, "%s", l->t[tool].number); char *dot = strchr(v, '.'); if (dot && (dot = strchr(dot + 1, '.'))) *dot = 0; vu_f(&t, "  %s: {version: \">=%s\"}\n", lgx_lang[k].name, v); } else vu_f(&t, "  %s: {}\n", lgx_lang[k].name);
        for (uint32_t i = 0; lgx_lang[k].lock && i < l->now.n; i++) if (!strcmp(l->now.p[i].path, lgx_lang[k].list[0]) && !(k == LL_JS && lgx_file(&l->now, "tsconfig.json"))) vu_f(&lib, "  %s: {file: %s}\n", lgx_lang[k].name, l->now.p[i].path);
    }
    if (!any) t.n -= strlen("languages:\n");
    if (lib.n) { vu_s(&t, "libraries:\n"); wjb_put(&t, lib.p, lib.n); }
    vu_s(o, "],\"text\":"); wj_quote(t.p, t.n, 0, o); vu_s(o, "}"); free(t.p); free(lib.p); return VU_OK;
}
static int lgx_tools(WJBuf *o) {
    vu_s(o, "["); for (int t = 0; t < LGX_TOOLS; t++) { char *p = NULL, not[600] = ""; if (xtn_choice(&lgx_tool[t].k, &p, not, sizeof not) && !*not) snprintf(not, sizeof not, "it cannot be read"); if (t) vu_s(o, ","); char *f = p ? NULL : lgx_find(t); const char *at = p ? p : f; char number[40] = ""; if (p) { Lgx x; char no[300]; memset(&x, 0, sizeof x); x.err = no; x.errlen = sizeof no; (void)lgx_version(&x, t, p, number); } vu_f(o, "{\"name\":\"%s\",\"on\":%s", lgx_tool[t].k.name, p ? "true" : "false"); lgx_key(o, "path", at); lgx_key(o, "version", *number ? number : NULL); lgx_key(o, "site", lgx_tool[t].k.site); lgx_key(o, "why", *not ? not : NULL); vu_s(o, "}"); free(p); free(f); }      /* why: linked, but another program than at the yes: that one does not stop the list */
    vu_s(o, "]"); return VU_OK;
}
static int lgx_switch(LpOpt *q, int on, WJBuf *o) {
    char *const err = q->err; const size_t errlen = q->errlen; const char *name = lp_text(q, "name"), *path = lp_text(q, "path"); if (q->rc) return q->rc; if (!name) return lp_bad(q, "name", "given"); const int all = !strcmp(name, "all"), k = all ? -1 : !strcmp(name, "cpp") ? LT_GXX : !strcmp(name, "c") ? LT_GCC : !strcmp(name, "javascript") || !strcmp(name, "typescript") ? LT_NODE : lgx_tool_of(name);
    if (!all && k < 0) return lp_bad(q, "name", "one of: gcc g++ clang clang++ rust go python node make cmake ninja curl xz, or all");
    if (path && (all || (*path != '/' && !(path[0] && path[1] == ':')))) return lp_bad(q, "path", "a whole path, for one program");
    GT_TRY(xtn_own(err, errlen)); for (int t = all ? 0 : k; t < (all ? LGX_TOOLS : k + 1); t++) {
        if (!on) { GT_TRY(xtn_choose(&lgx_tool[t].k, NULL, err, errlen)); continue; }
        char *p = path ? vu_dup(path, strlen(path)) : lgx_find(t), said[300]; if (path && t == LT_RUST) { char *r = lgx_rustup(path); if (r) { free(p); p = r; if (!*p) { free(p); return vu_fail(err, errlen, VU_E_NOTFOUND, "%s is the switch of rustup, and no version is set in it (rustup default stable)", path); } } }
        if (!p) { if (all) continue; return vu_fail(err, errlen, VU_E_NOTFOUND, "%s was not found on this computer. Vcol does not come with it; it is at %s. If it is somewhere else, say 'path'", name, lgx_tool[t].k.site); }
        int rc = xtn_ok(p, err, errlen); if (!rc) rc = xtn_version(&lgx_tool[t].k, p, lgx_tool[t].ask, said, sizeof said, err, errlen); if (!rc) rc = xtn_choose(&lgx_tool[t].k, p, err, errlen); free(p); if (rc && !all) return rc;      /* all: one that is no real one is left out */
    }
    return lgx_tools(o);
}

/* ================================================================ something of Vcol's own, from folders of the disk */

static int lgx_inside(const char *top, const char *p) { const size_t n = strlen(top); return !strncmp(top, p, n) && (!p[n] || p[n] == '/' || p[n] == '\\' || (n && (top[n - 1] == '/' || top[n - 1] == '\\'))); }
int vcol_code_glue(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; LpOpt q; int rc = lp_open(&q, ask, n, " tool words source library out limit_s ", err, errlen); static const char *const need[] = {"source", "library", "out"}; const char *dir[3] = {NULL, NULL, NULL}, **words = NULL; char *real[3] = {NULL, NULL, NULL}; int t = -1, ok = 0;
    Lgx l; memset(&l, 0, sizeof l); l.q = &q; l.err = err; l.errlen = errlen; l.start = sys_mono_ms(); l.limit_ms = 300000; l.folder = "the glue";
    if (!rc) {
        const char *tool = lp_text(&q, "tool"); for (int k = 0; k < 3; k++) dir[k] = lp_text(&q, need[k]);
        const int64_t w = ov_get(&q.d, q.x, "words"); const int64_t most = lp_in(&q, q.x, "limit_s", 300, 1, 3600); rc = q.rc; if (!rc) l.limit_ms = (uint64_t)most * 1000;
        if (!rc) { t = tool ? lgx_tool_of(tool) : -1; if (t != LT_GCC && t != LT_GXX && t != LT_CLANG && t != LT_CLANGXX && t != LT_RUST) rc = lp_bad(&q, "tool", "one of: gcc g++ clang clang++ rust"); }
        for (int k = 0; k < 3 && !rc; k++) { V9Stat st; if (!dir[k]) { if (k != 1) rc = lp_bad(&q, need[k], "given"); continue; } real[k] = mde_real(dir[k]); if (!real[k] || v9_stat(real[k], &st) || !V9_ISDIR(st.st_mode)) rc = lp_bad(&q, need[k], "a folder that is there"); }
        for (int k = 0; k < 2 && !rc; k++) if (real[k] && (lgx_inside(real[k], real[2]) || lgx_inside(real[2], real[k]))) rc = lp_bad(&q, "out", "a folder of its own, apart from source and library");
        if (!rc && (w < 0 || q.d.node[w].t != WJ_ARR || !q.d.node[w].n || q.d.node[w].n > 4000)) rc = lp_bad(&q, "words", "a list of 1 to 4000 words");
        if (!rc) { words = (const char **)edit_xcalloc((q.d.node[w].n + 2ull) * sizeof *words); uint64_t c = (uint64_t)w + 1; for (uint32_t k = 0; k < q.d.node[w].n && !rc; k++, c = wj_next(&q.d, c)) { if (q.d.node[c].t != WJ_STR || memchr(q.d.text + q.d.node[c].v.s.a, 0, (size_t)q.d.node[c].v.s.b)) rc = lp_bad(&q, "words", "texts"); else words[k + 1] = lgx_keep(&l, (const char *)q.d.text + q.d.node[c].v.s.a, (size_t)q.d.node[c].v.s.b); } }
    }
    if (!rc) { char why[600]; rc = lgx_have(&l, t, NULL, NULL, &ok, why, sizeof why); if (!rc && !ok) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s", why); }
    if (!rc && t == LT_RUST) { char why[600]; int c = 0; rc = lgx_have(&l, LT_GCC, NULL, NULL, &c, why, sizeof why); if (!rc && !c) rc = lgx_have(&l, LT_CLANG, NULL, NULL, &c, why, sizeof why); if (!rc && !c) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "Rust needs gcc or clang to link: %s", why); }
    if (!rc) { uint8_t h[32]; WJBuf b = {NULL, 0, 0}; vu_f(&b, "glue\n%s", real[2]); sha256(b.p, b.n, h); lgx_hex(h, 16, l.id); memcpy(l.tid, l.id, sizeof l.tid); free(b.p); rc = lgx_open(&l); }      /* a second one into the same folder at the same time gets VU_E_BUSY */
    if (!rc) {
        const char *const into[] = {real[2], NULL}; LgxDone r; LgxDo d; memset(&d, 0, sizeof d); words[0] = l.t[t].path; d.words = words; d.in = real[0]; d.write = into; d.read = real[1];
        free(l.src); l.src = vu_dup(real[0], strlen(real[0]));       /* lgx_go lets it be read, and only that */
        rc = lgx_go(&l, &d, &r);
        if (!rc) {
            vu_f(out, "{\"ok\":%s,\"code\":%d,\"ms\":%llu", !r.code && !*r.ended ? "true" : "false", r.code, VU_U(r.ms)); lgx_key(out, "ended", *r.ended ? r.ended : NULL); vu_s(out, ",\"text\":"); gt_quote(out, r.text.p, r.text.n);
            vu_f(out, ",\"more\":%s,\"locks\":[%s%s%s]}", r.more ? "true" : "false", l.held & 1 ? "\"files\"" : "", l.held == 3 ? "," : "", l.held & 2 ? "\"network\"" : ""); free(r.text.p);
        }
    }
    lgx_close(&l); free((void *)words); for (int k = 0; k < 3; k++) free(real[k]);
    if (rc) out->n = 0;
    lp_close(&q); return rc;
}

/* ================================================================ */

int vcol_code(Vfs *v, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    static const struct { const char *name, *keys; int folder, far; } jobs[] = {{"tools", " do ", 0, 0}, {"on", " do name path ", 0, 0}, {"off", " do name ", 0, 0}, {"builders", " do ", 0, 0}, {"allow", " do user ", 0, 0}, {"forbid", " do user ", 0, 0}, {"clean", " do folder all far user ", 1, 0},
        {"languages", " do folder far user ", 1, 1}, {"config", " do folder far user ", 1, 1}, {"plan", " do folder far user ", 1, 1}, {"install", " do folder plan far user ", 1, 0}, {"lock", " do folder language far user ", 1, 0}, {"trust", " do folder state strict less far user ", 1, 0}, {"distrust", " do folder far user ", 1, 0},
        {"check", " do folder file args input limit_s far user ", 1, 1}, {"build", " do folder file args input limit_s far user ", 1, 1}, {"test", " do folder file args input limit_s far user ", 1, 1}, {"run", " do folder file args input limit_s far user ", 1, 1}, {"task", " do folder name args input limit_s far user ", 1, 1}, {"look", " do folder path far user ", 1, 1}, {"keep", " do folder path to replace far user ", 1, 1}};
    VU_ERR; LpOpt q; int rc = lp_open(&q, ask, n, " do folder name path user all plan language state strict less far file args input limit_s to replace ", err, errlen); size_t k = 0; const char *what = rc ? NULL : lp_text(&q, "do"); if (!rc) rc = q.rc;
    if (!rc) { while (k < sizeof jobs / sizeof *jobs && (!what || strcmp(what, jobs[k].name))) k++; rc = k == sizeof jobs / sizeof *jobs ? lp_bad(&q, "do", "one of those in code.h") : lp_known(&q, q.x, jobs[k].keys); }
    if (!rc && !jobs[k].folder) {
        const char *user = lp_text(&q, "user"); rc = q.rc; if (rc) {} else if (!strcmp(what, "tools")) rc = lgx_tools(out); else if (*what == 'o') rc = lgx_switch(&q, !strcmp(what, "on"), out); else if (!strcmp(what, "builders")) rc = lgx_builders(out, NULL, NULL, err, errlen);
        else if (!user || !*user || strlen(user) > 200) rc = lp_bad(&q, "user", "given"); else { const WJBuf yes = {NULL, 0, 0}; if (!(rc = lgx_list_set("builders", user, *what == 'a' ? &yes : NULL, err, errlen))) rc = lgx_builders(out, NULL, NULL, err, errlen); }
        lp_close(&q); return rc;
    }
    if (!rc) {
        Lgx l; memset(&l, 0, sizeof l); l.v = v; l.q = &q; l.err = err; l.errlen = errlen; l.start = sys_mono_ms(); l.limit_ms = 3600000; l.far = lp_flag(&q, "far"); l.user = lp_text(&q, "user"); const char *folder = lp_text(&q, "folder"); const int all = !strcmp(what, "clean") && lp_flag(&q, "all"); rc = q.rc;
        if (!rc && !v && !all) rc = vu_fail(err, errlen, VU_E_ARG, "'%s' needs a file system", what);
        if (!rc && !all && (!folder || *folder != '/' || (folder[1] && !gt_path_ok(folder + 1)))) rc = lp_bad(&q, "folder", "a folder, as in /code");
        if (!rc && l.user && !l.far) rc = lp_bad(&q, "user", "allowed without 'far'");
        if (!rc && l.far) { int is = 0; if (!l.user || !*l.user) rc = lp_bad(&q, "user", "given with 'far'"); else if (!jobs[k].far) rc = vu_fail(err, errlen, VU_E_PERM, "'%s' only by who sits at the computer of the service: vcol dev", what); else if (!(rc = lgx_builders(NULL, l.user, &is, err, errlen)) && !is) rc = vu_fail(err, errlen, VU_E_PERM, "%s may not build here. Who manages the service can allow it there: vcol dev allow %s", l.user, l.user); }
        l.folder = all && !folder ? "/" : folder;
        if (rc) {} else if (!strcmp(what, "languages")) rc = lgx_languages_say(&l, out); else if (!strcmp(what, "config")) rc = lgx_config_say(&l, out); else if (!strcmp(what, "plan")) rc = lgx_plan_say(&l, out);
        else if (!strcmp(what, "install")) { rc = lgx_install(&l, out); (void)lgx_audit(&l, "code.install", lp_text(&q, "plan"), rc); } else if (!strcmp(what, "lock")) rc = lgx_lock(&l, out);
        else if (!strcmp(what, "trust")) { rc = lgx_trust(&l, out); if (lp_text(&q, "state")) (void)lgx_audit(&l, "code.trust", lp_flag(&q, "less") ? "less" : "", rc); } else if (!strcmp(what, "distrust")) { if (!(rc = lgx_ids(&l)) && !(rc = lgx_list_set("trust", l.tid, NULL, err, errlen))) vu_s(out, "{\"trusted\":false}"); (void)lgx_audit(&l, "code.distrust", "", rc); }
        else if (!strcmp(what, "clean")) rc = lgx_clean(&l, out); else if (!strcmp(what, "keep")) rc = lgx_keep_it(&l, out); else if (!strcmp(what, "look")) rc = lgx_look(&l, out); else rc = lgx_work(&l, what, out);
        lgx_close(&l);
    }
    if (rc) out->n = 0;
    lp_close(&q); return rc;
}
