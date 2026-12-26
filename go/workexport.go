package vcol

/*
#include <stdint.h>
*/
import "C"
import (
	"fmt"
	"runtime/cgo"
)

// What the threads of the workers call; in a file of its own for the same reason as logexport.go. A panic ends here: it must not go through C.

//export vcolGoWorkRun
func vcolGoWorkRun(ctx C.uintptr_t) (rc C.int64_t) {
	w := cgo.Handle(ctx).Value().(*workFunc)
	w.ran = true
	defer func() {
		if p := recover(); p != nil {
			w.err = fmt.Errorf("vcol: panic in a task: %v", p)
		}
		if w.err != nil {
			rc = -15
		}
	}()
	w.err = w.f()
	return 0
}

//export vcolGoWorkOver
func vcolGoWorkOver(ctx C.uintptr_t, rc C.int64_t) {
	h := cgo.Handle(ctx)
	w := h.Value().(*workFunc)
	h.Delete()
	if w.t.err = w.err; !w.ran {
		w.t.err = &DbError{Code: ErrCancelled, Message: "cancelled"}
	}
	close(w.t.done)
}
