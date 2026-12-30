# Autosave and several writers

Changes that are kept without a command, and writers that do not wait.

> **Status:** draft for version 0.0.0. The commands on this page were run on Linux.

## Autosave

Most commands save at once. Changes wait in memory only in two places: in a mounted [file system](file-systems.md) and in the [app](app.md). Autosave says how long:

```text
$ vcol autosave items.vcol --after 5s --every 2m
what	value
autosave	on
after the last change	5s
every	2m
set for	this file
```

What `COMMIT` or `fsync` has confirmed is on the disk in any case. An open transaction is never committed by autosave.

## Several writers

Any number of programs can write to one file. Each prepares its change by itself: it encodes and compresses, and a large one goes into a file of its own beside the data. Only the last step, putting it into the file, is done one after the other, in the order in which they came. Readers never wait for any of this.

## When changes meet

| | What happens |
|---|---|
| Different rows | both changes count |
| The same row, single commands | the second one is worked out again with the new values |
| The same row, inside transactions | the second transaction fails with `conflict`; begin it again |
| The same key is added twice | the second one is refused |

## Settings

`vcol autosave` without a file sets the default of this account. Times of a file go with it, into copies, backups and packages. `off` saves only when somebody says so, closes the file or ends the program; `reset` goes back to the default.

---

[Back to the overview](README.md)
