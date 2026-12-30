# Partitions

One table as a set of files.

> **Status:** draft for version 0.0.0. The commands on this page were run on Linux.

A set is one table, or several, cut into many files. Every file is a whole `.vcol` file.

## When to split

- The table has many gigabytes and you change or copy only parts of it.
- Old parts are to be moved away or deleted as files.
- Several programs write to different parts.

Below some gigabytes a single file is simpler and just as fast. Database tables can be cut inside the file with [`PARTITION BY RANGE`](../reference/sql/definitions.md#tables).

## Creating a set

```bash
vcol partitions add sales.ptn.lku orders orders.csv --rows 1M
vcol partitions add sales.ptn.lku visits visits.vcol --column day --unit month
```

| `--by`, `--column` | Cut |
|---|---|
| `--rows N`, `--files N` | after so many rows, or into so many files |
| `--column day --unit month` | a file for each month |
| `--column shop` | a file for each value |
| `--column id --files 16` | by the hash of the value |
| `--column-sets "id,name;photo"` | columns in files of their own |

`sales.ptn.lku` is the lookup file: it knows which rows lie in which file. It is kept in the [`Config.vcol`](../formats/config-vcol.md) of the folder.

## Reading a set

```bash
vcol partitions list  sales.ptn.lku
vcol partitions read  sales.ptn.lku orders --start 2000000 --count 20
vcol partitions where sales.ptn.lku orders --ids 7,2000001     # which files have them
vcol partitions export sales.ptn.lku orders all.vcol           # one file again
```

In SQL a set stands behind `FROM`: `SELECT * FROM set_rows('sales.ptn.lku', 'orders')`.

## Changing a set

```bash
vcol partitions append sales.ptn.lku orders more.csv
vcol partitions update sales.ptn.lku orders prices.csv --start 500
vcol partitions delete sales.ptn.lku orders --ids 1 --yes
```

A row keeps its **id** for good. Its **number** is what a person counts, and changes when rows before it go. Change files of a set only through the set; `rebuild` makes a lost lookup file again from the files.

## Several tables in one set

`vcol partitions pack sales.ptn.lku shops.vcol towns=t.vcol` puts all their tables into one file of the set. `--limit-rows` and `--limit-bytes` say when an append begins a new file.

---

[Back to the overview](README.md)
