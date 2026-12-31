/* kinds.c: the languages and their programs. Part of code.c */
enum { LT_GCC, LT_GXX, LT_CLANG, LT_CLANGXX, LT_RUST, LT_GO, LT_PYTHON, LT_NODE, LT_MAKE, LT_CMAKE, LT_NINJA, LT_CURL, LT_XZ, LGX_TOOLS };
enum { LL_C, LL_CPP, LL_RUST, LL_GO, LL_PYTHON, LL_JS, LL_TS, LGX_LANGS };
#define LGX_FILES(...) (const char *const[]){__VA_ARGS__, NULL}
typedef struct { XtnKind k; const char *ask; int last; } LgxTool;     /* ask: how it says its version; last: the last number there is it, not the first */
static const char *const lgx_f_gcc[] = {"gcc", "cc", NULL}, *const lgx_f_gxx[] = {"g++", "c++", NULL}, *const lgx_f_clang[] = {"clang", NULL}, *const lgx_f_clangxx[] = {"clang++", NULL}, *const lgx_f_rust[] = {"rustc", NULL}, *const lgx_f_go[] = {"go", NULL},
    *const lgx_f_python[] = {"python3", "python", NULL}, *const lgx_f_node[] = {"node", NULL}, *const lgx_f_make[] = {"make", "gmake", NULL}, *const lgx_f_cmake[] = {"cmake", NULL}, *const lgx_f_ninja[] = {"ninja", NULL}, *const lgx_f_curl[] = {"curl", NULL}, *const lgx_f_xz[] = {"xz", NULL};
static const LgxTool lgx_tool[LGX_TOOLS] = {
    [LT_GCC] = {{"code-gcc", "gcc", "https://gcc.gnu.org", lgx_f_gcc, "gcc", "Free Software"}, "--version", 1}, [LT_GXX] = {{"code-g++", "g++", "https://gcc.gnu.org", lgx_f_gxx, "g++", NULL}, "--version", 1},
    [LT_CLANG] = {{"code-clang", "clang", "https://clang.llvm.org", lgx_f_clang, "clang version", NULL}, "--version", 0}, [LT_CLANGXX] = {{"code-clang++", "clang++", "https://clang.llvm.org", lgx_f_clangxx, "clang version", NULL}, "--version", 0},
    [LT_RUST] = {{"code-rust", "rust", "https://www.rust-lang.org", lgx_f_rust, "rustc ", NULL}, "--version", 0}, [LT_GO] = {{"code-go", "go", "https://go.dev", lgx_f_go, "go version", NULL}, "version", 0},
    [LT_PYTHON] = {{"code-python", "python", "https://www.python.org", lgx_f_python, "Python 3", NULL}, "--version", 0}, [LT_NODE] = {{"code-node", "node", "https://nodejs.org", lgx_f_node, "v", NULL}, "--version", 0},
    [LT_MAKE] = {{"code-make", "make", "https://www.gnu.org/software/make", lgx_f_make, "GNU Make", NULL}, "--version", 0}, [LT_CMAKE] = {{"code-cmake", "cmake", "https://cmake.org", lgx_f_cmake, "cmake version", NULL}, "--version", 0},
    [LT_NINJA] = {{"code-ninja", "ninja", "https://ninja-build.org", lgx_f_ninja, ".", NULL}, "--version", 0}, [LT_CURL] = {{"code-curl", "curl", "https://curl.se", lgx_f_curl, "curl ", NULL}, "--version", 0},
    [LT_XZ] = {{"code-xz", "xz", "https://tukaani.org/xz", lgx_f_xz, "XZ Utils", NULL}, "--version", 0}};

/* list: files that say that a folder is written in it, best first; the first one is that of its libraries. tool: best first, -1: none. lock: with versions and hashes */
typedef struct { const char *name, *shown; const char *const *end, *const *list; int tool[2]; const char *lock; } LgxLang;
static const char *const lgx_e_c[] = {".c", NULL}, *const lgx_e_cpp[] = {".cpp", ".cc", ".cxx", ".c++", NULL}, *const lgx_e_rust[] = {".rs", NULL}, *const lgx_e_go[] = {".go", NULL}, *const lgx_e_python[] = {".py", NULL}, *const lgx_e_js[] = {".js", ".mjs", ".cjs", NULL}, *const lgx_e_ts[] = {".ts", ".mts", ".cts", NULL},
    *const lgx_l_none[] = {NULL}, *const lgx_l_rust[] = {"Cargo.toml", NULL}, *const lgx_l_go[] = {"go.mod", NULL}, *const lgx_l_python[] = {"requirements.txt", NULL}, *const lgx_l_js[] = {"package.json", NULL};
static const LgxLang lgx_lang[LGX_LANGS] = {
    [LL_C] = {"c", "C", lgx_e_c, lgx_l_none, {LT_GCC, LT_CLANG}, NULL}, [LL_CPP] = {"cpp", "C++", lgx_e_cpp, lgx_l_none, {LT_GXX, LT_CLANGXX}, NULL}, [LL_RUST] = {"rust", "Rust", lgx_e_rust, lgx_l_rust, {LT_RUST, -1}, "Cargo.lock"},
    [LL_GO] = {"go", "Go", lgx_e_go, lgx_l_go, {LT_GO, -1}, "go.sum"}, [LL_PYTHON] = {"python", "Python", lgx_e_python, lgx_l_python, {LT_PYTHON, -1}, "requirements.lock"},
    [LL_JS] = {"javascript", "JavaScript", lgx_e_js, lgx_l_js, {LT_NODE, -1}, "package-lock.json"}, [LL_TS] = {"typescript", "TypeScript", lgx_e_ts, lgx_l_js, {LT_NODE, -1}, "package-lock.json"}};
static int lgx_lang_of(const char *name) { for (int k = 0; k < LGX_LANGS; k++) if (!strcmp(name, lgx_lang[k].name)) return k; return -1; }
static int lgx_tool_of(const char *name) { for (int k = 0; k < LGX_TOOLS; k++) if (!strcmp(name, lgx_tool[k].k.name)) return k; return -1; }
static int lgx_ends(const char *s, const char *end) { const size_t n = strlen(s), m = strlen(end); return n > m && !strcmp(s + n - m, end); }
static const char *lgx_base(const char *path) { const char *b = path; for (; *path; path++) if (*path == '/' || *path == '\\') b = path + 1; return b; }
static int lgx_lang_file(const char *path) { for (int k = 0; k < LGX_LANGS; k++) for (int i = 0; lgx_lang[k].end[i]; i++) if (lgx_ends(path, lgx_lang[k].end[i])) return k; return -1; }
/* files that decide what a build does, wherever they lie in the folder: with them a yes ends (trust.c) */
static int lgx_decides(const char *path) {
    static const char *const name[] = {"code.yaml", "code.json", "Makefile", "makefile", "GNUmakefile", "CMakeLists.txt", "CMakePresets.json", "configure", "build.ninja", "meson.build", "Cargo.toml", "Cargo.lock", "build.rs", "rust-toolchain", "rust-toolchain.toml", "go.mod", "go.sum", "go.work", "go.work.sum",
        "requirements.txt", "requirements.lock", "setup.py", "setup.cfg", "pyproject.toml", "conftest.py", "tox.ini", "noxfile.py", "pytest.ini", "sitecustomize.py", "package.json", "package-lock.json", ".npmrc", "tsconfig.json", NULL}, *const end[] = {".mk", ".cmake", ".sh", ".pth", ".config.js", ".config.mjs", ".config.cjs", ".config.ts", NULL};
    const char *b = lgx_base(path); for (int k = 0; name[k]; k++) if (!strcasecmp(b, name[k])) return 1;
    for (int k = 0; end[k]; k++) if (lgx_ends(b, end[k])) return 1;
    return strstr(path, ".cargo/") == path || strstr(path, "/.cargo/") != NULL;
}

/* ================================================================ finding them */

static const char *lgx_user_home(void) {
#ifdef _WIN32
    return getenv("USERPROFILE");
#else
    const char *h = getenv("HOME"); return h && *h == '/' ? h : NULL;
#endif
}
#ifndef _WIN32
static int lgx_newer(const char *a, const char *b) {                  /* v26.15.1 behind v9.2: numbers as numbers */
    for (;;) { while (*a && (*a < '0' || *a > '9')) a++; while (*b && (*b < '0' || *b > '9')) b++; if (!*a || !*b) return *a != 0; char *x, *y; const unsigned long long p = strtoull(a, &x, 10), q = strtoull(b, &y, 10); if (p != q) return p > q; a = x; b = y; }
}
static char *lgx_newest(const char *home, const char *in, const char *file) {      /* HOME/in/VERSION/file: the highest version */
    char *d = vu_path(home, in), **l = NULL, *best = NULL, *o = NULL; const int64_t n = sys_names(d, &l);
    for (int64_t k = 0; k < n; k++) { char *a = vu_path(d, l[k]), *f = vu_path(a, file); if (xtn_there(f) && (!best || lgx_newer(l[k], best))) { free(best); free(o); best = vu_dup(l[k], strlen(l[k])); o = f; f = NULL; } free(a); free(f); free(l[k]); }
    if (n >= 0) free(l);
    free(d); free(best); return o;
}
#endif
/* rustup puts a switch in the place of rustc, which may fetch another version. What it leads to now is taken. NULL: it is no switch; "": one that leads nowhere. Nothing is started */
static char *lgx_rustup(const char *path) {
    char *dir = vu_dup(path, strlen(path)); dir[lgx_base(path) - path] = 0; char *up = vu_path(dir, "rustup"), *real = mde_real(path), *o = NULL; free(dir); const int is = vu_exists(up) == 1 || (real && !strncmp(lgx_base(real), "rustup", 6)); free(up); free(real); if (!is) return NULL;
    const char *h = sys_privileged() ? NULL : getenv("RUSTUP_HOME"), *home = lgx_user_home(); char *base = h && *h ? vu_dup(h, strlen(h)) : home ? vu_path(home, ".rustup") : NULL, *set = base ? vu_path(base, "settings.toml") : NULL, no[200]; uint8_t *p = NULL; uint64_t n = 0;
    if (set && !vu_get_file(set, 1u << 20, &p, &n, no, sizeof no)) {
        char *t = vu_dup(p, (size_t)n); const char *s = strstr(t, "default_toolchain"), *q = s ? strchr(s, '"') : NULL, *e = q ? strchr(q + 1, '"') : NULL;
        if (e) { char *name = vu_dup(q + 1, (size_t)(e - q - 1)), *a = vu_path(base, "toolchains"), *b = vu_path(a, name);
#ifdef _WIN32
            char *c = vu_path(b, "bin/rustc.exe");
#else
            char *c = vu_path(b, "bin/rustc");
#endif
            if (!strstr(name, "..") && xtn_there(c)) { o = c; c = NULL; } free(name); free(a); free(b); free(c); }
        free(t);
    }
    free(p); free(set); free(base); return o ? o : vu_dup("", 0);
}
static char *lgx_find(int t) {
    char *o = xtn_find(&lgx_tool[t].k); const char *home = lgx_user_home();
    if (o && strstr(o, "/shims/")) { free(o); o = NULL; }             /* switches of version managers: scripts that look for more in the home folder */
#ifdef _WIN32
    static const struct { int t; const char *at; } in[] = {{LT_RUST, ".cargo\\bin\\rustc.exe"}};
#else
    static const struct { int t; const char *at; } in[] = {{LT_RUST, ".cargo/bin/rustc"}, {LT_GO, "/usr/local/go/bin/go"}, {LT_GO, "go/bin/go"}, {LT_GO, ".local/go/bin/go"}, {LT_CLANG, "/opt/homebrew/opt/llvm/bin/clang"}, {LT_CLANGXX, "/opt/homebrew/opt/llvm/bin/clang++"}};
#endif
    for (size_t k = 0; k < sizeof in / sizeof *in && !o; k++) if (in[k].t == t && (*in[k].at == '/' || home)) { char *f = *in[k].at == '/' ? vu_dup(in[k].at, strlen(in[k].at)) : vu_path(home, in[k].at); if (xtn_there(f)) o = f; else free(f); }
#ifndef _WIN32
    if (!o && home && t == LT_NODE) o = lgx_newest(home, ".nvm/versions/node", "bin/node");
    if (!o && home && t == LT_PYTHON) o = lgx_newest(home, ".pyenv/versions", "bin/python3");
#endif
    if (o && t == LT_RUST) { char *r = lgx_rustup(o); if (r) { free(o); o = r; if (!*o) { free(o); o = NULL; } } }
    return o;
}

/* ---- versions */
static void lgx_number(const char *said, int last, char out[40]) {    /* "gcc (Ubuntu 15.2.0-16ubuntu1) 15.2.0" -> 15.2.0 */
    *out = 0; for (const char *p = said; *p;) {
        if (*p < '0' || *p > '9' || (p > said && ((p[-1] >= '0' && p[-1] <= '9') || p[-1] == '.'))) { p++; continue; }
        size_t n = 0; int dots = 0; while ((p[n] >= '0' && p[n] <= '9') || (p[n] == '.' && p[n + 1] >= '0' && p[n + 1] <= '9')) dots += p[n++] == '.';
        if (dots && n < 40) { memcpy(out, p, n); out[n] = 0; if (!last) return; }
        p += n;
    }
}
static int lgx_want_ok(const char *w) { if (!strncmp(w, ">=", 2)) w += 2; else if (*w == '=') w++; if (*w < '0' || *w > '9' || strlen(w) > 38) return 0; for (; *w; w++) if (!((*w >= '0' && *w <= '9') || (*w == '.' && w[1] >= '0' && w[1] <= '9'))) return 0; return 1; }
static int lgx_fits(const char *want, const char *is) {               /* both as numbers with points */
    int least = 0, same = 0; if (!want || !*want) return 1;
    if (!strncmp(want, ">=", 2)) { least = 1; want += 2; } else if (*want == '=') { same = 1; want++; }
    for (;;) {
        char *x, *y; const unsigned long long p = strtoull(want, &x, 10), q = strtoull(is, &y, 10); if (y == is) return 0;
        if (p != q) return least && q > p;
        want = *x == '.' ? x + 1 : x; is = *y == '.' ? y + 1 : y;
        if (!*want) return !same || !*is;
        if (!*is) { for (const char *z = want; *z; z++) if (*z != '0' && *z != '.') return 0; return 1; }
    }
}
static const char *lgx_platform(void) {
#if defined(_WIN32)
#define LGX_OS "windows-"
#elif defined(__APPLE__)
#define LGX_OS "macos-"
#elif defined(__linux__)
#define LGX_OS "linux-"
#else
#define LGX_OS "other-"
#endif
#if defined(__x86_64__) || defined(_M_X64)
    return LGX_OS "x86_64";
#elif defined(__aarch64__) || defined(_M_ARM64)
    return LGX_OS "arm64";
#else
    return LGX_OS "other";
#endif
}
static int lgx_platform_ok(const char *s) { static const char *const all[] = {"any", "linux-x86_64", "linux-arm64", "macos-x86_64", "macos-arm64", "windows-x86_64", "windows-arm64"}; for (size_t k = 0; k < sizeof all / sizeof *all; k++) if (!strcmp(s, all[k])) return 1; return 0; }
