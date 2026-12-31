# vcol

**vcol** is a compact, append-friendly, integrity-verified columnar storage format (`.vcol` v5) implemented as an OS- and compiler-neutral **C11 library (`libvcol`)**, with thin native bindings for **Python, C++, Rust, and Go**.

It is designed for:
- **Small files** via adaptive per-column transforms, entropy coders, learned dictionaries, and specialized codecs.
- **Fast parallel reads** with column projection, chunk pruning, sparse row gather, and auto-scaling read-ahead.
- **Zero-rewrite appends** for both new rows (segments) and new columns (column groups).
- **End-to-end integrity & recovery** with 3-section SHA-256 checksums, mirrored footers, optional Cauchy Reed-Solomon FEC (`FEC5`), and detached Ed25519 signatures.

---

## `.vcol` File Layout (footer versions 5 and 6)

Every file starts with 256 bytes that say what it is, what may be done with it, how large it must be, which types are in it, and where its checksums and repair bytes are:

| Byte offset | Size | Field |
| :--- | :--- | :--- |
| `0..33` | 34 B | `"volumetric columnar storage format"` |
| `34..49` | 16 B | version, `v0000.0000.00000` |
| `50..55` | 6 B | kind (encrypted, partition, archive, database, log, checkpoint), state (grows, version, diff), permissions, zeros |
| `56..87` | 32 B | one bit for each type that may be in the file |
| `88..111` | 24 B | size of the file, rows, columns |
| `112..207` | 96 B | SHA-256 of the header, of the metadata, digest of the data |
| `208..255` | 48 B | start and size of the repair bytes of header, metadata and data |
| `256..319` | 64 B | only in partition files and external versions: salt and id |

Then for each table: its header (columns, partitions), a copy of the footer, metadata, compressed chunks, master table, a footer of 72 bytes, and behind them, when asked for, a signature, a seal and `FEC5` repair bytes. Files written before this header are refused by name: export them with the program that wrote them.

---

## Core Capabilities

- **Adaptive compression & specialized codecs**
  - Numeric, boolean, decimal, char, nominal/ordinal label, and UTF-8 text columns.
  - **Time-tree (`DTR5`):** dynamic unique-value hierarchical tree for datetimes (year down to attoseconds), storing only levels present in the data.
  - **Structured strings:** `URL5`, `EML5`, and `PHN5` over a shared host registry (`HST5`) with domain and calling-code lookups.
  - **Unstructured JSON / YAML:** columnar shredding, uniform object-array lifting (`TableRef`), subtree deduplication (`DPL5`), dynamic-key churn guard, lossless YAML sidecar (`RYM5`), and path predicate pushdown (`w5set_doc_find`).
  - **Tensors & media:** arrays, tensors (GS-RVQ / patch codecs), images, audio, and video.
- **Zero-rewrite appends & atomic mutations**
  - Append rows (`w5_append`) as new container segments and new columns (`w5_append_columns`) as new column groups without rewriting existing bytes.
  - The list of segments stands in pages with the smallest and largest value of up to 8 columns, so an append writes only the pages that changed, and a search by number or time passes over segments without opening them.
  - Atomic mutations: `w5_update`, `w5_delete`, `w5_delete_rows` (sparse IDs), `w5_upsert` (key-based merge/dedup), `w5_compact`, and crash recovery (`w5box_repair`).
- **Changes & versions**
  - Every change is appended as a small segment under one trailer: it happens at once or not at all. A fold (`w5_compact`, or by itself) writes the table again without them.
  - Changes are permanent by default. Overwritten and deleted values cannot be read any more when the call returns. Their bytes leave the file in one rewrite, which is compared with the file before it takes its place: when the file was left alone for a while, when the program ends, before it is signed or sealed, when many changes wait, or with `w5_compact`. Copies and backups never contain them. A program that was killed leaves them in the file until it is changed again; `vcol stat` and `vcol verify` say so. `purge = W5_PURGE_NOW` removes them before the call returns. `keep_days = n` (off by default) is a net for mistakes: what the change deletes or replaces can be got back for n days.
  - Readers and writers do not wait for each other: whoever opens a file while it is changed reads its last finished state. Writers take turns, first come, first served.
  - `versioned = 1` keeps the table as it was before the change, whole or only a scope of it (rows x columns, by row id or by tests): `w5_versions`, `w5set_open_at`, `w5_diff`, `w5_restore`, `w5_versions_drop`, `w5_scope_save`. A scope may name a place inside documents (`doc.orders[].sku`).
  - Old values are stored as differences where that is smaller; `w5_versions_pack` rewrites all history as small as possible.
  - More changes: `w5_update_rows` (rows in any order) and `w5_drop_columns`. Several writers can append at once: each encodes by itself and only the last step waits.
- **Old object dumps made safe**
  - `vcol import x.pkl x.vcol` reads Python `pickle` and `marshal`, Java serialization, Node's `v8.serialize` and Go `gob` as graphs of objects. Every step is written down and none is done: nothing is imported or called, and the dump itself is not stored.
- **Code that nothing runs**
  - Methods of classes as values of a column: words, names, constants and catches, checked when they are written and when they are read. No reader, writer or tool executes them, and there is no option for it.
  - `vcol.code_of(cls)` takes them from a live class without calling it (words for CPython 3.14; for other versions the names, the constants and the reason), `vcol code FILE [METHOD]` lists them, `--touches` shows what they would reach for.
- **Streaming, query pushdown & interop (C11 backend)**
  - **Introspection & stats:** `w5_version`, `w5_capabilities`, `w5set_stats`, `w5set_col_info`, `w5_schema_diff`, `w5_schema_compatible`.
  - **Streams in batches:** `W5Scan` reads chosen columns in batches limited by rows and bytes, with a filter and `w5scan_seek`; `W5StreamWriter` takes batches of any size and gathers them into large segments (modes: new, append, upsert, update, delete). A new table appears under its name only at `w5sw_finish`; `w5sw_abort` leaves the old one. `w5sw_push_scan` copies one table into another.
  - **Streams in pieces:** one long text or file is read with `w5blob_open` / `w5blob_read` / `w5blob_seek` (only the needed chunks are decoded) and written with `w5sw_begin` / `w5sw_more` / `w5sw_end`. Python: `scan`, `writer`, `open_value`, `copy`; Go: `Scan`, `NewWriter`, `OpenValue`; Rust: `scan`, `Writer`, `open_value`.
  - **Many operations in one call:** `w5set_read_ranges` (many ranges of rows and columns), `w5set_find_many` (many keys in one pass) and `w5_apply` (many appends, updates, deletes and upserts as one change: all or none, at most one version). Python: `read_ranges`, `find_many`, `apply`; Go: `ReadRanges`, `FindMany`, `Apply`; Rust: `read_ranges`, `find_many`, `apply`.
  - **Sparse gather & compound filter:** `w5set_take` and `w5set_filter` (`EQ`, `NE`, `LT`, `LE`, `GT`, `GE`, `BETWEEN`, `IS_NULL`, `IS_NOT_NULL`, `PREFIX` with `AND`/`OR`).
  - **Arrow C Data Interface:** zero-copy `w5set_export_arrow` and `w5_write_arrow` (ABI-stable structs, zero external dependency).
  - **Arrow streams:** `w5_arrow_stream` and `w5sw_push_arrow_stream`; in Python a table can be handed to any library that reads `__arrow_c_stream__` (pyarrow, polars), and `writer().write_arrow(...)` takes theirs.
  - **Trees and graphs in Arrow:** lists of structs with the extension names `vcol.tree` and `vcol.graph`, so pyarrow, pandas and Parquet files hold typed nodes and edges and bring the same table back; programs that do not know the names see ordinary lists.
  - **Documents as typed Arrow columns:** `w5set_export_arrow_docs(..., paths = 1, ...)` (Python: `table.arrow(paths=True)`) gives a struct with one column per path, straight from the shredded columns.
  - **Virtual I/O (`W5IO`):** callback vtable (`pread`, `pwrite`, `size`, `close`) via `w5r_open_io` for S3, GCS, HTTP range requests, or encrypted/in-memory streams.
- **Verification & security**
  - Optional `FEC5` Reed-Solomon error correction (`w5_fec_add`, `w5_fec_verify`, `w5_fec_repair`) and detached Ed25519 signatures (`w5_keygen`, `w5_sign`, `w5_check_sig`).
  - Independent zero-shared-code checking reader (`vcol/src/backend/utils/checks/check.c`) verified against `vcol.c` on all conformance vectors.
- **Cross-platform OS & compiler support**
  - **Linux** (`x86_64`, `arm64`), **macOS** (`arm64`), **BSD** (FreeBSD/OpenBSD/NetBSD/DragonFlyBSD), and **Windows NT** (`x64`, MSVC/`clang-cl` & MinGW UCRT64) via a unified `v9_*` OS/threading/atomic layer in `vcol.h`.

---

## Installation & Quickstart

### Prerequisites
- C11 compiler (`gcc`, `clang`, or MSVC/`clang-cl`)
- **zstd** (with `ZDICT`), **zlib**, and **OpenSSL `libcrypto`**

### C / C++

Build and install with CMake (exports `vcol::vcol`, `vcolConfig.cmake`, and `vcol.pc`):

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
sudo cmake --install build
```

Or with Make:

```bash
make -f vcol/Makefile all
sudo make -f vcol/Makefile install PREFIX=/usr/local
```

```cpp
// main.cpp (vcol.h includes extern "C" guards for C++)
#include <iostream>
#include <vcol.h>

int main() {
    char err[256] = {};
    W5Many *s = w5set_open("data.vcol", 2, err, sizeof err);
    if (!s) { std::cerr << err << "\n"; return 1; }
    std::cout << w5set_rows(s) << " rows, " << w5set_ncols(s) << " cols\n";
    w5set_close(s);
}
```

```bash
c++ -std=c++20 main.cpp $(pkg-config --cflags --libs vcol) -o main
```

Package manager recipes live under [`packaging/`](packaging/) (`vcpkg/`, `conan/`, `homebrew/`).

### Python (`VColio`)

```bash
pip install .                          # builds vcol._vcol C extension
pip install ".[numpy,pandas,arrow,torch,duckdb]"   # optional adapters
```

```python
from vcol import VColio, configure, patch_all

configure(untrusted=True)              # 256 MiB per-column cap, no mmap, every table verified before its first value
VColio.create("data.vcol", {"id": [1, 2, 3], "name": ["a", "b", None]})

with VColio("data.vcol") as t:
    print(t.inspect())
    rows = t.read_dict()
    hits = t.find("id", "2")
    rel = t.query("SELECT * FROM vcol WHERE id >= 2")

VColio.convert("data.vcol", "data.parquet")   # csv, tsv, json, jsonl, xlsx, parquet, arrow, flatbuffer
patch_all()                                   # enables pd.DataFrame(t), np.array(t), torch.tensor(t), duckdb.read_vcol
```

### Rust

Workspace crates live in [`crates/vcol-sys`](crates/vcol-sys/) (raw FFI) and [`crates/vcol`](crates/vcol/) (safe wrapper):

```rust
use vcol::Table;

fn main() -> vcol::Result<()> {
    let mut tbl = Table::open("data.vcol")?;
    println!("{} rows, {:?}", tbl.rows(), tbl.col_names());
    tbl.verify()?;
    Ok(())
}
```

### Go

The Go cgo module lives in [`go/`](go/) (requires `libvcol` via `pkg-config`):

```go
package main

import (
    "fmt"
    "log"
    "github.com/RohanPratapReddy/Vcol/go"
)

func main() {
    tbl, err := vcol.Open("data.vcol")
    if err != nil {
        log.Fatal(err)
    }
    defer tbl.Close()
    fmt.Printf("%d rows, %v\n", tbl.Rows(), tbl.ColNames())
}
```

---

## The program `vcol`

For a terminal on Linux, macOS, BSD and Windows (PowerShell, cmd.exe). It works on `.vcol` files only. `make -f vcol/Makefile cli` builds it, `install` and CMake install it.

```bash
vcol import people.csv people.vcol            # CSV, JSON lines, dumps of PostgreSQL, MySQL, SQLite, MongoDB, Redis
vcol head people.vcol                         # also cat, tail, wc, ls, schema, grep, find, cut, diff, du
vcol init shop.vcol                           # a database file with many tables
vcol sql shop.vcol "SELECT count(*) FROM orders"
vcol doc shop.vcol 'db.users.find({age: {$gt: 30}})'
vcol key shop.vcol SET greeting hello
vcol-query shop.vcol                          # the same commands as a small program of its own, here line by line
vcol shell shop.vcol                          # all three languages, line by line
vcol step orders.vcol waiting --event paid    # what a stored state machine does next; nothing is run
vcol replica shop.vcol serve shop.sock        # copies follow the file (vcol replica COPY.vcol follow NAME shop.sock) and one can take over
vcol verify shop.vcol
vcol help            # every command; vcol help COMMAND: its options
```

---

## Docker

```bash
docker build -f vcol/src/backend/porting/docker/Dockerfile -t vcol .
docker run --rm -v "$PWD:/data" --user "$(id -u):$(id -g)" vcol head sales.vcol      # any command of vcol
docker compose -f vcol/src/backend/porting/docker/compose.yaml up --build               # the workers as a service
curl --unix-socket /run/vcol/vcol.sock http://vcol/work -d '{"op":"count","path":"/data/sales.vcol"}'      # in a container with the volume of the socket
```

The service takes the tasks of the workers (below) as JSON over HTTP, so any language can use it without a package. It listens on a socket file; on a port only with a token, and without TLS. `docker stop` lets what has begun finish. What else to know, such as locks on Docker Desktop, stands in `vcol/src/backend/porting/docker/docker.h`.

---

## Over the network

```bash
vcol keygen server --pq          # on the server; prints the fingerprint. Each client makes a pair of its own
echo "3f..e1 rw sales" > clients.txt                                                  # FINGERPRINT RIGHTS [FOLDER]
vcol net serve data --key server.key --clients clients.txt --listen :8266             # without --listen only this machine

vcol net ls  host --key me.key --server server.pub
vcol net get host sales.vcol --key me.key --server server.pub                         # put sends one
vcol net sql host shop.vcol "select count(*) from orders" --key me.key --server server.pub
```

Only what the other side does not have yet is sent: after an append, `get --force` and `put --force` move the new pieces, not the whole file. Every piece is compared with its SHA-256, and a broken transfer goes on where it stopped.

Rights: `r` read, `w` change, `u` send files, `f` follow a database as a live copy (`vcol net follow`). From Python, JavaScript, Java, Go and Rust it is the task `net` of the workers, for example `{"op":"net","do":"get","address":"host","key":"me.key","server":"server.pub","path":"sales.vcol","to":"sales.vcol"}`.

Everything is encrypted, and both sides prove who they are with keys (ML-DSA; X25519 with ML-KEM-768 for each connection). **The protocol is our own and nobody from outside has examined it yet: put it behind a VPN or a firewall when it matters.** Give `u` only to those whose files you would open. Browsers and database programs cannot speak it.

---

## Workers: many tasks at once

A task is started and the call returns at once; the library does it in its own threads, as many as the computer has room for at that moment. Changes of one file are done in the order in which they were started, and a program that ends normally finishes what it started. Tasks take and give JSON; all of them stand in `vcol/src/backend/workers/workport.h`.

```python
t = vcol.work("append", "sales.vcol", rows=[{"id": 7, "price": 9.5}])
t.result()                                             # or: await t
```

```bash
echo '{"op":"count","path":"sales.vcol"}' | vcol work   # one task a line, one result a line
```

Go: `vcol.Work`, Rust: `vcol::workers::start`, Java: `Workers.start`, JavaScript: `await work(..)`.

DataFrames and arrays go in as they are, without JSON; every call of a package can be a task:

```python
await table.later.append(df)                           # any method; df is copied, so it may be changed at once
vcol.submit(table.read_columns, ["price"]).result()    # any function; work={"copy": False} for large data that stays as it is
```

Java: `Workers.append(path, null, columns)`, `Workers.submit(() -> table.read("price"), null)`. Rust: `vcol::workers::spawn(Some(path), move || ..)`. Go: `vcol.WorkWith(path, data, func(d Data) error { .. })`. JavaScript: every call that gives a promise is a task already.

A program in Go starts with `func main() { vcol.Main(run) }` and ends early with `vcol.Exit(code)`: Go does not tell a library that the program ends. The other languages need nothing.

## Archives: a folder as one file

A whole folder becomes one small `.vcol` file. Single files are read, searched, added, replaced and removed while it stays packed, and every file comes back byte for byte.

```bash
vcol archive docs.vcol pack docs
vcol archive docs.vcol cat notes/plan.md        # only what it needs is unpacked
vcol archive docs.vcol grep "to do" notes
vcol archive docs.vcol put plan.md notes/plan.md
vcol archive docs.vcol unpack out               # vcol help archive: the rest
```

```python
vcol.Archive.pack("docs", "docs.vcol")
with vcol.Archive("docs.vcol", write=True) as a:
    a.read("notes/plan.md")
    a.put("notes/new.md", b"text")
```

Go: `vcol.PackArchive`, `vcol.OpenArchive`. Rust: `vcol::archive`. Java: `Archive.pack`, `Archive.open`. JavaScript: `Archive.pack`, `await Archive.open(..)`. As a task: `vcol.work("archive", "docs.vcol", do="list")`.

An archive from somebody else is read by a process that is locked in and can do nothing but send bytes back (Linux, macOS, FreeBSD, OpenBSD; not Windows). It is read, never changed:

```bash
vcol archive theirs.vcol unpack out --untrusted
```

```python
vcol.box_program("/usr/local/bin/vcol")          # or VCOL_BOX in the environment; the program vcol needs neither
with vcol.Archive("theirs.vcol", untrusted=True, seal_keys=["them.pub"]) as a:
    a.unpack("out")
```

The other languages take the same options in `open`: `untrusted`, `seal_keys`, `seal_password`, `need_seal`, `min_seal` (JavaScript: `sealKeys` ..).

Deleted and replaced bytes are written over with zeros. Flash memory, snapshots and copying file systems may still keep old sectors, also those of the key of a journal: where that matters, encrypt the disk.

Reports have a list `notes`: single files that could not be read or written while the rest was done. The program ends with an error code then.

## Versions beside a file: branches

A table, a database file or a set of partition files can have branches, like code: `main`, `dev`, `staging`. Only what changed is stored, in the folder `sales.versions` beside `sales.vcol`.

```bash
vcol ver sales.vcol init
vcol ver sales.vcol branch dev
vcol set sales.vcol@dev price=9.5 -w "id = 7"      # changes of a branch, as with any file
vcol ver sales.vcol commit dev -m "new price"
vcol ver sales.vcol compare main dev
vcol ver sales.vcol merge dev --into main          # cell by cell; vcol help ver: the rest
```

```python
v = vcol.Versions.init("sales.vcol")
v.branch("dev")
v.commit("new price", branch="dev")
v.merge("dev", into="main")
vcol.VColio("sales.vcol@dev")                          # reads a version like a file
```

Go: `vcol.InitVersions`, Rust: `vcol::versions`, Java: `Versions`, JavaScript: `Versions`. As a task: `vcol.work("family", "sales.vcol", do="status")`. This has nothing to do with the versions inside one file (`vcol log`, `vcol restore`).

## Permissions of a file

`vcol perms sales.vcol --set append-only`, or `readonly`, `no-delete`, `inbox`, `locked`, or letters of `rwacduvp` (read, write, append, create, delete, update, version, partitions). They stand in the file and go with it. They keep programs from mistakes, not people from the file: against people there are seals.

## Structs, enums, complex numbers, fractions, bytes

```python
from fractions import Fraction

vcol.VColio.create("trips.vcol", {
    "place": {"kind": "struct", "values": [{"x": 4.9, "y": 52.4}, None], "fields": {"x": "f8", "y": "f8"}},
    "state": {"kind": "enum", "values": ["open", "paid"], "names": ["open", "paid", "sent"]},
    "z": [1 + 2j, 3 - 1j],
    "share": [Fraction(1, 3), Fraction(2, 7)],
    "key": [b"\x01\x02", b""],
})
```

Every field is a column of its own: `place.x` can be read, searched and filtered alone (`vcol cut trips.vcol -c place.x -w "place.x > 4"`). In Go and Rust a column has a kind and a form for this, in Java `Column.structs`, `enums`, `complex`, `fractions`, `bytes`, in JavaScript `{kind: 'struct', values: [..]}`.

## Log, audit trail, crash reports

Off until asked for. Values of tables, commands, keys and passwords are never written.

```bash
VCOL_LOG=info,wal=trace VCOL_LOG_DIR=/var/log/app  program     # what the library does; without the folder: stderr
VCOL_AUDIT=/var/log/app/audit.jsonl                program     # every change, signature, encryption, export: on the disk before the call returns
VCOL_CRASH=/var/log/app/crash.txt                  program     # C and Python; refused where a runtime handles signals itself (Go, Rust: vcol::log::crash_to)
```

```python
import logging, vcol
vcol.log_to(logging.getLogger("vcol"), "info")                 # Go: vcol.LogTo(slog.Default(), "info"), Rust: vcol::log_to(Some("info"), |r| ..)
vcol.audit_start("audit.jsonl", key="private.pem", actor="billing job")
```

C programs use `logging/logging.h`, `logging/audit/audit.h` and `logging/crash/crash.h`.

---

## Testing & Verification

```bash
# C library tests + independent checker cross-check
make -f vcol/Makefile all vectors check

# Threads and processes against each other, log, audit, crash reports, replication, the program vcol (not on Windows)
make -f vcol/Makefile check-system

# Same under AddressSanitizer + UndefinedBehaviorSanitizer
make -f vcol/Makefile asan

# The library's own checks of lock order, open memory and handles used by two threads
make -f vcol/Makefile watch

# Rust crates
cargo test

# Go module (requires installed libvcol / PKG_CONFIG_PATH)
(cd go && go test -v ./...)
```

---

## Repository Layout

```text
vcol/src/backend/       vcol.h, vcol.c (the C11 library: one unit that includes core/ codec/ parse/ write/ read/ table/ safe/ utils/ logging/ db/ porting/), utils/checks/check.c (independent reader), porting/python/pyport.c (Python bridge)
vcol/src/backend/utils/ utils.h, utils.c (schemas, batches, atomic files, datasets, masking; part of vcol.c)
sdks/python/            Python package (vcol.py, setup.py, libzstd.py)
sdks/js, sdks/java/     Node.js and Java packages
apps/                   apps with pages (Angular), apps/terminal (vcol tui, Rust), apps/desktop (Tauri)
packages/common/        what the apps share
vcol/src/tests/         C test suite (test.c), cross-checker (cross.c), vector generator (make_vectors.c), locks.c, sys.c, cli.py, smoke.py, fuzz/
vcol/Makefile           C library build & test targets (vcol-ver: only the versions beside a file; vcol-docker: the main process of a container)
CMakeLists.txt          CMake build/install (shared + static + CMake config + pkg-config)
cmake/                  vcol.pc.in, vcolConfig.cmake.in
crates/                 Rust workspace (vcol-sys, vcol)
go/                     Go cgo module (go.mod, vcol.go, vcol_test.go)
packaging/              vcpkg, Conan 2, and Homebrew recipes
.github/workflows/      ci.yml and release.yml (Linux, macOS, Windows NT)
```

---

## License

See [LICENSE](LICENSE).
