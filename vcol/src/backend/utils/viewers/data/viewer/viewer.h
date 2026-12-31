/* viewer.h: a file of another program, its rows as cells, and the table made of them. Part of vcol.c, not installed. See ../data.h */
#ifndef VCOL_DATA_VIEWER_H
#define VCOL_DATA_VIEWER_H
#include "../data.h"

#define DTA_ROWS 65536u                                               /* rows and bytes that are taken at once */
#define DTA_BYTES (64u << 20)
#define DTA_COLS 16384u
#define DTA_COPY (64u << 20)                                          /* a file up to this size is copied where the disk cannot share its bytes; a larger one is read where it is */
#define DTA_LEFT 30                                                   /* days that changes which were never saved are kept when the program was killed */
#define DTA_RECODE (1u << 30)                                         /* the largest file in another encoding than UTF-8 */

enum { DTA_CSV, DTA_JSON, DTA_EXCEL, DTA_PARQUET };
enum { DT_TEXT, DT_BOOL, DT_INT, DT_UINT, DT_FLOAT, DT_TIME, DT_DEC, DT_JSON, DT_BYTES };
typedef struct { uint8_t t, w, unit, places; } DtaType;               /* w: bytes of a float; unit: of a time, as in W5In; places: of a decimal */
typedef struct { char *name; DtaType is; int64_t from; int loose, blank, upper; } DtaCol;      /* from: the column of the file, -1: a new one. loose: text because its cells are of several kinds. blank: times are written with a blank, not T. upper: TRUE */
typedef struct { uint64_t id, row, n; } DtaRun;                       /* rows of the table with ids from `id` on are the rows of the file from `row` on */
/* none: it has no rows, and then there is no table: a plain file of Vcol has at least one */
typedef struct { char *table; int none; DtaCol *c; uint32_t n; DtaRun *run; uint64_t nrun, crun; } DtaForm;      /* one table, and how it belongs to the file */

/* cells of one column. k: 0 null, m: the row does not have it, e: an error of Excel (a null), u: a text that may mean anything (CSV), s: a text, n: a number, b: true or false, d: a time, j: JSON, x: bytes. at, len: where it stands in the file */
typedef struct { uint8_t *k; uint64_t *end, *at, *len, n, cap; WJBuf b; } DtaCells;
typedef struct { DtaCells *c; uint32_t n; uint64_t n_rows, first, at, cap; uint64_t *from, *begin, *stop, *to; int grow, end, excel; void *own; WJDoc d; WJBuf t; } DtaRead;      /* one batch: rows `first` on. from: the end of the row before; begin, stop: the row; to: with its line end */

typedef struct { int with; uint64_t version; DtaForm *form; } DtaStep;      /* form: the table before a change of types or columns; else the version of the table to go back to */
typedef struct { uint64_t at, n; } DtaSpan;
typedef struct { uint32_t r0, c0, r1, c1; } DtaBox;
typedef struct { int fd; uint64_t at; WJBuf b; } DtaOut;              /* a file that is written in pieces */
typedef struct { DtaOut o; int open, mapped; conv_Map m; char *file; const uint8_t *p; } DtxSpill;      /* bytes that go to the disk when there are many */
/* a column of the sheet. run: rows with formulas, first and last of each run. style: of its last cell; day: of its last cell with a time; -1: none */
typedef struct { uint32_t *run, n, cap; int64_t style, day; int used; WJBuf name; } DtxCol;
typedef struct DtpFile DtpFile;
/* dir: the private folder; lock: held as long as this program has it. loose: source is the file itself. noted: the table that the note about unsaved changes names */
struct VcolData {
    char *path, *dir, *source, *noted; int lock, loose; int format, may, change, bare; char why[240]; const char *as; MdeFile file; int fresh;
    conv_Map map; int mapped; uint64_t rows; uint32_t ncol; W5Map names; char **name;      /* of the file as it is */
    DtaForm *now; DtaStep *step; uint32_t nstep, cstep, done; int64_t saved; uint32_t made; uint64_t kept;      /* kept: the number of the last version of the table when it was saved or opened */
    char sep, eol[3]; int header; uint64_t start; DtaSpan *head, headrow, headline;      /* CSV */
    int list; DtaSpan lead, gap; uint64_t tail;                       /* JSON */
    XlBook book; int booked; DtxSpill words, ends; uint64_t nword; DtxCol *col; uint32_t ncols, sheet, *at; uint64_t base; DtaBox *merged; uint32_t nmerged; char *part;      /* Excel */
    DtpFile *pq;                                                      /* Parquet */
};
#endif
