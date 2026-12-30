# `.vcol.hist`: history of a file

What was done to a file.

> **Status:** draft.

| | |
|---|---|
| first bytes | as a `.vcol`, byte 53 = 2 |
| place | in the [`Config.vcol`](config-vcol.md) of the folder |
| commands | `vcol history FILE`, `on`, `off` |
| safe to delete | yes: the data do not need it. What was done is then forgotten |


## Purpose

Who changed what, when, from which computer and with which kind of command. It holds no values. It is **off** until somebody switches it on for a file, and it works for tables, databases, archives and file systems.

```sh
vcol history sales.vcol on
vcol history sales.vcol
```

A history is no [version](versions-beside.md): it cannot bring old values back.

## Order in the file

A [database file](layouts/database.md) whose first 256 bytes hold counters: how many entries there are, the first and the newest time, the last backup. Anybody can read it, also with SQL; only Vcol writes it.

## Entries

| table | one row for each |
|---|---|
| `files` | change: time, size before and after, operation, who, which computer, how |
| `changes` | piece it touched: table, rows, columns, and where it stands in the file |
| `seen` | table that was known after the newest entry |

| operation | bit | operation | bit |
|---|---|---|---|
| write | 1 | columns | 256 |
| append | 2 | rules | 512 |
| update | 4 | rewrite | 1024 |
| delete | 8 | version | 2048 |
| move | 16 | import | 4096 |
| create | 32 | backup | 8192 |
| drop | 64 | unknown | 16384 |
| rename | 128 | | |

A change made while nobody was watching, or by a program that was killed, is found by comparing the file with the newest entry. Bytes: [History](layouts/history.md).

## Limits

65,536 entries unless another number was given. When there is no room, the oldest eighth goes. A history that cannot be written never stops the change itself.

It is a help, not a proof: whoever may write the file can also change its history. For a log that shows changes there is the audit trail: [Monitoring](../guides/monitoring.md).

---

[Back to the overview](README.md)
