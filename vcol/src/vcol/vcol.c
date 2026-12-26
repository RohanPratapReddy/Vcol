/* vcol: the library (see vcol.h). One unit for the compiler, many files for people: this file only includes the modules, in the order in which they need each other.
 * What a module has inside (static) can be used by all that come after it; internal.h names what is needed earlier. A macro of one module ends with #undef in it. */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#if defined(__MINGW32__) && !defined(__USE_MINGW_ANSI_STDIO)
#define __USE_MINGW_ANSI_STDIO 1                 /* printf of long double and long long as everywhere else */
#endif
/* checks of the C library in calls like memcpy, where the compiler has not chosen a level itself */
#if defined(__OPTIMIZE__) && !defined(_FORTIFY_SOURCE) && !defined(_WIN32) && !defined(__SANITIZE_ADDRESS__) && !defined(FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION)
#define _FORTIFY_SOURCE 2
#endif
#define ZDICT_STATIC_LINKING_ONLY
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <math.h>
#include <stdarg.h>
#include <errno.h>
#include <float.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <setjmp.h>
#include <zlib.h>
#include <zdict.h>
#include <zstd.h>
#include "vcol.h"
#ifdef _MSC_VER
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#endif
#include <openssl/hmac.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/pem.h>

#define VCOL_UTILS_INSIDE                        /* the files below are parts of this one; compiled by themselves those of utils/ and db/ are empty */
#include "logging/logging.h"                     /* so that every module can log, count and take times */
/* ---- the operating system */
#include "utils/sys/sys.c"
/* ---- the busiest loops for each kind of processor, and the threads */
#include "kernels/kernel.c"
#include "kernels/gpu/gpu.h"
#include "kernels/gpu/gpu.c"
#include "kernels/accelerators/accelerator.h"
#include "kernels/accelerators/accelerator.c"
/* ---- the ground */
#include "core/base.c"
#include "logging/logging.c"                     /* what the library does, for the program that uses it; its output into a database file is below */
#include "logging/hooks.h"                       /* how the modules below use it */
#include "logging/checks.h"                      /* test builds: locks, leaks and owners of the modules below are watched */
#include "core/model.c"
/* ---- codecs: how values are stored */
#include "codec/tensor.c"
#include "core/map.c"                              /* names and keys by hash, after mix64 */
#include "codec/patch.c"
#include "codec/words.c"
#include "codec/ops.c"
#include "codec/jpeg.c"
#include "codec/text.c"
#include "codec/card.h"
#include "codec/program.c"
#include "codec/card.c"                              /* the last steps of a chunk on a graphics card */
/* ---- texts to nodes */
#include "parse/json.c"
#include "parse/yaml.c"
/* ---- writing a file */
#include "write/plan.c"
#include "write/encode.c"
#include "write/related.c"
#include "write/lossy.c"
#include "write/semantic.c"
#include "write/build.c"
#include "read/index.c"
#include "write/write.c"
/* ---- reading a file */
#include "read/read.c"
#include "read/query.c"
#include "utils/graphs/runs.c"                       /* equal stretches of values once */
#include "utils/graphs/ids.c"                        /* from own ids to nodes and edges */
#include "utils/graphs/tree.c"                       /* trees: writer and reader */
#include "utils/graphs/graph.c"                      /* graphs, after trees */
#include "utils/statemachine/statemachine.c"         /* state machines, after graphs */
#include "utils/graphs/code.c"                       /* methods that nothing runs, after all of these */
/* ---- tables of several segments: locks, changes, versions, conversions */
#include "internal.h"
#include "utils/os/os.c"
#include "table/box.c"
#include "table/edit.c"
#include "table/versioning.c"
#include "table/join.c"                               /* small segments become larger ones */
#include "table/nested.c"                             /* trees, graphs and state machines when a table is changed */
#include "utils/graphs/text.c"                       /* trees, graphs and state machines from JSON */
#include "utils/graphs/disasm.c"                     /* code from JSON and from what dis lists; its listing */
#include "table/convert.c"
#include "table/card.c"                               /* columns into the memory of a graphics card */
#include "table/arrow.c"                              /* trees and graphs as Arrow arrays */
#include "utils/graphs/files.c"                      /* trees and graphs from the files of other programs, and back */
#include "utils/graphs/pickle.c"                     /* objects of other programs: written down, never run */
/* ---- files from others */
#include "safe/safe.c"
/* ---- the utils (utils/utils.h) */
#include "utils/utils.c"
#include "workers/workers.h"                       /* tasks: the clean-up below runs as such */
/* ---- database files (db/db.h): many databases and tables in one file, rules, transactions, conversions */
#include "db/db.c"
#include "db/tidy.c"                               /* old values of UPDATE and DELETE go when a file is left alone or closed */
/* ---- what a crash or a deleted value leaves in a file (internal; the locks, changes and copies above call it) */
#include "utils/checkpoints/checkpoints.c"          /* the last whole state, written down before a change */
#include "utils/recovery/recovery.c"                /* mends, finishes or takes back, after checkpoints */
#include "utils/cleanup/cleanup.c"                  /* old values go by a compared rewrite, after recovery */
/* ---- one table as a set of files (internal, no caller yet), after recovery */
#include "utils/partitions/lookups/gen.c"           /* ids, salts, header hashes, shuffles */
#include "utils/partitions/lookups/parser.c"        /* the lookup file */
#include "utils/partitions/lookups/lookups.c"       /* searches in it */
#include "utils/partitions/partitions.c"            /* the files of the set, with the rotation of a salt */
/* ---- a whole folder as one database file (internal; porting/archiveport.h for the packages and the program vcol) */
#include "utils/archive/parser.c"                   /* its index */
#include "utils/archive/algo/dedup.c"               /* equal stretches once */
#include "utils/archive/algo/lines.c"               /* logs: line patterns and columns */
#include "utils/archive/algo/deflate.c"             /* packed streams, opened and packed again to the same bytes; parts of zlib, see NOTICE */
#include "utils/archive/archive.c"
/* ---- the workers: tasks like goroutines, for all of the above (internal; workers/workport.h for the packages) */
#include "workers/workers.c"
#include "utils/replication/replication.c"          /* reads the registry and the WAL that db/db.c has inside. db/db.c does not call it yet */
#include "logging/db/db.c"                       /* records as rows or documents of a database file */
/* ---- what the packages for Go and Rust call (porting/). Python has a module of its own, porting/python/pyport.c */
#include "porting/golang/goport.c"
#include "porting/logport.c"                     /* log, audit and crash reports for all three */
#include "porting/archiveport.c"                 /* folders as archives, for the same */
#include "workers/workport.c"                    /* tasks for all languages and for the program vcol */
#include "porting/rust/rsport.c"
