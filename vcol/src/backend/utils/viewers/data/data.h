/* data.h: tables in files of other programs, to look at and to change: CSV, TSV, JSON, JSON lines, Excel (.xlsx, .xlsm), Parquet. Design: .dmp/design/viewers.md, section 18
 *
 * The file is turned into a table of Vcol in a private folder, piece by piece, so a file larger than the memory opens too, and the pages for tables show and change that one. `save` puts the changes back into the file as
 * its own format has it: what was not changed keeps its bytes (CSV, JSON: every cell; Excel: all but the changed cells; Parquet is written again, with the same schema). Every change is checked by the rules of that format. */
#ifndef VCOL_DATA_H
#define VCOL_DATA_H
#include "../../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct VcolData VcolData;                                     /* one file that is open. One thread at a time */
/* options: NULL, or a JSON object: "format": csv, json, excel, parquet (else by what is in the file and its name); "separator": one character; "header": false: the first row is data; "as": the encoding (names as in
 * ../hex/hex.h); "sheet": its name, or its number from 1. change 0: only to look at. VU_E_UNSUPPORTED: a kind that Vcol does not read (.xls, .xlsb, .ods, nested Parquet ..): ../linker.h opens it in another program */
int vcol_data_open(const char *path, int change, const char *options, uint64_t n, VcolData **out, char *err, size_t errlen);
void vcol_data_close(VcolData *v);                                    /* the private folder goes, and with it what was not saved: `state` tells before */

/* ask: a JSON object -> out: JSON. "do":
 *   state                              {"path","format","table","rows","columns":[{"name","type"}],"change","why","changed","undo","redo","outside", and what the format has: "separator","header","as","sheet","sheets"}
 *                                      table: the .vcol for the pages of tables. It can be another file after a change, and is null as long as there are no rows. Everybody may read it, but only `change` and `column` can change it: so every change
 *                                      is checked by the rules of the format, and can be taken back. why: the reason if nothing may be changed
 *   rows     at count                  {"at","rows":[[..]]}: for a terminal; at most 10000
 *   change   cells:[{"row","column","value"}] add:[{column:value}] remove:[row]       all of them or none, undone together. Rows count from 0 and are those before the change, in all three. A value that the type of the column
 *                                      cannot hold, but the format can, gives the column a wider type (text; JSON in a JSON file). Bytes of Parquet are given in base64
 *            typed:true: a text for a column of numbers or of true and false is read as one, as a person writes it into a cell (in CSV and Excel it is always so)
 *   find     find case from:{"row","column"} back      {"row","column","name"} of the next cell with this text, from that cell on (back: before it), or null. "next":{"row","column"} with row null: go on there, one call looks for about a second
 *   replace  find with case column     in all cells, or one column. The state, with "cells" (changed) and "wrong" (those whose new text would not fit the type of the column, or that have a formula: they stay)
 *   column   add | drop | rename to    another column at the end, one less, another name. Not in Excel and Parquet
 *   check                              {"cells","added","removed","wrong":[{"row","column","why"}]}: what would be saved, and what the format cannot hold (at most 100). 
 *   left                               [{"path","table","since"}]: changes that were never saved because the program was killed, for 30 days: the table can be looked at and exported
 *   undo | redo                        what `change` and `column` did. After a save no change of a type or a column can be taken back
 *   save     path backup replace links anyway      as in ../md/md.h
 * change, column, undo, redo and save answer with the state after it */
int vcol_data(VcolData *v, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
#ifdef __cplusplus
}
#endif
#endif
