/* libFuzzer harness: any byte string must be rejected or decoded without a crash, leak or sanitizer report.
 * Build: make -C .. fuzz   (clang, -DVCOL_FUZZ_SKIP_CRC so mutations reach the decoders) */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "../vcol_core.h"
#include "../vcol_read.h"

static FILE *devnull;

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (!devnull) devnull = fopen("/dev/null", "w");
    int fd = memfd_create("vcol-fuzz", 0);
    if (fd < 0) return 0;
    size_t off = 0;
    while (off < size) {
        ssize_t w = write(fd, data + off, size - off);
        if (w <= 0) break;
        off += (size_t)w;
    }
    char path[64];
    snprintf(path, sizeof path, "/proc/self/fd/%d", fd);
    char err[256];
    VcolFile *f = vcolf_open(path, 0, 0, 1u << 24, err, sizeof err);   /* 16 MiB cap keeps the fuzzer fast */
    if (f) {
        vcolf_inspect(f, devnull, 0);
        vcolf_inspect(f, devnull, 1);
        vcolf_verify(f, err, sizeof err);
        VcolDumpOpts o;
        memset(&o, 0, sizeof o);
        o.row_id = 1;
        o.limit = 2000;
        vcolf_dump(f, devnull, &o, 0, 1, err, sizeof err);
        o.format = VCOLF_JSONL;
        const char *wc[1] = {"x"}, *wv[1] = {"1"};
        o.where_cols = wc; o.where_vals = wv; o.n_where = 1;
        vcolf_dump(f, devnull, &o, 0, 1, err, sizeof err);
        vcolf_close(f);
    }
    close(fd);
    return 0;
}
