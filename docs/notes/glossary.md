# Glossary

Words with a fixed meaning here.

> **Status:** draft for version 0.0.0.

## A to F

| Word | Meaning |
|---|---|
| Add-on | A decoder that the user brings along; runs apart from Vcol |
| Approval | The decision of a person that programs of a file may run on this computer |
| Archive | A folder packed into one file |
| Branch | A line of versions with a name |
| Chunk | A part of a column that is compressed and read by itself, usually 65,536 rows or fewer |
| Column group | Columns that were written together |
| Companion | A file that Vcol makes beside the data, such as `.wal` |
| Compact, fold | Writing changes into the columns |
| `Config.vcol` | The file with what belongs to the data of a folder |
| Database file | A `.vcol` file with several tables, rules and transactions |
| Dataset | Data with its summaries and pages; also a folder of files that counts as one table |
| Footer | The last 72 bytes of a table; it says where everything is |

## G to L

| Word | Meaning |
|---|---|
| Generation | The number of a finished state of a database |
| Handle | What an open table or database is called in a program |
| History | The list of who did what to a file |
| Image | All bytes of one table state, from its header to its footer |
| Kernel | A fast loop for one kind of processor or card |
| Lookup file | `.lku`: says which file of a set holds what |

## M to R

| Word | Meaning |
|---|---|
| Package | `.pkg.vcol`: data and what belongs to them, for passing on |
| Partition | A range of rows inside a table; also one file of a set |
| Primary, replica | The database that is written to, and its live copies |
| Purge | Removing deleted values from the file |
| Repair bytes | Extra bytes with which damage can be mended (FEC) |

## S to Z

| Word | Meaning |
|---|---|
| Safe file | A file in the class that is checked whole in Rust before use |
| Scan | Reading in batches |
| Seal | Proof that nobody without the key has changed a file; can also hide it |
| Segment | Rows that were added together |
| Set | One or more tables cut into many files |
| Signature | Proof of who made a file |
| Version | An older state that was kept |
| WAL | Write-ahead log: confirmed commits that are not in the file yet |
| Worker | A thread of the library that does tasks |

---

[Back to the overview](README.md)
