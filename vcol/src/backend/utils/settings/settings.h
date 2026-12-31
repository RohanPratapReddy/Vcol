/* settings.h: the folder config/ of an installation of Vcol, with settings.json, addon.json, commands.json, allowlist.json, denylist.json and links/ (.dmp/design/install-folder.md).
 *
 *     Vcol/
 *       vcol, LICENSE, NOTICE, README.md
 *       config/
 *         settings.json      settings of the program (_safe/addons/src/settings.rs has the table of them all)
 *         addon.json         libraries and programs that are linked; people may change it (_safe/addons/src/wishes.rs reads and writes it)
 *         commands.json      commands under names of your own, made of several, or frozen
 *         allowlist.json     what Vcol may start: everything else is blocked
 *         denylist.json      what Vcol never starts, also when it stands in allowlist.json
 *         links/             a symbolic link for each of them
 *
 * Which config/ counts, the first that is there:
 *   1. VCOL_CONFIG_DIR
 *   2. config/ beside the program vcol, when settings.json is in it
 *   3. the folder that `vcol setup` has named in the account's folder for settings (the file settings-at there), so that programs in other languages find the same one
 *   4. the account's folder for settings (utils/os/os.h, VOS_CONFIG)
 * A folder of 2 or 3 counts only when it belongs to this account and no other account can write into it; else it is passed over, and `where` says why.
 *
 * What is private stays in the account's folder in every case, closed to all others: Vcol's copies of add-ons and their registry, keys, approvals, the users file. An installation folder may be
 * readable for others; these may not. */
#ifndef VCOL_SETTINGS_H
#define VCOL_SETTINGS_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum { VCOL_SETTINGS_ENV = 1, VCOL_SETTINGS_BESIDE = 2, VCOL_SETTINGS_NAMED = 3, VCOL_SETTINGS_ACCOUNT = 4 };
/* the folder. make: made when it is missing (only that of 4; the others are made by vcol_settings_setup). how: one of the numbers above, may be NULL. out: malloc'ed. 0 or VU_E_ */
int vcol_settings_dir(int make, char **out, int *how, char *err, size_t errlen);
/* JSON {"folder", "how": "VCOL_CONFIG_DIR" | "beside the program" | "named by vcol setup" | "folder of the account", "files": {"settings.json": true, ..}, "passed over": [{"folder", "why"}],
 * "private": the account's folder}. out: malloc'ed */
int vcol_settings_where(char **out, char *err, size_t errlen);
/* makes FOLDER/config with the five files and links/, where they are missing; a file that is there is never written over. folder NULL: that of this program. Names it for other programs of this
 * account (3 above) unless it is the account's folder itself. out: malloc'ed JSON {"folder", "made": [names], "kept": [names], "named": true|false} */
int vcol_settings_setup(const char *folder, char **out, char *err, size_t errlen);
/* settings.json (.dmp/design/settings.md). The programs vcol, vcol-query, vcol-ver and the service of vcol app read it when they start; the library in other programs does so only when they call
 * vcol_settings_start, so that a file of this account never changes what a program of somebody else does. Then everything in the library that has a setting asks for it. A variable of the system goes
 * before the file, and what a caller says before both. start: 0 or VU_E_: the file cannot be understood, and then nobody knows what is switched off in it */
int vcol_settings_start(char *err, size_t errlen);
int vcol_settings_loaded(void);
int vcol_settings_fresh(void);                                            /* for programs that stay: reads the file again when it was changed (1). One that is damaged changes nothing */
const char *vcol_setting(const char *key);                               /* as a text; NULL: the default counts */
const char *vcol_setting_var(const char *name);                          /* a variable, else what the file says instead of it */
int64_t vcol_setting_num(const char *key, int64_t none);
int vcol_setting_on(const char *key, int none);
int vcol_settings_put(int what, uint32_t n, const char *const *w, int *changed, char *err, size_t errlen);      /* as vcol_settings_change (utils/addons/addons.h), and it counts at once */
int vcol_settings_json(const char *only, char **out, char *err, size_t errlen);      /* JSON of vcol_settings_show, for vcol_addon_free */
/* is this part switched on ("utilities.git": git)? 0 or VU_E_PERM */
int vcol_utility(const char *part, char *err, size_t errlen);
/* May Vcol start this now (allowlist.json, denylist.json; _safe/addons/src/lists.rs has the names)? Everything that starts a program asks first. program: its file, NULL when it is not known. 0 or VU_E_ */
int vcol_may_start(const char *name, const char *program, char *err, size_t errlen);
/* vcol lists: what as in vcol_lists_change (utils/addons/addons.h) */
int vcol_settings_list(int what, const char *name, const char *note, int *changed, char *err, size_t errlen);
int vcol_settings_lists(char **out, char *err, size_t errlen);           /* JSON of vcol_lists_show, for vcol_addon_free */

/* commands.json (.dmp/design/commands.md; the translator is _safe/addons/src/commands.rs). Only programs in which people type commands use it: vcol and vcol-query. The library in other programs does not
 * read it. start: reads it, and from then on holds the commands of databases to it (vdb_gate_set). 0 or VU_E_: the file cannot be understood, and then the program should run nothing that could be frozen. */
enum { VCMD_VCOL, VCMD_SQL, VCMD_DOC, VCMD_KEY, VCMD_FS, VCMD_DATASET, VCMD_VER, VCMD_ARCHIVE, VCMD_USES };
int vcol_commands_start(char *err, size_t errlen);
int vcol_command_step(int on);                                           /* what this thread runs now is a step of an entry. -> what it was before */
int vcol_command_may(int use, uint32_t n, const char *const *w, int *ask, char *err, size_t errlen);      /* 0 or VU_E_PERM. ask: 1: a question comes first */
int vcol_command_is(int use, const char *word, size_t n);                /* 1: a command of somebody's own */
/* what its words mean: JSON {"ask", "keep_going", "yes", "note", "steps": [[words], ..]}, for vcol_addon_free. NULL: it is none */
int vcol_command_plan(int use, uint32_t n, const char *const *w, char **out, char *err, size_t errlen);
/* what: 1 freeze, 2 unfreeze, 3 add, 4 remove, 5 ask, 6 unask, 7 allow, 8 unallow, 9 defaultallow, 10 defaultdeny, 11 reset. known: a line for each use, "fs make ls .." */
int vcol_command_set(int what, const char *use, const char *name, const char *note, const char *run, int keep_going, const char *known, int *changed, char *err, size_t errlen);
int vcol_command_list(const char *known, char **out, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
