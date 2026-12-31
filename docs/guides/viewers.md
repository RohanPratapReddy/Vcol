# Viewers and editors

Markdown, text, hex, Word, PDF, data and media files.

> **Status:** in development. Tested on Linux, not on Windows and macOS, and not published yet.

Viewers show files that are no tables, wherever they lie: in a folder, in an archive, in a file system or in a column.

## Kinds of files

| Kind | Shown as |
|---|---|
| Text, Markdown | lines, or laid out |
| Any file | bytes in hexadecimal, and how evenly they are spread |
| Word (`.docx`) | text with its layout, as far as it is known |
| PDF | text and pages |
| CSV, JSON, other data | a table or a tree |
| Pictures, sound, film | information, and what the built-in decoders know |

## Looking

Commands of the same names are planned: `vcol md`, `vcol lines`, `vcol hex`, `vcol docx`, `vcol pdf`, and `vcol open`, which chooses by the content. They are described in the [command reference](../reference/cli/look.md).

## Changing

Text, bytes and simple changes in Word files can be written back. Parts that the viewer does not know are kept as they are.

In a table (`.csv`, `.json`, `.xlsx`, `.parquet`) a text can be searched in all cells, and replaced in all of them or in one column. A cell whose new text would not fit the type of its column, or that has a formula, stays as it is, and the answer says how many these were.

## Files of this computer

A page of [`vcol app`](app.md) also gets files that lie in none of the folders of the service: the browser sends them, and the service keeps them in a private folder until the page is closed. All that opens files opens these too. A `.zip` or `.tar` can become an archive, a dump or an SQLite file a database. A file stays only when it is saved into a folder of the service.

One file has at most 16 GB, all files of a page 32 GB and 20,000 files, and 1 GB of the disk always stays free.

## Files inside a `.vcol`

A place is written as in [nested files](nested-files.md): `docs.vcol::notes/plan.md`.

## Limits

- Scripts and macros in documents never run, and links are not followed.
- Complicated layouts look different from the original program. For exact ones you can link [your own LibreOffice](external-programs.md).

---

[Back to the overview](README.md)
