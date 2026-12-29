package vcol

/*
#cgo pkg-config: vcol
#include <vcol.h>
#include <porting/golang/goport.h>
*/
import "C"
import (
	"encoding/json"
	"runtime"
)

// Archive is a whole folder as one file, which can be read and changed while it stays packed. Calls on one Archive wait for each other. The names of all options stand in
// porting/tools/archive/archive.h; nil: none.
type Archive struct{ handle uint64 }

// ArchiveNote is one file with which something went wrong while the rest was done.
type ArchiveNote struct {
	Path  string `json:"path"`
	Code  int    `json:"code"`
	Name  string `json:"name"`
	Error string `json:"error"`
}

// ArchiveReport says what a call did. Look at Notes: the call itself is no error when single files are left out.
type ArchiveReport struct {
	Files  uint64        `json:"files"`
	Bytes  uint64        `json:"bytes"`
	Packed uint64        `json:"packed"`
	Notes  []ArchiveNote `json:"notes"`
}

// ArchiveEntry is a file, folder, symlink or hardlink. A Path that is no UTF-8 is empty, and Path64 has its bytes as base64. Content: the same number, the same bytes.
type ArchiveEntry struct {
	Path    string `json:"path"`
	Path64  string `json:"path64"`
	Kind    string `json:"kind"`
	Size    uint64 `json:"size"`
	Mode    uint32 `json:"mode"`
	MtimeMs int64  `json:"mtime_ms"`
	Content uint64 `json:"content"`
	Target  string `json:"target"`
}

// ArchiveHit is a line that Grep found.
type ArchiveHit struct {
	Path   string `json:"path"`
	Line   uint64 `json:"line"`
	At     uint64 `json:"at"`
	Text   string `json:"text"`
	Text64 string `json:"text64"`
}

func archiveCall(do string, data []byte, options map[string]any, more map[string]any, result any) ([]byte, error) {
	o := map[string]any{}
	for k, v := range options {
		o[k] = v
	}
	for k, v := range more {
		o[k] = v
	}
	o["do"] = do
	j, err := json.Marshal(o)
	if err != nil {
		return nil, err
	}
	var e dbErr
	var out C.VgoOut
	p, n := dbText(string(j))
	d, nd := dbBytes(data)
	rc := int64(C.vgo_archive(p, n, d, nd, &out, &e[0], 512))
	runtime.KeepAlive(data)
	b := dbTake(&out)
	if err = e.of(rc); err != nil {
		return nil, err
	}
	if result != nil {
		return b, json.Unmarshal(b, result)
	}
	return b, nil
}

// PackArchive packs the folder dir into a new file. Every file comes back byte for byte; that is proved before the file is there.
func PackArchive(dir, path string, options map[string]any) (ArchiveReport, error) {
	var r ArchiveReport
	_, err := archiveCall("pack", nil, options, map[string]any{"from": dir, "path": path}, &r)
	return r, err
}

// RepackArchive makes it as small as a new one; to: into another file, "": in its place. Nobody may have it open.
func RepackArchive(path, to string, options map[string]any) error {
	m := map[string]any{"path": path}
	if to != "" {
		m["to"] = to
	}
	_, err := archiveCall("repack", nil, options, m, nil)
	return err
}

// IsArchive says whether the file is an archive.
func IsArchive(path string) bool {
	var yes bool
	_, err := archiveCall("is", nil, nil, map[string]any{"path": path}, &yes)
	return err == nil && yes
}

// OpenArchive opens an archive; write: for changes too. One from somebody else: options "untrusted": true, and "seal_keys", "seal_password", "need_seal", "min_seal";
// a process that is locked in reads it then (BoxProgram). Close it: removed bytes leave the file then at the latest.
func OpenArchive(path string, write bool, options map[string]any) (*Archive, error) {
	var h struct {
		Handle uint64 `json:"handle"`
	}
	if _, err := archiveCall("open", nil, options, map[string]any{"path": path, "write": write}, &h); err != nil {
		return nil, err
	}
	return &Archive{h.Handle}, nil
}

func (a *Archive) call(do string, data []byte, options, more map[string]any, result any) ([]byte, error) {
	if more == nil {
		more = map[string]any{}
	}
	more["handle"] = a.handle
	return archiveCall(do, data, options, more, result)
}

// Close gives the archive back. An open transaction is given up.
func (a *Archive) Close() error {
	if a.handle == 0 {
		return nil
	}
	_, err := a.call("close", nil, nil, nil, nil)
	a.handle = 0
	return err
}

// List is what is in the folder name; "": the root. depth 0: everything below it, 1: only what is right in it.
func (a *Archive) List(name string, depth int) ([]ArchiveEntry, error) {
	var r []ArchiveEntry
	_, err := a.call("list", nil, nil, map[string]any{"name": name, "depth": depth}, &r)
	return r, err
}

// Stat is one entry.
func (a *Archive) Stat(name string) (ArchiveEntry, error) {
	var r ArchiveEntry
	_, err := a.call("stat", nil, nil, map[string]any{"name": name}, &r)
	return r, err
}

// Find gives names that fit: * stays in one folder, ** does not.
func (a *Archive) Find(pattern string) ([]ArchiveEntry, error) {
	var r []ArchiveEntry
	_, err := a.call("find", nil, nil, map[string]any{"pattern": pattern}, &r)
	return r, err
}

// Grep gives the lines that hold text. options: name (a folder), nocase, binary, most.
func (a *Archive) Grep(text string, options map[string]any) ([]ArchiveHit, error) {
	var r []ArchiveHit
	_, err := a.call("grep", nil, options, map[string]any{"text": text}, &r)
	return r, err
}

// Read is the whole file. Only what it needs is unpacked.
func (a *Archive) Read(name string) ([]byte, error) {
	return a.call("read", nil, nil, map[string]any{"name": name}, nil)
}

// ReadAt is count bytes from start on; fewer at the end of the file.
func (a *Archive) ReadAt(name string, start, count int64) ([]byte, error) {
	return a.call("read", nil, nil, map[string]any{"name": name, "start": start, "count": count}, nil)
}

// Put adds or replaces a file. options: mode, mtime_ms, only_if (the Content it must have now), ..
func (a *Archive) Put(name string, data []byte, options map[string]any) (ArchiveReport, error) {
	if data == nil {
		data = []byte{}
	}
	if len(data) == 0 { // a slice without bytes may have no address
		options = withText(options)
		data = nil
	}
	var r ArchiveReport
	_, err := a.call("put", data, options, map[string]any{"name": name}, &r)
	return r, err
}
func withText(options map[string]any) map[string]any {
	o := map[string]any{"text": ""}
	for k, v := range options {
		o[k] = v
	}
	return o
}

// PutFrom adds or replaces a file, or a folder with all in it, from the disk.
func (a *Archive) PutFrom(name, from string, options map[string]any) (ArchiveReport, error) {
	var r ArchiveReport
	_, err := a.call("put", nil, options, map[string]any{"name": name, "from": from}, &r)
	return r, err
}

// Remove takes files away, and folders with all in them.
func (a *Archive) Remove(names ...string) (ArchiveReport, error) {
	var r ArchiveReport
	_, err := a.call("remove", nil, nil, map[string]any{"names": names}, &r)
	return r, err
}

// Move gives another name or folder.
func (a *Archive) Move(from, to string) error {
	_, err := a.call("move", nil, nil, map[string]any{"from": from, "to": to}, nil)
	return err
}

// Unpack writes names, or everything, into the folder dir. options: replace, links_out, restore, setuid, flat.
func (a *Archive) Unpack(dir string, options map[string]any, names ...string) (ArchiveReport, error) {
	m := map[string]any{"to": dir}
	if len(names) > 0 {
		m["names"] = names
	}
	var r ArchiveReport
	_, err := a.call("unpack", nil, options, m, &r)
	return r, err
}

// Info is how many files, bytes, .. it has.
func (a *Archive) Info() (map[string]any, error) {
	var r map[string]any
	_, err := a.call("info", nil, nil, nil, &r)
	return r, err
}

// Test reads every byte; damaged files are in Notes.
func (a *Archive) Test() (ArchiveReport, error) {
	var r ArchiveReport
	_, err := a.call("test", nil, nil, nil, &r)
	return r, err
}

// Clean takes the bytes of removed files out of the archive now.
func (a *Archive) Clean() error {
	_, err := a.call("clean", nil, nil, nil, nil)
	return err
}

// Refresh shows the newest state from now on; true: it is another one.
func (a *Archive) Refresh() (bool, error) {
	var newer bool
	_, err := a.call("refresh", nil, nil, nil, &newer)
	return newer, err
}

// Change makes all changes of f one: all or nothing. An error or a panic in f takes them back. An error for which Conflict is true: somebody changed the same files: begin again.
func (a *Archive) Change(f func() error) error {
	if _, err := a.call("begin", nil, nil, nil, nil); err != nil {
		return err
	}
	done := false
	defer func() {
		if !done {
			_, _ = a.call("rollback", nil, nil, nil, nil)
		}
	}()
	if err := f(); err != nil {
		return err
	}
	if _, err := a.call("commit", nil, nil, nil, nil); err != nil {
		return err
	}
	done = true
	return nil
}
