/* The libFuzzer harnesses of version 5, one per define; checksums are off in these builds (FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION), so that changed bytes
 * reach the decoders.
 *   -DFUZZ_READ   the reader on arbitrary bytes ("KERN" inputs go straight to the decoders for differences)
 *   -DFUZZ_PATCH  the patch store decoder. Input: u8 element code, u8 element size, then a "VPS2" store
 *   -DFUZZ_CROSS  both readers (vcol.c and the independent checker check.c) on the same bytes: they must both refuse, or both give the same
 *                 everything (src/tests/cross.c compares). A disagreement aborts, so the input is kept
 *   -DFUZZ_SAFE   files from others (make fuzz-safe): the reader in Rust, the library and the checker must give one verdict. Every second input gets its
 *                 checksums and hashes made right first, so that changed numbers and values reach the rules. No panic in Rust, no control character in a
 *                 message, no more memory than 32 times the file. What is accepted must give the same values whole and in parts
 *   -DFUZZ_ROWS   what open does with a file: every column as values (dates, documents, addresses, pictures), as text, searches, change history, verify
 *   -DFUZZ_DB     a database file from others: opened, looked through, checked, read
 *   -DFUZZ_CMD    commands on a small database. First byte: '0' SQL, '3' documents (JSON), '4' keys (a line per command, words
 *                 between blanks), '5' BSON, '6' a CHECK rule. Inputs that name other files (COPY, IMPORT, EXPORT, VACUUM INTO) are left out
 *   -DFUZZ_DUMP   a dump of another database, first byte: its kind 0 .. 5, is taken in
 *   -DFUZZ_TREES  trees, graphs and state machines (SPEC 19.16 to 19.18): what the library accepts the checker must accept, and what the library refuses for its trees or graphs the checker must refuse
 *   -DFUZZ_FILES  a text with trees or graphs (SPEC 19.22), first byte: '0' GraphML, '1' node-link, '2' Matrix Market, '3' nested, '4' Newick, '5' NEXUS, and '6' '7' '8' the JSON of a tree, a graph, a
 *                 machine, 9 code, and 'a' pickle, 'b' marshal, 'c' Java, 'd' V8, 'e' gob. What a parser accepts must be written, be whole for the library and the checker, and come back the same through the JSON of its kind. First inputs: FILES_SEEDS=folder ./files 5
 *   -DFUZZ_LOOKUP the last byte: '0' a partition lookup file, '1' a version lookup file, '2' a sealed file, '3' an archive: opened, looked through, checked. First inputs:
 *                 FUZZ_LOOKUP_SEEDS=FOLDER ./fuzz_lookup -runs=1
 *   -DFUZZ_CARD   columns for a graphics card, one made of ordinary memory (src/tests/card.h): the same bytes as without it, or the same refusal, and nothing beside the blocks. First
 *                 inputs: card seeds FOLDER
 *   -DFUZZ_WEB    what a page in a browser may send (utils/socks/ws.c, pb.c). First byte: '0' the head of a request, '1' frames, '2' a message
 * All but the first three, FUZZ_TREES, FUZZ_WEB and FUZZ_CARD write small files into $TMPDIR (required: a folder in memory).
 * With -DFUZZ_REPLAY as well (any compiler, no libFuzzer) it is a program that replays files: ./replay FILE... */
#if defined(FUZZ_CARD) || defined(FUZZ_WEB)                                 /* the whole library, before any header of the system */
#include "../../backend/vcol.c"
#endif
#if defined(FUZZ_CARD)
#include "../card.h"
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(FUZZ_CROSS)
#define V5_CROSS_NO_MAIN
#include "../cross.c"
#elif defined(FUZZ_SAFE)
#define SAFE_NO_MAIN
#pragma GCC diagnostic ignored "-Wunused-function"
#include "../safe.c"
#elif !defined(FUZZ_CARD) && !defined(FUZZ_WEB)
#include "../../backend/vcol.h"
#include "../../backend/utils/statemachine/statemachine.h"
#include "../../backend/utils/graphs/code.h"
#include "../../backend/utils/checks/check.h"
#endif

#if defined(FUZZ_PATCH)
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    if (n < 2) return 0;
    uint32_t es = d[1];
    Vps *s = vps_open(d + 2, n - 2, d[0], es, 1u << 22);
    if (!s) return 0;
    uint64_t shapes[][4] = {{1, 16, 16, 1}, {1, 7, 9, 3}, {2, 40, 33, 1}, {1, 300, 1, 2}};
    for (int k = 0; k < 4; k++) {
        uint64_t *g = shapes[k], bytes = g[0] * g[1] * g[2] * g[3] * es;
        uint8_t *out = (uint8_t *)malloc(bytes);
        if (!out) abort();
        for (uint64_t ref = 0; ref < 4; ref++) vps_read(s, ref, g[0], g[1], g[2], g[3], out);
        free(out);
    }
    vps_close(s);
    return 0;
}

#elif defined(FUZZ_CARD)
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    char a[300], b[300];
    fake_on();
    setenv("VCOL_UNTESTED", "vulkan", 1);
    W5Vulkan own; W5Vk *vk = NULL; uint64_t stage = 0;     /* every second length as a Vulkan device */
    V5File *f = v5_open_buf(d, n, 2, a, sizeof a);
    if (!f) return 0;
    if (n % 2) { stage = late_stage(&own, 1 << 17); if (!(vk = w5vk_open(&own, b, sizeof b))) abort(); }
    for (uint32_t i = 0; i < f->nc && i < 16; i++) {
        const V5Col *c = &f->cols[i].c;
        const uint64_t size = c->rows * c->width;
        if (!c->parts || !c->width || !c->rows || c->width > 1 << 20 || c->rows > 1 << 21 || size > 4 << 20) continue;
        const uint64_t start = 0, work = n % 3 ? 5 << 20 : 30000;
        uint8_t *want = (uint8_t *)malloc(size);
        GpuCard card;
        const uint64_t at[3] = {fake_take(size, 0), 0, fake_take(work, 0)}, room[3] = {size, 0, work};
        const W5VkBuffer block[3] = {{at[0], at[0], size}, {0, 0, 0}, {at[2], at[2], work}};
        if (!want || gpu_open(&card, vk, block, at, room, b, sizeof b) || gpu_ready(&card, b, sizeof b)) abort();
        const int x = v5_read(f, i, &start, &c->rows, 1, want, size, a, sizeof a), y = card_col(f, i, 0, c->rows, at[0], &card, at[2], work, b, sizeof b), z = gpu_wait(&card, a, sizeof a);
        if (z || !x != !y || (!x && memcmp(want, (void *)(uintptr_t)at[0], size))) { fprintf(stderr, "column %u: %s / %s\n", i, x ? a : "read", y ? b : "read"); abort(); }
        gpu_close(&card); fake_give(at[0]); fake_give(at[2]); free(want);
    }
    if (vk) { w5vk_close(vk); fake_give(stage); if (late_objects) abort(); }
    v5_close(f);
    return 0;
}

#elif defined(FUZZ_FILES)
#include <unistd.h>
#include "../../backend/utils/graphs/graph.h"
#include "../../backend/utils/graphs/code.h"
static char path[600], again[620], e[400];
static void wrong(const char *what) { fprintf(stderr, "%s: %s\n", what, e); abort(); }
/* columns -> the file at to, whole for both readers, and its text in format */
static int bring(const char *to, W5In *in, uint32_t n, int format, uint8_t **text, uint64_t *size) {
    W5Write w = {.level = 1, .threads = 1, .read_speed = 100, .partition_rows = 1u << 20}; char *notes = NULL; const W5FileOpt o = {0};
    remove(to);
    if (w5_write(to, in, n, &w, e, sizeof e)) { if (getenv("FUZZ_SAY")) fprintf(stderr, "not written: %s\n", e); return -1; }
    W5R *r = w5r_open(to, 0, 0, 2, e, sizeof e);
    if (!r || w5r_verify(r, e, sizeof e)) wrong("the library refuses its own file");
    w5r_close(r);
    V5cFile *f = v5c_open(to, 0, 0, 2 | V5C_KNOWS, e, sizeof e);
    if (!f || v5c_verify(f, e, sizeof e) || v5c_trees(f, e, sizeof e) < 0) wrong("the checker refuses it");
    v5c_close(f);
    W5Many *s = w5set_open(to, 2, e, sizeof e);
    if (!s) wrong("it does not open");
    W5Val v;
    if (w5set_values(s, 0, 0, w5set_rows(s), &v, e, sizeof e)) wrong("its values are not read");
    const int large = v.ends && v.rows && v.ends[v.rows - 1] > 1u << 20;      /* a matrix of a million empty rows is a file of 75 bytes: right, but slow in this build */
    w5v_free(&v);
    if (large) { w5set_close(s); return -1; }
    for (int k = W5FILE_GRAPHML; k <= W5FILE_PARENTS; k++) {
        uint8_t *t = NULL; uint64_t z = 0;
        const int bad = w5_graph_print(k, s, 0, 0, w5set_rows(s), &o, &t, &z, &notes, e, sizeof e);
        free(notes); notes = NULL;
        if (k == format) { if (bad) { w5set_close(s); return -1; } *text = t; *size = z; } else free(t);
    }
    if (w5set_col_dtype(s, 0) == W5T_CODE) for (int k = 0; k < 2; k++) {
        WJBuf b = {NULL, 0, 0};
        if (w5c_print(s, 0, 0, NULL, k, &b, e, sizeof e)) wrong("its code is not listed");
        for (uint64_t q = 0; q < b.n; q++) if ((b.p[q] < 32 && b.p[q] != '\n') || b.p[q] > 126) wrong("a listing with a byte that is not plain");
        free(b.p);
    }
    w5set_close(s);
    return 0;
}
/* the same bytes in another order: a field that only some rows name ("vcol:.." of a foreign file) can change its place once, the values stay */
static int only_moved(const uint8_t *a, uint64_t na, const uint8_t *b, uint64_t nb) {
    int64_t many[256] = {0};
    if (na != nb) return 0;
    for (uint64_t k = 0; k < na; k++) { many[a[k]]++; many[b[k]]--; }
    for (int k = 0; k < 256; k++) if (many[k]) return 0;
    return 1;
}
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    if (n < 2 || d[0] < '0' || (d[0] > '9' && d[0] < 'a') || d[0] > 'e') return 0;
    const char *t = getenv("TMPDIR");
    if (!t || !*t) { fprintf(stderr, "TMPDIR must be set\n"); abort(); }
    if (!path[0]) { snprintf(path, sizeof path, "%s/fuzz_files_%d.vcol", t, (int)getpid()); snprintf(again, sizeof again, "%s.2", path); v9_set_default_limit(64u << 20); }
    W5In in[3]; W5Keep k = {0}, k2 = {0}; uint32_t m = 1; const W5FileOpt o = {0}; char *notes = NULL;
    uint8_t *a = NULL, *b = NULL; uint64_t na = 0, nb = 0; int bad;
    memset(in, 0, sizeof in);
    if (d[0] < '6') bad = w5_graph_parse(d[0] - '0' + 1, d + 1, n - 1, &o, in, &m, &k, &notes, e, sizeof e);
    else if (d[0] >= 'a') bad = w5_graph_parse(d[0] - 'a' + W5FILE_PICKLE, d + 1, n - 1, &o, in, &m, &k, &notes, e, sizeof e);
    else {
        static const int kinds[] = {W5I_TREE, W5I_GRAPH, W5I_MACHINE, W5I_CODE};
        const uint64_t end = n - 1;
        const W5In x = {.name = (const uint8_t *)"t", .name_len = 1, .kind = W5I_TEXT, .rows = 1, .bytes = d + 1, .ends = &end};
        bad = w5_nested_json(&x, kinds[d[0] - '6'], NULL, 0, in, &k, e, sizeof e);
        in[0].name = x.name; in[0].name_len = 1;
    }
    free(notes); notes = NULL;
    const int f = d[0] >= '8' ? 0 : in[0].kind == W5I_TREE ? W5FILE_NESTED : W5FILE_NODELINK;
    if (!bad && !bring(path, in, m, f, &a, &na) && f && na) {
        if (w5_graph_parse(f, a, na, &o, in, &m, &k2, &notes, e, sizeof e)) { fprintf(stderr, "%.*s\n", (int)na, (char *)a); wrong("its own text is refused"); }
        if (bring(again, in, m, f, &b, &nb)) wrong("its own text is not written");
        if (only_moved(a, na, b, nb) && memcmp(a, b, na)) {                /* then the third text is the second */
            free(a); a = b; na = nb; b = NULL; free(notes); notes = NULL;
            if (w5_graph_parse(f, a, na, &o, in, &m, &k2, &notes, e, sizeof e) || bring(again, in, m, f, &b, &nb)) wrong("its second text is refused");
        }
        if (na != nb || memcmp(a, b, na)) { fprintf(stderr, "%.*s\nand\n%.*s\n", (int)na, (char *)a, (int)nb, (char *)b); wrong("the second time it is another"); }
    }
    free(notes); free(a); free(b); w5b_keep_free(&k); w5b_keep_free(&k2); remove(path); remove(again);
    return 0;
}

#elif defined(FUZZ_TREES)
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    char a[300] = "", b[300] = "";
    v9_set_default_limit(64u << 20);
    W5R *r = w5r_open_buf(d, n, 2, a, sizeof a);
    int x = r && !w5r_verify(r, a, sizeof a), y;
    if (!x && !strstr(a, "tree") && !strstr(a, "graph") && !strstr(a, "machine") && !strstr(a, "code") && !strstr(a, "runs") && !strstr(a, "index of ids") && !strstr(a, "a text column with")) { if (r) w5r_close(r); return 0; }    /* refused for something else: FUZZ_READ and FUZZ_CROSS look at that */
    V5cFile *f = v5c_open_buf(d, n, 2 | V5C_KNOWS, b, sizeof b);
    y = f && !v5c_verify(f, b, sizeof b) && v5c_trees(f, b, sizeof b) >= 0;
    if (f) v5c_close(f);
    if (x != y && !strstr(a, "larger than the limit")) { fprintf(stderr, "library: %s, checker: %s\n", x ? "accepts" : a, y ? "accepts" : b); abort(); }
    for (uint32_t k = 0; x && k < w5r_ncols(r); k++) {
        W5Tree t; W5Val v;
        if (w5r_dtype(r, k) == W5T_MACHINE) {
            W5Machine m;
            if (w5sm_read(r, k, 0, w5r_rows(r), &m, a, sizeof a)) continue;
            for (uint64_t q = 0; q < m.rows && q < 4; q++) {
                const uint64_t n = m.ends[W5SM_STATES][q] - (q ? m.ends[W5SM_STATES][q - 1] : 0), t = m.ends[W5SM_TRANSITIONS][q] - (q ? m.ends[W5SM_TRANSITIONS][q - 1] : 0);
                uint8_t *x = malloc(n + 1), *y = malloc(t + 1);
                w5sm_doubts(&m, q, x, y); free(x); free(y);
                for (int64_t s = 0; s < 6; s++) for (int on = 0; on < 4; on++) {
                    W5MachineGot got = {.on = on, .event = s & 1, .value = "1", .value_len = 1, .waited = 1000};
                    W5MachineStep to;
                    for (int64_t z = -1, turns = 0; turns < 8 && (z = w5sm_next(&m, q, s, &got, z)) >= 0; turns++) w5sm_go(&m, q, z, s, -1, 0, &to, a, sizeof a);
                }
            }
            w5sm_free(&m);
            continue;
        }
        if (w5r_dtype(r, k) == W5T_CODE) {
            W5Code c;
            if (!w5c_read(r, k, 0, w5r_rows(r), &c, a, sizeof a)) w5c_free(&c);
            if (!w5r_values(r, k, 0, w5r_rows(r), &v, a, sizeof a)) w5v_free(&v);
            continue;
        }
        if (w5r_dtype(r, k) != W5T_TREE && w5r_dtype(r, k) != W5T_GRAPH) continue;
        if (!w5r_values(r, k, 0, w5r_rows(r), &v, a, sizeof a)) w5v_free(&v);
        if (w5r_dtype(r, k) == W5T_GRAPH) {
            for (uint64_t q = 0; q < w5r_rows(r) && q < 4; q++) for (uint64_t v = 0; v < 6; v++) for (int in = 0; in < 2; in++) {
                uint64_t *e, *o, c;
                if (!w5g_near(r, k, q, v, in, &e, &o, &c, a, sizeof a)) { free(e); free(o); }
                uint8_t *side;
                if (in && !w5g_touching(r, k, q, v, &e, &side, &c, a, sizeof a)) { free(e); free(side); }
            }
            continue;
        }
        if (w5t_read(r, k, 0, w5r_rows(r), 1, &t, a, sizeof a)) continue;
        for (uint64_t q = 0; q < t.rows && q < 20; q++) for (uint64_t i = 0; i < t.ends[q] - (q ? t.ends[q - 1] : 0) && i < 20; i++) { uint64_t c[4]; w5t_children(&t, q, i, c, 4); w5t_subtree(&t, q, i); }
        w5t_free(&t);
    }
    if (r) w5r_close(r);
    return 0;
}

#elif defined(FUZZ_CROSS)
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    Cross x = {"input", 0, 0};
    rnd_state = 88172645463325252ull;
    cross_one(&x, NULL, d, n);
    if (x.bad) abort();
    return 0;
}

#elif defined(FUZZ_SAFE)
#ifndef FUZZ_REPLAY                                                     /* how much memory a file from others makes the reader take */
#include <sanitizer/allocator_interface.h>
#include <stdatomic.h>
static _Atomic int64_t held, most;
static void took(const volatile void *p, size_t n) { (void)p; int64_t h = atomic_fetch_add(&held, (int64_t)n) + (int64_t)n, m = atomic_load(&most); while (h > m && !atomic_compare_exchange_weak(&most, &m, h)); }
static void gave(const volatile void *p) { if (p) atomic_fetch_sub(&held, (int64_t)__sanitizer_get_allocated_size((const void *)p)); }
#endif
static void bug(const char *what, const char *more) { fprintf(stderr, "%s: %s\n", what, more); abort(); }
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    char e[300] = "", c[300] = "", r[300] = "";
    if (n < 2) return 0;
    int fix = d[n - 1] & 1; n--;                                        /* the last byte is a switch */
    uint8_t *b = (uint8_t *)malloc(n), *own = (uint8_t *)malloc(n);
    if (!b || !own) abort();
    memcpy(b, d, n);
    if (fix && n >= 552) { crcs(b, n); rehash(b, n); reseal(b, n); }
    memcpy(own, b, n);
    /* the reader in Rust alone: never a panic, the verdict of the checker, and no more memory than the file is worth */
#ifndef FUZZ_REPLAY
    static int hooked;
    if (!hooked) { hooked = 1; __sanitizer_install_malloc_and_free_hooks(took, gave); }
    int64_t before = atomic_load(&held); atomic_store(&most, before);
#endif
    VcolSafeOpt q = {.hasher = NULL}; static VcolSafeFound found;
    int good = vcol_safe_check(b, n, &q, &found, r, sizeof r) == 0;
#ifndef FUZZ_REPLAY
    int64_t top = atomic_load(&most) - before;
    if (top > 32 * (int64_t)n + (1 << 20)) { snprintf(e, sizeof e, "%lld bytes for a file of %zu", (long long)top, n); bug("too much memory", e); }
#endif
    if (strstr(r, "the check itself failed")) bug("a panic in the reader in Rust", r);
    if (good != check_says(b, n, 0, c) && strncmp(r, "limit: ", 7)) bug(good ? "Rust accepts, the checker does not" : "the checker accepts, Rust does not", good ? c : r);
    for (const char *t = r; *t; t++) if ((uint8_t)*t < 32 || *t == 127) bug("a control character in a message", r);
    W5Many *s = w5set_open_safe_buf(own, n, NULL, e, sizeof e);
    if (good != (s != NULL)) bug("the library has another verdict", good ? e : r);
    if (s) {
        if (w5set_rows(s) < 1u << 16 && w5set_ncols(s) < 200) {
            if (!tmp[0]) { if (!getenv("TMPDIR")) abort(); snprintf(tmp, sizeof tmp, "%s/fuzz_safe_%d.vcol", getenv("TMPDIR"), v9_getpid()); }
            spit(tmp, b, n);
            W5SafeOpt o = {.parts = 1};
            W5Many *p = w5set_open_safe(tmp, &o, NULL, e, sizeof e);
            int k = p ? same(s, p, 0, w5set_rows(s), e) : 0;
            if (k != 1) { fprintf(stderr, "in parts it is not the same (%d): %s\n", k, e); abort(); }
            w5set_close(p);
        }
        w5set_close(s);
    } else {                                                            /* refused: in parts it may open, but every read must end in an answer or a clean refusal */
        if (!tmp[0]) { if (!getenv("TMPDIR")) abort(); snprintf(tmp, sizeof tmp, "%s/fuzz_safe_%d.vcol", getenv("TMPDIR"), v9_getpid()); }
        spit(tmp, b, n);
        VcolSafeParts *p = vcol_safe_parts_open(tmp, &q, &found, e, sizeof e);
        if (strstr(e, "the check itself failed")) bug("a panic in the reader in Rust, in parts", e);
        if (p) {
            uint8_t *all = (uint8_t *)malloc(4097);
            for (uint64_t at = 0; at < found.image; at += 4096) {
                uint64_t l = found.image - at < 4096 ? found.image - at : 4096;
                e[0] = 0;
                if (!vcol_safe_parts_read(p, all, l, at, e, sizeof e) && memcmp(all, b + at, l)) bug("other bytes than those of the file", "");
                if (strstr(e, "the check itself failed")) bug("a panic in the reader in Rust, in parts", e);
            }
            free(all); vcol_safe_parts_close(p);
        }
    }
    free(b);
    return 0;
}

#elif defined(FUZZ_ROWS)
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    static char path[600];
    char e[300];
    if (!path[0]) { if (!getenv("TMPDIR")) abort(); snprintf(path, sizeof path, "%s/fuzz_rows_%d.vcol", getenv("TMPDIR"), v9_getpid()); }
    v9_set_default_limit(1 << 24); v9_set_thread_limit(1);
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(d, 1, n, f) != n || fclose(f)) abort();
    for (int was = 0; was < 2; was++) {
        W5Many *s = was ? w5set_open_at(path, 2, 1, e, sizeof e) : w5set_open(path, 2, e, sizeof e);
        if (!s) continue;
        uint64_t rows = w5set_rows(s), *hit, nh, ids[4];
        uint32_t nc = w5set_ncols(s) < 24 ? w5set_ncols(s) : 24;
        if (rows <= 1 << 16) for (uint32_t i = 0; i < nc; i++) {
            W5Val v;
            for (int part = 0; part < 2; part++) {
                uint64_t from = part ? rows / 2 : 0, take = part ? (rows - from < 3 ? rows - from : 3) : rows;
                if (w5set_values(s, i, from, take, &v, e, sizeof e)) continue;
                WJBuf o = {0};
                for (uint64_t r = 0; r < v.rows && r < 300 && o.n < 1 << 20; r++) (void)w5v_json(&v, r, 0, &o);
                free(o.p); w5v_free(&v);
            }
            WJBuf y = {0};
            if (rows) (void)w5set_raw_yaml(s, i, rows - 1, &y, e, sizeof e);
            free(y.p);
#define TRY(call) do { hit = NULL; nh = 0; if (!(call)) free(hit); } while (0)
            TRY(w5set_find(s, i, (const uint8_t *)"2", 1, (const uint8_t *)"3", 1, &hit, &nh, e, sizeof e));
            TRY(w5set_find(s, i, (const uint8_t *)"2024-02-29", 10, (const uint8_t *)"2024-02-29", 10, &hit, &nh, e, sizeof e));
            TRY(w5set_doc_find(s, i, "a", (const uint8_t *)"1", 1, (const uint8_t *)"1", 1, &hit, &nh, e, sizeof e));
            TRY(w5set_url_find_domain(s, i, "example", "com", &hit, &nh, e, sizeof e));
            TRY(w5set_phone_find_cc(s, i, "1", &hit, &nh, e, sizeof e));
        }
        (void)w5set_row_ids(s, 0, rows < 4 ? rows : 4, ids, e, sizeof e);
        if (rows <= 1 << 16) (void)w5set_verify(s, e, sizeof e);
        w5set_close(s);
    }
    remove(path);
    return 0;
}

#elif defined(FUZZ_DB) || defined(FUZZ_CMD) || defined(FUZZ_DUMP) || defined(FUZZ_LOOKUP)
#include "../../backend/utils/utils.h"
#include "../../backend/db/db.h"
#include "../../backend/db/sql/sql.h"
#include "../../backend/db/nosql/nosql.h"
#include "../../backend/utils/checks/check.h"
#define wjb_free(b) free((b)->p)
static char path[600];
static void name_it(void) {
    const char *t = getenv("TMPDIR");
    if (!t || !*t) { fprintf(stderr, "TMPDIR must be set\n"); abort(); }
    if (!path[0]) snprintf(path, sizeof path, "%s/fuzz_db_%d.vcol", t, v9_getpid());
}
static void put(const char *p, const uint8_t *b, size_t n) { FILE *f = fopen(p, "wb"); if (!f || fwrite(b, 1, n, f) != n || fclose(f)) abort(); }
static void clean(void) {
    static const char *const more[] = {"", ".wal", ".lock", ".shm", ".idx", ".dump"};
    char p[640];
    for (int k = 0; k < 6; k++) { snprintf(p, sizeof p, "%s%s", path, more[k]); remove(p); }
}
#endif
#if defined(FUZZ_SAFE) || defined(FUZZ_ROWS) || defined(FUZZ_PATCH) || defined(FUZZ_CROSS) || defined(FUZZ_TREES) || defined(FUZZ_FILES) || defined(FUZZ_CARD)
#elif defined(FUZZ_DB)
static void look(char kind) {
    char e[300]; Vdb *d = NULL; VdbOpt o = {.wait_ms = 1, .read_only = kind & 1};
    if (vdb_open(path, &o, &d, e, sizeof e)) return;
    WJBuf w = {0}, r = {0}; VdbResult *q = NULL;
    vdb_limits(d, 32u << 20, NULL);
    (void)vdb_db_list(d, &w, e, sizeof e); (void)vdb_state(d, &r, e, sizeof e);
    static const char *const names[] = {"t", "u", "docs", "h"};
    (void)vdb_use(d, "d", e, sizeof e);
    for (int k = 0; k < 4; k++) {
        VdbBlock b = {0}; char sql[80];
        if (!vdb_block(d, names[k], &b, e, sizeof e)) vdb_block_free(&b);
        r.n = 0; (void)vdb_verify(d, names[k], &r, e, sizeof e);
        snprintf(sql, sizeof sql, "SELECT * FROM %s ORDER BY 1 LIMIT 50", names[k]);
        if (!vdb_query(d, sql, NULL, 0, &q, e, sizeof e)) { uint64_t n = vdb_result_rows(q); for (uint64_t i = 0; i < n; i++) (void)vdb_result_cell(q, i, 0); vdb_result_free(q); }
        q = NULL;
    }
    if (!(kind & 1)) (void)vdb_exec(d, "DELETE FROM t WHERE a = 1", NULL, 0, NULL, &q, e, sizeof e);
    vdb_result_free(q); wjb_free(&w); wjb_free(&r);
    (void)vdb_close(d, e, sizeof e);
}
/* a file of segments: its list, the bounds, searches over them, the chain, one more segment behind it, a repair */
static void parts(char kind) {
    char e[300], st[100]; uint64_t cut, rows; W5Trailer t; W5State now;
    if (!w5box_trailer(path, &t, e, sizeof e)) w5box_trailer_free(&t);
    W5Many *s = w5set_open(path, 2, e, sizeof e);
    if (s) {
        static const char *const from[] = {"0", "100", "1700000000000000", "-5"}, *const to[] = {"0", "9000", "1700000001000000", "1e300"};
        for (uint32_t c = 0; c < 8; c++) for (int k = 0; k < 4; k++) { uint64_t *at = NULL, hits = 0; if (!w5set_find(s, c, (const uint8_t *)from[k], strlen(from[k]), (const uint8_t *)to[k], strlen(to[k]), &at, &hits, e, sizeof e)) free(at); }
        (void)w5set_verify(s, e, sizeof e); w5set_close(s);
    }
    (void)w5box_verify_chain(path, NULL, NULL, &rows, e, sizeof e);
    if ((kind & 2) && !w5box_state(path, &now, e, sizeof e)) {
        int64_t x[3] = {1, 2, 3}; W5In in = {.name = (const uint8_t *)"id", .name_len = 2, .rows = 3, .values = x, .kind = W5I_NUMBERS, .nk = 'i', .nw = 8}; W5Write w; w5_write_defaults(&w); w.level = 1; w.threads = 1;
        free(now.seg); (void)w5_append(path, &in, 1, &w, NULL, e, sizeof e);
    }
    (void)w5box_repair(path, 1, NULL, st, sizeof st, &cut, e, sizeof e);
}
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    char e[300];
    if (n < 2) return 0;
    name_it(); v9_set_default_limit(1 << 24); clean(); put(path, d, n - 1);
    look((char)d[n - 1]);
    if (vdb_is(path) == 1) (void)v5c_db_verify(path, e, sizeof e);
    if (w5box_is(path) == 1) parts((char)d[n - 1]);
    clean();
    return 0;
}

#elif defined(FUZZ_CMD)
static uint8_t *start_; static size_t start_n;
static void run(Vdb *d, const char *sql) {
    char e[300]; const char *rest = sql;
    for (int k = 0; k < 20 && rest && *rest; k++) {
        VdbResult *q = NULL; const char *was = rest;
        if (vdb_exec(d, rest, NULL, 0, &rest, &q, e, sizeof e)) return;
        if (q) { uint64_t n = vdb_result_rows(q); for (uint64_t i = 0; i < n && i < 100; i++) (void)vdb_result_cell(q, i, 0); }
        vdb_result_free(q);
        if (rest == was) return;
    }
}
static int has(const char *s, const char *w) { size_t n = strlen(w); for (; *s; s++) { size_t k = 0; while (k < n && (s[k] | 32) == w[k]) k++; if (k == n) return 1; } return 0; }
int LLVMFuzzerTestOneInput(const uint8_t *in, size_t n) {
    char e[300]; Vdb *d = NULL; VdbOpt o = {.wait_ms = 1}; WJBuf w = {0};
    if (n < 2 || n > 4096) return 0;
    char *s = (char *)malloc(n);
    if (!s) abort();
    memcpy(s, in + 1, n - 1); s[n - 1] = 0;
    if (in[0] == '5') { if (!vdb_bson_to_json(s, n - 1, &w, e, sizeof e)) { WJBuf b = {0}; (void)vdb_json_to_bson((const char *)w.p, w.n, &b, e, sizeof e); wjb_free(&b); } goto out; }
    if (in[0] == '6') { uint32_t np; (void)vdb_sql_check(s, &np, e, sizeof e); for (int k = VDB_POSTGRES; k <= VDB_SQLITE; k++) { w.n = 0; if (!vdb_sql_to_test(s, k, &w, e, sizeof e)) { WJBuf b = {0}; wjb_put(&w, "", 1); (void)vdb_test_to_sql((const char *)w.p, k, &b, e, sizeof e); wjb_free(&b); } } goto out; }
    if ((in[0] != '0' && in[0] != '3' && in[0] != '4') || has(s, "copy") || has(s, "import") || has(s, "export") || has(s, "vacuum") || has(s, "\\u")) goto out;
    name_it();
    if (!start_) {
        static const char *const make[] = {"CREATE TABLE t (a INTEGER PRIMARY KEY, b TEXT, c DOUBLE PRECISION, d DATE)", "CREATE TABLE u (a INTEGER, j TEXT, n NUMERIC(8,2))",
            "INSERT INTO t VALUES (1, 'one', 1.5, '2020-01-02'), (2, NULL, -3, NULL), (3, 'three', 0, '1999-12-31')", "INSERT INTO u VALUES (1, '{\"x\": [1, 2]}', 3.25), (3, 'z', NULL)"};
        clean();
        if (vdb_init(path, "d", e, sizeof e) || vdb_open(path, &o, &d, e, sizeof e)) { fprintf(stderr, "%s\n", e); abort(); }
        for (int k = 0; k < 4; k++) { VdbResult *q = NULL; if (vdb_exec(d, make[k], NULL, 0, NULL, &q, e, sizeof e)) { fprintf(stderr, "%s\n", e); abort(); } vdb_result_free(q); }
        static const char ins[] = "{\"insert\": \"docs\", \"documents\": [{\"_id\": 1, \"x\": {\"y\": [1, 2, 3]}}, {\"_id\": 2, \"x\": \"s\"}], \"$db\": \"d\"}";
        if (vdb_doc(d, ins, sizeof ins - 1, &w, e, sizeof e)) { fprintf(stderr, "%s\n", e); abort(); }
        w.n = 0;
        if (vdb_close(d, e, sizeof e)) abort();
        d = NULL;
        FILE *f = fopen(path, "rb"); if (!f) abort();
        fseek(f, 0, SEEK_END); start_n = (size_t)ftell(f); rewind(f); start_ = (uint8_t *)malloc(start_n); if (!start_ || fread(start_, 1, start_n, f) != start_n) abort();
        fclose(f);
        if (getenv("FUZZ_DB_SEED")) put(getenv("FUZZ_DB_SEED"), start_, start_n);      /* a first input for -DFUZZ_DB: its checksums are those of this build */
    }
    clean(); put(path, start_, start_n);
    if (vdb_open(path, &o, &d, e, sizeof e)) { fprintf(stderr, "%s\n", e); abort(); }
    vdb_limits(d, 32u << 20, NULL);
    if (in[0] < '3') run(d, s);
    else if (in[0] == '3') (void)vdb_doc(d, s, n - 1, &w, e, sizeof e);
    else {
        VdbKeys *r = NULL; VdbKeyOpt ro = {0};
        if (!vdb_key_open(d, &ro, &r, e, sizeof e)) {
            VdbKeyConn *c = vdb_key_connect(r);
            for (char *l = s, *end; c && *l; l = end) {
                const char *v[32]; uint64_t len[32]; uint32_t k = 0; end = l + strcspn(l, "\n"); int more = *end != 0; *end = 0;
                for (char *x = l; *x && k < 32;) { while (*x == ' ') x++; if (!*x) break; v[k] = x; len[k] = strcspn(x, " "); x += len[k]; k++; if (*x) *x++ = 0; }
                w.n = 0; if (k) (void)vdb_key(c, k, v, len, &w, e, sizeof e);
                end += more;
            }
            if (c) vdb_key_leave(c);
            if (vdb_key_close(r, e, sizeof e)) vdb_key_abandon(r);
        }
    }
    (void)vdb_close(d, e, sizeof e);
    clean();
out:
    wjb_free(&w); free(s);
    return 0;
}

#elif defined(FUZZ_LOOKUP)
#include <sys/stat.h>
#include "../../backend/utils/partitions/partitions.h"
#include "../../backend/utils/versioning/versioning.h"
#include "../../backend/utils/versioning/lookups/lookups.h"
#include "../../backend/utils/seal/seal.h"
#include "../../backend/utils/archive/archive.h"
#include "../companion.h"
#define MUST(x) do { if (x) { fprintf(stderr, "line %d: %s\n", __LINE__, e); abort(); } } while (0)
static void table_at(const char *p, uint64_t rows) {
    static int64_t id[300], x[300]; char e[300]; W5Write w;
    for (int k = 0; k < 300; k++) { id[k] = k; x[k] = k * 7 % 31; }
    const W5In in[2] = {{.name = (const uint8_t *)"id", .name_len = 2, .rows = rows, .values = id, .kind = W5I_NUMBERS, .nk = 'i', .nw = 8}, {.name = (const uint8_t *)"x", .name_len = 1, .rows = rows, .values = x, .kind = W5I_NUMBERS, .nk = 'i', .nw = 8}};
    w5_write_defaults(&w); MUST(w5_write(p, in, 2, &w, e, sizeof e));
}
static void seed(const char *dir, const char *from, const char *as, char kind) {
    char to[900]; FILE *o; size_t n; uint8_t *b = co_slurp(from, &n);      /* beside the data or in the Config.vcol of the folder */
    snprintf(to, sizeof to, "%s/%s", dir, as);
    if (!b || !(o = fopen(to, "wb"))) { perror(from); abort(); }
    fwrite(b, 1, n, o); free(b); putc(kind, o); if (fclose(o)) abort();
}
static void seeds(const char *dir) {
    char w[640], p[900], q[900], e[300]; uint32_t t; uint64_t ver;
    snprintf(w, sizeof w, "%s.seeds", path); if (v9_mkdir(w)) { perror(w); abort(); }
#define AT(b, n) (snprintf(b, sizeof b, "%s/%s", w, n), b)
    for (int k = 0; k < 3; k++) {                                     /* sets, cut in three ways, the first one also with a longer log */
        const int how = k == 1 ? VPT_ROWS_SHUFFLED : k ? VPT_ROWS_MAP : VPT_ROWS_EVEN;
        static int64_t id[300]; static uint32_t owner[300]; char as[40]; for (int z = 0; z < 300; z++) { id[z] = z; owner[z] = (uint32_t)z % 3; }
        const W5In in[2] = {{.name = (const uint8_t *)"id", .name_len = 2, .rows = 300, .values = id, .kind = W5I_NUMBERS, .nk = 'i', .nw = 8}, {.name = (const uint8_t *)"y", .name_len = 1, .rows = 300, .values = id, .kind = W5I_NUMBERS, .nk = 'i', .nw = 8}};
        VptSet *s = NULL; VptCut cut = {0}; W5Write o; w5_write_defaults(&o);
        cut.rows = how; cut.cut = -1; cut.rows_per_file = 100; cut.files = 3; cut.owner = owner; cut.seed = 5;
        snprintf(as, sizeof as, "s%d.ptn.lku", how); AT(p, as);
        MUST(vpt_create(p, &(VptNew){.ecc = k == 1 ? 20 : 0}, &s, e, sizeof e)); MUST(vpt_write_table(s, "t", in, 2, &cut, &o, &t, e, sizeof e));
        seed(dir, p, as, '0'); if (!k) MUST(vpt_rotate(s, 0, e, sizeof e)); vpt_close(s); if (!k) seed(dir, p, "s1b", '0');
    }
    Vvr *v = NULL; char *work = NULL;
    AT(p, "v.vcol"); table_at(p, 50); MUST(vvr_init(p, &(VvrInit){.ecc = 0}, &v, e, sizeof e)); MUST(vvr_label(v, "one", 1, e, sizeof e)); MUST(vvr_branch(v, &(VvrBranch){.what = VVR_B_NEW, .name = "b"}, e, sizeof e));
    MUST(vvr_work(v, NULL, &work, e, sizeof e)); remove(work); table_at(work, 60); MUST(vvr_commit(v, &(VvrCommit){.note = "n"}, &ver, e, sizeof e)); free(work); vvr_close(v);
    seed(dir, AT(q, "v.ver.lku"), "v", '1');
    VslKey *k = NULL; MUST(vsl_key_password(&k, "password", e, sizeof e)); const VslKey *one[1] = {k};
    AT(p, "seal.vcol"); table_at(p, 200); MUST(vsl_seal(p, &(VslSeal){.keys = one, .nkeys = 1, .level = 1, .note = "note"}, e, sizeof e)); seed(dir, p, "seal1", '2');
    AT(p, "seal2.vcol"); table_at(p, 200); MUST(vsl_seal(p, &(VslSeal){.keys = one, .nkeys = 1, .level = 2}, e, sizeof e)); seed(dir, p, "seal2", '2'); vsl_key_free(k);
    AT(p, "in"); if (v9_mkdir(p)) abort();
    AT(p, "in/a.txt"); { FILE *f = fopen(p, "w"); if (!f) abort(); for (int z = 0; z < 60; z++) fprintf(f, "2026-12-%02d 10:%02d request %d took %d ms\n", z % 28 + 1, z, z * 77, z * z); fclose(f); }
    AT(p, "in/b.bin"); { FILE *f = fopen(p, "wb"); if (!f) abort(); for (int z = 0; z < 900; z++) putc(z * z % 251, f); fclose(f); }
    AT(p, "in"); AT(q, "a.vcol"); MUST(vac_create(p, q, &(VacPack){.threads = 1}, NULL, e, sizeof e)); seed(dir, q, "a", '3');
}
static int see(void *who, const VacEntry *x) { (void)x; return ++*(int *)who > 200; }
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    static const char *const ends[] = {".ptn.lku", ".ver.lku", ".vcol", ".vcol"};
    static int first = 1; char e[500], p[700];
    name_it();
    if (first) { first = 0; if (getenv("FUZZ_LOOKUP_SEEDS")) seeds(getenv("FUZZ_LOOKUP_SEEDS")); }
    if (n < 2 || d[n - 1] < '0' || d[n - 1] > '3') return 0;
    const int kind = d[n - 1] - '0';
    v9_set_default_limit(1 << 24);
    snprintf(p, sizeof p, "%s%s", path, ends[kind]); put(p, d, n - 1);
    if (kind == 0) {
        Plk *a = NULL; VptSet *s = NULL;
        if (!plk_open(p, 0, &a, e, sizeof e)) {
            for (uint32_t t = 0; t < 3; t++) for (uint64_t r = 0; r < 400; r += 57) for (uint32_t c = 0; c < 3; c++) { PlkAt at; if (plk_at(a, t, r, c, &at) == PLK_AT_MAP) (void)plk_at_map(a, &at, 1, 2, 3); }
            uint8_t key[64] = {0}; uint64_t file; (void)plk_find_key(a, key, &file); plk_close(a);
        }
        if (!vpt_open(p, 0, &s, e, sizeof e)) vpt_close(s);
    } else if (kind == 1) {
        Vvl *a = NULL; Vvr *v = NULL;
        if (!vvl_open(p, 0, &a, e, sizeof e)) { (void)vvl_counts_verify(a, e, sizeof e); (void)vvl_open_branch(a); (void)vvl_find_branch(a, "main", 4); (void)vvl_reaches(a, 2, 1, 1); vvl_close(a); }
        if (!vvr_open(p, &v, e, sizeof e)) { WJBuf o = {0}; (void)vvr_log(v, NULL, 20, 1, NULL, &o, e, sizeof e); o.n = 0; (void)vvr_branches(v, &o, e, sizeof e); o.n = 0; (void)vvr_labels(v, &o, e, sizeof e); wjb_free(&o); vvr_close(v); }
    } else if (kind == 2) {
        static VslKey *k; VslInfo i;
        if (!k && vsl_key_password(&k, "password", e, sizeof e)) abort();
        const VslKey *one[1] = {k};
        (void)vsl_info(p, &i, e, sizeof e); (void)vsl_check(p, &(VslOpen){.keys = one, .nkeys = 1, .argon_max_kib = 64}, &i, e, sizeof e);
    } else {
        Vac *a = NULL; const VacOpen o = {.threads = 1, .limits = {.total = 1 << 24, .file = 1 << 22, .files = 1000, .memory = 1 << 28}};
        if (!vac_open(p, &o, &a, e, sizeof e)) { int many = 0; VacReport r = {0}; (void)vac_list(a, "", 9, see, &many, e, sizeof e); (void)vac_test(a, NULL, NULL, &r, e, sizeof e); vac_report_free(&r); (void)vac_close(a, e, sizeof e); }
    }
    remove(p); clean();
    return 0;
}

#elif defined(FUZZ_WEB)
int LLVMFuzzerTestOneInput(const uint8_t *p, size_t n) {
    if (!n--) return 0;
    const int what = *p++;
    uint8_t *q = (uint8_t *)malloc(n + 1); if (n) memcpy(q, p, n);      /* a place of its own: one byte too far is seen */
    q = (uint8_t *)realloc(q, n ? n : 1);
    if (what == '0') {
        WskAsk a;
        if (!wsk_parse((const char *)q, n, &a)) for (const char *h = a.host; *h; h++) if (((uint8_t)*h < 32 && *h != '\t') || (uint8_t)*h > 126) abort();
    } else if (what == '1') {
        int fd[2]; static Wsk w; WJBuf o = {NULL, 0, 0};
        if (n > 65536 || socketpair(AF_UNIX, SOCK_STREAM, 0, fd)) { free(q); return 0; }
        vso_unblock(fd[0]); vso_unblock(fd[1]);
        memset(&w, 0, sizeof w); w.fd = fd[0]; pthread_mutex_init(&w.w, NULL);
        if (!vso_tcp_write(fd[1], q, n, 100)) {
            shutdown(fd[1], SHUT_WR);
            for (int k = 0; k < 10000; k++) { if (wsk_message(&w, &o, 32768, sys_mono_ms() + 100) != 1) break; if (o.n > 32768) abort(); o.n = 0; }
        }
        pthread_mutex_destroy(&w.w); close(fd[0]); close(fd[1]); free(o.p);
    } else {
        PbIn r = pb_in(q, n); VdbCell c;
        while (pb_next(&r)) if (r.w == 2) { PbIn in = pb_in(r.s, r.v); while (pb_next(&in)) {} if (!pb_cell(r.s, r.v, &c) && c.n && c.type >= VDB_T_DECIMAL) for (uint64_t k = 0; k < c.n; k++) *(volatile const char *)&c.p[k]; }
        (void)pb_cell(q, n, &c);
    }
    free(q);
    return 0;
}
#elif defined(FUZZ_DUMP)
int LLVMFuzzerTestOneInput(const uint8_t *in, size_t n) {
    char e[300], from[640]; WJBuf w = {0};
    if (n < 2) return 0;
    name_it(); clean(); snprintf(from, sizeof from, "%s.dump", path); put(from, in + 1, n - 1);
    VdbConvert o = {.kind = in[0] % 6, .max_value = 1 << 20, .max_tables = 100};
    (void)vdb_import(from, path, &o, &w, e, sizeof e);
    wjb_free(&w); clean();
    return 0;
}

#else
/* The decoders for differences alone: a whole file rarely lets a changed byte reach them. "KERN", which, length a, number b (u32 each), a bytes, the rest.
 * Everything is copied to blocks of its exact size, so that a read past an end is seen */
static void kernel(const uint8_t *d, size_t n) {
    uint32_t h[3];
    memcpy(h, d + 4, 12); d += 16; n -= 16;
    if (h[1] > n) return;
    size_t rest = n - h[1], size = h[0] == 0 ? 2 * (size_t)(h[2] & 0xFFFF) : rest;
    uint8_t *a = (uint8_t *)malloc(h[1] + 1u), *b = (uint8_t *)malloc(rest + !rest), *out = (uint8_t *)malloc(size + !size);
    if (a && b && out) {
        memcpy(a, d, h[1]); memcpy(b, d + h[1], rest);
        if (h[0] == 0) {
            V5Sizes t;
            if (!v5o_sizes_open(a, h[1], &t)) {
                (void)v5o_sizes(&t, b, rest, out, h[2] & 0xFFFF);
                v5o_sizes_close(&t);
            }
        } else if (h[0] == 1) (void)v5o_filter(out, b, rest, a, h[1], h[2]);
        else (void)v5o_green(b, rest, h[2]);
    }
    free(a); free(b); free(out);
}

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    char err[256];
    if (n >= 16 && !memcmp(d, "KERN", 4)) { kernel(d, n); return 0; }
    v9_set_default_limit(1 << 22);
    V5File *f = v5_open_buf(d, n, 2 | V5_KNOWS, err, sizeof err);
    if (!f) return 0;
    uint64_t info[8];
    v5_info(f, info);
    volatile uint8_t sum = 0;
    for (uint32_t k = 5; k < 7; k++) { uint64_t len; const uint8_t *p = v5_extra(f, k, &len); for (uint64_t i = 0; i < len; i++) sum ^= p[i]; }
    for (uint32_t i = 0; i < info[1]; i++) {
        V5Col c;
        v5_col(f, i, &c);
        uint64_t at[2] = {c.rows ? c.rows - 1 : 0, 0}, take[2] = {c.rows ? 1 : 0, c.rows > 5 ? 5 : c.rows}, size;
        if (!c.width || c.width > (1 << 20)) continue;
        size = (take[0] + take[1]) * c.width;
        uint8_t *out = (uint8_t *)malloc(size ? size : 1);
        if (out) (void)v5_read(f, i, at, take, 2, out, size, err, sizeof err);
        free(out);
        V5Part p;
        (void)v5_part(f, i, 0, &p, err, sizeof err);
    }
    for (uint32_t i = 0; i < info[1] && i < 64; i++) {            /* every column is tried as text: all of it, and a few rows */
        V5Col c; V5Text t;
        if (v5_col(f, i, &c)) continue;
        for (int k = 0; k < 2; k++) {
            uint64_t from = k ? c.rows / 2 : 0, n = k ? c.rows - from < 3 ? c.rows - from : 3 : c.rows;
            if (n > 1 << 20 || v5_text(f, i, from, n, k, &t, err, sizeof err)) continue;
            uint64_t size = v5_text_size(t.offsets, t.ids, t.valid, t.rows), *o = (uint64_t *)malloc(8 * t.rows + 8);
            uint8_t *d = size <= 1 << 24 ? (uint8_t *)malloc(size + 1) : NULL;
            if (o && d) v5_text_flat(t.offsets, t.data, t.ids, t.valid, t.rows, o, d);
            free(o); free(d); v5_text_free(&t);
        }
    }
    if (info[2] <= 64) (void)v5_verify(f, err, sizeof err);
    v5_close(f);
    return 0;
}
#endif

#if defined(FUZZ_REPLAY)
int main(int argc, char **argv) {
    for (int i = 1; i < argc; ++i) {
        FILE *f = fopen(argv[i], "rb");
        if (!f) { perror(argv[i]); return 2; }
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        uint8_t *b = (uint8_t *)malloc(n > 0 ? (size_t)n : 1);
        if (!b || (n > 0 && fread(b, 1, (size_t)n, f) != (size_t)n)) { fclose(f); free(b); return 2; }
        fclose(f);
        LLVMFuzzerTestOneInput(b, (size_t)n);
        free(b);
    }
    return 0;
}
#endif
