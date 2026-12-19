# Vulnerabilities found by attacking and auditing vcol

Review of 2026-12-17 by the author's tooling (no external audit): long fuzz runs of the reader, the writer and the engine, a differential attack on the two readers, and a manual audit of the C reader allocations, the file handling of the engine, writer and Python layer, the exporters, the build and the CI. Each entry says how it was found, how sure we are, and what was done. Severity is for the case where the library is used on files or directories from an untrusted source.

Evidence levels: **PoC** (reproduced by a script or program), **fuzz/diff** (found by a tool), **reading** (the code was read and the defect is plain, but it was not reproduced here: stated as such).

| id | severity | evidence | summary | status |
|---|---|---|---|---|
| V01 | medium | PoC | Dictionary, constant-column and permutation-bitmap allocations ignore the decoded-size cap | fixed |
| V02 | medium | fuzz/diff | The Python reader accepts malformed optional records that the C reader and the spec reject (111 of 5,897 mutated files; 0 of 8,000 after the fix) | fixed |
| V03 | medium | reading | Temporary, spill and output-adjacent files have predictable names and are created without exclusive creation (symlink planting, file overwrite) | fixed |
| V04 | medium | PoC | A lock held by a live process is taken over after 10 minutes | fixed |
| V05 | medium | reading (Windows) | Segment names read from a manifest are only checked for `/` | fixed |
| V06 | medium | PoC | CSV and Excel export writes text that starts with `=`, `+`, `-` or `@` unchanged (formula injection) | fixed |
| V07 | low | reading | The Python package runs `make` and `gcc` from its own directory when sources are newer than the extension, whoever owns that directory | fixed |
| V08 | medium | reading | CI: third-party actions pinned by tag or moving branch, no least-privilege `permissions` on workflows | fixed |
| V09 | low | reading | The DuckDB extension does not check `malloc` results | fixed |
| V10 | low | reading | The random seed for temporary names falls back to a guessable value when the system source fails | fixed |

Not vulnerabilities in this code, but limits to know: [SECURITY.md](SECURITY.md).

## V01 Allocations that ignore the size cap (medium, PoC)

**Where:** `native/vcol9_read.c`: `dict_load` (the decoded dictionary of a column, `dn * itemsize`), the per-column dictionary buffers of `v9_read_columns` (same size), and the row-permutation bitmap in `v9_verify` (`nrows / 8`).
**Attacker controls:** the dictionary entry count `dn` (bounded only by the number of dictionary blocks the master table lists, and `dn <= nrows`) and `nrows`.
**Mechanism:** the cap (`v9_set_limit`, default 4 GiB) is checked for whole columns and results, not for dictionaries. Each listed dictionary block costs about 40 bytes of file (a master entry plus a tiny compressed block that decodes to 64 KiB), so a few megabytes of file make the reader allocate and fill gigabytes, more than the cap, until the process runs out of memory.
**Reproduction:** with `v9_set_limit(f, 16)` on a file with a dictionary, `v9_take` decoded the whole dictionary anyway (a small C program during the review).
**Impact:** denial of service by memory. No memory corruption.
**Fix:** every one of these allocations is refused when it exceeds the handle's limit; `test_cap_covers_dictionaries` in `tests/test_safety9.py` asserts it.

## V02 The Python reader is more lenient than the C reader and the spec (medium, differential)

**Found by:** `fuzz/differential.py`: mutate the header or master table of a valid file, recompute every checksum, and require that the C reader and the Python reader agree. In 5,897 completed files they disagreed on 111; all 111 were files the C reader rejects and the Python reader accepts (no crash or memory blow-up in either; 6 further files were in batches that did not return a result and were not compared). Causes: histogram records (50), value-count records (15), plain, text and scaled extension records (22), block-filter, clustering-key, sorted-column and permutation records (11), unaccounted-for blobs, reserved helper columns not referenced exactly once, a histogram on a column that cannot have one.
**Mechanism:** `vcol/core.py` skips the optional extension records ("used by the C reader, skipped here") and does not enforce several structural rules of SPEC sections 5 and 6.
**Impact:** parser differential. A file can pass `vcol verify` with the Python backend (or a deployment without the C extension) and be refused by the C reader, or the reverse for a consumer that trusts the first check. A forged optional record is ignored by the Python reader rather than trusted, so no wrong answer was found, but the two implementations do not define the same format.
**Fix:** the Python reader now validates every record kind with the C reader's rules; the C reader now also rejects a decimal column that carries a datetime, scaled or text record (found by the re-run). 13 forged files, one per C error message, are saved in `fuzz/regress/` and `tests/test_verify9.py` requires both readers to reject each; `fuzz/differential.py` can be re-run (`python -I fuzz/differential.py DIR --n 6000 --seed 11`).

## V03 Predictable temporary and spill files (medium, reading)

**Where:** C writer spill files `<output>.spill<pid>.<n>.<x>` and `<output>.phys<pid>.<n>` (`fopen "w+b"`), libvcol's Windows temporary image `vcol-<pid><32 random bits>.tmp`, and the Python layer's `<dst>.tmp<pid>`, `<path>.chunk<pid>.<g>`, `<path>.group<pid>`, `<path>.advise<pid>` and signature `.tmp` files.
**Attacker capability:** write access to the directory that holds the output (a shared or world-writable directory, or a shared dataset directory).
**Mechanism:** the names can be guessed (a process id), and the files are created with `fopen`/`open` without `O_EXCL`, so a pre-created symlink makes the library overwrite its target with the user's rights, and a pre-created file lets someone else read or alter the spilled column data.
**Fix:** names carry 64 random bits and files are created exclusively (`O_CREAT|O_EXCL`, mode 0600 for spill files, no symlink following); Python temporaries (`vcol/_files.py`) get 64 random bits in the name; the signature temporary is created with `open(..., "xb")`. Files written by pyarrow or by the C writer through a path are written under the unpredictable name, and are not opened exclusively by Python (a planted file of the right random name cannot be predicted).

## V04 Lock stolen from a live holder (medium, PoC)

**Where:** `lockfile_stale` in `native/vcol9_engine.c`.
**Mechanism:** a lock file is stale when its process is gone **or** it is more than 600 s old. A lock file that names a live process but is older than 10 minutes (a long compaction, a paused process) is deleted by the next writer, so two pessimistic writers run at once.
**Reproduction:** a `.lock` naming pid 1 with an mtime 700 s old: `v9e_lock` returns success (`tests/test_hardening9.py` replays it).
**Impact:** the manifest is still published with a create-if-absent link, so no manifest is corrupted, but the guarantee of exclusive access is lost.
**Fix:** a live holder is never stale; age alone decides only when the lock file names no readable process (another host's lock on a shared file system), and then after 24 hours.

## V05 Segment names (medium on Windows, reading)

**Where:** `manifest_read` in `native/vcol9_engine.c`: a segment name must start with `seg-` and contain no `/`.
**Mechanism:** on Windows `\` and `:` are also separators or stream markers, so `seg-..\..\x` or `seg-x:stream` could leave the dataset directory. Not reproduced (no Windows machine here).
**Fix:** a name may contain only letters, digits, `.`, `_` and `-`, must not contain `..`, and is at most 63 characters.

## V06 CSV and Excel formula injection (medium, PoC)

**Where:** `vcol/convert.py`, export to `.csv` and `.xlsx`.
**Mechanism:** a text value such as `=HYPERLINK("http://x","c")` is written unchanged. A spreadsheet program that opens the exported file evaluates it.
**Reproduction:** the CSV of a table with those values shows the raw formulas.
**Impact:** a vcol file from an untrusted source converted to CSV or Excel and opened in Excel or Sheets runs the attacker's formula (data exfiltration, links).
**Fix:** `convert(..., escape_formulas=True)` and `vcol convert --escape-formulas` prefix such cells with an apostrophe (CSV) or store them as text (Excel); it is **off by default** because it changes the data (a round trip would no longer be exact). The README and the function docstring say to turn it on when the output goes to a spreadsheet.

## V07 Automatic build from a writable directory (low, reading)

**Where:** `vcol/fast.py`. If the C sources sit next to the package and are newer than the extension, it runs `make` and `gcc` there.
**Mechanism:** whoever can write the source directory chooses what gets compiled and run. This happens only in a source checkout (wheels contain no sources).
**Fix:** the automatic build is skipped when the directory or the `native` directory is not owned by the current user or is writable by group or others; `VCOL_NO_AUTOBUILD=1` turns it off.

## V08 CI supply chain (medium, reading)

**Where:** `.github/workflows/ci.yml`, `release.yml`.
**Findings:** actions referenced by tag or by the moving branch `release/v1` (a retagged action runs with the job's token, and in the publish job with the right to upload to PyPI); no workflow-level `permissions` in `ci.yml`, so jobs run with the repository's default token (write access to contents on older settings).
**Fix:** every action is pinned to a full commit SHA (with the tag in a comment), both workflows start with `permissions: contents: read` and only the two publish jobs add `id-token: write`.
**Not done in code, needs the repository owner:** require a reviewer on the `pypi` environment; enable branch/tag protection rules for `v*` tags; turn on "require approval for all outside collaborators" for workflow runs from forks.

## V09 DuckDB extension, unchecked allocations (low, reading)

**Where:** `duckdb/vcol_duckdb.c`: `malloc` results for the projection, value and validity buffers.
**Impact:** a null dereference (crash of the DuckDB process) when memory is short, for example with a hostile row count.
**Fix:** each allocation is checked and the scan fails with an error.

## V10 Weak random fallback (low, reading)

**Where:** `v9_random_seed` (POSIX) returns 0 when `/dev/urandom` cannot be read; `rand64` then mixes only the clock, the process id and an address.
**Fix:** `v9_random64` uses `getrandom` (Linux) or `getentropy` (macOS) first and `/dev/urandom` second. If no source works, temporary names fall back to the clock and the process id, which can be guessed, so every scratch file is created with `O_EXCL` and the creation fails rather than reuse a planted file.

## What was run and found nothing

- Reader fuzzer (libFuzzer, ASan + UBSan, checksums skipped so mutations reach the decoders; seeded with the conformance files and earlier findings): 906,863 executions in 25 minutes, no crash, leak or out-of-memory report. It ran on the code before the fixes below.
- Writer fuzzer (round trip, spill equals memory, verify): 4,104 executions in 20 minutes (3 to 5 a second), plus 1,662 in an earlier 5-minute run, no finding.
- Engine fuzzer (manifests, segments, lock files): 1,087,629 executions in 20 minutes, no finding. Its coverage is low (173 edges): manifests are mostly rejected early.
- Differential attack: after the fixes, 8,000 mutants of the conformance files (seed 23) gave 687 accepted by both readers, 7,313 rejected by both, 0 disagreements, 0 crashes, 0 out-of-memory. Before the fixes: 111 disagreements in 5,897 (V02).
- Signature forgery: 11 malformed signature files, a flipped byte in three places, an appended and a truncated file, another key, a forged digest with the old signature: all rejected (`tests/test_sign9.py`).

## Not covered

Windows paths and behaviour (V05 and the Windows part of V03 are reasoning, not reproduction); the container trailer parser beyond its existing fuzz test; the DuckDB extension beyond reading it; side channels; an independent audit.
