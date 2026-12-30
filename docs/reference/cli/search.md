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

---

[Back to the overview](README.md)
