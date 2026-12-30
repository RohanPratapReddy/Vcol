# Go

The most used calls.

> **Status:** draft for version 0.0.0. More: [Go](../sdk/go.md). The calls are those of its tested examples.

## Write

```go
w, err := vcol.NewWriter("t.vcol", vcol.WriterOptions{})
err = w.Write([]vcol.Column{{Name: "id", Ints: []int64{1, 2}}})
_, err = w.Finish()                      // or w.Abort()
```

## Read

```go
t, err := vcol.Open("t.vcol")
defer t.Close()
t.Rows(); t.ColNames()
c, _ := t.FindCol("price")
rows, err := t.Find(c, []byte("4"), []byte("6"))
s, err := t.Scan(vcol.ScanOptions{BatchRows: 65536})
cols, err := s.Next()                    // io.EOF after the last batch
```

## Database

```go
db, err := vcol.OpenDb("shop.vcol", vcol.DbOptions{Create: true})
defer db.Close()
r, err := db.Exec(ctx, "SELECT name FROM t WHERE id = $1", 1)
for r.Next() { r.Row() }
err = r.Err()
err = db.Begin(false); err = db.Commit()  // or db.Rollback()
```

## Errors

`errors.As(err, &e)` with `*vcol.DbError`: `e.Code`, `e.Busy()` (try again), `e.Conflict()` (begin again). Put the program into `vcol.Main`. Files from strangers: `vcol.OpenSafe`.

---

[Back to the overview](README.md)
