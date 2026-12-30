# Style of these documents

How pages are named, built and worded.

> **Status:** draft.

## Where a page belongs

| The reader wants to | Folder |
|---|---|
| begin | `getting-started/` |
| do one task | `guides/` |
| look something up | `reference/`, `sdk/`, `formats/` |
| see the most important on one page | `quick-reference/` |
| understand why | `notes/` |
| work on Vcol | `contributing/` |

A fact stands in one place. Other pages link to it.

## Names

File names have small letters and hyphens, and say what the page is about. A page begins with one `#` title and one sentence on what it is for. It ends with a link to the overview of its folder, and is listed there.

## Wording

- Short sentences and everyday words. Explain a technical word once, or link to the [glossary](../notes/glossary.md).
- Say what something does, and also what it does not do.
- No praise: numbers with their conditions, or nothing.
- No names of people, no private paths, no internal notes.

## Code examples

Every example was run before the page is published. If not, the page says so. Short output may be shown, shortened only where it is marked. Examples use harmless data, and never real passwords or keys.

## Templates

Copy the nearest page of the same folder and keep the order of its headings. It is plain Markdown without a generator, so that it can be read on GitHub and in any editor.

## Status of a page

The line under the title says how far it can be trusted:

| Status | Meaning |
|---|---|
| outline | only headings |
| draft | written; says what was checked and what was not |
| in development | about something that is not published yet |
| no line | every statement was checked for the version named in the overview |

---

[Back to the overview](README.md)
