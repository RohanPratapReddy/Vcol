# Layouts, byte by byte

Diagrams, tables of offsets and rules, for people who write a reader or look at a file in a hex editor. What a file is for stands in [File types](../README.md).

| Page | What it is for |
|---|---|
| [Header of a `.vcol` file](header.md) | The first 256 bytes, and the header of an image. |
| [Metadata](metadata.md) | Names, types and places of the columns. |
| [Types](types.md) | How each type is split into stored columns. |
| [Partitions](partitions.md) | Where the data stands. |
| [Programs and encodings](programs.md) | How the bytes of a chunk become values. |
| [Footer](footer.md) | The end of a file, where reading begins. |
| [Containers, changes and versions](containers.md) | A file that grows. |
| [Database files](database.md) | Many tables in one file. |
| [Trees, graphs and state machines](trees-and-graphs.md) | Values with nodes and edges. |
| [Code](code.md) | Code as data that nothing runs. |
| [Sets of partitions](partition-sets.md) | The lookup file of a table in several files. |
| [Versions beside a file](version-files.md) | The lookup file of versions, and differences. |
| [History](history.md) | Bytes of the history of a file. |
| [`.qvcol`](qvcol.md) | Bytes of a file with programs. |
| [`.dvcol`](dvcol.md) | Bytes of a file with pages. |
| [`.avcol`, `.vvcol`, `.fvcol`](descriptions.md) | Titles, tags and views of archives, versions and file systems. |
| [`.vcol.log`](file-log.md) | Bytes of the log of a file. |
| [`Config.vcol` and packages](config-and-packages.md) | Bytes of both. |
| [Safe files](safe-class.md) | What a safe reader takes and checks. |
| [Signatures, seals and encryption](seals.md) | Bytes of the proofs. |
| [Exchange with other programs](exchange.md) | Graph formats and dumps of databases. |

---

[Documentation](../../README.md)
