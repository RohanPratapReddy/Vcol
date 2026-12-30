# SQL

The most used statements.

> **Status:** draft for version 0.0.0. More: [SQL reference](../reference/sql/README.md).

## Query

```sql
SELECT a, count(*) FROM t WHERE b > 1 GROUP BY a HAVING count(*) > 1 ORDER BY a LIMIT 10;
SELECT * FROM t JOIN u ON u.id = t.u;
SELECT a, rank() OVER (PARTITION BY b ORDER BY c DESC) FROM t;
WITH x AS (SELECT ..) SELECT * FROM x;
EXPLAIN ANALYZE SELECT ..;
```

## Change

```sql
INSERT INTO t (a, b) VALUES (1, 'x'), (2, 'y') RETURNING a;
INSERT INTO t .. ON CONFLICT (a) DO UPDATE SET b = excluded.b;
UPDATE t SET b = 'z' WHERE a = 1;
DELETE FROM t WHERE a = 1;
UPDATE t SET b = 'z' WHERE a = 1 KEEP VERSION 'before';
RESTORE TABLE t TO VERSION 1;
```

## Define

```sql
CREATE TABLE t (id int GENERATED ALWAYS AS IDENTITY PRIMARY KEY, name text NOT NULL, u int REFERENCES u (id));
ALTER TABLE t ADD COLUMN c numeric(10,2);
CREATE VIEW v AS SELECT ..;
DROP TABLE t;
SHOW TABLES;  DESCRIBE t;  SHOW CREATE TABLE t;
```

## Transactions

```sql
BEGIN;  SAVEPOINT s;  ROLLBACK TO s;  COMMIT;  ROLLBACK;
```

## Functions

| | |
|---|---|
| Text | `lower`, `upper`, `length`, `substr`, `replace`, `trim`, `split_part`, `concat_ws`, `regexp_replace` |
| Numbers | `round`, `floor`, `ceil`, `abs`, `mod`, `power`, `random` |
| Dates | `now`, `current_date`, `date_trunc`, `extract`, `to_char`, `age` |
| Null | `coalesce`, `nullif` |
| JSON | `->`, `->>`, `json_set`, `json_build_object`, `json_each` |
| Groups | `count`, `sum`, `avg`, `min`, `max`, `median`, `string_agg`, `json_agg` |

All: [Functions](../reference/sql/functions.md).

---

[Back to the overview](README.md)
