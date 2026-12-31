# File history

What was done to a file, by whom and when.

> **Status:** draft for version 0.0.0. The commands on this page were run on Linux.

The history says who did what to a file and when. It does not hold old values; [versions](versions.md) do.

## Switching it on

```bash
vcol history items.vcol on
```

It is off for every file until you say this. At most 65,536 entries are kept, or as many as `--most` says; the oldest go first.

## Reading it

```text
$ vcol history items.vcol
time	what	table	rows	columns	who	how	size
2026-12-30 21:40:04.756	append	items	3-5	id,name,price	ana	library	3712
2026-12-30 21:40:04.687	write	items	0-2	id,name,price	ana	switched on	1712
```

`--table`, `--kind`, `--who`, `--from` and `--to` choose entries. `vcol history items.vcol state` says how many there are and whether the file has changed since its last backup.

## What is kept

The time, the kind of change, table, rows and columns, the name of the account, and the size of the file. Never values, and never the text of commands.

It is a file of its own, `items.vcol.hist`, in the `Config.vcol` of the folder. It goes along with `vcol mv`, copies, backups and packages.

## Privacy

Names of accounts and times of work are personal data in many places. Tell people that you keep them. `vcol history items.vcol off` ends it and keeps what is there; `vcol history items.vcol discard` removes that as well. The history can be changed by everybody who can write the file; for a trail that shows such changes see the [audit trail](monitoring.md#audit-trail).

---

[Back to the overview](README.md)
