# vcol

**vcol** is a compact, append-friendly columnar storage format and C library (format version 5, `v0.0.0`) with an independent checking reader and a Python SDK. A `.vcol` file starts with a 16-byte header version of the form `vDDDD.DDDD.DDDDD` (this release writes `v0000.0000.00000`).

Design goals: very small files, fast reads, append without rewriting, and recovery from damage.

## Features

- **Columnar v5 format** with a per-column router over transforms and coders (zstd, Huffman, ANS, range, LZMA, ...), learned dictionaries and vocabularies, partitioning and chunking. `--level 1` is a fast write path; `--optimize` trades write time for size.
- **Typed storage**
  - Numbers, booleans, decimals, chars, labels (nominal/ordinal), text.
  - **Datetime time-tree (`DTR5`)**: unique timestamps stored as a dynamic tree (year, month, ... attoseconds) with forward and reverse lookup.
  - **Structured strings**: URLs (`URL5`), emails (`EML5`) and phone numbers (`PHN5`) over a shared host registry (`HST5`); auto-detected on text columns, lossless fallback for anything that does not parse.
  - **JSON / YAML documents**: shredded into native columns, with array-of-object lifting, a subtree dedup pool, a dynamic-key guard, an optional lossless YAML sidecar, and column-level predicate pushdown.
  - Arrays, tensors, images, audio, video.
- **Append without rewriting**: containers add rows as new segments and new columns as new column groups; existing bytes are never touched.
- **Error correction (`FEC5`)**: optional systematic Reed-Solomon block at the end of the file with per-shard SHA-256. Healthy reads pay nothing; `VColio.repair(fix=True)` rebuilds corrupted shards, header and footer included.
- **Lookups**: optional hash directory (`--hash-dir`), key index for hashed documents, domain and calling-code lookups.
- **Parallel I/O**: multi-column and multi-segment reads and finds use worker threads.
- **Signatures**: detached Ed25519 (`keygen`, `sign`, `check-sig`).
- **Independent checker** (`vcol/src/vcol/check.c`): a second reader that shares no code with the main one; `cross` requires identical verdicts and bytes on every file.

## Build

Requires a C11 compiler, **zstd** (with ZDICT), **zlib**, and OpenSSL **libcrypto**.

```bash
make -f vcol/Makefile                # .dmp/build/lib/libvcol.{a,so}, vcol.pc
make -f vcol/Makefile check          # test suite + cross-check of both readers
make -f vcol/Makefile asan           # same under AddressSanitizer + UBSan
make -f vcol/Makefile install PREFIX=/usr/local
```

## SDK

```python
from vcol import VColio, configure

configure(untrusted=True)                    # 256 MiB cap per decoded column, no mmap
VColio.convert("data.csv", "data.vcol", level=3, optimize=True, hash_dir=["col"], fec_pct=15)
VColio.convert("data.vcol", "data.jsonl")

vc = VColio("data.vcol")
vc.inspect()
vc.dump("out.csv", columns=["id"], where=["id=2:5"], limit=10)
vc.append_file("more.csv")
vc.append_columns_file("new_columns.csv")
vc.update_file(0, "patch.csv")
vc.find("id", 2)
vc.doc_find("doc", "city", "lima")
vc.fec_add(10); vc.repair(fix=True)
vc.advise()
vc.to_duckdb()
vc.query("SELECT id, name FROM vcol WHERE id >= 2")
VColio.keygen("sign.sec", "sign.pub"); vc.sign("sign.sec"); vc.check_sig("sign.pub")
```

## C library

```c
#include "vcol.h"

W5Write w; w5_write_defaults(&w);
w5_write("out.vcol", cols, ncols, &w, err, sizeof err);

W5Many *t = w5set_open("out.vcol", 2, err, sizeof err);
W5Val v;  w5set_values(t, 0, 0, w5set_rows(t), &v, err, sizeof err);
w5v_free(&v);  w5set_close(t);
```

Main entry points: `w5_write`, `w5set_open` / `w5set_values` / `w5set_read_columns` / `w5set_find`, `w5_append`, `w5_append_columns`, `w5_update`, `w5_delete`, `w5_compact`, `w5_fec_*`, `w5box_repair`, `w5r_doc_find`.

## Python

Thin bindings over the C library (`vcol/src/vcol/pyport.c`, module `_vcol`) with the `VColio` class in `vcol/src/py/vcol.py`.

```bash
pip install .            # builds the extension; add extras: .[numpy,pandas,arrow,torch,duckdb,all]
```

```python
from vcol import VColio, patch_all

vc = VColio.create("t.vcol", {"id": [1, 2, 3], "name": ["a", "b", None]})
with VColio("t.vcol") as t:
    t.read_dict()                    # {"id": [...], "name": [...]}
    t.find("id", 2)
    t.to_dataframe(); t.to_numpy(col="id"); t.to_tensor(col="id")

vc.append({"id": [4], "name": ["d"]})
vc.append_columns({"score": [0.1, 0.2, 0.3, 0.4]})
vc.fec_add(10); vc.repair(fix=True)

VColio.convert("t.vcol", "t.parquet")        # csv, tsv, json, jsonl, xlsx, parquet, arrow, flatbuffer
vc.to_duckdb(); vc.query("SELECT id FROM vcol")
patch_all()                                  # pd.DataFrame(vc), torch.tensor(vc), np.array(vc), duckdb.read_vcol, ...
```

Parquet and Arrow conversion use `pyarrow` when installed; everything else is implemented in C.

## Layout

```
vcol/src/vcol/    vcol.c, vcol.h (library), check.c (independent reader), pyport.c (Python bridge)
vcol/src/py/      Python package
vcol/src/tests/   test suite (test.c), reader cross-check (cross.c), and libFuzzer / replay targets (fuzz/)
vcol/Makefile     C library build
.dmp/conformance/ v5 conformance vectors and generator
.dmp/docs/        SECURITY.md, VULNERABILITIES.md, WHY_VCOL.md
```

## License

See [LICENSE](LICENSE).
