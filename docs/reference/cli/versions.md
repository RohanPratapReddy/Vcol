# Versions

Earlier states.

> **Status:** the text of each command is that of its built-in help in version 0.0.0 (`vcol help COMMAND`).
>
> Options that every command has: [conventions](conventions.md#options-of-every-command).

| Command | What it does |
|---|---|
| [`log`](#vcol-log) | the versions that were kept (--keep) |
| [`restore`](#vcol-restore) | back to what it was before a change |
| [`fold`](#vcol-fold) | write changes into the columns, for faster reading |
| [`versions`](#vcol-versions) | list, delete or pack versions |
| [`scope`](#vcol-scope) | name some rows and columns, for versions of their own |
| [`ver`](#vcol-ver) | versions and branches of a dataset, like dev and main, beside the file |

## `vcol log`

The versions that were kept (--keep).

```text
vcol log FILE
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `-n, --rows N` | at most N rows |

## `vcol restore`

Back to what it was before a change.

```text
vcol restore FILE VERSION | FILE --undo
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `--scope NAME` | only the versions of this scope |
| `--keep` | keep the old values as a version (vcol log, vcol restore) |
| `--keep-days N` | the same, but only for N days |
| `--label TEXT` | a text for the version |
| `--undo` | take back the last change of a plain file, also one that kept no version, while its old values are still there |

## `vcol fold`

Write changes into the columns, for faster reading.

```text
vcol fold FILE
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `--if-changes N` | only when it has N changes or more |
| `--storage JSON` | how a table of a database file is stored from now on: {"layout":"chunked","level":9} |

## `vcol versions`

List, delete or pack versions.

```text
vcol versions FILE
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `-n, --rows N` | at most N rows |
| `--drop-before VERSION` | delete the versions below it |
| `--pack` | store them smaller |
| `--scopes` | their scopes |

## `vcol scope`

Name some rows and columns, for versions of their own.

```text
vcol scope FILE [NAME]
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `-c, --columns A,B` | only these columns |
| `-w, --where CONDITION` | only these rows: "price \>= 10 and state = 'new'" |
| `--row 0,5,10-19` | these rows; the first one is 0 |
| `--drop` | forget the scope |

## `vcol ver`

Versions and branches of a dataset, like dev and main, beside the file.

```text
vcol ver FILE [WHAT ...]
```

init, status, log, show, tables, compare, who, verify, commit, branch, switch, path, stash, discard, merge, conflicts, resolve,
finish, stop, rebase, pick, revert, squash, reset, label, export, complete, keep, clean, limits, rebuild

```text
vcol ver sales.vcol init                            version 1 on main
vcol ver sales.vcol branch dev                      copies nothing
vcol set sales.vcol@dev price=12.5 -w "id = 7"     changes the working file of dev
vcol ver sales.vcol commit dev -m "new price"       only what changed is stored
vcol ver sales.vcol merge dev --into main
vcol cat sales.vcol@dev~1                           every command that reads takes @branch, @7, @label, @dev~2, @dev:work
```

Options stand behind FILE; vcol ver FILE WHAT --help lists them. The versions inside one file are something else: vcol log, vcol restore.

---

[Back to the overview](README.md)
