package vcol

import (
	"bytes"
	"context"
	"encoding/json"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func TestYearRoundtrip(t *testing.T) {
	for _, y := range []int32{-500, 1970, 2000, 2024, 2026} {
		code := YearEncode(y)
		dy, _, bce := YearDecode(code)
		if dy != y {
			t.Fatalf("YearDecode(YearEncode(%d)) = %d", y, dy)
		}
		if bce != (y < 0) {
			t.Fatalf("YearDecode(%d) bce=%v", y, bce)
		}
	}
}

func TestOpenSafe(t *testing.T) {
	good := filepath.Join("..", ".dmp", "build", "safe_files", "good-300-0.vcol")
	if _, err := os.Stat(good); err == nil {
		tbl, by, err := OpenSafe(good)
		if err != nil || by != "" || tbl.Rows() != 300 {
			t.Fatalf("OpenSafe: %v, signed by %q", err, by)
		}
		tbl.Close()
		x, secret := filepath.Join(t.TempDir(), "x.vcolx"), []byte("0123456789abcdef0123456789abcdef")
		if err := Seal(good, x, secret); err != nil {
			t.Fatal(err)
		}
		for _, parts := range []bool{false, true} {
			tbl, _, _, err := OpenSafeWith(x, SafeOptions{Secret: secret, Parts: parts})
			if err != nil || tbl.Rows() != 300 {
				t.Fatalf("OpenSafeWith: %v", err)
			}
			tbl.Close()
		}
		if tbl, err := OpenSealed(x, secret); err != nil || tbl.Rows() != 300 {
			t.Fatalf("OpenSealed: %v", err)
		} else {
			tbl.Close()
		}
		if _, err := OpenSealed(x, make([]byte, 32)); err == nil {
			t.Fatal("another secret")
		}
	}
	bad := filepath.Join(t.TempDir(), "bad.vcol")
	if err := os.WriteFile(bad, []byte("not a file"), 0o644); err != nil {
		t.Fatal(err)
	}
	if _, _, err := OpenSafe(bad); err == nil || strings.Contains(err.Error(), "built without") {
		t.Fatalf("a bad file: %v", err)
	}
}

func TestOpenConformanceVector(t *testing.T) {
	p := filepath.Join("..", ".dmp", "conformance", "numeric.vcol")
	if _, err := os.Stat(p); err != nil {
		t.Skip("conformance vector not present")
	}
	tbl, err := Open(p)
	if err != nil {
		t.Fatalf("Open(%s): %v", p, err)
	}
	defer tbl.Close()
	if tbl.Rows() == 0 || tbl.NumCols() == 0 {
		t.Fatalf("unexpected empty table: rows=%d cols=%d", tbl.Rows(), tbl.NumCols())
	}
	if len(tbl.ColNames()) != int(tbl.NumCols()) {
		t.Fatalf("col names length mismatch")
	}
	if err := tbl.Verify(); err != nil {
		t.Fatalf("Verify: %v", err)
	}
	if Version() != "0.0.0" {
		t.Fatalf("Version() = %q", Version())
	}
	if Capabilities()&CapZstd == 0 || Capabilities()&CapArrowC == 0 {
		t.Fatalf("unexpected capabilities: %#x", Capabilities())
	}
	st, err := tbl.Stats()
	if err != nil {
		t.Fatalf("Stats: %v", err)
	}
	if st.Rows != tbl.Rows() || st.NumCols != tbl.NumCols() {
		t.Fatalf("Stats mismatch: %+v", st)
	}
	ci, err := tbl.ColInfo(0)
	if err != nil || ci.Name == "" {
		t.Fatalf("ColInfo(0): %+v %v", ci, err)
	}
	rows, err := tbl.Filter(nil, true)
	if err != nil || uint64(len(rows)) != tbl.Rows() {
		t.Fatalf("Filter(nil): len=%d err=%v", len(rows), err)
	}
}

func TestVersions(t *testing.T) {
	b, err := os.ReadFile(filepath.Join("..", ".dmp", "conformance", "numeric.vcol"))
	if err != nil {
		t.Skip("conformance vector not present")
	}
	p := filepath.Join(t.TempDir(), "v.vcol")
	if err := os.WriteFile(p, b, 0o644); err != nil {
		t.Fatal(err)
	}
	rows := func(v uint64) uint64 {
		h, err := OpenAt(p, v)
		if err != nil {
			t.Fatalf("OpenAt(%d): %v", v, err)
		}
		defer h.Close()
		return h.Rows()
	}
	n := rows(0)
	if v, err := DeleteRowsWith(p, []uint64{0}, Change{Versioned: true, Label: "first"}); err != nil || v != 1 {
		t.Fatalf("DeleteRowsWith: %d %v", v, err)
	}
	if rows(0) != n-1 || rows(1) != n {
		t.Fatalf("rows now %d, at version 1 %d, expected %d and %d", rows(0), rows(1), n-1, n)
	}
	if err := VersionsPack(p, 0); err != nil {
		t.Fatal(err)
	}
	if v, err := Versions(p); err != nil || len(v) != 1 || v[0].Label != "first" {
		t.Fatalf("Versions: %+v %v", v, err)
	}
	if _, err := Restore(p, 1, "", Change{}); err != nil || rows(0) != n {
		t.Fatalf("Restore: %v, %d rows", err, rows(0))
	}
}

func TestStreams(t *testing.T) {
	p := filepath.Join(t.TempDir(), "s.vcol")
	w, err := NewWriter(p, WriterOptions{BatchRows: 100})
	if err != nil {
		t.Fatal(err)
	}
	for k := int64(0); k < 250; k += 10 {
		var ids []int64
		var names [][]byte
		var fl []float64
		var ok []bool
		for i := k; i < k+10; i++ {
			ids, names, fl, ok = append(ids, i-5), append(names, []byte(fmt.Sprint("n", i))), append(fl, float64(i)/4), append(ok, i%3 != 0)
		}
		if err := w.Write([]Column{{Name: "id", Ints: ids}, {Name: "f", Floats: fl, Valid: ok}, {Name: "b", Bytes: names, Files: true}}); err != nil {
			t.Fatal(err)
		}
	}
	big := bytes.Repeat([]byte("0123456789abcdef"), 40000)
	if err := w.WriteFrom(nil, []Column{{Name: "id", Ints: []int64{245}}, {Name: "f", Floats: []float64{1}}, {Name: "b", Bytes: [][]byte{nil}, Files: true}}, 2, bytes.NewReader(big)); err != nil {
		t.Fatal(err)
	}
	if n, err := w.Finish(); n != 251 || err != nil {
		t.Fatalf("Finish: %d %v", n, err)
	}
	w.Abort()
	h, err := Open(p)
	if err != nil {
		t.Fatal(err)
	}
	defer h.Close()
	s, err := h.Scan(ScanOptions{BatchRows: 40, Filter: []Pred{{Col: 0, Op: OpGe, Val: []byte("95")}}})
	if err != nil {
		t.Fatal(err)
	}
	next := int64(95)
	for {
		b, err := s.Next()
		if err == io.EOF {
			break
		}
		if err != nil {
			t.Fatal(err)
		}
		for r, row := range s.Rows() {
			if b[0].Ints[r] != next || row != uint64(next+5) || (next < 245 && (string(b[2].Bytes[r]) != fmt.Sprint("n", row) || b[1].Valid[r] != (row%3 != 0))) {
				t.Fatalf("row %d: %d", row, b[0].Ints[r])
			}
			next++
		}
	}
	s.Close()
	if next != 246 {
		t.Fatalf("scan ended at %d", next)
	}
	v, err := h.OpenValue(2, 250)
	if err != nil {
		t.Fatal(err)
	}
	if got, err := io.ReadAll(v); err != nil || !bytes.Equal(got, big) {
		t.Fatalf("value: %d bytes, %v", len(got), err)
	}
	if at, _ := v.Seek(-3, io.SeekEnd); at != int64(len(big))-3 {
		t.Fatal("seek")
	}
	v.Close()
	d, err := NewWriter(p, WriterOptions{Mode: Delete, Change: Change{Versioned: true, Label: "fewer"}})
	if err != nil {
		t.Fatal(err)
	}
	if err := d.WriteRows([]uint64{0, 1, 0}, nil); err != nil {
		t.Fatal(err)
	}
	if n, err := d.Finish(); n != 2 || err != nil {
		t.Fatalf("delete: %d %v", n, err)
	}
	if v, err := Versions(p); err != nil || len(v) != 1 || v[0].Label != "fewer" {
		t.Fatalf("Versions: %+v %v", v, err)
	}
}

func TestManyOperations(t *testing.T) {
	p := filepath.Join(t.TempDir(), "m.vcol")
	w, err := NewWriter(p, WriterOptions{})
	if err != nil {
		t.Fatal(err)
	}
	row := func(id int64, s string) []Column {
		return []Column{{Name: "id", Ints: []int64{id}}, {Name: "s", Bytes: [][]byte{[]byte(s)}}}
	}
	for i := int64(0); i < 20; i++ {
		if err := w.Write(row(i, fmt.Sprint("s", i%4))); err != nil {
			t.Fatal(err)
		}
	}
	if _, err := w.Finish(); err != nil {
		t.Fatal(err)
	}
	v, err := Apply(p, []Op{
		{Mode: Update, Rows: []uint64{3, 4}, Cols: []Column{{Name: "s", Bytes: [][]byte{[]byte("x"), []byte("y")}}}},
		{Mode: Append, Cols: row(100, "new")},
		{Mode: Delete, Rows: []uint64{4, 0}},
		{Mode: Upsert, Key: "id", Cols: row(5, "five")},
	}, Change{Versioned: true})
	if err != nil || v != 1 {
		t.Fatalf("Apply: %d %v", v, err)
	}
	if _, err := Apply(p, []Op{{Mode: Delete, Rows: []uint64{0}}, {Mode: Delete, Rows: []uint64{500}}}, Change{}); err == nil {
		t.Fatal("a row that is not there was accepted")
	}
	h, err := Open(p)
	if err != nil {
		t.Fatal(err)
	}
	defer h.Close()
	c, err := h.ReadRanges(nil, []Range{{17, 2}, {0, 3}})
	if err != nil || fmt.Sprint(c[0].Ints) != "[100 5 1 2 3]" || string(bytes.Join(c[1].Bytes, []byte(" "))) != "new five s1 s2 x" {
		t.Fatalf("ReadRanges: %v %v", c, err)
	}
	r, err := h.FindMany(1, Column{Name: "s", Bytes: [][]byte{[]byte("x"), []byte("none"), []byte("s1")}})
	if err != nil || fmt.Sprint(r) != "[[2] [] [0 6 10 14]]" {
		t.Fatalf("FindMany: %v %v", r, err)
	}
}

func writeIDs(t *testing.T, path string, mode WriteMode, ids ...int64) {
	t.Helper()
	w, err := NewWriter(path, WriterOptions{Mode: mode})
	if err != nil {
		t.Fatal(err)
	}
	if err := w.Write([]Column{{Name: "id", Ints: ids}}); err != nil {
		t.Fatal(err)
	}
	if _, err := w.Finish(); err != nil {
		t.Fatal(err)
	}
}

func readIDs(t *testing.T, path string) string {
	t.Helper()
	tbl, err := Open(path)
	if err != nil {
		t.Fatal(err)
	}
	defer tbl.Close()
	c, err := tbl.ReadRanges([]uint32{0}, []Range{{0, tbl.Rows()}})
	if err != nil {
		t.Fatal(err)
	}
	return fmt.Sprint(c[0].Ints)
}

func TestArchive(t *testing.T) {
	d := t.TempDir()
	in, p := filepath.Join(d, "in"), filepath.Join(d, "a.vcola")
	if err := os.MkdirAll(filepath.Join(in, "sub"), 0o755); err != nil {
		t.Fatal(err)
	}
	for name, b := range map[string][]byte{"a.txt": []byte("first line\nneedle here\n"), "sub/b.bin": bytes.Repeat([]byte{7}, 100000)} {
		if err := os.WriteFile(filepath.Join(in, name), b, 0o644); err != nil {
			t.Fatal(err)
		}
	}
	if r, err := PackArchive(in, p, nil); err != nil || r.Files != 2 || len(r.Notes) != 0 {
		t.Fatalf("PackArchive: %+v %v", r, err)
	}
	if !IsArchive(p) || IsArchive(filepath.Join(in, "a.txt")) {
		t.Fatal("IsArchive")
	}
	a, err := OpenArchive(p, true, nil)
	if err != nil {
		t.Fatal(err)
	}
	defer a.Close()
	if b, err := a.Read("a.txt"); err != nil || string(b) != "first line\nneedle here\n" {
		t.Fatalf("Read: %q %v", b, err)
	}
	if b, err := a.ReadAt("sub/b.bin", 99998, 10); err != nil || !bytes.Equal(b, []byte{7, 7}) {
		t.Fatalf("ReadAt: %v %v", b, err)
	}
	if h, err := a.Grep("needle", nil); err != nil || len(h) != 1 || h[0].Line != 2 {
		t.Fatalf("Grep: %+v %v", h, err)
	}
	if _, err := a.Put("new.txt", []byte("new"), nil); err != nil {
		t.Fatal(err)
	}
	stop := fmt.Errorf("stop")
	if err := a.Change(func() error { _, _ = a.Put("never.txt", []byte("x"), nil); return stop }); err != stop {
		t.Fatalf("Change: %v", err)
	}
	if _, err := a.Stat("never.txt"); err == nil {
		t.Fatal("a file that was rolled back is there")
	}
	if err := a.Move("new.txt", "sub/moved.txt"); err != nil {
		t.Fatal(err)
	}
	if _, err := a.Remove("a.txt"); err != nil {
		t.Fatal(err)
	}
	if r, err := a.Test(); err != nil || len(r.Notes) != 0 {
		t.Fatalf("Test: %+v %v", r, err)
	}
	out := filepath.Join(d, "out")
	if _, err := a.Unpack(out, nil); err != nil {
		t.Fatal(err)
	}
	if b, err := os.ReadFile(filepath.Join(out, "sub", "moved.txt")); err != nil || string(b) != "new" {
		t.Fatalf("unpacked: %q %v", b, err)
	}
	if _, err := os.Stat(filepath.Join(out, "a.txt")); err == nil {
		t.Fatal("a removed file was unpacked")
	}
}

func TestVersionTree(t *testing.T) {
	p := filepath.Join(t.TempDir(), "v.vcol")
	writeIDs(t, p, New, 1, 2, 3)
	if VersionsExist(p) {
		t.Fatal("versions before InitVersions")
	}
	v, err := InitVersions(p, map[string]any{"author": "test"})
	if err != nil || !VersionsExist(p) {
		t.Fatal(err)
	}
	if err := v.Branch("dev", nil); err != nil {
		t.Fatal(err)
	}
	work, err := v.Work("dev")
	if err != nil {
		t.Fatal(err)
	}
	writeIDs(t, work, Append, 4)
	if r, err := v.Commit("a row more", map[string]any{"branch": "dev"}); err != nil || r["changed"] != true {
		t.Fatalf("Commit: %v %v", r, err)
	}
	if a, b := readIDs(t, p+"@dev"), readIDs(t, p); a != "[1 2 3 4]" || b != "[1 2 3]" {
		t.Fatalf("dev %s, the file %s", a, b)
	}
	if r, err := v.Merge("dev", "main", nil); err != nil || r.Waits {
		t.Fatalf("Merge: %+v %v", r, err)
	}
	if a := readIDs(t, p+"@main"); a != "[1 2 3 4]" {
		t.Fatalf("merged: %s", a)
	}
	if b, err := v.Branches(); err != nil || len(b) != 2 {
		t.Fatalf("Branches: %v %v", b, err)
	}
	if _, err := v.Show("no-such-name"); err == nil {
		t.Fatal("an unknown version")
	}
}

func TestFileSystem(t *testing.T) {
	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
	defer cancel()
	p := filepath.Join(t.TempDir(), "disk.vcol")
	if err := MakeFileSystem(p, nil); err != nil {
		t.Fatal(err)
	}
	f, err := OpenFileSystem(p, nil)
	if err != nil {
		t.Fatal(err)
	}
	for _, err := range []error{f.Folder("/notes", nil), f.KeepVersions(5), f.Put("/notes/a.txt", []byte("hello")), f.Put("/notes/a.txt", []byte("hello again")), f.Put("/notes/none", nil),
		f.WriteAt("/notes/a.txt", 0, []byte("H")), f.Link("/notes/way", "a.txt"), f.Move("/notes/none", "/notes/empty", false)} {
		if err != nil {
			t.Fatal(err)
		}
	}
	if b, err := f.Read("/notes/a.txt"); err != nil || string(b) != "Hello again" {
		t.Fatalf("Read: %q, %v", b, err)
	}
	if b, err := f.ReadAt("/notes/a.txt", 6, 3); err != nil || string(b) != "aga" {
		t.Fatalf("ReadAt: %q, %v", b, err)
	}
	if l, err := f.List("/notes", nil); err != nil || len(l) != 3 || l[0].Name != "a.txt" || l[0].Size != 11 || l[2].Kind != "link" {
		t.Fatalf("List: %+v, %v", l, err)
	}
	if e, err := f.Stat("/notes/empty"); err != nil || e.Kind != "file" || e.Size != 0 {
		t.Fatalf("Stat: %+v, %v", e, err)
	}
	if l, err := f.Versions("/notes/a.txt"); err != nil || len(l) == 0 {
		t.Fatalf("Versions: %+v, %v", l, err)
	} else if b, err := f.ReadVersion("/notes/a.txt", l[len(l)-1].No); err != nil || !strings.HasPrefix(strings.ToLower(string(b)), "hello") {
		t.Fatalf("ReadVersion: %q, %v", b, err)
	}
	if b, err := f.Code(map[string]any{"do": "tools"}); err != nil || !strings.Contains(string(b), `"name":"clang++"`) {
		t.Fatal(string(b), err)
	}
	if b, err := f.Git(map[string]any{"do": "state"}); err != nil || !strings.Contains(string(b), `"name":"Git"`) {
		t.Fatalf("Git: %s, %v", b, err)
	}
	if _, err := f.Git(map[string]any{"do": "log", "folder": "/notes"}); err == nil {
		t.Fatal("a history where there is none")
	}
	if err := f.Remove("/notes/way", false); err != nil {
		t.Fatal(err)
	}
	if err := f.Close(); err != nil {
		t.Fatal(err)
	}
	if _, err := f.Read("/notes/a.txt"); err == nil {
		t.Fatal("a closed file system was read")
	}
	b, err := View(ctx, map[string]any{"do": "open", "path": p, "place": "notes/a.txt", "kind": "text"})
	var o struct{ View uint64 }
	if err != nil || json.Unmarshal(b, &o) != nil || o.View == 0 {
		t.Fatalf("View open: %s, %v", b, err)
	}
	if _, err := View(ctx, map[string]any{"do": "close", "view": o.View}); err != nil {
		t.Fatal(err)
	}
	if b, err := Search(ctx, map[string]any{"do": "find", "pattern": "b+", "on": "a\nabbbc\n"}); err != nil || !strings.Contains(string(b), `"line":2`) {
		t.Fatal(string(b), err)
	}
	if b, err := Folder(ctx, map[string]any{"do": "name", "values": map[string]any{"day": "2026-12-30"}}); err != nil || !strings.Contains(string(b), "day=2026-12-30") {
		t.Fatalf("Folder: %s, %v", b, err)
	}
	if _, err := Far(ctx, map[string]any{"do": "close", "far": 99}); err == nil || !strings.Contains(err.Error(), "no far") {
		t.Fatalf("Far: %v", err)
	}
	if b, err := Users(ctx, map[string]any{"do": "place"}); err != nil || !strings.Contains(string(b), "exists") {
		t.Fatalf("Users: %s, %v", b, err)
	}
	if b, err := Office(ctx, map[string]any{"do": "state"}); err != nil || !strings.Contains(string(b), "LibreOffice") {
		t.Fatalf("Office: %s, %v", b, err)
	}
	if b, err := Ffmpeg(ctx, map[string]any{"do": "state"}); err != nil || !strings.Contains(string(b), "FFmpeg") {
		t.Fatalf("Ffmpeg: %s, %v", b, err)
	}
}

func TestWork(t *testing.T) {
	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
	defer cancel()
	p := filepath.Join(t.TempDir(), "w.vcol")
	ran := false
	k, err := WorkFunc(p, func() error { ran = true; return nil })
	if err != nil {
		t.Fatal(err)
	}
	if _, err := k.Wait(ctx); err != nil || !ran {
		t.Fatalf("WorkFunc: ran %v, %v", ran, err)
	}
	if b, err := Blocks(ctx, "", map[string]any{"do": "catalog"}); err != nil || !strings.Contains(string(b), "\"XLOOKUP\"") {
		t.Fatalf("Blocks: %v", err)
	}
	if _, err := Excel(ctx, "sheets", map[string]any{"from": p}); err == nil {
		t.Fatal("the sheets of no workbook")
	}
	many := filepath.Join(t.TempDir(), "many.vcol")
	for _, name := range []string{"a", "A"} {
		if _, err := Tables(ctx, "add", many, map[string]any{"table": name, "rows": []map[string]any{{"id": 1}, {"id": 2}}}); err != nil {
			t.Fatal(err)
		}
	}
	if b, err := Tables(ctx, "list", many, nil); err != nil || string(b) != `{"tables":[{"name":"a","id":0,"rows":2},{"name":"A","id":1,"rows":2}],"named":true}` {
		t.Fatalf("Tables: %s, %v", b, err)
	}
	if b, err := Dataset(ctx, many, map[string]any{"do": "save", "revision": 0, "objects": []any{map[string]any{"number": 0, "kind": "input", "name": "rate", "text": map[string]any{"value": 2}}}}); err != nil || !strings.Contains(string(b), `"numbers":[1]`) {
		t.Fatalf("Dataset save: %s, %v", b, err)
	}
	if b, err := Dataset(ctx, many, map[string]any{"do": "get", "number": 1}); err != nil || !strings.Contains(string(b), `"value":2`) {
		t.Fatalf("Dataset get: %s, %v", b, err)
	}
	if b, err := History(ctx, "on", many, map[string]any{"most": 300}); err != nil || !strings.Contains(string(b), `"index_bytes":2`) {
		t.Fatalf("History on: %s, %v", b, err)
	}
	if b, err := Config(ctx, many, map[string]any{"do": "check"}); err != nil || !strings.Contains(string(b), `"wrong":0`) {
		t.Fatalf("Config check: %s, %v", b, err)
	}
	box := many + ".pkg.vcol"
	if b, err := Package(ctx, map[string]any{"do": "pack", "what": []string{many}, "to": box}); err != nil {
		t.Fatalf("Package pack: %s, %v", b, err)
	}
	if b, err := Package(ctx, map[string]any{"do": "check", "path": box}); err != nil || !strings.Contains(string(b), `"wrong":0`) {
		t.Fatalf("Package check: %s, %v", b, err)
	}
	if b, err := Nested(ctx, map[string]any{"do": "info", "path": box}); err != nil || !strings.Contains(string(b), `"use":"package"`) {
		t.Fatalf("Nested info: %s, %v", b, err)
	}
	if b, err := History(ctx, "list", many, nil); err != nil || !strings.Contains(string(b), "switched on") {
		t.Fatalf("History list: %s, %v", b, err)
	}
	if b, err := History(ctx, "off", many, nil); err != nil || !strings.Contains(string(b), `"on":false,"exists":true`) {
		t.Fatalf("History off: %s, %v", b, err)
	}
	if one, err := Open(TableAddress(many, "main", "A")); err != nil || one.Rows() != 2 {
		t.Fatalf("a table of a file with two: %v", err)
	} else {
		one.Close()
	}
	set := filepath.Join(t.TempDir(), "s.ptn.lku")
	if _, err := Partitions(ctx, "write", set, map[string]any{"table": "t", "rows": []map[string]any{{"id": 1, "x": 0.5}, {"id": 2, "x": 1.5}, {"id": 3, "x": 2.5}}, "split": map[string]any{"rows": 2}}); err != nil {
		t.Fatal(err)
	}
	if b, err := Partitions(ctx, "read", set, map[string]any{"table": "t", "ids": []int{2, 0}}); err != nil || string(b) != `{"rows":3,"ids":[2,0],"data":[{"id":3,"x":2.5},{"id":1,"x":0.5}]}` {
		t.Fatalf("Partitions: %s, %v", b, err)
	}
	if _, err := Blocks(ctx, p, map[string]any{"do": "columns"}); err == nil {
		t.Fatal("blocks of a file that is not there")
	}
	if k, err := Work("no such task", nil); err == nil {
		if _, err = k.Wait(ctx); err == nil {
			t.Fatal("an unknown task ran")
		}
	}
	if n, err := WorkDrain(5 * time.Second); err != nil || n != 0 {
		t.Fatalf("WorkDrain: %d %v", n, err)
	}
}
