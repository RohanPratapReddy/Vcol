# vcol

**vcol** is a compact, append-friendly, integrity-verified columnar storage format (`.vcol` v5) implemented as an OS- and compiler-neutral **C11 library (`libvcol`)**, with thin native bindings for **Python, C++, Rust, and Go**.

It is designed for:
- **Small files** via adaptive per-column transforms, entropy coders, learned dictionaries, and specialized codecs.
- **Fast parallel reads** with column projection, chunk pruning, sparse row gather, and auto-scaling read-ahead.
- **Zero-rewrite appends** for both new rows (segments) and new columns (column groups).
- **End-to-end integrity & recovery** with 3-section SHA-256 checksums, mirrored footers, optional Cauchy Reed-Solomon FEC (`FEC5`), and detached Ed25519 signatures.

---

## `.vcol` File Layout (footer versions 5 and 6)

Every file starts with a self-identifying 56-byte prefix followed by a 3-section cryptographic integrity preamble:

| Byte Offset | Size | Field | Description |
| :--- | :--- | :--- | :--- |
| `0..33` | 34 B | `magic` | `"volumetric columnar storage format"` (`76 6F ... 61 74`) |
| `34..49` | 16 B | `version` | ASCII `vDDDD.DDDD.DDDDD` (`v0000.0000.00000`) |
| `50..55` | 6 B | `reserved` | Zero bytes |
| `56..87` | 32 B | `hdr_sha256` | SHA-256 of header body `[192 .. hlen)` |
| `88..95` | 8 B | `hdr_ecc_bit_eof` | Bit offset from EOF to header ECC parity (`0` if no `FEC5`) |
| `96..127` | 32 B | `meta_sha256` | SHA-256 of metadata `[hlen + 72 .. dstart)` |
| `128..135` | 8 B | `meta_ecc_bit_eof` | Bit offset from EOF to metadata ECC parity |
| `136..167` | 32 B | `data_sha256` | Digest of all data: over the digests of all partitions and models, the programs and the master table, so all threads hash and each byte is hashed once (footer version 6; version 5: SHA-256 of `[dstart .. total - 72)`) |
| `168..175` | 8 B | `data_ecc_bit_eof` | Bit offset from EOF to data/blobs ECC parity |
| `176..191` | 16 B | `total`, `hlen` | Total file size and header length (u64 LE) |
| `192..hlen` | var | Header body | Fixed fields + column, stage, and partition tables |
| `hlen..hlen+72` | 72 B | Leading footer | Exact byte-for-byte mirror of the trailing footer |
| `hlen+72..dstart` | var | Metadata | 64-byte aligned metadata block |
| `dstart..total-72` | var | Payload | Compressed chunks, blobs, models, and master table |
| `total-72..total` | 72 B | Trailing footer | `VCLF..FLCVFCLV` footer with CRC32 |
| `total..EOF` | opt | `FEC5` | Systematic Cauchy Reed-Solomon parity block + per-shard SHA-256 |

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
  - **JPEG files:** with `optimize = 1` image files are stored about a fifth smaller and come back byte for byte; reading them is slower (about 1 MB/s per core).
  - **Documents as typed Arrow columns:** `w5set_export_arrow_docs(..., paths = 1, ...)` (Python: `table.arrow(paths=True)`) gives a struct with one column per path, straight from the shredded columns.
  - **Virtual I/O (`W5IO`):** callback vtable (`pread`, `pwrite`, `size`, `close`) via `w5r_open_io` for S3, GCS, HTTP range requests, or encrypted/in-memory streams.
- **Verification & security**
  - Optional `FEC5` Reed-Solomon error correction (`w5_fec_add`, `w5_fec_verify`, `w5_fec_repair`) and detached Ed25519 signatures (`w5_keygen`, `w5_sign`, `w5_check_sig`).
  - Independent zero-shared-code checking reader (`vcol/src/vcol/utils/checks/check.c`) verified against `vcol.c` on all conformance vectors.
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
    hits = t.find("id", 2)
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
vcol shell shop.vcol                          # all three languages, line by line
vcol step orders.vcol waiting --event paid    # what a stored state machine does next; nothing is run
vcol replica shop.vcol serve shop.sock        # copies follow the file (vcol replica COPY.vcol follow NAME shop.sock) and one can take over
vcol verify shop.vcol
vcol help            # every command; vcol help COMMAND: its options
```

---

## Workers: many tasks at once

A task is started and the call returns at once; the library does it in its own threads, as many as the computer has room for at that moment. Changes of one file are done in the order in which they were started, and a program that ends normally finishes what it started. Tasks take and give JSON; all of them stand in `vcol/src/vcol/workers/workport.h`.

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

Reports have a list `notes`: single files that could not be read or written while the rest was done. The program ends with an error code then.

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
vcol/src/vcol/       vcol.h, vcol.c (the C11 library: one unit that includes core/ codec/ parse/ write/ read/ table/ safe/ utils/ logging/ db/ porting/), utils/checks/check.c (independent reader), porting/python/pyport.c (Python bridge)
vcol/src/vcol/utils/ utils.h, utils.c (schemas, batches, atomic files, datasets, masking; part of vcol.c)
vcol/src/py/         Python package (vcol.py, setup.py, libzstd.py)
vcol/src/tests/      C test suite (test.c), cross-checker (cross.c), vector generator (make_vectors.c), locks.c, sys.c, cli.py, smoke.py, fuzz/
vcol/Makefile        C library build & test targets
CMakeLists.txt       CMake build/install (shared + static + CMake config + pkg-config)
cmake/               vcol.pc.in, vcolConfig.cmake.in
crates/              Rust workspace (vcol-sys, vcol)
go/                  Go cgo module (go.mod, vcol.go, vcol_test.go)
packaging/           vcpkg, Conan 2, and Homebrew recipes
.github/workflows/   ci.yml and release.yml (Linux, macOS, Windows NT)
```

---

## License

See [LICENSE](LICENSE).
