# Code and compilers

Build, test and run code in a file, with the compilers you installed yourself.

> **Status:** in development. Tested on Linux, not on macOS and Windows, and in no release yet.

A [file system](file-systems.md) in a `.vcol` file can hold the code of a project. `vcol dev` checks, builds, tests and runs it there. **Vcol comes with no compiler and no language.** It uses those you have, and only after you have switched them on.

C, C++, Rust, Go, Python, JavaScript and TypeScript are known.

## The first build

```bash
vcol dev                                   # which compilers are there
vcol dev on all                            # switch on those that were found
vcol fs my.vcol make
vcol fs my.vcol mkdir /code
vcol fs my.vcol put hello.c /code/hello.c
vcol dev my.vcol trust /code               # look at the files first, see below
vcol dev my.vcol run /code --file hello.c
```

After an update a compiler is another file than the one you said yes to. It then does not start, and `vcol dev tools` says so. Switch it on once more: `vcol dev on gcc`.

`check`, `build`, `test` and `run` do what is usual for the language: `cargo test` where a `Cargo.toml` is, `go build` where a `go.mod` is, `make` where a `Makefile` is.

## Trust

**Building code is running it.** A Makefile, a build script or a test can do whatever it likes. So nothing of a folder runs before you say `trust`. That holds for this folder of this file, on this computer, for your account. It is never kept in the file, so a file from somebody else cannot bring its own permission.

`trust` shows the files that decide what a build does: `code.yaml`, Makefiles, `Cargo.toml`, `package.json` and others like them. When one of them changes, you are asked again.

> **This does not make changed source code harmless.** A test that somebody changes later runs without a question. With `--strict`, every changed file asks again.

## What the code can reach

It runs in a copy. The file itself stays as it is, until you bring something back:

```bash
vcol dev my.vcol look /code src/main.c           # a file as it is in the copy now
vcol dev my.vcol keep /code vcol-build/app bin/app
```

| | Fetching libraries | Building, testing, running |
|---|---|---|
| Network | open | closed, except for a task with `network: true` |
| Your other files | closed | closed |
| Writing | only the folder of the libraries, and for some languages the copy | only the copy |
| Time, memory, processes | limited | limited |

On Linux and macOS all of these locks have to hold, or nothing runs. On Windows only the limits exist so far: there, code runs only after `trust --less`, and can then do everything you can.

**No lock is perfect.** Use a separate computer for code that you really do not trust. The copy on the disk is not encrypted; `vcol dev my.vcol clean /code` removes it.

## `code.yaml`: everything in one place

This file in the folder of the code names languages, versions, libraries and tasks, so that nobody has to install them one by one. `vcol dev my.vcol languages /code` proposes one.

```yaml
format: 1
languages:
  python: {version: ">=3.12"}
  rust:   {version: "1.92"}        # 1.92 and all 1.92.x
libraries:
  python: {file: requirements.txt}  # the lists of the languages themselves
  rust:   {file: Cargo.toml}
  system: [libssl-dev]              # only shown as a command, never installed
sources:                            # optional: where a language comes from
  python:
    linux-x86_64: {url: "https://example.org/python.tar.gz", sha256: "64 signs", bin: bin/python3}
tasks:
  build: {run: [cargo, build, --release, --offline], out: [target/release/app]}
  test:  {run: [cargo, test, --offline], needs: [build]}
env: {RUST_BACKTRACE: "1"}
limits: {minutes: 10, memory: 4G, processes: 256}
```

- `run` is a list of words, not a line for a shell.
- `code.json` with the same content works too, but not both.
- A word that is not known is a mistake, and `vcol dev my.vcol config /code` names its line.

## Libraries

```bash
vcol dev my.vcol lock /code python       # writes requirements.lock: versions and hashes
vcol dev my.vcol plan /code              # what is there, and what would be fetched
vcol dev my.vcol install /code           # shows the plan, asks, and fetches
```

`lock` uses the program of the language and writes its own kind of list: `Cargo.lock`, `package-lock.json`, `go.sum`; for Python `requirements.lock`. `install` fetches only what stands in such a list. Install scripts of npm packages are not run, and for Python only finished packages are taken. Programs under `sources` are fetched only with the SHA-256 that you wrote there; anything else is thrown away unopened.

The list for Python holds the hashes for one system. For another one, make it there again.

## Over the network

In [`vcol app`](app.md) with users nobody can build at first. On the computer of the service you name those who may:

```bash
vcol dev allow ann
vcol dev builders
vcol dev forbid ann
```

They can run what was trusted there, in files they may change, with all locks and without the network. Installing, trusting and switching compilers on stay with you. Every run is written into the [audit trail](monitoring.md), if there is one.

---

[Back to the overview](README.md)
