# Overview

What is supported and how it differs from the standard.

> **Status:** draft for version 0.0.0. The statements on this page were run with the program of this version on Linux.

Vcol has one SQL of its own. It follows the standard where the standard says something, and its everyday commands look like those of the well-known databases. It is not a copy of any of them, and Vcol cannot be reached with their drivers.

```bash
vcol init shop.vcol
vcol sql shop.vcol "CREATE TABLE items (id int GENERATED ALWAYS AS IDENTITY PRIMARY KEY, name text NOT NULL, price numeric(10,2))"
vcol sql shop.vcol "INSERT INTO items (name, price) VALUES ('Lamp', 24.50), ('Desk', 180)"
vcol sql shop.vcol "SELECT name, price FROM items ORDER BY price DESC"
```

The same commands work in [`vcol-query`](../cli/query.md), in the page of [`vcol app`](../../guides/app.md) and in every [package](../../sdk/README.md). They work on [database files](../../formats/layouts/database.md). A plain `.vcol` file can be read with `vcol sql` too, but not changed that way.

| Page | Commands |
|---|---|
| [Queries](queries.md) | `SELECT` |
| [Changes](changes.md) | `INSERT`, `UPDATE`, `DELETE`, `MERGE`, transactions |
| [Definitions](definitions.md) | tables, views, rules, partitions, versions |
| [Programs](programs.md) | procedures, triggers, users and rights |
| [Functions](functions.md) | all functions |

## Names and quoting

- Words of the language can be written small or large. Names keep their letters.
- A name with spaces or other signs, or one that is a word of the language, stands in double quotes: `"order date"`.
- Text stands in single quotes; a quote inside it is written twice: `'it''s'`.
- A table of another database of the same file is written `database.table`.
- `--` begins a comment up to the end of the line, `/* */` surrounds one.
- Several commands are divided by `;`.

## Values

| Value | Written as |
|---|---|
| Whole number | `42`, `-7` |
| Decimal | `24.50` |
| Text | `'Lamp'` |
| Date, time stamp | `DATE '2025-05-01'`, `TIMESTAMP '2025-05-01 08:30:00'` |
| Truth | `true`, `false` |
| Nothing | `NULL` |
| JSON | `'{"a": 1}'::jsonb` |
| Another type | `value::type` or `CAST(value AS type)` |

Values from people never belong into the text of a command. Give them as parameters: `$1`, `$2` in SQL, and a list beside it in the package. The types are on the page [data types](../data-types.md).

## Differences from other databases

| | In Vcol |
|---|---|
| Division of whole numbers | gives a whole number: `7 / 2` is `3` |
| Division by zero, wrong conversions | an error, never `NULL` |
| `NULL` when sorting | last when ascending, first when descending; `NULLS FIRST` and `NULLS LAST` change it |
| `LIKE` | minds small and capital letters; `ILIKE` does not |
| `CREATE INDEX` | is accepted and builds nothing: the format finds rows by the bounds of its chunks. `CREATE UNIQUE INDEX` becomes a rule |
| Foreign keys | refuse the change (`RESTRICT`); `ON DELETE CASCADE` and `SET NULL` are refused |
| `DEFAULT` | a constant or a sequence; `DEFAULT now()` is refused |
| `PRAGMA`, `COPY .. FROM STDIN` | are refused |
| Writers | one at a time for a file; readers never wait |
| Older states | can be read, compared and brought back with SQL: [versions](definitions.md#versions) |

A refused command says so and changes nothing.

---

[Back to the overview](README.md)
