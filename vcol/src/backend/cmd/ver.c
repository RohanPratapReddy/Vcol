/* ver.c: external versions in the program vcol: the command ver, and names like sales.vcol@dev behind every command. Part of cmd.c.
 *
 * `vcol ver` IS the command line of the versions, ../utils/versioning/cli.c, which is also a program of its own (vcol-ver).
 *
 * A NAME WITH @ (c_ver_names, before a command runs): when no file is called so, and the part before the @ has versions,
 *   the file a command changes       stands for the working file of that branch. Only branches can be changed. vcol archive that only reads: the same, or that version
 *   a file that is read              is that version. cat, head, grep .. open one table and read it through its diffs; nothing is unpacked. A command that needs a whole file (sql, doc,
 *                                    key, verify ..) gets the file of a complete version, and of a diff one that is laid together beside it and goes away when the command ends */
#define VCOL_VER_INSIDE
#include "../utils/versioning/cli.c"

static int c_ver(CArgs *a) {
    static const struct { const char *name; int bit; } given[] = {{"json", VO_JSON}, {"quiet", VO_QUIET}, {"yes", VO_YES}};
    uint64_t before = 0;
    for (size_t k = 0; k < sizeof given / sizeof *given; k++) if (c_has(a, given[k].name)) before |= VVO(given[k].bit);
    return vv_main((int)a->n, a->pos, "vcol ver", c_file ? c_file : stdout, before);
}

typedef struct { char *name, *file, *version, *path; int temporary, failed; } CVer;      /* path: NULL: nobody has asked for a whole file yet */
static CVer c_vers[64];
static uint32_t c_nvers;
static CVer *c_ver_of(const char *s) { for (uint32_t k = 0; k < c_nvers; k++) if (!strcmp(c_vers[k].name, s)) return &c_vers[k]; return NULL; }
/* the whole file that a name stands for, NULL: it is no such name */
static const char *c_ver_path(const char *s) {
    CVer *c = c_ver_of(s);
    if (!c) return NULL;
    if (!c->path && !c->failed) {
        char err[512] = "";
        Vvr *v = NULL;
        int r = vvr_open(c->file, &v, err, sizeof err);
        if (!r) r = vvr_path(v, c->version, &c->path, &c->temporary, err, sizeof err);
        vvr_close(v);
        if (r) { c->failed = c_say(r, "%s", err); c->path = NULL; }
    }
    return c->path ? c->path : s;                                     /* s: there is no such file, and the command says so */
}
static void c_ver_done(void) {
    while (c_nvers) {
        CVer *c = &c_vers[--c_nvers];
        if (c->temporary && c->path) v9_unlink(c->path);
        free(c->name); free(c->file); free(c->version); free(c->path);
        memset(c, 0, sizeof *c);
    }
}
static int c_archive(CArgs *a);                                       /* archive.c */
static int c_archive_writes(const CArgs *a) {
    static const char *const w[] = {"pack", "put", "rm", "mv", "clean"};
    for (size_t k = 0; a->n > 1 && k < sizeof w / sizeof *w; k++) if (!strcmp(a->pos[1], w[k])) return 1;
    return a->n == 2 && !strcmp(a->pos[1], "repack");                  /* into itself */
}
static int c_ver_names(const CArgs *a) {
    const char *cmd = a->cmd->name;
    if (a->cmd->run == c_ver || !strcmp(cmd, "users")) return CX_OK;      /* users: an @ belongs to an e-mail address there */
    const int raw = (a->cmd->flags & CF_RAW) != 0;                    /* behind the file there are words of a language */
    const int perms = !strcmp(cmd, "perms") && (c_has(a, "allow") || c_has(a, "deny") || c_has(a, "set") || c_has(a, "internal"));      /* of all its files */
    const uint32_t made = !strcmp(cmd, "cp") || !strcmp(cmd, "export") || !strcmp(cmd, "backup") ? 1 : UINT32_MAX;      /* what it writes is a new file */
    for (uint32_t k = 0; k < a->n && !(raw && k); k++) {
        char *file = NULL, err[512] = "";
        const char *version = NULL;
        if (k == made || !strchr(a->pos[k], '@') || c_mounted(a->pos[k]) || !vvr_named(a->pos[k], &file, &version)) continue;
        if (c_nvers == sizeof c_vers / sizeof *c_vers) { free(file); return c_usage("at most %u names with @ in one command", c_nvers); }
        CVer c;
        memset(&c, 0, sizeof c);
        c.name = c_dup(a->pos[k], strlen(a->pos[k])); c.file = file; c.version = c_dup(version, strlen(version));
        const size_t l = strlen(c.version);
        int reads = c_has(a, "read-only") || c_has(a, "dry-run");
        const int looks = !k && a->cmd->run == c_archive && !c_archive_writes(a);      /* it only reads: a branch is its working file here too, anything else is that version */
        if ((((a->cmd->flags & CF_CHANGES) && !k) || perms) && !reads) {           /* a branch: its working file */
            Vvr *v = NULL;
            char *b = c_dup(c.version, l >= 5 && !strcmp(c.version + l - 5, ":work") ? l - 5 : l);
            int r = vvr_open(file, &v, err, sizeof err);
            if (!r) r = vvr_work(v, b, &c.path, err, sizeof err);
            vvr_close(v); free(b);
            if (r == VU_E_NOTFOUND && looks) { free(c.path); c.path = NULL; r = 0; }
            if (r) {
                const int rc = r == VU_E_NOTFOUND ? c_say(r, "%s: %s. Only branches can be changed: vcol ver %s branch NAME --from VERSION makes one", c.name, err, file) : c_say(r, "%s", err);
                free(c.name); free(c.file); free(c.version);
                return rc;
            }
        }
        c_vers[c_nvers++] = c;
    }
    return CX_OK;
}
/* one table of a version, for the commands that read tables: read through its diffs. 0: c_which goes on with the whole file; 1: done, *rc says how */
static int c_ver_which(const CArgs *a, const char *file, char **out, CTabs *parts, int *rc) {
    CVer *c = c_ver_of(file);
    const char *t = c_opt(a, "table"), *db = c_opt(a, "db");
    char err[512] = "", *own = NULL;
    if (!c || c->path || c->failed) return 0;
    const size_t l = strlen(c->version);
    if ((l >= 5 && !strcmp(c->version + l - 5, ":work")) || c_has(a, "untrusted") || c_opt(a, "secret-file")) return 0;
    Vvr *v = NULL;
    uint64_t n = 0;
    WJBuf j = {NULL, 0, 0}, names = {NULL, 0, 0};
    *rc = CX_OK;
    int r = vvr_open(c->file, &v, err, sizeof err);
    if (!r && vvr_kind(v) == VVR_SET) { vvr_close(v); return 0; }
    if (!r && !(r = vvr_find(v, c->version, &n, err, sizeof err))) r = vvr_tables(v, n, &j, err, sizeof err);
    if (r) { *rc = c_say(r, "%s", err); vvr_close(v); free(j.p); return 1; }
    const char *dot = t && !db ? strchr(t, '.') : NULL;
    if (dot) { own = c_dup(t, (size_t)(dot - t)); db = own; t = dot + 1; }
    WJDoc d;
    wj_init(&d);
    const int64_t x = j.n ? wj_parse(&d, j.p, j.n) : -1;
    const uint64_t many = x >= 0 ? d.node[x].n : 0;
    int64_t hit = -1;
    uint32_t hits = 0;
    uint64_t q = (uint64_t)x + 1;
    if (vvr_kind(v) == VVR_TABLE && (t || db)) *rc = c_say(VU_E_ARG, "%s holds one table and no databases: leave --table and --db out", file);
    for (uint64_t k = 0; !*rc && k < many; k++, q = wj_next(&d, q)) {
        char *m = c_member_text(&d, (int64_t)q, "table"), *b = c_member_text(&d, (int64_t)q, "database");
        if (m && b && (!db || !strcmp(b, db)) && (t || !strchr(m, '#'))) {
            c_putf(&names, "%s%s.%s", names.n ? ", " : "", b, m);
            if (!t || !strcmp(m, t)) { if (hit < 0 || strcmp(b, "main") == 0) hit = (int64_t)q; hits++; }
        }
        free(m); free(b);
    }
    if (!*rc && !hits) *rc = c_say(VU_E_NOTFOUND, "%s: there is no such table%s%.*s", file, names.n ? ", but: " : "", (int)names.n, names.n ? (const char *)names.p : "");
    else if (!*rc && hits > 1 && !t) *rc = c_say(VU_E_ARG, "%s: which table? --table with one of: %.*s", file, (int)names.n, (const char *)names.p);
    if (!*rc) {
        char *m = c_member_text(&d, hit, "table"), *b = c_member_text(&d, hit, "database");
        const size_t ml = strlen(m);
        uint32_t np = 0;
        c_norows = c_member_num(&d, hit, "rows") == 0;
        q = (uint64_t)x + 1;
        for (uint64_t k = 0; k < many && vvr_kind(v) == VVR_DATABASE; k++, q = wj_next(&d, q)) {      /* its partitions: a#1, a#2 .. */
            char *pm = c_member_text(&d, (int64_t)q, "table"), *pb = c_member_text(&d, (int64_t)q, "database");
            if (pm && pb && !strcmp(pb, b) && !strncmp(pm, m, ml) && pm[ml] == '#') {
                np++;
                char *at = parts && c_member_num(&d, (int64_t)q, "rows") ? vvr_address(v, n, pb, pm, err, sizeof err) : NULL;
                if (at) c_tabs_add(parts, at);
            }
            free(pm); free(pb);
        }
        if (np && !parts) *rc = c_say(VU_E_UNSUPPORTED, "%s: '%s' has %u partitions, and this command wants one table: --table '%s#NAME'", file, m, np, m);
        else if (!(*out = vvr_address(v, n, b, m, err, sizeof err))) *rc = c_say(vu_classify(0, err), "%s", err);
        free(m); free(b);
    }
    wj_free(&d); free(j.p); free(names.p); free(own);
    vvr_close(v);
    if (*rc) { free(*out); *out = NULL; if (parts) c_tabs_free(parts); }
    return 1;
}
