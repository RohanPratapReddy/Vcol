# vcol

**vcol** is a compact, append-friendly, integrity-verified columnar storage format (`.vcol` v5) implemented as an OS- and compiler-neutral **C11 library (`libvcol`)**, with thin native bindings for **Python, C++, Rust, and Go**.

It is designed for:
- **Small files** via adaptive per-column transforms, entropy coders, learned dictionaries, and specialized codecs.
- **Fast parallel reads** with column projection, chunk pruning, sparse row gather, and auto-scaling read-ahead.
- **Zero-rewrite appends** for both new rows (segments) and new columns (column groups).
- **End-to-end integrity & recovery** with 3-section SHA-256 checksums, mirrored footers, optional Cauchy Reed-Solomon FEC (`FEC5`), and detached Ed25519 signatures.

---

## `.vcol` v5 File Layout

Every v5 file starts with a self-identifying 56-byte prefix followed by a 3-section cryptographic integrity preamble:

| Byte Offset | Size | Field | Description |
| :--- | :--- | :--- | :--- |
| `0..33` | 34 B | `magic` | `"volumetric columnar storage format"` (`76 6F ... 61 74`) |
| `34..49` | 16 B | `version` | ASCII `vDDDD.DDDD.DDDDD` (`v0000.0000.00000`) |
| `50..55` | 6 B | `reserved` | Zero bytes |
| `56..87` | 32 B | `hdr_sha256` | SHA-256 of header body `[192 .. hlen)` |
| `88..95` | 8 B | `hdr_ecc_bit_eof` | Bit offset from EOF to header ECC parity (`0` if no `FEC5`) |
| `96..127` | 32 B | `meta_sha256` | SHA-256 of metadata `[hlen + 72 .. dstart)` |
| `128..135` | 8 B | `meta_ecc_bit_eof` | Bit offset from EOF to metadata ECC parity |
| `136..167` | 32 B | `data_sha256` | SHA-256 of data, blobs, models, and master table `[dstart .. total - 72)` |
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
  - Atomic mutations: `w5_update`, `w5_delete`, `w5_delete_rows` (sparse IDs), `w5_upsert` (key-based merge/dedup), `w5_compact`, and crash recovery (`w5box_repair`).
- **Streaming, query pushdown & interop (C11 backend)**
  - **Introspection & stats:** `w5_version`, `w5_capabilities`, `w5set_stats`, `w5set_col_info`, `w5_schema_diff`, `w5_schema_compatible`.
  - **Streaming I/O:** `W5Scan` (`w5scan_open` / `w5scan_next` / `w5scan_close`) and `W5StreamWriter` (`w5sw_open` / `w5sw_push` / `w5sw_finish`).
  - **Sparse gather & compound filter:** `w5set_take` and `w5set_filter` (`EQ`, `NE`, `LT`, `LE`, `GT`, `GE`, `BETWEEN`, `IS_NULL`, `IS_NOT_NULL`, `PREFIX` with `AND`/`OR`).
  - **Arrow C Data Interface:** zero-copy `w5set_export_arrow` and `w5_write_arrow` (ABI-stable structs, zero external dependency).
  - **Virtual I/O (`W5IO`):** callback vtable (`pread`, `pwrite`, `size`, `close`) via `w5r_open_io` for S3, GCS, HTTP range requests, or encrypted/in-memory streams.
- **Verification & security**
  - Optional `FEC5` Reed-Solomon error correction (`w5_fec_add`, `w5_fec_verify`, `w5_fec_repair`) and detached Ed25519 signatures (`w5_keygen`, `w5_sign`, `w5_check_sig`).
  - Independent zero-shared-code checking reader (`vcol/src/vcol/check.c`) verified against `vcol.c` on all conformance vectors.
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

configure(untrusted=True)              # 256 MiB per-column cap, no mmap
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

## Testing & Verification

```bash
# C library tests (22 tests) + independent checker cross-check
make -f vcol/Makefile all vectors check

# Same under AddressSanitizer + UndefinedBehaviorSanitizer
make -f vcol/Makefile asan

# Rust crates
cargo test

# Go module (requires installed libvcol / PKG_CONFIG_PATH)
(cd go && go test -v ./...)
```

---

## Repository Layout

```text
vcol/src/vcol/       vcol.h, vcol.c (core C11 library), check.c (independent reader), pyport.c (Python bridge)
vcol/src/py/         Python package (vcol.py, setup.py, libzstd.py)
vcol/src/tests/      C test suite (test.c), cross-checker (cross.c), vector generator (make_vectors.c), smoke.py, fuzz/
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
