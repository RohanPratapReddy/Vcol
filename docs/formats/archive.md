# Archives

A folder packed in a `.vcol` file.

> **Status:** draft.

| | |
|---|---|
| first bytes | as a `.vcol`, byte 50 with bits 3 and 5 (`0x28`) |
| commands | `vcol archive` |
| safe to delete | when the folder is elsewhere |


## Purpose

A whole folder in one file, as small as possible, that can be read, searched and changed while it stays packed. Every file comes back byte for byte: packing proves this before it writes.

## Order in the file

An archive is a [database file](layouts/database.md) with one database named `archive`. Its tables:

| table | one row for each | columns |
|---|---|---|
| `archive` | the archive | `version`, `change`, and the next free numbers `folder`, `content`, `group`, `recipe`, `dict` |
| `folders` | folder | `id`, `parent`, `name`, `mode`, `mtime` |
| `files` | file or link | `folder`, `name`, `kind`, `content`, `target`, `mode`, `mtime`, `uid`, `gid`, `xattr` |
| `contents` | different content | `id`, `size`, `check`, `shape`, `sha256` |
| `parts` | piece of a content | `content`, `pos`, `kind`, `a`, `b`, `off`, `len` |
| `groups` | group of packed bytes | `id`, `raw`, `packed`, `dict`, `program`, `crc`, `entries` |
| `data` | group, as a partition `data#ID` | `group`, `bytes` |
| `recipes` | recipe of a step | `id`, `kind`, `data` |
| `dicts` | dictionary | `id`, `kind`, `raw`, `data` |

Names are bytes, because some systems allow names that are not valid UTF-8. Times are nanoseconds since 1970.

## Entries

Two files with the same bytes have one content. A content is a list of parts, back to back:

| kind | the part is |
|---|---|
| 0 | a stretch of group `a`: `off`, `len` |
| 1 | a stretch of content `a` |
| 2 | `len` zeros |
| 3 | content `a`, deflated again with the settings in recipe `b` |
| 4 | withdrawn: refused when it is read |
| 5 | content `a`, changed by the patch in content `b` |
| 6 | contents `a`, `a + 1`, .. written out as text by recipe `b` |
| 7 | content `a`, deflated again with the choices in content `b` |
| 8 | content `a`, a Lepton file: the JPEG file it was made of |

A content names only contents with a smaller number, so there are no circles. A group never changes after it was written. How its bytes are unpacked is said by a [program](layouts/programs.md).

## Dictionaries

The table and the numbers exist, but no archive has dictionaries, patches (kind 5) or entry points (`entries`) yet.

## Limits

| | unless the caller says otherwise |
|---|---|
| all files together, and one file | 1 TiB each |
| files and folders | 100 million |
| folders within each other | 1,024 (fixed) |
| memory | a quarter of the RAM, at least 1 GiB |

Devices, sockets and pipes are left out and reported. Archives are never [safe files](safe-files.md): one from a stranger is opened with `--untrusted`, in a separate process.

---

[Back to the overview](README.md)
