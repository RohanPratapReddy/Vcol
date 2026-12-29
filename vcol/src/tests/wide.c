/* wide: what AVX-512 gives beside AVX2 on this processor: the CRC, and a whole table read and filtered, both ways in turn, on one thread */
#include "../backend/vcol.c"
#if defined(X86) && defined(VK_WIDE)
static double wd_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6; }
static int wd_cmp(const void *a, const void *b) { const double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }
enum { WD_ROWS = 2000000, WD_TURNS = 21, WD_JOBS = 4 };
int main(void) {
    if (!cpu_can(CPU_AVX2 | CPU_AVX512 | CPU_CLMUL4)) { puts("wide: this processor has no AVX-512 of the kind that is used"); return 0; }
    uint8_t *b = (uint8_t *)malloc(1 << 22); if (!b) return 2;
    for (int k = 0; k < 1 << 22; k++) b[k] = (uint8_t)(k * 2654435761u >> 21);
    for (size_t n = 512; n <= 1 << 22; n *= 8) {
        double best[2] = {1e9, 1e9}; uint32_t c[2] = {0, 0}; const int many = (int)((1 << 24) / n);
        for (int r = 0; r < 60; r++) for (int w = 0; w < 2; w++) { const double t = wd_now(); for (int q = 0; q < many; q++) c[w] = w ? crc_widest(c[w], b, n) : crc_wide(c[w], b, n); const double d = wd_now() - t; if (d < best[w]) best[w] = d; }
        printf("crc of %7zu bytes: AVX2 %6.1f, AVX-512 %6.1f GB/s = %.2f%s\n", n, (double)n * many / best[0] / 1e6, (double)n * many / best[1] / 1e6, best[0] / best[1], c[0] == c[1] ? "" : "  DIFFERENT");
        if (c[0] != c[1]) return 1;
    }
    char path[400], err[300] = ""; const char *d = getenv("TMPDIR"); snprintf(path, sizeof path, "%s/wide.vcol", d ? d : ".");
    int64_t *x = (int64_t *)malloc(WD_ROWS * 24ull); double *f = (double *)(x + WD_ROWS); int64_t *t = x + 2 * WD_ROWS; if (!x) return 2;
    uint64_t s = 9; for (int k = 0; k < WD_ROWS; k++) { s = s * 6364136223846793005ull + 1442695040888963407ull; x[k] = (int64_t)(s >> 40) % 5000; f[k] = (double)(s >> 45) / 100; t[k] = 1700000000 + k * 3 + (int64_t)(s >> 62); }
    W5In in[3]; memset(in, 0, sizeof in); static const char *const name[] = {"x", "f", "t"};
    for (int k = 0; k < 3; k++) { in[k].kind = W5I_NUMBERS; in[k].name = (const uint8_t *)name[k]; in[k].name_len = 1; in[k].rows = WD_ROWS; in[k].nk = k == 1 ? 'f' : 'i'; in[k].nw = 8; in[k].values = x + (size_t)k * WD_ROWS; }
    W5Write w; w5_write_defaults(&w); if (w5_write(path, in, 3, &w, err, sizeof err)) { puts(err); return 1; }
    W5Many *m = w5set_open(path, 2, err, sizeof err); if (!m) { puts(err); return 1; }
    static double ms[WD_JOBS][2][WD_TURNS]; uint64_t got[WD_JOBS][2] = {{0}}; static const char *const job[WD_JOBS] = {"read x", "read f", "read t", "find 100 <= x <= 160"};
    for (int r = 0; r < WD_TURNS; r++) for (int q = 0; q < 2; q++) { const int a = (r + q) & 1; vk_best = &vk_all[a ? VK_AVX512 : VK_AVX2];
        for (int j = 0; j < WD_JOBS; j++) {
            const double t0 = wd_now();
            if (j < 3) { W5Val v; if (w5set_values(m, (uint32_t)j, 0, WD_ROWS, &v, err, sizeof err) || memcmp(v.data, in[j].values, WD_ROWS * 8ull)) { printf("wrong: %s\n", err); return 1; } got[j][a] = 1; w5v_free(&v); }
            else { uint64_t *rows = NULL, n = 0; if (w5set_find(m, 0, (const uint8_t *)"100", 3, (const uint8_t *)"160", 3, &rows, &n, err, sizeof err)) { puts(err); return 1; } got[j][a] = n; free(rows); }
            ms[j][a][r] = wd_now() - t0;
        } }
    int bad = 0;
    for (int j = 0; j < WD_JOBS; j++) { bad |= got[j][0] != got[j][1]; for (int a = 0; a < 2; a++) qsort(ms[j][a], WD_TURNS, 8, wd_cmp); printf("%-22s AVX2 %6.2f, AVX-512 %6.2f ms (middle of %d) = %.2f\n", job[j], ms[j][0][WD_TURNS / 2], ms[j][1][WD_TURNS / 2], WD_TURNS, ms[j][0][WD_TURNS / 2] / ms[j][1][WD_TURNS / 2]); }
    w5set_close(m); v9_unlink(path); free(x); free(b); return bad;
}
#else
int main(void) { puts("wide: not for this system"); return 0; }
#endif
