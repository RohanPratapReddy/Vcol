/* Code in a file system with the compilers of this computer (backend/utils/versioning/external/code). What is not installed is left out, and said.
 *   dev PART DIR VCOL      c C and everything around it, f the file code.yaml, t trust, l the locks, k what goes back, i install, s for others over a server, b broken off, two at once
 *                          r Rust, g Go, p Python, n JavaScript, x damaged input, u the glue of add-ons, h what lies above the copy, w the network: libraries fetched for real (only by hand)
 * DIR is empty, VCOL the program vcol, which sets the locks. The folders for choices and copies are in DIR, so that nothing of the user is touched */
#include "../backend/vcol.h"
#include "../backend/utils/utils.h"
#include "../backend/fs/fs.h"
#include "../backend/utils/versioning/external/external.h"
#include "../backend/utils/viewers/external/external.h"
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int bad_, good_;
#define CHECK(ok, ...) do { if (ok) good_++; else { bad_++; if (bad_ < 40) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fflush(stdout); } } } while (0)
static char er[1500], dir[300], file[400];
#define ER er, sizeof er
#define OK(call) do { *er = 0; const int r_ = (call); CHECK(!r_, "%s: %d %s", #call, r_, er); } while (0)
static WJBuf got;
static int ask(Vfs *v, const char *f, ...) {
    static char q[70000]; va_list a; va_start(a, f); vsnprintf(q, sizeof q, f, a); va_end(a); *er = 0; got.n = 0; const int rc = vcol_code(v, q, strlen(q), &got, ER);
    wjb_put(&got, "", 1); got.n--; if (!rc) { WJDoc d; wj_init(&d); CHECK(wj_parse(&d, got.p, got.n) >= 0, "no JSON from %.200s: %.300s", q, (char *)got.p); wj_free(&d); } return rc;
}
#define DO(...) do { const int r_ = ask(__VA_ARGS__); CHECK(!r_, "%d %s", r_, er); } while (0)
#define NO(code, ...) do { const int r_ = ask(__VA_ARGS__); CHECK(r_ == (code), "%d instead of %d (%s) %.200s", r_, (int)(code), er, r_ ? "" : (char *)got.p); } while (0)
static int has(const char *s) { return strstr((char *)got.p, s) != NULL; }
#define HAS(s) CHECK(has(s), "no %s in %.700s", s, (char *)got.p)
#define HASNT(s) CHECK(!has(s), "%s in %.700s", s, (char *)got.p)
static void word(const char *key, char *to, size_t room) { char k[60]; snprintf(k, sizeof k, "\"%s\":\"", key); const char *p = strstr((char *)got.p, k); *to = 0; if (p) { p += strlen(k); size_t n = strcspn(p, "\""); snprintf(to, room, "%.*s", (int)n, p); } }
static int shell(const char *f, ...) { char q[3000]; va_list a; va_start(a, f); vsnprintf(q, sizeof q, f, a); va_end(a); const int r = system(q); return WIFEXITED(r) ? WEXITSTATUS(r) : -1; }
static void put(Vfs *v, const char *path, const char *text) { OK(vfs_put(v, path, (const uint8_t *)text, strlen(text), ER)); }
static char *text_of(Vfs *v, const char *path) { static char t[4][3000]; static int k; char *o = t[k++ & 3]; uint64_t n = 0; *o = 0; if (vfs_read(v, path, 0, (uint8_t *)o, 2999, &n, ER)) return strcpy(o, "(not there)"); o[n] = 0; return o; }
#define TEXT(v, path, want) do { const char *t_ = text_of(v, path); CHECK(!strcmp(t_, want), "%s is '%.200s' and not '%.200s'", path, t_, want); } while (0)
static Vfs *open_as(uint64_t user) { Vfs *v = NULL; VfsOpt o; memset(&o, 0, sizeof o); o.user = user; o.wait_ms = 60000; OK(vfs_open(file, &o, &v, ER)); return v; }
static void shut(Vfs *v) { OK(vfs_close(v, ER)); }
static Vfs *fresh(void) { OK(vfs_make(file, VFS_LINUX, 0, ER)); Vfs *v = open_as(0); OK(vfs_folder(v, "/code", -1, 0, ER)); return v; }

static int have(const char *name) { const int rc = ask(NULL, "{\"do\":\"on\",\"name\":\"%s\"}", name); if (rc) printf("dev: %s left out: %s\n", name, er); return !rc; }
static void trust(Vfs *v, const char *more) { char s[80]; DO(v, "{\"do\":\"trust\",\"folder\":\"/code\"%s}", more); word("state", s, sizeof s); CHECK(strlen(s) == 64, "no state"); DO(v, "{\"do\":\"trust\",\"folder\":\"/code\",\"state\":\"%s\"%s}", s, more); }
#define HELLO "#include <stdio.h>\nint main(int c, char **v) { char b[99] = \"\"; if (fgets(b, 99, stdin)) {} printf(\"hi %s %s\\n\", c > 1 ? v[1] : \"-\", b); return c > 2; }\n"

static void in_c(void) {
    Vfs *v = fresh(); put(v, "/code/a.c", HELLO); NO(VU_E_ARG, v, "{\"do\":\"tools\",\"x\":1}"); NO(VU_E_ARG, v, "{\"do\":\"nonsense\"}"); NO(VU_E_ARG, NULL, "{\"do\":\"build\",\"folder\":\"/code\"}"); NO(VU_E_ARG, v, "{\"do\":\"build\",\"folder\":\"/code/../x\"}");
    NO(VU_E_PERM, v, "{\"do\":\"build\",\"folder\":\"/code\",\"file\":\"a.c\"}"); trust(v, ""); NO(VU_E_UNSUPPORTED, v, "{\"do\":\"build\",\"folder\":\"/code\",\"file\":\"a.c\"}"); CHECK(strstr(er, "not linked"), "%s", er);
    if (!have("gcc")) { shut(v); return; }
    DO(v, "{\"do\":\"check\",\"folder\":\"/code\",\"file\":\"a.c\"}"); HAS("\"ok\":true"); HAS("\"locks\":[\"files\",\"network\"]"); DO(v, "{\"do\":\"build\",\"folder\":\"/code\",\"file\":\"a.c\"}"); HAS("\"ok\":true"); HAS("\"out\":[{\"path\":\"vcol-build/a\",\"size\":");
    DO(v, "{\"do\":\"run\",\"folder\":\"/code\",\"file\":\"a.c\",\"args\":[\"you; echo no\"],\"input\":\"typed\"}"); HAS("hi you; echo no typed\\n"); DO(v, "{\"do\":\"run\",\"folder\":\"/code\",\"file\":\"a.c\",\"args\":[\"1\",\"2\"]}"); HAS("\"ok\":false"); HAS("\"code\":1");
    /* messages */
    put(v, "/code/bad.c", "int main(void) {\n    int x = \"a\";\n    return y;\n}\n"); DO(v, "{\"do\":\"check\",\"folder\":\"/code\",\"file\":\"bad.c\"}"); HAS("\"ok\":false"); HAS("{\"path\":\"bad.c\",\"line\":3,\"column\":12,\"kind\":\"error\",\"text\":\""); OK(vfs_remove(v, "/code/bad.c", ER));
    NO(VU_E_NOTFOUND, v, "{\"do\":\"build\",\"folder\":\"/code\",\"file\":\"no.c\"}"); NO(VU_E_ARG, v, "{\"do\":\"build\",\"folder\":\"/code\",\"file\":\"../a.c\"}"); NO(VU_E_UNSUPPORTED, v, "{\"do\":\"test\",\"folder\":\"/code\",\"file\":\"a.c\"}");
    /* all of the folder, as C does it */
    DO(v, "{\"do\":\"build\",\"folder\":\"/code\"}"); HAS("vcol-build/app"); DO(v, "{\"do\":\"run\",\"folder\":\"/code\",\"args\":[\"all\"]}"); HAS("hi all"); DO(v, "{\"do\":\"languages\",\"folder\":\"/code\"}"); HAS("\"name\":\"c\",\"files\":1,\"tool\":\"gcc\",\"on\":true"); HAS("format: 1\\nlanguages:\\n  c: {version: \\\">=");
    /* only what changed is laid out anew: the times of the others stay, so that make knows it */
    char t[60]; if (have("make")) {
        put(v, "/code/Makefile", "a: a.o b.o\n\t$(CC) -o a a.o b.o\n%.o: %.c\n\t@echo compile $<\n\t@$(CC) -c -o $@ $<\ntest: a\n\t@echo tested\n"); put(v, "/code/b.c", "int b;\n"); NO(VU_E_PERM, v, "{\"do\":\"build\",\"folder\":\"/code\"}"); CHECK(strstr(er, "Makefile"), "%s", er); trust(v, "");
        DO(v, "{\"do\":\"build\",\"folder\":\"/code\"}"); HAS("compile a.c"); HAS("compile b.c"); put(v, "/code/b.c", "int bb;\n"); DO(v, "{\"do\":\"test\",\"folder\":\"/code\"}"); HASNT("compile a.c"); HAS("compile b.c"); HAS("tested"); OK(vfs_remove(v, "/code/b.c", ER)); DO(v, "{\"do\":\"build\",\"folder\":\"/code\"}"); HAS("up to date");
    }
    DO(v, "{\"do\":\"clean\",\"folder\":\"/code\"}"); NO(VU_E_NOTFOUND, v, "{\"do\":\"keep\",\"folder\":\"/code\",\"path\":\"a\"}"); snprintf(t, sizeof t, "x"); (void)t; DO(v, "{\"do\":\"distrust\",\"folder\":\"/code\"}"); NO(VU_E_PERM, v, "{\"do\":\"check\",\"folder\":\"/code\",\"file\":\"a.c\"}"); shut(v);
}
static void file_(void) {
    Vfs *v = fresh(); NO(VU_E_NOTFOUND, v, "{\"do\":\"config\",\"folder\":\"/code\"}"); NO(VU_E_NOTFOUND, v, "{\"do\":\"plan\",\"folder\":\"/code\"}");
#define CONF(text) do { put(v, "/code/code.yaml", text); DO(v, "{\"do\":\"config\",\"folder\":\"/code\"}"); } while (0)
    CONF("format: 1\nlanguages:\n  c: {tool: gcc, version: \">=13\"}\n  python: {version: \"3.13\"}\n  rust:\nlibraries:\n  python: {file: requirements.txt}\n  system: [libssl-dev]\nsources:\n  python:\n    linux-x86_64: {url: \"https://example.org/p.tar.gz\", sha256: \"0123456789012345678901234567890123456789012345678901234567890123\", bin: bin/python3}\ntasks:\n  build: {run: [cc, -o, app, a.c], out: [app]}   # a note\n  test: {run: [app, \"a b\"], needs: [build]}\nenv: {RUST_BACKTRACE: \"1\"}\nlimits: {minutes: 5, memory: 1G, processes: 99}\n");
    HAS("\"ok\":true,\"mistakes\":[]"); HAS("\"name\":\"test\",\"run\":[\"app\",\"a b\"],\"needs\":[\"build\"]"); HAS("\"version\":\">=13\"");
    CONF("format: 1\nlanguages:\n  c: {}\n  cobol: {}\n  go: {version: 1.10}\nnonsense: 1\ntasks:\n  a: {run: [x], needs: [b]}\n  b: {run: [x], needs: [a]}\n  c: {run: \"rm -rf /\"}\n  d: {run: [x], out: [../x]}\nenv:\n  LD_PRELOAD: \"x\"\n  Path: \"y\"\n");
    HAS("\"ok\":false"); HAS("{\"line\":4,\"text\":\"cobol"); HAS("{\"line\":5,\"text\":\"put it in quotes"); HAS("{\"line\":6,\"text\":\"'nonsense'"); HAS("needs itself"); HAS("{\"line\":10,\"text\":\"a list is needed"); HAS("{\"line\":11,\"text\":\"../x leads out"); HAS("LD_PRELOAD: Vcol"); HAS("Path: Vcol"); NO(VU_E_ARG, v, "{\"do\":\"plan\",\"folder\":\"/code\"}");
    CONF("format: 1\nsources:\n  z:\n    any: {url: \"http://example.org/x\", sha256: \"00\"}\n  c:\n    linux-x86_64: {url: \"https://user:pw@example.org/x\", sha256: \"00\", bin: x}\n    beos: {}\n"); HAS("begins with https"); HAS("beos: linux-"); CONF("format: 2\n"); HAS("only format 1"); CONF("languages: {c: {}}\n"); HAS("format: 1  is missing"); CONF("[1, 2"); HAS("cannot be read"); CONF("format: 1\nlanguages: [c]\n"); HAS("names with something behind"); CONF("- 1\n"); HAS("it has to be as in"); CONF(""); HAS("\"ok\":false");
    CONF("format: 1\nlanguages: {c: {tool: rust}}\nlimits: {memory: much, minutes: 0, x: 1}\nlibraries: {c: {file: x}, rust: {file: x.toml}, python: {}, system: [\"-y\"]}\n"); HAS("rust is no program for c"); HAS("much: as in 4G"); HAS("a number from 1 to 1440"); HAS("a file with the name Cargo.toml"); HAS("-y is no name of a package");
    put(v, "/code/code.json", "{\"format\":1}"); NO(VU_E_ARG, v, "{\"do\":\"config\",\"folder\":\"/code\"}"); OK(vfs_remove(v, "/code/code.yaml", ER)); DO(v, "{\"do\":\"config\",\"folder\":\"/code\"}"); HAS("\"file\":\"code.json\",\"ok\":true"); shut(v);
}
static void trusting(void) {
    Vfs *v = fresh(); if (!have("gcc")) { shut(v); return; } char s[80]; put(v, "/code/a.c", HELLO); put(v, "/code/code.yaml", "format: 1\nlanguages: {c: {}}\ntasks:\n  go: {run: [cc, -o, app, a.c], out: [app]}\n");
    DO(v, "{\"do\":\"trust\",\"folder\":\"/code\"}"); HAS("\"trusted\":false"); HAS("\"files\":[\"code.yaml\"]"); word("state", s, sizeof s); put(v, "/code/code.yaml", "format: 1\nlanguages: {c: {}}\ntasks:\n  go: {run: [cc, -o, app, a.c, -lm], out: [app]}\n"); NO(VU_E_CONFLICT, v, "{\"do\":\"trust\",\"folder\":\"/code\",\"state\":\"%s\"}", s);
    trust(v, ""); DO(v, "{\"do\":\"task\",\"folder\":\"/code\",\"name\":\"go\"}"); HAS("\"ok\":true"); put(v, "/code/a.c", HELLO "/* */"); DO(v, "{\"do\":\"task\",\"folder\":\"/code\",\"name\":\"go\"}"); OK(vfs_folder(v, "/code/x", -1, 0, ER)); put(v, "/code/x/build.rs", "fn main() {}"); NO(VU_E_PERM, v, "{\"do\":\"task\",\"folder\":\"/code\",\"name\":\"go\"}"); CHECK(strstr(er, "x/build.rs"), "%s", er);
    DO(v, "{\"do\":\"trust\",\"folder\":\"/code\"}"); HAS("\"changed\":[\"x/build.rs\"]"); trust(v, ",\"strict\":true"); DO(v, "{\"do\":\"task\",\"folder\":\"/code\",\"name\":\"go\"}"); put(v, "/code/a.c", HELLO); NO(VU_E_PERM, v, "{\"do\":\"task\",\"folder\":\"/code\",\"name\":\"go\"}"); CHECK(strstr(er, "a.c"), "%s", er);
    /* another folder of the same file, and the same folder of another one, are not meant */
    trust(v, ""); OK(vfs_folder(v, "/other", -1, 0, ER)); put(v, "/other/a.c", HELLO); NO(VU_E_PERM, v, "{\"do\":\"check\",\"folder\":\"/other\",\"file\":\"a.c\"}"); shut(v); char to[600], was[400]; snprintf(to, sizeof to, "%s/copy.vcol", dir); OK(vu_copy(file, to, VU_CREATE, ER)); snprintf(was, sizeof was, "%s", file); snprintf(file, sizeof file, "%.390s", to); v = open_as(0); NO(VU_E_PERM, v, "{\"do\":\"check\",\"folder\":\"/code\",\"file\":\"a.c\"}"); shut(v); snprintf(file, sizeof file, "%s", was);
}
static void locks(void) {
    Vfs *v = fresh(); if (!have("gcc")) { shut(v); return; } char q[4000], t[700]; snprintf(t, sizeof t, "%s/secret", dir); FILE *f = fopen(t, "w"); fputs("secret", f); fclose(f);
    snprintf(q, sizeof q, "#include <stdio.h>\n#include <stdlib.h>\n#include <unistd.h>\n#include <fcntl.h>\n#include <signal.h>\n#include <sys/socket.h>\n#include <sys/un.h>\nint main(void) {\n printf(\"read %%d\\n\", open(\"%s\", 0)); printf(\"write %%d\\n\", open(\"%s/new\", O_WRONLY | O_CREAT, 0600)); printf(\"laid %%d\\n\", open(\"../laid\", O_WRONLY)); printf(\"lib %%d\\n\", open(\"../libs/x\", O_WRONLY | O_CREAT, 0600));\n"
             " printf(\"net %%d %%d\\n\", socket(AF_INET, SOCK_STREAM, 0), socket(AF_UNIX, SOCK_STREAM, 0)); int p[2]; printf(\"pair %%d %%d\\n\", socketpair(AF_UNIX, SOCK_DGRAM, 0, p), socketpair(AF_UNIX, SOCK_STREAM, 0, p)); printf(\"kill %%d\\n\", kill(%d, 0)); printf(\"home %%s\\n\", getenv(\"HOME\")); printf(\"own %%d\\n\", open(\"mine\", O_WRONLY | O_CREAT, 0600) > 0);\n"
             " fflush(stdout); if (!fork()) { setsid(); if (!fork()) { sleep(97); } _exit(0); } return 0; }\n", t, dir, (int)getpid());
    put(v, "/code/a.c", q); trust(v, ""); DO(v, "{\"do\":\"run\",\"folder\":\"/code\",\"file\":\"a.c\"}"); HAS("read -1\\n"); HAS("write -1\\n"); HAS("laid -1\\n"); HAS("lib -1\\n"); HAS("net -1 -1\\n"); HAS("pair -1 0\\n"); HAS("own 1\\n"); HAS("\"code\":0"); CHECK(shell("pgrep -f '%s/.*vcol-build/a$' > /dev/null", dir) == 1, "something still runs");
    if (shell("test $(uname -r | cut -d. -f1) -ge 7 -o \\( $(uname -r | cut -d. -f1) -eq 6 -a $(uname -r | cut -d. -f2) -ge 12 \\)") == 0) HAS("kill -1\\n");
    /* limits */
    put(v, "/code/m.c", "#include <stdlib.h>\n#include <string.h>\n#include <unistd.h>\nint main(void) { for (int k = 0; k < 6; k++) if (!fork()) { volatile char *p = malloc(40 << 20); for (int i = 0; p && i < 40 << 20; i += 1024) p[i] = 1; sleep(9); return 0; } sleep(9); return 0; }\n"); put(v, "/code/w.c", "int main(void) { for (;;) {} }\n"); put(v, "/code/fork.c", "#include <unistd.h>\nint main(void) { for (;;) fork(); }\n"); put(v, "/code/say.c", "#include <stdio.h>\nint main(void) { for (int k = 0; k < 3000000; k++) puts(\"0123456789\"); return 0; }\n");
    put(v, "/code/who.c", "#define _GNU_SOURCE\n#include <spawn.h>\n#include <stdio.h>\n#include <sys/wait.h>\n#include <unistd.h>\nint main(void) { uid_t u = getuid(), n = (uid_t)-1; posix_spawnattr_t a; posix_spawnattr_init(&a); posix_spawnattr_setflags(&a, POSIX_SPAWN_RESETIDS); char *w[] = {\"true\", 0}, *e[] = {0}; pid_t p; int st = -1, rc = posix_spawn(&p, \"/bin/true\", 0, &a, w, e); if (!rc) waitpid(p, &st, 0);\n"
        " printf(\"spawn %d %d own %d %d other %d %d %d %d %d\\n\", rc, st, setresuid(n, u, n), setresgid(n, getgid(), n), setresuid(n, u + 1, n), setresuid(u, u, u), setresuid(n, n, u), setresgid(n, getgid() + 1, n), setuid(u)); return 0; }\n");
    trust(v, ""); DO(v, "{\"do\":\"run\",\"folder\":\"/code\",\"file\":\"who.c\"}"); HAS("spawn 0 0 own 0 0 other -1 -1 -1 -1 -1");      /* make 4.3 starts everything that way */
    put(v, "/code/code.yaml", "format: 1\nlimits: {memory: 128M, processes: 60}\n"); trust(v, ""); DO(v, "{\"do\":\"run\",\"folder\":\"/code\",\"file\":\"m.c\"}"); HAS("\"ended\":\"it needs more than 128 MiB"); DO(v, "{\"do\":\"run\",\"folder\":\"/code\",\"file\":\"w.c\",\"limit_s\":3}"); HAS("\"ended\":\"it was not done after 3 seconds\""); HAS("\"ok\":false");
    DO(v, "{\"do\":\"run\",\"folder\":\"/code\",\"file\":\"fork.c\",\"limit_s\":4}"); HAS("\"ended\":\"it ");
    /* the same, each in a session of its own: no signal reaches all of them at once */
    put(v, "/code/fork.c", "#include <unistd.h>\nint main(void) { for (;;) { fork(); setsid(); } }\n"); trust(v, ""); DO(v, "{\"do\":\"run\",\"folder\":\"/code\",\"file\":\"fork.c\",\"limit_s\":4}"); HAS("\"ended\":\"it "); DO(v, "{\"do\":\"run\",\"folder\":\"/code\",\"file\":\"say.c\"}"); HAS("\"more\":true"); CHECK(got.n < 40u << 20, "%llu bytes", (unsigned long long)got.n); CHECK(shell("pgrep -f '%s/.*[v]col-build/' > /dev/null", dir) == 1, "something still runs"); shut(v);
}
static void keeping(void) {
    Vfs *v = fresh(); if (!have("gcc")) { shut(v); return; } char q[3000], s[700]; snprintf(s, sizeof s, "%s/secret", dir); FILE *f = fopen(s, "w"); fputs("secret", f); fclose(f); OK(vfs_folder(v, "/code/lib", -1, 0, ER)); put(v, "/code/lib/x.txt", "old\n"); put(v, "/code/y.txt", "y\n");
    snprintf(q, sizeof q, "#include <stdio.h>\n#include <sys/stat.h>\n#include <unistd.h>\nint main(void) { FILE *f = fopen(\"lib/x.txt\", \"w\"); fputs(\"new\\n\", f); fclose(f); mkdir(\"res\", 0700); mkdir(\"res/in\", 0700); f = fopen(\"res/in/r\", \"w\"); fputs(\"result\", f); fclose(f); symlink(\"%s\", \"res/s\"); symlink(\"%s\", \"link\"); unlink(\"y.txt\"); symlink(\"%s\", \"y.txt\"); return 0; }\n", s, dir, s);
    put(v, "/code/a.c", q); trust(v, ""); DO(v, "{\"do\":\"run\",\"folder\":\"/code\",\"file\":\"a.c\"}"); HAS("\"changed\":[\"lib/x.txt\",\"y.txt\"]"); TEXT(v, "/code/lib/x.txt", "old\n"); DO(v, "{\"do\":\"look\",\"folder\":\"/code\",\"path\":\"lib/x.txt\"}"); HAS("{\"was\":\"old\\n\",\"now\":\"new\\n\"}"); DO(v, "{\"do\":\"look\",\"folder\":\"/code\",\"path\":\"y.txt\"}"); HAS("\"now\":null");
    NO(VU_E_NOTFOUND, v, "{\"do\":\"keep\",\"folder\":\"/code\",\"path\":\"y.txt\"}"); NO(VU_E_NOTFOUND, v, "{\"do\":\"keep\",\"folder\":\"/code\",\"path\":\"link/secret\"}"); NO(VU_E_NOTFOUND, v, "{\"do\":\"keep\",\"folder\":\"/code\",\"path\":\"res/s\"}"); DO(v, "{\"do\":\"keep\",\"folder\":\"/code\",\"path\":\"res\",\"to\":\"kept/all\"}"); HAS("[\"kept/all/in/r\"]"); TEXT(v, "/code/kept/all/in/r", "result");
    NO(VU_E_EXISTS, v, "{\"do\":\"keep\",\"folder\":\"/code\",\"path\":\"res/in/r\",\"to\":\"y.txt\"}"); DO(v, "{\"do\":\"keep\",\"folder\":\"/code\",\"path\":\"vcol-build/a\",\"to\":\"bin/a\"}"); VfsEntry e; OK(vfs_stat(v, "/code/bin/a", &e, ER)); CHECK(vfs_perm_class(e.mode, e.perm, VFS_FILE, VFS_OWNER) & VFS_EXECUTE, "no program");
    put(v, "/code/lib/x.txt", "else\n"); NO(VU_E_CONFLICT, v, "{\"do\":\"keep\",\"folder\":\"/code\",\"path\":\"lib/x.txt\"}"); DO(v, "{\"do\":\"keep\",\"folder\":\"/code\",\"path\":\"lib/x.txt\",\"replace\":true}"); TEXT(v, "/code/lib/x.txt", "new\n"); NO(VU_E_ARG, v, "{\"do\":\"keep\",\"folder\":\"/code\",\"path\":\"../laid\"}"); NO(VU_E_ARG, v, "{\"do\":\"keep\",\"folder\":\"/code\",\"path\":\"a.c\",\"to\":\".vgit/state/1.json\"}");
    /* the links that the run has left lead nobody out of the copy: a folder with their name is laid out as a folder */
    OK(vfs_folder(v, "/code/link", -1, 0, ER)); put(v, "/code/link/secret", "not there"); put(v, "/code/a.c", "int main(void) { return 0; }\n"); DO(v, "{\"do\":\"run\",\"folder\":\"/code\",\"file\":\"a.c\"}"); HAS("\"changed\":[]"); CHECK(shell("grep -qx secret '%s'", s) == 0, "a file outside was written over");
    OK(vfs_link(v, "/code/out", (const uint8_t *)"../../x", 7, ER)); OK(vfs_link(v, "/code/in", (const uint8_t *)"lib/x.txt", 9, ER)); DO(v, "{\"do\":\"check\",\"folder\":\"/code\",\"file\":\"a.c\"}"); HAS("\"left\":[\"out\"]"); shut(v);
}
static void install(void) {
#if defined(__linux__) && defined(__x86_64__)
    Vfs *v = fresh(); char sum[80] = "", sum2[80] = "", q[3000], n[80]; if (shell("cd '%s' && mkdir -p f/bin pk/tool/bin out && printf '#!/bin/sh\\nif [ \"$1\" = --version ]; then echo Python 3.77.1; else echo \"I am it $*\"; fi\\n' > pk/tool/bin/python3 && chmod 755 pk/tool/bin/python3 && tar -C pk -czf f/a.tar.gz tool && tar -C pk -cJf f/a.tar.xz tool && printf x > f/z && tar -C f -czf f/evil.tar.gz --transform 's,^z,../../z,' -P z && sha256sum f/a.tar.gz | cut -c1-64 > s1 && sha256sum f/evil.tar.gz | cut -c1-64 > s2 && sha256sum f/a.tar.xz | cut -c1-64 > s3", dir)) { printf("dev: no archives can be made here\n"); shut(v); return; }
    char p[700]; FILE *f; snprintf(p, sizeof p, "%s/f/bin/curl", dir); f = fopen(p, "w"); CHECK(f != NULL, "no curl"); if (f) { fputs("#!/bin/sh\n[ \"$1\" = --version ] && { echo curl 9.9.9; exit; }\nwhile [ $# -gt 0 ]; do case $1 in --output) o=$2;; --url) u=$2;; esac; shift; done\n[ -f \"${0%/bin/curl}/${u##*/}\" ] || { echo 'curl: (22) 404' >&2; exit 22; }\ncat \"${0%/bin/curl}/${u##*/}\" > \"$o\"\n", f); fclose(f); chmod(p, 0755); }
    DO(NULL, "{\"do\":\"on\",\"name\":\"curl\",\"path\":\"%s/f/bin/curl\"}", dir); HAS("\"version\":\"9.9.9\"");
    snprintf(p, sizeof p, "%s/s1", dir); f = fopen(p, "r"); CHECK(f && fscanf(f, "%64s", sum) == 1, "no sum"); if (f) fclose(f); snprintf(p, sizeof p, "%s/s2", dir); f = fopen(p, "r"); CHECK(f && fscanf(f, "%64s", sum2) == 1, "no sum"); if (f) fclose(f);
#define SOURCE(name, s) do { snprintf(q, sizeof q, "format: 1\nlanguages: {python: {version: \"3.77\"}}\nlibraries: {system: [libx]}\nsources:\n  python:\n    any: {url: \"https://example.org/%s\", sha256: \"%s\", bin: bin/python3}\n  data:\n    any: {url: \"https://example.org/%s\", sha256: \"%s\"}\n", name, s, name, s); put(v, "/code/code.yaml", q); } while (0)
    put(v, "/code/main.py", "x"); SOURCE("a.tar.gz", sum); DO(v, "{\"do\":\"plan\",\"folder\":\"/code\"}"); HAS("\"ready\":false"); HAS("\"what\":\"download\",\"name\":\"python\",\"url\":\"https://example.org/a.tar.gz\""); HAS("libx"); word("plan", n, sizeof n); NO(VU_E_CONFLICT, v, "{\"do\":\"install\",\"folder\":\"/code\",\"plan\":\"%064d\"}", 0);
    put(v, "/code/setup.py", "x"); NO(VU_E_CONFLICT, v, "{\"do\":\"install\",\"folder\":\"/code\",\"plan\":\"%s\"}", n); DO(v, "{\"do\":\"plan\",\"folder\":\"/code\"}"); word("plan", n, sizeof n); DO(v, "{\"do\":\"install\",\"folder\":\"/code\",\"plan\":\"%s\"}", n); HAS("\"ready\":true"); HAS("\"version\":\"3.77.1\"");
    NO(VU_E_PERM, v, "{\"do\":\"run\",\"folder\":\"/code\"}"); trust(v, ""); DO(v, "{\"do\":\"run\",\"folder\":\"/code\"}"); HAS("I am it main.py"); HAS("\"ok\":true");
#define INSTALL() do { DO(v, "{\"do\":\"plan\",\"folder\":\"/code\"}"); word("plan", n, sizeof n); } while (0)
    char no[80]; snprintf(no, sizeof no, "%064d", 1); SOURCE("a.tar.gz", no); INSTALL(); NO(VU_E_DATA, v, "{\"do\":\"install\",\"folder\":\"/code\",\"plan\":\"%s\"}", n); CHECK(strstr(er, "thrown away unopened"), "%s", er); SOURCE("evil.tar.gz", sum2); INSTALL(); NO(VU_E_DATA, v, "{\"do\":\"install\",\"folder\":\"/code\",\"plan\":\"%s\"}", n); CHECK(strstr(er, "leads out"), "%s", er); SOURCE("nothing", no); INSTALL(); NO(VU_E_DATA, v, "{\"do\":\"install\",\"folder\":\"/code\",\"plan\":\"%s\"}", n);
    CHECK(shell("ls '%s/VCOL_CACHE_DIR/code/store' | grep -q tmp", dir) == 1, "something is left over"); if (have("xz")) { snprintf(p, sizeof p, "%s/s3", dir); f = fopen(p, "r"); CHECK(f && fscanf(f, "%64s", sum) == 1, "no sum"); if (f) fclose(f); SOURCE("a.tar.xz", sum); INSTALL(); DO(v, "{\"do\":\"install\",\"folder\":\"/code\",\"plan\":\"%s\"}", n); HAS("\"ready\":true"); }
    DO(NULL, "{\"do\":\"clean\",\"all\":true}"); CHECK(shell("test -z \"$(ls '%s/VCOL_CACHE_DIR/code/store')\"", dir) == 0, "not clean"); shut(v);
#endif
}
static void others(void) {
    Vfs *v = fresh(); if (!have("gcc")) { shut(v); return; } put(v, "/code/a.c", HELLO); put(v, "/code/code.yaml", "format: 1\ntasks:\n  net: {run: [cc, --version], network: true}\n  my: {run: [cc, --version]}\n"); trust(v, "");
#define FAR(user) "\"folder\":\"/code\",\"far\":true,\"user\":\"" user "\""
    NO(VU_E_PERM, v, "{\"do\":\"run\",\"file\":\"a.c\"," FAR("ben") "}"); DO(NULL, "{\"do\":\"builders\"}"); HAS("[]"); DO(NULL, "{\"do\":\"allow\",\"user\":\"ben\"}"); DO(NULL, "{\"do\":\"allow\",\"user\":\"ben\"}"); HAS("[\"ben\"]"); DO(NULL, "{\"do\":\"allow\",\"user\":\"eve\"}"); DO(NULL, "{\"do\":\"forbid\",\"user\":\"eve\"}"); HAS("[\"ben\"]"); NO(VU_E_PERM, v, "{\"do\":\"run\",\"file\":\"a.c\"," FAR("eve") "}"); NO(VU_E_ARG, v, "{\"do\":\"run\",\"folder\":\"/code\",\"file\":\"a.c\",\"far\":true}");
    DO(v, "{\"do\":\"run\",\"file\":\"a.c\",\"limit_s\":86400," FAR("ben") "}"); HAS("\"ok\":true"); DO(v, "{\"do\":\"task\",\"name\":\"my\"," FAR("ben") "}"); NO(VU_E_PERM, v, "{\"do\":\"task\",\"name\":\"net\"," FAR("ben") "}"); static const char *const never[] = {"install", "trust", "lock", "clean", "distrust"}; for (int k = 0; k < 5; k++) NO(VU_E_PERM, v, "{\"do\":\"%s\"," FAR("ben") "}", never[k]);
    NO(VU_E_NOTFOUND, v, "{\"do\":\"keep\",\"folder\":\"/code\",\"path\":\"vcol-build/a\"}"); DO(v, "{\"do\":\"keep\",\"path\":\"vcol-build/a\"," FAR("ben") "}");      /* each has a copy of their own */
    trust(v, ",\"less\":true"); NO(VU_E_PERM, v, "{\"do\":\"run\",\"file\":\"a.c\"," FAR("ben") "}"); DO(v, "{\"do\":\"run\",\"folder\":\"/code\",\"file\":\"a.c\"}"); put(v, "/code/Makefile", "x"); trust(v, ""); put(v, "/code/Makefile", "y"); NO(VU_E_PERM, v, "{\"do\":\"run\",\"file\":\"a.c\"," FAR("ben") "}"); trust(v, ""); DO(NULL, "{\"do\":\"forbid\",\"user\":\"ben\"}"); HAS("[]"); NO(VU_E_PERM, v, "{\"do\":\"run\",\"file\":\"a.c\"," FAR("ben") "}"); shut(v);
}
static volatile int stop_;
static void *second(void *x) { char q[] = "{\"do\":\"run\",\"folder\":\"/code\",\"file\":\"w.c\"}", e[500] = ""; WJBuf o = {0}; Vfs *v = (Vfs *)x; vcol_external_watch(&stop_, NULL, NULL); const int rc = vcol_code(v, q, strlen(q), &o, e, sizeof e); vcol_external_watch(NULL, NULL, NULL); free(o.p); return (void *)(intptr_t)(rc == VU_E_OTHER && strstr(e, "stopped") ? 0 : rc ? rc : 1); }
static void broken(void) {
    Vfs *v = fresh(), *w; if (!have("gcc")) { shut(v); return; } put(v, "/code/w.c", "#include <unistd.h>\nint main(void) { sleep(98); }\n"); put(v, "/code/a.c", HELLO); trust(v, ""); w = open_as(0); pthread_t t; void *rc; pthread_create(&t, NULL, second, w); while (shell("pgrep -f '%s/.*vcol-build/w$' > /dev/null", dir)) usleep(50000);
    NO(VU_E_BUSY, v, "{\"do\":\"run\",\"folder\":\"/code\",\"file\":\"a.c\"}"); NO(VU_E_BUSY, v, "{\"do\":\"clean\",\"folder\":\"/code\"}"); __atomic_store_n(&stop_, 1, __ATOMIC_RELEASE); pthread_join(t, &rc); CHECK(!rc, "%ld", (long)(intptr_t)rc); CHECK(shell("pgrep -f '%s/.*vcol-build/w$' > /dev/null", dir) == 1, "it still runs"); DO(v, "{\"do\":\"run\",\"folder\":\"/code\",\"file\":\"a.c\"}"); shut(w);
    /* the program that asked is killed: all goes with it, and the next one finds all in order */
    for (int k = 0; k < 6; k++) {
        shut(v); const pid_t p = fork(); if (!p) { v = open_as(0); for (int i = 0; i < 300; i++) { char x[60], big[2000]; snprintf(x, sizeof x, "/code/f%d", i); memset(big, 'a' + k, sizeof big); big[sizeof big - 1] = 0; (void)vfs_put(v, x, (uint8_t *)big, 2000, ER); } (void)ask(v, "{\"do\":\"run\",\"folder\":\"/code\",\"file\":\"w.c\"}"); _exit(0); }
        usleep(100000 + (unsigned)k * 150000); if (k > 3) for (int i = 0; i < 100 && shell("pgrep -f '%s/.*vcol-build/w$' > /dev/null", dir); i++) usleep(50000);
        kill(p, SIGKILL); waitpid(p, NULL, 0); v = open_as(0); DO(v, "{\"do\":\"run\",\"folder\":\"/code\",\"file\":\"a.c\"}"); HAS("\"ok\":true"); HAS("\"changed\":[]"); CHECK(shell("pgrep -f '%s/.*vcol-build/w$' > /dev/null", dir) == 1, "it still runs");
        for (int i = 0; i < 300; i += 37) { char x[60]; snprintf(x, sizeof x, "f%d", i); VfsEntry e; char y[80]; snprintf(y, sizeof y, "/code/%s", x); if (!vfs_stat(v, y, &e, ER)) { DO(v, "{\"do\":\"look\",\"folder\":\"/code\",\"path\":\"%s\"}", x); const char *a = strstr((char *)got.p, "\"was\":\""), *b = strstr((char *)got.p, "\"now\":\""); CHECK(!a || (b && !strncmp(a + 7, b + 7, 1900)), "%s was laid out wrongly", x); } }
    }
    shut(v);
}
static void rust(void) {
    Vfs *v = fresh(); if (!have("rust")) { shut(v); return; } OK(vfs_folder(v, "/code/src", -1, 0, ER)); put(v, "/code/Cargo.toml", "[package]\nname = \"r\"\nversion = \"0.1.0\"\nedition = \"2021\"\n"); put(v, "/code/src/main.rs", "fn main() {\n    println!(\"hi {:?}\", std::env::args().skip(1).collect::<Vec<_>>());\n}\n#[test]\nfn a() {}\n#[test]\nfn b() {\n    assert_eq!(1, 2);\n}\n"); trust(v, "");
    DO(v, "{\"do\":\"check\",\"folder\":\"/code\"}"); HAS("\"ok\":true"); DO(v, "{\"do\":\"test\",\"folder\":\"/code\"}"); HAS("\"tests\":{\"passed\":1,\"failed\":1}"); HAS("{\"path\":\"src/main.rs\",\"line\":8,\"column\":0,\"kind\":\"error\",\"text\":\"assertion"); DO(v, "{\"do\":\"run\",\"folder\":\"/code\",\"args\":[\"--x\"]}"); HAS("hi [\\\"--x\\\"]");
    put(v, "/code/src/main.rs", "fn main() {\n    let x: u8 = \"a\";\n}\n"); DO(v, "{\"do\":\"build\",\"folder\":\"/code\"}"); HAS("\"ok\":false"); HAS("{\"path\":\"src/main.rs\",\"line\":2,\"column\":17,\"kind\":\"error\",\"text\":\"mismatched types\"}"); put(v, "/code/one.rs", "fn main() { println!(\"one\"); }"); DO(v, "{\"do\":\"run\",\"folder\":\"/code\",\"file\":\"one.rs\"}"); HAS("one\\n"); shut(v);
}
static void go_(void) {
    Vfs *v = fresh(); if (!have("go")) { shut(v); return; } put(v, "/code/go.mod", "module g\n\ngo 1.21\n"); put(v, "/code/main.go", "package main\n\nimport \"fmt\"\n\nfunc main() { fmt.Println(\"hi\") }\n"); put(v, "/code/a_test.go", "package main\n\nimport \"testing\"\n\nfunc TestA(t *testing.T) {}\nfunc TestB(t *testing.T) { t.Fatal(\"no\") }\n"); trust(v, "");
    DO(v, "{\"do\":\"check\",\"folder\":\"/code\"}"); HAS("\"ok\":true"); DO(v, "{\"do\":\"build\",\"folder\":\"/code\"}"); HAS("vcol-build"); DO(v, "{\"do\":\"test\",\"folder\":\"/code\"}"); HAS("\"tests\":{\"passed\":1,\"failed\":1}"); HAS("{\"path\":\"a_test.go\",\"line\":6,"); DO(v, "{\"do\":\"run\",\"folder\":\"/code\"}"); HAS("hi\\n");
    put(v, "/code/main.go", "package main\n\nfunc main() { x }\n"); DO(v, "{\"do\":\"build\",\"folder\":\"/code\"}"); HAS("{\"path\":\"main.go\",\"line\":3,\"column\":15,\"kind\":\"error\",\"text\":\"undefined: x\"}"); shut(v);
}
static void python(void) {
    Vfs *v = fresh(); if (!have("python")) { shut(v); return; } put(v, "/code/main.py", "import sys\nprint('hi', sys.argv[1:], input())\n"); put(v, "/code/test_a.py", "import unittest\nclass A(unittest.TestCase):\n    def test_a(self): pass\n    def test_b(self): self.assertEqual(1, 2)\n"); trust(v, ""); DO(v, "{\"do\":\"check\",\"folder\":\"/code\"}"); HAS("\"ok\":true");
    DO(v, "{\"do\":\"run\",\"folder\":\"/code\",\"args\":[\"\\u00e4 b\"],\"input\":\"in\\n\"}"); HAS("hi ['\303\244 b'] in"); DO(v, "{\"do\":\"test\",\"folder\":\"/code\"}"); HAS("\"tests\":{\"passed\":1,\"failed\":1}"); HAS("{\"path\":\"test_a.py\",\"line\":4,\"column\":0,\"kind\":\"error\",\"text\":\"AssertionError: 1 != 2\"}"); put(v, "/code/bad.py", "def f(:\n"); DO(v, "{\"do\":\"check\",\"folder\":\"/code\",\"file\":\"bad.py\"}"); HAS("\"path\":\"bad.py\",\"line\":1"); HAS("SyntaxError"); shut(v);
}
static void node(void) {
    Vfs *v = fresh(); if (!have("node")) { shut(v); return; } put(v, "/code/main.js", "console.log('hi', process.argv.slice(2))\n"); put(v, "/code/a.test.js", "const t = require('node:test'); t('a', () => {}); t('b', () => { throw new Error('x') })\n"); trust(v, ""); DO(v, "{\"do\":\"check\",\"folder\":\"/code\"}"); HAS("\"ok\":true"); DO(v, "{\"do\":\"run\",\"folder\":\"/code\",\"args\":[\"q\"]}"); HAS("hi [ 'q' ]");
    DO(v, "{\"do\":\"test\",\"folder\":\"/code\"}"); HAS("\"tests\":{\"passed\":1,\"failed\":1}"); put(v, "/code/bad.js", "let x = ;\n"); DO(v, "{\"do\":\"check\",\"folder\":\"/code\",\"file\":\"bad.js\"}"); HAS("{\"path\":\"bad.js\",\"line\":1,"); put(v, "/code/package.json", "{\"name\":\"n\",\"version\":\"1.0.0\",\"scripts\":{\"build\":\"node -e \\\"console.log('built')\\\"\"}}"); NO(VU_E_PERM, v, "{\"do\":\"build\",\"folder\":\"/code\"}"); trust(v, ""); DO(v, "{\"do\":\"build\",\"folder\":\"/code\"}"); HAS("built"); HAS("\"ok\":true"); shut(v);
}
static void network(void) {                                           /* one small library each */
    char n[80]; Vfs *v = fresh(); OK(vfs_folder(v, "/code/src", -1, 0, ER)); static const struct { const char *tool, *lang, *conf, *file[4], *text[4], *run; } t[] = {
        {"python", "python", "format: 1\nlanguages: {python: {}}\nlibraries: {python: {file: requirements.txt}}\n", {"requirements.txt", "main.py"}, {"six\n", "import six\nprint('six', six.PY3)\n"}, "six True"},
        {"node", "javascript", "format: 1\nlanguages: {javascript: {}}\nlibraries: {javascript: {file: package.json}}\n", {"package.json", "main.js"}, {"{\"name\":\"n\",\"version\":\"1.0.0\",\"dependencies\":{\"is-odd\":\"3.0.1\"}}", "console.log('odd', require('is-odd')(3))\n"}, "odd true"},
        {"rust", "rust", "format: 1\nlanguages: {rust: {}}\nlibraries: {rust: {file: Cargo.toml}}\n", {"Cargo.toml", "src/main.rs"}, {"[package]\nname = \"r\"\nversion = \"0.1.0\"\nedition = \"2021\"\n[dependencies]\nitoa = \"1\"\n", "fn main() { println!(\"itoa {}\", itoa::Buffer::new().format(7)); }\n"}, "itoa 7"},
        {"go", "go", "format: 1\nlanguages: {go: {}}\nlibraries: {go: {file: go.mod}}\n", {"go.mod", "main.go"}, {"module g\n\ngo 1.21\n\nrequire golang.org/x/exp v0.0.0-20240719175910-8a7402abbf56\n", "package main\n\nimport (\n\t\"fmt\"\n\t\"golang.org/x/exp/constraints\"\n)\n\nfunc m[T constraints.Integer](a T) T { return a }\n\nfunc main() { fmt.Println(\"exp\", m(3)) }\n"}, "exp 3"}};
    for (size_t k = 0; k < 4; k++) {
        if (!have(t[k].tool)) continue;
        put(v, "/code/code.yaml", t[k].conf); for (int i = 0; i < 4 && t[k].file[i]; i++) { char p[100]; snprintf(p, sizeof p, "/code/%s", t[k].file[i]); put(v, p, t[k].text[i]); }
        DO(v, "{\"do\":\"plan\",\"folder\":\"/code\"}"); HAS("'lock' with"); trust(v, ""); NO(VU_E_UNSUPPORTED, v, "{\"do\":\"run\",\"folder\":\"/code\"}"); DO(v, "{\"do\":\"lock\",\"folder\":\"/code\",\"language\":\"%s\"}", t[k].lang); printf("%s: %s\n", t[k].lang, (char *)got.p); DO(v, "{\"do\":\"plan\",\"folder\":\"/code\"}"); HAS("\"what\":\"libraries\""); word("plan", n, sizeof n); trust(v, ""); NO(VU_E_UNSUPPORTED, v, "{\"do\":\"run\",\"folder\":\"/code\"}");
        DO(v, "{\"do\":\"install\",\"folder\":\"/code\",\"plan\":\"%s\"}", n); HAS("\"ready\":true"); DO(v, "{\"do\":\"run\",\"folder\":\"/code\"}"); HAS(t[k].run); HAS("\"ok\":true");
    }
    shut(v);
}

static void damaged(void) {                                           /* what comes from others is read without harm: code.yaml, and what programs say. Most useful under ASan */
    Vfs *v = fresh(); unsigned long long r = 88172645463325252ull;
#define RND(n) (r ^= r << 13, r ^= r >> 7, r ^= r << 17, (size_t)(r % (n)))
    static const char good[] = "format: 1\nlanguages:\n  c: {tool: gcc, version: \">=13\"}\n  rust:\nlibraries:\n  python: {file: requirements.txt}\n  system: [libssl-dev]\nsources:\n  python:\n    any: {url: \"https://example.org/p.tar.gz\", sha256: \"0123456789012345678901234567890123456789012345678901234567890123\", bin: bin/python3}\ntasks:\n  build: {run: [cc, -o, app, a.c], out: [app]}\n  test: {run: [app, \"a b\"], needs: [build], in: x, network: true}\nenv: {A: \"1\"}\nlimits: {minutes: 5, memory: 1G, processes: 99}\n", bits[] = "{}[]:,\"'\n -#./\\0\377&*!|>%@\t";
    enum { LOT = 500 }; static char text[LOT][1400], path[2 * LOT][40]; static VfsItem it[2 * LOT]; for (int k = 0; k < LOT; k++) { snprintf(path[2 * k], 40, "/code/d%d", k); snprintf(path[2 * k + 1], 40, "/code/d%d/code.yaml", k); it[2 * k] = (VfsItem){VFS_FOLDER, path[2 * k], NULL, 0, -1}; }
    for (int k = 0; k < 6 * LOT; k++) {
        char *t = text[k % LOT]; const size_t room = sizeof text[0]; size_t n = sizeof good - 1; memcpy(t, good, n);
        for (size_t z = 1 + RND(6); z; z--) { const size_t at = RND(n), kind = RND(4), m = 1 + RND(30); if (kind == 0) t[at] = bits[RND(sizeof bits - 1)]; else if (kind == 1 && at + m < n && n > 100) { memmove(t + at, t + at + m, n - at - m); n -= m; } else if (kind == 2 && n + m < room && at + m < n) { memmove(t + at + m, t + at, n - at); n += m; } else t[at] = (char)RND(256); }
        it[2 * (k % LOT) + 1] = (VfsItem){VFS_FILE, path[2 * (k % LOT) + 1], (const uint8_t *)t, n, -1}; if (k % LOT != LOT - 1) continue;      /* one write to the disk for all of them */
        OK(vfs_many(v, it, 2 * LOT, NULL, ER)); for (int z = 0; z < LOT; z++) { const int rc = ask(v, "{\"do\":\"config\",\"folder\":\"/code/d%d\"}", z); CHECK(!rc || rc == VU_E_ARG || rc == VU_E_DATA || rc == VU_E_LIMIT, "%d %s", rc, er); }
    }
    shut(v); unlink(file); v = fresh(); if (!have("gcc")) { shut(v); return; }
    put(v, "/code/a.c", "#include <stdio.h>\n#include <stdlib.h>\nint main(int c, char **v) {\n    static const char *const p[] = {\"a.c\", \"a.c:\", \"a.c:3\", \":4:5: \", \"(3,5): \", \"error: \", \"error[E0308]: \", \"error TS23: \", \"warning: \", \"note\", \"  --> \", \"  File \\\"a.c\\\", line 7\", \"ValueError: x\", \" panicked at \", \"./\", \"../\", \"/\", \"//\", \"x/../\", \"./..\", \".\", \"..\", \":\", \"(\", \"\\\"\", \" \", \"\\\\\", \"\\n\", \"\\n\", \"\\n\", \"\\r\\n\", \"\\t\", \"\\33[31m\", \"\\33[\", \"\\377\", \"99999999999999999999999\", \"file:///\", \"test result: ok. 3 passed; 1 failed\", \"--- PASS: \", \"Ran 5 tests\", \"FAILED (\", \"failures=\", \"errors=9\", \"= 3 passed\", \"# pass 4\", \"vet: \", \"undefined reference to \", \"0\"};\n"
        "    srand((unsigned)atoi(v[c - 1])); for (int k = 0; k < 60000; k++) { fputs(p[(unsigned)rand() % (sizeof p / sizeof *p)], stdout); if (!(rand() % 40)) putchar(rand() % 256); if (!(rand() % 9000)) for (int i = 0; i < 5000; i++) putchar('a'); }\n    return 0;\n}\n"); trust(v, "");
    for (int k = 0; k < 12; k++) { DO(v, "{\"do\":\"run\",\"folder\":\"/code\",\"file\":\"a.c\",\"args\":[\"%d\"]}", k + 1); HAS("\"messages\":[{"); WJDoc d; wj_init(&d); CHECK(wj_parse(&d, got.p, got.n) >= 0, "the answer is no JSON"); wj_free(&d); }
    shut(v);
}

static void disk(const char *name, const char *text) { char p[500]; snprintf(p, sizeof p, "%s/%s", dir, name); FILE *f = fopen(p, "wb"); CHECK(f != NULL, "%s", p); if (f) { fputs(text, f); fclose(f); } }
static int there(const char *name) { char p[500]; snprintf(p, sizeof p, "%s/%s", dir, name); return access(p, F_OK) == 0; }
static int glue(const char *f, ...) { char t[4000]; va_list a; va_start(a, f); vsnprintf(t, sizeof t, f, a); va_end(a); free(got.p); memset(&got, 0, sizeof got); *er = 0; const int rc = vcol_code_glue(t, strlen(t), &got, ER); wjb_put(&got, "", 1); return rc; }
static void glued(void) {                                             /* the call for Vcol's own glue: folders of the disk, one compiler */
    static const char *const sub[] = {"src", "lib", "out", "lib/in"}; for (int k = 0; k < 4; k++) { char p[500]; snprintf(p, sizeof p, "%s/%s", dir, sub[k]); mkdir(p, 0700); }
    disk("lib/shop.hpp", "#pragma once\n#include <string>\ninline double price(double a, double r) { return a * (1 + r); }\n"); disk("src/glue.cpp", "#include \"shop.hpp\"\n#include <cstdio>\nint main() { std::printf(\"%g\\n\", price(100, 0.2)); }\n"); disk("src/bad.cpp", "int main() { return x; }\n"); disk("secret.h", "#define SECRET 1\n");
#define G(tool, words, more) glue("{\"tool\":\"" tool "\",\"words\":[" words "],\"source\":\"%s/src\",\"library\":\"%s/lib\",\"out\":\"%s/" more, dir, dir, dir)
    CHECK(G("g++", "\"glue.cpp\"", "out\"}") == VU_E_UNSUPPORTED && strstr(er, "vcol dev on g++"), "%s", er);
    if (have("g++") && have("gcc")) {
        char w[2000]; snprintf(w, sizeof w, "{\"tool\":\"g++\",\"words\":[\"glue.cpp\",\"-I%s/lib\",\"-o\",\"%s/out/glue\"],\"source\":\"%s/src\",\"library\":\"%s/lib\",\"out\":\"%s/out\"}", dir, dir, dir, dir, dir);
        CHECK(!glue("%s", w), "%s", er); HAS("\"ok\":true"); HAS("\"locks\":[\"files\",\"network\"]"); CHECK(there("out/glue"), "no program"); char c[600]; snprintf(c, sizeof c, "%s/out/glue", dir); FILE *f = popen(c, "r"); char l[40] = ""; if (f) { if (!fgets(l, sizeof l, f)) *l = 0; pclose(f); } CHECK(!strcmp(l, "120\n"), "it says %s", l);
        CHECK(!G("g++", "\"bad.cpp\"", "out\"}"), "%s", er); HAS("\"ok\":false"); HAS("bad.cpp:1");
        CHECK(!G("g++", "\"-c\",\"glue.cpp\",\"-I../lib\",\"-o\",\"../lib/in/no.o\"", "out\"}"), "%s", er); HAS("\"ok\":false"); CHECK(!there("lib/in/no.o"), "it wrote into the library");
        CHECK(!G("g++", "\"-c\",\"glue.cpp\",\"-I../lib\",\"-o\",\"no.o\"", "out\"}"), "%s", er); HAS("\"ok\":false"); CHECK(!there("src/no.o"), "it wrote into the source");
        CHECK(!G("g++", "\"-c\",\"glue.cpp\",\"-I../lib\",\"-include\",\"../secret.h\",\"-o\",\"../out/a.o\"", "out\"}"), "%s", er); HAS("\"ok\":false"); CHECK(!there("out/a.o"), "it read what is nobody's business");
        CHECK(!G("g++", "\"-c\",\"glue.cpp; touch ../out/shell\",\"-o\",\"../out/b.o\"", "out\"}"), "%s", er); HAS("\"ok\":false"); CHECK(!there("out/shell"), "a shell");
        CHECK(G("g++", "\"glue.cpp\"", "src\"}") == VU_E_ARG, "out is the source: %s", er); CHECK(G("g++", "\"glue.cpp\"", "lib/in\"}") == VU_E_ARG, "out in the library: %s", er); CHECK(G("g++", "\"glue.cpp\"", "nowhere\"}") == VU_E_ARG, "no out: %s", er); CHECK(G("g++", "", "out\"}") == VU_E_ARG, "no words: %s", er);
        CHECK(G("python", "\"a.py\"", "out\"}") == VU_E_ARG, "Python is no compiler: %s", er); CHECK(G("g++", "\"glue.cpp\"", "out\",\"net\":true}") == VU_E_ARG, "an unknown word: %s", er);
        if (have("rust")) { disk("src/g.rs", "pub extern \"C\" fn twice(a: f64) -> f64 { a * 2.0 }\nfn main() { println!(\"{}\", twice(21.0)); }\n"); CHECK(!G("rust", "\"g.rs\",\"-o\",\"../out/rs\"", "out\"}"), "%s", er); HAS("\"ok\":true"); CHECK(there("out/rs"), "no program of Rust"); }
    }
    /* a compiler that is another file than at the yes: it does not start, the list says why, and a new yes helps */
    char p[500]; snprintf(p, sizeof p, "%s/mine", dir); mkdir(p, 0700); disk("mine/curl", "#!/bin/sh\necho curl 9.9.9\n"); snprintf(p, sizeof p, "%s/mine/curl", dir); chmod(p, 0755); DO(NULL, "{\"do\":\"on\",\"name\":\"curl\",\"path\":\"%s\"}", p); HAS("9.9.9");
    disk("mine/curl", "#!/bin/sh\necho curl 9.9.10 and more\n"); DO(NULL, "{\"do\":\"tools\"}"); HAS("\"name\":\"curl\",\"on\":false"); HAS("\"name\":\"xz\""); HAS("sync"); HASNT("9.9.10"); DO(NULL, "{\"do\":\"on\",\"name\":\"curl\",\"path\":\"%s\"}", p); HAS("9.9.10");
}

static void above(void) {                                             /* files of the user in the folders above the copy, as in a home: nobody may read them, and nobody may stumble over them */
    { char p[500]; snprintf(p, sizeof p, "%s/.cargo", dir); mkdir(p, 0700); } disk(".cargo/config.toml", "[build]\nrustflags = [\"--no-such-flag\"]\n"); disk("Cargo.toml", "[workspace]\nmembers = [\"nothing\"]\n"); disk("go.work", "go 1.20\nuse ./nothing\n"); disk("go.mod", "module above\ngo 1.20\n"); disk("package.json", "{\"type\":\"module\"}\n");
    if (have("rust") && have("gcc")) { Vfs *v = fresh(); put(v, "/code/Cargo.toml", "[package]\nname = \"a\"\nversion = \"0.1.0\"\nedition = \"2021\"\n"); OK(vfs_folder(v, "/code/src", -1, 0, ER)); put(v, "/code/src/main.rs", "fn main() { println!(\"rust runs\"); }\n"); trust(v, ""); DO(v, "{\"do\":\"run\",\"folder\":\"/code\"}"); HAS("rust runs"); shut(v); unlink(file); }
    if (have("go")) {
        Vfs *v = fresh(); put(v, "/code/go.mod", "module a\ngo 1.20\n"); put(v, "/code/main.go", "package main\n\nfunc main() { println(\"go runs\") }\n"); trust(v, ""); DO(v, "{\"do\":\"run\",\"folder\":\"/code\"}"); HAS("go runs");
        OK(vfs_folder(v, "/code/b", -1, 0, ER)); put(v, "/code/b/go.mod", "module b\ngo 1.20\n"); put(v, "/code/b/b.go", "package b\n\nfunc Say() { println(\"b says\") }\n"); put(v, "/code/go.work", "go 1.20\nuse (\n\t.\n\t./b\n)\n"); put(v, "/code/main.go", "package main\n\nimport \"b\"\n\nfunc main() { b.Say() }\n");      /* its own one counts */
        trust(v, ""); DO(v, "{\"do\":\"run\",\"folder\":\"/code\"}"); HAS("b says"); shut(v); unlink(file);
    }
    if (have("node")) { Vfs *v = fresh(); put(v, "/code/a.js", "console.log(typeof require, 'node runs');\n"); trust(v, ""); DO(v, "{\"do\":\"run\",\"folder\":\"/code\",\"file\":\"a.js\"}"); HAS("function node runs"); shut(v); }
}

int main(int c, char **v) {
    if (c < 4 || *v[2] != '/' || *v[3] != '/') { fprintf(stderr, "dev PART DIR VCOL: whole paths, or the choices of the user would be used\n"); return 2; }
    char t[400]; snprintf(dir, sizeof dir, "%s", v[2]); snprintf(file, sizeof file, "%s/code.vcol", dir); static const char *const var[] = {"VCOL_CACHE_DIR", "VCOL_CONFIG_DIR", "VCOL_STATE_DIR"}; for (int k = 0; k < 3; k++) { snprintf(t, sizeof t, "%s/%s", dir, var[k]); mkdir(t, 0700); setenv(var[k], t, 1); }
    vcol_box_program(v[3]); CHECK(!ask(NULL, "{\"do\":\"tools\"}"), "%s", er); HASNT("\"on\":true");
    switch (*v[1]) { case 'c': in_c(); break; case 'f': file_(); break; case 't': trusting(); break; case 'l': locks(); break; case 'k': keeping(); break; case 'i': install(); break; case 's': others(); break; case 'b': broken(); break; case 'r': rust(); break; case 'g': go_(); break; case 'p': python(); break; case 'n': node(); break; case 'x': damaged(); break; case 'u': glued(); break; case 'h': above(); break; case 'w': network(); break; default: return 2; }
    printf("dev %s: %d checks, %d wrong\n", v[1], good_, bad_); return bad_ != 0;
}
