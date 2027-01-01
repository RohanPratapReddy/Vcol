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
#include "utils/os/names.c"                      /* names that data never get */
#include "utils/os/vfile.c"                      /* files that are compared and decrypted while they are read, and changes that can be taken back: under every module below */
#include "core/zstd.c"
/* ---- codecs: how values are stored */
#include "codec/tensor.c"
#include "core/map.c"                              /* names and keys by hash, after mix64 */
#include "codec/patch.c"
#include "codec/words.c"
#include "codec/ops.c"
#include "codec/jpeg.c"
#include "codec/text.c"
#include "codec/card.h"
#include "utils/os/uid.h"
#include "codec/header.c"                          /* the first 256 bytes of a file */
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
static int pk_mount(const char *path, char **folder, char **one, char *err, size_t errlen);      /* utils/package/package.c */
int plk_is_name(const char *path);                                    /* utils/partitions/lookups */
static int nested_right(const uint8_t *p, uint64_t n, char *err, size_t errlen);      /* utils/nested/nested.c */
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
#include "utils/config/config.h"
#include "utils/filelog/filelog.h"
#include "utils/identity/identity.h"
#include "utils/notes/notes.h"
static int flg_check(const char *log, char *err, size_t errlen);      /* utils/filelog/filelog.c */
#include "utils/settings/settings.h"
#include "utils/autosave/autosave.h"
#include "utils/package/package.h"
#include "utils/nested/nested.h"
#include "utils/os/os.c"
#include "utils/os/uid.c"                            /* a uid for every new file: its first hash and a counter */
#include "table/box.c"
#include "table/edit.c"
#include "table/versioning.c"
#include "table/join.c"                               /* small segments become larger ones */
#include "table/nested.c"                             /* trees, graphs and state machines when a table is changed */
#include "table/structs.c"                            /* structs, complex numbers, fractions, bytes and enums */
#include "utils/graphs/text.c"                       /* trees, graphs and state machines from JSON */
#include "utils/graphs/disasm.c"                     /* code from JSON and from what dis lists; its listing */
#include "table/convert.c"
#include "table/parts.c"                              /* large tables in pieces, and cleaning only some of them */
#include "table/card.c"                               /* columns into the memory of a graphics card */
#include "table/arrow.c"                              /* trees and graphs as Arrow arrays */
#include "utils/graphs/files.c"                      /* trees and graphs from the files of other programs, and back */
#include "utils/graphs/pickle.c"                     /* objects of other programs: written down, never run */
/* ---- files from others */
#include "safe/safe.c"
/* ---- libraries of others for the seal (internal): ML-KEM, ML-DSA, Argon2 in plain C, see NOTICE; utils/seal/seal.c calls them */
#include "utils/seal/libs.c"
/* ---- the utils (utils/utils.h) */
#include "utils/utils.c"
#include "utils/config/config.c"                    /* Config.vcol: what belongs to the data of a folder, in one file. utils/os/vfile.c asks it */
#include "utils/forms.c"                             /* schemas and JSON values of structs, enums, bytes, complex numbers and fractions */
#include "table/xlsx.c"                               /* Excel files, in and out */
#include "workers/workers.h"                       /* tasks: the clean-up below runs as such */
/* ---- database files (db/db.h): many databases and tables in one file, rules, transactions, conversions */
#include "utils/addons/functions.c"              /* columns for functions of add-ons, which db/sql/query.c calls in blocks */
#include "db/db.c"
#include "utils/dataset/file.c"                    /* the bytes of NAME.dvcol, which goes along with the data */
#include "db/plain.c"                              /* a plain file read as a database */
#include "db/excel.c"                              /* sheets of Excel to tables, and back */
#include "db/tidy.c"                               /* old values of UPDATE and DELETE go when a file is left alone or closed */
/* ---- what a crash or a deleted value leaves in a file (internal; the locks, changes and copies above call it) */
#include "utils/checkpoints/checkpoints.c"          /* the last whole state, written down before a change */
#include "utils/recovery/recovery.c"                /* mends, finishes or takes back, after checkpoints */
#include "utils/cleanup/cleanup.c"                  /* old values go by a compared rewrite, after recovery */
/* ---- one table as a set of files (internal), after recovery */
#include "utils/partitions/lookups/gen.c"           /* ids, salts, header hashes, shuffles */
#include "utils/partitions/lookups/parser.c"        /* the lookup file */
#include "utils/partitions/lookups/lookups.c"       /* searches in it */
#include "utils/partitions/partitions.c"            /* the files of the set, with the rotation of a salt */
/* ---- a whole folder as one database file (internal; porting/tools/archive/archive.h for the packages and the program vcol) */
#include "utils/archive/parser.c"                   /* its index */
#include "utils/archive/algo/dedup.c"               /* equal stretches once */
#include "utils/archive/algo/lines.c"               /* logs: line patterns and columns */
#include "utils/archive/algo/deflate.c"             /* packed streams, opened and packed again to the same bytes; parts of zlib, see NOTICE */
#include "utils/archive/archive.c"
/* ---- seals (internal; utils/seal/seal.h, the program vcol), after everything that can be sealed */
#include "utils/seal/seal.c"                        /* keys, proofs, the seal behind a file, .vcolx version 2 */
#include "utils/users/ucred.c"                      /* the users and what they sign in with, one encrypted file */
#include "safe/box.c"                               /* packed files from others, unpacked by a process that can do nothing else; safe/safe.c calls it */
#include "utils/settings/settings.c"                  /* config/ of an installation: settings.json, addon.json, commands.json */
#include "utils/addons/addons.c"                    /* decoders that users bring along: where they lie, and what the port in Rust needs */
/* ---- versions and branches of a dataset, beside its file (internal; porting/tools/version/version.h for the packages, utils/versioning/cli.c for the terminal), after the sets it also keeps */
#include "utils/versioning/lookups/parser.c"        /* the lookup file *.ver.lku */
#include "utils/versioning/diff.c"                  /* two states compared, the diff file, a version read through its diffs */
#include "utils/versioning/versioning.c"
#include "utils/versioning/setver.c"                /* sets of partition files */
#include "utils/versioning/filever.c"               /* any other file */
#include "utils/versioning/merge.c"
#include "utils/versioning/clean.c"
#include "utils/perms/perms.c"                       /* what may be done with a file; the check is in utils/os/os.c */
/* ---- the workers: tasks like goroutines, for all of the above (internal; workers/workport.h for the packages) */
#include "workers/workers.c"
#include "utils/replication/replication.c"          /* reads the registry and the WAL that db/db.c has inside. */
#include "logging/db/db.c"                       /* records as rows or documents of a database file */
/* ---- what the packages for Go and Rust call (porting/). Python has a module of its own, porting/python/pyport.c */
#include "porting/golang/goport.c"
#include "porting/tools/logs/logs.c"             /* log, audit and crash reports for all three */
#include "porting/tools/archive/archive.c"       /* folders as archives, for the same */
#include "porting/tools/version/version.c"       /* versions, branches and permissions, for the same */
#include "utils/blocks/blocks.c"                  /* formulas, filters, lookups and charts for a frontend like a spreadsheet */
#include "utils/find.c"                          /* pages of tables in many files: conditions and order */
#include "utils/dataset/dataset.c"                /* descriptions, summaries, inputs, sheets and pages of a file */
#include "utils/identity/identity.c"              /* which file it is */
#include "utils/filelog/filelog.c"                /* what was done with a file, and how that went */
#include "utils/partitions/sets.c"               /* tables cut into many files, as commands */
#include "utils/history/history.c"                    /* what was done to a file, beside it */
/* ---- viewers and editors for files that are no tables: each uses those above it */
#include "utils/viewers/md/md.c"                      /* Markdown with formulas */
#include "utils/viewers/hex/hex.c"                    /* the bytes of any file */
#include "utils/viewers/text/text.c"                  /* texts of any size */
#include "utils/viewers/docx/docx.c"                  /* Word files */
#include "utils/viewers/pdf/pdf.c"                    /* PDF files */
#include "utils/viewers/data/data.c"                  /* CSV, JSON, Excel, Parquet, changed as tables and kept in their own format */
#include "utils/viewers/media/media.c"                /* pictures, sound, film */
#include "utils/autosave/autosave.c"                  /* when waiting changes are saved */
#include "utils/config/ask.c"                         /* what is in Config.vcol, in and out of it */
#include "utils/package/package.c"                    /* NAME.pkg.vcol: data and what belongs to them, to send or keep */
#include "db/move.c"                                  /* another name for a file */
#include "db/tables.c"                            /* the tables of one plain file, as commands */
#include "porting/tools/connect/connect.c"       /* seals, users, live copies, folders of files, mounts, leases, channels, nodes, for all languages */
#include "porting/tools/connect/parts.c"         /* state machines, graphs of other programs, about a table, add-ons, for the same */
#include "workers/workport.c"                    /* tasks for all languages and for the program vcol */
#include "porting/rust/rsport.c"
/* ---- a file system inside a database file (fs/fs.h), after archives, permissions, the log and the workers */
#include "fs/permissions/permissions.c"
#include "fs/kernels.c"
#include "fs/store.c"
#include "fs/files.c"
#include "fs/branch.c"
#include "fs/content.c"
#include "fs/side.c"
#include "fs/people.c"
#include "fs/fs.c"
#include "utils/notes/notes.c"                    /* what people say about archives, versions and file systems: uses all three */
#include "fs/jobs.c"
#include "utils/nested/nested.c"                      /* Vcol files that lie in others */
#include "fs/mount/mount.c"
#include "fs/mount/fuse.c"
#include "fs/mount/nfs.c"
#include "fs/mount/projfs.c"
#include "porting/tools/fs/fs.c"                  /* the same for the packages */
/* ---- the network (internal; utils/socks/socks.h, the program vcol, the task "net" of the workers), after seals, copies and tasks, which it carries */
#include "utils/socks/tcp.c"                         /* addresses, bytes in and out */
#include "utils/socks/secure.c"                      /* who is there, and encryption */
#include "utils/socks/protocol.c"                    /* messages, and files sent as pieces */
#include "utils/socks/server.c"
#include "utils/socks/client.c"
#include "utils/socks/pb.c"                          /* results as Protocol Buffers */
#include "utils/users/oauth.c"                       /* signing in at a provider, for vcol app */
#include "utils/pc/pc.c"                              /* the drives of this computer, through the system */
#include "utils/app/app.c"                          /* the local service of the database app (vcol app) */
#include "utils/viewers/linker.c"                     /* files in a .vcol, opened in other programs. The last ones: the headers of the desktop that it needs have many names */
#include "utils/viewers/external/libreoffice/libreoffice.c"      /* a LibreOffice of the user, when it was linked */
#include "utils/viewers/external/ffmpeg/ffmpeg.c"      /* an ffmpeg of the user, when it was linked */
#include "utils/addons/hosts/office/office.c"         /* OFFICE.. in formulas: functions of the user's Calc, behind the locks */
#include "utils/addons/hosts/ffmpeg/ffmpeg.c"         /* FFMPEG.FILTER in formulas */
#include "utils/versioning/external/external.c"      /* a git of the user, for code in a file system, when it was linked */
#include "utils/addons/attach.c"                      /* libraries in nine languages as add-ons: hosts, glue through vcol_code_glue */
#include "utils/viewers/viewers.c"                    /* any file in the viewer that fits, also through LibreOffice or ffmpeg */
#include "utils/viewers/regex/regex.c"                /* patterns, and searching with them in everything */
#include "utils/viewing/viewing.c"                    /* one way to all viewers; it takes files out and back with the linker */
