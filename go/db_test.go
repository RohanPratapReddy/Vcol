package vcol

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"path/filepath"
	"reflect"
	"strings"
	"sync"
	"testing"
	"time"
)

func testDb(t *testing.T) (*Db, string) {
	t.Helper()
	p := filepath.Join(t.TempDir(), "d.vcol")
	d, err := OpenDb(p, DbOptions{Create: true})
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { d.Close() })
	return d, p
}
func must[T any](t *testing.T) func(v T, err error) T {
	return func(v T, err error) T {
		t.Helper()
		if err != nil {
			t.Fatal(err)
		}
		return v
	}
}

func TestDbSQL(t *testing.T) {
	d, p := testDb(t)
	ctx := context.Background()
	ex := func(q string, a ...any) *Result { t.Helper(); return must[*Result](t)(d.Exec(ctx, q, a...)) }
	ex("CREATE TABLE t (id serial PRIMARY KEY, name text, price numeric(10,2), ok boolean, f double precision, day date, raw bytea, doc json)")
	r := ex("INSERT INTO t (name, price, ok, f, day, raw, doc) VALUES ($1,$2,$3,$4,$5,$6,$7), (NULL,NULL,NULL,NULL,NULL,NULL,NULL)",
		"ü\n'x", Decimal("12.50"), true, 0.1, Date("2026-12-24"), []byte{0, 255, 1}, json.RawMessage(`{"a":[1,2]}`))
	if r.Changed != 2 || r.LastID != 2 {
		t.Fatalf("changed %d, last id %d", r.Changed, r.LastID)
	}
	rows := must[[][]any](t)(ex("SELECT * FROM t ORDER BY id").All())
	want := []any{int64(1), "ü\n'x", Decimal("12.50"), true, 0.1, Date("2026-12-24"), []byte{0, 255, 1}, json.RawMessage(`{"a":[1,2]}`)}
	if len(rows) != 2 || !reflect.DeepEqual(rows[0], want) || rows[1][1] != nil {
		t.Fatalf("got %#v", rows)
	}
	if err := d.Begin(false); err != nil {
		t.Fatal(err)
	}
	ex("DELETE FROM t")
	if err := d.Rollback(); err != nil {
		t.Fatal(err)
	}
	if n := must[[][]any](t)(ex("SELECT count(*) FROM t").All()); n[0][0] != int64(2) {
		t.Fatalf("after the rollback: %v", n)
	}
	_, err := d.Exec(ctx, "INSERT INTO t (id) VALUES (1)")
	var e *DbError
	if !errors.As(err, &e) || e.Code >= 0 {
		t.Fatalf("a key twice: %v", err)
	}
	if _, err = d.Exec(ctx, "SELECT 1\x00"); err == nil {
		t.Fatal("a zero byte in the text")
	}
	ex("CREATE TABLE big (n bigint)")
	ex("INSERT INTO big WITH RECURSIVE s(n) AS (SELECT 1 UNION ALL SELECT n + 1 FROM s WHERE n < 10000) SELECT n FROM s")
	r, sum := ex("SELECT n FROM big ORDER BY n"), int64(0) // more than one batch
	for r.Next() {
		sum += r.Row()[0].(int64)
	}
	if r.Err() != nil || r.Rows != 10000 || sum != 50005000 {
		t.Fatalf("rows %d, sum %d, %v", r.Rows, sum, r.Err())
	}
	short, stop := context.WithTimeout(ctx, 50*time.Millisecond)
	defer stop()
	began := time.Now()
	if _, err = d.Exec(short, "SELECT count(*) FROM big a, big b, big c WHERE a.n + b.n = c.n * 2 + 1"); !errors.Is(err, context.DeadlineExceeded) || time.Since(began) > 10*time.Second {
		t.Fatalf("a command that was ended: %v after %v", err, time.Since(began))
	}
	ex("SELECT 1") // the flag is down again
	if j, err := d.LookAtProgram("SELECT 1; SELECT x FROM nowhere"); err != nil || !strings.Contains(string(j), `"missing":[{"kind":"table","name":"nowhere"`) {
		t.Fatal(string(j), err)
	}
	if j, err := d.SetProgram("CREATE FUNCTION f() RETURNS int BEGIN RETURN 1; END", `{"name":"g"}`); err != nil || !strings.Contains(string(j), "FUNCTION g()") {
		t.Fatal(string(j), err)
	}
	if j, err := d.ProgramChanges(); err != nil || !strings.Contains(string(j), `"objects":[]`) {
		t.Fatal(string(j), err)
	}
	if j, err := d.ProgramUses("table", "t"); err != nil || !strings.Contains(string(j), `"uses":[]`) {
		t.Fatal(string(j), err)
	}
	if _, err := d.Texts(`{"do":"save","text":"SELECT 7; SELECT 8"}`); err != nil {
		t.Fatal(err)
	}
	if b, err := d.Texts(`{"do":"run"}`); err != nil || !strings.Contains(string(b), `"ok":true,"done":2`) {
		t.Fatalf("a text: %s %v", b, err)
	}
	if _, err := d.Texts(`{"do":"drop"}`); err != nil {
		t.Fatal(err)
	}
	if b, err := d.Sheet(`{"do":"list"}`); err != nil || !strings.Contains(string(b), `"sheets":[]`) {
		t.Fatal(string(b), err)
	}
	if d.AlterProgram(`{"kind":"function","name":"f","to":"g"}`, -1) == nil || d.ImportPrograms("SELECT 1", -1) == nil || d.ChangeRights("GRANT select ON * TO nobody", -1) == nil {
		t.Fatal("a change of nothing")
	}
	if err := d.BeginTrial(); err != nil {
		t.Fatal(err)
	}
	if j, err := d.EndTrial(); err != nil || string(j) != `{"not_done":[]}` {
		t.Fatal(string(j), err)
	}
	if j, err := d.Step(`{"do":"start","text":"SELECT 7","ms":5000}`); err != nil || !strings.Contains(string(j), `"rows":[[7]]`) {
		t.Fatal(string(j), err)
	}
	if j, err := d.CheckProgram("CREATE FUNCTION f() RETURNS int BEGIN RETURN 1; END"); err != nil || !strings.Contains(string(j), `"ok":true`) {
		t.Fatal(string(j), err)
	}
	if j, err := d.Programs(true); err != nil || !strings.Contains(string(j), `"objects":[]`) {
		t.Fatal(string(j), err)
	}
	if d.ApprovePrograms("00") == nil || d.DropProgram("function", "f") == nil || d.Login("a", "b") == nil || d.Logout() != nil {
		t.Fatal("programs and users")
	}
	if n, _, err := d.Verify(); n != 0 || err != nil {
		t.Fatal(n, err)
	}
	if err := d.ToPlain("t", p+".plain.vcol"); err != nil {
		t.Fatal(err)
	}
	tb := must[*Table](t)(Open(p + ".plain.vcol"))
	defer tb.Close()
	if tb.Rows() != 2 {
		t.Fatal(tb.Rows())
	}
	if err := BackupDb(p, p+".copy.vcol"); err != nil {
		t.Fatal(err)
	}
	must[json.RawMessage](t)(ExportDump(p, p+".sql", ConvertOptions{Kind: "postgres"}))
	if rep := must[json.RawMessage](t)(ImportDump(p+".sql", p+".again.vcol", ConvertOptions{Target: "x"})); !json.Valid(rep) {
		t.Fatalf("report %s", rep)
	}
	if _, err = ImportDump(p+".sql", p+".no.vcol", ConvertOptions{Kind: "oracle"}); err == nil || !strings.Contains(err.Error(), "oracle") {
		t.Fatal(err)
	}
}

func TestDbDoc(t *testing.T) {
	d, _ := testDb(t)
	run := func(c string) string {
		t.Helper()
		return string(must[json.RawMessage](t)(d.Doc(context.Background(), []byte(c))))
	}
	run(`{"insert":"o","documents":[{"_id":1,"a":"x"},{"_id":2,"a":"y"}]}`)
	if s := run(`{"find":"o","filter":{"a":"y"}}`); !json.Valid([]byte(s)) || !strings.Contains(s, `"y"`) || strings.Contains(s, `"x"`) {
		t.Fatal(s)
	}
	if b, err := d.Doc(context.Background(), []byte(`{"nothing":1}`)); err == nil || !strings.Contains(string(b), "errmsg") {
		t.Fatalf("%s %v", b, err)
	}
}

func TestDbKeys(t *testing.T) {
	for _, mode := range []KeySync{KeysEach, KeysAlways, KeysEverySec, KeysNo} {
		t.Run(fmt.Sprint(mode), func(t *testing.T) {
			d, p := testDb(t)
			r := must[*Keys](t)(d.Keys(mode, 0))
			if _, err := d.Tables(); err == nil {
				t.Fatal("the Db is not free")
			}
			a, b := must[*KeyConn](t)(r.Conn()), must[*KeyConn](t)(r.Conn())
			any1 := must[any](t)
			if v := any1(a.Do("SET", "k", []byte{0, 255})); v != "OK" {
				t.Fatal(v)
			}
			if v := any1(b.Do("GET", "k")); !reflect.DeepEqual(v, []byte{0, 255}) {
				t.Fatal(v)
			}
			if _, err := b.Do("LPUSH", "k", 1); !strings.HasPrefix(fmt.Sprint(err), "WRONGTYPE") {
				t.Fatal(err)
			}
			any1(b.Do("SUBSCRIBE", "c", "d"))
			any1(a.Do("PUBLISH", "c", "hello"))
			any1(b.Receive(context.Background(), time.Second)) // the answer for d
			if v := any1(b.Receive(context.Background(), time.Second)); fmt.Sprintf("%s", v) != "[message c hello]" {
				t.Fatalf("%s", v)
			}
			c := must[*KeyConn](t)(r.Conn())
			var wg sync.WaitGroup
			wg.Add(1)
			go func() {
				defer wg.Done()
				if v, err := c.Do("BLPOP", "l", 10); err != nil || fmt.Sprintf("%s", v) != "[l 7]" {
					t.Errorf("%s %v", v, err)
				}
				began := time.Now()
				c.Do("BLPOP", "never", 0) // Close ends it
				if time.Since(began) > 20*time.Second {
					t.Error("Close did not end a command that waits")
				}
			}()
			time.Sleep(30 * time.Millisecond)
			any1(a.Do("RPUSH", "l", 7))
			time.Sleep(100 * time.Millisecond)
			if err := r.Close(); err != nil {
				t.Fatal(err)
			}
			wg.Wait()
			if _, err := a.Do("PING"); err == nil {
				t.Fatal("a session after Close")
			}
			if err := d.Close(); err != nil {
				t.Fatal(err)
			}
			d2 := must[*Db](t)(OpenDb(p, DbOptions{}))
			defer d2.Close()
			c2 := must[*KeyConn](t)(must[*Keys](t)(d2.Keys(KeysEach, 0)).Conn())
			if v := any1(c2.Do("STRLEN", "k")); v != int64(2) {
				t.Fatal(v)
			}
		})
	}
}
