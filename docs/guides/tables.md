# Working with tables

Write, read, filter and change tables.

> **Status:** draft for version 0.0.0. The commands on this page were run on Linux; the calls of the packages are on their own pages.

A plain `.vcol` file holds one table, or several. This guide uses the program `vcol`; every step has a call of the same meaning in the [packages](../sdk/README.md).

## Writing

```bash
vcol import items.csv items.vcol
```

Types are found from the values. `--types "id=i4,price=decimal:2"` sets them. In Python:

```python
VColio.create("items.vcol", {"id": [1, 2, 3], "name": ["Lamp", "Desk", "Chair"], "price": [24.5, 180.0, 60.0]})
```

More rows go behind the existing ones, without writing the file again:

```bash
vcol append items.vcol more.csv
vcol append items.vcol more.csv --key id      # a row with the same id replaces the old one
```

One append with many rows is much better than many appends with one row. See [Streams and batches](streams-and-batches.md).

## Reading

```text
$ vcol head items.vcol
id	name	price
1	Lamp	24.5
2	Desk	180.0
3	Chair	60.0
```

`vcol cat` gives all rows, `tail` the last ones, `-c name,price` only some columns. Only the columns that are asked for are read from the disk.

## Filtering rows

```bash
vcol cat items.vcol -w "price > 50" -c name,price
vcol find items.vcol -w "price > 50"          # with the numbers of the rows
vcol grep Desk items.vcol                     # a pattern in any column
vcol sql items.vcol "SELECT name FROM items WHERE price > 50"
```

Every part of a column knows its smallest and largest value, and parts that cannot match are not read. Sorted data is therefore the fastest to search: write with `cluster_by` when most searches use one column.

## Changing values

```bash
vcol set items.vcol price=20 -w "id = 1"
vcol rm  items.vcol -w "price < 25"
```

A change asks before it deletes; in a script say `--yes`. It happens as a whole or not at all, and others can read meanwhile.

**Old values are gone after a change.** To be able to go back:

```bash
vcol set items.vcol price=20 -w "id = 1" --keep            # a version that stays
vcol set items.vcol price=20 -w "id = 1" --keep-days 30    # one that ends by itself
```

See [Versions](versions.md).

## Several tables in one file

```bash
vcol pack all.vcol items.vcol orders=orders-2025.vcol      # a table for each file
vcol tables all.vcol                                       # what is in it
vcol unpack all.vcol folder
```

Use a [database file](databases.md) instead when tables have rules, belong to one transaction or are changed often in small steps.

## Schemas

```text
$ vcol schema items.vcol
column	type	nulls
id	i8	false
name	text	false
price	f8	false
```

`vcol diff a.vcol b.vcol` says what is different between two tables and ends with 1 when something is. New columns are added with `vcol paste`, renamed with `vcol mv` and removed with `vcol rm -c`. All types are on the page [data types](../reference/data-types.md).

---

[Back to the overview](README.md)
