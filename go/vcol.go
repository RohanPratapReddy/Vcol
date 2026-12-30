package vcol

/*
#cgo pkg-config: vcol
#include <stdlib.h>
#include <vcol.h>
*/
import "C"
import (
	"errors"
	"fmt"
	"io"
	"strings"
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

// TableAddress is the path under which Open and all functions for files find a table of a file with several: a plain file (database "main") or a database file.
func TableAddress(path, database, table string) string {
	p, d, t := C.CString(path), C.CString(database), C.CString(table)
	defer C.free(unsafe.Pointer(p))
	defer C.free(unsafe.Pointer(d))
	defer C.free(unsafe.Pointer(t))
	a := C.vdb_address(p, d, t)
	defer C.free(unsafe.Pointer(a))
	return C.GoString(a)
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

// FindCol is the number of a column, also of one part of a struct, a complex number or a fraction: "place.x", "z.re", "price.num". Such a number is not below NumCols; it can be read,
// searched and filtered by like a column.
func (t *Table) FindCol(name string) (uint32, bool) {
	c := C.CString(name)
	defer C.free(unsafe.Pointer(c))
	k := C.w5set_find_col(t.ptr, (*C.uint8_t)(unsafe.Pointer(c)), C.uint32_t(len(name)))
	if k < 0 {
		return 0, false
	}
	return uint32(k), true
}

// Form is what a struct, enum, bytes, complex numbers or fractions consist of, as JSON; "": another type.
func (t *Table) Form(col uint32) string {
	p := C.w5set_form(t.ptr, C.uint32_t(col))
	if p == nil {
		return ""
	}
	defer C.free(unsafe.Pointer(p))
	return C.GoString(p)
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

// Change says how a change is made. The zero value is permanent: old values are not kept.
type Change struct {
	Versioned  bool   // keep a version of the table as it was before this change
	Scope      string // a scope saved in the file: which of the touched cells the version keeps
	Label      string // a text stored with the version
	KeepDays   uint32 // for so many days what the change deletes or replaces can be got back: a version that ends by itself
	PurgeLater bool   // old values that no version keeps can never be read, but their bytes may stay until the file is left alone, the program ends or the next fold
	PurgeNow   bool   // they are gone from the file when the call returns. With neither: when the file was left alone for a while. os.Exit does not wait for that: the next change does it
	NewNames   bool   // new rows may bring names behind those an enum has
	// Of a new file: what may be done with it, a name such as "readonly" or "append-only", or letters of rwacduvp; and that it never keeps versions of its own.
	Permissions      string
	NoVersionsInside bool
	Lepton           bool // JPEG files in columns of images are stored a fifth smaller and come back byte for byte, but reading takes longer
}

func (c Change) more(w *C.W5Write) error {
	C.w5_change_days(w, C.uint32_t(c.KeepDays))
	if c.Lepton {
		C.w5_change_lepton(w, 1)
	}
	var names, inner C.int
	if c.NewNames {
		names = 1
	}
	if c.NoVersionsInside {
		inner = 1
	}
	p := optText(c.Permissions)
	defer C.free(unsafe.Pointer(p))
	var e [256]C.char
	if C.w5_change_more(w, names, p, inner, &e[0], C.size_t(len(e))) != 0 {
		return errFromBuf(&e)
	}
	return nil
}

func (c Change) purge() C.int {
	if c.PurgeLater {
		return 1
	}
	if c.PurgeNow {
		return 0
	}
	return 2
}

func optText(s string) *C.char {
	if s == "" {
		return nil
	}
	return C.CString(s)
}

// withOptions runs one change and returns the number of the version it made, 0 for none.
func withOptions(path string, c Change, f func(cp *C.char, w *C.W5Write, err *C.char, n C.size_t) C.int) (uint64, error) {
	cp, scope, label := C.CString(path), optText(c.Scope), optText(c.Label)
	made := (*C.uint64_t)(C.calloc(1, 8))
	defer func() {
		C.free(unsafe.Pointer(cp))
		C.free(unsafe.Pointer(scope))
		C.free(unsafe.Pointer(label))
		C.free(unsafe.Pointer(made))
	}()
	var versioned C.int
	purge := c.purge()
	if c.Versioned {
		versioned = 1
	}
	w := C.w5_change_options(versioned, scope, label, purge, made)
	defer C.free(unsafe.Pointer(w))
	if err := c.more(w); err != nil {
		return 0, err
	}
	var errBuf [256]C.char
	if f(cp, w, &errBuf[0], C.size_t(len(errBuf))) != 0 {
		return 0, errFromBuf(&errBuf)
	}
	return uint64(*made), nil
}

// DeleteRows atomically deletes sparse row IDs from path.
func DeleteRows(path string, rowIDs []uint64) error {
	_, err := DeleteRowsWith(path, rowIDs, Change{})
	return err
}

// DeleteRowsWith deletes rows and returns the number of the version it made, 0 for none.
func DeleteRowsWith(path string, rowIDs []uint64, c Change) (uint64, error) {
	if len(rowIDs) == 0 {
		return 0, nil
	}
	return withOptions(path, c, func(cp *C.char, w *C.W5Write, err *C.char, n C.size_t) C.int {
		return C.w5_delete_rows(cp, (*C.uint64_t)(unsafe.Pointer(&rowIDs[0])), C.uint64_t(len(rowIDs)), w, err, n)
	})
}

// DropColumns removes columns by name.
func DropColumns(path string, names []string, c Change) (uint64, error) {
	if len(names) == 0 {
		return 0, nil
	}
	arr := (**C.char)(C.calloc(C.size_t(len(names)), C.size_t(unsafe.Sizeof((*C.char)(nil)))))
	list := unsafe.Slice(arr, len(names))
	for k, n := range names {
		list[k] = C.CString(n)
	}
	defer func() {
		for _, p := range list {
			C.free(unsafe.Pointer(p))
		}
		C.free(unsafe.Pointer(arr))
	}()
	return withOptions(path, c, func(cp *C.char, w *C.W5Write, err *C.char, n C.size_t) C.int {
		return C.w5_drop_columns(cp, arr, C.uint32_t(len(names)), w, err, n)
	})
}

// Compact folds waiting changes in and writes the file again.
func Compact(path string) error {
	_, err := withOptions(path, Change{}, func(cp *C.char, w *C.W5Write, err *C.char, n C.size_t) C.int { return C.w5_compact(cp, w, err, n) })
	return err
}

// ChangesPending returns the number of change segments waiting for a fold and their bytes.
func ChangesPending(path string) (changes, bytes uint64, err error) {
	cp := C.CString(path)
	defer C.free(unsafe.Pointer(cp))
	var a, b C.uint64_t
	var errBuf [256]C.char
	if C.w5_changes_pending(cp, &a, &b, &errBuf[0], C.size_t(len(errBuf))) != 0 {
		return 0, 0, errFromBuf(&errBuf)
	}
	return uint64(a), uint64(b), nil
}

// VersionInfo describes a version: the table as it was right before change Version.
type VersionInfo struct {
	Version, Rows, Bytes uint64 // Rows: touched by the change
	Time                 int64  // milliseconds since 1970
	Pending              bool   // not folded yet
	What, Label, Scope   string
	Until                int64 // when it ends (Change.KeepDays), in milliseconds since 1970; 0: never
}

// Versions lists the versions of a file.
func Versions(path string) ([]VersionInfo, error) {
	cp := C.CString(path)
	defer C.free(unsafe.Pointer(cp))
	var p *C.W5VersionInfo
	var n C.uint32_t
	var errBuf [256]C.char
	if C.w5_versions(cp, &p, &n, &errBuf[0], C.size_t(len(errBuf))) != 0 {
		return nil, errFromBuf(&errBuf)
	}
	defer C.w5_versions_free(p, n)
	out := make([]VersionInfo, 0, int(n))
	for _, v := range unsafe.Slice(p, int(n)) {
		out = append(out, VersionInfo{uint64(v.version), uint64(v.rows), uint64(v.bytes), int64(v.time), v.pending != 0, C.GoString(v.what), C.GoString(v.label), C.GoString(v.scope), int64(v.until)})
	}
	return out, nil
}

// VersionsPack rewrites all history as small as possible; reading an old value undoes at most deep differences (0: 16).
func VersionsPack(path string, deep uint32) error {
	_, err := withOptions(path, Change{}, func(cp *C.char, w *C.W5Write, err *C.char, n C.size_t) C.int {
		return C.w5_versions_pack(cp, C.uint32_t(deep), w, err, n)
	})
	return err
}

// VersionsDrop removes versions below before, from the bytes too.
func VersionsDrop(path string, before uint64) error {
	_, err := withOptions(path, Change{}, func(cp *C.char, w *C.W5Write, err *C.char, n C.size_t) C.int {
		return C.w5_versions_drop(cp, C.uint64_t(before), w, err, n)
	})
	return err
}

// Diff says what differs between two versions (0: now), as JSON. scope may be empty.
func Diff(path string, from, to uint64, scope string) (string, error) {
	cp, sc := C.CString(path), optText(scope)
	defer C.free(unsafe.Pointer(cp))
	defer C.free(unsafe.Pointer(sc))
	var b C.WJBuf
	var errBuf [256]C.char
	rc := C.w5_diff(cp, C.uint64_t(from), C.uint64_t(to), sc, &b, &errBuf[0], C.size_t(len(errBuf)))
	defer C.free(unsafe.Pointer(b.p))
	if rc != 0 {
		return "", errFromBuf(&errBuf)
	}
	return string(C.GoBytes(unsafe.Pointer(b.p), C.int(b.n))), nil
}

// Scopes returns the scopes saved in a file, as JSON.
func Scopes(path string) (string, error) {
	cp := C.CString(path)
	defer C.free(unsafe.Pointer(cp))
	var b C.WJBuf
	var errBuf [256]C.char
	rc := C.w5_scopes(cp, &b, &errBuf[0], C.size_t(len(errBuf)))
	defer C.free(unsafe.Pointer(b.p))
	if rc != 0 {
		return "", errFromBuf(&errBuf)
	}
	return string(C.GoBytes(unsafe.Pointer(b.p), C.int(b.n))), nil
}

// Restore makes the table, or the cells of a saved scope, what it was right before change version.
func Restore(path string, version uint64, scope string, c Change) (uint64, error) {
	sc := optText(scope)
	defer C.free(unsafe.Pointer(sc))
	return withOptions(path, c, func(cp *C.char, w *C.W5Write, err *C.char, n C.size_t) C.int {
		return C.w5_restore(cp, C.uint64_t(version), sc, w, err, n)
	})
}

// BoxProgram names the program vcol of the same version. OpenSafe has it unpack files that are not in the safe class (compressed ones, tables with old versions,
// documents), in a process of its own that can do nothing but send bytes back (Linux); what comes back is checked like any other file. "": the one that VCOL_BOX in
// the environment names, or none: then such files are refused.
func BoxProgram(path string) {
	p := C.CString(path)
	defer C.free(unsafe.Pointer(p))
	C.vcol_box_program(p)
}

// OpenSafe opens a file from anyone (written with safe): the reader in Rust checks every byte and value of a private copy before
// C code sees it. keys are public key files, one of which must have signed it (path + ".sig"); none: a signature is not asked for.
// It also returns the fingerprint of the key that signed.
func OpenSafe(path string, keys ...string) (*Table, string, error) {
	t, by, _, err := OpenSafeWith(path, SafeOptions{Keys: keys})
	return t, by, err
}

// SafeOptions says how a file from others is opened.
type SafeOptions struct {
	Keys       []string // public key files, one of which must have signed the file: inside it (SignInside), or in path + ".sig"
	File       string   // the name that must be signed, inside; "": any
	MinVersion uint64   // the lowest signed version; 0: any
	Secret     []byte   // 32 bytes: the file is encrypted with them (Seal)
	Parts      bool     // a file with hashes is not read whole: every group of rows is checked when it is read
	NoNaN      bool

	SealKeys     []string // files NAME.pub or NAME.key, one of which must have sealed the file; a private one also opens what is encrypted for it
	SealPassword string   // the password of the seal, or that of the private keys; "": none
	NeedSeal     bool     // a file without a seal is refused
	MinSeal      uint64   // the lowest number of a seal that is taken; 0: any
	SealSet      string   // the lookup file (*.ptn.lku) of the sealed set that the file belongs to; "": it has a proof of its own
	// TrustSealed: whoever sealed the file is trusted with what is in it. Then other files than safe ones are taken too: tables with changes, tables of a database
	// or an archive. The reader in Rust compares every byte with the seal, but the readers in C decode it.
	TrustSealed bool
	SealedBy    *string // out, unless nil: the fingerprint of who has proven the seal, or "password", or ""
}

// OpenSafeWith is OpenSafe with options. It returns the table, the key that signed, and the names and values that the block inside signs.
func OpenSafeWith(path string, opt SafeOptions) (*Table, string, map[string]string, error) {
	var mem arena
	defer mem.free()
	o := (*C.W5SafeOpt)(mem.alloc(C.sizeof_W5SafeOpt)) // in C memory: it holds pointers to C memory
	if n := len(opt.Keys); n > 0 {
		list := (**C.char)(mem.alloc(n * int(unsafe.Sizeof(uintptr(0)))))
		for i, k := range opt.Keys {
			unsafe.Slice(list, n)[i] = mem.text(k)
		}
		o.keys, o.nkeys = list, C.uint32_t(n)
	}
	if opt.File != "" {
		o.file = mem.text(opt.File)
	}
	if opt.Secret != nil {
		s, err := mem.secret(opt.Secret)
		if err != nil {
			return nil, "", nil, err
		}
		o.secret = s
	}
	if n := len(opt.SealKeys); n > 0 {
		list := (**C.char)(mem.alloc(n * int(unsafe.Sizeof(uintptr(0)))))
		for i, k := range opt.SealKeys {
			unsafe.Slice(list, n)[i] = mem.text(k)
		}
		o.seal_keys, o.nseal_keys = list, C.uint32_t(n)
	}
	if opt.SealPassword != "" {
		o.seal_password = mem.text(opt.SealPassword)
	}
	if opt.SealSet != "" {
		o.seal_set = mem.text(opt.SealSet)
	}
	if opt.NeedSeal {
		o.need_seal = 1
	}
	if opt.TrustSealed {
		o.trust_sealed = 1
	}
	o.min_seal = C.uint64_t(opt.MinSeal)
	o.sealed_by = (*C.char)(mem.alloc(65))
	o.min_version = C.uint64_t(opt.MinVersion)
	if opt.Parts {
		o.parts = 1
	}
	if opt.NoNaN {
		o.no_nan = 1
	}
	o.attributes = (*C.char)(mem.alloc(4097))
	var errBuf [256]C.char
	var fp [65]C.char
	p := C.w5set_open_safe(mem.text(path), o, &fp[0], &errBuf[0], C.size_t(len(errBuf)))
	if p == nil {
		return nil, "", nil, errFromBuf(&errBuf)
	}
	if opt.SealedBy != nil {
		*opt.SealedBy = C.GoString(o.sealed_by)
	}
	signed := map[string]string{}
	for _, l := range strings.Split(C.GoString(o.attributes), "\n") {
		if k, v, ok := strings.Cut(l, "="); ok {
			signed[k] = v
		}
	}
	return &Table{ptr: p}, C.GoString(&fp[0]), signed, nil
}

func (a *arena) text(s string) *C.char {
	p := C.CString(s)
	a.p = append(a.p, unsafe.Pointer(p))
	return p
}
func (a *arena) secret(b []byte) (*C.uint8_t, error) {
	if len(b) != 32 {
		return nil, errors.New("vcol: a secret is 32 bytes")
	}
	return a.bytes(b), nil
}

// SignInside signs a safe file with a block behind it, and a name, a time ("now" or YYYY-MM-DDTHH:MM:SSZ) and a version (-1: none) with
// it; "" is not signed. It returns the fingerprint of the key.
func SignInside(path, privateKey, password, file, time string, version int64) (string, error) {
	var mem arena
	defer mem.free()
	opt := func(s string) *C.char {
		if s == "" {
			return nil
		}
		return mem.text(s)
	}
	var errBuf [256]C.char
	var fp [65]C.char
	if C.w5_sign_inside(mem.text(path), mem.text(privateKey), opt(password), opt(file), opt(time), C.int64_t(version), &fp[0], &errBuf[0], C.size_t(len(errBuf))) != 0 {
		return "", errFromBuf(&errBuf)
	}
	return C.GoString(&fp[0]), nil
}

// SignRemove takes the signatures inside a file off.
func SignRemove(path string) error {
	var mem arena
	defer mem.free()
	var errBuf [256]C.char
	if C.w5_sign_remove(mem.text(path), &errBuf[0], C.size_t(len(errBuf))) != 0 {
		return errFromBuf(&errBuf)
	}
	return nil
}

// Seal encrypts a file with 32 secret bytes. It hides the file; who made it is what a signature says.
func Seal(path, out string, secret []byte) error { return sealed(path, out, secret, true) }

// Unseal decrypts it again into a file.
func Unseal(path, out string, secret []byte) error { return sealed(path, out, secret, false) }

func sealed(path, out string, secret []byte, seal bool) error {
	var mem arena
	defer mem.free()
	s, err := mem.secret(secret)
	if err != nil {
		return err
	}
	var errBuf [256]C.char
	var rc C.int
	if seal {
		rc = C.w5_seal(mem.text(path), mem.text(out), s, &errBuf[0], C.size_t(len(errBuf)))
	} else {
		rc = C.w5_unseal(mem.text(path), mem.text(out), s, &errBuf[0], C.size_t(len(errBuf)))
	}
	if rc != 0 {
		return errFromBuf(&errBuf)
	}
	return nil
}

// OpenSealed opens an encrypted file of our own; nothing decrypted goes to the disk. For files from others: OpenSafeWith.
func OpenSealed(path string, secret []byte) (*Table, error) {
	var mem arena
	defer mem.free()
	s, err := mem.secret(secret)
	if err != nil {
		return nil, err
	}
	var errBuf [256]C.char
	p := C.w5set_open_sealed(mem.text(path), s, 2, &errBuf[0], C.size_t(len(errBuf)))
	if p == nil {
		return nil, errFromBuf(&errBuf)
	}
	return &Table{ptr: p}, nil
}

// OpenAt opens the table as it was right before change version (0: as it is now).
func OpenAt(path string, version uint64) (*Table, error) {
	cp := C.CString(path)
	defer C.free(unsafe.Pointer(cp))
	var errBuf [256]C.char
	p := C.w5set_open_at(cp, 2, C.uint64_t(version), &errBuf[0], C.size_t(len(errBuf)))
	if p == nil {
		return nil, errFromBuf(&errBuf)
	}
	return &Table{ptr: p}, nil
}

// Version returns the version this handle shows, 0 for the current table.
func (t *Table) Version() uint64 { return uint64(C.w5set_version(t.ptr)) }

// RowIDs returns the ids of rows: given once and kept while the row lives.
func (t *Table) RowIDs(start, count uint64) ([]uint64, error) {
	if start > t.Rows() || count > t.Rows()-start {
		return nil, errors.New("rows out of range")
	}
	if count == 0 {
		return nil, nil
	}
	out := make([]uint64, count)
	var errBuf [256]C.char
	if C.w5set_row_ids(t.ptr, C.uint64_t(start), C.uint64_t(count), (*C.uint64_t)(unsafe.Pointer(&out[0])), &errBuf[0], C.size_t(len(errBuf))) != 0 {
		return nil, errFromBuf(&errBuf)
	}
	return out, nil
}

// Column is one column of a batch. One of Ints, Floats and Bytes is set: Ints for whole numbers, bools, datetimes (in the unit of the column) and decimals (without the
// point), Bytes for texts, files and label names, and as JSON text for every other type. Valid is nil when no row is null.
type Column struct {
	Name   string
	Valid  []bool
	Ints   []int64
	Floats []float64
	Bytes  [][]byte
	Files  bool // writing: Bytes are image files, not texts; with Kind "vcol": whole Vcol files
	// Types with parts, and bytes: "struct", "enum", "complex", "fraction" or "bytes". Bytes holds the names of an enum and bytes as they are, and JSON for the others: {"x": 1.5}, {"re": 1, "im": -2}, "1/3".
	Kind string
	// What the type consists of, as JSON: {"fields":{"x":"f8","y":"f8"},"called":"Point"}, {"names":["open","paid"]}, {"of":"f8"}, {"size":16}. Reading gives it too.
	Form string
}

// ScanOptions says which rows and columns a scan reads. The zero value reads everything in batches of 65536 rows.
type ScanOptions struct {
	Cols                  []uint32
	Start, Count          uint64 // Count 0: to the last row
	BatchRows, BatchBytes uint64
	Filter                []Pred
	MatchAny              bool
	Threads               int
}

// Scan reads a table in batches. The table must stay open.
type Scan struct {
	ptr  *C.W5Scan
	t    *Table
	cols []uint32
	rows uint64
}

type arena struct {
	p    []unsafe.Pointer
	keep *C.W5Keep // what the library makes for columns with parts
}

func (a *arena) alloc(n int) unsafe.Pointer {
	p := C.calloc(1, C.size_t(n+8))
	a.p = append(a.p, p)
	return p
}
func (a *arena) bytes(b []byte) *C.uint8_t {
	p := a.alloc(len(b))
	copy(unsafe.Slice((*byte)(p), len(b)), b)
	return (*C.uint8_t)(p)
}

// formed turns the texts in in into a column of a type with parts.
func (a *arena) formed(in *C.W5In, kind, form string) error {
	if a.keep == nil {
		a.keep = (*C.W5Keep)(C.calloc(1, C.size_t(unsafe.Sizeof(C.W5Keep{}))))
	}
	t := (*C.W5In)(a.alloc(int(unsafe.Sizeof(C.W5In{}))))
	*t = *in
	t.kind = C.W5I_TEXT
	how := C.int(C.W5F_JSON)
	switch kind {
	case "enum":
		how = C.W5F_TEXT
	case "bytes":
		how = C.W5F_RAW
	}
	var f *C.char
	if form != "" {
		f = a.text(form)
	}
	var e [512]C.char
	if C.w5_form_in(t, how, a.text(kind), f, in, a.keep, &e[0], C.size_t(len(e))) != 0 {
		return errors.New(C.GoString(&e[0]))
	}
	return nil
}
func (a *arena) free() {
	if a.keep != nil {
		C.w5b_keep_free(a.keep)
		C.free(unsafe.Pointer(a.keep))
		a.keep = nil
	}
	for _, p := range a.p {
		C.free(p)
	}
	a.p = nil
}

// Scan starts reading in batches.
func (t *Table) Scan(o ScanOptions) (*Scan, error) {
	var a arena
	defer a.free()
	cols := o.Cols
	if len(cols) == 0 {
		for c := uint32(0); c < t.NumCols(); c++ {
			cols = append(cols, c)
		}
	}
	co := (*C.W5ScanOpt)(a.alloc(int(unsafe.Sizeof(C.W5ScanOpt{}))))
	cp := a.alloc(4 * len(cols))
	copy(unsafe.Slice((*uint32)(cp), len(cols)), cols)
	co.cols, co.nc = (*C.uint32_t)(cp), C.uint32_t(len(cols))
	co.start, co.count = C.uint64_t(o.Start), C.uint64_t(o.Count)
	co.batch_rows, co.batch_bytes, co.threads = C.uint64_t(o.BatchRows), C.uint64_t(o.BatchBytes), C.int(o.Threads)
	if o.MatchAny {
		co.match_any = 1
	}
	if n := len(o.Filter); n > 0 {
		pp := a.alloc(n * int(unsafe.Sizeof(C.W5Pred{})))
		ps := unsafe.Slice((*C.W5Pred)(pp), n)
		for i, f := range o.Filter {
			ps[i].col, ps[i].op = C.uint32_t(f.Col), C.uint8_t(f.Op)
			ps[i].val, ps[i].val_len = a.bytes(f.Val), C.uint64_t(len(f.Val))
			ps[i].val2, ps[i].val2_len = a.bytes(f.Val2), C.uint64_t(len(f.Val2))
		}
		co.preds, co.npreds = (*C.W5Pred)(pp), C.uint32_t(n)
	}
	var e [256]C.char
	p := C.w5scan_open_opt(t.ptr, co, &e[0], C.size_t(len(e)))
	if p == nil {
		return nil, errFromBuf(&e)
	}
	return &Scan{ptr: p, t: t, cols: append([]uint32(nil), cols...)}, nil
}

// Next reads the next batch; io.EOF after the last one.
func (s *Scan) Next() ([]Column, error) {
	if s.ptr == nil {
		return nil, errors.New("the scan is closed")
	}
	var a arena
	defer a.free()
	n := len(s.cols)
	vp := (*C.W5Val)(a.alloc(n * int(unsafe.Sizeof(C.W5Val{}))))
	var got C.uint64_t
	var e [256]C.char
	switch rc := C.w5scan_next(s.ptr, vp, &got, &e[0], C.size_t(len(e))); {
	case rc < 0:
		return nil, errFromBuf(&e)
	case rc == 0:
		s.rows = 0
		return nil, io.EOF
	}
	s.rows = uint64(got)
	out := make([]Column, n)
	vs := unsafe.Slice(vp, n)
	for i := range vs {
		out[i] = goColumn(s.t, s.cols[i], &vs[i], int(got))
		C.w5v_free(&vs[i])
	}
	return out, nil
}

func goColumn(t *Table, col uint32, v *C.W5Val, n int) (c Column) {
	c.Name = t.ColName(col)
	if k := C.w5_form_kind(v.dtype); k != nil {
		c.Kind, c.Form = C.GoString(k), t.Form(col)
	}
	if v.valid != nil {
		c.Valid = make([]bool, n)
		for r, x := range unsafe.Slice((*uint8)(v.valid), n) {
			c.Valid[r] = x != 0
		}
	}
	ok := func(r int) bool { return c.Valid == nil || c.Valid[r] }
	at := func(ends *C.uint64_t, r int) (a, b uint64) {
		e := unsafe.Slice((*uint64)(ends), r+1)
		if r > 0 {
			a = e[r-1]
		}
		return a, e[r]
	}
	w := int(v.w)
	switch {
	case v.kind == C.W5V_BYTES:
		c.Bytes = make([][]byte, n)
		for r := range c.Bytes {
			if a, b := at(v.ends, r); ok(r) {
				c.Bytes[r] = C.GoBytes(unsafe.Add(unsafe.Pointer(v.bytes), a), C.int(b-a))
			}
		}
	case v.kind == C.W5V_LABELS:
		c.Bytes = make([][]byte, n)
		for r, k := range unsafe.Slice((*uint32)(unsafe.Pointer(v.data)), n) {
			if ok(r) && k < uint32(v.nlevels) {
				a, b := at(v.lends, int(k))
				c.Bytes[r] = C.GoBytes(unsafe.Add(unsafe.Pointer(v.lbytes), a), C.int(b-a))
			}
		}
	case v.kind == C.W5V_DATETIME || v.kind == C.W5V_DECIMAL:
		c.Ints = append([]int64(nil), unsafe.Slice((*int64)(unsafe.Pointer(v.data)), n)...)
	case v.kind == C.W5V_NUMBERS && v.k == 'f' && w >= 4:
		c.Floats = make([]float64, n)
		for r := range c.Floats {
			if w == 4 {
				c.Floats[r] = float64(unsafe.Slice((*float32)(unsafe.Pointer(v.data)), n)[r])
			} else {
				c.Floats[r] = unsafe.Slice((*float64)(unsafe.Pointer(v.data)), n)[r]
			}
		}
	case v.kind == C.W5V_NUMBERS && v.k != 'f':
		c.Ints = make([]int64, n)
		raw := unsafe.Slice((*uint8)(v.data), n*w)
		for r := range c.Ints {
			var x uint64
			for k := w - 1; k >= 0; k-- {
				x = x<<8 | uint64(raw[r*w+k])
			}
			if s := uint(64 - 8*w); v.k == 'i' {
				c.Ints[r] = int64(x<<s) >> s
			} else {
				c.Ints[r] = int64(x)
			}
		}
	default:
		c.Bytes = make([][]byte, n)
		var b C.WJBuf
		for r := range c.Bytes {
			b.n = 0
			if ok(r) && C.w5v_json(v, C.uint64_t(r), 0, &b) == 0 {
				c.Bytes[r] = C.GoBytes(unsafe.Pointer(b.p), C.int(b.n))
			}
		}
		C.free(unsafe.Pointer(b.p))
	}
	return c
}

// Rows gives the row numbers of the last batch.
func (s *Scan) Rows() []uint64 {
	out := make([]uint64, s.rows)
	if s.ptr != nil && s.rows > 0 {
		C.w5scan_rows(s.ptr, (*C.uint64_t)(&out[0]))
	}
	return out
}

// Seek lets the next batch start at this row, or at the next one that passes the filter.
func (s *Scan) Seek(row uint64) {
	if s.ptr != nil {
		C.w5scan_seek(s.ptr, C.uint64_t(row))
		s.rows = 0
	}
}

// Close ends the scan.
func (s *Scan) Close() {
	C.w5scan_close(s.ptr)
	s.ptr = nil
}

// Value is one text, document or file read in pieces: an io.ReadSeekCloser. The table must stay open.
type Value struct {
	ptr      *C.W5Blob
	at, size int64
}

// ErrNull is returned by OpenValue for a null.
var ErrNull = errors.New("the value is null")

// OpenValue opens one value for reading in pieces.
func (t *Table) OpenValue(col uint32, row uint64) (*Value, error) {
	var e [256]C.char
	var b *C.W5Blob
	var size C.uint64_t
	switch C.w5blob_open(t.ptr, C.uint32_t(col), C.uint64_t(row), &b, &size, &e[0], C.size_t(len(e))) {
	case 0:
		return &Value{ptr: b, size: int64(size)}, nil
	case 1:
		return nil, ErrNull
	}
	return nil, errFromBuf(&e)
}

// Size is the size of the whole value.
func (v *Value) Size() int64 { return v.size }

func (v *Value) Read(p []byte) (int, error) {
	if v.ptr == nil {
		return 0, errors.New("the value is closed")
	}
	if len(p) == 0 {
		return 0, nil
	}
	var e [256]C.char
	n := C.w5blob_read(v.ptr, (*C.uint8_t)(&p[0]), C.uint64_t(len(p)), &e[0], C.size_t(len(e)))
	if n < 0 {
		return 0, errFromBuf(&e)
	}
	if n == 0 {
		return 0, io.EOF
	}
	v.at += int64(n)
	return int(n), nil
}

func (v *Value) Seek(offset int64, whence int) (int64, error) {
	if v.ptr == nil {
		return 0, errors.New("the value is closed")
	}
	switch whence {
	case io.SeekCurrent:
		offset += v.at
	case io.SeekEnd:
		offset += v.size
	}
	if offset < 0 {
		return 0, errors.New("negative position")
	}
	if offset > v.size {
		offset = v.size
	}
	v.at = offset
	C.w5blob_seek(v.ptr, C.uint64_t(offset))
	return offset, nil
}

func (v *Value) Close() error {
	C.w5blob_close(v.ptr)
	v.ptr = nil
	return nil
}

// WriteMode says what a Writer does with its rows.
type WriteMode int

const (
	New    WriteMode = C.W5SW_NEW    // a new table, seen when Finish returns
	Append WriteMode = C.W5SW_APPEND // rows at the end
	Upsert WriteMode = C.W5SW_UPSERT // rows whose key is there take the place of the old ones
	Update WriteMode = C.W5SW_UPDATE // values of rows given by number
	Delete WriteMode = C.W5SW_DELETE // rows given by number, all at Finish
)

// WriterOptions of a Writer. Zero sizes mean segments of 2^20 rows or 64 MiB.
type WriterOptions struct {
	Mode                  WriteMode
	Key                   string
	BatchRows, BatchBytes uint64
	Change                Change
}

// Writer writes rows in batches of any size. End it with Finish or Abort.
type Writer struct {
	ptr  *C.W5StreamWriter
	keep arena
	made *C.uint64_t
}

// NewWriter opens a writer.
func NewWriter(path string, o WriterOptions) (*Writer, error) {
	w := &Writer{}
	text := func(s string) *C.char {
		if s == "" {
			return nil
		}
		return (*C.char)(unsafe.Pointer(w.keep.bytes([]byte(s))))
	}
	w.made = (*C.uint64_t)(w.keep.alloc(8))
	var versioned C.int
	purge := o.Change.purge()
	if o.Change.Versioned {
		versioned = 1
	}
	opts := C.w5_change_options(versioned, text(o.Change.Scope), text(o.Change.Label), purge, w.made)
	defer C.free(unsafe.Pointer(opts))
	if err := o.Change.more(opts); err != nil {
		w.keep.free()
		return nil, err
	}
	so := (*C.W5StreamOpt)(w.keep.alloc(int(unsafe.Sizeof(C.W5StreamOpt{}))))
	so.mode, so.key, so.batch_rows, so.batch_bytes = C.int(o.Mode), text(o.Key), C.uint64_t(o.BatchRows), C.uint64_t(o.BatchBytes)
	var e [256]C.char
	if w.ptr = C.w5sw_open_opt(text(path), opts, so, &e[0], C.size_t(len(e))); w.ptr == nil {
		w.keep.free()
		return nil, errFromBuf(&e)
	}
	return w, nil
}

func (a *arena) columns(cols []Column) (*C.W5In, error) {
	p := a.alloc(len(cols) * int(unsafe.Sizeof(C.W5In{})))
	for i, in := 0, unsafe.Slice((*C.W5In)(p), len(cols)); i < len(cols); i++ {
		c := &cols[i]
		if c.Kind != "" && c.Bytes == nil {
			return nil, fmt.Errorf("column %q: values of kind %s are given in Bytes", c.Name, c.Kind)
		}
		n := len(c.Ints) + len(c.Floats) + len(c.Bytes)
		if (c.Ints != nil && c.Floats != nil) || (c.Bytes != nil && (c.Ints != nil || c.Floats != nil)) || (c.Valid != nil && len(c.Valid) != n) {
			return nil, fmt.Errorf("column %q: one of Ints, Floats and Bytes, and as many Valid", c.Name)
		}
		in[i].name, in[i].name_len, in[i].rows = a.bytes([]byte(c.Name)), C.uint32_t(len(c.Name)), C.uint64_t(n)
		if c.Valid != nil {
			v := unsafe.Slice((*uint8)(a.alloc(n)), n)
			for r, ok := range c.Valid {
				if ok {
					v[r] = 1
				}
			}
			in[i].valid = (*C.uint8_t)(unsafe.SliceData(v))
		}
		in[i].kind = C.W5I_NUMBERS
		in[i].nw = 8
		switch {
		case c.Bytes != nil:
			size := 0
			for _, b := range c.Bytes {
				size += len(b)
			}
			data, ends, at := unsafe.Slice((*byte)(a.alloc(size)), size), unsafe.Slice((*uint64)(a.alloc(8*n)), n), 0
			for r, b := range c.Bytes {
				at += copy(data[at:], b)
				ends[r] = uint64(at)
			}
			in[i].kind = C.W5I_TEXT
			if c.Files {
				in[i].kind = C.W5I_FILES
				in[i].arr.code = 0xE1
				if c.Kind == "vcol" {
					in[i].arr.code = 0xF3
				}
			}
			in[i].bytes, in[i].ends = (*C.uint8_t)(unsafe.SliceData(data)), (*C.uint64_t)(unsafe.SliceData(ends))
			if c.Kind != "" && c.Kind != "vcol" {
				if err := a.formed(&in[i], c.Kind, c.Form); err != nil {
					return nil, err
				}
			}
		case c.Floats != nil:
			in[i].nk = 'f'
			v := a.alloc(8 * n)
			copy(unsafe.Slice((*float64)(v), n), c.Floats)
			in[i].values = v
		default:
			in[i].nk = 'i'
			v := a.alloc(8 * n)
			copy(unsafe.Slice((*int64)(v), n), c.Ints)
			in[i].values = v
		}
	}
	return (*C.W5In)(p), nil
}

func (w *Writer) push(rows []uint64, cols []Column, begin bool) error {
	if w.ptr == nil {
		return errors.New("the writer is closed")
	}
	var a arena
	defer a.free()
	var in *C.W5In
	if len(cols) > 0 {
		var err error
		if in, err = a.columns(cols); err != nil {
			return err
		}
	}
	var ids *C.uint64_t
	if rows != nil {
		p := a.alloc(8 * len(rows))
		copy(unsafe.Slice((*uint64)(p), len(rows)), rows)
		ids = (*C.uint64_t)(p)
	}
	var e [256]C.char
	var rc C.int
	if begin {
		rc = C.w5sw_begin(w.ptr, ids, in, C.uint32_t(len(cols)), &e[0], C.size_t(len(e)))
	} else {
		rc = C.w5sw_push_rows(w.ptr, ids, C.uint64_t(len(rows)), in, C.uint32_t(len(cols)), &e[0], C.size_t(len(e)))
	}
	if rc != 0 {
		return errFromBuf(&e)
	}
	return nil
}

// Write adds rows.
func (w *Writer) Write(cols []Column) error { return w.push(nil, cols, false) }

// WriteRows gives new values for rows by number (Update), or with cols nil the rows to delete (Delete).
func (w *Writer) WriteRows(rows []uint64, cols []Column) error { return w.push(rows, cols, false) }

// WriteFrom adds one row whose value in column col (an index into cols) comes from r in pieces. rows: nil, or for Update the number of the row.
func (w *Writer) WriteFrom(rows []uint64, cols []Column, col uint32, r io.Reader) error {
	if err := w.push(rows, cols, true); err != nil {
		return err
	}
	var e [256]C.char
	buf := make([]byte, 1<<18)
	for {
		n, err := r.Read(buf)
		if n > 0 && C.w5sw_more(w.ptr, C.uint32_t(col), (*C.uint8_t)(&buf[0]), C.uint64_t(n), &e[0], C.size_t(len(e))) != 0 {
			return errFromBuf(&e)
		}
		if err == io.EOF {
			break
		}
		if err != nil {
			return err // the row stays open: Abort is all that is left
		}
	}
	if C.w5sw_end(w.ptr, &e[0], C.size_t(len(e))) != 0 {
		return errFromBuf(&e)
	}
	return nil
}

// WriteScan adds all that is left of a scan, batch by batch.
func (w *Writer) WriteScan(s *Scan) error {
	if w.ptr == nil || s.ptr == nil {
		return errors.New("the writer or the scan is closed")
	}
	var e [256]C.char
	if C.w5sw_push_scan(w.ptr, s.ptr, &e[0], C.size_t(len(e))) != 0 {
		return errFromBuf(&e)
	}
	return nil
}

// Flush writes the waiting rows now.
func (w *Writer) Flush() error {
	if w.ptr == nil {
		return errors.New("the writer is closed")
	}
	var e [256]C.char
	if C.w5sw_flush(w.ptr, &e[0], C.size_t(len(e))) != 0 {
		return errFromBuf(&e)
	}
	return nil
}

// Finish writes the rest and returns the number of rows.
func (w *Writer) Finish() (uint64, error) {
	if w.ptr == nil {
		return 0, errors.New("the writer is closed")
	}
	var e [256]C.char
	var n C.uint64_t
	rc := C.w5sw_finish(w.ptr, &n, &e[0], C.size_t(len(e)))
	w.ptr = nil
	w.keep.free()
	if rc != 0 {
		return 0, errFromBuf(&e)
	}
	return uint64(n), nil
}

// Abort drops the rows that are not written yet; a new table does not appear. Does nothing after Finish.
func (w *Writer) Abort() {
	if w.ptr != nil {
		C.w5sw_abort(w.ptr)
		w.ptr = nil
		w.keep.free()
	}
}

// Card is a column for the memory of a graphics card (NVIDIA). CardAsk fills the first part; the caller takes memory on the card, all of one CUDA context,
// writes its addresses into the second part, and CardRead fills that memory. Vcol takes and frees none.
type Card struct {
	Kind         int  // W5V_ of vcol.h
	Type         byte // 'i', 'u', 'f' or 'b'
	Width        int
	Unit, Places int
	Shape        []uint32 // of every row of an array
	Rows, Bytes  uint64
	MayNull      bool
	WorkSize     uint64 // working memory that makes it faster; the caller writes here how much there is

	To, ToSize, Mask, MaskSize, Work uint64 // Mask: one byte per row, 0 = null; 0: none. Work: 0: none
	Nulls                            uint64 // from CardRead
}

func (t *Table) cardAsk(col uint32, start, count uint64, c *C.W5Card) error {
	var e [256]C.char
	if C.w5set_card_ask(t.ptr, C.uint32_t(col), C.uint64_t(start), C.uint64_t(count), c, &e[0], C.size_t(len(e))) != 0 {
		return errFromBuf(&e)
	}
	return nil
}

// CardAsk tells what rows of a column need in the memory of a graphics card.
func (t *Table) CardAsk(col uint32, start, count uint64) (*Card, error) {
	var c C.W5Card
	if err := t.cardAsk(col, start, count, &c); err != nil {
		return nil, err
	}
	o := &Card{Kind: int(c.kind), Type: byte(c.k), Width: int(c.w), Unit: int(c.unit), Places: int(c.places), Rows: uint64(c.rows), Bytes: uint64(c.bytes), MayNull: c.may_null != 0, WorkSize: uint64(c.work_size)}
	for k := 0; k < int(c.ndim); k++ {
		o.Shape = append(o.Shape, uint32(c.shape[k]))
	}
	return o, nil
}

// CardRead reads the rows into the memory named in card and sets card.Nulls.
func (t *Table) CardRead(col uint32, start, count uint64, card *Card) error {
	var c C.W5Card
	if err := t.cardAsk(col, start, count, &c); err != nil {
		return err
	}
	c.to, c.to_size, c.mask, c.mask_size = C.uint64_t(card.To), C.uint64_t(card.ToSize), C.uint64_t(card.Mask), C.uint64_t(card.MaskSize)
	c.work, c.work_size = C.uint64_t(card.Work), C.uint64_t(card.WorkSize)
	var e [256]C.char
	if C.w5set_card_read(t.ptr, C.uint32_t(col), C.uint64_t(start), C.uint64_t(count), &c, &e[0], C.size_t(len(e))) != 0 {
		return errFromBuf(&e)
	}
	card.Nulls = uint64(c.nulls)
	return nil
}

// Range is Count rows from Start on.
type Range struct{ Start, Count uint64 }

// ReadRanges reads many ranges of rows and many columns (nil: all) in one call: the rows of all ranges one after another.
func (t *Table) ReadRanges(cols []uint32, ranges []Range) ([]Column, error) {
	if cols == nil {
		for c := uint32(0); c < t.NumCols(); c++ {
			cols = append(cols, c)
		}
	}
	var a arena
	defer a.free()
	n, total := len(cols), uint64(0)
	cp := a.alloc(4 * n)
	copy(unsafe.Slice((*uint32)(cp), n), cols)
	rp := a.alloc(16 * len(ranges))
	copy(unsafe.Slice((*Range)(rp), len(ranges)), ranges)
	for _, r := range ranges {
		total += r.Count
	}
	vp := (*C.W5Val)(a.alloc(n * int(unsafe.Sizeof(C.W5Val{}))))
	var e [256]C.char
	if C.w5set_read_ranges(t.ptr, (*C.uint32_t)(cp), C.uint32_t(n), (*C.W5Range)(rp), C.uint64_t(len(ranges)), 0, vp, &e[0], C.size_t(len(e))) != 0 {
		return nil, errFromBuf(&e)
	}
	out, vs := make([]Column, n), unsafe.Slice(vp, n)
	for i := range vs {
		if total > 0 {
			out[i] = goColumn(t, cols[i], &vs[i], int(total))
		}
		out[i].Name = t.ColName(cols[i])
		C.w5v_free(&vs[i])
	}
	return out, nil
}

// FindMany looks up many keys in one pass over a column: the row numbers of every key.
func (t *Table) FindMany(col uint32, keys Column) ([][]uint64, error) {
	var a arena
	defer a.free()
	in, err := a.columns([]Column{keys})
	if err != nil {
		return nil, err
	}
	n := int(in.rows)
	ends := (*C.uint64_t)(a.alloc(8 * n))
	var rows *C.uint64_t
	var e [256]C.char
	if C.w5set_find_many(t.ptr, C.uint32_t(col), in, &rows, ends, &e[0], C.size_t(len(e))) != 0 {
		return nil, errFromBuf(&e)
	}
	defer C.free(unsafe.Pointer(rows))
	out, from := make([][]uint64, n), uint64(0)
	for i, end := range unsafe.Slice((*uint64)(ends), n) {
		if end > from {
			out[i] = append([]uint64(nil), unsafe.Slice((*uint64)(rows), end)[from:]...)
		}
		from = end
	}
	return out, nil
}

// Op is one change of Apply: Mode is Append (Cols), Upsert (Key, Cols), Update (Rows, Cols) or Delete (Rows).
type Op struct {
	Mode WriteMode
	Key  string
	Rows []uint64
	Cols []Column
}

// Apply makes many changes as one: all of them or none, and at most one version. Row numbers are those of the table before the call. It returns the version made, or 0.
func Apply(path string, ops []Op, ch Change) (uint64, error) {
	var a arena
	defer a.free()
	p := a.alloc(len(ops) * int(unsafe.Sizeof(C.W5Op{})))
	for i, o := range ops {
		x := &unsafe.Slice((*C.W5Op)(p), len(ops))[i]
		switch o.Mode {
		case Append:
			x.op = C.W5OP_APPEND
		case Upsert:
			x.op = C.W5OP_UPSERT
			x.key = (*C.char)(unsafe.Pointer(a.bytes([]byte(o.Key))))
		case Update:
			x.op = C.W5OP_UPDATE
		case Delete:
			x.op = C.W5OP_DELETE
		}
		rp := a.alloc(8 * len(o.Rows))
		copy(unsafe.Slice((*uint64)(rp), len(o.Rows)), o.Rows)
		x.rows, x.nrows = (*C.uint64_t)(rp), C.uint64_t(len(o.Rows))
		if len(o.Cols) > 0 {
			in, err := a.columns(o.Cols)
			if err != nil {
				return 0, err
			}
			x.in, x.ncols = in, C.uint32_t(len(o.Cols))
		}
	}
	var versioned C.int
	purge := ch.purge()
	if ch.Versioned {
		versioned = 1
	}
	text := func(s string) *C.char {
		if s == "" {
			return nil
		}
		return (*C.char)(unsafe.Pointer(a.bytes([]byte(s))))
	}
	made := (*C.uint64_t)(a.alloc(8))
	opts := C.w5_change_options(versioned, text(ch.Scope), text(ch.Label), purge, made)
	defer C.free(unsafe.Pointer(opts))
	if err := ch.more(opts); err != nil {
		return 0, err
	}
	var e [512]C.char
	if C.w5_apply(text(path), (*C.W5Op)(p), C.uint32_t(len(ops)), opts, &e[0], C.size_t(len(e))) != 0 {
		return 0, errors.New(C.GoString(&e[0]))
	}
	return uint64(*made), nil
}
