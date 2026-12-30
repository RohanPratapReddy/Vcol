# Your first table

Write a table, read it back and look at it, in five minutes.

> **Status:** draft for version 0.0.0. All examples of this page were run.

## Before you start

You need the program `vcol` ([Installation](installation.md)). The second half of each step shows the same in Python; the other languages are under [SDKs](../sdk/README.md).

## Write a file

Make a small CSV file and turn it into a table:

```bash
cat > sales.csv <<'EOF'
id,product,price,day
1,tea,3.50,2026-03-01
2,coffee,5.25,2026-03-01
3,juice,,2026-03-02
EOF
vcol import sales.csv sales.vcol
```

`sales.vcol` is one file that holds the table, the types of its columns and its checksums. An empty cell became a null.

In Python, without a CSV file:

```python
from vcol import VColio

VColio.create("drinks.vcol", {
    "id": [1, 2, 3],
    "product": ["tea", "coffee", "juice"],
    "price": [3.5, 5.25, None],
})
```

## Read it

```bash
vcol cat sales.vcol                              # all rows
vcol cat sales.vcol -w "price > 4"               # only some
vcol cut sales.vcol -c product,price             # only some columns
```

Only the columns and the parts of the file that a command needs are read.

```python
with VColio("drinks.vcol") as t:
    print(len(t), t.columns())
    print(t.read_dict(["product", "price"]))
    print(t.find("product", "tea"))              # the numbers of the rows, from 0
```

## Look at it with `vcol`

```bash
vcol schema sales.vcol       # columns and their types
vcol stat sales.vcol         # sizes, rows, what is in the file
vcol verify sales.vcol       # compares every checksum
```

Change it, and look again:

```bash
printf 'id,product,price,day\n4,milk,1.20,2026-03-02\n' > more.csv
vcol append sales.vcol more.csv
vcol set sales.vcol price=2.80 -w "id = 3"
vcol cat sales.vcol
```

The file was not written anew for that: a change is added behind what is there, and it is either there as a whole or not at all.

`vcol help` lists all commands, `vcol help cat` explains one.

## Next steps

- [Your first database](first-database.md): many tables in one file, with SQL.
- [Concepts](concepts.md): the few ideas behind all this.
- [Commands of `vcol`](../reference/cli/README.md) and [SDKs](../sdk/README.md).

---

[Back to the overview](README.md)
