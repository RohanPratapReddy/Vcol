# Your first database

Create a database file, add rows and ask questions.

> **Status:** draft for version 0.0.0. All examples of this page were run.

## Before you start

You need the program `vcol` ([Installation](installation.md)). There is no server to start: a database is one file, and every program that uses it reads and writes that file by itself.

## Create the file

```bash
vcol init shop.vcol
vcol sql shop.vcol "CREATE TABLE products (
    id    serial PRIMARY KEY,
    name  text NOT NULL,
    price numeric(10,2) CHECK (price >= 0))"
```

## Add rows

```bash
vcol sql shop.vcol "INSERT INTO products (name, price) VALUES ('tea', 3.50), ('coffee', 5.25)"
```

What breaks a rule is refused, and nothing of the command is kept:

```bash
vcol sql shop.vcol "INSERT INTO products (name, price) VALUES ('water', -1)" || echo "refused"
```

## Query

```bash
vcol sql shop.vcol "SELECT name, price FROM products WHERE price > 4 ORDER BY name"
vcol sql shop.vcol "SELECT count(*) AS n, avg(price) AS mean FROM products"
```

From a program, values never belong into the text of a command. They are given beside it, and `?` stands where they go:

```python
from vcol import Db

with Db("shop.vcol") as db:
    r = db.exec("SELECT name, price FROM products WHERE price > ?", [4])
    print(r["columns"], r["rows"])
```

The same file also takes documents and keys:

```bash
vcol doc shop.vcol 'db.notes.insertOne({_id: 1, text: "call the baker"})'
vcol doc shop.vcol 'db.notes.find({_id: 1})'
vcol key shop.vcol SET greeting hello
vcol key shop.vcol GET greeting
```

## Transactions

A command alone is a transaction of its own. Several belong together between `begin` and `commit`:

```python
with Db("shop.vcol") as db:
    db.begin()
    try:
        db.exec("UPDATE products SET price = price + 1 WHERE name = ?", ["tea"])
        db.exec("INSERT INTO products (name, price) VALUES (?, ?)", ["cocoa", 4])
        db.commit()
    except Exception:
        db.rollback()
        raise
```

Whoever reads meanwhile sees the state before, until `commit` is done. If somebody else changed the same rows first, `commit` fails with the code -12 (conflict), nothing was done, and you begin again. `db.begin(True)` takes the lock of the writers at once, so that this cannot happen.

`vcol shell shop.vcol` takes SQL, document and key commands line by line.

## Next steps

- [Concepts](concepts.md): readers, writers and the files beside a file.
- [SQL reference](../reference/sql/README.md) and [database commands](../reference/cli/databases.md).
- The section "Databases" of [your language](../sdk/README.md).

---

[Back to the overview](README.md)
