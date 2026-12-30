# Error codes

Number, name, meaning.

> **Status:** draft for version 0.0.0. More: [Errors](../reference/errors.md).

## Codes

| Code | Name | Try again? |
|---|---|---|
| 0 | OK | |
| -1 | ARG, wrong call | no |
| -2 | NOTFOUND | no |
| -3 | EXISTS | no |
| -4 | PERM, not allowed | no |
| -5 | IO, disk or network | yes |
| -6 | BUSY, somebody else has the lock | yes |
| -7 | FULL, no space or too many open files | after making room |
| -8 | CORRUPT, damaged | no: repair or backup |
| -9 | SCHEMA, other columns or types | no |
| -10 | DATA, a value does not fit | no |
| -11 | LIMIT | no: raise the limit |
| -12 | CONFLICT, the state has changed | after reading again |
| -13 | FENCED, somebody else took over | no: stop |
| -14 | UNSUPPORTED | no |
| -15 | OTHER | read the text |
| -16 | UNCONFIRMED | **never**: the commit stays |

## Exit codes

| 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 130 |
|---|---|---|---|---|---|---|---|---|---|
| done | nothing found, or different | wrong use | failed | not there | busy | damaged | not allowed | does not fit | Ctrl+C |

---

[Back to the overview](README.md)
