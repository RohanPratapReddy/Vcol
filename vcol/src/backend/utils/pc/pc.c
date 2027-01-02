/* pc.c: the drives of this computer, see pc.h. Part of vcol.c */
#include "pc.h"

/* what each system has: an open folder, its names, one of them, where a link leads, drives. Functions that fail return -1 with errno; ELOOP: there is a link on the way */
typedef struct { char system[32], label[80]; uint64_t size, free; int read_only; } PcFacts;
static void pc_drive(const char *path, const char *name, const char *kind, const char *as, uint32_t no);      /* for pcs_drives: one that is there. no 0: pc.c gives it a number */
static void pc_entry_add(PcNames *l, const char *name, size_t n, const PcEntry *e);
#ifdef _WIN32
#include "pc_win.c"
#else
#include "pc_posix.c"
#endif

/* ================================================================ 1. names */

static int pc_odd(const char *s, size_t n) { return !vk()->utf8((const uint8_t *)s, n) || (n >= 3 && !memcmp(s, "\xEF\xBF\xBD", 3)); }
/* a name as the system has it -> as it is handed out. free() */
static char *pc_name_out(const char *s) {
    const size_t n = strlen(s); if (!pc_odd(s, n)) return vu_dup(s, n);
    char *o = (char *)edit_xmalloc(2 * n + 4); memcpy(o, "\xEF\xBF\xBD", 4); for (size_t k = 0; k < n; k++) sprintf(o + 3 + 2 * k, "%02x", (uint8_t)s[k]);
    return o;
}
/* the same to be looked at: what is no Unicode becomes "?" */
static char *pc_name_shown(const char *s) { char *o = vu_dup(s, strlen(s)); for (char *p = o; *p; p++) if ((uint8_t)*p > 127) *p = '?'; return o; }
static int pc_device(const char *s, size_t n) {                       /* CON, NUL.txt, "com1 .x": devices of Windows, whatever folder they are named in */
    static const char *const w[] = {"con", "prn", "aux", "nul", "conin$", "conout$", "com", "lpt"}; size_t m = 0; while (m < n && s[m] != '.' && s[m] != ':') m++;
    while (m && s[m - 1] == ' ') m--;
    for (size_t k = 0; k < 8; k++) {
        const size_t z = strlen(w[k]); if (m < z || strncasecmp(s, w[k], z)) continue;
        if (k < 6 ? m == z : (m == z + 1 && isdigit((unsigned char)s[z])) || (m == z + 2 && (uint8_t)s[z] == 0xC2 && ((uint8_t)s[z + 1] == 0xB9 || (uint8_t)s[z + 1] == 0xB2 || (uint8_t)s[z + 1] == 0xB3))) return 1;
    }
    return 0;
}
/* NULL: Windows can have this name, else why not. Its rules hold for its drives on other systems as well */
static const char *pc_not_win(const char *s, size_t n) {
    for (size_t k = 0; k < n; k++) if ((uint8_t)s[k] < 32 || strchr("\\:*?\"<>|", s[k])) return "a sign in it cannot be in a name on Windows";
    if (n && (s[n - 1] == '.' || s[n - 1] == ' ')) return "Windows cannot open a name that ends with a dot or a blank";
    return pc_device(s, n) ? "this is the name of a device of Windows" : NULL;
}
/* one part of a path from outside -> as the system has it, behind o; the bytes written, or 0 with why */
static size_t pc_part(const char *s, size_t n, char *o, const char **why) {
    *why = "no name of a file"; if (!n || (n == 1 && *s == '.') || (n == 2 && s[0] == '.' && s[1] == '.')) return 0;
    for (size_t k = 0; k < n; k++) if (!s[k] || s[k] == '/') return 0;
#ifdef _WIN32
    if (n > 765 || !vk()->utf8((const uint8_t *)s, n)) return 0;
    { const char *no = pc_not_win(s, n); if (no) { *why = no; return 0; } }
    memcpy(o, s, n); return n;
#else
    if (n >= 3 && !memcmp(s, "\xEF\xBF\xBD", 3)) {
        if (n < 5 || n > 3 + 2 * 255 || !(n & 1)) return 0;
        size_t m = 0; for (size_t k = 3; k < n; k += 2) {
            int v = 0; for (size_t z = k; z < k + 2; z++) { const char c = s[z]; if (c >= '0' && c <= '9') v = 16 * v + c - '0'; else if (c >= 'a' && c <= 'f') v = 16 * v + c - 'a' + 10; else return 0; }
            if (!v || v == '/') return 0;
            o[m++] = (char)v;
        }
        return pc_odd(o, m) ? m : 0;                                  /* only names that need it, so that each file has one name */
    }
    if (n > 255) { *why = "it is longer than 255 bytes"; return 0; }
    if (!vk()->utf8((const uint8_t *)s, n)) return 0;
    memcpy(o, s, n); return n;
#endif
}
/* a path below a place, as it comes from outside -> as the system has it. "" is the place itself */
static int pc_rel(const char *rel, char **out, char *err, size_t errlen) {
    const size_t n = strlen(rel); *out = NULL; if (n > 32000) return vu_fail(err, errlen, VU_E_ARG, "this path is too long");
    char *o = (char *)edit_xmalloc(n + 2); size_t at = 0, from = 0;
    for (size_t k = 0; n && k <= n; k++) {
        if (k < n && rel[k] != '/') continue;
        const char *why; if (at) o[at++] = '/';
        const size_t m = pc_part(rel + from, k - from, o + at, &why);
        if (!m) { free(o); return vu_fail(err, errlen, VU_E_ARG, "'%.*s': %s", (int)(k - from > 80 ? 80 : k - from), rel + from, why); }
        at += m; from = k + 1;
    }
    o[at] = 0; *out = o; return VU_OK;
}
static char *pc_rel_out(const char *raw) {                            /* the other way. free() */
    WJBuf b = {NULL, 0, 0};
    for (const char *p = raw; *p;) { const size_t n = strcspn(p, "/"); char *s = vu_dup(p, n), *o = pc_name_out(s); if (n) { if (b.n) vu_s(&b, "/"); vu_s(&b, o); } free(s); free(o); p += n + (p[n] == '/'); }
    wjb_put(&b, "", 1); return (char *)b.p;
}
/* the whole name, for calls that want one. rel: as the system has it */
static char *pc_whole(const char *root, const char *rel) {
    if (!*rel) { const size_t n = strlen(root); return !n || root[n - 1] == ':' ? vu_join(root, "/") : vu_dup(root, n); }
    char *a = vu_join(root, "/"), *o = vu_join(a, rel); free(a); return o;      /* "" and "a": "/a" */
}
static void pc_cut(const char *rel, char **up, const char **name) {   /* "a/b/c" -> "a/b", "c" */
    const char *s = strrchr(rel, '/'); *up = vu_dup(rel, s ? (size_t)(s - rel) : 0); *name = s ? s + 1 : rel;
}
static int pc_no(int e, const char *name, char *err, size_t errlen) { /* an error of the system, in words that say what to do */
    char *s = pc_name_shown(name); int rc;
    if (e == ELOOP) rc = vu_fail(err, errlen, VU_E_PERM, "%s: a link is on the way. Open it in the list first, which goes to where it leads", s);
    else if (e == EACCES || e == EPERM) rc = vu_fail(err, errlen, VU_E_PERM, "%s: the system does not let this account read it", s);
    else rc = vu_sys(err, errlen, e, s);
    free(s); return rc;
}
/* a path from outside -> the whole name of a file or folder, which need not be there. No link in it, also not at its end. *link: that was the reason */
static int pc_path(const char *root, const char *rel, char **out, int *link, char *err, size_t errlen) {
    char *raw, *up; const char *name; PcDir d; PcEntry x; if (link) *link = 0;
    *out = NULL; int rc = pc_rel(rel, &raw, err, errlen); if (rc) return rc;
    if (*raw) {
        int e = 0; pc_cut(raw, &up, &name);
        if (pcs_dir(root, up, &d)) e = errno; else { if (pcs_entry(&d, name, &x)) e = errno; else if (x.kind == PC_LINK) e = ELOOP; pcs_shut(&d); }
        free(up); if (e && e != ENOENT && e != ENOTDIR) { if (link) *link = e == ELOOP; rc = pc_no(e, rel, err, errlen); }
    }
    if (!rc) *out = pc_whole(root, raw);
    free(raw); return rc;
}

/* ================================================================ 2. places */

typedef struct { uint32_t no; char *path, *name; const char *kind, *as; PcFacts f; int here, state, busy; uint64_t since, done; } PcPlace;      /* here: it was there when the system was asked last. state: 0 nothing is known, 1 f counts, 2 no answer, 3 nothing in the drive */
#define PC_SILENT_MS 5000
static PcPlace pcp[PC_LAST - PC_FIRST + 1]; static uint32_t pcp_order[PC_LAST - PC_FIRST + 1], pcp_n; static int pcp_read; static pthread_mutex_t pcp_mu = PTHREAD_MUTEX_INITIALIZER;      /* a path stays as long as the program runs, so who has it needs no lock */

static int pc_same_path(const char *a, const char *b) {
#if defined(_WIN32)
    return !_stricmp(a, b);
#else
    return !strcmp(a, b);
#endif
}
static void pc_drive(const char *path, const char *name, const char *kind, const char *as, uint32_t no) {
    PcPlace *p = NULL;
    for (uint32_t k = 0; k < pcp_n; k++) if (pc_same_path(pcp[pcp_order[k]].path, path) && !strcmp(pcp[pcp_order[k]].as, as)) p = &pcp[pcp_order[k]];
    if (!p) {
        if (!no) {                                                    /* from its path, so that it has the same one the next time */
            uint32_t h = 2166136261u; for (const char *s = path; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
            for (uint32_t z = 0; z < 60 && !no; z++) { const uint32_t t = 940 + (h + z) % 60; if (!pcp[t - PC_FIRST].path) no = t; }
            if (!no) return;
        }
        p = &pcp[no - PC_FIRST]; if (p->path) return;                 /* a known folder that lies somewhere else now: when the program starts again */
        p->no = no; p->path = vu_dup(path, strlen(path)); p->name = vu_dup(name, strlen(name)); p->kind = kind; p->as = as; pcp_order[pcp_n++] = no - PC_FIRST;
    }
    p->here = 1;
}
static void *pcp_run(void *x) {                                       /* one drive is asked. It can take a minute, or for ever */
    PcPlace *p = (PcPlace *)x; PcFacts f; memset(&f, 0, sizeof f); const int rc = pcs_ask(p->path, p->kind, &f);
    pthread_mutex_lock(&pcp_mu); p->f = f; p->state = rc < 0 ? 2 : rc ? 3 : 1; p->busy = 0; p->done = sys_mono_ms(); pthread_mutex_unlock(&pcp_mu); return NULL;
}
static void pcp_look(int again) {                                     /* with the lock */
    const uint64_t now = sys_mono_ms(); for (uint32_t k = 0; k < pcp_n; k++) pcp[pcp_order[k]].here = 0;
    pcs_drives(); pcp_read = 1;
    for (uint32_t k = 0; k < pcp_n; k++) {
        PcPlace *p = &pcp[pcp_order[k]]; pthread_t t; if (!p->here || p->busy || (p->state == 1 && now - p->done < 3000) || (p->state == 2 && !again)) continue;
        if (!strcmp(p->kind, "linux")) { p->state = 1; continue; }    /* asking would start that Linux */
        p->busy = 1; p->since = now; if (pthread_create(&t, NULL, pcp_run, p)) { p->busy = 0; p->state = 2; } else pthread_detach(t);
    }
}
/* the folder behind a number, or NULL. It stays */
static const char *pc_root_of(uint64_t no) {
    if (no < PC_FIRST || no > PC_LAST) return NULL;
    pthread_mutex_lock(&pcp_mu); if (!pcp_read) pcp_look(0);
    const char *r = pcp[no - PC_FIRST].path; pthread_mutex_unlock(&pcp_mu); return r;
}
/* the place in which a whole name lies, the longest one; *rel: what stands behind it, in `path`. 0: in none */
static uint32_t pc_place_of(const char *path, const char **rel) {
    uint32_t no = 0; size_t most = 0; pthread_mutex_lock(&pcp_mu); if (!pcp_read) pcp_look(0);
    for (uint32_t k = 0; k < pcp_n; k++) {
        const PcPlace *p = &pcp[pcp_order[k]]; const size_t n = strlen(p->path); if (no && n < most) continue;
#ifdef _WIN32
        if (_strnicmp(path, p->path, n)) continue;
#else
        if (strncmp(path, p->path, n)) continue;
#endif
        if (path[n] && path[n] != '/' && path[n] != '\\') continue;
        no = p->no; most = n; *rel = path[n] ? path + n + 1 : path + n;
    }
    pthread_mutex_unlock(&pcp_mu); return no;
}
/* {"whole":true,"places":[..]}. wait: so long the quick ones get time to answer. paths: also where each one is, for the command line */
static void pc_places(WJBuf *out, int again, uint64_t wait, int paths) {
    const uint64_t t0 = sys_mono_ms(); pthread_mutex_lock(&pcp_mu); pcp_look(again);
    for (;;) {
        int busy = 0; for (uint32_t k = 0; k < pcp_n; k++) busy |= pcp[pcp_order[k]].here && pcp[pcp_order[k]].busy && !pcp[pcp_order[k]].state;
        if (!busy || sys_mono_ms() - t0 >= wait) break;
        pthread_mutex_unlock(&pcp_mu); v9_sleep_ms(2); pthread_mutex_lock(&pcp_mu);
    }
    const uint64_t now = sys_mono_ms(); int some = 0; vu_s(out, "{\"whole\":true,\"places\":[");
    for (uint32_t no = 0; no <= PC_LAST - PC_FIRST; no++) {           /* by number: known folders, then drives */
        const PcPlace *p = &pcp[no]; if (!p->path || !p->here || (p->state == 3 && !p->busy)) continue;
        const char *state = p->busy ? now - p->since > PC_SILENT_MS ? "silent" : p->state == 1 ? "here" : "asking" : p->state == 1 ? "here" : p->state ? "silent" : "asking"; const PcFacts *f = &p->f;
        vu_f(out, "%s{\"no\":%u,\"kind\":\"%s\",\"as\":\"%s\",\"name\":", some++ ? "," : "", p->no, p->kind, p->as); vu_q(out, p->name); vu_s(out, ",\"label\":"); vu_q(out, f->label); vu_s(out, ",\"system\":"); vu_q(out, f->system);
        vu_f(out, ",\"size\":%llu,\"free\":%llu,\"read_only\":%s,\"state\":\"%s\"", VU_U(f->size), VU_U(f->free), f->read_only ? "true" : "false", state);
        if (paths) { char *w = pc_whole(p->path, ""); vu_s(out, ",\"path\":"); vu_q(out, w); free(w); }
        vu_s(out, "}");
    }
    vu_s(out, "]}"); pthread_mutex_unlock(&pcp_mu);
}
/* where a path with links really leads, as place and path below it. free(*rel). 0: it leads nowhere, or into no place */
static uint32_t pc_real(const char *root, const char *rel, char **at, char **full) {
    char *raw, *w, *r, e[200]; const char *in; *at = NULL; if (full) *full = NULL;
    if (pc_rel(rel, &raw, e, sizeof e)) return 0;
    w = pc_whole(root, raw); free(raw); r = pcs_real(w); free(w); if (!r) return 0;
    const uint32_t no = pc_place_of(r, &in); if (no) *at = pc_rel_out(in);
    if (full) *full = r; else free(r);
    return no;
}

/* ================================================================ 3. lists */

static void pc_names_free(PcNames *l) { free(l->e); free(l->t); memset(l, 0, sizeof *l); }
static void pc_entry_add(PcNames *l, const char *name, size_t n, const PcEntry *x) {
    if (l->n == l->cap) { l->cap = l->cap ? 2 * l->cap : 256; l->e = (PcEntry *)edit_xrealloc(l->e, (size_t)l->cap * sizeof *l->e); }
    if (l->tcap - l->tn < n + 1) { l->tcap = 2 * l->tcap + n + 8192; l->t = (char *)edit_xrealloc(l->t, (size_t)l->tcap); }
    PcEntry *e = &l->e[l->n++]; *e = *x; e->off = l->tn; memcpy(l->t + l->tn, name, n); l->t[l->tn + n] = 0; l->tn += n + 1;
    uint64_t key = 0; for (size_t k = 0; k < 8; k++) { uint8_t c = k < n ? (uint8_t)name[k] : 0; if (c >= 'A' && c <= 'Z') c += 32; key = key << 8 | c; } e->key = key;
}
static int pc_name_cmp(const char *a, const char *b) {                /* capitals do not count, unless nothing else differs */
    for (size_t k = 0;; k++) { uint8_t x = (uint8_t)a[k], y = (uint8_t)b[k]; if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32; if (x != y) return x < y ? -1 : 1; if (!x) return strcmp(a, b); }
}
static int pc_before(const char *t, const PcEntry *a, const PcEntry *b) {
    const int x = a->kind != PC_FOLDER, y = b->kind != PC_FOLDER; if (x != y) return x - y;
    return a->key != b->key ? a->key < b->key ? -1 : 1 : pc_name_cmp(t + a->off, t + b->off);
}
static void pc_sort(const char *t, PcEntry *e, PcEntry *tmp, uint64_t n) {      /* merging: qsort knows no context everywhere */
    if (n < 12) { for (uint64_t i = 1; i < n; i++) { const PcEntry x = e[i]; uint64_t k = i; while (k && pc_before(t, &x, &e[k - 1]) < 0) { e[k] = e[k - 1]; k--; } e[k] = x; } return; }
    const uint64_t m = n / 2; pc_sort(t, e, tmp, m); pc_sort(t, e + m, tmp, n - m); if (pc_before(t, &e[m - 1], &e[m]) <= 0) return;
    memcpy(tmp, e, (size_t)m * sizeof *e); uint64_t i = 0, k = m, o = 0; while (i < m && k < n) e[o++] = pc_before(t, &e[k], &tmp[i]) < 0 ? e[k++] : tmp[i++];
    while (i < m) e[o++] = tmp[i++];
}
/* what stands beside a .vcol file only while it is open: how long its own name is, or 0 */
static size_t pc_aside(const char *name) {
    const size_t n = strlen(name);
    for (size_t k = 0; k < sizeof tmp_ends / sizeof *tmp_ends; k++) { const size_t m = strlen(tmp_ends[k]); if (n > m + 5 && !strcmp(name + n - m, tmp_ends[k]) && !strncmp(name + n - m - 5, ".vcol", 5)) return n - m; }
    return 0;
}
static int pc_names(const PcDir *d, int hidden, const volatile int *stop, PcNames *l) {
    memset(l, 0, sizeof *l); if (pcs_read(d, hidden, stop, l)) { const int e = errno; pc_names_free(l); errno = e; return -1; }
    if (!hidden) { size_t z = 0; for (size_t k = 0; k < l->n; k++) if (l->e[k].kind != PC_FILE || !pc_aside(l->t + l->e[k].off)) l->e[z++] = l->e[k]; l->n = z; }
    PcEntry *tmp = (PcEntry *)edit_xmalloc((size_t)(l->n / 2 + 1) * sizeof *tmp); pc_sort(l->t, l->e, tmp, l->n); free(tmp); return 0;
}
/* lists whose rest somebody may still ask for. Who goes on takes one out and puts it back, so nobody waits; if it is not there, the folder is read again */
#define PC_LISTS 6
static struct { char *of; PcNames l; uint64_t used; } pcl[PC_LISTS]; static pthread_mutex_t pcl_mu = PTHREAD_MUTEX_INITIALIZER;
static int pcl_take(const char *of, PcNames *l) {
    int yes = 0; const uint64_t now = sys_mono_ms(); pthread_mutex_lock(&pcl_mu);
    for (int k = 0; k < PC_LISTS; k++) if (pcl[k].of) {
        if (!yes && of && !strcmp(pcl[k].of, of)) { *l = pcl[k].l; yes = 1; } else if (now - pcl[k].used > 120000) pc_names_free(&pcl[k].l); else continue;
        free(pcl[k].of); memset(&pcl[k], 0, sizeof pcl[k]);
    }
    pthread_mutex_unlock(&pcl_mu); return yes;
}
static void pcl_put(const char *of, PcNames *l) {
    int at = 0; pthread_mutex_lock(&pcl_mu); for (int k = 0; k < PC_LISTS; k++) { if (!pcl[k].of) { at = k; break; } if (pcl[k].used < pcl[at].used) at = k; }
    if (pcl[at].of) { free(pcl[at].of); pc_names_free(&pcl[at].l); }
    pcl[at].of = vu_dup(of, strlen(of)); pcl[at].l = *l; pcl[at].used = sys_mono_ms(); memset(l, 0, sizeof *l); pthread_mutex_unlock(&pcl_mu);
}
static const char *pc_kind(int k) { return k == PC_FILE ? "file" : k == PC_FOLDER ? "folder" : k == PC_LINK ? "link" : "other"; }
static void pc_entry_json(const PcDir *d, const char *name, const PcEntry *e, WJBuf *out) {      /* without the last } */
    char *as = pc_name_out(name); vu_s(out, "{\"name\":"); vu_q(out, as); free(as);
    if (pc_odd(name, strlen(name))) { char *s = pc_name_shown(name); vu_s(out, ",\"shown\":"); vu_q(out, s); free(s); }
    vu_f(out, ",\"kind\":\"%s\",\"size\":%llu,\"mtime_ms\":%lld,\"hidden\":%s,\"cloud\":%s,\"may\":\"%s\"", pc_kind(e->kind), VU_U(e->kind == PC_FILE ? e->size : 0), (long long)e->mtime, e->hidden || pc_aside(name) ? "true" : "false", e->cloud ? "true" : "false",
         !(e->may & PC_MAY_READ) ? "" : e->may & PC_MAY_WRITE ? "rw" : "r");
    if (e->kind == PC_LINK) { char *t = pcs_link(d, name), *s = t ? pc_odd(t, strlen(t)) ? pc_name_shown(t) : vu_dup(t, strlen(t)) : vu_dup("", 0); vu_s(out, ",\"link\":"); vu_q(out, s); free(t); free(s); }
}
/* {"entries":[..],"next":".."} without the last }, so that more can follow */
static int pc_list(const char *root, const char *rel, const PcWant *w, WJBuf *out, char *err, size_t errlen) {
    char *raw, *of; PcDir d; PcNames l; int rc = pc_rel(rel, &raw, err, errlen), e; if (rc) return rc;
    of = (char *)edit_xmalloc(strlen(root) + strlen(raw) + 4); sprintf(of, "%d%s/%s", w->hidden + 2 * w->plain, root, raw);
    if (pcs_dir(root, raw, &d)) { e = errno; free(raw); free(of); return pc_no(e, *rel ? rel : "this folder", err, errlen); }
    memset(&l, 0, sizeof l); if (w->next ? !pcl_take(of, &l) && pc_names(&d, w->hidden, w->stop, &l) : pc_names(&d, w->hidden, w->stop, &l)) rc = pc_no(errno, *rel ? rel : "this folder", err, errlen);
    uint64_t at = 0;
    if (!rc && w->next) {                                             /* "d" or "f" and the name that came last: right also when names have come or gone meanwhile */
        char *name = (char *)edit_xmalloc(strlen(w->next) + 1); const char *why; const size_t m = (*w->next == 'd' || *w->next == 'f') ? pc_part(w->next + 1, strlen(w->next + 1), name, &why) : 0;
#ifdef _WIN32
        if (!m && (*w->next == 'd' || *w->next == 'f') && w->next[1]) { strcpy(name, w->next + 1); } else
#endif
        if (!m) rc = vu_fail(err, errlen, VU_E_ARG, "'next' is not what the last answer said"); else name[m] = 0;
        if (!rc) {
            PcNames one = {NULL, 0, 0, NULL, 0, 0}; PcEntry x; memset(&x, 0, sizeof x); x.kind = *w->next == 'd' ? PC_FOLDER : PC_FILE; pc_entry_add(&one, name, strlen(name), &x); uint64_t hi = l.n;
            while (at < hi) { const uint64_t m2 = at + (hi - at) / 2; const PcEntry *a = &l.e[m2], *b = one.e; const int p = a->kind != PC_FOLDER, q = b->kind != PC_FOLDER; const int c = p != q ? p - q : a->key != b->key ? a->key < b->key ? -1 : 1 : pc_name_cmp(l.t + a->off, one.t); if (c <= 0) at = m2 + 1; else hi = m2; }
            pc_names_free(&one);
        }
        free(name);
    }
    if (!rc) {
        uint64_t told = 0; const PcEntry *last = NULL; const uint64_t most = w->most && w->most < 5000 ? w->most : w->most ? 5000 : 1000; vu_s(out, "{\"entries\":[");
        for (; at < l.n && told < most; at++) {
            if (v9_told(w->stop)) { rc = vu_fail(err, errlen, VU_E_OTHER, "stopped"); break; }
            PcEntry *x = &l.e[at]; const char *name = l.t + x->off; last = x;
            if (w->plain && (x->kind > PC_FOLDER || !vso_part_ok(name, strlen(name)) || strstr(name, ".take-") || pc_odd(name, strlen(name)))) continue;
            if (w->lets && !w->lets(w->ctx, name, x->kind == PC_FOLDER)) continue;
            if (!x->full) { PcEntry f; if (pcs_entry(&d, name, &f)) { if (errno == ENOENT) continue; } else { const uint64_t key = x->key, off = x->off; if ((f.kind == PC_FOLDER) != (x->kind == PC_FOLDER)) f.kind = x->kind; *x = f; x->key = key; x->off = off; } }
            if (told++) vu_s(out, ",");
            pc_entry_json(&d, name, x, out); vu_s(out, "}");
        }
        vu_s(out, "]");
        if (!rc && at < l.n && last) { char *as = pc_name_out(l.t + last->off), *z = vu_join(last->kind == PC_FOLDER ? "d" : "f", as); vu_s(out, ",\"next\":"); vu_q(out, z); free(as); free(z); pcl_put(of, &l); }
    }
    pcs_shut(&d); pc_names_free(&l); free(raw); free(of); return rc;
}

/* ================================================================ 4. one thing, and how large a folder is */

static int pc_about(const char *root, const char *rel, int plain, WJBuf *out, char *err, size_t errlen) {      /* without the last } */
    char *raw, *up; const char *name; PcDir d; PcEntry x; int rc = pc_rel(rel, &raw, err, errlen), e = 0; if (rc) return rc;
    pc_cut(raw, &up, &name);
    if (pcs_dir(root, up, &d)) e = errno;
    else { if (pcs_entry(&d, *name ? name : ".", &x)) e = errno; }
    if (e) rc = pc_no(e, *rel ? rel : "this folder", err, errlen);
    else {
        char *w = NULL; if (!*name) { w = pc_whole(root, ""); char *z = strrchr(w, '/'); if (z && z[1]) name = z + 1; else name = w; x.hidden = 0; }
        pc_entry_json(&d, name, &x, out); if (!plain) pcs_more(&d, *raw ? name : ".", &x, out); else vu_f(out, ",\"made_ms\":%lld,\"opened_ms\":%lld", (long long)x.made, (long long)x.opened);
        free(w);
    }
    if (!e) pcs_shut(&d);
    free(raw); free(up); return rc;
}

typedef struct { uint64_t dev, ino; } PcSeen;
static int pc_seen(PcSeen **set, uint64_t *n, uint64_t *cap, uint64_t dev, uint64_t ino) {      /* files with several names count once */
    if (2 * (*n + 1) > *cap) {
        const uint64_t was = *cap; PcSeen *old = *set; *cap = was ? 2 * was : 1024; *set = (PcSeen *)edit_xcalloc((size_t)*cap * sizeof **set); *n = 0;
        for (uint64_t k = 0; k < was; k++) if (old[k].ino) pc_seen(set, n, cap, old[k].dev, old[k].ino);
        free(old);
    }
    uint64_t at = (ino * 0x9E3779B97F4A7C15ull ^ dev) >> 20 & (*cap - 1); while ((*set)[at].ino) { if ((*set)[at].ino == ino && (*set)[at].dev == dev) return 1; at = (at + 1) & (*cap - 1); }
    (*set)[at].dev = dev; (*set)[at].ino = ino; (*n)++; return 0;
}
/* links are not followed, and it does not go into another drive that begins in there. each: who wants to hear of the folders that lie directly in it */
static int pc_sum(const char *root, const char *rel, PcTell tell, void *ctx, const volatile int *stop, PcSum *s, void (*each)(void *who, const char *name, uint64_t files, uint64_t bytes), void *who, char *err, size_t errlen) {
    char *raw; int rc = pc_rel(rel, &raw, err, errlen); if (rc) return rc;
    typedef struct { char *rel; uint32_t of; } Way; typedef struct { char *name; uint64_t files, bytes; } Top;
    Way *way = NULL; Top *top = NULL; uint64_t nway = 0, cway = 0, ctop = 0, seen = 0, cseen = 0, told = sys_mono_ms(); uint32_t ntop = 0; PcSeen *set = NULL; memset(s, 0, sizeof *s);
    way = (Way *)edit_xmalloc(256 * sizeof *way); cway = 256; way[nway++] = (Way){vu_dup(raw, strlen(raw)), 0};
    for (int first = 1; nway && !rc; first = 0) {
        const Way w = way[--nway]; PcDir d; PcNames l; memset(&l, 0, sizeof l); int e = 0;
        if (pcs_dir(root, w.rel, &d)) e = errno; else if (pcs_read(&d, 1, stop, &l)) { e = errno; pcs_shut(&d); }
        if (e) { if (first) rc = pc_no(e, *rel ? rel : "this folder", err, errlen); else s->not_read++; pc_names_free(&l); free(w.rel); continue; }
        for (uint64_t k = 0; k < l.n && !rc; k++) {
            PcEntry x = l.e[k]; const char *name = l.t + x.off; if (!(k & 255) && v9_told(stop)) rc = vu_fail(err, errlen, VU_E_OTHER, "stopped");
            if (!x.full && x.kind != PC_LINK && pcs_entry(&d, name, &x)) { s->not_read++; continue; }
            if (x.kind == PC_LINK) s->links++;
            else if (x.kind == PC_FOLDER) {
                if (x.mount) { s->elsewhere++; continue; }
                s->folders++; if (nway == cway) way = (Way *)edit_xrealloc(way, (size_t)(cway *= 2) * sizeof *way);
                uint32_t of = w.of; if (first && each) { if (ntop == ctop) top = (Top *)edit_xrealloc(top, (size_t)(ctop = ctop ? 2 * ctop : 64) * sizeof *top); top[ntop++] = (Top){vu_dup(name, strlen(name)), 0, 0}; of = ntop; }
                way[nway++] = (Way){*w.rel ? vu_path(w.rel, name) : vu_dup(name, strlen(name)), of};
            } else if (x.kind == PC_FILE && !(x.names > 1 && x.ino && pc_seen(&set, &seen, &cseen, x.dev, x.ino))) { s->files++; s->bytes += x.size; s->disk += x.disk; if (w.of) { top[w.of - 1].files++; top[w.of - 1].bytes += x.size; } }
        }
        if (tell && sys_mono_ms() - told > 200) { told = sys_mono_ms(); tell(ctx, s->files, 0); }
        pcs_shut(&d); pc_names_free(&l); free(w.rel);
    }
    while (nway) free(way[--nway].rel);
    for (uint32_t k = 0; k < ntop; k++) { if (!rc) each(who, top[k].name, top[k].files, top[k].bytes); free(top[k].name); }
    free(way); free(top); free(set); free(raw); return rc;
}
static void pc_sum_json(const PcSum *s, WJBuf *out) {
    vu_f(out, "{\"files\":%llu,\"folders\":%llu,\"bytes\":%llu,\"disk\":%llu,\"links\":%llu,\"not_read\":%llu,\"elsewhere\":%llu}", VU_U(s->files), VU_U(s->folders), VU_U(s->bytes), VU_U(s->disk), VU_U(s->links), VU_U(s->not_read), VU_U(s->elsewhere));
}
/* Vcol's own folders (settings, state, keys, cache): shown, never changed from here. path: a whole name without links */
static int pc_ours(const char *path) {
    static const int of[] = {VOS_CONFIG, VOS_STATE, VOS_CACHE, VOS_RUN}; int yes = 0; char e[200];
    for (size_t k = 0; k < sizeof of / sizeof *of && !yes; k++) {
        char *d = NULL, *r = NULL; if (vos_dir(of[k], 0, &d, e, sizeof e)) continue;
        if ((r = pcs_real(d))) { const size_t n = strlen(r);
#if defined(_WIN32) || defined(__APPLE__)
            yes = !strncasecmp(path, r, n) && (!path[n] || path[n] == '/');
#else
            yes = !strncmp(path, r, n) && (!path[n] || path[n] == '/');
#endif
        }
        free(d); free(r);
    }
    return yes;
}

#include "copy.c"

/* ================================================================ 5. for programs, with whole names */

/* whole: the folder itself is meant, and a link to it is followed; else the thing of that name */
static int pc_split(const char *path, int whole, char **root, char **rel, char *err, size_t errlen) {
    *root = *rel = NULL;
    if (!whole) {
        char *p = vu_dup(path, strlen(path)), *cut = NULL; size_t n = strlen(p);
#ifdef _WIN32
        for (char *s = p; *s; s++) if (*s == '\\') *s = '/';
#endif
        while (n > 1 && p[n - 1] == '/') p[--n] = 0;
        for (char *s = p; *s; s++) if (*s == '/') cut = s;
        const char *name = cut ? cut + 1 : p;
        if (*name && strcmp(name, ".") && strcmp(name, "..") && name[strlen(name) - 1] != ':') {
            char *up = !cut ? vu_dup(".", 1) : vu_dup(p, (size_t)(cut - p) + (cut == p || cut[-1] == ':')); *root = pcs_real(up); free(up); if (*root) *rel = pc_name_out(name);
            const int e = errno; free(p); return *root ? VU_OK : pc_no(e, path, err, errlen);
        }
        free(p);
    }
    *root = pcs_real(path); if (!*root) return pc_no(errno, path, err, errlen);
    *rel = vu_dup("", 0); return VU_OK;
}
typedef struct { char *name; uint64_t files, bytes; } PcTop;
typedef struct { PcTop *t; size_t n, cap; } PcTops;
static void pc_top_add(void *who, const char *name, uint64_t files, uint64_t bytes) { PcTops *l = (PcTops *)who; if (l->n == l->cap) l->t = (PcTop *)edit_xrealloc(l->t, (l->cap = l->cap ? 2 * l->cap : 64) * sizeof *l->t); l->t[l->n++] = (PcTop){pc_name_out(name), files, bytes}; }
static int pc_top_cmp(const void *a, const void *b) { const PcTop *x = (const PcTop *)a, *y = (const PcTop *)b; return x->bytes != y->bytes ? x->bytes > y->bytes ? -1 : 1 : strcmp(x->name, y->name); }
/* copy: {"names":[whole names, or paths in `from`],"to":folder or a .vcol file,"inside":"/a","from":a .vcol file,"there","compare","cloud"} */
static int pc_side(const char *file, int write, CpySide *s, char *err, size_t errlen) {
    memset(s, 0, sizeof *s); s->file = file;
    if (vac_is(file)) { VacOpen o; memset(&o, 0, sizeof o); o.flags = write ? VAC_WRITE : 0; s->kind = CPY_ARC; return vac_open(file, &o, &s->a, err, errlen); }
    VfsOpt o; memset(&o, 0, sizeof o); o.read_only = !write; s->kind = CPY_FS; return vfs_open(file, &o, &s->v, err, errlen);
}
static void pc_side_end(CpySide *s, int *rc, char *err, size_t errlen) {
    char e[400] = ""; const int no = s->a ? vac_close(s->a, e, sizeof e) : s->v ? vfs_close(s->v, e, sizeof e) : VU_OK; if (no && !*rc) *rc = vu_fail(err, errlen, no, "%s", e); free(s->base); s->a = NULL; s->v = NULL; s->base = NULL;
}
static char *pc_inside(int kind, const char *in) {                    /* "/a/b/" -> as it is said there */
    while (*in == '/') in++;
    size_t n = strlen(in); while (n && in[n - 1] == '/') n--; char *t = vu_dup(in, n), *o = kind == CPY_FS ? vu_join("/", t) : vu_dup(t, n); free(t); return o;
}
static int cpy_there(const char *s) { return !s || !strcmp(s, "leave") ? CPY_LEAVE : !strcmp(s, "both") ? CPY_BOTH : !strcmp(s, "replace") ? CPY_REPLACE : !strcmp(s, "newer") ? CPY_NEWER : -1; }
static void pc_tells(void *ctx, uint64_t done, uint64_t total) { v9_part_to((V9Part *)ctx, total ? (uint64_t)((double)done / (double)total * 1000) : 0); }
static int pc_moves(LpOpt *p, WJBuf *out, char *err, size_t errlen) {
    const char *from = lp_text(p, "from"), *to = lp_text(p, "to"), *inside = lp_text(p, "inside"), *there = lp_text(p, "there"); const int64_t l = ov_get(&p->d, p->x, "names"), cmp = ov_get(&p->d, p->x, "compare"); int rc = p->rc;
    CpySide a, b; memset(&a, 0, sizeof a); memset(&b, 0, sizeof b); CpyWant w; memset(&w, 0, sizeof w); w.there = cpy_there(there); w.compare = !(cmp >= 0 && p->d.node[cmp].t == WJ_FALSE); w.stop = v9_work ? v9_work->stop : NULL;
    { const char *cloud = lp_text(p, "cloud"); w.no_cloud = cloud && !strcmp(cloud, "leave"); }
    if (rc) return rc;
    if (!to || !*to || l < 0 || p->d.node[l].t != WJ_ARR || !p->d.node[l].n) return vu_fail(err, errlen, VU_E_ARG, "names and to are needed: what is copied, and where to");
    if (w.there < 0) return vu_fail(err, errlen, VU_E_ARG, "there: leave, both, replace or newer");
    V9Stat st; const int file = !v9_stat(to, &st) && V9_ISREG(st.st_mode); char *ra = NULL, *rb = NULL, **name = (char **)edit_xcalloc((p->d.node[l].n + 1ull) * sizeof *name); uint64_t n = 0, at = (uint64_t)l + 1;
    if (from && file) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "one of the two sides has to be a folder of a drive"); else if (inside && !file) rc = vu_fail(err, errlen, VU_E_ARG, "%s: no archive and no file system, so there is no place inside of it", to);
    for (uint64_t k = 0; k < p->d.node[l].n && !rc; k++, at = wj_next(&p->d, at)) {      /* whole names may lie in different folders: each is taken from its own, and that has to be the same */
        char *s = vj_dup(&p->d, (int64_t)at), *r = NULL, *rel = NULL; if (!s) { rc = vu_fail(err, errlen, VU_E_ARG, "names: a list of texts"); break; }
        if (from) { name[n++] = s; continue; }
        if (!(rc = pc_split(s, 0, &r, &rel, err, errlen)) && !*rel) { char *up = strrchr(r, '/'); if (!up || !up[1]) rc = vu_fail(err, errlen, VU_E_ARG, "%s: a whole drive is not copied: name what is in it", s); else { free(rel); rel = pc_name_out(up + 1); *up = 0; } }
        if (!rc && ra && strcmp(ra, r)) rc = vu_fail(err, errlen, VU_E_ARG, "%s: what is copied at once lies in one folder", s);
        free(s); if (rc) { free(r); free(rel); break; }
        if (ra) free(r); else ra = r;
        name[n++] = rel;
    }
    if (!rc) { if (from) { if (!(rc = pc_side(from, 0, &a, err, errlen))) a.base = vu_dup("", 0); } else { a.kind = CPY_DRIVE; a.root = ra; a.base = vu_dup("", 0); } }
    if (!rc) { if (file) { if (!(rc = pc_side(to, 1, &b, err, errlen))) b.base = pc_inside(b.kind, inside ? inside : ""); } else if (!(rb = pcs_real(to))) rc = pc_no(errno, to, err, errlen); else { b.kind = CPY_DRIVE; b.root = rb; b.base = vu_dup("", 0); } }
    V9Part part; v9_part_begin(&part, "copying", 1000); w.tell = pc_tells; w.ctx = &part; if (!rc) rc = cpy_go(&w, &a, &b, name, n, out, err, errlen); v9_part_end(&part);
    pc_side_end(&a, &rc, err, errlen); pc_side_end(&b, &rc, err, errlen); for (uint64_t k = 0; k < n; k++) free(name[k]);
    free(name); free(ra); free(rb); return rc;
}
int vcol_pc(const char *json, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    if (!json || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    LpOpt p; int rc = lp_open(&p, json, n, " do path hidden most next deep again names from to inside there compare cloud ", err, errlen); if (rc) return rc;
    const char *what = lp_text(&p, "do"), *path = lp_text(&p, "path"), *next = lp_text(&p, "next"); const int64_t h = ov_get(&p.d, p.x, "hidden"), d = ov_get(&p.d, p.x, "deep"), a = ov_get(&p.d, p.x, "again"); char *root = NULL, *rel = NULL; out->n = 0;
#define PC_YES(v) ((v) >= 0 && p.d.node[v].t == WJ_TRUE)
    if (p.rc) rc = p.rc; else if (!what) rc = vu_fail(err, errlen, VU_E_ARG, "do: drives, list, info, size or copy");
    else if (!strcmp(what, "copy")) rc = pc_moves(&p, out, err, errlen);
    else if (!strcmp(what, "drives")) pc_places(out, PC_YES(a), PC_SILENT_MS + 200, 1);
    else if (strcmp(what, "list") && strcmp(what, "info") && strcmp(what, "size")) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: drives, list, info, size or copy", what);
    else if (!path || !*path) rc = vu_fail(err, errlen, VU_E_ARG, "which path?");
    else if (!(rc = pc_split(path, *what != 'i', &root, &rel, err, errlen))) {
        if (*what == 'l') { PcWant w; memset(&w, 0, sizeof w); const int64_t m = vj_int(&p.d, p.x, "most", 1000); w.most = m > 0 ? (uint64_t)m : 1000; w.hidden = PC_YES(h); w.next = next; if (!(rc = pc_list(root, rel, &w, out, err, errlen))) vu_s(out, "}"); }
        else if (*what == 'i') { if (!(rc = pc_about(root, rel, 0, out, err, errlen))) vu_s(out, "}"); }
        else {
            PcSum s; PcTops l = {NULL, 0, 0}; if (!(rc = pc_sum(root, rel, NULL, NULL, NULL, &s, PC_YES(d) ? pc_top_add : NULL, &l, err, errlen))) {
                pc_sum_json(&s, out); if (PC_YES(d)) { if (l.n) qsort(l.t, l.n, sizeof *l.t, pc_top_cmp); out->n--; vu_s(out, ",\"in\":["); for (size_t k = 0; k < l.n; k++) { vu_s(out, k ? ",{\"name\":" : "{\"name\":"); vu_q(out, l.t[k].name); vu_f(out, ",\"files\":%llu,\"bytes\":%llu}", VU_U(l.t[k].files), VU_U(l.t[k].bytes)); } vu_s(out, "]}"); }
            }
            for (size_t k = 0; k < l.n; k++) free(l.t[k].name);
            free(l.t);
        }
    }
#undef PC_YES
    lp_close(&p); free(root); free(rel); return rc;
}
