# Datasets

A folder of files as one table, and pages in a `.dvcol` file.

> **Status:** draft for version 0.0.0. The commands for folders were run on Linux.

Two things have this name: a folder of files that counts as one table, and the summaries, inputs and pages that are kept beside data.

## A folder as a table

```bash
vcol dataset sales add a.vcol b.vcol      # names are inside the folder sales
vcol dataset sales list
```

Every `add` and `remove` makes a new state, and a reader sees one state. `--at` lists an older one, `--id NAME` lets a delivery count only once, `--digest` notes the SHA-256 of the files.

Use a [set of partitions](partitions.md) instead when rows are changed or found by key.

## Folders named after values

Folders like `log/day=2026-12-30/region=eu` keep the values in their names. `vcol dataset log files` lists every file with these values, and `-w` finds files without opening any:

```bash
vcol dataset log files -w "day >= 2026-12-30"
```

## Compacting

Many small files are slow to read. `vcol dataset sales compact` joins them up to a size, and `vcol dataset sales vacuum` deletes what no newer state needs; `--dry-run` only says what would go.

## Pages and blocks

Summaries, charts, sheets and pages of a table are kept in a file [`NAME.dvcol`](../formats/dvcol.md) inside the `Config.vcol` of the folder. They name data and hold none. `vcol pages shop.vcol` lists them, and `--check` finds columns that no longer exist.

Formulas and summaries can also be worked out once, without keeping them:

```bash
vcol blocks items.vcol '{"do": "run", "steps": [{"do": "formula", "name": "Tax", "formula": "=ROUND([price]*0.2, 2)"}]}'
```

There are 21 steps, such as filter, sort, group, pivot and lookup, and [1,214 functions](../reference/sql/formulas.md).

## Links between tables

A link says that rows of one table belong to a row of another. Each row belongs to at most one. Summaries can then take columns of both.

## Inputs and choices

An input is a value that people change on a page, such as a year; formulas and filters use its name. Nothing in a `.dvcol` runs by itself: it is worked out when somebody opens it.

---

[Back to the overview](README.md)
