# `.avcol`, `.vvcol`, `.fvcol`

What people say about an archive, about versions and branches, and about a file system: titles, tags, views, searches.

> **Status:** draft. The rules are those of the format specification. They have not been compared line by line with the code of a release.

Numbers are little-endian. "Refused" means that a reader does not use the file. MUST, MUST NOT and MAY are used as in RFC 2119.

## Diagram

```text
| 512 bytes | list, 64 bytes an object | contents | repair bytes |
```

## The file

They belong to a data file, for `sales.vcol` they are `sales.avcol`, `sales.vvcol` and `sales.fvcol`, and lie in the [`Config.vcol`](../config-vcol.md) of the folder. One file can have several of them.

- The first 512 bytes are those of [a file beside the data](header.md#header): 9, 10 or 11 at 53, bits 0 and 5 at 51.
- List, contents, limits and checks are those of a [`.dvcol`](dvcol.md): at most 10,000 objects and 16 MiB, one JSON object of at most 1 MiB for each. Members that are not known are kept. The number of a table is always "none".
- **Nothing in them runs, nothing gives a right, and no data are in them.** When one is lost, the data are whole.
- What an object is about may be gone: that is reported (`vcol describe FILE --check`) and never an error.
- An older data file, without a uid, has them too; then the form with 320 bytes is used, as for a `.dvcol`.

## Kinds

### `.avcol`, archive

| kind | name | members |
|---|---|---|
| 1 `archive`, at most one | `archive` | `title`, `about`, `first` (path shown first), `views` (order) |
| 2 `entry` | path in the archive | `title`, `about`, `tags` |
| 3 `view` | free | `below` (path), `match`, `sort`, `columns`, `group` |
| 4 `adding` | free | how files are added: `leave_out` (patterns), `level`, `lines` (logs as columns), `twice` (equal pieces once) |
| 5 `search` | free | `for`, `in`, `options` of the search engine |

### `.vvcol`, versions

| kind | name | members |
|---|---|---|
| 1 `versions`, at most one | `versions` | `title`, `about`, `first` (branch shown first) |
| 2 `version` | version number | `title`, `about`, `tags` |
| 3 `branch` | number of the branch | `title`, `about`, `place` (colour from the palette) |
| 4 `compare` | free | `from`, `to`, `tables`, `only` (added, removed, changed) |
| 5 `keep` | free | `every`, `at_most`, `days`: suggested when a version is made or cleaned up |
| 6 `view` | free | `branches`, `sort`, `columns` |

Versions, branches, labels, notes and authors stay in `.ver.lku`. Whether a branch is protected too: that is a rule, not a description. `keep` deletes nothing by itself.

### `.fvcol`, file system

| kind | name | members |
|---|---|---|
| 1 `files`, at most one | `files` | `title`, `about`, `first` |
| 2 `path` | number of the file or folder inside, so that it survives moving | `title`, `about`, `tags`, `path` (last known) |
| 3 `view` | path of a folder | `sort`, `columns`, `group`, `as` (list, pictures) |
| 4 `search` | free | `for`, `below`, `options` |
| 5 `mount` | free | `read_only`, `cache`: suggested for mounting. Never a place on this computer |

Users, owners and rights of the files stay in the `.vcol`.

## With commands

```sh
vcol describe backup.vcol set entry 2026/plan.txt '{"title":"The plan","tags":["work"]}'
vcol describe backup.vcol
```

What gets another name in an archive (`vcol archive FILE mv OLD NEW`, or in a page) takes its `entry` along, and a folder those of all below it. In a file system nothing has to go along: a `path` is called by its number.

`vcol app` tells each person only about files and folders that they can see inside the file system, and nobody can describe others. Whoever has the `.vcol` and its `Config.vcol` themselves can read everything that is said in there.

In programs: the task `descriptions` ([`utils/notes/notes.h`](../../../vcol/src/backend/utils/notes/notes.h)).

---

[Back to the overview](README.md)
