/* addons.h: add-ons, which users bring along to read what Vcol has no decoder for (.dmp/design/addons.md).
 *
 * An add-on is a program of its own, in any language, behind one wrapper with a command line. Everything that knows add-ons is the port in Rust (_safe/addons): the list of them, their conditions, the
 * table that translates operations into their commands, starting them and testing what they answer. This header declares its functions for C by hand; _safe/addons/src/ffi.rs has the other side:
 * change both together. In C there are only
 *     addons.c    where the list lies, and what the port needs from this program
 *     media.c     from the functions for pictures, films, sounds, tags and networks to the port (part of db/exec)
 *     kernels.c   the loops over pictures and samples, for each kind of processor, on several threads
 *     launch.c    the launcher: the program vcol, started anew, sets the locks and becomes the add-on
 *     ../cmd/addon.c      the command vcol addon
 * Nothing here ships, looks for or loads an add-on: only the owner of the account switches one on. */
#ifndef VCOL_ADDONS_H
#define VCOL_ADDONS_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* the operations; the numbers are those of _safe/addons/src/words.rs */
enum { VCOL_ADDON_FRAMES = 1, VCOL_ADDON_PICTURE = 2, VCOL_ADDON_SAMPLES = 3, VCOL_ADDON_TAGS = 4, VCOL_ADDON_DETECT = 5 };
/* who asks */
enum { VCOL_ADDON_CLI = 1, VCOL_ADDON_PROGRAM = 2, VCOL_ADDON_SERVER = 4 };
/* why not. 0: fine */
enum { VCOL_ADDON_NOBODY = 1, VCOL_ADDON_NOT_ALLOWED, VCOL_ADDON_UNSUPPORTED, VCOL_ADDON_DAMAGED, VCOL_ADDON_TOO_LARGE, VCOL_ADDON_BROKEN, VCOL_ADDON_INVALID, VCOL_ADDON_IO };

typedef struct {
    const char *folder, *launcher;              /* where the list and the copies lie; the program vcol */
    uint32_t asker;
    void (*quiet)(int fd);                      /* a closed pipe must not end the program by a signal: called by each thread that writes, with the pipe (-1: unknown) */
    int (*ask)(const char *name, const char *operation);      /* for add-ons with ask=yes. 1: yes. NULL: nobody can be asked */
    void (*log)(const char *text);
    const char *settings;                       /* the folder of addon.json (utils/settings/settings.h); NULL: none, the registry alone counts */
} VcolAddonSetup;
/* 0 and NULL: not known */
typedef struct {
    uint32_t operation, background; const char *codec;
    const uint8_t *config; uint64_t config_len;                      /* what the container has for the decoder */
    uint32_t width, height, want_width, want_height;
    double length, from, to, step; uint64_t count;                   /* seconds. length: of the whole film or sound */
    uint32_t rate, channels;
    const char *account, *path; int64_t now; int32_t offset;         /* seconds since 1970, and minutes that the time here is ahead of UTC */
    uint32_t asker;                                                  /* 0: the one of the setup */
    uint32_t threads;                                                /* for one process of it. 0: as many as there are processors */
} VcolAddonAsk;
typedef struct {
    uint32_t kind;                              /* 1 picture, 2 samples, 3 JSON */
    uint32_t width, height, channels, bits, rate;                    /* bits that count: 8, 10, 12 or 16 of a picture, 16 or 32 of a sample. Above 8 a number has two bytes, with 32 four, the lower ones first */
    uint32_t planes, matrix, full;                                   /* planes 0: grey, or red, green, blue, place by place. 1: Yuv, with 2 the colour planes are half as wide, with 4 half as high. matrix: 1 BT.601, 2 BT.709, 3 BT.2020 */
    uint32_t real;                                                   /* samples: 1 floating point */
    double time;
    const uint8_t *data; uint64_t len;          /* until the next call for the same request */
} VcolAddonAnswer;
typedef struct VcolAddon VcolAddon;

/* ---- the port, in Rust */
int vcol_addon_setup(const VcolAddonSetup *s, char *err, size_t errlen);
int vcol_addon_here(uint32_t operation, const char *codec);          /* 1: one that is switched on answers this. Its conditions are not asked yet */
VcolAddon *vcol_addon_open(const VcolAddonAsk *a, int *why, char *err, size_t errlen);
/* what a request would get, without starting anything: wants as below, and how many processes may work on parts of it at the same time. 0, or why nobody answers */
int vcol_addon_plan(const VcolAddonAsk *a, int *wants, uint32_t *processes, char *err, size_t errlen);
int vcol_addon_wants(VcolAddon *s);                                  /* 0 packets with their times, 1 packets for a command, 2 the whole file */
int vcol_addon_packet(VcolAddon *s, double time, int key, int show, const uint8_t *p, uint64_t n, char *err, size_t errlen);
int vcol_addon_file(VcolAddon *s, const uint8_t *p, uint64_t n, char *err, size_t errlen);
int vcol_addon_search(VcolAddon *s, const uint8_t *model, uint64_t n, const uint8_t *rgb, uint32_t w, uint32_t h, char *err, size_t errlen);
int vcol_addon_finish(VcolAddon *s, char *err, size_t errlen);
int vcol_addon_next(VcolAddon *s, int wait, VcolAddonAnswer *out, int *why, char *err, size_t errlen);      /* 1 an answer, 0 none (with wait: none any more), -1 */
void vcol_addon_close(VcolAddon *s);
void vcol_addon_end(void);
void *vcol_addon_look(const char *path, const char *with, const char *conditions, int64_t now, char **out, int *why, char *err, size_t errlen);
int vcol_addon_accept(void *look, int yes, int second, char *err, size_t errlen);       /* uses it up, whatever it returns */
int vcol_addon_tell(int what, const char *name, char **out, char *err, size_t errlen);      /* 1 list, 2 table, 3 test again, 4 functions by add-on, 5 functions one per row, 6 what the host of a library found (look): JSON */
int vcol_addon_change(int what, const char *name, const char *conditions, int *wider, char *err, size_t errlen);      /* 1 on, 2 off, 3 remove, 4 set, 5 would it be wider */
int vcol_addon_show(const VcolAddonAsk *a, char **out, char *err, size_t errlen);
void vcol_addon_free(char *s);

/* ---- addons.c. Has to be called before the functions above; again and again is fine. 0, or why not */
int vcol_addons_ready(char *err, size_t errlen);
void vcol_addons_program(uint32_t asker, const char *launcher /* NULL: as vcol_box_program */, int (*ask)(const char *name, const char *operation));
int vcol_addons_code(int why);
/* addon.json (_safe/addons/src/wishes.rs) and addon.dat (secrets.rs). sync: what 1 the plan of `vcol addon sync` as JSON in out, 2 the link of name anew, 3 the registry into addon.json (out: how many),
 * 4 unlink name (also from the registry), 5 confirm name again: a new random number and hash, only after a question, 6 the check of all links and hashes, at the start of `vcol app`
 * (out: [{"name", "why"}], changes nothing), 7 where the key of addon.dat lies (out: words). program and program_set need vcol_addons_ready first: addon.dat lies beside the registry. program: state 0 not in it, 1 on (out: its path), 2 off; use: "viewers" or "versions". program_set: path NULL unlinks; uses: "viewers" or "versions" for a new entry, may be NULL.
 * json_make: addon.json with nothing in it, where there is none; made: 1 when it was made now. All -> 0, or why not; out for vcol_addon_free */
int vcol_addon_sync(int what, const char *name, char **out, char *err, size_t errlen);
int vcol_addon_program(const char *settings, const char *name, const char *use, int *state, char **out, char *err, size_t errlen);
int vcol_addon_program_locks(const char *settings, const char *name, uint32_t *without, char *err, size_t errlen);      /* bits 1 files 2 network 4 programs 8 memory that the owner lets go */
int vcol_addon_program_may(const char *settings, const char *name, const VcolAddonAsk *a, uint32_t *memory, uint32_t *seconds, char *err, size_t errlen);      /* its limits, for formulas: account, now, offset of a. memory in MiB and seconds they allow, 0: nothing said */
int vcol_addon_program_check(int what, const char *name, const char *options, char **out, char *err, size_t errlen);      /* 1 a function of Calc, 2 one ffmpeg filter with options: out for vcol_addon_free */
int vcol_addon_program_set(const char *settings, const char *name, const char *path, const char *uses, char *err, size_t errlen);
/* allowlist.json and denylist.json (_safe/addons/src/lists.rs); the rest of Vcol asks vcol_may_start (utils/settings/settings.h) */
int vcol_lists_may(const char *dir, const char *private_dir, const char *name, const char *program, char *err, size_t errlen);
int vcol_lists_change(const char *dir, const char *private_dir, int what, const char *name, const char *note, int *changed, char *err, size_t errlen);
int vcol_lists_show(const char *dir, const char *private_dir, char **out, char *err, size_t errlen);
int vcol_lists_make(const char *dir, int deny, int *made, char *err, size_t errlen);
/* settings.json (_safe/addons/src/settings.rs); everything else asks through utils/settings/settings.h. text: var 0: a setting, 1: what stands in for a variable; NULL: the default counts.
 * change: what 1 set (w: names and values in turn), 2 back to the default (w: names), 3 add those that are missing, 4 as Vcol came with it, 5 make it when there is none */
typedef struct VcolSettings VcolSettings;
int vcol_settings_open(const char *dir, VcolSettings **out, char *err, size_t errlen);
const char *vcol_settings_text(const VcolSettings *b, int var, const char *name);
int vcol_settings_show(const VcolSettings *b, const char *only, char **out, char *err, size_t errlen);
int vcol_settings_change(const char *dir, int what, uint32_t n, const char *const *w, int *changed, char *err, size_t errlen);
/* commands.json (_safe/addons/src/commands.rs); everything else asks through utils/settings/settings.h */
typedef struct VcolBook VcolBook;
int vcol_commands_open(const char *dir, VcolBook **out, char *err, size_t errlen);
void vcol_commands_close(VcolBook *b);
int vcol_commands_may(const VcolBook *b, int use, uint32_t n, const char *const *w, int own, int *ask, char *err, size_t errlen);
int vcol_commands_text(const VcolBook *b, int use, const uint8_t *text, size_t n, int own, char *err, size_t errlen);
int vcol_commands_holds(const VcolBook *b, int use);
int vcol_commands_plan(const VcolBook *b, int use, uint32_t n, const char *const *w, char **out, char *err, size_t errlen);
int vcol_commands_is(const VcolBook *b, int use, const char *word, size_t n);
int vcol_commands_show(const VcolBook *b, const char *known, char **out, char *err, size_t errlen);
int vcol_commands_change(const char *dir, int what, const char *use, const char *name, const char *note, const char *run, int keep_going, const char *known, int *changed, char *err, size_t errlen);
int vcol_commands_make(const char *dir, int *made, char *err, size_t errlen);
int vcol_addon_json_make(const char *settings, int *made, char *err, size_t errlen);                                       /* one of the numbers above -> VU_E_ */
void vcol_addons_clock(int64_t *now, int32_t *offset);

/* ---- functions of add-ons in formulas and SQL (_safe/addons/src/functions.rs, columns.rs). tell(4, name or NULL): their catalogue as JSON.
 * fn_find: full as SHOP.PRICE; of a only account, path, now, offset, asker, background count. NULL with why: missing (NOBODY), not allowed, broken: the formula or query is then refused.
 * fn_call: cols columns of rows rows each, in the layout of columns.rs; more 1: pieces of a function of kind all or list follow, *out is then NULL.
 * *out: u16 columns, the columns, u32 errors, each u32 row, u32 length, text. It stays until the next call with f. 0, or why not */
typedef struct {
    uint32_t kind, result, result_inner, result_blank, same, need, most, inputs;      /* kind 1 row, 2 all, 3 list; most UINT32_MAX: the last input repeats */
    uint8_t types[128];                                                              /* (kind, inner) of each input: 1 number 2 whole 3 decimal 4 text 5 yesno 6 date 7 time 8 bytes 9 list */
    uint8_t flags[64];                                                               /* 1 optional, 2 blanks are passed */
} VcolAddonFnInfo;
typedef struct VcolAddonFn VcolAddonFn;
VcolAddonFn *vcol_addon_fn_find(const char *full, const VcolAddonAsk *a, VcolAddonFnInfo *info, int *why, char *err, size_t errlen);
const char *vcol_addon_fn_default(VcolAddonFn *f, uint32_t input);
int vcol_addon_fn_call(VcolAddonFn *f, const uint8_t *p, uint64_t n, uint32_t cols, uint32_t rows, int more, const uint8_t **out, uint64_t *outlen, char *err, size_t errlen);
void vcol_addon_fn_close(VcolAddonFn *f);
/* attach.c: a library in another language laid out as an add-on, for vcol addon add. lang: python javascript typescript java kotlin ruby c cpp rust. words: JSON file or NULL.
 * *stage: give it to add, then vcol_addon_attach_done(*stage) and free(); *with: interpreter or NULL; *addon: NAME-LANG. All three free() */
int vcol_addon_attach(const char *lang, const char *name, const char *from, const char *words, char **stage, char **with, char **addon, char *err, size_t errlen);
void vcol_addon_attach_done(const char *stage);
int vcol_addon_try(const char *full, const char *const *values, uint32_t n, char **out, char *err, size_t errlen);      /* functions.c: one call by hand. *out: JSON, free(); 0 or VU_E_ */
/* ---- media.c. One operation on one file, by the same way as in a query. show: only what the command would be. *out: JSON, free(). 0 or VU_E_ */
int vcol_addons_run(const char *name, const char *operation, const char *file, double from, double to, uint32_t w, uint32_t h, int show, char **out, char *err, size_t errlen);
#ifdef __cplusplus
}
#endif
#endif
