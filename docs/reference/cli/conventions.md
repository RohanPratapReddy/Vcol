# Conventions

What holds for every command.

> **Status:** describes version 0.0.0. The examples on this page were run with it.

```text
vcol COMMAND [OPTIONS] FILE ...
vcol help                  all commands
vcol help COMMAND          one command with its options
```

## Names of files

| Written as | Meaning |
|---|---|
| `sales.vcol` | a file |
| `shop.vcol -t orders` | the table `orders` of a file with several tables |
| `shop.vcol -t archive.orders` | the table `orders` in the database `archive`; `--db archive -t orders` says the same |
| `'backup.vcol::2026/sales.vcol'` | a file inside an archive or a file system |
| `'big.vcol::files.data[7]'` | a file that is the value in row 7 of the column `data`, table `files` |
| `sales.vcol@dev` | the branch `dev` of a file with versions beside it |
| `--` | behind it, arguments that begin with a dash are no options |

A file with one table needs no `-t`. Quote names with `::` and `[ ]`, because a shell may read the brackets as a pattern.

Rows are counted from 0. `--row`, `--skip` and the column `row` in answers all use this number.

## Options

Options may stand before or behind the names of files. These say the same:

```text
vcol head -n 10 shop.vcol
vcol head -n10 shop.vcol
vcol head --rows 10 shop.vcol
vcol head --rows=10 shop.vcol
```

Letters without a value can be joined: `-iv` is `-i -v`. Sizes may end with `k`, `M` or `G`, which are powers of 1024: `16M` is 16,777,216.

An option that a command does not know is an error. One that had no effect is named at the end.

### Options of every command

| Option | Meaning |
|---|---|
| `-h, --help` | what the command does |
| `-o, --output FILE` | write there, not to the terminal. The file appears only when it is whole |
| `-q, --quiet` | only errors and results |
| `-y, --yes` | do not ask |
| `--json` | one JSON object in a line for every row |
| `--csv` | CSV |
| `--tsv` | tab-separated text, as it is in a pipe |
| `--grid` | a table for people, as it is on a terminal |
| `--no-header` | without the line of names |
| `--wide` | do not cut long values in a table |
| `--color WHEN` | `auto`, `always` or `never` |
| `--metrics` | at the end, what the library did and how long it took |

These are for sealed files:

| Option | Meaning |
|---|---|
| `--seal-key FILE` | check the file with this key while it is read; with the private key it can be changed |
| `--seal-password` | the same with the password of the seal |
| `--seal-password-file FILE` | the same, read from `FILE` |
| `--seal-to FILE` | change a file that was hidden for receivers: their public keys, again for more |
| `--seal-set FILE` | with `--untrusted`: the lookup file (`*.ptn.lku`) of the sealed set that the file belongs to |
| `--seal-trust` | with `--untrusted`: trust whoever sealed the file, so that files outside the safe class are read too |
| `--seal-change` | commands that can read and write, such as `sql` or `import`: change the sealed file and seal it again |

## Output formats

On a terminal rows come as a table. In a pipe or a file they come as tab-separated text, so other programs can read them.

```text
$ vcol cat orders.vcol --grid
id  state  price
--  -----  -----
 1  new     10.5
 2  sent    20.0
 3  new    null
```

```text
$ vcol cat orders.vcol --json
{"id":1,"state":"new","price":10.5}
{"id":2,"state":"sent","price":20.0}
{"id":3,"state":"new","price":null}
```

A missing value is `null` in a table and in JSON, and `\N` in tab-separated text. Rows go to standard output; messages and errors go to standard error.

## Conditions

`-w` takes a condition. A column stands on the left, a value on the right; texts stand in single quotes.

```text
$ vcol find orders.vcol -w "price >= 10 and state = 'new'" --grid
row  id  state  price
---  --  -----  -----
  0   1  new     10.5
```

| Written as | Meaning |
|---|---|
| `=` `!=` `<` `<=` `>` `>=` | compares |
| `lt` `le` `gt` `ge` `eq` `ne` | the same, where a shell gives `<` and `>` another meaning |
| `^=` | begins with |
| `between A and B` | from A to B |
| `is null`, `is not null` | the value is missing, or is there |
| `and`, `or` | joins conditions: all by `and`, or all by `or` |

For anything more, use [SQL](query.md).

## Questions before a change

Before something is lost for good, `vcol` says what will happen and asks. In a script nobody can answer, so nothing is done and the command ends with 2, unless you say `--yes`:

```text
$ vcol rm orders.vcol -w "id = 1"
orders.vcol: 1 row will be deleted, and the old values are gone for good (--keep keeps them)
Nothing was done. In a script, say --yes
```

## Exit codes

| Code | Meaning |
|---:|---|
| 0 | done |
| 1 | nothing was found, or there is a difference |
| 2 | wrong use of the command |
| 3 | failed |
| 4 | a file, table or column is not there |
| 5 | busy: another program holds it; try again |
| 6 | the file is damaged |
| 7 | not allowed |
| 8 | the data does not fit |
| 130 | stopped with Ctrl+C |

## Environment variables

| Variable | Meaning |
|---|---|
| `NO_COLOR` | no colours |
| `VCOL_LIMIT_MB` | the most memory that a single decoded column or result may take; 4096 when it is not set |
| `VCOL_NO_MMAP=1` | read files into memory in place of mapping them |
| `VCOL_UNTRUSTED=1` | check every file whole before its first value is given out |
| `VCOL_AUTHOR` | who is named as the author of a new version |
| `VCOL_ZSTD_LIBRARY` | the one zstd library to use, as a whole path |
| `VCOL_BOX` | the program that unpacks files from others apart from this one |

## Completion

Tab completes commands, options and names in Bash, Zsh, fish and PowerShell: see [`vcol completion`](program.md#vcol-completion).

---

[Back to the overview](README.md)
