/* pc.h: the drives of this computer (design: .dmp/design/this-computer.md). Internal, not installed.
 *
 * A thin layer over the system: it reads no NTFS and no ext4 by itself, opens no drive as a device, and never asks for more rights than the person has. pc.c has what is the same everywhere: names, places, lists,
 * sums. pc_linux.c, pc_mac.c (with pc_posix.c) and pc_win.c ask the system.
 *
 * Names are UTF-8 with "/". A place is a folder from which a path goes down: root "" is "/", "C:" a drive of Windows. Links are never followed on the way: a path with one in it is refused, and pc_real says where
 * it leads. A name that is no Unicode is handed out as U+FFFD and its bytes in hexadecimal, and taken back like that. */
#ifndef VCOL_PC_H
#define VCOL_PC_H
#include "../sys/sys.h"

#ifdef _WIN32
#define PC_WIN 1
#else
#define PC_WIN 0
#endif
#define PC_FIRST 901                                                  /* numbers of places for the pages: 901 to 907 known folders, 910 and more drives */
#define PC_LAST 999
enum { PC_FILE, PC_FOLDER, PC_LINK, PC_OTHER };                       /* other: devices, pipes, sockets. They are named and never opened: reading one can hang */
enum { PC_MAY_READ = 1, PC_MAY_WRITE = 2 };
typedef struct {
    uint64_t key, off, size, disk, dev, ino; int64_t mtime, made, opened;      /* times in ms, 0: not known. key: how the name begins, for sorting; off: the name in PcNames.t */
    uint32_t names, mode; uint8_t kind, hidden, cloud, may, full, mount;       /* full: more than name and kind is known. cloud: reading it fetches it from far away. mount: another drive begins here */
} PcEntry;
typedef struct { PcEntry *e; uint64_t n, cap; char *t; uint64_t tn, tcap; } PcNames;
typedef struct { uint64_t files, folders, bytes, disk, links, not_read, elsewhere; } PcSum;      /* elsewhere: folders in which another drive begins */
typedef struct {
    int hidden, plain; uint64_t most; const char *next;               /* plain: a folder of a service for browsers, with its rules: no hidden names, no links, no devices, nothing that vso_part_ok refuses */
    int (*lets)(void *ctx, const char *name, int folder); void *ctx;  /* may be NULL: which names are told */
    const volatile int *stop;
} PcWant;
/* the same for programs: {"do":"drives"|"list"|"info"|"size","path":"/home/anna", ..} with whole names, relative ones too. list: hidden, most, next (folders first, then by name); size: "deep": also each folder directly
 * in it, "in":[{"name","files","bytes"}], the largest first. Answers as for the pages (.dmp/design/this-computer.md, 10.2); drives also say "path". These look and change nothing.
 * copy (copy.c): {"do":"copy","names":[whole names out of one folder],"to":a folder, or an archive or a file system of Vcol,"inside":"/papers","from":such a file: names are paths in it then,
 * "there":"leave"|"both"|"replace"|"newer","compare":true,"cloud":"leave": files that lie in a cloud only stay there}. "left_names": what was there and stays. out: free(out->p). 0 or VU_E_ */
int vcol_pc(const char *json, uint64_t n, WJBuf *out, char *err, size_t errlen);
typedef void (*PcTell)(void *ctx, uint64_t done, uint64_t total);
#endif
