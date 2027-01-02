/* pc_win.c: part of pc.c. Windows. Names go to the system as \\?\C:\a\b, so that it opens what the list named and nothing else: without that it takes blanks and dots away at the end, and knows devices in every folder */
#include <aclapi.h>
#include <shlobj.h>
#include <wchar.h>
#include <winioctl.h>
typedef struct { wchar_t *w; } PcDir;
static wchar_t *pcw_path(const char *path) {                          /* a whole name with "/" -> \\?\ .. free(), or NULL with errno */
    const int net = path[0] == '/' && path[1] == '/'; const char *s = net ? path + 2 : path; const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0); if (n <= 0) { errno = EILSEQ; return NULL; }
    wchar_t *w = (wchar_t *)edit_xmalloc(((size_t)n + 12) * sizeof *w); wcscpy(w, net ? L"\\\\?\\UNC\\" : L"\\\\?\\"); const size_t at = wcslen(w); MultiByteToWideChar(CP_UTF8, 0, s, -1, w + at, n);
    for (wchar_t *p = w + at; *p; p++) if (*p == L'/') *p = L'\\';
    return w;
}
static wchar_t *pcw_in(const wchar_t *dir, const wchar_t *name) {
    const size_t n = wcslen(dir), m = wcslen(name); wchar_t *w = (wchar_t *)edit_xmalloc((n + m + 2) * sizeof *w); wmemcpy(w, dir, n); w[n] = L'\\'; wmemcpy(w + n + (n && dir[n - 1] != L'\\'), name, m + 1); return w;
}
static int pcw_no(void) { errno = sys_errno_of(GetLastError()); return -1; }
static int64_t pcw_ms(FILETIME t) { const uint64_t v = (uint64_t)t.dwHighDateTime << 32 | t.dwLowDateTime; return v ? (int64_t)(v / 10000) - 11644473600000ll : 0; }
/* files in a cloud and packed ones have such a mark as well, and are files all the same: only the kinds that stand for another name are links */
static int pcw_kind(DWORD a, DWORD tag) {
    if (a & FILE_ATTRIBUTE_REPARSE_POINT) { if (tag & 0x20000000u) return PC_LINK; if (tag == 0x8000001Bu || (tag >= 0x80000023u && tag <= 0x80000026u)) return PC_OTHER; }      /* an app of the store; sockets, pipes and devices of WSL */
    return a & FILE_ATTRIBUTE_DIRECTORY ? PC_FOLDER : a & FILE_ATTRIBUTE_DEVICE ? PC_OTHER : PC_FILE;
}
#define PCW_CLOUD (0x00400000u | 0x00040000u | FILE_ATTRIBUTE_OFFLINE)      /* RECALL_ON_DATA_ACCESS, RECALL_ON_OPEN */
static void pcw_fill(PcEntry *e, DWORD a, DWORD tag, uint64_t size) {
    e->kind = (uint8_t)pcw_kind(a, tag); e->hidden = (a & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0; e->cloud = (a & PCW_CLOUD) != 0; e->mode = a; e->names = 1;
    if (e->kind == PC_FILE) { e->size = size; e->disk = e->cloud ? 0 : (size + 4095) & ~4095ull; }
    if (e->kind <= PC_FOLDER) e->may = e->kind == PC_FILE && (a & FILE_ATTRIBUTE_READONLY) ? PC_MAY_READ : PC_MAY_READ | PC_MAY_WRITE;      /* what the mark says. The rights are asked for one thing only (info): it means opening it */
    e->full = 1;
}
/* without reading it, and without following it */
static HANDLE pcw_look(const wchar_t *w) { return CreateFileW(w, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_NO_RECALL, NULL); }
static int pcw_entry(const wchar_t *w, PcEntry *e) {
    memset(e, 0, sizeof *e); HANDLE h = pcw_look(w); BY_HANDLE_FILE_INFORMATION i; FILE_ATTRIBUTE_TAG_INFO t; memset(&t, 0, sizeof t);
    if (h == INVALID_HANDLE_VALUE) {                                  /* pagefile.sys and others that the system holds: the list of the folder knows them */
        const DWORD no = GetLastError(); WIN32_FIND_DATAW f; HANDLE z; if ((no != ERROR_SHARING_VIOLATION && no != ERROR_ACCESS_DENIED) || (z = FindFirstFileW(w, &f)) == INVALID_HANDLE_VALUE) { errno = sys_errno_of(no); return -1; }
        FindClose(z); pcw_fill(e, f.dwFileAttributes, f.dwReserved0, (uint64_t)f.nFileSizeHigh << 32 | f.nFileSizeLow); e->mtime = pcw_ms(f.ftLastWriteTime); e->made = pcw_ms(f.ftCreationTime); e->opened = pcw_ms(f.ftLastAccessTime); return 0;
    }
    if (!GetFileInformationByHandle(h, &i)) { (void)pcw_no(); const int k = errno; CloseHandle(h); errno = k; return -1; }
    if (i.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) (void)GetFileInformationByHandleEx(h, FileAttributeTagInfo, &t, sizeof t);
    CloseHandle(h); pcw_fill(e, i.dwFileAttributes, t.ReparseTag, (uint64_t)i.nFileSizeHigh << 32 | i.nFileSizeLow); e->names = i.nNumberOfLinks; e->dev = i.dwVolumeSerialNumber; e->ino = (uint64_t)i.nFileIndexHigh << 32 | i.nFileIndexLow;
    e->mtime = pcw_ms(i.ftLastWriteTime); e->made = pcw_ms(i.ftCreationTime); e->opened = pcw_ms(i.ftLastAccessTime); return 0;
}
static int pcs_dir(const char *root, const char *rel, PcDir *d) {     /* each part is looked at, one below the other */
    d->w = pcw_path(root); if (!d->w) return -1;
    for (const char *p = rel; *p;) {
        const size_t n = strcspn(p, "/"); char *s = vu_dup(p, n); wchar_t *one = pcw_path(s); free(s); int e = 0; PcEntry x; if (!one) { free(d->w); d->w = NULL; return -1; }
        wchar_t *next = pcw_in(d->w, one + 4); free(one); free(d->w); d->w = next;      /* without \\?\ */
        if (pcw_entry(next, &x)) e = errno; else if (x.kind != PC_FOLDER) e = x.kind == PC_LINK ? ELOOP : ENOTDIR;
        if (e) { free(d->w); d->w = NULL; errno = e; return -1; }
        p += n + (p[n] == '/');
    }
    return 0;
}
static void pcs_shut(PcDir *d) { free(d->w); d->w = NULL; }
static wchar_t *pcw_at(const PcDir *d, const char *name) {            /* "." is the folder itself */
    if (!strcmp(name, ".")) return pcw_in(d->w, L"");
    wchar_t *one = pcw_path(name), *w = one ? pcw_in(d->w, one + 4) : NULL; free(one); return w;
}
static int pcs_entry(const PcDir *d, const char *name, PcEntry *e) { wchar_t *w = pcw_at(d, name); const int rc = w ? pcw_entry(w, e) : -1, k = errno; free(w); errno = k; return rc; }
static int pcs_read(const PcDir *d, int hidden, const volatile int *stop, PcNames *l) {
    wchar_t *w = pcw_in(d->w, L"*"); WIN32_FIND_DATAW f; HANDLE h = FindFirstFileExW(w, FindExInfoBasic, &f, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH); free(w);
    if (h == INVALID_HANDLE_VALUE) { if (GetLastError() == ERROR_FILE_NOT_FOUND) return 0; return pcw_no(); }      /* the top of an empty drive */
    int e = 0; do {
        if (f.cFileName[0] == L'.' && (!f.cFileName[1] || (f.cFileName[1] == L'.' && !f.cFileName[2]))) continue;
        PcEntry x; memset(&x, 0, sizeof x); pcw_fill(&x, f.dwFileAttributes, f.dwReserved0, (uint64_t)f.nFileSizeHigh << 32 | f.nFileSizeLow); if (x.hidden && !hidden) continue;
        x.mtime = pcw_ms(f.ftLastWriteTime); char s[1100]; const int n = WideCharToMultiByte(CP_UTF8, 0, f.cFileName, -1, s, sizeof s, NULL, NULL); if (n > 1) pc_entry_add(l, s, (size_t)n - 1, &x);
        if (!(l->n & 4095) && v9_told(stop)) { e = EINTR; break; }
    } while (FindNextFileW(h, &f));
    if (!e && GetLastError() != ERROR_NO_MORE_FILES) { (void)pcw_no(); e = errno; }
    FindClose(h); errno = e; return e ? -1 : 0;
}
static char *pcs_link(const PcDir *d, const char *name) {             /* free(), or NULL */
    wchar_t *w = pcw_at(d, name); char *o = w ? sys_link_of(w) : NULL; free(w); return o;
}
/* ---- for copy.c. A file is an open number on every system, and lies in an open folder */
#define PCW_ALL (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)
static int pcs_still(int fd, uint64_t *size, int64_t *ns) {
    BY_HANDLE_FILE_INFORMATION i; if (!GetFileInformationByHandle((HANDLE)_get_osfhandle(fd), &i)) return pcw_no();
    *size = (uint64_t)i.nFileSizeHigh << 32 | i.nFileSizeLow; *ns = ((int64_t)((uint64_t)i.ftLastWriteTime.dwHighDateTime << 32 | i.ftLastWriteTime.dwLowDateTime) - 116444736000000000ll) * 100; return 0;
}
/* for reading: this very file. It is opened the usual way, since packed files and those in a cloud come right only so; that no link took its place meanwhile is seen by its number */
static int pcs_take(const PcDir *d, const char *name, const PcEntry *was, int64_t *ns) {
    PcEntry x; wchar_t *w = pcw_at(d, name); if (!w) return -1;
    if (pcw_entry(w, &x)) { const int k = errno; free(w); errno = k; return -1; }
    if (x.kind != PC_FILE) { free(w); errno = x.kind == PC_LINK ? ELOOP : EINVAL; return -1; }
    HANDLE h = CreateFileW(w, GENERIC_READ, PCW_ALL, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL); BY_HANDLE_FILE_INFORMATION i; free(w); if (h == INVALID_HANDLE_VALUE) return pcw_no();
    if (!GetFileInformationByHandle(h, &i)) { (void)pcw_no(); const int k = errno; CloseHandle(h); errno = k; return -1; }
    const uint64_t ino = (uint64_t)i.nFileIndexHigh << 32 | i.nFileIndexLow; if ((x.ino && ino != x.ino) || (was->ino && ino != was->ino)) { CloseHandle(h); errno = EBUSY; return -1; }
    const int fd = _open_osfhandle((intptr_t)h, _O_RDONLY | _O_BINARY); uint64_t size; if (fd < 0) { CloseHandle(h); errno = EMFILE; return -1; }
    (void)pcs_still(fd, &size, ns); return fd;
}
static int pcs_new(const PcDir *d, const char *name) {
    wchar_t *w = pcw_at(d, name); if (!w) return -1;
    HANDLE h = CreateFileW(w, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL); free(w); if (h == INVALID_HANDLE_VALUE) return pcw_no();
    const int fd = _open_osfhandle((intptr_t)h, _O_RDWR | _O_BINARY); if (fd < 0) { CloseHandle(h); errno = EMFILE; } return fd;
}
static int pcs_gone(const PcDir *d, const char *name) { wchar_t *w = pcw_at(d, name); if (!w) return -1; (void)SetFileAttributesW(w, FILE_ATTRIBUTE_NORMAL); const int ok = DeleteFileW(w) != 0; if (!ok) (void)pcw_no(); free(w); return ok ? 0 : -1; }
static int pcs_folder(const PcDir *d, const char *name) { wchar_t *w = pcw_at(d, name); if (!w) return -1; const int ok = CreateDirectoryW(w, NULL) != 0; if (!ok) (void)pcw_no(); free(w); return ok ? 0 : -1; }
static int pcs_link_new(const PcDir *d, const char *name, const char *target, int folder) {      /* only with the developer mode or as an administrator */
    wchar_t *w = pcw_at(d, name), *t = NULL; const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, target, -1, NULL, 0); int ok = 0; if (!w) return -1;
    if (n > 0) { t = (wchar_t *)edit_xmalloc((size_t)n * sizeof *t); MultiByteToWideChar(CP_UTF8, 0, target, -1, t, n); for (wchar_t *p = t; *p; p++) if (*p == L'/') *p = L'\\'; ok = CreateSymbolicLinkW(w, t, (folder ? 1u : 0u) | 2u) != 0; }
    if (!ok) (void)pcw_no();
    free(w); free(t); return ok ? 0 : -1;
}
static int pcs_twin(const PcDir *d, const char *name, const PcDir *to, const char *as) { wchar_t *a = pcw_at(d, name), *b = pcw_at(to, as); const int ok = a && b && CreateHardLinkW(b, a, NULL); if (a && b && !ok) (void)pcw_no(); free(a); free(b); return ok ? 0 : -1; }
static int pcs_name(const PcDir *d, const char *from, const char *to, int over) {
    wchar_t *a = pcw_at(d, from), *b = pcw_at(d, to); const int ok = a && b && MoveFileExW(a, b, MOVEFILE_WRITE_THROUGH | (over ? MOVEFILE_REPLACE_EXISTING : 0)); if (a && b && !ok) (void)pcw_no(); free(a); free(b); return ok ? 0 : -1;
}
static int pcs_letters(const PcEntry *e) { return e->mode & FILE_ATTRIBUTE_READONLY && e->kind == PC_FILE ? 0444 : -1; }
static void pcw_seal(HANDLE h, int64_t ns, int locked) {
    FILE_BASIC_INFO b; memset(&b, 0, sizeof b); b.LastWriteTime.QuadPart = ns / 100 + 116444736000000000ll; if (b.LastWriteTime.QuadPart <= 0) b.LastWriteTime.QuadPart = 0;
    if (locked) b.FileAttributes = FILE_ATTRIBUTE_READONLY;
    (void)SetFileInformationByHandle(h, FileBasicInfo, &b, sizeof b);
}
static void pcs_seal(int fd, int64_t ns, int letters, int folder) { pcw_seal((HANDLE)_get_osfhandle(fd), ns, !folder && letters >= 0 && !(letters & 0222)); }
static void pcs_folder_seal(const PcDir *d, const char *name, int64_t ns, int letters) {
    (void)letters; wchar_t *w = pcw_at(d, name); HANDLE h = w ? CreateFileW(w, FILE_WRITE_ATTRIBUTES, PCW_ALL, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL) : INVALID_HANDLE_VALUE; free(w);
    if (h != INVALID_HANDLE_VALUE) { pcw_seal(h, ns, 0); CloseHandle(h); }
}
static void pcs_settle(const PcDir *d) { (void)d; }                   /* MOVEFILE_WRITE_THROUGH did it */
static void pcs_hurry(int fd) { (void)fd; }
static void pcs_unread(int fd) { (void)fd; }
static int pcs_clone(int from, int to) { (void)from; (void)to; errno = ENOSYS; return -1; }
static wchar_t *pcw_mark(const PcDir *d, const char *name) { wchar_t *w = pcw_at(d, name), *q; if (!w) return NULL; q = (wchar_t *)edit_xmalloc((wcslen(w) + 20) * sizeof *q); wcscpy(q, w); wcscat(q, L":Zone.Identifier"); free(w); return q; }
/* of the second streams only the mark that a file came from the internet goes along; in Vcol it is user.Zone.Identifier */
static void pcs_attrs(const PcDir *d, const char *name, int fd, void (*each)(void *who, const char *name, const uint8_t *p, size_t n), void *who) {
    (void)fd; wchar_t *q = pcw_mark(d, name); uint8_t b[4096]; DWORD n = 0; HANDLE h = q ? CreateFileW(q, GENERIC_READ, PCW_ALL, NULL, OPEN_EXISTING, 0, NULL) : INVALID_HANDLE_VALUE; free(q); if (h == INVALID_HANDLE_VALUE) return;
    if (ReadFile(h, b, sizeof b, &n, NULL) && n) each(who, "user.Zone.Identifier", b, n);
    CloseHandle(h);
}
static int pcs_attr_put(const PcDir *d, const char *name, int fd, const char *as, const uint8_t *p, size_t n) {
    (void)fd; if (strcmp(as, "user.Zone.Identifier")) { errno = ENOTSUP; return -1; }
    wchar_t *q = pcw_mark(d, name); DWORD z = 0; HANDLE h = q ? CreateFileW(q, GENERIC_WRITE, PCW_ALL, NULL, CREATE_ALWAYS, 0, NULL) : INVALID_HANDLE_VALUE; free(q); if (h == INVALID_HANDLE_VALUE) return pcw_no();
    const int ok = WriteFile(h, p, (DWORD)n, &z, NULL) && z == n; if (!ok) (void)pcw_no(); CloseHandle(h); return ok ? 0 : -1;
}
static wchar_t *pcw_from_here(const char *path) {                    /* "src", "..", "/x" and "C:x" depend on where the program stands: \\?\ knows nothing of that, so the system says the whole name first */
    if ((path[0] && path[1] == ':' && (!path[2] || path[2] == '/' || path[2] == '\\')) || ((path[0] == '/' || path[0] == '\\') && path[1] == path[0])) return pcw_path(path);
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0); if (n <= 0) { errno = EILSEQ; return NULL; }
    wchar_t *w = (wchar_t *)edit_xmalloc((size_t)n * sizeof *w); MultiByteToWideChar(CP_UTF8, 0, path, -1, w, n); const DWORD m = GetFullPathNameW(w, 0, NULL, NULL); wchar_t *o = (wchar_t *)edit_xcalloc(((size_t)m + 1) * sizeof *o);
    if (!m || GetFullPathNameW(w, m, o, NULL) >= m) { (void)pcw_no(); free(w); free(o); return NULL; }
    free(w); char *s = sys_narrow(o); free(o); if (!s) return NULL;
    for (char *c = s; *c; c++) if (*c == '\\') *c = '/';
    wchar_t *r = pcw_path(s); free(s); return r;
}
static char *pcs_real(const char *path) {                             /* with "/", drives as "C:". free(), or NULL */
    wchar_t *w = pcw_from_here(path), *o = NULL; HANDLE h = w ? CreateFileW(w, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_NO_RECALL, NULL) : INVALID_HANDLE_VALUE; free(w);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    o = (wchar_t *)edit_xcalloc(32800 * sizeof *o); const DWORD n = GetFinalPathNameByHandleW(h, o, 32768, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS); CloseHandle(h); char *r = NULL;
    if (n && n < 32768) { const wchar_t *p = o; if (!wcsncmp(p, L"\\\\?\\UNC\\", 8)) { o[6] = L'\\'; p = o + 6; } else if (!wcsncmp(p, L"\\\\?\\", 4)) p += 4; r = sys_narrow(p); }      /* \\server\share */
    free(o); if (!r) return NULL;
    for (char *p = r; *p; p++) if (*p == '\\') *p = '/';
    const size_t z = strlen(r); if (z && r[z - 1] == '/') r[z - 1] = 0;
    return r;
}
static int pcw_may(const wchar_t *w, DWORD what) { HANDLE h = CreateFileW(w, what, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_NO_RECALL, NULL); if (h == INVALID_HANDLE_VALUE) return 0; CloseHandle(h); return 1; }
static void pcs_more(const PcDir *d, const char *name, const PcEntry *e, WJBuf *out) {
    wchar_t *w = pcw_at(d, name); uint64_t disk = e->disk; if (!w) { vu_s(out, ",\"streams\":[],\"from_internet\":false"); return; }
    if (e->kind == PC_FILE && !e->cloud) { DWORD hi = 0; SetLastError(0); const DWORD lo = GetCompressedFileSizeW(w, &hi); if (lo != INVALID_FILE_SIZE || !GetLastError()) disk = e->mode & (FILE_ATTRIBUTE_COMPRESSED | FILE_ATTRIBUTE_SPARSE_FILE) ? (uint64_t)hi << 32 | lo : disk; }
    vu_f(out, ",\"made_ms\":%lld,\"opened_ms\":%lld,\"disk_size\":%llu,\"names\":%u", (long long)e->made, (long long)e->opened, VU_U(disk), e->names);
    PSID who = NULL; PSECURITY_DESCRIPTOR sd = NULL; char *owner = NULL;
    if (!GetNamedSecurityInfoW(w, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &who, NULL, NULL, NULL, &sd) && who) { wchar_t n[260], m[260]; DWORD a = 260, b = 260; SID_NAME_USE u; if (LookupAccountSidW(NULL, who, n, &a, m, &b, &u)) owner = sys_narrow(n); }
    if (sd) LocalFree(sd);
    vu_s(out, ",\"owner\":"); vu_q(out, owner ? owner : ""); free(owner);
    const int r = e->kind > PC_FOLDER || e->cloud || pcw_may(w, GENERIC_READ), c = e->kind > PC_FOLDER ? 0 : pcw_may(w, e->kind == PC_FOLDER ? FILE_ADD_FILE : FILE_WRITE_DATA);
    vu_s(out, ",\"rights\":"); vu_q(out, r ? c ? "read, change" : "read" : c ? "change" : "none");
    static const struct { DWORD a; const char *w; } is[] = {{FILE_ATTRIBUTE_READONLY, "read only"}, {FILE_ATTRIBUTE_HIDDEN, "hidden"}, {FILE_ATTRIBUTE_SYSTEM, "system"}, {FILE_ATTRIBUTE_COMPRESSED, "packed"}, {FILE_ATTRIBUTE_ENCRYPTED, "encrypted"}, {FILE_ATTRIBUTE_SPARSE_FILE, "with holes"}}; int some = 0;
    vu_s(out, ",\"marks\":["); for (size_t k = 0; k < sizeof is / sizeof *is; k++) if (e->mode & is[k].a) { if (some++) vu_s(out, ","); vu_q(out, is[k].w); }
    vu_s(out, "],\"streams\":["); WIN32_FIND_STREAM_DATA f; some = 0; int from = 0; HANDLE h = e->kind > PC_FOLDER || e->cloud ? INVALID_HANDLE_VALUE : FindFirstStreamW(w, FindStreamInfoStandard, &f, 0);
    if (h != INVALID_HANDLE_VALUE) {
        do {                                                          /* ":name:$DATA"; "::$DATA" are the bytes of the file */
            wchar_t *s = f.cStreamName + (*f.cStreamName == L':'), *z = wcschr(s, L':'); if (z) *z = 0;
            if (!*s) continue;
            char *t = sys_narrow(s); vu_s(out, some++ ? ",{\"name\":" : "{\"name\":"); vu_q(out, t ? t : ""); vu_f(out, ",\"size\":%llu}", VU_U((uint64_t)f.StreamSize.QuadPart)); free(t);
            if (!wcscmp(s, L"Zone.Identifier")) {
                wchar_t *q = (wchar_t *)edit_xmalloc((wcslen(w) + 20) * sizeof *q); wcscpy(q, w); wcscat(q, L":Zone.Identifier"); char b[300]; DWORD n = 0; HANDLE y = CreateFileW(q, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL); free(q);
                if (y != INVALID_HANDLE_VALUE) { if (!ReadFile(y, b, sizeof b - 1, &n, NULL)) n = 0; CloseHandle(y); }
                b[n] = 0; const char *p = strstr(b, "ZoneId="); from |= p && atoi(p + 7) >= 3;
            }
        } while (FindNextStreamW(h, &f));
        FindClose(h);
    }
    vu_f(out, "],\"from_internet\":%s", from ? "true" : "false"); free(w);
}
static void pcs_drives(void) {                                        /* only what the system knows without asking a drive */
    static const GUID id[] = {{0x5E6C858F, 0x0E22, 0x4760, {0x9A, 0xFE, 0xEA, 0x33, 0x17, 0xB6, 0x71, 0x73}}, {0xFDD39AD0, 0x238F, 0x46AF, {0xAD, 0xB4, 0x6C, 0x85, 0x48, 0x03, 0x69, 0xC7}}, {0x374DE290, 0x123F, 0x4565, {0x91, 0x64, 0x39, 0xC4, 0x92, 0x5E, 0x46, 0x7B}},
        {0xB4BFCC3A, 0xDB2C, 0x424C, {0xB0, 0x29, 0x7F, 0xE9, 0x9A, 0x87, 0xC6, 0x41}}, {0x33E28130, 0x4E1E, 0x4676, {0x83, 0x5A, 0x98, 0x39, 0x5C, 0x3B, 0xC3, 0xBB}}, {0x4BD8D571, 0x6D19, 0x48D3, {0xBE, 0x97, 0x42, 0x22, 0x20, 0x08, 0x0E, 0x43}}, {0x18989B1D, 0x99B5, 0x455B, {0x84, 0x1C, 0xAB, 0x7C, 0x74, 0xE4, 0xDD, 0xFC}}};      /* Profile, Documents, Downloads, Desktop, Pictures, Music, Videos */
    static const char *const as[] = {"home", "documents", "downloads", "desktop", "pictures", "music", "videos"};
    for (uint32_t k = 0; k < 7; k++) {
        wchar_t *w = NULL; char *p = SHGetKnownFolderPath(&id[k], 0, NULL, &w) == S_OK ? sys_narrow(w) : NULL; CoTaskMemFree(w); if (!p) continue;
        for (char *q = p; *q; q++) if (*q == '\\') *q = '/';
        const char *last = strrchr(p, '/'); if (last && last[1]) pc_drive(p, last + 1, "place", as[k], PC_FIRST + k);
        free(p);
    }
    const DWORD all = GetLogicalDrives();
    for (uint32_t k = 0; k < 26; k++) if (all >> k & 1) {
        const wchar_t top[] = {(wchar_t)(L'A' + k), L':', L'\\', 0}; const char name[] = {(char)('A' + k), ':', 0}; const UINT t = GetDriveTypeW(top); if (t == DRIVE_NO_ROOT_DIR) continue;
        pc_drive(name, name, t == DRIVE_REMOVABLE ? "usb" : t == DRIVE_REMOTE ? "network" : t == DRIVE_CDROM ? "cd" : "disk", "", 910 + k);
    }
    HKEY l, one; if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Lxss", 0, KEY_READ, &l)) return;      /* the Linux systems of WSL. Asking wsl.exe would start a program */
    for (DWORD k = 0; k < 100; k++) {
        wchar_t key[80], n[120]; DWORD z = 80, m = sizeof n - 2, type = 0; memset(n, 0, sizeof n); if (RegEnumKeyExW(l, k, key, &z, NULL, NULL, NULL, NULL)) break;
        if (RegOpenKeyExW(l, key, 0, KEY_READ, &one)) continue;
        if (!RegQueryValueExW(one, L"DistributionName", NULL, &type, (BYTE *)n, &m) && type == REG_SZ && *n && wcsncmp(n, L"docker-desktop", 14)) { char *s = sys_narrow(n), *p = s ? vu_join("//wsl.localhost/", s) : NULL; if (p) pc_drive(p, s, "linux", "", 0); free(s); free(p); }
        RegCloseKey(one);
    }
    RegCloseKey(l);
}
static int pcs_ask(const char *path, const char *kind, PcFacts *f) {
    DWORD was; SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &was);      /* no window "insert a disk" */
    wchar_t *s = sys_wide(path), *w = s ? pcw_in(s, L"") : NULL, top[300] = L"", label[80] = L"", sys[40] = L""; free(s); if (!w) return -1;
    ULARGE_INTEGER a, n; DWORD flags = 0; a.QuadPart = n.QuadPart = 0;
    if (!GetVolumePathNameW(w, top, 300)) { free(w); return -1; }
    free(w); if (!GetVolumeInformationW(top, label, 80, NULL, NULL, &flags, sys, 40)) { const DWORD e = GetLastError(); return e == ERROR_NOT_READY || e == ERROR_UNRECOGNIZED_VOLUME || !strcmp(kind, "cd") ? 1 : -1; }
    if (!GetDiskFreeSpaceExW(top, &a, &n, NULL)) a.QuadPart = n.QuadPart = 0;
    f->size = n.QuadPart; f->free = a.QuadPart; f->read_only = (flags & FILE_READ_ONLY_VOLUME) != 0;
    char *t = sys_narrow(label), *u = sys_narrow(sys); snprintf(f->label, sizeof f->label, "%s", t && vk()->utf8((const uint8_t *)t, strlen(t)) && strlen(t) < sizeof f->label ? t : ""); snprintf(f->system, sizeof f->system, "%s", u ? u : ""); free(t); free(u); return 0;
}
