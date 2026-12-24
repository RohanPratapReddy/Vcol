/* sink.h: outputs. One thread at a time calls them, with the lock of the list held: the writer thread, or in sync mode the caller. */
#ifndef VCOL_LOG_SINK_H
#define VCOL_LOG_SINK_H
#include "../logging.h"
#define VLOG_SINKS 16
#define VLOG_BATCH 64
typedef struct VlogSink VlogSink;
struct VlogSink {
    char name[32];
    int level, format;                                                 /* level 0: whatever the log lets through */
    int (*write)(VlogSink *s, const vcol_log_record *const *r, uint32_t n);      /* these return 0, or -1: it failed */
    int (*flush)(VlogSink *s);                                         /* may be NULL, as the next two */
    void (*tick)(VlogSink *s, uint64_t mono_ns);                       /* about once a second */
    void (*close)(VlogSink *s);                                        /* frees ctx */
    void *ctx;
    int threaded;                                                      /* needs the writer thread: refused in sync mode */
    uint32_t failures; int told; uint64_t rest_ns, rest_until;         /* of the list */
};
typedef struct { pthread_mutex_t lock; VlogSink *s[VLOG_SINKS]; uint32_t n; uint64_t ticked; } VlogSinks;

VlogSink *vlog_sink_new(const char *name, int level, int format, void *ctx);        /* NULL: no memory */
void vlog_sink_free(VlogSink *s);                                      /* closes it */
int vlog_sinks_add(VlogSinks *l, VlogSink *s, char *err, size_t errlen);      /* takes s, also when it fails */
int vlog_sinks_remove(VlogSinks *l, const char *name);
void vlog_sinks_write(VlogSinks *l, const vcol_log_record *const *r, uint32_t n);
int vlog_sinks_flush(VlogSinks *l);                                    /* -1: one of them failed */
void vlog_sinks_tick(VlogSinks *l);
void vlog_sinks_close(VlogSinks *l);

/* logging.c: into the running log. Takes s, also when it fails */
int vlog_attach(VlogSink *s, char *err, size_t errlen);
extern char vlog_app[33];
int vlog_say(char *err, size_t errlen, int code, const char *format, ...) VCOL_LOG_PRINTF(4, 5);      /* text into err -> code */
#endif
