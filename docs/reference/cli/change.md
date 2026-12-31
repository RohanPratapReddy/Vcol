# Change

Change tables and files.

> **Status:** the text of each command is that of its built-in help in version 0.0.0 (`vcol help COMMAND`).
>
> Options that every command has: [conventions](conventions.md#options-of-every-command).

| Command | What it does |
|---|---|
| [`append`](#vcol-append) | add rows from CSV, JSON lines, .vcol or standard input |
| [`paste`](#vcol-paste) | add columns from CSV or JSON lines, row by row |
| [`edit`](#vcol-edit) | change a file that lies in another one |
| [`set`](#vcol-set) | change values; COLUMN:=null makes nulls |
| [`rm`](#vcol-rm) | delete rows, columns or a table, never the file |
| [`mv`](#vcol-mv) | another name for the file, or for a column, a table or a database in it |
| [`cp`](#vcol-cp) | copy a file, or some rows and columns of it |
| [`merge`](#vcol-merge) | one file with the rows of several |
| [`split`](#vcol-split) | several files with N rows each |
| [`touch`](#vcol-touch) | the time of a file becomes now |
| [`tidy`](#vcol-tidy) | remove, move or compact files by their age |

## `vcol append`

Add rows from CSV, JSON lines, .vcol or standard input.

```text
vcol append FILE [SOURCE...]
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `--sheet NAME` | a file of Excel: this sheet, or its number (the first one) |
| `--no-names` | a file of Excel: the first row is data, the columns are called A, B, .. |
| `--from FORMAT` | csv, jsonl, xlsx or a format of trees and graphs, when the name does not say it |
| `--names ROLE=NAME,..` | trees and graphs: other names for id, source, target, parent, nodes, edges, children, weight, name, length |
| `--nodes FILE` | --from edges: the table of the nodes |
| `--directed` | a graph, when its file does not say it |
| `--undirected` | the same: edges without a direction |
| `--strict` | trees and graphs: stop at what has no place here |
| `-k, --key COLUMN` | rows with a value that is there already replace the old ones |
| `--keep` | keep the old values as a version (vcol log, vcol restore) |
| `--keep-days N` | the same, but only for N days |
| `--label TEXT` | a text for the version |

## `vcol paste`

Add columns from CSV or JSON lines, row by row.

```text
vcol paste FILE SOURCE
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `--from FORMAT` | csv or jsonl, when the name does not say it |
| `--keep` | keep the old values as a version (vcol log, vcol restore) |
| `--keep-days N` | the same, but only for N days |
| `--label TEXT` | a text for the version |

## `vcol edit`

Change a file that lies in another one.

```text
vcol edit FILE::PLACE COMMAND...
```

Takes a copy out, runs the command on it (its file is left out, or written as {}) and puts it back whole, when nobody changed it meanwhile.

```text
vcol edit 'big.vcol::files.data[7]' set total=5 -w "id = 7"
vcol edit 'backup.vcol::2026/sales.vcol' rm -w "year < 2020"
```

Reading needs no edit: vcol cat 'big.vcol::files.data[7]::orders'

## `vcol set`

Change values; COLUMN:=null makes nulls.

```text
vcol set FILE COLUMN=VALUE...
```

```text
vcol set shop.vcol -t orders state=sent -w "id = 7"
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `-w, --where CONDITION` | only these rows: "price \>= 10 and state = 'new'" |
| `--row 0,5,10-19` | these rows; the first one is 0 |
| `--all` | all rows |
| `--dry-run` | only say how many rows it would be |
| `--keep` | keep the old values as a version (vcol log, vcol restore) |
| `--keep-days N` | the same, but only for N days |
| `--label TEXT` | a text for the version |

## `vcol rm`

Delete rows, columns or a table, never the file.

```text
vcol rm FILE
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `-w, --where CONDITION` | only these rows: "price \>= 10 and state = 'new'" |
| `--row 0,5,10-19` | these rows; the first one is 0 |
| `--all` | all rows |
| `--dry-run` | only say how many rows it would be |
| `-c, --columns A,B` | only these columns |
| `--drop` | the whole table of a database file |
| `--keep` | keep the old values as a version (vcol log, vcol restore) |
| `--keep-days N` | the same, but only for N days |
| `--label TEXT` | a text for the version |

## `vcol mv`

Another name for the file, or for a column, a table or a database in it.

```text
vcol mv FILE [OLD] NEW
```

```text
vcol mv shop.vcol store.vcol: its programs and rights (.qvcol), its history and its signatures go along.
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `--rename-table` | a table, not a column |
| `--rename-db` | a database |

## `vcol cp`

Copy a file, or some rows and columns of it.

```text
vcol cp FILE NEW
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `-c, --columns A,B` | only these columns |
| `-w, --where CONDITION` | only these rows: "price \>= 10 and state = 'new'" |
| `--at VERSION` | the table as it was before this change |
| `--untrusted` | a file from somebody else: every byte is checked first, by the reader in Rust |
| `--key FILE` | a public key: the file must be signed with it (with --untrusted) |
| `--secret-file FILE` | the file is encrypted with the secret in FILE |
| `--optimize N` | 0 to 3: a smaller file, for more time |
| `--level N` | level of zstd |
| `--safe` | a file that --untrusted can check |
| `--hashes` | with SHA-256 of its parts (safe files) |
| `--lepton` | JPEG files in columns of images a fifth smaller, but slower to read |
| `--mask COL=HOW,..` | hide values: null, fixed (\*\*\*), last4, hash |
| `--mask-key FILE` | the secret of hash: the same value and key, the same hash |
| `--force` | replace the file when it exists |

## `vcol merge`

One file with the rows of several.

```text
vcol merge NEW FILE...
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `-c, --columns A,B` | only these columns |
| `-w, --where CONDITION` | only these rows: "price \>= 10 and state = 'new'" |
| `--at VERSION` | the table as it was before this change |
| `--untrusted` | a file from somebody else: every byte is checked first, by the reader in Rust |
| `--key FILE` | a public key: the file must be signed with it (with --untrusted) |
| `--secret-file FILE` | the file is encrypted with the secret in FILE |
| `--optimize N` | 0 to 3: a smaller file, for more time |
| `--level N` | level of zstd |
| `--safe` | a file that --untrusted can check |
| `--hashes` | with SHA-256 of its parts (safe files) |
| `--lepton` | JPEG files in columns of images a fifth smaller, but slower to read |
| `--mask COL=HOW,..` | hide values: null, fixed (\*\*\*), last4, hash |
| `--mask-key FILE` | the secret of hash: the same value and key, the same hash |
| `--force` | replace the file when it exists |

## `vcol split`

Several files with N rows each.

```text
vcol split FILE PREFIX -n ROWS
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `-n, --rows N` | at most N rows |

## `vcol touch`

The time of a file becomes now.

```text
vcol touch FILE...
```

## `vcol tidy`

Remove, move or compact files by their age.

```text
vcol tidy FOLDER [PATTERN]
```

Without --remove, --move or --compact it only lists them; without --yes nothing is changed. Files of a dataset, of partitions or of versions are never touched.

```text
vcol tidy logs "*.vcol" --days 30 --move old --yes
```

| Option | Meaning |
|---|---|
| `--days N` | older than so many days, by the time of the last change |
| `--remove` | delete them |
| `--move FOLDER` | move them there, with their folders |
| `--compact` | write their changes into the columns |
| `--dry-run` | only say what would happen |

---

[Back to the overview](README.md)
