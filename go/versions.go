package vcol

/*
#cgo pkg-config: vcol
#include <vcol.h>
#include <porting/golang/goport.h>
*/
import "C"
import "encoding/json"

// VersionTree is the versions of a table, a database file or a set of partition files, as branches: sales.ver.lku and the folder sales.versions stand beside sales.vcol. A version is named by its
// number or a text: "dev" (the newest of a branch), a label, "dev~2" (two before), "" (the newest of the open branch); Open("sales.vcol@dev") reads one like a file. They have nothing to do with
// the versions inside one file. Nothing stays open between calls. The names of all options and results stand in porting/tools/version/version.h; nil: none.
type VersionTree struct{ Path string }

// VersionResult says what a merge or something like it did. Waits: nothing has changed yet: Conflicts, Resolve, then Finish or Stop.
type VersionResult struct {
	Version   uint64          `json:"version"`
	Versions  uint64          `json:"versions"`
	Conflicts uint64          `json:"conflicts"`
	Waits     bool            `json:"waits"`
	Forward   bool            `json:"forward"`
	Details   json.RawMessage `json:"details"`
}

// Permissions say what may be done with a file. They keep programs from mistakes, not people from the file. Differ: how many files of a set allow something else.
type Permissions struct {
	Permissions    string `json:"permissions"`
	Name           string `json:"name"`
	Bits           uint8  `json:"bits"`
	VersionsInside bool   `json:"versions_inside"`
	Signed         bool   `json:"signed"`
	Sealed         bool   `json:"sealed"`
	Files          uint64 `json:"files"`
	Differ         uint64 `json:"differ"`
}

func familyCall(perms bool, do, path string, options, more map[string]any, result any) error {
	o := map[string]any{}
	for k, v := range options {
		o[k] = v
	}
	for k, v := range more {
		if v != nil && (v != "" || k == "from" || k == "version") {
			o[k] = v
		}
	}
	o["do"], o["path"] = do, path
	j, err := json.Marshal(o)
	if err != nil {
		return err
	}
	var e dbErr
	var out C.VgoOut
	p, n := dbText(string(j))
	var rc int64
	if perms {
		rc = int64(C.vgo_perms(p, n, &out, &e[0], 512))
	} else {
		rc = int64(C.vgo_versions(p, n, &out, &e[0], 512))
	}
	b := dbTake(&out)
	if err = e.of(rc); err != nil {
		return err
	}
	if result != nil && len(b) > 0 {
		return json.Unmarshal(b, result)
	}
	return nil
}

// GetPermissions says what may be done with a file.
func GetPermissions(path string) (Permissions, error) {
	var r Permissions
	err := familyCall(true, "get", path, nil, nil, &r)
	return r, err
}

// SetPermissions changes it. options: to, allow, deny (a name such as "readonly", or letters of rwacduvp), versions_inside, drop_versions, now, unsign.
func SetPermissions(path string, options map[string]any) (Permissions, error) {
	var r Permissions
	err := familyCall(true, "set", path, options, nil, &r)
	return r, err
}

// InitVersions begins the versions of a dataset. options: branch, author, note, most_diffs, most_percent, ecc.
func InitVersions(path string, options map[string]any) (VersionTree, error) {
	v := VersionTree{path}
	return v, v.Call("init", options, nil, nil)
}

// VersionsExist says whether a dataset has versions beside it.
func VersionsExist(path string) bool {
	var yes bool
	err := VersionTree{path}.Call("is", nil, nil, &yes)
	return err == nil && yes
}

// Call is any call of tools/version/version.h by its name. more: options too, of which empty ones are left out. result: nil, or where the JSON goes.
func (v VersionTree) Call(do string, options, more map[string]any, result any) error {
	return familyCall(false, do, v.Path, options, more, result)
}

// Find is the number of a version.
func (v VersionTree) Find(version any) (uint64, error) {
	var r struct {
		X uint64 `json:"version"`
	}
	err := v.Call("find", nil, map[string]any{"version": version}, &r)
	return r.X, err
}

// Address is what Open takes for a table of a version; "": the table has no rows. table, database "": the only one.
func (v VersionTree) Address(version any, table, database string) (string, error) {
	var r struct {
		X string `json:"address"`
	}
	err := v.Call("address", nil, map[string]any{"version": version, "table": table, "database": database}, &r)
	return r.X, err
}

// Work is the file to change; Commit makes a version of it.
func (v VersionTree) Work(branch string) (string, error) {
	var r struct {
		X string `json:"path"`
	}
	err := v.Call("work", nil, map[string]any{"branch": branch}, &r)
	return r.X, err
}

// Tables are the tables of a version.
func (v VersionTree) Tables(version any) ([]map[string]any, error) {
	var r []map[string]any
	err := v.Call("tables", nil, map[string]any{"version": version}, &r)
	return r, err
}

// File is a complete ordinary file: path, temporary (then remove it after use).
func (v VersionTree) File(version any) (map[string]any, error) {
	var r map[string]any
	err := v.Call("file", nil, map[string]any{"version": version}, &r)
	return r, err
}

// Export writes a version into a file.
func (v VersionTree) Export(to string, version any, replace bool) error {
	return v.Call("export", nil, map[string]any{"to": to, "version": version, "replace": replace}, nil)
}

// Commit makes a version of the working file: version, changed. options: branch, author, complete, checkpoint.
func (v VersionTree) Commit(note string, options map[string]any) (map[string]any, error) {
	var r map[string]any
	err := v.Call("commit", options, map[string]any{"note": note}, &r)
	return r, err
}

// Discard puts the working file back to the newest version. options: branch, database, table.
func (v VersionTree) Discard(options map[string]any) error {
	return v.Call("discard", options, nil, nil)
}

// Branch makes a branch.
func (v VersionTree) Branch(name string, from any) error {
	return v.Call("branch", nil, map[string]any{"name": name, "from": from}, nil)
}

// Rename gives a branch another name.
func (v VersionTree) Rename(name, to string) error {
	return v.Call("rename", nil, map[string]any{"name": name, "to": to}, nil)
}

// Delete removes a branch.
func (v VersionTree) Delete(name string, force bool) error {
	return v.Call("delete", nil, map[string]any{"name": name, "force": force}, nil)
}

// Protect lets a branch only take merges.
func (v VersionTree) Protect(name string) error {
	return v.Call("protect", nil, map[string]any{"name": name}, nil)
}

// Unprotect ends that.
func (v VersionTree) Unprotect(name string) error {
	return v.Call("unprotect", nil, map[string]any{"name": name}, nil)
}

// CloseBranch closes a branch: it takes nothing more.
func (v VersionTree) CloseBranch(name string) error {
	return v.Call("close", nil, map[string]any{"name": name}, nil)
}

// ReopenBranch opens it again.
func (v VersionTree) ReopenBranch(name string) error {
	return v.Call("reopen", nil, map[string]any{"name": name}, nil)
}

// Switch says which branch is meant when none is named.
func (v VersionTree) Switch(name string) error {
	return v.Call("switch", nil, map[string]any{"name": name}, nil)
}

// Reset lets a branch end at another version.
func (v VersionTree) Reset(name string, from any, force bool) error {
	return v.Call("reset", nil, map[string]any{"name": name, "from": from, "force": force}, nil)
}

// Label gives a version a name.
func (v VersionTree) Label(name string, version any) error {
	return v.Call("label", nil, map[string]any{"name": name, "version": version}, nil)
}

// Unlabel takes it away.
func (v VersionTree) Unlabel(name string) error {
	return v.Call("unlabel", nil, map[string]any{"name": name}, nil)
}

// Keep says that Clean never takes this version.
func (v VersionTree) Keep(version any, on bool) error {
	return v.Call("keep", nil, map[string]any{"version": version, "on": on}, nil)
}

// Limits sets when a version is stored whole. options: most_diffs, most_percent.
func (v VersionTree) Limits(options map[string]any) error {
	return v.Call("limits", options, nil, nil)
}

// Status says what is changed and not a version yet.
func (v VersionTree) Status(branch string) (map[string]any, error) {
	var r map[string]any
	err := v.Call("status", nil, map[string]any{"branch": branch}, &r)
	return r, err
}

// Log lists versions. options: most, all, table.
func (v VersionTree) Log(version any, options map[string]any) ([]map[string]any, error) {
	var r []map[string]any
	err := v.Call("log", options, map[string]any{"version": version}, &r)
	return r, err
}

// Show says all about one version.
func (v VersionTree) Show(version any) (map[string]any, error) {
	var r map[string]any
	err := v.Call("show", nil, map[string]any{"version": version}, &r)
	return r, err
}

// Branches lists the branches.
func (v VersionTree) Branches() ([]map[string]any, error) {
	var r []map[string]any
	err := v.Call("branches", nil, nil, &r)
	return r, err
}

// Labels lists the labels.
func (v VersionTree) Labels() ([]map[string]any, error) {
	var r []map[string]any
	err := v.Call("labels", nil, nil, &r)
	return r, err
}

// Diff compares: same, details. options: work (instead of to: the working file of this branch), database, table, rows, most.
func (v VersionTree) Diff(from, to any, options map[string]any) (map[string]any, error) {
	var r map[string]any
	err := v.Call("diff", options, map[string]any{"from": from, "to": to}, &r)
	return r, err
}

// Who names the version that changed this cell last. options: version, database.
func (v VersionTree) Who(table, column string, row uint64, options map[string]any) (map[string]any, error) {
	var r map[string]any
	err := v.Call("who", options, map[string]any{"table": table, "column": column, "row": row}, &r)
	return r, err
}

// Merge brings a branch into another one. options: note, author, prefer ("ask", "ours", "theirs"), dry, force.
func (v VersionTree) Merge(version any, into string, options map[string]any) (VersionResult, error) {
	var r VersionResult
	err := v.Call("merge", options, map[string]any{"version": version, "into": into}, &r)
	return r, err
}

// Rebase puts the versions of a branch behind another one. options as for Merge.
func (v VersionTree) Rebase(onto any, into string, options map[string]any) (VersionResult, error) {
	var r VersionResult
	err := v.Call("rebase", options, map[string]any{"onto": onto, "into": into}, &r)
	return r, err
}

// Pick makes the changes of one version again. options as for Merge.
func (v VersionTree) Pick(version any, into string, options map[string]any) (VersionResult, error) {
	var r VersionResult
	err := v.Call("pick", options, map[string]any{"version": version, "into": into}, &r)
	return r, err
}

// Revert takes the changes of one version back. options as for Merge.
func (v VersionTree) Revert(version any, into string, options map[string]any) (VersionResult, error) {
	var r VersionResult
	err := v.Call("revert", options, map[string]any{"version": version, "into": into}, &r)
	return r, err
}

// Squash makes one version of many. options as for Merge.
func (v VersionTree) Squash(version any, into string, options map[string]any) (VersionResult, error) {
	var r VersionResult
	err := v.Call("squash", options, map[string]any{"version": version, "into": into}, &r)
	return r, err
}

// Conflicts lists what is to be decided: open, conflicts.
func (v VersionTree) Conflicts(branch string) (map[string]any, error) {
	var r map[string]any
	err := v.Call("conflicts", nil, map[string]any{"branch": branch}, &r)
	return r, err
}

// Resolve decides: take ("ours", "theirs") or value; which: all, n, or table with column, row, database. left: how many are left.
func (v VersionTree) Resolve(options map[string]any) (map[string]any, error) {
	var r map[string]any
	err := v.Call("resolve", options, nil, &r)
	return r, err
}

// Finish ends a merge whose conflicts are decided.
func (v VersionTree) Finish(branch string) (VersionResult, error) {
	var r VersionResult
	err := v.Call("finish", nil, map[string]any{"branch": branch}, &r)
	return r, err
}

// Stop gives a merge up; the branch is as it was.
func (v VersionTree) Stop(branch string) error {
	return v.Call("stop", nil, map[string]any{"branch": branch}, nil)
}

// Stash puts changes aside.
func (v VersionTree) Stash(note, branch string) (VersionResult, error) {
	var r VersionResult
	err := v.Call("stash", nil, map[string]any{"note": note, "branch": branch}, &r)
	return r, err
}

// Stashes lists them in Details.
func (v VersionTree) Stashes() (VersionResult, error) {
	var r VersionResult
	err := v.Call("stashes", nil, nil, &r)
	return r, err
}

// Unstash brings them back.
func (v VersionTree) Unstash(name, branch string) (VersionResult, error) {
	var r VersionResult
	err := v.Call("unstash", nil, map[string]any{"name": name, "branch": branch}, &r)
	return r, err
}

// DropStash forgets them.
func (v VersionTree) DropStash(name string) (VersionResult, error) {
	var r VersionResult
	err := v.Call("unstash_drop", nil, map[string]any{"name": name}, &r)
	return r, err
}

// Clean removes versions that nothing needs. options: days, dry, deep.
func (v VersionTree) Clean(options map[string]any) (VersionResult, error) {
	var r VersionResult
	err := v.Call("clean", options, nil, &r)
	return r, err
}

// Complete stores a version whole.
func (v VersionTree) Complete(version any) error {
	return v.Call("complete", nil, map[string]any{"version": version}, nil)
}

// Verify checks every byte: bad, details. version nil: of all.
func (v VersionTree) Verify(version any) (map[string]any, error) {
	var r map[string]any
	err := v.Call("verify", nil, map[string]any{"version": version}, &r)
	return r, err
}

// Rebuild makes a lost lookup file again from the version files.
func (v VersionTree) Rebuild() (map[string]any, error) {
	var r map[string]any
	err := v.Call("rebuild", nil, nil, &r)
	return r, err
}

// Purge takes rows out of EVERY version. where: {column, op, value, value2} each. options: any, database, table.
func (v VersionTree) Purge(where [][]any, options map[string]any) (VersionResult, error) {
	var r VersionResult
	err := v.Call("purge", options, map[string]any{"where": where}, &r)
	return r, err
}
