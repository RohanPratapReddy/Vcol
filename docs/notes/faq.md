# Questions and answers

Short answers to common questions.

> **Status:** draft for version 0.0.0.

## General

**What does the name mean?** Volumetric columnar storage format.

**Can I use it now?** You can try it. It has had no release, and formats can still change. Keep your originals.

**Is there a server?** Not for a database: programs open the file. `vcol app` and `vcol net` are services for a page and for other computers.

## Files

**Can Excel, pandas or DuckDB open a `.vcol` file?** Not directly. Python hands tables to pandas and Arrow, and `vcol export` writes `.xlsx` and CSV.

**Why did my file not become smaller after deleting?** Deleted values are hidden at once and leave the file in one go a little later. `vcol fold` and, for databases, `vcol vacuum` do it now.

**What is `Config.vcol`?** It holds what belongs to the data of the folder. Copy it along. See [Configuration and packages](../guides/config-and-packages.md).

**May I delete `.lock` and `.wal` files?** Locks yes, when nothing has the file open; there is no need to. `.wal` never: it holds data.

**Can I put a file on a network drive or into a synchronised folder?** Reading works. Do not write there: locks are not reliable, and a synchronisation can copy half a change.

## Databases

**How many programs can write?** Any number, one after the other. Readers do not wait.

**Which SQL is it?** One of its own, near the standard: [differences](../reference/sql/overview.md#differences-from-other-databases).

**Can I connect with a driver for PostgreSQL, MySQL, MongoDB or Redis?** No. Their dumps can be imported and written.

**Where are the indexes?** There are none to build: [why](../reference/sql/definitions.md#indexes).

## Safety

**Can a file do something to my computer?** Programs in it run only after you have approved them. A file that was built as an attack is another matter: open files from strangers only as [safe files](../guides/security.md#files-from-others).

**I lost the password of an encrypted file.** Then its content is lost. There is no second way in.

**Does Vcol send anything home?** No: [Privacy](../legal/privacy.md).

## Licence

**What may I do with it?** Use, change and pass on, also in products that you sell: [Licensing](../legal/licensing.md).

**Do my files fall under the licence of Vcol?** No. They are yours.

**Why can it not play most films?** Their formats are not free to use everywhere: [Patents](../legal/patents.md).

---

[Back to the overview](README.md)
