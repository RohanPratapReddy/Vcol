# Java

The Java binding.

> **Status:** draft for version 0.0.0. The programs on this page were run on Linux; the installation commands were not.

## Install

Java 17 or newer, Maven, a C compiler, and the [installed library](../getting-started/installation.md#building-from-source). From the folder of the repository:

```bash
cd vcol/src/backend/porting/java
mvn install
```

Then in your `pom.xml`:

```xml
<dependency>
  <groupId>io.github.rohanpratapreddy</groupId>
  <artifactId>vcol</artifactId>
  <version>0.0.0</version>
</dependency>
```

The package is not on Maven Central. `mvn install` puts it into the local store of this computer.

## First program

```java
import java.util.Map;
import vcol.*;

public class First {
    public static void main(String[] args) {
        Vcol.write("sales.vcol",
            Column.of("id", 1L, 2L, 3L),
            Column.text("product", "tea", "coffee", null),
            Column.of("price", 3.5, 5.25, 4.0));

        try (Table t = Table.open("sales.vcol")) {
            System.out.println(t.rows() + " rows, " + t.names());
            Map<String, Column> c = t.read("product", "price");
            for (int r = 0; r < t.rows(); r++)
                System.out.println(c.get("product").getString(r) + " " + c.get("price").getDouble(r));
            long[] rows = t.filter(Filter.ge("price", 4.0));
            System.out.println(rows.length);       // 2
            for (Scan.Batch b : t.scan("id"))      // a table larger than the memory
                System.out.println(b.columns().get("id").rows());
        }
        Vcol.append("sales.vcol", null, Column.of("id", 4L), Column.text("product", "milk"), Column.of("price", 1.2));
        Vcol.deleteRows("sales.vcol", new WriteOptions().keepDays(30), 0);     // for 30 days this can be undone
    }
}
```

`Column.values()` gives the whole column as an array of Java, such as `double[]`, without an object for each value.

## Closing

`Table`, `Scan`, `Value`, `Writer`, `Database`, `Keys` and `Archive` are `AutoCloseable`: use them in `try (..)`. The collector does not close them. A `Writer` that is closed without `finish()` drops what is not written yet.

## Exceptions

Errors are a `VcolException`, which need not be declared. `code()` says what it was:

```java
try {
    Table.open("missing.vcol");
} catch (VcolException e) {
    System.out.println(e.code() + " " + e.getMessage());
}
```

`isBusy()`: somebody else has the lock, try again. `isConflict()`: another writer changed the same rows, begin the transaction again. Key commands throw a `KeyException`.

A file from somebody else is opened with `Table.openSafe`, never with `open`; see [safe files](../getting-started/concepts.md#safe-files).

## Databases

```java
try (Database db = Database.open("shop.vcol", new Database.Options().create())) {
    db.exec("CREATE TABLE products (id serial PRIMARY KEY, name text, price numeric(10,2))");
    db.exec("INSERT INTO products (name, price) VALUES (?, ?)", "tea", new java.math.BigDecimal("3.50"));
    for (Object[] row : db.exec("SELECT name, price FROM products WHERE price < ?", 4).rows())
        System.out.println(row[0] + " " + row[1]);         // tea 3.50
    long n = db.transaction(false, d -> d.exec("UPDATE products SET price = price + 1").changed());
    System.out.println(n);                                 // 1
}
```

Values belong behind the command, never into its text. `transaction` commits when the function returns and rolls back when it throws; `true` takes the lock of the writers at once. Large answers come row by row from `query`. `doc` takes document commands, `keys` key commands.

## Threads

Several threads may use one `Table` or `Database`; their calls take turns. A thread that wants to read at the same time opens its own. A transaction belongs to the `Database`, so each one needs a `Database` of its own.

Work can go to the threads of the library, as a `CompletableFuture`:

```java
System.out.println(Workers.start("count", Map.of("path", "sales.vcol")).join());
System.out.println(Workers.submit(() -> 6 * 7, null).join());
```

## Native library

The jar holds the native half for the system and the processor on which it was built, and only for those. It looks for it in this order:

1. the file that `-Dvcol.library=PATH` names,
2. the one in the jar,
3. `vcoljni` in `java.library.path`.

It needs `libvcol` as well; if that is not in a usual folder, set `LD_LIBRARY_PATH`. Newer versions of Java warn about native code; `--enable-native-access=ALL-UNNAMED` says that you want it.

---

[Back to the overview](README.md)
