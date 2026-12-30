# `.vcol`: tables and databases

The main file type.

> **Status:** draft.

| | |
|---|---|
| first bytes | `volumetric columnar storage format`, byte 53 = 0 |
| made by | `vcol import`, `vcol init`, every library |
| read by | every command and library |
| safe to delete | no: these are the data |


## Purpose

A `.vcol` file holds one of these:

| content | |
|---|---|
| one table | the usual case |
| several tables | the same, with a list of tables |
| a database | many databases with many tables, rules and a log |
| an [archive](archive.md) | a folder, packed |
| a [file system](file-system.md) | folders and files with rights and versions |

All five have the same building blocks. A column can hold numbers, texts, dates, documents, pictures, films, sound, arrays, nested tables, trees, graphs and more: [Types](layouts/types.md).

## Order in the file

```text
one table that was written once
| header | footer | metadata | partition blocks | models | programs | master table | footer |

the same after appending rows
| the file above | new rows | list | trailer |

a database
| prefix 256 | tables, lists, heads .. | file root | trailer |
```

Reading begins at the end: the last 72 bytes say which of these it is.

| the file ends in | it is |
|---|---|
| `FLCVFCLV` | one image: [Footer](layouts/footer.md) |
| `TRLCVCLV` | a [container](layouts/containers.md) or, with trailer version 5, a [database](layouts/database.md) |
| `5GIS5GIS` | signed: the file proper ends before the signature |
| `5LES5LES` | [sealed](signatures-and-seals.md#seals) |
| `CEFVCEFV` | with repair bytes, which stand behind everything else |

## Header

The first 256 bytes say what the file is, how large it is, which types it has and what may be done with it: [Header](layouts/header.md).

## Metadata

Names, types and nulls of the columns, and how each one is split into stored columns: [Metadata](layouts/metadata.md).

## Partitions

The values. Rows are cut into partitions and chunks, and each chunk can be read alone. A short program in the file says how a chunk is unpacked: [Partitions](layouts/partitions.md), [Programs](layouts/programs.md).

## Footer

Where everything stands, with checksums: [Footer](layouts/footer.md).

## A Vcol file in a cell

*In development: in no release yet.* A column of the type `vcol` holds one whole file in each row: a table, a database, an archive, a file system, a version or a package. It is opened in its place, for reading, up to 8 levels deep:

```text
big.vcol::files.data[7]        table files, column data, row 7
```

A nested file is changed as a whole. Nothing in it runs, and the rights that count are those of the outer file.

## Limits

| | |
|---|---|
| columns in an image | 2^20, hidden ones too |
| bytes of one row | 2^40 |
| bytes of one unpacked chunk | 16 MiB |
| rank of an array | 8 |
| length of a column name | 65,535 bytes |
| rules of a table (its block) | 1 MiB |

---

[Back to the overview](README.md)
