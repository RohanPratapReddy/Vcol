package vcol

/*
#cgo pkg-config: vcol
#include <stdlib.h>
#include <vcol.h>
#include <porting/golang/goport.h>

// both are Go functions, see logexport.go
extern int vcolGoLogBatch(uintptr_t ctx, uint8_t *json, uint64_t n);
extern void vcolGoLogDone(uintptr_t ctx);

static int vcolGoLogTo(const char *levels, uint64_t n, uintptr_t ctx, char *err, size_t errlen) {
	return vcol_port_log_to("go", levels, n, vcolGoLogBatch, vcolGoLogDone, ctx, err, errlen);
}
*/
import "C"
import (
	"encoding/json"
	"log/slog"
	"runtime/cgo"
	"time"
)

// The log of the library, its numbers and an audit trail. All of it is done in C; VCOL_LOG, VCOL_LOG_DIR and VCOL_AUDIT work without these calls. There are no crash reports:
// the runtime of Go needs the signals itself, so VCOL_CRASH is refused too.

func init() { C.vgo_start() }

func logCall(what C.int, options any) ([]byte, error) {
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
	rc := int64(C.vgo_log(what, p, n, &o, &e[0], 512))
	return dbTake(&o), e.of(rc)
}

// LogLimits says how much the log files may hold. 0: as it is, -1: no limit.
type LogLimits struct {
	MaxAgeDays        int64 `json:"max_age_days,omitempty"`
	MaxFiles          int64 `json:"max_files,omitempty"`
	MaxTotalBytes     int64 `json:"max_total_bytes,omitempty"`
	MaxFileBytes      int64 `json:"max_file_bytes,omitempty"`
	CompressAfterDays int64 `json:"compress_after_days,omitempty"`
}

// LogOptions of LogStart. The zero value: VCOL_LOG and VCOL_LOG_DIR count, else level info on stderr.
type LogOptions struct {
	Level         string    `json:"level,omitempty"` // "info", or "info,wal=trace"
	Dir           string    `json:"dir,omitempty"`   // log files
	App           string    `json:"app,omitempty"`
	Sync          bool      `json:"sync,omitempty"` // the caller writes; not with LogTo
	QueueSlots    uint32    `json:"queue_slots,omitempty"`
	DropOldest    bool      `json:"drop_oldest,omitempty"`
	HideNames     bool      `json:"hide_names,omitempty"`
	WithErrorText bool      `json:"with_error_text,omitempty"`
	NoEnv         bool      `json:"no_env,omitempty"`
	NoOutput      bool      `json:"no_output,omitempty"`
	Limits        LogLimits `json:"limits"`
}

// LogStart starts the log of the library.
func LogStart(o LogOptions) error { _, err := logCall(C.VCOL_LOG_START, o); return err }

// LogClose writes what is left and ends the log and the audit trail. Call it before the program ends; an error says that events are missing in the audit trail.
func LogClose() error { _, err := logCall(C.VCOL_LOG_END, nil); return err }

// LogFlush returns when all that was logged before is written. Not from inside a handler that gets records of the library.
func LogFlush(wait time.Duration) error {
	_, err := logCall(C.VCOL_LOG_FLUSH, map[string]int64{"timeout_ms": wait.Milliseconds()})
	return err
}

// LogTo gives the records of the library to a logger (nil: slog.Default), and starts the log if needed. The handler runs in the thread of the log and holds up nobody else.
// levels: "" or as in LogOptions. Levels of slog: trace is Debug-4, fatal is Error+4.
func LogTo(l *slog.Logger, levels string) error {
	if l == nil {
		l = slog.Default()
	}
	var e dbErr
	p, n := dbText(levels)
	if levels == "" {
		p = nil
	}
	// C keeps only the number of the handle, and gives it back with vcolGoLogDone, also after an error
	return e.of(int64(C.vcolGoLogTo(p, n, C.uintptr_t(cgo.NewHandle(l)), &e[0], 512)))
}

// LogLevel sets levels ("" changes nothing) and returns the level of every subsystem.
func LogLevel(levels string) (map[string]string, error) {
	b, err := logCall(C.VCOL_LOG_LEVELS, map[string]string{"levels": levels})
	if err != nil {
		return nil, err
	}
	m := map[string]string{}
	return m, json.Unmarshal(b, &m)
}

// SetLogLimits changes the limits of the log files.
func SetLogLimits(l LogLimits) error { _, err := logCall(C.VCOL_LOG_LIMITS, l); return err }

// LogOutput is one more output of a running log. To: console, dir, syslog, socket or database.
type LogOutput struct {
	To        string `json:"to"`
	Level     string `json:"level,omitempty"`
	Format    string `json:"format,omitempty"` // text, json, logfmt
	Stdout    bool   `json:"stdout,omitempty"`
	Dir       string `json:"dir,omitempty"`
	Host      string `json:"host,omitempty"`
	Port      uint16 `json:"port,omitempty"`
	TCP       bool   `json:"tcp,omitempty"`
	Path      string `json:"path,omitempty"`
	Documents bool   `json:"documents,omitempty"`
}

// AddLogOutput adds an output.
func AddLogOutput(o LogOutput) error { _, err := logCall(C.VCOL_LOG_OUTPUT, o); return err }

// RemoveLogOutput takes one away: console, file, syslog, socket, database, go.
func RemoveLogOutput(name string) error {
	_, err := logCall(C.VCOL_LOG_REMOVE, map[string]string{"name": name})
	return err
}

// Metrics says what the library did and how long it took (JSON).
func Metrics() (json.RawMessage, error) { return logCall(C.VCOL_LOG_METRICS, nil) }

// MetricsText is Metrics as a table for people.
func MetricsText() (string, error) {
	b, err := logCall(C.VCOL_LOG_METRICS, map[string]bool{"text": true})
	return string(b), err
}

// AuditOptions of AuditStart. Key: a private key for signed marks. Actor: who the process works for, "": the user of the system.
type AuditOptions struct {
	Key      string `json:"key,omitempty"`
	Password string `json:"password,omitempty"`
	Actor    string `json:"actor,omitempty"`
}

// AuditStart writes from now on every change, signature, encryption and export of this process to a file, on the disk before the call returns.
func AuditStart(path string, o AuditOptions) error {
	_, err := logCall(C.VCOL_LOG_AUDIT_START, struct {
		Path string `json:"path"`
		AuditOptions
	}{path, o})
	return err
}

// AuditStop signs and closes the trail; an error if events are missing in it.
func AuditStop() error { _, err := logCall(C.VCOL_LOG_AUDIT_STOP, nil); return err }

// AuditEvent is an event of the program itself. Actor "": the one of AuditStart. Outcome: "" (ok), denied or error. Meta: texts, numbers and booleans.
type AuditEvent struct {
	Action   string         `json:"action"`
	Resource string         `json:"resource,omitempty"`
	Actor    string         `json:"actor,omitempty"`
	Outcome  string         `json:"outcome,omitempty"`
	Meta     map[string]any `json:"meta,omitempty"`
}

// Audit writes an event. An error means that it is not on the disk.
func Audit(v AuditEvent) error {
	if v.Outcome == "" {
		v.Outcome = "ok"
	}
	_, err := logCall(C.VCOL_LOG_AUDIT_EVENT, v)
	return err
}

// AuditSign signs now and returns the newest mark. Keep it on another machine.
func AuditSign() (json.RawMessage, error) { return logCall(C.VCOL_LOG_AUDIT_SIGN, nil) }

// AuditReport of AuditVerify. Good: the chain is whole. Marked: the last event that a mark proves.
type AuditReport struct {
	Good         bool   `json:"good"`
	Events       uint64 `json:"events"`
	Marks        uint64 `json:"marks"`
	UnknownMarks uint64 `json:"unknown_marks"`
	Marked       uint64 `json:"marked"`
	TornBytes    uint64 `json:"torn_bytes"`
	BadLine      uint64 `json:"bad_line"`
	File         string `json:"file"`
	Why          string `json:"why"`
}

// AuditVerify checks an audit file; keys: files with public keys for the marks.
func AuditVerify(path string, keys ...string) (AuditReport, error) {
	var r AuditReport
	b, err := logCall(C.VCOL_LOG_AUDIT_VERIFY, struct {
		Path string   `json:"path"`
		Keys []string `json:"keys,omitempty"`
	}{path, keys})
	if err != nil {
		return r, err
	}
	return r, json.Unmarshal(b, &r)
}
