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

// FileSystem is folders and files inside one .vcol file, with rights, older versions and tenants. Calls on one FileSystem wait for each other. The names of all options and results stand in
// porting/tools/fs/fs.h; nil: none.
type FileSystem struct{ handle uint64 }

// FileEntry is what Stat and List say of an entry. A Name that is no UTF-8 is empty, and Name64 has its bytes as base64; the same for Target.
type FileEntry struct {
	ID         uint64   `json:"id"`
	Name       string   `json:"name"`
	Name64     string   `json:"name64"`
	Kind       string   `json:"kind"`
	Size       uint64   `json:"size"`
	Mode       string   `json:"mode"`
	Perm       uint64   `json:"perm"`
	Owner      uint64   `json:"owner"`
	Group      uint64   `json:"group"`
	Policy     uint64   `json:"policy"`
	MtimeMs    int64    `json:"mtime_ms"`
	Names      uint64   `json:"names"`
	Attributes bool     `json:"attributes"`
	Versions   bool     `json:"versions"`
	OwnGrants  bool     `json:"own_grants"`
	Rights     []string `json:"rights"`
	Target     string   `json:"target"`
	Target64   string   `json:"target64"`
}

// FileVersion is an older state of a file.
type FileVersion struct {
	No      uint64 `json:"no"`
	Size    uint64 `json:"size"`
	By      uint64 `json:"by"`
	MtimeMs int64  `json:"mtime_ms"`
	SavedMs int64  `json:"saved_ms"`
}

func fsCall(do string, data []byte, options, more map[string]any, result any) ([]byte, error) {
	o := map[string]any{}
	for k, v := range options {
		o[k] = v
	}
	for k, v := range more {
		o[k] = v
	}
	o["do"] = do
	if data != nil && len(data) == 0 { // a slice without bytes may have no address
		o["text"] = ""
		data = nil
	}
	j, err := json.Marshal(o)
	if err != nil {
		return nil, err
	}
	var e dbErr
	var out C.VgoOut
	p, n := dbText(string(j))
	d, nd := dbBytes(data)
	rc := int64(C.vgo_fs(p, n, d, nd, &out, &e[0], 512))
	runtime.KeepAlive(data)
	b := dbTake(&out)
	if err = e.of(rc); err != nil {
		return nil, err
	}
	if result != nil && len(b) > 0 {
		return b, json.Unmarshal(b, result)
	}
	return b, nil
}

// MakeFileSystem makes a new one in a new file. options: mode (linux, mask8, mask16: how the rights of owner, group and others are kept), perm.
func MakeFileSystem(file string, options map[string]any) error {
	_, err := fsCall("make", nil, options, map[string]any{"file": file}, nil)
	return err
}

// OpenFileSystem opens one. options: user (who asks, a name or a number; none: the administrator), read_only, wait_ms, idle_ms, level. Whoever gives a user must have checked who it is: no password is asked for here.
func OpenFileSystem(file string, options map[string]any) (*FileSystem, error) {
	var h struct {
		Handle uint64 `json:"handle"`
	}
	if _, err := fsCall("open", nil, options, map[string]any{"file": file}, &h); err != nil {
		return nil, err
	}
	return &FileSystem{h.Handle}, nil
}

// Ask does anything of porting/tools/fs/fs.h: do and its options, data for put, write and attr_set. The calls below are the usual ones. It gives JSON, or the bytes themselves.
func (f *FileSystem) Ask(do string, data []byte, options map[string]any) ([]byte, error) {
	return fsCall(do, data, options, map[string]any{"handle": f.handle}, nil)
}
func (f *FileSystem) call(do string, data []byte, options, more map[string]any, result any) error {
	more["handle"] = f.handle
	_, err := fsCall(do, data, options, more, result)
	return err
}

// Close gives the file system back.
func (f *FileSystem) Close() error {
	if f.handle == 0 {
		return nil
	}
	err := f.call("close", nil, nil, map[string]any{}, nil)
	f.handle = 0
	return err
}

// Stat is one entry.
func (f *FileSystem) Stat(path string) (FileEntry, error) {
	var r FileEntry
	err := f.call("stat", nil, nil, map[string]any{"path": path}, &r)
	return r, err
}

// List is what is in a folder, by name. options: after (a name), most.
func (f *FileSystem) List(path string, options map[string]any) ([]FileEntry, error) {
	var r []FileEntry
	err := f.call("list", nil, options, map[string]any{"path": path}, &r)
	return r, err
}

// Folder makes a folder. options: mode, perm.
func (f *FileSystem) Folder(path string, options map[string]any) error {
	return f.call("folder", nil, options, map[string]any{"path": path}, nil)
}

// Remove takes an entry away; all: a folder with everything that is in it.
func (f *FileSystem) Remove(path string, all bool) error {
	return f.call("remove", nil, nil, map[string]any{"path": path, "all": all}, nil)
}

// Move gives another name or folder.
func (f *FileSystem) Move(path, to string, replace bool) error {
	return f.call("move", nil, nil, map[string]any{"path": path, "to": to, "replace": replace}, nil)
}

// Link makes a symbolic link.
func (f *FileSystem) Link(path, target string) error {
	return f.call("link", nil, nil, map[string]any{"path": path, "target": target}, nil)
}

// Read is a whole file.
func (f *FileSystem) Read(path string) ([]byte, error) {
	return f.Ask("read", nil, map[string]any{"path": path})
}

// ReadAt is count bytes from start on; fewer at the end of the file.
func (f *FileSystem) ReadAt(path string, start, count int64) ([]byte, error) {
	return f.Ask("read", nil, map[string]any{"path": path, "start": start, "count": count})
}

// Put writes a whole file, new or in the place of the old bytes.
func (f *FileSystem) Put(path string, data []byte) error {
	if data == nil {
		data = []byte{}
	}
	return f.call("put", data, nil, map[string]any{"path": path}, nil)
}

// WriteAt writes a part of a file that is there.
func (f *FileSystem) WriteAt(path string, start int64, data []byte) error {
	if data == nil {
		data = []byte{}
	}
	return f.call("write", data, nil, map[string]any{"path": path, "start": start}, nil)
}

// Cut makes a file so long.
func (f *FileSystem) Cut(path string, size int64) error {
	return f.call("cut", nil, nil, map[string]any{"path": path, "size": size}, nil)
}

// KeepVersions says how many older states of each file are kept; 0: none.
func (f *FileSystem) KeepVersions(most int) error {
	return f.call("versions_keep", nil, nil, map[string]any{"most": most}, nil)
}

// Versions are the older states of a file.
func (f *FileSystem) Versions(path string) ([]FileVersion, error) {
	var r []FileVersion
	err := f.call("versions", nil, nil, map[string]any{"path": path}, &r)
	return r, err
}

// ReadVersion is one of them.
func (f *FileSystem) ReadVersion(path string, no uint64) ([]byte, error) {
	return f.Ask("version_read", nil, map[string]any{"path": path, "no": no})
}

// RestoreVersion makes it the newest state again.
func (f *FileSystem) RestoreVersion(path string, no uint64) error {
	return f.call("version_restore", nil, nil, map[string]any{"path": path, "no": no}, nil)
}

// Git works on code in a folder, kept with the git that the user has installed and switched on: {"do":"on"} once, then {"do":"make","folder":"/code"}, "save", "log" .. See
// utils/versioning/external/git/git.h.
func (f *FileSystem) Git(command map[string]any) (json.RawMessage, error) {
	return f.Ask("git", nil, map[string]any{"ask": command})
}

// Code checks, builds, tests and runs code in a folder with the compilers that the user has installed and switched on: {"do":"on","name":"all"} once, then {"do":"trust","folder":"/code"}, "build", "test",
// "run" .. See utils/versioning/external/code/code.h. The program vcol sets the locks: it has to be named in VCOL_BOX.
func (f *FileSystem) Code(command map[string]any) (json.RawMessage, error) {
	return f.Ask("code", nil, map[string]any{"ask": command})
}
