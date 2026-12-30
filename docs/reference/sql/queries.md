# Queries

SELECT and everything in it.

> **Status:** draft for version 0.0.0. The forms on this page were run with the program of this version on Linux.

## SELECT

```sql
SELECT name, price * 1.2 AS gross
FROM items
WHERE price BETWEEN 10 AND 200 AND name ILIKE '%desk%';
```

| Part | Forms |
|---|---|
| Columns | `*`, `t.*`, expressions with `AS name`, `DISTINCT`, `DISTINCT ON (a)` |
| From | tables, views, subqueries, `VALUES`, table functions such as `generate_series(1, 10)` |
| Conditions | `=`, `<>`, `<`, `<=`, `>`, `>=`, `BETWEEN`, `IN`, `LIKE`, `ILIKE`, `IS NULL`, `EXISTS`, `AND`, `OR`, `NOT` |
| Expressions | `CASE WHEN .. THEN .. ELSE .. END`, `COALESCE`, `NULLIF`, `\|\|`, `::type`, `->` and `->>` for JSON |
| Joining results | `UNION`, `UNION ALL`, `INTERSECT`, `EXCEPT` |

`EXPLAIN SELECT ..` shows how a query is worked out, `EXPLAIN ANALYZE` runs it and shows the times.

`PREPARE name AS ..` and `EXECUTE name (values)` run the same command with other values.

## Joins

```sql
SELECT p.name, o.total
FROM people p
LEFT JOIN orders o ON o.person = p.id;
```

`JOIN`, `LEFT JOIN`, `RIGHT JOIN`, `FULL JOIN`, `CROSS JOIN`, with `ON` or `USING (column)`. With `LATERAL` a subquery may use the row to its left:

```sql
SELECT p.name, last.total
FROM people p, LATERAL (SELECT total FROM orders WHERE person = p.id ORDER BY id DESC LIMIT 1) last;
```

## Grouping

```sql
SELECT person, count(*) AS n, sum(total) FILTER (WHERE total > 10) AS large
FROM orders
GROUP BY person
HAVING count(*) > 1;
```

- `GROUP BY ROLLUP (a, b)` adds the sums of the levels above.
- `FILTER (WHERE ..)` counts only some rows of a group.
- `percentile_cont(0.5) WITHIN GROUP (ORDER BY total)` gives the median.
- All aggregates are on the page [functions](functions.md#statistics).

## Windows

```sql
SELECT id, total, sum(total) OVER w AS so_far, rank() OVER (ORDER BY total DESC)
FROM orders
WINDOW w AS (ORDER BY id);
```

`row_number`, `rank`, `dense_rank`, `percent_rank`, `cume_dist`, `ntile`, `lag`, `lead`, `first_value`, `last_value`, `nth_value`, and every aggregate.

## Subqueries

A subquery can stand as a table, as one value, and behind `IN` and `EXISTS`. `WITH` gives one a name, `WITH RECURSIVE` may call itself:

```sql
WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 5)
SELECT i FROM n;
```

## Sorting and limits

```sql
SELECT name, price FROM items ORDER BY price DESC NULLS LAST, name LIMIT 10 OFFSET 20;
```

- Without `ORDER BY` the order of rows is not promised.
- `FOR UPDATE` keeps the rows for a change in the same transaction, `SKIP LOCKED` passes over rows that somebody else has. Together they make a queue.
- `FOR SYSTEM_TIME AS OF` reads an older state: [versions](definitions.md#versions).

---

[Back to the overview](README.md)
