# Viewers and editors

Markdown, text, hex, Word, PDF, data and media files.

> **Status:** in development. The code is written, but was not compiled or tested yet and is not published.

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

## Files inside a `.vcol`

A place is written as in [nested files](nested-files.md): `docs.vcol::notes/plan.md`.

## Limits

- Scripts and macros in documents never run, and links are not followed.
- Complicated layouts look different from the original program. For exact ones you can link [your own LibreOffice](external-programs.md).

---

[Back to the overview](README.md)
