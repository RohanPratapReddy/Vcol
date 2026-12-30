# Java

The most used calls.

> **Status:** draft for version 0.0.0. More: [Java](../sdk/java.md). The calls are those of its tested examples.

## Write

```java
Vcol.write("t.vcol", Column.of("id", 1L, 2L), Column.text("name", "a", null));
Vcol.append("t.vcol", null, Column.of("id", 3L), Column.text("name", "c"));
Vcol.deleteRows("t.vcol", new WriteOptions().keepDays(30), 0);
```

## Read

```java
try (Table t = Table.open("t.vcol")) {
    t.rows();  t.names();
    Map<String, Column> c = t.read("name");
    long[] rows = t.filter(Filter.ge("id", 2));
    for (Scan.Batch b : t.scan("id")) b.columns();
}
```

## Database

```java
try (Database db = Database.open("shop.vcol", new Database.Options().create())) {
    db.exec("INSERT INTO t (name) VALUES (?)", "tea");
    for (Object[] row : db.exec("SELECT * FROM t WHERE id = ?", 1).rows()) { }
    db.transaction(false, d -> d.exec("UPDATE t SET name = 'x'").changed());
}
```

## Errors

`VcolException`: `code()`, `isBusy()` (try again), `isConflict()` (begin again). Files from strangers: `Table.openSafe`.

---

[Back to the overview](README.md)
