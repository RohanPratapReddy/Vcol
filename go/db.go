package vcol

/*
#cgo pkg-config: vcol
#include <stdlib.h>
#include <vcol.h>
#include <porting/golang/goport.h>
*/
import "C"
import (
	"context"
	"encoding/binary"
	"encoding/json"
	"errors"
	"fmt"
	"math"
	"strconv"
	"sync"
	"time"
	"unsafe"
)

// DbError is an error of a database file. Code is one of the VU_E_ numbers.
type DbError struct {
	Code    int
	Message string
}

func (e *DbError) Error() string { return e.Message }

// Busy says that another program holds the lock: the same call may work later.
func (e *DbError) Busy() bool { return e.Code == C.VU_E_BUSY }

// Conflict says that another writer changed the same rows: begin again.
func (e *DbError) Conflict() bool { return e.Code == C.VU_E_CONFLICT }

type dbErr [512]C.char

func (b *dbErr) of(rc int64) error {
	if rc >= 0 {
		return nil
	}
	m := C.GoString(&b[0])
	if m == "" {
		m = "vcol error"
	}
	return &DbError{Code: int(rc), Message: m}
}

func dbText(s string) (*C.char, C.uint64_t) {
	return (*C.char)(unsafe.Pointer(unsafe.StringData(s))), C.uint64_t(len(s))
}
func dbBytes(b []byte) (*C.uint8_t, C.uint64_t) {
	return (*C.uint8_t)(unsafe.Pointer(unsafe.SliceData(b))), C.uint64_t(len(b))
}
func dbTake(o *C.VgoOut) []byte {
	if o.p == nil {
		return nil
	}
	b := append([]byte(nil), unsafe.Slice((*byte)(unsafe.Pointer(o.p)), int(o.n))...)
	C.vgo_free(unsafe.Pointer(o.p))
	return b
}

// DbOptions says how a file is opened. The zero value: it must exist, is written to, and every commit is on the disk when the call returns.
type DbOptions struct {
	Create, ReadOnly, NoCompanion bool
	Normal                        bool   // with a WAL: a power cut may take the last commits
	PurgeNow                      bool   // old values of UPDATE and DELETE leave the file with every change, not once when it is idle or closed; slow on large tables
	KeepDays                      uint32 // for so many days what a change deletes or replaces can be got back, as with Change.KeepDays; at most 3650000
	Wait                          time.Duration
	Memory                        uint64 // for one command, 0: 256 MiB
	Database                      string
}

// Db is a file with many databases and tables. Safe for several goroutines, which take turns; a transaction belongs to the Db, so give every one a Db of its own.
type Db struct {
	mu   sync.Mutex
	p    *C.VgoDb
	keys *Keys
}

var errDbClosed = errors.New("vcol: the database is closed")
var errDbKeys = errors.New("vcol: the database is used for keys")

// OpenDb opens a database file.
func OpenDb(path string, o DbOptions) (*Db, error) {
	flags := C.int(0)
	for _, f := range []struct {
		on  bool
		bit C.int
	}{{o.Create, C.VGO_CREATE}, {o.ReadOnly, C.VGO_READ_ONLY}, {o.NoCompanion, C.VGO_NO_COMPANION}, {o.Normal, C.VGO_NORMAL}, {o.PurgeNow, C.VGO_PURGE_NOW}} {
		if f.on {
			flags |= f.bit
		}
	}
	flags |= C.int(min(o.KeepDays, 3650000)) << C.VGO_KEEP_DAYS
	d := &Db{}
	var e dbErr
	p, n := dbText(path)
	if err := e.of(int64(C.vgo_open(p, n, C.uint32_t(o.Wait.Milliseconds()), flags, &d.p, &e[0], 512))); err != nil {
		return nil, err
	}
	if o.Memory != 0 {
		C.vgo_memory(d.p, C.uint64_t(o.Memory))
	}
	if o.Database != "" {
		if err := d.Use(o.Database); err != nil {
			d.Close()
			return nil, err
		}
	}
	return d, nil
}

// Close rolls an open transaction back. What Keys still has to write is written first; if that fails, the Db stays open.
func (d *Db) Close() error {
	d.mu.Lock()
	r := d.keys
	d.mu.Unlock()
	if r != nil {
		if err := r.Close(); err != nil {
			return err
		}
	}
	d.mu.Lock()
	defer d.mu.Unlock()
	if d.p == nil {
		return nil
	}
	var e dbErr
	rc := C.vgo_close(d.p, &e[0], 512)
	d.p = nil
	return e.of(int64(rc))
}

func (d *Db) ready() error {
	if d.p == nil {
		return errDbClosed
	}
	if d.keys != nil {
		return errDbKeys
	}
	return nil
}

// dbWatch ends the command that runs when ctx ends; the function it returns waits until nobody will touch the flag again.
func dbWatch(ctx context.Context, p *C.VgoDb) func() {
	if ctx == nil || ctx.Done() == nil {
		return func() {}
	}
	done := make(chan struct{})
	stop := context.AfterFunc(ctx, func() { C.vgo_stop(p, 1); close(done) })
	return func() {
		if !stop() {
			<-done
			C.vgo_stop(p, 0)
		}
	}
}

func (d *Db) do(what C.int, a, b *string) (int64, []byte, error) {
	d.mu.Lock()
	defer d.mu.Unlock()
	if err := d.ready(); err != nil {
		return 0, nil, err
	}
	var e dbErr
	var o C.VgoOut
	var x, y *C.char
	n, m := C.uint64_t(math.MaxUint64), C.uint64_t(math.MaxUint64)
	if a != nil {
		x, n = dbText(*a)
	}
	if b != nil {
		y, m = dbText(*b)
	}
	rc := int64(C.vgo_do(d.p, what, x, n, y, m, &o, &e[0], 512))
	return rc, dbTake(&o), e.of(rc)
}
func (d *Db) do1(what C.int, a string) error { _, _, err := d.do(what, &a, nil); return err }
func (d *Db) do0(what C.int) error           { _, _, err := d.do(what, nil, nil); return err }
func (d *Db) json(what C.int) (json.RawMessage, error) {
	_, b, err := d.do(what, nil, nil)
	return b, err
}

// Use chooses the database in which the names of tables are looked up.
func (d *Db) Use(database string) error { return d.do1(C.VDB_DO_USE, database) }

// Begin starts a transaction. now: takes the writers' lock at once, so the commit cannot conflict.
func (d *Db) Begin(now bool) error {
	if now {
		return d.do0(C.VDB_DO_BEGIN_NOW)
	}
	return d.do0(C.VDB_DO_BEGIN)
}
func (d *Db) Commit() error                     { return d.do0(C.VDB_DO_COMMIT) }
func (d *Db) Rollback() error                   { return d.do0(C.VDB_DO_ROLLBACK) }
func (d *Db) RollbackTo(savepoint string) error { return d.do1(C.VDB_DO_ROLLBACK, savepoint) }
func (d *Db) Savepoint(name string) error       { return d.do1(C.VDB_DO_SAVEPOINT, name) }
func (d *Db) Release(name string) error         { return d.do1(C.VDB_DO_RELEASE, name) }
func (d *Db) CreateDatabase(name string) error  { return d.do1(C.VDB_DO_CREATE_DB, name) }
func (d *Db) DropDatabase(name string) error    { return d.do1(C.VDB_DO_DROP_DB, name) }
func (d *Db) RenameDatabase(name, to string) error {
	_, _, err := d.do(C.VDB_DO_RENAME_DB, &name, &to)
	return err
}

// Wal turns the write-ahead log on or off: small commits need one flush only.
func (d *Db) Wal(on bool) error {
	if on {
		return d.do0(C.VDB_DO_WAL_ON)
	}
	return d.do0(C.VDB_DO_WAL_OFF)
}
func (d *Db) Checkpoint() error { return d.do0(C.VDB_DO_CHECKPOINT) }
func (d *Db) Vacuum() error     { return d.do0(C.VDB_DO_VACUUM) }

// Fold writes one table in one piece.
func (d *Db) Fold(table string) error { return d.do1(C.VDB_DO_FOLD, table) }

// ToPlain writes a table as a file of its own, for Open.
func (d *Db) ToPlain(table, path string) error {
	_, _, err := d.do(C.VDB_DO_TO_PLAIN, &table, &path)
	return err
}

// State, Databases and Tables are JSON.
func (d *Db) State() (json.RawMessage, error)     { return d.json(C.VDB_DO_STATE) }
func (d *Db) Databases() (json.RawMessage, error) { return d.json(C.VDB_DO_DATABASES) }
func (d *Db) Tables() (json.RawMessage, error)    { return d.json(C.VDB_DO_TABLES) }

// Programs lists triggers, functions, procedures and scripts: {"revision","approved","hash","objects":[..]}; texts: with what they say.
func (d *Db) Programs(texts bool) (json.RawMessage, error) {
	var a *string
	if texts {
		yes := "text"
		a = &yes
	}
	_, b, err := d.do(C.VDB_DO_CODE_LIST, a, nil)
	return b, err
}

// ApprovePrograms lets the programs run on this computer. hash is the one of the list that was shown.
func (d *Db) ApprovePrograms(hash string) error { return d.do1(C.VDB_DO_CODE_APPROVE, hash) }

// SaveProgram takes a CREATE [OR REPLACE] command. revision: of the list it was made from, -1: whichever.
func (d *Db) SaveProgram(text string, revision int64) error {
	var b *string
	if revision >= 0 {
		r := strconv.FormatInt(revision, 10)
		b = &r
	}
	_, _, err := d.do(C.VDB_DO_CODE_PUT, &text, b)
	return err
}
func (d *Db) DropProgram(kind, name string) error {
	_, _, err := d.do(C.VDB_DO_CODE_DROP, &kind, &name)
	return err
}

// CheckProgram looks for mistakes: {"ok":true,..} or {"ok":false,"line","column","length","message"}. Nothing is saved, nothing runs.
func (d *Db) CheckProgram(text string) (json.RawMessage, error) {
	_, b, err := d.do(C.VDB_DO_CODE_CHECK, &text, nil)
	return b, err
}

// LookAtProgram reads the text of a program, or of many commands, for an editor: its words, all mistakes, the parts of its head, the places of the commands, and what they name that is not there.
func (d *Db) LookAtProgram(text string) (json.RawMessage, error) {
	_, b, err := d.do(C.VDB_DO_CODE_LOOK, &text, nil)
	return b, err
}

// SetProgram gives {"text"}: the program with other settings, a JSON object with name, time, events, columns, table, each, condition, parameters, returns or body. Nothing is saved.
func (d *Db) SetProgram(text, settings string) (json.RawMessage, error) {
	_, b, err := d.do(C.VDB_DO_CODE_SET, &text, &settings)
	return b, err
}

// ProgramChanges gives what is different from the state that was approved last on this computer.
func (d *Db) ProgramChanges() (json.RawMessage, error) {
	_, b, err := d.do(C.VDB_DO_CODE_CHANGES, nil, nil)
	return b, err
}

// ProgramUses gives the places where programs name a table, function, procedure or script.
func (d *Db) ProgramUses(kind, name string) (json.RawMessage, error) {
	_, b, err := d.do(C.VDB_DO_CODE_USES, &kind, &name)
	return b, err
}

// AlterProgram takes {"kind","name","to": the new name,"off": true or false} as one change. revision: -1: whichever.
func (d *Db) AlterProgram(spec string, revision int64) error {
	return d.code(C.VDB_DO_CODE_ALTER, spec, revision)
}

// ImportPrograms takes CREATE commands of programs, one after the other: all of them, or none.
func (d *Db) ImportPrograms(text string, revision int64) error {
	return d.code(C.VDB_DO_CODE_IMPORT, text, revision)
}

// ChangeRights takes GRANT and REVOKE commands, one after the other as one change: all of them, or none.
func (d *Db) ChangeRights(text string, revision int64) error {
	return d.code(C.VDB_DO_CODE_RIGHTS, text, revision)
}

func (d *Db) code(what C.int, a string, revision int64) error {
	var b *string
	if revision >= 0 {
		r := strconv.FormatInt(revision, 10)
		b = &r
	}
	_, _, err := d.do(what, &a, b)
	return err
}

// BeginTrial begins a test run: until EndTrial nothing is saved, whatever the commands say about transactions.
func (d *Db) BeginTrial() error { return d.do1(C.VDB_DO_TRIAL, "on") }

// EndTrial takes everything back. It gives the COMMITs and the triggers AFTER COMMIT that were not done.
func (d *Db) EndTrial() (json.RawMessage, error) {
	_, b, err := d.do(C.VDB_DO_TRIAL, nil, nil)
	return b, err
}

// Step starts and guides a run that stops at breakpoints and goes on step by step; ask and answer are described in db.h, vdb_code_step.
func (d *Db) Step(ask string) (json.RawMessage, error) {
	_, b, err := d.do(C.VDB_DO_CODE_STEP, &ask, nil)
	return b, err
}

// Texts looks after commands that are written and run in the .qvcol itself: save, add, get, list, drop, clear, run, again; ask and answer are described in db.h, vdb_code_text.
func (d *Db) Texts(ask string) (json.RawMessage, error) {
	_, b, err := d.do(C.VDB_DO_CODE_TEXT, &ask, nil)
	return b, err
}

// Sheet saves, reads, lists, renames and drops saved views of blocks; ask and answer are described in db.h, vdb_code_sheet.
func (d *Db) Sheet(ask string) (json.RawMessage, error) {
	_, b, err := d.do(C.VDB_DO_CODE_SHEET, &ask, nil)
	return b, err
}

// Login and Logout: for files with SET RIGHTS passwords.
func (d *Db) Login(name, password string) error {
	_, _, err := d.do(C.VDB_DO_LOGIN, &name, &password)
	return err
}
func (d *Db) Logout() error { return d.do0(C.VDB_DO_LOGIN) }

// Verify tests every rule on every row -> how many rows break one, and which (JSON).
func (d *Db) Verify() (int64, json.RawMessage, error) { return d.do(C.VDB_DO_VERIFY, nil, nil) }

// Decimal and Date are values as text, exactly as they are kept.
type Decimal string
type Date string

func putCell(b []byte, v any) ([]byte, error) {
	text := func(t byte, s []byte) []byte {
		return append(binary.LittleEndian.AppendUint64(append(b, t), uint64(len(s))), s...)
	}
	num := func(t byte, v uint64) []byte { return binary.LittleEndian.AppendUint64(append(b, t), v) }
	switch x := v.(type) {
	case nil:
		return append(b, C.VDB_T_NULL), nil
	case bool:
		if x {
			return append(b, C.VDB_T_BOOL, 1), nil
		}
		return append(b, C.VDB_T_BOOL, 0), nil
	case int:
		return num(C.VDB_T_INT, uint64(x)), nil
	case int32:
		return num(C.VDB_T_INT, uint64(int64(x))), nil
	case int64:
		return num(C.VDB_T_INT, uint64(x)), nil
	case uint32:
		return num(C.VDB_T_INT, uint64(x)), nil
	case float32:
		return num(C.VDB_T_FLOAT, math.Float64bits(float64(x))), nil
	case float64:
		return num(C.VDB_T_FLOAT, math.Float64bits(x)), nil
	case string:
		return text(C.VDB_T_TEXT, []byte(x)), nil
	case []byte:
		if x == nil {
			return append(b, C.VDB_T_NULL), nil
		}
		return text(C.VDB_T_BYTES, x), nil
	case Decimal:
		return text(C.VDB_T_DECIMAL, []byte(x)), nil
	case Date:
		return text(C.VDB_T_DATE, []byte(x)), nil
	case time.Time:
		return text(C.VDB_T_DATE, []byte(x.UTC().Format("2006-01-02 15:04:05.999999999"))), nil
	case json.RawMessage:
		return text(C.VDB_T_JSON, x), nil
	}
	return nil, fmt.Errorf("vcol: a parameter of type %T is not possible", v)
}

// dbReader reads what vdb_pack_result wrote. Both sides are ours, so a slice out of range is a bug and panics.
type dbReader struct{ b []byte }

func (r *dbReader) u8() byte { v := r.b[0]; r.b = r.b[1:]; return v }
func (r *dbReader) u32() uint32 {
	v := binary.LittleEndian.Uint32(r.b)
	r.b = r.b[4:]
	return v
}
func (r *dbReader) u64() uint64 {
	v := binary.LittleEndian.Uint64(r.b)
	r.b = r.b[8:]
	return v
}
func (r *dbReader) take(n uint64) []byte { v := r.b[:n:n]; r.b = r.b[n:]; return v }
func (r *dbReader) cell() any {
	t := r.u8()
	switch t {
	case C.VDB_T_NULL:
		return nil
	case C.VDB_T_BOOL:
		return r.u8() != 0
	case C.VDB_T_INT:
		return int64(r.u64())
	case C.VDB_T_FLOAT:
		return math.Float64frombits(r.u64())
	}
	v := r.take(r.u64())
	switch t {
	case C.VDB_T_BYTES:
		return v
	case C.VDB_T_DECIMAL:
		return Decimal(v)
	case C.VDB_T_DATE:
		return Date(v)
	case C.VDB_T_JSON:
		return json.RawMessage(v)
	}
	return string(v)
}

// Result is the answer of a command. Values: nil, bool, int64, float64, Decimal, Date, string, []byte, json.RawMessage.
type Result struct {
	Columns []string
	Changed uint64
	LastID  int64
	Notice  string // what the command did not do as its words say
	Rows    uint64 // of all of it

	r    dbReader
	left uint64 // rows in r
	row  []any
	more *C.VgoRows
	end  bool
	err  error
}

const dbBatch = 4096

func (s *Result) load(b []byte) {
	r := dbReader{b}
	n := r.u32()
	s.Rows, s.Changed, s.LastID = r.u64(), r.u64(), int64(r.u64())
	s.Notice = string(r.take(uint64(r.u32())))
	names := make([]string, n)
	for k := range names {
		names[k] = string(r.take(uint64(r.u32())))
	}
	s.Columns = names
	s.left = r.u64()
	s.r = r
}

// Next goes to the next row; false at the end or after an error (Err).
func (s *Result) Next() bool {
	if s.left == 0 && s.more != nil && s.err == nil {
		var e dbErr
		var o C.VgoOut
		var end C.int
		rc := int64(C.vgo_next(s.more, dbBatch, &o, &end, &e[0], 512))
		b := dbTake(&o)
		if s.err = e.of(rc); s.err == nil {
			s.load(b)
		}
		if rc != 0 || end != 0 {
			C.vgo_rows_free(s.more)
			s.more = nil
		}
	}
	if s.left == 0 || s.err != nil {
		s.row = nil
		return false
	}
	s.left--
	s.row = make([]any, len(s.Columns))
	for k := range s.row {
		s.row[k] = s.r.cell()
	}
	return true
}

// Row is the row Next went to.
func (s *Result) Row() []any { return s.row }
func (s *Result) Err() error { return s.err }

// Close gives back what is left; not needed after Next has returned false.
func (s *Result) Close() {
	if s.more != nil {
		C.vgo_rows_free(s.more)
		s.more = nil
	}
	s.left = 0
}

// All reads all rows that are left.
func (s *Result) All() ([][]any, error) {
	var out [][]any
	for s.Next() {
		out = append(out, s.row)
	}
	return out, s.err
}

// Exec runs one SQL command. Values belong into params ($1, ? or :name), never into the text. When ctx ends, the command ends with an error.
func (d *Db) Exec(ctx context.Context, sql string, params ...any) (*Result, error) {
	var p []byte
	if len(params) > 0 {
		p = binary.LittleEndian.AppendUint32(nil, uint32(len(params)))
		for _, v := range params {
			var err error
			if p, err = putCell(p, v); err != nil {
				return nil, err
			}
		}
	}
	d.mu.Lock()
	defer d.mu.Unlock()
	if err := d.ready(); err != nil {
		return nil, err
	}
	if ctx != nil && ctx.Err() != nil {
		return nil, ctx.Err()
	}
	defer dbWatch(ctx, d.p)()
	s := &Result{}
	var e dbErr
	var o C.VgoOut
	q, n := dbText(sql)
	pp, pn := dbBytes(p)
	rc := int64(C.vgo_exec(d.p, q, n, pp, pn, dbBatch, &o, &s.more, &e[0], 512))
	b := dbTake(&o)
	if err := e.of(rc); err != nil {
		if ctx != nil && ctx.Err() != nil {
			return nil, ctx.Err()
		}
		return nil, err
	}
	s.load(b)
	return s, nil
}

// Doc runs one document command, a document in Extended JSON such as {"find":"orders","filter":{}}. The reply is there after an error too.
func (d *Db) Doc(ctx context.Context, command []byte) (json.RawMessage, error) {
	d.mu.Lock()
	defer d.mu.Unlock()
	if err := d.ready(); err != nil {
		return nil, err
	}
	defer dbWatch(ctx, d.p)()
	var e dbErr
	var o C.VgoOut
	p, n := dbBytes(command)
	rc := int64(C.vgo_doc(d.p, (*C.char)(unsafe.Pointer(p)), n, &o, &e[0], 512))
	return dbTake(&o), e.of(rc)
}

// ConvertOptions of a dump; Kind: "", postgres, mysql, sqlite, mongo or redis.
type ConvertOptions struct {
	Kind     string   `json:"kind,omitempty"`
	Strict   bool     `json:"strict,omitempty"`
	Database string   `json:"database,omitempty"`
	Target   string   `json:"target,omitempty"`
	Tables   []string `json:"tables,omitempty"`
}

// ImportDump puts a dump into a database file, all of it or nothing -> a report (JSON).
func ImportDump(dump, dst string, o ConvertOptions) (json.RawMessage, error) {
	j, err := json.Marshal(o)
	if err != nil {
		return nil, err
	}
	var e dbErr
	var r C.VgoOut
	a, an := dbText(dump)
	b, bn := dbText(dst)
	c, cn := dbText(string(j))
	rc := int64(C.vgo_import(a, an, b, bn, c, cn, &r, &e[0], 512))
	return dbTake(&r), e.of(rc)
}

// ExportDump writes a file as a dump -> a report (JSON).
func ExportDump(src, dump string, o ConvertOptions) (json.RawMessage, error) {
	j, err := json.Marshal(o)
	if err != nil {
		return nil, err
	}
	var e dbErr
	var r C.VgoOut
	a, an := dbText(src)
	b, bn := dbText(dump)
	c, cn := dbText(string(j))
	rc := int64(C.vgo_export(a, an, b, bn, c, cn, &r, &e[0], 512))
	return dbTake(&r), e.of(rc)
}

// BackupDb copies one state of the whole file while others go on.
func BackupDb(path, dst string) error {
	var e dbErr
	a, an := dbText(path)
	b, bn := dbText(dst)
	return e.of(int64(C.vgo_backup(a, an, b, bn, &e[0], 512)))
}

// KeySync says when changes of key commands are written.
type KeySync int

const (
	KeysEach     KeySync = C.VDB_R_EACH     // every command is a commit; other programs may write to the keys
	KeysAlways   KeySync = C.VDB_R_ALWAYS   // the keys are held; an answer comes after its commit
	KeysEverySec KeySync = C.VDB_R_EVERYSEC // the keys are held; a crash takes the last second
	KeysNo       KeySync = C.VDB_R_NO       // the keys are held; written by Flush and Close
)

// KeyError is an answer that begins with -, such as WRONGTYPE.
type KeyError string

func (e KeyError) Error() string { return string(e) }

// Keys is a Db that is used for key commands only, until Close.
type Keys struct {
	d     *Db
	s     *C.VdbKeys
	mu    sync.RWMutex // held for reading by every command, for writing by Close
	quit  chan struct{}
	tick  sync.WaitGroup
	conns map[*KeyConn]bool
	cmu   sync.Mutex
}

// Keys takes the Db for key commands. memory: for decoded values, 0: 256 MiB.
func (d *Db) Keys(sync KeySync, memory uint64) (*Keys, error) {
	d.mu.Lock()
	defer d.mu.Unlock()
	if err := d.ready(); err != nil {
		return nil, err
	}
	r := &Keys{d: d, quit: make(chan struct{}), conns: map[*KeyConn]bool{}}
	var e dbErr
	if err := e.of(int64(C.vgo_key_open(d.p, C.int(sync), C.uint64_t(memory), &r.s, &e[0], 512))); err != nil {
		return nil, err
	}
	d.keys = r
	r.tick.Add(1)
	go func() {
		defer r.tick.Done()
		t := time.NewTicker(100 * time.Millisecond)
		defer t.Stop()
		for {
			select {
			case <-r.quit:
				return
			case <-t.C:
				var e dbErr
				C.vdb_key_tick(r.s, &e[0], 512) // an error comes again with the next flush
			}
		}
	}()
	return r, nil
}

// Flush writes what is not written yet.
func (r *Keys) Flush() error {
	r.mu.RLock()
	defer r.mu.RUnlock()
	if r.s == nil {
		return errDbClosed
	}
	var e dbErr
	return e.of(int64(C.vdb_key_flush(r.s, &e[0], 512)))
}

// Close ends commands that wait, writes, closes all sessions and gives the Db back. After an error it is still open.
func (r *Keys) Close() error {
	r.d.mu.Lock()
	defer r.d.mu.Unlock()
	if r.d.keys != r {
		return nil
	}
	C.vgo_stop(r.d.p, 1)
	r.mu.Lock()
	defer r.mu.Unlock()
	C.vgo_stop(r.d.p, 0)
	var e dbErr
	if err := e.of(int64(C.vdb_key_flush(r.s, &e[0], 512))); err != nil {
		return err
	}
	close(r.quit)
	r.tick.Wait()
	for c := range r.conns {
		C.vdb_key_leave(c.c)
		c.c = nil
	}
	r.conns = nil
	rc := int64(C.vdb_key_close(r.s, &e[0], 512))
	if rc < 0 {
		C.vdb_key_abandon(r.s)
	}
	r.s, r.d.keys = nil, nil
	return e.of(rc)
}

// KeyConn is one session: SELECT, MULTI, WATCH and SUBSCRIBE belong to it. For one goroutine at a time.
type KeyConn struct {
	r    *Keys
	c    *C.VdbKeyConn
	mu   sync.Mutex
	mail []any
}

// Conn starts a session.
func (r *Keys) Conn() (*KeyConn, error) {
	r.mu.RLock()
	defer r.mu.RUnlock()
	if r.s == nil {
		return nil, errDbClosed
	}
	c := &KeyConn{r: r, c: C.vdb_key_connect(r.s)}
	r.cmu.Lock()
	r.conns[c] = true
	r.cmu.Unlock()
	return c, nil
}

// Close ends the session.
func (c *KeyConn) Close() {
	c.r.mu.RLock()
	defer c.r.mu.RUnlock()
	c.mu.Lock()
	defer c.mu.Unlock()
	if c.c != nil {
		C.vdb_key_leave(c.c)
		c.c = nil
		c.r.cmu.Lock()
		delete(c.r.conns, c)
		c.r.cmu.Unlock()
	}
}

// Do runs one command. Words: string, []byte, int, int64, float64. Answers: nil, string (+OK), int64, []byte, []any, float64, bool, map[string]any;
// an error answer is a KeyError. A command that waits, such as BLPOP, does so in this call; its last argument says how long.
func (c *KeyConn) Do(words ...any) (any, error) {
	var b []byte
	for _, w := range words {
		var t []byte
		switch x := w.(type) {
		case string:
			t = []byte(x)
		case []byte:
			t = x
		case int:
			t = strconv.AppendInt(nil, int64(x), 10)
		case int64:
			t = strconv.AppendInt(nil, x, 10)
		case float64:
			t = strconv.AppendFloat(nil, x, 'g', -1, 64)
		default:
			return nil, fmt.Errorf("vcol: a word of type %T is not possible", w)
		}
		b = append(binary.LittleEndian.AppendUint32(b, uint32(len(t))), t...)
	}
	c.r.mu.RLock()
	defer c.r.mu.RUnlock()
	c.mu.Lock()
	defer c.mu.Unlock()
	if c.c == nil {
		return nil, errDbClosed
	}
	var e dbErr
	var o C.VgoOut
	p, n := dbBytes(b)
	rc := int64(C.vgo_key(c.c, p, n, &o, &e[0], 512))
	a := dbTake(&o)
	if err := e.of(rc); err != nil {
		return nil, err
	}
	if len(a) == 0 {
		return nil, nil // CLIENT REPLY OFF
	}
	v, rest, err := respValue(a)
	if err != nil {
		return nil, err
	}
	for len(rest) > 0 { // SUBSCRIBE a b: an answer for each
		var m any
		if m, rest, err = respValue(rest); err != nil {
			return nil, err
		}
		c.mail = append(c.mail, m)
	}
	if x, ok := v.(KeyError); ok {
		return nil, x
	}
	return v, nil
}

// Receive waits for the next message of the channels this session has subscribed to; nil when wait is over.
func (c *KeyConn) Receive(ctx context.Context, wait time.Duration) (any, error) {
	until := time.Now().Add(wait)
	for {
		if v, ok, err := c.received(); ok || err != nil {
			return v, err
		}
		left := time.Until(until)
		if left <= 0 {
			return nil, nil
		}
		select {
		case <-ctx.Done():
			return nil, ctx.Err()
		case <-time.After(min(left, 5*time.Millisecond)):
		}
	}
}
func (c *KeyConn) received() (any, bool, error) {
	c.r.mu.RLock()
	defer c.r.mu.RUnlock()
	c.mu.Lock()
	defer c.mu.Unlock()
	if c.c == nil {
		return nil, false, errDbClosed
	}
	if len(c.mail) == 0 {
		var o C.VgoOut
		C.vgo_key_mail(c.c, &o)
		for b := dbTake(&o); len(b) > 0; {
			v, rest, err := respValue(b)
			if err != nil {
				return nil, false, err
			}
			c.mail, b = append(c.mail, v), rest
		}
	}
	if len(c.mail) == 0 {
		return nil, false, nil
	}
	v := c.mail[0]
	c.mail = c.mail[1:]
	return v, true, nil
}

var errResp = errors.New("vcol: bad answer")

// respValue reads one value of the protocol RESP, version 2 or 3.
func respValue(b []byte) (any, []byte, error) {
	end := 1
	for end+1 < len(b) && (b[end] != '\r' || b[end+1] != '\n') {
		end++
	}
	if end+1 >= len(b) {
		return nil, nil, errResp
	}
	line, rest := string(b[1:end]), b[end+2:]
	switch b[0] {
	case '+':
		return line, rest, nil
	case '-':
		return KeyError(line), rest, nil
	case '_':
		return nil, rest, nil
	case '#':
		return line == "t", rest, nil
	case '(':
		return line, rest, nil
	case ',':
		f, err := strconv.ParseFloat(line, 64)
		return f, rest, err
	}
	n, err := strconv.ParseInt(line, 10, 64)
	if err != nil {
		return nil, nil, errResp
	}
	switch b[0] {
	case ':':
		return n, rest, nil
	case '$', '=', '!':
		if n < 0 {
			return nil, rest, nil
		}
		if int64(len(rest)) < n+2 {
			return nil, nil, errResp
		}
		if b[0] == '!' {
			return KeyError(rest[:n]), rest[n+2:], nil
		}
		return rest[:n:n], rest[n+2:], nil
	case '*', '~', '>':
		if n < 0 {
			return nil, rest, nil
		}
		out := []any{}
		for ; n > 0; n-- {
			var v any
			if v, rest, err = respValue(rest); err != nil {
				return nil, nil, err
			}
			out = append(out, v)
		}
		return out, rest, nil
	case '%', '|':
		m := map[string]any{}
		for ; n > 0; n-- {
			var k, v any
			if k, rest, err = respValue(rest); err != nil {
				return nil, nil, err
			}
			if v, rest, err = respValue(rest); err != nil {
				return nil, nil, err
			}
			if t, ok := k.([]byte); ok {
				k = string(t)
			}
			m[fmt.Sprint(k)] = v
		}
		return m, rest, nil
	}
	return nil, nil, errResp
}
