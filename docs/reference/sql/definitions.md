# Definitions

Tables, views, indexes and rules.

> **Status:** draft for version 0.0.0. The forms on this page were run with the program of this version on Linux.

## Tables

```sql
CREATE TABLE people (
  id    int GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
  name  text NOT NULL,
  email text UNIQUE,
  born  date CHECK (born > '1900-01-01')
);
```

| Command | Does |
|---|---|
| `CREATE TABLE t AS SELECT ..` | a table from a result |
| `CREATE TABLE t (LIKE other)` | the same columns as another one |
| `CREATE TEMP TABLE t (..)` | only for this connection |
| `ALTER TABLE t RENAME TO u` | another name |
| `DROP TABLE t` | removes it |
| `COMMENT ON TABLE t IS '..'` | a remark |
| `SHOW TABLES`, `DESCRIBE t`, `SHOW CREATE TABLE t` | what is there |

**Several databases** can be in one file: `CREATE DATABASE z`, `USE z`, `SHOW DATABASES`.

**Partitions.** A large table can be cut by a date or a number. Old parts are then passed over when a query does not need them:

```sql
CREATE TABLE visits (day date, page text) PARTITION BY RANGE (day) STEP MONTH;
SHOW PARTITIONS FROM visits;
```

`STEP` takes `YEAR`, `MONTH`, `DAY`, `HOUR` or a number.

## Columns

```sql
ALTER TABLE people ADD COLUMN city text;
ALTER TABLE people RENAME COLUMN city TO town;
ALTER TABLE people ALTER COLUMN town SET NOT NULL;
ALTER TABLE people DROP COLUMN town;
```

- The types are on the page [data types](../data-types.md).
- A computed column: `gross numeric(10,2) GENERATED ALWAYS AS (net * 1.2) STORED`.
- `DEFAULT` takes a constant or a sequence: `CREATE SEQUENCE s`, `DEFAULT nextval('s')`.
- A type of its own: `CREATE TYPE mood AS ENUM ('good', 'bad')`.

## Views

```sql
CREATE VIEW adults AS SELECT * FROM people WHERE born < DATE '2008-01-01';
DROP VIEW adults;
```

A view is a query with a name. It is worked out each time it is read.

## Indexes

There is nothing to build. Every chunk of a column knows its smallest and largest value, and searches pass over chunks that cannot match. Sorted or nearly sorted columns are therefore the fastest to search. `CREATE INDEX` is accepted so that scripts of other databases run, and says that nothing was built. `CREATE UNIQUE INDEX` becomes a rule that values are different.

## Rules

| Rule | Says |
|---|---|
| `NOT NULL` | there has to be a value |
| `UNIQUE (a, b)` | no two rows with the same values |
| `PRIMARY KEY (a)` | both together, once for a table |
| `CHECK (expression)` | the expression is not false |
| `REFERENCES people (id)` | the row over there exists, and cannot be deleted while it is used |

```sql
ALTER TABLE orders ADD CONSTRAINT positive CHECK (total >= 0);
ALTER TABLE orders DROP CONSTRAINT positive;
```

A rule that is added is tested with all rows that are there. In a `CHECK`, write a date as plain text, as above: `DATE '1900-01-01'` is refused there.

## Versions

A change can keep the state before it **inside the file**. Say so at the end of the command:

```sql
UPDATE items SET price = 20 WHERE id = 1 KEEP VERSION 'before the sale';
```

| Command | Does |
|---|---|
| `.. KEEP VERSION ['label']` | behind `INSERT`, `UPDATE`, `DELETE`: keeps the state before the change |
| `SHOW VERSIONS FROM t` | lists them |
| `SELECT .. FROM t FOR SYSTEM_TIME AS OF 1` | reads the state before change 1 |
| `DIFF TABLE t FROM 1` | what has changed since |
| `RESTORE TABLE t TO VERSION 1` | makes it the present state again |
| `DROP VERSIONS OF t BEFORE 2` | removes older ones |

**Beside the file** whole versions with branches can be kept: `CREATE VERSIONS`, `CREATE BRANCH b`, `SHOW BRANCHES`, `SELECT .. FOR VERSION AS OF 'main'`. See [Versions](../../guides/versions.md).

`CREATE VERSIONS` fails when the file has a partitioned table.

---

[Back to the overview](README.md)
