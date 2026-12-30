# Functions for formulas: `utils/blocks/blocks.h`

The functions of formulas and queries.

> **Status:** draft for version 0.0.0. The declarations are taken from the headers of this version; the comments beside them are part of the headers.

## Calling them

Header: `utils/blocks/blocks.h`. Link with `libvcol`.
Everything becomes one SQL query, so tables of any size, plain files and database files work alike. Nothing here changes a file; only `excel` writes a new one.

```c
int vcol_blocks(const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen);
/* the same over a file that is open already (NULL: "path" of the options). guard: 1: the options may not name files, 2: no file may be written */
int vcol_blocks_at(struct Vdb *open, int guard, const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen);
```

| `do` | Options | What it does |
|---|---|---|
| `catalog` | | Functions, steps, conditions, totals and charts |
| `columns` | `path table [steps]` | Names and types |
| `run` | `path table steps [start count total formats parameters]` | The rows |
| `check` | `path table steps formula` | `{"ok","type","sql"}`, or `{"ok":false,"error","at"}` |
| `value` | `path table steps formula` | One formula over the whole table |
| `sql` | as `run` | The query that `run` would make |
| `values` | `.. column search count` | The values of a column and how often they occur |
| `chart` | `.. chart` | The data of a chart |
| `seek` | `.. change of goal` | The value of a parameter for which a result becomes the goal |
| `whatif` | `.. rows columns of` | A result for many values of one or two parameters |
| `excel` | `.. formats to [name replace cut]` | The result as a new workbook |

`sheet` names a saved view, whose steps come before those of the question. `tables` names other files that formulas may use.

## Catalogue

The catalogue of this version has 1214 functions in 25 groups, 21 steps, 29 conditions, 21 aggregates and 16 kinds of charts.

| Group | Functions |
|---|---|
| [Tensor](../sql/formulas.md#tensor) | 186 |
| [Statistics](../sql/formulas.md#statistics) | 148 |
| [Media](../sql/formulas.md#media) | 105 |
| [Vision](../sql/formulas.md#vision) | 85 |
| [Math](../sql/formulas.md#math) | 76 |
| [Matrix](../sql/formulas.md#matrix) | 72 |
| [Sound](../sql/formulas.md#sound) | 66 |
| [Finance](../sql/formulas.md#finance) | 55 |
| [Engineering](../sql/formulas.md#engineering) | 55 |
| [Text](../sql/formulas.md#text) | 50 |
| [Neural network](../sql/formulas.md#neural-network) | 36 |
| [List](../sql/formulas.md#list) | 35 |
| [Signal](../sql/formulas.md#signal) | 32 |
| [Date](../sql/formulas.md#date) | 27 |
| [Lookup](../sql/formulas.md#lookup) | 23 |
| [Record](../sql/formulas.md#record) | 22 |
| [Graph](../sql/formulas.md#graph) | 21 |
| [Film](../sql/formulas.md#film) | 19 |
| [Tree](../sql/formulas.md#tree) | 18 |
| [Logic](../sql/formulas.md#logic) | 15 |
| [Loss](../sql/formulas.md#loss) | 15 |
| [Information](../sql/formulas.md#information) | 14 |
| [Curve](../sql/formulas.md#curve) | 14 |
| [Complex](../sql/formulas.md#complex) | 13 |
| [Machine](../sql/formulas.md#machine) | 12 |

## Errors

The function returns 0 or a code of [`VU_E_`](../errors.md). A formula that is wrong is no error of `check`: its answer says what is wrong and where. A single cell that fails is `{"error":"#VALUE!"}` in the result of `value`.

---

[Back to the overview](README.md)
