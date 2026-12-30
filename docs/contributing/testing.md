# Running the tests

Run what is needed for a change.

> **Status:** draft for version 0.0.0.

What is tested and why is under [Tests](../notes/testing.md). This page says how to run it.

## C

```bash
make -f vcol/Makefile B="$PWD/build" check          # formats, both readers
make -f vcol/Makefile B="$PWD/build" check-system   # databases, processes, locks
make -f vcol/Makefile B="$PWD/build" asan           # with AddressSanitizer and UBSan
make -f vcol/Makefile B="$PWD/build" races          # with ThreadSanitizer
```

The tests write small files into `$TMPDIR`. `check-system` does not run on Windows, because it needs `fork`.

## SDKs

| | |
|---|---|
| Python | `python vcol/src/tests/smoke.py`, `smoke_db.py` |
| Rust | `cargo test` in the root |
| JavaScript | `node vcol/src/tests/smoke_js.js` |
| Java | `vcol/src/tests/SmokeJava.java` |
| Program | `python vcol/src/tests/cli.py` |
| App | `python vcol/src/tests/app.py` |

## Checkers

`make .. check` compares the library with the independent reader. A change of the format has to be made in both, by reading the description and not by copying code.

`make .. rust-check` tests the reader for safe files.

## Fuzzing

```bash
make -f vcol/Makefile B="$PWD/build" fuzz           # needs clang
build/fuzz_db -max_total_time=600 corpus
```

An input that makes a target fail is kept, and becomes a test.

## Before a pull request

1. `check`, and `check-system` when you touched databases or locks.
2. `asan` when you touched code that reads bytes.
3. The tests of every package whose calls you changed.
4. A test that fails without your change.

Say in the pull request what you did not run.

---

[Back to the overview](README.md)
