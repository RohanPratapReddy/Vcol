# Streams and batches

Tables and values larger than memory.

> **Status:** draft for version 0.0.0.

## When to use them

- Data that does not fit into memory.
- Data that arrives bit by bit: gather it and write in batches. A commit for every row is slow in any format.
- Values of many megabytes, of which you need a part.

## Writing in batches

```python
w = VColio("sales.vcol").writer("append")
for rows in source:
    w.write(rows)                    # a dict of columns, any number of rows
w.finish()                           # all of it appears now
```

The writer gathers rows until a part is full (1,048,576 rows or 64 MiB) and compresses it. Until `finish` nobody sees anything; `abort` leaves the file as it was. The modes are `new`, `append`, `upsert`, `update` and `delete`. The same in [Rust](../sdk/rust.md), [Go](../sdk/go.md) and [C](../sdk/c.md#streams).

On the command line rows can come through a pipe: `program | vcol append sales.vcol -`.

## Reading in batches

```python
with VColio("sales.vcol") as t:
    for batch in t.scan(["id", "price"], batch_size=65536):
        work(batch["id"], batch["price"])
```

A scan can take a filter, and can begin at any row. Other libraries can take the rows as an Arrow stream: `pyarrow.table(VColio("sales.vcol"))`.

## Long values in pieces

A film or a long text can be read from the middle; only the needed parts are decompressed:

```python
with t.open_value("film", 0) as f:
    f.seek(1_000_000)
    part = f.read(65536)
```

## Limits

- One batch is held in memory, for all of its columns.
- A reader sees the state that was there when it opened the file, however long it reads.
- Upserts and deletions are gathered until the end: they need memory for their keys.

---

[Back to the overview](README.md)
