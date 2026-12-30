# Programs and rights

Triggers, procedures and grants.

> **Status:** draft for version 0.0.0. The forms on this page were run with the program of this version on Linux.

Procedures, triggers, scripts and rights are kept in a file of their own beside the data, with the ending [`.qvcol`](../../formats/qvcol.md). **Nothing in it runs before it was approved on this computer.** What you write yourself is approved by writing it. See [Programs](../../guides/programs.md).

## Procedures

```sql
CREATE FUNCTION gross(net numeric) RETURNS numeric AS BEGIN
  RETURN net * 1.2;
END;

CREATE PROCEDURE raise_prices(percent int) AS BEGIN
  UPDATE items SET price = price * (100 + percent) / 100;
END;

SELECT gross(price) FROM items;
CALL raise_prices(5);
```

- A function gives a value, a procedure does something.
- A script is a list of commands with a name: `CREATE SCRIPT tidy AS 'DELETE FROM log WHERE ..'`, `RUN tidy`.
- A program ends after 50 million steps and 32 calls inside each other.
- `SHOW PROGRAMS`, `SHOW CREATE PROCEDURE raise_prices`, `DROP PROCEDURE raise_prices`.

## Triggers

```sql
CREATE TRIGGER no_free_items BEFORE INSERT ON items
FOR EACH ROW WHEN (NEW.price = 0)
BEGIN
  RAISE EXCEPTION 'an item needs a price';
END;
```

- `BEFORE` or `AFTER`; `INSERT`, `UPDATE` or `DELETE`; `NEW` is the row afterwards, `OLD` the one before.
- An error in a trigger refuses the whole command.
- `ALTER TRIGGER no_free_items DISABLE`, `ENABLE`, `RENAME TO ..`; `SHOW TRIGGERS`.

## Roles

```sql
CREATE ROLE readers;
CREATE USER ana PASSWORD 'a long one';
GRANT readers TO ana;
SHOW USERS;
```

Passwords are kept as salted hashes. `SET RIGHTS passwords` makes the login necessary.

> These rights are kept by the programs of Vcol. Whoever can read the file with another program can read all of it. To keep a file secret, [seal](../../guides/security.md#seals) it or use the rights of the system.

## Grants

```sql
GRANT SELECT, INSERT ON items TO readers;
REVOKE INSERT ON items FROM readers;
SHOW GRANTS;
```

`SELECT`, `INSERT`, `UPDATE`, `DELETE` and `ALL`, on tables, for users and roles.

---

[Back to the overview](README.md)
