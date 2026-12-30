# Versions beside a file

Branches in files next to the data.

> **Status:** draft.

| | |
|---|---|
| files | `NAME.versions/` and `NAME.ver.lku` in the [`Config.vcol`](config-vcol.md) |
| commands | `vcol ver FILE ..` |
| safe to delete | the newest state stays in `NAME.vcol`; everything older is lost |


## Purpose

A long history with branches, for people who work on the same data side by side. Vcol has two kinds of versions:

| | inside the file | beside the file |
|---|---|---|
| for | going back a few steps | long history, branches, merging |
| commands | `vcol log`, `vcol restore` | `vcol ver` |
| makes the data file larger | yes | no |

```sh
vcol ver sales.vcol init
vcol ver sales.vcol branch dev
vcol set sales.vcol@dev price=12.5 -w "id = 7"
vcol ver sales.vcol commit dev -m "new price"
vcol ver sales.vcol merge dev --into main
```

## Names

| | |
|---|---|
| version | a state that was committed. It never changes again |
| branch | a name that moves on with every commit |
| label | a name that does not move |
| working file | what people change now |

Commands that read take `FILE@BRANCH`, `FILE@7`, `FILE@LABEL` and `FILE@BRANCH~2`.

## Order in the file

```text
main      1 --- 2 --- 5 ------- 8
                 \             /
dev               3 --- 4 --- 6
```

`NAME.ver.lku` lists versions, branches and labels. `NAME.versions/` holds a file for each version: a complete copy now and then, and between them files with only the differences. Bytes: [Versions beside a file](layouts/version-files.md).

## Changes

A difference holds what was added and only the *place* of what was taken away. Inside a cell changes are stored byte by byte, when that is smaller. So a difference is useless without the file it was made against, and Vcol compares that file before it lays anything over it.

## Removing

`vcol ver FILE clean` removes versions that no branch or label reaches any more and that are older than 30 days (`--days`). `--dry-run` only says what would go. `clean --purge` takes rows out of every version, for data that must be gone for good. `vcol ver FILE rebuild` makes a lost list again from the files of the versions.

---

[Back to the overview](README.md)
