# `.qvcol`: programs of a database

Triggers, procedures, grants and formulas.

> **Status:** draft.

| | |
|---|---|
| first bytes | as a `.vcol`, byte 53 = 1 |
| name | `NAME.qvcol` for `NAME.vcol` |
| place | in the [`Config.vcol`](config-vcol.md) of the folder |
| safe to delete | no: with it go rights and triggers. A table that has triggers cannot be written without it |


## Purpose

A data file holds data and rules that can be tested, never programs. What can run stands in the `.qvcol`. So a data file can be passed on without anybody having to fear that it does something.

## Order in the file

```text
| header 512 | list, 64 bytes an object | contents | repair bytes |
```

It is always written as a whole. Every byte is covered by one digest, the *digest of the state*.

## Header

The usual first bytes, the uid of the data file it belongs to, a revision that rises with every change, and the digest. Bytes: [`.qvcol`](layouts/qvcol.md).

## Contents

| kind | |
|---|---|
| trigger, function, procedure, script | the text is the command that makes it |
| user, role, grant, setting | who may do what |
| map of a cluster | which node has which keys |
| sheet | a saved view of a table |
| text of commands | commands to be run in the file, and which of them are done |

## Approval

**Nothing of a `.qvcol` runs until somebody has approved it on this computer.** An approval belongs to one digest: when the file is changed by another program, it has to be approved again. A change through Vcol of an approved file stays approved.

- Without approval, a table with triggers can be read but not written.
- Rights hold without approval, because they only take away.
- Approvals stand in the settings of the account. They are never in the file, in `Config.vcol` or in a package.

Rights are asked by the programs of Vcol. They do not stop somebody who reads the bytes of the data file with another program: for that there is [encryption](vcolx.md).

## Limits

| | |
|---|---|
| all contents together | 64 MiB |
| length of a name | 1,000 bytes; of a user or role 200 |
| repair bytes | 20 percent |
| nodes of a cluster | 1,000, each with up to 100 copies |

---

[Back to the overview](README.md)
