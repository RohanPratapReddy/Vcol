# Viewers: `utils/viewers`

Files that are no tables.

> **Status:** outline of a part in development. It is written, but it has never been compiled or tested, and it is in no build.

## Opening

```c
/* one file that is open. One thread at a time */
typedef struct VcolShow VcolShow;

/* options: NULL, or a JSON object. "kind": markdown, text, hex, docx, pdf, data, media (else found out by
 * what is in the file); "program": "none" (never one of the user), "libreoffice", "ffmpeg" (also when Vcol
 * could do it itself; else only when it cannot); "limit_s": how long that may take; "new":true: a file
 * that is not there yet (markdown, text, docx); "as": the encoding of a text or table; "password": of a
 * PDF; "format", "separator", "header", "sheet": as in data/data.h. change 0: only to look at */
int vcol_show_open(const char *path, int change, const char *options, uint64_t n, VcolShow **out, char *err,
    size_t errlen);

/* what was not saved is gone, and the private copy too */
void vcol_show_close(VcolShow *v);

/* which viewer: then ask as in its header */
const char *vcol_show_kind(const VcolShow *v);
```

## Questions

```c
int vcol_show(VcolShow *v, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
```

| `do` | Options | What it does |
|---|---|---|
| `kind` | `path` | What `vcol_show_open` would do. Without a file |
| `programs` | | Which programs of the user are switched on. Without a file |
| `about` | | What is open, and how it came to be shown |
| `save` | `path backup replace links anyway loss limit_s` | Saves, also back into the format of the file |
| all others | | Go to the viewer that shows the file |

## Editors

Markdown, text, bytes and Word files can be changed. Each viewer keeps its changes in memory until `save`, with steps back and forward. PDF files, tables and media can only be looked at.

## Other programs

What Vcol cannot show is opened in another program of the computer. A file that lies in a `.vcol` is copied into a private folder, and what was saved there is brought back.

```c
int vcol_link(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
```

| `do` | Options | What it does |
|---|---|---|
| `apps` | `name` | Programs for a file with this name |
| `open` | `app edit name`, and `path`, or `file column row`, or `archive entry`, or `disk entry` | Opens it |
| `list` | | All copies that are still there |
| `state` | `id` | One of them |
| `take` | `id anyway` | Brings a changed copy back |
| `close` | `id drop` | The copy goes |

No shell is started, and files that would run themselves are never opened.

## LibreOffice and ffmpeg

Vcol does not come with these programs, does not link to them and never downloads them. When the user has installed one and switched it on, Vcol starts it as a process of its own. See the [guide](../../guides/external-programs.md).

```c
/* For the calls of this thread that follow: *stop not 0 ends the program that runs, with all it has
 * started. tell: how far it is, about ten times a second (ffmpeg: milliseconds; total 0: not known). Both
 * NULL: over. Without it Ctrl+C would end only Vcol, and the other program would work on. stop and ctx
 * have to stay until then */
void vcol_external_watch(const volatile int *stop, void (*tell)(void *ctx, uint64_t done, uint64_t total),
    void *ctx);
```

---

[Back to the overview](README.md)
