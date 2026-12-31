# Convert

From and to other formats.

> **Status:** the text of each command is that of its built-in help in version 0.0.0 (`vcol help COMMAND`).
>
> Options that every command has: [conventions](conventions.md#options-of-every-command).

| Command | What it does |
|---|---|
| [`import`](#vcol-import) | CSV, JSON lines, Excel, a dump, trees or graphs -\> .vcol |
| [`export`](#vcol-export) | .vcol -\> CSV, JSON lines, Excel, a dump, trees or graphs |
| [`pkg`](#vcol-pkg) | data and all that belongs to them as one file, to send or keep |
| [`external`](#vcol-external) | use the LibreOffice or ffmpeg of this computer _(in development)_ |
| [`dev`](#vcol-dev) | check, build, test and run code in a file system, with your compilers _(in development)_ |
| [`office`](#vcol-office) | documents, sheets and slides into other formats, with your LibreOffice _(in development)_ |
| [`ffmpeg`](#vcol-ffmpeg) | sound, films and pictures, with your ffmpeg _(in development)_ |
| [`pack`](#vcol-pack) | several files as one plain file with a table for each |
| [`unpack`](#vcol-unpack) | every table of a plain file as a file of its own |
| [`partitions`](#vcol-partitions) | tables cut into many files |

## `vcol import`

CSV, JSON lines, Excel, a dump, trees or graphs -\> .vcol.

```text
vcol import SOURCE FILE
```

Also files with saved objects of other languages: pickle and marshal of Python, serialized objects of Java, V8 and Go (gob). They are
read as data and nothing in them is ever run. --from pickle, marshal, java, v8 or gob, when the name does not say it.

| Option | Meaning |
|---|---|
| `--sheet NAME` | a file of Excel: this sheet, or its number (the first one); '\*': every sheet a table |
| `--plain` | with -t or every sheet: a plain file with several tables, no database |
| `--no-names` | a file of Excel: the first row is data, the columns are called A, B, .. |
| `--permissions WHAT` | of the new file: letters of rwacduvp, or all, readonly, append-only, no-delete, inbox, locked (vcol perms) |
| `--no-versions-inside` | the new file never keeps versions of its own |
| `-t, --table [DB.]TABLE` | as this table of a database file |
| `--db NAME` | into this database |
| `--from FORMAT` | csv, jsonl, the dump of postgres, mysql, sqlite, mongo, redis, saved objects: pickle, marshal, java, v8, gob, or trees and graphs: graphml, node-link, mtx, nested, newick, nexus, edges, parents |
| `--names ROLE=NAME,..` | trees and graphs: other names for id, source, target, parent, nodes, edges, children, weight, name, length |
| `--nodes FILE` | --from edges: the table of the nodes |
| `--directed` | a graph, when its file does not say it |
| `--undirected` | the same: edges without a direction |
| `--types COLUMN=TYPE,..` | CSV and JSON lines: i8, f4, text, json, date, decimal:2, enum:open\|paid, bytes, complex:4, fraction, tree, graph, machine, ..; else the values decide |
| `--strict` | a dump, trees and graphs: stop at what cannot be taken over |
| `--optimize N` | 0 to 3: a smaller file, for more time |
| `--lepton` | JPEG files in columns of images a fifth smaller, but slower to read |

## `vcol export`

.vcol -\> CSV, JSON lines, Excel, a dump, trees or graphs.

```text
vcol export FILE [TARGET]
```

```text
vcol export shop.vcol shop.sql --to postgres
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `-c, --columns A,B` | only these columns |
| `-w, --where CONDITION` | only these rows: "price \>= 10 and state = 'new'" |
| `-n, --rows N` | at most N rows |
| `--to FORMAT` | csv, jsonl, xlsx, vcol, a dump for postgres, mysql, sqlite, mongo, redis, or trees and graphs: graphml, node-link, mtx, nested, newick, nexus, dot, edges, nodes, parents |
| `--sheet NAME` | Excel: a saved view of the database file, with its steps and conditional formats |
| `--formats FILE` | Excel: conditional formats as JSON, as "formats" of utils/blocks (- is the standard input) |
| `--row N` | trees and graphs: only this row, from 0 |
| `--names ROLE=NAME,..` | trees and graphs: other names for id, source, target, parent, nodes, edges, children, weight, name, length |
| `--strict` | a dump, trees and graphs: stop at what cannot be said there |
| `--cut` | a file of Excel: cut texts off after 32767 characters, the most a cell holds |
| `--escape` | texts that a spreadsheet would run get a ' in front |
| `--at VERSION` | the table as it was before this change |
| `--untrusted` | a file from somebody else: every byte is checked first, by the reader in Rust |
| `--key FILE` | a public key: the file must be signed with it (with --untrusted) |
| `--secret-file FILE` | the file is encrypted with the secret in FILE |
| `--force` | replace the file when it exists |

## `vcol pkg`

Data and all that belongs to them as one file, to send or keep.

```text
vcol pkg [list|check|unpack|join] FILE...
```

A package holds the data, from Config.vcol what belongs to them (programs, pages, history), their versions, and logs if you say so. It is never changed.

```text
vcol pkg sales.vcol                     makes sales.pkg.vcol. Others can go on working meanwhile
vcol pkg data -o march.pkg.vcol         a folder: all Vcol files in it and below
vcol pkg big.vcol --part 2G             big-1-of-4.pkg.vcol ..; all parts in one folder are read as one
vcol pkg list march.pkg.vcol            what is in it, and which state of the data
vcol pkg check march.pkg.vcol           every byte; 1 when something is wrong
vcol pkg unpack march.pkg.vcol [FOLDER] checks all of it first, and writes over nothing
vcol pkg join big-1-of-4.pkg.vcol big.pkg.vcol
```

A package with one file can be read like that file: vcol head sales.pkg.vcol. Nothing in a package runs; its programs have to be approved after unpacking.

| Option | Meaning |
|---|---|
| `--part SIZE` | in parts of this size: 100M, 4G. NAME-1-of-n.pkg.vcol |
| `--logs` | also the logs of this account, whole; they say who did what |
| `--log FILE` | this log or audit trail; may be given more than once |
| `--all-logs` | logs and crash reports |
| `--no-history` | without the histories |
| `--no-versions` | without the versions |
| `--repair PCT` | repair bytes, 0 to 50 percent (5) |
| `--as NAME` | unpack: the file and all that belongs to it get this name |
| `--untrusted` | as a file from somebody else |

## `vcol external`

Use the LibreOffice or ffmpeg of this computer.

_In development: in no release yet, and not tested._

```text
vcol external [list | link NAME [PATH] | unlink NAME]
```

```text
vcol external                                   which ones are there, and which may be used
vcol external link libreoffice
vcol external link ffmpeg /opt/ffmpeg/bin/ffmpeg
vcol external unlink ffmpeg
```

NAME: libreoffice or ffmpeg. Vcol does not come with them and does not fetch them: https://www.libreoffice.org, https://ffmpeg.org. Until one is linked it is never used. Their licences, and patents on formats, are between you and them.

## `vcol dev`

Check, build, test and run code in a file system, with your compilers.

_In development: in no release yet._

```text
vcol dev FILE WHAT FOLDER [WORDS] | tools | on NAME [PATH] | off NAME
```

```text
Vcol comes with no compiler and no language. It uses those that you have installed and switched on:
  vcol dev                               which ones are there
  vcol dev on all                        or: on rust, on gcc /opt/gcc/bin/gcc

  vcol dev my.vcol languages /code       what is in the folder, and a proposal for its code.yaml
  vcol dev my.vcol trust /code           building is running: look at the files first
  vcol dev my.vcol build /code
  vcol dev my.vcol test /code
  vcol dev my.vcol run /code --file hello.c -- first second
  vcol dev my.vcol task /code NAME       a task of code.yaml
  vcol dev my.vcol keep /code app bin/app     from the copy into the file; nothing else comes back

code.yaml names languages, versions, libraries and tasks in one place:
  vcol dev my.vcol lock /code python     the versions and hashes of the libraries
  vcol dev my.vcol plan /code            what is there and what would be fetched
  vcol dev my.vcol install /code         shows the same, asks, and fetches it

Everything runs in a copy, without the network and without seeing your other files. Ends with 1 when the build or a test failed.
  vcol dev clean                         all copies and all that was installed
  vcol dev allow USER | forbid USER | builders     who may build here over vcol app
```

| Option | Meaning |
|---|---|
| `--file PATH` | check, build, test, run: only this file |
| `--input FILE` | run: what the program reads, - is standard input |
| `--limit SECONDS` | at most so long |
| `--force` | keep: also over a file that is there |
| `--strict` | trust: every changed file asks again, not only those that decide what a build does |
| `--less` | trust: also run where this system has no locks |
| `--user NAME` | as this user of the file system |

How it works, `code.yaml` and the locks: [Code and compilers](../../guides/code.md).

## `vcol office`

Documents, sheets and slides into other formats, with your LibreOffice.

_In development: in no release yet, and not tested._

```text
vcol office FILE NEW
```

```text
vcol office letter.odt letter.pdf
vcol office old.xls new.xlsx
vcol office slides.pptx slides.pdf --force
vcol office --kinds
```

First: vcol external link libreoffice. Macros are switched off; files with a password cannot be read.

| Option | Meaning |
|---|---|
| `--kinds` | which endings can be read and written |
| `--sheet N` | into a .csv: this sheet; the first one is 1 |
| `--to ENDING` | what it becomes, when the name of the new file does not say it |
| `--limit SECONDS` | at most so long |
| `--force` | replace the file when it exists |

## `vcol ffmpeg`

Sound, films and pictures, with your ffmpeg.

_In development: in no release yet, and not tested._

```text
vcol ffmpeg FILE [NEW]
```

```text
vcol ffmpeg film.mkv                             what is in it
vcol ffmpeg film.mkv film.webm --width 1280
vcol ffmpeg film.mp4 part.mp4 --from 1:30 --length 20 --video copy --audio copy
vcol ffmpeg film.mp4 picture.png --from 12.5
vcol ffmpeg --codecs
```

First: vcol external link ffmpeg.

| Option | Meaning |
|---|---|
| `--codecs` | what this ffmpeg can write |
| `--from TIME` | only from there on: 90, 1:30 or 0:01:30.5 |
| `--length TIME` | only so much |
| `--video CODEC` | one of --codecs, or copy: the same bytes |
| `--audio CODEC` | one of --codecs, or copy |
| `--width N` | so wide; the height follows |
| `--height N` | so high |
| `--fps N` | pictures in a second |
| `--quality N` | 0 to 63, less is better |
| `--video-k N` | kbit per second for the picture |
| `--audio-k N` | kbit per second for the sound |
| `--sound N` | samples of sound in a second |
| `--channels N` | 1 to 8 |
| `--silent` | without sound |
| `--no-tags` | without title, place and other notes |
| `--to ENDING` | what it becomes, when the name of the new file does not say it |
| `--limit SECONDS` | at most so long |
| `--force` | replace the file when it exists |

## `vcol pack`

Several files as one plain file with a table for each.

```text
vcol pack NEW.vcol [NAME=]FILE...
```

FILE: a .vcol file. It gives all its tables; a table is called like its file, or NAME.

```text
vcol import data.csv all.vcol -t NAME adds a table from another kind of file, vcol rm all.vcol --drop -t NAME takes one out.
```

| Option | Meaning |
|---|---|
| `-t, --table NAME` | only this table of a FILE with several |
| `--db NAME` | this database of a database file (main) |
| `--append` | the file is there: more tables for it |
| `--level N` | level of zstd |
| `--force` | replace the file when it exists |

## `vcol unpack`

Every table of a plain file as a file of its own.

```text
vcol unpack FILE FOLDER
```

| Option | Meaning |
|---|---|
| `-t, --table A,B` | only these tables |
| `--level N` | level of zstd |
| `--force` | replace files that exist |

## `vcol partitions`

Tables cut into many files.

```text
vcol partitions WHAT SET.ptn.lku [TABLE [FILE]]
```

WHAT: list, create, add, pack, append, update, delete, read, export, where, limits, clean, rebuild

```text
vcol partitions add    sales.ptn.lku orders orders.csv --rows 1M              files of a million rows; makes the set when it is not there
vcol partitions add    sales.ptn.lku visits visits.vcol --column day --unit month
vcol partitions add    sales.ptn.lku photos photos.vcol --column-sets "id,name;photo"
vcol partitions pack   sales.ptn.lku shops.vcol towns=t.vcol                    all their tables into one file of the set
vcol partitions append sales.ptn.lku orders more.jsonl
vcol partitions update sales.ptn.lku orders prices.csv --start 500             rows 500, 501, .. by id; only the columns of the file
vcol partitions read   sales.ptn.lku orders --start 2000000 --count 20 -c id,price
vcol partitions where  sales.ptn.lku orders --ids 7,2000001                    which files have them
vcol partitions export sales.ptn.lku orders all.vcol
vcol partitions list   sales.ptn.lku
```

FILE: .vcol, .csv, .jsonl or .xlsx. Every file of a set is a whole .vcol file. A row keeps its id for good; its number is what a person counts. 1M here is 1,048,576.

| Option | Meaning |
|---|---|
| `--by HOW` | add: rows (the default), sizes, shuffle, value or hash |
| `--rows N` | add: so many rows in each file; --by sizes: 100,200,.. |
| `--files N` | add: so many files |
| `--column NAME` | add: a file for each value of this column; with --files: its hash decides |
| `--unit UNIT` | add: a column of dates by year, month or day |
| `--most N` | add: at most so many files for values (1000) |
| `--seed N` | add: --by shuffle gives the same order again |
| `--column-sets A,B;C` | add: A and B in files of their own, C in others, what is left in others |
| `--database` | add: the files are database files |
| `--safe` | add, append: safe files |
| `--level N` | 1 to 22: a smaller file, for more time |
| `--from-table TABLE` | add, append, update: a table of a database file |
| `--sheet NAME` | add, append, update: a sheet of a file of Excel |
| `-c, --columns A,B` | only these columns |
| `--ids 1,2,..` | read, where, delete: these rows, by id |
| `--start N` | read, where, delete: from this row number on; update: from this id on |
| `--count N` | so many rows (read: 1000) |
| `--limit-rows N` | create, add, limits, rebuild: an append begins a new file after so many rows |
| `--limit-bytes SIZE` | the same by size |
| `--ecc PERCENT` | create, add, rebuild: error correction of the lookup file: 0, 20, 50 or 80 (50) |
| `--folders N` | look for moved files so many folders deep |
| `--force` | replace the file when it exists |

---

[Back to the overview](README.md)
