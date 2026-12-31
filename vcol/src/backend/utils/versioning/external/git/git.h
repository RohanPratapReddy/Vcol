/* git.h: code in a folder of a file system .vcol, kept with the git that the user has installed and switched on
 *
 * Vcol does not come with Git, does not link to it, load it or fetch it. Without {"do":"on"} by the user nothing here starts anything; `state` says where one was found (../../../viewers/external/libreoffice/extern.c).
 * For people who maintain code together in one .vcol, on their computer or on a server of theirs. NOT here: anything over the network, programs that run by themselves (hooks, filters and settings that lie in
 * a repository are never used), releases, lists of tasks.
 *
 * HOW IT LIES IN THE FILE. A folder with code has a folder ".vgit" in it. "state/N.json", the highest N counts: branches, tags, packs, work folders. A change is a new file N + 1 that must not be there yet, so of two
 *   people who change something at once one is told VU_E_CONFLICT and nothing is lost. "packs/pack-HASH.pack": all commits and files, as Git packs them, never changed. "talk/P-E.json": what was said about proposal P, one file for each.
 *   Whoever may read .vgit can read all states of all files of this code, whoever may write it can add to them: rights of the file system on single files do not hold for the past.
 * WORK FOLDERS. The folder itself shows one branch. Others can have a folder of their own, for the same or another branch: `desk`. Nothing that lies there unsaved is ever written over.
 * ON THIS COMPUTER Git works on a private copy, CACHE/git/ID: it only holds what lies in the .vcol, may go at any time, and is not encrypted. {"keep":false} removes it after the call.
 * Names of files have to be UTF-8, a file has at most 512 MB. Submodules and Git LFS are not followed. Git 2.40 or newer. */
#ifndef VCOL_GIT_H
#define VCOL_GIT_H
#include "../../../../vcol.h"
#include "../../../../fs/fs.h"
#ifdef __cplusplus
extern "C" {
#endif
#define VCOL_GIT_FILE (512u << 20)                                    /* the largest file */

/* v: the file system, opened as the user who asks; NULL for state, on, off. ask: a JSON object -> out: JSON. All but the first three have "folder": where the code is, "/" is allowed. What changes something has
 * "by":{"name","mail"}: whose name stands at it (whoever calls this has checked who it is). COMMIT: a branch, a tag, or an id, also a short one of at least 7 signs. A FILE of a commit has its path inside the folder.
 * SOLVED: [{"path","text" | "base64" | "take":"ours"|"theirs" | "drop":true},..]: an answer for every conflict. "do":
 *   state | on path | off              as in ../../../viewers/external/libreoffice/libreoffice.h
 *   make     main text by              the folder gets a history; its files are the first commit. main: the name of the first branch, "main"
 *   take     from text by              instead of `make`, into an empty folder: all branches and tags of a repository on this computer, or of a file that `give` or `git bundle` has made. from: a whole path
 *   give     to replace                all of it as one file, which every Git can clone: git clone FILE
 *   info                               {"id","no","main","branches":[{"name","commit","yes","ahead","behind"}],"tags":[{"name","commit"}],"desks":[{"path","branch","shows","behind"}],"packs","bytes"}
 *   log      at path author find skip most     [{"id","parents":[..],"name","mail","ms","title","text"}]. at: COMMIT, the main branch if nothing is said; path: only those that changed it; find: in their texts
 *   show     commit                    {..as in log, "files":[{"path","from","what":"new|changed|gone|moved|copied","add","del"}]}; add null: no text
 *   diff     from to path most         {"files":[..],"patch":"..","more"}: from, to: COMMIT; without from: what `to` has changed. path: only this. most: bytes, 4 MB
 *   changed  desk                      {"desk","branch","files":[..]}: what differs in a work folder from what it shows, without what .gitignore names
 *   files    at path                   [{"name","kind":"folder|file|run|link|module","size","id"}] of one folder
 *   read     at path most              {"size","text" | "base64"}
 *   blame    at path                   {"lines":[number of a commit in "commits",..],"commits":[{"id","name","ms","title"}]}: who wrote which line last
 *   find     at text path case most    {"lines":[{"path","line","text"}],"more"}
 *   save     desk text by solved       what is in a work folder becomes a commit on its branch. Others have been there meanwhile: it is merged
 *   write    branch seen changes text by solved      without a work folder: changes:[{"path","text" | "base64" | "drop":true | "to":"new path","run":true|false}]. seen: the commit that was looked at
 *            with conflicts both answer {"conflicts":[{"path","base","ours","theirs","text"}],"onto"}: nothing was changed, ask again with solved. base, ours, theirs: ids for `blob`; text: both, with marks
 *   blob     id most                   as `read`, of an id
 *   branch   name at | drop | to       a new one at a COMMIT, one less (with commits that are nowhere else only with anyway:true), another name
 *   main     name                      which branch is the main one
 *   guard    name yes                  into this branch only by a proposal that so many others have agreed to; 0: no longer. Only the owner of .vgit
 *   tag      name at | drop
 *   merge    from into text by solved  {"commit"} or conflicts, as above
 *   back     commit into text by solved     a new commit that takes back what that one did
 *   desk     path branch | drop        a work folder in the same file system: a folder that is empty or not there. drop: it is a folder as any other from now on, its files stay
 *   fresh    desk                      brings the newest state of the branch into a work folder; only when nothing unsaved lies there. After save, write and merge this is done by itself where it is possible
 *   propose  from into title text by   {"number"}: asks others to look at a branch before it is merged
 *   talks    closed skip most          [{"number","title","from","into","by","ms","state":"open|merged|closed","yes","no","words"}], the newest first
 *   talk     number                    {..,"said":[{"by","ms","as","text","path","line","commit"}],"commits","may":true|false,"why"}: may: it can be merged now
 *   say      number text as path line commit by      as: "yes", "no", "close", "open", or nothing: only words. A yes holds for the commits that are there now; new ones ask for a new one
 *   agree    number text by solved     merges it, when nobody's last word is no and as many as the guard wants have said yes; one's own yes does not count
 *   clean                              all packs become one, and what nothing leads to any more goes
 * limit_s: at most so long (600). Texts that are no UTF-8 are shown with U+FFFD */
int vcol_git(Vfs *v, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
#ifdef __cplusplus
}
#endif
#endif
