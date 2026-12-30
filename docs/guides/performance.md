# Performance

Make files smaller and work faster.

> **Status:** draft for version 0.0.0. The advice follows from how the format works; no measurements were made for this page.

## Measuring first

`vcol COMMAND --metrics` shows the time and the bytes of each step, `EXPLAIN ANALYZE` those of a query, and `vcol du FILE` where the bytes of a file are. Measure with your own data, and more than once: the second time the system has the file in memory.

## Options when writing

| You want | Do |
|---|---|
| A smaller file | `optimize=1` or `2`, a higher `level`; writing takes much longer |
| Faster writing | `level=1`; negative levels do not compress |
| Faster searches in one column | sort by it: `cluster_by` |
| Faster reading of parts of a very large table | [a set of partitions](partitions.md) |

Write many rows at once. A thousand appends of one row are far slower than one append of a thousand.

## Reading less

- Name the columns that you need. The others are not read.
- Give the condition to Vcol and do not filter afterwards.
- Take single rows by number with `take`; it reads only their parts.
- Keep a table open when you ask it often.

## Memory

- Read large tables [in batches](streams-and-batches.md).
- A database command has 256 MiB; `SET memory_limit` changes it.
- `VCOL_THREADS` limits the threads, and with them the memory for decompression.

## Databases

- Put many small commands into one transaction: every commit waits for the disk.
- Prepared commands and parameters save the work of reading the text.
- Triggers run for every row.
- After very many changes `vcol fold FILE` writes them into the columns, and reading is as fast as before.
- Avoid network drives.

---

[Back to the overview](README.md)
