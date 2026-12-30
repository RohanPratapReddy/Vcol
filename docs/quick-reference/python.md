# Python

The most used calls.

> **Status:** draft for version 0.0.0. More: [Python](../sdk/python.md). The calls are those of its tested examples.

## Write

```python
from vcol import VColio, Db

VColio.create("t.vcol", {"id": [1, 2], "name": ["a", None]})
VColio.from_dataframe("t.vcol", df)
t = VColio("t.vcol")
t.append({"id": [3], "name": ["c"]})
t.upsert("id", {"id": [2], "name": ["b"]})
t.update_rows([0], {"name": ["z"]}, versioned=True)
t.delete_rows([1])
```

## Read

```python
with VColio("t.vcol") as t:
    t.read_dict(["name"], start=0, count=2)     # not more than there are
    t.filter([("id", ">", 1)])
    t.to_dataframe();  t.to_numpy("id")
    for batch in t.scan(["id"], batch_size=65536): ...
```

## Database

```python
with Db("shop.vcol", create=True) as db:
    db.exec("INSERT INTO t (name) VALUES (?)", ["tea"])
    rows = db.exec("SELECT * FROM t WHERE id = ?", [1])["rows"]
    db.begin();  db.commit()                      # or db.rollback()
    db.doc({"find": "notes"})
```

## Errors

`VcolError`; `e.code` -6: busy, try again; -12: conflict, begin again. Files from strangers: `vcol.open_safe(path)`.

---

[Back to the overview](README.md)
