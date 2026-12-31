/* utils.h: what a storage layer needs around create, read, write, append and delete of .vcol files. Only .vcol: no other format is read or written here.
 * The code is in utils.c, which vcol.c includes: there is nothing more to compile or to link. vcol.h includes this header.
 *
 * Parts 1 to 4 and 6 to 8 work on one file at a time. Part 5 (datasets) is the layer above: it alone knows which files belong together.
 *
 *   1 schema      read, compare, check, convert values           5 together    locks, ETags, leases, datasets of many files with snapshots, clean-up
 *   2 reading     batches, tests, head / tail / sample, stats    6 trouble     classes of errors, rejected rows, numbers about the work done
 *   3 writing     atomic files, modes, merge, split, compact     7 transport   mapping, arenas, byte ranges, read-ahead, frames
 *   4 integrity   checks, digests, partitions, listings          8 rules       limits, masking, personal data, ages of files
 *
 * Every function returns VU_OK (0) or a VU_E_ code (< 0) unless it says something else, with a message in err (err may be NULL).
 * JSON is used for reports and manifests only. A reader, a writer, a dataset and an arena belong to one thread at a time. */
#ifndef VCOL_UTILS_H
#define VCOL_UTILS_H
#include "../vcol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ================================================================ 6. classes of errors, numbers about the work done */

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
const char *vu_error_name(int code);                                  /* "corrupt", ... */
int vu_retryable(int code);                                           /* 1: the same call may succeed later; 2: only after the state is read again; 0: never */
int vu_classify(int sys_errno, const char *msg);                      /* the class of an errno and / or of a message of the library (0 / NULL: not known) */
/* how long to wait before attempt k (0, 1, ...): doubles from base_ms up to cap_ms, a random part of it, so that many clients do not come back together */
double vu_backoff_ms(uint32_t attempt, double base_ms, double cap_ms);

typedef struct {
    uint64_t bytes_file, bytes_decoded, bytes_written;                /* size of the files read; of the values taken out of them; of what was added on disk */
    uint64_t rows_read, rows_out, rows_filtered, rows_rejected, batches;
    uint64_t full_scans;                                              /* times a file was read whole for something its metadata does not say */
    double seconds;                                                   /* spent inside the calls */
} VuMetrics;
void vu_metrics_add(VuMetrics *to, const VuMetrics *m);
void vu_metrics_json(const VuMetrics *m, WJBuf *out);

/* ================================================================ 8a. limits, for files from others */

typedef struct { uint64_t max_file_bytes, max_rows, max_decoded; uint32_t max_columns; } VuLimits;       /* 0: none. The limit for one column is v9_set_default_limit */

/* ================================================================ 1. schemas */

/* types as w5r_type_name says them ("bool", "i1" .. "i8", "u1" .. "u8", "f4", "f8", "text", "json", ...), and "datetime" (with a unit) and "decimal" (with places) */
typedef struct {
    char *name; uint32_t name_len;
    char type[12];
    int unit;                 /* datetime: 0 .. 9 = Y M W D h m s ms us ns */
    int places;               /* decimal */
    int nullable;             /* read from a file: it has nulls (or is a datetime, whose nulls are not counted) */
    int pii;                  /* VU_PII_, 0: not known */
    char *paths;              /* documents: {path: [types]} as JSON, or NULL */
    char *form;               /* structs, enums, bytes, complex numbers, fractions: what they consist of, as JSON (utils/forms.c), or NULL */
} VuField;
typedef struct { VuField *f; uint32_t n; } VuSchema;
void vu_schema_free(VuSchema *s);
int vu_schema_add(VuSchema *s, const char *name, const char *type, int unit_or_places, int nullable);
int64_t vu_schema_find(const VuSchema *s, const char *name, uint64_t len);
int vu_schema_read(const char *path, VuSchema *out, char *err, size_t errlen);           /* no column is read whole */
void vu_schema_json(const VuSchema *s, WJBuf *out);
int vu_schema_parse(const uint8_t *json, uint64_t n, VuSchema *out, char *err, size_t errlen);
int vu_widens(const VuField *a, const VuField *b);                    /* 1: every value of type a can be held by type b without loss */
/* {"added":[..],"removed":[..],"changed":[{"name","from","to","safe"}]}. -> 1: what was written with a can be read as b, 0: not */
int vu_schema_diff(const VuSchema *a, const VuSchema *b, WJBuf *out);

/* ================================================================ 2. reading in batches */

/* rows as the write functions take them; everything belongs to keep */
typedef struct { W5In *in; uint32_t n; uint64_t rows, first; W5Keep keep; } VuBatch;      /* first: the row number of its first row */
void vu_batch_free(VuBatch *b);
int vu_cell_json(const W5In *c, uint64_t r, WJBuf *out);              /* cell r of a column as JSON; -1: a value JSON cannot hold (clips) */

typedef struct { const char *col; int op; const char *val, *val2; } VuTest;               /* op: W5_OP_*. Values as text. Nulls pass W5_OP_IS_NULL only */
enum { VU_BAD_FAIL, VU_BAD_SKIP, VU_BAD_KEEP };                       /* a row with a value that does not fit: ends the read; is left out and counted; also goes to reject_path */
struct VuMask;
typedef struct {
    const char *const *cols; uint32_t ncols;    /* 0: all */
    const VuTest *tests; uint32_t ntests; int match_any;
    uint64_t batch_rows, batch_bytes;           /* 0: 65536 rows, 64 MiB */
    const VuSchema *schema;                     /* the columns and types to deliver (then without cols), NULL: those of the file */
    int extra;                                  /* with a schema: columns of the file it does not name are 0 left out, 1 an error */
    int bad_rows; const char *reject_path;      /* VU_BAD_; a .vcol file with the rows as they were, and "vu.row" and "vu.reason" */
    uint64_t max_bad;                           /* give up after so many (0: never) */
    const struct VuMask *masks; uint32_t nmasks;       /* part 8: applied to every batch */
    VuLimits limits;
    uint64_t version;                           /* the table before this change (0: now) */
    int threads;
    uint64_t most;                              /* at most so many rows, of all files together in vu_merge (0: all) */
    const struct W5SafeOpt *safe;               /* the file is from somebody else: w5set_open_safe with these options, signature included. Not with version */
    const uint8_t *secret;                      /* 32 bytes: the file is encrypted with them (w5_seal). With safe: safe->secret */
} VuReadOpt;
typedef struct VuReader VuReader;
/* what the options point to must live as long as the reader. The reader stays with the state the file had when it was opened */
int vu_open(const char *path, const VuReadOpt *o, VuReader **out, char *err, size_t errlen);
int vu_next(VuReader *r, VuBatch *b, char *err, size_t errlen);       /* 1: a batch (vu_batch_free), 0: the end, < 0 */
const VuMetrics *vu_reader_metrics(const VuReader *r);
void vu_close(VuReader *r);

int vu_exists(const char *path);                                      /* 1: a file of that name, 0, < 0: cannot be told */
int vu_count(const char *path, uint64_t *rows, char *err, size_t errlen);                 /* exact, from the metadata */
int vu_is_empty(const char *path, char *err, size_t errlen);          /* 1: no rows, 0, < 0 */
enum { VU_HEAD, VU_TAIL, VU_SAMPLE };
/* n rows in the order of the table, without reading the others. SAMPLE: spread over the whole table, the same rows for the same seed. Of o: cols and version count */
int vu_peek(const char *path, int which, uint64_t n, uint64_t seed, const VuReadOpt *o, VuBatch *out, char *err, size_t errlen);
/* rows, sizes, segments, columns, nulls, extension records, waiting changes as JSON. deep = 1: the table is read whole for the smallest and largest value of every column */
int vu_stats(const char *path, int deep, WJBuf *out, char *err, size_t errlen);

/* a batch with the columns and types of another schema, by name and in its order. A column that is missing becomes nulls when it may.
 * on_bad: VU_BAD_FAIL, or VU_BAD_SKIP: rows with a value that does not fit are taken out, their places in the batch go to *bad (free it; may be NULL) */
int vu_coerce(VuBatch *b, const VuSchema *to, int extra, int on_bad, uint64_t **bad, uint64_t *nbad, char *err, size_t errlen);

typedef struct { int ok; uint32_t errors, warnings; uint64_t rows, bad_rows; WJBuf json; } VuReport;      /* json: [{"level","what","column","detail"}] */
void vu_report_free(VuReport *r);
/* every checksum and every value, then the columns against expected (or NULL). -> VU_OK when it could be judged; the verdict is in out->ok */
int vu_validate(const char *path, const VuSchema *expected, const VuLimits *lim, VuReport *out, char *err, size_t errlen);

/* ================================================================ 3. writing */

enum { VU_CREATE, VU_REPLACE, VU_APPEND, VU_UPSERT };                 /* CREATE: the name must be free; that is decided at the end, by the file system */
/* a file that appears under its name at once, or not at all: write the file s->tmp, then commit */
typedef struct { char *path, *tmp; } VuStage;
int vu_stage_open(const char *path, VuStage *s, char *err, size_t errlen);
/* mode: VU_CREATE or VU_REPLACE. if_match: an ETag (part 5) the file must still have, or NULL. commit and abort both free the stage */
int vu_stage_commit(VuStage *s, int mode, const char *if_match, char *err, size_t errlen);
void vu_stage_abort(VuStage *s);

typedef struct {
    int mode;                                   /* VU_CREATE .. */
    const char *key;                            /* VU_UPSERT: the key column */
    const W5Write *w;                           /* or NULL */
    const char *if_match;                       /* VU_REPLACE: an ETag */
    const struct VuMask *masks; uint32_t nmasks;
} VuWriteOpt;
typedef struct VuWriter VuWriter;
int vu_writer_open(const char *path, const VuWriteOpt *o, VuWriter **out, char *err, size_t errlen);
int vu_writer_push(VuWriter *w, const VuBatch *b, char *err, size_t errlen);
/* CREATE and REPLACE: nothing is seen before finish. APPEND and UPSERT: rows go out in batches, and what is out stays, also after abort */
int vu_writer_finish(VuWriter *w, VuMetrics *m, char *err, size_t errlen);       /* frees w, also on failure; m may be NULL */
void vu_writer_abort(VuWriter *w);

/* the rows of several files, in this order, into one; the first file says what the columns are: one that a later file lacks becomes nulls there, one that only a later file has is an error. One file: a copy with other options, columns or rows */
int vu_merge(const char *const *srcs, uint32_t n, const char *dst, const VuReadOpt *ro, const VuWriteOpt *wo, VuMetrics *m, char *err, size_t errlen);
/* one file into prefix-00000.vcol, ... of at most part_rows rows -> *parts of them. When it fails, the parts it made are removed */
int vu_split(const char *src, const char *prefix, uint64_t part_rows, const VuReadOpt *ro, const W5Write *w, uint32_t *parts, char *err, size_t errlen);
/* which files to merge: neighbours are put together up to target bytes; group[k] is the group of file k -> number of groups. A group of one file needs no work */
uint32_t vu_pack_plan(const uint64_t *sizes, uint32_t n, uint64_t target, uint32_t *group);
/* folds the waiting changes in when there are at least min_changes, or when they take min_share of the file (0: that test is off) -> 1: done, 0: not needed, < 0 */
int vu_compact_if(const char *path, uint64_t min_changes, double min_share, const W5Write *w, char *err, size_t errlen);

int vu_copy(const char *src, const char *dst, int mode, char *err, size_t errlen);        /* byte for byte. VU_CREATE or VU_REPLACE; dst appears whole. Its programs and rights (NAME.qvcol), summaries and pages (NAME.dvcol) go along; when dst has some already: VU_E_EXISTS, and nothing is copied. vu_move too */
int vu_move(const char *src, const char *dst, int mode, char *err, size_t errlen);        /* also from one file system to another */
int vu_touch(const char *path, char *err, size_t errlen);                                 /* sets the time of a file to now */
int vu_remove(const char *path, int missing_ok, char *err, size_t errlen);                /* waits for a writer. Its .lock file stays: others may be waiting on it. Its history (NAME.vcol.hist) goes with it */
int vu_mkdirs(const char *dir, char *err, size_t errlen);

/* ================================================================ 4. checks, capabilities, digests, partitions, listings */

int vu_is_vcol(const char *path);                                     /* by the first bytes: 1, 0, < 0: cannot be read */
int vu_check_ends(const char *path, char *err, size_t errlen);        /* header, footer, lists and their checksums, without the data: is the file complete? */
int vu_digest(const char *path, char hex64[65], uint64_t *size, char *err, size_t errlen);                /* SHA-256 of the file */
int vu_check_digest(const char *path, const char *hex64, char *err, size_t errlen);                       /* VU_E_CORRUPT when it differs */
/* {"append": true, ...}: what the format can do, and which codecs and extras this build has (w5_capabilities) */
void vu_capabilities_json(WJBuf *out);
int vu_supports(const char *what);                                    /* a key of that object -> 1, 0; not known: 0 */

typedef struct { char *key, *val; } VuPart;                           /* val NULL: a null value (__HIVE_DEFAULT_PARTITION__) */
void vu_part_path(const VuPart *p, uint32_t n, WJBuf *out);           /* "dt=2026-12-23/region=us", odd bytes as %XX; a zero byte follows that out->n does not count */
uint32_t vu_part_parse(const char *path, VuPart **out);               /* the key=value folders of a path -> how many */
void vu_part_free(VuPart *p, uint32_t n);
int vu_match(const char *pattern, const char *path);                  /* * ? [a-z] within a name, ** over folders */
typedef struct { char *path; uint64_t size; int64_t mtime_ms; } VuFile;
/* the files below dir whose path from dir matches (NULL: all that end in .vcol), sorted. Links to folders are not followed; names that start with a dot or "_" are left out */
int vu_list(const char *dir, const char *pattern, VuFile **out, uint32_t *n, char *err, size_t errlen);
void vu_files_free(VuFile *f, uint32_t n);
/* keeps the files whose folders pass all tests on partition keys; a file without the key stays -> how many are left */
uint32_t vu_prune(VuFile *f, uint32_t n, const VuTest *tests, uint32_t ntests);

/* ================================================================ 5. together: locks, ETags, leases, datasets */

/* the writers' lock of the library (path.lock), for changes made from outside it. The w5_ functions that change a file take it themselves: do not call them while holding it */
int vu_lock(const char *path, uint32_t wait_ms, W5Lock *l, char *err, size_t errlen);
void vu_unlock(W5Lock *l);
/* changes whenever the file does. strong = 1: from the content (read whole), else from inode, size and time */
int vu_etag(const char *path, int strong, char out[80], char *err, size_t errlen);

/* a lease: a lock that runs out, for processes that may die or hang. Every new holder gets a higher token; give it to whatever is written, and refuse lower ones there.
 * Leases compare clocks: all machines must agree on the time to well within ttl_ms */
typedef struct { char *path; char owner[33]; uint64_t token; int64_t until_ms; } VuLease;
int vu_lease_take(const char *path, uint32_t ttl_ms, VuLease *l, char *err, size_t errlen);        /* VU_E_BUSY: somebody has it. The state is in path.lease */
int vu_lease_renew(VuLease *l, uint32_t ttl_ms, char *err, size_t errlen);                         /* VU_E_FENCED: lost */
int vu_lease_check(const VuLease *l, char *err, size_t errlen);
void vu_lease_drop(VuLease *l);

/* a dataset: a folder of .vcol files that never change, and dir/_vcol/manifest-N.json, one for every state. A state is there whole or not at all; readers of an old one are not
 * disturbed until vu_ds_vacuum takes it away. The name of a file that was removed must not be used again */
typedef struct { char *path; uint64_t rows, bytes; char sha256[65]; } VuRef;       /* path: from dir, with /. sha256 "": not taken */
typedef struct {
    char *dir; uint64_t snapshot; int64_t time_ms; char *op;
    VuRef *f; uint32_t n;
    char **ids; uint64_t *id_snapshot; uint32_t nids;                  /* the deliveries that are in: the last VU_KEEP_IDS */
} VuDataset;
#define VU_KEEP_IDS 10000
int vu_ds_open(const char *dir, uint64_t snapshot, VuDataset *out, char *err, size_t errlen);      /* 0: the newest; a folder without a state: snapshot 0, no files */
void vu_ds_close(VuDataset *d);
typedef struct {
    const char *const *add; uint32_t nadd;      /* paths from dir of files that are there already */
    const char *const *remove; uint32_t nremove;
    const char *op;                             /* "append", "compact", ... for people */
    const char *batch_id;                       /* a name for this delivery: a second commit with it does nothing */
    uint64_t if_snapshot;                       /* only on top of this state (0: on the newest) */
    int digest;                                 /* 1: with the SHA-256 of the added files */
} VuCommit;
/* a page of the rows of a state (0: the newest): those that pass the tests (all of them, any: one is enough), in the order of `sort`, "name, price desc" (NULL: as the files stand there, nulls last
 * and with desc first), without the first `skip`, at most `most`. out: {"state","rows": of the state,"found": how many pass,"numbers":[..],"data":[{..}]}; a number counts through all files from 0 on */
typedef struct { const char *const *cols; uint32_t ncols; const VuTest *tests; uint32_t ntests; int any; const char *sort; uint64_t skip, most; } VuFind;
int vu_ds_rows(const char *dir, uint64_t snapshot, const VuFind *f, WJBuf *out, char *err, size_t errlen);
/* -> VU_OK, 1: batch_id was in already (*snapshot: since where), VU_E_CONFLICT: a removed file is gone or if_snapshot is not the newest. Added files must have the columns of the others */
int vu_ds_commit(const char *dir, const VuCommit *c, uint64_t *snapshot, char *err, size_t errlen);
/* merges small files of one folder up to target bytes, as one commit -> *merged: files that went into others. They stay on disk until vu_ds_vacuum */
int vu_ds_compact(const char *dir, uint64_t target, const W5Write *w, uint32_t *merged, char *err, size_t errlen);
/* removes states that are not among the newest `keep` and were replaced more than min_age_ms ago (choose it longer than any reader runs), the files only they had, and temporary
 * files that old. apply 0: only says what it would do. Files it does not know are counted and never touched. out: {"snapshots","files","temporary","unknown","bytes"} */
int vu_ds_vacuum(const char *dir, uint32_t keep, int64_t min_age_ms, int apply, WJBuf *out, char *err, size_t errlen);

/* ================================================================ 7. memory and transport */

typedef struct { const uint8_t *p; uint64_t n; int copied; } VuMap;
enum { VU_MAP_WILLNEED = 1, VU_MAP_COPY = 2 };                        /* COPY: private memory. A mapped file that somebody cuts short kills the reader (SIGBUS); a copy does not */
int vu_map(const char *path, int flags, VuMap *m, char *err, size_t errlen);       /* for w5r_open_buf and the like */
void vu_unmap(VuMap *m);

typedef struct { uint8_t **block; uint64_t *size; uint32_t n; uint64_t used, block_bytes; } VuArena;      /* memory that goes all at once. Zero it; block_bytes 0: 1 MiB */
void *vu_arena_get(VuArena *a, uint64_t n);                           /* aligned to 64; NULL: no memory */
void vu_arena_reset(VuArena *a);                                      /* keeps the first block */
void vu_arena_free(VuArena *a);

/* sorts ranges of bytes and joins those at most gap apart, up to max bytes each (0: no end) -> how many are left. For storage where a request costs more than bytes */
uint32_t vu_ranges_join(W5Range *r, uint32_t n, uint64_t gap, uint64_t max);
/* reads ranges with as few requests as that gives; out[k] points at range k. The memory is in *keep */
int vu_ranges_read(const W5IO *io, const W5Range *r, uint32_t n, uint64_t gap, uint64_t max, const uint8_t **out, W5Keep *keep, char *err, size_t errlen);
int vu_io_file(const char *path, W5IO *out, char *err, size_t errlen);             /* a local file as a W5IO, for reading */
/* a store with a cache of nblocks blocks in front, for w5r_open_io: a miss reads that block and `ahead` more in one request. Safe for several threads. Closing it closes in.
 * Give in->close to it alone after that */
int vu_io_cached(const W5IO *in, uint32_t block, uint32_t nblocks, uint32_t ahead, W5IO *out, char *err, size_t errlen);

/* frames for pipes and sockets: "VUF1", kind u8, 3 zero bytes, length u64, CRC-32 of the payload, CRC-32 of these 20 bytes; then the payload. All little-endian */
#define VU_FRAME_HEAD 24
enum { VU_FRAME_BATCH = 1, VU_FRAME_JSON = 2, VU_FRAME_ERROR = 3, VU_FRAME_END = 4 };
typedef struct { int kind; const uint8_t *p; uint64_t n; } VuFrame;
void vu_frame_put(WJBuf *out, int kind, const void *p, uint64_t n);
/* -> bytes used, 0: more bytes are needed, < 0: VU_E_CORRUPT, or VU_E_LIMIT when the frame is longer than max (0: 1 GiB) */
int64_t vu_frame_get(const uint8_t *p, uint64_t n, uint64_t max, VuFrame *f);
int vu_batch_frame(const VuBatch *b, int level, WJBuf *out, char *err, size_t errlen);       /* a batch as one frame: its payload is a complete .vcol image */
int vu_frame_batch(const VuFrame *f, VuBatch *out, char *err, size_t errlen);

/* ================================================================ 8c. safe files, from anyone (SPEC-SAFE.md) */

typedef struct W5SafeOpt {
    const char *const *keys; uint32_t nkeys;    /* public key files that are trusted: one of them must have signed the file; 0: a signature is not asked for */
    const char *sig_path;                       /* a detached signature; NULL: the block inside the file (w5_sign_inside), else path + ".sig" */
    const VuSchema *schema;                     /* the columns and types the file must have, in any order; NULL: any */
    VuLimits limits;                            /* 0 fields: 4 GiB of file, 65,536 columns, rows and values as many as fit */
    int parts;                                  /* 1: a file with vcol.hashes is not read whole: its description is checked now, every group of chunks when it is read.
                                                 * Its size has no limit then. A file without the record is checked whole as always */
    int no_nan;                                 /* 1: NaN and infinities are refused */
    const uint8_t *secret;                      /* 32 bytes: the file is encrypted with them (w5_seal); NULL: it is not */
    const char *file; uint64_t min_version;     /* with keys, and a signature inside: the signed name, and the lowest signed version (0: any). An old file sent again is refused */
    char *attributes;                           /* out, room for 4097 bytes, or NULL: the signed lines "name=value" */
    /* a seal (utils/seal/seal.h): files NAME.pub, or NAME.key. One of them must have sealed the file, and what others of them say to have sealed must be right */
    const char *const *seal_keys; uint32_t nseal_keys;
    const char *seal_password;                  /* the password it was sealed with; with private keys that have one, theirs. NULL: none */
    int need_seal;                              /* a file without a seal is refused, also without keys. Then nobody has proven it */
    uint64_t min_seal;                          /* the lowest number that is taken; only with keys or a password */
    char *sealed_by;                            /* NULL, or 65 bytes: fingerprint or "password" of who has proven it, "" */
    const char *seal_set;                       /* the lookup file (*.ptn.lku) of a sealed set: the file has to be one of those that were sealed with it. NULL: it has a proof of its own */
    int trust_sealed;                           /* 1: WHO SEALED IT IS TRUSTED WITH WHAT IS IN IT. Then a file that is no safe file is taken as well, if one of the keys or the password has sealed
                                                 * it: any table, one with changes, a table of a database or an archive (path: as vdb_address makes it). The reader in Rust proves the seal, compares every
                                                 * byte with it and decrypts what is hidden; but the bytes are decoded by the readers in C, which nobody has judged them for. 0: such files are
                                                 * refused, for a key says who made a file, not that it does no harm */
} W5SafeOpt;
/* reads the file into private memory, checks every byte and value of it there, and gives a table of that copy: what was checked is what is read, whatever happens to the
 * file. fp: the fingerprint of the key that signed it, or "" */
W5Many *w5set_open_safe(const char *path, const W5SafeOpt *o, char fp[65], char *err, size_t errlen);
W5Many *w5set_open_safe_buf(uint8_t *b, uint64_t len, const W5SafeOpt *o, char *err, size_t errlen);      /* b: malloc'ed, freed with the table or on error. No signature */

/* FILES THAT ARE NOT IN THE SAFE CLASS: compressed ones, tables with old versions, documents, archives. The reader in Rust does not know what is packed, so it refuses them. When a program is named
 * here, w5set_open_safe has that one unpack them: a process of its own that sees nothing but the bytes of the file and can do nothing but send bytes back (safe/box.c; Linux on x86-64 and ARM64, macOS, FreeBSD, OpenBSD,
 * elsewhere they are refused as before). What comes back for a table is a safe file, which the reader in Rust judges like any other; labels are texts in it, and documents, nested tables, trees,
 * graphs, state machines and code their JSON. A clip comes as two columns,
 * NAME.video and NAME.audio. It is held in memory (max_file_bytes: of what comes out). A seal is checked first, and so are a signature (keys) and a secret: such a file is held in memory for
 * that by the reader in Rust. A database whose last commits are still in NAME.wal is refused: it has to be closed where it was made.
 * path: the program vcol of the same version; NULL: the one that VCOL_BOX in the environment names, or none. For all threads. The program vcol names itself */
void vcol_box_program(const char *path);
int vcol_box_serve(void);                       /* what that program does then: for main(), when it is started as "vcol __box" */
/* the tables of a file from somebody else, with the checks of w5set_open_safe; of a file that is one table: one without a name. columns 0: not known. w5set_open_safe opens vdb_address(path,
 * database, name). -> VU_OK or VU_E_ */
typedef struct { char *database, *name; uint64_t rows, columns; } W5SafeTable;
int w5_safe_tables(const char *path, const W5SafeOpt *o, W5SafeTable **out, uint32_t *n, char *err, size_t errlen);
void w5_safe_tables_free(W5SafeTable *t, uint32_t n);

/* The reader in Rust, _safe/ (libvcol_safe_ffi.a): w5set_open_safe always has it check a file first; no C code looks at a byte that it did not accept. There is no
 * way around it: a library that was compiled without it (VCOL_SAFE_RUST not defined) refuses every file here. ffi/src/lib.rs declares the same by hand */
typedef void (*VcolSafeHasher)(int tag, const uint8_t *p, size_t n, uint8_t out[32]);                         /* SHA-256, of the byte tag before p unless it is negative; NULL: that of the reader */
typedef uint32_t (*VcolSafeCrc)(uint32_t start, const uint8_t *p, size_t n);
typedef struct {
    uint64_t max_file_bytes, max_rows, max_columns, max_decoded, no_nan;                                     /* 0: the default */
    const uint8_t *keys; uint64_t nkeys;                                                                    /* 32 bytes each */
    const uint8_t *sig; uint64_t sig_len;                                                                   /* the text of a detached signature */
    const uint8_t *secret;                                                                                   /* 32 bytes: the file is encrypted */
    const char *file; uint64_t version;                                                                      /* the name and the lowest version (plus one) that must be signed */
    VcolSafeHasher hasher;
    VcolSafeCrc crc;                            /* a faster CRC-32 than the one of the reader, which tries it against its own before it uses it; goes on from start */
    const char *const *seal_keys; uint64_t nseal_keys;                                                      /* the texts of key files (vcol-key 1), who may have sealed it; private ones also open .vcolx version 2 */
    const uint8_t *seal_password; uint64_t seal_password_len;                                               /* of the seal, or with private keys theirs */
    uint64_t need_seal, min_seal;
    const char *seal_set;                       /* path of a lookup file */
    uint64_t trust_sealed;                      /* for vcol_safe_parts_open */
    uint64_t hold;                              /* the same: a file of any kind, decrypted, signature and seal proven, held in memory and NOT JUDGED: for the locked process of safe/box.c alone */
} VcolSafeOpt;
typedef struct { uint64_t image, nattributes; char key[72]; uint8_t attributes[4096];
                 uint64_t seal; int64_t seal_time; uint8_t seal_id[16]; char seal_by[72];
                 uint64_t kind, judged; } VcolSafeFound;       /* kind: 0 a safe file; 1 a table, 2 one with changes, 3 a database, of which only the seal is right. image: its length without a signature block and a seal. seal: its number, 0: none */
typedef struct VcolSafeParts VcolSafeParts;
int vcol_safe_check(const uint8_t *p, size_t n, const VcolSafeOpt *o, VcolSafeFound *found, char *err, size_t errlen);     /* 0: every byte and value is right */
int64_t vcol_safe_unseal(const uint8_t *p, size_t n, const uint8_t *secret, uint8_t *out, char *err, size_t errlen);       /* decrypts into n bytes of room -> length, or -1 */
int64_t vcol_safe_unseal_with(const uint8_t *p, size_t n, const VcolSafeOpt *o, uint8_t *out, char *err, size_t errlen);    /* the same for version 2, with the keys in o */
int64_t vcol_safe_reveal(const uint8_t *p, size_t n, const VcolSafeOpt *o, uint8_t *out, VcolSafeFound *found, char *err, size_t errlen);      /* vcol_safe_check for a hidden structure: the readable image into n bytes of room -> length, or -1 */
VcolSafeParts *vcol_safe_parts_open(const char *path, const VcolSafeOpt *o, VcolSafeFound *found, char *err, size_t errlen);
int vcol_safe_parts_read(const VcolSafeParts *f, void *out, size_t n, uint64_t off, char *err, size_t errlen);             /* checked bytes of the image */
void vcol_safe_parts_close(VcolSafeParts *f);
int vcol_safe_programs(const uint8_t *p, size_t n, uint8_t digest[32], char *err, size_t errlen);                           /* a whole .qvcol, every byte. 0: right, and the digest that stands for all of it. C code reads it only then */
int vcol_safe_dataset(const uint8_t *p, size_t n, uint8_t digest[32], char *err, size_t errlen);                            /* the same for a .dvcol. 1: right too, but a newer release has written it: only for reading */
typedef struct { uint8_t of[64], last[32]; uint64_t blocks, records, next, end; int off, whole; } VcolSafeLog;
int vcol_safe_filelog(const uint8_t *p, size_t n, VcolSafeLog *out, char *err, size_t errlen);                              /* a NAME.vcol.log: the good blocks at its beginning. -1: its header is wrong */
int vcol_safe_parts_table(const VcolSafeParts *f, uint64_t k, uint64_t *rows, uint64_t *columns, char *name, size_t room);      /* 0; 1: no more tables; -1: no room. name: database 0x1F table */

/* ================================================================ 8b. masking, personal data, ages */

/* NULL: no value. FIXED: "***". LAST: stars but for the last `keep` characters (values that short become stars whole). HASH: 32 hex digits, the same for the same value and key, so
 * that tables can still be joined; the key is needed because hashes of phone numbers and the like can be guessed. All but NULL make a text column */
enum { VU_MASK_NULL, VU_MASK_FIXED, VU_MASK_LAST, VU_MASK_HASH };
typedef struct VuMask { const char *col; int how; uint32_t keep; const uint8_t *key; uint64_t key_len; } VuMask;
int vu_mask(VuBatch *b, const VuMask *m, uint32_t n, char *err, size_t errlen);          /* a mask for a column that is not there is an error */

enum { VU_PII_NONE, VU_PII_EMAIL, VU_PII_PHONE, VU_PII_CARD, VU_PII_IP, VU_PII_ID, VU_PII_NAME, VU_PII_ADDRESS, VU_PII_BIRTH };
const char *vu_pii_name(int pii);
/* a guess from the name and up to 200 values. It misses things: a help for people who tag columns, not a proof that a column is harmless */
int vu_pii_guess(const W5In *c);
uint32_t vu_schema_tag(VuSchema *s, const VuBatch *b);                /* sets pii of the fields that have none -> how many */

/* files by age: of the rules that fit a file, the one with the highest age is told to fn, which moves, archives or removes it */
typedef struct { const char *pattern; int64_t after_ms; const char *action; } VuRule;
typedef int (*VuRuleFn)(void *ctx, const char *dir, const VuFile *f, const char *action);  /* not 0: stop */
int vu_lifecycle(const char *dir, const VuRule *rules, uint32_t n, int64_t now_ms /* 0: now */, VuRuleFn fn, void *ctx, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
