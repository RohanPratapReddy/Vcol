package vcol

import (
	"os"
	"path/filepath"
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
}
