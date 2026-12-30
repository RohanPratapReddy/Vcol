/* names.c: the names that Vcol keeps for files of its own (vcol.h, vcol_name_free): exactly "Config.vcol", the settings of a folder, and every name that ends in ".pkg.vcol", a package. Data never get
 * one of them. Compared exactly, so config.vcol and x.PKG.vcol are ordinary names; but where the system finds a kept file under another spelling (capitals, short names, a dot at the end), the file that
 * is there says by byte 53 of its header what it is, and is not written over.
 *
 * Asked twice: by every call at its beginning, before it reads or writes anything, and in vfile.c when a file really gets its name, for whatever has forgotten to ask. */
enum { NAME_CONFIG = 1, NAME_PACKAGE = 2 };
#define NAME_SAYS_CONFIG "Config.vcol is kept by Vcol for its own files. Take another name"
#define NAME_SAYS_PACKAGE "names ending in .pkg.vcol are for packages. Take another name"
static __thread int name_own;                                         /* > 0: this thread writes a file of settings or a package, or gives a file another name than such a one */

/* the last part of a path, without what stands behind the name of a file (a table in it, 0x1f; bytes that another program hands out, 0x1e). win: as Windows reads it: also \, no stream, no dots and blanks at
 * the end */
static int name_kind_of(const char *path, int win) {
    static const char config[] = "Config.vcol", package[] = ".pkg.vcol";
    size_t a = 0, z = strcspn(path, "\x1f\x1e");
    for (size_t k = 0; k < z; k++) if (path[k] == '/' || (win && (path[k] == '\\' || (k == 1 && path[k] == ':')))) a = k + 1;
    if (win) {
        for (size_t k = a; k < z; k++) if (path[k] == ':') { z = k; break; }
        while (z > a && (path[z - 1] == '.' || path[z - 1] == ' ')) z--;
    }
    const size_t n = z - a, nc = sizeof config - 1, np = sizeof package - 1;
    return n == nc && !memcmp(path + a, config, nc) ? NAME_CONFIG : n >= np && !memcmp(path + z - np, package, np) ? NAME_PACKAGE : 0;
}
/* the same for this system, and for what a link leads to, also when nothing is there yet */
static int name_kind(const char *path) {
#ifdef _WIN32
    return name_kind_of(path, 1);
#else
    int is = name_kind_of(path, 0);
    char at[4096], to[4096];
    size_t n = strcspn(path, "\x1f\x1e");
    if (is || !n || n >= sizeof at) return is;
    memcpy(at, path, n); at[n] = 0;
    for (int k = 0; k < 40 && !is; k++) {
        const ssize_t m = readlink(at, to, sizeof to - 1);
        if (m <= 0) return 0;
        to[m] = 0;
        char *cut = strrchr(at, '/');
        const size_t d = to[0] == '/' || !cut ? 0 : (size_t)(cut - at) + 1;
        if (d + (size_t)m >= sizeof at) return 0;
        memcpy(at + d, to, (size_t)m + 1);
        is = name_kind_of(at, 0);
    }
    return is;
#endif
}
/* what the first bytes of a file say it is: settings, a package or a part of one; 0: something else */
static int name_kind_bytes(const uint8_t *p, size_t n) {
    if (n < VCOL_HDR_PREFIX_LEN || !vcol_hdr_magic_ok(p) || !vcol_hdr_version_ok(p + VCOL_HDR_MAGIC_LEN)) return 0;
    return p[VCOL_OFF_SORT] == VCOL_SORT_CONFIG ? NAME_CONFIG : p[VCOL_OFF_SORT] == VCOL_SORT_PACKAGE || p[VCOL_OFF_SORT] == VCOL_SORT_PART ? NAME_PACKAGE : 0;
}
static int name_kind_there(const char *path) {
    uint8_t p[VCOL_HDR_PREFIX_LEN];
    V9Stat st;
    if (strpbrk(path, "\x1f\x1e") || v9_stat(path, &st) || !V9_ISREG(st.st_mode)) return 0;      /* a pipe is not opened just to look */
    const int fd = v9_open(path, O_RDONLY | O_CLOEXEC | O_BINARY);
    if (fd < 0) return 0;
    const int64_t n = v9_pread(fd, p, sizeof p, 0);
    v9_close_fd(fd);
    return n == (int64_t)sizeof p ? name_kind_bytes(p, sizeof p) : 0;
}
static int name_says(int kind, const char *path, char *err, size_t errlen) {
    if (!kind) return VU_OK;
    if (err && errlen) snprintf(err, errlen, "%.*s: %s", (int)strcspn(path, "\x1f\x1e"), path, kind == NAME_CONFIG ? NAME_SAYS_CONFIG : NAME_SAYS_PACKAGE);
    return VU_E_ARG;
}
int vcol_name_free(const char *path, char *err, size_t errlen) {
    if (!path || name_own) return VU_OK;
    const int e = errno, is = name_kind(path), rc = name_says(is ? is : name_kind_there(path), path, err, errlen);
    errno = rc ? EINVAL : e;
    return rc;
}
/* May the file of this name be changed where it stands? Not data that were called so before the name was kept */
static int name_change(const char *path, char *err, size_t errlen) { return name_own ? VU_OK : name_says(name_kind(path), path, err, errlen); }
/* where a file gets its name: 0, or -1 with EINVAL */
static int name_gate(const char *path) {
    if (name_own || !name_kind(path)) return 0;
    errno = EINVAL;
    return -1;
}
/* An unpacked file, whole, as `now`; it is to be called `path`. A kept name is only for a file that is of this kind by its own bytes, and only such a file takes the place of one */
static int name_fits(const char *now, const char *path) {
    int want = name_kind(path);
    if (!want && strcmp(now, path)) want = name_kind_there(path);
    return !want || name_kind_there(now) == want;
}
