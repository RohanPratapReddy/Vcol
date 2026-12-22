package vcol

/*
#cgo pkg-config: vcol
#include <stdlib.h>
#include <vcol.h>
*/
import "C"
import (
	"errors"
	"unsafe"
)

// Table wraps an open .vcol v5 file or container handle.
type Table struct {
	ptr *C.W5Many
}

func errFromBuf(buf *[256]C.char) error {
	s := C.GoString(&buf[0])
	if s == "" {
		return errors.New("vcol error")
	}
	return errors.New(s)
}

// Open opens a .vcol file or container with the default reader profile (2).
func Open(path string) (*Table, error) {
	return OpenWithProfile(path, 2)
}

// OpenWithProfile opens a .vcol file or container with the specified profile (0, 1, or 2).
func OpenWithProfile(path string, profile int) (*Table, error) {
	cp := C.CString(path)
	defer C.free(unsafe.Pointer(cp))
	var errBuf [256]C.char
	p := C.w5set_open(cp, C.int(profile), &errBuf[0], C.size_t(len(errBuf)))
	if p == nil {
		return nil, errFromBuf(&errBuf)
	}
	return &Table{ptr: p}, nil
}

// Close releases the underlying handle. Safe to call multiple times.
func (t *Table) Close() {
	if t != nil && t.ptr != nil {
		C.w5set_close(t.ptr)
		t.ptr = nil
	}
}

// Rows returns the total row count.
func (t *Table) Rows() uint64 {
	return uint64(C.w5set_rows(t.ptr))
}

// NumCols returns the number of columns.
func (t *Table) NumCols() uint32 {
	return uint32(C.w5set_ncols(t.ptr))
}

// ColName returns the name of column col.
func (t *Table) ColName(col uint32) string {
	var l C.uint32_t
	p := C.w5set_col_name(t.ptr, C.uint32_t(col), &l)
	if p == nil {
		return ""
	}
	return C.GoStringN((*C.char)(unsafe.Pointer(p)), C.int(l))
}

// ColNames returns all column names in schema order.
func (t *Table) ColNames() []string {
	n := t.NumCols()
	names := make([]string, n)
	for i := uint32(0); i < n; i++ {
		names[i] = t.ColName(i)
	}
	return names
}

// Verify checks all digests, padding, tables, chunks, and models.
func (t *Table) Verify() error {
	var errBuf [256]C.char
	if C.w5set_verify(t.ptr, &errBuf[0], C.size_t(len(errBuf))) != 0 {
		return errFromBuf(&errBuf)
	}
	return nil
}

// Find returns matching row indices for column col in [low, high].
func (t *Table) Find(col uint32, low, high []byte) ([]uint64, error) {
	var lp, hp *C.uint8_t
	if len(low) > 0 {
		lp = (*C.uint8_t)(unsafe.Pointer(&low[0]))
	}
	if len(high) > 0 {
		hp = (*C.uint8_t)(unsafe.Pointer(&high[0]))
	}
	var rowsPtr *C.uint64_t
	var n C.uint64_t
	var errBuf [256]C.char
	rc := C.w5set_find(
		t.ptr, C.uint32_t(col),
		lp, C.uint64_t(len(low)),
		hp, C.uint64_t(len(high)),
		&rowsPtr, &n,
		&errBuf[0], C.size_t(len(errBuf)),
	)
	if rc != 0 {
		return nil, errFromBuf(&errBuf)
	}
	if rowsPtr == nil || n == 0 {
		if rowsPtr != nil {
			C.free(unsafe.Pointer(rowsPtr))
		}
		return nil, nil
	}
	defer C.free(unsafe.Pointer(rowsPtr))
	src := unsafe.Slice((*uint64)(unsafe.Pointer(rowsPtr)), int(n))
	out := make([]uint64, len(src))
	copy(out, src)
	return out, nil
}

// DocFind runs predicate pushdown on a JSON/YAML document path.
func (t *Table) DocFind(col uint32, jsonPath string, low, high []byte) ([]uint64, error) {
	cjp := C.CString(jsonPath)
	defer C.free(unsafe.Pointer(cjp))
	var lp, hp *C.uint8_t
	if len(low) > 0 {
		lp = (*C.uint8_t)(unsafe.Pointer(&low[0]))
	}
	if len(high) > 0 {
		hp = (*C.uint8_t)(unsafe.Pointer(&high[0]))
	}
	var rowsPtr *C.uint64_t
	var n C.uint64_t
	var errBuf [256]C.char
	rc := C.w5set_doc_find(
		t.ptr, C.uint32_t(col), cjp,
		lp, C.uint64_t(len(low)),
		hp, C.uint64_t(len(high)),
		&rowsPtr, &n,
		&errBuf[0], C.size_t(len(errBuf)),
	)
	if rc != 0 {
		return nil, errFromBuf(&errBuf)
	}
	if rowsPtr == nil || n == 0 {
		if rowsPtr != nil {
			C.free(unsafe.Pointer(rowsPtr))
		}
		return nil, nil
	}
	defer C.free(unsafe.Pointer(rowsPtr))
	src := unsafe.Slice((*uint64)(unsafe.Pointer(rowsPtr)), int(n))
	out := make([]uint64, len(src))
	copy(out, src)
	return out, nil
}

// FECAdd appends FEC5 Reed-Solomon parity shards to path.
func FECAdd(path string, fecPct uint8) error {
	cp := C.CString(path)
	defer C.free(unsafe.Pointer(cp))
	var errBuf [256]C.char
	if C.w5_fec_add(cp, C.uint8_t(fecPct), &errBuf[0], C.size_t(len(errBuf))) != 0 {
		return errFromBuf(&errBuf)
	}
	return nil
}

// FECVerify checks FEC5 parity shards and returns the count of bad shards.
func FECVerify(path string) (uint32, error) {
	cp := C.CString(path)
	defer C.free(unsafe.Pointer(cp))
	var bad C.uint32_t
	var errBuf [256]C.char
	if C.w5_fec_verify(cp, &bad, &errBuf[0], C.size_t(len(errBuf))) != 0 {
		return 0, errFromBuf(&errBuf)
	}
	return uint32(bad), nil
}

// FECRepair verifies or repairs FEC5 shards in path and returns repaired shard count.
func FECRepair(path string, fix bool) (uint32, error) {
	cp := C.CString(path)
	defer C.free(unsafe.Pointer(cp))
	var repaired C.uint32_t
	var fixInt C.int
	if fix {
		fixInt = 1
	}
	var errBuf [256]C.char
	if C.w5_fec_repair(cp, fixInt, &repaired, &errBuf[0], C.size_t(len(errBuf))) != 0 {
		return 0, errFromBuf(&errBuf)
	}
	return uint32(repaired), nil
}

// YearEncode encodes a year into the DTR5 16-bit representation.
func YearEncode(year int32) uint16 {
	return uint16(C.w5_year_encode(C.int32_t(year)))
}

// YearDecode decodes a DTR5 16-bit year into (year, isLeap, isBCE).
func YearDecode(code uint16) (int32, bool, bool) {
	var isLeap, isBCE C.int
	y := C.w5_year_decode(C.uint16_t(code), &isLeap, &isBCE)
	return int32(y), isLeap != 0, isBCE != 0
}
