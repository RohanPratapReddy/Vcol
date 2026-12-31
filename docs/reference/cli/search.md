# Search

Find rows and values.

> **Status:** the text of each command is that of its built-in help in version 0.0.0 (`vcol help COMMAND`).
>
> Options that every command has: [conventions](conventions.md#options-of-every-command).

| Command | What it does |
|---|---|
| [`grep`](#vcol-grep) | rows in which a value fits a pattern |
| [`find`](#vcol-find) | rows that meet a condition, with their numbers |
| [`cut`](#vcol-cut) | some of the columns |
| [`get`](#vcol-get) | one value as it is: a stored file, a long text |
| [`search`](#vcol-search) | a pattern in files of any kind, archives, file systems, tables and versions _(in development)_ |

## `vcol grep`

Rows in which a value fits a pattern.

```text
vcol grep PATTERN FILE...
```

. [a-z] \* + ? ^ $ \| \\d \\w \\s. Ends with 1 when there is none.

```text
vcol grep -i "^ann" people.vcol -c name
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `-c, --columns A,B` | only these columns |
| `-w, --where CONDITION` | only these rows: "price \>= 10 and state = 'new'" |
| `-i, --ignore-case` | a is A (letters of ASCII) |
| `-v, --invert` | rows in which it is not |
| `-F, --fixed` | the pattern is plain text |
| `--count` | only how many rows |
| `-n, --number` | with the number of every row |
| `-m, --rows N` | at most N rows |
| `--at VERSION` | the table as it was before this change |
| `--untrusted` | a file from somebody else: every byte is checked first, by the reader in Rust |
| `--key FILE` | a public key: the file must be signed with it (with --untrusted) |
| `--secret-file FILE` | the file is encrypted with the secret in FILE |

## `vcol find`

Rows that meet a condition, with their numbers.

```text
vcol find FILE... -w CONDITION
```

= != \< \<= \> \>= ^= (begins with), between A and B, is null, is not null; joined by and, or by or.
Where \< and \> mean something else: lt le gt ge eq ne.

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `-w, --where CONDITION` | only these rows: "price \>= 10 and state = 'new'" |
| `-c, --columns A,B` | only these columns |
| `-m, --rows N` | at most N rows |
| `--at VERSION` | the table as it was before this change |
| `--untrusted` | a file from somebody else: every byte is checked first, by the reader in Rust |
| `--key FILE` | a public key: the file must be signed with it (with --untrusted) |
| `--secret-file FILE` | the file is encrypted with the secret in FILE |

## `vcol cut`

Some of the columns.

```text
vcol cut FILE... -c COLUMNS
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `-c, --columns A,B` | only these columns |
| `-w, --where CONDITION` | only these rows: "price \>= 10 and state = 'new'" |
| `-n, --number` | with the number of every row |
| `-m, --rows N` | at most N rows |
| `--skip N` | not the first N rows |
| `--at VERSION` | the table as it was before this change |
| `--untrusted` | a file from somebody else: every byte is checked first, by the reader in Rust |
| `--key FILE` | a public key: the file must be signed with it (with --untrusted) |
| `--secret-file FILE` | the file is encrypted with the secret in FILE |

## `vcol get`

One value as it is: a stored file, a long text.

```text
vcol get FILE -c COLUMN --row N
```

```text
vcol get photos.vcol -c image --row 3 -o photo.jpg
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `-c, --columns COLUMN` | its column |
| `--row N` | its row; the first one is 0 |
| `--at VERSION` | the table as it was before this change |
| `--untrusted` | a file from somebody else: every byte is checked first, by the reader in Rust |
| `--key FILE` | a public key: the file must be signed with it (with --untrusted) |
| `--secret-file FILE` | the file is encrypted with the secret in FILE |

## `vcol search`

A pattern in files of any kind, archives, file systems, tables and versions. _In development._

```text
vcol search PATTERN FILE...
```

What a file is stands in its first bytes: nobody has to say it. Word and PDF files are searched by their words, also inside archives and file systems. In tables, numbers, dates and true/false count too. Ends with 1 when there is none.
(a|b) [a-z] \\d \\w \\p{L} ^ $ \\b \* + ? {2,5} (?i) (?=..) (?\<=..) \\1 (?\>..) \*+. No pattern hangs: one with \\1, (?\>) or \*+ that needs too many steps ends and says so.

```text
vcol search timeout server.log
vcol search "user=\d+ .*(fail|refus)" backup.vcol --name "*.log"
vcol search needle shop.vcol -t orders
vcol search "4D 5A ?? 00" game.bin --hex
vcol search budget report.pdf notes.docx
vcol search secret files.vcol --versions
```

| Option | Meaning |
|---|---|
| `-i, --ignore-case` | a is A. Without it, letters count when the pattern has a capital one |
| `--case` | a is never A |
| `-F, --plain` | no pattern: just these characters |
| `-w, --word` | only whole words |
| `--hex` | bytes: "4D 5A ?? 00" |
| `--across` | a hit may go over the end of a line |
| `--in FOLDER` | of an archive or a file system: only there |
| `--name NAMES` | of an archive or a file system: only files that fit, such as \*.log |
| `-t, --table NAME` | only this table |
| `--version NAME` | in this version of the file |
| `--versions` | in the file and all its versions |
| `-c, --count` | only how many lines or cells there are |
| `-n, --rows N` | at most N hits |
| `--binary` | also files that are no text |
| `--bytes` | a file of Vcol, too, as it lies on the disk |

---

[Back to the overview](README.md)
