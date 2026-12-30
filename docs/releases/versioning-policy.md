# Version numbers

What a new number means.

> **Status:** draft. The rules begin to count with the first release.

## Library and SDKs

All parts carry the same number, `MAJOR.MINOR.PATCH`:

| Part | Rises when |
|---|---|
| MAJOR | something that worked has to be changed by its users |
| MINOR | something new came, and the old still works |
| PATCH | mistakes were repaired |

Before 1.0 a MINOR may also change what is there. Structures in C can then change too: compile again, and compare `VCOL_RELEASE` with `w5_version()`.

## File formats

They have numbers of their own: [Versions of the formats](../formats/versioning.md). Before 1.0 there is no promise that a later version reads the files of an earlier one. A file that cannot be read is refused with a message, never read wrongly.

## Deprecation

From 1.0 on: what is to go is named in the changelog, keeps working for at least one MINOR, and goes only with a MAJOR.

## Supported versions

Only the newest one gets repairs. Until the first release that is the newest state of the source.

---

[Back to the overview](README.md)
