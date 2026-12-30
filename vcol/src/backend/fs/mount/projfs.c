/* projfs.c: a file system as a folder of Windows, with the Projected File System that is a part of Windows. And what the calls of mount.h say on systems that have nothing. Part of vcol.c.
 * An administrator has to switch it on once: Enable-WindowsOptionalFeature -Online -FeatureName Client-ProjFS -NoRestart. The library is loaded when it is needed; without it the rest of Vcol works.
 * WHAT WINDOWS DOES WITH IT. Every file that is opened is copied into the folder on the disk, unpacked and without our rights. At the end all these copies are deleted; after a crash they stay.
 *   So files without EXPORT are not opened, and nobody should mount something here that must not lie on the disk.
 * WRITING. Programs write into the copies. When one closes a file that it has changed, the file is read from the folder and goes into the .vcol file as one change (up to 32 MiB; larger ones in steps).
 *   - The program has gone on by then: "saved" means on the disk in the folder at first, and in the .vcol file a moment later. A crash in between loses nothing, the copy lies in the folder.
 *   - Rights are looked at before a file is changed, deleted or moved. A NEW file cannot be refused by us: if it may not be there, it stays in the folder only.
 *   - At the end the whole folder is looked through for what is not in yet. What cannot be taken in stays in the folder, and the mount ends with an error that says so. It is never deleted.
 *   - Has somebody else changed the file in the .vcol file since Windows got it, that state is kept as a version first. Then the one who writes last wins.
 *   - Windows itself refuses to rename folders that came from the .vcol file. New folders can be renamed.
 * NOT SEEN: links, names that Windows cannot have (':', CON ..), and what others change in a file that Windows has a copy of already: that is seen after the next mount. */
#ifndef VCOL_UTILS_INSIDE
typedef int vfs_projfs_part_of_vcol_c;
#elif defined(_WIN32)

/* ---- of projectedfslib.h, which not every compiler for Windows has; own names, so that it may be there as well */
typedef struct { UINT8 provider[128], content[128]; } VmjVersion;
typedef struct { BOOLEAN folder; INT64 size; LARGE_INTEGER made, seen, written, changed; UINT32 attributes; } VmjBasic;
typedef struct { VmjBasic basic; struct { UINT32 size, at; } ea, security, streams; VmjVersion version; UINT8 more[1]; } VmjInfo;
typedef struct { UINT32 size, flags; HANDLE context; INT32 command; GUID file, stream; PCWSTR path; VmjVersion *version; UINT32 pid; PCWSTR program; void *own; } VmjCall;
typedef struct {
    HRESULT (CALLBACK *begin)(const VmjCall *, const GUID *);
    HRESULT (CALLBACK *end)(const VmjCall *, const GUID *);
    HRESULT (CALLBACK *get)(const VmjCall *, const GUID *, PCWSTR, HANDLE);
    HRESULT (CALLBACK *info)(const VmjCall *);
    HRESULT (CALLBACK *data)(const VmjCall *, UINT64, UINT32);
    HRESULT (CALLBACK *name)(const VmjCall *);
    HRESULT (CALLBACK *notify)(const VmjCall *, BOOLEAN, int, PCWSTR, void *);
    void (CALLBACK *cancel)(const VmjCall *);
} VmjCallbacks;
typedef struct { int bits; PCWSTR root; } VmjMapping;
typedef struct { int flags; UINT32 pool, at_once; VmjMapping *mapping; UINT32 nmapping; } VmjOptions;
_Static_assert(sizeof(VmjBasic) == 56 && sizeof(VmjInfo) == 344, "layout of ProjFS");
enum { VMJ_OPENED = 2, VMJ_SHUT = 0x200 /* closed as it was */, VMJ_NEW = 4, VMJ_OVER = 8, VMJ_PRE_DELETE = 0x10, VMJ_PRE_RENAME = 0x20, VMJ_PRE_LINK = 0x40, VMJ_RENAMED = 0x80, VMJ_CHANGED = 0x400, VMJ_DELETED = 0x800, VMJ_PRE_FULL = 0x1000 };
enum { VMJ_RESTART = 1, VMJ_DIRTY = 4, VMJ_FULL = 8, VMJ_TOMB = 0x10 /* Windows remembers that something of ours was deleted */ };
enum { VMJ_ALLOW = 0x20 /* also files with the mark "read-only" */, VMJ_ALLOW_ALL = 0x27 /* also changed ones and tombs */ };
#define VMJ_ONCE (32u << 20)                                          /* a changed file of up to so many bytes is one step */

typedef struct VmjList { struct VmjList *next; GUID id; uint64_t folder; wchar_t **name; uint32_t n, cap, at; wchar_t *pattern; } VmjList;
typedef struct VmjTask { struct VmjTask *next; int what; wchar_t *path, *to; } VmjTask;      /* something that a program has done. what: VMJ_NEW .. */
typedef struct VmjOpen { struct VmjOpen *next; wchar_t *path; uint32_t n; uint64_t size; int64_t mtime; uint64_t last, since; } VmjOpen;      /* a file that programs have open. size, mtime: as it was taken in or seen last; since: when what waits began, 0: nothing */
typedef struct {
    int write; wchar_t *root;
    VmjOpen *open; uint32_t nopen;                                    /* with todo_mu; what the times in it say is only of the thread that takes files in */
    pthread_mutex_t todo_mu; VmjTask *todo, **last; HANDLE more; volatile LONG done;      /* in the order in which it was done; one thread takes it in */
    uint64_t *known; uint32_t nknown, cknown;                         /* pairs of a number and the time of the file as Windows has it. With mu */
    VmjTask *tomb; uint32_t bad; char why[400];                       /* only the thread, and then the end. why: the first thing that went wrong */
    HMODULE lib; Vmt *m; HANDLE context; volatile LONG closing;
    pthread_mutex_t mu; VmjList *list;                                /* open listings of folders */
    HRESULT (WINAPI *Mark)(PCWSTR, PCWSTR, const VmjVersion *, const GUID *);
    HRESULT (WINAPI *Start)(PCWSTR, const VmjCallbacks *, const void *, const VmjOptions *, HANDLE *);
    void (WINAPI *Stop)(HANDLE);
    HRESULT (WINAPI *Info)(HANDLE, PCWSTR, const VmjInfo *, UINT32);
    HRESULT (WINAPI *Data)(HANDLE, const GUID *, void *, UINT64, UINT32);
    HRESULT (WINAPI *Delete)(HANDLE, PCWSTR, int, int *);
    HRESULT (WINAPI *State)(PCWSTR, int *);
    void *(WINAPI *Get)(HANDLE, size_t);
    void (WINAPI *Free)(void *);
    HRESULT (WINAPI *Fill)(PCWSTR, VmjBasic *, HANDLE);
    BOOLEAN (WINAPI *Match)(PCWSTR, PCWSTR);
    int (WINAPI *Compare)(PCWSTR, PCWSTR);
} Vmj;
static int (WINAPI *vmj_compare)(PCWSTR, PCWSTR);                     /* for qsort: the same function in every mount */

static HRESULT vmj_code(int rc) {
    switch (rc) {
    case VU_OK: return S_OK;
    case VU_E_NOTFOUND: case VMT_E_NOTFOLDER: return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    case VU_E_PERM: return HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED);
    case VU_E_BUSY: return HRESULT_FROM_WIN32(ERROR_BUSY);
    case VU_E_CORRUPT: return HRESULT_FROM_WIN32(ERROR_FILE_CORRUPT);
    default: return HRESULT_FROM_WIN32(ERROR_IO_DEVICE);
    }
}
static wchar_t *vmj_wide(const char *s) {                             /* free(). A name, not a path: sys_wide would put something in front of it. NULL: no UTF-8 */
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
    wchar_t *w = n > 0 ? (wchar_t *)box_xmalloc((size_t)n * sizeof *w) : NULL;
    if (w) MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, w, n);
    return w;
}
static int vmj_shown(const VmtEntry *e) { return e->kind != VFS_LINK && vax_name_here(e->name, strlen(e->name)); }
/* the entry `name` in a folder, whatever its letters are: *a, its number given out. is (or NULL): how it is really written; free() */
static int vmj_find(Vmj *j, uint64_t in, const char *name, VmtAttr *a, char **is) {
    char e[300];
    int rc = vmt_lookup(j->m, in, name, a, e, sizeof e);
    if (is) *is = rc ? NULL : (char *)fst_dup(name, strlen(name));
    if (rc != VU_E_NOTFOUND) return rc;
    VmtHandle *h;
    VmtEntry x;
    wchar_t *want = vmj_wide(name);
    if (!want || (rc = vmt_begin(j->m, in, 0, &h, e, sizeof e))) { free(want); return want ? rc : VU_E_NOTFOUND; }
    int hit = 0;
    for (uint64_t k = 0; !hit && vmt_entry(j->m, h, k, &x, e, sizeof e) == 1; k++) {
        wchar_t *w = vmj_shown(&x) ? vmj_wide(x.name) : NULL;
        if (w && !j->Compare(w, want)) { hit = 1; rc = vmt_lookup(j->m, in, x.name, a, e, sizeof e); if (!rc && is) *is = (char *)fst_dup(x.name, strlen(x.name)); }
        free(w); free(x.name);
    }
    vmt_end(j->m, h, e, sizeof e);
    free(want);
    return hit ? rc : VU_E_NOTFOUND;
}
static int vmj_path(Vmj *j, PCWSTR path, VmtAttr *a) {                /* a path below the folder, with '\\'. Its number is given out: then vmt_forget */
    char e[300], *p = path && *path ? sys_narrow(path) : NULL;
    int rc = vmt_attr(j->m, 1, a, e, sizeof e);
    if (path && *path && !p) return VU_E_NOTFOUND;
    for (char *s = p, *z; !rc && s && *s; s = z) {
        const uint64_t in = a->no;
        z = strchr(s, '\\');
        if (z) *z++ = 0;
        rc = vmj_find(j, in, s, a, NULL);
        vmt_forget(j->m, in, 1);                                      /* the top folder never goes */
        if (!rc && (a->kind == VFS_LINK || (z && *z && a->kind != VFS_FOLDER))) { vmt_forget(j->m, a->no, 1); rc = VU_E_NOTFOUND; }
    }
    free(p);
    return rc;
}
static int vmj_above(Vmj *j, PCWSTR path, VmtAttr *in, char **last) {      /* the folder that `path` lies in, its number given out, and the last name; free() */
    const wchar_t *z = wcsrchr(path, L'\\');
    const size_t n = z ? (size_t)(z - path) : 0;
    wchar_t *up = (wchar_t *)box_xcalloc((n + 1) * sizeof *up);
    if (n) memcpy(up, path, n * sizeof *up);
    int rc = vmj_path(j, up, in);
    free(up);
    *last = rc ? NULL : sys_narrow(z ? z + 1 : path);
    if (!rc && !*last) { vmt_forget(j->m, in->no, 1); rc = VU_E_NOTFOUND; }
    return rc;
}
/* the time of a file as Windows has it. set: this is it from now on. else -> 1: that is still its time */
static int vmj_known(Vmj *j, uint64_t no, int64_t mtime, int set) {
    int same = 0;
    pthread_mutex_lock(&j->mu);
    if (set && 2 * j->nknown >= j->cknown) {
        const uint32_t was = j->cknown;
        uint64_t *old = j->known;
        j->cknown = was ? 2 * was : 1024;                             /* a power of two */
        j->known = (uint64_t *)box_xcalloc((size_t)j->cknown * 16);
        for (uint32_t k = 0; k < was; k++) if (old[2 * k]) { uint64_t at = mix64(old[2 * k]) & (j->cknown - 1); while (j->known[2 * at]) at = (at + 1) & (j->cknown - 1); memcpy(&j->known[2 * at], &old[2 * k], 16); }
        free(old);
    }
    if (j->cknown) {
        uint64_t at = mix64(no) & (j->cknown - 1);
        while (j->known[2 * at] && j->known[2 * at] != no) at = (at + 1) & (j->cknown - 1);
        if (set) { if (!j->known[2 * at]) j->nknown++; j->known[2 * at] = no; j->known[2 * at + 1] = (uint64_t)mtime; }
        else same = j->known[2 * at] == no && j->known[2 * at + 1] == (uint64_t)mtime;
    }
    pthread_mutex_unlock(&j->mu);
    return same;
}
static void vmj_basic(const Vmj *j, const VmtAttr *a, VmjBasic *b) {
    memset(b, 0, sizeof *b);
    b->folder = a->kind == VFS_FOLDER; b->size = a->kind == VFS_FOLDER ? 0 : (INT64)a->size;
    b->written.QuadPart = a->mtime / 100 + 116444736000000000ll;      /* 100 ns since 1601 */
    if (b->written.QuadPart < 0) b->written.QuadPart = 0;
    b->made = b->seen = b->changed = b->written;
    b->attributes = a->kind == VFS_FOLDER ? FILE_ATTRIBUTE_DIRECTORY : j->write && a->right & VFS_WRITE ? FILE_ATTRIBUTE_NORMAL : FILE_ATTRIBUTE_READONLY;
}
static HRESULT CALLBACK vmj_info(const VmjCall *c) {
    Vmj *j = (Vmj *)c->own;
    VmtAttr a;
    VmjInfo i;
    if (j->closing) return vmj_code(VU_E_NOTFOUND);
    const int rc = vmj_path(j, c->path, &a);
    if (rc) return vmj_code(rc);
    memset(&i, 0, sizeof i);
    vmj_basic(j, &a, &i.basic);
    if (j->write && a.kind == VFS_FILE) vmj_known(j, a.no, a.mtime, 1);
    memcpy(i.version.content, &a.mtime, 8); memcpy(i.version.content + 8, &a.size, 8);
    vmt_forget(j->m, a.no, 1);
    return j->Info(c->context, c->path, &i, sizeof i);
}
static HRESULT CALLBACK vmj_data(const VmjCall *c, UINT64 at, UINT32 n) {
    Vmj *j = (Vmj *)c->own;
    VmtAttr a;
    VmtHandle *h = NULL;
    char e[300];
    int rc = j->closing ? VU_E_NOTFOUND : vmj_path(j, c->path, &a);
    HRESULT r = S_OK;
    if (rc) return vmj_code(rc);
    const uint32_t piece = 1u << 20;                                  /* a multiple of every alignment that a disk asks for */
    uint8_t *b = (uint8_t *)j->Get(c->context, n < piece ? n : piece);
    if (!b) r = E_OUTOFMEMORY;
    else if ((rc = vmt_begin(j->m, a.no, VMT_READ, &h, e, sizeof e))) r = vmj_code(rc);
    int64_t mtime;
    uint64_t size;
    memcpy(&mtime, c->version ? c->version->content : (const UINT8 *)&a.mtime, 8); memcpy(&size, c->version ? c->version->content + 8 : (const UINT8 *)&a.size, 8);
    if (SUCCEEDED(r) && (mtime != a.mtime || size != a.size)) r = HRESULT_FROM_WIN32(ERROR_FILE_INVALID);      /* it has changed since Windows was told its size: no mixture of two states */
    while (SUCCEEDED(r) && n) {
        uint64_t got = 0;
        const uint32_t m = n < piece ? n : piece;
        if ((rc = vmt_read(j->m, h, at, b, m, &got, e, sizeof e)) || got != m) r = rc ? vmj_code(rc) : HRESULT_FROM_WIN32(ERROR_HANDLE_EOF);
        else r = j->Data(c->context, &c->stream, b, at, m);
        at += m; n -= m;
    }
    if (h) vmt_end(j->m, h, e, sizeof e);
    if (b) j->Free(b);
    vmt_forget(j->m, a.no, 1);
    return r;
}
static HRESULT CALLBACK vmj_name(const VmjCall *c) {
    VmtAttr a;
    Vmj *j = (Vmj *)c->own;
    const int rc = j->closing ? VU_E_NOTFOUND : vmj_path(j, c->path, &a);
    if (!rc) vmt_forget(j->m, a.no, 1);
    return vmj_code(rc);
}
static void vmj_task(Vmj *j, int what, PCWSTR path, PCWSTR to) {
    VmjTask *t = (VmjTask *)box_xcalloc(sizeof *t);
    t->what = what; t->path = (wchar_t *)box_xmalloc((wcslen(path) + 1) * sizeof *t->path); wcscpy(t->path, path);
    if (to) { t->to = (wchar_t *)box_xmalloc((wcslen(to) + 1) * sizeof *t->to); wcscpy(t->to, to); }
    pthread_mutex_lock(&j->todo_mu); *j->last = t; j->last = &t->next; pthread_mutex_unlock(&j->todo_mu);
    SetEvent(j->more);
}
static void vmj_task_free(VmjTask *t) { free(t->path); free(t->to); free(t); }
/* Windows tells of a changed file when it is closed. A program that keeps it open for hours would have nothing saved until then, so open files are looked at as well (vmj_saves) */
#define VMJ_OPEN 4096u                                                /* more of them at once: the rest is taken in when it is closed */
static void vmj_opened(Vmj *j, PCWSTR path, int more) {              /* more 1: opened once more, -1: closed, 0: it has gone or has another name */
    pthread_mutex_lock(&j->todo_mu);
    VmjOpen **p = &j->open; while (*p && _wcsicmp((*p)->path, path)) p = &(*p)->next;
    if (*p) {
        VmjOpen *o = *p;
        if (more > 0) o->n++; else if (!more || !--o->n) { *p = o->next; j->nopen--; free(o->path); free(o); }
    } else if (more > 0 && j->nopen < VMJ_OPEN) {
        VmjOpen *o = (VmjOpen *)box_xcalloc(sizeof *o);
        o->path = (wchar_t *)box_xmalloc((wcslen(path) + 1) * sizeof *o->path); wcscpy(o->path, path); o->n = 1; o->next = j->open; j->open = o; j->nopen++;
    }
    pthread_mutex_unlock(&j->todo_mu);
}
/* before a change Windows asks, and after it Windows tells. Nothing is read or written here: the program would wait for itself */
static HRESULT CALLBACK vmj_notify(const VmjCall *c, BOOLEAN folder, int what, PCWSTR to, void *more) {
    Vmj *j = (Vmj *)c->own;
    const HRESULT no = HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED);
    const int before = (what & (VMJ_PRE_DELETE | VMJ_PRE_RENAME | VMJ_PRE_LINK | VMJ_PRE_FULL)) != 0, from = c->path && *c->path, into = to && *to;
    VmtAttr a;
    char e[300], *name = NULL;
    (void)more;
    if (j->closing) return !before || c->pid == GetCurrentProcessId() ? S_OK : no;      /* our own sweep */
    if (!j->write || what == VMJ_PRE_LINK) return before ? no : S_OK;
    if (from && !folder && c->pid != GetCurrentProcessId()) {
        if (what & (VMJ_OPENED | VMJ_NEW | VMJ_OVER)) vmj_opened(j, c->path, 1);
        else if (what & (VMJ_SHUT | VMJ_CHANGED)) vmj_opened(j, c->path, -1);
        else if (what & (VMJ_DELETED | VMJ_RENAMED)) vmj_opened(j, c->path, 0);
    }
    if (what & (VMJ_OPENED | VMJ_SHUT)) return S_OK;
    if (before) {                                                     /* what is not found is new, and has not been taken in yet: it belongs to who made it */
        int rc = VU_OK;
        if (!from) return S_OK;
        if (what == VMJ_PRE_FULL) {
            if (!(rc = vmj_path(j, c->path, &a))) { vmt_forget(j->m, a.no, 1); if (a.kind == VFS_FILE && !(a.right & VFS_WRITE)) rc = VU_E_PERM; }
        } else if (!(rc = vmj_above(j, c->path, &a, &name))) {
            VmtAttr x;
            char *is = NULL;
            if (!(rc = vmj_find(j, a.no, name, &x, &is))) { rc = vmt_may(j->m, a.no, is, what == VMJ_PRE_RENAME && into ? VFS_RENAME : VFS_DELETE, e, sizeof e); vmt_forget(j->m, x.no, 1); }
            vmt_forget(j->m, a.no, 1);
            free(is); free(name);
        }
        return rc && rc != VU_E_NOTFOUND ? vmj_code(rc) : S_OK;
    }
    if (what == VMJ_RENAMED) {
        if (from) vmj_task(j, VMJ_RENAMED, c->path, into ? to : NULL);
        else if (into) vmj_task(j, VMJ_CHANGED, to, NULL);            /* it came from outside */
    } else if (from && (what != VMJ_CHANGED || !folder)) vmj_task(j, what == VMJ_OVER ? VMJ_CHANGED : what, c->path, NULL);
    return S_OK;
}

/* ================================================================ what programs have changed goes into the .vcol file */

static wchar_t *vmj_on_disk(const Vmj *j, const wchar_t *rel) {       /* free() */
    const size_t n = wcslen(j->root) + wcslen(rel) + 2;
    wchar_t *p = (wchar_t *)box_xmalloc(n * sizeof *p);
    swprintf(p, n, L"%ls\\%ls", j->root, rel);
    return p;
}
static int64_t vmj_ns(FILETIME t) { return ((int64_t)((uint64_t)t.dwHighDateTime << 32 | t.dwLowDateTime) - 116444736000000000ll) * 100; }
static int vmj_win(const char *what, char *err, size_t errlen) { const DWORD w = GetLastError(); return vu_fail(err, errlen, w == ERROR_SHARING_VIOLATION || w == ERROR_LOCK_VIOLATION ? VU_E_BUSY : w == ERROR_ACCESS_DENIED ? VU_E_PERM : VU_E_IO, "%s: error %lu of Windows", what, (unsigned long)w); }
static int vmj_read(HANDLE f, uint8_t *p, uint32_t n, char *err, size_t errlen) {
    for (DWORD got; n; p += got, n -= got) {
        if (!ReadFile(f, p, n, &got, NULL)) return vmj_win("the copy in the folder", err, errlen);
        if (!got) return vu_fail(err, errlen, VU_E_BUSY, "the file got shorter while it was read");
    }
    return VU_OK;
}
static int vmj_steps(Vmj *j, const VmtAttr *a, HANDLE f, uint64_t size, char *err, size_t errlen) {      /* a large file: only the pieces that are not the same are written */
    const uint32_t piece = 1u << 20;
    uint8_t *b = (uint8_t *)box_xmalloc(2 * (size_t)piece);
    VmtHandle *h = NULL;
    int rc = vmt_begin(j->m, a->no, VMT_READ | VMT_WRITE, &h, err, errlen);
    const int look = !rc;
    if (rc) rc = vmt_begin(j->m, a->no, VMT_WRITE, &h, err, errlen);
    for (uint64_t at = 0; at < size && !rc; at += piece) {
        const uint32_t n = size - at < piece ? (uint32_t)(size - at) : piece;
        uint64_t got = 0;
        if ((rc = vmj_read(f, b, n, err, errlen))) break;
        if (look && at < a->size) rc = vmt_read(j->m, h, at, b + piece, n, &got, err, errlen);
        if (!rc && (got != n || memcmp(b, b + piece, n))) rc = vmt_write(j->m, h, at, b, n, err, errlen);
    }
    if (!rc) rc = vmt_cut(j->m, a->no, h, size, err, errlen);
    if (h) { char e[300] = ""; const int r = vmt_end(j->m, h, e, sizeof e); if (r && !rc) rc = vu_fail(err, errlen, r, "%s", e); }
    free(b);
    return rc;
}
static int vmj_same(const VmtAttr *a, uint64_t size, int64_t mtime) { return a->size == size && a->mtime - a->mtime % 100 == mtime; }
/* a file or folder of the disk, new or changed. bytes 0: only that it is there. Has it gone meanwhile, there is nothing to do */
static int vmj_take(Vmj *j, const wchar_t *rel, int bytes, char *err, size_t errlen) {
    wchar_t *full = vmj_on_disk(j, rel);
    WIN32_FILE_ATTRIBUTE_DATA d;
    VmtAttr in, a;
    char *name = NULL, *is = NULL;
    int rc = VU_OK, state = 0;
    HANDLE f = INVALID_HANDLE_VALUE;
    if (!GetFileAttributesExW(full, GetFileExInfoStandard, &d)) {
        const DWORD w = GetLastError();
        if (w != ERROR_FILE_NOT_FOUND && w != ERROR_PATH_NOT_FOUND) rc = vmj_win("the copy in the folder", err, errlen);
        free(full);
        return rc;
    }
    const int folder = (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT && FAILED(j->State(full, &state))) { free(full); return vu_fail(err, errlen, VU_E_UNSUPPORTED, "links of Windows are not taken in"); }
    if ((rc = vmj_above(j, rel, &in, &name))) { free(full); return vu_fail(err, errlen, rc, "its folder is not in the file system"); }
    rc = vmj_find(j, in.no, name, &a, &is);
    const int there = !rc;
    if (rc == VU_E_NOTFOUND) rc = vmt_make(j->m, in.no, name, folder ? VFS_FOLDER : VFS_FILE, folder ? 0755 : 0644, NULL, &a, err, errlen);
    vmt_forget(j->m, in.no, 1);
    free(name); free(is);
    if (rc) { free(full); return rc; }
    if (folder != (a.kind == VFS_FOLDER)) rc = vu_fail(err, errlen, VU_E_EXISTS, "in the file system something of another kind has this name");
    if (!rc && !folder && bytes) {
        BY_HANDLE_FILE_INFORMATION i;
        f = CreateFileW(full, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
        if (f == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(f, &i)) rc = vmj_win("the copy in the folder", err, errlen);
        else {
            const uint64_t size = (uint64_t)i.nFileSizeHigh << 32 | i.nFileSizeLow;
            const int64_t mtime = vmj_ns(i.ftLastWriteTime);
            if (!there || !vmj_same(&a, size, mtime)) {
                if (there && a.size && !vmj_known(j, a.no, a.mtime, 0)) rc = vmt_keep(j->m, a.no, err, errlen);      /* somebody else has changed it */
                if (!rc && size <= VMJ_ONCE) {
                    uint8_t *b = (uint8_t *)box_xmalloc((size_t)size + 1);
                    if (!(rc = vmj_read(f, b, (uint32_t)size, err, errlen))) rc = vmt_store(j->m, a.no, b, size, err, errlen);
                    free(b);
                } else if (!rc) rc = vmj_steps(j, &a, f, size, err, errlen);
                if (!rc) rc = vmt_time(j->m, a.no, mtime, err, errlen);
                if (!rc) vmj_known(j, a.no, mtime, 1);
            }
        }
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    } else if (!rc && !there && !folder) vmj_known(j, a.no, a.mtime, 1);
    vmt_forget(j->m, a.no, 1);
    free(full);
    return rc;
}
static void vmj_trouble(Vmj *j, const wchar_t *rel, const char *text) {
    char *p = sys_narrow(rel);
    if (!j->bad++) snprintf(j->why, sizeof j->why, "%.200s: %.180s", p ? p : "?", text);
    free(p);
}
/* fn for everything that is right in a folder of the disk -> the sum of what it says */
static uint32_t vmj_each(Vmj *j, const wchar_t *in, uint32_t (*fn)(Vmj *j, const wchar_t *rel, const wchar_t *full, int folder)) {
    wchar_t *up = vmj_on_disk(j, in);
    const size_t n = wcslen(up) + 3;
    wchar_t *p = (wchar_t *)box_xmalloc(n * sizeof *p);
    WIN32_FIND_DATAW d;
    uint32_t all = 0;
    swprintf(p, n, L"%ls%ls*", up, *in ? L"\\" : L"");
    HANDLE h = FindFirstFileW(p, &d);
    free(p); free(up);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (!wcscmp(d.cFileName, L".") || !wcscmp(d.cFileName, L"..")) continue;
        const size_t z = wcslen(in) + wcslen(d.cFileName) + 2;
        wchar_t *rel = (wchar_t *)box_xmalloc(z * sizeof *rel);
        swprintf(rel, z, L"%ls%ls%ls", in, *in ? L"\\" : L"", d.cFileName);
        wchar_t *full = vmj_on_disk(j, rel);
        int state = 0;
        const int link = d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT && FAILED(j->State(full, &state));      /* it may lead anywhere: nobody goes in there */
        all += link ? 1 : fn(j, rel, full, (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0);
        free(rel); free(full);
    } while (FindNextFileW(h, &d));
    FindClose(h);
    return all;
}
static uint32_t vmj_take_all(Vmj *j, const wchar_t *rel, const wchar_t *full, int folder) {      /* a folder that came from outside; at the end: everything */
    char e[400] = "";
    int state = VMJ_FULL;
    if ((FAILED(j->State(full, &state)) || state & (VMJ_FULL | VMJ_DIRTY)) && vmj_take(j, rel, 1, e, sizeof e)) { vmj_trouble(j, rel, e); return 1; }
    return folder ? vmj_each(j, rel, vmj_take_all) : 0;
}
static int vmj_drop(Vmj *j, uint64_t in, const char *name, int folder, char *err, size_t errlen) {      /* with all in it */
    int rc = VU_OK;
    if (folder) {
        VmtAttr a;
        VmtHandle *h;
        VmtEntry x, *l = NULL;
        uint64_t n = 0, c = 0;
        if ((rc = vmt_lookup(j->m, in, name, &a, err, errlen))) return rc;
        if (!(rc = vmt_begin(j->m, a.no, 0, &h, err, errlen))) {
            while ((rc = vmt_entry(j->m, h, n, &x, err, errlen)) == 1) {
                if (n == c) { c = c ? 2 * c : 64; VmtEntry *q = (VmtEntry *)box_xmalloc((size_t)c * sizeof *q); if (n) memcpy(q, l, (size_t)n * sizeof *q); free(l); l = q; }
                l[n++] = x;
            }
            char e[8];
            vmt_end(j->m, h, e, sizeof e);
        }
        for (uint64_t k = 0; k < n; k++) { if (!rc) rc = vmj_drop(j, a.no, l[k].name, l[k].kind == VFS_FOLDER, err, errlen); free(l[k].name); }
        free(l);
        vmt_forget(j->m, a.no, 1);
    }
    return rc ? rc : vmt_remove(j->m, in, name, folder, err, errlen);
}
static void vmj_tomb(Vmj *j, const wchar_t *rel) {                    /* they have to go at the end: with one of them the folder would not be empty */
    wchar_t *full = vmj_on_disk(j, rel);
    int state = 0;
    if (!FAILED(j->State(full, &state)) && state & VMJ_TOMB) {
        VmjTask *t = (VmjTask *)box_xcalloc(sizeof *t);
        t->path = (wchar_t *)box_xmalloc((wcslen(rel) + 1) * sizeof *t->path); wcscpy(t->path, rel);
        t->next = j->tomb; j->tomb = t;
    }
    free(full);
}
static int vmj_gone(Vmj *j, const wchar_t *rel, int all, char *err, size_t errlen) {      /* all: it was moved out, with what is in it */
    VmtAttr in, a;
    char *name, *is = NULL;
    int rc = vmj_above(j, rel, &in, &name);
    if (rc) return rc == VU_E_NOTFOUND ? VU_OK : rc;
    if (!(rc = vmj_find(j, in.no, name, &a, &is))) {
        vmt_forget(j->m, a.no, 1);
        rc = all ? vmj_drop(j, in.no, is, a.kind == VFS_FOLDER, err, errlen) : vmt_remove(j->m, in.no, is, a.kind == VFS_FOLDER, err, errlen);
    } else if (rc == VU_E_NOTFOUND) rc = VU_OK;
    vmt_forget(j->m, in.no, 1);
    free(name); free(is);
    return rc;
}
static int vmj_moved(Vmj *j, const wchar_t *rel, const wchar_t *to, char *err, size_t errlen) {
    VmtAttr in, up, a, b;
    char *name, *is = NULL, *want = NULL, *has = NULL;
    int rc = vmj_above(j, rel, &in, &name);
    if (!rc) {
        rc = vmj_find(j, in.no, name, &a, &is);
        if (!rc && !(rc = vmj_above(j, to, &up, &want))) {
            const int r = vmj_find(j, up.no, want, &b, &has);         /* Windows takes "A" and "a" for the same */
            if (!r) vmt_forget(j->m, b.no, 1);
            rc = !r && b.no != a.no ? vmt_rename(j->m, in.no, is, up.no, has, 1, err, errlen) : vmt_rename(j->m, in.no, is, up.no, want, 1, err, errlen);
            if (!rc && !r && b.no != a.no && strcmp(has, want)) rc = vmt_rename(j->m, up.no, has, up.no, want, 1, err, errlen);
            vmt_forget(j->m, up.no, 1);
        }
        if (is) vmt_forget(j->m, a.no, 1);
        vmt_forget(j->m, in.no, 1);
        free(name); free(is); free(want); free(has);
    }
    if (rc != VU_E_NOTFOUND) return rc;
    wchar_t *full = vmj_on_disk(j, to);                               /* it had not been taken in under its old name */
    const DWORD d = GetFileAttributesW(full);
    if (d != INVALID_FILE_ATTRIBUTES) vmj_take_all(j, to, full, (d & FILE_ATTRIBUTE_DIRECTORY) != 0);
    free(full);
    return VU_OK;
}
/* what programs have written into files that are still open, by the times of autosave. Whether something was written, the file itself says: its entry in the folder is only brought up to date when it is closed */
static void vmj_saves(Vmj *j) {
    uint64_t after, every; if (!vmt_times(j->m, &after, &every)) return;
    pthread_mutex_lock(&j->todo_mu);
    uint32_t n = 0; wchar_t **all = (wchar_t **)box_xmalloc(((size_t)j->nopen + 1) * sizeof *all);
    for (VmjOpen *o = j->open; o; o = o->next) { all[n] = (wchar_t *)box_xmalloc((wcslen(o->path) + 1) * sizeof **all); wcscpy(all[n++], o->path); }
    pthread_mutex_unlock(&j->todo_mu);
    for (uint32_t k = 0; k < n; k++) {
        wchar_t *full = vmj_on_disk(j, all[k]); BY_HANDLE_FILE_INFORMATION i; int due = 0, state = 0, is = 0;
        if (SUCCEEDED(j->State(full, &state)) && state & (VMJ_DIRTY | VMJ_FULL)) {      /* else nobody has written into it, and looking would fetch it */
            HANDLE f = CreateFileW(full, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
            if (f != INVALID_HANDLE_VALUE) { is = GetFileInformationByHandle(f, &i) != 0; CloseHandle(f); }
        }
        free(full);
        if (is) {
            const uint64_t size = (uint64_t)i.nFileSizeHigh << 32 | i.nFileSizeLow, now = sys_mono_ms(); const int64_t mtime = vmj_ns(i.ftLastWriteTime);
            pthread_mutex_lock(&j->todo_mu);
            VmjOpen *o = j->open; while (o && _wcsicmp(o->path, all[k])) o = o->next;
            if (o && (o->size != size || o->mtime != mtime)) { o->size = size; o->mtime = mtime; o->last = now; if (!o->since) o->since = now ? now : 1; }
            if (o && o->since && (now - o->last >= after || now - o->since >= every)) { due = 1; o->since = 0; }
            pthread_mutex_unlock(&j->todo_mu);
        }
        if (due) {
            char e[400] = ""; const int rc = vmj_take(j, all[k], 1, e, sizeof e);      /* unchanged since it was taken in: nothing is written */
            if (rc) {                                                 /* a program that lets nobody read it meanwhile: later, or when it is closed */
                pthread_mutex_lock(&j->todo_mu); for (VmjOpen *o = j->open; o; o = o->next) if (!_wcsicmp(o->path, all[k]) && !o->since) o->since = o->last = sys_mono_ms(); pthread_mutex_unlock(&j->todo_mu);
            }
        }
        free(all[k]);
    }
    free(all);
}
static void *vmj_works(void *who) {
    Vmj *j = (Vmj *)who;
    uint64_t looked = sys_mono_ms();
    for (;;) {
        char e[400] = "";
        if (!j->closing && sys_mono_ms() - looked >= 500) { vmj_saves(j); vmt_autosave(j->m); looked = sys_mono_ms(); }
        int rc = VU_OK;
        const LONG done = j->done;                                    /* before looking: what came before the end is still done */
        pthread_mutex_lock(&j->todo_mu);
        VmjTask *t = j->todo;
        if (t && !(j->todo = t->next)) j->last = &j->todo;
        pthread_mutex_unlock(&j->todo_mu);
        if (!t) { if (done) return NULL; WaitForSingleObject(j->more, 250); continue; }
        switch (t->what) {
        case VMJ_NEW: rc = vmj_take(j, t->path, 0, e, sizeof e); break;
        case VMJ_DELETED: vmj_tomb(j, t->path); rc = vmj_gone(j, t->path, 0, e, sizeof e); break;
        case VMJ_RENAMED: vmj_tomb(j, t->path); rc = t->to ? vmj_moved(j, t->path, t->to, e, sizeof e) : vmj_gone(j, t->path, 1, e, sizeof e); break;
        default: {
            wchar_t *full = vmj_on_disk(j, t->path);
            const DWORD d = GetFileAttributesW(full);
            if (d != INVALID_FILE_ATTRIBUTES && d & FILE_ATTRIBUTE_DIRECTORY) vmj_take_all(j, t->path, full, 1);
            else rc = vmj_take(j, t->path, 1, e, sizeof e);
            free(full);
            break;
        }
        }
        if (rc && t->what & (VMJ_DELETED | VMJ_RENAMED)) vmj_trouble(j, t->path, e);      /* files are looked at once more at the end */
        else if (rc) vcol_log_emit(VCOL_LVL_WARN, VCOL_SUB_PORT, __FILE__, __LINE__, __func__, "a changed file could not be taken in yet: %s", e);
        vmj_task_free(t);
    }
}
static int vmj_by_name(const void *a, const void *b) { return vmj_compare(*(wchar_t *const *)a, *(wchar_t *const *)b); }
static void vmj_list_free(VmjList *l) { for (uint32_t k = 0; k < l->n; k++) free(l->name[k]); free(l->name); free(l->pattern); free(l); }
static HRESULT vmj_id(GUID *id) {                                     /* a random one (RFC 9562, version 4); not CoCreateGuid, which would need ole32 */
    if (v9_random_bytes(id, sizeof *id)) return E_FAIL;
    id->Data3 = (unsigned short)((id->Data3 & 0x0fff) | 0x4000); id->Data4[0] = (unsigned char)((id->Data4[0] & 0x3f) | 0x80);
    return S_OK;
}
static HRESULT CALLBACK vmj_begin(const VmjCall *c, const GUID *id) {
    Vmj *j = (Vmj *)c->own;
    VmtAttr a;
    VmtHandle *h;
    VmtEntry x;
    char e[300];
    int rc = VU_OK;
    VmjList *l = (VmjList *)box_xcalloc(sizeof *l);
    l->id = *id;
    if (!j->closing) {                                                /* at the end only what lies on the disk is to be seen */
        if ((rc = vmj_path(j, c->path, &a))) { free(l); return vmj_code(rc); }
        l->folder = a.no;
        if (!(rc = vmt_begin(j->m, a.no, 0, &h, e, sizeof e))) {
            for (uint64_t k = 0; (rc = vmt_entry(j->m, h, k, &x, e, sizeof e)) == 1; k++) {
                wchar_t *w = vmj_shown(&x) ? vmj_wide(x.name) : NULL;
                free(x.name);
                if (!w) continue;
                if (l->n == l->cap) { l->cap = l->cap ? 2 * l->cap : 64; wchar_t **q = (wchar_t **)box_xmalloc((size_t)l->cap * sizeof *q); if (l->n) memcpy(q, l->name, (size_t)l->n * sizeof *q); free(l->name); l->name = q; }
                l->name[l->n++] = w;
            }
            vmt_end(j->m, h, e, sizeof e);
        }
        if (rc) { vmt_forget(j->m, l->folder, 1); vmj_list_free(l); return vmj_code(rc); }
        if (l->n) qsort(l->name, l->n, sizeof *l->name, vmj_by_name);      /* Windows wants its own order */
        uint32_t n = 0;
        for (uint32_t k = 0; k < l->n; k++) if (n && !j->Compare(l->name[n - 1], l->name[k])) free(l->name[k]); else l->name[n++] = l->name[k];      /* two names that only differ in the case of letters: one of them */
        l->n = n;
    }
    pthread_mutex_lock(&j->mu); l->next = j->list; j->list = l; pthread_mutex_unlock(&j->mu);
    return S_OK;
}
static VmjList *vmj_list(Vmj *j, const GUID *id, int take) {
    pthread_mutex_lock(&j->mu);
    VmjList **q = &j->list, *l;
    while (*q && memcmp(&(*q)->id, id, sizeof *id)) q = &(*q)->next;
    l = *q;
    if (l && take) *q = l->next;
    pthread_mutex_unlock(&j->mu);
    return l;
}
static HRESULT CALLBACK vmj_end(const VmjCall *c, const GUID *id) {
    Vmj *j = (Vmj *)c->own;
    VmjList *l = vmj_list(j, id, 1);
    if (l) { if (l->folder) vmt_forget(j->m, l->folder, 1); vmj_list_free(l); }
    return S_OK;
}
static HRESULT CALLBACK vmj_get(const VmjCall *c, const GUID *id, PCWSTR pattern, HANDLE out) {
    Vmj *j = (Vmj *)c->own;
    VmjList *l = vmj_list(j, id, 0);                                  /* Windows asks for one listing from one thread at a time */
    if (!l) return E_INVALIDARG;
    if (c->flags & VMJ_RESTART || !l->pattern) {
        const size_t n = pattern ? wcslen(pattern) : 0;
        free(l->pattern);
        l->pattern = (wchar_t *)box_xcalloc((n + 1) * sizeof *l->pattern);
        if (n) memcpy(l->pattern, pattern, n * sizeof *l->pattern);
        l->at = 0;
    }
    for (uint32_t put = 0; l->at < l->n; l->at++) {
        VmtAttr a;
        VmjBasic b;
        char e[300], *s;
        if (*l->pattern && !j->Match(l->name[l->at], l->pattern)) continue;
        if (!(s = sys_narrow(l->name[l->at]))) continue;
        const int rc = vmt_lookup(j->m, l->folder, s, &a, e, sizeof e);
        free(s);
        if (rc) continue;                                             /* it has gone since */
        vmt_forget(j->m, a.no, 1);
        vmj_basic(j, &a, &b);
        const HRESULT r = j->Fill(l->name[l->at], &b, out);
        if (r == HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER)) return put ? S_OK : r;      /* the rest the next time */
        if (FAILED(r)) return r;
        put++;
    }
    return S_OK;
}
/* the copies on the disk go -> how many had to stay: open ones, and what is not in the .vcol file */
static uint32_t vmj_sweep(Vmj *j, const wchar_t *rel, const wchar_t *full, int folder) {
    const uint32_t below = folder ? vmj_each(j, rel, vmj_sweep) : 0;
    int state = VMJ_FULL, why = 0;
    if (below) return below;
    if (FAILED(j->State(full, &state))) return 1;
    if (state & (VMJ_FULL | VMJ_DIRTY)) {
        VmtAttr a;
        WIN32_FILE_ATTRIBUTE_DATA d;
        if (!j->write || vmj_path(j, rel, &a)) return 1;
        vmt_forget(j->m, a.no, 1);
        if (folder != (a.kind == VFS_FOLDER)) return 1;
        if (!folder && (!GetFileAttributesExW(full, GetFileExInfoStandard, &d) || !vmj_same(&a, (uint64_t)d.nFileSizeHigh << 32 | d.nFileSizeLow, vmj_ns(d.ftLastWriteTime)))) return 1;
        if (!FAILED(j->Delete(j->context, rel, VMJ_ALLOW_ALL, &why))) return 0;
        return !(folder ? RemoveDirectoryW(full) : DeleteFileW(full));
    }
    return FAILED(j->Delete(j->context, rel, j->write ? VMJ_ALLOW_ALL : VMJ_ALLOW, &why));
}
static wchar_t *vmj_full(const char *folder) {                        /* free() */
    wchar_t *w = sys_wide(folder), *r = NULL;
    const DWORD n = w ? GetFullPathNameW(w, 0, NULL, NULL) : 0;
    if (n) { r = (wchar_t *)box_xmalloc(((size_t)n + 1) * sizeof *r); if (!GetFullPathNameW(w, n, r, NULL)) { free(r); r = NULL; } }
    free(w);
    return r;
}
static HANDLE vmj_event(const wchar_t *full, int make) {              /* "end this mount", of this user and session */
    uint64_t h = 14695981039346656037ull;                             /* FNV-1a, letters of either case the same */
    wchar_t name[64];
    for (; *full; full++) { wchar_t c = *full; CharLowerBuffW(&c, 1); h = (h ^ (uint64_t)c) * 1099511628211ull; }
    swprintf(name, 64, L"Local\\vcol-mount-%08lx%08lx", (unsigned long)(h >> 32), (unsigned long)(h & 0xffffffffu));
    return make ? CreateEventW(NULL, TRUE, FALSE, name) : OpenEventW(EVENT_MODIFY_STATE, FALSE, name);
}
static int vmj_load(Vmj *j, char *err, size_t errlen) {
    j->lib = LoadLibraryExW(L"ProjectedFSLib.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!j->lib) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "the Projected File System of Windows is not switched on. An administrator does it once with: Enable-WindowsOptionalFeature -Online -FeatureName Client-ProjFS -NoRestart");
#define GET(field, name) do { FARPROC q = GetProcAddress(j->lib, name); if (!q) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "ProjectedFSLib.dll has no %s: Windows 10 of 2018 or later is needed", name); memcpy(&j->field, &q, sizeof q); } while (0)
    GET(Mark, "PrjMarkDirectoryAsPlaceholder"); GET(Start, "PrjStartVirtualizing"); GET(Stop, "PrjStopVirtualizing"); GET(Info, "PrjWritePlaceholderInfo"); GET(Data, "PrjWriteFileData");
    GET(Delete, "PrjDeleteFile"); GET(State, "PrjGetOnDiskFileState"); GET(Get, "PrjAllocateAlignedBuffer"); GET(Free, "PrjFreeAlignedBuffer"); GET(Fill, "PrjFillDirEntryBuffer");
    GET(Match, "PrjFileNameMatch"); GET(Compare, "PrjFileNameCompare");
#undef GET
    vmj_compare = j->Compare;
    return VU_OK;
}
int vfs_mount(const char *file, const char *folder, const VmtOpt *o, const volatile int *stop, void (*ready)(void *who), void *who, char *err, size_t errlen) {
    VU_ERR;
    if (!file || !folder) return FST_ARG("invalid argument");
    if (o && (o->allow_other || o->no_exec)) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "Windows cannot keep others out of such a folder, nor programs from starting: set the rights of the folder instead");
    Vmj j;
    const int before = VMJ_PRE_DELETE | VMJ_PRE_RENAME | VMJ_PRE_LINK | VMJ_PRE_FULL;
    VmjMapping map = {before, L""};
    VmjOptions opt = {0, 0, 0, &map, 1};
    const VmjCallbacks calls = {vmj_begin, vmj_end, vmj_get, vmj_info, vmj_data, vmj_name, vmj_notify, NULL};
    GUID id;
    HANDLE end = NULL;
    int made = 0, works = 0;
    pthread_t t;
    HRESULT r;
    memset(&j, 0, sizeof j);
    pthread_mutex_init(&j.mu, NULL); pthread_mutex_init(&j.todo_mu, NULL);
    j.last = &j.todo; j.write = !o || !o->read_only;
    if (j.write) map.bits |= VMJ_OPENED | VMJ_SHUT | VMJ_NEW | VMJ_OVER | VMJ_RENAMED | VMJ_CHANGED | VMJ_DELETED;
    wchar_t *root = j.root = vmj_full(folder);
    int rc = root ? vmj_load(&j, err, errlen) : FST_ARG("%s is no path", folder);
    if (rc) goto out;
    if (!(end = vmj_event(root, 1)) || GetLastError() == ERROR_ALREADY_EXISTS) { rc = vu_fail(err, errlen, VU_E_BUSY, "%s: something of Vcol is mounted there already", folder); goto out; }
    if ((rc = vmt_open(file, o, &j.m, err, errlen))) goto out;
    /* a folder of our own: Windows marks it, and the mark cannot be taken off again */
    if (!CreateDirectoryW(root, NULL)) { rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it cannot be made. The folder must not exist yet; it goes when the mount ends", folder); goto out; }
    made = 1;
    if (j.write && (!(j.more = CreateEventW(NULL, FALSE, FALSE, NULL)) || !(works = !pthread_create(&t, NULL, vmj_works, &j)))) { rc = vu_fail(err, errlen, VU_E_OTHER, "no thread can be started"); goto out; }
    if (FAILED(r = vmj_id(&id)) || FAILED(r = j.Mark(root, NULL, NULL, &id)) || FAILED(r = j.Start(root, &calls, &j, &opt, &j.context))) { rc = vu_fail(err, errlen, VU_E_OTHER, "the Projected File System: error 0x%08lx (it needs an NTFS disk)", (unsigned long)r); goto out; }
    if (ready) ready(who);
    while (!(stop && *stop) && WaitForSingleObject(end, 250) == WAIT_TIMEOUT) ;
    InterlockedExchange(&j.closing, 1);                               /* nobody changes anything any more */
    if (works) {
        InterlockedExchange(&j.done, 1); SetEvent(j.more);
        pthread_join(t, NULL);
        works = 0;
        vmj_each(&j, L"", vmj_take_all);                              /* what was open until now, or did not go in before */
    }
    const uint32_t left = vmj_each(&j, L"", vmj_sweep);
    for (VmjTask *x = j.tomb; x; x = x->next) { int why; j.Delete(j.context, x->path, VMJ_ALLOW_ALL, &why); }      /* the newest first: what lies in a folder before the folder */
    j.Stop(j.context);
    if (left) { made = 0; rc = vu_fail(err, errlen, VU_E_BUSY, "%s: %u files or folders in it are still open or not in the file system. They were left there%s%s", folder, left, j.bad ? ". The first: " : "", j.why); }
    else if (j.bad) rc = vu_fail(err, errlen, VU_E_OTHER, "%u changes could not be taken over. The first: %s", j.bad, j.why);
out:
    if (works) { InterlockedExchange(&j.done, 1); SetEvent(j.more); pthread_join(t, NULL); }
    if (made) RemoveDirectoryW(root);
    while (j.tomb) { VmjTask *x = j.tomb; j.tomb = x->next; vmj_task_free(x); }
    while (j.todo) { VmjTask *x = j.todo; j.todo = x->next; vmj_task_free(x); }
    while (j.open) { VmjOpen *x = j.open; j.open = x->next; free(x->path); free(x); }
    if (j.more) CloseHandle(j.more);
    free(j.known);
    while (j.list) { VmjList *l = j.list; j.list = l->next; vmj_list_free(l); }
    if (j.m) { char e[300] = ""; const int z = vmt_close(j.m, e, sizeof e); if (z && !rc) rc = vu_fail(err, errlen, z, "%s", e); }
    if (end) CloseHandle(end);
    if (j.lib) FreeLibrary(j.lib);
    pthread_mutex_destroy(&j.mu); pthread_mutex_destroy(&j.todo_mu);
    free(root);
    return rc;
}
int vfs_unmount(const char *folder, char *err, size_t errlen) {
    VU_ERR;
    wchar_t *root = folder ? vmj_full(folder) : NULL;
    HANDLE end = root ? vmj_event(root, 0) : NULL;
    free(root);
    if (!end) return vu_fail(err, errlen, VU_E_NOTFOUND, "%s is no mount of Vcol", folder ? folder : "");
    SetEvent(end);
    CloseHandle(end);
    return VU_OK;
}
int vfs_mounts(int (*each)(void *who, const char *file, const char *folder, int read_only), void *who, char *err, size_t errlen) {
    VU_ERR;
    (void)each; (void)who;
    return vu_fail(err, errlen, VU_E_UNSUPPORTED, "Windows keeps no list of these folders");
}
#elif !defined(__linux__) && !defined(__APPLE__)
static int vmo_no(char *err, size_t errlen) { return vu_fail(err, errlen, VU_E_UNSUPPORTED, "on this system a file system cannot be mounted yet. vcol fs reads and changes it without that"); }
int vfs_mount(const char *file, const char *folder, const VmtOpt *o, const volatile int *stop, void (*ready)(void *who), void *who, char *err, size_t errlen) { (void)file; (void)folder; (void)o; (void)stop; (void)ready; (void)who; return vmo_no(err, errlen); }
int vfs_unmount(const char *folder, char *err, size_t errlen) { (void)folder; return vmo_no(err, errlen); }
int vfs_mounts(int (*each)(void *who, const char *file, const char *folder, int read_only), void *who, char *err, size_t errlen) { (void)each; (void)who; return vmo_no(err, errlen); }
#endif
