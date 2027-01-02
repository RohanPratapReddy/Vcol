# `Config.vcol` and packages

Bytes of both.

> **Status:** draft, in development. This format is in no release yet. The rules are those of its specification.

Numbers are little-endian. "Refused" means that a reader does not use the file. MUST, MUST NOT and MAY are used as in RFC 2119.

What the files are for: [`Config.vcol`](../config-vcol.md) and [packages](../pkg-vcol.md).

## Diagram

```text
Config.vcol   | header 384 | zeros | root A at 4096 | root B at 8192 | files and lists from 12288 .. |
package       | header 320 | list | Config.vcol | file | file | .. | repair bytes |
part          | header 320 | a piece of the package | repair bytes |
```

## Bytes of `Config.vcol`

Little-endian. It grows, and is changed in place, because the history gets an entry with every commit.

    header 384 | zeros | root A at 4096 | root B at 8192 | from 12288: files and lists, each at a multiple of 4096

### Header

As [Header](header.md#header): 50 = 0, 51 = 35 (new, grows, identity), 52 = 0xFF, **53 = 4**, 54 .. 111 zero, 112 digest, 144 .. 255 zero, 256 uid (64 bytes), 320 .. 4095 zero. Digest: SHA-256 of bytes 0 .. 383 with 88 .. 95, 112 .. 143 and 208 .. 255 as zero. **A reader MUST compare the fields that the digest leaves out one by one.**

The header is written once and never changed.

### Root, 160 bytes

| at | bytes | |
|---|---|---|
| 0 | 4+4 | `VBR2`; 0 |
| 8 | 8 | generation `G`, from 1. It stands at `4096 x (1 + G mod 2)`: anything else is not right |
| 16 | 8+8 | place and size of the list |
| 32 | 8 | files in it, 0 .. 100,000 |
| 40 | 8 | next free number |
| 48 | 8 | end: nothing that counts lies behind it |
| 56 | 8 | 0 |
| 64 | 32 | SHA-256 of the list |
| 96 | 32 | the lower half of the uid in the header |
| 128 | 32 | SHA-256 of bytes 0 .. 127 |

The state is that of the root with the highest generation whose digest and list are right. None: refused.

### List: entries of 160 bytes, then the names

| at | bytes | |
|---|---|---|
| 0 | 1+1 | kind; form, 2 |
| 2 | 2 | 1: the file checks itself, its digest here is zeros (`.lku`, `.hist`); else 0 |
| 4 | 4 | number, rises through the list, never given again |
| 8 | 4+4 | place of the name, from the start of the list; its bytes, 1 .. 1000 |
| 16 | 8+8 | place in the file; length |
| 32 | 8 | room, at least the length |
| 40 | 8 | time of the last change, ms since 1970 |
| 48 | 8 | generation that changed it |
| 56 | 8 | 0 |
| 64 | 32 | SHA-256 of the contents, or zeros |
| 96 | 64 | uid of the data file that it belongs to ([Header](header.md#header)), or zeros |

Names are UTF-8, back to back in the order of the entries, the whole old name: `sales.dvcol`. No `/`, `\`, `:`, zero byte, `.` or `..`. No two are equal, also when capitals do not count. Two rooms, or a room and the list, never overlap.

| kind | | kind | |
|---|---|---|---|
| 1 | `.ptn.lku` | 6 | `.vcol.sig` |
| 2 | `.ver.lku` | 7 | `.vcol.db` |
| 3 | `.qvcol` | 32 .. 36 | only in packages, [Kinds in a package](#kinds-in-a-package) |
| 4 | `.dvcol` | 255 | any other |
| 5 | `.vcol.hist` | 8 | `.avcol` |
| 9 | `.vvcol` | 10 | `.fvcol` |
| 11 | `.vcol.log` | | |

The kind has to fit the ending. No two entries of one kind have the same uid.

**To which data file a file belongs.** For `.qvcol`, `.dvcol`, `.avcol`, `.vvcol`, `.fvcol`, `.vcol.hist`, `.vcol.log` and `.vcol.db` the uid counts, and the name is the last one that was known. In this order: the entry with the uid of the data file; else the entry with its name, unless that one has the uid of another file in the folder. The next change writes the new name. `.ptn.lku`, `.ver.lku` and `.vcol.sig` are found by their names, and their uid is zeros. So it is for every file whose data have no uid.

**Two data files with one uid** (somebody copied one by hand): both read the same entries. Before what belongs to the copy is changed for the first time, the copy gets a new uid and entries of its own with the same contents. The copy is the one whose name does not stand in the list. When neither name does: `VU_E_CONFLICT`, and nothing is written.

**Copies that Vcol makes.** `vcol cp`, and a backup into the same folder, give the copy a uid of its own from the start, with copies of the programs, pages and notes; its history begins anew. A backup into another folder keeps the uid: it takes the place of the file one day. A sealed, signed or damaged file keeps its uid, so in the same folder both have the same entries.

**Replicas** are the same as their primary byte for byte, the uid too. So what belongs to a replica (`<file>.repl` says that it is one) is found by its name, and its entry has zeros as uid.

**The older form.** Header 320 with 51 = 3 and at 256 an id of 16 bytes, then zeros; root `VBR1` with that id at 96 and zeros at 112; entries of 96 bytes with form 1, without the last line of the table. It is read as before, by the names alone. The next change writes the whole file anew in the new form, when nobody has it open; until then it stays in the older one. The list of a package has the older entries.

## Reading and writing

**Reading.** Root, list, then only the file that is asked for. It lies in one piece at a multiple of 4096, so it can be mapped and used in place; `.ptn.lku` needs that.

**One commit:**

1. Lock `Config.vcol.lock`. It is held only for this commit, never while data are written.
2. New contents go into free room, or, when something is only added, behind the end within the room of that file.
3. The new list goes into free room. Flush.
4. The new root goes over the older one of the two. Flush.

After a power cut there is the old or the new state, never a mixture. A commit can change several files at once.

- **Free room** is what neither root needs, nor a state that somebody still reads (`Config.vcol.readers`). So readers and writers never wait for each other.
- **A file that grows** (history, lookup files) gets twice its size as room when it has to move.
- **Changes in place** are allowed only where the format itself allows them (the numbers in the header of a history).
- **Holes** are closed as with a database file: when nobody reads it and more than half and at least 1 MiB is free, a new file takes its place.
- **Logs** of files inside (`sales.vcol.hist.wal`) stay beside while they are needed, and are emptied into `Config.vcol` at 4 MiB, 1000 transactions or the clean close.
- The rules of each format stay: the revision of a `.dvcol` or `.qvcol` is compared, and the approval of a `.qvcol` counts for its digest, which is the same inside.

**Cost:** a commit with history writes one entry, one list and one root, and flushes twice. All data files of a folder share the lock of step 1.

**Older folders.** A file beside the data is still read when `Config.vcol` has none of that name. The next change moves it in: first the commit, then the old file is removed. When both are there and differ: `VU_E_CONFLICT`, "sales.dvcol stands beside Config.vcol and inside it, and they differ: `vcol config take --replace` takes the one beside; or delete that one". Nobody guesses which one counts.

**Moving and copying.** `vcol mv` and `vcol cp` take along what belongs to the file: first into the new `Config.vcol` (or under the new name), then the data, then out of the old one. A stopped move leaves both. **Who renames `sales.vcol` by hand in its folder loses nothing;** who moves it by hand into another folder leaves its description behind. The remedy is `vcol mv` or the package. Vcol says it when `Config.vcol` holds something for a file that is not there; nothing is removed by itself.

**Commands:** `vcol config` lists; `out NAME [FILE]` and `take FILE` bring one out or in; `rename NAME NEW`: from then on it belongs to the data that the new name stands for; `drop NAME`: only a history, what belongs to data that are not there any more, and what is there twice, everything else is refused with `VU_E_PERM`; `check`; `tidy`, and `tidy --gone`: removes what belongs to data that are not there any more. `vcol history FILE discard` removes a history, and its bytes from the free room.

### Bytes of a package

    header 320 | list | files, each at a multiple of 4096, Config.vcol first | repair bytes

Header as [Header](header.md#header): 51 = 1 (complete), **53 = 5**; 88 size; 96 number of files; 112, 144 digests of header and list; 176 SHA-256 of `02` and the digests of all files; 208 places of the repair bytes; 256 random id; 272 place of the list (320) and its size; the rest zero. List as [in `Config.vcol`](#list-entries-of-160-bytes-then-the-names), with these differences: entries have 96 bytes, the first 96 of those there, and end before the uid; names may have folders (`sales.versions/2.vcol`), every file has its digest, room = length, no two names are equal even when capitals do not count. Bytes that belong to nothing are zero.

Repair bytes: 5 percent, `--repair PCT` for another number, 0 for none.

### Kinds in a package

| | |
|---|---|
| 32 | `Config.vcol`. This name has always this kind, and this kind always this name |
| 33 | data |
| 34 | version that holds only differences. The ones it needs have to be in the package |
| 35 | log, below `logs/` |
| 36 | `state.json`, once |

Files of kind 1 .. 11 stand only inside a `Config.vcol`.

### Logs and state

**`state.json`** is always there: in which state the data were when they were packed. `{"packed": ms, "by": "v0000.0000.00000", "files": [{"name", "bytes", "digest", "tables", "rows"}], "logs": [{"name", "events", "whole"}]}`. A version or a part of a set also has `id` and `version` or `number`. No computer, account or path. It is only information: what the files say counts.

**Logs**, only when asked for with `--logs`, or `--logs FILE` for one with another place:

| | in the package | |
|---|---|---|
| history of the file (`.hist`) | **always**, in `Config.vcol`; `--no-history` leaves it out | who did what, when, on which computer |
| audit trail | `logs/audit.jsonl` | copied up to its last whole event, so its chain can still be checked. `whole`: checked while packing |
| log of the program, metrics | `logs/<name>` | as they stand, also packed ones |
| crash reports | `logs/crash/<name>` | only with `--logs all` |

- They go in **byte for byte**. Taking out single lines would break the chain of the audit trail. So a log that is kept for a whole program also tells about its **other** files: names, users, times. The command says so, with the number of events that are about other files.
- When it is unpacked they go to `NAME.logs/`. They never become the log of the receiver, are never added to one, and Vcol reads them only when somebody asks.
- No log holds values of cells.

## Parts of a package

For a package that is too large to be sent: `sales-1-of-3.pkg.vcol`, `sales-2-of-3.pkg.vcol`, `sales-3-of-3.pkg.vcol` . Counted from 1, without zeros in front, at most 10,000. 

First the whole package is thought of, with versions and partitions in it, without its own repair bytes. This row of bytes is cut into equal pieces; the last one may be shorter. It never has to stand on the disk as a whole.

Each part: a header of 320 bytes, its piece, its own repair bytes. **53 = 6**, and:

| at | bytes | |
|---|---|---|
| 144 | 32 | digest of the header of the whole package: the same in all parts |
| 176 | 32 | SHA-256 of the piece |
| 256 | 16 | id of the package |
| 272 | 4+4 | number of the part from 1; how many |
| 280 | 8+8 | where the piece begins in the package; its bytes |
| 296 | 8 | bytes of the whole package |
| 304 | 16 | 0 |

- **Found by their header, not by name,** in the folder of the one that was opened. So `sales-2-of-3.pkg (1).vcol` works, and parts of two packages with one name are not mixed.
- A missing part is named: "parts 3 and 7 of 9 are missing". Each one can be checked alone, so only a damaged one has to be sent again.
- Part 1 begins with list and `Config.vcol`: it alone can tell what is in the package.
- Reading in place works over all parts, without joining them.
- `vcol pkg sales.vcol --part 2G`. Without `--part` it stays one file.

**Not to be confused with `.ptn.lku`:** those partitions are how a table lives and is changed. Parts are only for the way, and cannot be changed.

**Commands:** `vcol pkg WHAT.. [-o NAME] [--part SIZE] [--logs] [--no-history] [--repair PCT]`, `vcol pkg list|check|unpack|join FILE`.

---

[Back to the overview](README.md)
