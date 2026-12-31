/* qat [PLUGIN]: files written with Intel QAT. PLUGIN: the made one of this file (-DPLUGIN -shared), which finds repetitions as a device would, and on demand makes mistakes. Without
 * it: the real plugin and device, with a table of speeds; exit 3 when there is none. Every file is read back; a write without qat has to give the same bytes as ever. */
#ifdef PLUGIN
#define ZSTD_STATIC_LINKING_ONLY
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <zstd.h>
/* QAT_FAULT: 1 every second block refused, 2 sequences that do not add up, 3 a match that is none, 4 no device, 5 no state, 6 more sequences than there is room */
static int fault(void) { const char *f = getenv("QAT_FAULT"); return f ? atoi(f) : 0; }
int QZSTD_startQatDevice(void); void *QZSTD_createSeqProdState(void); void QZSTD_freeSeqProdState(void *s);
size_t qatSequenceProducer(void *s, ZSTD_Sequence *q, size_t cap, const void *src, size_t n, const void *dict, size_t nd, int level, size_t window);
typedef struct { uint32_t last[1 << 14]; int blocks; } State;
int QZSTD_startQatDevice(void) { return fault() == 4 ? -1 : 0; }
void *QZSTD_createSeqProdState(void) { return fault() == 5 ? NULL : calloc(1, sizeof(State)); }
void QZSTD_freeSeqProdState(void *s) { free(s); }
size_t qatSequenceProducer(void *s, ZSTD_Sequence *q, size_t cap, const void *src, size_t n, const void *dict, size_t nd, int level, size_t window) {
    State *t = (State *)s; const uint8_t *p = (const uint8_t *)src; size_t k = 0, from = 0, m = 0; const int f = fault();
    (void)dict; (void)nd; (void)level;
    if (f == 1 && t->blocks++ % 2) return ZSTD_SEQUENCE_PRODUCER_ERROR;
    if (f == 6) return cap + 1;
    memset(t->last, 0, sizeof t->last);
    while (k + 8 < n && m + 1 < cap) {
        uint32_t w; memcpy(&w, p + k, 4);
        uint32_t *l = &t->last[w * 2654435761u >> 18]; const size_t at = *l; *l = (uint32_t)k + 1;
        if (!at || k + 1 - at > window || memcmp(p + at - 1, p + k, 4)) { k++; continue; }
        size_t len = 4; while (k + len < n && p[at - 1 + len] == p[k + len]) len++;
        q[m++] = (ZSTD_Sequence){(unsigned)(k + 1 - at), (unsigned)(k - from), (unsigned)len, 0};
        k += len; from = k;
    }
    if (f == 3) for (size_t z = 0; z < m; z++) if (q[z].offset > 1) { q[z].offset--; break; }
    q[m++] = (ZSTD_Sequence){0, (unsigned)(n - from + (f == 2)), 0, 0};
    return m;
}
#else
#include "../backend/vcol.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zstd.h>
#ifdef __linux__
#include <pthread.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "../backend/kernels/accelerators/accelerator.h"
enum { ROWS = 300000 };
static int checks, failed;
#define OK(c, ...) do { checks++; if (!(c)) { failed++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); puts(""); } } while (0)
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec * 1e-9; }
static const char *place(const char *name) { static char p[4][500]; static int k; k = (k + 1) % 4; const char *d = getenv("TMPDIR"); snprintf(p[k], sizeof p[k], "%s/qat_%d_%s.vcol", d ? d : ".", (int)getpid(), name); return p[k]; }
static uint8_t *bytes(const char *path, size_t *n) { FILE *f = fopen(path, "rb"); if (!f) { *n = 0; return NULL; } fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); rewind(f); uint8_t *b = (uint8_t *)malloc(*n + 1); if (b) *n = fread(b, 1, *n, f); fclose(f); return b; }
/* two files made of the same data: everything is the same but the counter in the uid and the digest over it */
static int twins(uint8_t *f, uint8_t *g, size_t n) {
    if (n < VCOL_HDR_BLOCK || !memcmp(f + VCOL_OFF_UID + 32, g + VCOL_OFF_UID + 32, 32)) return 0;
    memcpy(g + VCOL_OFF_UID + 32, f + VCOL_OFF_UID + 32, 32); memcpy(g + VCOL_OFF_HDR_SHA, f + VCOL_OFF_HDR_SHA, 32);
    return !memcmp(f, g, n);
}
static W5In in[4]; static int64_t *num; static double *real; static uint8_t *text; static uint64_t *ends;
static void table(void) {
    static const char *const word[] = {"apple ", "pear tree ", "the quick brown fox ", "vcol ", "accelerator ", "12:30 ", ("\xc3\xbc" "ber ")};
    uint64_t s = 5, n = 0;
    num = (int64_t *)malloc(ROWS * 8); real = (double *)malloc(ROWS * 8); text = (uint8_t *)malloc(ROWS * 80); ends = (uint64_t *)malloc(ROWS * 8);
    if (!num || !real || !text || !ends) exit(2);
    for (int k = 0; k < ROWS; k++) {
        s = s * 6364136223846793005ull + 1442695040888963407ull; const uint64_t r = s >> 33;
        num[k] = (int64_t)(r % 97 * 1000003); real[k] = (double)(r % 5000) / 7;
        for (uint64_t w = 0; w < 1 + r % 3; w++) { const char *x = word[(r >> (3 * w)) % 7]; memcpy(text + n, x, strlen(x)); n += strlen(x); }
        ends[k] = n;
    }
    for (int k = 0; k < 3; k++) { static const char *const name[] = {"num", "real", "text"}; in[k].name = (const uint8_t *)name[k]; in[k].name_len = (uint32_t)strlen(name[k]); in[k].rows = ROWS; }
    in[0].kind = in[1].kind = W5I_NUMBERS; in[0].values = (const uint8_t *)num; in[0].nk = 'i'; in[1].values = (const uint8_t *)real; in[1].nk = 'f'; in[0].nw = in[1].nw = 8;
    in[2].kind = W5I_TEXT; in[2].bytes = text; in[2].ends = ends;
}
static int put(const char *path, int level, int threads, int qat, char *err) { W5Write w; w5_write_defaults(&w); static const uint8_t seed[16] = {7}; w.seed = seed; w.level = level; w.threads = threads; w.qat = qat; err[0] = 0; return w5_write(path, in, 3, &w, err, 300); }
static void back(const char *path, const char *what) {
    char err[300] = ""; W5Many *s = w5set_open(path, 2, err, sizeof err);
    OK(s, "%s: %s", what, err);
    if (!s) return;
    W5Val v[3]; memset(v, 0, sizeof v);
    for (uint32_t k = 0; k < 3; k++) OK(!w5set_values(s, k, 0, ROWS, &v[k], err, sizeof err), "%s: %s", what, err);
    OK(v[0].data && !memcmp(v[0].data, num, ROWS * 8), "%s: whole numbers differ", what);
    OK(v[1].data && !memcmp(v[1].data, real, ROWS * 8), "%s: numbers differ", what);
    OK(v[2].ends && !memcmp(v[2].ends, ends, ROWS * 8) && !memcmp(v[2].bytes, text, ends[ROWS - 1]), "%s: texts differ", what);
    for (uint32_t k = 0; k < 3; k++) w5v_free(&v[k]);
    w5set_close(s);
}
/* one process for each fault: the device is started once for a process. want: 0 it works, 1 it works without the device, -1 the write is refused */
static void one(int fault, int want) {
    char err[300], f[8], what[40]; uint64_t n[3]; snprintf(f, sizeof f, "%d", fault); setenv("QAT_FAULT", f, 1); snprintf(what, sizeof what, "fault %d", fault);
    const char *a = place(what);
    for (int level = 1; level <= 9; level += 4) for (int threads = 1; threads <= 4; threads += 3) {
        const int rc = put(a, level, threads, 1, err);
        if (want < 0) { OK(rc && err[0], "%s: not refused", what); continue; }
        if (rc && fault == 3) { OK(strstr(err, "wrong answer"), "%s", err); continue; }      /* the first write saw the fault: later ones are told */
        OK(!rc, "%s: %s", what, err); if (!rc) back(a, what);
    }
    accel_counts(n);
    OK(want ? !n[0] || fault == 3 : n[0] > 0, "%s: %llu frames", what, (unsigned long long)n[0]);
    if (fault == 1 || fault == 6) OK(n[1] > 0, "no block was refused");
    if (fault == 3) OK(n[2] > 0, "the wrong match was not seen");
    unlink(a); exit(failed != 0);
}
typedef struct { const uint8_t *p; size_t n; int level, qat; double t; uint64_t in, out; } Speed;
static void *speed(void *x) {
    Speed *s = (Speed *)x; const size_t cap = ZSTD_compressBound(1 << 18); uint8_t *z = (uint8_t *)malloc(cap); const double end = now() + s->t;
    for (size_t at = 0; z && now() < end; at = at + (2 << 18) <= s->n ? at + (1 << 18) : 0) { const int64_t k = s->qat ? accel_zstd(z, cap, s->p + at, 1 << 18, s->level) : v5_zstd(z, cap, s->p + at, 1 << 18, s->level, NULL, 0); if (k > 0) { s->in += 1 << 18; s->out += (uint64_t)k; } }
    free(z); return NULL;
}
static void speeds(void) {                                            /* chunks of 256 KiB, as the writer makes them */
    const long cores = sysconf(_SC_NPROCESSORS_ONLN);
    puts("level threads      zstd MB/s  size %      QAT MB/s  size %   (QAT: with the comparison of every frame)");
    for (int level = 1; level <= 9; level += 4) for (int th = 1; th <= 64 && th <= cores; th *= 4) {
        printf("%5d %7d", level, th);
        for (int q = 0; q < 2; q++) { pthread_t t[64]; Speed s[64]; uint64_t a = 0, b = 0; const double t0 = now(); for (int k = 0; k < th; k++) { s[k] = (Speed){text, ends[ROWS - 1], level, q, 2, 0, 0}; if (pthread_create(&t[k], NULL, speed, &s[k])) exit(2); } for (int k = 0; k < th; k++) { pthread_join(t[k], NULL); a += s[k].in; b += s[k].out; } printf("   %12.0f %7.2f", (double)a / 1e6 / (now() - t0), a ? 100. * (double)b / (double)a : 0); }
        puts("");
    }
}
int main(int argc, char **argv) {
    char err[300]; size_t n[2]; table();
    const char *a = place("a"), *b = place("b");
    if (argc > 1) {
        unsetenv("VCOL_UNTESTED"); fflush(stdout);
        if (!fork()) { OK(put(a, 3, 1, 1, err) && strstr(err, "not been tested"), "used without being asked: %s", err); exit(failed != 0); }
        int st; wait(&st); OK(!st, "an untested device");
        setenv("VCOL_UNTESTED", "qat", 1); setenv("VCOL_QAT_LIBRARY", "/nowhere/libqatseqprod.so", 1);
        if (!fork()) { OK(put(a, 3, 1, 1, err) && strstr(err, "cannot be opened"), "%s", err); exit(failed != 0); }
        wait(&st); OK(!st, "no plugin");
        setenv("VCOL_QAT_LIBRARY", argv[1], 1);
        static const int want[] = {0, 0, 1, 1, -1, 1, 0};
        for (int f = 1; f <= 6; f++) { if (!fork()) one(f, want[f]); wait(&st); OK(!st, "fault %d", f); }
        setenv("QAT_FAULT", "0", 1);
    } else setenv("VCOL_UNTESTED", "qat", 1);
    OK(!put(a, 3, 2, 0, err), "%s", err); back(a, "without");
    if (accel_start(err, sizeof err)) { printf("no device: %s\n", err); unlink(a); return argc > 1 ? 1 : 3; }
    for (int level = 1; level <= 12; level++) for (int threads = 1; threads <= 8; threads *= 8) { OK(!put(b, level, threads, 1, err), "level %d: %s", level, err); char what[40]; snprintf(what, sizeof what, "level %d, %d threads", level, threads); back(b, what); }
    uint8_t *x, *y = bytes(a, &n[1]); unlink(b); /* else it keeps the uid of its first content */ OK(!put(b, 3, 2, 0, err), "%s", err); x = bytes(b, &n[0]); OK(x && y && n[0] == n[1] && twins(x, y, n[0]), "without qat the bytes are others than before"); free(x); free(y);
    W5Write w; w5_write_defaults(&w); w.safe = w.qat = 1; OK(w5_write(b, in, 1, &w, err, sizeof err) && strstr(err, "qat"), "a safe file with qat: %s", err);
    fflush(stdout);
    if (!fork()) { OK(put(b, 3, 1, 1, err) && strstr(err, "forked"), "after a fork: %s", err); exit(failed != 0); }
    int st; wait(&st); OK(!st, "a process that was forked");
    uint64_t c[3]; accel_counts(c); OK(c[0] > 100 && !c[2], "%llu frames, %llu wrong", (unsigned long long)c[0], (unsigned long long)c[2]);
    printf("qat: %d checks, %d failed (%llu frames, %llu blocks refused)\n", checks, failed, (unsigned long long)c[0], (unsigned long long)c[1]);
    if (argc < 2 || (argc > 2 && !strcmp(argv[2], "speed"))) speeds();
    unlink(a); unlink(b); return failed != 0;
}
#else
int main(void) { puts("qat: only on Linux"); return 0; }
#endif
#endif
