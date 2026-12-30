# Python

The package `vcol`.

> **Status:** draft for version 0.0.0. The programs on this page were run on Linux; the installation commands were not.

## Install

Python 3.9 or newer. From the folder of the repository:

```bash
pip install .                                      # needs a C compiler, cargo, zstd, zlib and OpenSSL
pip install ".[numpy,pandas,arrow]"                # with these packages as well; also: torch, duckdb, all
```

The library is built into the package; an installed `libvcol` is not needed. Vcol itself depends on no other Python package. What has to be there first: [installation](../getting-started/installation.md#requirements).

## First program

```python
from vcol import VColio

VColio.create("sales.vcol", {
    "id": [1, 2, 3],
    "product": ["tea", "coffee", None],
    "price": [3.5, 5.25, 4.0],
})

with VColio("sales.vcol") as t:
    print(len(t), t.columns())                     # 3 ['id', 'product', 'price']
    print(t.schema())                              # {'id': 'i8', 'product': 'text', 'price': 'f8'}
    print(t.read_dict())
```

## Tables and arrays

Reading:

```python
with VColio("sales.vcol") as t:
    t.read_dict(["price"], start=1, count=2)       # {'price': [5.25, 4.0]}
    t.take([0, 2], ["id"])                         # single rows by number: {'id': [1, 3]}
    t.find("id", "2")                              # [1]: the rows with this value, given as text
    t.find("price", "4", "6")                      # [1, 2]: from .. to
    t.filter([("price", ">", 3.9), ("product", "IS_NOT_NULL")])     # [1]: all tests; match_all=False: one is enough
    for batch in t.scan(["id", "price"], batch_size=2):             # a table larger than the memory
        print(batch["id"])
```

`find` takes its values as text, whatever the type of the column is.

Changing. Every call is one change, whole or not at all:

```python
t = VColio("sales.vcol")
t.append({"id": [4], "product": ["milk"], "price": [1.2]})
t.update_rows([0], {"price": [3.75]})
t.delete_rows([2])
t.upsert("id", {"id": [2, 5], "product": ["coffee", "juice"], "price": [5.5, 2.0]})     # replaces 2, adds 5
```

Many batches go through one writer:

```python
w = VColio("sales.vcol").writer("append")
for k in range(10, 13):
    w.write({"id": [k], "product": ["water"], "price": [0.5]})
w.finish()
```

Old values are gone after a change. To keep them, say so before: `versioned=True` makes a version, `keep_days=30` one that ends by itself.

```python
t.update_rows([0], {"price": [4.0]}, versioned=True, label="new price")
number = t.versions()[-1]["version"]
print(t.at(number).read_dict(["price"], count=1))  # {'price': [3.75]}: as it was before that change
```

A list gets its type from its values. A dict says it: `{"kind": .., "values": ..}`. Types with parts, trees, graphs and documents are described in the text of `help(VColio.create)`.

```python
import numpy as np

VColio.create("points.vcol", {"x": np.arange(1000, dtype="i4"), "y": np.linspace(0, 1, 1000)})
a = VColio("points.vcol").to_numpy("y")            # an array with the type of the column
print(a.dtype, a.shape)
```

## pandas and Arrow

```python
import pandas as pd

df = VColio("sales.vcol").to_dataframe()
VColio.from_dataframe("copy.vcol", df)
```

A table can be handed to every library that reads Arrow streams, without a file in between:

```python
import pyarrow as pa

table = pa.table(VColio("sales.vcol"))
print(table.schema.names)
```

Files of other formats are converted by name: CSV, TSV, JSON, JSON lines, `.xlsx`, and with pyarrow Parquet and Arrow.

```python
VColio.convert("sales.vcol", "sales.csv")
VColio.convert("sales.vcol", "sales.parquet")
```

`t.query("SELECT ..")` asks a plain table with DuckDB, if that is installed; the table is called `vcol` there. Database files have [SQL of their own](#databases).

## Databases

```python
from vcol import Db

with Db("shop.vcol", create=True) as db:
    db.exec("CREATE TABLE products (id serial PRIMARY KEY, name text NOT NULL, price numeric(10,2))")
    db.exec("INSERT INTO products (name, price) VALUES (?, ?), (?, ?)", ["tea", 3.5, "coffee", 5.25])
    r = db.exec("SELECT name, price FROM products WHERE price > ? ORDER BY name", [4])
    print(r["columns"], r["rows"])                 # ['name', 'price'] [('coffee', Decimal('5.25'))]

    db.begin()
    db.exec("DELETE FROM products")
    db.rollback()                                  # or db.commit()

    db.doc({"insert": "notes", "documents": [{"_id": 1, "text": "hello"}]})
    print(db.doc({"find": "notes"})["cursor"]["firstBatch"])
```

Values belong into the list, never into the text of the command. `exec` gives a dict with `columns`, `rows`, `changed` (rows added, changed or removed), `last_id` and `notice`.

Key commands take the file for themselves until they are closed:

```python
with Db("shop.vcol") as db:
    keys = db.keys()
    c = keys.connect()
    c.run("SET", "greeting", "hello")
    print(c.run("GET", "greeting"))                # b'hello'
    c.close()
    keys.close()
```

## Errors

What goes wrong in the library is a `VcolError`, a kind of `RuntimeError`, with a message for people. Errors of database calls also have `code`, a number of the [list of errors](../reference/errors.md):

```python
from vcol import VcolError

try:
    Db("missing.vcol")
except VcolError as e:
    print(e.code, e)                               # -2: not found
```

| `code` | Meaning | What to do |
|---|---|---|
| -6 | somebody else has the lock | try again; `Db(path, wait_ms=..)` waits longer |
| -12 | another writer changed the same rows | begin the transaction again |

A file from somebody else is opened only with `open_safe`, which refuses everything that is not a [safe file](../getting-started/concepts.md#safe-files):

```python
import vcol

VColio.create("for_others.vcol", {"id": [1, 2]}, safe=True)
print(vcol.open_safe("for_others.vcol").read_dict())
try:
    vcol.open_safe("sales.vcol")                   # not written with safe=True
except VcolError as e:
    print("refused:", e)
```

## Threads and processes

A `Db` belongs to one thread at a time, and a transaction belongs to the `Db`: give every thread one of its own. Different processes can use one file at the same time.

Whole tasks can run on the threads of the library. The call returns at once, and the result is a future, also for `await`:

```python
import asyncio

task = vcol.work("append", "sales.vcol", rows=[{"id": 20, "product": "tea", "price": 3.0}])
task.result()

async def main():
    await VColio("sales.vcol").later.append({"id": [21], "product": ["tea"], "price": [3.0]})

asyncio.run(main())
```

Tasks that change one file run one after the other, in the order in which they were started.

## Type hints

The package has no type hints yet. Editors show the text of each function; `help(vcol.VColio)` does the same.

---

[Back to the overview](README.md)
