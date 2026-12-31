/* settings.h: the folder config/ of an installation of Vcol, with settings.json, addon.json, commands.json, allowlist.json, denylist.json and links/ (.dmp/design/install-folder.md).
 *
 *     Vcol/
 *       vcol, LICENSE, NOTICE, README.md
 *       config/
 *         settings.json      settings of the program
 *         addon.json         libraries and programs that are linked; people may change it (_safe/addons/src/wishes.rs reads and writes it)
 *         commands.json      short commands of the user's own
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
/* May Vcol start this now (allowlist.json, denylist.json; _safe/addons/src/lists.rs has the names)? Everything that starts a program asks first. program: its file, NULL when it is not known. 0 or VU_E_ */
int vcol_may_start(const char *name, const char *program, char *err, size_t errlen);
/* vcol lists: what as in vcol_lists_change (utils/addons/addons.h) */
int vcol_settings_list(int what, const char *name, const char *note, int *changed, char *err, size_t errlen);
int vcol_settings_lists(char **out, char *err, size_t errlen);           /* JSON of vcol_lists_show, for vcol_addon_free */

#ifdef __cplusplus
}
#endif
#endif
