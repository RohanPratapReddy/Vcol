# Datasets: `utils/dataset/dataset.h`

Folders as tables, and `.dvcol`.

> **Status:** draft for version 0.0.0. The declarations are taken from the headers of this version; the comments beside them are part of the headers.

## Questions

Header: `utils/dataset/dataset.h`. Link with `libvcol`.
```c
int vcol_dataset(const char *path, const char *ask, WJBuf *out, char *err, size_t errlen);
/* the same over a file that is open already, with the rights of its handle. guard 2: nothing may be changed */
int vcol_dataset_at(struct Vdb *d, int guard, const char *ask, WJBuf *out, char *err, size_t errlen);
```

`path` is the data file `NAME.vcol`; the pages are in `NAME.dvcol`. `ask` is a JSON object:

| `do` | Options | What it does |
|---|---|---|
| `list` | `[check]` | All objects. With `check` also what is wrong with them |
| `get` | `number` | One object with its text |
| `save` | `revision objects` | New or changed objects, all or nothing. `number` 0 makes a new one |
| `drop` | `revision numbers [anyway]` | Removes objects. Refused when others name them, unless `anyway` |
| `uses` | `number` | Who names an object |
| `rename` | `revision number to`, or `table to`, or `table column to` | Another name, also in everything that names it |
| `run` | `page block [choices inputs marks start count]`, or `sheet` | The data of a block or sheet |

## Answers

| `do` | Answer |
|---|---|
| `list` | `{"revision","next","writable","objects":[{"number","kind","name","table"}],"missing":[..]}` |
| `get` | `{"revision","number","kind","name","table","text":{..}}` |
| `save` | `{"revision","numbers","reported":[..]}` |
| `drop` | `{"revision"}` |
| `uses` | `{"revision","uses":[{"number","kind","name"}]}` |
| `rename` | `{"revision","changed":[{"number","kind","name","formula"}]}` |
| `run` | `{"revision","block","kind","answer","part","not_reached":[{"choice","why"}]}` |

- `missing` names tables and columns that the data no longer has, and what they seem to be called now.
- `not_reached` lists choices that no link between tables leads to. They did not count for this block, and whoever shows it has to say so.
- Of a page, blocks about tables that may not be read have the kind `hidden`.

What the objects contain stands under [`.dvcol`](../../formats/dvcol.md).

### Folders of files as one table

A folder with a list of its files, to which many programs can add files at the same time. Header: `utils/utils.h`.

```c
/* a dataset: a folder of .vcol files that never change, and dir/_vcol/manifest-N.json, one for every
 * state. A state is there whole or not at all; readers of an old one are not disturbed until vu_ds_vacuum
 * takes it away. The name of a file that was removed must not be used again - path: from dir, with /.
 * sha256 "": not taken */
typedef struct { char *path; uint64_t rows, bytes; char sha256[65]; } VuRef;

typedef struct {
    char *dir; uint64_t snapshot; int64_t time_ms; char *op;
    VuRef *f; uint32_t n;
    /* the deliveries that are in: the last VU_KEEP_IDS */
    char **ids; uint64_t *id_snapshot; uint32_t nids;
} VuDataset;

#define VU_KEEP_IDS 10000

/* 0: the newest; a folder without a state: snapshot 0, no files */
int vu_ds_open(const char *dir, uint64_t snapshot, VuDataset *out, char *err, size_t errlen);

void vu_ds_close(VuDataset *d);

typedef struct {
    const char *const *add; uint32_t nadd;      /* paths from dir of files that are there already */
    const char *const *remove; uint32_t nremove;
    const char *op;                             /* "append", "compact", ... for people */
    /* a name for this delivery: a second commit with it does nothing */
    const char *batch_id;
    uint64_t if_snapshot;                       /* only on top of this state (0: on the newest) */
    int digest;                                 /* 1: with the SHA-256 of the added files */
} VuCommit;

/* -> VU_OK, 1: batch_id was in already (*snapshot: since where), VU_E_CONFLICT: a removed file is gone or
 * if_snapshot is not the newest. Added files must have the columns of the others */
int vu_ds_commit(const char *dir, const VuCommit *c, uint64_t *snapshot, char *err, size_t errlen);

/* merges small files of one folder up to target bytes, as one commit -> *merged: files that went into
 * others. They stay on disk until vu_ds_vacuum */
int vu_ds_compact(const char *dir, uint64_t target, const W5Write *w, uint32_t *merged, char *err,
    size_t errlen);

/* removes states that are not among the newest `keep` and were replaced more than min_age_ms ago (choose
 * it longer than any reader runs), the files only they had, and temporary files that old. apply 0: only
 * says what it would do. Files it does not know are counted and never touched. out:
 * {"snapshots","files","temporary","unknown","bytes"} */
int vu_ds_vacuum(const char *dir, uint32_t keep, int64_t min_age_ms, int apply, WJBuf *out, char *err,
    size_t errlen);
```

## Errors

The function returns 0 or a code of [`VU_E_`](../errors.md).

- `revision` is the state that the caller looked at. When somebody was faster, the answer is `VU_E_CONFLICT` and nothing is written: read again, then change again.
- A file that was made for other data is only written with `"belongs": true`.
- Nothing in a `.dvcol` runs by itself, and nothing in it opens a file.

---

[Back to the overview](README.md)
