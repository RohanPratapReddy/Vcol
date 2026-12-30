# Changing data

INSERT, UPDATE, DELETE and transactions.

> **Status:** draft for version 0.0.0. The forms on this page were run with the program of this version on Linux.

A command changes all of its rows or none. When a row is refused, the message names the table, the row and the rule; up to 20 refused rows are listed and the others counted.

## INSERT

```sql
INSERT INTO items (name, price) VALUES ('Chair', 60), ('Shelf', 45) RETURNING id;
INSERT INTO items (name, price) SELECT name, price FROM old_items;
```

When a row with the same key is there already:

```sql
INSERT INTO stock (item, n) VALUES (7, 5)
ON CONFLICT (item) DO UPDATE SET n = stock.n + excluded.n;
```

`excluded` is the row that was to be added. `ON CONFLICT DO NOTHING` leaves the old one.

Many rows go in faster in one command than in many: `COPY items FROM 'items.csv' WITH CSV HEADER` or [`vcol import`](../cli/convert.md#vcol-import).

## UPDATE

```sql
UPDATE items SET price = price * 1.05 WHERE name = 'Desk' RETURNING id, price;
UPDATE items SET price = n.price FROM new_prices n WHERE n.id = items.id;
```

## DELETE

```sql
DELETE FROM items WHERE price IS NULL;
DELETE FROM orders USING people p WHERE p.id = orders.person AND p.closed;
TRUNCATE log;
```

**What a change removes is gone.** The old values cannot be read any more when the command returns, and their bytes leave the file shortly afterwards. To keep the state before the change, end the command with [`KEEP VERSION`](definitions.md#versions).

## MERGE

```sql
MERGE INTO stock s USING delivery d ON s.item = d.item
WHEN MATCHED THEN UPDATE SET n = s.n + d.n
WHEN NOT MATCHED THEN INSERT (item, n) VALUES (d.item, d.n);
```

`MERGE .. RETURNING` is refused.

## Transactions

```sql
BEGIN;
UPDATE accounts SET amount = amount - 100 WHERE id = 1;
SAVEPOINT half;
UPDATE accounts SET amount = amount + 100 WHERE id = 2;
COMMIT;
```

- `COMMIT` keeps everything since `BEGIN`, `ROLLBACK` drops it. `ROLLBACK TO half` goes back to the savepoint.
- Definitions such as `CREATE TABLE` belong to the transaction as well.
- Without `BEGIN` every command is a transaction of its own.
- A finished `COMMIT` is on the disk.
- Others see the state before it until `COMMIT`. Readers never wait, writers wait for each other.
- A transaction that lost against another one fails with `conflict`; run it again from `BEGIN`.

---

[Back to the overview](README.md)
