/* names.c: which names data never get (utils/os/names.c), as this system and as Windows reads them, and what a link leads to. Needs the library, because the module is also part of it:
 * cc names.c vcol.o ... */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../backend/vcol.h"
#include "../backend/utils/utils.h"
#define vcol_name_free here_name_free                                 /* the library has the other one; both are asked */
#include "../backend/utils/os/names.c"
#undef vcol_name_free
int vcol_name_free(const char *path, char *err, size_t errlen);
static int done, bad;
#define IS(x) do { done++; if (!(x)) { bad++; printf("line %d: %s\n", __LINE__, #x); } } while (0)
static void put(const char *path, int kind, size_t n) {
    uint8_t h[256] = {0};
    static const char magic[] = "volumetric columnar storage format";
    memcpy(h, magic, VCOL_HDR_MAGIC_LEN); memcpy(h + VCOL_HDR_MAGIC_LEN, VCOL_HDR_VERSION, VCOL_HDR_VERSION_LEN);
    h[VCOL_OFF_SORT] = (uint8_t)kind;
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(h, 1, n, f) != n || fclose(f)) { perror(path); exit(1); }
}
int main(void) {
    static const struct { const char *path; int here, win; } t[] = {
        {"Config.vcol", 1, 1}, {"/a/b/Config.vcol", 1, 1}, {"./Config.vcol", 1, 1}, {"a//Config.vcol", 1, 1}, {"config.vcol", 0, 0}, {"CONFIG.VCOL", 0, 0}, {"Config.Vcol", 0, 0}, {"Config.vcolx", 0, 0},
        {"Config.vco", 0, 0}, {"xConfig.vcol", 0, 0}, {"Config.vcol/a.vcol", 0, 0}, {"Config.vcol/", 0, 0}, {"", 0, 0}, {"Config.vcol\x1fmain\x1ft", 1, 1}, {"Config.vcol\x1e" "00", 1, 1}, {"a.vcol\x1f" "Config.vcol", 0, 0},
        {"x.pkg.vcol", 2, 2}, {".pkg.vcol", 2, 2}, {"Config.pkg.vcol", 2, 2}, {"x-1-of-9.pkg.vcol", 2, 2}, {"x.PKG.vcol", 0, 0}, {"xpkg.vcol", 0, 0}, {"pkg.vcol", 0, 0}, {"x.pkg.vcol.hist", 0, 0}, {"x.pkg.vcol\x1ft", 2, 2},
        {"x.pkg.vcol/y", 0, 0}, {"Config.vcol.lock", 0, 0}, {"Config.vcol.tmp-0011", 0, 0},
        {"C:\\a\\Config.vcol", 0, 1}, {"C:Config.vcol", 0, 1}, {"a\\Config.vcol", 0, 1}, {"Config.vcol.", 0, 1}, {"Config.vcol. . ", 0, 1}, {"Config.vcol ", 0, 1}, {"Config.vcol::$DATA", 0, 1}, {"Config.vcol:x", 0, 1},
        {"a.vcol:Config.vcol", 0, 0}, {"\\\\?\\C:\\a\\x.pkg.vcol", 2, 2}, {"x.pkg.vcol..", 0, 2}, {"x.pkg.vcol:s:$DATA", 0, 2}, {"C:/a\\b/Config.vcol", 1, 1}, {" Config.vcol", 0, 0}, {"...", 0, 0}, {":", 0, 0}, {"C:", 0, 0},
    };
    for (size_t k = 0; k < sizeof t / sizeof *t; k++) {
        const int a = name_kind_of(t[k].path, 0), b = name_kind_of(t[k].path, 1);
        done += 2;
        if (a != t[k].here || b != t[k].win) { bad++; printf("'%s': %d and on Windows %d, not %d and %d\n", t[k].path, a, b, t[k].here, t[k].win); }
    }
    char e[400];
    IS(vcol_name_free("Config.vcol", e, sizeof e) == VU_E_ARG && strstr(e, NAME_SAYS_CONFIG)); IS(vcol_name_free("d/a.pkg.vcol", e, sizeof e) == VU_E_ARG && strstr(e, NAME_SAYS_PACKAGE));
    IS(vcol_name_free("no such folder/config.vcol", e, sizeof e) == VU_OK);      /* here one may be a Config.vcol that is there: Windows and macOS */
    IS(vcol_name_free("Config.vcol", NULL, 0) == VU_E_ARG); IS(vcol_name_free(NULL, e, sizeof e) == VU_OK);
    IS(vu_classify(0, NAME_SAYS_CONFIG) == VU_E_ARG && vu_classify(0, NAME_SAYS_PACKAGE) == VU_E_ARG);
    errno = 77; vcol_name_free("free.vcol", e, sizeof e); IS(errno == 77);
    /* the file that is there says what it is */
    for (int k = 0; k < 256; k++) {
        put("there.vcol", k, 256);
        const int want = k == 4 ? NAME_CONFIG : k == 5 || k == 6 ? NAME_PACKAGE : 0;
        IS(name_kind_there("there.vcol") == want); IS((vcol_name_free("there.vcol", e, sizeof e) != 0) == (want != 0));
        IS(name_fits("there.vcol", "Config.vcol") == (want == NAME_CONFIG)); IS(name_fits("there.vcol", "x.pkg.vcol") == (want == NAME_PACKAGE)); IS(name_fits("there.vcol", "other.vcol"));
    }
    for (size_t n = 0; n <= 256; n++) { put("there.vcol", 4, n); IS(name_kind_there("there.vcol") == (n >= VCOL_HDR_PREFIX_LEN ? NAME_CONFIG : 0)); }
    put("there.vcol", 4, 256); put("text.vcol", 0, 256); IS(!name_fits("text.vcol", "there.vcol")); IS(name_fits("there.vcol", "there.vcol"));
    { uint8_t h[VCOL_HDR_PREFIX_LEN]; FILE *f = fopen("there.vcol", "rb"); IS(f && fread(h, 1, sizeof h, f) == sizeof h); if (f) fclose(f); for (int k = 0; k < 50; k++) { h[k] ^= 1; IS(!name_kind_bytes(h, sizeof h)); h[k] ^= 1; } IS(name_kind_bytes(h, sizeof h) == NAME_CONFIG); IS(!name_kind_bytes(h, sizeof h - 1)); }
    IS(!name_kind_there(".")); IS(!name_kind_there("nothing.vcol"));
#ifndef _WIN32
    static const char *const links[][2] = {{"Config.vcol", "a"}, {"a", "b"}, {"b", "c"}, {"./sub/x.pkg.vcol", "p"}, {"loop2", "loop1"}, {"loop1", "loop2"}, {"/nowhere/Config.vcol", "far"}, {"free.vcol", "f"}, {"free.vcol", "Config.vcol"}};
    for (size_t k = 0; k < sizeof links / sizeof *links; k++) { remove(links[k][1]); IS(!symlink(links[k][0], links[k][1])); }
    IS(name_kind("a") == 1 && name_kind("c") == 1 && name_kind("./b") == 1 && name_kind("p") == 2 && name_kind("far") == 1 && !name_kind("f") && !name_kind("loop1") && name_kind("Config.vcol") == 1 && name_kind("c\x1ft") == 1);
    remove("pipe"); IS(!mkfifo("pipe", 0600)); IS(!name_kind_there("pipe"));      /* does not wait for a writer */
#endif
    name_own++; IS(!here_name_free("Config.vcol", e, sizeof e) && !name_gate("x.pkg.vcol") && !name_change("Config.vcol", e, sizeof e)); name_own--;
    IS(name_gate("x.pkg.vcol") == -1 && errno == EINVAL); IS(name_change("Config.vcol", e, sizeof e) == VU_E_ARG);
    /* what has forgotten to ask is stopped where the file gets its name: covered by names.py */
    printf("names: %d checks, %d failed\n", done, bad);
    return bad != 0;
}
