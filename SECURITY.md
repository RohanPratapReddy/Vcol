# Security

What vcol protects against, what it does not, and how that was tested. State of 2026-12-24, version 0.0.0 (format 5).

**There was no review from outside.** Take "malformed files are refused" as the claim, not "cannot be exploited".

To report a problem, please use GitHub's private report ("Security" tab, "Report a vulnerability") and not a public issue.

## Files from others: `open_safe`

There are two ways to open a file.

| | `open` | `open_safe` |
|---|---|---|
| for | your own files | files from anyone |
| reads | every `.vcol` file | only files written with `safe=True` |
| first code that sees the bytes | C, with many decoders | a reader in Rust without `unsafe` code and without decoders |
| checks | what is needed, `verify()` for all | every byte and every value, before the first one is returned |
| reads from | the file, usually mapped | a private copy in memory |

```python
vcol.VColio.create("w.vcol", columns, safe=True)         # nothing compressed; the same input gives the same bytes
with vcol.open_safe("w.vcol") as t: ...
```

- C code looks at the bytes only after the Rust reader has accepted them. No option goes around that, and a library built without the Rust reader refuses every file here.
- "Without `unsafe` code" holds for the reader itself (`#![forbid(unsafe_code)]`). The bridge to C (`_safe/ffi`), the SHA-256 and signature packages and Rust's standard library contain some, and C code reads the values afterwards.
- Limits are checked before memory is taken: 4 GiB for a file, 65,536 columns, 16 MiB for a row, and more. They can be changed (`limits=`).
- A normal file is refused by `open_safe`. If somebody sends you one, `vcol.untrusted()` before `open` sets a limit of 256 MiB per column, reads into private memory and verifies the file first; the C decoders still see it.

**Large files.** Written with `hashes=True` a file can be read in parts: `open_safe(path, parts=True)` checks the description when it opens, and every group of rows when it is read. A part that was changed is found when it is read, not when the file is opened. The number of nulls in the description is not compared with the values in this mode.

## Who made a file

A checksum only shows that a file agrees with itself; anyone can compute it again. Only a signature (Ed25519) says who made a file.

```python
VColio.keygen("signing.key", "signing.pub")                          # once; returns the fingerprint
vcol.sign_inside("w.vcol", "signing.key", file="w.vcol", version=3)  # a block behind the file
vcol.open_safe("w.vcol", keys=["signing.pub"], file="w.vcol", min_version=3)
```

- `keys` are the public keys you trust. Get them, or their fingerprint, some other way than the file: a key that came with the file proves nothing.
- `file` and `min_version` refuse another file, or an older one, of the same signer. Without them such a file passes.
- The signed time is what the signer wrote. Keys do not expire and cannot be called back.
- `VColio.sign` writes a signature into a file of its own (`w.vcol.sig`). It works for every kind of file; `read_verified` returns exactly the bytes that were checked. `check_sig` checks a file that somebody could exchange before you open it.

## Hiding a file

`vcol.seal(path, out, secret)` encrypts a file with 32 secret bytes (ChaCha20-Poly1305, 64 KiB at a time). `open_safe(..., secret=...)`, `open_sealed` and `unseal` read it; changed, cut and exchanged pieces are refused.

- Everybody with the secret can also make such files. Sign the file as well if it matters who made it.
- The length of the file is not hidden.
- `secret` must be 32 random bytes (`os.urandom(32)`), not a password.
- `unseal` writes the decrypted file to the disk; the other two do not. Memory can still be swapped out by the system.

## What is not covered

1. **SQL, MongoDB and Redis commands are programs.** Some of them read and write files with the rights of your process (`COPY DATABASE`, `IMPORT DUMP`, `EXPORT DUMP`, `VACUUM INTO`, `copyDatabase`, `importDump`). Never run commands from people you do not trust, and use parameters for values.
2. **Database files and dumps from others.** They are checked, but by C code. `open_safe` does not take them.
3. **A mapped file** (`open`) that another program shortens can end the process with SIGBUS, and one that is rewritten is read in its new state. `untrusted()`, `configure(no_mmap=True)` and `open_safe` avoid both.
4. **CSV and Excel.** Text that starts with `=`, `+`, `-` or `@` is a formula there. For files from others pass `escape=True` when you export.
5. **Other libraries.** zstd, zlib and OpenSSL do part of the work of `open`; `open_safe` uses OpenSSL only (SHA-256, reading of key files).

## How it is built

- C: `-fstack-protector-strong`, `-fstack-clash-protection`, `-fcf-protection=full` (x86-64) or `-mbranch-protection=standard` (ARM), `_FORTIFY_SOURCE` 2 or what the compiler has as its default; on Linux full RELRO and no executable stack. Make, CMake, Python and Cargo builds use the same. **On Windows only the defaults of the compiler are used.**
- The Rust reader is built with `--locked`.

## How it was tested

@@TESTS@@

Every CI run repeats the tests under AddressSanitizer and UBSan, and short fuzz runs. `make -f vcol/Makefile fuzz` builds the targets; `vcol/src/tests/fuzz/fuzz.c` says what each does. Hours find more than minutes: run them longer before you rely on them.

What was found so far: [VULNERABILITIES.md](VULNERABILITIES.md).
