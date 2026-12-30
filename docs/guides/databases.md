# Databases

Tables, rules, transactions and maintenance in one file.

> **Status:** draft for version 0.0.0. The commands on this page were run on Linux.

A database file holds several tables with rules and transactions. There is no server: programs open the file.

## Creating a database

```bash
vcol init shop.vcol
vcol init shop.vcol --help      # also out of a plain file
```

In a package: `Db("shop.vcol", create=True)` in Python, and the like in the [others](../sdk/README.md). One file can hold several databases: `CREATE DATABASE archive`, `USE archive`.

## Tables and rules

```sql
CREATE TABLE products (
  id    int GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
  name  text NOT NULL,
  price numeric(10,2) CHECK (price >= 0)
);
INSERT INTO products (name, price) VALUES ('tea', 3.50), ('coffee', 5.25);
SELECT name FROM products WHERE price > 4;
```

Rules are tested at every change. A command that breaks one changes nothing and lists the rows that were refused. All commands: [SQL reference](../reference/sql/overview.md). [Documents and keys](documents-and-keys.md) can live in the same file.

## Transactions

`BEGIN` .. `COMMIT` makes several commands one. Others see all of it or nothing. When the computer stops in the middle, the file is as it was before `BEGIN`.

- Readers never wait and are never waited for.
- One transaction at a time writes to a file; the next ones wait in order, 10 seconds unless you say otherwise.
- Two transactions that change the same row: the second one fails with `conflict` and has to begin again.
- Keep transactions short, and never wait for a person inside one.

## Indexes and lookups

There are none to build or to choose. Searches use the bounds that every part of a column has. A search for one row in a column whose values lie in order reads a few kilobytes; in a column without any order it reads the whole column. When a table is searched by one column most of the time, add rows in the order of that column, or cut the table with `PARTITION BY RANGE`.

## Checkpoints and cleanup

Small commits go into `shop.vcol.wal` first and move into the file at 4 MiB, after 1,000 transactions, or when the last program closes it. `vcol checkpoint shop.vcol` does it now.

**The `.wal` file is part of the data.** Do not delete it, and do not copy the file with ordinary tools while a program has it open.

Space of deleted rows is given back by itself after a while; `vcol vacuum shop.vcol` does it now.

## Backup

```bash
vcol backup shop.vcol copy.vcol
```

It copies one finished state while others go on working. More in [Backup and recovery](backup-and-recovery.md).

---

[Back to the overview](README.md)
