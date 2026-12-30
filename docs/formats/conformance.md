# Conformance

When a reader or writer is correct.

> **Status:** draft.

The rules are in the [layouts](layouts/README.md). This page says what they ask of a program as a whole.

## Duties of a reader

1. It MUST check before it uses. Every size, offset and count is compared with the size of the file before memory is taken for it, and no sum or product may overflow.
2. It MUST refuse a file that breaks a rule, with an error. It MUST NOT show values that may be wrong, and MUST NOT repair a file while reading it.
3. It MUST refuse what it does not know, as listed under [Unknown parts](versioning.md#unknown-parts).
4. It MUST compare checksums. A CRC belongs to every group of streams of a chunk; the digest of all data is compared when the file is opened.
5. It MUST NOT run anything that is stored in a file. Programs of a `.qvcol` need an [approval](qvcol.md#approval) first.
6. For files from others, a *safe reader* takes only [safe files](safe-files.md) and checks every value before the first one is given out.

A reader may support fewer types, or only a lower [profile](layouts/programs.md) of steps. It then refuses the rest by name.

## Duties of a writer

1. All padding is zero, and every count, bound and digest agrees with the values.
2. Every type that is in the file is named in the header.
3. A reader sees the old state or the new one, never a mixture. New bytes are on the disk before the trailer that names them.
4. It MUST NOT change what it does not understand, such as a table with an unknown rule.
5. Old values that were deleted or changed, and that no version keeps, leave the file when it is idle or closed.

## Test files

A set of small files covers numbers, dates, labels, texts with nulls, pictures and sound, documents, trees, graphs, state machines, code, sorted tables, wide tables, repeated stretches, row ids, versions and history. A program that makes them writes the same bytes each time, so a change of the format shows at once. The tests of the project compare three readers on them: the main reader, a second one that shares no code with it, and the safe reader for files of its class.

The set is not part of a release yet.

---

[Back to the overview](README.md)
