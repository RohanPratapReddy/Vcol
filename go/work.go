package vcol

/*
#cgo pkg-config: vcol
#include <vcol.h>
#include <porting/golang/goport.h>

// both are Go functions, see workexport.go
extern int64_t vcolGoWorkRun(uintptr_t ctx);
extern void vcolGoWorkOver(uintptr_t ctx, int64_t rc);

static int vcolGoSubmit(const char *o, uint64_t n, uintptr_t ctx, VgoOut *out, char *err, size_t errlen) {
	return vgo_submit(o, n, vcolGoWorkRun, vcolGoWorkOver, ctx, out, err, errlen);
}
*/
import "C"
import (
	"context"
	"encoding/json"
	"os"
	"reflect"
	"runtime/cgo"
	"sync"
	"time"
)

// The workers of the library: whole tasks in its own threads. The names of all tasks, of their options and results stand in workers/workport.h. A program in Go does not tell a
// library that it ends, and Go has no place where a package could ask for it: put the program into Main, and use Exit in place of os.Exit.

// Task is one that Work started.
type Task struct {
	ID     uint64
	done   chan struct{}
	result json.RawMessage
	err    error
}

// ErrCancelled is the error of a task that was cancelled: as VU_E_ codes end at -15, no other error has its code.
const ErrCancelled = -1004

var works = struct {
	sync.Mutex
	open    map[uint64]*Task
	running bool
}{open: map[uint64]*Task{}}

func workCall(what C.int, options any) ([]byte, error) {
	var j []byte
	if options != nil {
		var err error
		if j, err = json.Marshal(options); err != nil {
			return nil, err
		}
	}
	var e dbErr
	var o C.VgoOut
	p, n := dbText(string(j))
	rc := int64(C.vgo_work(what, p, n, &o, &e[0], 512))
	return dbTake(&o), e.of(rc)
}

// Work starts a task and returns at once: Work("append", map[string]any{"path": "sales.vcol", "rows": rows}). Changes of one file are done in the order in which they were
// started. An error for which Busy is true: too much is waiting; try again later.
func Work(op string, options map[string]any) (*Task, error) {
	o := map[string]any{}
	for k, v := range options {
		o[k] = v
	}
	o["op"], o["next"] = op, true
	works.Lock() // its result cannot be looked for before it is in the map
	defer works.Unlock()
	b, err := workCall(C.VCOL_WORK_START, o)
	if err != nil {
		return nil, err
	}
	var s struct {
		Task uint64 `json:"task"`
	}
	if err = json.Unmarshal(b, &s); err != nil {
		return nil, err
	}
	t := &Task{ID: s.Task, done: make(chan struct{})}
	works.open[t.ID] = t
	if !works.running {
		works.running = true
		go workResults()
	}
	return t, nil
}

// workResults takes the results of all tasks: one thread waits, however many there are. It ends when none is left.
func workResults() {
	for {
		b, err := workCall(C.VCOL_WORK_NEXT, nil)
		var r struct {
			Task   uint64          `json:"task"`
			OK     bool            `json:"ok"`
			Result json.RawMessage `json:"result"`
			Code   int             `json:"code"`
			Error  string          `json:"error"`
		}
		if err == nil {
			err = json.Unmarshal(b, &r)
		}
		works.Lock()
		if err != nil {
			for id, t := range works.open {
				t.err = err
				close(t.done)
				delete(works.open, id)
			}
		}
		t := works.open[r.Task]
		delete(works.open, r.Task)
		if r.Task == 0 && len(works.open) == 0 {
			works.running = false
			works.Unlock()
			return
		}
		works.Unlock()
		if t == nil {
			continue
		}
		if t.result = r.Result; !r.OK {
			t.err = &DbError{Code: r.Code, Message: r.Error}
		}
		close(t.done)
	}
}

// workFunc is what the two functions in workexport.go get.
type workFunc struct {
	f   func() error
	t   *Task
	ran bool
	err error
}

// Blocks asks for what a frontend like a spreadsheet needs: formulas, filters, sorting, groups, pivots, lookups and the data of charts, over a table of any size. The file at path is only read. {"do":
// "catalog"} names all functions, steps, conditions and charts, and needs no path. Commands and answers: utils/blocks/blocks.h.
func Blocks(ctx context.Context, path string, command map[string]any) (json.RawMessage, error) {
	o := map[string]any{"command": command}
	if path != "" {
		o["path"] = path
	}
	t, err := Work("blocks", o)
	if err != nil {
		return nil, err
	}
	return t.Wait(ctx)
}

// Dataset asks for or changes what people say about the data of a file: descriptions of its tables, summaries, inputs, sheets and pages. They lie beside it in NAME.dvcol. "do" of the command: list, get, uses,
// save, drop or rename. Commands and answers: utils/dataset/dataset.h.
func Dataset(ctx context.Context, path string, command map[string]any) (json.RawMessage, error) {
	t, err := Work("dataset", map[string]any{"path": path, "command": command})
	if err != nil {
		return nil, err
	}
	return t.Wait(ctx)
}

// Config asks for what lies in the Config.vcol of a folder, the file that holds what belongs to its data: programs, pages, histories, lookup files. path: the folder or a file in it. "do" of the command:
// list, check, out, take, drop or tidy. Commands and answers: utils/config/config.h.
func Config(ctx context.Context, path string, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "config", map[string]any{"path": path, "command": command})
}

// Package makes and opens NAME.pkg.vcol: data and all that belongs to them as one file, to send or keep. "do": pack, list, check, unpack or join. Commands and answers: utils/package/package.h.
func Package(ctx context.Context, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "package", map[string]any{"command": command})
}

// Nested asks about a Vcol file that lies in another one: "do": info, verify, open (gives a name that Open and all functions that read take in this process) or close. Its place: "files.data[7]", also
// several deep with "::" between them. Commands and answers: utils/nested/nested.h.
func Nested(ctx context.Context, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "nested", map[string]any{"command": command})
}

// Autosave says when waiting changes are saved, for a file or as the default: {"do":"show|on|off|set|reset","path","after_ms","every_ms"}, see utils/autosave/autosave.h.
func Autosave(ctx context.Context, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "autosave", map[string]any{"command": command})
}

// View looks at and changes files that are no tables: Markdown, bytes, texts, Word, PDF. {"do":"open","path","place","kind","change"} gives "view", a number for {"do":"ask","view","ask":{"do":..}} and
// {"do":"close","view"}; also "kind" and "list". See utils/viewing/viewing.h and the headers in utils/viewers.
func View(ctx context.Context, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "view", map[string]any{"command": command})
}

// Link opens files in a .vcol in other programs of this computer and brings them back. "do": apps, open, list, state, take or close, see utils/viewers/linker.h.
func Link(ctx context.Context, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "link", map[string]any{"command": command})
}

// Office works on documents, tables and slides through a LibreOffice that the user has installed and switched on. "do": state, on, off, kinds, convert, view or close, see
// utils/viewers/external/libreoffice/libreoffice.h.
func Office(ctx context.Context, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "office", map[string]any{"command": command})
}

// Ffmpeg works on films and sounds through an ffmpeg of the user, see utils/viewers/external/ffmpeg/ffmpeg.h.
func Ffmpeg(ctx context.Context, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "ffmpeg", map[string]any{"command": command})
}

// Search looks for patterns in texts, files, archives, file systems, tables and their versions. "do": check, find, count or replace, see utils/viewers/regex/regex.h.
func Search(ctx context.Context, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "search", map[string]any{"command": command})
}

// Seals: Seals of files: who wrote it, unchanged since, and hidden or encrypted if wanted. what: "keygen" (key, pub), "seal" (path, key; to, level, out), "info", "check",
// "unseal" (path, key), "open" (path, key): a name that everything that reads takes, "close" (seal) or "forget". Commands and answers: porting/tools/connect/connect.h.
func Seals(ctx context.Context, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "seal", map[string]any{"command": command})
}

// Users: The encrypted file of users: "place", "init", "list", "add", "set", "remove", "check" (user, password), "rekey", "providers", "provider", "remove_provider",
// "protect", "unprotect" (path) and "unlock" (path); all but place with key. Commands and answers: porting/tools/connect/connect.h.
func Users(ctx context.Context, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "users", map[string]any{"command": command})
}

// Replica: Live copies of a database file: "init" (path, node), "status", "wait", "promote", "leave", "serve" (path, socket) and "follow" (path, node, socket) until "stop"
// (replica), "list". Commands and answers: porting/tools/connect/connect.h.
func Replica(ctx context.Context, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "replica", map[string]any{"command": command})
}

// Folder: A folder of files as one table with its states: "list", "read", "add", "remove", "compact", "vacuum"; "files" below folders such as day=2026-12-30, and "name" for
// such a folder. Commands and answers: porting/tools/connect/connect.h.
func Folder(ctx context.Context, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "folder", map[string]any{"command": command})
}

// Mount: The file system in a .vcol file as a folder of this computer: "open" (path, at), "close" (mount or at), "list". Commands and answers:
// porting/tools/connect/connect.h.
func Mount(ctx context.Context, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "mount", map[string]any{"command": command})
}

// Lease: A lock that runs out by itself: "take" (path, ms), "renew", "check", "drop" (lease). Commands and answers: porting/tools/connect/connect.h.
func Lease(ctx context.Context, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "lease", map[string]any{"command": command})
}

// Channel: Values from task to task, first in, first out: "new" (size), "send" (channel, value, ms), "receive" (channel, ms), "close", "free". Commands and answers:
// porting/tools/connect/connect.h.
func Channel(ctx context.Context, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "channel", map[string]any{"command": command})
}

// Tidy: Files by their age: path, rules [{files, days, then: "remove", "move" (to), "compact" or "tell"}]; only with apply something is changed. Files of a dataset or of a
// set are never touched. Commands and answers: porting/tools/connect/connect.h.
func Tidy(ctx context.Context, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "tidy", map[string]any{"command": command})
}

// Nodes: Parts of one tree or graph of a table, without reading its whole column: "tree", "children", "subtree", "values", "graph", "near", "touching"; path, column, row,
// node. Commands and answers: porting/tools/connect/connect.h.
func Nodes(ctx context.Context, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "nodes", map[string]any{"command": command})
}

// Far: A file on another computer, read there in place: "open" (address, key, server, path) gives a name that everything that reads takes, until "close" (far). Commands and
// answers: porting/tools/connect/connect.h.
func Far(ctx context.Context, options map[string]any) (json.RawMessage, error) {
	return asked(ctx, "net", options)
}

// Machine: A state machine in a cell, what its definition says; nothing is run: "next" (path, column, row, state; event, value or waited_ms) or "doubts". Commands and
// answers: porting/tools/connect/parts.h.
func Machine(ctx context.Context, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "machine", map[string]any{"command": command})
}

// Graphs: Trees and graphs of other programs: "in" (from, path), "out" (path, to), "of" (edges, nodes, path): a graph from tables, "tree" (parents, path). Nothing in such a
// file is run. Commands and answers: porting/tools/connect/parts.h.
func Graphs(ctx context.Context, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "graphs", map[string]any{"command": command})
}

// About: About a table or a file: "schema", "personal", "compare" (with), "check" (schema), "advice", "note", "set_note", "undo", "split" (to, rows), "domain", "phone",
// "yaml", "keygen" (key, pub), "crash" (to), "crash_off". Commands and answers: porting/tools/connect/parts.h.
func About(ctx context.Context, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "about", map[string]any{"command": command})
}

// Addon: The add-ons that the user has: "list", "table", "test", "off", "remove" (name) or "run" (name, operation, path). Only the program vcol takes one in or switches it
// on. Commands and answers: porting/tools/connect/parts.h.
func Addon(ctx context.Context, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "addon", map[string]any{"command": command})
}

// Files: many files at the same time: "check", "verify", "digest" or "count"; paths, or path (a folder) with pattern. Commands and answers: porting/tools/connect/parts.h.
func Files(ctx context.Context, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "files", map[string]any{"command": command})
}

// Identity: Which file it is, whatever it is called: path; "do": "show", or "new": one of two copies made by hand becomes a file of its own. Commands and answers: utils/identity/identity.h.
func Identity(ctx context.Context, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "identity", map[string]any{"command": command})
}

// Filelog: What was done with a file and how that went: path; "do": "on", "off", "state", "list" (limit, level, from, to), "flush" or "discard". Commands and answers: utils/filelog/filelog.h.
func Filelog(ctx context.Context, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "filelog", map[string]any{"command": command})
}

// Descriptions: What people say about an archive, versions or a file system: path, of; "do": "list" (check), "get" (number), "save" (revision, objects) or "drop" (revision, numbers).
// Commands and answers: utils/notes/notes.h.
func Descriptions(ctx context.Context, command map[string]any) (json.RawMessage, error) {
	return asked(ctx, "descriptions", map[string]any{"command": command})
}

func asked(ctx context.Context, op string, options map[string]any) (json.RawMessage, error) {
	t, err := Work(op, options)
	if err != nil {
		return nil, err
	}
	return t.Wait(ctx)
}

// Excel reads and writes workbooks: do "sheets" (from): the sheets of a workbook; "import" (from, path; sheet, table, database, every, no_names): sheets to a plain file or to tables; "export" (path, to;
// tables, columns, count, database, cut, replace): every table a sheet. Work("excel", ..) is the same as a task.
func Excel(ctx context.Context, do string, options map[string]any) (json.RawMessage, error) {
	o := map[string]any{"do": do}
	for k, v := range options {
		o[k] = v
	}
	t, err := Work("excel", o)
	if err != nil {
		return nil, err
	}
	return t.Wait(ctx)
}

// Tables works with the tables of one plain file: do "list", "add" (table; rows or from), "drop" (table), "rename" (table, to), "pack" (files; append, replace) or "unpack" (to; tables,
// replace). Options and answers: db/tables.h. TableAddress is the path under which Open, NewWriter and the others find one of them; a new one is made by a Writer with its address.
func Tables(ctx context.Context, do, path string, options map[string]any) (json.RawMessage, error) {
	o := map[string]any{}
	for k, v := range options {
		o[k] = v
	}
	o["do"], o["path"] = do, path
	t, err := Work("tables", o)
	if err != nil {
		return nil, err
	}
	return t.Wait(ctx)
}

// History is what was done to a file, kept beside it in NAME.vcol.hist; a file has none until it is switched on. do "on" (most), "off", "state" or "list" (table, kind, who, from, to, skip, limit),
// the newest first. Options and answers: utils/history/history.h.
func History(ctx context.Context, do, path string, options map[string]any) (json.RawMessage, error) {
	o := map[string]any{}
	for k, v := range options {
		o[k] = v
	}
	o["do"], o["path"] = do, path
	t, err := Work("history", o)
	if err != nil {
		return nil, err
	}
	return t.Wait(ctx)
}

// Partitions works with tables cut into many files, by rows, by columns or both. path is the lookup file of the set, NAME.ptn.lku. do "write" (table; rows or from; split, column_sets),
// "append", "update" (start), "delete" (ids, or start and count), "read" (columns, ids or start and count), "export" (to), "where", "pack" (files: all their tables into one file of the set), "list", "create", "limits", "clean" or
// "rebuild". Options and answers: utils/partitions/sets.h. Work("partitions", ..) is the same as a task.
func Partitions(ctx context.Context, do, path string, options map[string]any) (json.RawMessage, error) {
	o := map[string]any{}
	for k, v := range options {
		o[k] = v
	}
	o["do"], o["path"] = do, path
	t, err := Work("partitions", o)
	if err != nil {
		return nil, err
	}
	return t.Wait(ctx)
}

// WorkFunc runs any function as a task on a thread of the library, so that every call of this package can be one: WorkFunc("sales.vcol", func() error { .. }). Tasks with the same
// path run one after the other; "": no order. What f uses must stay as it is until the end; WorkWith copies it. A panic in f is the error of the task.
//
// How much memory f holds is not known here, so the free memory of the computer decides: an error for which Busy is true means that little is left; try again when some are done.
func WorkFunc(path string, f func() error) (*Task, error) { return workStart(path, 0, f) }

func workStart(path string, bytes int64, f func() error) (*Task, error) {
	o := map[string]any{}
	if path != "" {
		o["path"] = path
	}
	if bytes > 0 {
		o["bytes"] = bytes
	}
	j, err := json.Marshal(o)
	if err != nil {
		return nil, err
	}
	t := &Task{done: make(chan struct{})}
	h := cgo.NewHandle(&workFunc{f: f, t: t})
	var e dbErr
	var out C.VgoOut
	p, n := dbText(string(j))
	if err := e.of(int64(C.vcolGoSubmit(p, n, C.uintptr_t(h), &out, &e[0], 512))); err != nil {
		h.Delete()
		return nil, err
	}
	var s struct {
		Task uint64 `json:"task"`
	}
	err = json.Unmarshal(dbTake(&out), &s)
	t.ID = s.Task
	return t, err
}

// WorkWith is WorkFunc with data that is copied before it returns: slices, arrays, maps and structs of them. The caller may change its own at once. Pointers, channels and
// fields that are not exported still lead to the same data.
func WorkWith[T any](path string, data T, f func(T) error) (*Task, error) {
	v := reflect.ValueOf(&data).Elem()
	bytes := int64(1)
	v.Set(workOwn(v, &bytes))
	return workStart(path, bytes, func() error { return f(data) })
}

// bytes: what the copies hold, for the limit of what may wait
func workOwn(v reflect.Value, bytes *int64) reflect.Value {
	switch v.Kind() {
	case reflect.String:
		*bytes += int64(v.Len())
	case reflect.Slice:
		if v.IsNil() {
			return v
		}
		c := reflect.MakeSlice(v.Type(), v.Len(), v.Len())
		reflect.Copy(c, v)
		*bytes += int64(v.Len()) * int64(v.Type().Elem().Size())
		if workDeep(v.Type().Elem()) {
			for k := 0; k < v.Len(); k++ {
				c.Index(k).Set(workOwn(v.Index(k), bytes))
			}
		}
		return c
	case reflect.Array:
		c := reflect.New(v.Type()).Elem()
		c.Set(v)
		if workDeep(v.Type().Elem()) {
			for k := 0; k < v.Len(); k++ {
				c.Index(k).Set(workOwn(v.Index(k), bytes))
			}
		}
		return c
	case reflect.Map:
		if v.IsNil() {
			return v
		}
		c := reflect.MakeMapWithSize(v.Type(), v.Len())
		*bytes += int64(v.Len()) * int64(v.Type().Key().Size()+v.Type().Elem().Size())
		for i := v.MapRange(); i.Next(); {
			c.SetMapIndex(i.Key(), workOwn(i.Value(), bytes))
		}
		return c
	case reflect.Struct:
		c := reflect.New(v.Type()).Elem()
		c.Set(v)
		for k := 0; k < v.NumField(); k++ {
			if c.Field(k).CanSet() {
				c.Field(k).Set(workOwn(v.Field(k), bytes))
			}
		}
		return c
	case reflect.Interface:
		if v.IsNil() {
			return v
		}
		c := reflect.New(v.Type()).Elem()
		c.Set(workOwn(v.Elem(), bytes))
		return c
	}
	return v
}
func workDeep(t reflect.Type) bool {
	switch t.Kind() {
	case reflect.String, reflect.Slice, reflect.Array, reflect.Map, reflect.Struct, reflect.Interface:
		return true
	}
	return false
}

// End waits until everything that was started is done: tasks, clean-up of old values, the log.
func End() error {
	_, err := workCall(C.VCOL_WORK_END, nil)
	if e := LogClose(); err == nil {
		err = e
	}
	return err
}

// Main is the whole program: func main() { vcol.Main(run) }. When run returns or panics, End is called.
func Main(run func()) {
	defer End()
	run()
}

// Exit is os.Exit after End. log.Fatal and os.Exit themselves do not wait for anything.
func Exit(code int) {
	End()
	os.Exit(code)
}

// Done is closed when the result is there.
func (t *Task) Done() <-chan struct{} { return t.done }

// Wait gives the result as JSON. The end of ctx ends the wait, not the task.
func (t *Task) Wait(ctx context.Context) (json.RawMessage, error) {
	select {
	case <-t.done:
		return t.result, t.err
	case <-ctx.Done():
		return nil, ctx.Err()
	}
}

// Cancel: true when the task had not begun, and will not. A change that has begun is never broken off.
func (t *Task) Cancel() bool {
	b, err := workCall(C.VCOL_WORK_CANCEL, map[string]uint64{"task": t.ID})
	var r struct {
		Cancelled bool `json:"cancelled"`
	}
	return err == nil && json.Unmarshal(b, &r) == nil && r.Cancelled
}

// WorkState says how many threads and tasks there are, and how many may run now, as JSON: that follows what others leave free.
func WorkState() (json.RawMessage, error) { return workCall(C.VCOL_WORK_STATE, nil) }

// WorkLimits sets the most that is taken, whatever is free: threads that calculate, tasks that may wait for the disk, bytes held for tasks that wait. 0: as measured.
func WorkLimits(calculate, wait int, bytes int64) error {
	_, err := workCall(C.VCOL_WORK_LIMITS, map[string]int64{"calculate": int64(calculate), "wait": int64(wait), "bytes": bytes})
	return err
}

// WorkDrain waits until everything that was started is done, below 0: as long as it takes. It returns how many tasks are left when the time is over.
func WorkDrain(wait time.Duration) (int, error) {
	ms := int64(-1)
	if wait >= 0 {
		ms = wait.Milliseconds()
	}
	b, err := workCall(C.VCOL_WORK_DRAIN, map[string]int64{"ms": ms})
	var r struct {
		Left int `json:"left"`
	}
	if err == nil {
		err = json.Unmarshal(b, &r)
	}
	return r.Left, err
}
