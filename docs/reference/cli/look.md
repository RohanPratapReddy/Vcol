# Look

See what is in a file.

> **Status:** the text of each command is that of its built-in help in version 0.0.0 (`vcol help COMMAND`).
>
> Options that every command has: [conventions](conventions.md#options-of-every-command).

| Command | What it does |
|---|---|
| [`ls`](#vcol-ls) | tables of a database, columns of a table, files of a folder |
| [`cat`](#vcol-cat) | all rows |
| [`head`](#vcol-head) | the first 10 rows |
| [`tail`](#vcol-tail) | the last 10 rows |
| [`wc`](#vcol-wc) | how many rows, columns and bytes |
| [`stat`](#vcol-stat) | what is known about a file or a table |
| [`du`](#vcol-du) | where the bytes are |
| [`file`](#vcol-file) | what kind of file it is |
| [`schema`](#vcol-schema) | columns and their types |
| [`code`](#vcol-code) | stored methods, as words that nothing runs |
| [`diff`](#vcol-diff) | what is different; ends with 1 if anything is |
| [`history`](#vcol-history) | what was done to a file, the newest first |
| [`autosave`](#vcol-autosave) | when changes that wait are saved |
| [`config`](#vcol-config) | what lies in the Config.vcol of a folder |
| [`pages`](#vcol-pages) | its summaries, inputs, sheets and pages |
| [`md`](#vcol-md) | Markdown with formulas, as a page _(in development)_ |
| [`lines`](#vcol-lines) | lines of a text of any size and encoding _(in development)_ |
| [`hex`](#vcol-hex) | the bytes of any file _(in development)_ |
| [`docx`](#vcol-docx) | a Word file, as a page _(in development)_ |
| [`pdf`](#vcol-pdf) | the text of a PDF file, or a page as a picture _(in development)_ |
| [`open`](#vcol-open) | a file in another program of this computer _(in development)_ |
| [`tables`](#vcol-tables) | the tables of a file and how many rows they have |
| [`tui`](#vcol-tui) | all of this on the whole terminal, with keys and the mouse |
| [`data`](#vcol-data) | a table of another program: CSV, Excel, JSON, Parquet |
| [`media`](#vcol-media) | a picture, sound or film: what it is, and small changes |
| [`pc`](#vcol-pc) | the drives and folders of this computer, and copies between them and Vcol |

## `vcol ls`

Tables of a database, columns of a table, files of a folder.

```text
vcol ls [FILE|FOLDER]...
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `--untrusted` | as a file from somebody else |
| `-R, --recursive` | folders inside as well |

## `vcol cat`

All rows.

```text
vcol cat FILE...
```

```text
vcol cat shop.vcol -t orders -w "price >= 10" --json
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

## `vcol head`

The first 10 rows.

```text
vcol head FILE...
```

```text
vcol head -20 shop.vcol -t orders
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `-c, --columns A,B` | only these columns |
| `-w, --where CONDITION` | only these rows: "price \>= 10 and state = 'new'" |
| `-n, --rows N` | at most N rows |
| `--number` | with the number of every row |
| `--skip N` | not the first N rows |
| `--sample` | rows from all over the table |
| `--seed N` | another choice of --sample |
| `--at VERSION` | the table as it was before this change |
| `--untrusted` | a file from somebody else: every byte is checked first, by the reader in Rust |
| `--key FILE` | a public key: the file must be signed with it (with --untrusted) |
| `--secret-file FILE` | the file is encrypted with the secret in FILE |

## `vcol tail`

The last 10 rows.

```text
vcol tail FILE...
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `-c, --columns A,B` | only these columns |
| `-w, --where CONDITION` | only these rows: "price \>= 10 and state = 'new'" |
| `-n, --rows N` | at most N rows |
| `--number` | with the number of every row |
| `--at VERSION` | the table as it was before this change |
| `--untrusted` | a file from somebody else: every byte is checked first, by the reader in Rust |
| `--key FILE` | a public key: the file must be signed with it (with --untrusted) |
| `--secret-file FILE` | the file is encrypted with the secret in FILE |

## `vcol wc`

How many rows, columns and bytes.

```text
vcol wc FILE...
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `-w, --where CONDITION` | only these rows: "price \>= 10 and state = 'new'" |
| `--at VERSION` | the table as it was before this change |
| `--untrusted` | a file from somebody else: every byte is checked first, by the reader in Rust |
| `--key FILE` | a public key: the file must be signed with it (with --untrusted) |
| `--secret-file FILE` | the file is encrypted with the secret in FILE |

## `vcol stat`

What is known about a file or a table.

```text
vcol stat FILE...
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `--deep` | read the values too: nulls, the smallest and the largest |

## `vcol du`

Where the bytes are.

```text
vcol du FILE...
```

## `vcol file`

What kind of file it is.

```text
vcol file FILE...
```

## `vcol schema`

Columns and their types.

```text
vcol schema FILE
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `--rules` | also the rules of a database file: keys, checks, defaults |
| `--personal` | columns that look like personal data; a guess |

## `vcol code`

Stored methods, as words that nothing runs.

```text
vcol code FILE [METHOD]
```

```text
vcol code classes.vcol
vcol code classes.vcol Point.move
vcol code classes.vcol --touches
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `-c, --columns COLUMN` | its name; else the first one with code |
| `--row N` | only this row; the first one is 0 |
| `--touches` | what they would reach for: modules, global names, attributes |
| `--at VERSION` | the table as it was before this change |
| `--untrusted` | a file from somebody else: every byte is checked first, by the reader in Rust |
| `--key FILE` | a public key: the file must be signed with it (with --untrusted) |
| `--secret-file FILE` | the file is encrypted with the secret in FILE |

## `vcol diff`

What is different; ends with 1 if anything is.

```text
vcol diff FILE OTHER | FILE --from VERSION
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `-n, --rows N` | at most N rows |
| `--schema` | only the columns |
| `--from VERSION` | with one file: what changed since |
| `--to VERSION` | .. until (now) |
| `--scope NAME` | only the versions of this scope |
| `--at VERSION` | the table as it was before this change |
| `--untrusted` | a file from somebody else: every byte is checked first, by the reader in Rust |
| `--key FILE` | a public key: the file must be signed with it (with --untrusted) |
| `--secret-file FILE` | the file is encrypted with the secret in FILE |

## `vcol history`

What was done to a file, the newest first.

```text
vcol history FILE [on|off|state|list|discard]
```

A file has no history until 'vcol history FILE on'. It is kept in the Config.vcol of the folder, as FILE.hist, and never inside the file.

| Option | Meaning |
|---|---|
| `--most N` | with on: keep at most N entries, the oldest go (0: no limit; without it 65536) |
| `-t, --table NAME` | only what touched this table |
| `--kind WORD` | only this kind of change: append, update, delete, create, drop, backup .. |
| `--who NAME` | only of this person |
| `--from TIME` | not older than this (UTC) |
| `--to TIME` | not newer than this (UTC) |
| `--limit N` | so many entries (100) |
| `--skip N` | without the newest N |

## `vcol id`

Which file it is, whatever it is called.

```text
vcol id [new] FILE
```

Every file has a uid from its first day on. What belongs to a file in Config.vcol is found by it, also after the file got another name by hand.

```text
vcol id shop.vcol
vcol id new copy.vcol                   one of two copies made by hand becomes a file of its own; its pages and programs are copied
```

## `vcol filelog`

What was done with a file and how that went, the newest first.

```text
vcol filelog FILE [on|off|state|list|discard]
```

Opened, commands that ran, saved, slow, refused, failed, with times and codes of errors; never values or texts of commands. A file has no log until 'vcol filelog FILE on'. It is kept in the Config.vcol of the folder, 16 MiB and 30 days at most.
Who changed what: vcol history. The versions of a table: vcol log.

| Option | Meaning |
|---|---|
| `--limit N` | at most N events (100) |
| `--level WORD` | at least this one: info, warning, error |

## `vcol describe`

Titles, tags, views and searches of an archive, of versions, of a file system.

```text
vcol describe FILE [list|get N|set KIND NAME JSON|drop N]
```

They lie in Config.vcol and go along with cp, mv and backup. Nothing in them runs. The kinds and their members: [Descriptions](../../formats/layouts/descriptions.md).

```text
vcol describe backup.vcol set entry 2026/plan.txt '{"title":"The plan","tags":["work"]}'
vcol describe sales.vcol set branch 2 '{"title":"Trials"}'    a branch, a version, a file of a file system: by its number
vcol describe backup.vcol --check
```

| Option | Meaning |
|---|---|
| `--of WORD` | archive, versions or files; left out: what the file is |
| `--check` | only what is about something that is not there any more; 1 when there is some |

## `vcol autosave`

When changes that wait are saved.

```text
vcol autosave [FILE] [on|off|reset|show]
```

Changes wait in memory where a file system is mounted, and in the app until they are saved. Without FILE: the default for all files that have no times of their own.
The times of a file go with it, into copies, backups and packages; the default is one of this account.

```text
vcol autosave shop.vcol                 how it is
vcol autosave shop.vcol --after 5s --every 2m
vcol autosave shop.vcol off             only when somebody saves, closes or ends it
vcol autosave shop.vcol reset           the default again
```

What a commit or fsync has confirmed is on the disk in any case. An open transaction is never committed by it.

| Option | Meaning |
|---|---|
| `--after TIME` | so long after the last change: 5s, 2m, 1h (a second at least), or off |
| `--every TIME` | so often also while the work goes on, or off |

## `vcol config`

What lies in the Config.vcol of a folder.

```text
vcol config [WHAT] [FOLDER|NAME] [FILE]
```

Config.vcol holds what belongs to the data beside it: programs, pages, histories, lookup files, signatures and notes. Vcol reads and writes it by itself.

```text
vcol config                             what is in it, and which data each file belongs to
vcol config check data                  the checks of each kind; 1 when something is wrong
vcol config out  sales.qvcol copy.qvcol a copy as a file of its own
vcol config take sales.qvcol            what lies beside the data goes in (--replace: also over a different one)
vcol config rename a.dvcol b.dvcol      from now on it belongs to b.vcol
vcol config drop old.dvcol              removes it: a history, or what belongs to data that are not there any more
vcol config tidy                        closes the holes (--gone: removes all that belongs to data that are not there any more)
```

| Option | Meaning |
|---|---|
| `--replace` | take: also in place of a different one that is in there |
| `--gone` | tidy: removes what belongs to data that are not in the folder any more |

## `vcol pages`

Its summaries, inputs, sheets and pages.

```text
vcol pages FILE
```

They lie in Config.vcol, as NAME.dvcol, and go along with cp, mv and backup.

```text
vcol pages shop.vcol --check
```

| Option | Meaning |
|---|---|
| `--check` | what is wrong with them: columns and tables that are gone, mistakes in formulas. 1 when something does not work |

## `vcol md`

Markdown with formulas, as a page.

_In development: in no release yet, and not tested._

```text
vcol md FILE
```

```text
vcol md README.md
vcol md notes.md --html notes.html
```

FILE may lie in an archive, a file system or a cell: 'backup.vcol::2026/notes.md', 'files.vcol::data[7]'.

| Option | Meaning |
|---|---|
| `--html FILE` | write one page of HTML there, without scripts; - is the terminal |
| `--plain` | only the text |
| `--width N` | so many columns (those of the terminal) |
| `--force` | replace the file when it exists |
| `--as ENCODING` | utf-8, utf-16le, windows-1252, shift-jis ..; without it: found out |

## `vcol lines`

Lines of a text of any size and encoding.

_In development: in no release yet, and not tested._

```text
vcol lines FILE
```

```text
vcol lines server.log --line 1000000 -n 50
vcol lines old.txt --as windows-1252
vcol lines server.log --find timeout -i
```

FILE may lie in an archive, a file system or a cell: 'backup.vcol::2026/notes.txt'.

| Option | Meaning |
|---|---|
| `--line N` | from this line on; the first one is 1 |
| `-n, --rows N` | at most N lines |
| `--find TEXT` | only lines with it; ends with 1 when there is none |
| `-i, --ignore-case` | --find: a is A |
| `--regex` | --find: a pattern, as in Vcol SQL |
| `--width N` | cut lines behind N signs (4000) |
| `--as ENCODING` | utf-8, utf-16le, windows-1252, shift-jis ..; without it: found out |

## `vcol hex`

The bytes of any file.

_In development: in no release yet, and not tested._

```text
vcol hex FILE
```

```text
vcol hex photo.jpg --at 0x100 --length 256
vcol hex game.bin --find "4D 5A ?? 00"
vcol hex game.bin --set 0x10=4D5A --backup
```

FILE may lie in an archive, a file system or a cell: 'backup.vcol::2026/photo.jpg'.

| Option | Meaning |
|---|---|
| `--at PLACE` | from this byte on: 4096 or 0x1000 |
| `--length N` | so many bytes (all; 512 on a terminal) |
| `--row N` | 8, 16 or 32 bytes in a line |
| `--as ENCODING` | the text beside them, and of --find: ascii, windows-1252, shift-jis .. |
| `--find BYTES` | where they are: "4D ?? 5?", or a text with --as |
| `-n, --rows N` | --find: at most N places |
| `--to NOTATION` | only the bytes: hex, c, base64, base32, ascii85, percent .. |
| `--sum` | CRC-32, Adler-32 and SHA-256 |
| `--entropy` | how evenly the bytes are used: packed or encrypted? |
| `--set PLACE=BYTES` | change bytes, again for more: 0x10=4D5A. Not in files of Vcol |
| `--backup` | --set: the old file stays as FILE.bak |

## `vcol docx`

A Word file, as a page.

_In development: in no release yet, and not tested._

```text
vcol docx FILE
```

```text
vcol docx letter.docx
vcol docx letter.docx --html letter.html
```

Macros are never run. FILE may lie in a .vcol: 'backup.vcol::2026/letter.docx'.

| Option | Meaning |
|---|---|
| `--html FILE` | write one page of HTML there, without scripts; - is the terminal |
| `--plain` | only the text |
| `--width N` | so many columns (those of the terminal) |
| `--force` | replace the file when it exists |

## `vcol pdf`

The text of a PDF file, or a page as a picture.

_In development: in no release yet, and not tested._

```text
vcol pdf FILE
```

```text
vcol pdf report.pdf --page 3
vcol pdf report.pdf --find budget -i
vcol pdf report.pdf --page 1 --svg page.svg
```

Scripts in it are never run. FILE may lie in a .vcol: 'backup.vcol::2026/report.pdf'.

| Option | Meaning |
|---|---|
| `--page N` | only this page |
| `--find TEXT` | on which pages it is |
| `-i, --ignore-case` | --find: a is A |
| `--outline` | the list of its chapters |
| `--fields` | the fields of a form |
| `--svg FILE` | with --page: draw the page into FILE |
| `--password` | ask for the password of the key |
| `--password-file FILE` | read the password from FILE, - is standard input |
| `--force` | replace the file when it exists |

## `vcol open`

A file in another program of this computer.

_In development: in no release yet, and not tested._

```text
vcol open FILE
```

```text
vcol open 'backup.vcol::2026/plan.psd'                    which programs there are
vcol open 'backup.vcol::2026/plan.psd' --app ID --edit      a copy is opened there; its number is printed
vcol open --take NUMBER                                    what was saved goes back into the .vcol
vcol open --close NUMBER
```

A program is only started when --app names it. Files that would run themselves are never opened.

| Option | Meaning |
|---|---|
| `--app ID` | this program, one of those that are listed without it |
| `--edit` | a file in a .vcol: its copy may be changed |
| `--name NAME` | how the copy is called, with its ending: a cell has no name |
| `--list` | the copies that are open |
| `--state ID` | one of them |
| `--take ID` | put the changed copy back into the .vcol |
| `--anyway` | --take: also when there is another file by now |
| `--close ID` | the copy goes |
| `--drop` | --close: also with changes that were not put back |

## `vcol tables`

The tables of a file and how many rows they have.

```text
vcol tables FILE
```

A plain .vcol file can hold several tables, a database file as well. -t NAME says which one a command means.

## `vcol tui`

All of this on the whole terminal, with keys and the mouse.

```text
vcol tui [FOLDER|FILE]
```

It needs the program vcol-tui beside vcol or in a folder of PATH. F1 or ? shows its keys.

| Option | Meaning |
|---|---|
| `--ask` | begin with 'ask first': changes are shown before they are done |
| `--look` | begin with 'look only': nothing can be changed |
| `--plain` | lines of text without frames, for screen readers and pipes |

## `vcol data`

A table of another program: CSV, Excel, JSON, Parquet.

```text
vcol data FILE
```

```text
vcol data sales.xlsx --sheet 2 --rows 20
vcol data sales.parquet --info
```

Nothing is converted or changed; vcol import makes a .vcol of it. FILE may lie in a .vcol: 'backup.vcol::2026/sales.csv'.

| Option | Meaning |
|---|---|
| `--sheet NAME` | of an Excel file: this sheet, by its name or its number |
| `--at N` | from this row on; the first one is 0 |
| `-n, --rows N` | at most N rows |
| `--separator SIGN` | what stands between the cells of a CSV file; without it: found out |
| `--no-names` | the first row of a CSV file is data and no names |
| `--info` | only its format, columns and sheets, as JSON |
| `--as ENCODING` | utf-8, utf-16le, windows-1252, shift-jis ..; without it: found out |

## `vcol media`

A picture, sound or film: what it is, and small changes.

```text
vcol media FILE
```

```text
vcol media photo.jpg --notes
vcol media photo.jpg --do '{"do":"turn","degrees":90}' --do '{"do":"resize","width":800}' --save small.png
vcol media song.flac --do '{"do":"keep","from":0,"to":30}' --save start.mp3
vcol media photo.jpg --do '{"do":"strip"}' --save clean.jpg
```

FILE stays as it is. FILE may lie in a .vcol: 'backup.vcol::2026/photo.jpg'.

| Option | Meaning |
|---|---|
| `--notes` | title, camera, place and what else is written about it |
| `--do STEP` | a change as JSON, again for more: crop, resize, turn, flip, grey, light, cut, keep, fade, gain, speed, mute, tags, strip .. |
| `--save NEW` | the changed file; its ending says the format |
| `--quality N` | 1 to 100 for JPEG; kbit in a second for MP3 |
| `--loss` | a film may lose its sound when the format has no place for it |
| `--force` | replace the file when it exists |

## `vcol pc`

The drives and folders of this computer, and copies between them and Vcol.

```text
vcol pc drives|ls|info|size|copy [PATH]...
```

Vcol asks the system and reads no drive by itself: every drive works that this computer can open.

```text
vcol pc drives                      drives and known folders, with file system, size and what is free
vcol pc ls Documents                what is in a folder; -a: hidden names too, -l: everything about each
vcol pc ls --sort size ~/data       the largest first (name, size, time)
vcol pc info report.pdf             everything the system knows about it
vcol pc size ~/data --deep          how much is in a folder, and in each folder directly below it
vcol pc copy ~/papers /mnt/stick     copies a folder; each file is read again and compared
vcol pc copy a.pdf b.pdf office.vcol --inside /papers      into an archive or a file system
vcol pc copy --from office.vcol /papers ~/back             and out of it
```

What is there already stays as it is: --there both (a number is added), replace, or newer says otherwise.
Links are copied as links and not followed. size does not go into another drive that begins inside of a folder.

| Option | Meaning |
|---|---|
| `-a, --all` | ls: hidden names too |
| `-l, --long` | ls: also rights, cloud, and where links lead |
| `--sort WHAT` | ls: name, size or time |
| `--deep` | size: each folder directly below it as well |
| `--there WHAT` | copy: what is there already: leave, both, replace or newer |
| `--inside PATH` | copy: the folder in the archive or file system |
| `--from FILE` | copy: out of this archive or file system |
| `--no-compare` | copy: do not read the copies again |
| `--no-cloud` | copy: leave out files that lie only in a cloud |

---

[Back to the overview](README.md)
