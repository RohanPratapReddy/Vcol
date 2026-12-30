# Commands

The most used commands of `vcol`.

> **Status:** draft for version 0.0.0.

Everything: [command reference](../reference/cli/README.md). `vcol help COMMAND` shows the options.

## Look

| | |
|---|---|
| `vcol head t.vcol` | the first 10 rows |
| `vcol cat t.vcol -c a,b -n 100` | columns `a`, `b` of 100 rows |
| `vcol schema t.vcol` | columns and types |
| `vcol wc t.vcol` | how many rows, columns, bytes |
| `vcol ls shop.vcol` | the tables of a database |
| `vcol diff a.vcol b.vcol` | what is different |

## Search and query

| | |
|---|---|
| `vcol find t.vcol -w "price > 10"` | rows with their numbers |
| `vcol grep TEXT t.vcol` | a pattern in any column |
| `vcol sql shop.vcol "SELECT .."` | SQL |
| `vcol doc shop.vcol 'db.x.find({})'` | documents |
| `vcol key shop.vcol GET name` | keys |
| `vcol shell shop.vcol` | all of them, line by line |

## Change

| | |
|---|---|
| `vcol append t.vcol more.csv` | more rows |
| `vcol append t.vcol more.csv -k id` | replaces rows with the same `id` |
| `vcol set t.vcol price=5 -w "id = 7"` | changes values |
| `vcol rm t.vcol -w "id = 7"` | deletes rows |
| `--keep`, `--keep-days 30` | keeps the old values |
| `--yes` | does not ask |

## Convert

| | |
|---|---|
| `vcol import a.csv t.vcol` | also `.jsonl`, `.xlsx`, dumps |
| `vcol export t.vcol a.xlsx` | also `.csv`, `.jsonl`, dumps with `--to` |
| `vcol archive d.vcol pack folder` | a folder as one file |
| `vcol pkg t.vcol` | data and all that belongs to it |

## Databases

| | |
|---|---|
| `vcol init shop.vcol` | a new database |
| `vcol backup shop.vcol copy.vcol` | a copy while others work |
| `vcol vacuum shop.vcol` | gives free space back |
| `vcol programs shop.vcol --approve` | lets its programs run here |

## Safety

| | |
|---|---|
| `vcol verify t.vcol` | every checksum |
| `vcol repair t.vcol --protect 10 --fix` | adds repair bytes |
| `vcol keygen me` | keys for signatures; `--pq` for seals and the network |
| `vcol sign t.vcol -k me.key`, `vcol check t.vcol -k me.pub` | signs, checks |
| `vcol seal t.vcol t.vcolx --hide` | encrypts |

## Versions

| | |
|---|---|
| `vcol log t.vcol`, `vcol restore t.vcol 1` | versions in the file |
| `vcol ver t.vcol init` | versions beside the file |
| `vcol ver t.vcol branch dev` | a branch |
| `vcol ver t.vcol commit dev -m ".."` | a version |
| `vcol ver t.vcol merge dev --into main` | merges |
| `vcol cat t.vcol@dev~1` | reads any of them |

---

[Back to the overview](README.md)
