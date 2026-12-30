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

## Removing old versions

`vcol versions items.vcol` lists, deletes and packs the versions in a file. Beside a file, `vcol ver items.vcol keep` says which ones stay and `clean` removes the others. What was kept can be read by everybody who gets the file: remove versions before you send data whose past is private.

---

[Back to the overview](README.md)
