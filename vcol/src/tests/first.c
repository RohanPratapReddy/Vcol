/* The instructions FIRST (numbers in the order of first appearance) and RADIX (several numbers as the digits of one word), SPEC 19.5, and value tables packed as digits (19.6): files that hold them
 * are read by the main reader and by the independent checker, whole and in pieces, and compared with what was written. Then bytes are changed: both readers have to refuse the same files and to give
 * the same values from the others. Built with -DVCOL_FUZZ_SKIP_CRC -DFUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION as the fuzz targets are: no checksum stands before the decoders.
 *   first [ROUNDS [SEED]]      writes into $TMPDIR */
#define V5_CROSS_NO_MAIN
#include "../backend/vcol.c"
#include "cross.c"

static uint64_t seed = 88172645463325252ull, checks, failed, seen_first, seen_radix, seen_table;
static uint64_t any(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed * 0x2545F4914F6CDD1Dull; }
#define OK(c, ...) do { checks++; if (!(c)) { if (failed++ < 20) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); puts(""); } } } while (0)

enum { MOST = 300000 };
static uint8_t *made[3]; static W5In col[3]; static char names[3][8];
/* one column of n numbers. kind 0: names met again and again, numbered as they come. 1: numbers of a range. 2: the first with a break in it and the highest number that fits. 3: random bytes */
static void column(unsigned k, uint64_t n) {
    const unsigned w = 1u << any() % 4, kind = (unsigned)(any() % 8);
    uint64_t some = 2 + any() % (any() % 2 ? 300 : 70000), next = any() % 3 ? 0 : any() % 1000;
    if (w == 1 && some > 250) some = 250;
    uint32_t *at = (uint32_t *)calloc(some, 4); uint64_t from = next;
    const uint64_t base = 2 + any() % (w == 1 ? 254 : w == 2 ? 65534 : 1ull << (3 + any() % 28)), low = w == 1 ? any() % 2 : any() % 3 ? 0 : any() % 1000;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t v;
        if (kind < 3 || kind == 5) {
            const uint64_t q = any() % some;
            if (!at[q]) { at[q] = (uint32_t)(next - from) + 1; next++; if (kind == 2 && any() % 500 == 0) next += 3; }
            v = from + at[q] - 1;
            if (kind == 2 && w < 8 && next == from + 40) next = (1ull << 8 * w) - 20;
        } else v = kind == 7 ? any() : low + any() % base;
        memcpy(made[k] + i * w, &v, w);
    }
    free(at);
    memset(&col[k], 0, sizeof col[k]);
    snprintf(names[k], sizeof names[k], "c%u", k);
    col[k].name = (const uint8_t *)names[k]; col[k].name_len = (uint32_t)strlen(names[k]); col[k].kind = W5I_NUMBERS; col[k].nk = any() % 3 ? 'u' : 'i'; col[k].nw = (uint8_t)w; col[k].rows = n; col[k].values = made[k];
}
/* two columns that follow from a third, so that few combinations occur */
static void related(uint64_t n) {
    static uint16_t a[70000], b[70000]; const uint64_t some = 100 + any() % 20000;
    for (uint64_t k = 0; k < some; k++) { a[k] = (uint16_t)(any() % (some / 5 + 1)); b[k] = (uint16_t)(a[k] * 7919u % 50); }
    for (unsigned k = 0; k < 3; k++) { col[k].nk = 'u'; col[k].nw = k ? 2 : 4; col[k].rows = n; }
    for (uint64_t i = 0; i < n; i++) { const uint64_t q = any() % some; const uint32_t v = (uint32_t)(q * 2654435761u % 1000003u); memcpy(made[0] + 4 * i, &v, 4); memcpy(made[1] + 2 * i, &a[q], 2); memcpy(made[2] + 2 * i, &b[q], 2); }
}
static void ops_of(const char *path) {                                 /* which of the instructions the file has */
    char e[300]; V5File *f = v5_open(path, 0, 0, 2 | V5_KNOWS, e, sizeof e);
    OK(f != NULL, "open: %s", e);
    if (!f) return;
    for (uint32_t k = 0; k < f->nm; k++) seen_table += f->models[k].packing == 2;
    for (uint32_t p = 0; p < f->np; p++) for (uint32_t g = 0; g < f->parts[p].nprog; g++) {
        const uint8_t *q = f->parts[p].prog[g];
        for (unsigned i = 0; i < q[0]; i++) { const Ins x = ins_at(q, i); seen_radix += x.op == V5_RADIX; seen_first += x.op == V5_FIRST; }
    }
    OK(!v5_verify(f, e, sizeof e), "verify: %s", e);
    v5_close(f);
}
int main(int argc, char **argv) {
    const int rounds = argc > 1 ? atoi(argv[1]) : 60; if (argc > 2) seed ^= strtoull(argv[2], NULL, 10) * 0x9E3779B97F4A7C15ull;
    const char *t = getenv("TMPDIR"); char p[600], e[600]; snprintf(p, sizeof p, "%s/first.vcol", t ? t : ".");
    for (int k = 0; k < 3; k++) made[k] = (uint8_t *)malloc(MOST * 8);
    uint64_t damaged = 0, decoded = 0;
    for (int r = 0; r < rounds; r++) {
        const uint64_t n = any() % 8 ? 300 + any() % 20000 : 60000 + any() % (MOST - 60000);
        for (unsigned k = 0; k < 3; k++) column(k, n);
        if (any() % 3 == 0) related(n);
        W5Write w; w5_write_defaults(&w); w.level = 3; w.optimize = n < 30000 && any() % 4 == 0; w.threads = 2; w.partition_rows = 1ull << 31;
        const int bad = w5_write(p, col, 3, &w, e, sizeof e);
        OK(!bad, "write: %s", e);
        if (bad) continue;
        ops_of(p);
        W5Many *s = w5set_open(p, 2, e, sizeof e); OK(s != NULL, "open: %s", e);
        for (uint32_t k = 0; s && k < 3; k++) {
            W5Val v = {0}; const uint64_t a = any() % n, m = 1 + any() % (n - a);
            OK(!w5set_values(s, k, 0, n, &v, e, sizeof e) && !memcmp(v.data, made[k], n * col[k].nw), "round %d column %u of %llu rows: %s", r, k, (unsigned long long)n, e); w5v_free(&v);
            memset(&v, 0, sizeof v);
            OK(!w5set_values(s, k, a, m, &v, e, sizeof e) && !memcmp(v.data, made[k] + a * col[k].nw, m * col[k].nw), "round %d column %u rows %llu + %llu: %s", r, k, (unsigned long long)a, (unsigned long long)m, e); w5v_free(&v);
        }
        if (s) w5set_close(s);
        Cross x = {p, 0, 0}; cross_one(&x, p, NULL, 0); OK(!x.bad, "the two readers differ on a whole file, round %d", r);
        FILE *f = fopen(p, "rb"); if (!f) return 2;
        fseek(f, 0, SEEK_END); const uint64_t len = (uint64_t)ftell(f); rewind(f);
        uint8_t *b = (uint8_t *)malloc(len); if (!b || fread(b, 1, len, f) != len) return 2;
        fclose(f);
        for (int q = 0; q < (len < 100000 ? 40 : 6); q++) {              /* changed bytes: mostly near the first bytes of a stream and in the last part, where programs and records are */
            uint8_t was[4]; uint64_t at[4]; const int many = 1 + (int)(any() % 4);
            for (int i = 0; i < many; i++) { at[i] = any() % 3 ? any() % len : len - 1 - any() % (len < 1500 ? len : 1500); was[i] = b[at[i]]; b[at[i]] = any() % 2 ? (uint8_t)any() : (uint8_t)(b[at[i]] ^ 1u << any() % 8); }
            Cross y = {"damaged", 0, 0}; const uint64_t before = reads_same; cross_one(&y, NULL, b, len); damaged++; decoded += reads_same > before;
            OK(!y.bad, "the two readers differ on a damaged file, round %d change %d", r, q);
            for (int i = many; i--;) b[at[i]] = was[i];
        }
        free(b);
    }
    OK(rounds < 40 || (seen_first && seen_radix && seen_table), "not every instruction was used: %llu %llu %llu", (unsigned long long)seen_first, (unsigned long long)seen_radix, (unsigned long long)seen_table);
    remove(p);
    printf("first: %llu checks, %llu failed; %llu programs with new numbers, %llu with digits, %llu tables as digits, %llu damaged files, values read from %llu of them\n", (unsigned long long)checks, (unsigned long long)failed,
           (unsigned long long)seen_first, (unsigned long long)seen_radix, (unsigned long long)seen_table, (unsigned long long)damaged, (unsigned long long)decoded);
    for (int k = 0; k < 3; k++) free(made[k]);
    return failed != 0;
}
