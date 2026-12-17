# Trust model: what vcol protects against, and what it does not

## What the format and the readers guarantee

- **Malformed files are rejected, not repaired.** Every offset, length, count and width in a file is range-checked before it is used; the footer, the master table and the header (SHA-256) are always verified; every block carries a CRC-32 that is checked when the block is read. A file that fails a check is refused. Nothing in a file is executed or evaluated (no pickle, no eval, no plugins).
- **Accidental damage is detected.** A flipped bit anywhere in the data region is caught by the block CRC or, for the structures around it, by the footer, master and header checks. `verify` decodes every block and recomputes every derived structure (counts, histograms, filters, zone maps).
- **Evidence.** The C reader is fuzzed with libFuzzer (60 s in every CI run) and checked with AddressSanitizer, UBSan and ThreadSanitizer. Since the writer, the spill writer, and the engine's manifest and lock-file parsing are also C code, they have their own fuzz harnesses (`fuzz/fuzz_writer.c`, `fuzz/fuzz_engine.c`): the writer harness checks that the spill writer and the in-memory writer produce identical files, that the file verifies, and that every value reads back.

It has **not** had an independent security audit, and the fuzzing is short (minutes per CI run, not days). Treat "rejects malformed files" as the claim, not "cannot be exploited".

## What it does not guarantee

1. **A checksum is not authenticity.** CRC-32 and the header's SHA-256 show that a file was not damaged by accident. Anyone who edits a file can recompute them. To know *who made* a file, sign it (below).
2. **Memory use.** A hostile file can announce a very large table. A reader refuses to decode a single column larger than a cap (default 4 GiB). That is a denial-of-service limit, not memory corruption; lower it for files you do not trust.
3. **Mapped files.** By default a reader maps the file. If another process truncates the file while it is open, the reader can be killed by SIGBUS, and a file rewritten after its checksums were verified is read in its new state. Reading a private copy avoids both.
4. **Compression library.** zstd blocks are decoded by libzstd. See "Where libzstd comes from".

## Opening a file you do not trust

```python
vcol.untrusted()                 # 256 MiB cap per decoded column, every file read into private memory
t = vcol.Table("download.vcol")
t.verify()
```

`vcol.configure(limit=..., mmap=False)` sets the two parts separately; `VCOL_LIMIT_MB` and `VCOL_NO_MMAP=1` do the same from the environment, and `vcol --untrusted verify FILE` from the command line. The settings apply to files opened afterwards, in the C reader and in the Python reader. In C: `v9_set_default_limit`, `v9_set_no_mmap`, `v9_set_limit` (one handle). Reading a private copy needs memory equal to the file.

## Signatures: who made this file

A signature is a separate file (`data.vcol.sig`), so the format is unchanged. It is an Ed25519 signature (RFC 8032, from the `cryptography` package, `pip install "vcol[sign]"`) over a SHA-256 of the whole file and its length.

```
vcol keygen signing.key signing.pub        # once; prints the public key's fingerprint
vcol sign data.vcol --key signing.key      # writes data.vcol.sig
vcol check-sig data.vcol --pubkey signing.pub
```

```python
blob = vcol.sign.read_verified("data.vcol", "signing.pub")   # raises SignatureError unless the bytes verify
cols = vcol.loads(blob)                                      # reads exactly the bytes that were checked
```

- Compare the fingerprint with one you got from the publisher through another channel; a public key you downloaded together with the file proves nothing.
- A signature covers the whole file. Appending, compacting or converting changes the file; sign it again.
- `verify_file` hashes the file once and the reader opens it again later: a file swapped in between would not be the one checked. `read_verified` returns the bytes it hashed, which closes that gap for single-file tables that fit in memory.
- Keep the private key secret (`keygen` writes it with mode 0600; give it a password with `--password-env`). There is no key revocation or expiry: rotate keys by publishing a new public key.

## Where libzstd comes from

- **Wheels** (Linux, macOS, Windows) link libzstd statically. A pinned, checksum-verified zstd source release is built by `packaging/build_static_zstd.sh`, and the wheel test runs with `VCOL_ZSTD_LIBRARY` pointing at a missing file to prove nothing is loaded at run time.
- **Source builds** (`make ext`, `pip install` from the sdist without `VCOL_STATIC_ZSTD=1`) load `libzstd.so.1` when it is first needed. On Linux the fixed system directories (`/usr/lib/...`, `/lib64`, ...) are tried before the bare name, so the dynamic loader's search path is only a last resort. `VCOL_ZSTD_LIBRARY=/absolute/path` pins one library and nothing else is tried. Someone who controls your system libraries or your environment already controls your process; this only removes the surprise of an unexpected search path.
- `VCOL_STATIC_ZSTD=1 VCOL_ZSTD_PREFIX=...` links statically in a source build (see `setup.py`).

## Fuzzing the rest of the C code

| harness | covers | check |
|---|---|---|
| `fuzz/fuzz_vcol9.c` | the reader | no crash, leak or sanitizer report |
| `fuzz/fuzz_writer.c` | the writer and the spill writer | spill file equals memory file, `verify` passes, every value reads back |
| `fuzz/fuzz_engine.c` | dataset manifests, the segments they name, lock files | no crash or sanitizer report |

`make fuzz9 fuzzw9 fuzze9` build them (clang). The CI job runs each for 60 seconds. Longer runs find more: run them for hours before relying on the result.

## Converting to CSV or Excel

Text that starts with `=`, `+`, `-` or `@` is evaluated as a formula by Excel and Sheets. If the output of `vcol convert` goes to a spreadsheet and the `.vcol` file is not yours, add `--escape-formulas` (Python: `escape_formulas=True`): CSV cells get a leading apostrophe and Excel cells are stored as text. It is off by default because it changes the data.

## Building from a source checkout

`import vcol` in a source checkout rebuilds the C extension with `make` when the sources are newer. It does so only if the project directory, `native/` and the package directory are owned by you or root and not writable by group or others. `VCOL_NO_AUTOBUILD=1` turns the automatic build off; build with `make ext` yourself.

## Locks and temporary files

A lock held by a running process is never taken over for being old (a stale lock is one whose process is gone, or, when the file names no process, one older than 10 minutes). Scratch files next to an output carry 64 random bits in their name and are created exclusively. See [VULNERABILITIES.md](VULNERABILITIES.md) for what was found and fixed in the review of 2026-12-17.
