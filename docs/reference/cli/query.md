# Query

SQL, documents, keys and formulas, and the commands kept in a `.qvcol` file.

> **Status:** the text of each command is that of its built-in help in version 0.0.0 (`vcol help COMMAND`).
>
> Options that every command has: [conventions](conventions.md#options-of-every-command).

| Command | What it does |
|---|---|
| [`step`](#vcol-step) | state machines: what comes next in this state |
| [`query`](#vcol-query) | SQL or a document command, whichever it is |
| [`sql`](#vcol-sql) | SQL |
| [`doc`](#vcol-doc) | commands for documents |
| [`key`](#vcol-key) | commands for keys and values |
| [`programs`](#vcol-programs) | the triggers, functions, procedures and scripts of a file |
| [`write`](#vcol-write) | commands into the .qvcol file itself, to be run later |
| [`run`](#vcol-run) | runs what is written in the .qvcol file |
| [`text`](#vcol-text) | the commands that are written in the .qvcol file |
| [`blocks`](#vcol-blocks) | formulas, filters, lookups, pivots, charts and goals, as in a spreadsheet |
| [`shell`](#vcol-shell) | all of these, line by line |

## `vcol step`

State machines: what comes next in this state.

```text
vcol step FILE [STATE]
```

```text
vcol step orders.vcol -c machine --row 3 waiting --event paid
```

Every transition that fits, in the order of trying; the first one whose guard says yes is the one.
Nothing is called: guards and actions are names. Without STATE: the start. Without a reason: transitions that need none.

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `-c, --columns COLUMN` | the column of machines, when there are several |
| `--row N` | its row (0) |
| `--event NAME` | this event came |
| `--value JSON` | this value came |
| `--waited TIME` | so long in this state: 90, 1500ms, 2h |
| `--previous STATE` | the state before, for transitions that go back |
| `--to STATE` | the state that the event names |
| `--doubts` | what looks like a mistake in the machine; ends with 1 if anything does |
| `--at VERSION` | the table as it was before this change |
| `--untrusted` | a file from somebody else: every byte is checked first, by the reader in Rust |
| `--key FILE` | a public key: the file must be signed with it (with --untrusted) |
| `--secret-file FILE` | the file is encrypted with the secret in FILE |

## `vcol query`

SQL or a document command, whichever it is.

```text
vcol query FILE [COMMAND]
```

```text
vcol query shop.vcol "SELECT * FROM orders"
vcol query shop.vcol "db.orders.find({price: {$gt: 10}})"
```

Commands work on .vcol database files only.

| Option | Meaning |
|---|---|
| `-f, --file FILE` | the commands are in FILE, - is standard input |
| `--tx` | all of the commands, or none of them |
| `-p, --param VALUE` | a value for $1 or ?; again for the next one. text:42 is a text, null: is null |
| `--types` | documents with the types of their numbers |
| `--pretty` | documents over several lines |
| `--keep-days N` | what the commands delete or replace can be got back for N days (vcol log, vcol restore) |
| `--db NAME` | the database to begin with |
| `--keep-going` | go on with the next command behind an error |
| `--time` | how long each command took |
| `--read-only` | nothing can be changed |
| `--user NAME` | log in as NAME (SET RIGHTS passwords); the password is asked for |
| `--password-file FILE` | or read from FILE |
| `--memory SIZE` | what a command may take, like 1G (256M) |

## `vcol sql`

SQL.

```text
vcol sql FILE [COMMAND]
```

```text
vcol sql shop.vcol "SELECT * FROM orders WHERE id = $1" -p 7
vcol sql shop.vcol --tx -f changes.sql
```

| Option | Meaning |
|---|---|
| `-f, --file FILE` | the commands are in FILE, - is standard input |
| `--tx` | all of the commands, or none of them |
| `-p, --param VALUE` | a value for $1 or ?; again for the next one. text:42 is a text, null: is null |
| `--keep-days N` | what the commands delete or replace can be got back for N days (vcol log, vcol restore) |
| `--db NAME` | the database to begin with |
| `--keep-going` | go on with the next command behind an error |
| `--time` | how long each command took |
| `--read-only` | nothing can be changed |
| `--user NAME` | log in as NAME (SET RIGHTS passwords); the password is asked for |
| `--password-file FILE` | or read from FILE |
| `--memory SIZE` | what a command may take, like 1G (256M) |

## `vcol doc`

Commands for documents.

```text
vcol doc FILE [COMMAND]
```

```text
vcol doc shop.vcol "db.orders.find({price: {$gt: 10}}).sort({price: -1}).limit(5)"
vcol doc shop.vcol "{count: 'orders'}"
```

| Option | Meaning |
|---|---|
| `-f, --file FILE` | the commands are in FILE, - is standard input |
| `--tx` | all of the commands, or none of them |
| `--types` | documents with the types of their numbers |
| `--pretty` | documents over several lines |
| `--keep-days N` | what the commands delete or replace can be got back for N days (vcol log, vcol restore) |
| `--db NAME` | the database to begin with |
| `--keep-going` | go on with the next command behind an error |
| `--time` | how long each command took |
| `--read-only` | nothing can be changed |
| `--user NAME` | log in as NAME (SET RIGHTS passwords); the password is asked for |
| `--password-file FILE` | or read from FILE |
| `--memory SIZE` | what a command may take, like 1G (256M) |

## `vcol key`

Commands for keys and values.

```text
vcol key FILE [COMMAND ARGUMENT...]
```

```text
vcol key shop.vcol SET name Ann
vcol key shop.vcol GET name
vcol key shop.vcol "SET name 'Ann B.'" --keep
```

Options stand before the command, or behind one that is a single argument.

| Option | Meaning |
|---|---|
| `-f, --file FILE` | the commands are in FILE, one in a line |
| `-x, --stdin` | the last argument comes from standard input |
| `--keep` | keep the old values as a version (vcol log, vcol restore) |
| `--keep-days N` | the same, but only for N days |
| `--label TEXT` | a text for the version |
| `--db NAME` | the database to begin with |
| `--keep-going` | go on with the next command behind an error |
| `--time` | how long each command took |
| `--read-only` | nothing can be changed |
| `--user NAME` | log in as NAME (SET RIGHTS passwords); the password is asked for |
| `--password-file FILE` | or read from FILE |
| `--memory SIZE` | what a command may take, like 1G (256M) |

## `vcol programs`

The triggers, functions, procedures and scripts of a file.

```text
vcol programs FILE
```

```text
vcol programs shop.vcol --text
vcol programs shop.vcol --changes
vcol programs shop.vcol --approve
```

Programs that came with a file from elsewhere run only after this

| Option | Meaning |
|---|---|
| `--text` | with their texts |
| `--changes` | only what is new, changed or gone since they were approved here |
| `--approve` | show them, ask, and let them run on this computer |

## `vcol write`

Commands into the .qvcol file itself, to be run later.

```text
vcol write FILE [COMMANDS]
```

```text
vcol write shop.qvcol "CREATE TABLE t (a int); INSERT INTO t VALUES (1)"
vcol write shop.qvcol -f setup.sql --run
```

SQL, document, key and cluster commands in one text. Without a shop.vcol beside it one is made.

| Option | Meaning |
|---|---|
| `-f, --file FILE` | the commands are in FILE, - is standard input |
| `--add` | behind what is there, not in its place |
| `--run` | and run it |
| `--name NAME` | which text of the file (main) |
| `--rows N` | how many rows of each answer are shown (1000) |

## `vcol run`

Runs what is written in the .qvcol file.

```text
vcol run FILE
```

```text
vcol run shop.qvcol
```

Rows, documents and keys go into shop.vcol; triggers, procedures, rights and sheets stay in shop.qvcol as objects. What was carried out stays in the text, marked as done, and is not run again;
commands that only look run every time. At a mistake it ends there, and the rest can be put right and run again. A done command that is changed counts as a new one.

```text
vcol run shop.qvcol --again 3
```

| Option | Meaning |
|---|---|
| `--name NAME` | which text of the file (main) |
| `--rows N` | how many rows of each answer are shown (1000) |
| `--again N` | only command number N, which was done before, once more |

## `vcol text`

The commands that are written in the .qvcol file.

```text
vcol text FILE
```

```text
vcol text shop.qvcol
vcol text shop.qvcol --state
vcol text shop.qvcol --clear
```

| Option | Meaning |
|---|---|
| `--state` | each command: done, waiting, or always (it only looks and runs every time) |
| `--list` | the names of the texts, and how much of them is done |
| `--clear` | takes the done commands out |
| `--drop` | takes the whole text out |
| `--name NAME` | which text of the file (main) |

## `vcol blocks`

Formulas, filters, lookups, pivots, charts and goals, as in a spreadsheet.

```text
vcol blocks [FILE] [COMMAND]
```

```text
vcol blocks
vcol blocks sales.vcol '{"do": "run", "steps": [{"do": "formula", "name": "Tax", "formula": "=ROUND([Amount]*0.2, 2)"}]}'
vcol blocks sales.vcol -f chart.json
```

Without a file: all functions. The answer is JSON. {"do": "catalog"} names all steps, conditions and charts.

| Option | Meaning |
|---|---|
| `-f, --file FILE` | the command is in FILE, - is standard input |

## `vcol shell`

All of these, line by line.

```text
vcol shell FILE
```

| Option | Meaning |
|---|---|
| `--doc` | begin with documents |
| `--key` | begin with keys |
| `-p, --param VALUE` | a value for $1 or ?; again for the next one. text:42 is a text, null: is null |
| `--types` | documents with the types of their numbers |
| `--pretty` | documents over several lines |
| `--db NAME` | the database to begin with |
| `--keep-going` | go on with the next command behind an error |
| `--time` | how long each command took |
| `--read-only` | nothing can be changed |
| `--user NAME` | log in as NAME (SET RIGHTS passwords); the password is asked for |
| `--password-file FILE` | or read from FILE |
| `--memory SIZE` | what a command may take, like 1G (256M) |
| `--history FILE` | keep what is typed in FILE |

## The program `vcol-query`

A smaller program that has only the commands of this page except `step`. They work the same:

```text
vcol-query sql shop.vcol "SELECT count(*) FROM orders"
vcol-query shop.vcol
```

With a file alone it reads commands line by line, like `vcol shell`.

---

[Back to the overview](README.md)
