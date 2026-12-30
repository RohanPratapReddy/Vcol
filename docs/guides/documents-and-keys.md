# Documents and key-value data

The document and key-value sides of a database.

> **Status:** draft for version 0.0.0. The commands on this page were run on Linux.

The same database file takes documents, with commands like those of MongoDB, and keys with values, with commands like those of Redis. It is a language of Vcol: drivers of those databases cannot connect.

## Collections

```bash
vcol init shop.vcol
vcol doc shop.vcol 'db.users.insertMany([{name: "Ana", age: 41, tags: ["a"]}, {name: "Bo", age: 25}])'
```

A collection is made by the first document. Every document gets an `_id` if it has none. A document can have 16 MiB.

## Queries

```bash
vcol doc shop.vcol 'db.users.find({age: {$gt: 30}})'
vcol doc shop.vcol 'db.users.aggregate([{$group: {_id: null, n: {$sum: 1}, mean: {$avg: "$age"}}}])'
```

```text
{"_id":{"$oid":"6b357a35842d5095bc009109"},"name":"Ana","age":41,"tags":["a"]}
{"_id":null,"n":2,"mean":33.5}
```

## Updates

```bash
vcol doc shop.vcol 'db.users.updateOne({name: "Bo"}, {$set: {age: 26}, $push: {tags: "b"}})'
vcol doc shop.vcol 'db.users.deleteOne({name: "Ana"})'
```

## Key-value commands

```text
$ vcol key shop.vcol SET greeting hello
OK
$ vcol key shop.vcol GET greeting
hello
$ vcol key shop.vcol INCR visits
1
$ vcol key shop.vcol EXPIRE greeting 60
1
$ vcol key shop.vcol ZADD scores 3 ana 1 bo
2
$ vcol key shop.vcol ZRANGE scores 0 -1
bo
ana
```

There are texts, numbers, hashes, lists, sets, sorted sets and times to live. While key commands are open in a program, that program has the file for itself; the shell command opens and closes it each time.

## Mixing them with SQL

A collection is a table with the columns `_id` and `doc`:

```bash
vcol sql shop.vcol "SELECT doc->>'name' AS name FROM users WHERE (doc->>'age')::int > 30"
```

Keys lie in a database of their own, `db0`. The reference is under [`vcol doc`](../reference/cli/query.md#vcol-doc) and [`vcol key`](../reference/cli/query.md#vcol-key).

---

[Back to the overview](README.md)
