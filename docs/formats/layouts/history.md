# History

Bytes of the history of a file.

> **Status:** draft. The rules are those of the format specification. They have not been compared line by line with the code of a release.

Numbers are little-endian. "Refused" means that a reader does not use the file. MUST, MUST NOT and MAY are used as in RFC 2119.

What the file is for: [`.vcol.hist`: history of a file](../history.md).

## Diagram

```text
| first 512 bytes: counters, times, uids | a database file with the tables files, changes, seen |
```

## Rules

This file lies in the [`Config.vcol`](../config-vcol.md) of the folder, with the same bytes. One that stands beside the data is still read; its next change moves it in.

What was done to `<name>.vcol`, whatever that is: a dataset, a database file, an archive. Nothing of it is inside the `.vcol`. A file has no history until it is switched on (`vcol history FILE on`). It is a database file ([Structure](database.md#structure)) with a first 256 bytes of its own. Everybody may read it, with SQL as well; only the library writes it. Log, lock and readers' file are those of a database file (`<name>.vcol.hist.wal` and so on).

Bytes 0 to 53 are those of [Header](header.md#header), with byte 50 = 32 (database), 51 = 35 (new, grows, with an identity; 3 in the older form), 53 = 2 (a history). Then, instead of types, rows and columns:

| offset | bytes | content |
|---|---|---|
| 54 | 1 | width of an index: 1, 2, 4 or 8. It follows from the most entries: up to 256, 65536, 2^32, more or 0 |
| 55 | 1 | what the file is: 0 dataset, 1 database, 2 version, 3 file system, 4 archive, 5 partition |
| 56 | 8 | most entries, 0: 2^64 |
| 64 | 16 | 0. In the older form the id of the database, zeros when it has none |
| 80 | 8 | its generation after the newest entry |
| 88 | 8 | 0: a file that grows gives no size |
| 96, 104 | 8, 8 | entries held; entries ever written |
| 112 | 32 | digest, as in [Header](header.md#header) |
| 144, 152 | 8, 8 | time of the first entry and of the newest, ms since 1970 |
| 160, 168 | 8, 8 | time of the last backup, generation of the file then |
| 176 | 8 | generation of the history to which these numbers belong. With another one they are old: the tables count |
| 184 | 2 | all operations that occur, as bits |
| 186 | 1 | 1: switched off, nothing new is written |
| 187 | 21 | 0 |
| 208 | 48 | 0: a file that grows gives no places |
| 256 | 256 | own uid, uid of the data file: [files beside the data](header.md#header). Not in the older form, for data without a uid, whose blocks begin at 256 |

Tables, in the database `main`. `idx` is an unsigned number of the width at 54:

- `files`, one row for each entry: `idx`, `at` (UTC), `before`, `after` (size of the file), `gen`, `txn`, `salt`, `wal` (state of the file after it), `op`, `who`, `host`, `how`, `version`.
- `changes`, one row for each piece that it touched: `idx`, `op`, `db`, `tab`, `part`, `form`, `rows`, `cols`, `version`, `place`, `bits`, `n`. `rows`: numbers from 0 and ranges (`3,50-60`); `form` 0: one row and its columns, 1: one column and its rows, 2: a range of rows and columns, 3: too many to list, or the table as a whole. `place` and `bits`: where the piece lies in the `.vcol` right after the entry, in bits; NULL while it is only in its log. After a rewrite the places of older entries are those of a file that is gone.
- `seen`: the tables known after the newest entry.

`op`, bits: 1 write, 2 append, 4 update, 8 delete, 16 move, 32 create, 64 drop, 128 rename, 256 columns, 512 rules, 1024 rewrite, 2048 version, 4096 import, 8192 backup, 16384 unknown.

An entry has the number `ever` modulo the most entries. Before one is written that has no room, the oldest go, about an eighth of all. An entry is made when the lock of the file is given back: the state of the file is compared with the newest entry. So a change that a killed program left is in the next entry, together with that one. Between switching off and on again nobody watched: that entry has the bit 16384 and no `who`. `host` is `network` for clients of a server; the database app of this computer (`vcol app`) gives the name of the computer. `how` is one of `SQL WORD`, `documents`, `keys`, `clean-up`, `switched on`, `import`, `backup`, `app`, `library`; an import by the app has the bit 4096 too. The list (`vcol_history`, `do: list`) gives `count` for each piece, and leaves out the entries of clean-ups with `without_cleanup: true`. `RESTORE TABLE t TO VERSION n [SCOPE s] [KEEP VERSION ['label']]`: with the last part, what the table is now stays as a version too. A history that cannot be written is a line in the log of the library, never an error of the change.

### Another name for a file

`vcol mv OLD.vcol NEW.vcol`. Nothing in the bytes of the file changes. Order: writer lock, log emptied (`salt` 0) and switched off as for a backup, nobody reads; the `.qvcol` is copied to the new name; `.hist`, `.hist.wal` and `.sig` get the new name as a second one (hard links); the data get the new name, never over an existing file; the old names go, the history last. So the history lies beside the data at every moment. A stopped move leaves the old file whole and at most a second, equal `.qvcol`, which the next move takes over. Refused: files of a set, versions, replicas, a history alone, another disk.

---

[Back to the overview](README.md)
