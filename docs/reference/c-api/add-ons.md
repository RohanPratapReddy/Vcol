# Add-ons: `utils/addons/addons.h`

Your own decoders.

> **Status:** draft for version 0.0.0. In development: this part can still change. The declarations are taken from the header.

## Types

An add-on is a program of its own that the owner of the account has switched on. How to write and link one stands in the [guide](../../guides/add-ons.md). Programs use add-ons through queries and [`vcol addon`](../cli/safety.md#vcol-addon); there is no installed header.

### Inside the library: `utils/addons/addons.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
/* the operations; the numbers are those of _safe/addons/src/words.rs */
enum { VCOL_ADDON_FRAMES = 1, VCOL_ADDON_PICTURE = 2, VCOL_ADDON_SAMPLES = 3, VCOL_ADDON_TAGS = 4,
    VCOL_ADDON_DETECT = 5 };

/* who asks */
enum { VCOL_ADDON_CLI = 1, VCOL_ADDON_PROGRAM = 2, VCOL_ADDON_SERVER = 4 };

/* why not. 0: fine */
enum { VCOL_ADDON_NOBODY = 1, VCOL_ADDON_NOT_ALLOWED, VCOL_ADDON_UNSUPPORTED, VCOL_ADDON_DAMAGED,
    VCOL_ADDON_TOO_LARGE, VCOL_ADDON_BROKEN, VCOL_ADDON_INVALID, VCOL_ADDON_IO };

typedef struct {
    const char *folder, *launcher;              /* where the list and the copies lie; the program vcol */
    uint32_t asker;
    /* a closed pipe must not end the program by a signal: called by each thread that writes */
    void (*quiet)(void);
    /* for add-ons with ask=yes. 1: yes. NULL: nobody can be asked */
    int (*ask)(const char *name, const char *operation);
    void (*log)(const char *text);
} VcolAddonSetup;

/* 0 and NULL: not known */
typedef struct {
    uint32_t operation, background; const char *codec;
    /* what the container has for the decoder */
    const uint8_t *config; uint64_t config_len;
    uint32_t width, height, want_width, want_height;
    /* seconds. length: of the whole film or sound */
    double length, from, to, step; uint64_t count;
    uint32_t rate, channels;
    /* seconds since 1970, and minutes that the time here is ahead of UTC */
    const char *account, *path; int64_t now; int32_t offset;
    uint32_t asker;                                                  /* 0: the one of the setup */
    /* for one process of it. 0: as many as there are processors */
    uint32_t threads;
} VcolAddonAsk;

typedef struct {
    uint32_t kind;                              /* 1 picture, 2 samples, 3 JSON */
    /* bits that count: 8, 10, 12 or 16 of a picture, 16 or 32 of a sample. Above 8 a number has two bytes,
     * with 32 four, the lower ones first */
    uint32_t width, height, channels, bits, rate;
    /* planes 0: grey, or red, green, blue, place by place. 1: Yuv, with 2 the colour planes are half as
     * wide, with 4 half as high. matrix: 1 BT.601, 2 BT.709, 3 BT.2020 */
    uint32_t planes, matrix, full;
    uint32_t real;                                                   /* samples: 1 floating point */
    double time;
    const uint8_t *data; uint64_t len;          /* until the next call for the same request */
} VcolAddonAnswer;

typedef struct VcolAddon VcolAddon;
```

## Registering

### Inside the library: `utils/addons/addons.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
int vcol_addon_setup(const VcolAddonSetup *s, char *err, size_t errlen);

/* 1: one that is switched on answers this. Its conditions are not asked yet */
int vcol_addon_here(uint32_t operation, const char *codec);

void *vcol_addon_look(const char *path, const char *with, const char *conditions, int64_t now, char **out,
    int *why, char *err, size_t errlen);

/* uses it up, whatever it returns */
int vcol_addon_accept(void *look, int yes, int second, char *err, size_t errlen);

/* 1 list, 2 table, 3 test again: JSON */
int vcol_addon_tell(int what, const char *name, char **out, char *err, size_t errlen);

/* 1 on, 2 off, 3 remove, 4 set, 5 would it be wider */
int vcol_addon_change(int what, const char *name, const char *conditions, int *wider, char *err, size_t errlen);

int vcol_addons_ready(char *err, size_t errlen);
void vcol_addons_program(uint32_t asker, const char *launcher /* NULL: as vcol_box_program */,
    int (*ask)(const char *name, const char *operation));

/* one of the numbers above -> VU_E_ */
int vcol_addons_code(int why);

void vcol_addons_clock(int64_t *now, int32_t *offset);
```

## Calling

### Inside the library: `utils/addons/addons.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
VcolAddon *vcol_addon_open(const VcolAddonAsk *a, int *why, char *err, size_t errlen);

/* what a request would get, without starting anything: wants as below, and how many processes may work on
 * parts of it at the same time. 0, or why nobody answers */
int vcol_addon_plan(const VcolAddonAsk *a, int *wants, uint32_t *processes, char *err, size_t errlen);

/* 0 packets with their times, 1 packets for a command, 2 the whole file */
int vcol_addon_wants(VcolAddon *s);

int vcol_addon_packet(VcolAddon *s, double time, int key, int show, const uint8_t *p, uint64_t n, char *err,
    size_t errlen);
int vcol_addon_file(VcolAddon *s, const uint8_t *p, uint64_t n, char *err, size_t errlen);
int vcol_addon_search(VcolAddon *s, const uint8_t *model, uint64_t n, const uint8_t *rgb, uint32_t w,
    uint32_t h, char *err, size_t errlen);
int vcol_addon_finish(VcolAddon *s, char *err, size_t errlen);

/* 1 an answer, 0 none (with wait: none any more), -1 */
int vcol_addon_next(VcolAddon *s, int wait, VcolAddonAnswer *out, int *why, char *err, size_t errlen);

void vcol_addon_close(VcolAddon *s);
void vcol_addon_end(void);
int vcol_addon_show(const VcolAddonAsk *a, char **out, char *err, size_t errlen);
void vcol_addon_free(char *s);
int vcol_addons_run(const char *name, const char *operation, const char *file, double from, double to,
    uint32_t w, uint32_t h, int show, char **out, char *err, size_t errlen);
```

## Limits

- An add-on runs in a process of its own, without network, with locks set by the program `vcol` before it starts. On systems where these locks cannot be set, it does not start unless its condition says so.
- It gets the bytes of one picture, film or sound and gives numbers back. What it answers is tested before it is used.
- `count`, `threads` and the size of what comes back are limited by the conditions of the add-on: [`vcol addon set`](../cli/safety.md#vcol-addon).

---

[Back to the overview](README.md)
