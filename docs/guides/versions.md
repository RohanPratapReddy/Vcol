# Versions and branches

Keep, compare and restore earlier states.

> **Status:** draft for version 0.0.0. The commands on this page were run on Linux.

There are two ways to keep older states. They can be used together.

| | In the file | Beside the file |
|---|---|---|
| Keeps | the values before single changes | whole states with branches |
| Begins with | `--keep`, `KEEP VERSION` | `vcol ver FILE init` |
| Good for | undoing | working on several states, reviewing, merging |

## Versions in a file

```bash
vcol set items.vcol price=20 -w "id = 1" --keep --label "sale"
vcol log items.vcol                       # the versions
vcol cat items.vcol --at 1                # as it was before change 1
vcol restore items.vcol 1
```

`--keep-days 30` keeps the old values for 30 days. In SQL: [`KEEP VERSION`](../reference/sql/definitions.md#versions).

## Versions beside a file

```text
$ vcol ver items.vcol init
version 1 on main, 3 rows
$ vcol ver items.vcol branch dev
dev, stands on 1
$ vcol set items.vcol@dev price=99 -w "id = 3" --yes
1 row changed
$ vcol ver items.vcol commit dev -m "chair"
version 2 on dev, complete, 1.7 KiB
  the table: 1 cell
```

The versions lie in the folder `items.versions`. A version holds only what has changed: rows that were removed, added, and updated, byte by byte. Every command that reads takes a state behind the name: `items.vcol@dev`, `@7`, `@label`, `@dev~2`.

## Branches

A branch is a line of versions with a name and copies nothing when it is made. `main` is there from the beginning and is the file itself. Every other branch has a working file of its own. `vcol ver items.vcol status dev` says what is not yet committed.

## Comparing

```bash
vcol ver items.vcol compare main dev
vcol ver items.vcol who -t items -c price --row 2      # the version that changed this cell last
```

## Merging

```text
$ vcol ver items.vcol merge dev --into main
nothing new on this side: the branch now points to 2
```

Changes are compared cell by cell. Only cells that both sides have changed differently are a conflict: `conflicts` lists them, `resolve` takes one side or a value, `finish` ends the merge, `stop` drops it. `pick`, `revert`, `squash` and `rebase` are there too.

## Versions of any file

`vcol ver` also keeps versions of files that are no Vcol files: letters, photos, films. The file itself stays as it is, and its versions lie beside it in the folder `letter.txt.kept`.

```text
$ vcol ver letter.txt init -m first
kept in the folder letter.txt.kept. The file itself stays as it is
version 1, 12 B
$ vcol ver letter.txt status
version 1, changed since: 13 B, 2027-01-01 23:21
$ vcol ver letter.txt commit -m "after the call"
version 2, 13 B
$ vcol ver letter.txt back 1
as in version 1, and that is version 3 now
```

Going back loses nothing: changes that were not kept yet become a version first. `export 2 new.txt` writes a version into another file, `compare 1 2` shows the changed lines of a text and only says that it is different for everything else, `drop 2` removes the content of a version.

After you have given the file another name, `vcol ver note.txt follow letter.txt` brings its versions along. There are no branches for such files.

`status` reads files of up to 16 MiB. For larger ones, and for files that lie only in a cloud, it goes by size and time when these are unchanged, and says so. `commit` always reads the file.

## Removing old versions

`vcol versions items.vcol` lists, deletes and packs the versions in a file. Beside a file, `vcol ver items.vcol keep` says which ones stay and `clean` removes the others. What was kept can be read by everybody who gets the file: remove versions before you send data whose past is private.

---

[Back to the overview](README.md)
