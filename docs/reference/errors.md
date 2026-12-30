# Errors

Every error code, what it means and what to do.

> **Status:** draft for version 0.0.0. The codes are those of `utils/utils.h` and of the program.

## How errors are reported

Every error has a **class** and a **text**. The class is for programs: it says what to do. The text is for people: it says what was wrong and with which file, table or row. Texts can change from version to version, classes cannot change their meaning.

- The library returns the class as a negative number and writes the text into a buffer of the caller.
- The packages for Python, Rust, Go, Java and JavaScript raise or return an error of their language that holds both.
- The program `vcol` writes the text to standard error and ends with an exit code.

A failed change has changed nothing. The one exception is `unconfirmed`, below.

## Codes

| Code | Name in C | Class | Meaning | What to do |
|---|---|---|---|---|
| 0 | `VU_OK` | | It worked | |
| -1 | `VU_E_ARG` | wrong call | The call itself is wrong: an option, a name, a command | Change the call |
| -2 | `VU_E_NOTFOUND` | not found | No such file, table, column or version | Look at the name |
| -3 | `VU_E_EXISTS` | exists | It is there already | Take another name, or say that it may be replaced |
| -4 | `VU_E_PERM` | not allowed | Permissions of the file, rights in the database, a sealed file, a replica | Ask who may allow it; see [Permissions](../guides/security.md#permissions) |
| -5 | `VU_E_IO` | input or output | The disk or the network | Try again. If it stays, look at the disk |
| -6 | `VU_E_BUSY` | busy | Somebody else has the lock, or all memory for waiting tasks is used | Try again after a while |
| -7 | `VU_E_FULL` | full | No space on the disk, or too many open files | Make room, then try again |
| -8 | `VU_E_CORRUPT` | damaged | Wrong first bytes, a wrong checksum, a file that was cut off | [`vcol verify`](cli/safety.md), then [repair](../guides/backup-and-recovery.md#repair) or a backup |
| -9 | `VU_E_SCHEMA` | schema | Columns or types are not the expected ones | Compare them with [`vcol schema`](cli/look.md) |
| -10 | `VU_E_DATA` | data | A value that does not fit its type or breaks a rule | Look at the row that the text names |
| -11 | `VU_E_LIMIT` | limit | Larger than a limit allows | Raise the limit if the file is yours; see [Limits](limits.md) |
| -12 | `VU_E_CONFLICT` | conflict | The state has changed since it was read | Read again, then change again |
| -13 | `VU_E_FENCED` | fenced | A lease, or the role of a primary, went to somebody else | Stop writing |
| -14 | `VU_E_UNSUPPORTED` | not supported | This build or this version cannot do it | See [Known limits](../notes/known-limits.md) |
| -15 | `VU_E_OTHER` | other | Anything else, also a command that was stopped | Read the text |
| -16 | `VU_E_UNCONFIRMED` | unconfirmed | A commit is on this computer and stays, but not enough replicas have confirmed it in time | **Do not try again**: the rows would be there twice. Only with [confirmed writes](../guides/replication.md#confirmed-writes) |

In C, `vu_retryable(code)` gives 1 when the same call can work later, 2 when the state has to be read again first, and 0 when trying again is useless.

## Exit codes of `vcol`

| Exit code | Meaning |
|---|---|
| 0 | Done |
| 1 | Nothing was found, or there is a difference |
| 2 | Wrong use of the command |
| 3 | Failed |
| 4 | Not there |
| 5 | Busy: try again |
| 6 | Damaged |
| 7 | Not allowed |
| 8 | The data does not fit |
| 130 | Stopped with Ctrl+C |

## Errors in each language

| Language | Form | Class | Text |
|---|---|---|---|
| C | return value and `err` | the number | `err` |
| Python | `VcolError`, a kind of `RuntimeError`; `ValueError`, `OSError` and the like for wrong calls | `.code`, for database calls | `str(e)` |
| Rust | `VcolError`; `DbError` for `vcol::db` | `.code`, `is_busy()`, `is_conflict()` of `DbError` | `.message` |
| Go | `error`; `*vcol.DbError` for database calls | `.Code`, `.Busy()`, `.Conflict()` | `Error()` |
| Java | `VcolException` | `code()`, `isBusy()`, `isConflict()` | `getMessage()` |
| JavaScript | `VcolError` | `code`, `kind`, `busy`, `conflict` | `message` |
| SQL | the same as the language that ran the command | | with the table, the row and the rule |

What exactly each package offers stands on [its page](../sdk/README.md).

---

[Back to the overview](README.md)
