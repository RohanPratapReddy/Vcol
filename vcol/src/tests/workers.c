/* The workers on a real machine, also on Windows and macOS: everything that was started is done when main returns or exit is called; order; the limit of memory; what the system
 * says about its graphics cards. A program with the library inside; smoke_work.py does the same with the library in a DLL.
 *   workers            the tests; files go to $TMPDIR, or here
 *   workers end FILE   the child: starts tasks and returns at once */
#include "../backend/vcol.h"
#include "../backend/utils/utils.h"
#include "../backend/utils/sys/sys.h"
#include "../backend/workers/workport.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { TASKS = 20 };
static int failed;
#define OK(c, what) do { if (c) printf("ok    %s\n", what); else { failed++; printf("FAIL  %s | %s\n", what, err); } err[0] = 0; } while (0)
static const char *file;
static int64_t slow_line(uintptr_t k) {                               /* a line of its own; the last ones are done long after main has returned */
    v9_sleep_ms(30);
    FILE *f = fopen(file, "ab");
    if (!f) return -1;
    fprintf(f, "%d\n", (int)k);
    return fclose(f) ? -1 : 0;
}
static int64_t slow(uintptr_t k) { v9_sleep_ms((double)k); return 0; }
static int child(int by_exit) {
    char err[512] = "", o[80];
    snprintf(o, sizeof o, "{\"handle\":%d}", 7);                      /* one after the other */
    for (int k = 0; k < TASKS; k++) if (vcol_port_call(o, strlen(o), 0, slow_line, NULL, (uintptr_t)k, NULL, err, sizeof err)) { printf("%s\n", err); return 3; }
    if (by_exit) exit(0);
    return 0;
}
static int run(const char *me, const char *how, const char *f) {
    char c[2400];
#ifdef _WIN32
    snprintf(c, sizeof c, "\"\"%s\" %s \"%s\"\"", me, how, f);         /* cmd.exe takes the outer ones away */
#else
    snprintf(c, sizeof c, "'%s' %s '%s'", me, how, f);
#endif
    return system(c);
}
static int in_order(const char *f) {
    FILE *g = fopen(f, "rb");
    int n = 0, v;
    if (!g) return 0;
    while (fscanf(g, "%d", &v) == 1 && v == n) n++;
    fclose(g);
    return n == TASKS;
}
int main(int argc, char **argv) {
    if (argc == 3 && (!strcmp(argv[1], "end") || !strcmp(argv[1], "exit"))) { file = argv[2]; return child(argv[1][1] == 'x'); }
    static const char *const ways[] = {"end", "exit"};
    char err[512] = "", f[1000];
    const char *dir = getenv("TMPDIR");
    setvbuf(stdout, NULL, _IONBF, 0);
    for (int k = 0; k < 2; k++) {
        snprintf(f, sizeof f, "%s/workers-%s.txt", dir && *dir ? dir : ".", ways[k]);
        remove(f);
        const int rc = run(argv[0], ways[k], f);
        OK(!rc && in_order(f), k ? "everything started is done after exit()" : "everything started is done after main returns");
        remove(f);
    }
    const uint64_t huge = 1ull << 60;
    OK(!vcol_port_call(NULL, 0, huge, slow, NULL, 500, NULL, err, sizeof err), "one task alone may hold any amount");
    OK(vcol_port_call(NULL, 0, huge, slow, NULL, 1, NULL, err, sizeof err) == VU_E_BUSY, "a second one is refused");
    WJBuf b = {NULL, 0, 0};
    OK(!vcol_port_work(VCOL_WORK_DRAIN, NULL, 0, &b, err, sizeof err), "all are done");
    OK(!vcol_port_call(NULL, 0, huge, slow, NULL, 1, NULL, err, sizeof err), "and then there is room again");
    for (int k = 0; k < 4; k++) {                                     /* four looks: how busy it is shows only between two */
        b.n = 0;
        const uint64_t t = sys_mono_ms();
        const int rc = vcol_port_work(VCOL_WORK_STATE, NULL, 0, &b, err, sizeof err);
        const uint64_t took = sys_mono_ms() - t;
        char s[900] = "";
        if (b.p) { memcpy(s, b.p, b.n < 899 ? (size_t)b.n : 899); }
        const char *at = strstr(s, "\"card_use\":");
        const int use = at ? atoi(at + 11) : -2;
        printf("      look %d: card %d%%, %llu ms\n", k, use, (unsigned long long)took);
        OK(!rc && use >= -1 && use <= 100, "the use of the cards is a percentage, or not known");
        v9_sleep_ms(300);
    }
    free(b.p);
    printf(failed ? "%d FAILED\n" : "%d failed: the workers are fine\n", failed);
    return failed != 0;
}
