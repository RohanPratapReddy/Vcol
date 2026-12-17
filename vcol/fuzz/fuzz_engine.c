/* libFuzzer harness for the engine's own file parsing: the text manifest of a dataset directory, the segment files it names, and the lock file.
 *
 * Input: byte 0 selects the mode.
 *   even: bytes 1..2 = length M (little endian) of a MANIFEST-00000002.txt, then M bytes of manifest text, then the bytes of the one segment file the manifest
 *         may name (seg-367b565d88ff7932.vcol). The engine opens the dataset and runs a few queries; every answer is allowed except a crash or a sanitizer report.
 *   odd:  the rest is the content of a stale lock file; two lock attempts must return (acquired or timed out) without crashing.
 * Build: make fuzze9 (clang; checksums are skipped in this build only, so mutations of the segment reach the decoders). Scratch files go to $TMPDIR (or ./). */
#define _GNU_SOURCE
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../native/vcol9_engine.h"

static char dir[512];
static void wipe(void) {
    DIR *d = opendir(dir);
    struct dirent *de;
    char p[1100];
    while (d && (de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
        unlink(p);
    }
    if (d) closedir(d);
}
static void put(const char *name, const uint8_t *b, size_t n) {
    char p[1100];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = fopen(p, "wb");
    if (!f) return;
    if (n) fwrite(b, 1, n, f);
    fclose(f);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 1) return 0;
    if (!dir[0]) {
        const char *t = getenv("TMPDIR");
        snprintf(dir, sizeof dir, "%s/vcolfuzze-XXXXXX", t && *t ? t : ".");
        if (!mkdtemp(dir)) { perror("mkdtemp"); exit(1); }
    }
    wipe();
    char err[512];
    if (data[0] & 1) {
        put(".lock", data + 1, size - 1);
        int txn = v9e_txn_begin();
        if (txn >= 0) {
            for (int k = 0; k < 2; k++) { (void)v9e_lock(txn, dir, 2, err, sizeof err); }
            v9e_unlock_all(txn);
        }
        wipe();
        return 0;
    }
    if (size < 3) return 0;
    size_t m = (size_t)data[1] | ((size_t)data[2] << 8);
    if (m > size - 3) m = size - 3;
    put("MANIFEST-00000001.txt", (const uint8_t *)"VCOLDS 1\nversion 1\nschema \n", 27);
    put("MANIFEST-00000002.txt", data + 3, m);
    put("seg-367b565d88ff7932.vcol", data + 3 + m, size - 3 - m);
    V9Engine *e = v9e_open(dir, 2, 1u << 20, 0, err, sizeof err);
    if (e) {
        uint64_t rows = v9e_nrows(e);
        uint32_t nc = v9e_ncols(e), ns = v9e_nsegments(e);
        for (uint32_t s = 0; s < ns && s < 8; s++) { (void)v9e_segment_rows(e, s); (void)v9e_segment_file(e, s); }
        V9EWarm w;
        (void)v9e_warm(e, 1, 0.1, NULL, 0, &w, err, sizeof err);
        for (uint32_t c = 0; c < nc && c < 8; c++) {
            uint32_t len;
            (void)v9e_col_name(e, c, &len);
            V9Pred p = {c, 0, 1, 0, 0, 0, 0};
            uint64_t *r = NULL, cnt = 0;
            if (v9e_fetch(e, &p, 1, &r, &cnt, err, sizeof err) == 0) {
                uint8_t out[64];
                uint64_t one[1] = {cnt ? r[0] : 0};
                (void)v9e_take(e, c, one, 1, out, 8, err, sizeof err);
                (void)v9e_take(e, c, one, 1, out, 1, err, sizeof err);
                v9_free(r);
            }
            if (rows && rows <= (1u << 20)) {
                void *buf = malloc((size_t)rows * 8 + 8);
                if (buf) { (void)v9e_read_column(e, c, buf, rows * 8, err, sizeof err); free(buf); }
            }
        }
        (void)v9e_verify_background(e);
        v9e_close(e);
    }
    wipe();
    return 0;
}
