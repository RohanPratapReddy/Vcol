# Triggers, procedures and grants

Commands that are kept in a `.qvcol` file.

> **Status:** draft for version 0.0.0. The commands on this page were run on Linux.

## What is kept there

Beside a database `shop.vcol` a file [`shop.qvcol`](../formats/qvcol.md) can hold functions, procedures, triggers, scripts, users and grants. It usually lies in the `Config.vcol` of the folder. A database without programs has none.

```text
$ vcol programs shop.vcol
kind	name	database	table	state
function	f	main	\N	on
```

## Procedures

```sql
CREATE FUNCTION f(x int) RETURNS int AS BEGIN RETURN x * 2; END;
SELECT f(4);      -- 8
```

They are written in the SQL of Vcol. There is no way to run programs of the system, to use the network, or to load other code. See the [reference](../reference/sql/programs.md#procedures).

Commands can also be written into the file, to be run later: `vcol write shop.qvcol -f setup.sql`, then `vcol run shop.qvcol`. What was done is marked, and is not done again.

## Triggers

A trigger runs when rows change, inside the same transaction. When it fails, the change fails. Keep them short: they run for every row.

## Grants

`CREATE USER`, `GRANT` and `REVOKE` say who may do what in the database. They hold for programs of Vcol, not for somebody who reads the file in another way: see [Security](security.md#what-is-not-covered).

## Approval before anything runs

Programs that you wrote on this computer run. Programs that came with a file, or that were changed outside of Vcol, do not:

```text
$ vcol sql shop.vcol "SELECT f(4)"
vcol sql: the programs of this file were made elsewhere, or changed outside Vcol: nothing of them runs
before they are approved on this computer.
$ vcol programs shop.vcol --text          # read them
$ vcol programs shop.vcol --approve       # then allow them
```

The approval is kept in your account, for exactly this text. It never goes along with the file. The rows can be read and, when no trigger is concerned, changed without it.

---

[Back to the overview](README.md)
