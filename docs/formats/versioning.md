# Versions of the formats

How formats change and what old readers do.

> **Status:** draft.

## Version numbers

| number | where | now |
|---|---|---|
| version text | bytes 34 to 49 of every file | `v0000.0000.00000` |
| version of the footer | last 72 bytes of an image | 6; 5 is read as well |
| version of the trailer | last 72 bytes of a container or database | 6 (list of segments), 5 (database); 3 and 4 are read as well |
| version of the file root | database files | 2; 1 is read as well |
| version text of lookup files | bytes 16 to 31 | `v0001.0000.00000` |

A number of its own for each part means that a change of one part leaves the others readable.

## Promises

Before version 1.0 the formats can still change, and there is no promise that a later version reads the files of this one. What changes is listed in the [changelog](../releases/CHANGELOG.md).

What holds already:

- A reader never guesses. A file, or a part of it, that it does not know is refused with a message.
- A file of an older layout is refused by name, with the reason.

## Unknown parts

| what is unknown | what a reader does |
|---|---|
| version text, footer or trailer | refuses the file |
| kind, state or use in bytes 50, 51, 53 | refuses the file |
| type, role or step of a program | refuses the file |
| extension record with the flag *critical* | refuses the file |
| extension record without it | ignores the record; a program that changes the values drops it when it says *follows* |
| type bit in the header | is allowed: the column table decides |
| rule in the block of a table | reads the table, does not write it |
| object in a `.qvcol` | refuses the file: what is left out unseen could be a right |
| object in a `.dvcol` | shows it with its name, does not write the file |

## Withdrawn parts

| part | |
|---|---|
| footer versions 1 to 4 | older layouts; refused |
| headers with byte 51 = 0 | older files; refused by name |
| `.qvcol` files that begin with `QVCL` | an older form; refused |
| extension record `vcol.jpeg`, part kind 4 in archives | MUST NOT be written. A row that is packed in this way is not given out. The numbers stay taken |

---

[Back to the overview](README.md)
