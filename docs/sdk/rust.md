# Rust

The crates `vcol` and `vcol-sys`.

> **Status:** draft for version 0.0.0. The programs on this page were run on Linux; the installation commands were not.

## Install

The crates are in the repository, not on crates.io. In `Cargo.toml`:

```toml
[dependencies]
vcol = { path = "/path/to/Vcol/crates/vcol" }
```

The build compiles the C library into your program, which takes a few minutes the first time. An installed `libvcol` is not needed, but a C compiler, zstd, zlib and OpenSSL are: see [installation](../getting-started/installation.md#requirements).

## First program

```rust
use vcol::{Column, ScanOptions, Table, Values, Writer};

fn main() -> vcol::Result<()> {
    let mut product = Column::new("product", Values::Bytes(vec![b"tea".to_vec(), b"coffee".to_vec(), Vec::new()]));
    product.valid = Some(vec![true, true, false]); // the last one is null
    let mut w = Writer::new("sales.vcol")?;
    w.write(&[
        Column::new("id", Values::Ints(vec![1, 2, 3])),
        product,
        Column::new("price", Values::Floats(vec![3.5, 5.25, 4.0])),
    ])?;
    w.finish()?; // the file appears now

    let mut t = Table::open("sales.vcol")?;
    println!("{} rows, {:?}", t.rows(), t.col_names());
    let price = t.find_col("price").unwrap();
    println!("{:?}", t.find(price, b"4", b"6")?); // [1, 2]: from .. to, as text
    for batch in t.scan(&ScanOptions::default())? {
        for column in batch? {
            println!("{}: {:?}", column.name, column.values);
        }
    }
    Ok(())
}
```

`Values` has three forms: `Ints` (whole numbers, booleans, dates in the unit of the column, decimals without the point), `Floats`, and `Bytes` (texts and files, and every other type as JSON).

Changes are functions on a path. `apply` does many as one, all or none:

```rust
use vcol::{Change, Column, Op, Values};

vcol::apply(
    "sales.vcol",
    &[
        Op::Update(vec![0], vec![Column::new("price", Values::Floats(vec![3.75]))]),
        Op::Delete(vec![2]),
    ],
    &Change { keep_days: 30, ..Change::default() }, // for 30 days this can be undone
)?;
```

## Ownership

Handles close themselves when they are dropped. A `Scan` borrows its `Table`, so the table cannot be closed or used otherwise while the scan runs. Most calls that read take `&mut self`: one at a time for each handle.

A `Writer` that is dropped without `finish` is aborted: a new file does not appear. Use `Db::close` rather than a drop where you want to see an error.

## Errors

`vcol::Result` has a `VcolError`, a message. The calls of `vcol::db` have a `DbError` with `code`, `is_busy()` (somebody else has the lock, try again) and `is_conflict()` (another writer changed the same rows, begin again). `?` turns the second into the first.

```rust
use vcol::db::{Db, DbOptions};

if let Err(e) = Db::open("missing.vcol", &DbOptions::default()) {
    println!("{} {}", e.code, e.message); // -2: not found
}
```

A file from somebody else is opened with `Table::open_safe`, never with `open`; see [safe files](../getting-started/concepts.md#safe-files).

## Databases

```rust
use vcol::db::{Db, DbOptions, Value};

let mut db = Db::open("shop.vcol", &DbOptions { create: true, ..DbOptions::default() })?;
db.exec("CREATE TABLE products (id serial PRIMARY KEY, name text, price numeric(10,2))", &[])?;
db.exec("INSERT INTO products (name, price) VALUES ($1, $2)", &["tea".into(), Value::Decimal("3.50".into())])?;
for row in db.exec("SELECT name, price FROM products WHERE price < $1", &[4.into()])? {
    println!("{row:?}"); // [Text("tea"), Decimal("3.50")]
}
db.begin()?;
db.exec("DELETE FROM products", &[])?;
db.rollback()?; // or db.commit()?
db.close()?;
```

Values belong into the slice, never into the text of the command. `db.doc` takes document commands, `db.keys` key commands.

## File systems

Folders and files inside one file; see the [guide](../guides/file-systems.md).

```rust
use vcol::fs::FileSystem;

FileSystem::make("docs.vcol", "")?;
let fs = FileSystem::open("docs.vcol", "")?;
fs.folder("/notes", "")?;
fs.put("/notes/a.txt", b"hello")?;
assert_eq!(fs.read("/notes/a.txt")?, b"hello");
fs.close()?;
```

## Threads

`Table`, `Writer` and `Db` are `Send`, not `Sync`: they can move to another thread, and each thread that works at the same time opens its own.

Work can go to the threads of the library. A `Task` or `Job` is waited for with `wait()`, or with `.await` in any runtime:

```rust
let task = vcol::workers::start(r#"{"op":"count","path":"sales.vcol"}"#)?;
println!("{}", task.wait()?);
let job = vcol::workers::spawn(None, || 6 * 7)?;
println!("{}", job.wait()?);
```

## Features

The crate has no Cargo features: everything is always there. These variables change the build:

| Variable | Meaning |
|---|---|
| `CC` | the C compiler |
| `VCOL_ZSTD_PREFIX`, `VCOL_OPENSSL_PREFIX`, `VCOL_ZLIB_PREFIX` | folders in which these libraries are, with `include` and `lib` |
| `VCOL_STATIC_ZSTD=1` | takes the static zstd |

## `vcol-sys`

The raw functions of the C library, for what the crate `vcol` does not have. Everything in it is `unsafe`, and the rules are those of the [C API](../reference/c-api/README.md). It declares the functions that `vcol` needs, not all of `vcol.h`.

---

[Back to the overview](README.md)
