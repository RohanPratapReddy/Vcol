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
