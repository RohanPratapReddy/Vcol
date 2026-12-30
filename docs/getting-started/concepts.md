# Concepts

The few ideas on which everything else rests.

> **Status:** draft for version 0.0.0.

## Files, tables and columns

A `.vcol` file holds **tables**. A table has **columns**, each with a name and one type, and all with the same number of rows. The values of a column stand together in the file, not the values of a row. So a question about two columns of a hundred reads two of them.

Besides numbers, dates, decimals and texts, a column can hold documents (JSON, YAML), arrays and tensors, images, sound and video, trees and graphs, and values with parts such as `place.x`. Each part can be read and searched alone. See [data types](../reference/data-types.md).

Any value can be missing. That is a **null**; it is not the same as 0 or an empty text.

Rows have **numbers**, from 0. A number says where a row stands now: after rows were deleted, others have it.

## Plain files and database files

| | Plain file | Database file |
|---|---|---|
| Made by | `vcol import`, `create`, `write` | `vcol init`, or opening with "create" |
| Holds | one table, or several | databases, each with many tables |
| Rules such as keys and checks | no | yes |
| Transactions over several tables | no | yes |
| SQL | reading | reading and changing |
| Good for | exchange, analysis, archives | data that programs change all the time |

Both end in `.vcol`; the first bytes say what a file is, and `vcol file NAME` shows it. `vcol init` also turns a plain file into a database file. Archives of folders and whole file systems are further kinds: see [file types](../formats/README.md).

## How data is compressed

Every column is looked at when it is written, and stored in the way that makes it smallest among those that are fast enough to read. You choose nothing, and you never have to unpack a file. The values come back exactly as they were given.

If size matters more than the time for writing, `optimize` (1 or 2) searches longer. A column can also be sorted by, which often makes a file smaller and searches faster.

## Readers and writers

- **Nobody waits for readers, and readers wait for nobody.** Whoever opens a file sees its last finished state, and keeps seeing that state while others change the file.
- **Writers take turns**, first come, first served. What takes long, such as compressing, is done before a writer has its turn.
- **A change is there as a whole or not at all**, also when the power fails in the middle.
- **Old values are gone.** What was deleted or replaced cannot be read any more when the call returns. Its bytes leave the file soon after, when nobody has used it for a while or the program ends. If you want to get back to it, ask for that before the change: with `versioned`, with `keep_days`, or with [branches](../reference/cli/versions.md).

## Safe files

A file from somebody else can be damaged, or made to do harm. Two things protect you:

1. A file can be written as a **safe file**. It has a simpler form, without compression, in which every byte can be checked.
2. Such a file is opened with **`open_safe`** (`--untrusted` in the program `vcol`). A reader written in Rust checks the whole file before any value is given out. Whatever is not in that form is refused.

Open files from others only in this way. The ordinary `open` is for your own files.

Who made a file is another question; a **signature** or a **seal** answers it. And nothing that is stored in a file is ever run because the file was opened: programs in a database need your approval on each computer.

## Files beside a file

Next to `sales.vcol` other files can appear, which belong to it by their name:

| Name | What it is |
|---|---|
| `sales.qvcol` | programs of a database: triggers, procedures, rights |
| `sales.versions/` | branches and versions |
| `sales.vcol.sig` | a signature |
| `sales.vcol.lock`, `sales.vcol.wal` and others | while programs work with it; a `.wal` holds data and is never deleted by hand |
| `Config.vcol` | one for the whole folder: descriptions, sheets, histories and more of all its files (in development) |

So give a file another name with `vcol mv`, which takes along its programs and rights, its pages, its history and its signatures. **The folder of branches does not go along**: a file that has versions beside it keeps its name.

[File types](../formats/README.md) describes all of them, and [what can be deleted](../formats/companions.md#what-can-be-deleted). To send data with everything that belongs to it, make a package: `vcol pkg` (in development).

---

[Back to the overview](README.md)
