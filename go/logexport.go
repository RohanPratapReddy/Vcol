package vcol

/*
#include <stdint.h>
*/
import "C"
import (
	"bytes"
	"context"
	"encoding/json"
	"log/slog"
	"runtime/cgo"
	"time"
	"unsafe"
)

// What the thread of the log calls. These stand in a file of their own because a file with //export may only declare functions of C, not define them.
// A panic of a handler ends here: it must not go through C.

type logRecord struct {
	Time   string         `json:"time"`
	Seq    uint64         `json:"seq"`
	Level  string         `json:"level"`
	Sub    string         `json:"sub"`
	Msg    string         `json:"msg"`
	Code   string         `json:"code"`
	Errno  int            `json:"errno"`
	File   string         `json:"file"`
	Line   int            `json:"line"`
	Trace  string         `json:"trace"`
	Span   string         `json:"span"`
	Fields map[string]any `json:"fields"`
}

var logLevels = map[string]slog.Level{"trace": slog.LevelDebug - 4, "debug": slog.LevelDebug, "info": slog.LevelInfo, "warn": slog.LevelWarn, "error": slog.LevelError, "fatal": slog.LevelError + 4}

//export vcolGoLogBatch
func vcolGoLogBatch(ctx C.uintptr_t, p *C.uint8_t, n C.uint64_t) (rc C.int) {
	defer func() {
		if recover() != nil {
			rc = 1
		}
	}()
	h := cgo.Handle(ctx).Value().(*slog.Logger).Handler()
	var batch []logRecord
	d := json.NewDecoder(bytes.NewReader(unsafe.Slice((*byte)(unsafe.Pointer(p)), int(n)))) // read before the call returns, nothing of it is kept
	d.UseNumber()
	if d.Decode(&batch) != nil {
		return 1
	}
	c := context.Background()
	for i := range batch {
		r := &batch[i]
		level := logLevels[r.Level]
		if !h.Enabled(c, level) {
			continue
		}
		t, err := time.Parse(time.RFC3339Nano, r.Time)
		if err != nil {
			t = time.Now()
		}
		v := slog.NewRecord(t, level, r.Msg, 0)
		v.AddAttrs(slog.String("sub", r.Sub), slog.Uint64("seq", r.Seq))
		if r.Code != "" {
			v.AddAttrs(slog.String("code", r.Code))
		}
		if r.Errno != 0 {
			v.AddAttrs(slog.Int("errno", r.Errno))
		}
		if r.File != "" {
			v.AddAttrs(slog.String("file", r.File), slog.Int("line", r.Line))
		}
		if r.Trace != "" {
			v.AddAttrs(slog.String("trace", r.Trace), slog.String("span", r.Span))
		}
		for k, x := range r.Fields {
			if z, ok := x.(json.Number); ok {
				if q, err := z.Int64(); err == nil {
					x = q
				} else if f, err := z.Float64(); err == nil {
					x = f
				}
			}
			v.AddAttrs(slog.Any(k, x))
		}
		if h.Handle(c, v) != nil {
			rc = 1
		}
	}
	return rc
}

//export vcolGoLogDone
func vcolGoLogDone(ctx C.uintptr_t) { cgo.Handle(ctx).Delete() }
