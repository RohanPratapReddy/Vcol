/* vcol: the .vcol columnar format, versions 5 and 6 (SPEC.md section 19). Every declaration of the library; the code is in vcol.c. */
#ifndef VCOL_H
#define VCOL_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* The first 256 bytes of every file and of every image in one (SPEC.md 19.2). They speak about the file; the header of the image behind them speaks about one table as it was written:
 *     0..33   magic "volumetric columnar storage format"
 *    34..49   version text vDDDD.DDDD.DDDDD (this release writes v0000.0000.00000)
 *    50       what it is: VCOL_F_*          51  its state: VCOL_S_*          52  what may be done with it: VCOL_MAY_*          53  0 data, 1 programs (.qvcol)     54..55  zero
 *    56..87   the types in it, one bit each (VCOL_T_*). A bit too many is allowed, a missing one is not
 *    88..95   size of the file, all of it   96..103  rows   104..111  columns that a user sees
 *   112..143  SHA-256 of the header: bytes 0 .. H of an image, 0 .. 256 (320) of a database file, a log and a file whose structure is encrypted. As zero count 88..95, 112..143, 208..255
 *             and the salt
 *   144..175  SHA-256 of the metadata        176..207  digest of the data (SPEC.md 19.2.1)
 *   208..255  start and size of the repair bytes of the header, of the metadata, of the data, u64 each. Start + size of the last one is always the size of the file
 * Of a file that grows (VCOL_S_GROWS), and of one whose structure is encrypted, 88..111 (56..111) and 144..207 are zero, and of the first also 208..255.
 *   256..319  in a partition file and in a version file from before 2026-12-31: salt 32 | id 32. No digest covers the salt
 *   256..383  in every new file of data (51, VCOL_S_IDENT): uid 64 | id in a set of partitions or a family of versions 32, else zeros | zeros 32
 * Files beside the data (.qvcol, .dvcol, .vcol.hist; SPEC.md 19.2) have bytes 0..255 as well. 50 is 0, 52 is 0xFF; the types are the kinds of the objects, the rows the objects, the metadata their list. Behind
 *   256..511  own uid 64 | zeros 64 | uid of the data 64 | revision | milliseconds | start and size of the list | start and size of the contents | zeros 16. The digest covers bytes 0..511
 *   256..319  for data without a uid: id of the database 16 | revision | milliseconds | the places. The digest covers bytes 0..319
 * B = 256 + that block: the header of the image (VCOL_B_*, counted from B) */
#define VCOL_HDR_MAGIC "volumetric columnar storage format"
#define VCOL_HDR_MAGIC_LEN 34
#define VCOL_HDR_VERSION "v0000.0000.00000"
#define VCOL_HDR_VERSION_LEN 16
#define VCOL_RELEASE "0.0.0"                     /* of the library, as pyproject.toml has it */
#define VCOL_HDR_PREFIX_LEN 256
#define VCOL_OFF_FLAGS     50
#define VCOL_OFF_STATE     51
#define VCOL_OFF_MAY       52
#define VCOL_OFF_SORT      53
#define VCOL_OFF_TYPES     56
#define VCOL_TYPES_LEN     32
#define VCOL_OFF_SIZE      88
#define VCOL_OFF_ROWS      96
#define VCOL_OFF_COLS      104
#define VCOL_OFF_HDR_SHA   112
#define VCOL_OFF_META_SHA  144
#define VCOL_OFF_DATA_SHA  176
#define VCOL_OFF_HDR_ECC   208
#define VCOL_OFF_META_ECC  224
#define VCOL_OFF_DATA_ECC  240
#define VCOL_OFF_SALT      256
#define VCOL_SALT_LEN      32
#define VCOL_OFF_PART_ID   288              /* number u64 | set id or family id 16 | kind u8 | form u8 = 1 | flags u16 | CRC-32 of the 28 bytes before */
#define VCOL_PART_ID_LEN   32
#define VCOL_STAMP_LEN     (VCOL_SALT_LEN + VCOL_PART_ID_LEN)
#define VCOL_HDR_FIRST     (VCOL_HDR_PREFIX_LEN + VCOL_STAMP_LEN)      /* one read of so many bytes has the prefix and the block behind it */
/* A file with an identity (byte 51, bit 5) has 128 bytes there instead: a uid that it keeps for ever (utils/os/uid.c), then its place in a set or family (32 bytes, form as at VCOL_OFF_PART_ID; else zeros), then zeros. */
#define VCOL_OFF_UID       256
#define VCOL_UID_LEN       64
#define VCOL_OFF_PLACE     320
#define VCOL_IDENT_LEN     128
/* Files beside the data (.qvcol, .dvcol, .vcol.hist) have 128 bytes more: the uid of the data they are about, and in the first two revision, time, places of list and contents */
#define VCOL_OFF_OF        384
#define VCOL_OFF_SIDE      448
#define VCOL_SIDE_LEN      256
#define VCOL_HDR_SIDE      (VCOL_HDR_PREFIX_LEN + VCOL_SIDE_LEN)       /* the longest of all */
#define VCOL_HDR_BLOCK     (VCOL_HDR_PREFIX_LEN + VCOL_IDENT_LEN)      /* the prefix of a file of data and the longest block behind it */
#define VCOL_KIND_IMAGE    1
#define VCOL_KIND_DB       2
#define VCOL_KIND_SET      3                /* only of a version */
/* byte 50 */
#define VCOL_F_ENC         3                /* bits 0-1: 0 not encrypted, 1 only the structure, 2 refused, 3 everything */
#define VCOL_F_ENC_PLAN    1
#define VCOL_F_ENC_ALL     3
#define VCOL_F_PARTITION   4
#define VCOL_F_ARCHIVE     8                /* always with VCOL_F_DB */
#define VCOL_F_FS          16               /* a file system (fs/fs.h); always with VCOL_F_DB */
#define VCOL_F_DB          32
#define VCOL_F_LOG         64
#define VCOL_F_CHECKPOINT  128
/* byte 51 */
#define VCOL_S_NEW         1                /* always there: files from before the prefix of 256 bytes have 0 */
#define VCOL_S_GROWS       2
#define VCOL_S_VERSION     4
#define VCOL_S_DIFF        8                /* only with VCOL_S_VERSION */
#define VCOL_S_NO_INNER    16               /* no versions inside the file */
#define VCOL_S_IDENT       32               /* it has an identity */
/* byte 52: 1 = allowed. a, c, d and u count only together with w */
#define VCOL_MAY_READ      1
#define VCOL_MAY_WRITE     2
#define VCOL_MAY_APPEND    4
#define VCOL_MAY_CREATE    8
#define VCOL_MAY_DELETE    16
#define VCOL_MAY_UPDATE    32
#define VCOL_MAY_VERSION   64
#define VCOL_MAY_PARTITION 128
#define VCOL_MAY_ALL       0xFF
#define VCOL_MAY_FROZEN    0xC1             /* version files, "readonly" */
/* byte 53 */
#define VCOL_SORT_PROGRAMS 1
#define VCOL_SORT_HISTORY  2                /* NAME.vcol.hist: a database file inside; what a file of data says about types, rows and columns is about the history there (SPEC.md 20.14) */
#define VCOL_SORT_DATASET  3                /* NAME.dvcol: descriptions, summaries and pages (utils/dataset) */
#define VCOL_SORT_CONFIG   4                /* Config.vcol. Not read by this release, like the next two */
#define VCOL_SORT_PACKAGE  5                /* NAME.pkg.vcol */
#define VCOL_SORT_PART     6                /* a part of a package */
#define VCOL_SORT_PARTS    7                /* *.ptn.lku */
#define VCOL_SORT_VERSIONS 8                /* *.ver.lku */
#define VCOL_SORT_ARCHIVE  9                /* NAME.avcol: what people say about an archive (utils/notes), a list of objects as in a .dvcol */
#define VCOL_SORT_BRANCHES 10               /* NAME.vvcol: about versions and branches, the same */
#define VCOL_SORT_FILES    11               /* NAME.fvcol: about a file system, the same */
#define VCOL_SORT_LOG      12               /* NAME.vcol.log: what was done with one file, and what went wrong (utils/filelog) */
#define VCOL_HIST_WIDTH    54               /* bytes of the index: 1, 2, 4, 8 */
#define VCOL_HIST_USE      55               /* of what: 0 dataset, 1 database, 2 versions, 3 file system, 4 archive, 5 partition set */
#define VCOL_HIST_MOST     56               /* most entries, 0: 2^64 */
#define VCOL_HIST_OF       64               /* 16: id of the file it is about, zeros: that has none */
#define VCOL_HIST_GEN      80               /* generation of that file after the newest entry */
#define VCOL_HIST_HELD     96
#define VCOL_HIST_EVER     104              /* entries ever written: the next one gets this number modulo the most */
#define VCOL_HIST_FIRST    144              /* time of the oldest entry, of the newest, of the last backup; generation of the file then */
#define VCOL_HIST_LAST     152
#define VCOL_HIST_BACKUP   160
#define VCOL_HIST_BACKED   168
#define VCOL_HIST_OWN      176              /* the generation of the history that the numbers above belong to */
#define VCOL_HIST_OPS      184              /* u16 */
#define VCOL_HIST_OFF      186              /* 1: switched off, nothing new is written down */
#define VCOL_HIST_END      187              /* zeros up to 208 */
/* bytes 56..87: bit t % 8 of byte 56 + t / 8 */
enum { VCOL_T_UINT, VCOL_T_INT, VCOL_T_FLOAT, VCOL_T_BOOL, VCOL_T_CHAR, VCOL_T_COMPLEX, VCOL_T_STRUCT, VCOL_T_ENUM, VCOL_T_BYTE, VCOL_T_FRACTION, VCOL_T_STRING, VCOL_T_NOMINAL, VCOL_T_ORDINAL,
       VCOL_T_IMAGE, VCOL_T_VIDEO, VCOL_T_AUDIO, VCOL_T_CLIP, VCOL_T_VECTOR, VCOL_T_MATRIX, VCOL_T_TENSOR, VCOL_T_GRAPH, VCOL_T_TREE, VCOL_T_MACHINE, VCOL_T_JSON, VCOL_T_YAML, VCOL_T_TIME, VCOL_T_DECIMAL,
       VCOL_T_TABLE, VCOL_T_CODE, VCOL_T_URL, VCOL_T_EMAIL, VCOL_T_PHONE, VCOL_T_VCOL, VCOL_T_COUNT };
/* The header of an image, from B on:
 *    0..7    H            length of prefix, block and header, from byte 0 of the image; a multiple of 8
 *    8..15   length       of this image alone, without what stands behind it
 *   16..47   digest of all data of this image (SPEC.md 19.2.1); in version 5 the SHA-256 of [dstart .. length - 72)
 *   48..199  fixed body (152 bytes)          200..  column table, stage flags, partition table, zeros up to H
 *    H..H+72 leading footer copy (matches the trailing footer at length - 72) */
#define VCOL_B_HLEN        0
#define VCOL_B_LEN         8
#define VCOL_B_DATA_SHA    16
#define VCOL_B_BODY        48
#define VCOL_B_META_SHA    136
#define VCOL_B_TABLES      200
#define VCOL_HDR_LEAST     (VCOL_HDR_PREFIX_LEN + VCOL_B_TABLES + 24)      /* no H is smaller, with the block of 64 bytes it is that much more */

typedef struct {
    uint8_t hdr_sha256[32];                 /* of the prefix; the other two are those of the image */
    uint8_t meta_sha256[32];
    uint8_t data_sha256[32];
    uint64_t hdr_ecc_start, hdr_ecc_size;   /* bytes, from the start of the file */
    uint64_t meta_ecc_start, meta_ecc_size;
    uint64_t data_ecc_start, data_ecc_size;
} W5Integrity;
static inline int vcol_hdr_magic_ok(const uint8_t *p) {
    static const uint8_t magic[VCOL_HDR_MAGIC_LEN] = {
        0x76, 0x6F, 0x6C, 0x75, 0x6D, 0x65, 0x74, 0x72, 0x69, 0x63, 0x20,
        0x63, 0x6F, 0x6C, 0x75, 0x6D, 0x6E, 0x61, 0x72, 0x20,
        0x73, 0x74, 0x6F, 0x72, 0x61, 0x67, 0x65, 0x20,
        0x66, 0x6F, 0x72, 0x6D, 0x61, 0x74
    };
    return memcmp(p, magic, VCOL_HDR_MAGIC_LEN) == 0;
}
/* only versions this release knows: any other text is damage or a file from a later release */
static inline int vcol_hdr_version_ok(const uint8_t *p) { return !memcmp(p, VCOL_HDR_VERSION, VCOL_HDR_VERSION_LEN); }
/* bytes of an index for so many entries, 0: 2^64 */
static inline int vcol_hist_width(uint64_t most) { return !most || most > 1ull << 32 ? 8 : most > 65536 ? 4 : most > 256 ? 2 : 1; }
/* p: 56 bytes, a history */
static inline int vcol_hdr_history(const uint8_t *p) { return p[VCOL_OFF_SORT] == VCOL_SORT_HISTORY; }
/* p: 56 bytes. NULL, or why this is no prefix: bits that must be zero, and what does not go together */
static inline const char *vcol_hdr_wrong(const uint8_t *p) {
    if (!vcol_hdr_magic_ok(p) || !vcol_hdr_version_ok(p + VCOL_HDR_MAGIC_LEN)) return "bad header";
    const uint8_t f = p[VCOL_OFF_FLAGS], s = p[VCOL_OFF_STATE];
    if (!s) return "written before the 256-byte header: export it with the program that wrote it";
    if (p[VCOL_OFF_SORT] == VCOL_SORT_PROGRAMS) return "this file holds programs and rights (.qvcol), not data: open the .vcol beside it";
    if (p[VCOL_OFF_SORT] == VCOL_SORT_DATASET) return "this file holds summaries and pages (.dvcol), not data: open the .vcol beside it";
    if (p[VCOL_OFF_SORT] == VCOL_SORT_CONFIG) return "this file holds what belongs to the data of its folder (Config.vcol), not data: vcol config shows it";
    if (p[VCOL_OFF_SORT] == VCOL_SORT_PACKAGE) return "this is a package (.pkg.vcol): vcol pkg list shows what is in it";
    if (p[VCOL_OFF_SORT] == VCOL_SORT_PART) return "this is a part of a package: vcol pkg list shows what is in it, when all parts are in one folder";
    if (p[VCOL_OFF_SORT] >= VCOL_SORT_ARCHIVE && p[VCOL_OFF_SORT] <= VCOL_SORT_FILES) return "this file holds descriptions (.avcol, .vvcol, .fvcol), not data: open the .vcol beside it";
    if (p[VCOL_OFF_SORT] == VCOL_SORT_LOG) return "this file is the log of a file (*.vcol.log), not data: open the .vcol beside it";
    if (p[VCOL_OFF_SORT] == VCOL_SORT_PARTS) return "this file is the lookup table of a set of partition files (*.ptn.lku), not data";
    if (p[VCOL_OFF_SORT] == VCOL_SORT_VERSIONS) return "this file is the lookup table of versions (*.ver.lku), not data: open the .vcol beside it";
    if (vcol_hdr_history(p)) return f == VCOL_F_DB && (s & ~VCOL_S_IDENT) == (VCOL_S_NEW | VCOL_S_GROWS) && (p[54] == 1 || p[54] == 2 || p[54] == 4 || p[54] == 8) && p[55] <= 5 ? NULL : "bad header of a history";
    if (!(s & VCOL_S_NEW) || s >> 6 || p[53] || p[54] || p[55]) return "bad header";
    if ((f & VCOL_F_ENC) == 2) return "the file is of a kind that this release does not know";
    if ((f & (VCOL_F_ARCHIVE | VCOL_F_FS) && !(f & VCOL_F_DB)) || (f & VCOL_F_ARCHIVE && f & VCOL_F_FS) || (s & VCOL_S_DIFF && !(s & VCOL_S_VERSION)) || (f & VCOL_F_PARTITION && s & VCOL_S_VERSION) || (f & VCOL_F_LOG && f & (VCOL_F_DB | VCOL_F_PARTITION))) return "bad header: flags that do not go together";
    return NULL;
}
static inline int vcol_hdr_prefix_ok(const uint8_t *p) { return !vcol_hdr_wrong(p); }
/* p: 56 bytes. Is this a file with a list of objects, of this sort: PROGRAMS or DATASET? */
static inline int vcol_hdr_objects(const uint8_t *p, int sort) {
    return vcol_hdr_magic_ok(p) && vcol_hdr_version_ok(p + VCOL_HDR_MAGIC_LEN) && !p[VCOL_OFF_FLAGS] && (p[VCOL_OFF_STATE] == VCOL_S_NEW || (p[VCOL_OFF_STATE] == (VCOL_S_NEW | VCOL_S_IDENT) && (sort == VCOL_SORT_PROGRAMS || sort == VCOL_SORT_DATASET || (sort >= VCOL_SORT_ARCHIVE && sort <= VCOL_SORT_FILES)))) && p[VCOL_OFF_MAY] == VCOL_MAY_ALL && p[VCOL_OFF_SORT] == sort && !p[54] && !p[55];
}
static inline int vcol_hdr_programs(const uint8_t *p) { return vcol_hdr_objects(p, VCOL_SORT_PROGRAMS); }
static inline int vcol_hdr_packed(const uint8_t *p) { return vcol_hdr_objects(p, VCOL_SORT_PACKAGE) || vcol_hdr_objects(p, VCOL_SORT_PART); }      /* a package, or a part of one */
static inline int vcol_hdr_listed(const uint8_t *p) { return vcol_hdr_programs(p) || vcol_hdr_objects(p, VCOL_SORT_DATASET) || vcol_hdr_objects(p, VCOL_SORT_ARCHIVE) || vcol_hdr_objects(p, VCOL_SORT_BRANCHES) || vcol_hdr_objects(p, VCOL_SORT_FILES) || vcol_hdr_packed(p); }
/* p: a prefix that is right. Do salt and id stand behind it, or an identity? */
static inline int vcol_hdr_ident(const uint8_t *p) { return (p[VCOL_OFF_STATE] & VCOL_S_IDENT) != 0; }
static inline int vcol_hdr_stamped(const uint8_t *p) { return !vcol_hdr_ident(p) && (p[VCOL_OFF_FLAGS] & VCOL_F_PARTITION || p[VCOL_OFF_STATE] & VCOL_S_VERSION); }
/* a file about the data beside it */
static inline int vcol_hdr_beside(const uint8_t *p) { return (p[VCOL_OFF_SORT] >= VCOL_SORT_PROGRAMS && p[VCOL_OFF_SORT] <= VCOL_SORT_DATASET) || (p[VCOL_OFF_SORT] >= VCOL_SORT_PARTS && p[VCOL_OFF_SORT] <= VCOL_SORT_LOG); }
/* a file of a set of partitions, or a version: it has an id of 32 bytes, at vcol_hdr_id_at */
static inline int vcol_hdr_placed(const uint8_t *p) { return !p[VCOL_OFF_SORT] && (p[VCOL_OFF_FLAGS] & VCOL_F_PARTITION || p[VCOL_OFF_STATE] & VCOL_S_VERSION); }
static inline uint32_t vcol_hdr_id_at(const uint8_t *p) { return vcol_hdr_ident(p) ? VCOL_OFF_PLACE : VCOL_OFF_PART_ID; }
/* bytes between the prefix and what follows */
static inline uint32_t vcol_hdr_more(const uint8_t *p) { return vcol_hdr_ident(p) ? vcol_hdr_beside(p) ? VCOL_SIDE_LEN : VCOL_IDENT_LEN : vcol_hdr_stamped(p) ? VCOL_STAMP_LEN : 0; }
/* where the header of the image begins: B */
static inline uint32_t vcol_hdr_at(const uint8_t *p) { return VCOL_HDR_PREFIX_LEN + vcol_hdr_more(p); }

/* v9os.h: the operating-system layer of the C sources (readers, engine, writer, libvcol, the Python module).
 * On POSIX systems the system headers are used as they are and the v9_* helpers are thin inlines. On Windows (MinGW-w64, 64-bit) the helpers are built from the
 * Win32 API and no pthreads DLL is needed: threads, mutexes, condition variables, read/write locks and once-init come from here (pthread_* names, the subset
 * the sources use), so the extension depends on nothing but the C runtime and zlib.
 * Everything in the sources that is not portable goes through a name that starts with v9_ (or pthread_ / clock_gettime on Windows). */

#ifdef _WIN32
#ifndef __USE_MINGW_ANSI_STDIO
#define __USE_MINGW_ANSI_STDIO 1            /* C99 printf (%zu, %llu) */
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#ifdef near
#undef near
#endif
#ifdef far
#undef far
#endif
#undef FAR
#define FAR                                     /* windows.h makes them `far` and `near`, which are gone now; zlib.h and shlobj.h use them */
#undef NEAR
#define NEAR
#include <malloc.h>
#include <direct.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <limits.h>
#include <process.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#ifdef _MSC_VER
#include <intrin.h>
#endif

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif
#ifndef O_CLOEXEC
#define O_CLOEXEC _O_NOINHERIT
#define O_NONBLOCK 0                               /* there is no pipe among the files that could hold an open up */
#endif

/* ------------------------------------------------------------------ clocks */
#ifndef CLOCK_REALTIME
#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1
#endif
#define clock_gettime v9_clock_gettime
static inline int v9_clock_gettime(int which, struct timespec *t) {
    if (which == CLOCK_MONOTONIC) {
        static LARGE_INTEGER freq;
        LARGE_INTEGER c;
        if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&c);
        t->tv_sec = (time_t)(c.QuadPart / freq.QuadPart);
        t->tv_nsec = (long)((c.QuadPart % freq.QuadPart) * 1000000000LL / freq.QuadPart);
    } else {
        FILETIME ft;
        GetSystemTimePreciseAsFileTime(&ft);
        uint64_t u = ((uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime) - 116444736000000000ull;      /* 100 ns since 1970 */
        t->tv_sec = (time_t)(u / 10000000ull);
        t->tv_nsec = (long)(u % 10000000ull) * 100;
    }
    return 0;
}
static inline void v9_sleep_ms(double ms) { Sleep(ms < 1 ? 1 : (DWORD)ms); }
static inline void v9_yield(void) { SwitchToThread(); }

/* ------------------------------------------------------------------ threads (the subset of pthreads the sources use) */
typedef struct { HANDLE h; } pthread_t;
typedef struct { size_t stacksize; } pthread_attr_t;
typedef SRWLOCK pthread_mutex_t;
typedef CONDITION_VARIABLE pthread_cond_t;
typedef INIT_ONCE pthread_once_t;
typedef struct { SRWLOCK m; CONDITION_VARIABLE c; int readers, writer; } pthread_rwlock_t;
#define PTHREAD_MUTEX_INITIALIZER SRWLOCK_INIT
#define PTHREAD_COND_INITIALIZER CONDITION_VARIABLE_INIT
#define PTHREAD_ONCE_INIT INIT_ONCE_STATIC_INIT

static inline int pthread_attr_init(pthread_attr_t *a) { if (a) a->stacksize = 0; return 0; }
static inline int pthread_attr_setstacksize(pthread_attr_t *a, size_t sz) { if (a) a->stacksize = sz; return 0; }
static inline int pthread_attr_destroy(pthread_attr_t *a) { (void)a; return 0; }

typedef struct { void *(*fn)(void *); void *arg; } V9ThreadStart;
static DWORD WINAPI v9_thread_main(LPVOID p) {
    V9ThreadStart s = *(V9ThreadStart *)p;
    free(p);
    s.fn(s.arg);
    return 0;
}
static inline int pthread_create(pthread_t *t, const pthread_attr_t *attr, void *(*fn)(void *), void *arg) {
    SIZE_T stksz = (attr && attr->stacksize) ? (SIZE_T)attr->stacksize : ((SIZE_T)8 << 20);
    V9ThreadStart *s = (V9ThreadStart *)malloc(sizeof *s);
    if (!s) return ENOMEM;
    s->fn = fn;
    s->arg = arg;
    t->h = CreateThread(NULL, stksz, v9_thread_main, s, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);      /* 8 MiB of address space, like Linux */
    if (!t->h) { free(s); return EAGAIN; }
    return 0;
}
static inline int pthread_join(pthread_t t, void **ret) {
    if (ret) *ret = NULL;
    WaitForSingleObject(t.h, INFINITE);
    CloseHandle(t.h);
    return 0;
}
static inline int pthread_detach(pthread_t t) { CloseHandle(t.h); return 0; }
static inline int pthread_mutex_init(pthread_mutex_t *m, const void *a) { (void)a; InitializeSRWLock(m); return 0; }
static inline int pthread_mutex_destroy(pthread_mutex_t *m) { (void)m; return 0; }
static inline int pthread_mutex_lock(pthread_mutex_t *m) { AcquireSRWLockExclusive(m); return 0; }
static inline int pthread_mutex_trylock(pthread_mutex_t *m) { return TryAcquireSRWLockExclusive(m) ? 0 : EBUSY; }
static inline int pthread_mutex_unlock(pthread_mutex_t *m) { ReleaseSRWLockExclusive(m); return 0; }
static inline int pthread_cond_init(pthread_cond_t *c, const void *a) { (void)a; InitializeConditionVariable(c); return 0; }
static inline int pthread_cond_destroy(pthread_cond_t *c) { (void)c; return 0; }
static inline int pthread_cond_signal(pthread_cond_t *c) { WakeConditionVariable(c); return 0; }
static inline int pthread_cond_broadcast(pthread_cond_t *c) { WakeAllConditionVariable(c); return 0; }
static inline int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m) { SleepConditionVariableSRW(c, m, INFINITE, 0); return 0; }
/* the absolute time is on CLOCK_REALTIME, like the POSIX call */
static inline int pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *abs) {
    struct timespec now;
    v9_clock_gettime(CLOCK_REALTIME, &now);
    double ms = (double)(abs->tv_sec - now.tv_sec) * 1000.0 + (double)(abs->tv_nsec - now.tv_nsec) / 1e6;
    if (ms < 0) ms = 0;
    if (ms > 4e9) ms = 4e9;
    if (!SleepConditionVariableSRW(c, m, (DWORD)ms, 0)) return GetLastError() == ERROR_TIMEOUT ? ETIMEDOUT : EINVAL;
    return 0;
}
typedef struct { void (*fn)(void); } V9Once;
static BOOL CALLBACK v9_once_main(PINIT_ONCE o, PVOID p, PVOID *ctx) { (void)o; (void)ctx; ((V9Once *)p)->fn(); return TRUE; }
static inline int pthread_once(pthread_once_t *o, void (*fn)(void)) {
    V9Once v = {fn};
    return InitOnceExecuteOnce(o, v9_once_main, &v, NULL) ? 0 : EINVAL;
}
static inline int pthread_rwlock_init(pthread_rwlock_t *l, const void *a) {
    (void)a;
    InitializeSRWLock(&l->m);
    InitializeConditionVariable(&l->c);
    l->readers = l->writer = 0;
    return 0;
}
static inline int pthread_rwlock_destroy(pthread_rwlock_t *l) { (void)l; return 0; }
static inline int pthread_rwlock_rdlock(pthread_rwlock_t *l) {
    AcquireSRWLockExclusive(&l->m);
    while (l->writer) SleepConditionVariableSRW(&l->c, &l->m, INFINITE, 0);
    l->readers++;
    ReleaseSRWLockExclusive(&l->m);
    return 0;
}
static inline int pthread_rwlock_wrlock(pthread_rwlock_t *l) {
    AcquireSRWLockExclusive(&l->m);
    while (l->writer || l->readers) SleepConditionVariableSRW(&l->c, &l->m, INFINITE, 0);
    l->writer = 1;
    ReleaseSRWLockExclusive(&l->m);
    return 0;
}
static inline int pthread_rwlock_unlock(pthread_rwlock_t *l) {
    AcquireSRWLockExclusive(&l->m);
    if (l->writer) l->writer = 0; else l->readers--;
    ReleaseSRWLockExclusive(&l->m);
    WakeAllConditionVariable(&l->c);
    return 0;
}

/* ------------------------------------------------------------------ files */
/* The C library says st_ino 0 for every file, and for st_dev the drive or, for an open file, the number of its handle. Who asks whether two names are one file needs what
 * the file system says: the volume and the index of the file */
typedef struct { uint64_t st_ino, st_dev; int64_t st_size, st_mtime, st_mtime_ns; unsigned st_mode; } V9Stat;      /* st_mtime: whole seconds; st_mtime_ns: all that the drive knows, since 1970 */
static inline void v9_stat_from(HANDLE h, const struct _stat64 *s, V9Stat *st) {
    BY_HANDLE_FILE_INFORMATION i;
    memset(st, 0, sizeof *st);
    st->st_size = s->st_size; st->st_mtime = s->st_mtime; st->st_mtime_ns = (int64_t)s->st_mtime * 1000000000; st->st_mode = s->st_mode;
    if (h != INVALID_HANDLE_VALUE && GetFileInformationByHandle(h, &i)) { st->st_ino = (uint64_t)i.nFileIndexHigh << 32 | i.nFileIndexLow; st->st_dev = i.dwVolumeSerialNumber; const int64_t t = (int64_t)((uint64_t)i.ftLastWriteTime.dwHighDateTime << 32 | i.ftLastWriteTime.dwLowDateTime); if (t) st->st_mtime_ns = (t - 116444736000000000ll) * 100; }
}
static inline int v9_fstat(int fd, V9Stat *st) {
    struct _stat64 s;
    if (_fstat64(fd, &s)) { memset(st, 0, sizeof *st); return -1; }
    v9_stat_from((HANDLE)_get_osfhandle(fd), &s, st);
    return 0;
}
static inline int v9_stat(const char *path, V9Stat *st) {
    struct _stat64 s;
    if (_stat64(path, &s)) { memset(st, 0, sizeof *st); return -1; }
    HANDLE h = CreateFileA(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);      /* the flag: folders too */
    v9_stat_from(h, &s, st);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    return 0;
}
#define V9_ISREG(m) (((m) & _S_IFMT) == _S_IFREG)
#define V9_ISDIR(m) (((m) & _S_IFMT) == _S_IFDIR)
#ifndef O_BINARY
#define O_BINARY _O_BINARY
#endif
/* open() that shares delete access like POSIX does: a lock file or a segment that another process still has open can be removed (Windows keeps the name
 * until the last handle is closed, a create of the same name fails with EACCES for that moment: V9_EXCL_BUSY) */
static inline int v9_open(const char *path, int flags, ...) {
    DWORD acc = (flags & _O_WRONLY) ? GENERIC_WRITE : (flags & _O_RDWR) ? (GENERIC_READ | GENERIC_WRITE) : GENERIC_READ;
    DWORD disp = (flags & _O_CREAT) ? ((flags & _O_EXCL) ? CREATE_NEW : (flags & _O_TRUNC) ? CREATE_ALWAYS : OPEN_ALWAYS) : (flags & _O_TRUNC) ? TRUNCATE_EXISTING : OPEN_EXISTING;
    SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, (flags & _O_NOINHERIT) ? FALSE : TRUE};
    HANDLE h;
    for (DWORD wait = 1; (h = CreateFileA(path, acc, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, &sa, disp, FILE_ATTRIBUTE_NORMAL, NULL)) == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION && wait < 256; wait *= 2)
        Sleep(wait);                                                 /* a virus scanner or an indexer looks at it and lets go at once */
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        errno = (e == ERROR_FILE_EXISTS || e == ERROR_ALREADY_EXISTS) ? EEXIST : (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) ? ENOENT : EACCES;
        return -1;
    }
    int fd = _open_osfhandle((intptr_t)h, (flags & (_O_RDONLY | _O_WRONLY | _O_RDWR | _O_APPEND | _O_NOINHERIT)) | _O_BINARY);
    if (fd < 0) CloseHandle(h);
    return fd;
}
#define V9_EXCL_BUSY(e) ((e) == EEXIST || (e) == EACCES)
static inline int v9_getpid(void) { return (int)_getpid(); }
static inline int v9_dup(int fd) { return _dup(fd); }
#define v9_fopen fopen
static inline int v9_close_fd(int fd) { return _close(fd); }
static inline int64_t v9_read(int fd, void *buf, size_t n) {
    return (int64_t)_read(fd, buf, (unsigned)(n > 0x40000000u ? 0x40000000u : n));
}
static inline int64_t v9_write(int fd, const void *buf, size_t n) {
    return (int64_t)_write(fd, buf, (unsigned)(n > 0x40000000u ? 0x40000000u : n));
}
static inline int v9_ftruncate(int fd, uint64_t sz) {                 /* not possible while somebody has the file mapped: readers let go soon, so for about a second it is tried again */
    for (DWORD wait = 1; ; wait *= 2) {
        SetLastError(0);
        if (!_chsize_s(fd, (__int64)sz)) return 0;
        if (GetLastError() != ERROR_USER_MAPPED_FILE) return -1;
        if (wait >= 512) { errno = EACCES; return -1; }
        Sleep(wait);
    }
}
static inline int v9_unlink(const char *path) { return _unlink(path); }
static inline FILE *v9_fdopen(int fd, const char *mode) { return _fdopen(fd, mode); }
static inline char *v9_strdup(const char *s) { return _strdup(s); }
static inline int v9_strcasecmp(const char *a, const char *b) { return _stricmp(a, b); }
/* rename() as POSIX has it: who has the old file open goes on reading it. From Windows 10 1607 on, on NTFS. The numbers are those of winbase.h, which has them only for new targets */
static inline int v9_rename_open(const char *from, const char *to) {
    typedef struct { DWORD flags; HANDLE root; DWORD len; WCHAR name[1]; } Info;
    WCHAR w[1024], full[1024];
    if (!MultiByteToWideChar(CP_ACP, 0, to, -1, w, 1024)) return 0;
    DWORD n = GetFullPathNameW(w, 1024, full, NULL);
    if (!n || n >= 1024) return 0;
    HANDLE h = CreateFileA(from, DELETE | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_WRITE_THROUGH, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    size_t size = sizeof(Info) + n * sizeof(WCHAR);
    Info *i = (Info *)calloc(1, size);
    int ok = 0;
    if (i) {
        i->flags = 1 | 2;                                            /* FILE_RENAME_FLAG_REPLACE_IF_EXISTS, FILE_RENAME_FLAG_POSIX_SEMANTICS */
        i->len = n * (DWORD)sizeof(WCHAR);
        memcpy(i->name, full, n * sizeof(WCHAR));
        ok = SetFileInformationByHandle(h, (FILE_INFO_BY_HANDLE_CLASS)22 /* FileRenameInfoEx */, i, (DWORD)size) != 0;
        free(i);
    }
    CloseHandle(h);
    return ok;
}
static inline int v9_rename_replace(const char *from, const char *to) {
    DWORD e = 0;
    for (DWORD wait = 1; ; wait *= 2) {                              /* who holds one of both without sharing it, a virus scanner or an indexer, lets go at once */
        if (MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return 0;
        e = GetLastError();
        if (e != ERROR_ACCESS_DENIED && e != ERROR_SHARING_VIOLATION && e != ERROR_USER_MAPPED_FILE) break;
        if (v9_rename_open(from, to)) return 0;
        const DWORD a = GetFileAttributesA(to);
        if (wait >= 512 || (a != INVALID_FILE_ATTRIBUTES && (a & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_DIRECTORY)))) break;
        Sleep(wait);
    }
    errno = e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? ENOENT : e == ERROR_NOT_SAME_DEVICE ? EXDEV : EACCES;
    return -1;
}
/* why there was no lock. Some drives have none, such as \\wsl.localhost: that is not somebody else's, and waiting would never end */
static inline int v9_no_lock(void) { const DWORD e = GetLastError(); return e == ERROR_LOCK_VIOLATION || e == ERROR_IO_PENDING ? EWOULDBLOCK : e == ERROR_INVALID_FUNCTION || e == ERROR_NOT_SUPPORTED ? ENOLCK : EIO; }
static inline int v9_flock_ex(int fd, int nonblock) {
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE) { errno = EBADF; return -1; }
    OVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    DWORD flags = LOCKFILE_EXCLUSIVE_LOCK | (nonblock ? LOCKFILE_FAIL_IMMEDIATELY : 0);
    if (!LockFileEx(h, flags, 0, 0xFFFFFFFFu, 0xFFFFFFFFu, &ov)) { errno = v9_no_lock(); return -1; }
    return 0;
}
static inline int v9_flock_sh_nb(int fd) {                           /* does not wait: EWOULDBLOCK */
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE) { errno = EBADF; return -1; }
    OVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    if (!LockFileEx(h, LOCKFILE_FAIL_IMMEDIATELY, 0, 0xFFFFFFFFu, 0xFFFFFFFFu, &ov)) { errno = v9_no_lock(); return -1; }
    return 0;
}
static inline int v9_flock_sh(int fd) {
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE) { errno = EBADF; return -1; }
    OVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    if (!LockFileEx(h, 0, 0, 0xFFFFFFFFu, 0xFFFFFFFFu, &ov)) { errno = v9_no_lock(); return -1; }
    return 0;
}
static inline int v9_funlock(int fd) {
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE) { errno = EBADF; return -1; }
    OVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    return UnlockFileEx(h, 0, 0xFFFFFFFFu, 0xFFFFFFFFu, &ov) ? 0 : -1;
}
static inline int v9_fsync(int fd) { return _commit(fd); }
static inline void v9_fsync_dir(const char *dir) { (void)dir; }              /* NTFS journals the directory entry */
static inline int v9_mkdir(const char *dir) { if (dir[0] && dir[1] == ':' && !dir[2]) { errno = EEXIST; return -1; } return _mkdir(dir); }      /* "C:" is there, whatever Windows says */
static inline int v9_mkdir_own(const char *dir) { return v9_mkdir(dir); }
static inline int v9_link(const char *from, const char *to) {
    if (CreateHardLinkA(to, from, NULL)) return 0;
    DWORD e = GetLastError();
    errno = (e == ERROR_ALREADY_EXISTS || e == ERROR_FILE_EXISTS) ? EEXIST : (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) ? ENOENT : EACCES;
    return -1;
}
/* absolute path of an existing file or directory */
static inline char *v9_realpath(const char *path, char *out) {
    if (!_fullpath(out, path, PATH_MAX)) return NULL;
    if (GetFileAttributesA(out) == INVALID_FILE_ATTRIBUTES) { errno = ENOENT; return NULL; }
    for (char *p = out; *p; p++) if (*p == '\\') *p = '/';            /* the library puts '/' between names: paths are compared with others that were joined */
    return out;
}
/* 1 if the process certainly does not exist any more */
static inline int v9_pid_gone(long pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    if (!h) return GetLastError() == ERROR_INVALID_PARAMETER;
    DWORD code = 0;
    int gone = GetExitCodeProcess(h, &code) && code != STILL_ACTIVE;
    CloseHandle(h);
    return gone;
}
static inline long v9_ncpus(void) {
    DWORD n = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    return n ? (long)n : 1;
}
static inline long v9_pagesize(void) {                                       /* mapping offsets must be multiples of the allocation granularity */
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return (long)si.dwAllocationGranularity;
}
typedef BOOLEAN (NTAPI *V9RtlGenRandomFn)(PVOID, ULONG);
static inline int v9_random_bytes(void *buf, size_t n) {
    static V9RtlGenRandomFn fn;
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    if (!fn) {
        HMODULE mod = GetModuleHandleA("advapi32.dll");
        if (!mod) mod = LoadLibraryA("advapi32.dll");
        if (mod) {
            V9RtlGenRandomFn p = (V9RtlGenRandomFn)(void *)GetProcAddress(mod, "SystemFunction036");
            InterlockedExchangePointer((PVOID volatile *)&fn, (PVOID)p);
        }
        (void)once;
    }
    if (!fn) return -1;
    uint8_t *q = (uint8_t *)buf;
    while (n) {
        ULONG chunk = n > 0x40000000u ? 0x40000000u : (ULONG)n;
        if (!fn(q, chunk)) return -1;
        q += chunk;
        n -= chunk;
    }
    return 0;
}
static inline int v9_random64(uint64_t *out) {            /* 0 on success: bytes from the system's secure random source */
    uint64_t r = 0;
    if (v9_random_bytes(&r, sizeof r) != 0) return -1;
    *out = r;
    return 0;
}
static inline uint64_t v9_random_seed(void) {
    uint64_t r = 0;
    if (v9_random_bytes(&r, sizeof r) != 0) {
        LARGE_INTEGER c;
        QueryPerformanceCounter(&c);
        r = (uint64_t)c.QuadPart ^ ((uint64_t)GetTickCount64() << 20);
    }
    return r;
}
/* read-only mapping of [off, off+len) of a file; NULL on failure */
static inline void *v9_mmap_ro(int fd, uint64_t off, size_t len) {
    HANDLE f = (HANDLE)_get_osfhandle(fd);
    if (f == INVALID_HANDLE_VALUE || !len) { errno = EINVAL; return NULL; }
    HANDLE m = CreateFileMappingA(f, NULL, PAGE_READONLY, 0, 0, NULL);
    if (!m) { errno = ENOMEM; return NULL; }
    void *p = MapViewOfFile(m, FILE_MAP_READ, (DWORD)(off >> 32), (DWORD)(off & 0xffffffffu), len);
    CloseHandle(m);                                                           /* the view keeps the mapping alive */
    if (!p) errno = ENOMEM;
    return p;
}
static inline void v9_munmap(void *p, size_t len) { (void)len; UnmapViewOfFile(p); }
static inline void v9_willneed(void *p, size_t len) { (void)p; (void)len; }
static inline uint64_t v9_avail_mem(void) {
    MEMORYSTATUSEX ms;
    ms.dwLength = sizeof ms;
    if (GlobalMemoryStatusEx(&ms) && ms.ullAvailPhys) return (uint64_t)ms.ullAvailPhys;
    return 256ull << 20;
}
static inline int64_t v9_pread(int fd, void *buf, size_t n, uint64_t off) {
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE) { errno = EBADF; return -1; }
    OVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    ov.Offset = (DWORD)(off & 0xFFFFFFFFu);
    ov.OffsetHigh = (DWORD)(off >> 32);
    DWORD got = 0;
    DWORD want = n > 0x40000000u ? 0x40000000u : (DWORD)n;
    if (!ReadFile(h, buf, want, &got, &ov)) {
        if (GetLastError() == ERROR_HANDLE_EOF) return 0;
        errno = EIO;
        return -1;
    }
    return (int64_t)got;
}
static inline int64_t v9_pwrite(int fd, const void *buf, size_t n, uint64_t off) {
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE) { errno = EBADF; return -1; }
    OVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    ov.Offset = (DWORD)(off & 0xFFFFFFFFu);
    ov.OffsetHigh = (DWORD)(off >> 32);
    DWORD put = 0;
    DWORD want = n > 0x40000000u ? 0x40000000u : (DWORD)n;
    if (!WriteFile(h, buf, want, &put, &ov)) {
        errno = EIO;
        return -1;
    }
    return (int64_t)put;
}
static inline void *v9_aligned_calloc(size_t align, size_t nbytes) {
    if (nbytes == 0) nbytes = align;
    size_t rounded = ((nbytes + align - 1) / align) * align;
    void *p = _aligned_malloc(rounded, align);
    if (p) memset(p, 0, rounded);
    return p;
}
static inline void v9_aligned_free(void *p) { _aligned_free(p); }
/* libzstd, loaded at run time */
static inline void *v9_dlopen(const char *name) { return (void *)LoadLibraryA(name); }
static inline void *v9_dlsym(void *h, const char *sym) { return h ? (void *)GetProcAddress((HMODULE)h, sym) : NULL; }
#define V9_ZSTD_NAMES "libzstd.dll", "zstd.dll"

#else /* ---------------------------------------------------------------- POSIX */
#ifndef _GNU_SOURCE
#endif
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#elif defined(__APPLE__)
#include <sys/random.h>
#include <sys/sysctl.h>
#elif defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__) || defined(__DragonFly__)
#include <sys/sysctl.h>
#endif

#ifndef O_BINARY
#define O_BINARY 0
#endif
/* With -std=c11 the system headers keep back what these helpers need, unless _GNU_SOURCE is defined first. A program that only calls the library does not need them */
#if defined(__STRICT_ANSI__) && !defined(_GNU_SOURCE) && !defined(_DEFAULT_SOURCE) && !defined(__cplusplus)
#define VCOL_NO_HELPERS 1
#endif
#endif
#ifndef VCOL_NO_HELPERS
#ifndef _WIN32
typedef struct stat V9Stat;
#define v9_fstat(fd, st) fstat((fd), (st))
#define v9_stat(path, st) stat((path), (st))
#define V9_ISREG(m) S_ISREG(m)
#define V9_ISDIR(m) S_ISDIR(m)
#define v9_open open
#define V9_EXCL_BUSY(e) ((e) == EEXIST)
static inline int v9_getpid(void) { return (int)getpid(); }
static inline int v9_dup(int fd) { return fcntl(fd, F_DUPFD_CLOEXEC, 0); }      /* a program that is started meanwhile does not get it */
static inline int v9_close_fd(int fd) { return close(fd); }
static inline int64_t v9_read(int fd, void *buf, size_t n) { return (int64_t)read(fd, buf, n); }
static inline int64_t v9_write(int fd, const void *buf, size_t n) { return (int64_t)write(fd, buf, n); }
static inline int v9_ftruncate(int fd, uint64_t sz) { return ftruncate(fd, (off_t)sz); }
static inline int v9_unlink(const char *path) { return unlink(path); }
static inline FILE *v9_fdopen(int fd, const char *mode) { return fdopen(fd, mode); }
static inline FILE *v9_fopen(const char *path, const char *mode) { char m[8]; snprintf(m, sizeof m, "%.6se", mode); return fopen(path, m); }      /* a program that another thread starts does not get it */
static inline char *v9_strdup(const char *s) { return strdup(s); }
static inline int v9_strcasecmp(const char *a, const char *b) { return strcasecmp(a, b); }
static inline int v9_rename_replace(const char *from, const char *to) { return rename(from, to); }
static inline int v9_flock_ex(int fd, int nonblock) { return flock(fd, LOCK_EX | (nonblock ? LOCK_NB : 0)); }
static inline int v9_flock_sh(int fd) { return flock(fd, LOCK_SH); }
static inline int v9_flock_sh_nb(int fd) { return flock(fd, LOCK_SH | LOCK_NB); }
static inline int v9_funlock(int fd) { return flock(fd, LOCK_UN); }
static inline int v9_fsync(int fd) { return fsync(fd); }
static inline void v9_fsync_dir(const char *dir) {
    int fd = open(dir, O_RDONLY | O_CLOEXEC);
    if (fd >= 0) { fsync(fd); close(fd); }
}
static inline int v9_mkdir(const char *dir) { return mkdir(dir, 0777); }
static inline int v9_mkdir_own(const char *dir) { return mkdir(dir, 0700); }      /* for nobody else */
static inline int v9_link(const char *from, const char *to) { return link(from, to); }
static inline char *v9_realpath(const char *path, char *out) { return realpath(path, out); }
static inline int v9_pid_gone(long pid) { return kill((pid_t)pid, 0) != 0 && errno == ESRCH; }
static inline long v9_ncpus(void) { long c = sysconf(_SC_NPROCESSORS_ONLN); return c < 1 ? 1 : c; }
static inline long v9_pagesize(void) { return sysconf(_SC_PAGESIZE); }
static inline void v9_sleep_ms(double ms) {
    struct timespec t = {(time_t)(ms / 1000), (long)((ms - (double)((time_t)(ms / 1000)) * 1000) * 1e6)};
    nanosleep(&t, NULL);
}
static inline void v9_yield(void) { sched_yield(); }
static inline int v9_random_bytes(void *buf, size_t n) {
    uint8_t *q = (uint8_t *)buf;
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__) || defined(__DragonFly__)
    arc4random_buf(q, n);
    return 0;
#else
#if defined(__linux__) && defined(SYS_getrandom)
    size_t got = 0;
    while (got < n) {
        long r = syscall(SYS_getrandom, q + got, n - got, 0);
        if (r > 0) { got += (size_t)r; continue; }
        if (r < 0 && errno == EINTR) continue;
        if (r < 0 && errno == ENOSYS) break;
        return -1;
    }
    if (got == n) return 0;
#endif
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    size_t off = 0;
    while (off < n) {
        ssize_t r = read(fd, q + off, n - off);
        if (r > 0) { off += (size_t)r; continue; }
        if (r < 0 && errno == EINTR) continue;
        close(fd);
        return -1;
    }
    close(fd);
    return 0;
#endif
}
static inline int v9_random64(uint64_t *out) {            /* 0 on success: bytes from the system's secure random source */
    uint64_t r = 0;
    if (v9_random_bytes(&r, sizeof r) != 0) return -1;
    *out = r;
    return 0;
}
static inline uint64_t v9_random_seed(void) {
    uint64_t seed = 0;
    if (v9_random64(&seed) != 0) seed = 0;
    return seed;
}
static inline void *v9_mmap_ro(int fd, uint64_t off, size_t len) {
    void *p = mmap(NULL, len, PROT_READ, MAP_PRIVATE, fd, (off_t)off);
    return p == MAP_FAILED ? NULL : p;
}
static inline void v9_munmap(void *p, size_t len) { munmap(p, len); }
static inline void v9_willneed(void *p, size_t len) { madvise(p, len, MADV_WILLNEED); }
#if defined(__linux__)
/* the limit of the group this process is in, as containers have it; 0: none. left: what is still free of it. The files the system keeps in memory count as free: it gives them up first */
static inline uint64_t v9_group_mem(uint64_t *left) {
    static const char *const at[2][3] = {{"/sys/fs/cgroup/memory.max", "/sys/fs/cgroup/memory.current", "/sys/fs/cgroup/memory.stat"},
        {"/sys/fs/cgroup/memory/memory.limit_in_bytes", "/sys/fs/cgroup/memory/memory.usage_in_bytes", "/sys/fs/cgroup/memory/memory.stat"}};
    for (int k = 0; k < 2; k++) {
        unsigned long long most = 0, used = 0, files = 0;
        char line[128];
        FILE *f = fopen(at[k][0], "re");
        if (!f) continue;
        const int limited = fscanf(f, "%llu", &most) == 1 && most && most < 1ull << 60;      /* "max", or a number near 2^63 */
        fclose(f);
        if (!limited) return 0;
        if ((f = fopen(at[k][1], "re"))) { if (fscanf(f, "%llu", &used) != 1) used = 0; fclose(f); }
        if ((f = fopen(at[k][2], "re"))) {
            while (fgets(line, sizeof line, f)) if (sscanf(line, k ? "total_inactive_file %llu" : "inactive_file %llu", &files) == 1) break;
            fclose(f);
        }
        used = used > files ? used - files : 0;
        if (left) *left = most > used ? most - used : 0;
        return most;
    }
    return 0;
}
#endif
static inline uint64_t v9_avail_mem(void) {
#if defined(__linux__)
    uint64_t left = UINT64_MAX;
    if (v9_group_mem(&left) && left < 1ull << 20) left = 1ull << 20;
    FILE *fp = fopen("/proc/meminfo", "re");
    if (fp) {
        char line[128];
        while (fgets(line, sizeof line, fp)) {
            unsigned long long kb = 0;
            if (sscanf(line, "MemAvailable: %llu kB", &kb) == 1 && kb) { fclose(fp); return (uint64_t)kb * 1024ull < left ? (uint64_t)kb * 1024ull : left; }
        }
        fclose(fp);
    }
    long pages = sysconf(_SC_AVPHYS_PAGES), psz = sysconf(_SC_PAGESIZE);
    if (pages > 0 && psz > 0) return (uint64_t)pages * (uint64_t)psz < left ? (uint64_t)pages * (uint64_t)psz : left;
    if (left != UINT64_MAX) return left;
#elif defined(__APPLE__)
    uint64_t total = 0;
    size_t sz = sizeof total;
    if (sysctlbyname("hw.memsize", &total, &sz, NULL, 0) == 0 && total) return total / 4;
#elif defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__) || defined(__DragonFly__)
    int mib[2] = { CTL_HW, HW_PHYSMEM };
    uint64_t total = 0;
    size_t sz = sizeof total;
    if (sysctl(mib, 2, &total, &sz, NULL, 0) == 0 && total) return total / 4;
#endif
    return 256ull << 20;
}
static inline int64_t v9_pread(int fd, void *buf, size_t n, uint64_t off) { return (int64_t)pread(fd, buf, n, (off_t)off); }
static inline int64_t v9_pwrite(int fd, const void *buf, size_t n, uint64_t off) { return (int64_t)pwrite(fd, buf, n, (off_t)off); }
static inline void *v9_aligned_calloc(size_t align, size_t nbytes) {
    if (nbytes == 0) nbytes = align;
    size_t rounded = ((nbytes + align - 1) / align) * align;
    void *p = NULL;
    if (posix_memalign(&p, align, rounded) != 0) return NULL;
    memset(p, 0, rounded);
    return p;
}
static inline void v9_aligned_free(void *p) { free(p); }
static inline void *v9_dlopen(const char *name) { return dlopen(name, RTLD_NOW | RTLD_LOCAL); }
static inline void *v9_dlsym(void *h, const char *sym) { return dlsym(h ? h : RTLD_DEFAULT, sym); }
#define V9_ZSTD_NAMES "libzstd.so.1", "libzstd.so", "libzstd.1.dylib", "libzstd.dylib"
#if defined(__linux__)
#define V9_ZSTD_SYSTEM_PATHS "/usr/lib/x86_64-linux-gnu/libzstd.so.1", "/usr/lib/aarch64-linux-gnu/libzstd.so.1", "/lib/x86_64-linux-gnu/libzstd.so.1", \
    "/lib/aarch64-linux-gnu/libzstd.so.1", "/usr/lib64/libzstd.so.1", "/lib64/libzstd.so.1", "/usr/lib/libzstd.so.1", "/usr/local/lib/libzstd.so.1"
#elif defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__) || defined(__DragonFly__)
#define V9_ZSTD_SYSTEM_PATHS "/usr/local/lib/libzstd.so.1", "/usr/local/lib/libzstd.so"
#endif
#endif

/* ---- compiler-neutral TLS, inline, prefetch, bit ops, and atomics ----------------------------------------------------------------------------- */
/* the flag that ends something, set by another thread without a lock: 1 when it is there and set */
static inline int v9_told(const volatile int *stop) { return stop && __atomic_load_n(stop, __ATOMIC_ACQUIRE); }
/* the last part of a path, behind the last / (on Windows also \ and the colon of a drive) */
static inline const char *v9_base(const char *path) {
    const char *b = path;
    for (const char *p = path; *p; p++)
#ifdef _WIN32
        if (*p == '/' || *p == '\\' || (*p == ':' && p == path + 1)) b = p + 1;
#else
        if (*p == '/') b = p + 1;
#endif
    return b;
}
static inline const void *v9_memmem(const void *hay, size_t haylen, const void *needle, size_t needlelen) {
    if (needlelen == 0) return hay;
    if (haylen < needlelen) return NULL;
    const uint8_t *h = (const uint8_t *)hay, *nd = (const uint8_t *)needle;
    for (size_t i = 0; i <= haylen - needlelen; i++) {
        if (h[i] == nd[0] && memcmp(h + i, nd, needlelen) == 0) return h + i;
    }
    return NULL;
}
/* Cross-OS context-passing qsort_r (GNU/Linux, Apple/BSD, Windows NT, and any POSIX): cmp takes (a, b, ctx). */
typedef struct { int (*cmp)(const void *, const void *, void *); void *ctx; } V9SortCtx;
#if defined(_WIN32)
static inline int v9_qsort_win_thunk(void *ctx, const void *a, const void *b) {
    V9SortCtx *s = (V9SortCtx *)ctx;
    return s->cmp(a, b, s->ctx);
}
static inline void v9_qsort_r(void *base, size_t n, size_t sz, int (*cmp)(const void *, const void *, void *), void *ctx) {
    V9SortCtx s = {cmp, ctx};
    qsort_s(base, n, sz, v9_qsort_win_thunk, &s);
}
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__DragonFly__)
static inline int v9_qsort_bsd_thunk(void *ctx, const void *a, const void *b) {
    V9SortCtx *s = (V9SortCtx *)ctx;
    return s->cmp(a, b, s->ctx);
}
static inline void v9_qsort_r(void *base, size_t n, size_t sz, int (*cmp)(const void *, const void *, void *), void *ctx) {
    V9SortCtx s = {cmp, ctx};
    qsort_r(base, n, sz, &s, v9_qsort_bsd_thunk);
}
#elif defined(__linux__) && defined(__GLIBC__) && defined(_GNU_SOURCE)
static inline void v9_qsort_r(void *base, size_t n, size_t sz, int (*cmp)(const void *, const void *, void *), void *ctx) {
    qsort_r(base, n, sz, cmp, ctx);
}
#else
static inline void v9_qsort_r(void *base, size_t n, size_t sz, int (*cmp)(const void *, const void *, void *), void *ctx) {
    /* Portable thread-safe fallback (e.g. OpenBSD / musl / unknown POSIX): in-place heapsort */
    if (n < 2 || !sz) return;
    uint8_t *b = (uint8_t *)base, stack[256];
    uint8_t *tmp = sz <= sizeof stack ? stack : (uint8_t *)malloc(sz);
    if (!tmp) return;
    for (size_t i = n / 2; i > 0; i--) {
        size_t p = i - 1;
        while (1) {
            size_t l = 2 * p + 1, r = l + 1, m = p;
            if (l < n && cmp(b + l * sz, b + m * sz, ctx) > 0) m = l;
            if (r < n && cmp(b + r * sz, b + m * sz, ctx) > 0) m = r;
            if (m == p) break;
            memcpy(tmp, b + p * sz, sz); memcpy(b + p * sz, b + m * sz, sz); memcpy(b + m * sz, tmp, sz);
            p = m;
        }
    }
    for (size_t end = n; end > 1; end--) {
        size_t last = end - 1;
        memcpy(tmp, b, sz); memcpy(b, b + last * sz, sz); memcpy(b + last * sz, tmp, sz);
        size_t p = 0;
        while (1) {
            size_t l = 2 * p + 1, r = l + 1, m = p;
            if (l < last && cmp(b + l * sz, b + m * sz, ctx) > 0) m = l;
            if (r < last && cmp(b + r * sz, b + m * sz, ctx) > 0) m = r;
            if (m == p) break;
            memcpy(tmp, b + p * sz, sz); memcpy(b + p * sz, b + m * sz, sz); memcpy(b + m * sz, tmp, sz);
            p = m;
        }
    }
    if (tmp != stack) free(tmp);
}
#endif
#if defined(_MSC_VER)
#define V9_THREAD_LOCAL __declspec(thread)
#define V9_ALWAYS_INLINE __forceinline
#if defined(_M_X64) || defined(_M_IX86)
#define V9_PREFETCH(p) _mm_prefetch((const char *)(p), _MM_HINT_T0)
#else
#define V9_PREFETCH(p) ((void)(p))
#endif
static inline int v9_clz32(uint32_t x) { unsigned long i = 0; return _BitScanReverse(&i, x) ? (int)(31u - i) : 32; }
static inline int v9_ctz32(uint32_t x) { unsigned long i = 0; return _BitScanForward(&i, x) ? (int)i : 32; }
static inline int v9_popcount32(uint32_t x) { return (int)__popcnt(x); }
static inline uint64_t v9_bswap64(uint64_t x) { return _byteswap_uint64(x); }
static inline uint64_t v9_atomic_load_u64(const uint64_t *p) { return (uint64_t)InterlockedCompareExchange64((volatile LONG64 *)p, 0, 0); }
static inline void v9_atomic_store_u64(uint64_t *p, uint64_t v) { InterlockedExchange64((volatile LONG64 *)p, (LONG64)v); }
static inline uint64_t v9_atomic_fetch_add_u64(uint64_t *p, uint64_t v) { return (uint64_t)InterlockedExchangeAdd64((volatile LONG64 *)p, (LONG64)v); }
static inline int v9_atomic_load_i32(const int *p) { return (int)InterlockedCompareExchange((volatile LONG *)p, 0, 0); }
static inline void v9_atomic_store_i32(int *p, int v) { InterlockedExchange((volatile LONG *)p, (LONG)v); }
static inline int v9_atomic_add_fetch_i32(int *p, int v) { return (int)(InterlockedExchangeAdd((volatile LONG *)p, (LONG)v) + v); }
static inline int v9_atomic_sub_fetch_i32(int *p, int v) { return (int)(InterlockedExchangeAdd((volatile LONG *)p, -(LONG)v) - v); }
static inline int v9_atomic_fetch_sub_i32(int *p, int v) { return (int)InterlockedExchangeAdd((volatile LONG *)p, -(LONG)v); }
static inline uint32_t v9_atomic_fetch_add_u32(uint32_t *p, uint32_t v) { return (uint32_t)InterlockedExchangeAdd((volatile LONG *)p, (LONG)v); }
static inline uint32_t v9_atomic_fetch_sub_u32(uint32_t *p, uint32_t v) { return (uint32_t)InterlockedExchangeAdd((volatile LONG *)p, -(LONG)v); }
static inline uint32_t v9_atomic_load_u32(const uint32_t *p) { return (uint32_t)InterlockedCompareExchange((volatile LONG *)p, 0, 0); }
static inline uint8_t v9_atomic_load_u8(const uint8_t *p) { return *(const volatile uint8_t *)p; }
static inline void v9_atomic_store_u8(uint8_t *p, uint8_t v) { *(volatile uint8_t *)p = v; }
#else
#define V9_THREAD_LOCAL _Thread_local
#define V9_ALWAYS_INLINE inline __attribute__((always_inline))
#define V9_PREFETCH(p) __builtin_prefetch(p)
static inline int v9_clz32(uint32_t x) { return __builtin_clz(x); }
static inline int v9_ctz32(uint32_t x) { return __builtin_ctz(x); }
static inline int v9_popcount32(uint32_t x) { return __builtin_popcount(x); }
static inline uint64_t v9_bswap64(uint64_t x) { return __builtin_bswap64(x); }
static inline uint64_t v9_atomic_load_u64(const uint64_t *p) { return __atomic_load_n(p, __ATOMIC_RELAXED); }
static inline void v9_atomic_store_u64(uint64_t *p, uint64_t v) { __atomic_store_n(p, v, __ATOMIC_RELAXED); }
static inline uint64_t v9_atomic_fetch_add_u64(uint64_t *p, uint64_t v) { return __atomic_fetch_add(p, v, __ATOMIC_RELAXED); }
static inline int v9_atomic_load_i32(const int *p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static inline void v9_atomic_store_i32(int *p, int v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }
static inline int v9_atomic_add_fetch_i32(int *p, int v) { return __atomic_add_fetch(p, v, __ATOMIC_RELAXED); }
static inline int v9_atomic_sub_fetch_i32(int *p, int v) { return __atomic_sub_fetch(p, v, __ATOMIC_ACQ_REL); }
static inline int v9_atomic_fetch_sub_i32(int *p, int v) { return __atomic_fetch_sub(p, v, __ATOMIC_RELEASE); }
static inline uint32_t v9_atomic_fetch_add_u32(uint32_t *p, uint32_t v) { return __atomic_fetch_add(p, v, __ATOMIC_RELAXED); }
static inline uint32_t v9_atomic_fetch_sub_u32(uint32_t *p, uint32_t v) { return __atomic_fetch_sub(p, v, __ATOMIC_RELEASE); }
static inline uint32_t v9_atomic_load_u32(const uint32_t *p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static inline uint8_t v9_atomic_load_u8(const uint8_t *p) { return __atomic_load_n(p, __ATOMIC_RELAXED); }
static inline void v9_atomic_store_u8(uint8_t *p, uint8_t v) { __atomic_store_n(p, v, __ATOMIC_RELAXED); }
#endif

/* ---- scratch files next to an output: unpredictable names, created exclusively ---------------------------------------------------------------- */
/* 16 hex digits from the secure random source. If that source is unavailable the digits come from the clock and the process id: such a name can be guessed,
 * so the files made with it are still created with v9_fopen_excl, which fails (rather than follows a planted link or reuses a planted file). */
static inline void v9_token(char out[17]) {
    uint64_t r = 0;
    if (v9_random64(&r) != 0) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); r = ((uint64_t)t.tv_nsec << 20) ^ ((uint64_t)t.tv_sec * 0x9E3779B97F4A7C15ull) ^ ((uint64_t)v9_getpid() << 40); }
    snprintf(out, 17, "%016llx", (unsigned long long)r);
}
#endif                                                              /* VCOL_NO_HELPERS */

/* ---- memory, threads, compression and settings for all of the library */
#ifdef __cplusplus
extern "C" {
#endif

void v9_free(void *p);
/* Limits the threads used inside later calls of the calling thread (0 = no limit: up to 8 CPUs or VCOL_THREADS). */
void v9_set_thread_limit(uint32_t n);

/* libzstd is loaded when it is first needed */
int v9z_have_compress(void);
void *v9z_cctx_new(void);
void v9z_cctx_free(void *c);
size_t v9z_bound(size_t n);
int64_t v9z_compress(void *cctx, void *dst, size_t cap, const void *src, size_t n, int level);
void v9_sha256(const uint8_t *p, uint64_t n, uint8_t out[32]);
/* Process-wide defaults for files opened afterwards (also VCOL_LIMIT_MB and VCOL_NO_MMAP=1 in the environment, read at first use).
 * Limit: the cap on any single decoded column or full-table result; 0 restores 4 GiB. No-mmap: read each file into private memory instead of mapping it, so that
 * a file truncated or rewritten by another process cannot crash or change a reader (needs memory equal to the file). Use both for files you do not trust. */
void v9_set_default_limit(uint64_t max_column_bytes);
uint64_t v9_get_default_limit(void);
void v9_set_no_mmap(int on);
int v9_get_no_mmap(void);
/* 1: files from others. Sets the limit to 256 MiB, turns mapping off, and every table opened afterwards (w5set_open and all that is built on it) is verified
 * whole before its first value is given out. 0: tables are no longer verified; limit and mapping stay as they are. Also VCOL_UNTRUSTED=1 in the environment. */
void v9_set_untrusted(int on);
int v9_get_untrusted(void);

#ifdef __cplusplus
}
#endif

/* Unified layout, footer version 6 (5 is read, too): header | metadata | partition blocks | models | programs | master | footer. Format: SPEC.md section 19.
 * This is the core: it gives the rows of any stored column as fixed width bytes. vcol/v5.py puts strings, lists, media and documents together from them.
 * A V5File is not safe for use by two threads at once. */

enum { V5_LOAD = 0, V5_ZSTD = 1, V5_PLANES = 2, V5_ADD = 3, V5_DELTA = 4, V5_DICT = 5, V5_CONST = 6, V5_SPLAT = 7, V5_RUNS = 8, V5_BITS = 9,
       V5_SPARSE = 0x0A, V5_COPY = 0x0B, V5_HUFFMAN = 0x0C, V5_ANS = 0x0D, V5_MARKOV = 0x0E, V5_RANGE = 0x0F,
       V5_PREDICT = 0x10, V5_GSRVQ = 0x11, V5_ATOMS = 0x12, V5_PATCH = 0x13, V5_WAVE = 0x14, V5_PATCHIN = 0x15, V5_SCALE = 0x16, V5_JOIN = 0x17, V5_MOTION = 0x18, V5_TOKENS = 0x19, V5_SYMBOLS = 0x1A, V5_SIZES = 0x1B, V5_FILTER = 0x1C, V5_GREEN = 0x1D, V5_TIMES = 0x1E, V5_FIRST = 0x1F, V5_LZMA = 0x20, V5_TEXT = 0x21, V5_RADIX = 0x22, V5_EMIT = 0xFF };
enum { V5M_VALUES = 1, V5M_ZDICT = 3, V5M_MARKOV = 4, V5M_TENSOR = 7, V5M_ATOMS = 8, V5M_WAVE = 9, V5M_WORDS = 10, V5M_SIZES = 11 };
#define V5_NONE 0xFFFFFFFFu

typedef struct V5File V5File;
typedef struct {
    const uint8_t *name, *extra;
    uint64_t rows, width, nulls;          /* width: bytes of one row, 0 for a column without an element type */
    uint32_t name_len, extra_len, dtype, elem, parent, space, parts;
    uint8_t role, rank, quality, order, stages, pad[3];
    float target;
} V5Col;
/* A file with a table list holds several tables (SPEC 19.2.3), and one without it a single table that has no name. Their columns are numbered through the whole file, each table has a row
 * space without a parent, and first .. first + ncols are its columns, hidden ones too */
#define V5_TABLES_MOST 0xFFFFFEu                                             /* the largest id */
#define V5_TABLE_NAME  1000u                                                 /* bytes of a name at most, as in a database file */
typedef struct { uint32_t id, space, first, ncols, cluster, order; uint64_t rows; const uint8_t *name; uint32_t name_len; uint8_t content; } V5Table;      /* cluster, order: V5_NONE or the columns, as in v5_info */
typedef struct { uint64_t first, rows, level_off; uint32_t chunks, levels, flags, grain, chunk, ncols; const uint8_t *tables; uint64_t tables_len; } V5Part;

/* len 0: to the end of the file. profile 0: nothing is decompressed; 1: zstd and the simple ops; 2: every op.
 * A file with a critical extension record is refused, unless V5_KNOWS is added to the profile: then the caller looks at the records itself (v5_extra, part 6) */
#define V5_KNOWS 0x100
V5File *v5_open(const char *path, uint64_t off, uint64_t len, int profile, char *err, size_t errlen);
V5File *v5_open_buf(const uint8_t *buf, uint64_t len, int profile, char *err, size_t errlen);
void v5_close(V5File *f);
/* out: rows, columns, partitions, spaces, models, content byte, cluster column, order column (V5_NONE: none) */
void v5_info(const V5File *f, uint64_t out[8]);
uint32_t v5_tables(const V5File *f, const V5Table **out);                   /* how many the table list has, 0: the file has none and is one table */
uint32_t v5_table_next(const V5File *f);                                    /* the id for a new table: ids are never given again */
int v5_integrity(const V5File *f, W5Integrity *out);
uint32_t v5_model_kind(const V5File *f, uint32_t i);                         /* V5M_.., 0: no such model */
int v5_col(const V5File *f, uint32_t i, V5Col *out);
int v5_space(const V5File *f, uint32_t i, uint64_t out[3]);                  /* parent space, rows, ends column */
/* metadata part 5 (paths of documents, changes of the schema) or 6 (extension records), checked when the file was opened; NULL: the file has none */
const uint8_t *v5_extra(const V5File *f, uint32_t part, uint64_t *len);
/* one row of n lists: what[4 * k] = ends column (V5_NONE: one value per row), index column (V5_NONE: none), ends of the texts (V5_NONE: numbers), column of the values.
 * out, per list: u32 number of values, for texts their u32 lengths, the values. -> size, -1: error, -2: cap is too small */
int64_t v5_lists(V5File *f, const uint32_t *what, uint32_t n, uint64_t row, uint8_t *out, uint64_t cap, char *err, size_t errlen);
/* rows [start[k], start[k] + count[k]) of a column, one range after the other */
int v5_read(V5File *f, uint32_t col, const uint64_t *start, const uint64_t *count, uint64_t n, uint8_t *out, uint64_t out_len, char *err, size_t errlen);
/* the k-th partition of a column, with its level tables, row map and chunk table in memory */
int v5_part(V5File *f, uint32_t col, uint32_t k, V5Part *out, char *err, size_t errlen);
int v5_verify(V5File *f, char *err, size_t errlen);
void v5_stats(V5File *f, uint64_t out[2], int reset);                       /* reads of the file after open, bytes read */
uint64_t v5_readahead_window(const V5File *f);                              /* current auto-scaling read-ahead window in bytes */

/* what the writer uses; sizes or -1 */
int64_t v5_zstd(uint8_t *dst, size_t cap, const uint8_t *src, size_t n, int level, const uint8_t *dict, size_t dict_len);
int64_t v5_train(uint8_t *dict, size_t cap, const uint8_t *samples, const uint64_t *sizes, uint32_t n);
int64_t v5_ans(uint8_t *dst, size_t cap, const uint8_t *src, size_t n);
void v5_markov_table(const uint8_t *src, size_t n, uint32_t *counts);       /* adds to counts[65536] */
void v5_markov_norm(const uint32_t *counts, uint8_t *table);                /* 131072 bytes */
int64_t v5_markov(uint8_t *dst, size_t cap, const uint8_t *src, size_t n, const uint8_t *table);
int v5_unpredict(uint8_t *out, const uint8_t *src, uint64_t n, int mode, uint32_t near, uint32_t far, uint32_t w);
void v5_free(void *p);
int64_t v5_tensor(const uint8_t *data, uint32_t elem, uint32_t rank, const uint64_t *shape, double max_rmse, int level, uint8_t **out);
/* many chunks of one shape with one codebook: the archive is kept in *out, v5_tensor_part gives the head (part -1) or a payload. ok[k]: chunk k keeps the limit */
int64_t v5_tensor_set(const uint8_t *data, uint32_t elem, uint32_t rank, const uint64_t *shape, uint32_t chunks, double max_rmse, int level, uint8_t *ok, uint8_t **out);
int64_t v5_tensor_part(const uint8_t *archive, uint64_t len, int64_t part, uint8_t **out);
/* the archive with its super-blocks in raw zstd frames and no zstd dictionary, so that the coders of the file can work on them; v5_free */
int64_t v5_tensor_raw(const uint8_t *archive, uint64_t len, uint8_t **out);
/* The cheapest of constant, raw, zstd, Huffman and ANS for n bytes that lie step bytes apart. code: the instruction. price: ns = size * ns_byte + n * ns[code] */
int64_t v5_pack(uint8_t *dst, size_t cap, const uint8_t *src, size_t n, size_t step, int level, double ns_byte, const double *ns, uint32_t allow, int *code);
int64_t v5_zstd_prefix(uint8_t *dst, size_t cap, const uint8_t *src, size_t n, int level, const uint8_t *prefix, size_t plen);

/* Vocabularies of version 5: characters, words, phrases and sentences that texts share, with whole number probabilities. Format: SPEC.md section 19.6, model kind 10. */

typedef struct { uint16_t id, less, into; } V5Slot;                          /* symbol, its frequency - 1, how far into its range */
typedef struct { uint32_t at, bits; } V5Class;                                 /* where the slots of a class begin, and its precision */
typedef struct {
    uint32_t count, classes, bits; const uint8_t *len, *text; uint32_t *at; uint8_t *near; V5Slot *slot;      /* near: the first 16 bytes of every entry */
    uint32_t *freq, *cum, *row; uint8_t *of, *next; V5Class in[128];          /* of: class of an entry; next, row: class after class: the slot's class; frequency | start << 16 */
} V5Words;

/* decoders: 0 or -1. m must stay in memory as long as the vocabulary is used */
int v5w_open(const uint8_t *m, uint64_t len, V5Words *w);
void v5w_close(V5Words *w);
int v5w_symbols(const V5Words *w, const uint8_t *p, uint64_t len, uint8_t *out, uint64_t n);      /* p: after the 4 byte count; out: n x u16 */
int64_t v5w_size(const V5Words *w, const uint8_t *ids, uint64_t n, unsigned width, uint64_t most);    /* bytes of the text, -1: bad id or more than most */
void v5w_text(const V5Words *w, const uint8_t *ids, uint64_t n, unsigned width, uint8_t *out, uint64_t size);

int v5w_shares(const uint8_t *code, uint32_t n, unsigned bits, uint32_t *f);      /* weights -> whole frequencies that sum to 2^bits, each at least 1; -1: a bad weight */

/* encoders */
uint8_t v5w_code_of(double part);                                             /* part of the largest -> the nearest weight */
typedef struct V5Splitter V5Splitter;
/* texts back to back, text k ends at ends[k]. share: text in all / text here. seen: bytes that occur anywhere. most: entries. *out: the model (v5_free) -> size, 0: nothing worth it, -1: no memory.
 * The number of threads changes only the time. models: with given > 0, the entries of these vocabularies are used and nothing is learned; parts[k]: how much of the text model k is for */
int64_t v5_words_learn(const uint8_t *text, const uint64_t *ends, uint64_t n, double share, const uint8_t seen[256], uint32_t most, int threads,
                       const uint8_t *const *models, const uint64_t *sizes, const double *parts, uint32_t given, uint8_t **out);
/* the same vocabulary with the chances it has in these texts (cut as the chunks will be) and up to `classes` classes, so that an entry depends on the one before */
int64_t v5_words_count(const uint8_t *m, uint64_t len, const uint8_t *text, const uint64_t *ends, uint64_t n, double share, uint32_t classes, int threads, uint8_t **out);
V5Splitter *v5_words_open(const uint8_t *m, uint64_t len);
void v5_words_close(V5Splitter *s);
/* the cheapest way to write src with the entries -> number of u16 ids (room for n), -1: a byte that has no entry. Safe in several threads */
int64_t v5_words_split(const V5Splitter *s, const uint8_t *src, uint64_t n, uint16_t *ids);
int64_t v5_words_code(const V5Splitter *s, const uint16_t *ids, uint64_t n, uint8_t *dst, uint64_t cap);      /* a stream for v5w_symbols with its count -> size; cap: 36 + 4 n */
int v5_long(const uint8_t *s, uint32_t n, uint32_t least, uint8_t *lit, uint32_t *run, uint32_t *len, uint32_t *code, uint32_t count[2]);      /* COPY with long copies only; room for n of each */

/* Decoder steps of version 5 that need more than a few lines, and the encoders for them. Format: SPEC.md section 19.5. No function here touches a file. */

uint32_t v5_crc(uint32_t c, const uint8_t *p, uint64_t n);                          /* goes on from c, like crc32() of zlib */

/* decoders: 0 or -1. The caller has the output size from the stream and gives a buffer of that size */
int v5o_huffman(const uint8_t *p, uint64_t len, uint8_t *out, uint64_t n);          /* p: after the 4 byte size */
int v5o_range(const uint8_t *p, uint64_t len, unsigned back, uint8_t *out, uint64_t n);
int v5o_lzma(const uint8_t *p, uint64_t len, uint32_t arg, uint8_t *out, uint64_t n);     /* raw LZMA2, p: after the 4 byte size; arg: see SPEC 19.5 */
int v5_lzma_arg_ok(uint32_t arg);
int v5o_text(const uint8_t *p, uint64_t len, uint32_t arg, uint8_t *out, uint64_t n);     /* the slow text model, p: after the 4 byte size; see SPEC 19.5 */
int64_t v5_text_pack(uint8_t *dst, size_t cap, const uint8_t *src, size_t n, uint32_t *arg);
uint32_t v5_text_arg(size_t n);
uint32_t v5_lzma_arg(size_t n);
/* n bytes -> 4 byte size + raw LZMA2 at preset 9 extreme; *arg: the argument of the instruction. -1: no room or an error */
int64_t v5_lzma(uint8_t *dst, size_t cap, const uint8_t *src, size_t n, uint32_t *arg);
/* JPEG files as Lepton files, about a fifth smaller and back byte for byte (SPEC 19.14): by the crate lepton_jpeg in _safe/ffi, whose functions vcol_lepton_* lib.rs declares the same by hand.
 * No C code looks into such a file but for its size */
#define W5_LEPTON_MOST (64ull << 20)                                 /* bytes of a JPEG file at most */
int vcol_lepton_here(void);                                          /* 0: this library was built without it */
uint64_t vcol_lepton_pack(const uint8_t *p, uint64_t n, uint8_t *out);
int vcol_lepton_unpack(const uint8_t *p, uint64_t n, uint8_t *out, uint64_t size);
int64_t w5_lepton_pack(const uint8_t *p, uint64_t n, uint8_t **out); /* -> size of *out (malloc), or -1: not a JPEG file of the kinds done, damaged, too large or not smaller */
int w5_lepton_is(const uint8_t *p, uint64_t n);
int w5_lepton_size(const uint8_t *p, uint64_t n, uint64_t *size);    /* the size of the file it came from */
int w5_lepton_unpack(const uint8_t *p, uint64_t n, uint8_t *out, uint64_t size);
/* literals, literal lengths, match lengths, distance codes; m sequences. size: what it gives, or -1 */
int64_t v5o_copy_size(const uint8_t *const r[4], const uint64_t n[4], const unsigned w[3], uint64_t max);
int v5o_copy(const uint8_t *const r[4], const uint64_t n[4], const unsigned w[3], uint8_t *out, uint64_t size);

typedef struct { uint32_t form, order, idw, terms, count, size; uint32_t dim[4]; float *table; } V5Atoms;     /* table: count x size */
int v5o_atoms_open(const uint8_t *m, uint64_t len, uint64_t max, V5Atoms *a);
int v5o_atoms(const V5Atoms *a, const uint8_t *ids, const uint8_t *weights, uint64_t rows, uint8_t *out);

typedef struct { uint32_t mode, n, elem, ch, h, w, color; const uint8_t *steps; int32_t *basis; uint16_t *scan; uint64_t coefs, bytes; int16_t *pairs, *across; uint32_t limit; } V5Wave;  /* coefs, bytes: per row. pairs, across, limit: jpeg.c, wave_quick */
int v5o_wave_open(const uint8_t *m, uint64_t len, uint64_t max, V5Wave *t);
int v5o_wave(const V5Wave *t, const uint8_t *coefs, uint64_t rows, uint8_t *out);
void v5o_wave_close(V5Wave *t);

/* Frames with moved blocks. arg: width, height << 13, channels - 1 << 26, two bytes per value << 28, blocks of 16 instead of 8 << 29.
 * in: the first frame, then per frame the differences to the block of the frame before that the vector names; vec: for all blocks dy, then dx, i8 */
int v5o_motion(uint8_t *out, const uint8_t *in, uint64_t n, const uint8_t *vec, uint64_t nv, uint32_t arg);

/* Differences with the chances that fit the size of the differences around them (model kind 11, SPEC.md 19.6) */
typedef struct { uint32_t form, width, near, far, tables, symbols; const uint8_t *map; uint32_t *slot; } V5Sizes;     /* slot: tables x 4096: symbol | frequency - 1 << 6 | place in its range << 18 */
int v5o_sizes_open(const uint8_t *m, uint64_t len, V5Sizes *t);
void v5o_sizes_close(V5Sizes *t);
int v5o_sizes(const V5Sizes *t, const uint8_t *p, uint64_t len, uint8_t *out, uint64_t n);      /* p: after the 4 byte count; n numbers of t->width bytes */
/* 16 bit sound: adds the guess from earlier samples. arg: order | channels << 8 | shift << 16 | log2 of the block << 24 */
int v5o_filter(uint8_t *out, const uint8_t *in, uint64_t n, const uint8_t *coefs, uint64_t nc, uint32_t arg);
int v5o_green(uint8_t *x, uint64_t n, uint32_t arg);                               /* in place: channels 0 and 2 get channel 1 back. arg: width | channels << 8 */

/* encoders: size or -1 */
int v5_sizes_count(const uint8_t *src, uint64_t n, const uint8_t head[16], uint32_t *counts);       /* adds to 1024 x 64 counts; head: the first 16 bytes of the model */
int64_t v5_sizes_model(const uint32_t *counts, const uint8_t head[16], double share, uint8_t *out);      /* out: room for 16 + 1024 + 4096. share: all values / counted values */
int64_t v5_sizes(uint8_t *dst, size_t cap, const uint8_t *src, uint64_t n, const uint8_t *model, uint64_t mlen);
int v5_filter(const uint8_t *src, uint64_t n, uint32_t arg, uint8_t *coefs, uint8_t *out);
int v5_green(const uint8_t *src, uint64_t n, uint32_t arg, uint8_t *out);
/* looks for the vectors of whole frames and gives them and the differences (both as v5o_motion reads them) -> blocks that moved, or -1 */
int64_t v5_motion(const uint8_t *src, uint64_t n, uint32_t arg, uint8_t *vec, uint64_t nv, uint8_t *out);
int64_t v5_huffman(uint8_t *dst, size_t cap, const uint8_t *src, size_t n);
int64_t v5_range(uint8_t *dst, size_t cap, const uint8_t *src, size_t n, unsigned back);
/* out: 4 x u32 arrays / bytes of room n; counts[0] literals, counts[1] sequences */
uint64_t v5_repeats(const uint8_t *src, uint64_t n);
int v5_wave(const uint8_t *model, uint64_t mlen, const uint8_t *coefs, uint64_t rows, uint8_t *out, uint64_t cap);
int v5_atoms(const uint8_t *model, uint64_t mlen, const uint8_t *ids, const uint8_t *weights, uint64_t rows, uint8_t *out, uint64_t cap);

/* Helpers of the version 5 writer, see v5make.c. */
typedef struct V5Shred V5Shred;
int64_t v5_unique(const uint8_t *s, const uint64_t *ends, uint64_t n, uint64_t most, uint32_t *number, uint32_t *first);
void v5_marks(const uint8_t *x, uint64_t rows, uint64_t items, uint32_t width, uint64_t *out);
V5Shred *v5_shred(const uint8_t *m, uint64_t len);
uint64_t v5_shred_get(const V5Shred *s, uint64_t what, uint64_t o[8]);
void v5_shred_free(V5Shred *s);

/* Text, labels and files of a version 5 file as flat arrays: no object per row. See v5text.c. */

/* value k of the table is data[offsets[k] .. offsets[k + 1]). Row r is value ids[r], or value r when ids is NULL. valid: one byte per row, NULL: no nulls.
 * (the layout of Arrow: LargeBinary, and Dictionary<uint32, LargeBinary> with ids; only the validity is bytes here and bits there) */
typedef struct { uint64_t rows, values, bytes; uint64_t *offsets; uint8_t *data; uint32_t *ids; uint8_t *valid; } V5Text;

int v5_text(V5File *f, uint32_t col, uint64_t start, uint64_t count, int utf8, V5Text *out, char *err, size_t errlen);
void v5_text_free(V5Text *t);
/* one value per row: offsets has rows + 1 places, data has v5_text_size() bytes. ids NULL: rows are the values of the table, a null row is empty */
uint64_t v5_text_size(const uint64_t *offsets, const uint32_t *ids, const uint8_t *valid, uint64_t rows);
void v5_text_flat(const uint64_t *offsets, const uint8_t *data, const uint32_t *ids, const uint8_t *valid, uint64_t rows, uint64_t *out_offsets, uint8_t *out);
/* out[k] = 1 where low <= value k <= high, as bytes */
void v5_text_match(const uint64_t *offsets, const uint8_t *data, uint64_t values, const uint8_t *low, uint64_t low_len, const uint8_t *high, uint64_t high_len, uint8_t *out);
int v5_utf8(const uint8_t *s, uint64_t n);
/* the writer: the m values that v5_unique found, sorted by value (by = 1) or the most frequent first. number: changed to the place of its value; ends, data: the sorted values. -> bytes, -1: no memory */
int64_t v5_text_sort(const uint8_t *s, const uint64_t *ends, uint32_t *number, uint64_t n, const uint32_t *first, uint64_t m, int by, uint64_t *out_ends, uint8_t *out);

/*
 * gs_rvq_t.h — GS-RVQ-T: Complete C11 Backend for Efficient Tensor, Matrix,
 *              and Vector Storage & Cache-Hot Fetching.
 *
 * Architecture:
 *   - Slim 128-byte explicit Little-Endian header + CRC32C + header-first
 *     (N+1) u32/u64 offset table (4-8 B/super-block) + lazy EOF stats tail.
 *   - Tiny L1-pinned atomic codebook (ternary bitmasks, INT8, or FP16) +
 *     capped depth-2 intermediate arena (frequency-sorted M_hot slab in L2/L3,
 *     1-level cold recipes over L1 atoms) with factored outer magnitude + sign.
 *   - Closed-loop Gain-Shape RVQ stages in raw value space (zero drift).
 *   - Disjoint canonical value-indexed sparse codec (.gsrvqsp-T): implicit 0,
 *     inline +-1..+-121, +Inf, -Inf, qNaN, -0.0, ext_i8/i32/i64/f32/f64,
 *     exact raw NaN/f16/bf16 tags, ULEB128 gap lists, strict bounds checks.
 *   - Pre-stripped non-finite & extreme-outlier exception lane (finite math!).
 *   - Bit-exact lossless engine using wrapping mod-2^W integer deltas and
 *     order-preserving IEEE-754 float bijection (preserving -0.0, +-Inf, all NaNs).
 *   - Adaptive per-super-block routing: RAW_SHUFFLE, GROUP_QUANT, PALETTE,
 *     SPARSE, HIER_DICT, DIRECT_LL.
 *   - Optional 2D DCT-II spectrum tail (exact-first S_exact -> filtered S_sub)
 *     for spatial grids (is_spatial_grid == 1).
 *   - Cost-gated r-level shared-table cascade (re-expanded once at reader open).
 *   - Auto-gated shared Zstd dictionary (ZDICT_trainFromBuffer).
 *   - Ordered sequence modes: DPCM_K1 (closed-loop GOP keyframes + SKIP) and
 *     orthogonal 1D Haar GOP (HAAR_GOP).
 *   - Zero-materialization MatVec (y = W x) directly over HIER_DICT slabs.
 *
 * Only external dependency: libzstd (+ libm).
 */

#ifdef __cplusplus
extern "C" {
#endif

#define GSRVT_ABI_VERSION   1
#define GSRVT_FILE_VERSION  1
#define GSRVT_MAX_RANK      8
#define GSRVT_MAX_STAGES    4
#define GSRVT_MAX_DICT_R    3
#define GSRVT_MAGIC         "GSRVT001"
#define GSRVT_SP_MAGIC      "GSP00001"

/* Error codes */
typedef enum {
    GSRVT_OK              =  0,
    GSRVT_ERR_ARG         = -1,
    GSRVT_ERR_IO          = -2,
    GSRVT_ERR_MEM         = -3,
    GSRVT_ERR_FORMAT      = -4,
    GSRVT_ERR_CORRUPT     = -5,
    GSRVT_ERR_ZSTD        = -6,
    GSRVT_ERR_BOUNDS      = -7,
    GSRVT_ERR_OVERFLOW    = -8,
    GSRVT_ERR_UNSUPPORTED = -9
} GSRVTError;

/* Element data types */
typedef enum {
    GSRVT_DTYPE_F16  = 0,
    GSRVT_DTYPE_BF16 = 1,
    GSRVT_DTYPE_F32  = 2,
    GSRVT_DTYPE_F64  = 3,
    GSRVT_DTYPE_I8   = 4,
    GSRVT_DTYPE_I16  = 5,
    GSRVT_DTYPE_I32  = 6,
    GSRVT_DTYPE_I64  = 7,
    GSRVT_DTYPE_U8   = 8,
    GSRVT_DTYPE_U16  = 9,
    GSRVT_DTYPE_U32  = 10,
    GSRVT_DTYPE_U64  = 11
} GSRVTDType;

/* Atomic codebook storage format */
typedef enum {
    GSRVT_ATOM_TERNARY_MASK = 0,
    GSRVT_ATOM_INT8         = 1,
    GSRVT_ATOM_FP16         = 2
} GSRVTAtomFmt;

/* Padding mode for partial boundary tiles */
typedef enum {
    GSRVT_PAD_ZERO      = 0,
    GSRVT_PAD_TILE_MEAN = 1
} GSRVTPadMode;

/* Super-block encoding modes */
typedef enum {
    GSRVT_MODE_AUTO        = 0,
    GSRVT_MODE_RAW_SHUFFLE = 1,
    GSRVT_MODE_GROUP_QUANT = 2,
    GSRVT_MODE_PALETTE     = 3,
    GSRVT_MODE_SPARSE      = 4,
    GSRVT_MODE_HIER_DICT   = 5,
    GSRVT_MODE_DIRECT_LL   = 6,
    GSRVT_MODE_SEQ_SKIP    = 7
} GSRVTMode;

/* Ordered sequence coding modes */
typedef enum {
    GSRVT_SEQ_NONE     = 0,
    GSRVT_SEQ_DPCM_K1  = 1,
    GSRVT_SEQ_HAAR_GOP = 2
} GSRVTSeqMode;

/* Header flag bits */
#define GSRVT_FLAG_HAS_ZDICT       (1u << 0)
#define GSRVT_FLAG_U32_OFFSETS     (1u << 1)
#define GSRVT_FLAG_HAS_MODELS      (1u << 2)
#define GSRVT_FLAG_HAS_EXC_ANY     (1u << 3)
#define GSRVT_FLAG_LOSSLESS        (1u << 4)
#define GSRVT_FLAG_SIGN_CANON      (1u << 5)
#define GSRVT_FLAG_DC_REMOVAL      (1u << 6)
#define GSRVT_FLAG_SPATIAL_GRID    (1u << 7)
#define GSRVT_FLAG_HAS_STATS_TAIL  (1u << 8)
#define GSRVT_FLAG_HAS_KEYFRAMES   (1u << 9)
#define GSRVT_FLAG_SEQ_SHIFT       10
#define GSRVT_FLAG_SEQ_MASK        (3u << GSRVT_FLAG_SEQ_SHIFT)

/* Disjoint canonical value-indexed sparse tag space (0..255) */
typedef enum {
    GSRVT_SP_ZERO     = 0,   /* implicit +0.0 / 0 (omitted) */
    GSRVT_SP_POS1     = 1,   /* +1.0 / +1 */
    GSRVT_SP_NEG1     = 2,   /* -1.0 / -1 */
    GSRVT_SP_POS_INF  = 3,   /* +Inf */
    GSRVT_SP_NEG_INF  = 4,   /* -Inf */
    GSRVT_SP_NAN      = 5,   /* canonical quiet NaN */
    /* 6..245: inline signed integers: +2..+121 (even: 6+2*(k-2)), -2..-121 (odd: 7+2*(|k|-2)) */
    GSRVT_SP_NEG0     = 246, /* -0.0 (lossless float mode) */
    GSRVT_SP_EXT_I8   = 247, /* + 1B int8 */
    GSRVT_SP_EXT_I32  = 248, /* + 4B LE int32 */
    GSRVT_SP_EXT_I64  = 249, /* + 8B LE int64 */
    GSRVT_SP_EXT_F32  = 250, /* + 4B LE finite float32 */
    GSRVT_SP_EXT_F64  = 251, /* + 8B LE finite float64 */
    GSRVT_SP_RAW_F32  = 252, /* + 4B LE exact IEEE-754 bits (non-canonical NaN payload) */
    GSRVT_SP_RAW_F64  = 253, /* + 8B LE exact IEEE-754 bits (non-canonical NaN payload) */
    GSRVT_SP_RAW_U16  = 254, /* + 2B LE exact 16-bit raw pattern (f16/bf16/u16) */
    GSRVT_SP_RESERVED = 255
} GSRVTSparseTag;

/* Fixed 128-byte archive header (explicitly serialized Little-Endian on disk) */
typedef struct {
    char     magic[8];          /* "GSRVT001" */
    uint16_t version;           /* GSRVT_FILE_VERSION */
    uint8_t  dtype;             /* GSRVTDType */
    uint8_t  rank;              /* 1..GSRVT_MAX_RANK */
    uint32_t flags;             /* GSRVT_FLAG_* */
    uint32_t num_super_blocks;  /* total super-blocks across tensor or sequence */
    uint32_t super_block_tiles; /* max tiles per super-block */
    uint32_t tile_elems;        /* P = prod(tile[0..rank-1]) */
    uint32_t num_keyframes;     /* >0 for sequence modes */
    uint32_t header_crc32c;     /* CRC32C of header bytes with this field zeroed */
    uint8_t  atom_fmt;          /* GSRVTAtomFmt */
    uint8_t  pad_mode;          /* GSRVTPadMode */
    uint16_t reserved_u16;
    uint64_t index_off;         /* shape/tile metadata + (N+1) offset table + keyframes */
    uint64_t models_off;        /* shared Zstd-compressed models (0 if none) */
    uint64_t zdict_off;         /* optional Zstd dict (0 if none) */
    uint64_t data_off;          /* super-block payloads */
    uint64_t stats_off;         /* optional Zstd-compressed stats tail at EOF */
    uint64_t file_size;         /* total archive file size */
    uint32_t models_len;
    uint32_t zdict_len;
    uint32_t stats_len;
    uint32_t seq_len;           /* number of sequence steps (1 for static tensor) */
    uint8_t  reserved[24];
} GSRVTHeader;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(GSRVTHeader) == 128, "GSRVTHeader must be exactly 128 bytes");
#endif

/* Writer configuration */
typedef struct {
    uint32_t tile[GSRVT_MAX_RANK];      /* tile dims aligned to fetch axis */
    uint32_t super_block_tiles;         /* tiles per super-block (default 256) */
    uint8_t  pad_mode;                  /* GSRVTPadMode */
    uint8_t  is_spatial_grid;           /* 1 enables DCT-II / causal predictors */
    uint8_t  atom_fmt;                  /* GSRVTAtomFmt */
    uint8_t  use_dc_removal;            /* 0 or 1 */
    uint32_t d_atom;                    /* atomic vector length dividing P (0=auto) */
    uint32_t k0;                        /* atomic codebook cap (e.g. 64..256) */
    uint32_t m_motif;                   /* exact unscaled motif cap (0..63) */
    uint32_t min_motif_freq;            /* min sample frequency for H_motif */
    uint32_t k_inter_max;               /* max depth-2 intermediate blocks */
    uint32_t m_hot;                     /* top M_hot materialized in flat L2/L3 slab */
    uint32_t s_int_max;                 /* max OMP atomic terms per intermediate (1..4) */
    uint8_t  sign_canon;                /* 1: flip atoms/inters so leading nonzero > 0 */
    uint8_t  t_star;                    /* max residual GS-RVQ stages (1..4) */
    uint8_t  q_mu_bits;                 /* bits for tile mean quantization (4..8) */
    uint8_t  q_w_bits;                  /* bits for log-RMS gain quantization (4..8) */
    uint32_t k_stage[GSRVT_MAX_STAGES]; /* direct centroid caps per stage */
    float    tau_sim[GSRVT_MAX_STAGES]; /* cosine sim threshold for leader seeding */
    float    tau_stop;                  /* RMSE stop floor (lossy) */
    float    outlier_sigma;             /* finite spike peel threshold (0=off) */

    /* Post-T* DCT-II spectrum tail (spatial grids only) */
    uint8_t  use_exact_spec;            /* 1: try canonical unfiltered S_exact */
    uint8_t  use_final_spec;            /* 1: filter-before-dedup S_sub + inline */
    uint8_t  f_cut;                     /* zigzag high-freq cutoff (0=all) */
    uint8_t  use_sparse_final;          /* 0=dense, 1=auto, 2=force (.gsrvqsp-T) */
    float    q_spec;                    /* dead-zone quant step for DCT coeffs */
    float    sparse_zero_tol;           /* |v| <= tol snaps to 0 (0 in lossless) */

    /* Cost-gated r-level shared-table cascade */
    uint8_t  dict_r_max;                /* 0..3 */
    uint8_t  dict_res_deadzone;         /* 0 = lossless cascade */
    uint8_t  lossless_mode;             /* 0 = lossy, 1 = bit-exact */
    uint8_t  use_mmap;                  /* 1 = mmap on read, 0 = fread */
    float    eps_dict_db;               /* max table distortion drop (dB) */
    uint32_t dict_min_savings;          /* min Zstd bytes saved to accept level r */

    /* Ordered sequence options */
    uint8_t  seq_mode;                  /* GSRVTSeqMode */
    uint8_t  force_mode;                /* GSRVT_MODE_AUTO or force specific mode */
    uint8_t  zstd_level;                /* 1..19 (default 3) */
    uint8_t  write_stats_tail;          /* 1 = append Zstd stats tail at EOF */
    uint32_t gop_len;                   /* steps between forced keyframes */
    float    cut_sad_thresh;            /* mean abs diff triggering early keyframe */
    float    tau_skip;                  /* step-diff RMSE floor for 0-B SEQ_SKIP */
    uint32_t zstd_dict_cap;             /* max Zstd dict bytes (0=off, auto-gated) */
    uint32_t max_train_tiles;           /* cap on sample tiles for Phase 1 */
} GSRVTConfig;

/* Byte-conservation ledger and diagnostic counters */
typedef struct {
    uint64_t raw_bytes;
    uint64_t total_valid_elems;
    uint64_t file_bytes;
    uint64_t header_bytes;
    uint64_t index_bytes;
    uint64_t models_bytes;
    uint64_t zdict_bytes;
    uint64_t frames_bytes;
    uint64_t stats_tail_bytes;
    uint32_t num_super_blocks;
    uint32_t num_keyframes;
    uint32_t mode_counts[8];
    uint32_t atomic_k;
    uint32_t motif_k;
    uint32_t inter_k;
    uint32_t hot_k;
    uint32_t cold_k;
    uint32_t spec_exact_k;
    uint32_t spec_sub_k;
    uint32_t dict_accepted_levels;
    uint32_t zdict_enabled;
    uint32_t sparse_blocks;
    uint64_t motif_hits;
    uint64_t hot_hits;
    uint64_t cold_hits;
    uint64_t direct_stage_hits;
    uint64_t exc_count;
    uint64_t seq_skip_frames;
    double   encode_ms;
    double   mse;
    double   max_abs_err;
    uint64_t mismatched_elems;
} GSRVTStats;

/* Archive metadata returned by reader */
typedef struct {
    uint8_t  dtype;
    uint8_t  rank;
    uint8_t  lossless_mode;
    uint8_t  seq_mode;
    uint8_t  atom_fmt;
    uint8_t  pad_mode;
    uint8_t  is_spatial_grid;
    uint8_t  reserved;
    uint32_t num_super_blocks;
    uint32_t super_block_tiles;
    uint32_t tile_elems;
    uint32_t seq_len;
    uint32_t num_keyframes;
    uint32_t zdict_len;
    uint64_t file_size;
    uint64_t total_valid_elems;
    uint64_t shape[GSRVT_MAX_RANK];
    uint32_t tile[GSRVT_MAX_RANK];
    uint32_t atomic_k;
    uint32_t motif_k;
    uint32_t inter_k;
    uint32_t hot_k;
    uint32_t cold_k;
} GSRVTInfo;

/* Sparse inverted value bucket */
typedef struct {
    uint8_t  tag;
    uint8_t  reserved[7];
    uint64_t ext_bits;   /* exact LE bits for EXT/RAW tags */
    double   value_f64;  /* decoded numeric value (may be +-Inf, NaN, -0.0) */
    uint64_t count;      /* number of indices in this bucket */
    uint64_t *indices;   /* strictly increasing flat element indices */
} GSRVTSparseBucket;

/* Decoded canonical value-indexed sparse container */
typedef struct {
    uint64_t num_elems;
    uint64_t nnz;
    uint64_t num_buckets;
    uint64_t tag_hist[256];
    GSRVTSparseBucket *buckets;
} GSRVTSparseIndex;

/* RDC tuner result */
typedef struct {
    GSRVTConfig best_cfg;
    GSRVTStats  best_stats;
    double      best_score;
    double      best_rmse;
    double      best_bpe;       /* bytes per valid element */
    uint32_t    candidates_tried;
} GSRVTRDCResult;

/* Opaque reader handle */
typedef struct GSRVTReader GSRVTReader;

/* vcol: archives live in memory, there is no file access. *out_buf is malloc'd (release with gsrvt_free_buf);
   gsrvt_open_memory borrows buf, which must stay unchanged until gsrvt_close. seq_len 1 = a single tensor. */
int gsrvt_write_memory(const void *data, size_t data_nbytes, uint32_t seq_len, uint8_t dtype, uint8_t rank,
                       const uint64_t *frame_shape, const GSRVTConfig *cfg, GSRVTStats *out_stats,
                       uint8_t **out_buf, size_t *out_len);
int gsrvt_open_memory(const uint8_t *buf, size_t len, GSRVTReader **out_reader);

/* vcol: one codebook for many blocks. An archive written with seq_len = number of blocks and seq_mode NONE is taken apart into a head (geometry + models +
   dictionary, itself a valid archive without payload) and one payload per step. A reader opened on the head decodes the payloads one by one.
   Both outputs are malloc'd (gsrvt_free_buf). */
int gsrvt_split_head(const uint8_t *archive, size_t len, uint8_t **out, size_t *out_len);
int gsrvt_split_step(const uint8_t *archive, size_t len, uint32_t step, uint8_t **out, size_t *out_len);
int gsrvt_read_payload(GSRVTReader *head, const uint8_t *payload, size_t len, void *out_buf, size_t out_nbytes);

/* General utilities */
int         gsrvt_abi_version(void);
uint32_t    gsrvt_zstd_version(void);
const char *gsrvt_error_string(int code);
size_t      gsrvt_dtype_size(uint8_t dtype);
void        gsrvt_default_config(GSRVTConfig *cfg, uint8_t dtype,
                                 uint8_t rank, const uint64_t *shape);

/* Static tensor writer */

/* Ordered sequence writer (frames contiguous: seq_len * frame_bytes) */

/* Reader & Parser */
void gsrvt_close(GSRVTReader *reader);
int  gsrvt_get_info(const GSRVTReader *reader, GSRVTInfo *out_info);
int  gsrvt_get_stats(GSRVTReader *reader, GSRVTStats *out_stats);

/* Read full tensor (or step 0 for sequence) into caller buffer */
int gsrvt_read_all(GSRVTReader *reader, void *out_buf, size_t out_nbytes);

/* Read arbitrary N-D sub-tensor box [start[d], start[d]+count[d]) */
int gsrvt_read_slice(GSRVTReader *reader,
                     const uint64_t *start,
                     const uint64_t *count,
                     void *out_buf,
                     size_t out_nbytes);

/* Read specific step (0..seq_len-1) from sequence archive (uses GOP keyframe seek) */
int gsrvt_read_step(GSRVTReader *reader, uint32_t step,
                    void *out_buf, size_t out_nbytes);

/* Zero-materialization MatVec y = W * x for 2D rank-2 archive W[M, N] */
int gsrvt_matvec_f32(GSRVTReader *reader,
                     const float *x, size_t x_len,
                     float *y, size_t y_len);

/* Deep archive integrity validator (header CRC32C, offsets, super-blocks, sparse checks) */

/* Standalone .gsrvqsp-T canonical value-indexed sparse API */
int  gsrvt_sparse_encode_f32(const float *arr, uint64_t n, float zero_tol,
                             int preserve_exact_bits,
                             uint8_t **out_bytes, size_t *out_len);
int  gsrvt_sparse_encode_f64(const double *arr, uint64_t n, double zero_tol,
                             int preserve_exact_bits,
                             uint8_t **out_bytes, size_t *out_len);
int  gsrvt_sparse_encode_i8(const int8_t *arr, uint64_t n,
                            uint8_t **out_bytes, size_t *out_len);
int  gsrvt_sparse_decode_to_index(const uint8_t *buf, size_t len,
                                  uint64_t expected_n, GSRVTSparseIndex *out_idx);
int  gsrvt_sparse_decode_f32(const uint8_t *buf, size_t len,
                             float *out_arr, uint64_t n);
int  gsrvt_sparse_decode_f64(const uint8_t *buf, size_t len,
                             double *out_arr, uint64_t n);
int  gsrvt_sparse_decode_i8(const uint8_t *buf, size_t len,
                            int8_t *out_arr, uint64_t n);
void gsrvt_sparse_free_index(GSRVTSparseIndex *idx);
void gsrvt_free_buf(void *ptr);

/* Offline Phase 4 RDC tuner */

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* patch store "VPS2": the rows of one array column cut into patches that are shared column wide, hierarchically.
 *   - a patch equal to a stored one is only its index; an all zero patch or delta is index 0 and stores nothing
 *   - a patch that resembles a stored one is that base plus a delta, and the delta is searched for the same way again (up to 8 deep)
 *   - the values of all stored patches share one table of distinct values when that is smaller
 *   - stored patches are compressed in partitions and row indices in chunks, so a read unpacks only what it needs
 * With max_rmse > 0 a patch close enough to a stored one is only its index, and other integer patches and deltas are quantized;
 * every patch, and so the column, stays within max_rmse. */

/* one row seen as `a` planes of h x w cells of b elements; the two middle axes are tiled. h = w = 0 for an empty row. */
typedef struct { const uint8_t *p; uint64_t a, h, w, b; } VpsRow;

/* similarity: patches whose values differ by at most this much on average are similar; 0 chooses it on a sample, < 0 shares only equal patches.
 * elem: element code (0x4_ signed, 0x5_ unsigned, others compared as bytes), es bytes each. 0 on success; *out is malloc'ed. */
int vps_encode(const VpsRow *rows, uint64_t nrows, uint32_t elem, uint32_t es, double max_rmse, double similarity, int level, uint8_t **out, size_t *out_len);

typedef struct Vps Vps;
/* NULL if the store is damaged or its distinct patches would need more than max_bytes */
/* buf must stay valid until vps_close */
Vps *vps_open(const uint8_t *buf, size_t len, uint32_t elem, uint32_t es, uint64_t max_bytes);
void vps_close(Vps *s);
uint64_t vps_nrefs(const Vps *s);
/* number of indices a row of this shape uses */
uint64_t vps_row_refs(const Vps *s, uint64_t a, uint64_t h, uint64_t w);
/* assembles one row from the indices starting at `ref` into out (a * h * w * b * es bytes); 0 on success */
int vps_read(Vps *s, uint64_t ref, uint64_t a, uint64_t h, uint64_t w, uint64_t b, uint8_t *out);

/* Documents for the version 5 writer: JSON (and YAML, w5yaml.c) text -> one flat array of nodes, and back to JSON text.
 * Nodes are in document order; an array or object node is followed by its children and knows where its subtree ends.
 * Numbers and strings come out as Python's json module writes them, so that files do not depend on the program that made them. */

enum { WJ_NULL, WJ_FALSE, WJ_TRUE, WJ_INT, WJ_BIG, WJ_FLOAT, WJ_STR, WJ_ARR, WJ_OBJ };
/* INT: i (int64). BIG: an integer outside int64, its digits in text at a, b bytes. FLOAT: f. STR: text at a, b bytes (UTF-8; a lone surrogate as ED A0..BF xx).
 * ARR, OBJ: n children (an object: key, value, key, value ...; keys are STR), end = index after the subtree. */
typedef struct { uint8_t t; uint32_t n; uint64_t end; union { int64_t i; double f; struct { uint64_t a, b; } s; } v; } WJNode;
typedef struct {
    WJNode *node; uint64_t nnode, cap;
    uint8_t *text; uint64_t ntext, tcap;
    char err[160];
    int loose;                                                        /* 1: NaN, Infinity and -Infinity are numbers, as Python writes them */
    int deep;                                                         /* how deep lists and objects may stand in each other; 0: 1000 */
} WJDoc;

void wj_init(WJDoc *d);
void wj_free(WJDoc *d);
void wj_clear(WJDoc *d);                                           /* keeps the memory */
/* one JSON value from p (surrounding white space allowed) -> index of its node, or -1 with d->err. Strict JSON: no NaN or Infinity */
int64_t wj_parse(WJDoc *d, const uint8_t *p, uint64_t n);
/* several JSON values, one per line (JSON lines) are parsed by the caller with wj_parse on each line */

/* the members of an object as Python's dict has them: a repeated key keeps its first place and its last value -> count; keys[k], vals[k] node indices */
uint32_t wj_items(const WJDoc *d, uint64_t obj, uint64_t **keys, uint64_t **vals);
uint64_t wj_next(const WJDoc *d, uint64_t i);                      /* the node after the subtree of i */

typedef struct { uint8_t *p; uint64_t n, cap; } WJBuf;
void wjb_put(WJBuf *b, const void *p, uint64_t n);
void wj_int(int64_t v, WJBuf *o);                                   /* its digits, fast */
void wj_uint(uint64_t v, WJBuf *o);
/* json.dumps(value, separators=(",", ":"), ensure_ascii=ascii). -1: a lone surrogate where text must be UTF-8 (ascii = 0) */
int wj_dump(const WJDoc *d, uint64_t i, int ascii, WJBuf *out);
int wj_quote(const uint8_t *s, uint64_t n, int ascii, WJBuf *out);   /* a string as json.dumps writes it */
void wj_float(double x, WJBuf *out);                                /* repr(float) */
int wj_lone(const uint8_t *s, uint64_t n);                          /* holds a lone surrogate */
int wj_utf8(const uint8_t *s, uint64_t n);                          /* is valid UTF-8 (no surrogates) */

/* YAML (w5yaml.c): one document -> its node, or -1 with d->err */
int64_t wy_parse(WJDoc *d, const uint8_t *p, uint64_t n);

/* The version 5 writer, inside the library: stored columns -> a file (SPEC.md section 19, 19.8).
 * w5plan.c   programs under construction (Asm), plans, the steps that turn an array into simpler arrays, the search for the cheapest plan
 * w5enc.c    the encoder: models, vocabularies, chunks, partitions, codecs with loss, level tables, blocks
 * w5rel.c    related columns (one number per combination, formulas)
 * w5file.c   the file: header, metadata, partitions, models, master table, footer
 * Not safe to share one W5Enc between two writes; one write uses many threads inside. */

#define W5_NONE 0xFFFFFFFFu

typedef struct { uint8_t *p; uint64_t n, cap; } W5Buf;

/* ---- arrays: n numbers of w bytes, kind 'i' (signed), 'u' (unsigned) or 'f' (float); own: memory to free with the array, or NULL */
typedef struct { uint8_t *p; uint64_t n; uint8_t w; char k; uint8_t *own; } W5A;
W5A w5a(const void *p, uint64_t n, int w, char k);                 /* a view */
W5A w5a_new(uint64_t n, int w, char k);                             /* zeroed, owned */
W5A w5a_copy(W5A x);
void w5a_free(W5A *x);
static inline uint64_t w5a_bytes(W5A x) { return x.n * x.w; }
W5A w5a_cast(W5A x, int w, char k);                                 /* numpy astype for whole numbers (wraps); owned */
int64_t w5a_i(W5A x, uint64_t k);                                   /* value k as a signed number (u8 values above 2^63 wrap) */
uint64_t w5a_u(W5A x, uint64_t k);                                  /* the bits of value k */
double w5a_f(W5A x, uint64_t k);                                    /* value k as a double (floats exactly, numbers converted) */
void w5a_set(W5A x, uint64_t k, uint64_t bits);

/* ---- step names and plans. A plan is a step name with one plan per array the step gives; plans are made once per write (equal plans are one pointer). */
enum { P_LEAF, P_PACK, P_RAW, P_MODEL, P_RANGE, P_TOKENS, P_LONG, P_PLANES, P_BASE, P_STEP, P_DELTA, P_ZIGZAG, P_RUNS, P_SPARSE, P_OUTLIERS, P_BITS, P_SCALE,
       P_FRAMES, P_MOTION, P_PREDICT, P_GREEN, P_FILTER, P_FIRST, P_RADIX };
typedef struct { uint8_t id, in; uint16_t pad; int32_t a[3]; } W5Name;          /* in: for green, the step inside (always predict), with its numbers in a */
typedef struct W5Plan { W5Name name; uint32_t nsub; const struct W5Plan *sub[8]; uint64_t hash; struct W5Plan *next; } W5Plan;
#define W5_PLAN_SLOTS 4096
typedef struct { W5Plan *slot[W5_PLAN_SLOTS]; pthread_mutex_t lock; } W5PlanTab;
void w5_plans_init(W5PlanTab *t);
void w5_plans_free(W5PlanTab *t);

/* ---- models: a table that a program names by number (SPEC 19.6) */
enum { W5M_VALUES = 1, W5M_ZDICT = 3, W5M_MARKOV = 4, W5M_TENSOR = 7, W5M_ATOMS = 8, W5M_WAVE = 9, W5M_WORDS = 10, W5M_SIZES = 11 };
typedef struct W5Model { uint32_t kind; int32_t no; uint8_t *raw; uint64_t len; void *words; pthread_mutex_t lock; uint8_t *z19; int64_t z19len; int level; } W5Model;      /* z19: at the highest level, or at this one */
W5Model *w5_model_new(uint32_t kind, const uint8_t *raw, uint64_t len, int32_t no);
void w5_model_free(W5Model *m);

/* ---- one stored column */
typedef struct W5Col {
    uint8_t *name; uint32_t name_len;
    uint32_t dtype, parent, space, elem;
    uint8_t role, order, quality, stages;
    double target;
    uint64_t nulls, rows;
    uint32_t shape[8], nshape;                  /* the shape of one value, as the file says it */
    uint8_t *tail; uint32_t tail_len;
    W5A data; int has_data;                     /* all rows, flat */
    uint32_t dims[8], ndims;                    /* shape of one row of data (data.shape[1:]) */
    int32_t beside;                             /* a column whose rows are read together with this one, or -1 */
    W5Model *model; const W5Plan *recipe; int channels;
    uint8_t form;                               /* what kind of text it is: VCOL_T_URL, _EMAIL, _PHONE, or 0 */
    uint8_t plain;                              /* no step, no coder and no other column works on it (W5In.plain) */
} W5Col;
typedef struct { uint32_t parent; uint64_t rows; uint32_t ends; } W5Space;

/* ---- options (vcol.v5.write) */
typedef struct {
    int level, optimize, exact, words, cut, threads, lw, depth;   /* optimize: 0, 1 size */
    double ns_byte;               /* what a byte in the file may cost: 2000 or more when size is optimized */
    double read_ns;               /* what fetching a byte takes at the asked read speed */
    uint64_t chunk_bytes, sample;
    double deadline;              /* CLOCK_MONOTONIC seconds, 0: none. After it the search takes leaf coders only and lossy codecs are not tried */
    int safe;                     /* the safe class (SPEC-SAFE.md): every value as it is, one array per column, nothing searched */
    int no_runs;                  /* equal stretches inside trees, graphs and state machines are not looked for */
    int hashes;                   /* the record vcol.hashes: SHA-256 of every group of chunks: the leaves of the partitions' digests */
    int qat;                      /* chunks go to the accelerator */
    int lepton;                   /* JPEG files are packed */
} W5Opt;
int w5_late(const W5Opt *o);
void w5_options(W5Opt *o, int level, double read_speed, int optimize /* 0, 1 size, 2 best */, uint64_t chunk_bytes, int threads, int vocabulary /* -1: with optimize */);

extern const double W5_NS[256];

/* ---- a program under construction with its streams */
typedef struct { uint8_t c; uint32_t o, a, b, g; } W5Ins;
typedef struct { uint8_t *p; uint64_t n; int own; } W5Stream;
typedef struct W5Asm {
    W5Ins *ins; uint32_t nins, capins;
    W5Stream *st; uint32_t nst, capst;
    uint32_t regs, out, stages;
    double ns, share;
    const W5Opt *opt;
    uint32_t *groups; uint32_t ngroups; int has_groups;
} W5Asm;
W5Asm *w5asm_new(const W5Opt *o, double share);
void w5asm_free(W5Asm *s);
uint32_t w5op(W5Asm *s, int code, uint32_t a, uint32_t b, uint32_t arg, double size);
uint32_t w5load(W5Asm *s, const uint8_t *p, uint64_t n);           /* copies */
uint32_t w5load_own(W5Asm *s, uint8_t *p, uint64_t n);             /* takes p */
void w5emit(W5Asm *s, uint32_t reg, uint32_t col);
double w5cost(const W5Asm *s);
uint64_t w5bytes(const W5Asm *s);                                  /* bytes of all streams */
uint32_t w5leaf(W5Asm *s, W5A x, int full, int step, int at);
uint32_t w5beside(W5Asm *s, const uint32_t *regs, uint32_t n);
void w5tidy(W5Asm *s);
int w5fits(const W5Asm *s);

/* ---- what the steps may know */
struct W5Enc;
typedef struct { const W5Opt *opt; W5PlanTab *plans; W5Col *col; int deep, full; } W5Env;
int w5_digits(uint64_t n, int most);                               /* the smallest of 1, 2, 4 (, 8 when most is 8) bytes that holds n */

/* Ways of the writer that a build can leave out: -DW5_WITHOUT=(sum of these). A reader knows them all */
#ifndef W5_WITHOUT
#define W5_WITHOUT 0
#endif
enum { W5_NO_RUNS = 1, W5_NO_SPARSE = 2, W5_NO_PLANES = 4, W5_NO_JOINT = 8, W5_NO_DIFFERENCE = 16 };

/* a step on x: arrays it gives, and how to write it. list[k]: array k only says how the step is undone (places, lengths, weights). It is stored as it is: no step and no coder works on it */
typedef struct {
    int nsub; W5A sub[8]; int full[8]; uint8_t list[8]; double ns;
    W5Name name; int64_t v[6];                                     /* numbers that the emit needs; v[4]: bytes of x */
    W5A keep;                                                      /* an array the emit needs that is not one of the plan's */
    uint8_t *own[2];                                               /* bytes the emit needs */
} W5Step;
int w5_step(W5Env *e, W5Name name, W5A x, int full, W5Step *out);  /* 1: done, 0: does not fit */
void w5_step_free(W5Step *s);
uint32_t w5_step_emit(W5Asm *s, const W5Step *st, const uint32_t *r);
int w5_choices(W5Env *e, W5A x, int top, W5Name *out);             /* -> number of names */
/* adds the program of a plan for x -> register; -1: the plan does not fit x */
int64_t w5_build(W5Asm *s, const W5Plan *plan, W5A x, W5Env *e, int full);

/* the four lists of a parse with copies of at least `least` bytes (literals u8, then u32 literal runs, lengths, distance codes). 0: none */
int w5_lz(const uint8_t *b, uint64_t n, uint32_t least, W5A out[4]);
W5Asm *w5_attempt(struct W5Enc *e, const W5Plan *plan, W5A x, W5Col *c, double share, const W5Opt *opt);

/* ---- plans */
const W5Plan *w5_plan(W5PlanTab *t, W5Name name, uint32_t nsub, const W5Plan *const *sub);
const W5Plan *w5_plan0(W5PlanTab *t, int id);                 /* ("leaf",), ("pack",), ("model",) ... */
W5Name w5_name(int id, int a0, int a1, int a2);

/* ---- the search */
typedef struct { double cost; const W5Plan *plan; } W5Way;
typedef struct W5Search W5Search;
W5Search *w5_search(W5PlanTab *plans, const W5Opt *o, W5Col *col, double share, int exact);
void w5_search_free(W5Search *s);
int w5_all(W5Search *s, W5A x, int depth, int full, int top, W5Way *out, int cap);       /* -> ways, cheapest first */

/* ---- related columns: one program gives several columns (v5rel). A reference: leaf k is k, op k is W5_OP | k */
#define W5_OP 0x40000000
typedef struct { uint8_t code; int32_t a, b; uint32_t arg; W5Model *m; double size; } W5FamOp;
typedef struct {
    W5A *leaves; uint32_t nleaves;
    int full;
    W5FamOp *ops; uint32_t nops;
    struct { int32_t reg; uint32_t col; } *gives; uint32_t ngives;
} W5Fam;
W5Asm *w5_fam_program(const W5Fam *f, W5Asm **parts, uint32_t nparts, const W5Opt *o, double share, uint64_t rows);
W5Asm *w5_fam_plain(const W5Fam *f, uint64_t a, uint64_t b, const W5Opt *o, double share);
void w5_fam_free(W5Fam *f);

/* ---- the encoder */
typedef struct { uint64_t a, b; } W5Cut;
typedef struct { int32_t *ids; uint32_t nids; W5Fam *fam; } W5Set;
typedef struct { int32_t *ids; uint32_t nids; uint64_t first, rows; int a, g; W5Cut *cuts; uint64_t ncuts; W5Asm ***chunks; uint32_t *nchunk; } W5Work;
typedef struct {
    uint32_t *cols, ncols; uint64_t first, rows; int chunk, grain, levels; uint64_t n; int ow, su, flags;
    uint8_t **progs; uint16_t *proglen; uint32_t nprogs;
    uint64_t rowmap, table, blobs;
    W5Buf body; uint8_t hash[32]; int group;                                   /* a leaf of its digest is 2^group chunks */
} W5Part;
typedef struct W5Enc {
    W5Col *cols; uint32_t ncols; W5Space *spaces; uint32_t nspaces;
    W5Opt opt, fast, simple; int fast_is_opt;
    int levels; uint64_t partition_rows;
    W5Model **models; uint32_t nmodels, capmodels; pthread_mutex_t mlock;
    W5Part *parts; uint32_t nparts;
    uint8_t *sure;
    uint8_t **known; uint64_t *known_len; uint32_t nknown;     /* vocabularies a changed file had */
    W5Col **other;                                             /* other[i]: column i without its vocabulary, or NULL */
    W5PlanTab plans;
    struct EncSame *same; int lead;                            /* blobs of a cluster (table/parts.c): the first one searches (lead), the others do what it found */
    char err[256];
} W5Enc;
W5Enc *w5_enc_new(W5Col *cols, uint32_t ncols, W5Space *spaces, uint32_t nspaces, const W5Opt *o, int levels, uint64_t partition_rows);
int w5_enc_run(W5Enc *e);                                   /* 0, or -1 with e->err */
void w5_enc_free(W5Enc *e);
W5Model *w5_model(W5Enc *e, uint32_t kind, const uint8_t *raw, uint64_t len);       /* the model with these bytes, made once */
uint64_t w5_small(W5Model *m);                              /* bytes of the model at zstd level 19 */
const uint8_t *w5_small_bytes(W5Model *m);
W5Col *w5_col(W5Enc *e, int32_t i);
W5Set *w5_related(W5Enc *e, uint32_t *nsets);              /* the columns of every partition (w5rel.c) */
W5Way w5_price_way(W5Enc *e, const W5Opt *o, W5A x, W5Col *c);
typedef struct { uint32_t id, space, ncols; uint64_t rows; const char *name; uint32_t name_len; int content; } W5TableOut;      /* an entry of the table list (SPEC 19.2.3) */
/* cluster: ncluster pairs of a column and the column with the old row numbers. tabs: the ntab tables of a table list, ids rising, and the id after all that were ever given; none: one table without a name */
int w5_assemble(W5Enc *e, uint64_t rows, int content, const W5TableOut *tabs, uint32_t ntab, uint32_t next_id, const uint32_t *cluster, uint32_t ncluster, const uint32_t *more_kind, const uint8_t *const *more, const uint64_t *more_len, uint32_t nmore,
                const char *path, char *err, size_t errlen);

/* ---- threads: f(i, ctx) for i < n, with up to `threads` at once */
void w5_map(int threads, uint64_t n, void (*f)(uint64_t, void *), void *ctx);

/* ---- hashes */
double w5_sum_of(const double *a, uint64_t n);                     /* what each addition rounds away is kept and added at the end */
void w5_hash128(const uint8_t *p, uint64_t n, uint64_t out[2]);
void w5_blake2b(uint8_t *out, size_t outlen, const uint8_t *key, size_t keylen, const uint8_t *in, size_t inlen);

/* ---- small helpers */
void w5buf_put(W5Buf *b, const void *p, uint64_t n);
void w5buf_u8(W5Buf *b, uint8_t v);
void w5buf_u16(W5Buf *b, uint16_t v);
void w5buf_u32(W5Buf *b, uint32_t v);
void w5buf_u64(W5Buf *b, uint64_t v);
void w5buf_pad(W5Buf *b, uint64_t a);
void w5buf_free(W5Buf *b);
void *w5_alloc(size_t n);                                           /* malloc that never returns NULL (aborts: the writer has no way back) */
void *w5_zalloc(size_t n);
void *w5_realloc(void *p, size_t n);

/* Metadata parts 5 (paths of documents, changes of the schema) and 6 (extension records) of a version 5 file (SPEC.md 19.2). */

enum { W5E_TYPE = 1, W5E_PATH_ADDED = 2, W5E_PATH_GONE = 3 };
typedef struct { uint32_t number; uint8_t kind; uint32_t was, now; uint64_t rows; const uint8_t *name; uint32_t name_len; uint32_t table; } W5Event;   /* name: column NUL path. table: 1 + the id of its table in a file with a table list, else 0 */
typedef struct { const uint8_t *name; uint32_t name_len; int32_t column; int critical, follows; const uint8_t *data; uint64_t len; uint32_t table; } W5Ext; /* column: -1 or a column number. table: 1 + the id of the table that a record without a column is for, only in a file with a table list */

#define W5_KEEP_EVENTS 4096
/* part 5: malloc'ed into *out, 0 when it would not help; -1 with err */
int w5_tree(const W5Col *cols, uint32_t ncols, const W5Event *ev, uint32_t nev, uint8_t **out, uint64_t *len, char *err, size_t errlen);
/* part 6 from the records, 0 when there are none; -1 with err */
int w5_records(const W5Ext *x, uint32_t n, uint8_t **out, uint64_t *len, char *err, size_t errlen);
/* a path in pieces: names (quoted when they are odd) and [] for the items of a list. -> number of pieces; at[k], len[k] (arrays of n + 1) */
uint32_t w5_steps(const uint8_t *p, uint32_t n, uint32_t *at, uint32_t *len);

/* The columns a user gives -> the stored columns and row spaces of a version 5 file (SPEC.md 19.3 to 19.5, 19.11).
 * The input refers to the caller's memory; nothing is copied until the stored columns are made. */

enum { W5I_NUMBERS, W5I_DATETIME, W5I_TEXT, W5I_CHAR, W5I_DECIMAL, W5I_LABELS, W5I_DOCS, W5I_TABLE, W5I_ARRAY, W5I_FILES, W5I_CLIPS, W5I_URL, W5I_EMAIL, W5I_PHONE, W5I_TREE, W5I_GRAPH, W5I_MACHINE, W5I_CODE,
       W5I_STRUCT, W5I_COMPLEX, W5I_FRACTION, W5I_BYTES, W5I_ENUM };
enum { W5R_VALUES, W5R_VALID, W5R_ENDS, W5R_UNITS, W5R_INDEX, W5R_UNIQUE, W5R_PATH, W5R_SKELETON, W5R_SHAPE, W5R_ORDER, W5R_KEYS, W5R_BASE, W5R_DELTA, W5R_STEP, W5R_FORMAT,
       W5R_LINK, W5R_REACH, W5R_KIND, W5R_SLOT, W5R_KEY, W5R_NODES, W5R_EDGES, W5R_SOURCE, W5R_TARGET, W5R_OUT, W5R_IN, W5R_BACK, W5R_DIRECTED, W5R_MEMBERS, W5R_NODE, W5R_SIDE, W5R_DEPTH, W5R_PARTS, W5R_REF, W5R_RUNS = 37,      /* from LINK on: trees and graphs */
       W5R_EVENTS = 47, W5R_FUNCTIONS, W5R_VARIABLES, W5R_IS, W5R_ENTER, W5R_STAY, W5R_EXIT, W5R_RULE, W5R_EVENT, W5R_VALUE, W5R_AFTER, W5R_GUARD, W5R_ACTION, W5R_PRIORITY, W5R_INTERNAL,
       W5R_ABOUT, W5R_FOR,                      /* state machines */
       W5R_METHODS, W5R_WORDS, W5R_CATCHES, W5R_NAMES, W5R_CONSTANTS, W5R_WORD, W5R_LINE, W5R_TO_WORDS, W5R_TO_CATCHES, W5R_TO_NAMES, W5R_TO_CONSTANTS, W5R_FROM, W5R_UNTIL, W5R_HANDLER, W5R_PILE, W5R_SOURCE_TEXT, W5R_INNER };      /* code */
#define W5T_TEXT 0x90
#define W5T_JSON 0xEA
#define W5T_YAML 0xEB
#define W5T_AV 0xE7
#define W5T_TABLE 0xEC
#define W5T_TREE 0xED
#define W5T_GRAPH 0xEE
#define W5T_MACHINE 0xEF
#define W5T_CODE 0xF0
#define W5T_STRUCT 0xF1
#define W5T_ENUM 0xF2
#define W5T_VCOL 0xF3                            /* whole Vcol files, one in each row (SPEC-NESTED): W5I_FILES with this code */
#define W5T_BYTE 0x80                            /* one byte, or n of them, per row */
#define W5T_BYTES 0x99                           /* any number of bytes */
/* two numbers, real and imaginary: 0xA1 .. 0xA3 floats, 0xA8 .. 0xAB with sign, 0xAC .. 0xAF without. A fraction of two numbers without sign: 0xB0 .. 0xB3 */
#define W5T_IS_COMPLEX(d) (((d) >= 0xA1 && (d) <= 0xA3) || ((d) >= 0xA8 && (d) <= 0xAF))
#define W5T_IS_FRACTION(d) ((d) >= 0xB0 && (d) <= 0xB3)
#define W5T_IS_STRUCT(d) ((d) == W5T_STRUCT || W5T_IS_COMPLEX(d) || W5T_IS_FRACTION(d))      /* made of columns of their own, one row each: fields; re, im; neg, num, den */
#define W5T_DECIMAL 0xC0004000u

typedef struct {
    int code;                                   /* 0xE1 image .. 0xE6 tensor */
    char ek; int ew;                            /* element: 'i' 'u' 'f', width */
    const void *data; uint32_t ndim;
    const uint32_t *shape, *shapes;             /* one shape for all rows, or one per row (NULL rows have any) */
    int lossy; double max_rmse;
    int has_similarity; double similarity;
} W5Arr;

typedef struct W5In {
    int kind;
    const uint8_t *name; uint32_t name_len;
    uint64_t rows; const uint8_t *valid;
    char nk; int nw; const void *values;        /* numbers: 'i' 'u' 'f' 'b' and width; datetime: int64 */
    int unit;                                   /* datetime: 0 .. 9 */
    const uint8_t *bytes; const uint64_t *ends; /* text, documents, tables, files */
    const uint32_t *codes;                      /* chars (code points), labels */
    int places;                                 /* decimals (values: int64) */
    const uint8_t *lbytes; const uint64_t *lends; uint32_t nlevels; int ordered;
    int yaml, mode;                             /* documents: mode 0 text, 1 shredded, 2 hashed */
    int lossless_yaml;                          /* 1: keep verbatim YAML comments/formatting in "vcol.rawyaml" */
    const uint8_t *key; uint32_t key_len;       /* hashed: the key column */
    const uint8_t *types; uint64_t types_len;   /* documents: typed paths; tables: column types (JSON) */
    W5Arr arr, audio;                           /* arrays, files (arr.code), clips (video, audio) */
    double fps, sample_rate; int has_fps, has_rate;
    const struct W5TreeIn *tree;                /* trees: utils/graphs/graph.h */
    const struct W5GraphIn *graph;              /* graphs, the same */
    const struct W5MachineIn *machine;          /* state machines: utils/statemachine/statemachine.h */
    const struct W5CodeIn *code;                /* code, which nothing runs: utils/graphs/code.h */
    /* structs, complex numbers and fractions: their parts, columns with the same rows. A struct: its fields, by their names. Complex: re and im, two columns of numbers of one type, or two
       vectors, matrices or tensors of one shape. Fraction: neg (bool), num and den (both u1, u2, u4 or u8); it is reduced when it is written. Under a null the parts may hold anything, but for trees, graphs, machines and code, which are null or empty there */
    const struct W5In *field; uint32_t nfield;
    const uint8_t *sname; uint32_t sname_len;          /* structs: the name of the type ("Point"), or nothing */
    /* bytes: nw = how many each row has (values: rows x nw of them), or nw 0: any number (bytes, ends) */
    /* enum: codes, and all names there may be in lbytes, lends, nlevels. A row cannot have a name that is not in the list, or one that was withdrawn (with old_names 1: it may, for rows that
       were there before) */
    const uint8_t *states; const int64_t *numbers;     /* per name: 1 = withdrawn (NULL: none is); its own number (NULL: they have none) */
    int old_names;
    int plain;                                         /* 1: a list that only says how something is undone (what changed, and where): it is stored as it is, as the lists of a step are (W5Step.list) */
    const uint8_t *text; const uint64_t *text_ends;    /* of trees, graphs, machines, code and those with parts, when they were read from a file: the values as JSON, to look at. The writer does not need them */
} W5In;

typedef struct W5B W5B;
/* the stored columns of a table. seed: NULL or 16 bytes for the key index (tests only: else random). -> NULL with err */
W5B *w5b_build(const W5In *in, uint32_t n, const W5Opt *o, const uint8_t *seed, int collection, char *err, size_t errlen);
W5Col *w5b_cols(W5B *b, uint32_t *n);
W5Space *w5b_spaces(W5B *b, uint32_t *n);
uint64_t w5b_rows(W5B *b);
int w5b_content(W5B *b);                        /* 0, or 1 .. 3 when the table holds documents */
void w5b_free(W5B *b);
/* the number of column i of the input in the stored columns */
uint32_t w5b_number(W5B *b, uint32_t i);
/* adds a column to the stored ones (the order of rows of a clustered table) -> its number */
uint32_t w5b_add_u8(W5B *b, const char *name, uint32_t name_len, uint32_t dtype, uint8_t role, W5A data);

/* sort order of the rows by one input column (stable; nulls last) -> malloc'ed row numbers, or NULL with err */
uint64_t *w5b_order(const W5In *c, char *err, size_t errlen);
/* the input with its rows in this order: the copies live in *keep (free with w5b_keep_free) */
typedef struct { void **p; uint32_t n, cap; } W5Keep;
int w5b_permute(const W5In *c, const uint64_t *order, W5In *out, W5Keep *keep, char *err, size_t errlen);
/* a copy that shares nothing with c */
int w5b_copy(const W5In *c, W5In *out, W5Keep *keep, char *err, size_t errlen);
void w5b_keep_free(W5Keep *k);

/* ---- one whole write (vcol.v5.write) */
typedef struct {
    int level;                    /* default 3; < 0: nothing is compressed */
    int optimize;                 /* 0, 1 size, 2 best */
    double read_speed;            /* MB/s, default 100 */
    uint64_t chunk_bytes;         /* 0 or at most 8 MiB */
    uint64_t partition_rows;      /* default 2^20 */
    int threads, vocabulary;      /* vocabulary: -1 with optimize, 0, 1 */
    int no_sharing;               /* equal stretches of values inside trees, graphs and state machines (SPEC 19.19). 0: stored once where the file gets smaller, 1: never, -1: wherever there are any */
    int filters;                  /* default 1 */
    const uint8_t *cluster_by; uint32_t cluster_len;
    const W5Ext *ext; uint32_t next;
    const W5Event *events; uint32_t nevents;
    int collection;
    const uint8_t *seed;          /* tests: 16 bytes for the key index */
    const uint64_t *order;        /* with cluster_by: the rows are sorted already, order[r] is the row number row r had before */
    double budget;                /* seconds, 0: none. Passes of more effort (optimize 0, 1, 2) while time is left; the smallest file is kept.
                                     A pass that runs out of time finishes with leaf coders. Files then depend on the speed of the machine */
    const char *const *hash_dir;  /* column names to build an optional "vcol.hashdir" extension record for (NULL = off) */
    uint32_t nhash_dir;
    uint8_t fec_pct;              /* optional systematic Cauchy RS FEC redundancy percentage (0 = off, 1..50) */
    uint32_t max_shred_cols;      /* max promoted W5R_PATH columns per document column (0 = default 256) */
    /* changes of a file (w5_update, w5_delete, w5_delete_rows, w5_upsert, w5_append, w5_append_columns, w5_drop_columns, w5_restore) */
    int versioned;                /* 0: permanent, old values are not kept; 1: this change keeps a version */
    const struct W5Scope *scope;  /* with versioned = 1: which of the touched cells to keep (NULL: all) */
    const char *scope_name;       /* or a scope saved in the file */
    const char *version_label;    /* a text stored with the version */
    int purge;                    /* when old values that no version keeps leave the file. Nobody can read them from the moment the call returns. W5_PURGE_AUTO (what w5_write_defaults
                                     sets): the bytes go in one rewrite when the file was left alone for a while, when the program ends, before the file is signed or sealed, when many
                                     changes wait, or with w5_compact; a copy never has them. A program that was killed leaves them until the file is changed again; `vcol stat` says so.
                                     A table of a database, named by its address: when the call returns. W5_PURGE_NOW: always when the call returns. W5_PURGE_LATER: as AUTO, for a
                                     table of a database too */
    uint32_t keep_days;           /* 0: off. n: what a change deletes or replaces can be got back for n days: it makes a version that ends by itself (versioned = 1 beside it: that
                                     version ends too). Afterwards nobody can open it, and the next clean-up takes its values out of the file; while an older version that
                                     does not end is still there, it stays with it. New rows alone make no version. The clock of the computer counts */
    uint32_t max_changes;         /* change segments that may wait before a change folds them in (0: 64) */
    uint64_t *version_made;       /* out: the number of the new version */
    int safe;                     /* 1: a safe file (SPEC-SAFE.md) for w5set_open_safe and the Rust reader: nothing compressed, the same bytes for the same input. Column kinds
                                     and options outside of that class are refused. Tables of a database file can be safe too ("storage": {"safe": true}), and a safe table can be changed
                                     in place, but it keeps no old values: no versions */
    int hashes;                   /* 1: a safe file also holds the SHA-256 of every group of chunks (vcol.hashes), so that a part of it can be read and checked without the rest */
    int qat;                      /* 1: Intel QAT finds the repetitions for zstd (levels 1 to 12): the same values, but other bytes than without it. The write fails where there is no such
                                     device. Not together with safe */
    int forget_order;             /* 1, with cluster_by: the rows stay sorted and nobody can know any more how they were given: the hidden column with their old numbers (up to about 2.5
                                     bytes a row) is not stored. When a sorted file is written again (w5_compact), it loses that column too */
    uint32_t permissions;         /* of a new file: 256 + the bits VCOL_MAY_*, so that it is never open to more, not even for a moment; + 512: no versions inside it. 0: all are allowed,
                                     and a file that takes the place of another keeps those of the other. Later: vcol_perms_change (utils/perms/perms.h) */
    int new_names;                /* 1: new rows or values of an enum may bring names behind those the column has, and withdraw names (W5In.states). 0: such a change is refused */
    int lepton;                   /* 1: JPEG files in columns of images are stored as Lepton files where that is smaller: about a fifth less, back byte for byte, but every read makes the file again.
                                     A table that has such files keeps this when it is folded or compacted. Not together with safe */
} W5Write;
/* One of several tables of a plain file. name: 1 to 1000 bytes of UTF-8 without control characters, compared byte for byte. w: how this table is written, of which only cluster_by, order,
 * forget_order, collection, max_shred_cols, ext, events and hash_dir count; NULL: nothing of these. id: 0 when a file is written whole */
typedef struct { const char *name; const W5In *in; uint32_t n; const W5Write *w; uint32_t id; } W5TableIn;
enum { W5_PURGE_NOW = 0, W5_PURGE_LATER = 1, W5_PURGE_AUTO = 2 };
/* a scope: cells = rows x columns, several parts together. Rows by id (w5set_row_ids), by tests on columns, or both. A name "doc.orders[].sku" of a document column doc and a path
 * in it means the documents whose value at that path changes; the version keeps those documents whole */
typedef struct { const char *col; uint8_t op; const uint8_t *val; uint64_t val_len; const uint8_t *val2; uint64_t val2_len; } W5ScopeTest;   /* op: W5_OP_* */
typedef struct { const uint64_t *rows; uint64_t nrows; const char *const *cols; uint32_t ncols; const W5ScopeTest *tests; uint32_t ntests; } W5ScopePart;   /* NULL rows, 0 cols: all */
typedef struct W5Scope { const W5ScopePart *parts; uint32_t nparts; } W5Scope;
void w5_write_defaults(W5Write *w);
int w5_write(const char *path, const W5In *in, uint32_t n, const W5Write *w, char *err, size_t errlen);

/* Reading a version 5 file: the stored columns put together into the values of the named columns (SPEC.md 19), as flat arrays.
 * The core (vcol9v5.c) gives the rows of stored columns; this file makes texts, labels, documents, nested tables, arrays and clips of them.
 * A W5R is not safe for use by two threads at once. */

enum { W5V_NUMBERS = 1, W5V_DATETIME, W5V_DECIMAL, W5V_CHAR, W5V_LABELS, W5V_BYTES, W5V_ARRAY, W5V_CLIPS };

/* values of rows [start, start + count) of one column. Everything is owned by the value (w5v_free) but the label names, which belong to the file. */
typedef struct W5Val {
    int kind;                       /* W5V_* */
    uint32_t dtype;                 /* the type code of the column (SPEC 19.3) */
    uint64_t rows;
    uint8_t *valid;                 /* NULL: no nulls; else one byte per row, 0 = null */
    /* NUMBERS (k 'i' 'u' 'f' 'b'), DATETIME (int64, INT64_MIN = none), DECIMAL (int64 = value * 10^places), CHAR (u32 code points), LABELS (u32 codes) */
    uint8_t *data; int w; char k; int unit, places;
    /* BYTES: texts (UTF-8), files, documents and nested tables as JSON text, and plain bytes (dtype W5T_BYTE, W5T_BYTES); row r is bytes[ends[r-1] .. ends[r]) */
    uint8_t *bytes; uint64_t *ends; int json;      /* json: the texts are JSON (documents, nested tables, structs, complex numbers, fractions) */
    uint8_t *formats;               /* files: the format of every file (w5_format_name), 0 for none */
    /* LABELS: the names of the codes: code c is lbytes[lends[c-1] .. lends[c]) */
    const uint8_t *lbytes; const uint64_t *lends; uint32_t nlevels;
    /* ARRAY: elements of kind k and width w back to back, every row in C order; shape: of every row (fixed), else shapes[r * ndim ..] (0s for a null row) */
    uint32_t ndim, shape[8]; uint32_t *shapes; int fixed;
    struct W5Val *video, *audio;    /* CLIPS */
    const uint8_t *states; const int64_t *numbers;      /* LABELS of an enum: per name 1 = withdrawn; its own number (NULL: they have none) */
} W5Val;
void w5v_free(W5Val *v);

typedef struct W5R W5R;
/* len 0: to the end of the file. profile 0: no decoder runs; 1: zstd and the simple steps; 2: everything */
W5R *w5r_open(const char *path, uint64_t off, uint64_t len, int profile, char *err, size_t errlen);
/* the table with this id of a file with a table list. The other calls take a file with one table only and name the tables otherwise */
W5R *w5r_open_table(const char *path, uint64_t off, uint64_t len, uint32_t id, int profile, char *err, size_t errlen);
const V5Table *w5r_table(const W5R *r);                                    /* the table that it reads, NULL: of a file without a table list */
W5R *w5r_open_buf(const uint8_t *buf, uint64_t len, int profile, char *err, size_t errlen);
void w5r_close(W5R *r);
V5File *w5r_core(W5R *r);

uint64_t w5r_rows(const W5R *r);
int w5r_mode(const W5R *r);                                      /* 0, or 1 .. 3 for a table of documents */
uint32_t w5r_ncols(const W5R *r);                                /* the named columns */
const uint8_t *w5r_name(const W5R *r, uint32_t k, uint32_t *len);
int64_t w5r_find_name(const W5R *r, const uint8_t *name, uint32_t len);
uint32_t w5r_dtype(const W5R *r, uint32_t k);
const char *w5r_type_name(uint32_t dtype);                       /* "i8", "text", "json", ..., "decimal" */
int64_t w5r_cluster(const W5R *r);                               /* the named column the rows are sorted by, or -1 */
/* the shape of one value of an array column: -> ndim, 0 when it varies (then shape of row `row` when row >= 0) */
int w5r_shape(W5R *r, uint32_t k, int64_t row, uint32_t shape[8], char *err, size_t errlen);

int w5r_values(W5R *r, uint32_t k, uint64_t start, uint64_t count, W5Val *out, char *err, size_t errlen);
int w5r_values_to(W5R *r, uint32_t k, uint64_t start, uint64_t count, const W5Val *like, uint8_t *to, uint8_t **valid, char *err, size_t errlen);
/* one value of row `row` as JSON text (ascii: \u escapes) into out */
int w5r_json(W5R *r, uint32_t k, uint64_t row, int ascii, WJBuf *out, char *err, size_t errlen);
/* row r of values as JSON text */
int w5v_json(const W5Val *v, uint64_t r, int ascii, WJBuf *out);
void w5v_hex(const W5Val *v, uint64_t r, WJBuf *out);           /* bytes (dtype W5T_BYTE, W5T_BYTES) in hexadecimal; JSON has them in base64 */

/* rows whose value lies in [low, high], as text (numbers, dates as ISO 8601 or numbers, decimals, texts, label names, single characters) -> malloc'ed rows */
int w5r_find(W5R *r, uint32_t k, const uint8_t *low, uint64_t low_len, const uint8_t *high, uint64_t high_len, uint64_t **rows, uint64_t *n, char *err, size_t errlen);
/* structured URL/Email lookup by domain (and optional public suffix) using the shared host registry (HST5) */
int w5r_url_find_domain(W5R *r, uint32_t col, const char *domain, const char *suffix, uint64_t **rows, uint64_t *n, char *err, size_t errlen);
/* structured Phone lookup by calling code digits without '+' (e.g. "1", "39", "91") using PHN5 */
int w5r_phone_find_cc(W5R *r, uint32_t col, const char *calling_code, uint64_t **rows, uint64_t *n, char *err, size_t errlen);
/* the row of a hashed document column with this key (text, or a whole number when is_int) -> row, -1 none, -2 error */
int64_t w5r_row_of(W5R *r, uint32_t k, int is_int, const uint8_t *key, uint64_t key_len, int64_t ikey, char *err, size_t errlen);
/* one field of one document (path: names joined by dots) as JSON text; 1: not there */
int w5r_field(W5R *r, uint32_t k, uint64_t row, const uint8_t *path, uint64_t path_len, WJBuf *out, char *err, size_t errlen);
/* columnar predicate pushdown on a JSON/YAML document path (supports promoted, lifted TableRef orders[].sku, and fallback) */
int w5r_doc_find(W5R *r, uint32_t col, const char *path, const uint8_t *low, uint64_t low_len, const uint8_t *high, uint64_t high_len, uint64_t **rows, uint64_t *n, char *err, size_t errlen);
/* retrieve verbatim YAML bytes from optional "vcol.rawyaml" sidecar -> 0 ok, 1 absent, -1 error */
int w5r_raw_yaml(W5R *r, uint32_t col, uint64_t row, WJBuf *out, char *err, size_t errlen);
/* the paths of a document column with the types of their values, as a JSON object {path: [type names]} */
int w5r_fields(W5R *r, uint32_t k, WJBuf *out, char *err, size_t errlen);
/* schema changes as a JSON list [{change, what, column, path, old, new, rows}] */
int w5r_history(W5R *r, WJBuf *out, char *err, size_t errlen);
/* clustered: the row number every row had before sorting (malloc'ed), NULL when not clustered or on error (err set) */
uint64_t *w5r_original_rows(W5R *r, char *err, size_t errlen);
/* extension records: count, and record k */
uint32_t w5r_next(const W5R *r);
void w5r_ext(const W5R *r, uint32_t k, const uint8_t **name, uint32_t *nl, int64_t *column, int *critical, int *follows, const uint8_t **data, uint64_t *len);
/* checks every hash, decodes every chunk, reads every column whole */
int w5r_verify(W5R *r, char *err, size_t errlen);
int w5r_integrity(const W5R *r, W5Integrity *out);

const char *w5_format_name(uint8_t id);                          /* "png", ... "raw"; of Vcol files W5_USE + what it is: "dataset", "database", "version", "filesystem", "archive", "package" */
#define W5_USE 240
uint8_t w5_format_of(const uint8_t *d, uint64_t n);

/* Containers (SPEC section 15): one file holding a sequence of complete version 5 images ("segments") and a trailer that lists them. Appending rows writes a new
 * segment, the list of all segments and a new trailer after the last byte of the file; no existing byte is touched. A reader never repairs: a file that does not
 * end in a valid trailer or footer is refused, and w5box_repair is the function that fixes it when asked.
 * W5Many reads a plain file or a container as one table. */

#define W5BOX_TRAILER 72
typedef struct { uint64_t off; uint32_t len, n, crc, zero; } W5Page;  /* where the page of a list stands in the file that an entry was read from, and how many entries it has. off 0: in none */
/* no value of column col of a segment (counted in its group) lies outside lo..hi. kind 0: int64, 1: uint64, 2: double, 3: int64 of a column kept as a time tree; unit of a datetime, 255: none */
typedef struct { uint64_t lo, hi; uint32_t col; uint8_t kind, unit; uint16_t zero; } W5Bound;
#define W5SEG_BOUNDS 8
typedef struct { uint64_t off, len, row_start, nrows; uint32_t group, footer_crc, flags, reserved; W5Page page; uint32_t nb, table; W5Bound b[W5SEG_BOUNDS]; } W5Seg;   /* table: 1 + the id of the table that these rows belong to, 0: the file has no table list */   /* flags: 0 data, 1 a change not yet folded in, 2 history */
typedef struct { uint64_t gen, prev, entries_off, rows, end; uint32_t ngroups, nseg; W5Seg *seg; struct W5Tabs *tabs; } W5Trailer;      /* tabs: of a file with several tables; then ngroups is how many, rows those of all of them, and seg the segments of all of them */

/* May a file of data, or one that another program is to read, be called so? 0, or VU_E_ARG (-1): "Config.vcol" is the name of the settings of a folder and "*.pkg.vcol" that of packages. Asks also where
 * a link leads to and what is there already. Whoever writes a file for somebody else without the calls below (fopen) asks this first */
int vcol_name_free(const char *path, char *err, size_t errlen);
int w5box_is(const char *path);                                       /* 1: a container, 0: not, -1: cannot read */
int w5box_trailer(const char *path, W5Trailer *t, char *err, size_t errlen);
void w5box_trailer_free(W5Trailer *t);

/* one writer at a time, first come, first served: path.lock. Readers take no lock: they read the last finished state (fd is not used any more, -1) */
typedef struct { int mutex, fd; } W5Lock;
int w5box_lock(const char *path, W5Lock *l, char *err, size_t errlen);
void w5box_unlock(W5Lock *l);

/* the state of a plain file or a container: generation 0 for a plain file */
typedef struct { uint64_t gen, size, rows; uint32_t ngroups, nseg; W5Seg *seg; } W5State;
int w5box_state(const char *path, W5State *s, char *err, size_t errlen);
/* appends the files new[k] (row_start, nrows) as segments, then the list and the trailer. The caller holds the lock; the file must still end at expect */
int w5box_append(const char *path, const char *const *files, const uint64_t *row_start, const uint64_t *nrows, uint32_t n, uint64_t rows, uint64_t expect, uint64_t *gen, char *err, size_t errlen);
/* extended append supporting explicit column group assignment and increasing ngroups (zero-rewrite column append) */
int w5box_append_ex(const char *path, const char *const *files, const uint64_t *row_start, const uint64_t *nrows, const uint32_t *groups, uint32_t n, uint32_t new_ngroups, uint64_t rows, uint64_t expect, uint64_t *gen, char *err, size_t errlen);
/* the same with flags for every new segment: 1 a change, 2 history */
int w5box_append_fl(const char *path, const char *const *files, const uint64_t *row_start, const uint64_t *nrows, const uint32_t *groups, const uint32_t *flags, uint32_t n, uint32_t new_ngroups, uint64_t rows, uint64_t expect, uint64_t *gen, char *err, size_t errlen);
/* every generation's trailer and list, zero padding between, every segment verified -> 0 */
int w5box_verify_chain(const char *path, uint64_t *gens, uint32_t *segs, uint64_t *rows, char *err, size_t errlen);
/* finds what an interrupted append left; fix: cut the file back there (backup: a copy first). status: "ok", "repairable", "repaired", or why not */
int w5box_repair(const char *path, int fix, const char *backup, char *status, size_t slen, uint64_t *truncate_to, char *err, size_t errlen);

/* a plain file or a container read as one table */
typedef struct W5Many W5Many;
/* The tables of a plain file (SPEC 19.2.3). A file without a table list holds one table, which is called like the file here (named 0). To open one of several: w5set_open_table(file, "main",
 * name) or the address vdb_address gives. Names are compared byte for byte. A call that gets only the file and finds several tables says their names. w5file_tables_free */
typedef struct { uint32_t id; char *name; uint64_t rows; } W5TableInfo;
typedef struct { W5TableInfo *t; uint32_t n; int named; } W5FileTables;
int w5file_tables(const char *path, W5FileTables *out, char *err, size_t errlen);
void w5file_tables_free(W5FileTables *t);
/* Changes of such a file. One of its tables is changed with the functions for tables (w5_append, w5_update_rows, w5_delete, w5_apply, w5_write ..) and its address:
 * vdb_address(path, "main", name). Each of these is one change of the file: whole or not at all, and readers go on meanwhile.
 * add: a file with one table without a name gets a list, in which that table is called like the file; a file that is not there is made. rows may be 0. drop writes the file again
 * without the values of the table. Names are compared byte for byte. -> VU_OK (0), VU_E_EXISTS, VU_E_NOTFOUND, VU_E_PERM .. */
int w5file_table_add(const char *path, const char *name, const W5In *in, uint32_t n, const W5Write *w /* NULL: defaults */, char *err, size_t errlen);
int w5file_table_drop(const char *path, const char *name, char *err, size_t errlen);
int w5file_table_rename(const char *path, const char *name, const char *to, char *err, size_t errlen);
/* a new plain file with these tables, which takes the place of one that is there. All of them are in one image: one digest, and vocabularies and models that they share */
int w5_write_tables(const char *path, const W5TableIn *tables, uint32_t n, const W5Write *w, char *err, size_t errlen);
W5Many *w5set_open(const char *path, int profile, char *err, size_t errlen);
void w5set_close(W5Many *s);
uint32_t w5set_nfiles(const W5Many *s);
W5R *w5set_file(W5Many *s, uint32_t k, uint64_t *first_row);
uint64_t w5set_rows(const W5Many *s);
uint32_t w5set_ncols(const W5Many *s);
uint32_t w5set_dtype(const W5Many *s, uint32_t col);                                    /* the type of the column, 0: no such column */
const uint8_t *w5set_col_name(const W5Many *s, uint32_t col, uint32_t *len);
uint32_t w5set_col_dtype(const W5Many *s, uint32_t col);
int64_t w5set_find_name(const W5Many *s, const uint8_t *name, uint32_t len);
/* the same, and also one part of a struct, a complex number or a fraction: place.x, z.re, price.den. Such a number is not below w5set_ncols; it can be read, searched and filtered by like a column, with this handle */
int64_t w5set_find_col(W5Many *s, const uint8_t *name, uint32_t len);
int w5set_values(W5Many *s, uint32_t col, uint64_t start, uint64_t count, W5Val *out, char *err, size_t errlen);
/* Many ranges of rows and many columns in one call: outs[c] holds the rows of all ranges one after another. threads 0: as many as useful. */
typedef struct { uint64_t start, count; } W5Range;
int w5set_read_ranges(W5Many *s, const uint32_t *cols, uint32_t nc, const W5Range *ranges, uint64_t nranges, int threads, W5Val *outs, char *err, size_t errlen);
int w5set_read_columns(W5Many *s, const uint32_t *cols, uint32_t nc, uint64_t start, uint64_t count, int threads, W5Val *outs, char *err, size_t errlen);
/* A column into the memory of a graphics card (NVIDIA; Linux, WSL, Windows). The memory is the caller's, before and after: Vcol takes none on the card and frees none. Three steps:
 *   1. w5set_card_ask fills the first half of W5Card: what the values are, how many bytes they need, and how much working memory makes it faster;
 *   2. the caller takes memory for them, all of one CUDA context, and writes the addresses (CUdeviceptr) and sizes into the second half;
 *   3. w5set_card_read fills it. When it returns, everything is there and nothing is on its way; after an error the memory holds anything.
 * The context is found by the address and need not be current. What goes to the card takes its place in the default stream: work in streams made with CU_STREAM_NON_BLOCKING that
 * still uses this memory must have ended. Numbers, times, decimals (value * 10^places), labels (their codes), characters, and arrays of one shape; not texts. */
typedef struct {
    int kind; char k; int w, unit, places;          /* as in W5Val */
    uint32_t ndim, shape[8];                        /* of every row of an array */
    uint64_t rows, bytes;
    int may_null;                                   /* the rows may have nulls: without a mask they would be an error */
    uint64_t work_size;                             /* working memory, some 5 MB at most, 0 for small columns. Less is slower; the caller writes here how much there is */
    /* from the caller */
    uint64_t to, to_size;                           /* a multiple of w */
    uint64_t mask, mask_size;                       /* one byte per row, 0 = null; 0: none */
    uint64_t work;                                  /* free again after the call; 0: none, the processor decodes everything */
    uint64_t nulls;                                 /* from w5set_card_read: how many rows are null. Their values are what the file holds, mostly 0 */
} W5Card;
int w5set_card_ask(W5Many *s, uint32_t col, uint64_t start, uint64_t count, W5Card *out, char *err, size_t errlen);
int w5set_card_read(W5Many *s, uint32_t col, uint64_t start, uint64_t count, W5Card *card, char *err, size_t errlen);
/* The same onto a Vulkan device of the caller (cards of AMD and Intel). Not yet tested on a real AMD card, so it is refused unless the environment has VCOL_UNTESTED=vulkan.
 *   1. w5vk_open once for a device; w5vk_close before the device is destroyed. In between Vcol keeps its kernel there, but no memory for data;
 *   2. w5set_card_ask as above. The addresses in W5Card are those of vkGetBufferDeviceAddress, and block[0], [1], [2] say in which buffers values, mask and working memory lie;
 *   3. w5set_card_read_vk. When it returns, everything is there and nothing is on its way. Calls with the same W5Vk from several threads wait for each other.
 * The device: Vulkan 1.2 with bufferDeviceAddress, storageBuffer8BitAccess, storageBuffer16BitAccess, scalarBlockLayout and shaderInt64 switched on, and groups of 256 invocations
 * (maxComputeWorkGroupInvocations, maxComputeWorkGroupSize[0]). The buffers: usage STORAGE_BUFFER, TRANSFER_DST and SHADER_DEVICE_ADDRESS, of the same queue family or shared;
 * no other work may use them meanwhile. The driver does not say whether any of this is so: Vcol cannot check it.
 * Graphics that share the memory of the processor (VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) are slower than the processor at this work: give no working memory (work = 0) there. */
typedef struct {
    void *get;                                      /* the address of vkGetDeviceProcAddr */
    void *device, *queue; uint32_t family;          /* VkDevice; VkQueue that can compute, and its family */
    uint64_t staging_buffer;                        /* VkBuffer with usage TRANSFER_SRC in memory that is HOST_VISIBLE and HOST_COHERENT: all bytes travel through it */
    void *staging; uint64_t staging_size;           /* where offset 0 of that buffer is mapped, and how much Vcol may use: at least W5VK_STAGING_LEAST, 16 MiB is good */
    void (*lock)(void *user), (*unlock)(void *user); void *user;      /* called around vkQueueSubmit when other threads use the queue; or both NULL */
} W5Vulkan;
enum { W5VK_STAGING_LEAST = 65536 };
typedef struct { uint64_t buffer, address, size; } W5VkBuffer;      /* VkBuffer, its vkGetBufferDeviceAddress, its size */
typedef struct W5Vk W5Vk;
W5Vk *w5vk_open(const W5Vulkan *v, char *err, size_t errlen);
void w5vk_close(W5Vk *v);
int w5set_card_read_vk(W5Many *s, uint32_t col, uint64_t start, uint64_t count, W5Card *card, W5Vk *vk, const W5VkBuffer block[3], char *err, size_t errlen);
int w5set_find(W5Many *s, uint32_t col, const uint8_t *low, uint64_t ll, const uint8_t *high, uint64_t hl, uint64_t **rows, uint64_t *n, char *err, size_t errlen);
int64_t w5set_row_of(W5Many *s, uint32_t col, int is_int, const uint8_t *key, uint64_t kl, int64_t ikey, char *err, size_t errlen);
int w5set_field(W5Many *s, uint32_t col, uint64_t row, const uint8_t *path, uint64_t pl, WJBuf *out, char *err, size_t errlen);
int w5set_doc_find(W5Many *s, uint32_t col, const char *path, const uint8_t *low, uint64_t low_len, const uint8_t *high, uint64_t high_len, uint64_t **rows, uint64_t *n, char *err, size_t errlen);
int w5set_verify(W5Many *s, char *err, size_t errlen);
/* the lookups of w5r_url_find_domain, w5r_phone_find_cc and w5r_raw_yaml over all segments, with changes laid over them */
int w5set_url_find_domain(W5Many *s, uint32_t col, const char *domain, const char *suffix, uint64_t **rows, uint64_t *n, char *err, size_t errlen);
int w5set_phone_find_cc(W5Many *s, uint32_t col, const char *cc, uint64_t **rows, uint64_t *n, char *err, size_t errlen);
int w5set_raw_yaml(W5Many *s, uint32_t col, uint64_t row, WJBuf *out, char *err, size_t errlen);
/* the table as it was before change `version` (w5_versions lists them): every w5set_ function reads it. Old values that were not kept are refused */
W5Many *w5set_open_at(const char *path, int profile, uint64_t version, char *err, size_t errlen);
uint64_t w5set_version(const W5Many *s);                              /* 0: the table as it is now */
/* one byte per row: 1 the value can be read, 0 it is an old value that was not kept */
int w5set_kept(W5Many *s, uint32_t col, uint64_t start, uint64_t count, uint8_t *out, char *err, size_t errlen);

/* Changing a version 5 file or container: append rows, update rows, delete rows, compact (vcol.v5.append / update / delete / compact).
 * every change is appended; a fold writes the table again, under another name first, and replaces the file at once. */

/* the values of column k of a table as write takes them; the memory stays in *keep (and *hold) until w5b_keep_free */
int w5_column_in(W5Many *s, uint32_t k, W5In *out, W5Keep *keep, char *err, size_t errlen);

/* rows of the table as a new segment: the columns must have the names and types the file has */
int w5_append(const char *path, const W5In *in, uint32_t n, const W5Write *w, uint64_t *gen, char *err, size_t errlen);
/* append new columns as a new column group (ngroups + 1) without rewriting existing bytes */
int w5_append_columns(const char *path, const W5In *in, uint32_t n, const W5Write *w, uint64_t *gen, char *err, size_t errlen);
/* Forward Error Correction ("FEC5"): systematic Cauchy Reed-Solomon over GF(2^8) appended at EOF */
int w5_fec_add(const char *path, uint8_t fec_pct, char *err, size_t errlen);
int w5_fec_stale(const char *path);                                   /* 1: the prefix gives another size than the file has, or points to repair bytes that are gone: something was cut off or added */
uint8_t w5_fec_pct(const char *path);                                 /* the redundancy of a file, 0: none */
int w5_fec_verify(const char *path, uint32_t *bad_shards, char *err, size_t errlen);
int w5_fec_repair(const char *path, int fix, uint32_t *repaired_shards, char *err, size_t errlen);
/* rows [start, start + rows of in) of the columns named in `in` get these values; other columns stay */
int w5_update(const char *path, uint64_t start, const W5In *in, uint32_t n, const W5Write *w, char *err, size_t errlen);
/* takes rows [start, start + count) out */
int w5_delete(const char *path, uint64_t start, uint64_t count, const W5Write *w, char *err, size_t errlen);
/* the same for single rows, in any order */
int w5_update_rows(const char *path, const uint64_t *rows, uint64_t nrows, const W5In *in, uint32_t n, const W5Write *w, char *err, size_t errlen);
int w5_drop_columns(const char *path, const char *const *names, uint32_t n, const W5Write *w, char *err, size_t errlen);
/* folds waiting changes in: writes a container (or file) again as one segment, with its history if it has versions; lossy values are kept as they are now */
int w5_rename_column(const char *path, const char *from, const char *to, char *err, size_t errlen);      /* writes the file again; not with versions or scopes */
int w5_compact(const char *path, const W5Write *w, char *err, size_t errlen);

/* options for a change without the struct above, for callers in other languages; free() it. The texts must live as long as it is used */
W5Write *w5_change_options(int versioned, const char *scope, const char *label, int purge, uint64_t *version_made);
void w5_change_days(W5Write *w, uint32_t days);                                                            /* sets keep_days in it */
/* new_names; and permissions of a new file: a name or letters (utils/perms/perms.h), NULL: all. no_inner 1: it never keeps versions of its own */
int w5_change_more(W5Write *w, int new_names, const char *permissions, int no_inner, char *err, size_t errlen);
void w5_change_lepton(W5Write *w, int on);                                                                 /* sets lepton in it */
int w5set_fields(W5Many *s, uint32_t col, WJBuf *out, char *err, size_t errlen);                          /* the paths of a document column, as JSON */
/* Versions. Version v is the table as it was before change v; w5set_open_at reads it */
typedef struct { uint64_t version, rows, bytes; int64_t time; int pending; char *what, *label, *scope; int64_t until; } W5VersionInfo;   /* rows: touched; time: ms since 1970; pending: not folded yet;
                                     until: when it ends (keep_days), 0: never */
int w5_versions(const char *path, W5VersionInfo **out, uint32_t *n, char *err, size_t errlen);
void w5_versions_free(W5VersionInfo *v, uint32_t n);
int w5_versions_drop(const char *path, uint64_t before, const W5Write *w, char *err, size_t errlen);     /* versions below `before` go, from the bytes too */
/* writes all versions again in as few and as small history images as possible. deep: how many old values in a row may be stored as differences (0: 16); more: smaller, older versions read slower */
int w5_versions_pack(const char *path, uint32_t deep, const W5Write *w, char *err, size_t errlen);
int w5_changes_pending(const char *path, uint64_t *changes, uint64_t *bytes, char *err, size_t errlen);  /* for a job that folds when nothing else is going on */
/* what differs between two versions (0: now), as JSON: row ids added and removed, columns added and removed, and per column the ids of rows whose value differs */
int w5_diff(const char *path, uint64_t from, uint64_t to, const char *scope_name, WJBuf *out, char *err, size_t errlen);
/* makes the table (or the cells of a saved scope) what it was before change `version`; w says whether that is a version too */
int w5_restore(const char *path, uint64_t version, const char *scope_name, const W5Write *w, char *err, size_t errlen);
int w5_scope_save(const char *path, const char *name, const W5Scope *s, char *err, size_t errlen);
int w5_scope_drop(const char *path, const char *name, char *err, size_t errlen);
int w5_scopes(const char *path, WJBuf *out, char *err, size_t errlen);                                   /* JSON {name: parts} */
/* the ids of rows: given once, kept while the row lives, whatever is deleted around it */
int w5set_row_ids(W5Many *s, uint64_t start, uint64_t count, uint64_t *out, char *err, size_t errlen);

/* The signature inside a safe file (SPEC-SAFE.md 6.1): a block behind it that also signs a file name, a time ("now", or as YYYY-MM-DDTHH:MM:SSZ) and a version (-1: none);
 * NULL: not signed. Up to 8 keys can sign one file, all of them the same names and values (NULL, NULL, -1: those that are there). The file is checked first, and
 * replaced as a whole. w5set_open_safe with keys checks it. w5_sign_remove takes the block off */
int w5_sign_inside(const char *path, const char *private_path, const char *password, const char *file, const char *time, int64_t version, char fp[65], char *err, size_t errlen);
int w5_sign_remove(const char *path, char *err, size_t errlen);
/* Encrypted files, name.vcolx (SPEC-SAFE.md 7): ChaCha20-Poly1305 around a finished file of any kind, with 32 secret bytes. Whoever has them can also make such files:
 * this hides, a signature says who made it. Every call makes a new salt; a file is never changed in place. w5set_open_sealed opens one image without decrypting it whole
 * and keeps nothing decrypted on the disk; for files from others there is w5set_open_safe with .secret */
int w5_seal(const char *path, const char *out, const uint8_t secret[32], char *err, size_t errlen);
int w5_unseal(const char *path, const char *out, const uint8_t secret[32], char *err, size_t errlen);
W5Many *w5set_open_sealed(const char *path, const uint8_t secret[32], int profile, char *err, size_t errlen);
/* Detached Ed25519 signatures of whole files, see w5sign.c. All return 0 or -1 with a message in err. fp: the key's fingerprint, 64 hex digits. */

int w5_keygen(const char *private_path, const char *public_path, const char *password, char fp[65], char *err, size_t errlen);
/* writes sig_path (default path + ".sig"); its name goes to out_path */
int w5_sign(const char *path, const char *private_path, const char *sig_path, const char *password, char *out_path, size_t outlen, char *err, size_t errlen);
int w5_check_sig(const char *path, const char *public_path, const char *sig_path, char fp[65], char *err, size_t errlen);
/* the bytes of the file, only if they verify: the same buffer is hashed and handed back (free it) */
uint8_t *w5_read_verified(const char *path, const char *public_path, const char *sig_path, uint64_t *n, char *err, size_t errlen);

/* CSV and JSON lines <-> the columns of a table. */

/* the columns of a CSV file (header row; types inferred: bool, i8, f8, datetime, text; an empty cell is null) or a JSON lines file (one object per line;
 * nested values make a json column). The memory stays in *keep. -> number of columns, or -1 */
int w5_read_csv(const char *path, W5In **cols, uint32_t *n, W5Keep *keep, char *err, size_t errlen);
/* trees, graphs, state machines or code (kind: W5I_TREE, W5I_GRAPH, W5I_MACHINE, W5I_CODE) from JSON, one text per row, in the shapes in which Vcol shows them (SPEC 19.16 to 19.18, 19.23). The types of the
 * fields come from their values, or from types: a JSON object {"field": "i8".."u64", "f32", "f64", "bool", "text" or "json"}, NULL: none given; "nodes.field" where two parts have the name */
int w5_nested_json(const W5In *texts, int kind, const char *types, size_t types_len, W5In *o, W5Keep *keep, char *err, size_t errlen);
/* a column of a struct, enum, bytes, complex or fraction (type) from texts, one per row. how: W5F_JSON: each is JSON; W5F_TEXT: as people write it: the name of an enum, 1/3, x'0a1b', base64;
 * W5F_RAW: the bytes themselves, for bytes only. form: what the type consists of, a JSON object as in schemas (SPEC 19.24); NULL where nothing has to be said:
 *   struct    {"fields": [{"name": "x", "type": "f8"}, ..]} or {"fields": {"x": "f8", ..}}, "called": the name of the type      enum     {"names": [..], "numbers": [..], "withdrawn": [names]}
 *   bytes     {"size": n}, when every row has n      complex  {"of": "f8", "shape": [..]}                                     fraction {"of": "u8"} */
enum { W5F_TEXT, W5F_JSON, W5F_RAW };
int w5_form_in(const W5In *texts, int how, const char *type, const char *form, W5In *o, W5Keep *keep, char *err, size_t errlen);
/* that description for a column of a table; free() it. NULL: a type without one */
char *w5set_form(W5Many *s, uint32_t col);
/* "struct", "enum", "bytes", "complex", "fraction", or NULL: a type without a form */
const char *w5_form_kind(uint32_t dtype);
/* an enum as it is read: codes, and the names in lbytes, lends, nlevels. form: as above; NULL: these names, without numbers of their own */
int w5_enum_in(const W5In *c, const char *form, W5In *o, W5Keep *keep, char *err, size_t errlen);
/* the form of a complex or fraction type by its number; NULL: other types */
const char *w5_form_type(uint32_t dtype);
/* complex numbers from pairs of floats (w: 4 or 8 bytes), re im re im ..; of c: name, rows, valid */
void w5_complex_in(const W5In *c, const void *pairs, int w, W5In *o, W5Keep *keep);
int w5_read_jsonl(const char *path, W5In **cols, uint32_t *n, W5Keep *keep, char *err, size_t errlen);
/* rows of a table as CSV or JSON lines. columns: NULL (all) or k names; rows: NULL (all) or m row numbers; limit: -1 none.
 * escape: CSV text that a spreadsheet would run as a formula (= + - @) gets a leading ' */
int w5_dump(W5Many *s, const char *const *columns, uint32_t k, const uint64_t *rows, uint64_t m, int64_t limit, int jsonl, int row_id, int escape, FILE *out, char *err, size_t errlen);

/* Excel files (.xlsx, .xlsm). The first row of a sheet with something in it has the names; the columns get the types of their cells, also dates. Protected files, .xls and .xlsb are refused. */
typedef struct { const char *sheet; int no_names; uint64_t errors; } W5XlsxRead;      /* sheet: its name, or its number from 1 (NULL: the first one that is not hidden); no_names: the first row is data, the columns are called A, B, ..; errors (out): cells like #N/A, which became nulls */
int w5_read_xlsx(const char *path, W5XlsxRead *how, W5In **cols, uint32_t *n, W5Keep *keep, char *err, size_t errlen);      /* how: may be NULL. As w5_read_csv */
int w5_xlsx_sheets(const char *path, WJBuf *out, char *err, size_t errlen);      /* [{"name", "hidden", "cells"}]; cells false: a sheet that is only a chart */
/* a new workbook, written from front to back to path, or to f when it is given; every table becomes a sheet. A sheet holds 1048575 rows: what is more goes to "name (2)", ... Numbers with more than 15 digits,
 * times finer than a millisecond and dates before 1900 become texts, as Excel would change them. A text of more than 32767 characters is an error, or cut off (cut). columns, rows, limit: as w5_dump.
 * name NULL: more rows for the sheet before (partitions of a table) */
typedef struct W5Xlsx W5Xlsx;
W5Xlsx *w5_xlsx_new(const char *path, FILE *f, int cut, char *err, size_t errlen);
int w5_xlsx_sheet(W5Xlsx *x, const char *name, W5Many *s, const char *const *columns, uint32_t k, const uint64_t *rows, uint64_t m, int64_t limit, char *err, size_t errlen);
int w5_xlsx_end(W5Xlsx *x, int keep, char *err, size_t errlen);      /* always, also after an error; keep 0: the file is worth nothing, remove it */

/* Dynamic unique-value time-tree ("DTR5") for datetime columns:
 *   year (16b: 2b flags [bit15=leap, bit14=bce] | 4b millennium | 2b 256-yr timeframe | 8b offset)
 *   month (4b), day (5b), hour (5b), minute (6b), second (6b), ms/us/ns/ps/fs/as (10b each).
 * Only levels present/non-zero in the data are stored (dynamic level_mask). */
typedef struct {
    int32_t year;
    uint8_t is_leap, is_bce, month, day, hour, minute, second;
    uint16_t ms, us, ns, ps, fs, as_;
} W5DateTime;
typedef struct W5TimeTree W5TimeTree;
uint16_t w5_year_encode(int32_t year);
int32_t w5_year_decode(uint16_t code, int *is_leap, int *is_bce);
int w5_epoch_to_dt(int64_t val, int unit, W5DateTime *out);
int w5_dt_to_epoch(const W5DateTime *dt, int unit, int64_t *out);
int w5tt_build(const W5DateTime *dts, uint64_t n, const uint8_t *valid, int unit,
               uint8_t **tree_out, uint64_t *tree_len, uint32_t *ids_out,
               uint32_t *n_unique_out, int *has_nat_out, char *err, size_t errlen);
W5TimeTree *w5tt_open(const uint8_t *buf, uint64_t len, char *err, size_t errlen);
void w5tt_close(W5TimeTree *t);
uint32_t w5tt_count(const W5TimeTree *t);
uint16_t w5tt_level_mask(const W5TimeTree *t);
int w5tt_has_nat(const W5TimeTree *t);
int64_t w5tt_lookup(const W5TimeTree *t, const W5DateTime *dt);
int w5tt_range(const W5TimeTree *t, const W5DateTime *lo, const W5DateTime *hi, uint32_t *first_id, uint32_t *last_id);
int w5tt_reverse(const W5TimeTree *t, uint32_t leaf_id, W5DateTime *out);


/* ============================================================================
 * Backend Extensions: Introspection, Stats, Schema Diff, Streaming Scan/Write,
 * Sparse Gather, Compound Filter, Sparse Delete, Upsert, Arrow C Data, Virtual IO
 * ============================================================================ */

/* Phase 1: Runtime version, capabilities, unified stats, schema diff/compatibility */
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
#define W5_CAP_JPEG        (1ull << 12)                               /* JPEG files can be packed as Lepton files (W5Write.lepton) */

const char *w5_version(void);
/* how far the long work of this thread is: what it reads, packs, copies, checks. see is called by this thread only, often (keep it short); step NULL: that step has ended.
 * Each step counts from 0 to its own total. see NULL: no more. Work that is not known beforehand tells nothing */
void vcol_progress(void (*see)(void *ctx, const char *step, uint64_t done, uint64_t total), void *ctx);
uint64_t w5_capabilities(void);

typedef struct {
    uint64_t file_bytes;
    uint64_t logical_bytes;
    uint64_t rows;
    uint64_t fec_bytes;
    uint32_t ncols;
    uint32_t nsegments;
    uint32_t ngroups;
    int is_container;
    int has_fec;
    W5Integrity integrity;
} W5FileStats;

typedef struct {
    const uint8_t *name;
    uint32_t name_len;
    uint32_t dtype;
    uint32_t group_id;
    uint32_t nsegments;
    uint64_t width;
    uint64_t nulls;
    int has_hashdir;
    int has_timetree;
} W5ColInfo;

int w5set_stats(const W5Many *s, W5FileStats *out, char *err, size_t errlen);
int w5set_col_info(const W5Many *s, uint32_t col, W5ColInfo *out);
int w5_schema_diff(const W5Many *a, const W5Many *b, WJBuf *out);
int w5_schema_compatible(const W5Many *s, const W5In *in, uint32_t ncols, char *err, size_t errlen);

/* Phase 2: Streaming reader cursor, streaming writer, and sparse row gather */
typedef struct W5Scan W5Scan;
W5Scan *w5scan_open(W5Many *s, const uint32_t *cols, uint32_t nc, uint64_t batch_rows, int threads, char *err, size_t errlen);
/* Returns 1 with a batch in outs[0..nc), 0 at EOF, -1 on error. Caller frees outs with w5v_free. */
int w5scan_next(W5Scan *sc, W5Val *outs, uint64_t *got_rows, char *err, size_t errlen);
void w5scan_close(W5Scan *sc);

typedef struct W5StreamWriter W5StreamWriter;
W5StreamWriter *w5sw_open(const char *path, const W5Write *opts, char *err, size_t errlen);
int w5sw_push(W5StreamWriter *sw, const W5In *batch, uint32_t ncols, char *err, size_t errlen);
int w5sw_finish(W5StreamWriter *sw, uint64_t *total_rows, char *err, size_t errlen);

int w5set_take(W5Many *s, const uint32_t *cols, uint32_t nc, const uint64_t *row_ids, uint64_t n, W5Val *outs, char *err, size_t errlen);

/* Phase 3: Compound predicate pushdown, sparse row delete, and key-based upsert */
enum {
    W5_OP_EQ = 0,
    W5_OP_NE = 1,
    W5_OP_LT = 2,
    W5_OP_LE = 3,
    W5_OP_GT = 4,
    W5_OP_GE = 5,
    W5_OP_BETWEEN = 6,
    W5_OP_IS_NULL = 7,
    W5_OP_IS_NOT_NULL = 8,
    W5_OP_PREFIX = 9
};

typedef struct {
    uint32_t col;
    uint8_t op;
    const uint8_t *val;
    uint64_t val_len;
    const uint8_t *val2;
    uint64_t val2_len;
} W5Pred;

int w5set_filter(W5Many *s, const W5Pred *preds, uint32_t npreds, int match_all, uint64_t **rows, uint64_t *n, char *err, size_t errlen);
int w5_delete_rows(const char *path, const uint64_t *row_ids, uint64_t n, const W5Write *opts, char *err, size_t errlen);
int w5_upsert(const char *path, const char *key_col, const W5In *in, uint32_t ncols, const W5Write *opts, char *err, size_t errlen);

/* Many keys in one pass over a column: the rows with key k are (*rows)[k ? ends[k - 1] : 0 .. ends[k]), in order. ends has room for keys->rows numbers, *rows is freed
 * with free(). A null key finds nothing. The types of keys are those of w5_upsert. */
int w5set_find_many(W5Many *s, uint32_t col, const W5In *keys, uint64_t **rows, uint64_t *ends, char *err, size_t errlen);

/* Many changes in one: all of them or none, one change segment and at most one version however many there are. Row numbers are those of the table before the call.
 * The operations count in their order: of a cell updated twice the last value stays, and a row gives way to a later upsert with its key; a deleted row stays deleted.
 * All upserts of a call use one key column. */
enum { W5OP_APPEND = 1, W5OP_UPDATE = 2, W5OP_DELETE = 3, W5OP_UPSERT = 4 };
typedef struct W5Op_ {
    int op;
    const uint64_t *rows; uint64_t nrows;       /* update, delete */
    const W5In *in; uint32_t ncols;             /* append, update, upsert */
    const char *key;                            /* upsert */
} W5Op;
int w5_apply(const char *path, const W5Op *ops, uint32_t nops, const W5Write *opts, char *err, size_t errlen);

/* ---- Streams: tables larger than memory, in batches (rows) and in pieces (the bytes of one long value). SPEC 19.15 */

/* Reading in batches. A batch ends at batch_rows rows, or before that where its values would take more than batch_bytes (always at least one row). Texts and files are measured
 * before they are read; other types of varying size (split documents, arrays of varying shape, clips) by the mean of what was read before */
typedef struct {
    const uint32_t *cols; uint32_t nc;          /* 0: all columns */
    uint64_t start, count;                      /* rows of the table; count 0: to the last one */
    uint64_t batch_rows, batch_bytes;           /* 0: 65536 rows, no limit in bytes */
    const W5Pred *preds; uint32_t npreds;       /* only rows that pass (w5set_filter) */
    int match_any;                              /* 1: one test is enough, 0: all */
    int threads;
} W5ScanOpt;
W5Scan *w5scan_open_opt(W5Many *s, const W5ScanOpt *o, char *err, size_t errlen);       /* s must stay open. Read with w5scan_next */
uint64_t w5scan_rows(const W5Scan *sc, uint64_t *out);                                  /* the row numbers of the last batch (out may be NULL) -> how many */
void w5scan_seek(W5Scan *sc, uint64_t row);                                             /* the next batch starts at this row of the table, or the next one that passes */

/* One value in pieces: a text, document or file. Only what a piece needs is decoded, so a value may be larger than memory and than the limit (a split document
 * is held whole). Bytes as they are stored: texts are not tested for UTF-8 here. s must stay open and is used by the reads */
typedef struct W5Blob W5Blob;
int w5blob_open(W5Many *s, uint32_t col, uint64_t row, W5Blob **out, uint64_t *size, char *err, size_t errlen);       /* 0, 1: the value is null (*out NULL), -1 */
int64_t w5blob_read(W5Blob *b, uint8_t *out, uint64_t cap, char *err, size_t errlen);   /* -> bytes, 0 at the end, -1 */
void w5blob_seek(W5Blob *b, uint64_t at);
uint64_t w5blob_size(const W5Blob *b);
void w5blob_close(W5Blob *b);

/* Writing in batches of any size: rows are gathered and written once batch_rows or batch_bytes are waiting. What the options point to must live until the end.
 * NEW: with 2 threads or more a full batch is written while the caller gathers the next one, so up to two batches are in memory, and what goes wrong is said by a later call,
 *   w5sw_flush or w5sw_finish at the latest. The bytes are the same.
 * NEW: the table appears under its name at w5sw_finish, all at once; until then, and after w5sw_abort or a failure, a file of that name stays as it was.
 * APPEND, UPSERT, UPDATE: what has been written out stays, each time as one change (with versioned = 1: one version). Append to a path without a file makes a new table.
 *   Of rows with one key (upsert) or number (update) the last one pushed counts. DELETE: all numbers mean the table as it is at the start; the rows go at w5sw_finish, together */
enum { W5SW_NEW, W5SW_APPEND, W5SW_UPSERT, W5SW_UPDATE, W5SW_DELETE };
typedef struct {
    int mode;
    const char *key;                            /* upsert: the key column */
    uint64_t batch_rows, batch_bytes;           /* 0: 2^20 rows, 64 MiB */
} W5StreamOpt;
W5StreamWriter *w5sw_open_opt(const char *path, const W5Write *opts, const W5StreamOpt *o, char *err, size_t errlen);
int w5sw_push_rows(W5StreamWriter *sw, const uint64_t *rows, uint64_t n, const W5In *batch, uint32_t ncols, char *err, size_t errlen);      /* update; delete: batch NULL, ncols 0 */
/* a row whose texts, documents or files come in pieces: begin with the first pieces (or empty or null values), more for any of its columns, end. The value is gathered in memory */
int w5sw_begin(W5StreamWriter *sw, const uint64_t *row /* update: its number, else NULL */, const W5In *in, uint32_t ncols, char *err, size_t errlen);
int w5sw_more(W5StreamWriter *sw, uint32_t col /* of in */, const uint8_t *p, uint64_t n, char *err, size_t errlen);
int w5sw_end(W5StreamWriter *sw, char *err, size_t errlen);
int w5sw_push_scan(W5StreamWriter *sw, W5Scan *sc, char *err, size_t errlen);           /* all that is left of a scan: a copy, filter or change of one table into another */
int w5sw_flush(W5StreamWriter *sw, char *err, size_t errlen);                           /* writes the waiting rows now */
uint64_t w5sw_rows(const W5StreamWriter *sw, uint64_t *waiting);                        /* rows pushed so far */
void w5sw_abort(W5StreamWriter *sw);                                                    /* instead of w5sw_finish; both free sw, w5sw_finish also when it fails */


/* Phase 4: Zero-copy Arrow C Data Interface (ABI-stable, zero external dependency) */
#ifndef ARROW_C_DATA_INTERFACE
#define ARROW_C_DATA_INTERFACE
#define ARROW_FLAG_DICTIONARY_ORDERED 1
#define ARROW_FLAG_NULLABLE 2
#define ARROW_FLAG_MAP_KEYS_SORTED 4

struct ArrowSchema {
    const char *format;
    const char *name;
    const char *metadata;
    int64_t flags;
    int64_t n_children;
    struct ArrowSchema **children;
    struct ArrowSchema *dictionary;
    void (*release)(struct ArrowSchema *);
    void *private_data;
};

struct ArrowArray {
    int64_t length;
    int64_t null_count;
    int64_t offset;
    int64_t n_buffers;
    int64_t n_children;
    const void **buffers;
    struct ArrowArray **children;
    struct ArrowArray *dictionary;
    void (*release)(struct ArrowArray *);
    void *private_data;
};
#endif

int w5set_export_arrow(W5Many *s, const uint32_t *cols, uint32_t nc, uint64_t start, uint64_t count,
                       struct ArrowSchema *schema_out, struct ArrowArray *array_out, char *err, size_t errlen);
/* the same; paths = 1: every document column becomes a struct with one typed column per path, straight from the shredded columns. A path through a list ("orders[].sku") is a list
 * with one entry per item, null where an item lacks it. Values of mixed kinds come as their JSON text. A path that is missing and one that is null look the same */
int w5set_export_arrow_docs(W5Many *s, const uint32_t *cols, uint32_t nc, uint64_t start, uint64_t count, int paths,
                            struct ArrowSchema *schema_out, struct ArrowArray *array_out, char *err, size_t errlen);
int w5_write_arrow(const char *path, const struct ArrowSchema *schema, const struct ArrowArray *array,
                   const W5Write *opts, char *err, size_t errlen);

#ifndef ARROW_C_STREAM_INTERFACE
#define ARROW_C_STREAM_INTERFACE
struct ArrowArrayStream {
    int (*get_schema)(struct ArrowArrayStream *, struct ArrowSchema *out);
    int (*get_next)(struct ArrowArrayStream *, struct ArrowArray *out);
    const char *(*get_last_error)(struct ArrowArrayStream *);
    void (*release)(struct ArrowArrayStream *);
    void *private_data;
};
#endif
/* the batches of a scan as an Arrow stream with its own handle on the file; the other way: every batch of an Arrow stream into a writer (the caller releases the stream) */
int w5_arrow_stream(const char *path, int profile, uint64_t version, const W5ScanOpt *o, int paths, struct ArrowArrayStream *out, char *err, size_t errlen);
int w5sw_push_arrow(W5StreamWriter *sw, const struct ArrowSchema *schema, const struct ArrowArray *array, char *err, size_t errlen);
int w5sw_push_arrow_stream(W5StreamWriter *sw, struct ArrowArrayStream *stream, char *err, size_t errlen);

/* Phase 5: Virtual I/O VTable for storage-backend neutrality (S3/GCS/HTTP/memory) */
typedef struct {
    int64_t (*pread)(void *ctx, void *buf, size_t n, uint64_t off);
    int64_t (*pwrite)(void *ctx, const void *buf, size_t n, uint64_t off);
    uint64_t (*size)(void *ctx);
    void (*close)(void *ctx);
    void *ctx;
} W5IO;

/* io->close is called when the file is closed, and also when it cannot be opened */
V5File *v5_open_io(const W5IO *io, uint64_t off, uint64_t len, int profile, char *err, size_t errlen);
W5R *w5r_open_io(const W5IO *io, uint64_t off, uint64_t len, int profile, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif

/* schemas, batches, atomic files, datasets and the like, on top of the functions above */
#include "utils/utils.h"
#include "db/db.h"
#endif
