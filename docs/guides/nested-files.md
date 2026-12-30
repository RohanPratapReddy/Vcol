# Files as values

Vcol files inside the cells of a table.

> **Status:** draft for version 0.0.0. The commands on this page were run on Linux.

A `.vcol` file can lie inside another one: as a value in a column, or as a file in an archive or a file system. It can be read there without unpacking it by hand.

## When it helps

- An archive of old tables that you still want to query.
- One row for each experiment, with its table in a column.

It does not help for data that is changed often: every change writes the inner file again.

## Writing

An archive takes any files: `vcol archive backup.vcol pack folder`. A column for files has the type `vcol`: `CREATE TABLE files (id int, data vcol)`.

## Opening

The place stands behind `::`. In an archive it is a path, in a table the column with the number of the row, and a table of the inner file can follow:

```bash
vcol cat 'backup.vcol::items.vcol' -w "price > 50"
vcol cat 'big.vcol::files.data[7]::orders'
```

It goes 8 levels deep.

## Changing

```text
$ vcol edit 'backup.vcol::items.vcol' set price=70 -w "id = 3" --yes
1 row changed
backup.vcol::items.vcol: put back
```

`edit` takes a copy out, runs the command on it and puts it back whole, if nobody has changed it meanwhile.

## Safety

`vcol verify backup.vcol --deep` checks the inner files too. A signature or a seal of the outer file covers all of it. Programs of inner files never run. For files from strangers `--untrusted` holds on every level.

---

[Back to the overview](README.md)
