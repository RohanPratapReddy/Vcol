# Workers

Many tasks at once.

> **Status:** draft for version 0.0.0. The commands and the Python calls on this page were run on Linux.

The library can do whole tasks on threads of its own while your program goes on.

## Starting tasks

```python
task = vcol.work("append", "sales.vcol", rows=[{"id": 20, "product": "tea", "price": 3.0}])
```

```bash
vcol work tasks.jsonl
```

with one task in each line:

```text
{"op":"count","path":"items.vcol"}
{"op":"verify","path":"items.vcol"}
```

Reading, writing, SQL, import, export, backup, checks and packages are tasks. The list is on the page [workers in C](../reference/c-api/workers.md).

Tasks that change one file run one after the other, in the order in which they were started. All others run side by side.

## Tasks for everything around a file

These tasks take a `command` with a `do` in it. Python, JavaScript, Java, Go and Rust have a function of the same name for each. The words of every command are in `porting/tools/connect/connect.h` and `parts.h`.

| Task | What it does |
|---|---|
| `seal` | makes keys, seals, checks and unseals files |
| `users` | the file of users and sign-in at other services |
| `replica` | live copies of a database |
| `folder`, `tidy`, `files` | a folder as one table; files by age; checking, hashing or counting many files at once |
| `mount` | a file system in a `.vcol` as a folder of this computer |
| `nodes`, `graphs`, `machine` | parts of trees and graphs, other formats of them, steps of a state machine |
| `about` | columns, rules, personal data, comparing, notes, taking a change back, crash reports |
| `addon` | add-ons that are there already. Taking one in needs a person: `vcol addon` |
| `lease`, `channel` | locks that run out, and values passed between tasks |

```python
vcol.files("verify", "sales")                 # every file of a folder, several at a time
name = vcol.seals("open", "sealed.vcol", key="you.key")["name"]
```

What stays open, such as a mount or a live copy, has a number and ends with its `close` or `stop`, or with the program.

## Results

```text
{"task":1,"op":"count","over":true,"ok":true,"result":3}
```

Python and JavaScript give something that can be waited for with `await`, Java a `CompletableFuture`, Go and Rust a value with `Wait`. A failed task has `"ok":false`, a [code](../reference/errors.md) and a text.

## Stopping

A task that has not begun can be cancelled. One that runs is ended at the next safe place, and its change is then not made. When a program ends, tasks that were started are finished first.

## Limits of processor and memory

The library measures how many processors and how much memory it may use, also in a container, and starts only as many tasks as fit. When what waits has used up its memory, starting another one gives `busy`. `vcol work --state` shows the numbers, `--jobs` sets one.

---

[Back to the overview](README.md)
