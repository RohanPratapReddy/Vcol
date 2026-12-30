# File types and layouts

What each file is, and where every byte stands.

| Page | What it is for |
|---|---|
| [All file types](overview.md) | Which file is for what, and how to tell them apart. |
| [Versions of the formats](versioning.md) | How formats change and what old readers do. |
| [Conformance](conformance.md) | When a reader or writer is correct. |
| [`.vcol`: tables and databases](vcol.md) | The main file type. |
| [`.qvcol`: programs of a database](qvcol.md) | Triggers, procedures, grants and formulas. |
| [`.dvcol`: datasets and pages](dvcol.md) | Links, summaries, inputs and pages. |
| [`Config.vcol`: configuration of a folder](config-vcol.md) | What belongs to the data beside it. |
| [`.pkg.vcol`: packages](pkg-vcol.md) | A folder as one file, or as parts. |
| [Archives](archive.md) | A folder packed in a `.vcol` file. |
| [File systems](file-system.md) | Folders, rights and versions in a `.vcol` file. |
| [`.vcolx`: encrypted files](vcolx.md) | Files that only the holder of a key can open. |
| [Safe files](safe-files.md) | What a file from others may contain. |
| [`.sig`, `.lku`, `.key`, `.pub`: proofs and keys](signatures-and-seals.md) | Signatures, proofs and keys. |
| [`.vcol.hist`: history of a file](history.md) | What was done to a file. |
| [Versions beside a file](versions-beside.md) | Branches in files next to the data. |
| [Files of a partitioned table](partition-files.md) | The members of a set. |
| [`ucred.vcol`: users](users.md) | The encrypted table of users. |
| [`.wal`, `.lock`, `.repl` and other companions](companions.md) | Files that Vcol makes for itself. |

## Sections

| Page | What it is for |
|---|---|
| [Layouts, byte by byte](layouts/README.md) | Diagrams and tables of offsets. |

---

[Documentation](../README.md)
