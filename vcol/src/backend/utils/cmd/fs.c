/* fs.c: the commands vcol fs, mount, unmount and mounts (../../fs/fs.h, ../../fs/mount/mount.h). cmd/cmd.c includes it behind addon.c.
 *
 * Paths inside the file begin with '/'. --user says as whom; without it the administrator of the file system, who is whoever has the file. That is no protection against that person: fs.h. */
#include "../../fs/fs.h"
#include "../../fs/mount/mount.h"
#ifndef _WIN32
#include <sys/stat.h>
#endif

#define O_FS {0, "user", CO_TEXT, "NAME", "as this user, a name or a number"}, {'r', "recursive", CO_FLAG, NULL, "rm: a folder with all that is in it"}, {'f', "force", CO_FLAG, NULL, "mv: replace what is there; get: replace a file"}, \
    {'s', "symbolic", CO_FLAG, NULL, "ln: a link by name"}, {0, "mode", CO_TEXT, "MODE", "make: linux, mask8 or mask16"}, {0, "delete", CO_FLAG, NULL, "attr, tenant, member: take it away"}, \
    {0, "tenant", CO_TEXT, "NAME", "user-add: whose user it is"}, {0, "kind", CO_TEXT, "KIND", "user-add: user, group or role"}, {0, "signin", CO_NUM, "N", "user-add: who signs in at vcol app as this user, a number of vcol users"}, {0, "bytes", CO_NUM, "SIZE", "tenant: at most so much"}, \
    {0, "entries", CO_NUM, "N", "tenant: at most so many files and folders"}, {0, "suspend", CO_FLAG, NULL, "user, tenant: no rights until --resume"}, {0, "resume", CO_FLAG, NULL, "user, tenant: as before"}, \
    {0, "below", CO_TEXT, "WHERE", "rule: this, below or both"}, {0, "quick", CO_FLAG, NULL, "check: without unpacking the bytes"}, {0, "gap", CO_NUM, "SECONDS", "keep: one version at most in so many seconds (60)"}
#define O_MOUNT {0, "read-only", CO_FLAG, NULL, "nothing can be changed"}, {0, "sync", CO_FLAG, NULL, "every write is on the disk when it returns: safe and slow"}, \
    {0, "allow-other", CO_FLAG, NULL, "other users of this computer get in, too, and may do all that --user may do"}, {0, "no-exec", CO_FLAG, NULL, "no programs are started from it"}, {0, "user", CO_TEXT, "NAME", "as this user of the file system"}

static const char c_fs_help[] =
    "  vcol fs docs.vcol make [--mode mask16]              a new file system in a new file\n"
    "  vcol fs docs.vcol put notes /notes                  a file, or a folder with all in it\n"
    "  vcol fs docs.vcol ls /notes | stat /a | cat /a.txt | get /notes out\n"
    "  vcol fs docs.vcol mkdir /b | mv /a /b/a | ln /a /c | rm -r /notes\n"
    "  vcol fs docs.vcol chmod 640 /a | chown anna:staff /a | attr /a user.note hello\n"
    "  vcol fs docs.vcol keep 20 | save /a | versions /a | old /a 3 | restore /a 3 | forget /a 3\n"
    "  vcol fs docs.vcol user-add anna | member anna staff | users | why /a anna\n"
    "  vcol fs docs.vcol rule /a anna grant read,write | rules /a | rule-rm /a 40\n"
    "  vcol fs docs.vcol tenant acme --bytes 10G | tenants\n"
    "  vcol fs docs.vcol data-files 4G                     further bytes go into files of this size in docs.vcol.data\n"
    "  vcol fs docs.vcol log read,change,must              what goes into the audit trail (VCOL_AUDIT=FILE); must: no trail, no access. log off\n"
    "  vcol fs docs.vcol check | alike | join | clean      alike: what is the same in similar files is kept once. clean: gives the room back\n\n"
    "chmod takes the letters of Linux (640), or three masks of 8 or 16 bits: 8:3F3131, 16:FFFF11311131.\n"
    "Rights: read write append delete execute export write-acl audit read-meta write-meta lock rename discover delegate read-acl own all.";

typedef struct { const CArgs *a; Vfs *v; char err[512]; uint64_t files, bytes, all; int rc; VfsItem *item; uint32_t nitem; uint64_t waits; uint8_t *buf; } CFs;      /* all: bytes that there are to do. item: what c_fs_put has read and not stored yet */
static int c_fs_bad(CFs *f, int r) { return r ? c_say(r, "%s", *f->err ? f->err : "it failed") : CX_OK; }
#define FS_CALL(call) c_fs_bad(f, (call))
#define FS_ERR f->err, sizeof f->err

/* ---- names of users, tenants and rights */
typedef struct { const char *name; uint64_t id, tenant; int found; } CFsWho;
static int c_fs_who_is(void *who, const VfsPrincipal *p) { CFsWho *w = (CFsWho *)who; if (!strcmp(p->name, w->name)) { w->found++; w->id = p->id; } return 0; }
static int c_fs_tenant_is(void *who, const VfsTenant *t) { CFsWho *w = (CFsWho *)who; if (!strcmp(t->name, w->name)) { w->found++; w->id = t->id; } return 0; }
static int c_fs_who(CFs *f, const char *name, int tenant, uint64_t *id) {
    CFsWho w = {name, 0, 0, 0};
    if (*name && strspn(name, "0123456789") == strlen(name)) { *id = strtoull(name, NULL, 10); return CX_OK; }
    const int r = tenant ? vfs_tenants(f->v, c_fs_tenant_is, &w, FS_ERR) : vfs_principals(f->v, c_fs_who_is, &w, FS_ERR);
    if (r) return c_fs_bad(f, r);
    if (!w.found) return c_say(VU_E_NOTFOUND, "there is no %s '%s'", tenant ? "tenant" : "user or group", name);
    if (w.found > 1) return c_say(VU_E_ARG, "several have the name '%s', in different tenants: say the number that vcol fs FILE users shows", name);
    *id = w.id;
    return CX_OK;
}
static const struct { const char *name; uint16_t bit; } c_fs_rights[] = {{"read", VFS_READ}, {"write", VFS_WRITE}, {"append", VFS_APPEND}, {"delete", VFS_DELETE}, {"execute", VFS_EXECUTE}, {"export", VFS_EXPORT},
    {"write-acl", VFS_WRITE_ACL}, {"audit", VFS_AUDIT}, {"read-meta", VFS_READ_META}, {"write-meta", VFS_WRITE_META}, {"lock", VFS_LOCK}, {"rename", VFS_RENAME}, {"discover", VFS_DISCOVER}, {"delegate", VFS_DELEGATE},
    {"read-acl", VFS_READ_ACL}, {"own", VFS_OWN}, {"all", VFS_ALL}};
#define C_FS_RIGHTS (sizeof c_fs_rights / sizeof *c_fs_rights)
static int c_fs_mask(const char *s, uint16_t *out) {
    *out = 0;
    while (*s) {
        const size_t n = strcspn(s, ",");
        size_t k = 0;
        while (k < C_FS_RIGHTS && (strlen(c_fs_rights[k].name) != n || memcmp(c_fs_rights[k].name, s, n))) k++;
        if (k == C_FS_RIGHTS) return c_usage("'%.*s' is no right", (int)n, s);
        *out |= c_fs_rights[k].bit;
        s += n; s += *s == ',';
    }
    return *out ? CX_OK : c_usage("which rights?");
}
static void c_fs_mask_out(COut *o, uint16_t m) {
    WJBuf b = {NULL, 0, 0};
    if (m == VFS_ALL) c_put(&b, "all");
    else for (size_t k = 0; k + 1 < C_FS_RIGHTS; k++) if (m & c_fs_rights[k].bit) { if (b.n) c_put(&b, ","); c_put(&b, c_fs_rights[k].name); }
    c_out(o, CT_TEXT, b.p ? (const char *)b.p : "", b.n);
    free(b.p);
}
static int c_fs_perm(const char *s, int *mode, uint64_t *perm) {
    const int wide = !strncmp(s, "16:", 3), narrow = !strncmp(s, "8:", 2);
    const char *d = s + (wide ? 3 : narrow ? 2 : 0);
    char *end;
    *mode = wide ? VFS_MASK16 : narrow ? VFS_MASK8 : VFS_LINUX;
    *perm = strtoull(d, &end, wide || narrow ? 16 : 8);
    return !*d || strspn(d, "0123456789abcdefABCDEF") != strlen(d) || *end || strlen(d) > (wide ? 12u : narrow ? 6u : 4u) ? c_usage("'%s' is no mode: 640, 8:3F3131 or 16:FFFF11311131", s) : CX_OK;
}
static char *c_fs_join(const char *a, const char *b) { const size_t n = strlen(a); char *p = (char *)c_get(n + strlen(b) + 2); sprintf(p, "%s%s%s", a, n && a[n - 1] == '/' ? "" : "/", b); return p; }

/* ---- lists */
static void c_fs_row(COut *o, const VfsEntry *e, const char *name, size_t len) {
    static const char *const kinds[] = {"", "folder", "file", "link"};
    char s[32];
    c_out(o, CT_TEXT, name, len); c_out(o, CT_TEXT, kinds[e->kind & 3], strlen(kinds[e->kind & 3]));
    if (e->kind != VFS_FILE) c_out(o, CT_NULL, NULL, 0);
    else if (o->form == CP_TABLE) { c_size(e->size, s); c_out(o, CT_TEXT, s, strlen(s)); }
    else c_outf(o, CT_NUMBER, "%llu", (unsigned long long)e->size);
    c_when(e->mtime / 1000000, s); c_out(o, CT_TEXT, s, strlen(s));
    if (e->mode == VFS_LINUX) c_outf(o, CT_TEXT, "%04o", (unsigned)(e->perm & 07777));
    else c_outf(o, CT_TEXT, e->mode == VFS_MASK8 ? "8:%06llX" : "16:%012llX", (unsigned long long)e->perm);
    c_outf(o, CT_NUMBER, "%llu", (unsigned long long)e->owner); c_outf(o, CT_NUMBER, "%llu", (unsigned long long)e->group);
    c_outf(o, CT_NUMBER, "%llu", (unsigned long long)e->names); c_out(o, CT_BOOL, e->versions ? "true" : "false", e->versions ? 4 : 5); c_out(o, CT_BOOL, e->attributes ? "true" : "false", e->attributes ? 4 : 5);
    c_fs_mask_out(o, e->right);
    if (e->target) c_out(o, CT_TEXT, e->target, e->target_len); else c_out(o, CT_NULL, NULL, 0);
}
static const char *const c_fs_cols[] = {"name", "kind", "size", "changed", "mode", "owner", "group", "names", "versions", "attributes", "you may", "target"};
static int c_fs_see(void *who, const VfsEntry *e) { if (c_stop) return 1; c_fs_row((COut *)who, e, e->name, e->name_len); return 0; }
static int c_fs_ls(CFs *f, const char *path, int one) {
    COut o;
    VfsEntry e;
    int r = vfs_stat(f->v, path, &e, FS_ERR);
    if (r) return c_fs_bad(f, r);
    c_out_open(&o, c_form(f->a), 12, c_fs_cols);
    if (one || e.kind != VFS_FOLDER) c_fs_row(&o, &e, path, strlen(path)); else r = vfs_list(f->v, path, NULL, c_fs_see, &o, FS_ERR);
    c_out_close(&o);
    return r ? c_fs_bad(f, r) : c_stop ? c_say(VU_E_OTHER, "%s", "stopped") : CX_OK;
}
/* the names in a folder in steps, so that others may use v in between */
typedef struct { char *name[256]; int kind[256]; uint32_t n; } CFsNames;
static int c_fs_take(void *who, const VfsEntry *e) { CFsNames *l = (CFsNames *)who; l->name[l->n] = c_dup(e->name, e->name_len); l->kind[l->n++] = e->kind; return l->n == 256; }
static void c_fs_names_free(CFsNames *l) { while (l->n) free(l->name[--l->n]); }

static int c_fs_rm(CFs *f, const char *path, int all, int deep) {
    VfsEntry e;
    int rc = all ? FS_CALL(vfs_stat(f->v, path, &e, FS_ERR)) : CX_OK;
    while (!rc && all && e.kind == VFS_FOLDER) {                      /* always the first ones: those before are gone */
        CFsNames *l = (CFsNames *)c_get(sizeof *l);
        l->n = 0;
        rc = deep > (int)VFS_DEEP_MOST ? c_say(VU_E_LIMIT, "%s", "too many folders in each other") : FS_CALL(vfs_list(f->v, path, NULL, c_fs_take, l, FS_ERR));
        const uint32_t n = l->n;
        for (uint32_t k = 0; k < n && !rc; k++) { char *p = c_fs_join(path, l->name[k]); rc = c_stop ? c_say(VU_E_OTHER, "%s", "stopped") : c_fs_rm(f, p, l->kind[k] == VFS_FOLDER, deep + 1); free(p); }
        c_fs_names_free(l); free(l);
        if (!n) break;
    }
    if (rc) return rc;
    f->files++;
    return FS_CALL(vfs_remove(f->v, path, FS_ERR));
}

/* ---- into the file system. Small files are gathered and go in together, up to VFS_MANY entries or 16 MiB in one step. A larger one goes in pieces of 16 MiB, under another name first, so nobody
 * sees half of it */
#define C_FS_PIECE (16u << 20)
#define C_FS_ALONE (4u << 20)                                         /* from this size on a file goes by itself */
static void c_fs_drop(CFs *f) { for (uint32_t k = 0; k < f->nitem; k++) { free((void *)(uintptr_t)f->item[k].path); free((void *)(uintptr_t)f->item[k].p); } f->nitem = 0; f->waits = 0; }
static int c_fs_store(CFs *f) {
    uint32_t done = 0;
    if (!f->nitem) return CX_OK;
    const int rc = FS_CALL(vfs_many(f->v, f->item, f->nitem, &done, FS_ERR));
    for (uint32_t k = 0; k < done; k++) if (f->item[k].kind == VFS_FILE) { f->files++; f->bytes += f->item[k].n; }
    c_see(NULL, "copying", f->bytes, f->all);
    c_fs_drop(f);
    return rc;
}
static int c_fs_item(CFs *f, int kind, const char *path, const void *p, uint64_t n, int letters) {
    if (!f->item) f->item = (VfsItem *)c_get(VFS_MANY * sizeof *f->item);
    f->item[f->nitem++] = (VfsItem){kind, c_dup(path, strlen(path)), (const uint8_t *)c_dup(n ? (const char *)p : "", (size_t)n), n, letters};
    f->waits += n;
    return f->nitem == VFS_MANY || f->waits >= C_FS_PIECE ? c_fs_store(f) : CX_OK;
}
static int c_fs_put_file(CFs *f, const char *from, const char *path, int letters) {
    FILE *in = strcmp(from, "-") ? v9_fopen(c_path(from), "rb") : stdin;
    VfsEntry e;
    char *tmp = NULL;
    const char *to = path;
    uint64_t at = 0;
    if (!in) return c_say(vu_classify(errno, NULL), "%s: %s", from, strerror(errno));
    if (!f->buf) f->buf = (uint8_t *)c_get(C_FS_PIECE);
    uint8_t *b = f->buf;
    size_t n = fread(b, 1, C_FS_PIECE, in);
    int rc = CX_OK, keep = 0, isnew = 0;
    if (n < C_FS_ALONE) {
        rc = ferror(in) ? c_say(VU_E_IO, "%s: it could not be read to its end", from) : c_fs_item(f, VFS_FILE, path, b, n, letters);
        if (in != stdin) fclose(in);
        return rc;
    }
    if (!(rc = c_fs_store(f))) {                                      /* its folder may be among them */
        const int r = vfs_stat(f->v, path, &e, FS_ERR);
        isnew = r == VU_E_NOTFOUND;
        if (r && !isnew) rc = c_fs_bad(f, r);
        keep = !r && (e.names > 1 || e.versions || e.attributes);     /* then it has to stay the same file, and is written in steps */
        if (n == C_FS_PIECE && !keep) { char t[64]; const char *s = strrchr(path, '/'); snprintf(t, sizeof t, ".vcol-part-%ld", (long)getpid()); char *up = c_dup(path, s ? (size_t)(s - path) : 0); to = tmp = c_fs_join(up, t); free(up); }
    }
    keep = keep && n == C_FS_PIECE;
    if (!rc) rc = keep ? FS_CALL(vfs_write(f->v, to, 0, b, n, FS_ERR)) : FS_CALL(vfs_put(f->v, to, b, n, FS_ERR));
    const int begun = !rc;
    for (at = n; !rc && n == C_FS_PIECE; at += n) {
        n = fread(b, 1, C_FS_PIECE, in);
        if (c_stop) rc = c_say(VU_E_OTHER, "%s", "stopped"); else if (n) rc = FS_CALL(vfs_write(f->v, to, at, b, n, FS_ERR));
        c_see(NULL, "copying", f->bytes + at + n, f->all);
    }
    if (!rc && ferror(in)) rc = c_say(VU_E_IO, "%s: it could not be read to its end", from);
    if (!rc && keep) rc = FS_CALL(vfs_cut(f->v, to, at, FS_ERR));
    if (!rc && tmp) rc = FS_CALL(vfs_move(f->v, tmp, path, 1, FS_ERR));
    if (rc && tmp && begun) { char e2[8]; vfs_remove(f->v, tmp, e2, sizeof e2); }
    if (in != stdin) fclose(in);
    free(tmp);
    if (!rc) { f->files++; f->bytes += at; c_see(NULL, "copying", f->bytes, f->all); if (isnew && letters >= 0) rc = c_fs_item(f, 0, path, NULL, 0, letters); }
    return rc;
}
/* a new entry gets the nine letters rwx of what it came from; one that was there keeps its own, and masks stay what they are */
static uint64_t c_fs_sum(const char *from, int deep) {               /* the bytes below it, for how far it is */
    V9Stat st; char **name = NULL; uint64_t all = 0;
    if (c_stop || deep > (int)VFS_DEEP_MOST || (deep && sys_is_link(from) == 1) || v9_stat(from, &st)) return 0;
    if (V9_ISREG(st.st_mode)) return (uint64_t)st.st_size;
    const int64_t n = V9_ISDIR(st.st_mode) ? sys_names(from, &name) : 0;
    for (int64_t k = 0; k < n; k++) { char *x = c_fs_join(from, name[k]); all += c_fs_sum(x, deep + 1); free(x); free(name[k]); }
    free(name);
    return all;
}
static int c_fs_put(CFs *f, const char *from, const char *path, int deep) {
    char **name = NULL;
    int rc = CX_OK, letters = -1, isnew = 0;
    if (c_stop) return c_say(VU_E_OTHER, "%s", "stopped");
    if (!strcmp(from, "-")) return c_fs_put_file(f, from, path, -1);
    if (deep && sys_is_link(from) == 1) {                             /* the one that was named is followed, those below it are not */
#ifdef _WIN32
        c_note("%s is a link and was left out", from);
        return CX_OK;
#else
        char to[4096];
        const ssize_t n = readlink(from, to, sizeof to);
        if (n <= 0 || n == (ssize_t)sizeof to) return c_say(VU_E_IO, "%s: its target cannot be read", from);
        return c_fs_item(f, VFS_LINK, path, to, (uint64_t)n, -1);
#endif
    }
#ifndef _WIN32
    struct stat s;
    if (stat(from, &s)) return c_say(vu_classify(errno, NULL), "%s: %s", from, strerror(errno));
    if (!S_ISREG(s.st_mode) && !S_ISDIR(s.st_mode)) { c_note("%s is neither a file nor a folder and was left out", from); return CX_OK; }
    letters = (int)(s.st_mode & 0777);
    if (S_ISREG(s.st_mode)) return c_fs_put_file(f, from, path, letters);
#endif
    const int64_t n = sys_names(from, &name);
    if (n < 0) return c_fs_put_file(f, from, path, letters);
    if (deep > (int)VFS_DEEP_MOST) rc = c_say(VU_E_LIMIT, "%s", "too many folders in each other");
    if (!rc) { VfsEntry e; isnew = vfs_stat(f->v, path, &e, FS_ERR) == VU_E_NOTFOUND; rc = c_fs_item(f, VFS_FOLDER, path, NULL, 0, -1); }
    for (int64_t k = 0; k < n; k++) {
        if (!rc && !vos_is_temp(name[k])) { char *x = c_fs_join(from, name[k]), *y = c_fs_join(path, name[k]); rc = c_fs_put(f, x, y, deep + 1); free(x); free(y); }
        free(name[k]);
    }
    free(name);
    if (!rc && isnew && letters >= 0) rc = c_fs_item(f, 0, path, NULL, 0, letters);      /* last: a folder that nobody may write in could not be filled */
    return rc;
}

/* ---- out of it. no 0: as it is now, else that version */
static int c_fs_bytes(CFs *f, const char *path, uint64_t no, FILE *out) {
    uint8_t *b = (uint8_t *)c_get(4u << 20);
    int rc = CX_OK;
    uint64_t got = 0;
    for (uint64_t at = 0; !rc; at += got) {
        rc = c_stop ? c_say(VU_E_OTHER, "%s", "stopped") : FS_CALL(no ? vfs_version_read(f->v, path, no, at, b, 4u << 20, &got, FS_ERR) : vfs_read(f->v, path, at, b, 4u << 20, &got, FS_ERR));
        if (rc || !got) break;
        if (fwrite(b, 1, (size_t)got, out) != got) rc = c_say(VU_E_IO, "%s: %s", path, strerror(errno));
        f->bytes += got; c_see(NULL, "copying", f->bytes, f->all);
        if (got < 4u << 20) break;                                    /* its end */
    }
    free(b);
    return rc;
}
static int c_fs_name_here(const char *s) {                            /* a name that this system can have, and that cannot lead anywhere else */
#ifdef _WIN32
    static const char *const no[] = {"CON", "PRN", "AUX", "NUL", "COM", "LPT"};
    const size_t n = strlen(s), stem = strcspn(s, ".");
    if (strpbrk(s, "\\/:*?\"<>|") || s[n - 1] == '.' || s[n - 1] == ' ') return 0;
    for (size_t k = 0; k < n; k++) if ((unsigned char)s[k] < 32) return 0;
    for (int k = 0; k < 6; k++) if (!_strnicmp(s, no[k], 3) && (k < 4 ? stem == 3 : stem >= 4)) return 0;
#endif
    return *s && !strchr(s, '/') && strcmp(s, ".") && strcmp(s, "..");
}
static uint64_t c_fs_sum_in(CFs *f, const char *path, int deep) {
    VfsEntry e; char err[256], *after = NULL; uint64_t all = 0;
    if (c_stop || deep > (int)VFS_DEEP_MOST || vfs_stat(f->v, path, &e, err, sizeof err) || e.kind == VFS_LINK) return 0;
    if (e.kind == VFS_FILE) return e.size;
    for (int more = 1; more && !c_stop;) {
        CFsNames *l = (CFsNames *)c_get(sizeof *l);
        l->n = 0;
        more = !vfs_list(f->v, path, after, c_fs_take, l, err, sizeof err) && l->n == 256;
        free(after); after = l->n ? c_dup(l->name[l->n - 1], strlen(l->name[l->n - 1])) : NULL;
        for (uint32_t k = 0; k < l->n; k++) { char *x = c_fs_join(path, l->name[k]); all += c_fs_sum_in(f, x, deep + 1); free(x); }
        c_fs_names_free(l); free(l);
    }
    free(after);
    return all;
}
static int c_fs_get(CFs *f, const char *path, const char *to, int deep) {
    VfsEntry e;
    int rc = c_stop ? c_say(VU_E_OTHER, "%s", "stopped") : FS_CALL(vfs_stat(f->v, path, &e, FS_ERR));
    if (rc) return rc;
    if (e.kind == VFS_LINK) {
        char *t = c_dup((const char *)e.target, e.target_len);
#ifdef _WIN32
        c_note("%s is a link to %s and was left out", path, t);
#else
        if (*t == '/' || strstr(t, "..")) c_note("%s leads out of the folder (%s) and was left out", path, t);
        else if (symlink(t, to)) rc = c_say(vu_classify(errno, NULL), "%s: %s", to, strerror(errno));
#endif
        free(t);
        return rc;
    }
    if (e.kind == VFS_FILE) {
        VuStage g;
        const int staged = !deep;                                     /* below the first folder all is new: no other file can be lost, and nobody waits for the disk after each one */
        if (staged && (rc = FS_CALL(vu_stage_open(to, &g, FS_ERR)))) return rc;
        const char *name = staged ? g.tmp : to;
        FILE *o = v9_fopen(name, staged ? "wb" : "wbx");
        rc = o ? c_fs_bytes(f, path, 0, o) : c_say(vu_classify(errno, NULL), "%s: %s", name, strerror(errno));
        if (o && fclose(o) && !rc) rc = c_say(VU_E_IO, "%s: %s", to, strerror(errno));
        if (!staged) { if (rc && o) v9_unlink(to); }
        else if (rc) vu_stage_abort(&g); else rc = FS_CALL(vu_stage_commit(&g, c_has(f->a, "force") ? VU_REPLACE : VU_CREATE, NULL, FS_ERR));
        if (rc) return rc;
        f->files++;
    } else {
        char *after = NULL;
        if (deep > (int)VFS_DEEP_MOST) return c_say(VU_E_LIMIT, "%s", "too many folders in each other");
        if (sys_mkdir(to, 0777)) return c_say(vu_classify(errno, NULL), "%s: %s", to, strerror(errno));      /* always a new one: so no link that lies there leads somewhere else */
        for (int more = 1; more && !rc;) {
            CFsNames *l = (CFsNames *)c_get(sizeof *l);
            l->n = 0;
            rc = FS_CALL(vfs_list(f->v, path, after, c_fs_take, l, FS_ERR));
            more = l->n == 256;
            free(after); after = l->n ? c_dup(l->name[l->n - 1], strlen(l->name[l->n - 1])) : NULL;
            for (uint32_t k = 0; k < l->n && !rc; k++) {
                if (!c_fs_name_here(l->name[k])) { c_note("%s/%s: this system cannot have such a name, it was left out", path, l->name[k]); continue; }
                char *x = c_fs_join(path, l->name[k]), *y = c_fs_join(to, l->name[k]);
                rc = c_fs_get(f, x, y, deep + 1);
                free(x); free(y);
            }
            c_fs_names_free(l); free(l);
        }
        free(after);
    }
#ifndef _WIN32
    if (!rc && e.mode == VFS_LINUX) {                                 /* rwx, less what the umask of the caller takes away */
        const mode_t u = umask(077);
        umask(u);
        if (chmod(to, (mode_t)(e.perm & 0777) & ~u)) c_note("%s: its mode could not be set", to);
    }
    if (!rc) {                                                        /* the time of its last change, too */
        struct timespec t[2];
        int64_t s = e.mtime / 1000000000, ns = e.mtime % 1000000000;
        if (ns < 0) { ns += 1000000000; s--; }
        t[0].tv_sec = 0; t[0].tv_nsec = UTIME_OMIT; t[1].tv_sec = (time_t)s; t[1].tv_nsec = (long)ns;
        if (utimensat(AT_FDCWD, to, t, AT_SYMLINK_NOFOLLOW)) c_note("%s: its time could not be set", to);
    }
#endif
    return rc;
}

/* ---- tables of other things */
static int c_fs_attr_see(void *who, const char *name, const uint8_t *p, uint64_t n) { COut *o = (COut *)who; uint32_t cp; uint64_t k = 0; c_out(o, CT_TEXT, name, strlen(name)); while (k < n) { const uint32_t z = c_utf8(p + k, n - k, &cp); if (!z) break; k += z; } c_out(o, k == n ? CT_TEXT : CT_BYTES, p, n); return 0; }
static int c_fs_version_see(void *who, const VfsVersion *x) {
    COut *o = (COut *)who;
    char s[32];
    c_outf(o, CT_NUMBER, "%llu", (unsigned long long)x->no); c_outf(o, CT_NUMBER, "%llu", (unsigned long long)x->size);
    c_when(x->mtime / 1000000, s); c_out(o, CT_TEXT, s, strlen(s)); c_when(x->saved, s); c_out(o, CT_TEXT, s, strlen(s));
    c_outf(o, CT_NUMBER, "%llu", (unsigned long long)x->by);
    return 0;
}
static int c_fs_user_see(void *who, const VfsPrincipal *p) {
    static const char *const kinds[] = {"", "user", "group", "role", "everybody"};
    COut *o = (COut *)who;
    const char *k = p->kind >= 1 && p->kind <= 4 ? kinds[p->kind] : "";
    c_outf(o, CT_NUMBER, "%llu", (unsigned long long)p->id); c_out(o, CT_TEXT, p->name, strlen(p->name)); c_out(o, CT_TEXT, k, strlen(k));
    if (p->tenant) c_outf(o, CT_NUMBER, "%llu", (unsigned long long)p->tenant); else c_out(o, CT_NULL, NULL, 0);
    c_out(o, CT_BOOL, p->suspended ? "true" : "false", p->suspended ? 4 : 5);
    return 0;
}
static int c_fs_member_see(void *who, const VfsMember *m) { COut *o = (COut *)who; c_outf(o, CT_NUMBER, "%llu", (unsigned long long)m->member); c_outf(o, CT_NUMBER, "%llu", (unsigned long long)m->of); return 0; }
static int c_fs_tenant_see(void *who, const VfsTenant *t) {
    COut *o = (COut *)who;
    c_outf(o, CT_NUMBER, "%llu", (unsigned long long)t->id); c_out(o, CT_TEXT, t->name, strlen(t->name));
    c_outf(o, CT_NUMBER, "%llu", (unsigned long long)t->bytes); if (t->bytes_most) c_outf(o, CT_NUMBER, "%llu", (unsigned long long)t->bytes_most); else c_out(o, CT_NULL, NULL, 0);
    c_outf(o, CT_NUMBER, "%llu", (unsigned long long)t->entries); if (t->entries_most) c_outf(o, CT_NUMBER, "%llu", (unsigned long long)t->entries_most); else c_out(o, CT_NULL, NULL, 0);
    c_out(o, CT_BOOL, t->suspended ? "true" : "false", t->suspended ? 4 : 5);
    return 0;
}
static const char *const c_fs_effects[] = {"", "grant", "limit", "deny"}, *const c_fs_reach[] = {"", "this", "below", "both"};
static int c_fs_rule_see(void *who, const VfsRule *r) {
    COut *o = (COut *)who;
    c_outf(o, CT_NUMBER, "%llu", (unsigned long long)r->id); c_outf(o, CT_NUMBER, "%llu", (unsigned long long)r->principal);
    c_out(o, CT_TEXT, c_fs_effects[r->effect & 3], strlen(c_fs_effects[r->effect & 3])); c_fs_mask_out(o, r->mask);
    c_out(o, CT_TEXT, c_fs_reach[r->reach & 3], strlen(c_fs_reach[r->reach & 3])); c_outf(o, CT_NUMBER, "%llu", (unsigned long long)r->by);
    return 0;
}
static int c_fs_word(const char *s, const char *const *l, int n) { for (int k = 1; k < n; k++) if (!strcmp(s, l[k])) return k; return 0; }
static int c_fs_report(CFs *f, int r, const VfsReport *x, int what) { /* what 0: check, clean; 1: join; 2: alike */
    static const char *const all[] = {"folders", "files", "links", "bytes", "names", "versions", "blobs", "unused", "packed", "data files"}, *const join[] = {"blobs joined", "bytes moved"}, *const alike[] = {"files", "bytes shared"};
    const uint64_t a[] = {x->folders, x->files, x->links, x->bytes, x->names, x->versions, x->blobs, x->blobs_unused, x->packed, x->data_files}, b[] = {x->joined, x->moved}, c[] = {x->alike, x->shared};
    const uint64_t *w = what ? what == 1 ? b : c : a;
    const uint32_t n = what ? 2 : 10;
    COut o;
    if (r) return c_fs_bad(f, r);
    c_out_open(&o, c_form(f->a), n, what ? what == 1 ? join : alike : all);
    for (uint32_t k = 0; k < n; k++) c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)w[k]);
    c_out_close(&o);
    return CX_OK;
}
#define FS_TABLE(names, count, call) do { COut o; c_out_open(&o, c_form(f->a), count, names); r = (call); const uint64_t rows = o.rows; c_out_close(&o); return r ? c_fs_bad(f, r) : rows ? CX_OK : CX_NONE; } while (0)

enum { FS_MAKE, FS_LS, FS_STAT, FS_MKDIR, FS_PUT, FS_GET, FS_CAT, FS_RM, FS_MV, FS_LN, FS_CHMOD, FS_CHOWN, FS_ATTR, FS_KEEP, FS_SAVE, FS_VERSIONS, FS_OLD, FS_RESTORE, FS_FORGET, FS_USERS, FS_USER_ADD, FS_USER, FS_MEMBER,
       FS_MEMBERS, FS_RULES, FS_RULE, FS_RULE_RM, FS_WHY, FS_TENANTS, FS_TENANT, FS_DATA_FILES, FS_CHECK, FS_CLEAN, FS_JOIN, FS_ALIKE, FS_LOG, FS_WHATS };
static const struct { const char *name; uint32_t least, most; int change; const char *use; } c_fs_what[FS_WHATS] = {
    [FS_MAKE] = {"make", 0, 0, 1, "[--mode linux|mask8|mask16]"}, [FS_LS] = {"ls", 0, 1, 0, "[PATH]"}, [FS_STAT] = {"stat", 1, 1, 0, "PATH"}, [FS_MKDIR] = {"mkdir", 1, 64, 1, "PATH..."}, [FS_PUT] = {"put", 1, 2, 1, "FROM [PATH]"},
    [FS_GET] = {"get", 1, 2, 0, "PATH [TO]"}, [FS_CAT] = {"cat", 1, 64, 0, "PATH..."}, [FS_RM] = {"rm", 1, 64, 1, "[-r] PATH..."}, [FS_MV] = {"mv", 2, 2, 1, "[-f] OLD NEW"}, [FS_LN] = {"ln", 2, 2, 1, "[-s] OLD NEW"},
    [FS_CHMOD] = {"chmod", 2, 2, 1, "MODE PATH"}, [FS_CHOWN] = {"chown", 2, 2, 1, "USER[:GROUP] PATH"}, [FS_ATTR] = {"attr", 1, 3, 1, "PATH [NAME [VALUE]] [--delete]"}, [FS_KEEP] = {"keep", 1, 1, 1, "N [--gap SECONDS]"},
    [FS_SAVE] = {"save", 1, 1, 1, "PATH"}, [FS_VERSIONS] = {"versions", 1, 1, 0, "PATH"}, [FS_OLD] = {"old", 2, 2, 0, "PATH NUMBER"}, [FS_RESTORE] = {"restore", 2, 2, 1, "PATH NUMBER"}, [FS_FORGET] = {"forget", 2, 2, 1, "PATH NUMBER|all"},
    [FS_USERS] = {"users", 0, 0, 0, ""}, [FS_USER_ADD] = {"user-add", 1, 1, 1, "NAME [--kind user|group|role] [--tenant NAME] [--signin N]"}, [FS_USER] = {"user", 1, 1, 1, "NAME --suspend|--resume"}, [FS_MEMBER] = {"member", 2, 2, 1, "NAME GROUP [--delete]"},
    [FS_MEMBERS] = {"members", 0, 0, 0, ""}, [FS_RULES] = {"rules", 1, 1, 0, "PATH"}, [FS_RULE] = {"rule", 4, 4, 1, "PATH NAME grant|limit|deny RIGHTS [--below this|below|both]"}, [FS_RULE_RM] = {"rule-rm", 2, 2, 1, "PATH NUMBER"},
    [FS_WHY] = {"why", 1, 2, 0, "PATH [NAME]"}, [FS_TENANTS] = {"tenants", 0, 0, 0, ""}, [FS_TENANT] = {"tenant", 1, 1, 1, "NAME [--bytes SIZE] [--entries N] [--suspend|--resume|--delete]"},
    [FS_DATA_FILES] = {"data-files", 1, 1, 1, "SIZE"}, [FS_CHECK] = {"check", 0, 0, 0, "[--quick]"}, [FS_CLEAN] = {"clean", 0, 0, 1, ""}, [FS_JOIN] = {"join", 0, 0, 1, ""}, [FS_ALIKE] = {"alike", 0, 0, 1, ""}, [FS_LOG] = {"log", 0, 1, 1, "[read,change,look,must|off]"},
};
static int c_fs_tenant(CFs *f, const char *name) {
    const CArgs *a = f->a;
    CFsWho w = {name, 0, 0, 0};
    int rc = FS_CALL(vfs_tenants(f->v, c_fs_tenant_is, &w, FS_ERR));
    if (rc) return rc;
    const int limits = c_has(a, "bytes") | c_has(a, "entries");
    if (!w.found) {
        if (c_has(a, "suspend") | c_has(a, "resume") | c_has(a, "delete")) return c_say(VU_E_NOTFOUND, "there is no tenant '%s'", name);
        const VfsTenant t = {.name = name, .bytes_most = c_num(a, "bytes", 0), .entries_most = c_num(a, "entries", 0)};
        if (!(rc = FS_CALL(vfs_tenant_add(f->v, &t, &w.id, FS_ERR)))) c_note("tenant %s has the number %llu and the folder /%s", name, (unsigned long long)w.id, name);
        return rc;
    }
    if (c_has(a, "delete")) return FS_CALL(vfs_tenant_remove(f->v, w.id, FS_ERR));
    if (c_has(a, "suspend") || c_has(a, "resume")) return FS_CALL(vfs_tenant_suspend(f->v, w.id, c_has(a, "suspend"), FS_ERR));
    if (!limits) return c_say(VU_E_EXISTS, "there is a tenant '%s' already", name);
    if (!c_has(a, "bytes") || !c_has(a, "entries")) return c_usage("say both: --bytes and --entries (0: no limit)");
    return FS_CALL(vfs_tenant_limits(f->v, w.id, c_num(a, "bytes", 0), c_num(a, "entries", 0), FS_ERR));
}
static int c_fs_do(CFs *f, int what, const char *const *p, uint32_t n) {
    static const char *const attrs[] = {"name", "value"}, *const versions[] = {"number", "size", "changed", "replaced", "by"}, *const users[] = {"number", "name", "kind", "tenant", "suspended"}, *const members[] = {"member", "of"},
        *const tenants[] = {"number", "name", "bytes", "at most", "entries", "entries at most", "suspended"}, *const rules[] = {"number", "who", "effect", "rights", "where", "by"}, *const why[] = {"right", "class", "grant", "limit", "deny"};
    const CArgs *a = f->a;
    Vfs *v = f->v;
    int rc = CX_OK, r = 0;
    uint64_t id = 0, no = 0;
    char *own = NULL;
    switch (what) {
    case FS_LS: return c_fs_ls(f, n ? p[0] : "/", 0);
    case FS_STAT: return c_fs_ls(f, p[0], 1);
    case FS_MKDIR: for (uint32_t k = 0; k < n && !rc; k++) rc = FS_CALL(vfs_folder(v, p[k], -1, 0, FS_ERR)); return rc;
    case FS_PUT: case FS_GET: {
        const char *to = n > 1 ? p[1] : NULL;
        if (!to) {                                                    /* under its own name */
            size_t z = strlen(p[0]), k;
            while (z > 1 && (p[0][z - 1] == '/' || p[0][z - 1] == '\\')) z--;
            for (k = z; k && p[0][k - 1] != '/' && (what == FS_GET || p[0][k - 1] != '\\' || strchr(p[0], '/'));) k--;
            char *s = c_dup(p[0] + k, z - k);
            if (!*s || !strcmp(s, ".") || !strcmp(s, "..") || !strcmp(s, "-")) { free(s); return c_usage("%s gives no name: say where it goes", p[0]); }
            if (what == FS_PUT) { own = c_fs_join("/", s); free(s); } else own = s;
            to = own;
        }
        c_see_own = 1;
        if (c_seen()) f->all = what == FS_GET ? c_fs_sum_in(f, p[0], 0) : strcmp(p[0], "-") ? c_fs_sum(p[0], 0) : 0;
        rc = what == FS_PUT ? c_fs_put(f, p[0], to, 0) : c_fs_get(f, p[0], to, 0);
        c_see(NULL, NULL, 0, 0);
        if (what == FS_PUT && !rc) rc = c_fs_store(f);
        c_fs_drop(f); free(f->item); f->item = NULL; free(f->buf); f->buf = NULL;      /* after an error: what was not stored yet */
        free(own);
        c_note("%llu files, %llu bytes", (unsigned long long)f->files, (unsigned long long)f->bytes);
        return rc;
    }
    case FS_CAT:
        for (uint32_t k = 0; k < n && !rc; k++) rc = c_fs_bytes(f, p[k], 0, c_file ? c_file : stdout);
        return rc;
    case FS_RM: for (uint32_t k = 0; k < n && !rc; k++) rc = c_fs_rm(f, p[k], c_has(a, "recursive"), 0); return rc;
    case FS_MV: return FS_CALL(vfs_move(v, p[0], p[1], c_has(a, "force"), FS_ERR));
    case FS_LN: return c_has(a, "symbolic") ? FS_CALL(vfs_link(v, p[1], (const uint8_t *)p[0], strlen(p[0]), FS_ERR)) : FS_CALL(vfs_name(v, p[0], p[1], FS_ERR));
    case FS_CHMOD: { int mode; uint64_t perm; return (rc = c_fs_perm(p[0], &mode, &perm)) ? rc : FS_CALL(vfs_perm(v, p[1], mode, perm, FS_ERR)); }
    case FS_CHOWN: {
        VfsEntry e;
        const char *c = strchr(p[0], ':');
        own = c_dup(p[0], c ? (size_t)(c - p[0]) : strlen(p[0]));
        if (!(rc = c_fs_bad(f, vfs_stat(v, p[1], &e, FS_ERR)))) { id = e.owner; no = e.group; }
        if (!rc && *own) rc = c_fs_who(f, own, 0, &id);
        if (!rc && c && c[1]) rc = c_fs_who(f, c + 1, 0, &no);
        free(own);
        return rc ? rc : FS_CALL(vfs_owner(v, p[1], id, no, FS_ERR));
    }
    case FS_ATTR: {
        if (n == 1) FS_TABLE(attrs, 2, vfs_attr_list(v, p[0], c_fs_attr_see, &o, FS_ERR));
        if (c_has(a, "delete")) return FS_CALL(vfs_attr_remove(v, p[0], p[1], FS_ERR));
        if (n == 3) return FS_CALL(vfs_attr_set(v, p[0], p[1], (const uint8_t *)p[2], strlen(p[2]), FS_ERR));
        uint8_t *b = (uint8_t *)c_get(VFS_ATTR_MOST);
        if (!(rc = FS_CALL(vfs_attr_get(v, p[0], p[1], b, VFS_ATTR_MOST, &no, FS_ERR)))) fwrite(b, 1, (size_t)no, c_file ? c_file : stdout);
        free(b);
        return rc;
    }
    case FS_KEEP: return c_number(p[0], &no) || no > VFS_VERSIONS_MOST ? c_usage("0 to %u versions", VFS_VERSIONS_MOST) : FS_CALL(vfs_versions_keep(v, (uint32_t)no, c_num(a, "gap", 60) * 1000, FS_ERR));
    case FS_SAVE: if (!(rc = FS_CALL(vfs_version_save(v, p[0], &no, FS_ERR)))) { if (no) c_note("version %llu", (unsigned long long)no); else c_note("the file is empty: there is nothing to keep"); } return rc;
    case FS_VERSIONS: FS_TABLE(versions, 5, vfs_versions(v, p[0], c_fs_version_see, &o, FS_ERR));
    case FS_OLD: case FS_RESTORE: case FS_FORGET:
        if (what == FS_FORGET && !strcmp(p[1], "all")) return c_sure("All older versions of %s go away.", p[0]) ? FS_CALL(vfs_version_drop(v, p[0], 0, FS_ERR)) : CX_NONE;
        if (c_number(p[1], &no) || !no) return c_usage("'%s' is no version", p[1]);
        return what == FS_OLD ? c_fs_bytes(f, p[0], no, c_file ? c_file : stdout) : FS_CALL(what == FS_RESTORE ? vfs_version_restore(v, p[0], no, FS_ERR) : vfs_version_drop(v, p[0], no, FS_ERR));
    case FS_USERS: FS_TABLE(users, 5, vfs_principals(v, c_fs_user_see, &o, FS_ERR));
    case FS_USER_ADD: {
        static const char *const kinds[] = {"", "user", "group", "role"};
        VfsPrincipal x = {.name = p[0], .kind = VFS_USER};
        const char *t = c_opt(a, "tenant"), *k = c_opt(a, "kind");
        if (k && !(x.kind = c_fs_word(k, kinds, 4))) return c_usage("--kind is user, group or role");
        if (t && (rc = c_fs_who(f, t, 1, &x.tenant))) return rc;
        x.signin = c_num(a, "signin", 0);
        if (!(rc = FS_CALL(vfs_principal_add(v, &x, &id, FS_ERR)))) c_note("%s has the number %llu", p[0], (unsigned long long)id);
        return rc;
    }
    case FS_USER:
        if (!c_has(a, "suspend") == !c_has(a, "resume")) return c_usage("say --suspend or --resume");
        return (rc = c_fs_who(f, p[0], 0, &id)) ? rc : FS_CALL(vfs_principal_suspend(v, id, c_has(a, "suspend"), FS_ERR));
    case FS_MEMBER: {
        if ((rc = c_fs_who(f, p[0], 0, &id)) || (rc = c_fs_who(f, p[1], 0, &no))) return rc;
        const VfsMember m = {id, no, VFS_EVER_FROM, VFS_EVER_TO};
        return FS_CALL(c_has(a, "delete") ? vfs_member_remove(v, id, no, FS_ERR) : vfs_member_add(v, &m, FS_ERR));
    }
    case FS_MEMBERS: FS_TABLE(members, 2, vfs_members(v, c_fs_member_see, &o, FS_ERR));
    case FS_RULES: FS_TABLE(rules, 6, vfs_rules(v, p[0], c_fs_rule_see, &o, FS_ERR));
    case FS_RULE: {
        VfsRule x = {.from = VFS_EVER_FROM, .to = VFS_EVER_TO, .reach = VFS_BOTH};
        const char *b = c_opt(a, "below");
        if (!(x.effect = c_fs_word(p[2], c_fs_effects, 4))) return c_usage("'%s' is none of grant, limit, deny", p[2]);
        if (b && !(x.reach = c_fs_word(b, c_fs_reach, 4))) return c_usage("--below is this, below or both");
        if ((rc = c_fs_mask(p[3], &x.mask)) || (rc = c_fs_who(f, p[1], 0, &x.principal))) return rc;
        if (!(rc = FS_CALL(vfs_rule_add(v, p[0], &x, &id, FS_ERR)))) c_note("rule %llu", (unsigned long long)id);
        return rc;
    }
    case FS_RULE_RM: return c_number(p[1], &no) ? c_usage("'%s' is no rule", p[1]) : FS_CALL(vfs_rule_remove(v, p[0], no, FS_ERR));
    case FS_WHY: {
        VfsWhy w;
        COut o;
        if (n > 1 && (rc = c_fs_who(f, p[1], 0, &id))) return rc;
        if ((rc = FS_CALL(vfs_why(v, p[0], id, &w, FS_ERR)))) return rc;
        c_out_open(&o, c_form(a), 5, why);
        c_fs_mask_out(&o, w.right); c_fs_mask_out(&o, w.cls); c_fs_mask_out(&o, w.grant); c_fs_mask_out(&o, w.limit); c_fs_mask_out(&o, w.deny);
        c_out_close(&o);
        return CX_OK;
    }
    case FS_TENANTS: FS_TABLE(tenants, 7, vfs_tenants(v, c_fs_tenant_see, &o, FS_ERR));
    case FS_TENANT: return c_fs_tenant(f, p[0]);
    case FS_LOG: {
        static const char *const words[] = {"read", "change", "look", "must"}, *const names[] = {"read", "change", "look", "must"};
        int now = 0;
        COut o;
        if (n && strcmp(p[0], "off")) for (const char *s = p[0]; *s;) {
            const size_t z = strcspn(s, ",");
            int k = 0;
            while (k < 4 && (strlen(words[k]) != z || memcmp(words[k], s, z))) k++;
            if (k == 4) return c_usage("'%.*s' is none of read, change, look, must, off", (int)z, s);
            now |= 1 << k; s += z; s += *s == ',';
        }
        if (n) return FS_CALL(vfs_log(v, now, FS_ERR));
        if ((rc = FS_CALL(vfs_logged(v, &now, FS_ERR)))) return rc;
        c_out_open(&o, c_form(a), 4, names);
        for (int k = 0; k < 4; k++) c_out(&o, CT_BOOL, now >> k & 1 ? "true" : "false", now >> k & 1 ? 4 : 5);
        c_out_close(&o);
        return CX_OK;
    }
    case FS_DATA_FILES: return c_number(p[0], &no) ? c_usage("'%s' is no size", p[0]) : FS_CALL(vfs_data_files(v, no, FS_ERR));
    default: {
        VfsReport x;
        memset(&x, 0, sizeof x);
        r = what == FS_CHECK ? vfs_check(v, !c_has(a, "quick"), &x, FS_ERR) : what == FS_CLEAN ? vfs_clean(v, &x, FS_ERR) : what == FS_JOIN ? vfs_join(v, &c_stop, &x, FS_ERR) : vfs_alike(v, &c_stop, &x, FS_ERR);
        return c_fs_report(f, r, &x, what == FS_JOIN ? 1 : what == FS_ALIKE ? 2 : 0);
    }
    }
}
static int c_fs(CArgs *a) {
    static const char *const modes[] = {"linux", "mask8", "mask16"};
    int what = 0, rc = CX_OK, r;
    CFs f, *const g = &f;
    while (what < FS_WHATS && strcmp(c_fs_what[what].name, a->pos[1])) what++;
    if (what == FS_WHATS) return c_usage("'%s' is nothing that vcol fs can do", a->pos[1]);
    const uint32_t n = a->n - 2;
    if (n < c_fs_what[what].least || n > c_fs_what[what].most) return c_usage("vcol fs FILE %s %s", c_fs_what[what].name, c_fs_what[what].use);
    memset(&f, 0, sizeof f);
    f.a = a;
    const char *file = c_path(a->pos[0]), *user = c_opt(a, "user"), *mode = c_opt(a, "mode");
    if (what == FS_MAKE) {
        int m = 0;
        while (mode && m < 3 && strcmp(mode, modes[m])) m++;
        return m == 3 ? c_usage("--mode is linux, mask8 or mask16") : c_fs_bad(g, vfs_make(file, m, 0, f.err, sizeof f.err));
    }
    VfsOpt o;
    memset(&o, 0, sizeof o);
    o.read_only = !c_fs_what[what].change || (what == FS_ATTR && n < 3 && !c_has(a, "delete")) || (what == FS_LOG && !n);
    if ((r = vfs_open(file, &o, &f.v, f.err, sizeof f.err))) return c_fs_bad(g, r);
    c_stoppable = 1;
    if (user) { uint64_t id; if (!(rc = c_fs_who(g, user, 0, &id))) rc = c_fs_bad(g, vfs_as(f.v, id, f.err, sizeof f.err)); }
    if (!rc) rc = c_fs_do(g, what, a->pos + 2, n);
    c_stoppable = 0;
    r = vfs_close(f.v, f.err, sizeof f.err);
    return !rc && r ? c_fs_bad(g, r) : rc;
}

/* ================================================================ mounting */

static void c_mount_ready(void *who) { c_note("%s is there. Ctrl+C or vcol unmount ends it", (const char *)who); }
static int c_mount(CArgs *a) {
    CFs f;
    VmtOpt o;
    const char *user = c_opt(a, "user"), *file = c_path(a->pos[0]);
    int r, rc = CX_OK;
    memset(&f, 0, sizeof f); memset(&o, 0, sizeof o);
    f.a = a;
    o.read_only = c_has(a, "read-only"); o.sync = c_has(a, "sync"); o.allow_other = c_has(a, "allow-other"); o.no_exec = c_has(a, "no-exec");
    if (user) {
        const VfsOpt look = {.read_only = 1};
        if ((r = vfs_open(file, &look, &f.v, f.err, sizeof f.err))) return c_fs_bad(&f, r);
        rc = c_fs_who(&f, user, 0, &o.user);
        vfs_close(f.v, f.err, sizeof f.err);
        if (rc) return rc;
    }
    if (o.allow_other && !c_sure_own("Every user of this computer will be able to do in %s whatever %s may do.", a->pos[1], user ? user : "the administrator of this file system")) return CX_NONE;
    c_stoppable = 1;
    r = vfs_mount(file, a->pos[1], &o, &c_stop, c_mount_ready, (void *)(uintptr_t)a->pos[1], f.err, sizeof f.err);
    c_stoppable = 0;
    c_stop = 0;                                                       /* that is how it ends: no mistake */
    return c_fs_bad(&f, r);
}
static int c_unmount(CArgs *a) {
    char err[512] = "";
    const int r = vfs_unmount(a->pos[0], err, sizeof err);
    return r ? c_say(r, "%s", err) : CX_OK;
}
static int c_mounts_see(void *who, const char *file, const char *folder, int read_only) { COut *o = (COut *)who; c_out(o, CT_TEXT, folder, strlen(folder)); c_out(o, CT_TEXT, file, strlen(file)); c_out(o, CT_BOOL, read_only ? "true" : "false", read_only ? 4 : 5); return 0; }
static int c_mounts_all(CArgs *a) {
    static const char *const names[] = {"folder", "file", "read only"};
    char err[512] = "";
    COut o;
    c_out_open(&o, c_form(a), 3, names);
    const int r = vfs_mounts(c_mounts_see, &o, err, sizeof err);
    const uint64_t rows = o.rows;
    c_out_close(&o);
    return r ? c_say(r, "%s", err) : rows ? CX_OK : CX_NONE;
}
