# Conventions

What holds for every function.

> **Status:** draft for version 0.0.0.

## Names

The beginning of a name says which part of the library it belongs to.

| Prefix | Part | Page |
|---|---|---|
| `w5_`, `w5r_`, `w5set_`, `w5b_` | Tables: write, read, change | [Tables](tables.md) |
| `w5scan_`, `w5sw_`, `w5blob_` | Tables in batches and long values in pieces | [Tables](tables.md) |
| `w5file_` | Several tables in one plain file | [Tables](tables.md) |
| `vu_` | Schemas, readers and writers with checks, digests, locks | [Tables](tables.md) |
| `vdb_` | Database files, SQL, documents, keys, programs, rights | [Databases](databases.md) |
| `vcol_port_` | One function for a whole part, with questions in JSON | see below |
| `vcol_log_`, `vcol_audit_`, `vcol_crash_` | Log, audit trail, crash reports | [Logging](logging.md) |
| `vcol_` | Everything else | the page of that part |
| `vgo_`, `vrs_` | Entry points of the Go and Rust packages | not for programs in C |

Constants begin with the same letters in capitals: `W5_PURGE_AUTO`, `VU_E_BUSY`, `VDB_SQL`.

Functions that are in the library but in no installed header can change at any time.

## Return values and errors

Most functions return `0` when they worked and a negative number when they did not. They write the reason as text into a buffer of the caller:

```c
char err[512] = "";
int rc = vdb_open("shop.vcol", NULL, &d, err, sizeof err);
if (rc < 0) fprintf(stderr, "%s: %s\n", vu_error_name(rc), err);
```

- `err` may be `NULL` with `errlen` 0. The text always ends with a zero byte and is cut when it does not fit; 512 bytes are enough.
- Functions that begin with `vu_`, `vdb_` and `vcol_` return the codes `VU_E_`. They are listed under [Errors](../errors.md).
- Many functions that begin with `w5` only return `-1`. `vu_classify(0, err)` finds the code that belongs to the text.
- Functions that return a pointer return `NULL` and the text.
- A few return a count or 1 and 0. Their comment says so.

`vu_retryable(code)` says whether the same call can work later.

```c
enum {
    VU_OK = 0,
    VU_E_ARG = -1,            /* the call itself is wrong */
    VU_E_NOTFOUND = -2,
    VU_E_EXISTS = -3,
    VU_E_PERM = -4,
    VU_E_IO = -5,             /* the device or the network: may work when tried again */
    VU_E_BUSY = -6,           /* somebody else has the lock: try again */
    VU_E_FULL = -7,           /* no space, or no more open files */
    VU_E_CORRUPT = -8,        /* bad magic bytes or checksum, or a file that was cut off */
    VU_E_SCHEMA = -9,         /* columns or types are not the expected ones */
    VU_E_DATA = -10,          /* a value that does not fit */
    VU_E_LIMIT = -11,         /* larger than the limits allow */
    VU_E_CONFLICT = -12,      /* the state changed since it was read: read it again, then try again */
    VU_E_FENCED = -13,        /* the lease was lost to somebody else: stop */
    VU_E_UNSUPPORTED = -14,
    VU_E_OTHER = -15
};

/* "corrupt", ... */
const char *vu_error_name(int code);

/* 1: the same call may succeed later; 2: only after the state is read again; 0: never */
int vu_retryable(int code);

/* the class of an errno and / or of a message of the library (0 / NULL: not known) */
int vu_classify(int sys_errno, const char *msg);

/* how long to wait before attempt k (0, 1, ...): doubles from base_ms up to cap_ms, a random part of it,
 * so that many clients do not come back together */
double vu_backoff_ms(uint32_t attempt, double base_ms, double cap_ms);
```

## Memory and ownership

- What a function gives back as a pointer has a function that frees it: `w5set_close`, `w5v_free`, `vdb_close`, `vdb_result_free`, `vu_batch_free`. Where the comment says "free it" or "malloc'ed", it is `free()`.
- What a function gets stays the caller's. It has to live until the call returns, and for readers and writers that stay open until they are closed.
- Structures with options should be filled with zeros first, or with the function that sets the defaults, such as `w5_write_defaults`. A zero means "as usual".
- Results in JSON are written into a `WJBuf`. Start with `WJBuf b = {0};`, read `b.p` and `b.n`, and end with `free(b.p)`. A call adds behind what is there already.

```c
typedef struct { char *p; uint64_t n, cap; } WJBuf;
```

## Threads

- Any number of threads can use the library at the same time, each with handles of its own.
- One handle (`W5Many`, `W5R`, `Vdb`, a reader, a writer) belongs to one thread at a time. Give each thread its own, or lock around it.
- Opening a file twice is cheap. Readers never wait for writers and writers never wait for readers; each reader keeps the state that the file had when it was opened.
- Writers of one file come one after the other, in the order in which they asked, also those of other programs.
- After a `fork` a child should open its files again.

## Questions in JSON

Some parts have one function that takes a JSON object and gives JSON back. The packages of all languages and the program `vcol` use the same functions, so a question that works in one place works in all.

| Function | Header | Page |
|---|---|---|
| `vcol_port_archive` | `porting/tools/archive/archive.h` | [Archives](archives.md) |
| `vcol_port_fs` | `porting/tools/fs/fs.h` | [File systems](file-systems.md) |
| `vcol_port_versions`, `vcol_port_perms` | `porting/tools/version/version.h` | [Versions](versions.md), [Permissions](permissions-and-users.md) |
| `vcol_port_log` | `porting/tools/logs/logs.h` | [Logging](logging.md) |
| `vcol_port_work` | `workers/workport.h` | [Workers](workers.md) |
| `vcol_tables` | `db/tables.h` | [Tables](tables.md#several-tables-in-one-file) |
| `vcol_partitions` | `utils/partitions/sets.h` | [Partitions](partitions.md) |
| `vcol_dataset` | `utils/dataset/dataset.h` | [Datasets](datasets.md) |
| `vcol_blocks` | `utils/blocks/blocks.h` | [Functions](functions.md) |
| `vcol_config`, `vcol_package`, `vcol_nested`, `vcol_autosave` | `utils/config/config.h` and beside it | [Configuration and packages](config-and-packages.md) |

```c
#include <vcol.h>
#include <db/tables.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void) {
    const char *ask = "{\"do\":\"list\",\"path\":\"sales.vcol\"}";
    WJBuf out = {0};
    char err[512] = "";
    int rc = vcol_tables(ask, strlen(ask), &out, err, sizeof err);
    if (rc) { fprintf(stderr, "%s\n", err); return 1; }
    printf("%.*s\n", (int)out.n, out.p);
    free(out.p);
    return 0;
}
```

In the tables of these pages, options in square brackets may be left out. An option that is not known is an error in most of these functions, so a wrong name does not pass unseen.

## Stability

Version 0.0.0 promises nothing yet: names and structures can change until the first release. Build a program against the headers of the library that it runs with. `w5_version()` and `w5_capabilities()` say what a library is and can do.

```c
/* Runtime version, capabilities, unified stats, schema diff/compatibility */
#define W5_CAP_ZSTD        (1ull << 0)

#define W5_CAP_LZMA        (1ull << 1)
#define W5_CAP_GSRVQ       (1ull << 2)
#define W5_CAP_DTR5        (1ull << 3)
#define W5_CAP_URL5        (1ull << 4)
#define W5_CAP_FEC5        (1ull << 5)
#define W5_CAP_ED25519     (1ull << 6)
#define W5_CAP_APPEND_COLS (1ull << 7)
#define W5_CAP_ARROW_C     (1ull << 8)
#define W5_CAP_VIRTUAL_IO  (1ull << 9)
#define W5_CAP_SIMD_X86    (1ull << 10)
#define W5_CAP_TEXT        (1ull << 11)

/* JPEG files can be packed as Lepton files (W5Write.lepton) */
#define W5_CAP_JPEG        (1ull << 12)

const char *w5_version(void);
uint64_t w5_capabilities(void);
```

What this means for later versions stands under [Versioning policy](../../releases/versioning-policy.md).

---

[Back to the overview](README.md)
