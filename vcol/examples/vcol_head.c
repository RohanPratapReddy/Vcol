/* Prints the schema and the first rows of a .vcol file with libvcol.
 *   cc examples/vcol_head.c $(pkg-config --cflags --libs vcol) -o vcol_head && ./vcol_head t.vcol [rows] */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vcol.h>

static void cell(const vcol_column *c, uint64_t i) {
    if (c->valid && !c->valid[i]) { printf("null"); return; }
    switch (c->type) {
    case VCOL_INT:
        printf("%" PRId64, c->bits == 8 ? ((int8_t *)c->data)[i] : c->bits == 16 ? ((int16_t *)c->data)[i] : c->bits == 32 ? ((int32_t *)c->data)[i] : ((int64_t *)c->data)[i]);
        break;
    case VCOL_UINT:
        printf("%" PRIu64, c->bits == 8 ? ((uint8_t *)c->data)[i] : c->bits == 16 ? ((uint16_t *)c->data)[i] : c->bits == 32 ? ((uint32_t *)c->data)[i] : ((uint64_t *)c->data)[i]);
        break;
    case VCOL_FLOAT:
        if (c->bits == 32) printf("%g", ((float *)c->data)[i]);
        else if (c->bits == 64) printf("%.17g", ((double *)c->data)[i]);
        else printf("0x%04x", ((uint16_t *)c->data)[i]);
        break;
    case VCOL_BOOL: printf("%s", ((uint8_t *)c->data)[i] ? "true" : "false"); break;
    case VCOL_DATETIME: printf("%" PRId64 "%s", ((int64_t *)c->data)[i], vcol_unit_name(c->unit)); break;
    case VCOL_DECIMAL: printf("%" PRId64 "e-%d", ((int64_t *)c->data)[i], c->scale); break;
    case VCOL_TEXT: {                                                  /* flat form: row i is text[offsets[i] .. offsets[i + 1]) */
        uint64_t a = c->offsets[i], b = c->offsets[i + 1];
        printf("\"%.*s\"", (int)(b - a), c->text + a);
        break;
    }
    }
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s file.vcol [rows]\n", argv[0]); return 2; }
    char err[400];
    vcol_file *f = vcol_open_path(argv[1], 0, err, sizeof err);
    if (!f) { fprintf(stderr, "%s: %s\n", argv[1], err); return 1; }
    uint64_t rows = argc > 2 ? strtoull(argv[2], NULL, 10) : 5;
    if (rows > vcol_nrows(f)) rows = vcol_nrows(f);
    uint32_t n = vcol_ncols(f);
    printf("%" PRIu64 " rows, %u columns\n", vcol_nrows(f), n);
    vcol_column *cols = calloc(n, sizeof *cols);
    uint32_t *idx = malloc(n * sizeof *idx);
    for (uint32_t i = 0; i < n; i++) idx[i] = i;
    if (vcol_read_columns(f, idx, n, cols, 0, 0, err, sizeof err)) { fprintf(stderr, "%s\n", err); return 1; }
    for (uint32_t i = 0; i < n; i++) printf("%s%s", cols[i].name, i + 1 < n ? "\t" : "\n");
    for (uint64_t r = 0; r < rows; r++)
        for (uint32_t i = 0; i < n; i++) { cell(&cols[i], r); printf(i + 1 < n ? "\t" : "\n"); }
    for (uint32_t i = 0; i < n; i++) vcol_column_free(&cols[i]);
    free(cols); free(idx);
    vcol_close(f);
    return 0;
}
