# Limits

The largest and smallest of everything.

> **Status:** draft for version 0.0.0. The numbers were read from the source of this version; most of them were not tried to the end.

## Files and tables

| | Limit |
|---|---|
| Size of a file | 2^63 bytes by the format; in practice that of the file system |
| Rows of a table | 2^64 - 1 by the format |
| Columns of a table, hidden ones too | 2^20 (1,048,576) |
| Tables in a plain file | 16,777,214 |
| Bytes of the name of a table in a plain file | 1,000 |
| Dimensions of an array | 8 |
| Names of columns | UTF-8, compared byte for byte |
| Bytes of one block of compressed data | 16 MiB |

### Files that hold other things

| | Limit |
|---|---|
| Files in a `Config.vcol` | 100,000, names of up to 1,000 bytes |
| Parts of a package | 10,000 |
| Size of a `.dvcol` | 16 MiB |
| Size of a `.qvcol` | 64 MiB |
| Entries of a history | 65,536 unless you say otherwise, at most 2^64 |
| Levels of nested files | 8 |
| Path inside an archive or file system | 32,767 bytes, 1,024 for one name |
| Folders in folders, in an archive or file system | 1,024 |
| Bytes of one file in a file system | 2^60 |
| Older versions of a file in a file system | 1,000 |

Unpacking an archive has limits against files that are made to fill a disk: 1 TiB in all, 1 TiB for one file, 100 million files, and a quarter of the memory of the computer (at least 1 GiB). They can be [changed](cli/archives.md).

## Values

| | Limit |
|---|---|
| Whole numbers | 64 bits, with or without sign |
| Floating point numbers | 16, 32 and 64 bits |
| Decimals | 18 digits; more with `decimal(p, s)` |
| Bytes of one row | 2^40 |
| Date and time | 64 bits in a unit from years to nanoseconds |
| Pattern in a search | no look-around and no back references, so that every pattern ends in a time that grows with the text |

One column that is read whole may take 4 GiB of memory. For larger ones read [in batches](../guides/streams-and-batches.md), or raise the limit with `VCOL_LIMIT_MB`.

## Databases

| | Limit |
|---|---|
| Memory of one command | 256 MiB; `--memory` or `SET memory_limit` changes it |
| Wait for the lock of the writers | 10 seconds; `wait_ms` changes it |
| Nodes in a check | 256, 32 deep |
| Rows that a refused command lists | 20; the others are counted |
| Steps of a program | 50 million for one command, 32 calls deep |
| Bytes of one document | 16 MiB |
| Log of small commits, before it goes into the file | 4 MiB, or 1,000 transactions |
| Values of keys that are held decoded | 256 MiB; more are read again when they are needed |

There is one writer at a time for a file; the others wait in the order in which they came. The number of readers has no limit.

## Safe files

[Safe files](../formats/safe-files.md) are checked before their first value is used. Limits are tested before memory is taken:

| | Limit |
|---|---|
| Size of a file that is read whole | 4 GiB; with `parts` there is none |
| Columns, partitions, images in a file | 65,536 each |
| Bytes of one row | 16 MiB |

With `untrusted` for ordinary files, one column may take 256 MiB.

## Network

| | Limit |
|---|---|
| Connections to one server | 256 unless you say otherwise |
| Size of a file that is sent | 1 TiB unless you say otherwise |
| Bytes of a task | 64 MiB |
| Bytes of the result of a task | 1 GiB |
| Silence after which a side is given up | 60 seconds |
| Time to connect | 15 seconds |

---

[Back to the overview](README.md)
