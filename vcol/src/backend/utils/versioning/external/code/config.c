/* config.c: code.yaml, read and checked. Part of code.c */
#define LGX_CONF_MOST (1u << 20)
typedef struct { int lang, tool /* -1: any that fits */; const char *version; } LgxWant;
typedef struct { const char *name, *platform, *url, *sha, *bin; int lang; } LgxSource;
typedef struct { const char *name, *in, *const *run, *const *needs, *const *out; uint32_t nrun, nneeds, nout; int net, mark; } LgxTask;
typedef struct { int lang; const char *file; } LgxList;
typedef struct { uint32_t line; const char *text; } LgxWrong;
typedef struct {
    const char *name; int there; LgxWant *want; LgxSource *source; LgxTask *task; LgxList *list; LgxWrong *wrong; const char *const *system, **env; uint32_t nwant, nsource, ntask, nlist, nwrong, nsystem, nenv, minutes, threads; uint64_t memory /* MiB */;
} LgxConf;
typedef struct Lgx Lgx;
static const char *lgx_keep(Lgx *l, const char *s, size_t n);
typedef struct { Lgx *l; LpOpt o; LgxConf *c; const char *text; char no[300]; } LgxRead;
#define LGX_ADD(list, n, one) do { (list) = edit_xrealloc((list), ((n) + 1) * sizeof *(list)); (list)[(n)++] = (one); } while (0)

/* the line on which a key stands: each one is looked for behind the one before it. 0: nowhere */
static uint32_t lgx_line(const char *text, const char *const *key, int n) {
    const char *at = text; for (int k = 0; k < n && key[k]; k++) {
        const size_t len = strlen(key[k]); const char *p = at, *found = NULL;
        while ((p = strstr(p, key[k]))) { const char *e = p + len; if (*e == '"' || *e == '\'') e++; while (*e == ' ') e++; const char b = p > text ? p[-1] : '\n'; if (*e == ':' && strchr(" \n\t{,\"'", b)) { found = p; break; } p++; }
        if (!found) { if (!k) return 0; break; }
        at = found + (k + 1 < n && key[k + 1] ? len : 0);
    }
    uint32_t line = 1; for (const char *p = text; p < at; p++) line += *p == '\n';
    return line;
}
static void lgx_wrong(LgxRead *r, const char *a, const char *b, const char *c, const char *format, ...) {
    char t[400]; va_list v; va_start(v, format); vsnprintf(t, sizeof t, format, v); va_end(v); const char *const key[] = {a, b, c};
    if (r->c->nwrong < 50) LGX_ADD(r->c->wrong, r->c->nwrong, ((LgxWrong){a ? lgx_line(r->text, key, 3) : 0, lgx_keep(r->l, t, strlen(t))}));
}
/* members of an object: k from 0 on; the key and its value */
static int64_t lgx_member(LgxRead *r, int64_t x, uint32_t k, const char **key) {
    const WJDoc *d = &r->o.d; if (x < 0 || d->node[x].t != WJ_OBJ || 2 * k >= d->node[x].n) return -1;
    uint64_t at = (uint64_t)x + 1; for (uint32_t i = 0; i < 2 * k; i++) at = wj_next(d, at);
    char *t = NULL; if (port_text(d->text + d->node[at].v.s.a, d->node[at].v.s.b, &t, r->no, sizeof r->no)) *key = "?"; else { *key = lgx_keep(r->l, t, strlen(t)); free(t); }
    return (int64_t)wj_next(d, at);
}
static const char *lgx_text(LgxRead *r, int64_t x, const char *a, const char *b, const char *c, int must) {
    const WJDoc *d = &r->o.d; char *t = NULL; if (x < 0 || d->node[x].t == WJ_NULL) { if (must) lgx_wrong(r, a, b, c, "%s is missing", c ? c : b ? b : a); return NULL; }
    if (d->node[x].t != WJ_STR) { lgx_wrong(r, a, b, c, d->node[x].t == WJ_FLOAT || d->node[x].t == WJ_INT ? "put it in quotes: as a number, 1.10 would be 1.1" : "a text is needed here"); return NULL; }
    if (port_text(d->text + d->node[x].v.s.a, d->node[x].v.s.b, &t, r->no, sizeof r->no) || !*t) { free(t); lgx_wrong(r, a, b, c, "an empty text, or one that cannot be used"); return NULL; }
    const char *o = lgx_keep(r->l, t, strlen(t)); free(t); return o;
}
static const char *const *lgx_words(LgxRead *r, int64_t x, const char *a, const char *b, const char *c, uint32_t *n) {
    const WJDoc *d = &r->o.d; *n = 0; if (x < 0 || d->node[x].t == WJ_NULL) return NULL;
    if (d->node[x].t != WJ_ARR || !d->node[x].n || d->node[x].n > 2000) { lgx_wrong(r, a, b, c, "a list is needed here, as [one, two]"); return NULL; }
    const char **o = NULL; uint32_t m = 0; uint64_t at = (uint64_t)x + 1; for (uint32_t k = 0; k < d->node[x].n; k++, at = wj_next(d, at)) { const char *t = lgx_text(r, (int64_t)at, a, b, c, 1); if (!t) { free((void *)o); return NULL; } LGX_ADD(o, m, t); }
    LGX_ADD(o, m, NULL); *n = m - 1; return (const char *const *)o;   /* freed with the configuration */
}
static int lgx_in(const char *p) { return gt_file_ok(p) && !strchr(p, '\\') && !strchr(p, ':'); }      /* a path that stays in the folder */
static int lgx_plain(const char *s) { const size_t n = strlen(s); if (!n || n > 60) return 0; for (; *s; s++) if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || *s == '_' || *s == '-' || (*s == '.' && n > 1))) return 0; return 1; }
static int lgx_env_ok(const char *k) {                                /* nothing that decides what is loaded or started, nor where the private folders are */
    static const char *const no[] = {"PATH", "HOME", "SHELL", "IFS", "ENV", "BASH_ENV", "CDPATH", "TMPDIR", "TMP", "TEMP", "USERPROFILE", "APPDATA", "LOCALAPPDATA", "SYSTEMROOT", "COMSPEC", "PATHEXT", "PERL5LIB", "PERL5OPT", "NODE_OPTIONS", "NODE_PATH", "GCC_EXEC_PREFIX", "COMPILER_PATH", "LIBRARY_PATH", "CC", "CXX", "LD", "AR"},
        *const begin[] = {"LD_", "DYLD_", "PYTHON", "RUSTC", "RUSTUP", "CARGO_HOME", "CARGO_BUILD_RUSTC", "CARGO_NET", "CARGO_REGISTR", "GOROOT", "GOPATH", "GOBIN", "GOPROXY", "GOTOOLCHAIN", "GOFLAGS", "GOENV", "GOMODCACHE", "GOCACHE", "GONO", "GOSUM", "GOPRIVATE", "NPM_CONFIG", "PIP_", "XDG_", "VCOL_", "HTTP_PROXY", "HTTPS_PROXY", "ALL_PROXY", "GIT_", "SSL_", "CURL_"};
    if (!*k || strlen(k) > 100 || (*k >= '0' && *k <= '9')) return 0;
    for (const char *p = k; *p; p++) if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_')) return 0;
    for (size_t i = 0; i < sizeof no / sizeof *no; i++) if (!strcasecmp(k, no[i])) return 0;
    for (size_t i = 0; i < sizeof begin / sizeof *begin; i++) if (!strncasecmp(k, begin[i], strlen(begin[i]))) return 0;
    return 1;
}
static int lgx_url_ok(const char *u) { if (strncmp(u, "https://", 8) || strlen(u) > 2000 || !u[8] || u[8] == '/') return 0; const char *e = u + 8 + strcspn(u + 8, "/?#"); for (const char *p = u; *p; p++) if ((uint8_t)*p <= 32 || *p == 127 || *p == '"' || *p == '\\' || *p == '<' || *p == '>' || *p == '{' || *p == '[' || (*p == '@' && p < e)) return 0; return 1; }

static void lgx_languages(LgxRead *r, int64_t x) {
    const char *name, *key; for (uint32_t k = 0; ; k++) {
        const int64_t v = lgx_member(r, x, k, &name); if (v < 0) return;
        LgxWant w = {lgx_lang_of(name), -1, NULL}; if (w.lang < 0) { lgx_wrong(r, "languages", name, NULL, "%s: this language is not known here: c, cpp, rust, go, python, javascript, typescript", name); continue; }
        if (r->o.d.node[v].t != WJ_OBJ && r->o.d.node[v].t != WJ_NULL) { lgx_wrong(r, "languages", name, NULL, "%s: as in {version: \"3.13\"}, or {}", name); continue; }
        for (uint32_t i = 0; ; i++) {
            const int64_t y = lgx_member(r, v, i, &key); if (y < 0) break;
            if (!strcmp(key, "version")) { w.version = lgx_text(r, y, "languages", name, key, 1); if (w.version && !lgx_want_ok(w.version)) lgx_wrong(r, "languages", name, key, "%s: a version is as \"1.92\", \">=13\" or \"=3.13.2\"", w.version); }
            else if (!strcmp(key, "tool")) { const char *t = lgx_text(r, y, "languages", name, key, 1); if (!t) continue; for (int z = 0; z < 2; z++) if (lgx_lang[w.lang].tool[z] >= 0 && !strcmp(t, lgx_tool[lgx_lang[w.lang].tool[z]].k.name)) w.tool = lgx_lang[w.lang].tool[z]; if (w.tool < 0) lgx_wrong(r, "languages", name, key, "%s is no program for %s", t, name); }
            else lgx_wrong(r, "languages", name, key, "'%s' is not known here: tool, version", key);
        }
        LGX_ADD(r->c->want, r->c->nwant, w);
    }
}
static void lgx_libraries(LgxRead *r, int64_t x) {
    const char *name, *key; for (uint32_t k = 0; ; k++) {
        const int64_t v = lgx_member(r, x, k, &name); if (v < 0) return;
        if (!strcmp(name, "system")) { r->c->system = lgx_words(r, v, "libraries", name, NULL, &r->c->nsystem); for (uint32_t i = 0; i < r->c->nsystem; i++) if (*r->c->system[i] == '-' || strspn(r->c->system[i], "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+-._:@/") != strlen(r->c->system[i])) { lgx_wrong(r, "libraries", name, NULL, "%s is no name of a package", r->c->system[i]); r->c->nsystem = 0; } continue; }
        LgxList w = {lgx_lang_of(name), NULL}; if (w.lang < 0 || !lgx_lang[w.lang].lock) { lgx_wrong(r, "libraries", name, NULL, "%s: there are libraries for rust, go, python, javascript, typescript and system", name); continue; }
        for (uint32_t i = 0; ; i++) { const int64_t y = lgx_member(r, v, i, &key); if (y < 0) break; if (strcmp(key, "file")) lgx_wrong(r, "libraries", name, key, "'%s' is not known here: file", key); else w.file = lgx_text(r, y, "libraries", name, key, 1); }
        if (!w.file) { lgx_wrong(r, "libraries", name, NULL, "%s: as in {file: %s}", name, lgx_lang[w.lang].list[0]); continue; }
        if (!lgx_in(w.file)) { lgx_wrong(r, "libraries", name, "file", "%s leads out of the folder", w.file); continue; }
        if (w.lang != LL_PYTHON && strcmp(lgx_base(w.file), lgx_lang[w.lang].list[0])) { lgx_wrong(r, "libraries", name, "file", "%s: for %s this is a file with the name %s", w.file, name, lgx_lang[w.lang].list[0]); continue; }
        if (w.lang == LL_PYTHON && !lgx_ends(w.file, ".txt")) { lgx_wrong(r, "libraries", name, "file", "%s: a list for pip, with .txt at its end", w.file); continue; }
        if (w.lang == LL_TS) { int same = 0; for (uint32_t i = 0; i < r->c->nlist; i++) same |= r->c->list[i].lang == LL_JS && !strcmp(r->c->list[i].file, w.file); if (same) continue; }
        LGX_ADD(r->c->list, r->c->nlist, w);
    }
}
static void lgx_sources(LgxRead *r, int64_t x) {
    const char *name, *on, *key; for (uint32_t k = 0; ; k++) {
        const int64_t v = lgx_member(r, x, k, &name); if (v < 0) return;
        if (!lgx_plain(name)) { lgx_wrong(r, "sources", name, NULL, "%s: letters, digits, - and _", name); continue; }
        if (r->o.d.node[v].t != WJ_OBJ) { lgx_wrong(r, "sources", name, NULL, "%s: as in {linux-x86_64: {url: .., sha256: ..}}", name); continue; }
        for (uint32_t p = 0; ; p++) {
            const int64_t w = lgx_member(r, v, p, &on); if (w < 0) break;
            LgxSource s = {name, on, NULL, NULL, NULL, lgx_lang_of(name)}; if (!lgx_platform_ok(on)) { lgx_wrong(r, "sources", name, on, "%s: linux-, macos- or windows- with x86_64 or arm64, or any", on); continue; }
            for (uint32_t i = 0; ; i++) {
                const int64_t y = lgx_member(r, w, i, &key); if (y < 0) break;
                if (!strcmp(key, "url")) s.url = lgx_text(r, y, name, on, key, 1); else if (!strcmp(key, "sha256")) s.sha = lgx_text(r, y, name, on, key, 1); else if (!strcmp(key, "bin")) s.bin = lgx_text(r, y, name, on, key, 1); else lgx_wrong(r, name, on, key, "'%s' is not known here: url, sha256, bin", key);
            }
            if (!s.url || !lgx_url_ok(s.url)) { lgx_wrong(r, name, on, "url", "an address that begins with https:// is needed, without a name or password in it"); continue; }
            if (!s.sha || strlen(s.sha) != 64 || !gt_hex(s.sha, 64)) { lgx_wrong(r, name, on, "sha256", "the SHA-256 of the file is needed, 64 of 0-9 a-f: without it nothing is fetched"); continue; }
            if (s.lang >= 0 && !s.bin) { lgx_wrong(r, name, on, NULL, "bin is missing: where the program lies in the archive"); continue; }
            if (s.bin && !lgx_in(s.bin)) { lgx_wrong(r, name, on, "bin", "%s leads out of the archive", s.bin); continue; }
            LGX_ADD(r->c->source, r->c->nsource, s);
        }
    }
}
static void lgx_tasks(LgxRead *r, int64_t x) {
    const char *name, *key; for (uint32_t k = 0; ; k++) {
        const int64_t v = lgx_member(r, x, k, &name); if (v < 0) break;
        LgxTask t; memset(&t, 0, sizeof t); t.name = name; if (!lgx_plain(name)) { lgx_wrong(r, "tasks", name, NULL, "%s: letters, digits, - and _", name); continue; }
        for (uint32_t i = 0; ; i++) {
            const int64_t y = lgx_member(r, v, i, &key); if (y < 0) break;
            if (!strcmp(key, "run")) t.run = lgx_words(r, y, "tasks", name, key, &t.nrun); else if (!strcmp(key, "needs")) t.needs = lgx_words(r, y, "tasks", name, key, &t.nneeds); else if (!strcmp(key, "out")) t.out = lgx_words(r, y, "tasks", name, key, &t.nout);
            else if (!strcmp(key, "in")) { t.in = lgx_text(r, y, "tasks", name, key, 1); if (t.in && !lgx_in(t.in)) lgx_wrong(r, "tasks", name, key, "%s leads out of the folder", t.in); }
            else if (!strcmp(key, "network")) { const int is = r->o.d.node[y].t; if (is != WJ_TRUE && is != WJ_FALSE) lgx_wrong(r, "tasks", name, key, "true or false"); t.net = is == WJ_TRUE; }
            else lgx_wrong(r, "tasks", name, key, "'%s' is not known here: run, needs, out, in, network", key);
        }
        if (!t.nrun && !t.nneeds) { lgx_wrong(r, "tasks", name, NULL, "%s: run is missing, a list of words as [cargo, build]", name); }
        for (uint32_t i = 0; i < t.nout; i++) if (!lgx_in(t.out[i])) { lgx_wrong(r, "tasks", name, "out", "%s leads out of the folder", t.out[i]); break; }
        LGX_ADD(r->c->task, r->c->ntask, t);
    }
}
static LgxTask *lgx_task(const LgxConf *c, const char *name) { for (uint32_t k = 0; k < c->ntask; k++) if (!strcmp(c->task[k].name, name)) return &c->task[k]; return NULL; }
static int lgx_round(LgxRead *r, LgxTask *t) {                        /* 1: it needs itself */
    if (t->mark) return t->mark == 1;
    t->mark = 1; for (uint32_t k = 0; k < t->nneeds; k++) { LgxTask *n = lgx_task(r->c, t->needs[k]); if (!n) lgx_wrong(r, "tasks", t->name, "needs", "%s: there is no such task", t->needs[k]); else if (lgx_round(r, n)) return 1; }
    t->mark = 2; return 0;
}
static uint64_t lgx_mib(const char *s) { char *e; const unsigned long long n = strtoull(s, &e, 10); if (e == s || *s < '0' || *s > '9' || n > 1 << 24) return 0; return (*e == 'G' || *e == 'g') && !e[1] ? n * 1024 : (*e == 'M' || *e == 'm') && !e[1] ? n : 0; }
static void lgx_conf_free(LgxConf *c) {
    for (uint32_t k = 0; k < c->ntask; k++) { free((void *)(uintptr_t)c->task[k].run); free((void *)(uintptr_t)c->task[k].needs); free((void *)(uintptr_t)c->task[k].out); }
    free((void *)(uintptr_t)c->system); free((void *)c->env); free(c->want); free(c->source); free(c->task); free(c->list); free(c->wrong); memset(c, 0, sizeof *c);
}
/* text ends with a zero byte. Mistakes are in c->wrong */
static void lgx_conf_read(Lgx *l, LgxConf *c, const char *name, const char *text, uint64_t n) {
    LgxRead r; memset(&r, 0, sizeof r); r.l = l; r.c = c; r.text = text; c->name = name; c->there = 1; c->minutes = 10; c->memory = 4096; c->threads = 1024; wj_init(&r.o.d); r.o.d.deep = 20;
    const char *key, *sub; const int64_t x = lgx_ends(name, ".json") ? wj_parse(&r.o.d, (const uint8_t *)text, n) : wy_parse(&r.o.d, (const uint8_t *)text, n); int format = 0;
    if (x < 0) { lgx_wrong(&r, NULL, NULL, NULL, "it cannot be read: %s", r.o.d.err); wj_free(&r.o.d); return; }
    if (r.o.d.node[x].t != WJ_OBJ) { lgx_wrong(&r, NULL, NULL, NULL, "it has to be as in  format: 1"); wj_free(&r.o.d); return; }
    for (uint32_t k = 0; ; k++) {
        const int64_t v = lgx_member(&r, x, k, &key); if (v < 0) break;
        const WJNode *y = &r.o.d.node[v]; static const char known[] = " languages libraries sources tasks env limits "; char seek[24]; snprintf(seek, sizeof seek, " %.20s ", key);
        if (!strcmp(key, "format")) { format = 1; if (y->t != WJ_INT || y->v.i != 1) lgx_wrong(&r, key, NULL, NULL, "only format 1 is known here"); continue; }
        if (strchr(key, ' ') || !strstr(known, seek)) { lgx_wrong(&r, key, NULL, NULL, "'%s' is not known here: format, languages, libraries, sources, tasks, env, limits", key); continue; }
        if (y->t == WJ_NULL) continue;
        if (y->t != WJ_OBJ) { lgx_wrong(&r, key, NULL, NULL, "%s: names with something behind each are needed here", key); continue; }
        if (!strcmp(key, "languages")) lgx_languages(&r, v); else if (!strcmp(key, "libraries")) lgx_libraries(&r, v); else if (!strcmp(key, "sources")) lgx_sources(&r, v); else if (!strcmp(key, "tasks")) lgx_tasks(&r, v);
        else for (uint32_t i = 0; ; i++) {
            const int64_t w = lgx_member(&r, v, i, &sub); if (w < 0) break;
            if (*key == 'e') {
                const char *t = lgx_text(&r, w, key, sub, NULL, 1); if (!t) continue;
                if (!lgx_env_ok(sub)) { lgx_wrong(&r, key, sub, NULL, "%s: Vcol sets this one, or it decides what is started", sub); continue; }
                char *a = vu_join(sub, "="), *b = vu_join(a, t); LGX_ADD(c->env, c->nenv, lgx_keep(l, b, strlen(b))); free(a); free(b);
            } else if (!strcmp(sub, "memory")) { const char *t = lgx_text(&r, w, key, sub, NULL, 1); if (t && (c->memory = lgx_mib(t)) < 64) lgx_wrong(&r, key, sub, NULL, "%s: as in 4G or 512M", t); }
            else if (!strcmp(sub, "minutes") || !strcmp(sub, "processes")) { const WJNode *z = &r.o.d.node[w]; const int m = *sub == 'm'; if (z->t != WJ_INT || z->v.i < 1 || z->v.i > (m ? 1440 : 30000)) lgx_wrong(&r, key, sub, NULL, "a number from 1 to %d", m ? 1440 : 30000); else if (m) c->minutes = (uint32_t)z->v.i; else c->threads = (uint32_t)z->v.i; }
            else lgx_wrong(&r, key, sub, NULL, "'%s' is not known here: minutes, memory, processes", sub);
        }
    }
    if (!format) lgx_wrong(&r, NULL, NULL, NULL, "the line  format: 1  is missing");
    for (uint32_t k = 0; k < c->ntask; k++) if (lgx_round(&r, &c->task[k])) { lgx_wrong(&r, "tasks", c->task[k].name, "needs", "%s needs itself in the end", c->task[k].name); break; }
    wj_free(&r.o.d);
}
