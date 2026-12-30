/* dataset.h: descriptions of tables, links between them, summaries, inputs, sheets and pages: what people say about the data of one file, plain or with databases. It lies beside the data, NAME.dvcol of
 * NAME.vcol, and goes along when that is copied or gets another name. Nothing in it runs, and nothing in it opens a file. The layout: SPEC-DVCOL. */
#ifndef VCOL_DATASET_H
#define VCOL_DATASET_H
#include "../../vcol.h"

struct Vdb;
/* ask, a JSON object:
 *   {"do": "list", "check": true}                          -> {"revision", "next", "writable", "objects": [{"number", "kind", "name", "table"}], "missing": [..]}. Without a file: revision 0 and no objects. "other_file": true: it was
 *                                                          made for other data, and is only written with "belongs": true. "missing": tables and columns that the data no longer has: {"number", "table", "column", "state":
 *                                                          "missing" | "renamed" | "type", "to" or "perhaps": what it seems to be called now, "was", "is"}. With "check" also "problems": [{"number", "kind", "name", "why",
 *                                                          "stops"}]; not "stops": a member that is not known here and does nothing
 *   {"do": "get", "number": 7}                             -> {"revision", "number", "kind", "name", "table", "text": {..}}. Of a page the blocks about tables that may not be read have the kind "hidden"
 *   {"do": "save", "revision": 4, "objects": [{"number", "kind", "name", "text"}]}     number 0: a new one, which gets "next" of the list, the second the one behind it, so new ones may name each other; else "name" may be left out. -> {"revision", "numbers", "reported": [as "problems"]}. All or nothing
 *   {"do": "drop", "revision": 4, "numbers": [8], "anyway": true}      -> {"revision"}. Not "anyway": refused when others name them
 *   {"do": "uses", "number": 5}                            -> {"revision", "uses": [{"number", "kind", "name"}]}: who names it
 *   {"do": "rename", "revision": 4, "number": 5, "to": NAME}           an object, and everything that names it. Of a table: {"table", "to"}, of a column: {"table", "column", "to"}, once the data has the new name.
 *                                                          -> {"revision", "changed": [{"number", "kind", "name", "formula"}]}, formula: true when one of its formulas was changed
 *   {"do": "run", "page": 7, "block": 3, "choices": {"1": ["Rome"]}, "inputs": {"rate": 0.2}, "marks": [{"block": 4, "column": ["sales", "day"], "unit": "month", "value": "2026-03-01"}], "start", "count"}
 *                                                          the data of a block. -> {"revision", "block", "kind", "answer", "part", "not_reached": [{"choice", "why"}]}. answer: of a chart or sheet that of the engine (utils/blocks/blocks.h);
 *                                                          number: {"value", "compare", "change", "line"}; cross: {"across", "cells", "down", "all"}, each a sheet; calculation: {"lines": [{"name", "value", "error"}]}; whatif as in the
 *                                                          engine; text: {"values": {name: value}}; input: {"name", "value"}. part: the same with the marks, on the same axis. not_reached: choices that no link leads to: they
 *                                                          did not count, and whoever shows the block has to say so. A choice left out has its "start"; null or [] is no choice. "PAGE.ID": one of another page that is for all.
 *                                                          "sheet": 6 in place of page and block: a sheet by itself. "text": {..} in place of "page": one that is not saved yet
 * "revision" is that of the state that was looked at: another one is VU_E_CONFLICT, and nothing is written.
 * -> 0 or VU_E_ */
int vcol_dataset(const char *path, const char *ask, WJBuf *out, char *err, size_t errlen);
/* the same over a file that is open already, with the rights of its handle. guard 2: nothing may be changed */
int vcol_dataset_at(struct Vdb *d, int guard, const char *ask, WJBuf *out, char *err, size_t errlen);
#endif
