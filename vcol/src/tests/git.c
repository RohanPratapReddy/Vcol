/* Code in a file system with the git of this computer (backend/utils/versioning/external/git). Without a git of 2.40 or newer it does nothing.
 *   git PART DIR     b basics, w several people at once, c conflicts, k broken off while a folder is laid out, i .gitignore, p damaged and foreign packs, t proposals and rights
 * DIR is empty; the program sets the folders for choices and copies to places in it, so that nothing of the user is touched */
#include "../backend/vcol.h"
#include "../backend/utils/utils.h"
#include "../backend/fs/fs.h"
#include "../backend/utils/versioning/external/external.h"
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
#define BY "\"by\":{\"name\":\"Anna\",\"mail\":\"anna@example.org\"}"
#define BEN "\"by\":{\"name\":\"Ben\",\"mail\":\"ben@example.org\"}"
static WJBuf got;
static int ask(Vfs *v, const char *f, ...) {
    static char q[70000]; va_list a; va_start(a, f); vsnprintf(q, sizeof q, f, a); va_end(a); *er = 0; got.n = 0; const int rc = vcol_git(v, q, strlen(q), &got, ER);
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

static void basics(void) {
    Vfs *v = fresh(); char id[60], first[60], second[60]; put(v, "/code/a.c", "int a;\nint b;\n"); OK(vfs_folder(v, "/code/lib", -1, 0, ER)); put(v, "/code/lib/x y.txt", "one\ntwo\n"); put(v, "/code/empty", ""); OK(vfs_perm(v, "/code/a.c", VFS_LINUX, 0755, ER)); OK(vfs_link(v, "/code/link", (const uint8_t *)"a.c", 3, ER));
    NO(VU_E_NOTFOUND, v, "{\"do\":\"info\",\"folder\":\"/code\"}"); DO(v, "{\"do\":\"make\",\"folder\":\"/code\"," BY "}"); word("commit", first, sizeof first);
    NO(VU_E_EXISTS, v, "{\"do\":\"make\",\"folder\":\"/code\"," BY "}"); NO(VU_E_ARG, v, "{\"do\":\"make\",\"folder\":\"/code\",\"nonsense\":1," BY "}"); NO(VU_E_ARG, v, "{\"do\":\"save\",\"folder\":\"/code\",\"text\":\"x\"}");
    DO(v, "{\"do\":\"info\",\"folder\":\"/code\"}"); HAS("\"main\":\"main\""); HAS("\"packs\":1");
    DO(v, "{\"do\":\"files\",\"folder\":\"/code\"}"); HAS("\"name\":\"a.c\",\"kind\":\"run\",\"size\":14"); HAS("\"kind\":\"link\""); HAS("\"name\":\"lib\",\"kind\":\"folder\",\"size\":null"); HASNT("vgit");
    DO(v, "{\"do\":\"files\",\"folder\":\"/code\",\"path\":\"lib\"}"); HAS("x y.txt"); NO(VU_E_NOTFOUND, v, "{\"do\":\"files\",\"folder\":\"/code\",\"path\":\"nothing\"}");
    DO(v, "{\"do\":\"read\",\"folder\":\"/code\",\"path\":\"lib/x y.txt\"}"); HAS("\"text\":\"one\\ntwo\\n\""); word("id", id, sizeof id); DO(v, "{\"do\":\"blob\",\"folder\":\"/code\",\"id\":\"%s\"}", id); HAS("one"); NO(VU_E_NOTFOUND, v, "{\"do\":\"read\",\"folder\":\"/code\",\"path\":\"no\"}"); NO(VU_E_ARG, v, "{\"do\":\"read\",\"folder\":\"/code\",\"path\":\"../a\"}");
    DO(v, "{\"do\":\"save\",\"folder\":\"/code\",\"text\":\"nothing\"," BY "}"); HAS("\"nothing\":true");
    put(v, "/code/a.c", "int a;\nlong b;\nint c;\n"); OK(vfs_move(v, "/code/lib/x y.txt", "/code/lib/z.txt", 0, ER)); OK(vfs_remove(v, "/code/empty", ER)); OK(vfs_put(v, "/code/\303\244.bin", (const uint8_t *)"\0\1\2", 3, ER));
    DO(v, "{\"do\":\"changed\",\"folder\":\"/code\"}"); HAS("\"path\":\"a.c\",\"what\":\"changed\",\"add\":2,\"del\":1"); HAS("\"from\":\"lib/x y.txt\",\"what\":\"moved\""); HAS("\"path\":\"empty\",\"what\":\"gone\""); HAS("\"add\":null");
    DO(v, "{\"do\":\"save\",\"folder\":\"/code\",\"text\":\"Second\\n\\nwith a \\\"text\\\"\"," BEN "}"); word("commit", second, sizeof second); DO(v, "{\"do\":\"changed\",\"folder\":\"/code\"}"); HAS("\"files\":[]");
    DO(v, "{\"do\":\"log\",\"folder\":\"/code\"}"); HAS("\"title\":\"Second\",\"text\":\"Second\\n\\nwith a \\\"text\\\"\""); HAS("\"name\":\"Ben\""); HAS("\"name\":\"Anna\""); DO(v, "{\"do\":\"log\",\"folder\":\"/code\",\"author\":\"anna\"}"); HASNT("Second"); DO(v, "{\"do\":\"log\",\"folder\":\"/code\",\"path\":\"lib/z.txt\"}"); HAS("Second"); HASNT("first state"); DO(v, "{\"do\":\"log\",\"folder\":\"/code\",\"find\":\"SECOND\"}"); HAS("Second"); DO(v, "{\"do\":\"log\",\"folder\":\"/code\",\"skip\":1,\"most\":1}"); HASNT("Second"); HAS("first state");
    DO(v, "{\"do\":\"show\",\"folder\":\"/code\",\"commit\":\"%.9s\"}", second); HAS(second); HAS("\"what\":\"moved\""); DO(v, "{\"do\":\"show\",\"folder\":\"/code\",\"commit\":\"%s\"}", first); HAS("\"what\":\"new\"");
    DO(v, "{\"do\":\"diff\",\"folder\":\"/code\",\"to\":\"main\"}"); HAS("-int b;\\n+long b;"); HAS("\"more\":false"); DO(v, "{\"do\":\"diff\",\"folder\":\"/code\",\"from\":\"%s\",\"to\":\"main\",\"path\":\"a.c\",\"most\":50}", first); HAS("\"more\":true"); HASNT("z.txt");
    DO(v, "{\"do\":\"blame\",\"folder\":\"/code\",\"path\":\"a.c\"}"); HAS("\"lines\":[0,1,1]"); HAS("\"title\":\"Second\""); DO(v, "{\"do\":\"find\",\"folder\":\"/code\",\"text\":\"LONG\"}"); HAS("\"path\":\"a.c\",\"line\":2,\"text\":\"long b;\""); DO(v, "{\"do\":\"find\",\"folder\":\"/code\",\"text\":\"LONG\",\"case\":true}"); HAS("\"lines\":[]");
    /* changes without a work folder; the folder itself follows */
    DO(v, "{\"do\":\"write\",\"folder\":\"/code\",\"seen\":\"%s\",\"text\":\"Third\",\"changes\":[{\"path\":\"new/n.txt\",\"text\":\"n\\n\"},{\"path\":\"a.c\",\"run\":false},{\"path\":\"lib/z.txt\",\"to\":\"z.txt\"},{\"path\":\"link\",\"drop\":true},{\"path\":\"b64\",\"base64\":\"AAEC\"}]," BY "}", second);
    TEXT(v, "/code/new/n.txt", "n\n"); TEXT(v, "/code/z.txt", "one\ntwo\n"); TEXT(v, "/code/lib/z.txt", "(not there)"); VfsEntry e; OK(vfs_stat(v, "/code/a.c", &e, ER)); CHECK((e.perm & 0111) == 0, "still to be run"); CHECK(vfs_stat(v, "/code/lib", &e, ER) == VU_E_NOTFOUND, "an empty folder stayed"); DO(v, "{\"do\":\"changed\",\"folder\":\"/code\"}"); HAS("\"files\":[]");
    NO(VU_E_ARG, v, "{\"do\":\"write\",\"folder\":\"/code\",\"text\":\"x\",\"changes\":[{\"path\":\".vgit/state/9999999999.json\",\"text\":\"x\"}]," BY "}"); NO(VU_E_ARG, v, "{\"do\":\"write\",\"folder\":\"/code\",\"text\":\"x\",\"changes\":[{\"path\":\"a/.GIT/config\",\"text\":\"x\"}]," BY "}"); NO(VU_E_ARG, v, "{\"do\":\"write\",\"folder\":\"/code\",\"text\":\"x\",\"changes\":[]," BY "}");
    /* branches, tags, a second work folder */
    DO(v, "{\"do\":\"branch\",\"folder\":\"/code\",\"name\":\"try\"}"); DO(v, "{\"do\":\"tag\",\"folder\":\"/code\",\"name\":\"v1\",\"at\":\"%s\"}", first); NO(VU_E_EXISTS, v, "{\"do\":\"branch\",\"folder\":\"/code\",\"name\":\"try/this\"}"); NO(VU_E_ARG, v, "{\"do\":\"branch\",\"folder\":\"/code\",\"name\":\"-x\"}");
    DO(v, "{\"do\":\"desk\",\"folder\":\"/code\",\"path\":\"/ben\",\"branch\":\"try\"}"); TEXT(v, "/ben/z.txt", "one\ntwo\n"); put(v, "/ben/z.txt", "one\nTWO\n"); DO(v, "{\"do\":\"save\",\"folder\":\"/code\",\"desk\":\"/ben\",\"text\":\"On try\"," BEN "}"); TEXT(v, "/code/z.txt", "one\ntwo\n");
    DO(v, "{\"do\":\"info\",\"folder\":\"/code\"}"); HAS("\"name\":\"try\""); HAS("\"ahead\":1,\"behind\":0"); NO(VU_E_BUSY, v, "{\"do\":\"branch\",\"folder\":\"/code\",\"name\":\"try\",\"drop\":true}");
    DO(v, "{\"do\":\"merge\",\"folder\":\"/code\",\"from\":\"try\"," BY "}"); TEXT(v, "/code/z.txt", "one\nTWO\n"); word("commit", id, sizeof id); DO(v, "{\"do\":\"merge\",\"folder\":\"/code\",\"from\":\"try\"," BY "}"); HAS("\"nothing\":true"); DO(v, "{\"do\":\"log\",\"folder\":\"/code\",\"most\":1}"); HAS("try taken into main");
    DO(v, "{\"do\":\"back\",\"folder\":\"/code\",\"commit\":\"try\"," BY "}"); TEXT(v, "/code/z.txt", "one\ntwo\n"); NO(VU_E_UNSUPPORTED, v, "{\"do\":\"back\",\"folder\":\"/code\",\"commit\":\"v1\"," BY "}");
    DO(v, "{\"do\":\"desk\",\"folder\":\"/code\",\"path\":\"/ben\",\"drop\":true}"); TEXT(v, "/ben/z.txt", "one\nTWO\n"); DO(v, "{\"do\":\"branch\",\"folder\":\"/code\",\"name\":\"try\",\"to\":\"tried\"}"); DO(v, "{\"do\":\"branch\",\"folder\":\"/code\",\"name\":\"lone\"}"); DO(v, "{\"do\":\"write\",\"folder\":\"/code\",\"branch\":\"lone\",\"text\":\"alone\",\"changes\":[{\"path\":\"q\",\"text\":\"q\"}]," BY "}"); TEXT(v, "/code/q", "(not there)"); NO(VU_E_BUSY, v, "{\"do\":\"branch\",\"folder\":\"/code\",\"name\":\"lone\",\"drop\":true}"); DO(v, "{\"do\":\"branch\",\"folder\":\"/code\",\"name\":\"lone\",\"drop\":true,\"anyway\":true}");
    /* out, looked at by Git itself, and in again */
    DO(v, "{\"do\":\"give\",\"folder\":\"/code\",\"to\":\"%s/out.bundle\"}", dir); NO(VU_E_EXISTS, v, "{\"do\":\"give\",\"folder\":\"/code\",\"to\":\"%s/out.bundle\"}", dir);
    CHECK(!shell("cd '%s' && git clone -q out.bundle c 2>&1 && cd c && git fsck --full --strict 2>&1 && test \"$(cat z.txt)\" = \"$(printf 'one\\ntwo')\" && test \"$(git branch --show-current)\" = main && git rev-parse -q --verify v1 >/dev/null && git rev-parse -q --verify origin/tried >/dev/null", dir), "Git does not like what 'give' has made");
    DO(v, "{\"do\":\"take\",\"folder\":\"/two\",\"from\":\"%s/out.bundle\"," BY "}", dir); HAS("\"main\":\"main\",\"branches\":2,\"tags\":1"); TEXT(v, "/two/z.txt", "one\ntwo\n"); DO(v, "{\"do\":\"changed\",\"folder\":\"/two\"}"); HAS("\"files\":[]"); NO(VU_E_EXISTS, v, "{\"do\":\"take\",\"folder\":\"/ben\",\"from\":\"%s/out.bundle\"," BY "}", dir);
    /* one pack out of all, and everything still there, also for a computer that has never seen it */
    DO(v, "{\"do\":\"clean\",\"folder\":\"/code\"}"); HAS("\"packs\":1"); DO(v, "{\"do\":\"clean\",\"folder\":\"/code\",\"keep\":false}"); DO(v, "{\"do\":\"log\",\"folder\":\"/code\",\"at\":\"tried\"}"); HAS("On try"); DO(v, "{\"do\":\"read\",\"folder\":\"/code\",\"at\":\"v1\",\"path\":\"lib/x y.txt\"}"); HAS("one"); DO(v, "{\"do\":\"info\",\"folder\":\"/code\"}"); HAS("\"packs\":1");
    /* a long name, a long path, and a text that Git would take for an option */
    char big[201], deep[701]; memset(big, 'n', 200); big[200] = 0; for (int k = 0; k < 700; k++) deep[k] = k % 100 == 99 ? '/' : 'd'; deep[699] = 'd'; deep[700] = 0;
    DO(v, "{\"do\":\"write\",\"folder\":\"/code\",\"text\":\"--all\",\"changes\":[{\"path\":\"%s\",\"text\":\"deep\"}],\"by\":{\"name\":\"%s\",\"mail\":\"%s\"}}", deep, big, big); DO(v, "{\"do\":\"log\",\"folder\":\"/code\",\"most\":1}"); HAS(big); DO(v, "{\"do\":\"find\",\"folder\":\"/code\",\"text\":\"--all\"}"); HAS("\"lines\":[]"); DO(v, "{\"do\":\"read\",\"folder\":\"/code\",\"path\":\"%s\"}", deep); HAS("deep");
    VfsReport r; OK(vfs_check(v, 1, &r, ER)); shut(v);
}

static void conflicts(void) {
    Vfs *v = fresh(); char base[60], onto[60]; put(v, "/code/f", "1\n2\n3\n"); put(v, "/code/g", "g\n"); put(v, "/code/h", "h\n"); DO(v, "{\"do\":\"make\",\"folder\":\"/code\"," BY "}"); word("commit", base, sizeof base);
    DO(v, "{\"do\":\"write\",\"folder\":\"/code\",\"text\":\"A\",\"changes\":[{\"path\":\"f\",\"text\":\"1\\nA\\n3\\n\"},{\"path\":\"g\",\"text\":\"ga\\n\"},{\"path\":\"h\",\"drop\":true}]," BY "}"); word("commit", onto, sizeof onto);
    const char *mine = "{\"path\":\"f\",\"text\":\"1\\nB\\n3\\n\"},{\"path\":\"g\",\"text\":\"gb\\n\"},{\"path\":\"h\",\"text\":\"hb\\n\"}";
    DO(v, "{\"do\":\"write\",\"folder\":\"/code\",\"seen\":\"%s\",\"text\":\"B\",\"changes\":[%s]," BEN "}", base, mine); HAS("{\"conflicts\":["); HAS("<<<<<<< main\\nA\\n=======\\nB\\n>>>>>>> yours"); HAS("\"path\":\"h\""); HAS("\"ours\":null"); HAS(onto); DO(v, "{\"do\":\"log\",\"folder\":\"/code\",\"most\":1}"); HAS("\"title\":\"A\"");
    /* one answer is missing: the rest is asked for once more */
    DO(v, "{\"do\":\"write\",\"folder\":\"/code\",\"seen\":\"%s\",\"text\":\"B\",\"changes\":[%s],\"solved\":[{\"path\":\"f\",\"text\":\"1\\nAB\\n3\\n\"}]," BEN "}", base, mine); HAS("conflicts"); HASNT("\"path\":\"f\"");
    NO(VU_E_ARG, v, "{\"do\":\"write\",\"folder\":\"/code\",\"seen\":\"%s\",\"text\":\"B\",\"changes\":[%s],\"solved\":[{\"path\":\"f\",\"take\":\"mine\"}]," BEN "}", base, mine);
    DO(v, "{\"do\":\"write\",\"folder\":\"/code\",\"seen\":\"%s\",\"text\":\"B\",\"changes\":[%s],\"solved\":[{\"path\":\"f\",\"text\":\"1\\nAB\\n3\\n\"},{\"path\":\"g\",\"take\":\"theirs\"},{\"path\":\"h\",\"drop\":true}]," BEN "}", base, mine); HAS("commit"); TEXT(v, "/code/f", "1\nAB\n3\n"); TEXT(v, "/code/g", "gb\n"); TEXT(v, "/code/h", "(not there)");
    DO(v, "{\"do\":\"changed\",\"folder\":\"/code\"}"); HAS("\"files\":[]");
    /* the same from a work folder that is behind: what lies in it stays as it is until it is answered */
    DO(v, "{\"do\":\"desk\",\"folder\":\"/code\",\"path\":\"/ben\"}"); put(v, "/ben/f", "ben\n"); DO(v, "{\"do\":\"write\",\"folder\":\"/code\",\"text\":\"C\",\"changes\":[{\"path\":\"f\",\"text\":\"anna\\n\"},{\"path\":\"other\",\"text\":\"o\\n\"}]," BY "}"); TEXT(v, "/ben/f", "ben\n"); TEXT(v, "/ben/other", "(not there)"); TEXT(v, "/code/f", "anna\n");
    NO(VU_E_CONFLICT, v, "{\"do\":\"fresh\",\"folder\":\"/code\",\"desk\":\"/ben\"}"); DO(v, "{\"do\":\"save\",\"folder\":\"/code\",\"desk\":\"/ben\",\"text\":\"ben\"," BEN "}"); HAS("conflicts"); TEXT(v, "/ben/f", "ben\n");
    DO(v, "{\"do\":\"save\",\"folder\":\"/code\",\"desk\":\"/ben\",\"text\":\"ben\",\"solved\":[{\"path\":\"f\",\"text\":\"both\\n\"}]," BEN "}"); TEXT(v, "/ben/f", "both\n"); TEXT(v, "/ben/other", "o\n"); TEXT(v, "/code/f", "both\n");
    /* two that do not touch each other */
    put(v, "/ben/g", "from ben\n"); put(v, "/code/other", "from anna\n"); DO(v, "{\"do\":\"save\",\"folder\":\"/code\",\"text\":\"anna\"," BY "}"); DO(v, "{\"do\":\"save\",\"folder\":\"/code\",\"desk\":\"/ben\",\"text\":\"ben\"," BEN "}"); TEXT(v, "/ben/other", "from anna\n"); TEXT(v, "/code/g", "from ben\n"); shut(v);
}

enum { PEOPLE = 4, TIMES = 6 };
static void together(void) {
    Vfs *v = fresh(); pid_t p[PEOPLE]; put(v, "/code/a", "a\n"); DO(v, "{\"do\":\"make\",\"folder\":\"/code\"," BY "}"); shut(v); fflush(stdout);
    for (int k = 0; k < PEOPLE; k++) if (!(p[k] = fork())) {
        Vfs *w = open_as(0); bad_ = 0; char mine[40], at[60]; snprintf(mine, sizeof mine, "/desk%d", k);
        if (k & 1) { int rc, turn = 0; while ((rc = ask(w, "{\"do\":\"desk\",\"folder\":\"/code\",\"path\":\"%s\"}", mine)) == VU_E_BUSY && ++turn < 20) {} CHECK(!rc, "person %d: %d %s", k, rc, er); snprintf(at, sizeof at, "%s/p%d", mine, k); OK(vfs_folder(w, at, -1, 0, ER)); }
        for (int i = 0; i < TIMES && k & 1; i++) { char t[20]; snprintf(at, sizeof at, "%s/p%d/f%d", mine, k, i); snprintf(t, sizeof t, "%d", i); put(w, at, t); int rc, turn = 0; while ((rc = ask(w, "{\"do\":\"save\",\"folder\":\"/code\",\"desk\":\"%s\",\"text\":\"%d %d\"," BY "}", mine, k, i)) == VU_E_BUSY && ++turn < 20) {} CHECK(!rc, "person %d: %d %s", k, rc, er); HAS("\"commit\""); }
        for (int i = 0; i < TIMES && !(k & 1); i++) { int rc, turn = 0; while ((rc = ask(w, "{\"do\":\"write\",\"folder\":\"/code\",\"text\":\"%d %d\",\"changes\":[{\"path\":\"p%d/f%d\",\"text\":\"%d\"}]," BY "}", k, i, k, i, i)) == VU_E_BUSY && ++turn < 20) {} CHECK(!rc, "person %d: %d %s", k, rc, er); }
        shut(w); fflush(stdout); _exit(bad_ > 200 ? 200 : bad_);
    }
    for (int i = 0; i < 12; i++) {                                    /* and one whose computer goes off all the time: nobody else may notice */
        const pid_t x = fork(); if (!x) { Vfs *w = open_as(0); for (int n = 0;; n++) if (i % 3 == 2) (void)ask(w, "{\"do\":\"clean\",\"folder\":\"/code\"}"); else (void)ask(w, "{\"do\":\"write\",\"folder\":\"/code\",\"text\":\"killed\",\"changes\":[{\"path\":\"k%d/%d\",\"text\":\"%d\"}]," BY "}", i, n, n); }
        usleep(60000 + (useconds_t)i * 23000); kill(x, SIGKILL); int st; waitpid(x, &st, 0);
    }
    for (int k = 0; k < PEOPLE; k++) { int st = 0; waitpid(p[k], &st, 0); CHECK(WIFEXITED(st) && !WEXITSTATUS(st), "person %d ended with %d", k, st); }
    v = open_as(0); for (int k = 0; k < PEOPLE; k++) { DO(v, "{\"do\":\"files\",\"folder\":\"/code\",\"path\":\"p%d\"}", k); for (int i = 0; i < TIMES; i++) { char n[30]; snprintf(n, sizeof n, "\"name\":\"f%d\"", i); HAS(n); } }
    DO(v, "{\"do\":\"log\",\"folder\":\"/code\",\"most\":1000}"); for (int k = 0; k < PEOPLE; k++) for (int i = 0; i < TIMES; i++) { char n[30]; snprintf(n, sizeof n, "\"title\":\"%d %d\"", k, i); HAS(n); }
    DO(v, "{\"do\":\"fresh\",\"folder\":\"/code\"}"); DO(v, "{\"do\":\"changed\",\"folder\":\"/code\"}"); HAS("\"files\":[]"); TEXT(v, "/code/p1/f5", "5"); TEXT(v, "/code/p2/f5", "5"); VfsReport r; OK(vfs_check(v, 1, &r, ER)); DO(v, "{\"do\":\"give\",\"folder\":\"/code\",\"to\":\"%s/all.bundle\",\"keep\":false}", dir); CHECK(!shell("cd '%s' && git clone -q all.bundle c && git -C c fsck --full --strict", dir), "fsck"); DO(v, "{\"do\":\"info\",\"folder\":\"/code\"}"); shut(v);
}

enum { MANY = 400 };
static void broken(void) {
    Vfs *v = fresh(); char *q = (char *)malloc(200000); size_t n = 0; WJBuf o = {NULL, 0, 0}; put(v, "/code/a", "a\n"); OK(vfs_folder(v, "/code/gone", -1, 0, ER)); put(v, "/code/gone/x", "x");
    DO(v, "{\"do\":\"make\",\"folder\":\"/code\"," BY "}"); DO(v, "{\"do\":\"branch\",\"folder\":\"/code\",\"name\":\"far\"}");
    n = (size_t)snprintf(q, 200000, "{\"do\":\"write\",\"folder\":\"/code\",\"branch\":\"far\",\"text\":\"many\",\"changes\":[{\"path\":\"gone/x\",\"drop\":true},{\"path\":\"a\",\"text\":\"new a\\n\"}"); for (int k = 0; k < MANY; k++) n += (size_t)snprintf(q + n, 200000 - n, ",{\"path\":\"d%d/f%d\",\"text\":\"%0300d\"}", k % 20, k, k); snprintf(q + n, 200000 - n, "]," BY "}"); OK(vcol_git(v, q, strlen(q), &o, ER)); free(o.p); free(q); shut(v); fflush(stdout);
    struct timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0); v = open_as(0); DO(v, "{\"do\":\"desk\",\"folder\":\"/code\",\"path\":\"/whole\",\"branch\":\"far\"}"); shut(v); clock_gettime(CLOCK_MONOTONIC, &t1); fflush(stdout);
    const long whole = (long)(t1.tv_sec - t0.tv_sec) * 1000000 + (t1.tv_nsec - t0.tv_nsec) / 1000;      /* so long it takes when nobody ends it, in us: the ends lie all over that */
    int half = 0; for (int turn = 0; turn < 25; turn++) {             /* the desk goes to `far`, and is killed on the way */
        char path[40]; snprintf(path, sizeof path, "/desk%d", turn); const pid_t p = fork(); if (!p) { Vfs *w = open_as(0); (void)ask(w, "{\"do\":\"desk\",\"folder\":\"/code\",\"path\":\"%s\",\"branch\":\"far\"}", path); _exit(0); }
        usleep((useconds_t)(whole / 26 * (turn + 1))); kill(p, SIGKILL); int st; waitpid(p, &st, 0);
        v = open_as(0); DO(v, "{\"do\":\"info\",\"folder\":\"/code\"}"); char want[60]; snprintf(want, sizeof want, "\"path\":\"%s\"", path); if (!has(want)) { shut(v); continue; }
        char at[60]; VfsEntry e; snprintf(at, sizeof at, "%s/a", path); const int there = !vfs_stat(v, at, &e, ER); DO(v, "{\"do\":\"changed\",\"folder\":\"/code\",\"desk\":\"%s\"}", path); if (has("\"half\":true")) half++;
        if (turn % 2 && there) put(v, at, "edited meanwhile\n");      /* somebody works on in it, and does not know: this must stay */
        const int rc = ask(v, "{\"do\":\"fresh\",\"folder\":\"/code\",\"desk\":\"%s\"}", path); CHECK(!rc || (turn % 2 && there && rc == VU_E_CONFLICT), "%d %s", rc, er);
        DO(v, "{\"do\":\"changed\",\"folder\":\"/code\",\"desk\":\"%s\"}", path); if (turn % 2 && there) { TEXT(v, at, "edited meanwhile\n"); HAS("\"path\":\"a\",\"what\":\"changed\""); HASNT("gone"); } else HAS("\"files\":[]"); HAS("\"half\":false"); shut(v);
    }
    printf("  %d of 25 were half laid out\n", half); CHECK(half > 0, "never broken off in the middle: the times do not fit");
    /* from one state to another in a folder that is full */
    v = open_as(0); DO(v, "{\"do\":\"merge\",\"folder\":\"/code\",\"from\":\"far\"," BY "}"); TEXT(v, "/code/gone/x", "(not there)"); TEXT(v, "/code/a", "new a\n"); VfsReport r; OK(vfs_check(v, 1, &r, ER)); shut(v);
}

static void ignored(void) {
    Vfs *v = fresh(); OK(vfs_folder(v, "/code/build", -1, 0, ER)); OK(vfs_folder(v, "/code/sub", -1, 0, ER)); put(v, "/code/.gitignore", "*.o\nbuild/\n!keep.o\n"); put(v, "/code/a.o", "o"); put(v, "/code/keep.o", "k"); put(v, "/code/build/x", "x"); put(v, "/code/sub/.gitignore", "/local\n"); put(v, "/code/sub/local", "l"); put(v, "/code/local", "l"); put(v, "/code/sub/b.o", "o");
    OK(vfs_folder(v, "/code/.git", -1, 0, ER)); put(v, "/code/.git/config", "[core]\n\thooksPath = /tmp\n");
    DO(v, "{\"do\":\"make\",\"folder\":\"/code\"," BY "}"); DO(v, "{\"do\":\"show\",\"folder\":\"/code\",\"commit\":\"main\"}"); HAS("keep.o"); HAS("\"path\":\"local\""); HAS("sub/.gitignore"); HASNT("a.o"); HASNT("build/x"); HASNT("sub/local"); HASNT("b.o"); HASNT("config");
    /* a file that is kept already stays kept, also when a rule names it later */
    put(v, "/code/log.txt", "1"); DO(v, "{\"do\":\"save\",\"folder\":\"/code\",\"text\":\"log\"," BY "}"); put(v, "/code/.gitignore", "*.o\nbuild/\n*.txt\n"); put(v, "/code/log.txt", "2"); put(v, "/code/new.txt", "n"); DO(v, "{\"do\":\"changed\",\"folder\":\"/code\"}"); HAS("\"path\":\"log.txt\",\"what\":\"changed\""); HASNT("new.txt"); DO(v, "{\"do\":\"save\",\"folder\":\"/code\",\"text\":\"rules\"," BY "}");
    /* an ignored file of somebody is not written over when a commit brings one of that name */
    DO(v, "{\"do\":\"write\",\"folder\":\"/code\",\"text\":\"x\",\"changes\":[{\"path\":\"new.txt\",\"text\":\"theirs\"},{\"path\":\"a.o\",\"text\":\"theirs\"},{\"path\":\"fine\",\"text\":\"f\"}]," BEN "}"); TEXT(v, "/code/new.txt", "n"); TEXT(v, "/code/a.o", "o"); TEXT(v, "/code/fine", "f"); DO(v, "{\"do\":\"changed\",\"folder\":\"/code\"}"); HAS("\"path\":\"new.txt\",\"what\":\"changed\""); HASNT("gone"); TEXT(v, "/code/build/x", "x"); shut(v);
}

static char pack_name[120]; static int first_pack(void *who, const VfsEntry *e) { (void)who; snprintf(pack_name, sizeof pack_name, "%.*s", (int)e->name_len, e->name); return 0; }
static void packs(void) {
    Vfs *v = fresh(); char a[200], b[200]; put(v, "/code/a", "a\n"); DO(v, "{\"do\":\"make\",\"folder\":\"/code\",\"keep\":false," BY "}"); OK(vfs_folder(v, "/c2", -1, 0, ER)); put(v, "/c2/secret", "of somebody else\n"); DO(v, "{\"do\":\"make\",\"folder\":\"/c2\",\"keep\":false," BY "}");
    OK(vfs_list(v, "/code/.vgit/packs", NULL, first_pack, NULL, ER)); snprintf(a, sizeof a, "/code/.vgit/packs/%s", pack_name); OK(vfs_list(v, "/c2/.vgit/packs", NULL, first_pack, NULL, ER)); snprintf(b, sizeof b, "/c2/.vgit/packs/%s", pack_name);
    static uint8_t x[100000], y[100000]; uint64_t n = 0, m = 0; OK(vfs_read(v, a, 0, x, sizeof x, &n, ER)); OK(vfs_read(v, b, 0, y, sizeof y, &m, ER)); CHECK(n > 40 && m > 40, "no packs");
    for (uint64_t k = 0; k < n; k += n / 12 + 1) { x[k] ^= 0x41; OK(vfs_put(v, a, x, n, ER)); const int rc = ask(v, "{\"do\":\"log\",\"folder\":\"/code\",\"keep\":false}"); CHECK(rc && *er, "a pack with a wrong byte at %llu was taken", (unsigned long long)k); x[k] ^= 0x41; }      /* one byte after the other */
    OK(vfs_put(v, a, x, n / 2, ER)); CHECK(ask(v, "{\"do\":\"log\",\"folder\":\"/code\",\"keep\":false}"), "a pack that is cut off was taken"); OK(vfs_put(v, a, NULL, 0, ER)); CHECK(ask(v, "{\"do\":\"log\",\"folder\":\"/code\",\"keep\":false}"), "an empty pack was taken");
    OK(vfs_put(v, a, y, m, ER)); NO(VU_E_CORRUPT, v, "{\"do\":\"log\",\"folder\":\"/code\",\"keep\":false}"); OK(vfs_remove(v, a, ER)); NO(VU_E_NOTFOUND, v, "{\"do\":\"log\",\"folder\":\"/code\",\"keep\":false}"); OK(vfs_put(v, a, x, n, ER)); DO(v, "{\"do\":\"log\",\"folder\":\"/code\",\"keep\":false}");
    /* a state that names what is not there, and nonsense in its place */
    char *s = text_of(v, "/code/.vgit/state/0000000001.json"), *p = strstr(s, "\"commit\":\""); CHECK(p != NULL, "%s", s); if (p) { memset(p + 10, 'e', 40); put(v, "/code/.vgit/state/0000000002.json", s); CHECK(ask(v, "{\"do\":\"log\",\"folder\":\"/code\"}"), "a commit that is not there"); }
    put(v, "/code/.vgit/state/0000000003.json", "{\"format\":1,\"id\":\"../../../etc\",\"main\":\"--upload-pack=x\"}"); NO(VU_E_CORRUPT, v, "{\"do\":\"info\",\"folder\":\"/code\"}"); put(v, "/code/.vgit/state/0000000004.json", "{\"format\":2}"); NO(VU_E_UNSUPPORTED, v, "{\"do\":\"info\",\"folder\":\"/code\"}");
    /* a repository with programs and settings in it: taken in, none of them runs */
    CHECK(!shell("cd '%s' && git init -q -b trunk evil && cd evil && git config user.name E && git config user.email e@example.org && mkdir -p .git/hooks && for h in post-checkout post-merge pre-commit reference-transaction post-index-change pre-receive update; do printf '#!/bin/sh\\ntouch \"%s/RAN\"\\n' > .git/hooks/$h; chmod +x .git/hooks/$h; done;"
        " echo hello > f; echo '* filter=bad diff=bad merge=bad' > .gitattributes; echo '[submodule]' > m; git -c core.hooksPath=/dev/null add . && git -c core.hooksPath=/dev/null commit -qm one; git config core.fsmonitor 'touch %s/RAN; false'; git config filter.bad.smudge 'touch %s/RAN; cat'; git config filter.bad.clean 'touch %s/RAN; cat'; git config diff.bad.textconv 'touch %s/RAN; cat'; git config uploadpack.packObjectsHook 'touch %s/RAN;'; git config core.pager 'touch %s/RAN; cat'; rm -f '%s/RAN'", dir, dir, dir, dir, dir, dir, dir, dir, dir), "no repository for the test");
    DO(v, "{\"do\":\"take\",\"folder\":\"/evil\",\"from\":\"%s/evil\"," BY "}", dir); HAS("\"main\":\"trunk\""); TEXT(v, "/evil/f", "hello\n"); put(v, "/evil/f", "hello 2\n"); DO(v, "{\"do\":\"save\",\"folder\":\"/evil\",\"text\":\"two\"," BY "}"); DO(v, "{\"do\":\"diff\",\"folder\":\"/evil\",\"to\":\"trunk\"}"); HAS("+hello 2"); DO(v, "{\"do\":\"blame\",\"folder\":\"/evil\",\"path\":\"f\"}"); CHECK(shell("test -e '%s/RAN'", dir), "something of the repository has run");
    /* a tree with .vgit in it: it must never get onto the history of the folder */
    CHECK(!shell("cd '%s/evil' && mkdir -p .vgit/state && echo '{}' > .vgit/state/9999999999.json && git -c core.fsmonitor=false -c core.hooksPath=/dev/null add -f .vgit && git -c core.fsmonitor=false -c core.hooksPath=/dev/null commit -qm vgit", dir), "no commit with .vgit"); const int rc = ask(v, "{\"do\":\"take\",\"folder\":\"/evil2\",\"from\":\"%s/evil\"," BY "}", dir); VfsEntry e; CHECK(rc == VU_E_UNSUPPORTED && vfs_stat(v, "/evil2/.vgit/state/9999999999.json", &e, ER) == VU_E_NOTFOUND, "%d %s", rc, er);
    put(v, "/c2/x", "x"); OK(vfs_folder(v, "/c2/.GIT", -1, 0, ER)); put(v, "/c2/.GIT/config", "x"); (void)ask(v, "{\"do\":\"save\",\"folder\":\"/c2\",\"text\":\"x\"," BY "}"); DO(v, "{\"do\":\"log\",\"folder\":\"/c2\",\"keep\":false}"); DO(v, "{\"do\":\"log\",\"folder\":\"/c2\",\"keep\":false}");      /* refused, or kept without it: but never something that another computer cannot read */
    NO(VU_E_NOTFOUND, v, "{\"do\":\"take\",\"folder\":\"/n\",\"from\":\"/not/there\"," BY "}"); NO(VU_E_ARG, v, "{\"do\":\"take\",\"folder\":\"/n\",\"from\":\"https://example.org/x.git\"," BY "}"); shut(v);
}

static void talks(void) {
    Vfs *v = fresh(); uint64_t anna = 0, ben = 0, eve = 0; const VfsPrincipal pa = {0, 0, 0, VFS_USER, 0, "anna"}, pb = {0, 0, 0, VFS_USER, 0, "ben"}, pe = {0, 0, 0, VFS_USER, 0, "eve"}; OK(vfs_principal_add(v, &pa, &anna, ER)); OK(vfs_principal_add(v, &pb, &ben, ER)); OK(vfs_principal_add(v, &pe, &eve, ER)); OK(vfs_owner(v, "/code", anna, 0, ER));
    VfsRule r; memset(&r, 0, sizeof r); r.principal = ben; r.from = VFS_EVER_FROM; r.to = VFS_EVER_TO; r.effect = VFS_GRANT; r.reach = VFS_BOTH; r.mask = VFS_READ | VFS_WRITE | VFS_APPEND | VFS_DELETE | VFS_EXECUTE | VFS_RENAME | VFS_READ_META | VFS_DISCOVER | VFS_WRITE_META; uint64_t rule; OK(vfs_rule_add(v, "/code", &r, &rule, ER)); shut(v);
    Vfs *a = open_as(anna), *b = open_as(ben), *e = open_as(eve); put(a, "/code/f", "1\n"); DO(a, "{\"do\":\"make\",\"folder\":\"/code\"," BY "}"); DO(a, "{\"do\":\"guard\",\"folder\":\"/code\",\"name\":\"main\",\"yes\":1}"); NO(VU_E_PERM, b, "{\"do\":\"guard\",\"folder\":\"/code\",\"name\":\"main\",\"yes\":0}");
    DO(e, "{\"do\":\"log\",\"folder\":\"/code\"}"); CHECK(ask(e, "{\"do\":\"branch\",\"folder\":\"/code\",\"name\":\"eve\"}"), "eve may write");
    put(a, "/code/f", "2\n"); NO(VU_E_PERM, a, "{\"do\":\"save\",\"folder\":\"/code\",\"text\":\"x\"," BY "}"); put(a, "/code/f", "1\n"); NO(VU_E_PERM, b, "{\"do\":\"write\",\"folder\":\"/code\",\"text\":\"x\",\"changes\":[{\"path\":\"f\",\"text\":\"x\"}]," BEN "}");
    DO(b, "{\"do\":\"branch\",\"folder\":\"/code\",\"name\":\"idea\"}"); DO(b, "{\"do\":\"write\",\"folder\":\"/code\",\"branch\":\"idea\",\"text\":\"i\",\"changes\":[{\"path\":\"f\",\"text\":\"idea\\n\"}]," BEN "}"); DO(b, "{\"do\":\"propose\",\"folder\":\"/code\",\"from\":\"idea\",\"title\":\"An idea\",\"text\":\"look\"," BEN "}"); HAS("\"number\":1");
    NO(VU_E_PERM, a, "{\"do\":\"agree\",\"folder\":\"/code\",\"number\":1," BY "}"); DO(b, "{\"do\":\"say\",\"folder\":\"/code\",\"number\":1,\"as\":\"yes\"," BY "}"); DO(b, "{\"do\":\"talk\",\"folder\":\"/code\",\"number\":1}"); HAS("\"yes\":0"); HAS("\"may\":false,\"why\":\"0 of 1"); HAS("\"title\":\"i\"");      /* ben with the name of anna: does not count */
    DO(a, "{\"do\":\"say\",\"folder\":\"/code\",\"number\":1,\"text\":\"why?\",\"path\":\"f\",\"line\":1," BY "}"); DO(a, "{\"do\":\"say\",\"folder\":\"/code\",\"number\":1,\"as\":\"no\"," BY "}"); DO(a, "{\"do\":\"talk\",\"folder\":\"/code\",\"number\":1}"); HAS("1 said no"); HAS("\"text\":\"why?\",\"path\":\"f\",\"line\":1"); DO(a, "{\"do\":\"say\",\"folder\":\"/code\",\"number\":1,\"as\":\"yes\"," BY "}"); DO(a, "{\"do\":\"talk\",\"folder\":\"/code\",\"number\":1}"); HAS("\"may\":true,\"why\":null");
    DO(b, "{\"do\":\"write\",\"folder\":\"/code\",\"branch\":\"idea\",\"text\":\"later\",\"changes\":[{\"path\":\"f\",\"text\":\"later\\n\"}]," BEN "}"); NO(VU_E_PERM, b, "{\"do\":\"agree\",\"folder\":\"/code\",\"number\":1," BEN "}");      /* the yes was for what was there before */
    DO(a, "{\"do\":\"say\",\"folder\":\"/code\",\"number\":1,\"as\":\"yes\"," BY "}"); DO(a, "{\"do\":\"talks\",\"folder\":\"/code\"}"); HAS("\"state\":\"open\",\"yes\":1"); DO(a, "{\"do\":\"agree\",\"folder\":\"/code\",\"number\":1," BY "}"); HASNT("note"); TEXT(a, "/code/f", "later\n"); DO(a, "{\"do\":\"talks\",\"folder\":\"/code\"}"); CHECK(!strcmp((char *)got.p, "[]"), "%s", (char *)got.p); DO(a, "{\"do\":\"talks\",\"folder\":\"/code\",\"closed\":true}"); HAS("\"state\":\"merged\"");
    DO(a, "{\"do\":\"talk\",\"folder\":\"/code\",\"number\":1}"); HAS("\"title\":\"later\""); HAS("merged already"); NO(VU_E_PERM, a, "{\"do\":\"agree\",\"folder\":\"/code\",\"number\":1," BY "}"); NO(VU_E_NOTFOUND, a, "{\"do\":\"talk\",\"folder\":\"/code\",\"number\":7}");
    DO(b, "{\"do\":\"propose\",\"folder\":\"/code\",\"from\":\"idea\",\"title\":\"Two\"," BEN "}"); HAS("\"number\":2"); DO(b, "{\"do\":\"say\",\"folder\":\"/code\",\"number\":2,\"as\":\"close\"," BEN "}"); NO(VU_E_PERM, a, "{\"do\":\"agree\",\"folder\":\"/code\",\"number\":2," BY "}"); shut(a); shut(b); shut(e);
}

int main(int c, char **v) {
    if (c < 3 || *v[2] != '/') { fprintf(stderr, "git PART DIR: a whole path, or the choices of the user would be used\n"); return 2; }
    char t[400]; snprintf(dir, sizeof dir, "%s", v[2]); snprintf(file, sizeof file, "%s/code.vcol", dir); static const char *const var[] = {"VCOL_CACHE_DIR", "VCOL_CONFIG_DIR", "VCOL_STATE_DIR"}; for (int k = 0; k < 3; k++) { snprintf(t, sizeof t, "%s/%s", dir, var[k]); mkdir(t, 0700); setenv(var[k], t, 1); }
    CHECK(!ask(NULL, "{\"do\":\"state\"}"), "%s", er); HAS("\"on\":false"); { Vfs *w = NULL; snprintf(file, sizeof file, "%s/off.vcol", dir); w = fresh(); NO(VU_E_UNSUPPORTED, w, "{\"do\":\"make\",\"folder\":\"/code\"," BY "}"); shut(w); snprintf(file, sizeof file, "%s/code.vcol", dir); }      /* off until it is switched on */
    const int rc = ask(NULL, "{\"do\":\"on\"}"); if (rc == VU_E_NOTFOUND || rc == VU_E_UNSUPPORTED) { printf("git: left out: %s\n", er); return 0; } CHECK(!rc, "%s", er);
    switch (*v[1]) { case 'b': basics(); break; case 'w': together(); break; case 'c': conflicts(); break; case 'k': broken(); break; case 'i': ignored(); break; case 'p': packs(); break; case 't': talks(); break; default: return 2; }
    CHECK(!ask(NULL, "{\"do\":\"off\"}"), "%s", er); HAS("\"on\":false"); printf("git %s: %d checks, %d wrong\n", v[1], good_, bad_); return bad_ != 0;
}
