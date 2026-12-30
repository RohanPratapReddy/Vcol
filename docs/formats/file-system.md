# File systems

Folders, rights and versions in a `.vcol` file.

> **Status:** draft.

| | |
|---|---|
| first bytes | as a `.vcol`, byte 50 = `0x20`: it is a database file |
| commands | `vcol fs` |
| beside it | `NAME.data/`, when it was told to use data files |
| safe to delete | no |


## Purpose

Folders and files inside one file, with rights for users, groups and roles, and with versions of single files. Unlike an [archive](archive.md) it is made for changing: one changed byte does not write the whole file again.

## Order in the file

A file system is a [database file](layouts/database.md) with these tables:

| table | holds |
|---|---|
| `state` | one row: version of the layout (1), next free numbers, settings, rights of the top folder |
| `tree` | folders and files. One row is a branch: a [tree](layouts/trees-and-graphs.md#trees) of at most 1,024 nodes below one folder |
| `contents` | for each version of a file the list of its pieces |
| `blobs`, `data` | the packed bytes, one partition `data#ID` for each blob |
| `extensions` | endings of names, for searching |
| `shared` | files with several names |
| `attributes`, `versions` | extended attributes; older versions of a file |
| `principals`, `members` | users, groups and roles, and who belongs to what |
| `policies`, `rules` | further rights |
| `tenants` | customers that do not see each other, with limits |

## Entries

A node of a branch is a `folder`, `file`, `link` or `branch` and has `name`, `ext`, `file_idx`, `size`, `mtime`, `perm_mode`, `perm`, `owner`, `owner_group`, `policy`, `marks` and `target`. A folder with more entries than one branch holds has an index of branches. No path is stored anywhere, only the numbers of the folders above, so another name for a folder changes one node.

## Content

A file is a list of pieces: a stretch of a blob, or zeros. A write adds new bytes and replaces the pieces it hits. A blob holds up to 16 MiB before packing and never changes. Equal files share their pieces, but never between two tenants. A file of up to 256 bytes stands in the tree itself.

With `vcol fs FILE data-files 4G` further blobs go into files of that size in `NAME.data/`.

## Rights

Every entry has an owner, a group, and rights in one of three forms: the letters of Linux (`640`), or three masks (owner, group, others) of 8 or 16 bits.

| bit | 16 bits | 8 bits | bit | 16 bits only |
|---|---|---|---|---|
| 0 | read | read | 8 | read-meta |
| 1 | write | write | 9 | write-meta |
| 2 | append | append | 10 | lock |
| 3 | delete | delete | 11 | rename |
| 4 | execute | execute | 12 | discover |
| 5 | export | export | 13 | delegate |
| 6 | write-acl | admin | 14 | read-acl |
| 7 | audit | audit | 15 | own |

Rules add to this:

```text
right = (rights of the entry | everything granted) & every limit & ~everything denied
```

A denial wins, for the owner too. `vcol fs FILE why PATH USER` explains a result.

These rights hold for whoever comes through Vcol. Against somebody who has the file itself only [encryption](vcolx.md) helps.

## Limits

| | |
|---|---|
| name | 1,024 bytes, without `/` and zero bytes, not `.` or `..` |
| path, target of a link | 32,767 bytes |
| folders above an entry | 1,024 |
| size of a file | 2^60 bytes |
| older versions of a file | 1,000 |
| names of one file | 65,000 |
| an extended attribute | name 255 bytes, value 64 KiB; all of an entry 1 MiB |

---

[Back to the overview](README.md)
