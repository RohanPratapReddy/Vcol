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

// Capability flags returned by Capabilities().
const (
	CapZstd       uint64 = C.W5_CAP_ZSTD
	CapLZMA       uint64 = C.W5_CAP_LZMA
	CapGSRVQ      uint64 = C.W5_CAP_GSRVQ
	CapDTR5       uint64 = C.W5_CAP_DTR5
	CapURL5       uint64 = C.W5_CAP_URL5
	CapFEC5       uint64 = C.W5_CAP_FEC5
	CapEd25519    uint64 = C.W5_CAP_ED25519
	CapAppendCols uint64 = C.W5_CAP_APPEND_COLS
	CapArrowC     uint64 = C.W5_CAP_ARROW_C
	CapVirtualIO  uint64 = C.W5_CAP_VIRTUAL_IO
	CapSIMDX86    uint64 = C.W5_CAP_SIMD_X86
)

// PredOp identifies a predicate comparison operator for Filter().
type PredOp uint8

const (
	OpEq        PredOp = C.W5_OP_EQ
	OpNe        PredOp = C.W5_OP_NE
	OpLt        PredOp = C.W5_OP_LT
	OpLe        PredOp = C.W5_OP_LE
	OpGt        PredOp = C.W5_OP_GT
	OpGe        PredOp = C.W5_OP_GE
	OpBetween   PredOp = C.W5_OP_BETWEEN
	OpIsNull    PredOp = C.W5_OP_IS_NULL
	OpIsNotNull PredOp = C.W5_OP_IS_NOT_NULL
	OpPrefix    PredOp = C.W5_OP_PREFIX
)

// Pred represents a single column predicate for Table.Filter().
type Pred struct {
	Col  uint32
	Op   PredOp
	Val  []byte
	Val2 []byte
}

// FileStats holds unified file statistics and integrity status.
type FileStats struct {
	FileBytes    uint64
	LogicalBytes uint64
	Rows         uint64
	FECBytes     uint64
	NumCols      uint32
	NumSegments  uint32
	NumGroups    uint32
	IsContainer  bool
	HasFEC       bool
}

// ColInfo holds per-column metadata and index flags.
type ColInfo struct {
	Name        string
	DType       uint32
	GroupID     uint32
	NumSegments uint32
	Width       uint64
	Nulls       uint64
	HasHashDir  bool
	HasTimeTree bool
}

// Version returns the libvcol version string.
func Version() string {
	return C.GoString(C.w5_version())
}

// Capabilities returns the runtime feature bitmask.
func Capabilities() uint64 {
	return uint64(C.w5_capabilities())
}

// Stats returns unified statistics for the open table.
func (t *Table) Stats() (*FileStats, error) {
	var raw C.W5FileStats
	var errBuf [256]C.char
	if C.w5set_stats(t.ptr, &raw, &errBuf[0], C.size_t(len(errBuf))) != 0 {
		return nil, errFromBuf(&errBuf)
	}
	return &FileStats{
		FileBytes:    uint64(raw.file_bytes),
		LogicalBytes: uint64(raw.logical_bytes),
		Rows:         uint64(raw.rows),
		FECBytes:     uint64(raw.fec_bytes),
		NumCols:      uint32(raw.ncols),
		NumSegments:  uint32(raw.nsegments),
		NumGroups:    uint32(raw.ngroups),
		IsContainer:  raw.is_container != 0,
		HasFEC:       raw.has_fec != 0,
	}, nil
}

// ColInfo returns metadata and index info for column col.
func (t *Table) ColInfo(col uint32) (*ColInfo, error) {
	var raw C.W5ColInfo
	if C.w5set_col_info(t.ptr, C.uint32_t(col), &raw) != 0 {
		return nil, errors.New("column index out of range")
	}
	return &ColInfo{
		Name:        C.GoStringN((*C.char)(unsafe.Pointer(raw.name)), C.int(raw.name_len)),
		DType:       uint32(raw.dtype),
		GroupID:     uint32(raw.group_id),
		NumSegments: uint32(raw.nsegments),
		Width:       uint64(raw.width),
		Nulls:       uint64(raw.nulls),
		HasHashDir:  raw.has_hashdir != 0,
		HasTimeTree: raw.has_timetree != 0,
	}, nil
}

// Filter evaluates compound predicates across columns inside C and returns matching row IDs.
func (t *Table) Filter(preds []Pred, matchAll bool) ([]uint64, error) {
	var rawPtr *C.W5Pred
	var raw []C.W5Pred
	if len(preds) > 0 {
		raw = make([]C.W5Pred, len(preds))
		for i, p := range preds {
			raw[i].col = C.uint32_t(p.Col)
			raw[i].op = C.uint8_t(p.Op)
			if len(p.Val) > 0 {
				raw[i].val = (*C.uint8_t)(unsafe.Pointer(&p.Val[0]))
				raw[i].val_len = C.uint64_t(len(p.Val))
			}
			if len(p.Val2) > 0 {
				raw[i].val2 = (*C.uint8_t)(unsafe.Pointer(&p.Val2[0]))
				raw[i].val2_len = C.uint64_t(len(p.Val2))
			}
		}
		rawPtr = &raw[0]
	}
	ma := C.int(0)
	if matchAll {
		ma = 1
	}
	var rowsPtr *C.uint64_t
	var n C.uint64_t
	var errBuf [256]C.char
	rc := C.w5set_filter(t.ptr, rawPtr, C.uint32_t(len(preds)), ma, &rowsPtr, &n, &errBuf[0], C.size_t(len(errBuf)))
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

// DeleteRows atomically deletes sparse row IDs from path.
func DeleteRows(path string, rowIDs []uint64) error {
	if len(rowIDs) == 0 {
		return nil
	}
	cp := C.CString(path)
	defer C.free(unsafe.Pointer(cp))
	var errBuf [256]C.char
	rc := C.w5_delete_rows(cp, (*C.uint64_t)(unsafe.Pointer(&rowIDs[0])), C.uint64_t(len(rowIDs)), nil, &errBuf[0], C.size_t(len(errBuf)))
	if rc != 0 {
		return errFromBuf(&errBuf)
	}
	return nil
}
