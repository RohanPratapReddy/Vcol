# `.dvcol`: datasets and pages

Links, summaries, inputs and pages.

> **Status:** draft, in development. This format is in no release yet.

| | |
|---|---|
| first bytes | as a `.vcol`, byte 53 = 3 |
| name | `NAME.dvcol` for `NAME.vcol` |
| place | in the [`Config.vcol`](config-vcol.md) of the folder |
| commands | `vcol pages` |
| safe to delete | the data stay as they are; links, summaries and pages are lost |


## Purpose

The data file holds the numbers. The `.dvcol` says how people want to see them: which tables belong together, what "revenue" means, which charts stand on a page. It works for a single table as for a database, and it holds descriptions only. Nothing in it changes data, starts a program, opens another file or asks another computer.

## Order in the file

```text
| header 512 | list, 64 bytes an object | contents: name and JSON | repair bytes |
```

## Header

The usual first bytes, the uid of the data file, a revision, the next free number, and digests. Bytes: [`.dvcol`](layouts/dvcol.md).

## Kinds of objects

| kind | what it says |
|---|---|
| dataset | title, order of the pages, colours |
| table | columns as they were, key, how values are shown |
| link | each row of one table belongs to at most one row of another |
| summary | a formula that gives one value for many rows |
| input | a value that a reader of the page can change |
| sheet | a table with steps such as filters and groups |
| page | rows of blocks, with choices |

Objects name each other by number, so a new name breaks nothing.

## Blocks

A page has blocks of these kinds: number, chart, sheet, cross table, input, calculation, what-if table, text, picture, line. An unknown kind is shown as such, and the other blocks go on working.

## Limits

| | |
|---|---|
| file without repair bytes | 16 MiB |
| objects | 10,000 |
| text of one object | 1 MiB |
| blocks and choices of a page | 200 and 50 |
| summaries within each other | 8 |
| links in a row | 4 |

There are no pages for encrypted data yet: names and values in a `.dvcol` could be read by everybody.

---

[Back to the overview](README.md)
