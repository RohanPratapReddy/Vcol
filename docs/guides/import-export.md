# Import and export

Data from and to other systems.

> **Status:** draft for version 0.0.0. CSV, JSON lines, Excel and a PostgreSQL dump were run on Linux for this page.

## CSV, JSON and Excel

```bash
vcol import items.csv items.vcol
vcol import items.xlsx items.vcol --sheet Prices
vcol import book.xlsx book.vcol --sheet '*'          # every sheet a table
vcol export items.vcol items.csv
vcol export items.vcol items.jsonl -w "price > 50" -c name,price
vcol export items.vcol items.xlsx
```

Types come from the values, or from `--types`. A spreadsheet runs text that begins with `=`, `+`, `-` or `@` as a formula: use `--escape` when the texts come from other people.

## Parquet and Arrow

The program `vcol` has no reader for them. Python has, with `pyarrow` installed:

```python
VColio.convert("sales.parquet", "sales.vcol")
VColio.convert("sales.vcol", "sales.parquet")
```

Libraries that read Arrow streams take a table directly, without a file in between.

## Database dumps

```bash
vcol import shop.sql shop.vcol --from postgres
vcol export shop.vcol shop.sql --to postgres
```

Dumps of PostgreSQL, MySQL, SQLite, MongoDB and Redis are read and written. Make the dump with the tools of that database; Vcol never connects to it. A database file of SQLite (`vcol import shop.db shop.vcol`) is read without a dump and without SQLite, unless a program still has it open. The answer of an export lists under `not_carried_over` what has no place there.

## Documents

Trees and graphs: see [their guide](trees-and-graphs.md#exchange-formats). Saved objects of Python (`pickle`, `marshal`), Java, V8 and Go (`gob`) are read as data, and nothing in them is run. Markdown, Word and PDF files are for the [viewers](viewers.md).

## What can be lost

| Target | What does not go along |
|---|---|
| CSV | types, the difference between null and an empty text, nested values become JSON |
| JSON lines | exact types of numbers and dates |
| Excel | more than 1,048,576 rows, numbers with more than 15 digits, texts over 32,767 characters |
| Dumps | rules, programs and types that the other database does not have |
| All of them | versions, history, signatures |

`--strict` stops when something cannot be taken over. Compare the number of rows afterwards.

---

[Back to the overview](README.md)
