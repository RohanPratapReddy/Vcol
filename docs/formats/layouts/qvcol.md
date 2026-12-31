# `.qvcol`

Bytes of a file with programs, rights and settings.

> **Status:** draft. The rules are those of the format specification. They have not been compared line by line with the code of a release.

Numbers are little-endian. "Refused" means that a reader does not use the file. MUST, MUST NOT and MAY are used as in RFC 2119.

What the file is for: [`.qvcol`: programs of a database](../qvcol.md).

## Diagram

```text
| header 512 | list, 64 bytes an object | contents: name, head, text | repair bytes |
```

## Rules

This file lies in the [`Config.vcol`](../config-vcol.md) of the folder, with the same bytes. One that stands beside the data is still read; its next change moves it in.

Beside `<name>.vcol` (or `<file>.qvcol` when the file does not end in `.vcol`), written as a whole: a new file, flushed, renamed, under a lock on `<name>.qvcol.lock`. The data file does not need it to be read. Only Vcol writes it: header, digests and repair bytes have to agree. Little-endian. It begins like every Vcol file ([Header](header.md#header)); files that begin with `QVCL`, an older form, are refused.

| at | bytes | |
|---|---|---|
| 0 | 34+16 | magic and version text, as in a `.vcol` |
| 50 | 1+1+1 | flags 0; state 33 (1 in the older form); permissions 0xFF. Anything else is refused |
| 53 | 1+2 | **1: a file of programs** (0 in a file of data, whose readers refuse this one); zero |
| 56 | 32 | kinds of the objects in it, bit `kind`: exactly those that are there |
| 88 | 8+8+8 | size of the file; number of objects; 0 |
| 112 | 32 | SHA-256 of bytes 0 .. 512, with 88 .. 95, 112 .. 143 and 208 .. 255 as zero: **the digest of this state**, it stands for every byte but the repair bytes |
| 144 | 32 | SHA-256 of the list |
| 176 | 32 | digest of the contents: SHA-256(02, digest of object 0, digest of object 1, ..) |
| 208 | 3 x (8+8) | repair bytes of header, list and contents, as [Header](header.md#header) |
| 256 | 256 | own uid, uid of the data file (the programs of another file are refused), revision, time, start and size of list and contents: [files beside the data](header.md#header). The parts touch |
| 512 | 64 x n | the list |
| .. | .. | the contents, each object padded with zeros to a multiple of 8, in the order of the list, touching; all up to here at most 64 MiB |
| .. | .. | repair bytes `FEC5` ([Repair bytes](partitions.md#repair-bytes)), 20 percent |

*The older form*, for a database without a uid: state 1, the digest covers 0 .. 320, and at 256 stand the id of the database (16, not zero), revision, time (8+8), start (320) and size of the list, start and size of the contents (4 x 8); the list begins at 320. It is still read. It fits a database with that id, also when the file has got a uid since.

An entry of the list: kind u8, language u8 (0 or 1: Vcol), flags u16 (1: switched off, only a trigger), number of the database u32 and of the table u32 (0xFFFFFFFF: none), lengths u32 of name (1..1000), head and text, place u64, SHA-256(00, contents). Contents: name, head (a JSON object), text (UTF-8, no zero byte). Kinds: 1 trigger, 2 function, 3 procedure, 4 script, 5 user, 6 role, 7 grant, 8 setting, 9 the map of a cluster, 10 a search index (reserved), 11 a sheet, 12 a text of commands. The text of a program is the command that makes it.

**Checks.** The checker in Rust goes through all bytes before other code reads any, every time the file is read, and before a new state is written. Refused are: everything that the tables above do not allow; an unknown kind (what is left out unseen could be a right); a table without a database, a trigger without a table; two objects with the same kind, database and name (letters of ASCII without case, but for sheets and texts), because which of them runs would depend on who looks; a JSON with repeated names. A library without that reader refuses every `.qvcol`.

**Repair.** Damage that the repair bytes undo is undone on a copy, which counts only when all checks pass; it then takes the place of the damaged file, unless somebody is writing or the file is only read. The approval is asked for afterwards, with the digest, so a repair lets nothing in.

**Flag 4 in the block of a table** ([The `vcol.db` block](database.md#the-vcoldb-block)): it has triggers. Who does not know them must not write the table, neither at its address; whoever knows them writes only when `.qvcol` is there and approved.

**Approval.** A line `<uid of the data file> <hash>` (128 and 64 hex digits, one space, a line feed; for the older form the id of the database, 32 hex digits) in `approved` in the settings folder of the account, mode 0600; a file there that belongs to somebody else, or that others may write, is refused. A change through Vcol of an approved state approves the new state, first the line, then the file. A copy of the data with a uid of its own (`vcol cp`, or a copy by hand at its first change) gets the same programs with that uid; they are approved when those of the first file were. Without the line nothing of `.qvcol` runs, and what depends on it (flag 4) is refused with `VU_E_PERM`.

**When triggers run.** `BEFORE` within the change, row by row, in the order in which they were made: they see defaults filled in, may set columns of `NEW` or refuse; computed columns follow. `AFTER` when the command is through, in the same transaction. `AFTER COMMIT` in a transaction of its own; its failure is told and changes nothing. A row that an upsert finds counts as an update. Cascades of foreign keys run no triggers. Triggers of the table of keys are `AFTER COMMIT` only.

**Rights.** Users, roles, grants and the setting `rights` are objects without database and table. Their text is lines, each ended by a line feed; a line that is not understood gives nothing:

- setting `rights`: the text is `off`, `accounts`, `network` or `passwords`, without a line feed. Another text: nobody but the owner has rights. No such object: `off`.
- user, role (one space of names, capital letters do not count, no control characters, at most 200 bytes, not `public`): `account <number, on Windows the name>`, `key <fingerprint>` (several), `password <KiB> <passes> <lanes> <salt, 32 hex> <hash, 64 hex>` (Argon2id 1.3; 19456 2 1 when made; refused above 1048576, 64, 16), `role <name>` (several, also of roles).
- grant: named like who has it, or `public`: `<database> <table> <rights>`, numbers in decimal, `-` for all; `<database> f <rights> <name>` for a function, `p` for a procedure. Rights are the sum of 1 select, 2 insert, 4 update, 8 delete, 16 create, 32 alter, 64 drop, 128 execute, 256 grant. Numbers of tables are never used again, so a right does not pass to a new table of the same name.

Somebody has what `public`, the name itself and all its roles have. Who it is: `accounts`: the key that came over the network, else the account; `network`: the key, and whoever works on the computer has all rights; `passwords`: who has logged in. The account that owns the data file (and the administrator) has all rights unless it came over the network or has logged in as somebody. Rights hold without approval: they only take away. They are asked where a `Vdb` reads, changes or creates; what a trigger, function, procedure or the library itself then does is not asked again. A reader that goes around that (the address of a table, another program) is stopped by nothing but the system or a seal. Without `.qvcol` there are no rights: whoever serves files must keep both together.

**Sheets.** Saved views of blocks: kind 11, with database and table; the head is `{}`, the text one JSON object that Vcol keeps and does not look inside. Names are compared byte for byte within the database. Nothing runs from a sheet, so it is read without approval; changing one is a change of the file like any other. Reading needs `select` on the table, changing `grant` on it.

**Texts of commands.** Kind 12, without database and table: SQL, document, key and cluster commands in one text, written and run in the file itself. The text stays as it was written; the head says what of it is done:

`{"done": [[from, to], ..], "mark": 32 hex digits, "from": .., "to": ..}`, all of it optional. `done`: places in the text, in bytes, in order, inside the text, not empty; those that touch are written as one. A command is done when it lies in one of them as a whole. Places that do not fit are `VU_E_CORRUPT`: nothing runs. `mark`, `from`, `to`: only during a commit, what this commit carries out.

A run goes through the commands in order and passes by those that are done:

- Rows, documents, keys, tables: the mark is written into the object, then the commit takes it into the head of the data file as `"ran"` (in the same write as the rows; with a WAL such a commit goes into the file), then the place joins `done`. A reader that finds a mark compares it with `"ran"`: the same: the place is done; another one: it is not. The data file knows one mark only, so before a run **the marks of all texts of the file** are settled that way.
- `CREATE TRIGGER, FUNCTION, PROCEDURE, SCRIPT, USER, ROLE`, `GRANT`, sheets and so on: the new objects and their being done are one change of the file.
- Commands that only look, `USE` and `SET` are never done: they run every time. `BEGIN .. COMMIT` is done, or not, as a whole, with everything in it. At a mistake the run ends; the command and all behind it wait.
- Commands about other files, and those that change a cluster, can be carried out a second time when the power goes between them and the change of the head. All others cannot.
- Carrying out a done command once more changes nothing in `done`.

When a text is written anew, a done command stays done if it is still there letter by letter (without the comments before it): first at its old place, seen from the beginning or from the end of the text, then anywhere, one for one. A changed command is a new one. A text in which a command has no end keeps only what stands at its old place, and is refused when more than one done command would become a new one.

Runs of one file go one after the other (`<name>.qvcol.run.lock`). A `.qvcol` that comes without its `.vcol` gets a new one with the same id, unless it has rights or objects of tables.

**The map of a cluster.** One object of kind 9 named `cluster`, without database and table. The text is lines, each ended by a line feed, in this order; the same map always has the same text:

- `cluster <id>`: 32 hex digits, drawn when it is made; `mode files` or `mode net`; `epoch <n>`: from 1, one more with every change.
- `hide all`: only when no address may be readable; without it only IP addresses are encrypted.
- `at <id> <name> plain <address>` or `at <id> <name> sealed <box>`: a node, at most 1000; the id is that of its data file. Behind it its live copies, `copy <id> <name> plain|sealed ..`, at most 100. A name: 1 to 63 letters (ASCII), digits, `-`, `.`, `_`, the first a letter or digit, not a number of a computer and not 32 hex digits; no two are the same, without regard to case. An address is UTF-8 up to the end of the line: a path, or `HOST:PORT/PATH#FINGERPRINT`.
- `key <name> <public key> [<lock>]`: behind the `at` or `copy` line it belongs to; only with `mode net`. The ML-KEM public key of whoever is there (768 or 1024, 1184 or 1568 bytes) and the key of the addresses, given to it. All of these are base64.
- Older maps have `node <id> <address>` and `replica <id> <address>`, without names and readable. They are still read; the names are then `node-a`, `node-b` .., `<name>-copy`, `<name>-copy2` .. in the order of the lines. The next change writes the new lines.
- `slots <id> <a>-<b> ..` and `moving <a>-<b> <from> <to>`: ranges of 0..16383. A slot has at most one owner; only its owner can be `from`.

The slot of a key: CRC-16 (polynomial 0x1021, start 0, not reflected) of the key, or of what stands between the first `{` and the next `}` when that is not empty, modulo 16384. Of two maps with one id the higher epoch counts. The first node in the map takes a new one only when its epoch is the next one; the others take every higher one. A key in a slot that is `moving` may be read at its owner and written nowhere; the owner changes when the new node has all of its keys. A node keeps no other keys: what is left after a move that was cut off is removed by `CLUSTER SYNC`. Without approval the map is obeyed for what is not here, but no other file or computer is called because of it.

**Encrypted addresses.** One random key K of 32 bytes for a map. An address is encrypted when its host is, or may be, the number of a computer: it has another sign than ASCII letters, digits, `-`, `.`, `_`, or is empty, or its last part (after the last `.`, dots at the end not counted) is all digits or begins with `0x`; with `hide all` always. Box: 12 random bytes, the address with zeros up to the next multiple of 64 (at least one) under ChaCha20-Poly1305 with K, 16 bytes tag; bound data `cluster <id of the cluster> node <id> name <name>`. Lock: the ML-KEM ciphertext c (1088 or 1568 bytes), then K under ChaCha20-Poly1305 with nonce 0 and its tag (48 bytes); bound data the id of the cluster; its key is HKDF-SHA-256 with salt SHA-256(c), the shared secret, and as info `vcol-given-secret-v1`, two zero bytes, SHA-256(public key). Without encrypted addresses there is no lock. When a node or copy leaves, a copy takes over, or somebody has another key: a new K, all boxes and locks new. This hides addresses; it does not prove who wrote the map (that is the approval on each computer).

**A copy of the approved state.** `approved-<id of the data file>.qvcol` in the settings folder, mode 0600: the bytes of the state that was approved last on this computer, written with every approval and with every change made here. It only serves to show what is new, changed or gone; it approves nothing, and may be deleted.

**A name that changes.** Another name for a function or procedure (`ALTER FUNCTION a RENAME TO b`) changes the lines of the grants about it in the same state; with `DROP` they go.

---

[Back to the overview](README.md)
