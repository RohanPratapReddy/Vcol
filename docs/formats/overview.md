# All file types

Which file is for what, and how to tell them apart.

> **Status:** draft.

## Files you make

| file | what it is | page |
|---|---|---|
| `NAME.vcol` | a table, several tables, a database, an archive or a file system | [`.vcol`](vcol.md) |
| `NAME.vcolx` | any of these, encrypted | [`.vcolx`](vcolx.md) |
| `NAME.pkg.vcol` | data and everything that belongs to them, as one file to send | [Packages](pkg-vcol.md) |
| `NAME.ptn.lku` with its files | one table in several files | [Files of a partitioned table](partition-files.md) |
| `NAME.pub`, `NAME.key` | the two halves of a key | [Proofs and keys](signatures-and-seals.md) |

## Files beside a file

Descriptions of the data lie together in one file of the folder, [`Config.vcol`](config-vcol.md). `vcol config` lists what is in it.

| inside `Config.vcol` | what it is | page |
|---|---|---|
| `NAME.qvcol` | triggers, procedures, users, rights, texts of commands | [`.qvcol`](qvcol.md) |
| `NAME.dvcol` | links between tables, summaries, pages | [`.dvcol`](dvcol.md) |
| `NAME.vcol.hist` | what was done to the file | [History](history.md) |
| `NAME.ver.lku` | list of versions and branches | [Versions beside a file](versions-beside.md) |
| `NAME.ptn.lku` | list of the files of a set | [Files of a partitioned table](partition-files.md) |
| `NAME.vcol.sig` | a signature | [Proofs and keys](signatures-and-seals.md) |
| `NAME.vcol.db`, `NAME.vcol.save` | notes about tables; times of autosave | [`Config.vcol`](config-vcol.md) |

Other files belong to a running program, such as `NAME.vcol.wal` and `NAME.vcol.lock`: [Companions](companions.md).

## Keys and secrets

`NAME.key`, passwords and the users file [`ucred.vcol`](users.md) are never put into `Config.vcol` or into a package. Whoever loses the key or password of an encrypted file cannot open it any more.

## Recognising a file

The name is for people. A program looks at the bytes. Every Vcol file begins with the 34 bytes `volumetric columnar storage format`, 16 bytes of version text, and then:

| byte 53 | file | byte 50 |
|---|---|---|
| 0 | data | bit 5 a database, bits 5 and 3 an archive, bits 0 and 1 encrypted, bit 2 a file of a set |
| 1 | `.qvcol` | 0 |
| 2 | history | bit 5 |
| 3 | `.dvcol` | 0 |
| 4 | `Config.vcol` | 0 |
| 5 | package | 0 |
| 6 | part of a package | 0 |

A file system is a database file; its tables say what it is. Three kinds begin differently: lookup files with `vcol.ptn.lku` or `vcol.ver.lku`, signatures with `vcol-signature 1`, and a database that is encrypted where it stands with `VCOLPROT`.

```sh
vcol file FILE       # says which kind of data a file holds
```

All fields: [Header](layouts/header.md).

## Which to back up

- The data: `.vcol`, `.vcolx`, all files of a set, and the folders `NAME.versions/` and `NAME.data/` where they exist.
- `Config.vcol` of the same folder.
- Keys and `ucred.vcol`, somewhere else than the data.

`vcol backup` takes a database while others go on working, and `vcol pkg` puts data and descriptions into one file. A plain copy of a file that somebody is writing, without its `.wal`, can miss the last changes.

---

[Back to the overview](README.md)
