/* code.h: code in a folder of a file system .vcol, checked, built, tested and run with the compilers and languages that the user has on this computer. Design: .dmp/design/code-tools.md
 *
 * Vcol does not come with any of these programs. Each is off until the user of this account links it with {"do":"on"}, or installs it by the plan of a folder. They run as programs of their own, never by a shell.
 *
 * THE FILE code.yaml in the folder says what the code needs, so that nobody has to install it one by one. code.json with the same content works too, but not both. A key that is not known is a mistake.
 *     format: 1
 *     languages:  {c: {tool: gcc, version: ">=13"}, python: {version: "3.13"}, rust: {}}      "1.92": 1.92 and all below it; ">=13"; "=3.13.2". Always in quotes
 *     libraries:  {python: {file: requirements.txt}, rust: {file: Cargo.toml}, system: [libssl-dev]}      the language's own lists; system: only shown as a command
 *     sources:    {python: {linux-x86_64: {url: "https://..", sha256: "..", bin: bin/python3}}}      for install. A name that is no language: files for the build, found by VCOL_SOURCE_NAME; needs no bin. PLATFORM: linux-, macos- or
 *                                                                                          windows- with x86_64 or arm64, or any
 *     tasks:      {build: {run: [cargo, build], out: [target/debug/app]}, test: {run: [cargo, test], needs: [build], in: sub/folder, network: true}}      run: words, no line for a shell
 *     env:        {RUST_BACKTRACE: "1"}            nothing that decides which program or library is loaded
 *     limits:     {minutes: 10, memory: 4G, processes: 1024}
 *
 * WHAT RUNS IS LOCKED IN (utils/addons/work.c): it can write the private copy of the folder and nothing else, reads the languages and libraries but not the files of the user, and has no network. Where a lock cannot be set nothing
 *   runs, unless `trust` said less:true for this folder: so far always on Windows. No promise that this holds against everything: for code that one really does not trust another computer is right.
 * TRUST. Building the code of somebody is running it. So nothing of a folder runs before `trust`, which holds for this account, this folder, and the files that decide what a build does. When one of them has changed it is asked again.
 * THE COPY. Compilers need real files: CACHE/code/work/ID has them. Nothing goes back into the .vcol by itself: `keep` brings what one names. It is not encrypted; `clean` removes it. A file that a run has changed there and
 *   nobody kept is laid out anew the next time.
 * It needs the program vcol, which sets the locks: vcol_box_program, or VCOL_BOX. */
#ifndef VCOL_CODE_TOOLS_H
#define VCOL_CODE_TOOLS_H
#include "../../../../vcol.h"
#include "../../../../fs/fs.h"
#ifdef __cplusplus
extern "C" {
#endif
#define VCOL_CODE_TEXT (16u << 20)                                    /* so much of what a program says is kept */

/* v: the file system, opened as the user who asks; NULL for the first four. ask: a JSON object -> out: JSON. "do":
 *   tools                              [{"name","on","path","version","site","why"}], as vcol_git has it for one: gcc g++ clang clang++ rust go python node make cmake ninja curl xz. rust has cargo with it, node has npm. why: null, or why a linked one does not start, such as that its file is another one now: `on` again is a new yes
 *   on       name path                 links one; name "all": those that are found, a list as `tools`
 *   off      name
 *   builders | allow user | forbid user      who may build over a server: a list of names. Nobody at first
 * with "folder":
 *   languages                          {"languages":[{"name","files","tool","on"}],"text": a proposal for code.yaml}
 *   config                             {"file","ok","mistakes":[{"line","text"}],"languages":[..],"tasks":[{"name","run","needs","out"}]}
 *   plan                               {"plan": its number,"ready":true|false,"steps":[{"what":"tool|download|libraries|system|missing","name","path","version","url","bytes","sha256","words","text","done"}]}
 *   install  plan                      does the downloads and fetches of the plan with this number; VU_E_CONFLICT: something has changed since. Nothing of the code runs
 *   lock     language                  makes the list with versions and hashes for its libraries and puts it into the folder: requirements.lock, package-lock.json, Cargo.lock, go.sum
 *   trust    state strict less         without state: {"state","trusted","files":[..],"changed":[..]}: what one says yes to. With the state that was looked at: it is trusted. strict: every file counts, not only those that
 *                                      decide what a build does. less: runs also where locks are missing
 *   distrust
 *   check | build | test | run  file args input limit_s      all of the folder, by the task of this name in code.yaml or as its languages do it; file: only this one. args, input: for `run`
 *   task     name args input limit_s   any other one of code.yaml
 *                                      {"ok","steps":[{"words","code","ms","ended": null | why,"text","more"}],"messages":[{"path","line","column","kind":"error|warning|note","text"}],"tests":{"passed","failed"} | null,
 *                                      "out":[{"path","size"}],"changed":[paths of the folder that differ in the copy now],"left":[paths that were not laid out],"locks":["files","network"]}
 *                                      A program that ends with an error is an answer with ok false, no error of the call
 *   look     path                      {"was","now"}: a file as the folder has it and as it is in the copy, null: not there, or no text
 *   keep     path to replace           from the copy into the folder, a file or a folder; to: another place in the folder. VU_E_CONFLICT: somebody has changed it meanwhile; VU_E_EXISTS: something else is there
 *   clean    all                       the copy of this folder with its libraries; all:true: of all folders of this account, and all that was installed
 * "far":true with "user" is said by a server for somebody who has signed in, never by that person: then only check, build, test, run, task, look, keep, languages, config and plan, only for a user of `builders`, with a copy
 *   of their own, all locks and no network. All runs go into the audit trail of the process, if there is one. vcol_external_watch (utils/viewers/external/external.h) ends a run, as with the others */
int vcol_code(Vfs *v, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
/* For Vcol's own parts (glue that joins a library of the user to an add-on), never for a page or a server: one compiler that the user has linked, once, on folders of the disk.
 * ask: {"tool":"gcc|g++|clang|clang++|rust","words":[..],"source","library","out","limit_s":300}. words: what stands behind the compiler, as they are, without a shell. It starts in `source`; `source` and `library` (may be
 *   missing) can only be read, `out` is there already, lies in neither and is the only place that stays; no network; where the system has no locks it does not run at all
 * out: {"ok","code","ms","ended": null | why,"text","more","locks"}. A compiler that ends with an error is ok false, no error of the call. VU_E_UNSUPPORTED: not linked (err says how), or no locks */
int vcol_code_glue(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
#ifdef __cplusplus
}
#endif
#endif
