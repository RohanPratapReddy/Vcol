/* attach.c: libraries in other languages become add-ons (.dmp/design/addon-libraries.md). vcol.c includes it behind utils/versioning/external/external.c (vcol_code_glue).
 *
 * vcol addon attach NAME --python DIR lays out a folder: the host of that language as wrapper.*, functions.json, and a copy of the library in lib/. `vcol addon add` then copies that folder into
 * the registry with a hash over all files, asks the owner, and from then on every rule of the port holds: the host runs behind the locks like any other add-on.
 * C, C++ and Rust: Vcol cannot read from a header which number is the length of which array or who frees memory, so they always need the words of the user (--words FILE). Glue is written
 * from them and built with the user's own compiler through vcol_code_glue: under its locks, the library only to read, no network. The words become source text, so each is checked
 * strictly here: names, calls, types and linker words have a fixed form, nothing else passes.
 * Nothing is downloaded, installed or built by a package manager: the user does that, Vcol takes what is there. Interpreters of the system are not copied. */
#include "hosts/hosts_data.h"                                         /* the hosts as bytes, for every compiler: written by hosts/make_hosts.c (make hosts), checked by make check-hosts */

#define VLB_MOST ((uint64_t)2 << 30)                                  /* 2 GiB of library, unless the owner says more */

static int vlb_no(char *err, size_t errlen, int rc, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
static int vlb_no(char *err, size_t errlen, int rc, const char *fmt, ...) { va_list v; va_start(v, fmt); if (err && errlen) vsnprintf(err, errlen, fmt, v); va_end(v); return rc; }

#ifndef _WIN32
/* ---------------------------------------------------------------- files */
static int vlb_write(const char *dir, const char *name, const void *p, size_t n) {
    char path[PATH_MAX]; if (snprintf(path, sizeof path, "%s/%s", dir, name) >= (int)sizeof path) return -1;
    const int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600); if (fd < 0) return -1;
    const uint8_t *b = (const uint8_t *)p; size_t at = 0;
    while (at < n) { const ssize_t w = write(fd, b + at, n - at); if (w < 0 && errno == EINTR) continue; if (w <= 0) { close(fd); return -1; } at += (size_t)w; }
    return close(fd);
}
/* the size of a file or of a folder with all in it; links are refused, as the registry refuses them */
static int vlb_size(const char *path, uint64_t *n, int deep, char *err, size_t errlen) {
    struct stat s;
    if (lstat(path, &s)) return vlb_no(err, errlen, VU_E_IO, "%s: %s", path, strerror(errno));
    if (S_ISLNK(s.st_mode)) return vlb_no(err, errlen, VU_E_ARG, "%s is a link: only files and folders can belong to an add-on", path);
    if (S_ISREG(s.st_mode)) { *n += (uint64_t)s.st_size; return *n > VLB_MOST ? vlb_no(err, errlen, VU_E_LIMIT, "the library is larger than 2 GiB") : 0; }
    if (!S_ISDIR(s.st_mode)) return vlb_no(err, errlen, VU_E_ARG, "%s is neither a file nor a folder", path);
    if (deep > 64) return vlb_no(err, errlen, VU_E_LIMIT, "%s: folders stand more than 64 deep", path);
    DIR *d = opendir(path); if (!d) return vlb_no(err, errlen, VU_E_IO, "%s: %s", path, strerror(errno));
    int rc = 0; struct dirent *e; char sub[PATH_MAX];
    while (!rc && (e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (snprintf(sub, sizeof sub, "%s/%s", path, e->d_name) >= (int)sizeof sub) { rc = vlb_no(err, errlen, VU_E_LIMIT, "a path is too long"); break; }
        rc = vlb_size(sub, n, deep + 1, err, errlen);
    }
    closedir(d);
    return rc;
}
static int vlb_copy(const char *from, const char *to, int deep) {
    struct stat s;
    if (lstat(from, &s) || deep > 64) return -1;
    if (S_ISDIR(s.st_mode)) {
        if (mkdir(to, 0700) && errno != EEXIST) return -1;
        DIR *d = opendir(from); if (!d) return -1;
        int rc = 0; struct dirent *e; char a[PATH_MAX], b[PATH_MAX];
        while (!rc && (e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            if (snprintf(a, sizeof a, "%s/%s", from, e->d_name) >= (int)sizeof a || snprintf(b, sizeof b, "%s/%s", to, e->d_name) >= (int)sizeof b) rc = -1;
            else rc = vlb_copy(a, b, deep + 1);
        }
        closedir(d);
        return rc;
    }
    if (!S_ISREG(s.st_mode)) return -1;
    const int in = open(from, O_RDONLY | O_CLOEXEC | O_NOFOLLOW); if (in < 0) return -1;
    const int out = open(to, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, (s.st_mode & 0100) ? 0700 : 0600);
    if (out < 0) { close(in); return -1; }
    char buf[1 << 16]; ssize_t r; int rc = 0;
    while ((r = read(in, buf, sizeof buf)) != 0) {
        if (r < 0) { if (errno == EINTR) continue; rc = -1; break; }
        for (ssize_t at = 0; at < r;) { const ssize_t w = write(out, buf + at, (size_t)(r - at)); if (w < 0 && errno == EINTR) continue; if (w <= 0) { rc = -1; break; } at += w; }
        if (rc) break;
    }
    close(in);
    return close(out) || rc ? -1 : 0;
}
/* removes what vlb_stage made: only below a folder whose name it chose itself */
static void vlb_remove(const char *path, int deep) {
    struct stat s;
    if (deep > 70 || lstat(path, &s)) return;
    if (S_ISDIR(s.st_mode)) {
        DIR *d = opendir(path);
        if (d) { struct dirent *e; char sub[PATH_MAX]; while ((e = readdir(d))) { if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue; if (snprintf(sub, sizeof sub, "%s/%s", path, e->d_name) < (int)sizeof sub) vlb_remove(sub, deep + 1); } closedir(d); }
        rmdir(path);
    } else unlink(path);
}
void vcol_addon_attach_done(const char *stage) {
    const char *base = stage ? strrchr(stage, '/') : NULL;
    if (base && !strncmp(base, "/vcol-attach-", 13)) vlb_remove(stage, 0);
}
/* Is this the program itself? Managers of versions (mise, asdf, rbenv, pyenv) put stand-ins on PATH: a script, or a link to the manager, which would be started in place of the language */
static int vlb_itself(const char *real, const char *name) {
    const char *base = strrchr(real, '/'); base = base ? base + 1 : real; char h[2] = ""; size_t n = strlen(name); while (n && strchr("0123456789.", name[n - 1])) n--;
    if (strncmp(base, name, n)) return 0;
    const int fd = open(real, O_RDONLY | O_CLOEXEC); if (fd < 0) return errno == EACCES;
    const ssize_t r = read(fd, h, 2); close(fd); return r == 2 && !(h[0] == '#' && h[1] == '!');
}
/* a program on PATH, as a whole path without links: interpreters are used where they are, never copied. -1: none, -2: only stand-ins */
static int vlb_which(const char *name, char *out, size_t outlen) {
    const char *path = getenv("PATH");
    int found = -1; if (!path || outlen < PATH_MAX) return -1;
#ifdef __APPLE__
    if (!strcmp(name, "java")) {                                     /* /usr/bin/java is there on every Mac and only looks for a real one */
        static const char all[] = "/Library/Java/JavaVirtualMachines"; char c[PATH_MAX]; const char *home = getenv("JAVA_HOME");
        if (home && *home == '/' && (size_t)snprintf(c, sizeof c, "%s/bin/java", home) < sizeof c && !access(c, X_OK) && v9_realpath(c, out)) return 0;
        DIR *d = opendir(all); int got = 0;
        for (struct dirent *e; d && !got && (e = readdir(d));) got = e->d_name[0] != '.' && (size_t)snprintf(c, sizeof c, "%s/%s/Contents/Home/bin/java", all, e->d_name) < sizeof c && !access(c, X_OK) && v9_realpath(c, out);
        if (d) closedir(d);
        if (got) return 0;
    }
#endif
    for (const char *p = path; *p;) {
        const char *e = strchr(p, ':'); const size_t n = e ? (size_t)(e - p) : strlen(p);
        char c[PATH_MAX];
        if (n && n + strlen(name) + 2 < sizeof c) {
            memcpy(c, p, n); c[n] = '/'; strcpy(c + n + 1, name);
            if (!access(c, X_OK) && v9_realpath(c, out)) { if (vlb_itself(out, name)) return 0; found = -2; }
        }
        if (!e) break;
        p = e + 1;
    }
    *out = 0; return found;
}

/* ---------------------------------------------------------------- words of the user */
static int64_t vlb_member(const WJDoc *d, int64_t obj, const char *key) {
    if (obj < 0 || d->node[obj].t != WJ_OBJ) return -1;
    uint64_t i = (uint64_t)obj + 1;
    for (uint32_t k = 0; k < d->node[obj].n; k++) {
        const uint64_t v = wj_next(d, i);
        const WJNode *kn = &d->node[i];
        if (kn->v.s.b == strlen(key) && !memcmp(d->text + kn->v.s.a, key, kn->v.s.b)) return (int64_t)v;
        i = wj_next(d, v);
    }
    return -1;
}
static int vlb_str(const WJDoc *d, int64_t i, char *out, size_t outlen) {          /* a text of the words, into out; -1: none or too long */
    if (i < 0 || d->node[i].t != WJ_STR || d->node[i].v.s.b >= outlen) return -1;
    memcpy(out, d->text + d->node[i].v.s.a, d->node[i].v.s.b); out[d->node[i].v.s.b] = 0;
    return 0;
}
/* the default of an input for the glue: a number, true or false, as such or as text. 1: there, 0: none, -1: something else */
static int vlb_def(const WJDoc *d, int64_t i, char *out, size_t outlen) {
    *out = 0; if (i < 0 || d->node[i].t == WJ_NULL) return 0;
    if (d->node[i].t == WJ_ARR || d->node[i].t == WJ_OBJ) return -1;
    if (d->node[i].t == WJ_STR) { if (vlb_str(d, i, out, outlen)) return -1; }
    else { WJBuf b = {NULL, 0, 0}; wj_dump(d, (uint64_t)i, 0, &b); const int fits = b.n && b.n < outlen; if (fits) { memcpy(out, b.p, b.n); out[b.n] = 0; } free(b.p); if (!fits) return -1; }
    return !strcmp(out, "true") || !strcmp(out, "false") || strspn(out, "0123456789.eE-+") == strlen(out) ? 1 : -1;
}
static int vlb_form(const char *s, const char *first, const char *rest, size_t most) {   /* s has exactly this form: one of `first`, then any of `rest` */
    const size_t n = strlen(s);
    if (!n || n > most || !strchr(first, s[0])) return 0;
    for (size_t k = 1; k < n; k++) if (!strchr(rest, s[k])) return 0;
    return 1;
}
#define VLB_UP "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
#define VLB_LOW "abcdefghijklmnopqrstuvwxyz"
#define VLB_DIG "0123456789"
/* a type of the words -> its type in C++ (cpp 1) or Rust (cpp 0), its kind and inner; NULL: not possible in glue yet */
static const char *vlb_type(const char *t, int cpp, int *kind, int *inner) {
    static const struct { const char *word, *cpp, *rust; int kind, inner; } ty[] = {{"number", "double", "f64", 1, 0}, {"whole", "int64_t", "i64", 2, 0}, {"text", "std::string", "String", 4, 0},
        {"yesno", "bool", "bool", 5, 0}, {"bytes", NULL, "Vec<u8>", 8, 0}, {"list of number", "std::vector<double>", "Vec<f64>", 9, 1}, {"list of whole", "std::vector<int64_t>", "Vec<i64>", 9, 2}};
    for (size_t k = 0; k < sizeof ty / sizeof *ty; k++) if (!strcmp(t, ty[k].word)) { *kind = ty[k].kind; *inner = ty[k].inner; return cpp ? ty[k].cpp : ty[k].rust; }
    return NULL;
}
/* host.cpp or main.rs from the words. lang 5: C, 6: C++, 7: Rust. module: Rust, the name of the user's module; its file in lib */
static int vlb_glue(int lang, const WJDoc *d, int64_t x, const char *addon, const char *header, const char *module, const char *libfile, WJBuf *src, char *err, size_t errlen) {
    const int64_t fs = vlb_member(d, x, "func");
    if (fs < 0 || d->node[fs].t != WJ_ARR || !d->node[fs].n) return vlb_no(err, errlen, VU_E_ARG, "the words need a list \"func\": for C, C++ and Rust every function needs one, since Vcol does not guess");
    if (d->node[fs].n > 2000) return vlb_no(err, errlen, VU_E_LIMIT, "more than 2000 functions");
    const int cpp = lang != 7;
    WJBuf table = {NULL, 0, 0};
    char line[2048];
    if (cpp) {
        snprintf(line, sizeof line, "#include \"values.hpp\"\n%s#include \"%s\"\n%s", lang == 5 ? "extern \"C\" {\n" : "", header, lang == 5 ? "}\n" : "");
        wjb_put(src, line, strlen(line));
    } else {
        static const char a[] = "include!(\"host.rs\");\n#[path = \"", b[] = "\"]\n#[allow(dead_code)]\nmod ";
        wjb_put(src, a, sizeof a - 1); wjb_put(src, libfile, strlen(libfile)); wjb_put(src, b, sizeof b - 1); wjb_put(src, module, strlen(module)); wjb_put(src, ";\n", 2);
    }
    uint64_t f = (uint64_t)fs + 1;
    for (uint32_t k = 0; k < d->node[fs].n; k++, f = wj_next(d, f)) {
        char name[80], call[200], out[40], t[40], in[40], def[64];
        int ok = 0, kind = 0, inner = 0;
        if (d->node[f].t != WJ_OBJ || vlb_str(d, vlb_member(d, (int64_t)f, "name"), name, sizeof name) || vlb_str(d, vlb_member(d, (int64_t)f, "call"), call, sizeof call) || vlb_str(d, vlb_member(d, (int64_t)f, "out"), out, sizeof out)) {
            free(table.p); return vlb_no(err, errlen, VU_E_ARG, "function %u of the words needs \"name\", \"call\" and \"out\" as texts", k + 1);
        }
        for (char *c = name; *c; c++) if (*c >= 'a' && *c <= 'z') *c = (char)(*c - 32);
        if (!vlb_form(name, VLB_UP, VLB_UP VLB_DIG "_", 60)) { free(table.p); return vlb_no(err, errlen, VU_E_ARG, "%s: a name has letters, digits and _ and begins with a letter", name); }
        if (!vlb_form(call, VLB_UP VLB_LOW "_", VLB_UP VLB_LOW VLB_DIG "_:", 190) || strstr(call, ":::") || (!cpp && strncmp(call, module, strlen(module)))) {
            free(table.p); return vlb_no(err, errlen, VU_E_ARG, "%s: \"call\" is a plain name like %s", name, cpp ? "pricing::net or net" : "pricing::net, in the module of the library");
        }
        const char *rt = vlb_type(out, cpp, &kind, &inner);
        if (!rt) { free(table.p); return vlb_no(err, errlen, VU_E_ARG, "%s: the result \"%s\" is not possible in glue for %s yet", name, out, cpp ? "C and C++" : "Rust"); }
        const int okind = kind, oinner = inner;
        const int64_t ins = vlb_member(d, (int64_t)f, "in");
        if (ins >= 0 && d->node[ins].t != WJ_ARR) { free(table.p); return vlb_no(err, errlen, VU_E_ARG, "%s: \"in\" is a list", name); }
        const uint32_t nin = ins < 0 ? 0 : d->node[ins].n;
        if (nin > 64) { free(table.p); return vlb_no(err, errlen, VU_E_LIMIT, "%s: more than 64 inputs", name); }
        WJBuf args = {NULL, 0, 0}, decl = {NULL, 0, 0};
        uint64_t i = ins < 0 ? 0 : (uint64_t)ins + 1;
        for (uint32_t j = 0; j < nin; j++, i = wj_next(d, i)) {
            def[0] = 0;
            const int64_t dv = vlb_member(d, (int64_t)i, "default");
            if (d->node[i].t != WJ_OBJ || vlb_str(d, vlb_member(d, (int64_t)i, "name"), in, sizeof in) || vlb_str(d, vlb_member(d, (int64_t)i, "type"), t, sizeof t) || !vlb_form(in, VLB_LOW VLB_UP "_", VLB_LOW VLB_UP VLB_DIG "_", 30)
                || vlb_def(d, dv, def, sizeof def) < 0) {
                free(args.p); free(decl.p); free(table.p);
                return vlb_no(err, errlen, VU_E_ARG, "%s: input %u needs a plain \"name\" and a \"type\"; a \"default\" is a number, true or false", name, j + 1);
            }
            const char *it = vlb_type(t, cpp, &kind, &inner);
            if (!it) { free(args.p); free(decl.p); free(table.p); return vlb_no(err, errlen, VU_E_ARG, "%s: the type \"%s\" of %s is not possible in glue yet", name, t, in); }
            if (cpp && lang == 5 && kind == 4) snprintf(line, sizeof line, "    auto s%u = a.get<%s>(%u); const char *x%u = vh::cstr(s%u);\n", j, it, j, j, j);
            else if (cpp) snprintf(line, sizeof line, "    auto x%u = a.get<%s>(%u);\n", j, it, j);
            else snprintf(line, sizeof line, "a.get::<%s>(%u)?", it, j);
            wjb_put(cpp ? &decl : &args, line, strlen(line));
            if (cpp) { snprintf(line, sizeof line, "%sx%u", j ? ", " : "", j); wjb_put(&args, line, strlen(line)); }
            else if (j + 1 < nin) wjb_put(&args, ", ", 2);
            if (cpp) snprintf(line, sizeof line, "%s{\"%s\", %d, %d, %s%s%s, false}", j ? ", " : "", in, kind, inner, *def ? "\"" : "nullptr", def, *def ? "\"" : "");
            else snprintf(line, sizeof line, "%svh::In { name: \"%s\", kind: %d, inner: %d, default: %s%s%s, repeated: false }", j ? ", " : "", in, kind, inner, *def ? "Some(\"" : "None", def, *def ? "\")" : "");
            wjb_put(&table, j ? "" : (cpp ? "{\"" : "vh::Fn { name: \""), 0);
            if (!j) { snprintf(line + 1024, 1024, cpp ? "    {\"%s\", {" : "        vh::Fn { name: \"%s\", inputs: vec![", name); wjb_put(&table, line + 1024, strlen(line + 1024)); }
            wjb_put(&table, line, strlen(line));
        }
        if (!nin) { snprintf(line, sizeof line, cpp ? "    {\"%s\", {" : "        vh::Fn { name: \"%s\", inputs: vec![", name); wjb_put(&table, line, strlen(line)); }
        snprintf(line, sizeof line, cpp ? "}, %d, %d, f%u},\n" : "], out: %d, out_inner: %d, call: f%u },\n", okind, oinner, k);
        wjb_put(&table, line, strlen(line));
        if (cpp) snprintf(line, sizeof line, "static void f%u(const vh::Args &a, vh::Out &o) {\n%.*s    vh::put(o, vh::call([](auto &&...y) -> decltype(%s(std::forward<decltype(y)>(y)...)) { return %s(std::forward<decltype(y)>(y)...); }%s%.*s));\n}\n", k, (int)decl.n, decl.p ? (const char *)decl.p : "", call, call, args.n ? ", " : "", (int)args.n, args.p ? (const char *)args.p : "");
        else snprintf(line, sizeof line, "fn f%u(a: &vh::Args, o: &mut vh::Out) -> Result<(), String> { o.put(%s(%.*s)) }\n", k, call, (int)args.n, args.p ? (const char *)args.p : "");
        ok = strlen(line) < sizeof line - 1;
        free(args.p); free(decl.p);
        if (!ok) { free(table.p); return vlb_no(err, errlen, VU_E_LIMIT, "%s: the glue for it is too long", name); }
        wjb_put(src, line, strlen(line));
    }
    if (cpp) snprintf(line, sizeof line, "static const vh::Fn fns[] = {\n");
    else snprintf(line, sizeof line, "fn main() {\n    vh::main(\"%s\", \"1\", \"\", &[\n", addon);
    wjb_put(src, line, strlen(line));
    if (table.n) wjb_put(src, table.p, table.n);
    if (cpp) snprintf(line, sizeof line, "};\nint main(int argc, char **argv) { return vh::main(argc, argv, \"%s\", \"1\", \"\", fns, sizeof fns / sizeof *fns); }\n", addon);
    else snprintf(line, sizeof line, "    ]);\n}\n");
    wjb_put(src, line, strlen(line));
    free(table.p);
    return 0;
}

#else
void vcol_addon_attach_done(const char *stage) { (void)stage; }       /* attach refuses on Windows and makes no folder */
#endif
/* ---------------------------------------------------------------- the folder */
#ifdef __APPLE__
#define VLB_CC "clang++"                                             /* g++ of macOS is clang under another name, and vcol dev takes no stand-ins */
#else
#define VLB_CC "g++"
#endif
/* lang: python, node (also javascript, typescript), java (also kotlin), ruby, c, cpp (c++), rust. from: the library, a file or a folder. words: a JSON file of the user, or NULL.
 * -> *stage: the folder to give to vcol addon add (free it with vcol_addon_attach_done, then free()), *with: the interpreter or NULL (free()), *addon: NAME-LANG (free()) */
int vcol_addon_attach(const char *lang, const char *name, const char *from, const char *words, char **stage, char **with, char **addon, char *err, size_t errlen) {
    *stage = *with = *addon = NULL;
#ifdef _WIN32
    (void)lang; (void)name; (void)from; (void)words;
    return vlb_no(err, errlen, VU_E_UNSUPPORTED, "attach is not built for Windows yet. An add-on that is a program, or a script with its interpreter, works there: vcol addon add PATH --with INTERPRETER");
#else
    static const struct { const char *word, *suffix, *program, *wrapper; int lang; } langs[] = {{"python", "python", "python3", "wrapper.py", 1}, {"node", "js", "node", "wrapper.mjs", 2},
        {"javascript", "js", "node", "wrapper.mjs", 2}, {"typescript", "js", "node", "wrapper.mjs", 2}, {"java", "java", "java", "wrapper.java", 3}, {"kotlin", "java", "java", "wrapper.java", 3},
        {"ruby", "ruby", "ruby", "wrapper.rb", 4}, {"c", "c", NULL, "wrapper", 5}, {"cpp", "cpp", NULL, "wrapper", 6}, {"c++", "cpp", NULL, "wrapper", 6}, {"rust", "rust", NULL, "wrapper", 7}};
    size_t li = 0;
    while (li < sizeof langs / sizeof *langs && strcmp(langs[li].word, lang)) li++;
    if (li == sizeof langs / sizeof *langs) return vlb_no(err, errlen, VU_E_ARG, "'%s' is none of python, javascript, typescript, java, kotlin, ruby, c, cpp, rust", lang);
    const int L = langs[li].lang;
    if (!vlb_form(name, VLB_LOW, VLB_LOW VLB_DIG, 40)) return vlb_no(err, errlen, VU_E_ARG, "the name of an add-on with functions has small letters and digits and begins with a letter: it begins its functions in formulas (SHOP.PRICE)");
    char interp[PATH_MAX] = "", real[PATH_MAX], path[PATH_MAX];
    const int which = langs[li].program ? vlb_which(langs[li].program, interp, sizeof interp) : 0;
    if (which == -2) return vlb_no(err, errlen, VU_E_NOTFOUND, "the %s on PATH is only a stand-in of a manager of versions (mise, asdf, rbenv, pyenv). Put the folder of the real one first in PATH, as its manager names it (mise where %s)", langs[li].program, langs[li].program);
    if (which)
        return vlb_no(err, errlen, VU_E_NOTFOUND, "%s is not on this computer (not on PATH). Vcol brings the host for %s, not the language: install it yourself; Vcol fetches nothing", langs[li].program, lang);
    if (!v9_realpath(from, real)) return vlb_no(err, errlen, VU_E_NOTFOUND, "%s: %s", from, strerror(errno));
    uint64_t size = 0;
    int rc = vlb_size(real, &size, 0, err, errlen);
    if (rc) return rc;
    WJDoc d; wj_init(&d);
    int64_t x = -1;
    if (words) {
        uint8_t *p = NULL; size_t n = 0;
        FILE *f = fopen(words, "rb");
        if (f) { p = (uint8_t *)malloc(1 << 20); n = p ? fread(p, 1, 1 << 20, f) : 0; fclose(f); }
        if (!p || n >= (1 << 20) || (x = wj_parse(&d, p, n)) < 0 || d.node[x].t != WJ_OBJ) { free(p); wj_free(&d); return vlb_no(err, errlen, VU_E_ARG, "%s: the words are a JSON object of at most 1 MiB with a list \"func\"", words); }
        free(p);
    } else if (L >= 5) return vlb_no(err, errlen, VU_E_ARG, "C, C++ and Rust need words (--words FILE): a header does not say which number is the length of which array, or who frees memory, and Vcol does not guess");
    const char *tmp = getenv("TMPDIR");
    char dir[PATH_MAX];
    snprintf(dir, sizeof dir, "%s/vcol-attach-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(dir)) { wj_free(&d); return vlb_no(err, errlen, VU_E_IO, "no folder to lay out the add-on in: %s", strerror(errno)); }
    char lib[PATH_MAX + 8];
    snprintf(lib, sizeof lib, "%s/lib", dir);
    const char *base = strrchr(real, '/'); base = base ? base + 1 : real;
    struct stat st; lstat(real, &st);
    if (mkdir(lib, 0700)) rc = vlb_no(err, errlen, VU_E_IO, "%s: %s", lib, strerror(errno));
    else if (snprintf(path, sizeof path, "%s/%s", lib, base) >= (int)sizeof path || vlb_copy(real, S_ISDIR(st.st_mode) ? lib : path, 0)) rc = vlb_no(err, errlen, VU_E_IO, "the library could not be copied");
    if (!rc && L == 1 && S_ISDIR(st.st_mode)) {                       /* a package given by its own folder keeps its name: its parts find each other by it (from .rates import vat) */
        char init[PATH_MAX + 16];
        if (snprintf(init, sizeof init, "%s/__init__.py", real) < (int)sizeof init && !access(init, R_OK)) {
            vlb_remove(lib, 0);
            if (!vlb_form(base, VLB_UP VLB_LOW "_", VLB_UP VLB_LOW VLB_DIG "_", 100)) rc = vlb_no(err, errlen, VU_E_ARG, "%s is a package of Python, and its folder has no name that Python can load", base);
            else if (mkdir(lib, 0700) || vlb_copy(real, path, 0)) rc = vlb_no(err, errlen, VU_E_IO, "the library could not be copied");
        }
    }
    /* functions.json: what the host reads. modules: what it loads, found by name */
    WJBuf fj = {NULL, 0, 0}, mods = {NULL, 0, 0};
    char full[64]; snprintf(full, sizeof full, "%s-%s", name, langs[li].suffix);
    if (!rc && L <= 4) {
        DIR *dd = opendir(lib); struct dirent *e; int nm = 0;
        while (dd && (e = readdir(dd))) {
            const char *n = e->d_name, *dot = strrchr(n, '.');
            char m[256]; size_t len = dot ? (size_t)(dot - n) : strlen(n);
            int take = 0;
            if (n[0] == '.' || n[0] == '_' || len >= sizeof m) continue;
            if (L == 1) { char init[PATH_MAX + 300]; take = (dot && !strcmp(dot, ".py")) || (!dot && snprintf(init, sizeof init, "%s/%s/__init__.py", lib, n) < (int)sizeof init && !access(init, R_OK)); }
            if (L == 2) take = dot && (!strcmp(dot, ".mjs") || !strcmp(dot, ".js") || (!strcmp(dot, ".ts") && !strstr(n, ".d.ts")) || (!strcmp(dot, ".mts") && !strstr(n, ".d.mts")));
            if (L == 4) take = dot && !strcmp(dot, ".rb");
            if (!take) continue;
            if (L == 1 || L == 4) { memcpy(m, n, len); m[len] = 0; } else snprintf(m, sizeof m, "%s", n);
            if (nm++) wjb_put(&mods, ",", 1);
            wj_quote((const uint8_t *)m, strlen(m), 0, &mods);
        }
        if (dd) closedir(dd);
        if (!nm && L != 3) rc = vlb_no(err, errlen, VU_E_NOTFOUND, "%s holds no %s module to load", from, lang);
    }
    if (!rc) {
        wjb_put(&fj, "{\"addon\":", 9); wj_quote((const uint8_t *)full, strlen(full), 0, &fj);
        const int64_t v = x < 0 ? -1 : vlb_member(&d, x, "version"), lic = x < 0 ? -1 : vlb_member(&d, x, "licence"), fn = x < 0 ? -1 : vlb_member(&d, x, "func");
        wjb_put(&fj, ",\"version\":", 11); if (v >= 0 && d.node[v].t == WJ_STR) wj_dump(&d, (uint64_t)v, 0, &fj); else wjb_put(&fj, "\"1\"", 3);
        wjb_put(&fj, ",\"licence\":", 11); if (lic >= 0 && d.node[lic].t == WJ_STR) wj_dump(&d, (uint64_t)lic, 0, &fj); else wjb_put(&fj, "\"\"", 2);
        wjb_put(&fj, ",\"modules\":[", 12); if (mods.n) wjb_put(&fj, mods.p, mods.n);
        wjb_put(&fj, "],\"func\":", 9); if (fn >= 0 && d.node[fn].t == WJ_ARR) wj_dump(&d, (uint64_t)fn, 0, &fj); else wjb_put(&fj, "[]", 2);
        wjb_put(&fj, "}\n", 2);
        if (vlb_write(dir, "functions.json", fj.p, fj.n)) rc = vlb_no(err, errlen, VU_E_IO, "functions.json could not be written");
    }
    const char *host = L == 1 ? vlb_py : L == 2 ? vlb_node : L == 3 ? vlb_java : vlb_ruby;
    if (!rc && L <= 4 && vlb_write(dir, langs[li].wrapper, host, strlen(host))) rc = vlb_no(err, errlen, VU_E_IO, "the host could not be written");
    if (!rc && L == 1 && vlb_write(dir, "vcol_addon.py", vlb_pyhelp, strlen(vlb_pyhelp))) rc = vlb_no(err, errlen, VU_E_IO, "vcol_addon.py could not be written");
    if (!rc && L >= 5) {                                              /* glue, built by the user's compiler */
        char glue[PATH_MAX + 8], bin[PATH_MAX + 8], header[200] = "", module[64] = "", libfile[PATH_MAX + 300] = "", tool[16];
        snprintf(glue, sizeof glue, "%s/glue", dir); snprintf(bin, sizeof bin, "%s/bin", dir);
        snprintf(tool, sizeof tool, "%s", L == 7 ? "rust" : VLB_CC);
        const int64_t hd = vlb_member(&d, x, "header"), cm = vlb_member(&d, x, "compiler");
        if (cm >= 0 && (vlb_str(&d, cm, tool, sizeof tool) || (L == 7 ? strcmp(tool, "rust") : (strcmp(tool, "g++") && strcmp(tool, "clang++") && strcmp(tool, "gcc") && strcmp(tool, "clang")))))
            rc = vlb_no(err, errlen, VU_E_ARG, "\"compiler\" is one of g++, clang++%s", L == 7 ? "; for Rust: rust" : "");
        if (!strcmp(tool, "gcc")) strcpy(tool, "g++");                /* the glue itself is C++, also for a library in C */
        if (!strcmp(tool, "clang")) strcpy(tool, "clang++");
        if (!rc && L != 7 && (vlb_str(&d, hd, header, sizeof header) || !vlb_form(header, VLB_LOW VLB_UP VLB_DIG "_", VLB_LOW VLB_UP VLB_DIG "_./-", 190) || strstr(header, "..")))
            rc = vlb_no(err, errlen, VU_E_ARG, "the words need \"header\": the header of the library, inside its folder, like \"pricing.h\"");
        if (!rc && L == 7) {                                          /* the library: one file, or a folder with lib.rs; its module has the name of the file */
            const char *rf = S_ISDIR(st.st_mode) ? "lib.rs" : base;
            if (snprintf(libfile, sizeof libfile, "%s/%s", lib, rf) >= (int)sizeof libfile) *libfile = 0;
            const char *stem = S_ISDIR(st.st_mode) ? base : rf; const char *dot = strrchr(stem, '.');
            snprintf(module, sizeof module, "%.*s", (int)(dot && !S_ISDIR(st.st_mode) ? dot - stem : (ptrdiff_t)strlen(stem)), stem);
            for (char *c = module; *c; c++) if (*c == '-') *c = '_';
            if (access(libfile, R_OK) || !vlb_form(module, VLB_LOW "_", VLB_LOW VLB_DIG "_", 60)) rc = vlb_no(err, errlen, VU_E_ARG, "a library in Rust is one .rs file, or a folder with lib.rs, with a plain name");
        }
        WJBuf src = {NULL, 0, 0};
        if (!rc) rc = vlb_glue(L, &d, x, full, header, module, libfile, &src, err, errlen);
        if (!rc && (mkdir(glue, 0700) || mkdir(bin, 0700) || vlb_write(glue, L == 7 ? "main.rs" : "host.cpp", src.p, src.n) || vlb_write(glue, L == 7 ? "host.rs" : "values.hpp", L == 7 ? vlb_rust : vlb_cpp, strlen(L == 7 ? vlb_rust : vlb_cpp))))
            rc = vlb_no(err, errlen, VU_E_IO, "the glue could not be written");
        free(src.p);
        if (!rc) {                                                    /* {"tool","words","source","library","out","limit_s"} */
            WJBuf ask = {NULL, 0, 0}, out = {NULL, 0, 0};
            char o[PATH_MAX + 16]; snprintf(o, sizeof o, "%s/wrapper", bin);
            wjb_put(&ask, "{\"tool\":", 8); wj_quote((const uint8_t *)tool, strlen(tool), 0, &ask);
            wjb_put(&ask, ",\"words\":[", 10);
            if (L == 7) { wjb_put(&ask, "\"--edition\",\"2021\",\"-O\",\"-o\",", 29); wj_quote((const uint8_t *)o, strlen(o), 0, &ask); wjb_put(&ask, ",\"main.rs\"", 10); }
            else {
                wjb_put(&ask, "\"-std=c++17\",\"-O2\",\"-I\",", 24); wj_quote((const uint8_t *)lib, strlen(lib), 0, &ask);
                wjb_put(&ask, ",\"-o\",", 6); wj_quote((const uint8_t *)o, strlen(o), 0, &ask);
                wjb_put(&ask, ",\"host.cpp\",\"-L\",", 17); wj_quote((const uint8_t *)lib, strlen(lib), 0, &ask);
                wjb_put(&ask, ",\"-Wl,-rpath,$ORIGIN/lib\"", 25);
                const int64_t lk = vlb_member(&d, x, "link");
                if (lk >= 0 && d.node[lk].t == WJ_ARR) {
                    uint64_t i = (uint64_t)lk + 1; char w[80];
                    for (uint32_t k = 0; k < d.node[lk].n && !rc; k++, i = wj_next(&d, i)) {
                        if (vlb_str(&d, (int64_t)i, w, sizeof w) || strncmp(w, "-l", 2) || !vlb_form(w + 2, VLB_LOW VLB_UP VLB_DIG "_", VLB_LOW VLB_UP VLB_DIG "_.+-", 60)) rc = vlb_no(err, errlen, VU_E_ARG, "\"link\" holds only words like -lpricing");
                        else { wjb_put(&ask, ",", 1); wj_quote((const uint8_t *)w, strlen(w), 0, &ask); }
                    }
                }
            }
            wjb_put(&ask, "],\"source\":", 11); wj_quote((const uint8_t *)glue, strlen(glue), 0, &ask);
            wjb_put(&ask, ",\"library\":", 11); wj_quote((const uint8_t *)lib, strlen(lib), 0, &ask);
            wjb_put(&ask, ",\"out\":", 7); wj_quote((const uint8_t *)bin, strlen(bin), 0, &ask);
            wjb_put(&ask, ",\"limit_s\":300}", 15);
            if (!rc) rc = vcol_code_glue((const char *)ask.p, ask.n, &out, err, errlen);
            if (!rc) {
                WJDoc a; wj_init(&a);
                const int64_t r = wj_parse(&a, out.p, out.n), okn = vlb_member(&a, r, "ok"), txt = vlb_member(&a, r, "text");
                if (okn < 0 || a.node[okn].t != WJ_TRUE) {
                    char said[400] = "";                              /* the first error, not the first warning; cut between two letters */
                    if (txt >= 0 && a.node[txt].t == WJ_STR) {
                        const char *t = (const char *)a.text + a.node[txt].v.s.a, *from_ = t; const size_t tn = (size_t)a.node[txt].v.s.b;
                        for (size_t z = 0; z + 5 < tn; z++) if (!memcmp(t + z, "error", 5)) { from_ = t + z; while (from_ > t && from_[-1] != '\n') from_--; break; }
                        size_t m = tn - (size_t)(from_ - t); if (m > sizeof said - 1) { m = sizeof said - 1; while (m && ((uint8_t)from_[m] & 0xC0) == 0x80) m--; }
                        memcpy(said, from_, m); said[m] = 0;
                    }
                    rc = vlb_no(err, errlen, VU_E_ARG, "the compiler refused the glue: %s", *said ? said : "(it said nothing)");
                }
                wj_free(&a);
            }
            char w2[PATH_MAX + 16]; snprintf(w2, sizeof w2, "%s/wrapper", dir);
            if (!rc && rename(o, w2)) rc = vlb_no(err, errlen, VU_E_IO, "the built glue is missing: %s", strerror(errno));
            if (!rc) rmdir(bin);
            free(ask.p); free(out.p);
        }
    }
    free(fj.p); free(mods.p); wj_free(&d);
    if (rc) { vlb_remove(dir, 0); return rc; }
    *stage = strdup(dir); *with = *interp ? strdup(interp) : NULL; *addon = strdup(full);
    if (!*stage || (*interp && !*with) || !*addon) { vlb_remove(dir, 0); free(*stage); free(*with); free(*addon); *stage = *with = *addon = NULL; return vlb_no(err, errlen, VU_E_LIMIT, "out of memory"); }
    return 0;
#endif
}
