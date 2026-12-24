package vcol

import (
	"bytes"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strings"
	"testing"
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
