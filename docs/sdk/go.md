# Go

The Go module.

> **Status:** draft for version 0.0.0. The programs on this page were run on Linux; the installation commands were not.

## Install

Go 1.24 or newer, a C compiler, and the [installed library](../getting-started/installation.md#building-from-source). There is no release to download yet, so `go.mod` points to a copy of the repository:

```bash
go mod edit -require=github.com/RohanPratapReddy/Vcol/go@v0.0.0
go mod edit -replace=github.com/RohanPratapReddy/Vcol/go=/path/to/Vcol/go
```

## First program

```go
package main

import (
	"fmt"
	"io"
	"log"

	vcol "github.com/RohanPratapReddy/Vcol/go"
)

func run() error {
	w, err := vcol.NewWriter("sales.vcol", vcol.WriterOptions{})
	if err != nil {
		return err
	}
	err = w.Write([]vcol.Column{
		{Name: "id", Ints: []int64{1, 2, 3}},
		{Name: "product", Bytes: [][]byte{[]byte("tea"), []byte("coffee"), nil}, Valid: []bool{true, true, false}},
		{Name: "price", Floats: []float64{3.5, 5.25, 4}},
	})
	if err != nil {
		w.Abort()
		return err
	}
	if _, err = w.Finish(); err != nil { // the file appears now
		return err
	}

	t, err := vcol.Open("sales.vcol")
	if err != nil {
		return err
	}
	defer t.Close()
	fmt.Println(t.Rows(), t.ColNames()) // 3 [id product price]
	price, _ := t.FindCol("price")
	rows, err := t.Find(price, []byte("4"), []byte("6")) // from .. to, as text
	fmt.Println(rows, err)                               // [1 2] <nil>

	s, err := t.Scan(vcol.ScanOptions{BatchRows: 65536})
	if err != nil {
		return err
	}
	defer s.Close()
	for {
		cols, err := s.Next()
		if err == io.EOF { // after the last batch
			return nil
		}
		if err != nil {
			return err
		}
		fmt.Println(cols[0].Name, cols[0].Ints)
	}
}

func main() {
	vcol.Main(func() {
		if err := run(); err != nil {
			log.Print(err)
		}
	})
}
```

A `Column` holds its values in one of three fields: `Ints` (whole numbers, booleans, dates in the unit of the column, decimals without the point), `Floats`, or `Bytes` (texts and files, and every other type as JSON). `Valid` is nil when nothing is null.

## Closing

`Table`, `Scan`, `Value`, `Db`, `Keys` and `Archive` have `Close`. Go's collector does not close them for you. A `Writer` ends with `Finish` or `Abort`.

Go does not tell a library that the program ends. So put the program into `vcol.Main(run)`, as above, and leave early with `vcol.Exit(code)` instead of `os.Exit`: then tasks that wait are done, and old values leave the files.

## Errors

Every call that can fail returns an `error`. Those of database calls are a `*vcol.DbError`:

```go
_, err := vcol.OpenDb("missing.vcol", vcol.DbOptions{})
var e *vcol.DbError
if errors.As(err, &e) {
	fmt.Println(e.Code, e.Busy(), e.Conflict()) // -2 false false
}
```

`Busy`: somebody else has the lock, try again. `Conflict`: another writer changed the same rows, begin the transaction again. All codes: [errors](../reference/errors.md).

A file from somebody else is opened with `vcol.OpenSafe`, never with `Open`; see [safe files](../getting-started/concepts.md#safe-files).

## Databases

```go
db, err := vcol.OpenDb("shop.vcol", vcol.DbOptions{Create: true})
if err != nil {
	return err
}
defer db.Close()
ctx := context.Background()
if _, err = db.Exec(ctx, "CREATE TABLE products (id serial PRIMARY KEY, name text, price numeric(10,2))"); err != nil {
	return err
}
if _, err = db.Exec(ctx, "INSERT INTO products (name, price) VALUES ($1, $2)", "tea", vcol.Decimal("3.50")); err != nil {
	return err
}
r, err := db.Exec(ctx, "SELECT name, price FROM products WHERE price < $1", 4)
if err != nil {
	return err
}
defer r.Close()
for r.Next() {
	fmt.Println(r.Row()...) // tea 3.50
}
if err = r.Err(); err != nil {
	return err
}

if err = db.Begin(false); err != nil { // true: takes the writers' lock now
	return err
}
if _, err = db.Exec(ctx, "DELETE FROM products"); err != nil {
	db.Rollback()
	return err
}
if err = db.Rollback(); err != nil { // or db.Commit()
	return err
}
```

Values belong behind the command, never into its text. A context that ends stops the command. `db.Doc` takes document commands, `db.Keys` key commands.

## File systems

Folders and files inside one file; see the [guide](../guides/file-systems.md).

```go
if err := vcol.MakeFileSystem("docs.vcol", nil); err != nil {
	return err
}
fs, err := vcol.OpenFileSystem("docs.vcol", nil)
if err != nil {
	return err
}
defer fs.Close()
if err = fs.Folder("/notes", nil); err != nil {
	return err
}
if err = fs.Put("/notes/a.txt", []byte("hello")); err != nil {
	return err
}
b, err := fs.Read("/notes/a.txt")
fmt.Println(string(b), err) // hello <nil>
```

## Goroutines

A `Db` can be used by several goroutines, which take turns. A transaction belongs to the `Db`, so give each goroutine that has one a `Db` of its own.

Work can also go to the threads of the library:

```go
task, err := vcol.Work("count", map[string]any{"path": "sales.vcol"})
if err != nil {
	return err
}
answer, err := task.Wait(context.Background())
fmt.Println(string(answer), err)
```

## Building with cgo

The module needs cgo (`CGO_ENABLED=1`, which is usual) and finds the library with `pkg-config`. For a library in a folder of its own:

```bash
export PKG_CONFIG_PATH=/opt/vcol/lib/pkgconfig      # to build
export LD_LIBRARY_PATH=/opt/vcol/lib                # to run (macOS: DYLD_LIBRARY_PATH)
```

---

[Back to the overview](README.md)
