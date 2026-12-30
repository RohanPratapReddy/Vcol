# Rust

The most used calls.

> **Status:** draft for version 0.0.0. More: [Rust](../sdk/rust.md). The calls are those of its tested examples.

## Write

```rust
let mut w = Writer::new("t.vcol")?;
w.write(&[Column::new("id", Values::Ints(vec![1, 2]))])?;
w.finish()?;
vcol::apply("t.vcol", &[Op::Delete(vec![1])], &Change { keep_days: 30, ..Change::default() })?;
```

## Read

```rust
let mut t = Table::open("t.vcol")?;
t.rows();  t.col_names();
let c = t.find_col("price").unwrap();
t.find(c, b"4", b"6")?;                     // rows from .. to
for batch in t.scan(&ScanOptions::default())? { let columns = batch?; }
```

## Database

```rust
let mut db = Db::open("shop.vcol", &DbOptions { create: true, ..DbOptions::default() })?;
for row in db.exec("SELECT name FROM t WHERE id = $1", &[1.into()])? {}
db.begin()?;  db.commit()?;                 // or db.rollback()?
db.close()?;
```

## Errors

`VcolError` has `message`; `DbError` also `code`, `is_busy()` (try again) and `is_conflict()` (begin again). Files from strangers: `Table::open_safe`.

---

[Back to the overview](README.md)
