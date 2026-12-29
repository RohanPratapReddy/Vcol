/* blocks.h: what a frontend like a spreadsheet stands on. Steps (filter, formula, sort, group, pivot, lookup ..), formulas as in Excel, the data of charts, and a catalogue of all of it that a frontend reads to
 * build its menus. Everything becomes one SQL query, so tables of any size, plain files and database files work alike. Nothing here changes a file; only "excel" writes a new one. */
#ifndef VCOL_BLOCKS_H
#define VCOL_BLOCKS_H
#include "../../vcol.h"

/* options, as JSON:
 *   {"do": "catalog"}                                                 functions, steps, conditions, aggregates and charts
 *   {"do": "columns", "path": FILE, "table": NAME}                    names and types; also behind steps
 *   {"do": "run", "path", "table", "steps": [..], "start": 0, "count": 100, "total": true}      -> {"columns": [{"name", "type"}], "rows": [[..]], "more", "total", "totals"}
 *   {"do": "check", "path", "table", "steps", "formula": "=.."}       -> {"ok", "type", "sql"} or {"ok": false, "error", "at"}
 *   {"do": "value", "path", "table", "steps", "formula": "=.."}       one formula over the whole table, as in a cell beside it -> {"type", "value"}. type "list": [1,2,3] is a column, [[1,2],[3,4]] two rows;
 *                                                                     a cell that failed is {"error": "#VALUE!"} or "#N/A". The step "spill" makes such a list the table
 *   {"do": "sql", ..}                                                 the query that run would make
 *   {"do": "values", .., "column", "search", "count"}                 the values of a column with their counts, for the list of a filter
 *   {"do": "chart", .., "chart": {"kind", "x", "y", "series"}}        the data of a chart
 *   {"do": "seek", .., "change": "rate", "of": VALUE, "goal": 1000}   the value of a parameter for which VALUE becomes the goal -> {"parameter", "found", "value", "result", "tries"}; "found" false: the value that comes
 *                                                                     nearest. "from", "to", "step", "tolerance": where it may lie, else min, max and step of the parameter
 *   {"do": "whatif", .., "rows": {"parameter", "values": [..] or "from", "to", "step"}, "columns": the same, "of": VALUE}     -> {"rows", "columns", "names", "cells": [[..]]}: VALUE for every pair. Without "columns"
 *                                                                     "of" may be a list, and every line has all of them. At most 10000 results. VALUE: {"column", "do"} or {"formula"} over all rows, as in the step totals
 *   {"do": "excel", .., "formats", "to": NEW.xlsx}                    all rows of the result as an Excel file with these formats. "name" of the sheet, "replace": true for a file that is there, "cut": true shortens texts of
 *                                                                     more than 32767 characters. -> {"to", "rows", "columns", "formats": [{"format", "kind", "live"}]}. live: Excel works it out itself and goes on doing so
 *                                                                     when cells change; not live: "rows" for which the rule held are marked, for good. Scales, bars and icons are always live. Not over a connection
 * "parameters": {"rate": 0.05, "years": {"value": 3, "min": 1, "max": 9, "step": 1, ..}}: a formula takes them by name (before a column of that name; [rate] is always the column), and {"parameter": "rate"} may stand in the
 * place of any value of the options. A number, a text, true, false, null or a list of them; what else stands beside "value" is for the frontend.
 * "sheet": NAME: a saved view of the database file, an object with the same options (vdb_code_sheet in db/db.h saves, lists and drops them): steps and formats of the request come behind those of the sheet, values of
 * "parameters" take the place of its own, and whatever else the request says counts before it. The table is that of the sheet. A sheet cannot name other files: "tables" with a path are only taken from the request.
 * "formats" of run: [{"kind": "rule" | "scale" | "bar" | "icons", "columns": [..], "where": CONDITION, "style": {..}, "stop": true, "off": true}]: how cells are to look, as the conditional formats of a sheet. All rows of the
 * result count for them, not only those that are asked for. The answer has "formats": [{"format": place in the list, "kind", "column" or null for whole rows, "style" as it was given, "rows": places in "rows" where a rule holds, or
 * "parts": for each row its place from 0 to 1}]. "stop": later formats leave out the cells for which this rule holds.
 * "style" is free, a frontend draws it. An Excel file takes from it: of a rule "fill" and "color" ("#RRGGBB"), "bold", "italic", "underline", "strike" (without any: red); of a scale "colors", two or three from the smallest to
 * the largest; of a bar "color"; of icons "set" (names as in Excel: 3TrafficLights1, 3Arrows, 5Rating ..) and "reverse". Another name is said back as "unknown".
 * "tables": {"name": FILE or {"path", "table"}}: others that formulas and lookups may name; those of the same database file need no mention.
 * The steps and conditions stand in the catalogue with their options. out: the answer as JSON. -> 0 or VU_E_ */
int vcol_blocks(const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen);
/* the same over a file that is open already (NULL: "path" of the options). guard: 1: the options may not name files, 2: no file may be written; both forbid "excel" */
struct Vdb;
int vcol_blocks_at(struct Vdb *open, int guard, const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen);
#endif
