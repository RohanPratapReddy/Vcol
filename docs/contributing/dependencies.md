# Dependencies

What may be added, and how.

> **Status:** draft.

## Rule

**No new dependency without asking first.** Open an issue and say what it is for, how large it is, who keeps it up, and which licence it has. Writing a few hundred lines is often better than depending on others for years.

## Present dependencies

The library needs zstd, zlib, OpenSSL, and the Rust packages listed under [Third-party software](../legal/third-party.md). The packages for the languages need nothing further; helpers such as pandas are optional.

## Licences

Allowed without discussion: Apache-2.0, MIT, BSD, ISC, zlib, 0BSD, CC0, Unicode; the SIL Open Font License for fonts. Not possible inside Vcol: GPL, LGPL, AGPL, and licences that forbid some uses. Code from others, also single functions and tables, has to be named in [NOTICE](../../NOTICE) with its source.

## Security updates

- Lock files are part of the repository, and builds take exactly those versions.
- Packages for the page are installed without their scripts, and not in the first days after they came out.
- An update for security comes in a change of its own, with a word on whether Vcol was concerned.

---

[Back to the overview](README.md)
